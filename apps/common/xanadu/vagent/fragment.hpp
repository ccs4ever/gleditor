// The §6.1 fragment-object half of phase 3
// (design/vagent-metaprogramming-implementation.md:224-321): the
// pipeline-side tables the scalar Emitter lowers surviving code"…"
// literals and `run` callsites through, and `compileFragment` — the
// routine that wraps a checked fragment body in its arena-resident
// object: a head cell carrying `+d.entry → entry op`,
// `+d.values → descriptor`, the `+d.refs` marking inventory and the
// `+d.recipe` replay template meta.cpp's `std:meta` routines consume.
#ifndef COMMON_XANADU_VAGENT_FRAGMENT_HPP
#define COMMON_XANADU_VAGENT_FRAGMENT_HPP

#include <expected>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <variant>
#include <vector>

#include "common/xanadu/vagent/ast.hpp"
#include "common/xanadu/vagent/checker.hpp"
#include "common/xanadu/vagent/compiler.hpp"
#include "common/xanadu/vagent/expand.hpp"
#include "common/xanadu/vagent/records.hpp"
#include "common/xanadu/vortex/module_link.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"

namespace xanadu::vagent {

// The apparatus dimensions the fragment object hangs its metadata on.
// Names match meta.cpp's mintMetaBindSet table exactly — both sides
// file through findOrMintDimension, so whichever runs first files and
// the other resolves the same DimRef. `entry`/`refs`/`ref`/`recipe`/
// `refFor` are the phase-3 set fragment objects use;
// the remaining apparatus dims are phase-4 surfaces. `records` are the
// descriptor and image fields, VAgent's own rather than core genesis's.
struct FragmentDims {
  zigzag::DimRef entry{};       ///< d.entry — head → entry op
  zigzag::DimRef refs{};        ///< d.refs — marking inventory rank
  zigzag::DimRef ref{};         ///< d.ref — record → marked cell
  zigzag::DimRef recipe{};      ///< d.recipe — replay template rank
  zigzag::DimRef refFor{};      ///< d.refFor — ref-capture → slot
  FragmentRecordDims records{}; ///< d.fragment-* and d.image-* fields
};

// The arena-resident fragment object compileFragment hangs on one
// code"…" literal: `head` is the Code<T> value's referent (what a
// head-valued ref-box's int64 names); `entry`, `result`, `produced`
// are the body-graph cells the descriptor and the `run` convention
// reach through it.
struct FragmentObject {
  zigzag::CellRef head{};
  zigzag::CellRef entry{};
  zigzag::CellRef result{};
  zigzag::CellRef produced{};
};

// A member `def`'s callsite target: the method's fragment head, minted
// before any body lowers so a caller lowered before its callee binds it
// directly as RunCall's head, and the declared result type the callsite
// reports. The VM follows no symbol: the module `+d.symbols` symbol's
// `+d.values` edge names this same head for the host's own lookups.
//
// The method of a used capacity is one too, by its bare name and by
// `Capacity.method`: which skill's it is, is known when it runs, so `head` is
// then the cell that `install` leaves the head in.
struct MethodTarget {
  zigzag::CellRef head{};
  Type result{};
  std::vector<Parameter> parameters;
  // Whether it runs code whose changes are not known here, an import or a
  // function it was given: a condition that calls it undoes them.
  bool callsOut{false};
  // The fields it gives a value, itself or in a def it names.
  std::set<std::string, std::less<>> changes;
  // §5.2: the body holds a host verb, so the method lowers as a `+d.step`
  // spine (sym +d.values → spine root) rather than a `+d.entry` fragment —
  // statement-position calls dispatch through the executor, not RunCall.
  bool spine{};
  // The cell that `install` leaves the skill's frame in, for a capacity's.
  std::optional<zigzag::CellRef> frame;
  // Whether it is a def of a skill or a behavior, which takes the frame or the
  // instance it belongs to from its caller.
  bool owned{false};
  // The capacity of an effect, which is asked of the host in a statement of
  // its own and never called.
  std::string effectOf;
};

// A field of the agent that a `def` passed as a function gives a value, and the
// cell that holds it (kept_values.hpp).
struct KeptField {
  std::string name;
  zigzag::CellRef cell{};
};

// The body of a `lazy e` (ext.lazy), emitted but not yet a closure: its frame
// lists every cell the body can write, in the defs it calls as well, so it is
// finished once they are all emitted (Compiler::finishDelays).
struct PendingDelay {
  zigzag::CellRef frame{};
  zigzag::CellRef entry{};
  // The cell the body's value leaves in.
  zigzag::CellRef out{};
  // The CreateClosure whose operands wait for the frame, the stream of each
  // value it captures, and the frame's port for each.
  zigzag::CellRef create{};
  // The op that gives the body cells to write, once they are known.
  zigzag::CellRef open{};
  std::vector<zigzag::CellRef> streams;
  std::vector<zigzag::CellRef> ports;
  SourceLocation loc{};
};

// The function a `def`'s name stands for as a value: a closure whose frame has
// the cells of every def it reaches, so it is made once they are all emitted
// (Compiler::finishFunctions), for the CreateClosure that waits for it.
struct PendingFunction {
  std::string name;
  zigzag::CellRef head{};
  std::vector<Parameter> parameters;
  Type result{};
  zigzag::CellRef create{};
  // The fields it takes when it is called and hands back when it answers.
  std::vector<KeptField> kept;
  SourceLocation loc{};
};

// A closed `let` carried into a deferred `static` eval: the name bound
// at check time to a literal or a `static` initializer. `manifest` is
// what the eval binds the name to — a `CellValue` for a literal or
// unit init, or the initializer's `Static` node for a staged one,
// whose own pending record the drain resolves first. The eval binds a
// fresh literal cell, never the runtime slot (whose write only exists
// at run).
struct ClosedLocal {
  std::string name;
  Type type{};
  std::variant<zigzag::vortex::CellValue, const Expr *> manifest{};
};

// A `static` operand whose evaluation is deferred to the end of the
// member walk — when every member `def` head carries its body, so
// calls run order-independently and `var` initializers
// fold member results. The eval restates `target`'s content (an op
// operand literal, or a var holder); the placeholder's opaque literal
// record was already appended at emit, since a body's refs/literals
// records seal into +d.refs before the drain runs. `closed` carries
// the enclosing `let`s bound to manifest cells — the only free names
// a pure+closed operand may legally read. `expr` is the `Static` node
// itself: the operand hangs off it and diagnostics locate there.
struct PendingStatic {
  const Expr *expr{};
  zigzag::CellRef target{};
  Type type{};
  const std::map<std::string, MethodTarget, std::less<>> *methods{};
  std::vector<ClosedLocal> closed;
};

// The pipeline tables a compile carries beside the bindings: expand's
// §5.6 fragment table and per-literal metadata, the checker's
// per-fragment info (via check()'s infoOut), the capture records for
// provenance reads, and the binding table the body's cap$N aliases and
// outside references resolve through. `emitted` memoizes one head per
// literal — the same literal referenced by `let` and `run` emits once.
// A LinkedCall a body emitted for a module import's export (OAF-23): its
// holder becomes a link site on the binding of @c key under the dependency
// on @c id when the module is built.
struct ImportLinkSite {
  zigzag::CellRef holder{};
  zigzag::vortex::abi::ModuleId id;
  zigzag::vortex::abi::ExportKey key;
};

struct FragmentContext {
  const FragmentTable *fragments{};
  const std::map<FragmentKey, FragmentMeta> *meta{};
  const std::map<std::string, CaptureRecord, std::less<>> *captures{};
  const FragmentInfoMap *info{};
  const CompilerBindings *bindings{};
  // The member-method callsite table the `def` call arm resolves
  // against — flat member names (an agent's `def`s); capacity or
  // qualified calls are not in it and refuse as before.
  const std::map<std::string, MethodTarget, std::less<>> *methods{};
  // Positional constructor patterns `S(p1,…,pn)` resolve parameter
  // names through the record/event declarations — collected before
  // the lowering walk so a pattern may precede its declaration in
  // program order. Kept apart from the lowerer's `signatures` table:
  // that one feeds arity checks whose lookups are order-sensitive,
  // and populating it early would change which decls they see.
  const std::map<std::string, std::vector<Parameter>, std::less<>>
      *ctorParams{};
  // §5.5's deferred-eval sink — set by the program lowerer so `static`
  // operands evaluate once after the member walk, when every `def`
  // head carries its body, rather than at their emission
  // site. Absent, `static` evaluates eagerly at emit — the statement-
  // level path's behavior.
  std::vector<PendingStatic> *pendingStatics{};
  // The bodies of `lazy e`, finished after the member walk. Absent, each
  // statement finishes its own.
  std::vector<PendingDelay> *pendingDelays{};
  // The `def`s that stand for a function, made after the member walk too.
  std::vector<PendingFunction> *pendingFunctions{};
  // The fields a call out hands over and takes back: those that the `def`s the
  // agent passes as functions change.
  std::vector<KeptField> kept;
  // The module imports' exports by local name (OAF-23): a call of one
  // emits a LinkedCall whose holder lands in `linkSites`.
  const std::map<std::string, zigzag::vortex::abi::ImportTarget, std::less<>>
      *imports{};
  std::vector<ImportLinkSite> *linkSites{};
  // The compiling unit's module name — the `src:<module>:<line>:<col>`
  // head label's first segment (§6.7); absent for a module-less unit.
  std::optional<std::string> module;
  // Import-qualifier → module-path resolution for `Alias.export(...)`
  // callees. The checker resolves these for typing via program.imports;
  // the emitter needs the same map or a qualified call through an `as`
  // alias (`zz.make_cell`) misses moduleCallee's `std:`-prefix test and
  // lowers to emitRun instead of its `#` host op. Keys are both the
  // canonical `std:` path and any `as` alias; values are the path
  // moduleCall keys on. Absent, only literal `std:`-qualified bases
  // resolve — the pre-alias behavior.
  const std::map<std::string, std::string, std::less<>> *moduleAliases{};
  // §5.2's spine-let frame — set by the spine lowerer only while it
  // compiles one +d.step scalar segment, so the segment resolves the
  // body's accumulated `let` bindings and (when exportLets) publishes
  // its own top-level lets for later segments. Null for every other
  // fragment, leaving their bindings untouched.
  const SpineFrame *spineFrame{};
  mutable std::map<FragmentKey, FragmentObject> emitted;
};

// The exact schema the sibling's meta.cpp consumes — kept in one
// place so a schema change diffs against their readers:
//
//   head
//     +d.entry   → entry op (the fragment.entry op cell)
//     +d.name    → label cell  — code"…#label" text verbatim, else
//                  the §6.7 synthesized
//                  "src:<module>:<line>:<col>[+o<ordinal>]"
//     +d.values  → descriptor cell (core d.values, never a meta dim)
//     +d.refs    → first refs record; +d.step chains the rest
//     +d.recipe  → first recipe member; +d.step chains the rest
//
//   descriptor
//     +d.fragment-result → result record: +d.values → the body's
//                  published result cell, +d.name → result type name
//     +d.fragment-produced → produced record (+d.values)
//     +d.fragment-pure → purity record (+d.values, bool)
//     +d.fragment-closed → closed record (+d.values, bool)
//     +d.fragment-arity → arity record (+d.values, int64)
//     +d.fragment-param → parameter-type records in declaration order;
//                  each +d.name→name and +d.values→type name
//     +d.grab    → first parameter cell, +d.step chains declaration
//                  order; each parameter cell +d.name→name and
//                  +d.values→typeName cell (the executable signature)
//
//   Every field record is a cell linked along its own dimension: the
//   dimension says what the field is, and no key is read back. Records
//   are not on d.vars, which is the Vlog variable rank.
//
//   The descriptor apparatus is itself recipe-covered: literal members
//   twin head/descriptor/param/record cells and link tuples replay
//   their edges (head +d.entry included — the copy twins the entry and
//   keeps the source head's graph intact), so a reified head is a
//   runnable fragment, not a bare wrapper. Only head +d.name, +d.refs
//   and +d.recipe stay out — reify owns the copy's label and
//   regenerates both chains.
//
//   +d.refs records
//     +d.ref     → the marked source cell (a name-record's slot, ref cell
//                  or recipe member cell — never +d.values, which evicts
//                  links; a nameless operand slot has no record)
//     +d.name    → name cell — NAME-record (label/call/run/dim);
//                  every record is a NAME-record: a cell a recipe member
//                  or slot names is a reference cell, not an inventory entry
//     +d.grab    → role cell ("call" | "run") — name-records only
//
//   +d.recipe members (reference cells; a direction and a dim anchor
//   are numbers; +d.step chained)
//     literal member      int64 = source cell position (content copy)
//     link tuple          four members: from pos, dim anchor
//                         (+d.name→dim name, content Int64(DimRef)),
//                         dir (sign), to pos
//     ref-capture member  int64 = slot pos; +d.refFor→slot; +d.name→
//                         dim name on dim referents; +d.values→
//                         binding on cap$N capture slots
//
// `run` ABI (§6.2 + the sibling's runFragment): the Code value's
// referent is the *head*; the caller binds each argument by parameter
// name on the cursor's +d.vars rank (the VM's one vars channel — a
// pushed frame holds only the return op, and no graph op can reach a
// frame's +d.vars), then #CALLs the *entry op*. The callee's prologue
// resolves parameters by name off that same cursor rank — Bind's
// prepend/first-match shape, so innermost activation binds win and
// recursion is safe. Return lands on the Call's +d.spin target, where
// the callsite gates on the descriptor-published produced cell and
// copies the published result cell out. A kernel-side runFragment
// binds args the same way — prepended on the *cursor's* +d.vars,
// variable cells carrying the parameter name as content and +d.values
// the value — never on the frame, which Resolve does not walk.
// Parameter signature is descriptor data — never an argument channel.

// The fragment-table key for a surviving literal — loc + fragment
// ordinal, the same shape the checker builds.
[[nodiscard]] inline FragmentKey fragmentKeyOf(const Expr &literal) {
  return {literal.loc, literal.stamp ? literal.stamp->ordinal : std::nullopt};
}

// The head/callsite label for one literal: the code"#label …" text
// verbatim when declared, else the §6.7 `src:<module>:<line>:<col>`
// position key (`+o<ordinal>` appended for a nested literal — the
// fragment ordinal is the program-wide arm of the +o:c descent). The
// one string both the head's +d.name and the callsite name-records
// carry.
[[nodiscard]] inline std::string
fragmentLabelOf(const FragmentKey &key,
                const std::optional<std::string> &declared,
                const std::optional<std::string> &module) {
  if (declared && !declared->empty()) return *declared;
  std::string label = "src:" + (module ? *module : "") + ":" +
                      std::to_string(key.loc.line) + ":" +
                      std::to_string(key.loc.column);
  if (key.ordinal) label += "+o" + std::to_string(*key.ordinal);
  return label;
}

// Mint or reuse the fragment object for a surviving code"…" literal.
// Emits the body through compiler.compileFragmentBody, hangs head,
// descriptor, +d.refs inventory and +d.recipe template, memoizes on
// context.emitted, and refuses — as a Diagnostic — splice-only
// fragments, missing records, and missing checker info. `frameLocals`
// is the enclosing emitter's in-scope local-name→cell overlay: a
// cap$N whose captured name is a `let` local (a frame index, absent
// from context.bindings) resolves to the caller's local cell here,
// and an inner `let` shadows a decl-level `var` of the same name.
// `memberFields` is the enclosing member's owner-field set: a cap$N
// whose captured name is a skill/behavior `var` resolves
// owner-relative — the literal declares the trailing `$owner` Cell
// parameter of §5.8's member convention, and the field reads as a
// #FIND hop on the bound owner cell. `presetHead` is a head cell a
// caller minted before the body lowers (an agent `def`'s, which its
// callsites already bind); absent, the head is minted here.
[[nodiscard]] std::expected<FragmentObject, Diagnostic>
compileFragment(const Expr &literal, const FragmentContext &context,
                Compiler &compiler,
                const CompilerBindings *frameLocals       = nullptr,
                const OwnerFields *memberFields           = nullptr,
                std::optional<zigzag::CellRef> presetHead = std::nullopt);

// File the phase-3 apparatus dims the emission needs (idempotent —
// findOrMintDimension's find arm resolves a sibling-filed name).
[[nodiscard]] FragmentDims mintFragmentDims(zigzag::vortex::VortexCore &core);

// The program-image record §6.6's programRef bind record carries: a
// cell whose +d.image-floor record holds int64(imageFloor) and whose
// +d.image-ops record holds a +d.step-chained rank of reference cells
// naming the ops in mint order (the post-fold enumeration genesis'
// setOpcodeKind pass replays). Both fields are dimensions; the records
// carry no key text and are not on d.vars.
// Returns absent when nothing was emitted.
[[nodiscard]] std::optional<zigzag::CellRef>
finalizeProgramImage(const Compiler &compiler);

// The same record over any op list: @p ops named in order, @p floor the
// image's first dense cell. The registration of an instance image writes
// one over the image's own ops (module.hpp).
[[nodiscard]] zigzag::CellRef
writeProgramImage(zigzag::vortex::VortexCore &core,
                  std::span<const zigzag::CellRef> ops, std::size_t floor);

} // namespace xanadu::vagent

#endif // COMMON_XANADU_VAGENT_FRAGMENT_HPP
