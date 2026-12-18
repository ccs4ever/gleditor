# Round 4 critique: Codebase Expert (vortex-module-abi.md)

Paths below are relative to the repo root. Source paths under `apps/common/xanadu/` are abbreviated
`X/` (so `X/vortex/vortex_vm.cpp` is `apps/common/xanadu/vortex/vortex_vm.cpp`), `V/` is
`X/vortex/`, and `Z/` is `X/zigzag/`. Document line numbers refer to revision 4 of
`design/vortex-module-abi.md` as it stands in the working tree. The tree is unchanged since round 3
(`HEAD` is `18b601d9`, and `git status` shows only the design document and the review directory), so
every round-3 `file:line` citation still holds. Nothing was built or run. Where I say "counted", I
ran `grep`, or I recounted the document's listing by hand.

Tally: 0 BLOCKING, 2 MAJOR, 5 MINOR.

## Status of previous BLOCKING/MAJOR findings

- R3.M1 (the closure walk never says what the module cell is): RESOLVED. §6.4 now makes `M` the
  anchor, copies the header (path, id, version, origin) and never hashes it, and reads the manifest
  chains straight from their cells. The two stop rules agree with the code. `promote` drops any link
  whose far end is not in its `real` map (`Z/arena_manifold.cpp:3737-3740`), so the `d.stdlib`
  neighbours that `followEdge` rejects write nothing. `home` is mapped only as the target of a
  reference cell (`standsForSourceHome`, `:3228-3230`, `:3243-3249`, `:3462-3466`), which is what
  §6.9 step 4 says.
- R3.M2 (the reclaim policy cannot run as specified): PARTLY. The cursor pool is spawned at
  `createContext` below every mark, and PR-20 is added. Both halves of the register entry are still
  wrong for a `Commit` call; see MAJOR 1. The pool rule itself is sound.
- R3.M3 (`Usage` "adds no counter"): RESOLVED. §7.8 samples `Usage` before the unwind, deletes
  `maxActivationDepth`, and PR-13 adds `ExecutionResult::steps`. The loop counter `i` and
  `cycleSurcharge_` are in scope at every return of `run` (`V/vortex_vm.cpp:5658-5754`). One edge
  case for `pull` is MINOR 3.
- R3.M4 (the install helper adds VQL includes to core files, and the test count is of the wrong
  set): PARTLY. The layering and the counts are fixed (see the PR-4 audit). The injection stops at
  the three mesh files: a `Context` that `Runtime::createContext` makes has no install hook, so the
  `vql.contract-executor` service cannot be provided to it. See MAJOR 2.

Round-3 MINOR findings: m1 (PR-13 goal drivers) RESOLVED, since PR-13 no longer types them; m2
(`d.module.mode`) RESOLVED, since the list counts 24 table names and 9 of §9.1, which is 33; m3
(`Call` and `Choice` wording) RESOLVED in §9.2; m4 (`setCellCeiling`, fallback) RESOLVED, since the
setter is renamed, 14 uses in five files, and the fallback now applies only to a context no actor
owns; m5 (`HostRoutine` switch) RESOLVED in §7.6 "Entry".

## Proposal Register re-audit

| Entry | Verdict                           | Evidence                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                |
| ----- | --------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| PR-3  | Accurate                          | `Cut` takes barrier 0 when it has no input (`V/vortex_vm.cpp:4637-4643`). `cut()` pops to the barrier (`:2197-2240`). Its other production callers are `vm_.cut(base)` in `goalBoundedFirst` (`V/vortex_stdlib.cpp:2522`), `clearChoicePoints` (`V/vortex_vm.cpp:2292`), and `SolutionDriver` (`V/logic_compile_core.cpp:907,980`), all outside an ABI call, where the floor is restored to zero. The fallback's two emitters are real: VQL `depthOffset` is an `Add` of a depth cell (`X/vql/compile_contract.cpp:477-485`) and Prolog `afterChoice` is an `Add` of `ChoiceDepth` and 1 (`V/logic_compile_core.cpp:603-619`). Vicon `until` has a `Cut` with no input (`X/vicon/compiler.cpp:767` region); VAgent's `cut(depth, ...)` binds one (`X/vagent/compiler.cpp:1225-1229`).                                                                                                                                                                                                                                                                                                                                                   |
| PR-4  | Accurate, but see MAJOR 2         | Creation sites: `V/mesh_actor.cpp:190,323`, `V/spool_mesh.cpp:113`, `V/or_parallel.cpp:412`, `V/vortex_host.cpp:150`, `X/vagent/lineage.cpp:257`, `X/quoted_structure.cpp:358`, `apps/vagent/main.cpp:135`, `apps/vquery/main.cpp:431,717`, `apps/vqueryc/main.cpp:120`, `V/mesh_evaluator.cpp:883` all read as cited. `mesh_actor`, `spool_mesh`, `or_parallel`, and `worker_context.hpp` include no `vql/` header today; `vortex_host.hpp`, `mesh_evaluator.cpp`, and `quoted_structure.cpp` do. The two `VQLCompiler` constructors are `(core, vm)` and `(coordinator, vm)`; only the second touches the VM (`X/vql/compiler.cpp:155-165`), so installing the executor in both is new behavior inside PR-4's file list. Counted: 13 test files name `WorkerContext` on 90 lines; 9 name a contract opcode; 11 call `setContractCoordinator`; the union is 17; 67 use `VQLCompiler` and all 67 name `VortexVM`. The listed no-contract VMs are at the cited lines (`apps/vpl/main.cpp:383`, `apps/vplc/main.cpp:124`, `X/vlace/lower_io.cpp:330`, `X/vlace/run_vm.cpp:223`, `X/vicon/compiler.hpp:179`, `X/vprolog/compiler.hpp:76`). |
| PR-7  | Accurate; type unstated (MINOR 1) | The walk, the relocation branch, and the checks are at `Z/arena_manifold.cpp:3169-3208`, `:3180-3187`, and `:3236-3246`. `ReferenceTargetOutsideWalk` is unreachable today for a vouched target because the branch adds it unconditionally, and it becomes reachable under the proposed predicate. Dimension cells are discovered outside the predicate (`:3204`), so \`maxOps =                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        |
| PR-12 | Accurate                          | 33 names counted (24 and 9). The rationale holds: `VortexCore::mintDimension` files a name on the `d.dims` rank (`V/vortex_core.cpp:131-143`), while `dimensionVocabulary` unions the fixed lists with `arena.dimensions()` (`X/vagent/lineage.cpp:135-155`), and `d.vortex.frame` is in neither list (`V/vortex_frames.cpp:24-25`, `X/vagent/lineage.hpp:45-70`).                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                      |
| PR-13 | Accurate                          | `FaultKind` and `ContractViolationKind` sit together at `V/vortex_core.hpp:247-266` with no dependency but `<cstdint>`. `ExecutionResult` is an aggregate built with designated initializers, so appending `stopped` and `steps` is safe. The stop-token exit is at `V/vortex_vm.cpp:5677-5683`; `run` stops on `Halt` without executing it (`:5718-5745`). The 596 count recounts: `vortex_closures.cpp` 166, `vortex_frames.cpp` 79, `vortex_bindings.cpp` 66, `vortex_string.cpp` 27, `vortex_comparison.cpp` 4 match exactly; `vortex_vm.cpp` gives 362 with my wider pattern against the document's 254, so I cannot confirm that one figure.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                      |
| PR-16 | Accurate                          | Recounted from the §12.3 listing. Same-kind path: lines 1 to 12, 26, 27, plus the box is 15. Int64 plus Double: 1 to 15, 20 to 22, 27, plus the box is 20. Double plus Int64: 1 to 18, 23 to 25, 27, plus the box is 23. Refused: 19 steps. Cells: 28 instruction cells (27 and the box), 18 private slots (4 operand/kind slots, 7 tests, 4 branch tests, `cd`, `cd2`, `out`), 5 constants, 1 result, which is 52; `floor(512/52)` is 9 and `floor(512/28)` is 18. With shared constants, 47 cells per add plus 5 once gives 10. The gate arithmetic holds. These are counts, not measurements.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        |
| PR-19 | Accurate; two small gaps          | `allocationLimit()` already exists (`Z/arena_manifold.hpp:741`), so the context can save the owner's ceiling. The throw is at `Z/arena_manifold.cpp:2052-2055`. The one test matches the message substring `"cannot allocate beyond"` (`tests/xuzz/arena_federation_test.cpp:1266`), so PR-19 must keep that text; it does not say so (MINOR 4). `intern` already throws `BudgetExhausted` for scratch (`:2036-2038`).                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  |
| PR-20 | Defective as written              | MAJOR 1.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                |

## BLOCKING

None.

## MAJOR

### 1. (§7.5 line 1298, PR-20) A call's results outlive the PR-20 scrub

Full title: PR-20 erases VM-table entries by key only, but a committed call leaves entries whose key
is a module slot below the floor and whose value is a cell above it, and the same slot writes make
`reclaim` refuse, so the "10,000 invokes within the reclaim setting" row cannot pass.

**Problem:** PR-20's `forgetCellsFrom(dense)` "erases every entry keyed at or above `dense`", and
§7.5 argues that "an entry above the floor belongs to a dead call". That covers keys. It misses two
effects of a `Commit` end, which `cut`s the call's choice points and so keeps every write.

First, the VM's cell-keyed tables hold cell numbers as values. `CellReferenceMap` is
`unordered_map<CellRef, optional<CellRef>>` (`V/vortex_vm.hpp:323`), `StreamMap` maps a cell to a
vector of cells (`:400-401`), and the iterator states hold cells. A call writes
`cellReferences_[slot] = target` for each output slot it fills (`V/vortex_vm.cpp:725-782`), and a
`GraphEntry` leaves `streams_[slot]` holding the result cells. The slot belongs to the module's
program, which lies below `pinned`. The target was minted by the call, which lies above it. A
rollback restores these maps from the `ChoicePoint` snapshot (`V/vortex_vm.cpp:2162-2180`); a commit
does not. So after the next collection the key (below the floor) is never erased, and its value
names a collected or renumbered cell. `resultCell(slot)` returns that value
(`V/vortex_vm.cpp:609-617`). This is the aliasing PR-20 exists to prevent, and the arena's own
contract says the caller rewrites what it keyed by number (`Z/arena_manifold.hpp:1185`).

Second, the same write puts the reference in the arena. `writeCellReferences` ends with
`core_.writeValue(slot, ..., CellValue{CellReference{*target}})`, and `writeValue` stores a
reference as an `OpHandle` value on the slot cell (`V/vortex_core.cpp:338-346`). `reclaim` treats
such a value as a link: a cell below the floor whose `OpHandle` value names a cell at or above it
refuses the whole collection with `LinkedFromOlderCell` (`Z/arena_manifold.cpp:2947-2967`). §7.5
answers a refusal with "raise `pinned` to one past it and retry once". Here that pins every cell
below the call's result, which is all the call's garbage, on every call that returns a reference
through a module slot. Cells then grow without bound, and the §16.1 row "a context that publishes
once and then makes 10,000 successful `invoke` calls leaves `cellCount()` within the reclaim
setting, and `reclaim` succeeds at least once" fails for any such callee. A `Rollback` end avoids
both effects; a `Commit` end is the default in §7.5.

**Evidence:** `V/vortex_vm.hpp:323,400-401`; `V/vortex_vm.cpp:609-617,725-782,2162-2180`;
`V/vortex_core.cpp:338-346`; `Z/arena_manifold.cpp:2947-2967`; `Z/arena_manifold.hpp:1185`;
`design/vortex-module-abi.md:1288-1310`, `:3011` (§16.1 "Cost of calls").

**Fix:** Replace the PR-20 paragraph with two functions and one rule.

> PR-20 adds `VortexVM::forgetCellsFrom(dense)` and `VortexVM::releaseResults(slots)`.
> `forgetCellsFrom` erases every entry of the cell-keyed tables whose key **or any cell it holds as
> a value** is at or above `dense`, and then calls `pruneResumeState()`. `releaseResults` takes the
> output slots of the entry the call used (the descriptor's output wings, or `resultSlots`), erases
> their entries in `cellReferences_`, `streams_`, and `iterators_`, and writes each slot's value
> empty (`setValueBits(None, 0)`). The context calls `releaseResults` at the end of every call,
> after it has copied the results into `OwnedValue`s and registry handles and before it drops the
> call's entry, whether the end is `Commit` or `Rollback`. It calls `forgetCellsFrom` as before.

Then no cell below the floor names a cell above it after a call, `reclaim` is not refused by a
module slot, and the table scrub is complete. State the price (O(outputs) per call, plus PR-20's
existing pass), and add a §16.1 row: "commit a call that writes a reference into a module output
slot, collect, call again: the second call reads its own value and `reclaim` is not declined".
Fallback if PR-20 is declined: the context never collects in place after a `Commit` call (U-Q16),
and every call that does not need its writes ends with `Rollback`. For the §9 question of a
registry-held cell with a VM-table entry: `adopt` can only name a cell the context itself minted (no
other arena reaches a context, see MAJOR 2), so say that `adopt` of a cell that is a key of a VM
table raises `pinned` to one past it, and a collection never renumbers a cell the tables key.

### 2. (§7.2 line 925, §7.9 line 1701) No seam reaches a context's VM or arena

Full title: `Runtime::createContext` builds its own arena over a base and gives no hook, so
`vql.contract-executor` cannot be installed on it and `ModuleBuilder::finish`, `adopt`, and
`expandTemplate` have no stated path from a compiler's cells into it.

**Problem:** §7.2 declares `struct ContextOptions { const ContextBase *base; }` and
`createContext(const ContextOptions &)`, and §7.10 says a context is a `WorkerContext`. A
`WorkerContext` constructs its own `ArenaManifold`, `VortexCore`, `VortexVM`, and `VortexStdLib`
over a base and is non-movable (`V/worker_context.hpp:59-68`). `module_abi.hpp` names no `VortexVM`
(§7.1), so a consumer cannot reach the VM. Two requirements then have no mechanism.

(a) Services. §7.9 says "every VM that can run a VQL program must have [the contract executor]
installed", §8.1 item 5 obliges the frontend to "install the executors and services a module's
service records name on every local ... context before running it", and §11.1 says `VQLCompiler` and
`VQLEngine` install it "on local, mesh, parallel, and worker contexts". §7.9 gives an injection
(`VmSetup`) to the three mesh files and to composition roots that build their own VM. A context made
by `Runtime::createContext` has neither: `ContextOptions` has no setup field, and nothing tells the
runtime which service ids are installed, so `MissingService` cannot be decided either. With PR-4 a
VM without an executor refuses `MatchContract` by name, so every VQL export that uses a contract
fails through the ABI.

(b) Compiler cells. §7.1 says "a compiler holds cells in its own in-process `VortexCore`",
`ModuleBuilder::addDefinition` takes the compiler's `CellRef`, and `finish(Context &)` "builds the
cells in `context`'s own arena". `adopt` is for "a cell that already exists in `context`'s arena",
and `expandTemplate` speaks of "the VQL engine holds the compiler's graph and the session in one
arena". A compiler's `VortexCore` and a `Context`'s arena are two arenas, and the tree has no
arena-to-arena copy: `promote` writes only to a `Store`, and `ArenaManifold` has no import entry
(grep of `Z/arena_manifold.hpp` finds none). The one store-to-arena importer is
`VortexStdLib::importModuleFromStore` (`V/vortex_stdlib.cpp:3600-3700`), which PR-7 and PR-10
migrate for `verifyAndLink`. So the package route has a primitive and the in-process route
(`finish`, the VQL session export of §11.1, OAF-15) has none.

**Evidence:** `V/worker_context.hpp:59-68`;
`design/vortex-module-abi.md:828,840,846,873-875, 918-925,1701-1745,1894`;
`grep -n 'VmSetup\|ContextOptions' design/vortex-module-abi.md` finds `VmSetup` only at the mesh
files (line 1725) and `ContextOptions` only at its declaration; `V/vortex_stdlib.cpp:3600-3700`;
`X/vql/compiler.cpp:155-165`.

**Fix:** One change to `ContextBase`, which already lives in `module_builder.hpp` and so may name VM
types, and one sentence for `finish`.

> `ContextBase` (producer header) gains `std::function<void(zigzag::vortex::VortexVM &)> setup` and
> `std::vector<ServiceId> services`. `Runtime::createContext` calls `setup` on the new VM before the
> cursor pool is spawned and records `services` as the ids the context provides; `verifyAndLink` and
> `instantiate` refuse `MissingService` for a service record not in that list. The VQL composition
> root passes the helper of §7.9 as `setup` and `vql.contract-executor` in `services`.
> `module_abi.hpp` still names no VM type.
>
> `ModuleBuilder::finish(Context &, ...)` has one path: it serializes the builder's cells through
> `promote` (declared roots, PR-7) into a scratch `Store` and imports that store by the one
> store-to-arena importer of §6.9. A frontend whose compiler already shares the context's arena has
> no builder step and calls `adopt`.

Price the scratch store in OAF-11's benchmark (one promote and one import per export). If the owner
prefers compiling in place, the alternative is a producer-header factory
`createContext(VortexCore &, VortexVM &)` over an existing engine, which makes the cursor pool and
the §7.5 floor start above the engine's existing cells; that is a larger change and needs its own
entry.

## MINOR

1. PR-7's `followEdge` type is still unspecified. Say it is a borrowed
   `gleditor::cpp26::optional<function_ref<...>>` over `(from, optional dimension, direction, to)`,
   as `commitShadowed` is (`Z/arena_manifold.hpp:394-396`), with the dimension absent for the
   relocation call. That call also covers marker handles (`xanadu::isCellRelocationHandle`,
   `Z/arena_manifold.cpp:3146-3151`), not only vouched ones, so say "relocated handle" in §6.9 and
   PR-7.
1. §7.5 line 1272 says the pool "lies below every mark and every generation". The 18 installer
   modules are built by `VortexStdLib::bootstrap()` before `createContext` can spawn the pool, so
   the pool is above them. With no published generation, "one past the newest live generation" is
   below the pool, and the first collection is refused until the retry rule raises `pinned`. Say
   `pinned = max(pool top, newest generation top)`.
1. §7.8 `Usage::cells` and `scratchBytes` are "the value at return minus the value at entry". For a
   `pull`, the resume `backtrack`s first and truncates the previous item's cells
   (`V/vortex_vm.cpp:2153-2180`), so the difference can be negative and wraps in `std::uint32_t`.
   Sample the entry values after that backtrack, and arm the pull's cell ceiling from the same
   count.
1. PR-19 says `BudgetExhausted` makes "the fault `Budget` with `BudgetDetail{Cells}`". The class
   carries only a message (`Z/budget_exhausted.hpp:17-19`), so the throw types the kind and not the
   dimension. §16.1 asks for `BudgetDetail{Cells}`; say the context derives the dimension from the
   counters it samples before the unwind (cells at the armed ceiling, `workRemaining()` zero, steps
   at the cycle budget, `activationDepth` at the limit) and leaves `nullopt` otherwise. Also say the
   new throw keeps the text "cannot allocate beyond", which the one test matches.
1. §7.9 says the install helper is "never" called from a `V/` file, but `V/vortex_host.cpp:150` and
   `V/mesh_evaluator.cpp:883` are `V/` files, and they move under OAF-7 and OAF-6, which are ordered
   after OAF-4. Both already include `vql/`, so no edge is added; say "no new `vql/` include in a
   `V/` file".

VERDICT: NOT CONVERGED
