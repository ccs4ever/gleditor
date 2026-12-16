#include "common/xanadu/vagent/materialize.hpp"

#include <algorithm>
#include <charconv>
#include <format>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include "common/xanadu/vagent/bootstrap.hpp"
#include "common/xanadu/vagent/cell_path.hpp"
#include "common/xanadu/vagent/expr.hpp"
#include "common/xanadu/vagent/marshal.hpp"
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
  // name → type-head ("List", "Map", "Str", …) for index dispatch —
  // sig params carry their declared type; lets infer from literal RHS.
  std::map<std::string, std::string> types;
  // The bind-set roots `program()`/`agent_cell()` resolve to — filled
  // from the MetaRuntime's binds at materializeFragment entry.
  CellRef programRoot{noCell};
  CellRef agentRoot{noCell};
  // Body-phase impurity for the spec's `pure` var — meta.cpp's
  // kImpure set. emitBody flips false before the epilogue so the
  // epilogue's own Value op doesn't flag every fragment impure.
  bool emitBody{true};
  bool impure{false};
  // The fragment's Fail op — scan builtins bind a ref-box naming it as
  // their failure target. Minted unchained: it is a jump target, not a
  // sequential op (compiler.cpp's cells_->fail).
  CellRef failOp_{noCell};
  // name → registered head for user `def` calls — filled from
  // materializeFragment's callTargets; builtins always win first.
  const std::map<std::string, CellRef> *callTargets{nullptr};
  // Import-alias resolution — alias or full path → "std:<module>".
  // Derived from the manifest's own `import` frags in
  // materializeFragment, mirroring decls.cpp's moduleAliases_ build.
  std::unordered_map<std::string, std::string> moduleAliases;
  // Every runtime-value cell produced so far — emitExpr results and
  // parameter slots. A user call spills them (#BIND before RunCall,
  // #RESOLVE after RunResume) exactly as compiler.cpp's spillSet does
  // for its temps_; literals over-spill harmlessly.
  std::vector<CellRef> spillCells;
  std::size_t spillSite{0};
  // `if` lowering (compiler.cpp's Choice/ChoiceDepth/Cut/gate shape):
  // the else arm's end Jump targets "whatever op mints next" — the
  // linear chain's natural continuation — so its input binds defer
  // until the next mintNamedOp flushes pendingJoin.
  std::vector<CellRef> pendingJoin;
  // Arm entries are jump/backtrack targets, not spin continuations:
  // rawNextMint makes the next mintNamedOp skip its spin link, and
  // mintCapture records which op that was (arm entry for Choice/Cut).
  bool rawNextMint{false};
  CellRef *mintCapture{nullptr};

  CellRef failOp() {
    if (failOp_ == noCell) failOp_ = track(vm.mintOpcode(OpcodeKind::Fail));
    return failOp_;
  }

  CellRef track(CellRef c) {
    bodyCells.push_back(c);
    return c;
  }

  CellRef mintOp(OpcodeKind kind) { return mintNamedOp(kind, {}); }

  // mintOp with caller-chosen content — the `#`-dispatch label a
  // host-call Nop carries so VortexStdLib::call keys on it.
  CellRef mintNamedOp(OpcodeKind kind, std::string_view label) {
    return mintImpl(kind, label, true);
  }

  // A jump/backtrack target op — minted into opChain but never
  // spin-linked (its control arrives by reference, not fallthrough).
  CellRef mintOpRaw(OpcodeKind kind) { return mintImpl(kind, {}, false); }

  CellRef mintImpl(OpcodeKind kind, std::string_view label, bool spin) {
    if (emitBody &&
        (kind == OpcodeKind::Link || kind == OpcodeKind::Break ||
         kind == OpcodeKind::New || kind == OpcodeKind::Value ||
         kind == OpcodeKind::Splice || kind == OpcodeKind::ScanPush ||
         kind == OpcodeKind::ScanPop || kind == OpcodeKind::ScanTab ||
         kind == OpcodeKind::ScanMove))
      impure = true;
    const auto op = track(vm.mintOpcode(kind, label));
    // Deferred joins resolve against the next minted op — the linear
    // chain's continuation is whatever executes after the `if`.
    for (const auto jump : pendingJoin) {
      bindIn(jump, refCell(op));
    }
    pendingJoin.clear();
    if (rawNextMint) {
      rawNextMint = false;
      if (mintCapture) {
        *mintCapture = op;
        mintCapture  = nullptr;
      }
    } else if (spin && !opChain.empty()) {
      zigzag::expectWritten(
          arena.link(opChain.back(), core.dims().spin, Posward, op));
    }
    opChain.push_back(op);
    return op;
  }

  // Posward spin link between two already-minted ops — the deferred
  // half of `if`'s Cut→then-entry edge, bound once the arm's first op
  // exists.
  void spinLink(CellRef from, CellRef to) {
    zigzag::expectWritten(arena.link(from, core.dims().spin, Posward, to));
  }

  // A control target binds the instruction itself: bindInput's slot is the
  // reference cell that names it, so Branch/Jump/Choice need no number.
  CellRef refCell(CellRef target) { return target; }

  // The host-call form compiler.cpp's hostCall emits: a Nop whose
  // content is the `#`-dispatch label, argument cells on the input
  // wing in order, the result on the output wing.
  CellRef hostCall(std::string_view label, std::span<const CellRef> args) {
    const auto out = track(arena.makeCell());
    const auto op  = mintNamedOp(OpcodeKind::Nop, label);
    for (const auto arg : args) bindIn(op, arg);
    bindOut(op, out);
    return out;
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

CellRef emitExpr(EmitterState &s, const ExprParse &p, const ManifestExpr &e,
                 std::string &err);
CellRef emitIf(EmitterState &s, const ExprParse &p, const ManifestExpr &e,
               std::string &err);
CellRef emitSafeNav(EmitterState &s, const ExprParse &p, const ManifestExpr &e,
                    std::string &err);
CellRef emitSoftUnwrap(EmitterState &s, const ExprParse &p,
                       const ManifestExpr &e, std::string &err);
CellRef emitHardUnwrap(EmitterState &s, const ExprParse &p,
                       const ManifestExpr &e, std::string &err);
CellRef emitAlternation(EmitterState &s, const ExprParse &p,
                        const ManifestExpr &e, std::string &err);
CellRef emitConjunction(EmitterState &s, const ExprParse &p,
                        const ManifestExpr &e, std::string &err);
CellRef emitScanChoice(EmitterState &s, const ExprParse &p,
                       const ManifestExpr &e, std::string &err);
CellRef emitExprNode(EmitterState &s, const ExprParse &p, const ManifestExpr &e,
                     std::string &err);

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
  if (op == "and") return OpcodeKind::And;
  if (op == "or") return OpcodeKind::Or;
  known = false;
  return OpcodeKind::Nop;
}

CellRef emitUnary(EmitterState &s, const ExprParse &p, const ManifestExpr &e,
                  std::string &err) {
  const auto operand = emitExpr(s, p, e.args.at(0), err);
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

bool isComparison(OpcodeKind kind) {
  return kind == OpcodeKind::Eq || kind == OpcodeKind::Neq ||
         kind == OpcodeKind::Lt || kind == OpcodeKind::Lte ||
         kind == OpcodeKind::Gt || kind == OpcodeKind::Gte;
}

CellRef resultWrite(EmitterState &s, CellRef result, CellRef val);

CellRef emitBinary(EmitterState &s, const ExprParse &p, const ManifestExpr &e,
                   std::string &err) {
  // Goal operators before the scalar table: `|`/`&` are ordered
  // choice/conjunction over the Choice/Fail substrate, not logical
  // And/Or — `and`/`or` keywords keep those (compiler.cpp's Binary
  // arms). `?` is the scan-choice form of the same substrate.
  // Host-call forms (`??`, ranges) precede both.
  if (e.op == "|") return emitAlternation(s, p, e, err);
  if (e.op == "&") return emitConjunction(s, p, e, err);
  if (e.op == "?") return emitScanChoice(s, p, e, err);
  // Host-call forms before the scalar opcode table: `??` is Opt
  // inspection and `to`/`..` materialize a List<Int> — neither is a
  // scalar op (compiler.cpp's emitOptOp / Range arms).
  if (e.op == "??" && e.args.size() == 2) {
    const auto opt = emitExpr(s, p, e.args[0], err);
    if (opt == noCell) return noCell;
    const auto fall = emitExpr(s, p, e.args[1], err);
    if (fall == noCell) return noCell;
    const CellRef in[2] = {opt, fall};
    return s.hostCall("#OPT_COALESCE", in);
  }
  if ((e.op == "to" || e.op == "..") &&
      (e.args.size() == 2 || e.args.size() == 3)) {
    const auto lo = emitExpr(s, p, e.args[0], err);
    if (lo == noCell) return noCell;
    const auto hi = emitExpr(s, p, e.args[1], err);
    if (hi == noCell) return noCell;
    CellRef step = s.track(s.arena.makeScalarCell(std::int64_t{1}));
    if (e.args.size() == 3) {
      step = emitExpr(s, p, e.args[2], err);
      if (step == noCell) return noCell;
    }
    const CellRef in[3] = {lo, hi, step};
    return s.hostCall("#RANGE_LIST", in);
  }
  bool known      = false;
  const auto kind = binaryOpcode(e.op, known);
  if (!known) {
    err = std::format("unsupported binary op {}", e.op);
    return noCell;
  }
  const auto left = emitExpr(s, p, e.args.at(0), err);
  if (left == noCell) return noCell;
  const auto right = emitExpr(s, p, e.args.at(1), err);
  if (right == noCell) return noCell;
  const auto out = s.track(s.arena.makeCell());
  const auto op  = s.mintOp(kind);
  s.bindIn(op, left);
  s.bindIn(op, right);
  s.bindOut(op, out);
  if (!isComparison(kind)) return out;
  // A comparison is a goal check, not a Bool producer: it yields its
  // right operand or fails (compiler.cpp's comparison arm). The Bool
  // from the compare op only steers a Branch — truthy writes the right
  // operand to the result, falsy spins to Jump(Fail). Everything that
  // consumes a comparison (`if`, `while`, guards, `&`) then needs no
  // Bool gate of its own, which boolGate's comparison carve-out assumes.
  const auto result = s.track(s.arena.makeCell());
  const auto branch = s.mintOp(OpcodeKind::Branch);
  s.bindIn(branch, out);
  const auto failJump = s.mintOp(OpcodeKind::Jump);
  s.bindIn(failJump, s.refCell(s.failOp()));
  CellRef writeEntry = noCell;
  s.rawNextMint      = true;
  s.mintCapture      = &writeEntry;
  resultWrite(s, result, right);
  if (writeEntry == noCell) writeEntry = s.opChain.back();
  s.bindIn(branch, s.refCell(writeEntry));
  return result;
}

CellRef emitLiteral(EmitterState &s, const ManifestExpr &e, std::string &err) {
  const auto &t = e.text;
  // Literals are tracked like inlang's lit.* arms — the spec's refs
  // wing must cover every cell the fragment can reach, result_slot
  // included.
  if (t == "true") return s.track(s.arena.makeScalarCell(true));
  if (t == "false") return s.track(s.arena.makeScalarCell(false));
  // `none` is the canonical empty-Option term — a cell holding the
  // noneCell ref, not a "none" text cell (compiler.cpp's optNoneCell).
  if (t == "none")
    return s.track(
        s.arena.makeScalarCell(static_cast<std::int64_t>(s.core.noneCell())));
  if (t.size() >= 2 && t.front() == '"' && t.back() == '"')
    return s.track(textCell(s.arena, t.substr(1, t.size() - 2)));
  // Integer digits only — the .vagent lexer has no float literal kind.
  if (!t.empty() && std::all_of(t.begin(), t.end(),
                                [](char c) { return c >= '0' && c <= '9'; })) {
    std::int64_t v       = 0;
    const auto [ptr, ec] = std::from_chars(t.data(), t.data() + t.size(), v);
    if (ec != std::errc{} || ptr != t.data() + t.size()) {
      err = std::format("integer literal '{}' out of range", t);
      return noCell;
    }
    return s.track(s.arena.makeScalarCell(v));
  }
  // Float/Duration/MicroVersion toks parse as Literal but have no
  // scalar-cell lowering yet — refuse rather than degrade to text.
  err = std::format("literal '{}' unsupported", t);
  return noCell;
}

// §5.2 caller-save spill names — `#f<site>.<index>` carries characters
// no surface identifier admits, so a spill can never alias a declared
// local or an earlier callsite's spill on the same vars chain.
std::string spillName(std::size_t site, std::size_t index) {
  return "#f" + std::to_string(site) + "." + std::to_string(index);
}

// The RunCall/RunResume pair plus §5.2 caller-save shared by every
// callsite whose callee resolves to a head at run time — user `def`s
// (compile-time head in `box`) and `run` (§6.2's dynamic operand).
// Args must already be staged: `argsRankRef` is the reference() cell
// naming a rank whose +d.grab/+d.step walk carries the values, the
// parameterCells convention. Spill saves the pre-callsite value cells
// through #BIND ops ahead of RunCall and restores them through
// #RESOLVE ops behind RunResume; callee purity isn't cheaply knowable
// so the fragment specs impure — pure=0 is always valid.
CellRef emitCallOps(EmitterState &s, CellRef box, CellRef argsRankRef,
                    std::size_t spillMark) {
  const auto failRef =
      s.track(s.arena.makeScalarCell(static_cast<std::int64_t>(s.failOp())));
  const auto entryDim = s.track(s.arena.makeScalarCell(
      static_cast<std::int64_t>(s.core.findOrMintDimension("d.entry"))));

  // Spill saves — the pre-callsite value cells in mint order, ahead of
  // RunCall in the spin chain.
  const auto site = s.spillSite++;
  for (std::size_t i = 0; i < spillMark; ++i) {
    const auto nm = s.track(textCell(s.arena, spillName(site, i)));
    const auto op = s.mintOp(OpcodeKind::Bind);
    s.bindIn(op, nm);
    s.bindIn(op, s.spillCells[i]);
    s.bindOut(op, s.track(s.arena.makeCell()));
  }
  s.impure = true;

  const auto runCall = s.mintOp(OpcodeKind::RunCall);
  s.bindIn(runCall, box);
  s.bindIn(runCall, entryDim);
  s.bindIn(runCall, failRef);
  s.bindIn(runCall, argsRankRef);

  const auto runResume = s.mintOp(OpcodeKind::RunResume);
  const auto out       = s.track(s.arena.makeCell());
  s.bindIn(runResume, box);
  s.bindIn(runResume, failRef);
  s.bindOut(runResume, out);

  // Spill restores — #RESOLVE each spill name back into its cell,
  // behind RunResume so the callee's frame writes land first.
  for (std::size_t i = 0; i < spillMark; ++i) {
    const auto nm = s.track(textCell(s.arena, spillName(site, i)));
    const auto op = s.mintOp(OpcodeKind::Resolve);
    s.bindIn(op, nm);
    s.bindOut(op, s.spillCells[i]);
  }
  return out;
}

// `f(args…)` — a call to an already-registered fragment head, the
// emitMemberCall shape with a compile-time head instead of a module
// symbol: args stage left-to-right on +d.grab/+d.step, then emitCallOps
// emits the RunCall/RunResume pair and the spill.
CellRef emitUserCall(EmitterState &s, std::string_view name,
                     std::span<const CellRef> args, std::size_t spillMark,
                     std::string &err) {
  const auto it = s.callTargets->find(std::string{name});
  if (it == s.callTargets->end()) {
    err = std::format("call to '{}' unsupported", name);
    return noCell;
  }
  const auto head     = it->second;
  const auto argsRank = s.track(s.arena.makeCell());
  for (std::size_t i = 0; i < args.size(); ++i) {
    if (i == 0)
      zigzag::expectWritten(
          s.arena.link(argsRank, s.core.dims().grab, Posward, args[i]));
    else
      zigzag::expectWritten(
          s.arena.link(args[i - 1], s.core.dims().step, Posward, args[i]));
  }
  const auto box =
      s.track(s.arena.makeScalarCell(static_cast<std::int64_t>(head)));
  const auto argsRankRef =
      s.track(s.arena.makeScalarCell(static_cast<std::int64_t>(argsRank)));
  return emitCallOps(s, box, argsRankRef, spillMark);
}

// `run(operand)` / `run(operand, [args…])` — §6.2's dynamic call:
// the operand evaluates to a head-valued cell, so RunCall resolves
// head→entry at run time and no callTargets entry is needed. The
// args list literal's rank already carries the +d.grab/+d.step walk
// emitList builds — it doubles as the staged-args rank.
CellRef emitRunCall(EmitterState &s, const ManifestExpr &e,
                    std::span<const CellRef> args, std::size_t spillMark,
                    std::string &err) {
  // e.args = [run, operand] or [run, operand, argsList]; `args` holds
  // the emitted operand cells in the same order.
  CellRef argsRankRef;
  if (args.size() == 2) {
    if (e.args[2].kind != ManifestExprKind::List) {
      err = "'run' args must be a list literal";
      return noCell;
    }
    argsRankRef = args[1]; // emitList's reference(head) — the rank ref
  } else if (args.size() == 1) {
    const auto argsRank = s.track(s.arena.makeCell());
    argsRankRef =
        s.track(s.arena.makeScalarCell(static_cast<std::int64_t>(argsRank)));
  } else {
    err = "'run' takes an operand and an optional args list";
    return noCell;
  }
  return emitCallOps(s, args[0], argsRankRef, spillMark);
}

// std:map's method surface — `m.get(k)`/`m.set(k,v)`/`m.has(k)`/
// `m.keys()`/`m.len()` lower to the #MAP_* host calls with the
// receiver prepended (compiler.cpp's mapMethod table; userArity counts
// the method's own args).
struct MapMethodSpec {
  std::string_view label;
  int userArity;
  std::string_view resultType;
};
constexpr std::pair<std::string_view, MapMethodSpec> kMapMethods[] = {
    {"get", {"#MAP_GET", 1, "Opt"}},  {"set", {"#MAP_SET", 2, "Map"}},
    {"has", {"#MAP_HAS", 1, "Bool"}}, {"keys", {"#MAP_KEYS", 0, "List"}},
    {"len", {"#MAP_LEN", 0, "Int"}},
};

const MapMethodSpec *mapMethodSpec(std::string_view name) {
  for (const auto &[n, m] : kMapMethods)
    if (n == name) return &m;
  return nullptr;
}

// The unqualified stdlib exports — compiler.cpp's bareStdlibCall
// table: `import std:map (get)` then `get(m, k)` lowers to the same
// # host call. `arity` counts all operands (the map ops take the map
// as arg0 here — no receiver prepend).
struct StdCallSpec {
  std::string_view name;
  std::string_view label;
  int arity;
  std::string_view resultType;
};
constexpr StdCallSpec kStdCalls[] = {
    {"get", "#MAP_GET", 2, "Opt"},
    {"set", "#MAP_SET", 3, "Map"},
    {"has", "#MAP_HAS", 2, "Bool"},
    {"keys", "#MAP_KEYS", 1, "List"},
    {"len", "#MAP_LEN", 1, "Int"},
    {"create", "#MAP_CREATE", 0, "Map"},
    {"text_of", "#ZZ_TEXT_OF", 1, "Str"},
    {"set_text", "#ZZ_SET_TEXT", 2, ""},
    {"set_value", "#ZZ_SET_VALUE", 2, ""},
    {"resolve_dim", "#ZZ_RESOLVE_DIM", 1, "Cell"},
    {"promote", "#ZZ_PROMOTE", 2, "Opt"},
    {"lca", "#HYPER_LCA", 2, "MicroVersion"},
    {"path", "#HYPER_PATH", 2, "List"},
    {"is_ancestor_of", "#HYPER_IS_ANCESTOR_OF", 2, "Bool"},
    {"depth", "#HYPER_DEPTH", 1, "Int"},
    {"jump_ancestor", "#HYPER_JUMP_ANCESTOR", 2, "Opt"},
    {"parent", "#HYPER_PARENT", 1, "Opt"},
    {"next", "#HYPER_NEXT", 1, "Opt"},
    {"children", "#HYPER_CHILDREN", 1, "List"},
    {"branch", "#HYPER_BRANCH", 3, "MicroVersion"},
    {"branch_letters", "#HYPER_BRANCH_LETTERS", 1, "Str"},
    {"latest", "#HYPER_LATEST", 1, "MicroVersion"},
    {"head", "#HYPER_HEAD", 1, "MicroVersion"},
    {"heads", "#HYPER_HEADS", 0, "List"},
    {"repoint_head", "#HYPER_REPOINT_HEAD", 2, ""},
    {"to_str", "#HYPER_TO_STR", 1, "Str"},
    {"parse", "#HYPER_PARSE", 1, "MicroVersion"},
};

const StdCallSpec *stdCallSpec(std::string_view name) {
  for (const auto &c : kStdCalls)
    if (c.name == name) return &c;
  return nullptr;
}

// Qualified `std:<module>.<export>` callees — compiler.cpp's
// moduleCall table, keyed "module/symbol". `arity` counts all call
// operands; the std:map set form gets its marks operand appended by
// the caller like every other #MAP_SET site.
struct ModuleCallSpec {
  std::string_view label;
  int arity;
  std::string_view resultType;
};
constexpr std::pair<std::string_view, ModuleCallSpec> kModuleCalls[] = {
    // std:map — the P37/P39 tree map.
    {"std:map/create", {"#MAP_CREATE", 0, "Map"}},
    {"std:map/get", {"#MAP_GET", 2, "Opt"}},
    {"std:map/set", {"#MAP_SET", 3, "Map"}},
    {"std:map/has", {"#MAP_HAS", 2, "Bool"}},
    {"std:map/keys", {"#MAP_KEYS", 1, "List"}},
    {"std:map/len", {"#MAP_LEN", 1, "Int"}},
    // std:zigzag — the cell-space primitives.
    {"std:zigzag/make_cell", {"#ZZ_MAKE_CELL", 1, "Cell"}},
    {"std:zigzag/text_of", {"#ZZ_TEXT_OF", 1, "Str"}},
    {"std:zigzag/set_text", {"#ZZ_SET_TEXT", 2, ""}},
    {"std:zigzag/set_value", {"#ZZ_SET_VALUE", 2, ""}},
    {"std:zigzag/resolve_dim", {"#ZZ_RESOLVE_DIM", 1, "Cell"}},
    {"std:zigzag/promote", {"#ZZ_PROMOTE", 2, "Opt"}},
    {"std:zigzag/follow", {"#ZZ_FOLLOW", 2, "Opt"}},
    {"std:zigzag/set_link", {"#ZZ_SET_LINK", 3, "Bool"}},
    {"std:zigzag/int_of", {"#ZZ_INT_OF", 1, "Opt"}},
    {"std:zigzag/step", {"#ZZ_STEP", 2, "Cell"}},
    {"std:zigzag/insert", {"#ZZ_INSERT", 3, "Cell"}},
    {"std:zigzag/unlink", {"#ZZ_UNLINK", 3, "Bool"}},
    {"std:zigzag/link", {"#ZZ_LINK", 3, "Bool"}},
    {"std:zigzag/delete", {"#ZZ_DELETE", 1, "Bool"}},
    {"std:zigzag/clone_chain", {"#ZZ_CLONE_CHAIN", 1, "Cell"}},
    {"std:zigzag/duplicate", {"#ZZ_DUPLICATE", 1, "Cell"}},
    // std:hypertime — the MicroVersion algebra.
    {"std:hypertime/lca", {"#HYPER_LCA", 2, "MicroVersion"}},
    {"std:hypertime/path", {"#HYPER_PATH", 2, "List"}},
    {"std:hypertime/is_ancestor_of", {"#HYPER_IS_ANCESTOR_OF", 2, "Bool"}},
    {"std:hypertime/depth", {"#HYPER_DEPTH", 1, "Int"}},
    {"std:hypertime/jump_ancestor", {"#HYPER_JUMP_ANCESTOR", 2, "Opt"}},
    {"std:hypertime/parent", {"#HYPER_PARENT", 1, "Opt"}},
    {"std:hypertime/next", {"#HYPER_NEXT", 1, "Opt"}},
    {"std:hypertime/children", {"#HYPER_CHILDREN", 1, "List"}},
    {"std:hypertime/branch", {"#HYPER_BRANCH", 3, "MicroVersion"}},
    {"std:hypertime/branch_letters", {"#HYPER_BRANCH_LETTERS", 1, "Str"}},
    {"std:hypertime/latest", {"#HYPER_LATEST", 1, "MicroVersion"}},
    {"std:hypertime/head", {"#HYPER_HEAD", 1, "MicroVersion"}},
    {"std:hypertime/heads", {"#HYPER_HEADS", 0, "List"}},
    {"std:hypertime/repoint_head", {"#HYPER_REPOINT_HEAD", 2, ""}},
    {"std:hypertime/to_str", {"#HYPER_TO_STR", 1, "Str"}},
    {"std:hypertime/parse", {"#HYPER_PARSE", 1, "MicroVersion"}},
};

const ModuleCallSpec *moduleCallSpec(std::string_view module,
                                     std::string_view symbol) {
  const auto key = std::string{module} + "/" + std::string{symbol};
  for (const auto &[k, c] : kModuleCalls)
    if (k == key) return &c;
  return nullptr;
}

void appendMapSetMarks(EmitterState &s, const ManifestExpr &call,
                       std::vector<CellRef> &operands);

// `std:<module>.<export>(args…)` and `alias.<export>(args…)` — the
// callee's base is a module-qualified Identifier (its text contains
// ':') or an import alias the caller resolved through moduleAliases.
// Operands are the call args in order — no receiver prepend, unlike
// the method form.
CellRef emitModuleCall(EmitterState &s, const ExprParse &p,
                       const ManifestExpr &e, std::string_view module,
                       std::string &err) {
  const auto &callee = e.args.front();
  const auto *spec   = moduleCallSpec(module, callee.text);
  if (!spec) {
    err = std::format("module call '{}.{}' unsupported", module, callee.text);
    return noCell;
  }
  const auto arity = e.args.size() - 1;
  if (static_cast<int>(arity) != spec->arity) {
    err = std::format("'{}' takes {} argument{}", callee.text, spec->arity,
                      spec->arity == 1 ? "" : "s");
    return noCell;
  }
  std::vector<CellRef> operands;
  operands.reserve(arity);
  for (std::size_t i = 1; i < e.args.size(); ++i) {
    const auto slot = emitExpr(s, p, e.args[i], err);
    if (slot == noCell) return noCell;
    operands.push_back(slot);
  }
  if (spec->label == "#MAP_SET") appendMapSetMarks(s, e, operands);
  return s.hostCall(spec->label, operands);
}

std::string inferType(const ManifestExpr &e);

// payloadMayBeCellRef's type-head approximation: definite scalars
// don't mark; everything else — cell-ish types, Opt, untyped — marks
// conservatively like compiler.cpp's Any/Bottom arms.
bool mayBeCellRef(const ManifestExpr &e, EmitterState &s) {
  auto t = inferType(e);
  if (t.empty() && e.kind == ManifestExprKind::Ident) {
    if (const auto it = s.types.find(e.text); it != s.types.end())
      t = it->second;
  }
  if (t.empty()) return true;
  return t != "Int" && t != "Float" && t != "Str" && t != "Bool" &&
         t != "MicroVersion" && t != "Range";
}

// `#MAP_SET`'s P39 marks bitmask — compiler-computed, appended after
// the user operands. bit0: key may be a cell ref; bit1: value ditto.
// The key/value are always the call's last two arguments in every
// set form (method `m.set(k,v)`, qualified `std:map.set(m,k,v)`, bare
// `set(m,k,v)`), so the expr indices differ per shape but the tail
// rule doesn't.
void appendMapSetMarks(EmitterState &s, const ManifestExpr &call,
                       std::vector<CellRef> &operands) {
  if (operands.size() < 3 || call.args.size() < 3) return;
  const auto n     = call.args.size();
  const auto marks = s.track(s.arena.makeScalarCell(
      static_cast<std::int64_t>((mayBeCellRef(call.args[n - 2], s) ? 1 : 0) |
                                (mayBeCellRef(call.args[n - 1], s) ? 2 : 0))));
  operands.push_back(marks);
}

// `recv.method(args…)` — the std:map method surface. The receiver
// must be a Map-typed binding; the method's own args follow it as
// host-call operands.
CellRef emitMapMethodCall(EmitterState &s, const ExprParse &p,
                          const ManifestExpr &e, std::string &err) {
  const auto &callee = e.args.front();
  const auto &recv   = callee.args.front();
  const auto *spec   = mapMethodSpec(callee.text);
  if (!spec) {
    err = "member/module callees unsupported";
    return noCell;
  }
  const auto arity = e.args.size() - 1;
  if (static_cast<int>(arity) != spec->userArity) {
    err = std::format("'{}' takes {} argument{}", callee.text, spec->userArity,
                      spec->userArity == 1 ? "" : "s");
    return noCell;
  }
  std::string rtype;
  if (const auto it = s.types.find(recv.text); it != s.types.end())
    rtype = it->second;
  if (rtype != "Map") {
    err = std::format("method '{}' on {} base", callee.text,
                      rtype.empty() ? "untyped" : rtype);
    return noCell;
  }
  const auto rit = s.env.find(recv.text);
  if (rit == s.env.end()) {
    err = std::format("unbound receiver '{}'", recv.text);
    return noCell;
  }
  std::vector<CellRef> operands;
  operands.reserve(arity + 2);
  operands.push_back(rit->second);
  for (std::size_t i = 1; i < e.args.size(); ++i) {
    const auto slot = emitExpr(s, p, e.args[i], err);
    if (slot == noCell) return noCell;
    operands.push_back(slot);
  }
  if (spec->label == "#MAP_SET") appendMapSetMarks(s, e, operands);
  return s.hostCall(spec->label, operands);
}

// `name(args…)` — the builtin-call subset compiler.cpp's
// emitBuiltinCall lowers to scalar ops and one host call. The callee
// must be a bare identifier; member/module callees, `run`, the scan
// builtins and the cell-program specials stay named refusals.
CellRef emitCall(EmitterState &s, const ExprParse &p, const ManifestExpr &e,
                 std::string &err) {
  const auto &callee = e.args.front();
  // `recv.method(…)` — Access callees split on the base: a
  // module-qualified Identifier (`std:map`, text contains ':') is a
  // qualified export call; anything else is the map-method surface.
  if (callee.kind == ManifestExprKind::Access && !callee.args.empty() &&
      callee.args.front().kind == ManifestExprKind::Ident) {
    const auto &base = callee.args.front().text;
    // compiler.cpp's moduleCallee order: a ':'-qualified base or an
    // import alias resolves to a module call BEFORE the map-method
    // dispatch sees the receiver.
    if (base.find(':') != std::string::npos)
      return emitModuleCall(s, p, e, base, err);
    if (const auto alias = s.moduleAliases.find(base);
        alias != s.moduleAliases.end())
      return emitModuleCall(s, p, e, alias->second, err);
    return emitMapMethodCall(s, p, e, err);
  }
  if (callee.kind != ManifestExprKind::Ident) {
    err = "member/module callees unsupported";
    return noCell;
  }
  const auto &name = callee.text;
  const auto arity = e.args.size() - 1;
  // Spill snapshot before the arg loop — the call's own arg/result
  // temps mint after this point and stay out of the spill, matching
  // spillSet's callsite-entry snapshot.
  const auto spillMark = s.spillCells.size();
  std::vector<CellRef> args;
  args.reserve(arity);
  for (std::size_t i = 1; i < e.args.size(); ++i) {
    const auto slot = emitExpr(s, p, e.args[i], err);
    if (slot == noCell) return noCell;
    args.push_back(slot);
  }
  const auto need = [&](std::size_t n) {
    if (arity == n) return true;
    err = std::format("'{}' takes {} argument{}", name, n, n == 1 ? "" : "s");
    return false;
  };
  const auto opN = [&](OpcodeKind kind, std::span<const CellRef> ins) {
    const auto out = s.track(s.arena.makeCell());
    const auto op  = s.mintOp(kind);
    for (const auto in : ins) s.bindIn(op, in);
    s.bindOut(op, out);
    return out;
  };
  const auto scalar = [&](std::int64_t v) {
    return s.track(s.arena.makeScalarCell(v));
  };

  // `head_of(e)` is the identity arm — the argument slot is the value.
  if (name == "head_of") {
    if (!need(1)) return noCell;
    return args[0];
  }
  // `bool_not` shares the #BOOL_NOT host op with std:logic's export —
  // the strict {0,1} flip lives at the Vortex layer.
  if (name == "bool_not") {
    if (!need(1)) return noCell;
    const CellRef in[1] = {args[0]};
    return s.hostCall("#BOOL_NOT", in);
  }
  // 1→1 opcode builtins — emitBuiltinCall's unary arm.
  static constexpr std::pair<std::string_view, OpcodeKind> kUnaryOps[] = {
      {"str_len", OpcodeKind::StrLen},
      {"int_to_str", OpcodeKind::IntToStr},
      {"str_to_int", OpcodeKind::StrToInt},
      {"abs", OpcodeKind::Abs},
      {"trim", OpcodeKind::Trim},
      {"to_lower", OpcodeKind::ToLower},
      {"to_upper", OpcodeKind::ToUpper},
  };
  for (const auto &[n, k] : kUnaryOps) {
    if (name == n) {
      if (!need(1)) return noCell;
      return opN(k, args);
    }
  }
  if (name == "min" || name == "max") {
    if (!need(2)) return noCell;
    return opN(name == "min" ? OpcodeKind::Min : OpcodeKind::Max, args);
  }
  if (name == "clamp") {
    if (!need(3)) return noCell;
    return opN(OpcodeKind::Clamp, args);
  }
  // `byte_at(s,i)` — the surface op is 0-based with `none` outside
  // [0,size); the VM's ByteAt is 1-based/from-end, so the index is
  // clamped at -1 then shifted +1 (emitBuiltinCall's byte_at arm).
  if (name == "byte_at") {
    if (!need(2)) return noCell;
    const CellRef floorIn[2] = {args[1], scalar(-1)};
    const auto floor         = opN(OpcodeKind::Max, floorIn);
    const CellRef adjIn[2]   = {floor, scalar(1)};
    const auto adj           = opN(OpcodeKind::Add, adjIn);
    const CellRef atIn[2]    = {args[0], adj};
    return opN(OpcodeKind::ByteAt, atIn);
  }
  // `str_slice(s,start,end)` — 0-based end-exclusive vs the VM's
  // 1-based closed interval: start shifts +1, end passes through.
  if (name == "str_slice") {
    if (!need(3)) return noCell;
    const CellRef adjIn[2]   = {args[1], scalar(1)};
    const auto adjStart      = opN(OpcodeKind::Add, adjIn);
    const CellRef sliceIn[3] = {args[0], adjStart, args[2]};
    return opN(OpcodeKind::StrSlice, sliceIn);
  }
  // `make_cell(v)` — opaque-impure cell mint: New off home's +d.step
  // then Value writes v at the (0,-1) coordinate; the result is the
  // int64(fresh) ref-box, matching emitBuiltinCall's arm.
  if (name == "make_cell") {
    if (!need(1)) return noCell;
    const auto val   = args[0];
    const auto fresh = s.track(s.arena.makeCell());
    const auto newOp = s.mintOp(OpcodeKind::New);
    s.bindIn(newOp, scalar(static_cast<std::int64_t>(s.core.home())));
    s.bindIn(newOp, scalar(static_cast<std::int64_t>(s.core.dims().step)));
    s.bindIn(newOp, scalar(0));
    s.bindIn(newOp, scalar(1));
    s.bindOut(newOp, fresh);
    const auto writeOp = s.mintOp(OpcodeKind::Value);
    s.bindIn(writeOp, fresh);
    s.bindIn(writeOp, scalar(0));
    s.bindIn(writeOp, scalar(-1));
    s.bindIn(writeOp, val);
    s.bindOut(writeOp, s.track(s.arena.makeCell()));
    return s.track(s.arena.makeScalarCell(static_cast<std::int64_t>(fresh)));
  }
  // `program()`/`agent_cell()` — ref-boxes naming the bind-set roots;
  // an unbound root degrades to home like compiler.cpp's fallback.
  if (name == "program" || name == "agent_cell") {
    if (!need(0)) return noCell;
    auto root = name == "program" ? s.programRoot : s.agentRoot;
    if (root == noCell) root = s.core.home();
    return s.track(s.arena.makeScalarCell(static_cast<std::int64_t>(root)));
  }
  // `boot_writer()`/`boot_linker()` — the staged bootstrap pair heads,
  // minted once and filed on the program root's vars by the runtime.
  if (name == "boot_writer" || name == "boot_linker") {
    if (!need(0)) return noCell;
    const auto boot = ensureBootstrapPair(s.core, s.vm, s.core.home());
    if (!boot) {
      err = boot.error();
      return noCell;
    }
    const auto head = name == "boot_writer" ? boot->writer : boot->linker;
    return s.track(s.arena.makeScalarCell(static_cast<std::int64_t>(head)));
  }
  // Scan builtins — arg + fail-ref → scan op, the emitBuiltinCall scan
  // arms. tab/move write the cursor (impure via kImpure); the query
  // scans only read the rank.
  static constexpr std::pair<std::string_view, OpcodeKind> kScanOps[] = {
      {"tab", OpcodeKind::ScanTab},     {"move", OpcodeKind::ScanMove},
      {"match", OpcodeKind::ScanMatch}, {"many", OpcodeKind::ScanMany},
      {"upto", OpcodeKind::ScanUpto},   {"any", OpcodeKind::ScanAny},
      {"find", OpcodeKind::ScanFind},
  };
  for (const auto &[n, k] : kScanOps) {
    if (name == n) {
      if (!need(1)) return noCell;
      const auto out = s.track(s.arena.makeCell());
      const auto op  = s.mintOp(k);
      s.bindIn(op, args[0]);
      s.bindIn(op, s.track(s.arena.makeScalarCell(
                       static_cast<std::int64_t>(s.failOp()))));
      s.bindOut(op, out);
      return out;
    }
  }
  // `pos()` binds only the fail ref; `pos(n)` adds the target.
  // `subject()` binds only the fail ref.
  if (name == "pos" || name == "subject") {
    const std::size_t maxArity = name == "pos" ? 1 : 0;
    if (arity > maxArity) {
      err = std::format("'{}' takes {} argument{}", name, maxArity,
                        maxArity == 1 ? "" : "s");
      return noCell;
    }
    const auto out = s.track(s.arena.makeCell());
    const auto op =
        s.mintOp(name == "pos" ? OpcodeKind::ScanPos : OpcodeKind::ScanSubject);
    if (!args.empty()) s.bindIn(op, args[0]);
    s.bindIn(op, s.track(s.arena.makeScalarCell(
                     static_cast<std::int64_t>(s.failOp()))));
    s.bindOut(op, out);
    return out;
  }
  // `run` is the §6.2 dynamic special form — checked before
  // callTargets so a user `def run` can't shadow it, matching
  // compiler.cpp's callee dispatch order.
  if (name == "run") return emitRunCall(s, e, args, spillMark, err);
  // Builtins exhausted — a bare name in callTargets is a user `def`
  // call to an already-registered head; user defs beat stdlib
  // exports, matching compiler.cpp's precedence.
  if (s.callTargets) {
    if (const auto it = s.callTargets->find(std::string{name});
        it != s.callTargets->end())
      return emitUserCall(s, name, args, spillMark, err);
  }
  // Unqualified stdlib exports — `get(m, k)`, `len(m)`, the zigzag and
  // hypertime names — lower to the same # host calls the qualified
  // forms do.
  if (const auto *spec = stdCallSpec(name)) {
    if (static_cast<int>(arity) != spec->arity) {
      err = std::format("'{}' takes {} argument{}", name, spec->arity,
                        spec->arity == 1 ? "" : "s");
      return noCell;
    }
    if (spec->label == "#MAP_SET") appendMapSetMarks(s, e, args);
    return s.hostCall(spec->label, args);
  }
  err = std::format("call to '{}' unsupported", name);
  return noCell;
}

// The type-head of a sig/annotation spelling — "List < Int >" →
// "List", "Opt<Cell>" → "Opt". Index dispatch only needs the head.
std::string typeHead(std::string_view type) {
  const auto cut = type.find_first_of(" <");
  return std::string{type.substr(0, cut)};
}

// Builtins whose surface signature pins the result type — the
// numeric-generic ones (min/max/clamp/abs/head_of) stay "" since their
// result follows the operand, which the type env doesn't track yet.
std::string callResultType(std::string_view name) {
  if (name == "str_len" || name == "str_to_int" || name == "byte_at" ||
      name == "match" || name == "many" || name == "upto" || name == "any" ||
      name == "find" || name == "pos")
    return "Int";
  if (name == "int_to_str" || name == "to_lower" || name == "to_upper" ||
      name == "trim" || name == "str_slice" || name == "tab" ||
      name == "move" || name == "subject")
    return "Str";
  if (name == "bool_not") return "Bool";
  if (name == "head_of" || name == "make_cell" || name == "program" ||
      name == "agent_cell")
    return "Cell";
  // Unqualified stdlib exports carry their result head in the table.
  if (const auto *spec = stdCallSpec(name); spec && !spec->resultType.empty())
    return std::string{spec->resultType};
  return "";
}

// Literal-kind inference for index dispatch — the same heads the sig
// spellings produce. Anything non-literal stays "" (untyped); `let`
// aliases resolve at the binding site where the types env is visible.
std::string inferType(const ManifestExpr &e) {
  switch (e.kind) {
  case ManifestExprKind::Literal:
    if (e.text == "none") return "Opt";
    if (e.text == "true" || e.text == "false") return "Bool";
    if (e.text.size() >= 2 && e.text.front() == '"' && e.text.back() == '"')
      return "Str";
    if (!e.text.empty() &&
        std::all_of(e.text.begin(), e.text.end(),
                    [](char c) { return c == '-' || std::isdigit(c); }) &&
        e.text != "-")
      return "Int";
    return "";
  case ManifestExprKind::List:
    return "List";
  case ManifestExprKind::Tuple:
    return "Tuple";
  case ManifestExprKind::Unit:
    return "Unit";
  case ManifestExprKind::If: {
    // Arms agreeing on a type head propagates it. A missing else makes
    // the result `thenType | Unit` — no single head, so untyped.
    if (e.args.size() != 3) return "";
    const auto t = inferType(e.args[1]);
    const auto u = inferType(e.args[2]);
    return !t.empty() && t == u ? t : "";
  }
  case ManifestExprKind::SafeNav:
    // `?.` propagates none — the result is always an Opt.
    return "Opt";
  case ManifestExprKind::Record:
    // `Name{…}` construction types as the name — `Map{"a":1}` is a Map.
    return e.text.empty() ? "Record" : e.text;
  case ManifestExprKind::Call:
    if (!e.args.empty()) {
      const auto &callee = e.args.front();
      if (callee.kind == ManifestExprKind::Ident)
        return callResultType(callee.text);
      // `recv.method(…)` — map-method or qualified-module result heads.
      if (callee.kind == ManifestExprKind::Access && !callee.args.empty() &&
          callee.args.front().kind == ManifestExprKind::Ident) {
        const auto &base = callee.args.front().text;
        if (base.find(':') != std::string::npos) {
          if (const auto *spec = moduleCallSpec(base, callee.text);
              spec && !spec->resultType.empty())
            return std::string{spec->resultType};
        } else if (const auto *spec = mapMethodSpec(callee.text);
                   spec && !spec->resultType.empty()) {
          return std::string{spec->resultType};
        }
      }
    }
    return "";
  default:
    return "";
  }
}

// `base[idx]` — emitIndex's dispatch needs the base's type: Map→#MAP_GET,
// Str→StrSlice (scalar idx is the [k,k] interval; a `..`/`to` index is
// the slice), sequences→#RANK_AT / #RANK_SLICE for range indexes.
// Untyped bases refuse rather than guess the op.
CellRef emitIndex(EmitterState &s, const ExprParse &p, const ManifestExpr &e,
                  std::string &err) {
  const auto &base = e.args.at(0);
  const auto &idx  = e.args.at(1);
  std::string baseType;
  if (base.kind == ManifestExprKind::Ident) {
    const auto it = s.types.find(base.text);
    if (it != s.types.end()) baseType = it->second;
    if (baseType.empty()) {
      err = std::format("index on untyped identifier '{}'", base.text);
      return noCell;
    }
  } else {
    baseType = inferType(base);
    if (baseType.empty()) {
      err = "index on untyped expression";
      return noCell;
    }
  }
  const auto baseSlot = emitExpr(s, p, base, err);
  if (baseSlot == noCell) return noCell;

  // A `..`/`to` index with two operands is the slice form — lo/hi go
  // to the slice op verbatim (its own negative-wrap/bounds edges own
  // the domain, per emitIndex's Range arm).
  const bool sliceForm = idx.kind == ManifestExprKind::Binary &&
                         idx.args.size() == 2 &&
                         (idx.op == ".." || idx.op == "to");

  if (baseType == "Map") {
    const auto keySlot = emitExpr(s, p, idx, err);
    if (keySlot == noCell) return noCell;
    const CellRef in[2] = {baseSlot, keySlot};
    return s.hostCall("#MAP_GET", in);
  }
  if (baseType == "Str") {
    CellRef lo, hi;
    if (sliceForm) {
      lo = emitExpr(s, p, idx.args.at(0), err);
      if (lo == noCell) return noCell;
      hi = emitExpr(s, p, idx.args.at(1), err);
      if (hi == noCell) return noCell;
    } else {
      lo = emitExpr(s, p, idx, err);
      if (lo == noCell) return noCell;
      hi = lo; // `s[k]` is the [k,k] interval
    }
    const CellRef in[3] = {baseSlot, lo, hi};
    const auto out      = s.track(s.arena.makeCell());
    const auto op       = s.mintOp(OpcodeKind::StrSlice);
    for (const auto c : in) s.bindIn(op, c);
    s.bindOut(op, out);
    return out;
  }
  if (baseType == "List" || baseType == "CellList" || baseType == "Tuple") {
    if (sliceForm) {
      const auto lo = emitExpr(s, p, idx.args.at(0), err);
      if (lo == noCell) return noCell;
      const auto hi = emitExpr(s, p, idx.args.at(1), err);
      if (hi == noCell) return noCell;
      const CellRef in[3] = {baseSlot, lo, hi};
      return s.hostCall("#RANK_SLICE", in);
    }
    const auto idxSlot = emitExpr(s, p, idx, err);
    if (idxSlot == noCell) return noCell;
    const CellRef in[2] = {baseSlot, idxSlot};
    return s.hostCall("#RANK_AT", in);
  }
  err = std::format("index on {} base unsupported", baseType);
  return noCell;
}

// `cells"…"` — emitCells' lowering: parseCellsPath reads the anchor
// (home, $binding, or a literal id — literal ids name source-arena
// cells and stay refused) plus signed dim steps; $var binds the env
// ref-box and sets Linked's follow input so the VM reads through it.
// Create steps mint New(fresh) + optional Value writes, the single
// trailing traversal step is a Linked — six inputs when its [{…}]
// filter is present — and a path with no traversal materializes a
// rank of ref-boxes under a fresh head. The VM reads scalar values,
// so fresh -1/0/1 cells stand in for the canonical zero/minusOne.
CellRef emitCellsPath(EmitterState &s, const ManifestExpr &e,
                      std::string &err) {
  const auto path = parseCellsPath(e.text, SourceLocation{});
  if (!path) {
    err = std::format("cells path: {}", path.error().detail);
    return noCell;
  }
  CellRef subject = noCell;
  bool follow = false;
  switch (path->anchor.kind) {
  case CellsPath::Anchor::Kind::Home:
    subject = s.core.home();
    break;
  case CellsPath::Anchor::Kind::LiteralCell:
    err = "cells-path literal-cell anchor unsupported";
    return noCell;
  case CellsPath::Anchor::Kind::Variable: {
    const auto it = s.env.find(path->anchor.variable);
    if (it == s.env.end()) {
      err =
          std::format("cells-path anchor '{}' unbound", path->anchor.variable);
      return noCell;
    }
    // The binding is a ref-box; follow makes Linked read through it.
    subject = it->second;
    follow  = true;
    break;
  }
  }

  // Scalar constants the VM reads by value — fresh cells stand in for
  // compiler.cpp's canonical zero/minusOne/true literals.
  const auto zero      = s.track(s.arena.makeScalarCell(std::int64_t{0}));
  const auto minusOne  = s.track(s.arena.makeScalarCell(std::int64_t{-1}));
  const auto yes       = s.track(s.arena.makeScalarCell(std::int64_t{1}));
  const auto dimScalar = [&](std::string_view name) {
    return s.track(s.arena.makeScalarCell(
        static_cast<std::int64_t>(s.core.findOrMintDimension(name))));
  };
  const auto signScalar = [&](bool neg) {
    return s.track(
        s.arena.makeScalarCell(neg ? std::int64_t{-1} : std::int64_t{0}));
  };

  // Creation output cells per step — minted as the New ops emit since
  // ops run in order here (compiler.cpp mints temporaries up front for
  // its continuation-style emission).
  std::vector<std::vector<CellRef>> created(path->steps.size());
  CellRef result = noCell;
  for (std::size_t i = 0; i < path->steps.size(); ++i) {
    const auto &step = path->steps[i];
    if (!step.create) {
      const auto out = s.track(s.arena.makeCell());
      const auto op  = s.mintOp(OpcodeKind::Linked);
      s.bindIn(op, subject);
      s.bindIn(op, dimScalar(step.dim));
      s.bindIn(op, signScalar(step.neg));
      s.bindIn(op, s.track(s.arena.makeScalarCell(follow ? std::int64_t{1}
                                                         : std::int64_t{0})));
      if (step.hasFilter) {
        s.bindIn(op, dimScalar(step.filterDim));
        s.bindIn(op, signScalar(step.filterNeg));
      }
      s.bindOut(op, out);
      subject = out;
      result  = out;
      continue;
    }
    for (const auto &lit : step.literals) {
      const auto fresh  = s.track(s.arena.makeCell());
      const auto create = s.mintOp(OpcodeKind::New);
      s.bindIn(create, subject);
      s.bindIn(create, dimScalar(step.dim));
      s.bindIn(create, signScalar(step.neg));
      s.bindIn(create, yes);
      s.bindOut(create, fresh);
      created[i].push_back(fresh);
      // A bare % mints an unnamed cell; writing "" would leave
      // empty-string content instead of no content.
      if (!lit.empty()) {
        const auto write = s.mintOp(OpcodeKind::Value);
        s.bindIn(write, fresh);
        s.bindIn(write, zero);
        s.bindIn(write, minusOne);
        s.bindIn(write, s.track(textCell(s.arena, lit)));
        s.bindOut(write, s.track(s.arena.makeCell()));
      }
      // Several creations on one step are rank siblings off the
      // subject; a single creation hands itself to the next step.
      if (step.literals.size() == 1) subject = fresh;
    }
  }

  if (!path->steps.empty() && !path->steps.back().create) return result;

  // No traversal step: the result is a rank of ref-boxes known at
  // emit time — emitCells' materialize() tail.
  std::vector<CellRef> elements;
  if (path->steps.empty()) {
    if (follow) {
      // cells"$v": copy the ref out of the binding box at run time —
      // Value(target=box, 0, -1, source=binding) dereferences it.
      const auto box  = s.track(s.arena.makeCell());
      const auto read = s.mintOp(OpcodeKind::Value);
      s.bindIn(read, box);
      s.bindIn(read, zero);
      s.bindIn(read, minusOne);
      s.bindIn(read, subject);
      s.bindOut(read, s.track(s.arena.makeCell()));
      elements.push_back(box);
    } else {
      elements.push_back(
          s.track(s.arena.makeScalarCell(static_cast<std::int64_t>(subject))));
    }
  } else {
    for (const auto cell : created.back())
      elements.push_back(
          s.track(s.arena.makeScalarCell(static_cast<std::int64_t>(cell))));
  }
  const auto head = s.track(s.arena.makeCell());
  CellRef tail    = head;
  for (const auto element : elements) {
    const auto dim = tail == head ? s.core.dims().grab : s.core.dims().step;
    zigzag::expectWritten(s.arena.link(tail, dim, Posward, element));
    tail = element;
  }
  return head;
}

// `[a, b, …]` — emitSequence's shape: element values rank-linked under
// a fresh head on +d.grab/+d.step, the value a ref-box scalar naming
// the head. `[]` names the canonical empty-list cell.
CellRef emitList(EmitterState &s, const ExprParse &p, const ManifestExpr &e,
                 std::string &err) {
  if (e.args.empty()) {
    return s.track(s.arena.makeScalarCell(
        static_cast<std::int64_t>(s.core.emptyListCell())));
  }
  std::vector<CellRef> elems;
  elems.reserve(e.args.size());
  for (const auto &el : e.args) {
    const auto slot = emitExpr(s, p, el, err);
    if (slot == noCell) return noCell;
    elems.push_back(slot);
  }
  const auto head = s.track(s.arena.makeCell());
  auto link       = [&](CellRef from, CellRef to, zigzag::DimRef dim) {
    zigzag::expectWritten(s.arena.link(from, dim, Posward, to));
  };
  link(head, s.core.dims().grab, elems.front());
  for (std::size_t i = 1; i < elems.size(); ++i)
    link(elems[i - 1], s.core.dims().step, elems[i]);
  return s.track(s.arena.makeScalarCell(static_cast<std::int64_t>(head)));
}

// ManifestExpr → the typed Expr marshalTermExpr consumes. Only the
// ground-term subset converts — literals (Integer/String/Boolean),
// identifiers, and nested Records; anything else is a named refusal
// before marshal runs, matching the marshal's own static boundary.
ExprPtr manifestToExpr(const ManifestExpr &e, const ExprParse &p,
                       std::string &err) {
  auto out          = std::make_unique<Expr>();
  const auto &t     = e.text;
  const auto digits = !t.empty() && std::all_of(t.begin(), t.end(), [](char c) {
    return c >= '0' && c <= '9';
  });
  if (e.kind == ManifestExprKind::Literal && digits) {
    out->kind = ExprKind::Integer;
    out->text = t;
    return out;
  }
  if (e.kind == ManifestExprKind::Literal && t.size() >= 2 &&
      t.front() == '"' && t.back() == '"') {
    out->kind = ExprKind::String;
    out->text = t.substr(1, t.size() - 2);
    return out;
  }
  if (e.kind == ManifestExprKind::Literal && (t == "true" || t == "false")) {
    out->kind = ExprKind::Boolean;
    out->text = t;
    return out;
  }
  if (e.kind == ManifestExprKind::Ident) {
    out->kind = ExprKind::Identifier;
    out->text = t;
    return out;
  }
  if (e.kind == ManifestExprKind::Record) {
    out->kind = ExprKind::Record;
    out->text = t;
    for (const auto &f : e.fields) {
      if (f.value >= p.values.size()) {
        err = "record field index out of range";
        return nullptr;
      }
      auto child = manifestToExpr(p.values[f.value], p, err);
      if (!child) return nullptr;
      out->names.push_back(f.name);
      out->children.push_back(std::move(child));
    }
    return out;
  }
  err = std::format("record literal field does not lower: kind {}",
                    static_cast<int>(e.kind));
  return nullptr;
}

CellRef emitExprNode(EmitterState &s, const ExprParse &p, const ManifestExpr &e,
                     std::string &err) {
  switch (e.kind) {
  case ManifestExprKind::Literal:
    return emitLiteral(s, e, err);
  case ManifestExprKind::Ident: {
    const auto it = s.env.find(e.text);
    if (it != s.env.end()) return it->second;
    return s.track(textCell(s.arena, e.text));
  }
  case ManifestExprKind::Unary:
    return emitUnary(s, p, e, err);
  case ManifestExprKind::Binary:
    return emitBinary(s, p, e, err);
  case ManifestExprKind::Access: {
    // `.name` lowers to Find (subject + member-name cell); a CellsPath
    // postfix carries a `d.*` path that Find's name lookup can't take.
    if (e.text.find('.') != std::string::npos ||
        e.text.find('/') != std::string::npos) {
      err = std::format("cells-path access {} unsupported", e.text);
      return noCell;
    }
    const auto base = emitExpr(s, p, e.args.at(0), err);
    if (base == noCell) return noCell;
    const auto out = s.track(s.arena.makeCell());
    const auto op  = s.mintOp(OpcodeKind::Find);
    s.bindIn(op, base);
    s.bindIn(op, textCell(s.arena, e.text));
    s.bindOut(op, out);
    return out;
  }
  case ManifestExprKind::Record: {
    // `T{f: v, …}` marshals statically — the same ground-term cell
    // compiler.cpp's recordCells_ path mints — with identifiers
    // resolving through the param/let env like spine-frame locals.
    std::string convErr;
    auto ast = manifestToExpr(e, p, convErr);
    if (!ast) {
      err = convErr;
      return noCell;
    }
    const auto marshaled = marshalTermExpr(
        s.arena, s.core, *ast, [&](std::string_view name) -> CellRef {
          const auto it = s.env.find(std::string{name});
          return it != s.env.end() ? it->second : noCell;
        });
    if (!marshaled) {
      err = std::format("record literal does not marshal: {}",
                        marshaled.error().detail);
      return noCell;
    }
    // The value is the ref to the term cell — compiler.cpp's
    // recordCells_ arm emits literalCell(int64(term)), not the term
    // itself; the term stays tracked so the refs wing covers it.
    const auto term = s.track(*marshaled);
    return s.track(s.arena.makeScalarCell(static_cast<std::int64_t>(term)));
  }
  case ManifestExprKind::Call:
    return emitCall(s, p, e, err);
  case ManifestExprKind::Index:
    return emitIndex(s, p, e, err);
  case ManifestExprKind::List:
  case ManifestExprKind::Tuple:
    // Tuple lowers through the same emitSequence rank-materialization
    // as List — compiler.cpp shares the arm.
    return emitList(s, p, e, err);
  case ManifestExprKind::CellsPath:
    return emitCellsPath(s, e, err);
  case ManifestExprKind::If:
    return emitIf(s, p, e, err);
  case ManifestExprKind::SafeNav:
    return emitSafeNav(s, p, e, err);
  case ManifestExprKind::SoftUnwrap:
    return emitSoftUnwrap(s, p, e, err);
  case ManifestExprKind::HardUnwrap:
    return emitHardUnwrap(s, p, e, err);
  case ManifestExprKind::Unit:
    // compiler.cpp's `cells_->unit` is an unwritten temporary — Unit
    // positions never inspect the value, so a fresh cell stands in.
    return s.track(s.arena.makeCell());
  case ManifestExprKind::Other:
    err = std::format("unparsed expression extent: {}", e.text);
    return noCell;
  }
  err = "unknown expression kind";
  return noCell;
}

// `if c then a [else b]` — compiler.cpp's Choice/ChoiceDepth/Cut/gate
// lowering adapted to the linear chain. ChoiceDepth reads the choice
// depth; Choice binds the else arm's entry (deferred until it mints);
// the condition feeds a Branch whose true target is the Cut op and
// whose false fallthrough spins to a Jump on the fragment Fail —
// backtracking into the Choice's else arm. Cut spin-links to the then
// entry once minted; both arms Value-converge into a shared result
// cell. The else arm's terminal Jump defers to the next minted op —
// the chain's natural continuation. Arms that mint no ops (literals)
// converge on their Value op, which doubles as the arm entry.
CellRef emitIf(EmitterState &s, const ExprParse &p, const ManifestExpr &e,
               std::string &err) {
  const auto condCell = emitExpr(s, p, e.args[0], err);
  if (condCell == noCell) return noCell;
  const auto result = s.track(s.arena.makeCell());
  const auto zero   = s.track(s.arena.makeScalarCell(std::int64_t{0}));
  const auto minus1 = s.track(s.arena.makeScalarCell(std::int64_t{-1}));

  const auto depthCell = s.track(s.arena.makeCell());
  const auto readDepth = s.mintOp(OpcodeKind::ChoiceDepth);
  s.bindOut(readDepth, depthCell);
  const auto choice = s.mintOp(OpcodeKind::Choice);

  const auto branch = s.mintOp(OpcodeKind::Branch);
  s.bindIn(branch, condCell);
  const auto failJump = s.mintOp(OpcodeKind::Jump);
  s.bindIn(failJump, s.refCell(s.failOp()));
  // Minted raw after failJump so no spin ever targets it — the Branch's
  // true input names it by reference.
  const auto cutOp = s.mintOpRaw(OpcodeKind::Cut);
  s.bindIn(cutOp, depthCell);
  s.bindIn(branch, s.refCell(cutOp));

  // Else arm first (physical order is irrelevant — entries are refs).
  CellRef elseEntry   = noCell;
  CellRef elseVal     = noCell;
  CellRef elseEndJump = noCell;
  {
    const bool hasElse = e.args.size() == 3;
    s.rawNextMint      = true;
    s.mintCapture      = &elseEntry;
    elseVal =
        hasElse
            ? emitExpr(s, p, e.args[2], err)
            : emitExpr(s, p, ManifestExpr{.kind = ManifestExprKind::Unit}, err);
    if (elseVal == noCell) {
      s.rawNextMint = false;
      s.mintCapture = nullptr;
      return noCell;
    }
    const auto out     = s.track(s.arena.makeCell());
    const auto valueOp = s.mintOp(OpcodeKind::Value);
    s.bindIn(valueOp, result);
    s.bindIn(valueOp, zero);
    s.bindIn(valueOp, minus1);
    s.bindIn(valueOp, elseVal);
    s.bindOut(valueOp, out);
    if (elseEntry == noCell) elseEntry = valueOp;
    // The join target doesn't exist until the whole `if` is emitted —
    // registering now would let the then-arm's first mint claim it.
    elseEndJump = s.mintOp(OpcodeKind::Jump);
  }

  CellRef thenEntry = noCell;
  CellRef thenVal   = noCell;
  {
    s.rawNextMint = true;
    s.mintCapture = &thenEntry;
    thenVal       = emitExpr(s, p, e.args[1], err);
    if (thenVal == noCell) {
      s.rawNextMint = false;
      s.mintCapture = nullptr;
      return noCell;
    }
    const auto out     = s.track(s.arena.makeCell());
    const auto valueOp = s.mintOp(OpcodeKind::Value);
    s.bindIn(valueOp, result);
    s.bindIn(valueOp, zero);
    s.bindIn(valueOp, minus1);
    s.bindIn(valueOp, thenVal);
    s.bindOut(valueOp, out);
    if (thenEntry == noCell) thenEntry = valueOp;
  }

  // Only now is the join known: the next mintImpl after emitIf returns
  // is the continuation both arms must reach.
  s.pendingJoin.push_back(elseEndJump);
  s.spinLink(cutOp, thenEntry);
  s.bindIn(choice, s.refCell(elseEntry));
  return result;
}

// `base?.field` — compiler.cpp's emitOptOp gate without the CPS
// continuations: #OPT_IS_SOME feeds a Branch whose falsy fallthrough
// spins into the none-arm Value (the natural next mint), whose truthy
// ref names the some-arm's first op (#OPT_UNWRAP) captured raw. Both
// arms Value-converge a shared result cell; the none arm's end Jump
// joins at the next mint exactly like emitIf's else.
CellRef emitSafeNav(EmitterState &s, const ExprParse &p, const ManifestExpr &e,
                    std::string &err) {
  const auto base = emitExpr(s, p, e.args.at(0), err);
  if (base == noCell) return noCell;
  const auto result = s.track(s.arena.makeCell());
  const auto zero   = s.track(s.arena.makeScalarCell(std::int64_t{0}));
  const auto minus1 = s.track(s.arena.makeScalarCell(std::int64_t{-1}));
  const auto none   = s.track(
      s.arena.makeScalarCell(static_cast<std::int64_t>(s.core.noneCell())));

  const CellRef isSomeArg[] = {base};
  const auto isSome         = s.hostCall("#OPT_IS_SOME", isSomeArg);
  const auto branch         = s.mintOp(OpcodeKind::Branch);
  s.bindIn(branch, isSome);

  // None arm — the branch's spin continuation, minted in place.
  CellRef noneEndJump = noCell;
  {
    const auto out     = s.track(s.arena.makeCell());
    const auto valueOp = s.mintOp(OpcodeKind::Value);
    s.bindIn(valueOp, result);
    s.bindIn(valueOp, zero);
    s.bindIn(valueOp, minus1);
    s.bindIn(valueOp, none);
    s.bindOut(valueOp, out);
    noneEndJump = s.mintOp(OpcodeKind::Jump);
  }

  // Some arm — raw-minted so no spin targets its head; the Branch's
  // true input names it once the first op exists.
  CellRef thenEntry = noCell;
  {
    s.rawNextMint             = true;
    s.mintCapture             = &thenEntry;
    const CellRef unwrapArg[] = {base};
    const auto inner          = s.hostCall("#OPT_UNWRAP", unwrapArg);
    const auto found          = s.track(s.arena.makeCell());
    const auto find           = s.mintOp(OpcodeKind::Find);
    s.bindIn(find, inner);
    s.bindIn(find, textCell(s.arena, e.text));
    s.bindOut(find, found);
    const auto out     = s.track(s.arena.makeCell());
    const auto valueOp = s.mintOp(OpcodeKind::Value);
    s.bindIn(valueOp, result);
    s.bindIn(valueOp, zero);
    s.bindIn(valueOp, minus1);
    s.bindIn(valueOp, found);
    s.bindOut(valueOp, out);
    if (thenEntry == noCell) thenEntry = valueOp;
  }

  s.pendingJoin.push_back(noneEndJump);
  s.bindIn(branch, s.refCell(thenEntry));
  return result;
}

// `expr?` — compiler.cpp's SoftUnwrap arm: #OPT_IS_SOME gates #OPT_UNWRAP
// against the fragment Fail. The some arm's unwrap out cell IS the
// expression value (the none path never produces one — it backtracks),
// so no result-cell convergence is needed.
CellRef emitSoftUnwrap(EmitterState &s, const ExprParse &p,
                       const ManifestExpr &e, std::string &err) {
  const auto base = emitExpr(s, p, e.args.at(0), err);
  if (base == noCell) return noCell;

  const CellRef isSomeArg[] = {base};
  const auto isSome         = s.hostCall("#OPT_IS_SOME", isSomeArg);
  const auto branch         = s.mintOp(OpcodeKind::Branch);
  s.bindIn(branch, isSome);
  const auto failJump = s.mintOp(OpcodeKind::Jump);
  s.bindIn(failJump, s.refCell(s.failOp()));

  CellRef thenEntry = noCell;
  CellRef inner     = noCell;
  {
    s.rawNextMint             = true;
    s.mintCapture             = &thenEntry;
    const CellRef unwrapArg[] = {base};
    inner                     = s.hostCall("#OPT_UNWRAP", unwrapArg);
  }
  if (thenEntry == noCell) {
    // hostCall always mints — a missed capture means the raw flag was
    // consumed elsewhere; the Branch target would name a non-op.
    s.rawNextMint = false;
    s.mintCapture = nullptr;
    err           = "soft unwrap arm entry not captured";
    return noCell;
  }
  s.bindIn(branch, s.refCell(thenEntry));
  return inner;
}

// `expr!` — compiler.cpp's HardUnwrap arm attaches an #OPT_IS_SOME
// precondition clause to #OPT_UNWRAP_HARD so none raises
// ContractViolation. The v1 validator refuses contract op-graphs
// outright ("out of v1 scope"), and the bare host op degrades none to
// a none payload — silently wrong. Refuse by name until contract
// graphs enter scope.
CellRef emitHardUnwrap(EmitterState &, const ExprParse &, const ManifestExpr &,
                       std::string &err) {
  err = "postfix ! (hard unwrap) needs contract op-graphs — out of v1 scope";
  return noCell;
}

// Value(result, 0, -1, val) — the arm-convergence write the goal
// operators share; returns the op so callers can name it an entry.
CellRef resultWrite(EmitterState &s, CellRef result, CellRef val) {
  const auto zero   = s.track(s.arena.makeScalarCell(std::int64_t{0}));
  const auto minus1 = s.track(s.arena.makeScalarCell(std::int64_t{-1}));
  const auto out    = s.track(s.arena.makeCell());
  const auto op     = s.mintOp(OpcodeKind::Value);
  s.bindIn(op, result);
  s.bindIn(op, zero);
  s.bindIn(op, minus1);
  s.bindIn(op, val);
  s.bindOut(op, out);
  return op;
}

// compiler.cpp's boolGate: Bool-typed operands gate on truthiness,
// excluding comparison binaries. inferType has no Binary/Unary arms,
// so those shapes answer here: `or`/`and`/`not`/`!` always yield Bool
// and gate; every other binary — comparisons included, matching the
// reference's comparison() carve-out — does not.
bool boolGate(const EmitterState &s, const ManifestExpr &e) {
  switch (e.kind) {
  case ManifestExprKind::Binary:
    return e.op == "or" || e.op == "and";
  case ManifestExprKind::Unary:
    return e.op == "not" || e.op == "!";
  case ManifestExprKind::Ident: {
    const auto it = s.types.find(e.text);
    return it != s.types.end() && it->second == "Bool";
  }
  default:
    return inferType(e) == "Bool";
  }
}

// `a | b` — compiler.cpp's alternation arm: Choice binds the right
// arm's entry as its backtrack alternative; the left arm runs inline,
// Value-writes the shared result, then a deferred Join skips the right
// arm to the continuation. A Bool-typed left gates on truthiness —
// falsy spins to Jump(Fail), backtracking into the right alternative.
// The right arm is physically last, so its write reaches the
// continuation directly; a falsy right gate fails outward to the next
// enclosing choice, matching cells_->fail.
CellRef emitAlternation(EmitterState &s, const ExprParse &p,
                        const ManifestExpr &e, std::string &err) {
  const auto &leftE  = e.args.at(0);
  const auto &rightE = e.args.at(1);
  const auto result  = s.track(s.arena.makeCell());

  const auto choice = s.mintOp(OpcodeKind::Choice);

  // Left arm — the choice's spin continuation, runs first.
  const auto leftVal = emitExpr(s, p, leftE, err);
  if (leftVal == noCell) return noCell;
  CellRef leftEndJump = noCell;
  if (boolGate(s, leftE)) {
    const auto b = s.mintOp(OpcodeKind::Branch);
    s.bindIn(b, leftVal);
    const auto fj = s.mintOp(OpcodeKind::Jump);
    s.bindIn(fj, s.refCell(s.failOp()));
    CellRef valEntry = noCell;
    s.rawNextMint    = true;
    s.mintCapture    = &valEntry;
    resultWrite(s, result, leftVal);
    if (valEntry == noCell) valEntry = s.opChain.back();
    s.bindIn(b, s.refCell(valEntry));
  } else {
    resultWrite(s, result, leftVal);
  }
  // Skips the right arm — binds to the next mint after this expr.
  leftEndJump = s.mintOp(OpcodeKind::Jump);

  // Right arm — raw-minted so its head is a backtrack target, not a
  // spin continuation; the Choice's alternative names it once minted.
  CellRef rightEntry  = noCell;
  s.rawNextMint       = true;
  s.mintCapture       = &rightEntry;
  const auto rightVal = emitExpr(s, p, rightE, err);
  if (rightVal == noCell) {
    s.rawNextMint = false;
    s.mintCapture = nullptr;
    return noCell;
  }
  if (boolGate(s, rightE)) {
    const auto b = s.mintOp(OpcodeKind::Branch);
    s.bindIn(b, rightVal);
    const auto fj = s.mintOp(OpcodeKind::Jump);
    s.bindIn(fj, s.refCell(s.failOp()));
    CellRef valEntry = noCell;
    s.rawNextMint    = true;
    s.mintCapture    = &valEntry;
    resultWrite(s, result, rightVal);
    if (valEntry == noCell) valEntry = s.opChain.back();
    s.bindIn(b, s.refCell(valEntry));
  } else {
    resultWrite(s, result, rightVal);
  }
  if (rightEntry == noCell) rightEntry = s.opChain.back();
  s.bindIn(choice, s.refCell(rightEntry));
  s.pendingJoin.push_back(leftEndJump);
  return result;
}

// `a & b` — compiler.cpp's conjunction arm: both sides must succeed,
// Bool-typed sides additionally gate on truthiness (falsy fails
// outward). The result is the right side's value — the left's is
// effect-only. A gated left's Branch true-target is the right arm's
// first op, bound once it exists; an ungated left just spins into it.
CellRef emitConjunction(EmitterState &s, const ExprParse &p,
                        const ManifestExpr &e, std::string &err) {
  const auto &leftE  = e.args.at(0);
  const auto &rightE = e.args.at(1);
  const auto result  = s.track(s.arena.makeCell());
  const bool gateL   = boolGate(s, leftE);
  const bool gateR   = boolGate(s, rightE);

  const auto leftVal = emitExpr(s, p, leftE, err);
  if (leftVal == noCell) return noCell;
  CellRef branch = noCell;
  if (gateL) {
    branch = s.mintOp(OpcodeKind::Branch);
    s.bindIn(branch, leftVal);
    const auto fj = s.mintOp(OpcodeKind::Jump);
    s.bindIn(fj, s.refCell(s.failOp()));
    // The truthy target is the right arm's first op — deferred.
  }

  CellRef rightEntry = noCell;
  // Arm the entry capture only when the gate exists — writing
  // rawNextMint=false unconditionally would disarm a capture an
  // enclosing `|`/`if` arm armed for this whole expression.
  if (gateL) {
    s.rawNextMint = true;
    s.mintCapture = &rightEntry;
  }
  const auto rightVal = emitExpr(s, p, rightE, err);
  if (rightVal == noCell) {
    s.rawNextMint = false;
    s.mintCapture = nullptr;
    return noCell;
  }
  if (gateR) {
    const auto b = s.mintOp(OpcodeKind::Branch);
    s.bindIn(b, rightVal);
    const auto fj = s.mintOp(OpcodeKind::Jump);
    s.bindIn(fj, s.refCell(s.failOp()));
    CellRef valEntry = noCell;
    s.rawNextMint    = true;
    s.mintCapture    = &valEntry;
    resultWrite(s, result, rightVal);
    if (valEntry == noCell) valEntry = s.opChain.back();
    s.bindIn(b, s.refCell(valEntry));
  } else {
    resultWrite(s, result, rightVal);
  }
  if (gateL) {
    if (rightEntry == noCell) rightEntry = s.opChain.back();
    s.bindIn(branch, s.refCell(rightEntry));
  }
  return result;
}

// `s ? e` — compiler.cpp's scan-choice arm: ScanPush plants a cursor
// on the subject, ChoiceDepth snapshots the choice depth for the
// committing Cut, and Choice binds the fail-side ScanPop as its
// alternative. The right arm (the scan goal) runs inline; success
// reaches ScanPop→Cut→continuation, failure backtracks into popFail's
// ScanPop→Jump(Fail). The popFail/failJump pair mints raw after the
// join jump so no spin ever targets them, and the join registers last
// so it binds the real continuation, not the fail branch.
CellRef emitScanChoice(EmitterState &s, const ExprParse &p,
                       const ManifestExpr &e, std::string &err) {
  const auto &leftE  = e.args.at(0);
  const auto &rightE = e.args.at(1);
  const auto result  = s.track(s.arena.makeCell());

  const auto leftVal = emitExpr(s, p, leftE, err);
  if (leftVal == noCell) return noCell;

  const auto cursorTemp = s.track(s.arena.makeCell());
  const auto pushOp     = s.mintOp(OpcodeKind::ScanPush);
  s.bindIn(pushOp, leftVal);
  s.bindOut(pushOp, cursorTemp);

  const auto depthCell = s.track(s.arena.makeScalarCell(std::int64_t{0}));
  const auto readDepth = s.mintOp(OpcodeKind::ChoiceDepth);
  s.bindOut(readDepth, depthCell);

  const auto choice = s.mintOp(OpcodeKind::Choice);

  const auto rightVal = emitExpr(s, p, rightE, err);
  if (rightVal == noCell) return noCell;
  resultWrite(s, result, rightVal);

  const auto popSuccess = s.mintOp(OpcodeKind::ScanPop);
  s.bindIn(popSuccess, cursorTemp);
  const auto cutOp = s.mintOp(OpcodeKind::Cut);
  s.bindIn(cutOp, depthCell);
  const auto joinJump = s.mintOp(OpcodeKind::Jump);

  const auto popFail = s.mintOpRaw(OpcodeKind::ScanPop);
  s.bindIn(popFail, cursorTemp);
  const auto failJump = s.mintOp(OpcodeKind::Jump);
  s.bindIn(failJump, s.refCell(s.failOp()));

  s.pendingJoin.push_back(joinJump);
  s.bindIn(choice, s.refCell(popFail));
  return result;
}

// Every produced value cell joins spillCells — the user-call spill set
// is compiler.cpp's temps_: all temporaries minted before the callsite.
// Recursive children push through this wrapper too, matching how
// compiler's arg/subexpression temporaries all land in temps_.
CellRef emitExpr(EmitterState &s, const ExprParse &p, const ManifestExpr &e,
                 std::string &err) {
  const auto slot = emitExprNode(s, p, e, err);
  if (slot != noCell) s.spillCells.push_back(slot);
  return slot;
}

// ---- frag body segmentation -------------------------------------------------

struct BodyStmt {
  bool letBinding{false};
  // Non-empty for stmt-record statements that aren't `let` — the verb
  // keywords (stop/emit/ask/…) whose extents are clauses, not
  // expressions; the emitter refuses them by name.
  std::string stmtKeyword;
  std::string name;
  // `let x: T := …` — the annotation text, space-joined; the declared
  // type beats RHS inference for index dispatch.
  std::string annotatedType;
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
      b.letBinding  = stmt->keyword == "let";
      b.stmtKeyword = b.letBinding ? "" : stmt->keyword;
      b.name        = stmt->name;
      auto toks     = exprTokens(manifest, slo, shi);
      if (b.letBinding) {
        // `let x [: T] := expr` — the extent opens with the let's own
        // head (an optional `: T` annotation, then `:=`); the bound RHS
        // starts after the first Assign tok. Patterns and missing `:=`
        // degrade to whatever parseExpression makes of the rest.
        const auto assign = std::ranges::find_if(toks, [](const ExprToken &t) {
          return t.kind == "Assign" || t.text == ":=";
        });
        if (assign != toks.end()) {
          // `: T` between the extent head and `:=` is the declared type.
          if (!toks.empty() && toks.front().kind == "Colon" &&
              assign != toks.begin() + 1) {
            for (auto it = toks.begin() + 1; it != assign; ++it) {
              if (!b.annotatedType.empty()) b.annotatedType += ' ';
              b.annotatedType += std::string{it->text};
            }
          }
          toks.erase(toks.begin(), std::next(assign));
        }
      }
      b.expr = parseExpression(toks);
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

ManifestEmitResult
materializeFragment(zigzag::ArenaManifold &arena,
                    zigzag::vortex::VortexCore &core,
                    zigzag::vortex::VortexVM &vm, MetaRuntime &meta,
                    const StagedManifest &manifest, std::size_t fragIndex,
                    const std::map<std::string, zigzag::CellRef> *callTargets) {
  ManifestEmitResult result;
  if (fragIndex >= manifest.frags.size()) {
    result.error = "frag index out of range";
    return result;
  }
  const auto &frag = manifest.frags[fragIndex];
  result.label     = frag.name;
  const auto &dims = core.dims();
  EmitterState s{
      arena, core, vm, {}, {}, {}, {}, meta.program(), meta.agentCell(),
      true,  false};
  s.callTargets = callTargets;

  // Import syms carry the parser's space-joined decl name —
  // "std : zigzag as zz", "std : goal ( tab , many )". Derive the
  // moduleAliases map decls.cpp builds from program.imports: the full
  // path self-maps and `as` adds the alias; the `(…)` symbol list is
  // bare-name imports, already unconditional in the call tables.
  for (const auto &imp : manifest.syms) {
    if (imp.keyword != "import") continue;
    auto name = imp.name;
    if (const auto paren = name.find(" ("); paren != std::string::npos)
      name.resize(paren);
    std::string path = name, alias;
    if (const auto as = name.find(" as "); as != std::string::npos) {
      path  = name.substr(0, as);
      alias = name.substr(as + 4);
    }
    path.erase(std::remove(path.begin(), path.end(), ' '), path.end());
    if (path.empty()) continue;
    s.moduleAliases[path] = path;
    if (!alias.empty()) s.moduleAliases[alias] = path;
  }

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
        s.env[p.name]   = slotCell;
        s.types[p.name] = typeHead(p.type);
        s.spillCells.push_back(slotCell);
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
    if (!stmt.stmtKeyword.empty()) {
      result.error = std::format("statement '{}' unsupported in frag {}",
                                 stmt.stmtKeyword, frag.name);
      return result;
    }
    std::string err;
    const auto slot = emitExpr(s, stmt.expr, stmt.expr.root, err);
    if (slot == noCell) {
      result.error = std::format("{} in frag {}", err, frag.name);
      return result;
    }
    if (stmt.letBinding) {
      s.env[stmt.name] = slot;
      // The declared annotation wins; then literal-kind inference — a
      // `let xs := [..]` types as List without needing the annotation
      // the extent dropped. A bare-identifier RHS is an alias: inherit
      // the source's type head so `let p := xs; p[0]` dispatches like
      // `xs[0]` would.
      auto t = !stmt.annotatedType.empty() ? typeHead(stmt.annotatedType)
                                           : inferType(stmt.expr.root);
      if (t.empty() && stmt.expr.root.kind == ManifestExprKind::Ident) {
        if (const auto it = s.types.find(stmt.expr.root.text);
            it != s.types.end())
          t = it->second;
      }
      if (!t.empty()) s.types[stmt.name] = t;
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
  // +d.grab params / +d.refs body-cell wings. emitBody drops first so
  // the epilogue's own Value op doesn't mark the fragment impure.
  s.emitBody              = false;
  const auto bodyImpure   = s.impure;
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
  // Cell fields are reference cells: an integer is never a cell.
  const auto refTo = [&](CellRef target) {
    return zigzag::vortex::makeReferenceCell(
        arena, zigzag::vortex::CellReference{target});
  };
  addVar("entry", refTo(entryOp));
  addVar("result_slot", refTo(resultSlot));
  addVar("produced_slot", refTo(prodCell));

  std::string resType = "Int";
  for (const auto &sig : manifest.sigs) {
    if (sig.owner != frag.ordinal) continue;
    const auto parsed = parseSignatureText(sig.text);
    if (parsed.shape == SigShape::Params && !parsed.type.empty())
      resType = parsed.type;
    break;
  }
  addVar("result_type", arena.makeCell(resType));
  addVar("pure",
         arena.makeScalarCell(bodyImpure ? std::int64_t{0} : std::int64_t{1}));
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
    // A spec member names its cell by reference, as buildFragmentFromSpec
    // reads it.
    const auto r = zigzag::vortex::makeReferenceCell(
        arena, zigzag::vortex::CellReference{c});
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
