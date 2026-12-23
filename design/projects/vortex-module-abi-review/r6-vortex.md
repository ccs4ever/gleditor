# Round 6 critique: Vortex & Spool-Mesh Expert (vortex-module-abi.md)

Paths below are relative to the repo root.

Tally: 0 BLOCKING, 3 MAJOR, 5 MINOR.

Abbreviations: `X/` is `apps/common/xanadu/`, `V/` is `X/vortex/`, and `Z/` is `X/zigzag/`.
Design-document line numbers refer to revision 6 of `design/vortex-module-abi.md` (3,452 lines) in
the current tree. No build or test was run. Every claim below was read from source.

Focused round (brief-common.md): only BLOCKING and MAJOR findings, plus at most five MINOR bullets.
I do not re-ask for a journal, for the `W` set, or for any refused item (r5 S1 to S11). Finding 1
below rests on evidence the document does not weigh (the arena's conditional trail, and the ops that
produce computed subjects). It does not revive S3.

Areas reviewed: the shared-code and image-code boundary (§6.4, §6.7), frame backing cells and
`InvokeFrame` redirection, the `Halt`-under-frame refusal, the per-instance image import (§6.9,
§7.10), `forEachCellKeyedTable` and its 14 containers, the `Commit`-end `forgetCells`, the closure
counters in the ledger (§7.8), PR-19 (`faultOf` as `{kind, dimension}`), and PR-21
(`olderLinksOwned`) against `reclaim`'s mark and copy phases.

## Status of previous BLOCKING/MAJOR findings

- R5.1 (a `Commit` call leaves its own cells' VM entries behind): RESOLVED. Rev 6 does not take my
  fix (refused as S4) and the replacement is sufficient. `ReturnFrame` leaves keys only on the
  trampoline's own result slots (`V/vortex_frames.cpp:904-916`), the context minted those and can
  list them, and `forgetCells` removes them. `rekeyAfterReclaim` now covers every container that
  `pruneAssemblyState` walks (`V/vortex_vm.cpp:531-556`) and drops an entry that names a dead cell,
  so a stale key cannot misname a survivor after `publish` collects. I re-derived the rekey rule:
  after a compaction every number below `cellsAfter` is held by an unmoved survivor (never a key of
  `moved`) or by a mover (a value of `moved`), so "neither key nor value of `moved`" is exact. The
  quadratic `ChoicePoint` copy cost (`V/vortex_vm.cpp:2101-2121`) no longer grows without bound.
- R5.2 (the journal does not see scalar writes): RESOLVED by deletion. `W`, `releaseResults`, and
  the journal are gone. The property they were meant to give (a published module is its published
  bytes after any call) is no longer restored. It is now assumed from confinement, and the document
  does not enforce that assumption. That residual is finding 1, not a reopening of R5.2.
- R5.3 (closure counters outside the ledger): PARTLY. The ledger row (line 1675), the per-call
  `beginProgram()` and restore (lines 1704-1717, matching `V/held_closure.cpp:103-110`), and the
  70,000-call row (line 3215) are right. The typed `Budget` stop for the three cap sites is not
  implementable as PR-19 words it, and the fix text I gave in r5 was wrong on this point: finding 3.
- R5.4 (no carrier for `BudgetDetail`, from r4): RESOLVED. I counted the sites. `faultOf(error)` is
  stored 17 times in `V/vortex_vm.cpp` (`:1622,1739,1829` in a `Refusal`;
  `:4633,4690,4818,4844, 4856,4883,5317,5351,5373,5443,5471,5501,5531,5637` in `.fault =`), plus
  `V/vortex_contracts.cpp:191` and `V/vortex_resume.cpp:104`: 19, as the document says. The six
  `maxCyclesMessage` stops are `V/vortex_vm.cpp:1391,5756`, `V/vortex_apply_lens.cpp:26`,
  `V/vortex_apply_shape.cpp:138`, `V/vortex_shape_project.cpp:48`, and `V/vortex_streams.cpp:247`
  (`grep` finds exactly these). R5 MINOR 4 is applied; my line `:5016` was wrong (S11 stands).
- R5 MINOR 5 (pc on the sentinel, `Cancelled` end): RESOLVED (`NoSolution` row, line 1595; §7.14
  names `Cancelled`). MINOR 6 (build tables fresh): RESOLVED (line 2113). MINOR 7 (`maxBackingCells`
  restore): RESOLVED as a documented precedent (lines 1711-1714). MINOR 8 (what cannot be
  collected): PARTLY. The absorbing refusal region is stated (lines 2149-2153). That a generation
  under a refusal region is not freed even when nothing live sits above it is only implied by "pops
  from the top".

## Verified, no finding

These are the points the brief names where I checked the document against the code and found it
sound, so the next round need not repeat them.

- **`Halt` under a frame.** Both refusals exist: `V/vortex_vm.cpp:4758-4760` (the `step` path) and
  `:5729-5731` (the `run` loop). `GraphEntry`, wing-bound `Routine`/`Generator`, `Initializer`, and
  `Fragment` all end or park on a `Halt`, so the class split follows the code. A frame body must end
  on `ReturnFrame` (`:4785-4790,5571-5574`), which fits the trampoline of §7.6.
- **Redirection of output wings.** `VortexVM::inputsOf`/`outputsOf` map each slot through
  `runtimeSlot` to the innermost frame's backing cell (`V/vortex_frames.cpp:430-453`). The raw
  `core_.inputsOf/outputsOf` calls left in the VM are `V/vortex_vm.cpp:2357,2458` (pipeline
  preflight), `:2617-2618` (guard opcodes, which apply `runtimeSlot` themselves), `:3750-3751`
  (`Linked`, correctly refused by name), and `V/vortex_frames.cpp:744-778` (frame opcodes, which
  redirect the slots they write). `New` and `Clone` use the redirected pair
  (`:4101-4102,4210-4212`).
- **Guard tables.** `guardStacks_`, `pendingGuardChecks_`, `guardScopes_`, and `mutationGroups_` are
  keyed by cursor and are not in the 14. That is sound: `Halt` refuses while any of them is live for
  the cursor (`V/vortex_vm.cpp:4758-4780`), so none holds an entry at a `Returned` end.
- **`forEachCellKeyedTable`.** The 14 match `pruneAssemblyState` exactly (12 maps and sets,
  `streamCursor_`, and the resume pair counted once; `V/vortex_vm.cpp:531-556`,
  `V/vortex_resume.cpp:198-211`).
- **PR-21 mark and copy phases.** `live`, `work`, and `reach` are defined before the refusal loop
  (`Z/arena_manifold.cpp:2937-2944`), so a `reach(target)` there is legal. The work loop still asks
  `mayMove` of every reached cell (`:2979-2982`), so `Unmovable` survives. The copy loop renumbers
  `valueBits`, `pos`, `neg`, and `dim` of every copied cell, below-floor holders included
  (`:3043,3048-3050`). `result.moved` records only cells at or above the floor, which is what the
  rekey rule assumes. `olderLinksOwned` is mechanically sound.

## BLOCKING

None.

## MAJOR

### 1. (§6.4 lines 481-510, §18 line 3404) Write confinement holds for visible subjects only

Full title: The static `WritesPublishedCode` rule covers three operand positions. Any other path
that writes a cell of `S` corrupts shared code for every later call and instance, and the only
detection is an export that an in-process module never reaches.

**Problem:** §6.4 rests the digest on one invariant: "Execution must never write or link a cell of
`S`" (line 481). Two mechanisms carry it. Redirection confines the output wings and bound outputs of
ops whose slot is a frame local. The `verify` rule refuses a frame op whose output-wing target,
bound `New`/`Clone` output, or first input of a `sourceMutatingFrom` op is not a local (lines
496-503). Three things get past both:

1. **A local that holds a reference to an `S` cell.** A source-mutating op writes the referent of
   its subject, not the subject slot: `resolveCell` reads `cellReferences_` first
   (`V/vortex_vm.cpp:190-203`), and every backing cell starts with an entry that any op can fill
   (`references.set(backing, std::nullopt)`, `V/vortex_frames.cpp:624`). A program can produce such
   a reference with no unusual opcode. The `d.stdlib` rank hangs every module cell off `home`, and
   `Link` read, `Linked`, and `Find` return the neighbour's number
   (`V/vortex_vm.cpp:3716,3735, 4172`). `CellOfInt` with a computed operand is allowed by the tree
   (`V/opcode_table.hpp:322-353, 1434-1448`: only a constant operand is refused at export). The
   document names this case (lines 506-508) and answers it with "export recomputes the id".
1. **The other end of a link write.** `ArenaManifold::link` writes both ends and evicts the occupant
   of each (`Z/arena_manifold.cpp:2282-2300`). `Link` with a target operand and `ApplyShape`
   (`V/vortex_apply_shape.cpp:241-247`) write the target's row. The rule checks the subject only, so
   a non-local target operand (a constant or slot cell of `S`) passes `verify`.
1. **What follows from a write.** Revision 5 emptied written cells after each call. Revision 6
   deletes that, and shared code is the same `S` for every instance (§6.4 table). A write therefore
   persists and every later call runs altered code. The registry still holds the original
   `ModuleId`, and `verifyAndLink` of an equal package returns the live generation by id without
   rehashing (lines 614-620). Export recomputation finds it only if someone exports, and a module
   that runs in one process never does.

The §18 reason for rejecting a guard (line 3404) is "a check in each arena mutator". That is not the
only enforcement point. The arena already records every write to a pre-existing cell, as a
by-product of backtracking.

**Evidence:** `Z/arena_manifold.hpp:188-197` ("Only cells older than the innermost mark are ever
saved": every write to a cell that existed before the call, `S` included, adds a `TrailEntry` with
its `dense` index); `Mark::trailSize` is public (`:206-225`); `discard` clears the trail only when
the last mark leaves (`Z/arena_manifold.cpp:2662-2676`), so the entries are readable at a `Commit`
end before the cut. Every call has a sentinel mark (§7.5). The existing P15 guard tests only
`opcodeMap_` and `groupOwners_` membership (`V/vortex_core.cpp:311`, `V/vortex_vm.cpp:271-281`), so
it does not cover operand slots, constants, descriptors, or links. `exportRefusal` and
`computedOperand` appear nowhere in the document (`grep`). Document lines 481-510, 614-620,
3404-3406.

**Fix:**

- Keep the static rule as the early refusal, and name the target operand of a `Link` write as a
  fourth checked position (it must be a local, or the write is `WritesPublishedCode`).
- Add the runtime check that makes the invariant true. In `Z/arena_manifold.hpp` (already in PR-19
  and PR-21) add a const accessor over the trail since a `Mark`, and the shadow list since
  `Mark::shadowCount` for a base-resident module (finding 2). At each `Commit` end (`Returned`,
  `close(Commit)`), before the cut, the context tests each entry's `dense` against the cell range of
  every published shared-code generation. The importer mints a module's cells in one loop
  (`V/vortex_stdlib.cpp:3693-3705`), so the range is contiguous. The context records it at `publish`
  and rewrites it from `moved` like any registry cell. A hit ends the call as
  `Failed{Malformed, WritesPublishedCode}` through `Rollback`, and the trail undoes the write. Cost:
  one scan of the call's trail entries, nothing per write.
- Reword lines 506-508 to say the runtime check is the guarantee and export recomputation is the
  cross-check. Change §18 item 3 to reject only a per-mutator guard and cite the trail check as the
  replacement.
- Add §16.1 rows: a frame whose local holds a link-walked reference to a constant of its own module
  and writes it is `Failed{WritesPublishedCode}` and the `ModuleId` still recomputes; a `Link` write
  whose target is a module cell is refused the same way; the next call reads the original code.

### 2. (§6.7 lines 652-661, §7.10 line 1941) No image path for a base-resident module

Full title: The instance image cannot be built for a base-resident module. `instantiate` "promotes
the module's `S_copy` into a scratch store", but `promote` does not expand a base cell the arena has
not shadowed, so a base-resident module with an image-class export has no working image path.

**Problem:** §7.10 says a base-resident module "costs a context nothing but `registerProgramOps`",
so a context over a read-only base sees the module's cells as unshadowed base cells. §6.7 says an
image-class export is run in an image that `instantiate` makes by promoting `S_copy` into a scratch
store and importing it. `promote` does not copy those cells. Its walk skips expansion of any cell
that is not the root, not ephemeral, and not held by the arena (`holdsOwn`): "A base cell only read
through the overlay is an existing endpoint, not a request to copy the document reachable beyond
it". So the walk from the module cell `M` copies `M` and its immediate neighbours and stops. The
neighbours enter the copy as persistent references of the base store, which the scratch store does
not hold, and the function itself logs the hazard ("base store != destination (latent wrong-cell
hazard for repoints)"). PR-7's `followEdge` narrows the walk but does not change the skip. The
document shows no other source of the image: `importModuleFromStore` treats every non-home cell of
the store it is given as one module (`V/vortex_stdlib.cpp:3666-3670`), so it cannot be pointed at
the base. A worker context over a base (§7.10) is the case this design names for sharing modules,
and every VAgent or `GraphEntry` module there is image-class. An implementer is blocked.

**Evidence:** `Z/arena_manifold.cpp:3170-3177` (the skip), `:3316-3326` (the base/destination
mismatch refusal and warning), `:296-298` (`holdsOwn` is `denseOf(ref).has_value()`);
`V/vortex_stdlib.cpp:3666-3670`; document lines 652-661, 755-770, 1941-1943.

**Fix:** State where an image-class module lives, and make it true by construction. The smallest
choice that matches the code: a module with an image-class export is always arena-resident in the
context that instantiates it. `verifyAndLink` imports it through the importer (ephemeral cells,
which `promote` expands), and publication of such a module into a base store is `Unsupported` in ABI
1.0 (a module with only shared-code exports promotes to the base as designed). Say so in §6.7 and
§7.10. If the owner wants base-resident image modules, the image needs a store-to-store copy that
the tree does not have, and that is a new proposal-register entry with its own price. Add a §16.1
row: `instantiate` of an image-class module published to a base store refuses with `Unsupported`,
and the same module imported into the arena instantiates and runs.

### 3. (§7.8, PR-19 line 2993) PR-19 cannot type the closure-cap stops as written

Full title: PR-19 says the three closure-cap sites in `V/vortex_closures.cpp` "become typed
`Budget`". Those sites return a `std::expected` error that has no fault field, the function-level
catch turns a re-thrown `BudgetExhausted` into an untyped error, and `ClosureDescriptorError` is not
in the register's file list.

**Problem:** The fix I gave in r5 was "`.spentBudget()` at the three `fail` sites". That cannot
compile. `makeClosureValue`'s `fail` lambda returns `std::unexpected(closureError(message))`
(`V/vortex_closures.cpp:800-803`), and `spentBudget()` is a member of `ExecutionResult`, not of
`std::expected`. `ClosureDescriptorError` is `struct { std::string message; }`
(`V/vortex_vm.hpp:179-181`). The cap refusals at `:807-808` and `:837-840` therefore carry no kind.
Line `:1261` is `if (!value) return fail(value.error().message)` in `CreateClosure`, whose `fail` is
the opcode's `ExecutionResult` lambda, and it cannot tell a cap stop from a descriptor error,
because the text is all it has. A budget stop that is a thrown `BudgetExhausted` (the `consumeWork`
loop at `:846`) is rethrown by the inner catch (`:866`) into the function-level
`catch (const std::exception &)` at `:868-870`, which returns `closureError(error.what())`: untyped
again. So a fuel stop during closure creation also reads as `Failed{Internal}`. The document's own
sentence at line 2993 and the §16.1 "Budgets" row ("`BudgetDetail` ... empty for a site that does
not say") depend on this being typed, and an implementer who follows the register cannot build it.

**Evidence:** `V/vortex_closures.cpp:800-808,837-840,846,862-870,1256-1272`;
`V/vortex_vm.hpp:179-181`; `V/vortex_core.hpp:306-336` (`spentBudget` and `causedBy` on
`ExecutionResult`); document lines 1675, 1704-1717, and PR-19 (line 2993).

**Fix:** Add `V/vortex_vm.hpp:179-181` to PR-19's files and give `ClosureDescriptorError` an
`std::optional<FaultKind> fault` (the closure caps have no `BudgetDimension`, so
`BudgetDetail::dimension` is `nullopt`, which §7.7 already allows). The three cap sites set it. The
function-level catch at `:868` copies `faultOf(error)` into it instead of dropping it.
`CreateClosure` at `:1261` builds its `ExecutionResult` from the error's fault, and the other
consumers of the `expected` (`V/held_closure.cpp:865,905,921,951`) keep reading the message. Reword
the PR-19 row and the price ("three closure-cap sites") to say this. Add a §16.1 row: a closure
creation that stops on `maxValuesCreated` and one that stops on fuel are each `Failed{Budget}`.

## MINOR

- **4. (§7.8 lines 1693-1717) `createCallable` is not named as an arming entry.** The text lists
  `invoke`, `run`, `pull`, `instantiate`, `query`, and the cell-minting operations. `createCallable`
  runs `CreateClosure` and is in neither list, yet the 70,000-call row (line 3215) needs it to call
  `beginProgram()` and restore. Add it, or the counter accumulates across the scope's calls.
- **5. (§7.14 line 2113) State how the rekey treats a shared payload.** `CopyCellRefs` aliases one
  `shared_ptr<vector<CellRef>>` between two `streams_` entries (`V/vortex_streams.cpp:175`), and
  iterator states are shared the same way. A pass that rewrites a payload once per entry applies
  `moved` twice to it, which maps `a` to `b` and then `b` to `c`. Say each distinct payload is
  rewritten once, or copied once per pointer, not once per entry.
- **6. (§7.14 line 2018) `writeCellReferences` stores an `OpHandle` only for a `CellReference`.**
  Any other value that names a cell (the `std::int64_t` that `Link`, `Linked`, `Value`, `MakeVar`,
  `MakeTerm`, and `Deref` produce, `V/vortex_vm.cpp:3716,3735,4172,4536,4563,4572`) is written as a
  raw Int64 with a `cellReferences_` entry (`:757-772`). `reclaim` marks and renumbers only
  `OpHandle` values and links, so such a register is not a root. Its entry is renamed or dropped by
  the rekey, and its Int64 goes stale. Image state that must outlive a collection has to be a
  reference cell; say so, and keep the "writes a reference into an image register" row on a
  `CellReference` value.
- **7. (§6.4 lines 496-503) The static walk does not see parameter pipelines.** A pipeline op with
  no output writes the logical `paramCell`, unredirected (`V/vortex_vm.cpp:2494-2496`), and it is
  reached from an operand slot, not by spin or control-target edges. Only `V/held_closure.cpp:1033`
  attaches pipelines today. Have `verify` refuse a pipeline on any operand of a frame op.
- **8. (§7.14 lines 2096-2125) The trigger ignores `identityFloor()`.** Each shadowed base cell is
  an overlay slot in the tail, and `identityFloor()` lifts the floor above every one
  (`Z/arena_manifold.cpp:2906`). A context over a written base then runs a scan at every trigger and
  frees nothing below that slot, while `pinned` and `retention()` look healthy. Report the effective
  floor in `RetentionInfo` and start the trigger from `max(pinned, identityFloor())`.

VERDICT: NOT CONVERGED
