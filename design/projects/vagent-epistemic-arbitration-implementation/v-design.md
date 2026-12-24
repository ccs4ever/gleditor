# V-D: verification loop design (`I3-4a`..`I3-4c`, `I5-1b`, `W2`)

**Status: Accepted (Revision 2, 2026-12-20, ML Gate PASS & DIST/SEC PASS).** After round 1
two-persona review (`ML-1`..`ML-6` from ML Gate; `DIST-1`..`DIST-11` from DIST/SEC; every finding is
dispositioned and confirmed closed in §7). Verification Loop Design (`V-D`) for Milestone M5
([remaining-plan.md](remaining-plan.md) §4.4–§4.5: `I3-4a`, `I3-4b1`, `I3-4b2`, `I3-4c`, `I5-1b`,
`W2`), cross-consistent with accepted [I4-D2 rev 2](i4-d2-design.md) and accepted
[I3-3D rev 2.1](i3-3-design.md). Spec authority:
[P19 v1.5](../../vagent-dynamic-source-weighting-and-epistemic-arbitration.md) §§2.1–2.2, 4, 6.3,
8.1–8.2. Rulings applied: `P2-2`, `P2-3`, `D2`, `O3`, `F14`, `A3`, `A22`, `A23`, `A24`, and `I3-3D`
§§3.1–3.8, 16–17.

______________________________________________________________________

## 1. Scope, authority and seams with `I4-D2` (Rev 2) and `I3-3D` (Rev 2.1)

`V-D` specifies the end-to-end authenticated epistemic verification loop across five M5
implementation slices (`I3-4a`, `I3-4b1`, `I3-4b2`, `I3-4c`, `I5-1b`) and the CLI production slice
(`W2`). It adds no C++ learning state, no hidden side-table calibration, and no change to
`CompactOpNode`, store formats, or 64 KiB Merkle pieces.

### 1.1 Seam with `I4-D2` (Rev 2)

`V-D` consumes the following frozen `I4-D2` Rev 2 interfaces without modification:

1. **Commit-point verification tokens (`I4-7b`, A23):** stored under `agent + d.epistemic` in
   `VerificationTokens` (`~30` cells/token, `token_id`, `predicate`, `domain`, `key_tuple`,
   `value_tuple`, `obs_ids`, `obs_versions`, `state_version`, `minted_turn`, `expires_turn`), minted
   at commit of an acted-on `"selected"` query (`truest`, `ranked`, `consensus`), and retained in
   committed actor turns (`EpistemicTurnCounter.turns`, `Fate::Carried`).
1. **Retention inequality (`I4-D2` §2.3, §7.3):** `EpistemicLimits::validate()` enforces
   `token_retention_turns >= verify_pending_life_turns + verify_retransmit_bound_turns`
   (`256 >= 128 + 64 = 192` at defaults) so no in-flight verification can outlive the token it
   targets when the issuer follows the bounded retransmit schedule (§4).
1. **Label ledger & single writer (`I5-1a`, `I4-D2` §5):** `LabelLedgerEntry` (`22`–`29` cells),
   `VerificationVersion` (`14` cells), and `ledgerApply` (`epistemic_emit_ledger.cpp`) are the sole
   write path to `CalibrationRecord.alpha` and `CalibrationRecord.beta`, including in-place
   replacement splicing (`ML-3`), `calibration_epoch` / `model_epoch` / `feature_schema` / `m8`
   `rtClockRebase` / `feedback_horizon` gates (`ML-4`), `obs.frozen` gate (`ML-5`), and host
   `admitCells` enforcement respecting `epistemicReserve(state)` (`ARCH-4`).
1. **Actor-global state & counters (`I4-D2` §4):** `EpistemicStateVersion` (bumped once per
   committed adjudication via `rtBumpStateVersion`), `EpistemicTurnCounter` (`Fate::Carried`), and
   `EpistemicLedgerCounter` (`Fate::Carried`).
1. **Policy keys (`I4-1a`, `I4-D2` §2.2):** `feedback_horizon` (`Duration`, default `max_age`) and
   `alternative_set` (`"open"` default, or `"functional_exhaustive"` for `I5-1b` competing-value
   negative labelling).

### 1.2 Seam with `I3-3D` (Rev 2.1)

`V-D` consumes the following frozen `I3-3D` Rev 2.1 interfaces:

1. **Signed envelope and common header (`I3-3a1`, `epistemic_adapter_wire.hpp`):** bencode envelope
   `{b, c?, k, s}` around canonical bencode body `{h, p}` signed with Ed25519 over
   `kDomainVagentSigned` (`"xanadu-vagent-signed-v1\n"`). `SignedHeader` already reserves
   `SignedKind::Verification` (`kind: "verification"`) with all nine required header fields plus
   required `low_watermark: Int >= 0` (`I3-3D` §3.2).
1. **`expires` ruling on `verification` (`I3-3D` §3.2 "V-D decides"):** `expires` is **optional** on
   `SignedKind::Verification`. When present, fresh intake admission checks `expires` in Step 10
   against mapped host receipt time (`MessageExpired` / `LateDelivery`, §3.2), **after** Step 7
   journal lookup so an identical retry of an already-committed adjudication whose `expires`
   subsequently passed still returns the cached `VerificationOutcome` (spec 6.3-23).
1. **Trust & durable revocation (`I3-3a1`, `epistemic_adapter_verify.hpp`):** `SignedVerifier`
   validates canonical keys (`isAcceptableSignerKey`), `PinnedTrust` / `DelegatedTrust` via
   `MasterKeys` + `verifyDelegation`, and fails closed (`RevocationUnavailable`) until
   `DurableRevocationRegistry::ready()` is true.
1. **S-10 unverified replay shield in `SignedVerifier::checkUnseen` (`DIST-5`):** For
   `SignedKind::Verification`, `SignedVerifier` bypasses the observation-only `Duplicate`
   short-circuit so lost-reply retransmissions reach Step 7 journal lookup, **and** maintains a host
   mirror of committed `(audience, issuer)` state (`min_retained_incarnation`, per-incarnation
   `low_watermark`, and a per-`(audience, issuer, incarnation, seq)` `Settled` reply-cooldown
   entry). Before Step 5 Ed25519/cert verification:
   - `header.incarnation < min_retained_incarnation` refuses `StaleIncarnation` (`0` crypto work);
   - `header.sequence < mirror_low_watermark[incarnation]` refuses `VerificationTooOld` (`0` crypto
     work);
   - Repeated retries of an already-`Settled` sequence inside
     `vagent.epistemic.verify_reply_cooldown_ms` (default `100 ms`) refuse `IngressBackpressure`
     (`Retryable`, `0` crypto work), while legitimate `seq >= low_watermark` retries outside the
     cooldown pass through to Step 5 + Step 7 journal cache. The host mirror updates **only** on
     intake/settled commit (never on refusals) and is safely lost on restart/resume.
1. **Stable target identity (`I3-3a2`, `Q2`):** `agent.audience` (`EpistemicAudience.token` on
   `agent + d.epistemic`, 64 lowercase hex from CSPRNG, never a secret or capability, carried across
   resume and upgrade).

______________________________________________________________________

## 2. Surface syntax, `EpistemicVerifyGrant` and target resolution (`I3-4a`)

### 2.1 Surface syntax and static/runtime checker rules

Per P19 v1.5 §4, `token.hpp`, `lexer.cpp`, `parser_epistemic.cpp`, and `checker_epistemic.cpp` add
the verification statement:

```ebnf
Verify = ( 'confirm' | 'refute' ) Term [ 'with' 'weight' ':' Expr ] ;
```

- **No forgeable target literals:** `Term` holds the predicate identifier and typed argument
  expressions; it never encodes event IDs or observation IDs in tuple strings. Target observation
  IDs, `token_id`, optional `predecessor` adjudication ID, `evidence_ref`, and `evidence_scope`
  enter solely from the host-authenticated `$turn.verification` percept record.
- **Static checker (`checker_epistemic.cpp`):**
  1. The predicate in `Term` must be declared `arbitrated` (else static error `NotArbitrated`).
  1. `Term` arguments must match the predicate's declared arity and types and resolve to ground
     values at execution.
  1. If `with weight: Expr` is supplied, `Expr` must typecheck as `Float` (numeric literals
     coercible to `Float`); constant literals outside `(0, 1]` or non-finite fail statically with
     `ExcessiveWeight`.
  1. `confirm` and `refute` are forbidden inside read-only `answer` expressions, `for believes`
     guards, and `ranked` loop bodies (`EpistemicInReadOnly`, `ImpureRankedBody`).
- **Execution authority boundary (`UnauthorizedVerification`):** Executing `confirm` or `refute` in
  any ordinary plan turn or outside a host-validated `$turn.verification` processing turn
  immediately fails the statement/turn with `UnauthorizedVerification` and performs zero writes to
  `CalibrationRecord` or `record.ledger`.
- **Quality weight `q` (`ML-5`):** If `with weight: Expr` is present, its runtime value `q` must be
  finite in `(0, 1]`, `<= grant.max_weight`, **and `<= payload.q`** (when `payload.q` is supplied);
  otherwise `q` defaults to `payload.q` (which defaults to `1.0` when omitted on the wire). Any
  non-finite `q`, `q <= 0.0`, `q > 1.0`, `q > grant.max_weight`, or `q > payload.q` refuses
  `ExcessiveWeight`.

### 2.2 `EpistemicVerifyGrant` and host-wide self-certification ban (`F14`, `ML-5`, `DIST-8`)

`EpistemicVerifyGrant` (`verify_grants.hpp` / `agent_executor_verify.cpp`, parallel to
`EpistemicHealthGrant` in `health_grants.hpp`) is issued exclusively by the host/operator outside
the agent program:

| Field                     | Type / Domain                                      | Validation rule                                                                                 |
| ------------------------- | -------------------------------------------------- | ----------------------------------------------------------------------------------------------- |
| `id`                      | `Str` (`[A-Za-z0-9_.:-]`, `1..64` B)               | Non-empty identifier (`isValidVerifyGrantId`); recorded in `VerificationVersion`.               |
| `verifier`                | `VerifyIssuer` (64 lowercase hex)                  | Canonical SHA-256 of verifier key; passes `F14` self-certification check.                       |
| `trust`                   | `PinnedTrust` or `DelegatedTrust { master }`       | Matches `SignedVerifier` binding mode; `master` must not match any bound source's master.       |
| `target_audience`         | `Str` (64 lowercase hex)                           | Must equal the receiving agent's `EpistemicAudience.token`.                                     |
| `predicates`              | `1..N` `(predicate, domain)` pairs                 | Non-empty, distinct `(predicate, domain)` pairs declared on target actor.                       |
| `allowed_actions`         | `confirm`, `refute`, or both (`1..2`, no repeats)  | Refuses `UnauthorizedVerification` if payload `action` is not permitted.                        |
| `allowed_evidence_scopes` | `1..16` ASCII identifiers (`0x21..0x7E`, `1..64`B) | Non-empty closed set (e.g. `"human_audit"`, `"ground_truth_sensor"`, `"oracle"`).               |
| `max_weight`              | `Float`                                            | Finite in `(0, 1]`.                                                                             |
| `valid_calibration_epoch` | `std::optional<std::uint64_t>`                     | If set, enforces `obs.calibration_epoch == *valid_calibration_epoch` in W1/W3 (`ExpiredLabel`). |
| `allow_direct_target`     | `Bool` (default `false`)                           | When `true`, allows direct `obs_id` resolution without `token_id` (§2.4).                       |
| `lifetime`                | `steady_clock::duration`                           | `(0, epistemic_verify_grant_max_lifetime_ms]` (default 24 h); monotonic `CLOCK_BOOTTIME`.       |
| `max_pending`             | `std::uint32_t`                                    | `[1, epistemic_verify_pending_per_grant]` active pending intake jobs per grant.                 |

**Host-wide self-certification ban (`F14`, `ML-5`, `DIST-8`):** All five lifecycle sites —
`grantVerify`, `bindSource` / `reviveSource`, `resume` (`resumeRefusal` / post-resume `prepare`),
verification intake (Step 9), and `verifyProcessEntry` turn time (Step W3, checked for **every**
target in `payload.t` **and** every competing `I5-1b` observation under `functional_exhaustive`) —
enforce that:

1. `verifier` is **never** a bound source principal (active or tombstone) on **any** actor of the
   `AgentExecutor`, and never equals any target or competing observation's `source_principal`.
1. Under `DelegatedTrust { master }`, `master` **never** equals any bound source's
   `DelegatedTrust.master` on the executor.

If `bindSource` or `reviveSource` binds a source whose principal or master collides with an active
`EpistemicVerifyGrant`, `bindSource`/`reviveSource` refuses `SelfCertification` (`NeedsHostAction`)
and leaves zero bindings/cells. Any violation at intake or W3 refuses `SelfCertification`.

### 2.3 `VerificationPayload` wire format (`SignedKind::Verification`)

Extending `epistemic_adapter_wire.hpp` (`SignedHeader.kind == SignedKind::Verification`):

```text
verification_payload = bencode dict {  -- closed key set; canonical bencode
  "a": action            -- identifier: "confirm" | "refute"
  "e": evidence_ref      -- identifier (1..kMaxVerifyEvidenceRefBytes, 64 B)
  "g": evidence_scope    -- identifier (1..64 B)
  "p": predicate         -- identifier (1..256 B)
  "q": weight            -- optional 8-byte binary64 Float in (0, 1]; default 1.0
  "t": targets           -- non-empty list (1..epistemic_verify_max_targets) of target dicts:
                            { "o": obs_id, "s": source_principal (64 hex),
                              "v"?: obs_version (Int >= 1), "r"?: predecessor (identifier) }
  "u": tuple             -- list of ground SignedTupleItem matching predicate arity/types
  "x": policy            -- 64 lowercase hex (predicate policyHash)
  "k"?: token_id         -- optional identifier (commit-point VerificationTokens.token_id)
}
```

Shape rules at decode (`decodeSignedMessage`, Step 2):

- `header.low_watermark` is **required** (`Int >= 0`) and must satisfy
  `header.low_watermark <= header.sequence` (`MalformedMessage` otherwise).
- `e` (`evidence_ref`) is bounded to `kMaxVerifyEvidenceRefBytes` (`64` bytes, matching
  `kMaxHealthCodeBytes`, `DIST-4`).
- `targets` must be non-empty (`<= epistemic_verify_max_targets`, default `16`) and contain **no
  duplicate `obs_id`** (`DuplicateTarget`, `Terminal`) and **no
  `source_principal == header.issuer`** (`SelfCertification`).
- Canonical adjudication identifier: `effective_id = "<issuer>:<incarnation>:<sequence>"` (all three
  are validated `0x21..0x7E` / integer components from `SignedHeader`, globally unique per
  authenticated issuer event).

### 2.4 Target resolution (`token_id` vs direct observation ID, `ML-4`)

Target resolution splits `payload.u` by the predicate's declared key positions into
`(canonical_key, canonical_value)` and validates against `VerificationTokens` and `Observation`
records (`I4-D2` §3.2, §7.3):

1. **Token-bound resolution (`token_id` present — standard path):**
   - Scan `agent + d.epistemic` `VerificationTokens` rank (`I4-7b` §7.3) for `token.token_id == k`.
   - If found:
     - Check `EpistemicTurnCounter.turns <= token.expires_turn`; if `turns > token.expires_turn`,
       refuse **`ExpiredVerificationTarget`** (reserved exclusively for expired commit-point
       tokens).
     - Verify `token.predicate == payload.predicate`, `token.key_tuple == canonical_key`, and
       `token.value_tuple == canonical_value`, and verify every `target` in `payload.t` appears in
       `token.obs_ids` with matching `obs_version` (when `v` is present) and matching
       `source_principal`; mismatch refuses `MissingVerificationTarget`.
   - If `token_id` is absent from `VerificationTokens`:
     - Search current (`support + d.epistemic`) and retained (`calibrationRecord + d.epistemic`)
       observation records for `targets[].obs_id`. If any `obs_id` is absent or its `predicate` /
       `tuple` / `principal` mismatches, refuse `MissingVerificationTarget`.
     - If all `targets` exist in current/retained records: check epoch, `valid_calibration_epoch`,
       `m8` `rtClockRebase`, and `feedback_horizon` on each observation — if any fails, refuse
       **`ExpiredLabel`** (`ML-4`); otherwise refuse `MissingVerificationTarget` (unknown/unmatched
       `token_id`).
1. **Direct observation-ID resolution (`token_id` absent):**
   - Allowed **only** when `grant.allow_direct_target == true` (copied into `VerifyJournalEntry`).
     When `allow_direct_target == false`, an absent `token_id` refuses `MissingVerificationTarget`.
   - When permitted, resolves each `obs_id` across current (`support + d.epistemic`) and retained
     (`calibrationRecord + d.epistemic`) observation records, verifying exact equality of
     `obs.predicate`, `obs.tuple`, `obs.principal == target.source_principal`, and `obs.version` (if
     `v` is supplied). Missing record or tuple/source mismatch refuses `MissingVerificationTarget`.
     Any stale `calibration_epoch` (including `*grant.valid_calibration_epoch` mismatch),
     `model_epoch`, `feature_schema`, failed `m8` rebase, or age past `policy.feedback_horizon`
     refuses **`ExpiredLabel`** (`ML-4`).

### 2.5 Label semantics, competing values and `predecessor` revisions (`ML-1`, `ML-2`, `I5-1b`)

- **`confirm` (`action == "confirm"`):**
  - Labels every referenced agreeing observation in `payload.t` positive (`y = 1`, weight `q`).
  - **Exhaustive functional alternative selection (`I5-1b`, `ML-2`):** If and only if
    `policy.alternative_set == "functional_exhaustive"` (`I4-D2` §2.2), `confirm` scans other
    sources' **current** (`status == "current"`) observations on the same
    `(predicate, canonical_key)` not in `payload.t` whose non-key value differs from
    `canonical_value`, selecting **only** those satisfying:
    1. **Contemporaneous alignment:**
       `|t_competing - t_target| <= policy.alignment + u_competing + u_target` (using mapped
       acquisition times via `rtClockRebase` for `actor_mapped`; if `rtClockRebase` fails on a
       competing observation, skip it rather than aborting `payload.t`), and
    1. **Full `I4-D2` §8.1 + §5.2 eligibility:** `rtHealth != FAULTED`, `verdict == "ACCEPTED"`,
       `obs.frozen == false`, matching `calibration_epoch` / `model_epoch` / `feature_schema` (and
       `*grant.valid_calibration_epoch` if set), and within
       `policy.feedback_horizon + mapping_uncertainty`.
  - **Competing-gate rules (`ML-2`):**
    - If any qualifying competing observation **already holds `y == 1`** in its
      `CalibrationRecord.ledger`, refuse **`VerificationConflict`** atomically (two distinct values
      cannot both hold `y == 1` under `functional_exhaustive`).
    - If a qualifying competing observation **already holds `y == 0`**, **skip** it (no duplicate
      entry, no conflict).
    - If a qualifying competing source's `CalibrationRecord` is at `epistemic_ledger_cap` or the
      actor is at `epistemic_ledger_global_cap`, **skip** that competing negative label rather than
      aborting `payload.t`.
    - Otherwise label each qualifying distinct-value observation negative (`y = 0`, weight `q`,
      sharing the same `VerificationVersion` and deterministic `effective_id || "#alt:" || obs_id`)
      inside the same atomic turn.
  - When `alternative_set == "open"` (default), `confirm` labels **only** `payload.t` and touches no
    competing values.
- **`refute` (`action == "refute"`):**
  - Labels **only** `payload.t` negative (`y = 0`, weight `q`). Never rewards an untested or
    competing alternative, regardless of `alternative_set`.
- **Derived-label retraction / update on `predecessor` correction (`ML-1`):**
  - Whenever a target in `payload.t` supplies `predecessor`, Step W3 first applies the replacement
    on that primary target via `ledgerApply` (`predecessor` matched, spliced in-place preserving
    `ordinal`), and then scans current-epoch `CalibrationRecord.ledger` lists across all profiles
    for the same `(predicate, domain, calibration_epoch, model_epoch, feature_schema)` for any
    derived-negative entry whose `effective_id` begins with `predecessor || "#alt:"`:
    - **If corrected to `refute`:** **excise** every matching `predecessor || "#alt:"` entry from
      its `CalibrationRecord.ledger` list, decrement `record.label_count` and
      `EpistemicLedgerCounter.entries` by `1`, subtract its cell count from `record.ledger_cells`,
      recompute that `CalibrationRecord`'s `alpha`/`beta` from `(prior_alpha, prior_beta)` over the
      remaining ascending `ordinal`s, and include it in the turn's `rtBumpStateVersion()`.
    - **If revised as `confirm` (e.g. corrected weight `q`):** update every matching
      `predecessor || "#alt:"` entry in place via `ledgerApply`'s replacement path with the revised
      `q` and `effective_id || "#alt:" || obs_id` (preserving its original `ordinal`), recomputing
      `alpha`/`beta` on each affected `CalibrationRecord` (exempt from entry caps per `ML-3`).
- **Immutability and retired observations (`I5-1b`, spec 2.1-29 / 6.3-21):** Neither `confirm` nor
  `refute` ever reaches back to whatever reading a mutable source *currently* asserts if the
  targeted `obs_id` was superseded or retired. A correction of a retired observation updates only
  its `LabelLedgerEntry` in place and never revives it over a newer sequence.

______________________________________________________________________

## 3. Intake journal, `P2-2` replay floor, decision order and `8.P5-2` audit (`I3-4b1`)

### 3.1 `P2-2` low-watermark replay floor per `(issuer, incarnation)` (`ML-3`, `DIST-2`)

Verification sequences are scoped by `(audience, issuer, incarnation)` and tracked in arena state on
`$agent + d.epistemic` via `VerifyIssuerFloor` and `VerifyJournalEntry`:

- **Why a low-watermark, not a highest-seen floor (`P2-2`):** Under packet loss, an issuer with
  pending event `seq = 10` may also send `seq = 11`. If `11` arrives first and raises a highest-seen
  floor to `11`, the issuer's retransmit of `10` would falsely refuse `VerificationTooOld`. Instead,
  each signed verification carries `header.low_watermark`, the lowest sequence the issuer will still
  retransmit (`I3-3D` §3.2). Everything strictly below `stored_low_watermark` is terminal at the
  issuer.
- **Per-`(issuer, incarnation)` floor records (`ML-3`, `DIST-2`):**
  - `VerifyIssuerFloor` is keyed by **`(issuer, incarnation)`**, bounded per issuer by
    `epistemic_verify_floor_cap` (default `4`, actor-wide issuers bounded by
    `epistemic_verify_issuer_cap`, default `8`).
  - Each new `(issuer, incarnation)` floor initializes `low_watermark = 0`, `highest_seq = 0`,
    `live_entries = 0`, `last_commit_turn = turns` **only when its first intake turn commits** (an
    ungranted or refused message leaves zero arena cells).
  - Retaining incarnation `k`'s floor alongside `k + 1` ensures carried pre-checkpoint `inc = k`
    retransmissions after an issuer resume (`§4.3`) still pass floor checks and hit cached outcomes
    or commit once!
  - Old incarnation floors (`k < max_incarnation`) are eligible for GC once **both** (a) zero
    `VerifyJournalEntry` records remain for `(issuer, k)` and (b) either
    `turns - last_commit_turn >= epistemic_verify_pending_life_turns` or the issuer reaches
    `verify_floor_cap` (evicting the oldest settled incarnation floor).
  - For any message matching an existing floor `(issuer, incarnation)` with
    `header.sequence < floor.low_watermark`, intake refuses `VerificationTooOld` (`Terminal`) and
    mutates nothing.
  - Only upon **intake commit** does `(issuer, incarnation)` advance
    `low_watermark = max(low_watermark, header.low_watermark)`,
    `highest_seq = max(highest_seq, header.sequence)`, and `last_commit_turn = turns`.
- **Bounded sliding window and `VerificationWindowFull` (`P2-2`, `ML-6`):**
  - When `low_watermark` advances on an intake commit, any **`Settled`** `VerifyJournalEntry` for
    `(issuer, incarnation)` with `sequence < low_watermark` is pruned from `VerifyJournal` (leaving
    its `VerificationVersion` eligible for lazy GC per §5.1 once unreferenced). **`Pending`**
    entries are never pruned before settling, even if an issuer advances past them.
  - Exact `VerifyJournalEntry` cell cost `entryCells`: `44` base scalar/grant/trust cells +
    `targets.size() * 11` + `tuple_cells` + `scopes.size() * 2` (`64` cells for 1 target, `2`-coord
    tuple, `1` scope, up to `~280` cells at `16` targets).
  - For a **new** `(issuer, incarnation, sequence)` (not already in `VerifyJournal`), intake checks:
    1. Per-`(issuer, incarnation)` window span:
       `(new_high - new_low_watermark + 1) <= epistemic_verify_window` (default `16`), and
       per-`(issuer, incarnation)` live entries `< epistemic_verify_window`;
    1. Actor-wide journal cap: `live_verify_journal_entries < epistemic_verify_journal_cap` (default
       `16`);
    1. Host `admitCells(state, false, entryCells + processingReserve)` where
       `processingReserve = 14 + 29 * targets.size() + 12` (`VerifyQueueEntry`).
  - If any bound fails, intake refuses **`VerificationWindowFull`** (`OutcomeClass::Retryable`,
    class `(a)`), **evicting nothing and mutating zero cells**.

### 3.2 Exact ordered intake decision pipeline (`I3-4b1`, `ML-3`, `DIST-1`, `DIST-2`, `DIST-5`)

Every incoming verification payload — whether delivered through `EpistemicAdapter::ingest` or mesh
`ActorSend` (`$epistemic_verify`, `SignedKind::Verification`) — executes these exact steps in strict
order:

| Order | Check                                                                                                                                     | Refusal / Outcome (Class)                                                                                                            | Arena mutation? |
| ----- | ----------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------ | --------------- |
| 1     | Per-`TransportPeer` token bucket (`SignedVerifier::admit`)                                                                                | `IngressBackpressure` (`Retryable`)                                                                                                  | No              |
| 2     | Size, bencode decode, closed keys, canonical body, `e <= 64 B`, `low_watermark <= seq`                                                    | `OversizeMessage`, `MalformedMessage`, `NonCanonicalMessage`, `UnsupportedKind`, `DuplicateTarget` (`Terminal`)                      | No              |
| 3     | Signer key canonical/non-small-order, `issuer == sha256hex(k)`, audience                                                                  | `InvalidSignerKey`, `IssuerKeyMismatch`, `AudienceMismatch`, `AudienceUnavailable` (`Retryable`)                                     | No              |
| 4     | S-10 host replay shield (`checkUnseen`, §1.2): `< min_incarnation`, `< low_watermark`, or `Settled` reply cooldown                        | `StaleIncarnation`, `VerificationTooOld` (`Terminal`), or `IngressBackpressure` (`Retryable`)                                        | No              |
| 5     | Authenticate issuer (`SignedVerifier` via active grant OR persisted `VerifyJournalEntry.issuer_trust`, §3.2a): revocations, Ed25519, cert | `RevocationUnavailable` (`Retryable`), `BadSignature`, `DelegationInvalid`, `DelegationExpired`, `KeyRevoked`, `ClockUnsynchronised` | No              |
| 6     | Policy hash match (`payload.policy == predicate.policyHash`)                                                                              | `PolicyMismatch` (`NeedsHostAction`)                                                                                                 | No              |
| 7     | `VerifyJournal` lookup by `(issuer, incarnation, sequence)` **(precedes `StaleIncarnation` & `ExpiredLabel`, `ML-3`/`6.3-23`)**           | Digest mismatch -> `DuplicateVerificationPayload` (`Terminal`); `Settled` -> **return cached outcome**; `Pending` -> `Pending` ack   | No              |
| 8     | Arena `VerifyIssuerFloor` for `(issuer, incarnation)`: `< floor.low_watermark`, or absent & `inc < min_retained_incarnation`              | `VerificationTooOld`, `StaleIncarnation` (`Terminal`)                                                                                | No              |
| 9     | Host authorization: `EpistemicVerifyGrant`, `F14` self-cert (incl. master), grant quota                                                   | `UnknownGrant`, `UnauthorizedVerification`, `SelfCertification`, `ExcessiveWeight` (`NeedsHostAction`/`Terminal`)                    | No              |
| 10    | Admission gate & fresh timeliness (`header.expires` if set, path lateness)                                                                | `AdmissionClosed` (`Retryable`), `MessageExpired`, `LateDelivery` (`Terminal`)                                                       | No              |
| 11    | Window capacity (`epistemic_verify_window`, `verify_journal_cap`, `verify_issuer_cap`, `verify_floor_cap`, `admitCells`)                  | `VerificationWindowFull` (`Retryable`, evicts nothing)                                                                               | No              |
| 12    | Atomic intake turn (`verifyIntakeEntry`): write floor + `VerifyJournalEntry(Pending)` + `VerifyQueueEntry`, copy grant & trust            | Commits `Pending` receipt; updates host S-10 mirror; failure rolls back mark                                                         | **Yes**         |

**`SignerTrust` persistence for expired/post-resume cached retries (`DIST-1`):** At Step 5, the
adapter resolves `SignerTrust` from an active `EpistemicVerifyGrant` for `(audience, issuer)` if one
exists; if no active grant exists (e.g. grant expired or post-resume on another host prior to
re-granting), it looks up `VerifyJournalEntry` for `(issuer, incarnation, sequence)` and uses its
persisted `(issuer_trust, trust_master)` to run `DurableRevocationRegistry`, Ed25519 signature, and
`verifyDelegation` checks! If neither an active grant nor a matching journal entry exists, Step 5
defers missing trust to Step 9 (`UnknownGrant`, zero cells written) without leaking trust-mode state
to unauthenticated bytes (or checks pinned signature first if no certificate `c`, and refuses
`UnknownGrant` at Step 9 when neither grant nor journal entry exists).

**Self-contained journal snapshot (`remaining-plan.md:1125-1128`):** Step 12 copies `issuer_trust`,
`trust_master`, `grant_id`, `grant_max_weight`, `grant_allowed_scopes`, `allow_direct_target`,
`valid_calibration_epoch`, `received_wall`, `targets`, `tuple`, `weight`, `evidence_ref`, and
`evidence_scope` into `VerifyJournalEntry` on `$agent + d.epistemic`. Processing reads **only**
arena state.

### 3.3 Keying by stable agent identity

`VerifyJournalEntry`, `VerifyPendingRecord`, `VerifyActorIdentity`, and `VerificationOutcome` never
key by `ActorPid` (which changes on every `resume`, `mesh_actor.cpp:330`). Instead:

- **`VerifyActorIdentity`** on `$agent + d.epistemic` (`5` cells, `Fate::Carried`) records
  `{ name: Str, lineage_id: Str }` (`lineage_id` = `EpistemicAudience.token`, reusing `I3-3a2`'s
  CSPRNG mint at `runtime_abi.hpp:679-681` with identical `D2` cross-resume sharing semantics).
- Every `VerificationOutcome` reply includes `target_name`, `target_audience`, `issuer`,
  `incarnation`, `sequence`, `payload_digest`, `outcome_kind`, `outcome_code`, and `settled_version`
  and is accepted by an issuer only on exact match of `target_name`, `target_audience`, `issuer`,
  `incarnation`, `sequence`, and `payload_digest`.

### 3.4 Mesh receipt semantics audit (`8.P5-2`), executor seams (`DIST-3`, `DIST-11`) and audit sink

**Audit of existing mesh receipt semantics (`8.P5-2`):**

1. **`MeshActorRuntime::receive` (`apps/common/xanadu/vortex/mesh_actor.cpp:630-636`):** Emits
   `MessageType::ActorAck` immediately after `enqueue(*actor, message)` succeeds. `ActorAck`
   confirms **transport mailbox enqueue only**, never application intake or label commit.
1. **`AgentExecutor::execute` and `handleSend` (`agent_executor.cpp:1148-1161, 1393-1408`):** For
   ordinary user events, `handleSend` calls `runTurn(...)` and unconditionally returns
   `std::string{}` (ignoring `!outcome.committed`), and `pumpUntilIdle` (`:3413-3421`) calls
   `dropHostEvents(*state)` if `runtime_.wake` fails.

**Contract & executor seams (`I3-4b1`, `DIST-3`, `DIST-11`):**

1. **Ordinary dispatch unchanged (`8.P5-2`):** `MeshActorRuntime::receive` (`ActorAck`),
   `handleSend` for `kKindEvent`/`kKindTell`/`kKindAsk`/`kKindAchieve`, and `dropHostEvents` for
   non-verification host events keep their exact existing behavior (pinned by regression test in
   `I3-4b1`).
1. **Verification ingress & `handleSend` seam (`DIST-3`, `DIST-11`):**
   - `EpistemicAdapter` / `SignedVerifier` (`admit`, decode, crypto) wraps external verification
     intake before posting to `AgentExecutor` (`pendingVerifications`).
   - Verification messages arriving over mesh `ActorSend` (`envelope.type == "$epistemic_verify"`)
     use a **fresh mesh `requestId`** on every retransmission (so `MeshActorRuntime`'s `remembered`
     set never drops retries without invoking `handleSend`) and are routed in `handleSend` **before
     the `state.floors` check (`agent_executor.cpp:1308-1322`, `DIST-11`)** directly into the
     program-independent `deliverVerificationIntake(state, bytes, peer)` path (invoking the injected
     `SignedVerifier` seam, never user `dispatchEntry`), so `P2-2` (`issuer`, `incarnation`,
     `sequence`, `low_watermark`) governs ordering and upgrades with a queued verification never
     dispatch to user code.
1. **Executor lifecycle integration for `pendingVerifications` (`DIST-3`):**
   - `pumpUntilIdle` drains `pendingVerifications` alongside `posts_` / `hostEvents`.
   - `checkpoint()` refuses `CheckpointRefusal::HostDeliveryPending` while `pendingVerifications` is
     non-empty for `pid` (`agent_executor.cpp:5698`).
   - `quiescenceLocked` adds `pendingVerify` count so upgrade refuses
     `NotQuiescent{pendingVerify, N}` (`:5947`).
   - `orderlyStop` and `upkeepLeases` (`:3330`) drain `pendingVerifications` for the stopping actor
     and emit terminal `Refused` outcomes (`ActorStopped` / `LeaseExpired`).
1. **W4 `VerificationOutcome` push transport (`SendsIncomplete`-free, `DIST-3`):** W4 **never**
   queues replies through `sendEnvelope` / `d.outbox` / `outstanding_` (which would block
   `checkpoint()` with `CheckpointRefusal::SendsIncomplete`, `:5714`). Upon W4 commit, the executor
   dispatches `VerificationOutcome` via (a) `VerifyOutcomeSink` (host callback, no mutex held) for
   host/CLI callers, and (b) an unacknowledged fire-and-forget `ActorSend` (`kKindEvent`,
   `"$epistemic_verify_outcome"`, bypassing `outstanding_` and `d.outbox`) for actor issuers, while
   keeping the authoritative outcome cached in `VerifyJournalEntry` for idempotent retransmission.

**Verification Audit Sink (`VerifyAudit` / `VerifyAuditSink`) & `VerificationVersion` GC (`ML-6`):**

- `VerifyAuditSink` mirrors `HealthAuditSink` (`health_grants.hpp:179-196`, `R3-10`): called after
  commit with no executor mutex held, commit-ordered per actor, throw counts in `stat()`, null sink
  warns once. Fields: `instance`, `target_name`, `target_audience`, `issuer`, `incarnation`,
  `sequence`, `action`, `grant_id`, `evidence_ref`, `evidence_scope`, `outcome_code`,
  `labels_applied`, `wall_time`, `steady_time`.
- **Arena `VerificationVersion` (`14` cells) & lazy GC (`ML-6`):** Every settled adjudication mints
  one `VerificationVersion` on `agent + d.epistemic` (capped by `epistemic_verify_version_cap`,
  default `256`). Any `VerificationVersion` whose `VerifyJournalEntry` has been pruned
  (`< low_watermark`) **and** whose `evidence_ref` / `d.clone` target is unreferenced by every
  active `LabelLedgerEntry` across all `CalibrationRecord`s is lazily excised on `P2-4` `Reset`, on
  `LabelLedgerEntry` replacement, and whenever live versions approach
  `epistemic_verify_version_cap`.

______________________________________________________________________

## 4. Issuer pending records, retransmit backoff and resume incarnation (`I3-4b2`)

### 4.1 Two issuers and compact `VerifyPendingRecord` (`DIST-4`)

`V-D` supports two verification issuers sharing the same protocol and outcome validation:

1. **Host issuer (`EpistemicAdapter` / `vagent run` CLI in `W2`):** submits signed verifications
   into `AgentExecutor`, tracks pending records in host memory (or CLI durable state), and drives
   retransmission via `AgentExecutor::tick()`.
1. **Actor issuer (`VerifyIssuerState` + `VerifyPendingRecord` on `$agent + d.epistemic`):** holds
   durable `VerifyPendingRecord` entries on `agent + d.epistemic` (`Fate::Carried`, capped at
   `epistemic_verify_pending_cap = 8`). To stay well inside the `32 KiB` `MeshActorRuntime::upgrade`
   scratch limit (`DIST-4`), `VerifyPendingRecord` stores **only compact fields (`~42` cells)** —
   `target_name`, `target_audience`, `issuer`, `incarnation`, `sequence`, `sent`, `epoch`, `basis`,
   `clock_uncertainty`, `expires?`, `low_watermark`, `predicate`, `policy`, `action`, `tuple`,
   `targets`, `q`, `evidence_ref` (`<= 64 B`), `evidence_scope`, `token_id?`, `payload_digest`,
   `signature` (`64 B`), `created_turn`, `expires_turn`, `attempts`, `next_retransmit_turn`,
   `last_refusal` — **never** a `4 KiB` raw `envelope_bytes` blob! On retransmission, the adapter
   reconstructs the canonical `SignedBody` and attaches the stored `signature` (plus host
   certificate when delegated), guaranteeing byte-identical retransmission with minimal arena/text
   footprint.

### 4.2 Turn-based retransmit backoff, idle timer wake (`DIST-10`) and `low_watermark`

Retransmission and expiry use **committed actor turns** (`EpistemicTurnCounter.turns`), driven even
when an actor is otherwise idle (`DIST-10`):

- **Active retransmit window vs pending lifetime (`DIST-10`):** On creation at `t0 = turns`,
  `expires_turn = t0 + verify_pending_life_turns` (`128`), `attempts = 0`,
  `next_retransmit_turn = t0 + verify_retransmit_base_turns` (`2`). Active retransmissions run
  during `[0, verify_retransmit_bound_turns]` (`[0, 64]` turns); after
  `turns - t0 >= verify_retransmit_bound_turns` (`64`), retransmits stop while `VerifyPendingRecord`
  remains alive awaiting late replies until `turns > expires_turn` (`128`), at which point it is
  marked given up (`ExpiredPendingVerification`), surfaced to the operator audit sink, removed, and
  `low_watermark` advances.
- **Exponential backoff:** While `turns - t0 < verify_retransmit_bound_turns`, each due wake
  retransmits the byte-identical signed envelope, increments `attempts`, and sets
  `next_retransmit_turn = turns + min(verify_retransmit_max_delay_turns,`
  `verify_retransmit_base_turns * (1 << min(attempts, 6)))` (`2, 4, 8, 16, 16, ...` turns).
- **Idle actor wake (`DIST-10`):** `AgentExecutor::earliestDeadline()` and `AgentExecutor::tick()`
  include a steady-clock fallback poll (`vagent.epistemic.verify_idle_tick_ms`, default `250 ms`)
  whenever any live actor has pending `VerifyPendingRecord` or `VerifyQueueEntry` items, ensuring
  retransmit/retry timers make progress even with zero external message traffic.
- **Load-time invariant (`I4-D2` §2.3):** `EpistemicLimits::validate()` enforces
  `token_retention_turns >= verify_pending_life_turns + verify_retransmit_bound_turns`
  (`256 >= 128 + 64 = 192`).
- **Outcome handling at issuer:**
  - **`Applied` or terminal `Refused:<Code>` (excluding `VerificationWindowFull` and
    `VerificationTooOld`):** verified on exact
    `(target_name, target_audience, issuer, incarnation, sequence, payload_digest)` match; remove
    `VerifyPendingRecord` and update `low_watermark`.
  - **`VerificationWindowFull` (`Retryable`):** keep `VerifyPendingRecord` and retry on the exact
    same backoff schedule; do **not** advance `low_watermark`.
  - **`VerificationTooOld` (`Terminal`):** do **not** retry; emit operator audit warning, remove
    `VerifyPendingRecord`, and update `low_watermark`.
  - **Mismatched actor/event/payload in `VerificationOutcome`:** ignore and log diagnostic.
- **`low_watermark` invariant:** `issuer_low_watermark` equals `min(pending.sequence)` across all
  live `VerifyPendingRecord`s for `issuer_incarnation`, or `next_sequence` when none are pending.

### 4.3 Monotonic issuer incarnation on checkpoint resume (`D2`, `A3`, `DIST-6`)

- **Actor issuer (`epistemic_translate_verify.cpp`, `DIST-6`):** On `Disposition::Resume`, the
  translator sets `VerifyIssuerState.issuer_incarnation = max(saved_incarnation + 1,`
  `host_monotonic_epoch)` (where `host_monotonic_epoch` tracks the executor's persisted/observed
  high-water incarnation + `1`), resets `next_sequence = 0` and `low_watermark = 0` for the new
  incarnation, and carries any pre-checkpoint `VerifyPendingRecord`s under their original
  `(incarnation, sequence)`. Thus even repeated resumes from the *same* checkpoint $C_1$ never reuse
  `(k + 1, 0)`. On `Disposition::Upgrade`, `VerifyIssuerState` is `Carried` unchanged.
- **Host issuer:** On executor restart, the host issuer draws a strictly higher `incarnation`
  persisted beside its signing key (monotonic counter / `CLOCK_REALTIME` ns above prior high-water).

______________________________________________________________________

## 5. Processing turn, `ledgerApply` write set and fault models (`P2-3`, `D2`, `I3-4c`, `I5-1b`)

### 5.1 Atomic processing turn write set (`verifyProcessEntry`)

After intake commits `VerifyJournalEntry(Pending)` and enqueues `VerifyQueueEntry`, the executor
schedules `verifyProcessEntry` (prioritized behind health control items and ahead of ordinary queued
observations, bounded per wake by `epistemic_verify_per_wake = 4`):

1. **Host `admitCells` pre-check (`ARCH-4`, `ML-6`):** Before dispatching `verifyProcessEntry`, the
   host calls `admitCells(state, false, worstCaseDelta)` (using `I4-D2` §5.2's extended
   `admitCells(state, exempt, netDelta)`). `max_competing` is `0` when
   `policy.alternative_set == "open"`, and equals the count of qualifying competing observations on
   `(predicate, canonical_key)` when `"functional_exhaustive"`.
   - For append targets: `worstCaseDelta = 14 + 29 * (new_targets + max_competing)`.
   - For `predecessor` replacements (all targets replacing): `worstCaseDelta = 14 + new_targets`.
   - **Settlement-only fallback (`ML-6`):** If `admitCells(state, false, worstCaseDelta)` fails,
     `verifyProcessEntry` still runs with `admitCells(state, false, 14 + new_targets)` (or `0` for
     terminal refusals W1 / `ExpiredLabel` / `VerificationConflict`) so a full ledger can always
     settle `VerifyJournalEntry(Pending -> Settled)` with `EpistemicBudget` rather than deadlocking!
1. **Statement-by-statement atomic write set inside one VM mark:**
   - **Step W1 — Target & domain checks (`ML-4`):** Resolve `token_id` / `targets` (§2.4) and verify
     `F14` self-certification (`ML-5`). If token expired past `expires_turn` -> terminal
     `ExpiredVerificationTarget`; if missing/mismatch -> terminal `MissingVerificationTarget`; if
     epoch/`valid_calibration_epoch`/`m8` rebase/`feedback_horizon` fails -> terminal
     `ExpiredLabel`; if `F14` fails -> terminal `SelfCertification`. All W1 rejections jump directly
     to W4 without touching `record.ledger`.
   - **Step W2 — `VerificationVersion` creation:** Mint one immutable `14`-cell
     `VerificationVersion` record (`evidence_ref`, `issuer`, `incarnation`, `sequence`, `action`,
     `wall`, `grant_id`) on `agent + d.epistemic`.
   - **Step W3 — `ledgerApply` (`I5-1a`, `I5-1b`, `ML-1`, `ML-2`):** Inside an inner sub-mark:
     1. Apply `ledgerApply` to every target in `payload.t` (checking `obs.frozen`, epoch/`m8`
        rebase/`feedback_horizon`, `VerificationConflict`, `epistemic_ledger_cap` /
        `epistemic_ledger_global_cap` on appends only, splicing `Clone` link to
        `VerificationVersion`, recomputing `alpha`/`beta`).
     1. If any `payload.t` target names `predecessor`, execute the §2.5 derived-label retraction /
        update pass (`ML-1`) on matching `predecessor || "#alt:"` entries across current-epoch
        `CalibrationRecord.ledger`s.
     1. If `action == "confirm"` and `policy.alternative_set == "functional_exhaustive"`, apply §2.5
        competing-observation rules (`ML-2`: `VerificationConflict` if competitor holds `y == 1`,
        skip if `y == 0` or at cap, else label `y = 0`).
     1. If any primary `ledgerApply` or `ML-2` check refuses (`VerificationConflict`,
        `ExpiredLabel`, `FrozenObservation`, `SelfCertification`, or permanent `EpistemicBudget` at
        `ledger_cap` / `ledger_global_cap`): roll back the W2–W3 sub-mark atomically, record the
        terminal typed rejection code in W4, and commit W4–W5 (never `RecordedNotApplied`, never
        half-applied across targets).
   - **Step W4 — Journal settlement & cached `VerificationOutcome` (`DIST-3`):** Transition
     `VerifyJournalEntry.state` from `"pending"` to `"settled"`, unlink `VerifyQueueEntry`, store
     `outcome_code` (`"Applied"` or `"Refused:<Code>"`) and `outcome_class`, and stage the
     `VerificationOutcome` in `VerifyJournalEntry`'s cached fields (never in `d.outbox`), pushing it
     after commit via `VerifyOutcomeSink` / fire-and-forget `$epistemic_verify_outcome`.
   - **Step W5 — Settle queue & state-version bump:** Enqueue any belief-change notification events
     onto `$agent + d.pending` (settled after commit by `settleQueued` with `SettleReport`) and call
     `rtBumpStateVersion()` once (`I4-D2` §4.2 row 9).

**Starvation & retry rule:** If the turn fails at VM level (`TurnExhausted`, `ArenaExhausted`, or
host `admitCells` refusal before W1), the enclosing mark rolls back W1–W5 (`VerifyJournalEntry`
stays `"pending"`). The executor increments `attempt_count` up to `epistemic_verify_retry_max` (`8`)
and schedules `next_retry_turn`; at `attempt_count >= epistemic_verify_retry_max`, a minimal
settlement turn records terminal `TurnExhausted` / `EpistemicBudget` without inventing any label.

**Post-resume / post-upgrade trigger (`I3-4c`):** Because `pumpUntilIdle` skips `needsFirstTurn_`
when `initialized(*state)` is true (`agent_executor.cpp:3391`), `scanVerifyQueue(state)` runs at the
**tail of `upgrade`** and on the **first wake after `resume`**, re-arming retry timers from
`VerifyJournalEntry.attempt_count` and `next_retry_turn`. If an upgrade opened a new
`calibration_epoch`, pending entries for the prior epoch settle cleanly to `ExpiredLabel`.

### 5.2 `D2` double-resume refusal (`DIST-6`) and `P2-3` two crash fault models

**`D2` Double-Resume Refusal (`I3-4c`, `DIST-6`):** `AgentExecutor::resumeRefusal` extracts the
checkpoint's `EpistemicAudience.token` via `audienceOf(view, received.root, ...)` and checks all
live actors in `states_`. If **either** (a) any live actor has
`state.resumedContentHash == checkpoint.contentHash` **or** (b) any other live non-predecessor actor
already holds the same `EpistemicAudience.token`, `resume` refuses **before `runtime_.resume`** via
`TransferRefusal` (`TransferCode::DuplicateLiveResume`, `TransferRoute::Resume`,
`ActorError::Refused`, `detail.subject = checkpoint.name`, `detail.saved = checkpoint.contentHash`).
Cross-host fork prevention remains an explicit operator precondition (`F1` / `F2`).

**`P2-3` Fault Model 1 (in-turn abort):** `EpistemicVerifyFaultPoint` injects an abort at each
statement boundary (`BeforeW2_Version`, `BeforeW3_Ledger`, `BeforeW4_Journal`, `BeforeW5_Bump`,
`AfterW5_BeforeCommit`). W1–W5 share one enclosing mark, so every boundary rolls back atomically:
`VerifyJournalEntry` stays `Pending`, zero `VerificationVersion` / `LabelLedgerEntry` writes
persist, `alpha`/`beta` and `EpistemicStateVersion` stay unchanged, and no `VerificationOutcome`
emits.

**`P2-3` Fault Model 2 & Upgrade Matrix (`I3-4c`, `D2` option (c)):**

| Lifecycle / Crash Point                              | Actor State after Restart / Resume                          | Issuer Pending State                        | Next Retransmit / Recovery Result                                                            | Upgrade at This Point                                   |
| ---------------------------------------------------- | ----------------------------------------------------------- | ------------------------------------------- | -------------------------------------------------------------------------------------------- | ------------------------------------------------------- |
| **F1:** In-turn abort at W2/W3/W4/W5 boundary        | `VerifyJournalEntry` stays `Pending`; no label/version      | `VerifyPendingRecord` intact                | Bounded retry runs W1–W5 cleanly; commits once                                               | `NotQuiescent{turnInFlight, 1}`                         |
| **C1:** Crash before intake commits (mailbox/post)   | No floor, no journal entry, no label                        | `VerifyPendingRecord` intact                | Retransmit commits fresh intake and processes once                                           | `NotQuiescent{mailbox\|pendingVerify\|posts, N}`        |
| **C2:** Checkpoint after intake, before processing   | `VerifyJournalEntry(Pending)` + `VerifyIssuerFloor` carried | `VerifyPendingRecord` intact                | `scanVerifyQueue` on resume finishes processing; retransmit gets cached outcome              | **State carried** (`VerifyJournalEntry(Pending)`)       |
| **C3:** Checkpoint after processing, reply lost      | `VerifyJournalEntry(Settled)` + label + version carried     | `VerifyPendingRecord` intact                | Retransmit hits Step 7 cache; re-emits `VerificationOutcome` without retraining              | **State carried** (`VerifyJournalEntry(Settled)`)       |
| **C4:** Reply received & issuer dropped pending rec  | `VerifyJournalEntry(Settled)` until `low_watermark` rises   | Removed; `low_watermark` up                 | No retransmit; next message prunes `< low_watermark` settled entries                         | **State carried** (or pruned cleanly)                   |
| **C5:** Rollback to older checkpoint $C_1$ (`D2`(c)) | Journal, cached outcome & label since $C_1$ lost together   | Dropped if acked post-$C_1$                 | Self-consistent pre-$C_1$ state; if issuer still pending, re-applies; else lost (`D2` limit) | N/A (live double-resume refused `DuplicateLiveResume`)  |
| **C6:** Issuer restarts from older checkpoint (`D2`) | Receiver retains `VerifyJournalEntry` & floor `k` + `k+1`   | Resumed issuer bumps `max(k+1, host_epoch)` | Pre-$C_1$ pending retransmits under `k`; new events use `(k', 0)` (no collision)             | **State carried** (`VerifyIssuerState` kept on upgrade) |

*(While an external `ActorSend` or host item sits in `mailbox` or `pendingVerifications`, upgrade
refuses `NotQuiescent{mailbox|pendingVerify}`. Because cached `VerificationOutcome` lives inside
`VerifyJournalEntry` rather than `d.outbox`, quiescent points C2–C4 carry all state cleanly.)*

______________________________________________________________________

## 6. Refusals, cell budget census fit, translator table, fuzzer and acceptance tests

### 6.1 Complete `V-D` refusal vocabulary

| Code                           | Channel / Layer                 | Slice    | Class (`OutcomeClass`) / Meaning                                                            |
| ------------------------------ | ------------------------------- | -------- | ------------------------------------------------------------------------------------------- |
| `DuplicateLiveResume`          | `TransferRefusal` (`T1` §2)     | `I3-4c`  | Live actor shares `contentHash` or `EpistemicAudience.token` in one executor (`D2`).        |
| `InvalidVerifyGrant`           | Host `grantVerify` return       | `I3-4a`  | Bad grant ID, empty predicates/scopes, bad `max_weight`, or bad lifetime.                   |
| `UnauthorizedVerification`     | Adapter step 9 / Vortex turn    | `I3-4a`  | Missing/expired/scope-mismatched grant, or `confirm`/`refute` outside verify handler.       |
| `ExcessiveWeight`              | Checker / Adapter / Turn        | `I3-4a`  | Weight `q` non-finite, `<= 0`, `> 1.0`, `> grant.max_weight`, or `> payload.q`.             |
| `DuplicateTarget`              | Wire decode (step 2)            | `I3-4a`  | Repeated `obs_id` within one `VerificationPayload.targets` list (`Terminal`).               |
| `VerificationTooOld`           | S-10 step 4 / Floor step 8      | `I3-4b1` | `header.sequence < stored_low_watermark` for `(issuer, incarnation)` (`Terminal`, `P2-2`).  |
| `DuplicateVerificationPayload` | Journal lookup (step 7)         | `I3-4b1` | Same `(issuer, incarnation, sequence)` with different `payload_digest` (`Terminal`).        |
| `VerificationWindowFull`       | Window / `admitCells` (step 11) | `I3-4b1` | Per-issuer window, journal/issuer/floor cap, or `admitCells` full (`Retryable`).            |
| `MissingVerificationTarget`    | Target resolution (W1)          | `I3-4a`  | Unknown `obs_id`/`token_id`, version mismatch, or key/value tuple mismatch (`Terminal`).    |
| `ExpiredVerificationTarget`    | Target resolution (W1)          | `I3-4a`  | Commit-point token expired (`EpistemicTurnCounter.turns > token.expires_turn`, `Terminal`). |

All existing `I3-3D` codes (`OversizeMessage`, `MalformedMessage`, `NonCanonicalMessage`,
`BadSignature`, `RevocationUnavailable`, `KeyRevoked`, `AudienceMismatch`, `AudienceUnavailable`,
`PolicyMismatch`, `StaleIncarnation`, `SelfCertification`, `MessageExpired`, `LateDelivery`,
`AdmissionClosed`, `IngressBackpressure`) and `I4-D2` codes (`VerificationConflict`, `ExpiredLabel`,
`FrozenObservation`, `EpistemicBudget`) retain their exact definitions.

### 6.2 Settings (`epistemic_limits.hpp`, `system_docs.*`) and cell budget census fit

New settings (defaults validated in `EpistemicLimits::validate()`):

| Setting (`vagent.epistemic.…`)      | Default    | Range / Constraint                              | Slice    |
| ----------------------------------- | ---------- | ----------------------------------------------- | -------- |
| `verify_window`                     | `16`       | Int in `[1, 128]`, `<= verify_journal_cap`      | `I3-4b1` |
| `verify_journal_cap`                | `16`       | Int in `[verify_window, 512]`                   | `I3-4b1` |
| `verify_issuer_cap`                 | `8`        | Int in `[1, 64]`                                | `I3-4b1` |
| `verify_floor_cap`                  | `4`        | Int in `[1, 16]` per issuer                     | `I3-4b1` |
| `verify_pending_cap`                | `8`        | Int in `[1, 256]`                               | `I3-4b2` |
| `verify_pending_per_grant`          | `4`        | Int in `[1, verify_journal_cap]`                | `I3-4a`  |
| `verify_version_cap`                | `256`      | Int in `[ledger_global_cap, 4096]`              | `I3-4c`  |
| `verify_max_targets`                | `16`       | Int in `[1, 64]`                                | `I3-4a`  |
| `verify_retry_max`                  | `8`        | Int in `[1, 64]`                                | `I3-4c`  |
| `verify_retransmit_base_turns`      | `2`        | Int in `[1, 64]`                                | `I3-4b2` |
| `verify_retransmit_max_delay_turns` | `16`       | Int in `[verify_retransmit_base_turns, 1024]`   | `I3-4b2` |
| `verify_per_wake`                   | `4`        | Int in `[1, 64]`                                | `I3-4c`  |
| `verify_grant_max_lifetime_ms`      | `86400000` | Int in `[1000, 604800000]` (24 h default)       | `I3-4a`  |
| `verify_reply_cooldown_ms`          | `100`      | Int in `[0, 60000]` (S-10 settled reply shield) | `I3-4b1` |
| `verify_idle_tick_ms`               | `250`      | Int in `[10, 60000]` (idle retransmit/retry)    | `I3-4b2` |

**Cell budget census under `vagent.epistemic.cells = 24,576` (`I4-D2` §9.2 reconciliation):**

| Component                                                    | Cells        | Basis                                                                |
| ------------------------------------------------------------ | ------------ | -------------------------------------------------------------------- |
| `I4-D2` §9.2 fixed headers + lineage + policy + `32` tokens  | `1,145`      | `15` headers + `91` lineage + `79` policy/groups + `960` tokens      |
| `I4-D2` §9.2 global ledger reserve (`256` × `29` worst-case) | `7,424`      | `5,888` cells Beta-only at `23` cells/entry                          |
| `VerifyActorIdentity` + `VerifyIssuerState`                  | `14`         | `5` (`name` + `lineage_id`) + `9` (actor-issuer seq/inc/wm)          |
| `VerifyIssuerFloor` (`8` issuers × `4` incarnations × `11`)  | `352`        | `5` fields × `2` + `1` root (`verify_issuer_cap * verify_floor_cap`) |
| `VerifyJournal` (`epistemic_verify_journal_cap = 16` × `64`) | `1,024`      | Flat copied grant, `issuer_trust`, payload & cached outcome (1-tgt)  |
| `VerifyQueue` (`16` × `12` cells)                            | `192`        | Direct `d.epistemic` record keyed by `(issuer, incarnation, seq)`    |
| `VerifyPending` (`epistemic_verify_pending_cap = 8` × `42`)  | `336`        | Compact fields + `64 B` signature (no `4 KiB` opaque blob)           |
| `VerificationVersion` (`256` × `14` cells)                   | `3,584`      | `14` cells/record (`I4-D2` §5.1) at `verify_version_cap = 256`       |
| **Total `I4-D2` + `V-D` fixed & saturated verification cap** | **`14,071`** | Leaves **`10,505`** cells for active sources                         |
| **`15` active sources at `4` records/source (`15 × 669`)**   | **`10,035`** | Leaves **`470`** cells headroom (`24,106 <= 24,576`)                 |

At simultaneous full saturation (`15` sources + `256` ledger entries + `256` versions + `32` tokens
\+ `16` journal + `32` floors + `8` pending), `AFullEpistemicBudgetStillCheckpoints` serializes
`~24,106 * 2 = ~48,212` epistemic value ops plus `~3,000` actor ops = `~51,212 < 65,536` (`> 21%`
headroom), and total distinct text bytes across all `Verification` records stay `~6.4 KiB <= 32 KiB`
(`MeshActorRuntime::upgrade` scratch cap, `DIST-4`).

### 6.3 Shape version (`2 -> 3`) and `Copier::run` / `OwnedStructure` table (`DIST-9`)

`I3-4a` adds no new arena rank (reusing `I4-D2` `shape_version = 2`). **`I3-4b1` bumps
`kEpistemicShapeVersion` from `2` to `3`** when introducing verification identity, floor, and
journal structures (with `VerifyPendingRecord` and `VerifyQueueEntry` registered at `since = 3` in
`epistemic_translate_verify.cpp`). Populated `shape = 2` checkpoints refuse via
`TransferCode::UnknownShapeVersion` (`saved = 2`, `current = 3`). Every new `kVerify*` constant
prefix is added to `FIELD_PREFIXES` in `tools/check-translator-coverage.py`.

**`Copier::run` edge & `d.clone` rules (`DIST-9`):** All seven structures below live directly on
`agent + d.epistemic` (`agentRecords` in Pass 0 / Pass 2) and cross-reference each other **by scalar
IDs** (`(issuer, incarnation, sequence)`, `evidence_ref`), **never** via `d.values` pointing to
another owned record. For `LabelLedgerEntry.evidence_link` and `VerifyJournalEntry.evidence_link`
(`d.clone` occurrences onto `VerificationVersion`), `Copier::run` executes an explicit **post-Pass-2
`d.clone` relink pass** (mirroring Pass 1's `profile.views` relink in
`epistemic_translate.cpp:749-755`) so `copyGraph` never double-copies cells and Pass 3's edge audit
(`:778-798`) never traps `TransferCode::StateInconsistent`.

| `id`                        | `dimension`   | `where`      | `resume`  | `upgrade` | Bit-equal doubles / translation rules                                                                    |
| --------------------------- | ------------- | ------------ | --------- | --------- | -------------------------------------------------------------------------------------------------------- |
| `agent.verify_identity`     | `d.epistemic` | `agent rank` | `Carried` | `Carried` | `since = 3`; `(name, lineage_id)` carried intact across resume and upgrade.                              |
| `agent.verify_floors`       | `d.epistemic` | `agent rank` | `Carried` | `Carried` | `since = 3`; per-`(issuer, incarnation)` floors carried; bounded by caps.                                |
| `agent.verify_journal`      | `d.epistemic` | `agent rank` | `Carried` | `Carried` | `since = 3`; `weight`, `grant_max_weight`, `wall` bit-equal; `issuer_trust` carried; `d.clone` relinked. |
| `agent.verify_versions`     | `d.epistemic` | `agent rank` | `Carried` | `Carried` | `since = 3`; `wall` bit-equal; post-Pass-2 `d.clone` head relinked.                                      |
| `agent.verify_queue`        | `d.epistemic` | `agent rank` | `Carried` | `Carried` | `since = 3`; scalar ID link to journal; `scanVerifyQueue` re-arms on transfer.                           |
| `agent.verify_issuer_state` | `d.epistemic` | `agent rank` | `Carried` | `Carried` | `since = 3`; `Resume` sets `inc = max(saved+1, host_epoch)`, `seq=0`, `wm=0`.                            |
| `agent.verify_pending`      | `d.epistemic` | `agent rank` | `Carried` | `Carried` | `since = 3`; compact scalar/sig fields carried; `q` bit-equal.                                           |

### 6.4 Fuzzer (`fuzz_epistemic_verification.cpp`) and slice acceptance tests

**Fuzzer (`tests/fuzz/fuzz_epistemic_verification.cpp`, `Makefile` `fuzz-target` + `fuzz:`):**
Fuzzes `decodeSignedMessage` (`SignedKind::Verification`), `EpistemicVerifyGrant` / `F14` checks,
interleaved intake/retransmission/reordering/loss, `low_watermark` advances,
`VerificationWindowFull`, in-turn fault injection at W2–W5, and `ledgerApply` + `ML-1` correction
chains. Asserts: (1) Steps 1–11 refusals mutate zero cells; (2) each
`(issuer, incarnation, sequence)` commits at most one effective adjudication; (3)
per-`(issuer, incarnation)` `low_watermark` and issuer incarnation never regress; (4) total
epistemic cells stay within `epistemic_cells` (plus `1/16` headroom on exempt paths).

**Slice acceptance matrix (`I3-4a`..`W2`):**

| Slice    | Key acceptance tests (`vagent_epistemic_verify_test.cpp`, `vagent_epistemic_journal_test.cpp`, `vagent_epistemic_ledger_test.cpp`, `vagent_cli_test.cpp`)                                                                                                                                                                                                                                                                                                                                                                                                                                                   |
| -------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `I3-4a`  | Transport auth without grant refuses `UnknownGrant`/`UnauthorizedVerification` with 0 journal cells; `F14` enforced across `grantVerify`, `bindSource`, `reviveSource`, `resume`, intake, and W3 (incl. delegated `master`); `ExcessiveWeight` when `q > payload.q`; `DuplicateTarget` refused; `confirm`/`refute` outside handler refuses `UnauthorizedVerification`; token key/value split (`ML-4`); `ExpiredVerificationTarget` strictly on `turns > expires_turn`; `ExpiredLabel` on epoch/`m8`/horizon.                                                                                                |
| `I3-4b1` | Strict step 1–12 intake order; S-10 host replay shield (`StaleIncarnation`, `VerificationTooOld`, reply cooldown); expired-grant retry uses persisted `issuer_trust` (`DIST-1`); `VerificationTooOld` per `(issuer, incarnation)`; uncommitted seq `10` retry accepted after seq `11` commits; `VerificationWindowFull` evicts nothing; `DuplicateVerificationPayload`; Step 7 precedes Step 8/9/10 (6.3-23); `8.P5-2` ordinary dispatch unchanged; `$epistemic_verify` bypasses `state.floors` (`DIST-11`); `quiescenceLocked`/`checkpoint` cover `pendingVerifications`; translator parity (`shape = 3`). |
| `I3-4b2` | Lost `VerificationOutcome` triggers exponential turn backoff during `[0, 64]` turns and holds pending until `128` turns; idle wake advances timers (`DIST-10`); compact `VerifyPendingRecord` reconstructs byte-identical envelope (`DIST-4`); `VerificationTooOld` surfaces without retry; `VerificationWindowFull` retries; resumed issuer sets `inc = max(saved + 1, host_epoch)` (`DIST-6`); pre-checkpoint `inc = k` retries succeed alongside `k+1` (`ML-3`).                                                                                                                                         |
| `I3-4c`  | Full atomic write set (`admitCells` `netDelta`, settlement-only fallback, `VerificationVersion` lazy GC, `SettleReport`, `VerifyOutcomeSink` / `SendsIncomplete`-free push); `P2-3` Fault Model 1 (W2–W5) & Model 2 (C1–C6); `D2` `DuplicateLiveResume` on `contentHash` AND `EpistemicAudience.token`; `scanVerifyQueue` drives idle upgraded actor; `<= 32 KiB` `MeshActorRuntime::upgrade` scratch gate (`DIST-4`); `AFullEpistemicBudgetStillCheckpoints` at `24,576` cells; `fuzz_epistemic_verification` clean.                                                                                       |
| `I5-1b`  | Full end-to-end loop (observe -> query -> token -> verify -> `ledgerApply` -> re-query flips ranking); `functional_exhaustive` contemporaneous alignment + eligibility filter (`ML-2`: skips `y == 0` / full-cap competitors, refuses `VerificationConflict` on competitor `y == 1`); `ML-1` `predecessor` correction excises `#alt:` on `refute` and updates `#alt:` on `confirm`; correction of retired observation never revives it.                                                                                                                                                                     |
| `W2`     | `vagent run` `--verify-grant` CLI option; headless end-to-end journey with injected transport reply drop (`EpistemicVerifyFaultPoint` / drop predicate, zero sleeps), redelivery, single label application, ranking flip, and unauthorized verification CLI refusal.                                                                                                                                                                                                                                                                                                                                        |

______________________________________________________________________

## 7. Review dispositions (Round 1 -> Revision 2)

| ID        | Persona  | Severity | Disposition                                                                                                                                                          | Section          |
| --------- | -------- | -------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ---------------- |
| `ML-1`    | ML Gate  | BLOCKING | Adopted. Added atomic Step W3 `#alt:` excision (`refute`) / in-place update (`confirm`) on `predecessor` edits.                                                      | §2.5, §5.1, §6.4 |
| `ML-2`    | ML Gate  | MAJOR    | Adopted. Restricted `functional_exhaustive` scan to aligned, eligible non-`payload.t` sources; skip `y==0`/cap; conflict on `y==1`.                                  | §2.5, §5.1, §6.4 |
| `ML-3`    | ML Gate  | BLOCKING | Adopted. Keyed `VerifyIssuerFloor` by `(issuer, incarnation)` and placed Step 7 `VerifyJournal` lookup before Step 8 `StaleIncarnation`.                             | §3.1, §3.2, §6.4 |
| `ML-4`    | ML Gate  | MAJOR    | Adopted. Enforced `*grant.valid_calibration_epoch`; removed `obs.minted_turn`; split `(key_tuple, value_tuple)`; unified epoch/`m8`/horizon to `ExpiredLabel`.       | §2.2, §2.4, §5.1 |
| `ML-5`    | ML Gate  | MAJOR    | Adopted. Added `q > payload.q` to `ExcessiveWeight`; enforced `F14` across all 5 sites including W3 competitors.                                                     | §2.1, §2.2, §5.1 |
| `ML-6`    | ML Gate  | MAJOR    | Adopted. Extended `admitCells(state, exempt, netDelta)`, defined `max_competing` & settlement fallback, added `verify_issuer_cap` and `VerificationVersion` lazy GC. | §3.4, §5.1, §6.2 |
| `DIST-1`  | DIST/SEC | BLOCKING | Adopted. Persisted `issuer_trust` + `trust_master` in `VerifyJournalEntry`; Step 5 falls back to journal trust when grant is absent/expired.                         | §3.2, §6.2, §6.3 |
| `DIST-2`  | DIST/SEC | BLOCKING | Adopted together with `ML-3`. Per-`(issuer, incarnation)` `VerifyIssuerFloor` bounded by `verify_floor_cap`.                                                         | §3.1, §3.2, §6.2 |
| `DIST-3`  | DIST/SEC | BLOCKING | Adopted. Specified `SignedVerifier` seam, fresh `requestId` retries, `pendingVerifications` lifecycle hooks, and `SendsIncomplete`-free W4 outcome push.             | §3.4, §5.1, §6.4 |
| `DIST-4`  | DIST/SEC | BLOCKING | Adopted. Replaced `envelope_bytes` with compact scalar/signature fields, bounded `evidence_ref <= 64 B`, and added `<= 32 KiB` upgrade-scratch gate.                 | §2.3, §4.1, §6.2 |
| `DIST-5`  | DIST/SEC | MAJOR    | Adopted. Added S-10 host mirror (`min_retained_incarnation`, per-incarnation `low_watermark`, `Settled` reply cooldown) in `SignedVerifier::checkUnseen`.            | §1.2, §3.2, §6.2 |
| `DIST-6`  | DIST/SEC | MAJOR    | Adopted. Set resumed `issuer_incarnation = max(saved+1, host_epoch)` and extended `DuplicateLiveResume` to check both `contentHash` and `EpistemicAudience.token`.   | §4.3, §5.2, §6.1 |
| `DIST-7`  | DIST/SEC | MINOR    | Adopted with `ML-6`. Priced variable `VerifyJournalEntry` cell cost (`44 + 11*T + tuple + 2*S`) and added `verify_issuer_cap`.                                       | §3.1, §6.2       |
| `DIST-8`  | DIST/SEC | MINOR    | Adopted with `ML-5`. Banned matching `DelegatedTrust.master` in `grantVerify` and enforced `F14` at `bindSource`/`reviveSource`/`resume`/W3.                         | §2.2, §5.1, §6.4 |
| `DIST-9`  | DIST/SEC | MAJOR    | Adopted. Direct `agent + d.epistemic` records with scalar ID links + explicit post-Pass-2 `d.clone` relink pass in `Copier::run`.                                    | §6.3             |
| `DIST-10` | DIST/SEC | MINOR    | Adopted. Added `verify_idle_tick_ms` fallback in `tick()`/`earliestDeadline()` and clarified `[0, 64]` retransmit vs `128` pending life.                             | §4.2, §6.2, §6.4 |
| `DIST-11` | DIST/SEC | MINOR    | Adopted with `DIST-3`. Routed `$epistemic_verify` in `handleSend` before `state.floors` filtering.                                                                   | §3.4, §6.4       |
