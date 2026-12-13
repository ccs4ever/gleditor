# Round 3 disposition: vortex-module-abi.md

Lead editor's ruling on the six round-3 critiques (`r3-writer.md`, `r3-vortex.md`, `r3-codebase.md`,
`r3-architect.md`, `r3-ergo.md`, `r3-zigzag.md`). The revised document is revision 4 of
`design/vortex-module-abi.md`, dated 2026-12-12. Paths are relative to the repo root. `X/` is
`apps/common/xanadu/`, `V/` is `X/vortex/`, `Z/` is `X/zigzag/`. Section numbers (`§`) refer to the
revised document. Register entries are `PR-n`.

Finding IDs use the number each critic printed, with the severity letter in front. Writer restarts
its numbering inside each severity (`writer-M1`, `writer-m1`); codebase does the same. Vortex prints
MAJOR 1 to 6 and MINOR 7 to 11, architect MAJOR 1 to 4 and MINOR 5 to 9, ergo MAJOR 1 to 6 and MINOR
7 to 11, zigzag MAJOR 1 to 4 and MINOR 5 to 8. A merged item is `F<n>`. Open question IDs are
`U-Q<k>`.

## 1. Tally

| Critic    | BLOCKING |  MAJOR |  MINOR | Findings |
| --------- | -------: | -----: | -----: | -------: |
| writer    |        0 |      2 |      5 |        7 |
| vortex    |        0 |      6 |      5 |       11 |
| codebase  |        0 |      4 |      5 |        9 |
| architect |        0 |      4 |      5 |        9 |
| ergo      |        0 |      6 |      5 |       11 |
| zigzag    |        0 |      4 |      4 |        8 |
| **Total** |    **0** | **26** | **29** |   **55** |

| Disposition | Findings | Merged items | Notes                                                                         |
| ----------- | -------: | -----------: | ----------------------------------------------------------------------------- |
| Accepted    |       55 |           36 | 21 BLOCKING and MAJOR items, 15 MINOR items. Six carry a refused sub-ask (§6) |
| Deferred    |        0 |            0 | No new open question. `U-Q1` and `U-Q16` are restated with new defaults (§5)  |
| Refused     |        0 |            0 | No finding is wholly refused. Six sub-asks are refused with evidence (§6)     |

The 55 findings merge into 36 items. Every MAJOR finding was verified at its `file:line` in the
current tree (§2). The orchestrator's rulings were applied. Four of their premises are only partly
supported by the code, and each is recorded in §2.2. One revision-3 acceptance (`E21`, now `F20`) is
reversed on the owner ruling's choice and says so.

## 2. Verification against the current tree

### 2.1 What was checked

Every cited `file:line` of a MAJOR finding was opened. All 26 hold, with the corrections noted. The
checks that decided a ruling:

| Claim                                                                                                                                                       | Evidence read                                                                                                                                                                                                                | Result                                                                |
| ----------------------------------------------------------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | --------------------------------------------------------------------- |
| `spawnCursor` mints a cursor, an optional name cell, and a link onto the tail of `home +d.cursors` (vortex-M1)                                              | `V/vortex_vm.cpp:666-680`; `Z/cell_views.hpp:258-262`; `writeCursorCell` writes whatever cell holds the number if the arena `contains` it, `:658-664`                                                                        | Confirmed                                                             |
| A truncating `release` truncates cells above the mark and starts a later epoch (vortex-M1)                                                                  | `Z/arena_manifold.cpp:2780-2830` (`slots_.resize`, epoch runs)                                                                                                                                                               | Confirmed                                                             |
| `reclaim` refuses when a below-floor cell links into movable cells, and VQL answers by pinning (architect-M1)                                               | `Z/arena_manifold.cpp:2947-2967`; `X/vql/reclaim.cpp:251` (`pinEverything()` on any refusal but `MarksOutstanding`)                                                                                                          | Confirmed                                                             |
| `reclaim` renumbers; `pruneAssemblyState` drops only keys the arena no longer holds (codebase-M2)                                                           | `V/vortex_vm.cpp:531-556`; tables at `V/vortex_vm.hpp:455-480,1015-1026`; `ChoicePoint` holds neither `opcodeMap_` nor `cursorPC_`, `:1055-1075`                                                                             | Confirmed. `pruneAssemblyState` is enough after a truncating end only |
| `backtrack` stops at a different cursor's choice point and pops then releases the mark (vortex-M2)                                                          | `V/vortex_vm.cpp:2153-2166`; goal drivers push one sentinel per activation, `V/vortex_stdlib.cpp:2467,2515,2542`                                                                                                             | Confirmed. The scope's choice point is consumed by a landing `Fail`   |
| Fuel only decreases, the cell ceiling is absolute, and the root settings were armed once (vortex-M3, architect-M3)                                          | `Z/arena_manifold.hpp:707-735` (`setExecutionLimits`, `consumeWork`); `Z/arena_manifold.cpp:2036-2052`; `V/mesh_actor.cpp:196-204` (the same setter applied once at spawn)                                                   | Confirmed                                                             |
| The cell ceiling throws a plain `std::runtime_error`, which `step` types as nothing (vortex-M4)                                                             | `Z/arena_manifold.cpp:2051-2056`; `V/vortex_core.hpp:277-282` (`faultOf`); `V/vortex_vm.cpp:4685-4691`; `Z/budget_exhausted.hpp:17`; the one test matches the message substring, `tests/xuzz/arena_federation_test.cpp:1266` | Confirmed                                                             |
| `ExecutionResult` has no step count and `run` meters through a private `cycleRoom_` (codebase-M3)                                                           | `V/vortex_core.hpp:283-336`; `V/vortex_vm.cpp:5658-5754`                                                                                                                                                                     | Confirmed                                                             |
| `run` stops on a `Halt` without executing it, so the pc names the `Halt` (ergo-M3)                                                                          | `V/vortex_vm.cpp:5718-5745`                                                                                                                                                                                                  | Confirmed                                                             |
| Every VQL frame has a `Stream` result port, and a lambda compiles its frame through the same function (ergo-M3, writer-M2)                                  | `X/vql/compile_call.cpp:1558,1659-1660,2332`; the closure descriptor wraps that frame, `:2383`                                                                                                                               | Confirmed. This resolves the ergo critic's unverified lambda claim    |
| A defaulted VQL parameter adds a `Cell` presence port after its `Stream` port, and a closure binds it as `AppliedPresence` (ergo-M4)                        | `X/vql/compile_call.cpp:1690-1694,2368`; call sites emit `Bool` constants, `:1484-1488`                                                                                                                                      | Confirmed                                                             |
| A compiled VQL main reports through `resultSlots`, and each slot is a stream of cells (ergo-m10)                                                            | `X/vql/compiler.cpp:328-353`; `X/vql/execution.cpp:518-521`; `V/vortex_streams.cpp:62-71` (`resultCells(slot)` reads a stream)                                                                                               | Confirmed. This resolves the unverified output-layout claim           |
| `Jump` takes a control-target cell, so a label after the last instruction has no cell; `Nop` is `meshRunnable` with no operands (ergo-M5)                   | `V/opcode_table.hpp:698-720,750-761`                                                                                                                                                                                         | Confirmed. The trailing `Nop` is the correct fix                      |
| `promote`'s relocation branch adds a vouched handle's target to the walk with no edge check, so `ReferenceTargetOutsideWalk` cannot fire for it (zigzag-M2) | `Z/arena_manifold.cpp:3178-3188`; check at `:3236-3246`                                                                                                                                                                      | Confirmed                                                             |
| Operand wings are `+d.grab` and `+d.step` slot chains of reference cells (zigzag-M3)                                                                        | `V/vortex_core.cpp:538-575` (`wingOf`, `bindInput`); `V/program_export.cpp:268-290`                                                                                                                                          | Confirmed. No `wing` pseudo-edge is needed                            |
| Every record head links back to the module cell by the two-degree rule (zigzag-M1, codebase-M1)                                                             | `V/vortex_core.cpp:198-224` (`getOrCreateModule`, `exportSymbol`); `Z/arena_manifold.hpp:977-980`                                                                                                                            | Confirmed                                                             |
| `mesh_actor`, `spool_mesh`, `or_parallel`, and `worker_context` include nothing from `vql/` today (codebase-M4)                                             | `grep` for `common/xanadu/vql/` over `V/mesh_actor.{hpp,cpp}`, `V/spool_mesh.cpp`, `V/or_parallel.cpp`, `V/worker_context.hpp`: no match                                                                                     | Confirmed. The ruling's premise holds                                 |
| `VQLCompiler`'s coordinator constructor already installs on the VM it is given (codebase-M4)                                                                | `X/vql/compiler.cpp:155-165`; fallback to a local coordinator when none is set, `V/vortex_contracts.cpp:101-102`                                                                                                             | Confirmed; used to size the real test set (§2.2 item 4)               |
| Test sets: 13 files name `WorkerContext`; 9 name `MatchContract` or `RequireContract`; 11 call `setContractCoordinator`                                     | `grep -rl` over `tests/`: 13, 9, 11; the union of the last two is 17; 67 files use `VQLCompiler` and each names `VortexVM`; `setAllocationLimitForTesting` has 14 uses in five test files                                    | Measured                                                              |

### 2.2 Premises that the code supports only in part

1. **Ruling 1: "make reclaim's floor account for pool cursors linked from `home +d.cursors`."**
   Spawning the pool at `createContext` puts every pool cursor below `pinned`, so the pool's own
   links are below the floor. That is the whole answer for the pool. It does not cover a cursor that
   other code spawns later: `spawnCursor` appends to the tail of the same rank, so the last pool
   cursor (below the floor) links up into it, and `reclaim` refuses
   (`Z/arena_manifold.cpp:2947-2967`). `VortexStdLib::call` and the goal drivers each spawn one and
   leave it linked. The document adds the refusal-retry that VQL already uses
   (`X/vql/reclaim.cpp:251`): raise `pinned` past the named cell and retry once. A host that mixes
   its own spawns with ABI calls pins at each; OAF-17 deletes `VortexStdLib::call`.
1. **Ruling 1: "VortexVM::forgetCellsFrom, or an equivalent you verify."** The equivalent exists for
   half the job. `pruneAssemblyState()` is public and erases an entry whose key the arena no longer
   holds, which is exact after a truncating end. After `reclaim` the key is held again by a
   different cell, so it erases nothing and leaves stale entries. PR-20 stays, and covers both
   events with one function.
1. **Ruling 3: "base classification on the descriptor's result kind."** The tree supports it with
   one addition. A GraphEntry's outputs are stream slots (`resultSlots`), so a slot holds several
   cells. The document flattens them into items. The ergo critic asked whether to flatten or refuse;
   flattening is the only form that avoids a nested `StreamHandle`, a second LIFO entry.
1. **Ruling 8: "correct the test-file counts to the real sets."** The critic's figures differ from
   the measured ones in two places: 11 test files call `setContractCoordinator` (not 12; 15 with the
   four non-test files), and all 67 `VQLCompiler` test files name `VortexVM`. The critic's inference
   that these 67 need explicit installs is refused (§6, S5): `VQLCompiler`'s constructors can
   install the executor on the VM they are given, as the coordinator constructor already does.

## 3. Merged items

Every item is Accepted. "Doc" is where the revised document changes; refused sub-asks are in §6.

### 3.1 MAJOR items

| Item | Critic IDs                                  | What changed and where                                                                                                                                                                                                                                                                                                                                                                                                       |
| ---- | ------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| F01  | vortex-M1, architect-M1, codebase-M2 (pool) | §7.5: the pool is spawned at `Runtime::createContext`, before any mark, generation, or import, one cursor per depth with no name (one cell and one link each). A push past it is `Budget{Depth}`. The floor sits above the pool by construction, and a later foreign cursor is handled by the refusal-retry (§2.2 item 1). §2 `createContext`, §7.10 formula and cost, §16.1 "Cost of calls" and "Scopes and streams" rows.  |
| F02  | codebase-M2 (tables), vortex-m10            | **PR-20 (new):** `VortexVM::forgetCellsFrom(dense)`. The context calls it with the entry's start after every truncating end and with the floor before every `reclaim`. Priced as a linear pass over the tables (`opcodeMap_` dominates), with a per-call key list as the stated remedy. §7.5, §14, §14.1.                                                                                                                    |
| F03  | vortex-M3, architect-M3                     | §7.8: the five root keys are per-call allowances. Each call saves the owner's limits, arms fuel, cells (`cellCount() + n`), and scratch to the smaller of request, scope remainder, root, and owner's remainder, and restores at exit. "Never runs unlimited" becomes "never runs a call unlimited". The table, PR-15, PR-19, and the initializer bound (§6.7, one allowance for the closure) say the same.                  |
| F04  | vortex-M4                                   | PR-19 extended: `Z/arena_manifold.cpp:2052` throws `BudgetExhausted` (a `std::runtime_error`, so the one test still passes), the setter is renamed `setCellCeiling`, and the fault is `Budget{Cells}`. Fallback reports `Internal`. §7.8, §16.1 "Budgets".                                                                                                                                                                   |
| F05  | codebase-M3, vortex-m9                      | §7.8: `Usage` is sampled before the unwind, not differenced; `maxActivationDepth` is deleted because no high-water counter exists; PR-13 adds `ExecutionResult::steps` beside `stopped`. §16.1 "Budgets" row.                                                                                                                                                                                                                |
| F06  | architect-M2                                | §6.7: `PublishOptions::replaceExistingPath` builds the new generation unreachable, retires the old one if nothing depends on it, collects, and only then links, so the old generation never sits below a live one. §11.1, §16.1 "Lifecycle", and U-Q16 (now the dependent case only) match.                                                                                                                                  |
| F07  | vortex-M2                                   | §7.5 rule 2: each call pushes its own sentinel; return `cut`s to the call's base, failure unwinds only the call, and the scope's choice point is only the `Rollback` target. §7.6 classification and §7.7 name the call's sentinel. §16.1 row for two calls in one scope.                                                                                                                                                    |
| F08  | ergo-M1, writer-M1                          | §7.5 rules 1 and 3: **ending a scope unwinds everything above it** (streams `Abandon`, nested scopes roll back). `end()` and the destructor are idempotent, so an early return or forward-order destruction poisons nothing, and only a failed unwind step poisons. §1 item 9, §7.2, §8.1, §16.1.                                                                                                                            |
| F09  | ergo-M2, ergo-m9                            | §7.5 rule 4: after `End`, `Failed`, or `Cancelled` the entry stays, `pull` repeats the outcome, `close` is required once; `beginScope` is legal above a stream; a stream `Reference` is valid until the next `pull` or `close` (§7.3, §7.4); `[[nodiscard]]` on the handles that carry a stream (§7.2). §7.7 allows `Commit` for a materialized stream.                                                                      |
| F10  | ergo-M3, writer-M2, ergo-m10, vortex-m8     | §7.6: result kind comes from the descriptor. A callee with a `Stream` result port returns `Yielded`; a VQL def exports as `Generator`, a lambda's call returns `Yielded`; `GraphEntry` is always `Yielded` over flattened `resultSlots`. `ApplyClosure` and any other wing-routine `Halt` are in the classification. §9.1 validity table, §11.1, §16.1.                                                                      |
| F11  | ergo-M4                                     | §7.6 ports: presence flags are not formals and are set when an actual is supplied; an `Absent` actual is no actual for an `Optional` formal and `PresenceMismatch` for a `Required` one; a `StreamHandle` actual refuses; the context port is an empty stream; `Variadic` takes remaining values. §9.1 form A.                                                                                                               |
| F12  | ergo-M5, ergo-m11                           | §12.3: a trailing `Nop` is the join both `Jump`s name. Counts recomputed (§4 below). "Single publication point" is restated as one declared result slot that each non-refusing path writes exactly once (§9.2, §12.3).                                                                                                                                                                                                       |
| F13  | ergo-M6                                     | §7.1, §7.5: `expandTemplate` returns `OpenScope` into its owner's arena while a scope or stream is open, and the `InstanceHandle` parameter is dropped (a `SymbolHandle` names a generation). It is in rule 5's list.                                                                                                                                                                                                        |
| F14  | architect-M4                                | The inline-template machinery (`InlineTemplate`, `Slot`, `expandTemplate`, the §9.2 predicate, PR-16's opcode-table change) is the conditional card **OAF-12b**, funded only if U-Q1 accepts a template. `InlineTemplate` and `Slot` are last in their enums. §1 item 12, §6.6, §7.1, §9.1, §9.2, §12, §14, §14.1, §15, U-Q1.                                                                                                |
| F15  | vortex-M5, architect-m5                     | §7.6 "Logic entry": `query` builds a goal with Vlog (`makeTerm`, `makeVar`), lowers it with `lowerQuery`, and uses the call's sentinel. An `Item` is a vector: one value per `Unbound` argument, each a `Reference` to the dereferenced term. `QueryArgument` is `Value` or `Unbound`. Defaults to `vortex.logic_max_cycles`. Consistent with `SolutionDriver::solution()` and Vprolog's `solve`. §7.7, §7.8.                |
| F16  | vortex-M6, vortex-m7                        | §7.5: the PR-3 fallback accepts a `ChoiceDepth` output or an `Add` or `Sub` of one with a constant, so VQL `depthOffset` and Prolog `afterChoice` verify, and it says plainly that it weakens the guarantee. `pull` sets the floor. PR-3, OAF-3, §16.1.                                                                                                                                                                      |
| F17  | zigzag-M1, codebase-M1                      | §6.4: `M` is the anchor. The **digest set** `S` and the **copy set** `S_copy` come from one walk; the header (path, id, version, origin) is copied and never hashed; the manifest chains are hashed straight from their cells. §6.1 lists the two parts, §6.2 marks the module cell row.                                                                                                                                     |
| F18  | zigzag-M2                                   | §6.4: the stop rules are decided from the reached cell: `M` is the anchor, `home` is a boundary, a cell with another `+d.module.id` is `Unresolved`. The import-boundary case is **deleted** and a compiled cross-module call is reserved (`ext.linked-calls`, §17). §6.9 and PR-7: `followEdge` is also consulted for a vouched handle's target, which makes `ReferenceTargetOutsideWalk` reachable; `home` is not vouched. |
| F19  | zigzag-M3                                   | §6.4: total order = link edges by dimension text then `POS` before `NEG`, then one `ref` pseudo-edge; every dimension but `d.stdlib` and `d.dims` is content; no followed-dimension list; a target reached only by `ref` is numbered there. OAF-14 tests order independence and an operand-only constant.                                                                                                                    |
| F20  | zigzag-M4, zigzag-m8                        | §6.7: **one id, one generation.** Publishing an id already on the rank returns the existing cell, whatever the path or origin, and `verifyAndLink` checks the id before any write (§6.9). `retire`, `instantiate`, and `lookup` address the id alone. An absent origin means "not yet promoted". The origin row is an unverified assertion (§6.1). §16.1, OAF-14, §18.                                                       |
| F21  | codebase-M4                                 | §7.9, PR-4: the install helper is called by `VQLCompiler` constructors, by composition roots, and through a `VmSetup` parameter on `mesh_actor`, `spool_mesh`, and `or_parallel`, none of which gains a `vql/` include. The test set is the 17 files that name a contract opcode or call `setContractCoordinator`.                                                                                                           |

### 3.2 MINOR items

| Item | Critic IDs                                               | What changed and where                                                                                                                                                                                                                                                        |
| ---- | -------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| F22  | vortex-m11, codebase-m1                                  | PR-13 no longer types `goalProduce` and `goalResume`; the ABI never calls them. Its three changes are the header split, `stopped`, and `steps`. §7.7.                                                                                                                         |
| F23  | ergo-m7, codebase-m2, architect-m8, zigzag-m7, writer-m2 | The capture-mode dimension is deleted: 33 `d.module.*` names (§6.2, §7.10, PR-12), `SnapshotMembership` is gone (§9.3, §11.1), reserved modes are refused by an `ExtensionDetail`. A `yield` row is added to §6.2, and a definition is any cell the module names by position. |
| F24  | ergo-m8                                                  | §7.3: a `Reference` from `read` lives as long as its source `CellHandle`.                                                                                                                                                                                                     |
| F25  | codebase-m3                                              | §9.2: `Call` and `Choice` carry a control target but are neither `Jump` nor `Branch`; `Return`, `Halt`, `Fail`, and `Cut` carry none.                                                                                                                                         |
| F26  | codebase-m4                                              | PR-19 renames `setAllocationLimitForTesting` (14 test uses in five files) and states that its fallback applies only to a context no actor owns.                                                                                                                               |
| F27  | codebase-m5                                              | §7.6 "Entry": OAF-8 factors the `RoutineKind` switch into the function `Context::invoke` calls.                                                                                                                                                                               |
| F28  | architect-m6                                             | §7.5: `ScopedChoiceLimits::maxDepth` caps all choice points once any scoped choice exists, so a call that leaves many alternatives can reach it first; the context does not change it.                                                                                        |
| F29  | architect-m7, writer-m5 (`n_out`)                        | §7.10: five new manifest cells (the module cell exists), `18 x 5 + E`, an `n_out` term, `instantiate` of an installer module reads `S +d.values`, the pool and 33 dimensions once.                                                                                            |
| F30  | architect-m9                                             | §5: one paragraph says why the runtime is C++ and not Vortex, and that a Vortex walk is a later option.                                                                                                                                                                       |
| F31  | writer-m1                                                | The tree's name is `P16`; the header, PR-6, and §20 now say so.                                                                                                                                                                                                               |
| F32  | writer-m3                                                | `Refused{R}` and `Failed{K}` are defined in §7.7; the cancellation pointer, the 152 count, the host-move owner (OAF-8 after OAF-7), and the §12.3 citations are fixed.                                                                                                        |
| F33  | writer-m4                                                | §7.13: the ABI declares its own `Absent` and `Reference` and converts to the core's.                                                                                                                                                                                          |
| F34  | writer-m5 (sealed row)                                   | §16.1 "Sealed artifacts" is a program of additions over one shared operand with a computed maximum, not a literal count.                                                                                                                                                      |
| F35  | zigzag-m5                                                | §6.7: `unlink` for a tail or sole module, the store form is `Store::setLink` with `std::nullopt`, a snapshot is a subset of the rank, and `DependentsLive` reads the rank.                                                                                                    |
| F36  | zigzag-m6                                                | §6.4, §6.9: the walk stops at the setting plus one cell, and `maxOps` is \`                                                                                                                                                                                                   |

## 4. Per-finding index

| Critic    | Finding to item                                                                          |
| --------- | ---------------------------------------------------------------------------------------- |
| writer    | M1 F08; M2 F10; m1 F31; m2 F23; m3 F32; m4 F33; m5 F34, F29                              |
| vortex    | M1 F01; M2 F07; M3 F03; M4 F04; M5 F15; M6 F16; m7 F16; m8 F10; m9 F05; m10 F02; m11 F22 |
| codebase  | M1 F17; M2 F01, F02; M3 F05; M4 F21; m1 F22; m2 F23; m3 F25; m4 F26; m5 F27              |
| architect | M1 F01; M2 F06; M3 F03; M4 F14; m5 F15; m6 F28; m7 F29; m8 F23; m9 F30                   |
| ergo      | M1 F08; M2 F09; M3 F10; M4 F11; M5 F12; M6 F13; m7 F23; m8 F24; m9 F09; m10 F10; m11 F12 |
| zigzag    | M1 F17; M2 F18; M3 F19; M4 F20; m5 F35; m6 F36; m7 F23; m8 F20                           |

### Template numbers, recounted

The `std:vql/add` template is now 27 listed instructions (the 26 of revision 3 plus the join `Nop`)
and the emitter's `VqlBoxScalar`.

| Quantity                                | Revision 3        | Revision 4          |
| --------------------------------------- | ----------------- | ------------------- |
| Steps, same-kind path (with the box)    | 14 (7.0 times 2)  | **15 (7.5 times)**  |
| Steps, Int64 plus Double                | 19 (9.5 times)    | **20 (10.0 times)** |
| Steps, Double plus Int64                | 22 (11.0 times)   | **23 (11.5 times)** |
| Refused path (no box ran)               | 19                | 19                  |
| Instruction cells with the box          | 27                | **28** (today 2)    |
| Private slots, constants, result slot   | 18, 5, 1          | 18, 5, 1            |
| Cells per `+`                           | 51                | **52** (today 4)    |
| Additions in a 512-cell artifact        | 10 (today 128)    | **9** (today 128)   |
| By the instruction cap                  | 18 (today 256)    | 18 (today 256)      |
| With constants shared across call sites | 46 cells, 11 adds | 47 cells, 10 adds   |

A restructure that converts `l` in place and jumps to the shared add would need no `Nop` and no
`cd`, `cd2` slots. It writes a slot twice on one path, which I did not verify the VM permits, so it
is not adopted. The dearest path still exceeds the recommended multiple of 8 (11.5), so the template
**fails the gate as written**, and the gate is not moved.

**U-Q1 status:** open, with the default unchanged in outcome. Opcodes 58 and 65 stay VQL-owned until
a cheaper design exists, `VqlCompare` is not attempted, OAF-12 lands the callable machinery without
the four rows or any template machinery, and the new conditional card **OAF-12b** does not land. The
default step multiple, regression, and worker-start figures are still recommended defaults and not
owner rulings.

## 5. Deferred

No finding is deferred. Two open questions are restated with new defaults.

| ID    | Change                                                                                                                                                                                                                                                       | Doc |
| ----- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ | --- |
| U-Q1  | Recounted (§4). Accepting a template now also funds OAF-12b. Default outcome unchanged.                                                                                                                                                                      | §19 |
| U-Q16 | Narrowed to the **dependent** case. A dependency-free session generation is retired before its successor is linked and so is collected; one a dependent holds stays live, and one below a live generation is not collected in place. No change to `reclaim`. | §19 |

No question is new. `U-Q5` keeps its revision-3 default.

## 6. Refused sub-asks

No finding is wholly refused. Six sub-asks inside accepted findings are refused, each with evidence.

| ID  | Sub-ask (finding)                                                                                             | Why refused                                                                                                                                                                                                                                                      | Evidence                                                      |
| --- | ------------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------- |
| S1  | A destroyed outer scope with a live nested scope poisons the context (writer-M1 fix)                          | Owner ruling 2: an ordinary early return must not poison. A container destroyed in forward order is ordinary, and the VM state can be unwound by the loop the goal drivers use.                                                                                  | `V/vortex_stdlib.cpp:2474`; §7.5 rule 3                       |
| S2  | An import call named by an Int64 binding-record position (zigzag-M2 fix 1)                                    | An `InvokeFrame` operand must be a cell, not an index, and no funded frontend produces the form (U-Q4 defaults to No). The owner ruling offers deleting the case, and it is deleted.                                                                             | `V/vortex_vm.hpp:758-762`; `V/opcode_table.hpp:698-720`; §6.4 |
| S3  | A `wing` pseudo-edge beside `ref` (zigzag-M3 fix 2)                                                           | Operand wings are slot chains on `+d.grab` and `+d.step`, so link edges reach each slot and `ref` reaches what it names.                                                                                                                                         | `V/vortex_core.cpp:538-575`; `V/program_export.cpp:268-290`   |
| S4  | Addressing a module by the pair `(ModuleId, origin)` in `retire`, `instantiate`, and `lookup` (zigzag-M4 fix) | The ruling allowed either course. The pair adds an origin type to every consumer signature for a case with no producer in the tree, and attribution survives in each package's own store. This **reverses revision 3's `E21`**, and §18 records the alternative. | §6.7; `r2-disposition.md` `E21`                               |
| S5  | Treating all 67 `VQLCompiler` test files as needing an explicit install (codebase-M4)                         | The constructors install the executor on their VM, as the coordinator constructor does, so only tests that run contract opcodes on a bare VM need the helper: 17 files.                                                                                          | `X/vql/compiler.cpp:155-165`; measured counts in §2.1         |
| S6  | Lazy pool growth with `pinned = max(...)` (codebase-M2 fix a, alternative)                                    | Owner ruling 1 requires the pre-spawn. Lazy growth spawns under an open mark, which a rollback truncates.                                                                                                                                                        | `V/vortex_vm.cpp:666-680`; `Z/arena_manifold.cpp:2780-2830`   |

## 7. Proposal Register changes

Revision 3's entries `PR-1` to `PR-19` keep their numbers. `PR-20` is new.

| Entry     | Change in revision 4                                                                                                                                                                                                                                                                                                                      | Raised by                                     |
| --------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | --------------------------------------------- |
| PR-3      | **Extended.** The floor is set at each call entry and each `pull`. The fallback now accepts a `ChoiceDepth` output or an `Add` or `Sub` of one with a constant, and states that it weakens the guarantee to "no literal cut crosses a scope".                                                                                             | vortex-M6, vortex-m7                          |
| PR-4      | **Rewritten.** No `V/` runtime file gains a `vql/` include. `VQLCompiler` constructors install the executor; composition roots call the helper; `mesh_actor`, `spool_mesh`, and `or_parallel` take a `VmSetup` parameter. The test set is 17 files, not 13.                                                                               | codebase-M4                                   |
| PR-6      | Wording: the VAgent `P16` ceremony coupling.                                                                                                                                                                                                                                                                                              | writer-m1                                     |
| PR-7      | **Extended.** `followEdge` is also consulted for a vouched handle's target (`:3178-3188`), so the relocation branch is bounded and `ReferenceTargetOutsideWalk` becomes reachable. Price counts per vouched handle. The vouch list excludes `home`.                                                                                       | zigzag-M2                                     |
| PR-12     | 34 names become 33 (the capture-mode dimension is deleted).                                                                                                                                                                                                                                                                               | ergo-m7, codebase-m2, architect-m8, zigzag-m7 |
| PR-13     | **Changed.** Header split, `ExecutionResult::stopped`, and a new `ExecutionResult::steps` set at each return of `run`. The typing of `goalProduce` and `goalResume` is **removed** (the ABI never calls them).                                                                                                                            | codebase-M3, vortex-m11, codebase-m1          |
| PR-16     | **Conditional.** Cards are OAF-12b and OAF-18, both unfunded under the default. Price restated as 7.5, 10.0, and 11.5 times and 52 cells against 4. Fallback is the default outcome.                                                                                                                                                      | architect-M4, ergo-M5                         |
| PR-19     | **Extended.** Adds the `BudgetExhausted` throw at `Z/arena_manifold.cpp:2052` and renames the testing setter to `setCellCeiling`. Fallback says `cells` is set only for a context no actor owns.                                                                                                                                          | vortex-M4, codebase-m4                        |
| **PR-20** | **New.** `V/vortex_vm.{hpp,cpp}`: `VortexVM::forgetCellsFrom(dense)`, called after every truncating end and before every `reclaim`. Priced as a linear pass over the cell-keyed tables, dominated by `opcodeMap_`; a per-call key list is the remedy if the OAF-11 benchmark shows it too slow. Fallback: no in-place collection (U-Q16). | codebase-M2, vortex-m10                       |

Unchanged: PR-1, PR-2, PR-5, PR-8, PR-9, PR-10, PR-11, PR-14, PR-15, PR-17, PR-18. `PR-15` still has
fourteen keys, and the five root keys are now stated as per-call allowances. Checked against the "no
register entry" list: the per-call sentinel (`pushChoicePoint`), the pool (`spawnCursor`,
`setCursorOpcode`), and `compact` and `reclaim` are public, so they need no entry; only the table
scrub does.

## 8. Orchestrator rulings applied

| Ruling | Applied | Where                                                                                                                                                                                                                                                                                               |
| -----: | ------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
|      1 | Yes     | F01 to F06. Pool at `createContext`, floor covers it (§2.2 item 1). Budgets re-armed per call and restated in the table and PR-19. `BudgetExhausted` in PR-19. PR-20 priced. `Usage` sampled with a `steps` field and no depth counter. Session generation retired before its successor.            |
|      2 | Yes     | F07 to F09. A sentinel per call. Ending a scope closes everything above it, and only a failed unwind poisons. Stream states, `beginScope` above a stream, `Item` reference lifetime, and a dropped `Yielded` are defined.                                                                           |
|      3 | Yes     | F10, F11. VQL defs export as `Generator`. `GraphEntry` is stated explicitly. Presence flags, `Absent`, and `StreamHandle` actuals follow `compile_call.cpp`. The lambda result port and the main's output layout were read in the code (§2.1).                                                      |
|      4 | Yes     | F12 to F14. `Nop` join, honest recount, the gate unmoved and the template stated as failing. `expandTemplate` is in the `OpenScope` list and loses its `InstanceHandle`. The machinery is OAF-12b.                                                                                                  |
|      5 | Yes     | F15. Multiple solutions are `pull`s, an `Item` is a vector with one value per `Unbound` argument, and the entry reuses `lowerQuery` as Vprolog does.                                                                                                                                                |
|      6 | Yes     | F16. The fallback accepts the existing emitters, and `pull` sets the floor.                                                                                                                                                                                                                         |
|      7 | Yes     | F17 to F20. Two sets around the module cell; a decidable boundary test; the relocation branch consults the predicate; the import-boundary case is deleted and `ReferenceTargetOutsideWalk` is reachable; positions assigned to reference targets; one id, one generation, checked before any write. |
|      8 | Yes     | F21. No new `V/` to `vql/` include in the three mesh files; the test sets are measured.                                                                                                                                                                                                             |

## 9. Gaps the round-4 critics should check

- The step counts are recounted by hand from the final listing and have not been measured. The gate
  in §12.6 and the OAF-12b benchmark exist for that reason.
- The cost of `forgetCellsFrom` per `Rollback` end is not measured. `opcodeMap_` holds one entry per
  loaded program op, so the scan may be too slow for a per-call `Rollback`; the document names the
  per-call key list as the remedy and leaves the benchmark to OAF-11.
- "With the stack empty every activation has ended, so an entry above the floor belongs to a dead
  call" is argued from the VM's per-activation tables and has not been run against a collection that
  holds an `adopt`ed cell with a VM table entry.
- The `query` entry reuses `lowerQuery`, and the document does not say how the context supplies the
  candidate predicate cells for a module's dependencies. `hasUserClauses` still matches by name
  (`V/logic_compile.hpp:413`), and the arity-keyed match arrives with OAF-17.
- Replacing a session generation with `replaceExistingPath` is argued from `reclaim`'s floor rule
  and not run. It assumes the built cells, as `ModuleHandle` roots, are renumbered below the floor
  before the publishing link.
- Deleting the import-boundary case means a VQL module that calls an import has no `ModuleId` in the
  core tier. That is consistent with U-Q4's default (no VQL imports) but would need
  `ext.linked-calls` the day a frontend funds it.
- The conformance rows of §16.1 are specified, not run.
