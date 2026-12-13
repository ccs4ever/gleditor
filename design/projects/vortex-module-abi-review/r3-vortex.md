# Round 3 critique: Vortex & Spool-Mesh Expert (vortex-module-abi.md)

Paths below are relative to the repo root.

Tally: 0 BLOCKING, 6 MAJOR, 5 MINOR.

Abbreviations: `X/` is `apps/common/xanadu/`, `V/` is `apps/common/xanadu/vortex/`, and `Z/` is
`apps/common/xanadu/zigzag/`. Design-document line numbers refer to revision 3 of
`design/vortex-module-abi.md` (3013 lines) in the current tree. No build or test was run; every
claim below was read from source.

Revision 3 closes the round-2 findings it set out to close. The cut floor, the one-owner scope rule,
the `OpenScope` refusals, the trampoline with `YieldPoint`, and classification from where the run
stopped are all the right mechanisms. The six new MAJOR findings are places where those mechanisms
meet a VM fact the text does not yet state. Two of them are in rules the revision introduced (the
cursor pool, and the scope and call sentinel). One is a fallback that I wrote in round 2 and that is
wrong (finding 6). None needs a redesign.

## Status of previous BLOCKING/MAJOR findings

- R2.1 (Vicon `until` cuts through ABI scopes): PARTLY. PR-3's cut floor, the captured `ChoiceDepth`
  in Vicon `until`, and the OAF-3 and §16.1 rows are correct and cover barrier 0 (`V/vortex_vm.cpp`
  `cut`, `:2197-2240`). Two residues: the fallback I proposed refuses emitters that are correct
  today (new finding 6), and the floor is set "when it enters a call" without naming `pull` (MINOR
  7).
- R2.2 (context-level calls mint cells outside the LIFO rule): RESOLVED. §7.5 rule 4 refuses
  `verifyAndLink`, `publish`, `retire`, `instantiate`, `ModuleBuilder::finish` and context-level
  `makeScalar` with `OpenScope`; `makeScalar(CallScope &, ...)` and `createCallable` take the scope;
  instances record `(cell, epochOfCell)`; the §16.1 "Minting under open marks" row exists. The same
  hazard still applies to the cursor pool that revision 3 added, which is new finding 1.
- R2.3 (host entry path and outcome classification unspecified): PARTLY. §7.6 now has a trampoline
  per convention, `YieldPoint`, and a classification by the pc where `run` stopped, and
  `ExecutionResult::stopped` is set at the one stop site (`V/vortex_vm.cpp:5677-5683`). The cited
  facts hold: `run` leaves the pc on a `Halt` it does not execute (`:5718-5745`) and `Fail` finds a
  sentinel under every call (`V/vortex_stdlib.cpp:2467`). Open: the sentinel is the scope's in two
  places and the call's in one (finding 2), and `query` has no entry (finding 5).
- R2.4 (cell and scratch sub-ceilings need arena accessors): RESOLVED. PR-19 names the four
  accessors, §7.8 says the cell ceiling is absolute (`cellCount() + N`,
  `allocationLimit() - cellCount()`), and the root defaults are in the settings table. The accessors
  are sufficient for fuel (`workRemaining`, `restoreWorkRemaining`), cells (`setCellCeiling`) and
  scratch. Two defects in how the root defaults and the cell ceiling behave are new findings 3 and
  4\.
- R2.5 (successful calls leave their cursor and cells behind): PARTLY. The pool, the `Rollback` end
  and the reclaim policy are the right shape, and the settings row `vortex.abi.reclaim_cells`
  exists. As specified the pool cursors are minted under an open mark and the collection is refused
  by `LinkedFromOlderCell` in the steady state (finding 1).

Round-2 MINOR findings: R2.6 (`copyFor` names one arena) RESOLVED at line 1036. R2.7 (P14 cost
contradiction) RESOLVED: PR-14 now states one increment and one decrement per `step`. R2.8
(cancellation carrier) RESOLVED in §7.7. R2.9 (`DefinitionRef` is a rank walk) RESOLVED in §6.7
("Definition table in the registry"). R2.10 (step price is an estimate) closed: §12.3 now prints the
26-instruction count and states that the template fails the gate.

Round 1 items closed in round 2 were not reopened. I rechecked R1.1 and R1.2 (LIFO and scope
rollback) because §7.5 changed, and they hold as written; finding 2 is about which choice point the
scope rule names, not about the rule.

## BLOCKING

None.

## MAJOR

### 1. (§7.5 lines 1191-1203) Pooled cursors are minted under an open mark and block reclaim

Full title: The cursor pool spawns each cursor at first use, inside an open mark, so a rollback
truncates a cell the pool still holds, and a surviving cursor is linked from an older cell that
makes `reclaim` decline every time.

**Problem:** §7.5 says "`spawnCursor` runs once per depth" and each entry resets the pc at exit. The
first call at a depth runs inside the scope that `beginScope` already opened, so its mark is
outstanding. Two things follow.

1. **Truncation.** `spawnCursor` mints a cursor cell and links it onto `home +d.cursors` above the
   mark. A `Rollback` end, a failed call (`backtrack` to the sentinel) or a stream `Abandon` calls
   `release(mark)`, which truncates every cell minted since and advances the epoch. The pool still
   holds the number. The next call runs `setCursorOpcode(cursor, entry)`, and `writeCursorCell`
   calls `setValueBits` on whatever cell now has that number if the arena `contains` it. That
   overwrites an unrelated scalar or result cell with an `OpHandle` value. The VM tables keyed by
   the cursor number (`cursorPC_`, guard stacks, activation frames) also keep the old key. The §16.1
   row "a failed call followed by a successful call that reuses the released cell numbers" tests
   `cellReferences_` and would not catch this.
1. **Reclaim never succeeds.** Suppose no rollback happens. The cursor at depth 0 is minted after
   the newest generation was published, so it lies above `pinned` (line 1202 defines `pinned` as one
   past the newest live generation). `home` is a low cell, and `spawnCursor` links it posward to
   that cursor. `reclaim` returns `LinkedFromOlderCell` when a cell below the floor links into cells
   that would move. Every collection is declined, and the document says a declined collection "is
   logged and is not an error". A host that publishes once and then calls 10,000 times grows without
   bound, which is the defect R2.5 reported. Each later pooled cursor is linked from the previous
   one and is refused in the same way. The registry rewrite from `Reclaimed::moved` (§7.4) does not
   cover `cursorPC_` and the other cursor-keyed tables either.

**Evidence:** `V/vortex_vm.cpp:666-680` (`spawnCursor`: `makeCell`, optional name cell, link onto
`rankTail(home, cursors)`); `V/vortex_vm.cpp:658-664` (`writeCursorCell`, guarded only by
`contains`); `Z/arena_manifold.cpp:2796-2812` (`release` starts a later epoch and resizes `slots_`);
`V/vortex_core.cpp:47-49` (`home_` is a cell made at core construction);
`Z/arena_manifold.cpp:2951-2967` (`LinkedFromOlderCell` for any `dense < floor` cell whose link ends
in `[floor, count)`); `Z/cell_views.hpp:258-262` (`rankTail` is `lastOf(rank(...))`); document lines
1191-1196, 1197-1206 and §16.1 "Cost of calls".

**Fix:** Spawn the whole pool in `Runtime::createContext`, before any mark and before the first
module import: one cursor per depth up to `vortex.abi.max_scope_depth`, no name cell. The price is
one cell and one link per depth, 128 of each at the default, and idle cursors have a `nullopt` pc.
They then lie below every mark, below every generation, and below `pinned`, so no release truncates
them and no reclaim moves them. State that a push past the pool is `FaultKind::Budget` with
`BudgetDetail{Depth}`, and delete "spawn at first use". Add two §16.1 rows: a `Rollback` scope at
first use followed by a successful call at the same depth; and a context that publishes once, makes
10,000 successful calls, and has `reclaim` succeed at least once.

### 2. (§7.5 line 1106, §7.6 line 1307) The sentinel belongs to the scope here, the call there

Full title: Rule 2 gives each call "an arena mark and the current choice depth" but no choice point,
while §7.6 classifies by "the scope's sentinel". A failing call then lands on the scope's own choice
point and undoes every earlier call in that scope.

**Problem:** §7.5 line 1143 makes a scope one choice point with a sentinel alternative. Line 1106
says each call "pushes a call entry above the scope, taking an arena mark and the current choice
depth". It does not say the call pushes a choice point. Line 1307 then reads `NoSolution` from "the
scope's sentinel". Read together, a call has no sentinel of its own, so `Fail` inside call 2
backtracks onto the scope's choice point. `backtrack` pops that point and releases its mark
(`V/vortex_vm.cpp:2162-2166`). Consequences:

- The release truncates every cell minted since `beginScope`, including call 1's result cells. The
  document says a `Reference` result is valid "until its scope ends" (§7.4), so it now reads a
  reused cell.
- The scope's choice point is consumed, so the scope no longer has a sentinel or a mark. Its
  `end(Rollback)` then backtracks into whatever lies below, which is an outer entry.
- If the call entry's mark is a bare `arena.mark()` above the scope's, `backtrack`'s `release` of
  the scope's mark is out of order. `release` refuses it, and `expectMarkOrder` only logs
  (`Z/arena_manifold.hpp:317-319`, "a refused release only logs"), so the choice point is consumed
  and the VM tables are restored while the arena is not.

The goal drivers push one sentinel per activation, not per scope
(`V/vortex_stdlib.cpp:2467,2515, 2542`). The document also never says what a successful return does
with choice points a routine left above its base. They must be cut, or the next call's marks stack
above them.

**Evidence:** `V/vortex_vm.cpp:2153-2166` (pop, then `release(cp.mark)`);
`Z/arena_manifold.cpp:2635-2645,2678-2680` (`markOrderRefusal`, `release`);
`V/vortex_stdlib.cpp:2460-2503`; document lines 1104-1114, 1143-1146, 1303-1310, 1373 (`NoSolution`
"ended on the scope's sentinel").

**Fix:** Replace the second sentence of rule 2 with: "Each call pushes its own sentinel choice point
on the pooled cursor of its depth with `pushChoicePoint(cursor, goalSentinelOp())`, as `goalProduce`
does. That choice point, with its mark and depth, is the call entry. The scope's own choice point is
only the `Rollback` target: every call's sentinel sits above it, so no `Fail` lands on it." Then
say: a return pops the entry with `cut(base)` (writes stand, leftover alternatives are dropped); a
failure or cancellation runs the `while (choiceDepth() > base && backtrack(cursor))` loop; a yield
transfers the entry. Change §7.6 line 1307 and the §7.7 table row to "the call's sentinel". Correct
the price paragraph (line 1159): one `ChoicePoint` copy per scope **and per call**. Add a §16.1 row:
two calls in one scope, the second fails with `NoSolution`, and the first call's `Reference` result
still reads and the scope still ends with `Commit`.

### 3. (§7.8 lines 1461-1463, §16.1) The root budget is applied once, so it is a lifetime cap

Full title: `Runtime::createContext` applies the root fuel and cell ceiling once, but the settings
table describes them per call. Fuel only decreases and the cell ceiling is absolute, so a long-lived
context stops working.

**Problem:** The text says the root account takes the settings, "which `Runtime::createContext`
applies to every new context before its first call", and `nullopt` inherits "the caller's remaining
value". The table says root fuel is "a runaway call spends at most this much" and root cells is "a
call may mint at most this many cells above its entry". Those are per-call statements. The mechanism
is not. `workRemaining_` is a counter that `consumeWork` decrements and nothing refills, and
`allocationLimit_` is an absolute slot count. Set once at creation, root fuel is a lifetime
allowance of 100,000,000 units for the context, and the root cell ceiling is a limit of 1,048,576
cells in the whole arena, which holds the bootstrap, every module, and all uncollected garbage.
After the allowance is spent, every default call fails with `Budget`. The reclaim policy lowers the
cell count, but fuel never recovers. The §16.1 row "a default `BudgetLimit` exhausts at the root
settings and never runs unlimited" cannot distinguish the two readings, and the 10,000-call rows
spend fuel on the same counter. §6.7 line 593 also defaults `InstanceOptions::budget` to "the root
account", so the same question applies to initializers.

**Evidence:** `Z/arena_manifold.hpp:707-735` (`setExecutionLimits` sets both; `consumeWork` only
decrements; `restoreWorkRemaining` is the only way to refill); `Z/arena_manifold.cpp:2051-2056`
(absolute compare with `slots_.size()`); document lines 1461-1463, 1506-1507, 593.

**Fix:** Add a sentence to §7.8: "A call that starts with an empty LIFO stack (no enclosing call)
sets each dimension afresh: fuel to `request.value_or(root fuel)`, the cell ceiling to
`cellCount() + request.value_or(root cells)`, scratch likewise. On exit it restores the context's
resting limits (`restoreWorkRemaining(nullopt)`, the unlimited ceiling). A nested call or a call
inside a scope with a budget takes the smaller of its request and the enclosing remainder." State
that the resting state is unlimited because no VM code runs between calls, and say which ABI
operations that mint cells (`makeScalar`, `adopt`) run at rest. Add a §16.1 row: 10,000 default
calls on one context each succeed, and a single call that spends more than the root fuel fails.

### 4. (§7.7 lines 1348-1356, §16.1 Budgets) Cell-ceiling exhaustion is an untyped failure

Full title: The arena throws `std::runtime_error` when `allocationLimit_` is reached, so a call that
exceeds `BudgetLimit::cells` surfaces as `Failed{Internal}`, and PR-19 does not touch the throwing
file.

**Problem:** §16.1 requires that "fuel, cycles, cells, scratch, and depth each exhaust
independently" and §7.7 gives `BudgetDimension::Cells`. A budget fault gets its kind from `faultOf`,
which returns `Budget` only for a `zigzag::BudgetExhausted`. The fuel path (`consumeWork`), the
scratch path (`intern`) and the VM's own depth sites throw that type. The cell path does not:

```cpp
if (slots_.size() >= allocationLimit_) {
  throw std::runtime_error("ArenaManifold exhausted: cannot allocate beyond " + ...);
```

`step` catches it and sets `.fault = faultOf(error)`, which is empty. The ABI's own rule then maps
"an `ExecutionResult` failure with no typed kind" to `Internal`. A call that runs out of cells is
reported as an internal error, `BudgetDetail` is never set, and the per-dimension row cannot pass
for `Cells`. PR-19 lists only `Z/arena_manifold.hpp`, and PR-13's "the 596 other sites stay untyped"
includes this one by default.

**Evidence:** `Z/arena_manifold.cpp:2051-2056` (the throw); `Z/budget_exhausted.hpp:17`
(`BudgetExhausted : std::runtime_error`); `V/vortex_core.hpp:277-282` (`faultOf` tests
`dynamic_cast<const BudgetExhausted *>`); `V/vortex_vm.cpp:4685-4691` (`step`'s catch);
`tests/xuzz/arena_federation_test.cpp:1266` (matches only the substring "cannot allocate beyond").

**Fix:** Add to PR-19: `Z/arena_manifold.cpp:2052` throws `BudgetExhausted` with the same message.
It derives from `std::runtime_error`, so callers and the test above are unchanged; price: none.
Fallback if declined: the ABI reports `Cells` exhaustion as `Failed{Internal}` with the arena
message, and §16.1 drops the cell dimension from the independent-exhaustion row. Add a §16.1 row
that a call over its cell budget is `Failed{Budget}` with `BudgetDetail{Cells}`.

### 5. (§7.6 lines 1286-1310, line 1234) `query` has no entry, item shape or unbound argument

Full title: `Context::query` for a `PredicateSet` has no host entry, `Item` carries one value for a
predicate that binds several, and `QueryRequest::arguments` cannot say that an argument is unbound.

**Problem:** The "Entry and classification" bullets cover frames, closures, fragments, wing routines
and host routines. `PredicateSet` has no routine descriptor (lines 1799, 1817) and §9.4 gives only
`LogicDescriptor{updateView}`, so nothing says how a predicate becomes runnable ops, a yield `Halt`
and a resume op. The in-tree driver does it with `lowerQuery`, which compiles the goal and the
transitive closure of reachable predicates into the arena. `SolutionDriver` mints its own
`#LOGIC_EXHAUSTED` sentinel, resumes at the lowered `failOp` (not at `goalFailOp()`), and reads the
solution by dereferencing each query variable. The classification text (pc on the yield `Halt`
versus pc on the sentinel) is the same idea, but its inputs are not specified for logic.

Two interface gaps follow. `QueryRequest::arguments` is `std::span<const Value>`, and `Value` has no
unbound member (`Absent` means "no value", §7.3), so a host can only ask a ground question and
receive true or false. And `Item { OwnedValue value; }` is one value, while a solution is one
binding per unbound variable. §11.5 promises "Queries return a logic stream" and §16.2 tests it, so
an implementer must invent all of this.

**Evidence:** `V/logic_compile.hpp:318-330` (`LoweredQuery{entry, haltOp, failOp, variables}`);
`:343-360` (`SolutionDriver`, `solution()`); `V/logic_compile_core.cpp:878-890`
(`sentinel(... mintOpcode(Halt, "#LOGIC_EXHAUSTED"))`), `:916-950` (resume on `query.failOp`; pc
compared with `haltOp` and `sentinel`), `:952-975` (bindings read per variable); document lines
1234, 1317, 1799, 1817, 2105-2112.

**Fix:** Add a bullet to §7.6: "`query` lowers `predicate(arguments)` with `lowerQuery` into the
call's cell range. The lowered `entry`, `haltOp` and `failOp` play the roles of trampoline, yield
`Halt` and resume op; no second sentinel is minted, and the call's sentinel of finding 2 is the
floor. Each query recompiles the reachable predicates and releases them with the entry; this is
priced in OAF-11's benchmark." Replace `arguments` with `std::span<const QueryArgument>` where
`using QueryArgument = std::variant<Value, Unbound>` and `struct Unbound {}`. Replace `Item` with
`struct Item { std::vector<OwnedValue> values; }`: one value for a generator, and for a query the
`Unbound` positions in order. If the owner prefers not to fund this in ABI 1.0, mark `query`
`Unsupported` in §7.2 and §11.5 and add it to §19; do not leave §11.5's promise unbacked.

### 6. (§7.5 lines 1176-1178, OAF-3 lines 2598-2600) PR-3 fallback refuses correct emitters

Full title: The fallback "refuse any `Cut` whose barrier is not the output of a `ChoiceDepth`"
rejects VQL contract scopes and Prolog negation, which compute their barrier with `Add`.

**Problem:** The fallback wording is mine. In round 2 I proposed it as the alternative if the owner
declined the floor, and I did not check the emitters. Two production frontends cut to an offset of
the captured depth, not to the depth itself:

- VQL contract scopes: `depthOffset(depth, k)` emits `Add depth, k` and cuts to its output for
  `#CONTRACT_FAILURE_CLEAN`, `#CONTRACT_ROLLBACK_CLEAN` and `#CONTRACT_ROLLBACK_NESTED`.
- Prolog negation: `openNegationScope` cuts a `!` inside `\+ G` to `afterChoice`, the output of
  `Add slot, 1`.

Under the fallback `verify` refuses both, so declining the floor would make VQL contract matching
and Prolog negation unloadable. The fallback is also weaker than the floor: it cannot catch a
computed barrier below the call's base, which only the floor clamps. The document claims (OAF-3 and
§16.1) that "the conformance row below still holds" without the floor; it holds only for the
literal-barrier case.

**Evidence:** `X/vql/compile_contract.cpp:477-485` (`depthOffset`), `:120,144-145` and
`:129-131,150-152,162-164` (the cuts); `V/logic_compile_core.cpp:603-619` (`afterChoice` from
`Add`), `:627-630` (`emitCutTo`); `X/vagent/compiler.cpp:1225-1229` (VAgent passes a depth operand).

**Fix:** Replace the fallback with: "`verify` refuses a `Cut` whose barrier operand is a constant or
has no producer in the graph, and accepts a barrier that is a `ChoiceDepth` output or the output of
`Add` or `Sub` of one with an integer constant. This catches the literal and zero-input forms; it
does not catch a computed barrier below the call's base, which only the floor does, so declining
PR-3 weakens the guarantee from 'no cut crosses a scope' to 'no literal cut crosses a scope'." Add
both emitters as `verify` acceptance cases to OAF-3, and make the §16.1 row say which of the two
guarantees holds under each choice.

## MINOR

### 7. (§7.5 lines 1172-1175) The floor is set "when it enters a call", and `pull` is not named

A generator resumed by `pull` runs VM steps that can emit a `Cut`. Say that `pull` sets the floor to
the stream entry's base and restores the outer floor on return, as `invoke` does. Without it a
resumed generator runs with floor 0 and the barrier-0 hazard returns for streams.

### 8. (§7.6 lines 1288-1310) Closure callees and wing routines are not in the classification

A closure callee runs through `ApplyClosure` (`V/opcode_kind.hpp:111`), not `InvokeFrame` or
`RunCall`; the Entry bullet names only the latter two. A `WingRoutine` ends on its own `Halt`, not
on "the trampoline's own `Halt`". Add "`ApplyClosure` for a closure callee" and "any `Halt` other
than the yield `Halt` and the sentinel is `Returned`".

### 9. (§7.8 line 1465) `Usage` by difference reads zero cells after a rollback

A `Rollback`, a failed call or a stream `Abandon` truncates cells and scratch
(`Z/arena_manifold.cpp:2809-2812`, `slots_.resize` and `scratch_.resize`), so a difference taken
after the pop is zero for a call that hit its cell ceiling. §16.1 says "usage is present on
failure". Read `cellCount()` and `scratchBytes()` when `run` returns, before the entry is popped.

### 10. (§7.5, trampoline cells) `opcodeMap_` keeps entries for released trampoline ops

`mintOpcode` registers the op cell in `opcodeMap_` (`V/vortex_vm.cpp:506-515`), and `backtrack`
restores neither that map nor `cursorPC_`. After a truncating pop, a stale entry names a reissued
cell number as an opcode until `pruneAssemblyState` runs (`:531-546`, which clears an entry only
when its cell is gone). `SolutionDriver` and `CompileArea` call it after release
(`V/logic_compile_core.cpp:907-913,994`). The document does not say the Context does. State that it
does, after any truncating end, and price it: the function walks every table, so it costs
O(`opcodeMap_` size) per truncating pop.

### 11. (§7.7 lines 1352-1353, PR-13) The typed `goalProduce` and `goalResume` have no ABI consumer

§7.6 has the Context run its own entry, sentinel and yield (pooled cursor, trampoline,
`YieldPoint`), and `goalProduce` spawns its own cursor and pushes its own sentinel
(`V/vortex_stdlib.cpp:2460-2503`), so the ABI cannot call them. Typing their return value then
serves only the `std:goal` routines, which read `nullopt` as failure. Either state which ABI path
calls them, or drop that third change from PR-13 (YAGNI; the header split and the `stopped` flag
stay).

VERDICT: NOT CONVERGED
