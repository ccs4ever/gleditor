# Round 5 critique: Vortex & Spool-Mesh Expert (vortex-module-abi.md)

Paths below are relative to the repo root.

Tally: 0 BLOCKING, 3 MAJOR, 5 MINOR.

Abbreviations: `X/` is `apps/common/xanadu/`, `V/` is `apps/common/xanadu/vortex/`, and `Z/` is
`apps/common/xanadu/zigzag/`. Design-document line numbers refer to revision 5 of
`design/vortex-module-abi.md` (3,327 lines) in the current tree. No build or test was run; every
claim below was read from source.

Focused round. The areas reviewed were the §7.14 retention subsystem (pinned regions, the pool,
reclaim declines and `pinEverything` regions, `rekeyAfterReclaim`, the call-end cursor unlink), the
PR-20 journal, `FrameLimits` in the ledger with the `FrameLimitScope` on `query`, the
`BudgetExhausted` dimension carrier, and the classification of an unexpected `Halt`.

Revision 5 closes the round-4 defects it set out to close. The base region puts the pool and the 18
installer generations inside the floor without reordering `WorkerContext`, the retry is gone, and
the per-call cursor unlink is correct for the cursors it names. The three MAJOR findings are in the
repaired machinery itself: the call-end repair covers the cells that link up from below the floor
and leaves the cell-keyed VM state of the call's own cells behind (1), the journal as specified does
not see the writes it is meant to undo (2), and one more lifetime counter sits outside the ledger
(3).

## Status of previous BLOCKING/MAJOR findings

- R4.1 (reclaim retry cannot recover; pool position not set): RESOLVED. The base region closes at
  the end of `createContext`, after the `WorkerContext` constructor, `setup`, and the pool (§7.14
  lines 1966-1976), so `pinned` exceeds every pool cursor whatever order the constructor builds
  them. I checked the claim the refusal S1 rests on: `reclaim` reads only `pinned` and
  `identityFloor()` (`Z/arena_manifold.cpp:2931`), so the pool needs no particular position below
  it. The "retries once" rule is deleted (lines 2039-2040 say a refusal pushes a region). The
  call-end unlink of the pool cursor and of the cursors past the recorded tail (lines 2000-2008)
  matches `spawnCursor` (`V/vortex_vm.cpp:666-680`) and the `GoalEvery` family
  (`V/vortex_stdlib.cpp:2514,2541`), and §16.1 "Retention" has the 10,000-call rows I asked for. The
  premise about `VQLEngine::reclaim` is corrected (lines 1957-1961, `X/vql/reclaim.cpp:41-44,251`).
  Refusal S1 stands.
- R4.2 (the scrub erases VM state of live roots): RESOLVED for the defect I raised.
  `forgetCellsFrom` is deleted, nothing is erased before a collection, and `rekeyAfterReclaim`
  renames the keys of `opcodeMap_`, `memoizedOps_`, and `cursorPC_` through `moved`, so a built
  module's registrations follow its cells. The rule "a key survives in place only if it is neither a
  key nor a value of `moved` and is below `cellsAfter`" is correct: after a compaction every number
  below `cellsAfter` is held either by an unmoved survivor (which was never a key of `moved`) or by
  a mover (a value of `moved`), so no third case exists. The same machinery has coverage gaps, which
  are findings 1 and 2. Refusal S2 stands.
- R4.3 (a frame-limit counter outside the ledger; `query` drops the logic run's limits): RESOLVED
  for both counters I named. §7.8 lists the frame depth and the backing-cell counter (lines
  1615-1616), arms `maxDepth` and `maxBackingCells` per call and restores them (lines 1639-1647),
  and `query` holds a `FrameLimitScope` around each `pull` with a request depth lowering it
  afterwards (lines 1653-1664). Order of operations checks out: the context saves the limits and
  sets 128, the scope saves those and raises to 1,000,000 (`V/logic_compile_core.cpp:230-251`), its
  destructor restores the context's values, and the context restores the owner's. Refusal S8 stands
  (the raise is the tree's constant, so Vprolog and the ABI agree). The same defect exists in two
  more counters that the ledger does not list: finding 3.
- R4.4 (no carrier for `BudgetDetail`): PARTLY. PR-19 now gives `BudgetExhausted` an optional
  dimension, types the three arena throws, and copies it through `causedBy` and the `faultOf(error)`
  sites (lines 1511-1520, PR-19). The mechanism is sound, and the sites it misses are MINOR 4: some
  are in files PR-19 does not name.
- R4 MINOR 5 to 9: 5 (`NoSolution` row, line 1538), 6 ("constant time" removed), 7 (the stdlib and
  the candidate predicates, lines 1428-1431), and 8 (a per-`pull` cycle allowance, lines 1660-1664)
  are applied. 9 was met in part (a query is `Failed{Internal}`) and refused in part (S5, a
  generator is `End`); I do not re-raise it.

## BLOCKING

None.

## MAJOR

### 1. (§7.14 lines 1991-2015, 2033-2038; §7.5 line 1276; PR-20) A `Commit` call leaves its own cells' VM entries behind

Full title: The call-end repair removes the entries that link a below-floor cell upward, but a
`Commit` end leaves the entries keyed by the call's own cells in nine VM containers, and
`rekeyAfterReclaim` covers three, so after a collection those keys name other cells.

**Problem:** The document reasons about two kinds of end. A truncating end is repaired by
`backtrack` for the tables a `ChoicePoint` holds, and by `forgetCallState` for the three it does not
(line 2010-2015). A `Commit` end is repaired by `releaseResults`, which "erases each journaled entry
whose key is below `dense`" (lines 1995-1996). Neither touches an entry whose key is at or above
`dense` in a table a `ChoicePoint` holds, and after a `Commit` those entries are live data:

1. **Frame results leave entries on the trampoline's slots.** `invoke` of a `FrameRoutine`, closure,
   or `Fragment` runs a trampoline built in the call's range (§7.6 lines 1404-1411). `ReturnFrame`
   writes the results to the frame's `parentResultSlots`, which are cells of that trampoline:
   `streams.set(destination, ...)` and `streamSlots.insert(destination)` for a `Stream` result port,
   which every VQL def has (`V/vortex_frames.cpp:904-916`), and `references.set(destination, ...)`
   for a `Cell` port (`:915`). The frame's own backing cells are erased there (`:938-949`) and the
   destination entries are not. After the call returns, `cellReferences_`, `streams_`, and
   `streamSlots_` hold keys at or above `dense`, the call's own cells. Under a `Commit` end nothing
   removes them: `releaseResults` skips keys at or above `dense`, `forgetCallState` runs only for a
   truncating end, and `streamSlots_`, `iteratorSlots_`, `groupIteratorSlots_`, `groupIterators_`,
   and `groupOwners_` are not in the journal at all (line 1992-1994 lists six tables).
1. **`rekeyAfterReclaim` renames three tables.** Line 2034-2036 names `opcodeMap_`, `memoizedOps_`,
   and `cursorPC_`. The reasoning in §7.14 line 1949-1955 is that the other containers are
   "restored" by `backtrack`, which is true only when a call truncates. `reclaim` rewrites no VM
   table (`Z/arena_manifold.cpp:2997-3010`), and `pruneAssemblyState`, which the ABI no longer
   calls, enumerates 13 containers and the resume state (`V/vortex_vm.cpp:531-556`). The comment
   there states the hazard: "once the arena mints cells again the same key would name a different
   cell".
1. **A stale key changes what a live cell is.** `getOpcodeKind` returns `nullopt` for any cell in
   `cellReferences_`, `streamSlots_`, `iteratorSlots_`, or `groupOwners_` before it looks at
   `opcodeMap_` (`V/vortex_vm.cpp:564-568`). The compaction places survivors at the lowest numbers
   above the floor, which is where an early call's trampoline cells were. The sequence "invoke
   (Commit), `ModuleBuilder::finish`, `publish`" meets it exactly, because `publish` always collects
   first (lines 2016-2019) and moves the built module's cells down onto the dead trampoline's
   numbers. The module's first op cells then read as having no opcode kind, and `run` fails on them.
   The same stale keys make `CreateClosure` refuse its output slot
   (`V/vortex_closures.cpp:1207-1210`, which tests `getOpcodeKind(output)` and
   `streamSlots_.contains(output)`).
1. **Unbounded growth, with a cost on every call.** The stale entries are never erased, so
   `cellReferences_`, `streams_`, and `streamSlots_` grow by at least one entry per frame call.
   `pushChoicePointImpl` copies every one of these tables into each call's sentinel `ChoicePoint`
   (`V/vortex_vm.cpp:2101-2121`), the cost §7.5 line 1277 prices as "linear in live table entries".
   The 10,000-call context of §16.1 therefore does work quadratic in the call count, and no
   collection reduces it.

Line 1276 claims "the call-end steps of §7.14 repair what [the snapshot] does not hold". They repair
the links that point up from below the floor and three tables; they do not repair these.

**Evidence:** `V/vortex_frames.cpp:904-916,938-949`; `V/vortex_vm.hpp:455-480` (the nine containers
a `ChoicePoint` holds); `V/vortex_vm.cpp:531-556`, `:564-568`, `:2101-2121`;
`V/vortex_closures.cpp:1207-1210`; document lines 1276-1277, 1949-1955, 1991-2015, 2033-2038, and
PR-20 (line 2885).

**Fix:**

- At a `Commit` end and at a stream `close`, `releaseResults` erases every journaled key of the nine
  containers, wherever it lies. A returned call has no live frame (`run` refuses a `Halt` with one,
  `V/vortex_vm.cpp:5731`), so a key at or above `dense` names a trampoline or frame cell of the call
  and no one reads it. Extend the journal to `streamSlots_`, `iteratorSlots_`,
  `groupIteratorSlots_`, `groupIterators_`, and `groupOwners_`, whose writers are the `MapUndo`
  sites of `V/vortex_frames.cpp` and `V/vortex_streams.cpp`. Keep "below `dense`" only for the cell
  emptying of finding 2.
- As the safety net for entries a frontend routine or a host cursor leaves, make `rekeyAfterReclaim`
  cover every container `pruneAssemblyState` enumerates plus `resumeValues_` and `resumeTokenIds_`,
  and state that it replaces that function in the context. PR-20's price ("the three tables plus
  `|moved|`") becomes the same count.
- Correct line 1276 and line 1949-1955 so they say which end each mechanism repairs.
- Add §16.1 rows: after 1,000 `Commit` invokes of a `Stream`-result frame the six journaled tables
  and the slot sets hold no entry keyed above the entry's `dense` (through `ContextStats`), and
  `invoke`, `ModuleBuilder::finish`, `publish` (which collects) leaves the published module's ops
  readable and runnable.

### 2. (§7.14 lines 1991-2000; §6.4 line 478; PR-20) The journal does not see scalar writes, so `W` is not emptied

Full title: `releaseResults` is specified to empty the cells of `W` "scalars included", but the VM
writes a `Double`, `Bool`, or text result to an output slot with an erase, which the journal as
specified ("every key it inserts into or overwrites") does not record, and PR-20 omits the files
where the write happens.

**Problem:** §6.4 says the VM writes the output-wing targets "in `writeCellReferences` and
`writeOutput`" (line 481), and §7.14 says the context empties them at each call's end by replaying a
journal of table keys. A write of a non-reference result does not touch a table by insertion:

- `writeCellReferences` handles a result that is neither `Absent` nor `Int64` with
  `cellReferences_.erase(slot)` followed by `core_.writeValue(...)` (`V/vortex_vm.cpp:746-751`).
- `writeOutput` does the same for any non-reference value (`:792-793`), and it is the generic output
  path of the opcode loop (`:5411,5511`; `:2506`).
- `vortex_streams.cpp:494,666`, `vortex_contracts.cpp:130,178`, and `vortex_vm.cpp:5628` write
  scalar slots with `core_.writeValue` and no table at all.

A VQL comparison writes a `Bool`; string operations write text; arithmetic on doubles writes a
`Double`. Each lands in an output slot of a module cell below `dense`. Under `Commit` the value
stays. The line 1997 claim ("scalars included, so a module that has run is its published bytes
again") is not met, the next export refuses the module as `Malformed` (§6.4 line 490), and the §16.1
"Serialization" row (a `WingRoutine` and a `GraphEntry` run under `Commit`, then exported, recompute
the recorded `ModuleId`) fails for any entry that computes a non-integer result.

PR-20 also under-lists where the journal must hook:

- `MapUndo::set` and `erase` (`V/table_undo.hpp:97-108`) insert into the tables for every frame
  opcode; the hook belongs there, and the file is not in the register.
- `V/vortex_core.cpp` is the one funnel for value writes (`VortexCore::writeValue`, `:293`, the P15
  funnel that already carries `writeGuard_`) and is not in the register.
- `V/vortex_bindings.cpp:272,288` write `cursorPC_`, and the guard opcodes build a copy of a table,
  insert into the copy, and swap it in (`V/vortex_vm.cpp:2614,2742,2855,2895`), so a hook at "each
  insert into a member table" never sees those keys.

The register line says "about 20 sites by grep in five files". My grep finds 23 direct assignments
in six files (`vortex_bindings.cpp` is the sixth), the `MapUndo` path, and the four copy-and-swap
sites. The count is a MINOR matter; the omitted hooks are the defect, because an implementer who
follows the register builds a journal that cannot meet its own conformance row. The fallback ("the
same operations by scanning the tables") does not apply either: a scan of table keys also never sees
a scalar write.

**Evidence:** `V/vortex_vm.cpp:746-751,792-793,2506,5411,5511,5628`; `V/vortex_core.cpp:293`;
`V/table_undo.hpp:97-108`; `V/vortex_bindings.cpp:272,288`; `V/vortex_streams.cpp:494,666`;
`V/vortex_contracts.cpp:130,178`; document lines 478-493, 1991-2000, 3102 (§16.1 "Serialization"),
and PR-20 (line 2885).

**Fix:** Journal at the value funnel instead of at the table inserts for `W`: `VortexCore` gains an
optional journal pointer that `writeValue` notes (cell number only) while armed, and the context's
own input-wing writes go through the same call. Then `releaseResults` empties each noted cell below
`dense`, whatever table it also touched, and the item 3 mutating-op write of §6.4 is covered by the
same hook, so lines 1998-2000 ("is not journaled") can drop. Keep the table-key journal for finding
1 and name its hook as `MapUndo` plus the member-table inserts, with the four swap sites converted
to journal the key they insert. Add `V/vortex_core.{hpp,cpp}`, `V/table_undo.hpp`, and
`V/vortex_bindings.cpp` to PR-20's files. Add a §16.1 row: a `GraphEntry` whose output is a `Bool`,
a `Double`, and text, run under `Commit` and exported, recomputes the recorded `ModuleId`.

### 3. (§7.8 lines 1607-1620) Two more lifetime counters sit outside the ledger: closure creation

Full title: `LogicalClosureLimits::maxValuesCreated` (65,536) and `maxEnvironmentCellsCreated`
(1,000,000) cap closures per VM program and are reset only by `beginProgram`, which the context
never calls, so `createCallable` and any VQL def that builds a lambda fail for good after 65,536
creations, typed `Internal`.

**Problem:** §7.8 says "The ABI adds no ledger. The existing counters are the ledger" and lists six.
Round 4 found the backing-cell counter and revision 5 fixes it. The same defect remains in the
closure counters, which the document does not mention.

1. **The counters.** `makeClosureValue` refuses when `closureValuesCreated_` has reached
   `maxValuesCreated` (`V/vortex_closures.cpp:807-808`) or the environment cells would pass
   `maxEnvironmentCellsCreated` (`:837-840`), and adds to both on success (`:861-862`). The limits
   are 65,536 and 1,000,000 (`V/vortex_vm.hpp:215-216`). Nothing decrements them except
   `restoreClosureSpend`, which `beginProgram` calls, and the failure path of `CreateClosure` itself
   (`V/vortex_closures.cpp:1256-1272`). The header says so: "the caps bound one program, not a VM:
   `beginProgram()` starts a program's count at nothing" (`V/vortex_vm.hpp:660-683`).
1. **The ABI reaches them.** `createCallable` "wraps `CreateClosure`" (§9.3 line 2291), and a VQL
   def with a lambda runs `CreateClosure` on every call. The two in-tree owners of this counter both
   reset it: the VQL engine per program (`X/vql/execution.cpp:471`) and the held-closure suspension
   (`V/held_closure.cpp:103-110`, which saves `closureSpend()`, calls `beginProgram()`, and restores
   it). The ABI context does neither. After 65,536 `createCallable` calls, or about 50,000 calls of
   a def that captures 20 cells (the environment cap), every later creation fails.
1. **The failure is untyped.** `CreateClosure` returns `fail(value.error().message)` with no
   `spentBudget()` (`V/vortex_closures.cpp:1261`), so the ABI reports `Failed{Internal}` for what is
   a spent budget, as it would have for the backing-cell counter.

**Evidence:** `V/vortex_closures.cpp:807-808,837-840,861-862,1256-1272`;
`V/vortex_vm.hpp:208-220, 660-683,1046-1048`; `V/held_closure.cpp:103-110`;
`X/vql/execution.cpp:471`; document lines 1607-1620, 2285-2292, and §16.1 "Budgets".

**Fix:** In §7.8, add the two closure counters to the ledger table with the field "reset per call".
At arm time the context saves `closureSpend()` and calls `beginProgram()`, and at exit it calls
`restoreClosureSpend(saved)`, as `held_closure.cpp:103-110` does; these are public and need no
register entry. The per-call cap is then the VM's own `maxValuesCreated`, and a request that needs
more sets `closureLimits()`, which the context saves and restores the same way. If the owner wants
the closure stop typed, `makeClosureValue`'s limit refusals gain `.spentBudget()` at the three
`fail` sites in `V/vortex_closures.cpp:807,838-840,1261`, as one line in PR-19. Add a §16.1 row:
70,000 `createCallable` calls on one context, each in its own scope, all succeed.

## MINOR

- **4. (§7.7 lines 1511-1520, PR-19) The carrier misses sites in files PR-19 does not name.**
  `vortex_vm.cpp` has 17 `faultOf(error)` uses, not 16; three of them build a `Refusal`
  (`:1622,1739,1829`), and `Refusal` has no dimension member. `vortex_contracts.cpp:191` and
  `vortex_resume.cpp:104` (`resumeFailure(opcode, message, faultOf(error))`) also drop it, and both
  are reachable by a cell-ceiling stop during a contract match or a resume. Five more
  `budgetFailure(maxCyclesMessage)` sites are cycle stops that the register leaves untyped
  (`vortex_apply_lens.cpp:26`, `vortex_apply_shape.cpp:138`, `vortex_shape_project.cpp:48`,
  `vortex_streams.cpp:247`, `vortex_vm.cpp:5016`). A smaller edit enforces coverage: change
  `faultOf` to return a `{kind, dimension}` value and let `ExecutionResult::fault` take it, so every
  site that stores `faultOf(error)` fails to compile until it carries the dimension.
- **5. (§7.6 lines 1448-1450, §7.14 lines 1987-1989) Two unstated cases.** For a `GraphEntry` and a
  callee with a `Stream` result port, "the pc decides only the failure cases" does not say what the
  pc on the call's sentinel gives (`Failed{NoSolution}`, or an empty `Yielded` that ends at the
  first `pull`). The call-end list says "`Returned` or `Failed`"; a cancelled call is also a call
  end whose pool cursor needs idling, so name it.
- **6. (§7.14 lines 2033-2038) `rekeyAfterReclaim` must build a new table.** Renaming a key `a` to
  `b` while erasing a stale key `b` in place can erase the renamed entry, depending on iteration
  order. Say the function builds each table fresh from the old one in one pass.
- **7. (§7.8 lines 1639-1647) The restored `maxBackingCells` can sit below a grown counter.** The
  context sets the cap to its maximum and restores the owner's 1,048,576, and the VM has no accessor
  for `frameBackingCellsAllocated_` (`V/vortex_vm.hpp:1054`). In an actor-hosted context the actor's
  own later `InvokeFrame` can then fail for good. The logic driver has the same property today
  (`V/logic_compile_core.cpp:235-237`), so this is a precedent, not a regression; say it in §7.8 or
  add a counter accessor to PR-20.
- **8. (§7.14 lines 2062-2076) "What cannot be collected" misses one case.** A generation that lies
  under a refused-collection region is not freed either, whether or not a live generation sits above
  it, because a region pops only from the top (lines 1982-1985) and a refusal region never pops. A
  single decline therefore ends reclamation of every earlier generation of a hot-reload loop. List
  it, and say which refusals a long-lived host can expect (a host-spawned cursor, a claimed object).

VERDICT: NOT CONVERGED
