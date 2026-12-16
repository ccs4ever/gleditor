# Round 7 critique: Codebase Expert (vortex-module-abi.md)

Paths below are relative to the repo root. Source paths under `apps/common/xanadu/` are abbreviated
`X/` (so `X/vortex/vortex_vm.cpp` is `apps/common/xanadu/vortex/vortex_vm.cpp`), `V/` is
`X/vortex/`, and `Z/` is `X/zigzag/`. Document line numbers refer to revision 7 of
`design/vortex-module-abi.md` as it stands in the working tree. `HEAD` is `18b601d9`; `git status`
shows only the design document and the review directory as changed, so the earlier `file:line`
citations still hold. Nothing was built or run. This is a focused round: BLOCKING and MAJOR
findings, plus at most five MINOR bullets.

Tally: 0 BLOCKING, 3 MAJOR, 4 MINOR.

## Status of previous BLOCKING/MAJOR findings

- R6.M1 (the remapped importer still copies dimension-rank links): PARTLY. Revision 7 takes every
  repair I proposed: `importCells` finds dimensions as members of the `d.dims` rank, maps each
  through `VortexCore::mintDimension`, mints and links nothing for it, copies no `d.dims` or
  `d.stdlib` link, returns a `std::vector<CellRef>`, and `finish` seeds `Store::sliceGenesis`. The
  citations hold (`V/vortex_stdlib.cpp:3601-3791`, `V/vortex_core.cpp:131-143`,
  `X/store.cpp:1091-1111`, `Z/arena_manifold.cpp:3765-3800`, `V/vortex_host.cpp:578-582`, and the
  six callers: `importLibrary` plus the five test sites
  `tests/xuzz/vortex_stdlib_test.cpp:445,728, 774,826` and `tests/xuzz/cell_text_h5_test.cpp:164`).
  The rule that finds the dimension cells does not work for two of the sources the design names, and
  `finish` still hands base dimension cells to a scratch store. See MAJOR 1 and MAJOR 2.
- R6.M2 (VAgent: agent cell, directory, `home`, and "no VAgent code changes"): PARTLY. The claim is
  withdrawn and the file list is right: lowering stops registering a directory
  (`X/vagent/decls.cpp:1194-1211`), `agentCellOf` (`X/vagent/executor.cpp:44-58`) and
  `directoryMembers` (`X/vagent/adapter.cpp:34-40`) walk `home +d.dirs -> directory +d.agents` and
  cache nothing, so a registered image agent is found unchanged, and `regenesisCycle`
  (`X/vagent/lineage.cpp:191-250`) promotes the agent. What is still wrong is the hand-off from the
  runner to the actor contexts, and the premise about the own-module scan. See MAJOR 3.
- R6.M3 (the frame's op set omits conditions and pipelines, and "first input" is wrong for
  `ApplyShape`): RESOLVED. §6.4 now covers `Call` and `Choice` targets, the precondition and
  postcondition cells, and a parameter pipeline, and names `ApplyShape` and computed subjects as
  limits that the trail scan covers. Each citation holds
  (`V/vortex_vm.cpp:44-49,2357-2362,2458, 3750-3751,4982-4986`;
  `V/opcode_table.hpp:190,296,726-730,1505`; `V/held_closure.cpp:1033`, the only `attachPipeline`
  caller; `X/vql/compile_semantic_shape.cpp:123-125`; `X/vql/compile_view_steps.cpp:109-118`;
  `X/vql/compile_call.cpp:962-974`).
- R6 MINOR 1 (own-module scan cited at the wrong file): RESOLVED. The scans are cited at
  `X/vagent/executor.cpp:226-231` and `X/vagent/adapter.cpp:339-345`, and the second is in PR-17.
- R6 MINOR 2 (closure-cap typing): RESOLVED. PR-19 adds `ClosureDescriptorError::fault`
  (`V/vortex_vm.hpp:179-181`), keeps the fault in the outer catch (`V/vortex_closures.cpp:868-870`,
  which today turns the inner `if (faultOf(error)) throw;` at `:866` back into a bare message), and
  forwards it at `:1261`. The three `faultOf` throw tests still compile, and the count of 17 sites
  in `V/vortex_vm.cpp` (14 `.fault =`, three `Refusal{}`) plus `V/vortex_contracts.cpp:191` and
  `V/vortex_resume.cpp:104` is right.
- R6 MINOR 3 (the fourteen containers): RESOLVED. §7.14 lists all 18 tables. I counted them in
  `V/vortex_vm.hpp:455-480,1015-1034,954-955`: 17 distinct members plus the resume pair counted
  once. `pruneAssemblyState` walks the other 14 (`V/vortex_vm.cpp:531-556`), `Halt` refuses an open
  guard, group, or scope (`:4758-4780`), and a `ChoicePoint` restores the 14 of §7.14
  (`:480-493,2262-2282`). The persistent and transient split in §10.4 of the disposition and §7.14
  is consistent with the restore blocks.
- Rounds 1 to 5: no regression found in the claims I re-read. The trail claims of the new §6.4 check
  out (see below). PR-21 and the PR-19 closure sites are unchanged against the tree.

## Claims checked against the tree

| Claim in revision 7                                                                                                               | Result                                                                                                                                                                                                                                                                                                                                               |
| --------------------------------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `setOneSide`, `setContent`, and `setValueBits` all call `trail`                                                                   | Holds (`Z/arena_manifold.cpp:1541-1545`, `:2194`, `:2215`). `link` reaches `setOneSide` at `:1655`, and nothing else assigns a slot field or a link in the file, so there is one funnel per kind of write.                                                                                                                                           |
| A base cell is shadowed above the mark, `trail` records nothing for it, and `shadowOrder_` lists it                               | Holds (`:2432-2471` mints the shadow at `slots_.size()`, `:2473-2483` returns for `dense >= floor.cells`, `:2543-2545` reads `shadowOrder_`).                                                                                                                                                                                                        |
| `discard` keeps the entries until the last mark leaves                                                                            | Holds (`:2662-2676`: `trail_.clear()` only when `outstandingMarks_` reaches 0). The scan therefore has to run before the cut, as §6.4 says.                                                                                                                                                                                                          |
| `Mark::trailSize` and `Mark::shadowCount` exist                                                                                   | Holds (`Z/arena_manifold.hpp:215,221`).                                                                                                                                                                                                                                                                                                              |
| PR-22: `trail_` and `shadowOrder_` are private, so a caller cannot ask which cells were written                                   | Half true. `trail_` is private. `shadowOrder_` is already read through the public `shadowOrder()` (`Z/arena_manifold.hpp:773`; `X/vagent/lineage.cpp:219`). See MINOR 1.                                                                                                                                                                             |
| `wroteOlderCellSince` is a boolean and is `O(entries x shadows)`                                                                  | Holds (`:2540-2560`, `isShadowSlot` walks `shadowOrder_` per entry). One caller (`X/vql/execution.cpp:256`).                                                                                                                                                                                                                                         |
| `importCells` is a template over `Manifold` and `ArenaManifold` that both answer `slot`, `dimensionsOf`, `handleTarget`, `textOf` | Holds for those four (`Z/manifold.hpp:446,491,508,537`; `Z/arena_manifold.hpp:811,862,885,896`). It is not enough for the `d.dims` membership step. See MAJOR 1.                                                                                                                                                                                     |
| `mintDimension` re-finds, so a mapped dimension is neither minted nor linked                                                      | Holds (`V/vortex_core.cpp:131-143`: `baseDimensionNamed`, then `findDimension` on the rank, then mint at the rank tail). `d.dims` itself maps to itself, because `findDimension` starts the walk at the `d.dims` cell.                                                                                                                               |
| The importer reads each source cell by value before it mints                                                                      | Holds as a requirement. Today's loop reads `slot` and `textOf` per cell and then calls `makeCell` (`V/vortex_stdlib.cpp:3690-3706`), and `ArenaManifold::slot` returns a view into `slots_`, which `makeCell` can reallocate.                                                                                                                        |
| An image import mints a contiguous run                                                                                            | Holds if dimensions are mapped first: the mint loop and the handle pass write no link on a base cell, and the link loop writes only between module cells, so no shadow interleaves. `mintDimension` on a missing dimension links the old rank tail, which is before the run.                                                                         |
| VAgent agent-directory shape and readers                                                                                          | Holds. Besides `agentCellOf` and `directoryMembers`, the same walk is repeated at `X/vagent/executor.cpp:436-438,839-841,953-959,2877-2882` and `X/vagent/adapter.cpp:211-217,386-390`, and the writers at `:953-959` and `adapter.cpp:386-390` append spawned members to the registered directory. All read the same shape, so none needs a change. |
| `regenesisCycle` promotes the agent cell every cycle                                                                              | Holds (`X/vagent/lineage.cpp:191-250`). Only `tests/xuzz/vagent_p16_test.cpp` calls it; `apps/vagent/main.cpp` calls `seedProgramImage` (`:146`) and `MeshActorRuntime::spawn` and never `regenesisCycle`.                                                                                                                                           |
| PR-20 persistent and transient tables, `forgetCells`, quiescence test                                                             | Holds for the lists. The emptiness test is written three times (`V/vortex_bindings.cpp:177`, `:298-305`, `:658-660`), not once, and the macro has to generate map, set, and `std::optional<CellRef>` (`streamCursor_`) rows plus the resume pair, whose `resumeValues_` is keyed by token id and not by cell. See MINOR 4.                           |
| PR-21 `olderLinksOwned`                                                                                                           | Holds (`Z/arena_manifold.cpp:2947-2967` refuses, `:2972-2976` marks only from `roots`, `:3038-3048` renumbers every holder). The VAgent registration writes `home`'s shadow slot, which sits below `identityFloor()`, so PR-21 is what lets the directory survive a collection.                                                                      |
| Vicon: every export yields at `VICON_HALT`, a `write` suspends there                                                              | Holds (`X/vicon/compiler.cpp:800-823,889-902,927-931`: one `resultCell`, one `VICON_HALT`, the tee's `Jump` to `haltOp`). Two wording points are in MINOR 5.                                                                                                                                                                                         |

## BLOCKING

None.

## MAJOR

### 1. (§6.9 line 828, PR-7) `importCells` cannot find the dimensions of a bare store or an arena

Full title: The `d.dims` rank is how `importCells` finds dimensions, but the stores the exporters
write have no such rank, and `ArenaManifold` cannot say where its rank is.

**Problem:** §6.9 says `importCells` "finds the source's dimension cells as the members of its
`d.dims` rank, where `Store::sliceGenesis` and `promote` file them". That holds only when the
destination had a genesis before the promotion. Two of the sources the design names fail.

First, the library stores. `exportModuleToStore` and `exportStandardLibraryToStore` promote into
whatever store the caller passes, and the tests pass a bare `xanadu::Store`
(`tests/xuzz/vortex_stdlib_test.cpp:722-728`; `:755` and `:810` build `library` the same way, as
does `tests/xuzz/cell_text_h5_test.cpp:154`). In a store with no genesis the first two cells made
become `home` and `d.dims` by fiat (`X/store.cpp:292-306`), and `promote` files a carried dimension
on the rank only when the store's home and `d.dims` predate the promotion
(`Z/arena_manifold.cpp:3771-3780`: `!mintedHere(*dimsRank) && !mintedHere(*homeCell)`). The comment
at `:3771-3774` says so for exactly this case. So a bare library store has dimension cells that no
rank holds, and the "d.dims" cell is whichever cell the promote happened to mint second. The
existing importer says the same thing about library files: "a library file's dimensions are cells
reached through the links that use them, and need not be registered on a rank"
(`V/vortex_stdlib.cpp:3742-3746`). With the rule as written, `importCells` finds no dimension, mints
each as an ordinary cell, copies its links, and reproduces the R5 defect on the one path the §16.1
round-trip case ("a stdlib export and import round trip returns every module cell") exercises. The
same genesis-less promote makes the first module cell the store's `home`, so the importer's
`isSourceHome` skip drops a module from the vector.

Second, the arena. `ArenaManifold` has no `dimsDimension()`. Its `homeCell()` is the base's
(`Z/arena_manifold.hpp:522-524`, nullopt when base-less), and `dimensions()` is the base's list plus
`arenaDims_` (`Z/arena_manifold.cpp:39-52`), which holds only dimensions made with
`ensureDimension`. `VortexCore` mints its dimensions with `makeCell` and a rank link
(`V/vortex_core.cpp:22-33,131-143`) and never registers them in `arenaDims_`. So the arena instance
of the template cannot answer the membership question with the four methods §6.9 lists. The tree
already shows the right source: `VortexHost::exportProgram` walks
`rankAfter(arena, core.dims().dims, core.dims().dims)` (`V/vortex_host.cpp:708-713`).

**Evidence:** `X/store.cpp:292-306`; `Z/arena_manifold.cpp:3350-3384,3771-3780`;
`Z/arena_manifold.hpp:522-524`; `Z/arena_manifold.cpp:39-52`; `V/vortex_core.cpp:22-33`;
`V/vortex_host.cpp:708-713`; `V/vortex_stdlib.cpp:3742-3746`;
`tests/xuzz/vortex_stdlib_test.cpp:722-728,755,810`; `tests/xuzz/cell_text_h5_test.cpp:154`;
`design/vortex-module-abi.md:823-844`.

**Fix:** Replace the first bullet's "as the members of its `d.dims` rank, where
`Store::sliceGenesis` and `promote` file them" with:

> finds the source's dimension cells from a rank the caller names: `importCells` takes the `d.dims`
> rank root as a parameter, which is `Manifold::dimensions()` for a store or a base, and for an
> arena the walk `rankAfter(arena, core.dims().dims, core.dims().dims)` that `exportProgram` already
> uses (`V/vortex_host.cpp:708-713`). A store with no `d.dims` rank is
> `Malformed{MalformedPackage}`, and the importer never guesses a dimension from a link.

and add to PR-7's row, and to OAF-14's conversion of the exporters: `exportModuleToStore` and
`exportStandardLibraryToStore` call `Store::sliceGenesis` on a destination with no home before they
promote, so the rank exists and the module cells are not the home. Under the owner's pre-production
ruling the old genesis-less library files are refused and not read, and the five test sites that
build a bare `Store` (`vortex_stdlib_test.cpp:722,755,810`, `cell_text_h5_test.cpp:154`) move to a
seeded one. Add to §16.1 "Serialization": a stdlib export into a store with no genesis is refused at
export or seeded, and the import of the seeded store returns every module cell.

### 2. (§6.9 line 846, `finish`) `finish` promotes base dimension cells into a scratch store

Full title: `finish` promotes from the compiler's arena into a scratch store, and `promote` maps
every base cell to itself, so dimensions and other base cells reach the scratch store as numbers it
does not have.

**Problem:** `ModuleBuilder::create(VortexCore &source, ...)` takes "the compiler's own core", and
`finish` "promotes the declared roots out of its arena" into a scratch `Store` that `sliceGenesis`
seeds (§6.9 line 846; header comment at line 981). Every existing `promote` caller promotes into the
store that is the arena's own base store. That is why `promote` maps a non-ephemeral cell to itself
(`Z/arena_manifold.cpp:3421-3425`: `real.emplace(arena, arena)`), writes a link with
`real.find(edge.dim)` (`:3727-3731`), and filters carried dimensions on `isEphemeral(dim)`
(`:3214,3356-3364`, `V/vortex_host.cpp:710-713`). The function names the case where the base store
is not the destination: "base store != destination (latent wrong-cell hazard for repoints)"
(`:3316-3326`), and refuses it only under `commitShadowed`. Only `home` has a stand-in for a
different store (`standsForSourceHome`, `:3228-3230`).

A compiler core over a base that holds its dimensions is the common case, not an edge. `VortexCore`
takes each dimension from the base when the base has it (`V/vortex_core.cpp:25,131-132,492-495`:
`baseDimensionNamed`), and `apps/vagent/main.cpp:127-140` files the whole vocabulary into the
lineage first so that "dimension names resolve to filed cells". Every symbol, chain, and descriptor
of such a module links along a base dimension cell. `finish` then calls
`Store::setLink(version, real.at(cell), <base cell number>, ...)` on a scratch store whose indices
are its own, so the call either fails or aims at an unrelated cell. The design's "carried
dimensions" do not cover this, because the carried set takes ephemeral cells only. The seeded
`sliceGenesis` helps only the arena-built dimension case that R6.M1 described.

**Evidence:** `Z/arena_manifold.cpp:3214,3228-3230,3293-3326,3356-3364,3421-3425,3727-3731`;
`V/vortex_core.cpp:25,131-132,492-495`; `V/vortex_host.cpp:708-716`; `apps/vagent/main.cpp:127-146`;
`design/vortex-module-abi.md:846-855,981-991,3636` (U-Q17).

**Fix:** Take the scratch store out of `finish`. The image import already reads an arena through
`importCells`, and `finish` needs the same thing: its `order` is `S_copy` from the §6.4 walk over
the compiler's core, its source is the compiler's `ArenaManifold` with the rank walk of MAJOR 1, and
it maps dimensions by name. Replace the paragraph at lines 846-855 with:

> `finish` imports `S_copy` straight from the compiler's arena with `importCells`, as `instantiate`
> does for an image, and writes the module cells in `context`'s arena. A dimension of the compiler's
> core, base or arena, maps to `context`'s own by name. A cell whose content is a span of a scroll
> that `context`'s reader cannot read is `Malformed{MalformedPackage}`. No scratch store, caller
> scroll, or genesis is involved.

Then U-Q17 closes the other way (the scratch store is not used), the "one promote and one import per
`finish`" price in OAF-11's benchmark becomes one import, `exportModuleToStore` keeps the bounded
promote and the vouch list as its own road (PR-7 stays, and the sentence "the one road shared with
`exportModuleToStore`" goes), and §16.1 gains a case: a module built in a compiler core whose
dimensions are base cells (the `apps/vagent/main.cpp` shape) finishes, publishes, and runs. If the
owner prefers to keep the scratch store, PR-7 must instead extend `promote` so that, when
`from.base()->store() != &store`, a non-ephemeral dimension is re-found by name in the destination
like the `refiled` branch (`:3344-3384`) and any other non-ephemeral cell it meets is refused as
`TargetNotInDestination`. That is more register surface for the same result.

### 3. (§11.3 line 2760, PR-17) The runner cannot hand an actor context the image's module

Full title: VAgent actors run in `WorkerContext`s that `MeshActorRuntime` builds over the lineage
fold, so "the own-module scans take the image's module cell from the runner" has no channel, and the
first `+d.stdlib` member is already an installer today.

**Problem:** §11.3 says the runner asks `imageModule` for the image's module cell, registers the
agent on `home +d.dirs`, and that the scans at `X/vagent/executor.cpp:226-231` and
`X/vagent/adapter.cpp:339-345` "take the image's module cell from the runner". Three facts in the
tree contradict the mechanism.

- The scans do not run in the runner. The executor and the genesis hook run in the actor's own
  `WorkerContext`, which `MeshActorRuntime` creates over the fold at spawn and resume
  (`V/mesh_actor.cpp:188-190,323`; `apps/vagent/main.cpp:253,285`:
  `ActorLineage{fold.get(), &lineage}`), and their signatures are `executor_(turn, ctx)` and
  `genesis(genesis, ctx)` (`X/vagent/executor.cpp:253`, `X/vagent/adapter.cpp:322`). They get no
  module cell, and the cell the runner holds is a number in the compiler context, not in the fold.
- The runner does not keep one context. It lowers in a throwaway `compile` context and promotes the
  whole program from `programRoot`, which is `core.home()` (`X/vagent/decls.cpp:2013`), with
  `seedProgramImage` (`apps/vagent/main.cpp:130-146`). That promote walks every `d.stdlib` module
  and, after revision 7, the registered directory, so the fold holds the template module and the
  image's agent. The fold also records `imageExtent` as the arena's `cellCount()` at the end of
  lowering (`X/vagent/decls.cpp:2035-2048`), and `regenesisCycle` treats a cell above it as
  state-side (`X/vagent/lineage.cpp:219-231`). An image that `instantiate` mints after lowering lies
  above it, so the extent has to be taken after the instantiate and the registration, and the text
  does not say so.
- "Which would now be an installer" is already true. `WorkerContext` builds `VortexStdLib`, whose
  constructor runs `bootstrap()` (`V/worker_context.hpp:59-62`, `V/vortex_stdlib.cpp:46-50`), and
  `getOrCreateModule` appends each of the 18 `std:` modules to `home +d.stdlib`
  (`V/vortex_core.cpp:205-214`; `V/vortex_stdlib.cpp:83-101`) before `lowerProgram` appends the
  agent's module (`X/vagent/decls.cpp:2014`). So the first `+d.stdlib` member that `binds.ownModule`
  takes today is `std:memoize`, and graft and learn resolve bare names against it
  (`X/vagent/meta.cpp:1824-1827`). The design treats the scan as correct now and wrong only after
  the change. I did not run it, but the order is plain from the two calls, and OAF-16 should start
  by testing it.

**Evidence:** `V/mesh_actor.cpp:188-190,323`; `apps/vagent/main.cpp:127-146,253,285`;
`X/vagent/executor.cpp:226-231,253`; `X/vagent/adapter.cpp:322-345`;
`X/vagent/decls.cpp:2013-2014, 2035-2048`; `X/vagent/lineage.cpp:191-250`;
`X/vagent/meta.cpp:1824-1827`; `V/worker_context.hpp:59-62`; `V/vortex_stdlib.cpp:46-50,83-101`;
`V/vortex_core.cpp:205-214`; `design/vortex-module-abi.md:2751-2770`, PR-17 row.

**Fix:** Replace "so they take the image's module cell from the runner" with:

> The runner writes the image's module cell into the program as a cell, a `home` vars record named
> `ownModule` that holds a reference cell, as it writes `imageRecord` and `imageExtent`
> (`X/vagent/decls.cpp:2035-2045`), after `instantiate` and the registration and before
> `seedProgramImage`. The scans at `executor.cpp:226-231` and `adapter.cpp:339-345` read it with
> `varsRecord(arena, core, programRoot, "ownModule", false)` instead of taking the first `+d.stdlib`
> member, so an actor context over the fold, a resumed one included, finds the same module.
> `imageExtent` is recorded after that step. The first `+d.stdlib` member was an installer before
> this change (`V/vortex_stdlib.cpp:83`), and OAF-16's first step adds a test that graft binds the
> agent's module.

Add `apps/vagent/main.cpp:127-146`, `X/vagent/decls.cpp:2035-2048`, and `X/vagent/decls.hpp` (the
`directory` field, `:64-71`, which lowering no longer fills) to PR-17's file list, and add the three
VAgent test files that read the directory (`tests/xuzz/vagent_decls_test.cpp`,
`vagent_executor_test.cpp`, `vagent_adapter_test.cpp`) to OAF-16's scope. State that a context with
two registered directories resolves `agentCellOf` to the first one (`X/vagent/executor.cpp:52-55`),
so one VAgent image per context is the supported shape.

## MINOR

1. **PR-22 needs only half its text (PR-22, §6.4).** `shadowOrder()` is public
   (`Z/arena_manifold.hpp:773`), so the shadow half of the scan is a `subspan` from
   `Mark::shadowCount`. Narrow the accessor to the trail, and have it yield each entry's cell name
   (`TrailEntry::saved.birthOp`, `Z/arena_manifold.hpp:193-196`), not its dense index. The two agree
   for a cell born in the arena. They differ for a slot that shadows a base cell (`:2456-2458`: "the
   shadow's name is the base cell's ref"), which matters if a published base cell was shadowed
   before the call by a write that no scan saw.
1. **PR-17 lists a file that does not change (`X/vagent/lineage.cpp:225-250`).** `regenesisCycle`
   takes `agentRoot` as a parameter, so "the lineage root is the image's agent" is a caller's
   choice, and the callers are tests. The file stays in PR-7 for the vouch lines (`:123,236`). Move
   it out of PR-17's list or say what changes.
1. **§7.14 and the `rekey` text count two things loosely (PR-20).** The quiescence test is written
   three times in `V/vortex_bindings.cpp` (`:177`, `:298-305`, `:658-660`), and `snapshotBindings`
   adds a live-cursor test (`:306-314`) that §7.14's "requires a quiescent VM" should state. The
   macro also has to cover `streamCursor_` (an `std::optional<CellRef>`, copied and not swapped,
   `V/vortex_vm.cpp:494,2283`) and `resumeValues_`, which is keyed by token id and not by cell.
1. **Vicon wording (§11.4).** `Driver::resume` resumes at `program_.failOp`, the program's own
   `VICON_FAIL` (`X/vicon/driver.cpp:52-53`; `X/vicon/compiler.cpp:896`), not at the context's
   `goalFailOp()`. Both are `Fail` ops, so the ABI's `pull` behaves the same, but the sentence "as
   `Driver::resume` runs it" is not exact. The stub's `Call` binds `procTargets_[name]`, the
   `VICON_PROC_ENTRY` indirection (`X/vicon/compiler.cpp:914,936`), not `procEntries_[name]`, which
   is the body entry that `:937` fills after the stubs are emitted.

VERDICT: NOT CONVERGED
