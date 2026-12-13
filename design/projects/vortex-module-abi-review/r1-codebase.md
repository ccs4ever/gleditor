# Round 1 critique: Codebase Expert (vortex-module-abi.md)

Paths below are relative to the repo root. Source paths under `apps/common/xanadu/` are abbreviated
`X/` (so `X/vortex/vortex_core.hpp` is `apps/common/xanadu/vortex/vortex_core.hpp`). Evidence was
read against the current tree (`18b601d9` plus the `origin/main` merge); nothing was built or run.

Tally: 2 BLOCKING, 15 MAJOR, 7 MINOR.

Claims I verified and found correct (so the orchestrator need not re-check them): `findModule` is a
first-match scan of `home +d.stdlib` (`X/vortex/vortex_core.cpp:198-203`); `exportSymbol` appends
unconditionally (`:216-224`); `VortexStdLib::resolve` takes the first module and symbol
(`X/vortex/vortex_stdlib.cpp:565-582`); `VortexStdLib::call` refuses live guards/frames
(`:611-616`); opcode ordinals run 0-110 (last is `IsNumber`, `X/vortex/opcode_kind.hpp:390`);
`opsSegmentFormatVersion` is 8 (`X/segmented_ops_spool.hpp:97`); `kLineageShapeVersion` is 4
(`X/vagent/records.hpp:150`); `CompactOpNode` is 64 bytes (`X/compact_op.hpp:191`) and no proposal
card changes it; `RunCall` follows symbol heads and skips `$owner`
(`X/vortex/vortex_vm.cpp:3907-3919, 3957-3966`); Vprolog ignores arity
(`X/vprolog/compiler.cpp:20-31`); the checker's three-path gate is `X/vagent/checker.cpp:2791-2793`;
`equalByValue` shares `compareSameOrTextFallback` with `VqlCompare`
(`X/vortex/vortex_comparison.cpp:190-206`); `WorkerContext` is the share-nothing bundle
(`X/vortex/worker_context.hpp:51-77`).

## BLOCKING

### 1. (§1, lines 17-60; §13-§14, lines 1916-1997) No Proposal Register for existing-code changes

**Problem:** The house rule (SKILL.md §1.6) requires every change to existing engine, core, stdlib,
or runtime code to be isolated in a numbered `P<k>` register stating the files touched, why the
change cannot live in the caller/compiler, the cost, and the fallback. The document has no register.
The only `P`-tokens are `P16` (an unrelated actor setting, lines 1626, 2110, 2177). The OAF cards
are labelled "Owner" but state neither files, cost, nor fallback, and several required changes are
not named anywhere: they are discoverable only by reading the tree.

**Evidence:** `grep -n "Proposal Register\|\bP[0-9]\+\b" design/vortex-module-abi.md` returns only
the three `P16` lines. Existing files the design requires to change, with the line ranges an
implementer would touch:

- Module table: `X/vortex/vortex_core.cpp:198-226`, `X/vortex/vortex_core.hpp:597-604`,
  `X/vortex/vortex_stdlib.cpp:64-80, 82-120, 565-612`.
- Opcode rows 111-118, renames of 64/66, retirement of 58/65: `X/vortex/opcode_kind.hpp`,
  `X/vortex/opcode_table.hpp:1051-1058, 1116-1135`, `X/vortex/vortex_vm.cpp:3311-3318`,
  `X/vortex/vortex_string.cpp:101-236`, `X/vortex/vortex_comparison.cpp:208-262`, emitters
  `X/vql/compiler.cpp:1280, 1398`, `X/vql/compile_shape_predicate.cpp:440`.
- Typed faults: `X/vortex/vortex_core.hpp:260-336` (see MAJOR 2).
- One budget ledger: `X/zigzag/arena_manifold.hpp:708-731`,
  `X/vortex/vortex_vm.hpp:140-145, 225, 309, 424, 618` (see MAJOR 3).
- Service table and clock: `X/vortex/vortex_string.cpp:273` (see MAJOR 12).
- Contract executor seam: `X/vortex/vortex_contracts.cpp:8-9` includes `vql/contract_cells.hpp` and
  `vql/contracts.hpp`.
- Dynamic-run policy: `X/vortex/vortex_vm.cpp:3873-3990`.
- Relocation primitive: `X/vortex/program_export.cpp:~330-470`,
  `X/vortex/vortex_stdlib.cpp:3553-3606`, `X/vagent/lineage.hpp:214`.
- Mesh artifact and source split: `X/vortex/mesh_evaluator.cpp:325-345`,
  `X/vortex/mesh_evaluator.hpp:15`.
- VAgent open-coded projection: `X/vagent/decls.cpp:116-125, 2014`,
  `X/vagent/genesis.cpp:195-200, 344-358`, `X/vagent/executor.cpp:62-71, 229`,
  `X/vagent/meta.hpp:272-281`.
- Relations over the module rank: `X/vortex/logic_relations.cpp:62-87`.
- Dimension filing vocabulary: `X/vagent/lineage.hpp:45-58, 227`.

**Fix:** Add `§14.1 Proposal Register`. Draft entries (each needs files, why-not-caller, cost,
fallback; the fallback column below is my proposed default):

1. **P1 Module table.** `vortex_core.{hpp,cpp}`, `vortex_stdlib.{hpp,cpp}`,
   `vortex_host.cpp:151,156`. Why: first-match resolution and unconditional append live in the
   engine. Cost: 120 `exportSymbol` calls in `vortex_stdlib.cpp`, about 144 test call sites of
   `stdlib.resolve/call/has`. Fallback: keep the first-match resolver private to `std:*` bootstrap,
   and route only non-`std:` modules through the new loader.
1. **P2 Scalar opcode rows.** Rows 111-118, rename of 64/66 (OAF-1), retire 58/65 after the gate.
   Fallback: §12.5 (keep 58/65 as VQL-owned extension opcodes).
1. **P3 Typed faults.** Extend `FaultKind` and every `fail(...)` site, or define the coarse mapping.
   Fallback: module-layer faults typed, VM faults map to one `VmFault` code plus message.
1. **P4 Budget ledger.** One accounting object owned by the arena or VM. Fallback: ABI facade that
   reads the existing counters and reports a vector, with no new enforcement.
1. **P5 VM service table plus `CurrentTimestamp` routing.** Fallback: none for replay-grade mode,
   which must refuse `CurrentTimestamp` when no clock service is installed.
1. **P6 RunCall/RunResume** (OAF-5) with lineage 4 to 5.
1. **P7 One relocation primitive** replacing three roads.
1. **P8 Mesh artifact closure** (needs a wire version, see MAJOR 14).
1. **P9 Host and mesh source split** (OAF-6, OAF-7).
1. **P10 VAgent projection callers** (see MAJOR 7).
1. **P11 Logic relations and their tests** (see MAJOR 4).
1. **P12 Lineage dimension filing** for `d.module.*` (see MAJOR 15).
1. **P13 Conditional ops-format 8 to 9** (OAF-9), stated with its decision rule.

Mark each entry "owner approval required" and link the OAF card that depends on it.

### 2. (§7.7, line 898) Streams assume non-LIFO close; arena marks are a stack

Full title: Stream `pull`/`close` (§7.2 lines 666-669, §7.7 lines 876-915) assumes non-LIFO close,
but arena marks and the VM choice stack are LIFO.

**Problem:** `Context::pull/close` and `Yielded{StreamHandle}` let a caller hold several
independently suspended streams and close them in any order (`close(Abandon)` "releases
choice/mark/trail state", lines 898-901; fixture 6 and 7 at lines 2201-2203 keep generators alive
while other work proceeds). In the current engine a live stream or generator is a choice point whose
arena `Mark` lives on one VM-wide stack. `release()` and `discard()` are refused unless the mark is
the innermost outstanding one. A stream returned from `invoke` and still open when the caller starts
another call (which takes a later mark for its `CallScope`, §7.4 line 761) cannot be abandoned until
that later mark is gone. The design as written cannot implement `close(stream)` for anything but the
most recently opened stream, and it contradicts §7.4's "The scope releases pins and temporary marks
on exit" for a scope that yields a stream.

**Evidence:** `X/zigzag/arena_manifold.hpp:236-250` ("marks are a stack", `LaterMarkOutstanding`),
`:1033-1046` (`release` "Refused unless @p m is the innermost outstanding mark", `discard` "under
the same rule"), `:1187` (`reclaim` refused while a mark is outstanding), `:261` (`compact` refused
under marks). The VM keeps one `std::vector<ChoicePoint> choiceStack_`
(`X/vortex/vortex_vm.hpp:1058`), and each `ChoicePoint` stores an arena `Mark` plus the
stream/iterator registers (`:455-467`). `pushChoicePoint(cursor, altOp)` is the only way to open one
(`:580`). Nothing in the tree supports two suspended generators interleaved in one context.

**Fix:** State the discipline and choose one of these, in §7.7:

1. **LIFO-only streams per `Context`.** `close(stream)` on a non-innermost stream returns a typed
   `InvalidState` ("a later stream or scope is open"), `Yielded` transfers the stream's marks from
   the scope to the context (the scope's own marks must be released first, so a yielding call may
   not take a scope mark), and `pull` on a non-innermost stream is also refused. Say so in the
   fixture list.
1. **One context per live stream.** A `Yielded` stream owns a dedicated `Context` (a `WorkerContext`
   over the shared base, as §7.11 already allows), so marks never interleave. Price it: one
   arena/core/VM/stdlib bundle per open generator (`X/vortex/worker_context.hpp:51-77`).

Reject "stream stores its own arena trail" unless a proposal (P-entry) changes `ArenaManifold`.

## MAJOR

### 1. (§7.4, lines 770-773, 779-781) The "arena epoch" rule misstates when epochs advance

**Problem:** The text says the epoch "advances on arena compaction that can move storage, mark
rollback that can invalidate cells, store remount/detach". In the code `compact()` moves runs, never
cells, and changes no epoch. The epoch is per-cell (a (number, epoch) witness), not one arena-wide
"arenaEpoch". It advances in three places only: a truncating `release()`, `reclaim()` (the only
operation that renumbers cells), and `hydratePrefix()`/arena assignment. Store remount/detach does
not appear. A handle keyed on `(runtime, context, arenaEpoch, cellGeneration)` would be invalidated
by compaction needlessly and would not see `reclaim()` renumbering if it compared only a global
counter.

**Evidence:** `X/zigzag/arena_manifold.hpp:1047-1077` ("compact() moves runs, never cells, so it
changes no answer", `epochOfCell`), `:1124-1127` (`witnessHolds`), `:1176-1195` (`reclaim`
renumbers, "every renumbered cell ... is a later release epoch"); epoch increments at
`X/zigzag/arena_manifold.cpp:2802-2807` (`release`), `:3079-3082` (`reclaim`), `:4150-4151`
(`hydratePrefix`).

**Fix:** Replace lines 770-773 with: "A `CellHandle` records
`(context, cell number, epochOfCell(cell)` taken at creation). It is valid exactly while
`ArenaManifold::witnessHolds` holds. The epoch of a cell advances when `release()` truncates it
away, when `reclaim()` renumbers it, or when `hydratePrefix()` or arena assignment replaces cells.
`compact()` does not change it. `reclaim()` and `compact()` are refused while any mark (so any live
stream or scope) is outstanding." Also rename the ABI's `Freshness` (line 673) so it does not
collide with `ArenaManifold::Freshness` (`:1096-1102`, five outcomes) or define the mapping.

### 2. (§7.8, lines 917-965) `Fault` cannot be populated from the VM: it has two fault kinds

**Problem:** Line 962 says existing `ExecutionResult::fault`, `ContractViolationKind`, `causedBy`,
and `failingClause` "map into this structure at the boundary". They do not carry enough. `FaultKind`
has two values (`Budget`, `Contract`); every other refusal is a free-text `errorMessage` ("For
display only; no consumer may classify a failure by its text", `vortex_core.hpp:289`). The design's
own primitives 111-118 promise "typed faults" (lines 1773-1779, 1832), and `FaultCode` lists about
50 codes that the VM never emits. A frontend would have to sniff messages, which line 964 forbids.

**Evidence:** `X/vortex/vortex_core.hpp:247-336` (`ContractViolationKind`,
`FaultKind {Budget, Contract}`, `ExecutionResult`); about 596 `fail(`/`ExecutionResult{` sites
across `vortex_vm.cpp` (254), `vortex_closures.cpp` (166), `vortex_frames.cpp` (79),
`vortex_bindings.cpp` (66), `vortex_string.cpp` (27), `vortex_comparison.cpp` (4). The existing
`VqlAdd` failures are plain messages (`X/vortex/vortex_string.cpp:163-197`).

**Fix:** Pick a scope and register it (P3). Either (a) add `FaultKind` values for the faults the ABI
must dispatch on (`WrongValueKind`, `ArityMismatch`, `PresenceMismatch`, `MissingSymbol`, etc.) and
migrate the sites that produce them, or (b) state that VM-origin faults reach the ABI as
`InternalFault`/`ValidationFailed` with message display text only, and limit the typed set to faults
the new module layer itself raises. Do not describe primitives 111-118 as raising "typed faults"
until (a) exists; say "a failed `ExecutionResult` with `fault = FaultKind::<new kind>`".

### 3. (§7.9, line 1000) `BudgetLedger` has no hook in arena or VM

Full title: One `BudgetLedger` (§7.9 lines 1000-1004, §7.5 lines 805-806) has no hook in the arena
or VM, and `call()` keeps hard-coded ceilings.

**Problem:** "Arena `fuel`, VM cycles, descriptor walking, clone/text reads, closure creation,
validation, serialization, and host marshalling all charge the same account through one
`BudgetLedger`". Today these are separate mechanisms: the arena's work fuel and cell/scratch limits
(`setExecutionLimits(cells, work, scratchBytes)`, `consumeWork()` throwing `BudgetExhausted`), the
VM's `run(cursor, maxCycles)` with a cycle surcharge, and per-feature limit structs. There is no
memory or allocation-count accounting in the arena (it owns `std::vector`s; the new `Allocator` of
§7.5 is not wired to it). Lines 805-806 say arena cells "charge the same memory account", which
needs an arena change. None of this is in a register.

**Evidence:** `X/zigzag/arena_manifold.hpp:707-731`; `X/vortex/vortex_vm.hpp:140-145`
(`FrameLimits`), `:208-222` (`LogicalClosureLimits`), `:225` (`GuardLimits`), `:309`
(`ScopedChoiceLimits`), `:424` (`LogicalBindingsLimits`), `:618` (`run(..., maxCycles = 100000)`),
`:1063-1069` (`cycleRoom_`); `X/vortex/mesh_evaluator.hpp:17-22`
(`EvaluationBudget {maxCycles, maxCells, maxSolutions, maxOutputBytes}`). `VortexStdLib::call`
hard-codes `vm_.run(cursor, 100)` at `X/vortex/vortex_stdlib.cpp:829, 847` and `iterations < 100000`
at `:810`, which are the arbitrary ceilings house rule 4 forbids.

**Fix:** Add P4 and name which of the three designs it is: (a) the ledger replaces
`consumeWork()`/`workRemaining_` with a pointer to the ledger (arena change, one more load on the
hottest path), (b) the ledger is a read-only facade that sums the existing counters and enforces
only at call boundaries, or (c) defer memory/allocation accounting. Price (a) against
`consumeWork()`'s current call frequency. Also list the existing per-feature limit structs and state
that they remain as inner caps. Replace the two hard-coded `100` cycle ceilings in `call()` with a
caller-supplied budget when `call()` is rebuilt on `Context::invoke`.

### 4. (§6.1, line 241) Name grammar contradicts existing names and tests

Full title: The `SymbolName`/`ModulePath` grammar (§6.1 lines 241-244; §11.3 line 1605) contradicts
existing names, relations, tests, and VAgent's empty module path.

**Problem:** "A `SymbolName` ... contains no NUL or `/`" and `ModulePath` has "a restricted ASCII
grammar". The existing system deliberately treats module and symbol names as opaque, including `/`
and `,`: a relation walks `+d.stdlib` and `+d.symbols` directly "so a name holding '/' or ',' is an
ordinary name and nothing is split on the way back in". A test exports module `a/b`, symbol `b/c`,
and module `m,1`, symbol `f,[2,3]/g`. VAgent mints a module whose path is the empty string when a
program has no `module` declaration. The design neither lists these as intentional breaks nor
budgets the change, and a restricted grammar would refuse the VAgent default.

**Evidence:** `X/vortex/logic_relations.cpp:53-57, 62-87`;
`tests/xuzz/logic_relations_errors_test.cpp: 263-296` (the test at `:271-273` exports `a` + `b/c`,
`a/b` + `c`, `m,1` + `f,[2,3]/g`); `X/vagent/decls.cpp:2014`
(`getOrCreateModule(program.module.value_or(""))`); the first-slash split in
`X/vortex/vortex_stdlib.cpp:566-570`.

**Fix:** Either drop the `/` restriction and say display paths are joined with an escape (module and
symbol stay two separate fields, which is what the ABI structs already do), or keep it and add P11:
update `logic_relations.cpp`, `logic_relations_errors_test.cpp`, and `vagent_*` tests, and state
that VAgent's anonymous module gets a generated path (for example `vagent:<digest>`). Choose, and
write the chosen rule into §6.1 and the OAF-11 edge-behavior list.

### 5. (§6.5, line 466) `bootstrap()` re-runs and appends duplicates today

Full title: `bootstrap()` (§6.5 lines 466-467; §13.1 lines 1920-1927) runs more than once and
appends duplicate exports today.

**Problem:** The design says duplicate `(path, symbol)` publication is refused and "stdlib bootstrap
becomes installation of ordinary module generations ... not an untracked side effect." The real
behavior is that the `VortexStdLib` constructor calls `bootstrap()`, and the host calls it again for
the primary context and for every extra worker context. `getOrCreateModule` is idempotent but every
`exportSymbol` call appends a new symbol cell with a new op, so the second call duplicates every
standard symbol today; first-match resolution hides it. Under the new rule the host would fail on
its first start. The design never mentions this, and `bootstrapCells_` (cell count at constructor
end, `vortex_stdlib.cpp:49`) would also be wrong after a second bootstrap.

**Evidence:** `X/vortex/vortex_stdlib.cpp:47-50` (ctor calls `bootstrap()`), `:82-120`;
`X/vortex/vortex_host.cpp:151` (`makeWorkerContext`), `:156` (`initHostServices`);
`X/vortex/vortex_stdlib.hpp:166` (`bootstrap()` is public, unguarded), `:679` (`bootstrapCells_`).
`WorkerContext` already constructs `stdlib(core, vm)` (`X/vortex/worker_context.hpp:~66`).

**Fix:** Add to OAF-11/OAF-8 scope: delete the public `bootstrap()` and the two host calls (the
constructor remains the one installer, or the installer becomes the module-set publish), make
`bootstrapCellCount()` a field of the published generation, and add a test that constructing a
`VortexHost` plus one worker context yields exactly one export per `(module, symbol)`. State this
duplicate as the concrete example in §2.1 instead of the abstract "duplicate exports are silently
ambiguous".

### 6. (§6.2, lines 364-391; §12.3, line 1839) Projection fan-in and unspecified rank chaining

**Problem:** The projection is `symbol +d.values -> entry`. In a strict 2-degree space a cell has
one `-d.values` neighbour, so two symbols that point at the same definition cell evict each other:
`link()` "evicts whatever either end held". §12.3 says "the public six symbols share its definition
table" and `compareWithSelector` is shared; `append/2` and `append/3` are "different exports of one
package" (line 1391). If those exports resolve to one `DefinitionRef` cell, all but the last lose
their `+d.values` edge. The existing test says so: "An op hangs off one symbol only". Separately,
`+d.module.capability`, `+d.module.service`, and `+d.module.payload` are plural ("records") but no
chaining dimension is named (only `dependency` says "`+d.step` chained"), so a second record would
evict the first.

**Evidence:** `X/zigzag/arena_manifold.hpp:977-980` (link "evicts whatever either end held");
`X/zigzag/arena_manifold.cpp:2260-2330`; `tests/xuzz/logic_relations_errors_test.cpp:264-265`;
`X/vortex/vortex_core.cpp:216-224` (one op per symbol cell).

**Fix:** Say in §6.2: every export owns a distinct entry cell on `+d.values`. A shared template is
reached from that cell by a reference cell (`OpHandle`, the existing `makeReference` mechanism) or
by a clone-rank view cell, never by two `+d.values` edges. Name a chain dimension for each plural
rank (`+d.step` as for `dependency`, or `d.module.next`) and state that each record is a cell, with
a test that a module with three capability requests and six symbols over one template round-trips.

### 7. (§13.1, line 1927) VAgent open-codes and mutates the projection

Full title: VAgent open-codes the module projection and mutates it at run time (§13.1 line 1927;
§11.3 lines 1603-1638; OAF-16).

**Problem:** §13.1 lists the callers of `VortexCore::exportSymbol` as "VQL/VPL/VAgent". VAgent does
not call it. It mints symbols itself, scans `+d.stdlib`/`+d.symbols` itself, and rewrites symbol
ranks while running. `graft_method`/`learn` unlink an existing symbol and append a new one on the
module's `+d.symbols` rank. `eventSymbolNamed` returns the first symbol of that name across every
module (the first-match behavior the design condemns), and the agent's own module is "the first
`+d.stdlib` member". Under the design, a published module's export table is immutable and committed
by `ModuleId`, and the loader checks that the cell projection agrees with `module.bencode` (lines
493-495). Run-time graft therefore makes the projection disagree (`MalformedPackage`), and nothing
says how.

**Evidence:** `X/vagent/decls.cpp:116-125` (own `mintSymbol` "the exportSymbol shape minus the entry
edge"), `:2014`; `X/vagent/genesis.cpp:195-200` (first `+d.stdlib` member is `ownModule`),
`:344-358` (unlink and re-append symbol); `X/vagent/executor.cpp:62-71, 229` (cross-module first
match); `X/vagent/meta.hpp:272-281` (`moduleNamed`/`symbolNamed` by text). The design cites only
`VQLCompiler::linkAsLibrary` (`X/vql/compiler.cpp:1451-1453`) and VPL (`X/vpl/compiler.cpp:1004`),
the actual `exportSymbol` callers apart from stdlib and tests.

**Fix:** Correct the caller list in §13.1 (stdlib 120 sites, VQL, VPL, tests; VAgent has four
hand-written equivalents) and add them to OAF-16 and P10. Decide the runtime-mutation rule: either
graft/learn operate on an instance-private overlay symbol rank that is excluded from the module
projection and from `ModuleId`, or a graft publishes a new module generation (and the cost in
generations per graft is priced). Replace `eventSymbolNamed`'s cross-module scan and the "first
`+d.stdlib` member" default with the explicit `ownModule`/import table.

### 8. (§7.3, line 752) `Value` has no mapping to `CellValue` for non-scalar kinds

Full title: `Value` (§7.3 lines 697-755) has no defined mapping to `CellValue` for bytes, streams,
callables, or views.

**Problem:** Line 752-755 says the conversion to and from the internal `CellValue` happens "at one
boundary", accepting its `Absent` and `CellReference` alternatives and rejecting "runtime-object
markers". `CellValue` is `variant<string, double, int64, bool, CellReference, Absent>`. It has no
bytes, stream, callable, or view alternative, and runtime-object markers are not a variant
alternative at all. An existing closure value is an arena cell tree identified by a text tag and a
claim dimension (`VORTEX_CLOSURE_VALUE/1`, `runtimeObjectClaim`), and a *held* closure is a cell
tree plus a `d.vortex.held` epoch box; streams and iterators are VM-private `unordered_set<CellRef>`
registers. The design neither maps `CallableHandle`/`StreamHandle`/`ViewHandle` onto these nor
reuses `held_closure`, so an implementer would build a second closure representation beside it.

**Evidence:** `X/vortex/vortex_core.hpp:41-57` (`CellValue`); `X/zigzag/query_scalar.cpp:12`
(`closureValueTag`), `X/zigzag/query_scalar.hpp:36-62` (`classifyRuntimeObjectRoot`);
`X/vortex/held_closure.hpp:1-60`; `X/vortex/vortex_vm.hpp:1021-1022` (`streamSlots_`,
`iteratorSlots_`); no bytes `ValueKind` in `X/ops.hpp:154-163`.

**Fix:** Add a subsection "Handle realization" that says, per handle kind, which existing structure
it names: `CallableHandle` -> a closure value root (or held-closure root) in the context's arena;
`StreamHandle` -> a choice-point registration (see BLOCKING 2); `ViewHandle` -> a view/shape cell
tree (`X/vortex/view_cells.hpp`); `BytesRef` -> a UTF-8 text cell only when valid, otherwise refused
(there is no bytes cell kind). Say that `createCallable` wraps `CreateClosure`/held-closure
assembly, not a parallel closure type.

### 9. (§9.1, line 1306) `RoutineDescriptor` omits fields the VM needs

Full title: `RoutineDescriptor` (§6.2 lines 328-338; §9.1 lines 1285-1324) omits fields the existing
frame and closure descriptors need.

**Problem:** §2.2 says the design "lifts" the VQL frame/closure descriptors. `RoutineDescriptor`
does not carry what the VM reads to execute them: `ClosureCallMode::Contextual`, the
`ClosureFrameInput` list (`Capture`, `Applied`, `Context`, `AppliedPresence`, `AppliedRest`,
`AppliedRestGroups`), per-port `FramePortKind` (`Cell`, `Stream`, `Groups`), or the
presence-true/false cells. `FormalParameter` has a single `groups` bool and a value-kind mask. The
document also does not say which copy is authoritative: `InvokeFrame`/`ApplyClosure` keep reading
the `d.vortex.frame` and closure-descriptor cells (`§11.1`: "the existing
`InvokeFrame`/`ReturnFrame` descriptor"), so every `FrameRoutine` export would carry two descriptors
that must agree. The owner's ruling is that descriptor, emitter, and execution agree; there is no
verifier requirement.

**Evidence:** `X/vortex/vortex_vm.hpp:110-122` (`FramePortKind`, `FramePort`), `:149-186`
(`ClosureCallMode`, `ClosureInputSource`, `ClosureDescriptorSpec`, `ParsedClosureDescriptor` with
`presenceTrue`/`presenceFalse`), `X/vortex/vortex_closures.cpp:1299-1426` (Contextual mode),
`X/segmented_ops_spool.hpp:85-95` (v8 made frame and closure descriptors cells on `d.vortex.frame`).

**Fix:** State that for `FrameRoutine`/`ClosureTemplate` the existing frame and closure descriptor
cells are the executable truth and `RoutineDescriptor` is derived from them by one function
(`describe(frameDescriptor) -> RoutineDescriptor`) or holds a reference to them, with a verifier
that rejects a published module whose descriptor and frame cells disagree. Add `callMode`,
`inputSources`, and per-port kind to `FormalParameter`/`CaptureSlot`, or state they live in the VQL
extension payload and the verifier checks them.

### 10. (§11.1, line 1531) VQL `def` export has no valid convention for most defs

Full title: VQL `def` exports (§11.1 lines 1531-1543; §9.2) have no valid call convention for
non-eligible or capturing defs.

**Problem:** §11.1 exports "selected named `def`s as `Routine` symbols" and keeps a
non-frame-eligible definition "inline under the existing compiler rules". VQL definitions are source
AST (`DefDeclaration`), re-lowered at each call site, and their free names are "captured from each
call site's current scope". A def that is not frame-eligible has no frame entry to call, and
`InlineTemplate` (§9.2, lines 1336-1353) forbids guards, choice, suspension, and non-static control
flow, which excludes most VQL defs (stream iteration, guarded writes). A frame-eligible def with
free captures cannot be called from another module either, because its captures are resolved from
the importer's scope.

**Evidence:** `X/vql/compiler.hpp:999`
(`std::unordered_map<std::string, DefDeclaration> definitions_`);
`X/vql/frame_eligibility.hpp:33-70` (`reusableDefinitions`, `freeCaptureNames` "from each call
site's current scope", `refusalReasons`); `X/vql/compile_call.cpp:235-236, 464-465, 1549`.

**Fix:** In §11.1 state: an exported VQL `def` must be frame-eligible and closed (empty
`freeCaptureNames`); otherwise export refuses by name with the eligibility `refusalReasons` string,
and the def is reachable only from the module that declares it. The export's `RoutineDescriptor` is
built from the eligibility analysis result, and OAF-15 gets a test per refusal. Delete the sentence
that exports inline defs, or define a source-level (`vql.def-source`) payload that re-lowers them
and say that this reintroduces source distribution.

### 11. (§6.4, line 432) In-tree native stdlib routines have no symbol kind

Full title: The in-tree native stdlib routines have no symbol kind (§6.4 lines 421-436; §10.4 lines
1487-1510; §13.1 line 1923).

**Problem:** Standard modules are not all graphs. `VortexStdLib` mints 21 `RoutineKind` native
routines (`std:array`, `std:zigzag`, `std:nav`, `std:gc`, `std:goal`, and `Acknowledge` for UI and
bridge) and `call()` runs them in a C++ switch, while 88 other symbols are graph ops bound through
the private `routineBindings_` map. The design's only native kind is `Native` ("Target/ABI/ownership
descriptor; trusted-only, disabled by default"), which cannot describe these in-process routines,
and `allowNativeModules` defaults to false, so the standard library would not load.
`routineBindings_` (an `unordered_map<CellRef, RoutineBinding>`) is called a "private C++ map" to
replace, but the replacement (`RoutineDescriptor` plus "host binding registry") is not defined for
routines whose inputs are bound by `writeValue` to slot cells.

**Evidence:** `X/vortex/vortex_stdlib.hpp:91-130` (`RoutineKind`, `kRoutineTable`), `:655-660`
(`RoutineBinding`, `routineBindings_`, `routineKinds_`), `X/vortex/vortex_stdlib.cpp:611-860`
(`call` switch), 16 `mintRoutine(` calls, 88 `routineBindings_[` assignments.

**Fix:** Add a symbol convention `HostRoutine` (trusted, in-process, registered by the stdlib
installer under the module identity, never loadable from a package) distinct from `Native`, and say
that the stdlib installer, which is part of the runtime, registers them. State what `ModuleId`
covers for them (the routine kind id and its label table version). Say whether `call()` survives
(OAF-8 and P1).

### 12. (§7.13, line 1120) The VM has no service table; the clock is read directly

Full title: §7.13 lines 1117-1121 and §7.10 lines 1039-1044 assume a VM service table that does not
exist.

**Problem:** "An opcode that needs a service reads it from the VM's installed service table; it does
not search a global registry" reads as if the table exists. `VortexVM` has no service or executor
concept at this head. `CurrentTimestamp` (ordinal 80) reads `std::chrono::system_clock` directly, so
a `vortex.clock` service and "replay-grade execution with injected time" need a VM change to an
existing opcode. The contract executor is also not a service today (`vortex_contracts.cpp` includes
the VQL headers directly).

**Evidence:** `grep -in "service\|executor" X/vortex/vortex_vm.hpp` returns nothing;
`X/vortex/vortex_string.cpp:273` (`std::chrono::system_clock::now()`);
`X/vortex/vortex_contracts.cpp: 8-9`.

**Fix:** Add P5: a `ServiceTable` member on `VortexVM` set by the host/runtime, `CurrentTimestamp`
reads `vortex.clock` through it and fails by name with no clock installed in replay mode, and the
contract executor seam (OAF-4) is the first user. State in §7.13 that the table is new, and which
opcodes consult it. Fallback: replay-grade mode refuses any module containing opcode 80 until P5
lands.

### 13. (§6.1, line 252) `ModuleId` closure digest is undefined for cell graphs

Full title: The `ModuleId` code-closure digest (§6.1 lines 246-258; §6.6 lines 476-495) is not
defined for cell graphs.

**Problem:** "Equal canonical bytes produce equal ids; different code/dependency bytes do not alias"
(line 1236) needs a deterministic canonical encoding of a graph of cells, links, and reference cells
that is independent of cell numbering, creation order, and `d.stdlib` order. The text lists what is
covered ("opcode ordinals, reference roles, descriptors, constants, dimension names, and frontend
payloads") but not the traversal, node numbering, or cycle handling. The only canonical graph form
in the tree is the mesh artifact: a closed, pure instruction program numbered by entry-first order,
with exactly four fields. Export numbering is by arena cell order. Also, constants and names are
primedia text (cell content is in the author's permascroll); an offline `store/` package cannot
recompute the digest without it, and the library importer already notes that a library read without
the author's permascroll "has no names to read".

**Evidence:** `X/vortex/mesh_evaluator.hpp:62-73` (`VortexProgram`, `sealVortexProgram`),
`X/vortex/mesh_evaluator.cpp:325-345`; `X/vortex/program_export.cpp:~270-330` (instruction walk in
cell order); `X/vortex/vortex_stdlib.cpp:3639-3643`.

**Fix:** Specify the closure digest as: `sealVortexProgram`'s canonical program form for each
executable graph (reuse, do not rewrite), plus a canonical record encoding for descriptors keyed by
`(export key, role)`, with explicit rules for loops (node ids by deterministic traversal from the
export's entry in rank order) and for text constants (digest of the bytes, which requires the
content source). Say that `Verify` needs the content source and which `FaultCode` is returned when
it is absent.

### 14. (§6.8, line 523) Module closure in a mesh artifact needs a wire change

Full title: A mesh artifact "carrying the exact module closure" (§6.8 lines 521-543; §14 lines 1987,
2058-2076) requires a wire change the design declines.

**Problem:** §6.8 says the artifact carries the module closure, yet the same section and OAF-14 say
artifact `version:1` and job wire fields stay unchanged unless "a separate wire change is approved".
The v1 artifact is a four-key bencode dictionary (`cells`, `instructions`, `entry`, `outputs`)
inside a four-key envelope, with no module, dependency, service, or identity fields, and the decoder
refuses any other key count. Closure installation, `ModuleId` verification, service requirements,
and dedup by stable request ids cannot be expressed in it, so OAF-14's required behavior cannot ship
under the "unchanged" constraint.

**Evidence:** `X/vortex/mesh_evaluator.cpp:116-119` (`dictionary()` requires an exact size),
`:325-345` (`"xanadu-vortex-instructions"`, `version == 1`, `dictionary(value, 4)`), `:860`;
`X/vortex/mesh_evaluator.hpp:62-73`.

**Fix:** Decide now: either the closure rides a new artifact kind (`xanadu-vortex-module`, version
1\) that wraps one or more v1 instruction artifacts plus the manifest, leaving v1 untouched and
decodable (P8), or the v1 artifact gains fields and is bumped to 2 with the old reader deleted
(owner ruling). Fix §6.8 and OAF-14 to say which, and list the decoder and sealer changes in the
register.

### 15. (§6.2, line 385) Minting `d.module.*` at install is unsafe under marks

Full title: Minting `d.module.*` dimensions at module install (§6.2 lines 385-387) is unsafe under
marks and unfiled.

**Problem:** Line 385 says the dimensions "are resolved/minted by the module subsystem through
`findOrMintDimension`". Two existing constraints are missed. First, a dimension minted under a live
mark is un-named by `release()`; the frame subsystem avoids this by minting its dimensions when the
engine is made (`ensureFrameDimensions`), and VAgent genesis refuses to mint an unfiled dimension
under marks. A module published from inside a program area (VQL session generation, §13.2) would
lose its dimension cells at the next release. Second, `VortexCore::mintDimension` links onto the
`d.dims` rank and does not register in the arena's dimension map, and the lineage filing sweep
enumerates the fixed vocabulary plus `arena.dimensions()` (never the `d.dims` rank), so `d.module.*`
is not filed and a resumed lineage fork gets arena-side twins.

**Evidence:** `X/vortex/vortex_vm.hpp:117-124` and `X/vortex/vortex_frames.cpp:194-198`
(`ensureFrameDimensions` and its rationale); `X/vagent/genesis.cpp:41-58` ("cannot be minted under
live marks"); `X/vortex/vortex_core.cpp:131-143, 192-195`; `X/vagent/lineage.hpp:227` and
`X/vagent/lineage.cpp:135-` (`dimensionVocabulary`), `X/vagent/lineage.hpp:45-58`
(`kGenesisDimensionNames`).

**Fix:** In §6.2 add: "`d.module.*` are minted by `ensureModuleDimensions(core)` when a context's
module runtime is created, with no mark outstanding; publication and instantiation refuse
`InvalidState` while a mark is outstanding. The `d.module.*` names are added to the lineage filing
vocabulary." Register P12.

## MINOR

### 1. (§6.2, line 370) `ModuleId` bytes as cell content

There is no bytes `ValueKind` (`X/ops.hpp:154-163`) and `CellValue` has no bytes alternative. Store
the digest as 64 lowercase hex text, as the mesh already does (`xanadu::sha256Hex`,
`X/vortex/mesh_evaluator.cpp:337`; `X/vortex/spool_mesh.hpp:81-91`), and say so.

### 2. (§7.3, line 753) "runtime-object markers" are not a `CellValue` alternative

They are text-tagged roots classified through `classifyRuntimeObjectRoot` and the
`runtimeObjectClaim` dimension (`X/zigzag/query_scalar.hpp:36-62`). Reword to "rejects
runtime-object roots (cells with the `runtimeObjectClaim` link)".

### 3. (§12.1, line 1756) New names used for existing opcodes without saying so

`ScalarToText (64)` and `BoxScalar (66)` are today `VqlString` and `VqlBoxScalar`
(`X/vortex/opcode_kind.hpp:97, 99`; `opcode_table.hpp:1107-1135`). The rename belongs to OAF-1; add
"(renamed by OAF-1)" so OAF-12's dependency on OAF-1 is visible in the text.

### 4. (§12.5, lines 1903-1905) The list of hand-built emitters is incomplete

Production emitters also use the two opcodes: `X/vql/compiler.cpp:1280` (`#VQL_COMPARE_PAIR`),
`:1398`, and `X/vql/compile_shape_predicate.cpp:440`. Tests that name them also include
`tests/xuzz/opcode_tables_agree_test.cpp:172, 586`, `vql_stream_comparison_vm_test.cpp:149-161`,
`vql_additive_vm_test.cpp:83, 513, 579`, and `vql_return_value_frames_test.cpp:285, 411`.

### 5. (§13.1, line 1924) `VortexStdLib::call` uses empty-vector failure and throws

It returns `{}` for a missing op, a failed run, or an unbound routine, and throws
`std::invalid_argument` for live guards or frames (`X/vortex/vortex_stdlib.cpp:601-616, 829-851`).
The "host convenience over `Runtime::resolve`/`Context::invoke`" must return `std::expected` (house
rule 3) and must not throw across the exception-free ABI boundary (§7.1, line 562).

### 6. (§14, line 1992) OAF-9's format bump is conditional on an undefined diff

"Ops format 8 to 9 unless a concrete diff proves unchanged" leaves a format decision open. If it
bumps, `segmented_ops_spool.hpp:85-97` needs the version-9 history entry and the refusal test beside
`segmented_ops_spool.cpp:75-78`. Say which dimension or record changes make it necessary, or defer
the bump to the card that has the diff.

### 7. (§13.1, lines 1918-1927) Migration table understates the test and caller surface

`VortexStdLib::resolve/has/call` have about 144 call sites in `tests/` and five in
`X/vortex/vortex_host.cpp` (`:158, 164, 508-509, 622`), including the keymap action routing
(`registerActionRoutine`). Add a line to the table for the "module/symbol" string API's consumers so
OAF-8 and OAF-11 are scoped to delete or keep it.

VERDICT: NOT CONVERGED
