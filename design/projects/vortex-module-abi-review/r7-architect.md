# Round 7 critique: System Architect (vortex-module-abi.md)

Paths below are relative to the repo root. `doc:N` means `design/vortex-module-abi.md` (revision 7)
line N. `X/` is `apps/common/xanadu/`, `V/` is `X/vortex/`, `Z/` is `X/zigzag/`. Line numbers were
read from the current tree. No build was run. Focused round: BLOCKING and MAJOR findings, then at
most five MINOR bullets.

Tally: 0 BLOCKING, 3 MAJOR, 5 MINOR.

Answers to the five questions of this round, one line each:

- **Write confinement layer and price.** The arena is the right layer. I re-read the three writers
  and the shadow path and the doc's citations are accurate
  (`Z/arena_manifold.cpp:1540-1546, 2190-2194,2211-2215,2473-2483,2540-2560,2662-2676`); `shadow()`
  is reached only from writers (`:1646,2190,2211`), so a read cannot raise a false hit. The scan is
  priced, but the range lifetime is wrong for a retired generation that still runs (MAJOR 3), and
  the trail's own copy-on-write is not priced (MINOR 3).
- **Image pricing and U-Q19.** The `S_img` term and the typed `Budget` failure are sound. The pass
  line cannot fail as written, and the per-instance walk of all of `S` has no price (MAJOR 2).
- **Installer exemption and PR-21.** The exemption is now argued on the right grounds, and PR-21 is
  required. I verified both causes (see the status section). RESOLVED.
- **Single X-macro.** It does not yet remove the duplicated lists: it names two of three restore
  sites and none of the snapshot view (MAJOR 1).
- **Growth to 3,659 lines and §12.** About 300 lines serve a card that the default outcome does not
  land. §12 should move (MINOR 4).

## Status of previous BLOCKING/MAJOR findings

- R6.1 (The "one list" of cell-keyed tables is a fifth list and omits four): PARTLY. The four guard
  and mutation tables are listed, the count is 18, the nine/nine split by quiescence is in
  (doc:2158-2175), and the `weak_ptr` rebuild problem is gone because transient tables are cleared.
  What is left is the claim that the X-macro replaces the hand lists (doc:2158, doc:3172). It does
  not cover every list (MAJOR 1).
- R6.2 (Installer modules run in place below the floor, so §7.14's premise fails): RESOLVED. The
  exemption now rests on cost and per-context privacy (doc:501-507), "never exported" is gone,
  `verify`, promotion, and digest are refused once an installer routine has run (doc:505-507), §7.14
  lists the wing slots (doc:2149-2154), PR-21 is required with an approval-only U-Q18 (doc:3637),
  and §16.1 Retention has the 10,000-call installer `fold` case. I re-checked the mechanism. `call`
  writes each actual into `inputParams[i]` with `core_.writeValue` (`V/vortex_stdlib.cpp:827-835`),
  a `CellReference` becomes an `OpHandle` value (`V/vortex_vm.cpp:721-775`), the wing slot is below
  the floor, and `reclaim` refuses on it (`Z/arena_manifold.cpp:2947-2967`). The VAgent `home`
  registration is a second, independent cause (`X/vagent/decls.cpp:1194-1211`), so PR-21 is required
  on two grounds.
- R6.3 (Per-instance image has a unit price, no figure or gate, copies all of `S_copy`): PARTLY. The
  image is `S_img` (doc:856-870), `cells(image)` is in the §7.10 formula (doc:2040-2046), the
  failure is `Failed{Budget}` with `BudgetDetail{Cells}`, §18 records the alternatives
  (doc:3599-3610), and U-Q19 exists. The pass line and the walk are the remainder (MAJOR 2).
- R6 MINOR 1 (U-Q18 default contradicts itself): RESOLVED (doc:3637, an approval). MINOR 2
  (`retention()` remedy destroys state): RESOLVED (`trigger` field, doc:2311-2315; carry-across
  sentence, doc:2303-2306). MINOR 3 (growth and repetition): PARTLY (MINOR 5 below). MINOR 4
  (importer placement): RESOLVED (`importCells` in `module_loader`, doc:823-832). MINOR 5 (trigger
  cost with images): RESOLVED (image gate reports it, doc:2076-2083).

## BLOCKING

None.

## MAJOR

### 1. (§7.14, line 2158; PR-20, line 3172) The X-macro leaves two hand lists in place

Full title: The `backtrack` restore block and the snapshot view stay hand lists. PR-20 says one
X-macro replaces the hand-kept table lists and names "both restore blocks", but the VM has three
restore blocks and a three-part snapshot view that count and copy the same fourteen tables by member
name, so adding a table to the macro still needs hand edits in the places that matter most.

**Problem:** The round-6 finding asked for one declaration so that "a table added later appears
everywhere or nowhere". The doc claims that result (doc:2158 "declared once", doc:3172 "Four
hand-kept lists ... become one"). The macro as specified generates the `VortexVM` members, the
`ChoicePoint` fields, the push initializer, "both restore blocks
(`V/vortex_vm.cpp:480-493, 2262-2282`)", the visitor, and the quiescence test. The tree has more
lists over the same tables:

1. **A third restore block, and it is the one every failure uses.** `VortexVM::backtrack` moves the
   fourteen fields back with `std::move` (`V/vortex_vm.cpp:2166-2179`, inside the function that
   starts at `:2137`). The two blocks the doc names are `abortOwnedMutationGroups` (`:452,480-493`)
   and `abortScopedChoices` (`:2252,2262-2282`), which swap. If an implementer follows the doc,
   `backtrack` keeps its hand list. A fifteenth restored table then appears in `ChoicePoint` and in
   two restore blocks and is silently not restored on `Fail`, which is the corruption PR-20 exists
   to prevent.
1. **The snapshot view.** `ChoiceSnapshotView` declares thirteen of the tables as const references
   (`V/vortex_vm.cpp:52-66`). `enforceScopedChoiceBudget` builds it with a hand-written initializer
   (`:2031-2035`). `countSnapshotEntries` reads each table by member name and special-cases
   `streams`, `iterators`, and `activationFrames` (`:70-125`). A new table is uncounted, and so
   unbounded against `maxSnapshotEntries` (`V/vortex_vm.hpp:311`, 1,048,576), unless someone edits
   all three.
1. **The quiescence test is not "all transient tables empty".** `snapshotBindings` tests
   `choiceStack_`, `hasActiveFrames()`, `hasActiveGuards()`, `pendingGuardChecks_`, and the resume
   pair, then loops over `cursorPC_`, `guardScopes_` (non-empty stacks), `mutationGroups_`, and
   `streamCursor_` with per-table meaning (`V/vortex_bindings.cpp:298-325`). A macro-generated
   "every transient table is empty" test would differ from it: `guardScopes_` and `mutationGroups_`
   may hold keys with empty stacks, so the generated test would refuse a quiescent VM. The doc says
   the macro generates "the quiescence test that `snapshotBindings` shares" without saying which
   rule it is.

Not every such list belongs in the macro (`InvokeFrame`'s per-local erase names nine tables,
`V/vortex_vm.cpp:640-649`; `restoreBindings` swaps eight, `V/vortex_bindings.cpp:251-281`), but the
doc must say which sites the macro owns and which stay, or its DRY claim is false. The doc's price
sentence (doc:3172) also counts four lists where the tree has at least seven over the fourteen
restored tables.

**Evidence:** doc:2158-2175, 3172, 3398 (the §16.1 "Tables" row seeds keys but never adds a table to
the macro and checks that every site follows); `V/vortex_vm.hpp:455-480,1015-1034`;
`V/vortex_vm.cpp:52-125,452-493,2031-2035,2101-2121,2137-2182,2252-2282`;
`V/vortex_bindings.cpp:251-281,298-325`.

**Fix:**

1. State in PR-20 that the macro owns these sites: members, `ChoicePoint` fields, the push
   initializer, one `restoreFrom(ChoicePoint &&)` function that all three restore sites call
   (`backtrack`, `abortOwnedMutationGroups`, `abortScopedChoices`), the snapshot view and its
   initializer (or drop `ChoiceSnapshotView` and let `enforceScopedChoiceBudget` count a
   `ChoicePoint`-shaped view built by the macro), and `forEachCellKeyedTable`. Use `swap` in the one
   function, since the donor is destroyed.
1. Keep the per-table weights of `countSnapshotEntries` as a small hand list for the three tables
   that need expansion, and have the macro generate the plain `size()` terms for the rest. Say so.
1. Define the quiescence precondition of `rekeyAfterReclaim` as `snapshotBindings`'s predicate,
   extracted into one `isQuiescent()` function that both call, and not as "all transient tables
   empty".
1. Add to the §16.1 "Tables" row a compile-time check: a `static_assert` that the macro's row count
   equals `ChoicePoint`'s restored-field count plus four, so a table added to the macro and not
   given a restore flag fails to build.

### 2. (§6.9, line 864; U-Q19, line 3638) The per-instance walk is unpriced and the gate cannot fail

Full title: The per-instance walk of all of `S` is unpriced and the U-Q19 pass line cannot fail.
`instantiate` runs the full digest walk over `S` before it imports `S_img`, the walk has no term in
the §7.10 formula, and the default pass line, "no more per cell than `finish`", holds by
construction whichever way it is read.

**Problem:** Round 6 asked for a pass line the owner can set and a price for the image. The doc
gives `cells(image) = 1 + |S_img|` (doc:2040-2046), which prices arena cells. Time is dominated by
something else. `instantiate` "runs the full digest walk and compares the id" before it builds
(doc:864). That walk numbers every cell of `S`, sorts each cell's edges by dimension text, and
hashes the record (doc:446-456), so it costs O(|S|) with a string sort per cell, up to
`vortex.module.max_closure_cells` (200,000). The image import costs O(|S_img|). The walk repeats for
every instance, and for every dependency image of a root. For a module whose image-class exports
reach a small part of `S`, the walk is the whole cost, and the point of the round-6 fix (copy
`S_img`, not `S_copy`) is lost in time.

U-Q19's default is "no more per cell than `ModuleBuilder::finish` of the same module" (doc:3638).
The doc says why it passes: `finish` "does a walk, a promote, and an import where `instantiate` does
a walk and an import" (doc:2079-2081). `S_img` is a subset of `S_copy`, so `instantiate` does a
strict subset of `finish`'s work and passes whatever its absolute cost. If the denominator is
instead the image cells, a 100-cell image in a 200,000-cell module pays a 200,000-cell walk and
fails by design. The text does not say which, and neither reading is a gate.

The compare also has no function for a base-resident template. A base is read-only, a context only
shadows it (`Z/arena_manifold.cpp:2432-2471`), and the id row was verified when the module reached
the base, so the compare cannot fail for it. Its only target is "host C++ writing arena cells
outside any call" (doc:553-556), which concerns an arena-built template, and the exporter and the
packager already compare at export (doc:783-787).

**Evidence:** doc:446-456, 553-556, 783-787, 856-870, 2040-2046, 2076-2083, 3638;
`Z/arena_manifold.cpp:2432-2471` (a shadow copies the base cell and leaves the base alone);
disposition ruling M3 (r6-disposition §7), which accepted a full walk per `instantiate` and said it
"is priced in §7.10".

**Fix:**

1. Add a time term to §7.10: `t(instantiate) = t_walk x |S| + t_import x |S_img|`, and state the
   denominator of the U-Q19 line as `|S|` (the walk) and `|S_img|` (the import) separately.
1. Replace the relative default with a figure the benchmark can fail: for the 10,000-cell and
   200,000-cell modules, `instantiate` of a one-export image must stay within a multiple (owner sets
   it; recommend 2) of `importCells` over the same `S_img`, and the report must include wall time of
   the walk alone. A line that can fail is what the round-6 finding asked for.
1. Skip the compare at `instantiate` for a base-resident template, and for an arena-built template
   do it once per generation per context, recorded in the registry at `publish`, which already runs
   the walk and holds the ranges. Keep the compare at export (it catches host writes before they
   travel). This also makes the range vector (doc:527-529) a by-product of one walk and not of "its
   first `instantiate`".
1. If the owner wants the per-instance compare kept, say so as a priced decision in §18 with the
   reason (a host write that precedes the first instance in a context that never exports).

### 3. (§6.4, line 529; §7.12, line 2104) The write range ends at retire, but the code keeps running

Full title: "Retiring it drops the range" removes write confinement from a generation that old
activations still execute, which is the case hot replacement exists for.

**Problem:** The guarantee of decision 8 and §6.4 is that published code is never written, proved by
the scan against "the ranges of the published generations". The doc ends a range at retire: "A
published generation lies below `pinned`, so a collection never renumbers a range, and retiring it
drops the range" (doc:529-530). But `retire` is refused only for live published dependents
(`DependentsLive`, doc:677-689), not for live instances, callables, or streams. §7.12 says "Old
`CallableHandle`s and open streams keep the instance they were bound to; they hold their generation
alive until they finish, because the registry names it" (doc:2104-2107), §7.14 keeps a generation
whose snapshot or instance names it (doc:2202-2204), and §16.1 Lifecycle has the case "publish while
a callable bound to the old generation is held" and "an older snapshot still resolves". Shared code
(`FrameRoutine`, `ClosureTemplate`, `PredicateSet`, `HostRoutine`) of that generation still runs
from `S` in place (doc:488-493). So after `retire`, a frame in the old generation can write its own
template and no scan sees it. The next `instantiate` of that id from an older snapshot would copy
the written cells into an image and, with MAJOR 2's fix, would not compare either. The generation is
the one that hot replacement promises to keep immutable (S10, doc:2842: "old activations keep their
generation").

The text also says ranges are "recorded at publication" (doc:525) and, for a base-resident
generation, built "at its first `instantiate`" (doc:527-529). Those are two different moments, and a
base-resident generation that is published but never instantiated has no range.

**Evidence:** doc:488-493, 525-530, 677-689, 2104-2107, 2202-2204, 2842, 3404;
`Z/arena_manifold.cpp:2662-2676` (the trail ends only when the last mark leaves, so it is available
under any old activation).

**Fix:**

1. Tie the range's life to the generation's cells. Record it at `publish` for both regimes (the walk
   already runs there, MAJOR 2 item 3). Drop it when the region pops and the collection frees the
   cells, i.e. when nothing names the generation (doc:2202-2204), not at `retire`.
1. Say in §6.4 that a retired generation with a live activation keeps its range, and add to §16.1
   Lifecycle: retire a generation, keep a stream bound to its frame routine open, write the template
   through a computed reference, and expect `Failed{WritesPublishedCode}` at the close.
1. State that installer modules fall outside the guarantee (doc:530 says they have no range; the
   decision-8 sentence at doc:57-59 says "published code is never written" without the exception).
   See MINOR 5.

## MINOR

1. **(§6.4, line 520; PR-22, line 3174) PR-22 takes a `Mark` the context cannot get.**
   `forEachWriteSince(const Mark &, fn)` needs the call's `trailSize` and `shadowCount`. The call's
   mark lives in `ChoicePoint::mark` inside the private `choiceStack_` (`V/vortex_vm.hpp:458`), and
   the VM has no accessor (only `choiceDepth()`, `:586`). Either add one to PR-20's VM files, or
   change PR-22 to take the two counts and let the context read `trailSize()` and `shadowCount()`,
   which are public (`Z/arena_manifold.hpp:763,1151`), before it pushes the sentinel. The second
   avoids a VM change and a half-filled `Mark`.
1. **(§6.4, lines 523-524; §18, lines 3591-3596) A per-pull scan closes the stream window, and §18
   re-argues the guard on a refuted premise.** "An `Item` read before the end may come from written
   code" applies to every VQL export, since each is a `Generator` (doc:2633-2636), so the host can
   see results from rewritten code until the close. The same accessor can scan only the entries
   since the last pull at each `Item`. Cost is the delta, and the window disappears. Separately, §18
   rejects a pre-write guard because it "needs a check in each arena mutator", then refutes that
   premise, and does not price the guard it left: a range test inside `trail()` and `shadow()`,
   which already sit on every write, would stop at the writing op and name it. Say why the post-hoc
   scan wins (no per-write cost, no range registry in the arena). The tree also has a core funnel,
   `VortexCore::writeValue` with `setWriteGuard` and a typed `WriteFault`
   (`V/vortex_core.cpp:293-324`; installed at `V/vortex_vm.cpp:272-281`), that §18 never mentions.
   It covers value writes only, so it cannot be the guarantee, but it is the existing immediate-veto
   precedent.
1. **(§6.4, line 524; §7.5, line 1437) "Nothing per write" understates the trail.** The first write
   to a pre-existing cell under a mark copies that cell's link and content runs to the tails
   (`Z/arena_manifold.cpp:2473-2535`) and `compact()` waits while a mark is outstanding
   (`:1505-1515`). The ABI puts every call under a mark, and installer routines and `Host` routines
   did not run under one before. The cost is small per call and proportional to distinct cells
   written. Say so next to the scan price, and add the trail copy to the OAF-11 per-call benchmark.
1. **(whole document; §12, lines 2852-3056) About 300 lines serve a card the default does not
   land.** §12 is 205 lines, §9.2 is 51, the OAF-12b and OAF-18 cards are 27, the conditional
   `expandTemplate` block in §7.1 is about 20, and PR-16, U-Q1, and four §18 items add more: roughly
   8 percent of 3,659 lines. §12 itself carries two things. The measured result (11.5 times the
   steps, 4 to 52 cells, 128 to 9 additions per artifact, doc:2976-2988, 3048-3052) is the evidence
   behind decision 12 and U-Q1 and is worth about 25 lines. The row designs, the `add` template, and
   the compare rows (about 180 lines) have no consumer under the default outcome. Move §12, §9.2,
   the two cards, PR-16, and the §7.1 block to `design/vortex-vql-extraction.md`, leave a stub with
   the measurements and the pointer, and drop `CallConvention::InlineTemplate` from the §7.6 enum
   (doc:1476) so the public header carries no value that only refuses. The owner's approval list
   then holds funded entries only. This is a recommendation, not a defect: nothing in §12 is wrong.
1. **(§7.14, lines 2182,2195,2274,2299; §6.4) Text for a declined PR-21 and repeated rules.** PR-21
   is required, yet four places still describe the declined path (the third region case, the
   `retention()` clause, the "cannot be collected" bullet). Keep that path in the PR-21 fallback
   column only. `WritesPublishedCode` appears eight times and the installer exemption is restated in
   §6.4, §7.10, §7.14 twice, U-Q18, PR-21, and §16.1. State each once and point to it; this and
   MINOR 4 would return about 100 lines.

VERDICT: NOT CONVERGED
