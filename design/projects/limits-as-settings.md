# Limits as settings: every bound in the engine and the language runtimes, and how a program reads it

Status: **approved 2026-12-17** (every §5 approval, rulings under §0 and §6); cards L0, L0b, L1, L2,
L3, L5, L6, L7 and L8 are built (§7) and the later cards are not started. The inventory below is
design-time: nothing in §1 to §3 was measured, and L0's measurements are recorded in §7. Author's
method: every claim cites `path:line` at `feature/vql-completion` tip `03b506f8`; no measurement was
taken (no build was run), and every cost below is an estimate that says so. Inventory is by grep
over `apps/common/xanadu/**` and `apps/common/ui/` for `max*`, `k*Max*`, `*Limit*`, `*Budget*`,
`*Ceiling*`, `*Cap*`, `*Timeout*`, `*Retry*` and naked literals in bound checks; a bound with none
of those words and a bare literal in a loop condition can have been missed, so §1.12's count is a
floor.

## 0. Rulings this note carries out (2026-12-17)

The owner's rulings of 2026-12-17 on this note: **all nine approvals of §5 are approved**, and each
open question of §6 has its ruling written under it. R3 to R10 below say what each one changed in
the cards; the arguments they close are in §6.

- **R1.** "Every limit should get a setting for now, we can prune it later." So the test for a row
  is not "would a user plausibly tune it" but "is it a bound a user could meet". Pruning is a later,
  separate pass; §5 asks for it to be a card of its own so the catalogue does not grow without a way
  back.

- **R2.** DEPTHTAIL's gap 1 is carded here: `vquery`, `vpl`, `vprolog` and `vlace` (and `vicon`,
  `vagent`, and the compilers `vqueryc`, `vplc`, `vlacec`, `viconc` where they compile under
  ceilings) read no store, so they always run on compiled defaults
  (`design/projects/vortex-closure-recursion.md` §8.2, "Other hosts"). They must be able to read
  settings.

- **R3 (Q1).** `defaultMaxCycles` is seeded at 100'000'000, unchanged; card L2 then measures a
  divergent run (wall time, RSS) and records the number in §7. Lowering it is a later ruling made on
  that number, not a card default.

- **R4 (Q2).** Every limit row is overridable on the command line of the standalone programs. Card
  L1 carries the flag; L0's registry makes it possible with `EngineLimits::set(key, value)`, which
  applies the row's own `min`/`max`, so a flag cannot do what a store edit cannot.

- **R5 (Q3).** Four cycle rows, not one: `vortex.call.max_cycles`, `vql.run.max_cycles`,
  `vpl.run.max_cycles`, `vlace.run.max_cycles`.

- **R6 (Q4).** An edited limit applies **live**, as the rest of `system://settings` does: the
  setting-changed observer in `xuzz` (`apps/xuzz/xuzz_app.cpp:4246-4250`) already calls
  `VortexHost::loadConfigFromStore`; L0 makes that one call re-apply the whole registry to the
  primary context, every worker context and the VQL engine (§3.2).

- **R7 (Q5).** Legacy keys may be renamed, and the old key is **deleted, not aliased** (this repo
  forbids backwards-compatibility shims). L0 renames the three non-vagent rows; the flat `vagent.*`
  rows are renamed in L3, where their readers change (§2).

- **R8 (Q6).** Both arity limits, `kMaxRelationArity` and `kMaxProviderArity`, get rows (card L2).

- **R9 (Q7).** Card L4 adds a nesting bound, as a limit row, to every parser that lacks one; it is
  not only an audit.

- **R10 (Q8).** The prune pass (card L9) is **deferred**: a later manual effort that will decide,
  among other criteria, which settings are safe for a user to tweak. It is not part of this run, so
  every row ships and none is deleted for being unused.

- **R11 (L0b, 2026-12-17).** A row's range bounds (`d.min`/`d.max`) and the range text of its notes
  are **system-owned**: a projection of the registry, not user data. Every start writes them from
  the registry for every limit row, existing rows as well as new ones, and never touches the user's
  value. Nothing is moved aside for lacking them. §7.3 says what this bends.

Precedent in one paragraph: `vortex.frame.max_depth` is a named default beside the struct
(`vortex/runtime_limits.hpp:22`), a seeded row whose default is that constant
(`system_docs.cpp:924-934`), a positive-only reader in the host (`ui/vortex_host.cpp:134`,
`:118-139`), and a device-free VM that takes it by `setFrameLimits` once, applied to the primary VM
and every worker context (`ui/vortex_host.cpp:208-212`, `:190-201`). That shape is right and is what
this note generalises; what it does not do is reach a program that is not `xuzz`.

## 1. Inventory

A limit here is a bound on cycles, depth, sizes, counts, nodes, rules, fuel, time, retries, buffers
or caches that a program can meet and be refused by. Columns: **where** the value lives, **value**
(the default in force), **bounds**, **enforced by**, **setting?** (`yes` = a seeded row; `literal` =
read by a string literal with no key constant; `dead` = a row exists and nothing in production
supplies the reader). `N` is the number of rows the group would add under R1. Group totals are in
§1.12.

### 1.0 Excluded: format, ABI and protocol invariants

Not rows, by `AGENTS.md` ("keeping structural invariants"): the 64-byte `CompactOpNode`; the 64 KiB
Merkle piece and `zz9p` frame (`zigzag/zz9p.hpp:40`, `identity/identity_layout.hpp:30`);
`opsSegmentHeaderBytes` 65536 (`segmented_ops_spool.hpp:138`); the opcode operand ceiling 255
(`vortex/opcode_table.hpp:1681`); `maxRoleBytes` 16 (`vortex/vortex_frames.cpp:35`); enfilade
`MaxValence` 4 and `MaxLiftingPower` 18 (`enfilade/arrayfilade.hpp:55`, `chronofilade.hpp:86`);
`maxCellContentSpanCount` and `maxCellLinkRunCount` (`zigzag/manifold.hpp:361-364`); identity field
widths that are RFC or wire sizes (`identity_layout.hpp:26-29`: 254, 128, 16 KiB, 64);
`kMaxRelationArity` 8 and `kMaxProviderArity` 5 (were `vortex/logic_compile_core.cpp:54`,
`logic_relations.cpp:37`), **provisionally**, because they were thought to size a table; the owner
ruled (R8) that both get rows, and card L2 (§7.5) made them rows: neither sizes a table (each only
bounds a lookup loop), so the rows' max is 255, the opcode operand ceiling. Parser precedence 1200
(`vprolog/parser.hpp:40`) is a grammar constant. Also not here: presentation clamps (`maxLines`,
`*MaxWidthShare`, zoom), which are already UI settings and bound nothing that can be exhausted, and
`libgleditor` and `apps/gleditor` (own YAML config).

### 1.1 Vortex VM (`apps/common/xanadu/vortex/vortex_vm.hpp`)

| name                    | where                                               | value                                                                                                                                                                                | bounds                                      | enforced by               | setting?                                                                                             |
| ----------------------- | --------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ | ------------------------------------------- | ------------------------- | ---------------------------------------------------------------------------------------------------- |
| `FrameLimits.maxDepth`  | `:144-149`                                          | 128                                                                                                                                                                                  | nested activation frames                    | `vortex_frames.cpp`       | **yes** (`vortex.frame.max_depth`)                                                                   |
| `FrameLimits` other 4   | `:146-149`                                          | locals/frame 4096, descriptor records 8192, backing cells 1'048'576 (lifetime total), retained group refs 1'048'576                                                                  | frame size and lifetime cell count          | `vortex_frames.cpp:81`    | **yes (L2, §7.5)**                                                                                   |
| `LogicalClosureLimits`  | `:219-230`                                          | descriptor 8192, capture/applied streams 64/64, captured refs 1M, value/env records 1M/1M, values created 65'536, env cells created 1M, invocation refs 1M, metadata 1024 B / 64 rel | closure capture, apply, lifetime creation   | `vortex_closures.cpp`     | **yes (L2, §7.5)**                                                                                   |
| `GuardLimits`           | `:236-244`                                          | guards 128, captured cells 1'048'576, diagnostic 1024 B, scopes 128, group depth 64, participants 1024, group cycles 1'000'000                                                       | guards and mutation groups                  | `vortex_vm.cpp:2572-2919` | **yes (L2, §7.5)**                                                                                   |
| `ScopedChoiceLimits`    | `:320-322`                                          | depth 128, snapshot entries 1'048'576                                                                                                                                                | scoped choice points (logic search)         | `vortex_vm.cpp`           | **yes (L2, §7.5)**                                                                                   |
| `LogicalBindingsLimits` | `:435-444`                                          | slots 65'536, refs 1M, descriptor records 1'000'001, metadata 1024 B / 64 rel, inspection work 1M, restores 65'536, restored slots/refs 1M/1M                                        | logic bindings snapshots and restore        | `vortex_vm.cpp`           | **yes (L2, §7.5)**                                                                                   |
| `ProjectionLimits`      | `:102-107`                                          | rules 4096, links per owner 65'536, snapshot candidates 65'536, snapshot work 4'000'000                                                                                              | view projection over links                  | `vortex_vm.cpp:1627-1636` | **yes (L2, §7.5)**                                                                                   |
| closure capacities      | `:52-53`                                            | streams 64, metadata relations 64                                                                                                                                                    | per-closure arrays                          | `vortex_closures.cpp`     | **yes (L2, §7.5)**                                                                                   |
| parameter pipeline      | `vortex_vm.cpp:35`                                  | 1000 instructions                                                                                                                                                                    | one parameter pipeline                      | `vortex_vm.cpp`           | **yes (L2, §7.5)**                                                                                   |
| name bytes              | `vortex_vm.cpp:1874`                                | 64 KiB                                                                                                                                                                               | one name read                               | `vortex_vm.cpp`           | **yes (L2, §7.5)**                                                                                   |
| `VM::run` cycles        | `:821`                                              | 100'000                                                                                                                                                                              | steps of one run when the caller names none | `vortex_vm.cpp:5569`      | **yes (L2, §7.5)**                                                                                   |
| scheduler budget, GC    | `ui/vortex_host.hpp:76-77`, `vortex_host.cpp:63-75` | 1000 cycles, 300 frames                                                                                                                                                              | UI scheduler tick, GC cadence               | `VortexHost`              | **literal** (`vortex.cycle_budget`, `vortex.gc_interval_frames`; no key constant, no positive check) |

### 1.2 Module ABI (`vortex/runtime_limits.hpp`, §7.8 of `design/vortex-module-abi.md`)

Fourteen rows, all **yes** and all with `RuntimeLimits{}` defaults (`runtime_limits.hpp:26-55`):
`vortex.module.max_{closure_cells 200'000, manifest_bytes 4 MiB, descriptor_records 65'536, dependencies 1024}`,
`vortex.abi.{max_handles 1'048'576, max_scope_depth 128, reclaim_cells 16'384}`,
`vortex.call.max_{fuel 100M, cells 1'048'576, scratch_bytes 64 MiB, depth 128, cycles 100'000}`,
`vortex.goal.max_iterations 100'000`, `vortex.mesh.max_artifact_nodes 512`. Read at
`ui/vortex_host.cpp:141-168`. Not rows to add (N=0). Also: `program_export.cpp:85`
`maxRootRelations` 64 and `:132` `maxEntryHops` 16 (no row; N=2).

### 1.3 Logic, solver and OR-parallel

| name                   | where                                                                          | value      | bounds                             | setting?                            |
| ---------------------- | ------------------------------------------------------------------------------ | ---------- | ---------------------------------- | ----------------------------------- |
| logic cycles           | `vortex_stdlib.hpp:58`, `:760`                                                 | 10'000'000 | VM steps of one logic solve        | **yes** (`vortex.logic_max_cycles`) |
| solve frame depth      | `logic_compile.hpp:78`                                                         | 1'000'000  | simultaneously active solve frames | **yes (L2, §7.5)**                  |
| solve locals per frame | `logic_compile.hpp:86`                                                         | 65'536     | one clause frame (descriptor = 2x) | **yes (L2, §7.5)**                  |
| solutions              | `vortex_stdlib.hpp:519-541`, `vprolog/compiler.hpp:72`, `vprolog/main.cpp:526` | 100        | solutions one solve returns        | **yes (L2, §7.5)**                  |
| OR-parallel cycles     | `or_parallel.hpp:131`                                                          | 100'000    | steps per spark                    | **yes (L2, §7.5)**                  |
| OR-parallel path steps | `or_parallel.cpp:20`                                                           | 65'535     | one spark path                     | **yes (L2, §7.5)**                  |

### 1.4 VQL (`apps/common/xanadu/vql/`, `vortex/shape_limits.hpp`)

| name                         | where                              | value                                                                                                                                            | bounds                                         | setting?                              |
| ---------------------------- | ---------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------ | ---------------------------------------------- | ------------------------------------- |
| shape rules                  | `shape_limits.hpp:25`              | 4096 (`maxCompiledShapeProjectionRules`, design P3)                                                                                              | expanded rules of one shape                    | **yes** (`vql.shape.max_rules`)       |
| shape depth                  | `shape_limits.hpp:28`              | 128                                                                                                                                              | nest of shapes; one native recursion per level | **yes** (`vql.shape.max_depth`)       |
| path steps                   | `shape_limits.hpp:34`              | 64                                                                                                                                               | functor-tier path                              | **yes** (`vql.path.max_steps`)        |
| reclaim trigger              | `shape_limits.hpp:46-52`           | 16'384 cells                                                                                                                                     | cells grown before a collection                | **yes** (`vql.reclaim.trigger_cells`) |
| `CompilationOptions::Limits` | `vql/compiler.hpp:131-145`         | named frame variants 1024, generated opcodes 100'000, frame descriptor records 100'000, closed-functor template work 1M, closure capture work 1M | one compile request                            | no (N=5)                              |
| `ContractLimits`             | `contract_cells.hpp:66-69`         | nodes 65'536, nesting 128                                                                                                                        | one contract's cells                           | no (N=2)                              |
| `StaticFunctorProgramLimits` | `static_functor_program.hpp:21-25` | nodes 100'000, depth 256, work 1M                                                                                                                | static functor evaluation                      | no (N=3)                              |
| `FrameEligibilityLimits`     | `frame_eligibility.hpp:22-27`      | nodes 100'000, depth 256, work 1M                                                                                                                | the walk that decides tail/frame eligibility   | no (N=3)                              |
| functor capture              | `functor_capture.cpp:13-14`        | nodes 100'000, depth 256                                                                                                                         | capture walk                                   | no (N=2)                              |
| shape value follow depth     | `compile_shape_value.cpp:51`       | 64                                                                                                                                               | shape followed through definitions             | no (N=1)                              |
| join policy bytes            | `relations.hpp:40`                 | 4096                                                                                                                                             | one relation policy                            | no (N=1)                              |
| `QueryExecutionOptions`      | `execution.hpp:38`, `:351`, `:437` | `maxCycles` 100'000                                                                                                                              | VM steps of one query                          | no (N=1)                              |

`RelationJoinLimits` (`relations.hpp:35`) and the window request limits (`windows.cpp:23-27`) are
**caller-supplied with no default**; they are parameters of a call, not a host tunable, and get no
row. The evidence composer, which does supply values, is in §1.10.

### 1.5 VPL, vlace, vprolog, vicon

| name                     | where                                                                                                                       | value                                              | bounds                                                                            | setting?                        |
| ------------------------ | --------------------------------------------------------------------------------------------------------------------------- | -------------------------------------------------- | --------------------------------------------------------------------------------- | ------------------------------- |
| VPL run cycles           | `vpl/execution.hpp:51`, `vpl_engine.hpp:122`; `vpl/main.cpp:492`, `:786`                                                    | 100'000                                            | steps of one VPL run                                                              | **yes (L2, §7.5)**              |
| vlace run cycles         | `vlace/run_vm.hpp:24`, `run_vm.cpp:34-35`                                                                                   | **100'000'000**                                    | steps of one `runBlock`; `min(limit, default)` so a caller can lower, never raise | **yes (L2, §7.5)**              |
| vlace evaluation nesting | `vlace/lower_context.hpp:51`, `run_vm.cpp:92`                                                                               | 512                                                | frame depth a vlace run raises the VM to (overrides 128)                          | **yes (L2, §7.5)**              |
| vlace expression nesting | `vlace/ast.hpp:140` (parse nesting `:145` = 2x; lowering `lower_data.cpp:98` 1000; AST depth `lower_kernel.cpp:66` = alias) | 1000                                               | source nesting before refusal                                                     | no (N=2; parse nesting derived) |
| vlace closure ceilings   | `run_vm.cpp:65-66`                                                                                                          | 2^24 values, 2^28 env cells                        | closure creation during one run                                                   | no (N=2)                        |
| vlace backing cells      | `run_vm.cpp:81-84`                                                                                                          | `defaultMaxCycles x maxLocalsPerFrame`, saturating | raised `maxBackingCells`; derived from the cycle row                              | derived, no row                 |
| vprolog                  | see §1.3 (`--max-solutions`)                                                                                                | 100                                                |                                                                                   |                                 |
| vicon                    | none found                                                                                                                  |                                                    | runs under `VM::run` default (§1.1)                                               |                                 |

### 1.5a Bounds the inventory missed (found by card L2, all now rows)

| name                       | where                                                                                                                                              | value          | bounds                                                  | setting?                                                                                                                          |
| -------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------- | -------------- | ------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------- |
| `kMaxInputBytes`, twice    | `vortex_stdlib.cpp` (`ioReadFile`, `ioReadStdin`)                                                                                                  | 64 MiB         | bytes one `#ZZ_IO` read returns                         | **yes (L2)** `vortex.io.max_input_bytes`, one source                                                                              |
| `zzPromote` `maxOps`       | `vortex_stdlib.hpp` (`PromotionBudget{}.maxOps`)                                                                                                   | 65'536         | cells one promotion may mint when the caller names none | **yes (L2)** `vortex.promote.max_cells`                                                                                           |
| epistemic scoring literals | `vortex_stdlib_epistemic_score.cpp` (min traversal work 65'536, work per cycle 64, min bytes 1 MiB, scope depth 32, fields 4096, nested scopes 32) | as listed      | the grant a scoring run is given                        | **yes (L2)** `vortex.epistemic.{min_traversal_work,work_per_cycle,min_bytes,max_scope_depth,max_fields,max_nested_scopes}`        |
| `maxSparkPathSteps`        | `or_parallel.cpp:20`                                                                                                                               | 65'535         | already listed in §1.3                                  | **yes (L2)**                                                                                                                      |
| `ScopedEvaluationLimits`   | `vortex_vm.hpp`                                                                                                                                    | grant-supplied | what one scoped evaluation may spend                    | no row: the grant names it, as `EvaluationBudget` does; the refusal is an enum (`ScopedRefusal::ResourceLimit`), not a keyed stop |
| `scopedEvaluationGrant`    | `vagent/runtime/agent_executor.cpp`                                                                                                                | grant-supplied | vagent's grant (L3's)                                   | left to L3                                                                                                                        |
| `kRecomputeCycleThreshold` | model-switch threshold                                                                                                                             | 10'000         | not a refusal bound; found and not a limit              | none                                                                                                                              |
| `kChunkSize`               | `vortex_stdlib.cpp` (`ioReadFile`)                                                                                                                 | 65'536         | a read buffer's size, not a bound                       | none                                                                                                                              |

### 1.6 vagent (`apps/common/xanadu/vagent/`)

| name                   | where                                               | value                                                                                                                                                                                                                                                                          | bounds                                                                     | setting?                                                                                                                                                                                                               |
| ---------------------- | --------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ | -------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| executor policy        | `executor.cpp:654-1739`, `system_docs.cpp:990-1040` | twelve rows (`vagent.ready_per_message`, `journal_size` 64, `condition_turn_fuel` 256, `max_intentions` 32, `max_timers`, `max_pending` 64, `max_host_deliveries`, `max_clauses_per_predicate`, `max_clauses_per_goal`, `reclaim_deadline`, `max_live_cells`, `compact_every`) | actor turn                                                                 | **dead**: `VagentExecutor` takes a `settingReader` (`executor.hpp:141-144`, `:184-189`) that no caller outside tests supplies (`adapter.hpp:67` default-constructs it), so production always uses the inline fallbacks |
| intention backoff      | `executor.cpp:697`, `:2478`                         | 2 turns                                                                                                                                                                                                                                                                        | retry ladder                                                               | **literal**: no row, no key constant (N=1)                                                                                                                                                                             |
| `CheckLimits`          | `checker.hpp:16-36`                                 | inheritance/purity/resolution work 1M each; expression depth/decl depth/type depth 256; expression nodes, AST nodes 1M; expansion depth 64; splices 10'000                                                                                                                     | checker                                                                    | no (N=10)                                                                                                                                                                                                              |
| `ParseLimits`          | `parser.hpp:14-17`                                  | tokens 1'000'000, depth 256                                                                                                                                                                                                                                                    | parser                                                                     | no (N=2)                                                                                                                                                                                                               |
| `ResolveLimits`        | `resolve.hpp:15-19`                                 | work 1M, expression depth 256, declaration depth 256                                                                                                                                                                                                                           | resolver; **duplicates three `CheckLimits` fields**, one row each, not two | folded                                                                                                                                                                                                                 |
| `ScalarCompilerLimits` | `compiler.hpp:40-45`                                | nodes 65'536, depth 256, static fuel 100'000                                                                                                                                                                                                                                   | scalar lowering                                                            | no (N=3)                                                                                                                                                                                                               |
| entry chain            | `meta.cpp:73`                                       | 16                                                                                                                                                                                                                                                                             | metaprogram entry hops                                                     | no (N=1)                                                                                                                                                                                                               |

### 1.7 Mesh and actors (`vortex/mesh_*`)

| name                   | where                        | value                                                                                                                                                      | setting?  |
| ---------------------- | ---------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------- | --------- |
| `ActorOptions`         | `mesh_actor.hpp:77-82`       | actors 128, mailbox 128, remembered messages 4096, outstanding deliveries 4096, monitors 4096                                                              | no (N=5)  |
| grant output ceiling   | `mesh_actor.cpp:161`, `:265` | 32'768 bytes                                                                                                                                               | no (N=1)  |
| `MeshHostOptions`      | `mesh_host.hpp:76-89`        | requests 128, commands 128, workers per job 16, inbound jobs 128, tick 10 ms, retry 1000 ms, lease 5000 ms, heartbeat 250 ms, attempts 3, worker credits 4 | no (N=10) |
| `JobWorkerOptions`     | `mesh_jobs.hpp:79-93`        | queued 64, retained 1024, program bytes 1 MiB; envelope 16 KiB (`mesh_jobs.cpp:15`)                                                                        | no (N=4)  |
| `MeshTransportOptions` | `mesh_swarm.hpp:22-25`       | metadata timeout 60 s, actor events 256, actor bytes 4 MiB                                                                                                 | no (N=3)  |
| `SyntaxLimits`         | `mesh_evaluator.hpp:33-40`   | bytes 1 MiB, tokens 512, nesting 64 (artifact nodes is the §1.2 row)                                                                                       | no (N=3)  |
| `EvaluationBudget`     | `mesh_evaluator.hpp:24`      | cycles, cells, solutions, output bytes: **grant-supplied**, no default                                                                                     | no row    |
| `ValueLimits`          | `mesh_value.hpp:25-28`       | manifest 4 MiB, payload 64 MiB, operations 65'536                                                                                                          | no (N=3)  |
| `ResultReadLimits`     | `mesh_result.hpp:22-25`      | items 100'000, metadata relations 1'000'000                                                                                                                | no (N=2)  |

### 1.8 ZigZag and the arena (`zigzag/`)

All **yes (L6, §7.7)** unless a cell says otherwise.

| name                      | where                                             | value                                                      | bounds                                               | setting?                                                                            |
| ------------------------- | ------------------------------------------------- | ---------------------------------------------------------- | ---------------------------------------------------- | ----------------------------------------------------------------------------------- |
| `DimensionLookupLimits`   | `arena_limits.hpp` (was `manifold.hpp:63-68`)     | directory cells 4096, spans 4096, bytes 1 MiB, work 16'384 | a dimension-directory lookup                         | **yes** `arena.dimension_lookup.*` (4)                                              |
| `PromotionBudget`         | `arena_manifold.hpp:386-387`                      | 65'536 reachable cells                                     | one promotion                                        | **yes**: the L2 row `vortex.promote.max_cells`; the struct's default now follows it |
| `ArenaPrefixCodecLimits`  | `arena_manifold.cpp` (now `ArenaPrefixLimits`)    | slots 1M, links 4M, content 4M, shadows 1M, dims 100'000   | encode and decode of an arena prefix (hostile input) | **yes** `arena.prefix.*` (5), each with a ceiling of 16 times its default           |
| `RuntimeObjectReadLimits` | `arena_limits.hpp` (was `query_scalar.hpp:36-38`) | root relations 64, mapping work 4096                       | one runtime object read                              | **yes** `arena.runtime_object.*` (2)                                                |
| `materializeFrontier`     | `arena_manifold.hpp:744`                          | 100 steps                                                  | one frontier pre-mint                                | **yes** `arena.frontier.max_steps`                                                  |

Bounds the inventory missed, found by L6 in `zigzag/`:

| name                                                                        | where                                                  | value                                                         | bounds                                                                         | setting?                                                        |
| --------------------------------------------------------------------------- | ------------------------------------------------------ | ------------------------------------------------------------- | ------------------------------------------------------------------------------ | --------------------------------------------------------------- |
| SQLite blob budget                                                          | `sqlite_backend.hpp` (`SqliteOpenOptions::blobBytes`)  | 64 KiB                                                        | bytes of one BLOB value a SQL lens fetches; the rest is cut                    | **yes** `lens.sqlite.max_blob_bytes`, applies at open           |
| SQLite statement slice                                                      | `sqlite_backend.hpp` (`progressSliceMs`)               | 5000 ms                                                       | wall time of one fetch before the statement is interrupted                     | **yes** `lens.sqlite.statement_slice_ms`, applies at open       |
| SQLite busy wait                                                            | `sqlite_backend.cpp` (`kSqliteBusyWait`)               | 250 ms                                                        | wait for another writer's lock                                                 | **yes** `lens.sqlite.busy_wait_ms`, applies at open             |
| `kPgStatementTimeout`                                                       | `pg_backend.cpp:33`                                    | 30 s                                                          | declared "bound remote statements"; **nothing reads it**                       | no: a dead constant (see §7.7)                                  |
| `flat_u32_map`                                                              | `flat_u32_map.hpp`                                     | initial capacity 8, load factor two thirds, `max_size` guards | open-addressing table tuning and overflow guards; the only stop is `bad_alloc` | no: structure, not a bound a user meets                         |
| `manifold_lookup` growth                                                    | `manifold_lookup.hpp:219`                              | first allocation 64                                           | growth step                                                                    | no: same                                                        |
| `compactionSlack`                                                           | `manifold.hpp:189`                                     | 64                                                            | when a slice compacts                                                          | no: a heuristic that bounds nothing a user meets                |
| `allocationLimit_`                                                          | `arena_manifold.hpp:1520`                              | `ephemeralBit` (2^31)                                         | cells in one arena                                                             | no: the cell reference is 32 bits with the top bit a tag (§1.0) |
| `NetStreamRing`, `ConnectionSnapshot`                                       | `net_lens.hpp/.cpp`                                    | 65'536                                                        | a modelled TCP ring, shown as cell data; circular by design                    | no                                                              |
| `KdumpOpsSpool`                                                             | `dim_cap.hpp:119`                                      | 16                                                            | circular crash-record buffer, overwrites by design                             | no                                                              |
| `kDefaultLensPageSize`                                                      | `projection_lens.hpp:39`                               | 64                                                            | a window size every caller passes; refuses nothing                             | no                                                              |
| `kMaxPayloadBytes`, `msize`                                                 | `zz9p.hpp:40`, `:84`                                   | 64 KiB                                                        | the 9P frame (§1.0)                                                            | no: protocol                                                    |
| `kProgressInstructionInterval`, `kInotifyReadBufferBytes`, git/proc buffers | `sqlite_backend.cpp`, `file_watch.cpp`, `git_lens.cpp` | 8192, 4096, 4096                                              | a polling granularity or a read buffer's size                                  | no: tuning, not a bound                                         |

`EffectiveLinkLimits` (`arena_manifold.hpp:159`) is caller-supplied: no row. The arena's own
`setExecutionLimits` (fuel, cells, scratch; `:729`) is **set per call by its owner** (mesh
evaluator, actor, ABI), covered by the §1.2 and §1.7 rows.

### 1.9 Quotation, store, publication, swarm, identity, enfilade

| name                                                | where                                                                                                                            | value                                                                                                                    | setting?                                                                                                                                                   |
| --------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------ | ---------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `QuotationBudget`                                   | `quoted_structure.hpp:105-112`                                                                                                   | cells 10'000, depth 100, op bytes 10 MiB, descriptor bytes 1 MiB, session bytes 50 MiB, proxies 10'000, deadline 5000 ms | **yes (L6)** `quotation.resolve.max_{cells,op_bytes}` (2); the other five fields are declared and **read by nothing**, so they are not rows (§7.7)         |
| `QuotationBuilderConfig`                            | `quotation_builder.hpp:136-138` (the default budget of `recomputePreview`)                                                       | cells 500, depth 50, op bytes 10 MiB                                                                                     | **yes (L6)** `quotation.preview.max_{cells,op_bytes}` (2); depth is read by nothing                                                                        |
| the overlay's preview budget                        | `ui/quotation_builder_overlay.cpp:264` (missed by the inventory)                                                                 | cells 200, depth 10, op bytes 1 MiB, deadline 500 ms                                                                     | **yes (L6)** `quotation.overlay.max_{cells,op_bytes}` (2)                                                                                                  |
| inferred scalar text                                | `scalar.hpp:91`                                                                                                                  | 128 bytes                                                                                                                | no (N=1)                                                                                                                                                   |
| `VerifiedPieceCache`                                | `resolver.hpp:185`                                                                                                               | 4 MiB                                                                                                                    | **yes (L7)** `store.piece_cache.max_bytes`; the cache follows the row at its next insertion                                                                |
| ops reservation                                     | `segmented_ops_spool.hpp:233-243`                                                                                                | 8 GiB (64-bit), floor 512 MiB                                                                                            | no (N=2)                                                                                                                                                   |
| LMDB cache map size                                 | `lmdb_cache.hpp:96`                                                                                                              | 1 GiB                                                                                                                    | **yes (L7)** `store.lmdb_cache.map_bytes`                                                                                                                  |
| session container                                   | `session_container.cpp:615`, `:1746`                                                                                             | decompressed 256 MiB, package file 256 MiB                                                                               | **yes (L7)** `store.session_container.max_{decompressed,package}_bytes` (2), refused by key                                                                |
| publication inbox                                   | `publication_inbox.hpp:61-66`                                                                                                    | manifest 16 MiB, dependency 1 GiB, dependencies 4096                                                                     | **yes (L7)** `publication.inbox.*` (5: the three, and the piece bytes and timeout the inventory missed)                                                    |
| publication outbox/discovery/subscriptions/exchange | `publication_outbox.hpp:100`, `publication_discovery.hpp:35`, `publication_subscriptions.hpp:47`, `link_package_exchange.hpp:38` | retry 2 s; requests 128; poll 30 s, retry 5 s, subscriptions 128, notices 128; retry 2 s, requests 128                   | **yes (L7)** `publication.{outbox,discovery,subscription,link_exchange}.*` (11); the 30 s poll is already the setting `publicationPollSeconds`             |
| swarm                                               | `swarm.cpp:52-54`                                                                                                                | reconnect failures 31, connections 128, remembered peers 128                                                             | **yes (L7)** `swarm.*` (15, with the rendezvous, wait and bencode bounds the inventory missed)                                                             |
| identity                                            | `identity_validation.hpp:27`, `.cpp:29`, `:235`                                                                                  | clock skew 300 s, attestation duration 365 d, hashcash iterations 10'000'000                                             | **yes (L7)** `identity.hashcash.max_mint_iterations` and `identity.actor_queue.*` (4); clock skew and attestation duration are consensus, not rows (§7.10) |
| link UI-adjacent caps                               | `overlay.hpp:292`, `link_discovery.hpp:90`, `link_navigation.hpp:406`, `anchor_lanes.hpp:51`, `shallow_alignment.cpp:10`         | public overlays 10, public packages 10, dismissed ring 5, margin lanes 4, candidate budget 129                           | **yes (L7)** `link.*` (5)                                                                                                                                  |
| transductive view                                   | `view/transductive_view.hpp:38`, `:92`                                                                                           | 100'000 steps, 100'000 per rank                                                                                          | **yes (L7)** `view.transductive.*` (2)                                                                                                                     |
| collaborators visible                               | `ui/xanadoc/collaborator_overlay.cpp:28`                                                                                         | 16                                                                                                                       | **yes (L7)** `ui.collaborator.max_visible` and the 15 s `ui.collaborator.lifetime_ms`                                                                      |

Bounds the inventory missed, found by L7 (all now rows unless noted): the publication piece length
(16 MiB) and download timeout (60 s), the outbox name-refresh (5 s) and catalog-retry (2 s) waits,
the discovery timeout (30 s) and catalog count (64), the swarm DHT packet rate (5 per s),
publication topic count (128) and per-topic connections (16), the reconnect backoff floor (1 s) and
connect retry (250 ms), the rendezvous early window (30 s), early and steady intervals (2 s, 60 s),
the mutable-name retry (2 s), the swarm read and metadata waits (30 s, 60 s), the bencode nesting
depth (128), the identity actor queue (1024 messages, 128 per peer, 16 per tick), and the
margin-lane, alignment-candidate and collaborator-lifetime values of §1.9's own rows. Looked at and
left as constants: see §7.10.

### 1.10 Evidence adapters (`apps/common/xanadu/evidence/`)

First pass (design time): `CaptureLimits` (rows 1000, columns 64, pages 16, bytes 1 MiB, timeout 5
s), `EffectLimits` (timeout 5 s, output 1 MiB, input 64 KiB, fields 4096, grace 100 ms),
`SubscriptionLimits` (7), `CommunicationBounds` (5), `MimeParseLimits` (6), `WorkflowLimits` (6),
`FediverseTransportLimits` (3), `IrcPendingReadBounds` (3), the composer's scan/retain/join values
(6) and the IMAP timeout (1). All **no**.

**1.10a Bounds the inventory missed (found by card L8, all now rows).** The structs above were only
the defaults; the adapters also enforced these as file-level constants or literals, which the grep
for `max*` structs did not meet: the MIME header count (4096) and recipient count (1024); IMAP
message count (100), per-message bytes (1 MiB), total bytes (8 MiB), the control-line cap (1 MiB)
and its timeout ceiling (300'000 ms); the connect timeout (15'000 ms, IMAP and SMTP); the SMTP
timeout (30'000 ms), message bytes (32 MiB), recipient count (1024) and address bytes (4096); the
mail draft's field bytes (1 MiB), reference count (256) and attachment count (256); the Fediverse
connect cap (3000 ms, `min(timeout, 3000L)`); the IRC line, tag, batch-depth, event, read-target,
pending-read, pending-record and pending-byte budgets, its timeout, and the history (100) and
live-read (100) message defaults; the effect and window composers' per-request ceilings in the
controller (window input 10'000, gaps 1000, output 10'000, retain 50'000; the join flags had no
ceiling at all); the window composer's own twelve values (`window.*`, ten rows); the SQL patch
busy-retry cap (1000); the case's reference-dimension cap (4096); and the credential lease ceiling
(15 minutes). Eighty-three rows in all (§7.8).

### 1.11 Who enforces, in one line

VM, closure, guard and frame limits are enforced inside `VortexVM` (a device-free object that takes
them by setter); shape, path and reclaim limits by `VQLEngine`/`Compiler`; the cycle ceilings by
each front end's runner (`QueryExecutor`, `Executor`, `lower::runBlock`, `Compiler::solve`); ABI
limits by `module_runtime.cpp`; everything in §1.7 to §1.10 by the owning option struct at
construction. There is no central place that holds a value, which is why one setting today needs one
host to hand-copy it (`ui/vortex_host.cpp:190-212`).

### 1.12 Count

Rows already seeded: **34** (14 ABI, `vortex.frame.max_depth`, `vortex.logic_max_cycles`, the two
literal host rows, four `vql.*`, twelve `vagent.*`; `vortex.worker_threads` and its kin are tunables
of another kind and not counted). Rows R1 adds, by subsystem (approximate; each group's `N` is
above):

| subsystem                                                       | new rows      |
| --------------------------------------------------------------- | ------------- |
| Vortex VM (§1.1)                                                | 42            |
| ABI leftovers (§1.2)                                            | 2             |
| logic / OR-parallel (§1.3)                                      | 5             |
| VQL (§1.4)                                                      | 18            |
| VPL, vlace (§1.5)                                               | 7             |
| vagent (§1.6)                                                   | 17            |
| mesh (§1.7)                                                     | 31            |
| ZigZag and arena (§1.8)                                         | 13            |
| quotation, store, publication, swarm, identity, view, UI (§1.9) | 42            |
| evidence (§1.10)                                                | 47            |
| **total new**                                                   | **about 224** |

So `system://settings` goes from about 34 limit rows to about 258. Of those, about 45 bound hostile
input or untrusted peers (arena prefix decode, decompression, publication sizes, MIME, identity,
swarm, quotation); §5 gives them their own approval. The count is a floor, for the grep's blind
spot, not a ceiling.

## 2. Naming, types, validation, schema and notes

**Keys.** `<subsystem>.<noun>.max_<thing>` for counts, `...<noun>.<thing>_ms` for durations, as the
existing rows do (`vortex.call.max_fuel`, `vql.shape.max_rules`, `vql.reclaim.trigger_cells`). The
noun is the struct the field sits in, so a reader finds the key from the C++ name: `FrameLimits` ->
`vortex.frame.*`, `GuardLimits` -> `vortex.guard.*`, `LogicalClosureLimits` -> `vortex.closure.*`,
`ScopedChoiceLimits` -> `vortex.choice.*`, `LogicalBindingsLimits` -> `vortex.bindings.*`,
`ProjectionLimits` -> `vortex.projection.*`, `CompilationOptions::Limits` -> `vql.compile.*`,
`ContractLimits` -> `vql.contract.*`, `StaticFunctorProgramLimits` -> `vql.static_functor.*`,
`FrameEligibilityLimits` -> `vql.frame_eligibility.*`, `Executor` cycles -> `vql.run.max_cycles`,
`vpl.run.max_cycles`, `vlace.run.max_cycles`, `vprolog.solve.max_solutions`, `CheckLimits` ->
`vagent.check.*`, mesh -> `mesh.actor.*`, `mesh.host.*`, `mesh.job.*`, `mesh.value.*`; evidence ->
`evidence.<adapter>.*`; the rest by directory (`arena.*`, `quotation.*`, `publication.*`, `swarm.*`,
`identity.*`, `store.*`). Existing odd names are **renamed** (R7, Q5), the old key deleted with no
alias: `vortex.logic_max_cycles` becomes `vortex.logic.max_cycles` and `vortex.cycle_budget` /
`vortex.gc_interval_frames` become `vortex.scheduler.cycle_budget` /
`vortex.scheduler.gc_interval_frames`, all in L0; the flat twelve `vagent.*` rows become
`vagent.executor.*` in L3, because `executor.cpp` reads them by forty string literals that card
rewrites anyway. The cost of a rename is that a user's edited value reverts to the default and that
the old row stays in their store as an unread orphan (nothing deletes it until the deferred prune
pass); the two scheduler rows were never seeded, so only a hand-added row can be orphaned.

**Type and unit.** One schema shape per row: `integer` as every neighbour
(`system_docs.cpp:884-960`), or `float` for a real row (§7.11). Bytes are bytes, not MiB, as
`vortex.call.max_scratch_bytes` is; the notes state the unit and the human size at the default ("16
bytes per slot, 16 MiB at the default" is the model, `system_docs.cpp:886`). Durations are
milliseconds. Booleans are not limits.

**Default = current value, behaviour unchanged.** The default lives once, as the member initialiser
of the struct that holds it (`RuntimeLimits{}` is the model: `runtime_limits.hpp:26`), and the
seeded row's `defaultValues` reads it from there (`system_docs.cpp:884-934`). A `static_assert` per
group that the struct default equals the seeded default is not needed when the seed reads the
struct; the existing `static_assert` at `ui/vortex_host.cpp:173` exists only because
`kVortexLogicMaxCyclesDefault` is a second copy, and the registry below removes that copy.

**Validation.** The catalogue carries types and defaults, not ranges (`vortex-closure-recursion.md`
§8.2); the reader enforces them by ignoring a bad value (`ui/vortex_host.cpp:118-139`, `:141-168`).
Rules, per row, in the registry (§3.1) so they are data:

- `min` 1 for every count, depth, cycle and byte bound: zero would refuse every call
  (`vortex_guard_test.cpp:868` pins depth 0 refused). A time bound's `min` is 0 only where 0 means
  "no wait" by its own contract.
- `max` is the member's own type maximum unless a row states one, as `limit` does with
  `numeric_limits<Field>::max()` (`ui/vortex_host.cpp:149-157`). A row states a `max` only where a
  larger value is meaningless (a 32-bit cell count) or unsafe (native recursion: the shape and parse
  nesting rows, §3.5).
- A relation between rows is stated, not hidden: `vortex.bindings.max_descriptor_records` must be at
  least `max_references + 1` (today `1'000'001` vs `1M`, `vortex_vm.hpp:438`), `vlace` parse nesting
  is derived from expression nesting (`ast.hpp:145`). Derived values get no row; a row that must
  stay ordered with another carries `atLeast = "<key>"`.
- A refused value keeps the default and **says so once**, to the log category and, in a standalone
  program, on stderr; today it is silent, which is the `.unreadable` story's opposite
  (`ui/xanadoc/session.cpp:1697` warns). The editor refusing at write time is approval 4 (approved),
  carded as L0b (§4); until it lands the reader-side refusal stands alone.

**Schema and notes (governance).** `AGENTS.md` and the engine skill require each system xanadoc to
stay bidirectionally xanalinked to a Schema and Purpose page and a Notes page, and "adding a setting
requires a `defaultSettingSpecs()` entry" (`.claude/skills/xanadu-engine/SKILL.md:58`;
`design/system-xanadocs-customization-and-metasystem.md` §6.2, `d.notes` and `d.schemas` ranks). Per
row: `notes` is `Role: <what it bounds> (unit: <u>); <cost at the default>`, the form of the
fourteen ABI rows (`system_docs.cpp:884-960`); `schemas` is
`{expectedTypes {"integer"}, defaultValues {default}}`. A row named "Role: bounds X" with no unit,
or with a default not read from the struct, fails the catalogue test (§4).

## 3. Plumbing

### 3.1 One registry, one struct, no lookup on a hot path

**Refused: the component reads the store live.** `invokeFramePrepared` is hot
(`vortex/vortex_frames.cpp:487`) and the VM is device-free; a per-check store lookup is a cost and a
dependency in the wrong direction (`vortex-closure-recursion.md` §8.2). `VagentExecutor` already
does exactly this per turn with a `std::function` and inline fallbacks (`executor.cpp:184-189`); it
is the one place that reads live, it is dead in production (§1.6), and this note replaces it.

**Chosen: values are copied once into the struct the component already owns.** The VM already takes
`setFrameLimits`, `setClosureLimits`, `setGuardLimits`, `setProjectionLimits`, `setBindingsLimits`,
`setScopedChoiceLimits` (`vortex_vm.hpp:692`, `:783`, `:836`, `:900-908`); `VQLEngine` takes
`setShapeLimits` (`vql_engine.hpp:297`); `VortexStdLib` takes three bounds
(`vortex_stdlib.hpp:445-463`); `VPLEngine` takes `setCycleBudget` (`vpl_engine.hpp:65`). Cost per
check: zero added, the check reads a member it read before. Cost per VM: copying about 130 `size_t`,
about 1 KiB, once; a worker context pays it once at creation.

The new piece is a **registry in the lowest shared layer**, in the single-source-table spirit:

- Each subsystem keeps its limits struct where it is (member initialisers remain the defaults) and
  adds, beside the struct, a `constexpr std::array<LimitRow<Struct>, N>`:
  `{key, member pointer, min, max, unit, notes}`, standard library only, so `vortex/` headers stay
  free of `system_docs` (`runtime_limits.hpp:7` is the model). Keys are string literals there, so no
  `system_docs.hpp` constant is needed per row (the 14 ABI keys, `system_docs.hpp:286-311`, are the
  pattern this replaces).
- `apps/common/xanadu/limits.{hpp,cpp}` (device-free, above `vortex/`, `vql/`, `vagent/`) owns
  `struct EngineLimits` (an aggregate of those structs) and two functions:
  `EngineLimits::fromStore(const Store &) -> EngineLimits` (one `SystemStoreModel::fromStore` pass,
  then one lookup per registry row; ~250 lookups once at startup, estimated tens of microseconds to
  low milliseconds, to be measured in L0) and `seedLimitSpecs() -> vector<SettingSpec>` that
  `defaultSettingSpecs(Settings)` appends. One table drives reader, seeder, notes and test. Adding a
  limit is one line beside the struct.
- `EngineLimits::apply(WorkerContext &)` and `apply(VortexVM &, VortexStdLib &, VQLEngine &, ...)`
  replace the hand-copying in `VortexHost::applyRuntimeLimits`/`applyFrameDepth`
  (`ui/vortex_host.cpp:190-212`); `makeWorkerContext` calls `apply` so a new row cannot be applied
  to the primary VM and forgotten on a worker (the exact fragility DEPTHTAIL fixed by hand).

**Refused: one flat `RuntimeLimits` for all of it.** `RuntimeLimits` is the ABI's own table
(`design/vortex-module-abi.md` §7.8); folding 250 fields into it makes the ABI header the owner of
VPL's cycle count. The aggregate composes it instead.

**Refused: code generation from a schema file.** Two sources for a default is what the
`static_assert` at `ui/vortex_host.cpp:173` was written to police; a generator adds a build step to
a Make tree with no codegen.

### 3.2 How a limit reaches a worker VM or context

`VortexHost` keeps `EngineLimits limits_` (replacing `runtimeLimits`, `shapeLimits`,
`frameMaxDepth`, `logicMaxCycles`), and `makeWorkerContext` applies it at creation
(`ui/vortex_host.cpp:190-201`). Mesh actors and ABI contexts that build their own arenas
(`mesh_actor.cpp:197`, `:328`, `mesh_evaluator.cpp:720`) take their limits from the grant, which is
a request, not a setting; the settings only bound what a grant may ask for (the §1.2 and §1.7 rows),
as `vortex.call.max_*` already does. A limit that changes while a host is running is **applied
live** (R6, Q4). The path already exists and L0 reuses it rather than adding a second one: an edit
to `system://settings` fires the session's system-doc callback, `xuzz` re-reads the store at
`apps/xuzz/xuzz_app.cpp:4246-4250` and calls `VortexHost::loadConfigFromStore`
(`ui/vortex_host.cpp:274`). Today that call re-applies the primary VM's frame depth and the primary
stdlib's two ABI bounds and nothing else: worker contexts keep the values they were made with, the
VQL engine never receives a changed shape ceiling through it (only `setConfig` does,
`ui/vortex_host.hpp:199`), and the logic budget is pushed by hand before each solve
(`ui/vortex_host.cpp:1263`, `:1316`). L0 makes `loadConfigFromStore` call `EngineLimits::apply` on
the primary context, every context in `extraContexts_` and the VQL engine, so a row is live by being
in the registry. The apply runs on the thread that owns the contexts, between runs; a run already in
flight finishes under the limits it started with. Standalone programs read once at start; a REPL
re-reads when the store's version has changed, before each evaluation (card L1, priced by the
open-cost measurement in §7).

### 3.3 Standalone programs

Facts: `vquery`, `vpl`, `vprolog`, `vlace`, `vicon`, `vagent` build their VM, engine or driver
directly (`vquery/main.cpp:414-436`, `vpl/main.cpp:385-387`, `vprolog/main.cpp:575`,
`vlace/main.cpp:177`, `vicon/main.cpp:121`, `vagent/main.cpp:154-206`) and read no settings; only
`VortexHost` does. The author's store is `systemDocDirectory(Settings)` =
`dirname(configPath())/system/settings` (`system_docs.cpp:368-371`), and `configPath()` honours
`XUZZ_CONFIG`, `XUDU_CONFIG`, then `$XDG_CONFIG_HOME/xuzz/config.tsv` (`config.cpp:63-71`). The only
code that opens it is `Session::systemStoreIndex` (`ui/xanadoc/session.cpp:1639`), which **creates
directories, moves an unreadable store aside and writes defaults**: right for `xuzz`, wrong for a
batch tool that must not write the user's config.

**Options priced.**

- **(a) Open the author's store read-only by default.**
  `readSettingsStore() -> std::optional<Store>` in `apps/common/xanadu/limits.cpp`: resolve
  `systemDocDirectory`, return empty if `ops.nodes` and `store.tables` are both absent,
  `Store::load` inside the same typed refusals `Session` lists (`OpsSegmentUnreadable`,
  `StoreTablesUnreadable`), and on any refusal return empty after one stderr warning. **Never
  creates, moves, writes or fails.** Zero user steps: a limit edited in `xuzz` is in force in
  `vquery` the next time it runs. Costs: (i) ambient behaviour, a program's results can now depend
  on a file outside its inputs (mitigation: the repo's tests already run under a sandboxed `XDG_*`,
  `AGENTS.md`; a program prints the non-default limits that shaped a refusal in the refusal text,
  §3.4); (ii) opening a `Store` reserves a large address range (`defaultOpsReservation` 8 GiB, floor
  512 MiB, `segmented_ops_spool.hpp:233-243`), which is cheap on 64-bit and can fail under
  `RLIMIT_AS`, which is the path that falls back to the floor; card L0 must measure open time and
  RSS of a seeded 250-row store before this is accepted, and the design's fallback if it is not
  cheap is a one-pass reader that does not construct a `Store`; (iii) a concurrent `xuzz` appending
  to the same `ops.nodes`: `load` must read a consistent version, which L0 tests by loading while a
  writer appends.
- **(b) `--settings <store>`.** Explicit path, any store, for reproducible runs and tests; useful
  and cheap, but alone it is a flag a user must know to pass, which `AGENTS.md` names a UX finding
  ("a step reachable only by a flag"), and which leaves the common case, "I raised the depth in
  `xuzz`, now `vquery` still refuses", unsolved.
- **(c) Both.** Default (a); `--settings <store>` overrides the path; `--settings ''` (or
  `--no-settings`) forces compiled defaults for a hermetic run. **Recommended.** Discovery works
  with no flag, and the flag is the escape hatch, not the route.

**Absent or unreadable: defaults, never fail.** A missing store is silent (a fresh machine). An
unreadable one warns once and continues on defaults, and does **not** rename it (that is `xuzz`'s
job, and it owns the user's data). An unreadable *explicit* `--settings` path is an error, because
the user named it: the same rule `Session` states for a document the user named
(`session.cpp:1682-1684`).

**Which programs.** Run programs: `vquery`, `vpl`, `vprolog`, `vlace`, `vicon`, `vagent`. Compilers
`vqueryc`, `vplc`, `vlacec`, `viconc`: they compile under shape, path, frame-eligibility, contract
and parse ceilings, so a program that `vquery` accepts under a raised depth would be refused by
`vqueryc` without them; they read too. Each `main` does one thing:
`auto limits = EngineLimits::forProgram(options.settingsPath)`, applies each `--limit key=value`
(R4) with `EngineLimits::set`, then `limits.apply(...)` to what it built; the eleven mains stop
copying defaults. Precedence is command line over store over default. One repeatable generic flag
covers every row, present and future, with no per-row flag to add; a key that names no row or a
value outside the row's `min`/`max` is an error, not a warning, because the user typed it. The
existing `vprolog -m` stays as the short spelling of `vprolog.solve.max_solutions`. `gleditor` is
exempt (own config).

### 3.4 Visibility without a flag

A refusal names its row. Today a depth stop says "activation frame depth limit exceeded"; the
standard text becomes `... (vortex.frame.max_depth = 128; raise it in system://settings)`, built
from the registry key, so the setting is discoverable from the failure, which is where a user meets
it. Each `main` also gets one inspection verb for the same registry (`:limits` in REPLs,
`--show-limits` in runners: prints key, effective value, default, source). The verb is not the route
to a setting, so the flag rule is not engaged.

### 3.5 Limits that protect the native stack

A row that counts depth is native or heap. **Heap** rows count entries of a container the code owns
(`vortex.frame.max_depth`, a heap record, `vortex-closure-recursion.md` §8.2; the choice stack, the
mutation-group stack, the scope stack, an IRC batch stack, the bracket stack of
`mesh.syntax.max_nesting`): their `max` comes from memory, and §7.12 shows the VM one on a stack
that does not move. **Native** rows count the levels of a function that calls itself (or a cycle of
functions): raising one past what the stack holds is a crash, not a refusal. Each native row's `max`
comes from one rule.

**The rule.** The smallest stack the engine runs on is `kNativeStackBytes`, 8 MiB
(`native_stack.hpp`): the main thread on Linux, macOS and Android; the Windows link line
(`-Wl,--stack,8388608`, the default being 1 MiB); and every thread the engine starts, which
`xanadu::StackThread` starts with an explicit 8 MiB whatever the platform's default for a secondary
thread (macOS 512 KiB, Android and Windows 1 MiB, musl 128 KiB) because the engine's own thread
sites run languages (`mesh_jobs`, `mesh_host`, `VortexWorkerPool`). The **margin** is 2, so the
**budget** is `kNativeStackBudgetBytes` = 4 MiB. A native row's `max` is `budget / bytesPerLevel`
(`nativeDepthBounds`), where `bytesPerLevel` is the worst frame set one unit of the row costs at
`-O3`, measured by running the deepest input on a thread whose stack was filled with a canary and
reading how much of it was touched, rounded up (§7.12). A row that bounds hostile input (peers,
mail, packages, lenses) never gets a `max` above its old one: `nativeDepthBounds` takes a ceiling,
and the budget can only lower it. A row whose default alone costs more than the budget would keep
its default as its `max`; today none does.

**What holds it.** `tests/xuzz/native_stack_limits_test.cpp` fails when a unit costs more than
`budget / max`, when a row at its `max` crashes on the main thread (8 MiB limit) or on an 8 MiB
worker, or when the input at `max` is stopped by a different row than the one named. Every refusal
carries the row's key as data.

**Not supported yet.** The wasm build (gleditor and zigzag only, single-threaded, an emscripten
stack of about 64 KiB) runs none of these parsers. A secondary thread the engine does not start (a
library's, a test's) keeps the platform default; none runs language code today.

## 4. Cards

Every card adds rows through the registry only (its own file beside its structs) and one include
line in `limits.cpp`; no card edits another card's rows. Sizes: S under 300 changed lines, M under
900, L more. **Tests in every card**: (1) default preserved: `EngineLimits{}` equals the compiled
defaults and a store seeded with no edits yields them; (2) configured value takes effect: set the
row in a test store, build, and show the bound moves (a program meets the stop at the new value, as
`frame_depth_setting_test.cpp:71-139` does); (3) invalid refused: zero, negative, non-integer and
over-`max` keep the default and warn; (4) catalogue: every registry row has `Role:` notes with a
unit and a default equal to the struct member; (5) standalone program picks up a store value (from
L1 on, per card, §4.2).

| card                  | content                                                                                                                                                                                                                                                                                                                        | size | touches                                                                                                                         |
| --------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ | ---- | ------------------------------------------------------------------------------------------------------------------------------- |
| L0                    | `limits.{hpp,cpp}`, `limit_row.hpp` (the std-only `LimitRow`), `EngineLimits`, `fromStore`, `set`, `seedLimitSpecs`, `apply`, live re-application; migrate the 34 existing rows (renaming three, R7) and delete `VortexHostConfig`'s hand copies; the `readSettingsStore` reader; measure open cost and concurrent-writer read | L    | `apps/common/xanadu/limits.*`, `system_docs.*`, `ui/vortex_host.*`                                                              |
| L0b                   | **built** (§7.3): integer `min`/`max` in `SettingSchemaShape` (approval 4): on-disk version bump, old reader deleted, the editor refuses at write time, the row's notes show the range, taken from the registry's `min`/`max`                                                                                                  | M    | `system_docs.*`, `ui/xanadoc/*` (editor), `tests/xuzz/`                                                                         |
| L1 (**built**, §7.4)  | standalone discovery: `--settings`, default discovery, refusal text names the row, `:limits`/`--show-limits`, `--limit key=value` per-row override (R4), REPL re-read on a changed store version; the ten mains                                                                                                                | M    | `apps/{vquery,vpl,vprolog,vlace,vicon,vagent,vqueryc,vplc,vlacec,viconc}/main.cpp`, `tests/xuzz/`                               |
| L2 (**built**, §7.5)  | Vortex VM structs (§1.1), logic/OR-parallel (§1.3), the four cycle rows (R5) with `vlace` seeded at 100'000'000 and its measurement recorded in §7 (R3), `vprolog` solutions, both arity rows `kMaxRelationArity`/`kMaxProviderArity` (R8)                                                                                     | L    | `vortex/vortex_vm.hpp`, `vortex_stdlib.hpp`, `logic_*`, `or_parallel.*`, `vql/execution.*`, `vpl/execution.*`, `vlace/run_vm.*` |
| L3 (built, §7.9)      | VQL compile and static ceilings (§1.4 rest), vlace nesting, vagent checker/parser (§1.5, §1.6), `intention_backoff`, replace `settingReader`                                                                                                                                                                                   | M    | `vql/compiler.hpp`, `contract_cells`, `static_functor_program`, `frame_eligibility`, `vlace/lower_*`, `vagent/*`                |
| L4 (**built**, §7.12) | native-stack row `max`es: measure and set (§3.5); parser nesting audit for VQL/VPL/vprolog, **and a nesting-bound limit row added to every parser that lacks one** (R9)                                                                                                                                                        | M    | measure, plus the parsers that lack a bound (`vql/parser.cpp`, `vpl/*`, `vprolog/parser.hpp`) and their rows                    |
| L5 (**built**, §7.6)  | mesh and actors (§1.7)                                                                                                                                                                                                                                                                                                         | M    | `vortex/mesh_*`                                                                                                                 |
| L6 (**built**, §7.7)  | ZigZag/arena and quotation (§1.8, the quotation entries of §1.9)                                                                                                                                                                                                                                                               | M    | `zigzag/*`, `quoted_structure.hpp`, `quotation_builder.hpp`                                                                     |
| L7 (**built**, §7.10) | store, publication, swarm, identity, view, UI (§1.9 rest) and the hostile-input class                                                                                                                                                                                                                                          | M    | `publication_*`, `swarm.cpp`, `identity/*`, `session_container.cpp`, `resolver.hpp`, `ui/xanadoc/*`                             |
| L8 (**built**, §7.8)  | evidence adapters (§1.10)                                                                                                                                                                                                                                                                                                      | M    | `evidence/*`                                                                                                                    |
| L9                    | **deferred, manual (R10), not part of this run.** Prune pass: decide, among other criteria, which settings are safe for a user to tweak; merge rows that bound the same resource; delete the dead ones (R1's "prune later")                                                                                                    | S    | after L2..L8 land, by the owner                                                                                                 |

### 4.1 Order and parallelism (two at a time)

L0 first, alone (everything reads its API). Then L1 alongside L2 (L1 touches only `apps/*/main.cpp`
and `tests/`; L2 touches the engine): **no shared file** except `limits.cpp`'s include line, which
git merges. **L0b** (approval 4; it edits `system_docs.*` and the editor, not rows) follows L1 and
L2 and runs alone or beside any card whose files are disjoint, which L3 and L5 are. After that,
pairs by disjoint directories: **L3 + L5** (`vql/`+`vagent/`+`vlace/` vs `vortex/mesh_*`), **L6 +
L8** (`zigzag/`+`quoted_*` vs `evidence/`), then **L7**, **L4** (needs L2 and L3 landed). **L9 is
deferred** (R10): a later, manual pass by the owner, not a card of this run. `system_docs.cpp` is
edited only by L0, because rows come from `seedLimitSpecs`; without that, every card would edit the
one 4070-line catalogue (`system_docs.cpp`) and no pair could run, which is the reason the registry
is not optional.

### 4.2 What "standalone picks up a store value" tests

L1 owns the harness: write a settings store under a sandboxed `XDG_CONFIG_HOME` (the `make` tests
already set `XDG_*`, `AGENTS.md`), set `vortex.frame.max_depth = 600`, run `vlace` on a non-tail
recursion that needs 300 frames, expect success, and the default-config run to be refused with the
row named. Each later card adds one such case for its first row, run through the real program's
`main` entry (so the wiring, not just the struct, is tested).

## 5. Approvals needed (each a core or cross-cutting change)

**All nine approved by the owner, 2026-12-17.** Approval 4 is carded as L0b, because the card table
placed it in no card; approval 5's rename of the flat `vagent.*` rows rides with it in L3 (R7).

1. **A shared `limits.{hpp,cpp}` and the `LimitRow` registry in `apps/common/xanadu/`.** Core: a new
   engine-layer module that every subsystem's limits table feeds, and
   `defaultSettingSpecs(Settings)` changes to append from it. Justification: one table for reader,
   seeder, notes and test; without it 250 rows mean 250 hand-copied reader lines in `VortexHost` and
   250 edits to one file. Refused alternatives in §3.1.
1. **Standalone programs read the author's `system://settings` by default, read-only.** Behaviour
   change for ten programs: results now depend on ambient configuration (§3.3 cost i).
   Justification: R2, and AGENTS.md's no-flag-only-route rule; the alternative, flag only, leaves
   the gap open.
1. **`--settings <path>` and `--no-settings` on the ten programs**, and the refusal text that names
   the row (§3.4), plus a limits-inspection verb in each REPL and runner.
1. **Integer `min`/`max` in the settings schema (`SettingSchemaShape`, `d.schemas`).** On-disk
   change (bump the system-store version, delete the old reader, no shim). Justification: today an
   invalid value is accepted by the editor and silently ignored by the reader, which is a worse
   experience for 250 rows than for 34; with a range the editor refuses at write time and the row's
   notes show it. If refused, the reader-side warn-once in §2 stands alone and the schema is
   untouched.
1. **Settings replace the vagent `settingReader` channel** (`VagentExecutor`, `VagentAdapter`):
   delete the `std::function` and the inline fallbacks, take a `VagentLimits` from `EngineLimits`,
   seed `vagent.intention_backoff`. Core runtime change; fixes a dead feature (§1.6).
1. **`vlace` cycle ceiling semantics.** `cycleBudget` is `min(limit, defaultMaxCycles)`
   (`run_vm.cpp:34-35`); with a row the ceiling becomes the setting, `setCycleLimit` still lowers
   per run, and the derived backing-cell ceiling follows it (`:81-84`, already saturating). A VM
   semantic change, not a default change.
1. **The hostile-input class (about 45 rows)**: decode, decompress, publication, MIME, identity,
   swarm. R1 says yes; the risk is that a setting raises a DoS guard or an identity-validity window
   (clock skew, attestation duration, hashcash iterations). Recommendation: seed them, but give each
   a `max` (a ceiling a setting cannot exceed) and keep `kMax*` identity bounds that are protocol
   (RFC, wire) excluded (§1.0). Needs an explicit yes.
1. **Delete the string-literal reads** (`vortex.cycle_budget`, `vortex.gc_interval_frames`,
   `ui/vortex_host.cpp:63-75`) in favour of registry rows, adding the positive check they lack (a
   negative value wraps through `static_cast<std::size_t>` today).
1. **Presentation of about 250 limit rows**: the settings group tree gains `vortex.*`, `vql.*`,
   `mesh.*`, `evidence.*` and others at depth three; the group UI is a UX surface owned by the
   `xuzz-ui-design` skill. Needs a UX pass, not a code decision here.

## 6. Open questions

1. **`defaultMaxCycles`, 100'000'000.** It was chosen so a lazy recursion finishes
   (`run_vm.hpp:19-24`); with tail calls (DEPTHTAIL) a divergent loop `loop(n) := loop(n)` no longer
   hits a depth stop and runs to the cycle cap instead, so the cap is now the only governor of a
   runaway: minutes of CPU and, per `design/projects/vortex-closure-recursion.md` §8.4, backing
   cells growing until `maxBackingCells` or the call's cell ceiling, which vlace raises to
   `100M x maxLocals` (`run_vm.cpp:81-84`). I have not measured a divergent run's wall time or RSS;
   L2 must, then choose among: keep 100M (behaviour unchanged, the R1 default), lower to 10M and let
   the owner raise the row, or a two-tier "interactive 10M, file run 100M". Recommendation: keep
   100M in the seed (this note's rule: default = current), measure, and decide in L9 with data.
   **Ruling (2026-12-17):** seed 100'000'000, measure in L2 (a divergent `loop(n) := loop(n)` under
   the real `runBlock`: wall time and peak RSS) and record the number in §7. This keeps "default =
   current" and moves the lowering decision from L9 (deferred) to the owner, on data. Cost: until L2
   lands a runaway still spends the full 100M steps.

1. **Per-program overrides.** A row is global to the store. `vprolog -m` and `vquery` flags exist;
   should `--max-cycles` and the like override the row per run? Recommended yes, command line over
   store over default, as `-m` already behaves; but it adds ten flags and L1's scope grows. **Ruling
   (2026-12-17):** yes, every row. The mechanism is one generic repeatable `--limit key=value` (R4)
   over `EngineLimits::set`, not one flag per row, so L1 adds one option to ten mains rather than
   ten. It is checked against the row's `min`/`max` and a refusal is an error. Cost: L1's scope
   grows by the parser and the test per program.

1. **One cycle row or four.** `vql`, `vpl`, `vlace`, and `vortex.call.max_cycles` all say "cycles"
   with defaults 100'000, 100'000, 100M, 100'000. A single `vortex.run.max_cycles` hides that vlace
   needs 1000x; four rows keep today's behaviour. Recommended four. **Ruling (2026-12-17):** four
   (R5). Cost: four rows to keep in step in the catalogue test, and a user raising one expecting the
   others to follow will find they do not; each row's notes name its siblings.

1. **Does an edited limit apply live or at next start?** Today `fromStore` is read at host
   construction; `xuzz` users editing a row get it on restart. A live path needs the hot-path copy
   to be re-applied on a settings-version change; deferred, and the notes must say "applies at the
   next start". **Ruling (2026-12-17):** live (R6). The path is the existing settings observer
   (§3.2); L0 widens what `loadConfigFromStore` re-applies instead of adding a mechanism. Cost: a
   settings edit now does the re-application work on the UI thread (measured in §7), and a run
   already in flight keeps the limits it started with. The sentence "applies at the next start" is
   therefore not in any row's notes.

1. **Rename the odd legacy rows** (`vortex.logic_max_cycles`, `vortex.cycle_budget`, flat
   `vagent.*`) in L9, with the old keys deleted per "no shims"? A user's edited value would revert
   to default; the owner's call. **Ruling (2026-12-17):** yes, with no alias (R7, §2). L0 renames
   `vortex.logic_max_cycles`, `vortex.cycle_budget`, `vortex.gc_interval_frames`; L3 the flat
   `vagent.*`. Cost: an edited value of a renamed row reverts to its default.

1. **The arity limits** (`kMaxRelationArity` 8, `kMaxProviderArity` 5): format-shaped or bound? L2
   decides on reading the call sites; excluded provisionally (§1.0). **Ruling (2026-12-17):** both
   get rows (R8, card L2). Cost: if the table they size is a fixed `std::array`, the row's `max` is
   that array's size until L2 makes it growable; L2 records which.

1. **Parser recursion.** §3.5: are the VQL, VPL and vprolog parsers unbounded on nesting? If so that
   is a defect to card first, then give it a row. **Ruling (2026-12-17):** L4 adds a nesting bound,
   as a limit row, to every parser that lacks one (R9). Cost: card L4 grows from S to M, and each
   new bound needs a measured native-stack `max` (§3.5). **Closed by card L4 (§7.12):** the VQL,
   VPL, vprolog and vicon parsers had no bound and crashed at 20000 nested brackets; each has a row
   now, as do vlace's patterns and types (they shared nothing with its expression bound), the vagent
   front ends' unguarded cycles, VQL shape literals, lens `union:` URIs and JSON config files.

1. **Pruning criteria** for L9: what "never changed" means without telemetry (the settings store has
   edit history through microversions; a user's own history is not ours to read). **Ruling
   (2026-12-17):** deferred (R10): a later manual effort by the owner, which will also decide which
   settings are safe for a user to tweak. Not part of this run.

## 7. Measurements and findings

### 7.1 Card L0 (measured 2026-12-17, `-O3`, 32 hardware threads, quiet machine, three runs)

Source: `tests/xuzz/limits_registry_test.cpp` (`MeasureOpenCostAndReloadCost`,
`AReadRacingASaveSeesAWholeSaveAndWritesNothing`); the numbers are printed, not asserted, except one
ceiling of 500 ms on the open. The store is the seeded settings store plus stand-in rows up to the
258 the design budgets for (`ops.nodes` 355'008 B, `store.tables` 92 B); the 34 rows L0 carries are
a store of 125'312 B.

| what                                                                  | 258 rows        | 34 rows (first run, loaded machine) |
| --------------------------------------------------------------------- | --------------- | ----------------------------------- |
| `readSettingsStore` (private copy, `Store::load`, validity check)     | 3.8 to 3.9 ms   | 1.3 ms                              |
| `EngineLimits::fromStore` over the open store (one model, N lookups)  | 0.77 to 0.78 ms | 0.19 ms                             |
| `VortexHostConfig::fromStore` (registry plus the host's own settings) | 0.87 ms         | not taken                           |
| `VortexHost::loadConfigFromStore` (read, re-apply to 2 contexts, VQL) | 2.1 to 2.4 ms   | not taken                           |
| RSS over 50 opens, one store held                                     | +1.1 to +4.7 MB | not taken                           |
| virtual size with one store held                                      | +9.4 GB         | not taken                           |

Reading: open cost is a few milliseconds at the budgeted size and scales with the store, so a
program pays it once and a REPL can afford it on a changed store version (card L1). The **virtual
size** is the `defaultOpsReservation` the design priced (8 GiB, `segmented_ops_spool.hpp:233-243`):
real, and the fallback to the 512 MiB floor under `RLIMIT_AS` is untested here, so L1 must not
assume a program under a tight address-space limit opens the store. Resident growth is small. The
live reload a settings edit now does is 2 ms, of which the registry is under 1 ms; before L0 the
same call rebuilt the settings model once per `getSetting`, about thirty times, so the reload got
cheaper, not dearer, with every read now on the one model.

### 7.2 Findings that changed the design

1. **`Store::load` must not be pointed at a store another process saves.** `Store::save` opens
   `ops.nodes` with `O_TRUNC` and rewrites it in place (`segmented_ops_spool.cpp:726-747`); `load`
   opens it `O_RDWR | O_CREAT` and, on a file it finds empty, **writes a segment header**
   (`:603-625`). A reader that arrives between the truncate and the writer's first write can
   overwrite the writer's header with a zero node count. §3.3 (a) said "never writes"; that is only
   true if the reader does not call `load` on the live file. `readSettingsStore` therefore reads the
   two files into a private copy (checking their size and mtime on either side of the read) and
   loads the copy, retrying a torn pair eight times five milliseconds apart. Against a writer saving
   300 times in a tight loop, 100 reads gave 0, 0 and 2 refusals after the retries across the three
   runs and never a value no save wrote; a refusal is reported and the defaults stand, which is also
   what an unreadable store gets. A real `xuzz` saves a settings edit once, not 300 times.
1. **A settings store cannot be read without the author's permascroll.** The setting names are spans
   of the user permascroll (`UserPermascroll`), not text in the store: a store loaded with a fresh
   `Store()` read as valid and empty (46 settings written, 0 read). `readSettingsStore` takes the
   permascroll, and the argument-free form opens `PermascrollRegistry::defaultUser()` only after it
   has seen that a settings store exists, because opening that permascroll creates its directory and
   an LMDB cache (`data.mdb`, `lock.mdb`) on a machine that has none. The permascroll's
   `active.primedia` and segments are left byte for byte as found; the LMDB lock file is the
   opener's own bookkeeping and changes.
1. **The live path had two gaps.** `loadConfigFromStore` did not hand a changed shape ceiling to the
   VQL engine (only `setConfig` did), did not reach worker contexts made before the edit, and the
   logic budget was set by hand before each solve at two sites. All three now go through
   `EngineLimits::apply`.
1. **Negative values wrapped.** `vortex.cycle_budget` and `vortex.gc_interval_frames` were cast
   `int64 -> size_t` with no check; they now carry `min` 1 (approval 8).
1. **The editor already refuses a wrong type.** `setSetting` throws on a string written to an
   integer row, so the non-integer case in §2 is reachable only from a hand-edited store; the range
   cases (`0`, negative, above the member type) are not refused by the editor until L0b.

### 7.3 Card L0b (built 2026-12-17, reworked under R11)

`SettingSchemaShape` gained `bounds` (one optional `min`/`max` per expected type). On disk each
bound is a scalar cell posward from the schema type clone on two new dimensions, `d.min` and
`d.max`, beside `d.default`. The range is written once, from the registry's `min`/`max`
(`seedLimitSpecs`); the notes end `; range: <min> to <max>` from the same fields.

- **No version bump and no refusal (R11).** The first build of L0b bumped the shape and moved an old
  store aside; the owner ruled against it. The store tables version (4) is untouched and so is the
  ops segment. `ensureSetting` now refreshes an existing row: it writes the bounds cells (creating
  the dimensions and cells an old store lacks), replaces only the `; range:` tail of the notes, and
  leaves the value alone. The session runs `ensureAllSettings` at start for the UI and settings
  stores. A registry change reaches an already-seeded row by the same path.
- **This bends "bump and refuse", and is not a compatibility shim.** There is no reader for an old
  format: the bounds are derived data, rewritten the way any registry change is, so a store from
  before ranges and a store from before a registry edit are the same case. User values are never
  rewritten.
- **A stored value outside a refreshed range** is kept as stored; the L0 reader refuses it and the
  default applies. The refresh logs one `xuzz.settings` warning naming the row, once per start.
- **Editor.** `validate` (the write path, `updateEntry`/`setSetting`) refuses a value outside the
  bounds:
  `Schema violation for setting 'k': No schema alternative matched (Element 0 (value 0) is below the minimum 1)`
  (or `above the maximum N`). A refused write leaves the store unchanged.
- **Reader.** Model validity at read time checks types only, so one hand-edited out-of-range value
  costs its own row, not the store. Reader and editor take their bounds from the same registry
  fields; a test probes both at each edge. The read-only `readSettingsStore` cannot write and so
  reads the registry's bounds, as it always did.
- **Findings.** (1) Settings stores did not run `ensureAllSettings` at start before (only UI did),
  so rows added by a later card never reached an existing settings store; they do now. (2) L0's
  tests that seeded an out-of-range value through `setSetting` write the value cell directly, since
  the editor refuses it.

### 7.4 Card L1 (built 2026-12-17, branch `l1`)

What exists: `apps/common/xanadu/program_limits.{hpp,cpp}` is the one helper the ten mains call
(`addLimitArguments`, `startLimits`, `ProgramLimits::{open,refresh,table}`, `namingTheRow`,
`takeLimitOptions` for `vagent`, which does not use argparse). Flags on every program:
`--settings DIR`, `--no-settings`, `--limit key=value` (repeatable, checked against the row's
`min`/`max`, the command line wins over the store which wins over the default), `--show-limits`.
`:limits` in the five REPLs (`vquery`, `vpl`, `vprolog`, `vlace`, `vicon`). A REPL stats the store's
two files before each evaluation and re-reads only when they changed (the §3.2 promise; the cost is
a `stat` pair per line). The author's store is only read; absent is silent, unreadable warns once
and runs on defaults, an explicit `--settings` that holds no readable store, a bad `--limit` key, a
non-integer and an out-of-range value are each refused (exit 2) with the flag text and the row
named. `EngineLimits::apply` gained `VortexVM&` and `VortexStdLib&` overloads for programs that
build a bare VM. Tests: `tests/xuzz/standalone_limits_test.cpp`, every case a real child process.

Findings:

1. **The reservation fallback works.** Under `ulimit -v 3145728` (3 GiB) the settings store opens
   and its value is read by `vlace` and `vquery`. `strace` of the child shows the 8 GiB mapping
   refused with `ENOMEM`, then 4 GiB and 2 GiB refused, then 1 GiB granted (`SegmentedOpsSpool`
   halves down to its 512 MiB floor); the same programs without a store need no reservation. This
   closes the untested path §7.1 named.
1. **`vlace` ignored `vortex.frame.max_depth`.** `RunLimits` (`vlace/run_vm.cpp`) overwrote the VM's
   depth with the constant `evaluationNestingBudget` (512), so the §4.2 test as written (store sets
   600, a recursion needing 300 frames passes, the default refuses) cannot hold: 300 frames pass
   under 512 with no store. Now the run uses `max(setting, 512)`: a setting can raise vlace's depth
   but not lower it below its own floor, and the refusal text names the depth in force (512). The
   test uses a 600-deep recursion, refused by default and run under a store value of 700. A setting
   that can also lower it is an L2 decision (R6's semantics note, approval 6).
1. **A refusal names its row** by a table in the helper (`kStopRows`) keyed on the stop's text
   (frame depth, logic cycle budget), because the VM and stdlib messages are core and were not
   changed. Other rows' stops (shape, closure, guard) do not yet name theirs: each card that adds a
   row owns its stop's text, or moves the text into the core, which is a core approval.
1. **A seeded store holds every row**, so `store` would mean nothing: `--show-limits` and `:limits`
   print `store` only for a row whose stored value differs from the compiled default, else
   `default`.
1. **Reach per program.** `vquery`/`vqueryc`/`vpl`/`vplc` apply the frame limits to their VM and
   (`vquery`) the shape limits to the engine; `vprolog` and `vicon` also apply the logic and goal
   bounds to their stdlib; `vlace`/`vlacec` hand them to the `Driver` (`withLimits`); `vagent`
   applies them to its contexts and feeds the `vagent.*` rows through the executor's `settingReader`
   until L3. A behavioural stop is tested for `vquery` (frame depth), `vlace` (frame depth) and
   `vprolog` (logic cycles); the other programs' pickup is tested by `--show-limits`, because their
   registered rows have no stop reachable from a short program.

### 7.5 Card L2 (built 2026-12-23, branch `l2`)

What exists. Fifty-nine rows join the registry (95 in all), each seeded with the value it had as a
constant and each with a `Role: ... (unit: ...)` note. Groups, by the struct that owns them (all
default to the old constant; a row's range is `1` to its member's type, except where noted):

- **VM frame and step** (`vortex_vm.hpp`):
  `vortex.frame.max_{locals_per_frame 4096, descriptor_records 8192, backing_cells 1'048'576, retained_groups_references 1'048'576}`
  beside the existing `max_depth`; `vortex.step.max_{parameter_pipeline 1000, name_bytes 65'536}`;
  `vortex.run.max_cycles 100'000` (what `VortexVM::run` takes when its caller names none).
- **Closure, guard, choice, bindings, projection**: `vortex.closure.*` (11), `vortex.guard.*` (7),
  `vortex.choice.*` (2), `vortex.bindings.*` (9), `vortex.projection.*` (4), at the values in §1.1.
  The three closure rows over the fixed arrays (`max_capture_streams`, `max_applied_streams`,
  `max_metadata_relations`) have max 64, the size of `closureStreamCapacity` and
  `closureMetadataRelationCapacity`.
- **Logic and solver** (`logic_limits.hpp`): `vortex.logic.max_frame_depth 1'000'000`,
  `vortex.logic.max_locals_per_frame 65'536`, `vprolog.solve.max_solutions 100` (`-m` is its short
  spelling for one run), beside `vortex.logic.max_cycles 10'000'000`. A logic solve used to raise
  the VM's frame limits with `max(...)`; it now sets them, so a lower row also lowers the solve.
- **Arity**: `vortex.logic.max_relation_arity 8` and `vortex.logic.max_provider_arity 5`. Neither
  sizes a table (each bounds a lookup loop in `logic_compile_core.cpp` and `logic_relations.cpp`),
  so the rows' max is 255, the opcode operand ceiling, not the 8 and 5 §1.0 feared.
- **OR-parallel**: `vortex.or_parallel.max_cycles 100'000`,
  `vortex.or_parallel.max_path_steps 65'535` (max 65'535: a path is encoded as 16-bit steps).
- **Run cycles, one per language** (R5): `vql.run.max_cycles 100'000`, `vpl.run.max_cycles 100'000`,
  `vlace.run.max_cycles 100'000'000`, and vprolog's is the existing `vortex.logic.max_cycles`. A
  caller that names its own cycles (a Compiler-level `setCycleLimit`) still wins, never above the
  row.
- **vlace depth** (`vlace.eval.max_depth 512`): vlace's own row. `RunLimits` sets the VM's depth to
  it for the run, with no `max(setting, 512)`, so it can go below 512 as well as above, and the stop
  names `vlace.eval.max_depth`, not `vortex.frame.max_depth`. `evaluationNestingBudget`,
  `defaultMaxCycles`, `Driver::limitsInForce` and `kStopRows` are deleted.
- **Misses** (§1.5a): `vortex.io.max_input_bytes 64 MiB` (one source for the two copies; an oversize
  read still returns `nullopt`, as before, so it carries no key), `vortex.promote.max_cells 65'536`
  (`zzPromote`'s default), `vortex.epistemic.*` (6).

How a stop carries its key. `zigzag::BudgetExhausted` gained a constructor taking the row's key and
a sibling `zigzag::LimitExceeded` (a `length_error`) carries one for size stops; both are read
through `zigzag::limitKeyOf(exception)`, which dispatches on the type. `ExecutionResult::limitKey`
(and `Refusal`, and the descriptor errors) carries it as data, set at the throw or return site from
the same constant (`vortex/limit_keys.hpp`) the row is declared with, so a row and the stop that
names it cannot drift apart. `VortexVM::run` takes the caller's cycle key and attaches it to a
cycles stop. The front ends copy it into their own error (`QueryExecutionError`, vpl
`ExecutionError`, vlace `EvalError`/`DriverError`), and `namingTheRow(message, key, limits)` reads
only the key; `kStopRows` and the text match are gone. A stop that raised a limit for its own run (a
logic solve, a vlace run) names the row in force (`FrameLimits::maxDepthRow`). Sample:

```text
Query failed: Exceeded max cycles (vql.run.max_cycles = 3; raise it with --limit or in system://settings)
```

Reworded text: `ACycleStopAndAFuelStopAreToldApartByDataNotWords` and
`NamingTheRowReadsTheKeyAndNeverTheMessage` rewrite the message and show the key unchanged. Two
consumers that decided by text now read data: `isVmFuelFailure` in `agent_executor.cpp` and the
`kVmMaxCycles` compare there and in `reconciler.cpp` (a narrow exception to leaving `vagent/` to L3)
use `ExecutionResult::budgetDimension()` (cycles; fuel, scratch bytes or cells). A logic solve that
ran out of something other than cycles used to be reported as the cycle budget whatever it ran out
of; it now says what it ran out of.

Not keyed, and why. Module ABI `Fault` structs and `ArenaManifold` fuel/cell throws have no row (the
arena is L6); scoped-evaluation refusals are enum-typed; a failed `zzPromote` returns `nullopt`; the
effective-link snapshot cannot say which of its three caps tripped and is attributed to
`vortex.projection.max_snapshot_work`; vicon's stops are compile errors, not VM limit stops.

Measurement (the cycle ceiling, R3). A divergent tail loop
`letrec loop = fn n => loop (n + 1) in loop 0` under
`build/vlace --no-settings --limit vlace.run.max_cycles=N`, `-O3`, load average 3 to 7 (the machine
was otherwise idle):

| cycles      | wall    | peak RSS |
| ----------- | ------- | -------- |
| 1'000'000   | 5.2 s   | 100 MB   |
| 10'000'000  | 51.8 s  | 687 MB   |
| 100'000'000 | 528.9 s | 9.7 GB   |

About 5 microseconds and 97 bytes a cycle, linear. The seed (100'000'000) is therefore nine minutes
and 9.7 GB to refuse a runaway. What comes near it: nothing in the tree. The deepest recursion a
test runs (`count 1500`) takes about 127'000 cycles, 0.1 percent of the ceiling; no vlace test or
sample needs a thousandth of it. **Recommendation, not applied:** 10'000'000 (52 s, under 1 GB)
still has 80 times the headroom of any program in the tree; the owner decides.

VM benchmark (`VortexBenchmarkTest.VMInstructionExecutionRate`, three alternating runs each on the
merge base 1df35cfc and this branch, load average 2, one other test process running): 746'640,
748'661, 721'327 instructions/s before (mean 738'900); 742'390, 737'263, 732'484 after (mean
737'400). No slowdown beyond noise (-0.2 percent): the key is an optional `string_view` beside the
fault, written only on a stop. The memoization and operand-fetch benchmarks agree.

Findings.

1. Both arity limits only bound loops; no table is sized by them (§1.0's caution did not hold).
1. The vlace 512 floor hid a logic floor of the same kind: `FrameLimitScope` raised the VM's limits
   with `max`, so a setting could never lower a logic solve's depth. Both now set.
1. `isVmFuelFailure` and `kVmMaxCycles` matched message text; they read the counter now.
1. Other text-matching of a VM stop in the tree: none found (`zzcore.cpp:20` searches a log). The
   `vql` and `vlace` compile ceilings, `vagent/` and the arena remain L3 and L6.

### 7.6 Card L5 (built 2026-12-22, branch `l5`)

What exists: `apps/common/xanadu/vortex/mesh_limits.hpp/.cpp` holds the 49 `mesh.*` rows in tables
beside their structs (`ActorLimits`, `HostLimits`, `JobLimits`, `TransportLimits`, `SyntaxLimits`,
`ValueLimits`, `ResultReadLimits`, `CheckpointLimits`, `LensLimits`, `CliLimits`, gathered in
`MeshLimits`); `EngineLimits::mesh` registers them. The old option fields and constants are gone,
with no alias (`ActorOptions`, `MeshHostOptions`, `JobWorkerOptions`, `MeshTransportOptions` keep
only non-limit members, plus `ActorOptions::valueOperations`, the VAgent override below).

**Live application.** `meshLimits()` returns the process-wide snapshot (an atomic
`shared_ptr<const MeshLimits>`); every check reads it at the check, never at construction, and
default arguments such as `ValueLimits limits = meshLimits()->value` are evaluated per call. So a
runtime, scheduler, host loop or transport built before an edit sees it on its next check.
`EngineLimits::applyMesh()` publishes the snapshot; `VortexHost::applyLimits()` (every
`loadConfigFromStore`) and `ProgramLimits::layerOverrides()` (every standalone program, open and
refresh) call it. One caveat: the ZeroMQ router `socket_hwm` is fixed when the transport is built;
dealer sockets, made per peer, take the edit. The lens channel stops by state (Disconnected) and has
no error value to carry a key.

**A refusal carries its row as data.** `MeshRefusal` (a `std::string` with a `limit` key),
`ActorFault` (an `ActorError` plus the key; converts to `ActorError`, so code reading the code is
unchanged), `LimitStopError` for decoders that throw, `HostFutureSnapshot::limit` and
`FutureSnapshot::limit` for a failed job. Nothing matches text. The message ends
`(<key> = <value>; raise it with --limit or in system://settings)`. Token and nesting stops of the
four source frontends reach `frontend_runner` as a typed `SourceBudgetStop`.

Rows not in §1.7: `mesh.actor.max_grant_output_bytes` (the hard-coded 32768, three sites),
`heartbeat_interval_ms`, `lease_ms`, `max_heartbeat_samples`, `mesh.job.max_envelope_bytes`,
`mesh.host.worker_credits`, the transport's `max_peer_hints`, `max_dedupe_keys`, `socket_hwm`,
`max_lane_queue`, `max_frames_per_poll`, `mesh.syntax.max_artifact_nesting` (a hard-coded
`min(nesting, 16)`), `max_dimension_name_bytes`, `mesh.result.max_metadata_text_bytes`, the two
checkpoint rows, the two lens rows and the three CLI rows. The floor map added by the VAgent branch
(`ActorOptions::floorOf`) shares `mesh.actor.max_remembered_messages`.

Skipped, on purpose: `suspectPhi` (a threshold, not a bound); wire and format constants (request id
size 128, epoch journal record 256, secret read 129, bencode integer length 20, `kMaxPayloadBytes`,
`kSpoolMerkleLeafBytes`, hashcash difficulty 255, port 65535); the 1024-byte error-text truncation;
`mesh_cli`'s 10 ms poll sleep; the native-stack bounds in `frontend_runner.cpp` (VPL enclosure depth
64, Prolog result 512, Vlace nesting 512), which are L4's.

Findings:

1. **Grant-supplied budgets are not rows.** Evaluation cycles, cells and output bytes come from the
   signed grant and stop inside the VM with the VM's own error text; the mesh layer cannot attach a
   key to them without a core change (L2's question). The grant-output ceiling is a row.
1. **VAgent keeps its own value-operations setting.** `vagent.value_operations` (AgentSettings) used
   to overwrite `ActorOptions::valueLimits.operations`; it now maps to
   `ActorOptions::valueOperations`, which replaces `mesh.value.max_operations` for that runtime.
   Folding the two is a later vagent card.
1. **The grant-output ceiling** is checked on its own after the other grant checks in spawn, resume,
   renew and both upgrades; each returns `NotAuthorized` as before, now with
   `mesh.actor.max_grant_output_bytes` as data. The caller has already passed the authorizer (or is
   local), so this reveals nothing new.
1. **A grant's budget is not a setting.** Mesh evaluation's cycles, cells and output bytes come from
   the signed grant; their stops carry no key
   (`MeshLimitsTest.AGrantsBudgetIsNotASettingAndIsNeverNamedAsOne`), so `namingTheRow` never tells
   a user to raise `vortex.run.max_cycles` for them.
1. **A pre-existing dead function** (`isVmFuelFailure` in `vagent/runtime/reconciler.cpp`) failed
   clang's `-Werror=unused-function` on the merge base; it is removed.

Tests: `tests/xuzz/mesh_limits_test.cpp` (all 49 rows seeded, a snapshot replaced by an edit, source
byte and token stops naming their rows), `mesh_actor_test.cpp` (an edit reaches an existing runtime;
the actor ceiling bites and names its row), `mesh_jobs_test.cpp` (token, retained and queued stops
name their rows), `standalone_limits_test.cpp` (`--show-limits` lists the rows, `--limit`
overrides).

### 7.7 Card L6 (built 2026-12-23, branch `l6`)

What exists. Twenty-one rows join the registry, each seeded with the value it had as a constant and
each with a `Role: ... (unit: ...)` note: fifteen in `arena.*` and `lens.sqlite.*`
(`zigzag/arena_limits.hpp`, `limit_row.hpp` tables beside their structs), six in `quotation.*`
(`quotation_limits.hpp`). `EngineLimits` gained two members, `arena` and `quotation`, and two
publishers, `applyArena()` and `applyQuotation()`, which `VortexHost::applyLimits` (every live
reload) and `ProgramLimits::layerOverrides` (every standalone program, open and refresh) call beside
`applyMesh()`.

| group                      | rows | defaults                                                                                                                                                   |
| -------------------------- | ---- | ---------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `arena.dimension_lookup.*` | 4    | directory cells 4096, content spans 4096, bytes 1 MiB, work 16'384                                                                                         |
| `arena.prefix.*`           | 5    | slots 1M, links 4M, content runs 4M, shadows 1M, dimensions 100'000; each `max` is 16 times its default (approval 7's "a ceiling a setting cannot exceed") |
| `arena.runtime_object.*`   | 2    | root relations 64 (max 255, the opcode operand ceiling), mapping work 4096                                                                                 |
| `arena.frontier.max_steps` | 1    | 100                                                                                                                                                        |
| `lens.sqlite.*`            | 3    | max blob bytes 64 KiB, statement slice 5000 ms, busy wait 250 ms                                                                                           |
| `quotation.resolve.*`      | 2    | cells 10'000, op bytes 10 MiB                                                                                                                              |
| `quotation.preview.*`      | 2    | cells 500, op bytes 10 MiB                                                                                                                                 |
| `quotation.overlay.*`      | 2    | cells 200, op bytes 1 MiB                                                                                                                                  |

`PromotionBudget` needed no row of its own: `vortex.promote.max_cells` (L2) is that row.
`PromotionBudget{}.maxOps` now defaults to the promotion bound in force (the snapshot mirrors the
row, as `artifactNodes` mirrors `vortex.mesh.max_artifact_nodes`), so promotions made by vagent
lineage and image spawn, which name no bound, follow an edit too. `StdLibLimits::promoteMaxCells`
defaults to the new constant `zigzag::kDefaultPromotionCells`.

**Live or at open.** Everything is live except the three `lens.sqlite.*` rows, whose notes say
"Applies to a database opened after the edit": a SQLite connection takes its busy wait when it is
opened and a backend keeps the blob and slice values it was opened with. The rest are read where
they are checked, from a process-wide snapshot (`xanadu::LiveLimits`, `live_limits.hpp`): an arena,
decoder or reader made before an edit sees it at its next check, the way the mesh snapshot works.
The read is one acquire load of a pointer and no lock, so it is usable in a hot function; a
published value is never freed (one struct per edit, a few hundred bytes), which is what makes a
plain reference safe. An arena whose owner called `setDimensionLookupLimits` for a known larger
source keeps those bounds. `DimensionLookupBudget{}`, `RuntimeObjectReadLimits` defaults,
`materializeFrontier`'s default, `resolveQuotations`' default budget and `recomputePreview()`'s
default budget all read the snapshot when the call is made. No row reserves virtual memory: the 8
GiB ops reservation stays as ruled, and nothing in L6 touches it.

**A refusal carries its row as data.** The typed refusals map one to one onto rows, so the key is a
pure function of the value: `limitKeyOf(DimensionLookupRefusal)` and
`limitKeyOf(RuntimeObjectClaimResult)` (the old `ProbeLimitExceeded` split into
`RootRelationsExceeded` and `MappingWorkExceeded` so each says which row). An encoded arena prefix
that is too big throws `zigzag::LimitExceeded` with the key (it was a bare `length_error`);
`decodeArenaPrefix` returns `std::expected<..., PrefixDecodeRefusal>` whose `limit` is the row for a
bytes-too-big refusal and empty for malformed bytes (it was `optional`, which could not say);
`ArenaManifold::prefixLimitStop(mark)` names the row behind `exportPrefix`'s
`ArenaRefusal::PrefixLimitExceeded`; the proxy-collision probe's `BudgetExhausted` names
`arena.dimension_lookup.max_work`. Quotations: `QuotationBudget` carries the keys of the rows its
numbers came from (`cellsLimit`, `opBytesLimit`; empty for a hand-written budget, so a stop at one
names no row it did not come from), `evaluateSelector` reports a `QuotationStop` (state plus key),
`resolveQuotations` returns the `QuotationSkip`s of the quotations a row left unresolved (it
returned `void`, and skipped silently), and `QuotationPreviewState::limit` carries the key of a
preview stop.

**Skipped, on purpose** (§1.8 has each with its location): `flat_u32_map` (initial capacity 8, load
factor two thirds and `max_size` overflow guards are table structure, and the only stop is
`bad_alloc`) and the same growth step in `manifold_lookup.hpp`; `compactionSlack`; the arena's
`allocationLimit_` (the 32-bit cell reference with a tag bit, §1.0); `NetStreamRing` and
`ConnectionSnapshot` (a modelled ring, circular by design); `KdumpOpsSpool` (circular);
`kDefaultLensPageSize` (a window every caller passes, refuses nothing); the `zz9p` frame
(`kMaxPayloadBytes`, `msize`, a protocol, §1.0); polling intervals and read buffers
(`kProgressInstructionInterval`, `kInotifyReadBufferBytes`, the git and proc buffers). Outside L6's
files and left alone: `inferred scalar text` 128 bytes (`scalar.hpp`: it decides which text reads as
a number, so a live edit would change what stored cells mean, and the owner ruled text inference
stays), and `VerifiedPieceCache` (`resolver.hpp`, L7's).

Findings.

1. **`QuotationBudget` declares five fields nothing reads.** `maxDepth`, `maxDescriptorBytes`,
   `maxSessionBytes`, `maxMaterializedProxies` and `deadline` are never read by `evaluateSelector`,
   `resolveQuotations` or the builder; only `maxCells` and `maxOpBytes` are. A row for them would be
   a setting that bounds nothing, so they are not rows. Either enforce or delete them: an owner
   call, not made here.
1. **`kPgStatementTimeout` (`pg_backend.cpp:33`) is a dead constant**, commented "bound remote
   statements", read nowhere. No row, for the same reason.
1. **`resolveQuotations` has no caller outside tests.** Its rows are real (the function is the
   public resolve API and takes the rows when no budget is named), but no program meets them yet.
   The builder preview and the overlay do run in `xuzz`.
1. **The inventory missed the overlay's own budget** (200 cells, 1 MiB, 500 ms,
   `quotation_builder_overlay.cpp`), a tighter set than the builder's default (500 cells, 10 MiB),
   so there are three pairs of quotation rows, not two. L9 can merge them.
1. **Two reads were not keyed.** `readQueryScalar` maps a runtime-object probe stop to
   `QueryScalarReadError::Unreadable` (adding an enumerator would change every consumer's switch),
   and `EffectiveLinkRefusal::LimitExceeded` covers the caller-supplied `EffectiveLinkLimits` as
   well as the lookup rows, so it cannot say which tripped. The SQL backend's errors are plain
   strings (`SqlBackend::fetchNext` returns `expected<..., std::string>`), and a blob over its row
   is cut silently; the three SQLite rows are seeded and applied, but a stop there carries no key.
   Typing that error is an interface change for `SqlBackend`, left to a later card.
1. **`vortex_closures.cpp` and `program_export.cpp` named the runtime-object bounds by literal**
   (`64`, and `max(4096, ...)` as the floor of a derived work bound); both now read the rows.

Measurement. The arena checks are on paths the VM benchmarks touch (`readQueryScalar`, a comparison,
takes its default limits from the snapshot). Five alternating runs of `VortexBenchmarkTest.*`,
`VagentFramesBenchmark.*` and `VortexLogicTest.HighThroughputResolutionBenchmark` on this branch's
base and on L6, `-O3`: every rate within +-3 percent of the base except link allocation (+9
percent), and none lower beyond noise (VM instruction rate 741'700 before, 763'300 after; operand
fetch 82.9 and 127.1 ns before, 84.1 and 130.1 after).

Tests: `tests/xuzz/zigzag_limits_test.cpp` (all 21 rows seeded with their old defaults and notes, an
edit published through `EngineLimits::applyArena`/`applyQuotation`, an existing arena and a fresh
lookup budget following an edit, a lookup that stops at an edited byte row and names it, an arena
prefix refused by export, encode and decode at an edited row with the key as data and a malformed
prefix naming none, a runtime-object read stopping at an edited row, a frontier pre-mint stopping at
an edited step row, the three quotation budgets reading the rows, and a builder preview that stops
at an edited op-bytes row and carries its key), `quoted_structure_test.cpp`
(`theResolveRowsBiteAtAnEditedValueAndTheSkipNamesTheRow`), `limits_registry_test.cpp` (the rows are
in `kMigrated`), `standalone_limits_test.cpp` (`--show-limits` lists them in every program and
`--limit arena.prefix.max_slots=5` takes), and `sqlite_backend_test.cpp` (the blob row at open).

### 7.8 Card L8 (built 2026-12-23, branch `l8`)

What exists. Eighty-three rows join the registry in seventeen groups
(`evidence/evidence_limits.hpp`, each table beside its struct, the keys named once in
`evidence_key`), each seeded with the value its constant held and each with a
`Role: ... (unit: ...)` note that ends "read when a job is made and kept by it; an edit reaches jobs
started after it". `EngineLimits` gained one member, `evidence`, and one publisher,
`applyEvidence()`, called beside `applyQuotation()` by `VortexHost::applyLimits` and
`ProgramLimits::layerOverrides`.

| group                                    | rows | defaults                                                                                                                                                        |
| ---------------------------------------- | ---- | --------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `evidence.capture.*`                     | 5    | rows 1000, columns 64, pages 16, bytes 1 MiB, timeout 5000 ms                                                                                                   |
| `evidence.effect.*`                      | 5    | timeout 5000 ms, output 1 MiB, input 64 KiB (max 512 MiB: a mail submit's input is the whole serialized draft), fields 4096, grace 100 ms                       |
| `evidence.communication.*`               | 5    | records 4096, bytes 8 MiB, string 1 MiB, parts 256, part depth 24                                                                                               |
| `evidence.mime.*`                        | 6    | message 8 MiB, parts 256, depth 24, decoded 8 MiB, headers 4096, recipients 1024                                                                                |
| `evidence.subscription.*`                | 7    | 256, 4096, 256, 64, 4096, 1 MiB, 100'000                                                                                                                        |
| `evidence.workflow.*`                    | 6    | steps 128, dependencies 512, inputs 1024, transitions 10'000, metadata 64 KiB, evidence records 10'000                                                          |
| `evidence.fediverse.*`                   | 4    | pages 16, timeout 5000 ms, header bytes 64 KiB, connect timeout 3000 ms                                                                                         |
| `evidence.irc.*`                         | 11   | line 8192, tag 4096, batch depth 16, events 4096, read targets 256, pending reads 64, records 4096, bytes 1 MiB, timeout 10'000 ms, history 1000, live read 100 |
| `evidence.imap.*`                        | 5    | messages 100, per message 1 MiB, total 8 MiB, timeout 15'000 ms, control bytes 1 MiB                                                                            |
| `evidence.smtp.*`                        | 4    | timeout 30'000 ms, message 32 MiB, recipients 1024, address 4096                                                                                                |
| `evidence.mail_draft.*`                  | 3    | field bytes 1 MiB, references 256, attachments 256                                                                                                              |
| `evidence.mail.connect_timeout_ms`       | 1    | 15'000                                                                                                                                                          |
| `evidence.query.*`                       | 8    | scan 100'000, retain 10'000, metadata 1 MiB, scan bytes 8 MiB, join rows 10'000, key bytes 1 MiB, pairs 1000, work 1M                                           |
| `evidence.window.*`                      | 10   | input 10'000, gaps 1000, gap bytes 1 MiB, key bytes 1 MiB, output 1000, work 1M, scan 100'000, scan bytes 8 MiB, retain 10'000, metadata 1 MiB                  |
| `evidence.sql_patch.max_busy_retries`    | 1    | 1000                                                                                                                                                            |
| `evidence.case.max_reference_dimensions` | 1    | 4096                                                                                                                                                            |
| `evidence.credential.max_lease_ms`       | 1    | 900'000 (15 minutes)                                                                                                                                            |

**The hostile-input rule.** These adapters read untrusted bytes, so every row has a finite `max`:
the larger of 16 times its default (`hostileBounds`, now in `limit_row.hpp`, shared with L6) and the
ceiling the adapter already enforced. The two rows that bound native recursion (MIME part depth and
the communication part depth) use 4 times the default (96) because a deeper tree is a stack risk,
not a memory cost (§3.5, L4 will measure). `min` is 1 for every row (48 for the subscription string
cap and 64 for the IRC line cap, below which no message is representable), so zero or a missing row
never means unlimited. A validator that took a struct from a caller now also checks the upper side
against the row's `max`, so a caller cannot exceed the ceiling by constructing the struct itself;
what zero means in each validator (a finite "none") is unchanged.

**The running-job rule (one rule for every adapter).** A job, session, journal or request takes the
bounds in force when it is made and keeps them to its end: requests are built from
`evidenceLimits()` (`imapRequestInForce`, `fediverseLimitsInForce`, `ircConfigInForce`,
`applyQueryLimitsInForce`, `applyWindowLimitsInForce`), a mailbox read or SMTP submission copies the
rows once at its start, a case reads the dimension cap when it is constructed, a subscription or
workflow journal when it is constructed. An edit therefore reaches the next job, never one in
flight; a capture's bounds are also recorded in the evidence it produced, so what bounded a record
is never lost with the setting. The limit values that the panel prefills (IRC budgets, SMTP timeout,
window and join budgets, history and live-read counts) come from the rows in force when the panel is
made; the user may still type a smaller number per connection (those numbers are recorded in the
case as provenance), and a larger one up to the row's `max`.

**A refusal carries its row, and never the input.** `EvidenceLimitExceeded` (a `length_error`) and
`EvidenceLimitRefused` (an `invalid_argument`) carry `key()`; both are thrown in place of the bare
standard exceptions by MIME, the draft builder, communications, subscriptions, workflow, the case
and the credential lease. `CaptureResult`, `EffectResult`, `QueryCompositionError` and
`WindowCompositionError` carry a `limit` field (`limitKeyOf(code)` for the two compositions), and
`Snapshot::limit` carries the row behind the controller's status so the standalone programs can
print it through `namingTheRow`. A validator that returns text names the row and the numbers (what
the bound is, what was asked) and nothing from the input: no address, credential, host, header or
message text.

**Skipped, on purpose.** Protocol values: the Mastodon page size 40 (the server's cap). Syntax, not
budgets: the host (253), authority (512), network incarnation (256), IRC target and `afterMessageId`
(512), URL (4096), password (65'536), username (4096), mailbox (1024), idempotency key (256) and
name (128) lengths, which validate a field's form. Buffers and polling: process and IRC read buffers
(8192 and 2048), the hash block (16'384), the mail stream buffer (4096), the SQLite progress-handler
intervals (500 and 1000) and the 5 ms busy sleep, the IRC poll slice (100 ms). Defaults of optional
arguments, not bounds: the IRC join lease (300'000 ms) and the panel lease defaults. VQL's
`RelationJoinLimits::maxPolicyBytes` (4096) is card L3's.

Findings.

1. **The controller held its own ceilings.** The window command refused `input` over 10'000,
   `retain` over 50'000 and so on, and the join command accepted any number: two more tables beside
   the structs. They are gone; the ceiling is the row's `max`, so a window request that used to be
   refused for `input=20000` is now accepted up to 160'000, and a join request is now bounded where
   it had no bound.
1. **Mail-gated code is not built here.** gmime and libetpan are absent from the default
   `pkg-config` path, so `mime.cpp`, `mail_draft.cpp` and the real half of `mail_transport.cpp`
   compile as refusing stubs and their tests are filtered out of `xuzz_test`. The three files were
   syntax-checked against the headers under `~/local/usr` with the mail macros defined, and their
   rows are covered by the registry test; no runtime test of the real paths was possible.
1. **Validators that return text carry the key in the text**, not as a typed field (they return
   `optional<string>`); changing them to a struct would touch every caller. The data-carrying forms
   are the exceptions and results above.
1. **Effective behaviour that changed though a default matches.** Ceilings that were absent or equal
   to the default are now the row's `max` (16 times the default, 4 times for the two depth rows):
   capture, effect, workflow, Fediverse, MIME and communication bounds were unbounded (only
   `max_size()`), and are now finite; the IMAP retention ceilings (8 MiB, 1 MiB, 256) and the
   subscription ceilings were the defaults or close to them and are now 16 times. The controller's
   window flag ceilings moved to the row max, while the request default and the panel prefill stay
   at the row default (input 10'000): input 10'000 to 160'000, output 10'000 to 16'000, retain
   50'000 to 160'000; join flags had none. Workflow step and dependency counts and the SMTP timeout
   over the effect limit now throw the keyed `EvidenceLimitExceeded` or `EvidenceLimitRefused`
   instead of `invalid_argument`. The panel's IRC history prefill stays 100 (the live-read row)
   though `IrcHistoryRequest::limit` defaulted to 1000.
1. **A SMTP submit's input bound had to be raised.** `evidence.effect.max_input_bytes` bounds the
   serialized draft for a mail submit, which is as large as the SMTP message cap (32 MiB), so its
   `max` is 512 MiB rather than 16 times 64 KiB.

Tests. `tests/xuzz/evidence_limits_test.cpp`: `EveryRowIsFiniteReadsOnJobStartAndNamesItsUnit`,
`EveryRowsGetAndSetReachTheLiveStruct`, `AnEngineLimitsEditReachesTheProcessCopy`,
`ACaptureStopsAtTheEditedRowAndNamesIt`, `ASourceOverTheRowCeilingIsRefusedWithoutItsText`,
`AnEffectOverTheRowCeilingIsRefusedWithoutItsText`, `AnIrcConnectionOverTheCeilingNamesTheRowOnly`,
`AnIrcConfigTakesTheRowsInForceWhenItIsMade`, `AnImapRequestOverTheCeilingNamesTheRowOnly`,
`AnImapRequestIsMadeFromTheRowsInForce`, `AnSmtpTimeoutOverTheCeilingNamesTheRowOnly`,
`AFediverseReadTakesTheRowsInForceAndRefusesOverMax`, `AJournalKeepsTheBoundsItWasMadeWith`,
`AJournalOverTheRowCeilingIsRefusedByKey`, `QueryAndWindowRequestsTakeTheRowsWhenMade`; and
`LimitsRegistryTest.TheRegistryHoldsExactlyTheMigratedRows` and
`EveryMigratedRowIsSeededWithItsOldDefaultAndKey` now list all eighty-three, each value written from
the code before L8.

### 7.9 Card L3 (built 2026-12-23, branch `l3`)

**What changed.** Four groups of rows, all seeded at today's value and read where they check (the
`LimitSnapshot<T>` of `limit_snapshot.hpp`, written by `EngineLimits::applyLanguages()` beside
`applyMesh()`):

- VQL compile and static ceilings (§1.4 rest): 18 `vql.compile.*`, `vql.contract.*`,
  `vql.static_functor.*`, `vql.frame_eligibility.*`, `vql.functor_capture.*`,
  `vql.shape.max_follow_depth`, `vql.join.max_policy_bytes`. A stop carries its key
  (`CompilationResult::limitKey`, `QueryExecutionError::limitKey`, `LimitedInvalidArgument`);
  `vqueryc` prints it with `namingTheRow`.
- vlace (§1.5): `vlace.expr.max_nesting` (the parser's bound is twice it),
  `vlace.run.max_closure_values`, `vlace.run.max_closure_environment_cells`; `ParseError`,
  `TypeError` and `DriverError` carry the key.
- vagent original front end (§1.6): the twelve flat rows renamed `vagent.executor.*` with no alias,
  plus `intention_backoff_turns` (seeded), `max_intention_faults`, `send_retries`,
  `send_retry_interval_turns`, `maintain_backoff_turns`, the four meta-register bounds,
  `default_turn_cycles` and `max_turn_cycles`; `vagent.parse.*` (2), `vagent.check.*` (10, the
  resolver reads the checker's three), `vagent.compile.*` (3), `vagent.meta.max_entry_chain`,
  `vagent.inlang.*` (2), `vagent.image.cache_limit`. `settingReader` is gone (approval 7): the
  executor reads the snapshot each turn, a test may pin its own. `Diagnostic::limitKey` is printed
  by `vagent` with `namingTheRow`.
- vagent runtime and cluster: 16 `vagent.runtime.*` (parser nesting 200, host event rounds, timer
  catch-up, tracked floors, message value bytes, cancelled, rebase answers, pending device reports
  and settles, peer budgets, health grants, local grant ceilings) and 8 `vagent.cluster.*`. These
  were missed by §1. `kLocalMaxOutputBytes` is `mesh.actor.max_grant_output_bytes`, not a row.

**Shared rows.** Both front ends read `vagent.executor.ready_per_message`, `compact_every` and
`send_retries`. `compact_every` had two defaults (registry 0, `AgentSettings` 64); it is one
registry row at 0 (off), which is what the original executor effectively did: it read
`vagent.compact_every` with a fallback of 0, so it never compacted unless a store held the key.
BASEFIX reversed an earlier ruling of 64 here, because moving a limit into the registry must not
change effective behaviour. The seeded setting, the user guide, `design/vagent-agent-language.md`
and `SystemDocsTest.VagentSettingsSeedWithDesignDefaults` all say 0 (off).
`AgentSettings::compactEvery` keeps 64 only as the in-code fallback of an `AgentSettings` built from
a store without the key. `send_retry_interval` and `maintain_backoff` mean seconds in the runtime
and turns in the original executor, so they stay two rows (`*_turns`).

**Overlap.** `vagent.value_operations`, `AgentSettings::valueOperations` and
`ActorOptions::valueOperations` all meant `mesh.value.max_operations` (65536); the copies are
deleted and checkpoint, fetch and resume read the mesh row live.

**Epistemic (owner ruling 2026-12-22).** 44 integer members of `EpistemicLimits` and ten adapter
bounds (`vagent.epistemic.max_sources`, `max_candidates`, `epistemic_*`) are registry rows under
their documented keys; `EpistemicLimits` stays the typed view, `AgentSettings::fromModel` and
`AdapterLimits::fromModel` read it from `EngineLimits::fromModel`, `validate()` keeps the relations,
and `ProgramLimits::open` refuses a `--limit` set that breaks one, naming a row. Ranges come from
the same `kMin*`/`kMax*` constants `validate()` uses, so the settings editor now refuses an
out-of-range value instead of the loader dropping the whole block. Hand-written specs and key
constants are deleted. Left, with reason: the wire decode bounds (`kMaxWireDepth`, `kMaxWireNodes`,
`kMaxEventIdBytes`, `kMaxObservationNameBytes`, `kMaxObservationSignedBytes`) and the estimator
series constants, because they are persisted-format or digest-affecting.

**Moved after review.** Four of the integer `vagent.*` settings that were not epistemic are rows
now, under `vagent.runtime.*` with no alias: `belief_event_depth` (16), `condition_fuel` (1000),
`max_instructions` (10'000'000) and `admission_pause_ms` (30'000, range 1'000 to 600'000 from the
constants the clamp uses). `AgentSettings::fromModel` and `LocalHost::Options::fromModel` read them
from `EngineLimits::fromModel`; the struct defaults and the compiler's defaults read the live
snapshot. Three duplicated an existing row and were deleted, not moved: `vagent.max_actors`,
`max_mailbox` and `max_deliveries` meant `mesh.actor.max_actors`, `max_mailbox_messages` and
`max_outstanding_deliveries` (same defaults 128, 128, 4096) and no code read them. Nothing stays out
for a persisted-format reason. The compiled settle depth and condition fuel are baked into an agent
when it is instantiated, as they were.

**Real-valued settings** were left out of this card because the registry held only integers; card
REALROWS (§7.11) moved them in.

**Dead rows left for card L9's prune pass** (each is a registry row that no code reads):
`vagent.executor.max_timers`, `max_host_deliveries`, `max_clauses_per_predicate`,
`max_clauses_per_goal`, `reclaim_deadline` and `max_live_cells`. Also for L9: the seconds and
milliseconds rows for backoff and retry (`vagent.maintain_backoff` and `_ms`,
`vagent.send_retry_interval` and `_ms`) say the same thing twice.

**Findings.** The turn's scratch allowance is `initial scratch + mesh.actor.max_grant_output_bytes`;
the executor's upgrade path now reads that row and the local-grant rows instead of literals (no
value changed).

### 7.10 Card L7 (built 2026-12-23, branch `l7`)

What exists. Fifty-five rows join the registry, each seeded with the value its constant held
(written by hand from the code before L7 into `LimitsRegistryTest` `kMigrated`, from
`git show limits-int:<file>`) and each with a `Role: ... (unit: ...)` note. Each area has a std-only
header beside its structs, the way L6 did it: `store_limits.hpp` (4), `publication_limits.hpp` (17),
`swarm_limits.hpp` (15), `identity/identity_limits.hpp` (4) and `interaction_limits.hpp` (15;
`publication_limits.hpp` is 17 with the link-key cap). Each has a snapshot (`LiveLimits<T>`), a
`Scoped...Limits` for tests, and one publisher, `EngineLimits::applyStoreAndNetwork()`, which
`VortexHost::applyLimits` and `ProgramLimits::layerOverrides` call beside `applyEvidence()`.
`EngineLimits` gained five members (`store`, `publication`, `swarm`, `peerIdentity`, `interaction`).
The old constants are deleted, with no aliases.

| group                                      | rows | notable defaults                                                                                                                                                                                                                                                         |
| ------------------------------------------ | ---- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `store.*`                                  | 4    | session package and decompressed bytes 256 MiB each, piece cache 4 MiB, LMDB map 1 GiB                                                                                                                                                                                   |
| `publication.*`                            | 17   | inbox manifest 16 MiB, dependencies 1 GiB and 4096, requests 128, retries 2 s and 5 s                                                                                                                                                                                    |
| `swarm.*`                                  | 15   | connections 128, reconnect failures 31, early window 30 s, bencode depth 128 (max 512)                                                                                                                                                                                   |
| `identity.*`                               | 4    | Hashcash mint 10'000'000 iterations, actor queue 1024, 128 per peer, 16 per tick                                                                                                                                                                                         |
| `view.*`, `link.*`, `ui.*`, `vagent.run.*` | 15   | steps 100'000, overlays 10, packages 10, dismissed 5, lanes 4, candidates 129, 16 collaborators for 15 s, reader preferences 128 choices, 4096 enabled anchors, 64 KiB, host query solutions 50, duplicate promotion 1000 operations, `vagent run` default turns 100'000 |

When an edit applies. A service (the inbox, outbox, discovery, subscriptions and link exchange)
reads its rows when it is made, and the row's note says so; the swarm reads its limits as it checks
or, for the libtorrent pack, when the session is made. The piece cache, bencode depth, session
container, Hashcash mint and the interaction rows read the snapshot where they check, so an edit
applies at the next check.

Hostile-input rows have a finite maximum, the larger of 16 times the default and today's ceiling (4
times for the bencode depth, so 512), and 0 never means unlimited. A refusal carries its key as
data: `LimitStop` (`limit_stop.hpp`) and its `limitKeyOf`; `SessionValidationError` gained
`DecompressedTooLarge` and `PackageTooLarge` (they were `CorruptArchive`, and the file now says what
was refused); inbox status gained a `limit` field; the two "unreadable" exceptions of the
subscription and exchange stores carry the key; the Hashcash refusal in `mesh_cli` names its row;
the actor queue, which returns a bool, keeps a per-key refusal tally
(`IdentityNetworkController::actorQueueRefusals`). A lowered row never changes data: a subscription
or exchange store holding more than the row allows stops opening with the row named and every record
kept on disk (tested byte for byte).

Effective behaviour that changed though the default matches. The piece cache follows its row at each
insertion (it held a fixed member). The session container's two size refusals no longer say
"corrupted". The retained-manifest check of the inbox and the load-time refusals of the subscription
and exchange stores now name the row.

Skipped, and why. Consensus or validation rules, which two peers must agree on: clock skew 300 s,
attestation duration 365 d, voter age 30 d, the Hashcash difficulty, the invoice lifetime, the field
widths of `identity_layout.hpp` and the caps of `actor_wire.cpp`. The link-package and
author-catalog validity caps (links 4096, scrolls 256, publications 128, salt 64, title 1024, keys
256, the 512 KiB package and catalog sizes, 1024 entries), because peers must agree on what a valid
package is. Persisted and wire formats, each checked in the code: the 4096-byte scroll name and
8192-byte descriptor of a foreign-op handle (`foreign_op_handle.cpp`), because the handle's layout
is stored in cells and read back by every build, so a lower cap would reject handles another peer
wrote; the 4096 segments of a microversion id (`binary_ops.cpp` `readMicroversionId`), because it
decodes the on-disk and wire op identity that every peer must read the same; the 1 MiB subscription
record, because it is the persisted record's own format. Not format, so rows: the reader's
preferences bounds (`link.reader.*`, 3) and the request key cap
(`publication.discovery.max_link_keys`, which the saved request is also checked against, so a
lowered row stops the exchange store opening with its record kept). The interactive host's query cap
and duplicate promotion cap, and `vagent run`'s default turns, are rows too
(`ui.query.max_solutions` 50, `ui.duplicate.max_promote_ops` 1000, `vagent.run.default_turns`
100'000); `vortex.logic.max_solutions` (100) is not used for the host, so that no default moved.
`agent_tui.hpp:80` (`maxSolutions` 50, the vagent terminal UI) is L3's. Layout, so not rows: the
native IPC ring (1 MiB, `vagent/native/ipc.hpp:19`) and frame (64 KiB, `ipc.hpp:20`) sizes. Tuning,
so not rows: the 250 ms poll cap in both vagent mains, the 1 ms usleep in `ipc.cpp:208`, and the 10
ms and 20 ms usleeps in `supervisor.cpp:553,558`. Also skipped: the 128-byte inferred scalar text
(owner ruling: inference stays), the 8 GiB ops reservation (owner ruling), the enfilade structural
constants, the `store_stream` block, the transcopyright crypto sizes, and the native-stack depths in
`frontend_runner.cpp` (L4). Tuning granularities: the swarm pump (1 s), alert wait (50 ms) and
outbox worker wait (50 ms). The subscription poll (30 s) is already the setting
`publicationPollSeconds`.

Approval 9, the presentation. `system://settings` opened in xuzz was one flat list of about 3400
accessibility nodes. `settings_outline.hpp` builds, from `SystemStoreModel`, an outline of headed
groups (the dotted path, the counts of settings and subgroups, and for each top-level group a
sentence of purpose, written once in `kGroupPurposes`). `ZigzagVisualizer::describe` announces a
settings store as nested `Group` nodes with those headings, moves each setting's cell into its group
(a node has one parent), and appends the setting's name and notes (with the range) to the cell's
label. The `Cell #N:` text and the Click and Focus actions are unchanged, and any other store is
described as before. Checked headless with `xuzz --system-doc settings --dump-a11y`: every top-level
group appears, including all five of L7's. The "Schema and Purpose" page keeps its text (it is the
user's data).

Tests. `L7LimitsTest.ABencodeDepthRowBitesAndTheStopNamesIt`,
`ASessionPackageRowRefusesAnOversizeArchiveByKey`, `ThePieceCacheFollowsItsRowAtTheNextInsertion`,
`TheHashcashMintRowBoundsTheSearch`, `TheMarginLaneRowIsTheDefaultOfTheLaneAssigner`,
`EveryNewRowHasAFiniteMaximumAndTheDefaultInsideIt`, `AnEditedL7RowReachesTheProcessSnapshot`;
`PublicationInboxTest.AnEditedRowBoundsTheDownloadAndTheStatusNamesIt`;
`PublicationSubscriptionsTest.ALoweredRowRefusesToOpenAndLeavesTheStoreIntactOnDisk`;
`StandaloneLimitsTest.ShowLimitsListsTheL7RowsWithTheirDefaults`; `SettingsOutlineTest.*` (three);
and `LimitsRegistryTest.TheRegistryHoldsExactlyTheMigratedRows` and
`EveryMigratedRowIsSeededWithItsOldDefaultAndKey` now list all fifty-five.

### 7.11 Card REALROWS (built 2026-12-23, branch `realrows`)

**Real rows.** A row has one type, integer or real, with default, min and max of that type
(`limit_row.hpp`: `limitRow<&S::intMember>` and `realRow<&S::doubleMember>`; a real row's default is
read from the member's initialiser, so it is bit-identical to the number it was). Nothing is scaled
and nothing is converted silently: an integer row refuses `1.5` (and a whole real such as `64.0`), a
real row accepts `2` as `2.0`, and an integer too large for a double to say exactly is refused.
`nan`, `inf` and any text with trailing characters (`0.5x`, `12abc`, `0,5`) are refused everywhere a
number is read: `--limit`, the settings editor, the store reader. Reading and printing go through
`limit_number.hpp` (`std::from_chars` and `std::to_chars`), which never consults the locale and
prints the shortest text that reads back to the same bits; `--show-limits`, `:limits`, the notes'
`range:` text and every message use it, so a printed limit is the number that was held (`denorm_min`
prints `5e-324`).

**On-disk shape: unchanged.** A schema's `d.min` and `d.max` cells are scalar value cells, and a
scalar cell already holds a double (defaults do). A real row stores its bounds as double cells on
the same two dimensions, under the type `float`; an integer row stores int64 cells as before. No
dimension, no version bump and no reader change beyond reading a double where an int64 was read.
`SettingSchemaShape` gained `realBounds` beside `bounds`; the editor, the refresh of stored min/max
(`refreshBounds`) and `EngineLimits::load` handle both.

**Moved in (12 rows, the old channel deleted).** The seven real-valued epistemic thresholds,
`vagent.epistemic.suspect_fraction`, `time_suspect_fraction`, `freeze_majority`,
`gate_suspect_fraction`, `gate_fault_fraction`, `gate_slow_fraction` and `clock_repair_fraction`;
`vagent.renew_fraction`, `vagent.maintain_backoff` and `vagent.send_retry_interval` (seconds); and,
because they say the same spacings in milliseconds and were the last integer `vagent.*` settings
outside the table, `vagent.maintain_backoff_ms` and `vagent.send_retry_interval_ms`. The hand specs,
the key constants and the `getDouble` reads in `AgentSettings::fromModel` and
`AdapterLimits::fromModel` are gone. A range open at an end (a fraction above 0, a lease fraction
below 1) is the inclusive range from the smallest real above 0 or the largest below 1; the relations
between rows (a gate fault fraction above the suspect fraction) stay in `validate()`. The
milliseconds win over the seconds when they are not at their default, as before. Defaults, wire
values and replay: the defaults are the member initialisers, and a seeded store gives them back bit
for bit (`RealRowsTest.EveryDefaultIsTheCompiledInNumberBitForBit`), so the epistemic wire values
(`WireValue::real(settings_.epistemic.*)`) are unchanged.

**Rename.** Every `vagent.epistemic_*` key is `vagent.epistemic.*` with no alias (the rows, the
docs, the user guide, the tests). `vagent.max_sources` and `vagent.max_candidates` are
epistemic-only limits (members of `EpistemicLimits`), so they are `vagent.epistemic.max_sources` and
`vagent.epistemic.max_candidates` too. A value saved under an old key stays in the store as a row
nothing reads; every standalone program warns once at start (`unknownVagentKeys`, on stderr) and
`xuzz` logs one `xuzz.limits` warning at launch, naming each such `vagent.*` key and never its
value, and neither changes the store nor guesses the new name. Unknown keys were not reported
anywhere before.

**`AgentSettings` defaults (merge with BASEFIX).** `compactEvery`, `readyPerMessage`, `sendRetries`,
`maintainBackoff`, `sendRetryInterval` and `renewFraction` now take their defaults from the registry
rows, so one source says each value. The only one that differed was `compactEvery` (in-code 64, row
0, now 0 for an empty store); the others were equal.

### 7.12 Card L4 (built 2026-12-23, branch `l4`)

**What it did.** It measured the native stack every recursive row costs, set each row's `max` from
the rule of §3.5, bounded every parser that recursed on its input without a bound, and closed the
refusals that named no row. The measurement is a test, not a note:
`tests/xuzz/native_stack_limits_test.cpp` runs each case's deepest input on a thread whose stack is
canary-filled (`tests/support/native_stack.hpp`), reads the bytes touched, takes the slope between a
row set to 40 and to 120 (so the entry point's fixed cost drops out) and takes the larger of the
last accepted input and the first refused one (the checker runs on an input the resolver then
refuses).

**Crashes a user could reach at the defaults before this card** (8 MiB main thread, exit 139,
reproduced with `build/vquery`, `vpl`, `vprolog`, `vicon`, `vlace` on a source of open brackets):

| front end                | input                                                                                                                            | first crash                                 |
| ------------------------ | -------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------- |
| VQL, VPL, vprolog, vicon | `(((...1...)))` and the other nesting forms; no bound existed                                                                    | about 20000 deep                            |
| vlace                    | `case 1 of ((((x)))) => x`, `type T = ((Int))`, `x : x : ...` (patterns and types shared no bound with expressions)              | about 50000 deep                            |
| vlace, row raised        | `--limit vlace.expr.max_nesting=100000000`, `--no-typecheck`: the row's `max` was int64                                          | 5000 deep                                   |
| vagent                   | `pattern()` and the `action/operand/primary` cycle, the runtime's `parsePostfix/parsePrimary/parseFor` cycle, had no depth guard | found by call-graph SCC, not run to a crash |
| VQL                      | shape literals (`{ +d.n: { ... } }`) had no guard of their own                                                                   | same                                        |
| lens URI, config file    | `union:union:union:...`; a JSON config of open brackets                                                                          | same (frames 440 and 392 B); now bounded    |

The threads the engine starts (`mesh_jobs`, `mesh_host`, `VortexWorkerPool`) ran on the platform's
default: 8 MiB on glibc, 512 KiB on macOS, 128 KiB on musl. vlace's own default parse bound (twice
`vlace.expr.max_nesting`, 2000 levels at 2.8 KiB, 5.7 MiB) could not have held on any of the smaller
two; it fit the glibc worker with a margin under 2. Now every such thread is a
`xanadu::StackThread`, 8 MiB explicit.

**Heap or native, row by row.**

| row                                                                                                                                                                                                                                                          | kind   | evidence                                                                                                                                                          |
| ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ | ------ | ----------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `vortex.frame.max_depth`, `vortex.call.max_depth`, `vlace.eval.max_depth`                                                                                                                                                                                    | heap   | a vlace non-tail recursion 100 and 400 deep touch the same native stack (`VmFrameDepthCostsNoNativeStack`); `closure_self_test.cpp` already runs depth on 256 KiB |
| `vortex.logic.max_frame_depth`, `vortex.choice.max_depth`, `vortex.guard.max_mutation_group_depth`, `vortex.abi.max_scope_depth`, `vortex.epistemic.*_scopes`, `vagent.epistemic.*`, `evidence.irc.max_batch_depth`, `evidence.communication.max_part_depth` | heap   | each is the size of a container or a loop counter (`vortex_vm.cpp:3123`, `irc_transport.cpp:972`, `communications.cpp:290`)                                       |
| `mesh.syntax.max_nesting`                                                                                                                                                                                                                                    | heap   | feeds `checkTokenBudget`, a `vector<char>` of open brackets                                                                                                       |
| the rows below                                                                                                                                                                                                                                               | native | measured                                                                                                                                                          |

**Native rows** (`-O3`; B/unit is the worst case measured over the shapes named; "declared" is the
number written in the row's `nativeDepthBounds`, at least the measured one; at max is measured bytes
times `max`, against the 4 MiB budget).

| row                                    | worst shape measured     | B/unit | declared | default | old max | new max |   at max |
| -------------------------------------- | ------------------------ | -----: | -------: | ------: | ------: | ------: | -------: |
| `vql.parse.max_nesting` (new)          | closure `\($x){return(`  |   1973 |     2560 |     256 |       - |    1638 | 3.08 MiB |
| `vql.frame_eligibility.max_depth`      | closure                  |    789 |     1024 |     256 |   int64 |    4096 | 3.08 MiB |
| `vql.shape.max_depth`                  | shape literal            |   3457 |     4096 |     128 |   int64 |    1024 | 3.38 MiB |
| `vpl.parse.max_nesting` (new)          | paren                    |    737 |      768 |     256 |       - |    5461 | 3.84 MiB |
| `vprolog.parse.max_nesting` (new)      | list                     |   2433 |     2560 |    1024 |       - |    1638 | 3.80 MiB |
| `mesh.result.max_prolog_nesting` (new) | term (parse-dominated)   |   2177 |     2560 |     512 |   const |    1638 | 3.40 MiB |
| `vicon.parse.max_nesting` (new)        | `if`                     |   2081 |     2304 |     256 |       - |    1820 | 3.61 MiB |
| `vlace.expr.max_nesting`               | paren                    |   3425 |     4096 |    1000 |   int64 |    1024 | 3.34 MiB |
| `mesh.result.max_vlace_nesting` (new)  | list spine               |    369 |     1024 |     512 |   const |    4096 | 1.44 MiB |
| `vagent.parse.max_depth`               | paren                    |   2321 |     5120 |     256 |   int64 |     819 | 1.81 MiB |
| `vagent.compile.max_depth`             | `1 + 1 + ...`            |   4145 |     5120 |     256 |   int64 |     819 | 3.24 MiB |
| `vagent.runtime.parse_max_nesting`     | paren                    |    493 |     2304 |     200 |   int64 |    1820 | 0.86 MiB |
| `swarm.bencode.max_depth`              | `llll...`                |    561 |     1024 |     128 |     512 |     512 | 0.27 MiB |
| `lens.union.max_nesting` (new)         | `union:union:...`        |    497 |     1024 |      64 |       - |    4096 | 1.94 MiB |
| `config.json.max_nesting` (new)        | `[[[...]]]`, `{"a":...}` |    305 |     2048 |      64 |       - |    2048 | 0.60 MiB |
| `vagent.check.max_expression_depth`    | `1 + 1 + ...`, `- - -`   |   2017 |     4096 |     256 |   int64 |    1024 | 2.00 MiB |

`Checker::infer` used to have an 18 KiB frame, so the default 256 levels took 4.5 MiB. Its arms are
now `[[gnu::noinline]]` members (`inferBinary`, `inferIf`, ...) and the arms take `Context &`, so
`infer` is a 744 B dispatcher; the deepest arm on a recursive path is `call` (3240 B), so the row
declares 4096 B a level. Checker behaviour and diagnostics are unchanged.

**Rows bounded from the object code, not from an input** (this build has no GMime, and no source
text reaches the others; `kStaticRows` in the test pins the numbers): `vql.contract.max_nesting`
1536, `vql.static_functor.max_depth` 2048, `vql.functor_capture.max_depth` 1536,
`vql.shape.max_follow_depth` 512 (`returnsShapeGiven`, a 56 B frame; a self-calling `def` walks it
to the row), `vagent.check.max_declaration_depth` 6144 (`Checker::declaration`, a 4.5 KiB frame),
`vagent.check.max_type_depth` 2048, `vagent.check.max_expansion_depth` 24576,
`mesh.syntax.max_artifact_nesting` (bencode decode, 504 B, and the artifact walk; ceiling 128),
`mesh.result.max_vpl_enclosure` 1024 (`vplCell`, 520 B; the VM allows one level of enclosure today,
so no source reaches the row) and `evidence.mime.max_depth` (GMime builds the tree in C; our visit
is 16 B of locals a level; ceiling 96). The three that bound peer, package or mail input keep their
old maxes as ceilings (`swarm.bencode.max_depth` 512, `mesh.syntax.max_artifact_nesting` 128,
`evidence.mime.max_depth` 96): L4 may lower a max or set one where there was none, never raise it.

**Parsers that had no bound, now with a row.** Each default is far above the deepest nest in this
repository's sources, samples and tests (a bracket-depth scan: VQL 6, VPL 2, vprolog 2, vicon 3,
vlace 5, vagent 11) and below the row's `max`.

| parser                   | row                         | default | why this default                                                                                                                                                                                                |
| ------------------------ | --------------------------- | ------: | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| VQL                      | `vql.parse.max_nesting`     |     256 | 40 times the repository's deepest query; guards every cycle of the parser (path, predicate, boolean, value, closure, block, type, version, effect, conditional, script, shape literal), found by call-graph SCC |
| VPL                      | `vpl.parse.max_nesting`     |     256 | one guard on `parseSubExpr` covers the grammar                                                                                                                                                                  |
| vprolog                  | `vprolog.parse.max_nesting` |    1024 | a clause body `a, b, c` costs one level per goal; a 1000-goal body must still parse                                                                                                                             |
| vicon                    | `vicon.parse.max_nesting`   |     256 | one guard on `parseExpr`                                                                                                                                                                                        |
| vlace patterns and types | `vlace.expr.max_nesting`    |    1000 | now guarded by the same counter as expressions                                                                                                                                                                  |
| lens `union:` URI        | `lens.union.max_nesting`    |      64 | the deepest in the repository is 1                                                                                                                                                                              |
| JSON config file         | `config.json.max_nesting`   |      64 | the deepest in the repository is 4                                                                                                                                                                              |
| vagent, runtime parser   | existing rows               |         | the unguarded cycles got a `Depth` guard                                                                                                                                                                        |

A refusal reads "`<language>` nesting is deeper than N levels at line L, column C" with the row's
key as data (`NestingRefusal`, `ParseError::limitKey`, `ParseFailure::limitKey`); the mains print it
through `namingTheRow`, which takes the key from the exception type now. The checkers, lowering and
destructors that recurse over a tree the parser accepts are bounded by the same rows (the parse row
is the smaller one wherever the tree is as deep as the source), and the test runs the deepest input
end to end, not the parser alone.

**Refusals that named no row, now named.** A VPL compile error, a vql frame-eligibility refusal at
the `execute` entry, a vql shape nest or rule count, and the three mesh routes (VPL, VQL, vlace)
lost the row on the way out; the vagent scalar compiler reported a depth stop under
`vagent.compile.max_nodes`. Each now carries the right key (`LimitRefusal`,
`CompilationResult::limitKey`, `refuse()`).

**Deviations from the brief.**

- `vlace.expr.max_nesting` still lets the parser go to twice the row. A program of bare brackets
  1001 to 2000 deep makes no AST depth, so before L4 it parsed, checked, lowered and ran; the other
  forms (nested `let`, `if`, `fn`, application) make AST depth and were refused by the checker at
  1000\. To keep the bare-bracket form, `parseAtom` and `parseAtomPattern` now send the arms that do
  not nest to `[[gnu::noinline]]` members, so a parse level is 1.7 KiB and the measured cost of one
  row unit (two parse levels) is 3.4 KiB, inside the 4096 declared. A test runs 1500 bare brackets
  on the main thread and a worker.
- Three constants in `frontend_runner.cpp` (VPL enclosure 64, Prolog result 512, Vlace result 512)
  are rows now (`mesh.result.*`, `nesting_limits.hpp`), the defaults unchanged, as §7.6 left them to
  this card. Likewise two new rows, `lens.union.max_nesting` and `config.json.max_nesting`, for
  recursion nobody had listed.
- `mesh.syntax.max_nesting` stays; it never bounded stack.
- The VQL walkers' rows (`contract`, `static_functor`, `functor_capture`, `shape.max_follow_depth`)
  have `max`es from their frames, not from a run; no source in this build reaches them at the row.

**For the owner.**

1. The wasm build: `packaging/wasm/build.sh` compiles `apps/common/xanadu/**` into the `xuzz`
   target, so those parsers are in a wasm binary, run on emscripten's default 64 KiB stack. The
   script now passes `-sSTACK_SIZE=8388608` (the `kNativeStackBytes` the maxes assume). The CI job
   is manual-only and the build is known broken for other reasons (its comment says so), so this is
   unbuilt and untested here; wasm has no secondary-thread stacks (no `-pthread`).
1. Thread stacks. `StackThread`'s 8 MiB is reserved address space, not memory: it is a
   `pthread_attr_setstacksize` stack that glibc `mmap`s anonymous and private, and a page is
   committed when first touched, so an idle worker costs a few KiB of resident memory (it counts
   against `RLIMIT_AS` and strict overcommit, which this card did not test). Every thread that
   parses or evaluates a language is a `StackThread` now: besides `mesh_jobs`, `mesh_host` and
   `VortexWorkerPool`, the evidence jobs (`query_job`, `window_job`, `irc_read_job`,
   `mail_read_job`, `communication_read`, `capture`, `effect_runtime`), the publication workers
   (`publication_inbox`, `outbox`, `discovery`, `subscriptions`), `link_package_exchange` and
   `retained_content` were `std::thread`/`std::jthread` on the platform default and moved. Still on
   a default stack and able to reach these rows: (a) libtorrent's network thread, whose extension
   callbacks reach `swarm.bencode.max_depth` (libtorrent exposes no stack-size setting; glibc gives
   it 8 MiB, macOS 512 KiB, musl 128 KiB, and the bencode row costs 0.27 MiB at its 512 max, so it
   fits all but musl); (b) the main thread, which on macOS has 8 MiB and on Windows 8 MiB by the
   link flag. Not reaching them: SDL's audio and timer threads, the `src/renderer.cpp` document
   loads (`std::async`, library code with no engine rows), `process_effect`'s detached reaper
   (`waitpid` only), and no TBB or thread pool is linked.
1. A `StackThread` is POSIX only; on a platform without `pthread_attr_setstacksize` it falls back to
   `std::thread`, the platform default. Windows takes the link-line flag instead; this card could
   not build or run it.
1. `evidence.mime.max_depth` is bounded from the code, not run, because the build has no GMime.
1. Benchmarks at load 1.8 to 2: `vql-rank-benchmark` median run 2.51, 2.55 ms before (`l6`'s binary,
   which has the same VM and no L4) against 2.53, 2.48 ms after (three alternating runs, 2.59 to
   2.46 ms), compile 199 to 205 us before and 165 to 169 us after. A parse guard is an increment and
   a decrement. A binary built from `41e5d771` and the parser benchmark were not run (unmeasured).
   Gates after merging `limits-int`: `gleditor_test` 842, `zigzag_test` 274, `xuzz_test` 8453 pass
   with the usual filter; `SpanfiladeBeamTest.ViewportIntervalStabbing` (a timing test) failed once
   under load and passed alone.
