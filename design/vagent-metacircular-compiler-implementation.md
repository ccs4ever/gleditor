# VAgent Metacircular Compiler — Staged & Parallelizable Implementation Plan

> **Superseded in part (4.1).** `Bool`, `true`, `false`, `Opt<T>`, `Some(v)`, `opt?`, `opt!`, `?.`
> and `??` have since been removed from VAgent: success and failure are the only truth, and a place
> initialised to `none` may be empty. Read the Option and Boolean-tier material below as history;
> see [the goal-directed truth plan](vagent-goal-directed-truth.md).

**Companion to:** `design/vagent-metacircular-compiler.md` (architecture & §1–§7, D1–D7, P1–P8),
`design/vagent-metaprogramming.md` (the V10 specification),
`design/vagent-metaprogramming-implementation.md` (Phases 0–7 baseline on `HEAD`), and
`design/vagent-implementation.md` (P15–P21 runtime & epistemic arbitration roadmap).
`design/vagent-stdlib-refactoring-plan.md` owns the overlapping `stdlib/*.vagent` scaffold edits and
the canonical stdlib vocabulary (its Appendix A) — coordinate before diverging.

**Baseline commit:** `9d91bfdc`
(`design: metacircular compiler critique r4-r6 — atomic register surface`).

**Status note:** written against `9d91bfdc`; the tree has since advanced through `00c28af5`,
`8dc08319` (P8 `learnGate` validation), `c90fe13d` (Stage 7 terminal metacircular quine fixpoint
gate + `isLiveCheckerHead` post-P16 fix in `inlang_checker.cpp`), Wave 4 (`b694ce93` scoped P16
relocation harvesting in `lineage.cpp`, `5166b2ef` recursive nested `[T]` + `safenav` callees +
native `ValueKind::Bool` literals, `5fe96d4e` parameterized Stage 7 cycle budget + full-module
`StagedDriver::programCells` + duration/effect-preempts parity), and Wave 5 (subgraph-scoped
`EngineP16Ceremony::markedCells()` in `p16.cpp` + simplified `ScopedCheckerCleanup`/
`ScopedEmitterCursorCleanup` in `inlang_checker.cpp`/`inlang_emitter.cpp`). Stages 0–7 have all
landed: band predicates, `Scan*` opcodes, the `std:meta` clause-body and member-`def` spine
emit/dispatch surface, `register`/`register_all`/carrier/drain machinery, the 91-tag `kR1AstKinds`,
`bootstrap.cpp`/`r1_ast.cpp`/`host_compile.cpp`, Stage 5 (`expr_emitter.vagent` +
`inlang_emitter.cpp` + P16 `genesis.cpp` `(b½)` `OpHandle` rehydration: `87b7e0a4`, `840b17ba`,
`6290a43a`, `00c28af5`, `5166b2ef`), Stage 6 (`checker.vagent` + `inlang_checker.cpp`: `7ef04b97`,
`00c28af5`, `c90fe13d`, `5166b2ef`), Stage 7 (`lexer.vagent` + `parser.vagent` + `exprparse.vagent`
R1 fidelity across all 13 compiler modules and 57-expression round-trip: `ec76a18f`, full-module
`StagedDriver::programCells` + parameterized cycle budget + duration/effect-preempts parity:
`5fe96d4e`, and the terminal metacircular quine fixpoint gate in
`tests/xuzz/vagent_metacircular_quine_test.cpp`: `c90fe13d`), and P8's `learnGate` structural
`validate` arm (`meta.cpp:2174-2196`, `8dc08319`). Sections below mark landed items inline; legacy
line cites from earlier commits may drift — re-verify at implementation time.

______________________________________________________________________

## 0. Scope, Thesis, and Execution Contract

The VAgent metacircular compiler replaces the C++23 lowering pipeline (`lexer.cpp` → `parser.cpp` →
`expand.cpp` → `checker.cpp` → `compiler.cpp` → `decls.cpp` → `fragment.cpp`) with an in-language
VAgent/Vortex compiler whose output is a live, validated, kind-registered fragment graph in the
agent's `ArenaManifold`. Because Vortex `>Value` and `>Link` instructions cannot populate the
per-context `VortexVM::opcodeMap_` table (`apps/common/xanadu/vortex/vortex_vm.hpp:269`), the entire
architecture hinges on one narrow trusted primitive — **`register(h: Cell): Code<Cell>`** (and its
batch twin **`register_all`**) — backed by `validate` (`apps/common/xanadu/vagent/meta.cpp:490-623`)
and deferred under live marks to the `outstandingMarks() == 0` post-commit boundary
(`apps/common/xanadu/vagent/executor.cpp:3024-3029`).

At the same time, four active branch families diverge across the repository and its sibling
worktrees:

1. **`main` (`9d91bfdc`)** — carries the complete V10 metaprogramming engine directly in
   `apps/common/xanadu/vagent/` (`compiler.cpp`, `decls.cpp`, `fragment.cpp`, `meta.cpp`,
   `executor.cpp`, `adapter.cpp`, `genesis.cpp`, `lineage.cpp`, `p16.cpp`), P15 opcode registration
   (`OpcodeKind::Linked..RunResume`, now followed by eleven `Scan*` kinds through
   `kLastOpcodeKind = ScanSubject`), and `ShadowCommit::Clears`.
1. **`origin/worktree-bridge-cse_01JyeD4AMjEywzundTw7BvJ7` (`46402f26` / `c8844ee3`)** — carries an
   alternate `apps/common/xanadu/vagent/` tree (`agent_executor.cpp`, `program.cpp`,
   `host_bindings.cpp`, `prelude.cpp`, `runtime_abi.hpp`, `wire.cpp`, `reconciler.cpp`), P16
   `OpcodeKind::Point`, and P17 `SharedProgramManifold` + `promoteOverlay`.
1. **`origin/design/vagent-epistemic-arbitration` (`5e5cfe42`) & `feat/promote-followups`
   (`c9654efe`)** — nests `bridge-cse`'s runtime under `apps/common/xanadu/vagent/runtime/` bridged
   via `ast_bridge.{hpp,cpp}`, adds `OpcodeKind::Point..ScopedEvaluate`,
   `VortexCore::rawWingSlotsOf` (`vortex_core.hpp:257`), P19 (`epistemic_translator.cpp` T1a–T1c,
   source health, signed ingress, scoped evaluation), P20 (`native/`), P21 (`cluster/`), and `tui/`.
1. **`feature/vql-completion` (`4143dcc0` in `/data/git/gleditor-restore`)** — appends 29 VQL/VM
   opcodes (`MatchContract..VqlMaskLinks`, including `InvokeFrame`, `ReturnFrame`, `VqlString`,
   `ScopedChoice`, `PushGuard`, `PopGuard`, `BeginMutationGroup`, `EndMutationGroup`) after
   `ChoiceDepth` in `vortex_vm.hpp`.

Landing the metacircular compiler without a strict convergence architecture would cause three-way
conflicts on `OpcodeKind`, `vagent/` translation units, and the P16/P17/P19 promotion and
live-upgrade boundaries. This plan partitions the work into:

- **Stage 0 (Cross-Branch Convergence Foundation):** Unify the `OpcodeKind` enum and content-decode
  ceiling (`P9`), reconcile P16/P17 `SharedProgramManifold` with `LineageStore` and `p16.cpp`
  (`P10`), and wire P19's `ScopedEvaluate` mark/frame guards and T1 live-upgrade translator to
  `MetaRuntime`'s durable carriers (`P11`).
- **Stages 1–7 (The Metacircular Ladder):** Execute the seven stages of
  `design/vagent-metacircular-compiler.md` §4 D1 across decoupled, file-disjoint parallel tracks
  (**Tracks A, A2, B, C, D, E, F**) so multiple engineers or subagents can work concurrently in
  separate worktrees without touching the same translation units.

______________________________________________________________________

## 1. Cross-Branch Conflict Matrix & Convergence Architecture (Stage 0)

### 1.1 Hazard 1: `OpcodeKind` Enum Ordering & Content-Decode Ceiling (`P9`)

**Status: largely landed since baseline `9d91bfdc`.** On today's
`apps/common/xanadu/vortex/vortex_vm.hpp`, `OpcodeKind` ends with `RunResume` followed by the eleven
`Scan*` kinds (`ScanPush`…`ScanSubject`), and the band machinery this section prescribes already
exists:

```cpp
kLastContentDecodableOpcode = OpcodeKind::FieldSet   // vortex_vm.hpp:145
kLastOpcodeKind             = OpcodeKind::ScanSubject // vortex_vm.hpp:146
isContentDecodableOpcode / isRegistrableOpcode       // vortex_vm.hpp:149-159
```

- `VortexVM::getOpcodeKind` (`vortex_vm.cpp:177-187`) content-decodes raw cell integers only when
  `isContentDecodableOpcode(*val)` holds (≤ `FieldSet`). `RunCall`, `RunResume`, and every `Scan*`
  kind are excluded from content-decoding because an unregistered content integer forging `#RUN`/
  `#RESUME`/a scan op would bypass `validate` — `RunCall`'s head resolution additionally requires
  `opcodeMap_` membership.
- `VortexVM::registerProgramOps` (`vortex_vm.cpp`) bounds recorded cells with `isRegistrableOpcode`
  (≤ `kLastOpcodeKind` = `ScanSubject`). `MetaRuntime`'s `linkedCeiling` is minted at
  `kLastOpcodeKind` (`meta.cpp:98-99`) — **the scan-kind gap is closed**: `isOpCell`
  (`meta.cpp:352-360`), `validate`'s root check and in-walk ceiling, and
  `collectCoveredOps`/`registerCode`'s enqueue gates now cover all eleven `Scan*` kinds;
  `kArity`/`kImpure` (`meta.cpp:177-212`) carry the scan rows (incl. `ScanPos`'s two arities and the
  four mutating kinds in `kImpure`) and both control-target walks have `Scan*` arms. Pinned by
  `VagentMetaTest.ValidateAdmitsScanOps`.
- P12's five string/int opcodes (`StrLen`, `ByteAt`, `StrSlice`, `IntToStr`, `StrToInt`) already sit
  inside Band A ahead of `FieldSet` — enum, `kArity` rows, VM arms (`vortex_vm.cpp:1964-2068`),
  checker signatures, and compiler lowering are all landed. `VortexVM::scopedDepth()` exists
  (`vortex_vm.hpp:256`, returns `0` until `epistemic-arbitration` merges).
- Meanwhile, `bridge-cse` appends `Point` after `ChoiceDepth`; `epistemic-arbitration` appends
  `Point`, `Exp`, `Ln`, `Sqrt`, `ScopedEvaluate`; and `feature/vql-completion` appends 29 VQL
  opcodes (`MatchContract..VqlMaskLinks`).

**Resolution (`P9`) — corrected:**

1. ~~Partition `OpcodeKind` into two explicit, contiguous bands~~ — **done**: Band A is
   `<= kLastContentDecodableOpcode` (`FieldSet`), Band B is
   `> kLastContentDecodableOpcode && <= kLastOpcodeKind` (`ScanSubject`), with
   `isContentDecodableOpcode`/`isRegistrableOpcode` as the named predicates. **Keep
   `kLastOpcodeKind = ScanSubject`** — writing the baseline literal
   `kLastOpcodeKind = OpcodeKind::RunResume` would regress the bound below the scan kinds and make
   every scan opcode unregistrable (`isRegistrableOpcode` would return false for all eleven).
   Incoming branch opcodes slot into the bands by predicate membership, not by re-anchoring the
   markers: pure/trailed data and query ops → Band A; control/frame/mutation-boundary ops → Band B
   (bounded by `kLastOpcodeKind`).
1. `vortex_vm.cpp` already uses `isContentDecodableOpcode`/`isRegistrableOpcode`; the remaining
   literal bound was `meta.cpp:98-99`'s `linkedCeiling` — **raised to `kLastOpcodeKind`**.
1. ~~**Scan-kind ceiling gap:**~~ **landed** — `binds.validate.linkedCeiling` mints
   `kLastOpcodeKind`, `Scan*` rows sit in `kArity`/`kImpure`, and `validate`/ `collectCoveredOps`
   carry `Scan*` fail-target arms, so the in-language emitter can register scan ops
   (`ValidateAdmitsScanOps` pins the shapes). The scan-bearing fixture gate
   (`src ? (tab(many(SET)) | "")`, the D1 idiom `stdlib/*.vagent` ships) is exercised end-to-end by
   the stdlib plan's P0 probes.
1. **Price:** 0 bytes per cell, 0 links, 1 integer comparison in `getOpcodeKind` (unchanged cycle
   cost). Eliminates silent security-boundary drift across all four branches.

### 1.2 Hazard 2: Dual `vagent` Trees (`main` vs `bridge-cse` / `epistemic-arbitration`) (`P10`)

`origin/design/vagent-epistemic-arbitration` placed `bridge-cse`'s runtime in
`apps/common/xanadu/vagent/runtime/` (`agent_executor.cpp`, `compiler.cpp`, `program.cpp`,
`reconciler.cpp`, `epistemic_translator.cpp`) and bridged the frontend via `ast_bridge.{hpp,cpp}`,
while `main` evolved the canonical V10 compiler/executor directly in `apps/common/xanadu/vagent/`
(`compiler.cpp`, `decls.cpp`, `fragment.cpp`, `meta.cpp`, `executor.cpp`, `adapter.cpp`,
`genesis.cpp`, `lineage.cpp`, `p16.cpp`).

**Resolution (`P10`):**

1. **Canonical Engine Root:** `apps/common/xanadu/vagent/` on `main` (`compiler.cpp`, `decls.cpp`,
   `fragment.cpp`, `meta.cpp`, `executor.cpp`, `genesis.cpp`, `lineage.cpp`, `p16.cpp`) is the
   single source of truth for VAgent compilation, metaprogramming, and turn execution.
1. **Retire `ast_bridge.{hpp,cpp}` and `vagent/runtime/compiler.cpp`:** During the
   `epistemic-arbitration` merge, do not keep two compilers. Port P19's epistemic primitives
   (`ScopedEvaluate` host/VM hooks, source-health tracking, signed ingress verification, and T1a–T1c
   `epistemic_translator`) and P20/P21 (`native/`, `cluster/`, `tui/`) onto `main`'s
   `VagentExecutor` (`executor.cpp`) and `MetaRuntime` (`meta.cpp`).
1. **Reconcile P16 (`EngineP16Ceremony` vs `OpcodeKind::Point`) and P17 (`SharedProgramManifold` vs
   `LineageStore`):**
   - On `main`, `MetaRuntime::imageRef` (`meta.cpp:2129-2143`) tests whether a cell is program-side
     via `(arena().base() == nullptr && dense < extent) || (!isEphemeral(cell) && cell <= extent)`.
     Under P17's shared base overlay (`arena().base() == programManifold`), program-side cells are
     persistent base cells (`!zigzag::isEphemeral(cell) && programManifold->contains(cell)`), while
     agent state lives in the overlay (`promoteOverlay` promotes only overlay cells).
   - Update `MetaRuntime::imageRef` (`meta.cpp:2129-2143`) and `EngineP16Ceremony::onFlagged`
     (`p16.cpp:108`) so both per-agent `LineageStore` (where `imageExtent` bounds the prefix band)
     and P17's `SharedProgramManifold` base overlay (`!isEphemeral(cell)`) agree on program-side vs
     session-side residency.
   - Update `EngineP16Ceremony::markedCells` (`p16.cpp:155-184`) to union `d.code`,
     `d.kind-registered` (Stage 2's durable carrier), and `installedCopies_` so runtime-registered
     heads have their `+d.refs` relocation cells re-kinded across P16 checkpoints.

### 1.3 Hazard 3: P19 Scoped Evaluation & T1 Live-Upgrade Translation (`P11`)

On `origin/design/vagent-epistemic-arbitration`:

- `VortexCore::rawWingSlotsOf(CellRef op, bool rightWing)` (`vortex_core.hpp:257`) enumerates raw
  `+d.left`/`+d.right` wing slot cells as `std::vector<CellRef>` without coercing integers or
  following `OpHandle`s. We port this signature directly into `main`'s `vortex_core.{hpp,cpp}`
  (without any `ScopedRefusal` dependency) for Stage 2's `P1` two-hop `validate` repair.
- `VortexVM::ScopedEvaluate` pushes `scopedFrames_` and records `scopedAssignmentTail` on
  `ChoicePoint`. Stage 2's universal deferral rule for `register`
  (`design/vagent-metacircular-compiler.md` §3.2) requires that no untrailed `opcodeMap_` mutation
  occur while any mark or scoped frame is live: the immediate-apply check is
  `arena.outstandingMarks() == 0 && vm.scopedDepth() == 0`.
- P19's T1 live-upgrade ceremony (`epistemic_translator.cpp`) migrates an agent across
  `oldProgramManifold → newProgramManifold`. When merged with `main` + Stage 2, T1 runs
  `genesis.cpp`'s `(b½)`/`(d)`/`(e)` rehydration pass over `d.code`, `d.patch`, and
  `d.kind-registered` against `newProgramManifold` and evicts incompatible patches via `dropPatch`
  (`genesis.cpp:219-228`).

______________________________________________________________________

## 2. Parallel Execution Topology & File-Ownership Matrix

To maximize parallelism across worktrees and subagents, the implementation is decomposed into
**seven file-disjoint tracks (Tracks A, B, C, D in Wave 1; Tracks E, F, A2 in Wave 2)** synchronized
at explicit stage barriers:

```mermaid
flowchart TD
  S0["Stage 0: Cross-Branch Convergence Foundation (P9, P10, P11)<br/>vortex_vm.hpp/.cpp, vortex_core.hpp/.cpp, lineage.hpp, meta.hpp"]

  subgraph Wave1["Wave 1 — Parallel Core & Lowering Tracks (Stages 1 & 2)"]
    T_VM["Track A (VM & Descriptor Invariants — P2)<br/>vortex_vm.cpp, checker.cpp"]
    T_META["Track B (Validate, Fuel, Reify Lineage, Register — P1, P3, P4, P5, P8)<br/>meta.cpp, tests/xuzz/vagent_meta_register_test.cpp"]
    T_LOWER["Track C (Std:Meta Emit & Host-Step Dispatch — Stage 1 / P13)<br/>compiler.cpp, decls.cpp, executor.cpp, prelude/meta.vagent"]
    T_GEN["Track D (Genesis Carrier, P16 & Worker Memo — P6)<br/>genesis.cpp, p16.cpp, or_parallel.cpp"]
  end

  S0 --> T_VM
  S0 --> T_META
  S0 --> T_LOWER
  S0 --> T_GEN

  B1["Barrier 1: Stage 1 + Stage 2 Gate<br/>All std:meta verbs lower & run; atomic register/register_all + pending drain green"]
  T_VM --> B1
  T_META --> B1
  T_LOWER --> B1
  T_GEN --> B1

  subgraph Wave2["Wave 2 — Parallel Bootstrap, Primitives & Host-Compile Tracks (Stages 3 & 4)"]
    T_HOST["Track E (Stage 3: Host-Service Compile — P14)<br/>host_compile.hpp/.cpp, adapter.cpp"]
    T_BOOT["Track F (Stage 4: Bootstrap Pair, Batched Join, R1/R2 Builders — P7)<br/>bootstrap.hpp/.cpp, r1_ast.hpp/.cpp"]
    T_STR["Track A2 (String & Integer Scalar Primitives — P12)<br/>vortex_stdlib.cpp, vortex_vm.cpp, compiler.cpp, checker.cpp"]
  end

  B1 --> T_HOST
  B1 --> T_BOOT
  B1 --> T_STR

  B2["Barrier 2: Stage 3 + Stage 4 + P12 Gate<br/>Host-service compile, bootstrap writer/linker, R2 build_fragment, and P12 primitives green"]
  T_HOST --> B2
  T_BOOT --> B2
  T_STR --> B2

  subgraph Wave3["Wave 3 — In-Language Compiler Tracks (Stages 5, 6, 7)"]
    S5["Stage 5: Emitter-in-Language (emitter.vagent)<br/>Consumes R1 AST cells, calls build_fragment / join_batch + register_all"]
    S6["Stage 6: Checker-in-Language (checker.vagent)<br/>Name resolution, types, pure/closed/arity, owner-field rules"]
    S7["Stage 7: Lexer/Parser-in-Language (parser.vagent)<br/>Metacircular Quine Fixpoint"]
  end

  B2 --> S5
  S5 --> S6
  S6 --> S7
```

### File-Ownership Matrix (Waves 1 & 2 — Zero TU Collisions)

| Wave / Track        | Owner Scope                                                     | Exclusive Files Modified                                                                                                                | Shared Header Seam (Frozen in Stage 0)             |
| ------------------- | --------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------- | -------------------------------------------------- |
| **Wave 1 Track A**  | `P2` Descriptor/Param Shadowing & First-Match `RunResume`       | `apps/common/xanadu/vortex/vortex_vm.cpp`, `apps/common/xanadu/vagent/checker.cpp`                                                      | `vortex_vm.hpp`, `checker.hpp`                     |
| **Wave 1 Track B**  | `P1`, `P3`, `P4`, `P5`, `P8` in `MetaRuntime`                   | `apps/common/xanadu/vagent/meta.cpp`, `tests/xuzz/vagent_meta_register_test.cpp`                                                        | `meta.hpp`, `lineage.hpp`                          |
| **Wave 1 Track C**  | Stage 1 (`P13`) `std:meta` Lowering, `runHostStep` & Drain Hook | `apps/common/xanadu/vagent/compiler.cpp`, `decls.cpp`, `executor.cpp`, `prelude/meta.vagent`, `tests/xuzz/vagent_meta_surface_test.cpp` | `compiler.hpp`, `meta.hpp`                         |
| **Wave 1 Track D**  | `P6` Genesis Carrier Sweep, Failure Counter, Worker Memo, `P16` | `apps/common/xanadu/vagent/genesis.cpp`, `p16.cpp`, `apps/common/xanadu/vortex/or_parallel.cpp`                                         | `genesis.hpp`, `or_parallel.hpp`, `meta.hpp`       |
| **Wave 2 Track E**  | Stage 3 (`P14`) Host-Service Compile Boundary                   | `apps/common/xanadu/vagent/host_compile.hpp`, `host_compile.cpp`, `adapter.cpp`                                                         | `meta.hpp` (`runMetaHostStep` hook from Track B/C) |
| **Wave 2 Track F**  | Stage 4 (`P7`) Bootstrap Pair, `join_batch`, R1/R2 Builders     | `apps/common/xanadu/vagent/bootstrap.hpp`, `bootstrap.cpp`, `r1_ast.hpp`, `r1_ast.cpp`                                                  | `meta.hpp` (`runMetaHostStep` hook from Track B/C) |
| **Wave 2 Track A2** | `P12` Scalar String/Char & Int-Conversion Primitives            | `apps/common/xanadu/vortex/vortex_stdlib.cpp`, `vortex_vm.cpp`, `vagent/checker.cpp`, `vagent/compiler.cpp`                             | `vortex_vm.hpp`                                    |

By freezing the header additions to `meta.hpp`, `lineage.hpp`, `genesis.hpp`, and `vortex_vm.hpp` in
the **Stage 0 Header Commit**, Tracks A, B, C, and D in Wave 1 and Tracks E, F, and A2 in Wave 2
compile and test in parallel worktrees with zero TU collisions.

______________________________________________________________________

## 3. Staged Implementation Plan

### Stage 0: Cross-Branch Convergence Foundation & Header Seam (`P9`, `P10`, `P11`)

**Goal:** Land the shared header contracts (`vortex_vm.hpp`, `vortex_core.hpp`, `lineage.hpp`,
`meta.hpp`, `genesis.hpp`) and `OpcodeKind` band partition so Wave 1 tracks can branch cleanly and
`bridge-cse` / `epistemic-arbitration` / `vql-completion` have a deterministic merge target.

1. **`vortex_vm.hpp` & `vortex_vm.cpp` (`P9`, `P12`) — mostly landed; residual is the
   `linkedCeiling` gap:**
   - Band A/B partition, `kLastContentDecodableOpcode = FieldSet`, `kLastOpcodeKind = ScanSubject`,
     `isContentDecodableOpcode`, `isRegistrableOpcode`, and `VortexVM::scopedDepth()`
     (`vortex_vm.hpp:256`, returns `0` on `main`) all exist. P12's five opcodes are fully landed
     (enum, `kArity`, VM arms, checker, compiler). **Do not** write
     `kLastOpcodeKind = OpcodeKind::RunResume` — that regresses the bound below the eleven `Scan*`
     kinds; keep `ScanSubject`.
   - ~~**Residual work item:**~~ **landed** — `binds.validate.linkedCeiling` mints
     `kLastOpcodeKind`, `Scan*` rows sit in `kArity`/`kImpure`, and `MetaRuntime::validate`/
     `collectCoveredOps` carry `Scan*` arms — `isOpCell`/`validate`/`registerCode` see scan-op cells
     and D1 scan fragments register (see §1.1).
1. **`vortex_core.hpp` & `vortex_core.cpp` (`P11`) — landed:**
   - `std::vector<CellRef> VortexCore::rawWingSlotsOf(CellRef opcode, bool rightWing) const` exists
     (`vortex_core.hpp:308`) — `MetaRuntime::validate` can inspect raw wing slot cells directly
     without `ScopedRefusal`.
1. **`lineage.hpp` (`P4`, `P5`, `P7`) — landed; keep the live 17-entry array:**
   - `kMetaDimensionNames` (`apps/common/xanadu/vagent/lineage.hpp`) already carries **17** entries
     — the 12 originals plus `"d.lineage"`, `"d.kind-registered"`, `"d.pending-reg"`,
     `"d.ast.kinds"`, **and `"d.marshal"`**. Do not write the 16-entry literal this plan originally
     specified: `d.marshal` is filed because `marshalTermExpr` mints it lazily at runtime, and an
     unfiled name forks the fold into a promoted twin the fold cannot resolve (`lineage.hpp`'s own
     comment). The live array:

     ```cpp
     inline constexpr std::string_view kMetaDimensionNames[] = {
         "d.code",    "d.patch",           "d.weight",      "d.synapse",
         "d.entry",   "d.patch-head",      "d.validate",    "d.refs",
         "d.ref",     "d.recipe",          "d.refFor",      "d.mesh.relocation",
         "d.lineage", "d.kind-registered", "d.pending-reg", "d.ast.kinds",
         "d.marshal",
     };
     ```

   - Note: `"d.validate"` remains filed in `kMetaDimensionNames` to preserve store vocabulary
     harmony across existing folds even after `validate()` stops minting per-op tag cells (`P1`).

   - Price: already paid — 17 dimension cells on `d.dims` per manifold, swept automatically by
     `sweepDimensionVocabulary`.
1. **`meta.hpp` (`P1`–`P5`, `P8`, `P13`) — header members landed:**
   - `DimRef lineage`, `kindRegistered`, `pendingReg`, `astKinds` are already on `MetaDimensions`
     (`meta.hpp:86` ff.); `MetaRuntimeLimits` (`meta.hpp:92-96`, wired at `:137`, `:217-220`),
     `registerHead` (`:688`), `kindRegistered`/`dimNamed`/`asBody`/`varOf` (`:624-637`),
     `registerCode`/`registerAll` (`:650-654`), and `drainPendingRegisters` (`:657`) all exist.
     Note: there is no `MetaRuntime::runMetaHostStep` — `meta:*` dispatch lives in
     `VagentExecutor`'s `runHostStep` lambda (`executor.cpp:803` ff., `meta:` arm at `:841`), which
     calls `meta.*` methods directly; any residual header work is whatever new verbs still need.
   - *(The originally prescribed declarations — `MetaRuntimeLimits` with the four caps,
     `registerHead` preservation, and the Stage 2/4 method set `kindRegistered`, `registerCode`,
     `registerAll`, `registration`, `dimNamed`, `asBody`, `varOf`, `drainPendingRegisters` — are all
     present in `meta.hpp` today; the `runMetaHostStep` sketch was superseded by the executor's
     `runHostStep` lambda dispatch.)*

**Exit Gate:** `make -j$(nproc) xuzz_test` builds and passes with zero regressions.

______________________________________________________________________

### Stage 1: Lowering & Executor Wiring for the `std:meta` Surface (Track C — `P13`)

**Goal:** Close the lowering/dispatch gap (`design/vagent-metacircular-compiler.md` §3.2, §4 D1
Stage 1): every `std:meta` function declared in `apps/common/xanadu/vagent/prelude/meta.vagent` and
typed in `apps/common/xanadu/vagent/checker.cpp:966-1025` lowers in `compiler.cpp` / `decls.cpp` and
dispatches in `executor.cpp` to `MetaRuntime` without introducing any reverse dependency from
`vortex` to `vagent`.

**Scope caveat — clause bodies only, by construction:** host-step lowering is a *clause-body*
mechanism. `emitSpine` runs for clause-shaped bodies — `on` handlers, lifecycle clauses, and clause
declarations — and it is what mints the host-step cells `VagentExecutor::runHostStep` dispatches.
Ordinary member `def`s/`answer`s lower through `emitDeclHead` (`decls.cpp:1869-1904` for
`Method`/`Answer`) with no spine: `isHostVerb`/`hostVerbOf`/`mintHostStep` exist but are only
reached where a spine is emitted, so a `register(...)`/`compile_fragment(...)` call inside a member
`def` body is refused by scalar emission and silently stubs to `()`/`true` — `image.stubbed` is
suppressed because the stub is treated as intentional host-verb fallback. `stdlib/fragment.vagent`'s
`build_and_register` already demonstrates the trap: it calls `build_fragment`, `validate`, and
`register` inside a member `def`, so those calls currently stub. Until the member-`def` spine
residual lands (tracked in `design/vagent-metacircular-compiler.md` §3.2 and
`design/vagent-stdlib-refactoring-plan.md`), every prescription below that calls a `std:meta` verb
must use clause-body call sites — `on` handlers, lifecycle members, or the `compile_fragment`-style
clause shapes — not `def`-shaped bodies.

> **Superseded:** the member-`def` spine residual this caveat waits on landed as `f893a967` (slice
> 1, statement-position calls) — see the "Member-`def` spine — LANDED" note below — and
> `let x := <meta-call>` results now bind across guarded spine members, so
> `stdlib/fragment.vagent`'s `build_and_register` lowers cleanly (the pass-module baseline at the
> end of this document now asserts every module lowers). Meta calls still reach host steps only in
> statement or `let`-RHS position; a meta call nested inside a larger scalar expression has no
> lowering and is the residual that remains.

1. **In-Fragment Expression Lowering (`apps/common/xanadu/vagent/compiler.cpp`):**
   - `VortexVM` remains strictly layer-isolated from `vagent`. Inside a pure scalar fragment,
     `compiler.cpp` lowers the `std:meta` operations that map directly to existing manifold cells or
     native opcodes:
     - `program()` → constant `refCell` holding `Int64(programRoot)`.
     - `agent_cell()` → constant `refCell` holding `Int64(agentCell)`.
     - `head_of(c: Code): Cell` → identity unboxing of the `Code` ref-box slot (`0` extra ops).
     - `make_cell(v: <any>): Cell` → `OpcodeKind::New` + `OpcodeKind::Value` (`[cell, 0, -1, v]`),
       solving the Value-Cell Paradox so VAgent code can box dynamic `Int`, `Float`, or `Str` values
       into fresh arena cells.
1. **Spine Host-Step Lowering & Dispatch (`decls.cpp`, `executor.cpp`, `prelude/meta.vagent`) —
   landed for clause bodies:**
   - `Lowerer::isHostVerb` (`decls.cpp:283`), `hostVerbOf` (`:415`), `mintHostStep` (`:575`), and
     `emitSpine` (`:1217`) are landed; `emitSpine` is invoked wherever `bodyHasHostVerb` sees a host
     verb in a clause-shaped body (`lowerClauseBody` `:1466-1467` — handlers, plan/goal clauses —
     and lifecycle members `:2056-2057`). Recognize calls to the `std:meta` reflection, validation,
     mutation, and synthesis verbs in statement or hoisted (`let x := <verb>(...)` /
     `x := <verb>(...)`) position when `std:meta` is imported:
     - **Reflection & validation verbs:** `module_named`, `symbol_named`, `clauses_of`, `test_of`,
       `body_of`, `plan_named`, `code_named`, `label_of`, `weight_of`, `value_of`, `var_of`,
       `validate`, `registration`, `dim_named`, `as_body`, `head_of`, `make_cell`.
     - **Session mutation verbs:** `graft_where`, `graft_body`, `graft_plan`, `graft_handler`,
       `graft_method`, `prune`, `set_weight`, `sprout_synapse`, `next_rand`, `reify`.
     - **Durable & registration verbs:** `learn_where`, `learn_body`, `learn_plan`, `learn_handler`,
       `learn_method`, `unlearn`, `register`, `register_all` (plus Stage 3's `compile_fragment` and
       Stage 4's `join_batch` / `build_fragment` plugged into `MetaRuntime::runMetaHostStep`).
   - Dynamic arguments in `mintHostStep` evaluate into temp cells via sub-fragment heads attached to
     the host-step cell so runtime variables (`Cell`, `Code<T>`, `Str`, `Int`, `[Cell]`) pass into
     `runHostStep` without requiring literal-only arguments.
   - In `VagentExecutor::executeTurn` (`apps/common/xanadu/vagent/executor.cpp`):
     1. Delegate `"meta:*"` host-step verbs in `runHostStep` (`executor.cpp:808-1642`) to
        `meta.runMetaHostStep(verb, step, intention)`.
     1. At post-commit (`executor.cpp:3029`, immediately after `vm.cut(0); arena.discard(m0);` and
        the `arena.outstandingMarks() != 0` check), invoke `(void)meta.drainPendingRegisters();`.
   - Update `apps/common/xanadu/vagent/prelude/meta.vagent` to list the complete Stage 2 / Stage 4
     capacity signatures.

**Exit Gate (Adapter-Level):** `tests/xuzz/vagent_meta_surface_test.cpp` compiles `.vagent` source
programs that invoke every `std:meta` verb through `compileProgram` + `lowerDeclarations` +
`VagentExecutor::executeTurn` and verifies identical outcomes to the kernel-level tests in
`tests/xuzz/vagent_meta_test.cpp`. **Member-`def` spine — LANDED (slice 1, `f893a967`):** the
negative test was replaced by positive spine tests — `MemberDefHostVerbBodyRunsThroughSpine` and
`MemberDefSpineCallPassesArgsAndChains` prove a member `def` whose body mixes host verbs with scalar
segments lowers as a `+d.step` spine and executes when an `on` clause calls it in statement
position. Value-position calls (`x := helper()`) still fail loudly at `RunCall` (no `+d.entry` on a
spine root) — see the activation-frame note below.

**Why the member spine is not a `RunCall` tweak (verified this session):** a clause's `+d.step`
spine is walked executor-side — `runSpine` (`executor.cpp:2092`) iterates the rank, dispatching
host-step members through `runHostStep` (which needs the `VagentExecutor`/`MetaRuntime` context for
`meta:*`/`std:*` verbs) and scalar segments through `meta.runFragment`. A member `def` call,
however, lowers to the VM's `RunCall`/`RunResume` pair (`compiler.cpp:4015`, `vortex_vm.cpp:1013`),
which jumps to the head's `+d.entry` op and reads a produced value — it has no `+d.step` walk and no
path to `runHostStep`. So a host-verb member body cannot reuse `RunCall` verbatim: the spine design
must either teach `RunCall` to descend a `+d.step` chain (pulling host-step dispatch into the VM,
breaking the `VortexVM`/`vagent` layer isolation P13 protects) or route host-verb member calls
through an executor-owned invocation channel — the same `runSpine` shape clauses already use, with
the tail segment's produced value captured as the `RunResume` result. The second is the layer-clean
option and is the residual's real shape.

**Concrete build plan (traced end-to-end; slice 1 LANDED as `f893a967`):** the pieces already
existed; the work was wiring them, not inventing machinery. All four bullets below are implemented —
`MethodTarget.spine` + pre-pass fixpoint, `emitSpine` into `methodCell`, `member:call` minting in
the statement loop, and the `runHostStep` `member:call` arm. The pre-pass also clears the flat-name
`methods` table per agent walk so a prior agent's spine method can't shadow this one's callsites.

- `fragment.hpp` `MethodTarget` gains `bool spine` — set in the member pre-pass (`decls.cpp:1596`)
  from `bodyHasHostVerb(*member.body)`, so `emitSpine` can recognize a spine-bodied callee
  regardless of declaration order (the flag lands before any body lowers).
- `decls.cpp` `DeclKind::Method`/`Answer` (`:1869`): when `spine`, replace the `emitDeclHead` +
  refuse with `methodCell = arena.makeCell()` + `emitSpine(decl, methodCell, decl.parameters, name)`
  and link `sym +d.values → methodCell`. `emitSpine` already gives every scalar segment head the
  *same* `params`, and `runSpine` feeds one shared `args` vector to every member — so the method's
  params bind uniformly across host steps and scalar segments for free. The symbol edge is the whole
  runtime contract: `sym +d.values` now names a `+d.step` spine root instead of a `+d.entry`
  fragment head.
- `decls.cpp` `emitSpine` (`:1254` statement loop): before the `hostVerbOf` check, detect a
  statement-position `Call` whose callee resolves in `context.methods` with `spine == true` (bare
  `helper(args)` only for slice 1 — `x := helper()` stays scalar and fails loudly at `RunCall`,
  which finds no `+d.entry`). Mint a `member:call` host step: `+d.verb → "member:call"`, a `target`
  field naming the method symbol cell, and a `payload` cell whose `+d.step` children are one
  `subfrag` head per argument — reuse the `emitHead(..., "subfrag")` pattern `mintHostStep` already
  uses for dynamic `meta:*` args (`:649-675`), so each arg evaluates under the *caller's* param
  bindings via `runFragment`.
- `executor.cpp` `runHostStep` (`:803`): add a `member:call` arm. Read `target` → `sym +d.values` →
  `methodCell`; `evalMetaArg` each `payload` child to a `CellValue`; append the owner cell when the
  method's effective params end in `$owner` (skill/behavior members — `decls.cpp:213`); call
  `runSpine(methodCell, argValues)`. Result is discarded — statement position only.
- Value-position calls to spine methods (`x := helper()`) — **bounded slice LANDED (`8127e887`)**:
  `x` an agent `Field` lowers as a `member:call` whose `result`/`out` binds `runSpine`'s scalar tail
  onto the agent's vars record; `runSpine` takes a per-invocation `tailOut` so nested calls keep
  independent returns, and the trailing scalar segment lowers with the decl's result type.
  `member:call`'s `target` marshals the symbol cell ref as scalar payload (the arg-head pattern)
  because `link()` keeps one `-d.values` neighbor per cell — two calls naming the same method would
  otherwise displace each other's edge. Every other `:=` target (clause-local `let`, skill/behavior
  member fields) stays scalar and keeps the loud no-`+d.entry` refusal pending activation frames.
- **Ref-typed spine results — FIXED:** `member:call`'s `bindVal` once used `storeVar`
  unconditionally, but a spine `def` whose declared result type is ref-carrying
  (`Cell`/`Agent`/`Intention`/term/container — the set `refTypedResult` routes to `storeVarRef`)
  produces an `int64` tail that is a *cell position*, not a literal; `storeVar` dropped its
  relocation mark so the bound field dead-read on the next arena fold. `runSpine`'s `tailOut` now
  carries a `SpineTail{value, head}` — the producing segment's fragment head — and `member:call`
  runs `refTypedResult(tail->head, tail->value)` to route `int64` tails through `storeVarRef`,
  exactly the meta-verb path's check (`executor.cpp:2041`, `:2859`). Every fragment head's
  descriptor `result` record stores `typeName(result)` (`fragment.cpp:292-295`) and `resultTypeOf`
  reads that same spelling back, so the classification cannot diverge from the lowering's own type
  name. Covered by `MemberDefValuePositionBindsRefTailWithRelocationMark`: a `Cell`-typed spine
  `def` tail bound via `out := fetch_cell()` lands on the field's `var.slot` holder *with* its
  `d.mesh.relocation` mark intact (`relocationTarget(out) == relocationTarget(src)`), where
  `storeVar` would have left a bare int64.

**Spine-bodied `answer`s — LANDED:** the `DeclKind::Answer` lowering refuse is gone — an answer
whose body needs a spine (reachable only when it clears the read-only/purity gate, e.g. a `std:meta`
introspection call) now lowers `sym +d.values` to a `+d.step` root like a `def`. Ask-dispatch
(`executor.cpp` "ask") branches on the `+d.entry` head discriminator: a fragment answer keeps
`meta.runFragment`; a spine root runs `runSpine`, and the scalar tail's `SpineTail{value, head}` is
marshaled through the same `refTypedResult`/`refCell`/scalar path a fragment `outcome.result` takes
— the producing segment's head carries the declared result type. Refusal, no produced tail, or an
oversized string still stage `remote_fault`. `AskRunsASpineBodiedAnswerAndBindsTheTail` drives the
full ask→answer→bind round trip (`r` reads the tail's `42`); the impure-call case still refuses at
the checker's transitive-purity gate (`MemberAnswerHostVerbBodyRefusesNotSpines`).

**Slice-2 scoping finding (verified this session): value-position calls, member-def reentrancy, and
clause-local→host-step value flow are blocked on the *same* root cause — activation-local value
storage.** Three symptoms, one gap:

- **Reentrancy** — `temporary()` (`compiler.cpp:2368`) mints ~132 compile-time arena cells per
  fragment; every invocation shares them, so a nested call that needs an outer temp after return
  sees the deepest value (`db7647bc`).
- **Value-position spine calls** — a spine's tail segment produces a value via `runFragment`, but
  there is no per-invocation frame it could write into that a `RunResume` continuation reads back.
- **Clause-local→host-step flow** — spine segments `runFragment` with isolated `+d.vars`; a
  `let x := 5` in one scalar segment is invisible to a following `emit X{x}` host step, whose
  `evalMetaArg` "ident" arm resolves only intention-frame → intention-vars → agent-vars and falls
  back to the literal `"x"` string.

The design hook already exists: `evalMetaArg` resolves locals through an intention's `"frame"`
record (`executor.cpp` `field("frame")` → `varsRecord`). Intentions already carry an activation
frame host steps consult. The frame work is to make that frame *universal* — minted per clause/
method/`RunCall` invocation, written by scalar segments' `let`/`:=` bindings and read by host steps
and the `RunResume` continuation — rather than intention-only. That one mechanism unblocks all three
symptoms. The narrow subset that prediction named — `x` an agent-level `var`/`Field`, result bound
via `result`/`out` like a meta verb — **landed as `8127e887`** (see the value-position bullet
above): it helps agent-var targets only, not the clause-local temporaries the language
overwhelmingly uses. Statement-position side-effect helpers plus agent-field value-position are the
landed bounded slices; the universal activation frame is the real §5.2 residual.

**Reentrancy landed via caller-save spill (verified this session — narrows the residual above):**
the `RunCall` spill (`spillSet`/`spillSaves`/`spillRestores`, `compiler.cpp`) saves *every*
`temporary()` cell minted so far — params, `let`/`var` locals (all mint through `temporary()` into
`localCells_`/`temps_`), and anonymous intermediates — onto the per-invocation `+d.vars` chain under
`#f<site>.<index>` names, then `#RESOLVE`s them back on `RunResume`.
`MemberDefRecursionRestoresOperandTemps` (`fact(5)=120`), `MemberDefMutualRecursionRestoresTemps`,
and `MemberDefRecursionRestoresClauseLocals` (`countdown(2)=30`, a `let` bound before the recursive
call and read after) prove named-binding *and* temp reentrancy hold on the `RunCall` path. Every
call that can clobber a live local routes through `RunCall`+spill: a value-position call is
`RunCall`, and a statement-position `member:call`→`runSpine` cannot hold a clause-local across the
call anyway (locals do not flow across spine segments — symptom 3). So **reentrancy is no longer the
residual**; what remains of the "universal frame" is *scope visibility* — a `let` bound in one
scalar segment is invisible to sibling segments, `emit`/verb host steps (`evalMetaArg` "ident" arm),
and guard heads. That visibility channel already has a per-invocation, spine-shared home: the cursor
`+d.vars` chain — `runSpine` passes the same `exec.cursor` to each `runFragment`, so a `#BIND` one
segment makes is `#RESOLVE`-visible to the next, and P18 still scopes it per invocation. Routing
spine-segment clause-locals onto that chain (unique `name@site` keys per the earlier scoping note)
is the concrete next slice; it unblocks clause-local→host-step flow, non-param `match` subjects, and
`where`/guard conditions over locals without reviving the reentrancy problem the spill already
solved.

**Correction + concrete recipe (traced this session): the vars chain does *not* persist across
`runSpine` segments as written above.** `meta.runFragment` is an *observation*: it snapshots
`priorVars = linked(cur, +d.vars)` before binding args (`meta.cpp:902-903`), `#BIND`s the args,
runs, then `restore()` repoints `+d.vars` back to `priorVars` (`meta.cpp:951-967`) — popping the
args *and* any `#BIND` the body emitted mid-run. So a `#BIND` one segment makes is **not**
`#RESOLVE`-visible to the next; the vars-chain route first needs a restore-exemption (a spine-scoped
vars floor `runSpine` restores to once at spine end, not per segment). The cheaper route avoids the
name-channel entirely — **shared-cell export-forward**: a spine `let`'s cell is
`localCells_[index]`, already a `temporary()` (spill-covered within its own segment), and the
*declaring* segment needs no emit change — `let` already writes
`emit(init, resolved(letExpr)=localCells_[index])`. "Sharing" is purely: (a) the Emitter exports
each *top-level* spine `let` as `{name → {localCells_[index], Type}}` to an out-param (detect via
the body-Block's `scopes_` depth so nested/branch lets stay private); (b) later segments get
`name → CompilerBinding{cell,type}` merged into `request.bindings` — the existing
`bindings_ → externalReferences_` path resolves reads for free — *and* the cell registered into that
segment's `temps_` so `spillSet` still covers it across `RunCall`. Touch-points:
`FragmentBodyRequest` fields, `Emitter` spine-let export at `emitFragmentBody`, `compileFragment`
threading, `emitSpine`/`flushRun`/`emitHead` frame accumulation in `decls.cpp`. The
`env`/`frameLocals` overlay (`fragment.cpp:176-199`) is the same name→cell shape but is gated on
`env`-nonempty (cap$N captures) — decl bodies carry empty `env`, so it does not apply without
relaxing that gate. This unblocks scalar-segment→scalar-segment `let` flow first; host-step
`evalMetaArg` and guard-head reads are the follow-on slice.

**Shared-cell frame landed in slices (`252b5d53`, `89404f34`, `0b078ccb`, `7eaf3b18`).** The recipe
above is implemented: `SpineFrame` rides `FragmentContext`, each unguarded scalar segment exports
its top-level `let`s as `name → {localCells_ slot, Type}` (`CompilerBinding::spineLocal` marks the
compile-time-unvalued cell so the render-contract check is skipped), later segments resolve them
through `request.bindings` with the cells registered into `temps_` for spill coverage, and
`emitSpine`/`flushRun` accumulate `spineBindings` per body.
`MemberDefSpineLetFlows/Chains/FlowsStringAcrossSegments` prove `let x := 3` reaches
`hits := x + 1`, chains `x → y → hits = 7`, and carries a `Str` let. The host-step half then landed
for emit field args: `marshalTermExpr` grew a `TermIdentResolver`, and the emit record path passes
`spineIdentResolver()` so a bare identifier naming a frame local marshals as the shared cell —
`emit Seen{v: x}` binds `v = 5` (`SpineLetFlowsIntoEmitField` flipped its boundary expectation).
Guard and `where` reads then landed (`7eaf3b18`): an `if`/`match` condition is its own fragment, so
`emitGuardHead` wraps `emitHead` in a read-only `SpineFrame` (`exportLets=false`) — guards inherit
the shared cells for reads but bind nothing, keeping branch-local lets private across all five
condition sites (`if` then/else, match literal positive/negative, wildcard `where`).
`MemberDefSpineLetFeedsIfGuard` proves `pos > 0` runs while `small > 5` skips. Non-param `match`
subjects over spine lets then landed (`a9aa983f`): `literalMatchArms` accepts a let subject that is
exported already or pending an unguarded flush, provided `assignsName` finds no `:=`/`<-` in any arm
— arm bodies run between guard evals, so a writable subject could double-fire; params still qualify
outright and field/`var` subjects stay out. Computed subjects then generalized it (`28bd1c44`): the
gate is now `stableSubjectExpr`, which accepts any pure expression — literals, params,
never-arm-assigned spine lets, and whitelisted arithmetic/comparison/logic — since every arm guard
re-evaluates the subject and only a stable one can't change between evals; calls, field/index reads
and assignments stay scalar. Unstable subjects then landed via a scrutinee temporary (`709a7ae5`):
when the subject isn't stable but the match is top-level, has only ground-literal/wildcard arms, and
carries no spine content, the lowerer pushes `let _match<N> := <subject>` into the pending scalar
run so the shared-cell frame freezes the match-entry value and arm bodies rewriting the source can't
reach it — this also upgrades the reassigned-spine-let case from a stub to correct first-match-wins.
Branch-nested impure subjects then landed too (`593ce890`): the scrutinee splits into two paths —
top-level still rides the pending unguarded run, while a branch match seals the run, then emits
`let _match<N>` as a dedicated segment that executes under the branch guards (`runGuards = guards`)
yet force-exports the temp (`flushRun`'s new `forceExportLets`, decoupling export from
`guards.empty()`) so the arm heads resolve it — safe because `_match<N>` is unique and only that
match's equally-guarded heads read it. `spineFrameResolvable` gates the branch path so a subject
naming a branch-local or pending-run let (invisible to the dedicated segment) stays scalar where
those lets are in scope. `meta:` verb args then landed (`f20b3e83`): `mintHostStep`'s positional and
list-element identifier args now consult `spineBindings` first, so a spine-let marshals as its
shared value cell — `evalMetaArg`'s plain path reads the runtime value exactly as
`marshalTermExpr`'s `spineIdentResolver` already does for emit field args — instead of falling
through the `ident` name-channel to the bare name string. `MemberDefSpineLetFeedsMetaVerbArg` proves
it white-box (`make_cell(x)` on a spine-let 5 mints a cell holding 5, not "x"). Spine-bodied
recursion's let clobber then landed as caller-save (`e90b7271` — `lets` registry + `runSpine`
snapshot/restore; `MemberDefSpineRecursionLetsArePerActivation` reads `total == 60`). Still open:
computed args (`v: x + 1` — reproduced as `DISABLED_SpineLetFlowsIntoComputedEmitField`, spec'd
below), variable/composite patterns (need pattern bindings in arm scope), and spine `while`/`for`
back-edges. The `member:call`→`runSpine` caller-temp spill closed earlier — composition is safe by
construction and recursion is covered by the let caller-save.

**Refined storage taxonomy (traced this session — corrects the "frame" framing above):** fragment
execution actually has *three* storage classes, and the gap is narrower and more precise than "no
per-invocation frame."

1. **`#BIND`/`#RESOLVE` name-channel** — the *only* per-invocation storage. The caller's `#BIND` ops
   land args on the cursor's `+d.vars`/`+d.values` channel and the callee prologue `#RESOLVE`s each
   param name into a local (`compiler.cpp:3837-3864`). This channel lives on the pushed `#Call`
   frame and dies with it — genuinely per-call.
1. **`varsRecord` cells** — durable agent/intention/skill vars. Shared *by design* (agent state);
   this is what host steps and `result`/`out` binding already target.
1. **`temporary()`/`localCells_`/`output`/`produced` cells** — *shared compile-time arena cells*.
   `emitFragmentBody` mints every local via `temporary()` (`compiler.cpp:3851-3854`), so params,
   `let`/`var` locals, expression intermediates, and the result cells ALL live in one shared pool —
   the `#RESOLVE` only *transports* a value off the per-call name-channel into a shared cell.

So reentrancy is not a temps-only bug: a recursive call's prologue `#RESOLVE`s into the *same*
`localCells_`, clobbering the outer frame's params and locals — matching the observed
`n * fact(n-1)` corruption. The `#Call` frame holds only the return op (`compiler.cpp:3840`), not
the locals. **The real residual is therefore: fragment-local storage must become per-invocation.**
Two shapes are on the table — (a) allocate `localCells_`/temps on a per-call cell region the `#Call`
frame owns and have ops dereference through it (a frame-relative operand kind or a locals-arena edge
on the frame), or (b) keep named bindings *on* the `+d.vars` channel for the call's whole life and
`#RESOLVE` them per read instead of copying once into shared temps. Option (b) reuses the existing
name-channel but multiplies `#RESOLVE` traffic; option (a) is the conventional activation-record
shape and also gives host steps a single frame cell to consult (unifying symptom 3). Either way the
`#Call` frame — not a new side channel — is where the per-invocation locals belong, which makes this
a VM calling-convention change (`vortex_vm.cpp` `RunCall`/`RunResume` + `meta.runFragment`'s frame
push) rather than an executor-only patch. The intention `"frame"` record is the executor-side
precedent for the same idea in varsRecord clothing.

**The scoped storage already exists — P18 (verified this session):** the cursor's `+d.vars` is a
linked scope-chain, and the VM already nests it per call — `RunCall` records the caller's vars head
on the `#Call` frame (`vortex_vm.cpp:1775-1781`) and `Return`/`RunResume` restores it
(`:1798-1802`). `#BIND` pushes name→cell bindings onto that chain and `#RESOLVE` walks it. So the
per-invocation channel the frame needs is *already implemented* for named bindings — the residual is
purely that `emitFragmentBody` copies params/lets *out* of it into shared
`localCells_`/`temporary()` at the prologue and the body then uses those shared cells. Two
consequences:

- **Named bindings** (params, `let`/`var`) can become per-invocation by *staying on the vars chain*
  and `#RESOLVE`-ing per read/write — option (b), a compiler-codegen change needing **no new VM
  opcodes** (the P18 save/restore already scopes the chain). Cost: chain-walk per access vs the
  current copy-once-into-cell fast path.
- **Anonymous temps/intermediates** are *not* on the name-channel, so option (b) alone cannot fix
  them — `n * fact(n-1)` still clobbers shared temps. Full reentrancy therefore also needs per-call
  temp storage (option (a)'s frame locals region, or temps minted into a per-call arena block the
  frame owns). Named-binding scoping and temp scoping are *separable* slices: (b) alone fixes
  param/local clobbering (the more common observable corruption); temps remain the residual.

This makes the frame work a sequence of bounded slices rather than one atomic change: (1) route
named bindings through the P18 vars chain (compiler-only, reuses existing VM scoping), (2) per-call
temp/intermediate storage (the deeper VM change), (3) host-step/spine-tail frame consultation. Slice
(1) is the natural first landing and unblocks correct recursive *named*-binding behavior.

**Option-(b) refinement (verified this session — narrows slice 1's scope):** reading the `Bind`/
`Resolve` VM arms (`vortex_vm.cpp:1811-1860`) surfaces three facts that qualify the "compiler-only"
framing above:

- **`#BIND`/`#RESOLVE` are per-invocation *value snapshots*.** `Bind` mints a fresh
  `varCell`+`valCell` per execution, `writeValue`s the rendered `CellValue` (`inputs[1]`), and
  pushes onto the cursor's `+d.vars`; `Resolve` walks the chain and `render`s the bound value back
  to a `CellValue`. The chain is genuinely per-call (P18 pops it), so named bindings *would* be
  reentrant-safe. `CellValue` has no dedicated ref arm, but a cell reference already crosses values
  as `CellValue{int64_t(cellRef)}` (`relocation_marks.hpp` `refCell`) — so refs *can* ride the
  channel as int64 payloads for transient local reads, reconstructed via `static_cast<CellRef>` at
  the declared type. Two qualifications: the **relocation mark is lost** through `#BIND` (the bound
  `valCell` is a fresh unmarked int64), which only bites if the bound ref is later persisted without
  re-marking — `storeVarRef` re-marks on durable store, so transient reads are unaffected; and an
  `int64` local vs a ref local is disambiguated by the checker's declared type, not the payload.
- **Lexical scoping needs no scope-pop after all.** There is no vars-chain scope-exit op, but giving
  each binding *site* a unique name (`let x` at node N → `x@N`) removes sibling-scope collisions
  outright; `#BIND`'s push-front shadowing already gives correct innermost-wins reassignment, and
  `localReferences_`'s `Expr*`→index map can carry the per-site name. The earlier "no scope exit"
  objection dissolves under unique names.
- **The real cost is the CPS emitter, not the VM.** `resolved()` returns a `CellRef` synchronously
  for ~30 read sites, but `#RESOLVE` must be *threaded into the op chain* before its consumer (the
  emitter is continuation-passing — `resolveOp(name,out,next)` writes `out` then jumps `next`). An
  `Identifier` read happens to map cleanly (`resolveOp(name, output, continuation)` replaces
  `copyValue(output, resolved(expr), …)`), but `let`/`var`/`:=`/pattern/`for` writes and every
  non-`Identifier` local access need the same threading — a broad, regression-prone refactor of
  `emitValue`, not a small patch.

Net: slice (1) is still the right first landing and is compiler-only, and it is **not** scalar-only
— refs ride the channel as int64 for transient reads. What remains genuinely hard is the CPS
refactor cost (threading `#RESOLVE`/`#BIND` through `emitValue`'s ~30 read sites and every write
site) plus two residuals option (b) cannot reach: anonymous temps/intermediates (not name-channel)
and durable ref persistence (the relocation mark is lost through `#BIND`). Those stay on option
(a)'s per-call locals region.

**`run(code"…", args)` positional binding — RESOLVED
(`VagentFragmentTest.RunBindsPositionalArgsByParameterName`, a standing baseline failure now
green):** `run` on a `code"…"` *literal* used to lower through `emitRun` as a `#BIND`-opcode chain
(binding each param onto the caller cursor's `+d.vars`) followed by a plain `Call` opcode to the
fragment entry. Tracing `Bind`/`Call`/`step` showed `#BIND` binds `w`/`v` correctly, but `Call`'s
P18 frame push does `link(frame, +d.vars, callerVars)` — and because a link is one edge two cells
share, pointing `frame.+d.vars` posward at the vars-chain head steals that head's negward slot,
which the arena's `displacedIt` reciprocal-clear (`arena_manifold.cpp:1427`) then uses to sever
`cursor.+d.vars → head`. `Call` does not re-bind, so the callee's `#RESOLVE` prologue read an empty
chain and every param fell through to `value_or(CellValue{false})` — `w - v` produced `0`.

That sever is *intentional* for `RunCall` (it is what gives the callee a fresh scope before the
opcode re-binds params inline, atomically, at `vortex_vm.cpp:1144-1163`), but `emitRun`'s separate
`#BIND` opcodes run *before* the call, so they were orphaned. The fix routes the literal arm through
the same `RunCall`/`RunResume` pair `emitRunDynamic` and `emitMemberCall` already use: the head is
compile-time, so the box is a `namedRef(head, …, "run")` convention cell rather than a
runtime-produced Code value, arguments stage left-to-right on `+d.grab`/`+d.step`, and `RunCall`
binds each by the descriptor parameter's `+d.name` label inside its own frame — exactly where
`#RESOLVE` reads them. This also picks up the §5.2 caller-save spill the dynamic/member arms already
wrap around `RunCall`, so a recursive `run` fragment is covered too. The callsite's `+d.refs`
taxonomy loses the "call"-role record (it marked the `Call` operand's `Int64(entryOp)` slot, which
`RunCall` does not have — entry resolves through `head.+d.entry`);
`CallsiteNameRecordsAndRecipeTaxonomy` now asserts the head-valued "run" record alone.

**`run()` + owner-field captures — RESOLVED (`VagentLineageTest.RunSeesOwnerFieldCaptures`, now
green):** a `code"…"` literal that captures an owner field gets the member convention's trailing
`$owner` param (`fragment.cpp:202-223`), and `RunCall` used to skip binding it (`vortex_vm.cpp`) on
the assumption the callee's `#RESOLVE` finds the caller's `$owner` "on the shared vars rank." But
`RunCall`'s frame push severs `cursor.+d.vars`, so the callee read `false` and every `cap$N`
owner-relative `#FIND` (`compiler.cpp:2947`, keyed on `ownerCell()`) walked a `false` subject,
yielding `0` (`v + 1` → `1`, not `8`). The resolution is the "re-bind inside the opcode" option:
`RunCall` now captures the caller's own `$owner` binding off the live vars rank — the same
`#RESOLVE`-shaped `textOf=="$owner"` + `+d.values` walk — *before* the frame severs it, then
re-binds it name-keyed on the callee's fresh rank alongside the positional params. This works
because `runFragment` already binds *every* param (including `$owner`) name-keyed on
`cursor.+d.vars` (`meta.cpp:919-938`), so a member/clause caller carries `$owner` there; a caller
without one forwards nothing and the callee's `#RESOLVE` falls back exactly as before. It applies to
*both* `run` arms (literal and dynamic) and to value-position `member:call`, which share `RunCall` —
gated on the callee actually declaring a `$owner` param (`wantsOwner`), so non-vagent frontends that
never mint that name are unaffected. An earlier draft of this note claimed `$owner` reached the
callee only through executor `varsRecord`s and was unreachable on the vars rank; that was wrong —
`runFragment`'s arg binding *is* the `cursor.+d.vars` channel.

**Caller-save spill — LANDED (this session), a third shape that reaches temps:** rather than route
named bindings through the channel per-read (option b's CPS cost) or mint a frame locals region
(option a's VM change), each `RunCall` site now *spills the whole live working set* onto the
per-invocation vars chain for the call's duration. `temporary()` records every minted cell in
`temps_` (`localCells_` entries mint through it too, so the vector is locals + operand temps +
discard sinks); `spillSet(output)` snapshots it minus the result cell; `spillSaves` `#BIND`s each
under a `#f<site>.<index>` name (characters no identifier admits, so no aliasing) chained to fall
into `RunCall`; `spillRestores` `#RESOLVE`s them back in `RunResume`'s continuation. P18's per-call
vars scoping makes each invocation's spill private, so self- and mutually-recursive callees can't
clobber the caller's operand/local cells — `n * fact(n-1)` now evaluates correctly
(`MemberDefRecursionRestoresOperandTemps`: `fact(5)` was 16, now 120). Wired at both `RunCall` sites
— `emitMemberCall` and `emitRunDynamic`; the `Call`-opcode `code"…"` path needs none (each compile
mints a fresh fragment's temps). This is compiler-only, no new opcodes, and covers temps — the
residual option (b) could not. Costs and residuals: the spill set is *conservative* (every temp
minted so far, not a liveness-minimal subset — a liveness pass or per-callsite live-range tracking
is the optimization), spill `#BIND`/`#RESOLVE` traffic grows with temps×callsites, a spilled
ref-holding local loses its relocation mark through `#BIND` (transient reads fine; a later durable
store re-marks via `storeVarRef`). Statement-position *spine* member calls (`member:call` →
`runSpine`) are a separate executor path this does not spill, but the gap is narrower than feared: a
`member:call` host step runs *between* `+d.step` segments, so no scalar name-channel temp is ever
live across it, and a caller's exported spine-let lives in a per-binding arena cell the callee
cannot reach — `MemberDefSpineLetSurvivesSpineCall` proves `outer`'s `x` survives `inner`'s whole
spine (`hits` reads 31). Spine-bodied recursion through an `if` guard already runs —
`MemberDefSpineRecursionThroughIfGuard` recurses `countdown` and
`MemberDefSpineRecursionParams- ArePerActivation` shows params bind per call (`sumn` sums to 6).
What remains genuinely open is *spine-let* scope under recursion: a `let` is a compile-time-unvalued
cell shared through the one `spineBindings` map, so every activation reads the deepest write —
reproduced as `DISABLED_MemberDefSpineRecursionLetsArePerActivation` (`total` collapsed to 0, not
60). **Fixed by caller-save** (below): `MemberDefSpineRecursionLetsArePerActivation` now passes with
`total == 60`. Agent vars and params needed none (vars are shared state by design, params bind per
call). Scalar/ expression-position recursion (the `RunCall`+spill path, including `let`-bound locals
per `MemberDefLetLocalSurvivesScalarRecursion`) was already the covered case.

**Spine-let caller-save — LANDED:** the cheaper of the two fixes, save/restore of the clause's let
cells around each `member:call`, mirroring the `RunCall` spill. Two coordinated pieces, both in. (1)
*Registry* — `emitSpine` (`decls.cpp`) already accumulates every exported `let` into `spineBindings`
(`CompilerBinding{cell,type,stateSide=false,spineLocal=true}`); after the statement loop it walks
the map and writes each `spineLocal` cell's arena index as an `Int64` into a `lets` varsRecord on
the clause — a `+d.values`/`+d.step` chain exactly like the `guard` record's head list, under a
field name `+d.step` never ranks, so `runSpine` enumerates it with the same `varsRecord`/`rankAfter`
walk and cells-as-`Int64` matches the guard-head encoding (`arena.asInt64(gv)` → `CellRef`). (2)
*Save/restore* — `runSpine` (`executor.cpp`) reads the clause's `lets` chain once per activation
into a `CellRef` vector; in the member loop the `member:call` host step is the only dispatch that
re-enters `runSpine` (emit and the meta verbs never do), so it alone snapshots each let cell via
`core.render(cell)` (`optional<CellValue>`) before `runHostStep` and restores via
`core.writeValue(cell, 0, std::nullopt, value)` after. LIFO nesting makes self- and
mutually-recursive calls correct: each frame protects its own level's cells on the C++ stack. All
exported lets are snapshotted conservatively (the spill's whole-working-set precedent — liveness is
the optimization, not the fix); a `CellValue` that is itself a cell ref restores by identity, so
ref-typed lets survive; cells with no rendered value are skipped (an unwritten let has nothing to
restore, and a later `let` segment overwrites any callee write anyway). The per-activation frame
remains the cleaner long-term shape but needs segment reads routed through indirection —
save/restore works with the baked cell refs as-is.

**Computed emit/term args — top-level slice LANDED:** a bare-ident field (`emit Seen{v: x}`)
marshals as the spine-let's shared cell, but a *computed* field (`v: x + 1`, a `Binary`/non-literal
expr) made `marshalTermExpr` return its "does not lower" diagnostic; in `emitOne`'s host-verb path
that error fell to the stub fallback (`decls.cpp` ~2078), which minted a no-op `Unit` head — the
emit lowered "successfully" yet never reached the outbox (`entries.empty()`).

**Fix that landed — hoist to a spine-let temp (lowering-only, no executor change).** The match
scrutinee already proved the pattern (`decls.cpp` ~1810): an unstable expr freezes into
`let _match<N> := <expr>` pushed onto the scalar `run`, force-exported, then referenced by ident.
`emitOne`'s host-verb branch now does the same per computed emit field: when
`verbStmt->kind == ExprKind::Emit`, top-level (`guards`/`runGuards` empty), and its
`children.front()` operand is a `Record` with field children, each direct field child whose kind is
outside `{Identifier, Record, Term, String, Integer, Float, Boolean}` (what `marshalTermExpr`
accepts) is computed. For each, a unique `_emit<N>` temp is minted (same clash check as `_match<N>`:
`spineBindings`/`fields`/`params`/pending `run` lets, counter `emitSeq`), a `Let` expr binds it to a
`cloneExpr` of the field, it's pushed onto `run`, and the field child is rewritten to an
`Identifier(_emit<N>)` on a `cloneExpr`'d emit (`emitRewrite`). The existing
`flushRun`+`mintHostStep` then runs unchanged — the scalar segment computes `x + 1` reading
spine-let `x`, exports `_emit<N>` to `spineBindings`, and `marshalTermExpr`'s `spineIdentResolver`
resolves the field ident to that cell. Verified: `SpineLetFlowsIntoComputedEmitField` (`v: x + 1` →
6\) and `ComputedEmitFieldsHoistIndependently` (mixed literal + two computed fields → 6/10/"hi").

**Guarded emits landed too.** The same hoist now covers `emit` inside `if`/`match` branches: a
guarded emit's temps can't ride the shared run (its unguarded flush wouldn't export them), so they
get match's dedicated force-export segment — `flushRun` seals the pending run, `runGuards = guards`,
temps push, `flushRun(forceExportLets=true)` — which executes under the branch guard yet publishes
each `_emit<N>` for the equally-guarded emit head. Because that segment can't see branch-private
lets, every computed field must be `spineFrameResolvable` (all idents in `params`/`fields`/
`spineBindings`); a field naming a branch-private `let` stays stubbed
(`GuardedComputedEmitBranchPrivateLetStaysStubbed`). Verified: `GuardedComputedEmitFieldHoists`
(`if x > 0 then emit Seen{v: x + 1}` → 6).

**Extended to `tell`/`believe`/`revise` (landed).** The hoist now generalizes past emit: `emitOne`'s
host-verb branch collects the `marshalTerm`-bound arg slots per verb — emit walks its event `Record`
operand's field values (the operand node is the event name and must survive), `tell` walks
`children[1]` (its payload; `children[0]` is the peer name), and `believe`/`revise` walk
`children[0]` — then freezes every non-marshalable leaf, recursing `Record`/`Term` the way
`marshalTermExpr` does, into `_emit<N>` temps under the same top-level/guarded rules.
`tell`/`believe`/`revise` also needed `spineIdentResolver()` at their `marshalTerm` sites
(`decls.cpp:872`, `:1205`) — scoped to those kinds so `untell`'s retraction patterns and `forget`'s
`?x` captures keep literal names. Verified: `TellComputedTermArgHoists`,
`GuardedTellComputedTermArgHoists`, `BelieveComputedTermArgHoists`,
`BelieveNestedComputedTermArgHoists`, `ReviseComputedTermArgHoists` — `reading("left", x + 1)`
marshals `("left", 6)` through both the outbox and the belief bank, `seen(Point{x: x + 1})` freezes
the leaf one `Record` level down (the flat `+d.step` splice reads `[Point, 6]`), and a `revise`
carrying `x + 1` clears the predicate's bank then asserts the computed fact. This is the *reachable*
nested case the emit recursion anticipated: term args accept `Record`/`Term` shapes. `revise` is
ground-term like `believe` (the checker's `term(…, kind == Forget)` pattern flag is `false` for it),
so it shares the same tail and needed no pattern exclusion.

**Residuals:** the leaf-walk is defensive for emit (scalar field values can't hold `Record`/ `Term`)
but live for `tell`/`believe`/`revise`/`ask`/`await`/`adopt`/`achieve`/`install`/`mount`. The only
verbs' computed/nested args still without a hoist are `forget`'s/`untell`'s generic tail — and those
need pattern-aware handling (`LogicVariable` captures must not become `let` RHS), as does
`await ?x`, all gated on the same pattern marshaler. Each is the same pattern at a new arg-root
site.

**Extended to `ask` (landed).** `ask`'s `peer.question(args)` payload marshals each arg via
`marshalTerm` at `decls.cpp:905` — now with `spineIdentResolver()` — and the hoist walks the Call's
`children[1..]` arg slots (children[0] is the callee `Field`). Verified: `AskComputedTermArgHoists`
— `stock(x + 1)` stages a request whose payload cell carries `6` on `+d.step`. One execution-model
fact the test had to respect: **plan bodies run one spine member per intention per execution** — the
temp-let segment and the ask step land on separate turns, so the repro needs a second `execution()`
before the outbox drains. (An earlier single-turn read looked like a
"scalar-segment-before-suspension" bug; instrumenting the plan runner showed `spine=2`, step 0 the
`let` segment `ok`, step 1 the ask — purely incremental scheduling, not a defect.)

**Extended to `await` (landed) — and the scalar-read gap it exposed is fixed.** `AwaitTerm`'s
awaited term (`children[0]`, `decls.cpp:1107`) gets `spineIdentResolver()` and the hoist walks the
same single root as `believe`/`revise`; `AwaitEvent` carries no term so it is absent. The checker's
pattern flag (`term(…, true)`, checker.cpp:3141) means `?x` `LogicVariable`s are legal here, so the
leaf-walk's `marshalable` predicate now treats `LogicVariable` as pass-through — a pattern atom is
never a `let` RHS; the ground `marshalTerm` still refuses it downstream, so `await seen(?x)` remains
the pre-existing pattern gap, not a regression. Verified end-to-end:
`BeliefAwaitComputedTermArgHoists` — `await price("oil", x + 1)` parks, ignores `price("oil", 5)`,
wakes on `price("oil", 4)`.

Landing it surfaced a deeper runtime gap worth its own note: a computed/spine-let scalar marshals as
a **bits-only** cell (§5.5 — `writeValue`/`makeScalarCell` clear content, so `textOf` is `""`), but
`beliefTermEquals` and `unifyCollect` compared args by `textOf` alone — so `seen(_emit0 → 4)` never
matched `seen(4)`. Both now share a `cellFactValue` read (typed bits first, then the literal text
parse `factValue` already did) and fall back to it when `textOf` differs *and* a typed scalar kind
(`Int64`/`Double`/`Bool`) is present — `ValueKind::None` pairs (compound heads, plain text) keep
strict text identity, so functor-vs-scalar comparisons can't false-positive.
`ComputedFactUnifies AndEqualsLiteralPattern` proves `level(6)` unifies+equals a computed
`believe level(x + 1)` fact while `level(5)` refuses. This retroactively completes the earlier
verbs: `tell`/`believe`/`revise`/ `ask` facts asserted with computed args are now matchable, not
just inspectable.

**Extended to `achieve`/`adopt` (landed).** Goal calls marshal through `marshalArg`, a different
vocabulary than `marshalTermExpr` — typed `makeScalarCell` literals for positional param binding, a
nested-`Call` term-ref arm, and (until now) no identifier resolution. `marshalArg` gained an
optional `TermIdentResolver` (threaded through its `Term`→`marshalTerm` and `Call` recursion), and
`marshalGoalCall` forwards `spineIdentResolver()` at the `achieve`/`adopt` sites only — the shared
callers (`install`/`mount` payloads, meta-args, `capcall`, `member:call`) keep the empty resolver.
The hoist's arg-root switch merges `adopt`/`achieve` into `ask`'s arm: the operand `Call`'s
`children[1..]` are the args (`[0]` is the goal-name `Identifier`, which must survive). The
unchanged `marshalable`/walk then does the right thing for goal args because the checker types them
as scalar *values* (`construct`→`arguments`→`infer`): `Call`/`List`/`Binary`/`Field`/`Index` leaves
hoist whole into `let _emit<N>` temps that `argValuesOf` reads back as one flat arg each — which
also sidesteps the `+d.step` flattening that made nested `Call` args mis-bind before.
`Record`/`Term` stay `marshalArg`-shaped (`Record` still honestly refuses — positional binding can't
carry a field-spliced term). Verified: `AdoptComputedTermArgHoists`
(`let x:=5; adopt Work(x+1)`→`Work(6)`→`v>5`→`High`), `AdoptSpineLetIdentArgResolves` (bare
`x`→resolver, no hoist), and `AchieveComputedTermArgHoistsAcrossPlanSegments` — the plan body's
`let`/`_emit<N>`/achieve members each take their own execution turn, and the computed arg still
binds across the segment boundary.

**Extended to `install`/`mount` (landed).** The call payload marshals through `marshalCallPayload`,
which gained the same optional `TermIdentResolver` and forwards it to `marshalArg`. The
statement-position `install S(args)`/`mount B(args)` host step passes `spineIdentResolver()` — it
runs inside a spine body, so payload args resolve `_emit<N>` temps and spine-lets exactly like goal
calls. The member-declaration creation form (`install Walker(7)` directly in an agent/skill body,
`decls.cpp:3049`) deliberately keeps the empty resolver: it lowers outside `emitSpine`, where
`spineBindings` could hold stale frame cells. The hoist merges `install`/`mount` into the shared
operand-`Call` arm — `children[0]` is the skill/behavior name `Identifier` (survives),
`children[1..]` are the args — and the unchanged `marshalable`/walk applies because `argValuesOf`
binds them positionally as scalar values, same as goal args. Verified:
`InstallComputedTermArgHoists` (`let x:=5; install Walker(x+1)` seeds `speed=6` on the instance
frame) and `MountComputedTermArgHoists` (`mount Counter(x+1)` seeds `count=6` on the `d.behavior`
instance). `InstallMemberRunsBeforeInitialize` confirms the creation-member path is untouched.

**Alternative — subfrag + runtime field eval (heavier, keep as fallback):** give `marshalTermExpr` a
computed-expr resolver that `emitHead`s each computed field into a `subfrag`-marked scalar cell (the
`mintMemberCallStep` arg loop, `decls.cpp:1586-1600`, with `spineBindings`-aware bindings so
spine-lets bake their cell refs), then have `runHostStep`'s emit arm (`executor.cpp:1450`) walk the
payload's `+d.step` field children, `runFragment` each `kind=="subfrag"` cell, and `writeValue` the
result before `stageOutbox`. Needed only if temp-hoisting proves insufficient (e.g. a field whose
expr can't be a spine-let temp). The same machinery generalizes to `goal`/`achieve`/`tell` term args
— emit is the first consumer either way.

**Nested/conditional spine calls — verified gap (this session):** `spineCallOf`/`valueSpineCallOf`
match only *bare top-level* `Call`/`:=` statements (`decls.cpp:1221`,`:1239`). A spine-bodied callee
invoked inside a compound statement — `if n>0 then recur(n-1)`, a `while` body, a nested block —
falls through `emitSpine`'s `run.push_back` into a scalar segment, where `emitMemberCall` lowers it
as `RunCall`→`runFragment`. A spine root has no `+d.entry`, so the `RunCall` refuses at run and the
spine aborts silently (observed: `emit` fired once, the post-call segment never ran, field stayed at
its seed). Two routes close it, both architectural: (a) spine-level conditional steps — `decls`
emits a guard scalar segment plus a `member:call` step `runSpine` skips when the guard is false
(coordinated `decls.cpp` + `runSpine` change), or (b) a fragment-level spine-call verb — a
`hostCall`-style op serviced by `VortexStdLib::call` that bridges back into the executor's
`runSpine`, making spine defs scalar-callable from any expression position. Route (b) also unlocks
spine defs as `RunCall` targets generally; route (a) is the narrower conditional-execution fix.

**Route (a) mechanism — worked out (this session):** the guard does not need a new value channel —
it reuses the clause-guard convention. A compound condition lowers once via `emitHead` to a
Bool-producing fragment *head cell* (the same head `on X [cond]`/`where cond` clauses already mint
on `+d.grab`). `emitSpine` then attaches that head to each spine member the compound guards as a
`guard` varsRecord — the field name `await` already uses (`executor.cpp` `field("guard")`). In
`runSpine`'s member loop, before dispatching *either* a host step or a scalar segment, read the
member's `guard` record and `meta.runFragment(head, args, …)` it to a Bool — skip the member when
false. Because scalar segments and `member:call` steps are both `+d.step` members, one check covers
both, so `if c then { scalarStmt; memberCall }` guards them uniformly. `else` needs the negation —
either a `not` head or a polarity flag on the guard record; nested compounds AND their guards.
`while`/`match` re-evaluation per iteration is a later slice. First slice: single-level
`if cond then { … }` no-`else` — which is exactly the verified `if n>0 then recur(n-1)` recursion
case. The remaining hard part is the `decls` compound-walker (push each contained statement's
members under the guard while keeping `flushRun` segment boundaries correct), not the executor.

**Route (a) slice 1 — LANDED (`110ed02c`):** `if cond then {…}` *and* `else` now lower inside
spine-bodied member defs. `emitSpine`'s flat loop became a recursive `emitOne(stmt, guards)`; each
branch's condition lowers once via `emitHead` to a Bool head (the `else` gets a `not`-negated head)
and attaches to every produced member — host step, `member:call`, or scalar segment — as a `guard`
varsRecord whose `+d.step` chain holds one Int64 head ref per enclosing compound, so nested `if`s
AND. `runSpine` reads the chain per member and `runFragment`s each head with the spine's args,
skipping on any false Bool; a refusing guard faults like a refusing segment. Two detector fixes were
required for the feature to engage at all: `stmtHasSpineContent` recursively finds spine content
inside compound branches (skipping `if`/`while`/`for` condition slots), and both `bodyNeedsSpine`
and the spine-flag fixpoint now use it — a `def` whose only host verb sits inside `if` finally gets
a spine. Verified by `MemberDefIfGuardRunsSpineStepsOnlyWhenTrue` (`gate(0)` skips on `0 > 0` false,
`gate(2)` runs on `2 > 0` true → `hits=1`, one `Tock`); Vagent 537/540, the 3 failures the known
pre-existing baseline.

One correctness subtlety the slice surfaced and fixed: a scalar comparison is *guard-style* —
`n > 0` yields its right operand `0` on success and fails on false, never a Bool — while a bare Bool
test gates on truthiness (`boolGate`). Reading the guard head's result for truthiness therefore
skipped `n > 0` (it produced `0`). Each guard head now lowers the test wrapped as
`if cond then true else false` (`boolify`), letting scalar `if` apply its own split and always yield
a canonical Bool; the `else` arm wraps the same test with swapped literals. This also makes Bool
`==`/`!=` tests and degenerate non-Bool tests behave exactly as scalar `if` does.

Residuals this slice leaves: `while`/`match`/`for` still lower as opaque scalar segments; and
value-position spine calls into clause-local `let`/`var` bindings and skill/behavior member fields
remain scalar-only. Their mechanisms differ from `if`'s and are *not* one-time member guards:

- **`while`/`for`** need a *loop*, not a guard — the spine's `+d.step` runs members linearly once,
  so a repeating body needs either a back-edge/jump member or a recursive `member:call` whose loop
  state lives on agent fields (params/locals don't survive the call). Scalar `while`/`for` already
  lower via `ChoiceDepth` loops when the body is pure scalar; only spine-content bodies gap.
- **`match`** is closer to `if` — each arm's *pattern test* is itself a produce-or-fail fragment
  (`emitPatternTest`, incl. constructor patterns and `where` guards), so an arm's members could
  carry a `boolify`'d pattern-test head. But first-match-wins needs *cumulative exclusion* (arm k's
  guard must AND `not` every earlier arm's match), and pattern-bound variables (`Some(x) => …x…`)
  must reach the arm's scalar segments — the activation-frame/scope gap, not yet solved.

The `if` mechanism (guard varsRecord + `boolify`'d cond head + `runSpine` skip) is the template;
`match`'s literal-pattern subset is the nearest tractable extension once arm-exclusion guards are
designed.

**Match slice — LANDED (this session):** the literal-pattern subset now lowers as spine steps.
`literalMatchArms` admits a `match` only when its subject is a *parameter* `Identifier` (guard heads
compile in the spine's `params` scope, so a param resolves and — bound once, immutable — every arm
guard reads one value; a `let` local doesn't resolve there and a field/`var` subject is mutable
across arm bodies) and every arm pattern is a ground literal
(`Integer`/`Float`/`String`/`Boolean`/`None`/`MicroVersionLiteral`) or a trailing `_` wildcard. Each
literal arm mints two Bool heads — `boolify(subject == lit)` and its negation — and arm *k*'s
members carry the positive head plus every earlier arm's negated head, so the guards vector's AND
gives first-match-wins even for duplicate literals and the wildcard fires only when nothing earlier
did. `stmtHasSpineContent` now recurses into `MatchArm` bodies so a `def` whose only verb sits
inside `match … =>` gets a spine and degrades only the non-literal match segment rather than
stubbing whole. Verified by `MemberDefMatchLiteralArmsDispatchOnParam` (`"a"`/`"b"`/`"z"` →
first/second/wildcard arms) and `MemberDefMatchDuplicateLiteralFirstMatchWins` (two `1` arms: only
the first fires; `7` → wildcard).

**`where` guards — LANDED (same session):** literal/wildcard patterns bind nothing, so an arm's
`where` cond sees only params and fields and lowers as part of the arm's match condition. Each arm's
Bool condition is the literal test `and`-ed with its `where` (`matchExprOf`), and the negation head
negates that *whole* condition — an earlier arm excludes a later one only when its full
`lit AND where` held, so `5 where c` falling through still lets a plain `5` arm fire (the exclusion
must not reduce to `NOT(lit)`, or a failed `where` would wrongly shadow the fallback). A wildcard's
`where` is its only condition. Verified by `MemberDefMatchWhereGuardFiltersArm`
(`5 where n > threshold` reads the agent field, takes the guarded arm at threshold 3, falls to plain
`5` at threshold 10). Still scalar: variable/composite patterns and non-param subjects —
`emitPatternTest`'s job, unchanged.

Slice-1 exit gate — **PASSED**: an agent `def`/`answer` whose body mixes `believe`/`emit`/meta verbs
with scalar segments lowers as a spine, an `on` clause calls it in statement position, and the verbs
execute (observable via a following `emit` the test reads back —
`MemberDefHostVerbBodyRunsThroughSpine`, `MemberDefSpineCallPassesArgsAndChains`).

Slice-2 (agent-field value-position) exit gate — **PASSED (`8127e887`)**: `x := helper()` binds the
spine's scalar tail to agent `Field` `x` (`MemberDefValuePositionBindsFieldTail`), and nested
value-position calls keep independent tails (`MemberDefValuePositionNestedTailIsolated` — `a` gets
`mid`'s 20, `b` and `leaf_val` get `leaf`'s 7). The remaining value-position surface — clause-local
`let`/`var` targets and skill/behavior member fields — still needs the universal activation frame.

______________________________________________________________________

### Stage 2: Atomic `register`, `validate` Repair, Fuel Billing & Lineage (`P1`–`P6`, `P8`)

Stage 2 runs in parallel across **Track A**, **Track B**, and **Track D** (with Track C wiring the
1-line `drainPendingRegisters()` call at `executor.cpp:3029`).

#### Track A: Descriptor/Param Collision Fix (`P2`) & Checker Typing (`P4`)

1. **Reserve Descriptor Channel Keys as Parameter Names (`apps/common/xanadu/vagent/checker.cpp`):**
   - In fragment and declaration parameter checking (`checker.cpp`), refuse any parameter named
     `"result"`, `"produced"`, `"pure"`, `"closed"`, or `"arity"` with a diagnostic citing `P2`
     (preventing a parameter's `d.vars` record on the descriptor from colliding with
     `descriptorField` at `meta.cpp:654-663`).
1. **Make `RunResume` First-Match (`apps/common/xanadu/vortex/vortex_vm.cpp`) — landed:**
   - `OpcodeKind::RunResume` now stops at the first `d.vars` match (`!resultVal`/`!producedCell`
     guards + early `break`, `vortex_vm.cpp:1194-1208`), matching `descriptorField`'s first-match
     semantics.
1. **Type Stage 2 & Ergonomic `std:meta` Additions (`checker.cpp:966-1025`, `:1138-1264`):**
   - Add reserved-name checks (gated behind `import std:meta`) and type signatures in
     `checker.cpp:966-1025`:
     - `register(h: Cell): Code<Cell>` (impure)
     - `register_all(hs: List<Cell>): List<Code<Cell>>` (impure)
     - `registration(h: Cell): Str` (pure)
     - `dim_named(name: Str): Cell` (pure)
     - `as_body(c: Code): Code<()>` (pure; parameter uses the bare `Code` wildcard
       `Type{"Code", {}}` so any `Code<T>` narrows to `Code<()>` after descriptor verification, per
       `design/vagent-metacircular-compiler.md` §3.2 and §4 D7)
     - `head_of(c: Code): Cell` (pure; unboxes any `Code<T>` handle to its underlying `Cell` head so
       authors can pass it to `registration`, `validate`, `label_of`, etc.)
     - `var_of(owner: Cell, key: Str): Cell` (pure; reads `owner`'s `d.vars` record for `key` so
       `fault:<label>` tombstones and `$validate_error` diagnostics are inspectable in-language)
     - `make_cell(val: <any>): Cell` (impure special form `MetaForm::MakeCell` in
       `checker.cpp:1138-1163` accepting `Int`, `Float`, `Str`, or `Cell`).

#### Track B: `validate`, Fuel, `registerCode`, `+d.lineage` & `learnGate` (`P1`, `P3`–`P5`, `P8`)

1. **`P1` — Repair `MetaRuntime::validate`
   (`apps/common/xanadu/vagent/meta.cpp:94, 102-158, 490-623`):**
   - **Two-hop control-flow target resolution (`meta.cpp:593-620`):** Use
     `core_.rawWingSlotsOf(op, /*rightWing=*/false)` (`P11`) to inspect raw left-wing slot cells and
     resolve `slotCell → operandCell (via asInt64) → targetOp (via asInt64)` for the emission
     convention (`compiler.cpp:1201-1240`, `:1967-2018`):
     - `Jump`, `Call`, `Choice`: left-wing slot 0 names a ref-box cell whose `asInt64` is the target
       op cell.
     - `Branch`: left-wing slot 1 names a ref-box cell whose `asInt64` is the `onTrue` target op
       cell.
     - `RunCall`: left-wing slot 2 (`compiler.cpp:2017`) names a ref-box cell whose `asInt64` is the
       `failOp` target op cell (while `runCall +d.spin` is `runResume`).
     - `RunResume`: left-wing slot 1 (`compiler.cpp:2009`) names a ref-box cell whose `asInt64` is
       the `failOp` target op cell.
     - Verify every resolved target satisfies `arena.contains(target) && isOpCell(target)` and
       enqueue it into `frontier`.
   - **Refuse unsupported op-bearing regions (`design/vagent-metacircular-compiler.md:333-339`):**
     If any visited op carries `±d.contract` links or if any parameter cell on the head's descriptor
     carries a `+d.spin` pipeline head, refuse in `validate`
     (`"validate: contract or parameter pipeline op-graphs are out of v1 scope"`).
   - **Admit bound-output `New` under `runReachable` (`meta.cpp:566-569`):** Remove the
     unconditional rejection of bound-output `OpcodeKind::New` when `options.runReachable` is true
     (`compiler.cpp` emits 4-in/1-out `New` for `cells"..."` creation steps inside fragment bodies;
     purity is already enforced by `options.expectPure && impure.contains(*ordinal)` at
     `meta.cpp:570-571` because `New` is in `kImpure` at `meta.cpp:173`).
   - **`Linked` 3/4/6-in Arity in `kArity` (`meta.cpp:121`, `:507-522`):** Add
     `{static_cast<std::int64_t>(OpcodeKind::Linked), 3, 1}` and
     `{static_cast<std::int64_t>(OpcodeKind::Linked), 6, 1}` alongside `{..., 4, 1}` in `kArity`
     (`meta.cpp:121`, matching `vortex_vm.cpp:812-875`), and change `arity` in `validate`
     (`meta.cpp:507`) to `std::map<std::int64_t, std::vector<std::pair<std::size_t, std::size_t>>>`
     so an opcode with multiple valid wing signatures matches any of its triples.
   - **Zero-Mint Seen-Set (`meta.cpp:528-554`):** Delete `nextSerial()` and the per-op
     `arena.link(cell, binds_.dims.validate, ...)` tag mints in `validate`; rely solely on the
     in-memory `std::set<CellRef> seen` (`meta.cpp:543`). `validate` becomes strictly read-only (0
     cells minted, 0 links written; saves $O(N_{\text{ops}})$ cell and link allocations per call).
   - **Fix Stale Diagnostic (`meta.cpp:557`):** Report `[0, ceiling]` instead of `[0, Linked]`.
1. **`P3` — Bill `consumeWork` Across `MetaRuntime` Walks (`meta.cpp`):**
   - Bill `core_.arena().consumeWork()` per visited cell in:
     - `validate` (`meta.cpp:490-623`): per visited op cell and wing slot cell, enforcing
       `limits_.maxRegisterOps` (default `512`).
     - `verifyClosed` (`meta.cpp:2700-2823`): per recipe member and `+d.refs` record.
     - `programCells` (`meta.cpp:2156-2175`): cache the `std::set<CellRef>` on `MetaRuntime` keyed
       by `(binds_.programRoot, binds_.lineage ? binds_.lineage->imageExtent : 0)` and bill
       `consumeWork()` per cell on cache build.
     - `reify` (`meta.cpp:1428-1715`): per cloned cell, link tuple, and ref record.
1. **`P5` — Native 2-Degree `+d.lineage` Rank at `reify` (`meta.cpp:1709-1715`):**
   - When `reify(CellRef head)` mints `newHead`:
     - Link `newHead` into `head`'s **`d.lineage`** rank immediately **negward of `head`** so the
       rank order is `twin_k +d.lineage → ... → twin_1 +d.lineage → head` (`head` is always the
       posward terminus of its lineage rank, and each new `reify` splices `newHead` immediately
       before `head` using `arena.linked(head, binds_.dims.lineage, Negward)`):

       ```cpp
       if (const auto prev =
               arena.linked(head, binds_.dims.lineage, Negward)) {
         zigzag::expectWritten(
             arena.link(*prev, binds_.dims.lineage, Posward, newHead));
       }
       zigzag::expectWritten(
           arena.link(newHead, binds_.dims.lineage, Posward, head));
       ```

     - **Why this exact 2-degree rank geometry (`ZIGZAG-2`):**

       1. Every cell on `d.lineage` has at most 1 posward and 1 negward neighbor (strictly 2-degree;
          arbitrary numbers of `reify` calls on the same `head` never evict prior twins).
       1. Walking `+d.lineage` posward from any twin (`zigzag::rankTail(arena, twin, dims.lineage)`)
          reaches the original `source` head (`design/vagent-metacircular-compiler.md:555-557`).
       1. Walking `-d.lineage` negward from `source` enumerates **all-time twins** of `source`!
       1. Because `d.lineage` uses native ZigZag links rather than `Int64` ref-carrier cells,
          `ArenaManifold::promote()` relocates every edge automatically across checkpoints with
          **0** extra cells and **0** P16 ceremony overhead.
1. **`P4` & `P8` — Implement `registerCode`, `registerAll`, `registration`, `dimNamed`, `asBody`,
   `varOf`, and `learnGate` (`meta.cpp`):**
   - **Request-time checks in `registerCode(CellRef head)`
     (`design/vagent-metacircular-compiler.md:282-355`):**
     1. Verify `arena.contains(head)`, `!isOpCell(head)`, `head +d.entry` exists, `head +d.values`
        (descriptor) exists, and `labelOf(head)` is non-empty and does not start with reserved
        prefixes (`"decl:"`, `"patch:"`, `"boot:"`).
     1. **Idempotency (`ZIGZAG-7`):** If `registration(head) == "committed"` (i.e.,
        `kindRegistered(head)` or `imageRef(head)`), return `head` immediately without re-walking or
        re-linking. If `registration(head) == "pending"`, return `head` idempotently.
     1. Check label collision against existing heads on `d.code`, `d.kind-registered`, and
        `d.pending-reg`.
     1. Check `limits_.maxRegisteredHeads` (default `256`) and `limits_.maxPendingRegisters`
        (default `64`).
   - **Immediate Path (`arena.outstandingMarks() == 0 && vm_.scopedDepth() == 0`):**
     - Run fused enumeration + `validate(head, {.runReachable = true})` + `verifyClosed(head)` +
       callee terminus check (every `run`/`call`-role name record on `+d.refs` must resolve to a
       committed head).
     - On failure: write `fault:<label>` on `agentCell +d.vars` and return `std::unexpected`.
     - On success: for every op cell in the enumerated op set, call
       `vm_.setOpcodeKind(op, static_cast<OpcodeKind>(*arena.asInt64(op)))`; call
       `registerHead(head)` (filing `head` on `d.code` if not already present); and append `head` to
       `agentCell +d.kind-registered` (checking `!kindRegistered(head)` first).
   - **Deferred Path (`arena.outstandingMarks() > 0 || vm_.scopedDepth() > 0` — Universal
     Deferral):**
     - Do **not** mutate `vm_.opcodeMap_` and do **not** link `head` onto `d.kind-registered` or
       `d.code` (`WRITER-4`, `ZIGZAG-6`).
     - Mint a trailed request cell `req = arena.makeScalarCell(static_cast<std::int64_t>(head))`
       (with an optional `$batch_id` scalar link when called from `registerAll`) and append `req` to
       `agentCell +d.pending-reg`.
     - If the enclosing choice point or turn rolls back (`failTurn`, `executor.cpp:260-265`), the
       arena trail unwinds `+d.pending-reg` completely.
     - During the pending window, `registration(head)` sees `head` on `+d.pending-reg` and returns
       `"pending"`. If the caller invokes `run(c)` before turn commit, `RunCall` fails closed
       (`produced = false`) and `MetaRuntime::runFragment` sets
       `MetaRunOutcome::detail = "pending_registration"`.
   - **Non-Reentrant Two-Pass Drain (`drainPendingRegisters()`):**
     - Invoked when `arena.outstandingMarks() == 0 && vm_.scopedDepth() == 0` at post-commit
       (`executor.cpp:3029`). Guarded by `bool drainingRegisters_{false}`.
     - Pop all request cells off `agentCell +d.pending-reg`.
     - **Pass 1 (Per-Head & Batch Validation with Fixed-Point Callee Check):**
       - Validate each candidate head $h_i$ (`!isOpCell`, `validate`, `verifyClosed`).
       - Verify that every static `run`/`call`-role referent on $h_i$'s `+d.refs` resolves to a head
         in $\text{committed} \cup \text{surviving\_pending}$. If a callee in the same drain unit
         fails validation, transitively fail its callers in the drain unit
         (`design/vagent-metacircular-compiler.md:382-387`).
       - If any member of a `registerAll` batch (`$batch_id`) fails, fail all members of that batch.
     - **Pass 2 (Commit Survivors & Write Tombstones):**
       - For each surviving head $h_i$: register its enumerated op set via `vm_.setOpcodeKind`,
         append $h_i$ to `agentCell +d.code` (`registerHead`) and `agentCell +d.kind-registered`.
       - For each failed head $h_j$: write `fault:<label>` on `agentCell +d.vars` with the refusal
         reason (`genesis.cpp:219-228` pattern); $h_j$ is never added to `d.kind-registered` or
         `d.code`, so `registration(h_j)` returns `"absent"`.
   - **`learnGate` Hard `validate` Arm & `learnCopies` Audit (`P8`, `meta.cpp:2174-2196`,
     `:2504-2520`) — audited & landed:**
     - `learnGate` (`meta.cpp:2174-2196`) now runs
       `validate(head, {.runReachable = false, .expectPure = pureRequired})` after `headShape`,
       `installed`, and `learnable` (`verifyClosed`). This closes the malformed-graph and
       forged-`pure=1`-descriptor gap (rejecting bad wing arities, out-of-range opcodes, broken
       control targets, contract graphs, and impure ops smuggled into `pureRequired` test/guard
       arms) while keeping `runReachable = false` so minimal non-`Return` store fixtures
       (`vagent_genesis_test.cpp:866`, `vagent_p16_test.cpp:125`, `vagent_plasticity_test.cpp:974`)
       and `§6.6` `fail-until-resume` graphs (`validate` never inspects `+d.refs` `run`-role
       records) remain admissible. Pinned by `VagentMetaTest.LearnGateValidatesOpGraphAndPurity`.
     - **`learnCopies` (`meta.cpp:2504-2520`) intentionally does NOT call
       `registerCode(*installed)`:**
       1. `registerCode` (`meta.cpp:3566-3573`) files `head` onto both
          `agentCell +d.kind-registered` and `agentCell +d.code` (`registerHead`), violating
          `learnCopies`'s two-twin contract (only `registered` belongs on `d.code` as named by
          `d.patch`; `installed` attaches solely to the clause or symbol).
       1. `undoPatch` (`meta.cpp:2904-2918`) only unlinks patch-named `registered` heads from
          `d.code` and never sweeps `d.kind-registered`, so calling `registerCode(*installed)` would
          leak orphaned heads across `unlearn`.
       1. Under live turn marks (`arena.outstandingMarks() > 0`), `registerCode(*installed)`
          enqueues `*installed` onto `d.pending-reg` (`meta.cpp:3529-3546`), causing
          `runFragment(*installed)` (`meta.cpp:853-862`) to fail closed with
          `"pending_registration"` before turn commit.
       1. Band A ops (`<= FieldSet`) content-decode directly in `VortexVM::getOpcodeKind` without
          `opcodeMap_` entries; any future Band B op-kind binding for `reify`-cloned `installed`
          twins must populate `vm_.opcodeMap_` without filing onto `d.code`.

#### Track D: Genesis Carrier Pass, Eviction Policy, Worker Memoization, and P16 (`P6`)

1. **Genesis `(b½)` and `(e)` Unified Sweep (`apps/common/xanadu/vagent/genesis.cpp:529-610`):**
   - In `replayPatch` (`genesis.cpp:257-261`), when `meta.reify(*head)` produces an installed copy,
     register its op cells via `meta.registerCode(*copy)` (`outstandingMarks() == 0` in
     `runGenesis`, so it applies synchronously).
   - In step `(e)` (`genesis.cpp:590-610`), construct `sweep` over the union of `d.code`,
     `d.kind-registered`, and `out.installedCopies` using `std::unordered_set<CellRef> seen`:
     - First rebind `+d.recipe` dim records and `+d.refs` relocation records (`rebindDimRecords`,
       `rebindRefs`).
     - Then, for every head on `d.kind-registered` and `out.installedCopies`, re-derive its op set
       via a single union `seenOps` walk and register each op via `vm.setOpcodeKind` (restore, not
       re-verification of E1-iv, so a faulted callee cannot strand dependent heads across a fold,
       per `design/vagent-metacircular-compiler.md:431-433`).
     - **Eviction after $N$ failed replays:** If a head on `d.kind-registered` has a corrupted op
       graph that fails op enumeration during genesis, increment `$replay_failures` on the head's
       `d.vars`; when `$replay_failures >= N` (default `1`, `vagent.max_register_replay_failures`),
       unlink the head from `d.kind-registered` and write `fault:<label>` on `roots.agentCell`.
1. **P16 Checkpoint Relocation Inventory (`apps/common/xanadu/vagent/p16.cpp`, `lineage.cpp`):**
   - Pass `binds.dims.kindRegistered` into `EngineP16Ceremony` and include
     `zigzag::rankAfter(arena_, agentCell_, kindRegistered_)` in `refRecordCells()`/`markedCells()`
     using the existing `std::unordered_set<CellRef> seen` deduplication.
   - **Subgraph-scoped harvesting (Wave 4 `b694ce93` + Wave 5):** both `harvestAgentRelocation()`
     (`lineage.cpp`) and `EngineP16Ceremony::markedCells()` (`p16.cpp`) replace arena-wide
     `markedRelocationSlots(arena)` scans with a fixed-point BFS seeded from
     `{agentCell_} ∪ installedCopies_ ∪ stateSideShadows` (excluding VM-global `home`/base-dim
     anchors and skipping `d.lineage`/`d.dims`), so P39 recordless/shadowed agent slots re-kind and
     restate cleanly while detached subgraphs (`VortexStdLib`, compiler scratch, sibling agents)
     remain `ValueKind::Int64` even during the P16 flagged window and never enter `promote()`.
1. **OR-Parallel Worker Opcode Memoization & Ephemeral Guard
   (`apps/common/xanadu/vortex/or_parallel.cpp:351-359`):**
   - Build a per-incarnation memoized vector `std::vector<std::pair<CellRef, OpcodeKind>>`
     containing all **persistent (`!zigzag::isEphemeral(op)`)** opcodes from `imageRecord` and
     `d.kind-registered` (`ARCHITECT-5`).
   - Inside `bindProgramOpcodes(workerCore, workerVm)`:
     - Bind the persistent opcode vector in $O(N_{\text{ops}})$ flat loop.
     - For `ShadowDeltaPrefix` sparks where `spark.prefixSnapshot` hydrated ephemeral cells into
       `workerArena`, bind any session-registered ephemeral opcodes only after checking
       `workerCore.arena().contains(op)`.

______________________________________________________________________

### Stage 3: Host-Service Compile Boundary (Wave 2 Track E — `P14`)

**Goal:** Expose the C++23 frontend (`parseProgram` → `expandProgram` → `checkProgram` →
`compileFragment`) as a host-service boundary (`design/vagent-metacircular-compiler.md` §4 D1 Stage
3\) with the **exact input/output contract** that the in-language compiler (Stages 5–7) will
implement, following the VProlog `consult`/`assert` precedent (never `eval(string)`).

1. **Interface Contract (`apps/common/xanadu/vagent/host_compile.hpp` & `.cpp`):**
   - Exposed in `std:meta` (`prelude/meta.vagent`, `checker.cpp`) as:
     `compile_fragment(label: Str, params: Cell, result_type: Str, src: Cell): Code<Cell>` (impure;
     plugs into `MetaRuntime::runMetaHostStep` so `executor.cpp` requires no Wave 2 edits).

   - **Inputs:**

     - `label`: head label string (must not start with `"decl:"`, `"patch:"`, `"boot:"`).
     - `params`: a cell whose `+d.grab` → `+d.step` chain holds parameter cells (`text` = parameter
       name, `+d.values` → type-name cell).
     - `result_type`: result type string (e.g., `"Int"`, `"Str"`, `"()"`).
     - `src`: cell whose text content is the fragment body expression source.

   - **Execution & Fuel Billing:**

     - Bills `core.arena().consumeWork()` per byte of `src` and per AST/emitted cell.
     - Runs `parseProgram` → `expandProgram` → `checkProgram` → `compileFragment` into the agent's
       live `ArenaManifold` (respecting `D6` — single arena, no secondary arena).
     - Invokes `meta.registerCode(object->head)` and returns `Code<Cell>`. On parse/check failure,
       writes the diagnostic to `var_of(agent_cell(), "fault:" + label)` and returns `Opt::none`.

   - **Using `compile_fragment` with `learn_body` / `graft_body` (`D7`):** Because
     `compile_fragment` returns `Opt<Code<Cell>>` and `learn_body`/`graft_body` require `Code<()>`,
     callers narrow via `!= none` presence checks and `!` unwraps — the landed idiom
     (`stdlib/fragment.vagent:66-67`). Binding an `Opt` does **not** unwrap it, and `if x?` is *not*
     a presence branch: `?` on `none` emits failure and fails the enclosing clause, so it cannot
     guard the `Opt::none` path `compile_fragment` returns on diagnostics. The calls must also live
     in a **clause body** (Stage 1's scope caveat — member `def`s silently stub):

     ```vagent
     let raw := compile_fragment("custom:plan1", params_cell, "()", src_cell)
     if raw != none then {
       let body := as_body(raw!)
       if body != none then {
         learn_body(clause_cell, body!)
       }
     }
     ```

     `raw!` unwraps `Opt<Code<Cell>>` → `Code<Cell>` for `as_body`; `as_body` returns
     `Opt<Code<()>>`, and `body!` unwraps to the `Code<()>` `learn_body` requires. (A `!` unwrap on
     `none` fails the clause — acceptable when absence is a hard error, but it cannot express the
     "skip on none" path, which is why the `!= none` guards come first.)

**Exit Gate:** A `.vagent` agent synthesizes a new plan body at runtime from a source cell via
`compile_fragment`, commits the turn (draining `d.pending-reg` to `d.kind-registered` and `d.code`),
and in turn $T+1$ narrows with `as_body`, installs via `learn_body`, and executes the plan.

______________________________________________________________________

### Stage 4: Bootstrap Pair, `join_batch`, R1 AST & R2 Builder (Wave 2 Tracks F & A2 — `P7`, `P12`)

**Goal:** Break the circularity where emitting an op requires `>Value` and `>Link` ops by minting
the image-side bootstrap fragment pair (`boot:writer` and `boot:linker`), adding the 2-degree-safe
batched join verb (`join_batch`) and R2 fragment builder (`build_fragment`), locking down the
2-degree R1 AST cell schema, and landing Track A2's string/integer primitives (`P12`).

1. **Bootstrap `boot:writer` and `boot:linker` (`apps/common/xanadu/vagent/bootstrap.hpp` & `.cpp`,
   `CODEBASE-3`):**
   - Minted at image-lowering time into the program image with full head, descriptor, `+d.refs`, and
     `+d.recipe` apparatus via `emitWrapped` (`compiler.cpp:1888-1895`) so both graphs wrap in a
     `Choice` mark, run the reverse-order `Resolve` prologue, publish `result`/`produced`, and
     **tail `OpcodeKind::Return`** (`meta.cpp:587-591`):
     - **`boot:writer(target: Cell, source: Cell): Cell`**
       - Descriptor: `arity = 2`, `pure = 0`, `closed = 1`, `result = "Cell"`, params
         `("target", "Cell")`, `("source", "Cell")`.
       - Body: `OpcodeKind::Value` (`vortex_vm.cpp:1200-1228`, `compiler.cpp:1211-1223`,
         `meta.cpp:123`) with **4 left-wing inputs**
         `[targetSlot, zeroCell(0), minusOneCell(-1), sourceSlot]` and **1 right-wing output**
         `[outSlot]`, followed by `copy(result, outSlot)` and `Return`.
     - **`boot:linker(from: Cell, dim: Cell, dir: Int, to: Cell): Cell`**
       - Descriptor: `arity = 4`, `pure = 0`, `closed = 1`, `result = "Cell"`, params
         `("from", "Cell")`, `("dim", "Cell")`, `("dir", "Int")`, `("to", "Cell")`.
       - Body: `OpcodeKind::Link` (`vortex_vm.cpp:774-796`, `meta.cpp:119`) with **4 left-wing
         inputs** `[fromSlot, dimSlot, dirSlot, toSlot]` and **1 right-wing output** `[outSlot]`,
         followed by `copy(result, outSlot)` and `Return`.
   - **Visibility:** `MetaRuntime::codeNamed` (`meta.cpp:415-425`) refuses labels starting with
     `"boot:"`; they are accessed via `boot_writer(): Code<Cell>` and `boot_linker(): Code<Cell>`
     under `import std:meta`.
1. **2-Degree-Safe Batched Join Host Verb (`join_batch(batch: Cell)` — `P7`, `ZIGZAG-1`):**
   - Gated behind `import std:meta` and dispatched via `MetaRuntime::runMetaHostStep`.
   - **Why direct `tuple +d.grab → endpoint` links are refused (`ZIGZAG-1`):** In a 2-degree ZigZag
     manifold (`arena_manifold.cpp:1369-1373`), linking `tuple1 +d.grab → X` sets
     `X -d.grab → tuple1`. A second tuple in the same batch linking `tuple2 +d.grab → X` silently
     overwrites `X -d.grab` and breaks `tuple1 +d.grab`!
   - **2-Degree-Safe Tuple Schema:** `batch` chains operation tuples on `batch +d.grab` (first
     tuple) → `+d.step` (subsequent tuples). Each `tuple` links its own private argument cells on
     `tuple +d.grab` (first arg cell) → `+d.step` (subsequent arg cells), where each arg cell holds
     its `CellRef` or scalar operand in its own cell content (minted via `make_cell` or
     `cells"..."`, matching `fragment.cpp:353-369` and `#LINKED`'s ref-box list at
     `vortex_vm.cpp:864-868`):
     - **Write tuple (`tuple` text == `"write"`):** 2 arg cells on `+d.grab` → `+d.step`:
       `[targetRefBox, valueCell]`. Calls `core.writeValue(target, 0, std::nullopt, value)`
       (refusing if `imageRef(target)` or `vm.hasOpcodeKind(target)`) and bills `consumeWork()`.
     - **Link tuple (`tuple` text == `"link"`):** 4 arg cells on `+d.grab` → `+d.step`:
       `[fromRefBox, dimRefBox, dirIntCell, toRefBox]`. Calls `arena.link(from, dim, dir < 0, to)`
       (refusing if `imageRef(from)` or `imageRef(to)`) and bills `consumeWork()`.
   - Because every arg cell is freshly owned by its tuple, a single target cell `X` can appear in
     100 tuples in one `join_batch` call with **zero** fan-in link eviction on `X`.
1. **2-Degree-Safe R1 Cells-Encoded AST Schema (`apps/common/xanadu/vagent/r1_ast.hpp` & `.cpp` —
   `ZIGZAG-3`, `ZIGZAG-4`, `ZIGZAG-8`, `ERGO-6`, `VORTEX-5`) — landed, with the full vocabulary:**
   - The canonical kind vocabulary is `kR1AstKinds` (`r1_ast.hpp:13-115`) — **91 tags**, not the
     18-tag subset this plan originally sketched. It groups literals (`lit.int`…`lit.duration`),
     atoms (`ident`), operators (`unary`, `binary`, `assign`, `call`, `field`, `safenav`,
     `coalesce`), compound expressions (`let`…`match.arm`, including `record`, `term`, `map`,
     `tuple`, `range`, `index`, `match`, `match.arm`), loops (`while`, `for`, `for.believes` —
     `while` *does* exist in the parser, checker, and R1 schema), statements/verbs
     (`return`…`static`, including `consume`, `emit`, `tell`/`untell`, `believe`/`forget`/`revise`,
     `spawn`/`adopt`/`achieve`/`ask`, `await.term`/`await.event`, `drop`, `install`/`uninstall`,
     `mount`/`unmount`, `stop`/`terminate`, `splice`), belief/code literals (`believes`, `findall`,
     `code`), patterns (`pattern.tuple`…`pattern.ctor`), postfix unwraps
     (`unwrap.soft`/`unwrap.hard`), one `decl.*` tag per `DeclKind` (19 tags, keeping
     `marshalDeclToR1` lossless), and structural nodes (`program`, `import`, `param`, `plan.arm`,
     `contract`, `goalclause`). `ensureR1AstVocabulary` files the tags on
     `programRoot +d.ast.kinds`; `marshalAstToR1`/`marshalDeclToR1`/`marshalProgramToR1` and the
     `unmarshalR1To*` readers are implemented in `r1_ast.cpp`.
   - **Emitter/checker consequence:** Stage 5/6 consume the *landed* 91-tag vocabulary — the
     narrower 18-tag list this plan sketched is only a subset and must not be treated as canonical.
     If a stage intentionally narrows what it handles, it defines that as a subset of `kR1AstKinds`,
     not a competing vocabulary. The vocabulary overlaps the stdlib vocabulary work owned by
     `design/vagent-stdlib-refactoring-plan.md` (its Appendix A) — coordinate edits there before
     diverging.
   - **Per-Node Layout (Zero Shared-Target Fan-In):**
     - **Kind tag:** Stored as the AST node cell's own string content (e.g.,
       `arena.makeCell("binary")`), never as a `+d.verb` link to the shared vocabulary rank
       (`ZIGZAG-3`).
     - **Token / operator / identifier text:** Linked on `node +d.name → arena.makeCell(tokenText)`.
     - **Children (`ZIGZAG-4`, `WRITER-10`):** Parent links posward on **`+d.grab`** to its first
       child (`node +d.grab → child_0`), and sibling children chain posward on **`+d.step`**
       (`child_0 +d.step → child_1 +d.step → ...`). Because `+d.grab` is parent→first-child and
       `+d.step` is sibling→sibling, an interior AST node is both a child on its siblings' `d.step`
       rank and a parent on its own `d.grab` link with zero dimension collision!
     - **Type annotation (populated by Stage 6, `ZIGZAG-8`):** Linked on
       `node +d.values → arena.makeCell(typeString)` using a freshly minted cell per node.
     - **Source coordinates (`ERGO-6`):** Optional `"line"` and `"col"` `d.vars` records on `node`.
   - Provide `marshalAstToR1(ArenaManifold &, VortexCore &, const Expr &)` in `r1_ast.cpp` so Stage
     5 and Stage 6 can be tested immediately against C++-parsed ASTs before Stage 7 lands.
1. **In-Language R2 Builder Surface (`build_fragment(spec: Cell): Cell` — `ERGO-2`):**
   - Exposed under `import std:meta` and implemented by
     `MetaRuntime::buildFragmentFromSpec(CellRef spec)` (shared with U-M9 `specialize` and U-M2 wire
     receive).
   - Given a `spec` cell holding:
     - `spec` text = head label (`"src:<n>"`).
     - `spec +d.vars` records: `"entry"` (`Int64(entryOp)`), `"result_slot"` (`Int64(resultCell)`),
       `"produced_slot"` (`Int64(producedCell)`), `"result_type"` (`Str`), `"pure"` (`Int64`),
       `"closed"` (`Int64`).
     - `spec +d.grab` → `+d.step` = parameter cells (`text` = param name, `+d.values` → param type
       text cell).
     - `spec +d.refs` → `+d.step` = covered body cells (`Int64(cellRef)`), with optional `+d.name`
       (symbol/dim name) and `+d.grab` (role `"call"` / `"run"` / `"dim"` / `"capture"`).
   - `build_fragment(spec)` mints the head cell, the descriptor on `head +d.values` (with
     `"result"`, `"produced"`, `"pure"`, `"closed"`, `"arity"` in exact `fragment.cpp:291-302`
     order), the parameter chain on `descriptor +d.grab` → `+d.step`, and the complete `+d.recipe`
     and `+d.refs` chains (including `d.mesh.relocation → "cell"` markers on every ref-record cell)
     in one host step, returning the head, or failing.
1. **Track A2 — String, Character, and Integer Scalar Primitives (`P12` — `VORTEX-3`, `VORTEX-4`,
   `ARCHITECT-2`):**
   - Landed in Wave 2 so Stage 5 (`emitter.vagent`) has `int_to_str` for `cap$N` and serial labels:
     - Add five Band A `OpcodeKind` enumerators in `vortex_vm.hpp`, `kArity` (`meta.cpp:137-140`),
       `executeOpcodeBody` (`vortex_vm.cpp`), `checker.cpp`, and `compiler.cpp`:
       1. `StrLen` — `str_len(s: Str): Int` (1-in, 1-out).
       1. `ByteAt` — `byte_at(s: Str, idx: Int): Int` (2-in, 1-out; fails when
          `idx < 0 || idx >= s.size()`, zero sentinels per Standing Rule 3).
       1. `StrSlice` — `str_slice(s: Str, start: Int, end: Int): Str` (3-in, 1-out; clamped byte
          slice).
       1. `IntToStr` — `int_to_str(n: Int): Str` (1-in, 1-out).
       1. `StrToInt` — `str_to_int(s: Str): Int` (1-in, 1-out; fails on invalid integer text).

**Exit Gate (Barrier 2):**

1. A VAgent program using `boot_writer()` and `boot_linker()` (and equivalently `join_batch` +
   `build_fragment`) synthesizes a 3-op arithmetic fragment, calls `register(h)`, commits, and runs
   it via `let res := value_of(run(c, [args]))`.
1. `marshalAstToR1` round-trips every `ExprKind` in the lowering corpus into 2-degree-clean R1
   cells.
1. All five `P12` scalar primitives pass unit tests in `vagent_compiler_test.cpp` and `validate`.

______________________________________________________________________

**Pass-module lowering baseline (measured):** `VagentExecutorTest.StdlibPassModulesLowerToImages`
lowers every `stdlib/*.vagent` through `h.lower` — the cognitive suite only parses them to R1. **All
thirteen produce a spawnable image today** (`ast`, `lexer`, `parser`, `expand`, `resolve`,
`checker`, `emitter`, `fragment`, `decls`, `mind`, `arbitration`, `compiler`, `coordinator`). Two
blockers landed to get here. `fragment`'s was incidental: `let x := <meta-call>` bound the agent-var
result at run time yet registered no compile-time binding, so later guarded spine members read it
unbound (`unbound scalar name 'head'`). `metaVerbResultType` now mirrors the checker's verb table so
such a `let` mints a state-side `spineBindings` slot — the same vars-record holder a declared `var`
gets — and the `spineLocal` discriminator keeps host-verb results on the `"ident"` name-channel when
they appear as meta-verb arguments. `coordinator`'s was architectural: it declares two `agent`s
against a one-agent image model. Multi-agent image assembly landed — each `agent` decl mints its own
member cell appended to the program's shared `directory` rank (`image.agents`, declaration order),
`image.agentCell` stays the first (primary) agent for genesis/`self`/the external consumers, and a
`currentAgent_`/`memberAgent()` routes each member walk's vars, clauses, `+d.holder` marks, and
let-bound results under the owning agent's cell (`bindings` clears per walk like
`methods`/`fields`). **Lowering is the gate, not execution fidelity:** the residuals that keep
`coordinator` from *running* its contract are the documented ones — worker→coordinator report
channels (`tell`/`emit` payload marshal is literal-only), primacy = declaration order (the worker,
declared first, is `self`), and `spawn` still drops constructor args. The test asserts the failure
set stays empty so a regression names the module that broke.

**Host-side Pattern A driver (landed):** `staged_driver.{hpp,cpp}` is the C++ orchestration seam the
in-.vagent `StagedCompiler` contract (`stdlib/compiler.vagent`) names but cannot yet reach — sibling
`std:compiler:*` imports are capability gates, not callable exports, so the host driver is what
actually invokes a pass def today. `StagedDriver` holds one `WorkerContext`/`ArenaManifold` into
which every pass module lowers via `addModule`; each `ownModule` files on the shared
`home +d.stdlib` rank, and a lazily-minted bind set (shared dims/validate/lineage, cloned per module
with that module's `agentCell`/`ownModule`) backs one `MetaRuntime` per module —
`invoke(module, def, args)` walks `symbolNamed` → the symbol's `+d.values` head → `runFragment`.
Scalar (`+d.entry`) defs run; spine-bodied (`+d.step`) defs report `SpineBody` because they need the
executor's `runSpine`, which the public surface does not yet expose (§5.2). Pass helpers that read
`var` state need no turn: literal `var` initializers bake their holder cells at lowering
(`core.writeValue` in the `Field` arm). Verified cross-module in `VagentExecutorTest.StagedDriver*`
— `is_keyword`/`is_expr`/`next_token_kind` return correct results from `lexer` and `ast` through one
shared arena. A def census over all thirteen modules shows the helper surface is almost entirely
scalar: ~100 `def`s carry `+d.entry` heads and run through `runFragment` today (recursion, sibling
member calls, `match`, and list/map literals all stay scalar), while only three are spine-bodied —
`emitter.build_spec`, `fragment.build_and_register`, `fragment.status_of`. `lexAll` is the first
concrete stage: it loops `skip_whitespace_and_comments` → `next_token_kind`/`next_token_text` into a
real token stream, proving the pass helpers compose into compiler work end-to-end. **Product
transport (landed):** a ref-typed `def` result's `CellValue` int64 is the produced cell's position —
the same channel `member:call`'s `refTypedResult` reads — but a literal `Int` rides the identical
channel, so the scalar/reference split needs the descriptor's declared result type.
`MetaRuntime::resultIsRefTyped(head)` is now that single source of truth (plain scalars
`Int`/`Float`/`Str`/`Bool`/`()`/`Duration`/`Time`, absent and `<any>` stay scalar; `Opt<X>` inherits
`X`; everything else is ref-typed), and `executor.cpp`'s `refTypedResult` delegates to it rather
than keeping a second copy of the exclusion list. `StageInvoke` gains `resultCell`: `invoke`
populates it with the produced arena cell whenever the result is an int64 position on a ref-typed
head — `noCell` for scalar results and a bare position-0 `none`, while an `Opt` `none` faithfully
surfaces its canonical `core.noneCell()` sentinel (the same check `#OPT_IS_SOME` makes). Verified in
`StagedDriverSurfacesStructuredResultCells`: `List<Int>` returns a live `arena.contains` cell,
`Int`/`Str`/`Bool` stay literal, `Opt<Int>` none stays scalar, `Opt<Cell>` none surfaces `noneCell`.
**Contents walk (landed for sequences):** `StagedDriver::sequenceElements(head)` reads the element
cells of a `List`/`Tuple` product, normalizing the two rank shapes `VortexStdLib::rankElements`
already distinguishes — `emitSequence`→`materialize` literals hang a container head off `+d.grab`→e0
then chain e0 `-step→` e1…, while stdlib chain lists
(`createList`/`#RANGE_LIST`/`#MAP_KEYS`/`pushBack`) head the chain themselves (head IS e0 `-step→`
e1…). Verified in `StagedDriverReadsSequenceElements` (literal/tuple/nested/empty) and
`StagedDriverReadsHostOpSequences` (`1..4`, `Map.keys()`). **Map products (landed):**
`StagedDriver::mapEntries(mapRoot)` reads the `std:map`/`Map{…}` AVL — `mapRoot +d.step` ranks the
key nodes in sorted order (the walk `mapKeys`/`mapLen` take; rotations preserve the in-order chain),
each node rendering as its key with the value off `+d.values` — into `(key, value)` cell pairs, so a
ref-typed payload keeps its head identity one rank down. `Map{…}` literals stay scalar
(`ExprKind::Map` is no host verb) and emit `#MAP_CREATE`/`#MAP_SET` into the fragment, so `invoke`
already surfaces the root through `resultCell`; verified in `StagedDriverReadsMapEntries` (three
sorted entries, empty map). `Opt` needs no reader — `some(x)` carries the payload directly and
`none` is the `noneCell` sentinel, so `resultCell` already transports it; generic `Cell` products
are `resultCell` itself, walked by the caller through `linked`/`rank`. Product transport is complete
for the structured shapes a stage returns. The residuals that kept this from being the real pipeline
— pass modules declaring helper `def`s but no entry point — are now closed (see "In-language staged
pipeline (landed)" below); what remains is replacing each pass agent's echo `run_stage` stub with
its real algorithm. **Agent addressing across module directories (landed):** each `lowerProgram`
mints its own `directory` on `home +d.dirs`, so a multi-module arena holds one directory per module
— but `agentCellOf` read `spawnSequence` as a *per-directory* index while the adapter's
`memberIndex` encodes it as the *flat* index `directoryMembers` produces across all directories.
They agreed for the single-directory case every program makes and diverged once a second module's
directory joined, leaving later modules' agents unreachable. `agentCellOf` now flattens every
directory's members in `directoryMembers`' order, so turn resolution names the same member the
adapter's pid does — verified by `TurnResolvesAgentAcrossModuleDirectories` (a turn on the second
module's agent runs its `on` clause). Same-named-event dispatch is now owner-filtered too —
`+d.holder` per clause plus `eventSymbolsNamed`/`agentTypeCellOf` — and goal-side selection matches
it: `selectClause` filters each `clausesOf(host)` candidate by the same mark through
`MetaRuntime::agentTypeCell`.

**Per-module agent instantiation context (landed):** the durable topology gained a back-pointer —
`lowerProgram` stamps each image's `directory +d.name → ownModule` (`decls.cpp`), so a member's
module resolves through its directory. records.hpp grew two shared walks beside `agentTypeCellOf`
(which now scopes through `memberDirectoryOf` rather than duplicating the scan): `memberDirectoryOf`
finds the `+d.dirs` directory whose `+d.agents` rank holds a member, and `agentModuleCellOf` reads
that directory's `+d.name` stamp. The executor's per-turn bind mint resolves `binds.ownModule`
through `agentModuleCellOf(agent)` — the executing agent's own module — falling back to the first
`+d.stdlib` member for members on no stamped directory (hand-bound test cells, pre-stamp images).
Every bare-name symbol lookup (`adopt`, awaited predicates, delegation/achieve goals, answer heads,
capability method symbols, skill records) now goes through `moduleSymbolNamed`, which searches the
bound `ownModule`'s `+d.vars` first and keeps `eventSymbolNamed`'s all-modules first-match as the
fallback — same-named symbols in sibling modules are distinct decls the checker scoped per program.
Spawn placement follows the same rule: the `spawn` verb files the child on the *spawner's* directory
(`memberDirectoryOf(agent)`, first-directory fallback), and the adapter's `Moved` fresh incarnation,
genesis parent stand-in, and `spawnOutcome` requester (`$parent`, not the directory head) all
resolve directories through the same helpers; genesis's `roots.ownModule` takes
`agentModuleCellOf(self)` with the same first-module fallback. `StagedDriver` went per-module too:
`baseBinds()` mints the shared dims/validate/lineage once, and `metaFor(index)` clones it with that
module's `agentCell`/`ownModule`, so `self`/`agent_cell` builtins and `clauseHost`/`agentOwner`'s
bare-name resolution inside `MetaRuntime` see the invoked def's own module rather than the first
loaded one. Proven by `VagentExecutorTest.CrossModuleGoalAdoptionResolvesOwnModule` (both modules
declare `goal Work()`; each agent's `adopt` resolves its own module's symbol so each plan runs) and
`SpawnFilesChildOnSpawnersModuleDirectory` (modb's spawn lands on modb's directory and resolves
modb's module).

**Emit-field marshaling contract (landed):** `Opt<Cell>` payloads round-trip end to end —
`VagentExecutorTest.OptCellPayloadRoundTripsThroughEmit` carries the real
`StageCompleted{product: Opt<Cell>}` shape: `let product := payload()` (a spine-bodied member def
whose `member:call` result lands on the agent vars record) → `emit …{input: product}` → route →
deliver → `as a` field read → `??` unwrap → `zz.text_of`. Three pieces made the contract form work.
First, `let x := <spine-call>` now lowers as a `member:call` host step naming `x` on its
`result`/`out` records plus a `stateSide` `spineBindings` entry — the clause-local twin of
`valueSpineCallOf`'s field-target rule; previously the let fell to the scalar run where `RunCall`
can't reach a `+d.step` callee and the slot silently stayed empty. Second, emit payloads marshal
through `emitIdentResolver`, which resolves a field ident to the *live value cell* — a spine-let's
frame slot, a state-side binding's vars-record `var.slot`, or an agent `var`'s holder — where goal
args keep `spineIdentResolver`'s narrower `spineLocal` set because they marshal the *name* for the
callee's own vars-record resolution. Third, the `var.slot` mark moved off `+d.name` onto
`d.varslot`: `+d.name` is single-edge, and the payload marshal labels the resolved holder with the
event's field name, which evicted the name-carried mark and made `storeVar` repoint the record
instead of writing through — orphaning exactly the cell the payload pointed at. Residuals: a
field-carrying emit that still can't marshal degrades to an empty `Unit` segment silently (worth a
diagnostic), and one holder shared across emits under *different* field names takes the last label —
the canonical one-product-per-event shape is unaffected.

**Stage-entry dispatch loop (probed):** `VagentExecutorTest.StageRequestDispatchRoundTripsProduct`
runs the whole in-language contract end to end — orchestrator `on Go` binds `let input := seed()` (a
member-call result on the vars record) and broadcasts
`StageRequest{stage, module, agent, input: Opt<Cell>}`; the pass agent's
`on StageRequest as a where a.agent == "Pass"` self-selects on the delivered fields, unwraps
`a.input ?? agent_cell()`, reads `zz.text_of`, and broadcasts
`StageCompleted{stage: saw_stage, product: src}` — `saw_stage` an agent `var` riding the emit-field
resolver — where the orchestrator's `on StageCompleted as a where a.stage == "lex"` collects
`a.product ?? agent_cell()` back to `"source-text"`. Two contract facts this pins down. First,
**static agent decls are not `Agent`-typed values**: the checker's `for`/`recipients` rule accepts
only `self`/`parent`/`next`/spawn-bound vars, so `emit … for "Name"` refuses and bare decl names are
unknown — untargeted emit *broadcasts* to every member in every module directory (`route` walks all
`+d.dirs`), which is exactly why the contract carries `stage`/`module`/`agent` strings: the `where`
guard on the delivered record is the dispatch. Second, `spawnSequence` in `ActorExecution.pid`
selects the member by *flat* directory index (`agentCellOf`), so a second turn for the same agent
reuses its sequence — the test's orchestrator runs seq 1 twice around the pass agent's seq 2.
**Member-call args take the same live-value channel (landed):** a bare-name arg to a spine-bodied
member call that scalar subfragments can't bind — a state-side `let`, an agent `var`, a spine-frame
`let` — marshals as a `kind:"slot"` payload child naming the stable slot cell
(`spineBindings`/`bindings` `.cell`), and `evalMemberArg`'s new slot arm reads it through
`MetaRuntime::factValue` at run — the name's *current* value, so `let product := transform(src)`
inside an `on StageRequest` clause carries the unwrapped `Opt<Cell>` input to the def's `Cell` param
and its tail back out as the `StageCompleted` product (`StageRequestDispatchRoundTripsProduct`
drives it end to end). Params still take the `subfrag` arm — they aren't in either binding map — and
agent `Field` members remain unmapped (same residual class).

**Compound verb/member-call args read the spine frame (landed):** the arg-subfragment `emitHead`
calls in `mintHostStep` and `mintMemberCallStep` now run under a `SpineFrame` over `spineBindings`
(`exportLets=false`), the same read access `flushRun` segment heads and `emitGuardHead` guards
already had. `compileFragment` merges those bindings into the subfragment's `CompilerBindings`, so
`zz.make_cell(t ++ "-done")` resolves `t` — a state-side `let` or spine-let — through its slot
cell's live payload instead of compiling "unbound", which used to degrade the whole host step to a
stub segment and leave the bound var silently empty. With this, a stage def doing real work —
`let t := zz.text_of(c); let r := zz.make_cell(t ++ "-done"); r` — round-trips `"source-text-done"`
through `StageRequest` → `transform` → `StageCompleted` (`StageRequestDispatchRoundTripsProduct`).
What remains for pass-module authoring: host-verb args that are themselves calls or field accesses
still take the literal/ident/subfrag paths only, and the silent-stub degradation on marshal failure
is still unaudited at run time.

**In-language staged pipeline (landed):** `StagedCompilerBehaviorWalksAllEightStages` now lowers the
real stdlib — `compiler.vagent` plus all eight pass modules as separate modules into one arena — and
drives the walk turn-per-stage: `CompileRequested` emits only the `lex` `StageRequest` (source text
wrapped by `zz.make_cell` into the new `input: Opt<Cell>` field), each pass agent's
`on StageRequest as a where a.agent == "<Name>"` self-selects on the broadcast, unwraps
`a.input ?? agent_cell()`, calls its `run_stage` def through the proven `member:call` channel, and
answers `StageCompleted{stage, product}`; the orchestrator's nine `on StageCompleted` clauses — one
per stage name — unwrap `a.product` and emit the next request, `assemble` closing with
`CompileCompleted`. `StageRequestChainsProductsAcrossModules` proves the same chain across a module
boundary with module-local event decls (the shape every pass module now uses — each re-declares
`StageRequest`/`StageCompleted` since same-named event symbols are per-module and `route` dispatches
on percept name). `StagedCompiler` went from firing all eight requests in one turn to a genuine
turn-per-stage state machine; `request_count` still lands at 8. Every pass agent carries a
`run_stage(c: Cell): Cell` echo stub — an `agent_cell()` anchor keeps it spine-bodied so
`let product :=` takes `member:call` — explicitly pending each pass's real algorithm; the host-side
`StagedDriver` remains the orchestration seam only until those bodies land and replace the echo
products with real stage output.

**First real stage body — the lexer (landed; both residuals closed):** `Lexer.run_stage` now runs
the real algorithm — `lex_all` takes the `Opt<Cell>`-unwrapped input cell, `zz.text_of` reads the
source, `lex_from` recurses the host `lexAll` shape (`skip_whitespace_and_comments` →
`next_token_kind`/`next_token_text` → advance by `str_len`) accumulating `"kind\ttext\n"` lines, and
`zz.make_cell` wraps the stream as the `StageCompleted` product; `lex_product_text` keeps the
serialization on the agent record for audit. `"agent A {}"` produces the full
`Keyword/Identifier/OpenBrace/CloseBrace` stream end to end. Three runtime gaps surfaced and closed
on the way:

- **Behavior-member state had no owner.** `memberAgent()` falls back to `image.agentCell`, which is
  `noCell` for a module declaring only `behavior` (the mount target is unknowable at lowering), so
  state-side `let` holders minted nowhere and emit fields marshaled empty — `StagedCompiler`'s
  `let input := zz.make_cell(text)` could never reach the wire. `Lowerer::stateOwner()` now scopes
  behavior-member state to the behavior descriptor (`behaviorDesc_`, the same record `var` fields
  live on), and host/member steps lowered under it carry the descriptor on a dedicated
  `d.stateagent` edge — a vars record would have displaced the step's positional arg records — which
  `runHostStep` reads as `bindAgent` so `bindVal` writes the record the holder was minted on. Agent
  members are unchanged (`stateOwner()` = `memberAgent()`).
- **`Str` params bound referents, not text.** Str scalars live in slots as int64 referents to their
  text cells; `MetaRuntime::runFragment` and the VM's `RunCall` bound args type-blind, so a computed
  `Str` crossing any call boundary read back as its referent's decimal rendering
  (`Integer\t2149700420`). Both bind sites now deref an int64 arg through the arena when the
  parameter's `+d.values` type cell says `Str`.
- **Spine-bodied defs bind only host-step lets.** `let x := <meta verb>`/`<member call>` lands on
  the vars record, but `let x := <scalar expr>` inside a `+d.step` spine produces a segment tail,
  not a let writeback — `lex_all` therefore keeps `text_of`/`make_cell` as meta-verb lets and routes
  the scalar work through `lex_from`'s member call with `str_len(t)` as a compound arg.

**Punctuation residual (closed):** `next_token_kind`/`next_token_text` initially returned empty for
punctuation (`{`, `,`, …). The cause was `str_slice(rest, 0, 2)` — the VM's `StrSlice` is a 1-based
closed interval with *unclamped* ends, so a one-char `rest` asks for `[1,2]` out of range and the
opcode **backtracks** (Prolog-style failure, not a fault), killing the whole `else` branch before
`match` ran. Both defs now guard the lookahead — `str_len(rest) >= 2` else fall back to `rest`,
which no two-char literal can equal anyway. Worth remembering for the parser: any
`str_slice(s, a, b)` with `b` possibly past `str_len(s)` backtracks silently.

**String literal residual (closed):** `next_token_text` initially returned only the opening `"` for
a string, so `"d.step"` shattered into a `String` token plus identifier/punctuation tokens for its
contents. `string_literal_text` now scans from after the opening quote to the next `"` via
`upto("\"")` and returns the full quoted source text; an unterminated string runs to end-of-input.
Escaped quotes (`\"`) remain a documented residual — the scan stops at the first quote regardless.

**Newline residual (closed):** `is_whitespace` is `" \t\r"` — `\n` is *not* skipped, so
`next_token_kind` returns `Newline` and `lex_from` emits it like any token. But `next_token_text`
returned the raw `"\n"`, serializing the record as `Newline\t\n\n` — the text field *is* a newline,
so every EOL produced a `Newline\t` line **plus a phantom blank line** that line-oriented consumers
turned into degenerate `tok\t\t` records (invisible while every test source was single-line).
`lex_from` now special-cases the kind: Newline serializes as the bare `Newline\t\n` record — kind
and tab, no text — so each source line break surfaces downstream as a clean `tok\tNewline` marker.
The advance still uses `str_len(text)` (=1), so positions are unaffected.

**Second real stage body — the parser (landed, decl/stmt-level, flat):** `AstParser.run_stage`
consumes the lexer's `"kind\ttext\n"` product and emits a flat decl/token serialization.
`token_line`/ `token_kind`/`token_text`/`line_next` slice one stream line at the tab and advance
past the newline (every `str_slice` end stays ≤ `str_len`, per the residual above); `head_mark`
fuses the `Keyword`-kind + decl/stmt-keyword dispatch into one call — decl and statement keyword
sets are disjoint, so a single match chain returns `"d\t<kw>"`, `"s\t<tag>"` (via
`classify_statement_kind`), or `""` without spending a second classifier call per line; `decl_tail`
reads the name token and emits `"decl\t<kw>\t<name>\t<depth>\n"` — the depth is the `{}`-brace
nesting level *before* the decl's own body brace (only braces count; parens/brackets don't, and a
stray `}` clamps at zero leaving the imbalance report to the checker), then the stream **continues
into the body** rather than skipping it — `on`/`def`/`var` inside an agent block are decl keywords
themselves, so the flat product captures every decl at any depth, with brace `tok` lines preserving
the nesting signal. `import` and `uses` are the exceptions to the single-token name: their names are
paths/lists spanning several tokens (`import std:meta`, `uses Foo, Bar`), so `import_scan` joins
their texts until a `Newline`, an `OpenBrace`/`CloseBrace` (the enclosing body's edge — `uses Foo }`
on one line must not swallow the brace into the name), or EOF, reprocessing the terminator —
`decl\timport\tstd:meta\t0`, `decl\tuses\tFoo,Bar\t1` (~2 member calls per consumed line, paid only
by those decls). A statement keyword (`let`/`emit`/`return`/`stop`/`yield`/… — the action-verb set
mirroring `Parser::action`'s keyword arms, disjoint from decl keywords) emits
`"stmt\t<kw>\t<tag>\t<depth>\t<name|->\n"` marking the statement *head*; `stmt_tail` peeks the
following token line and, only for `let` + `Identifier`, consumes it as the bound name — other
keywords record `"-"` and the line is reprocessed untouched, so a `let` at end of line still
surfaces its `Newline` tok. The keyword sets now mirror the real grammar: `is_decl_keyword` covers
every `Parser::declaration` arm (`answer`/`uses`/`effect`/
`record`/`predicate`/`question`/`capacity`/`install` joined the original twelve), and
`classify_statement_kind` covers the action verbs (`terminate`/`yield`/`consume`/`forget`/`revise`/
`achieve`/`ask`/`drop`/`stop`/`mount`/`uninstall`/`unmount`). `if`/`while`/`for`/`match` are
deliberately *not* statement keywords — they head expressions, and marking them would mislabel every
mid-expression occurrence; `install` is dual-use (member decl vs action verb) and resolves
decl-first like `behavior`, so statement-position `install` records as a decl — a known flat-stream
approximation. `decl_canonical` in the lowerer maps the same surface keywords to canonical `decl.*`
kinds (`effect` shares `decl.fn` — the effect flag is a method modifier the flat stream doesn't
carry). After the name, `decl_tail` routes non-import/uses decls through `sig_scan`: signature token
lines (`: Int`, `(x: Int): Int`, `where …`) are consumed and joined with spaces into
`"sig\t<kw>\t<name>\t<depth>\t<text>\n"`, stopping before `OpenBrace`, `CloseBrace`, `Newline`, a
decl/stmt *head* keyword (so `predicate p(x:Int) stop y` ends the signature at `stop` and the
keyword reprocesses as its own record — clause keywords like `where`/`in` are in neither set and
stay signature text), or EOF — the terminator is *reprocessed* by `parse_stream`, not eaten, so body
braces, head keywords and EOL markers stay visible (`sig_finish` emits the record only when the
joined text is non-empty, so `var y` with no signature emits nothing). Consumption is nearly free
under the turn budget — sig lines skip `parse_stream`'s ~3 calls/line entirely, and only
Keyword-kind lines pay the two classifier calls the head test needs. The statement's extent still
rides the tok stream, with `tok\tNewline` records as the terminators a later pass can segment on.
Every other token emits `"tok\t<kind>\t<text>\n"`. `"agent A { var x: Int }"` produces
`decl\tagent\tA\t0\ntok\tOpenBrace\t{\n` followed by
`decl\tvar\tx\t1\nsig\tvar\tx\t1\t: Int\ntok\tCloseBrace\t}\n`, and the multi-line
`"agent A\n{\nlet x\nvar y\n}"` adds `tok\tNewline` markers plus `stmt\tlet\tlet\t1\tx`. `stmt`
records pass through every downstream stage verbatim — resolve, expand, checker, emitter, lowerer
and assembler only rewrite their own record kinds. Two more constraints surfaced:

- **~6 member-call sites per fragment body.** A `def` body's compiled fragment affords roughly six
  member-call sites; a seventh faults the turn (observed as a silent `exec` false after seconds of
  step burn). `lex_from` uses four. `parse_stream` therefore splits its decl path across mutually
  recursive defs — `parse_stream` → `decl_tail` → `parse_stream` — each body under the limit. Deep
  algorithms must budget call sites per def, not per algorithm. The limit is not a clean per-def
  constant, though: adding a *fifth* dispatch arm to `frag_stream` (decl/stmt/sig/tok/ else) faulted
  assemble even though the count looked safe — the merged `frag_mark` (stmt|sig behind a let-bound
  Int flag) restored four sites and passed. Treat the budget as total compiled-fragment cost, and
  prefer merging record kinds behind one dispatcher over adding arms.
- **Bool-valued `let` from an `if` expression mistypes.**
  `let ismark := if f1 == "stmt" then true else f1 == "sig"` failed the frontend with
  `expected Bool, got Str` — the else branch parses as the bare `f1` and the trailing `== "sig"`
  never joins it. `sig_scan`'s head test hit the same trap with a comparison:
  `else str_len(classify_statement_kind(t)) > 0` bound `> 0` outside the branch and reported
  `expected Bool, got Int`. The working pattern is an Int flag
  (`if … then 1 else if … then 1 else 0`) tested with `!= 0`, matching the `pure_flag`/`closed_flag`
  convention; bare Bool conditions are gated regardless (`checker.cpp` requires `== true`/`== false`
  comparisons). Rule of thumb: an if-expression's else branch takes a primary expression — calls,
  literals, nested ifs — but not a trailing binary operator.
- **`and`/`or` are not the general Bool-and; `&` is.** Both
  `canon == "decl.behavior" and depth != "0"` and the fully parenthesized
  `(canon == "decl.behavior") and (depth != "0")` failed the frontend with
  `'and'/'or' require Bool operands` even though both sides are comparisons — the keywords don't
  compose `==`/`!=` results the way `&` does. The codebase's own conditions use `&`
  (`arbitration.vagent`: `if (a == true) & (b != true) then`), which works in if-expressions too:
  `if (canon == "decl.behavior") & (depth != "0") then …` compiles and evaluates correctly.
- **`==` on `Str` scalars is fine — the earlier failures were call sites, not comparison.** An
  intermediate revision suspected `kind == "Keyword"` compared cell referents rather than text;
  probing showed `==` dereferences correctly (`decl_head` uses it directly). Every earlier fault
  traced to the call-site budget above — worth recording because the two symptoms (silent `exec`
  false, wrong products) looked like a comparison bug for several iterations.
- **A turn affords only ~55 member calls TOTAL, not just ~6 sites per body.** Bisecting a parser
  failure on `agent A { let x := 1 }` (7 product lines) against `agent A { x y z }` (also 7)
  isolated the delta to one extra `is_decl_keyword` call — the per-line reader defs
  (`token_line`/`token_kind`/`token_text`) spent ~4 member calls per stream line, so a seven-line
  product already crossed the turn's cumulative budget while an identical-length all-identifier
  stream sat just under it. The readers are now inlined as `let` scan expressions inside
  `parse_stream`/`decl_tail` — `?`/`tab`/`upto` are builtin ops, not member invocations — cutting
  per-line cost to ~3 calls (`line_next`, `head_mark`, the recursion) and roughly halving turn
  wall-time. Every stream pass needs the same discipline: helper defs for *semantics* (classifiers,
  pair collapse), lets for *mechanics* (field slicing). The same budget now bounds the *lexer*:
  `lex_from` spends ~4 member calls per token (`skip_whitespace_and_comments`, `next_token_kind`,
  `next_token_text`, the recursion), so a ~14-token source already approaches the turn ceiling — the
  fifth walk's multi-line source had to stay at eleven tokens or the lex stage itself faults before
  parse ever runs.

**Third real stage body — resolve (landed, symbol-table v1):** `ScopeResolver.run_stage` consumes
the parser's uniform `"f1\tf2\tf3[\tf4]\n"` lines (name/keyword become tab-bounded slices so the
trailing depth field survives) and turns each `decl` record into a name-keyed symbol line
`"sym\t<name>\t<kw>\t<depth>\n"` while `tok` lines pass through verbatim — `"agent A {}"` yields
`sym\tA\tagent\t0\ntok\tOpenBrace\t{\ntok\tCloseBrace\t}\n`. The module's var-based scope table
(`s1`–`s8`, `bind_*`/`lookup_*`) models resolution proper but needs mutable agent state scalar
fragments can't write, so this pass is deliberately the pure stream transform; duplicate detection
and scope-depth annotation are the documented next increments (brace `tok` lines carry the signal;
`int_to_str` now exists for the rendering — the checker uses it for `unbalanced_depth`).

**Fourth real stage body — expand (landed, cells-path desugar v1):** `AstExpander.run_stage`
consumes the resolver's uniform `"f1\tf2\tf3\n"` lines and collapses the one desugar the flat stream
can express today: `cells"path"` lexes as adjacent `tok\tIdentifier\tcells` + `tok\tString\t"path"`
lines (the .vagent lexer doesn't merge prefixed strings), and the pair becomes one
`tok\tCellsPath\t<desugared>\n` line via the module's existing `parse_path_head`/`desugar_path`
helpers — `agent A { cells"d.step" }` yields
`sym\tA\tagent\ntok\tOpenBrace\t{\ntok\tCellsPath\td.step\ntok\tCloseBrace\t}\n`. Every other record
passes through verbatim. `expand_stream`/`expand_cells`/`cells_pair` split the recursion the same
way `parse_stream` does (call-site budget). (The `stream.vagent` consolidation this paragraph once
proposed was withdrawn by the let-inlining sweep below — shared reader defs would reintroduce the
member calls the inlining removed.) Two more frontend constraints surfaced:

- **`and`/`or` word operators mis-type in compound conditions.** `(f1 == "tok") and (f2 == "x")`
  fails frontend checking (`'and'/'or' require Bool operands`, `expected Bool, got Str`) even with
  each comparison parenthesized — the working shape is nested `if`s, exactly like
  `is_decl_keyword`'s match arms.
- **A bare `==` comparison can't be an if-branch tail value.** `if c then { f(x) == "s" }` reports
  `expected Str, got Bool` / `expected Bool, got Str` — the comparison appears to re-parse inside
  the call's argument list in tail position (conditions are fine: `if f(x) == "s" then` checks
  correctly). Wrap it as `if f(x) == "s" then true else false` or hoist into a `let`.

**Fifth real stage body — check (landed, structural validation v1):** `AstChecker.run_stage`
consumes the expander's stream and runs the two checks the flat records can express without an AST.
`check_stream` threads a **packed per-bracket-kind depth** beside the output accumulator —
db·10⁸+dp·10⁴+dk in one Int, each counter bounded by 10⁴ — so `tok` open kinds add their radix and
close kinds subtract it: a close whose own component is already zero appends
`err\tunbalanced_close\t<kind>` and leaves the depth alone, which catches the `(}`-style mismatches
the earlier shared counter netted to zero (`agent A { ) }` now flags `CloseParen` while the `{}`
pair still balances). A nonzero packed residue at end-of-stream appends
`err\tunbalanced_depth\t<int_to_str(total)>` where total sums the three packed components — the
first in-language use of the `int_to_str` builtin, which also closes the Int→Str rendering gap the
resolve paragraph flagged for scope-depth annotation. `sym` records pass through `is_meta_reserved`
(the module's existing 24-name oracle mirroring checker.cpp's shadow refusal) and a hit appends
`err\tmeta_reserved\t<name>` right after the symbol line. Findings are **in-band
`err\t<code>\t<detail>` records** — the stream always passes through so downstream stages and the
audit record stay intact (until refusal propagation below halts the walk). `check_bracket`/
`check_tok`/`check_sym`/`check_stream` split the per-line dispatch under the call-site budget
exactly like expand's; `match` rejects negative literal patterns, so the radix lookup goes through
the `abs` builtin. Verified over four walks: the balanced rich source passes through byte-identical,
`agent make_cell {` emits both `err\tmeta_reserved\tmake_cell` and `err\tunbalanced_depth\t1`, and
`agent A { ) }` emits `err\tunbalanced_close\tCloseParen` — the orchestrator's per-request var reset
makes repeat compiles in one arena free.

**Refusal propagation (landed):** the checker now scans its finished product with `has_err` (early
exit on the first `err` record, ~2 calls/line) and renders the verdict into the
`StageCompleted.stage` field via `stage_tag` — `"check"` clean, `"check-failed"` on any finding.
This sidesteps the flat-clause constraint (an `emit` nested in `if` stubs silently, so a conditional
`StageCompleted`/`CompileRefused` choice was impossible): the stage string IS the channel, the same
trick `let st := a.stage` already used for the payload. `StagedCompiler` gained an
`on StageCompleted where a.stage == "check-failed"` clause that sets `failed` and emits
`CompileRefused{stage: "check"}` — the walk halts at the check hop, emit/lower/assemble never run,
and no `CompileCompleted` is produced for a malformed unit. The refusal message is generic ("checker
reported errors") because behavior member defs can't scan the product cell; the err detail remains
observable on `check_product_text`. Verified: the error walk emits exactly five StageRequests + one
CompileRefused, and a following clean compile in the same arena still completes all eight stages.

**Sixth real stage body — emit (landed, operator lowering v1):** `AstEmitter.run_stage` consumes the
checked stream and rewrites the 11 unambiguous binary operator `tok` kinds (`Plus`, `Concat`,
`Star`, `Slash`, `Percent`, `Equal`, `NotEqual`, `Less`, `LessEqual`, `Greater`, `GreaterEqual`)
into `op\t<ordinal>\t<#NAME>\t<surface-text>` records via the module's existing
`emit_binary_opcode`/`opcode_kind`/`int_to_str` chain — `agent A { let x := -1 + 2 cells"d.step" }`
yields `op\t6\t#NEG\t-` and `op\t0\t#ADD\t+` mid-stream. Everything else passes through: `sym`/`err`
records, structural punctuation (`:=`, `->`, `?`, `&`, `|`), word operators (`and`/`or`/`not` are
`Keyword` toks — goal machinery, not scalar ops, so they correctly stay unlowered), and `CellsPath`.
`Minus` was the one ambiguous kind and is now disambiguated by **operand-expected state** threaded
through `emit_stream`: `-` in operand position (`:= -1`) emits `op\t6\t#NEG\t-`, `-` after an
operand (`1 - 2`) emits `op\t1\t#SUB\t-` — the update rule is an inline `match` on the token kind
(operand-yielding kinds vs. everything else), zero member calls.
`emit_op_rec`/`emit_op`/`emit_minus`/`emit_tok`/`emit_stream` split the per-line dispatch under the
call-site budget like the other passes. The test source is now
`agent A { let x := -1 + 2 cells"d.step" }` — thirteen tokens exercising the op transforms, the
unary/binary minus split, and the cells collapse in one walk (the let-inlining sweep below is what
made the richer source fit).

**Seventh real stage body — lower (landed, disposition v1):** `DeclLowerer.run_stage` consumes the
emitted stream and adjudicates every `sym` record through the module's existing disposition matrix.
`decl_canonical` maps the surface keyword to the canonical `decl.*` kind (`agent`→`decl.agent`,
`def`→`decl.fn`, `on`→`decl.handler`, `var`→`decl.field`, …; `module`/`import` return `""` — program
structure, not decls), then `decl_disposition` decides the rewrite:
`lower`→`decl\t<canonical>\t<name>\t<depth>`, `stub`→`stub\t…`, anything else→`refuse\t…` —
name/keyword slicing is tab-bounded so the depth field survives the rewrite.
`agent A { + cells"d.step" }` yields `decl\tdecl.agent\tA\t0` followed by the untouched
`tok`/`op`/`CellsPath` records. One context remap lives here: `behavior` is context-split in the
real grammar (top-level `DeclKind::Behavior`, agent-member `DeclKind::BehaviorUse` —
parser.cpp:879-887), and the flat stream can't see the parent kind, so `lower_sym` remaps
`decl.behavior`→`decl.behavioruse` on `depth != "0"` — `agent A{behavior U}` lowers U to
`decl.behavioruse` while top-level `behavior T{}` stays `decl.behavior`. Field extraction is inlined
as `let` scan expressions per the parser's call-budget lesson —
`lower_stream`/`lower_line`/`lower_sym`/`lower_decl` cost ~3 member calls per line. This is
*disposition*, not lowering proper: the records name what the fragment stage should build, but the
`.vagent` side emits no decl body cells or cell graph — `decls.cpp`'s real lowering (member records,
`+d.*` dims, clause minting) remains the honest residual; C++-side `materialize.{hpp,cpp}`
interprets the assembled manifest into spec cells in the meantime. The `lower_product_text` audit
var keeps the serialization readable from the test.

**Eighth real stage body — assemble (landed, manifest v1 + parentage):**
`FragmentAssembler.run_stage` consumes the lowered stream and turns each
`decl\t<canonical>\t<name>\t<depth>` record into a numbered
`frag\t<ordinal>\t<canonical>\t<name>\t<parent>` record, appending `image\t<frag-count>` at
end-of-stream — `agent A { + cells"d.step" }` finishes the walk as
`frag\t0\tdecl.agent\tA\t- … image\t1`, and `agent A { var x: Int }` links the field to its agent:
`frag\t1\tdecl.field\tx\t0`. Marked records share one dispatcher — `frag_mark` handles both `stmt`
and `sig` lines because a fifth `frag_stream` dispatch arm faulted the turn (see constraints). For
`stmt` it appends the stack-top ordinal as a sixth field, and a `frag_body` lookahead appends the
statement's *lowered* expression text as a seventh when non-empty: `let x := -1 + 2 cells"d.step"`
inside `agent A` assembles as `stmt\tlet\tlet\t1\tx\t0\t:= - 1 + 2 d.step`. For `sig` it appends the
owning decl's frag ordinal as a sixth field — exactly `pending` while the decl awaits its body brace
(`agent A { var x: Int }` assembles the signature as `sig\tvar\tx\t1\t: Int\t1`) — and *preserves*
`pending` rather than consuming it, since the signature sits between the decl record and its `{` and
the brace must still find the marker. The stmt scan is read-only — extent lines still emit as their
usual records afterward — joins tok field-3 / op field-4 surface texts space-separated, and stops at
a `Newline` record, any non-tok/op record, or a `CloseBrace` at expression-brace-depth 0 (the decl
body's own close; `Seen{v:1}` literals push depth first so their `}` continues the scan).
`stub`/`refuse`/`sym`/`tok`/`op`/`err` records pass through; `sig` is the exception — `frag_mark`
rewrites it with the owner ordinal while resolve/expand/checker/emitter/lowerer pass it through
verbatim like every non-owned kind.

Parentage is reconstructed from **brace tracking, not the depth field**. `frag_decl` emits the frag
record with parent = the top of a comma-separated stack of open decl ordinals (`"-"` when empty) and
passes its own ordinal forward as `pending`; the next `tok\tOpenBrace` pushes that ordinal top-first
and marks its `bflags` slot `'1'`, while every other line resets `pending` to -1 (a decl's body
brace must be the immediately following *significant* tok — `var x: Int` has none, so its pending
marker dies on the `Colon` tok). `tok\tNewline` is the exception: it passes `pending` through
untouched because a decl's body brace legitimately sits on the next line (`agent A\n{`), and killing
the marker there would open the brace unmarked. A `tok\tCloseBrace` pops the stack only when the
closing brace's `bflags` slot is `'1'`, so record literals like `Seen{v:1}` open `'0'` slots and
can't corrupt decl parentage. `bd`/`bflags`/`pending`/`stack` all thread as parameters since pure
defs can't mutate agent vars;
`frag_stream`/`frag_decl`/`frag_mark`/`frag_body`/`frag_tok`/`frag_pop`/ `csv_nth`/`csv_tail` split
the dispatch under the call-site budget, with field slicing inlined per the usual discipline.

Two runtime constraints this surfaced, both now load-bearing:

- **`str_to_int` can't feed `??`.** The checker types `str_to_int` as `Opt<Int>`
  (`checker.cpp:1132`) but the compiler's preflight types it as plain `Int` (`compiler.cpp:1543`) —
  so `str_to_int(s) ?? 0` refuses at compile ("null coalescing requires an Opt left operand") and
  the whole def silently produces `""`. The `StrToInt` opcode itself backtracks on invalid text
  rather than returning none, so there is no in-language unwrap anyway. The fix was to never need
  the conversion: the stack-top parent answer comes from brace tracking, and the depth field rides
  along as metadata only.
- **`str_slice` backtracks on inverted ranges.** `csv_tail` on a single-element list computed
  `str_slice(t, len+1, len-1)` — start past end — which faults the fragment (again surfacing as an
  empty product, not an error). Every slice whose bounds derive from list shape now guards the
  empty-rest case first.

This is *manifest* assembly — the serialized spine a materializer replays. The manifest now carries
enough structure for the C++ side to build real spec `Cell`s: `materialize.{hpp,cpp}` (below)
consumes frag/sig/stmt-extent records into opcode DAGs and registered fragments for the scalar
`decl.fn` path. What remains is *in-language* materialization — `fragment.cpp`'s residual of
emitting spec cells from `.vagent` code itself — plus coverage of non-scalar decl kinds.
`CompileCompleted.image` now carries the assembled manifest itself — the orchestrator unwraps the
assemble product with `zz.text_of` and emits it as the `image` field (the same
let-bound-Str-in-payload pattern as `stage: st`), so the completion record is the image rather than
a `"vagent.image"` placeholder. The test reads the `image` field back off the outbox payload cell's
`+d.step` children and diffs the whole manifest. With all eight stage bodies real,
`StagedCompiler`'s in-language pipeline now produces a complete serialized image with real decl
parentage — the remaining work is fidelity (expression-level parsing, real lowering, real
fragments), not orchestration.

**Manifest reader (landed, C++ side):** `vagent/manifest.{hpp,cpp}` — `parseStagedManifest(image)`
is the host half of the assemble contract. It replays the assembler's pending-ordinal + brace-flag
stack (the same algorithm `frag_stream`/`frag_tok` thread as parameters) so every record comes back
with its enclosing frag ordinal already resolved: `frag` lines carry `parent`, `sig` records their
declaring frag, `stmt` records their enclosing frag plus the optional lowered `body`, and
`ManifestLine.owner` tags every extent line (`tok`/`op`/pass-through) with the frag whose body brace
encloses it — `nullopt` at top level. Field slicing respects the free-text tails: `tok`/`op`
payloads and stmt bodies take the line remainder (string literals can hold tabs), while `sig` splits
its owner at the *last* tab since signature text may itself contain tabs. Record-literal braces
replay the `'0'`/`'1'` bflags rule, so `Seen{v:1}` can't corrupt ownership. `lines` keeps every
record in stream order — the lossless spine a materializer replays — while `frags`/`sigs`/`stmts`
index the structural records; `fragCount`/ `hasImageTrailer` surface the `image\t<count>` trailer.
Refusals are `std::expected` errors naming the offending line, reserved for unparseable required
integers (frag ordinal, sig/stmt depth, image count); brace imbalance and unknown records are
tolerated the way `frag_stream` tolerates them. The walk test feeds the reader the real assemble
product of the tenth compile (`behavior T{}\nagent A{behavior U}`) and two literal manifests — one
nested agent/field/fn with signatures and a stmt extent, one record-literal brace case — so reader
and assembler provably agree on live output. This is the IR `build_fragment`/`validate`/`register`
consume next; the manifest is no longer write-only text. A companion header-only reader,
`vagent/signature.hpp`, parses a `sig` record's space-joined text into its structural shape —
`SigShape::Params` for `( x : Int , y : Opt < Cell > ) : Bool` def signatures (params plus optional
return type; commas inside `<>` generics don't split), `SigShape::Type` for `: Int` var annotations,
`SigShape::Names` for `implements`/`uses` lists (`:` collapses back to `:` so `std : meta` reads
`std:meta`), and `SigShape::Other` for handler tails and anything unrecognized — the parse is total,
malformed input lands in Other with raw text preserved. Type payloads keep the assembler's
space-joined spelling. The first interpretation pass landed with it: `recordFields(manifest)`
recovers `name: Type` field declarations from `decl.record`/`decl.event` frag extents — an
`Identifier` + `Colon` pair starts a field, type tokens run to `Comma`/`Newline`/the frag's own
close, and member decl frags inside the body are skipped (a `var` member is a `frag`+`sig` pair,
never a field). Field names must lex as `Identifier`, so keyword-named fields are a documented
residual. The broader pattern this establishes: once the manifest is the contract, remaining
fidelity is C++-side interpretation with no turn budget, while the `.vagent` stages keep the raw
material faithful.

**Expression tree (landed, C++ side):** `vagent/expr.{hpp,cpp}` closes the precedence gap —
`parseExpression` climbs the §8.4 table over the extent vocabulary (`exprTokens` normalizes a line
range into `ExprToken{kind,text}`: toks keep their kind, `op` records contribute their canonical
`#NAME`). Structural records gained `lineIndex` so `stmtExtent` can find a statement's extent — the
tok/op lines after the head up to `Newline`, a frag-closing `}` at expression-brace depth 0, or any
non-tok/op record — and feed it to the parser. The climb covers all eleven levels: `:=`/`=`/`<-`
strips as the binding marker, `?`/`??` (rebuilt from doubled `Scan` toks), `|`/`&` (doubled
`Alternation`/`Ampersand` collapse to `||`/`&&`), `or`/`and` Keywords, the six `#`-comparison ops
(nonassoc — `a == b == c` refuses to `Other`), `to`/`..`/`by` ranges (`to X by Y` keeps its third
step arg), `#ADD`/`#SUB` at 10, `#MUL`/`#DIV`/`#MOD`/`#DIVMOD` at 11, with `#NEG`/`!`/`not` prefix
(`not`'s operand minimum 8 preserves the pinned `not x == 2` = `not (x == 2)` reading) and `.`/call/
index/`{fields}`/`cells"path"` postfix — `CellsPath` attaches as `Access` since `expr cells"path"`
is dimension navigation. Trailing `;` terminates rather than fails. The tree is
`ManifestExpr{kind,op,text,args,fields}` — `Binary` [left,right], `Unary` [operand], `Call`
[callee,arg…], `Index` [base,index], `Access` [base]+member text, `List` elements, `Record`
type-name text + `fields` name→`ExprParse::values` index pairs (indices, not pointers, survive
vector growth). Constructs outside the scalar core — `if`/`match`/statement keywords in operand
position, unclosed delimiters — degrade to `Other` with the region's raw text; the parse is total.
The walk test feeds the reader the real assemble product and proves `let x := -1 + 2 cells"d.step"`
yields `#ADD(#NEG 1, Access(2, d.step))` end-to-end.

**Fragment materialization (landed, first slice):** `vagent/materialize.{hpp,cpp}` —
`materializeFragment(arena, core, vm, meta, manifest, fragIndex)` closes the loop from manifest IR
to registered code. `fragBodySpan` finds a frag's body — the first `OpenBrace` tok after its record
(Newline/sig records may intervene; any other record means no body) through the *last* line owned by
the frag ordinal, which is provably its own `}` since owner tags are computed pre-pop — and
`fragBody` segments it into `let` bindings (stmt records via `stmtExtent`) and raw token runs split
on `Newline`, with a leading `return` Keyword stripped from result extents. `emitExpr` lowers each
`ManifestExpr` to the same slot discipline `runInlangEmitter` uses — `Resolve` ops for sig
parameters (`parseSignatureText` → `+d.grab` descriptors + env slots), literals to scalar/text
cells, `Unary`/`Binary` to `Neg`/`Not`/`Add`…`Gte`/`And`/`Or` ops, `.name` `Access` to `Find`
(subject + member-name cell). Calls, indexing, cells-path navigation and `Other` extents refuse with
named errors rather than emit wrong bytecode. The spec cell mirrors inlang's tail exactly —
`entry`/`result_slot`/`produced_slot`/`result_type`/`pure`/`closed` vars, `+d.grab` params,
`+d.refs` body cells — then `buildFragmentFromSpec` → `validate` → `registerCode`. A second slice
widened `emitExpr`: `ManifestExpr::Record` converts to the typed `Expr` and reuses `marshalTermExpr`
(ground-term fields only — calls inside records refuse), returning the `literalCell(int64(term))`
ref-box `compiler.cpp`'s `recordCells_` arm emits; `List` rank-materializes elements on
`+d.grab`/`+d.step` under a fresh head and returns the `reference(head)` ref-box (`[]` names
`core.emptyListCell()`); `none` names `core.noneCell()`; `??` lowers to a `#OPT_COALESCE` host-call
`Nop` and `to`/`..` to `#RANGE_LIST` (three args, step defaulting to a literal 1). Host calls
required one runtime change: the validate arity table licensed `Nop` only as `(0,0)`, so labeled
`#`-dispatch ops — which `compiler.cpp`'s `hostCall` has always emitted with 0–4 inputs and one
result — could never register. `meta.cpp`'s `kArity` now lists the five host-call shapes; the table
cannot key on cell content, so it licenses the input counts the emitters produce and
`VortexStdLib::call` remains the per-label arity authority at dispatch. A third slice taught
`fragBody` the statement level: `let` extents open with the let's own head — an optional `: T`
annotation then `:=` — so the materializer strips through the first `Assign` tok before
`parseExpression`, and the bound slot populates `env` for later identifiers; non-`let` stmt records
(`stop`/`emit`/`ask`/…) are verb clauses, not expressions, and refuse by keyword rather than parse
as one. `let x := 1 + 2` → `return x * 3` materializes, and `StagedCompilerMaterializesLiveDef`'s
second walk proves `def g(){let x:=1\nx}` end-to-end — kept at twelve tokens because the lexer
spends ~4 member calls per token against the ~55-per-turn budget. A fourth slice widened calls and
indexing: `emitCall` lowers bare-identifier builtins to their opcode forms — `str_len`, `abs`,
`min`, `max`, `clamp`, `trim`, `to_lower`, `to_upper`, `int_to_str`, `str_to_int`, `bool_not` →
`#BOOL_NOT`, `head_of` as identity — and the op-sequence builtins `byte_at` (the compiler's
`Max(index,-1)`+`Add(1)` compatibility sequence) and `str_slice` (0-based start → 1-based closed
interval); member/module callees, unknown names, `run`, scan builtins and cell-program specials
refuse by name with arity checked first. `emitIndex` dispatches on a new `EmitterState::types`
environment — signature parameter type heads from `parseSignatureText` plus literal/list inference
for `let` RHS roots — `Map` → `#MAP_GET`, `Str` → `StrSlice` (scalar or `..`/`to` range),
`List`/`CellList`/`Tuple` → `#RANK_AT`/`#RANK_SLICE`, and untyped bases refuse rather than guess. A
fifth slice added cells-path navigation: `cells"…"` is a prefix primary in the real grammar
(`ExprKind::Cells`, anchor-named subject — not the postfix form `expr cells"…"` my earlier parser
invented, which stays an `Access` and refuses), so `ManifestExprKind::CellsPath` carries the raw
path text and `emitCellsPath` feeds it to the real `parseCellsPath`, then lowers each traversal step
to the same four-input `Linked` `emitCells` binds (subject, dim-scalar, neg, follow — the VM reads
scalar values, so fresh cells stand in for the canonical zero/minusOne). Home (`##`) and `$var`
anchors work — the latter sets `follow` so `Linked` reads through the binding's ref-box — while
literal-cell anchors (source-arena ids), `%` creation steps and `[{…}]` filters refuse by name.
Control-flow extents and the verb statements still refuse with named errors. A sixth slice deepened
the type env: `let` annotations (`let q : List < Int > := …`) are captured before the `:=` strip and
beat inference, bare-identifier RHS aliases inherit the source's type head (`let p := xs; p[0]`
dispatches like `xs[0]`), and `inferType` learned fixed-result builtins (`str_len`/`str_to_int`/
`byte_at`→Int, `int_to_str`/`to_lower`/`to_upper`/`trim`/`str_slice`→Str, `bool_not`→Bool) while
numeric-generic results stay untyped; `let p := x + 1` still refuses `p[0]` as untyped. A seventh
slice added the cell-producing builtins — `make_cell(v)` lowers to `New`(home, `d.step`, 0, true)

- `Value`(fresh, 0, -1, v) returning the `int64(fresh)` ref-box, `program()`/`agent_cell()` ref-box
  the MetaRuntime bind-set roots (unbound → home, matching compiler.cpp's fallback), and
  `boot_writer()`/`boot_linker()` resolve through `ensureBootstrapPair`. That exposed a latent spec
  bug: the epilogue hardcoded `pure=1`, but `make_cell`'s `New`/`Value` are in meta.cpp's `kImpure`
  set — `EmitterState` now flags body-phase impure op kinds (`emitBody` drops before the epilogue so
  its own `Value` doesn't false-positive) and writes the real flag. An eighth slice added the scan
  builtins — `tab`/`move`/`match`/`many`/`upto`/`any`/`find` bind arg + a ref-box naming the
  fragment's unchained `Fail` op (`EmitterState::failOp`, minted lazily outside `opChain` since it
  is a jump target, not a sequential op), `pos()`/`pos(n)`/`subject()` take the fail ref alone or
  with a target; `callResultType` learned their result types (queries→Int, cursors→Str). The tests
  prove `def f(x: Int): Int { return x + 1 }` materializes to a registered head and `h(1)` refuses
  cleanly. `StagedCompilerMaterializesLiveDef` closes the loop end-to-end: `def f(){1}` walks all
  eight `.vagent` stages to a real assemble product, `parseStagedManifest` reads it, and
  `materializeFragment` registers a head — in ~1.7s. Two constraints the live run surfaced: literal
  and identifier cells must be `track()`ed like inlang's `lit.*`/`ident` arms or the spec's
  `+d.refs` wing misses the result slot; and `registerCode`'s closed-world checks (`programCells()`
  BFS over the program vocabulary, `registerHead`'s per-head `labelOf`, the `stepChain` walks in
  `verifyClosed`/`collectCoveredOps` — all unbounded by design) scale with program size, so
  materializing into the pipeline's own arena — nine lowered module images — is effectively
  unbounded. The manifest is arena-independent text; materialize into a fresh arena (or accept the
  O(program) registration cost as a known residual). A ninth slice added user-defined calls:
  `materializeFragment` takes an optional `callTargets` map (name → already-registered head), and
  after every builtin arm fails a bare identifier found there lowers through `emitUserCall` — the
  `emitMemberCall` shape with a compile-time head: args stage left-to-right on `+d.grab`/`+d.step`,
  `RunCall`(box, `d.entry` dim-scalar, fail-ref, args-rank-ref) hops head→entry, `RunResume`(box,
  fail-ref)→out gates the result, and the §5.2 caller-save spills every value cell minted before the
  callsite — `EmitterState::spillCells` collects parameter `Resolve` slots and every `emitExpr`
  result via the `emitExpr`/`emitExprNode` wrapper split, snapshot at callsite entry — through
  `#BIND` ops ahead of `RunCall` and `#RESOLVE` ops behind `RunResume` under `#f<site>.<i>` names.
  Callee purity isn't cheaply knowable so call-bearing fragments spec `pure=0` (conservative);
  builtins keep name precedence, unknown names still refuse, and forward references need the caller
  to materialize callees first — recursion works only if the head is already registered (self-calls
  can't see their own head through this map). A tenth slice added `run`: the shared
  RunCall/RunResume + spill tail factored into `emitCallOps(box, argsRankRef, spillMark)`,
  `emitUserCall` builds the compile-time-head box and positional rank, and `emitRunCall` handles
  §6.2's dynamic form — `run(operand)` / `run(operand, [args…])` binds the *evaluated* operand cell
  as the box (head resolution deferred to run time, no callTargets entry) and reuses the args list
  literal's `emitList` rank directly as the staged-args rank since it already carries the
  `+d.grab`/`+d.step` walk `parameterCells` performs. `run` checks before callTargets so a user
  `def run` can't shadow the special form, matching compiler.cpp's dispatch order; non-list second
  operands and arity >2 refuse by name. An eleventh slice completed cells-paths: `emitCellsPath` now
  mirrors `emitCells` fully — `%` creation steps emit `New`(subject, dim, neg, true)→fresh plus a
  `Value` write for named literals (bare `%` stays unnamed), single-literal steps advance the
  subject to the created cell while multi-literal steps leave it (rank siblings), `[{+d.f}]` filters
  bind the six-input `Linked` form, and a path with no traversal materializes its ref-boxes as a
  rank under a fresh head — `$v` with no steps `Value`-reads through the binding box first.
  `New`/`Value` trip the body-impurity flag so mutating paths spec `pure=0`, matching the checker's
  refusal of mutating paths in pure positions. Literal-cell anchors still refuse (source-arena ids).
  A twelfth slice added member/module call lowering: `recv.method(args)` dispatches the std:map
  method table (`get`/`set`/`has`/`keys`/`len` → `#MAP_*` host calls with the receiver prepended,
  gated on a `Map`-typed receiver — `Map{…}` literals now type as `Map` so `let m := Map{…}`
  receivers resolve), `#MAP_SET` appends the P39 marks bitmask computed from a type-head
  approximation of `payloadMayBeCellRef` (definite scalars don't mark; cell-ish/Opt/untyped mark
  conservatively), and bare unqualified exports (`len(m)`, `has(m,k)`, the zigzag/hypertime names)
  lower through a mirrored `bareStdlibCall` table after callTargets so user defs keep precedence.
  Non-Map receivers and unknown methods stay named refusals. A thirteenth slice completed qualified
  calls: `std:<module>.<export>(args)` — the base Identifier's text carries ':' so no import record
  is needed — dispatches a mirrored `moduleCall` table (std:map/std:zigzag/std:hypertime, ~40
  entries) to the same `#` host ops with args in order and no receiver prepend. `as`-aliases
  (`zz.step`) still refuse: they need the manifest to carry import records. The slice also fixed a
  marks-operand bug — `#MAP_SET`'s P39 bitmask now computes from the call's last two arguments
  (key/value) via `appendMapSetMarks`, covering method, qualified, and bare set forms uniformly; the
  method form previously read past `e.args` and the bare form skipped marks entirely. A fourteenth
  slice landed import-alias resolution end-to-end: parser.vagent's `import_scan` now space-joins
  token texts for `import` decls (the bare concat welded `as zz` into the path — "std:zigzagaszz"),
  `uses` keeps its comma-join; the manifest gained a typed `syms` vector + `ManifestKind::Sym` since
  resolve.vagent's `sym\t<name>\t<kw>\t<depth>` records — not `decl`/ `frag` records — are what
  actually survive assembly for imports; and `materializeFragment` derives `moduleAliases` from
  `sym` records with `keyword=="import"` (path self-maps, `as` adds the alias, `(…)` symbol lists
  stay unconditional like compiler.cpp's bareStdlibCall). `alias.export(args)` resolves through the
  map before map-method dispatch, matching moduleCallee's precedence; unknown exports refuse by
  resolved module name. Remaining coverage: `on`/handler bodies, `emit`/side-effect statements,
  member `def`s with cross-decl name collisions (callTargets is a flat namespace), `reify` and other
  cell-program specials, and control-flow (`if`/`match`/`for`) extents — all still named refusals. A
  fifteenth slice added the `Tuple` production: `parsePrimary`'s paren arm now distinguishes
  `(a, b, …)`/`(a,)` from the grouping form, producing `ManifestExprKind::Tuple` with element args.
  `emitExprNode` routes Tuple through `emitList`'s rank-materialization — the same `emitSequence`
  arm compiler.cpp shares — and `inferType` names the `"Tuple"` head, which `emitIndex` already
  accepts for `#RANK_AT`/`#RANK_SLICE`. Tuple elements inside record literals still refuse through
  `manifestToExpr`'s ground-term-only contract. The same slice added `()` — `ManifestExprKind::Unit`
  lowers to a fresh unwritten cell, the same don't-care discipline as compiler.cpp's `cells_->unit`
  temporary (Unit positions never inspect the value, and the validator accepts an unwritten
  result_slot).

  A sixteenth slice landed expression-level `if`: `parsePrimary` recognizes
  `if cond then a [else b]` as `ManifestExprKind::If` (args = [cond, then, else?]; `then`/`else`
  Keywords can't appear inside arm expressions so `parseExpr(1)` stops cleanly, and a missing `else`
  stays two args). `emitIf` mirrors compiler.cpp's Choice/ChoiceDepth/Cut/gate shape on the
  deferred-bind machinery the linear `opChain` needed: `ChoiceDepth`→depth cell, `Choice`
  (else-entry ref bound late), condition, `Branch(cond, refCell(cutOp))` — truthy jumps to
  `Cut`→then-entry, falsy falls through spin to `Jump(Fail)` which backtracks into the else arm.
  Both arms `Value`-write a shared result cell; the else arm's end `Jump` registers in `pendingJoin`
  and binds to *whatever op mints next* — the natural continuation — while
  `rawNextMint`/`mintCapture` grab each arm's first op as its entry target without a spin link.
  Ordering matters twice over: the `Cut` mints raw after `failJump` so no spin ever targets it, and
  the else's join registers only *after* the then arm completes — registering earlier let the then
  arm's first mint claim the join (the bug the first test run caught: else path jumped into the then
  `Value`). `inferType` propagates an agreed arm head and stays untyped for a missing else
  (`thenType | Unit` has no single head). Verified by real `runFragment` execution, not just
  validation: bare `if`, `let`-bound `if`, nested `if` (dangling-else binds inner), and an if-result
  feeding a later `Add` — truthy/falsy both yield the right arm. Block-form arms (`if c then { … }`)
  still refuse: arms are expressions only, matching the manifest's token extents.

  A seventeenth slice completed the `#OPT_*` postfix family. The staged lexer has no `QuestionDot`
  kind, so `?.` arrives as `Scan`+`Dot`+name — unambiguous since `.name` can't start an operand —
  and `expr.cpp`'s postfix loop recognizes it plus `expr?`/`expr!` with parser.cpp's `startsOperand`
  lookahead disambiguating `?`-unwrap from the infix `?` scan op (end-of-extent counts as a
  separator, so `let y := x?` unwraps). `emitSafeNav` mirrors `emitOptOp`'s gate without CPS:
  `#OPT_IS_SOME` feeds a `Branch` whose falsy fallthrough spins into a none-arm `Value` while truthy
  refs the raw-minted `#OPT_UNWRAP`→`Find` some-arm — the same join machinery `emitIf` uses, minus
  Choice/Cut/Fail. `emitSoftUnwrap` (`expr?`) gates `#OPT_UNWRAP` against the fragment `Fail`
  exactly like compiler.cpp's SoftUnwrap arm — the unwrap out cell is the value directly since the
  none path never produces one. `expr!` parses to `HardUnwrap` but refuses by name: its
  `#OPT_IS_SOME` precondition clause is a contract op-graph the v1 validator rejects ("out of v1
  scope"), and the bare `#OPT_UNWRAP_HARD` degrade would silently return none for `none!`. Verified
  by real execution: `{v:7}?.v?`→7, `none?.v`→noneCell, `none?`→VmFault, `none!`→named refusal.

  An eighteenth slice gave the goal operators their real backtracking semantics. `a | b` lowers
  compiler.cpp's alternation arm — `Choice` binds the right arm's entry as its backtrack
  alternative, the left arm runs inline and `Value`-writes the shared result, and the left end-Jump
  defers through `pendingJoin` to the continuation; **no `Cut`**, so the choicepoint survives a
  successful left and a later failure retries the right (true `;/2`). `a & b` lowers the conjunction
  arm — no `Choice` at all: gated sides `Branch` to the right arm or `Jump(Fail)` outward, and the
  result is the right side's value. Both reuse the `if` machinery (`rawNextMint`/`mintCapture` arm
  entries, `refCell` targets, deferred joins). `boolGate` mirrors the reference's
  Bool-type-plus-not-comparison rule by shape — `or`/`and`/`not`/`!` always yield Bool and gate;
  every other binary, comparisons included, does not — since `inferType` has no Binary/Unary arms.
  Two divergences from a naive port were caught in review: `emitConjunction` must only *arm* the
  entry capture when its left gate exists (an unconditional `rawNextMint = false` disarmed an
  enclosing `|`/`if` arm's pending capture, so `x | (p & q)` would have backtracked past the whole
  conjunction into an unwritten cell), and `&&`/`||` are not operators in the reference grammar —
  the pair-rebuild in `binOpAt` was removed so they surface as parse failures like the real lexer
  produces. Verified by real execution across nine fragments: failing-left alternation, literal-left
  short-circuit, nested-choice exhaustion, Bool-gated arms both directions, `&` sequencing and gate
  failures, `&` nested as `|`'s right arm in gated and ungated forms, and the `&&` refusal. A
  nineteenth slice completed the scan substrate with infix `?`: `s ? e` lowers compiler.cpp's
  scan-choice arm — `ScanPush` plants a cursor cell on the subject (linked into the `d.scan` rank
  with the subject on `d.grab`), `ChoiceDepth` snapshots the depth for the committing `Cut`,
  `Choice` binds a raw-minted fail-side `ScanPop`→`Jump(Fail)` pair as its alternative, and the
  right arm (the scan goal) runs inline: success reaches `ScanPop`→`Cut`→a `pendingJoin`-deferred
  continuation `Jump`, failure backtracks into `popFail` which pops the cursor and fails outward.
  The pop/fail pair mints after the join jump so no spin ever targets it, and the join registers
  last so it binds the real continuation rather than the fail branch. Parsing needed no changes —
  `expr.cpp` already carried `Scan`/`?` at precedence 2, matching the reference's
  `Scan ::= Choice [ '?' Choice ]` non-associative level, and the scan builtins (`tab`, `move`,
  `match`, `many`, `upto`, `any`, `find`, `pos`, `subject`) already emitted through `emitCall`.
  Verified by real execution across five fragments: a literal right arm, a failing right arm
  unwinding to `VmFault`, the stdlib idiom `line ? (tab(upto("b")) | "")` on both a matching subject
  (`"aXbYc"`→`"aX"` — `upto` yields position 3, `tab` slices 1→3) and a non-matching one
  (`"aXc"`→`""` through the `|` fallback), and `(line ? tab(upto("b"))) | "FB"` proving the `?`'s
  ChoiceDepth/Cut machinery composes inside an enclosing alternation in both directions.

  A twentieth slice opened the fragment.cpp residual: the first fragment emitted entirely by
  in-language code. `mint_op`/`op_bind_in`/`op_bind_out` (the prior slice's ABI) plus the existing
  `make_cell`/`set_var`/`set_link`/`build_fragment`/`validate`/`register` verbs let an `on` clause
  mint the `Value`/`Return` epilogue ops, wire the four Value inputs and one output through the
  OpHandle slots, spin-link `d.spin`, and assemble the spec cell — `make_cell(cell)` doubles as the
  Int64-boxing `materialize.cpp`'s `addVar` performs (`evalMetaArg` hands the verb the cellref as
  int64, `makeScalarCell` stores it), so spec vars need no new primitive and `.vagent` never reads
  them back. The `+d.refs` wing chains Int64-boxed bodyCells on `d.step` in `track()` order
  including the bind re-tracks. `VagentExecutorTest.StdMetaEmitConstFragmentFromVagent` lowers such
  a clause, runs it, and `runFragment`s the produced head to `42` — `def f(){42}` built without
  `materializeFragment` or `buildFragmentFromSpec` in the loop.
  `StdMetaEmitBinaryFragmentFromVagent` repeats the pattern one level deeper — `def f(){20 + 22}`
  mints a real `Add` op between the literals and the epilogue (entry = `opChain.front()` = the Add,
  `result_slot` its output cell, spin `add→Value→Return`), proving opcode-DAG emission, not just
  epilogue assembly. `StdMetaEmitParamFragmentFromVagent` adds the signature machinery —
  `def f(x: Int): Int { x + 1 }` mints a `Resolve` op per param (name cell in, slot cell out, ahead
  of the body ops so entry is the Resolve), declares `(name, type)` on the spec's `+d.grab` chain
  from which `buildFragmentFromSpec` derives arity and the descriptor's parameter records, and
  `runFragment(head, {41})` binds `x=41` through Resolve into the Add — `42`. `build_fragment`
  remains the spec interpreter for now; the residual is now emission-side (`emitExpr`'s opcode DAG
  and spec construction moving into emitter.vagent defs), with `buildFragmentFromSpec` itself the
  last C++-side cell-surgery interpreter. `StdMetaEmitCoalesceFragmentFromVagent` proves the
  host-call form — `def f(x: Opt<Int>): Int { x ?? 7 }` mints `mint_op("Nop")` and labels it
  `#OPT_COALESCE` via `zz.set_text` (the dispatch label is cell text on the `textOf` facet, so no
  label argument on `mint_op` is needed), binds the opt/fall operands through OpHandle slots ahead
  of the epilogue, and `runFragment` yields the arg when present and the fallback `7` on the
  `noneCell` sentinel — the same `#`-dispatch channel builtins, ranges, and module calls will use.
  The `+d.refs` wing and grab chain follow the same `track()` order as the arithmetic fragments.
  `StdMetaEmitConstViaVagentDef` moves the emission into a `def` method — the shape real
  emitter.vagent helpers take. Meta verbs make the body `+d.step` spine content, so a bare
  `emit_const()` in the clause lowers to a `member:call` the executor `runSpine`s: every verb,
  `build_fragment`, `validate`, `register`, and agent-var writes (`head_opt`, `valid_ok`) all
  execute, and `runFragment` on the captured head yields `42`. Two invocation-channel facts landed
  with it: the member:call tail carries only the last scalar segment's value (compound/`Opt<Cell>`
  returns don't survive — results go through agent vars instead), and an `if` statement's guarded
  members did not fire inside this member:call'd spine, so the proven body is straight-line —
  control-flow forms inside spine defs remain the open question for AST-driven emission.

**Let-inlining sweep (landed):** resolve, expand, checker, and emitter still carried the
`token_line`/`line_f1..f3` member-call reader chain — `line_f3` alone nested ~7 invocations per
field, so those passes cost ~9–15 calls per line against the ~55-per-turn ceiling. Every pass now
inlines field slicing as `let` scan expressions and keeps member calls only for *semantics*:
classifiers (`is_meta_reserved`, `is_binary_op_kind`, `bracket_delta` — the checker's fused
open/close match replaced two classifier calls per tok line), pair collapse, and recursion. Per-line
cost is ~2–4 calls everywhere, and the integration source grew to
`agent A { let x := 1 + 2 cells"d.step" }` — twelve tokens exercising `Keyword`/`Assign`/`Integer`
kinds, the `Plus`→`#ADD` lowering, and the cells collapse through all eight stages in one walk. The
`stream.vagent` consolidation note from the expand paragraph is withdrawn: shared reader defs would
reintroduce exactly the member calls the inlining removed — duplication is the price of the budget,
and it is now uniform across all eight passes.

**Scalar-vs-spine boundary (mapped):** the `+d.entry`/`+d.step` split is a *purity* split, not just
a shape one. Scalar `def`s are pure fragments — arithmetic, string ops, comparisons, sibling member
calls, literals, conditionals, and **read-only** host ops (`1..n`→`#RANGE_LIST`, `m.keys()`→
`#MAP_KEYS`, rank probes). Any **mutating** host op forces a `+d.step` spine body: `std:zigzag`
cell-graph construction (`make_cell`, `set_text`, `set_value`, `set_link`, `link`, `insert`,
`follow`, `clone_chain`) — the primitives a stage needs to *build* an AST/token/product — all land
spine-bodied, as `invoke` confirms (`SpineBody` refusal). `++` is **string concat only** by design
(`checker.vagent` types it `Str`-only, `emitter.vagent` maps it `#ADD`); it is not a list-concat gap
— lists build from literals, host-op producers, or cell graphs, never `++`. Spine bodies already
run: `runSpine` (executor.cpp) walks a `+d.step` root's members — host-verb members through
`runHostStep`, scalar members through `runFragment` — and the ask/await answer path (executor.cpp
§5.2) branches on the `+d.entry` discriminator to `runFragment` *or* `runSpine`, returning
`SpineTail{value, head}`. `runSpine`/`runHostStep` are lambdas inside `VagentExecutor::operator()`'s
turn context, so a host-side spine-def call needs either that turn context factored out or a
synthetic turn. The genuine stage entries are `on StageRequest` clauses (compiler.vagent's
orchestrator already emits all eight); the actor dispatch is proven — broadcast plus the contract's
string-field `where` guards routes each `StageRequest` to its pass agent and
`StageCompleted{product: Opt<Cell>}` back (the "Stage-entry dispatch loop" probe above) — so what
remains is the pass modules growing the entry clauses and stage defs themselves, the in-language
pipeline distinct from the host-side `StagedDriver` stand-in.

**Goal-side clause ownership (landed):** `MetaRuntime::selectClause` (`meta.cpp`) collects a goal
symbol's `clausesOf(host)` into weight-sorted `Candidate{clause, owner, weight}` — `owner` there is
the *behavior instance* for `$owner` binding, not clause-agent ownership, the same collision
`dispatchEvent` had. The event-side recipe ported verbatim: each clause's `+d.holder` reads through
records.hpp's shared `clauseOwnerCell` (clause mark → host symbol's first-writer mark → legacy
broadcast) and candidates whose owner matches neither `binds_.agentCell` nor its agent *type* are
skipped. `agentTypeCellOf` moved from executor.cpp's file-local `ExecutorDims` helper into
records.hpp beside `clauseOwnerCell` — `dispatchEvent` and `MetaRuntime::agentTypeCell` (which
resolves `d.dirs`/`d.agents` resolve-only, never minting under a live turn mark) share the one
directory/`+d.name` walk. `adoptGoal` routes the filter through its initial `selectClause` call, and
the resume path's re-selection inherits it. Behavior-table candidates stay unfiltered — the instance
walk is already scoped to the bound agent's mounts, and a behavior clause's `+d.holder` names its
declarer, not the mounter. Learned/grafted/replayed plan clauses carry the stamp
(`stampClauseOwner`), so the filter covers them for free. Proven by
`VagentSelectTest.SameModuleTwoAgentsIsolateGoalClauses` (selection per bound agent) and
`VagentExecutorTest.SameModuleTwoAgentsIsolateGoalClauses` (each agent's `adopt` runs only its own
plan).

### Stage 5: Emitter-in-Language (Wave 3 — `apps/common/xanadu/vagent/stdlib/emitter.vagent`)

**Goal:** Write the fragment emitter in VAgent (`emitter.vagent`), consuming R1 type-annotated AST
cells and emitting a fragment graph via `join_batch` + `build_fragment` + `register_all` that
satisfies every invariant of `compiler.cpp` and `fragment.cpp`
(`design/vagent-metacircular-compiler.md` §3.3, §4 D1 Stage 5, D5).

`emitter.vagent` lives under `apps/common/xanadu/vagent/stdlib/` — edits there overlap
`design/vagent-stdlib-refactoring-plan.md`'s scaffold work (its Appendix A owns the canonical stdlib
vocabulary); coordinate before diverging. **Member-`def` constraint (Stage 1 scope caveat —
superseded):** the `build_fragment`/`register_all`/`join_batch` calls this stage prescribes are
`std:meta` host verbs; member-`def` spines landed (`f893a967`) and `let x := <meta-call>` results
now bind across guarded spine members, so a `def` body can hold them in statement/`let`-RHS
position. A meta call nested inside a larger scalar expression still has no lowering — hoist it to
its own `let` first.

1. **Exact Emission Contract Reproduced in VAgent (via Recursive AST Walk):**
   - **Wrapper & Prologue (`compiler.cpp:1880-1902`):** Wrap the body in a `Choice` mark (with
     `Fail` alt target), emit `Resolve` ops in **reverse parameter order**
     (`i = paramCount; i-- > 0;`), and tail `OpcodeKind::Return`.
   - **Body DAG (`compiler.cpp:1195-1879`):**
     - Literals (`lit.int`, `lit.float`, `lit.bool`, `lit.str`, `lit.unit`): mint scalar/text cell
       via `make_cell` and copy into target slot via 4-in `OpcodeKind::Value`.
     - Binary/Unary/String ops: emit 2-in/1-out, 1-in/1-out, or 3-in/1-out op cells with two-hop
       `Jump` continuations (`slot → refBox(Int64(targetOp))`).
     - Conditionals (`if`, short-circuit `&&`/`||`): emit `Branch` (`[condSlot, refBox(onTrueOp)]`,
       `+d.spin → Jump(onFalseOp)`).
     - Owner fields (`$owner`): when the enclosing declaration has owner fields and an `ident` or
       `assign` matches an owner field, emit `#FIND($ownerSlot, fieldNameCell)` or
       `>SET($ownerSlot, fieldNameCell, valSlot)`.
     - Scope & Exclusions (`D5`, `design/vagent-metacircular-compiler.md:609-617`): v1 emits scalar
       fragment bodies; nested `code"..."`, `static`, member `def` calls, and nested `run` inside
       runtime-compiled bodies return `Opt::none` with a diagnostic record on `$compile_error`.
   - **Apparatus & Registration:**
     - Assemble the `spec` cell and call `build_fragment(spec)` to mint the head, descriptor,
       parameter chain, `+d.recipe`, and `+d.refs` chains, then call `register(head)` (or
       `register_all` for multi-head batches).
1. **Self-Application Equivalence Gate:**
   - Run `emitter.vagent` on the R1 ASTs of:
     1. `boot:writer` and `boot:linker` (verifying graph isomorphism modulo cell indices and serial
        labels against Stage 4's C++-minted bootstrap pair).
     1. The scalar fragment corpus in `tests/xuzz/vagent_compiler_test.cpp`.
   - Every emitted head must pass `validate(h)`, commit through `register(h)`, survive a P16
     checkpoint + `runGenesis` round-trip, and produce identical results under `run(c, args)`.

**Stage 5 — LANDED (`87b7e0a4`, `840b17ba`, `6290a43a`, `00c28af5`, `5166b2ef`):**

- **In-language expression emitter (`apps/common/xanadu/vagent/stdlib/expr_emitter.vagent` +
  `apps/common/xanadu/vagent/inlang_emitter.cpp`):** `runInlangEmitter` now drives
  `std:compiler:expr_emitter` directly over R1 AST cells.
  - **Wave 0 (`87b7e0a4`):** deferred comparisons lower as goal checks (yielding the right operand
    on success or backtracking on failure), `if` expressions wrap in `Choice`/`ChoiceDepth`/`Cut`,
    and `not(cmp)` lowers cleanly alongside comparison goal checks.
  - **Wave 1 (`840b17ba`):** full `s ? body` scan substrate (`ScanPush`/`ScanPop`/`ChoiceDepth`/
    `Cut`) plus all 9 scan builtins (`tab`, `move`, `match`, `many`, `upto`, `any`, `find`, `pos`,
    `subject`).
  - **Wave 2 (`6290a43a`):** wired Stage 6's `+d.values` type-annotation channel into
    `expr_emitter.vagent` and `runInlangEmitter` for type-directed `index` (`Map` → `#MAP_GET`,
    `Str` → `StrSlice`, `List`/`Tuple` → `#RANK_AT`/`#RANK_SLICE`), `boolGate`, `result_type`,
    `pure`, and `closed`; added lowering for aggregates (`list`, `tuple`, `map`, `record`), `match`,
    `while`, `assign`, `run`, and `cells"..."`.
  - **Wave 4 (`5166b2ef`) & Wave 5 cleanup:** `expr_emitter.vagent` emits boolean literals as native
    `ValueKind::Bool` cells (`EmitsBoolLiteralAsNativeBool`), and with both `lineage.cpp`
    (`b694ce93`) and `p16.cpp` (Wave 5) scoping relocation harvesting to the agent subgraph,
    `inlang_emitter.cpp` simplifies its RAII guard to `ScopedEmitterCursorCleanup` (unconditional
    transient `d.cursors` disposal without arena-wide `markedRelocationSlots` stripping).
  - **Rewrite as plain defs:** `expr_emitter.vagent` was an agent whose defs passed their results
    through agent variables, which the emitter itself had no code for. It is now one def per node
    kind, written backwards from what follows: `lower(n, cx, env, f, out, k)` gives the entry of the
    code that puts `n`'s value in `out` and goes on to `k`, with `f` as the place a failure goes. It
    makes instructions with `std:opcode` (`mint`, `input`, `output`, `next`, `cell`, `held`,
    `empty`, `dim`, `float_of`), qualified functions of the host. A condition that only reads
    branches directly and opens no alternative. `compileInlangProgram` compiles every def of a `programCells` tree, its
    calls between defs included, and `installInlangStage` puts what came of it in the place of the
    stage C++ compiled. The emitter compiled by itself compiles itself to the same code
    (`tests/xuzz/vagent_inlang_program_test.cpp`).
  - **Whole modules:** `stdlib/program.vagent` makes the declaration table, the agents and a symbol
    for each global name and def, and `compileInlangModule` (`inlang_program.hpp`) gives the
    `LoweredImage` that `lowerProgram` gives for the same source. Capacities, skills, behaviors and
    contracts are refused by name. The heads leave the ranks of the agent that compiled
    them (`MetaRuntime::giveToModule`), since those links would join modules that have nothing to do
    with each other and put the registration order in their ids.
  - **Expressions:** the stages take what the C++ compiler takes in a def. `static` is lowered as
    its operand, so one that fails does so when the def runs, where C++ refuses it. `for` copies a list into a term and goes
    along it with `Link`'s read form, which validation admits beside the write. A `cells"…"` value is
    a list like any other, and `##` is looked up when the code runs, so such a module can be stored.
  - **Code literals, `run`, `splice` and templates:** `StagedDriver::readCode` reads the text of each
    literal with `parse_code` of `exprparse.vagent` and hangs its tree under the literal, with places
    such as `8:10+1:5`. `stdlib/expand.vagent` then copies each def that has code in it, with every
    splice, every `run` of code known before the program runs and every call of a template put in
    place. A name in a literal is that of the place the literal is written in: a binder that could
    get in its way is renamed `x$1`, which `compileInlangProgram` takes out of messages. C++ resolves
    such a name where the code is spliced, so the two differ there. What is left of a template is a
    `decl.template` and makes no code. A literal that is still a value becomes a head of its own
    beside its def's; it reads the names around it from their cells when it runs, as C++'s does, so
    it sees what they hold then. `readAfterCalls` keeps those cells over a recursive call.
  - **Variables, handlers and actions:** `declare_program` runs before the code is checked. It gives
    every variable its cell and every handler its parameters, and hangs the names around an agent's
    bodies on its table of defs; the checker has each name of a variable refer to the cell. A
    starting value that code makes goes to the def `$start_fields`, as in C++. A body that acts, or
    calls a def that does, is a rank of steps on `+d.step`, which only the executor takes. `stdlib/steps.vagent` cuts such a body: `find_acting` marks the defs, and
    `split_body` makes the steps and hands the code between them back as trees with a head cell each,
    for the emitter. The pieces share each `let` through a cell. An `if` or a `match` that acts is
    decided once, before its branches, by a number in a cell that the guard of each step tests. The
    stage loads only for a program with an action. An action inside a `while` or `for` is refused,
    as in C++. The compiled bodies do the same but are cut at other places, so the number of pieces
    differs from C++'s. A plan takes one step a turn, so one whose `if` acts may end a turn or two
    later.
  - **Goals, plans, beliefs and questions:** `declare_program` lists each body of code that is no
    def: the conditions of a goal, the test and the rest of a handler, a plan or an arm of one, an
    answer, and the terms of what an agent believes. Each has a `place` record (`condition`,
    `handler`, `plan`, `answer`, `fact`, `pattern`) that the checker goes by, such as for who may
    wait. A parameter may have several names, those of the goal and of the plan's pattern, and a
    literal in a pattern becomes a test before the plan's `where`. `make_term` of `steps.vagent`
    makes the cells of a belief, with Vlog variables in a pattern; the same code makes what a step
    believes, tells or asks. A plan's body without arms fails one statement at a time
    (`stepwise`), as in C++. A body outside of any agent sees no variable, def or goal of one. The
    host asserts what an agent believes from the start, and only the handlers written before such a
    belief hear of it, as in C++. VAgent takes some programs that C++ refuses: one that forgets a
    belief it worked out, one that reads a plan's `let` in an `else` or the test of an `await`, one
    that reads a field of an event that holds a record, and code literals in plans and goals.
  - **Lazy values and functions:** the checker gives every def a level once it is asked for: 0
    changes nothing, and above that it changes a variable, makes cells or calls what is not known.
    `lazy`, conditions, answers and starting values go by it, in C++'s words. A lazy value and a
    def's name become a `CreateClosure` whose frame is the host's to make, since it has the cells of
    every def that its code reaches: the emitter leaves a note for each (`lazy`, `def`), and
    `late_code.cpp` finishes them for both compilers once all code is there. A function is refused
    in a field or an event, and after an action of the body that holds it. A tuple or a record can
    be neither given to nor taken from a function that is called through a value, and a lazy value
    cannot be made inside a loop: the VM has no frame for either, in C++ too.
  - **Calls of other modules:** `InlangImports` (`inlang_imports.cpp`) looks up what a program
    imports with the C++ compiler's own `ImportResolver` and `importTarget`. An imported record,
    event, goal, predicate or question goes among the program's declarations. For any other name the
    stages get a description: the types, and for each number of arguments how the call is made and
    which arguments are Bools, functions or may stay lazy. What the emitter cannot know it leaves in
    notes again (`link`, `import`, `list`), which become the module's link sites. The checker,
    and not the host, refuses a call that does not fit. A cell path in such a program follows the
    links of a view as well. `StagedDriver::compileModule` takes the resolver too.
  - **Defs outside an agent:** `place_defs` of `program.vagent` moves them to the end of the
    program's one agent, or makes the agent `$defs` of a program without one. Their bodies see only
    each other. Two agents that share such a def are refused, as in C++.
  - **Bootstrap subset:** the seven modules this route runs use only what `subset.hpp` lists, and the
    C++ compiler refuses the rest in its subset mode (`FrontendLimits::subset`,
    `vagent check --subset`).
  - **Full self-compile — PASSED:** `tests/xuzz/vagent_self_compile_test.cpp` compiles the seven
    modules with C++ (stage 1), with stage 1 (stage 2) and with stage 2 (stage 3). Stages 2 and 3
    have equal module ids. `StagedDriver::storeModule` and `addStored` take a stage from one context
    to the next through a store, and `compileModule` compiles with whatever stages are loaded. A
    published stage is never compiled again by C++: `ensureStage` returns an error when it cannot
    run.
  - **One parser, one route:** `parse_piece` of `stdlib/exprparse.vagent` reads declarations as well
    as expressions, and `StagedDriver::programCells` hangs what it gives under the declaration
    around it. The older route through text records is deleted: the stages
    `parser`, `resolve`, the first `expand`, `emitter`, `decls`, `fragment`, `stream_checker`,
    `compiler` and `coordinator`, the C++ that read their output (`manifest`, `expr`, `materialize`), and
    `ast_bridge` with the unbuilt `apps/vagent-runtime`. What this document says of them is history.
  - **Full lexing, and places:** `next_token` of `stdlib/lexer.vagent` gives every token of
    `lexer.cpp`, block comments, dimensions, prefixed strings and numeric separators among them, and
    refuses what it refuses in the same words. `exprparse.vagent` decodes every string escape. Each
    node of the tree has its place, and the errors of the lexer, the parser, the checker, the
    emitter and `program.vagent` say `line:column`. The parser does not read a dimension yet, and
    says so.
- **Self-Application Equivalence Gate & P16 Genesis Rehydration — PASSED (`00c28af5`):**
  - `tests/xuzz/vagent_emitter_test.cpp` passes `BootWriterAndLinkerSelfApplicationEquivalence`
    (verifying graph isomorphism and execution equivalence against Stage 4's C++-minted
    `boot:writer`/`boot:linker`), `ScalarFragmentCorpusEquivalenceAndP16Survival` (scalar corpus
    parity + P16 checkpoint + `runGenesis` survival), and
    `CheckerAndEmitterPreserveUnrelatedRelocationMarkers`.
  - `apps/common/xanadu/vagent/genesis.cpp`: before `(b½)` re-verification (`collectCoveredOps`/
    `validate`/`verifyClosed`, `:637-653`), `runGenesis` invokes `rebindDimRecords` (`:383-405`) and
    `rehydrateOpHandleRefs` (`:407-433`, which rehydrates P16-promoted `OpHandle` ordinary
    ref-record slots back to `Int64` while skipping `+d.name`-bearing records at `:424`). Ephemeral
    sentinel rebinding (`role == "sentinel"` for `$none`/`$empty_list`) lives in `rebindRefs`
    (`:457-464`) during phase `(e)` (`:813`), ensuring runtime-compiled `d.kind-registered` heads
    survive P16 checkpoint/resume cycles.

______________________________________________________________________

### Stage 6: Checker-in-Language (Wave 3 — `apps/common/xanadu/vagent/stdlib/checker.vagent`)

**Goal:** Implement the static checker in VAgent over R1 AST cells
(`design/vagent-metacircular-compiler.md` §3.3, §4 D1 Stage 6), reproducing
`apps/common/xanadu/vagent/checker.cpp`'s typing, purity, closure, and reserved-name invariants so
untyped R1 ASTs are validated and annotated entirely in-language before Stage 5 emits them.

1. **In-Language Checker Passes (Recursive over `+d.grab` / `+d.step` R1 Tree):**
   - **Pass 1 (Symbol & Parameter Scope Resolution):**
     - Reject reserved parameter names (`"result"`, `"produced"`, `"pure"`, `"closed"`, `"arity"` —
       `P2`).
     - Reject unimported reserved `std:meta` identifiers (`reify`, `validate`, `register`,
       `register_all`, `registration`, `dim_named`, `as_body`, `head_of`, `var_of`, `make_cell`,
       `join_batch`, `build_fragment`, `compile_fragment`).
     - Resolve local `let` bindings, parameter bindings, and owner fields.
   - **Pass 2 (Bidirectional Type Inference & Per-Node Annotation):**
     - Mint a fresh type-name cell (`"Int"`, `"Float"`, `"Str"`, `"Cell"`, `"()"`, `"List<...>"`,
       `"Code<...>"`) on each R1 AST node's `+d.values` link (`ZIGZAG-8`).
     - Enforce condition-position rules (`where`, `holds when`, `succeed when`, `drop when` test
       success, never a value).
   - **Pass 3 (`pure`, `closed`, `arity`, and Capture Synthesis):**
     - Compute `pure` (`0` if `>SET`, mutating `cells"..."`, or impure callee appears; `1`
       otherwise).
     - Compute `closed` (`1` if no free outer variables; if captures exist, synthesize `cap$N` using
       `int_to_str` and `+d.clone` capture slots).

**Exit Gate:** Run the in-language Stage 6 + Stage 5 pipeline on positive and negative test cases
from `tests/xuzz/vagent_checker_test.cpp`, confirming identical accept/refuse decisions and
identical descriptor metadata (`pure`, `closed`, `arity`, `result`) to C++ `checker.cpp`.

**Stage 6 — LANDED (`7ef04b97`, `00c28af5`, `c90fe13d`, `5166b2ef`):**

- `apps/common/xanadu/vagent/stdlib/checker.vagent` (`check_r1`) and
  `apps/common/xanadu/vagent/inlang_checker.cpp` (`runInlangChecker`) implement all three R1 AST
  checker passes in-language. The flat stream pass (`check_stream`/`run_stage`) shared the module
  and is `std:compiler:stream_checker` now:
  - **Pass 1:** symbol/parameter scope resolution enforcing `P2` reserved parameter names and all 29
    reserved `std:meta` identifiers (`5f9b3a25`).
  - **Pass 2:** bidirectional type inference minting fresh `+d.values` type-name cells across every
    R1 AST node (scalars, optionals/coalesce/unwrap/safe-nav, blocks/`let` promotion, `if`/`while`/
    `match`, aggregates, builtins/scan/meta/ZigZag) plus condition-position validation; Wave 4
    (`5166b2ef`) adds recursive nested `[T]` bracket-type normalization, `safenav` method-call
    lifting without double-wrapping, and callee/pattern node annotations.
  - **Pass 3:** `pure`, `closed`, and `arity` computation plus `cap$N` capture synthesis for free
    outer variables.
- Preserves unrelated relocation markers (`00c28af5`, simplified to `ScopedCheckerCleanup` in Wave 5
  with symbol parking + unconditional transient `d.cursors` disposal once `lineage.cpp` `b694ce93`
  and `p16.cpp` scoped relocation harvesting), keeps `WorkerContext`'s `HostOpHandler` intact across
  invocations, and guards post-P16 `std:compiler:checker` reuse with `isLiveCheckerHead`
  (`apps/common/xanadu/vagent/inlang_checker.cpp`, `c90fe13d`), unlinking and re-lowering any
  promoted checker module whose entry opcodes are not registered in the active VM's `opcodeMap_`.
- **Exit Gate — PASSED:** verified by `tests/xuzz/vagent_inlang_checker_test.cpp` (16 tests
  including `FullMultiNodeAnnotationWalkIsExhaustive`,
  `PreservesWorkerContextHostOpHandlerAndCoexistsWithStreamPass`,
  `RecursiveNestedBracketTypeNormalization`, `SafeNavMethodCallsLiftWithoutDoubleWrapping`, and
  `CalleeAndPatternNodesCarryTypeAnnotations`).

______________________________________________________________________

### Stage 7: Lexer/Parser-in-Language & Metacircular Quine (`stdlib/parser.vagent`)

**Goal:** Complete the self-hosting loop by implementing the VAgent lexer and
Pratt/recursive-descent parser in VAgent using `P12`'s string/byte primitives and passing the
**metacircular quine fixpoint test** (`design/vagent-metacircular-compiler.md` §3.3, §4 D1 Stage 7).

1. **In-Language Lexer & Parser (`parser.vagent`):**
   - Define pure VAgent character-classification helpers (`is_space`, `is_digit`, `is_alpha`) over
     `byte_at(s, idx)` (`ERGO-7`, leveraging `P12` without adding redundant C++ opcodes per
     `GEMINI.md`).
   - Tokenize VAgent source strings using `str_len`, `byte_at`, `str_slice`, and `str_to_int`.
   - Construct 2-degree R1 AST cells (`+d.grab` first child, `+d.step` sibling chain, `+d.name`
     token text) and pass the root R1 AST cell to Stage 6 (`checker.vagent`) → Stage 5
     (`emitter.vagent`) → `register_all`.
   - **Arena Discipline (`D6`):** Because R1 AST cells and intermediate builder cells are arena
     allocations that `compact()` does not reclaim until the next checkpoint `promote()`
     reachability sweep (`design/vagent-metacircular-compiler.md:625-629`), size the compile turn's
     `maxCells` grant explicitly for self-compilation (~40–60 cells per AST + emitted op).
1. **Terminal Gate — The Metacircular Quine Fixpoint Test
   (`tests/xuzz/vagent_metacircular_quine_test.cpp`):**
   - Let $S_{\text{comp}}$ be the VAgent source of the Stage 7 + Stage 6 + Stage 5 compiler
     pipeline.
   - **Step 1 (Bootstrap Compile):** Compile $S_{\text{comp}}$ via the C++ Stage 3 pipeline to
     produce compiler image $I_1$ (a rank of registered heads on `d.code` and `d.kind-registered`).
   - **Step 2 (Self-Compile 1):** Run $I_1$ on the source cell holding $S_{\text{comp}}$ to produce
     and `register_all` a second compiler image $I_2$ in the arena (draining at turn commit).
   - **Step 3 (Self-Compile 2):** In the next turn, run $I_2$ on $S_{\text{comp}}$ to produce $I_3$.
   - **Fixpoint Assertion:** Verify that $I_2$ and $I_3$ are **graph-isomorphic modulo serial-keyed
     labels** (`design/vagent-metacircular-compiler.md:515-518`: identical op counts, identical
     `OpcodeKind` sequences on `+d.recipe`, identical wing topologies, identical descriptor records,
     and identical `+d.refs` relocation chains modulo base cell offsets and serial suffixes) and
     that every head in $I_2$ and $I_3$ reports `registration(h) == "committed"`.

**Stage 7 — LANDED (`ec76a18f`, `c90fe13d`, `5fe96d4e`):**

- **In-language R1 frontend (`apps/common/xanadu/vagent/stdlib/lexer.vagent`, `parser.vagent`,
  `exprparse.vagent`, `staged_driver.{hpp,cpp}` — `ec76a18f`, `5fe96d4e`):** closed all R1
  declaration-skeleton and expression-tree fidelity gaps against the C++ frontend; Wave 4
  (`5fe96d4e`) parameterized Stage 7's per-call VM cycle budget, added full-module
  `StagedDriver::programCells` (assembling full R1 `program` trees across declarations and
  expressions), and closed duration-literal and `effect`/`preempts` clause parity.
  - `tests/xuzz/vagent_inlang_frontend_test.cpp` passes
    `StagedDriverDeclSkeletonMatchesCppAcrossAllCompilerModules` (exact R1 declaration-skeleton
    parity across all 13 compiler modules: `ast`, `expand`, `resolve`, `checker`, `lexer`, `parser`,
    `fragment`, `decls`, `emitter`, `expr_emitter`, `exprparse`, `compiler`, `coordinator`) and
    `StagedDriverExprCellsFullGrammarParityAndUnmarshalRoundTrip` (full 57-expression grammar parity
    and `unmarshalR1ToAst` round-trip equivalence).
- **Terminal Quine Fixpoint Gate — PASSED (`tests/xuzz/vagent_metacircular_quine_test.cpp`,
  `c90fe13d`):** drives the Stage 7 + Stage 6 + Stage 5 in-language pipeline (`StagedDriver` →
  `runInlangChecker` → `runInlangEmitter` → `registerAll`) and verifies structural graph isomorphism
  and `registration(h) == "committed"` across self-compile generations ($I_1 \to I_2 \to I_3$):
  - `TwoGenerationMetacircularFixpointIsomorphic` and `BooleanLogicQuineFixpointIsomorphic` verify
    two-generation fixpoint convergence on pure arithmetic and boolean-logic self-compile kernels.
  - `FullStage7ToStage5MetacircularQuineFixpoint` drives 14 live compiler `def`s through the full
    Stage 7 → Stage 6 → Stage 5 pipeline under explicit `D6` `maxCells` arena discipline, asserting
    full wing-topology, `+d.recipe`, `+d.refs`, and descriptor graph isomorphism ($I_2 \cong I_3$).
  - `MetacircularQuineSurvivesP16TurnBoundary` confirms that registered metacircular heads and
    subsequent self-compilation survive a P16 `promote()` + `genesis()` turn boundary (exercising
    `isLiveCheckerHead` post-P16 `std:compiler:checker` re-lowering).

______________________________________________________________________

## 4. Careful Merge Execution Protocol Across Active Branches

To merge this implementation with `origin/worktree-bridge-cse_01JyeD4AMjEywzundTw7BvJ7`,
`origin/design/vagent-epistemic-arbitration`, `feat/promote-followups`, and `feature/vql-completion`
without breaking any branch's test suite:

1. **Step M1 — Land Stage 0 (`P9`–`P11`) on `main` First:**
   - Commit the `OpcodeKind` Band A / Band B split (`isContentDecodableOpcode`, `kLastOpcodeKind`)
     and `VortexCore::rawWingSlotsOf` on `main`.
1. **Step M2 — Rebase `feature/vql-completion` onto Stage 0:**
   - Place the 21 pure/data VQL opcodes into Band A (before `kLastContentDecodableOpcode`) and the 8
     control/frame/mutation-group VQL opcodes (`InvokeFrame`, `ReturnFrame`, `ScopedChoice`,
     `PushGuard`, `PopGuard`, `BeginMutationGroup`, `EndMutationGroup`) into Band B (`ARCHITECT-4`).
     `vortex_vm.cpp` already gates on `isContentDecodableOpcode`/`isRegistrableOpcode`, and
     `meta.cpp`'s `linkedCeiling` now mints `kLastOpcodeKind` (covering `ScanSubject`) — scan- and
     VQL-band-B op cells are visible to `isOpCell`/`validate`/`registerCode`. With that in place,
     all VQL tests and all VAgent metaprogramming tests pass together immediately.
1. **Step M3 — Converge `bridge-cse` & `epistemic-arbitration` onto `main` + Stage 2:**
   - Place `OpcodeKind::Point`, `Exp`, `Ln`, `Sqrt` in Band A and `OpcodeKind::ScopedEvaluate` in
     Band B.
   - Wire `VortexVM::scopedDepth()` to `scopedFrames_.size()` so `MetaRuntime::registerCode`
     automatically defers registration inside `ScopedEvaluate` frames.
   - Port `epistemic-arbitration`'s `epistemic_translator.cpp` (T1a–T1c), `native/`, `cluster/`, and
     `tui/` onto `main`'s `apps/common/xanadu/vagent/` headers, retiring `vagent/runtime/`'s
     duplicate compiler and `ast_bridge.{hpp,cpp}`.
   - Extend T1 live-upgrade (`epistemic_translator.cpp`) to invoke `genesis.cpp`'s `(b½)` and `(e)`
     rehydration sweep over `d.kind-registered` so runtime-compiled metacircular heads survive live
     agent upgrades alongside `d.code` and `d.patch`.
1. **Step M4 — Regenerate Sample Fixtures if `CompactOpNode` or System Stores Change:**
   - None of `P1`–`P14` alter `sizeof(CompactOpNode)` (64 bytes, `compact_op.hpp`). If any branch
     merge alters `system://` store layouts, run `./tools/create-sample-xanadocs.sh` and
     `./tools/create-floating-image-sample.sh` per `AGENTS.md`.

______________________________________________________________________

## 5. Proposal Register (`P1`–`P14`)

Every change to existing C++23 code is registered and priced below:

| ID      | Target Files (`file:line`)                                                                                                                                                                          | Summary of Change                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                            | Cost (Bytes / Links / Cycles) & Refused Alternative                                                                                                                                                                                                     |
| ------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| **P1**  | `apps/common/xanadu/vagent/meta.cpp:94, 102-158, 490-623`; `design/vagent-metaprogramming.md:535-557`                                                                                               | Two-hop target resolution in `validate` (`Jump`/`Call`/`Choice` slot 0, `Branch` slot 1, `RunCall` slot 2 `failOp`, `RunResume` slot 1 `failOp`); admit bound-output `New` under `runReachable`; 3/4/6-in `Linked` in `kArity`; refuse contract/param-pipeline op graphs; delete `d.validate` cell mints.                                                                                                                                                                                                                                                                                    | **Saves** $O(N_{\text{ops}})$ cell + link mints per `validate` call (now 0 mints, read-only). Refused: 1-hop `inputsOf` (misreads emitted code).                                                                                                        |
| **P2**  | `apps/common/xanadu/vortex/vortex_vm.cpp:1119-1134`; `apps/common/xanadu/vagent/checker.cpp`                                                                                                        | Reserve `"result"`, `"produced"`, `"pure"`, `"closed"`, `"arity"` as parameter names in `checker.cpp`; make `RunResume` stop at first match on `d.vars`.                                                                                                                                                                                                                                                                                                                                                                                                                                     | 0 bytes, fewer rank hops in `RunResume`. Refused: separate dimension per descriptor channel (adds 5 dims).                                                                                                                                              |
| **P3**  | `apps/common/xanadu/vagent/meta.cpp:490-623, 1428-1715, 2156-2175, 2700-2823`                                                                                                                       | Bill `core_.arena().consumeWork()` per visited cell in `validate`, `verifyClosed`, `programCells` (cached per incarnation), and `reify`; plumb `MetaRuntimeLimits`.                                                                                                                                                                                                                                                                                                                                                                                                                          | 1 integer add/cmp per visited cell; `programCells` drops from $O(E_{\text{image}})$ per call to $O(1)$ amortized.                                                                                                                                       |
| **P4**  | `apps/common/xanadu/vagent/meta.hpp:72-85, 684`, `meta.cpp`, `checker.cpp:966-1025, 1138-1264`                                                                                                      | Add `register` (`registerCode`), `register_all` (`registerAll`), `registration`, `dim_named`, `as_body`, `head_of`, `var_of`, `make_cell`; trailed `d.pending-reg` rank; non-reentrant two-pass drain at `marks == 0`; `d.kind-registered` + `d.code` commit; `fault:<label>` tombstones.                                                                                                                                                                                                                                                                                                    | 1 link on `d.kind-registered` + 1 link on `d.code` per committed head; 0 untrailed mutations under live marks. Refused: mutating `opcodeMap_` under marks.                                                                                              |
| **P5**  | `apps/common/xanadu/vagent/lineage.hpp` (`kMetaDimensionNames`), `meta.cpp` (`reify`)                                                                                                               | Extend `kMetaDimensionNames` — **landed at 17 entries** (12 originals + `"d.lineage"`, `"d.kind-registered"`, `"d.pending-reg"`, `"d.ast.kinds"`, `"d.marshal"`); splice `newHead` negward of `sourceHead` on `d.lineage` in `reify`. Do not regress to the 16-entry literal — `d.marshal` is filed because `marshalTermExpr` mints it lazily.                                                                                                                                                                                                                                               | 4→5 dim cells per manifold beyond the original 12 (already paid); 1 native 2-degree link per `reify` (0 carrier cells, 0 P16 overhead). Refused: fan-in link or `Int64` carrier cell.                                                                   |
| **P6**  | `apps/common/xanadu/vagent/genesis.cpp:257-261, 590-610`, `p16.cpp:155-184`, `vortex/or_parallel.cpp:351-359`                                                                                       | Replay `d.kind-registered` and `installedCopies` in `runGenesis` `(e)` with union seen-set and `$replay_failures` eviction cap; include `d.kind-registered` in `p16.cpp`; memoize persistent op vector for `bindProgramOpcodes`.                                                                                                                                                                                                                                                                                                                                                             | $O(N_{\text{registered}})$ once at genesis/checkpoint; $O(N_{\text{ops}})$ flat vector bind per OR-parallel worker spark.                                                                                                                               |
| **P7**  | `apps/common/xanadu/vagent/bootstrap.hpp/.cpp`, `r1_ast.hpp/.cpp`, `meta.cpp`                                                                                                                       | Image-side `boot:writer` (4-in `Value` + `Return`) and `boot:linker` (4-in `Link` + `Return`) pair + 2-degree-safe `join_batch` + R2 `build_fragment` + R1 AST marshaler.                                                                                                                                                                                                                                                                                                                                                                                                                    | 2 small fragments (~14 cells each) per image; `join_batch` + `build_fragment` cut $K$-op fragment assembly to 2 host steps.                                                                                                                             |
| **P8**  | `apps/common/xanadu/vagent/meta.cpp:2174-2196` (`learnGate`), `:2504-2520` (`learnCopies`)                                                                                                          | **Landed (`learnGate`) / Audited deferral (`learnCopies`):** `learnGate` now runs `validate(head, {.runReachable = false, .expectPure = pureRequired})` after `headShape`, `installed`, and `learnable` (`LearnGateValidatesOpGraphAndPurity`), closing malformed-graph and forged-pure smuggling while admitting minimal non-`Return` store fixtures and `§6.6` `fail-until-resume` heads. `learnCopies` intentionally does not call `registerCode(*installed)` (would duplicate `d.code`, leak across `undoPatch` at `:2904-2918`, and queue `d.pending-reg` under marks at `:3529-3546`). | 1 read-only `validate` pass per `learn_*` call (`P1` zero-mint). Refused: calling `registerCode(*installed)` inside `learnCopies` (breaks two-twin `d.code` / `unlearn` / under-mark contracts).                                                        |
| **P9**  | `apps/common/xanadu/vortex/vortex_vm.hpp` (band markers), `vortex_vm.cpp` (`getOpcodeKind`, `registerProgramOps`), `meta.cpp` (`linkedCeiling`, `kArity`, `validate`)                               | Partition `OpcodeKind` into Band A (`isContentDecodableOpcode` ≤ `FieldSet`) and Band B (`isRegistrableOpcode` ≤ `kLastOpcodeKind = ScanSubject`) — **landed**; `VortexVM::scopedDepth()` — **landed** (returns `0` on `main`). **landed:** `meta.cpp`'s `linkedCeiling` mints `kLastOpcodeKind` and `Scan*` rows/arms sit in `kArity`/`kImpure`/`validate`/`collectCoveredOps` (`ValidateAdmitsScanOps`).                                                                                                                                                                                   | 0 bytes, 0 extra cycles for the predicates; the ceiling raise is one literal. Prevents silent content-decode privilege escalation when merging `bridge-cse`, `epistemic-arbitration`, and `vql-completion`; without it, `Scan*` ops stay unregistrable. |
| **P10** | `apps/common/xanadu/vagent/meta.cpp:2129-2143`, `p16.cpp:108`                                                                                                                                       | Unify `MetaRuntime::imageRef` across per-agent `LineageStore` (`cell <= imageExtent`) and P17 `SharedProgramManifold` (`arena().base() != nullptr && !isEphemeral(cell)`); retire `ast_bridge`.                                                                                                                                                                                                                                                                                                                                                                                              | 1 pointer + bit check in `imageRef`. Enables clean merge of P17 shared base manifold with V10 `MetaRuntime`.                                                                                                                                            |
| **P11** | `apps/common/xanadu/vortex/vortex_core.hpp/.cpp`                                                                                                                                                    | **Landed:** `VortexCore::rawWingSlotsOf(CellRef opcode, bool rightWing) const` (`vortex_core.hpp:308`) — ported from `origin/design/vagent-epistemic-arbitration`.                                                                                                                                                                                                                                                                                                                                                                                                                           | ~25 LoC helper in `vortex_core.cpp`, 0 bytes overhead. Eliminates duplicate wing-slot walkers between `validate` and `ScopedEvaluate`.                                                                                                                  |
| **P12** | `apps/common/xanadu/vortex/vortex_vm.hpp/.cpp`, `vortex_stdlib.cpp`, `vagent/checker.cpp`, `vagent/compiler.cpp`                                                                                    | **Landed:** five Band A scalar opcodes (`StrLen`, `ByteAt` returning `Opt<Int>`, `StrSlice`, `IntToStr`, `StrToInt` returning `Opt<Int>`) — enum, `kArity`, VM arms (`vortex_vm.cpp:1964-2068`), checker signatures, compiler lowering all exist. Remaining: none beyond merge hygiene.                                                                                                                                                                                                                                                                                                      | 5 Band A enum values, ~75 LoC in `vortex_vm.cpp` (paid). Refused: `-1` sentinel in `byte_at` or exploding strings into 1 cell per char ($64\times$ memory cost).                                                                                        |
| **P13** | `apps/common/xanadu/vagent/compiler.cpp`, `decls.cpp` (`isHostVerb` `:283`, `hostVerbOf` `:415`, `mintHostStep` `:575`, `emitSpine` `:1217`), `executor.cpp` (`runHostStep`), `prelude/meta.vagent` | Stage 1 lowering and `VagentExecutor::runHostStep`'s `meta:*` dispatch (`executor.cpp:841` ff.) for all `std:meta` verbs + post-commit `drainPendingRegisters()` — **landed for clause bodies**; residual is member-`def`/`answer` spine support (`decls.cpp:1869-1904` scalar path).                                                                                                                                                                                                                                                                                                        | 1 host-step dispatch table on `MetaRuntime`; keeps `VortexVM` 100% independent of `vagent` and isolates `executor.cpp` to Track C.                                                                                                                      |
| **P14** | `apps/common/xanadu/vagent/host_compile.hpp/.cpp`, `adapter.cpp`                                                                                                                                    | **Landed:** `host_compile.{hpp,cpp}` exists and `compile_fragment` dispatches through `hostCompileFragment` (`executor.cpp:1202-1207`), registering via `MetaRuntime::registerCode`.                                                                                                                                                                                                                                                                                                                                                                                                         | ~120 LoC in `host_compile.cpp`; bills `consumeWork()` per source byte and emitted cell; drop-in compatible with Stages 5–7.                                                                                                                             |
