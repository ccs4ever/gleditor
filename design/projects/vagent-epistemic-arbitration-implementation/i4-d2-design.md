# I4-D2: structural design for P19 policy, calibration, ledger, `std:` modules and query ABI

**Status: Accepted (Revision 2, 2026-12-14, ML Gate PASS & ARCH/VM PASS).** After round 1
two-persona review (**ARCH/VM**: 4 BLOCKING, 3 MAJOR; **ML Gate**: 6 MAJOR, 1 MINOR; every finding
is dispositioned and confirmed closed in §10). Code baseline: HEAD `73d2641d` on
`design/vagent-epistemic-arbitration`, with the `S0` spike evidence captured in
[s0-spike.patch](i4-d2-evidence/s0-spike.patch) and [s0-spike.log](i4-d2-evidence/s0-spike.log).
Spec authority: [P19 v1.5](../../vagent-dynamic-source-weighting-and-epistemic-arbitration.md)
§§2.1–2.2, 3.1–3.4, 4, 5.1–5.3, 6.1–6.3, 8.1–8.2. Paired designs: [I4-D1 rev 2](i4-d1-design.md)
(accepted numerics half) and [I3-3D rev 2.1](i3-3-design.md) (accepted ingress, clock and
health-report half). Rulings applied: `O2`, `O3`, `O7`, `P2-4`, `P2-5`, `R3-11`, `A12`–`A21`, and
`I3-3D` §§16–17 (`Q4`, `Q8`, `m7`, `m8`, `m12`, `S-11`, `frozen` training, census).

**Revision 2 changes:** routes in-scope epistemic refusals through `outcome = "Value"` with
`status = "refuse_<Code>"` and assigns `result.best` on every `Value` path (`ARCH-1`); wraps
standalone `std:epistemic/*` routines in a thin `ScopedEvaluate` harness via budgeted
`VortexStdLib::callEpistemic` (`ARCH-2`); specifies value-sorted `O(n)` 1-D clustering inside
`ScopedEvaluate` with zero writes to pinned memory (`ARCH-3`); enforces cell budgets on the host via
`admitCells` + `epistemicReserve(state)` and registers `actor_ledger_entries` (`ARCH-4`); shares one
`epistemic-scope-1` callback per arbitrating actor with `PrimediaSpan` interning and a 32 KiB
upgrade-scratch gate (`ARCH-5`); reconciles translator population, digest, policy-master extension,
`countOwnedCells`, and `FIELD_PREFIXES` (`ARCH-6`); updates `AFullEpistemicBudgetStillCheckpoints`'s
lower bound formula (`ARCH-7`); tightens SGD bounds (`lambda_reg > 0`, `eta0 * lambda_reg <= 1.0`,
`feature_clip`, drops `weight_floor`, `ML-1`); collapses the whole candidate pool to $\rho = 1.0$ if
any supporting source is unassigned (`ML-2`); splices ledger replacements in-place, exempts
replacements from entry caps, and adds `ledger_cells` (`ML-3`); adds epoch, `m8` rebase, and
`feedback_horizon` gates to `ledgerApply` (`ML-4`); fixes negative-age clamping and `frozen`
query/training stamps (`ML-5`); carries `has_tie_anchor`/`tie_anchor_s` in `ranked` (`ML-6`); and
opens a new `model_epoch` in the translator when `counted_codes_version` changes with
`health_fraction` in `policy.features` (`ML-7`).

______________________________________________________________________

## 1. Scope, authority and `S0` spike summary

`I4-D2` freezes every structural interface needed by Milestones M3 (`I4-1a`, `I4-1b`, `I4-2`,
`I5-1a`, `I4-3`, `I4-4`) and M4 (`I4-5`, `I4-6`, `I4-7a`, `I4-7b`, `W1`):

| Item          | Decision                                                                                                                                                                                                                            | Section |
| ------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------- |
| Policy        | `kPolicyEncoding = "vagent-policy-3"`, closed 35-key table covering all spec 3.1–3.4 and 6.3 keys (including SGD stability `eta0 * lambda_reg <= 1.0` and `feature_clip`), 8 gate settings (`I4-D1` §7.2).                          | §2      |
| Envelopes     | Extended `predicate + d.epistemic` policy master (owning dependence groups, whole-candidate collapse on unassigned source) and `CalibrationRecord` keyed **without** `incarnation` (A22); pruning refuses learned evidence (A24).   | §3      |
| State ver     | Single actor-global `EpistemicStateVersion` beside `EpistemicShape` (`Fate::Derived`), lazy `EpistemicTurnCounter` and `EpistemicLedgerCounter` (`Fate::Carried`), single writer `rtBumpStateVersion`, `S-11` closed.               | §4      |
| Ledger        | Compact `22`–`29`-cell `LabelLedgerEntry`, single writer `ledgerApply` with in-place replacement splicing, `O(1)` reset head-swap (`P2-4`), host `admitCells` budget check, `ledger_cap = 64` / `ledger_global_cap = 256` (`P2-5`). | §5      |
| `std:` (`O2`) | Shared pure-opcode `EpistemicOpEmitter` builders; standalone `std:epistemic/*` wrapped in a thin `ScopedEvaluate` harness via budgeted `VortexStdLib::callEpistemic`; one shared actor scope callback.                              | §6      |
| Query (`O3`)  | `epistemic-scope-1` flat scalar+`PinnedRef` ABI (`marginal: Bool`, `refuse_<Code>` on `Value`, `best` always assigned), tie-anchored `ranked` continuations, and turn-retained commit-point tokens (A23).                           | §7      |
| Eligibility   | Recomputed `rtHealth`, `rtClockRebase` (`m8`), clamped `age`, `frozen` excluded from queries and training (`frozen` record stamp), `Re = 3` (`Q8`, `healthBound = 190`), `counted_codes_version` (`m7`).                            | §8      |
| Budgets       | Full refusal vocabulary, updated cell census under `24,576` cells / `65,536` value ops (`O7`), `kEpistemicShapeVersion` `1 -> 2`, `OwnedStructure` translator table, `FIELD_PREFIXES`, and test matrix.                             | §9      |

### 1.1 `S0` spike measurements

Before drafting `I4-D2`, a throwaway compiler spike
([s0-spike.patch](i4-d2-evidence/s0-spike.patch)) emitted a real `epistemic-scope-1`
`ScopedEvaluate` callback (21 pure opcodes: structural traversal, `Add`/`Mul`/`Ln`/`Exp`/`Sqrt`,
`PinnedRef` export, `Value`/`Empty`/`Refused` branches) and ran it inside a real `AgentExecutor`
turn ([s0-spike.log](i4-d2-evidence/s0-spike.log)):

| Measurement (`s0-spike.log`)                            | Value                                                                 |
| ------------------------------------------------------- | --------------------------------------------------------------------- |
| Launch arena delta (above `40,846` slots / `37,081` B)  | `+703` slots / `+2,395` scratch bytes (`41,549` slots / `39,476` B)   |
| 10 repeated real actor turns (`S0-10X-TURNS`)           | `epist_live_delta = 0`, `dest_live_delta = 0`, `pins_delta = 0`       |
| Per-turn arena slot & cycle cost (`S0-10X-TURNS`)       | `39.0` slots/turn (`390` / 10), `340.0` VM cycles/turn (`3,400` / 10) |
| Isolated scope execution (`S0-ISOLATED-SCOPE`)          | `18` VM steps, `17` VM cycles, `3,716` `ScopeCodec` work units        |
| Post-release publication footprint                      | `11` arena slots, `43` scratch bytes                                  |
| Ledger entry census (`base_10_fields_scalar_pred`)      | `22` cells, `142` scratch bytes (`1,117` fit in `24,576`)             |
| Ledger entry census (`opt_pred_none` / `opt_pred_some`) | `22` cells (`144` B) / `23` cells (`152` B)                           |
| Ledger entry census (`base + 4feat_list_float`)         | `28` cells, `160` scratch bytes (`877` fit in `24,576`)               |
| Ledger entry census (`base + 4feat_record_named`)       | `33` cells, `181` scratch bytes (`744` fit in `24,576`)               |
| Ledger entry census (`base + 4feat_list_kv_records`)    | `48` cells, `232` scratch bytes (`512` fit in `24,576`)               |
| Upgrade charge baseline (`T1C-MEASURE`)                 | `1,163` cells, `17,149` value-op charges (`14.75` charges/cell)       |

### 1.2 Seven `S0` architectural constraints

Every interface in §§6–7 obeys the seven constraints surfaced by `S0` and `VortexVM::finishScope`:

1. **1-cycle `destResetName` reset.** `enterScope` validates any pre-existing `destination.payload`
   against `frame.pins` without `live.reach`, so a previously exported `PinnedRef` causes re-entry
   to refuse. The caller links `dest + d.vars -> destResetName` (a static `{"outcome": "Empty"}`
   pair) immediately before `ScopedEvaluate`: `1` cycle, `0` allocations.
1. **`scopeWing` `OpHandle` slots.** Every operand on `d.grab`/`d.step` wings of an opcode inside
   `effect_graph`, and every element of `effect_graph` itself, must be a marked `OpHandle` cell
   (`mintHandle(target)`), not a raw cell reference.
1. **Closed `effect_graph` — no static constants or external calls inside.** `verifyScope` rejects
   any cell reference not bound in `bindings` (`arg.*`, `temp.*`, `result.*`, `outcome`, `error`)
   and any control target outside `effect_graph`. All numeric constants, field-name strings, and
   status strings enter via `args`, and all numeric routines used by a query are emitted inline into
   `effect_graph` (§6.2).
1. **`Link` dimension limits and read-only pinned memory.** Inside `ScopedEvaluate`, `Link`
   traverses only value-structure dimensions (`first`, `next`, `.field`), never actor dimensions
   (`d.epistemic`, `d.trust`), and pinned caller memory is strictly read-only. The caller pre-walks
   `d.epistemic`/`d.trust` outside the scope, attaches static pin cursor cells onto
   `core_.home() + d.pinning-cursors` (`d.cache` -> pinned root), runs `ScopedEvaluate`, and unpins
   immediately on `Value`/`Empty`.
1. **Scalar/record keys and complete `Value` leaves.** Caller Vortex code cannot dereference an
   exported `PinnedRef` `OpHandle` into arbitrary record fields without `Deref` plus structural
   walks, and `VortexVM::finishScope` requires **every** leaf in `result_schema` to be assigned on
   `outcome == "Value"`. `result_schema` therefore exports flat scalar keys alongside
   `best: PinnedRef`, and every `Value` path assigns `result.best` (using
   `Point(arg.candidates, result.best)` as a valid caller-pinned sentinel on `abstain_*` and
   `refuse_*`).
1. **`ScopeCodec` work pricing.** Marshalling a 10-field `args` and 2-field `result` costs `3,716`
   `ScopeCodec` work units (`S0-ISOLATED-SCOPE`). Query frames stay flat and compact; candidate
   lists enter by a single `PinnedRef`, never as nested `ScopeRecord` trees.
1. **`ScopedRefusal` whitelist vs domain abstention and epistemic refusals.**
   `VortexVM::finishScope` strictly whitelists `error` to the 11 `ScopedRefusal` enum names
   (`vortex_core.hpp:74`), discards `payload` on `Refused`, and rolls back `m0` (`dropped = 1`,
   `failed.epistemic.<Code> = 1`). Therefore: (a) domain abstention returns `outcome = "Value"` with
   `status = "abstain_*"` (or `outcome = "Empty"`), allowing the turn to continue; (b) in-scope
   epistemic refusals return `outcome = "Value"` with `status = "refuse_<Code>"`, which caller
   Vortex code immediately turns into a typed turn abort rolling back `m0`; and (c) `ScopedEvaluate`
   `Refused` is reserved for VM-level traps (`CutBelowFloor`, `TypeMismatch`, `ResourceLimit`,
   `CursorOwnership`).

______________________________________________________________________

## 2. Closed policy key table and `vagent-policy-3` (`I4-1a`)

### 2.1 Encoding tag bump

`kPolicyEncoding` in `vagent/runtime/epistemic_policy.hpp` bumps from `"vagent-policy-2"` to
`"vagent-policy-3"`. `canonicalPolicy()` prefixes every canonical string with `"vagent-policy-3\n"`
and serializes every key in fixed canonical order (including resolved defaults, so any changed
default changes `policyHash()`).

A checkpoint or upgrade image whose saved policy master carries `"vagent-policy-2"` (or any tag
other than `kPolicyEncoding`) refuses at T1's pre-flight before `runtime_.resume` or upgrade
mutation with `TransferCode::PolicyEncodingChanged` (`epistemic_refusal.hpp:42`), setting
`detail.saved = "vagent-policy-2"` and `detail.current = "vagent-policy-3"`. No backwards-compat
reader is kept.

### 2.2 Complete closed policy key table

All keys of P19 §§3.1–3.4 and 6.3 are registered once in `kKeys` (`epistemic_policy.cpp`). Unknown
keys refuse `InvalidEpistemicPolicy`. Keys marked **SGD-only** are statically refused with
`InvalidEpistemicPolicy` whenever `model != "online_sgd"` (ML minor 11: no key may be accepted and
silently ignored). `model: "online_sgd"` is recognized in the table and statically refused with
`InvalidEpistemicPolicy` naming `online_sgd` until `I5-4` enables it.

| Key                    | Literal type | Need / Gate      | Default                         | Domain and static rules                                                                                                       |
| ---------------------- | ------------ | ---------------- | ------------------------------- | ----------------------------------------------------------------------------------------------------------------------------- |
| `model`                | `Text`       | `Always`         | —                               | `"beta_reputation"` (admitted); `"online_sgd"` (statically refused until `I5-4`); any other string refused.                   |
| `min_confidence`       | `Number`     | `Always`         | —                               | Finite in `[0, 1]` ($W$-space, A14).                                                                                          |
| `prior_alpha`          | `Number`     | `Always`         | —                               | Finite in `(0, 1e12]`.                                                                                                        |
| `prior_beta`           | `Number`     | `Always`         | —                               | Finite in `(0, 1e12]`.                                                                                                        |
| `clock`                | `Text`       | `Always`         | —                               | `"wall"` or `"actor_mapped"`.                                                                                                 |
| `max_age`              | `Duration`   | `Always`         | —                               | `(0, 1e12]` ms.                                                                                                               |
| `clock_skew`           | `Duration`   | `Optional`       | `0ms`                           | `[0, 1e12]` ms.                                                                                                               |
| `max_uncertainty`      | `Duration`   | `Optional`       | `max_age`                       | `[0, 1e12]` ms.                                                                                                               |
| `decay`                | `Duration`   | `Optional`       | absent ($\lambda = 0$)          | `(0, 1e12]` ms when present; absent means no freshness decay (`I4-D1` §8.1).                                                  |
| `alignment`            | `Duration`   | `Optional`       | `0ms`                           | `[0, 1e12]` ms.                                                                                                               |
| `score_tolerance`      | `Number`     | `Optional`       | `1e-9`                          | Finite `>= 0`; absolute difference in **log-odds $s$-space** (A14).                                                           |
| `allow_untested`       | `Flag`       | `Optional`       | `false`                         | Refused if `true` under `consensus` strategy.                                                                                 |
| `risk`                 | `Text`       | `Optional`       | `"mean"`                        | `"mean"` or `"lcb"`; `"lcb"` with `"online_sgd"` refuses `UnsupportedRiskModel` (spec 3.4).                                   |
| `c`                    | `Number`     | `Optional`       | `1.0` (`lcb`) / absent (`mean`) | Finite in `[0, 1e6]` (A16); statically refused if supplied when `risk == "mean"`.                                             |
| `epsilon_w`            | `Number`     | `Optional`       | `1e-6`                          | Finite in `[1e-300, 0.5)` (A16).                                                                                              |
| `epsilon_floor`        | `Number`     | `Optional`       | `1e-3`                          | Finite in `(0, 1]` (fusion variance floor `Max(w_i, epsilon_floor)`, `I4-D1` §3.7).                                           |
| `feedback_horizon`     | `Duration`   | `Optional`       | `max_age`                       | `(0, 1e12]` ms; max observation age eligible for verification labelling (spec 3.3 / 6.3).                                     |
| `alternative_set`      | `Text`       | `Optional`       | `"open"`                        | `"open"` or `"functional_exhaustive"` (controls whether `confirm` labels competing observed values negative in `I5-1b`).      |
| `cluster_tolerance`    | `Number`     | `Continuous`     | —                               | Finite `> 0`; missing on continuous predicate refuses `MissingClusterTolerance`.                                              |
| `frame`                | `Text`       | `Continuous`     | —                               | Non-empty ASCII identifier (`0x21..0x7E`).                                                                                    |
| `units`                | `Text`       | `Continuous`     | —                               | Non-empty ASCII identifier (`0x21..0x7E`).                                                                                    |
| `min_variance`         | `Number`     | `Continuous`     | —                               | Finite in `[1e-150, 1e150]`.                                                                                                  |
| `max_variance`         | `Number`     | `Continuous`     | —                               | Finite in `[min_variance, 1e150]`.                                                                                            |
| `max_cluster_diameter` | `Number`     | `ContinuousOnly` | absent                          | Finite `>= cluster_tolerance`.                                                                                                |
| `max_slew`             | `Number`     | `ContinuousOnly` | absent                          | Finite `> 0` (policy units per second).                                                                                       |
| `innovation`           | `Number`     | `ContinuousOnly` | absent                          | Finite `> 0` (Mahalanobis $d^2$ gate threshold $g_k$).                                                                        |
| `eta0`                 | `Number`     | `SgdOnly`        | `0.1`                           | Finite in `(0, 10]`; initial learning rate.                                                                                   |
| `lambda_reg`           | `Number`     | `SgdOnly`        | `1e-3`                          | Finite in **`(0, 1e6]`** (strictly positive, `ML-1`); static check **`eta0 * lambda_reg <= 1.0`** prevents L2 sign inversion. |
| `weight_clip`          | `Number`     | `SgdOnly`        | `10.0`                          | Finite in `(0, 1e3]`; symmetric coordinate weight clip.                                                                       |
| `feature_clip`         | `Number`     | `SgdOnly`        | `10.0`                          | Finite in `(0, 1e3]`; symmetric normalized feature magnitude clip (`ML-1`).                                                   |
| `warmup_labels`        | `Number`     | `SgdOnly`        | `20`                            | Exact integer in `[1, 1e6]`; labels before SGD activates.                                                                     |
| `abstain_min_labels`   | `Number`     | `SgdOnly`        | `30`                            | Exact integer in `[warmup_labels, 1e6]`; min prequential sample before SGD overrides Beta.                                    |
| `abstain_margin`       | `Number`     | `SgdOnly`        | `0.01`                          | Finite in `[0, 10]`; required mean prequential log-loss improvement over Beta baseline.                                       |
| `features`             | `TextList`   | `SgdOnly`        | `[]`                            | 0–16 distinct non-empty ASCII feature names (`0x21..0x7E`).                                                                   |
| `feature_floor`        | `Number`     | `SgdOnly`        | `1e-6`                          | Finite in `(0, 1]`; online normalizer standard-deviation floor.                                                               |

*(Revision 2 drops `weight_floor` from `kKeys`: L2 regularization `lambda_reg > 0` plus
`weight_clip` already bounds weights cleanly, and P19 spec 3.3's floor parameters are covered by
`feature_floor` and `epsilon_floor`.)*

**Abstention criterion shape (ML minor 7).** `vagent-policy-3` fixes the criterion shape via
`warmup_labels`, `abstain_min_labels` and `abstain_margin`: an `online_sgd` model scores only once
`label_count >= abstain_min_labels` and its running prequential log-loss on the current calibration
epoch beats the Beta baseline by at least `abstain_margin`; otherwise scoring abstains to the Beta
baseline. `I5-D` fixes the exact prequential loss accumulator and confirms or adjusts the default
numbers without changing the key set.

### 2.3 New actor-wide settings (`defaultSettingSpecs()` + `EpistemicLimits`)

Every new runtime tunable is added once to `epistemic_limits.hpp`, `system_docs.{hpp,cpp}`,
`AgentSettings::fromModel`, and `system_docs_test.cpp`:

| Setting (`vagent.epistemic_…`)  | Default | Domain / Cross-field constraint                                                  | Owner slice |
| ------------------------------- | ------- | -------------------------------------------------------------------------------- | ----------- |
| `gate_half_life`                | `64`    | Int in `[1, 1'000'000]` events (`I4-D1` §7.2)                                    | `I4-1a`     |
| `gate_suspect_fraction`         | `0.30`  | Finite Float in `(0, 1]`                                                         | `I4-1a`     |
| `gate_suspect_min_events`       | `16`    | Int in `[1, floor(0.9 * healthWeightCap(gate_half_life))]` (`83` at `H = 64`)    | `I4-1a`     |
| `gate_fault_fraction`           | `0.70`  | Finite Float in `(gate_suspect_fraction, 1]`                                     | `I4-1a`     |
| `gate_fault_min_events`         | `48`    | Int in `[gate_suspect_min_events, floor(0.9 * healthWeightCap(gate_half_life))]` | `I4-1a`     |
| `gate_slow_half_life`           | `4096`  | Int in `[8 * gate_half_life, 1'000'000]` events                                  | `I4-1a`     |
| `gate_slow_fraction`            | `0.70`  | Finite Float in `(gate_suspect_fraction, 1]`                                     | `I4-1a`     |
| `gate_slow_min_events`          | `2048`  | Int in `[1, floor(0.9 * healthWeightCap(gate_slow_half_life))]` (`5,318`)        | `I4-1a`     |
| `ledger_cap`                    | `64`    | Int in `[1, 1024]` active entries per `(source, domain, calibration_epoch)`      | `I4-1b`     |
| `ledger_global_cap`             | `256`   | Int in `[ledger_cap, 4096]` active entries actor-wide                            | `I4-1b`     |
| `token_cap`                     | `32`    | Int in `[1, 512]` live commit-point verification tokens actor-wide               | `I4-7b`     |
| `token_retention_turns`         | `256`   | Int in `[2, 1'000'000]` committed actor turns                                    | `I4-7b`     |
| `verify_pending_life_turns`     | `128`   | Int in `[1, 500'000]` committed actor turns                                      | `I4-7b`     |
| `verify_retransmit_bound_turns` | `64`    | Int in `[1, 500'000]` committed actor turns                                      | `I4-7b`     |

`EpistemicLimits::validate()` enforces
`token_retention_turns >= verify_pending_life_turns + verify_retransmit_bound_turns`
(`256 >= 128 + 64 = 192` at defaults) so no legitimate in-flight verification can outlive the token
it targets.

______________________________________________________________________

## 3. Owned record envelopes, keys and whitewash rulings (`I4-1a`, `I4-1b`, `I4-4`)

Two record envelopes are frozen here. Both obey spec invariants **2.1-12** (no two fields share one
value cell; every field owns its own value cell) and **2.1-13** (no JSON or bit-packed integer
metadata; every structured attribute is an explicit named cell or list), both enforced in
`epistemic_invariants.hpp` from `I4-1a`.

### 3.1 Extended predicate policy master and dependence-group registry (`I4-1a`, `I4-4`)

Rather than replacing the existing `predicate + d.epistemic` policy master (`ARCH-6`), `I4-1a`
extends that existing record in place, retaining `"hash"`, `"signature"`, `"encoding"`
(`"vagent-policy-3"`), and all typed policy fields required by `decodePolicy`, and adding three
fields:

| Added field   | Kind   | Presence | Fate      | Meaning                                                                |
| ------------- | ------ | -------- | --------- | ---------------------------------------------------------------------- |
| `domain`      | `Str`  | Always   | `Derived` | Domain/schema identifier (equals `predicate` when no explicit domain). |
| `group_epoch` | `Int`  | Always   | `Carried` | Monotonic counter bumped on each admitted dependence-group partition.  |
| `groups`      | `List` | Always   | `Carried` | List head (`[]` when empty); elements are `DependenceGroup` records.   |

**Dependence-group registry (`I4-4`).** When `groups` is empty, pooling falls back to one implicit
group with $\rho = 1.0$ (`I4-3`, spec 3.1). Each admitted `DependenceGroup` record contains:
`group_id` (`Str`, canonical sort key), `domain` (`Str`), `epoch` (`Int`, equals `group_epoch`),
`rho` (`Float`, validated finite in `[0, 1]` at load and on every dynamic update), `audit_issuer`
(`Str`), `audit_grant` (`Str`), `audit_seq` (`Int`), `audit_wall` (`Float`, optional when wall clock
unsynchronised), and `members` (`List` of clone occurrences: each list element is a cell spliced
into `profile + d.clone` of the member source's profile master).

Admission runs through a host grant API (`admitDependenceGroups`, following `I3-2c1`'s grant
pattern) that copies the audit provenance into the arena at admission so no later query or resume
depends on host memory. Admission validates a **disjoint, non-empty partition** (every group has at
least one bound member; no principal appears in two groups; every `rho` is finite in `[0, 1]`),
bumping `group_epoch` and calling `rtBumpStateVersion()`. Invalid partitions refuse
`InvalidDependencePartition` with nothing written. `countOwnedCells` is updated to count every
`DependenceGroup` cell so group admission is charged against `vagent.epistemic_cells` (`ARCH-6`).

**Unassigned-source collapse rule (`ML-2`).** At query time, if **any** eligible supporting source
of a candidate is not assigned to an admitted group in the active `group_epoch`, the **entire
candidate pool** for that candidate collapses to a single implicit group with $\rho = 1.0$ (and
`consensus` refuses `DependentMeasurements`). No extra independent residual group is ever created,
so an unassigned source can never inflate $n_{\mathrm{eff}}$ above $1$ by forming a second
independent group alongside admitted groups.

### 3.2 Per-source calibration record (`I4-1b`)

Parent: `profile + d.epistemic` rank (tag `"CalibrationRecord"`). Lookup walks the profile's
`d.epistemic` rank using `key_hash` as an accelerator only and **always** confirms exact typed
equality on all six key fields (tested with forced hash collisions).

Fields of `CalibrationRecord` (`31` cells at creation, `35` cells once `gate_rejected`/`gate_events`
are written):

| Field                   | Kind    | Presence | Cells | Meaning                                                                     |
| ----------------------- | ------- | -------- | ----- | --------------------------------------------------------------------------- |
| `principal`             | `Str`   | Always   | 2     | Canonical 64-hex device key fingerprint (key field 1).                      |
| `predicate`             | `Str`   | Always   | 2     | Predicate signature (key field 2).                                          |
| `domain`                | `Str`   | Always   | 2     | Domain/schema ID (key field 3).                                             |
| `calibration_epoch`     | `Int`   | Always   | 2     | Equals `profile.reset_epoch` at creation / reset (key field 4).             |
| `model_epoch`           | `Int`   | Always   | 2     | Starts at `0`; bumped by `I5-5` drift or `m7` upgrade (key field 5).        |
| `feature_schema`        | `Int`   | Always   | 2     | Starts at `0`; bumped on feature-set change (key field 6).                  |
| `key_hash`              | `Str`   | Always   | 2     | SHA-256 accelerator over the 6 key fields.                                  |
| `policy_view`           | `Clone` | Always   | 2     | Clone occurrence linked to the predicate's policy master (2.1-31).          |
| `alpha`                 | `Float` | Always   | 2     | Beta $\alpha$; initialized to `prior_alpha`, written only by `ledgerApply`. |
| `beta`                  | `Float` | Always   | 2     | Beta $\beta$; initialized to `prior_beta`, written only by `ledgerApply`.   |
| `label_count`           | `Int`   | Always   | 2     | Count of active entries in `record.ledger` (`== len(record.ledger)`).       |
| `next_ordinal`          | `Int`   | Always   | 2     | Monotonic first-accept ordinal within the current `calibration_epoch`.      |
| `ledger_cells`          | `Int`   | Always   | 2     | Exact arena cells occupied by `record.ledger` (`0` at creation; `ML-3`).    |
| `counted_codes_version` | `Int`   | Always   | 2     | `kHealthRefusalCodesVersion` (`2`) at creation (`m7`, §8.3).                |
| `ledger`                | `List`  | Always   | 2     | List head (`[]`) of active `LabelLedgerEntry` records (`I5-1a`).            |
| `gate_rejected`         | `Float` | Optional | 2     | Fast gate $R_g$ ($H = 64$, `I4-D1` Q4); absent until first gated event.     |
| `gate_events`           | `Float` | Optional | 2     | Fast gate $N_g$ ($H = 64$, `I4-D1` Q4); absent until first gated event.     |
| `weights`               | `List`  | Absent   | 0     | Additive `I5-4` SGD weight vector head (absent under `beta_reputation`).    |
| `bias`                  | `Float` | Absent   | 0     | Additive `I5-4` SGD scalar bias.                                            |
| `normalizer`            | `List`  | Absent   | 0     | Additive `I5-3` online feature normalizer state.                            |

*(Root cell `1` + `15` always-present fields × `2` = `31` cells at creation; `+4` when
`gate_rejected` and `gate_events` are populated = `35` cells. The per-profile fast and slow gate
counters `gate_rejected_fast`, `gate_events_fast`, `gate_rejected_slow`, `gate_events_slow` from
`I4-D1` §7.2 live on the profile as four optional `Float` fields: `+8` cells when populated.)*

**Re-homed retired chain (`X-6`).** In `I4-1b`, the per-profile retired observation chain moves from
`profile + d.epistemic` directly under the matching `CalibrationRecord`
(`calibrationRecord + d.epistemic` retired rank), keeping retired observations scoped to the
`(principal, predicate, domain)` record that owns them. This structural move triggers the
`kEpistemicShapeVersion` bump from `1` to `2` (§9.3).

### 3.3 Explicit whitewash rulings (`I3-3D` §17 `Q4` and `m12`)

1. **Incarnation does NOT key calibration (`Q4`, Proposed Amendment A22).** Spec 2.1 originally
   listed incarnation in the calibration key. Under `I3-3D` Q4 (`incarnation: signed` auto-advance),
   a misbehaving device that reboots and signs a higher incarnation would automatically obtain a
   fresh `Beta(prior_alpha, prior_beta)` record, whitewashing any history of negative labels.
   Removing `incarnation` from the calibration key ensures that incarnation auto-advance preserves
   `alpha`, `beta`, `ledger`, `gate_rejected`, and `gate_events`. Only an authorized operator
   `Reset` (which bumps `reset_epoch` -> `calibration_epoch`) can reset calibration.
1. **Pruning refuses profiles with learned evidence (`m12`, Proposed Amendment A24).** `I3-3c2`
   already forbids pruning any profile that is non-`NOMINAL`, has live supports, has live reasons,
   or is pinned. To close the prune-and-rebind whitewash, `I4-1b` extends the prune eligibility
   predicate with one additional check: **a profile is NOT prunable if any of its
   `CalibrationRecord`s has `label_count > 0`, `alpha != prior_alpha`, `beta != prior_beta`, or
   `gate_events > 0` (or if profile `gate_events_fast > 0` or `gate_events_slow > 0`)**. A source
   with zero learned evidence can be freely pruned because rebinding produces the identical prior; a
   source with learned evidence cannot be silently evicted to reset its reputation—reclaiming its
   slot requires an authorized operator `Reset` (which writes an audited action entry).

______________________________________________________________________

## 4. Epistemic-state version and agent counters (`I4-1b`, `R3-11`, `I3-3D` §17)

### 4.1 Layout, fate and single writer

At compile time, for every program declaring at least one arbitrated predicate, `compiler.cpp` mints
two adjacent 3-cell header records at the head of `agent + d.epistemic`:

1. `EpistemicShape { version: Int64 }` (value `2` from `I4-1b`, `Fate::Derived`, compared by number)
1. `EpistemicStateVersion { version: Int64 }` (initial value `0`, `Fate::Derived`, never copied,
   skipped by `epistemicStateDigest`, `ARCH-6`)

Two durable 3-cell counter records are minted **lazily on first write** on `agent + d.epistemic`
(and overwritten/carried by `Copier` on restore/upgrade, `ARCH-4`, `ARCH-6`):

1. `EpistemicTurnCounter { turns: Int64 }` (minted on first committed actor turn, `Fate::Carried`,
   drives commit-point token retention in §7.3)
1. `EpistemicLedgerCounter { entries: Int64 }` (minted on first `ledgerApply`, `Fate::Carried`,
   tracks actor-wide active ledger entries against `epistemic_ledger_global_cap`)

`probeEpistemicState` (`epistemic_shape.hpp`) ignores `EpistemicShape` and `EpistemicStateVersion`
so a freshly launched arbitrating agent remains unpopulated, and sets `probe.populated = true`
whenever `EpistemicTurnCounter.turns > 0`, `EpistemicLedgerCounter.entries > 0`, or any profile,
group, or token exists (`ARCH-6`).

A single emitted IR routine, `rtBumpStateVersion`, increments `EpistemicStateVersion.version` by `1`
in place. No other routine writes the cell.

### 4.2 Exhaustive writer table

Every committed mutation below calls `rtBumpStateVersion` exactly once per committed turn; bare
`R`/`N` or `R_g`/`N_g` numeric drift that does not change the derived health state class **never**
calls it (`R3-11`, ML minor 4):

| #   | Writer site                                                                    | Slice   | Bumps `version`? |
| --- | ------------------------------------------------------------------------------ | ------- | ---------------- |
| 1   | Ingestion commit (new observation, supersession, support drop)                 | `I4-1b` | Yes              |
| 2   | Health action commit (`isolate`, `degrade`, `clear`, `reset`)                  | `I4-1b` | Yes              |
| 3   | Derived health state class change (`NOMINAL`/`DEGRADED`/`SUSPECT`/`FAULTED`)   | `I4-1b` | Yes              |
| 4   | Bare `R`/`N` or `R_g`/`N_g` update with unchanged derived state                | `I4-1b` | **No**           |
| 5   | Liveness/freeze flag transition (`silent`, `stale`, `frozen`)                  | `I4-1b` | Yes              |
| 6   | Sensor health report commit (`device_raise`, `device_clear`, `device_isolate`) | `I4-1b` | Yes              |
| 7   | Inactive profile prune                                                         | `I4-1b` | Yes              |
| 8   | Calibration epoch reset (`P2-4`)                                               | `I4-1b` | Yes              |
| 9   | Label application (`ledgerApply` append or replacement)                        | `I5-1a` | Yes              |
| 10  | Dependence-group partition admission                                           | `I4-4`  | Yes              |
| 11  | Gate exclusion (`gate_excluded`, A17) or `reference_suspect` toggle            | `I4-8`  | Yes              |
| 12  | Drift model-epoch bump                                                         | `I5-5`  | Yes              |

`I4-1b` ships a writer-enumeration test verifying that every "Yes" site bumps `version` by `1` and
that `R`/`N` drift with unchanged state leaves `version` untouched.

### 4.3 Ruling on `I3-3D` §17 `S-11` (global vs per-predicate counter)

**Ruling: keep a single actor-global `EpistemicStateVersion` counter.**

Three facts eliminate the `S-11` cross-predicate invalidation concern without per-predicate
counters:

1. `ranked` continuations live strictly inside one handler activation (one turn). Because turns on
   an actor are serialized, a sensor health report turn can **never** interleave inside an active
   turn to invalidate an in-flight continuation of another predicate.
1. Commit-point verification tokens (§7.3) record `state_version` as audit metadata only and expire
   strictly by committed turn count (`expires_turn`), **never** by `state_version` bumps. Thus a
   report on source A never invalidates a pending verification token for source B or predicate P2.
1. Between turns, `vagent.epistemic_report_interval_ms` (default `1,000 ms`) bounds device-driven
   report commits. A single global `Int64` costs `3` cells total and requires zero per-predicate
   lookup.

______________________________________________________________________

## 5. Label ledger, `ledgerApply`, `O(1)` reset (`P2-4`) and ledger caps (`P2-5`) (`I5-1a`)

### 5.1 Ledger entry and verification-version record layout

Anchored on `S0`'s `P2-5-CENSUS`, `LabelLedgerEntry` uses flat scalar fields and (when `I5-3`+
features are active) a positional `List<Float>` rather than a named record or KV-record list (which
cost `33` and `48` cells respectively in `S0`). Because replacements splice in place (§5.2, `ML-3`),
`record.ledger` holds only active entries (`len == record.label_count`) and needs no `superseded`
flag:

| Field               | Kind          | Presence | Cells | Meaning                                                            |
| ------------------- | ------------- | -------- | ----- | ------------------------------------------------------------------ |
| `target_obs_id`     | `Str`         | Always   | 2     | Event ID of the labelled observation.                              |
| `target_version`    | `Int`         | Always   | 2     | Observation version (`kObservationVersion`).                       |
| `calibration_epoch` | `Int`         | Always   | 2     | Calibration epoch active when the observation committed.           |
| `model_epoch`       | `Int`         | Always   | 2     | Model epoch active when the observation committed.                 |
| `feature_schema`    | `Int`         | Always   | 2     | Feature schema version (`0` under `beta_reputation`).              |
| `effective_id`      | `Str`         | Always   | 2     | Unique adjudication identifier.                                    |
| `y`                 | `Int`         | Always   | 2     | `1` (confirm) or `0` (refute).                                     |
| `q`                 | `Float`       | Always   | 2     | Verification weight, finite in `(0, 1]`.                           |
| `ordinal`           | `Int`         | Always   | 2     | Monotonic `first_accept` ordinal within `(source, domain, epoch)`. |
| `evidence_ref`      | `Str`         | Always   | 2     | Reference ID of the immutable `VerificationVersion` record.        |
| `predecessor`       | `Str`         | Optional | 0 / 2 | `effective_id` replaced by a correction (absent on first label).   |
| `features`          | `List<Float>` | Optional | 0 / 6 | Positional feature snapshot (`I5-3`+; `2` list head + `4` floats). |

Cell price per entry (confirmed by `S0` `P2-5-CENSUS`):

- Active `beta_reputation` entry (no `predecessor`, no `features`): **`22` cells** (`142`–`144` B).
- Correction entry (`predecessor` present, no `features`): **`23` cells** (`152` B).
- Worst-case `I5-3`+ entry (`predecessor` + 4-float `features`): **`29` cells** (`23 + 6`; `S0`
  measured `28` cells without `predecessor`).
- All `P2-5` capacity math below budgets **`29` cells/entry** so `I5-3`+ never invalidates the cap.

Each verification event also records an immutable `VerificationVersion` record (`14` cells:
`evidence_ref`, `issuer`, `incarnation`, `sequence`, `action`, `wall`, `grant_id`) owned by the
verification journal (`I3-4`); `I5-1a`'s harness creates a minimal `VerificationVersion` stub in the
same turn. Immutable correction history lives in `VerificationVersion`, never as zombie entries in
`record.ledger`.

### 5.2 Single writer `ledgerApply` and host cell admission (`ARCH-4`, `ML-3`, `ML-4`)

**Host cell-ceiling admission (`ARCH-4`).** `epistemic_live_cells` does not exist in the arena; the
host computes `epistemicCells` via `countOwnedCells` and enforces
`epistemicCells + epistemicReserve(state) + netDelta <= epistemic_cells` inside `admitCells` before
dispatching a ledger or verification turn (where `netDelta` is `29` cells for an append and
`max(0, newCells - oldCells)` — at most `1` cell — for a replacement). If `admitCells` fails, the
turn is refused `EpistemicBudget` with nothing written.

**In-arena `ledgerApply`** (`epistemic_emit_ledger.cpp`) is the **sole writer** of
`CalibrationRecord.alpha` and `CalibrationRecord.beta` after creation:

1. **Domain, epoch, rebase and horizon gates (`ML-4`, `m8`):**
   - Refuse `InvalidEpistemicState` unless `y in {0, 1}` and `q` is finite in `(0, 1]`.
   - Refuse `ExpiredLabel` if `obs.calibration_epoch != record.calibration_epoch`,
     `obs.model_epoch != record.model_epoch`, `obs.feature_schema != record.feature_schema`, or
     `obs.retired_by == "reset"`.
   - For `actor_mapped` predicates, call `rtClockRebase(obs.instance, obs.acquired_at)` (`m8`);
     refuse `ExpiredLabel` if rebase fails.
   - Compute rebased age and refuse `ExpiredLabel` if
     `now - acquired_at > policy.feedback_horizon + mapping_uncertainty`.
   - Refuse `FrozenObservation` if `obs.frozen == true` (§8.1, `ML-5`).
1. **Uniqueness, cap and replacement splice (`ML-3`):**
   - **Append (`predecessor` absent):**
     - Check caps: refuse `EpistemicBudget` (writing nothing) if
       `record.label_count >= epistemic_ledger_cap` or
       `EpistemicLedgerCounter.entries >= epistemic_ledger_global_cap`.
     - Scan `record.ledger` for `target_obs_id == target`; if found, refuse `VerificationConflict`
       (enforcing `<= 1` effective adjudication per observation).
     - Assign `ordinal = record.next_ordinal++`, append the new `LabelLedgerEntry` at the tail of
       `record.ledger`, increment `record.label_count` and `EpistemicLedgerCounter.entries` by `1`,
       and add the entry's cell count to `record.ledger_cells`.
   - **Replacement (`predecessor` present):**
     - **Exempt from `epistemic_ledger_cap` and `epistemic_ledger_global_cap`** (`ML-3`: a
       correction does not grow entry count; net cell delta is enforced on the host by
       `admitCells`).
     - Find the entry in `record.ledger` with `effective_id == predecessor` and
       `target_obs_id == target`; if absent, refuse `VerificationConflict`.
     - Inherit the predecessor's exact `ordinal`, **excise** the predecessor node from
       `record.ledger`, and **splice** the replacement `LabelLedgerEntry` into its exact list
       position (preserving strict ascending `ordinal` order and
       `len(record.ledger) == record.label_count`). Update
       `record.ledger_cells += (newCells - oldCells)`.
1. **Full recompute (never incremental):** starting from `(policy.prior_alpha, policy.prior_beta)`,
   scan `record.ledger` in list order (strictly ascending `ordinal` order) and accumulate
   `sum_pos = sumC(q_i for y_i == 1)` and `sum_neg = sumC(q_i for y_i == 0)` (`I4-D1` §3.5). Write
   `record.alpha = prior_alpha + sum_pos` and `record.beta = prior_beta + sum_neg`.
1. **Version bump:** call `rtBumpStateVersion()`.

### 5.3 `P2-4` `O(1)` reset rule

When a health `Reset` commits on a profile:

1. `profile.reset_epoch` increments by `1` (`I3-2c2`).
1. For each `CalibrationRecord` of that profile:
   - Subtract `record.label_count` from `EpistemicLedgerCounter.entries`.
   - Unlink the prior epoch's `record.ledger` list in **`O(1)`** (`1` `Break` + `1` `Link` to a
     fresh empty `[]` list cell), set `record.calibration_epoch = profile.reset_epoch`,
     `record.label_count = 0`, `record.next_ordinal = 0`, `record.ledger_cells = 0`, and zero
     `record.gate_rejected` and `record.gate_events`. (On the host, the next `countOwnedCells` pass
     immediately observes the `record.ledger_cells` reclamation.)
   - Invoke `ledgerApply`'s recompute on the empty new epoch, setting
     `(alpha, beta) = (prior_alpha, prior_beta)` in `O(1)` work independent of prior ledger length.
1. Zero profile-level `gate_rejected_fast`, `gate_events_fast`, `gate_rejected_slow`,
   `gate_events_slow`.
1. Any pending verification or label naming an observation from an earlier `calibration_epoch`
   refuses `ExpiredLabel`.

Audit provenance of the reset is preserved in `profile.actions` (`kHealthKindReset`, F28). A
16-record reset with full 64-entry ledgers performs `O(16)` constant-work head swaps (~240 VM
cycles, < 1% of the turn grant).

### 5.4 `P2-5` ledger caps, minimum guarantees and checkpoint budget

| Parameter                                               | Default  | Cell cost (at `29` cells/entry)   |
| ------------------------------------------------------- | -------- | --------------------------------- |
| `vagent.epistemic_ledger_cap` (per source/domain/epoch) | `64`     | `1,856` cells (`1,472` Beta-only) |
| `vagent.epistemic_ledger_global_cap` (actor-wide)       | `256`    | `7,424` cells (`5,888` Beta-only) |
| `vagent.epistemic_cells` (actor ceiling)                | `24,576` | `100%` of epistemic ceiling       |

**Minimum labels guaranteed per source** under `vagent.epistemic_cells = 24,576` (after `1,145`
cells of fixed agent overhead + `32` tokens, leaving `23,431` cells; §9.2):

- At `4` active sources (`4` records each = `2,676` cells): all `4` sources reach their full `64`
  labels (`256` total).
- At `16` active sources (`4` records each = `10,704` cells): `12,727` cells remain -> guarantees at
  least **`16` labels per source** (`256` total, global cap reached before cell ceiling).
- At `23` active sources (`4` records each = `15,387` cells): `8,044` cells remain -> guarantees at
  least **`11` labels per source** (`256` total, global cap reached).
- At `32` active sources (`4` records each = `21,408` cells): `2,023` cells remain -> guarantees at
  least **`2` labels per source** (`69` total; cell ceiling binds before global cap).

**Operator recovery at cap:** (1) raise `ledger_cap` / `ledger_global_cap` (or split predicates
across actors); (2) prune inactive zero-evidence sources or reduce `history` / `keys_per_source`;
(3) issue an authorized `Reset` on an obsolete source to open a fresh `calibration_epoch` in `O(1)`.

**Checkpoint budget proof:** `epistemic_limits.hpp:40` establishes ~2 value-operations per epistemic
cell during checkpoint serialization (`24,576 * 2 = 49,152` ops), leaving `16,384` value-operations
below `vagent.value_operations = 65,536` for non-epistemic actor state (~3,000 ops, `> 20%`
headroom). `I4-1b` and `I5-1a` both re-measure `AFullEpistemicBudgetStillCheckpoints` at full cap.

______________________________________________________________________

## 6. `std:` epistemic module bootstrap and loop mechanism (`O2`, `I4-2`, `I4-3`)

### 6.1 Post-merge `vortex_stdlib` file layout

Following `remaining-plan.md` §4.2 and lead ruling `O2`:

| File (under `apps/common/xanadu/vortex/`) | Routines                                                                                   | Slice  |
| ----------------------------------------- | ------------------------------------------------------------------------------------------ | ------ |
| `vortex_stdlib_epistemic_score.cpp`       | `finite`, `expm1Series`, `betaPair`, `betaVar`, `shrink`, `decay`, `clampLogit`, `sigmoid` | `I4-2` |
| `vortex_stdlib_epistemic_pool.cpp`        | `sumC`, `nEff`, `pool`, `at_least`, `pool_guard`                                           | `I4-3` |
| `vortex_stdlib_epistemic_gate.cpp`        | `fracStep`, `innovation`, `slew`                                                           | `I4-8` |
| `vortex_stdlib_epistemic_fusion.cpp`      | `cluster`, `fusion`                                                                        | `I4-9` |
| `vortex_stdlib_epistemic_sgd.cpp`         | `sgdScore`, `sgdStep`                                                                      | `I5-4` |

Declarations live in `vortex_stdlib.hpp`; registration adds at most 60 lines to `vortex_stdlib.cpp`.

### 6.2 Shared pure-opcode builder and `ScopedEvaluate` harness (`ARCH-2`, `ARCH-5`)

`S0` and `VortexVM::stepScopedStructure` impose two requirements: (a) `ScopedEvaluate` verifies
`effect_graph` as a closed set of pure opcodes whose operands are all bound via `bindings`, so a
query callback cannot `Call` an external `std:epistemic/*` routine; and (b) `Link` and `Deref` have
distinct scoped-structure arities/semantics inside `ScopedEvaluate` compared to normal VM execution,
while `VortexStdLib::call` hard-codes a 100-cycle VM budget (`ARCH-2`).

To guarantee **exact opcode-for-opcode parity** between bare `WorkerContext` tests and actor queries
with zero duplicated math:

1. **Single pure-opcode builder interface (`EpistemicOpEmitter`):** every numeric routine is
   authored once in `vortex_stdlib_epistemic_*.cpp` as a parameterised pure-opcode graph builder
   emitting `ScopedEvaluate`-valid opcodes (`scopeOp`, `scopeWing`, `arg.*` constant bindings,
   `temp.*` scalar/cursor registers, `PrimediaSpan`-interned string constants).
1. **Standalone `std:epistemic/*` via thin `ScopedEvaluate` harness (`ARCH-2`):**
   `VortexStdLib::bootstrapEpistemic()` materializes each `std:epistemic/<routine>` symbol as a thin
   `ScopedEvaluate` wrapper around that routine's `effect_graph`. A new budgeted helper
   `VortexStdLib::callEpistemic(path, args, maxCycles)` (default `maxCycles = 100'000`, replacing
   `call()`'s 100-cycle cap) pins `args`, runs the `ScopedEvaluate` harness under
   `stepScopedStructure`, and returns the decoded `result_schema` values. Bare `WorkerContext` tests
   (`tests/xuzz/vortex_stdlib_epistemic_test.cpp`) therefore execute the **exact** `effect_graph`
   and `stepScopedStructure` semantics that actors run.
1. **One shared actor `epistemic-scope-1` callback (`ARCH-5`):** during actor compilation,
   `epistemic_emit_query.cpp` invokes the same `EpistemicOpEmitter` builders **once per arbitrating
   actor** (never per predicate or per query site), building a single shared `epistemic-scope-1`
   descriptor and `effect_graph` dispatched by `arg.mode` (`"truest"`, `"ranked_next"`,
   `"consensus"`). Repeated descriptor/binding/navigation strings are interned via `PrimediaSpan` to
   minimize launch scratch bytes.

### 6.3 Bootstrap timing and 32 KiB upgrade-scratch gate (`ARCH-5`)

`bootstrapEpistemic()` is **on-demand**, not called by `VortexStdLib::bootstrap()` for unrelated
actors. `S0` measured `+703` arena slots / `+2,395` scratch bytes for a single 21-opcode scope;
eagerly materializing all epistemic `std:` routines in non-epistemic actors would waste ~12 KiB of
the 32 KiB turn/upgrade scratch budget. Bare `WorkerContext` tests call
`stdlib.bootstrapEpistemic()`; compiled actors emit the single shared `epistemic-scope-1` callback
only when their program declares an arbitrated predicate.

**Upgrade-scratch gate (`ARCH-5`):** `I4-6` and `I4-9` each include a dedicated test asserting that
`instantiate() + populated translate` of a full arbitrating actor stays strictly within the `32 KiB`
upgrade scratch budget.

### 6.4 List-valued loops (`sumC`, `pool`, `fusion`, `cluster`, `sgd`) and C++ justification

- **Canonical order:** every list-valued routine traverses its input list head (`d.grab` -> first,
  `d.step` -> next) in the exact order supplied. The query pre-pass sorts groups by `group_id` and
  sources within each group by `(principal, event_id)` (`I4-D1` §3.5), guaranteeing permutation
  invariance.
- **Zero in-scope allocation and zero writes to pinned memory:** inside `ScopedEvaluate`, loops step
  read-only `Cursor` registers via `Link(cur, "first"/"next")` and `Deref`, keeping Neumaier
  accumulators `(s, c)` and per-query guard accumulators `(A, N_eff)` in scalar `temp.*` registers.
- **Bare `WorkerContext` feeding:** unit tests build an arena list from the TSV vector's
  `;`/`,`-separated inputs and call `stdlib.callEpistemic("std:epistemic/pool", {listHead, ...})`.
- **C++ justification:** C++ is restricted strictly to IR graph construction (the
  `EpistemicOpEmitter` builders) and test harnesses. Zero numeric evaluation runs in C++; all
  arithmetic executes as Vortex VM opcodes (`Add`, `Sub`, `Mul`, `Div`, `Min`, `Max`, `Abs`, `Neg`,
  `Sqrt`, `Exp`, `Ln`).

______________________________________________________________________

## 7. Query frame ABI, continuations and verification tokens (`O3`, `I4-6`, `I4-7a`, `I4-7b`)

### 7.1 `epistemic-scope-1` frame ABI (`ARCH-1`, `ML-6`)

**`args_schema`** (flat `ScopeRecordSchema`):

| Field             | Kind        | Meaning                                                                                                 |
| ----------------- | ----------- | ------------------------------------------------------------------------------------------------------- |
| `candidates`      | `PinnedRef` | Pinned root (`pinned_root: "epistemic"`) of the canonically sorted candidate list.                      |
| `mode`            | `Str`       | `"truest"`, `"ranked_next"`, or `"consensus"`.                                                          |
| `min_confidence`  | `Float`     | Policy `min_confidence` ($W$-space).                                                                    |
| `score_tolerance` | `Float`     | Policy `score_tolerance` (log-odds $s$-space, A14).                                                     |
| `epsilon_w`       | `Float`     | Policy `epsilon_w` (`[1e-300, 0.5)`).                                                                   |
| `epsilon_floor`   | `Float`     | Policy `epsilon_floor` (`(0, 1]`).                                                                      |
| `risk_is_lcb`     | `Bool`      | `true` iff `policy.risk == "lcb"`.                                                                      |
| `risk_c`          | `Float`     | Policy `c` (`0.0` when `mean`).                                                                         |
| `has_decay`       | `Bool`      | `true` iff `policy.decay` is present.                                                                   |
| `decay_ms`        | `Float`     | Policy `decay` half-life in ms (`1.0` unused placeholder when `has_decay == false`).                    |
| `cluster_tol`     | `Float`     | Policy `cluster_tolerance` (`consensus` only; `1.0` unused otherwise).                                  |
| `has_max_diam`    | `Bool`      | `true` iff `policy.max_cluster_diameter` is present (`consensus`).                                      |
| `max_diam`        | `Float`     | Policy `max_cluster_diameter` (`consensus` only).                                                       |
| `has_tie_anchor`  | `Bool`      | `true` while `ranked` is enumerating an active tie group (`ML-6`).                                      |
| `tie_anchor_s`    | `Float`     | Anchored top log-odds $s$ of the active `ranked` tie group (`ML-6`).                                    |
| `nav_first`…      | `Str`       | Interned structural navigation strings (`"first"`, `"next"`, field names) and status strings (`S0` #3). |

**`result_schema`** (flat `ScopeRecordSchema`, `I4-D1` Q3 `marginal: Bool` confirmed; **every leaf
is assigned on every `outcome == "Value"` path**, `ARCH-1`):

| Field          | Kind        | Meaning                                                                                                                                                                                      |
| -------------- | ----------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `status`       | `Str`       | `"selected"`, `"abstain_empty"`, `"abstain_tie"`, `"abstain_confidence"`, `"abstain_diameter"`, or `"refuse_<Code>"` (`ARCH-1`).                                                             |
| `candidate_id` | `Str`       | Stable candidate/observation ID for direct Vortex caller inspection (`""` on abstention/refusal).                                                                                            |
| `best`         | `PinnedRef` | Pinned ref to winning candidate (`pinned_root: "epistemic"`). On `abstain_*` and `refuse_*`, assigned via `Point(arg.candidates, result.best)` as a valid caller-pinned sentinel (`ARCH-1`). |
| `score_s`      | `Float`     | Winning pooled log-odds $s$ (`0.0` on abstention/refusal).                                                                                                                                   |
| `warrant_w`    | `Float`     | Winning pooled warrant $W = \sigma(s)$ (`0.0` on abstention/refusal).                                                                                                                        |
| `warrant_q`    | `Float`     | Complement $1 - W$ (`0.0` on abstention/refusal).                                                                                                                                            |
| `guard_g`      | `Float`     | Per-query guard $G$ (`I4-D1` §5.3; `0.0` on abstention/refusal).                                                                                                                             |
| `marginal`     | `Bool`      | `true` iff any active decision (`min_confidence`, tie, innovation) fell within $G$.                                                                                                          |
| `tie_count`    | `Int`       | Size of the top tie group (`1` when unique winner; `0` on abstention/refusal).                                                                                                               |
| `fused_x`      | `Float`     | Fused scalar estimate (`consensus` only; `0.0` otherwise).                                                                                                                                   |
| `fused_r`      | `Float`     | Fused variance $r_f$ (`consensus` only; `0.0` otherwise).                                                                                                                                    |

Before every `ScopedEvaluate` entry, the caller resets `dest` via
`linkOp(S(dest), d.vars, S(destResetName))` (`S0` #1), pins `args` and `candidates` onto
`core_.home() + d.pinning-cursors`, runs `ScopedEvaluate`, and unpins immediately on `Value`/`Empty`
(`S0` #4).

**Refusal and abstention routing (`ARCH-1`):**

| Scope outcome / `status` or `ScopedRefusal`  | Turn effect          | Mapped epistemic refusal / result                                                                                                                               |
| -------------------------------------------- | -------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `Value` / `status == "selected"`             | Turn continues       | Candidate bound with `score_s`, `warrant_w`, `marginal`                                                                                                         |
| `Value` / `status == "abstain_*"` or `Empty` | Turn continues       | Domain abstention (query fails cleanly, no rollback)                                                                                                            |
| `Value` / `status == "refuse_<Code>"`        | Caller aborts (`m0`) | Exact `<Code>`: `InvalidEpistemicState`, `EpistemicNumericFault`, `InvalidEpistemicPolicy`, `InvalidVariance`, `MaxCandidatesExceeded`, `DependentMeasurements` |
| `Refused` / `CutBelowFloor`                  | VM rolls back `m0`   | `CutBelowFloor`                                                                                                                                                 |
| `Refused` / `TypeMismatch`                   | VM rolls back `m0`   | `InvalidEpistemicState` (if triggered on `Deref` of bad float) or `EpistemicTypeMismatch`                                                                       |
| `Refused` / `ResourceLimit`                  | VM rolls back `m0`   | `EpistemicResourceLimit`                                                                                                                                        |
| `Refused` / `CursorOwnership`                | VM rolls back `m0`   | `EpistemicCursorFault`                                                                                                                                          |

The caller pre-pass also pre-validates finiteness of record `Float`s (`alpha`, `beta`, `variance`,
reading value) before pinning so corrupted records fail deterministically with
`InvalidEpistemicState` even before entering `ScopedEvaluate` (`ARCH-1`).

### 7.2 Query execution without in-scope allocation or writes (`ARCH-3`, `ML-6`)

- **Caller eligibility pre-pass (outside scope, under a per-query scratch mark):** walks
  `d.epistemic`, evaluates eligibility (§8.1), checks `count <= max_candidates` (else refuses
  `MaxCandidatesExceeded`), applies the unassigned-source collapse rule (§3.1, `ML-2`), groups
  observations in canonical `(candidate_id, group_id, principal, event_id)` order, and pins the
  resulting read-only structure.
- **`truest` (`I4-6`):** one `ScopedEvaluate` scan over the pinned candidates maintains
  `(s_1, W_1, q_1, B_1, id_1, best_1)` and runner-up `(s_2, B_2)` in scalar `temp.*` registers.
  Checks `at_least(W_1, q_1, min_confidence)` and `|s_1 - s_2| <= score_tolerance` (setting
  `marginal` per `I4-D1` §5.3). Releases the per-query scratch mark after reading `result`.
- **`ranked` (`I4-7a`, `ML-6`):** the pre-pass builds the candidate list once in the handler
  activation's scope (outside the per-evaluation mark), along with two continuation scalars:
  `has_tie_anchor: Bool` (initially `false`) and `tie_anchor_s: Float` (`0.0`). On each resume step,
  caller passes `(has_tie_anchor, tie_anchor_s)` in `args`:
  - If `has_tie_anchor == true`: `ScopedEvaluate` scans the remaining unyielded candidates for any
    candidate with `tie_anchor_s - s_j <= score_tolerance` and yields the one with the smallest
    canonical `candidate_id` **without moving `tie_anchor_s`**.
  - If `has_tie_anchor == false` (or no remaining candidate lies within `score_tolerance` of the old
    `tie_anchor_s`): `ScopedEvaluate` finds the greatest remaining score $s_{\max}$, sets the
    continuation's `has_tie_anchor = true` and `tie_anchor_s = s_max`, and yields the smallest
    canonical `candidate_id` within `s_max - s_j <= score_tolerance`.
  - Caller removes/marks the yielded candidate in activation scope and releases the per-step scratch
    mark. This enforces strict non-transitive tie groups (`ML-6`).
- **`consensus` (`I4-9`, `ARCH-3`):** v1 continuous predicates carry 1-D scalar readings (`Float`).
  The caller pre-pass filters `ACCEPTED` readings within `alignment + mapping_uncertainty` of
  $t_\star$ (`I4-D1` §8.2) and sorts them by scalar value $x_1 \le x_2 \le \dots \le x_n$ (breaking
  ties by canonical `(principal, event_id)`). Inside `ScopedEvaluate`, single-linkage clustering on
  1-D sorted data reduces to an **`O(n)` contiguous-run scan** (`x_{i+1} - x_i <= cluster_tol`)
  using scalar `temp.*` registers only (zero mutation of pinned memory, `ARCH-3`): each contiguous
  run's diameter is `x_end - x_start`; runs exceeding `max_diam` emit singleton diameter-ambiguous
  clusters; and the winning cluster's fused `(fused_x, fused_r)` is computed via `sumC` in scalar
  `temp.*` registers. *(If multi-D continuous predicates are ever added post-v1, union-find runs in
  the caller pre-pass under the per-query scratch mark and passes read-only cluster IDs into
  `ScopedEvaluate`.)*

### 7.3 `O3` split: ranked continuations (`I4-7a`) vs commit-point verification tokens (`I4-7b`)

**1. Ranked continuation (`I4-7a`):**

- Lives strictly in the handler activation's scope (never linked onto `d.epistemic`).
- Holds the remaining candidate list, `has_tie_anchor`, `tie_anchor_s`, and
  `captured_state_version`. Before every resume step, compares
  `captured_state_version == EpistemicStateVersion.version`; mismatch refuses `StaleEpistemicQuery`.
- Released automatically on exhaustion, handler return, turn abort, resume, or upgrade
  (`Fate::Dropped`, reason: `"handler activation dies on resume and upgrade"`). Repeated `truest`
  and `ranked` queries leave `d.epistemic` live cell count delta = `0`.

**2. Commit-point verification token (`I4-7b`, Proposed Amendment A23):**

- **Definition of "acts on":** a token is minted **only** at the commit point of a non-speculative
  turn that commits an observable effect (sending a message, mutating a belief/field, or emitting an
  action) whose handler bound a `"selected"` result from `truest`, `ranked`, or `consensus`. A pure
  read query mints zero tokens. No verifier-requested token message exists in `I3-3a`'s tagged
  union, so that spec clause is dropped for v1.
- **Storage:** committed under `agent + d.epistemic` in a `VerificationTokens` rank (Proposed
  Amendment A23 to spec 2.1 `"an intention heads query tokens"`, until P17 intentions exist).
- **Fields** (`~30` cells per token with 1–2 observations): `token_id` (`Str`), `predicate` (`Str`),
  `domain` (`Str`), `key_tuple` (`Str`/canonical), `value_tuple` (`Str`/canonical), `obs_ids`
  (`List<Str>`), `obs_versions` (`List<Int>`), `state_version` (`Int`, audit metadata only),
  `minted_turn` (`Int`, from `EpistemicTurnCounter.turns`), `expires_turn` (`Int` =
  `minted_turn + epistemic_token_retention_turns`).
- **Retention unit and eviction rule:** retention is counted strictly in **committed actor turns**
  (`EpistemicTurnCounter.turns`, `Fate::Carried`), never wall time and never raw `state_version`
  (which resets on resume). Thus replay is 100% deterministic and tokens survive resume and upgrade.
  Eviction **never** precedes expiry (`turns > expires_turn`). At mint time, expired tokens are
  lazily pruned first; if the live count still equals `vagent.epistemic_token_cap` (default `32`),
  minting refuses `VerificationTokenCapReached` and evicts nothing.
- **Cross-check contract with `V-D`:** `EpistemicLimits::validate()` requires
  `token_retention_turns >= verify_pending_life_turns + verify_retransmit_bound_turns` (§2.3).
  `I3-4a` matches incoming verification targets against `(token_id, obs_ids, obs_versions)`; a token
  that has passed `expires_turn` (or whose referenced observation was retired past retention)
  refuses `ExpiredVerificationTarget`.

______________________________________________________________________

## 8. Eligibility, `Re` default (`Q8`), counted-code version (`m7`) and `I3-3D` §17 closure

### 8.1 Query-time and training-time eligibility (`ML-5`)

An observation record is **query-eligible** iff all six conditions hold at query time:

1. **Live health:** `rtHealth` recomputed at query time is not `FAULTED` (the ingestion-time
   `health` stamp is never trusted for eligibility).
1. **Gate exclusion (A17):** for `consensus` fusion, the source is not carrying an active
   `gate_excluded` evidence reason (fast gate pair `(64, 0.70, >= 48)`).
1. **Clock rebase (`I3-3b2`, `m8`):** for `actor_mapped` predicates, `rtClockRebase(instance, t)`
   succeeds (called for every steady-basis record, same instance included). Any record that fails
   rebase is excluded from age checks, alignment checks, **and label pairing (`m8`, §5.2)**.
1. **Freshness and negative-age clamp (`ML-5`):**
   `-(clock_skew + mapping_uncertainty) <= now - acquired_at <= max_age + mapping_uncertainty`.
   Before passing age into `decay` (`I4-D1` §3.3), clamp `age = max(0.0, now - acquired_at)` so a
   valid within-skew future-timestamped reading receives `age = 0.0` (zero decay) rather than
   failing `decay`'s `age >= 0` domain check.
1. **Verdict:** `verdict == "ACCEPTED"`, or (`verdict == "UNTESTED"` and
   `policy.allow_untested == true` and strategy is `truest`/`ranked`; never `consensus`). `REJECTED`
   is always ineligible.
1. **Freeze (`ML-5`, `I3-3D` §17):** `rtHealth`'s derived `frozen` flag for the source/stream is
   `false` (covering both telemetry `kReasonFreeze` reasons and active excitation `stream.frozen`).

**Training eligibility (`frozen` readings, `ML-5`, `I3-3D` §17):** readings from a `frozen` stream
**do not train**. Observation records gain an optional `frozen: Bool` stamp (`0` cells when absent,
`+2` cells when set; registered in §9.3):

- At ingestion, if the source carries an active telemetry `kReasonFreeze` reason, ingestion stamps
  `obs.frozen = true`.
- When `freeze_check` flags an excited stream over window `[from, until]`, it retroactively stamps
  `obs.frozen = true` on all retained observation records of that stream whose `acquired_at` falls
  in `[from, until]`.
- `ledgerApply` refuses `FrozenObservation` whenever `obs.frozen == true` (§5.2).

### 8.2 `Q8` `Re` default (`vagent.epistemic_health_evidence_reasons`) and test update (`ARCH-7`)

`I4` writes three distinct evidence-origin reasons that can legitimately coexist on one source:

1. `gate_fraction` — `FAULTED` latch when both fast (`64, 0.70, 48`) and slow (`4096, 0.70, 2048`)
   gate pairs hold (A12).
1. `reference_suspect` — common-cause reference drift degrade (`I4-D1` §7.5).
1. `gate_excluded` — non-latching fusion exclusion while the fast gate pair holds (A17).

Keeping `Re = 1` would force lossy precedence eviction (e.g. `gate_excluded` overwriting
`reference_suspect`, hiding reference drift). Raising `Re` from `1` to `3` adds
`2 * kReasonCells = 32` cells per live profile and preserves all three without eviction.

**Ruling (`Q8`):** set `kDefaultEpistemicHealthEvidenceReasons = 3` (range `[1, 8]` unchanged).
`healthBound(3, 1, 3, 4)` (`epistemic_abi_health.hpp:152`) becomes:

```text
healthBound(3, 1, 3, 4) = 14 + 16 * ((3 - 1) + 1 + 3) + 20 * 4 = 14 + 96 + 80 = 190 cells
```

(up from `158` at `Re = 1`, `+32` cells per live profile).

**Required test update (`ARCH-7`):** raising `healthBound` to `190` increases the per-source reserve
by `32` cells (`128 * 190 = 24,320` cells at default `maxSources = 128`). `I4-1b` updates
`AFullEpistemicBudgetStillCheckpoints` (`tests/xuzz/vagent_epistemic_resume_test.cpp:549-552`) to
compute its filled-cells lower bound from `cells - maxSources * healthBound(3, 1, 3, 4)` (or the
configured `maxSources` of the fixture) rather than a hardcoded `88%` threshold.

### 8.3 `m7` counted-code version stamp and upgrade rule (`ML-7`)

To guarantee `health_fraction` is never used as a learned feature across a counted-code version
change (`I3-3D` §17 `m7`):

1. Every observation record carries `counted_codes_version: Int64` (additive field, `+2` cells per
   record), stamped with `kHealthRefusalCodesVersion` (`2`, `epistemic_health.hpp:164`) at
   ingestion.
1. Every `CalibrationRecord` stamps `counted_codes_version: Int64` at creation (§3.2).
1. When `health_fraction` is declared in `policy.features` (`I5-3`+), any observation with
   `obs.counted_codes_version != record.counted_codes_version` is ineligible for SGD feature
   training.
1. **Translator upgrade/resume rule (`ML-7`):** on upgrade or resume, whenever `health_fraction` is
   in `policy.features` and a carried `CalibrationRecord` has
   `record.counted_codes_version != kHealthRefusalCodesVersion`, the translator leaves the
   prior-epoch record untouched as history and opens a fresh `CalibrationRecord` at
   `model_epoch + 1` stamped with `kHealthRefusalCodesVersion` (prior weights/normalizer reset to
   initial state so old and new `health_fraction` definitions never mix in one model).

______________________________________________________________________

## 9. Refusal vocabulary, updated cell census (`O7`), translator plan and amendments

### 9.1 Complete refusal vocabulary

All resume/upgrade refusals use `TransferRefusal` (`epistemic_refusal.hpp`); no new `TransferCode`
enumerator is needed (`PolicyEncodingChanged` and `UnknownShapeVersion` already exist from `T1b1`).
New `I4-D1` and `I4-D2` refusals:

| Refusal name                      | Layer / Channel                   | Slice   | Meaning                                                                                 |
| --------------------------------- | --------------------------------- | ------- | --------------------------------------------------------------------------------------- |
| `PolicyEncodingChanged`           | `TransferRefusal` (existing)      | `I4-1a` | Saved policy tag (`vagent-policy-2`) != `kPolicyEncoding` (`-3`).                       |
| `UnknownShapeVersion`             | `TransferRefusal` (existing)      | `I4-1b` | Saved shape (`1`) != `kEpistemicShapeVersion` (`2`).                                    |
| `InvalidEpistemicPolicy`          | Static checker / load             | `I4-1a` | Bad key, domain/stability violation, SGD key under Beta, or `online_sgd` before `I5-4`. |
| `UnsupportedRiskModel`            | Static checker                    | `I4-5`  | `risk: "lcb"` paired with `online_sgd`.                                                 |
| `EpistemicInReadOnly`             | Static checker                    | `I4-5`  | Arbitrated query inside a read-only context forbidding it.                              |
| `ImpureRankedBody`                | Static checker                    | `I4-5`  | Effectful statement inside a `ranked` guard/body.                                       |
| `InvalidEpistemicState`           | Scope `refuse_*` / pre-pass       | `I4-2`  | Non-finite or out-of-domain state read from a record (`I4-D1` §3.10).                   |
| `EpistemicNumericFault`           | Scope `refuse_*`                  | `I4-2`  | Overflowing/non-finite intermediate or VM `Precondition` (`I4-D1` §3.10).               |
| `InvalidVariance`                 | Ingestion / scope `refuse_*`      | `I4-2`  | Non-finite or non-positive variance (`I4-D1` §3.10).                                    |
| `MaxCandidatesExceeded`           | Query pre-pass / `refuse_*`       | `I4-6`  | Eligible candidates exceed `vagent.epistemic_max_candidates`.                           |
| `DependentMeasurements`           | Scope `refuse_*`                  | `I4-4`  | Unaudited dependence where policy requires independent groups (`ML-2`).                 |
| `CutBelowFloor`                   | `ScopedEvaluate` (`Refused`)      | `I4-6`  | `Cut` attempted below scope choice-point floor.                                         |
| `EpistemicTypeMismatch`           | `ScopedEvaluate` (`Refused`)      | `I4-6`  | Mapped from `ScopedRefusal::TypeMismatch` (non-`Deref` schema fault).                   |
| `EpistemicResourceLimit`          | `ScopedEvaluate` (`Refused`)      | `I4-6`  | Mapped from `ScopedRefusal::ResourceLimit`.                                             |
| `EpistemicCursorFault`            | `ScopedEvaluate` (`Refused`)      | `I4-6`  | Mapped from `ScopedRefusal::CursorOwnership`.                                           |
| `StaleEpistemicQuery`             | `ranked` resume                   | `I4-7a` | `EpistemicStateVersion` changed since continuation creation.                            |
| `VerificationConflict`            | `ledgerApply`                     | `I5-1a` | Duplicate adjudication for one observation or bad `predecessor`.                        |
| `ExpiredLabel`                    | `ledgerApply`                     | `I5-1a` | Stale calibration/model/feature epoch, failed `m8` rebase, or past `feedback_horizon`.  |
| `FrozenObservation`               | `ledgerApply`                     | `I5-1a` | Target observation carries `frozen == true` (§8.1, `ML-5`).                             |
| `EpistemicBudget`                 | Host `admitCells` / `ledgerApply` | `I5-1a` | Per-epoch cap, global ledger cap, or `epistemic_cells` + reserve ceiling hit.           |
| `VerificationTokenCapReached`     | Commit-point mint                 | `I4-7b` | Live unexpired tokens at `vagent.epistemic_token_cap`; evicts nothing.                  |
| `InvalidDependencePartition`      | Group admission                   | `I4-4`  | Empty group, overlapping member, or `rho` outside `[0, 1]`.                             |
| `UnauthorizedDependenceAdmission` | Group admission                   | `I4-4`  | Missing, revoked, or self-certified admission grant.                                    |

### 9.2 Updated cell budget census (`O7`)

All figures are under the default `vagent.epistemic_cells = 24,576` and
`vagent.value_operations = 65,536`:

| Component                                                                               | Cells                   | Basis                                                               |
| --------------------------------------------------------------------------------------- | ----------------------- | ------------------------------------------------------------------- |
| Agent headers (`Shape` + `StateVersion` + `TurnCounter` + `LedgerCounter` + `audience`) | `15`                    | `5 * 3` cells (§4.1, `ARCH-4`)                                      |
| Clock lineage (`8` segments, `I3-3b2`)                                                  | `91`                    | `3 + 8 * 11` (`epistemic_limits.hpp:207-208`)                       |
| Extended policy master additions + `4` dependence groups (1 predicate)                  | `79`                    | `15 + 4 * 16`                                                       |
| `VerificationTokens` at default cap (`32` tokens × `30` cells)                          | `960`                   | §7.3 (`token_cap = 32`)                                             |
| **Fixed + token reserve subtotal**                                                      | **`1,145`**             | Leaves **`23,431`** cells for sources + ledgers                     |
| Profile base (`48` `I3-1` + `28` `I3-3` + `8` profile gate counters)                    | `84`                    | `I3-3D` §12 + `I4-D1` §7.2                                          |
| Health reserve (`healthBound(3, 1, 3, 4)` with `Re = 3`)                                | `190`                   | §8.2 (`+32` over `I3-3d`'s `158`)                                   |
| `CalibrationRecord` (1 predicate/domain, `ledger_cells` + `R_g`/`N_g`)                  | `35`                    | §3.2 (`31` base + `4` `R_g`/`N_g`, `ML-3`)                          |
| Observation records (`82` `I3-2` + `6` `I3-3` + `2` `m7` = `90`/rec; `+2` if `frozen`)  | `360` / `1,440`         | At `4` records (`history=4`, 1 key) / `16` records (`4` keys × `4`) |
| **Per-source total (before ledger)**                                                    | **`669`** / **`1,749`** | `4` records / `16` records per source                               |
| Global ledger reserve (`256` entries × `29` cells worst-case)                           | `7,424`                 | §5.4 (`5,888` cells under `beta_reputation` at `23` cells/entry)    |

Resulting capacity under `24,576` cells:

- **With full global ledger (`256` labels) + `32` tokens:** `16,007` cells remain for sources ->
  **`23` sources** at `4` records/source, or **`9` sources** at `16` records/source.
- **Freshly ingested (0 labels, 32 tokens):** `23,431` cells -> **`35` sources** at `4`
  records/source, or **`13` sources** at `16` records/source.
- **Checkpoint value-operations:** `24,576 * ~2 = ~49,152` epistemic value ops + `~3,000` actor ops
  = `~52,152 < 65,536` (`> 20%` headroom).

### 9.3 Shape version (`1 -> 2`), `OwnedStructure` registry and coverage (`ARCH-6`, `ML-5`, `ML-7`)

`I4-1b` bumps `kEpistemicShapeVersion` from `1` to `2` (`epistemic_shape.hpp:30`) because
`CalibrationRecord` re-homes the retired observation chain (`X-6`) and introduces the
`EpistemicStateVersion` / `EpistemicTurnCounter` / `EpistemicLedgerCounter` headers. Saved shape `1`
state refuses at T1's pre-flight via `TransferCode::UnknownShapeVersion` (`saved = 1`,
`current = 2`).

New `OwnedStructure` entries registered in `epistemic_translate_registry.cpp` (all `since = 2`;
every `Float` field verified by **bit-pattern equality** in translator parity tests, `I4-D1` §5.1):

| `id`                       | `dimension`   | `where`            | `resume`  | `upgrade` | Bit-equal doubles / notes                                                                                                                                                                           |
| -------------------------- | ------------- | ------------------ | --------- | --------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `epistemic_state_version`  | `d.epistemic` | `agent header`     | `Derived` | `Derived` | Re-minted at `0`; ignored by `probeEpistemicState` and `epistemicStateDigest`.                                                                                                                      |
| `actor_turn_counter`       | `d.epistemic` | `agent header`     | `Carried` | `Carried` | Minted lazily on first commit; `turns > 0` sets `probe.populated = true`.                                                                                                                           |
| `actor_ledger_entries`     | `d.epistemic` | `agent header`     | `Carried` | `Carried` | Minted lazily on first `ledgerApply`; `entries > 0` sets `probe.populated`.                                                                                                                         |
| `domain_policy_record`     | `d.epistemic` | `predicate master` | `Derived` | `Derived` | Extends `predicate + d.epistemic` master (`hash`, `signature`, `encoding`, `domain`).                                                                                                               |
| `dependence_group_epoch`   | `d.epistemic` | `predicate master` | `Carried` | `Carried` | Carried separately from derived policy fields (`ARCH-6`).                                                                                                                                           |
| `dependence_groups`        | `d.epistemic` | `predicate master` | `Carried` | `Carried` | `rho` bit-equal; `members` clone links rebuilt; counted in `countOwnedCells`.                                                                                                                       |
| `calibration_record`       | `d.epistemic` | `profile rank`     | `Carried` | `Carried` | `alpha`, `beta`, `gate_rejected`, `gate_events` bit-equal; `ledger_cells` carried; opens new `model_epoch` if `counted_codes_version` changed with `health_fraction` in `policy.features` (`ML-7`). |
| `profile_gate_counters`    | `d.epistemic` | `profile field`    | `Carried` | `Carried` | `gate_rejected_fast/slow`, `gate_events_fast/slow` bit-equal.                                                                                                                                       |
| `observation_counted_ver`  | `d.epistemic` | `record field`     | `Carried` | `Carried` | `counted_codes_version: Int` (`m7`).                                                                                                                                                                |
| `observation_frozen_stamp` | `d.epistemic` | `record field`     | `Carried` | `Carried` | Optional `frozen: Bool` stamp (`ML-5`).                                                                                                                                                             |
| `label_ledger`             | `d.epistemic` | `calibration rank` | `Carried` | `Carried` | `q` and `features` floats bit-equal; strict ascending `ordinal` order preserved.                                                                                                                    |
| `verification_tokens`      | `d.epistemic` | `agent rank`       | `Carried` | `Carried` | `obs_ids`, `obs_versions`, `expires_turn` carried; counted in `countOwnedCells`.                                                                                                                    |
| `ranked_continuation`      | —             | `activation scope` | `Dropped` | `Dropped` | `dropReason`: `"handler activation dies on resume and upgrade"`.                                                                                                                                    |

**Coverage script update (`ARCH-6`):** each slice that adds a new ABI constant prefix (e.g.,
`kCalib*`, `kLedger*`, `kGroup*`, `kToken*`, `kPolicy*`) extends `FIELD_PREFIXES` in
`tools/check-translator-coverage.py` in the same commit so the coverage oracle verifies 100% of new
fields.

### 9.4 Proposed amendments (for `decisions.md` §3)

| #   | Spec section | Amendment                                                                                                                                                                                                              |
| --- | ------------ | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| A22 | 2.1          | Remove `incarnation` from the per-source calibration record key (`(principal, predicate, domain, calibration_epoch, model_epoch, feature_schema)`) so `incarnation: signed` auto-advance cannot whitewash calibration. |
| A23 | 2.1          | Commit-point verification tokens live in a bounded, turn-retained `VerificationTokens` rank under `agent + d.epistemic` rather than under an intention, until P17 intentions exist (`O3`).                             |
| A24 | 5.1          | Inactive profile pruning refuses any profile with learned evidence (`label_count > 0`, non-prior `alpha`/`beta`, or non-zero gate counters), closing the prune-and-rebind whitewash (`m12`).                           |

### 9.5 Slice-by-slice acceptance and test matrix

| Slice          | Key acceptance tests                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                         |
| -------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `I4-1a`        | `vagent-policy-3` tag asserted; `vagent-policy-2` refused via `TransferCode::PolicyEncodingChanged`; all 35 keys boundary-tested; `lambda_reg <= 0` and `eta0 * lambda_reg > 1.0` refused (`ML-1`); `feature_clip` validated; SGD keys refused under `beta_reputation`; `c` refused under `mean`; 8 gate settings validated; policy master retains `decodePolicy` fields (`ARCH-6`); `2.1-12` and `2.1-13` invariants enforced.                                                                                                                                                                                                                                                                                                                                                                                                                              |
| `I4-1b`        | Full-key lookup with forced hash collisions; incarnation auto-advance keeps calibration (A22); prune refused when `label_count > 0` (A24); `O(1)` reset opens new `calibration_epoch` and zeroes `ledger_cells`; `rtBumpStateVersion` called by all §4.2 "Yes" writers and never by `R`/`N` drift; `EpistemicStateVersion` skipped by `epistemicStateDigest`; lazy `EpistemicTurnCounter` / `EpistemicLedgerCounter` set `probe.populated` when `> 0`; shape `1` refused via `UnknownShapeVersion`; `Re = 3` (`healthBound = 190`); `AFullEpistemicBudgetStillCheckpoints` lower bound updated from `cells - maxSources * healthBound(3, 1, 3, 4)` (`ARCH-7`); `m7` `counted_codes_version` and `ML-5` `frozen` record stamp; `FIELD_PREFIXES` updated in `check-translator-coverage.py`; translator parity bit-equal (including `ML-7` `model_epoch` bump). |
| `I4-2`         | `bootstrapEpistemic()` on-demand only; `VortexStdLib::callEpistemic` executes all 704 `I4-D1` vectors through the thin `ScopedEvaluate` harness (`ARCH-2`); all 6 mutants rejected; `FLT_EVAL_METHOD == 0` + `-ffp-contract=off`; non-finite inputs produce `refuse_InvalidEpistemicState` / `refuse_EpistemicNumericFault`.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                 |
| `I5-1a`        | `ledgerApply` full recompute matches closed forms and `I4-D1` vectors; replacement splices in-place preserving ascending `ordinal` and `len == label_count` (`ML-3`); replacement succeeds at `epistemic_ledger_cap` and `epistemic_ledger_global_cap`; duplicate adjudication refuses `VerificationConflict`; stale `calibration_epoch`, `model_epoch`, `feature_schema`, failed `m8` `rtClockRebase`, or past `feedback_horizon` all refuse `ExpiredLabel` (`ML-4`); `obs.frozen == true` refuses `FrozenObservation` (`ML-5`); host `admitCells` enforces `epistemic_cells` + `epistemicReserve(state)` (`ARCH-4`); `O(1)` reset of 16 full ledgers within `< 5%` turn grant; translator parity bit-equal; `AFullEpistemicBudgetStillCheckpoints` passes at full `256`-entry global cap.                                                                  |
| `I4-3`         | `sumC`, `nEff`, `pool`, `at_least`, `pool_guard` pass `I4-D1` vectors via `callEpistemic` and inline; canonical order permutation-invariant; `rho = 1` weaker corroborator lowers score.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     |
| `I4-4`         | Disjoint non-empty partition enforced; overlapping/empty/bad-`rho` refuses `InvalidDependencePartition`; forged grant refuses `UnauthorizedDependenceAdmission`; audit provenance copied into arena; any unassigned supporting source collapses entire candidate pool to `rho = 1.0` (`ML-2`); `countOwnedCells` charges group cells; translator parity bit-equal.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                           |
| `I4-5`–`I4-7b` | Single shared `epistemic-scope-1` callback per actor (`ARCH-5`); 1-cycle `destResetName`; `result.best` assigned on all `Value` paths (`ARCH-1`); `refuse_<Code>` aborts turn rolling back `m0`; domain abstention continues turn; `age` clamped to `>= 0` within `clock_skew` (`ML-5`); `ranked` non-transitive tie anchor (`ML-6`); `StaleEpistemicQuery` on version bump; zero live cell leak across repeated `truest`/`ranked` queries; commit-point token minted only on acted-on commit; `token_retention_turns >= pending + retransmit` validated; `VerificationTokenCapReached` evicts nothing; `I4-6` & `I4-9` upgrade-scratch gate `<= 32 KiB` (`ARCH-5`); 1-D sorted `O(n)` `consensus` clustering (`ARCH-3`); translator carries tokens across resume and upgrade.                                                                               |

______________________________________________________________________

## 10. Review dispositions (round 1 and confirmation)

**Confirmation verdicts (2026-12-14, Revision 2):** **ARCH/VM: PASS** (ARCH-1..7 all confirmed
closed, 0 open findings); **ML Gate: PASS** (ML-1..7 all confirmed closed, 0 open findings).

| ID     | Persona | Severity | Disposition                                                                                                                                                                                                                                                                       | Section                |
| ------ | ------- | -------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ---------------------- |
| ARCH-1 | ARCH/VM | BLOCKING | Adopted. In-scope refusals route through `outcome = "Value"` (`status = "refuse_<Code>"`); caller aborts `m0`; `result.best` assigned via `Point(arg.candidates, result.best)` on every `Value` path; pre-pass validates finiteness.                                              | §1.2, §7.1, §9.5       |
| ARCH-2 | ARCH/VM | BLOCKING | Adopted. Standalone `std:epistemic/*` wrapped in a thin `ScopedEvaluate` harness invoked by budgeted `VortexStdLib::callEpistemic` so bare `WorkerContext` tests run `stepScopedStructure`.                                                                                       | §6.2, §6.4, §9.5       |
| ARCH-3 | ARCH/VM | BLOCKING | Adopted. 1-D scalar readings sorted by value in caller pre-pass; `ScopedEvaluate` runs `O(n)` contiguous-run single-linkage clustering in scalar `temp.*` registers with zero writes to pinned memory.                                                                            | §1.2, §7.2, §9.5       |
| ARCH-4 | ARCH/VM | BLOCKING | Adopted. Host `admitCells` enforces `epistemic_cells` + `epistemicReserve(state)`; `EpistemicLedgerCounter` (`actor_ledger_entries`) registered as `Fate::Carried`; paired with `ML-3` active-only `record.ledger`.                                                               | §4.1, §5.2, §9.2–9.3   |
| ARCH-5 | ARCH/VM | MAJOR    | Adopted. One shared `epistemic-scope-1` callback per arbitrating actor (dispatched by `arg.mode`), `PrimediaSpan` string interning, and `<= 32 KiB` upgrade-scratch gate in `I4-6` and `I4-9`.                                                                                    | §6.2, §6.3, §9.5       |
| ARCH-6 | ARCH/VM | MAJOR    | Adopted. Lazy `EpistemicTurnCounter` sets `probe.populated` when `> 0`; `epistemicStateDigest` skips `EpistemicStateVersion`; policy master extended in place; `dependence_group_epoch` + `dependence_groups` split as `Carried`; `countOwnedCells` and `FIELD_PREFIXES` updated. | §3.1, §4.1, §9.3, §9.5 |
| ARCH-7 | ARCH/VM | MAJOR    | Adopted. `AFullEpistemicBudgetStillCheckpoints` (`vagent_epistemic_resume_test.cpp:549-552`) updated in `I4-1b` to compute lower bound from `cells - maxSources * healthBound(3, 1, 3, 4)`.                                                                                       | §8.2, §9.5             |
| ML-1   | ML Gate | MAJOR    | Adopted. `lambda_reg` restricted to `(0, 1e6]`; static stability check `eta0 * lambda_reg <= 1.0`; `feature_clip` added (`(0, 1e3]`, default `10.0`); `weight_floor` dropped.                                                                                                     | §2.2, §9.5             |
| ML-2   | ML Gate | MAJOR    | Adopted. If any eligible supporting source of a candidate is unassigned in the active `group_epoch`, the entire candidate pool collapses to one group with $\rho = 1.0$ (`consensus` refuses `DependentMeasurements`).                                                            | §3.1, §7.2, §9.5       |
| ML-3   | ML Gate | MAJOR    | Adopted. Replacements excise predecessor and splice in exact position (strict ascending `ordinal`, `len == label_count`); replacements exempt from entry caps; `ledger_cells` added to `CalibrationRecord` and census.                                                            | §3.2, §5.1–5.3, §9.2   |
| ML-4   | ML Gate | MAJOR    | Adopted. Added `model_epoch`, `feature_schema`, `m8` `rtClockRebase`, and `feedback_horizon` checks (all refusing `ExpiredLabel`) to `ledgerApply` step 1 and `I5-1a` tests.                                                                                                      | §5.2, §9.5             |
| ML-5   | ML Gate | MAJOR    | Adopted. Freshness check allows `-(clock_skew + mapping_uncertainty)` and clamps `age = max(0.0, now - acquired_at)`; query reads `rtHealth` `frozen`; optional `frozen: Bool` record stamp governs `ledgerApply` training.                                                       | §8.1, §9.3, §9.5       |
| ML-6   | ML Gate | MAJOR    | Adopted. `has_tie_anchor: Bool` and `tie_anchor_s: Float` carried in `ranked` continuation and `args_schema`, advancing anchor only when current tie group is exhausted.                                                                                                          | §7.1, §7.2, §9.5       |
| ML-7   | ML Gate | MINOR    | Adopted. Translator opens a new `model_epoch` stamped with `kHealthRefusalCodesVersion` when `health_fraction` is in `policy.features` and `record.counted_codes_version` differs.                                                                                                | §8.3, §9.3, §9.5       |
