# Round 3 critique: Codebase Expert (vortex-module-abi.md)

Paths below are relative to the repo root. Source paths under `apps/common/xanadu/` are abbreviated
`X/` (so `X/vortex/vortex_core.hpp` is `apps/common/xanadu/vortex/vortex_core.hpp`), `V/` is
`X/vortex/`, and `Z/` is `X/zigzag/`. Document line numbers refer to revision 3 of
`design/vortex-module-abi.md` as it stands in the working tree. Claims were read against the current
tree (post-merge); nothing was built or run. Where I say "counted", I ran `grep` or a short script
over `V/opcode_table.hpp`.

Tally: 0 BLOCKING, 4 MAJOR, 5 MINOR.

## Status of previous BLOCKING/MAJOR findings

- R2.B1 (promotion walk unbounded): RESOLVED. §6.4 defines `S` by one typed-reference walk, §6.9
  adds `PromotionBudget::followEdge`, and PR-7 names `Z/arena_manifold.{hpp,cpp}`, the price, and a
  direct-build fallback. I re-read the walk: it discovers `pos` and `neg` of every dimension but
  `d.dims` and stops only at `maxOps`, an unheld base cell, or a proxy
  (`Z/arena_manifold.cpp:3169-3210`), so a predicate consulted before `discover(edge.pos/neg)` does
  bound it. Appending a field to `PromotionBudget` is safe: every caller uses designated
  initializers (`V/vortex_stdlib.cpp:3566,3588`, `V/vortex_host.cpp:710-713`). The residual defect
  in the digest record is new MAJOR 1.
- R2.M2 (clone-view enumerations): RESOLVED. §6.2 and §6.3 use one Int64 ordinal scalar per record.
  The three reasons §6.3 gives for rejecting clone views hold: `cloneMaster` is `rankEnd(..., NEG)`
  (`Z/arena_manifold.cpp:1803-1806`), promotion maps only the source `home` and re-found dimensions
  (`:3228-3230`, `:3351-3380`), and roles are per-context (`V/vortex_core.cpp:43-120`).
- R2.M3 (`verifyAndLink` and `publish` have no context): RESOLVED. §7.2 puts them on `Context`;
  `retire` returns `Result<ModuleSetHandle>`. One package in two contexts is a conformance row.
- R2.M4 (`Fault` needs headers the consumer header may not include): RESOLVED. The two enums sit
  together at `V/vortex_core.hpp:247-266` with no dependency but `<cstdint>`; `Refusal`, `faultOf`
  (needs `BudgetExhausted`), and `ExecutionResult` stay in `vortex_core.hpp`, so the split is
  exactly what §7.1 says. I grepped every `FaultKind` user (`vortex_vm.cpp`, `vortex_resume.cpp`,
  four tests): none switches over the enum, so growing it in place cannot break an exhaustive
  switch.
- R2.M5 ("no arena change is needed" is false): RESOLVED for the limits. §7.8 and PR-19 are
  accurate: `scratchLimit_` and `scratch_` are private, `setExecutionLimits` always engages
  `scratchLimit_`, and the only cell-ceiling setter is `setAllocationLimitForTesting`
  (`Z/arena_manifold.hpp:707-742,1285,1417`). The companion claim that `Usage` needs no counter is
  new MAJOR 3.
- R2.M6 (P4 omits every context-creating site): PARTLY. §7.9 and PR-4 now list every production
  creator, and I confirmed each (`V/vortex_host.cpp:150`, `V/mesh_actor.cpp:190,323`,
  `V/mesh_evaluator.cpp:883`, `V/spool_mesh.cpp:113`, `V/or_parallel.cpp:412`,
  `X/vagent/lineage.cpp:257`, `X/quoted_structure.cpp:358`, `apps/vagent/main.cpp:135`,
  `apps/vquery/main.cpp:431,717`, `apps/vqueryc/main.cpp:120`). The install mechanism and the test
  count are wrong; see new MAJOR 4.
- R2.M7 (`programRef` on the job path): RESOLVED. §6.10 and PR-6 match
  `V/mesh_host.cpp:32-43,377-384`, `V/mesh_jobs.hpp:18-25`, `apps/vagent/main.cpp:249`, and the
  4096-byte bound (`X/identity/actor_wire.cpp:78`).
- R2.M8 (`IsAbsent` in the template): RESOLVED. The template no longer uses it. I recounted the
  listing: 26 instructions, 14, 19, and 22 steps with the box, 19 for a refused operand, and 27
  instruction cells plus 18 slots, 5 constants, and 1 result cell, which is 51. The artifact count
  is right because `VortexInstruction::cell` indexes `VortexProgram::cells`, so instruction cells
  count against the 512-cell cap (`V/mesh_evaluator.hpp:51-67`, `.cpp:151-154`). The §9.2 predicate
  is also complete; see the audit below.

Round-2 MINOR findings (all RESOLVED, checked): m1 `Freshness` now reports three outcomes (the enum
has five, `Z/arena_manifold.hpp:1096-1103`); m2 no digest/`sha256` equality is claimed; m3 the step
counts are recounted; m4 `PredicateKey` is reused and moved (PR-18, `V/logic_compile.hpp:65-76`); m5
the register is `PR-n`; m6 `Makefile` is in PR-8 (`Makefile:1054-1057`, 52 test files include
`vortex_host.hpp`); m7 §9.2 no longer reads `impure`; m8 the rollback loop and
`ScopedChoiceLimits::maxDepth` (`V/vortex_vm.hpp:309-312`) are right.

## Proposal Register audit (PR-1 to PR-19)

| Entry                          | Verdict                                             | Note                                                                                                                                                                                           |
| ------------------------------ | --------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| PR-1, PR-5, PR-9, PR-11, PR-17 | Unchanged, no new defect                            | Not re-audited beyond the cites below.                                                                                                                                                         |
| PR-2                           | Accurate                                            | All seven `impure` rows (`Link`, `Break`, `New`, `Value`, `Splice`, `FieldSet`, `ApplyShape`) also carry `sourceMutatingFrom`; counted with a script.                                          |
| PR-3                           | Accurate                                            | The floor clamps one line of `VortexVM::cut` (`V/vortex_vm.cpp:2197`). `goalBoundedFirst` calls `cut(base)` with `base` at or above any floor the context set, so it is unchanged.             |
| PR-4                           | Incomplete                                          | New MAJOR 4.                                                                                                                                                                                   |
| PR-6                           | Accurate                                            | `Frontend` lives in `V/mesh_jobs.hpp` and `V/mesh_host.cpp` dispatches on it. `SyntaxLimits::tokens` is both the parser and artifact cap (`V/mesh_evaluator.hpp:26-30`).                       |
| PR-7                           | Accurate, one gap                                   | New MAJOR 1. The type should be a borrowed `function_ref`, as `commitShadowed` is (`Z/arena_manifold.hpp:388-408`); the document does not say.                                                 |
| PR-8, PR-10                    | Accurate                                            | 120 `exportSymbol` sites, two compiler callers, one test file; five host call sites at `V/vortex_host.cpp:158,164,508,509,622`; 144 test lines by my regex (the document says 147).            |
| PR-12                          | Count off by one                                    | MINOR 2.                                                                                                                                                                                       |
| PR-13                          | Header split accurate, goal-driver part unjustified | MINOR 1.                                                                                                                                                                                       |
| PR-14                          | Accurate                                            | `ProviderScope` (`V/vortex_vm.cpp:1489-1496`) and `relationProviderActive_` (`V/vortex_vm.hpp:1044`) exist. A counter for `Usage` belongs here (MAJOR 3).                                      |
| PR-15                          | Accurate                                            | Fourteen keys; every inherited default checked (`V/vortex_vm.hpp:141-144`, `V/mesh_value.hpp:25-29`, `V/shape_limits.hpp:59`, `X/system_docs.hpp:281-282`, `V/vortex_stdlib.cpp:810,829,847`). |
| PR-16                          | Accurate                                            | Counts above. The legality predicate over `V/opcode_table.hpp` holds (audit below).                                                                                                            |
| PR-18                          | Accurate                                            | `PredicateKey` and `PredicateKeyHash` both live at `V/logic_compile.hpp:65-76`.                                                                                                                |
| PR-19                          | Accurate, fallback weak                             | MINOR 4.                                                                                                                                                                                       |
| (missing)                      | Two missing entries                                 | MAJOR 2 (a VM table-scrub operation) and MAJOR 3 (a `run` step count).                                                                                                                         |

Legality predicate audit. I counted the 111 rows of `V/opcode_table.hpp`: 64 are `meshRunnable`, 51
of those pass "Plain, no `stream`, no `readsHostState`, no `sourceMutatingFrom`". Of the 51, the
exclusion list removes `Return`, `Halt`, `Fail`, and `Cut`; the control-target rule removes `Call`,
`Choice`, `BranchFalseCell`, `RunCall`, and `RunResume` (all have a `controlTarget` and none is
`Jump` or `Branch`). Nothing that shares the caller's cursor, return chain, or choice stack is left
over. The rule is complete for today's table.

## BLOCKING

None.

## MAJOR

### 1. (§6.4 line 422, §6.1 line 288) The closure walk never says what the module cell is

Full title: `S` is defined from the export roots, but the first symbol's `d.symbols` back-edge lands
on the module cell, so the digest either faults `Unresolved` or hashes the fields §6.1 excludes.

**Problem:** §6.1 says the `ModuleId` "excludes `ModulePath`, the version label, the origin", and
`+d.module.id` is the id itself. All four sit on the module cell `M`: its text is the path (§6.2
table, "Module cell `M`: Text: `ModulePath`"), and `+d.module.id`, `+d.module.version`, and
`+d.module.origin` are its edges. §6.4 starts the walk at the export entries, definition table, op
enumeration, and payload roots, and follows "the module's own record chains along the `d.module.*`
dimensions, `d.symbols`, `d.values`, and `d.step`". The first symbol of the `+d.symbols` rank has
`M` as its negward neighbour, so the walk reaches `M` from the first symbol. §6.4 gives two rules
for that edge and they conflict. If `M` is not in `S`, the edge leaves the set and §6.4 says
"anywhere else, the walk refuses with `FaultKind::Unresolved`", which refuses every module. If `M`
is in `S`, the record hashes `M`'s text (the path), its `d.module.id` edge (the digest being
computed), its version label, and its origin, all of which §6.1 excludes. §6.9 also needs `M` in `S`
as the promote root, so the choice is not free. The same ambiguity covers the manifest records: §6.1
hashes the manifest items separately ("covers, in canonical order: the manifest format, ...") and
§6.4 hashes them again if the walk follows `d.module.dependency` and the other chains from `M`.

**Evidence:** `Z/arena_manifold.cpp:3169-3210` (the promote walk is edge-driven, so any edge of an
`S` cell that names `M` is visited); `design/vortex-module-abi.md:288-296` (exclusion list),
`:313-343` (§6.2 rows on `M`), `:422-436` (the set and the unresolved rule).

**Fix:** Add one paragraph to §6.4:

> `M` is cell 0 of `S`, the anchor. Its value (the path text) is not hashed, and its edges along
> `d.module.id`, `d.module.version`, `d.module.origin`, and `d.stdlib` are not emitted. An edge from
> another cell of `S` that names `M` is emitted as `(dimension text, ±1, anchor)`. The manifest
> records of §6.2 (`dependency`, `service`, `extension`, `format`, `abi-min`, `abi-major`) are
> hashed once, through the manifest list of §6.1, and the walk does not follow them. The walk starts
> at the export symbols and follows `d.symbols`, `d.values`, `d.step`, the definition table, the op
> enumeration, and the payload roots.

Then `+d.module.id` is written after the digest and the circularity cannot arise, and `followEdge`
(PR-7) may admit `M` as an `S` member without special cases.

### 2. (§7.5 lines 1184-1208, §7.4 pinning) The reclaim policy cannot run as specified, and "no register entry" is false

Full title: The cursor pool sits on `home +d.cursors`, so every collection after the first call
refuses with `LinkedFromOlderCell`; and reclaim leaves the VM's cell-keyed tables stale, with no
public way to scrub them.

**Problem:** §7.5 makes two claims about existing code and concludes "No register entry is needed:
both calls are public". Both claims fail.

First, the cursor pool. `spawnCursor` links each cursor onto the tail of `home +d.cursors`, so the
first cursor is linked from `home` and each later one from its predecessor
(`V/vortex_vm.cpp:666-680`, `Z/cell_views.hpp:258-262`: `rankTail` is the last cell or `start`
itself). `reclaim` refuses with `LinkedFromOlderCell` whenever any cell below the floor links into a
cell at or above it (`Z/arena_manifold.cpp:2947-2967`; the same check for a `OpHandle` value,
`:2949-2955`). §7.5 sets `pinned` to one past the newest live generation. A pool cursor minted by
the first `invoke` after the last `publish` is above that floor, and `home` (or the previous cursor)
links to it, so every later collection is declined, and §7.5 says a declined collection "is logged
and is not an error". The row "10,000 successful `invoke` calls leave `cellCount()` within the
reclaim setting" (§16.1) cannot pass. A pool entry minted under a mark has a second problem: a
`Rollback` end releases the mark and truncates the cursor cell, leaving the pool entry naming a
reused number. §7.5 does not say where the pool is minted. The cursor's name cell adds a link from
the cursor to a cell one number higher, so `pinned` must also cover it. The goal drivers the section
cites as precedent do not pool: they call `spawnCursor` each time and only reset the pc
(`V/vortex_stdlib.cpp:2467-2476`, `:2502`), which is why `pruneCursors` exists
(`V/vortex_vm.cpp:687-700`, called only at `V/mesh_actor.cpp:211,343`).

Second, VM tables. Reclaim renumbers survivors densely from the floor, so a number that held a dead
trampoline cell can now hold a live data cell (`Z/arena_manifold.hpp:1150-1190`). The VM keeps
`opcodeMap_`, `cellReferences_`, `streams_`, `iterators_`, the group tables, and `cursorPC_` keyed
by cell number (`V/vortex_vm.hpp:455-480,1015`), and none is rewritten by reclaim.
`pruneAssemblyState()` is public, but it drops an entry only when `arena.contains(key)` is false
(`V/vortex_vm.cpp:531-556`); after a renumbering the key still exists and names a different cell.
The consequences are concrete: `getOpcodeKind` answers from `opcodeMap_` and returns `nullopt` for
any key in `cellReferences_` (`:564-575`), and the P15 write funnel refuses writes to a cell whose
master is in `opcodeMap_` (`V/vortex_vm.hpp:524-531`). The only production `reclaim` caller is
`VQLEngine::reclaim` (`X/vql/reclaim.cpp:245`), which collects around per-query VMs and calls
`pruneAssemblyState()` only on the held-closure path; it is not a precedent for a long-lived VM. The
`Rollback` path is safe only if the context calls `pruneAssemblyState()` after the release, which
§7.5 does not state.

**Evidence:** as cited above, plus `design/vortex-module-abi.md:1184-1208` and `:1071-1090`.

**Fix:** (a) Mint the pool before any generation: `Runtime::createContext` spawns
`vortex.abi.max_scope_depth` cursors with an empty name (one cell and one rank link each, no name
cell), so they lie below the first `pinned`. If the owner wants lazy growth, spawn only while the
LIFO stack is empty and set `pinned = max(newest generation top, highest pool cell + 1)`. (b) Add
**PR-20**: `V/vortex_vm.{hpp,cpp}`, `VortexVM::forgetCellsFrom(std::uint32_t dense)`, which erases
every cell-keyed entry of those tables whose key is at or above `dense`; the context calls it with
the collection's floor immediately before `reclaim` and calls `pruneAssemblyState()` after a
`Rollback` end. Price: linear in table sizes, once per collection. Fallback if declined: a context
that has run a call is never collected in place; it follows the U-Q16 default (recycle the context),
and the "10,000 invokes within the reclaim setting" row is replaced by "within the context recycle
bound". (c) Replace "No register entry is needed" with the entry above.

### 3. (§7.8 line 1465) `Usage` "adds no counter" is false for cycles, depth, and any call that rolls back

Full title: `Usage` is said to be "computed by differences of these counters before and after a
call", but `run` exposes no step count and no depth high-water, and a failed or rolled-back call
truncates the cells and scratch the difference would read.

**Problem:** The `Usage` struct has five fields. The text derives all of them from differences of
existing counters. Fuel works (`workRemaining()` before and after; fuel is not restored by rollback,
`Z/arena_manifold.hpp:707`). The others do not:

- `cycles`: `run` meters through `cycleRoom_`, a private remaining-room value that a `RoomRestore`
  destructor resets on exit (`V/vortex_vm.cpp:5658-5670,5748-5754`). `ExecutionResult` has no step
  field (`V/vortex_core.hpp:283-296`). After a call returns, nothing says how many steps ran.
- `maxActivationDepth`: the only depth values are the limit (`FrameLimits::maxDepth`) and the
  current `activationDepth(cursor)`. No high-water mark exists.
- `cells` and `scratchBytes`: a failed call, a cancelled call, and a `Rollback` end all `backtrack`
  to the base, which truncates cells and scratch (`Z/arena_manifold.cpp:2800-2812`). The difference
  after the call is zero (or negative for scratch), so `Usage` would report no spend for exactly the
  calls §8.2 item 7 and the conformance row "usage is present on failure" need it for.

PR-13 and PR-14 both touch `ExecutionResult` and `step`, yet neither adds the missing count, and
§7.8 says it "adds no counter".

**Evidence:** `V/vortex_vm.cpp:5658-5670` (room saved and restored), `:5748-5754`;
`V/vortex_core.hpp:283-296`; `Z/arena_manifold.cpp:2800-2812` (release truncates);
`design/vortex-module-abi.md:1457-1470`, `:1727` (§8.2 item 7), §16.1 "Budgets".

**Fix:** (a) Sample `cellCount()` and `scratchBytes()` (PR-19) just before the context unwinds, and
report the peak, not the difference. This needs no VM change. (b) Add to PR-13, which already adds
`ExecutionResult::stopped`, a second field `std::uint64_t steps` filled at every return of `run`
(the loop index `i` plus `cycleSurcharge_` is already in scope), and read `Usage::cycles` from it.
(c) Drop `maxActivationDepth` from `Usage` in ABI 1.0, or add a high-water mark to PR-14's counter
and say so. State in §7.8 that `Usage` is sampled, not differenced, and change "it adds no counter"
to name PR-13's field. Fallback if PR-13 is declined: `Usage::cycles` is reported as the budget that
was granted, not spent, and the §16.1 row says so.

### 4. (§7.9 lines 1534-1556, PR-4) The install helper adds VQL includes to core files, and the test count is of the wrong set

Full title: PR-4 solves "`vortex_contracts.cpp` includes VQL" by making three more `V/` files call a
`vql/` helper, and it counts 13 test files that contain none of the affected tests.

**Problem:** Two parts.

*Layering.* §7.9 and PR-4 say each creating site "calls the helper", and the helper is "in `vql/`".
Of the production sites, `V/mesh_actor.cpp`, `V/spool_mesh.cpp`, and `V/or_parallel.cpp` include no
`vql/` header today (counted with `grep '#include "common/xanadu/vql/'`; `mesh_evaluator.cpp` and
`vortex_host.hpp` do, and PR-6 and PR-8 move them). Calling a `vql/` function from those three adds
a new `V/` to `vql/` edge, which is the dependency PR-4 exists to remove
(`V/vortex_contracts.cpp:8-9`). The register's fallback, "keep the VQL include and record it as
layering debt", is therefore what the preferred design amounts to for three files. The alternative
the revision rejected (an ambient default factory) is rejected for good reason; the remaining
explicit option is injection, and it is not specified: `MeshActorRuntime`, `SpoolMesh`, and the
`or_parallel` entry would each need a parameter, and their headers are not in PR-4.

*Test count.* §7.9 and PR-4 say "the 13 test files that name `WorkerContext`". Counted: those 13
files contain no `VQLCompiler` and none of the nine files that name `MatchContract` or
`RequireContract` (`opcode_roundtrip`, `opcode_tables_agree`, `vortex_descriptor_cells`,
`vortex_stream`, `vql_closure_signatures`, `vql_contract_atomicity`, `vql_contract_export`,
`vql_lambda_graph`, `vql_type_parity`). The tests that break when a VM with no executor refuses
`MissingService` are the ones that build a bare `VortexVM` and run VQL-compiled code: 12 files call
`setContractCoordinator` today (for example `X/vql/compiler.cpp:163` does so in the library,
`tests/xuzz/vql_contract_atomicity_test.cpp:42`), and 66 of the 67 files that use `VQLCompiler`
construct their own `VortexVM`. Today a VM with no coordinator works, because `executeTypeContract`
falls back to a local one (`V/vortex_contracts.cpp:101-102`), which is why nothing installs it in
tests. So the real cost of the seam is an order of magnitude above "13 files install through their
existing fixtures", and OAF-4's size and gate do not reflect it. The list of VMs that "run no
contract opcode" also omits `X/vlace/run_vm.cpp:223`, `X/vprolog/compiler.hpp:76`, and
`X/vicon/compiler.hpp:179`.

**Evidence:** greps cited above; `V/vortex_contracts.cpp:8-17,101-102`; `X/vql/compiler.cpp:163`;
`X/vql/execution.cpp:422-425`; `design/vortex-module-abi.md:1541-1556,2506`.

**Fix:** (a) Name the injection: `WorkerContext` and `VortexVM` creators take an optional `VmSetup`
(a `std::function<void(VortexVM &)>` or function pointer) from their caller. Add `V/mesh_actor.hpp`,
`V/spool_mesh.hpp`, and `V/or_parallel.hpp` to PR-4 for the parameter, keep the `vql/` include only
in `vortex_host.*` and the moved mesh source runner, and say `worker_context.hpp` stays free of
both. (b) Replace "13 test files" with the measured set: the nine contract files, the 12
`setContractCoordinator` files, and every `tests/xuzz` file that builds a `VortexVM` beside
`VQLCompiler` (66). Put the install in one `tests/support/` helper that the card converts them to,
as OAF-11 does for the 147 call lines, and size OAF-4 accordingly. (c) Add the three VMs above to
the "run no contract opcode" list, or say OAF-4 greps for them.

## MINOR

1. PR-13's goal-driver change is not needed by anything in §7, and its file list is short. The
   context classifies a call from where `run` stopped (§7.6 "Classification") and reads
   `ExecutionResult::fault`, so it never calls `goalProduce` or `goalResume`. Only Vicon's driver
   (`X/vicon/driver.cpp:43,52`) benefits. Either drop that sentence from PR-13, or list the files it
   changes: `V/vortex_stdlib.hpp:544,549` (declarations), `X/vicon/driver.cpp`, and two tests
   (`tests/xuzz/vortex_stdlib_test.cpp:155,158`, `vicon_cell_reference_test.cpp:99-109`). The range
   `V/vortex_stdlib.cpp:2460-2544` should read `2452-2503`; the rollback loop is at `:2474`, not
   `:2476-2483`, and the pc reset the pool cites is at `:2476` and `:2502`, not `:2494`.
1. `+d.module.mode` is filed but unused. §9.1 form D says a capture record "has text for its name"
   and `CaptureSlot` has one field, yet §6.2 still lists "capture mode" among the ordinal fields and
   counts `mode` as the tenth §9.1 dimension. Remove `mode`, say 33 in §6.2 and PR-12, and drop
   "capture mode" from the enumeration list.
1. §9.2 says of the exclusion list "None of these carries a control-target operand". `Call` and
   `Choice` both have a `controlTarget` row (`V/opcode_table.hpp:729-730,926-927`); the list is
   still needed, because only `Jump` and `Branch` pass the target rule and `Return`, `Halt`, `Fail`,
   and `Cut` have none. Reword to "`Return`, `Halt`, `Fail`, and `Cut` carry none, and `Call` and
   `Choice` fail the `Jump`-or-`Branch` rule".
1. PR-19 adds `setCellCeiling` beside `setAllocationLimitForTesting`, which five test files still
   call (14 sites). Rename the existing setter instead of keeping two for one field (owner ruling on
   duplicate forms). The fallback is also unsafe as written: without a scratch getter,
   `setExecutionLimits(cells, work, scratch)` must pass a scratch value, and any value other than
   the actor's `maxOutputBytes` overwrites the grant cap (`V/mesh_actor.cpp:200-204`). Say the
   fallback keeps `cells` only for contexts that are not actor-owned.
1. §7.6 says a `Host` routine runs "under the executor seam (§7.9)", but §7.9's only seam is the
   contract executor. A `HostRoutine` runs in the `RoutineKind` switch inside `VortexStdLib::call`
   (`V/vortex_stdlib.hpp:91-130`), which §13.1 deletes. Say that OAF-8 factors that switch into a
   function `Context::invoke` calls, and which file it lands in; otherwise the 21 `HostRoutine`
   exports have no implementation to invoke once `call` is gone.

VERDICT: NOT CONVERGED
