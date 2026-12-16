# Round 4 critique: Vortex & Spool-Mesh Expert (vortex-module-abi.md)

Paths below are relative to the repo root.

Tally: 0 BLOCKING, 4 MAJOR, 5 MINOR.

Abbreviations: `X/` is `apps/common/xanadu/`, `V/` is `apps/common/xanadu/vortex/`, and `Z/` is
`apps/common/xanadu/zigzag/`. Design-document line numbers refer to revision 4 of
`design/vortex-module-abi.md` (3279 lines) in the current tree. No build or test was run; every
claim below was read from source.

Revision 4 closes the structural problems of round 3. The per-call sentinel (§7.5 rule 2), the scope
unwind (rule 3), the cursor pool spawned before any mark, the per-call budget arming (§7.8) and the
`query` entry (§7.6) are the right mechanisms, and I found no BLOCKING defect. The four MAJOR
findings are places where those mechanisms meet VM state the text does not mention: what `reclaim`
does with the cursors a call leaves behind (1), what the table scrub does to live cells (2), two
frame-limit fields the VM keeps outside the budget ledger (3), and a typed dimension that nothing
carries (4). One of them (4) repairs a fix I proposed in round 3 and did not finish.

## Status of previous BLOCKING/MAJOR findings

- R3.1 (pooled cursors minted under an open mark): PARTLY. The truncation half is resolved: the pool
  is spawned in `createContext` before any mark (§7.5 line 1268), so no release can truncate a pool
  cursor and `writeCursorCell` cannot reach a reused number. The reclaim half is not. The pool is
  below `pinned` only if it precedes every generation, which line 1271 contradicts, and the
  refusal-retry on line 1285 does not recover from the cursors a call leaves linked. New finding 1.
- R3.2 (the sentinel is the scope's in one place and the call's in another): RESOLVED. Rule 2 (lines
  1167-1181) gives each call its own sentinel on the pooled cursor of the next depth, a return
  `cut`s to the call's base, a failure unwinds only the call, and §7.6 line 1440 classifies by "the
  call's sentinel". Checked against `V/vortex_vm.cpp:2153-2166` (a `backtrack` pops one choice
  point, owned by the cursor, and releases its mark) and `V/vortex_stdlib.cpp:2460-2503` (the same
  shape in `goalProduce`). One leftover word in the fault table is MINOR 5.
- R3.3 (root budget applied once, so a lifetime cap): RESOLVED for fuel, cells and scratch. §7.8
  lines 1607-1620 arm and restore per call, using `workRemaining`/`restoreWorkRemaining`
  (`Z/arena_manifold.hpp:718-727`), the absolute ceiling `cellCount() + n` (`:2052`) and the
  `scratchBytes()` offset. A third counter with the same lifetime defect is not in the table
  (finding 3).
- R3.4 (cell-ceiling exhaustion is untyped): PARTLY. PR-19 changes the throw to `BudgetExhausted`
  (`Z/arena_manifold.cpp:2052`), so `faultOf` returns `Budget`. Nothing carries the dimension, so
  the §16.1 row "`Failed{Budget}` with `BudgetDetail{Cells}`" cannot be met as written (finding 4).
- R3.5 (`query` has no entry, item shape or unbound argument): PARTLY. `QueryArgument`, `Unbound`,
  the vector `Item`, the `lowerQuery` entry and the classification by `haltOp`, `failOp` and the
  call's sentinel are all specified and match `V/logic_compile_core.cpp:878-975`. The entry drops
  the frame limits that `SolutionDriver` holds for the run (finding 3), and two smaller gaps are
  MINOR 7 and 8.
- R3.6 (PR-3 fallback refuses correct emitters): RESOLVED. The fallback now accepts a `ChoiceDepth`
  output or an `Add` or `Sub` of one with a constant. I checked every production `Cut` emitter: VQL
  contract scopes pass `depth` or `depthOffset(depth, k)` (`X/vql/compile_contract.cpp:105-170`,
  `:477-485`), Prolog passes the frame barrier written by `ChoiceDepth` or `afterChoice`, an `Add`
  (`V/logic_compile_core.cpp:595-630,764-773`), VAgent passes a depth read by `ChoiceDepth`
  (`X/vagent/compiler.cpp:1225-1229,1339,1391,1523,1813`), and Vicon `until` captures the depth
  under OAF-3. All verify. The floor is set at each call entry and each `pull` (line 1245), and
  `cut` is the only routine that pops choice points on behalf of a `Cut` opcode
  (`V/vortex_vm.cpp: 4637-4647`; the other poppers are `backtrack`, `abortScopedChoices` and the
  work-stealing `stealNearRootChoicePoint`, none reachable from a `Cut`).

Round-3 MINOR findings 7 to 11 are RESOLVED (`pull` sets the floor; `ApplyClosure` and the other
wing `Halt` are in the classification; `Usage` is sampled before the unwind; PR-20 scrubs the
trampoline entries; PR-13 no longer types `goalProduce`). The leftovers are in the MINOR section.

## The "still unverified" list of `r3-disposition.md` §9

- Step counts of `std:vql/add`: not rechecked. They belong to the conditional card OAF-12b, which is
  unfunded under the default outcome, and the document says the template fails its own gate.
- Cost of `forgetCellsFrom` per `Rollback`: priced in MINOR 6. The scan is linear in every
  registered op, so the document's "constant time" at line 1290 is wrong as written.
- "With the stack empty every activation has ended, so an entry above the floor belongs to a dead
  call": **false** for live roots that sit above the floor. See finding 2.
- `query` and `hasUserClauses` by name: this is not an obstacle. `hasUserClauses` is only the gate
  that decides whether a frame exists (`V/logic_compile_core.cpp:634-646`); the clauses are chosen
  by `clausesOf`, which keeps a clause only when its head functor and arity both match (`:349-372`,
  the test at `:364-365`). Arity-keyed packages compile exactly in OAF-12, with no dependence on
  OAF-17. The supply of candidate cells is MINOR 7.
- `replaceExistingPath` and the renumbering of built cells: argued from `reclaim`'s floor rule, and
  the rule holds (the retired generation is unlinked first, so no older cell links up into the built
  cells). It is the case that finding 2 breaks, because the built cells are `ModuleHandle` roots
  whose op registrations the scrub erases.
- Import-boundary deletion and `ext.linked-calls`: not in my lane.
- The §16.1 rows are specified and not run. I note below which rows cannot pass as written.

## BLOCKING

None.

## MAJOR

### 1. (§7.5 lines 1268-1296) The reclaim retry cannot recover, and the pool position is not set

Full title: The pool's entry cell comes from a std module that is built before the pool, so the pool
may sit above `pinned`, and the "raise `pinned` and retry once" rule fails for every named cursor
that a call leaves linked, including the ones the ABI's own `Host` routines leave.

**Problem:** Three facts defeat the claim that "10,000 successful calls" collect.

1. **The pool is not provably below `pinned`.** Line 1268 spawns the pool "before any mark,
   generation, or module import", and line 1271 spawns each cursor on `goalSentinelOp()`. That cell
   is minted by `VortexStdLib::buildGoalModule` (`V/vortex_stdlib.cpp:1739`), which is a stdlib
   module build and, under PR-11, an installed generation. So the pool is spawned after at least one
   generation. `pinned` is "one past the highest cell of the newest live published generation" (line
   1293), so until the first user generation is published the newest generation is a `std:*` one
   that lies below the pool. `home` links to the first pool cursor and each cursor to the next
   (`V/vortex_vm.cpp:666-680`). `reclaim` refuses when a cell below the floor links into a cell at
   or above it, and names the target (`Z/arena_manifold.cpp:2947-2967`, `refOf(target)`).
1. **The retry cannot finish.** The refusal names the first target in dense order. After `pinned` is
   raised "to one past it", that target is below the floor, and it in turn links up. A chain
   therefore costs one refusal per link: 128 for the pool in point 1. For one foreign cursor it
   costs two, because `spawnCursor` mints the cursor, then its name cell, then links the cursor to
   the name (`V/vortex_vm.cpp:666-675`). The first refusal names the cursor, and the retry then
   refuses on the name cell. "Retries once" always ends in a decline for a named cursor, and every
   decline leaves the garbage below the raised `pinned` pinned for good.
1. **The ABI's own `Host` calls leave such cursors.** Lines 1410-1412 have `invoke` run `Host`
   routines through the function factored out of `VortexStdLib::call`. That switch contains
   `GoalEvery`, `GoalIf`, `GoalWhile` and `GoalUntil` (`V/vortex_stdlib.hpp:113-116`), which call
   `goalResults` and `goalBoundedFirst`, and those spawn a named cursor and never unlink it
   (`V/vortex_stdlib.cpp:773-815,2514,2541`). Under a `Commit` end the cursor survives as garbage
   that is linked from an older cell. Line 1286 treats this as a host-mixing problem ("a host that
   mixes its own spawns"), but the foreign cursor here is the ABI's.

The line-1285 claim that this is what "`VQLEngine::reclaim` does" is also wrong. VQL does not retry.
On any refusal but `MarksOutstanding` it calls `pinEverything()` and returns the decline
(`X/vql/reclaim.cpp:249-256`); the next collection then starts with a floor that covers the cell.

**Evidence:** `V/vortex_stdlib.cpp:1739` (`goalSentinel_` minted in `buildGoalModule`);
`V/vortex_vm.cpp:666-680`; `Z/arena_manifold.cpp:2947-2967` (the scan and the named target);
`Z/arena_manifold.hpp:456-466` (`ReclaimRefused{reason, cell}`); `X/vql/reclaim.cpp:249-256`;
`V/vortex_stdlib.cpp:2514,2541` (`spawnCursor` in the goal drivers); document lines 1268-1296,
1410-1412, and the §16.1 "Cost of calls" row.

**Fix:**

- Have the context mint its own sentinel `Halt` and resume `Fail` first, as the first cells of
  `createContext`, then the pool, then the stdlib bootstrap. The pool then lies below every
  generation including `std:*`, and `pinned` always exceeds it. Delete `goalSentinelOp()` and
  `goalFailOp()` from §7.5 and §7.6; they belong to the goal drivers. Classification compares the pc
  with the context's two cells.
- At each call exit and each `close`, unlink the cursors the call added: record the pool's last
  cursor and walk `linked(poolLast, d.cursors, POS)` to the tail, then unlink each idle cursor with
  the same-dimension rank idiom of `pruneCursors` (`V/vortex_vm.cpp:687-700`, public arena calls
  only), and let PR-20 erase their `cursorPC_` keys. The cursors and name cells are then
  unreferenced garbage that `reclaim` collects. A host's own cursors spawned between calls are not
  in that suffix and are untouched.
- Replace "retries once" with "a refusal is a decline and `pinned` is left unchanged". Pin only the
  cells the host named, as the document already does for roots. If a pin on refusal is wanted, state
  that it pins everything below the named cell permanently and say what that costs.
- Add §16.1 rows: a `Host` `while` routine called 10,000 times under `Commit` leaves the rank no
  longer than the pool, and `reclaim` succeeds at least once; and a context that has published no
  user generation, after 10,000 `invoke` calls, collects.

### 2. (§7.5 lines 1298-1308, PR-20) The scrub erases VM state of live roots

Full title: The scrub that erases VM state of live roots that `reclaim` then renumbers:
`forgetCellsFrom(floor)` before each `reclaim` rests on "an entry above the floor belongs to a dead
call", which is false for the roots the document itself passes to `reclaim`.

**Problem:** The collection roots (§7.4) include live cells above the floor: a `ModuleHandle` whose
module is built or imported and not yet published, any `adopt`ed cell, and (in
`replaceExistingPath`, §6.7) "the built cells ... `ModuleHandle` roots ... renumbered" just before
the publishing link. Those roots keep VM state keyed by their cell numbers. A module's ops are
registered in `opcodeMap_` (`registerProgramOps`, `V/vortex_vm.cpp:287-310`, which line 1825 of the
document counts as a cost of every loaded module), and `opcodeMap_` membership is what the P15 write
guard tests (`V/vortex_vm.cpp:271-281`). `memoizedOps_`, `cellReferences_` and the stream and
iterator tables hold the rest. The text says to call `forgetCellsFrom(floor)` before `reclaim`,
which erases all of that, and then to rewrite the registry from `Reclaimed::moved`, which rewrites
no VM table. After the move the module's ops are renumbered cells with no registration. The P15
funnel no longer refuses writes to them, the memoization of an op is lost, and a held cell loses its
reference entry. The statement at line 1308 that an entry above the floor belongs to "a dead call"
is argued from the per-activation tables and is not true of these.

The VQL engine shows the VM state does not follow a renumbering. `VQLEngine::reclaim` takes held
closures out of the roots, collects, then calls `pruneAssemblyState()` and `assembleClosures` to
build their VM state again at the new numbers (`X/vql/reclaim.cpp:204-206,262-280`).

**Evidence:** `V/vortex_vm.cpp:271-281` (write guard keyed on `opcodeMap_`); `:287-310`; `:531-556`;
`X/vql/reclaim.cpp:204-206,262-280`; `Z/arena_manifold.cpp:2997-3010` (`reclaim` renumbers only
arena cells); document lines 600-606 (replacement collects with the built cells as roots),
1298-1308, 1825.

**Fix:**

- Run `forgetCellsFrom` **after** the collection, over the post-move cell range, and then
  re-register what is live: for each moved `ModuleHandle` and instance root call
  `registerProgramOps` over its op enumeration rewritten through `Reclaimed::moved`; for each module
  that enabled memoization, enable it again. State that the context keeps, per module, the
  enumeration it needs.
- For an `adopt`ed cell, say that a collection does not carry its VM table entries and that `adopt`
  pins its cell: the floor is at least one past the highest adopted cell. This is one `std::max` in
  the floor computation and needs no register entry.
- Keep "a truncating end calls `forgetCellsFrom(entry start)`": after a truncation the only keys at
  or above the start belong to the dead call, because `backtrack` restored every snapshotted table.
  Say that this argument is for truncation only.
- Add a §16.1 row: `publish` with `replaceExistingPath` collects, and a write to an op cell of the
  new generation is still refused by the P15 funnel after the collection.

### 3. (§7.8, §7.6 "Logic entry") `FrameLimits` is a second budget the ledger does not list

Full title: The VM keeps a lifetime counter of frame backing cells that nothing refills, and the
logic run depends on frame limits that `SolutionDriver` raises and the `query` entry drops.

**Problem:** §7.8 says "the ABI adds no ledger" and lists five counters. The VM has a sixth.

1. **A lifetime cap.** `InvokeFrame` refuses when `frameBackingCellsAllocated_` plus the new frame's
   locals would pass `FrameLimits::maxBackingCells`, 1,048,576, and it adds the locals on success
   (`V/vortex_frames.cpp:476-478,690`). That counter is declared once and written at those two
   places, so it only grows. A rollback does not restore it, because `ChoicePoint` does not hold it
   (`V/vortex_vm.hpp:455-480`). A context that calls frame routines 10,000 times spends 10,000
   frames of backing cells, and a VQL frame with 100 locals exhausts it in about 10,000 calls. After
   that every `InvokeFrame` on the VM fails for good with "activation frame backing-cell limit
   exceeded", which is not typed as a budget fault (line 478 has no `.spentBudget()`), so the ABI
   reports `Internal`. This is the R3.3 defect again, in the counter the document borrowed its
   root-cells default from (line 1674). The existing logic driver knows the hazard: its comment says
   "Never decremented by the VM, so a long-lived VM would otherwise run out across many solves"
   (`V/logic_compile_core.cpp:235-237`).
1. **The logic run needs raised limits.** `lowerQuery` and `SolutionDriver` each hold a
   `FrameLimitScope`. It raises `maxDepth` from 128 to 1,000,000, `maxBackingCells` to the maximum,
   `maxLocalsPerFrame` to 65,536 and `maxDescriptorRecords` to 131,072 for the compile and, in
   `SolutionDriver`, for the whole run (`V/logic_compile_core.cpp:49-58,230-251,820,878-890`). Line
   1426 rejects `SolutionDriver` and runs the lowered entry itself, and nothing says the context
   raises the limits. A non-tail recursive predicate nests one `InvokeFrame` per call, so under the
   default `vortex.call.max_depth` of 128 a list recursion of about 128 elements fails with a depth
   fault (`V/vortex_frames.cpp:474-475`). Vprolog solves the same program today, so §11.5's
   conformance (the query behaves as Vprolog's `solve`) cannot pass.

**Evidence:** `V/vortex_frames.cpp:474-478,690`; `V/vortex_vm.hpp:140-146,1054`;
`V/logic_compile_core.cpp:49-58,230-251,820,878-890`; `V/logic_compile.hpp:343-360`; document lines
1426-1437, 1587-1599, 1674, 1694.

**Fix:** State in §7.8 that the context owns the frame limits for the length of a call, through the
public `frameLimits()` and `setFrameLimits()` (no register entry). At arm time it sets `maxDepth` to
the request or the root depth, and sets `maxBackingCells` to the maximum, because backing cells are
arena cells and the cell ceiling is already their bound. It restores the saved limits at exit. A
`PredicateSet` call raises `maxDepth`, `maxLocalsPerFrame` and `maxDescriptorRecords` to the logic
values and takes its depth from a setting (`vortex.logic.max_depth`, default the 1,000,000 of
`V/logic_compile_core.cpp:49`), added to the table in §7.8 and to PR-15. Add §16.1 rows: 10,000
successful frame calls on one context never fail with a backing-cell message, and a `query` of a
list recursion 10,000 deep returns its solution.

### 4. (§7.7 line 1527, §7.8 line 1647, PR-19) No carrier for the `BudgetDetail` dimension

Full title: PR-19 makes the cell ceiling throw `BudgetExhausted`, but `BudgetExhausted` has no
dimension and the VM's budget sites type nothing finer than `Budget`, so `BudgetDetail{Cells}` is
never produced and the §16.1 rows cannot pass.

**Problem:** The text says the PR-19 throw makes "the fault ... `Budget` with `BudgetDetail{Cells}`"
(line 1647), and §16.1 requires "fuel, cycles, cells, scratch, and depth each exhaust independently"
and "a call over its cell budget is `Failed{Budget}` with `BudgetDetail{Cells}`". The classes carry
no dimension. `BudgetExhausted` is a bare `std::runtime_error` (`Z/budget_exhausted.hpp:17-20`) and
`faultOf` returns only `FaultKind::Budget` (`V/vortex_core.hpp:277-282`). Fuel (`consumeWork`,
`Z/arena_manifold.hpp:729-735`), scratch (`intern`, `Z/arena_manifold.cpp:2034-2041`) and, after
PR-19, cells (`:2051-2056`) all throw that one type with different text; cycles come from
`ExecutionResult::budgetFailure` (`V/vortex_vm.cpp:5756`) and depth from `.spentBudget()`
(`V/vortex_frames.cpp:474-475`). The ABI's own rule says never to classify by message, so after
PR-19 an implementer has five budget stops that all read `Budget` with `dimension = nullopt`, and
the row cannot be asserted. In round 3 I proposed the throw as the whole fix and did not check this.

**Evidence:** `Z/budget_exhausted.hpp:17-20`; `V/vortex_core.hpp:277-282`;
`Z/arena_manifold.cpp: 2034-2041,2051-2056`; `V/vortex_vm.cpp:5756`; `V/vortex_frames.cpp:474-475`;
document lines 1527, 1644-1650, and the §16.1 "Budgets" and "Outcomes" rows.

**Fix:** The context already reads `cellCount()`, `scratchBytes()` and `workRemaining()` before the
unwind to sample `Usage` (§7.8). Say that it names the dimension from that sample, once, when the
fault kind is `Budget`: `workRemaining() == 0` is `Fuel`; `cellCount()` at the armed ceiling is
`Cells`; `scratchBytes()` at the armed limit is `ScratchBytes`; `steps` equal to the cycle limit is
`Cycles`; `activationDepth(cursor)` at the armed depth is `Depth`. At the instant of a throw exactly
one limit has been reached, and no code runs between the throw and the sample. This needs no
register entry. Alternatively add a dimension member to `BudgetExhausted` and name
`Z/budget_exhausted.hpp` and its three throw sites in PR-19. Either way, change the Outcomes row so
"names the dimension where the site does" says which, and keep the §16.1 independent-exhaustion row.

## MINOR

- **5. (§7.7 line 1514)** The `NoSolution` row still reads "ended on the scope's sentinel". It is
  the call's sentinel since rule 2. Change it to "a scoped `invoke` ended on the call's sentinel".
- **6. (§7.5 line 1290, PR-20)** "`Rollback` ... truncates them in constant time" is false under
  PR-20. After every truncating end `forgetCellsFrom` walks `opcodeMap_` (one entry per minted and
  per registered program op), `memoizedOps_` and `cursorPC_`, so a failed call, a `Rollback`, an
  `Abandon` and a cancel each cost O(registered ops). At 10^5 ops, which one large VQL or VPL module
  can reach, and at the 5 to 20 ns per node that an `unordered_map` walk costs (my estimate, not a
  measurement), that is 0.5 to 2 ms per failing call, and a caller can make every call fail. After a
  truncation only the keys minted since the entry's start matter, so a journal is exact and cheap:
  the VM appends the key in `mintOpcode`, `setOpcodeKind` and `spawnCursor`, and the truncating end
  erases the journal tail from the entry's index. Take that as the PR-20 design now, not as the
  remedy after a benchmark that can only run once the code exists, and correct line 1290.
- **7. (§7.6 line 1420)** The `query` entry says it lowers "over the candidate predicates of the
  instance's module and its dependencies" and does not say how. `lowerQuery` takes a
  `CompileContext` from `makeCompileContext(core, vm, stdlib, customPredicates, maxCycles)`
  (`V/logic_compile.hpp:454`), which needs a `VortexStdLib &`, builds a relation registry, and takes
  the candidate cells as `customPredicates`. State that the `Context` holds a stdlib for this, and
  that the candidates are the predicate cells (the cells that carry `d.clause`) of each
  `PredicateSet` export of the instance's module and its dependencies, collected once at
  `instantiate` and kept in the registry.
- **8. (§7.6 line 1431, §7.8)** `vortex.logic_max_cycles` bounds the whole query in `SolutionDriver`
  (`startCycles` and `used >= maxCycles`, `V/logic_compile_core.cpp:882,932-933`), but §7.8 arms
  each `pull` afresh, so a logic stream's total is unbounded. Either arm each pull from the
  remainder of one per-stream allowance, or say the bound is per pull.
- **9. (§7.6 lines 1435-1441)** A `Generator` that stops on a `Halt` that is neither its yield
  `Halt` nor the sentinel is classified `Returned`, but a generator's result kind is `Yielded`. Make
  that case `Failed{Internal}`, since the program ended without producing or exhausting.

VERDICT: NOT CONVERGED
