#include "common/xanadu/vagent/materialize.hpp"

#include <algorithm>
#include <charconv>
#include <format>
#include <map>
#include <string>
#include <vector>

#include "common/xanadu/vagent/expr.hpp"
#include "common/xanadu/vagent/records.hpp"
#include "common/xanadu/vagent/signature.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/dim_vector.hpp"

namespace xanadu::vagent {

namespace {

using zigzag::CellRef;
using zigzag::noCell;
using zigzag::Posward;
using zigzag::vortex::OpcodeKind;

// Field slicing duplicated from manifest.cpp's helpers — this module
// stays self-contained like the other manifest readers.
std::string_view fieldN(std::string_view line, std::size_t index) {
  std::size_t start = 0;
  for (std::size_t i = 0; i < index; ++i) {
    const auto tab = line.find('\t', start);
    if (tab == std::string_view::npos) return {};
    start = tab + 1;
  }
  const auto tab = line.find('\t', start);
  return line.substr(start, tab == std::string_view::npos
                                ? std::string_view::npos
                                : tab - start);
}

// Same slot discipline as inlang_emitter.cpp's EmitterState: ops chain
// on +d.spin, operands bind through bindInput/bindOutput, and every
// minted or bound cell lands in bodyCells for the spec's +d.refs wing.
struct EmitterState {
  zigzag::ArenaManifold &arena;
  zigzag::vortex::VortexCore &core;
  zigzag::vortex::VortexVM &vm;
  std::vector<CellRef> opChain;
  std::vector<CellRef> bodyCells;
  std::map<std::string, CellRef> env;

  CellRef track(CellRef c) {
    bodyCells.push_back(c);
    return c;
  }

  CellRef mintOp(OpcodeKind kind) {
    const auto op = track(vm.mintOpcode(kind));
    if (!opChain.empty()) {
      zigzag::expectWritten(
          arena.link(opChain.back(), core.dims().spin, Posward, op));
    }
    opChain.push_back(op);
    return op;
  }

  void bindIn(CellRef op, CellRef inCell) {
    core.bindInput(op, inCell);
    track(inCell);
  }

  void bindOut(CellRef op, CellRef outCell) {
    core.bindOutput(op, outCell);
    track(outCell);
  }
};

CellRef emitExpr(EmitterState &s, const ManifestExpr &e, std::string &err);

CellRef textCell(zigzag::ArenaManifold &arena, std::string_view text) {
  return arena.makeCell(std::string{text});
}

// ---- expression lowering ---------------------------------------------------

OpcodeKind binaryOpcode(std::string_view op, bool &known) {
  known = true;
  if (op == "#ADD") return OpcodeKind::Add;
  if (op == "#SUB") return OpcodeKind::Sub;
  if (op == "#MUL") return OpcodeKind::Mul;
  if (op == "#DIV") return OpcodeKind::Div;
  if (op == "#MOD") return OpcodeKind::Mod;
  if (op == "#DIVMOD") return OpcodeKind::DivMod;
  if (op == "#EQ") return OpcodeKind::Eq;
  if (op == "#NEQ") return OpcodeKind::Neq;
  if (op == "#LT") return OpcodeKind::Lt;
  if (op == "#LTE") return OpcodeKind::Lte;
  if (op == "#GT") return OpcodeKind::Gt;
  if (op == "#GTE") return OpcodeKind::Gte;
  // `and`/`or` keywords and the `&`/`|` goal operators share the scalar
  // And/Or opcodes here — the goal-vs-logic distinction is a residual.
  if (op == "and" || op == "&") return OpcodeKind::And;
  if (op == "or" || op == "|") return OpcodeKind::Or;
  known = false;
  return OpcodeKind::Nop;
}

CellRef emitUnary(EmitterState &s, const ManifestExpr &e, std::string &err) {
  const auto operand = emitExpr(s, e.args.at(0), err);
  if (operand == noCell) return noCell;
  const auto out = s.track(s.arena.makeCell());
  OpcodeKind kind;
  if (e.op == "#NEG")
    kind = OpcodeKind::Neg;
  else if (e.op == "!" || e.op == "not")
    kind = OpcodeKind::Not;
  else {
    err = std::format("unsupported unary op {}", e.op);
    return noCell;
  }
  const auto op = s.mintOp(kind);
  s.bindIn(op, operand);
  s.bindOut(op, out);
  return out;
}

CellRef emitBinary(EmitterState &s, const ManifestExpr &e, std::string &err) {
  bool known      = false;
  const auto kind = binaryOpcode(e.op, known);
  if (!known) {
    err = std::format("unsupported binary op {}", e.op);
    return noCell;
  }
  const auto left = emitExpr(s, e.args.at(0), err);
  if (left == noCell) return noCell;
  const auto right = emitExpr(s, e.args.at(1), err);
  if (right == noCell) return noCell;
  const auto out = s.track(s.arena.makeCell());
  const auto op  = s.mintOp(kind);
  s.bindIn(op, left);
  s.bindIn(op, right);
  s.bindOut(op, out);
  return out;
}

CellRef emitLiteral(EmitterState &s, const ManifestExpr &e) {
  const auto &t = e.text;
  // Literals are tracked like inlang's lit.* arms — the spec's refs
  // wing must cover every cell the fragment can reach, result_slot
  // included.
  if (t == "true") return s.track(s.arena.makeScalarCell(true));
  if (t == "false") return s.track(s.arena.makeScalarCell(false));
  if (t == "none") return s.track(textCell(s.arena, "none"));
  if (t.size() >= 2 && t.front() == '"' && t.back() == '"')
    return s.track(textCell(s.arena, t.substr(1, t.size() - 2)));
  // Integer digits only — the .vagent lexer has no float literal kind.
  if (!t.empty() && std::all_of(t.begin(), t.end(),
                                [](char c) { return c >= '0' && c <= '9'; })) {
    std::int64_t v = 0;
    std::from_chars(t.data(), t.data() + t.size(), v);
    return s.track(s.arena.makeScalarCell(v));
  }
  // CellsPath and any other literal-ish payload degrades to its text —
  // the path's traversal semantics are a residual, not silent wrongness.
  return s.track(textCell(s.arena, t));
}

CellRef emitExpr(EmitterState &s, const ManifestExpr &e, std::string &err) {
  switch (e.kind) {
  case ManifestExprKind::Literal:
    return emitLiteral(s, e);
  case ManifestExprKind::Ident: {
    const auto it = s.env.find(e.text);
    if (it != s.env.end()) return it->second;
    return s.track(textCell(s.arena, e.text));
  }
  case ManifestExprKind::Unary:
    return emitUnary(s, e, err);
  case ManifestExprKind::Binary:
    return emitBinary(s, e, err);
  case ManifestExprKind::Access: {
    // `.name` lowers to Find (subject + member-name cell); a CellsPath
    // postfix carries a `d.*` path that Find's name lookup can't take.
    if (e.text.find('.') != std::string::npos ||
        e.text.find('/') != std::string::npos) {
      err = std::format("cells-path access {} unsupported", e.text);
      return noCell;
    }
    const auto base = emitExpr(s, e.args.at(0), err);
    if (base == noCell) return noCell;
    const auto out = s.track(s.arena.makeCell());
    const auto op  = s.mintOp(OpcodeKind::Find);
    s.bindIn(op, base);
    s.bindIn(op, textCell(s.arena, e.text));
    s.bindOut(op, out);
    return out;
  }
  case ManifestExprKind::Call:
    err = "call expressions unsupported";
    return noCell;
  case ManifestExprKind::Index:
    err = "index expressions unsupported";
    return noCell;
  case ManifestExprKind::List:
    err = "list literals unsupported";
    return noCell;
  case ManifestExprKind::Record:
    err = "record literals unsupported";
    return noCell;
  case ManifestExprKind::Other:
    err = std::format("unparsed expression extent: {}", e.text);
    return noCell;
  }
  err = "unknown expression kind";
  return noCell;
}

// ---- frag body segmentation -------------------------------------------------

struct BodyStmt {
  bool letBinding{false};
  std::string name;
  ExprParse expr;
};

const ManifestStmt *stmtAtLine(const StagedManifest &manifest,
                               std::size_t line) {
  for (const auto &s : manifest.stmts)
    if (s.lineIndex == line) return &s;
  return nullptr;
}

// The frag's body extent: lines between its own `{` (the first
// OpenBrace tok after the frag record — Newline and sig records may
// intervene, anything else means the decl has no body) and its own
// `}`. The `}` is provably the LAST line owned by the frag ordinal —
// owner tags are computed pre-pop, so nothing can be owned by a frag
// after its close.
std::pair<std::size_t, std::size_t> fragBodySpan(const StagedManifest &manifest,
                                                 const ManifestFrag &frag) {
  std::size_t open = manifest.lines.size();
  for (std::size_t i = frag.lineIndex + 1; i < manifest.lines.size(); ++i) {
    const auto &line = manifest.lines[i];
    if (line.kind == ManifestKind::Sig) continue;
    if (line.kind == ManifestKind::Tok) {
      const auto k = fieldN(line.raw, 1);
      if (k == "Newline") continue;
      if (k == "OpenBrace") {
        open = i;
        break;
      }
      return {0, 0}; // a non-brace tok kills pending — no body
    }
    return {0, 0}; // frag/sig-free decl records mean no body follows
  }
  if (open == manifest.lines.size()) return {0, 0};
  std::size_t close = manifest.lines.size();
  for (std::size_t i = manifest.lines.size(); i-- > open + 1;) {
    if (manifest.lines[i].owner == frag.ordinal) {
      close = i;
      break;
    }
  }
  if (close == manifest.lines.size()) return {0, 0};
  return {open + 1, close};
}

std::vector<BodyStmt> fragBody(const StagedManifest &manifest,
                               const ManifestFrag &frag) {
  const auto [lo, hi] = fragBodySpan(manifest, frag);
  std::vector<BodyStmt> out;
  if (lo >= hi) return out;
  std::size_t i = lo;
  while (i < hi) {
    const auto &line = manifest.lines[i];
    if (line.owner != frag.ordinal) {
      ++i;
      continue;
    }
    if (line.kind == ManifestKind::Stmt) {
      const auto *stmt = stmtAtLine(manifest, i);
      if (!stmt) {
        ++i;
        continue;
      }
      const auto [slo, shi] = stmtExtent(manifest, *stmt);
      BodyStmt b;
      b.letBinding = stmt->keyword == "let";
      b.name       = stmt->name;
      b.expr       = parseExpression(exprTokens(manifest, slo, shi));
      out.push_back(std::move(b));
      i = shi;
      continue;
    }
    if (line.kind == ManifestKind::Tok || line.kind == ManifestKind::Op) {
      const auto k = line.kind == ManifestKind::Tok ? fieldN(line.raw, 1)
                                                    : std::string_view{};
      if (k == "Newline") {
        ++i;
        continue;
      }
      // Raw run: consecutive tok/op lines owned by the frag, stopping
      // at Newline or any non-extent record.
      std::size_t j = i;
      while (j < hi) {
        const auto &l2 = manifest.lines[j];
        if (l2.owner != frag.ordinal ||
            (l2.kind != ManifestKind::Tok && l2.kind != ManifestKind::Op))
          break;
        if (l2.kind == ManifestKind::Tok && fieldN(l2.raw, 1) == "Newline")
          break;
        ++j;
      }
      BodyStmt b;
      auto toks = exprTokens(manifest, i, j);
      // `return` is a Keyword tok, not a stmt record — it leads the
      // result expression's extent and isn't an operand.
      if (!toks.empty() && toks.front().kind == "Keyword" &&
          toks.front().text == "return")
        toks.erase(toks.begin());
      b.expr = parseExpression(toks);
      out.push_back(std::move(b));
      i = j;
      continue;
    }
    ++i;
  }
  return out;
}

} // namespace

ManifestEmitResult materializeFragment(zigzag::ArenaManifold &arena,
                                       zigzag::vortex::VortexCore &core,
                                       zigzag::vortex::VortexVM &vm,
                                       MetaRuntime &meta,
                                       const StagedManifest &manifest,
                                       std::size_t fragIndex) {
  ManifestEmitResult result;
  if (fragIndex >= manifest.frags.size()) {
    result.error = "frag index out of range";
    return result;
  }
  const auto &frag = manifest.frags[fragIndex];
  result.label     = frag.name;
  const auto &dims = core.dims();
  EmitterState s{arena, core, vm, {}, {}, {}};

  // Parameters: the frag's sig record, parsed into (name, type) pairs —
  // the same shape inlang_emitter builds from the params cell.
  struct ParamDesc {
    std::string name;
    std::string typeName;
  };
  std::vector<ParamDesc> paramDescs;
  for (const auto &sig : manifest.sigs) {
    if (sig.owner != frag.ordinal) continue;
    const auto parsed = parseSignatureText(sig.text);
    if (parsed.shape == SigShape::Params) {
      for (const auto &p : parsed.params) {
        paramDescs.push_back({p.name, p.type});
        const auto nameCell = s.track(arena.makeCell(p.name));
        const auto slotCell = s.track(arena.makeCell());
        const auto resOp    = s.mintOp(OpcodeKind::Resolve);
        s.bindIn(resOp, nameCell);
        s.bindOut(resOp, slotCell);
        s.env[p.name] = slotCell;
      }
    }
    break; // one sig per frag — first owner match wins
  }

  // Body: let-bindings populate env; the final statement's expression
  // is the fragment result. Anything else is refused, not skipped.
  const auto body = fragBody(manifest, frag);
  if (body.empty()) {
    result.error = "fragment has no body statements";
    return result;
  }
  CellRef resultSlot = noCell;
  for (std::size_t i = 0; i < body.size(); ++i) {
    const auto &stmt = body[i];
    std::string err;
    const auto slot = emitExpr(s, stmt.expr.root, err);
    if (slot == noCell) {
      result.error = std::format("{} in frag {}", err, frag.name);
      return result;
    }
    if (stmt.letBinding) {
      s.env[stmt.name] = slot;
      if (i + 1 == body.size())
        resultSlot = slot; // trailing let yields its value
    } else {
      if (i + 1 != body.size()) {
        result.error = std::format(
            "expression statement before final result in frag {}", frag.name);
        return result;
      }
      resultSlot = slot;
    }
  }
  if (resultSlot == noCell) {
    result.error = "fragment produced no result slot";
    return result;
  }

  // Epilogue + spec cell — the same shape runInlangEmitter writes:
  // produced flag, Value op, Return, then the +d.vars record and the
  // +d.grab params / +d.refs body-cell wings.
  const auto prodCell     = s.track(arena.makeScalarCell(false));
  const auto zeroCell     = s.track(arena.makeScalarCell(std::int64_t{0}));
  const auto minusOneCell = s.track(arena.makeScalarCell(std::int64_t{-1}));
  const auto trueVal      = s.track(arena.makeScalarCell(true));
  const auto tmpSuccess   = s.track(arena.makeCell());

  const auto setProd = s.mintOp(OpcodeKind::Value);
  s.bindIn(setProd, prodCell);
  s.bindIn(setProd, zeroCell);
  s.bindIn(setProd, minusOneCell);
  s.bindIn(setProd, trueVal);
  s.bindOut(setProd, tmpSuccess);

  std::ignore = s.mintOp(OpcodeKind::Return);

  const auto spec   = arena.makeCell(result.label);
  const auto addVar = [&](std::string_view key, CellRef val) {
    const auto rec = varsRecord(arena, core, spec, key, true);
    if (rec) {
      zigzag::expectWritten(arena.link(*rec, dims.values, Posward, val));
    }
  };

  const auto entryOp = s.opChain.front();
  addVar("entry", arena.makeScalarCell(static_cast<std::int64_t>(entryOp)));
  addVar("result_slot",
         arena.makeScalarCell(static_cast<std::int64_t>(resultSlot)));
  addVar("produced_slot",
         arena.makeScalarCell(static_cast<std::int64_t>(prodCell)));

  std::string resType = "Int";
  for (const auto &sig : manifest.sigs) {
    if (sig.owner != frag.ordinal) continue;
    const auto parsed = parseSignatureText(sig.text);
    if (parsed.shape == SigShape::Params && !parsed.type.empty())
      resType = parsed.type;
    break;
  }
  addVar("result_type", arena.makeCell(resType));
  addVar("pure", arena.makeScalarCell(std::int64_t{1}));
  addVar("closed", arena.makeScalarCell(std::int64_t{1}));

  CellRef pTail = noCell;
  for (const auto &p : paramDescs) {
    const auto pCell = arena.makeCell(p.name);
    zigzag::expectWritten(
        arena.link(pCell, dims.values, Posward, arena.makeCell(p.typeName)));
    if (pTail == noCell) {
      zigzag::expectWritten(arena.link(spec, dims.grab, Posward, pCell));
    } else {
      zigzag::expectWritten(arena.link(pTail, dims.step, Posward, pCell));
    }
    pTail = pCell;
  }

  const auto refsDim = core.findOrMintDimension("d.refs");
  CellRef rTail      = noCell;
  for (const auto c : s.bodyCells) {
    const auto r = arena.makeScalarCell(static_cast<std::int64_t>(c));
    if (rTail == noCell) {
      zigzag::expectWritten(arena.link(spec, refsDim, Posward, r));
    } else {
      zigzag::expectWritten(arena.link(rTail, dims.step, Posward, r));
    }
    rTail = r;
  }

  const auto head = meta.buildFragmentFromSpec(spec);
  if (!head) {
    result.error = "buildFragmentFromSpec failed";
    return result;
  }
  const auto val = meta.validate(*head);
  if (!val.ok) {
    result.error = std::format("validation failed: {}", val.detail);
    return result;
  }
  const auto reg = meta.registerCode(*head);
  if (!reg) {
    result.error = std::format("registerCode failed: {}", reg.error());
    return result;
  }
  result.ok   = true;
  result.head = *head;
  return result;
}

} // namespace xanadu::vagent
