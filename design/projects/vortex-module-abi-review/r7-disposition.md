# Round 7 disposition: vortex-module-abi.md

Lead editor's ruling on the six round-7 critiques (`r7-writer.md`, `r7-vortex.md`, `r7-codebase.md`,
`r7-architect.md`, `r7-ergo.md`, `r7-zigzag.md`). The revised document is revision 8 of
`design/vortex-module-abi.md`, dated 2026-12-12. The conditional VQL scalar extraction is split into
`design/vortex-vql-scalar-extraction.md` (revision 1). Paths are relative to the repo root. `X/` is
`apps/common/xanadu/`, `V/` is `X/vortex/`, `Z/` is `X/zigzag/`. Section numbers (`§`) refer to the
revised core document unless a section of the extraction document is named. Register entries are
`PR-n`.

Finding IDs use the severity letter and the number each critic printed inside that severity
(`architect-M1`, `vortex-m3`). Writer, codebase, architect, ergo, and zigzag restart numbering
inside each severity. Vortex prints MAJOR 1 and 2 and MINOR 3 to 7. A merged item is `G<n>`. Open
questions are `U-Q<k>`. Rulings 1 to 8 are the orchestrator's rulings of this round.

## 1. Tally

| Critic    | BLOCKING |  MAJOR |  MINOR | Findings |
| --------- | -------: | -----: | -----: | -------: |
| writer    |        0 |      2 |      5 |        7 |
| vortex    |        0 |      2 |      5 |        7 |
| codebase  |        0 |      3 |      4 |        7 |
| architect |        0 |      3 |      5 |        8 |
| ergo      |        0 |      1 |      5 |        6 |
| zigzag    |        0 |      2 |      5 |        7 |
| **Total** |    **0** | **13** | **29** |   **42** |

| Disposition | Findings | Notes                                                                                             |
| ----------- | -------: | ------------------------------------------------------------------------------------------------- |
| Accepted    |       42 | 7 carry a modified or refused sub-ask (§7). 1 sets numbers that the owner may change (U-Q19)      |
| Deferred    |        0 | The owner-settable pass line of `architect-M2` has a default in `U-Q19`; the finding is met       |
| Refused     |        0 | No finding is wholly refused. Three premises (§3) and eight sub-asks (§7) are refused or modified |

The 42 findings merge into 5 MAJOR items and 20 MINOR items. All six verdicts were NOT CONVERGED.
Every MAJOR finding was verified at its `file:line` in the current tree (§2), and none described a
defect that is not there. Three premises behind them needed correction (§3).

## 2. Verification against the current tree

| Claim                                                                                                          | Evidence read                                                                                                                                                                                                                         | Result                                                                                                                           |
| -------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------- |
| A trail entry's `dense` is a shadow slot for a cell shadowed before the mark (vortex-M1, ruling 1)             | `Z/arena_manifold.cpp:2432-2471` (`shadow` mints at `slots_.size()`, keeps `birthOp`, "the shadow's name is the base cell's ref", `:2456`), `:2473-2483` (`trail` records an entry for `dense < floor.cells`)                         | **Confirmed.** `TrailEntry::saved.birthOp` is the base ref there, and `refOf(dense)` for a cell this arena minted (`:2056-2075`) |
| `publish` shadows the base's tail module cell before any later call's mark                                     | `V/vortex_core.cpp:205-214` (`getOrCreateModule` links onto `rankTail(home, d.stdlib)`), `Z/arena_manifold.cpp:1646` (`applyLinkWrites` shadows each side)                                                                            | **Confirmed.** A later write to that cell is a trail entry that no `dense`-vs-base-ref test finds                                |
| `shadow` is reached only from writers                                                                          | `Z/arena_manifold.cpp:1646,2190,2211` (the only three call sites; `grep` over the file)                                                                                                                                               | **Confirmed.** A read never raises a false hit                                                                                   |
| Position can be read without a `Mark` (architect-m1, codebase-m1)                                              | `Z/arena_manifold.hpp:765` (`shadowCount()`), `:773` (`shadowOrder()`), `:1151` (`trailSize()`), `:193-196` (`TrailEntry`), `:2606-2631` (`mark()` copies the same two sizes)                                                         | **Confirmed.** The pair read before the sentinel push is at or below the `Mark`'s, so a scan from it is a superset               |
| A write after a backtrack can sit below the previous scan position (ergo-M1)                                   | `Z/arena_manifold.cpp:2662-2676` (`discard` clears only at the last mark), `V/vortex_vm.cpp:2137-2200` (`backtrack` releases the mark, which truncates trail and shadows)                                                             | **Confirmed.** The start is the lower of the two positions                                                                       |
| A bare `Store` has no `d.dims` rank, and `promote` files dimensions only onto a pre-existing one (codebase-M1) | `X/store.cpp:292-306` (first two cells become `home` and `d.dims`), `Z/arena_manifold.cpp:3771-3780` (`!mintedHere(rank) && !mintedHere(home)`), `V/vortex_stdlib.cpp:3742-3746`                                                      | **Confirmed.** A genesis-less library has dimension cells on no rank                                                             |
| `ArenaManifold::dimensions()` misses core-minted dimensions (codebase-M1, zigzag-m1)                           | `Z/arena_manifold.cpp:39-52` (base list plus `arenaDims_`), `:76-103` (the only inserts), `V/vortex_core.cpp:22-34,131-143` (`makeCell` plus a rank link), `V/vortex_host.cpp:708-713` (`rankAfter(arena, dims().dims, dims().dims)`) | **Confirmed.** The caller supplies the list                                                                                      |
| `promote` maps a non-ephemeral cell to itself, so a scratch store cannot take base dimensions (codebase-M2)    | `Z/arena_manifold.cpp:3421-3425` (`real.emplace(arena, arena)`), `:3316-3326` (the named hazard), `V/vortex_core.cpp:25,131-132` (`baseDimensionNamed` first), `apps/vagent/main.cpp:127-140`                                         | **Confirmed.** The evidence favours `importCells` from the arena over extending `promote`                                        |
| Dimension cells are promoted as ordinary cells and filed only by `usedDimensions`                              | `Z/arena_manifold.cpp:3176-3206` (`discover(edge.dim, false)`), `:3635-3648,3732,3782` (`usedDimensions`, `carriedDimensions`)                                                                                                        | **Confirmed.** The exporters carry the arena's rank, as `exportProgram` does, so operand-only dimensions are filed               |
| The `-d.values` back-edge of an entry leaks a walk into sibling exports (zigzag-M2)                            | §6.4 walk (every link edge, `d.symbols` and `d.dims` excepted), `Z/arena_manifold.hpp:977-980` (a link maintains both ends)                                                                                                           | **Confirmed.** Partial walks stop at an edge into a symbol cell                                                                  |
| Registration appends a second directory (zigzag-M1)                                                            | `X/vagent/executor.cpp:44-58` (`agentCellOf` takes the first directory with enough members), `X/vagent/adapter.cpp:322-345` (`members.front()`), `X/vagent/lineage.cpp:237` (agent promoted each cycle)                               | **Confirmed.** Find-or-replace is needed. See §3, P3                                                                             |
| The actor contexts have no channel to the runner's module cell (codebase-M3)                                   | `V/mesh_actor.cpp:188-190,323-324` (`WorkerContext` over the fold), `apps/vagent/main.cpp:253,285` (`ActorLineage{fold.get(), &lineage}`), `X/vagent/executor.cpp:226-231,253`, `X/vagent/adapter.cpp:322,339-345`                    | **Confirmed.** `varsRecord(..., "ownModule", false)` reads the fold                                                              |
| The first `+d.stdlib` member is `std:memoize`, not the agent's module                                          | `V/vortex_stdlib.cpp:46-50,83-101` (constructor appends 18 installers), `X/vagent/decls.cpp:2014` (agent's module appended after)                                                                                                     | **Read, not run.** OAF-16's first step tests it                                                                                  |
| `imageExtent` is `cellCount()` at the end of lowering                                                          | `X/vagent/decls.cpp:2035-2048`, `X/vagent/lineage.cpp:219-231`                                                                                                                                                                        | **Confirmed.** An image minted later lies above it, so the extent is taken after the instantiate and the registration            |
| The macro misses three hand lists (architect-M1, vortex-m3, codebase-m3)                                       | `V/vortex_vm.cpp:2166-2179` (`backtrack` moves 14 fields), `:52-66,2031-2035` (`ChoiceSnapshotView` and its positional initializer), `:70-125` (`countSnapshotEntries`), `:640-649` (per-backing erase)                               | **Confirmed.** `abortOwnedMutationGroups` (`:480-493`) and `abortScopedChoices` (`:2262-2282`) swap, `backtrack` moves           |
| The quiescence rule is not "all transient tables empty"                                                        | `V/vortex_bindings.cpp:298-325` (non-empty-stack tests on `guardScopes_`, `mutationGroups_`, a live-cursor test, a `streamCursor_` test), `:177`, `:658-660` (the five-conjunct test, written three times)                            | **Confirmed.** `isQuiescent()` is `snapshotBindings`'s predicate                                                                 |
| Payloads alias across tables (vortex-m4)                                                                       | `V/vortex_streams.cpp:175` (`streams_` shares), `:195` (`CopyCellRefs` shares one `IteratorState`), `:373` (`chunks.push_back(found->second)`), `V/vortex_vm.hpp:334-339,400-402`                                                     | **Confirmed.** One pass-wide memo                                                                                                |
| The trail copies runs on the first write under a mark (architect-m3)                                           | `Z/arena_manifold.cpp:2473-2535`, `:1505-1515` (`compact()` waits while a mark is outstanding)                                                                                                                                        | **Confirmed.** Priced in §6.4 and §7.10                                                                                          |
| The Vicon stub calls the `VICON_PROC_ENTRY` indirection, and `Driver::resume` fails the program's `VICON_FAIL` | `X/vicon/compiler.cpp:828-833,896,914,936-937`, `X/vicon/driver.cpp:52-53`                                                                                                                                                            | **Confirmed.** §11.4 reworded                                                                                                    |

## 3. Premises refused or qualified on evidence

| ID  | Premise (source)                                                                                                                                     | Evidence                                                                                                                                                                                                                                                       | Result                                                                                                                                                                      |
| --- | ---------------------------------------------------------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| P1  | Four test sites build a bare `Store` that must move to a seeded one (codebase-M1: `vortex_stdlib_test.cpp:722,755,810`, `cell_text_h5_test.cpp:154`) | `tests/xuzz/vortex_stdlib_test.cpp:810` and `tests/xuzz/cell_text_h5_test.cpp:154` already call `sliceGenesis({})`. `:722-728` goes through `exportStandardLibraryToStore`, which now seeds. `:445` imports an empty `Store{}` and expects `NoModule`          | **Refuted for three of four.** Only `vortex_stdlib_test.cpp:755`, a direct `promote` into a bare `Store`, must seed. Recorded in §6.9 and PR-7                              |
| P2  | An arena-built template's id compare at `instantiate` can move to `publish` once per generation (architect-M2, fix 3)                                | The compare's only target is a host C++ write outside any call, and no trail covers it. A write between `publish` and the first `instantiate` is seen only by a walk at `instantiate`. A base template cannot differ unless a context shadows it               | **Modified.** The walk stays per instance for a generation built here (priced, §7.10, §18). It is skipped for a base-resident generation unless a shadow lies in `S` (§6.9) |
| P3  | A persisted directory exists when the runner registers (ruling 4, zigzag-M1)                                                                         | `apps/vagent/main.cpp:127-146` starts from a fresh `xanadu::Store lineage` each run, and nothing in `apps/vagent` calls `regenesisCycle`. A persisted directory arises for spawned members over the fold, and for a resume or a later run over a saved lineage | **Qualified, ruling kept.** Registration is find-or-replace as ruled. The text says the case is spawn, resume, or a promoted fold. It was read from the code and not run    |

The ruling premises that held: a write to a cell shadowed before the mark must be caught (§2, row
1); the macro must cover the backtrack restore block, the snapshot view, and `countSnapshotEntries`
(§2, row 13); and `finish` can import straight from the compiler's arena (§2, row 7).

## 4. Merged items

Every item is Accepted. "Doc" is where revision 8 changes. Modified and refused sub-asks are in §7.

### 4.1 MAJOR items

| Item | Critic IDs                                        | What changed and where                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                               |
| ---- | ------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| G01  | vortex-M1, architect-M3, writer-M2                | **§6.4 "Enforcement is dynamic", §6.9 "The id at `instantiate`", §6.1, §7.10, §7.12, §7.14, §16.1, PR-22.** One keyspace of `CellRef` names: `TrailEntry::saved.birthOp` for the trail and the base ref from `shadowOrder()` for shadows, never a dense number. Ranges exist for every published generation from publication: two integers at `publish` for a generation built here, one shared closure walk per `ContextBase` for base-resident ones (deferred to the first scan that meets a base name), instantiated or not, dependency records included. A range lives with the generation's cells and is dropped in the step that frees them, so a retired generation that a callable or stream still runs stays confined. One rule for the walk at `instantiate`, stated once in §6.9 and pointed to from §6.1, §6.4, and §7.10: walk on every instance for a generation built here, walk for a base-resident one only if a shadow lies in `S`, never for an installer module. `S_img` is cached per generation. §7.10 gets the time terms, the first-scan term, and the trail's copy-on-write. The contradiction "costs a context nothing but `registerProgramOps`" is fixed. |
| G02  | ergo-M1, vortex-M2                                | **§6.4 "When the scan runs", "On a hit", "The origin"; §7.2, §7.5, §7.6, §7.7, §7.14, §16.1, PR-22.** The scan runs where the outcome is produced: at `invoke`, `run`, and initializer return for a materialized outcome, and at each `pull` for a backtracking stream, from the lower of the previous position and the position after the resume `backtrack`. `close` runs no scan, cannot fail for this reason, and `close(Abandon)` and `close(Commit)` report alike. A hit is `Failed{PublishedWrite}`, a new `FaultKind` with `WriteDetail` (ordinal, link or value, the actual that was passed back) and `blame` set to the export, all built on the failure path before the rollback. For `invoke` and `run` no stream handle is made and the entry is popped. For a `pull` the stream is finished, writes are undone, the entry stays until `close`, a further `pull` repeats `Failed`, and `close` pops it and succeeds once. `close` is `[[nodiscard]]`. PR-22 is one accessor, `trailSince(trailSize)`, over a position pair that the context reads from the two public getters.                                                                                          |
| G03  | codebase-M1, codebase-M2, zigzag-M2, architect-M2 | **§6.9 "The import half", "The instance image"; §6.4 partial walk; §7.3; §7.10; §14 PR-7; §16.1; §19 U-Q17, U-Q19.** `importCells` takes the caller's dimension list (`dimensions()` for a store or base, the `exportProgram` rank walk for an arena), maps each by name, and returns the module cells and the cell map. A link along a dimension outside the list is `Malformed{MalformedPackage}`. Both exporters call `Store::sliceGenesis` when the destination has no home and carry the arena's dimension rank, so the stdlib round trip returns every module cell. `finish` imports `S_copy` straight from the compiler's arena with no scratch store, no genesis, and no `promote`. A `-d.values` edge from an entry to a symbol cell, and a `d.symbols` edge from a symbol, bound the partial walks of `readExport` and `S_img`. U-Q17 closes the other way. U-Q19's pass line is replaced by five checks that can fail.                                                                                                                                                                                                                                                    |
| G04  | zigzag-M1, codebase-M3, writer-M1                 | **§11.3, §6.7, §14 PR-7 and PR-17, §14.1, §13.1, §15 OAF-14 and OAF-16, §16.2.** Registration on `home +d.dirs` is find-or-replace. The runner files `imageRecord`, `imageExtent` (taken after the instantiate and the registration), and a new `ownModule` reference record on `home +d.vars`. The own-module scans of the executor and the genesis hook read `ownModule` with `varsRecord` in the actor contexts that `MeshActorRuntime` builds over the fold. The runner reaches the arena through the `VortexVM &` of its `VmSetup`. Lineage seeding has one owner, OAF-16 with PR-17, which takes its vouch list from the collector of the module walk. The runner unlinks its registration and records before `unload`. One VAgent image per context.                                                                                                                                                                                                                                                                                                                                                                                                                          |
| G05  | architect-M1                                      | **§7.14 "What the code does", PR-20, §16.1 "Tables".** The macro owns the members, the `ChoicePoint` fields and push, one `restoreFrom` for all three restore blocks, the snapshot view and initializer, the plain terms of `countSnapshotEntries`, `forEachCellKeyedTable`, and `isQuiescent()` (`snapshotBindings`'s predicate, shared by three sites). Two hand lists remain and the row says why. The `streamCursor_` row and the resume pair keyed by token id are covered. One pass-wide memo rewrites shared payloads once, `SequenceIteratorState::chunks` included. A `static_assert` ties restore flags to `ChoicePoint`'s fields.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                         |

### 4.2 MINOR items

| Item | Critic IDs                      | What changed and where                                                                                                                                                                                                                                                     |
| ---- | ------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| G01  | architect-m1, codebase-m1       | PR-22 no longer takes a `Mark`. The position pair comes from `trailSize()` and `shadowCount()`, trail names from `saved.birthOp`, shadow names from the already-public `shadowOrder()`.                                                                                    |
| G02  | architect-m2                    | §18 rewrites the write-guard item. A range test in `trail()` and `shadow()` needs a registry in the arena and a test per write. `VortexCore::writeValue` with `setWriteGuard` is cited as the value-only veto precedent. The stream window is closed by the per-pull scan. |
| G03  | architect-m3                    | §6.4 "Price", §7.5 price, and §7.10 name the trail's copy-on-write and `compact()` waiting under a mark. OAF-11's benchmark measures it (U-Q19 check 5).                                                                                                                   |
| G04  | architect-m4                    | Ruling 8. §12, §9.2, the OAF-12b and OAF-18 details, the `expandTemplate` block, PR-16's detail, the sealed-artifact row, and six rejected alternatives moved to the extraction document. The core keeps §12 as a stub (decision record, hooks).                           |
| G05  | architect-m5                    | The declined-PR-21 text is gone from §7.14 (region case 3, the bullet, the rekey clause) and from U-Q18. The installer exemption is stated once in §6.4 and the class table, and the others point to it. `WritesPublishedCode` is now the static diagnostic only.          |
| G06  | writer-m1                       | The extraction document's §4 replaces "No arena-to-arena copy exists" with the `importCells` route.                                                                                                                                                                        |
| G07  | writer-m2                       | "Image-class" is defined once in §6.4 and kept. The OAF-9 row reads "the `d.image-*` dimensions to VAgent". The scan is "write scan" everywhere, because it covers the shadow list as well as the trail.                                                                   |
| G08  | writer-m3                       | §7.14 says 18 rows, 19 members, the resume pair one row, and lists the nine transient tables. `retention()` lists `trigger` in §16.1.                                                                                                                                      |
| G09  | writer-m4                       | PR-7 lists `V/vortex_stdlib.hpp:597-600` and `V/vortex_host.cpp:579`. OAF-11's scope names the wrapper and the six callers.                                                                                                                                                |
| G10  | writer-m5                       | §1 item 8 and §4 item 8 read "(with PR-22)", and U-Q18 asks for PR-22. The doubled "stdlib module" in §2.1 is fixed.                                                                                                                                                       |
| G11  | vortex-m5, codebase-m4, ergo-m5 | §11.4 names `procTargets_[name]` (the `VICON_PROC_ENTRY` `Nop`), says `Driver::resume` fails the program's `VICON_FAIL` and the ABI fails `goalFailOp()`, and says every named procedure gets a stub because Vicon has no export marker.                                   |
| G12  | vortex-m6                       | §6.7 "Initialize": each initializer runs as a call, its `Returned` end is scanned, and a hit fails `instantiate` with `InitializationFailed` whose `cause` is `PublishedWrite`.                                                                                            |
| G13  | vortex-m7, ergo-m3              | §6.7 defines an open activation over an image-class export, and §7.6 checks `ActivationOpen` first in `invoke` and `run` for every convention. §7.5 says the "for each answer" idiom is refused for two image-class exports of one instance.                               |
| G14  | codebase-m2                     | PR-7 no longer lists `X/vagent/lineage.cpp:123,236`. PR-17 lists `:98-125,215-240` and says what changes: both promotes take the collector's vouch list.                                                                                                                   |
| G15  | ergo-m1                         | §6.7 states the rules for a `dependencyInstance` handle: `unload` and `drain` are `InvalidState`, `release` frees its slot, an outside id is `MissingModule`, a non-root handle is `InvalidHandle`.                                                                        |
| G16  | ergo-m2                         | `readExport` returns `Result<OwnedValue>`. A `View` returns a `ViewHandle` over the copy. The cost is charged to the scope's budget. §9.5 says every VPL view read copies its tree.                                                                                        |
| G17  | ergo-m4                         | §7.5 reads "open, pull to `End`, close", and the §16.1 row follows.                                                                                                                                                                                                        |
| G18  | zigzag-m1, zigzag-m2            | `importCells` takes the dimension list and returns the cell map. A link along a dimension outside the list is `Malformed{MalformedPackage}` before the first mint.                                                                                                         |
| G19  | zigzag-m3                       | Ranges exclude dimension cells. For a base-resident generation the range exists from the first scan of the base, and §6.9 case 1 says the walk reads through the context's arena.                                                                                          |
| G20  | zigzag-m4, zigzag-m5            | The `vagent.declarations` block hangs on the `Initializer` export, which is in `S_img`. §11.3 "Teardown" says the runner unlinks before `unload`, and §16.1 includes a registered VAgent module in the 10,000-cycle scenario.                                              |

## 5. Per-finding index

`A` is Accepted. `A*` is Accepted with a modified or refused sub-ask (§7).

| Critic    | Finding, item, disposition                                                         |
| --------- | ---------------------------------------------------------------------------------- |
| writer    | M1 G04 A; M2 G01 A; m1 G06 A; m2 G07 A\*; m3 G08 A; m4 G09 A; m5 G10 A             |
| vortex    | M1 G01 A\*; M2 G02 A; m3 G05 A; m4 G05 A; m5 G11 A; m6 G12 A; m7 G13 A             |
| codebase  | M1 G03 A\*; M2 G03 A; M3 G04 A; m1 G01 A; m2 G14 A\*; m3 G05 A; m4 G11 A           |
| architect | M1 G05 A\*; M2 G03 A\*; M3 G01 A; m1 G01 A; m2 G02 A; m3 G03 A; m4 G04 A; m5 G05 A |
| ergo      | M1 G02 A\*; m1 G15 A; m2 G16 A; m3 G13 A; m4 G17 A; m5 G11 A                       |
| zigzag    | M1 G04 A; M2 G03 A; m1 G18 A; m2 G18 A; m3 G19 A; m4 G20 A; m5 G20 A               |

## 6. The rulings as applied

### 6.1 Ruling 1: ranges and keyspace

Verified against the trail and shadow code (§2, rows 1 to 4). The scan compares `CellRef` names. A
trail entry names its cell by `saved.birthOp`, a shadow by its base ref in `shadowOrder()`, so the
tail module cell that `publish` shadowed is caught. Ranges exist from publication for every
generation, with the price in §7.10, live as long as the generation's cells, and exclude dimension
cells. §6.1, §6.4, §6.9, and §7.10 state the `instantiate` rule by pointing to one statement in
§6.9, and installer modules are case 3 there.

### 6.2 Ruling 2: timing, channel, fault kind

The fault kind is a new `FaultKind::PublishedWrite`, not `Malformed`. `Malformed` says that an
artifact or descriptor is bad, and it is decided from bytes. Here the module's bytes are well
formed, its `ModuleId` still recomputes, the next call may succeed, and the cause may be an actual
that the host passed back. `Malformed{WritesPublishedCode}` stays for `verify`'s static diagnostic,
where the module is bad. The kind costs one enumerator in PR-13 and one `WriteDetail` in the detail
variant. `close` can still fail with `InvalidHandle`, `NotInnermost`, or `InvalidState`, so it is
`[[nodiscard]]`.

### 6.3 Ruling 3: import routes

The caller supplies the dimension list (the ruling's first option), and the exporters also seed
genesis, because a store round trip needs a rank to supply and `promote` files one only when the
store's `home` and `d.dims` predate it. Both were verified (§2, rows 6 to 8). The stdlib round trip
returns every module cell because the exporters carry the arena's rank and seed the store. `finish`
imports from the arena and not through a scratch store.

### 6.4 Ruling 4: VAgent

See G04 and §11.3. Find-or-replace on `home +d.dirs`, `imageRecord`, `ownModule`, and `imageExtent`
records filed after the instantiate and the registration, a `varsRecord` read in the actor contexts,
lineage seeding in OAF-16 with PR-17, and an unlink before `unload`.

### 6.5 Ruling 5: the table lists

The macro covers all three restore blocks (`backtrack`, `abortOwnedMutationGroups`,
`abortScopedChoices`), `ChoiceSnapshotView` and its initializer, the plain terms of
`countSnapshotEntries`, and the quiescence tests. `enforceScopedChoiceBudget` builds the generated
view. Two hand lists remain, stated in PR-20: the expansion weights of `countSnapshotEntries` for
`streams_`, `iterators_`, and `activationFrames_`, and the eight-table swap of `restoreBindings`
(`V/vortex_bindings.cpp:251-281`), which serializes a chosen subset under its own limits.

### 6.6 Rulings 6 to 8

Ruling 6 is folded into ruling 2 (PR-22's position pair). Ruling 7 is in §6.4, §7.5, and §7.10.
Ruling 8: the core keeps §12 as a stub with the decision record and three hooks (append-only
ordinals, the extension id `ext.inline-templates`, and PR-16 as a conditional register entry), and
the core enums carry no `InlineTemplate` or `Slot`. §9.2 is a pointer. OAF-12b and OAF-18 stay as
one-line card rows.

## 7. Refused and modified sub-asks

| Sub-ask                                                                                       | Source       | Ruling                                                                                                                                                             |
| --------------------------------------------------------------------------------------------- | ------------ | ------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| Convert the other three bare-`Store` test sites                                               | codebase-M1  | Refused for three of four (§3, P1).                                                                                                                                |
| Record the arena-built compare once per generation at `publish`, and skip it at `instantiate` | architect-M2 | Modified (§3, P2). Skipped for a base-resident generation unless a shadow lies in `S`; kept per instance for a generation built here, as a priced decision in §18. |
| Build base ranges "once per Runtime" at the first scan                                        | vortex-M1    | Modified to once per `ContextBase`, shared. The deferral does not leave a gap: the range exists before any scan that could hit it.                                 |
| Keep `Malformed` with a message that names the cause                                          | ergo-M1      | Not taken. A new kind `PublishedWrite` replaces it for the dynamic case (§6.2 above), as the ruling allowed.                                                       |
| Use "trail scan" throughout                                                                   | writer-m2    | Modified to "write scan", which covers the shadow list as well.                                                                                                    |
| Rename "image-class" to "image code" everywhere                                               | writer-m2    | Refused as churn. The term is defined once in §6.4. The OAF-9 phrase and the scan name are fixed.                                                                  |
| Drop `ChoiceSnapshotView` and count a `ChoicePoint`-shaped view                               | architect-M1 | Not taken. The macro generates the view and its initializer, which keeps `countSnapshotEntries` unchanged for the three tables that need expansion.                |
| Move PR-17's `X/vagent/lineage.cpp:225-250` entry out of the list                             | codebase-m2  | Modified. PR-17 keeps `lineage.cpp` and says what changes there.                                                                                                   |

## 8. Proposal Register changes

| PR    | Change in revision 8                                                                                                                                                                                                                                                                                                                                                                                  |
| ----- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| PR-7  | Both exporters seed `Store::sliceGenesis` and carry the arena's dimension rank. `importCells` takes the caller's dimension list, reads a base or an arena, and returns the cell map. `importModuleFromStore` (`V/vortex_stdlib.hpp:597-600`) becomes a wrapper. `V/vortex_host.cpp:579` and `tests/xuzz/vortex_stdlib_test.cpp:755` join the files. Lineage lines leave. `finish` no longer promotes. |
| PR-13 | `FaultKind` gains `PublishedWrite`, and `WriteDetail` joins `FaultDetail` (§7.7).                                                                                                                                                                                                                                                                                                                     |
| PR-16 | Shortened to a conditional row. The detail is in the extraction document (§7).                                                                                                                                                                                                                                                                                                                        |
| PR-17 | Adds `decls.cpp:2035-2048`, `decls.hpp:64-71`, `lineage.cpp:98-125,215-240` (both promotes, vouch list from the collector), `apps/vagent/main.cpp:127-146`, and three VAgent suites. OAF-16 owns lineage seeding.                                                                                                                                                                                     |
| PR-20 | Covers the three restore blocks, the snapshot view and initializer, the plain count terms, the per-backing erase, and `isQuiescent()`. Names the two hand lists that remain. Adds the pass-wide memo and a `static_assert`. A detail paragraph below the table holds the sites.                                                                                                                       |
| PR-21 | Row unchanged. The declined-PR-21 text left the body.                                                                                                                                                                                                                                                                                                                                                 |
| PR-22 | One accessor, `trailSince(trailSize)`, over a position pair that the context reads from public getters, with names from `saved.birthOp` and `shadowOrder()`. Required (U-Q18).                                                                                                                                                                                                                        |

Cards: OAF-11 (the wrapper and the six callers), OAF-14 (exporters only, genesis seeding), OAF-16
(registration records, lineage promotes, the first-step test of the own module), OAF-12b and OAF-18
(one-line rows, detail in the extraction document).

## 9. Open questions

| ID    | Change                                                                                                                                                                                                                                                                                                                                        |
| ----- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| U-Q1  | Shortened to the decision record. The full text is in the extraction document (§10). Default outcome unchanged: opcodes 58 and 65 stay VQL-owned.                                                                                                                                                                                             |
| U-Q17 | Closed the other way: no scratch store.                                                                                                                                                                                                                                                                                                       |
| U-Q18 | Now asks for PR-21 and PR-22. The declined path is in the PR rows' fallback cells only.                                                                                                                                                                                                                                                       |
| U-Q19 | The trivial line is replaced by five checks against a measured baseline `B` (`importCells` of the same `S_img`): exact cell count, 2 times `B` for a base-resident image, walk plus 2 times `B` for a generation built here, 1.5 times the walks for the first base scan, and 25 percent for the trail copy. The owner may change the ratios. |

## 10. Length

Revision 7 was 3,659 lines (454,999 bytes). Revision 8 is **3,620 lines, 39 fewer** (441,466 bytes,
13,533 fewer), so the aim of a net shrink is met. The new extraction document is 452 lines (35,914
bytes). The moves took out §12 (205 lines), §9.2 (51), the OAF-12b and OAF-18 details (27), the
`expandTemplate` block (28), and six rejected alternatives. Revision 8 adds the text for the write
scan, the import route, the VAgent hand-off, the table lists, and the time terms, and still comes
out 39 lines shorter. I also removed these repetitions: six rejected alternatives that duplicated
body text (the role-cell views, the many-symbols-one-cell item, the dependency pointer cell, the
shim, the barrier-0 cut, and the unbounded promotion walk), the §7.5 fallback paragraph that PR-3's
row already carried, the separate history entries of revisions 2 to 7 (merged into one), and the
declined-PR-21 text. Two tables stopped growing in padded width: the register's PR-20 row moved its
site list into a paragraph below the table, and three long rows of the §16.1 matrix were split.

## 11. Gaps the round-8 critics should check

- The scan is argued from `Z/arena_manifold.cpp` and not run. Whether today's VQL, VPL, and VAgent
  suites raise `PublishedWrite` (VQL view routines are the known static case) is OAF-14's first
  step.
- The base-range walk and the `S_img` cache are specified and not built. Their cost is OAF-11's
  benchmark (U-Q19 checks 3 and 4).
- `importCells` over an arena, a base, and a store was argued against the four reads that all three
  answer. It was not compiled. The `cellMapping` return and the dimension-list caller are new.
- The VAgent hand-off was read from `apps/vagent/main.cpp`, `X/vagent`, and `V/mesh_actor.cpp` and
  not run. That the first `+d.stdlib` member is `std:memoize` rests on the order of two calls. The
  `imageRecord` of an image (a `d.image-ops` chain over the image's enumeration) and the genesis
  restore over a replaced agent are OAF-16's first steps.
- The macro's two remaining hand lists, and the `streamCursor_` and `resumeValues_` rows, were
  argued and not compiled.
- The extraction document was moved with renumbered references and not re-reviewed on its own.
