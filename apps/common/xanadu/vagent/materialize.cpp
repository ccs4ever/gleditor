#include "common/xanadu/vagent/materialize.hpp"

#include <algorithm>
#include <charconv>
#include <format>
#include <map>
#include <memory>
#include <ranges>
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

/// An emitter's answer: the cell holding the expression's value, or none when
/// it refused, with the reason in its `err` argument.
using Emitted = std::optional<CellRef>;

using zigzag::CellRef;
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
  std::optional<CellRef> programRoot;
  std::optional<CellRef> agentRoot;
  // Body-phase impurity for the spec's `pure` var — meta.cpp's
  // kImpure set. emitBody flips false before the epilogue so the
  // epilogue's own Value op doesn't flag every fragment impure.
  bool emitBody{true};
  bool impure{false};
  // The fragment's Fail op — scan builtins bind a ref-box naming it as
  // their failure target. Minted unchained: it is a jump target, not a
  // sequential op (compiler.cpp's cells_->fail).
  std::optional<CellRef> failOp_;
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
  std::optional<CellRef> *mintCapture{nullptr};

  CellRef failOp() {
    if (!failOp_) failOp_ = track(vm.mintOpcode(OpcodeKind::Fail));
    return *failOp_;
  }

  CellRef track(CellRef c) {
    bodyCells.push_back(c);
    return c;
  }

  CellRef mintOp(OpcodeKind kind) { return mintNamedOp(kind, {}); }

  // mintOp with caller-chosen content — the `#`-dispatch label a
  // host-call Nop carries so VortexStdLib::serviceHostOp keys on it.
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

  // A value that names a cell is a typed reference cell, as compiler.cpp's
  // reference() mints it: reading the slot as a value gives the reference.
  CellRef refValue(CellRef target) {
    return track(zigzag::vortex::makeReferenceCell(
        arena, zigzag::vortex::CellReference{target}));
  }

  // An operand that a cell-taking op reads is the cell itself: a reference
  // literal in the slot would name the reference cell, so it unwraps to its
  // target. A computed slot stays as it is; the VM publishes what it names.
  CellRef operandCell(CellRef slot) {
    if (const auto target = core.referenceTarget(slot)) return *target;
    return slot;
  }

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

Emitted emitExpr(EmitterState &s, const ExprParse &p, const ManifestExpr &e,
                 std::string &err);
Emitted emitIf(EmitterState &s, const ExprParse &p, const ManifestExpr &e,
               std::string &err);
CellRef answerOrFail(EmitterState &s, CellRef answer);
CellRef truthOrFail(EmitterState &s, CellRef truth);
CellRef hostAnswer(EmitterState &s, std::string_view label,
                   std::span<const CellRef> in, std::string_view abi);
Emitted emitNegation(EmitterState &s, const ExprParse &p, const ManifestExpr &e,
                     std::string &err);
Emitted emitAlternation(EmitterState &s, const ExprParse &p,
                        const ManifestExpr &e, std::string &err);
Emitted emitConjunction(EmitterState &s, const ExprParse &p,
                        const ManifestExpr &e, std::string &err);
Emitted emitScanChoice(EmitterState &s, const ExprParse &p,
                       const ManifestExpr &e, std::string &err);
Emitted emitExprNode(EmitterState &s, const ExprParse &p, const ManifestExpr &e,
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
  known = false;
  return OpcodeKind::Nop;
}

Emitted emitUnary(EmitterState &s, const ExprParse &p, const ManifestExpr &e,
                  std::string &err) {
  // `not e` succeeds with () when e fails (compiler.cpp's Unary arm).
  // Prefix `!` is generation over a Str or List, which fragments do
  // not lower.
  if (e.op == "not") return emitNegation(s, p, e, err);
  if (e.op != "#NEG") {
    err = std::format("unsupported unary op {}", e.op);
    return std::nullopt;
  }
  const Emitted operandEmitted = emitExpr(s, p, e.args.at(0), err);
  if (!operandEmitted) return std::nullopt;
  const CellRef operand = *operandEmitted;
  const auto out        = s.track(s.arena.makeCell());
  const auto op         = s.mintOp(OpcodeKind::Neg);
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

Emitted emitBinary(EmitterState &s, const ExprParse &p, const ManifestExpr &e,
                   std::string &err) {
  // Goal operators before the scalar table: `|`/`&` are ordered
  // choice/conjunction over the Choice/Fail substrate, not logical
  // And/Or, which do not exist (compiler.cpp's Binary arms). `?` is the
  // scan-choice form of the same substrate.
  if (e.op == "|") return emitAlternation(s, p, e, err);
  if (e.op == "&") return emitConjunction(s, p, e, err);
  if (e.op == "?") return emitScanChoice(s, p, e, err);
  // `to`/`..` materialize a List<Int> host call, not a scalar op
  // (compiler.cpp's Range arm).
  if ((e.op == "to" || e.op == "..") &&
      (e.args.size() == 2 || e.args.size() == 3)) {
    const Emitted loEmitted = emitExpr(s, p, e.args[0], err);
    if (!loEmitted) return std::nullopt;
    const CellRef lo        = *loEmitted;
    const Emitted hiEmitted = emitExpr(s, p, e.args[1], err);
    if (!hiEmitted) return std::nullopt;
    const CellRef hi = *hiEmitted;
    CellRef step     = s.track(s.arena.makeScalarCell(std::int64_t{1}));
    if (e.args.size() == 3) {
      const Emitted stepEmitted = emitExpr(s, p, e.args[2], err);
      if (!stepEmitted) return std::nullopt;
      step = *stepEmitted;
    }
    const CellRef in[3] = {lo, hi, step};
    return s.hostCall("#RANGE_LIST", in);
  }
  bool known      = false;
  const auto kind = binaryOpcode(e.op, known);
  if (!known) {
    err = std::format("unsupported binary op {}", e.op);
    return std::nullopt;
  }
  const Emitted leftEmitted = emitExpr(s, p, e.args.at(0), err);
  if (!leftEmitted) return std::nullopt;
  const CellRef left         = *leftEmitted;
  const Emitted rightEmitted = emitExpr(s, p, e.args.at(1), err);
  if (!rightEmitted) return std::nullopt;
  const CellRef right = *rightEmitted;
  const auto out      = s.track(s.arena.makeCell());
  const auto op       = s.mintOp(kind);
  s.bindIn(op, left);
  s.bindIn(op, right);
  s.bindOut(op, out);
  if (!isComparison(kind)) return out;
  // A comparison is a goal check, not a Bool producer: it yields its
  // right operand or fails (compiler.cpp's comparison arm). The Bool
  // from the compare op only steers a Branch — truthy writes the right
  // operand to the result, falsy spins to Jump(Fail). Everything that
  // consumes a comparison (`if`, `while`, guards, `&`) then needs no
  // gate of its own.
  const auto result = s.track(s.arena.makeCell());
  const auto branch = s.mintOp(OpcodeKind::Branch);
  s.bindIn(branch, out);
  const auto failJump = s.mintOp(OpcodeKind::Jump);
  s.bindIn(failJump, s.refCell(s.failOp()));
  std::optional<CellRef> writeEntry;
  s.rawNextMint = true;
  s.mintCapture = &writeEntry;
  resultWrite(s, result, right);
  s.bindIn(branch, s.refCell(writeEntry.value_or(s.opChain.back())));
  return result;
}

Emitted emitLiteral(EmitterState &s, const ManifestExpr &e, std::string &err) {
  const auto &t = e.text;
  // Literals are tracked like inlang's lit.* arms — the spec's refs
  // wing must cover every cell the fragment can reach, result_slot
  // included.
  // `none` initialises an empty place: the VM's absence marker
  // (compiler.cpp's absentCell).
  // `fail` has no value: it jumps to the fail target, and the cell it
  // hands back is never written.
  if (t == "fail") {
    const auto jump = s.mintOp(OpcodeKind::Jump);
    s.bindIn(jump, s.refCell(s.failOp()));
    return s.track(s.arena.makeCell());
  }
  if (t == "none") {
    const auto cell = s.track(s.arena.makeCell());
    (void)s.arena.setAbsent(cell);
    return cell;
  }
  if (t.size() >= 2 && t.front() == '"' && t.back() == '"')
    return s.track(textCell(s.arena, t.substr(1, t.size() - 2)));
  // Integer digits only — the .vagent lexer has no float literal kind.
  if (!t.empty() && std::all_of(t.begin(), t.end(),
                                [](char c) { return c >= '0' && c <= '9'; })) {
    std::int64_t v       = 0;
    const auto [ptr, ec] = std::from_chars(t.data(), t.data() + t.size(), v);
    if (ec != std::errc{} || ptr != t.data() + t.size()) {
      err = std::format("integer literal '{}' out of range", t);
      return std::nullopt;
    }
    return s.track(s.arena.makeScalarCell(v));
  }
  // Float/Duration/MicroVersion toks parse as Literal but have no
  // scalar-cell lowering yet — refuse rather than degrade to text.
  err = std::format("literal '{}' unsupported", t);
  return std::nullopt;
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
  // RunCall/RunResume read head, fail target and args rank as the cells
  // themselves and the entry dimension as its dimension cell.
  const auto failRef  = s.refCell(s.failOp());
  const auto entryDim = s.core.findOrMintDimension("d.entry");
  box                 = s.operandCell(box);
  argsRankRef         = s.operandCell(argsRankRef);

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
Emitted emitUserCall(EmitterState &s, std::string_view name,
                     std::span<const CellRef> args, std::size_t spillMark,
                     std::string &err) {
  const auto it = s.callTargets->find(std::string{name});
  if (it == s.callTargets->end()) {
    err = std::format("call to '{}' unsupported", name);
    return std::nullopt;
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
  return emitCallOps(s, head, argsRank, spillMark);
}

// `run(operand)` / `run(operand, [args…])` — §6.2's dynamic call:
// the operand evaluates to a head-valued cell, so RunCall resolves
// head→entry at run time and no callTargets entry is needed. The
// args list literal's rank already carries the +d.grab/+d.step walk
// emitList builds — it doubles as the staged-args rank.
Emitted emitRunCall(EmitterState &s, const ManifestExpr &e,
                    std::span<const CellRef> args, std::size_t spillMark,
                    std::string &err) {
  // e.args = [run, operand] or [run, operand, argsList]; `args` holds
  // the emitted operand cells in the same order.
  CellRef argsRankRef;
  if (args.size() == 2) {
    if (e.args[2].kind != ManifestExprKind::List) {
      err = "'run' args must be a list literal";
      return std::nullopt;
    }
    argsRankRef = args[1]; // emitList's reference(head) — the rank ref
  } else if (args.size() == 1) {
    const auto argsRank = s.track(s.arena.makeCell());
    argsRankRef         = argsRank;
  } else {
    err = "'run' takes an operand and an optional args list";
    return std::nullopt;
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
Emitted emitModuleCall(EmitterState &s, const ExprParse &p,
                       const ManifestExpr &e, std::string_view module,
                       std::string &err) {
  const auto &callee = e.args.front();
  const auto *spec   = moduleCallSpec(module, callee.text);
  if (!spec) {
    err = std::format("module call '{}.{}' unsupported", module, callee.text);
    return std::nullopt;
  }
  const auto arity = e.args.size() - 1;
  if (static_cast<int>(arity) != spec->arity) {
    err = std::format("'{}' takes {} argument{}", callee.text, spec->arity,
                      spec->arity == 1 ? "" : "s");
    return std::nullopt;
  }
  std::vector<CellRef> operands;
  operands.reserve(arity);
  for (std::size_t i = 1; i < e.args.size(); ++i) {
    const Emitted slotEmitted = emitExpr(s, p, e.args[i], err);
    if (!slotEmitted) return std::nullopt;
    const CellRef slot = *slotEmitted;
    operands.push_back(slot);
  }
  if (spec->label == "#MAP_SET") appendMapSetMarks(s, e, operands);
  return hostAnswer(s, spec->label, operands, spec->resultType);
}

std::string inferType(const ManifestExpr &e);

// payloadMayBeCellRef's type-head approximation: definite scalars
// don't mark; everything else — cell-ish types, untyped — marks
// conservatively like compiler.cpp's Any/Bottom arms.
bool mayBeCellRef(const ManifestExpr &e, EmitterState &s) {
  auto t = inferType(e);
  if (t.empty() && e.kind == ManifestExprKind::Ident) {
    if (const auto it = s.types.find(e.text); it != s.types.end())
      t = it->second;
  }
  if (t.empty()) return true;
  return t != "Int" && t != "Float" && t != "Str" && t != "Unit" &&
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
Emitted emitMapMethodCall(EmitterState &s, const ExprParse &p,
                          const ManifestExpr &e, std::string &err) {
  const auto &callee = e.args.front();
  const auto &recv   = callee.args.front();
  const auto *spec   = mapMethodSpec(callee.text);
  if (!spec) {
    err = "member/module callees unsupported";
    return std::nullopt;
  }
  const auto arity = e.args.size() - 1;
  if (static_cast<int>(arity) != spec->userArity) {
    err = std::format("'{}' takes {} argument{}", callee.text, spec->userArity,
                      spec->userArity == 1 ? "" : "s");
    return std::nullopt;
  }
  std::string rtype;
  if (const auto it = s.types.find(recv.text); it != s.types.end())
    rtype = it->second;
  if (rtype != "Map") {
    err = std::format("method '{}' on {} base", callee.text,
                      rtype.empty() ? "untyped" : rtype);
    return std::nullopt;
  }
  const auto rit = s.env.find(recv.text);
  if (rit == s.env.end()) {
    err = std::format("unbound receiver '{}'", recv.text);
    return std::nullopt;
  }
  std::vector<CellRef> operands;
  operands.reserve(arity + 2);
  operands.push_back(rit->second);
  for (std::size_t i = 1; i < e.args.size(); ++i) {
    const Emitted slotEmitted = emitExpr(s, p, e.args[i], err);
    if (!slotEmitted) return std::nullopt;
    const CellRef slot = *slotEmitted;
    operands.push_back(slot);
  }
  if (spec->label == "#MAP_SET") appendMapSetMarks(s, e, operands);
  return hostAnswer(s, spec->label, operands, spec->resultType);
}

// `name(args…)` — the builtin-call subset compiler.cpp's
// emitBuiltinCall lowers to scalar ops and one host call. The callee
// must be a bare identifier; member/module callees, `run`, the scan
// builtins and the cell-program specials stay named refusals.
Emitted emitCall(EmitterState &s, const ExprParse &p, const ManifestExpr &e,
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
    return std::nullopt;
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
    const Emitted slotEmitted = emitExpr(s, p, e.args[i], err);
    if (!slotEmitted) return std::nullopt;
    const CellRef slot = *slotEmitted;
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
    if (!need(1)) return std::nullopt;
    return args[0];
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
      if (!need(1)) return std::nullopt;
      return opN(k, args);
    }
  }
  if (name == "min" || name == "max") {
    if (!need(2)) return std::nullopt;
    return opN(name == "min" ? OpcodeKind::Min : OpcodeKind::Max, args);
  }
  if (name == "clamp") {
    if (!need(3)) return std::nullopt;
    return opN(OpcodeKind::Clamp, args);
  }
  // `byte_at(s,i)` — the surface op is 0-based with `none` outside
  // [0,size); the VM's ByteAt is 1-based/from-end, so the index is
  // clamped at -1 then shifted +1 (emitBuiltinCall's byte_at arm).
  if (name == "byte_at") {
    if (!need(2)) return std::nullopt;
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
    if (!need(3)) return std::nullopt;
    const CellRef adjIn[2]   = {args[1], scalar(1)};
    const auto adjStart      = opN(OpcodeKind::Add, adjIn);
    const CellRef sliceIn[3] = {args[0], adjStart, args[2]};
    return opN(OpcodeKind::StrSlice, sliceIn);
  }
  // `make_cell(v)` — opaque-impure cell mint. vql refuses a New whose
  // output is pre-bound in a run-reachable fragment (a re-run would reuse
  // the creation output), so the mint goes through the host verbs: the
  // `#ZZ_MAKE_CELL` call answers a reference to a fresh cell each run and
  // `#ZZ_SET_VALUE` writes v there. The result is that reference.
  if (name == "make_cell") {
    if (!need(1)) return std::nullopt;
    const auto made        = s.hostCall("#ZZ_MAKE_CELL", {});
    const CellRef setIn[2] = {made, args[0]};
    s.hostCall("#ZZ_SET_VALUE", setIn);
    return made;
  }
  // `program()`/`agent_cell()` — ref-boxes naming the bind-set roots;
  // an unbound root degrades to home like compiler.cpp's fallback.
  if (name == "program" || name == "agent_cell") {
    if (!need(0)) return std::nullopt;
    const auto root = name == "program" ? s.programRoot : s.agentRoot;
    return s.refValue(root.value_or(s.core.home()));
  }
  // `boot_writer()`/`boot_linker()` — the staged bootstrap pair heads,
  // minted once and filed on the program root's vars by the runtime.
  if (name == "boot_writer" || name == "boot_linker") {
    if (!need(0)) return std::nullopt;
    const auto boot = ensureBootstrapPair(s.core, s.vm, s.core.home());
    if (!boot) {
      err = boot.error();
      return std::nullopt;
    }
    const auto head = name == "boot_writer" ? boot->writer : boot->linker;
    return s.refValue(head);
  }
  // Scan builtins — arg + the Fail op itself as target → scan op, the
  // emitBuiltinCall scan arms. tab/move write the cursor (impure via kImpure);
  // the query scans only read the rank.
  static constexpr std::pair<std::string_view, OpcodeKind> kScanOps[] = {
      {"tab", OpcodeKind::ScanTab},     {"move", OpcodeKind::ScanMove},
      {"match", OpcodeKind::ScanMatch}, {"many", OpcodeKind::ScanMany},
      {"upto", OpcodeKind::ScanUpto},   {"any", OpcodeKind::ScanAny},
      {"find", OpcodeKind::ScanFind},
  };
  for (const auto &[n, k] : kScanOps) {
    if (name == n) {
      if (!need(1)) return std::nullopt;
      const auto out = s.track(s.arena.makeCell());
      const auto op  = s.mintOp(k);
      s.bindIn(op, args[0]);
      s.bindIn(op, s.refCell(s.failOp()));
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
      return std::nullopt;
    }
    const auto out = s.track(s.arena.makeCell());
    const auto op =
        s.mintOp(name == "pos" ? OpcodeKind::ScanPos : OpcodeKind::ScanSubject);
    if (!args.empty()) s.bindIn(op, args[0]);
    s.bindIn(op, s.refCell(s.failOp()));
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
      return std::nullopt;
    }
    if (spec->label == "#MAP_SET") appendMapSetMarks(s, e, args);
    return hostAnswer(s, spec->label, args, spec->resultType);
  }
  err = std::format("call to '{}' unsupported", name);
  return std::nullopt;
}

// The type-head of a sig/annotation spelling — "List < Int >" →
// "List". Index dispatch only needs the head.
std::string typeHead(std::string_view type) {
  const auto cut = type.find_first_of(" <");
  return std::string{type.substr(0, cut)};
}

// The host ABI labels "Opt" and "Bool" are answers, not surface types:
// a Maybe answer is its payload (untyped here) and a Truth answer is ().
std::string surfaceHead(std::string_view abi) {
  if (abi == "Opt") return "";
  if (abi == "Bool") return "Unit";
  return std::string{abi};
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
  if (name == "head_of" || name == "make_cell" || name == "program" ||
      name == "agent_cell")
    return "Cell";
  // Unqualified stdlib exports carry their result head in the table.
  if (const auto *spec = stdCallSpec(name); spec && !spec->resultType.empty())
    return surfaceHead(spec->resultType);
  return "";
}

// Literal-kind inference for index dispatch — the same heads the sig
// spellings produce. Anything non-literal stays "" (untyped); `let`
// aliases resolve at the binding site where the types env is visible.
std::string inferType(const ManifestExpr &e) {
  switch (e.kind) {
  case ManifestExprKind::Literal:
    if (e.text == "none" || e.text == "fail") return "";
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
            return surfaceHead(spec->resultType);
        } else if (const auto *spec = mapMethodSpec(callee.text);
                   spec && !spec->resultType.empty()) {
          return surfaceHead(spec->resultType);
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
// the slice), sequences→#RANK_AT / #RANK_SLICE with VAgent's 1-based
// surface translated to the VM's 0-based operands.
// Untyped bases refuse rather than guess the op.
CellRef emitComputed(EmitterState &s, const OpcodeKind kind,
                     const std::initializer_list<CellRef> in) {
  const auto out = s.track(s.arena.makeCell());
  const auto op  = s.mintOp(kind);
  for (const auto cell : in) s.bindIn(op, cell);
  s.bindOut(op, out);
  return out;
}

Emitted emitIndex(EmitterState &s, const ExprParse &p, const ManifestExpr &e,
                  std::string &err) {
  const auto &base = e.args.at(0);
  const auto &idx  = e.args.at(1);
  std::string baseType;
  if (base.kind == ManifestExprKind::Ident) {
    const auto it = s.types.find(base.text);
    if (it != s.types.end()) baseType = it->second;
    if (baseType.empty()) {
      err = std::format("index on untyped identifier '{}'", base.text);
      return std::nullopt;
    }
  } else {
    baseType = inferType(base);
    if (baseType.empty()) {
      err = "index on untyped expression";
      return std::nullopt;
    }
  }
  const Emitted baseSlotEmitted = emitExpr(s, p, base, err);
  if (!baseSlotEmitted) return std::nullopt;
  const CellRef baseSlot = *baseSlotEmitted;

  // A `..`/`to` index with two operands is the slice form — lo/hi go
  // to the slice op verbatim (its own negative-wrap/bounds edges own
  // the domain, per emitIndex's Range arm).
  const bool sliceForm = idx.kind == ManifestExprKind::Binary &&
                         idx.args.size() == 2 &&
                         (idx.op == ".." || idx.op == "to");

  if (baseType == "Map") {
    const Emitted keySlotEmitted = emitExpr(s, p, idx, err);
    if (!keySlotEmitted) return std::nullopt;
    const CellRef keySlot = *keySlotEmitted;
    const CellRef in[2]   = {baseSlot, keySlot};
    return answerOrFail(s, s.hostCall("#MAP_GET", in));
  }
  if (baseType == "Str") {
    Emitted lo, hi;
    if (sliceForm) {
      lo = emitExpr(s, p, idx.args.at(0), err);
      if (!lo) return std::nullopt;
      hi = emitExpr(s, p, idx.args.at(1), err);
      if (!hi) return std::nullopt;
    } else {
      lo = emitExpr(s, p, idx, err);
      if (!lo) return std::nullopt;
      hi = lo; // `s[k]` is the [k,k] interval
    }
    const CellRef in[3] = {baseSlot, *lo, *hi};
    const auto out      = s.track(s.arena.makeCell());
    const auto op       = s.mintOp(OpcodeKind::StrSlice);
    for (const auto c : in) s.bindIn(op, c);
    s.bindOut(op, out);
    return out;
  }
  // A list, CellList and tuple count from 1 at VAgent's surface. Translate a
  // scalar position to the VM's 0-based #RANK_AT. For a slice, translate both
  // bounds: a non-negative k becomes k-1 and a negative k becomes N+k, then
  // call the VM's 0-based inclusive #RANK_SLICE.
  if (baseType == "List" || baseType == "CellList" || baseType == "Tuple") {
    const auto one  = s.track(s.arena.makeScalarCell(std::int64_t{1}));
    const auto zero = s.track(s.arena.makeScalarCell(std::int64_t{0}));
    if (sliceForm) {
      const Emitted rawLoEmitted = emitExpr(s, p, idx.args.at(0), err);
      if (!rawLoEmitted) return std::nullopt;
      const CellRef rawLo        = *rawLoEmitted;
      const Emitted rawHiEmitted = emitExpr(s, p, idx.args.at(1), err);
      if (!rawHiEmitted) return std::nullopt;
      const CellRef rawHi     = *rawHiEmitted;
      const CellRef sizeIn[1] = {baseSlot};
      const auto size         = s.hostCall("#RANK_SIZE", sizeIn);
      const auto normalize    = [&](const CellRef raw) {
        const auto negative = emitComputed(s, OpcodeKind::Lt, {raw, zero});
        const auto normal   = emitComputed(s, OpcodeKind::Sub, {raw, one});
        const auto span     = emitComputed(s, OpcodeKind::Add, {size, one});
        const auto scaled = emitComputed(s, OpcodeKind::Mul, {negative, span});
        return emitComputed(s, OpcodeKind::Add, {normal, scaled});
      };
      const auto lo       = normalize(rawLo);
      const auto hi       = normalize(rawHi);
      const CellRef in[3] = {baseSlot, lo, hi};
      return answerOrFail(s, s.hostCall("#RANK_SLICE", in));
    }
    const Emitted idxSlotEmitted = emitExpr(s, p, idx, err);
    if (!idxSlotEmitted) return std::nullopt;
    const CellRef idxSlot = *idxSlotEmitted;
    const auto zeroBased  = emitComputed(s, OpcodeKind::Sub, {idxSlot, one});
    // A CellList is a rank named by its head cell, whereas a list value is
    // already a reference. A host op receives rendered operands, so name the
    // rank head through a reference cell; otherwise its text would arrive
    // and name no cell.
    const auto subject =
        baseType == "CellList" ? s.refValue(s.operandCell(baseSlot)) : baseSlot;
    const CellRef in[2] = {subject, zeroBased};
    return answerOrFail(s, s.hostCall("#RANK_AT", in));
  }
  err = std::format("index on {} base unsupported", baseType);
  return std::nullopt;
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
Emitted emitCellsPath(EmitterState &s, const ManifestExpr &e,
                      std::string &err) {
  const auto path = parseCellsPath(e.text, SourceLocation{});
  if (!path) {
    err = std::format("cells path: {}", path.error().detail);
    return std::nullopt;
  }
  bool follow            = false;
  const Emitted anchored = [&]() -> Emitted {
    switch (path->anchor.kind) {
    case CellsPath::Anchor::Kind::Home:
      return s.core.home();
    case CellsPath::Anchor::Kind::LiteralCell:
      err = "cells-path literal-cell anchor unsupported";
      return std::nullopt;
    case CellsPath::Anchor::Kind::Variable: {
      const auto it = s.env.find(path->anchor.variable);
      if (it == s.env.end()) {
        err = std::format("cells-path anchor '{}' unbound",
                          path->anchor.variable);
        return std::nullopt;
      }
      // The binding is a ref-box; follow makes Linked read through it.
      follow = true;
      return it->second;
    }
    }
    return std::nullopt;
  }();
  if (!anchored) return std::nullopt;
  CellRef subject = *anchored;

  // Scalar constants the VM reads by value — fresh cells stand in for
  // compiler.cpp's canonical zero/minusOne/true literals.
  const auto zero     = s.track(s.arena.makeScalarCell(std::int64_t{0}));
  const auto minusOne = s.track(s.arena.makeScalarCell(std::int64_t{-1}));
  // New's append flag is the Bool true compiler.cpp's literalCell binds.
  const auto yes       = s.track(s.arena.makeScalarCell(true));
  const auto dimScalar = [&](std::string_view name) {
    return s.core.findOrMintDimension(name);
  };
  const auto signScalar = [&](bool neg) {
    return s.track(
        s.arena.makeScalarCell(neg ? std::int64_t{-1} : std::int64_t{0}));
  };

  // Creation output cells per step — minted as the New ops emit since
  // ops run in order here (compiler.cpp mints temporaries up front for
  // its continuation-style emission).
  std::vector<std::vector<CellRef>> created(path->steps.size());
  Emitted result;
  for (std::size_t i = 0; i < path->steps.size(); ++i) {
    const auto &step = path->steps[i];
    if (!step.create) {
      const auto out = s.track(s.arena.makeCell());
      const auto op  = s.mintOp(OpcodeKind::Linked);
      s.bindIn(op, subject);
      s.bindIn(op, dimScalar(step.dim));
      s.bindIn(op, signScalar(step.neg));
      s.bindIn(op, s.track(s.arena.makeScalarCell(follow)));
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
      elements.push_back(s.refValue(subject));
    }
  } else {
    for (const auto cell : created.back()) elements.push_back(s.refValue(cell));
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

// `(a, b, …)` — emitSequence's shape: element values rank-linked under
// a fresh head on +d.grab/+d.step, the value a ref-box scalar naming
// the head.
Emitted emitTuple(EmitterState &s, const ExprParse &p, const ManifestExpr &e,
                  std::string &err) {
  if (e.args.empty()) {
    return s.refValue(s.core.emptyListCell());
  }
  std::vector<CellRef> elems;
  elems.reserve(e.args.size());
  for (const auto &el : e.args) {
    const Emitted slotEmitted = emitExpr(s, p, el, err);
    if (!slotEmitted) return std::nullopt;
    const CellRef slot = *slotEmitted;
    elems.push_back(slot);
  }
  const auto head = s.track(s.arena.makeCell());
  auto link       = [&](CellRef from, CellRef to, zigzag::DimRef dim) {
    zigzag::expectWritten(s.arena.link(from, dim, Posward, to));
  };
  link(head, s.core.dims().grab, elems.front());
  for (std::size_t i = 1; i < elems.size(); ++i)
    link(elems[i - 1], s.core.dims().step, elems[i]);
  return s.refValue(head);
}

// `[a, b, …]`: compiler.cpp's list shape, a Vlog cons term, `.`(e0,
// `.`(e1, … structural nil)), the value a ref-box scalar naming it. Each
// element is the slot its operand writes, so the term reads what the elements
// hold when it is read; a slot already linked on the term's dimensions (one
// named twice, say) stands in it as a clone, as Vlog's own terms do. The tail
// carries the nil role marker, not a bare "[]" text cell.
Emitted emitList(EmitterState &s, const ExprParse &p, const ManifestExpr &e,
                 std::string &err) {
  std::vector<CellRef> elems;
  elems.reserve(e.args.size());
  for (const auto &el : e.args) {
    const Emitted slotEmitted = emitExpr(s, p, el, err);
    if (!slotEmitted) return std::nullopt;
    const CellRef slot = *slotEmitted;
    elems.push_back(slot);
  }
  const auto &dims = s.core.dims();
  auto link        = [&](CellRef from, CellRef to, zigzag::DimRef dim) {
    zigzag::expectWritten(s.arena.link(from, dim, Posward, to));
  };
  CellRef list = s.track(s.core.vlog().makeNil());
  for (auto element : std::views::reverse(elems)) {
    if (s.arena.linked(element, dims.grab, zigzag::DimVector::NEG) ||
        s.arena.linked(element, dims.step, zigzag::DimVector::NEG) ||
        s.arena.linked(element, dims.step, Posward)) {
      const auto twin = s.track(s.arena.makeCell());
      link(zigzag::rankTail(s.arena, element, dims.clone), twin, dims.clone);
      element = twin;
    }
    const auto cons = s.track(s.arena.makeCell("."));
    link(cons, element, dims.grab);
    link(element, list, dims.step);
    list = cons;
  }
  return s.refValue(list);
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

Emitted emitExprNode(EmitterState &s, const ExprParse &p, const ManifestExpr &e,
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
      return std::nullopt;
    }
    const Emitted baseEmitted = emitExpr(s, p, e.args.at(0), err);
    if (!baseEmitted) return std::nullopt;
    const CellRef base = *baseEmitted;
    const auto out     = s.track(s.arena.makeCell());
    const auto op      = s.mintOp(OpcodeKind::Find);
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
      return std::nullopt;
    }
    const auto marshaled = marshalTermExpr(
        s.arena, s.core, *ast,
        [&](std::string_view name) -> std::optional<CellRef> {
          const auto it = s.env.find(std::string{name});
          return it != s.env.end() ? zigzag::present(it->second) : std::nullopt;
        });
    if (!marshaled) {
      err = std::format("record literal does not marshal: {}",
                        marshaled.error().detail);
      return std::nullopt;
    }
    // The value is the ref to the term cell — compiler.cpp's
    // recordCells_ arm emits literalCell(int64(term)), not the term
    // itself; the term stays tracked so the refs wing covers it.
    const auto term = s.track(*marshaled);
    return s.refValue(term);
  }
  case ManifestExprKind::Call:
    return emitCall(s, p, e, err);
  case ManifestExprKind::Index:
    return emitIndex(s, p, e, err);
  case ManifestExprKind::List:
    return emitList(s, p, e, err);
  case ManifestExprKind::Tuple:
    // Tuple lowers through emitSequence's rank-materialization, as
    // compiler.cpp's does.
    return emitTuple(s, p, e, err);
  case ManifestExprKind::CellsPath:
    return emitCellsPath(s, e, err);
  case ManifestExprKind::If:
    return emitIf(s, p, e, err);
  case ManifestExprKind::Unit:
    // compiler.cpp's `cells_->unit` is an unwritten temporary — Unit
    // positions never inspect the value, so a fresh cell stands in.
    return s.track(s.arena.makeCell());
  case ManifestExprKind::Other:
    err = std::format("unparsed expression extent: {}", e.text);
    return std::nullopt;
  }
  err = "unknown expression kind";
  return std::nullopt;
}

// `if c then a [else b]` — compiler.cpp's Choice/ChoiceDepth/Cut
// lowering adapted to the linear chain. ChoiceDepth reads the choice
// depth; Choice binds the else arm's entry (deferred until it mints);
// the condition runs inside the choice, so a condition that fails
// backtracks into the else arm and one that succeeds, whatever its
// value, reaches the Cut. Cut spin-links to the then entry once minted;
// both arms Value-converge into a shared result cell. The else arm's
// terminal Jump defers to the next minted op — the chain's natural
// continuation. Arms that mint no ops (literals) converge on their
// Value op, which doubles as the arm entry.
Emitted emitIf(EmitterState &s, const ExprParse &p, const ManifestExpr &e,
               std::string &err) {
  const auto result = s.track(s.arena.makeCell());
  const auto zero   = s.track(s.arena.makeScalarCell(std::int64_t{0}));
  const auto minus1 = s.track(s.arena.makeScalarCell(std::int64_t{-1}));

  const auto depthCell = s.track(s.arena.makeCell());
  const auto readDepth = s.mintOp(OpcodeKind::ChoiceDepth);
  s.bindOut(readDepth, depthCell);
  const auto choice = s.mintOp(OpcodeKind::Choice);

  const Emitted condCellEmitted = emitExpr(s, p, e.args[0], err);
  if (!condCellEmitted) return std::nullopt;
  const auto cutOp = s.mintOp(OpcodeKind::Cut);
  s.bindIn(cutOp, depthCell);

  // Else arm first (physical order is irrelevant — entries are refs).
  std::optional<CellRef> elseEntry;
  std::optional<CellRef> elseEndJump;
  {
    const bool hasElse = e.args.size() == 3;
    s.rawNextMint      = true;
    s.mintCapture      = &elseEntry;
    const Emitted elseVal =
        hasElse
            ? emitExpr(s, p, e.args[2], err)
            : emitExpr(s, p, ManifestExpr{.kind = ManifestExprKind::Unit}, err);
    if (!elseVal) {
      s.rawNextMint = false;
      s.mintCapture = nullptr;
      return std::nullopt;
    }
    const auto out     = s.track(s.arena.makeCell());
    const auto valueOp = s.mintOp(OpcodeKind::Value);
    s.bindIn(valueOp, result);
    s.bindIn(valueOp, zero);
    s.bindIn(valueOp, minus1);
    s.bindIn(valueOp, *elseVal);
    s.bindOut(valueOp, out);
    if (!elseEntry) elseEntry = valueOp;
    // The join target doesn't exist until the whole `if` is emitted —
    // registering now would let the then-arm's first mint claim it.
    elseEndJump = s.mintOp(OpcodeKind::Jump);
  }

  std::optional<CellRef> thenEntry;
  {
    s.rawNextMint         = true;
    s.mintCapture         = &thenEntry;
    const Emitted thenVal = emitExpr(s, p, e.args[1], err);
    if (!thenVal) {
      s.rawNextMint = false;
      s.mintCapture = nullptr;
      return std::nullopt;
    }
    const auto out     = s.track(s.arena.makeCell());
    const auto valueOp = s.mintOp(OpcodeKind::Value);
    s.bindIn(valueOp, result);
    s.bindIn(valueOp, zero);
    s.bindIn(valueOp, minus1);
    s.bindIn(valueOp, *thenVal);
    s.bindOut(valueOp, out);
    if (!thenEntry) thenEntry = valueOp;
  }

  // Only now is the join known: the next mintImpl after emitIf returns
  // is the continuation both arms must reach.
  s.pendingJoin.push_back(*elseEndJump);
  s.spinLink(cutOp, *thenEntry);
  s.bindIn(choice, s.refCell(*elseEntry));
  return result;
}

// A Maybe host answer (ABI "Opt") — compiler.cpp's answerOrFail:
// #OPT_IS_SOME gates #OPT_UNWRAP against the fragment Fail. The unwrap's
// out cell IS the value; the no-answer path backtracks.
CellRef answerOrFail(EmitterState &s, CellRef answer) {
  const CellRef isSomeArg[] = {answer};
  const auto isSome         = s.hostCall("#OPT_IS_SOME", isSomeArg);
  const auto branch         = s.mintOp(OpcodeKind::Branch);
  s.bindIn(branch, isSome);
  const auto failJump = s.mintOp(OpcodeKind::Jump);
  s.bindIn(failJump, s.refCell(s.failOp()));
  std::optional<CellRef> thenEntry;
  s.rawNextMint             = true;
  s.mintCapture             = &thenEntry;
  const CellRef unwrapArg[] = {answer};
  const auto inner          = s.hostCall("#OPT_UNWRAP", unwrapArg);
  s.bindIn(branch, s.refCell(thenEntry.value_or(s.opChain.back())));
  return inner;
}

// A Truth host answer (ABI "Bool") — () on true, a failure on false.
CellRef truthOrFail(EmitterState &s, CellRef truth) {
  const auto result = s.track(s.arena.makeCell());
  const auto unit   = s.track(s.arena.makeCell());
  const auto branch = s.mintOp(OpcodeKind::Branch);
  s.bindIn(branch, truth);
  const auto failJump = s.mintOp(OpcodeKind::Jump);
  s.bindIn(failJump, s.refCell(s.failOp()));
  std::optional<CellRef> thenEntry;
  s.rawNextMint = true;
  s.mintCapture = &thenEntry;
  resultWrite(s, result, unit);
  s.bindIn(branch, s.refCell(thenEntry.value_or(s.opChain.back())));
  return result;
}

CellRef hostAnswer(EmitterState &s, std::string_view label,
                   std::span<const CellRef> in, std::string_view abi) {
  const auto out = s.hostCall(label, in);
  if (abi == "Opt") return answerOrFail(s, out);
  if (abi == "Bool") return truthOrFail(s, out);
  return out;
}

// `not e` — compiler.cpp's Unary arm: ChoiceDepth snapshots the depth,
// Choice binds the success arm as its alternative, and e runs inline.
// If e succeeds the Cut drops the choice and the Jump fails outward; if
// e fails it backtracks into the success arm, which writes () and
// falls through to the continuation.
Emitted emitNegation(EmitterState &s, const ExprParse &p, const ManifestExpr &e,
                     std::string &err) {
  const auto result    = s.track(s.arena.makeCell());
  const auto unit      = s.track(s.arena.makeCell());
  const auto depthCell = s.track(s.arena.makeScalarCell(std::int64_t{0}));
  const auto readDepth = s.mintOp(OpcodeKind::ChoiceDepth);
  s.bindOut(readDepth, depthCell);
  const auto choice            = s.mintOp(OpcodeKind::Choice);
  const Emitted operandEmitted = emitExpr(s, p, e.args.at(0), err);
  if (!operandEmitted) return std::nullopt;
  const auto cutOp = s.mintOp(OpcodeKind::Cut);
  s.bindIn(cutOp, depthCell);
  const auto failJump = s.mintOp(OpcodeKind::Jump);
  s.bindIn(failJump, s.refCell(s.failOp()));
  std::optional<CellRef> success;
  s.rawNextMint = true;
  s.mintCapture = &success;
  resultWrite(s, result, unit);
  s.bindIn(choice, s.refCell(success.value_or(s.opChain.back())));
  return result;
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

// `a | b` — compiler.cpp's alternation arm: Choice binds the right
// arm's entry as its backtrack alternative; the left arm runs inline,
// Value-writes the shared result, then a deferred Join skips the right
// arm to the continuation. A failing left backtracks into the right
// alternative. The right arm is physically last, so its write reaches
// the continuation directly.
Emitted emitAlternation(EmitterState &s, const ExprParse &p,
                        const ManifestExpr &e, std::string &err) {
  const auto &leftE  = e.args.at(0);
  const auto &rightE = e.args.at(1);
  const auto result  = s.track(s.arena.makeCell());

  const auto choice = s.mintOp(OpcodeKind::Choice);

  // Left arm — the choice's spin continuation, runs first.
  const Emitted leftValEmitted = emitExpr(s, p, leftE, err);
  if (!leftValEmitted) return std::nullopt;
  const CellRef leftVal = *leftValEmitted;
  resultWrite(s, result, leftVal);
  // Skips the right arm — binds to the next mint after this expr.
  const auto leftEndJump = s.mintOp(OpcodeKind::Jump);

  // Right arm — raw-minted so its head is a backtrack target, not a
  // spin continuation; the Choice's alternative names it once minted.
  std::optional<CellRef> rightEntry;
  s.rawNextMint          = true;
  s.mintCapture          = &rightEntry;
  const Emitted rightVal = emitExpr(s, p, rightE, err);
  if (!rightVal) {
    s.rawNextMint = false;
    s.mintCapture = nullptr;
    return std::nullopt;
  }
  resultWrite(s, result, *rightVal);
  s.bindIn(choice, s.refCell(rightEntry.value_or(s.opChain.back())));
  s.pendingJoin.push_back(leftEndJump);
  return result;
}

// `a & b` — compiler.cpp's conjunction arm: both sides must succeed.
// The result is the right side's value — the left's is effect-only,
// and the left spins straight into the right.
Emitted emitConjunction(EmitterState &s, const ExprParse &p,
                        const ManifestExpr &e, std::string &err) {
  const auto result            = s.track(s.arena.makeCell());
  const Emitted leftValEmitted = emitExpr(s, p, e.args.at(0), err);
  if (!leftValEmitted) return std::nullopt;
  const Emitted rightValEmitted = emitExpr(s, p, e.args.at(1), err);
  if (!rightValEmitted) return std::nullopt;
  const CellRef rightVal = *rightValEmitted;
  resultWrite(s, result, rightVal);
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
Emitted emitScanChoice(EmitterState &s, const ExprParse &p,
                       const ManifestExpr &e, std::string &err) {
  const auto &leftE  = e.args.at(0);
  const auto &rightE = e.args.at(1);
  const auto result  = s.track(s.arena.makeCell());

  const Emitted leftValEmitted = emitExpr(s, p, leftE, err);
  if (!leftValEmitted) return std::nullopt;
  const CellRef leftVal = *leftValEmitted;

  const auto cursorTemp = s.track(s.arena.makeCell());
  const auto pushOp     = s.mintOp(OpcodeKind::ScanPush);
  s.bindIn(pushOp, leftVal);
  s.bindOut(pushOp, cursorTemp);

  const auto depthCell = s.track(s.arena.makeScalarCell(std::int64_t{0}));
  const auto readDepth = s.mintOp(OpcodeKind::ChoiceDepth);
  s.bindOut(readDepth, depthCell);

  const auto choice = s.mintOp(OpcodeKind::Choice);

  const Emitted rightValEmitted = emitExpr(s, p, rightE, err);
  if (!rightValEmitted) return std::nullopt;
  const CellRef rightVal = *rightValEmitted;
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
Emitted emitExpr(EmitterState &s, const ExprParse &p, const ManifestExpr &e,
                 std::string &err) {
  const auto slot = emitExprNode(s, p, e, err);
  if (slot) s.spillCells.push_back(*slot);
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
  std::optional<CellRef> resultSlot;
  for (std::size_t i = 0; i < body.size(); ++i) {
    const auto &stmt = body[i];
    if (!stmt.stmtKeyword.empty()) {
      result.error = std::format("statement '{}' unsupported in frag {}",
                                 stmt.stmtKeyword, frag.name);
      return result;
    }
    std::string err;
    const Emitted emitted = emitExpr(s, stmt.expr, stmt.expr.root, err);
    if (!emitted) {
      result.error = std::format("{} in frag {}", err, frag.name);
      return result;
    }
    const CellRef slot = *emitted;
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
  if (!resultSlot) {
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
  addVar("result_slot", refTo(*resultSlot));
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

  std::optional<CellRef> pTail;
  for (const auto &p : paramDescs) {
    const auto pCell = arena.makeCell(p.name);
    zigzag::expectWritten(
        arena.link(pCell, dims.values, Posward, arena.makeCell(p.typeName)));
    if (!pTail) {
      zigzag::expectWritten(arena.link(spec, dims.grab, Posward, pCell));
    } else {
      zigzag::expectWritten(arena.link(*pTail, dims.step, Posward, pCell));
    }
    pTail = pCell;
  }

  const auto refsDim = core.findOrMintDimension("d.refs");
  std::optional<CellRef> rTail;
  for (const auto c : s.bodyCells) {
    // A spec member names its cell by reference, as buildFragmentFromSpec
    // reads it.
    const auto r = zigzag::vortex::makeReferenceCell(
        arena, zigzag::vortex::CellReference{c});
    if (!rTail) {
      zigzag::expectWritten(arena.link(spec, refsDim, Posward, r));
    } else {
      zigzag::expectWritten(arena.link(*rTail, dims.step, Posward, r));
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
