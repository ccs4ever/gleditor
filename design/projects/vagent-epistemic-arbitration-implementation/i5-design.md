# I5-D: defeaters, features, online SGD and drift epochs (`I5-2`..`I5-5`)

**Status: Accepted (Revision 3, 2026-12-20, ML Gate PASS & ARCH/VM+NUM PASS).** Iteration 5 Design
(`I5-D`) for Milestone M7 ([remaining-plan.md](remaining-plan.md) §4.4–§4.5: `I5-2`, `I5-3`, `I5-4`,
`I5-5`). Revision 2 closes all 19 Round 1 findings (`ML-1`..`ML-8` from ML Gate; `AV-1`..`AV-11`
from ARCH/VM + NUM; disposed in §7.1); Revision 3 closes all 3 Round 2 confirmation findings
(`AV-R2-1`, `AV-R2-2`, `ML-R2-1`; disposed in §7.2), confirming ARCH/VM+NUM PASS and ML Gate PASS (0
open findings). Cross-consistent with accepted [I4-D1 rev 2](i4-d1-design.md), accepted
[I4-D2 rev 2](i4-d2-design.md), [V-D rev 2](v-design.md), [I6-D rev 2](i6-design.md), and
[I3-3D rev 2.1](i3-3-design.md). Authorizes Milestone M7 implementation (`I5-2`..`I5-5`). Spec
authority: [P19 v1.5](../../vagent-dynamic-source-weighting-and-epistemic-arbitration.md) §§2.1–2.2,
3.3–3.4, 4, 5.4, 6.2–6.3, 8.1–8.2. Rulings applied: `D1`, `D2`, `O2`, `O3`, `O7`, `P2-1`, `P2-4`,
`P2-5`, `F14`, `R3-11`, `A22`–`A24`, and `I4-D2` §8 (`m7`, `m8`, `frozen`).

______________________________________________________________________

## 1. Scope, authority and seams with `I4-D1`, `I4-D2` and `V-D`

`I5-D` specifies the four M7 implementation slices (`I5-2`, `I5-3`, `I5-4`, `I5-5`), closing 41 open
rows in [traceability.md](traceability.md) (`I5-2`: 9, `I5-3`: 10, `I5-4`: 15, `I5-5`: 7) plus the
arbitrated revision-route note `X-22`. It introduces zero C++ model evaluation, zero hidden
side-table learning state, and zero changes to `CompactOpNode`, store formats, or 64 KiB Merkle
pieces.

| Item        | Decision                                                                                                                                                                                                                              | Section |
| ----------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------- |
| Defeaters   | `y = 0` performs 1D rank excision of `support_S`, preserves sibling supports, creates a `19`-cell `DefeaterRecord` on `CalibrationRecord.defeaters`, restores eligible observations, and clears/replays `#alt:` on `predecessor`.     | §2      |
| Features    | `Assert` gains `with context: { feat: agent_float_var }`; closed 4-entry built-in set (`health_fraction` gated by `m7`); max-abs scaled T0 normalizer frozen at `warmup_labels`; strict `PolicyChanged` in `I5-3` (`T2` migrates).    | §3      |
| Online SGD  | Split pure-arithmetic `EpistemicOpEmitter` vs adapters; fixed 16-slot `std:epistemic/sgd_step`; pre-op overflow + pre-clamp finiteness guards; `CallbackFault -> EpistemicNumericFault`; updated `B_s`; bit-equal replay & `P2-4`.    | §4      |
| Validation  | Out-of-sample prequential log-loss on `i >= warmup_labels` (`preq_*` + `preq_*_comp` Neumaier state) vs Beta baseline; `kPreqBetaProbFloor = 1e-12`; T0 query-time gate `(L_beta - L_sgd) >= margin * W_preq`.                        | §5.1    |
| Drift epoch | `SignedKind::Drift` under `EpistemicDriftGrant` (`F14`); `EpistemicDriftFloor` (`11` cells); exempt `admitCells(state, true)` `O(1)` `model_epoch += 1` with `expected_model_epoch`; preserves fault latches & unexpired defeaters.   | §5.2    |
| Census/ABI  | `kPolicyEncoding` stays `"vagent-policy-3"`; `kEpistemicShapeVersion` advances `3 -> 7`; `15,378` reserve fits `12` (`F=4`) / `7` (`F=16`) SGD sources in `24,576` cells; `distinctTextBytes + q.fixedBytes <= 32,768`; `caps()` TSV. | §6      |

### 1.1 Seam with `I4-D1` (Rev 2)

1. **T0/T1 classification & `D1` cross-host contract (`I4-D1` §5):** all normalizer statistics,
   feature normalization/clipping, weighted dot-product `sumC`, and the prequential deployment
   comparison execute strictly in T0 arithmetic (`Add`, `Sub`, `Mul`, `Div`, `Sqrt`, `Min`, `Max`,
   `Abs`, `Neg`). Only `sigmoid` (`1` `Exp`) and sample log-loss (`1` `Ln` per post-warmup label)
   are T1. `I5-4` depends on `I4-2` adding `-ffp-contract=off` on VM math translation units in
   `Makefile` and `static_assert(FLT_EVAL_METHOD == 0)` beside math opcodes (`I4-D1` §5.1). On one
   `(libm, CPU ifunc)` process, replay from `record.ledger` in ascending `ordinal` order is
   **bit-identical** (`memcmp == 0`) to incremental execution; across processes or hosts, carried
   doubles (`weights`, `bias`, `normalizer`, `preq_*`, `preq_*_comp`) are copied as exact bit
   patterns and never recomputed on resume or upgrade.
1. **Query margin `B_s` (`ML-5`, `I4-D1` §5.3):** because `sgdScore` calls `sigmoid` (`1` `Exp`, T1)
   even when `has_decay == false`, `I5-4` extends `pool_guard` / `B_s` so every SGD-scored source
   (`use_sgd == true`) contributes its T1 `sigmoid` error to `N_eff` (§4.3).
1. **Reference program discipline (`I4-D1` §4):** `I5-4` extends `tools/vagent-epistemic/` using
   `mpmath==1.4.1` at 60 digits (`check_no_libm.sh` enforced: zero `math`/`numpy`/`cmath`/`scipy`),
   hex-float inputs, 50-digit decimal outputs, per-case `caps()` bounds, and mandatory mutant
   rejection (§6.5).

### 1.2 Seam with `I4-D2` (Rev 2)

1. **No policy encoding bump (`kPolicyEncoding = "vagent-policy-3"`):** audit of
   `vagent/runtime/epistemic_policy.cpp:39–80` confirms all 35 keys of `vagent-policy-3` — including
   all 9 SGD keys (`eta0`, `lambda_reg` in `(0, 1e6]` with `eta0 * lambda_reg <= 1.0`,
   `weight_clip`, `feature_clip`, `warmup_labels`, `abstain_min_labels`, `abstain_margin`,
   `features`, `feature_floor`) — are already registered and canonically hashed. `I5-D` requires
   **zero** new policy keys, so `kPolicyEncoding` remains `"vagent-policy-3"`.
1. **`CalibrationRecord` & `LabelLedgerEntry` (`I4-D2` §§3.2, 5.1):** consumes the reserved
   `weights`, `bias`, `normalizer`, `model_epoch`, `feature_schema`, `counted_codes_version`,
   `ledger`, `label_count`, `next_ordinal`, and `ledger_cells` fields on `CalibrationRecord`, and
   `features: List<Float>` / `ordinal` on `LabelLedgerEntry`. Reconciles `kMaxSgdFeatures = 16`
   (`epistemic_policy.hpp:77`) with `I4-D2` §5.1's `29`-cell baseline (`F = 4`) via exact per-entry
   cell accounting in host `admitCells` (§3.2, §6.3).
1. **Extended `P2-4` health `Reset` (`I4-D2` §5.3, `ML-2`, `AV-3`):** extends `I4-D2` §5.3's `O(1)`
   health `Reset` on each `CalibrationRecord` of the reset profile to reset
   SGD/normalizer/prequential state (`weights`, `bias`, `normalizer`, `normalizer_frozen`, `preq_*`,
   `preq_*_comp`, `preq_count`) and sweep `record.defeaters` (decrementing
   `EpistemicDefeaterCounter.entries`).
1. **`EpistemicOpEmitter`, `ScopedEvaluate`, & `epistemic-scope-1` (`I4-D2` §§6–7, `AV-1`):** splits
   `vortex_stdlib_epistemic_sgd.cpp` into pure-arithmetic `EpistemicOpEmitter` scalar builders
   (shared identically by `ScopedEvaluate` and normal-VM `ledgerApply`) and separate list/arena
   adapters, and adds `ScopedRefusal::CallbackFault -> EpistemicNumericFault` to `I4-D2` §7.1's
   refusal mapping (§4.2).
1. **State version (`I4-D2` §4.2):** uses `rtBumpStateVersion()` on `ledgerApply` (row 9),
   defeater/support excision or restoration (`I5-2`, within the same verification commit turn), and
   drift model-epoch advance (`I5-5`, row 12).

### 1.3 Seam with `V-D` (Rev 2) and `I3-3D` (Rev 2.1)

1. **`verifyProcessEntry` W3/W5 & host `admitCells` (`V-D` §§3.2, 5.1, `AV-3`, `ML-7`):**
   - `I5-2` hooks into Step W3 (excision of refuted current supports, `DefeaterRecord`
     creation/clearance, `#alt:` defeater clearance & competing `CalibrationRecord` replay,
     current-eligible restoration) and Step W5 (staging `+pred` / `-pred` on `$agent + d.pending`
     for `settleQueued` + `SettleReport`).
   - Host `admitCells` before `verifyProcessEntry` (`V-D` §5.1, `agent_executor.cpp:3512`) and
     intake `processingReserve` (`V-D` §3.2 Step 11) extend to:
     - `entryCells(F) = 23 + (F > 0 ? 2 + F : 0)` (`23` at `F = 0`, `29` at `F_ref = 4`, `41` at
       `F_max = 16`);
     - `defeaterDelta = 21` (`19`-cell `DefeaterRecord` + `2`-cell optional `defeaters` list head)
       per target or competing observation that may receive `y = 0`;
     - `worstCaseDelta = 14 + entryCells(F) * (new_targets + max_competing)`
       `+ 1 * replacement_targets + 21 * (refute_targets + max_competing)` (adding `1` cell per
       replaced `LabelLedgerEntry`'s `predecessor` field per `I4-D2` §5.2, where
       `refute_targets = targets.size()` on `refute` so `predecessor` `confirm -> refute` with
       `new_targets == 0` budgets the `21`-cell `DefeaterRecord`, and `0` on `confirm`). If
       `admitCells` refuses `worstCaseDelta`, `V-D` §5.1's settlement-only fallback
       (`14 + new_targets`, or `0` on terminal W1 refusals) still lets `VerifyJournalEntry` settle
       cleanly to `EpistemicBudget`.
1. **Signed union (`I3-3D` §3.2, `epistemic_adapter_wire.hpp:52`):** `I5-5` adds `SignedKind::Drift`
   (`kind: "drift"`) using the existing `SignedHeader`, `kDomainVagentSigned`
   (`"xanadu-vagent-signed-v1\n"`), and `SignedVerifier` pipeline.

______________________________________________________________________

## 2. Refutation rank excision, bounded event-scoped defeaters and revision route (`I5-2`)

### 2.1 Refutation rank excision and single-owner transfer (`DF-1`, `8.2-R1d`)

In `verifyProcessEntry` Step W3 (`V-D` §5.1), whenever `ledgerApply` commits a negative adjudication
(`y == 0`) for target observation `obs` — either from `refute` on `payload.t` or from `confirm`
under `policy.alternative_set == "functional_exhaustive"` labelling a competing observation `y = 0`
(`effective_id || "#alt:" || obs_id`) — the W3 sub-mark performs immediate transactional excision
alongside the `LabelLedgerEntry` write:

1. **Always update `obs` and upsert `DefeaterRecord`:**
   - Stamp `obs.verdict = "REJECTED"`, `obs.verdict_epoch = record.calibration_epoch`, and increment
     `obs.verdict_revisions`.
   - Before minting a new `DefeaterRecord`, check `record.defeaters` for an existing entry matching
     `(defeaterEventKey(obs.event_id), obs.incarnation)`: if present (preventing duplicates and
     `EpistemicDefeaterCounter.entries` inflation on `predecessor` `refute -> refute` weight
     revisions), update `evidence_ref` and `created_turn` in place; otherwise mint one `19`-cell
     `DefeaterRecord` (§2.3) on `record.defeaters` (creating the `defeaters` `List` field lazily on
     `CalibrationRecord` if absent) carrying scalar `evidence_ref` (and **no** `d.clone` link onto
     `VerificationVersion`, keeping `V-D` §3.4 lazy GC intact).
1. **If `obs.status == "retired"` (already superseded):**
   - `obs` already resides on `calibrationRecord + d.epistemic`. Leave `support_S` and its newer
     `current` observation untouched (`8.2-R1e`).
1. **If `obs.status == "current"` (live assertion support):**
   - Transfer `obs` (and any other history entries on `support_S + d.epistemic`) onto
     `calibrationRecord + d.epistemic` **before** excising `support_S`, preserving the strict
     single-owner invariant (no cell ever has two parents or dangling `d.epistemic` edges).
   - Stamp `obs.status = "retired"` and `obs.retired_by = "refute"` (constant
     `kRetiredByRefute = "refute"`, distinct from `"advance"`, `"retire"`, `"isolate"`, `"reset"`).
   - Excise `support_S` from `clause + d.source` via 1D rank excision (splice predecessor/successor
     on `d.source`).
   - **Sibling preservation (`8.2-R1d`):** if `clause + d.source` still holds at least one other
     `support_S'`, `clause` remains live on `agent + d.belief` and no `-pred` event is queued.
   - **Last-support drop:** if `support_S` was the sole remaining support on `clause`, excise
     `clause` from `agent + d.belief` and enqueue `-pred(tuple)` onto `$agent + d.pending` in Step
     W5 (settled after commit by `settleQueued` with `SettleReport`).

```text
Before refutation (2 sources on same tuple):
  clause --d.source--> support_A --d.source--> support_B
  support_A --d.epistemic--> obs_A1 (status="current")

After refutation of obs_A1:
  clause --d.source--> support_B                 (support_A excised; clause preserved)
  calibrationRecord_A --d.epistemic--> obs_A1    (status="retired", retired_by="refute", verdict="REJECTED")
  calibrationRecord_A.defeaters --> [DefeaterRecord(obs_A1)]
```

### 2.2 `predecessor` correction (`y = 0 -> 1`, `#alt:` retraction) and restoration (`DF-4`)

When a later authenticated `confirm` or `refute` with `predecessor` commits in Step W3:

1. **Primary target (`payload.t`) `y = 0 -> 1` (`confirm` replacing `refute`):**
   - `ledgerApply` replaces the `LabelLedgerEntry` in place (preserving its original `ordinal`),
     recomputes Beta and SGD state (§4.4), sets `obs.verdict = "ACCEPTED"`, and increments
     `obs.verdict_revisions`.
   - Excise the matching `DefeaterRecord` on `record.defeaters` identified by **`(def.event_id ==`
     `defeaterEventKey(obs.event_id) && def.incarnation == obs.incarnation)`** (never
     `evidence_ref ==` `predecessor`) and decrement `EpistemicDefeaterCounter.entries` by `1`.
   - Run the **restoration eligibility check** below on `obs`.
1. **Derived `#alt:` retraction/revision on `predecessor` (`V-D` §2.5, `ML-1`, `AV-6`):**
   - When `predecessor` flips a prior `confirm` to **`refute`**, `V-D` §2.5 scans active-epoch
     `CalibrationRecord.ledger` lists across profiles for `(predicate, domain, calibration_epoch,`
     `model_epoch, feature_schema)` and excises every derived-negative entry whose `effective_id`
     begins with `predecessor || "#alt:"` (decrementing `comp_record.label_count` and
     `EpistemicLedgerCounter.entries` by `1`, and subtracting its cell count from
     `comp_record.ledger_cells`). For every such excised `#alt:` entry targeting competing
     observation `alt_obs`:
     1. Excise the matching `DefeaterRecord` (`def.event_id == defeaterEventKey(alt_obs.event_id)`
        `&& def.incarnation == alt_obs.incarnation`) from `comp_record.defeaters` and decrement
        `EpistemicDefeaterCounter.entries` by `1`.
     1. Revert `alt_obs.verdict = "UNTESTED"` (`kObsVerdictUntested`), stamp
        `alt_obs.verdict_epoch = comp_record.calibration_epoch`, increment
        `alt_obs.verdict_revisions`, and run the **restoration eligibility check** below on
        `alt_obs`.
     1. Run §4.4's **full deterministic Beta + SGD + prequential replay** on `comp_record` (if
        `comp_record.label_count < policy.warmup_labels`, unfreeze `normalizer_frozen = false` and
        reset `normalizer = []`, `weights = 0`, `bias = 0.0`, `preq_* = 0`, `preq_*_comp = 0.0`,
        `preq_count = 0`; if `comp_record.label_count >= policy.warmup_labels`, refit `normalizer`
        over the first `W` remaining entries in `comp_record.ledger` so replay remains bit-equal to
        a fresh ledger replay).
   - When `predecessor` revises a prior `confirm` as **`confirm`** (e.g., updated weight `q`), `V-D`
     §2.5 updates every matching `predecessor || "#alt:"` entry in place (preserving its `ordinal`),
     and Step W3 runs §4.4's **full deterministic Beta + SGD + prequential replay** on each affected
     `comp_record`.
1. **Restoration eligibility check (`2.1-30`, `8.2-R1e`, `ML-4`):** an observation `obs` whose
   defeater was cleared (`y = 0 -> 1` or `#alt:` retraction) is restored **if and only if all five
   conditions hold**:
   - `obs.retired_by == "refute"` (never `"advance"`, `"retire"`, `"isolate"`, or `"reset"`);
   - No newer observation exists for `(principal, predicate, canonical_key)` — verified by checking
     both (a) no live `support_S` on any `clause` for `(predicate, canonical_key)` belongs to
     `principal` (or has `(incarnation, sequence) > (obs.incarnation, obs.sequence)`), and (b) no
     record on `calibrationRecord + d.epistemic` with the same `(predicate, key_tuple)` satisfies
     lexicographic **`(incarnation, sequence) > (obs.incarnation, obs.sequence)`** (`A22`);
   - `obs.calibration_epoch == record.calibration_epoch`, `obs.model_epoch == record.model_epoch`,
     and `obs.feature_schema == record.feature_schema`;
   - `obs.frozen == false`, `rtHealth(profile) != FAULTED`, and for `actor_mapped` predicates
     `rtClockRebase(obs.clock_instance, obs.acquired_at)` succeeds;
   - Freshness at restoration time holds:
     `-(clock_skew + mapping_uncertainty) <= now - acquired_at <= max_age + mapping_uncertainty`.
1. **Restoration action:** if any check fails, the label/model updates and defeater clearance still
   commit **without** restoring support (a superseded or stale observation never revives). If all
   five hold, remove `obs.retired_by`, set `obs.status = "current"`, re-create `clause` on
   `agent + d.belief` if absent (enqueuing `+pred(tuple)` on `$agent + d.pending` in W5), link a
   fresh `support_S` on `clause + d.source`, transfer `obs` from `calibrationRecord + d.epistemic`
   to `support_S + d.epistemic`, and call `rtBumpStateVersion()` in W5.

### 2.3 Bounded `DefeaterRecord` layout, caps, expiry and suppression (`DF-1`..`DF-6`)

`DefeaterRecord` lives in `CalibrationRecord.defeaters: List` (scoped to the active
`(principal, predicate, domain, calibration_epoch, model_epoch, feature_schema)`). To guarantee
compatibility with `V-D` §3.4 lazy GC (`VerificationVersion`) and `MeshActorRuntime::upgrade`'s
`32,768 B` scratch cap (§6.3), `DefeaterRecord` holds **no `d.clone` edge** (`evidence_link`
dropped; `19` cells = `1` root `"DefeaterRecord"` + `9` fields × `2`) and stores compact fixed-bound
identifiers:

| Field                  | Kind    | Cells | Text bound / Meaning                                                                                                                 |
| ---------------------- | ------- | ----- | ------------------------------------------------------------------------------------------------------------------------------------ |
| `event_id`             | `Str`   | `2`   | `defeaterEventKey(obs.event_id)`: verbatim if `<= 48 B`, else `"#h:" \|\| sha256_hex[0..29]` (`32 B`, `<= 48 B`).                    |
| `incarnation`          | `Int`   | `2`   | Origin `obs.incarnation` (`0 B` scratch).                                                                                            |
| `digest_prefix`        | `Str`   | `2`   | First `32` hex chars (`128`-bit SHA-256 prefix) of `obs.digest` (`32 B`).                                                            |
| `key_hash`             | `Str`   | `2`   | First `32` hex chars (`128`-bit SHA-256 prefix) of canonical `obs.tuple` key fields (`32 B`, independent of tuple arity/text width). |
| `acquired_at`          | `Float` | `2`   | Mapped acquisition time in seconds (`obs.acquired_at`, empty `textOf`, `0 B` scratch).                                               |
| `acquired_uncertainty` | `Float` | `2`   | Acquisition uncertainty `obs.acquired_uncertainty` in seconds (empty `textOf`, `0 B` scratch).                                       |
| `clock_instance`       | `Str`   | `2`   | Clock lineage instance ID for `m8` rebase (`<= 32 B`, shared across `<= 8` segments).                                                |
| `evidence_ref`         | `Str`   | `2`   | `VerificationVersion.evidence_ref` (`<= 64 B`, shared with `VerificationVersion`).                                                   |
| `created_turn`         | `Int`   | `2`   | `EpistemicTurnCounter.turns` when the defeater was minted (`0 B` scratch).                                                           |

**Caps, horizon and lazy expiry (`DF-2`):**

- **Settings (`epistemic_limits.hpp`):**
  - `vagent.epistemic_defeater_cap`: default `32`, range `[1, 1024]` per `CalibrationRecord`.
  - `vagent.epistemic_defeater_global_cap`: default `64`, range `[defeater_cap, 2048]` actor-wide,
    tracked by lazy `3`-cell `EpistemicDefeaterCounter { entries: Int64 }` (`Fate::Carried`) on
    `agent + d.epistemic`.
- **Effective defeater horizon:** `H_def = max(policy.max_age, policy.feedback_horizon)`. Using the
  maximum of both guarantees that a defeater never expires while an observation within `max_age`
  could still pass ingestion *or* while a label within `feedback_horizon` could still pass
  verification.
- **Lazy expiry & atomic budget refusal (`AV-3`):**
  - **Host pre-turn admission:** before dispatching `verifyProcessEntry`, host `admitCells(state,`
    `false, worstCaseDelta)` enforces `epistemic_cells` against `defeaterDelta = 21` per potential
    `y = 0` target (`§1.3`).
  - **In-turn lazy expiry & cap gate (Step W3):** before inserting a new `DefeaterRecord`, scan
    `record.defeaters` and excise every entry whose rebased age satisfies
    `now - acquired_at > H_def + acquired_uncertainty` (rebased via `rtClockRebase` for
    `actor_mapped`; entries whose clock segment was evicted from lineage also expire),
    **decrementing `EpistemicDefeaterCounter.entries` by `1` for every excised entry**. If after
    expiry pruning `len(record.defeaters) >= epistemic_defeater_cap` or
    `EpistemicDefeaterCounter.entries >= epistemic_defeater_global_cap`, roll back the W2–W3
    sub-mark atomically with **`EpistemicBudget`** (settling W4 cleanly; never silently drop an
    active unexpired defeater).
- **Replay & relay suppression at ingestion (`observeEntry`, `DF-2`, `DF-3`, `ML-4`):** before
  creating a new observation in `observeEntry`, resolve the unique active `CalibrationRecord` (§3.2)
  and scan active entries on `record.defeaters`:
  - For `actor_mapped` predicates, rebase `def.acquired_at` via
    `rtClockRebase(def.clock_instance, def.acquired_at)` (combining rebase uncertainty into
    `def_u = def.acquired_uncertainty + rebase_uncertainty`). If `rtClockRebase` fails (clock
    segment evicted), skip the time-window branch (the `(incarnation, event_id)` branch still
    applies); otherwise treat entries past `now - rebased_acquired_at > H_def + def_u` as expired.
  - A candidate observation matches an unexpired defeater iff
    `(def.incarnation == obs.incarnation && def.event_id == defeaterEventKey(obs.event_id))` **or**
    `(def.digest_prefix == obs.digest[0..32] && def.key_hash == sha256(canonical_key)[0..32]`
    `&& |obs.acquired_at - rebased_def_acquired_at| <= def_u + obs.acquired_uncertainty +`
    `policy.alignment)`.
  - On match, refuse **`DefeatedObservation`** (`Terminal`, logged in outcome log, uncounted in
    `health_refused_weight`, zero writes to `profile.dedup` or `clause`).
  - A fresh authorized observation (`DF-3`) with a new `event_id`, higher `(incarnation, sequence)`,
    and distinct digest/time does not match and is admitted normally to reopen the hypothesis.
- **Query eligibility & re-derivation (`DF-6`):** query pre-pass (`I4-D2` §8.1) adds check (7):
  exclude any observation whose `verdict == "REJECTED"` or that matches an active unexpired
  `DefeaterRecord`. Any re-derived belief support carrying `(principal, event_id, incarnation,`
  `digest, acquired_at)` is checked against `record.defeaters` before entering scoring. Full
  multi-hop Horn dependency truth maintenance remains Deferred (`DF-7`).
- **Revision route (`X-22`):** arbitrated predicates retain their static ban on unauthenticated
  `believe`, `forget`, and `revise`, and use `confirm` / `refute` + `DefeaterRecord` + `predecessor`
  correction + W5 `d.pending` settlement as their sole transactional revision route.

______________________________________________________________________

## 3. Feature schema, surface `context` syntax and warm-up normalizer (`I5-3`)

### 3.1 Surface `context` syntax and static checker rules (`4-41`, `4-44`, `AV-8`, `ML-8`)

`token.hpp`, `lexer.cpp`, `parser_epistemic.cpp`, and `checker_epistemic.cpp` extend `Assert` (`P19`
v1.5 §4) with an optional `context` map inside `with`:

```ebnf
Assert       = 'assert' Term 'from' Postfix [ WithClause ] ;
WithClause   = 'with' WithItem { ',' WithItem } ;
WithItem     = 'variance' ':' Expr
             | 'context' ':' ContextMap ;
ContextMap   = '{' [ ContextEntry { ',' ContextEntry } ] '}' ;
ContextEntry = Ident ':' Ident ;
```

`context` is contextual (parsed only after `with` / `,` inside `Assert`), preserving `context` as a
valid user identifier elsewhere. Multiple `variance` or `context` items in one `WithClause` are a
parse/static error.

**Feature namespace partition:**

1. **Closed built-in observation features (4 names, runtime-stamped, never user-supplied):**
   - `"health_fraction"`: profile's `obs.health_fraction` (`R / N`, `0.0` when `N == 0`; gated by
     `counted_codes_version` `m7` per `I4-D2` §8.3).
   - `"variance"`: `obs.variance` (valid **only** on continuous predicates).
   - `"acquired_uncertainty"`: `obs.acquired_uncertainty` in seconds.
   - `"relayed"`: `1.0` when `obs.relayed_by` is present, else `0.0`.
1. **User context features (all other names in `policy.features`):**
   - Must resolve to **`Float` agent variables** declared on the enclosing `AgentDecl::vars` (never
     local `let` variables, parameters, `Int`/`Str`/`Bool` fields, or arbitrary expressions).

**Static checker (`checker_epistemic.cpp`) rules (`UnknownContextFeature`, `AV-8`):**

1. If `"variance"` appears in `policy.features` on a discrete predicate (`continuous == false`),
   emit `UnknownContextFeature` (or `InvalidEpistemicPolicy` naming `"variance"`).
1. Every key in `ContextMap` on `Assert` must appear in `policy.features` and must **not** be one of
   the 4 built-in names; duplicate keys or unknown keys emit **`UnknownContextFeature`**.
1. Every RHS identifier in `ContextMap` must name a declared `Float` agent variable on the enclosing
   `agent`; missing variable or non-`Float` type emits **`UnknownContextFeature`**.
1. **Default binding & `observeEntry` consistency (`AV-8`, `ML-8`):** Because `observeEntry`
   (external signed ingress) has no `ContextMap` and is compiled for every arbitrated predicate,
   **every non-built-in name `f` in `policy.features` must exist directly as a `var <f>: Float`
   field on the enclosing `agent`** (else emit **`UnknownContextFeature`**). An `Assert ... with`
   `context: { f: alt_var }` clause may override which declared `Float` agent variable supplies `f`
   at that specific internal `assert` site, while `observeEntry` reads `agent.<f>` uniformly.

### 3.2 Feature capture, `F_max`, active record lookup and splits (`2.1-16`, `3.3-1`, `8.2-R2d`)

1. **Ingestion capture (`observeEntry` and `assert`):**
   - For `model == "beta_reputation"` **or** `features == []` (`F == 0`), `obs.features` stays `[]`
     (`2` cells, already initialized by ingestion).
   - For `model == "online_sgd"` with `F = len(policy.features) in [1, 16]` (`kMaxSgdFeatures = 16`,
     `epistemic_policy.hpp:77`), ingestion constructs `obs.features` as a positional `List<Float>`
     of length `F` in exact `policy.features` order: built-in features from the checked observation
     / profile, user context features from the bound `Float` agent fields (`agent + d.vars`:
     `ContextMap[f]` on `Assert`, or `agent.<f>` on `observeEntry`).
   - Every element of `obs.features` must pass `finite(x_j)` and is written with empty `textOf`
     (`""`, `0 B` scratch); a non-finite agent variable refuses the assertion/ingestion turn
     (`InvalidValue` / `InvalidEpistemicState`) without committing.
   - `obs.model` is stamped with `policy.model`, `obs.model_epoch` with `record.model_epoch`,
     `obs.calibration_epoch` with `record.calibration_epoch`, and `obs.feature_schema` with
     `predicate.feature_schema`.
1. **Reconciling `F_max = 16` with `I4-D2`'s `29`-cell ledger census (`F_ref = 4`):**
   - `LabelLedgerEntry.features` (`I4-D2` §5.1) stores a snapshot copy of `obs.features` (as empty-
     `textOf` `ValueKind::Double` cells) costing `0` cells when `F == 0` and `2 + F` cells when
     `F >= 1`.
   - Thus a `LabelLedgerEntry` costs `entryCells(F) = 23 + (F > 0 ? 2 + F : 0)`: **`22`–`23` cells**
     (`F = 0`), **`28`–`29` cells** at canonical baseline `F_ref = 4`, and **`40`–`41` cells** at
     `F_max = 16`.
   - `admitCells(state, false, netDelta)` on the host prices the exact `entryCells(F)` for that
     predicate's `F` (§1.3, §6.3), so `epistemic_cells = 24,576` is never exceeded even when
     `F in 5..16`.
1. **`feature_schema` & `checkPredicateKeys` boundary (`I5-3` vs `T2`, `ML-2`, `AV-4`):**
   - The predicate policy master (`EpistemicPolicy`) carries `feature_schema: Int64`
     (`Fate::Carried`, starting at `0`).
   - In `I5-3`, `checkPredicateKeys` (`epistemic_translate.cpp:259`) **keeps
     `TransferCode::PolicyChanged` strict** on any `was != now` (`policyHash` change) — live
     cross-policy `features`/`model` migrations are deferred to **`T2`** (`remaining-plan.md:1511`,
     `i6-design.md` §5.1 `M2`/`M3` under an explicit `EpistemicMigrationPlan`).
   - **Unique active-`CalibrationRecord` lookup rule (`ML-2`):** for
     `(principal, predicate, domain)` on `profile + d.epistemic`, the sole active
     `CalibrationRecord` is the unique record matching
     `(principal, predicate, domain, calibration_epoch == profile.reset_epoch, feature_schema ==`
     `predicate.feature_schema)` with **`max(model_epoch)`**. `observeEntry`, `verifyProcessEntry`,
     `driftEntry`, and query eligibility all resolve this unique active record.
   - **Shared reclamation invariant on `model_epoch` / `feature_schema` splits (`ML-7`, `T2`):**
     whenever `ML-7` (`counted_codes_version` mismatch when `health_fraction` is in
     `policy.features`, `epistemic_translate.cpp:672-690`) or `T2` (`M1`–`M3`) opens a fresh active
     `CalibrationRecord` at `model_epoch + 1` or `feature_schema + 1`, the translator atomically:
     1. Unlinks every superseded `CalibrationRecord`'s `record.ledger` in `O(1)` (`1` `Break` + `1`
        `Link` to `[]`), subtracts `record.label_count` from `EpistemicLedgerCounter.entries`, and
        zeroes `record.label_count = 0`, `record.ledger_cells = 0`;
     1. Runs bounded lazy expiry on the superseded record's `record.defeaters` (decrementing
        `EpistemicDefeaterCounter.entries` for each expired entry) and **migrates all unexpired
        `DefeaterRecord`s** and the retired observation chain (`calibrationRecord + d.epistemic`)
        onto the new active `CalibrationRecord` (carrying `gate_rejected`/`gate_events`, and
        unlinking the empty superseded `CalibrationRecord` shell to preserve the 1-record-per-source
        census).

### 3.3 Warm-up accumulation and max-abs scaled T0 frozen normalizer (`3.3-2`, `3.3-9`)

`CalibrationRecord` adds two `I5-3` fields under `model == "online_sgd"` (absent under
`beta_reputation`):

- `normalizer_frozen: Bool` (`2` cells, initially `false`)
- `normalizer: List<NormalizerSlot>` (`2` cells head + `5 * F` cells, initially `[]`) where each
  `NormalizerSlot` record (`5` cells) holds `mean: Float` (`2`) and `scale: Float` (`2`), both
  written with empty `textOf` (`0 B` scratch).

**Fitting and freezing protocol:**

1. **During warm-up (`record.label_count < policy.warmup_labels`):**
   - `normalizer_frozen` stays `false`. Labels enter `record.ledger` (updating Beta `alpha`, `beta`
     and `label_count`).
   - If `predecessor` corrections arrive during warm-up, `record.ledger` keeps exact raw feature
     vectors `obs.features` (a `predecessor` correction changes `y` or `q`, never `features`).
1. **Freeze transition (`record.label_count == policy.warmup_labels`):**
   - **Intercept-only (`F == 0`, `ML-6`):** set `normalizer = []` and `normalizer_frozen = true`
     directly.

   - **With features (`F in [1, 16]`):** let `W = policy.warmup_labels` (`W >= 1`, integer). Using
     the first `W` entries in `record.ledger` in ascending `ordinal` order (`i = 0 .. W - 1`),
     compute each feature `j` via a **max-abs scaled, overflow-guarded two-pass T0 sequence**
     (`ML-3`, `AV-1`):

     ```text
     -- Precondition: all x_{i,j} finite (else InvalidEpistemicState)
     S_x = max_{i=0..W-1} Abs(x_{i,j})
     if S_x == 0.0:
         mean_j  = 0.0
         scale_j = policy.feature_floor
     else:
         -- Guard sumC overflow when extreme magnitudes near DBL_MAX appear:
         if S_x > DBL_MAX / (2.0 * Float(W)):
             refuse EpistemicNumericFault
         mean_j = sumC(x_{i,j} for i = 0..W-1) / Float(W)   -- assert finite(mean_j)
         d_{i,j} = x_{i,j} - mean_j                          -- pre-guard overflow before Sub
         M = max_{i=0..W-1} Abs(d_{i,j})
         if M == 0.0:
             std_j = 0.0
         else:
             u_{i,j}    = d_{i,j} / M                        -- bounded in [-1.0, 1.0], zero square overflow
             var_scaled = sumC(u_{i,j} * u_{i,j} for i = 0..W-1) / Float(W)
             root       = Sqrt(var_scaled)                   -- 0.0 <= root <= 1.0
             if M > DBL_MAX / Max(1.0, root):
                 refuse EpistemicNumericFault
             std_j      = M * root
         scale_j = Max(std_j, policy.feature_floor)
     ```

   - Scaling `d_{i,j}` by `M = max_i |d_{i,j}|` prevents `d_{i,j}^2` from overflowing `+Inf` for
     valid large `Float` context values (`|x_{i,j}| > 1.34e154`), avoids untyped VM `Sqrt(+Inf)`
     traps, and short-circuits zero-variance features (`M == 0.0`) cleanly without division by zero.

   - Population denominator `W` (`>= 1`) ensures `var_scaled >= 0` is well-defined even at
     `warmup_labels == 1` (`M = 0.0`, `scale_j = policy.feature_floor > 0`).

   - Write `(mean_j, scale_j)` into `record.normalizer`, set `normalizer_frozen = true`, and never
     recompute `record.normalizer` on subsequent appends (`label_count > W`) or weight/verdict-only
     `predecessor` replacements. *(Only if an `#alt:` excision removes an entry from indices `< W`
     does full replay refit over the first `W` remaining entries or unfreeze if `label_count < W`,
     §2.2.)*
1. **Normalization & symmetric clipping:**
   - Given frozen `(mean_j, scale_j)` (`scale_j >= feature_floor > 0`), `sgdScore` uses the
     overflow-free pre-guarded clipping path (§4.2) logically equivalent to:

     ```text
     x_norm_j = Max(-feature_clip, Min(feature_clip, (x_j - mean_j) / scale_j))
     ```

   - All operations (`Sub`, `Div`, `Min`, `Max`, `Abs`, `Sqrt`, `sumC`) are **pure T0** —
     bit-identical on every IEEE-754 host.

______________________________________________________________________

## 4. Online regularized logistic SGD, Beta fallback and bit-equal replay (`I5-4`)

### 4.1 Lifting static refusal and `UnsupportedRiskModel` (`3.4-2`, `3.4-3`)

`I5-4` lifts the temporary `"online_sgd is not enabled until I5-4"` refusal in
`epistemic_policy.cpp:388`, admits `model: "online_sgd"` in `checkArbitrationPolicy`, and routes
`risk: "lcb"` paired with `model: "online_sgd"` (`:440–442`) to static error `UnsupportedRiskModel`
(`PolicyIssueCode::UnsupportedRiskModel`, spec §3.4). `online_sgd` attaches no Beta variance to
logistic predictions. Row `8.P6-3` ("only `beta_reputation` is admissible") is updated and its
Standing check re-run at `I5-4` acceptance.

### 4.2 `EpistemicOpEmitter` split, `ScopedEvaluate` ABI, and exact T0/T1 equations

**`EpistemicOpEmitter` / `ScopedEvaluate` architectural boundary (`AV-1`):** `VortexVM::stepScope`
(`vortex_scoped_evaluation.cpp:713–715`) aborts `ScopedEvaluate` with `ScopedRefusal::CallbackFault`
on any non-finite opcode `double`, `pure()` forbids `MakeCell`/`Link`-write (`:16–63`),
`ScopeCodec::defaults` initializes `ScopeType::List` to `[]` (`scoped_evaluation.cpp:556–557`), and
`Link`/`Deref` have scoped-only arities inside `ScopedEvaluate`. To achieve exact opcode-for-opcode
parity with zero `MakeCell` inside `ScopedEvaluate` and zero `ScopeCodec` overhead on 64-entry
`ledgerApply` replays:

1. **Pure-arithmetic `EpistemicOpEmitter` scalar builders:** `emitNormCoord`, `emitSgdDotAccum`,
   `emitSigmoid`, `emitSgdStepSetup`, `emitSgdWeightStep`, `emitPreqSampleLoss`, and
   `emitNormScaleFromScaledSum` emit **only** pure register arithmetic, comparisons, branches, and
   `Exp`/`Ln`/`Sqrt` (zero `MakeCell`, zero `Link`, zero `Deref`). Both normal-VM `ledgerApply`
   (`epistemic_emit_learning.cpp`) and `ScopedEvaluate` (`epistemic-scope-1` + `std:epistemic/*`)
   inline these identical scalar builders.
1. **Separate list-traversal adapters:**
   - Inside `ScopedEvaluate` (`epistemic-scope-1` and `std:epistemic/*`): scoped `PinnedRef`
     traversal (`Link(cur, "first"/"next")` + `Deref`) feeds the pure-arithmetic scalar builders.
   - Inside normal-VM `ledgerApply`: arena list traversal reads/writes `record.weights`,
     `record.normalizer`, and `record.ledger` directly in-place while executing the same
     pure-arithmetic scalar builders (avoiding `~238k` `ScopeCodec` work units on 64-entry replay).
1. **Standalone `VortexStdLib::callEpistemic` schemas (no dynamic `List` returns):**
   - `std:epistemic/norm_fit(samples: PinnedRef, feature_floor: Float)` ->
     `{ status: Str, mean: Float, scale: Float }` (per coordinate).
   - `std:epistemic/sgd_score`: args
     `(weights: PinnedRef, features: PinnedRef, normalizer: PinnedRef,`
     `bias: Float, feature_clip: Float)` ->
     `{ status: Str, p_hat: Float, q_hat: Float, z_c: Float }`.
   - `std:epistemic/sgd_step`: args `(weights: PinnedRef, x_norm: PinnedRef, bias: Float,`
     `p_hat: Float, q_hat: Float, y: Int, q: Float, n: Int, eta0: Float, lambda_reg: Float,`
     `weight_clip: Float)` -> fixed scalar slots
     `{ status: Str, f_out: Int, w0..w15: Float, bias_out: Float }` (where `w0..w15` cover
     `F <= kMaxSgdFeatures = 16`, with unused slots `>= F` set to `0.0`).
1. **`CallbackFault -> EpistemicNumericFault` mapping (`I4-D2` §7.1 extension):** In both
   `epistemic-scope-1` and `VortexStdLib::callEpistemic`, `ScopedOutcome::Refused` with
   `ScopedRefusal::CallbackFault` rolls back `m0` and maps explicitly to **`EpistemicNumericFault`**
   (alongside explicit pre-op guards below that return `outcome = "Value"`,
   `status = "refuse_EpistemicNumericFault"` cleanly before any non-finite opcode executes).

**Exact T0/T1 equations and pre-op finiteness/overflow guards:**

1. **`sgdScore` -> `(p_hat, q_hat, z_c)`:**
   - **Preconditions (T0 entry check -> `InvalidEpistemicState`):**
     `len(weights) == len(features) == len(means) == len(scales) == F <= 16`; `finite(bias)` and
     `finite(feature_clip)` with `feature_clip > 0.0`; for each `j in 0 .. F - 1`, `finite(w_j)`,
     `finite(x_j)`, `finite(mean_j)`, and `finite(scale_j) && scale_j > 0.0`.
   - **Overflow-guarded feature normalization & linear logit (T0, `AV-1`):**
     - If `F == 0` (`ML-6`): `z = bias`.
     - For `j in 0 .. F - 1`:
       - Pre-guard `x_j - mean_j`: if `(x_j > 0 && mean_j < 0 && x_j > DBL_MAX + mean_j)` or
         `(x_j < 0 && mean_j > 0 && -x_j > DBL_MAX - mean_j)`, refuse `EpistemicNumericFault`. Else
         `delta_j = x_j - mean_j`.
       - Pre-guard `bound_j = feature_clip * scale_j`: if
         `feature_clip > 1.0 && scale_j > DBL_MAX / feature_clip`, handle via
         `Abs(delta_j / scale_j)` without multiplying; otherwise if `Abs(delta_j) > bound_j`, set
         `x_norm_j = (delta_j > 0.0) ? feature_clip : -feature_clip` (**skipping `Div` so small
         `scale_j` never overflows `(x_j - mean_j) / scale_j` to `±Inf`**), else
         `x_norm_j = Max(-feature_clip, Min(feature_clip, delta_j / scale_j))`.
       - Pre-guard `w_j * x_norm_j`: if `Abs(x_norm_j) > 1.0 && Abs(w_j) > DBL_MAX / Abs(x_norm_j)`
         refuse `EpistemicNumericFault`. Else `term_j = w_j * x_norm_j`.
     - Accumulate `z = sumC(term_0, ..., term_{F-1}, bias)` in canonical index order `0 .. F - 1`
       followed by `bias`, applying a same-sign overflow pre-guard
       (`(acc > 0 && term > DBL_MAX - acc) || (acc < 0 && term < -DBL_MAX - acc)`, matching the
       same-sign check on `raw_w_j` below) on each `s + x` step and on the final `s + c` addition
       (-> `EpistemicNumericFault`) so cancelling opposite-sign terms are not falsely refused.
     - `z_c = Max(-30.0, Min(30.0, z))` (`P19` §3.3).
   - **Clamped sigmoid pair (T1, `1` `Exp`):**
     - `(p_hat, q_hat) = sigmoid(z_c)` (`I4-D1` §3.4: `E = Exp(-Abs(z_c))`, `den = 1 + E`,
       `big = 1 / den`, `small = E / den`; returns `(big, small)` if `z_c >= 0` else
       `(small, big)`).
     - Because `|z_c| <= 30.0`, `p_hat, q_hat >= 9.3576e-14 > 0` strictly (never zero, never `NaN`).
1. **`sgdStep` -> `(weights', bias')`:**
   - **Preconditions (T0 entry check -> `InvalidEpistemicState`, `ML-3`):**
     `len(weights) == len(x_norm) == F <= 16`; `finite(b)`; for each `j in 0 .. F - 1`,
     `finite(w_j)` and `finite(x_norm_j)`; `y in {0, 1}`; `finite(q) && q > 0.0 && q <= 1.0`;
     `n >= 0` exact integer; `finite(eta0) && eta0 > 0.0`; `finite(lambda_reg) && lambda_reg > 0.0`;
     `eta0 * lambda_reg <= 1.0`; `finite(weight_clip) && weight_clip > 0.0`;
     `finite(p_hat) && p_hat >= 0.0 && p_hat <= 1.0`;
     `finite(q_hat) && q_hat >= 0.0 && q_hat <= 1.0`.

   - **Learning rate & L2 shrinkage (T0, spec §3.3 verbatim):**

     ```math
     \eta_n = \frac{\eta_0}{n + 1}, \qquad
     \gamma_n = 1 - \eta_n \lambda_{\mathrm{reg}}.
     ```

     Because `n >= 0` and `eta0 * lambda_reg <= 1.0`, $\eta_n \lambda_{\mathrm{reg}} \in (0, 1]$ and
     $\gamma_n \in [0, 1)$ is **guaranteed non-negative** (no L2 sign inversion).

   - **Pair-accurate gradient residual (T0, cancellation-free):**

     - If `y == 1`: `err = -q * q_hat` (avoids `p_hat - 1.0` cancellation near `p_hat = 1.0`).
     - If `y == 0`: `err = q * p_hat`.
     - `step_err = eta_n * err`.

   - **Pre-clamp overflow/finiteness guard & symmetric coordinate clip (T0, `ML-3`):**

     - For each `j in 0 .. F - 1`: pre-guard `grad_j = step_err * x_norm_j` overflow
       (`Abs(x_norm_j)` `> 1.0 && Abs(step_err) > DBL_MAX / Abs(x_norm_j)` ->
       `EpistemicNumericFault`), pre-guard `raw_w_j = gamma_n * w_j - grad_j` overflow
       (`(gamma_n * w_j)` and `-grad_j` same sign and sum `> DBL_MAX`), and **assert
       `finite(raw_w_j)` BEFORE `clamp`** (so `std::min(weight_clip,` `NaN) == +weight_clip` in
       `vortex_vm.cpp:3708` can never convert `NaN` into `+weight_clip`!).
     - Identically pre-guard overflow and assert **`finite(raw_b)` BEFORE `clamp`** for
       `raw_b = gamma_n * b - step_err`.
     - Then clamp:

     ```math
     w_j' = \operatorname{clamp}\!\left(\text{raw\_w}_j,\; -\text{weight\_clip},\; +\text{weight\_clip}\right), \qquad
     b' = \operatorname{clamp}\!\left(\text{raw\_b},\; -\text{weight\_clip},\; +\text{weight\_clip}\right).
     ```

     L2 regularizes weights and intercept `b` independently of `q` (`P19` §3.3).

**Worked 1-step numerical check (`F = 2`):** `w = [0.5, -0.25]`, `b = 0.1`, `x_norm = [1.0, -2.0]`,
`y = 1`, `q = 0.8`, `n = 0`, `eta0 = 0.1`, `lambda_reg = 0.01`, `weight_clip = 10.0`:

- `z = 0.5 * 1.0 + (-0.25) * (-2.0) + 0.1 = 1.1` (`z_c = 1.1`)
- `p_hat = 0.7502601055951177` (`0x1.802217b20c902p-1`), `q_hat = 0.2497398944048824`
  (`0x1.ff77a137cdbfbp-3`)
- `eta_0 = 0.1`, `gamma_0 = 0.999`, `err = -0.8 * 0.2497398944048824 = -0.19979191552390593`
- `w' = [0.5194791915523906, -0.2897083831047812]` (`0x1.09f92d35570f2p-1`,
  `-0x1.28a9507b3f906p-2`), `b' = 0.1198791915523906` (`0x1.eb06717303d6ap-4`).

### 4.3 Warm-up Beta fallback, query integration, and `B_s` guard (`3.3-6`, `ML-5`)

`CalibrationRecord` holds `weights: List<Float>` (`2 + F` cells, initialized to `[0.0, ..., 0.0]`
for `online_sgd`, absent under `beta_reputation`) and `bias: Float` (`2` cells, initialized to
`0.0`), written with empty `textOf` (`0 B` scratch). At query time (`epistemic-scope-1`):

- If `policy.model == "beta_reputation"` **or** the SGD deployment gate `use_sgd` (§5.1) is `false`
  (`label_count < warmup_labels`, `label_count < abstain_min_labels`, or prequential loss abstains),
  scoring uses `betaPair(record.alpha, record.beta)` (and `decay` -> `clampLogit` -> `pool`).

- Only when `use_sgd == true` does scoring invoke `sgdScore(record.weights, record.bias,`
  `obs.features, record.normalizer, policy.feature_clip)`, passing the resulting `(p_hat, q_hat)`
  pair straight into `decay` -> `clampLogit` -> `pool`.

- **Updated query-time margin `B_s` / `pool_guard` (`ML-5`, `I4-D1` §5.3):** because `sgdScore`
  executes `sigmoid` (`1` `Exp`, relative cap $2^{-49}$ on each of `p_hat` and `q_hat`, contributing
  $2^{-48}$ in `clampLogit`) **even when `has_decay == false`**, `pool_guard` (`I4-D2` §7.1
  `guard_g`) computes:

  ```math
  B_s = 16\,u\,A + 2^{-48}\,N_{\mathrm{eff,decay\text{-}only}} + 2^{-48}\,N_{\mathrm{eff,sgd\text{-}only}} + 2^{-47}\,N_{\mathrm{eff,sgd+decay}},
  ```

  where a source counted in $N_{\mathrm{eff,sgd\text{-}only}}$ has `use_sgd == true` and no `Exp` in
  `decay` (including `has_decay == false`), and a source in $N_{\mathrm{eff,sgd+decay}}$ has both
  `use_sgd == true` and `decay` reaching `Exp` (conservatively $2^{-47} = 4 \cdot 2^{-49}$,
  dominating $3 \cdot 2^{-49}$ and $2^{-48}$). Thus `epistemic-scope-1` never under-reports
  `marginal = true` across hosts when `has_decay == false`.

### 4.4 Bit-equal first-accept replay invariant (`D1`, `6.3-15`, `6.3-16`)

`ledgerApply` enforces **exact same-host bit-equality** (`memcmp == 0` on every `Float` cell of
`weights`, `bias`, `normalizer`, `preq_*`, `preq_*_comp`, `alpha`, `beta`) between incremental
append and full epoch replay:

1. **Beta `(alpha, beta)` always recomputed (`I4-D2` §5.2, `AV-2`):** on every `ledgerApply` call
   (both incremental append and full replay), `(alpha, beta)` are recomputed from
   `(policy.prior_alpha, policy.prior_beta)` via full `sumC` over `record.ledger` in ascending
   `ordinal` order (`<= 64` entries, pure T0, `0` extra compensation cells).
1. **During warm-up (`label_count < warmup_labels`):** `ledgerApply` appends/replaces the entry in
   `record.ledger` and recomputes `(alpha, beta)`. `normalizer_frozen = false`, `normalizer = []`,
   `weights = [0.0, ...]`, `bias = 0.0`, `preq_sgd_loss = 0.0`, `preq_sgd_loss_comp = 0.0`,
   `preq_beta_loss = 0.0`, `preq_beta_loss_comp = 0.0`, `preq_weight = 0.0`,
   `preq_weight_comp = 0.0`, `preq_count = 0`.
1. **At freeze boundary (`label_count == warmup_labels`):** compute `record.normalizer` via §3.3
   max-abs scaled two-pass T0, set `normalizer_frozen = true`, then initialize `w = 0`, `b = 0.0`,
   `preq_* = 0.0`, `preq_*_comp = 0.0`, `preq_count = 0`, `n = 0`, and execute `sgdScore` +
   `sgdStep` over entries `i = 0 .. warmup_labels - 1` in strict ascending `ordinal` order (without
   accumulating prequential loss on `0 .. warmup_labels - 1`).
1. **Incremental post-warmup append (`label_count > warmup_labels`, `predecessor` absent, `AV-2`):**
   `ledgerApply` starts from the stored `(weights, bias)` and stored exact two-double Neumaier
   states `(preq_sgd_loss, preq_sgd_loss_comp)`, `(preq_beta_loss, preq_beta_loss_comp)`,
   `(preq_weight, preq_weight_comp)` (§5.1) alongside `alpha_before` / `beta_before` (the prior-tail
   Beta counts before appending entry `n = label_count - 1`), executes the **exact same**
   `EpistemicOpEmitter` prequential sample loss + one Neumaier update step + `sgdScore` + `sgdStep`
   sequence for entry `n`, writes the updated `(acc', comp')` states, and recomputes final
   `(alpha, beta)` via full `sumC` over `record.ledger`.
1. **Full replay (`predecessor` present, `#alt:` excision/replacement, or `I5-4` replay test):**
   `ledgerApply` resets `w = 0`, `b = 0.0`, `alpha = prior_alpha`, `beta = prior_beta`,
   `preq_* = 0.0`, `preq_*_comp = 0.0`, `preq_count = 0`.
   - If `label_count < warmup_labels` (e.g., `#alt:` excision dropped `label_count` below
     `warmup_labels`): unfreeze `normalizer_frozen = false`, set `normalizer = []`, and recompute
     `(alpha, beta)` via `sumC` only.
   - If `label_count >= warmup_labels`: recompute `record.normalizer` via §3.3 over the first `W`
     entries in `record.ledger` (identical bits when `features` in `0..W-1` are unchanged;
     consistent when an `#alt:` entry in `0..W-1` was excised), set `normalizer_frozen = true`, and
     iterate `record.ledger` in ascending `ordinal` order `i = 0 .. label_count - 1` using the
     **exact same** `EpistemicOpEmitter` sequence (`sgdScore` + `sgdStep`, plus prequential loss +
     Neumaier step for `i >= warmup_labels`).
1. **Proof of bit-equality (`D1` §5.1, `AV-2`, `AV-11`):** on one process (`(libm, CPU ifunc)` fixed
   at load, `-ffp-contract=off` from `I4-2`, `FLT_EVAL_METHOD == 0`), persisting both `acc` and
   `comp` for all three `preq_*` sums ensures no compensation bits are folded/lost between appends,
   while `(alpha, beta)` always recompute over `record.ledger`. Because incremental append executes
   the identical VM opcode sequence in identical order on the identical `(acc, comp)` and `(w, b)`
   bit-patterns as steps `0 .. n` of full replay, every output double matches bit-for-bit
   (`memcmp == 0`).
1. **Transactional atomicity (`6.3-16`):** `ledgerApply` executes inside `verifyProcessEntry`'s
   enclosing VM mark. Any `EpistemicBudget`, `InvalidEpistemicState`, `EpistemicNumericFault`, or
   `TurnExhausted` releases the mark, leaving old `record.ledger`, `DefeaterRecord`s,
   `alpha`/`beta`, and `(weights, bias, normalizer, preq_*, preq_*_comp)` completely untouched. Cost
   per replay is `O(L * F)` (`<= 64 * 16 = 1,024` scalar operations at `ledger_cap = 64`).

______________________________________________________________________

## 5. Prequential validation, abstention and privileged drift epochs (`I5-5`)

### 5.1 Prequential validation and abstention criterion (`3.3-12`, `AV-2`, `ML-8`)

`CalibrationRecord` adds seven optional scalar fields under `model == "online_sgd"` (`14` cells
total, initialized to `0.0` / `0` with empty `textOf`, absent under `beta_reputation`):

- `preq_sgd_loss: Float` (`2` cells) and `preq_sgd_loss_comp: Float` (`2` cells): exact two-double
  Neumaier running state `(acc, comp)` of weighted out-of-sample SGD log-loss over
  `i >= warmup_labels`.
- `preq_beta_loss: Float` (`2` cells) and `preq_beta_loss_comp: Float` (`2` cells): exact Neumaier
  running state `(acc, comp)` of weighted out-of-sample Beta baseline log-loss over
  `i >= warmup_labels`.
- `preq_weight: Float` (`2` cells) and `preq_weight_comp: Float` (`2` cells): exact Neumaier running
  state `(acc, comp)` of `q_i` over `i >= warmup_labels`.
- `preq_count: Int` (`2` cells): count of post-warmup evaluated labels
  (`max(0, label_count - warmup_labels)`).

Named ABI constant in `epistemic_abi_ledger.hpp` (`ML-8`):
`inline constexpr double kPreqBetaProbFloor = 1e-12;`.

**Out-of-sample predict-before-update rule:** for each label `i >= warmup_labels` (`i` in ascending
`ordinal` order), **before** updating `(w, b)` or `(alpha, beta)` with `(y_i, q_i)`:

1. Evaluate current SGD prediction `(p_sgd, q_sgd) = sgdScore(w, b, x_i, normalizer)` (already
   bounded in `[9.3576e-14, 1 - 9.3576e-14]` because `z_c in [-30, 30]`).

1. Evaluate current Beta baseline `(p_beta, q_beta) = betaPair(alpha_before, beta_before)`, floored
   at `kPreqBetaProbFloor = 1e-12` (`p' = Max(kPreqBetaProbFloor, p_beta)` /
   `q' = Max(kPreqBetaProbFloor, q_beta)` when `y_i == 1` / `y_i == 0` so extreme priors never feed
   `0.0` into `Ln`).

1. Compute weighted sample log-losses (pair-accurate, zero `1 - p` subtraction; `T1`, `1` `Ln`
   each):

   ```math
   \ell_{\mathrm{sgd}, i} =
   \begin{cases}
     -q_i \ln(p_{\mathrm{sgd}}) & y_i = 1, \\
     -q_i \ln(q_{\mathrm{sgd}}) & y_i = 0,
   \end{cases}
   \qquad
   \ell_{\mathrm{beta}, i} =
   \begin{cases}
     -q_i \ln(\max(p_{\mathrm{beta}}, 10^{-12})) & y_i = 1, \\
     -q_i \ln(\max(q_{\mathrm{beta}}, 10^{-12})) & y_i = 0.
   \end{cases}
   ```

1. Advance each Neumaier state `(acc, comp)` with one step (`x = term`, starting from `(0.0, 0.0)`,
   which ensures `+0.0 + (-0.0) == +0.0` so `Ln(1.0)` never retains `-0.0`, `ML-8`), persist
   `(acc', comp')`, and increment `preq_count`.

1. **Then** update `(w, b)` via `sgdStep` and update `(alpha, beta)` via `sumC`.

**Deployment / abstention predicate (evaluated at query time in pure T0 arithmetic):**

```text
L_sgd  = preq_sgd_loss  + preq_sgd_loss_comp
L_beta = preq_beta_loss + preq_beta_loss_comp
W_preq = preq_weight    + preq_weight_comp
use_sgd = normalizer_frozen
       && (label_count >= policy.abstain_min_labels)
       && (W_preq > 0.0)
       && ((L_beta - L_sgd) >= policy.abstain_margin * W_preq)
```

**Confirmed `vagent-policy-3` defaults (`I4-D2` ML minor 7):** `warmup_labels = 20`,
`abstain_min_labels = 30` (yielding `10` out-of-sample prequential labels before SGD can first
override Beta), and `abstain_margin = 0.01` nats per weighted label. Evaluating
`(L_beta - L_sgd) >= abstain_margin * W_preq` avoids division and compares stored bits in **T0**, so
no host-dependent `Exp`/`Ln` runs when deciding abstention at query time. Calibration and validation
remain strictly independent of candidate selection (only committed verification labels train or
score prequential loss; query reads never mutate learning state).

### 5.2 Privileged drift percepts, `P2-4` Reset, and `O(1)` model epochs (`3.3-10`, `6.3-20`)

**`P2-4` health `Reset` extension (`I4-D2` §5.3, `ML-2`, `AV-3`):** when a `P2-4` health `Reset`
commits on a profile, for each `CalibrationRecord` of that profile, alongside `I4-D2` §5.3's ledger
unlink, `label_count = 0`, `next_ordinal = 0`, `ledger_cells = 0`, `gate_* = 0`, and
`(alpha, beta) = (prior_alpha, prior_beta)`:

1. If `policy.model == "online_sgd"`, atomically reset `weights` to `[0.0, ...]` (`F` zeros),
   `bias = 0.0`, `normalizer = []`, `normalizer_frozen = false`, `preq_sgd_loss = 0.0`,
   `preq_sgd_loss_comp = 0.0`, `preq_beta_loss = 0.0`, `preq_beta_loss_comp = 0.0`,
   `preq_weight = 0.0`, `preq_weight_comp = 0.0`, `preq_count = 0`.
1. Sweep `record.defeaters`: count active entries (`<= epistemic_defeater_cap`), subtract that count
   from `EpistemicDefeaterCounter.entries`, and unlink `record.defeaters` to `[]` in `O(1)` (`1`
   `Break` + `1` `Link`).

**`SignedKind::Drift` (`I5-5`):** `I5-5` introduces **`SignedKind::Drift`** (`kind: "drift"`) in
`epistemic_adapter_wire.hpp` as an authenticated member of the `I3-3a` tagged union, sharing
`SignedHeader` and `kDomainVagentSigned` (`"xanadu-vagent-signed-v1\n"`):

1. **`EpistemicDriftGrant` (`drift_grants.hpp` / `agent_executor_drift.cpp`):**
   - Host-issued grant parallel to `EpistemicVerifyGrant` / `EpistemicHealthGrant`: `id` (`1..64`
     B), `issuer` (`64` hex), `trust` (`PinnedTrust` or `DelegatedTrust { master }`),
     `target_audience` (`64` hex), `predicates` (`1..N` `(predicate, domain)` pairs),
     `allowed_sources` (optional closed list of principal tokens, or wildcard for all bound sources
     of the predicate/domain), `lifetime` (`CLOCK_BOOTTIME`), `max_pending`.
   - Enforces the host-wide **`F14` self-certification ban**: neither `issuer` nor `master` may
     match any bound source principal or master on any actor of the executor (`SelfCertification`).
1. **`DriftPayload` (`kind: "drift"`):**
   - `SignedHeader`: all 9 required fields + optional `expires`; `low_watermark` refused
     (`MalformedMessage`).
   - Closed canonical bencode dict:
     - `"d"`: `domain` (identifier `1..256` B)
     - `"e"`: `expected_model_epoch` (`Int >= 0`; prevents replayed/stale drift from double-bumping)
     - `"p"`: `predicate` (identifier `1..256` B)
     - `"r"`: `reason` (identifier `1..64` B, e.g. `"concept_drift"`)
     - `"s"`?: `sources` (optional non-empty list of 64-hex source principals; absent targets all
       `CalibrationRecord`s of `(predicate, domain)`)
     - `"x"`: `policy` (`64` hex `policyHash`)
   - **Replay protection (`EpistemicDriftFloor`, `AV-7`, `ML-8`):** per-`(issuer, incarnation)`
     monotonic sequence floor stored in `agent.drift_floors` (`agent + d.epistemic`). Each
     `EpistemicDriftFloor` record occupies **`11` cells** (`1` root `"EpistemicDriftFloor"` + `5`
     fields × `2`):
     - `issuer: Str` (`2` cells): `64`-hex canonical drift issuer key.
     - `incarnation: Int` (`2` cells): `header.incarnation`.
     - `highest_seq: Int` (`2` cells): monotonic sequence floor (`header.sequence <= highest_seq`
       refuses `StaleSequence`).
     - `last_wall: Float` (`2` cells): mapped host wall receipt time (empty `textOf`).
     - `last_turn: Int` (`2` cells): `EpistemicTurnCounter.turns` when last updated.
     - **Cap-overflow rules (`epistemic_drift_issuer_cap = 4`, `epistemic_drift_floor_cap = 2`, `8`
       records / `88` cells max):**
       - If an issuer already has `epistemic_drift_floor_cap` (`2`) incarnation floors and a
         strictly higher `header.incarnation` commits, **evict the lowest-`incarnation` floor** for
         that issuer; if `header.incarnation < min_retained_incarnation` for that issuer, refuse
         `StaleIncarnation` (`Terminal`).
       - If a new distinct issuer arrives when
         `distinct_drift_issuers >= epistemic_drift_issuer_cap` (`4`), **refuse `EpistemicBudget`**
         without evicting any existing issuer's floors.
1. **Atomic `driftEntry` turn (`epistemic_emit_learning.cpp`, `O(1)` per record, `AV-7`, `ML-8`):**
   - **Exempt host cell admission (`AV-7`):** because `driftEntry` is an authorized epoch reset that
     reclaims `record.ledger` cells while allocating at most `1` new `EpistemicDriftFloor`
     (`11`–`13` cells), the host admits `driftEntry` using **`admitCells(state, true, netDelta)`**
     (exempt `1/16` headroom path, matching `P2-4` `Reset`, refusing `EpistemicBudget` only if the
     exempt ceiling is exhausted).
   - Validate `policyHash` (`PolicyMismatch`), `EpistemicDriftGrant` (`UnknownDriftGrant` /
     `UnauthorizedDriftAction`), `F14` (`SelfCertification`), and `EpistemicDriftFloor`
     (`StaleSequence` / `StaleIncarnation` / `EpistemicBudget`).
   - Verify `record.model_epoch == payload.expected_model_epoch` on every targeted active
     `CalibrationRecord` (§3.2). **Wildcard note (`ML-8`):** when `"s"` is absent, **all** active
     `CalibrationRecord`s for `(predicate, domain)` must match `expected_model_epoch`; if sources
     have diverged in `model_epoch` (e.g., from `ML-7` or prior targeted drift), wildcard drift
     refuses **`StaleDriftEpoch`** atomically with zero writes and the operator targets per-source
     `"s"` explicitly.
   - For each targeted `CalibrationRecord` inside one VM mark:
     1. Subtract `record.label_count` from `EpistemicLedgerCounter.entries`.
     1. Unlink `record.ledger` in **`O(1)`** (`1` `Break` + `1` `Link` to empty `[]`), set
        `record.label_count = 0`, `record.next_ordinal = 0`, `record.ledger_cells = 0`.
     1. Advance `record.model_epoch += 1` and recompute `record.key_hash` over
        `(principal, predicate, domain, calibration_epoch, model_epoch, feature_schema)`.
     1. Reset `record.alpha = policy.prior_alpha`, `record.beta = policy.prior_beta`. If
        `policy.model == "online_sgd"`, reset `weights` to `[0.0, ...]`, `bias = 0.0`,
        `normalizer = []`, `normalizer_frozen = false`, `preq_sgd_loss = 0.0`,
        `preq_sgd_loss_comp = 0.0`, `preq_beta_loss = 0.0`, `preq_beta_loss_comp = 0.0`,
        `preq_weight = 0.0`, `preq_weight_comp = 0.0`, `preq_count = 0`.
     1. Perform a bounded lazy sweep of at most `16` expired entries from `record.defeaters`
        (`now - acquired_at > max(max_age, feedback_horizon) + acquired_uncertainty`),
        **decrementing `EpistemicDefeaterCounter.entries` by `1` for every excised expired entry**
        and **retaining all unexpired defeaters** so a refuted pre-drift event cannot be replayed
        immediately after drift.
     1. Preserve `profile.faulted`, `profile.reasons`, `profile.actions`, and all `gate_*` counters
        (`P19` §2.2: model/epoch reset never clears a hardware fault).
   - Call `rtBumpStateVersion()` once on commit (`I4-D2` §4.2 row 12).
1. **Cross-epoch expiration (`3.3-4`, `2.1-40`, `8.2-R3a`, `U-8`):**
   - Old observations retain their stamped `obs.model_epoch < record.model_epoch`.
   - Any delayed label or verification targeting an old-epoch observation fails `ledgerApply`'s
     `obs.model_epoch != record.model_epoch` check and settles cleanly to **`ExpiredLabel`**.
   - Query eligibility (`I4-D2` §8.1) adds check (8): an observation with
     `obs.model_epoch != record.model_epoch` is ineligible for scoring, ensuring new-epoch queries
     require fresh post-drift observations (`remaining-plan.md:1463`).
   - Same-program checkpoint/resume preserves `model_epoch`, `feature_schema`, `weights`, `bias`,
     `normalizer`, `preq_*`, `preq_*_comp`, and `VerificationTokens` / query-version mappings
     (`U-8`), while invalid continuations on `EpistemicStateVersion` mismatch refuse
     `StaleEpistemicQuery`.

______________________________________________________________________

## 6. Refusal vocabulary, cell budget census, translator table and acceptance tests

### 6.1 `I5` refusal vocabulary

| Code                      | Layer / Channel                  | Slice  | Meaning                                                                                  |
| ------------------------- | -------------------------------- | ------ | ---------------------------------------------------------------------------------------- |
| `DefeatedObservation`     | Ingestion (`observeEntry`)       | `I5-2` | Candidate matches active unexpired `DefeaterRecord` (`Terminal`, uncounted).             |
| `UnknownContextFeature`   | Static checker (`check-runtime`) | `I5-3` | Unknown/duplicate key in `context:`, missing `agent.<f>`, built-in override, non-`Float` |
| `UnsupportedRiskModel`    | Static checker (`check-runtime`) | `I5-4` | `risk: "lcb"` paired with `model: "online_sgd"` (mapped from `PolicyIssueCode`).         |
| `StaleDriftEpoch`         | Drift adapter / `driftEntry`     | `I5-5` | `payload.expected_model_epoch != record.model_epoch` (`NeedsHostAction`).                |
| `UnknownDriftGrant`       | Drift adapter                    | `I5-5` | No matching active `EpistemicDriftGrant` for `(audience, issuer)`.                       |
| `UnauthorizedDriftAction` | Drift adapter / `driftEntry`     | `I5-5` | Grant expired or predicate/domain/source outside grant scope.                            |
| `ExpiredLabel`            | `ledgerApply` (`I5-1a` reused)   | `I5-5` | Stale `model_epoch`, `feature_schema`, `counted_codes_version`, or past horizon.         |
| `EpistemicBudget`         | Host `admitCells` / `W3` / drift | `I5-2` | `defeater_cap`, `defeater_global_cap`, `drift_issuer_cap`, `ledger_cap`, or cell ceiling |

### 6.2 `epistemic_limits.hpp`, `EpistemicLimits::validate()`, and `system_docs` (`AV-10`)

| Setting (`vagent.epistemic_…`) | Default | Range / Constraint            | Slice  |
| ------------------------------ | ------- | ----------------------------- | ------ |
| `defeater_cap`                 | `32`    | Int in `[1, 1024]` per record | `I5-2` |
| `defeater_global_cap`          | `64`    | Int in `[defeater_cap, 2048]` | `I5-2` |
| `drift_issuer_cap`             | `4`     | Int in `[1, 64]`              | `I5-5` |
| `drift_floor_cap`              | `2`     | Int in `[1, 16]` per issuer   | `I5-5` |

Per `remaining-plan.md:149–150` (`AV-10`), `I5-2` and `I5-5` explicitly extend:

- `EpistemicLimits::validate()` (`epistemic_limits.hpp`): enforces `defeaterCap in [1, 1024]`,
  `defeaterGlobalCap in [defeaterCap, 2048]`, `driftIssuerCap in [1, 64]`, and
  `driftFloorCap in [1, 16]` (returning typed `EpistemicLimitError` variants on violation);
- `defaultSettingSpecs()` and `AgentSettings::fromModel` (`agent_settings.{hpp,cpp}`);
- `system_docs.{hpp,cpp}` and `system_docs_test.cpp` entries documenting all four settings.

### 6.3 Reconciled cell budget census & `32,768 B` upgrade-scratch proof (`AV-5`)

Reconciled directly with `I4-D2` §9.2 (`1,145` fixed + `7,424` ledger) and `V-D` §6.2 (`5,502`
verification = `14,071` combined base):

| Component                                                          | Cells        | Basis                                                                                    |
| ------------------------------------------------------------------ | ------------ | ---------------------------------------------------------------------------------------- |
| `I4-D2` §9.2 fixed headers + lineage + policy + `32` tokens        | `1,145`      | `15` headers + `91` lineage + `79` policy/groups + `960` tokens                          |
| `I4-D2` §9.2 global ledger reserve (`256` × `29` at `F_ref = 4`)   | `7,424`      | `5,888` Beta-only (`23` cells); `10,496` at `F_max = 16` (`41` cells)                    |
| `V-D` §6.2 verification reserve (floors, journal, pending, vers)   | `5,502`      | `14` + `352` + `1,024` + `192` + `336` + `3,584`                                         |
| `EpistemicDefeaterCounter` + `EpistemicDriftFloor` (`4 × 2 × 11`)  | `91`         | `3` (`Fate::Carried`) + `88` (`drift_issuer_cap * drift_floor_cap`)                      |
| `DefeaterRecord` global cap (`epistemic_defeater_global_cap = 64`) | `1,216`      | `64 × 19` cells (`1` root + `9` fields × `2`, no `evidence_link`)                        |
| **Total `I4-D2` + `V-D` + `I5-D` fixed & saturated reserve**       | **`15,378`** | Leaves **`9,198`** cells for active sources (`F_ref = 4` baseline)                       |
| Per-source `online_sgd` (`F_ref = 4`, `4` obs/source)              | `733`        | `669` (`I4-D2`) + `2` (`defeaters` head) + `46` (`24` norm + `8` w/b + `14` preq) + `16` |
| **`12` active `online_sgd` sources (`F = 4`, `12 × 733`)**         | **`8,796`**  | Total **`24,174 <= 24,576`** (`402` cells headroom)                                      |

- **Beta-only (`beta_reputation`):** `13,842` reserve (`5,888` ledger) -> **`15` active sources**
  (`15 × 671 = 10,065`, `669` cells headroom).
- **Max features (`online_sgd`, `F_max = 16`):** `18,450` reserve (`10,496` ledger) and **`853`**
  cells/source (`669 + 2 + 118` \[`84` norm + `20` w/b + `14` preq\] + `64` \[`4 × 16`\]) -> **`7`
  active sources** (`7 × 853 = 5,971`, **`24,421 <= 24,576`**, `155` cells headroom).
- **Checkpoint value-operations:** `24,421 × ~2 = ~48,842` epistemic ops + `~3,000` actor ops =
  `~51,842 < 65,536` (`> 20%` headroom).
- **32 KiB upgrade-scratch gate (`distinctTextBytes + q.fixedBytes <= 32,768`, `AV-5`,
  `epistemic_translate.cpp:301–343, 765–772`):**
  1. **Zero text from canonical numeric cells:** All `I5` numeric cells (`weights`, `bias`,
     `normalizer`, `preq_*`, `preq_*_comp`, `acquired_at`, `acquired_uncertainty`, `incarnation`,
     `created_turn`, `last_wall`, `last_turn`) carry empty `textOf` (`""`), and **both**
     `Copier::copyCell` (`epistemic_translate.cpp:839–879`, specifically `:851`) and
     `distinctTextBytes` (`epistemic_translate.cpp:301–343`, specifically `:324`) omit
     interning/counting `textOf` for typed numeric cells (`Double`/`Int64`/`Bool`) **only** when
     `textOf.empty() || textOf == xanadu::scalarValue(v).text` (preserving `Hasher::rendered` parity
     at `:1220–1234` for non-canonical user-spelled scalars while preventing false `PeakCopyBudget`
     refusals after `checkpoint -> resume -> upgrade`, `0 B` for canonical numeric cells).
  1. **Bounded `DefeaterRecord` text (`<= 7.25 KiB` worst case for `64` defeaters):**
     `64 × (48 B event_id + 32 B digest_prefix + 32 B key_hash) = 7,168 B` plus `<= 8 × 32 B`
     `clock_instance = 256 B`, with `evidence_ref` shared with `VerificationVersion`.
  1. **Combined actor scratch accounting:** `q.fixedBytes` (`~3,800 B`) + fixed ABI/schema/status
     literals (`~1,800 B`) + `12` sources & `8` clock segments (`~1,500 B`) + `64` worst-case
     defeaters (`~7,424 B`) + `32` tokens / `16` journals / `8` pending / `48` obs / `256`
     ledger-and-version records (`~11–14 KiB` under operational `<= 48 B` identifier lengths) =
     **`~26–29 KiB <= 32,768 B`**. *(If a workload fills all `256` ledger/version slots with
     pathological `256 B` `event_id`s and `64 B` `evidence_ref`s, `planTranslation` enforces the
     hard `32,768 B` ceiling deterministically via `TransferCode::PeakCopyBudget`,
     `"scratch bytes"`.)*

### 6.4 `kEpistemicShapeVersion` (`3 -> 7`), `OwnedStructure`, and coverage (`AV-9`)

Each `I5` structural slice bumps `kEpistemicShapeVersion` (`epistemic_shape.hpp:30`) and deletes old
shape readers (old checkpoints refuse `TransferCode::UnknownShapeVersion`):

- `I5-2` (`3 -> 4`): adds `EpistemicDefeaterCounter`, `CalibrationRecord.defeaters`
  (`DefeaterRecord` with scalar `evidence_ref`, no `d.clone`), and `kRetiredByRefute`.
- `I5-3` (`4 -> 5`): adds `predicate.feature_schema` (`Fate::Carried`),
  `CalibrationRecord.normalizer` (`NormalizerSlot` list), and `CalibrationRecord.normalizer_frozen`.
- `I5-4` (`5 -> 6`): populates `CalibrationRecord.weights` and `CalibrationRecord.bias`
  (`List<Float>` / `Float` copied bit-equal).
- `I5-5` (`6 -> 7`): adds `preq_sgd_loss`, `preq_sgd_loss_comp`, `preq_beta_loss`,
  `preq_beta_loss_comp`, `preq_weight`, `preq_weight_comp`, `preq_count`, and `agent.drift_floors`
  (`EpistemicDriftFloor`).

| `id`                      | `dimension`       | `where`            | `since` | `resume`  | `upgrade` | Bit-equal doubles / notes                                                                        |
| ------------------------- | ----------------- | ------------------ | ------- | --------- | --------- | ------------------------------------------------------------------------------------------------ |
| `agent.defeater_entries`  | `d.epistemic`     | `agent rank`       | `4`     | `Carried` | `Carried` | Lazy `3`-cell `EpistemicDefeaterCounter`; `entries > 0` sets `probe.populated`.                  |
| `calibration.defeaters`   | `d.vars`/`d.grab` | `profile rank`     | `4`     | `Carried` | `Carried` | `acquired_at`, `acquired_uncertainty` bit-equal (`0 B` `textOf`); `evidence_ref` scalar only.    |
| `policy.feature_schema`   | `d.vars`          | `predicate master` | `5`     | `Carried` | `Carried` | `Int64`; carried across `I5` (live `features`/`model` migration handled in `T2`).                |
| `calibration.normalizer`  | `d.vars`/`d.grab` | `profile rank`     | `5`     | `Carried` | `Carried` | `mean`, `scale` bit-equal; `normalizer_frozen` carried (`"profile rank"` for `ownsCalibField`).  |
| `calibration.sgd_weights` | `d.vars`/`d.grab` | `profile rank`     | `6`     | `Carried` | `Carried` | `weights` (`List<Float>`) and `bias` (`Float`) bit-equal; never recomputed on transfer.          |
| `calibration.prequential` | `d.vars`          | `profile rank`     | `7`     | `Carried` | `Carried` | `preq_*`, `preq_*_comp` bit-equal; `preq_count` carried.                                         |
| `agent.drift_floors`      | `d.epistemic`     | `agent rank`       | `7`     | `Carried` | `Carried` | Per-`(issuer, incarnation)` `EpistemicDriftFloor` records carried intact; `last_wall` bit-equal. |

**Coverage oracle & `ownsCalibField` (`tools/check-translator-coverage.py`, `AV-9`):**

- `kRetiredByRefute` matches **`VALUE_CONSTANTS`** (`RetiredBy[A-Z]\w*`) at
  `tools/check-translator-coverage.py:25` (not `FIELD_PREFIXES`). Any non-field `kDefeater*` /
  `kDrift*` / `kNormalizer*` / `kPreq*` value constants added to `epistemic_abi_*.hpp` are added to
  `VALUE_CONSTANTS`, while `FIELD_PREFIXES` adds `"kDefeater"`, `"kNormalizer"`, `"kDrift"`, and
  `"kPreq"`.
- In `epistemic_translate_registry.cpp:842–846`, `ownsCalibField` accepts
  `entry.where == "profile rank"` (where `calibration_record` and the additive `CalibrationRecord`
  fields above are registered) or is extended to also match `"calibration field"` if split entries
  use that tag.

### 6.5 `I5-4` reference vectors, `caps()` formulas, and mutants (`ML-6`, `AV-11`)

`tools/vagent-epistemic/vagent_epistemic_reference.py` adds four `I5` vector classes to
`tests/samples/vagent/epistemic_vectors.tsv` (`mpmath==1.4.1`, zero libm imports verified by
`check_no_libm.sh`, `L = 0x1p-51`, `u = 0x1p-53`):

1. **`norm_fit` (pure T0, `0` libm calls):** two-pass max-abs scaled mean/std + `feature_floor`
   (`bits.*` exact), including `warmup_labels = 1`, constant (`M == 0`) features, `1e8 + 1e-3`
   offset features, `|x| ~ 1e200` scaled variance, and `refuse` (`|x| > DBL_MAX / (2W)` ->
   `EpistemicNumericFault`; non-finite `x` -> `InvalidEpistemicState`).
   - `caps()`: `cap(mean_j) = 8 * u * max(1.0, (1/W) * sum_i |x_{i,j}|)`; `cap(scale_j) = 0` when
     `M == 0` or `std_j < feature_floor`, else `32 * u * (scale_j + max_i |x_{i,j}|)` (accounting
     for cancellation conditioning $\max_i |x_{i,j}| / \mathrm{std}_j$).
1. **`sgd_score` (`1` `Exp`, T1):** normalized/clipped feature dot-product `sumC` (`bits.x_norm_*`,
   `bits.z`, `bits.z_c`), `sigmoid` pair (`out.p_hat`, `out.q_hat`, `bound.*`), `F = 0`
   intercept-only case, and `refuse` cases (`scale <= 0`, `feature_clip <= 0`, mismatched list
   lengths, non-finite inputs -> `InvalidEpistemicState`; `|w_j * x_norm_j|` / `|z|` overflow ->
   `EpistemicNumericFault`).
   - `caps()`: `cap(z) = 16 * u * (|bias| + sum_j |w_j * x_norm_j|)` (plus
     `sum_j |w_j| * cap(x_norm_j)`); `cap(z_c) = 0` if `|z| > 30`, else `cap(z)`;
     `cap(p_hat) = (2^{-49} + cap(z_c)) * p_hat` and `cap(q_hat) = (2^{-49} + cap(z_c)) * q_hat`.
1. **`sgd_step` (pure T0, `0` libm calls):** 1-step hand-verified case (§4.2), `F = 0` bias-only
   case, `eta0 * lambda_reg == 1.0` maximal shrinkage, and `refuse` cases (`y not in {0, 1}`,
   `q <= 0` / `q > 1`, `n < 0`, `eta0 <= 0`, `lambda_reg <= 0`, `eta0 * lambda_reg > 1.0`,
   `weight_clip <= 0`, `p_hat`/`q_hat` outside `[0, 1]`, non-finite inputs ->
   `InvalidEpistemicState`; `raw_w_j`/`raw_b` overflow -> `EpistemicNumericFault`).
   - `caps()`: `cap(w_j') = 0` if clipped to `±weight_clip`, else
     `16 * u * (weight_clip + gamma_n * |w_j| + eta_n * q * |x_norm_j|)`; `cap(b') = 0` if clipped,
     else `16 * u * (weight_clip + gamma_n * |b| + eta_n * q)`.
1. **`sgd_stream` (`30`-step coupled stream: `20` warm-up + `10` post-warmup `Exp`/`Ln`):**
   propagates running bounds `(B_{w,j}, B_b, B_{preq_sgd}, B_{preq_beta}, B_{preq_weight})` across
   every step `i = 20 .. 29` using `I4-D1` §4.2's `+ - * / Exp Ln neumaier` rules (with `4u` libm
   bound on each `Exp` in `sigmoid` and each `Ln` in sample loss, feeding `B_{w',j}, B_{b'}` into
   step `i + 1`). Outputs final `weights`, `bias`, `preq_sgd_loss + preq_sgd_loss_comp`,
   `preq_beta_loss + preq_beta_loss_comp`, `preq_weight + preq_weight_comp`, and `decision.*`
   (`use_sgd`, `firm` margin) checked in `host`, `perturb` (`0..2` ulp on `Exp`/`Ln`), and `mutant`
   modes.
   - `caps()`: `cap(w_j), cap(b) <= 2^{-42}`; `cap(preq_sgd_loss), cap(preq_beta_loss) <= 2^{-43} *`
     `max(1.0, preq_weight)`; `cap(preq_weight) <= 16 * u * preq_weight` (T0 `bits.preq_weight`
     exact); `decision.guard = 4 * (bound(preq_beta_loss) + bound(preq_sgd_loss) + u *`
     `abstain_margin * preq_weight)`.

**Mandatory mutants (all 5 must be rejected by `check_vectors.py` and C++
`VagentEpistemicVectors`):**

- `sgd_naive_norm`: one-pass `E[x^2] - E[x]^2` variance (rejected on `1e8 + 1e-3` `norm_fit` cases).
- `sgd_plain_dot`: uncompensated `Add` loop for `z` (rejected on cancelling `sgd_score` vector).
- `sgd_unclamped_logit`: omits `clamp(z, -30, 30)` before `sigmoid` (rejected on `|z| > 30`).
- `sgd_q_on_l2`: multiplies `lambda_reg * w` by `q` (rejected on `q < 1.0` `sgd_step` cases).
- `sgd_one_minus_p`: computes `p_hat - 1.0` instead of `-q_hat` for `y = 1` (rejected near `p = 1`).

### 6.6 Slice acceptance test matrix (`I5-2`..`I5-5`)

| Slice  | Test file & key acceptance assertions                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   |
| ------ | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `I5-2` | `vagent_epistemic_defeater_test.cpp`: refutation excises `support_S` keeping sibling supports (`8.2-R1d`); last support drops clause + settles `-pred`; `DefeatedObservation` blocks replay/relay (with `m8` `rtClockRebase`) within `max(max_age, feedback_horizon)`; fresh `event_id` reopens; `predecessor` `y=0->1` clears defeater by `(event_id, incarnation)` and restores only current eligible reading using `(incarnation, sequence)` order (never superseded, `8.2-R1e`); `#alt:` retraction on `confirm -> refute` clears competing defeater & restores eligible support; `P2-4` `Reset` sweeps defeaters (`EpistemicDefeaterCounter`); `epistemic_defeater_cap` refuses `EpistemicBudget`; re-derivation check (`DF-6`); translator `shape = 4` parity & `<= 32 KiB` scratch.                                              |
| `I5-3` | `vagent_epistemic_features_test.cpp`: `Assert ... with context: { ... }` parsing & `UnknownContextFeature` diagnostics (missing `agent.<f>`, unknown key, built-in override, non-`Float` var); built-ins (`health_fraction` gated by `m7`, continuous-only `variance`); per-source isolated `obs.features` (`8.2-R1b`); `F = 0` intercept-only allowed; max-abs scaled two-pass T0 normalizer freezes at `warmup_labels` and matches `norm_fit` `bits.*` (incl. `1e200` / `M == 0`); strict `PolicyChanged` preserved in `I5-3`; `ML-7` split unlinks old `ledger` & migrates unexpired defeaters; translator `shape = 5` parity.                                                                                                                                                                                                       |
| `I5-4` | `vagent_epistemic_sgd_test.cpp`: `online_sgd` admitted & `lcb` refused `UnsupportedRiskModel`; `VagentEpistemicVectors` passes all `sgd_*` vectors (`caps()`, `perturb`) and rejects all 5 mutants; pre-clamp `NaN` in `sgdStep` & `CallbackFault -> EpistemicNumericFault` tested; warm-up Beta fallback (`3.3-6`); `B_s` `marginal = true` when `has_decay == false`; same-host `memcmp` bit-equal replay vs incremental append; `#alt:` excision `< warmup_labels` unfreezes & replays; `P2-4` `Reset` resets SGD/normalizer/preq; rollback atomicity (`6.3-16`); `shape = 6` bit-equal transfer; `8.P6-3` Standing check re-run.                                                                                                                                                                                                    |
| `I5-5` | `vagent_epistemic_epoch_test.cpp`: `SignedKind::Drift` + `EpistemicDriftGrant` (`F14` self-cert ban, `EpistemicDriftFloor` `11`-cell eviction/cap, wildcard `StaleDriftEpoch` on diverged epochs, `StaleSequence`, exempt `admitCells` `O(1)` reset keeping fault latches & unexpired defeaters while decrementing counter on lazy sweep); `ExpiredLabel` across `model_epoch`; prequential validation (`kPreqBetaProbFloor`, `preq_*_comp` `memcmp == 0`) abstains to Beta when `label_count < 30` or `mean_beta - mean_sgd < 0.01` and activates on separable stream; same-program resume preserves model/query versions (`U-8`); `AFullEpistemicBudgetStillCheckpoints` at `24,576` cells + `<= 32 KiB` saturated scratch gate + `PeakCopyBudget` on oversized text; `tools/check-translator-coverage.py` 100% clean at `shape = 7`. |

______________________________________________________________________

## 7. Round 1 & Round 2 finding disposition (ML Gate & ARCH/VM + NUM)

### 7.1 Round 1 finding disposition (Rev 2)

| Finding | Reviewer    | Severity | Disposition & Rev 2 section                                                                                                                                                                                                                                                                              |
| ------- | ----------- | -------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `ML-1`  | ML Gate     | BLOCKING | Adopted with `AV-6`. Matched `DefeaterRecord` by `(defeaterEventKey(event_id), incarnation)` and added `#alt:` defeater clearance, restoration check, `< warmup_labels` unfreeze, and full SGD/preq replay on `confirm -> refute` (`§2.2`).                                                              |
| `ML-2`  | ML Gate     | BLOCKING | Adopted with `AV-4`. Extended `P2-4` `Reset` to SGD/normalizer/preq + defeater sweep (`§5.2`); specified unique active-`CalibrationRecord` lookup (`§3.2`), strict `PolicyChanged` in `I5-3` (`T2` migrates), and `O(1)` ledger unlink + defeater migration on `ML-7`/`T2` splits (`§3.2`).              |
| `ML-3`  | ML Gate     | BLOCKING | Adopted with `AV-1`. Added full entry preconditions & pre-clamp `finite()` / overflow guards in `sgdStep` (`§4.2`) and max-abs scaling (`M = max_i \|d_{i,j}\|`) + overflow guards in `norm_fit` (`§3.3`).                                                                                               |
| `ML-4`  | ML Gate     | MAJOR    | Adopted. Updated `§2.2(b)` restoration order to lexicographic `(incarnation, sequence)` and added `rtClockRebase` (`m8`) to `observeEntry` defeater matching (`§2.3`).                                                                                                                                   |
| `ML-5`  | ML Gate     | MAJOR    | Adopted. Extended `pool_guard` / `B_s` in `§4.3` to include `sigmoid` T1 error ($2^{-48}\,N_{\mathrm{eff,sgd\text{-}only}}$, $2^{-47}\,N_{\mathrm{eff,sgd+decay}}$) even when `has_decay == false`.                                                                                                      |
| `ML-6`  | ML Gate     | MAJOR    | Adopted with `AV-11`. Specified explicit `caps()` formulas and multi-step `Exp`/`Ln` running-bound propagation for all 4 `§6.5` vector classes, and defined `F = 0` (`features == []`) intercept-only `online_sgd` consistently (`§3.2`, `§3.3`, `§4.2`).                                                |
| `ML-7`  | ML Gate     | MINOR    | Adopted with `AV-3`/`AV-5`. Fixed `normalizer_frozen` (+2) and `preq_*_comp` (+6) census counts (`§6.3`) and extended `V-D` `processingReserve` / `worstCaseDelta` for `entryCells(F)` (`<= 41`) and `defeaterDelta = 21` (`§1.3`).                                                                      |
| `ML-8`  | ML Gate     | MINOR    | Adopted with `AV-7`/`AV-8`. Named `kPreqBetaProbFloor = 1e-12` + `sumC` `+0.0` note (`§5.1`), required `var <f>: Float` on `agent` (`§3.1`), enumerated `EpistemicDriftFloor` (`§5.2`), and noted wildcard `StaleDriftEpoch` (`§5.2`).                                                                   |
| `AV-1`  | ARCH/VM+NUM | BLOCKING | Adopted with `ML-3`. Split pure-arithmetic `EpistemicOpEmitter` scalar builders from list adapters, gave `sgd_step` fixed `w0..w15` `ScopedEvaluate` slots, pre-guarded `x_j - mean_j` / `Abs(delta_j) <= feature_clip * scale_j`, and mapped `CallbackFault -> EpistemicNumericFault` (`§1.2`, `§4.2`). |
| `AV-2`  | ARCH/VM+NUM | BLOCKING | Adopted. Recomputed `(alpha, beta)` via full `sumC` over `record.ledger` (`I4-D2` `§5.2`) and persisted `preq_*_comp` (`+6` cells) exact `(acc, comp)` Neumaier states for guaranteed `memcmp == 0` incremental/replay bit-equality (`§4.4`, `§5.1`, `§6.3`).                                            |
| `AV-3`  | ARCH/VM+NUM | BLOCKING | Adopted. Dropped `DefeaterRecord.evidence_link` (`19` cells, retaining scalar `evidence_ref`), removed `defeater_cells`, decremented `EpistemicDefeaterCounter.entries` on every expiry/`Reset` sweep (`§2.3`, `§5.2`), and aligned host `admitCells` reserve (`§1.3`).                                  |
| `AV-4`  | ARCH/VM+NUM | BLOCKING | Adopted with `ML-2`. Kept `checkPredicateKeys` strict (`PolicyChanged`) in `I5-3` (deferring live `features`/`model` migration to `T2`) and added `O(1)` ledger unlink + unexpired defeater migration on `ML-7`/`T2` splits (`§3.2`).                                                                    |
| `AV-5`  | ARCH/VM+NUM | BLOCKING | Adopted. Tightened `DefeaterRecord` text bounds (`key_hash`, `digest_prefix`, `event_id <= 48 B`), enforced empty `textOf` on all numeric cells, proved `<= 32,768 B` scratch budget honestly (`§6.3`), and fixed `733`/`853` SGD source cell counts (`§6.3`).                                           |
| `AV-6`  | ARCH/VM+NUM | MAJOR    | Adopted with `ML-1`. Required full SGD/preq replay on every `CalibrationRecord` modified by `#alt:` excision/replacement, unfreezing `normalizer_frozen = false` and resetting `normalizer`/`weights`/`bias`/`preq_*` if `label_count < warmup_labels` (`§2.2`, `§4.4`).                                 |
| `AV-7`  | ARCH/VM+NUM | MAJOR    | Adopted. Standardized `EpistemicDriftFloor` name, enumerated its `5` fields (`11` cells), defined per-issuer lowest-incarnation eviction vs cross-issuer `EpistemicBudget` refusal, and specified exempt `admitCells(state, true)` for `driftEntry` (`§5.2`).                                            |
| `AV-8`  | ARCH/VM+NUM | MAJOR    | Adopted with `ML-8`. Required every non-built-in `policy.features` name `f` to exist as `var <f>: Float` on `agent` (usable by `observeEntry`), with `Assert ... with context:` overriding per `assert` site (`§3.1`, `§3.2`).                                                                           |
| `AV-9`  | ARCH/VM+NUM | MINOR    | Adopted. Reclassified `kRetiredByRefute` under `VALUE_CONSTANTS` in `check-translator-coverage.py` and aligned `"profile rank"` / `ownsCalibField` registration (`§6.4`).                                                                                                                                |
| `AV-10` | ARCH/VM+NUM | MINOR    | Adopted. Added `EpistemicLimits::validate()`, `AgentSettings::fromModel`, and `system_docs.{hpp,cpp}` / `system_docs_test.cpp` registration requirements (`§6.2`).                                                                                                                                       |
| `AV-11` | ARCH/VM+NUM | MINOR    | Adopted. Noted `I5-4` dependency on `I4-2` adding `-ffp-contract=off` and `FLT_EVAL_METHOD == 0` (`§1.1`, `§4.4`), and moved `scale <= 0` from `sgd_step` to `sgd_score` refusals in `§6.5`.                                                                                                             |

### 7.2 Round 2 confirmation disposition (Rev 3)

| Finding   | Reviewer | Severity | Disposition & Rev 3 section                                                                                                                                                                                                                                                                                                                                                                                                                                                         |
| --------- | -------- | -------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `AV-R2-1` | ARCH/VM  | MAJOR    | Adopted. Required **both** `Copier::copyCell` (`epistemic_translate.cpp:839–879`, `:851`) and `distinctTextBytes` (`epistemic_translate.cpp:301–343`, `:324`) to omit interning/counting `textOf` for typed numeric cells (`Double`/`Int64`/`Bool`) **only** when `textOf.empty() \|\| textOf == xanadu::scalarValue(v).text`, preserving `Hasher::rendered` parity (`:1220–1234`) and preventing false `PeakCopyBudget` refusals after `checkpoint -> resume -> upgrade` (`§6.3`). |
| `AV-R2-2` | ARCH/VM  | MINOR    | Adopted. Replaced `Abs(acc) > DBL_MAX - Abs(term)` in `sumC` with the same-sign overflow pre-guard `(acc > 0 && term > DBL_MAX - acc) \|\| (acc < 0 && term < -DBL_MAX - acc)` on each `s + x` step and the final `s + c` addition (`§4.2`), and fixed `§6.3` citation to `epistemic_translate.cpp:301–343, 765–772`.                                                                                                                                                               |
| `ML-R2-1` | ML Gate  | MINOR    | Adopted. Updated `§1.3` `worstCaseDelta` with `refute_targets = targets.size()` on `refute` and `+ 1 * replacement_targets` (`I4-D2` §5.2), and specified `§2.1` `DefeaterRecord` upsert by `(defeaterEventKey(obs.event_id), obs.incarnation)` updating `evidence_ref`/`created_turn` in place on committed `y == 0` (`predecessor` `refute -> refute` weight revisions).                                                                                                          |
