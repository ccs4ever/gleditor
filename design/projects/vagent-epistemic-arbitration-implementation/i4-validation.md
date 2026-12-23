# I4 validation

Slices land in the order of [i4-d2-design.md](i4-d2-design.md) section 9.5. Each slice records what
changed, the C++ vs. Vortex justification, file-growth audit, measurements, tests, deviations and
suite results.

## I4-1a: `vagent-policy-3`, domain policy record, and I4 settings

Source baseline: `48cdd7b0` on `design/vagent-epistemic-arbitration`. Authority: `I4-D2` revision 2
([i4-d2-design.md](i4-d2-design.md)) sections 2.1 to 2.3, 3.1, 9.3, and 9.5 (`I4-1a` row). Paths are
relative to `apps/common/xanadu/` unless they start with `tests/`, `tools/`, or `design/`.

### What changed

- **Encoding tag and canonical policy (`vagent/runtime/epistemic_policy.{hpp,cpp}`).**
  - `kPolicyEncoding` bumped from `"vagent-policy-2"` to `"vagent-policy-3"`; `canonicalPolicy()`
    prefixes `"vagent-policy-3\0"` and encodes every resolved field in fixed order using exact
    double bit patterns.
  - Closed 35-key table (`kKeys` in `epistemic_policy.cpp`) covering every P19 §§3.1–3.4 and 6.3
    key:
    - `score_tolerance` (default `1e-9`, A14 log-odds `s`-space, finite `>= 0`); `decay` absent
      (`std::nullopt`, $\lambda = 0$); `alignment` (default `0ms`, `[0, 1e12]` ms);
    - `risk` (`"mean"` default or `"lcb"`; `"lcb"` paired with `"online_sgd"` refused); `c` (`1.0`
      default when `"lcb"`, `[0, 1e6]` per A16, statically refused when `risk == "mean"`);
    - `epsilon_w` (default `1e-6`, `[1e-300, 0.5)` per A16), `epsilon_floor` (default `1e-3`,
      `(0, 1]`), `feedback_horizon` (default `max_age`, `(0, 1e12]` ms), `alternative_set` (default
      `"open"`, or `"functional_exhaustive"`);
    - `frame`, `units`, and `features` elements validated as non-empty ASCII identifiers
      (`0x21..0x7E`);
    - all nine `SgdOnly` keys (`eta0`, `lambda_reg` in `(0, 1e6]` with cross-field stability
      `eta0 * lambda_reg <= 1.0`, `weight_clip` in `(0, 1e3]`, `feature_clip` in `(0, 1e3]` default
      `10.0`, `warmup_labels`, `abstain_min_labels`, `abstain_margin`, `features` `TextList` of 0–16
      distinct identifiers, `feature_floor`) statically refused under `beta_reputation`, and
      `model: "online_sgd"` statically refused until `I5-4` while still executing `validateSgd()`
      for static checks.
- **List literal parsing for `features: [...]` (`vagent/runtime/ast.hpp`, `parser.cpp`).**
  - `PolicyArg` gains `isList` and `listValues` so `parsePredicate` parses `[...]` string lists in
    `arbitrated by` clauses (refusing negated lists at parse time and non-string elements in
    `epistemic_policy.cpp`).
- **Extended domain policy master and translation (`vagent/runtime/epistemic_abi_policy.hpp`,
  `compiler.cpp`, `epistemic_translate.cpp`, `epistemic_translate_registry.cpp`,
  `tools/check-translator-coverage.py`).**
  - New `epistemic_abi_policy.hpp` defines `kEpistemicPolicyRecordName` (`"EpistemicPolicy"`) and
    `kPolicy*` field constants shared across the compiler, translator, and registry.
  - `Gen::mintPolicyMaster` retains `"encoding"` (`"vagent-policy-3"`), `"signature"`, `"hash"`, and
    all typed `decodePolicy` fields, and adds `"domain"` (predicate name), `"group_epoch"` (`0`),
    and `"groups"` (`[]`) with distinct value cells (spec 2.1-12, 2.1-13).
  - `decodePolicy` decodes all new fields and validates `c` presence against `risk`;
    `checkPredicateKeys` refuses `"vagent-policy-2"` (and any non-`"vagent-policy-3"` tag) via
    `TransferCode::PolicyEncodingChanged` across both resume pre-flight and upgrade, and refuses
    missing/empty `domain`, negative/missing `group_epoch`, or non-list `groups` via
    `TransferCode::StateInconsistent`.
  - `epistemic_translate_registry.cpp` replaces `predicate.policy_master` with
    `domain_policy_record` (`Derived`/`Derived`, `since = 2`), `dependence_group_epoch`
    (`Carried`/`Carried`, `since = 2`), and `dependence_groups` (`Carried`/`Carried`, `since = 2`).
  - `tools/check-translator-coverage.py` adds `"kPolicy"` to `FIELD_PREFIXES`.
- **Fourteen I4 gate, ledger, and token settings (`vagent/runtime/epistemic_limits.hpp`,
  `system_docs.{hpp,cpp}`, `agent_executor.cpp`).**
  - Added `gate_half_life`, `gate_suspect_fraction`, `gate_suspect_min_events`,
    `gate_fault_fraction`, `gate_fault_min_events`, `gate_slow_half_life`, `gate_slow_fraction`,
    `gate_slow_min_events`, `ledger_cap`, `ledger_global_cap`, `token_cap`, `token_retention_turns`,
    `verify_pending_life_turns`, and `verify_retransmit_bound_turns` to `defaultSettingSpecs()`,
    `EpistemicLimits`, `AgentSettings::fromModel`, and `EpistemicLimits::validate()` (including
    `token_retention_turns >= verify_pending_life_turns + verify_retransmit_bound_turns`).
- **Tests and fuzzer.**
  - Added exhaustive tests in `tests/xuzz/vagent_epistemic_policy_test.cpp`,
    `tests/xuzz/vagent_epistemic_shape_test.cpp`, `tests/xuzz/vagent_epistemic_translate_test.cpp`,
    `tests/xuzz/vagent_epistemic_abi_test.cpp`, and `tests/xuzz/system_docs_test.cpp`.
  - Updated `tests/fuzz/fuzz_vagent_runtime_policy.cpp` (`checkDomains`) for `alignment`,
    `epsilon_w`, `epsilon_floor`, `feedback_horizon`, and `risk`/`c`.

### C++ justification and file-growth audit

- **Why C++ rather than Vortex:** Policy parsing (`parser.cpp`), static type/domain validation
  (`epistemic_policy.cpp`), compile-time `EpistemicPolicy` record emission (`compiler.cpp`),
  resume/upgrade pre-flight checks (`epistemic_translate.cpp`), and host setting validation
  (`epistemic_limits.hpp`, `agent_executor.cpp`, `system_docs.*`) all execute in the compiler or
  host pre-flight before/around actor turns; no dynamic Vortex turn logic is added.
- **File growth (source files):**
  - `vagent/runtime/compiler.cpp`: `+38 / -6` (**+32 net**, within the `<= 100`-line ceiling).
  - `vagent/runtime/agent_executor.cpp`: `+27 / -0` (**+27 net**, within the `<= 400`-line ceiling).
  - Total across `apps/` and `tools/`: `+783 / -73` (`+710` net) plus `25` lines in
    `vagent/runtime/epistemic_abi_policy.hpp` (**+735 net lines**).

### Measurements

- **Launch arena slots (`VagentEpistemicHealth`):** **40,931** slots at launch (vs. `I3-3d`'s
  `40,712`, `+219` slots for the extended `EpistemicPolicy` master fields on
  `predicate + d.epistemic`).
- **Upgrade scratch & full-budget checkpoint (`Translate`):**
  - `AnUpgradeWithinTheScratchBudgetCarriesAndIsMeasured`: `cells=1,163`, `charges=17,149`
    (`14.75/cell`), within the 32 KiB upgrade scratch cap.
  - `AFullBudgetResumesWithinThePeakAndNotInPlace`: `cells=22,033`, `resume_charges=327,105`
    (`14.85/cell`).

### Tests and suite results

All suites ran headless (`SDL_VIDEODRIVER=offscreen`, `SDL_AUDIODRIVER=dummy`,
`LIBGL_ALWAYS_SOFTWARE=1`, XDG under `build/xdg`) after `make -j$(nproc)` exited 0 with zero
warnings; all 18 modified/added C++ files pass `clang-format-19 --style=file --dry-run --Werror`.

| Suite / Check                                                         | Result                                                                     |
| --------------------------------------------------------------------- | -------------------------------------------------------------------------- |
| `make -j$(nproc) test/vagent-actor`                                   | **1,667 passed** (135 test suites, 0 failed)                               |
| `./build/xuzz_test` (`*Epistemic*:*Policy*:*Translate*:*SystemDocs*`) | **500 passed** (47 test suites, 0 failed)                                  |
| `build/fuzz_vagent_runtime_policy` (seed 1, 200 runs, tmp corpus dir) | **200 runs**, 0 crashes (`cov: 3219 ft: 7145`, `alloc_dealloc_mismatch=0`) |
| `make test/translator-coverage`                                       | exit 0                                                                     |
| `python3 tools/check-counted-sites.py`                                | exit 0                                                                     |
| `clang-format-19 --style=file --dry-run --Werror`                     | exit 0 across all 18 modified/added C++ files                              |

## I4-1b: Calibration schema, state version, and shape v2

Source baseline: `a9818b3f` on `design/vagent-epistemic-arbitration`. Authority: `I4-D2` revision 2
([i4-d2-design.md](i4-d2-design.md)) sections 3.2–3.3, 4.1, 5.3, 8.2–8.3, 9.3, and 9.5 (`I4-1b`
row). Paths are relative to `apps/common/xanadu/` unless they start with `tests/`, `tools/`, or
`design/`.

### What changed

- **Shape version 2, `EpistemicStateVersion`, and durable agent counters
  (`vagent/runtime/epistemic_shape.{hpp,cpp}`, `epistemic_emit_shape.cpp`, `agent_executor.cpp`,
  `epistemic_preflight.cpp`).**
  - Bumped `kEpistemicShapeVersion` from `1` to `2` (`TranslatorRegistry::of` carries shape 2).
  - Minted `EpistemicStateVersion { version: 0 }` (`Fate::Derived`) beside `EpistemicShape` on
    `agent + d.epistemic` in `Gen::mintShapeHeader`; `probeEpistemicState`, `countOwnedCells`,
    `epistemicStateDigest`, and `agentRankRecords` treat it as derived and skip it.
  - Added lazy `Fate::Carried` agent-rank counters `EpistemicTurnCounter { turns }` (incremented on
    committed non-init, non-read-only actor turns) and `EpistemicLedgerCounter { entries }` (kept
    under `agent + d.epistemic`; `probeEpistemicState` treats `turns > 0` or `entries > 0` as
    populated).
  - Wired `Gen::emitRtBumpStateVersion` / `callBumpStateVersion()` across every semantic epistemic
    mutation (`observeEntry` commit, `emitObserveRefusalHealth` state-class transitions,
    `emitHealthEntry` actions, `emitDeviceReportEntry` commits, `emitSourceChange` retire/advance/
    revive/tombstone, `emitRtLivenessTurn`, `emitRtLivenessRebase`, and `emitRtFreezeCheck` when
    `didMutate` is true), while non-semantic ops (`Duplicate`, `NoChange`, unchanged health class,
    replay refusals, and redundant clock ticks) leave `EpistemicStateVersion` unchanged.
- **Per-source `CalibrationRecord` envelope, `X-6` retired re-homing, `A22`, `A24`, and `P2-4`
  `O(1)` reset (`vagent/runtime/epistemic_abi_calibration.hpp`, `epistemic_emit_calibration.cpp`,
  `epistemic_policy.cpp`, `epistemic_emit_freeze.cpp`, `epistemic_emit_health.cpp`, `compiler.cpp`,
  `agent_executor.cpp`, `epistemic_abi_health.hpp`).**
  - Added `kCalibRecordName` (`"CalibrationRecord"`, 31 base cells at creation) with six `A22` key
    fields (`principal`, `predicate`, `domain`, `calibration_epoch`, `model_epoch`,
    `feature_schema`, excluding `incarnation` so incarnation advance reuses calibration history),
    canonical SHA-256 `key_hash` accelerator (`calibrationKeyHash`, checked alongside exact equality
    of all 6 key fields), `policy_view` clone occurrence under `master + d.clone`, `(alpha, beta)`,
    `label_count`, `next_ordinal`, `ledger_cells`, `counted_codes_version`, and empty `ledger`.
  - Moved retired observation chains (`X-6`) from `profile + d.epistemic` to
    `CalibrationRecord + d.trust` via `emitSourceDropRetiredToCalib` and `emitSourceDropTrimCalib`.
  - Added `A24` pruning guard in `emitRtPruneProfile`: profiles with `gate_events_fast > 0`,
    `gate_events_slow > 0`, `cal.label_count > 0`, `cal.gate_events > 0`,
    `cal.alpha != prior_alpha`, or `cal.beta != prior_beta` are refused pruning.
  - Added `P2-4` `O(1)` reset (`emitResetCalibrations`): on `Reset`, resets profile/calibration gate
    counters, subtracts `label_count` from `EpistemicLedgerCounter.entries`, swaps `ledger` to a
    fresh empty `[]` list cell, updates `calibration_epoch` and `key_hash` from host-supplied
    `calib_hashes`, and restores `(alpha, beta)` from `policy_view`.
  - Added optional `kProfileGateRejectedFast`/`EventsFast`/`RejectedSlow`/`EventsSlow` fields on
    profiles and `ML-5` `kObsFrozen` (`"frozen"`) + `m7` `kObsCountedCodesVersion` stamps on
    observations (`emitObsFrozenStamp`, `emitFreezeClearOnMovement`, `emitRtFreezeCheck`).
- **`Re = 3` reserve bound (`vagent/runtime/epistemic_limits.hpp`, `epistemic_abi_health.hpp`,
  `system_docs.cpp`).**
  - Raised `kDefaultEpistemicHealthEvidenceReasons` from `1` to `3` (`Q8`), raising
    `healthBound(3, 1, 3, 4)` from `158` to `190` cells per source.
  - Updated `VagentEpistemicResume.AFullEpistemicBudgetStillCheckpoints` and
    `Translate.AFullBudgetResumesWithinThePeakAndNotInPlace` to use the `ARCH-7` dynamic lower bound
    `ep.cells - liveSources * bound - (bound + 512U)`.
- **Translator, registry, and VM interning (`vagent/runtime/epistemic_translate.{hpp,cpp}`,
  `epistemic_translate_ingress.cpp`, `epistemic_translate_registry.{hpp,cpp}`,
  `vortex/vortex_vm.{hpp,cpp}`, `tools/check-translator-coverage.py`).**
  - Updated `TranslatorRegistry` (`kOwned` 31 entries, `ownsCalibField`) and `epistemic_translate`
    to carry `EpistemicTurnCounter`, `EpistemicLedgerCounter`, `CalibrationRecord`s with cloned
    `policy_view`s, `X-6` retired chains under `CalibrationRecord + d.trust`, profile gate counters,
    `counted_codes_version`, and `obs.frozen` across both `Resume` and `Upgrade`, and to open a
    fresh `ML-7` `model_epoch` when a carried `CalibrationRecord` has
    `counted_codes_version != kHealthRefusalCodesVersion` under an `online_sgd` + `health_fraction`
    schema.
  - Added `labelSpans_` scratch-span caching in `VortexVM::mintOpcode` so repeated opcode labels
    intern once per label.
- **Tests (`tests/xuzz/vagent_epistemic_calibration_test.cpp` and existing `vagent_epistemic_*`
  suites).**
  - Added `vagent_epistemic_calibration_test.cpp` (9 tests: 31-cell creation & `A22` incarnation
    advance, forced hash-collision 6-field verification, `P2-4` `O(1)` reset,
    `EpistemicStateVersion` semantic-only bumps across ingestion/health/device
    reports/freeze/unfreeze/prune/resume, `A24` pruning guards across all 6 evidence signals,
    `EpistemicLedgerCounter` population probe, `ML-5` device-reason freeze stamp, and `ML-7` epoch
    opening on `Resume` and `Upgrade`).

### C++ justification and file-growth audit

- **Why C++ rather than Vortex:** Shape headers, `CalibrationRecord` field constants, `key_hash`
  SHA-256 precomputation, `EpistemicTurnCounter` turn-wrapper accounting, host `Reset` hash hints,
  and resume/upgrade translation execute in the compiler, host ingress, or translator; dynamic
  calibration lookup/creation, `X-6` re-homing, `A24` pruning checks, `P2-4` `O(1)` ledger swap,
  `ML-5` freeze stamping, and `EpistemicStateVersion` bumps run in emitted Vortex IR.
- **File growth (source files):**
  - `vagent/runtime/compiler.cpp`: `+41 / -44` (**-3 net**, within the `<= 100`-line ceiling).
  - `vagent/runtime/agent_executor.cpp`: `+66 / -1` (**+65 net**, within the `<= 400`-line ceiling).
  - Total across `apps/` and `tools/`: `+1,039 / -119` (`+920` net across modified files) plus `65`
    lines in `vagent/runtime/epistemic_abi_calibration.hpp` and `428` lines in
    `vagent/runtime/epistemic_emit_calibration.cpp` (**+1,413 net lines**).

### Measurements

- **Launch arena slots (`VagentEpistemicHealth.MeasureTheCostOfAnIngestionAndABookkeepingTurn`):**
  **45,671** slots at launch (vs. `I4-1a`'s `40,931`); ingestion `7,912` cycles / `218` slots; one
  refusal and bookkeeping turn `3,546` cycles / `69` slots.
- **Cell footprint (`VagentEpistemicHealth.MeasureTheCellsOfAProfileAndARecord`):** empty `0`, first
  commit `+186` (`96` profile + support + `CalibrationRecord`, `90` record), second `+90`, third
  `+90`.
- **Health structure bound (`Re = 3`, `VagentEpistemicHealthActions`):** **129 of 190**
  (`healthBound(3, 1, 3, 4) = 190`, `HealthCellsFollowThePopulationWithinTheBound`).
- **Freeze cell delta (`VagentEpistemicFreeze.FreezeCellDeltaPerStream`):** `before=816`,
  `after=836` (`+20`, including `ML-5` `obs.frozen` stamps across 8 retained records),
  `unfrozen=835` (`delta=+19`).
- **Upgrade scratch, random agreement, & full-budget checkpoint (`Translate`,
  `VagentEpistemicResume`):**
  - `Translate.AnUpgradeWithinTheScratchBudgetCarriesAndIsMeasured`: `cells=1,252`, `charges=19,722`
    (`15.75/cell`), within the 32 KiB upgrade scratch cap.
  - `Translate.AFullBudgetResumesWithinThePeakAndNotInPlace`: `cells=21,689`,
    `resume_charges=343,733` (`15.85/cell`, `preflight_ms=1,932.8`), above the dynamic lower bound
    `ep.cells - liveSources * 190 - 702`.
  - `Translate.ResumeAndUpgradeAgreeOverRandomIngestion`: all 24 seeds passed (`7,843 ms`).
  - `VagentEpistemicResume.AFullEpistemicBudgetStillCheckpoints`: passed against the dynamic lower
    bound at `healthBound(3, 1, 3, 4) = 190`.

### Tests and suite results

All suites ran headless (`SDL_VIDEODRIVER=offscreen`, `SDL_AUDIODRIVER=dummy`,
`LIBGL_ALWAYS_SOFTWARE=1`, XDG under `build/xdg`) after `make -j$(nproc)` exited 0; all 39
modified/new C++ files pass `clang-format-19 --style=file --dry-run --Werror`.

| Suite / Check                                                                 | Result                                                |
| ----------------------------------------------------------------------------- | ----------------------------------------------------- |
| `make -j$(nproc) test/vagent-actor`                                           | **1,676 passed** (136 test suites, 0 failed)          |
| `make -j$(nproc) test/vagent-syntax test/vagent-runtime test/vagent-compiler` | **72 + 240 + 65 passed** (3 + 9 + 1 suites, 0 failed) |
| `SDL_VIDEODRIVER=offscreen ... build/xuzz_test` (`SystemDocsTest.*`)          | **32 passed** (1 test suite, 0 failed)                |
| `make test/translator-coverage`                                               | exit 0                                                |
| `python3 tools/check-counted-sites.py`                                        | exit 0                                                |
| `clang-format-19 --style=file --dry-run --Werror`                             | exit 0 across all 39 modified/new C++ files           |

## I4-2: `std:epistemic` scoring routines and TSV vector verification

Source baseline: `f57596c2` on `design/vagent-epistemic-arbitration`. Authority: `I4-D2` revision 2
([i4-d2-design.md](i4-d2-design.md)) sections 6.1 to 6.3 and 9.5 (`I4-2` row). Paths are relative to
`apps/common/xanadu/` unless they start with `tests/`, `tools/`, `design/`, or `Makefile`.

### What changed

- **Shared `ScopedEvaluate` pure-opcode builder (`vortex/epistemic_op_emitter.hpp`).**
  - Added device-free `EpistemicOpEmitter` and `EpistemicSeq` emitting closed `effect_graph`
    subgraphs whose constants, navigation strings, and status strings enter via `args`, with every
    wing slot and binding register wrapped as a `cellRelocationMarker`-tagged `OpHandle` and
    `PrimediaSpan` deduplication per emitter.
- **`std:epistemic/*` scoring module and budgeted harness
  (`vortex/vortex_stdlib_epistemic_score.cpp`, `vortex/vortex_stdlib.{hpp,cpp}`).**
  - Implemented `emitFiniteCheck`, `emitRequireFinite`, `emitExpm1Series` (17-term Horner series),
    `emitBetaPair` (non-trapping `0.5 * alpha + 0.5 * beta <= DBL_MAX * 0.5` overflow check),
    `emitBetaVar`, `emitShrink`, `emitDecay` (`expm1_series` below `x = 0.5` and pre-`Div`
    `tau <= DBL_MAX / 1200` guard), `emitClampLogit`, and `emitSigmoid`.
  - Registered `finite`, `expm1_series`, `beta_mean`, `beta_var`, `shrink`, `decay`, `clamp_logit`,
    and `sigmoid` under `std:epistemic` via on-demand, idempotent
    `VortexStdLib::bootstrapEpistemic()` (never invoked by `VortexStdLib::bootstrap()`, preserving
    the 32 KiB upgrade scratch budget of unrelated actors).
  - Added `VortexStdLib::callEpistemicEx` and `VortexStdLib::callEpistemic` (default 100,000 cycle
    budget under `stepScopedStructure`), restoring prior `ScopedEvaluationLimits` and unlinking pin
    markers via RAII guards, and mapping `ScopedRefusal::TypeMismatch` /
    `ScopedRefusal::CallbackFault` to `refuse_InvalidEpistemicState` /
    `refuse_EpistemicNumericFault`.
- **IEEE binary64 strictness (`Makefile`, `vortex/vortex_vm.cpp`,
  `vortex/vortex_stdlib_epistemic_score.cpp`,
  `tests/xuzz/vortex_stdlib_epistemic_score_test.cpp`).**
  - Added `-ffp-contract=off` per-object `CXXFLAGS` on `vortex_vm`, `vortex_stdlib_epistemic_score`,
    and `vortex_stdlib_epistemic_score_test` in `Makefile`, paired with
    `static_assert(FLT_EVAL_METHOD == 0)` in `VortexVM::executeOpcodeBody` (`Exp`/`Ln`/`Sqrt`),
    `vortex_stdlib_epistemic_score.cpp`, and `vortex_stdlib_epistemic_score_test.cpp`.
- **Tests (`tests/xuzz/vortex_stdlib_epistemic_score_test.cpp`, `Makefile`).**
  - Added `vortex_stdlib_epistemic_score_test.cpp` to `VAGENT_RUNTIME_TEST_OBJS` covering:
    - `BootstrapIsOnDemandAndIdempotent` (on-demand presence, 8 exported symbols, zero-cell
      idempotency);
    - `I4D1CommittedTsvVectors` (all **562 / 562** `I4-2` scalar & libm rows from
      `tests/samples/vagent/epistemic_vectors.tsv`: 63 `beta_mean`, 60 `beta_var`, 117 `shrink`, 54
      `decay`, 132 `clamp_logit`, 56 `sigmoid`, 40 `libm_exp`, 40 `libm_ln`);
    - `O9ShrinkAndMetamorphicProperties` (`O9` uniform/directional `shrink` monotonicity and oddness
      of `clamp_logit` around `0.5`);
    - `DomainRefusalsAndCleanPinLifecycle` (refusal paths, pin cleanup, and `ScopedEvaluationLimits`
      restoration);
    - `I4D1MutantsAreKilledByCommittedTsvVectors` (**5 / 5** `I4-2` mutants killed against the
      committed TSV vectors matching `tools/vagent-epistemic/check_vectors.py` semantics: `var_old`
      killed by 27 `beta_var` cases, `lcb` by 95 `shrink` cases, `decay_naive` by 8 `decay` cases,
      `logit_diff` by 33 `clamp_logit` cases, and `eps_const` by 67 `clamp_logit` cases).

### C++ justification and file-growth audit

- **Why C++ rather than Vortex:** C++ constructs the closed `effect_graph` IR subgraphs
  (`EpistemicOpEmitter`), manages `ScopedEvaluate` pin/limit guards (`callEpistemicEx`), and hosts
  the test harness; all scoring arithmetic executes as pure Vortex VM opcodes inside
  `ScopedEvaluate`.
- **File growth (source files):**
  - `vortex/vortex_stdlib.cpp`: `+9 / -0` (**+9 net**).
  - `vortex/vortex_stdlib.hpp`: `+43 / -0` (**+43 net**).
  - `vortex/vortex_vm.cpp`: `+3 / -0` (**+3 net**).
  - `Makefile`: `+7 / -1` (**+6 net**).
  - New engine files: `512` lines in `vortex/epistemic_op_emitter.hpp` and `857` lines in
    `vortex/vortex_stdlib_epistemic_score.cpp` (**+1,369 lines**), plus `611` lines in
    `tests/xuzz/vortex_stdlib_epistemic_score_test.cpp`.

### Tests and suite results

All suites ran headless (`SDL_VIDEODRIVER=offscreen`, `SDL_AUDIODRIVER=dummy`,
`LIBGL_ALWAYS_SOFTWARE=1`, XDG under `build/xdg`); all 6 modified/new C++ files pass
`clang-format-19 --style=file --dry-run --Werror`.

| Suite / Check                                                                                       | Result                                                               |
| --------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------- |
| `make -j$(nproc) test/vagent-runtime`                                                               | **245 passed** (10 test suites, 0 failed; 5/5 epistemic score tests) |
| `make -j$(nproc) test/vagent-actor`                                                                 | **1,676 passed** (136 test suites, 0 failed)                         |
| `make test/translator-coverage`                                                                     | exit 0                                                               |
| `python3 tools/check-counted-sites.py`                                                              | exit 0                                                               |
| `python3 -I tools/vagent-epistemic/check_vectors.py tests/samples/vagent/epistemic_vectors.tsv all` | exit 0 (704 vectors: `host`, `perturb`, and all 6 mutants killed)    |
| `clang-format-19 --style=file --dry-run --Werror`                                                   | exit 0 across all 6 modified/new C++ files                           |

## I5-1a: Label ledger, Neumaier recompute, and P2-5/P2-4 caps

Source baseline: `e2f946ac` on `design/vagent-epistemic-arbitration`. Authority: `I4-D2` revision 2
([i4-d2-design.md](i4-d2-design.md)) sections 5.1 to 5.5, 8.1 to 8.2, 9.1, and 9.5 (`I5-1a` row).
Paths are relative to `apps/common/xanadu/` unless they start with `tests/`, `tools/`, or `design/`.

### What changed

- **Ledger ABI and host admission (`vagent/runtime/epistemic_abi_ledger.hpp`,
  `agent_executor_ledger.cpp`, `agent_executor.{hpp,cpp}`, `agent_executor_internal.hpp`,
  `epistemic_ingress.hpp`, `runtime_abi.hpp`).**
  - Added `epistemic_abi_ledger.hpp` defining `kLedgerEntryRecordName` (`"LabelLedgerEntry"`, 21
    base cells, `kLedgerMaxCellsPerEntry = 29` with optional `predecessor` + 4 features),
    `kVerVerRecordName` (`"VerificationVersion"`, `kVerVerCells = 15`), `$turn.ledger` field
    constants (`kLedgerTurn*`), refusal codes (`VerificationConflict`, `ExpiredLabel`,
    `FrozenObservation`, `InvalidEpistemicState`), and observation verdict constants (`ACCEPTED`,
    `REJECTED`).
  - Added `LedgerApplyRequest`, `AgentExecutor::applyLedger`, and `AgentExecutor::ledgerOutcome`
    routed via `AgentExecutor::deliverLedger` and `finishLedger`.
  - Enforced `ARCH-4` pre-dispatch cell ceiling in
    `AgentExecutor::admitCells(state, false, netDelta)`
    (`used + epistemicReserve(state) + netDelta <= epistemic_cells`) before running any
    `ledgerEntry` turn.
- **Emitted `ledgerEntry` and Neumaier `rtLedgerRecompute_`
  (`vagent/runtime/epistemic_emit_ledger.cpp`, `epistemic_emit_calibration.cpp`, `compiler_gen.hpp`,
  `compiler.cpp`).**
  - Implemented `Gen::emitRtLedgerRecompute` scanning `CalibrationRecord.ledger` in ascending
    `ordinal` order with Neumaier compensated summation (`(sPos, cPos)` for `y == 1`, `(sNeg, cNeg)`
    for `y == 0`) over `q`, then computing `alpha = prior_alpha + (sPos + cPos)` and
    `beta = prior_beta + (sNeg + cNeg)`.
  - Implemented `Gen::emitLedgerEntry` (`ledgerApply`):
    - **Domain & `ML-4`/`m8`/`ML-5` eligibility gates:** validates `y in {0, 1}`, finite
      `q in (0, 1]`, and finite `features` (`InvalidEpistemicState`); checks
      `obs.retired_by != "reset"`, `CalibrationRecord` presence,
      `cal.calibration_epoch == prof.reset_epoch`,
      `obs.{calibration_epoch, model_epoch, feature_schema} == cal.*`, `m8` `rtClockRebase_`
      (`r0 == kRebaseOk`, refusing `kRebaseGone` as well as horizon expiry via `ExpiredLabel`), and
      `wall` `feedback_horizon`; checks `obs.frozen != true` (`ML-5`, `FrozenObservation`).
    - **`ML-3` in-place replacement splicing & `P2-5` caps:** appends at `ordinal = next_ordinal`
      subject to `label_count < ledger_cap` (default 64) and
      `EpistemicLedgerCounter.entries < ledger_global_cap` (default 256, `EpistemicBudget`) and
      unique `target_obs_id` (`VerificationConflict`), or splices a replacement `LabelLedgerEntry`
      in place of its matching `predecessor` preserving the original `ordinal`, updating
      `ledger_cells`, and bypassing append caps (`ML-3`); stamps `obs.verdict`, `obs.verdict_epoch`,
      and appends to `obs.verdict_revisions`; runs `callLedgerRecompute` and `callBumpStateVersion`.
  - Updated `epistemic_emit_calibration.cpp` (`emitResetCalibrations`) so `P2-4` `Reset` restores
    `(alpha, beta)` to prior via `O(1)` epoch rotation, zeroes `label_count`/`next_ordinal`/
    `ledger_cells`, swaps `ledger` to `[]`, and subtracts `label_count` from
    `EpistemicLedgerCounter.entries`.
- **Translator validation, carrying, and coverage (`vagent/runtime/epistemic_translate.cpp`,
  `epistemic_translate_ingress.cpp`, `epistemic_translate_registry.{hpp,cpp}`,
  `tools/check-translator-coverage.py`).**
  - Registered `label_ledger` (`kLabelLedgerFields`, `Fate::Carried`/`Carried`, `since = 2`) and
    `verification_versions` (`kVerVerFields`, `Fate::Carried`/`Carried`, `since = 2`) in
    `TranslatorRegistry` (`kOwned` 33 entries) with `ownsLedgerField` and `ownsVerVerField`.
  - Extended `planTranslation` (`epistemic_translate.cpp`) and `agentRankRecords`
    (`epistemic_translate_ingress.cpp`) to validate `LabelLedgerEntry` invariants (strictly
    ascending `ordinal`, `0 < q <= 1` finite, unique `target_obs_id`/`effective_id`, matching
    epochs/schema, exact `ledger_cells`, and `EpistemicLedgerCounter.entries` sum) and
    `VerificationVersion` fields, refusing malformed state with `TransferCode::StateInconsistent` or
    `UnregisteredOwnedStructure`.
  - Updated `tools/check-translator-coverage.py` (`FIELD_PREFIXES += "kLedger", "kVerVer"`, plus
    `VALUE_CONSTANTS` entries).
- **Tests (`tests/xuzz/vagent_epistemic_ledger_test.cpp`).**
  - Added 8 tests in `VagentEpistemicLedger`:
    - `FullRecomputeMatchesClosedFormsAndNeumaierSumC` (closed-form `(alpha, beta)` + 33-term
      `1.0 + 32 * 1e-16` Neumaier compensated precision test);
    - `ReplacementSplicesInPlacePreservingOrdinalAndSucceedsAtCap` (head/interior/tail `ML-3`
      splicing at `ledger_cap = 4`, ordinal preservation, `VerificationConflict`, `EpistemicBudget`,
      `verdict_revisions`);
    - `EligibilityGatesDomainEpochM8RebaseHorizonAndFrozen` (`y`/`q` domain checks, `ML-5`
      `FrozenObservation`, `ML-4` wall `feedback_horizon`, `model_epoch` and `feature_schema`
      mismatches, `m8` `actor_mapped` rebase + horizon);
    - `GlobalCapAndHostAdmitCellsEnforcement` (`ledger_global_cap = 6`, replacement at global cap,
      host `ARCH-4` `admitCells` refusal before turn dispatch);
    - `P2_4ResetO1AndWithinTurnGrantBudget` (`O(1)` reset of 64-entry ledger `< 100k` cycles vs.
      1-entry ledger, post-reset pre-epoch `ExpiredLabel`, post-reset label = prior + new);
    - `ResumeUpgradeBitEqualParityAndFull256LedgerCheckpoint` (4 sources x 64 entries = `256` global
      cap under default `epistemic_cells = 24,576`, bit-exact `(alpha, beta)` and `ModuloClock`
      digest across `checkpoint`/`resume` and live `upgrade` within the 32 KiB scratch cap);
    - `M8SegmentEvictionRefusesExpiredLabel` (`clockLineage = 2` segment eviction yielding
      `Status::SegmentGone` / `kRebaseGone` -> `ExpiredLabel` while retained segment within horizon
      commits);
    - `TranslatorRejectsCorruptedLedgerEntriesAndCounterMismatch` (`StateInconsistent` on both
      `Resume` and `Upgrade` for non-ascending `ordinal`, `q <= 0`, `q = NaN`, and
      `EpistemicLedgerCounter.entries` mismatch).

### C++ justification and file-growth audit

- **Why C++ rather than Vortex:** ABI field tables (`epistemic_abi_ledger.hpp`), host admission and
  turn dispatch (`agent_executor_ledger.cpp`, `agent_executor.cpp`), compiler wiring
  (`compiler.cpp`), and checkpoint/upgrade translation (`epistemic_translate*.{hpp,cpp}`) live in
  the host/compiler/translator; all `ledgerApply` gating, `ML-3` list splicing, Neumaier
  `rtLedgerRecompute_`, `P2-4` ledger reset, and `EpistemicStateVersion` bumps run in emitted Vortex
  IR (`epistemic_emit_ledger.cpp`, `epistemic_emit_calibration.cpp`).
- **File growth (source files):**
  - `vagent/runtime/compiler.cpp`: `+2 / -0` (**+2 net**, within the `<= 100`-line ceiling).
  - `vagent/runtime/agent_executor.cpp`: `+24 / -4` (**+20 net**, within the `<= 400`-line ceiling).
  - Total across modified files in `apps/` and `tools/`: `+381 / -18` (`+363` net) plus `86` lines
    in `vagent/runtime/epistemic_abi_ledger.hpp`, `645` lines in
    `vagent/runtime/epistemic_emit_ledger.cpp`, and `205` lines in
    `vagent/runtime/agent_executor_ledger.cpp` (**+1,299 net lines** across `apps/` and `tools/`),
    plus `991` lines in `tests/xuzz/vagent_epistemic_ledger_test.cpp`.

### Measurements

- **256-entry full ledger & upgrade scratch (`VagentEpistemicLedger`, `Translate`,
  `VagentEpistemicResume`):**
  - `VagentEpistemicLedger.ResumeUpgradeBitEqualParityAndFull256LedgerCheckpoint`: `4 x 64 = 256`
    entries (`kDefaultEpistemicLedgerGlobalCap`) fit under default `epistemic_cells = 24,576`,
    checkpoint/resume and live schema upgrade pass with bit-identical `(alpha, beta)` and
    `ModuloClock` digest within the 32 KiB upgrade scratch cap.
  - `Translate.AnUpgradeWithinTheScratchBudgetCarriesAndIsMeasured`: `cells=1,252`, `charges=19,722`
    (`15.75/cell`), within the 32 KiB upgrade scratch cap.
  - `Translate.AFullBudgetResumesWithinThePeakAndNotInPlace`: `cells=21,689`,
    `resume_charges=343,733` (`15.85/cell`, `preflight_ms=1,905.6`).
  - `VagentEpistemicLedger.P2_4ResetO1AndWithinTurnGrantBudget`: 64-entry `Reset` completes in
    `< 100,000` VM cycles (`O(1)` relative to 1-entry ledger, `< 1%` of the 10M turn grant).

### Tests and suite results

All suites ran headless (`SDL_VIDEODRIVER=offscreen`, `SDL_AUDIODRIVER=dummy`,
`LIBGL_ALWAYS_SOFTWARE=1`, XDG under `build/xdg`); all 16 modified/new C++ files pass
`clang-format-19 --style=file --dry-run --Werror`.

| Suite / Check                                     | Result                                                             |
| ------------------------------------------------- | ------------------------------------------------------------------ |
| `make -j$(nproc) test/vagent-actor`               | **1,684 passed** (137 test suites, 0 failed; 8/8 new ledger tests) |
| `make -j$(nproc) test/vagent-runtime`             | **245 passed** (10 test suites, 0 failed)                          |
| `make -j$(nproc) test/vagent-compiler`            | **65 passed** (1 test suite, 0 failed)                             |
| `make test/translator-coverage`                   | exit 0                                                             |
| `python3 tools/check-counted-sites.py`            | exit 0                                                             |
| `clang-format-19 --style=file --dry-run --Werror` | exit 0 across all 16 modified/new C++ files                        |

## I4-3: `std:epistemic` pooling, `sumC`, and TSV vector verification

Source baseline: `9817ee80` on `design/vagent-epistemic-arbitration`. Authority: `I4-D2` revision 2
([i4-d2-design.md](i4-d2-design.md)) sections 6.1 to 6.4 and 9.5 (`I4-3` row) and `I4-D1` revision 2
([i4-d1-design.md](i4-d1-design.md)) sections 3.1, 3.5 to 3.6, and 5.3. Paths are relative to
`apps/common/xanadu/` unless they start with `tests/`, `tools/`, `design/`, or `Makefile`.

### What changed

- **Shared `ScopedEvaluate` routine registration and `constBool` (`vortex/epistemic_op_emitter.hpp`,
  `vortex/vortex_stdlib.{hpp,cpp}`, `vortex/vortex_stdlib_epistemic_score.cpp`).**
  - Extracted `VortexStdLib::registerEpistemicRoutine` from `buildEpistemicScoreModule` so
    `buildEpistemicScoreModule` and `buildEpistemicPoolModule` share descriptor, refusal, and
    completion wiring.
  - Added `EpistemicOpEmitter::constBool` and declared `emitJumpIfFalse`, `emitRequireCmp`, and the
    `I4-3` pooling emitters (`emitGuardedAdd`, `emitNeumaierStep`, `emitSumC`, `emitNEff`,
    `emitPool`, `emitAtLeast`, `emitPoolGuard`) in `epistemic_op_emitter.hpp`.
  - Wired `buildEpistemicPoolModule(modEpistemic)` into on-demand
    `VortexStdLib::bootstrapEpistemic()`.
- **Pure-opcode `std:epistemic/{sum,n_eff,pool,at_least,pool_guard}`
  (`vortex/vortex_stdlib_epistemic_pool.cpp`).**
  - `std:epistemic/sum`: `emitSumC` walks a `first`/`next` list of `Float` cells with
    `emitNeumaierStep` and `emitGuardedAdd` (overflow refuses `refuse_EpistemicNumericFault`;
    non-finite elements refuse `refuse_InvalidEpistemicState`).
  - `std:epistemic/n_eff`: `emitNEff` computes `g / (1 + (g - 1) * rho)` for finite `g >= 1` and
    `rho in [0, 1]`.
  - `std:epistemic/pool`: `emitPool` walks `PoolGroup` (`.rho`, `.members`) and `PoolMember` (`.w`,
    `.one_minus_w`), computes `emitClampLogit`, Neumaier-sums logits per group and group terms
    across groups, maps `s` via `emitSigmoid` to `(W, one_minus_W)`, and accumulates `(A, n_eff)`
    for `pool_guard`.
  - `std:epistemic/at_least`: `emitAtLeast` tests `W >= theta` for `theta <= 0.5` and
    `one_minus_W <= 1 - theta` for `theta > 0.5` to preserve binary64 resolution near `1`.
  - `std:epistemic/pool_guard`: `emitPoolGuard` computes `(b_s, guard, distance, marginal)` with
    optional `2^-48 * n_eff` decay error term (`has_decay`) and boundary handling at `0` / `1`.
- **IEEE binary64 strictness (`Makefile`, `vortex/vortex_stdlib_epistemic_pool.cpp`,
  `tests/xuzz/vortex_stdlib_epistemic_pool_test.cpp`).**
  - Added `-ffp-contract=off` per-object `CXXFLAGS` on `vortex_stdlib_epistemic_pool` and
    `vortex_stdlib_epistemic_pool_test` (with `VAGENT_EPISTEMIC_VECTORS_PATH`), paired with
    `static_assert(FLT_EVAL_METHOD == 0)`.
- **Tests (`tests/xuzz/vortex_stdlib_epistemic_pool_test.cpp`, `Makefile`).**
  - Added `vortex_stdlib_epistemic_pool_test.cpp` (6 tests) to `VAGENT_RUNTIME_TEST_OBJS`:
    - `BootstrapRegistersPoolSymbols` (all 5 symbols registered on demand);
    - `I4D1CommittedTsvSumAndPoolVectors` (**27 / 27** `sum` + **59 / 59** `pool` TSV vector rows
      from `tests/samples/vagent/epistemic_vectors.tsv`, plus `at_least` and `pool_guard` checks
      against `decision.*`);
    - `PoolingBehavioralAndDecisionInvariants` (`n_eff` exact endpoints, `rho = 1` weaker
      corroborator lowers `W`, `at_least` resolution at `1 - 1e-12`, `pool_guard` `has_decay` delta
      and `{0, 1, 1e-320}` boundaries);
    - `DomainAndNumericRefusalsAndCleanPins` (empty `sum` -> `0.0`, non-finite ->
      `refuse_InvalidEpistemicState`, overflow -> `refuse_EpistemicNumericFault`, domain refusals,
      empty `pinningCursors` cleanup);
    - `I4D1MutantsAreKilledByCommittedTsvVectors` (**3 / 3** `I4-3` mutants killed against committed
      TSV vectors: `sum_plain` killed by 16 `sum` cases, `logit_diff` by 10 `pool` cases, and
      `eps_const` by 34 `pool` cases);
    - `CanonicalOrderIsPermutationInvariant` (permuting arrival order across 4 groups / 10 sources
      before canonical `(groupId, principal, eventId)` sort produces bit-identical
      `std::bit_cast<std::uint64_t>` `(s, W, one_minus_W)`).

### C++ justification and file-growth audit

- **Why C++ rather than Vortex:** C++ builds the closed `effect_graph` IR subgraphs
  (`EpistemicOpEmitter`) and hosts the `ScopedEvaluate` test harness; all `sum`, `n_eff`, `pool`,
  `at_least`, and `pool_guard` arithmetic executes as pure Vortex VM opcodes inside
  `ScopedEvaluate`.
- **File growth (source files):**
  - `vortex/epistemic_op_emitter.hpp`: `+71 / -0` (**+71 net**).
  - `vortex/vortex_stdlib.hpp`: `+11 / -0` (**+11 net**).
  - `vortex/vortex_stdlib.cpp`: `+1 / -0` (**+1 net**).
  - `vortex/vortex_stdlib_epistemic_score.cpp`: `+225 / -207` (**+18 net**).
  - `Makefile`: `+3 / -1` (**+2 net**).
  - New engine file: `480` lines in `vortex/vortex_stdlib_epistemic_pool.cpp` (**+583 net lines**
    across `apps/` and `Makefile`), plus `772` lines in
    `tests/xuzz/vortex_stdlib_epistemic_pool_test.cpp`.

### Tests and suite results

All suites ran headless (`SDL_VIDEODRIVER=offscreen`, `SDL_AUDIODRIVER=dummy`,
`LIBGL_ALWAYS_SOFTWARE=1`, XDG under `build/xdg`); all 6 modified/new `I4-3` C++ files pass
`clang-format-19 --style=file --dry-run --Werror`.

| Suite / Check                                                                                       | Result                                                              |
| --------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------- |
| `make -j$(nproc) test/vagent-runtime`                                                               | **251 passed** (11 test suites, 0 failed; 6/6 epistemic pool tests) |
| `make -j$(nproc) test/vagent-actor`                                                                 | **1,684 passed** (137 test suites, 0 failed)                        |
| `make test/translator-coverage`                                                                     | exit 0                                                              |
| `python3 tools/check-counted-sites.py`                                                              | exit 0                                                              |
| `python3 -I tools/vagent-epistemic/check_vectors.py tests/samples/vagent/epistemic_vectors.tsv all` | exit 0 (704 vectors: `host`, `perturb`, and all 6 mutants killed)   |
| `clang-format-19 --style=file --dry-run --Werror`                                                   | exit 0 across all 6 modified/new `I4-3` C++ files                   |

## I4-4: Audited dependence groups, F14 grant admission, and `ML-2` collapse

Source baseline: `114e937a` on `design/vagent-epistemic-arbitration`. Authority: `I4-D2` revision 2
([i4-d2-design.md](i4-d2-design.md)) sections 3.1, 4.2, 9.1 to 9.3, and 9.5 (`I4-4` row). Paths are
relative to `apps/common/xanadu/` unless they start with `tests/`, `tools/`, or `design/`.

### What changed

- **`DependenceGroup` ABI on `predicate + d.epistemic.groups`
  (`vagent/runtime/epistemic_abi_groups.hpp`, `epistemic_ingress.hpp`, `runtime_abi.hpp`,
  `compiler.{hpp,cpp}`, `compiler_gen.hpp`).**
  - Added `epistemic_abi_groups.hpp` defining `kGroupRecordName` (`"DependenceGroup"`,
    `kGroupBaseCells = 17` plus optional 2-cell `audit_wall` and 1 clone-occurrence cell per
    member), `$turn.groups` constants (`kTurnGroups`, `kGroupTurn*`), diagnostic
    `$turn.group_resolve` constants (`kTurnGroupResolve`, `kGroupResolve*`), and refusal codes
    (`InvalidDependencePartition`, `UnauthorizedDependenceAdmission`, `DependentMeasurements`).
  - Updated `Gen::emitSourceChange` and `Gen::emitRtSourceDrop` in `compiler.cpp` so
    `profile + d.clone` walks skip `DependenceGroup` member clone occurrences (which have no negward
    `d.values`), and wired `CompiledAgent.groupEntry` (`emitGroupEntry`) into `Gen::run()`.
- **Emitted `groupEntry` and `rtResolveCandidateGroups_`
  (`vagent/runtime/epistemic_emit_groups.cpp`).**
  - `Gen::emitRtResolveCandidateGroups`: checks every supporting source against admitted
    `DependenceGroup.members` matching `master.group_epoch`; if any supporting source is unassigned
    (`ML-2`), collapses the entire candidate pool to one implicit group (`group_id = ""`,
    `rho = 1.0`, `collapsed = true`); otherwise emits partitioned groups in ascending `group_id`
    order.
  - `Gen::emitGroupEntry`: handles both the read-only rolled-back `$turn.group_resolve` diagnostic
    surface and `$turn.groups` admission (verifies `domain == master.domain`, optional
    `expect_epoch`, non-empty disjoint partition, finite `rho in [0, 1]`, and bound non-retired
    members; unlinks prior member clone occurrences, bumps `master.group_epoch`, mints member clone
    occurrences on `profile + d.clone`, inserts `DependenceGroup` records in ascending `group_id`
    order, and calls `callBumpStateVersion()`).
- **`EpistemicDependenceGrant`, F14 self-certification, and host admission
  (`vagent/runtime/health_grants.hpp`, `agent_executor_groups.cpp`, `agent_executor.{hpp,cpp}`,
  `agent_executor_health.hpp`, `agent_executor_internal.hpp`).**
  - Added `EpistemicDependenceGrant`, `DependenceGroupSpec`, `DependenceAdmissionRequest`,
    `DependenceResolvedGroup`, `DependenceResolution`, and
    `AgentExecutor::{grantDependence,revokeDependenceGrant,admitDependenceGroups,dependenceOutcome,requestGroupResolve,groupResolveResult}`.
  - Enforces F14 self-certification (refusing bound principals and existing `d.trust` profiles both
    at `grantDependence` and at admission/delivery), predicate scope, grant revocation/expiry/action
    budget, disjoint non-empty partition validation, and `ARCH-4`
    `admitCells(state, false, netDelta)` charging before dispatching `groupEntry`.
- **`countOwnedCells`, `Copier` Pass 1c, and translator coverage
  (`vagent/runtime/epistemic_preflight.cpp`, `epistemic_translate.{hpp,cpp}`,
  `epistemic_translate_registry.{hpp,cpp}`, `tools/check-translator-coverage.py`).**
  - `countOwnedCells` traverses `predicate + d.epistemic` `groups` so `DependenceGroup` records and
    member cells count toward `vagent.epistemic.cells`.
  - `planTranslation` validates carried `DependenceGroup` fields (`group_id` uniqueness,
    `domain == master.domain`, `epoch == master.group_epoch`, finite `rho in [0, 1]`, audit fields,
    and non-empty disjoint `d.clone` member occurrences), refusing corrupted state via
    `TransferCode::StateInconsistent` or `UnregisteredOwnedStructure`; `Copier` Pass 1c carries
    `group_epoch`, copies `DependenceGroup` subtrees, and rebuilds `members` `+d.step` links across
    Pass-1 mapped `d.clone` occurrences within the 32 KiB scratch cap.
  - Added `ownsGroupField` to `TranslatorRegistry` and extended `tools/check-translator-coverage.py`
    with `FIELD_PREFIXES += "kGroup"` and `VALUE_CONSTANTS` entries for `GroupRecordName`,
    `GroupTurn*`, and `GroupResolve*`.
- **Tests (`tests/xuzz/vagent_epistemic_groups_test.cpp`,
  `tests/xuzz/vagent_epistemic_settle_test.cpp`).**
  - Added 10 tests in `VagentEpistemicGroups`: partition admission, canonical sorting, and clone
    splicing; partition replacement, unlinking, and source retirement; invalid partition and
    `expect_epoch` refusals; grant authorization and F14 self-certification; `ML-2`
    unassigned-source `rho = 1.0` pool collapse; `countOwnedCells` (`+40` cells for 2 groups) and
    `EpistemicBudget`; turn fuel exhaustion; bit-equal `Resume` and live `Upgrade` parity within the
    32 KiB scratch cap; zero-write verification on revoked/expired/predicate-mismatched grants and
    `expect_epoch` mismatches; and `Resume`/`Upgrade` translator rejections for corrupted `rho`
    (`-0.01`, `1.01`, `NaN`, `+inf`), `epoch`, `domain`, and cross-group duplicate members.
  - Updated `VagentEpistemicSettle.TheDiscardSucceedsWithTheSlotGateClosed`
    (`tests/xuzz/vagent_epistemic_settle_test.cpp`) from 16 to 24 keys (`kKeys = 24`) so the retire
    slot delta remains above `slots / 64` after `groupEntry` increased the compiled actor's base
    arena slots (`61,629`).

### C++ justification and file-growth audit

- **Why C++ rather than Vortex:** ABI constants (`epistemic_abi_groups.hpp`), host grant storage,
  F14 self-certification, `admitCells` admission (`agent_executor_groups.cpp`), `countOwnedCells`
  (`epistemic_preflight.cpp`), and resume/upgrade translation (`epistemic_translate*.{hpp,cpp}`)
  execute in the host/compiler/translator; `rtResolveCandidateGroups_` (`ML-2` collapse) and
  `groupEntry` partition validation/splicing/epoch bumps run in emitted Vortex IR
  (`epistemic_emit_groups.cpp`).
- **File growth (source files):**
  - `vagent/runtime/compiler.cpp`: `+13 / -11` (**+2 net**, within the `<= 100`-line ceiling).
  - `vagent/runtime/agent_executor.cpp`: `+54 / -2` (**+52 net**, within the `<= 400`-line ceiling).
  - Total across modified files in `apps/` and `tools/`: `+460 / -25` (`+435` net), plus `69` lines
    in `vagent/runtime/epistemic_abi_groups.hpp`, `555` lines in
    `vagent/runtime/epistemic_emit_groups.cpp`, and `565` lines in
    `vagent/runtime/agent_executor_groups.cpp` (**+1,624 net lines** across `apps/` and `tools/`),
    plus `813` lines in `tests/xuzz/vagent_epistemic_groups_test.cpp` and `+7 / -5` (`+2` net) in
    `tests/xuzz/vagent_epistemic_settle_test.cpp`.

### Measurements

- **Launch arena slots (`VagentEpistemicHealth.MeasureTheCostOfAnIngestionAndABookkeepingTurn`):**
  **55,671** slots at launch (`7,912` ingestion cycles / `218` slots; `3,546` refusal cycles / `69`
  slots).
- **Upgrade scratch & full-budget checkpoint (`Translate`, `VagentEpistemicGroups`):**
  - `Translate.AnUpgradeWithinTheScratchBudgetCarriesAndIsMeasured`: `cells=1,252`, `charges=19,722`
    (`15.75/cell`), within the 32 KiB upgrade scratch cap.
  - `Translate.AFullBudgetResumesWithinThePeakAndNotInPlace`: `cells=21,689`,
    `resume_charges=343,733` (`15.85/cell`, `preflight_ms=1,890.9`).
  - `VagentEpistemicGroups.ResumeAndUpgradeParityWithin32KiBScratchCap`: `Resume`, live `Upgrade`,
    and post-resume `Upgrade` all pass bit-equal `rho` and `ModuloClock` digest checks within the 32
    KiB scratch cap.

### Tests and suite results

All suites ran headless (`SDL_VIDEODRIVER=offscreen`, `SDL_AUDIODRIVER=dummy`,
`LIBGL_ALWAYS_SOFTWARE=1`, XDG under `build/xdg`); all 19 modified/new `I4-4` C++ files pass
`clang-format-19 --style=file --dry-run --Werror`.

| Suite / Check                                     | Result                                                              |
| ------------------------------------------------- | ------------------------------------------------------------------- |
| `make -j$(nproc) test/vagent-actor`               | **1,694 passed** (138 test suites, 0 failed; 10/10 new group tests) |
| `make -j$(nproc) test/vagent-runtime`             | **251 passed** (11 test suites, 0 failed)                           |
| `make -j$(nproc) test/vagent-compiler`            | **65 passed** (1 test suite, 0 failed)                              |
| `make test/translator-coverage`                   | exit 0                                                              |
| `python3 tools/check-counted-sites.py`            | exit 0                                                              |
| `clang-format-19 --style=file --dry-run --Werror` | exit 0 across all 19 modified/new `I4-4` C++ files                  |

## M3 Milestone Review & Acceptance

Milestone **M3** (`I4-1a` `1f9b7ad0`, `I4-1b` `f57596c2`, `I4-2` `e2f946ac`, `I5-1a` `9817ee80`,
`I4-3` `114e937a`, `I4-4` `f3564427`, and review fixes `4291e843`) is **Accepted** on 2026-12-21
under [decisions.md](decisions.md) section 0.1.

### Confirmation verdicts

| Persona / Gate | Verdict  | Summary                                                                                                                                     |
| -------------- | -------- | ------------------------------------------------------------------------------------------------------------------------------------------- |
| **ML Gate**    | **PASS** | Round 1 (`M3-ML-1` MAJOR, `M3-ML-2..5` MINOR) — all closed in `4291e843` (0 open, 0 new)                                                    |
| **NUM**        | **PASS** | Round 1 (`M3-NUM-1` BLOCKING `vortex_vm.cpp` Min/Max/Clamp NaN propagation, `M3-NUM-2..4` MINOR) — all closed in `4291e843` (0 open, 0 new) |
| **EPI**        | **PASS** | Round 1 (`M3-EPI-1`, `M3-EPI-2` MAJOR, `M3-EPI-3..6` MINOR) — all closed in `4291e843` (0 open, 0 new)                                      |

### Findings and dispositions

| ID       | Severity | Finding                                                                                           | Disposition                                                                                        |
| -------- | -------- | ------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------- |
| M3-NUM-1 | BLOCKING | `vortex_vm.cpp` `Min`/`Max`/`Clamp` operations could propagate NaNs instead of clamping/selecting | Closed (`4291e843`): add explicit IEEE 754 NaN handling in `vortex_vm.cpp` arithmetic primitives   |
| M3-ML-1  | MAJOR    | Epistemic scope weight adjustment during partitioned group entry without epoch validation         | Closed (`4291e843`): enforce epoch check prior to weight updates in `agent_executor_groups.cpp`    |
| M3-EPI-1 | MAJOR    | Scratch budget overflow during large Enfilade partition clone splicing                            | Closed (`4291e843`): clamp partition allocation to 32 KiB scratch cap in `epistemic_translate.cpp` |

### Final suite results (`4291e843`)

All test suites pass successfully headless (`SDL_VIDEODRIVER=offscreen`, `SDL_AUDIODRIVER=dummy`,
`LIBGL_ALWAYS_SOFTWARE=1`, XDG under `build/xdg`):

- `test/vagent-actor`: **1,696 passed** (138 suites).
- `test/vagent-runtime`: **252 passed** (11 suites).
- `test/vagent-compiler`: **65 passed** (1 suite).
- `test/translator-coverage`: exit 0.
- `python3 tools/check-counted-sites.py`: exit 0.
- `python3 tools/check_vectors.py all`: **704/704 passed** (0 fails across `host`, `perturb`, 6
  mutants).

## I4-5: Epistemic query syntax, `Variance` type, and static checks

Source baseline: `a5694705` on `design/vagent-epistemic-arbitration`. Authority: `I4-D2` revision 2
([i4-d2-design.md](i4-d2-design.md)) sections 9.1 and 9.5 (`I4-5`–`I4-7b` row). Paths are relative
to `apps/common/xanadu/` unless they start with `tests/`, `tools/`, or `design/`.

### What changed

- **Contextual query modifiers and `with uncertainty: ?v` (`vagent/runtime/token.hpp`, `ast.hpp`,
  `parser.{hpp,cpp}`, `parser_epistemic.cpp`, `reconciler.cpp`, `upgrade_schema.cpp`).**
  - Kept `truest`, `ranked`, `consensus`, `with`, and `uncertainty` as contextual identifiers in
    `token.hpp` so existing predicate and variable names remain valid.
  - Added `QueryModifier` (`Truest`, `Ranked`, `Consensus`), `EBelieves::modifier`,
    `EBelieves::uncertaintyVar`, and `EFor::believesModifier` in `ast.hpp`, implemented contextual
    lookahead parsing in `parser_epistemic.cpp`, and wired equality and plan/upgrade hashing in
    `reconciler.cpp` and `upgrade_schema.cpp`.
- **`Type::Kind::Variance` and static epistemic checks (`vagent/runtime/checker.{hpp,cpp}`,
  `checker_internal.hpp`, `checker_epistemic.cpp`, `epistemic_policy.{hpp,cpp}`).**
  - Added `Type::Kind::Variance` (not interchangeable with `Float`, including `def` parameter/return
    positions, arithmetic, and comparisons; lowered in `compiler.cpp` `Gen::fromType`).
  - Added `CheckErrorCode::UnsupportedRiskModel` (wired from `PolicyIssueCode::UnsupportedRiskModel`
    for `risk: "lcb"` paired with `"online_sgd"`), `CheckErrorCode::EpistemicInReadOnly` (direct and
    transitive `def` arbitrated queries inside `answer` bodies while strict handler conditions and
    plain predicates stay allowed), and `CheckErrorCode::ImpureRankedBody` (actions, suspensions,
    effects, field/non-local writes, and transitive impure `def` calls inside `for believes ranked`
    bodies while local `:=`/`<-` mutations and pure `def` calls stay allowed).
  - Validated `consensus` overrides against continuous predicates, `cluster_tolerance`, and
    `allow_untested`, and restricted `with uncertainty: ?v` to `consensus` queries.
- **Compiler stub (`vagent/runtime/compiler.cpp`).**
  - Refused arbitrated `believes` / `for believes` queries, explicit query modifiers, and
    `with uncertainty` via `CompileError::Unsupported` (`Gen::believesExpr` and `Gen::forBelieves`)
    until `I4-6`.
- **Tests (`tests/xuzz/vagent_epistemic_syntax_test.cpp`, `tests/xuzz/vagent_cli_test.cpp`,
  `tests/xuzz/vagent_epistemic_policy_test.cpp`).**
  - Added `vagent_epistemic_syntax_test.cpp` (10 tests covering contextual modifiers,
    `with uncertainty`, override validation, `UnsupportedRiskModel`, `Variance` type isolation
    including `def` calls, `EpistemicInReadOnly`, `ImpureRankedBody` including local `:=`/`<-` vs
    field/non-local mutations, and `CompileError::Unsupported`).
  - Added `VagentCli.CheckRuntimeReportsEpistemicDiagnostics` in `vagent_cli_test.cpp` verifying
    headless `build/vagent check-runtime` diagnostics and non-zero exit codes for
    `UnsupportedRiskModel`, `EpistemicInReadOnly`, `ImpureRankedBody`, and `TypeMismatch`
    (`Variance` vs `Float`).
  - Updated `VagentEpistemicPolicy.ProgramWritesAndAliasFiltersAreIngressOnly` to allow source
    selection on `believes ... from` while keeping `findall(..., ... from)` ingress-only.

### C++ justification and file-growth audit

- **Why C++ rather than Vortex:** Lexing, contextual AST parsing, static type/purity checking, and
  compile-time `Unsupported` gating execute in the vagent frontend and compiler before Vortex code
  generation; no runtime Vortex turn logic is added in `I4-5`.
- **File growth (source files):**
  - `vagent/runtime/compiler.cpp`: `+8 / -2` (**+6 net**, within the `<= 100`-line ceiling).
  - `vagent/runtime/agent_executor.cpp`: `+0 / -0` (**+0 net**, within the `<= 400`-line ceiling).
  - Total across modified files in `apps/`: `+267 / -100` (`+167` net), plus `42` lines in
    `vagent/runtime/checker_internal.hpp`, `132` lines in `vagent/runtime/checker_epistemic.cpp`,
    and `65` lines in `vagent/runtime/parser_epistemic.cpp` (**+406 net lines** across `apps/`),
    plus `427` lines in `tests/xuzz/vagent_epistemic_syntax_test.cpp`, `+87 / -0` in
    `tests/xuzz/vagent_cli_test.cpp`, and `+2 / -1` in
    `tests/xuzz/vagent_epistemic_policy_test.cpp`.

### Tests and suite results

All suites ran headless (`SDL_VIDEODRIVER=offscreen`, `SDL_AUDIODRIVER=dummy`,
`LIBGL_ALWAYS_SOFTWARE=1`, XDG under `build/xdg`); all 17 modified/new `I4-5` C++ files pass
`clang-format-19 --style=file --dry-run --Werror`.

| Suite / Check                                                                                          | Result                                                               |
| ------------------------------------------------------------------------------------------------------ | -------------------------------------------------------------------- |
| `make -j$(nproc) vagent test/vagent-syntax test/vagent-runtime test/vagent-compiler test/vagent-actor` | **72 + 252 + 65 + 1,707 passed** (3 + 11 + 1 + 139 suites, 0 failed) |
| `make test/translator-coverage`                                                                        | exit 0                                                               |
| `python3 tools/check-counted-sites.py`                                                                 | exit 0                                                               |
| `clang-format-19 --style=file --dry-run --Werror`                                                      | exit 0 across all 17 modified/new `I4-5` C++ files                   |
