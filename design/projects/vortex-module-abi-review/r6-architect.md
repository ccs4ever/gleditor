# Round 6 critique: System Architect (vortex-module-abi.md)

Paths below are relative to the repo root. `doc:N` means `design/vortex-module-abi.md` (revision 6)
line N. `X/` is `apps/common/xanadu/`, `V/` is `X/vortex/`, `Z/` is `X/zigzag/`. Line numbers were
read from the current tree. No build was run. Focused round: BLOCKING and MAJOR findings, then at
most five MINOR bullets.

Tally: 0 BLOCKING, 3 MAJOR, 5 MINOR.

Checks requested for this round, one line each:

- **Per-instance image (price, bound, retention).** The mechanism is sound and the bound exists only
  indirectly, through the call's cell ceiling. The price is a unit with no figure, gate, or
  fallback, and the copy is all of `S_copy` (MAJOR 3). Its effect on retention is the case PR-21
  exists for, and the doc covers it.
- **PR-21 funding.** Sound. I re-read the refusal loop, the mark phase, and the copy loop, and
  `olderLinksOwned` as specified works (`Z/arena_manifold.cpp:2947-2976,3038-3048`). It is more than
  a recommendation: two writers the doc itself specifies put state below the floor (MAJOR 2), so the
  declined path fails sooner than §7.14 says. U-Q18's default contradicts itself (MINOR 1).
- **`Context::retention()`.** Right layer and enough to detect the failure. The only remedy it
  offers destroys instance state (MINOR 2).
- **Table visitor.** It does not remove duplication. It is a fifth hand-kept list, and it omits four
  tables (MAJOR 1).
- **Installer modules in place.** Not justified as written. The stated reason does not address
  retention or identity, and §7.14's premise is false for them (MAJOR 2).
- **Layering of the new mechanisms.** Correct. `V/reclaim_roots` sits below `X/vql/` and beside
  `held_closure.hpp`; the table operations stay inside `VortexVM`; the consumer header names no
  arena type. One placement nit (MINOR 4).
- **Growth to 3,452 lines.** Justified for revision 6's own 125 lines, with repetition to trim
  (MINOR 3).

## Status of previous BLOCKING/MAJOR findings

- R5.1 (Refusal regions are absorbing, so retention is unbounded for mutable state): RESOLVED. Both
  fixes I offered are in. PR-21 is redefined as `olderLinksOwned` and recommended (doc:2995,
  doc:2105-2111); `retention()` is production (doc:1002-1005,1034,2161-2163); §7.14 states the
  declined-path bound (doc:2150-2154); and the §16.1 Retention row tests state updated after a
  publication and after a decline, with and without PR-21 (doc:3211). The mark-phase argument holds
  against the code. The remaining problem is not this finding: it is that the bound is narrower than
  stated (MAJOR 2 below, new evidence).
- R5.2 (The rekey covers three tables, and the journal sees only insert sites): PARTLY. The journal
  is deleted, which removes the insert-site half. The rekey now covers fourteen containers through
  one visitor (doc:2021-2028, 2113-2119, 2994). That list is incomplete and is not the only list
  (MAJOR 1).

## BLOCKING

None.

## MAJOR

### 1. (§7.14, line 2021; PR-20, line 2994) The "one list" of cell-keyed tables is a fifth list and omits four

Full title: `forEachCellKeyedTable` names fourteen containers and calls them the one list, but the
VM keeps four more cell-keyed tables that a `ChoicePoint` restores, and four other code sites
already enumerate the tables by hand, so the visitor adds a list and removes none.

**Problem:** PR-20's reason to exist is that no table be forgotten when a key renumbers. The doc's
list is `opcodeMap_`, `cursorPC_`, `cellReferences_`, `streams_`, `iterators_`, `groupIterators_`,
`groupOwners_`, `streamSlots_`, `iteratorSlots_`, `groupIteratorSlots_`, `memoizedOps_`,
`activationFrames_`, `streamCursor_`, and the resume pair (doc:2021-2024). That is exactly the set
`pruneAssemblyState` walks (`V/vortex_vm.cpp:531-556`), copied over. Four more tables are keyed by a
cursor cell and hold cells in their values, and the doc never mentions them: `guardStacks_`,
`pendingGuardChecks_`, `guardScopes_`, and `mutationGroups_` (`V/vortex_vm.hpp:1031-1034`; values
carry `GuardScope::token`, `MutationGroup::token` and `ownerScope`, `PendingGuardCheck::checkOpcode`
and `resultSlot`, `:255-310`). The `ChoicePoint` struct holds all four (`:474-477`) and restores
them (`V/vortex_vm.cpp:489-492`), and `hasActiveGuards()` already treats them as control state
(`:354-362`). So the sentence "A `ChoicePoint` restores all but `opcodeMap_`, `memoizedOps_`,
`cursorPC_`, and the resume pair" (doc:2024-2025) describes a set that is not the struct's. An
implementer who builds `rekeyAfterReclaim` from the doc leaves four tables un-renamed.

The visitor also does not replace any list. The tables are now enumerated by hand in the
`ChoicePoint` fields (`V/vortex_vm.hpp:464-477`), the push (`V/vortex_vm.cpp:2101-2121`), the two
restore blocks (`:480-493`, `:2262-2282`), `pruneAssemblyState` (`:531-556`), and `snapshotBindings`
(`V/vortex_bindings.cpp:298-330`). Revision 6 adds the visitor to that. The doc's own text says the
swap sites "need no wrapper" (doc:2084) and keeps all of them. The two lists already differ, which
is the drift the visitor was meant to end.

"Builds each container fresh" (doc:2113-2119) is also not a rename procedure for every container.
`GroupOwnerMap` holds `weak_ptr<const ActivationFrame>`, and `GroupIteratorState` holds `weak_ptr`
owner and payload plus `const CellRef cursor` and `const CellRef backingSlot`
(`V/vortex_vm.hpp:382-405`). Rebuilding an `ActivationFrame` or a `GroupIteratorState` with renamed
cells makes new objects, and the weak pointers in the other tables then expire. Per-value-type
rename functions are the bulk of PR-20's code, and the price column counts only passes ("one pass
over the entries", doc:2994).

**Evidence:** doc:2021-2028, 2084, 2113-2119, 2994.
`V/vortex_vm.hpp:255-310,382-405,455-480, 1031-1034`;
`V/vortex_vm.cpp:354-362,480-493,531-556,2062-2121,2262-2282`; `V/vortex_bindings.cpp:298-330` (the
existing definition of a quiescent VM: empty choice stack, no active frames or guards, empty resume
tables). Counted uses of the members in `V/` (a rename to an aggregate would touch them):
`cellReferences_` 157, `streamSlots_` 91, `iteratorSlots_` 97, `mutationGroups_` 56, `guardStacks_`
54\.

**Fix:**

1. Declare the tables once with an X-macro in `V/vortex_vm.hpp`, for example
   `VORTEX_VM_CELL_TABLES(X)` with one `X(member, Type)` row per table, all eighteen (the fourteen,
   plus the four guard and mutation tables). The macro generates the `VortexVM` members, the
   `ChoicePoint` fields, the push initializer, both restore blocks, and `forEachCellKeyedTable`.
   There is no member rename (an aggregate would touch about 800 uses), and a table added later
   appears everywhere or nowhere. PR-20's price becomes "four hand lists replaced by one", which is
   the DRY gain the register entry should claim.
1. Split the work by what survives quiescence. A collection runs with the stack empty (doc:2086),
   and `snapshotBindings` already defines that VM state (`V/vortex_bindings.cpp:298-304`). Make it a
   precondition of `rekeyAfterReclaim` (assert `!hasActiveFrames() && !hasActiveGuards()` and empty
   resume tables). Then `activationFrames_`, `groupOwners_`, `groupIterators_`, the four guard
   tables, `streamCursor_`, and the resume pair are empty and need no rename. Only the persistent
   tables need a rename function: `opcodeMap_`, `cursorPC_`, `cellReferences_`, `memoizedOps_`,
   `streams_`, `iterators_`, and the three slot sets. That is nine renames, none touching a shared
   weak pointer. State in PR-20 which tables are in each group and why.
1. Add a §16.1 "Tables" case that seeds a key into each of the eighteen tables above the floor,
   through `FrameTestAccess`, runs a collection, and checks each is renamed or empty. Keep the
   existing rows.

### 2. (§6.4, line 508; §7.14, line 2068) Installer modules run in place below the floor, so §7.14's premise fails for them

Full title: The installer exemption is justified only as "the runtime's own generation", which does
not address retention or identity. The 88 installer wing routines write their arguments and results
into base-region cells, and §7.14 says a call writes no cell of the module.

**Problem:** Revision 6's central claim is that a call writes only activation cells, cells it mints,
and image cells, so "no module slot links upward and nothing is emptied" (doc:2017-2019, 2066-2069).
Installer modules are exempt from that boundary (doc:508), so the claim is false for them, and they
are the modules most often called. The route is the one `VortexStdLib::call` takes today and §7.6
keeps (doc:1457-1459 writes the actuals "into the declared input wings of the entry opcode"):

1. For a routine in `routineBindings_`, `call` writes each argument into `inputParams[i]` with
   `core_.writeValue`, then runs the entry (`V/vortex_stdlib.cpp:827-835`; the unbound fallback does
   the same into `inputsOf(fnOp)`, `:841-846`). `map`, `filter`, and `fold` take `inHead` and `fnOp`
   references (`:417-453`).
1. A `CellReference` value is written as an `OpHandle` cell value (`V/vortex_vm.cpp:721-775`).
1. Those slots belong to the installer modules, so they lie in the base region, which closes after
   the `WorkerContext` constructor and is therefore below `pinned` (doc:2041-2050).
1. `reclaim` refuses when a cell below the floor holds an `OpHandle` value into the tail
   (`Z/arena_manifold.cpp:2947-2967`).

So on any context where the host calls an installer wing routine with a reference argument, the next
collection declines `LinkedFromOlderCell`. Without PR-21 it then pushes a never-popped region
(doc:2052-2055). The doc's declined-path bound is "only while no call links a cell from one below
`pinned`" (doc:2150-2154). For installers that fails at the first such call, in a context that has
published nothing. The §16.1 Retention row hides it: its 10,000-call cases are an image
`WingRoutine`, a `Host` `GoalWhile` routine, and a frame callee, none of which writes an installer
slot (doc:3211). `Host` routines are native C++ and write no wing.

The exemption's stated reasons do not hold either:

- doc:508 says installers "are never exported as a package (§7.10)". §7.10 says their definition and
  op terms are built lazily "at the first `exportModuleToStore`, promotion, `verify`, or digest of
  that module" (doc:1927-1932). The two cannot both be the rule. If a context that has run an
  installer routine then verifies or promotes it, the walk reads written slots. Either the
  recomputed id disagrees with the constant, or a constant id is shipped over dirty cells.
- The real reason is cost: an image of 18 installer modules at every context start would breach the
  worker-start gate (doc:1946-1950). The doc does not say so, and an exemption that is priced only
  by omission is not argued.

**Evidence:** doc:508, 1457-1459, 1927-1932, 2017-2019, 2041-2050, 2052-2055, 2066-2069, 2150-2154,
3211\. `V/vortex_stdlib.cpp:417-453,827-835,841-846` and `V/vortex_stdlib.hpp:659`
(`routineBindings_`); `V/vortex_vm.cpp:721-775`; `Z/arena_manifold.cpp:2947-2967`.

**Fix:**

1. Rewrite the sentence at doc:508 to give the real basis: an installer module is built per context
   and is private to it, so it is already one instance with no image, and an image of each would
   cost a copy per context start (priced against the §7.10 gate). Say that its slots are state and
   that `verify`, promotion, and digest of an installer module are refused with
   `Refused{Unsupported}` (or recompute only on a context that has run nothing, as the test at
   doc:1928-1930 does). Delete "never exported as a package" or make §7.10 agree with it.
1. Amend doc:2066-2069 and §7.14's list of what a call writes: "except an installer `Routine`, whose
   wing slots are base-region cells". State in §14 that PR-21 is required, not optional, for a
   context whose host invokes an installer `Routine` with a reference actual or a memoized routine
   (a `d.cache` rank link from the base pin has the same shape, `V/vortex_stdlib.cpp:373-397`). With
   `olderLinksOwned` each slot keeps one value and the retained cells are overwritten by the next
   call, so the bound holds.
1. Optionally empty the written wings at a `Commit` end. `routineBindings_[fnOp]` already lists the
   routine's `inputParams` and `outputParams`, so the context can write `absentAnswer()` into each
   after it has copied the results out, with no journal. This lowers the cost of the declined path
   but does not remove the memo case.
1. Add a §16.1 Retention case: on a fresh context over a real `WorkerContext`, 10,000 calls of an
   installer `fold` with a reference actual. With PR-21 it declines none and stays flat. Without
   PR-21 the first collection declines `LinkedFromOlderCell`, and `retention()` reports it.

### 3. (§6.7, line 652; §7.10, line 1944) The per-instance image has a unit price, no figure or gate, and copies all of `S_copy`

Full title: The only cost that scales with instance count times module size is stated as "one
promote and one import of `|S_copy|` cells per instance" with the measurement deferred to a
benchmark that has no threshold, no fallback, and no recorded alternative.

**Problem:** The house rule is argued and priced decisions with a bound that the owner can set.
Every other new cost in the doc has a formula, a setting, or a gate: the installer terms and worker
start (doc:1946-1950), the handle table (16 MiB at its ceiling, doc:1781), and the trigger (§7.8).
The image has a sentence in §6.7 (doc:652-660) and one in §7.10 (doc:1944-1945). The cost formula of
§7.10 has no image term, and the gate covers installers only. OAF-11 and U-Q17 say "benchmarks"
(doc:773, 3434) with no pass line. Three points an implementer cannot settle from the text:

1. **Size.** `instantiate` promotes the whole `S_copy` into a scratch store and imports all of it
   (doc:654-656), up to `vortex.module.max_closure_cells`, 200,000 cells (doc:1777). A module with
   one image-class export and a hundred frame routines pays for all of them, although shared code is
   never written (doc:488-493) and the image needs only the image-class exports' code closure and
   their symbols. `GraphEntry` is image-class, so a VQL module exported as `main` (doc:2477) pays a
   full copy per instance.
1. **Bound.** The only bound is the call's cell ceiling, which `instantiate` arms afresh (doc:1691).
   The scratch store's ops and permascroll text are not arena cells and are metered by `maxOps`
   alone. The dependency closure instantiates in order (doc:662-664), so a closure of several
   image-class modules draws on one allowance. No document line says what a host should expect, and
   none says the failure is `Budget` with `cells`.
1. **Alternatives.** §18 records no alternative to the copy. Two exist in the tree: shadow-on-first-
   write, which an actor's context over a read-only base already gets (doc:1886, `Z/arena_manifold`
   `shadow()`), where only the written cells are copied; and a partial image of the image-class
   closure.

Effect on retention, for the record: images are registry roots above `pinned` (doc:2093), so they
are moved and kept; a publication swallows live images into its region (doc:2054), which is why the
PR-21 case above exists; `unload` leaves an image as garbage that the next collection frees if it is
still above the floor (doc:673-674); and `kept` grows by the image size, so the additive trigger's
cost per new cell grows with it (MINOR 5). None of these is a defect by itself. Together they make
the image the largest retention input in the doc, with no number attached.

**Evidence:** doc:488-493, 652-660, 662-664, 773, 1691, 1777, 1781, 1886, 1944-1950, 2093, 3434, and
§18 (doc:3294-3408, no copy alternative). `Z/arena_manifold.cpp:3176-3206` (promote walk counts
every discovered cell); `X/store.cpp:143-145` (the scratch store).

**Fix:**

1. Add an image term to the §7.10 formula: `cells(image) = |S_img|` plus its op registrations, where
   `S_img` is the closure of the image-class exports (the walk of §6.4 started from those symbols,
   plus `M` and the symbol rank), not `S_copy`. `S_copy` is the promote set for export; the image
   needs only what runs. A module whose image-class exports reach nothing else is cheap.
1. Give OAF-11's benchmark a pass line, as OAF-8 has one: instantiate, run, and unload of a
   10,000-cell and a 200,000-cell image-class module, reporting wall time, arena cells, and scratch
   store bytes, and failing the card past a bound the owner sets (add a U-Q entry with a default, as
   U-Q1 does). The fallback if it fails: images only for modules with a `Generator`, `GraphEntry`,
   or VAgent module, and a single shared image for the rest.
1. Record in §18 the two alternatives above with the reason each is rejected or kept. If shadowing
   for a base-resident module in a one-instance-per-context actor is acceptable, say so.
1. State in §7.8 that an image import over the cell allowance is `Failed{Budget}` with
   `BudgetDetail{Cells}`, and in §16.1 "Budgets" test it.

## MINOR

1. **(§19, line 3435) U-Q18's default contradicts itself.** The recommended default is "Yes", then
   "If the owner is silent the work proceeds on the declined path". §19's own rule is that work
   proceeds on the default (doc:3412), and §14 says every entry needs owner approval (doc:2966).
   Pick one: "OAF-11 includes PR-21 unless the owner declines it", with the declined path as the
   stated fallback.
1. **(§7.14, lines 2154, 2161-2163) The only remedy `retention()` offers destroys state.** "Recycle
   the context" loses every instance image, because an image is never promoted (doc:652-653), and
   VAgent `var` state lives there. Say what a host carries across a recycle (values by `copyFor`,
   and published generations by `ModuleId`). `RetentionInfo` also lacks the trigger and `kept`, so
   "stay above a few trigger intervals" (doc:2163) cannot be computed from it. Add one field, the
   cell count at which the next collection fires.
1. **(whole document) Growth to 3,452 lines is justified for this revision, with repetition to
   trim.** Revision 6 adds 125 lines; §7.14 is now 168 lines and §6.4 is 110, and each rule cites
   code. Total growth since revision 1 is 1,134 lines (2,318 to 3,452). The boundary rule is stated
   in §6.4, §6.7, §6.9, §7.14, §11.3, and two §16.1 rows (`WritesPublishedCode` appears six times,
   `olderLinksOwned` eight). State each once and point to it. MAJOR 1's X-macro will shorten PR-20.
1. **(§6.9, line 751; PR-7, line 2981) The importer stays a `VortexStdLib` member.**
   `importModuleFromStore` (`V/vortex_stdlib.cpp:3600`) loses all its stdlib-specific behavior in
   PR-7 (no `d.stdlib` link, dimensions by name) and is then used by `module_loader` and the image.
   Move it into `module_loader` as part of PR-7, so the loader does not depend on the class that
   PR-8 reduces to installers. This is a placement choice, not a layering violation.
1. **(§7.14, line 2087; §7.8, line 1783) Trigger cost with images.** I do not re-raise the refused
   proportional term (r5 S7). New evidence: `kept` now includes every instance image, so a
   collection scans every cell below the floor and copies all slots when anything dies
   (`Z/arena_manifold.cpp:2951-2970,3020-3060`). With D durable cells the cost per new cell is about
   D / 16,384. Put the measured figure for a context with several large images in OAF-11's benchmark
   so a host knows when to raise `vortex.abi.reclaim_cells`.

VERDICT: NOT CONVERGED
