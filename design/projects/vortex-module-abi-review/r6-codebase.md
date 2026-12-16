# Round 6 critique: Codebase Expert (vortex-module-abi.md)

Paths below are relative to the repo root. Source paths under `apps/common/xanadu/` are abbreviated
`X/` (so `X/vortex/vortex_vm.cpp` is `apps/common/xanadu/vortex/vortex_vm.cpp`), `V/` is
`X/vortex/`, and `Z/` is `X/zigzag/`. Document line numbers refer to revision 6 of
`design/vortex-module-abi.md` as it stands in the working tree. `HEAD` is `18b601d9`; `git status`
shows only the design document and the review directory as changed, so the r5 `file:line` citations
still hold. Nothing was built or run. Where I say "counted", I ran `grep` on the current tree.

This is a focused round: BLOCKING and MAJOR findings only, plus at most five MINOR bullets.

Tally: 0 BLOCKING, 3 MAJOR, 3 MINOR.

## Status of previous BLOCKING/MAJOR findings

- R5.M1 (the one importer publishes, forks dimensions, drops the module): PARTLY. Revision 6 takes
  the three repairs I proposed (map dimensions through `VortexCore::mintDimension`, no `d.stdlib`
  link, `Store::sliceGenesis` seed) and extends PR-7's range to `V/vortex_stdlib.cpp:3553-3791`.
  Each citation holds (`V/vortex_core.cpp:131-143`, `X/store.hpp:484`,
  `X/store.cpp:143-145,299-305`). But the importer's other loops still run over the cells the new
  mapping touches, and the single return value does not fit the library stores the same function
  reads. See MAJOR 1.
- R5.M2 (VAgent `var.slot` state in cells the walk reaches): PARTLY. Moving `var.slot` holders into
  an instance image removes the digest and emptying problems I raised: the holder is hashed with its
  initializer (`X/vagent/decls.cpp:1925-1957`), and `storeVar` and `storeVarRef` write whatever
  agent cell they are handed (`X/vagent/executor.cpp:588-625`). The new claim "No VAgent code
  changes for this boundary" (line 2591, PR-17) does not hold, because the agent cell is not
  reachable from the module the way the design assumes. See MAJOR 2.
- R5 MINOR 1 (journal site count and the blanking rule): RESOLVED by deletion. The journal,
  `releaseResults`, and the "write that key's cell empty" rule are gone, and §7.14 "Call ends" is
  exact for a truncating end (`pruneAssemblyState`, `V/vortex_vm.cpp:531-556`).
- R5 MINOR 2 (above-`dense` keys after a `Commit` end): RESOLVED. `forgetCells` removes what
  `ReturnFrame` leaves (`V/vortex_frames.cpp:904-916` against the erase loop `:941-950`), and
  `rekeyAfterReclaim` drops entries that name dead cells. The rule "a cell survives in place only if
  it is below `cellsAfter` and is neither a key nor a value of `moved`" is sound: survivors are
  compacted, so any number below `cellsAfter` that is not an unmoved survivor is a value of `moved`
  (`Z/arena_manifold.cpp:3000-3016,3036`).
- R5 MINOR 3 (PR-19's `faultOf` count): RESOLVED. Counted 17 in `V/vortex_vm.cpp` (14 `.fault =`, 3
  `Refusal{}`) plus `V/vortex_contracts.cpp:191` and `V/vortex_resume.cpp:104`, which is the 19 the
  entry now says. The three `if (faultOf(error)) throw;` tests (`V/vortex_closures.cpp:866`,
  `V/vortex_frames.cpp:231,275`) still compile if `faultOf` returns an optional of the pair. The six
  `maxCyclesMessage` stops are counted correctly.
- R5 MINOR 4 (nullable VM in the shared `V/reclaim_roots`): RESOLVED in §7.14 step 2 (capture VM
  plus an optional table VM; `X/vql/vql_engine.hpp:354`, `X/vql/reclaim.cpp:164-168`).
- R5 MINOR 5 (PR-18's moved declarations): RESOLVED. `kLogicMaxFrameDepth`,
  `kLogicMaxLocalsPerFrame`, `kLogicMaxDescriptorRecords` (`V/logic_compile_core.cpp:44-56`) and
  `kCyclicText` (`:310`) are named, and `FrameLimitScope` reads the first three
  (`V/logic_compile_core.cpp:277-308`).
- Rounds 1 to 4: no regression found in the claims I re-read (§6.4 anchor and `M` boundary, the
  `followEdge` guard, the reclaim floor, `Usage` sampling).

## Claims checked against the tree

| Claim in revision 6                                                                              | Result                                                                                                                                                                                                                                                                                                                                       |
| ------------------------------------------------------------------------------------------------ | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `InvokeFrame` mints backing cells and `inputsOf`/`outputsOf` redirect to them                    | Holds (`V/vortex_frames.cpp:430-453,618-625`). `runtimeSlot` redirects a slot only when it is a key of the innermost frame's `localBacking`, so the rule "output-wing target must be a local" is the right test for ops that go through the VM's `outputsOf`.                                                                                |
| A `Halt` under an active frame is refused, so a frame cannot host an image entry                 | Holds (`V/vortex_vm.cpp:5731`, "Halt reached with an active activation frame").                                                                                                                                                                                                                                                              |
| `Linked` reads its wings from `core_`, so frame redirection misses it                            | Holds (`V/vortex_vm.cpp:3750-3751`; `New` and `Clone` use the VM's `inputsOf` and `outputsOf`, `:4101-4102,4210-4212`). `Linked` also relinks its head, so refusing it in a frame is right. It is not the only bypass: see MAJOR 3.                                                                                                          |
| `WritesPublishedCode` is derivable from `OpcodeInfo` (`outputPublication`, `sourceMutatingFrom`) | Partly. The nine `sourceMutatingFrom` rows are `Link` 4, `Break` 3, `New` 3, `Value` 4, `Splice` 4, `Clone` 1, `VqlMaskLinks` 0, `FieldSet` 3, `ApplyShape` 0 (`V/opcode_table.hpp:623,637,654,673,686,697,1227,1311,1505`). "First input" is the subject for seven of them. `ApplyShape` is not (`V/vortex_vm.cpp:4982-4986`). See MAJOR 3. |
| `VortexCore::mintDimension` re-finds                                                             | Holds and is public (`V/vortex_core.hpp:582`; `V/vortex_core.cpp:131-143`: `baseDimensionNamed`, then `findDimension` on the `d.dims` rank, then mint).                                                                                                                                                                                      |
| The importer links modules onto `d.stdlib` and forks dimensions                                  | Holds (`V/vortex_stdlib.cpp:3694` `makeCell`; `:3767-3790` tail link; home skipped at `:3618-3621,3668`).                                                                                                                                                                                                                                    |
| A scratch `Store` needs no path, and an unseeded one files the first cell as home                | Holds (`X/store.cpp:143-145`; `:299-305`). `tests/xuzz/cell_text_h5_test.cpp:152-153` says so, and `exportStandardLibraryToStore` into a bare `Store` (`tests/xuzz/vortex_stdlib_test.cpp:720-728`) has the defect.                                                                                                                          |
| `Store::sliceGenesis(parent, name)` seeds home and `d.dims`                                      | Holds (`X/store.cpp:1091-1111`). The `d.dims` cell is the store's second cell and sits on the `d.dims` rank, which matters for MAJOR 1.                                                                                                                                                                                                      |
| `reclaim` refuses below-floor links and marks only from `roots`                                  | Holds (`Z/arena_manifold.cpp:2947-2967`, `:2972-2976`). PR-21's `olderLinksOwned` fits: `reach` and `work` are declared before the refusal loop, and the copy loop renumbers `valueBits`, `pos`, `neg`, and `dim` of every holder, below the floor included (`:3038-3048`). It adds no scan. VQL, which passes no option, is unchanged.      |
| The VM keeps fourteen cell-keyed containers, and `ChoicePoint` restores ten of them              | The count is right for what `pruneAssemblyState` walks (`V/vortex_vm.cpp:531-556`, `V/vortex_resume.cpp:198-211`), but the list is not all the cell-keyed state. See MINOR 3.                                                                                                                                                                |
| Closure caps are lifetime counters and `beginProgram()` resets them                              | Holds (`V/vortex_vm.hpp:208-220,660-683`: `closureSpend`, `restoreClosureSpend`, `beginProgram`, `setClosureLimits`, `closureLimits`; `V/held_closure.cpp:103-110`; the only other caller is `X/vql/execution.cpp:471`).                                                                                                                     |
| PR-18, PR-19 file ranges                                                                         | Hold, with the closure-cap typing gap in MINOR 2.                                                                                                                                                                                                                                                                                            |
| `VQLEngine::reclaim` sequence and `pinEverything`                                                | Holds (`X/vql/reclaim.cpp:41-44,139-341`). It calls `pruneAssemblyState()` only when closures were held (`:262-264`) and never rekeys, so the shared function adds `rekeyAfterReclaim` to VQL as the document says.                                                                                                                          |

## BLOCKING

None.

## MAJOR

### 1. (§6.9 "The import half", PR-7, line 751) The remapped importer still copies dimension-rank links

Full title: After PR-7 maps dimension cells to the context's own, the importer's link loop still
writes the store's `d.dims` and `d.stdlib` links through them, and its single-cell return cannot
carry the multi-module stores it also reads.

**Problem:** §6.9 says that after PR-7 the importer "maps each cell that a carried link names as its
dimension to `VortexCore::mintDimension(text)` ... writes no `d.stdlib` link and returns the module
cell", and that `finish` seeds its scratch store with `sliceGenesis`. That fixes the three defects
of r5, and it opens three more, because the rest of the function is unchanged.

First, the seeded store holds the dimension cells as a rank. `sliceGenesis` mints `home` and the
`d.dims` cell and links `home +d.dims -> d.dims` (`X/store.cpp:1091-1111`). `promote` then files
every dimension it carried at that rank's tail with `Store::setLink`
(`Z/arena_manifold.cpp:3765-3800`: "filed at the destination's rank tail, as `Store::makeDimension`
does", when the store's `d.dims` and home predate the promotion). The importer builds `order` from
every store cell except home (`V/vortex_stdlib.cpp:3668`), so the genesis `d.dims` cell and every
filed dimension cell are in `order`. Its link loop (`:3715-3739`) writes each cell's links through
`mapped(link.dim)`, and the only exclusion is a link whose end is the source home. After PR-7,
`mapped` sends a dimension cell to the context's own dimension cell, so the loop runs
`link(<context's d.symbols>, <context's d.dims>, POS, <context's d.module.id>)` and so on, in the
scratch store's order. The context's own `d.dims` rank is a chain that `VortexCore` built in minting
order (`V/vortex_core.cpp:22-33`: `link(lastDimCell, dimsDim, POS, dimCell)`), and every cell has
one neighbour per direction, so each copied link evicts a real neighbour. The result is a context
whose `dimensions()` enumeration and `findDimension` lose dimensions. The sentence in §6.9 does not
say that a mapped cell is neither minted nor linked, and the tests would not notice: they check
`modules()`, `has_value()`, and reference numbers (`tests/xuzz/cell_text_h5_test.cpp:164-166`,
`tests/xuzz/vortex_stdlib_test.cpp:728`, `tests/xuzz/vortex_host_test.cpp:469-475`).

Second, "each cell that a carried link names as its dimension" is the wrong identification. A
dimension reaches a module as an operand too: `OpcodeInfo::dimensionOperands` slots are reference
cells that name the dimension cell, and a dimension used only that way has no carried link on it
(`V/opcode_table.hpp:313-323`). The handle loop (`V/vortex_stdlib.cpp:3707-3713`) would find that
cell in `cellMapping` as a fresh mint and re-aim the operand to the fork. The store already tells
dimensions apart: they are the cells on its `d.dims` rank, which is where `promote` files them.

Third, the importer reads library stores, not only single-module packages. It is documented to
import "the modules of `srcStore`" (`V/vortex_stdlib.hpp:597-600`), `exportStandardLibraryToStore`
writes about 18 modules into one store (`tests/xuzz/vortex_stdlib_test.cpp:720-728`), and today's
loop links every module cell it recognises (`V/vortex_stdlib.cpp:3767-3789`) and returns only the
first. After PR-7 the function "returns the module cell", so
`VortexHost::importLibrary(const Store &)` (`V/vortex_host.cpp:578-582`) cannot publish the other
17\. Those stores also hold their modules on a `d.stdlib` rank, and the link loop would copy those
edges through a `d.stdlib` that is now the context's own rank. That is a publication by link copy,
before `publish`, which §6.7 forbids.

**Evidence:** `V/vortex_stdlib.cpp:3601-3791` (loops at `:3667-3671`, `:3690-3713`, `:3715-3739`,
`:3767-3789`); `X/store.cpp:1091-1111`; `Z/arena_manifold.cpp:3765-3800`; `V/vortex_core.cpp:22-33`;
`V/opcode_table.hpp:313-323`; `V/vortex_stdlib.hpp:597-600`; `V/vortex_host.cpp:578-582`;
`design/vortex-module-abi.md:751-775` and the PR-7 row.

**Fix:** Replace the middle of the "import half" paragraph with:

> The importer is changed in PR-7 in four ways. It finds the dimension cells as the members of the
> store's `d.dims` rank, maps each to `VortexCore::mintDimension(text)`, mints no cell for it, and
> copies none of its links, so the context's own `d.dims` rank is untouched. It copies no link on
> `d.dims` or `d.stdlib` from any cell, and so it never publishes. It returns the module cells it
> imported, as `std::vector<CellRef>` in the store's rank order, and a package has one. `publish`
> writes the one publishing link per module (§6.7), and `VortexHost::importLibrary` and the five
> test call sites write theirs from that list. `finish` seeds its scratch store with
> `Store::sliceGenesis` and passes the genesis version as `promote`'s parent.

Add to §16.1 "Serialization": after `finish` and after an image import, `dimensions()` is the same
sequence as before and `dimensionNamed` returns the same cells; a stdlib export-and-import round
trip returns every module cell and leaves `d.stdlib` unchanged until the caller links them.

### 2. (§6.4 line 466, §11.3 line 2591, PR-17) A VAgent module's walk reaches `home`, and the runner cannot find an image's agent

Full title: VAgent's `+d.holder` references pull the agent cell, its directory, and `home` into the
digest set, so VAgent export is `Unresolved` today, and "no VAgent code changes" does not hold.

**Problem:** §6.4 states that a link edge to `home` is `Unresolved` because "no cell of the walk
links to it today" (line 467). That is false for VAgent. The lowering of an `agent` declaration
mints the agent cell under a directory that it links onto `home`:
`home +d.dirs -> directory +d.agents -> agent` (`X/vagent/decls.cpp:1194-1211`). The walk reaches
that chain from the exports. Every symbol declared inside an agent gets a `+d.holder` link to a
reference cell that names the agent cell (`decls.cpp:1043-1047`, called for every non-predicate
declaration at `:1305`, and at `:1796,1890`). §6.4 follows every link edge except `d.stdlib` and
`d.dims`, and a reference cell adds the pseudo-edge `ref`, so the walk goes symbol, `+d.holder`,
reference cell, agent, `-d.agents` to the directory, and `-d.dirs` to `home` (or to a previous
program's directory). The edge to `home` makes the whole export `Unresolved`. The agent's state is
in the same set: the vars records and their `var.slot` holders hang off the agent cell
(`decls.cpp:1216,1928`), so `$turn`, the outbox, and every `var` are cells of `S`.

The consequence for §11.3 is that the image is not the thing the VAgent runtime runs. The importer
drops every link to the source home (`V/vortex_stdlib.cpp:3715-3739`), so an image's agent cell has
no directory on `home +d.dirs`. The executor finds the agent by walking that directory, and says
that it does so "never cached, so the read survives re-genesis" (`X/vagent/executor.cpp:44-58,222`);
without it `binds.agentCell` is `noCell` and the turn fails (`executor.cpp:253`). The adapter picks
`self` from the same directory (`X/vagent/adapter.cpp:322-345`), and `regenesisCycle` promotes the
agent from the arena every cycle, with state-side commit policies, to keep `var` values across turns
(`X/vagent/lineage.cpp:225-250`). So VAgent instance state is promoted today, which §6.7's "Instance
state ... is never `promote()`d" contradicts for this frontend. §11.3 says "No VAgent code changes
for this boundary: the runner is handed the image's agent cell", and PR-17 repeats that for
`var.slot`. Handing the runner a cell needs `agentCellOf` (`executor.cpp:49-58`), the adapter, the
lineage root, and the lowering at `decls.cpp:1194-1211` to change. They are frontend callers and
need no register entry, but the document must list them, or OAF-16 is sized for a smaller card.

**Evidence:** `X/vagent/decls.cpp:1037-1047,1194-1211,1216,1305,1925-1957`;
`X/vagent/executor.cpp:44-58,222-231,253,588-625`; `X/vagent/adapter.cpp:322-345`;
`X/vagent/lineage.cpp:225-250`; `V/vortex_stdlib.cpp:3715-3739`;
`design/vortex-module-abi.md:466-467,2584-2593,3043,3168` and the PR-17 row.

**Fix:** Replace "No VAgent code changes for this boundary: the runner is handed the image's agent
cell (OAF-16)." in §11.3 with:

> The agent cell is part of the module: it is the root of the `vagent.declarations` payload block,
> and its state records are the initial state that the template hashes. Today's lowering also hangs
> it under a directory on `home +d.dirs`, which makes the walk reach `home`
> (`X/vagent/decls.cpp:1194-1211`), so OAF-16 moves that registration out of lowering. `instantiate`
> links the image's agent into a directory of the context, so `agentCellOf`
> (`X/vagent/executor.cpp:49-58`) and `directoryMembers` (`X/vagent/adapter.cpp:34-40`) find it
> unchanged. The own-module scans at `executor.cpp:226-231` and `adapter.cpp:339-345` take the
> image's module cell. `regenesisCycle` roots at the image's agent cell
> (`X/vagent/lineage.cpp:236`), so VAgent state is persisted by its lineage store and not by a
> module package. This is an exception to §6.7's "instances are never promoted" that VAgent already
> makes.

Correct line 467 to "VAgent's directory links to it (`decls.cpp:1207-1210`), so OAF-16 moves that
link out of lowering", add `X/vagent/adapter.cpp:322-345` to OAF-16's file list, and add a §16.1
"Serialization" case that exports a one-agent VAgent module and computes its `ModuleId` without
`Unresolved`.

### 3. (§6.4 "Code and state", line 502) The frame's op set omits condition and pipeline ops, and "first input" is wrong for `ApplyShape`

Full title: The static `WritesPublishedCode` rule walks spin and control-target edges only, so it
misses pre/postcondition ops and parameter-pipeline stages, and it treats the first input of every
`sourceMutatingFrom` row as the subject.

**Problem:** §6.4 says "A frame's ops are those reached from its entry by spin and control-target
edges, stopping at a callee", and applies the output and subject rules to them. Three kinds of op
run inside a frame without being on those edges.

- **Conditions.** The VM runs an op's preconditions and postconditions, and it accepts
  source-mutating ones: `hasMutatingCondition` asks `sourceMutatingPrimitive` of each clause
  (`V/vortex_vm.cpp:4963-4976`) and refuses them only while guard state is active. The clauses come
  from `VortexCore::preconditionsOf` and `postconditionsOf` (`V/vortex_core.hpp:645`), which are
  cells on a contract dimension and not spin or control-target neighbours. Only `InvokeFrame` and
  `ReturnFrame` refuse conditions (`V/vortex_frames.cpp:735-750`).
- **Parameter pipelines.** A pipeline stage is an op chain on a wing slot, run by the VM and checked
  for source mutation (`pipelineSourceMutation`, `V/vortex_vm.cpp:44-49,2357-2362,2458`). The stage
  reads its wings through `core_.inputsOf` (`:2357,2458`), the same bypass that makes `Linked`
  unredirectable.
- **`ApplyShape`.** The text says the subject is "the first input of a `sourceMutatingFrom` op". For
  `ApplyShape` (`sourceMutatingFrom = 0`, `V/opcode_table.hpp:1505`) the VM says the opposite: "its
  subjects are a stream, which names no one cell here, but it writes whatever it is given"
  (`V/vortex_vm.cpp:4982-4986`). The static rule cannot prove locality for it, and VQL emits it
  (`X/vql/compile_semantic_shape.cpp:125`).

An implementer who follows §6.4 builds a `verify` that accepts a frame whose condition clause runs a
`Value` on a cell of `S`, and the first sign is `IdentityMismatch` at a later export.

**Evidence:** `V/vortex_vm.cpp:44-49,2357-2362,2458,4963-4986`; `V/vortex_core.hpp:645`;
`V/vortex_frames.cpp:735-750`; `V/opcode_table.hpp:1505`; `X/vql/compile_semantic_shape.cpp:125`;
`design/vortex-module-abi.md:502-512`.

**Fix:** Replace the sentence "A frame's ops are those reached from its entry by spin and
control-target edges, stopping at a callee." with:

> A frame's ops are those reached from its entry by spin and control-target edges, stopping at a
> callee, together with the precondition and postcondition cells of each (`preconditionsOf`,
> `postconditionsOf`), and each is checked by the same rules. A parameter pipeline on a wing slot of
> a frame op is `Malformed{WritesPublishedCode}`, because a stage reads its wings through
> `core_.inputsOf` and bypasses the redirection as `Linked` does. `ApplyShape` in a frame is refused
> for the same reason as a run-time reference: its subjects are a stream, which the descriptor does
> not name.

Add the three cases to the §16.1 "Serialization" `WritesPublishedCode` list, and have OAF-14's first
step report how many of the existing VQL export suites use a condition, a pipeline, or `ApplyShape`
inside a frame.

## MINOR

1. **The own-module scan is cited at the wrong file (§11.3 "Hand-written projection", PR-17).**
   `X/vagent/genesis.cpp:195-200` is `clauseHost`, which reads a patch's `d.target-module`. The
   "first `+d.stdlib` member is the agent's own module" scans are at `X/vagent/executor.cpp:226-231`
   and `X/vagent/adapter.cpp:339-345`. The second is not in PR-17 or OAF-16's list.
1. **PR-19's closure-cap typing needs a kind on `ClosureDescriptorError` (PR-19, §7.8).** The three
   sites `V/vortex_closures.cpp:807,838-840,1261` cannot become `Budget` as listed. The first two
   return `std::unexpected(closureError(message))` from `makeClosureValue`, and `:1261` forwards the
   message of every error that function returns, caps and descriptor faults alike. The type holds
   only a message (`V/vortex_vm.hpp:179-181`), and PR-19 does not list `V/vortex_vm.hpp`. Give it a
   `bool spentBudget` or a `FaultKind` and list the header. The per-call caps `maxCapturedRefs`,
   `maxValueRecords`, `maxEnvironmentRecords`, and `maxMetadataBytes` (`:811-833,846-849`) stay
   untyped, so say that §7.8's ledger types only the two lifetime counters.
1. **The fourteen containers are not every cell-keyed VM table (§7.14).** `guardStacks_`,
   `pendingGuardChecks_`, `guardScopes_`, and `mutationGroups_` are keyed by cursor cell, and a
   `ChoicePoint` snapshots them (`V/vortex_vm.hpp:474-477,1031-1034`). They need no rekey if every
   cursor of a context is in the base region and `Halt` refuses an active guard
   (`V/vortex_vm.cpp:5731-5740`), and a mutation group's participant tokens are cells. Say that, so
   the count reads as "the tables a call end or a collection must repair" and a later reader does
   not add them.

VERDICT: NOT CONVERGED
