# Vortex module system and public VM–frontend ABI

Version: **revision 11**, 2026-12-14. Revision 11 adds the extension design round
([`vortex-module-abi-extensions.md`](vortex-module-abi-extensions.md)) and updates §14, §15, and §17
to it; the text of revision 10, 2026-12-13, applying the owner's rulings of that date to revision 9,
is otherwise unchanged. Revision 1 is commit `18b601d9`; revisions 2 to 7 are the round revisions
that the critics reviewed; revisions 8 and 9 are the editor's revisions after round 7; revision 10
is the editor's revision after the owner's rulings, and revision 11 adds the extension designs; the
critics have reviewed neither. The critiques and the editor's dispositions are in
[`projects/vortex-module-abi-review/`](projects/vortex-module-abi-review/) (`r1-disposition.md` to
`r7-disposition.md`, and `r8-final-pass.md`). The conditional VQL scalar extraction (inline
templates, `VqlAdd`, `VqlCompare`) moved to
[`vortex-vql-scalar-extraction.md`](vortex-vql-scalar-extraction.md) in revision 8. This document
keeps its decision record and the hooks it reserves (§12, §17).

Status: implemented, apart from the conditional and deferred cards. OAF-1 to OAF-12 and OAF-14 to
OAF-17 landed, and OAF-10 closed the workstream with the conformance matrix of §16.4. OAF-29
(PR-24), OAF-30, OAF-34 (PR-25), OAF-35 (PR-26), OAF-19 (`ext.inline-templates`), OAF-37
(`ext.targets`), OAF-36 (`ext.capabilities`), and step 1 of OAF-25 (`ext.tail-call`, PR-27) landed
after it. OAF-12b and OAF-18 are conditional and not funded (U-Q1); OAF-13, OAF-20 to OAF-22,
OAF-24, OAF-26 to OAF-28, and OAF-31 to OAF-33 are deferred cards, each scheduled on its own (§15).
OAF-19, OAF-23, OAF-25, and the new OAF-34 to OAF-40 are the extension cards: designed on
2026-12-14; the owner approved PR-25 to PR-30 the same day, OAF-34, OAF-35, OAF-19, OAF-37, OAF-36,
and step 1 of OAF-25 have landed, and the others are not yet implemented; PR-31 and PR-32 (OAF-40,
OAF-39) are pending (§14, §17). The text below is the design as approved, corrected where the code
differs; each card's "landed" subsection records the corrections. Every change to an existing file
is listed in the [Proposal Register](#14-proposal-register) and needed owner approval. Register
entries are numbered `PR-1` and up. The tree already uses `P16` for VAgent's end-of-turn checkpoint
ceremony (`V/mesh_actor.hpp:260-273`, `X/vagent/p16.hpp`), so this register is `PR-n` and the
document never writes a bare `P<k>` for a register entry.

Evidence: the `vql-completion` worktree at the revision date. Every claim about existing code
carries a `file:line` citation checked against that tree; line numbers drift, so re-check before
implementing. Paths are abbreviated `X/` for `apps/common/xanadu/`, `V/` for `X/vortex/`, `Z/` for
`X/zigzag/`, and `U/` for `apps/common/ui/`. This document depends on no untracked file. Where it
relies on an owner ruling, it restates the ruling.

A search of `design/` finds no equivalent module/ABI proposal. The only related file,
`design/vagent-module-checking-plan.md`, is a plan for VAgent's source-level import catalog and
template checking. It is an input to this design, not a competing VM module ABI.

## 1. Decisions in one page

1. **A module is the unit of code identity, dependency, loading, and lifetime.** A symbol is a named
   export of a module. A query, agent image, array expression, predicate package, or procedure is a
   frontend payload over one module mechanism, not a different kind of module.
1. **VM/core owns mechanism; frontends own language policy.** Core owns manifests, identity,
   resolution, lifecycle, handles, values, activation, ownership, budgets, faults, relocation, and
   atomic generation publication. A frontend owns syntax, types, purity, import-name precedence,
   clause order, generator semantics, array view semantics, laziness, and state migration.
1. **Cells are authoritative.** `home +d.stdlib`, `module +d.symbols`, and `symbol +d.values` stay
   the store geometry. The first-match/duplicate-append behavior does not. One canonical descriptor
   in `V/` drives host, store, and mesh loading, and every record is a cell arrangement that obeys
   the two-degree rule (no two cells link to one target along one dimension and direction, §6.3). A
   closed enumeration is a per-record scalar cell, never a shared cell. A module package is a
   `.xuzzpkg` container whose store members hold the cells; its signed manifest holds an index that
   the loader checks against them and never trusts in place of them (§6.8).
1. **Content identity, not spelling.** A `ModuleId` is a SHA-256 commitment to the canonical
   manifest and the code closure, stored as lowercase hex text. The closure is a declared-root,
   bounded walk (§6.4). Paths, versions, filesystem locations, and store editions are labels, not
   identity. Dependencies resolve to exact `ModuleId`s before publication.
1. **The public ABI is a C++23 source ABI with opaque generational handles.** It is not a stable C
   binary ABI. Frontends compile against `V/module_abi.hpp`; callers never dereference a handle, a
   `CellRef`, or a VM pointer. A module lives in one context's arena over one base (§7.2).
1. **Absence is a value, references are references, scalars are exact.** `Absent`, `false`, zero,
   empty text, and an empty stream are different. A reference to a cell that is gone reads as
   `Absent`. A cell never travels as an Int64. The ABI `Value` is a projection of the existing
   `CellValue` (`V/vortex_core.hpp:56`), not a fourth value model.
1. **Reuse the existing accounting.** Budgets are the arena's work fuel, the VM's cycle count, and
   the arena's cell and scratch limits, and the frame limits, with root defaults in
   `system://settings`. Actor admission stays `ActorGrant`. Typed failures extend `FaultKind`. No
   parallel ledger, grant model, or fault enum is added (§7.7, §7.8).
1. **Activations bind immutable module generations.** A generation is published by one link on the
   `d.stdlib` rank after its cells are built and validated, and that link is the last write in every
   regime. Published code is never written: a call writes activation cells and the cells of an
   instance image, and the arena's write scan finds any other write where the call's outcome is
   produced, before the host sees it (§6.4, PR-22; installer modules are outside the guarantee).
   Retirement is one plain unlink and is refused while a live published generation depends on the
   module. `ModuleSet` and path indexes are derived caches (§6.7).
1. **Scopes and streams are strictly LIFO, with one owner each.** The arena's mark stack, the VM's
   single choice stack, and its single-owner cursors force nesting. A `CallScope` owns one LIFO
   entry and a stream is its own entry above it. Ending a scope closes every entry above it, so an
   early return never poisons the context, and a scope above an open stream can only roll back. An
   out-of-order `pull`, `close`, or call returns `NotInnermost` before touching the VM (§7.5).
   Independent streams need independent contexts. One retention subsystem keeps a long-lived
   context's arena bounded, says what it cannot collect, and reports when its bound fails (§7.14).
1. **One callable model.** Graph routines, VQL frames and closures, VAgent fragments, Vicon
   generators, logic predicates, and in-tree native stdlib routines are distinct symbol kinds over
   one descriptor. Descriptors derive from the existing frame and closure cells, which stay the
   executable truth (§9). The host can call frame, fragment, and generator callees, including
   `Stream` ports (§7.6).
1. **Two tiers.** The REQUIRED CORE tier is what current frontends need now. The RESERVED EXTENSION
   tier (sandbox, replay trace, debug sink, effect staging, native plugins, quotas beyond existing
   counters, subscriptions, borrow and move capture) is named, refused by name when absent, and not
   funded. It is a conformance constraint on the core, not machinery on the core's critical path
   (§17). The design round of 2026-12-14 for seven of the reserved extensions is in
   `vortex-module-abi-extensions.md` (§17).
1. **`VqlAdd` extraction is measured, fails its gate, and is its own document.** The default outcome
   is that opcodes 58 and 65 stay VQL-owned until a cheaper design exists. The core carries no
   inline-template machinery. Inline templates are their own card (OAF-19, unfunded as to timing),
   and the conditional extraction card and its evidence are in `vortex-vql-scalar-extraction.md`
   (§12, U-Q1).

## 2. Problem and current state

### 2.1 The common mechanism is too shallow for its clients

- `VortexCore::findModule` scans `home +d.stdlib` for text and returns the first match
  (`V/vortex_core.cpp:198-203`). `getOrCreateModule` appends a module cell (`:205-214`).
  `exportSymbol` unconditionally makes a symbol cell and appends it, linking `symbol +d.values` to
  the entry op (`:216-224`). `VortexStdLib::resolve` splits at the first `/` and takes the first
  module and the first symbol of that name (`V/vortex_stdlib.cpp:565-582`).
- Duplicates are real today. `VortexStdLib`'s constructor calls `bootstrap()`
  (`V/vortex_stdlib.cpp:46-50`) and `VortexHost` calls it again for the primary context and for
  every extra worker context (`U/vortex_host.cpp:151,156`). Each `exportSymbol` appends, so the
  second call duplicates every standard symbol, and first-match resolution hides it. A duplicate
  refusal would fail the host's first start. Making `bootstrap` idempotent is PR-11.
- `VortexStdLib::call` is a host spawn-and-run helper. It throws while guards or activation frames
  are active (`V/vortex_stdlib.cpp:610-616`), writes arguments into compiler-internal operand slots
  or an unbound entry's input wings (`:822-850`), runs at a hard-coded 100 cycles (`:829,847`), and
  returns `{}` for an unresolved path, a failed run, and a spent budget alike (`:601-608,830-833`).
- Native stdlib routines are not graphs. `RoutineKind` has 21 table rows
  (`V/vortex_stdlib.hpp:91-130`) that `call` runs in a C++ switch, and `routineBindings_` maps 88
  further graph routines to input and output parameter cells (`V/vortex_stdlib.hpp:655-660`). A
  module system that only describes graph entries cannot describe the standard library.
- Persistence has three roads with three relocation rules: VQL/VPL `exportProgram`, stdlib module
  export and import (`V/vortex_stdlib.cpp:3553-3791`), and VAgent lineage seeding
  (`X/vagent/lineage.cpp:123,236`). Each vouches for reference cells in
  `PromotionBudget::relocatedHandles` (`Z/arena_manifold.hpp:397-402`) by its own rule (§6.9).

The frontends grew private mechanisms: VQL session definitions and frame/closure descriptors, VPL
view provenance and `targetLibrary`, VAgent fragments and lineage shapes, Vicon procedure tables,
Vprolog's functor-only predicate map, and VLACE's parsed-but-ignored imports.

`targetLibrary` is the sharpest example. VQL and VPL each export one whole compiled program under
one configured name (`X/vql/compiler.hpp:156`, `X/vpl/compiler.hpp:32`, `X/vql/compiler.cpp:1452`,
`X/vpl/compiler.cpp:1004`), with no parameter names, kinds, presence protocol, captures, or result
contract, and `VortexStdLib::call` writes host arguments into compiler-internal operand slots. It is
a whole-program packaging switch, not a function library.

### 2.2 The real callable mechanisms are worth preserving

- VQL frame descriptors distinguish `Cell`, `Stream`, and private `Groups` ports, hidden capture
  streams, presence bits, rest parameters, named formals, defaults, and result ports
  (`V/vortex_vm.hpp:110-122,149-186`). Since ops format 8 they are cells on `d.vortex.frame`
  (`X/segmented_ops_spool.hpp:85-97`).
- VQL closure values carry capture streams; VQL and VLACE use `CreateClosure`, `ApplyClosure`,
  `InvokeFrame`, and `ReturnFrame`. A held closure is a cell tree plus an epoch box
  (`V/held_closure.hpp`).
- VAgent fragment descriptors carry entry, ordered parameter metadata, result records, purity, and a
  replay recipe. Until OAF-5, `RunCall` followed a member symbol's `+d.values` head and skipped the
  `$owner` parameter by name; OAF-5 moved that policy to VAgent, and the VM now takes a direct head
  and binds its whole caller-bindable chain.
- VPL views carry axes, reversal, bounds, enclosure, and dependency cells.
- Vicon procedures produce zero or more results and use VM-owned resume tokens
  (`V/vortex_vm.hpp:946-955`). Vprolog predicates need `(functor, arity)` identity; its compiler
  ignores the arity argument and keys a map by name text (`X/vprolog/compiler.cpp:20-31`).
- `InvokeFrame` isolates recursive VM activations. `VortexStdLib::call` does not.
- A `WorkerContext` owns a share-nothing arena/core/VM/stdlib bundle over a shared base
  (`V/worker_context.hpp:51-77`). Its stdlib constructor runs `bootstrap()`, so a context pays for
  the whole standard library (§7.10).

### 2.3 Portability and identity limits are semantic, not incidental

R8 (`design/store-slice-convergence.md`) separates arena cells from store cells: ephemeral
`CellRef`s, dense indices, scratch addresses, live cursor maps, and live choice/mark stacks are not
portable. Export refuses base-backed graphs without bindings, unbound foreign proxies, live frames,
guards, choices, and return frames. Sealed mesh artifacts refuse frame and closure opcodes
(`V/opcode_table.hpp:362-365`; `V/mesh_evaluator.cpp:119-121,156-157`). A module import must not
launder those refusals into apparent portability.

The ABI therefore distinguishes an arena-local `CellHandle` (valid in one context while its epoch
witness holds), a promoted value (valid after explicit promotion, §6.9), a `ModuleId` (valid across
stores when the bytes match), and a `SymbolRef` (a `ModuleId` plus an export key, never a cell
number).

### 2.4 The owner's correctness ruling applies

The project is not in production, so compatibility is not a reason to keep an incorrect form (owner
ruling, 2026-12-11). Where both sides can be made correct, make them correct. This design adds no
legacy aliases, accepted-old-shape tables, forwarding headers, translation shims, or second
resolution paths. A format that changes gets a new version, and the old reader is deleted. Old
malformed forms are refused by name. The same rule covers `targetLibrary`, duplicate symbols,
raw-integer cell references, functor-only predicate identity, and VQL policy hidden in a generic
opcode name. No migration row below describes a reader for an old form; each row describes the
deletion of the old behavior and the refusal that replaces it.

## 3. Goals and non-goals

### 3.1 Goals

- One module model and one public VM–frontend ABI for VQL, VPL, VAgent, Vicon, Vprolog, VLACE, Vlog
  packages, and host-provided packages.
- Deterministic symbol resolution and module identity independent of local cell numbers,
  home/dimension ordinals, filesystem location, and worker count.
- Safe ownership across calls, streams, closures, stores, workers, and mesh artifacts, under the
  VM's real LIFO mark stack and single-owner cursor rules.
- Typed failures and cancellation that need no message parsing, built on `FaultKind`.
- Resource accounting that reuses the arena fuel, VM cycles, cell limits, and `ActorGrant`.
- A conformance suite that distinguishes correct implementations from VQL-only or VAgent-only
  lookalikes.
- Reserved extension points for the wildcard scenarios (§11.8), each with a named refusal, none on
  the critical path of the core cards.

### 3.2 Non-goals

- A source syntax shared by all frontends, a universal type theory, an effect-row language, a proof
  format, a purity checker, or a state-migration algorithm.
- A stable binary ABI for in-process native plugins. Native code is not a safe sandbox.
- Transparent distributed spawn, state migration, exactly-once RPC, portable continuations,
  whole-mesh deterministic replay, or cross-language macros.
- Preserving old incorrect forms (§2.4).
- Moving VQL's `TypeExpr`, VAgent's `$owner`, VPL's view semantics, VLACE's HM schemes, or Vicon's
  resume tokens into the VM as fake generic features.
- A second opcode table, module registry, value model, budget ledger, grant model, or package
  resolver in a frontend.

## 4. Principles and invariants

The following are normative. A later section may refine them but may not weaken them.

1. **One canonical table at the lowest shared layer.** `V/opcode_table.hpp` stays the sole opcode
   fact table. The new module descriptor and identity implementation in `V/` is the sole module fact
   and serialization table. Frontends supply payloads and policies; they do not copy opcode
   acceptance, module layout, or resolution logic.
1. **Mechanism below, policy above.** A core entry point never says "VQL pure means read-only",
   "skip `$owner`", "flatten axes", or "this Prolog predicate wins".
1. **No raw identity at a boundary.** An Int64 is not a cell reference. A `CellRef` is not a
   portable identity. A module path is not a code hash. A pointer is not a capability.
1. **Absence is explicit.** No `noCell`, empty-string, zero, false, or sentinel handle stands for
   "missing". Public APIs use `std::optional`, `std::expected`, `Absent`, or empty streams as their
   contracts require. Existing on-disk encodings keep their explicit forms.
1. **No ambient VM.** Running code reaches the host only through a bound service table. There is no
   global "current VM" and no safe re-entry into a VM that is mutating an arena (§7.9).
1. **Validation precedes visibility.** A module's descriptors, references, control targets,
   dependencies, and initializers are validated before any symbol becomes resolvable.
1. **Atomicity.** Publication is one structure operation that makes a fully built generation
   reachable. A failed build leaves unreachable cells and no visible change.
1. **Generations and epochs.** Published code is never written (with PR-22): execution writes
   activation cells and instance cells only (§6.4). An arena-local handle records the cell's epoch
   witness and a use after the witness fails is a typed fault.
1. **Budgets compose.** A child call gets at most the caller's remaining budget. Spent work is not
   refunded. Cancellation does not forge a successful result.
1. **No silent fallback.** A missing service, executor, validator, dependency, or target feature
   refuses by name. It never means "accept", "empty", or "run without the check".
1. **Generated and handwritten artifacts obey the same ABI.**
1. **Every limit is a setting.** A limit has a default, a unit, a stated price, and a
   `system://settings` key (§7.8). Where an existing hard-coded cap is kept, this document says why.
1. **Frontend metadata is cells.** A frontend payload is a cell graph with typed reference cells,
   plus an optional scalar-only opaque part (§6.2). Structure is never serialized into cell text.

## 5. The dividing line

| Concern         | VM/core owns                                                          | Frontend owns                                             |
| --------------- | --------------------------------------------------------------------- | --------------------------------------------------------- |
| Module identity | Canonical manifest, closure digest, `ModuleId`, dependency pins       | Source-level name/version and package grouping            |
| Import binding  | Exact symbol resolution, collision refusal                            | Alias/selective/precedence rules and diagnostics          |
| Symbols         | Kinds, descriptors, entry/signature/capture/result references         | Which declarations become exports; signature lowering     |
| Values          | Handles, scalars, absence, streams, ownership, epochs, relocation     | Type/coercion/view/thunk/generator semantics              |
| Calls           | Activation, frames, fragments, presence/arity checks, budgets, faults | Named-argument policy, default meaning, purity, recursion |
| Persistence     | One relocation/package primitive, home mapping, closure validation    | Which roots are exported and payload content              |
| Mesh            | Artifact validation, admission mapping onto `ActorGrant`              | Source runner selection and materialization policy        |
| Lifecycle       | Validation, init ordering, generation publication, drain/unload       | State schema and migration                                |

`VortexHost` is an application composition root. It may install modules; it does not define module
semantics. Mesh is a transport and execution target, not a second loader. The host's location is
discussed in §13.4.

**Why the module runtime is C++ and not Vortex.** The handle table, SHA-256 and canonical encoding,
the LIFO context (marks, choice stack, cursor pool), and the arming of arena limits are drivers and
allocators for the VM, and they run while no VM code is executing (§7.9). The verifier and the
closure walk are rank walks that `std:*` routines could express, but they must run before a module's
code is trusted, so they cannot be written in the module's own language. A Vortex implementation of
the walk is a later option, not part of this design.

## 6. Module model

### 6.1 Identity, names, and origin

A module has these names:

| Name          | Meaning                                                         | Used for                                                  |
| ------------- | --------------------------------------------------------------- | --------------------------------------------------------- |
| `ModuleId`    | SHA-256 over the canonical manifest and code closure (§6.4)     | Dependency pins, resolution, mesh `programRef`, cache key |
| `ModulePath`  | Logical label such as `std:vql` or `vagent:orders`              | Catalog organization and source import lookup             |
| version label | Text chosen by the frontend                                     | Presentation; never identity                              |
| module origin | The `GlobalOpRef` of the `MakeCell` op that first minted the id | Attribution and transcopyright                            |

A `ModuleId` is held in C++ as 32 bytes and stored in cells as 64 lowercase hex characters. There is
no bytes value kind (`X/ops.hpp:154-163`), and the mesh already spells digests as hex text
(`xanadu::sha256Hex`, `X/provenance.hpp:119`; `V/mesh_evaluator.cpp:309`).

A symbol is named by `SymbolRef { ModuleId module; ExportKey key; }`. An `ExportKey` is a name, or
the existing predicate key for a logic predicate. These three types are defined here once; §7 cites
them.

```cpp
struct ModuleId { std::array<std::byte, 32> sha256; /* operator<=>, std::hash */ };
// zigzag::vortex::PredicateKey { std::string name; std::size_t arity; } already exists with
// operator<=>, a hash, and display() (V/logic_compile.hpp:65-76). PR-18 moves that declaration
// to V/predicate_key.hpp so module_abi.hpp can include it without the engine headers.
using ExportKey = std::variant<std::string, PredicateKey>;
struct SymbolRef { ModuleId module; ExportKey key; };
```

Names are opaque non-empty UTF-8. Module and symbol names are two separate fields everywhere, never
one joined string, so a name holding `/` or `,` is an ordinary name. That is what the relations in
`V/logic_relations.cpp:53-87` and `tests/xuzz/logic_relations_errors_test.cpp:263-296` already
require (a module `a/b` and a symbol `b/c` are distinct from module `a` and symbol `b/c`). VAgent's
module without a `module` declaration has the empty path today (`X/vagent/decls.cpp:2014`); under
this design its path is the generated label `vagent:<first 16 hex of ModuleId>` assigned at
publication. A joined `module/symbol` string is a display spelling only; the display join escapes
`/` as `\/` and `\` as `\\`, and no new code splits it. A predicate's key equality is functor text
equality plus the arity scalar's bits; no code parses `name/arity`. Today `VortexStdLib::resolve`
splits at the first `/` (`V/vortex_stdlib.cpp:566-570`); §13.1 deletes that overload.

**What the digest commits to.** The `ModuleId` covers two parts. The manifest part is read straight
from the manifest cells in canonical order: the manifest format, the ABI range, required extension
ids, exact dependency `ModuleId`s with their import bindings, and required services. The closure
part (§6.4) covers the export table with kinds and descriptors, the definitions, the ops, and the
payloads. The **module header** is in neither: it is the module cell's own text (`ModulePath`) and
its `+d.module.id`, `+d.module.version`, and `+d.module.origin` rows. The digest also excludes
signatures, timestamps, local `CellRef`s, home ordinals, filesystem paths, and worker count. Equal
bytes under different paths therefore have one `ModuleId`; the path is a label bound at publication
(§6.7), and the id row is written after the digest, so nothing is circular.

**A `ModuleId` is an equivalence class, not an origin.** Two authors who write the same code get the
same `ModuleId` and have not quoted each other (the convergence design rejects the same move for
scalar values: `design/store-slice-convergence.md:234-290`, R6). A cell's `CellRef` is its
`MakeCell` op index (R7, `:291`), and `xanadu::opRefOf` yields the `GlobalOpRef` (R4, `:182`;
`X/publication.hpp:525`, `X/extern_ref.hpp:63`). Dependency pins use the `ModuleId`; attribution,
signatures, and locators use the origin.

**The origin survives import.** Promotion mints a fresh `MakeCell` for every ephemeral cell it
writes (`Z/arena_manifold.cpp:3515-3561`), so an imported copy's own op belongs to the importer. The
packager therefore records the author's origin in the module: `M +d.module.origin` is a
`ForeignOpHandle` cell naming the `GlobalOpRef` of the author's `MakeCell` op, which the promote
walk already carries (`Z/arena_manifold.cpp:3551-3553`). A module minted locally and never imported
has no origin row; in an arena it has no origin yet. Origin is attribution and plays no part in
identity, and a context holds at most one cell per `ModuleId` (§6.7), so no ABI call names it.
`inspect` reports it as `std::optional<ModuleOrigin>`, the `GlobalOpRef`'s scroll key and
microversion as text, because the consumer header names no xanadu type (OAF-14). A verifier checks
only that the row parses (`readForeignOpHandle`, `X/foreign_op_handle.hpp:33-35`); whether the
author's op really minted the module cannot be checked without the author's history, so the row is
an unverified assertion until U-Q12's trust root exists.

Source manifests may hold version ranges. The compiler or lock layer resolves them and writes an
installed manifest of exact `ModuleId`s with no range field, and the runtime never chooses "latest".
A locator whose bytes hash to a different `ModuleId` is `FaultKind::IdentityMismatch`. So is a
generation whose id, recomputed from its cells where §6.9 says the walk runs (at export, and at
`instantiate` in the cases listed there), differs from its own `+d.module.id` row: the cells were
written after the id was computed.

### 6.2 Cell projection

The module is cells. Every record below is a cell or a short chain of cells, and each field is a
dimension or a typed scalar cell, never a text key parsed back out. A scalar field is an R6 scalar
cell (typed bits plus shortest-round-trip text, `X/scalar.hpp:1-40`), one cell per field per record,
never shared. A closed enumeration field (symbol kind, call convention, presence, parameter class,
result arity, named-actuals rule) is an Int64 scalar cell on the owning record holding the
enumerator's ordinal. Ordinals are the zero-based declaration order of the ABI enums and are
append-only per ABI major. A reader range-checks the ordinal against the enumerator table and
refuses an out-of-range value with `FaultKind::Malformed` and `RefusalReason::MalformedDescriptor`.

| Record            | Reached by                                                       | Content and fields                                                                                                                                                                             |
| ----------------- | ---------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Module cell `M`   | `home +d.stdlib` rank                                            | Text: `ModulePath`. `M` is the anchor of the walk of §6.4: its text, id, version, and origin rows are the module header, in the copy set and out of the digest.                                |
| id                | `M +d.module.id`                                                 | Text: 64 hex of `ModuleId`.                                                                                                                                                                    |
| scalar fields     | `M +d.module.format`, `+d.module.abi-min`, `+d.module.abi-major` | One Int64 scalar cell each. `+d.module.version`: text label.                                                                                                                                   |
| origin            | `M +d.module.origin`                                             | Optional `ForeignOpHandle` cell naming the author's `MakeCell` `GlobalOpRef` (§6.1).                                                                                                           |
| dependency record | `M +d.module.dependency`, then `+d.step`                         | Text: hex `ModuleId` of the dependency. `+d.module.binding` chain of binding records.                                                                                                          |
| binding record    | `dependency +d.module.binding`, `+d.step`                        | Text: remote export name. `+d.module.arity` Int64 for a predicate. `+d.module.alias` optional text cell.                                                                                       |
| service record    | `M +d.module.service`, then `+d.step`                            | Text: service id. `+d.module.min-version` Int64. `+d.module.required` Bool.                                                                                                                    |
| extension record  | `M +d.module.extension`, then `+d.step`                          | Text: extension id. `+d.module.required` Bool. A required id a runtime lacks refuses as `FaultKind::Unsupported` with `ExtensionDetail`.                                                       |
| definition table  | `M +d.module.definition`, then `+d.step`                         | One reference cell per definition; `DefinitionRef` is its zero-based rank position. A definition is any cell the module's exports, yield points, and defaults name by position.                |
| op enumeration    | `M +d.module.ops`; record `+d.values` head; `+d.step`            | One reference cell per instruction cell, mirroring `d.image-ops` (VAgent's `registerProgramImage`, `X/vagent/genesis.cpp`). Built lazily for an installer-owned module (§7.10).                |
| symbol `S`        | `M +d.symbols` rank (existing)                                   | Text: export name (functor for a predicate).                                                                                                                                                   |
| entry             | `S +d.values`                                                    | The definition's entry cell, or a per-export reference cell when the definition has several exports.                                                                                           |
| arity             | `S +d.module.arity`                                              | Int64 scalar, predicates only.                                                                                                                                                                 |
| kind              | `S +d.module.kind`                                               | Int64 scalar: the `SymbolKind` ordinal, on the symbol's own record.                                                                                                                            |
| signature         | `S +d.module.signature`                                          | A signature record (§9.1), or a reference cell naming an existing frame, closure, or fragment descriptor.                                                                                      |
| outputs           | `S +d.module.output`, then `+d.step`                             | `GraphEntry` only: one reference cell per output slot, in program order, as the artifact's `outputs` (`V/mesh_evaluator.cpp:90-93`). A VQL entry's slots are stream slots (§7.6).              |
| yield             | `S +d.module.yield`                                              | A `Generator` over a wing-bound graph only: a reference cell naming the `Halt` it stops on, then on `+d.step` an optional one naming the item cell (§9.1).                                     |
| payload block     | `S +d.module.payload` (or `M`), then `+d.step`                   | Text: namespace id. `+d.module.payload-version` Int64. `+d.module.required` Bool. `+d.module.payload-root` reference cell naming a record subtree. `+d.module.opaque` an optional scalar cell. |

Thirty-three `d.module.*` dimension names exist: the 24 in the table and the signature record (`id`,
`format`, `abi-min`, `abi-major`, `version`, `origin`, `dependency`, `binding`, `arity`, `alias`,
`service`, `min-version`, `required`, `extension`, `definition`, `ops`, `kind`, `signature`,
`output`, `payload`, `payload-version`, `payload-root`, `opaque`, `yield`) and the nine of §9.1
(`convention`, `named-actuals`, `param`, `result`, `capture`, `class`, `presence`, `default`,
`result-arity`). PR-12 files exactly these.

The module dimensions are minted by `ensureModuleDimensions(core)` when a context's module runtime
is created, with no mark outstanding, the way `ensureFrameDimensions` mints the frame dimensions
(`V/vortex_vm.hpp:124`, `V/vortex_frames.cpp:194-198`). A dimension minted under a live mark is
un-named by `release()`, and VAgent genesis refuses to mint an unfiled dimension under marks
(`X/vagent/genesis.cpp:41-58`). Publication returns `FaultKind::OpenScope` while a mark is
outstanding in the context that builds the cells, because `release()` truncates cells minted under a
mark (`Z/arena_manifold.hpp:1033-1040`). The `d.module.*` names join the lineage filing vocabulary
(`X/vagent/lineage.hpp:45-58`, `X/vagent/lineage.cpp:135`) so a resumed lineage fork does not mint
arena-side twins. This is PR-12. The prefix is `d.module.*` for the module subsystem; the frame
subsystem's `d.vortex.*` prefix is unchanged. `+d.module.version` is only the text label on `M`; a
payload block's own version is `+d.module.payload-version`, so no dimension holds two value types.

**Payloads are cell graphs.** A frontend payload block has two parts. The graph part is a subtree of
record cells under `+d.module.payload-root`; its references are reference cells and its scalars are
R6 scalar cells, so relocation, the closure digest, and mesh see them. The opaque part is an
optional single scalar cell (text or number, no references) for a version-tagged string; a reference
inside it is `FaultKind::Malformed` with `RefusalReason::MalformedDescriptor`. A frontend registers
the reference roles of its record kinds so the walk can follow them; a required block with no
registered schema refuses, an optional one is dropped. The serializer and the closure walk (§6.4)
both read that table, and no frontend copies it. One function writes the module section of a package
manifest from the cells (§6.8): the cells are the authority, and the section is an index that the
loader checks against them.

### 6.3 Topology rules (the two-degree invariant)

`ArenaManifold::link(from, dim, dir, to)` "evicts whatever either end held"
(`Z/arena_manifold.hpp:977-980`): a cell has one neighbor per dimension and direction, so two cells
cannot both link `+d` to one target. Every many-to-one relationship in this design therefore takes
one of three forms, and a builder that asks for any other refuses.

1. **A rank.** Plural records are a chain on `+d.step` (or the existing `+d.symbols` for symbols),
   entered by one dimension from the owner. Each record is a distinct cell. This is how
   dependencies, bindings, services, extensions, definitions, outputs, parameters, and payload
   blocks are stored.
1. **A per-record scalar.** A closed enumeration value is an Int64 ordinal scalar on the record that
   owns the field (§6.2). Nothing is shared between records, so there is no install-order
   dependence, no mapping to rewrite when a module is promoted, and nothing to reap when a module is
   retired. Price: one cell and one link per enumeration field.
1. **A per-referrer reference cell.** A cell that must name another (a shared definition, a payload
   root, a recorded operand) is a reference cell (value kind `OpHandle`) owned by one referrer, the
   pattern `V/vortex_frames.cpp:128-141` uses. Promotion relocates it when the caller vouches for it
   in `PromotionBudget::relocatedHandles` (`Z/arena_manifold.hpp:397-402`) or it carries the
   `d.mesh.relocation` marker (`X/foreign_op_handle.hpp:24-25`). Module relocation vouches exactly
   the reference cells its closure walk visits (§6.9), never every handle in the arena.

Consequences stated once. Two exports of one definition (the six `std:vql` comparison symbols;
`append/2` and `append/3` over one template) get one reference cell each; their `+d.values` edges do
not meet. A symbol kind is never a link to a shared cell. A dependency record carries the
dependency's hex `ModuleId` and no pointer to its module cell, so many dependents of one leaf module
do not fan in; the runtime resolves the id through a derived index (§6.7).

**Why not shared role-cell clone views.** Revision 2 stored each enumeration as a view cell posward
of one canonical role cell per context. Every publication writes the master's `+d.clone` chain, so a
failed build leaves a reachable view; `cloneMaster` is `rankEnd(..., NEG)`, so a read is linear in
the exports (`Z/arena_manifold.cpp:1803-1806`); and promotion maps no per-context role cell
(`standsForSourceHome`, `:3228-3230`; `refiled`, `:3351-3380`), so a promoted view would drag in a
second role cell that compares unequal. A scalar has none of the three problems.

### 6.4 The code-closure digest

The digest must give the same bytes on two machines whose home, dimension, and cell numbers differ.

**What the module cell is.** The module cell `M` is the anchor of the walk: the cell on the
`d.stdlib` rank whose text is the `ModulePath`, owning every record chain of §6.2. Each chain's head
links back to `M` along that chain's dimension, and the first symbol links back to `M` along
`d.symbols` (a `NEG` edge). Any walk of the records reaches `M`, so the rules below make that edge a
named boundary and not content.

**Two sets from one walk.** The **digest set** `S` is the cells the walk numbers, and the `ModuleId`
hashes it with the manifest part (§6.1). The **copy set** `S_copy` is what promotion writes (§6.9):
`S`, plus `M`, the module header (id, version, and origin cells), the manifest scalar rows
(`+d.module.format`, `+d.module.abi-min`, `+d.module.abi-major`), and the manifest record chains
with every field of their records, which the digest reads straight from their cells without
numbering them. The header is copied and never hashed, so no row is both an input to the digest and
its result.

**The walk.** The roots, in order, are the export symbols (the `+d.symbols` rank, which `verify`
requires in canonical order: bytewise by name, then by arity), then the first cell of
`+d.module.definition`, of `+d.module.ops`, and of each module-level `+d.module.payload` chain.
Visit depth-first, with an explicit stack and no recursion, because a `+d.step` chain can hold as
many cells as `vortex.module.max_closure_cells`. Number each cell on its first visit. At a numbered
cell take its edges in this order: every link edge, by ascending bytewise order of the dimension
cell's text and, within a dimension, `POS` before `NEG`; then, for a reference cell, one pseudo-edge
`ref` to the cell it names. Every dimension is a content edge except `d.stdlib`, `d.dims`, and
`d.vars`, so no list of followed dimensions has to be kept in step with the role table of §6.2. An
opcode's operand wing is a slot chain on `+d.grab` and `+d.step` (`V/vortex_core.cpp:562-575`) and
each slot is a reference cell, so links reach the slots and `ref` reaches the operands; frame,
closure, and view descriptor records, `RunCall`'s callee, payload roots, and defaults are cells of
the same shape. A cell first reached by `ref` is numbered there. The two-degree rule gives every
cell at most one neighbor per dimension and direction, so the order is total, and `d.stdlib` is
never followed, so it does not depend on what else the context installed.

*Variables (OAF-16).* Vlog makes a cell a variable by putting it on the arena's one `d.vars` rank
(`Z/vlog.cpp:27-35`), so a module's variables are chained to every other variable the arena holds,
and a walk along that rank reached `std:logic`'s code from any VAgent pattern. The rank is therefore
not followed: a variable's record carries a `var` mark in place of its rank edges, `importCells`
appends each imported variable to the destination's rank in import order, and `exportModule` chains
the promoted variables at the end of the store's rank, which is all `Vlog::isUnbound` asks of a
variable. The change moved one installer id, `std:logic`'s, which `ModuleInstallerTest` recomputes.

*Closure freshness witnesses (amended 2026-12-24, owner's choice).* A closure value's root links
`+d.vortex.epoch` to an Int64 box of the epoch of the arena that made it, which `ApplyClosure`
checks so a closure from a released arena is refused (`V/closure_witness.hpp`). The epoch says when
a cell was made, not what the code is, so the digest spells such a box as the leaf `["witness"]` in
place of its value, and `importCells` refreshes every copied witness to the destination's epoch. Two
builds of one source therefore get one `ModuleId` across arenas, and a module imported into another
arena runs its closures there. No installer id moved, since no installer module holds a closure; a
VLACE module that exports a function did change id.

**Where the walk stops.** Each case is decided from the reached cell alone:

- `M`: the edge is emitted as `(dimension text, ±1, anchor)`. `M`'s own edges are not followed, so
  the header rows are neither numbered nor hashed.
- `home`: only a reference cell may name it, and it is emitted as `(role, home)` with no number.
  Promotion maps it to the destination's own `home` (§6.9). A link edge to `home` is `Unresolved`:
  the copy predicate would not write it. VAgent's lowering linked its agent directory to `home` and
  every symbol reaches the agent through `+d.holder`, so OAF-16 moved that registration out of
  lowering and into the runner (§11.3). A module that names `home` cannot be exported from a
  base-less arena, where `home` is ephemeral.
- A cell with a `+d.module.id` edge other than `M`'s, which every record head of a module reaches
  through its back-edge, is another module's cell: `FaultKind::Unresolved` naming it. A non-exported
  instruction chain and a frame descriptor have no back-edge, so the op enumeration decides
  ownership: a reached instruction that this module's op enumeration does not name is `Unresolved`,
  and a foreign leaf constant is copied. A walk over a store has no VM opcode map, so an instruction
  is told from a data constant by its chain (OAF-11b): an Int64 cell whose value decodes as an
  opcode and that has a `d.spin` edge or a `+d.grab` edge. A constant with the same value has
  neither, and neither does a symbol's kind scalar. So a module whose code holds a reference into
  another module has no `ModuleId`, and the core tier has no import-boundary case: a call across
  modules goes through `SymbolRef` and the binding records (§6.5), and a compiled cross-module call
  is reserved as `ext.linked-calls` (§17), which says which versions of a dependency such a call may
  name ([extensions §9.2](vortex-module-abi-extensions.md#92-the-version-rule)).

The walk stops at `vortex.module.max_closure_cells` plus one cell with `FaultKind::Budget`, so the
bound is checked while `S_copy` is built.

A **partial walk** starts below the module: the walk of `readExport` (§7.3) and the walk of `S_img`
(§6.9). It follows the same edges and two more boundaries. A `d.symbols` edge is not followed from a
symbol, and a `-d.values` edge from an entry cell to a symbol cell (a cell with a `+d.module.kind`
row) is not followed. Without the second, an entry that two exports share leads back to the first
exporter's symbol, and from there to its signature, descriptors, and code, which a copy or an image
never runs. The full walk that computes the `ModuleId` keeps both edges, because the digest commits
to them.

**Code and state.** Execution must never write or link a cell of `S`. A cell that a call writes or
links is state, and state belongs to an instance or to an activation, never to the module. The VM
has one way to give a call its own writable cells: `InvokeFrame` mints a backing cell for each entry
of `FrameDescriptor::locals`, and `VortexVM::inputsOf` and `outputsOf` map each logical slot to the
innermost activation's backing cell (`V/vortex_frames.cpp:430-453,618-625`). Every other executable
writes the cells its operand wings name, in place, and a frame cannot host it, because a `Halt`
under an active frame is refused (`V/vortex_vm.cpp:5618`). The symbol kind and convention (§9.1)
therefore decide where the writable cells live:

| Class       | Kind or convention                                                                                               | Writable cells                                                                                                                                                                                                                               |
| ----------- | ---------------------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Shared code | A `Routine` or `Generator` over `FrameRoutine`; `ClosureTemplate`, `PredicateSet`, `Data`, `View`, `HostRoutine` | Activation cells: a frame's backing cells, or the cells the call mints (a logic query lowers fresh each time and copies the clause leaves it would bind, `V/logic_compile_core.cpp:455-490`). The module runs from `S` and is never written. |
| Image code  | `GraphEntry`; a `Routine` or `Generator` over `WingRoutine`; `Initializer`; `Fragment`                           | Instance cells: `instantiate` imports a private, unpublished copy of what these exports need, the instance image (§6.7, §6.9), and runs them there. The published cells are its template and never execute.                                  |

An export of image code is an *image-class export*, and a module with one is an *image-class
module*. Image code needs no further rule: its registers, its seeded values, and the cells that a
VAgent graft or executor rewrites are cells of the image, and the template hashes as published,
initial state included (a `var.slot` holder carries its declared initializer,
`X/vagent/decls.cpp:1925-1957`). Installer modules run in place and are exempt, on cost and not on
principle: their wing routines write base-region cells (`V/vortex_stdlib.cpp:827-835`), and an image
of 18 modules per context would breach the worker-start gate (§7.10). Each is built per context, so
it is already one instance. Once a context has invoked an installer routine, `verify`, promotion,
and digest of an installer module are `Refused{Unsupported}` there, and `verifyAndLink` of an
installer id returns its handle with no recomputation; the constant `ModuleId`s are recomputed only
on a context that has run nothing (§7.10).

**Enforcement is dynamic.** A frame's redirected slots confine only what it declares, and a program
can still reach a cell of `S` through a reference it computed (a `Link` read returns a neighbour's
number, `V/vortex_vm.cpp:3716,3735,4172`) or was handed. The guarantee therefore rests on the
arena's trail, scanned where each outcome is produced. Installer modules are outside it: their
routines write base-region wing cells by design and they are never hashed, so they have no range and
no scan.

*What a write leaves behind.* Every call runs under its own arena mark (§7.5), and
`ArenaManifold::trail` saves the slot of any cell older than the innermost mark before it is
written. The three writers go through it: `setOneSide` (every link write, both ends,
`Z/arena_manifold.cpp:1540-1546`), `setContent` (`:2194`), and `setValueBits` (`:2215`), and
`shadow` is reached only from them (`:1646,2190,2211`), so a read never shadows. A base cell is
shadowed above the mark, where `trail` records nothing for the shadow (`:2473-2483`), and the shadow
is listed in `shadowOrder_`. `discard` keeps the trail until the last mark leaves (`:2662-2676`). A
write that the program undoes by backtracking truncates its entry and is correctly invisible.

*One keyspace.* The scan compares `CellRef` names and nothing else. A trail entry names its cell by
`TrailEntry::saved.birthOp`: `refOf(dense)` for a cell this arena minted (`:2062-2065`), and the
base cell's own ref for a shadow slot, because "the shadow's name is the base cell's ref" (`:2456`).
A shadow taken since the mark is named by its base ref in `shadowOrder()`. A dense slot number is
never compared. That matters in one ordinary case: `publish` links the new module onto the tail of
`home +d.stdlib`, which shadows the base's tail module cell (`V/vortex_core.cpp:205-214`; `:1646`)
before any later call's mark. A later call that writes that cell leaves a trail entry whose `dense`
is the shadow slot and whose name is the base ref, and the range test finds it.

*Ranges.* A range is a sorted run `[lo, hi)` of `CellRef`s. Every published generation has one from
its publication, whether or not any context instantiates it. Ranges exclude dimension cells, which
modules share and which are written whenever a dimension is appended to the `d.dims` rank
(`V/vortex_core.cpp:29-31`).

- A generation built or imported in this context gets its range at `publish`: the run of cells
  `importCells` minted, contiguous because it maps dimensions first (§6.9). That is two integers.
- A base-resident generation gets its ranges from the closure walk, once per `ContextBase`, shared
  by every context over it as an immutable structure. The walk covers every module on the base's
  `d.stdlib` rank that has an id row, instantiated or not and dependency or not (dependencies are
  published first, so they are on the rank). It reads `ContextBase::manifold` directly, never a
  context's arena, so no context's shadows enter a structure that other contexts share. It is
  deferred to the first use, a scan that meets a non-ephemeral name or an `instantiate` of case 2 of
  §6.9, because a context that writes no base cell has nothing to test (§7.10). Contexts are
  thread-confined (§7.2) and this is the one structure they share: the `Runtime` owns one entry per
  `ContextBase`, built under a `std::once_flag` by whichever worker context first needs it while any
  other waits, and read without a lock afterwards. The per-generation `S_img` cache of a
  base-resident generation (§6.9) is held in the same entry, under one `std::once_flag` per
  generation.
- A range lives as long as its generation's cells, not until `retire`. `retire` refuses only a live
  published dependent, and §7.12 lets a callable or stream finish on a retired generation, which
  §7.14 keeps while anything names it, so its shared code stays confined. The context drops the
  range in the step that frees the cells, at a collection on an empty stack. A published generation
  lies below `pinned`, so a collection never renumbers a range.

*When the scan runs.* Where the outcome is produced, before the host can see it, visiting each entry
once.

1. `invoke`, `run`, and an initializer that finish with a materialized outcome (`Returned`, or
   `Yielded` over a frame result or a `GraphEntry`, whose whole run is done when the call returns)
   scan at the return, from the position taken when the call's sentinel was pushed: the pair
   `{trailSize(), shadowCount()}` that the context reads from the arena (PR-22).
1. A backtracking stream (a `Generator` over a `WingRoutine`, a `query`) scans at each `pull` that
   would return an `Item` or `End`, over the entries since its previous scan (the first from the
   call's entry position). The start is the lower of the previous position and the position after
   the pull's resume `backtrack`, because a backtrack truncates the trail and the shadow list below
   the old position.
1. A truncating end (`Failed`, `Cancelled`, `Rollback`, `close(Abandon)`) has undone its writes and
   is not scanned. `close` runs no scan and cannot fail for this reason, so `close(Abandon)` and
   `close(Commit)` report alike, and a host that abandons after one `Item` has still had that pull
   scanned.

*On a hit.* The outcome is `Failed` with `FaultKind::PublishedWrite` (§7.7). The call rolls back by
the loop that every failure already runs, `while (choiceDepth() > base && backtrack(cursor))`, so
the trail restores the slots and `S` is its published bytes again. For `invoke`, `run`, and an
initializer, no stream handle is made, the call's entry is popped, the scope's earlier calls are
intact, and the context is usable (§7.5 rule 2). For a `pull`, the stream is finished: its writes
are undone, the entry stays until `close`, a further `pull` repeats `Failed`, and `close` pops the
entry and succeeds once, `Abandon` and `Commit` alike because nothing is left to keep. The
`Reference` handles of earlier items are `Stale` from that `pull` (§7.4). The fault is per call and
does not mark the module, so the next call reads the original code.

*The origin.* The context builds it on the failure path only, before the rollback erases the
evidence. It finds the generation of the first hit, runs the visit-order walk of this section over
it once, and sets `blame` to the export whose entry closure first numbered the cell. `WriteDetail`
(§7.7) carries the cell's ordinal in that walk (absent for a header or manifest cell), whether the
write was a link, a value, or a content run (found by comparing the saved slot, or the base slot for
a shadow, with the current one; absent if the write restored the old value), and the index of the
call's actual that named a cell in a published range, which tells an author that a result passed
back caused the write and the callee's code did not (§7.3).

*Price.* Nothing per write beyond the trail's own copy-on-write: the first write to a pre-existing
cell under a mark saves a 40-byte `TrailEntry` and copies that cell's link and content runs to the
tails (`:2473-2535`), and `compact()` waits while a mark is outstanding (`:1505-1515`). Every ABI
call is under a mark, and installer and `Host` routines were not before, so each pays that copy once
per distinct cell it writes. The scan is one visit and one binary search per entry. §7.10 prices
both, and OAF-11's per-call benchmark measures them.

**A static check, as an early diagnostic.** `verify` also refuses what it can prove before any call,
as `Malformed` with `WritesPublishedCode`, naming the export, with the op's ordinal and the test
that fired in `message`. In a frame that is an op whose output-wing target, bound `New` or `Clone`
output, mutation subject (the first input of a `sourceMutatingFrom` op), or `Link` target operand is
not a local; any `Linked`, which reads its wings from `core_` and so bypasses the redirection
(`V/vortex_vm.cpp:3750-3751`); and a parameter pipeline on an operand, which reads its wings the
same way (`:2357,2458`; only `V/held_closure.cpp:1033` attaches one). A frame's ops are those
reached from its entry by spin and control-target edges, `Call` and `Choice` targets included, with
the precondition and postcondition cells of each (`preconditionsOf`, `postconditionsOf`). The walk
stops at `InvokeFrame`, `ApplyClosure`, `RunCall`, and `RunResume`, whose callee is checked as its
own definition, and every frame descriptor in `S` is checked, exported or not. The test is derived
from `OpcodeInfo` (`outputPublication`, `sourceMutatingFrom`; `V/opcode_table.hpp:190,296`), so no
list of emitters can fall out of step with it. It is a diagnostic, not the guarantee. A computed
subject is not provable, nor is `ApplyShape`'s, a stream the descriptor does not name
(`V/vortex_vm.cpp:4982-4986`), and VQL emits it inside frames
(`X/vql/compile_semantic_shape.cpp:125`), so refusing it would withdraw working exports; the trail
scan covers both. One visible VQL case: a def that steps a dynamic view calls routines whose fixed
slots are program cells (`X/vql/compile_view_steps.cpp:109-118`) that `finalizeNativeFrame` does not
make locals (`X/vql/compile_call.cpp:962-974`). OAF-14's first step runs `verify` and the write scan
over the modules the existing export suites produce and lists each refusal.

**A cross-check.** The exporter and the packager recompute the id from the cells and compare it with
`M +d.module.id` before they write anything, and `instantiate` does so by the one rule of §6.9. A
difference is `IdentityMismatch`. It catches a write that reached `S` outside any call (host C++
writing arena cells), which the trail does not see.

**The record.** For each numbered cell, in visit order, emit `(index, value, edges)`. The value is
the scalar, or the digest of the text bytes. Each edge is `(dimension text, ±1, neighbor)`, where
the neighbor is an index, the anchor, `home`, or a dimension by name. A reference cell hashes as
`(role, target)`, where `role` is the text of the dimension the cell was first reached through
(`ref` when the cell was first reached through another reference cell), and the target is spelled as
a neighbor is. An operand slot is reached through `d.grab` or `d.step`, so it needs no role of its
own (OAF-11b). An enumeration field is an ordinary Int64 scalar. Dimension names, not `DimRef`
numbers, are emitted.

**Reuse.** This is the record shape of the sealed mesh artifact (`V/mesh_evaluator.cpp:235-279`:
per-cell value and `[dimension, target index, ±1]` links, sorted-key bencode, and `sha256Hex` of the
body), and the evidence supports reusing the encoding and the hash, nothing further.
`sealVortexProgram` encodes a `VortexProgram` whose numbering the caller supplies, so it is not
canonical, and it refuses frames, closures, and every non-`meshRunnable` opcode
(`:145-147,182-183`). The digest is not the artifact's `sha256`: that body has the keys `cells`,
`instructions`, `entry`, and `outputs` and embeds text, while this record hashes text by digest and
adds the manifest, and no equality is claimed. The instruction walk of
`V/program_export.cpp:255-330` is a cross-check, not a definition: OAF-14 tests that it reaches no
instruction that `S` lacks.

**Text constants.** Constants and names are permascroll text. The digest hashes their bytes, so
`verify` needs the content source. A package carries the text it needs as scroll fragments (§6.8). A
text that the digest reads and no fragment covers cannot be recomputed, and `verify` returns
`FaultKind::Malformed` with `RefusalReason::MalformedPackage` naming the missing span (the library
importer already notes a library read without the author's permascroll "has no names to read",
`V/vortex_stdlib.cpp:3636-3645`).

### 6.5 Dependencies and import resolution

An installed dependency graph is acyclic in ABI v1. That gives one initialization order, one
unambiguous symbol closure, and a finite preflight. A frontend that needs mutually recursive source
units compiles them into one module. A self-import is a cycle.

Compilation produces a resolved import table before execution:

1. The frontend parses its own import syntax and computes candidate paths and constraints.
1. The resolver finds the exact candidate bytes, verifies each `ModuleId`, checks ABI and service
   requirements, and applies the lock or pin.
1. It computes a topological order and rejects cycles, missing modules, conflicting pins, and
   incompatible versions.
1. For every source binding it records `(dependency, remote export key, local alias)` in the
   manifest's binding records. A selector naming a missing export is a link error even when unused.
1. Runtime lookup uses only these records. There is no search path and no first-match fallback at
   run time; the resolver of step 2 may search folders for a source, as the standalone programs do
   (extensions §9.3). Code in a module never holds a cell of a dependency (§6.4): an import is
   called through `resolve` and `invoke`, and a direct compiled call across modules is reserved as
   `ext.linked-calls` (§17). A binding record pins an exact `ModuleId` today; which generations a
   compiled call may name is that extension's to define (§17).

An alias collision is a frontend diagnostic. Core enforces that each resolved binding has exactly
one target. VAgent's "own methods, then used capacities, then implicit `std:agent`" rule is one
frontend's precedence policy over this table; VQL's lexical shadowing and VLACE's qualified names
are others.

### 6.6 Export and symbol kinds

| Kind              | Meaning                                                | ABI entry point                                                                                      |
| ----------------- | ------------------------------------------------------ | ---------------------------------------------------------------------------------------------------- |
| `GraphEntry`      | Whole-program entry (an executable query or script)    | `Context::run`; always `Yielded` over the entry's outputs (§7.6); not a function                     |
| `Routine`         | Parameterized callable                                 | `Context::invoke`                                                                                    |
| `HostRoutine`     | In-tree native stdlib routine (the `RoutineKind` rows) | `Context::invoke`; registered by the stdlib installer, never loadable from a package                 |
| `ClosureTemplate` | Code plus capture layout                               | `Context::createCallable`, then `invoke`                                                             |
| `Fragment`        | Dynamically invocable head                             | `RunCall`/`RunResume` in compiled code; `Context::invoke` for any descriptor the §7.6 entry supports |
| `Generator`       | Resumable routine                                      | `Context::invoke` returning `Yielded`, then `pull`                                                   |
| `PredicateSet`    | One `(functor, arity)` logic export                    | `Context::query`, returning a stream                                                                 |
| `View`            | Array/view value with frontend payload                 | `Context::readExport`                                                                                |
| `Data`            | Immutable value or table                               | `Context::readExport`                                                                                |
| `Initializer`     | Module-instance entry, at most one per module          | Run by `instantiate`                                                                                 |

`SymbolKind` enumerates these kinds in table order, as an append-only ordinal (§6.2).

`HostRoutine` exists so the standard library loads when package `Native` modules are refused. It
describes the in-process routines that `VortexStdLib::runHostRoutine` runs in C++: the collector's
sweep and a host's acknowledged effects. Everything else the library exports is Vortex code. Its
`ModuleId` input is the routine kind's identifier and the label table, not machine code. Only the
stdlib installer, which is part of the runtime, registers them. A package that declares one is
`FaultKind::Malformed` with `RefusalReason::MalformedPackage`. Third-party native code is a
different thing, a reserved extension (§17).

`GraphEntry` is for executable programs. It is not a function, and `targetLibrary` stops using it
for a callable. There is no `Internal` visibility: a definition that is not exported is a
definition-table entry with no symbol. Public exports are immutable once published.

### 6.7 Lifecycle, publication, and generations

```text
artifact: Verified → Linked → Published → Retired
instance: Instantiating → Ready → Draining → Unloaded      (Instantiating → Failed)
```

- **Verify** checks the manifest, identity, ABI, opcode ordinals against the runtime's opcode table
  (`opcodeKindAt`, `V/opcode_table.hpp:1550`), descriptors, references, op enumeration (§6.2), and
  resource bounds. An unenumerated control target and an in-range data constant used as an opcode
  are both refused, because the VM decodes any Int64 cell in the opcode range as an opcode when it
  is not in `opcodeMap_` (`getOpcodeKind`, `V/vortex_vm.cpp:491-500`). A frame whose writes outside
  its locals can be proved is refused as `WritesPublishedCode` (§6.4). No symbol is visible.
- **Link** resolves exact dependencies and binds `DefinitionRef`s. It runs no code.
- **Publish** builds the generation's cells unreachable, validates them, and then performs one link
  that appends the module cell to the `d.stdlib` rank. That link is the publication and the last
  write in either regime, the same final link `getOrCreateModule` makes today
  (`V/vortex_core.cpp:205-214`). In an arena it is one `link`. In a store the loader promotes the
  closure first, with no `d.stdlib` edge in the walk (§6.9), and then writes one `Store::setLink`
  from the destination rank's tail to the module cell. Every microversion before that op shows the
  set without the module, and every microversion from it on shows the whole module, so scrubbing
  never lands on a partial one. A failed build or a crash between the two leaves unreachable cells
  and no visible change. Dependencies are published first, so every visible module has all its
  dependencies visible at every instant; a closure is not one atomic op, but each module is.
  Publication runs only while the context's LIFO stack is empty (§7.5).
- **One generation per id.** A context holds at most one cell per `ModuleId` on its `d.stdlib` rank.
  Publishing an id that is already on the rank returns the existing generation, whatever the
  package's path or origin, and the existing cell keeps its path and origin. A source `import` or
  `lookup` of the dropped path then misses, so `verifyAndLink` returns the existing handle with the
  path it actually has and the frontend can report the mismatch. `verifyAndLink` computes the id
  before it writes any cell (§6.9), so a duplicate import writes nothing in a store.
  `ModuleBuilder::finish` in an arena may already have built cells when it finds the id; it returns
  the existing handle and leaves them as unreachable garbage. `lookup`, `instantiate`, `retire`, and
  dependency resolution all address a module by `ModuleId` alone. Two authors who wrote equal bytes
  have one module in a context, and each attribution stays in its own store (§18).
- **Replacement.** A new generation at an existing path has different bytes, so it is a new module
  cell appended at the tail. Path lookup answers the last live module cell with that path, from the
  derived index only; a miss rebuilds the index from the rank in rank order. The old generation is
  not rewritten, because a published dependent may name it by `ModuleId`. With
  `PublishOptions::replaceExistingPath`, `publish` consumes `base` and retires the old generation
  before it collects and links. The steps, the dependent case, and `oldGenerationCollected` are in
  §7.14. A new generation whose id equals the live one at that path is a no-op that returns the
  current set.
- **Retire** has one meaning: a plain unlink. `link(prev, d.stdlib, POS, next)` evicts the module
  cell from both ends of the `d.stdlib` rank (`unlink(prev, d.stdlib, POS)` when it is the tail,
  with `prev` equal to `home` for a sole module), and nothing else is written. In a store the same
  edit is a `Store::setLink` with `std::nullopt`, as `promote` writes a clear
  (`Z/arena_manifold.cpp:3733-3735`). There is no second rank, no flag, and no "retired" list.
  `Context::retire(set, id)` is refused with `FaultKind::DependentsLive` while any live published
  generation (any module cell still on the `d.stdlib` rank, not only those in `set`) has a
  dependency record naming the id. The fault's `DependentDetail` names one dependent. Retire
  dependents first, in reverse topological order. A refused retire writes nothing. A successful one
  returns a new snapshot without the module and leaves every older snapshot untouched, as `publish`
  does (§7.2). A retired generation that anything still names keeps its write range (§6.4).
- **After the unlink** the cell has no referrer. In a store its history stays in the ops, which is
  how the set at an earlier microversion is recovered. In an arena the cells are garbage that
  `reclaim` frees only when nothing names them and their region is the top one (§7.14, U-Q16).
- **A module set** at time T is the fold of the `d.stdlib` rank at T (`ancestralPath(T)`,
  `X/segmented_ops_spool.hpp:365`), so the set current at any microversion is recoverable from the
  store without a side file. `ModuleSetHandle` is an in-memory immutable snapshot of a subset of
  that rank in one context (`publish` takes a `base` that may be older than the rank), and the path
  and id indexes are caches derived from it, rebuilt on any structural change. Neither is a source
  of truth.
- **Instance** state is in the arena regime only. It is created by `instantiate`, does not appear in
  the store, and is not promoted as a module (R8, `design/store-slice-convergence.md:317`). VAgent's
  lineage is the one exception: `regenesisCycle` promotes the image's agent cell into the lineage
  store each cycle (`X/vagent/lineage.cpp:225-250`), so that store, not a module package, is the
  durable home of VAgent state (§11.3). An instance of a module with image code owns an **instance
  image** (§6.9, priced in §7.10). `bind`, `invoke`, and `run` find an image-class export by key in
  the registry that `instantiate` built from the template, and run the image's copy, so the
  published cells never execute. That registry is the ABI's whole view of an image: a symbol that
  VAgent graft or learn writes later has no kind, arity, or signature row, `bind` never finds it,
  and no `verify` saw its code (§11.3). `inspect` of an instance names its generation from the
  registry, so no cell names the template. An **open activation** is the interval from an `invoke`
  or `run` of an image-class export that returns `Yielded` to the `close` of that stream (a `query`
  is shared code and opens none). While an instance has one, `invoke` and `run` of any image-class
  export of that instance, of any convention, are `Refused{ActivationOpen}`, because one image's
  exports share its registers and result cells; a host that needs two walks at once instantiates
  twice. A call that returns `Returned` or `Failed` leaves none.
- **Initialize.** `instantiate` makes the root instance and, for each module of its dependency
  closure that has image code, one image owned by the root, in topological order, and runs each
  `Initializer` once per root instance. No other instance shares a dependency image: two roots that
  use one module have two images of it, so declared state is per root. Every other closure member
  gets a registry-only instance record. `Context::dependencyInstance(root, ModuleId)` returns a
  non-owning `InstanceHandle` for a closure member, valid until `unload` of the root, and is the
  only way to `bind` a dependency's export. `unload` and `drain` of such a handle are
  `InvalidState`, `drain` of the root drains the whole closure, `release` of it frees only its slot,
  an id outside the closure is `MissingModule`, and `dependencyInstance` of a non-root handle is
  `InvalidHandle`. It is bounded by `InstanceOptions::budget`, which defaults to one call allowance
  of §7.8 shared by every image import and every initializer of the closure, and is non-reentrant
  and atomic: a failure returns the first fault and releases every instance it created. Default
  initialization is a no-op for VQL/VPL routines and Vprolog packages. VAgent's genesis and
  `$create` are its initializer's ordinary implementation graph. An initializer has no source
  parameters, one status result, and no captures. It runs as a call under §7.5, with its own
  sentinel and mark, and its `Returned` end is scanned (§6.4); a hit fails `instantiate` with
  `InitializationFailed` whose `cause` is the `PublishedWrite` fault.
- **Definition table in the registry.** `instantiate` resolves the whole definition table into the
  registry once, so a call indexes a vector and does not walk the rank of reference cells
  (`DefinitionRef` is a rank position, which costs a walk of that many cells to read). For an
  installer module it reads the `S +d.values` entries instead (§7.10).
- **Drain and unload.** `drain` rejects new activations. `unload` returns `OpenScope` while any
  scope or stream is open, and that is its whole condition; otherwise it releases the root's
  dependency instances in reverse order and leaves the images as garbage.

`ModuleBuilder` (the producer side, §7.1) refuses a second export with the same key. Stdlib
bootstrap becomes installation of ordinary module generations. Today it re-runs per context and
appends duplicates (§2.1); under this design the installer checks the `ModuleId` before it builds,
so a second call is a no-op (PR-11).

### 6.8 Packaging

A module package is a `.xuzzpkg` session container (`X/session_container.{hpp,cpp}`, specified in
[`user-migration-and-reconciliation.md`](user-migration-and-reconciliation.md) §7) that carries a
module section in its signed manifest. The container is reused as it is. The owner ruled on
2026-12-13 that it replaces the earlier directory layout (`module.bencode`, `store/`, `signatures/`)
and the earlier default that a package bundles no primedia (U-Q9).

**The container.** Line numbers in this section that have no path are in `X/session_container.cpp`.
It is a POSIX `ustar` archive, optionally zstd-compressed. Member names are flat and limited to
`[A-Za-z0-9_.-]` (`X/session_container.cpp:540-558`), so a package has no `store/` directory. One
member and the decompressed archive are each capped at 256 MiB (`:579`, `:615`), and a module
package inherits both caps: an archive over either is refused as `CorruptArchive`. A cell takes one
or more 64-byte operations, so the 200,000-cell module of U-Q19 stays under the cap unless it
averages more than 20 operations per cell.

**Where each part of the old layout goes.**

| Old layout                        | In the container                                                     | Note                                                                                                                                                         |
| --------------------------------- | -------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `store/ops.nodes`                 | member `ops.nodes`                                                   | The module store's operations, which are the cells. 64-byte `CompactOpNode`s; the size must be a multiple of 64.                                             |
| `store/store.tables`              | member `store.tables`                                                | The side tables. They hold the scroll registry that names every scroll a fragment belongs to (`StoreTables::deployedScrolls`, `X/store_tables.hpp:107-118`). |
| `store/ops.export`                | not carried                                                          | Optional dump output that no loader reads.                                                                                                                   |
| `module.bencode`                  | `module_*` keys in `MANIFEST.tsv`                                    | The package index only. The cells are not rendered a second time (§18).                                                                                      |
| `signatures/` (optional sidecars) | members `device.crt` and `signature.sig`                             | Now mandatory: `importPackage` refuses a package without either (`:1443-1451`).                                                                              |
| bundled primedia (none before)    | members `scroll_<id>_<start>_<length>.slice`; `primedia.slice` empty | Only the spans the module section lists. `primedia.slice` is present and zero bytes, because `importPackage` requires the member (`:1565`).                  |

**The module section.** The keys below, in `MANIFEST.tsv`, carry it. The container needs no change
for them: `SessionManifest::parse` keeps every key it does not name in `extraFields` (`:1033`), the
serializer writes them back (`:849-851`, `:1099`), `importPackage` returns them (`:1482`), and the
signature covers the raw manifest bytes, so a module key is signed with everything else
(`:1179-1183`, `:1193`).

- `module_format`: the module manifest format number (1 with OAF-14).
- `module_id`: the `ModuleId`, as 64 lowercase hex characters.
- `module_ops_format`: the ops segment format of the writer (`opsSegmentFormatVersion`, 8 today,
  `X/segmented_ops_spool.hpp:97`). The container records no ops format, and the importer writes the
  segment header with the reader's own (`X/store_loader.cpp:121`), so without this key a package
  from another ops format would be read as the wrong layout. The loader refuses a different number
  by name and keeps no reader for an older one (§2.4).
- `module_span_count`, and one `module_span_<n>` per listed `GlobalSpan` (`X/publication.hpp:69`),
  written `<start>:<length>:<scroll>` with `<scroll>` the rest of the value, because a scroll key
  itself contains colons.

The container's own mandatory fields take fixed values: `timestamp` is `0` (the field is mandatory
and not an absence marker, and the digest excludes timestamps, §6.1), `base_version` is `0`, and
`head_version` is the module store's latest microversion.

**What is bundled.** Only the spans the module section lists, and the list holds only the text the
recompute reads (§6.4): the text span of each cell of `S_copy`, and of each dimension on the store's
`d.dims` rank, which `importCells` reads by name (§6.9). The packager takes them from the same walk.
It merges adjacent and overlapping spans per scroll, as `analyzeSpanDependencies` merges intervals
(`:761-787`), and writes one fragment per merged interval. It builds the package with the
container's public setters (`setOpsNodes`, `setStoreTables`, `addScrollFragment`, `setExtraField`,
`signWithDeviceKey`), reads each fragment's bytes with `Store::read`, and does not call
`createFatStorePackage`, which bundles every span that any operation or link of the store uses
(`:1880-1900`) and not a chosen list. A listed span in the author's unsealed local scroll has no
global name (`X/publication.hpp:449-453`). It is listed with scroll `0`, as
`analyzeSpanDependencies` treats a link package's local spans (`:727`, `:734`), and travels as a
local-scroll fragment. The importer serves it through a package-keyed reader and answers
`WithheldRedacted` outside the fragments (`X/store_loader.cpp:180-235`). Only the machine that holds
the package can read it, which is all the digest needs and gives no transclusion address.

**How `.xuzzpkg` verifies its fragments.** With one flat SHA-256 per member under one signature, and
not with a Merkle tree. `signWithDeviceKey` hashes each member (`:1119-1130`), `MANIFEST.tsv`
records the hex (`primedia_sha256`, `ops_sha256`, `device_cert_sha256`, `store_tables_sha256`, and
one `scroll_fragment_<n>` entry `<id>:<start>:<length>:<sha256>` per fragment, `:818-851`), and the
Ed25519 signature covers those manifest bytes, so one signature binds every member through its hash.
`importPackage` checks, in this order: the tar and zstd structure; the manifest grammar (no `\r`, a
strict key pattern, no duplicate key); the certificate hash; the signature against the `device_key`
the manifest names; that the certificate holds that key and, when the caller passes a master public
key, the delegation chain (`:1238-1296`); then each member's hash, the fragment's recorded length
against its member, the `ops.nodes` size, and that `store.tables` parses (`:1565-1660`).
`session_container.cpp` has no piece hash, so a fragment is never checked against the 64 KiB Merkle
pieces of the scroll it names (AGENTS.md), and the importer installs a named scroll's fragment as
live bytes (`X/store_loader.cpp:226-232`). The four gaps below matter to a module loader, and the
loader closes each one itself:

1. A hash is checked only when the manifest has one. An empty `primedia_sha256`, `ops_sha256`, or
   fragment hash skips its check (`:1576`, `:1586`, `:1653`), and `store.tables` with no recorded
   hash is parsed and not hashed (`:1608-1616`).
1. A manifest with no `scroll_fragment_` entry makes the importer take every `scroll_*.slice` member
   by file name and hash it itself (`:1664-1686`). A hash the importer computed proves nothing.
1. A fragment whose scroll `store.tables` does not record is dropped without an error
   (`X/store_loader.cpp:224-233`); only the counter `materializedFragments` shows it.
1. The signature and the certificate prove only that the key the manifest names signed it. Without
   an `expectedMasterFingerprint` and a master public key from the host, that is integrity and not
   authorship (U-Q12).

**The loader's checks and refusals.** Every refusal below is `FaultKind::Malformed` with
`RefusalReason::MalformedPackage`, and the message names the check and the span, key, or member that
failed. Checks 1 to 5 run in memory over the `SessionPackage` that `importPackage` returns, so they
refuse before any file is written. `IoError` from writing the host's directory is the host's failure
and is reported as `Internal`; every other container error is `Malformed`.

| Check | Refuses when                                                                                                                                                                                                                                                                                |
| ----- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 1     | `importPackage(bytes, expectedMasterFingerprint, true, masterPubKey, passphrase)` returns any `SessionValidationError`. The loader always passes `verifySignature = true`; the message is `validationErrorToString`.                                                                        |
| 2     | A module key is missing, duplicated, or malformed (`module_format` unknown, `module_id` not 64 hex, `module_span_count` not equal to the number of entries), or `module_ops_format` is not the reader's. A session package has no module key and is refused here.                           |
| 3     | The manifest lacks `primedia_sha256`, `ops_sha256`, `device_cert_sha256`, or `store_tables_sha256`; or a fragment member has no `scroll_fragment_` entry with a 64-hex hash (the loader parses `rawManifest` with `SessionManifest::parse` and compares the counts).                        |
| 4     | The package lists a link package, or `primedia.slice` is not empty.                                                                                                                                                                                                                         |
| 5     | Per scroll, the merged intervals of the listed spans differ from the merged intervals of the fragments. A listed span no fragment covers is a **missing fragment**; a fragment range no listed span covers is **unlisted primedia**. A scroll key `store.tables` lacks is the same refusal. |
| 6     | After `importStorePackage` (with `adoptIncludedLinkPackages = false`), `materializedFragments` is less than the number of fragments (gap 3).                                                                                                                                                |
| 7     | The recompute of §6.4 reads a text through the store's reader and the answer is not `VerifiedBytes`, or the recomputed `ModuleId` differs from `module_id`.                                                                                                                                 |

A **missing** fragment is therefore check 5, 6, or 7. An **unverifiable** fragment is a hash that
does not match (`PayloadHashMismatch` from check 1), a hash that is absent (check 3), or a length
that does not match its member (`CorruptArchive`, check 1). The two comparisons of the recomputed id
that are not `Malformed` are the existing ones: a difference from `M +d.module.id` is
`IdentityMismatch` (§6.1, §6.9), and so is a difference from the id that a dependency pin or a
locator names.

**Authority.** The cells stay authoritative and the `ModuleId` is still recomputed (§6.4). No
`module_*` key supplies a field of the module: the loader reads the cells from `ops.nodes`, and
`module_id`, the span list, and `module_ops_format` are an index that is checked and never used
instead. A forged `module_id` cannot change an identity, because the recompute decides it and a
disagreement is refused. The fragment hashes and the signature protect the transport and say who
vouched for the bytes. The `ModuleId` protects the meaning: a fragment whose bytes differ changes
the hashed text and so the recomputed id, which fails the pin. The fragments' own claim to be bytes
of a named scroll is an unverified assertion, like the origin row (§6.1), until U-Q12's trust root
exists.

**Determinism.** Equal cells, spans, device key, and certificate give equal package bytes: the
timestamp is fixed, the member order is `exportPackage`'s (`:1365-1396`), and Ed25519 signing, which
RFC 8032 makes deterministic, adds no variation. The certificate is the exception, because
`createX509DelegationCertificate` stamps the current time (`:1788-1794`), so a packager reuses the
author's existing certificate, as `createFatStorePackage` can. A renewed certificate changes the
package bytes and not the `ModuleId`. Local paths and directory order are not in a package. Debug
source maps and redaction policy are reserved (§17).

**Session import.** `xuzz session import` calls `importStorePackage` on any `.xuzzpkg`
(`apps/xuzz/xuzz_app.cpp:517`) and would write a module package into the xanadocs directory as a
document station. PR-23 makes the `SessionPackage` overload of `importStorePackage` refuse a
manifest that carries `module_format` (`xanadu::kModuleFormatKey`) as `WrongPackageKind` before it
writes a file, unless `ImportStorePackageOptions::acceptModulePackage` is set, which only the module
loader sets for its check 6 (OAF-14). These two are the only changes to existing code that module
packages need. The container's members and keys do not change, so the four seeds under
`tests/fuzz/corpus/session_package/` stay valid.

### 6.9 Promotion and cross-store loading

The only promotion primitive is `ArenaManifold::promote`. It takes one root and walks breadth-first
over every cell reachable by any link in any dimension except `d.dims`; its only stops are
`PromotionBudget::maxOps`, a base cell the arena does not hold, and a proxy
(`Z/arena_manifold.cpp:3176-3206`). A module cell hangs on the `d.stdlib` rank, so an unbounded walk
from it reaches every other module and `home`, and it either copies them all or fails with
`BudgetExceeded`. Today's `exportModuleToStore` does exactly that, and the importer has to drop the
exporting store's bookkeeping "found by its shape" (`V/vortex_stdlib.cpp:3553-3578,3637-3650`).
Declared-root promotion therefore needs a boundary on the walk, which is PR-7.

Promotion of a module is these steps:

1. Resolve the definition table, op enumeration, and export entries.
1. Run the closure walk of §6.4 over the source module. It produces `S_copy` and, as it goes, the
   vouch list: every `OpHandle` cell it visits except one that names `home`. That includes the
   operand slots that `makeSlot` creates (`V/vortex_core.cpp:502-529`), the frame and closure
   descriptor records (`V/vortex_frames.cpp`), and the per-export, definition-table, op-enumeration,
   and payload-root reference cells. `promote` refuses a reference to an ephemeral cell that nobody
   vouched for (`PromoteReason::UnvouchedReference`, `Z/arena_manifold.cpp:3236-3244`), so a list of
   only the module's own table cells would refuse any module with an instruction that has an
   operand. The roads today vouch differently: stdlib export vouches `referenceHandles(arena)`,
   every handle in the arena (`V/vortex_stdlib.cpp:3565-3566,3587-3588`); the host vouches the
   program's relocations (`U/vortex_host.cpp:698-715`); lineage keeps its own list
   (`X/vagent/lineage.cpp:123,236`). The first two move to the list the walk collects (PR-7), and
   lineage to the same rule in OAF-16 (PR-17, §11.3): `abi::collectVouchList` runs the promote's own
   walk from the lineage root and vouches every reference cell it meets but one naming `home`. The
   walk also yields the `ModuleId`. On the exporting side it is compared with `M +d.module.id`,
   before any write, and a difference is `IdentityMismatch` naming the module (its cells were
   written after the id was computed, §6.4) and writes nothing. If the destination's `d.stdlib` rank
   already holds it, the loader returns the existing handle here, before any write (§6.7). One write
   is made when another module has taken the path since: the one exported again is moved to the
   rank's end, because a path is answered by its last module (amended 2027-01-01).
1. Call `promote` with the module cell as root and a `PromotionBudget` carrying the vouch list, the
   carried dimensions, `maxOps` set to `|S_copy|` plus its dimension cells (the walk counts every
   discovered cell, dimensions included, `Z/arena_manifold.cpp:3204,3208`), and a new `followEdge`
   predicate. The predicate is a borrowed `gleditor::cpp26::function_ref` over
   `(from, optional dimension, direction, to)`, as `commitShadowed`'s is
   (`Z/arena_manifold.hpp:394-396`), and returns true exactly when `to` is in `S_copy`. The walk
   consults it before it discovers a `pos` or `neg` neighbour, and also for the target of a
   relocated handle (a vouched one, or one that carries `d.mesh.relocation`,
   `Z/arena_manifold.cpp:3146-3151`), with no dimension. That second call bounds the relocation
   branch, which today adds a handle's target to the walk unchecked (`:3178-3188`). It is a guard:
   the target is in `S_copy` by construction, so it fires only if the walk and the vouch list
   disagree. A target the predicate rejects is not added, and the existing check at `:3243-3246`
   then refuses it as `PromoteReason::ReferenceTargetOutsideWalk`. An empty predicate keeps today's
   behavior for every other caller.
1. `home` maps to the destination's own `home` (`Z/arena_manifold.cpp:3225-3245`). A reference cell
   naming `home` is not vouched. When `home` is a base cell, `promote` maps it without a vouch
   (`standsForSourceHome`, `:3228-3230`); in a base-less arena it is refused as
   `UnvouchedReference`. OAF-14 tests both cases.
1. Every other external reference was refused by the closure walk (`Unresolved`, §6.4) before this
   step, so nothing outside `S_copy` is copied or followed and the destination is not written.
1. Write the publication link last (§6.7).

**The import half.** `verifyAndLink`, `ModuleBuilder::finish`, and the instance image of §6.7 bring
cells into a context through one importer, `VortexStdLib::importModuleFromStore`
(`V/vortex_stdlib.cpp:3600-3791`), the only store-to-arena importer in the tree. It was written for
library files and breaks this ABI four ways, so PR-7 changes it. It appends each module cell to the
`d.stdlib` rank (`:3767-3790`), so a module is visible before `publish`. It mints every store cell,
dimensions included, with `makeCell` (`:3694`), so the module hangs on copies of `d.symbols` and the
`d.module.*` dimensions that no by-name lookup finds, where `promote` re-finds a carried dimension
by name (`Z/arena_manifold.cpp:3344-3380`). A store with no genesis files the first promoted cell,
the module cell, as its `home`, which the importer skips (`X/store.cpp:292-306`;
`V/vortex_stdlib.cpp:3618-3621,3668`). And it reads only a store, while a base or arena source is in
none: `promote` copies only ephemeral cells and treats a base cell it does not hold as an endpoint
(`Z/arena_manifold.cpp:3170-3177,3421-3425,3617-3622`).

After PR-7 the importer is `importCells`, in `module_loader.{hpp,cpp}`: a template over a source
manifold (`Manifold` with its `SpanReader`, or `ArenaManifold`; both answer `slot`, `dimensionsOf`,
`handleTarget`, and `textOf`), an `order` of source cells, and a **dimension list that the caller
supplies**. It:

- maps each dimension of the list to `VortexCore::mintDimension(text)` (`V/vortex_core.cpp:131-143`)
  before it mints any cell, so a module's cells are one contiguous run, and mints no cell for a
  dimension and copies no link on it. A dimension that reaches a module only as an operand
  (`OpcodeInfo::dimensionOperands`, `V/opcode_table.hpp:313-323`) is in the list and is re-aimed the
  same way. A link along a dimension that is not in the list is `Malformed{MalformedPackage}`,
  checked before the first mint as the reference check is (`:3677-3687`), so an image never drops a
  hashed edge and the importer never guesses a dimension from a link;
- copies no link on `d.dims`, `d.stdlib`, or `d.vars` from any cell, so it never publishes and never
  rewrites the context's dimension rank; a cell that was a variable in the source is appended to the
  destination's `d.vars` rank instead (§6.4, OAF-16), and an empty text mints no content, as the
  source has none (a copy over an empty scratch span read as a labelled scalar to `promote`);
- reads each source cell by value before it mints, since minting can reallocate the arena's runs, so
  an arena can be its own source;
- returns the module cells it imported as a `std::vector<CellRef>` in the source's rank order, and
  the source-to-destination cell map (`cellMapping`, `:3685`), which `instantiate` needs to register
  the image's ops (`registerProgramOps` reads a recorded enumeration, never a value scan,
  `V/vortex_vm.cpp:293-296`) and to build the registry. A package has exactly one module cell, and
  any other count is `Malformed{MalformedPackage}`; a library store has many. `publish` writes the
  one publishing link per module (§6.7), and `VortexHost::importLibrary` (`U/vortex_host.cpp:579`)
  and the five test call sites (`tests/xuzz/vortex_stdlib_test.cpp:445,728,774,826`,
  `tests/xuzz/cell_text_h5_test.cpp:164`), which get their links from the importer today, write them
  from the returned list. `importModuleFromStore` (`V/vortex_stdlib.hpp:597-600`) becomes a wrapper
  that passes the store's dimension list and returns that vector.

*The dimension list.* No single accessor answers it for all three sources, which is why the caller
supplies it. For a store's rebuilt `Manifold` or a base it is `dimensions()`, the `d.dims` rank
walked from `home` (`Z/manifold.cpp:827-840`), together with `dimsDimension()`, the `d.dims` cell
itself, which that walk leaves out and which `home` links to along itself (OAF-11b). A dimension
whose name the source's reader cannot supply, as in a library file read without its author's
permascroll, is `Malformed{MalformedPackage}` and is never mapped to a guess. For an `ArenaManifold`
it is the rank walk `rankAfter(arena, core.dims().dims, core.dims().dims)` that
`VortexHost::exportProgram` already uses (`U/vortex_host.cpp:708-713`).
`ArenaManifold::dimensions()` is the base's list plus `arenaDims_` (`Z/arena_manifold.cpp:39-52`),
and `VortexCore` files its dimensions with `makeCell` and a rank link without registering them there
(`V/vortex_core.cpp:22-34`), so it would miss them.

*A store must have a rank to supply.* `promote` files a dimension on the `d.dims` rank only when the
destination's `home` and `d.dims` predate the promotion (`Z/arena_manifold.cpp:3771-3780`), and a
bare `Store` makes its first two cells `home` and `d.dims` by fiat (`X/store.cpp:292-306`). So
`exportModuleToStore` and `exportStandardLibraryToStore` call `Store::sliceGenesis` on a destination
with no home before they promote, and pass the arena's dimension rank as `carriedDimensions`, as
`exportProgram` does (`U/vortex_host.cpp:708-715`), so every dimension a module uses, an
operand-only one included, is filed. A store with no `d.dims` rank, or whose rank lacks a dimension
that a link names, is `Malformed{MalformedPackage}`: the owner's pre-production ruling refuses an
old genesis-less library file, and no reader for it is kept (§2.4). Of the test sites that build a
library store, one (`tests/xuzz/vortex_stdlib_test.cpp:755`, a direct `promote` into a bare `Store`)
must seed it. Line `:810` and `tests/xuzz/cell_text_h5_test.cpp:154` already call `sliceGenesis`,
and `:722-728` goes through the exporter, which now seeds.

`finish` imports `S_copy` straight from the compiler's own arena with `importCells`, as
`instantiate` does for an image, and writes the module cells in `context`'s arena. A dimension of
the compiler's core, base or arena, maps to `context`'s own by name, and text is copied as text
through the source's reader into `context`'s scratch, so the id recomputed in `context` equals the
id the compiler's walk computed. A cell whose text the source's reader cannot read is
`Malformed{MalformedPackage}`. No scratch store, caller scroll, genesis, or `promote` is involved. A
scratch store would hand `promote` the compiler's base dimension cells, which it maps to themselves
(`Z/arena_manifold.cpp:3421-3425`) and writes as links along numbers the scratch store does not have
(the hazard that `:3316-3326` names), and `VortexCore` takes each dimension from the base when the
base has one (`V/vortex_core.cpp:25,131-132`), as `apps/vagent/main.cpp:127-140` arranges. Extending
`promote` to re-find base dimensions by name would give the same result with more register surface
and is not proposed (§18). `exportModuleToStore` keeps the bounded promote and the vouch list as its
own road.

**The instance image.** `instantiate` calls `importCells` straight from where the generation lives,
the base `Manifold` with `ContextBase::reader` or this arena, with no promote and no scratch store;
it is the one arena-to-arena copy in the design (a held closure crosses arenas only as a closure
image, `V/held_closure.hpp`). Its `order` is `S_img`, the closure of the module's image-class
exports: the partial walk of §6.4 started from those symbols only, plus the module cell. The
importer skips `d.symbols` links here, and `instantiate` relinks the image's symbols onto its module
cell in rank order. VAgent's graft and learn do not use that rank: they rewrite the image's copy of
the module's declaration table, a payload root reached from the Initializer export (§11.3). A
reference to the source `home` maps to the context's `home`. The import mints `|S_img| + 1` cells
and interns their text under the limits `instantiate` arms (§7.8), so an image that does not fit is
`Failed{Budget}` with `BudgetDetail{Cells}` (or `ScratchBytes`), and every image and initializer of
a closure shares one allowance. `S_img` is computed once per generation and cached in the
generation's registry record (for a base-resident generation, in the `Runtime`'s per-base entry of
§6.4), which is sound because a generation's cells are immutable while the rule below holds.

*The id at `instantiate`: one rule.* §6.1, §6.4, and §7.10 point here. The digest walk of §6.4 and
the compare with `M +d.module.id` run at `instantiate` in exactly these cases:

1. **A generation built or imported in this context.** Its cells are the context's own, so host C++
   could have written them outside any call. The full walk runs on every `instantiate`, reads
   through the context's arena, and a difference is `IdentityMismatch` with nothing built.
1. **A base-resident generation.** No walk. The base is read-only and its id was verified when the
   module reached it, and a context changes a base cell only by shadowing it. If `shadowOrder()`
   holds a base cell, `instantiate` makes sure the per-base ranges exist (building them if this is
   their first use, §6.4), tests each shadow against the generation's range, and runs the walk of
   case 1 only if a shadow lies in `S`: the range less `M` and its header and manifest rows, which
   the walk copies without numbering. A shadow of `M` itself, which `publish` makes when a later
   module is linked after it, changes no hashed byte. An empty `shadowOrder()` needs no range.
1. **An installer module.** No walk and no compare. Its ids are constants of the installer
   generation (§7.10), and it has no range.

The exporter and the packager run the same walk at export (§6.4). §7.10 prices the walk per instance
and U-Q19 gates it.

**Price and fallback of PR-7** are in §14. Promoting only from a staging root that is not yet on
`d.stdlib` would make a published module unexportable and is not proposed.

A link whose endpoint is an absent cell follows the owner's G9 part 2 ruling of 2026-12-10, which
the owner kept on 2026-12-13 (U-Q10): an absent slot persists as a valueless cell plus a `d.absent`
marker, an absent query result promotes to no cell and no link, and any other link to an absent cell
is refused by name. This design relies on that rule and defines no link encoding.

The destination receives a complete generation or nothing, and store metadata (the edition record,
`home`) does not leak by reachability. An unmarked `OpHandle` in a published value arrives as a
`ForeignOpHandle` (`V/mesh_value.cpp:515-534`), but a module closure is never carried as a published
value, so the two rules never meet. Cross-store references use a `StoreModuleLocator` holding
store/publication identity and the exact `ModuleId`: a read-only mounted module can stay in its
verified store, and a writable destination receives a promoted copy. The promotion bound is a
setting (§7.8) in place of the literals 100000 and 200000 at `V/vortex_stdlib.cpp:3566,3588`.
`exportProgram` and `exportModuleToStore` become callers of this one primitive, and VAgent's two
lineage promotes follow in OAF-16, since their roots are not modules (§11.3). If the owner declines
PR-7, the claim weakens to "one typed vouch interface, three callers".

### 6.10 Mesh loading

Mesh artifact `version:1` is a flat sealed graph: four keys `cells`, `instructions`, `entry`,
`outputs` inside a four-key envelope, and the decoder refuses any other key count
(`V/mesh_evaluator.cpp:90-93,299-319,687-695`). It has no manifest, dependency, service, or
extension field and it refuses frame and closure opcodes. This design does not change it.

- **Sender.** Inline templates and dependencies are flattened before sealing. Identity, ABI, and
  service checks run on the sender and again when a source-mesh job or actor lineage is admitted.
- **`programRef` is adapter-defined.** The wire carries it as an opaque string of at most 4096 bytes
  (`X/identity/actor_wire.cpp:78`), and each admission adapter decides what it means. The job path
  (`MeshHost`) writes `encodeJob(job)` into it and `accept` decodes it with `decodeJob`, requiring
  `requestId == jobHash(job)` (`V/mesh_host.cpp:32-43,377-384`). An `ImmutableJob` names its program
  by a torrent `InfoHash` plus a `Frontend` and has no field for a module identity
  (`V/mesh_jobs.hpp:18-25`), so a `ModuleId` placed there would fail `decodeJob`. The VAgent runner
  writes `"vagent:" + path` (`apps/vagent/main.cpp:249`). This design changes none of those wire
  forms. The job path keeps shipping a flattened artifact, so its closure is pinned by the artifact
  hash and no module identity is on the job wire.
- **Module-backed actors.** A module-backed actor's own adapter writes the root `ModuleId` hex into
  `ActorGrant::programRef` (`V/mesh_actor.hpp:60-74`). `ModuleId` commits to exact dependency ids,
  so that pins the closure. The actor runtime only compares `programRef` for equality
  (`V/mesh_actor.cpp:163,265-266,323-324`), which is why an adapter-defined meaning is enough. The
  VAgent runner adopts this form under OAF-16.
- **Source routes.** Source-mesh routes compile in the worker and use the same loader and service
  installation. The core evaluates only the `Vortex` tag; each other tag runs through a
  `SourceFrontend` that the host installs in the worker's `SourceRoutes`
  (`JobWorkerOptions::sources`), and a tag with no route is refused by name (OAF-6).
  `Frontend::Vquery` is not permission to skip the contract executor, and `Frontend::Vpl` is not
  permission to skip view dependencies.
- **Resume.** Resume looks the `ModuleId` up in the receiving runtime's published set and returns
  `MissingModule` if absent. It never means "latest".
- **A closure artifact is a separate decision.** A wire format that carries a manifest and
  dependencies would be a new artifact kind with its own version, size bounds, and decoder, listed
  as an approved wire change. This design does not require one (U-Q3, deferred as OAF-22).

Portable values in a mesh message are scalars, text, published references, `ModuleId`s, and frontend
sealed records. Raw `CellRef`s, ephemeral refs, live streams, and local handles are invalid on the
wire.

## 7. Public VM–frontend ABI (required core tier)

Everything in this section is the REQUIRED CORE tier: what the current frontends need now. The
reserved extension tier (§17) is named but not specified here. Where this section uses a type not
defined in it, the type is declared elsewhere with a citation or in the type index at the end of the
section.

### 7.1 Boundary and source compatibility

The ABI is two C++23 headers in `V/`, plus three small headers they share:

- `module_abi.hpp` is the **consumer** surface: `Runtime`, `Context`, handles, values, faults. It
  names no `ArenaManifold`, `VortexVM`, `VortexCore`, `CellRef`, `DimRef`, `CompactOpNode`, `Store`,
  or implementation vtable. It includes only `fault_kind.hpp`, `predicate_key.hpp`,
  `runtime_limits.hpp` (OAF-11a), and the standard library.
- `module_builder.hpp` is the **producer** surface: `ModuleBuilder`, `adopt`, and `imageModule`. A
  compiler holds cells in its own in-process `VortexCore`, so this header does name `CellRef`. It is
  the one place a `CellRef` crosses into the ABI, as an argument to `ModuleBuilder::addDefinition`
  or `adopt`, and as the result of `imageModule`. It may include `vortex_core.hpp`; `module_abi.hpp`
  may not.
- `fault_kind.hpp` holds `FaultKind`, `ContractViolationKind`, and `BudgetDimension`. The first two
  move out of `vortex_core.hpp` (`V/vortex_core.hpp:247-266`) with no other change, because they
  share a header with `ExecutionResult`, which pulls in the arena (`:30-33,270-336`), and the
  consumer header could not name `Fault::kind` without it (PR-13). `vortex_core.hpp` includes it, so
  existing users see the same names. `predicate_key.hpp` holds `PredicateKey` and its hash, moved
  out of `V/logic_compile.hpp:65-76` (PR-18).
- `runtime_limits.hpp` holds `RuntimeLimits`, the defaults of the fourteen §7.8 settings, with no
  include but the standard library (OAF-11a).

It is a **source ABI**: a frontend and runtime built from the same headers share layout and
behavior. There is no promise that a binary built against one revision loads into another. Frontends
may still include internal Vortex headers during migration; OAF-15 to OAF-17 each remove the
internal includes their frontend no longer needs, and OAF-10's boundary test fails on any that
remain.

The API is exception-free at the boundary. A caught C++ exception becomes `FaultKind::Internal`.
Allocation failure inside an ABI call becomes `OutOfMemory` where the ABI controls the allocation
and terminates otherwise; public aggregates use `std::string` and `std::vector`, and this document
does not claim that `noexcept` makes them non-throwing. A runtime allocator interface is reserved
(§17).

The producer surface, in full:

```cpp
// module_builder.hpp. The only header that names CellRef.
namespace zigzag::vortex::abi {
struct ImportBinding { ExportKey remote; std::optional<std::string> localAlias; };
struct ServiceRequirement { std::string service; std::uint32_t minVersion; bool required; };
struct ProvidedService { std::string service; std::uint32_t version; };
// Runs on each new context's VM after its WorkerContext is built and before its cursor pool is
// spawned (§7.14), and returns the services it installed (§7.9); MissingService is decided on that
// list. The composition root installs the executors here. It runs on worker threads concurrently,
// so it must be reentrant. The mesh runtime files take the same type (§7.9).
using VmSetup = std::function<std::vector<ProvidedService>(zigzag::vortex::VortexVM &)>;
struct ContextBase {
  const zigzag::Manifold *manifold;
  const xanadu::SpanReader *reader;
  VmSetup setup;
};

class ModuleBuilder {
public:
  // `source` is the compiler's own core: `finish` imports the declared roots' closure out of its arena.
  static Result<ModuleBuilder> create(zigzag::vortex::VortexCore &source, ModulePath path,
                                      std::string versionLabel) noexcept;
  Result<DefinitionRef> addDefinition(zigzag::CellRef entry) noexcept;
  Result<void> addOp(zigzag::CellRef instruction) noexcept;  // the op enumeration (§6.2)
  Result<void> addDependency(const ModuleId &, std::span<const ImportBinding>) noexcept;
  Result<void> addService(const ServiceRequirement &) noexcept;
  Result<void> addExtension(std::string id, bool required) noexcept;
  Result<void> addPayload(const PayloadBlock &) noexcept;     // a module-level block (§6.2; OAF-34)
  Result<void> addExport(const Export &) noexcept;           // refuses a duplicate key
  // Imports that closure into `context`'s own arena with `importCells` (§6.9), with no promote and
  // no scratch store; refused with OpenScope while a scope or stream is open.
  Result<ModuleHandle> finish(Context &context, const LinkOptions &) noexcept;
};

// Registry-only: records (cell, epochOfCell) for a cell that already exists in `context`'s arena (a
// program running there minted it; no other arena reaches a context), mints no cell, and so is
// legal at any time. The handle goes Stale if a release truncates it; a collection renumbers it.
Result<CellHandle> adopt(Context &context, zigzag::CellRef) noexcept;

// Registry-only: the module cell of an instance's image (§6.9), valid until the next collection. A
// frontend that registers its own state against an image starts here (VAgent, §11.3).
Result<zigzag::CellRef> imageModule(Context &context, InstanceHandle) noexcept;
} // namespace zigzag::vortex::abi
```

The compiler-side entry for inline templates, `expandTemplate`, exists only if the conditional
extraction lands. It is declared in `vortex-vql-scalar-extraction.md` (§4), and the core producer
surface has none.

### 7.2 Runtime, contexts, and handles

A module, its symbols, and its instances are cells of one arena, and an arena has exactly one base
(`WorkerContext(const Manifold *base, ...)`, `V/worker_context.hpp:58-60`; every creation site
passes one base). Publication is a link on that arena's `d.stdlib` rank, and a verified artifact
read from a package is a store, which is a different base. So the ABI puts every operation that
touches cells on the `Context`, and leaves the `Runtime` as the factory and the owner of limits. A
handle names a registry entry of the context that issued it.

```cpp
namespace zigzag::vortex::abi {

template <class T> using Result = std::expected<T, Fault>; // Fault: §7.7

// Handle: a slot index and a generation, never an address or a cell number.
template <class Tag> class OpaqueHandle {
  std::uint64_t bits_;
  constexpr explicit OpaqueHandle(std::uint64_t bits) noexcept : bits_(bits) {}
  friend class Context;
public:
  OpaqueHandle() = delete; // absence is std::optional<OpaqueHandle>
  friend auto operator<=>(const OpaqueHandle &, const OpaqueHandle &) = default;
  friend struct std::hash<OpaqueHandle>; // ordering has no meaning; for map keys
};
using ModuleHandle    = OpaqueHandle<struct ModuleTag>;
using ModuleSetHandle = OpaqueHandle<struct ModuleSetTag>;
using SymbolHandle    = OpaqueHandle<struct SymbolTag>;
using InstanceHandle  = OpaqueHandle<struct InstanceTag>;
using CallableHandle  = OpaqueHandle<struct CallableTag>;
using StreamHandle    = OpaqueHandle<struct StreamTag>;
using ViewHandle      = OpaqueHandle<struct ViewTag>;
using CellHandle      = OpaqueHandle<struct CellTag>;

struct AbiVersion { std::uint32_t major; std::uint32_t minor; };
inline constexpr AbiVersion kAbiVersion{1, 0};

struct RuntimeOptions {
  RuntimeLimits limits; // §7.8: read from system://settings by the host
};
struct ContextBase;   // module_builder.hpp: a Manifold, its SpanReader, and a setup hook
struct ContextOptions { const ContextBase *base{nullptr}; }; // one base, fixed for the context

class Runtime {
public:
  static Result<std::unique_ptr<Runtime>> create(const RuntimeOptions &) noexcept;
  // Builds the WorkerContext, runs `ContextBase::setup` on its VM, spawns the cursor pool, and
  // closes the base region, all before any mark exists (§7.14).
  Result<std::unique_ptr<Context>> createContext(const ContextOptions &) noexcept;
  const RuntimeLimits &limits() const noexcept;
  // Marks an extension implemented (§17, OAF-34); a module requiring another one is `Unsupported`.
  // Nothing is enabled by default. Chains; both are called before contexts are created.
  Runtime *enableExtension(std::string id);
  bool hasExtension(std::string_view id) const noexcept;
  // ext.targets (OAF-37): implements one execution target; also turns the extension on.
  // `enableExtension("ext.targets")` instead adds the two built-in targets.
  Runtime *enableTarget(TargetInfo target);
  bool hasTarget(std::string_view id) const noexcept;

  Runtime(const Runtime &) = delete;
  Runtime &operator=(const Runtime &) = delete;
};
```

`ModuleId` and `SymbolRef` are defined in §6.1. The option structs:

```cpp
struct PublishOptions { bool replaceExistingPath{false}; };
struct PublishResult { ModuleSetHandle set; bool oldGenerationCollected{false}; }; // §6.7, §7.14
struct InstanceOptions { BudgetLimit budget; };                 // bounds the initializers (§6.7)
struct LinkOptions { std::optional<ModuleSetHandle> against; }; // dependencies resolve here
struct PackageView {   // §6.8: the bytes, the host's directory for the store, the host's trust
  std::span<const std::uint8_t> bytes; std::filesystem::path directory;
  std::optional<std::string> expectedMasterFingerprint;
  std::optional<std::array<std::uint8_t, 32>> masterPublicKey; std::string passphrase;
};
using ModulePath = std::string;                                 // §6.1
enum class ScopeEnd : std::uint8_t { Commit, Rollback };        // §7.5

enum class CollectionDecline : std::uint8_t { LinkedFromOlderCell, Unmovable };      // §7.14
struct RetentionInfo {  // always available, so a host can see a bound failing and recycle
  std::uint32_t cells, pinned, regions, trigger; std::uint64_t collections, declines;
  std::optional<CollectionDecline> lastDecline;
};

// Move-only owner of one LIFO scope entry (§7.5). The destructor calls end(ScopeEnd::Commit), and
// end(ScopeEnd::Rollback) when Commit is refused with CommitAboveStream; code that must see a
// failure calls end() itself.
class CallScope {
public:
  CallScope(CallScope &&) noexcept;
  CallScope &operator=(CallScope &&) noexcept;
  ~CallScope();
  // Commit above an open stream is Refused{CommitAboveStream} before any entry is touched, and the
  // scope stays open. Otherwise ends every entry above it first (§7.5 rule 3).
  Result<void> end(ScopeEnd how = ScopeEnd::Commit) noexcept;
  CallScope(const CallScope &) = delete;
};

class Context {
public:
  // -- modules: every cell they touch is in this context's arena -------------------------------
  // Verifies the package and imports its module into this arena by the one import path of §6.9.
  Result<ModuleHandle> verifyAndLink(const PackageView &, const LinkOptions &) noexcept;
  // With replaceExistingPath the `base` handle is consumed (§6.7).
  Result<PublishResult> publish(std::optional<ModuleSetHandle> base,
                                std::span<const ModuleHandle> modules,
                                const PublishOptions &) noexcept;
  // One plain unlink (§6.7). Returns the snapshot without the module; older snapshots are
  // untouched. DependentsLive while a live published module names `module` as a dependency.
  Result<ModuleSetHandle> retire(ModuleSetHandle base, const ModuleId &module) noexcept;
  Result<ModuleSetHandle> moduleSet() const noexcept;
  RetentionInfo retention() const noexcept;                  // registry-only; §7.14
  Result<void> useModuleSet(ModuleSetHandle) noexcept;       // §7.12
  Result<ModuleId> lookup(ModuleSetHandle, const ModulePath &) const noexcept;
  Result<SymbolHandle> resolve(ModuleSetHandle, const SymbolRef &) noexcept;
  // Path form: looks the path up, then resolves the key. No string is split.
  Result<SymbolHandle> resolve(ModuleSetHandle, const ModulePath &, const ExportKey &) noexcept;
  Result<ExportInfo> describe(ModuleSetHandle, const SymbolRef &) const noexcept;
  Result<ModuleInfo> inspect(ModuleHandle) const noexcept;

  // -- instances ---------------------------------------------------------------------------------
  Result<InstanceHandle> instantiate(ModuleSetHandle, const ModuleId &,
                                     const InstanceOptions &) noexcept;  // images, initializers (§6.7)
  // Registry-only: a non-owning handle for a member of the root's dependency closure (§6.7).
  Result<InstanceHandle> dependencyInstance(InstanceHandle root, const ModuleId &) noexcept;
  Result<void> drain(InstanceHandle) noexcept;
  Result<void> unload(InstanceHandle) noexcept;

  // -- scopes and calls (§7.5, §7.6) --------------------------------------------------------------
  [[nodiscard]] Result<CallScope> beginScope(const ScopeOptions &) noexcept;
  // Registry-only: mints no cell, so legal at any time. Routine, HostRoutine, Fragment, Generator.
  // InvalidHandle if the instance was not instantiated from the symbol's module.
  Result<CallableHandle> bind(SymbolHandle, InstanceHandle) noexcept;
  [[nodiscard]] Invocation invoke(CallScope &, const CallRequest &) noexcept;
  [[nodiscard]] Invocation run(CallScope &, const RunRequest &) noexcept;   // GraphEntry
  Result<OwnedValue> readExport(CallScope &, SymbolHandle, InstanceHandle) noexcept; // Data, View: a value or a copy, §7.3
  [[nodiscard]] Result<StreamHandle> query(CallScope &, const QueryRequest &) noexcept; // PredicateSet
  Result<CallableHandle> createCallable(CallScope &, SymbolHandle closureTemplate,
                                        InstanceHandle, std::span<const Value> captures) noexcept;
  [[nodiscard]] StreamPull pull(StreamHandle, const PullOptions &) noexcept;
  [[nodiscard]] Result<void> close(StreamHandle, CloseMode) noexcept; // runs no write scan (§6.4)

  // -- values ------------------------------------------------------------------------------------
  Result<CellHandle> makeScalar(CallScope &, const Value &) noexcept;  // valid until scope end
  Result<CellHandle> makeScalar(const Value &) noexcept;     // OpenScope while a scope is open
  Result<OwnedValue> read(CellHandle) noexcept;      // text is copied out; a compound term or unbound variable refuses
  // Registry-only: mints no cell. Renders a term cell as Prolog text, as VortexStdLib::renderTerm
  // does (V/vortex_stdlib.hpp:328). A cyclic term is Refused{CyclicTerm}.
  Result<std::string> renderTerm(CellHandle) const noexcept;
  Result<OwnedValue> copyValue(const Value &) noexcept;

  // Releases any handle this context issued. A StreamHandle is closed with CloseMode::Abandon, so
  // it follows the innermost rule of §7.5 (a non-stream handle is released at any time).
  template <class H> Result<void> release(H handle) noexcept;

  Context(const Context &) = delete;
  Context &operator=(const Context &) = delete;
};

} // namespace zigzag::vortex::abi
```

An operation validates the tag, context, generation, and epoch witness (§7.4). A handle from another
context is `InvalidHandle`; a reused slot or a failed witness is `Stale`. `verifyAndLink` imports
the module's cells into this context's arena, so a second context over a different base imports its
own copy; both copies have one `ModuleId`. Operations that mint cells (`verifyAndLink`, `publish`,
`retire`, `instantiate`, `ModuleBuilder::finish`, the context-level `makeScalar`) return
`FaultKind::OpenScope` while any scope or stream is open (§7.5).

**Release.** Every handle kind is released by `Context::release`, which may be called only from the
context's own thread (§7.10). A double release is `InvalidHandle` and never a crash. `maxHandles`
(§7.8) bounds each context's table and release frees the slot, so a long-running host does not
exhaust it; the conformance suite runs 10,000 publish, instantiate, and unload cycles and checks
that the table does not grow (§16).

`ModuleSetHandle` is an immutable snapshot (§6.7). `instantiate` binds an instance to the exact
generation in that snapshot, instantiates its dependency closure in topological order, and runs each
initializer once per root instance, atomically (§6.7). A later `publish` or `retire` cannot rewrite
the snapshot.

`Context::pull` and `Context::close` take the stream alone because a stream is its own LIFO entry
(§7.5). `run` runs a `GraphEntry`, `readExport` reads `Data` and `View` exports, and `query` opens a
logic stream for a `PredicateSet`; each symbol kind of §6.6 has exactly one entry point.

### 7.3 Values, references, absence, and scalars

The ABI value is a projection of the existing `CellValue` (`V/vortex_core.hpp:56`: string, double,
Int64, bool, `CellReference`, `Absent`) and adds the three runtime-object handles. It is not a new
value model.

```cpp
enum class ValueClass : std::uint8_t { // one numbering, shared with the ScalarKind opcode (§12)
  Absent, Int64, Double, Bool, Text, Reference, Stream, Callable, View
};
struct Absent {};
// Non-owning, and only ever an input: valid for the call it is passed to. Nothing the ABI returns
// is a TextRef; results and `read` are OwnedValues with the text copied out.
struct TextRef { std::string_view utf8; };
struct Reference { CellHandle target; };          // a cell as a reference, never as an Int64
using Value = std::variant<Absent, std::int64_t, double, bool, TextRef, Reference,
                           StreamHandle, CallableHandle, ViewHandle>;
// static_assert: Value::index() == static_cast<size_t>(ValueClass).

class OwnedValue { // text copied into owned storage; handles released on destruction
public:
  OwnedValue(OwnedValue &&) noexcept;
  OwnedValue &operator=(OwnedValue &&) noexcept;
  ~OwnedValue();
  const Value &view() const noexcept;
  Result<OwnedValue> copyFor(Context &target) const noexcept; // rules below
private:
  struct Storage;
  std::unique_ptr<Storage> storage_;
};
```

Rules:

- `Absent` means no value. `false`, zero, empty text, and an empty stream are not `Absent`. A
  `Reference` always has a target. A read that finds nothing, including a reference to a released
  cell, is `Absent` (`V/opcode_kind.hpp:375-382`: `IsAbsent` tests the slot's kind, never its
  content), never a null `CellHandle` and never an Int64 `0`.
- There is no bytes value. Cell content is text or a typed scalar (`X/ops.hpp:154-163`); a frontend
  that carries arbitrary bytes encodes them as text it defines.
- Scalar rules are `X/scalar.hpp`'s: bits canonicalize every NaN to `canonicalQuietNaN` and `-0.0`
  to `+0.0`, a signalling NaN is refused at the API boundary (`X/scalar.hpp:43-60`), and
  text-to-number inference is bounded by `maxInferredScalarTextBytes` (`X/scalar.hpp:91`). The ABI
  repeats none of these numbers.
- Typed bits, not display text, decide equality. `canonicalText` is a primitive (§12), not an
  implicit coercion.
- Runtime-object roots (closures, streams) are cells carrying the `d.runtime-object` claim edge;
  text alone never claims one (`Z/query_scalar.hpp:36-62`, `classifyRuntimeObjectRoot`). The
  conversion rejects an unclaimed look-alike.
- **A `Reference` outlives nothing.** A `Reference` in a call result names a cell the scope minted
  or read, and it is valid only while that scope is open. A `Reference` in a stream `Item` is valid
  until the next `pull` or `close` of a backtracking stream (a `Generator` over a `WingRoutine`, or
  a logic query), because a `pull` backtracks into the generator and truncates the cells minted
  since (§7.5). From a materialized stream (a `FrameRoutine` or `GraphEntry` result), whose `pull`
  truncates nothing, it is valid until `close`. A `Reference` returned by `read` is valid for as
  long as the `CellHandle` it was read from (§7.4). To keep a value longer, read it into an
  `OwnedValue` scalar or text first, and use `renderTerm` for a term. No operation retains a cell
  past its scope.
- **No alias into the module.** `readExport` of a `Data` or `View` export returns a scalar or text
  by value and copies a cell tree into the call's range as activation cells (the partial walk of
  §6.4 from the export's entry, each reference cell re-aimed at its copy), so a host never holds a
  `Reference` to a cell of `S`. The walk stops at the symbol boundary of §6.4, so it copies the tree
  and none of the sibling exports. A `View` export returns a `ViewHandle` over the copy. The copy is
  `O(tree)` per read, charged to the enclosing scope's budget (`readExport` has no `BudgetLimit` of
  its own). A frontend that needs read-only sharing of a large table reads it from a `FrameRoutine`;
  a VPL view, whose only export is a `View` (§11.2), has no such escape (§9.5). A `Reference` that a
  frame returns or a host passes back is not checked here: the write scan refuses a write through it
  (§6.4).
- **Terms.** A term root is a cell whose value is the functor text and whose arguments hang off
  `d.grab` and `d.step` (`Vlog::makeTerm`, `Z/vlog.cpp:70-75`; `argumentsOf`, `:171-185`), so `read`
  of `foo(1, 2)` could only return the text of `foo`. `read` answers a leaf only: a text, number,
  boolean, or reference cell. A cell that has arguments is `Refused{WrongValueClass}` (a reference
  to an op cell has `+d.grab` wings too and is refused the same way), and an unbound variable
  (`VortexStdLib::isVar`, `V/vortex_stdlib.hpp:321`) is `Refused{UnboundVariable}`, never its
  functor text and never empty text, which would read as the atom `''`. `renderTerm` renders any of
  them, and an unbound variable by the name it gives it, which is what Vprolog's `solve` prints
  (`V/logic_compile_core.cpp:952-975`). Its in-tree body recurses on every argument
  (`V/vortex_stdlib.cpp:2796-2889`), so PR-18 makes it iterative and the call's scratch budget
  bounds its output, and the `#<n>` it prints for a cell-valued term is display text, not stable
  across a collection.

**The conversion.** One function pair, `toCellValue` and `fromCellValue`, is the only place `Value`
and `CellValue` meet. `CellReference{CellRef}` maps to `Reference{CellHandle}`; `Absent` to
`Absent`. Three round-trip tests per alternative are part of OAF-11. VQL's `Any`, VPL values, VAgent
values, and Vlog terms lower through it. It never maps a `CellRef` to an Int64.

**`copyFor`.** A value copied into another context follows this table:

| Alternative                      | Result in the target context                                                                                                                                                                                                                                           |
| -------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Scalar, text, `Absent`           | Copied by value.                                                                                                                                                                                                                                                       |
| `Reference`                      | `NonPortable` if either the source or the target arena holds its own copy of the cell (`ArenaManifold::holdsOwn`, `Z/arena_manifold.hpp:761`: a shadowed base cell or an arena-born cell). Otherwise allowed only when both contexts came from the same `ContextBase`. |
| `StreamHandle`, `CallableHandle` | `InvalidHandle` (a handle never crosses contexts).                                                                                                                                                                                                                     |
| `ViewHandle`                     | `NonPortable` in ABI 1.0.                                                                                                                                                                                                                                              |

The shadowed case matters in both directions. A base cell one context has shadowed keeps the base's
`CellRef` but has different content there (`Z/arena_manifold.hpp:36-45`), so copying that reference
to another context would silently change meaning (the existing refusal is
`V/mesh_value.cpp:137-150`). A target that has shadowed the cell reads the overlay under the same
`CellRef`, so the rule applies to it too.

### 7.4 Handle realization, epochs, lifetimes, and retention

Each handle kind names an existing structure; the ABI adds no second representation.

| Handle                        | Names                                                                                                                                                                                                                     | Valid until                                                                                                                                                               |
| ----------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `CellHandle`                  | A cell number plus the cell's epoch witness, `ArenaManifold::epochOfCell` (`Z/arena_manifold.hpp:1077`).                                                                                                                  | The end of the scope that produced it; a stream `Item` reference: the next `pull` or `close`; `adopt` and context-level `makeScalar`: until released or the witness fails |
| `CallableHandle`              | `bind`: a (symbol, instance) pair in the registry, with no cell. `createCallable`: a closure value that `CreateClosure` mints in its scope's cell range (`V/vortex_closures.cpp:849`); there is no parallel closure type. | `bind`: the instance's unload. `createCallable`: the end of its scope                                                                                                     |
| `StreamHandle`                | A registered cursor and the choice-stack depth at which it opened (§7.5).                                                                                                                                                 | `close`, or the end of the scope it sits above                                                                                                                            |
| `ViewHandle`                  | A view or shape cell tree (`V/view_cells.hpp`).                                                                                                                                                                           | The end of the scope that produced it                                                                                                                                     |
| Module, set, symbol, instance | Registry entries of one context; not cells. An instance records `(cell, epochOfCell)` for its root cells.                                                                                                                 | Released, or `unload` for an instance                                                                                                                                     |

**Epoch rule.** An epoch is per cell, not per arena. A `CellHandle` records
`(cell, epochOfCell(cell))` when created and is valid exactly while `ArenaManifold::witnessHolds`
holds (`Z/arena_manifold.hpp:1124-1127`). A cell's epoch advances when a truncating `release()`
drops it (`Z/arena_manifold.cpp:2802-2807`), when `reclaim()` renumbers it (`:3079-3082`), and when
`hydratePrefix()` or arena assignment replaces cells (`:4150-4151`). `compact()` "moves runs, never
cells" and changes no epoch (`Z/arena_manifold.hpp:1047-1056`). `ArenaManifold::Freshness` has five
outcomes, and two of them, `Unrecorded` and `NotANumber`, describe the witness box of a holder's
integer reference, which a handle does not have. A handle check therefore reports three: `Fresh`,
`NoCell` (no `epochOfCell`), and `Released` (the epoch differs). The ABI defines no second outcome
set. The base-cell rule stays the single arena-owned witness: a base cell is always fresh.

**Scope-bound handles.** At the end of a scope the registry drops every handle the scope produced,
so each reads `Stale` afterwards, and it does so whether or not the arena truncated the cells. A
`Rollback` end truncates them; a `Commit` end keeps the cells as garbage that `reclaim` collects
(§7.14). At `close`, and at each `pull` of a backtracking stream, it likewise drops the reference
handles of the previous `Item`. The rule is the registry's, not the arena's, so a result handle
never aliases a reused cell number.

**Roots.** The handle registry holds cell numbers as integers, so a collection renumbers them.
Section 7.14 says which registry cells are roots, how the registry follows `Reclaimed::moved`, and
what a collection cannot move. A handle never survives a collection by accident: its witness is
taken again from the cell's new epoch. `compact()` and `reclaim()` are refused while any mark is
outstanding, which includes every open scope and stream (§7.5).

### 7.5 Scopes and streams are strictly LIFO

The VM has one arena mark stack, one choice stack, and single-owner cursors. These rules follow from
them; they are not choices.

- Arena marks are a stack. `release()` and `discard()` are "refused unless the mark is the innermost
  outstanding one", and a refused release only logs (`Z/arena_manifold.hpp:1033-1046`, `:314-317`).
  `compact()` and `reclaim()` are refused while any mark is outstanding
  (`Z/arena_manifold.hpp:1150-1190`).
- The VM keeps one `choiceStack_` for every cursor (`V/vortex_vm.hpp:1058`). `backtrack(cursor)`
  stops, returning `false`, at the first choice point owned by a different cursor
  (`V/vortex_vm.cpp:2153-2161`). Pulling stream A after stream B pushed its own choice points would
  therefore report A exhausted: a false `End`.
- `stepImpl` refuses a second guarded cursor and a second active stream cursor
  (`V/vortex_vm.cpp:4715,4806`).
- One cursor owns the VM's stream tables (`streamCursor_`). `requireStreamCursor` lets a second
  cursor take them only while no choice point exists, and wipes four of the tables when it does
  (`V/vortex_streams.cpp:32-54`). A call that is a LIFO entry deeper always sits above a choice
  point, so under that rule it could never start. PR-24 (OAF-29) replaces it for the context's
  entries: rule 8.

**Rule.** A `Context` holds its open scopes and streams as one LIFO stack. Each entry records
`choiceDepth()` and the arena mark it opened under, and uses one cursor of the context's pool.

1. **Targets.** `pull`, `close`, `invoke`, `run`, `query`, `makeScalar(CallScope &, ...)`,
   `createCallable`, `readExport`, and `release` of a `StreamHandle` act only on the innermost
   entry. Any other target, including a scope that has an entry above it, returns
   `FaultKind::NotInnermost` before the VM is touched. `beginScope` is always legal and pushes a new
   entry, even above a stream. `end` unwinds instead (rule 3). Rule 5 lists the operations that take
   no target.
1. **One owner at a time, one sentinel per call.** A `CallScope` owns exactly one entry, its own;
   its choice point is the target of a `Rollback` end. A stream owns exactly one entry, its own,
   held in the registry under its `StreamHandle`. Each call (`invoke`, `run`, `query`) pushes its
   own sentinel choice point on the pooled cursor of the next depth, as `goalProduce` does
   (`pushChoicePoint(cursor, goalSentinelOp())`, `V/vortex_stdlib.cpp:2467`). That choice point,
   with its arena mark and choice depth, is the call entry, and it sits above the scope's, so a
   `Fail` inside the call lands on the call's sentinel and never on the scope's. A return, once the
   write scan of §6.4 has passed, `cut`s to the call's base: writes stand, leftover alternatives are
   dropped, the call's mark is discarded. A failure or cancellation runs
   `while (choiceDepth() > base && backtrack(cursor))` and undoes only that call. So a failing call
   never consumes the scope's choice point and never rolls back an earlier call of the scope. A
   yield **transfers the call's entry to the stream**: the cursor, the mark, and every choice point
   the call left above its base become the stream's. The scope stays owned by its `CallScope` but is
   not innermost until the stream is closed. `close(Abandon)` backtracks to the call's base, undoing
   the generator's writes and keeping the scope's earlier ones. The loop open, pull to `End`, close,
   and open another in one scope is legal.
1. **Ending a scope unwinds.** `CallScope::end()` returns `std::expected<void, Fault>`. It ends
   every entry above the scope, innermost first: a stream is closed with `Abandon`, and a nested
   scope is rolled back whatever mode this end has, because its owner never committed it. Then
   `Commit` `cut`s to the scope's base (writes stand, the mark is discarded) and `Rollback`
   `backtrack`s to it (truncating every cell the scope minted and undoing its trailed writes). The
   registry drops the scope's handles (§7.4). A second `end()`, including on a scope an outer end
   already unwound, succeeds and does nothing. The destructor calls `end(Commit)`, and
   `end(Rollback)` when that is refused with `CommitAboveStream`, so an early return, an exception,
   or scopes destroyed in forward order poison nothing. The context is poisoned (every later call is
   `InvalidState`) only when an unwinding step itself fails, such as a refused `release` or a
   `backtrack` that stops short of the base, because the VM and the arena then disagree. That is an
   invariant violation, not a usage error. **A scope above an open stream ends only with
   `Rollback`.** Its choice point and mark lie above the stream's choice points, so a `Commit` would
   be undone by the stream's next backtrack: a `pull` of a backtracking stream, or `close(Abandon)`
   of any stream. `end(Commit)` there returns `Refused{CommitAboveStream}`, checked before any entry
   is touched, so a refusal changes nothing and the scope stays open. The destructor then ends it
   with `Rollback`, so the same scope text commits at the top of a context and rolls back inside a
   stream loop; code that must not depend on that calls `end` itself. A host that wants a routine's
   result per answer reads it into an `OwnedValue` before the nested scope ends. A host that wants
   the routine's effect closes the stream with `Commit` first and then makes the call.
1. **Stream states.** `Item` leaves the stream open. After `End`, `Failed`, or `Cancelled` the
   generator is finished and its choice points are unwound (a failed or cancelled pull rolls back to
   the call's base), but the entry stays on the stack. A further `pull` repeats the terminal
   outcome. `close` is required after every outcome, pops the entry, and succeeds once; a second
   `close` is `InvalidHandle`. A scope under an open stream cannot take a call, but a nested scope
   above the stream can, so "for each answer, call a routine" is: pull, `beginScope`, call, read the
   result, end the scope with `Rollback`, pull. When the stream and the routine are image-class
   exports of one instance the call is `Refused{ActivationOpen}` (§6.7): the open `Item` references
   name image cells that a second call would write. A dropped `Yielded` leaves the stream open until
   its scope ends and closes it (rule 3); `invoke`, `run`, `query`, `pull`, `beginScope`, and
   `close` are `[[nodiscard]]`.
1. **Minting while marks are open.** An arena allocates only at its top, so a cell minted under an
   open mark is truncated when the mark is released (`Z/arena_manifold.hpp:1033-1040`). The ABI
   therefore refuses with `FaultKind::OpenScope`, while the stack is non-empty, every operation that
   mints cells and is not tied to a scope: `verifyAndLink`, `publish`, `retire`, `instantiate`,
   `ModuleBuilder::finish`, and the context-level `makeScalar`. A handle must not survive a
   truncation, because an instance holding a truncated cell would alias whatever reused the number.
   Operations that mint cells for a scope take it and are innermost-only (rule 1), and their handles
   end with it. `bind`, `adopt`, `release` of a non-stream handle, `lookup`, `resolve`, `describe`,
   `inspect`, `read`, `copyValue`, `moduleSet`, `retention`, `drain`, `dependencyInstance`,
   `imageModule`, and `renderTerm` mint no cell and are legal at any time. `unload` mints none
   either and returns `OpenScope` while an entry is open. `useModuleSet` has the same condition as
   the minting group (§7.12).
1. Two streams that must interleave need two contexts (§7.10 prices one). A per-cursor mark and
   choice stack would lift the rule but rewrites `ChoicePoint`, `Mark` ordering, and the `compact()`
   refusal, a core change this document does not propose (U-Q2).
1. An open stream pins the arena: `compact()` and `reclaim()` stay refused until it is closed.
1. **Stream tables follow the stack (PR-24).** Every VQL port is a `Stream`, and so is any frame
   port a host calls with a `Stream` formal, so a call needs the VM's stream tables on its pooled
   cursor at whatever depth it runs. The tables are keyed by cells the call mints, so an inner
   entry's rows can sit beside an outer entry's; what must follow the stack is the owner, the one
   cursor `step()` lets run stream opcodes. `VortexVM::setStreamOwner(optional<CellRef>)` names it
   without touching a table, and refuses with the VM's "one active stream cursor at a time" text
   while the current owner, a different cursor, sits mid-graph. The context calls it with the call's
   cursor after the call's sentinel (and before any trampoline op runs), and with the innermost open
   stream entry's cursor, or none, at every end of an entry (`settleStreamOwner`): a call's end, a
   stream's `finishStream` and `close`, and a scope's end. A stream's owner is therefore the
   stream's cursor from its `invoke` to its `close`, and a nested entry's call borrows it and gives
   it back. Backtracking restores the owner with the other restored tables (`streamCursor` is one of
   them), and the explicit settle after each unwind makes the owner independent of which snapshot
   the unwind ended on. The outcome is that a call is legal in a scope above an open stream, in a
   nested scope, and under the choice points of a backtracking stream or query, with no copy and no
   wipe. The context no longer primes a cursor with a `StreamClear` op at creation and after each
   collection. The rule that remains is rule 6: two streams that must be pulled in turn still need
   two contexts (U-Q2), and the VM's one-owner refusal still stops any caller that bypasses the
   context (`requireStreamCursor`, unchanged).

**What a scope is.** A `CallScope` is a choice point pushed on the context's cursor for that depth
with a sentinel alternative op, the mechanism the goal drivers already use
(`V/vortex_stdlib.cpp:2460-2503`; `V/logic_compile.hpp:343-346`). A `ChoicePoint` snapshots the
arena mark and the VM tables a failed step does not restore by itself (§7.14; restored at
`V/vortex_vm.cpp:2162-2180`), and `step()` on failure only aborts mutation groups (`:4692`). So a
call's failure, cancellation, or budget exhaustion, and a `Rollback` end, `backtrack` to the base,
which restores the arena and those tables together. That is the loop the goal drivers use
(`V/vortex_stdlib.cpp:2474`), a rollback and not a retry, and it needs no VM change. Fuel spent in a
failed call stays spent ("failed work costs fuel", `Z/arena_manifold.hpp:707`). A `Commit` end
discards the snapshot, and the call-end steps of §7.14 forget what the call left in the VM tables.
Price: one `ChoicePoint` copy of about a dozen maps per scope and per call, linear in live table
entries, plus the trail's copy-on-write of each pre-existing cell a call writes (§6.4, §7.10). If
OAF-11's benchmark shows that too slow for per-call scopes, a `VortexVM::savepoint()` that snapshots
only touched tables is the alternative, as its own register entry (U-Q2).

**Barrier-0 cuts do not cross a scope.** `Cut` with barrier 0 pops every choice point on the VM
stack and discards each one's mark, whoever owns it (`V/vortex_vm.cpp:4652-4656`, `:2197-2253`). A
scope's choice point, a call's sentinel, and every outer stream's choice points are on that stack,
so such a cut inside an ABI call would destroy them and leave the context's LIFO records naming
depths and marks that no longer exist. Before OAF-3, Vicon's `until` emitted exactly that cut, with
no operand, and it was not harmless even at depth zero: it popped the choice point of an enclosing
`every`, so `every x := 1 to 3 do { ...; until ... }` stopped after its first value. Two rules close
it, and OAF-3 landed both:

- **Cut floor (PR-3).** The VM gains a cut floor, one `std::size_t`, and `cut(barrier)` clamps to
  `max(barrier, floor)` (`VortexVM::setCutFloor`, which chains, and `VortexVM::cutFloor`). The
  context sets the floor to the choice depth just above the innermost entry's sentinel when it
  enters a call and at every `pull`, restores the outer floor on exit, and lowers it around its own
  `cut(base)` and unwind loops. A cut inside a call cannot pop below the call's base, and a cut at
  the base, as `goalBoundedFirst` does (`vm_.cut(base)`), is unchanged. OAF-3 adds the field, the
  clamp, and the accessors; OAF-11 sets the floor at call entry and `pull`. The verify rule of
  PR-3's fallback is kept as well: `cutBarrierRefusal` (`V/program_export.hpp`) accepts a barrier
  that every writer in the program writes as a `ChoiceDepth` output, or as an `Add` or `Sub` of one
  with an integer constant, and refuses a literal or unwritten barrier by name. `exportProgram` runs
  it on every exported program, and the emitted-shape conformance test runs it on every frontend's
  Cuts, VQL's `depthOffset` (`X/vql/compile_contract.cpp:477-485`) and Prolog's `afterChoice`
  (`V/logic_compile_core.cpp:603-619`) included. `std:logic/cut` is a routine whose barrier is its
  caller's argument, so the floor, not verify, bounds it.
- **Frontends capture the depth.** No frontend may emit a `Cut` whose barrier is a literal. Vicon
  `until` reads `ChoiceDepth` at loop entry and passes it, as VAgent's `cut(depth, ...)` already
  does (`X/vagent/compiler.cpp:1225-1229`, used at `:1338,1398,1533,1809`). `Cut` takes exactly one
  input and writes no output; the zero-input form and the ignored output are refused.

### 7.6 Calls and returns

```cpp
enum class CallConvention : std::uint8_t {
  FrameRoutine,   // InvokeFrame / ReturnFrame
  WingRoutine,    // a wing-bound graph entry: input/output parameter cells
  Fragment,       // direct-head RunCall / RunResume
    Host,           // an in-tree native stdlib routine; ordinals are append-only (§6.2)
    InlineTemplate  // ext.inline-templates (OAF-19): a compiler clones it into a call site; no runtime entry
};

struct NamedArg { std::string_view formal; Value value; };
struct Unbound {};                                  // a query argument left free
using QueryArgument = std::variant<Value, Unbound>;

struct CallRequest {
  CallableHandle callee;                 // from `bind` or `createCallable`
  std::span<const Value> positional;
  std::span<const NamedArg> named;
  BudgetLimit budget;                    // §7.8
  std::stop_token cancellation;
};
struct RunRequest   { SymbolHandle entry; InstanceHandle instance; BudgetLimit budget; std::stop_token cancellation; };
struct QueryRequest { SymbolHandle predicate; InstanceHandle instance;
                      std::span<const QueryArgument> arguments;
                      BudgetLimit budget; std::stop_token cancellation; };

struct Returned  { std::vector<OwnedValue> values; }; // exactly the declared result arity
struct Yielded   { StreamHandle stream; };            // a suspension, not a completion
struct Cancelled {};
struct Failed    { Fault fault; };
using CallOutcome = std::variant<Returned, Yielded, Cancelled, Failed>;

struct Invocation { CallOutcome outcome; Usage usage; };
```

`invoke`, in order: validate the callee, generation, instance state, arguments, and budget (an
image-class callee of an instance with an open activation is `Refused{ActivationOpen}` here, for
`run` and every convention, before any cell is written, §6.7); resolve positional and named actuals
against the descriptor and check presence, arity, and port class; evaluate declared defaults in
callee scope; enter the convention's isolation boundary; run to return, yield, cancellation, or
failure; scan for writes to published code (§6.4); and publish results atomically into the caller's
scope. `Refused{R}` and `Failed{K}` are shorthand defined in §7.7.

- Explicit actuals are evaluated by the caller before `invoke`. Defaults belong to the callee. The
  descriptor, not the runtime, says whether named actuals are accepted
  (`RoutineDescriptor::namedActuals`, §9.1); a named actual to a `Refuse` descriptor is
  `Refused{NamedActualRefused}`. VQL's rule that a named call is checked before body effects is a
  conformance requirement for VQL descriptors.

- **Ports.** The ABI calls frames, fragments, and generators whose ports are `Cell` or `Stream`. VQL
  frames give every def a `Stream` context port, `Stream` parameter ports, and a `Stream` result
  port (`X/vql/compile_call.cpp:1659-1701`), and VLACE frames use `Stream` argument ports
  (`X/vlace/lower_kernel.cpp:381,552`), so refusing `Stream` would make every VQL and VLACE export
  uncallable from a host. The rules:

  - A `Cell` port takes one `Value`. A `Stream` port takes one `Value` prepared as a one-item stream
    (`PreparedFrameArgument::cells` "carries Cell or Stream values", `V/vortex_vm.hpp:197-203`), and
    a `Variadic` formal on a `Stream` port takes each remaining positional `Value` as one item.
  - `Absent` for an `Optional` or `Variadic` formal is no actual; for a `Required` formal it is
    `Refused{PresenceMismatch}`. A missing `Optional` actual is an empty stream on a `Stream` port
    (VQL's behavior today) and `Absent` on a `Cell` port.
  - A `StreamHandle` actual is `Refused{WrongValueClass}`: a nested stream would be a second LIFO
    entry (§7.5), so a host that must pass several values uses a `Variadic` formal.
  - A **presence flag** is the `Cell` port VQL adds after the `Stream` port of each defaulted
    parameter (`X/vql/compile_call.cpp:1690-1694`), which a closure descriptor binds as an
    `AppliedPresence` input (`:2368`). It is not a formal. Derivation (§9.1) folds it into
    `Presence::Optional`, and the ABI sets it to `true` exactly when the formal received an actual,
    as VQL does at its call sites (`:1484-1488`).
  - The ambient context port is bound to an empty stream, and the capture ports of a closure
    descriptor are bound by the runtime; neither is a formal (§9.1). A `Groups` port, which only
    VQL's runtime rest parameter produces, is `Refused{UnsupportedPort}` (U-Q5).

- **Result kinds come from the descriptor, not from where the run stopped.** `ExactlyOne` returns
  exactly one value; `ZeroOrOne` returns zero or one and never an `Absent` standing for none. A
  callee with a `Stream` result port returns `Yielded` whatever its symbol kind: the stream is the
  materialized result register that `ReturnFrame` leaves in the caller's result slot
  (`V/vortex_frames.cpp:785-839`), `pull` reads its items in order, and `End` follows the last, with
  no suspended activation behind it. Every VQL frame has a `Stream` result port
  (`compileFrameDefinition`, `X/vql/compile_call.cpp:1558,1660`), and a lambda compiles its frame
  through the same function (`:2332`), so a VQL def exports as a `Generator` over `FrameRoutine`
  (§11.1) and a call of a VQL lambda's `ClosureTemplate` returns `Yielded`. A frame with only `Cell`
  result ports returns `Returned`. Anything else multi-valued or unbounded is a `Generator`.

- **`run` of a `GraphEntry` always returns `Yielded`.** The entry runs to its `Halt`, and the items
  are the values of its declared output slots (§6.2) in program order; `Halt` has no operand wing
  (`V/opcode_table.hpp:741-742`), so results live nowhere else. A VQL entry's slots are
  `CompilationResult::resultSlots` (`X/vql/compiler.cpp:353`), which the engine reads with
  `vm_.resultCells(slot)` (`X/vql/execution.cpp:518-521`), so a slot is a stream of cells. A
  stream-valued slot is flattened: its cells are items in order, and a nested `StreamHandle` is
  never an item. An entry with no outputs, or only empty slots, is `End` at the first `pull`.

- A tail-call mode is reserved (§17). The core `CallRequest` has no mode field, so no frontend can
  request one.

**Entry and classification.** The VM has no host entry for frames: `invokeFramePrepared` is private
and takes an opcode and a cursor (`V/vortex_vm.hpp:758-762`). So `invoke` does the following, and
every cell it mints belongs to the call's entry and is released with it (§7.5).

- **Entry.** For a `FrameRoutine`, closure, or `Fragment` callee it builds a trampoline in the
  call's cell range: one `InvokeFrame` (`RunCall` for a fragment, `ApplyClosure` for a closure)
  whose operand wings name the descriptor and the actual slots, then one `Halt` of its own. It
  points the pooled cursor at it and runs. For a `WingRoutine` it writes the actuals into the
  declared input wings of the entry opcode in the instance image (§6.4) and points the cursor at it.
  A `Host` routine calls the in-tree implementation, which OAF-8 factors out of the `RoutineKind`
  switch of `VortexStdLib::call` (`V/vortex_stdlib.hpp:91-130`) into a function `Context::invoke`
  calls. The trampoline's cells count against the call's budget. If building it proves slower than a
  direct entry, a public `VortexVM::enterFrame` is a later register entry, not part of this design.
- **Yield point.** A `Generator` over a `WingRoutine` parks where the goal drivers park it. Its
  `YieldPoint` (§9.1) names the `Halt` the producing activation stops on and optionally the cell it
  wrote the item to (an absent out cell means the item is `true`, `V/vortex_stdlib.cpp:2518-2519`).
  The resume op is the context's own `goalFailOp()` (`V/vortex_stdlib.hpp:531`). A `Generator` over
  a `FrameRoutine` has no yield point because its results are materialized. `invoke` of a
  `Generator` over a `WingRoutine` writes the actuals and positions the cursor and runs nothing, so
  each `pull`, the first included, runs or resumes it. A `FrameRoutine` or `GraphEntry` runs at
  `invoke`, because it must produce its materialized result. `verify` requires the yield `Halt` to
  be reachable from the entry and no `Return` to be (§9.1), so a procedure body entered directly is
  `Malformed` and never reads as an empty stream.
- **Logic entry (`query`).** A `PredicateSet` has no routine descriptor, so `query` builds its entry
  from the predicate; an argument count that differs from its arity is `Refused{ArityMismatch}`. It
  makes a goal term with Vlog (`makeTerm(functor, args)`): a `Value` becomes a constant, a
  `Reference` the term cell it names, and an `Unbound` a fresh variable (`makeVar`). It lowers the
  goal with `lowerQuery` (`V/logic_compile.hpp:318-330`) through the `CompileContext` that
  `makeCompileContext(core, vm, stdlib, customPredicates, maxCycles)` builds (`:454`). The context
  holds the stdlib that needs, and `customPredicates` are the predicate cells (those that carry
  `d.clause`) of each `PredicateSet` export of the instance's module and its dependencies, collected
  once at `instantiate`. The lowered `entry` is the trampoline, `haltOp` the yield `Halt`, and
  `failOp` the resume op, and the run holds a `FrameLimitScope` (§7.8). `SolutionDriver` is not
  used: its destructor owns and releases an outer arena mark (`V/logic_compile_core.cpp:878-913`)
  and it mints its own sentinel, where the ABI has the call's sentinel and entry (§7.5). `query`
  opens the stream and runs nothing. One solution is one `Item` holding one value per `Unbound`
  argument, in argument order, each a `Reference` to the dereferenced term cell, as
  `SolutionDriver::solution()` reads them (`:952-975`); with no `Unbound` argument it is one empty
  `Item` per solution, and several solutions are several `pull`s. A host reads with `read` and, on
  `WrongValueClass` or `UnboundVariable`, renders with `renderTerm`; a frontend that only prints
  calls `renderTerm` for every answer (§7.3). Each query recompiles the reachable predicates, which
  OAF-11's benchmark prices. Vprolog's `solve` is the same `lowerQuery` and `SolutionDriver` pair
  (`X/vprolog/compiler.cpp:247-252`), so Vlog and Vprolog need no change.
- **Classification.** `run` stops on a `Halt` without executing it and leaves the cursor's pc there
  (`V/vortex_vm.cpp:5718-5740`). The descriptor chooses the outcome type, and the pc only separates
  cases inside it.
  - `Routine`, `HostRoutine`, `Fragment`, and a `ClosureTemplate` with no `Stream` result: `success`
    with the pc on a `Halt` of the routine's own, or `nullopt` for a graph that finishes, is
    `Returned`; the pc on the call's sentinel, `goalSentinelOp()` (`V/vortex_stdlib.hpp:535`), is
    `Failed{NoSolution}`.
  - A `GraphEntry` and a callee with a `Stream` result port are `Yielded` when the run finishes at
    their own `Halt`. The pc on the call's sentinel is `Failed{NoSolution}` for an `invoke` or a
    `run`; the other failure cases are the failure result's own.
  - A `Generator` over a `WingRoutine` and a query never return `Returned`, because `invoke` and
    `query` run nothing for them. Each `pull` classifies: the pc on the yield `Halt` is `Item`; the
    sentinel is `End`; and the pc on any other `Halt`, or `nullopt`, is `End` for a generator, as
    `goalResults` ends a body that finishes without producing (`V/vortex_stdlib.cpp:2549`), and
    `Failed{Internal}` for a query, as `SolutionDriver::next` throws "stopped at an unexpected op"
    (`V/logic_compile_core.cpp:949`).
  - A failure result is `Cancelled` when its `stopped` flag is set (§7.7) and otherwise `Failed`.
    With a sentinel under every call, `Fail` backtracks onto it and `run` reports success, so a
    typed "no choice point" fault could never fire for a call; this classification is what makes
    no-solution reachable.

### 7.7 Streams, outcomes, faults, and cancellation

```cpp
struct PullOptions { BudgetLimit budget; std::stop_token cancellation; };
// One value for a generator or a frame result; for a logic query, one value per Unbound argument,
// in argument order (§7.6). A `Reference` in it lives as long as §7.3 says; `close` drops it even
// when it commits, so a host reads before it closes.
struct Item { std::vector<OwnedValue> values; };
struct End {};
using StreamOutcome = std::variant<Item, End, Cancelled, Failed>;
struct StreamPull { StreamOutcome outcome; Usage usage; };
enum class CloseMode : std::uint8_t { Abandon, Commit };
```

One `pull` returns one item, `End`, `Cancelled`, or `Failed`. There is no per-pull batch. Total
stream length is bounded by the caller's own pull loop and by the budget. What a stream is after
each outcome, and that `close` is required after every one, is rule 4 of §7.5. A `pull` that the
write scan fails (§6.4) is one of those outcomes: `Failed`, with the call's writes already undone.
`Commit` cuts to the call's base: it keeps the call's writes and the bindings of the current
solution and drops the remaining alternatives, as `goalBoundedFirst` does (`vm_.cut(base)`,
`V/vortex_stdlib.cpp:2522`). It is legal for every stream, so Vprolog's `solveOnce` is `query`, one
`pull`, `close(Commit)`, and cut is `CloseMode::Commit`. Ending, exhausting, failing, and cancelling
are four outcomes, and an empty logic result is `End`, never an empty success value. An active
stream cannot be exported, serialized, or mesh-transferred; the exporter returns `NonPortable`.

**Mapping from the VM.** The VM today carries two fault kinds, and everything else is message text:

```cpp
enum class FaultKind : std::uint8_t { Budget, Contract };   // V/vortex_core.hpp:260-265
```

The outcomes this section requires to be distinct are not distinct there. `Fail` with an empty
choice stack is an untyped failure, "Logic failure: no remaining choice points"
(`V/vortex_vm.cpp:4605-4615`), and a call never reaches that site, because its sentinel is under it
(§7.5). `run` on `stop_requested` returns an untyped failure "Cancelled by cut"
(`V/vortex_vm.cpp:5677-5683`). `goalProduce` and `goalResume` collapse every non-success into
`nullopt` (`V/vortex_stdlib.cpp:2455-2503`), so a budget fault in a resumed generator reads as
exhaustion, while `SolutionDriver` already separates `Exhausted` from `BudgetSpent`
(`V/logic_compile.hpp:333-340`). The ABI runs its own entry and sentinel (§7.6) and never calls the
goal drivers, so it neither depends on that defect nor fixes it. There are about 596 failure sites
(`vortex_vm.cpp` 254, `vortex_closures.cpp` 166, `vortex_frames.cpp` 79, `vortex_bindings.cpp` 66,
`vortex_string.cpp` 27, `vortex_comparison.cpp` 4).

**PR-13** makes three changes and no others. It moves `FaultKind` and `ContractViolationKind` to
`fault_kind.hpp` (§7.1). It grows `FaultKind` in place, so there is one enum, with the kinds below,
every one of them raised by new module-layer code or by the context's own classification and none by
a VM site. And it adds two fields to `ExecutionResult`: `stopped`, set at the stop-token exit in
`run`, and `steps`, the number of VM steps `run` executed, set at each return of `run`
(`V/vortex_vm.cpp:5658-5754`; the loop counter and `cycleSurcharge_` are already in scope). The 596
failure sites stay untyped. Rule: an `ExecutionResult` failure with no `fault` maps to `Internal`,
with the text in `Fault::message` only.

**The dimension is carried, not guessed.** PR-19 gives `zigzag::BudgetExhausted` an optional
`BudgetDimension` and a second constructor that takes one. The existing constructor stays, so the
other throw sites stay untyped (`nullopt`: the site did not say). PR-19 types the three arena sites,
fuel in `consumeWork`, scratch in `intern`, and cells in `mintSlot`, and the two lifetime closure
caps: `ClosureDescriptorError` gains a `fault` member of the type `faultOf` returns, the cap sites
set it, the function-level catch at `V/vortex_closures.cpp:868-870` copies `faultOf(error)` into it
instead of dropping it (so a fuel stop during closure creation is typed too), and `CreateClosure`
builds its `ExecutionResult` from it (`:1261`). The other consumers keep reading the message
(`V/held_closure.cpp:865,905,921,951`), and the per-call caps stay untyped. `faultOf` then returns
the kind and the dimension together, and `ExecutionResult::fault` takes that pair, so each of the 19
places that store a `faultOf(error)` fails to compile until it carries the dimension: 17 in
`V/vortex_vm.cpp` (three of them in a `Refusal`), `V/vortex_contracts.cpp:191`, and
`V/vortex_resume.cpp:104`. The six cycle stops that use `maxCyclesMessage` (`:1391,5756` and four
others, listed in PR-19) and the depth stop (`V/vortex_frames.cpp:474-475`) name theirs through
`budgetFailure`. The cell-ceiling message keeps its text, "ArenaManifold exhausted: cannot allocate
beyond N", which `tests/xuzz/arena_federation_test.cpp:1266` matches.

Cancellation is not a fault kind. The stop-token site sets `stopped`, and the context turns it into
the `Cancelled` outcome. There is no `FaultKind::Cancelled`, because the outcome already says it and
a second spelling would let a caller see the same event two ways. The only source is the caller's
token, because `unload` is refused while any entry is open (§6.7) and a context is thread-confined
(§7.10).

The one list of fault kinds, and what raises each:

| Kind                                               | Raised when                                                                                                                  |
| -------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------- |
| `Budget`, `Contract` (existing)                    | The VM's own sites                                                                                                           |
| `Internal`                                         | A caught C++ exception, or an `ExecutionResult` failure with no typed kind                                                   |
| `OutOfMemory`                                      | An ABI-controlled allocation failed                                                                                          |
| `InvalidHandle`, `Stale`                           | Wrong context or tag, double release; reused slot or failed epoch witness                                                    |
| `NotInnermost`, `InvalidState`, `OpenScope`        | A non-innermost target; a poisoned context or wrong lifecycle state; a minting call under a scope                            |
| `Reentrancy`                                       | An ABI entry while the VM is executing a step (§7.9)                                                                         |
| `NoSolution`                                       | An `invoke` or `run` of a returning callee ended on the call's sentinel (§7.6)                                               |
| `Refused`                                          | An actual, port, presence, arity, scope-end mode, or scalar the ABI will not accept (`RefusalDetail`)                        |
| `Malformed`                                        | A descriptor, ordinal, package, digest, or payload is not well formed, or `verify` proves that a frame writes published code |
| `PublishedWrite`                                   | A call wrote a cell of a published generation, found by the write scan (§6.4); per call, and the module is not marked        |
| `Unsupported`                                      | A required extension, ABI range, symbol kind, or `UpdateView` the runtime lacks (`ExtensionDetail`, `AbiDetail`)             |
| `MissingModule`, `MissingSymbol`, `MissingService` | An id, an export, or a service record names something the context does not have                                              |
| `Unresolved`, `DuplicateExport`, `DependencyCycle` | A link error found before publication; a boundary reference to an unnamed cell (§6.4)                                        |
| `IdentityMismatch`                                 | A locator's bytes, or the cells of a generation at export or `instantiate`, hash to a different `ModuleId`                   |
| `DependentsLive`                                   | `retire` while a live published module names the id as a dependency (§6.7)                                                   |
| `NonPortable`                                      | A value, stream, or closure that cannot cross a context, store, or wire                                                      |
| `InitializationFailed`                             | An initializer failed; the instance set is unchanged                                                                         |

```cpp
// BudgetDimension { Fuel, Cycles, Cells, ScratchBytes, Depth } is declared in
// Z/budget_exhausted.hpp (PR-19) and re-exported by fault_kind.hpp.
struct BudgetDetail { std::optional<BudgetDimension> dimension; }; // nullopt: site did not say
struct ContractDetail { ContractViolationKind kind; std::optional<SymbolRef> clause; };
enum class RefusalReason : std::uint8_t {
  WrongValueClass, ArityMismatch, PresenceMismatch, NamedActualRefused,
  UnsupportedPort, CommitAboveStream, CyclicTerm, UnboundVariable, ActivationOpen,
  ScalarOverflow, InexactConversion, MalformedDescriptor, MalformedPackage, WritesPublishedCode
};
struct RefusalDetail { RefusalReason reason; };            // legal on Refused, Malformed, Unsupported
struct ExtensionDetail { std::string id; };                // Unsupported: the extension id
struct DependentDetail { ModuleId dependent; };            // DependentsLive: one live dependent
struct AbiDetail { AbiVersion required, have; };           // Unsupported: the module's range, the runtime's (§7.11)
struct TargetDetail { std::vector<std::string> declared, available; }; // Unsupported: no declared target is implemented (OAF-37)
enum class WriteVia : std::uint8_t { Link, Value, Content };
struct WriteDetail {                                       // PublishedWrite, built on the failure path
  std::optional<std::uint32_t> ordinal;  // the cell's visit order in its generation's walk (§6.4)
  std::optional<WriteVia> via;           // absent if the write restored the old value
  std::optional<std::uint32_t> actual;   // index of the call's actual that named a published cell
};
using FaultDetail = std::variant<std::monostate, BudgetDetail, ContractDetail, RefusalDetail,
                                 ExtensionDetail, DependentDetail, WriteDetail, AbiDetail, TargetDetail>;

struct SourceSpan { std::string sourceName; std::uint32_t line, column, length; };

struct Fault {
  FaultKind kind;
  FaultDetail detail;
  std::optional<SymbolRef> blame;     // module and export, where known
  std::optional<SourceSpan> source;   // supplied by the frontend, never inferred
  std::string message;                // display only; never classify by this
  std::shared_ptr<const Fault> cause;
};
```

So the refusals used elsewhere in this document are spelled once. `Refused{R}` is
`FaultKind::Refused` with `RefusalDetail{R}`, and `Failed{K}` is the `Failed` outcome carrying
`FaultKind` `K`: a required extension the runtime lacks is `Unsupported` with an `ExtensionDetail`;
an out-of-range enumeration, a bad descriptor, or a reference inside an opaque payload is
`Malformed` with `MalformedDescriptor`; a frame that `verify` proves writes a cell of its module is
`Malformed` with `WritesPublishedCode` (§6.4), and a call that the scan finds writing one is
`Failed{PublishedWrite}`, a different kind because the module's bytes are well formed, its
`ModuleId` still recomputes, and the next call, or the same call with other actuals, may succeed
(`Malformed` would read as "this module is bad", and the cause may be an actual that the host passed
back); a bad package, a digest mismatch, a missing permascroll binding, or a `Native` export in a
package is `Malformed` with `MalformedPackage`. The scalar rows' typed `Refused{ScalarOverflow}` and
`Refused{InexactConversion}` need typed sites in the primitives and are not claimed before OAF-12.

`ContractViolationKind` is `V/vortex_core.hpp:247`, moved by PR-13. `ExecutionResult::failingClause`
is a `CellRef` and is never exposed; the runtime derives `blame` from the failing clause when it
can. The existing `ExecutionResult::causedBy` and `fault` map into `Fault::kind` and `detail` at the
boundary.

If PR-13 is declined, the ABI reports `Internal` for every VM failure and cannot tell `End` from
`Failed` for a Vicon generator or a stop from a failure; §8.2 item 6 and the "Outcomes" row of §16.1
weaken with it.

**Cancellation** is cooperative at VM safepoints (`run` checks the stop token each step,
`V/vortex_vm.cpp:5677`). It is idempotent and returns `Cancelled`, not a `Failed` carrying a second
cancellation code. It is delivered by the token of the call or pull that is running. A stream has no
token of its own, so a stream with no pull in progress is not cancelled until its next `pull`
(`close` takes no token), and a nested `run` receives the default token
(`V/vortex_vm.cpp:5658-5659`). A cancelled call rolls back through its entry's `backtrack`. The
runtime never fabricates a successful result. Effect admission and its `effectOutcome` are reserved
with the effect extension (§17); the core admits no external effect, so a core `Cancelled` carries
none.

### 7.8 Budgets, limits, and settings

The ABI adds no ledger. The existing counters are the ledger:

| Existing counter                                                              | Where                                                                                | ABI field            |
| ----------------------------------------------------------------------------- | ------------------------------------------------------------------------------------ | -------------------- |
| Arena work fuel (`workRemaining_`, `consumeWork`)                             | `Z/arena_manifold.hpp:707-735`                                                       | `BudgetLimit::fuel`  |
| VM steps per `run` (`maxCycles`, `cycleRoom_`)                                | `V/vortex_vm.hpp:618,1069`; `V/vortex_vm.cpp:5658-5754`                              | `cycles`             |
| Arena cell ceiling (`allocationLimit_`)                                       | `Z/arena_manifold.hpp:738-742,1414`                                                  | `cells`              |
| Arena scratch bytes (`scratchLimit_`, `scratch_`)                             | `Z/arena_manifold.hpp:1285,1417`                                                     | `scratchBytes`       |
| Frame depth (`FrameLimits::maxDepth` 128)                                     | `V/vortex_vm.hpp:141`; `V/vortex_frames.cpp:474-475`                                 | `activationDepth`    |
| Frame backing cells (`frameBackingCellsAllocated_`)                           | `V/vortex_vm.hpp:144,1054`; `V/vortex_frames.cpp:476-478,690`                        | bounded by `cells`   |
| Closure creation (`closureValuesCreated_`, `closureEnvironmentCellsCreated_`) | `V/vortex_vm.hpp:215-216,1047-1048`; `V/vortex_closures.cpp:807-808,837-840,861-862` | none; reset per call |

```cpp
struct BudgetLimit {
  std::optional<std::uint64_t> fuel;
  std::optional<std::uint64_t> cycles;
  std::optional<std::uint32_t> cells;          // cells this call may mint, not an absolute count
  std::optional<std::uint64_t> scratchBytes;   // bytes this call may add
  std::optional<std::uint32_t> activationDepth;
};
struct Usage { std::uint64_t fuel{}, cycles{}; std::uint32_t cells{}; std::uint64_t scratchBytes{}; };
```

`nullopt` means "inherit the enclosing remainder": the scope's, when the call runs in a scope with a
budget, and otherwise the root allowance below.

**The root allowance is per call.** The root settings in the table below are what one top-level call
may spend, not what a context may spend in its life. Every ABI call is top-level as far as the VM is
concerned, because an ABI entry made while the VM executes is refused (§7.9), so each `invoke`,
`run`, `pull`, `createCallable`, and `instantiate` starts afresh, and `query` arms its first `pull`.
At entry the context saves the arena's current limits (the owner's: an actor-hosted context runs
under its grant, below), the VM's `frameLimits()`, and its `closureSpend()`. It arms fuel to the
smaller of the request, the scope's remainder, the root allowance, and the owner's remainder, the
cell ceiling to `cellCount()` plus that, the scratch limit to `scratchBytes()` plus that, and
`FrameLimits::maxDepth` to the request or `vortex.call.max_depth`. It sets
`FrameLimits::maxBackingCells` to its maximum. That counter is a lifetime total that the VM never
decrements, and a rollback does not restore it because a `ChoicePoint` does not hold it
(`V/vortex_vm.hpp:455-480`), so as a cap it would be the lifetime defect this section removes.
Backing cells are arena cells, so the cell ceiling already bounds them, and the logic driver lifts
the same cap for the same reason (`V/logic_compile_core.cpp:235-237`). The closure caps are the same
kind of lifetime counter: `closureValuesCreated_` and `closureEnvironmentCellsCreated_` count
against 65,536 values and 1,000,000 environment cells and only `beginProgram()` resets them
(`V/vortex_vm.hpp:215-216,660-683`), so `createCallable` and every VQL def that builds a lambda
would fail for good after 65,536 creations. The context therefore calls `beginProgram()` at entry,
as `ClosureSpendSuspension` does for a held closure (`V/held_closure.cpp:103-110`); a host that
needs a different cap sets it with `setClosureLimits`, and the context saves and restores that too.
The two lifetime caps' stops are typed `Budget` with no dimension (PR-19); the per-call caps
(`maxCapturedRefs`, `maxValueRecords`, `maxEnvironmentRecords`, `maxMetadataBytes`) stay untyped. At
exit it restores every saved limit and the closure spend, with the owner's fuel reduced by the
spend, and subtracts the spend from the scope's remainder. The restored `maxBackingCells` can sit
below the counter it left, which the VM does not expose (`V/vortex_vm.hpp:1054`), so an actor-hosted
context's own later `InvokeFrame` can fail for good; the logic driver has the same property today. A
context that makes 10,000 calls spends 10,000 allowances, a call never runs unlimited, and a context
nobody else limited is unlimited only between calls, when no VM code runs. The operations that mint
cells outside a call (`makeScalar`, `verifyAndLink`, `publish`, `ModuleBuilder::finish`) arm the
cell and scratch limits the same way. Fuel and cycles are separate units: one VM cycle can spend
many fuel units, and `run` meters its own steps and hands the outer step's room back
(`V/vortex_vm.cpp:5666-5667`).

**A `PredicateSet` call keeps the logic run's raised limits.** `lowerQuery` and `SolutionDriver`
each hold a `FrameLimitScope`, which raises `maxDepth` from 128 to 1,000,000, `maxLocalsPerFrame` to
65,536, and `maxDescriptorRecords` to 131,072 for the compile and, in the driver, for the whole run
(`V/logic_compile_core.cpp:49-58,230-251,820,878-890`). A non-tail recursive predicate nests one
`InvokeFrame` per call, so under 128 a list recursion of about 128 elements would fail
(`V/vortex_frames.cpp:474-475`), and Vprolog runs the same program today. `query` therefore opens
the same `FrameLimitScope` (PR-18 declares it in `logic_compile.hpp`) around each `pull`, and an
explicit `activationDepth` on the request lowers `maxDepth` after it. The scope only raises, so a
host that configured more keeps it. Its three values stay the constants of the tree's logic run,
because Vprolog and the ABI must agree on what a query may do. `vortex.logic.max_cycles` bounds the
whole query in `SolutionDriver` (`:882,932-933`), but each `pull` here arms afresh, so the allowance
is per `pull` and a logic stream's total is bounded by the caller's own loop.

**`Usage` is sampled, not differenced.** Fuel spent is the armed value minus `workRemaining()` at
the return of `run`; `cycles` is `ExecutionResult::steps` (PR-13); `cells` and `scratchBytes` are
`cellCount()` and `scratchBytes()` at that return minus their values at entry, read before the
context unwinds. For a `pull` the entry values are taken after the resume's `backtrack` has
truncated the previous item's cells (`V/vortex_vm.cpp:2137-2180`), and the pull's cell ceiling is
armed from that count, so the difference cannot go negative. A rollback, a failed call, and a stream
`Abandon` all truncate cells and scratch (`Z/arena_manifold.cpp:2809-2812`), so a difference taken
after the unwind would read zero for the call that hit its ceiling. Usage is therefore present on
failure, and spent fuel is not refunded by rollback. No maximum activation depth is reported: only
the limit and the current depth exist (`FrameLimits::maxDepth`, `activationDepth(cursor)`), and
nothing keeps a high-water mark.

**Child budgets** are sub-ceilings over the same arena counters: a scope's `ScopeOptions::budget` is
its remainder, and each call under it arms the smaller of its own limit and that remainder. Fuel
needs no arena change: `workRemaining()` and `restoreWorkRemaining()`
(`Z/arena_manifold.hpp:718-727`) read and restore it, as `held_closure` does with `FuelSuspension`
(`V/held_closure.cpp:78-90`). Cells and scratch need two things the arena lacks. The cell ceiling
`allocationLimit_` is an absolute slot count compared with `slots_.size()`
(`Z/arena_manifold.cpp:2052`), so "this call may mint N cells" is the ceiling `cellCount() + N`
(`V/mesh_actor.cpp:196-204` does the same at spawn), but its only setter is
`setAllocationLimitForTesting` and the plain `std::runtime_error` it throws types as no fault
(`V/vortex_core.hpp:277-282`; `V/vortex_vm.cpp:4685-4691`). The scratch limit has no reader, and
`setExecutionLimits(cells, work, scratchBytes)` overwrites all three limits, so it cannot restore a
parent whose scratch is unlimited (`Z/arena_manifold.hpp:707-713`; `scratchLimit_` is private,
`:1417`). **PR-19** adds the accessors and a production `setCellCeiling`, makes the ceiling throw
`zigzag::BudgetExhausted` with the same text, and carries the dimension of each budget stop (§7.7).
Its fallback, which drops those dimensions from the §16.1 row, is in §14.

**Actor admission** stays `ActorGrant` (§10). Its fields map to the same counters: `maxInstructions`
is the actor's lifetime fuel (applied once at spawn, `V/mesh_actor.cpp:200-204,330-334`), `maxCells`
the cell ceiling, `maxOutputBytes` the scratch bytes (and, capped at 32768, the largest result:
`V/mesh_actor.cpp:163-168,622-624`). `EvaluationBudget` (`V/mesh_evaluator.hpp:24-29`) feeds both
fuel and cycles from `maxCycles` (`V/mesh_evaluator.cpp:720-721`). The text of a module's code, put
in the arena when an instance is made or a plain run's modules are made ready, counts against
neither `maxOutputBytes`: it is held to `vortex.call.max_scratch_bytes` alone, and is left out of
what a limit counts from then on (`ArenaManifold::exemptScratch`; amended 2026-12-25). What its
initializers make still counts. `maxLiveCells` is declared and read nowhere (`V/mesh_actor.hpp:68`);
this proposal does not rely on it.

**Limits.** Every limit this design introduces or keeps is a documented default with a unit, a
price, and a `system://settings` key, read at `Runtime::create` and never a compiled-in constant
except as that key's default. The keys follow the existing style (`vortex.shape.max_rules`,
`vortex.worker_threads`, `X/system_docs.hpp:277-287`).

| Limit                      | Key                                    | Unit         |   Default | Price of the default                                                                            | Inherits                                                                                                                                        |
| -------------------------- | -------------------------------------- | ------------ | --------: | ----------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------- |
| Closure cells promoted     | `vortex.module.max_closure_cells`      | cells        |    500000 | The closure walk and promotion are linear in cells; one module past it refuses                  | Larger of the two literals `V/vortex_stdlib.cpp:3566,3588`; `maxOps` counts cells, not ops (`Z/arena_manifold.hpp:387`)                         |
| Manifest size              | `vortex.module.max_manifest_bytes`     | bytes        |   4194304 | Bounds decode before allocation                                                                 | `ValueLimits::manifestBytes`, `V/mesh_value.hpp:26`                                                                                             |
| Descriptor records         | `vortex.module.max_descriptor_records` | records      |     65536 | Bounds preflight work per module                                                                | `ValueLimits::operations`, `V/mesh_value.hpp:28`                                                                                                |
| Dependencies               | `vortex.module.max_dependencies`       | modules      |      1024 | Preflight is one id lookup per dependency                                                       | none; new                                                                                                                                       |
| Live handles               | `vortex.abi.max_handles`               | slots        |   1048576 | 16 bytes per slot per context, 16 MiB at the ceiling                                            | none; new                                                                                                                                       |
| Open scopes and streams    | `vortex.abi.max_scope_depth`           | LIFO entries |       128 | One `ChoicePoint` snapshot each, and one pooled cursor each, spawned at `createContext` (§7.14) | `ScopedChoiceLimits::maxDepth`, `V/vortex_vm.hpp:309-311`                                                                                       |
| Reclaim trigger            | `vortex.abi.reclaim_cells`             | cells        |     16384 | A collection costs O(cells + links); it runs only after this many new cells (§7.14)             | `ShapeLimits::reclaimTriggerCells`, `V/shape_limits.hpp:59`                                                                                     |
| Root fuel                  | `vortex.call.max_fuel`                 | fuel         | 100000000 | A runaway call spends at most this much arena work before `Budget`                              | Ten times `vortex.logic.max_cycles` (10'000'000), `LogicLimits`, `X/limits.hpp`                                                                 |
| Root cells                 | `vortex.call.max_cells`                | cells        |   1048576 | A call may mint at most this many cells above its entry                                         | `FrameLimits::maxBackingCells`, `V/vortex_vm.hpp:144`                                                                                           |
| Root scratch bytes         | `vortex.call.max_scratch_bytes`        | bytes        |  67108864 | A call may add at most this much scratch text                                                   | `ValueLimits::payloadBytes`, `V/mesh_value.hpp:27`                                                                                              |
| Root activation depth      | `vortex.call.max_depth`                | frames       |       128 | The existing frame depth; a `PredicateSet` call runs under the raised logic limits (above)      | `FrameLimits::maxDepth`, `V/vortex_vm.hpp:141`                                                                                                  |
| Host call cycles           | `vortex.call.max_cycles`               | VM steps     |    100000 | A runaway routine spends at most this many steps                                                | `run`'s default, `V/vortex_vm.hpp:618`; a `PredicateSet` call defaults to `vortex.logic.max_cycles` (10'000'000, `LogicLimits`, `X/limits.hpp`) |
| Sealed mesh artifact nodes | `vortex.mesh.max_artifact_nodes`       | nodes        |       512 | Decode memory is linear in nodes; both the cell list and the instruction list are capped        | `SyntaxLimits::artifactNodes`, `V/mesh_evaluator.hpp:33-42`                                                                                     |

The root fuel default is a number chosen from an existing precedent, ten times the largest per-run
cycle bound already in the settings, because one cycle can spend several fuel units; OAF-11 records
the observed fuel per cycle on the `+`-heavy benchmark and the owner may set it from that. Nothing
else here is measured.

`vortex.mesh.max_artifact_nodes` is the cap that a sealed artifact enforces: `validateProgram`
refuses more than `limits.artifactNodes` cells, instructions, or outputs with "Vortex artifact
cell/instruction budget exhausted" (and more edges with "Vortex artifact edge budget exhausted"),
and the decoder does the same (`V/mesh_evaluator.cpp:124-129,315-318`). PR-6 (OAF-6) split
`SyntaxLimits::artifactNodes` from the parser's token bound `SyntaxLimits::tokens`; both default to
512, the artifact cap from `RuntimeLimits::meshMaxArtifactNodes`. `syntaxLimitsFor(RuntimeLimits)`
maps the setting onto the limits a host passes to `evaluate` or `JobWorkerOptions::syntax`. The
extraction document (§5.3) prices the cap against template expansion.

Kept limits that are already settable are not repeated: fuel, cells, and scratch through
`setExecutionLimits` and PR-19; frame depth through `setFrameLimits`; published values through
`ValueLimits`; mesh sources through `SyntaxLimits` (`V/mesh_evaluator.hpp:33-42`). The literals
`100` in `VortexStdLib::call` (`V/vortex_stdlib.cpp:829,847`) and `100000` at `:810` are removed by
PR-15. The `100` cap was a quiet ceiling: a routine that needed 101 steps failed with `{}`. Raising
it to the VM default changes no standard routine, which are a few steps each.

### 7.9 Services and reentrancy

The core tier has exactly one service seam: the contract executor. `MatchContract` and
`RequireContract` reach VQL's `TypeExpr` and `ContractMatcher` through direct includes today
(`V/vortex_contracts.cpp:8-9`), so the VM runs VQL policy. OAF-4 (PR-4) puts a generic executor
interface in the VM, as `VortexVM::setContractExecutor`, beside the existing
`setContractCoordinator` (`V/vortex_contracts.cpp:13-17`). VQL provides the executor and one helper,
in `vql/`, that installs it. Every VM that can run a VQL program must have it installed, because a
module installed executor cannot do it: these contexts run sealed VQL artifacts and source routes
with no `VQLCompiler` in sight. The helper is called from the composition layer, and no new `vql/`
include enters a `V/` file, because that would add the `vortex/` to `vql/` edge PR-4 removes.
`V/mesh_evaluator.cpp` included `vql/` until OAF-6 moved its source routes to
`X/frontend_runner.cpp`; `U/vortex_host.cpp`, which included it too, left `V/` under OAF-7. No `V/`
file includes a frontend header now, which `tests/xuzz/engine_layer_boundary_test.cpp` checks. There
are four kinds of site:

- **Frontend constructors.** The `VQLCompiler` constructors install the executor on the VM they are
  given, as the coordinator constructor already installs a coordinator (`X/vql/compiler.cpp:163`),
  and the `QueryExecutor` constructors (`X/vql/execution.cpp`) install it on the VM a query runs on.
  `VQLEngine` owns no VM: it borrows one through `QueryExecutor` (`attachVm`). That covers every VQL
  program compiled in process, including the 67 test files that construct a `VQLCompiler`, and it
  covers `apps/vquery/main.cpp:431,717`, `apps/vqueryc/main.cpp:120`, `X/quoted_structure.cpp:358`,
  `X/zigzag/vql_result_lens.cpp:30`, and the `Vquery` source route in `X/frontend_runner.cpp:226`,
  each of which builds a `VQLCompiler` or `QueryExecutor` on its VM and so calls no helper. The
  helper is `xanadu::vql::installContractExecutor` (`X/vql/contract_executor.hpp`), which has the
  `VmSetup` signature.
- **Composition roots**, which may include `vql/`: `U/vortex_host.cpp` (`makeWorkerContext`, and the
  host's `primary_` member, which runs exported programs without a compile; OAF-7 moved the file to
  `apps/common/ui/`) and `apps/vagent/main.cpp`, which passes the helper to its `MeshActorRuntime`.
  Its compile context only lowers and runs nothing.
- **Contexts that `Runtime::createContext` makes** have no VM the caller can reach, so
  `ContextBase::setup` runs on each new VM before the cursor pool is spawned (§7.1), and the VQL
  composition root passes the helper there, which returns `{"vql.contract-executor", 1}` among the
  services it installed. `verifyAndLink` and `instantiate` refuse `MissingService` for a service
  record whose id is not in that list or whose minimum version is higher. VAgent lineage VMs
  (`X/vagent/lineage.cpp:257`) run no contract opcode, since the only emitter is
  `X/vql/compile_contract.cpp`, so they install nothing.
- **Runtime files in `V/` that create contexts and may not include `vql/`**:
  `V/mesh_actor.cpp:190,323` (the second is the resume path, which OAF-4 tests),
  `V/spool_mesh.cpp:113`, and `V/or_parallel.cpp:412`. Each takes a `VmSetup` (§7.1; declared in
  `V/module_builder.hpp`) and calls it on every VM it creates, ignoring the services it returns, and
  the composition root passes the VQL helper: `ActorOptions::vmSetup`, a `MeshNode` constructor
  parameter, and a trailing `executeSparkOnWorker` parameter. These files gain a parameter and no
  `vql/` include, and `worker_context.hpp` stays free of both.

A VM with no executor refuses a contract opcode with `FaultKind::MissingService` and a message that
names the opcode. The local-coordinator fallback (`V/vortex_contracts.cpp:101-102` before OAF-4)
moved into the VQL executor: a VM with no coordinator still matches over its own store. The tests
that broke are those that run contract opcodes on a `VortexVM` that no `VQLCompiler` or
`QueryExecutor` constructor touched. The estimate of 17 files (by name grep) was wrong: OAF-4's
first step ran the suite without the fallback, and 50 tests in 37 files failed, nearly all of them
reloading an exported program into a fresh VM. Those 37 files install through one helper,
`test_support::withContractExecutor` (`tests/support/contract_executor.hpp`).

VPL, VLACE, Vicon, and Vprolog VMs (`apps/vpl/main.cpp:383`, `apps/vplc/main.cpp:124`,
`X/vlace/lower_io.cpp:330`, `X/vlace/run_vm.cpp:223`, `X/vicon/compiler.hpp:179`,
`X/vprolog/compiler.hpp:76`) run no contract opcode and install nothing; OAF-4 re-greps the list. A
module containing contract opcodes lists `vql.contract-executor` in its service records with a
minimum version. A context without it refuses by name (`MissingService`); it never reads as "no
contract". A generic `HostService` table (clock, random, store, trace, effect handler) is reserved
(§17). Opcode 80 (`CurrentTimestamp`) reads `std::chrono::system_clock` directly
(`V/vortex_string.cpp:273`), so replay-grade determinism needs a service seam and is a reserved
extension, not core.

**Reentrancy.** Today the VM refuses re-entry only while a relation provider runs
(`relationProviderActive_`, `V/vortex_vm.hpp:1044`; `V/vortex_vm.cpp:4661-4666`).
`VortexStdLib::call` refuses only while guards or activation frames are active
(`V/vortex_stdlib.cpp:610-616`). A contract executor called from a plain step can call
`stdlib.call`, which spawns a cursor and runs a nested `vm_.run` inside the executing step. Nested
`run` calls made by the VM's own opcodes are legitimate and meter their own steps
(`V/vortex_vm.cpp:5666-5667`; `V/vortex_apply_shape.cpp:138`).

**PR-14** adds an `executing_` depth to `VortexVM`, set by an RAII scope in `step` (modelled on
`ProviderScope`, `V/vortex_vm.cpp:1496`), because a host loop or `stepScheduler` can call `step`
without `run`. Every ABI entry (`Context::invoke`, `run`, `query`, `pull`) and `VortexStdLib::call`
refuse with `FaultKind::Reentrancy` while it is non-zero; the VM's internal nested runs do not
consult it. Its price and fallback are in §14.

### 7.10 Threading, worker contexts, and per-context cost

- A `Context` is thread-confined. Its arena, cursor maps, choice and mark stacks, guards, handle
  table, and VM tables have no locks.
- A `Runtime` may own many contexts over one read-only base, matching `WorkerContext`. A context
  never mutates the base; first write shadows privately. The one structure the contexts of a base
  share is the `Runtime`'s per-base entry of write ranges and `S_img` caches (§6.4), built once
  under a `std::once_flag` and immutable afterwards.
- Verified artifacts are immutable. Instances and handles are per context. A value crosses by
  `copyFor` (§7.3).
- An `OwnedValue` holding handles must be destroyed on its context's thread; a destroyed context
  makes its handles inert, so the release is then a no-op. `copyValue` and `copyFor` build one.
- Parallel scheduling merges by stable content or identity keys.

**What a context costs today.** `WorkerContext` constructs an arena, a `VortexCore`, a `VortexVM`,
and a `VortexStdLib`, whose constructor runs `bootstrap()` (`V/vortex_stdlib.cpp:46-50`). Bootstrap
mints 18 modules (`:84-101`) with 120 `exportSymbol` call sites, 18 `mintRoutine` sites, 171
`mintOpcode`/`mintOp` sites, and 88 `routineBindings_` assignments in `V/vortex_stdlib.cpp`. The
exact cell count is `VortexStdLib::bootstrapCellCount()` (`V/vortex_stdlib.hpp:398`); this document
does not state a number it has not measured. `VortexHost` then calls `bootstrap()` again for the
primary context and each extra context (`U/vortex_host.cpp:151,156`) and today duplicates every
symbol (§2.1).

**What it costs under this design.** The projection of §6.2 adds cells per module, and the price is
a formula, not a figure. For one module, with `E` exports, `P` of them predicates, `n_def`
definitions, `n_op` instruction cells, `D` dependencies with `B` bindings in all, `V` services, `X`
extensions, and `G` payload blocks:

```text
cells(M) = 1 (module cell, present today) + 1 (id) + 3 (format, abi-min, abi-major)
         + 1 (version label)
         + (origin: 1 if imported)
         + D + B + (B bindings with an alias or a predicate arity: +1 each)
         + 3 V + 2 X
         + n_def                           (definition table; one reference cell each)
         + n_op                            (op enumeration; one reference cell each)
         + n_out                           (GraphEntry output reference cells)
         + E x (1 symbol + 1 kind scalar)  + P (arity scalars)
         + (exports that share a definition: +1 reference cell each beyond the first)
         + signature cells                 (a reference cell, or a record: per parameter name,
                                            class, presence; per result class, arity; per
                                            capture name; convention; named-actuals)
         + 5 G (namespace, version, required, root, opaque)
```

An instance of a module with image code adds, on top of that:

```text
cells(image) = 1 (module cell) + |S_img|          (the closure of the image-class exports, §6.9)
             + the op registrations of those ops  (registerProgramOps, linear in them)
```

Each dependency with image code adds its own `cells(image)` to the root instance. Cells are not the
only price. The time and the first-use terms are:

```text
t(instantiate) = t_walk   x |S|                    (§6.9 case 1: a generation built here, every instance)
               + t_shadow x |shadows| x log |runs| (§6.9 case 2: a base-resident one; walk only on a hit)
               + t_import x |S_img|                (every instance; the first also walks to find S_img)
t(first use of a base) = t_walk x sum of |S_copy| over its modules   (once per ContextBase, §6.4)
t(call) = t_scan x (trail entries + shadows since the call's position)  (one binary search each)
        + t_cow  x (distinct pre-existing cells the call writes)        (the trail copies their runs)
```

Beyond the formula there are 33 dimension cells (§6.2) and the cursor pool (§7.14: one cell and one
link per depth, 128 of each at the default) once per context.

- **Installer modules** (the 18 standard-library modules) are never hashed, verified, or promoted at
  start, so they pay only the terms they need then. Their `ModuleId`s are constants of the installer
  generation, checked once by a test against a recomputation on a context that has run nothing
  (installer routines run in place, which is why a context that has run one refuses the
  recomputation, §6.4), and **their `n_def`, `n_op`, and `n_out` terms are built lazily**, at the
  first `exportModuleToStore`, promotion, `verify`, or digest of that module, by walking from its
  export entries as `exportProgram` does. `instantiate` of an installer module builds its registry
  vector from the `S +d.values` entries, not from a definition table, so it builds none of them. At
  context creation an installer module costs five new manifest cells (the module cell exists today),
  `E` kind scalars, and its signature cells. The extra cells over today are therefore about
  `18 x 5 + E + signature cells`; with the `E` of the 120 export sites that is at least `90 + 120`
  plus the 33 dimension cells, the pool, and the signature cells of the 21 `HostRoutine` exports,
  whose parameter and result counts this document does not tabulate. The 171 mint sites enter only
  through the lazy `n_op` term, and only for a module that is verified or promoted.

- **As landed (OAF-8).** The core installer writes 14 modules (the UI, bridge, and application
  modules left it, §13.4), and their ids are constants in `kInstallerModules`
  (`V/vortex_stdlib.cpp`), which `ModuleInstallerTest` recomputes. A `HostRoutine` binds its
  operands on its entry's wings, so its descriptor is derived from them (form B) like a wing
  `Routine`'s, and only a routine whose parameters reach past its entry op (`std:math/clamp`, most
  of `std:goal`, `std:shape`) stores a signature. The measured cells written by the installer equal
  the installer terms exactly (`ModuleInstallerBenchmarkTest`): per module the module cell and five
  header rows, per export one symbol and one kind row, one reference cell per export of a shared
  entry, and the signature cells. Over the cells the core modules had before (module cells and
  symbols), that is `14 x 5 + 115 + 264 + 2 = 451` cells, plus the 33 dimension cells. The lazy
  tables add `n_def + n_op` reference cells and one ops record cell per module with ops (the formula
  above omits that record cell): 314 cells for the core modules, 423 with the UI and application
  catalogs. `registerProgramOps` over all 193 enumerated ops takes 3.3 microseconds.

- **Gate result (OAF-8).** Worker start (constructing a `WorkerContext`, 101 runs, median): 482
  microseconds and 2,011 cells before (18 modules), 478 microseconds (median of five runs, 472 to
  504\) and 1,893 cells after (14 modules): within the 10 percent bound. A host that installs the UI
  and application catalogs as well (the modules the old bootstrap built) takes 658 to 676
  microseconds and holds 2,445 cells; that is the host's start, not a worker's, and no worker
  installs them. Two changes made the bound: the module dimensions are found in one pass over the
  `d.dims` rank instead of one name scan each (`ensureModuleDimensions`), and bootstrap finds them
  once for all 14 installers; before both, worker start was 2.6 milliseconds.

- A published module that is base-resident (promoted into the store) costs a context
  `registerProgramOps` over its op enumeration, linear in its ops (`V/vortex_vm.cpp:287-310`), and
  nothing else until a call writes a base cell. Its write ranges (§6.4) come from their first use (a
  scan that meets a non-ephemeral name, or an `instantiate` over a context that holds a shadow): one
  closure walk of every module on the base's rank, once per `ContextBase`, shared by all its
  contexts, 4 bytes a cell at worst. `verifyAndLink` of a package that targets the base requires
  promotion first. A module cell that is not reachable from the base is per-context, and its range
  is two integers. Each instance of a module with an image-class export adds an instance image of
  `cells(image)` (above).

- **Gate.** OAF-8 measures worker-start latency and arena cells at context creation before and
  after, and compares the cell growth with the formula's installer terms. It reports bootstrap cell
  count, extra cells per export, and `registerProgramOps` time. The card fails if worker start
  regresses past the bound the owner sets (U-Q1) or if the measured growth exceeds the installer
  terms of the formula.

- **Image gate.** OAF-11 instantiates, runs, and unloads an image-class module of 10,000 and of
  200,000 cells, once with a one-export image and once with an image of the whole module, in both
  regimes (built here, base-resident). It reports wall time, arena cells, and scratch bytes for each
  term above separately: the digest walk alone, `importCells` over the same `S_img` alone (the
  baseline `B`), the first scan over the base, and the trail copy of a call that writes 100
  pre-existing cells. It also reports the collection trigger's cost with several large images live
  (`kept` grows by each image, §7.14). The pass line (U-Q19) can fail. A module that fails it is
  split by its frontend, or the host lowers the call cell ceiling for `instantiate`; no second
  setting is added.

- **Image gate as measured (OAF-8, `ModuleImageBenchmarkTest`).** Built-here regime only: a
  base-resident generation reaches a base by promotion, which OAF-14 writes, so checks (2) and (4)
  of U-Q19 and the collection-trigger cost are in the next item. The large module is 199,900 chain
  cells, the largest that fits `vortex.module.max_closure_cells` with its records. Medians, in
  milliseconds:

  | Module        | Image      | `S`     | `S_img` | Minted  | Walk | Partial walk | `B`   | `instantiate` | (3) ratio |
  | ------------- | ---------- | ------- | ------- | ------- | ---- | ------------ | ----- | ------------- | --------- |
  | 10,000 cells  | one export | 10,019  | 12      | 13      | 31   | 0.013        | 0.082 | 31            | 0.98      |
  | 10,000 cells  | whole      | 10,015  | 10,011  | 10,012  | 32   | 3.3          | 6.0   | 41            | 0.93      |
  | 199,900 cells | one export | 199,919 | 12      | 13      | 653  | 0.018        | 0.084 | 582           | 0.89      |
  | 199,900 cells | whole      | 199,915 | 199,911 | 199,912 | 563  | 69           | 126   | 768           | 0.94      |

  Check (1) holds exactly in all four. Check (3) passes, with little margin: the digest walk costs
  about 3 microseconds a cell and dominates, and one run of the whole 10,000-cell image measured
  1.03. Check (5): the trail copy adds 8.8 percent to a run that writes 100 pre-existing cells (143
  microseconds bare, 156 under a mark; 162 as an ABI call).

- **Image gate, base-resident regime (OAF-14, `ModuleImageBenchmarkTest.BaseResident*`).** The
  module is promoted into a store by `exportModule` and a fresh context mounts that store as its
  base. The context's own installer modules follow the base's module on the `d.stdlib` rank, so its
  tail module cell is a shadow: the first `instantiate` builds the per-base ranges (check 4) and,
  the shadow lying outside `S`, no `instantiate` walks (check 2). `B` is `importCells` over the same
  `S_img` from the base into a fresh arena. Medians, in milliseconds:

  | Module        | Image      | `S_img` | Minted  | Walk | `B`   | First `instantiate` | `instantiate` | Ranges | (2) ratio | (4) ratio |
  | ------------- | ---------- | ------- | ------- | ---- | ----- | ------------------- | ------------- | ------ | --------- | --------- |
  | 10,000 cells  | one export | 12      | 13      | 36   | 0.086 | 37                  | 0.123         | 37     | 0.71      | 0.68      |
  | 10,000 cells  | whole      | 10,011  | 10,012  | 34   | 5.5   | 44                  | 9.9           | 34     | 0.91      | 0.66      |
  | 199,900 cells | one export | 12      | 13      | 638  | 0.088 | 639                 | 0.126         | 639    | 0.72      | 0.67      |
  | 199,900 cells | whole      | 199,911 | 199,912 | 605  | 118   | 810                 | 206           | 604    | 0.87      | 0.67      |

  Ranges are the first `instantiate` less a later one. Checks (1), (2), and (4) pass in all four.
  The table is the OAF-30 re-run (one run; the OAF-14 run measured the same shape, with walks of 591
  and 572 ms at 199,900 cells). Promoting 199,900 cells into the base took about six minutes until
  OAF-30 (it was quadratic: every write walked the operation chain, see below); it takes 0.41 s now,
  so the two large cases run in the default gate, 7.3 s and 8.0 s. `promote` of a plain chain of
  cells, thread CPU time (`PromoteScaling`, `promote-spike.md`):

  | Cells   | Before OAF-30 | After OAF-30 |
  | ------- | ------------- | ------------ |
  | 10,000  | 393 ms        | 21 ms        |
  | 50,000  | 8,857 ms      | 109 ms       |
  | 199,900 | 358,359 ms    | 411 ms       |

  `exportModule` of the module of `PromoteScaling.DISABLED_ModuleExport` takes 48, 250 and 1,147 ms
  at 10,000, 50,000 and 199,900 cells (417 ms at 10,000 and 5,761 ms at 40,000 before; 50,000 and
  199,900 were not measured before). Four times the cells now cost 3.8 to 4.6 times the time, and
  `PromoteScaling.PlainChainIsLinear` gates that at under 8. The cause and the fix are in
  [promote-spike.md](projects/promote-spike.md): `Store::putOp` and `activeXanadocOnBranch` each
  walked the chain to its root. The collection trigger's cost
  (`CollectionTriggerCostWithLargeImagesLive`): `publish` collects first, and with one to four whole
  10,000-cell images live (each kept, so the trigger rises by it) a publication with its collection
  takes 0.23, 0.43, 0.55, and 0.69 milliseconds, with no decline.

- **Per-call price as measured (OAF-8, `ModuleCallBenchmarkTest`, §7.5).** `std:math/add`: 4.8
  microseconds with a scope per call, 4.0 inside one open scope, 1.6 on the bare VM, and 20 through
  `VortexStdLib::call`, which spawns a cursor per call. With 2,000 memo pins live the ABI call takes
  75 microseconds and the bare run 70, so the choice point's copy of the VM tables adds about the
  same few microseconds; no `savepoint()` is called for (U-Q2 stays deferred, OAF-21).

### 7.11 Serialization and versions

ABI values serialize through their canonical form, never by dumping C++ structs.

- Lock records are canonical bencode (sorted keys, no duplicate keys, bounded depth) rendered from
  cells. A module manifest is cells, and a package carries it as the cells of `ops.nodes` (§6.8),
  not as a bencode rendering.
- Code and descriptors use the existing store and ops formats and typed reference cells.
- `opsSegmentFormatVersion` is 8 (`X/segmented_ops_spool.hpp:97`). Mesh instruction artifacts keep
  `version:1`. VAgent's `kLineageShapeVersion` is 5 (`X/vagent/records.hpp`) since OAF-5, which
  refuses shape 4. Module manifest format is 0 until OAF-14 and 1 from it; nothing persists format
  0, so no format is "finalized" after use.
- A runtime accepts a module when its ABI major equals the module's `abi-major`, its minor is at
  least `abi-min`, and every required extension and service is present. An unknown optional
  extension is ignored. As landed, the runtime reads `abi-major` and `abi-min` and compares neither
  (`V/module_descriptor.cpp:305-312`), and refuses every required extension; OAF-34
  ([extensions §3](vortex-module-abi-extensions.md#3-the-shared-foundation-oaf-34)) enforces this
  rule at `verifyAndLink` and `instantiate` (`finish` builds its rows from this runtime's constants,
  so it has nothing to compare) and accepts the extensions a host enables
  (`Runtime::enableExtension`). A new format gets a new version and the old reader is deleted. An
  enumerator ordinal is append-only within an ABI major (§6.2).

### 7.12 Generations and hot replacement

A generation is published by §6.7. A context binds a `ModuleSetHandle`; new activations resolve in
that set. `useModuleSet` switches it only when the context's LIFO stack is empty, and returns
`OpenScope` otherwise. Old `CallableHandle`s and open streams keep the instance they were bound to;
they hold their generation alive until they finish, because the registry names it (§7.14). A
frontend that must migrate state is reserved (§17); core migrates nothing, and a closure, generator,
or proof state is never assumed migratable. How a running actor is upgraded is outside this design:
it has its own plan and a spike (U-Q6, OAF-20), and core adds no upgrade mechanism beyond publishing
a generation.

### 7.13 Type index

Types the listings use and do not define. `CellRef`, `DimRef`, and `noCell` are in
`X/zigzag/manifold.hpp` (producer header only); `ArenaManifold`, `Mark`, and `Freshness` in
`Z/arena_manifold.hpp`; `ExecutionResult` in `V/vortex_core.hpp:270-336`; `GlobalOpRef` and
`GlobalSpan` in `X/extern_ref.hpp:63` and `X/publication.hpp:69`; `ActorGrant` in
`V/mesh_actor.hpp:60-74`. `CellValue`, `CellReference`, and `Absent` are in
`V/vortex_core.hpp:41-56`; the ABI declares its own `Absent` and `Reference` (§7.3) and
`toCellValue` and `fromCellValue` convert. `FaultKind` and `ContractViolationKind` are in
`V/vortex_core.hpp:247-266` until PR-13 moves them to `V/fault_kind.hpp`, and `PredicateKey` is in
`V/logic_compile.hpp:65-76` until PR-18 moves it to `V/predicate_key.hpp`.
`ModuleInfo{id, path, version, abi, dependencies, exports, services}`,
`ExportInfo{key, kind, routine, logic, payloads: namespace, version, required}`, and
`DependencyInfo{id, bindings}` are read-only snapshots of §6.2 records. `ScopeOptions` is
`struct ScopeOptions { BudgetLimit budget; }`, a sub-ceiling that each call inside takes the smaller
of with its own limit (§7.8). `RuntimeLimits` holds the §7.8 settings with that table's defaults;
OAF-11a declared it in `V/runtime_limits.hpp` (standard library only), which `system_docs` seeds the
settings from. `ModuleId`, `SymbolRef`, and `ExportKey` are §6.1, and `RoutineDescriptor`,
`YieldPoint`, `LogicDescriptor`, and `Export` are §9.

### 7.14 Retention: the floor, the roots, and collection

A context lives as long as its host, and a `Commit` end keeps every cell a call minted. This section
is the one place that says how such a context stays bounded; §6.7, §7.4, §7.5, §7.8, §11.1, and
§16.1 point here. It was derived from the code listed first, not from `reclaim`'s header alone.

**What the code does.**

- `spawnCursor` mints the cursor, a name cell when the name is not empty, and a link onto the tail
  of `home +d.cursors` (`V/vortex_vm.cpp:666-680`); `setCursorOpcode` stores the program counter as
  an `OpHandle` value on the cursor cell (`:658-664`). The goal drivers, and so the `GoalEvery`,
  `GoalIf`, `GoalWhile`, and `GoalUntil` routines that `invoke` runs for a `Host` callee, spawn a
  named cursor per activation and leave it on the rank (`V/vortex_stdlib.cpp:2514,2541`).
- `reclaim(pinned, roots, namedBy, mayMove)` refuses when a cell below its floor links, or holds an
  `OpHandle` value, into a cell at or above it (`ReclaimRefusal::LinkedFromOlderCell`, naming that
  cell, `Z/arena_manifold.cpp:2947-2967`); when `mayMove` refuses a reached cell (`Unmovable`, a
  runtime-object claim, `V/vortex_closures.cpp:154-170`); and while a mark is outstanding. It marks
  only from `roots` (`:2972-2976`) and then renumbers every holder it copies, those below the floor
  included (`:3038-3048`).
- A call writes only activation cells, cells it mints, and, for image code, cells of the instance
  image (§6.4); an installer routine also writes its wing slots, which are base-region cells
  (`V/vortex_stdlib.cpp:827-835`). A register that names a call's cell, by a stored `OpHandle` value
  (`writeCellReferences`, `V/vortex_vm.cpp:721-775`) or a link, is a root, rewritten from `moved`,
  and is what `reclaim` refuses on once the register lies below the floor. Only a `CellReference`
  value is written as a reference: any other value that names a cell (the Int64 that `Link`,
  `Linked`, `Value`, `MakeVar`, `MakeTerm`, and `Deref` produce,
  `V/vortex_vm.cpp:3716,3735,4172, 4536,4563,4572`) is written raw with a `cellReferences_` entry,
  is no root, and goes stale at a collection, so state that must outlive one is a reference cell.
- The VM keeps 18 cell-keyed tables in 19 members, declared once by `VORTEX_VM_CELL_TABLES` (PR-20).
  The resume pair, `resumeTokenIds_` and `resumeValues_`, is one row: the second is keyed by a token
  id and names cells in its value (`V/vortex_vm.hpp:954-955`, `V/vortex_resume.cpp:198-211`). A
  `ChoicePoint` restores fourteen rows: `cellReferences_`, `streams_`, `iterators_`,
  `groupIterators_`, `groupOwners_`, `streamSlots_`, `iteratorSlots_`, `groupIteratorSlots_`,
  `streamCursor_`, `activationFrames_`, and the four keyed by cursor, `guardStacks_`,
  `pendingGuardChecks_`, `guardScopes_`, and `mutationGroups_`. The other four rows are
  `opcodeMap_`, `memoizedOps_`, `cursorPC_`, and the resume pair
  (`V/vortex_vm.hpp:455-480,1015-1075`). Nine rows are *persistent*, naming cells that a quiescent
  VM still uses: `opcodeMap_`, `cursorPC_`, `cellReferences_`, `memoizedOps_`, `streams_`,
  `iterators_`, `streamSlots_`, `iteratorSlots_`, and `groupIteratorSlots_`. Nine are *transient*,
  holding nothing live without an active frame, guard, cursor, or resume token: `groupIterators_`,
  `groupOwners_`, `activationFrames_`, `streamCursor_` (an `std::optional<CellRef>` that may name a
  finished cursor), `guardStacks_`, `pendingGuardChecks_`, `guardScopes_`, `mutationGroups_` (these
  two may hold keys with empty stacks), and the resume pair. Before PR-20 `pruneAssemblyState`
  walked the fourteen it knew and not the four guard tables; since OAF-11a it walks all eighteen
  rows through the macro. `reclaim` rewrites none, so after a collection a key whose number a
  survivor now holds stays and names that survivor. `ReturnFrame` erases a frame's backing keys
  (`V/vortex_frames.cpp:941-950`) but not the destination slots it writes (`:904-916`), which here
  are cells of the call's trampoline.
- **Quiescence** is the predicate `snapshotBindings` defines (`V/vortex_bindings.cpp:298-325`): no
  choice point, active frame, active guard, pending guard check, or resume state; no non-empty
  guard-scope or mutation-group stack; no active cursor; no `cursorPC_` entry at anything but a
  `Halt` or null; and no stream cursor that is not at a `Halt`. It is not "all transient tables are
  empty": `groupIterators_`, `groupOwners_`, `activationFrames_` (an empty stack), and a halted
  `streamCursor_` do not count. A key with an empty stack in `guardScopes_` or `mutationGroups_`
  does count, because `hasActiveGuards()` tests those maps for any key (`V/vortex_vm.cpp:355-363`);
  the VM erases such a key when its stack empties (`trimGuardScopes`, the mutation-group pop), so it
  is not left behind in practice. PR-20 extracts the first two clauses, which the three binding
  sites share (`:175-187`, `:298-325`, `:656-670`), as `hasNoControlState()`, written once over
  `liveControlState()`, which says which clause fails so each site keeps its own refusal text; and
  `isQuiescent()` adds the three cursor clauses of `snapshotBindings` with no allowed pending entry.
  The RestoreBindings opcode and `restoreBindings` keep their own cursor tests, because one runs on
  the active cursor and the other permits it.
- `VQLEngine::reclaim` is the existing answer for roots above the floor
  (`X/vql/reclaim.cpp:138-280`): it captures each held-closure root by value, collects without it,
  assembles it again, and rewrites its roots from `Reclaimed::moved`. On any refusal but an
  outstanding mark it sets its floor to `cellCount()` (`pinEverything`, `:41-44,251`). It does not
  retry.

**Regions and the floor.** The context keeps a stack of durable regions, each a range `[lo, hi)` of
cells. `pinned`, the floor it passes to `reclaim`, is the `hi` of the top region and nothing else. A
region is pushed in two cases.

1. **The base region** `[0, cellCount())` closes at the end of `createContext`, after the
   `WorkerContext` constructor (arena, core, VM, then `VortexStdLib`, whose `bootstrap()` mints the
   18 installer modules and the `goalSentinelOp()` and `goalFailOp()` cells,
   `V/worker_context.hpp:59-62`, `V/vortex_stdlib.cpp:46-50,1738-1739`), `ContextBase::setup`,
   `ensureModuleDimensions` (§6.2), and the cursor pool: one unnamed cursor per depth on
   `goalSentinelOp()`, each idled with `setCursorOpcode(cursor, std::nullopt)`. The pool and the
   installers are inside the floor in whatever order the constructor builds them, so **PR-11 does
   not reorder `WorkerContext`**: a pool-first order needs a hook in every `WorkerContext` and a
   sentinel pair the context mints for itself, and the base region costs one integer.
1. **A publication** pushes `[pinned before, cellCount() after the publishing link)`. `publish`
   collects first, so the region holds the generation and no garbage.

A refused collection pushes no region. PR-21 (`olderLinksOwned`, below) rules out
`LinkedFromOlderCell`, and an `Unmovable` decline is counted, with the next try after another
`vortex.abi.reclaim_cells` cells.

A collection frees only above the floor, so a region is freed only from the top. A publication
region pops when all of its generations are retired, nothing names them (no snapshot, instance,
symbol, callable, stream, or `ModuleHandle`), and it is the top region. `pinned` then falls to its
`lo`, and the generations' write ranges (§6.4) are dropped in the step that frees their cells.

**Call ends.** The write scan of §6.4 has already run where the outcome was produced, so a call that
keeps its writes, the return of an `invoke` that is `Returned` or the `close(Commit)` of a stream,
ends in three steps that never meet a hit:

1. **Results.** The context copies the results into `OwnedValue`s and handles, then calls
   `VortexVM::forgetCells` (PR-20) with the cells it minted for the entry, the trampoline's ops and
   result slots. That erases their keys from every container and removes what `ReturnFrame` left. A
   call writes no cell of the module (§6.4), so there is nothing to empty: what an image register
   holds is instance state.
1. **The pool cursor** is idled: its program counter is cleared and every link on it except its
   `d.cursors` rank links is unlinked, because `setCursorOpcode` and `Call` leave an `OpHandle`
   value and a `+d.stack` link from the cursor to cells of the call (`V/vortex_vm.cpp:4292-4316`).
1. **Foreign cursors.** The context records the tail of `home +d.cursors` when the call starts (for
   a stream, at `invoke`) and unlinks every cursor past it at the end, with the same-dimension rank
   idiom of `pruneCursors` (`V/vortex_vm.cpp:687-700`, public arena calls only). The goal drivers'
   named cursors and name cells become garbage. A host must not spawn a cursor while a stream is
   open, because the close would unlink it.

A truncating end (`Rollback`, `Failed`, `Cancelled`, `Abandon`) is repaired by `backtrack` for the
arena and the `ChoicePoint` containers, and the context then calls `pruneAssemblyState()`. That is
exact after a truncation: a key names a cell that is still there or one that is gone, and nothing
has been minted since. The two cursor steps run too, skipping a cursor the truncation removed
(`contains`). The cost is one pass over the containers per truncating end, which OAF-11 benchmarks;
no journal and no hook at an insert site is needed.

**Collection.** The context collects when the stack is empty and
`cellCount() >= max(pinned, identityFloor()) + kept + vortex.abi.reclaim_cells`, where `kept` is the
survivors of the last collection (`X/vql/reclaim.cpp:129`) and each shadowed base cell lifts
`identityFloor()` above its slot (`Z/arena_manifold.cpp:2886-2910`), and always inside `publish`. A
collection costs O(cells + links) and scans every cell below the floor
(`Z/arena_manifold.cpp:2951-2970`), so a host with a large durable region raises `reclaim_cells`.

1. The roots are the registry's cells above `pinned`: the cells of a built, unpublished
   `ModuleHandle`, instance images and instance roots, and the cells of `adopt`ed and context-level
   `makeScalar` handles. Handles of ended scopes are gone, and a generation that a snapshot or
   instance names lies below `pinned`.
1. A root that is a held closure above `max(pinned, identityFloor())` is captured by value
   (`captureClosures`), left out of the roots, and assembled again after the move
   (`assembleClosures`). This is `VQLEngine::reclaim`'s sequence, moved and not copied, into one
   function in a new `V/reclaim_roots.{hpp,cpp}` that the context and `VQLEngine::reclaim` both call
   (`reclaimRoots`). It takes the capture VM, an optional table VM (the engine has none until
   `attachVm`, `X/vql/vql_engine.hpp:354`, and a throwaway VM has nothing to rekey), the floor, the
   roots, and `namedBy`, and it returns the arena's `Reclaimed` with the held closures' moves beside
   it; the caller keeps its own decline policy, so VQL checks its watches before it calls and keeps
   its view, shape, and path witnesses. The table VM must be quiescent, which the function checks
   before anything moves. VQL passes its attached VM only when that VM is quiescent: a
   `VortexHost`'s VM is not at the end of a script (`VQLReclaimTest`), and then VQL collects without
   the rekey, as it did before the shared function. The ABI mints no closure that outlives its scope
   (§7.4), so such a root is one a frontend left in an instance's state.
1. `reclaim(pinned, roots, namedBy, mayMove)` runs with `mayMove` refusing a claimed cell and with
   `olderLinksOwned` (PR-21): each link or `OpHandle` value from a cell below the floor into the
   tail makes its target a root instead of a refusal, and the copy loop renumbers the holder as it
   already does. The holders are the registry (rewritten from `moved`), the VM containers (rekeyed),
   and C++ caches below the base region; OAF-11's first step lists every holder of a cell above the
   base and shows that each lies below it or is renamed.
1. On success the function calls `rekeyAfterReclaim(Reclaimed)` (PR-20) before it assembles the
   closures, so their op registrations are made at their final numbers. Its precondition is
   `isQuiescent()`, which a collection at an empty stack has; it throws as `snapshotBindings` does
   otherwise. It clears the nine transient tables and resets `streamCursor_`, so no rename rebuilds
   an `ActivationFrame` or a `GroupIteratorState` and the `weak_ptr` links of `GroupOwnerMap` and
   `GroupIteratorState` are never copied. It builds each of the nine persistent tables fresh from
   the old one in one pass, so renaming `a` to `b` cannot erase an entry it has just written. A
   cell, whether a key or named inside an entry, survives in place only if it is below `cellsAfter`
   and is neither a key nor a value of `moved`; a key of `moved` takes its new number; an entry that
   names a dead cell is dropped, which also removes what a call end left behind. **Shared payloads**
   go through one memo for the whole pass, from old pointer to new pointer, across all nine tables.
   `CopyCellRefs` shares one stream vector between two `streams_` entries
   (`V/vortex_streams.cpp:175`), `StreamBegin` pushes that same vector into a
   `SequenceIteratorState::chunks` (`:373`), and a copied iterator shares one `IteratorState`
   between two `iterators_` entries (`:195`). A payload is rewritten once per distinct pointer, so
   `moved` is applied to it once and every holder keeps sharing it. The registry is then rewritten
   from `moved` and the new closure cells, and each witness is taken again from `epochOfCell`.
1. On a refusal nothing was erased beforehand, so nothing needs repair. The context counts it in
   `retention()`; a declined collection is never an error to the caller. When `publish`'s own
   collection is declined, only the publication region is pushed, and it covers the built cells.

**Publication, replacement, and retire.** With `replaceExistingPath` the order is release-first. The
caller has released every handle that names the old generation except `base` (other snapshots,
instances after `unload`, symbols, callables, `ModuleHandle`s), and `publish` consumes `base` once
it has validated its arguments, even if a later step is declined. If a live published module names
the old id as a dependency, or the registry still names the old generation, the old generation stays
live, the new one is published beside it, and `oldGenerationCollected` is `false`. Otherwise the
context unlinks the old generation (§6.7, Retire). If its region is the top region it pops and
`pinned` falls to its `lo`; if not, the old cells stay below it. The collection then runs with the
built cells as roots, and when the region popped it frees the old cells and the garbage above them
and moves nothing below `pinned`. The publishing link is written, the new region is pushed, and
`oldGenerationCollected` is `true` exactly when a region popped and the collection was not refused.
So the old generation is freed only when it is the top region: a module published after it (a
library imported between two exports) keeps it below a live generation, and the result says so.
`retire` of the top generation pops its region the same way when nothing names it, and the next
collection frees it. The session host of §11.1 holds one snapshot and passes it as `base`.

**What cannot be collected.** Each of these is a property of the arena, and none is hidden:

- A generation below a live generation, until the generations above it retire or the context is
  recycled. PR-21 does not lift this, because a collection frees nothing below the floor (U-Q16).
- Every cell while a scope or stream is open.
- A claimed runtime object that is not a held-closure root, a held closure whose image
  `captureClosures` refuses (a captured cell with a link, a bindings record, a handle value;
  `V/held_closure.hpp`), and everything below either.
- A generation that a handle, snapshot, or instance names, and a cursor the host spawns itself
  between calls.

**Observing it.** `Context::retention()` is part of the production surface: the cell count,
`pinned`, the region count, the cell count at which the next collection fires (`trigger`), the
collections and declines so far, and the reason of the last decline. A host that sees `declines`
rise, or `cells` stay above `trigger` over a few intervals, recycles the context.

## 8. Frontend obligations and VM guarantees

### 8.1 A frontend must

1. Parse its own syntax and resolve its own name-precedence rules to exact `(ModuleId, export key)`
   bindings before publishing a manifest.
1. Emit reference cells for references, explicit `Absent` for absence, and typed scalars. It never
   puts a cell number in an Int64 operand.
1. Declare every export's kind and signature, and every payload it relies on (§6.2). A frontend does
   not hide a runtime dependency in source text.
1. Use a declared call convention.
1. Install the executors and services a module's service records name on every local, worker,
   parallel, and mesh context before running it.
1. Preserve caller and callee scope, argument presence, default timing, capture timing, and result
   identity according to its own rules. The ABI supplies mechanisms; it infers none of them.
1. End its scopes and close its streams on every exit path. Ending a scope closes anything above it,
   so an early return is safe (§7.5). The destructor commits, and rolls back above an open stream,
   so code that must not keep partial writes calls `end(ScopeEnd::Rollback)` on its error path. A
   scope end closes a stream with `Abandon`, which undoes its writes, so close each stream with the
   mode you mean first. A scope above a stream can only roll back, so a routine called per answer
   runs for its result and not its effect; an effect per answer needs the answers read as
   `OwnedValue`s, then `close(Commit)`, then the calls.
1. Keep type, effect, and purity systems in namespaced payloads. A `pure`, `IO`, or `closed` flag is
   advisory.
1. Refuse to export a live activation, choice stack, resume token, open stream, or local handle.
1. Treat validation failures as build failures: a frontend does not publish a descriptor its own
   emitter would not accept.

### 8.2 The VM and runtime guarantee

1. A published `ModuleId` resolves to one immutable verified artifact and one deterministic export
   table. Equal canonical bytes give equal ids.
1. Duplicate exports, missing imports, cycles, ABI mismatch, and unresolved references fail before a
   symbol becomes visible.
1. Handles are opaque, generation-checked, and context-bound. No ABI operation exposes a raw
   `CellRef`, VM pointer, or arena address on the consumer surface.
1. Argument shape, presence, and arity checks happen before callee effects. Defaults and bodies run
   in their declared scope.
1. A failed, cancelled, or over-budget call restores the arena and the VM tables to its own start,
   leaves its scope's earlier calls intact, and cannot leak a root (§7.5, §7.14).
1. Absence, end, failure, and cancellation are distinguishable without parsing text (§7.7).
1. A child call cannot exceed its parent's remaining budget, and usage is reported on success and
   failure (§7.8).
1. An ABI entry made while the VM is executing is refused (§7.9).
1. Serialization preserves reference roles and dimension names, and refuses local and live state.
1. Any unsupported or malformed form is refused by name; the VM never guesses a fallback.

## 9. Callable function and closure ABI

### 9.1 Routine descriptors

The descriptor is the common lowering target for VQL `def` and lambda, VLACE functions, VAgent
methods and fragments, Vicon procedures, VPL exports, and host routines. It records mechanisms, not
a language's type theory. The core tier has no value-class masks, contract references, or effect
requirements; those are extension payloads (§17).

```cpp
// Cell, Stream, and Groups are FramePortKind (V/vortex_vm.hpp:110). Ordinals are append-only. Slot
// is the compiler's raw operand slot of an InlineTemplate (ext.inline-templates, OAF-19).
enum class ParamClass : std::uint8_t { Cell, Stream, Groups, Slot };
enum class Presence : std::uint8_t { Required, Optional, Variadic };   // at most one Variadic, last
enum class ResultArity : std::uint8_t { ExactlyOne, ZeroOrOne };
enum class NamedActuals : std::uint8_t { Refuse, Accept };
struct DefinitionRef { std::uint32_t index; }; // rank position in M +d.module.definition (§6.2)

struct FormalParameter {
  std::optional<std::string> name;
  ParamClass cls;
  Presence presence;
  std::optional<DefinitionRef> defaultEntry; // evaluated in callee scope
};
// A Stream result port is one stream and must be ExactlyOne. A def with one is a Generator; a
// ClosureTemplate keeps its kind and its call returns Yielded (§7.6).
struct ResultPort { ParamClass cls; ResultArity arity; };
// The one core capture mode is the snapshot of membership: a lambda copies which cells it
// captured at creation and keeps their content live, which is what VQL does today. Deep copy,
// move, and scoped borrow have no frontend and no VM path, so they are reserved (§17).
struct CaptureSlot { std::string name; };
// Where a producing activation parks and what it wrote (§7.6). A Generator over a WingRoutine
// has one; a Generator over a FrameRoutine does not, because its results are materialized.
struct YieldPoint {
  DefinitionRef haltOp;                     // the Halt the activation stops on
  std::optional<DefinitionRef> outCell;     // the item cell; absent means the item is `true`
};

struct RoutineDescriptor {
  CallConvention convention;                 // §7.6
  std::vector<FormalParameter> parameters;
  std::vector<ResultPort> results;
  std::vector<CaptureSlot> captures;
  NamedActuals namedActuals{NamedActuals::Refuse};
  std::optional<YieldPoint> yield;
};
```

The entry of a routine is `Export::definition` and nothing else: there is no second field to
contradict it. The minimum and maximum formal counts and the variadic index are derived from
`parameters` and `presence` in `inspect`; they are not stored fields, so a descriptor cannot
contradict itself. A derived descriptor whose frame has `minFormalCount` zero (VQL's closures,
`V/vortex_vm.hpp:172`) maps every formal to `Presence::Optional` with no `defaultEntry`; an
`Optional` formal with no actual binds an empty stream on a `Stream` port and `Absent` on a `Cell`
port. Snapshot membership is the neutral name for what VQL does today; the mechanism is generic.

**The existing descriptors stay the executable truth.** `InvokeFrame`, `ApplyClosure`, and `RunCall`
keep reading the frame, closure, and fragment descriptor cells, so a second copy would have to agree
with the first forever. The ABI therefore does not store a `RoutineDescriptor` for them. It derives
one, and it reads the convention from **how the descriptor is stored**:

| Storage form of the descriptor                                                    | Convention it implies | Where the descriptor comes from                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                      |
| --------------------------------------------------------------------------------- | --------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| A. `+d.module.signature` is a reference cell naming a frame or closure descriptor | `FrameRoutine`        | `describe` reads the `d.vortex.frame` records and the closure descriptor (ports and kinds, presence cells, capture inputs, `ClosureCallMode::Contextual`, the `ClosureInputSource` list: `V/vortex_vm.hpp:110-186`; `V/vortex_closures.cpp:1299-1426`). `verify` rejects a module whose reference does not parse as one. A `Context` and a `Capture` input are bound by the runtime and are not formals; a presence-flag `Cell` port (a closure's `AppliedPresence` input) is folded into `Presence::Optional` and is not a formal; the captures are listed in `captures`; every other port is a formal.                             |
| B. no `+d.module.signature`, and the kind is not `Fragment`                       | `WingRoutine`         | The entry opcode's wings (`VortexCore::wingSlots`, `V/vortex_core.cpp:540`): input and output parameter cells. This is what `routineBindings_` holds today.                                                                                                                                                                                                                                                                                                                                                                                                                                                                          |
| C. the kind is `Fragment`                                                         | `Fragment`            | The existing fragment fields (`SystemDimensions::fragmentResult/Produced/Pure/Closed/Arity/Param`, `V/vortex_core.hpp:117-120`).                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     |
| D. `+d.module.signature` is a signature record                                    | the record's own      | A record holding `+d.module.convention` and `+d.module.named-actuals` as Int64 ordinal cells, and `+d.module.param`, `+d.module.result`, `+d.module.capture` chains. A parameter record has text for its name, `+d.module.class` and `+d.module.presence` ordinal cells, and an optional `+d.module.default` reference cell. A result record has `+d.module.class` and `+d.module.result-arity` ordinals. A capture record has text for its name. A `Generator` over a wing-bound graph stores `S +d.module.yield` on its symbol (§6.2): two reference cells, the `Halt` and optionally the out cell. `Host` routines use this form. |

A `Generator` or an `Initializer` uses form A or B by its convention. `PredicateSet` has no routine
descriptor at all; its `LogicDescriptor` is §9.4. `GraphEntry`, `View`, and `Data` have none. The
convention is therefore always stored or implied by the storage form, and `describe` returns it in
`RoutineDescriptor::convention`; `Export::routine` is a producer-side field that the builder
serializes into form D, and nothing reads it back.

**Validity.** A descriptor is valid only for the combinations below. Anything else is `Malformed`
with `MalformedDescriptor` at verify time. A `Generator` whose convention is `WingRoutine` must
carry a `yield`. `verify` walks from its entry along spin and control-target edges, following a
`Call` to its continuation and not into its callee, and requires that the walk reach `haltOp` and no
`Return`: a wing-bound entry runs on a cursor with no caller, where a `Return` pops nothing and ends
the cursor with a null pc (`V/vortex_vm.cpp:4305-4322`). An entry that fails either test, such as a
Vicon procedure body (§11.4), is `Malformed` and never an empty stream. Every other kind and
convention must not carry a `yield`.

| Symbol kind                                  | Allowed conventions                                 | Result                                                                                             |
| -------------------------------------------- | --------------------------------------------------- | -------------------------------------------------------------------------------------------------- |
| `Routine`                                    | FrameRoutine, WingRoutine                           | `Returned`; a `Stream` result port makes it a `Generator`, which `verify` enforces                 |
| `HostRoutine`                                | Host                                                | `Returned`                                                                                         |
| `ClosureTemplate`                            | FrameRoutine                                        | `Returned`, or `Yielded` for a `Stream` result port (VQL lambdas); callable after `createCallable` |
| `Fragment`                                   | Fragment                                            | `Returned`                                                                                         |
| `Generator`                                  | FrameRoutine (a `Stream` result), WingRoutine       | `Yielded`                                                                                          |
| `Initializer`                                | WingRoutine; no parameters, one result, no captures | status                                                                                             |
| `GraphEntry`, `PredicateSet`, `View`, `Data` | none (no routine descriptor)                        | via `run` (always `Yielded`), `query`, `readExport`                                                |

**Exports and payload blocks.** `Export` is the producer's record, taken by
`ModuleBuilder::addExport` (`module_builder.hpp`, so it may name a `CellRef`). The consumer sees the
same fields as the read-only `ExportInfo` that `describe` returns, without the payload root:

```cpp
struct PayloadBlock {                 // §6.2: a cell subtree plus an optional scalar-only part
  std::string namespaceId;            // "vql.data-bindings", "vpl.view", "vagent.declarations", ...
  std::uint32_t version;
  bool required;                      // an unknown required block refuses; an optional one is dropped
  zigzag::CellRef root;               // the record subtree's root cell (becomes a reference cell)
  std::optional<std::variant<std::string, double, std::int64_t, bool>> opaque; // no references
};
struct Export {
  ExportKey key;                      // a PredicateKey for PredicateSet, a name for every other kind
  SymbolKind kind;
  DefinitionRef definition;           // the entry, a position in the definition table; authoritative
  std::optional<RoutineDescriptor> routine;   // kinds that have one (table above)
  std::optional<LogicDescriptor> logic;       // PredicateSet (§9.4)
  std::vector<PayloadBlock> payloads;
};
```

`verify` rejects a `PredicateKey` on any kind but `PredicateSet` and a name on a `PredicateSet`.

### 9.2 Inline templates (`ext.inline-templates`)

Inline templates, `expandTemplate`, `CallConvention::InlineTemplate` (ordinal 4), `ParamClass::Slot`
(ordinal 3), and the template legality predicate are in
[`vortex-vql-scalar-extraction.md`](vortex-vql-scalar-extraction.md) (§3 and §4 there). They are not
part of the core tier. A module that names either enumerator requires the extension id
`ext.inline-templates` (§17) and is `Unsupported` without it, by name; a module that names one
without requiring it is `Malformed`. The machinery is card OAF-19, for niche cases; it landed with
no consumer in the tree (OAF-12b, conditional, would be the first).

### 9.3 Closure creation and calls

`createCallable` validates the capture count against the template's `CaptureSlot`s and takes the
snapshot of membership, the one core capture mode: a `Reference` capture is shared live, and a
scalar or text capture is copied into a fresh cell of the scope. It roots the result until its scope
ends. It takes the `InstanceHandle` so the closure binds a definite generation, and the `CallScope`
that the callable's handle belongs to. It wraps `CreateClosure`, and the closure dies with its scope
(§7.4).

A `CallableHandle` may be serialized only if its descriptor provides a portable recipe and every
capture is portable. A cyclic closure descriptor is refused; no feature depends on self-referential
closures. A call through a `CallableHandle` runs the same descriptor checks as a direct call.
Partial application is legal only when the frontend's capture mapping says so. Deep snapshot, move,
and scoped borrow are reserved (§17). No core descriptor field can name one, so the only spelling is
a required payload or extension record, and `verify` refuses a module that requires `ext.resources`
or `ext.migration` as `Unsupported` with an `ExtensionDetail`.

### 9.4 Logic exports

```cpp
enum class UpdateView : std::uint8_t { Snapshot }; // LogicalUpdate: OAF-40 appends it; Transactional: reserved (§17)
struct LogicDescriptor { UpdateView updateView{UpdateView::Snapshot}; };
```

A predicate export is keyed by `(functor, arity)` (§6.1), so `append/2` and `append/3` are different
exports of one package, and the key lives in `Export::key` only.
`resolve(set, SymbolRef{module, PredicateKey{...}})` is the entry point; the spelling `append/2` is
display only. Clause order is source order, as in current Vlog. A query returns a logic stream
(§7.6, §7.7); a missing predicate is `MissingSymbol`, distinct from the `End` of a predicate with no
solution. The descriptor has no cut field: `close(Commit)` is legal for every stream (§7.7).

`LogicalUpdate`, `Transactional`, and any mutable clause database are reserved until OAF-40 lands
(2026-12-14: the owner ruled that `assertz` and `retract` are needed). OAF-40 builds `LogicalUpdate`
with a clause database that is C++ memory owned by the root instance, read through `RelationNext`
and not through the arena, so it needs no write channel of the kind below
([`vprolog-dynamic-predicates.md`](vprolog-dynamic-predicates.md)); `Transactional` stays reserved
and unfunded. Vlog's undo is the arena's mark and release (`Z/vlog.hpp:10-20`), and `setValueBits`
trails its write (`Z/arena_manifold.cpp:2212-2216`), so a clause write made under a live choice
point is undone by backtracking, and an external effect staged under one would not be. Vprolog has
no assert or retract today (`grep -ri 'assert\|retract' X/vprolog` finds none; OAF-40 adds them). A
non-trailed write channel through the arena (a store publication outside the mark) would have to be
designed and priced first, and OAF-40 avoids it; until OAF-40 lands, a non-`Snapshot` view refuses
with `Unsupported`.

### 9.5 Views and data

A VPL `View` export's payload names origin, axes, reversed flags, bounds, enclosure, and
dependencies as a cell subtree with reference cells (§6.2); the ABI does not flatten it.
`ViewDescriptor` is that payload, not a core struct. A runtime without the VPL validator refuses it
by name. A returned view may not reference released scratch or an unpinned imported store. A `Data`
export is an immutable scalar or cell tree read with `readExport`, which returns a value or a copy
and never an alias (§7.3). VPL has no function export to read a view from, so every `readExport` of
a VPL view copies its tree, `O(tree)` cells a read, and the VPL owner prices that.

## 10. Authority and admission

The core tier adds no capability model. The existing admission record is `ActorGrant`, which
`MeshActorRuntime` obtains from an `Authorizer` before it spawns an actor (`V/mesh_actor.hpp:60-74`;
checks at `V/mesh_actor.cpp:163-168,265-270`). It carries `programRef`, `baseRef`,
`maxInstructions`, `maxCells`, `maxLiveCells`, `maxOutputBytes`, `maxSolutions`, `maxMailboxBytes`,
and a wall-clock `expiresAt` enforced at each pump (`V/mesh_actor.cpp:526,571`). This document
reuses it:

| `ActorGrant` field                | Module-backed actor                                                                                                                                                                           |
| --------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `programRef`                      | Adapter-defined (§6.10). A module-backed actor's adapter writes the root `ModuleId` hex, which commits to exact dependency ids, so the closure is pinned.                                     |
| `baseRef`                         | Unchanged.                                                                                                                                                                                    |
| `maxInstructions`                 | Actor-lifetime fuel. It is applied once at spawn and never refilled per turn (`V/mesh_actor.cpp:200-204,330-334`); per-turn ceilings are the executor adapter's (`V/mesh_actor.hpp:245-247`). |
| `maxCells`                        | The cell ceiling of `setExecutionLimits`.                                                                                                                                                     |
| `maxOutputBytes`                  | The scratch bytes of `setExecutionLimits`, and the largest result: capped at 32768, and a larger result becomes `ResourceLimit` and an `ActorDown` (`V/mesh_actor.cpp:622-624,674`).          |
| `expiresAt`                       | The only expiry. It is wall-clock; no arena or restart epoch is meant.                                                                                                                        |
| `maxSolutions`, `maxMailboxBytes` | Unchanged; applied by the adapter and the mailbox.                                                                                                                                            |

A failed actor turn reaches a remote caller as text only: `ActorDown` with the reason "execution
failed" (`V/mesh_actor.cpp:674`). A typed `Fault` does not cross the wire in ABI 1.0; the remote
caller sees "failed". Adding a typed failure field to `ActorDown` is a wire change that needs its
own version and proposal (U-Q3, deferred as OAF-22).

**Checkpoint and resume.** `checkpointView` requires the actor quiescent: no mailbox, no wakes,
`choiceDepth() == 0`, and `outstandingMarks() == 0` (`V/mesh_actor.cpp:898-922`). Under §7.5 that
means no open scope or stream. Resume re-admits under a fresh capability, builds a new
`WorkerContext`, and requires `grant->programRef == continuation->programRef`
(`V/mesh_actor.cpp:249,265-266,323-324`). Only state reachable from `stateRoot` survives. A module's
instance-private cells not reachable from it do not; an instance that needs state keeps it under
`stateRoot` or re-runs its initializer. The module generation is pinned by `programRef`, and resume
returns `MissingModule` if the receiving runtime lacks that `ModuleId`.

Capability requests, a per-module grant record, delegation, and revocation are reserved (§17). The
manifest in the core tier requests nothing and grants nothing.

### 10.1 Security invariants for frontends

- VQL `pure` does not authorize writes, and the contract executor gets no ambient arena access.
- VAgent closedness does not authorize actor spawn, graft, or learn; those stay VAgent policy.
- VPL view axes and dependency cells are not arbitrary arena read pointers.
- A Vprolog clause package cannot mutate another module's predicate database (updates are reserved).
- A debug or source-map consumer cannot read values it was not given (reserved with observability).

## 11. Exact frontend mappings

This section is normative for the migration. "Current" describes the tree at the revision date;
"target" is the required mapping. A future feature is named as future.

### 11.1 VQL

**Exports.** One compiled query is a module with a `GraphEntry` named `main`, whose outputs are
`CompilationResult::resultSlots` (§7.6). Every VQL frame has a `Stream` result port
(`X/vql/compile_call.cpp:1660`), so library mode exports selected named `def`s as `Generator`
symbols with the `FrameRoutine` convention, and a call returns `Yielded` (§7.6). It may also export
the whole query as a `GraphEntry`. A lambda is a `ClosureTemplate` whose frame has the same `Stream`
result port, so a call of it returns `Yielded` as well. A module that does not export the query
holds none of its code. `targetLibrary`, `CompilationOptions::moduleName`, and `symbolName` are
removed (`X/vql/compiler.hpp:156`).

**Which defs are exportable.** VQL definitions are source ASTs (`DefDeclaration` in `definitions_`,
`X/vql/compiler.hpp:999`) that the compiler lowers again at each call site, and a def's free names
are "captured from each call site's current scope" (`X/vql/frame_eligibility.hpp:33-70`,
`freeCaptureNames`). A def has a callable frame entry only when it is frame-eligible
(`reusableDefinitions`). An exported def must be frame-eligible and closed (an empty
`freeCaptureNames`). Otherwise export refuses by name with the analysis's `refusalReasons` text, and
the def remains reachable only from the module that declares it, lowered at each call site as today.
A def that steps a dynamic view is refused too, until the slots of its view routines are locals
(§6.4). An exported def is described by a closure descriptor over its frame, so its ambient context
port, capture ports, and presence flags are hidden and its other ports are the formals (§9.1). A
host calls it through `Context::invoke` with `Stream` actuals prepared as one-item streams (§7.6).
Because every port is a `Stream`, the call needs the VM's stream tables at its own LIFO depth.
OAF-12 and OAF-15 landed with the first depth only: one cursor owned the tables, and a call one
entry deeper (in a scope above an open stream or in a nested scope) failed as `Internal`. OAF-29
lifted it with PR-24 (§7.5 rule 8), and `VQLModuleTest.AStreamPortCalleeOneEntryDeeperYields` and
`.NestedStreamPortCalleesAtDepthTwoAndThreeYield` pin the exports at depth. A VQL module that calls
an import is not funded (U-Q4, deferred as OAF-23), and the core tier has no reference from one
module's code into another's (§6.4), so there is no `InvokeFrame` across modules. What else could
happen to a def that is not eligible is out of scope and deferred for later consideration (U-Q7).
OAF-15 adds one test per refusal reason.

**Calls and captures.** A frame-eligible def uses `InvokeFrame` and `ReturnFrame` with its existing
descriptor: hidden capture streams, presence bits, defaults, variadic groups, result ports. A
non-eligible definition stays inline under the existing compiler rules. `pure` and `weave` stay
frontend traits; `weave` excludes a def from reusable-frame eligibility. A VQL lambda uses
`createCallable` with the snapshot of membership (§9.3). Explicit actuals are evaluated before the
callee is entered, defaults run in callee scope and see earlier parameters, and a named-call check
completes before body effects. A `def` descriptor has `NamedActuals::Refuse`; a closure descriptor
has `Accept` (`design/vql-conformance.md:25,70`: runtime value closures support named actuals and a
final variadic; named arguments to a function are outside the accepted subset). A closure's presence
rule keeps the current empty-stream behavior for a missing argument.

**Session definitions.** `VQLEngine::publishUserDefs` overwrites by name:
`userDefs_[def.name] = def` (`X/vql/vql_engine.cpp:244-249`; map at `X/vql/vql_engine.hpp:416`).
That behavior is correct and is kept. Interactive use publishes nothing: a query compiles against
`userDefs_` and lowers a called def at its call site, exactly as today. A module is built from the
session only at export, as one module holding the current definition set, with **no dependency on
any earlier export**. Redefinition between exports changes the set; there is no collision, because
no earlier generation is imported. The session keeps one definition per name, as today. The
published session module has a fixed path and no dependents, so it publishes with
`replaceExistingPath`. The session host holds one snapshot. A VQL module holds closure descriptors,
runtime objects that a collection never moves (`V/reclaim_roots.hpp`), so an old generation is freed
only while no newer cell sits above it: the export compiles in an arena of its own (a refusal
changes nothing), retires the old generation and collects, and only then imports and publishes the
new one (retire before publish, `X/vql/session_module.cpp`). With no other handle naming the old
generation, an arena that exports and replaces 1,000 times stays flat. An instance or callable still
bound to the old generation makes the export the dependent case: the old body stays live, which is
what a closure compiled before a redefinition does today, and memory grows by one generation per
export until the host releases it (§7.14).

**Data bindings.** `mount`, query anchors, `local(...)`, named stores, and `contextCells` are data
bindings, not code dependencies. They are a `vql.data-bindings` payload block (a cell graph) and are
checked at export.

**Services.** A module containing `MatchContract` or `RequireContract` lists `vql.contract-executor`
(minimum version 1) in its service records. `VQLCompiler` and `QueryExecutor` install the executor,
implemented in `vql/` (`contract_executor.cpp`), on the VM they are given; composition roots install
it on mesh, parallel, and worker contexts (§7.9). Core sees the generic contract seam (PR-4);
`TypeExpr`, `ContractMatcher`, defaults, and diagnostics stay in VQL.

**Arithmetic.** Opcodes 58 and 65 stay VQL-owned under the default outcome of U-Q1. The conditional
extraction is in `vortex-vql-scalar-extraction.md` (§12).

**Persistence and mesh.** `exportToStore` lowers to module promotion with declared roots. A source
mesh worker compiles with the same installed services. A sealed artifact keeps its `meshRunnable`
opcode subset; a frame-using VQL module is never relabeled runnable.

### 11.2 VPL

A VPL program exports every name it sets as itself, and the value it ends with, when its last
statement sets no name, as `main` or the name `--view` gives. `modulePartsOf`
(`X/vpl/module_parts.hpp`) splits it: each export is a program of the statements it reads and its
value, compiled by itself, so entering one runs none of the others. An array is a `View` symbol; a
name that holds a function in braces, and a program that reads `⍺` or `⍵` unset, is a `Generator`
over its arguments. An export that does not compile, or holds a dimension, is left out with its
reason (`CompilationResult::leftOut`), and the module is refused only when none is left.
`targetLibrary` is removed (`X/vpl/compiler.hpp:32`). `CompiledBinding` and `VplView` lower to a
`vpl.view` payload block with origin, ordered axes, reversed flags, bounds, enclosure, and
dependency reference cells. The block is a record on VPL's own `d.vpl.view-*` dimensions
(`X/vpl/compile_module.cpp`) and is the export's definition; it is `required`, so a context
registers the schema (`registerPayloadSchemas`) before `finish` accepts the module. A
dimension-valued result has no cells and is refused by name. `initialBindings` are data bindings
(`vpl.data-bindings`), not imports. `sys:array` is an ordinary dependency. A view's dependencies
must be in the module closure, an explicit binding, or a portable reference; otherwise promotion
refuses. `Neg`, `Abs`, and `Not` always carry their operand: a rank operand, an empty one included,
takes the elementwise rank walk (`lowerMonadicArithmeticOnRank`), whose result is an empty rank, and
the zero-input scalar forms are refused after OAF-3. Transposed, reversed, bounded, enclosed, and
ragged views keep their axes and dependencies across module boundaries; an importing module never
receives a flattened vector or a padded rectangle.

### 11.3 VAgent

**Exports and imports.** A source unit's `module` path becomes a `ModulePath` backed by an exact
`ModuleId`. Agent, event, goal, predicate, and method declarations become exports of the matching
kind; declaration kinds and member ownership stay in a `vagent.declarations` payload block.
`std:agent`, `std:goal`, and `std:meta` are ordinary resolved modules. The checker's source catalog
(`design/vagent-module-checking-plan.md`) stays the authority for which exports are source-callable.
The checker's three-path gate (`X/vagent/checker.cpp:2791-2793`) is deleted only after general
resolution passes the same diagnostics.

Every `def` of the agent is a Fragment export. A `def` outside every agent is one of the agent's
too, and a copy of it goes to each skill and behavior that calls it (`X/vagent/desugar.cpp`); a unit
with no agent gets one, `$defs`, to hold them, which `vagent run` refuses to run. The computed
starting values of the agent's fields are a `def` of their own, `$start_fields`, which the agent's
creation calls, and which each `def` that reads such a field calls first when nothing has: an
importer runs no creation. A `def` that calls a capacity's method is left out with that reason.

Every event, record, predicate, question and capacity is a Data export with an optional
`vagent.declaration` payload: the declaration as cells (`X/vagent/interface.hpp`), a node for each
part, with the names of its types and of what it extends. A unit that imports one reads it back,
with each other declaration of the module that it names, and compiles as if it had declared them
itself, so it depends on nothing of that module at run time. Goals, skills, behaviors and agents
carry none, since their code belongs to their module.

**Hand-written projection.** VAgent does not call `exportSymbol`. It mints symbols itself
(`X/vagent/decls.cpp:116-125`), scans `+d.stdlib` and `+d.symbols` itself, treats the first
`+d.stdlib` member as its own module (`X/vagent/executor.cpp:226-231`,
`X/vagent/adapter.cpp:339-345`), resolves an event symbol by first match across every module
(`X/vagent/executor.cpp:62-71,229`; `X/vagent/meta.hpp:272-281`), and rewrites symbol ranks at run
time: `graft_*` and `learn_*` unlink a symbol and append a new one (`X/vagent/genesis.cpp:344-358`).
Under this design a published module's export table is immutable and committed by its `ModuleId`, so
run-time graft cannot edit it. A VAgent module is image code (§6.4), so graft and learn rewrite the
**instance image**, the instance's own copy, which is outside the `ModuleId`. As landed (OAF-16)
they rewrite the image's declaration table (below), not its `d.symbols` rank, so the ABI never sees
a grafted symbol (§6.7). A graft that should be shared, durable, or callable through the ABI
publishes a new generation, and OAF-16 prices generations per graft before choosing it for any hot
path. VAgent's first-match scans are replaced by the explicit own-module and import table (PR-17
lists the files).

**Fragments and calls.** `RunCall` and `RunResume` require a direct fragment head and
caller-bindable parameters. VAgent resolves a member call to the head at compile time: the member
pre-pass mints each agent `def`'s head before any body lowers, the callsite binds that head, and the
method's walk fills it in (`X/vagent/decls.cpp`, `emitMemberCall` in `X/vagent/compiler.cpp`). A
run-time `symbol +d.values -> head` read was the first plan, but VAgent validates only an opcode's
canonical shape and has no one-hop read in it (a three-input `Link` is not canonical and `Link` is
impure). The VM no longer follows symbol heads or skips `$owner` by name, and export's callee walk
(`V/program_export.cpp`) and `deriveFragment` (`V/module_descriptor.cpp`) dropped the same two
rules. A member head's trailing `$owner` stays off the descriptor's `+d.grab` chain; VAgent's full
signature, `$owner` included, is the `d.fragment-param` record chain the executor binds. `$owner` is
bound in the callee prologue from the caller's vars. A capacity's method is called the same way: the
callsite reads the head from the cell that `install` fills. The registers that a body reads after a
call are the rank `d.vortex.body-locals` on its descriptor; `RunCall` keeps them on the frame and
`Return` puts them back, so a body may call itself. Lineage shape was 5 since OAF-5 and is 6 with
these; a store of another shape is refused by number.

**Initialization and authority.** `genesis` and `$create` are the initializer's ordinary graph.
`verifyClosed`, purity, actor capabilities, and `graft_*`/`learn_*` stay VAgent policy; a closed
fragment bypasses nothing. Package upgrade is generation publication; state migration is a VAgent
validator (reserved, §17). A declared `var` is instance state because its `var.slot` holder is a
cell of the instance image: the template holds the declared initializer, hashed with it
(`X/vagent/decls.cpp:1925-1957`), and `storeVar` and `storeVarRef` write only the image
(`X/vagent/executor.cpp:588-625`; the static restatement at `X/vagent/compiler.cpp:2264` runs at
compile time, on the template).

**The agent and its image.** The root of the `vagent.declarations` payload block, which hangs on the
module's `Initializer` export (the builder has no module-level payload call and the initializer is
the one export every VAgent module has, so it is in `S_img`), is the module's **declaration table**
(OAF-16): a cell whose text is the module path, whose `+d.decl` rank holds every declaration symbol
(the hand-written shape VAgent kept on `d.symbols` before, which a partial walk does not follow and
`importCells` does not copy into an image), whose `+d.holder` reference names the agent, and whose
`imageRecord` record names the module's op record. The agent's state records are the declared
initial state that the template hashes. Today's lowering also hangs the agent under a directory
linked to `home` (`X/vagent/decls.cpp:1194-1211`), and every symbol reaches the agent through
`+d.holder` (`:1037-1047`), so a VAgent module's walk reaches `home` and its export is `Unresolved`
(§6.4). OAF-16 moves the registration out of lowering and into the runner, in this order.

1. The runner builds the module (`finish`), publishes it, and instantiates it in its ABI context. It
   reaches that context's arena through the `VortexVM &` that its `VmSetup` receives
   (`VortexVM::core()`, `V/vortex_vm.hpp:502`), which is how a producer touches the cells that
   `imageModule` names.
1. It reads the image's module cell with `imageModule` and the agent cell from the payload root.
1. **Registration on `home +d.dirs` is find-or-replace.** The fold under the context may already
   hold a directory: spawn's pinned fold, resume's rebuild, or a fold that an earlier cycle
   promoted. `agentCellOf` is "walked, never cached, so the read survives re-genesis"
   (`X/vagent/executor.cpp:44-46`), and `regenesisCycle` promotes the agent, whose `-d.agents` edge
   reaches its directory (`X/vagent/lineage.cpp:237`). The runner takes the first directory on
   `home +d.dirs`, or mints one at the tail if there is none, and never a second. If that
   directory's `+d.agents` rank has a head, the image's agent replaces it with
   `link(directory, +d.agents, POS, agent)`, followed by `link(agent, +d.agents, POS, second)` when
   a second member existed. Each link evicts from both ends, so the old head leaves the rank, the
   rank stays one chain, and spawned peers keep their order. `agentCellOf` and `directoryMembers`
   (`X/vagent/adapter.cpp:34-40`) then find the image's agent unchanged, and a spawned member still
   appends to the same directory. A context holds one registered image, because `agentCellOf`
   resolves to the first directory with enough members (`X/vagent/executor.cpp:52-55`).
1. It files three records on `home +d.vars`, as lowering filed `imageRecord` and `imageExtent`
   before OAF-16. `imageRecord` is the image's op record: a `d.image-ops` chain that names the
   image's op enumeration, in the shape of `finalizeProgramImage`. As
   landed it is a module cell that lowering writes and files on the declaration table by reference
   (the home record links it directly, and a cell has one `-d.values` end), so the image carries its
   own copy naming the image's ops; the runner has no cell map from `instantiate` to build one from.
   `ownModule` is a reference cell naming the image's module cell. `imageExtent` is the arena's
   `cellCount()` **taken after the instantiate, the registration, and the other two records**,
   counting its own scalar as lowering does (`X/vagent/decls.cpp:2044-2045`), because the image is
   minted after lowering and `regenesisCycle` treats a cell above the extent as state-side
   (`X/vagent/lineage.cpp:219-231`).
1. It seeds the lineage and spawns (below).

The actor contexts that `MeshActorRuntime` builds over the lineage fold
(`V/mesh_actor.cpp:188-190,323`; `apps/vagent/main.cpp:253,285`) have no `Context` and no image of
their own, so they read the module from the fold. The own-module scans run in those contexts
(`X/vagent/executor.cpp:226-231,253`; `X/vagent/adapter.cpp:322,339-345`) and receive nothing from
the runner. Today they take the first `+d.stdlib` member. By the order of two calls, read and not
run, that is `std:memoize` and not the agent's module: the context's `VortexStdLib` constructor
appends the 18 installers (`V/vortex_stdlib.cpp:46-50,83-101`) before `lowerProgram` appends the
agent's module (`X/vagent/decls.cpp:2014`), and a context over the fold finds them by text in that
order. Both scans therefore read the `ownModule` record with
`varsRecord(arena, core, programRoot, "ownModule", false)` and follow its reference cell to the
module and then to its declaration table (`ownDeclarations`, `X/vagent/module.hpp`), so a spawned or
resumed context finds the same table. OAF-16's first step confirmed the reading: the first
`+d.stdlib` member of a context that lowered a program was `std:memoize` (it is `std:contract` since
that module's removal), where a bare goal name does not resolve.

`regenesisCycle` promotes the agent cell into the lineage store every cycle
(`X/vagent/lineage.cpp:191-250`): that is the exception to "instances are never promoted" (§6.7).
VAgent state is persisted by its lineage store and not by a module package, and a resumed actor's
fresh image has its state restored by genesis from the fold (OAF-16's first step designs that
restore).

**Lineage seeding has one owner, OAF-16 with PR-17.** `seedProgramImage` (root `programRoot`, with
`d.dims` as an extra root) and `regenesisCycle` (root `agentRoot`, `commitShadowed`, a `durable`
list) promote roots that are not modules, so the module walk of §6.4 does not define their vouch
lists. They keep their roots and options. Each takes its vouch list from the collector that the
module walk uses, run as a plain edge walk from the root with no `followEdge` bound, in place of
`referenceHandles(arena)` (PR-7). They convert in OAF-16, not OAF-14: the module their roots reach
is the image registered there, and OAF-14 never meets a VAgent module that the primitive refuses.

**Teardown.** The registration is a link from `home`, a base-region cell, into the image, so a
collection roots the agent only under PR-21, which is required (U-Q18), and until it is removed the
agent stays rooted. Before `unload` the runner unlinks what it registered: the image's agent from
its directory (the replaced head is not restored), the directory from `home +d.dirs` if the runner
minted it, and the three `home +d.vars` records. `unload` then leaves the images as garbage (§6.7),
and the 10,000-cycle scenario of §16.1 includes a registered VAgent module.

### 11.4 Vicon

A Vicon program exports `main` and one stub for each named procedure (Vicon has no export marker, so
every procedure gets one; a marker is a later frontend decision). Every export is a `Generator` over
a `WingRoutine`, because every Vicon expression yields zero or more results
(`design/vicon-goal-directed-language.md:14`), and every export has the program's own yield point,
`YieldPoint{haltOp: VICON_HALT, outCell: resultCell}`, and resumes by failing: `Driver::resume`
fails the program's own `VICON_FAIL` (`X/vicon/driver.cpp:52-53`, `X/vicon/compiler.cpp:896`) and
the ABI fails the context's `goalFailOp()`, both `Fail` ops. `main` enters `CompiledProgram::entry`
through a `Nop` shell with no input wings, so no actual can land on an operand of the program's
first op. A procedure body is not an entry: it binds its parameters by `Bind` on the caller's
cursor, produces into its result cell, and jumps to one `Return`
(`X/vicon/compiler.cpp:182-195,898-900,927-931`), which with no caller frame falls through and ends
the cursor with a null pc (`V/vortex_vm.cpp:4305-4322`). A stub is the top-level expression
`p(a1, ..., an)` compiled with the program's own plumbing: a `Nop` shell whose input wings are the
argument cells (a `Nop` accepts any wings, `V/opcode_table.hpp:750-761`), the `Bind` chain, a `Call`
of `procTargets_[name]`, the `VICON_PROC_ENTRY` `Nop` that `emitCall` calls and that is spun to the
body (`X/vicon/compiler.cpp:828-833,914,936-937`), and the call's produce continuation, which copies
the result into `resultCell` and jumps to `VICON_HALT` (`X/vicon/compiler.cpp:828-870`). The items
of a stub export are what the program would print for that call, its produces and its `write`s in
order, because a `write` inside a body suspends at the same `Halt` (`:800-823`). `verify` requires
the walk of §9.1 to reach `VICON_HALT` and no `Return`, so a body entered directly, with or without
a `write`, is `Malformed`. `std:goal` is an ordinary dependency. Resume tokens stay VM-owned and
non-portable. A live resume token cannot be exported, meshed, or migrated. Recursive procedures
remain refused by Vicon policy. `until` reads `ChoiceDepth` at loop entry and passes it to `Cut` as
the barrier, as VAgent's `cut(depth, ...)` does, so the cut stays above any ABI scope (§7.5, OAF-3).
`Driver::start()` replacing a program is a restart, not a hot reload. Vicon has no store package
route today; module persistence is a later frontend card. As landed (OAF-17), a compiler built
`withExports()` emits the stubs and records every op it mints, and `Compiler::moduleOf` builds the
module, with the `std:goal` generation of the compiling core as its dependency by exact id. A
program suspended by `goalProduce` holds choice points, whose marks `build` refuses as `OpenScope`:
that is how a live resume state stays out of a module. A `global` is a stub of no arguments over a
procedure of its own, which works its initial value out once and answers it
(`X/vicon/compile_globals.cpp`). The variables of a module carry its path in front of their names,
since its code runs on the cursor of whoever calls it, and a procedure that reads a variable only
the top of the file sets is refused. A procedure named `main` collides with the `main` export and is
refused as `DuplicateExport`.

### 11.5 Vprolog

A program is a logic-package module. Each `(functor, arity)` is a `PredicateSet` export, so
`append/2` and `append/3` coexist. Clause cells stay on the shared Vlog `d.clause` representation in
source order. The private `predicates_` map is deleted and `getOrCreatePredicate` keys by arity
(`X/vprolog/compiler.cpp:20-31`). Queries return a logic stream: no solution is `End`, a hard fault
is `Failed`, and cut is `CloseMode::Commit`. The update view is `Snapshot` (§9.4). `std:logic` is an
ordinary dependency. As landed (OAF-17), `Compiler::moduleOf` builds it: one `PredicateSet` export
per key over its predicate cell, and the `std:logic` generation of the compiling core as the
dependency by exact id. Clauses with variables are module cells: the closure walk treats `d.vars` as
bookkeeping (OAF-16), and `importCells` leaves the rank's tail on a fresh cell of the destination,
since every new Vlog variable is linked at the tail and a link onto a published cell is a write to
it (§6.4). A query's candidates hold `std:logic`'s own predicates beside the module's, so a user
predicate with the key of a `std:logic` one (`append/3`) answers once from each; that is existing
Vlog behaviour, which OAF-17 does not change. A module is its clauses: `:- import` and
`:- signature` are the only directives, and any other, such as `:- initialization(main).`, is
refused in a program and in a module, since neither runs a goal of the file.

OAF-40 adds dynamic predicates (designed in
[`vprolog-dynamic-predicates.md`](vprolog-dynamic-predicates.md)): `:- dynamic foo/1.` marks a
predicate, whose export carries `LogicDescriptor{.updateView = LogicalUpdate}` and whose published
clauses are only its seed. `assertz`, `asserta`, `retract`, and `retractall` change a clause
database private to the root instance, which is read at run time with the logical update view
(ISO/IEC 13211-1 §7.5.4) and does not survive `unload`. Facts only; a predicate is declared before
it is asserted; `abolish/1` stays refused.

### 11.6 VLACE

A `Program` becomes a module with value and data-constructor exports. Type declarations and HM
schemes are a `vlace.types` payload; the ABI does not adopt HM. Parsed `ImportDecl`s become manifest
import bindings, replacing the current no-op lowering, and the source prelude becomes an explicit
dependency in place of a caller-prepended string. Lambdas and functions use the frame and closure
ABI. `letrec`, recursive definitions, and lazy thunks keep their frontend semantics; a thunk is a
callable or data value, and forcing it observes the call's budget and cannot re-enter a borrowed
arena. VLACE keeps its current recursion strategy and reports its depth limits; a tail-call mode is
reserved (§17). `IO` and `promote` lower to services, not ambient host access.

As landed (OAF-17), the code differs from that plan in these places:

- **Exports are `Data`.** `Compiler::moduleOf` lowers the program afresh over the compiler's core
  and VM (so the op enumeration is that program's code and the kernel frames it calls) and exports
  each top-level function as a `Data` export of its global, the forced thunk over the function's
  closure, and each data constructor as a `Data` export of a constructor record (name, arity on
  `+d.values`, field names on `+d.grab` then `+d.step`) carrying a `vlace.constructor` payload, so
  an importer tells the two apart by structure. There is no `vlace.types` payload: the type checker
  does not read imports yet. Amended 2026-12-23 (owner's choice): a function of one or more
  parameters is exported as its callable form, a `Generator` over a closure descriptor of a frame of
  its own (form A) that takes each argument as a stream of one evaluated value, applies the function
  to them, and answers a stream of the result evaluated to weak head normal form, a list as its
  elements each so evaluated in order and any other value as one item, so other frontends and
  `Context::invoke` call it. The function's lazy value rides on the export as a `vlace.value`
  payload, which a VLACE importer binds as it binds `Data`, so a call between VLACE modules stays
  lazy.
- **A lazy value is not exported.** A zero-parameter declaration is a thunk its first force writes,
  a live thunk, and is refused as `NotExportable` (a `CompileError` appended for it).
- **Imports resolve on the compiling core.** An `import` finds the module by exact path
  (`findModuleByPath`) and each export by its whole key (`resolveExport`); a plain import binds
  every export, `as C` binds `C.name`, a selective one only its names, and a constructor is declared
  unqualified (the parser has no `C.Some` form). A path no module has is `UnknownModule`, and a
  selected name the module lacks is `UnboundIdentifier` ("exports no …"). `import "std:xanadu"`
  binds nothing: those verbs are still the runtime's built-in table (§13.3).
- **The prelude is the module `std:fun`.** The first `import "std:fun"` on a core builds the prelude
  source as a module and publishes it there (`Compiler::installPrelude`); later imports find it. A
  program that does not import it does not see it.
- **An importing module links what it uses** (amended 2026-12-24, owner's choice of lazy shared
  values). A module build lowers each use of an imported value, a VLACE function's `vlace.value` or
  another module's `Data`, as a linked `LinkedValue` (extensions §9.3) whose binding the loader
  resolves, so the module's closure holds none of the dependency's cells and the value it reads is
  the same lazy value a plain import binds. A call of another frontend's code stays a `LinkedCall`.
  An importing module therefore requires `ext.linked-calls`, and its code runs only where a context
  links it: a VM with no value linker refuses the read by name.
- **A module's constants are lazy per instance** (amended 2026-12-24). A zero-parameter VLACE
  declaration is exported as `Data` whose definition and `vlace.value` payload are its suspended
  template thunk, which no code forces. Every read, the module's own and an importer's, takes the
  running instance's cell for it (`LinkedValue` with the `instance` flag); a blank cell becomes a
  suspended thunk whose code runs the template's, so the first force memoises in the instance and
  never writes the published module. A constant may be infinite (`nats = from 1`). A plain program
  that imports a constant prepares a scratch instance for it before the run (`abi::plainValueLink`).

### 11.7 Vlog and `std:logic`

Vlog is not given a module language. Its shared package is `std:logic`, with routines for logic
primitives and `PredicateSet` exports where a predicate package is intended. Terms, variables,
unification, clone ranks, `d.clause`, and choice and trail opcodes stay shared runtime mechanisms
used by Vprolog, VAgent, and Vicon. A solver written in Vortex is future work over this ABI and must
not be used to move clause-selection policy into C++.

### 11.8 Wildcard scenarios and what they constrain

The wildcard scenarios are probes, not a feature checklist. S01 to S12 were developed in detail; S13
to S18 are map-only rows and their consequences here are inferred from their titles. Each scenario
is a conformance and anti-overfitting constraint on the core tier. None is funded machinery. "Core
constraint" is a property the core tier must have today; "reserved" names a refusal and an extension
(§17).

| ID                                        | Core constraint                                                                                                          | Reserved extension                                              |
| ----------------------------------------- | ------------------------------------------------------------------------------------------------------------------------ | --------------------------------------------------------------- |
| S01 staging and macros                    | Generated artifacts obey the same identity, relocation, and validation. No compile-arena cell leaks.                     | Compile-time entries; cross-language macro execution.           |
| S02 effects and capabilities              | A manifest requests nothing and grants nothing. Admission is `ActorGrant`.                                               | Capability requests, grants, effect staging and outcomes.       |
| S03 linear and affine resources           | No native handle, file descriptor, or key hides in an Int64 or a cell payload.                                           | `ResourceHandle` with owner state and idempotent release.       |
| S04 dependent and gradual types           | Frontend type payloads are namespaced; a required validator absent refuses; missing, malformed, and failed are distinct. | Validator services; universal proof format.                     |
| S05 logic and generators                  | `(functor, arity)` keys; `End`, `Failed`, `Cancelled`, `Yielded` are distinct; LIFO streams.                             | Portable continuations; distributed OR search.                  |
| S06 arrays and views                      | View payloads carry axes and dependencies as references; no flat-vector coercion.                                        | Cross-frontend rank optimizer.                                  |
| S07 incremental and reactive              | Generations are immutable; a replaced generation does not rewrite a snapshot.                                            | Generation-aware caches; subscriptions.                         |
| S08 actors and mobile code                | Exact module closure by `ModuleId` in `programRef`; portable values only on the wire.                                    | Remote spawn, migration, multi-node scheduling.                 |
| S09 replay and time travel                | Publication and the module set are recoverable from the store at any microversion.                                       | Fingerprint, trace boundary, injected clock and random, replay. |
| S10 hot upgrade                           | Immutable generations; old activations keep their generation; draining is observable.                                    | State-migration entry; transparent migration.                   |
| S11 untrusted plugins                     | Verify before visibility; failed install is atomic.                                                                      | Sandbox profiles; per-instance quotas.                          |
| S12 FFI and native                        | `HostRoutine` for in-tree native stdlib; package `Native` kind refused.                                                  | Trusted-native descriptor; process boundary.                    |
| S13 separate compilation (map-only)       | Exact dependency pins and one resolver; no ambient search path.                                                          | Cross-language incremental linker.                              |
| S14 heterogeneous targets (map-only)      | Opcode ordinals are checked against the runtime's table at verify.                                                       | Additional native or GPU targets.                               |
| S15 debugging (map-only)                  | Faults carry `blame` and an optional frontend `source`.                                                                  | Debug events, source maps, redaction.                           |
| S16 quotas and multitenancy (map-only)    | Budget is the existing counters; a child cannot exceed its parent.                                                       | Memory, allocation, host-call, and effect counters.             |
| S17 streaming and cancellation (map-only) | `Cancelled`, `End`, `Failed`, and `Yielded` are distinct outcomes.                                                       | General async network runtime.                                  |
| S18 reentrant host callbacks (map-only)   | An ABI entry while the VM executes is refused (`Reentrancy`).                                                            | Independent-context callbacks and posted turns.                 |

## 12. Conditional extraction: `VqlAdd` and `VqlCompare`

The worked example, the primitive rows, the template legality predicate, the details of cards
OAF-12b, OAF-18, and OAF-19, PR-16's detail, and the sealed-artifact conformance row are in
[`vortex-vql-scalar-extraction.md`](vortex-vql-scalar-extraction.md). This section keeps the
decision record and the hooks that the core reserves.

**Decision record (U-Q1).** The `std:vql/add` template, as designed and measured, costs 7.5 to 11.5
times today's steps for `a + b` (the gate recommends at most 8 on the dearest path), grows one `+`
from 4 cells to 52, and cuts the sealed mesh artifact's capacity from 128 additions to 9 (a 512-cell
cap). It fails its gate. The default outcome is that opcodes 58 and 65 stay VQL-owned until a
cheaper design exists. OAF-12 lands the callable machinery without any template, and OAF-12b and
OAF-18 do not land.

**Hooks the core reserved.** Ordinals of `CallConvention` and `ParamClass` are append-only within an
ABI major (§6.2), so OAF-19 appended `InlineTemplate` and `Slot` without a major or minor change:
the extension id `ext.inline-templates` (§17) is the gate, and a runtime that has not enabled it
refuses a module that requires it, by name. The inline-template machinery is its own card, OAF-19,
which landed; OAF-12b would need it and stays conditional. PR-16 stays in the register as a
conditional entry (§14) for OAF-12b and OAF-18; OAF-19's part of it, the predicate, landed.

## 13. Migration from `targetLibrary`, `d.stdlib`, `d.symbols`, and frontend extensions

Each row removes the old behavior in the card that replaces it and refuses the old form by name. No
row describes a reader, alias, or forwarding layer for an old form (§2.4).

### 13.1 Common core

| Current mechanism                                                                | Target                                                                    | Rule                                                                                                                                                                                                                                                                                                                                                                                                              |
| -------------------------------------------------------------------------------- | ------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `findModule` text scan; `getOrCreateModule` first match                          | Id lookup plus a path index derived from the `d.stdlib` rank (§6.7)       | The public resolver loses first-match semantics. The two methods are deleted at the end of OAF-17.                                                                                                                                                                                                                                                                                                                |
| `exportSymbol(module, name, entry)` unconditional append                         | `ModuleBuilder::addExport`, which refuses a duplicate key                 | Callers: stdlib (120 sites), `X/vql/compiler.cpp:1452`, `X/vpl/compiler.cpp:1004`, and one test (`logic_relations_errors_test.cpp`). VAgent does not call it (§11.3). The old function is deleted after the last caller moves. Owners are in the caller-migration card below.                                                                                                                                     |
| `d.stdlib`, `d.symbols`, `d.values` cells                                        | Kept as the projection with the records of §6.2                           | A `d.stdlib` module that has no manifest and no `d.module.id` is refused by name and regenerated, not read.                                                                                                                                                                                                                                                                                                       |
| `routineBindings_` private map (88 assignments)                                  | A `WingRoutine` descriptor read from the entry opcode's wings             | The map becomes an execution cache rebuilt from the wings, not a second source of signature truth. The 21 `RoutineKind` rows become `HostRoutine` exports (§6.6).                                                                                                                                                                                                                                                 |
| `VortexStdLib::call` (spawn-and-run, `{}` on any failure, throws on live frames) | `Context::invoke`, returning `Result`, never throwing across the boundary | No fallback to compiler-internal operand slots. A `GraphEntry` runs through `Context::run`, which is `Yielded`. The `100` and `100000` literals go to settings (PR-15). Callers of the empty-vector contract are migrated, not shimmed.                                                                                                                                                                           |
| `VortexStdLib::resolve("module/symbol")` first symbol                            | `Context::resolve(set, SymbolRef)` and `resolve(set, path, key)`          | The joined string is deleted. About 150 call sites of `call`, `resolve`, and `has` change: 147 grep matches in `tests/` whose receiver names `stdlib`, and 5 in `U/vortex_host.cpp` (`:158,164,508-509,622`, including keymap action routing). If the owner wants to keep the one-string form for module paths that contain no `/` (every `std:` and `sys:` path), PR-10's fallback is to keep it for those only. |
| `bootstrap()` public, re-run per context                                         | Idempotent installer (PR-11)                                              | The two host calls (`U/vortex_host.cpp:151,156`) go; the constructor is the one installer.                                                                                                                                                                                                                                                                                                                        |
| `exportProgram`, `exportModuleToStore`, VAgent lineage seeding                   | One promotion primitive with a derived vouch list (§6.9)                  | Frontends choose roots and payloads; none keeps a private reference rewrite. The two exporters convert in OAF-14 and the lineage promotes in OAF-16 (§11.3).                                                                                                                                                                                                                                                      |

**Caller-migration card.** OAF-17 deletes `findModule`, `getOrCreateModule`, the unconditional
`exportSymbol`, the first-match `resolve`, and the empty-vector `call`, and its acceptance test is
that nothing in the tree calls them. That test cannot pass unless every caller has an owner, so the
owners are stated here and repeated in the cards of §15.

| Callers to migrate                                                                     | Count                      | Owning card                                                                                                    |
| -------------------------------------------------------------------------------------- | -------------------------- | -------------------------------------------------------------------------------------------------------------- |
| `exportSymbol` in `V/vortex_stdlib.cpp`, onto the installer's `addExport`              | 120 sites                  | OAF-8 (the installer seam)                                                                                     |
| `exportSymbol` in the VQL and VPL compilers                                            | 2 sites                    | OAF-15                                                                                                         |
| `exportSymbol` in `logic_relations_errors_test.cpp`                                    | 1 test file                | OAF-11 (PR-18)                                                                                                 |
| `call`, `resolve`, `has` in `U/vortex_host.cpp`                                        | 5 sites                    | OAF-8 (after OAF-7 moves the file; OAF-8 already edits it)                                                     |
| `call`, `resolve`, `has` in `tests/`                                                   | 147 lines                  | OAF-11: one fixture helper in `tests/support/` replaces them, and the card converts the call lines to it       |
| The `Context::resolve(set, path, key)` and `invoke` replacements those callers move to | declared in §7.2           | OAF-11                                                                                                         |
| Callers of the empty-vector `call`                                                     | within the 147 and 5 above | The card that owns the file, as above; OAF-17's acceptance is a `grep` of each deleted name returning no match |

OAF-8 is sized XL for this reason.

As landed (OAF-17), `VortexCore::findModule`, `getOrCreateModule`, and `exportSymbol` are deleted,
and so are `VortexStdLib::resolve`, `has`, both `call` overloads, the `map`, `filter`, and `fold`
overloads that took an op cell and ran it through `call`, and `setCallCycleBudget` (the root cycle
allowance is the context's `vortex.call.max_cycles`, §7.8). A grep for each name over `apps/` and
`tests/` finds only prose. The one engine caller of `call`, `Context::invoke`'s `Host` path, runs
`VortexStdLib::runHostRoutine`, which takes only a native routine's entry and answers
`std::expected` (`NotAHostRoutine`, `NoResult`) instead of an empty vector. The opcode table's
`rawCallRefusal` field had no reader left and is deleted with its strings, and so are the ten tests
that passed a raw opcode to `call`: no ABI entry runs a cell that is not an export. The five call
lines of `vortex_call_limits_test.cpp` call through the test fixture's context. The command bar's
`:call` (`zigzag_visualizer.cpp`), which this table did not list, calls `VortexHost::callRoutine`:
the export by the action's path, run as a native routine, and a wing routine refused by name.

### 13.2 VQL and VPL compiler options

`CompilationOptions::targetLibrary` becomes `CompilationOptions::module` (`ModuleBuild`): module
path and version and the selected exports; the data bindings are the compilation's own context cells
and initial bindings, and the resolved dependency table waits for source imports (OAF-23).
`ModuleBuilder` (`module_builder.hpp`) owns the builder. `VQLCompiler` clears its definition table
per compilation as before, and imports are filled from the manifest, not from session accident.
`VPLCompiler` uses the same builder with a `View` export. Session definitions follow §11.1:
interactive use keeps the overwrite map, and a module is built only at export.

### 13.3 Frontend-specific extensions

Each frontend's mapping is §11. The remaining deletions: `V/vortex_contracts.cpp` stops including
VQL headers (`:8-9`, PR-4), `vagentValidates`, `impure`, and `$owner` leave the VM (PR-2, PR-5),
Vicon's `d.scan` becomes stdlib-owned, and VLACE's hard-coded `std:xanadu` and effect builtin tables
become declared dependencies when their packages exist.

### 13.4 Mesh and host

`mesh_evaluator` keeps artifact validation and generic execution. The source compilers, the VPL,
Vprolog, and VLACE materializers, and the per-language token checks moved above it into
`X/frontend_runner.{hpp,cpp}` (OAF-6). `Frontend` stays in `V/mesh_evaluator.hpp` as the job wire's
tag, because `ImmutableJob` carries it and the job codec, `MeshHost`, and `FutureScheduler` stay in
the core; the core names no front end, and each non-`Vortex` tag runs through a `SourceFrontend` in
a `SourceRoutes` table that the composition layer installs. `Frontend` numeric values, mesh job
fields, and `xanadu-vortex-instructions` version 1 are preserved. A byte-comparison test
(`tests/xuzz/mesh_wire_golden_test.cpp`) proves the move did not change artifacts, job encodings, or
result graphs.

**Where `VortexHost` goes.** `VortexHost` includes `vpl/execution.hpp`, `vprolog/compiler.hpp`,
`vql/compiler.hpp`, and `vql/vql_engine.hpp` (`U/vortex_host.hpp:30-34`), so it is a multi-frontend
composition root, not a UI class. It installs `std:ui` and `std:bridge`, which move to
`apps/common/ui/` below, and registers native routines against those symbols
(`U/vortex_host.cpp:169-176`), so it has to sit above them. Its includers outside tests are
`apps/xuzz/xuzz_app.cpp` and `apps/common/ui/slice/zigzag_visualizer.hpp:13`, which uses it in its
public API. The layer rule (`AGENTS.md`): `apps/common/xanadu/` never includes `apps/xuzz/` or
`apps/common/ui/`, and `apps/common/ui/` may include `apps/common/xanadu/`. Moving it to
`apps/xuzz/` would make `apps/common/ui/slice/zigzag_visualizer.hpp` include `apps/xuzz/`, which is
illegal. The legal destination is **`apps/common/ui/vortex_host.{hpp,cpp}`**: both includers may
include it, and nothing in `apps/common/xanadu/` includes it. The 55 `tests/xuzz` files that include
it update their path, with no forwarding header. `xuzz_test` is "deliberately engine-only at link
time" and links `$(XUDU_CORE_OBJS)` plus an explicit list of UI objects (`Makefile:1054-1057`, where
`lens_file_picker.o` is the precedent), so the moved object joins that list; the `Makefile` is in
PR-8. `tests/xuzz/engine_layer_boundary_test.cpp` (added by OAF-7; OAF-10 extends it) fails if
anything under `apps/common/xanadu/` includes `apps/common/ui/` or `apps/xuzz/`, resolving relative
includes too.

**Where the UI modules go.** `buildUiModule`, the UI action lists of `buildNavModule`,
`buildBridgeModule`, `buildXuzzModule`, and `buildXuduModule` (`V/vortex_stdlib.cpp:116-121`) leave
the core stdlib. The `Acknowledge` action lists of `std:nav` move with them. The three native hop
and jump routines of `std:nav` (`NavHopHead`, `NavHopTail`, `NavJumpHome`,
`V/vortex_stdlib.hpp:91-130`) stay, as do `std:zigzag`, `std:goal`, and the other core modules.
Shared UI and bridge modules go to `apps/common/ui/vortex_stdlib_ui.*`, installed by `VortexHost`.
The `std:xuzz` and `std:xudu` catalogs go to `apps/xuzz/`, installed by `xuzz_app` at startup
through the public installer. As landed (OAF-8), the moved `std:nav` action list is its own module,
`std:nav-actions`, because a second module at the `std:nav` path would replace the core one in path
lookup (§6.7); the host still dispatches those keymap actions by name. The 13 cell actions of
`std:zigzag` (`save_store`, `insert_cell_x_pos`, ...) followed later as `std:zigzag-actions`, for
the same reason, and `std:zigzag` keeps its seven cell routines. There is no `std:xudu` module: its
catalog held the same exports as `std:xuzz`, the digest does not read an instruction's display
label, so both hash to one id, and one id is one module (§6.7). The keymap already reads every
`std:xudu` action as its `std:xuzz` one (`X/system_docs.cpp`).

## 14. Proposal Register

Every change to an existing engine, core, stdlib, VM, arena, store, mesh, or runtime file is an
entry here, and every entry needs owner approval. A change that can live in a caller or compiler is
not in this register; those frontend files are listed at the end of the section. "Why not in the
caller" is the argument that the change cannot live there. "Fallback" is what happens if the owner
declines. Entries are `PR-1` to `PR-24`, and `PR-25` to `PR-32` (the extension round: `PR-25` to
`PR-30` approved 2026-12-14, `PR-31` and `PR-32` pending owner approval) are in
[`vortex-module-abi-extensions.md`](vortex-module-abi-extensions.md#13-proposal-register-pr-25-to-pr-30);
the number is only an index. `PR-21` and `PR-22` are required (U-Q18), `PR-23` is the one change
that module packages need (§6.8), `PR-24` was added after the cards landed (OAF-29, owner-approved
2026-12-14), and `PR-20` covers all eighteen cell-keyed tables.

| PR    | Cards                                                                                 | Existing files touched                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                              | Why it cannot live in the caller or compiler                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        | Price                                                                                                                                                                                                                                                                                                                                                                                                                                          | Fallback if declined                                                                                                                                                                                                                                                                                                                                                                  |
| ----- | ------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| PR-1  | OAF-1                                                                                 | `V/opcode_kind.hpp`, `V/opcode_table.hpp`, `V/vortex_vm.{hpp,cpp}`, `V/vortex_string.cpp`, `V/program_export.cpp:363-369`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                           | Opcode identity and the mask special case are core facts                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                            | Rename five `Vql*` rows (64, 66, 68, 76, 96) and `Family::VqlScalar`; ordinals unchanged; no format change; no fixture moves, since `group_opcode_transcript.txt` names steps, not opcodes                                                                                                                                                                                                                                                     | Keep the `Vql*` names; §12 uses them already, so nothing else depends on the rename                                                                                                                                                                                                                                                                                                   |
| PR-2  | OAF-2                                                                                 | `V/opcode_table.hpp` (remove `vagentValidates`, `impure`, `vagentCanonicalIn/Out`), `X/vagent/meta.cpp:123-154`, new `X/vagent/opcode_policy.hpp` (the 59 validatable and 7 impure kinds)                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                           | The policy fields sit in `OpcodeInfo`, a core row                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   | VAgent tables must stay cell-for-cell identical; tested, not assumed. The seven `impure` rows all carry `sourceMutatingFrom`, which stays and is the core structural-write test (§9.2), so no exclusion is lost                                                                                                                                                                                                                                | Leave VAgent policy in `OpcodeInfo`; then §9.2's predicate may not read `impure` either, and uses `sourceMutatingFrom` alone                                                                                                                                                                                                                                                          |
| PR-3  | OAF-3                                                                                 | `V/opcode_table.hpp` (`Neg`, `Abs`, `Not`, `Cut` forms), `V/vortex_vm.{hpp,cpp}` (strict one-input `Cut`; a cut floor, one `std::size_t` that `cut(barrier)` clamps to, set at each call entry and `pull`), `V/mesh_evaluator.cpp`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  | The VM and mesh acceptance must agree with the corrected descriptor, and the floor is read inside `cut`, which a caller cannot intercept                                                                                                                                                                                                                                                                                                                                                                                                                                            | VPL, Vicon, and stdlib emitters change in the same card (Vicon `until` captures `ChoiceDepth`, §7.5); malformed forms refuse; no format change; one field and one `std::max` in `cut`                                                                                                                                                                                                                                                          | Keep the legacy forms and their refusals documented. Without the floor, `verify` refuses a `Cut` whose barrier is a constant or has no producer and accepts a `ChoiceDepth` output or an `Add` or `Sub` of one with a constant (§7.5); the guarantee weakens to "no literal cut crosses a scope"                                                                                      |
| PR-4  | OAF-4                                                                                 | `V/vortex_contracts.cpp:8-9`, `V/vortex_vm.hpp` (`setContractExecutor`), `X/vql/execution.cpp`, `X/vql/compiler.cpp` (the `VQLCompiler` constructors install the executor); a `VmSetup` parameter in `V/mesh_actor.{hpp,cpp}:190,323`, `V/spool_mesh.{hpp,cpp}:113`, and `V/or_parallel.{hpp,cpp}:412`; composition roots that call the helper: `U/vortex_host.cpp:150` and the host's `primary_`, `X/quoted_structure.cpp:358`, `apps/vagent/main.cpp:135`, `apps/vquery/main.cpp:431,717`, `apps/vqueryc/main.cpp:120`; and the 37 test files that run a contract opcode on a VM no compiler touched (measured, §7.9)                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                             | The VM runs VQL policy through direct includes, and the mesh runtime files create VMs that run sealed VQL with no compiler in sight; they cannot call a `vql/` helper without adding the include edge this entry removes                                                                                                                                                                                                                                                                                                                                                            | One executor pointer per VM; three mesh files gain one `VmSetup` parameter and no `vql/` include; a missing executor fails by name; `worker_context.hpp` gains no VQL include; the 37 test files install through one `tests/support/` helper                                                                                                                                                                                                   | Keep the VQL include and record it as layering debt                                                                                                                                                                                                                                                                                                                                   |
| PR-5  | OAF-5                                                                                 | `V/vortex_vm.cpp:3873-4037` (`RunCall`/`RunResume`), `X/vagent/records.hpp:150`, `X/vagent/compiler.cpp`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                            | The VM follows symbol heads and skips `$owner` by name                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                              | VAgent lineage shape 4 becomes 5; old lineages are refused by number                                                                                                                                                                                                                                                                                                                                                                           | Keep the VAgent special case in the VM                                                                                                                                                                                                                                                                                                                                                |
| PR-6  | OAF-6                                                                                 | `V/mesh_evaluator.{hpp,cpp}`, `V/mesh_jobs.*`, `V/mesh_host.*`, `V/mesh_actor.*` (the VAgent `P16` ceremony coupling, `V/mesh_actor.hpp:260-273`); `SyntaxLimits::tokens` split into an artifact cap and a parser bound (`V/mesh_evaluator.hpp:26-30`)                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                              | Source-language switches sit inside the mesh core: `ImmutableJob` carries a `Frontend` and `MeshHost` decodes and dispatches on it (`V/mesh_jobs.hpp:18-25`, `V/mesh_host.cpp:377-384`)                                                                                                                                                                                                                                                                                                                                                                                             | Code move; wire bytes unchanged, proven by a byte-comparison test; no `ImmutableJob` field added                                                                                                                                                                                                                                                                                                                                               | Keep as is; layering debt, and the artifact cap stays the parser's token bound                                                                                                                                                                                                                                                                                                        |
| PR-7  | OAF-11, OAF-14                                                                        | `Z/arena_manifold.{hpp,cpp}` (`PromotionBudget::followEdge`, consulted before the walk discovers a `pos` or `neg` neighbour, `:3176-3206`, and for a relocated handle's target, `:3146-3151,3178-3188`; a borrowed `function_ref` over `(from, optional dimension, direction, to)`), `V/vortex_stdlib.cpp:3553-3791` (both exporters call `Store::sliceGenesis` on a destination with no home and pass the arena's dimension rank as `carriedDimensions`; the importer is factored into `importCells` in `module_loader`, which takes the caller's dimension list, maps each dimension by name, copies no `d.dims` or `d.stdlib` link, reads a base or an arena, and returns the module cells and the cell map, §6.9), `V/vortex_stdlib.hpp:597-600`, `U/vortex_host.cpp:579,698-715`, `V/program_export.cpp`, and `tests/xuzz/vortex_stdlib_test.cpp:755` (seeds its store)                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        | The promote walk follows every link, so a module on the shared `d.stdlib` rank cannot be bounded by a caller; and three roads vouch reference cells by three rules                                                                                                                                                                                                                                                                                                                                                                                                                  | One predicate call per discovered neighbour and per vouched handle; a caller that passes none pays one branch. One closure walk, linear in the closure size, run before the promote and supplying the vouch list. The promotion bound becomes a setting. One `Store::setLink` after the promote writes the publication link; the six importer callers write it themselves. `finish` no longer promotes (§6.9)                                  | The loader builds the generation directly with `Store::makeCell`, `setLink` and the other `make*` calls in an order it controls (duplicating the emission switch at `Z/arena_manifold.cpp:3515-3561`); each road keeps its rule and "one primitive" weakens to "one typed vouch interface, three callers"                                                                             |
| PR-8  | OAF-7, OAF-8                                                                          | `U/vortex_host.{hpp,cpp}` (moved from `V/` by OAF-7), `V/vortex_stdlib.{hpp,cpp}` (installer seam; UI, Xuzz, bridge modules out), `Makefile` (the `xuzz_test` link line, `:1054-1057`)                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                              | The stdlib's installer and the host's composition root are core files, and the layering rule forbids the UI modules living in `apps/common/xanadu/`                                                                                                                                                                                                                                                                                                                                                                                                                                 | `group_opcode_transcript.txt` regenerated; worker-start latency measured (gate, §7.10); the 55 tests that include the host change their path and `xuzz_test` links one more object                                                                                                                                                                                                                                                             | Leave UI modules in the stdlib and the host where it is                                                                                                                                                                                                                                                                                                                               |
| PR-9  | OAF-9                                                                                 | `X/segmented_ops_spool.hpp:85-97`, `V/vortex_core.hpp` (`SystemDimensions`), `V/vortex_vm.cpp`, fixtures                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                            | Frontend-only dimensions are in core genesis                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        | Conditional ops format 8 to 9; bump only if the persisted core-genesis shape changes; all binary fixtures regenerated if so                                                                                                                                                                                                                                                                                                                    | Leave the frontend dimensions in core                                                                                                                                                                                                                                                                                                                                                 |
| PR-10 | OAF-11, 15, 16, 17                                                                    | `V/vortex_core.{hpp,cpp}` (`findModule`, `getOrCreateModule`, `exportSymbol`), `V/vortex_stdlib.{hpp,cpp}` (`resolve`, `has`, `call`, `routineBindings_`, `RoutineKind`), `X/vql/compiler.cpp:1452`, `X/vpl/compiler.cpp:1004`, `U/vortex_host.cpp`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                 | First-match resolution and unconditional append live in the engine; the resolver and builder must live below every frontend                                                                                                                                                                                                                                                                                                                                                                                                                                                         | About 150 call sites of `call`, `resolve`, and `has` change (§13.1 names their owners); per-export kind scalar; one reference cell where a definition has several exports                                                                                                                                                                                                                                                                      | Keep first-match resolution private to `std:*` bootstrap and route only non-`std:` modules through the loader; keep the one-string `resolve` for `/`-free module paths                                                                                                                                                                                                                |
| PR-11 | OAF-11, 8                                                                             | `V/vortex_stdlib.{hpp,cpp}` (`bootstrap`, `bootstrapCells_`), `U/vortex_host.cpp:151,156`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                           | The duplicate-append is in the stdlib constructor path and the host's two extra calls                                                                                                                                                                                                                                                                                                                                                                                                                                                                                               | A path and `ModuleId` check before building; `WorkerContext` is not reordered (§7.14); `bootstrapCellCount` becomes a property of the installed generation; test: one export per `(module, symbol)` after a host plus one worker context                                                                                                                                                                                                       | Keep first-match resolution to hide the duplicates, and forbid a duplicate-refusal rule for `std:*`                                                                                                                                                                                                                                                                                   |
| PR-12 | OAF-11                                                                                | `X/vagent/lineage.{hpp,cpp}` (`kGenesisDimensionNames`, `dimensionVocabulary`), `V/vortex_core.cpp` (module dimension minting)                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                      | The lineage filing sweep enumerates a fixed vocabulary and would leave `d.module.*` as arena-side twins                                                                                                                                                                                                                                                                                                                                                                                                                                                                             | 33 dimension names filed (listed in §6.2 and §9.1); minting only with no mark outstanding                                                                                                                                                                                                                                                                                                                                                      | Refuse module publication in a forked lineage                                                                                                                                                                                                                                                                                                                                         |
| PR-13 | OAF-11                                                                                | `V/vortex_core.hpp:247-336` (`FaultKind` and `ContractViolationKind` move to the new `V/fault_kind.hpp`, and `FaultKind` gains `PublishedWrite` (§7.7); `ExecutionResult::stopped` and `steps`), `V/vortex_vm.cpp` (the stop-token exit and each return of `run`, `:5658-5754`); `ExecutionResult::budgetDimension` is PR-19's, in the same header                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  | `End`, `Failed`, and `Cancelled` are not distinguishable from an `ExecutionResult` that carries two kinds, and the consumer header cannot include the engine header that holds them                                                                                                                                                                                                                                                                                                                                                                                                 | Header split with no behavior change; one flag set at one site; one counter assignment per return of `run`; the 596 other sites stay untyped                                                                                                                                                                                                                                                                                                   | The ABI reports `Internal` for every VM failure, and `module_abi.hpp` defines its own `FaultCode` with an explicit mapping (giving up "one enum"). The rows that weaken are listed in §7.7                                                                                                                                                                                            |
| PR-14 | OAF-11                                                                                | `V/vortex_vm.{hpp,cpp}` (`executing_` depth, accessor), `V/vortex_stdlib.cpp:610-616`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                               | A service calling back into the VM is only stoppable where the VM holds the flag                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                    | One increment and one decrement per `step`, measured by the OAF-11 benchmark; one compare per ABI entry                                                                                                                                                                                                                                                                                                                                        | Services get no `Context&` or `VortexStdLib&`, by review; §16 drops the reentrancy row                                                                                                                                                                                                                                                                                                |
| PR-15 | OAF-11                                                                                | `V/vortex_stdlib.cpp:810,829,847` (literals), `X/system_docs.{hpp,cpp}` (fourteen keys, §7.8)                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                       | The literals are in core routines and the setting names are in the settings table                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   | Fourteen documented defaults, five of them the root budget; the `100` cap rises to the VM default 100000                                                                                                                                                                                                                                                                                                                                       | Keep the literals and document them as fixed ceilings (violates the no-arbitrary-ceilings rule)                                                                                                                                                                                                                                                                                       |
| PR-16 | OAF-12b, OAF-18 (conditional); OAF-19 (the legality predicate, unfunded as to timing) | `V/opcode_kind.hpp`, `V/opcode_table.hpp`, `V/vortex_vm.{hpp,cpp}`, `V/vortex_string.cpp`, `V/vortex_comparison.{hpp,cpp}`, `X/vagent/meta.cpp` (detail: extraction document §7)                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                    | The primitives need VM acceptance and mesh metadata; retiring 58 and 65 edits their rows. Not funded under the default outcome                                                                                                                                                                                                                                                                                                                                                                                                                                                      | New opcode rows. As designed `a + b` fails its gate (§12)                                                                                                                                                                                                                                                                                                                                                                                      | Keep 58 and 65 as VQL-owned extension opcodes and do not land OAF-12b. This is the default outcome (U-Q1)                                                                                                                                                                                                                                                                             |
| PR-17 | OAF-16                                                                                | `X/vagent/genesis.cpp:344-358`, `X/vagent/decls.cpp:116-125`, `:1194-1211` (lowering stops registering a directory on `home`), and `:2035-2048` (the image records move to the runner), `X/vagent/decls.hpp:64-71` (the `directory` field, which lowering no longer fills), `X/vagent/executor.cpp:62-71,229` and `:226-231`, `X/vagent/adapter.cpp:339-345` (the own-module scans read the `ownModule` record), `X/vagent/meta.hpp:272-281`, `X/vagent/lineage.cpp:98-125,215-240` (both lineage promotes take the collector's vouch list), `apps/vagent/main.cpp:127-146` (the runner: ABI context, find-or-replace registration, the three `home +d.vars` records, teardown before `unload`), and the three suites that read the directory (`tests/xuzz/vagent_decls_test.cpp`, `vagent_executor_test.cpp`, `vagent_adapter_test.cpp`)                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                           | Run-time graft rewrites the published symbol rank, and event lookup is a first-match scan across every module: both read and write the core rank                                                                                                                                                                                                                                                                                                                                                                                                                                    | Graft and learn rewrite the instance image's symbol rank, or publish a generation per graft (priced in OAF-16); four hand-written projections move to the explicit own-module and import table; `var.slot` state needs no change because it lives in the image; the directory registration moves from lowering to the runner, and the two lineage promotes convert here and not in OAF-14 (§11.3)                                              | Keep graft rewriting the rank, keep first-match event lookup, and refuse module publication for agent lineages                                                                                                                                                                                                                                                                        |
| PR-18 | OAF-11                                                                                | `V/logic_relations.cpp:53-87`, `tests/xuzz/logic_relations_errors_test.cpp:263-296`, `V/vortex_stdlib.cpp:2796-2889` (`renderTerm` made iterative), `V/logic_compile.hpp:65-76` (`PredicateKey` and its hash move to `V/predicate_key.hpp`, which `logic_compile.hpp` includes; `FrameLimitScope` and the cycle test `isCyclic` of `V/logic_compile_core.cpp:230-251,277-308` are declared there, moved out of the anonymous namespace with the constants they read, `kLogicMaxFrameDepth`, `kLogicMaxLocalsPerFrame`, `kLogicMaxDescriptorRecords` (`:44-56`) and `kCyclicText` (`:310`))                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                          | The relations read `+d.values` directly as the entry op, the first-slash test pins the opaque-name rule, and the consumer header needs the key without the engine headers                                                                                                                                                                                                                                                                                                                                                                                                           | Reader follows an export's reference cell where one exists; the test keeps its `a/b` and `m,1` cases; a move of `PredicateKey`, `FrameLimitScope`, `isCyclic`, and the four constants they read, with no change to users; the context needs `FrameLimitScope` for `query` (§7.8) and the cycle test for `renderTerm` (§7.3)                                                                                                                    | Keep exports of unique definitions direct links, and refuse sharing; the ABI defines its own key type and converts                                                                                                                                                                                                                                                                    |
| PR-19 | OAF-11                                                                                | `Z/arena_manifold.hpp` (`scratchLimit()`, `scratchBytes()`, `setScratchLimit(std::optional<std::size_t>)`, and `setAllocationLimitForTesting` renamed to a production `setCellCeiling(std::uint32_t)`, 14 test uses in five files; `:707-742,1414-1417`), `Z/arena_manifold.cpp:2036-2056` (the cell-ceiling throw becomes a `BudgetExhausted` with the same text; the fuel and scratch throws name their dimension), `Z/budget_exhausted.hpp` (`BudgetDimension`, an optional member, a second constructor), `V/vortex_core.hpp:277-336` (`faultOf` returns `{kind, dimension}`, `ExecutionResult::fault` takes it, and `budgetFailure` takes a dimension), `V/vortex_vm.cpp` (the 17 `faultOf(error)` sites, 14 `.fault =` initializers and three `Refusal{}` returns, and the cycle stops at `:1391,5756`), the four other `maxCyclesMessage` stops (`V/vortex_apply_lens.cpp:26`, `V/vortex_apply_shape.cpp:138`, `V/vortex_shape_project.cpp:48`, `V/vortex_streams.cpp:247`), `V/vortex_contracts.cpp:191`, `V/vortex_resume.cpp:104`, `V/vortex_frames.cpp:474-475` (the depth stop), `V/vortex_closures.cpp:807,838-840,868-870,1261` and `V/vortex_vm.hpp:179-181` (`ClosureDescriptorError` gains a `fault` member: the two lifetime closure-cap stops become typed `Budget`, the catch at `:868-870` keeps the fault instead of dropping it, and `CreateClosure` forwards it); each names its dimension where it has one | `scratchLimit_` and `scratch_` are private and `setExecutionLimits` overwrites all three limits; the only cell-ceiling setter is named `...ForTesting`; a caller cannot restore a parent's unlimited scratch; the plain `std::runtime_error` at the ceiling types as no fault (`faultOf`, `V/vortex_core.hpp:277-282`); and `BudgetExhausted` carries no dimension, so `BudgetDetail` could not be produced                                                                                                                                                                         | Four inline accessors, one enum, one constructor, ten typed sites (three arena, six cycle, one depth), and the two closure-cap stops with one new member; `BudgetExhausted` stays a `std::runtime_error` and the cell message is unchanged, so `tests/xuzz/arena_federation_test.cpp:1266` still passes; no hot-path change                                                                                                                    | The ABI reports `scratchBytes` as unlimited and unmetered, a cell-ceiling stop as `Internal`, and every `BudgetDetail` as `nullopt`; it sets `cells` through `setExecutionLimits` only for a context no actor owns, because any scratch value other than the grant's `maxOutputBytes` overwrites its cap (`V/mesh_actor.cpp:200-204`); §16.1 drops those cases from the "Budgets" row |
| PR-20 | OAF-11                                                                                | `V/vortex_vm.{hpp,cpp}`, `V/vortex_resume.cpp`, `V/vortex_bindings.cpp:175-187,298-330,656-670`, `V/vortex_streams.cpp:44-47,615-641`, `V/vortex_frames.cpp:563-598`: `VORTEX_VM_CELL_TABLES(X)` declares the 18 rows (19 members) of §7.14 once, and generates the sites listed below the table; `pruneAssemblyState`, `forgetCells(std::span<const CellRef>)`, and `rekeyAfterReclaim(const Reclaimed &)` walk it                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                 | The containers are private (`V/vortex_vm.hpp:1015-1075`); a `ChoicePoint` restores only some of them; `reclaim` rewrites none, and `pruneAssemblyState` drops only a key the arena no longer holds (`V/vortex_vm.cpp:531-556`), so after a renumbering it leaves entries that name other cells; and `ReturnFrame` leaves result-slot keys that only the VM can erase (`V/vortex_frames.cpp:904-916`)                                                                                                                                                                                | No hot-path cost: no journal and no hook at an insert site. At least seven hand lists over the tables become one. `rekeyAfterReclaim` is one pass over nine tables plus one memo, once per collection; `forgetCells` is a few lookups per table at a call end; `pruneAssemblyState` is one pass per truncating end                                                                                                                             | The context calls the existing `pruneAssemblyState()` and nothing else, which can leave a key that names a survivor after a renumbering, so it never collects: no `reclaim_cells` trigger, `publish` does not collect, `oldGenerationCollected` is always `false`, and a host recycles the context (`retention()`, §7.14)                                                             |
| PR-21 | OAF-11                                                                                | `Z/arena_manifold.{hpp,cpp}`: `reclaim` takes an option `olderLinksOwned`. When it is set, the loop at `:2947-2967` marks the target of each below-floor link end or `OpHandle` value into the moving range as a root instead of refusing, and the copy loop that already renumbers every holder (`:3038-3048`) rewrites it                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                         | The refusal protects an owner that may hold the number. A context hands out no number: its holders are the registry (rewritten from `moved`), the VM containers (rekeyed), and C++ caches below the base region. Only the arena can take the link as a root, because the mark phase starts only from `roots` (`:2972-2976`) and a caller-side predicate would leave a vouched cell unmarked and the older link dangling                                                                                                                                                             | No new scan, since the loop already runs, and one mark per such link; a caller that does not set it, VQL's `pinEverything` included, is unchanged. Required (U-Q18): installer routines and VAgent's registration put state below the floor (§7.14)                                                                                                                                                                                            | A refusal pushes a region that is never popped, so state that is updated after a decline or a publication keeps declining; `retention()` shows it and the host recycles the context (§7.14); installer routines called with a reference actual do the same from the first call                                                                                                        |
| PR-22 | OAF-11                                                                                | `Z/arena_manifold.{hpp,cpp}`: one const accessor `trailSince(std::uint32_t trailSize) -> std::span<const TrailEntry>`. The context reads its position pair, `{trailSize(), shadowCount()}`, from the two public getters (`:1151,765`) before it pushes a call's sentinel, takes trail names from `TrailEntry::saved.birthOp`, and takes shadow names from the already-public `shadowOrder().subspan(shadowCount)`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   | `trail_` is private, and `wroteOlderCellSince` answers a boolean and tests each entry against every shadow (`:2540-2560`), so a caller cannot ask which cells were written                                                                                                                                                                                                                                                                                                                                                                                                          | No hot-path change. One pass over the entries and shadows of a call at its outcome, each tested by binary search against the published ranges (§6.4)                                                                                                                                                                                                                                                                                           | No dynamic check: `PublishedWrite` cannot be raised, a program that computes a subject in `S` corrupts shared code for every later call until an export or `instantiate` recomputes the id, and the write-scan rows of §16.1 are dropped                                                                                                                                              |
| PR-23 | OAF-14                                                                                | `X/session_container.{hpp,cpp}` (one `SessionValidationError` enumerator, `WrongPackageKind`, and its `validationErrorToString` text); `X/store_loader.cpp:99` (the `SessionPackage` overload of `importStorePackage` refuses a manifest that carries a `module_format` key before it writes a file); the §7.3 error table of `design/user-migration-and-reconciliation.md`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                         | `xuzz session import` (`apps/xuzz/xuzz_app.cpp:517`) and every other importer of a `.xuzzpkg` call `importStorePackage` and would ingest a module package as a document station; the module loader cannot stop another importer                                                                                                                                                                                                                                                                                                                                                     | One enumerator, one string, and one `extraFields` lookup per import. No format change: the container's members and keys are unchanged, and the four package seeds in `tests/fuzz/corpus/session_package/` stay valid. One test beside `tests/xuzz/store_loader_test.cpp`. Without PR-23 the container already carries a module package; this entry only keeps another importer from misreading one                                             | No check. `xuzz session import` of a module package writes a station under the xanadocs directory that holds module cells and is not a document; the user removes it, and the module loader is unaffected                                                                                                                                                                             |
| PR-24 | OAF-29                                                                                | `V/vortex_vm.hpp` (`VortexVM::setStreamOwner(std::optional<CellRef>)` and the const accessor `streamOwner()`), `V/vortex_streams.cpp` (its body: the "one active stream cursor at a time" refusal that `step()` already applies, then one assignment). `V/module_runtime.cpp` is OAF-11's new code: it calls the method and deletes the priming op, `streamPrimer`, and `primeStreamCursor`. Approved by the owner on 2026-12-14.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   | `streamCursor_` is a private member that only the VM sets, and `requireStreamCursor` is the only way in: it refuses to start an owner under a choice point and wipes four tables on a handover, and every ABI call sits above its own sentinel. The context cannot prime its way out at depth: the priming `StreamClear` runs only with an empty choice stack, so it serves the first depth and no other. A caller-side workaround would have to avoid Stream ports, which every VQL port is, or run each nested call in a second context, which cannot see the outer scope's cells | One method and one const accessor. No hot-path change: `step()` and `requireStreamCursor` are as before, and a call sets the owner once after its sentinel and settles it once at each end (a walk of the entry stack, at most `vortex.abi.max_scope_depth` entries). It saves the three priming cells and the per-collection re-prime. No table is copied or wiped on a handover. Nothing persisted changes: no op, no ops format, no fixture | Leave the limit: a callee with Stream ports one LIFO entry deeper fails as `Internal`, VQL exports work at the first call depth only, and `VQLModuleTest.AStreamPortCalleeOneEntryDeeperYields` reverts to its pinning form                                                                                                                                                           |

**PR-20 in detail.** As landed by OAF-11a, the macro has nineteen entries for the eighteen rows: the
resume pair is two adjacent entries, `resumeTokenIds_` and `resumeValues_`, each marked transient
and unrestored. Each row of the macro has a class (persistent or transient), a shape (a cell-keyed
map or set, the optional `streamCursor_`, or the resume pair, whose `resumeValues_` is keyed by
token id), and a flag for whether a `ChoicePoint` restores it. The macro generates the `VortexVM`
members (names unchanged), the `ChoicePoint` fields, the push initializer (`:2101-2121`), one
`restoreFrom(ChoicePoint &&)` that all three restore sites call (`backtrack` `:2166-2179`,
`abortOwnedMutationGroups` `:480-493`, and `abortScopedChoices` `:2262-2282`; it swaps, since the
donor dies), `ChoiceSnapshotView` and its initializer (`:52-66,2031-2035`), the plain `size()` terms
of `countSnapshotEntries` (`:70-125`), and `forEachCellKeyedTable`. `hasNoControlState()` (the
control-state test that `V/vortex_bindings.cpp:175-187`, `:298-325`, and `:656-670` share) and
`isQuiescent()` (§7.14) are written once by hand over the rows they read, because each row's
liveness test differs (a non-empty stack, an active frame, a halted cursor) and two transient rows
are not part of it. A row flag `streamGroup` marks the four stream-ownership tables (`streams_`,
`iterators_`, `groupIterators_`, `groupIteratorSlots_`), and the macro generates the struct, copy,
swap, and clear that `requireStreamCursor` (`V/vortex_streams.cpp:44-47`), the stream handover
(`:615-641`), and the frame entry's ownership snapshot (`V/vortex_frames.cpp:563-598`) write by hand
today. The per-backing erase of `setCursorOpcode` (`V/vortex_vm.cpp:640-649`) walks the rows flagged
for it. `rekeyAfterReclaim`, for a quiescent VM only, clears the nine transient tables, rebuilds the
nine persistent ones with their keys and the cells their entries name renamed through `moved`, and
rewrites shared payloads through one pass-wide memo. Three kinds of hand list remain, each a
deliberate subset: the expansion weights of `countSnapshotEntries` for `streams_`, `iterators_`,
`activationFrames_`, `guardStacks_`, `pendingGuardChecks_`, `guardScopes_`, and `mutationGroups_`,
which need each payload's structure; the eight-table swap of `restoreBindings` and the
RestoreBindings opcode (`V/vortex_bindings.cpp:251-281,760-768`), which serializes a chosen subset
under its own limits; and the per-step `MapUndo` and `SetUndo` guards of the frame and stream
opcodes and the slot clear (`V/vortex_frames.cpp:555-560,862-868`,
`V/vortex_streams.cpp:25-31,534,645-650`), which undo or erase only the tables that step writes. A
`static_assert` ties the macro's restore flags to the field count of `ChoicePoint`, so a table field
written into `ChoicePoint` outside the macro fails to build; a row of the macro cannot omit its
flag, since the macro takes it positionally.

**Not in this register.** Scope rollback and the per-call sentinel (the existing `ChoicePoint` and
`pushChoicePoint`), the cursor pool and the unlinking of foreign cursors (`spawnCursor`,
`setCursorOpcode`, and the arena's `unlink` are public), `ContextBase::setup` (a new producer-header
field), collection (`compact` and `reclaim` are public; the shared `V/reclaim_roots` function is new
code; the table repair is PR-20), fuel (`workRemaining` and `restoreWorkRemaining` exist), frame
limits (`frameLimits()` and `setFrameLimits()` are public), actor admission (the existing
`ActorGrant`), mesh artifact v1 (unchanged), and the new `module_*` files (new code, including
`module_package.{hpp,cpp}`, whose one existing-code change is PR-23). Module packages add no file
format: they are `.xuzzpkg` containers (§6.8). The stop-token flag, the step count, and the header
split are inside PR-13.

**Frontend files changed (no register entry: they are callers).** `X/vql/*` (`compiler.hpp`,
`compiler.cpp`, `vql_engine.*`, `reclaim.cpp`, `compile_*`, `frame_eligibility.hpp`),
`X/vpl/compiler.*`, `X/vagent/*` (checker, compiler, records), `X/vicon/compiler.*` (`until`,
`emitUntil` at `:767`, and the export stubs of §11.4), `X/vprolog/compiler.*`, `X/vlace/*`. They
change to use the builder and the descriptors and delete their private tables.

### 14.1 OAF cards mapped to proposals

The Cards column of §14 is the map. OAF-1 to OAF-6 and OAF-9 carry PR-1 to PR-6 and PR-9 in order;
PR-8 is shared by OAF-7 and OAF-8, and OAF-8 also carries PR-11. OAF-11 carries PR-10 to PR-15,
PR-18 to PR-22, and the bounded promote and importer of PR-7 (`followEdge`, the vouch list the
closure walk collects, and `importCells`), which `finish` and the instance image need; OAF-15,
OAF-16, and OAF-17 carry the caller side of PR-10, and OAF-16 also PR-17. OAF-14 carries the rest of
PR-7: converting `exportProgram` and `exportModuleToStore` to that primitive, the host vouch rule,
and the promotion-bound setting; it also carries PR-23. OAF-16 converts the two lineage promotes
with PR-17. OAF-29 carries PR-24, which the owner approved on 2026-12-14 after OAF-12 and OAF-15
left the Stream-port limit. OAF-12b and OAF-18 carry PR-16, both conditional, and OAF-19 carries the
predicate part of it. Of the extension cards, OAF-34 carries PR-25, OAF-35 PR-26, OAF-25 PR-27,
OAF-23 PR-28 and, as a separate optional approval, PR-30, OAF-39 PR-29 and PR-32, and the consumer
card OAF-40 PR-31 (a settings key; the rest of its edits are new files, the Vprolog compiler and its
callers, and module-layer hooks); OAF-36, OAF-37, and OAF-38 carry none, and OAF-19's added
predicate conjuncts read PR-25's fields. PR-25 to PR-30 were approved by the owner on 2026-12-14;
PR-31 and PR-32 are pending owner approval. OAF-10, OAF-12, OAF-13, OAF-20 to OAF-22, OAF-24, and
OAF-26 carry none; a deferred card gets its own entries when it is scheduled.

## 15. Dependency-ordered OAF cards

OAF-1 to OAF-10 are the cards of the opcode and frontend audit; this table restates each in one line
so the document is self-contained. OAF-11 to OAF-18 are the module and ABI cards. OAF-19 to OAF-26
are the cards that the owner's rulings of 2026-12-13 created (details after the table). OAF-27 to
OAF-33 are the cards the implementation proposed for work and findings it left (OAF-16, OAF-17, and
OAF-10); none is scheduled, and each needs owner approval and its own register entries. OAF-34 to
OAF-40 are the extension cards of the design round of 2026-12-14
([`vortex-module-abi-extensions.md`](vortex-module-abi-extensions.md)); the owner scheduled them,
with OAF-19, OAF-23, and OAF-25, after OAF-30. Each is "designed, pending owner approval of PR-n"
until the owner approves the register entries it needs. Sizes are S, M, L, XL, and `-` for a card
that is not yet sized. Every card that touches existing core files names its register entries
(§14.1) and needs owner approval.

| Order | Card    | Depends on                   | Size | One-line scope                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                             | Format impact                                                                                                 |
| ----: | ------- | ---------------------------- | ---- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------- |
|     1 | OAF-1   | none                         | M    | Rename opcodes 64, 66, 68, 76, 96 to neutral names, ordinals unchanged; rename `Family::VqlScalar`; leave 58 and 65. Status: landed 5c2d3b27.                                                                                                                                                                                                                                                                                                                                                                                                                              | None; no fixture regeneration.                                                                                |
|     2 | OAF-2   | OAF-1                        | M    | VAgent validatable and impure policy out of `OpcodeInfo`; tables identical. Status: landed c2328bf3.                                                                                                                                                                                                                                                                                                                                                                                                                                                                       | None.                                                                                                         |
|     3 | OAF-3   | OAF-1                        | M    | Remove zero-input `Neg`, `Abs`, `Not`; `Cut` strict one input, no output, with a VM cut floor; Vicon `until` captures `ChoiceDepth`; update VPL, Vicon, stdlib emitters. Status: landed 29072676.                                                                                                                                                                                                                                                                                                                                                                          | None; malformed forms refuse.                                                                                 |
|     4 | OAF-11  | OAF-1, OAF-3                 | XL   | Manifest, descriptors, `ModuleId`, resolver, lifecycle, handles, values, faults, budgets, LIFO scopes, cursor pool, settings, arena accessors, the VM table repair (PR-20), `olderLinksOwned` (PR-21), the write scan (PR-22), the bounded promote and `importCells` of PR-7, the instance image, `retention()`, the shared `V/reclaim_roots` collection that `VQLEngine::reclaim` also calls; `ModuleBuilder`; the 147 test call lines. Status: 11a landed bcbbd8f9; 11b landed b2dbc8c1; 11c part 1 landed 7785b34a; 11c part 2 landed 2d01e830; OAF-11 landed 2d01e830. | Module manifest format 0; ops format unchanged.                                                               |
|     5 | OAF-4   | OAF-11                       | L    | Contract-executor seam; VQL executor installed by frontend constructors, composition roots, and a `VmSetup` parameter on the three mesh runtime files (§7.9). Status: landed a35f7033.                                                                                                                                                                                                                                                                                                                                                                                     | None.                                                                                                         |
|     6 | OAF-12  | OAF-11                       | L    | Callable and closure ABI: descriptor derivation, frame, fragment, generator, and logic entries, `createCallable`. No template machinery. Status: landed 183f97c9.                                                                                                                                                                                                                                                                                                                                                                                                          | None.                                                                                                         |
|     7 | OAF-5   | OAF-2, OAF-11                | L    | Direct-head `RunCall` and `RunResume`; `$owner` and member resolution move to VAgent. Status: landed 7336f07a.                                                                                                                                                                                                                                                                                                                                                                                                                                                             | VAgent lineage shape 4 to 5; ops format unchanged.                                                            |
|     8 | OAF-6   | OAF-4, OAF-11                | L    | Source frontends out of mesh core; generic scheduler and checkpoint hooks; artifact cap split from the parser bound. Status: landed 244c3051.                                                                                                                                                                                                                                                                                                                                                                                                                              | Mesh artifact v1 and job fields unchanged.                                                                    |
|     9 | OAF-7   | OAF-4                        | M    | Move `VortexHost` to `apps/common/ui/`; link line. Status: landed cbd31ed4.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                | None.                                                                                                         |
|    10 | OAF-8   | OAF-7, OAF-11                | XL   | Installer seam; the 120 stdlib `exportSymbol` sites and 5 host call sites move; UI, Xuzz, and bridge modules out of the core stdlib; idempotent bootstrap; lazy op enumeration; worker-start gate. Status: landed 4c911b6d.                                                                                                                                                                                                                                                                                                                                                | Stdlib transcript regenerated; ops format unchanged.                                                          |
|    11 | OAF-14  | OAF-11, OAF-6, OAF-8         | XL   | Module packages as `.xuzzpkg` containers (§6.8, PR-23), the two exporters (`exportProgram`, `exportModuleToStore`) moved onto the OAF-11 promote with the id compare of §6.9 and genesis seeding, a last-written publication link, cross-store locators, origin, mesh admission by `programRef`. Status: landed d43bd52b.                                                                                                                                                                                                                                                  | Module manifest format 1; no ops bump; the container's format is unchanged (PR-23 adds one error enumerator). |
|    12 | OAF-9   | OAF-5, OAF-8, OAF-14         | XL   | Remove frontend-only core dimensions; the `d.image-*` dimensions to VAgent. Status: landed 992912ee; no ops bump (see below).                                                                                                                                                                                                                                                                                                                                                                                                                                              | Ops 8 to 9 only if the core-genesis shape changes; fixtures if so.                                            |
|    13 | OAF-15  | OAF-4, OAF-12, OAF-14        | L    | VQL and VPL per-def and view exports; session export; delete `targetLibrary`. Status: landed 78c43c92.                                                                                                                                                                                                                                                                                                                                                                                                                                                                     | None.                                                                                                         |
|    14 | OAF-16  | OAF-5, OAF-14                | L    | VAgent exports, imports, initializer; the runner registers the image's agent and files its records; the two lineage promotes convert; graft on the instance image; replay recipe. Status: landed e0f70af4.                                                                                                                                                                                                                                                                                                                                                                 | No second lineage bump unless the shape changes.                                                              |
|    15 | OAF-17  | OAF-14, OAF-15, OAF-16       | L    | Vprolog arity packages, Vicon exports, VLACE imports and prelude; **delete `findModule`, `getOrCreateModule`, the unconditional `exportSymbol`, first-match `resolve`, and the empty-vector `call`**. Status: landed 84a75407.                                                                                                                                                                                                                                                                                                                                             | None.                                                                                                         |
|    16 | OAF-12b | OAF-12, OAF-19, U-Q1         | L    | Conditional, not funded under the default; detail in the extraction document (§6.1): `std:vql/add`, four scalar rows, PR-16; needs the inline templates of OAF-19.                                                                                                                                                                                                                                                                                                                                                                                                         | Append-only opcode rows only if the gate passes; ops unchanged.                                               |
|    17 | OAF-18  | OAF-15; OAF-12b if rows land | L    | Conditional (extraction document §6.2): `VqlCompare` extraction if the owner accepts the policy rows (U-Q1).                                                                                                                                                                                                                                                                                                                                                                                                                                                               | None.                                                                                                         |
|    18 | OAF-10  | all above                    | M    | Conformance matrix (§16.4), boundary checks, docs, full gate; three gap fixes in landed cards. Status: landed 6d8a22cf.                                                                                                                                                                                                                                                                                                                                                                                                                                                    | None.                                                                                                         |
|    19 | OAF-13  | OAF-34 to OAF-40             | -    | Extension tier (§17). The design round of 2026-12-14 is done ([extensions](vortex-module-abi-extensions.md)): OAF-34 to OAF-40 plus OAF-19, OAF-23, and OAF-25 are its cards, each "designed, pending owner approval of PR-n". Not a dependency of any card above.                                                                                                                                                                                                                                                                                                         | None.                                                                                                         |
|     - | OAF-19  | OAF-12, OAF-34               | M    | `ext.inline-templates` as its own card, for niche cases (owner, 2026-12-13); scheduled with the extension cards on 2026-12-14: `CallConvention::InlineTemplate`, `ParamClass::Slot`, `expandTemplate`, and the legality predicate, now pinned by a golden file. No consumer is named; OAF-12b would be the first. Status: landed 430920bb. Detail: `vortex-vql-scalar-extraction.md` §3, §6.3 and [extensions §11](vortex-module-abi-extensions.md#11-extinline-templates-oaf-19).                                                                                         | Two appended enumerators and new files; ops and persisted formats unchanged.                                  |
|     - | OAF-20  | none (reads OAF-14, OAF-16)  | -    | Actor hot upgrade (U-Q6): its own plan and a spike, separate from this design. No card depends on it.                                                                                                                                                                                                                                                                                                                                                                                                                                                                      | A plan document and a spike report; any format change is the plan's own proposal.                             |
|    20 | OAF-21  | all above                    | -    | Deferred (U-Q2): non-LIFO streams or a `VortexVM::savepoint()` API, only if the OAF-11 benchmark shows the choice-point scope too slow (§7.5).                                                                                                                                                                                                                                                                                                                                                                                                                             | Decided when scheduled.                                                                                       |
|    21 | OAF-22  | all above                    | -    | Deferred (U-Q3): wire changes, a module-closure mesh artifact kind (§6.10) and a typed failure field on `ActorDown` (§7.9), each with its own version and proposal.                                                                                                                                                                                                                                                                                                                                                                                                        | Wire versions; decided when scheduled.                                                                        |
|    22 | OAF-23  | OAF-15, OAF-34, OAF-35       | XL   | Source-level VQL and VPL imports (U-Q4) and `ext.linked-calls` (§17) with its version rule: a link names only the generation current at its path, a host-held grow-only revocation list refuses revoked and superseded ids by name, and a peer learns a revocation by a signed feed. Step 1, the extension, is L; step 2, the imports, is L. Scheduled with the extension cards on 2026-12-14. Status: designed, pending owner approval of PR-25, PR-28 (PR-30 optional). Detail: [extensions §9](vortex-module-abi-extensions.md#9-extlinked-calls-oaf-23).               | One opcode ordinal appended; no manifest or `ModuleId` change for a module without a link.                    |
|    23 | OAF-24  | all above                    | -    | Deferred (U-Q5): host invocation of `Groups`-port frames, refused as `Refused{UnsupportedPort}` until then (§7.6).                                                                                                                                                                                                                                                                                                                                                                                                                                                         | Decided when scheduled.                                                                                       |
|    24 | OAF-25  | OAF-12, OAF-34               | L    | Proper tail calls for VLACE (`ext.tail-call`, §17): two opcode rows that replace the active frame, constant stack depth (cells stay linear), then the VLACE lowering that emits them (step 2). Scheduled with the extension cards on 2026-12-14. Status: landed c8fab85e (step 1, the VM extension, PR-27 approved 2026-12-14); step 2, the VLACE lowering, is not started. Detail: [extensions §8](vortex-module-abi-extensions.md#8-exttail-call-oaf-25).                                                                                                                | Two opcode ordinals appended (111, 112); ops unchanged.                                                       |
|    25 | OAF-26  | all above                    | -    | Deferred (U-Q14): a one-call host convenience, `Context::call(set, module, symbol, args)`; until then the caller uses `Context::invoke` and the path form of `resolve`.                                                                                                                                                                                                                                                                                                                                                                                                    | Decided when scheduled.                                                                                       |
|     - | OAF-27  | OAF-16                       | -    | Deferred (proposed by OAF-16): the VAgent checker's three-path gate (`X/vagent/checker.cpp:2790-2794`) gives way to general resolution once `std:agent` and `std:meta` are modules; until then they are the checker's catalogs and the executor's verbs.                                                                                                                                                                                                                                                                                                                   | Decided when scheduled.                                                                                       |
|     - | OAF-28  | OAF-17                       | -    | Deferred (proposed by OAF-17): calling a VLACE function through `Context::invoke` (its thunk-passing call on the frame and closure ABI) and a `vlace.types` payload the type checker reads; VLACE exports stay `Data` until then.                                                                                                                                                                                                                                                                                                                                          | Decided when scheduled.                                                                                       |
|     - | OAF-29  | OAF-12, OAF-15               | -    | A callee that uses `Stream` ports one LIFO entry deeper (a call in a scope above an open stream, in a nested scope, or under a choice point) failed as `Internal`, because one cursor owned the VM's stream tables (`requireStreamCursor`). PR-24 (owner-approved 2026-12-14) lets the owner follow the entry stack (§7.5 rule 8). Status: landed 2fc454bc.                                                                                                                                                                                                                | Decided when scheduled.                                                                                       |
|     - | OAF-30  | OAF-14                       | -    | Status: landed ed2fb508. The cause was not `promote`: two `Store` walks from each new operation to the root, `putOp`'s context-reachability check and `activeXanadocOnBranch`, cost `O(chain depth)` per write ([report](projects/promote-spike.md)). The check is now `O(log depth)` through `Chronofilade::isAncestorOrSelf` (and `jumpAncestor` is right past 2^18 hops), and each operation records its active Xanadoc birth. `promote` of 199,900 cells takes 0.41 s (358 s before) and the two large base-resident cases run in the default gate (§7.10).            | Decided when scheduled.                                                                                       |
|     - | OAF-31  | OAF-17                       | -    | Deferred (finding of OAF-17): the logic solver's time grows with the square of a list recursion's depth, so `deep/1` over a 10,000-deep list returns through `Context::query` in about 183 s (`vprolog` before OAF-17: 1,000 deep 1.1 s, 2,000 deep 4.1 s, 4,000 deep 18.7 s). The §16.1 case runs 2,000 deep until this is fixed.                                                                                                                                                                                                                                         | Decided when scheduled.                                                                                       |
|     - | OAF-32  | OAF-17                       | -    | Deferred (finding of OAF-17): a query's candidates are `std:logic`'s predicates and the module's, matched by name, so a user `append/3` answers once from each (14 answers for `append(X, Y, [1, 2])`). Candidates should come from the module's own exports and its declared dependencies. The tests spell the predicate `join`.                                                                                                                                                                                                                                          | Decided when scheduled.                                                                                       |
|     - | OAF-33  | OAF-10                       | -    | Deferred (OAF-10): the conformance cases of §16.4 that no landed code can yet produce or that need a shape no front end emits, listed there by row, and the VM's `Deref` answering a cell number as an Int64 (§16.4 open findings).                                                                                                                                                                                                                                                                                                                                        | Decided when scheduled.                                                                                       |
|     - | OAF-34  | OAF-11                       | S    | Foundation for the extension cards (not on the owner's list): a runtime registry of enabled extensions, `ModuleBuilder::addPayload`, extension records read before the descriptor decode, the ABI range rule of §7.11, and PR-25's two opcode-row fields. Status: landed fe3ff742 (PR-25 approved 2026-12-14). [Extensions §3](vortex-module-abi-extensions.md#3-the-shared-foundation-oaf-34).                                                                                                                                                                            | None; no `ModuleId` changes.                                                                                  |
|     - | OAF-35  | OAF-34                       | M    | `ext.sandbox`: opcode profiles (`Sealed`, `Isolated`, `Full`) with a golden-pinned allowlist, a service allowlist, a per-instance quota, and strict opcode decoding in the VM. Status: landed 459f2d19 (PR-26 approved 2026-12-14). [Extensions §4](vortex-module-abi-extensions.md#4-extsandbox-oaf-35).                                                                                                                                                                                                                                                                  | None persisted.                                                                                               |
|     - | OAF-36  | OAF-34, OAF-35               | M    | `ext.capabilities`: structured scopes, requests in a module-level payload, host grants, attenuation, revocation; enforced for `Service` and `Target` only. No existing core file. Status: landed 12444e82. [Extensions §5](vortex-module-abi-extensions.md#5-extcapabilities-oaf-36).                                                                                                                                                                                                                                                                                      | Payload namespace and two dimension names; no `ModuleId` change without a request.                            |
|     - | OAF-37  | OAF-34, OAF-35               | S    | `ext.targets`: a module-level target declaration verified with the sandbox profiles; `vortex.vm` and `vortex.mesh-sealed` built in. No existing core file. Status: landed e3cb6f06, no register entry. [Extensions §6](vortex-module-abi-extensions.md#6-exttargets-oaf-37).                                                                                                                                                                                                                                                                                               | Payload namespace; none otherwise.                                                                            |
|     - | OAF-38  | OAF-34, OAF-35               | M    | `ext.compile-time`: a `CompileTimeEntry` symbol kind and a closed, deterministic evaluation context with scalar arguments and results; no consumer for the symbol form yet. No existing core file. Status: designed, no register entry. [Extensions §7](vortex-module-abi-extensions.md#7-extcompile-time-oaf-38).                                                                                                                                                                                                                                                         | One `SymbolKind` ordinal appended.                                                                            |
|     - | OAF-39  | OAF-34, OAF-35, OAF-40       | M    | `ext.logic-update` seam, after OAF-40: `StageClause` and `StageRetract` rows (`PR-29`, revised by `PR-32`) and `VortexVM::setUpdateSink`, replacing OAF-40's interim write relations. The sink applies at once; `StageRetract` names a clause; `Transactional` is withdrawn; the sandbox lists the rows apart from `RelationNext`. OAF-40's suite is its oracle. Status: designed; PR-29 approved 2026-12-14, `PR-32` pending. [Extensions §10](vortex-module-abi-extensions.md#10-extlogic-update-oaf-39-oaf-40).                                                         | Two opcode ordinals; the id `ext.logic-update.2`.                                                             |
|     - | OAF-40  | OAF-34, OAF-11, OAF-17       | L    | Vprolog dynamic predicates, the consumer of `ext.logic-update` (owner, 2026-12-14): `:- dynamic`, `assert`, `asserta`, `assertz`, `retract`, `retractall`; a C++ clause database per root instance read through `RelationNext` with the logical update view; the published rank is the seed; facts only; not persisted. No existing core, VM, or arena file; one settings key (`PR-31`). Status: designed, pending owner approval of `PR-31`. [Design](vprolog-dynamic-predicates.md).                                                                                     | `LogicalUpdate` ordinal, one dimension; no `ModuleId` change without a dynamic predicate.                     |

**OAF-9's format decision.** OAF-9 decides the ops-format bump with its own diff in hand: it bumps 8
to 9 only if the persisted core-genesis shape changes. If it does, `X/segmented_ops_spool.hpp:85-97`
gets the version-9 history entry, the refusal test goes beside the existing version check
(`X/segmented_ops_spool.cpp:75-79`), and every binary fixture regenerates in the same commit. If the
shape is unchanged, there is no bump.

As landed, the shape is unchanged and the format stays at 8. Core genesis no longer mints `d.scan`
(now `VortexStdLib`'s `scanDim_`), `d.fragment-pure`, `d.fragment-closed`, `d.fragment-arity`,
`d.fragment-param`, or `d.image-ops` (VAgent's `FragmentRecordDims`,
`X/vagent/records.hpp`), and `registerProgramImage` moved from the VM to `X/vagent/genesis.cpp`. No
VQL-, VLACE-, or Vicon-only dimension was left in genesis besides `d.scan`. None of this reaches a
store: `promote` never follows `d.dims` and files each promoted dimension by name at the
destination's rank tail, a store's own genesis is `sliceGenesis`, and VAgent's lineage-filing sweep
(`dimensionVocabulary`) files the same set of names as before, so `kLineageShapeVersion` stays too.
The evidence is the fixtures: regenerated with a build carrying the change, all 18 stores under
`tests/samples/` give `store-dump --section=ops` output identical to the committed ones, and only
the header's version moved, so the fixtures were not regenerated. The in-arena genesis is smaller,
so `tests/samples/vortex/group_opcode_transcript.txt` was regenerated. The same card fixed genesis
over a base that already names some core dimensions: it chained the rest off the reused base
dimension, overwriting that dimension's posward `d.dims` link and hiding the base's later dimensions
from the rank. Genesis now appends after the whole base rank, and OAF-14's widened `dimensionRank`
walk is back to the plain rank.

### OAF-3 and OAF-8 — details beyond the table

**OAF-3.** `Cut` takes exactly one input, the VM keeps a cut floor that `cut(barrier)` clamps to, no
frontend emits a literal barrier, and Vicon's `emitUntil` reads `ChoiceDepth` at loop entry
(`X/vicon/compiler.cpp:767`). A barrier-0 `Cut` inside an ABI call or `pull` leaves the call's
sentinel and every outer stream's choice points and marks intact (§7.5, §16.1 "Cut and choices").

**OAF-8.** It converts the stdlib's 120 `exportSymbol` sites to the installer's `addExport` and the
host's 5 `call`, `resolve`, and `has` sites to the `Context` replacements, and builds an installer
module's definition table and op enumeration lazily (§7.10). Its gate is the measured cell growth
and worker-start bound of §7.10.

### OAF-11 — Manifest, handles, lifecycle, faults, and budgets

**Scope.** Add `module_abi.hpp`, `module_builder.hpp`, `fault_kind.hpp`, `predicate_key.hpp`,
`module_descriptor.{hpp,cpp}`, `module_identity.{hpp,cpp}`, `module_loader.{hpp,cpp}`,
`module_runtime.{hpp,cpp}`, and `reclaim_roots.{hpp,cpp}`. Implement `ModuleId` with the code and
state rule of §6.4 (the write ranges at publication, the scan where each outcome is produced, PR-22)
and the instance image (§6.9), the cell projection and one serializer, the bounded closure digest,
`ExportKey`, exact dependency and alias resolution, one-link publication and plain-unlink
retirement, instantiation with initializers, opaque handles with release, `Value` and `OwnedValue`,
LIFO scopes and streams over the existing choice-point mechanism with the call entry, trampoline,
and classification of §7.6, the retention subsystem of §7.14 (base region, pool, call ends,
collection, release-first replacement, `retention()`, PR-20, PR-21), the bounded promote and
`importCells` of PR-7 (`importModuleFromStore` becomes a wrapper, and `importLibrary` and the five
test sites write the publishing links from its returned vector), the budget mapping with PR-19's
accessors and per-call arming (closure counters included), `Fault` on a grown `FaultKind`, and the
fourteen settings. Add `ModuleBuilder` and a test-only fixture builder. It declares the `Context`
replacements for `call`, `resolve`, and `has` and converts the 147 test call lines through one
fixture helper in `tests/support/`. Do not modify a frontend, except that `VQLEngine::reclaim` calls
the shared `reclaim_roots` function and keeps only its view, shape, and path witnesses; the existing
reclaim suite is its test, and one new VQL test checks that a collection after a held-closure
assembly leaves the engine's VM containers keyed to live cells, because VQL starts running
`rekeyAfterReclaim`.

**Required edge behavior.** Duplicate export keys, self-import, cycles, a selector naming a missing
export, ABI major mismatch, an unknown required extension, a malformed package (§6.8), a frame that
writes outside its locals, and initializer failure all leave the registry unchanged. A dependency's
initializer runs first, once per root instance. No public consumer header mentions `CellRef`,
`VortexVM`, or `ArenaManifold`, and `module_abi.hpp` includes neither `vortex_core.hpp` nor
`logic_compile.hpp`. An unenumerated control target and an in-range data constant are both refused.
Two exports of one kind both resolve their kind after install, and two exports over one definition
both keep their entry. A module with three service records and six symbols over one template
round-trips through the store. `retire` of a module that a live published module depends on returns
`DependentsLive` and writes nothing. A minting call made while a scope or stream is open returns
`OpenScope`. A call that fails leaves its scope's earlier calls, results, and choice point intact,
and ending a scope with a stream above it closes the stream and succeeds. `MissingService` is
decided from the services that `ContextBase::setup` returned. A call that writes a cell of a
published generation fails with `PublishedWrite` at its `invoke`, `run`, or `pull` and rolls back,
and the next call reads the original code.

**Format and tests.** Manifest format 0 (nothing persists it); ops format 8. Add
`module_descriptor_test.cpp`, `module_identity_test.cpp`, `module_lifecycle_test.cpp`,
`module_value_test.cpp`, `module_scope_test.cpp`, `module_retention_test.cpp`, and
`module_fault_budget_test.cpp` to `xuzz_test`, and a source test of the public header surface.

### OAF-11a — arena and VM mechanics (landed)

OAF-11 is scheduled as three sub-cards: OAF-11a (the existing-code mechanics of PR-13, PR-14, PR-15,
PR-19, PR-20, PR-21, and PR-22, with their tests), OAF-11b (module data), and OAF-11c (the runtime,
after both). OAF-11a landed these, and nothing else:

- **PR-13.** `V/fault_kind.hpp` holds `ContractViolationKind` and `FaultKind`, grown in place to the
  §7.7 list, and re-exports `BudgetDimension`; `vortex_core.hpp` includes it. No VM site raises a
  new kind. `ExecutionResult::stopped` is set only at `run`'s stop-token exit, and
  `ExecutionResult::steps` is the cycles `run` charged at each return, surcharges included.
- **PR-14.** `VortexVM::executingDepth()` and `executing()` read a depth that an RAII scope in
  `step` holds around `stepImpl`. `VortexStdLib::call` throws `ReentrancyRefused` while it is
  non-zero, and `faultOf` maps that exception to `FaultKind::Reentrancy`.
- **PR-15.** The fourteen keys are declared in `X/system_docs.hpp` and seeded from `RuntimeLimits`
  (`V/runtime_limits.hpp`). `VortexHostConfig::fromStore` reads all fourteen into `runtimeLimits`
  (only a positive value that fits replaces a default), and the host applies the two that existing
  code reads, `vortex.call.max_cycles` (`VortexStdLib::setCallCycleBudget`, which replaces the two
  `100` literals) and `vortex.goal.max_iterations` (`VortexStdLib::setGoalIterationBound`, which
  replaces the `100000` literal), to its primary and worker stdlibs. The goal bound is gone since:
  `std:goal`'s loops are Vortex code, so `vortex.call.max_cycles` bounds them as it bounds any
  routine.
- **PR-19.** `ArenaManifold::scratchLimit()`, `scratchBytes()`, `setScratchLimit`, and
  `setCellCeiling` (the renamed `setAllocationLimitForTesting`). `BudgetExhausted` carries an
  optional `BudgetDimension`; the arena's fuel, scratch, and cell stops name theirs, and the cell
  message is unchanged. `faultOf` returns `std::optional<FaultCause>`, a `{kind, dimension}` pair
  that `ExecutionResult::fault` and `Refusal::fault` hold; `ExecutionResult::budgetDimension()`
  reads it. `budgetFailure` takes the dimension as a required argument (the three mutation-group
  stops pass `std::nullopt`), the six cycle stops pass `Cycles`, and the depth stop uses
  `spentBudget(BudgetDimension::Depth)`. `ClosureDescriptorError::fault` carries the two lifetime
  cap stops (typed `Budget`, no dimension) and, from the function-level catch, a fuel or cell stop
  with its dimension; `CreateClosure` forwards it. Behaviour change: a cell-ceiling stop is now a
  budget fault, so the sites that rethrow a budget (`makeFrameDescriptor`,
  `finalizeFrameDescriptor`, `makeClosureValue`'s inner catch) now let it reach the typed channel
  instead of returning a descriptor error.
- **PR-20.** `VORTEX_VM_CELL_TABLES` in `V/vortex_vm.hpp` generates the members, the `ChoicePoint`
  fields and push initializer, `restoreFrom` (the three restore sites), `ChoiceSnapshotView` and its
  initializer, the plain size terms of `countSnapshotEntries`, the `StreamOwnership` struct with its
  copy, swap, and clear, the per-backing erase of `setCursorOpcode`, and `forEachCellKeyedTable`.
  `pruneAssemblyState`, `forgetCells(span)`, `rekeyAfterReclaim(const Reclaimed &)`,
  `hasNoControlState()`, and `isQuiescent()` are in `V/vortex_cell_tables.cpp`. The hand lists of
  the PR-20 detail remain, with the corrections recorded there.
- **PR-21.** `ArenaManifold::reclaim` takes `ReclaimOptions{.olderLinksOwned}`; when set, a link end
  or `OpHandle` value below the floor that names a cell that would move makes that cell a root, and
  the copy renames the holder. `mayMove` still refuses.
- **PR-22.** `ArenaManifold::trailSince(trailSize)`, the entries since a position, empty at or past
  the end (and after a `reclaim`, which clears the trail).

Tests: `arena_call_limits_test.cpp`, `vortex_call_limits_test.cpp`, `vortex_cell_tables_test.cpp`,
and new cases in `execution_fault_kind_test.cpp`, `arena_reclaim_test.cpp`,
`arena_written_since_test.cpp`, `vortex_closure_test.cpp`, and `vortex_frame_test.cpp`.

**What OAF-11c must still do with these mechanisms.** Nothing above has an ABI consumer yet. OAF-11c
reads the fourteen settings at `Runtime::create` into `RuntimeLimits` and enforces the twelve that
no existing code reads (the module, ABI, and root-budget keys); `module_abi.hpp` includes
`runtime_limits.hpp` beside `fault_kind.hpp`. It refuses `Reentrancy` at every ABI entry from
`executing()` (only `VortexStdLib::call` refuses today). It maps `stopped` to `Cancelled`, `steps`
to `Usage::cycles`, and `fault` and `budgetDimension()` to `Fault::kind` and `BudgetDetail`, with an
untyped failure as `Internal`. It arms and restores per call with `setCellCeiling`,
`setScratchLimit`, `scratchBytes()`, `workRemaining()`, `frameLimits()`, and `closureSpend()`, as
§7.8 says. At call ends it calls `forgetCells` with the trampoline's cells and `pruneAssemblyState`
after a truncating end. Its collection (the shared `V/reclaim_roots`, which `VQLEngine::reclaim`
then calls) passes `ReclaimOptions{.olderLinksOwned = true}` and calls `rekeyAfterReclaim` before it
assembles held closures; VQL does not call `rekeyAfterReclaim` yet, so the one new VQL test of the
OAF-11 scope is 11c's. The write scan of §6.4 reads `trailSince` with the
`{trailSize(), shadowCount()}` pair taken before the call's sentinel.
`vortex.mesh.max_artifact_nodes` was declared and read into the host's config but not passed to the
mesh evaluator's `SyntaxLimits`; OAF-6 wired it with PR-6's split of the artifact cap.

### OAF-11b — module data layer (landed)

OAF-11b landed the data half: `predicate_key.hpp` (PR-18), the value types of `module_abi.hpp`,
`module_descriptor.{hpp,cpp}`, `module_identity.{hpp,cpp}`, `module_loader.{hpp,cpp}`, and
`module_builder.hpp`; the 33 dimension names in the lineage vocabulary (PR-12); `followEdge`, the
vouch list, and `importCells` (PR-7's data side); the resolver and the validated builder (PR-10's
data side); the idempotent bootstrap (PR-11); and the reference-cell reader of the relations
(PR-18). Tests: `module_descriptor_test.cpp`, `module_identity_test.cpp`, and
`module_loader_test.cpp`. The code corrects this section in these places, and the text above now
says so:

- `ModuleBuilder::build()` writes the module's cells in the source core, unpublished, computes the
  `ModuleId` over them, and writes the id row last. `finish(Context &, const LinkOptions &)`, which
  imports that closure with `importCells`, is OAF-11c's, because it needs the `Context`.
- `ImportBinding`, `ServiceRequirement`, `ExportInfo`, `ModuleInfo`, and `DependencyInfo` live in
  `module_abi.hpp` with the other consumer value types, because `ModuleInfo` names them;
  `module_builder.hpp` holds `PayloadBlock`, `Export`, and `ModuleBuilder`.
- `FrameLimitScope`, `isCyclic`, and the constants they read are declared in `logic_compile.hpp`,
  which includes `predicate_key.hpp`; `predicate_key.hpp` stays free of the engine headers.
- The closure walk's ownership test and reference roles are as corrected in §6.4, and a store's
  dimension list includes its `d.dims` cell (§6.9).
- `publishModule` and `retireModule` work on one core's arena. Publication in a store (one
  `Store::setLink` from the rank's tail) is written by the exporters of OAF-14.
- `exportModuleToStore` passes a `followEdge` that keeps the walk off `d.stdlib`, and
  `exportStandardLibraryToStore` walks the whole rank as before, because a base-less arena's `home`
  reaches the destination only as a copied cell; both seed `Store::sliceGenesis` and carry the
  arena's dimension rank. Their bound by the closure walk's copy set is OAF-14.
- `VortexStdLib::bootstrap()` returns at once when the library has already built every installer
  path on its core's rank. The installer generation's `ModuleId` check replaces the path check in
  OAF-8.
- A library file saved by `VortexHost::exportLibrary` carries no permascroll, so importing it is now
  refused by name (`:import-lib` reports the failure). A module package carries the text (OAF-14).

**What OAF-11c must still do with the data layer.** `ModuleBuilder::finish(Context &, LinkOptions)`
over `build()` and `importCells`; `verifyAndLink`, `publish` with `ModuleSetHandle` snapshots and
`replaceExistingPath`, and `retire` as `Context` operations over `publishModule` and `retireModule`,
with the path and id indexes as caches; the partial walk of `S_img` and `readExport` (its two extra
boundaries) and the instance image; the derived descriptors of forms A to C (OAF-12 derives them)
and the `outputs` rows of a `GraphEntry`; payload schema registration and the refusal of an
unregistered required block; the static `WritesPublishedCode` check and the rest of `verify` (opcode
ordinals, control targets, extensions, services); `inspect`'s origin; `renderTerm` made iterative
(PR-18); reading `vortex.module.max_closure_cells` in place of `kDefaultMaxClosureCells`; and
`BudgetDetail`, `ContractDetail`, and `WriteDetail` in `FaultDetail`.

### OAF-11c — Runtime and Context core (part 1, landed)

OAF-11c lands in two merges. Part 1 is the consumer surface and the context core, and part 2 the
lifecycle, instances, and the write scan. Part 1 landed these:

- **Consumer surface.** `module_abi.hpp` now holds the handles (`OpaqueHandle` and its eight
  aliases), `Value`, `OwnedValue`, `ValueClass`, `BudgetLimit`, `Usage`, `RetentionInfo`,
  `CallRequest`, `CallOutcome`, `Invocation`, `CallScope`, `Context`, and `Runtime`, and the whole
  `FaultDetail` with `BudgetDetail`, `ContractDetail`, and `WriteDetail` and `Fault::source`. It
  includes `runtime_limits.hpp` beside `fault_kind.hpp` and `predicate_key.hpp`, and a source test
  (`module_abi_surface_test.cpp`) checks that it names no engine type and includes nothing else.
  `module_builder.hpp` gains `ProvidedService`, `VmSetup`, `ContextBase`, and `adopt`.
  `module_runtime.hpp` is the engine side: `workerOf`, `cellOf`, `symbolEntry`, and
  `installerModuleId`.
- **Runtime and contexts.** `Runtime::create` refuses a zero limit by name and keeps the fourteen
  settings; `createContext` builds the `WorkerContext`, applies its settings to its stdlib, runs
  `ContextBase::setup` and keeps the services it returns, mints the module dimensions, spawns the
  pool of `vortex.abi.max_scope_depth` idle cursors, and closes the base region.
- **Scopes and calls.** The LIFO stack, `NotInnermost`, the per-call sentinel on the next pooled
  cursor, the cut floor around each call, `end` and the destructor's rules (an outer end unwinds the
  inner, a second end succeeds), `OpenScope` for `makeScalar` and `instantiate`, and poisoning when
  an unwind stops short. `invoke` runs an installer module's `WingRoutine` in place (actuals written
  to the registered input wings, outputs read back) and its `Host` routines through
  `VortexStdLib::call`, whose `RoutineKind` switch OAF-8 factors out; it refuses a named actual, a
  surplus actual, and a stream, callable, or view actual before any write. The call end commits by
  `cut` or unwinds by `backtrack` and `pruneAssemblyState`, idles the pooled cursor, and cuts the
  `d.cursors` rank after the tail it recorded, which drops the goal drivers' cursors.
- **Outcomes and budgets.** `stopped` is `Cancelled`; a typed fault keeps its kind with
  `BudgetDetail` or `ContractDetail`, an untyped one is `Internal`; a call that ends on its
  sentinel, or a `Host` routine that answers nothing, is `Failed{NoSolution}`; `blame` names the
  export. Each call arms fuel, cycles, the cell ceiling, the scratch limit, `FrameLimits` (with
  `maxBackingCells` lifted), and the closure spend, samples `Usage` before it unwinds, and restores
  the owner's limits with the fuel it spent charged; a scope's budget is a remainder its calls
  spend. Every ABI entry, and `CallScope::end`, refuses `Reentrancy` while `executing()`.
- **Values.** `makeScalar` in a scope and at context level, `read` (a compound term is
  `Refused{WrongValueClass}`, an unbound variable `Refused{UnboundVariable}`, a reference to a
  released cell `Absent`), `renderTerm` (a cyclic term is `Refused{CyclicTerm}`), `copyValue`,
  `copyFor`, and `release`. `VortexStdLib::renderTerm` is iterative (PR-18).
- **Retention.** The base region, `retention()`, and collection at an empty stack past the trigger
  through the shared `V/reclaim_roots` (`reclaimRoots`) with `olderLinksOwned`, rekeying before the
  held closures are assembled; context-level cell handles are its roots and follow the move.
  `VQLEngine::reclaim` calls the same function.
- **Test call sites.** `tests/support/vortex_abi_fixture.hpp` (`AbiFixture::call`, `invoke`, `has`,
  `entry`, and `exportedEntry` for a core that is a compiler's or an engine's) replaces 138 of the
  154 `call`, `resolve`, and `has` lines that name a stdlib in `tests/`. The 16 left call
  `VortexStdLib::call` itself: five in `vortex_call_limits_test.cpp` test its PR-14 and PR-15
  behaviour, and eleven pass a raw opcode cell to test the opcode table's `rawCallRefusal`; both go
  when OAF-17 deletes the empty-vector `call`, because a `Context` has no way to run a cell that is
  not an export.

Tests: `module_scope_test.cpp`, `module_value_test.cpp`, `module_fault_budget_test.cpp`,
`module_retention_test.cpp`, `module_abi_surface_test.cpp`, and
`HeldClosureVqlTest.ACollectionLeavesTheEnginesVmKeyedToLiveCells`. The code corrects this document
in these places:

- An installer module had no id row until OAF-8, so a context addressed it by
  `installerModuleId(path)`, SHA-256 over `vortex.installer/1:` and the path. OAF-8 deleted it:
  installer modules carry their recomputed id as a row, and a module with no id row is not in a
  context's module set. `instantiate` of an installer module is registry-only.
- A scope and its call each take a pooled cursor, so a context holds at most
  `vortex.abi.max_scope_depth - 1` open entries, and `beginScope` past that is `Budget` with
  `BudgetDetail{Depth}`. A full handle table is `Budget` with no dimension.
- A signalling NaN is `Refused{WrongValueClass}` (no `RefusalReason` names it).
- A handle carries a 12-bit context tag from one process-wide counter, a 20-bit generation, and a
  32-bit slot, so a handle of another context is `InvalidHandle` until 4,096 more contexts have been
  made.
- The reentrancy test calls the ABI from a relation provider during a step, because the contract
  executor seam is OAF-4's.

### OAF-11c — lifecycle, instances, streams, and the write scan (part 2, landed)

Part 2 landed these:

- **Finish.** `ModuleBuilder::finish(Context &, const LinkOptions &)` refuses, before any cell is
  written, a required extension the runtime has not enabled (`Unsupported` with `ExtensionDetail`),
  a required service that `ContextBase::setup` did not return (`MissingService`), a required payload
  block whose namespace has no registered schema (`Runtime::registerPayloadSchema`; `Unsupported`
  with the namespace), an op whose value is no ordinal of the opcode table, a dependency missing
  from `LinkOptions::against` (or the current set), and more dependencies or exports than
  `vortex.module.max_dependencies` and `vortex.module.max_descriptor_records`. It then builds,
  imports `S_copy` from the compiler's arena with `importCells` (none when the compiler is the
  context's own core), recomputes the id in the context and compares it, and registers the op
  enumeration. A module whose id the context already holds returns that generation's handle.
- **Publish and retire.** `publish` consumes `base` under `replaceExistingPath`, retires the old
  generation at each path when nothing names it (`named`: a snapshot, symbol, instance, callable,
  stream, or `ModuleHandle`), pops its region when it is the top one, collects with the built
  modules as roots, links each module, pushes a publication region with its generations, and answers
  `oldGenerationCollected`. Each generation keeps its write range, the sorted cells of `S_copy`,
  until its region pops. `retire` is the plain unlink with `DependentsLive`. `describe` and
  `inspect` read the records; an installer module describes as a `HostRoutine` or an in-place wing
  `Routine` until OAF-8 gives it records.
- **Instances.** `instantiate` walks and compares the id of a generation built here on every
  instance and of a base-resident one when a shadow lies in its range (the per-base ranges are built
  once per `ContextBase` under the runtime's `std::once_flag`); instantiates the dependency closure
  first, refusing a cycle; imports the image (`walkPartialClosure`, the partial walk of §6.4 with
  its two extra boundaries, from the image-class symbols, plus the module cell), relinks the image's
  symbols, registers its ops; and runs every `Initializer` of the closure once per root, each a call
  with its own sentinel, so a failure is `InitializationFailed` with the cause and leaves no
  instance. `dependencyInstance`, `drain`, `unload` (a dependency handle is `InvalidState`), and
  `imageModule`. `bind` of an image-class export runs the image's copy, its wings the parameters
  (form B).
- **Streams.** A `Generator` over a `WingRoutine` returns `Yielded` and runs nothing; each `pull`
  runs or resumes it on the stream's cursor and returns `Item` at its yield `Halt` and `End`
  otherwise; a terminal outcome repeats; `close(Commit)` cuts and `close(Abandon)` unwinds; a second
  `close` is `InvalidHandle`. An item's references end at the next `pull` or `close`. `end(Commit)`
  of a scope above an open stream is `Refused{CommitAboveStream}`, an outer end closes the stream
  with `Abandon`, and while a stream over an image is open every other call of that image is
  `Refused{ActivationOpen}`.
- **The write scan.** Every `Returned` call and every `pull` that would return `Item` or `End` scans
  `trailSince` and the shadows since the position taken before the call's sentinel; a hit in a
  published range is `Failed{PublishedWrite}` with `blame` (the export whose closure first reaches
  the cell), `WriteDetail` (the ordinal, the actual that named a published cell, and the kind of
  write when the slot shows it), and the call is rolled back.
- **Data.** `readExport` of a `Data` export returns a leaf by value and copies a tree into the
  scope's cells.
- `vortex.module.max_closure_cells` is read by every walk the context makes, and
  `kDefaultMaxClosureCells` is gone (`ClosureWalkRequest` defaults to `RuntimeLimits`).

Tests: `module_lifecycle_test.cpp` (finish, publish, instantiate, and call an image routine; a
module built in another core; minting refusals; one generation per id; `DependentsLive`;
dependencies, `dependencyInstance`, and initializers once per root; a failing initializer; services
and extensions; 1,000 replace cycles flat with `oldGenerationCollected`; a held snapshot keeps the
old generation; the write scan; `readExport`; 10,000 instantiate and unload cycles flat; streams,
`ActivationOpen`, `CommitAboveStream`, and interleaving).

**Deferred, each to the card the design gives it.**

- `verifyAndLink` and the package checks are OAF-14's, with the `.xuzzpkg` loader of §6.8; the
  module-level checks it shares with `finish` are those above.
- The static `WritesPublishedCode` check reads frame descriptors, which OAF-12 derives (forms A to
  C); the dynamic write scan, which is the guarantee (§6.4), landed here.
- `run` of a `GraphEntry`, `query`, `createCallable`, the `FrameRoutine`, closure, and `Fragment`
  trampolines, `Stream`-port binding, and the derived descriptors of forms A to C are OAF-12's.
- The origin row that `inspect` reports, the store-side publishing link (one `Store::setLink` after
  the promote), `vortex.module.max_manifest_bytes`, and tests of a base-resident generation (which
  reaches a base only by promotion) are OAF-14's. `vortex.mesh.max_artifact_nodes` stayed with PR-6
  (OAF-6, landed).
- The installer modules' `ModuleId`s and records, the stdlib's 120 `exportSymbol` sites, and the
  host's 5 call sites are OAF-8's. So is the `exportSymbol` call in
  `logic_relations_errors_test.cpp`: it exports a `std:math` op under a second module, which the
  closure walk refuses (the op's chain reaches the installer module's symbol rank) until OAF-8 gives
  the installer modules their records. The 16 test lines that call `VortexStdLib::call` itself go
  with it in OAF-17.
- The image gate and per-call benchmarks of §7.10 and §7.5 are not run; no card names them besides
  OAF-11, so they are left for the owner to schedule.

### OAF-12 — Callable ABI

**Scope.** `RoutineDescriptor` derivation from the four storage forms, `createCallable`, frame,
fragment, and generator adapters that call `Cell` and `Stream` ports, the yield point, the
`GraphEntry` run, and the logic entry `query` (§7.6); no template machinery. **Edge behavior.** An
exported VQL def returns `Yielded` with its results through its `Stream` ports; a presence flag is
not a formal, an `Absent` actual to an `Optional` formal is no actual, and a `StreamHandle` actual
refuses. `run` of a VQL `GraphEntry` returns the cells of `resultSlots` as items in order, and a
stream-valued slot is flattened. A query with one `Unbound` argument yields one `Item` per solution
and `End` when there are none; a missing predicate is `MissingSymbol`; `invoke` of a `WingRoutine`
generator and `query` run nothing until the first `pull`; `renderTerm` renders `[1, 2]` for a list
answer. A failing call leaves its scope intact. Run the VQL frame, closure, export, and logic suites
and the new descriptor and entry tests; no format change.

### OAF-12 — callable ABI (landed)

OAF-12 landed these, and no template machinery (OAF-19):

- **Derivation (forms A to C).** `readModuleInfo` takes the `VortexVM`, because form A parses the
  executable descriptors: a signature row that is a reference cell names a frame descriptor (its
  argument ports are the formals, all `Required`) or a closure descriptor (each `Applied` input is a
  formal of its frame port's class; `Context`, `Capture`, and `AppliedPresence` inputs are the
  runtime's; a formal at or past `minFormalCount` is `Optional`, the variadic one `Variadic`; the
  captures are unnamed `CaptureSlot`s; `namedActuals` is `Accept` exactly when the closure
  descriptor carries formal names). Form B is a `Routine`, `Generator`, or `Initializer` with no
  signature row: one `Cell` formal per input wing slot and one `Cell` result per output wing slot.
  Form C is a `Fragment`: the head's `+d.values` descriptor, its `+d.grab` chain of `+d.name`
  parameters (VAgent keeps a member head's `$owner` off that chain), and one `Cell` result.
  `ModuleBuilder` writes form A when `Export::frameSignature` is set, and a `GraphEntry`'s
  `+d.module.output` rows from `Export::outputs`. The builder writes a yield row only with a stored
  signature, so a wing-bound `Generator` stays form D.
- **Calls.** `bind` of a shared-code export (a form-A or form-D `FrameRoutine`) runs it from the
  published cells; a `Fragment` and the wing-bound kinds run in the image. A `ClosureTemplate`, or a
  closure-described export with captures, is called through `createCallable`. Actuals are matched
  against the descriptor before any cell is written: surplus or missing ones are
  `Refused{ArityMismatch}`, `Absent` to a `Required` formal `Refused{PresenceMismatch}`, a named
  actual to a `Refuse` descriptor `Refused{NamedActualRefused}`, a `Groups` formal
  `Refused{UnsupportedPort}`, and a handle actual `Refused{WrongValueClass}`. The trampoline is one
  `InvokeFrame` (a frame), a `CreateClosure` with no captures or the callable's closure value then
  an `ApplyClosure` (a closure), or `RunCall` and `RunResume` with a `Fail` as both fail targets (a
  fragment), then a `Halt` of its own. A scalar or text actual is a fresh cell, a `Reference` a
  `CellOfReference` register naming its cell, several values or none a stream register. The call end
  forgets the trampoline's cells.
- **Results.** A frame's `Cell` result is a `Reference` to the cell the callee left, because a
  frontend's result cell can carry identity; an empty `ExactlyOne` result is `Absent` and an empty
  `ZeroOrOne` one is no value. A fragment's result is the value `RunResume` wrote. A callee with a
  `Stream` result port and a `GraphEntry` run return `Yielded` over a materialized stream: the
  call's entry becomes the stream's, each `pull` hands out the next cell as a `Reference` valid
  until `close`, and no VM code runs.
- **`run`, `query`, `createCallable`, `readExport`.** `run` enters a `GraphEntry` in the image and
  flattens its output slots. `query` builds the goal term, lowers it with `lowerQuery` under a
  `FrameLimitScope`, opens the stream, and runs nothing; the stream holds its `CompileContext`, the
  relation providers are installed again when another query's context was installed since, each
  `pull` arms the logic cycle budget and the raised frame limits, and an item holds one `Reference`
  per `Unbound` argument. `createCallable` runs a `CreateClosure` trampoline with one stream per
  capture (a `Reference` shared live, a scalar or text copied into a fresh cell) and its
  `CallableHandle` ends with the scope. `readExport` of a `View` refuses as `Unsupported` with the
  payload namespace unless a schema is registered for each of its payload blocks, copies the tree,
  and returns a `ViewHandle` over the copy that ends with the scope (`viewOf` in
  `module_runtime.hpp` is the engine side).
- **`verify` at `finish`.** The derived descriptors must parse; a `Stream` result is the only
  result, a `Routine` with one is `Malformed`, and a `Generator` over a frame needs one; a
  `ClosureTemplate` names a closure descriptor; a wing-bound `Generator`'s yield `Halt` is reachable
  from its entry and no `Return` is; and `verifyFrameWrites` (`module_verify.hpp`) checks every
  frame descriptor of `S` as §6.4 says, as `Malformed{WritesPublishedCode}` naming the export and
  the op's ordinal. OAF-14's `verifyAndLink` calls the same functions.

Tests: `module_call_test.cpp`. The code corrects this document in these places:

- **The VM lets one cursor own the stream tables** (`requireStreamCursor`,
  `V/vortex_streams.cpp:32-54`): ownership cannot start under a choice point, and while the owner is
  parked off a `Halt` no other cursor may step (`V/vortex_vm.cpp:4729-4738`). Every ABI call sits
  above a choice point, so OAF-12 made `pool[1]`, the cursor of a call in a top-level scope, the
  owner at creation and after each collection, and a backtracking stream positions its cursor at its
  first `pull`, not at `invoke` or `query`. A callee that used streams one entry deeper (a call in a
  scope above an open stream or a nested scope) failed as `Internal`. OAF-12 deferred the lift to
  OAF-15, which left it, and OAF-29 landed it with PR-24 (§7.5 rule 8): the owner follows the entry
  stack, and the priming op, `streamPrimer`, and `primeStreamCursor` are deleted. Cells such a
  context minted at creation (the primer's three) are gone from the base region.
- `renderTerm` prints a list as `[1, 2]`.
- **A clause with variables is not yet a module cell.** A Vlog variable sits on the core's one
  `d.vars` rank (`Vlog::makeVar`), which the closure walk follows out of the module into other code,
  so a `PredicateSet` whose clauses have variables fails `finish` as `Unresolved`. The tests query
  facts; the `append/3` case and the 10,000-deep list recursion of §16.1 wait for OAF-17, whose
  Vprolog packages need the walk to stop at the variable rank. OAF-16 made the walk stop there and
  OAF-17 kept the rank's tail off the module; the cases run (see the OAF-17 notes).
- A stored form-D `defaultEntry` is not evaluated by the runtime; a derived descriptor has none,
  because VQL evaluates its defaults in the callee from the presence flag.

### OAF-6 — mesh source routes and checkpoint seam (landed)

OAF-6 landed PR-6 as a code move with no wire change:

- **Source routes.** `V/mesh_evaluator.{hpp,cpp}` keeps the artifact seal, preflight, decode,
  validation, and execution, and gains `ResultBuilder` (the `mesh:result/v2` writer, public so a
  route writes the same shape), the `SourceFrontend` interface (`checkSyntax`, `evaluate`), and the
  `SourceRoutes` table. `evaluate` takes the table; `evaluateArtifact` needs none. The VPL, VQL,
  Vprolog, and VLACE routes and their materializers are in `X/frontend_runner.{hpp,cpp}`, whose
  `sourceRoutes()` is one immutable shared table. `JobWorkerOptions` gains `sources` and `syntax`,
  and `runMeshCommand` takes the routes from the app (`apps/vquery`, `vpl`, `vprolog`, `vlace`). The
  design said `Frontend` would move above the core; it stays, because it is the tag that
  `ImmutableJob` carries and the job codec and `MeshHost` remain core.
- **Artifact cap.** `SyntaxLimits::artifactNodes` bounds a sealed artifact's cells, instructions,
  outputs, edges, and decode tokens; `tokens` bounds only a route's parser. `syntaxLimitsFor` maps
  `vortex.mesh.max_artifact_nodes`. The mesh command's deployment configuration carries no settings
  store, so it runs with the default.
- **Scheduler and checkpoint hooks.** `MeshActorRuntime::setSettingReader` is gone; the deficit
  bound is `ActorOptions::readyPerMessage`, defaulting to `kDefaultReadyPerMessage`
  (`V/actor_scheduler.hpp`), which also seeds `vagent.ready_per_message`. No VAgent composition root
  reads that setting yet, so VAgent runs with the default. `p16_ceremony.hpp` became
  `V/checkpoint_ceremony.hpp` (`CheckpointFlag`, `CheckpointCeremony`, `setCheckpointCeremony`,
  `raiseCheckpointFlag`, `checkpointFlag`); the state machine and its timing are unchanged, and
  VAgent's `vagent/p16.cpp` implements it. The VAgent design numbers left `mesh_actor.hpp` and
  `or_parallel.cpp`.
- **Tests.** `mesh_wire_golden_test.cpp` (captured before the move: two sealed artifacts, a program
  torrent hash, six job encodings and hashes, six result graphs);
  `EngineLayerBoundaryTest.TheVortexCoreIncludesNoFrontEndHeader` (no `V/` file includes `vql/`,
  `vpl/`, `vlace/`, `vicon/`, `vagent/`, or `vprolog/`, with no allowed exception); the artifact cap
  and token bound apart, the setting reaching the evaluator, a worker running only its routes and
  limits, and a zero `readyPerMessage` refused.

### OAF-8 — installer seam (landed)

OAF-8 landed these:

- **The installer.** `abi::ModuleInstaller` (`V/module_builder.hpp`, written in
  `V/module_descriptor.cpp`) is the public installer: `create` over a stdlib, a path, a version
  label, and the module's constant id; `installed()`, the path and id check a caller makes before it
  builds (PR-11); `addExport(name, entry)`, which refuses a second export of one name with
  `DuplicateExport`; and `install()`, which writes the module cell, its header and manifest rows,
  one symbol with a kind row per export in canonical order (a reference cell where an entry is
  shared or already entered), a form-D signature where a routine's parameters reach past its entry,
  and the id row, then publishes with the one `d.stdlib` link. A catalog whose cells hash to an id
  already on the rank under another path is refused as `IdentityMismatch`. The kind follows the
  stdlib's registration: a native routine is a `HostRoutine`, a cell with wing parameters a wing
  `Routine`, anything else `Data`. `abi::installModule` is a host catalog's one call.
- **The core stdlib.** `VortexStdLib::bootstrap` installs the 15 core modules of `kInstallerModules`
  through installers (`std:collections`, whose exports never answered, was removed). Of the 119
  `exportSymbol` calls (the 120 counted the wrapper), 99 are `exportTo` calls on them and 20 left
  with the UI, bridge, and application builders, whose catalogs are tables;
  `VortexStdLib::exportSymbol` and `getOrCreateModule` are gone. A second call finds every module by
  path and id and writes nothing. A module whose generation is already on the rank (a base the
  VAgent image promote reached, or a second `VortexStdLib` over one core, as the Vprolog and Vicon
  compilers make on their caller's VM) is not installed again: one id is one module, and the
  library's routines are its own cells. `mintAcknowledgement` and `registerWingRoutine` are public,
  for a host's catalog.
- **UI and application modules.** `std:ui`, `std:nav-actions` (the moved `std:nav` action list),
  `std:bridge`, and since then `std:zigzag-actions` are `U/vortex_stdlib_ui.{hpp,cpp}`, which
  `VortexHost::initHostServices` installs; `std:xuzz` is `apps/xuzz/xuzz_stdlib.{hpp,cpp}`, which
  `xuzz_app` installs on its host at startup. Both objects join the `xuzz_test` link line.
- **The host.** The two extra `bootstrap()` calls are gone (`bindManifold` installs once into the
  arena it replaces). The five `resolve` sites resolve the module by path and the export by its
  whole name (`VortexHost::exportedEntry`); a keymap action spelled `module/symbol` is matched
  against each live module's path, not split (`actionEntry`).
- **Ids.** `installerModuleId(path)` is deleted. Each installer module carries the digest of its
  cells as its id row; the constants are `kInstallerModules`, `kUiModules`, and `kXuzzModules`, and
  `ModuleInstallerTest` recomputes each with `recomputeInstallerModuleId` on a context that has run
  nothing (a run in place, through `VortexStdLib::call` or `Context::invoke`, sets
  `ranRoutineInPlace()`, which refuses the recomputation as `Unsupported`) and prints the row to
  write when a builder changes. `describe` reads installer modules through `readModuleInfo` like any
  other.
- **Lazy tables.** `materializeInstallerTables` builds a definition table (one reference cell per
  distinct entry) and an op enumeration (every instruction the exports reach by the closure walk's
  own edges, stopping at another module's cells) at the first `exportModuleToStore`,
  `exportStandardLibraryToStore`, or recomputation, and writes nothing a second time.
- **`logic_relations_errors_test.cpp`** installs its `a`, `a/b`, and `m,1` modules through the
  installer instead of `exportSymbol`.

Tests: `module_installer_test.cpp` (the recomputed ids of all three catalogs, the refusal after a
run in place, one export per symbol after a host and a worker context, the core catalog without UI
modules, lazy tables built once, a duplicate export), and the benchmarks
`module_installer_benchmark_test.cpp`, `module_call_benchmark_test.cpp`, and
`module_image_benchmark_test.cpp`, whose numbers are in §7.10. The stdlib transcript fixture did not
move: `group_opcode_transcript.txt` records a bare `VortexCore` and VM, whose genesis OAF-8 does not
change. The code corrects this document in these places:

- A `HostRoutine`'s descriptor is derived from its entry's wings (form B), so it stores no
  signature; `readModuleInfo` reads form B for `HostRoutine` with the `Host` convention. Without
  this the signatures alone kept worker start out of its bound.
- `std:xudu` is not installed and the nav action list is `std:nav-actions` (§13.4).
- The formula's `n_op` term omits the ops record cell; the lazy tables write it.

**Deferred.** The base-resident regime of the image gate, checks (2) and (4) of U-Q19, and the
collection-trigger cost are OAF-14's, with promotion. The 16 test lines that call
`VortexStdLib::call` itself, and `VortexStdLib::resolve`, `has`, and `call`, go in OAF-17. A context
over a base that carries an installer generation resolves the base's module cells, whose host
routines this context's stdlib did not register, as before this card; the VAgent image promote that
copies the rank into a lineage converts in OAF-16 (§11.3). OAF-16 resolved it: such a context's
stdlib adopts the base's generation (`ModuleInstaller::adopt`), see the OAF-16 notes below.

### OAF-14 — Packaging, promotion, cross-store, and mesh admission

**Scope.** Module packages as `.xuzzpkg` containers (§6.8): the packager, the loader's seven checks
and their named refusals, and PR-23; the export-time id compare of §6.9, the host vouch rule
(`U/vortex_host.cpp:698-715`), the promotion-bound setting in place of the literals, the shared home
mapping, the origin row, `StoreModuleLocator`, read-only mounted modules, writable promoted copies,
and module-backed `programRef` admission by each adapter. Convert `exportProgram` and
`exportModuleToStore`; both exporters seed `Store::sliceGenesis` when the destination has no home
and carry the arena's dimension rank (§6.9). VAgent lineage seeding converts in OAF-16 (§11.3).
**Edge behavior.** The first step runs `verify` over every module that the existing export suites
produce and lists each refusal for a `WritesPublishedCode` frame (§6.4). A reference into another
module's cells, or to an unnamed outside cell, is refused as `Unresolved` before any destination
write; a rejected target in the relocation branch is `ReferenceTargetOutsideWalk`, tested with a
predicate that rejects one target; a reference to `home` maps in a base arena and is refused
unvouched in a base-less one. Promoting one module copies no sibling and no store metadata, and a
module whose cells were written after its id was computed fails `IdentityMismatch` and writes
nothing. A stdlib export into a store with no genesis is seeded by the exporter, and its import
returns every module cell; an import of a store with no `d.dims` rank is
`Malformed{MalformedPackage}`. The rest is the §16.1 "Serialization", "Packages", and "Mesh and
store" rows. Manifest format 1; ops, mesh, and container versions unchanged. Add
`module_package_test.cpp`, `module_promotion_test.cpp`, `module_cross_store_test.cpp`, and
`module_mesh_admission_test.cpp`, and compare promoted meaning with `store-dump --section=ops`.
`module_package_test.cpp` covers every refusal of the §16.1 "Packages" row, and one test beside
`store_loader_test.cpp` covers PR-23.

### OAF-14 — packaging, promotion, cross-store, and mesh admission (landed)

OAF-14 landed in one merge. It landed these:

- **Export (`V/module_promotion.{hpp,cpp}`).** `abi::exportModule(core, module, store, options)`
  runs the closure walk first, compares its id with `M +d.module.id` (`IdentityMismatch`, naming the
  module, with nothing written, not even a genesis), returns the destination's existing module when
  its `d.stdlib` rank holds the id (`ExportedModule::existing`, nothing written), seeds
  `Store::sliceGenesis` on a destination with no home, and promotes with the walk's vouch list, the
  arena's ephemeral dimensions carried, `maxOps` the copy set plus the dimensions, and `followEdge`
  "the target is in `S_copy` or is a dimension". A promote refusal is `Unresolved` with its reason.
  Then, when `ModuleExportOptions::sealedAs` names the scroll the destination is published under and
  the module carries no origin row, it records the destination's `MakeCell` of the module cell as
  `M +d.module.origin` (a `ForeignOpHandle` cell); a module that already has one, an imported one,
  keeps it through `promote` and `importCells`. The last write is the publication: one
  `Store::setLink` from the destination rank's tail. `VortexStdLib::exportModuleToStore` (which now
  finds the module by its whole path, `findModuleByPath`) and `exportStandardLibraryToStore` return
  `Result<ExportedModule>` and `Result<std::vector<ExportedModule>>`; the latter exports module by
  module, each with its own promote and link, so it no longer walks the whole rank and one module's
  promote copies no sibling. `storeModuleRank`, `storeModuleId`, `storeModuleOrigin`, and
  `storeDimensionList` read a store's modules.
- **The bound.** `vortex.module.max_closure_cells` bounds the walk and so the promotion:
  `VortexStdLib::setModuleClosureBound`, applied by the host and by `Runtime::createContext`, and
  the host's program promote's `maxOps`. The literals 100000 and 200000 are gone.
- **Format.** `kModuleManifestFormat` is 1. The format row is hashed, so the 18 installer ids of the
  core, UI, and Xuzz catalogs were regenerated (`ModuleInstallerTest` prints the rows). Ops, mesh,
  and container versions are unchanged.
- **PR-23.** `SessionValidationError::WrongPackageKind`; the `SessionPackage` overload of
  `importStorePackage` refuses a manifest with `module_format` before it writes a file, unless
  `ImportStorePackageOptions::acceptModulePackage` (set only by the module loader).
- **Packages (`V/module_package.{hpp,cpp}`).** `buildModulePackage` and `packModule` take a store
  with exactly one module on its rank and a `PackageSigner` (device id, key, master fingerprint, and
  the author's existing certificate), and write the §6.8 layout: `ops.nodes`, `store.tables`, an
  empty `primedia.slice`, one fragment per merged interval of the listed spans, `timestamp` 0,
  `base_version` 0, `head_version` the store's latest microversion, and the five `module_*` keys.
  `loadModulePackage` runs checks 1 to 7 and returns the materialized store, its reader, the module,
  the recompute's closure, and the origin. `Context::verifyAndLink` runs it, refuses a missing or
  disagreeing id row as `IdentityMismatch`, returns the existing generation for an id the context
  holds with no cell written, imports `S_copy` with `importCells`, recomputes the id in the context,
  checks dependencies, services, extensions, and op ordinals, registers the ops, and runs OAF-12's
  `verifyCode` (the `WritesPublishedCode` and descriptor checks `finish` runs).
- **Host library commands.** `:export-lib` (`VortexHost::exportLibrary`) writes a `.xuzzpkg` signed
  by `librarySigner()`: one set with `setLibrarySigner`, or the default user permascroll's device
  key under a certificate the host makes once. `:import-lib` (`importLibrary`) reads a file through
  the seven checks, materializing its store in a scratch directory it removes, imports the module,
  and publishes it once; a directory is read as a library store, as before.
- **Cross-store.** `StoreModuleLocator` (`module_abi.hpp`) and `locateModule` (a module on a mounted
  store's rank by its id row, recomputed: `MissingModule` or `IdentityMismatch`). A read-only
  mounted module is one in a `ContextBase` store, which a context resolves and instantiates with no
  import; a writable destination receives `exportModule`'s promoted copy.
- **Mesh admission.** `moduleProgramRef(id)` and `programRefModule(ref)` (`module_abi.hpp`) are the
  adapter's spelling of a module-backed actor's `programRef`; admission instantiates that id in the
  receiving context's set, so another id or a non-module is refused and `MissingModule` never means
  "latest". No wire form changes; jobs keep the flattened artifact.

Tests: `module_promotion_test.cpp`, `module_package_test.cpp` (every refusal of the §16.1 "Packages"
row, the round trip, determinism, a renewed certificate, the manifest bound, and the host commands),
`module_cross_store_test.cpp`, `module_mesh_admission_test.cpp`,
`StoreLoaderTest.ASessionImportRefusesAModulePackage` (PR-23),
`ZigzagVisualizerTest.CommandOmnibarViewAndLibraryCommands` (`:export-lib` then `:import-lib` of a
package, and a truncated package refused), and the base-resident image gate and collection cost in
`module_image_benchmark_test.cpp` (§7.10). The promoted meaning is compared in process, by
recomputing the `ModuleId` over the store's copy, not with `store-dump --section=ops`. The code
corrects this document in these places:

- **`exportProgram` is two functions, and neither is a module export.** The "host vouch rule" and
  `VortexHost::exportProgram` of §6.9 and PR-7 are `VortexHost::promoteAndAttachToStore`, which
  promotes a program from its entry: it has no module cell, closure walk, or `ModuleId`, so its
  vouch list stays the program's relocation map (it over-vouches harmlessly, because `promote`
  copies only what the entry reaches) and it gains only the bound setting.
  `zigzag::vortex::exportProgram` (`V/program_export.cpp`) is a whole-arena program writer with its
  own runtime-binding records and is not a promote; it is unchanged.
- **`dimensionRank` is more than the rank walk.** Over a base that already names some of the core's
  dimensions (a slice store with `d.clone`), `VortexCore` genesis links each later dimension after
  that base dimension (`mintNamedDimension`, `V/vortex_core.cpp:22-34`), off the rank that
  `rankAfter(arena, d.dims, d.dims)` walks, so `d.values` and the rest were missing and the closure
  walk refused every module (`:export-lib` in the visualizer). `dimensionRank` therefore also takes
  the base's own rank and every arena cell on a `d.dims` chain. The genesis defect itself, which
  also hides the base's later dimensions from the core's rank, is a core change outside this card
  and is reported, not changed.
- **A base-less arena cannot export a module that names `home`.** `std:goal` does, so
  `exportStandardLibraryToStore` from a base-less arena is refused (`UnvouchedReference`), as §6.9
  step 4 says; the library tests export from an arena over a store.
- **Reading `store.tables` writes the store.** `Store::storeTables()` seals the store's current
  edition as operations, so the packager reads the tables first and packages the store's latest
  state, and the loader reads the same state.
- **The loader reads text through `Store::resolve`.** `Store::read` does not serve the package-keyed
  fragments, so the loaded package carries a reader over `resolve`, which `verifyAndLink` and the
  host import through; check 7's reader is the same one, recording any answer that is not
  `VerifiedBytes`.
- `vortex.module.max_manifest_bytes` bounds `MANIFEST.tsv` after the container parses it (under its
  own member cap) and before the module section is decoded.
- `verifyAndLink` checks dependencies, services, and extensions from the imported records, so a
  refusal there leaves the imported cells as unreachable garbage; the registry is unchanged.
- `PackageView` is the package bytes, the host's directory, and the trust inputs (§7.2), and
  `inspect` reports `ModuleOrigin` (§6.1).

**Deferred.** VAgent's two lineage promotes and the runner's `programRef` are OAF-16's (§11.3), and
landed there. A module-closure mesh artifact is OAF-22 (U-Q3). `promote`'s cost growth on large
closures was OAF-30, which landed and put the large base-resident cases in the default gate (§7.10).

### OAF-15 to OAF-17 — Frontend cards

**OAF-15 (VQL and VPL).** Replace `targetLibrary` with module build options and per-def and view
exports (§11.1, §11.2); a def is exported with a closure descriptor over its frame, so the context
and capture ports are hidden. Session export per §11.1, persisted through declared roots. VQL and
VPL import syntax is deferred (U-Q4, OAF-23); the resolver and descriptors are required regardless.
A non-eligible def refuses export with its `refusalReasons` text (one test each), named definitions
stay positional and closures keep named actuals, and missing imports and selectors fail at link
time. Tests: the VQL definition, frame, closure, export, session, and mesh suites, the VPL export,
mesh, and view suites, `vql_module_test.cpp`, and `vpl_module_test.cpp`.

**OAF-16 (VAgent).** Declarations, fragments, static entries, imports, initializer, and replay
recipes map to module descriptors; the three-path gate gives way to general resolution under the
source catalog's rules; lowering stops registering a directory; the runner registers the image's
agent by find-or-replace, files `imageRecord`, `imageExtent`, and `ownModule` after the instantiate,
and unlinks them before `unload`; the own-module scans read `ownModule`; both lineage promotes
convert; and graft and learn rewrite the instance image's rank (PR-17, §11.3); `$owner` leaves the
VM; the runner writes the root `ModuleId` into `programRef` (§6.10). Lineage shape 4 is refused by
number, static captures contain no compile-arena cell, `std:goal` low-level entries are not
source-callable, dynamic `run`, member calls, and resume match current results through direct heads,
and event symbols resolve through the own-module and import table. Its first step tests which module
graft binds today. Tests: the VAgent fragment, genesis, lineage, meta, decls, executor, mutation,
adapter, and `p16` suites, a spawn and a resume over a fold that already holds a directory, and
`vagent_module_test.cpp`.

**OAF-17 (Vprolog, Vicon, VLACE, and the old module API).** Vprolog `(functor, arity)` packages,
Vicon procedure exports with `std:goal` as a dependency, VLACE imports, prelude, and closure
mapping. As the last migrator the card deletes `VortexCore::findModule`, `getOrCreateModule`, the
unconditional `exportSymbol` append, the first-match `VortexStdLib::resolve`, and the empty-vector
`VortexStdLib::call`; a `grep` for each name over `apps/` and `tests/` returns no match. `append/2`
and `append/3` coexist in source order, and a Vicon resume token and a live VLACE thunk cannot be
exported. Tests: `vprolog_module_test.cpp`, `vicon_module_test.cpp`, `vlace_module_test.cpp`, and
the existing Vlog, Vicon, and VLACE suites.

### OAF-15 — VQL and VPL exports (landed)

OAF-15 landed these:

- **Options.** `CompilationOptions::targetLibrary`, `moduleName`, and `symbolName` are deleted in
  both compilers, with `linkAsLibrary` and its `exportSymbol` call. `CompilationOptions::module`
  (`ModuleBuild`: path, version, and for VQL the exported defs and whether the query is `main`, for
  VPL the View's name) replaces them. A module compilation links nothing off home and spawns no
  cursor; its terminal is the `Halt` an executable has, and `CompilationResult::module` carries the
  unbuilt `ModuleBuilder`. `vqueryc --module PATH --export DEF --export-main` and
  `vplc --module PATH --view NAME` replace `--library` and `--symbol`, and promote through
  `exportModule`.
- **VQL defs** (`X/vql/compile_module.cpp`). Each exported def is a `Generator` over a closure
  descriptor with no captures over its frame; leading formals without a default are required, a
  default is `Optional`, a final variadic is `Variadic`, and `NamedActuals` is `Refuse`. The query
  is the `GraphEntry` `main` with `resultSlots` as outputs, and its context cells and initial
  bindings are a `vql.data-bindings` record. A module with a contract opcode lists
  `vql.contract-executor`, so a context that takes it installs the executor in its setup (typed
  formals already emit one).
- **Refusals.** By name: a def that is not frame-eligible, with the analysis's `refusalReasons` text
  (one test per reason that source reaches: 19 rows in `VQLModuleRefusalTest`); a def that captures
  call-site aliases, or whose defaults read them; a path-functor formal; a def whose frame, or a
  frame it reaches, steps a dynamic view; an unknown name. Analysis reasons that only an internal
  AST shape reaches (an empty variable or lambda parameter name, a noncanonical captured selector)
  and those a front-end check refuses earlier have no source test.
- **Session export** (`X/vql/session_module.hpp`). `SessionModuleExporter` compiles the current
  definition map in a scratch arena, retires the previous generation and collects, then imports and
  publishes the new one (§11.1). Equal definition sets hash to one `ModuleId` whatever the version
  label. Tests: redefinition, a refused export that keeps the previous generation, 1,000 replacing
  exports that stay flat with each old generation collected, and an instance that keeps an old
  generation live.
- **VPL view** (`X/vpl/compile_module.cpp`). The result is a `View` whose definition is its
  `vpl.view` record (§11.2). A program that writes onto home's own rank (`5⍳d.1` anchors there) is
  refused at promotion as `Unresolved`; `⍳5` uses a private anchor and exports.

The code corrects this document in these places:

- **In-place compilation does not stay flat.** Compiling a VQL module in the context's arena and
  publishing with `replaceExistingPath` declines every collection as `Unmovable`: the new module's
  closure descriptors sit above the old region and cannot move. Hence retire before publish.
- **A module that names home promotes only from an arena over the store.** Every VQL `main` names
  home (its default context), and promote maps a reference to the source's home onto the
  destination's only when the arena has a store-backed home (`ArenaManifold::homeCell`). From a
  base-less arena, `exportModule` refuses it as `Unresolved` (`UnvouchedReference`), so `vqueryc`
  and `vplc` compile a module bound for a store over that store.
- **The Stream-port limit stood.** OAF-15's exports worked at the first call depth only; the nested
  case failed as `Internal` (§11.1), and OAF-15 made no VM change. OAF-29 lifted it (PR-24).
- **Not done here.** Source-level imports (OAF-23) remain deferred, so "missing imports and
  selectors fail at link time" has no VQL or VPL source form to test. `VQLEngine` has no export
  command; a host passes `VQLEngine::userDefs()` to the exporter.

Tests: `vql_module_test.cpp`, `vpl_module_test.cpp`, and the migrated compiler, emitted-shape,
typed-variadic, and `vplc` CLI tests.

### OAF-16 — VAgent exports, imports, initializer, and the instance image (landed)

OAF-16 landed in one merge. It landed these:

- **The first step.** In a context that lowered a program, the first `+d.stdlib` member of home is
  `std:memoize`, because the context's `VortexStdLib` publishes its installer modules before
  lowering appended the agent's module; a bare goal name, which the executor resolved there, did not
  resolve (`VagentModuleTest.ABareGraftNameBindsTheAgentsOwnTable`). The `graft_*` and `learn_*`
  calls in source are checked but not yet lowered to run, so the test reads the resolution the
  executor's bind set makes, not a graft from source.
- **The module (`X/vagent/module.{hpp,cpp}`).** `agentModule` turns a lowered program into a
  `ModuleBuilder`: every declaration a `Data` export over its symbol, every agent `def` a `Fragment`
  over its head (form C), the `Initializer` `$initialize` over a status op with the declaration
  table as its required `vagent.declarations` payload, every instruction of the code as the op
  enumeration, and a dependency on each imported path that names a module with an id (`std:goal`;
  `std:agent` and `std:meta` are the checker's catalogs and the executor's verbs, not modules). The
  `Initializer` reports that the image is whole: an agent's creation runs in its first turn, where
  the executor interprets the `$create` steps the VM cannot run.
- **Lowering.** `lowerProgram` writes no cell on home and calls no `getOrCreateModule`: the
  declaration symbols hang on the declaration table's `+d.decl` rank, the table names its agent, and
  the program's op record is filed on the table. `LoweredImage` loses `ownModule`, `directory`, and
  `imageExtent`, and gains `path`, `declarations`, `initializer`, `ops`, `methods`, and `imports`.
- **Registration.** `registerAgentImage` is the find-or-replace of §11.3: the first directory on
  `home +d.dirs` (minted at the tail when there is none) gets the image's agent as its head, the
  members after it kept; then `imageRecord`, `ownModule`, and, last, `imageExtent`.
  `unregisterAgentImage` unlinks the agent, a directory the registration minted, and the three
  records. `loadAgentImage` is the runner's order (finish, publish, instantiate in an ABI context
  over the filed fold, `imageModule`, register), reaching the context's cells through the
  `VortexVM &` of its setup hook, and `unloadAgentImage` tears down before `unload`.
  `registerInPlace` builds a template in the lowering core and registers it, for suites that drive
  turns there.
- **The runner.** `apps/vagent/main.cpp` loads the image, seeds the lineage from the ABI context's
  home, writes `moduleProgramRef(id)` into the spawn's `programRef`, and unloads at the end. Its
  output for the 23 programs of `tests/samples/vagent/` is the output before the card.
- **The own table.** The executor's bind set and the adapter's genesis roots take the table the
  `ownModule` record names (`ownDeclarations`); an event symbol resolves there, never by first match
  across modules. `MetaRuntime` scans `+d.decl`: the own path names the own table (the published
  template at that path is never read or written), another path the declaration table of its module,
  and a bare `plan_named` label the own table only. `graft_method` and `learn_method` rewrite the
  image's table, and genesis replays them there.
- **Graft per generation, priced and not chosen.** A generation per graft would run `finish`'s two
  closure walks (one in the compiler, one in the context), import the closure, register its ops and
  publish, all proportional to the module, against one link and one cell for a rewrite of the
  image's table. The image is outside the `ModuleId`, so the rewrite breaks no published identity.
- **Lineage promotes.** `seedProgramImage` and `regenesisCycle` vouch `abi::collectVouchList`: the
  promote's own walk from their roots (every link but `d.dims`, a held cell expanded, an unheld base
  cell or a proxy an endpoint, a reference followed to what it names), vouching every reference cell
  it meets but one naming `home`, in place of every handle the arena holds. `regenesisCycle` is the
  exception to "instances are never promoted" (§6.7). The lineage shape stays 5: the agent's records
  are unchanged, and the program-side records are found again through `ownModule`; a lineage written
  before the card has no `ownModule` record and binds no own table, so its bare names refuse.
- **OAF-8's deferred item.** A `VortexStdLib` over a base that already carries an installer
  generation adopts it (`ModuleInstaller::adopt`): each export's routine is registered on the base's
  entry, its native kind directly and its wing parameters through one lockstep walk over both copies
  (`VortexStdLib::mirrorRoutine`), which follows an edge only where both copies have it, because a
  rank the library shares with later writers runs on past the library's last cell in the base alone.
  `Context::bind` of a base `std:math/abs` or `sys:array/tally` then runs
  (`VagentModuleTest.AContextOverAnInstallerGenerationRunsItsRoutines`).

The code corrects this document in these places:

- **`d.vars` is not content** (§6.4). Vlog's one variable rank put `std:logic` inside every VAgent
  pattern's closure; the walk, `importCells`, and `exportModule` treat it as bookkeeping, and
  `std:logic`'s installer id moved.
- **The payload root is the declaration table**, not the agent cell, and the op record is a module
  cell on it (§11.3).
- **`importCells` minted an empty scratch span** for an empty text, which `promote` read as a
  labelled scalar and crashed restating; it mints no content now (§6.9).
- **The `d.symbols` rank of an image is not VAgent's**: graft and learn rewrite the declaration
  table (§6.9, §11.3).

Tests: `vagent_module_test.cpp` (the first step, the exports, an exact import, the runner's
registration and teardown, a context over the fold binding the image, genesis over the image's
records, find-or-replace over a held directory, the base installer generation, the vouch rule, and
pattern variables inside a module), the registration and lowering cases in `vagent_decls_test.cpp`,
and the executor, adapter, lineage, plasticity, meta, mutation, genesis, and `p16` suites moved to
the declaration table and in-place registration (`tests/support/vagent_image.hpp`).

**Deferred.** The checker's three-path gate (`X/vagent/checker.cpp:2790-2794`) stays: `std:agent`
and `std:meta` are not modules, so general resolution cannot give the same diagnostics until they
are; that is OAF-27 (§15). Lowering `graft_*` and `learn_*` source calls to run is VAgent's own
work, outside this design. The 10,000-cycle scenario with a registered VAgent module (§16.1) and a
test that no static capture names a compile-arena cell outside the module are OAF-10's, and landed
there (§16.4).

### OAF-17 — Vprolog, Vicon, and VLACE modules, and the old module API (landed)

OAF-17 landed in one merge. It landed these:

- **Vprolog** (§11.5). `getOrCreatePredicate` keys by `(functor, arity)`, so `join/2` and `join/3`
  are two predicate cells; the name-keyed `predicates_` map is gone. `Compiler::moduleOf` exports
  each key as a `PredicateSet` with `std:logic` as its dependency.
- **Vicon** (§11.4). `withExports()` makes `compile` emit `main`'s shell and one stub per procedure
  and keep the op enumeration; `Compiler::moduleOf` exports each as a wing-bound `Generator` whose
  yield point is `VICON_HALT` and the result cell, with `std:goal` as its dependency.
- **VLACE** (§11.6). `import` resolves on the compiling core by exact path and key; `moduleOf`,
  `publishModule`, and `installPrelude` build modules of `Data` exports, and the prelude is the
  module `std:fun`, built at its first import.
- **The old module API is deleted** (§13.1): `findModule`, `getOrCreateModule`, `exportSymbol`,
  `VortexStdLib::resolve`, `has`, and both `call`s. `runHostRoutine` is the `Host` path of
  `Context::invoke`, the raw-call refusals and their tests are gone, and `:call` runs through
  `VortexHost::callRoutine`.

The code corrects this document in these places:

- **`importCells` keeps the `d.vars` tail off the module** (§6.9). Every new Vlog variable is linked
  at the rank's tail, so a query in a context that had imported a module with variables wrote the
  module's last variable and failed as `PublishedWrite`. The import now links one fresh destination
  cell after the module's variables.
- **The list recursion is quadratic in its depth.** `deep/1` over a list 10,000 deep returns `10000`
  through `Context::query` in about three minutes; the solver's time grows with the square of the
  depth (the `vprolog` binary before the card: 1,000 deep in 1.1 s, 2,000 in 4.1 s, 4,000 in 18.7
  s). The test runs 2,000 deep. The cost is the solver's, outside this card; it is OAF-31.
- **A user predicate named like a `std:logic` one answers twice.** A query's candidates are
  `std:logic`'s predicates and the module's, matched by name, so a user `append/3` answers once from
  each (the binary before the card gives 14 answers for `append(X, Y, [1, 2])`). The tests use
  `join/2` and `join/3`; the fix is OAF-32.
- **`main` has a shell** (§11.4), and **VLACE exports are `Data`** with a `vlace.constructor`
  payload for constructors, not closure-ABI callables, and an importing VLACE module is not built
  (§11.6). Since 2026-12-23 a function is exported as its callable form, a `Generator` with its lazy
  value on a `vlace.value` payload (§11.6).
- **The Stream-port limit does not reach Vicon.** A Vicon generator uses choice points and no stream
  opcode, so a second instance's generator runs in a scope above an open stream; the stream's own
  instance refuses as `ActivationOpen`. OAF-17 hit the limit nowhere.

Tests: `vprolog_module_test.cpp`, `vicon_module_test.cpp`, `vlace_module_test.cpp`,
`vlace_prelude_test.cpp` (now importing `std:fun`), the call-limit tests on the fixture's context,
and the installer, routine-registry, and benchmark suites moved off `call`.

**Deferred.** Calling a VLACE function through `Context::invoke` (its thunk-passing call on the
frame and closure ABI) and a `vlace.types` payload the type checker reads are OAF-28 (§15). Building
a VLACE module that imports another needs the walk to stop at a dependency's definitions; that is
OAF-23's, with source imports and `ext.linked-calls`. A context over a base whose `d.vars` rank ends
on a base-resident module's variable would write that variable on the first new one; `exportModule`
chained variables at the store rank's tail as `importCells` did before this card; OAF-10 fixed it
(see the OAF-10 notes). Vicon module persistence stays a later frontend card (§11.4).

### OAF-10 — conformance, boundary checks, docs, and the gate (landed)

OAF-10 landed these:

- **The conformance matrix** (§16.4): every case of §16.1 and §16.2 mapped to the test that shows
  it, or to the card it waits for. `tests/xuzz/module_conformance_test.cpp` holds the cases no
  card's suite carried.
- **Boundary checks** (`EngineLayerBoundaryTest`): `TheEngineIncludesNoUiOrProgramHeader` and
  `TheVortexCoreIncludesNoFrontEndHeader` were there; `NoSourceNamesADeletedModuleSymbol` scans
  `apps/`, `src/`, `include/`, `tests/`, and `tools/` for `findModule`, `getOrCreateModule`,
  `exportSymbol`, `targetLibrary`, `rawCallRefusal`, and `VortexStdLib::resolve`, `has`, and `call`,
  and checks that the class declares no member of those three names;
  `TheOpcodeTableNamesNoSourceLanguage` reads `OpcodeKind`, every table identifier, and `Family`,
  and allows only `VqlCompare` and `VqlAdd` (U-Q1). The consumer header's three includes stay in
  `ModuleAbiSurfaceTest.TheConsumerHeaderIncludesOnlyItsThreeHeaders`.
- **Three gap fixes**, each in a landed card:
  - `exportModule` (OAF-14, the deferred item of OAF-17). The promote copied the `d.vars` links of a
    module's variables and of the carried `d.vars` dimension, which made them the head of the
    store's rank and cut off the variables already there; step 3b then chained them at the "tail",
    which was one of them, into a cycle. Step 3b now clears those links, restores the head the rank
    had before the promote, chains the variables at its end, and links one store cell after them, as
    `importCells` does (§6.9). Without it a context over such a store linked its first new variable
    (the stdlib mints some at creation) onto a module's variable, writing published code outside any
    call.
  - `Context::unload` (OAF-11c). The context collected only when a scope ended or in `publish`, so a
    host that instantiated and unloaded without calling anything grew without bound (2,861 cells a
    cycle for a small VAgent module). `unload` now collects past the trigger, as §7.14's "the stack
    is empty" rule says.
  - Per-call arming (OAF-11c). A budget stop thrown out of C++ minting (`instantiate`'s image
    import, `makeScalar`, `readExport`, `finish`, and `verifyAndLink`) skipped the restore, so the
    call's cell ceiling stayed armed and every later mint of the context failed. An `Unwind` guard
    restores the owner's limits on that path.
- **Docs**: `docs/xanadu.md` describes modules, the `vqueryc` and `vplc` module flags, and
  `:export-lib` and `:import-lib` packages; `docs/vagent-user-guide.md` describes `vagent run`; the
  `xanadu-engine` skill names this document.
- **Cards**: OAF-27 to OAF-33 (§15) hold the deferred items and open findings.

**The home reference of a bare-arena VQL `main`.** Every VQL `main` names `home` (its default
context), and §6.9 step 4 maps a reference to `home` only when the source arena has a store-backed
`home`; from a base-less arena `exportModule` refuses it as `Unresolved` (`UnvouchedReference`).
This is the approved rule, not a gap, so OAF-10 makes no change: a module bound for a store is
compiled in an arena over that store (`vqueryc -o STORE --module PATH`, §11.1), which
`docs/xanadu.md` now says. Mapping `home` from a base-less arena would be a change to §6.9 and the
owner's 2026-12-09 ruling.

### OAF-19 to OAF-26 — separate and deferred cards

The owner's rulings of 2026-12-13 created these cards. None is a dependency of OAF-1 to OAF-18, and
none changes a default of this document.

- **OAF-19, inline templates (`ext.inline-templates`).** Its own card, for niche cases. The owner
  scheduled it with the extension cards on 2026-12-14, and it is designed and sized (M) in
  [`vortex-module-abi-extensions.md`](vortex-module-abi-extensions.md) §11, on the design of
  `vortex-vql-scalar-extraction.md` §3 and §6.3. OAF-12b needs it; nothing in the core does. It
  landed as `430920bb`.
- **OAF-20, actor hot upgrade (U-Q6).** Its own plan and a spike, separate from this design. The
  plan decides what an upgrade of a live actor is (this document specifies none, §7.12), and the
  spike measures it. Its output is a plan document and a spike report; any code change is a register
  entry of that plan.
- **OAF-21 to OAF-26, deferred (U-Q2, U-Q3, U-Q4, U-Q5, U-Q11, U-Q14).** Each stays at its "no, not
  in this workstream" default and is a card of its own. The owner's ruling of 2026-12-13 scheduled
  them after every other card, the extension work included; the ruling of 2026-12-14 changed that
  for OAF-23 and OAF-25, which now run with the extension cards after OAF-30. OAF-21, OAF-22,
  OAF-24, and OAF-26 stay scheduled after every other card. Deferred is not refused: a card is
  sized, and gets its own register entries, when it is scheduled. OAF-23 (U-Q4, source-level VQL and
  VPL imports) also carries `ext.linked-calls` (§17), the extension that lets compiled code call a
  dependency, with the version rule that
  [extensions §9](vortex-module-abi-extensions.md#9-extlinked-calls-oaf-23) designs; the nearest
  consumers are VQL imports (step 2) and, for a different call form, VLACE imports. OAF-25 (U-Q11,
  `ext.tail-call`) is designed in
  [extensions §8](vortex-module-abi-extensions.md#8-exttail-call-oaf-25).

## 16. Conformance-test requirements

The conformance suite is part of the ABI. It lives in `xuzz_test` (headless), with fixtures under
`tests/samples/vortex/modules/`. No test opens a window or bypasses the XDG guard.

### 16.1 ABI edge-case matrix

| Area                      | Required cases                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                           |
| ------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| Handles                   | Wrong context, fabricated token, reused generation, stale witness, handle after unload, `bind` with an instance of another module, `std::optional` absence; handle table size flat across 10,000 publish, instantiate, unload cycles; a scope-bound `CellHandle` is `Stale` after its scope ends, whether the end committed or rolled back, and a stream `Item` reference is `Stale` after the next `pull` of a backtracking stream or after `close`.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                    |
| Values                    | `Absent` vs `false` vs zero vs empty text vs empty stream; a reference to a released cell reads `Absent`; typed bits vs text; signalling NaN refusal; moved `OwnedValue`; `copyFor` of a shadowed base cell into a second context refuses, and so does a copy into a context that shadowed it; round trip with `CellValue`; `read` returns text that outlives the scope; a `Reference` result is `Stale` after its scope.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                |
| Scopes and streams        | Interleaved pulls from two streams in one context return `NotInnermost`; out-of-order close; `compact()` and `reclaim()` refused while a stream is open and allowed after each close; a failed call followed by a successful call that reuses the released cell numbers (stale `cellReferences_` and `opcodeMap_` entries are scrubbed); two calls in one scope where the second fails with `NoSolution` leave the first call's `Reference` result readable and the scope ending with `Commit`; `end()` with a stream above it closes the stream and succeeds; an early return with a stream open, and a vector of nested scopes destroyed in forward order, leave the context usable; open, pull to `End`, close, and open another stream in one scope; `invoke`, `makeScalar(CallScope &, ...)`, `createCallable`, `readExport`, and `release` of a `StreamHandle` each return `NotInnermost` when an entry sits above their target, and `release` of a non-stream handle works; `beginScope` above the stream works (pull, nested scope, call, read the result, end it with `Rollback`, pull); `end(Commit)` of a nested scope above an open stream is `Refused{CommitAboveStream}` and leaves it open, and its destructor rolls it back; `close(Commit)` of a query after one `Item` keeps that solution's bindings, closes the stream, and produces no further solution, and `close(Commit)` of a Vicon generator keeps its first produce write; after `End`, `Failed`, and `Cancelled` a further `pull` repeats the outcome, and `close` succeeds once and is `InvalidHandle` the second time.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     |
| Scopes and streams (ends) | `end()` twice succeeds; a refused `end(Commit)` changes nothing; while a stream over one image-class export is open, `invoke` and `run` of any other image-class export of the same instance are `Refused{ActivationOpen}` and are accepted after `close`; a `Rollback` scope at first use followed by a successful call at the same depth leaves the pool cursor intact.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                |
| Minting under open        | `instantiate`, `publish`, `retire`, `verifyAndLink`, `ModuleBuilder::finish`, and context-level `makeScalar` return `OpenScope` while a scope or stream is open; `bind`, `adopt`, `release`, and `resolve` do not; a `makeScalar(CallScope &, ...)` handle is `Stale` after the scope fails.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                             |
| Cut and choices           | A Vicon `until` called inside a scope that sits above an open stream leaves the scope's sentinel, the stream's choice points, and both marks intact; a `Cut` with a literal barrier is refused at verify when the cut floor is declined, and VQL's `depthOffset` and Prolog's `afterChoice` barriers verify; a `pull` sets the floor, so a barrier-0 `Cut` in a resumed generator leaves the scope's choice point alone.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                 |
| Retention (§7.14)         | Read through `Context::retention()` (cell count, `pinned`, region count, `trigger`, collections, declines, last decline) on a context over a real `WorkerContext`, whose bootstrap runs before the pool. After `createContext`, `pinned` equals `cellCount()`. On a context that has published one module and instantiated it, 10,000 `invoke` calls each of an image `WingRoutine` that writes a `Reference` output, of a `Host` `GoalWhile` routine (which leaves named cursors), and of a returning frame callee leave `cellCount()` below `pinned + kept + vortex.abi.reclaim_cells` plus one call's cells, run at least one collection, decline none, and leave the `d.cursors` rank as long as the pool (`vortex.abi.max_scope_depth` cursors). On a fresh context over a real `WorkerContext`, 10,000 calls of an installer `fold` with a reference actual decline none and stay flat, and so do 10,000 cycles of a registered VAgent module that the runner unlinks before each `unload`. 10,000 `Rollback` scopes leave `cellCount()` and the size of `opcodeMap_` (read through `FrameTestAccess`) flat. A committed call that wrote a reference into an image register, then a collection, then the same call again: the second call reads its own value, and the published template still recomputes its `ModuleId`. A held-closure root survives a collection and applies with the same result; an `adopt`ed op cell and a built, unpublished `ModuleHandle` keep their op registrations through a collection (a write to one is still refused by the tree's P15 write guard, `V/vortex_vm.cpp:271-281`) and the module then publishes. State that is updated after a publication and after an `Unmovable` decline stays flat, and `declines` counts only the `Unmovable` one. A register that holds a call's cell as an Int64 is stale after a collection, and one that holds a `CellReference` is not. A held closure whose capture refuses (a captured cell with a link) declines `Unmovable` either way. `retire` of the top generation after its handles are released frees its cells at the next collection; `retire` of a generation below a live one frees nothing and later collections still run. |
| Tables (§7.14)            | After 1,000 `Commit` invokes of a `Stream`-result frame, none of the eighteen tables holds a key that names a trampoline cell (read through `FrameTestAccess`); a key seeded above the floor into each of the nine persistent tables and the four transient ones a quiescent VM may hold is, after a collection, renamed or gone, and `forgetCells` and `pruneAssemblyState` erase a key seeded into all eighteen, and a `weak_ptr` owner is never rebuilt; two `streams_` entries that share one payload through `CopyCellRefs` are renamed once; `rekeyAfterReclaim` on a VM with a live frame or choice point throws and changes nothing, and a VM whose `guardScopes_` holds a key with an empty stack is not quiescent (§7.14); a `SequenceIteratorState` whose `chunks` alias a `streams_` vector shares one rewritten payload after the rekey; a `streamCursor_` and a `resumeValues_` entry are reset or empty after it; a table added to the macro without a restore flag fails to compile; `invoke`, `ModuleBuilder::finish`, then `publish` (which collects) leaves the published module's ops readable and runnable; a call that leaves a stream cursor, a group owner, and an activation frame, then a collection, then another call, finds each table renamed or empty; a truncating end followed by a call that reuses the released cell numbers finds no stale `opcodeMap_`, `memoizedOps_`, or `cursorPC_` key; `rekeyAfterReclaim` renames `a` to `b` while a stale `b` is present and keeps the renamed entry.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        |
| Calls                     | Positional and named arity and presence checks before effects; defaults in callee scope; `ZeroOrOne` returns no value, not `Absent`; a `Groups`-port descriptor refuses an ABI call; an exported VQL def with `Stream` ports is a `Generator`, and `invoke` returns `Yielded` with one item and then `End`; a presence flag is not a formal and is set exactly when an actual was supplied; an `Absent` actual to an `Optional` formal is no actual, and to a `Required` one is `PresenceMismatch`; a `StreamHandle` actual refuses; a VQL lambda call returns `Yielded`; a `WingRoutine` generator yields at its yield point; `run` of a `GraphEntry` is `Yielded` over its outputs, a stream-valued output slot is flattened, and an empty one is `End`; `query` with `Unbound` arguments yields one `Item` per solution, with a wrong argument count `Refused{ArityMismatch}`; the answers of `append(X, Y, [1,2])` render as `[]`, `[1]`, and `[1, 2]`, one per `pull`, `read` of a compound answer is `Refused{WrongValueClass}`, of an unbound variable `Refused{UnboundVariable}`, and of the atom `''` empty text, and `renderTerm` prints the variable; a cyclic answer is `Refused{CyclicTerm}` from `renderTerm`; `invoke` of a `WingRoutine` generator and `query` run nothing until the first `pull`.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                       |
| Outcomes                  | Empty logic stream is `End`; a failing scoped routine is `Failed{NoSolution}`, not a success with no results; a budget fault in a resumed generator is `Failed`, not `End`; cancellation is `Cancelled` and rolls back; `BudgetDetail` names the dimension where the site does; a `Generator` over a `WingRoutine` and a query return `Yielded` and never `Returned`; a generator body that finishes without producing is `End`, and a query that stops on an unexpected `Halt` is `Failed{Internal}`.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   |
| Budgets                   | Fuel, cycles, cells, scratch, and depth each exhaust independently; a default `BudgetLimit` exhausts at the root settings and never runs unlimited; an initializer that loops forever fails `InitializationFailed` with the instance set unchanged; a child cannot exceed its parent; spent fuel is not refunded by rollback; usage is present on failure; a child cell ceiling is the cell count plus the request; 10,000 default calls on one context each succeed, and one call that spends more than the root fuel fails; a call over its cell budget is `Failed{Budget}` with `BudgetDetail{Cells}`; usage on a rolled-back call that hit its ceiling reports the cells and scratch it reached, not zero; 10,000 successful frame calls on one context never fail with a backing-cell message; 70,000 `createCallable` calls on one context, each in its own scope, all succeed; a closure creation that stops on `maxValuesCreated` and one that stops on fuel are each `Failed{Budget}`; an `instantiate` whose image import exceeds the call's cell allowance is `Failed{Budget}` with `BudgetDetail{Cells}` and leaves no instance; a `query` of a list recursion 10,000 deep returns its solution under the logic limits; each `pull` of a logic stream arms its own cycle allowance; `BudgetDetail` names fuel, cycles, cells, scratch bytes, and depth, is empty for a site that does not say, and the cell-ceiling message still contains `cannot allocate beyond`.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                         |
| Reentrancy                | An ABI entry made from a contract executor during a step returns `Reentrancy`; the VM's own nested run still works.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                      |
| Serialization             | Equal bytes give equal id; a dependency or code change changes it; local `CellRef` and home ordinals excluded; two nodes with different ordinals agree; the same module installed after one sibling and after three has one `ModuleId`; an edge to `home` hashes as a boundary and an edge to another module's cell refuses as `Unresolved`; two packages of equal bytes with a different path, version label, and origin compute one `ModuleId`, and so does the same module built with its dimensions minted in a different order; unknown required extension refused; an image-class module (a `WingRoutine`, a `GraphEntry`, and a VAgent module with `var n := 1`) runs three calls that change its registers and `n` and then re-exports to the same `ModuleId`, because the calls touched only the instance image; `verify` refuses early, each as `Malformed{WritesPublishedCode}`, a frame with an op that writes a non-local, a bound `New` or `Clone` output or a `Link` target that is not a local, a `Linked`, a parameter pipeline, a condition clause that writes, and a `Call` callee that writes a non-local; the dynamic cases are in the Write scan row; `readExport` of a `Data` tree passed to a frame that assigns through its parameter leaves the published cells and the id unchanged; a module whose cells were written outside any call fails export and `instantiate` with `IdentityMismatch` and writes nothing.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                            |
| Packages                  | A `.xuzzpkg` module package round-trips: equal cells, spans, device key, and certificate give equal bytes, the loader recomputes the same `ModuleId`, and a package that differs only in its certificate has the same `ModuleId`. Each of these is `Malformed{MalformedPackage}` with the check named, and publishes nothing: a changed byte in `ops.nodes`, `store.tables`, or a fragment; a manifest with no `ops_sha256`, `store_tables_sha256`, or fragment hash; a fragment member with no manifest entry; a listed span no fragment covers; a fragment no listed span covers; a fragment that names a scroll `store.tables` does not record; a bad signature or certificate; a `module_ops_format` other than the reader's; a `module_id` that was re-signed and disagrees with the cells; a package that lists a link package; and a session package with no module key. `xuzz session import` of a module package is refused (PR-23).                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                            |
| Finish and images         | `instantiate` of an image-class module built in the arena and of the same module published into a base store runs the same entry with the same result, and the image holds the `S_img` cells only; after `finish` and after an image import, `dimensions()` and `dimensionNamed` answer as before, and a stdlib export and import round trip returns every module cell and leaves `d.stdlib` unchanged until the caller links them; a one-agent VAgent module computes its `ModuleId` without `Unresolved`; `finish` then `publish` leaves `resolve` finding the symbols by path, `dimensionNamed("d.symbols")` equal to the cell the symbol rank uses, `d.stdlib` unchanged until `publish`, and the first `publish` not declining; a cell whose text the source's reader cannot read is `Malformed{MalformedPackage}` at `finish`; a module built in a compiler core whose dimensions are base cells (the `apps/vagent/main.cpp` shape) finishes, publishes, and runs, and the id recomputed in the context equals the compiler's; a link edge to `home` is `Unresolved` and a reference cell that names `home` hashes as `(role, home)`; an op cell that the module's own op enumeration does not name is `Unresolved`.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                               |
| Write scan                | A frame whose local holds a reference to a constant of its own module (read through `Link`) and writes it, and one that writes through a `Reference` an earlier call returned, each return `Failed{PublishedWrite}` from `invoke` or `run`, never `Yielded`, for a module built here, for a base-resident one, and for a base-resident one that no context instantiated (a dependency record included); the fault's `blame` names the export, `WriteDetail` the cell ordinal, link or value, and the actual that was passed back; the write is rolled back, the next call reads the original code, and the `ModuleId` still recomputes. After `publish` shadows the base's tail module cell, a call that writes that cell fails the same way; a call of module A that writes a cell of an uninstantiated base module B fails; two contexts over one base build the ranges once.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                          |
| Write scan (streams)      | A `Generator` over a `WingRoutine` that writes published code on its second `pull` returns one `Item`, then `Failed{PublishedWrite}`; `close` succeeds once and `close(Abandon)` and `close(Commit)` report alike; the same program abandoned after one `Item` is unaffected, and a clean generator closed either way is unaffected. Retire a generation while a callable bound to it is held: a call through that callable that writes the template through a computed reference is `Failed{PublishedWrite}`, because the range lives as long as the cells. An initializer that writes published code fails `instantiate` with `InitializationFailed` whose `cause` is `PublishedWrite`. A trail entry whose dense slot is a shadow is named by its base ref, and a dense number is never compared.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     |
| Images and import         | `instantiate` of a generation built here walks and compares the id on every instance, of a base-resident one walks only after a shadow lies in `S` (building the per-base ranges if it is their first use, and once for two worker contexts that reach it together), and of an installer module never; a host write to an arena-built template before the first instance is `IdentityMismatch` with nothing built. `readExport` of a `Data` export next to a frame routine and two other exports mints exactly the tree's cells and none of the routine's, and an image of an image-class export that shares a definition with a shared-code export holds no cell of that export's signature record. A stdlib export into a store with no genesis is seeded by the exporter, and the import round trip returns every module cell; an import of a store with no `d.dims` rank, or a link along a dimension outside the supplied list, is `Malformed{MalformedPackage}` before the first mint. `importCells` over an arena, a base, and a store returns the same dimension mapping for one module, and an operand-only dimension is re-found by name.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                      |
| Lifecycle                 | Init order and once-only; failure atomicity; duplicate export refusal; publish while a callable bound to the old generation is held; two instances of one root have two images of a stateful dependency, its initializer ran once per root, `dependencyInstance` answers for it and is `Stale` after `unload` of the root; drain; `unload` and `drain` of a `dependencyInstance` handle are `InvalidState`; unload is `OpenScope` while a stream or scope is open; host plus one worker context yields one export per `(module, symbol)`; `retire` under a live dependent returns `DependentsLive` and leaves the rank unchanged; after dependents are retired first, `retire` succeeds and an older snapshot still resolves; each replace cycle passes the previous snapshot as `base` (consumed) and holds no instance, symbol, callable, or `ModuleHandle`, so `cellCount()` is flat across 1,000 cycles of a dependency-free module published with `replaceExistingPath` and `oldGenerationCollected` is `true`; a second held snapshot or a live instance makes it `false`, the old generation stays resolvable, and the cells grow by one generation per cycle; a module published after the old one makes it `false`; an equal-id publish is a no-op; with a dependent held the old generation stays live and resolves; a service record whose id `ContextBase::setup` did not return is `MissingService`; one id has one cell, so `retire` and `lookup` by id are unambiguous.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   |
| Topology                  | Two exports of one kind both resolve their kind; six exports over one template each resolve their entry; a module with three services and six symbols round-trips; a dependent module and `std:*` both depend on one leaf without evicting each other; a failed build leaves no cell on any shared rank.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                 |
| Mesh and store            | Exact closure by `programRef` for a module-backed actor; the job path still decodes as `ImmutableJob`; raw reference rejection; live frame, closure, resume refusal; source route installs the contract executor; home mapping; unmapped external reference refuses; promoting one module copies no sibling and no store metadata; a scrub to every microversion never shows a partial module; an imported module keeps its author's origin; equal bytes with a different path or origin are one module and the second import writes nothing; one package in two contexts over different bases; resume after publish; `MissingModule`.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   |

### 16.2 Frontend conformance

- **VQL:** per-def signature; an exported def called through the ABI with `Stream` actuals;
  non-eligible def refuses export by name; named calls cannot cause effects; positional named defs;
  closure named actuals; explicit actuals in caller scope; defaults in callee scope; escaping
  closures; recursive depth; `pure` without authority; session export independent of earlier
  exports; missing contract executor refuses; `std:vql` suites.
- **VPL:** transposed, reversed, bounded, enclosed, ragged views; empty-rank clearing; dependency
  relocation; no flattening.
- **VAgent:** direct-head calls; `$owner` in the prologue; lineage 4 refused; static capture
  closure; source-catalog categories; event symbols by import table; graft on the instance image
  leaves the published `ModuleId` unchanged, and `bind` of the old key then answers the pre-graft
  head; the runner finds the image's agent through the directory it registered. After a spawn and
  after a resume over a fold that already holds a directory, `agentCellOf(1)` is the image's agent,
  `directoryMembers` lists each member once, and a moved peer appends after it; a context over the
  fold finds the image's module through `ownModule`, and graft binds it; the runner unlinks its
  registration and records before `unload`.
- **Vicon:** zero, many, exhausted, failed, cancelled; a procedure that produces three values,
  called through its export stub, yields three `Item`s and then `End`; a procedure whose body
  `write`s yields its written and produced values in program order and then `End`; a body named as
  an export entry is `Malformed`, with and without a `write` in it; consuming two results of an
  unbounded procedure leaves bounded state and `close` releases it; recursion refused; live or
  suspended resume export refused; `until` inside a scope leaves the scope's choice points intact.
- **Vprolog:** same functor, different arity; clause order; missing predicate vs no solution; an
  update view other than `Snapshot` refuses.
- **VLACE:** qualified, aliased, selective imports; prelude as dependency; escaping closure
  captures.
- **Vlog:** shared predicate keys and unification across Vprolog, VAgent, and Vicon.

### 16.3 Anti-overfitting fixtures

The wildcard scenarios (§11.8) shape these fixtures. Each runs the core behavior it needs and, for a
reserved part, the refusal that part must give until the extension is funded:

1. A pure math module and a module requiring a service the runtime lacks, loaded together: the
   second refuses `MissingService` (reserved: clock service).
1. Two modules each defining a type spelled `T` in their payloads do not collide in core, and a
   required validator that is absent refuses (reserved: validators).
1. A `Native` export in a package is `Malformed` with `MalformedPackage`.
1. A generated module rebuilt twice from pinned inputs has equal `ModuleId` and no compile-arena
   reference; one closure runs in two contexts with different home and dimension ordinals.
1. A VPL ragged and transposed view passes through two separately compiled modules, and `append/2`
   and `append/3` are imported together while a generator is abandoned after two items.
1. A v1 generator kept alive across publication of v2 finishes on v1, and a forced failure of the v2
   initializer leaves v1 running.
1. A plugin corpus of malformed references, unknown required extensions, invalid control targets,
   oversized descriptors, and cycles refuses each by name and leaves the registry unchanged, and a
   trace with deadlines and effect failure is refused as a reserved extension.

### 16.4 Conformance matrix (OAF-10)

Each case of §16.1 and §16.2, the test that shows it, and its status on the OAF-10 tree. "Passes"
means the named test runs in the default `xuzz_test` (or `zigzag_test` where it says so) and passed
in OAF-10's gate. `MC` is `ModuleConformanceTest` (`tests/xuzz/module_conformance_test.cpp`), the
suite OAF-10 added for the cases no card's suite carried. A row that waits for another card names
it. The matrix has 170 rows, each one case or a group of related cases of §16.1 or §16.2: 157 pass,
and 13 wait for a card (OAF-31 one, OAF-33 twelve).

#### §16.1: handles, values, scopes and streams, minting, and cuts

| Area    | Case                                                                                                                  | Test                                                                                                                                                            | Status |
| ------- | --------------------------------------------------------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------ |
| Handles | wrong context                                                                                                         | `ModuleValueTest.HandlesOfAnotherContextKindOrReleaseAreRefused`                                                                                                | passes |
| Handles | fabricated token                                                                                                      | `MC.AFabricatedHandleIsRefused`                                                                                                                                 | passes |
| Handles | reused generation                                                                                                     | `ModuleValueTest.HandlesOfAnotherContextKindOrReleaseAreRefused`                                                                                                | passes |
| Handles | stale witness                                                                                                         | `ModuleScopeTest.ARollbackTruncatesTheScopesCellsAndStalesItsHandles`                                                                                           | passes |
| Handles | handle after unload                                                                                                   | `ModuleLifecycleTest.ADependencyIsInstantiatedFirstAndOncePerRoot`                                                                                              | passes |
| Handles | `bind` with an instance of another module                                                                             | `MC.BindWithAnInstanceOfAnotherModuleIsInvalidHandle`                                                                                                           | passes |
| Handles | `std::optional` absence (no default or bit constructor)                                                               | `MC.AFabricatedHandleIsRefused`                                                                                                                                 | passes |
| Handles | table flat across 10,000 publish, instantiate, unload cycles                                                          | `MC.TenThousandPublishInstantiateUnloadCyclesLeakNoHandle`                                                                                                      | passes |
| Handles | scope `CellHandle` `Stale` after a commit or rollback end                                                             | `ModuleScopeTest.AFailedCallLeavesTheScopesEarlierCallsAndResults`, `ModuleScopeTest.ARollbackTruncatesTheScopesCellsAndStalesItsHandles`                       | passes |
| Handles | `Item` reference `Stale` after the next pull and after `close`                                                        | `ModuleStreamTest.AGeneratorYieldsEachItemThenEndAndEndRepeats`, `MC.AStreamItemIsStaleAfterClose`                                                              | passes |
| Values  | `Absent`, `false`, zero, empty text, empty stream distinct                                                            | `ModuleValueTest.AbsentFalseZeroAndEmptyTextAreDistinct`, `ModuleCallTest.AQueryYieldsOneItemPerSolutionAndRendersListAnswers`                                  | passes |
| Values  | reference to a released cell reads `Absent`                                                                           | `ModuleValueTest.AReferenceRoundTripsAndToAReleasedCellReadsAbsent`                                                                                             | passes |
| Values  | typed bits vs text                                                                                                    | `MC.TypedBitsAreNotText`                                                                                                                                        | passes |
| Values  | signalling NaN refused                                                                                                | `ModuleValueTest.ASignallingNaNIsRefusedAtTheBoundary`                                                                                                          | passes |
| Values  | moved `OwnedValue`; `read` text outlives the scope                                                                    | `ModuleValueTest.ReadTextOutlivesItsScopeAndAMovedValueKeepsIt`                                                                                                 | passes |
| Values  | `copyFor` of a shadowed base cell, out of and into a shadowing context                                                | `MC.CopyForOfAShadowedBaseCellRefuses`                                                                                                                          | passes |
| Values  | round trip with `CellValue`                                                                                           | `ModuleValueTest.AbsentFalseZeroAndEmptyTextAreDistinct` (each class written and read back)                                                                     | passes |
| Values  | `Reference` result `Stale` after its scope                                                                            | `ModuleScopeTest.AFailedCallLeavesTheScopesEarlierCallsAndResults`                                                                                              | passes |
| Scopes  | interleaved pulls are `NotInnermost`                                                                                  | `ModuleStreamTest.TwoStreamsInOneContextCannotInterleave`                                                                                                       | passes |
| Scopes  | out-of-order close                                                                                                    | `MC.AnOutOfOrderCloseIsNotInnermost`                                                                                                                            | passes |
| Scopes  | `compact()` and `reclaim()` refused while a stream is open, allowed after                                             | `MC.CompactAndReclaimRefuseWhileAStreamIsOpen`                                                                                                                  | passes |
| Scopes  | failed call, then a call reusing its numbers, finds no stale key                                                      | `ModuleScopeTest.AFailedCallReleasesItsCellsAndTheNextReusesThemClean`                                                                                          | passes |
| Scopes  | second call `NoSolution`, first result readable, `Commit` end                                                         | `ModuleScopeTest.AFailedCallLeavesTheScopesEarlierCallsAndResults`                                                                                              | passes |
| Scopes  | `end()` with a stream above closes it                                                                                 | `ModuleStreamTest.TwoStreamsInOneContextCannotInterleave`                                                                                                       | passes |
| Scopes  | early return with a stream open; nested scopes destroyed in forward order                                             | `MC.AnEarlyReturnWithAStreamOpenLeavesTheContextUsable`, `ModuleScopeTest.ScopesDestroyedInForwardOrderLeaveTheContextUsable`                                   | passes |
| Scopes  | open, pull to `End`, close, open another in one scope                                                                 | `ModuleStreamTest.AGeneratorYieldsEachItemThenEndAndEndRepeats`                                                                                                 | passes |
| Scopes  | `invoke`, `makeScalar`, `createCallable`, `readExport`, `release` of a stream `NotInnermost`; another `release` works | `ModuleScopeTest.AnEntryAboveTheTargetIsNotInnermost`, `MC.EveryScopedEntryIsNotInnermostUnderAnotherEntry`                                                     | passes |
| Scopes  | `beginScope` above a stream: pull, nested scope, call, read, `Rollback`, pull                                         | `ViconModuleTest.AGeneratorRunsInAScopeAboveAnOpenStream`                                                                                                       | passes |
| Scopes  | `end(Commit)` above a stream refused, scope stays open                                                                | `ModuleStreamTest.AnOpenActivationRefusesTheInstancesOtherImageCalls`                                                                                           | passes |
| Scopes  | `close(Commit)` of a query after one `Item`                                                                           | `MC.CloseCommitOfAQueryAfterOneItemEndsIt`                                                                                                                      | passes |
| Scopes  | `close(Commit)` keeps a generator's first produce write                                                               | `MC.CloseCommitKeepsTheGeneratorsFirstWrite` (a wing generator of the shape Vicon exports, §11.4)                                                               | passes |
| Scopes  | after `End`, `Failed`, `Cancelled` a pull repeats; `close` once                                                       | `ModuleStreamTest.AGeneratorYieldsEachItemThenEndAndEndRepeats`, `MC.APullAfterFailedOrCancelledRepeatsIt`                                                      | passes |
| Ends    | `end()` twice; refused `end(Commit)` changes nothing                                                                  | `ModuleScopeTest.EndTwiceSucceedsAndAnOuterEndUnwindsTheInner`, `ModuleStreamTest.AnOpenActivationRefusesTheInstancesOtherImageCalls`                           | passes |
| Ends    | `ActivationOpen` for `invoke` and `run` of the same instance                                                          | `ModuleStreamTest.AnOpenActivationRefusesTheInstancesOtherImageCalls`, `ModuleCallTest.RunOfAGraphEntryYieldsItsOutputsInOrder`                                 | passes |
| Ends    | `Rollback` scope at first use, then a call                                                                            | `ModuleScopeTest.ARollbackAtFirstUseLeavesThePoolCursorIntact`                                                                                                  | passes |
| Minting | `instantiate`, `publish`, `retire`, `finish`, `makeScalar` are `OpenScope`                                            | `ModuleLifecycleTest.MintingLifecycleCallsAreRefusedUnderAnOpenScope`, `ModuleScopeTest.MintingOutsideAScopeIsRefusedWhileOneIsOpen`                            | passes |
| Minting | `verifyAndLink` is `OpenScope`; `bind`, `adopt`, `release`, `resolve` are not                                         | `MC.VerifyAndLinkIsOpenScopeAndBindIsNot`, `ModuleScopeTest.MintingOutsideAScopeIsRefusedWhileOneIsOpen`                                                        | passes |
| Minting | a scope `makeScalar` handle `Stale` after the scope fails                                                             | `ModuleScopeTest.AScopeHandleIsStaleAfterTheScopeFails`                                                                                                         | passes |
| Cut     | Vicon `until` in a scope above an open stream                                                                         | `MC.AViconUntilAboveAnOpenStreamLeavesItIntact`                                                                                                                 | passes |
| Cut     | literal barrier refused; VQL and Prolog barriers verify                                                               | `VortexLogicTest.CutBarrierMustBeAReadDepthOrAConstantOffsetOfOne`, `EmittedShapeConformanceTest.VqlExecutableAndModule`, `EmittedShapeConformanceTest.Vprolog` | passes |
| Cut     | a pull sets the floor for a barrier-0 `Cut`                                                                           | `VortexLogicTest.CutFloorClampsEveryBarrierAndRestores` (VM level; the context sets the floor at each call and pull)                                            | passes |

#### §16.1: retention, tables, calls, outcomes, budgets, and reentrancy

| Area       | Case                                                                                                                                                | Test                                                                                                                                                                                                                                                   | Status                |
| ---------- | --------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ | --------------------- |
| Retention  | after `createContext`, `pinned` is the cell count; the pool is the cursor rank                                                                      | `ModuleRetentionTest.TheBaseRegionClosesAtCreateContext`                                                                                                                                                                                               | passes                |
| Retention  | 10,000 image `WingRoutine` calls writing a `Reference`                                                                                              | `MC.TenThousandImageCallsWritingAReferenceStayFlat`                                                                                                                                                                                                    | passes                |
| Retention  | 10,000 goal routine calls that leave named cursors                                                                                                  | `ModuleRetentionTest.GoalRoutinesThatLeaveCursorsStayFlat` (`std:goal/if`)                                                                                                                                                                             | passes                |
| Retention  | 10,000 returning frame calls                                                                                                                        | `MC.TenThousandFrameCallsNeverFailOnBackingCells`                                                                                                                                                                                                      | passes                |
| Retention  | 10,000 installer calls with a reference actual                                                                                                      | `ModuleRetentionTest.AWingRoutineWithAReferenceActualStaysFlat`                                                                                                                                                                                        | passes                |
| Retention  | 10,000 cycles of a registered VAgent module, unregistered before `unload`                                                                           | `MC.TenThousandRegisteredVagentCyclesStayFlat` (needed the `unload` fix)                                                                                                                                                                               | passes                |
| Retention  | 10,000 `Rollback` scopes flat in cells and `opcodeMap_`                                                                                             | `ModuleRetentionTest.RollbackScopesLeaveTheArenaAndTablesFlat`                                                                                                                                                                                         | passes                |
| Retention  | image register through a collection; template id recomputes                                                                                         | `MC.AnImageRegisterSurvivesACollection`                                                                                                                                                                                                                | passes                |
| Retention  | held-closure root survives a collection and applies alike                                                                                           | `HeldClosureVqlTest.ABoundClosureSurvivesReclaimRenumberedAndRewritten` (the shared `reclaimRoots`)                                                                                                                                                    | passes                |
| Retention  | adopted op and unpublished `ModuleHandle` keep registrations; module then publishes                                                                 | `MC.AdoptedOpsAndAnUnpublishedModuleSurviveACollection`                                                                                                                                                                                                | passes                |
| Retention  | state updated after a publication and an `Unmovable` decline stays flat; `declines` counts only that one                                            | none: no ABI call holds a closure root that declines; `HeldClosureVqlTest.ReclaimDeclinesByNameWhenAHeldClosureCannotBeRead` shows the decline in VQL                                                                                                  | deferred to OAF-33    |
| Retention  | an Int64 register is stale after a collection, a `CellReference` one is not                                                                         | none                                                                                                                                                                                                                                                   | deferred to OAF-33    |
| Retention  | a held closure whose capture refuses declines `Unmovable`                                                                                           | `HeldClosureVqlTest.ReclaimDeclinesByNameWhenAHeldClosureCannotBeRead`                                                                                                                                                                                 | passes                |
| Retention  | `retire` of the top generation frees it; one below a live one frees nothing                                                                         | `MC.RetiringTheTopGenerationFreesItsCells`                                                                                                                                                                                                             | passes                |
| Retention  | a context-level handle is a root and follows the move                                                                                               | `ModuleRetentionTest.AContextLevelHandleIsARootAndFollowsTheMove`                                                                                                                                                                                      | passes                |
| Tables     | 1,000 `Commit` stream-result invokes leave no trampoline key                                                                                        | `ModuleCallTest.AThousandStreamResultCallsLeaveNoTrampolineKey`                                                                                                                                                                                        | passes                |
| Tables     | persistent and transient keys renamed or gone after a collection; shared payloads renamed once; `chunks` alias; stream cursor and resume pair empty | `VortexCellTablesTest.RekeyRenamesPersistentTablesAndClearsTransient`                                                                                                                                                                                  | passes                |
| Tables     | `forgetCells` and `pruneAssemblyState` erase a key from all eighteen                                                                                | `VortexCellTablesTest.ForgetCellsErasesAKeyFromEveryTable`, `VortexCellTablesTest.PruneDropsEveryKeyATruncationRemoved`                                                                                                                                | passes                |
| Tables     | `weak_ptr` owner never rebuilt                                                                                                                      | `VortexCellTablesTest.RekeyRenamesPersistentTablesAndClearsTransient` (`groupOwners_` is transient and empty after)                                                                                                                                    | passes                |
| Tables     | rekey of a live VM throws and changes nothing; empty `guardScopes_` stack not quiescent                                                             | `VortexCellTablesTest.RekeyRefusesALiveVmAndChangesNothing`, `MC.AnEmptyGuardScopeStackIsNotQuiescent`                                                                                                                                                 | passes                |
| Tables     | a table without a restore flag fails to compile                                                                                                     | the positional macro and the `static_assert` in `V/vortex_vm.hpp`; `VortexCellTablesTest.TheMacroDeclaresEighteenRowsInNineteenMembers`                                                                                                                | passes (compile time) |
| Tables     | `invoke`, `finish`, then `publish` (which collects) leave modules runnable                                                                          | `MC.APublishThatCollectsLeavesEveryModuleRunnable`                                                                                                                                                                                                     | passes                |
| Tables     | a call leaving a stream cursor, group owner, and frame, a collection, then a call                                                                   | `HeldClosureVqlTest.ACollectionLeavesTheEnginesVmKeyedToLiveCells`                                                                                                                                                                                     | passes                |
| Tables     | a truncating end then a call reusing its numbers                                                                                                    | `ModuleScopeTest.AFailedCallReleasesItsCellsAndTheNextReusesThemClean`                                                                                                                                                                                 | passes                |
| Tables     | rekey renames `a` to `b` over a stale `b`                                                                                                           | `VortexCellTablesTest.RekeyKeepsARenamedEntryOverAStaleOneAtItsNumber`                                                                                                                                                                                 | passes                |
| Calls      | arity, presence, and named checks before effects                                                                                                    | `ModuleCallTest.ArityPresenceAndValueClassRefuseBeforeAnyEffect`, `ModuleScopeTest.NamedAndSurplusActualsAreRefusedBeforeAnyEffect`                                                                                                                    | passes                |
| Calls      | defaults in callee scope                                                                                                                            | `VQLModuleTest.ADefaultIsAnOptionalFormalEvaluatedInTheCallee`                                                                                                                                                                                         | passes                |
| Calls      | `ZeroOrOne` returns no value                                                                                                                        | none: no front end stores a `ZeroOrOne` result and the derived descriptors are `ExactlyOne`                                                                                                                                                            | deferred to OAF-33    |
| Calls      | `Groups` port refuses                                                                                                                               | `ModuleCallTest.AGroupsPortRefusesAHostCall`                                                                                                                                                                                                           | passes                |
| Calls      | exported VQL def is a `Generator`; one item then `End`                                                                                              | `VQLModuleTest.ADefExportsAsAGeneratorThatYieldsItsResult`                                                                                                                                                                                             | passes                |
| Calls      | presence flag is no formal; `Absent` to `Optional` and to `Required`                                                                                | `ModuleCallTest.APresenceFlagIsNoFormalAndIsSetExactlyWhenSupplied`, `ModuleCallTest.ArityPresenceAndValueClassRefuseBeforeAnyEffect`                                                                                                                  | passes                |
| Calls      | `StreamHandle` actual refuses                                                                                                                       | `ModuleCallTest.AStreamResultFrameIsAGeneratorThatYieldsItsResult`                                                                                                                                                                                     | passes                |
| Calls      | a lambda call returns `Yielded`                                                                                                                     | `ModuleCallTest.CreateCallableCapturesAndTheCallYields`                                                                                                                                                                                                | passes                |
| Calls      | a `WingRoutine` generator yields at its yield point                                                                                                 | `ModuleStreamTest.AGeneratorYieldsEachItemThenEndAndEndRepeats`                                                                                                                                                                                        | passes                |
| Calls      | `run` of a `GraphEntry`, flattened, empty is `End`                                                                                                  | `ModuleCallTest.RunOfAGraphEntryYieldsItsOutputsInOrder`                                                                                                                                                                                               | passes                |
| Calls      | `query` items, wrong argument count, rendered list answers, compound, unbound and `''` reads, cyclic answer                                         | `ModuleCallTest.AQueryYieldsOneItemPerSolutionAndRendersListAnswers`, `ModuleValueTest.ReadAnswersLeavesAndRenderTermRendersTerms`, `ModuleValueTest.ACyclicTermIsRefusedByRenderTerm` (list answers from `list/1` facts; a user `append/3` is OAF-32) | passes                |
| Calls      | generator `invoke` and `query` run nothing until the first pull                                                                                     | `ModuleStreamTest.AGeneratorYieldsEachItemThenEndAndEndRepeats`, `ModuleCallTest.AQueryYieldsOneItemPerSolutionAndRendersListAnswers`                                                                                                                  | passes                |
| Outcomes   | empty logic stream `End`; failing routine `NoSolution`                                                                                              | `ModuleCallTest.AQueryYieldsOneItemPerSolutionAndRendersListAnswers`, `ModuleFaultBudgetTest.AFailingRoutineIsNoSolutionNotAnEmptySuccess`                                                                                                             | passes                |
| Outcomes   | budget fault in a resumed generator is `Failed`                                                                                                     | `MC.APullAfterFailedOrCancelledRepeatsIt`                                                                                                                                                                                                              | passes                |
| Outcomes   | cancellation `Cancelled` and rolls back                                                                                                             | `ModuleFaultBudgetTest.CancellationIsCancelledAndRollsBack`, `ModuleCallTest.AFrameThatFailsIsNoSolutionAndAStopIsCancelled`                                                                                                                           | passes                |
| Outcomes   | `BudgetDetail` names the dimension                                                                                                                  | `ModuleFaultBudgetTest.CellsExhaustWithTheirDimensionAndTheCeilingText` and its fuel, cycles, scratch rows                                                                                                                                             | passes                |
| Outcomes   | generator and query `Yielded`, never `Returned`; a body with no produce is `End`                                                                    | `ModuleStreamTest.AGeneratorYieldsEachItemThenEndAndEndRepeats`, `ModuleCallTest.APresenceFlagIsNoFormalAndIsSetExactlyWhenSupplied`                                                                                                                   | passes                |
| Outcomes   | a query that stops on an unexpected `Halt` is `Failed{Internal}`                                                                                    | none: no lowered goal reaches a stray `Halt`                                                                                                                                                                                                           | deferred to OAF-33    |
| Budgets    | fuel, cycles, cells, scratch, depth each exhaust                                                                                                    | `ModuleFaultBudgetTest.FuelExhaustsAndSpentFuelIsNotRefunded`, `.CyclesExhaustWithTheirDimension`, `.CellsExhaustWithTheirDimensionAndTheCeilingText`, `.ScratchExhaustsWithItsDimension`, `MC.TheActivationDepthExhaustsWithItsDimension`             | passes                |
| Budgets    | a default limit exhausts at the root settings                                                                                                       | `ModuleFaultBudgetTest.ADefaultBudgetExhaustsAtTheRootSettings`                                                                                                                                                                                        | passes                |
| Budgets    | an initializer that loops forever                                                                                                                   | `MC.AnInitializerThatLoopsForeverLeavesNoInstance`                                                                                                                                                                                                     | passes                |
| Budgets    | a child cannot exceed its parent; spent fuel not refunded; usage on failure; ceiling is count plus request                                          | `ModuleFaultBudgetTest.AChildCannotExceedItsParent`, `.FuelExhaustsAndSpentFuelIsNotRefunded`, `.CellsExhaustWithTheirDimensionAndTheCeilingText`, `ModuleCallTest.AFrameCallOverItsCellBudgetIsABudgetFault`                                          | passes                |
| Budgets    | 10,000 default calls; one over the root fuel fails                                                                                                  | `ModuleFaultBudgetTest.TenThousandDefaultCallsEachSucceed`                                                                                                                                                                                             | passes                |
| Budgets    | 10,000 frame calls never fail on backing cells                                                                                                      | `MC.TenThousandFrameCallsNeverFailOnBackingCells`                                                                                                                                                                                                      | passes                |
| Budgets    | 70,000 `createCallable`                                                                                                                             | `ModuleCallTest.SeventyThousandCreateCallablesEachInItsOwnScopeSucceed`                                                                                                                                                                                | passes                |
| Budgets    | closure creation stops on `maxValuesCreated` and on fuel                                                                                            | `MC.ClosureCreationStopsOnItsCapAndOnFuelAsBudget`                                                                                                                                                                                                     | passes                |
| Budgets    | an image import over its cell allowance; the owner's ceiling restored                                                                               | `MC.AnImageImportOverItsCellAllowanceIsBudget`, `MC.AFailedMintRestoresTheOwnersCeiling` (needed the `Unwind` fix)                                                                                                                                     | passes                |
| Budgets    | a list recursion 10,000 deep through `query`                                                                                                        | `VprologModuleTest.AListRecursionTwoThousandDeepReturnsItsSolution` (2,000 deep)                                                                                                                                                                       | deferred to OAF-31    |
| Budgets    | each pull arms its own cycle allowance                                                                                                              | `MC.EachPullOfALogicStreamArmsItsOwnAllowance`                                                                                                                                                                                                         | passes                |
| Budgets    | an untyped site names no dimension; the ceiling text                                                                                                | `ArenaCallLimitsTest.AnUntypedBudgetStopSaysNothingOfItsDimension`, `ModuleFaultBudgetTest.CellsExhaustWithTheirDimensionAndTheCeilingText`                                                                                                            | passes                |
| Reentrancy | an ABI entry during a step is `Reentrancy`; the VM's own run works                                                                                  | `ModuleScopeTest.AnAbiEntryFromInsideAStepIsAReentrancyFault` (from a relation provider, the same step path as a contract executor)                                                                                                                    | passes                |

#### §16.1: serialization, packages, images, the write scan, lifecycle, topology, and mesh

| Area                 | Case                                                                                                                           | Test                                                                                                                                                                                         | Status             |
| -------------------- | ------------------------------------------------------------------------------------------------------------------------------ | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------ |
| Serialization        | equal bytes one id; code or dependency change changes it; ordinals excluded                                                    | `ModuleIdentityTest.EqualCodeHasOneIdWhateverTheCellNumbers`, `.ADifferentConstantOrNameIsADifferentId`                                                                                      | passes             |
| Serialization        | built after one sibling and after three; dimensions minted in another order                                                    | `MC.SiblingsAndDimensionOrderLeaveTheIdAlone`                                                                                                                                                | passes             |
| Serialization        | an edge to `home` and to another module's cell                                                                                 | `ModuleIdentityTest.AReferenceToHomeIsNotVouchedAndALinkToHomeRefuses`, `.ReachingAnotherModulesCellIsUnresolved`                                                                            | passes             |
| Serialization        | equal bytes under another path, version, origin                                                                                | `ModuleCrossStoreTest.EqualBytesWithAnotherPathOrOriginAreOneModule`, `ModuleIdentityTest.ThePathAndVersionAreOutsideTheDigest`                                                              | passes             |
| Serialization        | unknown required extension                                                                                                     | `ModuleLifecycleTest.MissingServiceAndUnknownExtensionsRefuseAtFinish`                                                                                                                       | passes             |
| Serialization        | an image-class module re-exports to its id after three calls                                                                   | `MC.ThreeImageCallsLeaveTheTemplatesIdForExport` (a `WingRoutine`; VAgent: `MC.TenThousandRegisteredVagentCyclesStayFlat` recomputes nothing it wrote)                                       | passes             |
| Serialization        | `verify` refuses a non-local write, a `Link` target, `Linked`, a pipeline, a writing condition clause, a writing `Call` callee | `ModuleCallTest.VerifyRefusesAFrameThatWritesOutsideItsLocals`, `.VerifyRefusesALinkedInAFrame`, `MC.VerifyRefusesEachStaticWriteOutsideTheLocals`                                           | passes             |
| Serialization        | a `readExport` copy passed to a writing frame leaves the module alone                                                          | `ModuleLifecycleTest.ReadExportCopiesATreeAndReadsALeafByValue` (the copy is the scope's cells)                                                                                              | passes             |
| Serialization        | cells written outside a call fail export and `instantiate`                                                                     | `ModulePromotionTest.CellsWrittenAfterTheIdAreIdentityMismatch`, `MC.AHostWriteToATemplateIsIdentityMismatchAtInstantiate`                                                                   | passes             |
| Packages             | every case of the row                                                                                                          | `ModulePackageTest` (16 tests), `StoreLoaderTest.ASessionImportRefusesAModulePackage`                                                                                                        | passes             |
| Finish               | arena-built and base-resident instances run alike; the image is `S_img`                                                        | `ModuleCrossStoreTest.AReadOnlyMountedModuleRunsFromItsVerifiedStore`, `ModuleImageBenchmarkTest.*` (check 1)                                                                                | passes             |
| Finish               | `dimensions()` and `dimensionNamed` unchanged by `finish` and an image import                                                  | `MC.FinishAndAnImageImportLeaveTheDimensionsAlone`                                                                                                                                           | passes             |
| Finish               | stdlib export and import round trip                                                                                            | `ModulePromotionTest.AStdlibExportSeedsItsStoreAndRoundTrips`                                                                                                                                | passes             |
| Finish               | a one-agent VAgent module has an id                                                                                            | `VagentModuleTest.TheModuleExportsDeclarationsFragmentsAndAnInitializer`                                                                                                                     | passes             |
| Finish               | `finish` then `publish` resolve by path; the first publish does not decline                                                    | `ModuleLifecycleTest.FinishPublishInstantiateAndCallAnImageRoutine`                                                                                                                          | passes             |
| Finish               | unreadable text is `Malformed{MalformedPackage}` at `finish`                                                                   | `MC.AnUnreadableTextIsMalformedPackageAtFinish`                                                                                                                                              | passes             |
| Finish               | a compiler core over base dimensions (the runner's shape)                                                                      | `VagentModuleTest.TheRunnerRegistersTheInstanceImage`, `ModuleLifecycleTest.AModuleBuiltInAnotherCoreFinishesAndRunsHere`                                                                    | passes             |
| Finish               | `home` edge `Unresolved`; reference to `home` hashes as `(role, home)`; op outside the enumeration                             | `ModuleIdentityTest.AReferenceToHomeIsNotVouchedAndALinkToHomeRefuses`, `.AnInstructionOutsideTheOpEnumerationIsUnresolved`                                                                  | passes             |
| Write scan           | a write through a `Reference` a call returned, built here                                                                      | `ModuleLifecycleTest.ACallThatWritesPublishedCodeFailsAndRollsBack`                                                                                                                          | passes             |
| Write scan           | base-resident, instantiated or not, a dependency record, `blame`, `WriteDetail`, rollback                                      | `MC.AWriteToAnUninstantiatedBaseModuleIsPublishedWrite`, `MC.AWriteToAnInstantiatedBaseModuleOrItsRecordsFails`                                                                              | passes             |
| Write scan           | the shadowed tail module cell; a call of A writing base module B                                                               | `MC.AWriteToTheShadowedTailModuleCellFails` (the writer is `std:zigzag`)                                                                                                                     | passes             |
| Write scan           | two contexts over one base                                                                                                     | `MC.TwoContextsOverOneBaseEachRefuseTheWrite` (one `std::call_once` entry per base)                                                                                                          | passes             |
| Write scan           | a frame local that reads its module's constant through `Link` and writes it                                                    | none: needs a frame that writes through a reference register                                                                                                                                 | deferred to OAF-33 |
| Write scan (streams) | a generator that writes published code on its second pull; `close` after it                                                    | none: no wing code in the tree writes through a reference actual                                                                                                                             | deferred to OAF-33 |
| Write scan (streams) | the same program abandoned after one `Item`; a clean generator closed either way                                               | `MC.CloseCommitKeepsTheGeneratorsFirstWrite` (clean case only)                                                                                                                               | deferred to OAF-33 |
| Write scan (streams) | a callable over a retired generation writes its template                                                                       | none                                                                                                                                                                                         | deferred to OAF-33 |
| Write scan (streams) | an initializer that writes published code                                                                                      | none                                                                                                                                                                                         | deferred to OAF-33 |
| Write scan (streams) | a trail entry on a shadow is named by its base ref                                                                             | `MC.AWriteToTheShadowedTailModuleCellFails`                                                                                                                                                  | passes             |
| Images               | arena-built generations compare their id on every instance; base-resident only after a shadow; installer modules never         | `MC.AHostWriteToATemplateIsIdentityMismatchAtInstantiate`, `ModuleImageBenchmarkTest.BaseResident*` (check 2), the fixture's installer instances                                             | passes             |
| Images               | `readExport` of `Data` mints exactly the tree                                                                                  | `ModuleLifecycleTest.ReadExportCopiesATreeAndReadsALeafByValue`                                                                                                                              | passes             |
| Images               | an image-class export sharing a definition holds no signature cell of the shared-code one                                      | none                                                                                                                                                                                         | deferred to OAF-33 |
| Images               | stdlib export seeded; no `d.dims` rank; unlisted dimension                                                                     | `ModulePromotionTest.AStdlibExportSeedsItsStoreAndRoundTrips`, `.AStoreWithNoDimensionRankIsMalformed`, `ModuleLoaderTest.ALinkAlongAnUnlistedDimensionRefusesBeforeAnyMint`                 | passes             |
| Images               | `importCells` over an arena, a base, and a store map dimensions alike                                                          | `ModuleLoaderTest.ImportCellsCarriesAModuleBetweenArenas` (arena only)                                                                                                                       | deferred to OAF-33 |
| Lifecycle            | init order, once per root, failure atomicity, duplicate export                                                                 | `ModuleLifecycleTest.ADependencyIsInstantiatedFirstAndOncePerRoot`, `.AFailingInitializerLeavesNoInstance`, `ModuleDescriptorTest.TheBuilderRefusesASecondExportWithTheSameKey`              | passes             |
| Lifecycle            | publish while a callable bound to the old generation is held                                                                   | `MC.ACallableBoundToTheOldGenerationKeepsRunningIt`                                                                                                                                          | passes             |
| Lifecycle            | `dependencyInstance`; `unload` and `drain` of one are `InvalidState`; drain                                                    | `ModuleLifecycleTest.ADependencyIsInstantiatedFirstAndOncePerRoot`, `MC.ADrainedInstanceTakesNoNewCallAndUnloads`                                                                            | passes             |
| Lifecycle            | `unload` is `OpenScope` under a scope                                                                                          | `MC.UnloadIsOpenScopeUnderAnOpenScope`                                                                                                                                                       | passes             |
| Lifecycle            | one export per `(module, symbol)` after a host and a worker                                                                    | `ModuleInstallerTest.OneExportPerSymbolAfterAHostAndAWorker`                                                                                                                                 | passes             |
| Lifecycle            | `retire` under a live dependent, then in order                                                                                 | `ModuleLifecycleTest.RetireUnderALiveDependentWritesNothing`                                                                                                                                 | passes             |
| Lifecycle            | 1,000 replace cycles flat; a held snapshot or instance keeps the old one                                                       | `ModuleLifecycleTest.AReplaceCycleCollectsTheOldGenerationAndStaysFlat`, `.AHeldSnapshotKeepsTheOldGenerationLive`                                                                           | passes             |
| Lifecycle            | a module published after the old one; a held dependent                                                                         | `MC.AGenerationBelowALiveOneOrWithADependentStays`                                                                                                                                           | passes             |
| Lifecycle            | equal-id publish no-op; `MissingService`; one id one cell                                                                      | `ModuleLifecycleTest.OneIdHasOneGenerationAndAnEqualPublishIsANoOp`, `.MissingServiceAndUnknownExtensionsRefuseAtFinish`                                                                     | passes             |
| Topology             | two exports of one kind; six over one template; three services                                                                 | `ModuleDescriptorTest.AModuleOfSixSymbolsOverOneTemplateRoundTrips`                                                                                                                          | passes             |
| Topology             | a dependent and `std:*` share one leaf                                                                                         | `MC.ADependentAndTheStdlibShareOneLeaf`                                                                                                                                                      | passes             |
| Topology             | a failed build leaves no cell on a shared rank                                                                                 | `VQLModuleTest.ARefusedExportLeavesNoCell`, `ModuleLoaderTest.PublicationIsOneLinkAndOneGenerationPerId`                                                                                     | passes             |
| Mesh                 | closure by `programRef`; the job path decodes; resume after publish                                                            | `ModuleMeshAdmissionTest` (3 tests)                                                                                                                                                          | passes             |
| Mesh                 | raw references, live frame, closure, resume refused                                                                            | `MeshVortexArtifactTest.InvalidReferencesOpcodesAndNativeCallbacksRefuse`, `HeldClosureTest.EveryClosureFamilyRowIsRefusedByTheMesh`, `ViconModuleTest.ASuspendedProgramCannotBeExported`    | passes             |
| Mesh                 | a source route installs the contract executor                                                                                  | `ContractExecutorTest.VqlFrontendConstructorsInstallTheExecutor`, `VQLCaptureFrameTest.HostAndMeshRoutesUseCallerFreeCapturePorts`                                                           | passes             |
| Mesh                 | home mapping; unmapped reference; one module copies no sibling; a scrub never shows a partial module                           | `ModulePromotionTest.HomeMapsOverABaseAndIsRefusedWithoutOne`, `.AnEdgeIntoAnotherModuleIsUnresolvedBeforeAnyWrite`, `.PromotingOneModuleCopiesNoSibling`, `.AScrubNeverShowsAPartialModule` | passes             |
| Mesh                 | origin kept; equal bytes one module; two contexts over different bases; `MissingModule`                                        | `ModuleCrossStoreTest` (6 tests)                                                                                                                                                             | passes             |
| Mesh                 | a base module's variables never end the store's `d.vars` rank                                                                  | `MC.ABaseModulesVariablesAreOnTheRankAndNotItsTail` (needed the `exportModule` fix)                                                                                                          | passes             |

#### §16.2: front ends

| Front end | Case                                                                                                 | Test                                                                                                                                                                                                                                                                | Status             |
| --------- | ---------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------ |
| VQL       | per-def signature; a def called with `Stream` actuals                                                | `VQLModuleTest.ADefExportsAsAGeneratorThatYieldsItsResult`, `.SeveralDefsExportTogetherAndCallEachOtherInside`                                                                                                                                                      | passes             |
| VQL       | a non-eligible def refuses by name                                                                   | `VQLModuleRefusalTest` (19 rows), `VQLModuleTest.AnOpenDefRefusesWithTheAliasesItCaptures`                                                                                                                                                                          | passes             |
| VQL       | named calls cause no effect; positional named defs; closure named actuals                            | `VQLModuleTest.ANamedDefRefusesNamedAndMissingActuals`, `VQLTypeParityTest.UserDefinedCallsRejectNamedArgumentsInBothBackends`, `VQLRuntimeClosureSignaturesTest.NamedActualsMapToTheirFormals`                                                                     | passes             |
| VQL       | explicit actuals in caller scope; defaults in callee scope                                           | `VQLCaptureFrameTest.FreeReferenceBeforeLocalShadowKeepsCallerValue`, `VQLModuleTest.ADefaultIsAnOptionalFormalEvaluatedInTheCallee`                                                                                                                                | passes             |
| VQL       | escaping closures; recursive depth                                                                   | `HeldClosureVqlTest.AVqlLambdaIsHeldAndCalledAfterItsProgramIsGone`, `VQLRecursiveFrameTest.RecursiveCallSitesAreFiniteAndDepthIsBudgeted`                                                                                                                          | passes             |
| VQL       | `pure` without authority                                                                             | `VQLComputedTargetsClockTest.ImpureAndIndirectHelpersRefuseBeforeEffects`; a module names no authority, only services (`VQLModuleTest.AContractListsTheContractExecutorService`)                                                                                    | passes             |
| VQL       | session export independent of earlier exports                                                        | `VQLModuleTest.ASessionExportPublishesTheCurrentDefinitionSet`, `.ReexportingAnUnchangedSetPublishesItAgain`                                                                                                                                                        | passes             |
| VQL       | a missing contract executor refuses                                                                  | `ModuleLifecycleTest.MissingServiceAndUnknownExtensionsRefuseAtFinish`, `ContractExecutorTest.AnInstalledExecutorRunsTheOpcode`                                                                                                                                     | passes             |
| VPL       | transposed, reversed, bounded, enclosed views; a view record                                         | `VPLModuleTest` (9 tests), `VplReviewOuterTest.TransposeReadsEveryColumn`, `VplReviewEncloseTest.EncloseKeepsAReversedOperandReversed`                                                                                                                              | passes             |
| VPL       | ragged views, empty-rank clearing, dependency relocation, no flattening                              | `VplFoldEdgesTest.ScanOfAnEmptyRankIsEmpty`, `VplCatenateRavelTest.AStrandOfRanksIsRefusedByNameNotFlattened`, `VPLModuleTest.TheViewReadsThroughTheAbiAsACopyOfItsRecord`                                                                                          | passes             |
| VAgent    | direct-head calls; `$owner` in the prologue                                                          | `VagentExecutorTest.MemberHeadsKeepOwnerOffTheCallerBindableChain`, `VagentLineageTest.MemberDefCallBindsTheCalleeHeadItself`                                                                                                                                       | passes             |
| VAgent    | lineage 4 refused                                                                                    | `VagentGenesisTest.AStoreOfLineageShapeFourIsRefused`                                                                                                                                                                                                               | passes             |
| VAgent    | static capture closure                                                                               | `MC.NoStaticCaptureNamesACompileArenaCell`                                                                                                                                                                                                                          | passes             |
| VAgent    | source-catalog categories; event symbols by the import table                                         | `VagentModuleTest.AnImportedModuleIsAnExactDependency`, `VagentModuleTest.ABareGraftNameBindsTheAgentsOwnTable`                                                                                                                                                     | passes             |
| VAgent    | graft on the image leaves the published id; `bind` of the old key answers the pre-graft head         | none: `graft_*` source calls are not lowered to run (OAF-16)                                                                                                                                                                                                        | deferred to OAF-33 |
| VAgent    | the runner's registration over a held directory; context over the fold; teardown                     | `VagentModuleTest.ARegistrationOverAHeldDirectoryReplacesItsHead`, `.AContextOverTheFoldBindsTheImage`, `.TheRunnerRegistersTheInstanceImage`                                                                                                                       | passes             |
| Vicon     | zero, many, exhausted, failed, cancelled; three values then `End`                                    | `ViconModuleTest.AProcedureOfThreeValuesYieldsThreeItemsThenEnd`, `.MainYieldsTheProgramsResults`, `MC.APullAfterFailedOrCancelledRepeatsIt`                                                                                                                        | passes             |
| Vicon     | `write` in program order; a body named as an entry; bounded state; recursion; resume export; `until` | `ViconModuleTest.AWriteInABodyYieldsInProgramOrder`, `.ABodyNamedAsAnExportEntryIsMalformed`, `.TwoResultsOfAnUnboundedProcedureLeaveBoundedState`, `.RecursionStaysRefused`, `.ASuspendedProgramCannotBeExported`, `MC.AViconUntilAboveAnOpenStreamLeavesItIntact` | passes             |
| Vprolog   | same functor, different arity; clause order; missing predicate vs no solution                        | `VprologModuleTest.JoinOfTwoAndOfThreeCoexist`, `.ClausesAnswerInSourceOrder`, `.AMissingPredicateIsNotAPredicateWithNoSolution`                                                                                                                                    | passes             |
| Vprolog   | an update view other than `Snapshot` refuses                                                         | by construction: `UpdateView` has one enumerator and no record stores it (`ext.logic-update`, §17)                                                                                                                                                                  | passes             |
| VLACE     | qualified, aliased, selective imports; prelude as dependency; escaping captures                      | `VlaceModuleTest.AnAliasedImportBindsQualifiedNames`, `.ASelectiveImportBindsOnlyItsNames`, `.ThePreludeIsADependencyAProgramImports`, `VlaceLowerKernelTest.ClosuresCaptureByValueAndOutliveTheirScope`                                                            | passes             |
| Vlog      | shared predicate keys and unification                                                                | `VlogTest.compoundTermsUnifyArgumentwise`, `VprologCellReferenceTest.UnifyComparesAReferenceByTheCellItNames`, `ModuleLoaderTest.LogicRelationsFollowAnExportsReferenceCell`                                                                                        | passes             |

**Open findings.** Each is a card of §15.

- Nested `Stream`-port callees one LIFO entry deeper failed as `Internal`; OAF-29 landed the fix
  (PR-24), so this finding is closed.
- `promote` was slow on very large closures (OAF-30; landed, so this finding is closed). Measured on
  the OAF-10 tree: the `BaseResidentTenThousandCellsOneExportImage` case took 2.2 s and the
  `BaseResidentTwoHundredThousandCellsOneExport` case 397 s, nearly all of it the one promote of
  199,900 cells; twenty times the cells cost over a thousand times the time. The cause was two
  per-write chain walks in `Store`. After the fix the promote takes 0.41 s, the two large cases take
  7.3 s and 8.0 s and are enabled in the default gate, and their image-gate checks pass (walk 638
  ms, `instantiate` 0.126 ms, ranges 639 ms, check 2 ratio 0.72, check 4 ratio 0.67).
- A 10,000-deep list recursion through `Context::query` takes about 183 s, quadratic in depth
  (OAF-31).
- A user `append/3` answers twice, because `std:logic`'s predicates share its name (OAF-32).
- The VM's `Deref` answers the dereferenced cell's number as an Int64 (`V/vortex_vm.cpp`, the
  `OpcodeKind::Deref` case), which §1 item 6 forbids at a boundary; a wing routine over it returns
  the number of its own input wing (OAF-33).
- Twelve rows above wait for OAF-33 because no landed code produces their shape: a held closure root
  an ABI call can decline on, a register that holds an Int64 cell number, a stored `ZeroOrOne`
  result, a goal that reaches a stray `Halt`, wing or frame code that writes through a reference
  actual (five write-scan rows), a shared-definition signature check, a three-source `importCells`
  comparison, and source-lowered `graft_*` calls.

## 17. Reserved extension tier

The extension tier is what the wildcard scenarios ask for beyond the core. It is named so that the
core does not preclude it, and each extension is refused by name when a module requires one the
runtime lacks (`Unsupported` with an `ExtensionDetail` naming the extension id; since OAF-34 this
holds for a module that uses an extension's enumerators too, which failed first as `Malformed`,
[extensions §2](vortex-module-abi-extensions.md#2-findings)). **None is on the critical path of any
core card.** An extension is funded only when a named in-tree consumer exists, or when the owner
makes it a card of its own. On 2026-12-14 the owner scheduled eight of them after OAF-30
(`ext.capabilities`, `ext.sandbox`, `ext.tail-call`, `ext.logic-update`, `ext.compile-time`,
`ext.targets`, `ext.linked-calls`, and `ext.inline-templates`); their designs, cards (OAF-19,
OAF-23, OAF-25, OAF-34 to OAF-40), and register entries (PR-25 to PR-32; PR-25 to PR-30 approved)
are in [`vortex-module-abi-extensions.md`](vortex-module-abi-extensions.md). The other reserved ids
stay unfunded. A frontend may not use a reserved field, mode, or kind and expect it to work.

| Extension id                | What it would add                                                                                                                                                                                                                                                                                                                                                                                                                        | Core constraint that keeps the door open                                     | Existing files it would touch (future register entry)                                                                               | Card and status                                                           |
| --------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------- |
| `ext.capabilities`          | Capability requests in a module-level payload (inside the `ModuleId`), host-chosen grants, attenuation, expiry and revocation; scopes are structured records (store, publication, span, endpoint, service, target), never prefix strings. Only `Service` and `Target` have an enforcement point today                                                                                                                                    | Manifest requests nothing; admission is `ActorGrant`                         | none beyond new `module_*` files                                                                                                    | OAF-36; landed 12444e82, no register entry                                |
| `ext.effects`               | Effect staging and admission, `effectOutcome` on `Cancelled` and `Fault`                                                                                                                                                                                                                                                                                                                                                                 | Core admits no external effect; `Fault` is a versioned record                | `V/vortex_vm.cpp`, services                                                                                                         | unfunded                                                                  |
| `ext.sandbox`               | `SandboxProfile`: a golden-pinned opcode allowlist (default deny for a new row), a service allowlist, and a per-instance quota, with strict opcode decoding in the VM (a load-time check cannot stop a forged op)                                                                                                                                                                                                                        | Verify precedes visibility; opcode ordinals checked at verify                | `V/vortex_vm.{hpp,cpp}`, `V/vortex_core.hpp`, `V/opcode_table.hpp` (PR-26)                                                          | OAF-35; designed, pending owner approval of PR-25, PR-26                  |
| `ext.trace`                 | `RuntimeFingerprint`, determinism declaration, trace boundary, injected clock and random (opcode 80 reads the system clock at `V/vortex_string.cpp:273`), replay                                                                                                                                                                                                                                                                         | Publication is recoverable from the store at any microversion                | `V/vortex_string.cpp`, `V/vortex_vm.*`                                                                                              | unfunded                                                                  |
| `ext.debug`                 | Stable events, source maps, structural redaction                                                                                                                                                                                                                                                                                                                                                                                         | `Fault` carries `blame` and optional frontend `source`                       | none beyond services                                                                                                                | unfunded                                                                  |
| `ext.native`                | Package `Native` kind, `NativeDescriptor`, leases, thread and reentrancy class; process sandbox                                                                                                                                                                                                                                                                                                                                          | `HostRoutine` is a separate in-tree kind; `Native` in a package is refused   | `V/vortex_stdlib.*`                                                                                                                 | unfunded                                                                  |
| `ext.resources`             | `ResourceHandle` with owner state and idempotent release; the `Move` and `ScopedBorrow` capture modes, with an escape check at every escape point                                                                                                                                                                                                                                                                                        | No native handle in an Int64 or cell payload                                 | `V/vortex_core.hpp`                                                                                                                 | unfunded                                                                  |
| `ext.host-services`         | `HostService` table, `invokeIndependent`, posted turns                                                                                                                                                                                                                                                                                                                                                                                   | Core has one executor seam; ABI entries refuse reentry                       | `V/vortex_vm.hpp`                                                                                                                   | unfunded                                                                  |
| `ext.budget-extra`          | Live and peak bytes, allocation count, host calls, effects, wall time; allocator (`std::pmr`)                                                                                                                                                                                                                                                                                                                                            | Budgets are the existing counters, extensible by field                       | `Z/arena_manifold.hpp`                                                                                                              | unfunded                                                                  |
| `ext.tail-call`             | Two opcode rows, `TailInvokeFrame` and `TailApplyClosure`, and the extension id. No `CallMode`: a host call is never a tail call, so `CallRequest` gains no field. Constant stack depth, not constant cells                                                                                                                                                                                                                              | `CallRequest` has no mode field                                              | `V/vortex_frames.cpp`, `V/vortex_closures.cpp`, `V/opcode_*`, `V/vortex_vm.*` (PR-27)                                               | OAF-25; step 1 landed c8fab85e                                            |
| `ext.tail-call.cell-result` | No row. A Cell-result callee may replace a Stream-result frame (`ActivationFrame::expectedKinds`); a module relying on it requires the id, which a runtime without it refuses by name at link. No `kAbiVersion` bump                                                                                                                                                                                                                     | none                                                                         | `V/vortex_vm.hpp`, `V/vortex_frames.cpp`, `V/vortex_tail_call.cpp`, `V/opcode_table.hpp` (id constant)                              | TAILGEN-b ([extensions §8.9](vortex-module-abi-extensions.md))            |
| `ext.migration`             | A frontend state-migration entry, validators, generation-aware caches, subscriptions; the `DeepSnapshot` capture mode                                                                                                                                                                                                                                                                                                                    | Immutable generations; old activations keep their generation                 | none beyond frontends                                                                                                               | unfunded                                                                  |
| `ext.validators`            | Type and contract payloads with validator services (`ContractRef`), value-class masks                                                                                                                                                                                                                                                                                                                                                    | Payloads are namespaced cell graphs; required validator absent refuses       | none                                                                                                                                | unfunded                                                                  |
| `ext.logic-update`          | `LogicalUpdate`: a Vprolog dynamic predicate whose clauses live in a C++ database owned by the root instance, read at run time with the logical update view (OAF-40, designed in `vprolog-dynamic-predicates.md`). Then two opcode rows, `StageClause` and `StageRetract`, and an update sink (OAF-39), applied at once and service-gated. `Transactional` stays reserved and unfunded                                                   | `UpdateView` is `Snapshot` only until OAF-40; the arena undoes clause writes | OAF-40: none beyond `X/system_docs.*` (PR-31). OAF-39: `V/vortex_vm.{hpp,cpp}`, `V/opcode_*` (PR-29, PR-32)                         | OAF-40, then OAF-39; designed, pending owner approval of PR-31 and PR-32  |
| `ext.compile-time`          | A `CompileTimeEntry` symbol kind and a closed compiler environment (a base-less context under the `Isolated` profile; scalar arguments and results only)                                                                                                                                                                                                                                                                                 | Generated artifacts obey the same rules; no compile-arena cell leaks         | none beyond new `module_*` files                                                                                                    | OAF-38; designed, no register entry                                       |
| `ext.targets`               | A module-level declaration of execution targets, verified with the sandbox profiles; `vortex.vm` and `vortex.mesh-sealed` built in                                                                                                                                                                                                                                                                                                       | Opcode ordinals checked at verify                                            | none beyond new `module_*` files                                                                                                    | OAF-37; landed e3cb6f06, no register entry                                |
| `ext.linked-calls`          | A `LinkedCall` row whose operand is a reference cell to a dependency binding record (a portable form: the binding is resolved at link time). A link may name only the generation current at its path, never its history, and a host-held, grow-only revoked-id list refuses revoked and superseded ids by name at link time and at each call (`vortex-module-abi-extensions.md` §9). Its first compiler consumer is OAF-23 step 2 (U-Q4) | A module's code holds no cell of another module (§6.4)                       | `V/vortex_vm.{hpp,cpp}`, `V/vortex_frames.cpp`, `V/vortex_closures.cpp`, `V/opcode_*`, `X/system_docs.*`, `U/vortex_host.*` (PR-28) | OAF-23; designed, pending owner approval of PR-25, PR-28 (PR-30 optional) |
| `ext.lazy`                  | Four rows, `Delay`, `Force`, `ForceDeep` and `UnifyLazy`, over one shape for a value that is not evaluated yet, which every front end can hold (`vortex-module-abi-extensions.md` §18)                                                                                                                                                                                                                                                   | A lazy value never leaves the arena                                          | `V/opcode_table.hpp`, `V/vortex_vm.{hpp,cpp}`, `V/vortex_frames.cpp`                                                                |                                                                           |
| `ext.inline-templates`      | Compiler-instantiated templates: `CallConvention::InlineTemplate`, `ParamClass::Slot`, `expandTemplate`, and the legality predicate (`vortex-vql-scalar-extraction.md`). Its own card, OAF-19, for niche cases; landed                                                                                                                                                                                                                   | Ordinals are append-only: the enumerators sit at 4 and 3, behind the id      | `V/opcode_table.hpp` (PR-16)                                                                                                        | OAF-19; landed 430920bb                                                   |

**The design round of 2026-12-14.** It covers the seven extensions the owner named,
`ext.capabilities`, `ext.sandbox`, `ext.tail-call`, `ext.logic-update`, `ext.compile-time`,
`ext.targets`, and `ext.linked-calls`, and restates `ext.inline-templates`. The result is
[`vortex-module-abi-extensions.md`](vortex-module-abi-extensions.md): for each, the surface, the
interaction with landed code, a threat model where security applies, the tests, a card, and a new
register entry for each core change, all pending owner approval. No core card waits for it. The two
right-hand columns of the table above are updated to the designs. Several earlier entries were
wrong: `ext.capabilities`, `ext.logic-update`, and `ext.linked-calls` named files that the designs
do not touch, and `ext.tail-call` has no host-side `CallMode`.

**`ext.linked-calls`: which versions a link may name.** A compiled call into a dependency that could
name any `ModuleId` in the dependency's history would let an attacker aim a call at a bug that a
later generation patched. The design
([extensions §9](vortex-module-abi-extensions.md#9-extlinked-calls-oaf-23)) answers the owner's two
questions. A link may name only the generation that is live on the context's rank, is the last live
cell at its path (§6.7), and is not in the host's revocation list; never an older one, even one that
a published dependent keeps on the `d.stdlib` rank. A link that names anything else is `Unresolved`
with a `LinkDetail` naming the id and why (revoked, or superseded by which id), and is checked at
`finish`, `verifyAndLink`, `publish`, `instantiate`, each linked call, and mesh admission. The
revocation list is held by the host and is grow-only, so a module cannot carry its own
un-revocation. It is recorded in an append-only store, distributed by a signed feed that a peer
polls (a push message is an optional wire change, PR-30), and accepted only from keys the host
trusts. A dependent that is already linked fails closed at its next linked call. The core's own rule
does not change: a manifest pins exact ids and a call across modules goes through `resolve` and
`invoke` (§6.5). The nearest consumers are VQL imports (U-Q4, OAF-23 step 2); VLACE's exports are
`Data` thunks and do not fit the call form.

## 18. Rejected alternatives

1. **A bigger name-plus-entry table.** It cannot express VQL presence and captures, VAgent
   fragments, VPL views, Vicon generators, or Prolog arity. Every frontend would keep a private side
   channel.
1. **A universal module language or type system.** VQL contracts, VAgent nominal types, VLACE HM
   schemes, and VPL arrays differ. Core owns validation hooks, not a union type theory.
1. **A stable in-process C plugin ABI first.** It would make native crashes, unload races, and
   untrusted code an ABI promise. The source ABI serves the in-tree frontends.
1. **A global current-VM pointer and reentrant `VortexStdLib::call`.** Host callbacks would mutate
   an active cursor, choice stack, and guard state. ABI entries refuse reentry instead (§7.9).
1. **Export everything reachable in the arena.** It leaks store metadata, scratch cells, and
   accidental dependencies. Declared roots and a typed closure are the boundary.
1. **Serialize raw `CellRef`s, frames, or live streams.** They are context- and epoch-local; a
   version field does not make them portable.
1. **A new budget ledger, grant record, and fault enum beside the existing ones.** The arena fuel,
   VM cycles, `ActorGrant`, `EvaluationBudget`, and `FaultKind` already exist. A second set would
   leave two of each, joined by a mapping nobody would keep consistent (§7.7, §7.8, §10).
1. **A scope savepoint that restores only the arena.** `ArenaSavepoint` undoes cells and trailed
   writes, not `cellReferences_` and the other VM tables, so a failed call would leave entries that
   alias later cells (§7.5). The choice point already restores both.
1. **Independently closable streams in one context.** The mark stack and the single choice stack
   forbid it, and a false `End` results from pulling out of order. Per-cursor stacks are a core
   rewrite not proposed here (U-Q2).
1. **Frontend payloads as byte vectors.** A reference inside bytes cannot be relocated or hashed
   structurally, and a structure stuffed into a cell's text breaks the cells-over-blobs rule.
1. **A `module.bencode` rendering of the cells, in the package or as a source of truth.** Two copies
   of one manifest need a consistency check and have no stated authority; the cells are the
   document. A `.xuzzpkg` already carries them in `ops.nodes` and `store.tables`, so a bencode
   member would be a second copy. The container cannot carry one unchanged: `importPackage` copies
   only the members it names and `packInnerPayload` packs only those
   (`X/session_container.cpp:674-694,1565-1733`), so a new member means a field and three pack and
   unpack sites (about 30 lines), and under the rule that on-disk versions are bumped it also means
   a `manifest_version` bump and four regenerated seeds in `tests/fuzz/corpus/session_package/`.
   What it would give, a form that survives an ops-format change, is covered by `module_ops_format`,
   which refuses a package from another ops format by name (§6.8).
1. **`ModuleId` that includes the path or the version.** The same bytes under two labels would be
   two identities, and a rename would break every dependent.
1. **A session generation per VQL query chained by dependency.** It grows the closure and the
   retained code linearly in the number of queries and collides on redefinition. Overwrite is the
   current behavior and is kept (§11.1).
1. **Implement every wildcard language feature now.** Each has different cost and semantics. The
   core tier keeps constraints; the extension tier keeps refusals (§17).
1. **Runtime "latest version" resolution or dependency cycles.** They make initialization and replay
   non-reproducible. A compiler or lock step pins exact ids.
1. **Flatten VPL views, logic predicates, or streams into generic vectors or functions.** That loses
   axes, dependencies, arity, clause order, suspension, and cut.
1. **A `d.module.retired` rank, or two meanings of "retire".** A rank off `home` kept every retired
   generation reachable and so never collectable, and the set at a time is already recoverable from
   the `d.stdlib` rank history. Retirement is one plain unlink (§6.7).
1. **`Runtime::publish`, `retire`, and `verifyAndLink` with no context.** A module is cells of one
   arena over one base, and publication is a link on that arena's rank, so the operations that touch
   cells live on `Context` (§7.2).
1. **A scope owned by the stream it yields.** It left two owners of one stack entry and a scope
   object that dangled when the stream closed. The call's entry transfers to the stream and the
   scope keeps its own (§7.5).
1. **Ending a scope with `Rollback` automatically when a descriptor declares no writes.** The core
   tier has no write declaration, so the runtime cannot know (§7.5).
1. **Four capture modes in the core tier.** Three had no frontend and no VM path (§9.3, §17).
1. **Arming the root budget once at `createContext` (revision 3).** The allowance became a lifetime
   cap. Each call arms its own, and the frame backing-cell cap is lifted per call (§7.8).
1. **Inline-template machinery in the core tier (revision 3).** Its one consumer fails its gate, so
   the machinery, its enumerators, and its rejected alternatives are in
   `vortex-vql-scalar-extraction.md`, and the core enums carry no `InlineTemplate` or `Slot` (§12);
   OAF-19 has since appended both, as the extension's enumerators behind its id.
1. **Raise `pinned` to the cell a refusal names, and retry once (revision 4).** A named cursor links
   to its name cell, a pool links cursor to cursor, and the goal drivers leave named cursors on the
   rank, so each retry names the next link. VQL does not retry (`X/vql/reclaim.cpp:249-256`): it
   pins everything, and the call ends remove the ABI's own causes first (§7.14).
1. **Erase the VM's table entries above the floor before every collection (revision 4).** An entry
   there can belong to a live root, such as a built module's op registrations, and a collection that
   then declines leaves it erased. The rekey runs after a successful one (§7.14, PR-20).
1. **Reorder `WorkerContext` so the pool sits below the installers.** It needs a hook in every
   `WorkerContext` and a sentinel pair the context mints itself; the base region covers the same
   cells with one integer (§7.14).
1. **A nested scope's `Commit` above an open stream that stands until the stream's next backtrack.**
   Its writes vanish at the next `pull` or `close(Abandon)` with no fault. It is refused by name and
   the scope rolls back (§7.5).
1. **A cut-capability field on `LogicDescriptor`.** `Commit` cuts to the call's base for any stream,
   as `goalBoundedFirst` does, so no descriptor property decides it (§7.7).
1. **Empty the written cells after each call, with a journal of table writes (revision 5).** It had
   to see every write: scalar writes, the `MapUndo` and copy-and-swap sites, the links that `New`,
   `Clone`, and `Linked` make, and VAgent's rewrites outside any call, and each round found another.
   A module never executed in place needs none of it (§6.4).
1. **Run image code in a frame, so the backing cells are its registers.** A `Halt` under an active
   frame is refused (`V/vortex_vm.cpp:5618`) and a generator parks on one (§6.4).
1. **A write guard at the arena's mutators (revisions 5 and 8).** A range test inside `trail()` and
   `shadow()`, which sit on every write, would stop at the writing op and name it. It needs a range
   registry in the arena and a test on every write of every context, for a fault that the scan names
   after the fact at one visit per entry (§6.4, PR-22). The core funnel `VortexCore::writeValue`
   with `setWriteGuard` and a typed `WriteFault` (`V/vortex_core.cpp:293-324`, installed at
   `V/vortex_vm.cpp:272-281`) is the existing immediate-veto precedent, but it covers value writes
   only and cannot be the guarantee. The round-5 premise, that a guard needs a check in each
   mutator, is refuted: every write goes through `setOneSide`, `setContent`, or `setValueBits`.
1. **A predicate form of PR-21.** Marking starts only from `roots`, so a vouched older link would
   dangle; `olderLinksOwned` marks its target (§7.14).
1. **An instance image built by shadow-on-first-write.** A base-resident template that an instance
   writes is shadowed for free (`Z/arena_manifold.cpp:2432`). Rejected: an arena writes its own
   cells in place and shadows only base cells, so an arena-built module gets nothing; a shadow
   belongs to the context, so two instances would share registers; and a shadowed template cell
   looks like a write to published code, which the write scan refuses (§6.4).
1. **An image of all of `S_copy`.** It copies the shared code that an image never runs, and a VQL
   module exported as `main` is a `GraphEntry`, so every def would be copied per instance. The image
   is `S_img`, the closure of the image-class exports (§6.9).
1. **`refreshExport` after a graft.** It would write kind, arity, and signature rows and a registry
   entry for a symbol that no `verify` saw, and nothing in the tree calls a grafted symbol through
   the ABI. The ABI's view of an image stays its `instantiate` snapshot, and a graft that must be
   callable publishes a generation (§6.7).
1. **The write scan at `close(Commit)` (revision 7).** For a materialized stream the whole call has
   run when `invoke` returns, so the host had read every item before the fault existed. `Abandon`
   was silent, and `close` had no outcome to carry a `Failed`. The scan now runs where the outcome
   is produced, and `close` runs none (§6.4).
1. **Dense slot numbers as the scan's keyspace (revision 7).** A shadow slot minted before the
   call's mark has a dense number that no shadow list and no base-ref range holds, so a write to the
   tail module cell that `publish` shadowed was missed. Every name is a `CellRef`:
   `TrailEntry::saved.birthOp` for the trail and the base ref for a shadow (§6.4).
1. **Ranges from a base-resident module's first `instantiate`, dropped at `retire` (revision 7).** A
   module never instantiated, a dependency record, and a retired generation that a stream still ran
   had no range. Ranges come from publication and live as long as the cells (§6.4).
1. **`Malformed{WritesPublishedCode}` for a write that the scan finds (revision 7).** It reads as
   "this module is bad", although the id still recomputes and the cause may be an actual that was
   passed back. The scan raises `PublishedWrite`, and `Malformed` keeps the static diagnostic
   (§7.7).
1. **A scratch store for `finish` (revisions 5 to 7).** `promote` maps a base dimension cell to
   itself and would write it as a link along a number the scratch store lacks. `finish` imports the
   compiler's arena directly (§6.9).
1. **No id compare at `instantiate`.** An arena-built template can be written by host C++ outside
   any call, which the trail never sees, and the compare is the only check between publication and
   export. It stays for a generation built here, priced per instance (§7.10), and is skipped where
   the base is read-only (§6.9).
1. **Seeding the lineage in OAF-14 (revision 7).** The primitive refused a VAgent module until
   OAF-16 moved its directory, and the lineage roots are not modules. OAF-16 owns the conversion
   (§11.3).

## 19. Open questions

Each question has a recommended default, so the work can proceed on the default if the owner is
silent. IDs are stable across rounds. `U-Q17` was closed in revision 6 and its answer reversed in
revision 8; `U-Q18` now covers PR-22, and `U-Q19` has five checks that can fail (restored in
revision 9 after a table defect had cut them). Revision 10 records the owner's rulings of
2026-12-13. U-Q9 and U-Q10 are decided. U-Q7 is out of scope and deferred. U-Q2, U-Q3, U-Q4, U-Q5,
U-Q11, and U-Q14 stay at their defaults as deferred cards, scheduled after every other card. U-Q6
has its own plan and spike. A decided question blocks no card.

| ID    | Question                                                                                                                                                                                                                                                      | Recommended default                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        | Blocks            |
| ----- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ----------------- |
| U-Q1  | What are the accepted step multiple and benchmark regression for extracting `VqlAdd`, and which of its rows are acceptable in core (`vortex-vql-scalar-extraction.md` §10)? Accepting a template also funds OAF-12b and needs the inline templates of OAF-19. | Step multiple 8 on the dearest accepted path; wall-time regression 25 percent; no fewer additions per sealed artifact than the largest existing mesh-eligible sample; worker start within 10 percent. **The template as designed fails this gate** (7.5 to 11.5 times the steps, 4 to 52 cells, 128 to 9 additions per artifact). This document does not redesign it or move the gate. **Default outcome: opcodes 58 and 65 stay VQL-owned until a cheaper design exists**, OAF-18 is not attempted, OAF-12 lands without any template, and OAF-12b does not land.                                                                                                                                                                                                                                                         | OAF-12b, 18, 8    |
| U-Q2  | Is any non-LIFO stream or a VM savepoint API wanted?                                                                                                                                                                                                          | No. LIFO only; independent streams use independent contexts; add `VortexVM::savepoint()` only if the OAF-11 benchmark shows the choice-point scope too slow, as its own register entry. **Deferred (owner, 2026-12-13):** it stays at this default and is its own card, OAF-21, scheduled after every other card.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                          | OAF-21 (deferred) |
| U-Q3  | Are wire changes approved: a module-closure mesh artifact kind, a typed failure field on `ActorDown`?                                                                                                                                                         | No. Closure pinned by `programRef` for module-backed actors and by the flattened artifact for jobs; remote callers see "failed". **Deferred (owner, 2026-12-13):** it stays at this default and is its own card, OAF-22, scheduled after every other card.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                 | OAF-22 (deferred) |
| U-Q4  | Are source-level VQL and VPL imports funded in this workstream?                                                                                                                                                                                               | No. Compiler-resolved `std:vql` and per-def exports first; VAgent and VLACE already have syntax and are the first resolver clients. **Deferred (owner, 2026-12-13):** it stays at this default and is its own card, OAF-23, scheduled after every other card. `ext.linked-calls` (§17) would land with this card.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                          | OAF-23 (deferred) |
| U-Q5  | Is host invocation of `Groups`-port frames needed? (`Cell` and `Stream` ports are supported, §7.6.)                                                                                                                                                           | No. `Groups` ports, which only VQL's runtime rest parameter produces, are refused with `Refused{UnsupportedPort}` until a host consumer exists. **Deferred (owner, 2026-12-13):** it stays at this default and is its own card, OAF-24, scheduled after every other card.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  | OAF-24 (deferred) |
| U-Q6  | How does an actor hot upgrade work?                                                                                                                                                                                                                           | **Separate plan and spike (owner, 2026-12-13), card OAF-20.** This design specifies no actor upgrade mechanism; core adds nothing beyond publishing a generation (§7.12).                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  | OAF-20            |
| U-Q7  | Non-eligible VQL defs (§11.1): is anything beyond the export refusal wanted?                                                                                                                                                                                  | **Out of scope, deferred for later consideration (owner, 2026-12-13).** This design proposes nothing; the refusal of §11.1 stands.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                         | none              |
| U-Q8  | Who owns the `std:` and `sys:` prefixes?                                                                                                                                                                                                                      | Core owns them; only runtime installers publish into them. Other prefixes are host policy.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                 | OAF-11            |
| U-Q9  | What does a module package carry, and may it bundle primedia?                                                                                                                                                                                                 | **Decided (owner, 2026-12-13): reuse `.xuzzpkg` (§6.8).** The package bundles only the spans its module section lists, the text the digest reads, as scroll fragments with one SHA-256 each under one signature. A missing or unverifiable fragment is `Malformed{MalformedPackage}`, named. The existing container carries this with no format change; PR-23 (one error enumerator, so a session import refuses a module package) is the only change to existing code.                                                                                                                                                                                                                                                                                                                                                    | OAF-14            |
| U-Q10 | How are links whose endpoint is an Absent cell promoted? The owner has ruled an absent slot persists as a valueless cell plus a `d.absent` marker and an absent query result promotes to no cell and no link (2026-12-10).                                    | **Decided (owner, 2026-12-13): G9 part 2 stands.** The design relies on the two rulings only (§6.9): an absent slot persists as a valueless cell plus a `d.absent` marker; an absent query result promotes to no cell and no link; any other link to an absent cell is refused by name. It invents no link encoding.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                       | none              |
| U-Q11 | Does VLACE require proper tail calls?                                                                                                                                                                                                                         | No claim. Reserved `ext.tail-call`; VLACE keeps its recursion strategy and reports depth limits. **Deferred (owner, 2026-12-13):** it stays at this default and is its own card, OAF-25, scheduled after every other card.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                 | OAF-25 (deferred) |
| U-Q12 | Who signs modules, and what is the trust root?                                                                                                                                                                                                                | Content ids give integrity, not trust. Reuse publication identities; host policy decides third-party modules. Reserved.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                    | none              |
| U-Q13 | May the standard library itself be materialized once into the shared base instead of per context?                                                                                                                                                             | Not in this workstream. Per-context installation stays; its cost is measured in OAF-8 against the §7.10 formula.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                           | OAF-8             |
| U-Q14 | Is a one-call host convenience (`Context::call(set, module, symbol, args)`) part of ABI 1.0?                                                                                                                                                                  | No. The `VortexStdLib::call` replacement is `Context::invoke` plus the path form of `resolve` and a helper in host code; revisit when a second host needs it. **Deferred (owner, 2026-12-13):** it stays at this default and is its own card, OAF-26, scheduled after every other card.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                    | OAF-26 (deferred) |
| U-Q15 | Is a `CompileTimeEntry` symbol kind part of the core tier?                                                                                                                                                                                                    | No. It is `ext.compile-time`; until funded, a frontend marks compile-time entries in its own payload and core never invokes them as runtime symbols.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                       | none              |
| U-Q16 | How is a retired generation collected when a live generation sits above it in the arena?                                                                                                                                                                      | Only from the top. A collection frees nothing below the floor, and a generation is linked from its older rank neighbour, so a retired generation is freed only when it is the top durable region and nothing names it (§7.14): the session-replace loop with one held snapshot qualifies, and a generation below a library imported after it does not. `oldGenerationCollected` reports which. A host that churns dependent or interleaved generations promotes the live one into the base and recycles the context. Collecting from a floor lowered below the live regions, with their generations as roots, would lift the limit; it needs PR-21 and a different region scheme, and is not proposed.                                                                                                                     | OAF-11            |
| U-Q17 | Does `ModuleBuilder::finish` import through a scratch store, or should `createContext` wrap an engine that already exists?                                                                                                                                    | **Closed, and reversed in revision 8.** No scratch store. `finish` imports the compiler's arena straight into the context with `importCells` (§6.9), and `exportModuleToStore` keeps the bounded promote as its own road. OAF-11's benchmark prices one import per `finish` and one per instance image (U-Q19).                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                            | none              |
| U-Q18 | Does the owner approve PR-21 (`olderLinksOwned` in `ArenaManifold::reclaim`) and PR-22 (the trail accessor), which the design now requires?                                                                                                                   | Approve both. PR-21 is required: an installer routine called with a reference actual and a VAgent registration both put state below the floor (§7.14). PR-22 is required for the guarantee of §1 item 8; without it only the static diagnostic remains. OAF-11 includes both, and the fallbacks are the rows of §14.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                       | OAF-11            |
| U-Q19 | What per-instance image cost is accepted?                                                                                                                                                                                                                     | Measured by OAF-11 on a 10,000-cell and a 200,000-cell module, with a one-export image and a whole-module image, in both regimes (§7.10). The baseline `B` is `importCells` over the same `S_img`, measured alone (median of 50, wall time). Pass when all five hold: (1) the cells an image mints equal the size of `S_img` plus one, exactly; (2) `instantiate` of a base-resident generation with no shadow in `S` takes at most 2 times `B`; (3) `instantiate` of a generation built here takes at most its digest walk plus 2 times `B`; (4) the first use of a base's ranges takes at most 1.5 times the sum of the closure walks of its modules, each measured alone; (5) the trail copy adds at most 25 percent to a call that writes 100 pre-existing cells. Any check can fail. The owner may change the ratios. | OAF-11            |

## 20. Change history

- 2026-12-12 (revision 1): initial proposal, commit `18b601d9`; documentation only.
- Revisions 2 to 7 (after rounds 1 to 6; `r1-disposition.md` to `r6-disposition.md`): the Proposal
  Register, the tiers, LIFO streams, the fan-in-free projection, and the closure digest (2); `PR-n`
  naming, declared-root promotion, per-record scalars, and plain-unlink retirement (3); the pool at
  `createContext`, a sentinel per call, and descriptor-based outcomes (4); one retention subsystem,
  the budget dimension carrier, and `ContextBase::setup` (5); the code and state boundary, one table
  list with a fresh rekey, `olderLinksOwned`, `retention()`, and Vicon export stubs (6); dynamic
  write confinement, the instance image, root-owned dependency images, one X-macro of eighteen
  tables, PR-21 required, and typed closure caps (7).
- 2026-12-12 (revision 8, after round 7): the write scan runs where each outcome is produced, in one
  `CellRef` keyspace, with ranges from publication that live as long as the generation's cells, a
  `PublishedWrite` fault that carries an origin, and `close` marked `[[nodiscard]]` (§6.4, PR-22);
  one rule for the id walk at `instantiate` (§6.9); `importCells` takes the caller's dimension list,
  the exporters seed genesis, and `finish` imports from the compiler's arena with no scratch store
  (§6.9, PR-7); a partial-walk boundary at an entry's `-d.values` edge (§6.4); the VAgent
  registration is find-or-replace, with `ownModule`, `imageRecord`, and `imageExtent` records and
  one owner for lineage seeding (§11.3, PR-17); PR-20 owns every table site and names the two that
  stay hand lists; §12, §9.2, and the template cards moved to `vortex-vql-scalar-extraction.md`; the
  declined-PR-21 text left the body (`r7-disposition.md`).
- 2026-12-13 (revision 9, final pass, `r8-final-pass.md`): the per-base write ranges and `S_img`
  caches are one `Runtime` entry per `ContextBase`, read from the base and built once under a
  `std::once_flag`, and `instantiate` builds them on first use (§6.4, §6.9, §7.2); U-Q19's five
  checks restored; PR-20 extracts the shared control-state test and keeps each site's cursor test,
  generates the four-table stream group, and names every hand list that stays; `imageExtent` is
  taken after all three records and `imageRecord` carries its floor (§11.3); the retired-generation
  write-scan case is a held callable (§16.1).
- 2026-12-13 (revision 10, the owner's rulings of that date): a module package is a `.xuzzpkg`
  container with a module section in its signed manifest (`module_*` keys), bundling only the spans
  the section lists, verified by the container's flat SHA-256 per member under one signature (it has
  no Merkle check) and by seven loader checks with named `MalformedPackage` refusals, with PR-23 as
  the one change to existing code (§6.8, §14, §16.1, §18, U-Q9); `module.bencode` is no longer a
  package member; U-Q10 decided (G9 part 2 stands, §6.9); U-Q7 out of scope and deferred, and the
  `vql.def-source` text removed (§11.1); U-Q2, U-Q3, U-Q4, U-Q5, U-Q11, and U-Q14 deferred as OAF-21
  to OAF-26; U-Q6 its own plan and spike, OAF-20; `ext.inline-templates` its own card, OAF-19, with
  the detail in `vortex-vql-scalar-extraction.md`; `ext.linked-calls` gets the version rule and
  lands with OAF-23; the next design round named (§17).
- 2026-12-14 (OAF-10): the status line, OAF-27 to OAF-33 in §15, the OAF-10 notes, and the
  conformance matrix with its open findings (§16.4).
- 2026-12-14 (revision 11, the extension design round): `vortex-module-abi-extensions.md` is new,
  with the designs, cards, and register entries PR-25 to PR-30 (pending owner approval) of
  `ext.capabilities`, `ext.sandbox`, `ext.tail-call`, `ext.logic-update`, `ext.compile-time`,
  `ext.targets`, and `ext.linked-calls`, and the card for `ext.inline-templates`. §15 gains OAF-34
  to OAF-39 and new rows for OAF-13, OAF-19, OAF-23, and OAF-25; §14 and §14.1 point to the new
  entries; §17's table is corrected (files, `CallMode`) and gains a card column, and the
  `ext.linked-calls` paragraph states the designed version rule; two stale citations in §6.7 are
  corrected. Findings of the round that bear on this document: the ABI range rule of §7.11 is not
  enforced in the code, and "refused by name" (§17) fails for an extension's enumerators until
  OAF-34.
- 2026-12-14 (OAF-29): PR-24 in §14 (owner-approved the same day), §7.5 rule 8, the OAF-12 and
  OAF-15 notes, the §11.1 text, the OAF-29 row, and the closed finding in §16.4.
- 2026-12-14 (OAF-40 design): the consumer card for `ext.logic-update`, after the owner's ruling
  that `assertz` and `retract` are needed. `vprolog-dynamic-predicates.md` is new. §9.4 and §11.5
  state that `LogicalUpdate` is built by OAF-40 and describe the Vprolog surface; §14 and §14.1 gain
  `PR-31` and `PR-32` (pending owner approval); §15 gains OAF-40 and revises OAF-39 (size M, after
  OAF-40, applying at once); §17's `ext.logic-update` row follows. `Transactional` stays reserved.
- 2026-12-14 (OAF-34): the extension gate landed (PR-25, approved the same day): the OAF-34 row,
  §7.11 (the ABI range rule is enforced at `verifyAndLink` and `instantiate`), the §7 listings
  (`AbiDetail`, `addPayload`, `enableExtension`), the OAF-11c finish bullet, and §17.
- 2026-12-14 (OAF-37): `ext.targets` landed (no register entry): the OAF-37 row, the §7 listings
  (`enableTarget`, `hasTarget`, `TargetDetail`), and §17. Nothing persisted changed.
