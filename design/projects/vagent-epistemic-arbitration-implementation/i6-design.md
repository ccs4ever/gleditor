# I6-D: Opt-in native model effects, epoch fencing, and `T2` typed migrations (`I6-1`, `I6-2`, `T2`)

**Status: Accepted (Revision 3, 2026-12-20, ML Gate PASS & DIST/SEC PASS).** Authoritative design
for Milestone M8 of [remaining-plan.md](remaining-plan.md) (line 373 `I6-D` and lines 1468–1529:
slices `I6-1`, `I6-2`, and `T2`), cross-consistent with accepted [i4-d2-design.md](i4-d2-design.md)
(Rev 2), [v-design.md](v-design.md) (Rev 2), [i5-design.md](i5-design.md) (Rev 2),
[t1-design.md](t1-design.md) (Rev 2), [decisions.md](decisions.md), and the P20 sandboxed native
host under `apps/common/xanadu/vagent/native/` and `apps/vagent-native-host/`. Authorizes Milestone
M8 implementation (`I6-1`, `I6-2`, `T2`).

Revision 2 closed all 18 Round 1 findings (`ML-1`..`ML-7` from ML Gate; `DS-1`..`DS-11` from
DIST/SEC). Revision 3 closes all 7 Round 2 confirmation findings (`NEW-1`..`NEW-3` from ML Gate;
`DS-R2-1`..`DS-R2-4` from DIST/SEC) and aligns cross-references with `I5-D` Rev 2 (disposed in §7),
confirming ML Gate PASS and DIST/SEC PASS (0 open findings).

______________________________________________________________________

## 1. Scope, authority, and seams with P20, `I4-D2`, `I5-D`, and `T1-D`

### 1.1 Milestone M8 scope

| Slice  | Scope                                                                                                                                                                                                            | Primary files                                                                                                                                                                                                                   |
| ------ | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `I6-1` | Opt-in async native feature extraction behind P20 per-actor/model isolation, SHA-256 verification, ring safety, full-keyed completions, `native_ready` ledger flag, `decodePolicy`, pure-Vortex fallback         | `host_bindings.{hpp,cpp}`, `agent_executor_native.cpp`, `epistemic_abi_native.hpp`, `epistemic_emit_native.cpp`, `epistemic_policy.{hpp,cpp}`, `epistemic_translate.cpp`, `supervisor.{hpp,cpp}`, `ipc.{hpp,cpp}`, `loader.cpp` |
| `I6-2` | Epoch fencing and cancellation on `Reset`, drift, `Isolate`/`Retire`, incarnation advance, supersession, `Stop`, `checkpoint()` (`EffectInFlight`), and `upgradeQuiescing` drain/cancel without table transplant | `agent_executor_native.cpp`, `agent_executor.{hpp,cpp}`, `vagent-native-host/main.cpp`, `epistemic_translate_learning.cpp`                                                                                                      |
| `T2`   | Declarative `Migratable` / `Incompatible{part}` schema & policy migrations, `D3` binding revocation on migration, `TranslatorRegistry` versioned hops, 3-pass order proof across I1–I6, full-bound 3-pass parity | `upgrade_schema.{hpp,cpp}`, `epistemic_shape.{hpp,cpp}`, `epistemic_translate.{hpp,cpp}`, `epistemic_translate_registry.cpp`, `check-translator-coverage.py`                                                                    |

### 1.2 Authority and cross-document seams

- **P19 Specification
  ([vagent-dynamic-source-weighting-and-epistemic-arbitration.md](../../vagent-dynamic-source-weighting-and-epistemic-arbitration.md)):**
  - `§2.2` (lines 204–251): 3-pass translation order, `Migratable` vs new-epoch migration rules,
    `checkpoint()` refusal of in-flight effects, live upgrade drain/cancellation before translation,
    zero flight/request table transplant, and late completion expiration on full key mismatch.
  - `§3.3` (lines 357–390): frozen per-epoch coordinate system, `ExpiredLabel` on obsolete
    epoch/schema, and `online_sgd` feature clipping/floors.
  - `§3.4` (lines 413–429): async native models behind a capacity cap (`P19.6`), persisted model
    identity/version/schema/obs ID/calibration epoch, cancelled/stale/mismatched completions never
    overwriting current features, queries reading only completed cached features, raw
    softmax/detector scores never accepted as calibrated probabilities or covariances, and
    versioning the full inference configuration with the calibrator.
  - `§4` (lines 551–554): staged native effect lifecycle with `obs_id`, validated feature percept,
    and query read of cached features.
  - `§8.1` (lines 945–961) & `§8.2` (lines 963–1018): finite-number contract (never clamping
    `NaN`/`Inf` into plausible evidence) and integration/reconciliation acceptance gates.
- **`I4-D2` (Rev 2 accepted, [i4-d2-design.md](i4-d2-design.md)):**
  - Closed policy key table (`vagent-policy-3`, extended in `§2.1` to `vagent-policy-4` for P19.6
    native model configuration with old readers deleted).
  - 6-tuple `CalibrationRecord` key
    `(principal, predicate, domain, calibration_epoch, model_epoch, feature_schema)` (`I4-D2 §3.2`)
    and A22 (incarnation removed from calibration key).
  - Single writer `rtBumpStateVersion` on `EpistemicStateVersion` (`I4-D2 §4.1–4.2`), extended by
    writer #13 (`featureCompletionEntry` commit).
  - `vagent.epistemic_cells = 24,576`, `vagent.value_operations = 65,536`, and `<= 32 KiB`
    `MeshActorRuntime::upgrade` scratch cap.
- **`I5-D` (Rev 2, [i5-design.md](i5-design.md), slices `I5-2`..`I5-5`):**
  - `I5-2` owns bounded `DefeaterRecord` (`19` cells, no `d.clone` `evidence_link`),
    `EpistemicDefeaterCounter`, and `kRetiredByRefute`; `I5-3` owns `context` syntax,
    `ObservationRecord.features` (`List<Float>`), and the frozen per-epoch `normalizer` on
    `CalibrationRecord`; `I5-4` owns `online_sgd` (`weights`, `bias`, prequential log-loss
    abstention with `preq_*_comp`); `I5-5` owns privileged drift epochs (`model_epoch + 1`) and
    `EpistemicDriftFloor`.
  - `I5-D` kept `kPolicyEncoding = "vagent-policy-3"` and reached `15,378` saturated cells at
    `F_ref = 4` (`18,450` at `F_max = 16`).
  - `I6` populates `ObservationRecord.features` asynchronously via validated native feature
    completions rather than inventing a separate model evaluator, preserving pure-Vortex
    `online_sgd` and `Beta` scoring in `std:epistemic/*`.
- **`V-D` (Rev 2 accepted, [v-design.md](v-design.md)):**
  - `shape_version = 3`, `EpistemicVerifyGrant`, `VerifyJournalEntry`, `VerifyIssuerFloor`,
    `VerifyPendingRecord`, `VerifyQueueEntry`, `VerificationVersion`, `DuplicateLiveResume`, and the
    `5,502`-cell verification reserve.
- **`T1-D` (Rev 2 accepted, [t1-design.md](t1-design.md)):**
  - `TransferRefusal` (`epistemic_refusal.hpp`), `TranslatorRegistry` (`epistemic_shape.hpp`),
    `QuiescenceReport` / `acquireSwap` / `upgradeQuiescing` (`agent_executor.{hpp,cpp}`), `D3`
    revocation of source bindings on policy migration (`t1-design.md §6`),
    `tools/check-translator-coverage.py`, and `kHostState`.
- **P20 Native Host (`apps/common/xanadu/vagent/native/` & `apps/vagent-native-host/`):**
  - `NativeHostSupervisor` (`supervisor.{hpp,cpp}`): stages `module.so` + bundled libs
    (`0700`/`0500` atomically), computes SHA-256 digests before `spawn()`, spawns isolated
    `vagent-native-host` workers with descriptors `0..7` only, maps `memfd_create` `shm_a` (RO in
    guest) and `shm_b` (RW in guest) with `F_SEAL_SHRINK | F_SEAL_GROW`, connects `AF_UNIX`
    `SOCK_SEQPACKET` control socket (`fd 3`) and `eventfd` doorbells (`fd 6`/`7`), verifies guest
    `Ready` SHA-256 payload against host-computed digests, and reaps/cleans up on `terminate()`.
  - `ipc.{hpp,cpp}`: `FrameHeader` (32 B, `kFrameMagic = 0x564E`), `kDefaultRingBytes = 1 MiB`,
    `kDefaultFrameBytes = 64 KiB`, `RingConsumer` private `scratch_buffer_` copy (defeats
    shared-memory TOCTOU), host-private `tail_b` authority, and `FrameType` enums `StartEffect = 1`,
    `CancelEffect = 2`, `EffectDone = 101`, `EffectFailed = 102`.
  - `sandbox_linux.{hpp,cpp}`, `loader.cpp`, & `main.cpp`: `PR_SET_PDEATHSIG(SIGKILL)`,
    `close_range(8, ~0U, 0)`, `RLIMIT_AS` / `RLIMIT_NOFILE` / `RLIMIT_CORE=0` / `RLIMIT_FSIZE=0`,
    `PR_SET_NO_NEW_PRIVS`, `PR_SET_DUMPABLE=0`,
    `unshare(CLONE_NEWNET | CLONE_NEWIPC | CLONE_NEWNS)`, Landlock `read_exec` on staging dir +
    system libs, Phase 1 `seccomp-bpf`, pre-`dlopen` SHA-256 hashing + topological `dlopen`, and
    Phase 2 `PR_SET_MDWE` + `seccomp` revoking
    `PROT_EXEC`/`MREMAP_MAYMOVE`/`TIOCSTI`/`memfd_create`.

### 1.3 Justification for C++ vs Vortex IR split

Per the repository rule requiring C++ in `xuzz`/engine to justify why it is not Vortex:

- **C++ boundary (`agent_executor_native.cpp`, `host_bindings.{hpp,cpp}`,
  `vagent-native-host/main.cpp`):** OS process isolation, `NativeHostSupervisor` IPC rings and
  cryptographic digest verification, concurrency/timeout/cancellation tables, steady-clock deadline
  scheduling, and host-side finite/arity pre-checks before posting turns. None of these can execute
  inside the deterministic Vortex VM.
- **Vortex IR (`epistemic_emit_native.cpp`, `std:epistemic/*`):** `featureCompletionEntry`
  key-equality checks against arena records, cell admission, writing validated finite `obs.features`
  and provenance stamps onto `ObservationRecord`, calling `rtBumpStateVersion()`, and pure-Vortex
  scoring/abstention in queries.

______________________________________________________________________

## 2. Opt-in async native model effects and keyed completions (`I6-1`)

### 2.1 Policy opt-in syntax, encoding bump, and static checks

Native model evaluation is **opt-in and off by default**. When disabled, ingestion and scoring
execute pure deterministic Vortex logic (`beta_reputation` or `online_sgd` over on-manifold
`context` features).

Because `I5-D` kept `kPolicyEncoding = "vagent-policy-3"`, `I6-1` adds three closed keys to `kKeys`
in `epistemic_policy.cpp` (extending `35` -> `38` keys) and bumps `kPolicyEncoding`
deterministically to **`"vagent-policy-4"`**. Prior policy tags (`"vagent-policy-3"` and earlier)
are always refused at `T1`/`T2` pre-flight (`checkPredicateKeys` in
`epistemic_translate.cpp:250-255`) with `TransferCode::PolicyEncodingChanged`—no
backwards-compatibility reader exists (`AGENTS.md`).

Compile-time validation in `epistemic_policy.cpp` cannot access runtime `system://settings`
(`EpistemicLimits`). Therefore static validation and `canonicalPolicy()` use compile-time constants
from `epistemic_limits.hpp` (`kMinPolicyNativeTimeoutMs = 1`, `kDefaultNativeTimeoutMs = 500`,
`kMaxNativeTimeoutMs = 30'000`):

| Policy key             | Literal type | Need       | Compile-time default | Domain and static rules                                                                                                                                                                                     |
| ---------------------- | ------------ | ---------- | -------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `native_model`         | `Text`       | `Optional` | absent (off)         | Non-empty ASCII qualified skill/model identifier (`0x21..0x7E`, `<= 128 B`). Requires `model == "online_sgd"` and non-empty `features`.                                                                     |
| `native_model_version` | `Text`       | `Optional` | absent               | Required iff `native_model` is present (`<= 128 B`, printable ASCII). Encodes model version / quantization / decoding / preprocessing ID.                                                                   |
| `native_timeout`       | `Duration`   | `Optional` | absent               | Static domain `[kMinPolicyNativeTimeoutMs, kMaxNativeTimeoutMs]` (`[1, 30000]` ms) when `native_model` is present (defaults at dispatch to runtime `EpistemicLimits`); refused if `native_model` is absent. |

**Static checker & decoder rules (`checker.cpp`, `epistemic_policy.cpp`,
`epistemic_translate.cpp`):**

1. `native_model` paired with `model: "beta_reputation"` or `features: []` refuses
   `InvalidEpistemicPolicy` (`beta_reputation` has no feature vector).
1. `native_model` without `native_model_version` (or `native_model_version` / `native_timeout`
   without `native_model`) refuses `InvalidEpistemicPolicy`.
1. Under `native_model`, `policy.features` are populated exclusively by validated native completions
   (`§2.4`); `Assert ... with context` on a `native_model` predicate refuses `UnknownContextFeature`
   (preventing mixing), and non-built-in `policy.features` on a `native_model` predicate do **not**
   require `AgentDecl::vars` declarations.
1. Native model evaluation is an effectful operation: staging or awaiting a native model inside a
   `ranked` guard/body refuses `ImpureRankedBody`, inside a read-only `answer`/guard refuses
   `EpistemicInReadOnly`, and inside verification intake/processing marks (`T-14`) is forbidden by
   the compiler.
1. **Deterministic `canonicalPolicy()` & `decodePolicy()`:** `ArbitrationPolicy` stores
   `std::optional<std::int64_t> nativeTimeoutMs`. `canonicalPolicy()` encodes `native_timeout` via
   `dur("native_timeout", p.nativeTimeoutMs)` (`"-"` when absent, exact ms when present)—**never**
   reading runtime `system://settings`, so `policyHash()` is 100% deterministic across nodes. At
   host dispatch, the executor computes `effective_timeout_ms` by clamping
   `p.nativeTimeoutMs.value_or(limits.nativeTimeoutMs)` into
   `[limits.nativeMinTimeoutMs, limits.nativeMaxTimeoutMs]`.
   `epistemic_translate.cpp::decodePolicy()` is extended in `I6-1` to decode `kPolicyNativeModel`,
   `kPolicyNativeModelVersion`, and `kPolicyNativeTimeout` so `policyHash(*decoded) == *was` passes
   on every native-enabled resume and upgrade.
1. **No raw-score promotion (`3.4-11`):** Native outputs are strictly `List<Float>` feature
   coordinates (`obs.features`) consumed by `online_sgd` after frozen epoch normalization and
   `feature_floor` / `feature_clip`. The compiler and `featureCompletionEntry` never write native
   outputs to `obs.confidence`, `obs.variance`, `alpha`, `beta`, or `obs.verdict`.

### 2.2 Surface effect staging contract (`4-55`, `3.4-10`, `DS-4`, `DS-11`)

A plan or handler triggers asynchronous native feature extraction for a committed observation
through the staged effect seam (`HostBindings` -> P20 `NativeModelBinding`):

- **Binding options & unkeyed refusal (`DS-11`):** `NativeModelBinding` is registered in
  `HostBindings` with `BindingOptions{.contention = Contention::Shared}` (overriding
  `HostBindings::bind`'s `Contention::Refuse` default so parallel native requests up to the
  `32`/`8`/`4` caps are never rejected as `"busy"`). Any unkeyed `NativeSkill::start()` (`perform` /
  `evaluate_defect(...)`) call refuses immediately (`NativeSkillUnkeyedRefused`) with **zero**
  access to `ObservationRecord.features` (`4-55`) and zero Ring A enqueue.
- **Cryptographic artifact binding (`DS-2`):** Each `NativeModelBinding` registration pins
  `(native_model, native_model_version)` to an expected host-verified SHA-256 artifact digest
  (`expected_module_sha256` plus optional `expected_bundled_sha256` map). `stageModule()` computes
  the SHA-256 digests of `module_bytes` and `bundled_libs` and refuses `NativeModuleDigestMismatch`
  if they do not match the binding's pinned digest.
- **Principal-scoped surface action (`DS-4`):**
  `evaluate_features(predicate, principal, obs_id, input_payload)` (statically valid only inside
  non-read-only handler/plan bodies for a predicate whose `ArbitrationPolicy` enables
  `native_model`). Requiring `principal` alongside `obs_id` prevents a Byzantine source from
  shadowing or hijacking another bound source's observation using an identical source-chosen
  `obs.event_id`.
- **Stage validation & in-flight deduplication (`DS-4`):** Before enqueueing
  `FrameType::StartEffect` to P20, `AgentExecutor::stageNativeFeatureEffect` (on the executor
  thread) resolves the exact observation by `(principal, predicate, obs_id)` in the actor's arena,
  verifies `Profile` for `principal` is `!retired && !faulted`, verifies `obs.status == "current"`
  (`kObsStatusCurrent`, `runtime_abi.hpp:549`) and `obs.native_status == "Pending"`, checks
  `state.nativeInFlight` to confirm **no** active entry already exists for
  `(principal, predicate, domain, obs_id)` (if already in flight, refuses
  `NativeEffectAlreadyInFlight` without consuming caps or enqueueing), checks the `32`/`8`/`4` caps
  and `epistemic_native_max_input_bytes`, mints a fresh `request_nonce`, captures the immutable
  10-tuple key + model stamps, inserts the entry into `state.nativeInFlight`, and writes
  `StartEffect` to `RingA`. If `RingA` write fails, it rolls back `state.nativeInFlight`
  immediately, posts a zero-cell `Pending -> Failed` settlement, and reports `NativeWorkerCrashed` /
  `NativeCapacityExceeded`.

### 2.3 Full 10-tuple keyed request and completion contract (`3.4-8`, `3.4-9`, `T-14`)

Every in-flight request in `state.nativeInFlight` and every completion `HostEvent`
(`featureCompletionEntry`) carries the exact **10-tuple identity key** plus **3
inference-configuration stamps**:

| #   | Key / Stamp field   | Source                                                                                        | Equality rule at completion                                                        |
| --- | ------------------- | --------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------- |
| 1   | `agent_audience`    | `EpistemicAudience.token` (64 hex)                                                            | Exact string match against live actor `EpistemicAudience.token`                    |
| 2   | `principal`         | `Profile` token (64 hex)                                                                      | Exact string match against target `Profile`                                        |
| 3   | `incarnation`       | `Profile.incarnation` at observation commit                                                   | Must equal current `Profile.incarnation` (`!profile.retired && !profile.faulted`)  |
| 4   | `predicate`         | Canonical `vagent-sig-1` signature                                                            | Exact string match against `obs.predicate`                                         |
| 5   | `domain`            | `binding.domain` (`predicate + "/" + arity + "@" + policyHash`) stamped at observation commit | Exact string match against `obs.domain` (and active `CalibrationRecord.domain`)    |
| 6   | `obs_id`            | `obs.event_id` (`<= 256 B`)                                                                   | Exact string match against target `ObservationRecord.event_id`                     |
| 7   | `calibration_epoch` | `Profile.reset_epoch` stamped on `obs`                                                        | Must equal both `obs.calibration_epoch` and current `Profile.reset_epoch`          |
| 8   | `model_epoch`       | `CalibrationRecord.model_epoch` stamped on `obs`                                              | Must equal both `obs.model_epoch` and active `CalibrationRecord.model_epoch`       |
| 9   | `feature_schema`    | `CalibrationRecord.feature_schema` stamped on `obs`                                           | Must equal both `obs.feature_schema` and active `CalibrationRecord.feature_schema` |
| 10  | `request_nonce`     | Monotonic `uint64_t` host nonce (`1..2^63-1`, never reused)                                   | Exact match against `state.nativeInFlight` entry + 128-bit `FrameHeader::token`    |
| S1  | `model_id`          | `policy.native_model`                                                                         | Exact string match against active predicate `policy.native_model`                  |
| S2  | `model_version`     | `policy.native_model_version`                                                                 | Exact string match against active predicate `policy.native_model_version`          |
| S3  | `module_sha256`     | Host-verified SHA-256 of `.so` + bundled libs (`Ready` eq)                                    | Non-empty 64-hex digest persisted onto `obs.native_module_hash` on commit          |

Exact typed equality on **all 10 key fields + `model_id` + `model_version`** is mandatory; hashes
are never used alone.

### 2.4 Non-blocking ingestion, completion validation, and deterministic fallback

1. **Non-blocking ingestion (`ingestEntry`):**
   - Observation ingestion **never** waits for native inference. Under `native_model`, `ingestEntry`
     commits the `ObservationRecord` immediately with `obs.native_status = "Pending"` and
     `obs.features = []` (`"None"` / absent when `native_model` is disabled).
1. **Query fallback while pending/failed/expired/locked (`3.4-10`, `ML-6`, `NEW-2`):**
   - Pure Vortex scoring is the **default and fallback**. Queries gate strictly on the positive
     check **`obs.native_status == "Completed"`** when evaluating `online_sgd` over native features.
   - Any observation with `obs.native_status` in `{"Pending", "Failed", "Expired", "Locked"}`
     **never** feeds partial or empty native slots into `online_sgd`; scoring falls back to the
     deterministic pure-Vortex Beta baseline (`Beta(alpha, beta)`).
   - **Abstention gating (`epistemic-scope-1`, `NEW-2`):** Whenever `policy.native_model` is
     enabled, `epistemic-scope-1`'s `use_sgd` predicate reads
     **`record.sgd_label_count >= policy.abstain_min_labels`** (alongside
     `record.normalizer_frozen`, `W_preq > 0.0`, and
     `(L_beta - L_sgd) >= policy.abstain_margin * W_preq`, where
     `L_sgd = preq_sgd_loss + preq_sgd_loss_comp`, `L_beta = preq_beta_loss + preq_beta_loss_comp`,
     and `W_preq = preq_weight + preq_weight_comp`, per `I5-D §5.1`), preventing `Locked`
     (`native_ready == false`) labels from counting toward `abstain_min_labels`. When
     `policy.native_model` is absent, `use_sgd` continues reading
     `record.label_count >= policy.abstain_min_labels`.
1. **Label ordering lock, `native_ready`, and `sgd_label_count` (`ML-2`, `DS-8`):**
   - `LabelLedgerEntry` persists **`native_ready: Bool`** (`2` cells, registered in `§6.4`), and
     `CalibrationRecord` tracks **`sgd_label_count: Int64`** (`2` cells, counting only active ledger
     entries with `native_ready == true`) separately from `label_count` (all Beta entries).
   - If a delayed verification label commits via `ledgerApply` while
     `obs.native_status != "Completed"` (`"Pending"`, `"Failed"`, `"Expired"`, or `"Locked"`):
     - If `obs.native_status == "Pending"`, `ledgerApply` transitions `obs.native_status = "Locked"`
       (`obs.features` frozen empty `[]`). A late native completion arriving after `"Locked"`
       refuses `NativeLockedByLabel` and never mutates `obs.features` or `LabelLedgerEntry`.
     - `LabelLedgerEntry` records `native_ready = false` and `features = []`. `ledgerApply` updates
       **only Beta** (`alpha`, `beta`, `label_count`) and does **not** increment `sgd_label_count`
       or update `normalizer`, `weights`, `bias`, or `preq_*`/`preq_*_comp`.
   - Under normal flow
     (`ingest -> StartEffect -> featureCompletionEntry -> query -> verify -> ledgerApply`),
     `obs.native_status` transitions `Pending -> Completed` before verification (`obs.features`
     frozen), so `ledgerApply` records `native_ready = true`, snapshots `obs.features`, increments
     `sgd_label_count`, and trains both Beta and `online_sgd`.
   - **Deterministic normalizer & replay (`ML-2`, `NEW-1`):** `CalibrationRecord.normalizer` is
     updated **exclusively inside deterministic `ledgerApply`** (when `sgd_label_count` reaches
     `policy.warmup_labels` over `native_ready == true` entries in ascending `ordinal`
     order)—**never** inside async `featureCompletionEntry`. On `predecessor` correction replay
     (`I5-D §4.4`), `ledgerApply` replays all `record.ledger` entries in ascending `ordinal` order,
     updating Beta on all entries while driving `normalizer`, `sgd_label_count`, `sgdScore`,
     `preq_*`/`preq_*_comp`, and `sgdStep` **only** on entries where `entry.native_ready == true`
     (using `n = sgd_idx` in `0 .. sgd_label_count - 1` for $\eta_n = \eta_0 / (n + 1)$,
     `warmup_labels`, `abstain_min_labels`, and `preq_*`, or `n = init_sgd_step + sgd_idx` from
     `(init_weights, init_bias)` when post-`M3(b)` `TypedProjection` anchor fields are present per
     `§5.1`).
1. **Host pre-validation, flight retention, and IR commit (`ML-1`, `ML-7`, `DS-8`):**
   - Upon receiving `FrameType::EffectDone` from P20, the host matches `state.nativeInFlight` on
     `(seq, token, 10-tuple key, model_id, model_version)`. **The entry stays in
     `state.nativeInFlight` (marked `settling = true` to reject duplicate frames and keep
     `checkpoint()`/`upgrade()` blocked) until the settlement turn commits.**
   - Host pre-check validates `payload.size() <= epistemic_native_max_output_bytes`, exact byte
     multiple of `sizeof(double)` with `length == policy.features->size()`, and for every decoded
     IEEE-754 little-endian `double` `v`: `std::isfinite(v) && std::abs(v) <= 1e150` (raw guard
     against Welford `M2` overflow; **never** clamps `NaN`/`Inf` and **never** clips to
     `policy.feature_clip` before normalization, leaving `feature_clip` strictly post-normalization
     in `sgdScore`). Any violation triggers `NativeInvalidOutput` and posts a zero-cell
     `Pending -> Failed` settlement turn.
   - Inside `featureCompletionEntry` (one enclosing VM mark `m0`), IR re-verifies all 10 key fields
     against the live arena (`EpistemicAudience`, `Profile`, `CalibrationRecord`,
     `ObservationRecord`), checks `obs.status == "current"` and `obs.native_status == "Pending"`,
     calls host `admitCells` for the feature list + provenance stamps (`14 + d` cells), writes
     `obs.features` (as pure `ValueKind::Double` cells with empty `textOf`, `0` scratch bytes),
     `obs.native_model`, `obs.native_model_version`, `obs.native_module_hash`, sets
     `obs.native_status = "Completed"`, calls **`rtBumpStateVersion()`** once (writer #13 extending
     `I4-D2 §4.2`), and erases the entry from `state.nativeInFlight` on commit.
   - **Rollback & failure fallback (`ML-7`, `DS-8`):** If `featureCompletionEntry` rolls back due to
     `admitCells` (`EpistemicBudget`) or `TurnExhausted`, the executor posts a **zero-cell**
     `Pending -> Failed` settlement turn (no feature cells allocated, no `rtBumpStateVersion()`) and
     erases the `nativeInFlight` entry once settled. Likewise, `EffectFailed`,
     `NativeInvalidOutput`, oversize response (`NativePayloadTooLarge`), and `NativeWorkerCrashed`
     post zero-cell `Pending -> Failed`, while `NativeTimeout` (after cancel/reap settles) and
     epoch/supersession cancellations post zero-cell `Pending -> Expired`—all without calling
     `rtBumpStateVersion()`, keeping deterministic pure-Vortex Beta fallback active.

______________________________________________________________________

## 3. P20 sandbox bounds, timeout, fuel, and fault isolation (`I6-1`, `I6-2`)

### 3.1 `vagent-native-host`, ring safety, and worker isolation (`DS-1`..`DS-3`, `DS-11`)

`AgentExecutor` interacts with native models exclusively through a `NativeModelBinding` implementing
`NativeSkill` (`host_bindings.hpp:83`, bound with `Contention::Shared`) and owning isolated
`NativeHostSupervisor` (`supervisor.hpp:26`) worker handles:

1. **Per-`(actor_audience, model_id, model_version)` worker isolation (`DS-3`):**
   `NativeHostSupervisor` spawns a dedicated `vagent-native-host` worker process per
   `(actor_audience, model_id, model_version)`. A slow, stateful, or crashing native module in one
   actor cannot consume another actor's `512 MiB` address space, leak cross-actor state, or cause
   `terminate()` to abort another actor's in-flight requests.
1. **Atomic staging & pre-`dlopen` SHA-256 verification (`DS-2`, `DS-11`):**
   - `NativeHostSupervisor::stageModule()` requires an explicit `staging_root` (or `mkdtemp` under
     `XDG_RUNTIME_DIR`—refuses `/tmp` fallback), creates the staging directory with `0700` and
     writes `module.so` / `lib/*.so` atomically with `0500` (eliminating the `ofstream` umask race).
   - `stageModule()` computes SHA-256 digests of `module_bytes` and `bundled_libs` in host memory
     and verifies them against `NativeModelBinding`'s pinned `(model_id, model_version)` digest
     (`NativeModuleDigestMismatch` on mismatch).
   - In `apps/vagent-native-host/loader.cpp`, every bundled library and `module.so` is hashed
     **before** `dlopen` (preventing ELF `.init_array` constructors from executing before lockdown
     and spoofing or tampering with files prior to hashing).
   - In `NativeHostSupervisor::spawn()`, the host parses the guest's `Ready` frame and asserts exact
     equality against the host-computed `module_sha256` and bundled lib SHA-256s; any mismatch is
     fail-closed (`terminate()` + `NativeModuleDigestMismatch`).
   - Lockdown remains: descriptors `0..7` only, `RLIMIT_AS = epistemic_native_memory_bytes`
     (`512 MiB`), `RLIMIT_NOFILE = 64`, `RLIMIT_CORE = 0`, `RLIMIT_FSIZE = 0`,
     `PR_SET_PDEATHSIG(SIGKILL)`, `PR_SET_NO_NEW_PRIVS`, `PR_SET_DUMPABLE = 0`,
     `unshare(CLONE_NEWNET | CLONE_NEWIPC | CLONE_NEWNS)`, Landlock `read_exec` to staging + system
     libs, Phase 1 `seccomp`, pre-`dlopen` hash + `dlopen`, and Phase 2 `PR_SET_MDWE` + `seccomp`
     revoking `PROT_EXEC`/`MREMAP_MAYMOVE`/`TIOCSTI`/`memfd_create`.
1. **Ring IPC authority & bounded polling (`DS-1`):**
   - `ShmBRegionHeader` is mapped RW in the untrusted guest, so the host **never** trusts
     `hdr_b->tail_b_published` as an input. Host `RingConsumer` maintains authoritative `tail_b` in
     **host-private memory**, updating `hdr_b->tail_b_published` strictly monotonically as a shadow
     hint for the guest producer.
   - `RingProducer` and `RingConsumer` validate `tail_a <= head_a`, `head_b >= tail_b_private`,
     monotonic index advance, and `head - tail <= capacity` on every operation. Any protocol
     violation triggers immediate `NativeWorkerCrashed` -> `terminate()` and clean respawn.
   - Each pump wake polls at most `vagent.epistemic_native_frames_per_wake` (`32`) frames from
     `RingB`, bounding CPU work against guest frame floods.
1. **Non-blocking `CancelEffect` & timeout retention (`I6-1`, `DS-3`):**
   - `apps/vagent-native-host/main.cpp` dispatches `StartEffect` on a dedicated guest worker thread
     (or cooperative interruptible cancel token) while the main IPC loop continues polling `RingA`
     for `CancelEffect` / `Shutdown` without head-of-line blocking. On `CancelEffect`, the guest
     signals cancellation immediately and emits `EffectFailed` (`"cancelled"`) on `RingB`.
   - `FrameHeader::token` carries `(request_nonce_lo64, audience_prefix_64)`.
   - At `NativeTimeout`, the host marks the `state.nativeInFlight` entry `cancelling = true` and
     sends `CancelEffect`, **retaining the entry in `state.nativeInFlight`** until either the guest
     replies for that `request_nonce` (and `Pending -> Expired` settles) or `native_kill_grace_ms`
     expires and `NativeHostSupervisor::terminate()` reaps the worker via `waitpid` before posting
     `Pending -> Expired`.
1. **Memory & payload bounds:**
   - `ShmARegionHeader` / `ShmBRegionHeader`: `ring_bytes = 1 MiB`, `max_frame_bytes = 64 KiB`.
   - Request payload ceiling: `vagent.epistemic_native_max_input_bytes` (default `16 KiB`, max
     `48 KiB`, strictly `< 64 KiB - sizeof(FrameHeader)`). Oversize requests refuse
     `NativePayloadTooLarge` before IPC enqueue.
   - Response payload ceiling: `vagent.epistemic_native_max_output_bytes` (default `4 KiB`, max
     `16 KiB`). Oversize responses from the guest refuse `NativePayloadTooLarge`, discard the frame,
     and post zero-cell `Pending -> Failed`.

### 3.2 Concurrency, timeout, and wake-fuel bounds

| Bound                                          | Default  | Enforcement point                                                                                     |
| ---------------------------------------------- | -------- | ----------------------------------------------------------------------------------------------------- |
| `vagent.epistemic_native_inflight_cap`         | `32`     | Global `AgentExecutor` in-flight native request table; refuses `NativeCapacityExceeded` at stage      |
| `vagent.epistemic_native_actor_inflight_cap`   | `8`      | Per-pid `state.nativeInFlight` size; refuses `NativeCapacityExceeded` without blocking turn           |
| `vagent.epistemic_native_source_inflight_cap`  | `4`      | Per-`(pid, principal)` count inside `state.nativeInFlight`; prevents one noisy source starving others |
| `vagent.epistemic_native_timeout_ms`           | `500 ms` | Runtime default steady-clock `DeadlineKind::NativeEffect` when policy omits `native_timeout`          |
| `vagent.epistemic_native_min_timeout_ms`       | `10 ms`  | Runtime lower clamp for `effective_timeout_ms` (`[1, native_timeout_ms]`)                             |
| `vagent.epistemic_native_max_timeout_ms`       | `30 s`   | Runtime upper clamp for `effective_timeout_ms` (`[native_timeout_ms, 30000]`)                         |
| `vagent.epistemic_native_kill_grace_ms`        | `100 ms` | Steady-clock grace after `CancelEffect` before `NativeHostSupervisor::terminate()` + clean respawn    |
| `vagent.epistemic_native_frames_per_wake`      | `32`     | Max `RingB` frames polled per pump wake (bounds ring reads against hostile guest flood)               |
| `vagent.epistemic_native_completions_per_wake` | `4`      | Max `featureCompletionEntry` turns drained per pump wake (prevents completion flood starvation)       |

### 3.3 Fault isolation and source health separation

- **Zero actor/executor crash:** Guest crashes (`SIGSEGV`, `SIGSYS`, `SIGKILL`, non-zero exit), ring
  protocol violations, digest mismatches, backpressure, timeouts, `NaN`/`Inf`, wrong output arity,
  or malformed floats are caught in C++ host code (`agent_executor_native.cpp`). The actor continues
  running on pure-Vortex scoring fallback.
- **Zero source health charge (`R`/`N` / `R_g`/`N_g`):** Host-side inference faults **never**
  increment a remote source's `health_refused_weight`, `health_weight`, `gate_rejected`,
  `gate_events`, `rejection_streak`, or `content_refusals`. A buggy or crashed local native model
  cannot falsely isolate or degrade healthy remote sensors.
- **Diagnostic counters (`stat()`):** Host increments monotonic diagnostics `native_effect_started`,
  `native_effect_completed`, `native_effect_timed_out`, `native_effect_crashed`,
  `native_effect_invalid_output`, `native_effect_stale_dropped`, and `native_effect_cancelled`, and
  logs failures via `GLEDITOR_LOG_DEBUG` / non-fatal `NativeModelFailed` diagnostic event.

______________________________________________________________________

## 4. Epoch fencing, cancellation, and quiescent drain (`I6-2`)

### 4.1 Complete epoch fence and cancellation matrix

**Thread ownership (`DS-7`):** `state.nativeInFlight` is owned and mutated **exclusively by the
executor thread** (within `AgentExecutor::pump`, `stageNativeFeatureEffect`, `cancelNativeInFlight`,
`upgradeQuiescing`, and `checkpoint`). P20 supervisor / `HostBindings` callbacks only enqueue onto
`PostBox` under `posts_->mutex` (`PostBox::mutex`, `agent_executor_internal.hpp:245`) and never
touch `state.nativeInFlight`.

Every epoch fence below cancels matching in-flight entries via `CancelEffect` **and** purges
matching pending `featureCompletionEntry` items from **both** `PostBox` (`posts_->mutex`) **and**
already-drained `state.hostEvents` (`DS-7`):

| Trigger event                                | Host action on `state.nativeInFlight`, `PostBox`, `hostEvents` & P20 worker                                     | Arena / late-completion rule                                                                                                 |
| -------------------------------------------- | --------------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------- |
| `Reset` (`calibration_epoch -> +1`)          | Cancel `(pid, principal, predicate, domain)` with `calibration_epoch < new_epoch`; purge `PostBox`/`hostEvents` | `CancelEffect` sent; late completion drops on `calibration_epoch` mismatch (`StaleNativeCompletion`)                         |
| Drift (`model_epoch -> +1`)                  | Cancel `(pid, principal, predicate, domain)` with `model_epoch < new_epoch`; purge `PostBox`/`hostEvents`       | `CancelEffect` sent; late completion drops on `model_epoch` mismatch (`ExpiredNativeCompletion`)                             |
| Feature schema bump (`feature_schema -> +1`) | Cancel `(pid, predicate, domain)` with `feature_schema != new_schema`; purge `PostBox`/`hostEvents`             | `CancelEffect` sent; late completion drops on `feature_schema` mismatch (`ExpiredNativeCompletion`)                          |
| `Isolate` / `Retire` / Incarnation advance   | Cancel `(pid, principal)` (or `incarnation < new_incarnation`); purge `PostBox`/`hostEvents`                    | `CancelEffect` sent; late completion drops on `retired`/`faulted`/`incarnation` check                                        |
| Observation superseded or refuted            | Cancel entry matching `(principal, predicate, obs_id)`; purge `PostBox`/`hostEvents`                            | `obs.status != "current"` (`"retired"` / excised) causes `featureCompletionEntry` to drop without writes                     |
| `Stop` / `Terminate`                         | `cancelNativeInFlight(pid)` cancels all `pid` entries, purges `PostBox` & `hostEvents`, reaps per-actor worker  | Actor state torn down cleanly; late worker frames ignored on missing `pid`                                                   |
| `checkpoint(pid)`                            | Refuses `CheckpointRefusal::EffectInFlight` if `!state.nativeInFlight.empty()` (`agent_executor.cpp:5716`)      | `PostBox`/`hostEvents` completion items refuse `HostDeliveryPending`; valid checkpoints hold zero in-flight native work      |
| `resume(checkpoint)`                         | New host starts with empty `nativeInFlight` and fresh monotonic `request_nonce`                                 | Prior host flights are `Fate::Dropped`; carried `"Completed"` `obs.features` bits stay bit-equal; `"Pending"` stays fallback |
| Live `upgrade(pid, ...)`                     | `upgradeQuiescing` pauses admission, drains or cancels `nativeInFlight` + settles/reaps + purges both queues    | `QuiescenceReport::nativeInFlight == 0` required before `acquireSwap`; **zero** table transplant (`U-21`)                    |

### 4.2 Quiescence, drain-or-cancel, and `<= 32 KiB` upgrade scratch preservation

1. **`QuiescenceReport` extension (`agent_executor.hpp:378`):** Add `std::uint64_t nativeInFlight{}`
   to `QuiescenceReport` alongside `flights`. `quiet()` requires `nativeInFlight == 0` and
   `firstBusy(route)` reports `"nativeInFlight"` on both `UpgradeRoute::Schema` and
   `UpgradeRoute::Reconciler` whenever `nativeInFlight > 0`.
1. **`upgradeQuiescing` drain-or-cancel (`DS-3`, `DS-7`):** When
   `upgradeQuiescing(pid, newProgram, drainTimeout)` runs, `pauseAdmission` closes ingress
   (`AdmissionClosed`). Existing `nativeInFlight` entries may complete (and commit their
   `featureCompletionEntry` / settlement turns) during `drainTimeout` while new native dispatches
   are refused `AdmissionClosed`. Once `drainTimeout` elapses—or immediately under
   `UpgradeCancelPolicy::CancelNative`—the executor calls `cancelNativeInFlight(pid)`, which:
   - Sends `FrameType::CancelEffect` for every remaining `state.nativeInFlight` request;
   - Purges all `featureCompletionEntry` items for `pid` from **both** `PostBox` (under
     `posts_->mutex`, `PostBox::mutex`) **and** `state.hostEvents` (`DS-7`);
   - Waits up to `native_kill_grace_ms` for guest `CancelEffect` settlement (or reaps the actor's
     isolated worker via `NativeHostSupervisor::terminate()` if still wedged) and clears
     `state.nativeInFlight` only once every worker invocation for `pid` has settled or exited
     (`DS-3`).
1. **Zero table transplant (`U-21`):** `acquireSwap` asserts `report.nativeInFlight == 0`,
   `report.hostEvents == 0`, and `report.posts == 0` inside the swap lock before `planTranslation`
   begins. Neither `state.nativeInFlight` nor `request_nonce` maps are ever copied into the upgraded
   actor state. Any late `EffectDone` frame after swap commits fails `request_nonce` lookup
   (`nativeInFlight` has no entry) and, even if somehow replayed, fails the 10-tuple check in
   `featureCompletionEntry`.
1. **Preserving the `<= 32 KiB` upgrade scratch gate (`DS-6`, `NEW-3`):**
   - `state.nativeInFlight`, `NativeHostSupervisor`, and `request_nonce` reside in C++ host memory
     (`0` arena cells, `0` arena text spans).
   - `Copier::copyCell` (`epistemic_translate.cpp:839-879`) interns `from_.textOf(old)` per distinct
     string, and pre-flight `distinctTextBytes` (`epistemic_translate.cpp:301-343`) sums those
     distinct strings plus minted epoch metadata. To prevent up to `768+` distinct feature float
     strings (`~15.4 KiB` on top of `I5-D`'s `~13 KiB` plus generic copier scratch) from overflowing
     `32 KiB` across `checkpoint -> resume -> upgrade`, `featureCompletionEntry`, `ledgerApply`, and
     `TypedProjection` write `obs.features`, `LabelLedgerEntry.features`, `init_weights`, and
     `init_bias` strictly as pure `ValueKind::Double` cells with empty `textOf` (`""`), and **both**
     `Copier::copyCell` and `distinctTextBytes` omit interning/counting `textOf` for
     `ValueKind::Double` cells when `textOf` is empty or equals canonical
     `xanadu::scalarValue(d).text` (preserving `Hasher::rendered` parity for any non-canonical
     user-spelled scalar whose `textOf` differs from `scalarValue(d).text`).
   - Thus `I6` adds only `3` short policy texts (`native_model`, `native_model_version` `<= 128 B`,
     `Derived`), `4` short record strings (`native_status`, `native_model`, `native_model_version`,
     `native_module_hash` interned once per distinct string via `spans_`), updated
     `CalibrationRecord.domain` / `key_hash` strings on `M1`–`M3` (`~128 B`/migrated record,
     accounted in `distinctTextBytes`), and short ABI field names (`sgd_label_count`,
     `native_ready`, optional `init_*`), keeping total `distinctTextBytes` well inside
     `MeshActorRuntime::upgrade`'s `32 KiB` cap even at saturated bounds.

______________________________________________________________________

## 5. Typed schema migrations (`Migratable`, `T2`) and 3-pass parity

### 5.1 Predicate compatibility outcomes (`Unchanged | Migratable | Incompatible{part}`)

`T2` extends `checkPredicateTransfer` (`upgrade_schema.hpp:155`) and `checkPredicateKeys`
(`epistemic_translate.hpp:100`) from `T1`'s two-way check (identical vs refuse) to three explicit
outcomes:

1. **`Unchanged`:** Identical `vagent-sig-1` signature, `policyHash()`, and `shape_version`.
   Translates in place with zero epoch bump; source bindings survive (`T1-D §6`).
1. **`Migratable`:** Admitted **only** when the caller supplies a matching, pre-flight validated
   `EpistemicMigrationPlan` entry for that predicate/shape transition
   (`AgentExecutor::upgrade(..., migrationPlan)`). Silent reinterpretation is never allowed
   (`U-10`).
   - **Pre-flight `EpistemicMigrationPlan` validation (`DS-9`):** Before `acquireSwap` /
     `planTranslation`, validate: no duplicate predicate entries; all numeric fields finite; under
     `TypedProjection`, an explicit 1-to-1 injective mapping of `new_features` from `old_features`
     covering every target coordinate with no duplicates, valid ASCII names, and
     `len <= kMaxSgdFeatures` (`16`). Invalid plans refuse `TransferCode::PredicateIncompatible`
     (`detail.subject = "migration_plan"`).
   - **`D3` binding revocation (post-commit, `U-13`, `T1-D §6`):** Every `Migratable` predicate
     policy change **revokes all source bindings** for `(pid, predicate)` **post-commit**—
     immediately after `runtime_.upgrade` commits `found->second.swap(candidate)`
     (`agent_executor.cpp:6674`), while `SwapGate` (`admission[key].swapping == true`) still blocks
     concurrent ingress before releasing the swap lock—never inside `acquireSwap`. If
     `applyTranslation` or `on Upgrade` fails, the arena rolls back and all existing source bindings
     remain intact (`U-13`); once committed, queued items finish `UnknownSource` while profiles,
     fault latches, floors, unexpired defeaters, and reasons remain intact for operator rebind.
   - **Shared migration invariants across `M1`/`M2`/`M3` (`ML-3`, `DS-5`):**
     - `CalibrationRecord.calibration_epoch == Profile.reset_epoch` is **always** preserved (no
       predicate-scoped `calibration_epoch` bump that would desynchronize or wipe sibling predicates
       on the same source profile).
     - **Domain & `key_hash` update on `M1`–`M3` (`DS-R2-1`):** `kPolicyDomain` on the policy master
       (`compiler.cpp:3224`) is the immutable predicate identity (`predicate`), distinct from
       `binding.domain` / `obs.domain` / `CalibrationRecord.domain`
       (`predicate + "/" + arity + "@" + policyHash`, `agent_executor.cpp:3852-3854`). Because every
       `M1`–`M3` change alters `policyHash`, opening the new active-epoch `CalibrationRecord` sets
       `CalibrationRecord.domain = predicate + "/" + arity + "@" + new_policyHash` and recomputes
       `CalibrationRecord.key_hash` via `calibrationKeyHash(...)` over
       `(principal, predicate, new_domain, calibration_epoch, new_model_epoch, new_feature_schema)`
       so `rtCalibFind` (`epistemic_emit_calibration.cpp:79`) matches post-`D3`-rebind observations
       (keeping migrated `DefeaterRecord`s, retired chain, `R_g`/`N_g`, and `M3(b)` projected state
       active).
     - Whenever a new `CalibrationRecord` is opened at `model_epoch + 1` or `feature_schema + 1`,
       the translator **migrates all unexpired `DefeaterRecord`s** (after bounded lazy expiry
       against `H_def = max(max_age, feedback_horizon)`) **and the retired observation chain**
       (`calibrationRecord + d.epistemic`) onto the new active-epoch `CalibrationRecord` so a
       refuted observation can never be replayed across a `Migratable` upgrade
       (`DefeatedObservation` preserved), decrements `EpistemicLedgerCounter.entries` by reclaimed
       prior-epoch entries, and carries `gate_rejected` / `gate_events` (`R_g`/`N_g`).
   - **M1 — Policy parameter / hyperparameter change** (same `signature`, `kPolicyDomain`, `model`,
     `features`, `native_model`, `native_model_version`): Includes `eta0`, `lambda_reg`,
     `weight_clip`, `feature_clip`, `feature_floor`, `warmup_labels`, `abstain_min_labels`,
     `abstain_margin`, `native_timeout`, and Beta/arbitration policy parameters. Bumps
     **`model_epoch -> model_epoch + 1`** (keeping `calibration_epoch == profile.reset_epoch`),
     populates `CalibrationRecord.domain = predicate + "/" + arity + "@" + new_policyHash` and
     recomputed `key_hash`, opens the new `CalibrationRecord` with
     `(alpha, beta) = (new_prior_alpha, new_prior_beta)`, empty `record.ledger`, `label_count = 0`,
     `sgd_label_count = 0`, fresh untrained
     `weights`/`bias`/`normalizer`/`normalizer_frozen = false` and reset `preq_sgd_loss = 0.0`,
     `preq_sgd_loss_comp = 0.0`, `preq_beta_loss = 0.0`, `preq_beta_loss_comp = 0.0`,
     `preq_weight = 0.0`, `preq_weight_comp = 0.0`, `preq_count = 0` (omitting optional `init_*`
     anchor fields, `0` cells), carried `R_g`/`N_g`, updated `CalibrationRecord.policy_view`, and
     migrated unexpired `DefeaterRecord`s + retired observation chain. Prior-`model_epoch`
     observations become ineligible for scoring/training (`ExpiredLabel`), while `dedup` and floors
     remain intact (`U-11`).
   - **M2 — Model or native inference config change** (`beta_reputation <-> online_sgd`, or
     `native_model` / `native_model_version` change): Bumps `model_epoch -> model_epoch + 1` (and
     `feature_schema -> feature_schema + 1` when switching `beta_reputation <-> online_sgd`, per
     `I5-D §3.2`). Populates
     `CalibrationRecord.domain = predicate + "/" + arity + "@" + new_policyHash` and recomputed
     `key_hash`, opens the new `CalibrationRecord` with `(alpha, beta) = (prior_alpha, prior_beta)`,
     empty `record.ledger`, `label_count = 0`, `sgd_label_count = 0`, fresh untrained SGD/normalizer
     state with reset `preq_* = 0.0`, `preq_*_comp = 0.0`, `preq_count = 0` (omitting `init_*`, `0`
     cells), carried `R_g`/`N_g`, updated `policy_view`, and migrated unexpired `DefeaterRecord`s +
     retired observation chain. Cancels/expires pending native completions
     (`NativeCompletionStale`), expires pending labels (`ExpiredLabel`), and **preserves** fault
     latches, operator/device/evidence reasons, `R`/`N`, `R_g`/`N_g`, and replay floors (`8.2-R3b`).
   - **M3 — Feature schema evolution** (`policy.features` changed,
     `feature_schema -> feature_schema + 1`):
     - **(a) `NewEpochWithPriors`:** Bumps `feature_schema -> feature_schema + 1` and
       `model_epoch -> model_epoch + 1`; populates
       `CalibrationRecord.domain = predicate + "/" + arity + "@" + new_policyHash` and recomputed
       `key_hash`; resets `(alpha, beta) = (prior_alpha, prior_beta)`, empty `record.ledger`,
       `label_count = 0`, `sgd_label_count = 0`, fresh untrained normalizer/weights/bias with reset
       `preq_* = 0.0`, `preq_*_comp = 0.0`, `preq_count = 0` (omitting `init_*`, `0` cells); carries
       `R_g`/`N_g`; migrates unexpired `DefeaterRecord`s + retired observation chain; keeps
       latches/floors/history. **Mandatory whenever new features are added OR `native_model` /
       `native_model_version` changes.**
     - **(b) `TypedProjection`:** Restricted strictly to **pure renames, reorders, and subsets**
       (`new_name <- old_name` only; **forbids `constant(...)` added coordinates** so frozen
       normalizers never suffer `m2 = 0` / `std = feature_floor` division spikes or `scale == 0.0`
       scoring DoS; **forbidden if `native_model` or `native_model_version` changed**). Bumps
       `feature_schema -> feature_schema + 1`, populates
       `CalibrationRecord.domain = predicate + "/" + arity + "@" + new_policyHash` and recomputed
       `key_hash`, resets `record.ledger = []`, `label_count = 0`, `sgd_label_count = 0`,
       `(alpha, beta) = (prior_alpha, prior_beta)`, and all seven prequential fields
       (`preq_sgd_loss = 0.0`, `preq_sgd_loss_comp = 0.0`, `preq_beta_loss = 0.0`,
       `preq_beta_loss_comp = 0.0`, `preq_weight = 0.0`, `preq_weight_comp = 0.0`,
       `preq_count = 0`), decrements `EpistemicLedgerCounter.entries`, migrates unexpired
       `DefeaterRecord`s + retired chain, and marks old-schema observations obsolete for unprojected
       replay (`ML-3`, `DS-9`):
       - **If `old.normalizer_frozen == false`:** Opens the new record with
         `normalizer_frozen = false`, `normalizer = []`, `weights = [0.0, ...]`, `bias = 0.0`, and
         **no** `init_*` anchor fields (`0` cells); normal warm-up runs from `0`.
       - **If `old.normalizer_frozen == true` (`NEW-1`):** Copies bit-equal `Double` `weights` and
         `NormalizerSlot` (`mean`, `scale`, validating `scale >= policy.feature_floor > 0`) for
         projected coordinates, copies `bias` bit-equal, carries `normalizer_frozen = true`, and
         mints the three optional `Carried` anchor fields on `CalibrationRecord` (registered in
         `OwnedStructure` / `ownsCalibField`, `§6.4`): **`init_weights`** (bit-equal copy of
         projected `weights`, `2 + F` cells, pure `ValueKind::Double` empty `textOf`),
         **`init_bias`** (bit-equal copy of `bias`, `2` cells, empty `textOf`), and
         **`init_sgd_step`** (`old.init_sgd_step.value_or(0) + old_effective_sgd_count`, where
         `old_effective_sgd_count` is `old.sgd_label_count` under `native_model` or
         `old.label_count` otherwise, `2` cells, empty `textOf`)—total `6 + F` anchor cells (`10`
         cells at `F = 4`, `22` cells at `F = 16`, `0` cells otherwise).
       - **`ledgerApply` post-`M3(b)` replay rule (`NEW-1`):** Whenever `normalizer_frozen == true`
         and `init_weights` is present, `ledgerApply` **skips** the `warmup_labels` normalizer refit
         (never overwriting `record.normalizer` or unfreezing on `< warmup_labels` full replay),
         initializes both incremental steps and `predecessor` / `#alt:` full replay from
         `(init_weights, init_bias)` at step `n = init_sgd_step + sgd_idx` (where `sgd_idx` indexes
         SGD-eligible entries `0 .. sgd_total - 1`), and accumulates `preq_*` + `preq_*_comp` from
         `sgd_idx >= 0` against `(alpha_before, beta_before)`. Query `use_sgd` still requires
         `sgd_total >= policy.abstain_min_labels` (`record.sgd_label_count` under `native_model`)
         plus `W_preq > 0.0` and `(L_beta - L_sgd) >= policy.abstain_margin * W_preq`, so projected
         weights must re-earn `abstain_min_labels` / `abstain_margin` over fresh post-projection
         labels before overriding Beta. Subsequent `Reset` / Drift / `M1` / `M2` / `M3(a)` omit
         `init_*` (`0` cells).
   - **M4 — Shape version hop (`N -> N+1`):** `TranslatorRegistry` (`epistemic_shape.hpp:49`) maps
     `(fromShape, toShape)` pairs to typed migrator routines
     (`registerMigrator(fromShape, toShape, fn)`). `hasTranslatableEpistemicState` checks
     `registry.canTranslate(*probe.shape, currentShape)`. Unregistered shape hops refuse
     `TransferCode::UnknownShapeVersion` / `NoTranslator`.
1. **`Incompatible{part}` (always refused, never migrated):**
   - `PredicateArity`, `PredicateParameterType`, `PredicateKeyPositions` ->
     `TransferCode::PredicateIncompatible` (`detail.subject = part`).
   - `kPolicyDomain` changed (`old_policy_domain != new_policy_domain` on policy master, distinct
     from `binding.domain` `@policyHash`) -> `TransferCode::PredicateIncompatible`
     (`detail.subject = "domain"`, `DS-5`).
   - `RemovedPredicate` on an arbitrated or bound predicate -> `TransferCode::PredicateRemoved`.
   - `frame` or `units` mismatch on a continuous predicate -> `TransferCode::PredicateIncompatible`
     (`detail.subject = "frame" | "units"`).
   - Plain-to-arbitrated upgrade when legacy unprovenanced `d.clause`/`d.source` facts already exist
     -> `TransferCode::PredicateIncompatible` (`detail.subject = "unprovenanced_legacy_facts"`,
     `2.1-23`).
   - `PolicyEncodingChanged` -> `TransferCode::PolicyEncodingChanged` (**always refused**, zero
     backwards-compatibility reader/migrator, `ML-4`, `DS-9`).
   - Active intention rank (`d.intention` non-empty) -> `TransferCode::ActiveIntention`
     (`ActorError::ExecutionFailed`, `O1(b)`).

### 5.2 Three-pass translation order proof across I1–I6 (`U-5`, `U-6`, `U-7`, `U-13`, `DS-5`)

`Copier::run` (`epistemic_translate.cpp:740`) executes four concrete steps implementing P19's three
logical passes over the single `old -> new` `CellRef` map `map_` (seeded by the generic copier with
clauses and supports):

1. **Pass 0 (Agent-rank records on `agent + d.epistemic`, excluding `EpistemicShape` &
   `EpistemicStateVersion`):** Copies `EpistemicAudience`, `EpistemicClockLineage`,
   `EpistemicTurnCounter`, `EpistemicLedgerCounter`, `EpistemicDefeaterCounter`,
   `EpistemicDriftFloor`, `VerificationTokens`, `VerifyActorIdentity`, `VerifyIssuerState`,
   `VerifyIssuerFloor`, `VerifyJournalEntry`, `VerifyQueueEntry`, `VerifyPendingRecord`, and
   `VerificationVersion` (`I5-D §§5.2, 6.3`, `DS-5`). `EpistemicShape` and `EpistemicStateVersion`
   are `Fate::Derived` and never copied (`probeEpistemicState` and `epistemicStateDigest` skip
   them).
1. **Pass 1 (Profiles, health, dependence groups, keyed calibrations & ledger heads first — `U-5`,
   `8.2-5b`):** Copies every `Profile` on `agent + d.trust`, constructs `profile.views` (`d.clone`
   chain), copies all profile fields (`scalars`, `liveness` \[`Carried` on both `Resume` (rebased on
   first control turn) and `Upgrade` per `epistemic_translate_registry.cpp:418-426`\], `streams`,
   `dedup`, `health_scalars`, `report_floor`, `reasons`, `actions`, `profile_gate_counters`), copies
   every `CalibrationRecord` on `profile + d.epistemic` (including 6-tuple key, `alpha`, `beta`,
   `label_count`, `sgd_label_count`, `next_ordinal`, `ledger_cells`, `counted_codes_version`,
   `gate_*`, `weights`, `bias`, `normalizer`, `normalizer_frozen`, `preq_*`, `preq_*_comp`, optional
   post-`M3(b)` `init_weights`/`init_bias`/`init_sgd_step`, active `LabelLedgerEntry` list with
   `native_ready`, and `defeaters` `DefeaterRecord` list) plus `calibrationRecord + d.epistemic`
   retired observation chain, and copies `dependence_group_epoch` + `dependence_groups` on
   `predicate + d.epistemic`.
1. **Pass 2 (Clauses, supports, observations, clone relinks & tokens — `U-6`):** Copies every
   `ObservationRecord` on `support + d.epistemic` and retired chain in exact rank order, preserving
   `obs_id`, `status`, `verdict`, `pinned`, `health*`, `variance`, `model*`, `calibration_epoch`,
   `feature_schema`, `features`, `native_status`, `native_model*`, `frozen`,
   `counted_codes_version`, and signed times. Splices `obs.profile` (`d.clone`) onto the mapped
   `Profile` chain, splices `CalibrationRecord.policy_view` (`d.clone`) onto the new
   `EpistemicPolicy` master, and runs the **post-Pass-2 `d.clone` relink pass** for
   `DependenceGroup.members`, `LabelLedgerEntry.evidence_link`, and
   `VerifyJournalEntry.evidence_link` onto `VerificationVersion` (`V-D` `DIST-9`; `DefeaterRecord`
   holds scalar `evidence_ref` only and zero `d.clone` edges per `I5-D` Rev 2 `AV-3`).
1. **Pass 3 (Edge audit, bit-exactness & composed rollback — `U-7`, `U-13`):** Verifies every cell
   in `made_` has 1-to-1 mapped edges across
   `(d.vars, d.values, d.grab, d.step, d.clone, d.epistemic)` and exact
   `made_.size() - start == plan.cells`. All `Double` values are copied via raw `valueBits`
   (`std::bit_cast<uint64_t>`), guaranteeing bit-for-bit equality across multi-version hops without
   floating-point re-parsing. On live upgrade, any failure in `applyTranslation` **or** in the
   program's `on Upgrade` hook rolls back both the translated overlay and `on Upgrade` together
   (`U-13`).

### 5.3 Coverage oracle audit and 3-pass full-bound parity (`8.2-R2`)

- **Coverage oracle:** `tools/check-translator-coverage.py` extends `FIELD_PREFIXES` with every
  prefix across I4–I6 (`kCalib`, `kLedger`, `kGroup`, `kToken`, `kVerify`, `kDefeater`,
  `kNormalizer`, `kDrift`, `kNative`) and passes with 0 unregistered dimensions or ABI field
  constants across `apps/common/xanadu/vagent/runtime/`.
- **3-Pass Full-Bound Lifecycle Parity Test (`8.2-R2`, `T2`):**
  1. Populate an arbitrating actor to active bounds (`11` sources at `F_ref = 4` or `6` sources at
     `F_max = 16`, `4` records/source, `256` ledger entries with both `native_ready = true` and
     `Locked` `native_ready = false`, `256` verification versions, `32` tokens, `16` journals, `8`
     pending verifications, `online_sgd` weights/normalizer, bounded defeaters, completed native
     `obs.features`, active fault latch + operator/device/evidence reasons).
  1. **Pass 1 (`ingest + verify + native_complete + query`):** Record `truest`/`ranked`/`consensus`
     outcomes, `epistemicStateDigest(..., DigestMode::ModuloClock)`, and all double bit-patterns.
  1. **Pass 2 (`checkpoint -> resume`):** Assert `DuplicateLiveResume` refuses second resume; verify
     carried state, `epistemicStateDigest`, double bits, and query decisions are bit-equal to Pass 1
     (modulo `HostState` clock rebase), and verify retained floors/dedup/defeaters reject replay.
  1. **Pass 3 (`live upgrade`):** Perform both an unchanged-policy schema upgrade and a `Migratable`
     epoch/feature upgrade (plus an injected `on Upgrade` failure rollback check); assert
     same-policy decisions and double bits match Pass 1/2, migrated upgrades revoke bindings (`D3`),
     keep latches/floors/reasons/unexpired defeaters (`8.2-R3b`), expire old labels/completions
     (`U-11`), stay `<= 32 KiB` upgrade scratch (`distinctTextBytes`), and pass
     `AFullEpistemicBudgetStillCheckpoints` (`< 65,536` value ops).

______________________________________________________________________

## 6. Refusals, settings, cell census, registry rows, and acceptance tests

### 6.1 Complete `I6` and `T2` refusal vocabulary

| Code / Turn result                                            | Channel / Layer               | Slice          | Meaning / health rule                                                                                           |
| ------------------------------------------------------------- | ----------------------------- | -------------- | --------------------------------------------------------------------------------------------------------------- |
| `InvalidEpistemicPolicy`                                      | Static checker / load         | `I6-1`         | `native_model` under `beta_reputation`, empty `features`, missing `native_model_version`, bad `native_timeout`  |
| `ImpureRankedBody` / `EpistemicInReadOnly`                    | Static checker                | `I6-1`         | Native model effect invoked inside `ranked` body or read-only `answer`/guard                                    |
| `NativeCapacityExceeded`                                      | Host stage (`stageNative*`)   | `I6-1`         | Global (`32`), per-actor (`8`), or per-source (`4`) in-flight cap reached; zero health charge                   |
| `NativeEffectAlreadyInFlight`                                 | Host stage (`stageNative*`)   | `I6-1`         | Duplicate stage for `(principal, predicate, domain, obs_id)` already in `state.nativeInFlight`                  |
| `NativeSkillUnbound` / `NativeSkillUnkeyedRefused`            | Host `HostBindings::start`    | `I6-1`         | Qualified `native_model` skill unbound, or unkeyed `NativeSkill::start()` attempted; zero health charge         |
| `NativeModuleDigestMismatch`                                  | `NativeHostSupervisor`        | `I6-1`         | Staged `.so`/lib SHA-256 or guest `Ready` payload mismatches pinned binding digest; zero health charge          |
| `NativePayloadTooLarge`                                       | Host stage / ring decode      | `I6-1`         | Input `> epistemic_native_max_input_bytes` or output `> epistemic_native_max_output_bytes`                      |
| `NativeTimeout`                                               | Host steady deadline          | `I6-1`         | Exceeded `effective_timeout_ms`; sends `CancelEffect` (and `terminate()` past kill grace); zero health charge   |
| `NativeWorkerCrashed`                                         | `NativeHostSupervisor`        | `I6-1`         | Worker exited/signalled or violated Ring A/B protocol; respawns clean worker; zero health charge                |
| `NativeInvalidOutput`                                         | Host completion pre-check     | `I6-1`         | Non-finite (`NaN`/`Inf`), `\|v\| > 1e150`, wrong vector arity (`!= len(features)`), or malformed binary payload |
| `StaleNativeCompletion` / `ExpiredNativeCompletion`           | `featureCompletionEntry` (IR) | `I6-1`, `I6-2` | Any 10-tuple key / `model_id` / `model_version` mismatch or `obs.status != "current"`                           |
| `NativeLockedByLabel`                                         | `featureCompletionEntry` (IR) | `I6-1`         | Late completion arrived after delayed label already trained Beta (`obs.native_status == "Locked"`)              |
| `CheckpointRefusal::EffectInFlight`                           | `AgentExecutor::checkpoint`   | `I6-2`         | Refuses checkpoint when `!state.nativeInFlight.empty()`                                                         |
| `NotQuiescent{subject:"nativeInFlight"}`                      | `QuiescenceReport::firstBusy` | `I6-2`         | Blocks `acquireSwap` until `upgradeQuiescing` drains or cancels/settles `state.nativeInFlight`                  |
| `PredicateIncompatible` / `PolicyChanged` / `ActiveIntention` | `TransferRefusal`             | `T2`           | Unregistered, invalid migration plan, `Incompatible{part}`, or populated `d.intention` rank                     |

### 6.2 Settings (`epistemic_limits.hpp`, `system_docs.*`)

| Setting (`vagent.epistemic_…`) | Default     | Domain / Cross-field constraint                                        | Slice  |
| ------------------------------ | ----------- | ---------------------------------------------------------------------- | ------ |
| `native_inflight_cap`          | `32`        | Int in `[1, 512]` global in-flight native model calls                  | `I6-1` |
| `native_actor_inflight_cap`    | `8`         | Int in `[1, native_inflight_cap]` (max `128`) per actor                | `I6-1` |
| `native_source_inflight_cap`   | `4`         | Int in `[1, native_actor_inflight_cap]` (max `32`) per source          | `I6-1` |
| `native_timeout_ms`            | `500`       | Int in `[10, 30000]` steady-clock ms default when policy omits timeout | `I6-1` |
| `native_min_timeout_ms`        | `10`        | Int in `[1, native_timeout_ms]` (max `5000`) runtime lower clamp       | `I6-1` |
| `native_max_timeout_ms`        | `30000`     | Int in `[native_timeout_ms, 30000]` runtime upper clamp                | `I6-1` |
| `native_kill_grace_ms`         | `100`       | Int in `[10, 5000]` steady-clock ms grace after `CancelEffect`         | `I6-2` |
| `native_max_input_bytes`       | `16384`     | Int in `[256, 49152]` (`<= 48 KiB`, leaves `>= 16 KiB` frame margin)   | `I6-1` |
| `native_max_output_bytes`      | `4096`      | Int in `[128, 16384]`                                                  | `I6-1` |
| `native_memory_bytes`          | `536870912` | Int in `[16777216, 4294967296]` (`512 MiB` default `RLIMIT_AS`)        | `I6-1` |
| `native_frames_per_wake`       | `32`        | Int in `[1, 128]` max `RingB` frames polled per pump wake              | `I6-1` |
| `native_completions_per_wake`  | `4`         | Int in `[1, 64]` completion VM turns drained per wake                  | `I6-1` |

### 6.3 Reconciled cell budget census (`vagent.epistemic_cells = 24,576`)

Anchored directly on `I5-D` Rev 2 `§6.3`'s reconciled `15,378`-cell saturated reserve (`ML-5`,
`DS-6`, `NEW-1`: `1,145` fixed headers/lineage/policy/tokens + `5,502` `V-D` verification + `91`
`EpistemicDefeaterCounter`/`EpistemicDriftFloor` + `1,216` `64` `DefeaterRecord`s at `19`
cells/record = `7,954` non-ledger base, plus `256` ledger entries):

| Mode / Feature width                                                    | Fixed + Verif + Defeater + Ledger reserve            | Policy master | Per-source cost (`4` obs/source)                             | Max active sources (`<= 24,576`)              |
| ----------------------------------------------------------------------- | ---------------------------------------------------- | ------------- | ------------------------------------------------------------ | --------------------------------------------- |
| **Default (`native_model` absent, `beta_reputation`)**                  | `13,842` (`7,954 + 256 × 23`)                        | `0`           | `671` (`669` `I4-D2` + `2` `defeaters` head)                 | **`15`** (`23,907 <= 24,576`, `669` headroom) |
| **`online_sgd` non-native (`F_ref = 4`, `I5-D` Rev 2 `§6.3`)**          | `15,378` (`7,954 + 256 × 29`)                        | `0`           | `733` (`669 + 2 + 46` SGD/norm/preq + `16` obs)              | **`12`** (`24,174 <= 24,576`, `402` headroom) |
| **`native_model` + `online_sgd` (`F_ref = 4`)**                         | **`15,890`** (`15,378 + 256 × 2` for `native_ready`) | `+6`          | **`767`** (`733 + 2` `sgd_label_count` + `32` `4×8` native)  | **`11`** (`24,333 <= 24,576`, `243` headroom) |
| **`native_model` + `online_sgd` (`F_ref = 4`, post-`M3(b)` anchored)**  | **`15,890`**                                         | `+6`          | **`777`** (`767 + 10` `init_weights`/`init_bias`/`init_sgd`) | **`11`** (`24,443 <= 24,576`, `133` headroom) |
| **`native_model` + `online_sgd` (`F_max = 16`)**                        | **`18,962`** (`15,890 + 256 × 12` for `+12` floats)  | `+6`          | **`887`** (`767 + 72` SGD/norm + `48` obs floats)            | **`6`** (`24,290 <= 24,576`, `286` headroom)  |
| **`native_model` + `online_sgd` (`F_max = 16`, post-`M3(b)` anchored)** | **`18,962`**                                         | `+6`          | **`909`** (`887 + 22` `init_weights`/`init_bias`/`init_sgd`) | **`6`** (`24,422 <= 24,576`, `154` headroom)  |

- Host `nativeInFlight`, `request_nonce`, and `NativeHostSupervisor` live in host C++ memory (`0`
  arena cells). `init_weights`, `init_bias`, and `init_sgd_step` consume `0` cells unless `M3(b)`
  `TypedProjection` ran with `normalizer_frozen == true`.
- `AFullEpistemicBudgetStillCheckpoints`: `24,443 × ~2 = ~48,886` epistemic ops + `~3,000` actor ops
  = `~51,886 < 65,536` checkpoint value ops.
- **Upgrade scratch budget (`<= 32 KiB`, `DS-6`, `NEW-3`):** With empty `textOf` on
  `ValueKind::Double` feature/init cells and matching `Copier::copyCell` / `distinctTextBytes`
  omission for empty or canonical `scalarValue(d).text` `Double` cells (`§4.2`), worst-case
  `distinctTextBytes + q.fixedBytes` stays inside `32,768 B` at both `F_ref = 4` (`11` sources) and
  `F_max = 16` (`6` sources), including post-`M3(b)` anchor scalars and updated `domain`/`key_hash`
  strings.

### 6.4 Translator registry and host-state additions (`epistemic_translate_registry.cpp`)

New `OwnedStructure` rows (where `N_I6` denotes the terminal shape version `kEpistemicShapeVersion`
introduced by `I6-1`, `>= 8` after `I5-5`'s `7`; using `where = "profile rank"` for
`CalibrationRecord` additions so `ownsCalibField` at `epistemic_translate_registry.cpp:842-846`
matches them directly without extra tags):

| `id`                          | `dimension`       | `where`            | `fields` (ABI constants)                                                                | `resume`  | `upgrade` | `since` |
| ----------------------------- | ----------------- | ------------------ | --------------------------------------------------------------------------------------- | --------- | --------- | ------- |
| `predicate.native_policy`     | `d.epistemic`     | `predicate master` | `kPolicyNativeModel`, `kPolicyNativeModelVersion`, `kPolicyNativeTimeout`               | `Derived` | `Derived` | `N_I6`  |
| `record.native_features`      | `d.vars`          | `record field`     | `kObsNativeStatus`, `kObsNativeModel`, `kObsNativeModelVersion`, `kObsNativeModuleHash` | `Carried` | `Carried` | `N_I6`  |
| `calibration.sgd_label_count` | `d.vars`          | `profile rank`     | `kCalibSgdLabelCount`                                                                   | `Carried` | `Carried` | `N_I6`  |
| `calibration.projected_init`  | `d.vars`/`d.grab` | `profile rank`     | `kCalibInitWeights`, `kCalibInitBias`, `kCalibInitSgdStep`                              | `Carried` | `Carried` | `N_I6`  |
| `ledger.native_ready`         | `d.vars`          | `ledger field`     | `kLedgerNativeReady`                                                                    | `Carried` | `Carried` | `N_I6`  |

New `HostStateRow` entries in `kHostState`:

| `name`                                                                   | `upgrade`                                                                          | `resume`                                                           |
| ------------------------------------------------------------------------ | ---------------------------------------------------------------------------------- | ------------------------------------------------------------------ |
| `nativeInFlight, nativeCompletionNonce`                                  | zero at quiescence (drained/cancelled and settled before swap, never transplanted) | lost; new host starts empty with fresh nonces                      |
| `NativeHostSupervisor` workers (`(audience, model, version)`) & SHA-256s | kept at host level; per-pid in-flight requests drained/cancelled first             | not carried; fresh supervisor and SHA-256 verification on new host |
| `native_effect_*` diagnostic counters                                    | kept                                                                               | lost with the executor                                             |

### 6.5 Slice acceptance tests (`I6-1`, `I6-2`, `T2`)

| Slice  | Test file & cases                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                         |
| ------ | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `I6-1` | `tests/xuzz/vagent_epistemic_native_test.cpp`: default-off pure-Vortex fallback; static refusal of `native_model` under `beta_reputation`, missing `native_model_version`, or `context:` mixing; compile-time `native_timeout` validation & host clamping; `Contention::Shared` + unkeyed `start()` refusal; `(principal, obs_id)` scoping & duplicate in-flight rejection; pre-`dlopen` & `Ready` SHA-256 mismatch fail-closed; Ring B `tail_b_published` replay attack & `tail_a > head_a` protocol violation detection; raw outputs > `feature_clip` preserved through Welford normalization (`ML-1`); `use_sgd` gated on `record.sgd_label_count >= policy.abstain_min_labels` (`Locked` labels excluded, `NEW-2`); non-finite / `\|v\| > 1e150` / arity / oversize / crash / timeout leave `R`/`N` untouched and transition `Pending -> Failed`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                      |
| `I6-2` | `tests/xuzz/vagent_epistemic_native_test.cpp`: per-`(actor_audience, model_id, model_version)` worker isolation (one slow actor does not abort another); non-blocking `CancelEffect` & timed-out entry retention until settle/reap; `Reset`, drift (`model_epoch + 1`), schema change (`feature_schema + 1`), `Isolate`/`Retire`, incarnation advance, and supersession cancel requests and purge both `PostBox` (`posts_->mutex`) & `state.hostEvents` (`DS-7`); `checkpoint()` refuses `EffectInFlight` (including during `EpistemicBudget` fallback); `upgradeQuiescing` drains/cancels `nativeInFlight` & purges both queues (`U-21`); zero flight table transplant; repeated epoch churn stays bounded in memory, latency, and cells.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                |
| `T2`   | `tests/xuzz/vagent_epistemic_translate_test.cpp`: `Migratable` `M1` (`model_epoch + 1` preserving `calibration_epoch == reset_epoch`), `M2`, and `M3` (`NewEpochWithPriors` & pure rename/reorder/subset `TypedProjection` resetting `preq_*`/`preq_*_comp`, rejecting `constant(...)`, minting `init_weights`/`init_bias`/`init_sgd_step` iff `normalizer_frozen == true`, and staying bit-equal across `predecessor` full replay & `use_sgd` abstention until `sgd_label_count >= abstain_min_labels`); `M1`–`M3` updating `CalibrationRecord.domain` (`@new_policyHash`) & `key_hash` so post-`D3`-rebind `rtCalibFind` matches migrated records; post-commit `D3` binding revocation leaving bindings intact on `applyTranslation`/`on Upgrade` failure (`U-13`) while keeping profiles/latches/floors/unexpired defeaters; `EpistemicMigrationPlan` pre-flight validation; `Incompatible{part}` refusals (arity, key positions, types, `kPolicyDomain`, `frame`, `units`, unprovenanced legacy facts, `PolicyEncodingChanged`); `ActiveIntention` refusal; `DefeaterRecord` Pass 0 + unexpired migration (scalar `evidence_ref`, zero `d.clone`); `tools/check-translator-coverage.py` clean across I1–I6; 3-pass full-bound parity (`11` sources @ `F = 4` & `6` @ `F = 16`, bit-equal doubles, `distinctTextBytes` canonical/empty `Double` parity across `Pass 2 resume -> Pass 3 upgrade`, `<= 32 KiB` scratch, `< 65,536` ops). |

______________________________________________________________________

## 7. Round 1 & Round 2 finding disposition (ML Gate & DIST/SEC)

### 7.1 Round 1 finding disposition (Rev 2)

| Finding | Reviewer | Severity | Disposition & Rev 2 section (reconciled in Rev 3)                                                                                                                                                                                                                                                                                                    |
| ------- | -------- | -------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `ML-1`  | ML Gate  | BLOCKING | Adopted. Removed pre-normalization `feature_clip` clamp in host pre-check (`§2.4`); added `\|v\| <= 1e150` raw overflow guard.                                                                                                                                                                                                                       |
| `ML-2`  | ML Gate  | BLOCKING | Adopted. Persisted `LabelLedgerEntry.native_ready` & `CalibrationRecord.sgd_label_count` (`§2.4`, `§6.4`), restricted `normalizer` updates to deterministic `ledgerApply`, and forbade mixing `context` with `native_model` (`§2.1`).                                                                                                                |
| `ML-3`  | ML Gate  | BLOCKING | Adopted with `DS-5`/`DS-9`. `M1` bumps `model_epoch` (preserving `calibration_epoch == reset_epoch`), includes `feature_floor`, and resets new-epoch `CalibrationRecord` (`§5.1`); `M2` specifies full reset + carried `R_g`/`N_g`; `M3(b)` forbids `constant(...)`, resets `preq_*`/`sgd_label_count`/ledger, and migrates defeaters.               |
| `ML-4`  | ML Gate  | MAJOR    | Adopted with `DS-9`/`DS-10`. Pinned `kPolicyEncoding = "vagent-policy-4"` with old readers deleted (`§2.1`, `§5.1`), decoupled compile-time `native_timeout` bounds (`§2.1`), and added `decodePolicy` to `I6-1` (`§1.1`, `§2.1`).                                                                                                                   |
| `ML-5`  | ML Gate  | MAJOR    | Adopted with `DS-6`. Reconciled `F_max = 16` `+3,072` ledger cells and `I5-D` Rev 2's `15,378` reserve (`18,962` reserve -> `6` active sources at `F_max = 16`, `11` at `F_ref = 4`, `§6.3`).                                                                                                                                                        |
| `ML-6`  | ML Gate  | MINOR    | Adopted. Added `"Locked"` to the Beta-fallback set and gated query SGD scoring strictly on `obs.native_status == "Completed"` (`§2.4`).                                                                                                                                                                                                              |
| `ML-7`  | ML Gate  | MINOR    | Adopted. Routed `NativeInvalidOutput`, oversize response, and `NativeWorkerCrashed` to zero-cell `Pending -> Failed` (and timeout/cancel to `Pending -> Expired`) without `rtBumpStateVersion()` (`§2.4`).                                                                                                                                           |
| `DS-1`  | DIST/SEC | BLOCKING | Adopted. Authoritative `tail_b` in host-private memory (`tail_b_published` shadow only), strict ring bounds/monotonicity validation, and `epistemic_native_frames_per_wake` bound (`§3.1`, `§3.2`, `§6.2`).                                                                                                                                          |
| `DS-2`  | DIST/SEC | BLOCKING | Adopted. Host SHA-256 computation in `stageModule()`, pre-`dlopen` hashing in `loader.cpp`, fail-closed `Ready` digest check in `spawn()`, and digest pinning on `NativeModelBinding` (`§2.2`, `§3.1`).                                                                                                                                              |
| `DS-3`  | DIST/SEC | BLOCKING | Adopted. Per-`(actor_audience, model_id, model_version)` worker isolation, non-blocking guest `CancelEffect` thread/token, retained `nativeInFlight` entries until settle/reap, and `RingA` failure rollback (`§2.2`, `§3.1`, `§4.2`).                                                                                                               |
| `DS-4`  | DIST/SEC | BLOCKING | Adopted. Principal-scoped `evaluate_features(predicate, principal, obs_id, input_payload)` lookup and `(principal, predicate, domain, obs_id)` deduplication (`NativeEffectAlreadyInFlight`, `§2.2`, `§6.1`).                                                                                                                                        |
| `DS-5`  | DIST/SEC | BLOCKING | Adopted with `ML-3`. Added `EpistemicDefeaterCounter` & `EpistemicDriftFloor` to Pass 0 (`§5.2`, scalar `evidence_ref` only per `I5-D` Rev 2 `AV-3`); preserved `calibration_epoch == reset_epoch` via `model_epoch + 1` on `M1`, migrated unexpired `DefeaterRecord`s + retired chains on `M1`–`M3`, and rejected `kPolicyDomain` changes (`§5.1`). |
| `DS-6`  | DIST/SEC | BLOCKING | Adopted with `ML-5`. Recomputed `§6.3` from `I5-D` Rev 2's `15,378` reserve (`11` @ `F=4`, `6` @ `F=16`), stored pure `ValueKind::Double` feature cells with empty `textOf`, and skipped redundant float text interning in `Copier::copyCell` & `distinctTextBytes` (`§4.2`, `§6.3`).                                                                |
| `DS-7`  | DIST/SEC | MAJOR    | Adopted. Purged `featureCompletionEntry` from both `PostBox` (`posts_->mutex`) and `state.hostEvents` in `cancelNativeInFlight` and on all epoch fences, and specified executor-thread-only `state.nativeInFlight` ownership (`§4.1`, `§4.2`).                                                                                                       |
| `DS-8`  | DIST/SEC | MAJOR    | Adopted with `ML-2`. Retained `nativeInFlight` entry until `featureCompletionEntry` (or zero-cell fallback settlement) commits (`§2.4`) and persisted `LabelLedgerEntry.native_ready` (`§2.4`, `§6.4`).                                                                                                                                              |
| `DS-9`  | DIST/SEC | MAJOR    | Adopted with `ML-3`/`ML-4`. Removed `PolicyEncodingChanged` migrator exception (`§5.1`), added pre-flight `EpistemicMigrationPlan` validation, forbade `constant(...)` coordinates in `TypedProjection` (keeping `scale >= feature_floor > 0`), and reset `preq_*`/`preq_*_comp` on `M3` (`§5.1`).                                                   |
| `DS-10` | DIST/SEC | MAJOR    | Adopted with `ML-4`. Static validation against compile-time `epistemic_limits.hpp` constants, deterministic `canonicalPolicy()` encoding, and runtime `EpistemicLimits` clamping at host dispatch (`§2.1`, `§6.2`).                                                                                                                                  |
| `DS-11` | DIST/SEC | MINOR    | Adopted. Bound `NativeModelBinding` with `Contention::Shared` & refused unkeyed `start()` (`§2.2`), aligned `"current"`/`"retired"` literals (`§2.2`, `§2.4`, `§4.1`, `§6.1`), and tightened atomic `0700`/`0500` staging without `/tmp` fallback (`§3.1`).                                                                                          |

### 7.2 Round 2 finding disposition (Rev 3)

| Finding   | Reviewer  | Severity | Disposition & Rev 3 section                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                       |
| --------- | --------- | -------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `NEW-1`   | ML Gate   | BLOCKING | Adopted. Added optional `Carried` `CalibrationRecord` anchor fields `init_weights`, `init_bias`, `init_sgd_step` (`<= 10` cells @ `F=4`, `<= 22` @ `F=16`; `0` cells otherwise) minted only by `M3(b)` `TypedProjection` when `normalizer_frozen == true`; specified `ledgerApply` warm-up-refit skip, replay from `(init_weights, init_bias)` at `n = init_sgd_step + sgd_idx`, `preq_*`/`preq_*_comp` accumulation from `sgd_idx >= 0`, `use_sgd` gating on `sgd_label_count >= abstain_min_labels`, `OwnedStructure`/`ownsCalibField` registration, and `<= 24,576`-cell budget verification (`§2.4`, `§5.1`, `§6.3`, `§6.4`). |
| `NEW-2`   | ML Gate   | MINOR    | Adopted. Explicitly specified `epistemic-scope-1` `use_sgd` reads `record.sgd_label_count >= policy.abstain_min_labels` whenever `policy.native_model` is enabled (`§2.4`, `§6.5`).                                                                                                                                                                                                                                                                                                                                                                                                                                               |
| `NEW-3`   | ML Gate   | MINOR    | Adopted with `DS-R2-3`. Updated both `Copier::copyCell` (`epistemic_translate.cpp:839-879`) and `distinctTextBytes` (`epistemic_translate.cpp:301-343`) to omit empty/canonical `ValueKind::Double` text (`§4.2`), and clarified `§2.1` `native_timeout` as `"refused if native_model is absent"`.                                                                                                                                                                                                                                                                                                                                |
| `DS-R2-1` | DIST/SEC  | BLOCKING | Adopted. Separated immutable `kPolicyDomain` from `binding.domain`/`obs.domain`/`CalibrationRecord.domain` (`predicate + "/" + arity + "@" + policyHash`); `M1`–`M3` populate new active-epoch `CalibrationRecord.domain` with `@new_policyHash` and recompute `key_hash` so `rtCalibFind` matches post-`D3`-rebind observations (`§2.3`, `§5.1`, `§6.5`).                                                                                                                                                                                                                                                                        |
| `DS-R2-2` | DIST/SEC  | MAJOR    | Adopted. Moved `D3` source binding revocation from inside `acquireSwap` to post-commit (after `found->second.swap(candidate)` at `agent_executor.cpp:6674`, under `SwapGate` `swapping == true`), preserving `U-13` rollback on `applyTranslation`/`on Upgrade` failure (`§5.1`, `§6.5`).                                                                                                                                                                                                                                                                                                                                         |
| `DS-R2-3` | DIST/SEC  | MINOR    | Adopted with `NEW-3`. Both `Copier::copyCell` and `distinctTextBytes` omit interning/counting `textOf` for `ValueKind::Double` cells when `textOf` is empty or canonical `scalarValue(d).text` (preserving `Hasher::rendered` parity for non-canonical user scalars; updated stale `679-691` ref to `839-879`, `§4.2`).                                                                                                                                                                                                                                                                                                           |
| `DS-R2-4` | DIST/SEC  | MINOR    | Adopted. Replaced `ingress_->mutex` with `posts_->mutex` (`PostBox::mutex`, `agent_executor_internal.hpp:245`) for `PostBox` enqueue/purge synchronization (`§4.1`, `§4.2`, `§6.5`).                                                                                                                                                                                                                                                                                                                                                                                                                                              |
| `I5-R2`   | Cross-doc | —        | Aligned with `i5-design.md` Rev 2: removed `DefeaterRecord.evidence_link` (`§1.2`, `§5.2`, `§6.5`, `§7.1`), renamed `DriftFloor` -> `EpistemicDriftFloor` (`§1.2`, `§5.2`, `§6.3`, `§7.1`), reconciled `preq_*_comp` resets (`§5.1`, `§5.2`), and recomputed `§6.3` on `I5-D` Rev 2's `15,378` reserve (`15,890` @ `F=4`, `18,962` @ `F=16`; `767`/`887` base/source, `777`/`909` post-`M3(b)`).                                                                                                                                                                                                                                  |
