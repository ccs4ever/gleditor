# Round 5 critique: System Architect (vortex-module-abi.md)

Paths below are relative to the repo root. `doc:N` means `design/vortex-module-abi.md` (revision 5)
line N. `X/` is `apps/common/xanadu/`, `V/` is `X/vortex/`, `Z/` is `X/zigzag/`. Line numbers were
read from the current tree. No build was run. Focused round: BLOCKING and MAJOR findings, then at
most five MINOR bullets.

Tally: 0 BLOCKING, 2 MAJOR, 5 MINOR.

Checks requested for this round, one line each:

- **Region design (soundness, bound).** The base region, the pool, call ends, and release-first
  replacement are sound. The bound is conditional: it fails once state older than the floor is
  updated, and no host can see that (MAJOR 1).
- **Uncollectable cases.** Five of the seven are acceptable as listed. "Cells that a program links
  from an older cell" and "a root cell below a region when it is pushed" are not acceptable as
  stated, because together they make one decline permanent for any context with mutable state (MAJOR
  1).
- **PR-21 unfunded.** Acceptable for the generation case (top-only freeing). Not acceptable as the
  only answer to the state-update case, and its text as written would leave dangling links (MAJOR
  1).
- **`reclaim_roots` layer.** Right layer (`V/`, below `vql/` and the ABI runtime, beside
  `held_closure.hpp`). Its interface is unspecified (MINOR 1).
- **Journal against table scans.** The journal is justified for the large tables, and its fallback
  is priced. The rekey that goes with it covers three of at least twelve cell-keyed tables (MAJOR
  2).
- **`ContextBase` hooks.** Sound; the layering is correct. Two loose edges (MINOR 2).
- **Growth to 3,327 lines.** Justified, with duplication to cut (MINOR 4).

## Status of previous BLOCKING/MAJOR findings

- R4.1 (The cursor pool sits above the installer generations and the floor): RESOLVED. The base
  region closes at the end of `createContext`, after the `WorkerContext` constructor, `setup`,
  `ensureModuleDimensions`, and the pool (doc:1967-1975). `V/worker_context.hpp:59-62` and
  `V/vortex_stdlib.cpp:46-50` confirm the constructor order the doc relies on, so the installers,
  `goalSentinel_`, `goalFail_`, and the pool are all below `pinned` whatever order they were built
  in. The refused-order alternative is recorded in §18 and the doc's retry is deleted. The §16.1
  Retention row tests `pinned == cellCount()` after `createContext` (doc:3097).
- R4.2 (Live roots above the floor break collection and scrub): PARTLY. Part (a) is resolved:
  held-closure roots are captured, left out of the roots, and assembled again, in one shared
  function (doc:2027-2031), and the doc says the ABI mints none that outlive a scope. Part (b) is
  replaced by a journal and a rekey, with nothing erased before a collection (doc:2039-2040), which
  is correct in principle. The rekey covers three tables, not the set `pruneAssemblyState` already
  walks (MAJOR 2).
- R4.3 (Retire-first collection cannot free the old generation): RESOLVED. `publish` consumes
  `base`, the caller releases the other handles first, the dependent case is stated, "never sits
  below a live one" is replaced by "freed only when it is the top region", and
  `oldGenerationCollected` reports the result (doc:624-625, 2043-2060, 2420-2430). The §16.1
  Lifecycle row (doc:3103) exercises a held second snapshot, a live instance, and an interleaved
  module, as the earlier finding asked.

## BLOCKING

None.

## MAJOR

### 1. (§7.14, line 1978) Refusal regions are absorbing, so retention is unbounded for mutable state

Full title: A declined collection pushes a permanent region over every live cell above the floor,
including the registry's own instance state, so after one decline or one later publication every
update to that state declines every later collection, and the host has no way to see it.

**Problem:** §7.14 opens by saying it is "the one place that says how such a context stays bounded"
(doc:1930). The bound holds only for call patterns that never link a new cell from a cell below
`pinned`. The mechanism is the one the doc specifies:

1. `pinned` is the `hi` of the top region (doc:1964). A refused collection pushes
   `[pinned, cellCount())` and "a region pushed this way is never popped" (doc:1978-1980).
1. That region contains every live root above the floor at that moment: instance state, built cells,
   and the garbage minted since the last collection. A publication does the same to instance state
   minted before it (doc:1976-1977, 2074-2075, where the doc says only that the state "stays until
   the region pops").
1. The arena refuses whenever any cell below the floor links into the tail
   (`Z/arena_manifold.cpp:2947-2967`). Instance state that now sits below the floor and then gets a
   new cell linked from it (a rank grown at its tail, a mutated `d.vars` or `d.values` entry, a
   stored result) makes the next collection decline `LinkedFromOlderCell`.
1. The decline pushes another region over everything again, including all the temporaries of that
   interval. The next update does the same. No collection after the first ever frees anything, and
   each decline still pays the O(cells below the floor) scan at `:2951-2970`.

So a single transient decline (a host cursor spawned once, a held closure whose capture refuses, a
linked cell) or a single hot publication permanently turns a stateful context into one that never
collects. This is the main use of a context that "lives as long as its host" (doc:1929). It is not
the "honestly uncollectable" list's meaning either: the list says the linked cell stays, and does
not say that all the temporaries around it stay on every later collection. The §16.1 Retention row
tests only a program that links once and then "stays flat above it" (doc:3097). It does not test
state that is updated after a decline, or after a publication.

The doc's own answer is PR-21, unfunded (doc:2886, 3305), plus "recycle the context" (doc:2065).
Neither works as written:

- The host cannot tell it is time to recycle. The counters are in the "test-only `ContextStats`"
  (doc:2973, 3097), and a decline is only "logged" (doc:2039).
- PR-21 as worded "names cells below the floor whose links into the moving range the caller owns,
  and rewrites them" (doc:2886). The mark phase starts only from `roots`
  (`Z/arena_manifold.cpp:2972-2976`), so a cell reached only by a vouched older link is not marked
  and is freed, which leaves the older cell's link dangling. Rewriting is already done for every
  holder (`:3038-3048`); marking is what the entry omits.
- The refusal at `:2947-2967` exists to protect a number that "a host that wrote the link may be
  holding". Inside a context no consumer header names a cell (doc:2981-2982), so the holders are the
  registry (rewritten from `moved`), the VM tables (rekeyed), and C++ caches that sit in the base or
  a publication region, which are below the floor. The predicate form prices a per-link call to
  cover a case that does not exist for this caller.

**Evidence:** doc:1929-1930, 1963-1985, 2062-2077, 2886, 2973, 3097, 3305.
`Z/arena_manifold.cpp:2947-2967` (refusal and scan), `:2972-2976` (roots are the only mark source),
`:3038-3048` (the copy loop renumbers every holder, below the floor too).
`X/vql/reclaim.cpp:41-44,251-256` (`pinEverything` is VQL's rule, applied to a session that rarely
holds mutable state below its floor).

**Fix:** Fund a smaller PR-21 and make it the default for contexts. In `Z/arena_manifold.{hpp,cpp}`,
`reclaim` takes an options field `olderLinksOwned`. When it is set, the first loop at `:2947-2967`
calls `reach(target)` for each below-floor link or `OpHandle` value into the tail, instead of
refusing, so those cells are roots and the copy loop at `:3038-3048` rewrites the holders as it
already does. The price is no new scan and no per-link call. `Context` sets it, because the ABI
hands out no number. Add to PR-21's "Why not in the caller" that the arena must mark what it will
rewrite. Then delete refusal regions (case 3 of doc:1978-1981), the "never popped" sentence, and the
"links from an older cell" bullet of doc:2068-2069. The region stack holds publications only, and
the top-only rule of U-Q16 stays. Add to OAF-11 an audit step that lists every C++ holder of a cell
above the base (the stdlib's routine caches, `bootstrapCells_`, `routineBindings_`) and shows each
sits below a region or is rekeyed.

If the owner will not fund it, say so in the first paragraph of §7.14: the bound holds only while no
call links a cell from one below `pinned`, and state minted before a publication or a decline is
below it. Promote `ContextStats` to a production `Context::retention()` returning cell count,
`pinned`, region count, collections, declines, and the last decline's reason, so the host can
recycle. Replace the §16.1 Retention row's single link with a context that updates instance state
after (a) a decline and (b) a publication, and assert the expected non-flat growth and the counters.

### 2. (§7.14, line 2033; PR-20, line 2885) The rekey covers three tables, and the journal sees only insert sites

Full title: `rekeyAfterReclaim` renames three of at least twelve cell-keyed VM tables, and the doc
does not argue that the others hold no key above the floor at a `Commit` end, so a collection can
leave entries that name a survivor that moved into a dead cell's number.

**Problem:** The doc states the bug class itself: `pruneAssemblyState` "drops only a key the arena
no longer holds, so a key whose number a survivor now holds stays and names that survivor"
(doc:1954-1956). The repair it specifies renames keys of `opcodeMap_`, `memoizedOps_`, and
`cursorPC_` only (doc:2012-2014, 2033-2038). The same function walks twelve cell-keyed tables and
sets: `opcodeMap_`, `cursorPC_`, `cellReferences_`, `streams_`, `iterators_`, `groupIterators_`,
`groupOwners_`, `streamSlots_`, `iteratorSlots_`, `groupIteratorSlots_`, `memoizedOps_`,
`activationFrames_`, plus `streamCursor_` and `pruneResumeState()` (`V/vortex_vm.cpp:531-556`). The
doc's argument for the other nine is that a `ChoicePoint` restores them on a truncating end
(doc:1950-1953) and that `releaseResults` erases journaled keys below `dense` on a `Commit` end
(doc:1991-1996). That covers keys below `dense` and truncating ends. It does not cover a key at or
above `dense` after a `Commit` end, which is exactly the key a later collection renumbers. I cannot
verify from the code that no such key remains. The comment at `V/vortex_vm.cpp:538-540` records one
real case (a finished stream cursor that stays "owner"), and the classification below is by impact:
a silent read of a survivor's state after the first collection.

The journal has the same shape of gap. It notes keys "at each insert" (doc:1992-1994, PR-20: "about
20 sites"). The grep matches that count (23 insert sites in the five files the doc names), but the
same tables are also replaced wholesale at more than twenty sites that no insert note can see:
`V/vortex_bindings.cpp:276-278,760-762`, `V/vortex_closures.cpp:1270,1397`,
`V/vortex_frames.cpp:582-583`, `V/vortex_streams.cpp:638-639`, and
`V/vortex_vm.cpp:480-482,2166-2168,2269-2271,2742,2895,3042`. The doc does not say why each swap or
move-assign preserves "every key the call left is journaled". A table that a swap imports from a
snapshot taken in an earlier journal window carries keys this call never noted.

The journal itself is justified. The three tables it covers are `std::unordered_map`s
(`V/vortex_vm.hpp:1015-1026`), `opcodeMap_` holds every loaded program op, and a scan per call end
costs O(registered ops) on a call that may cost a few microseconds. The fallback in PR-20 is priced.
The defect is that the doc maintains two separate lists of tables (the insert sites, the three-table
rekey) next to a third that already exists (`pruneAssemblyState`).

**Evidence:** doc:1950-1956, 1991-2015, 2033-2038, 2885. `V/vortex_vm.cpp:531-556` (the twelve-table
walk and the comment at `:538-540`), `:2166-2168` (the choice restore). `V/vortex_vm.hpp:455-480`
(`ChoicePoint` fields), `:1015-1026`.

**Fix:** Keep one list of cell-keyed tables in `V/vortex_vm.hpp` and make the three operations walk
it. Replace `pruneAssemblyState`'s per-table lines with a visitor `forEachCellKeyedTable(fn)`, and
state in PR-20 that (a) `rekeyAfterReclaim(Reclaimed)` renames every key of every listed table
through `moved` and erases keys of dead cells, which costs O(table sizes) once per collection and
needs no journal, and (b) the journal is a `JournaledTable` wrapper type for the three hot tables
(`opcodeMap_`, `memoizedOps_`, `cursorPC_`) and `cellReferences_`, so a swap or a move-assign goes
through the wrapper and the insert sites need no hand-placed `journalNote`. Add a §16.1 case: run a
`Commit` call that leaves a stream cursor, a group owner, and an activation frame keyed above
`dense`, collect, run another call, and read each table through `FrameTestAccess`.

## MINOR

1. **(§7.14, line 2027; OAF-11, line 2975) `reclaim_roots` has the right layer and no interface.**
   `V/` is correct: it composes `held_closure.hpp`, `ArenaManifold::reclaim`, and PR-20, and it must
   sit below `X/vql/` and the ABI runtime. Give it a declaration. It needs callbacks for the roots,
   `namedBy`, and the watch check (VQL's `WatchesActive`, `X/vql/reclaim.cpp:141-142`), and it
   returns the combined `moved` map including `heldMoved`. Say that `VQLEngine::reclaim`'s call to
   `pruneAssemblyState` (`:264`) is replaced by `rekeyAfterReclaim`, since that changes VQL's
   behavior and the existing reclaim suite is its only test.
1. **(§7.1, line 848; §7.9, line 1767) The `ContextBase` hooks are two loose edges.** `setup` and
   `services` are two fields that must agree, so a root can list a service it never installs and
   pass `MissingService` at `instantiate`. Let `setup` return the `std::vector<ProvidedService>` it
   installed and delete the second field. The mesh files take a `VmSetup` of the same type
   (doc:1775-1777), so name `VmSetup` once in `module_builder.hpp` and use it in both. State that
   `setup` runs on worker threads concurrently and must be reentrant.
1. **(§7.8, line 1714) The collection trigger is additive and the cost is not.** A collection scans
   every cell below the floor (`Z/arena_manifold.cpp:2951-2970`) and copies all slots when anything
   dies (`:3020-3060`), but runs after `pinned + kept + 16384` cells. With durable data D the cost
   per new cell grows as D/16384, so "it runs only after this many new cells" reads as amortized and
   is not. Add a proportional term to the trigger (the larger of `reclaim_cells` and a fraction of
   `pinned + kept`) or state the figure. VQL has the same rule (`X/vql/reclaim.cpp:129`), so this is
   not a regression.
1. **(whole document) Growth to 3,327 lines is justified, with duplication to remove.** The 151
   lines of §7.14 replace retention bullets that were scattered across five sections, and each rule
   cites code. The cost is 48 more lines than revision 4, against the disposition's aim to shrink.
   The release-first replacement rules are stated in §6.7 (doc:613-625), §7.14 (doc:2043-2060), and
   §11.1 (doc:2420-2430), and again in the §16.1 Lifecycle and Retention rows. Keep the decision in
   §6.7 and §11.1 and point to §7.14 for the steps.
1. **(§7.14, line 1978) Region bookkeeping has two gaps.** If the refused collection of MAJOR 1
   stays, consecutive refusals should extend the top refusal region and not stack one entry per
   16,384 cells. When `publish`'s own collection is refused (doc:2052-2055), the doc pushes a
   refusal region over the built cells and then a publication region from `pinned before`, so the
   two ranges overlap; say that the publication region is `[refusal hi, cellCount())` or that the
   refusal region is dropped.

VERDICT: NOT CONVERGED
