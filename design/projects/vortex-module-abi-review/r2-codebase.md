# Round 2 critique: Codebase Expert (vortex-module-abi.md)

Paths below are relative to the repo root. Source paths under `apps/common/xanadu/` are abbreviated
`X/` (so `X/vortex/vortex_core.hpp` is `apps/common/xanadu/vortex/vortex_core.hpp`). Document line
numbers refer to revision 2 of `design/vortex-module-abi.md` as it stands in the working tree.
Claims were read against the current tree; nothing was built or run.

Tally: 1 BLOCKING, 7 MAJOR, 8 MINOR.

## Status of previous BLOCKING/MAJOR findings

- R1.B1 (no Proposal Register): PARTLY. §14 and §14.1 now exist and map all 18 OAF cards. Entries
  are missing or understated for the context-creation sites (P4), the arena accessors (P4/P13 budget
  claim), the `FaultKind` header split (P13), the mesh job/host admission path (P7), and the
  whole-reachability walk in `promote()` (P7). See BLOCKING 1 and MAJOR 4 to 7.
- R1.B2 (streams assume non-LIFO close): RESOLVED. §7.5 states the LIFO rule and `NotInnermost`. The
  claims check out: `backtrack` stops at a foreign cursor (`X/vortex/vortex_vm.cpp:2153-2161`),
  `release`/`discard` need the innermost mark (`X/zigzag/arena_manifold.hpp:1033-1046`), one guarded
  and one stream cursor (`X/vortex/vortex_vm.cpp:4712-4718,4803-4809`).
- R1.M1 (epoch rule): RESOLVED. §7.4 matches `epochOfCell`, `witnessHolds`, and the three advancing
  sites (`X/zigzag/arena_manifold.cpp:2802-2807,3079-3082,4148-4152`). Only the `Freshness` mapping
  is loose (MINOR 1).
- R1.M2 (`Fault` not populated by the VM): RESOLVED. §7.7 picks option (a) with P13 and states the
  fallback. The new header-layering problem with the same enum is MAJOR 4.
- R1.M3 (`BudgetLedger` has no hook): PARTLY. The ledger is gone and fuel is handled correctly with
  `workRemaining()`/`restoreWorkRemaining` (`X/zigzag/arena_manifold.hpp:718-727`). The claim "no
  arena change is needed" is false for the cell and scratch limits. See MAJOR 5.
- R1.M4 (name grammar): RESOLVED. §6.1 keeps names opaque; the `logic_relations_errors_test.cpp`
  cases (`:263-296`) stay valid.
- R1.M5 (`bootstrap()` re-runs): RESOLVED. §2.1 names the duplicate, P11 and the test row fix it. I
  re-checked `X/vortex/vortex_host.cpp:150-151,156` and `X/vortex/vortex_stdlib.cpp:46-50`.
- R1.M6 (projection fan-in, rank chaining): RESOLVED for the defect raised. Plural records are on
  `+d.step` chains and shared definitions get one reference cell per export. The replacement for
  enumerations (clone views) has its own defects (MAJOR 2).
- R1.M7 (VAgent open-codes the projection): RESOLVED. §11.3 and P17 list the four hand-written
  projections and the graft overlay, and the caller list in §13.1 is now correct (checked with
  `grep exportSymbol(`: stdlib, `X/vql/compiler.cpp:1452`, `X/vpl/compiler.cpp:1004`, one test).
- R1.M8 (`Value` vs `CellValue`): RESOLVED. §7.3 and §7.4 map each handle kind to an existing
  structure and drop bytes.
- R1.M9 (`RoutineDescriptor` omits fields): RESOLVED. §9.1 derives descriptors from the frame,
  closure, and fragment cells and does not store a second copy.
- R1.M10 (VQL `def` export convention): RESOLVED. §11.1 requires frame-eligible and closed defs.
- R1.M11 (native stdlib routines): RESOLVED. `HostRoutine` exists in §6.6.
- R1.M12 (VM service table): RESOLVED. §7.9 reduces the core to one executor seam and reserves the
  rest. The register entry for that seam is incomplete (MAJOR 6).
- R1.M13 (closure digest undefined): PARTLY. §6.4 defines numbering and record shape. The set is
  defined by promotion reachability, which the existing primitive cannot bound (BLOCKING 1), and one
  sentence claims an equality that cannot hold (MINOR 2).
- R1.M14 (mesh artifact closure vs wire): RESOLVED as a decision (no wire change, `programRef` pins
  the root `ModuleId`). The `programRef` claim does not hold for the job path (MAJOR 7).
- R1.M15 (dimension minting under marks): RESOLVED. §6.2 mints in `ensureModuleDimensions`, refuses
  publication under a mark, and P12 files the 31 names. I counted the names in §6.2, §6.7 and §9.1:
  31\.

## BLOCKING

### 1. (§6.9 line 539, §6.4 line 380) Module promotion and digest assume a bounded walk

Full title: Module promotion (§6.9) and the closure set (§6.4) assume a root-bounded walk, but
`promote()` follows every link in every dimension, and P7 does not change it.

**Problem:** §6.9 says "Promotion starts from declared module roots, not every arena cell", that the
destination receives "a complete generation or nothing", and that store metadata "does not leak by
reachability". §6.4 defines the digest's closure set as "what module promotion reaches from the
module's declared roots". The only promotion primitive is `zigzag::promote`. It takes one root and
runs a breadth-first walk over the reachable cells, bounded only by `PromotionBudget::maxOps`. For
each arena-born cell it follows `pos` and `neg` of every dimension except `d.dims`. A module cell
sits on the `home +d.stdlib` rank, so both rank neighbours are reached, and through them every other
module in the context and `home`. The clone-view hub of §6.3 item 2 adds a second route: the role
master's `+d.clone` chain links every view of every module, and each view links back to its owner.
Promoting one module with the existing primitive therefore either copies all modules or fails with
`BudgetExceeded` at `maxOps`. The tree already pays for this: `exportModuleToStore` promotes the
module cell as root, and the importer has to drop the exporting store's bookkeeping "found by its
shape" (`X/vortex/vortex_stdlib.cpp:3553-3578,3637-3650`). The definition in §6.4 is also circular:
it takes the set from the walk, then says the walk "does not follow" cells outside the set.

The instruction walk §6.4 cites (`X/vortex/program_export.cpp:255-330`) is the VM's relocation
collector. It follows opcode operands, wings, pipelines, and frame descriptors, not links, so it
cannot supply the set either. P7 lists `V/vortex_stdlib.cpp`, `V/vortex_host.cpp`,
`V/program_export.cpp`, `X/vagent/lineage.cpp`, and `V/mesh_value.cpp`. It does not list
`Z/arena_manifold.{hpp,cpp}`, where the walk lives.

**Evidence:** `X/zigzag/arena_manifold.cpp:3145-3210` (the walk: `discover(edge.pos, true)` and
`discover(edge.neg, true)` for every `dimensionsOf(current)` except `d.dims`; the only stops are
`maxOps`, a base cell that is not held, and a proxy); `X/zigzag/arena_manifold.hpp:388-402`
(`PromotionBudget` has `maxOps`, `commitShadowed`, `relocatedHandles`, `carriedDimensions`, and no
dimension filter); `X/vortex/vortex_core.cpp:205-214` (`getOrCreateModule` links the module onto the
shared `d.stdlib` rank).

**Fix:** Decide where the bound comes from and register it. Two workable designs:

1. Add to P7 a change to `promote()`: a `PromotionBudget::followDimension` predicate (or a deny list
   containing `d.stdlib`, `d.module.retired`, and `d.clone` in the master-to-view direction) that
   the walk consults before `discover`. Price: one predicate call per edge; every other caller keeps
   today's behaviour with an empty predicate. Fallback if declined: a module is promotable only
   before publication, from a staging root whose cell is not yet on `d.stdlib`, and an already
   published module is exported by re-building it from its `ModuleBuilder` input.
1. Remove the hub: store enumerations as typed Int64 scalar cells (see MAJOR 2). Then the only
   cross-module edge is the `d.stdlib` rank, and design 1's `d.stdlib` filter (or the staging
   fallback) is the whole change.

Then rewrite §6.4 so the set is defined by the typed-reference walk (definitions, op enumeration,
payload roots) and by nothing else, and state in §6.9 that the walk hands `promote()` that set
through `extraRoots` plus the filter, not a single module root.

## MAJOR

### 2. (§6.3 item 2, lines 351-362) Clone-view enumerations: linear read, and roles do not relocate

Full title: Enumeration fields as clone views (§6.2 table, §6.3 item 2, §9.1) read in time linear in
the number of views, and the role masters are per-context cells with no relocation rule.

**Problem:** The text says reading a field "is
`ArenaManifold::cloneMaster(view, d.clone) == roleCell(kind)`, a `CellRef` comparison, as
`VortexCore::roleOf` compares today" and prices a field at "one cell and two links". Two things are
wrong.

First, `cloneMaster` walks negward along the clone rank to its end. Views are inserted immediately
posward of the master, so the newest view is one step away and the oldest is N steps away, where N
is the number of views of that role in the context. In a context that holds the standard library,
every export, parameter, result, and capture adds one view to a shared master: `Routine`,
`Required`, `Cell`, `ExactlyOne` each collect hundreds to thousands of views. Each `describe`,
`invoke` validation, and `verify` reads several fields. The price is O(N) per read, not O(1), and
the document does not state it.

Second, `roleCell` and `roleOf` are context-local. `VortexCore` mints the `SystemRole` cells in its
constructor (`initGenesis`, `X/vortex/vortex_core.cpp:43-120`) and uses them only as in-context
answers (`X/vortex/logic_relations.cpp:158-178`). No stored program has a persisted clone view of
one. For module fields the views are persisted in a package or a promoted generation, and their
master is a role cell minted per context (§6.2: "minted once per context"). After promotion the
store holds its own copy of the master, and a context that loads it compares against its own
`roleCell`, so `cloneMaster(view) == roleCell(kind)` is false for every loaded module. §6.3 item 2
claims a view "relocates by construction"; that holds for the view, not for what it must equal.

**Evidence:** `X/zigzag/arena_manifold.cpp:1803-1806` (`cloneMaster` is `rankEnd(..., NEG)`);
`X/zigzag/arena_manifold.hpp:874-879`; `X/vortex/vortex_core.hpp:438-448`;
`X/vortex/vortex_core.cpp:120` (`roles_[...] = cell`). The existing per-record enumerations use a
word cell instead: `X/vortex/vortex_frames.cpp:141` links a text word cell per port kind.

**Fix:** Replace clone views for closed enumerations with one typed Int64 scalar cell per field
(`+d.module.kind`, `+d.module.class`, and the others), holding the enumerator's ordinal. That is an
R6 scalar like the `format`, `abi-min`, and `arity` fields the document already uses. It is O(1) to
read, relocates because it is a value, has no hub (see BLOCKING 1), and the closed enumerations are
already fixed by the ABI version. The role-cell table then reduces to the ordinal table the
serializer reads. If the owner wants the role cells kept, §6.3 must instead state the cost as
linear, bound N, and add the rule that readers compare the master's text, not its `CellRef`.

### 3. (§7.2 lines 689-692, §6.7 line 489, §7.10) `verifyAndLink` and `publish` have no context

Full title: `Runtime::verifyAndLink` and `Runtime::publish` take no `Context`, but publication is a
link on one arena's `d.stdlib` rank and an arena has exactly one base.

**Problem:** §6.7 says publication is "one `SetLink` that appends the module cell to the `d.stdlib`
rank". That link is in some arena.
`Runtime::verifyAndLink(const PackageView &, const LinkOptions &)` and
`Runtime::publish(base, modules, options)` name no context, and §7.2 says a `Runtime` "owns
immutable verified artifacts". A verified artifact from a package is a store, that is, a base
manifold, and a context has one base (`ContextOptions::base`,
`WorkerContext(const Manifold *base, ...)`, `X/vortex/worker_context.hpp:58-60`; the arena is built
over a single base). §7.10 admits the gap ("Until OAF-14 lands, a `Runtime` therefore has one
context that owns module cells") but not what happens for a second context or a second package.
`Runtime::retire(set, id)` returns `Result<void>` over an immutable `ModuleSetHandle`, so it cannot
produce the changed set that §6.7 describes. `ModuleBuilder::finish(Runtime &, Context &, ...)` does
take a context, so the producer path and the package path are inconsistent.

**Evidence:** `X/vortex/worker_context.hpp:58-60`; `X/vortex/mesh_evaluator.cpp:883`,
`X/vortex/mesh_actor.cpp:190-191,323-324`, `X/vagent/lineage.cpp:257` (every context is built over
one base); `design/vortex-module-abi.md:651-700,468-500`.

**Fix:** State where cells live. A concrete rule that fits the code: publication is
`Context::publish` (it takes the arena it links into); a package is mounted by promotion into the
context's own base chain or reached through the arena's foreign proxy cells, and
`Runtime::verifyAndLink` returns an artifact that is data (manifest, `ModuleId`, descriptors) until
a context materializes it. Make `retire` return `Result<ModuleSetHandle>`. Add a conformance row:
one package, two contexts over different bases, one module visible in both.

### 4. (§7.7 lines 1023-1033, §7.1 lines 602-622, §7.13) `Fault` needs headers the consumer header may not include

Full title: `Fault::kind` is `FaultKind` and `Fault::detail` holds `ContractViolationKind`, both
declared in `vortex_core.hpp`, which `module_abi.hpp` must not include.

**Problem:** §7.1 says `module_abi.hpp` "names no `ArenaManifold`, `VortexVM`, `VortexCore`,
`CellRef`, ..." and "may not" include `vortex_core.hpp`. §7.7 and the §7.13 type index put
`FaultKind` and `ContractViolationKind` at `V/vortex_core.hpp:247-336` and make them members of the
consumer-visible `Fault`. P13 says `FaultKind` "grows in place; there is one enum". Both cannot
hold: including the enum drags `CellRef`, `ArenaManifold`, and `std::optional<CellRef>` (via
`ExecutionResult`) into the consumer surface. P13 lists `V/vortex_core.hpp:260-336` as edited but
not split.

**Evidence:** `X/vortex/vortex_core.hpp:247-266` (both enums), `:270-336` (`ExecutionResult` holds
`std::optional<CellRef>`); the include list of `vortex_core.hpp` includes the arena.

**Fix:** Add to P13 the move of `ContractViolationKind` and `FaultKind` (and `faultOf` stays) to a
header with no engine includes, for example `V/fault_kind.hpp`, which `vortex_core.hpp` and
`module_abi.hpp` both include. State it in §7.1 and in the P13 price. If the owner declines the
split, `module_abi.hpp` defines its own `FaultCode` and §7.7 states the explicit mapping table,
which gives up "one enum".

### 5. (§7.8 lines 1048-1090, P4/P13 text) "No arena change is needed" is false for cells and scratch

**Problem:** §7.8 says `Usage` "is computed by differences of these counters... it adds no counter"
and that child budgets need "no arena change". That is true for fuel only. For the other limits the
arena has the following public surface: a setter that sets all three limits at once
(`setExecutionLimits(cells, work, scratchBytes)`), `workRemaining()`/`restoreWorkRemaining()` for
fuel, and `allocationLimit()` for the cell ceiling. It has no getter for the scratch limit or for
the scratch bytes used. `scratch_` and `scratchLimit_` are private members; the only public scratch
size is the one a `Mark` records. A child `BudgetScope` that sets a smaller cell or scratch ceiling
and restores the parent's on exit must call `setExecutionLimits`, which also overwrites fuel, and
must know the current scratch limit. `BudgetLimit::scratchBytes` and `Usage::scratchBytes` cannot be
implemented from the existing accessors. No `Z/` file appears in the register.

**Evidence:** `X/zigzag/arena_manifold.hpp:707-731` (setters and fuel accessors), `:738-742`
(`allocationLimit()` is the only limit getter), `:1285,1417` (private `scratch_`, `scratchLimit_`);
`X/zigzag/arena_manifold.cpp:2036-2037` (the scratch check).

**Fix:** Either add a register entry (call it P4a, on `Z/arena_manifold.hpp`) that adds
`scratchLimit()` and `scratchBytes()` read accessors, price: two inline getters, no hot-path change,
fallback: drop `scratchBytes` from `BudgetLimit` and `Usage` in ABI 1.0 and list it under
`ext.budget-extra`; or keep it and have `BudgetScope` own a copy of the limits it last set, and say
that `Usage.scratchBytes` is not reported. Change "No arena change is needed" to name the choice.

### 6. (§7.9 line 1119, §14 P4) P4 omits every site that creates a context

**Problem:** §7.9 and §11.1 say the VQL contract executor is installed "on every local, worker,
parallel, and mesh context", and a context without it "refuses by name (`MissingService`)". P4 lists
three files (`V/vortex_contracts.cpp`, `V/vortex_vm.hpp`, `X/vql/execution.cpp`). `VortexVM` is
built inside `WorkerContext`, and `WorkerContext`s are created in at least seven places, none of
which is a VQL caller. Each would stop running `MatchContract`/`RequireContract` the moment the seam
is added unless something installs the executor there. A module-installed executor cannot do it,
because these contexts run VQL sealed artifacts and source routes with no `VQLCompiler` in sight.
The text also does not say whether the install is by `WorkerContext`'s constructor (which would need
a `vql/` include in `worker_context.hpp`, the same layering problem the card removes) or by a
registration hook the creators call.

**Evidence:** `X/vortex/worker_context.hpp:58-62`; creators: `X/vortex/vortex_host.cpp:150`,
`X/vortex/mesh_actor.cpp:190,323`, `X/vortex/mesh_evaluator.cpp:883`, `X/vortex/spool_mesh.cpp:113`,
`X/vagent/lineage.cpp:257`, plus the `primary_` member of `VortexHost` and about 40 tests that build
contexts. `X/vortex/vortex_contracts.cpp:8-9,51-147` (the current direct VQL use).

**Fix:** Name the install mechanism in P4 and list its files. The smallest correct one is a
default-installed executor factory: `WorkerContext` takes (or defaults to) a
`ContractExecutorFactory` registered once at program start by the VQL library, so no creator changes
and `worker_context.hpp` has no VQL include; price: one function pointer read per context. State the
fallback: the creators above install it explicitly (list them), and the test fixtures do likewise.
Add the same list to §16.1's "Mesh and store" row.

### 7. (§6.10 line 579, §10, OAF-14) `programRef` carries a job, not a `ModuleId`, on the job path

Full title: "`ActorGrant::programRef` carries the root `ModuleId`" is not true of the job path
(`MeshHost`), which decodes `programRef` as an encoded `ImmutableJob`; the files are not in P6 or
P7.

**Problem:** §6.10 and §10 say a module-backed actor's `programRef` is the root `ModuleId` hex, "so
this pins the closure with no wire change". In `MeshHost` the spawn message's `programRef` is
`encodeJob(job)`; `accept` decodes it with `decodeJob` and requires `requestId == jobHash(job)`.
`ImmutableJob` identifies the program by a torrent `InfoHash` plus `Frontend`, with no field for a
module identity. A `ModuleId` placed in `programRef` fails `decodeJob`. The VAgent runner uses a
third form (`"vagent:" + path`, `apps/vagent/main.cpp:249`). So `programRef` is an opaque
adapter-defined string, and "the source-mesh job is admitted by `ModuleId`" (§6.10) needs a job
field or a wrapper, that is, a wire change to `ImmutableJob`, which the same section refuses. The
4096-byte wire bound is real (`X/identity/actor_wire.cpp:78`) but is not cited.

**Evidence:** `X/vortex/mesh_host.cpp:32-43` (`m.programRef = encodeJob(job)`), `:377-384`
(`decodeJob(m.programRef)`, `m.requestId != jobHash(*job)`); `X/vortex/mesh_jobs.hpp:18-25`
(`ImmutableJob`); `X/vortex/mesh_jobs.cpp:106-138`; `apps/vagent/main.cpp:176,249,281`;
`X/vortex/mesh_actor.cpp:163,265-266,323-324` (equality checks only).

**Fix:** In §10 say `programRef` is adapter-defined and give the module-backed actor adapter's rule
(its own adapter writes the `ModuleId` hex). For jobs, either keep jobs on the artifact path (no
module identity on the job wire, closure flattened at the sender, which §6.10 already says) and
delete "source-mesh job ... admitted by `ModuleId`", or add `ImmutableJob::module` to a P entry with
`X/vortex/mesh_jobs.{hpp,cpp}`, `X/vortex/mesh_host.cpp`, and a job-encoding version bump (owner
ruling: delete the old decoder). Pick one in OAF-14.

### 8. (§12.3 lines 1715-1735, §9.2) The worked example uses `IsAbsent`, which §9.2 forbids

**Problem:** §12.3 says "Every opcode in the template is `meshRunnable`, `Plain`, and not `stream`,
`readsHostState`, or `impure`", and §12.6 says a sealed artifact "holds only runnable primitive
opcodes". The template begins with `IsAbsent(l)` and `IsAbsent(r)`. The `IsAbsent` row is not
`meshRunnable`, is `readsHostState`, and carries `meshRefusal = kMeshCellReference` ("a reference is
a cell of the evaluating arena and has no sealed form"). By the document's own legality rule (§9.2)
the template fails validation. It also changes behavior that works today: `VqlAdd` is
`meshRunnable`, so a VQL query with `+` can be sealed and sent; after extraction with `IsAbsent` in
the template, it cannot. The new rows have the same exposure. `ScalarKind` "reads the slot's kind"
and `ScalarRead` "publishes the empty reference"; those are exactly the properties that make
`IsAbsent` non-sealable, and the document states no `meshRunnable` value for either row.

**Evidence:** `X/vortex/opcode_table.hpp:1583-1594` (`IsAbsent`: `readsHostState = true`,
`meshRefusal = kMeshCellReference`, no `meshRunnable`); `:1116-1123` (`VqlAdd`:
`meshRunnable = true`); `:416-420` (`kMeshCellReference` text); `X/vortex/vortex_vm.cpp:4503`
(`IsAbsent` reads the VM's reference table).

**Fix:** Delete the two `IsAbsent` calls and the `Or`/`Not`: `ScalarKind` already returns class 0
for `Absent`, and the final `Assert` in the template catches class 0 with the same text. Then state
in §12.2, per row, `meshRunnable` and the reason: if `ScalarRead` and `ScalarKind` must read the
VM's reference table they are `readsHostState` and not sealable, and the document must say that `+`
loses sealability (and price it), or specify how the row reads the slot without the table. Re-state
the §12.3 type-check sentence from the table rows, not from memory.

## MINOR

### 1. (§7.4 line 849) `Freshness` does not map one to one

`ArenaManifold::Freshness` has five outcomes, and `freshness(named, box)` takes a witness box cell.
A `CellHandle` holds `(cell, epoch)` and is checked with `witnessHolds`, which returns `bool`
(`X/zigzag/arena_manifold.hpp:1094-1128`). `Unrecorded` and `NotANumber` are about the box and have
no meaning for a handle. Say the ABI reports `NoCell` (no `epochOfCell`), `Released` (epoch
differs), or `Fresh`, and that the other two never occur.

### 2. (§6.4 line 404) The digest does not equal the artifact's `sha256`

"For a closed pure program, the code digest equals the artifact's `sha256` ... and a test checks
that." The artifact hash is over the whole body dictionary, with keys `cells`, `instructions`,
`entry`, `outputs`, and text embedded as literals (`X/vortex/mesh_evaluator.cpp:261-305,330-345`).
§6.4's record hashes text by digest, has no `instructions`, `entry`, or `outputs`, and is combined
with the manifest. The two cannot be equal for any program with a text constant. Delete the sentence
and the test, or define the module code digest as exactly `sha256Hex` of an artifact body.

### 3. (§12.3 line 1739, §12.6) The "about twelve" step count is low

Counting the Text+Text path through the printed template: two `ScalarRead`, two `IsAbsent`, `Or`,
`Not`, `Assert`, two `ScalarKind`, the `kl == kr` `Eq`, the two `Eq`s and `Or` for `kl in {...}`, a
`Branch`, `ScalarAddChecked`, and `VqlBoxScalar` come to 16 or more steps, and the mixed
Int64/Double path adds three or more. That is 8 to 10 times today's two steps, over the recommended
gate of 8. After the fix in MAJOR 8 it falls by four steps. Replace "about twelve" and "6 times"
with the counted number for each path, or say the gate input is measured.

### 4. (§6.1 line 251) `PredicateKey` duplicates an existing type

`zigzag::vortex::PredicateKey` already exists with the same meaning and comment ("identified by
functor text and arity"), with `operator<=>`, a hash, and `display()`
(`X/vortex/logic_compile.hpp:65-78`; 46 uses). §6.1 defines a second one with `uint32_t arity`.
Reuse the existing type, moving it to a header the consumer surface can include, or define the ABI's
as an alias with one conversion. Do not add a third spelling of the same key.

### 5. (§14 P6 row, §15 OAF-16) "P16" now means two things

The register defines P16 as the scalar-row proposal, while P6's file column says "(the P16 setting
coupling)" and OAF-16's tests list "P16 suites", both meaning the VAgent actor end-of-turn window
(`X/vortex/mesh_actor.cpp:626`, `tests/xuzz/vagent_p16_test.cpp`). Rename one: write the actor one
as "actor P16 windows", or renumber the register entries.

### 6. (§14 P8, §13.4) P8 omits the Makefile link line

Moving `vortex_host.cpp` to `apps/common/ui/` takes it out of `COMMON_XANADU_SRCS`, so `xuzz_test`,
which links only `XUDU_CORE_OBJS` plus an explicit list of UI objects, no longer contains it. About
40 tests include `vortex_host.hpp`. The Makefile `xuzz_test` rule (`Makefile:1054-1057`, where
`lens_file_picker.o` is the precedent) needs the new objects, and `Makefile` is not in P8. List it.

### 7. (§9.2 line 1363, §14 P2) §9.2 names `impure`, which P2 deletes

OAF-2 removes `impure` and `vagentValidates` from `OpcodeInfo` (P2). §9.2's legality rule lists
`impure` among the excluded fields. The seven `impure` rows (`Link`, `Break`, `New`, `Value`,
`Splice`, `FieldSet`, `ApplyShape`) all also carry `sourceMutatingFrom`
(`X/vortex/opcode_table.hpp:613-690`), so the predicate can drop `impure` without a gap. Say so, and
name `sourceMutatingFrom` as the structural-write test.

### 8. (§7.5, §7.8 line 1062) Scope rollback is a loop; the depth limit cites the wrong struct

The goal drivers undo a failed activation with `while (choiceDepth() > base && backtrack(cursor))`
(`X/vortex/vortex_stdlib.cpp:2476-2483`), because one `backtrack` resumes at the first alternative
it finds. §7.5's "calls `backtrack`" should say it loops to the scope's base and that this is the
rollback, not a retry. In the §7.8 table, `vortex.abi.max_scope_depth` inherits
`FrameLimits::maxDepth` (`X/vortex/vortex_vm.hpp:141`), but the limit that bounds choice-point
snapshots is `ScopedChoiceLimits::maxDepth` (`:309-311`, also 128); the "Frame and closure depth"
row cites `:310` for the frame limit.

VERDICT: NOT CONVERGED
