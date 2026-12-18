# Round 6 disposition: vortex-module-abi.md

Lead editor's ruling on the six round-6 critiques (`r6-writer.md`, `r6-vortex.md`, `r6-codebase.md`,
`r6-architect.md`, `r6-ergo.md`, `r6-zigzag.md`). The revised document is revision 7 of
`design/vortex-module-abi.md`, dated 2026-12-12. Paths are relative to the repo root. `X/` is
`apps/common/xanadu/`, `V/` is `X/vortex/`, `Z/` is `X/zigzag/`. Section numbers (`§`) refer to the
revised document. Register entries are `PR-n`.

Finding IDs use the severity letter and the number each critic printed inside that severity
(`architect-M1`, `vortex-m6`). Writer, codebase, architect, and zigzag restart numbering inside each
severity. Vortex prints MAJOR 1 to 3 and MINOR 4 to 8, and ergo prints MAJOR 1 to 3 and MINOR m1 to
m5. A merged item is `G<n>`. Open questions are `U-Q<k>`. Rulings 1 to 8 are the orchestrator's
rulings of this round.

## 1. Tally

| Critic    | BLOCKING |  MAJOR |  MINOR | Findings |
| --------- | -------: | -----: | -----: | -------: |
| writer    |        0 |      2 |      5 |        7 |
| vortex    |        0 |      3 |      5 |        8 |
| codebase  |        0 |      3 |      3 |        6 |
| architect |        0 |      3 |      5 |        8 |
| ergo      |        0 |      3 |      5 |        8 |
| zigzag    |        0 |      4 |      4 |        8 |
| **Total** |    **0** | **18** | **27** |   **45** |

| Disposition | Findings | Notes                                                                                   |
| ----------- | -------: | --------------------------------------------------------------------------------------- |
| Accepted    |       45 | 11 carry a refused or modified sub-ask (§7). 1 sets a number that the owner may change  |
| Deferred    |        0 | The pass line for the image (architect-M3) has a default in `U-Q19`; the finding is met |
| Refused     |        0 | No finding is wholly refused. Seven sub-asks and three premises are refused (§3, §7)    |

The 45 findings merge into 15 items. The 18 MAJOR findings fold into 10 items: the write-confinement
item `G01` (five findings), the image item `G02` (four), the VAgent item `G03` (two), and seven
single-finding items. All six verdicts were NOT CONVERGED. Every MAJOR finding was verified at its
`file:line` in the current tree (§2). None of the 18 described a defect that is not there. Two
premises behind them needed correction, and one fix text from round 5 was wrong (§3).

## 2. Verification against the current tree

Every cited `file:line` of a MAJOR finding was opened. The checks that decided a ruling:

| Claim                                                                                                    | Evidence read                                                                                                                                                                                                                                            | Result                                                                                                                   |
| -------------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------ |
| Every write to a cell older than the innermost mark is trailed, linking and value alike (vortex-M1)      | `Z/arena_manifold.cpp:1541-1545` (`setOneSide` calls `trail`), `:2194` (`setContent`), `:2215` (`setValueBits`), `:2473-2495` (`trail`), `:2662-2676` (`discard` clears only at the last mark)                                                           | Confirmed for ephemeral cells. Three writers, one funnel                                                                 |
| The same holds for base cells (vortex-M1)                                                                | `:2473-2483` (`dense >= floor.cells` returns before any entry), `:2432-2471` (`shadow` mints above the mark), `:2543-2545` (the comment and `shadowOrder_` test in `wroteOlderCellSince`)                                                                | **Not** by the trail: the write is in `shadowOrder_`. The scan reads both (§3, P2)                                       |
| Every call has its own mark, so the trail is armed under the ABI's scopes                                | `V/vortex_vm.cpp:2124-2130` (`pushChoicePointImpl` takes `core_.arena().mark()`); §7.5 rule 2                                                                                                                                                            | Confirmed. A scope's choice point and a call's sentinel each take one                                                    |
| `wroteOlderCellSince` can serve as the scan (vortex-M1 fix)                                              | `Z/arena_manifold.cpp:2540-2560` (`isShadowSlot` walks `shadowOrder_` once per trail entry)                                                                                                                                                              | Not as written: it is a boolean and is `O(entries x shadows)`. PR-22 adds an accessor                                    |
| A non-local write reaches `S` through a `Call` body, a condition, or a pipeline (zigzag-M2, codebase-M3) | `V/opcode_table.hpp:726-730` (`Call` transfers), `V/vortex_vm.cpp:2352-2364` (pipeline preflight reads `core_.inputsOf`), `V/vortex_frames.cpp:733-750` (only `InvokeFrame` and `ReturnFrame` refuse conditions), `X/vql/compile_view_steps.cpp:109-118` | Confirmed. VQL's view routines are a live case                                                                           |
| `ApplyShape`'s subject is a stream, and VQL emits it in frames (codebase-M3)                             | `V/vortex_vm.cpp:4982-4986`, `X/vql/compile_semantic_shape.cpp:123-125`                                                                                                                                                                                  | Confirmed. The static check cannot name it, so it is a documented limit and not a refusal (§7, R3)                       |
| `readExport` of `Data` or `View` hands out an alias that a frame can write through (zigzag-M3)           | `V/vortex_frames.cpp:668-675` (a cell actual becomes the parameter's `cellReferences_` entry), `V/vortex_vm.cpp:190-214,4976-4990`                                                                                                                       | Confirmed                                                                                                                |
| `promote` copies only ephemeral cells (zigzag-M1, vortex-M2)                                             | `Z/arena_manifold.cpp:3170-3177` (a base cell not held is an endpoint), `:3421-3425` (non-ephemeral maps to itself), `:3617-3622` (only ephemeral reach `out.cells`)                                                                                     | Confirmed. A base-resident template gives an empty scratch store, and `V/vortex_stdlib.cpp:3666-3675` returns `NoModule` |
| The importer would link dimension-rank cells through the remapped dimensions (codebase-M1)               | `V/vortex_stdlib.cpp:3667-3671` (order is every cell but home), `:3715-3739` (link loop), `X/store.cpp:1091-1111` (`sliceGenesis` links `home +d.dims`), `Z/arena_manifold.cpp:3765-3800`                                                                | Confirmed. `d.dims` is a rank in the store, so its cells are in `order`                                                  |
| The importer returns one cell for a library store (codebase-M1)                                          | `V/vortex_stdlib.cpp:3767-3789` (links every module cell, returns the first), `V/vortex_stdlib.hpp:597-600` ("the modules"), `V/vortex_host.cpp:578-582`                                                                                                 | Confirmed. Five test call sites and `importLibrary` call it                                                              |
| VAgent's walk reaches `home` (codebase-M2)                                                               | `X/vagent/decls.cpp:1037-1047` (`+d.holder` to a reference cell naming the agent), `:1194-1211` (`home +d.dirs → directory +d.agents → agent`)                                                                                                           | Confirmed. The export is `Unresolved` today                                                                              |
| The runner, adapter, and regenesis find the agent by the home directory (codebase-M2)                    | `X/vagent/executor.cpp:44-58,222,226-231`, `X/vagent/adapter.cpp:34-40,322-345`, `X/vagent/lineage.cpp:225-250` (`promote` of the agent every cycle)                                                                                                     | Confirmed. `X/vagent/genesis.cpp:195-200` is `clauseHost`, so the document's citation was wrong                          |
| Graft writes no kind, arity, or signature row (zigzag-M4)                                                | `X/vagent/genesis.cpp:335-358` (`unlinkRank`, a symbol, `dims.values`, `dims.symbols` only)                                                                                                                                                              | Confirmed                                                                                                                |
| `ClosureDescriptorError` has no fault, and the catch drops one (vortex-M3)                               | `V/vortex_vm.hpp:179-181`, `V/vortex_closures.cpp:800-808,837-840,862-870,1256-1272`, `V/vortex_core.hpp:270-296` (`faultOf` returns `std::optional<FaultKind>`)                                                                                         | Confirmed. My round-5 fix, `.spentBudget()` at the sites, cannot compile                                                 |
| Four cell-keyed tables are missing from the list (architect-M1)                                          | `V/vortex_vm.hpp:464-480` (`ChoicePoint` holds them), `:1031-1034`, `V/vortex_vm.cpp:480-493,531-556,2101-2121`                                                                                                                                          | Confirmed. `pruneAssemblyState` walks 14 and skips the four guard tables                                                 |
| `GroupOwnerMap` and `GroupIteratorState` hold `weak_ptr`s                                                | `V/vortex_vm.hpp:382-405`                                                                                                                                                                                                                                | Confirmed                                                                                                                |
| Installer wing routines write base-region cells (architect-M2)                                           | `V/vortex_stdlib.cpp:827-835,841-846`                                                                                                                                                                                                                    | Confirmed. The `d.cache` example at `:373-397` is not (§3, P4)                                                           |
| A Vicon `write` suspends at `VICON_HALT`, not at a stub's own `Halt` (ergo-M1)                           | `X/vicon/compiler.cpp:800-823` (the tee jumps to `plumbing().haltOp`), `:889-902` (one `resultCell` and one `VICON_HALT` per program), `:927-931`                                                                                                        | Confirmed                                                                                                                |
| `Call`'s return address is its spin successor                                                            | `V/vortex_vm.cpp:4280-4325`                                                                                                                                                                                                                              | Confirmed. The §9.1 walk can follow a `Call` to its continuation only                                                    |
| `unload` cannot cancel a running call (ergo-M3)                                                          | §6.7 (`unload` legal only with no entry open), §7.10 (a context is thread-confined)                                                                                                                                                                      | Confirmed. `CancelReason::Unload` has no path                                                                            |
| OAF-11 needs the bounded promote that OAF-14 carries (writer-M2)                                         | §14.1, the PR-7 row, the OAF-11 and OAF-14 scopes, §15 order (OAF-11 is 4th, OAF-14 11th)                                                                                                                                                                | Confirmed                                                                                                                |
| Export-time `IdentityMismatch` has no compare step, row, or test (writer-M1)                             | `IdentityMismatch` appeared at §6.1, §6.4, and the §7.7 row only                                                                                                                                                                                         | Confirmed                                                                                                                |

## 3. Premises refused or corrected on evidence

| ID  | Premise (source)                                                                                               | Evidence                                                                                                                                                                                                 | Result                                                                                                                                                       |
| --- | -------------------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| P1  | A dynamic write guard needs a check in each arena mutator; the link writes are about 19 sites (§18, zigzag-M2) | Every link write goes through `setOneSide` (`Z/arena_manifold.cpp:1541-1545`), and value and content writes through `setValueBits` and `setContent`. The writers record their own undo before they write | **Refuted.** The guard is one scan at the call's end, and §18 records the refuted premise                                                                    |
| P2  | The trail records every write to a pre-existing cell (ruling 1, vortex-M1)                                     | A base cell is shadowed above the mark, and `trail` returns for a slot at or above the floor (`:2473-2483`). The shadow is in `shadowOrder_` (`:2543-2545`)                                              | **Qualified.** The scan reads the trail and the shadow list. PR-22 adds the accessor, because `wroteOlderCellSince` is a boolean and is quadratic in shadows |
| P3  | A base-resident image-class module cannot get an image without a store-to-store copy (vortex-M2)               | `Manifold` answers `slot`, `dimensionsOf`, `handleTarget`, and `textOf` (`Z/manifold.hpp:446,491,508,537`), `ContextBase` carries the manifold and a `SpanReader` (§7.1)                                 | **Refuted.** `importCells` reads the base directly, and nothing is `Unsupported`                                                                             |
| P4  | A `d.cache` link from the base pin makes the memoized routine the same case (architect-M2)                     | `V/vortex_stdlib.cpp:373-397` mints the `flush` and `retire` ops, and `d.cache` does not occur in that file                                                                                              | **Not substantiated.** Dropped. The installer `fold` case stands on `:827-835`                                                                               |
| P5  | No VAgent code changes for this boundary (round-5 ruling, §11.3, PR-17)                                        | `X/vagent/decls.cpp:1194-1211`, `executor.cpp:226-231`, `adapter.cpp:339-345`, `lineage.cpp:225-250`                                                                                                     | **Withdrawn** (ruling 3). PR-17 lists the files                                                                                                              |

## 4. Merged items

Every item is Accepted. "Doc" is where revision 7 changes. Refused and modified sub-asks are in §7.

### 4.1 MAJOR items

| Item | Critic IDs                                              | What changed and where                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                               |
| ---- | ------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| G01  | vortex-M1, zigzag-M2, zigzag-M3, codebase-M3, writer-M1 | **§6.4 "Code and state", §6.9 step 2, §7.3, §7.7, §6.1, §18, PR-22, §16.1.** Enforcement is the trail scan at each `Commit` end, before the cut (§10.1 below). The static check is an early diagnostic, widened to `Call` and `Choice` targets, condition cells, parameter pipelines, and `Link` target operands, with `ApplyShape` and computed subjects documented as its limits. `readExport` of `Data` or `View` returns values or a copy in activation cells (§7.3). `instantiate`, the exporter, and the packager compare the recomputed id with the id row before any write or build, and a difference is `IdentityMismatch` (§6.9, the §7.7 row, a §16.1 case). §18 records the refuted premise (P1). The `home` bullet of §6.4 names VAgent's directory as the only link to `home` the walk meets today.                    |
| G02  | zigzag-M1, vortex-M2, codebase-M1, architect-M3         | **§6.9 "The import half" and "The instance image", §6.7, §7.10, PR-7, U-Q19, §18.** `importCells` is factored out of `importModuleFromStore` as a template over `Manifold` or `ArenaManifold` and an `order`. It finds dimensions as members of the source's `d.dims` rank, maps them by name, copies no `d.dims` or `d.stdlib` link, and returns the module cells as a vector, so `publish`, `importLibrary`, and the five test sites write the links. The instance image is `importCells` over `S_img` straight from the base or the arena, with no promote and no scratch store. The image has a priced term, `cells(image)`, a gate with a default pass line (`U-Q19`), and `Failed{Budget}` with `BudgetDetail{Cells}`. §18 records shadow-on-first-write, a whole-`S_copy` image, and a `promote` image, each with its ruling. |
| G03  | codebase-M2, zigzag-M4                                  | **§11.3 "The agent and its image", §6.7, §6.4 `home` bullet, PR-17, OAF-16, §16.2.** Lowering stops registering a directory. The runner reads the image's agent from the `vagent.declarations` payload root (through `imageModule`) and registers it on `home +d.dirs`, so `agentCellOf` and `directoryMembers` work unchanged. The own-module scans (`executor.cpp:226-231`, `adapter.cpp:339-345`) take the image's module cell. Regenesis is stated as the one exception to "instances are never promoted". The ABI's view of an image is its `instantiate`-time registry, and a grafted symbol is outside it, with the unverified-code rule in §6.7. The claim "no VAgent code change" is withdrawn.                                                                                                                             |
| G04  | architect-M1                                            | **§7.14 "What the code does" and rekey step, PR-20, §16.1 "Tables".** One `VORTEX_VM_CELL_TABLES` X-macro declares all 18 tables with a class and a restore flag, and generates the members (names unchanged), the `ChoicePoint` fields, the push, both restore blocks, `forEachCellKeyedTable`, and the quiescence test. `rekeyAfterReclaim` requires a quiescent VM, clears the nine transient tables, and rebuilds the nine persistent ones. §10.4 lists them.                                                                                                                                                                                                                                                                                                                                                                    |
| G05  | architect-M2                                            | **§6.4, §7.10, §7.14, PR-21, U-Q18, §16.1.** The installer exemption is argued on the worker-start gate. A context that has run an installer routine refuses `verify`, promotion, and digest of an installer module, and "never exported" is gone. PR-21 is required, and U-Q18 asks only for the owner's approval. A §16.1 case runs 10,000 installer `fold` calls with a reference actual.                                                                                                                                                                                                                                                                                                                                                                                                                                         |
| G06  | vortex-M3                                               | **§7.7, §7.8, PR-19.** `ClosureDescriptorError` gains a `fault` member of the type `faultOf` returns. The two lifetime cap stops set it, the catch at `V/vortex_closures.cpp:868-870` keeps `faultOf(error)`, and `CreateClosure` forwards it. `V/vortex_vm.hpp:179-181` joins PR-19's files, and the price says "ten typed sites and two closure-cap stops".                                                                                                                                                                                                                                                                                                                                                                                                                                                                        |
| G07  | ergo-M1                                                 | **§11.4, §9.1, §7.6, §16.2.** Every Vicon export has `YieldPoint{VICON_HALT, resultCell}`. A stub is the top-level call compiled with the program's plumbing. `verify` requires the walk to reach the yield `Halt` and no `Return`, following a `Call` to its continuation only. §16.2 tests a procedure whose body `write`s.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        |
| G08  | ergo-M2                                                 | **§6.7 "Initialize", §7.2, §16.1.** The root instance owns one image per closure member with image code, `unload` releases them in reverse order, each initializer runs once per root, and `dependencyInstance(root, ModuleId)` is a non-owning handle, `Stale` after the root's `unload`.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                           |
| G09  | ergo-M3                                                 | **§6.7 "Instance" and "Drain and unload", §7.6, §7.7, §16.1.** An open activation is defined as the interval from a `Yielded` call to its `close`. `ActivationOpen` is keyed to the image. `unload` is `OpenScope` while an entry is open, and that is its whole condition. `CancelReason::Unload` is deleted, and `Cancelled` carries no reason.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                    |
| G10  | writer-M2                                               | **§14.1, §15 (OAF-11, OAF-14), PR-7.** `followEdge`, the vouch list that the closure walk collects, and `importCells` move into OAF-11, with `finish` and the image that use them. OAF-14 keeps the three exporters' conversion, the host vouch rule, and the promotion-bound setting.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                               |

### 4.2 MINOR items

| Item | Critic IDs                                       | What changed and where                                                                                                                                                                                                                                       |
| ---- | ------------------------------------------------ | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| G01  | writer-m5, ergo-m4, ergo-m5, vortex-m7           | §7.7 `Malformed` row names the write; the fault's `message` carries the op ordinal and the test; a pipeline on a frame op is refused statically; `readExport` returns values, so ergo-m5 (a read-only convention) is moot.                                   |
| G02  | zigzag-m1, zigzag-m3, architect-m4, architect-m5 | `inspect` of an instance names its generation from the registry (no cell). The image no longer promotes, so a base-less `home` case is moot. `importCells` lives in `module_loader`. The image gate reports the trigger cost with several large images live. |
| G03  | codebase-m1                                      | The own-module scans are cited at `executor.cpp:226-231` and `adapter.cpp:339-345`, and `genesis.cpp:195-200` is no longer cited for them.                                                                                                                   |
| G04  | codebase-m3, vortex-m5, vortex-m6                | All 18 tables are listed. A payload that entries share is rewritten once per distinct pointer. §7.14 says that only a `CellReference` value is a reference and any other cell-naming value goes stale at a collection.                                       |
| G05  | zigzag-m4, writer-m2, architect-m1               | `verifyAndLink` of an installer id returns its handle with no recomputation. The §16.1 Retention scenarios read "a context that has published one module and instantiated it". U-Q18 is reworded to an approval.                                             |
| G06  | codebase-m2, vortex-m4, writer-m1                | The per-call closure caps are stated as untyped. `createCallable` joins the entries that arm a call. PR-19's price counts ten typed sites.                                                                                                                   |
| G07  | ergo-m1                                          | Every Vicon export is a `Generator`, and the `Routine` arm is gone.                                                                                                                                                                                          |
| G09  | zigzag-m2                                        | `ActivationOpen` is per instance, and the shared subroutine case is covered by that.                                                                                                                                                                         |
| G11  | writer-m3, ergo-m3                               | The §6.4 class table's column is "Kind or convention", and its rows name `Routine` or `Generator` over `FrameRoutine` and over `WingRoutine`.                                                                                                                |
| G12  | architect-m2, vortex-m8                          | `RetentionInfo` gains `trigger`, computed from `max(pinned, identityFloor())`. §7.14 says what a host carries across a recycle: values by `copyFor` and generations by `ModuleId`.                                                                           |
| G13  | architect-m3                                     | The boundary rule is stated once in §6.4 and pointed to from §6.7, §6.9, §7.14, and §11.3. The net trim goal is missed (§11).                                                                                                                                |
| G14  | ergo-m2                                          | The `read` comment in §7.2 says "a compound term or an unbound variable refuses".                                                                                                                                                                            |
| G15  | writer-m4                                        | The flat-replacement test lists `ModuleHandle`. With PR-21 required, the declined-region clause for §11.1 is moot.                                                                                                                                           |

## 5. Per-finding index

`A` is Accepted. `A*` is Accepted with a refused or modified sub-ask (§7).

| Critic    | Finding, item, disposition                                                           |
| --------- | ------------------------------------------------------------------------------------ |
| writer    | M1 G01 A; M2 G10 A; m1 G06 A; m2 G05 A; m3 G11 A; m4 G15 A; m5 G01 A                 |
| vortex    | M1 G01 A\*; M2 G02 A\*; M3 G06 A\*; m4 G06 A; m5 G04 A; m6 G04 A; m7 G01 A; m8 G12 A |
| codebase  | M1 G02 A; M2 G03 A\*; M3 G01 A\*; m1 G03 A; m2 G06 A; m3 G04 A                       |
| architect | M1 G04 A; M2 G05 A\*; M3 G02 A; m1 G05 A; m2 G12 A; m3 G13 A; m4 G02 A; m5 G02 A     |
| ergo      | M1 G07 A; M2 G08 A; M3 G09 A\*; m1 G07 A; m2 G14 A; m3 G11 A; m4 G01 A; m5 G01 A     |
| zigzag    | M1 G02 A; M2 G01 A; M3 G01 A\*; M4 G03 A\*; m1 G02 A\*; m2 G09 A; m3 G02 A; m4 G05 A |

## 6. Deferred

Nothing is deferred. Two open questions change.

| ID    | Change                                                                                                                                                                                                                                                                                                      | Doc |
| ----- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | --- |
| U-Q18 | **Reworded.** PR-21 is required, so the default is no longer an open choice. The owner approves it. If the owner declines, §7.14's declined path is the documented bound, and only a host that calls no installer routine with a reference actual and keeps no mutable state below the floor stays bounded. | §19 |
| U-Q19 | **New.** What per-instance image cost is accepted? Default: no more per cell than `finish` of the same module, measured by OAF-11 on a 10,000-cell and a 200,000-cell module. The owner may set a stricter wall-time bound once the figures exist.                                                          | §19 |

`U-Q17` now reads "one import per instance image". The other questions are unchanged.

## 7. Refused and modified sub-asks

No finding is wholly refused. Seven sub-asks are refused (R) and five are modified (M), each with
evidence.

| ID  | Sub-ask (finding)                                                                                           | Ruling    | Why                                                                                                                                                                                          |
| --- | ----------------------------------------------------------------------------------------------------------- | --------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| R1  | An image-class module is always arena-resident, and publishing one into a base is `Unsupported` (vortex-M2) | Refused   | P3. `importCells` reads the base `Manifold` with `ContextBase::reader`, so no new store-to-store copy and no new register entry is needed.                                                   |
| R2  | Refuse `ApplyShape` in a frame (codebase-M3)                                                                | Refused   | VQL emits it in frames (`X/vql/compile_semantic_shape.cpp:123-125`), so a refusal withdraws working exports. The trail scan covers it, and the limit is documented in §6.4.                  |
| R3  | The `d.cache` link makes a memoized routine the same case (architect-M2)                                    | Refused   | P4. Nothing in `V/vortex_stdlib.cpp` mentions `d.cache`.                                                                                                                                     |
| R4  | Keep `CancelReason::Unload`, fired by a cross-thread request (ergo-M3)                                      | Refused   | §7.10 makes a context thread-confined and §6.7 refuses `unload` with an entry open, so no path exists. §7.7 says so, and no text is spent on a speculative path.                             |
| R5  | `refreshExport` after a graft (zigzag-M4 option 2)                                                          | Refused   | No in-tree consumer calls a grafted symbol through the ABI, and it would write rows for code that no `verify` saw. A graft that must be callable publishes a generation. §18 records it.     |
| R6  | A per-image reference cell naming the template (zigzag-m1)                                                  | Refused   | The registry names the generation, and `inspect` answers from it. A cell would cost one cell per instance for one query.                                                                     |
| R7  | Rewrite the published ranges from `moved` after a collection (vortex-M1)                                    | Refused   | A published generation lies below `pinned` (§7.14, case 2), and a collection frees and moves nothing below the floor, so a range is never renumbered. Retiring a generation drops its range. |
| M1  | `importCells(const Manifold &, const Store &, order)` (zigzag-M1)                                           | Modified  | A template over `Manifold` or `ArenaManifold` with a `SpanReader`, because an arena-built template has no store and both types answer the same four questions.                               |
| M2  | Refuse `verify`, promotion, and digest of an installer module (architect-M2)                                | Modified  | Refused only once the context has run an installer routine. The constant ids are still recomputed on a context that has run nothing (§7.10).                                                 |
| M3  | The id compare at `instantiate` costs no extra walk (zigzag-M3)                                             | Modified  | The image walk is `S_img`, not the digest walk, so the compare is one full digest walk per `instantiate` of an image-class module. It is priced in §7.10.                                    |
| M4  | `instantiate` links the image's agent into a directory (codebase-M2)                                        | Modified  | `instantiate` is generic, and a directory is VAgent policy, so the runner registers it through `imageModule` (§11.3).                                                                        |
| M5  | `.spentBudget()` at the cap sites (my round-5 fix to vortex-M3, r5)                                         | Corrected | It cannot compile (`ExecutionResult` member, `std::expected` return). The `fault` member replaces it (G06).                                                                                  |

## 8. Proposal Register changes

Revision 6's entries `PR-1` to `PR-21` keep their numbers, and `PR-22` is new.

| Entry     | Change in revision 7                                                                                                                                                                                                                                                                                                                                                  | Raised by                                    |
| --------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | -------------------------------------------- |
| PR-7      | **Extended.** The importer is factored into `importCells` in `module_loader`: dimensions found on the `d.dims` rank, no `d.dims` or `d.stdlib` link copied, module cells returned as a vector, a base or arena as source. `followEdge` and the vouch list move to OAF-11, and OAF-14 keeps the conversions, the host vouch rule, and the bound setting.               | codebase-M1, zigzag-M1, vortex-M2, writer-M2 |
| PR-17     | **Extended.** Adds `X/vagent/decls.cpp:1194-1211` (no directory in lowering), `executor.cpp:226-231` and `adapter.cpp:339-345` (the image's module cell), `lineage.cpp:225-250` (the lineage root is the image's agent), and `apps/vagent/main.cpp` (the runner registers). "No VAgent code change" is withdrawn.                                                     | codebase-M2, zigzag-M4, codebase-m1          |
| PR-19     | **Extended.** Adds `V/vortex_vm.hpp:179-181` (`ClosureDescriptorError::fault`) and `V/vortex_closures.cpp:868-870` (the catch keeps the fault). The price reads "ten typed sites, and the two closure-cap stops".                                                                                                                                                     | vortex-M3, codebase-m2, writer-m1            |
| **PR-20** | **Rewritten again.** One X-macro declares the 18 tables, with a class and a restore flag, and generates the `VortexVM` members, `ChoicePoint` fields, push, restore blocks, the visitor, and the quiescence test. `rekeyAfterReclaim` is for a quiescent VM only: it clears nine transient tables, rebuilds nine persistent ones, and rewrites a shared payload once. | architect-M1, codebase-m3, vortex-m5         |
| **PR-21** | **Required.** The text and the mechanism (`olderLinksOwned`) are unchanged. Installer wing routines and VAgent's `home` registration both put state below the floor, so the declined path fails at the first such call. U-Q18 is an approval only.                                                                                                                    | architect-M2, ruling 5                       |
| **PR-22** | **New.** `Z/arena_manifold.{hpp,cpp}`: a const accessor `forEachWriteSince(const Mark &, fn)` over the trail since `Mark::trailSize` and the shadows since `Mark::shadowCount`. No hot-path cost. Fallback: the static diagnostic only, with the guarantee stated as lost.                                                                                            | vortex-M1, ruling 1                          |

Not register entries: `Context::dependencyInstance` and `imageModule` (new consumer and producer
declarations), `RetentionInfo::trigger`, `importCells` itself (new code in a new file, once PR-7
changes the importer it replaces), the context's published-range bookkeeping, and the Vicon export
stub (frontend code). `ClosureDescriptorError` is `V/vortex_vm.hpp`, an existing file, so it is in
PR-19.

## 9. Orchestrator rulings applied

| Ruling | Applied | Where                                                                                                                                                                                                                                                                                                  |
| -----: | ------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
|      1 | Yes     | G01. The trail was verified (§2, §10.1) and found incomplete for base cells, so PR-22 and the shadow list complete it. The static check is widened and kept as a diagnostic. `readExport` returns values. The id compare, the §6.9 step, the §7.7 row, and the §16.1 case are written. §18 records P1. |
|      2 | Yes     | G02. Direct import by `importCells` over a base or arena manifold, dimensions by `d.dims` membership, a vector return for library stores, and the priced image with a gate, a typed failure, and the §18 alternatives.                                                                                 |
|      3 | Yes     | G03. The directory moves to the runner, PR-17 lists the files, the regenesis exception is stated, and the ABI view is the `instantiate` snapshot with the unverified-code rule. I chose no `refreshExport` (R5).                                                                                       |
|      4 | Yes     | G04. One X-macro for 18 tables. `snapshotBindings` shares the quiescence test, but keeps its own copy of the persistent tables, because it serializes a chosen subset under limits.                                                                                                                    |
|      5 | Yes     | G05. Exemption on the gate, PR-21 required, "never exported" removed, a §16.1 case, and U-Q18 as an approval. I did not add the optional clearing of entry wings: it lowers the cost of a path that PR-21 now covers.                                                                                  |
|      6 | Yes     | G06.                                                                                                                                                                                                                                                                                                   |
|      7 | Yes     | G07, G08, G09.                                                                                                                                                                                                                                                                                         |
|      8 | Yes     | G10. I moved the bound into OAF-11 and did not reorder the cards.                                                                                                                                                                                                                                      |

## 10. The designs

### 10.1 Write confinement

- **Trail result.** `ArenaManifold::trail` saves the slot of any cell older than the innermost mark
  before it is written, once per cell per mark. `setOneSide` (every link write, both ends),
  `setContent`, and `setValueBits` all call it, so linking and value writes are both covered, and
  the entries survive `discard` until the last mark leaves. Every ABI call and scope runs under its
  own mark, so it is armed. It is **not** complete for a base cell: the write shadows the cell above
  the mark, where `trail` records nothing, and the shadow is in `shadowOrder_`.
- **Mechanism.** At each `Commit` end, before the cut, the context visits the entries since the
  call's mark and the shadows since `Mark::shadowCount` (PR-22) and tests each against the ranges of
  the published generations. A hit is `Failed{Malformed, WritesPublishedCode}` through `Rollback`,
  and the trail restores the slots.
- **Ranges.** An arena-built generation is the contiguous run the importer minted (it maps
  dimensions first). A base-resident one is its `S_copy` as a sorted vector from the closure walk at
  its first `instantiate`, 4 bytes a cell. Published generations lie below `pinned`, so ranges are
  never renumbered. Installer modules have none.
- **Cost.** Nothing per write. One visit per entry at a call end, each a binary search. PR-22 is the
  only change to existing code.
- **Static check.** Early and best effort. It now covers `Call` and `Choice` targets, condition
  cells, parameter pipelines, and `Link` target operands. Computed subjects and `ApplyShape` are
  documented limits.

### 10.2 Image construction

`instantiate` imports `S_img`, the closure of the image-class exports, with `importCells` straight
from the base `Manifold` and `ContextBase::reader`, or from this arena, mints `|S_img| + 1` cells,
and relinks the image's symbols onto its module cell. It first runs the digest walk and compares the
id. A multi-module library store imports through the same function, which returns every module cell
for the caller to publish.

### 10.3 VAgent

The agent cell is the `vagent.declarations` payload root. Lowering stops registering a directory,
and the runner registers the image's agent on `home +d.dirs` after reading it through `imageModule`.
The executor, adapter, and regenesis walks are unchanged, the own-module scans take the image's
module cell, and graft and learn write the image's symbol rank, outside the ABI.

### 10.4 The 18 tables

Persistent (rekeyed, nine): `opcodeMap_`, `cursorPC_`, `cellReferences_`, `memoizedOps_`,
`streams_`, `iterators_`, `streamSlots_`, `iteratorSlots_`, `groupIteratorSlots_`. Transient
(cleared at quiescence, nine): `groupIterators_`, `groupOwners_`, `activationFrames_`,
`streamCursor_`, `guardStacks_`, `pendingGuardChecks_`, `guardScopes_`, `mutationGroups_`, and the
resume pair counted once. A `ChoicePoint` restores fourteen: all but `opcodeMap_`, `memoizedOps_`,
`cursorPC_`, and the resume pair.

## 11. Length

Revision 6 was 3,452 lines. Revision 7 is **3,659 lines, 207 over** (6.0 percent), so the aim of no
net growth is missed, by more than in round 5. Revision 7 adds four mechanisms that rulings required
and that had no text: the trail scan (PR-22), a direct image import, the VAgent registration, and
the eighteen-table list. By section: §6.4 gained 44 lines, §6.9 gained 39, §11.3 gained 20, §7.14
gained 19, §7.10 gained 16, §18 gained 14, §6.7 gained 12, and §7.3 gained 7. The other 36 lines are
spread over nineteen sections.

What I cut or merged: the old static rule and the "stopping at a callee" text in §6.4; the old
importer paragraph and the separate scratch-store paragraph in §6.9; the containers bullet, the
rekey step, and the replacement steps in §7.14 (rewritten shorter); the revision-5 guard item in §18
(one rewritten item replaces two); the two `Unload` and `promote` items, which are covered where
they apply; and the repeated boundary statements in §6.7 and §11.3. I did not cut the evidence for
an earlier ruling. The largest remaining block with no ruling behind it is §12 (about 200 lines for
a conditional card that fails its gate). Moving it out needs a new file, which this round could not
create.

## 12. Gaps the round-7 critics should check

- The trail scan is argued from `Z/arena_manifold.cpp` and not run. Whether today's VQL, VPL, and
  VAgent suites trip `WritesPublishedCode` (VQL view routines are the known case) is OAF-14's first
  step.
- `importCells` over an `ArenaManifold` source copies each cell by value before it mints. It was not
  built, and its cost per image is the OAF-11 benchmark (U-Q19).
- The `S_img` walk and the symbol-rank relink are specified from §6.4 and the importer, and not run.
  Whether an image-class export can reach shared code that must not be copied is untested.
- The VAgent runner (`apps/vagent/main.cpp`, `V/mesh_actor.cpp`) was not read, and the regenesis
  restore over an image is OAF-16's first step. Which cells `regenesisCycle` reaches from the agent
  was not traced.
- `VORTEX_VM_CELL_TABLES` changes the declaration of `VortexVM`'s members and the two restore
  blocks. The member order, the quiescence test shared with `snapshotBindings`, and the VQL engine's
  state at `reclaim` were argued and not compiled.
- The Vicon stub is specified from `Compiler::emitCall` and `Call`'s spin successor. No compiler
  emits it yet.
- The conformance rows of §16.1 are specified, not run.
