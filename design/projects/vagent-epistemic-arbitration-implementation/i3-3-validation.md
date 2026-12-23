# I3-3 validation

Slices land in the order of [i3-3-design.md](i3-3-design.md) section 13. Each slice records what
changed, the measurements the design names for it, tests, deviations and limits.

## I3-3a1: the signed codec and the verifier

Source baseline: `c9654efe` on `design/vagent-epistemic-arbitration`. Authority: I3-3D revision 2.1,
sections 3.1 to 3.5, 3.8 steps 1 to 5, 10 (the a1 rows), 12 (the a1 rows) and 13.1, with the owner's
answers of 2026-11-06 ([decisions.md](decisions.md) section 0.2). Q9 approved the identity-layer
change: durable device revocations are signed records in the identity ledger. Paths are relative to
`apps/common/xanadu/` unless they start with `tests/` or `design/`.

### What changed

- **Domain and readiness** (`identity/identity_engine.hpp`). `kDomainVagentSigned`,
  `"xanadu-vagent-signed-v1\n"` (`:33`), and `IRevocationRegistry::ready()` (`:306`). Nothing else
  implemented the interface, so the method is pure virtual.
- **Typed non-canonical refusal** (`bencode.hpp`, `bencode.cpp:19-57`, `:208`). A leading zero, a
  negative zero and keys out of order or repeated now throw `bencode::NonCanonicalError`, a subclass
  of `std::runtime_error`. Existing callers that catch `runtime_error` behave as before.
- **Device revocations in the ledger** (`merkle_ledger.hpp:136-156`, `merkle_ledger.cpp:90`,
  `:297-324`, `:440-520`). `appendDeviceRevocation`, `deviceRevocations`, `revocationLeafHash` and
  `leafCount`. Revocations share the key links' Merkle tree under a tagged leaf (first line
  `kind:device_revocation`), so one root covers both. A key link's `sequence` is now its leaf index,
  and `generateProof` takes a leaf index. The two are equal while a ledger holds no revocations, so
  every existing caller is unchanged. The copy constructor replays the leaves in order. The TSV goes
  to version 2 with `revocation` blocks. `fromTsv` refuses any other version by number and refuses
  an unreadable revocation field, rather than returning a ledger that might be missing one.
- **Refusals** (`vagent/runtime/epistemic_ingress.hpp:117-153`). These are the thirteen a1 members
  of the section 10 table, plus `StaleSequence` and `Duplicate` for step 4. The two step-4 names are
  the existing turn-result strings (`agent_executor.cpp:4083-4112`). `outcomeClassOf` classes
  `RevocationUnavailable` Retryable and `DelegationExpired` and `KeyRevoked` NeedsHostAction
  (`agent_executor.cpp:3561-3576`). The rest are Terminal by default, as the table says.
- **Codec** (new `vagent/runtime/epistemic_adapter_wire.{hpp,cpp}`, 773 lines).
  - Types: `SignedHeader`, the four payloads, `SignedEnvelope` and `SignedMessage`.
  - `decodeSignedMessage` (`:398`). Envelope `{b, c?, k, s}`, body `{h, p}`, closed key sets through
    `Fields` (`:100`), the common header and the kind table (`decodeHeader`, `:191`), and the
    payloads (`:240`). It also runs the re-encode belt and never throws.
  - Int fields are bounded at $|v| < 2^{62}$. A Float is 8 bytes, big-endian, with `-0`, NaN and
    ±inf refused (`signedFloat`, `:495`). Identifiers are 0x21 to 0x7E. Tuple text is strict UTF-8
    (`isSignedText`, `:523`), applied when a2 types the tuple.
  - Encoders shared by tests and firmware: `encodeSignedBody` (`:430`), `encodeSignedEnvelope`,
    `signEnvelope` (`:473`) and `issuerOf`.
- **Verifier** (new `vagent/runtime/epistemic_adapter_verify.{hpp,cpp}`, 866 lines).
  - `SignedIngressLimits` holds the four a1 settings of 9.1 plus the replay ring. It validates them
    over the design's ranges (`:89`).
  - `isAcceptableSignerKey` (`:106`) refuses $y \ge p$ and small-order points.
  - `LedgerMasterKeys` (`:121`) reads the ledger's newest link under the 64-hex name. The link must
    be active, and its key must hash to the name, compared as text.
  - `DurableRevocationRegistry` (`load` `:145`, `admit` `:165`):
    - each ledger record is verified against its master's key before it counts (`verifyAgainst`,
      `:54`), and a record that fails is ignored and counted;
    - `admit` is the live feed: it verifies, appends to the ledger, persists and takes effect;
    - every answer is "revoked" until `load()` has run.
  - `SignedVerifier`:
    - step 1, a token bucket per transport peer (`admit`, `:357`), with the table bounded by
      `kMaxPeerBudgets`;
    - step 2, `decode`;
    - step 3, the key, then the binding lookup, then the trust shape;
    - step 4, `checkUnseen` (`:424`): host floors for heartbeats and reports, and a ring of
      observation sequences per issuer;
    - step 5, `checkSignature` (`:456`): readiness first for every binding, then the signature, then
      for a delegated binding the synchronised wall, the rollback mark, the master lookup, the cache
      keyed by (master, key, certificate digest), `verifyDelegation(cert, master, now)` called
      directly, the subject-key comparison, and the serial and master revocation (`checkDelegation`,
      `:281`), and last the device revocation;
    - `verify` (`:478`) runs steps 1 to 5 in order and logs only the principal token and the code
      name, at trace level, under `vagent.ingress`;
    - `noteSettled` (`:506`) and `forget` maintain step 4's memory, and `onFirstRevocation` calls
      once per issuer at its first `KeyRevoked`.
- **Fuzzer** (`tests/fuzz/fuzz_epistemic_ingress.cpp:116`, step 17). The decode step gives the codec
  either raw bytes or a well-formed signed message with one byte changed. It aborts unless decode
  refuses with one of the four shape codes, or yields a message whose body is the canonical encoding
  of its value and whose re-encoded envelope decodes to the same message.
- **Tests.** New `tests/xuzz/vagent_epistemic_adapter_wire_test.cpp`, 32 cases. It lands in both
  `vagent_actor_test` and `xuzz_test` through the `tests/xuzz` glob.

### Measurements (section 12, a1 rows)

From `SignedIngressMeasure.VerifyDecodeAndReplayCosts`: 10,000 observations of 635 bytes, and 1,000
delegated heartbeats. It ran on a 32-core x86 host at load average 10 to 13, `-O3`, OpenSSL 3. The
figures from the two binaries agreed within 3%.

| What                                | Design estimate     | Measured                                                        |
| ----------------------------------- | ------------------- | --------------------------------------------------------------- |
| decode, step 2                      | (not estimated)     | 8.8 µs: envelope 0.5, body bencode 4.2, canonical re-encode 2.0 |
| bare Ed25519 `verifyWithDomain`     | 50 to 70 µs         | 117 µs                                                          |
| pinned verify, steps 1 to 5         | (the verify)        | 133 µs, about 7,500 messages a second per core                  |
| delegated, path validation uncached | 100 to 300 µs extra | 498 µs, about 365 µs above the pinned figure                    |
| delegated, cached                   | (a hash lookup)     | 132 µs, the same as pinned: the hit costs nothing measurable    |
| replay refused at step 4            | under 2 µs          | 10.3 µs, no signature check (asserted by the counter)           |

Readings:

- **Ed25519 is about twice the estimate.** `StandardCryptoEngine::verify` builds an `EVP_PKEY` and
  an `EVP_MD_CTX` on every call (`identity/standard_crypto_engine.cpp:320-338`), and OpenSSL 3's
  provider lookups are a large part of the cost. A per-key `EVP_PKEY` cache would be an
  identity-layer change and is not made here.
- **Step 4 misses its estimate because of step 2.** A replay must be decoded before its header can
  be looked up. The lookup itself is a map find; the rest is the bencode tree and the belt
  re-encode. It is still 13 times cheaper than a verify. A zero-copy decoder could reach the
  estimate, but it would duplicate `xanadu::bencode`, so it is left for a measured need.
- **The `verify_per_peer` default is priced on the estimate.** At the default 2,000 a second and 133
  µs a verify, one peer can cost about 27% of one core, not "a few percent". The default is the
  design's, and no setting ships in a1 (deviation 1). The default is put to I3-3a2 to re-price, at
  500 for example.

### Tests

The traceability column is `i3-3-design.md` section 13.1.

| Design test (13.1, and revision 1's a1 tests by subject)                              | Test                                                                                                                                                                      |
| ------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| revoke, restart the registry: `RevocationUnavailable` until loaded, then `KeyRevoked` | `RevokedAcrossARestartIsRefusedUntilLoadedThenRevoked` (pinned and delegated, through a TSV round trip)                                                                   |
| a cache hit under master A does not satisfy master B                                  | `ACacheHitUnderMasterADoesNotSatisfyMasterB`                                                                                                                              |
| wall clock rolled back past the high-water mark                                       | `AWallClockRolledBackPastTheMarkRefusesDelegation` (and an unsynchronised host; pinned needs neither)                                                                     |
| a zero `issuedTimestamp` delegation is still checked at receipt                       | `ADelegationIsCheckedAtReceiptWhateverItsIssueTime` (deviation 6)                                                                                                         |
| `c` on a pinned binding refuses                                                       | `ABindingDecidesTheCertificateAndAMissingOneRefuses` (and `DelegationMissing`, `UnknownSource`)                                                                           |
| an unknown key at each level refuses                                                  | `AnUnknownKeyAtEveryLevelRefuses` (envelope, body, header, every kind's payload)                                                                                          |
| newline, NUL or bidi in each identifier                                               | `ANewlineNulBidiOrSpaceInAnyIdentifierRefuses` (also space, empty, non-ASCII, bounds, the three hex fields)                                                               |
| an Int at $2^{62}$ refuses                                                            | `AnIntAtTwoToTheSixtySecondRefusesAndOneBelowPasses` (header, payload, tuple; negative times pass)                                                                        |
| a non-canonical point encoding refuses                                                | `ASmallOrderOrNonCanonicalKeyRefuses` ($y = p$, $p + 1$, sign bit, small order)                                                                                           |
| a replayed valid message refused at step 4 without a signature check                  | `AReplayedSettledMessageIsRefusedBeforeItsSignature`, `TheRingIsBoundedByTheReplayRingSetting`                                                                            |
| the per-peer budget refuses past its rate                                             | `ThePerPeerBudgetRefusesPastItsRate` (refill, separate peers, before decode)                                                                                              |
| refusal subjects and log lines carry no audience, nonce, certificate or key           | `RefusalLogsCarryOnlyThePrincipalAndTheCode`                                                                                                                              |
| forged signature; a signature from another domain                                     | `AForgedOrOtherDomainSignatureRefuses`                                                                                                                                    |
| non-canonical but equal inputs                                                        | `ASecondSpellingOfTheBodyIsNonCanonical` (leading zero, key order, repeated key)                                                                                          |
| a delegated key beyond its certificate                                                | `ADelegationIsCheckedAtReceiptWhateverItsIssueTime` (expired and not yet valid)                                                                                           |
| canonical bytes, kind table, domains                                                  | `EveryKindRoundTrips…`, `AFloatIs…`, `TheKindTable…`, `TheEnvelopeIsClosedAndSized`, `EveryDomainIsPrefixFree…`                                                           |
| delegation and revocation paths                                                       | `ADelegatedKeyVerifiesThenHitsTheCache`, `ACertificateForAnotherKeyOrMasterRefuses`, `ARevokedSerialOrMaster…`, `AnUnverifiableRevocationRecord…`, `TheLiveFeedPersists…` |
| ledger shape                                                                          | `SignedLedgerTest.DeviceRevocationsShareTheTreeAndRoundTrip` (proof, copy, version 1 refused)                                                                             |

The remaining revision 1 a1 subjects are a2's: an alias bound to two principals, a relay claiming
another origin, a principal look-alike string, and a replay to another actor or predicate. They need
the adapter's binding table and audience.

All suites ran headless (`SDL_VIDEODRIVER=offscreen`, `SDL_AUDIODRIVER=dummy`,
`LIBGL_ALWAYS_SOFTWARE=1`, XDG under `build/xdg`) after `make -j$(nproc)` exited 0 with no warning
in changed code. Results are in [Suite results](#suite-results). Touched C++ is formatted with
clang-format 19.1.7.

### Deviations from the design

1. **The four a1 settings are not yet in `system://settings`.** Section 9.1 marks
   `signed_message_bytes`, `delegation_cache`, `verify_per_peer` and `wall_rollback_ms` as a1, but
   13.1's file list leaves out `system_docs.*`, which 13.2 lists for a2. a1 ships them as
   `SignedIngressLimits` with the design's defaults and ranges, validated. a2 adds the
   `defaultSettingSpecs()` entries and reads them. Until then nothing reads a setting nobody could
   set.
1. **`frame` and `units` are optional in the observation payload.** 3.3 lists them as required
   identifiers. Discrete policies declare neither, and `observe` compares them only for continuous
   predicates (`agent_executor.cpp:3862-3864`), so a required field would force a device to invent a
   value nobody checks. When present they are identifiers, never empty. When absent they read as
   empty text, which a continuous policy then refuses as `ObservationFrameMismatch`.
1. **Step 4 remembers settled headers, not verified ones.** 3.8 says "recently verified". A message
   verified and then refused Retryable downstream (`IngressBackpressure`, `UnknownClockMapping`,
   `ReportRateLimited`) must pass step 4 when its unchanged bytes are resent, or "resend unchanged"
   would end in `Duplicate` or `StaleSequence`. So `noteSettled` is the adapter's call once an
   outcome is final, and never after a Retryable refusal. The safety argument of 3.8 is unchanged:
   only a header a settled, verified message used is refused.
1. **A new header for the verifier.** 13.1 lists `epistemic_adapter_verify.cpp` only. Its
   declarations are in `epistemic_adapter_verify.hpp` rather than mixed into the wire header.
1. **A typed `bencode::NonCanonicalError`.** Without it `NonCanonicalMessage` could not be told
   apart from `MalformedMessage`, since the decoder throws on both. The change is in engine utility
   code, not the store, the VM or the stdlib, and existing callers see a `runtime_error` as before.
1. **Section 2 fact 1 (S-7) overstates the zero-issue-time hole.** With `issuedTimestamp == 0`,
   `DeviceDelegation::verify` skips the explicit window check. But
   `verifyDelegation(cert, master, 0)` then falls back to `std::time(nullptr)` for `X509_STORE_CTX`
   path validation (`identity/standard_crypto_engine.cpp:1089-1096`), so an expired certificate
   still refuses at HEAD. The real hole is a non-zero `issuedTimestamp` inside the old window: that
   judges the window at issue time and passes an expired certificate. The test pins both behaviours
   of the old road. The adapter's direct call, judged at receipt against the rollback-guarded host
   wall clock, closes it either way. The direct call is still right because `std::time` is not
   guarded by the mark.
1. **The controller's gossip is not yet wired to the registry.** 3.5 names the controller's
   quarantine cache as the registry's live feed. `DurableRevocationRegistry::admit` is that entry
   point, but `IdentityNetworkController` has no hook to call it, and 13.1's files do not include
   the controller. The host (a2 or W1) connects `handleIncomingDeviceRevocation` to `admit`. The
   controller today quarantines gossip records without checking their signature
   (`identity/identity_network_controller.cpp:575-583`, `:1113-1129`); `admit` verifies them.
1. **The first-`KeyRevoked` audit event is a hook.** `onFirstRevocation` fires once per issuer with
   the principal token; a2 installs the executor's audit sink there.
1. **"The mapped acquisition must not precede `notBefore`"** (3.5) needs the clock mapping, so it
   moves to I3-3b1.

### Limits carried forward

- **Revocation dates are not honoured.** A revocation is in effect from the moment it is known,
  whatever date it carries. The wall-clock timestamp the interface passes never un-revokes, so
  rolling the host clock back cannot reopen a key.
- **Serials are revoked for every master.** `IRevocationRegistry::isSerialRevoked` names no master,
  so a serial revoked by one master is revoked for all. That reading is conservative and errs toward
  refusal.
- **Any ledger master can revoke any key.** A device revocation signed by any master in the ledger
  counts for any device key, pinned keys included, which have no master relation. The worst a
  hostile master can do is deny service, never admit a key.
- **Threading is the host's.** `SignedVerifier` is not thread-safe and runs under the adapter's
  ingress mutex. The registry locks its own sets, but the ledger has no lock, so the host serialises
  ledger writers (`admit`, `appendKey`) with the adapter's reads.
- **Step 4's memory is lost at a restart.** The floors and ring are then empty, so replays fall
  through to the arena's floors and dedup after a full verify. That costs work, never admission.
- **The per-peer bucket's burst is one second of its rate.** With `kMaxPeerBudgets` (4,096) buckets
  that are not yet full, a new peer is refused `IngressBackpressure`.
- **Traceability.** a1 closes no rows. 2.1-45 is worked here and closes at W1. The user guide is
  unchanged, because the design assigns its I3-3 lines to W1 (section 17).

### Suite results

`make -j$(nproc)` exited 0 with no warning. Every suite ran headless with XDG under `build/xdg`.

| Suite                    | Result                                                                   |
| ------------------------ | ------------------------------------------------------------------------ |
| `vagent_actor_test`      | 1,101 passed                                                             |
| `xuzz_test`              | 3,277 passed                                                             |
| `gleditor_test`          | 830 passed                                                               |
| `zigzag_test`            | 256 passed                                                               |
| `fuzz_epistemic_ingress` | 436 runs in 120 s, seed 1, no crash, with `alloc_dealloc_mismatch=0` set |

The fuzzer setting works around a toolchain defect that predates this slice. Under clang 23 ASan
with GCC 16.2's libstdc++, `std::stable_sort`'s temporary buffer is allocated with
`operator new(nothrow)` and reported as freed with `free`. That happens in `Gen::mergedFor`
(`vagent/runtime/compiler.cpp:5595`), which this slice does not touch, while the fuzzer builds its
shared host before it reads any input. So every fuzzer that compiles an actor stops there. The
fuzzer reaches about 3 runs a second because each input drives the full executor.

## I3-3a2: the adapter

Source baseline: `ffb2c3e8` on `design/vagent-epistemic-arbitration`. Authority: I3-3D revision 2.1,
sections 3.6 to 3.10, 8 (the `agent.audience` row and the host-state table), 9.1 (the a1 and a2
rows), 10 (the a2 rows) and 13.2, and the plan's I3-3a entry
([remaining-plan.md](remaining-plan.md), "I3-3a. Signed-observation ingress adapter"). Section 13.2
says "as in revision 1"; revision 1 is not in the tree, because the design was committed once at
revision 2.1. The slice was therefore built from the sections above. Paths are relative to
`apps/common/xanadu/` unless they start with `tests/` or `design/`.

### What changed

- **The adapter** (new `vagent/runtime/epistemic_adapter.{hpp,cpp}`, 583 lines). `EpistemicAdapter`
  owns a `SignedVerifier` and the binding table, under one mutex.
  - `bind` (`:323`) refuses a row it cannot hold with `InvalidBinding`: a principal or master that
    is not 64 lowercase hex, no predicate or a repeated one, a lifetime that is not positive, or
    incarnation 0. It then binds each predicate through `bindSource`. If any bind is refused, it
    unbinds what it bound and returns that refusal.
  - `ingest` (`:375`) runs steps 1 to 5 with the adapter's lookup at step 3. `resolve` (`:157`) maps
    the audience to a pid through a mirror filled from `AgentExecutor::audience`. An audience no
    bound agent holds refuses `AudienceMismatch`. While some bound agent's identifier has not
    committed, the refusal is `AudienceUnavailable` instead, because that agent may be the one the
    device means.
  - Step 7 for observations (`observation`, `:232`):
    - the predicate must be in the row and live in the executor (`UnknownSource` otherwise);
    - the tuple is typed by the declaration (`typed`, `:39`), with an Int or Bool as an integer and
      a Float as its bit pattern;
    - text must be strict UTF-8, checked with `isSignedText`;
    - the relay comes from `TransportPeer` alone;
    - the payload's policy hash goes to `observe`.
  - Incarnations (3.10) under `signed`:
    - a step above `incarnation_step` hands `IncarnationStep` to `observe`, which logs it;
    - a timely message (`timely`, `:196`) within the step rebinds every predicate of the principal
      and emits one `IncarnationAdvanced` audit event (`advance`, `:212`);
    - an untimely one is passed through unchanged, and `observe` refuses `UnboundIncarnation`. A
      captured old message is therefore never an advance.
  - Step-4 memory (`settle`, `:182`). A queued observation's header waits in a bounded list
    (`kMaxPendingSettles`). It is noted once `ingestOutcome` reports an outcome that is final and
    not Retryable.
  - `onFirstRevocation` feeds a `KeyRevoked` audit event.
  - `AdapterLimits::fromModel` (`:85`) reads the five settings and the replay ring. A value out of
    range is warned about by name and keeps every default.
- **The executor** (133 lines across `agent_executor.{hpp,cpp}` and `agent_executor_internal.hpp`,
  within the 150 the design allows).
  - `bindSource` draws the audience before anything is bound (`agent_executor.cpp:3678`). The source
    is `mintAudienceToken()` (32 bytes of `RAND_bytes`, as 64 hex) or a mint the host injects. A
    failed draw refuses `EntropyUnavailable`. The token rides `$turn.source_change` as `audience`.
  - `finishSourceChange` reads the arena's record back into host memory (`:1900`). The arena is the
    authority, so after a resume the checkpoint's identifier replaces the new host's fresh mint.
  - `audience(pid)` (`:3743`) answers a committed identifier only, from any thread.
  - `boundPredicate` (`:3757`) and `hostTime` (`:3770`) give the adapter the bound policy, the
    parameter kinds and the clocks `observe` uses.
  - `observe` refuses `PolicyMismatch` on a policy hash that is not the binding's (`:3893`). It
    takes the adapter's `IncarnationStep` and `InvalidValue` at the places it would decide them
    itself (`:3886`), and anything else as `InvalidObservation`.
- **The routine** (`vagent/runtime/compiler.cpp:3900`, 23 lines). The source-change turn scans the
  agent's `d.epistemic` rank and appends an `EpistemicAudience` record with one `token` field, only
  if none exists. A racing second bind and a resumed checkpoint therefore keep the first identifier.
- **Translation**:
  - new `vagent/runtime/epistemic_translate_ingress.cpp`: `audienceOf` and `agentRankRecords`.
    Anything on the agent rank but the header and one well-formed audience refuses the transfer.
  - The plan carries the record, and the copier's pass 0 appends it after the new program's header
    (`epistemic_translate.cpp:665`).
  - The digest covers it, and `countOwnedCells` counts it.
  - `agent.audience` is registered Carried and Carried (`epistemic_translate_registry.cpp:281`),
    with six host-state rows from section 8.
  - `tools/check-translator-coverage.py` passes.
- **Settings**:
  - `defaultSettingSpecs()` gains `signed_message_bytes`, `delegation_cache`, `verify_per_peer`,
    `wall_rollback_ms` and `incarnation_step`, which closes a1's deviation 1.
  - Their constants move from the a1 headers to `vagent/runtime/epistemic_limits.hpp:104-131`, so
    `system_docs.cpp` names them without the adapter.
- **Refusals** (`vagent/runtime/epistemic_ingress.hpp:166-180`). `AudienceMismatch`,
  `AudienceUnavailable` (Retryable), `PolicyMismatch` and `IncarnationStep` (NeedsHostAction,
  logged), `InvalidBinding` (return only), and `UnknownClockMapping` (Retryable, deviation 1).
- **Tests.** New `tests/xuzz/vagent_epistemic_adapter_test.cpp`, 22 cases. Four existing tests
  change:
  - three now price the audience's 3 cells;
  - the empty-root upgrade test now expects the reconciler road to refuse (deviation 7).

### Tests

| Design test (13.2, the plan's I3-3a list, and a1's carried subjects)       | Test                                                                                         |
| -------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------- |
| the adapter feeds the existing ingestion end to end                        | `AVerifiedObservationIsCommittedUnderItsSource`                                              |
| an alias bound to two principals                                           | `AnAliasBoundToTwoPrincipalsRefuses`, `AFailedBindLeavesNoPredicateBound`                    |
| a relay claiming another origin                                            | `ARelayIsMarkedFromTheTransportOnly` (`relayed_by` is the peer; a relay's own key refuses)   |
| a string that merely looks like a principal                                | `ABindingTheAdapterCannotHoldRefuses` (uppercase, short, look-alike master, and four others) |
| an observation replayed to a different actor                               | `AReadingForOneActorNeverReachesAnother`, `AnUnknownAudienceIsAMismatch`                     |
| an observation replayed to a different predicate                           | `AnotherPredicatesPolicyRefusesPolicyMismatch` (and an unbound predicate)                    |
| the audience before it commits                                             | `TheAudienceIsUnavailableUntilTheBindCommits`                                                |
| the forcing test: all-digit, `\d+e\d+` and leading-zero identifiers        | `ANumberLikeAudienceSurvivesACheckpointAsText` (resumed, re-bound, a device still lands)     |
| the CSPRNG mint and `EntropyUnavailable`                                   | `AnEntropyFailureRefusesTheBind`                                                             |
| an advance rebinds every predicate and emits one audit event               | `ASignedAdvanceRebindsEveryPredicateOnce`                                                    |
| a captured old higher-incarnation message delivered late is not an advance | `ACapturedOldHigherIncarnationIsNotAnAdvance`                                                |
| the step bound                                                             | `AnAdvancePastTheStepRefusesIncarnationStep`, `AFixedBindingIsNotAdvancedByAMessage`         |
| the first `KeyRevoked` emits one audit event (Q5)                          | `TheFirstRevokedKeyIsAuditedOnce`                                                            |
| settled headers feed step 4; retryable ones do not                         | `ASettledReadingIsRefusedBeforeItsSignature`, `OnlyASynchronisedClockOnAWallPolicyMapsYet`   |
| the tuple typed by the declaration                                         | `TheTupleIsTypedByTheDeclaration`                                                            |
| registry and settings                                                      | `TheAudienceIsRegisteredAsCarriedState`, `TheFiveSettingsShipWithTheirDefaults`              |
| the audience carried by the schema road; refused by the reconciler road    | `ABoundRootWithNoProfileUpgradesOnlyBySchema`, `TheSavedHeaderIsComparedAndNotCopied`        |

### Deviations from the design

1. **Step 6 before I3-3b1.** Only a `synchronised` device on a `wall` policy maps, with
   $\theta = 0$. The mapped acquisition is `acquired`, the uncertainty is $u_a + u_d$, and the
   mapping version is 1. Everything else refuses `UnknownClockMapping`. The code is b1's, added
   early and classed Retryable, so a `free` device's resend passes once b1 pairs it. It is returned
   unlogged; b1's table logs it. Until b1, `observe`'s existing receipt checks are the time checks.
1. **Heartbeats, reports and clock pairs are verified, then refused `UnsupportedKind`.** Their
   dispatch is b1's, c1's and d's. Their headers are not noted, so nothing a later slice needs is
   consumed.
1. **The adapter has its own audit sink.** `IngressAuditSink` carries the kind, principal, pid and
   incarnations. `HealthAudit` is shaped for health actions (grant, issuer, action sequence), so the
   executor's sink would have needed fields that mean nothing here.
1. **One logging path for the adapter's step-7 refusals.** `CheckedObservation` gains `policy`,
   which `observe` checks against the binding (`PolicyMismatch`), and `adapterRefusal`, for
   `IncarnationStep` and `InvalidValue`. Both are logged and charged by `observe`'s own rules rather
   than by a second writer to the outcome log.
1. **The audience lives in host memory as well as in the arena.** `audience(pid)` must answer from
   the adapter's thread, and `readableState` is the pumping thread's. The host map is refreshed from
   the arena at every finished source change, so the arena stays the authority. The adapter's mirror
   maps audience to pid.
1. **`verify_per_peer` defaults to 500, not 2,000.** a1 measured 133 µs a verify, so 500 a second is
   about 7% of one core, where the design's 2,000 would be about 27%. The design's reasoning ("a few
   percent of one core") is kept and only the number changes. This is put to the owner.
1. **The reconciler road now refuses a bound agent with no profile.** The audience is carried state
   that the by-value road has no translator for, and dropping it would make the next resume mint a
   new identifier and lock out every configured device. This is the existing rule ("populated state
   cannot be silently erased") applied to the new record. The schema road carries it.
   `AnEmptyEpistemicRootStillUpgradesBothWays` becomes
   `ABoundRootWithNoProfileUpgradesOnlyBySchema`. An arbitrating agent that was never bound still
   upgrades on both roads.
1. **Settled means final, not queued.** A queued observation is noted only once its outcome is final
   and not Retryable, so a turn that refuses retryably leaves the bytes resendable. Past
   `kMaxPendingSettles`, a header is dropped unnoted, which costs a replay a full verify and nothing
   more.

### Measurements

- **Cells.** The audience record is 3 cells per agent (record, field name, token): section 12's "3
  (audience)". It is counted by `countOwnedCells` and therefore by the epistemic budget.
- **Line counts.** About 1,060 lines of source against the design's 1,000. The executor is at 133 of
  its 150 and `compiler.cpp` at 23 of its 60.

### Limits carried forward

- **The fuzzer has no adapter step yet.** Section 13.2's file list leaves it out, and the plan's
  I3-3a entry asks for one. The decode step from a1 covers the codec. An `ingest` step over a live
  executor is owed before the M2 review.
- **The identity controller's gossip is still not wired to `DurableRevocationRegistry::admit`**
  (a1's deviation 7). That is W1's.
- **`relayedBy` must be a principal token.** A host that mints listener principals (3.7) mints
  tokens. A peer whose principal is not one reaches `observe` as `InvalidObservation`.
- **Traceability.** a2 closes no rows. 2.1-45 closes at W1.

### Suite results

`make -j$(nproc)` exited 0 with no warning in project code. Every suite ran headless with XDG under
`build/xdg`, after touched C++ was formatted with clang-format 19.1.7.

| Suite                    | Result                                                                    |
| ------------------------ | ------------------------------------------------------------------------- |
| `vagent_actor_test`      | 1,123 passed                                                              |
| `xuzz_test`              | 3,298 passed, 1 failed (below); 3,299 passed on the run before formatting |
| `gleditor_test`          | 830 passed                                                                |
| `zigzag_test`            | 256 passed                                                                |
| `fuzz_epistemic_ingress` | 315 runs in 120 s, seed 1, no crash, with `alloc_dealloc_mismatch=0` set  |
| translator coverage      | `tools/check-translator-coverage.py` exits 0                              |

`E2EBinaryOrchestrationTest.aDraggedSelectionLandsWhereItIsDropped` failed once in the full
`xuzz_test` run and passed on the run before it and on three runs alone. It drives `build/xuzz`
through a drag and touches nothing in this slice, so it is recorded as timing under load, not as a
regression.

## I3-3b1: pairing, mappings and the time split

Source baseline: `114cd386`. Authority: I3-3D revision 2.1, sections 4.1 to 4.3, 5.1 (the freshness
bound), 7, 7.1, 8 (the `record.signed_time` and `stream.clock` rows and the host-state table), 9.1
and 10 (the b1 rows) and 13.3. The slice landed in two parts, each built by a Sonnet implementation
agent from the lead's written decisions and then reviewed, rebuilt and tested by the lead. Part A is
commit `de5887cd`, the time split in `observe`. Part B is this commit, the mapping table and pairing
in the adapter. Paths are relative to `apps/common/xanadu/vagent/runtime/` unless they start with
`tests/`, `tools/` or `design/`.

### What changed

- **The time split, part A** (`agent_executor_clock.cpp`, new).
  - `CheckedObservation` carries what the device signed as `DeviceTimes` and the host's mapping as
    `ClockMapping` (`epistemic_ingress.hpp`).
  - `classifySignedTimes` decides rows 1 to 4 in 128-bit integers. `classifyMappedTimes` decides
    rows 5 to 9.
  - `observe` runs both in table order. The old receipt-based sites are deleted, not renamed.
  - New refusals, all uncounted: `InvalidClockMapping` (NeedsHostAction), `UncertainClockMapping`
    and `ClockMappingMismatch` (Retryable), and `LateDelivery` and `MessageExpired` (Terminal).
- **The arena, part A.**
  - A2 emits `ClockEpochRegression`, and A3 emits the new uncounted `AcquisitionOrderMismatch`
    (`compiler.cpp`, about 4590 and 4601).
  - Each stream keeps its `clock_instance`, so a mapping version is compared only under one
    instance.
  - Records keep `acquired_device`, `sent_device` and `device_uncertainty` (u_d in ns) beside the
    mapped `acquired_at` and U.
  - Both structures are registered (`record.signed_time`, and `stream.clock` under a new `where` of
    "stream field") and carried by resume and upgrade.
- **Counted version 2** (`epistemic_health.hpp:80`). Eight codes, all counted for relayed copies.
  - `tools/check-counted-sites.py` pins every emitting site per code per file and runs under
    `make lint`.
  - `VagentEpistemicClockSites.APlantedCountedSiteFailsTheScript` plants an extra
    `refuse(EpistemicRefusal::ObservationTimeMismatch)` in a copy of the tree and sees the script
    fail.
- **Diagnostics, part A.** A per-source time-class fraction in host memory, fed by rows 4, 7 and 8,
  each stream sequence at most once. It warns when one source crosses `time_suspect_fraction` while
  fewer than `common_cause_sources` others do, and is exposed as `SourceHealth::timeClassFraction`.
  A second warning fires when `common_cause_sources` sources hit rows 2 or 3 within
  `common_cause_window_ms`. Neither is a reason or `f`.
- **The pass-credit bound** (7.1). Part A credits up to `verifiedSequenceBound` when it is present.
  Part B sets it to the issuer's highest verified sequence for the incarnation
  (`epistemic_adapter.cpp`, `noteVerified` and `verifiedBound`).
- **The mapping table, part B** (`epistemic_adapter_clock.{hpp,cpp}`, new). `ClockMappingTable` is
  keyed by (issuer, incarnation, epoch, device basis), with a wall and a steady mapping per mint and
  one version per mint.
  - **Synchronised.** Wall offset 0 with `wall_sync_uncertainty_ms`. The steady offset is the host's
    steady-minus-wall at mint.
  - **Free.** Paired only.
  - **Challenges.** Keyed by (issuer, incarnation) and never replaced inside
    `clock_pair_timeout_ms`. Rate-limited per issuer by `clock_pair_interval_ms`. The nonce is drawn
    from `RAND_bytes` and compared with `CRYPTO_memcmp`, together with the challenge's audience. A
    challenge is consumed only by an accepted reply.
  - **The mapping a reply proves.** The offset is the midpoint of $[t_1 - d, t_2 - d]$ in integer
    nanoseconds, $u_0 = (t_2 - t_1)/2$ and the anchor is $d$. The wall mapping adds the host's
    wall-sync uncertainty.
  - **Re-pairing.** Triggered when $u_M$ at the message's `sent` reaches `clock_repair_fraction` of
    a bound predicate's `max_uncertainty`.
- **Step 6 in the adapter, part B.**
  - Observations carry the table's mapping into `observe`, or none, and then `observe` refuses
    `UnknownClockMapping` and a pairing starts.
  - Heartbeats and reports get the mapped rows on `sent` and the 5.1 freshness bound (`liveness`).
    The rows' arithmetic is shared with `observe` through `epistemic_clock_rows.hpp`.
  - `timely()` for incarnation advances runs the same rows, so an advance needs a mapping.
  - `clock_pair` replies skip step 6 and go to the table; anything unsolicited, late or mismatched
    refuses `ClockPairUnsolicited` (Terminal, unlogged).
- **Binding, part B.** A `wall` predicate whose `max_uncertainty` is at or below
  `wall_sync_uncertainty_ms` refuses `InvalidBinding` at bind, and what the call bound is unbound
  again. `SourceBinding` gains `driftPpm`. A source whose `UncertainClockMapping` refusals persist
  past `common_cause_window_ms` gets one warning per streak, naming its alias.
- **Settings.** Part A added `time_class_half_life`, `time_suspect_fraction`, `common_cause_sources`
  and `common_cause_window_ms` to the executor. Part B added `clock_drift_ppm`,
  `clock_repair_fraction`, `clock_pair_interval_ms`, `clock_pair_timeout_ms`,
  `wall_sync_uncertainty_ms` and `max_path_lateness_ms` to `AdapterLimits`. All ten are in
  `defaultSettingSpecs()` with the design's defaults and ranges.
- **Tests.**
  - `tests/xuzz/vagent_epistemic_clock_test.cpp` (part A, 25 cases): every row of 4.3 at its
    boundary, the sites script, the time-class fraction and the warnings.
  - `tests/xuzz/vagent_epistemic_pairing_test.cpp` (part B, 21 cases).
  - `tests/xuzz/epistemic_time.hpp` is the shared helper that builds device times and an identity
    mapping for tests calling `observe` directly; every existing builder and the fuzzer use it. The
    fuzzer also perturbs the mapping.

### Design tests (13.3)

| Test                                                                        | Where                                                                                                      |
| --------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------- |
| each row of 4.3 at its boundary, with margins                               | `VagentEpistemicClock.Row1…` to `Row9…`, `SignedChecksRunWithoutOverflow`                                  |
| `common_cause`: shifted on eight, NaN on eight; `R`, `N`, stamps identical  | `HostFaultsOfEitherKindMoveNoEstimatorWeight`                                                              |
| the pinned-sites script fails on a planted site                             | `VagentEpistemicClockSites.APlantedCountedSiteFailsTheScript`                                              |
| a device flushing 600 buffered readings after an outage moves no `R` or `N` | `AFlushOfBufferedReadingsAfterAnOutageMovesNoWeight`                                                       |
| a relayed copy counts exactly the v2 codes                                  | `ARelayedCopyCountsExactlyTheVersion2Codes`                                                                |
| a relay replaying an old message cannot starve pairing (S-3a)               | pairing test, S-3a case                                                                                    |
| a second source echoing the victim's nonce is refused; the victim pairs     | pairing test, S-3b case                                                                                    |
| a pairing bound contains the true offset under drift                        | pairing test, 50 ppm simulated clock (re-pair mints version 2)                                             |
| the first pairing after a reboot does not move the time-class fraction      | `TheFirstPairingAfterARebootDoesNotMoveTheFraction`                                                        |
| a slow stream with a stride of about 1,080 is still credited                | `ASlowStreamIsCreditedUpToTheVerifiedSequence`, and through the adapter in the pairing test (stride 1,081) |
| a wall-sync policy below `wall_sync_uncertainty_ms` refuses at bind         | pairing test, bind-time refusal and the boundary that still binds                                          |

### Measurements

- **Pairing $u_0$ on loopback.** 30 µs, against the design's "under 1 ms".
- **Record cells.** Each record gains 6 cells (three fields), section 12's "+6 a record".
- **Line counts.** About 1,750 lines of source against the design's 1,500. The executor's net
  additions are 33 of its 300, and `compiler.cpp`'s 22 of its 120.

### Deviations and readings

1. **Where the table lives.** It is in `epistemic_adapter_clock.{hpp,cpp}`, because part A's
   classification took `agent_executor_clock.cpp`. `epistemic_clock_rows.hpp` shares the mapped rows
   between the adapter and `observe`.
1. **The device basis is part of the mapping key.** A `free` pairing and a `synchronised` mint then
   cannot overwrite each other. One version number covers both timelines of a mint.
1. **At most 64 epochs per issuer** (`kMaxMappingEpochsPerIssuer`), oldest dropped. This bound is
   not in the design. A verified device chooses its epochs, so without it the device could grow the
   table.
1. **Re-pairing is judged per bound predicate**, on its own timeline, against that predicate's
   `max_uncertainty`. This can trigger earlier than "the smallest bound" and never later.
1. **Heartbeats and reports are judged on the host's steady timeline**, with the smallest
   `clock_skew` among the source's predicates.
1. **Pairing is triggered only by a message at the bound incarnation**, or one a `signed` policy
   could advance to, and only when the host has a challenge sink. Elsewhere a challenge has no use.
1. **Negative device times on non-observation kinds are `MalformedMessage`.** This covers a negative
   `sent` on a heartbeat, report or pair, and a negative `clock_uncertainty` on a heartbeat or
   report. `InvalidAcquisition` would have added a counted site outside the pinned table.
1. **$t_1$ is read when the challenge is made, and $t_2$ when the reply's ingest begins.** This is
   the tightest interval the host can prove.
1. **The challenge and audit sinks run after the adapter's mutex is released**, so a host may
   re-enter the adapter from them. This also moves a2's audit emit.
1. **Synchronised mappings are minted only while the host's wall clock is synchronised.** Otherwise
   the reading refuses `ClockUnsynchronised` (wall) or `UnknownClockMapping`.
1. **The time-class fraction has a denominator.** A reading that clears row 9 feeds $N$ only. The
   per-source warning also needs $N$ at or above `suspect_min_events`. Its once-per-sequence ring is
   separate and sized by `health_replay_ring`.
1. **The new record fields follow `clock_instance` in the unordered tail**, not in
   `kObservationOrder`, whose positions the routine reads.
1. **`AcquisitionOrderMismatch` is charged as "other"**, so it no longer bumps `content_refusals` or
   the contact stamp. `StaleObservation`, `ObservationTimeMismatch` and `UncertainAcquisition`
   remain content refusals.
1. **a2's `OnlyASynchronisedClockOnAWallPolicyMapsYet` is now
   `ASynchronisedClockMapsOnBothTimelines`.** A synchronised device on an `actor_mapped` predicate
   now commits. a2's deviation 1 is closed.

### Limits carried forward

- **Dispatch of fresh heartbeats and reports** is still `UnsupportedKind` until I3-3c1 and I3-3d,
  and so are their step-4 floors.
- **Jumps in the host's wall-minus-steady offset** are I3-3b2's. A synchronised `actor_mapped`
  mapping keeps the offset it was minted with.
- **The adapter step in the fuzzer**, owed since a2, is still owed. Part A's fuzzer perturbs the
  mapping that reaches `observe`.
- **Traceability.** b1 closes 3.2-7 (design 13.3), recorded at M2 acceptance under decisions 0.1.

### Suite results

`make -j$(nproc)` and `make vagent_actor_test` exited 0 with no warning in project code; touched C++
is clang-format 19.1.7 clean; `make lint` (with `tools/check-counted-sites.py`) and
`tools/check-translator-coverage.py` exit 0. Every suite ran headless with XDG under `build/xdg`.

| Suite                    | Part A (`de5887cd`) | Part B (this commit)                                             |
| ------------------------ | ------------------- | ---------------------------------------------------------------- |
| `vagent_actor_test`      | 1,149 passed        | 1,170 passed; loopback $u_0$ 38 µs                               |
| `xuzz_test`              | 3,325 passed        | 3,346 passed; loopback $u_0$ 34 µs                               |
| `gleditor_test`          | 830 passed          | 830 passed                                                       |
| `zigzag_test`            | 256 passed          | 256 passed                                                       |
| `fuzz_epistemic_ingress` | 191 runs in 60 s    | 383 runs in 123 s, seed 1, no crash (`alloc_dealloc_mismatch=0`) |

## I3-3b2: the lineage of segments and jump invalidation

Source baseline: `5e5cfe42`. Authority: I3-3D revision 2.1, sections 4.4 and 4.5, 8 (the
`agent.clock_lineage` row), 9.1 (the b2 rows) and 13.4. A Sonnet implementation agent built it from
the lead's written decisions. The lead reviewed the host detection and the invalidation, formatted
one line, and ran every gate. Paths are relative to `apps/common/xanadu/vagent/runtime/` unless they
start with `tests/` or `design/`.

### What changed

- **The lineage** (new `epistemic_emit_clock.cpp`, 380 lines, all IR).
  - An `EpistemicClockLineage` record on the agent's `d.epistemic` rank holds a `segments` list.
    Each segment is `{instance, start_steady, anchor_steady, anchor_wall, anchor_sync}`, and the two
    wall fields are absent while the wall clock is unsynchronised.
  - At most `clock_lineage` segments are kept; the oldest is evicted past the bound.
  - `emitRtClockNote` applies the segment rule of 4.4 on every committed ingestion while
    synchronised (`compiler.cpp`, `callClockNoteIfPresent`). A step within
    $\sigma_\text{old} + \sigma_\text{new} + 10^{-6}\rho_s\Delta s$ moves the anchor in place, and
    anything larger appends a segment.
  - The first bind of an instance queues that instance's first segment (`bindSource` →
    `startLineageLocked`).
  - The host's $w$, $s$ and $\sigma$ reach the turn as `$turn.clock`.
- **`rtClockRebase(instance, t)`** (`emitRtClockRebase`). It returns $\Delta$ and $u_\Delta$ against
  the current segment, and fails for an unanchored segment, or one that is no longer in the lineage.
  Nothing calls it in production; I4-6 will.
  - Tests run the IR itself through `requestClockRebase` and `clockRebaseResult`, a read-only
    control turn of the new `clockEntry` that is rolled back after `TurnSpec::inspect` hands the
    host the turn record. That is a test and diagnostic surface, not an API for I4.
- **Host detection** (`agent_executor_clock.cpp`, `checkClock` and `checkClockLocked`).
  - The executor tests the wall-minus-steady offset against its host anchor under the ingress mutex.
    A NaN counts as a jump.
  - It runs first in `observe`, at the top of each `pumpUntilIdle` round and in `tick`. That is the
    nearest the tree has to I3-3c1's timer wake.
  - A jump bumps a generation, queues a segment note for every arbitrating actor, and logs INFO.
    Without a synchronised wall clock nothing is detected (4.4's residual, Q10).
- **Invalidation** (`epistemic_adapter_clock.cpp`, `ClockMappingTable::invalidateSteady`). The
  adapter's `followClock` runs first in every ingest.
  - When the generation has moved, paired mappings lose their steady side, so the next message
    refuses `UnknownClockMapping` and pairs.
  - Synchronised compositions are re-minted at the next version.
  - Wall mappings are untouched.
  - `EpistemicAdapter::clockPending` is the time a pairing's mapping was dropped. It is cleared by
    the completed pairing or by an unbind.
- **Translation.**
  - `agent.clock_lineage` is registered Carried and Carried.
  - `agentRankRecords` admits one well-formed lineage beside the audience and refuses a malformed or
    repeated one as `StateInconsistent` (new `epistemic_translate_clock.cpp`).
  - The copier's pass 0 and the digest carry it.
  - `distinctTextBytes` now counts agent-rank records, which the audience had been missing since a2.
- **Settings.** `clock_lineage` (8, 2 to 64) and `steady_drift_ppm` (200, 0 to 10000). The executor
  also reads `wall_sync_uncertainty_ms`, the same key the adapter reads.
- **Tests.**
  - New `tests/xuzz/vagent_epistemic_lineage_test.cpp`, 22 cases, driving the executor with a clock
    whose wall and steady parts move independently.
  - Three existing tests price the lineage's cells: the shape test, the cell-ceiling test and the
    health admission test.

### Design tests (13.4)

| Test                                                                        | Covered                                                                                                                                                                                                        |
| --------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| a rebase across a resume lands within its bound                             | yes                                                                                                                                                                                                            |
| a suspend between a record and the rebase rebases it by its length          | yes (wall stepped, steady not)                                                                                                                                                                                 |
| a suspend on an agent with only steady-basis predicates (N1)                | yes: detected at the first `observe`; paired refuses, pairs once and resumes; synchronised commits under a higher version; no pre-suspend mapping commits; `R`, `N` unchanged; `clockPending` set then cleared |
| … a pairing that misses the heartbeat deadline sets `silent` (`clock`)      | **no**: the silence state machine and the timer turn are I3-3c1's                                                                                                                                              |
| a jump found by a timer wake alone appends the segment                      | yes, by a pump with no message                                                                                                                                                                                 |
| a wall step under synchronisation starts a segment                          | yes                                                                                                                                                                                                            |
| an unsynchronised anchor fails the rebase; an evicted segment fails it      | yes                                                                                                                                                                                                            |
| no path re-maps a record                                                    | yes                                                                                                                                                                                                            |
| U-19: a latched source resumed with no anchor, paired and fed stays latched | yes                                                                                                                                                                                                            |
| populated resume and upgrade                                                | yes, plus a malformed-lineage resume refusal                                                                                                                                                                   |

### Measurements

- **The lineage's cells.** The record is 3 cells, plus 11 per anchored segment or 7 per unanchored
  one: 91 cells at the default bound of 8. Design 12 estimated about 99 with the audience's 3, and
  the measured total is 94. An agent holds 14 more cells than before at its first segment.
- **Line counts.** About 1,126 lines of source against the design's 1,100. The executor is at +49 of
  its 150 and `compiler.cpp` at +10 of its 80.

### Deviations and readings

1. **`clockPending` lives on `EpistemicAdapter`, not `SourceHealth`.** The adapter owns the mappings
   it describes.
1. **The `clock` silence cause and the timer turn are deferred to I3-3c1**, which builds the silence
   state machine. The pump stands in for the timer wake.
1. **An instance's first segment starts at steady time 0.0.** If it started at the first note, a
   reading acquired just before the bind would fall in no segment, and its rebase would fail.
1. **An unanchored current segment gets a new segment at the first synchronised commit**, rather
   than gaining an anchor in place. This errs toward refusing a rebase.
1. **A reading at or below the current anchor's steady time changes nothing.** Control items run
   ahead of data, so a reading queued before a jump must not start a bogus segment.
1. **The host anchor rolls on every reading**, mirroring the arena's in-place update. It is kept
   while the wall clock is unsynchronised, so a jump during that stretch is still caught when
   synchronisation returns.
1. **Segment notes for an actor whose admission is closed wait in `lineageOwed`** until it reopens.
   Otherwise a post could land between an upgrade's count of the post box and its swap.
1. **No reserve is kept for a segment appended at the cell ceiling.** Such a segment can make that
   one ingestion refuse `EpistemicBudget`.
1. **The translator reads a stored Int64 as a number**, because a checkpoint retypes whole-valued
   doubles. An absent `d.step` dimension means no link.

### Limits carried forward

- **The adapter step in the fuzzer** is still owed.
- **Q10, `CLOCK_BOOTTIME`, is unbuilt.** The owner approved it (decisions 0.2), but no slice is
  assigned to it. Without a synchronised wall clock a suspend stays invisible.
- **Traceability.** b2 closes U-17, U-19, 3.2-6, 3.2-8, 8.2-5d and 8.2-R3c (design 13.4), recorded
  at M2 acceptance.

### Suite results

`make -j$(nproc)` and `make vagent_actor_test` exited 0 with no warning in project code; touched C++
is clang-format 19.1.7 clean; `make lint` (with `tools/check-counted-sites.py`) and
`tools/check-translator-coverage.py` exit 0. Every suite ran headless with XDG under `build/xdg`.

| Suite                    | Result                                                                   |
| ------------------------ | ------------------------------------------------------------------------ |
| `vagent_actor_test`      | 1,192 passed                                                             |
| `xuzz_test`              | 3,368 passed                                                             |
| `gleditor_test`          | 830 passed                                                               |
| `zigzag_test`            | 256 passed                                                               |
| `fuzz_epistemic_ingress` | 311 runs in 125 s, seed 1, no crash, with `alloc_dealloc_mismatch=0` set |

## I3-3c1: heartbeats, silence and the timer wake

Source baseline: `77175afa`. Authority: I3-3D revision 2.1, sections 4.5 (the `clock` cause,
deferred from b2), 5.1 to 5.4, 7, 8 (the c1 rows), 9.1 (the c1 rows) and 13.5. Section 13.5 says "as
in revision 1", and revision 1 is not in the tree, so the slice was built from those sections. A
Sonnet implementation agent built it from the lead's written decisions. The lead reviewed the
simulated-clock change and ran every gate. Paths are relative to
`apps/common/xanadu/vagent/runtime/` unless they start with `tests/` or `design/`.

### What changed

- **Expectations.**
  - `SourceBinding` gains `heartbeat` and a per-predicate `data` map, and `EpistemicSourceGrant`
    gains `heartbeat` and `data`.
  - Every duration, the lifetime included, must be at least `heartbeat_floor_ms`. Both
    `EpistemicAdapter::bind` and `bindSource` refuse `InvalidBinding` otherwise (S-13b).
  - A source's heartbeat is the smallest among its live bindings.
- **Arena state** (new `epistemic_emit_liveness.cpp`, all IR, and `epistemic_abi_liveness.hpp`).
  - Profiles gain `silent`, `silent_since`, `silent_cause` and `liveness_instance`. Streams gain
    `received` and `stale`.
  - A commit writes the stamps and clears `stale` and `silent`. `last_contact` is now written for
    relayed copies too (5.1).
  - The I3-2 reset clears every flag and both stamps, and the deadline restarts from the reset.
  - `wouldChangeHealth` counts a silent or stale source as a change for a reset.
- **Heartbeats.** A heartbeat that verified and passed step 4 and the step-6 freshness bound is
  fresh. The adapter calls `AgentExecutor::noteFresh`, then `noteSettled`, which raises the floor,
  and returns a receipt with no event ID.
  - `noteFresh` re-arms the deadline. It writes the arena only on the SILENT-to-LIVE transition.
  - A heartbeat that is not fresh refreshes nothing.
  - Health reports stay `UnsupportedKind` until I3-3d.
- **The timer** (new `agent_executor_liveness.{hpp,cpp}`).
  - `LivenessHeap` is indexed: one entry per (pid, principal, optional stream), updated in place.
  - It is armed at bind, on each fresh message and on each commit (streams). After a resume it is
    armed from the arena's rebased stamps.
  - `tick`, and so `advanceSimulatedTime`, collects due entries into `liveness` control items.
    `earliestDeadline` includes the heap's head.
  - The liveness turn sets a flag only if no newer stamp is in the arena, so a commit that races the
    timer wins.
  - The cause is `clock` while the adapter reports a dropped mapping through `noteClockPending`,
    otherwise `heartbeat`.
  - Latched sources arm nothing.
- **Health.** `SourceHealth` gains `silent`, `silentCause` and `staleStreams`. The flags never move
  `R` or `N`, never add a reason and never change the displayed state.
- **Resume.**
  - `profile.liveness` is now Carried on resume, and copier pass 4's clearing is removed.
    `profile.silence` and `stream.liveness` are registered.
  - `emitRtLivenessRebase` runs from the new instance's first clock turn and rebases each stamp to
    $t + \Delta - u_\Delta$.
  - A failed rebase, or stamps with no `liveness_instance`, sets `silent` with cause `rebase` at
    once (U-18, 8.2-R3d).
- **Sequence gaps.** `EpistemicAdapter::sequenceGaps(principal)` counts gaps above
  `sequence_gap_note` between an issuer's consecutive verified sequences, across all kinds (m4).
- **Settings.** `heartbeat_floor_ms` (100, 10 to 60000) and `sequence_gap_note` (64, 1 to 2^31). The
  executor and the adapter both read the floor.
- **Simulated time.** The executor's steady reads go through `steadyNow()`, which applies the
  simulated offset `advanceSimulatedTime` already applied to the wall clock. Simulated time
  therefore moves both clocks together and no longer looks like a jump. Real clocks are untouched.
- **Tests.**
  - New `tests/xuzz/vagent_epistemic_liveness_test.cpp`, 23 cases.
  - `Translate.LivenessFieldsAreCarriedByBothDispositions`.
  - Existing tests change where the rules changed:
    - fresh heartbeats now return a receipt (pairing and adapter tests);
    - relayed commits refresh contact (`ACommittedRelayedCopyRefreshesContactToo`);
    - a lifetime below the floor refuses at bind;
    - resumed stamps are carried and rebased, not cleared.

### Design tests (13.5, and b2's deferred case)

| Test                                                                     | Covered                                                                                                          |
| ------------------------------------------------------------------------ | ---------------------------------------------------------------------------------------------------------------- |
| the state machine: UNHEARD → SILENT, LIVE → SILENT → LIVE                | yes; no arena write across ten heartbeats while LIVE                                                             |
| heap size stays at most sources × streams under 100,000 heartbeats       | yes                                                                                                              |
| 128 sources due in one wake produce one control item per pid             | **partly**: 64 make one item, and 128 make two (deviation 1)                                                     |
| `data_ms = 1` refuses at bind                                            | yes, and any duration below the floor, at `bind` and `bindSource`                                                |
| a huge `clock_uncertainty` does not widen the freshness window           | yes                                                                                                              |
| a withheld heartbeat past the path bound does not revive a silent source | yes                                                                                                              |
| `stale` set and cleared; a commit racing the timer wins                  | yes                                                                                                              |
| flags move no `R` or `N` and no displayed state; reset clears them       | yes                                                                                                              |
| a latched source arms nothing                                            | yes                                                                                                              |
| b2's case: a pairing that misses the deadline sets `silent` (`clock`)    | yes; the next fresh message after pairing clears it                                                              |
| resume rebases conservatively; a failed rebase sets `silent` (`rebase`)  | yes: evicted, unanchored and shape-1 profiles; the first deadline comes from the rebased stamp; a latch survives |
| sequence gaps per issuer                                                 | yes                                                                                                              |
| populated resume and upgrade                                             | yes                                                                                                              |

### Measurements

- **Cells.** A profile at rest gains 2 cells (`liveness_instance`) and a stream 2 (`received`). A
  silent profile gains 6 more, once, and a stale stream 2. A profile that is both silent and stale
  measured +8, and repeating it adds nothing.
- **Line counts.** About 1,590 lines of source against the design's 1,300, mostly the heap's header
  and comments. The executor is at +51 of its 200 and `compiler.cpp` at +8 of its 100.

### Deviations and readings

1. **Not every wake fits one control item.** A turn's scratch is bounded at 32 KiB. A silence on an
   existing profile costs about 330 bytes, and one that creates the profile of a never-heard source
   about 3 KiB.
   - The host splits a wake's entries by estimated cost (`kLivenessItemBudgetBytes`,
     `kLivenessEntryBytes`, `kLivenessCreateBytes` in `epistemic_limits.hpp`). Up to 73 existing
     profiles fit in one item; 128 take two, and never-heard sources at least 16.
   - A failed turn undoes only its own chunk.
   - S-13c's purpose, bounded turns per wake rather than one per source, holds. Its letter, one item
     per pid, does not.
   - The alternative was to create profiles at bind, which would change what binding means for every
     existing test.
1. **An UNHEARD source's first silence creates its profile.** No profile exists before a reading.
   The item carries the binding's incarnation and `max_sources`, and a full principal budget ends
   that turn `EpistemicBudget`.
1. **A stream that has never committed is never stale.** It has no record to flag; the heartbeat
   covers the source.
1. **A completed pairing only clears `clockPending`.** The `clock` silence ends at the next fresh
   message.
1. **A profile with no stamps and no `liveness_instance` learns the instance**, rather than being
   marked `rebase`. Nothing exists to rebase. Stamps without an instance, or any failed rebase, take
   the `rebase` path, which also clears the unusable stamps.
1. **Liveness items are collected in `tick` only**, not in `pumpUntilIdle`. Simulated time now moves
   the steady clock as well as the wall clock (`steadyNow()`).
1. **Closed admission and unbinding.** A closed door re-arms a due entry one floor interval later
   instead of posting it. Unbinding the last binding erases the source's host liveness state, as
   `retireSource` does.
1. **Flags are written without an admission check.** An arena at its cell ceiling can exceed it by
   at most the flag cells above, per profile and stream.

### Limits carried forward

- **Health reports** (I3-3d) and freeze (I3-3c2) are next. `frozen` is not built.
- **The adapter step in the fuzzer** is still owed.
- **Q10** (`CLOCK_BOOTTIME`) is still unscheduled.
- **Traceability.** c1 closes U-18, 3.2-4, 5.1-20, 5.1-22, 8.2-4f and 8.2-R3d (design 13.5),
  recorded at M2 acceptance.

### Suite results

`make -j$(nproc)` and `make vagent_actor_test` exited 0 with no warning in project code; touched C++
is clang-format 19.1.7 clean; `make lint` (with `tools/check-counted-sites.py`) and
`tools/check-translator-coverage.py` exit 0. Every suite ran headless with XDG under `build/xdg`.

| Suite                    | Result                                                                   |
| ------------------------ | ------------------------------------------------------------------------ |
| `vagent_actor_test`      | 1,215 passed                                                             |
| `xuzz_test`              | 3,391 passed                                                             |
| `gleditor_test`          | 830 passed                                                               |
| `zigzag_test`            | 256 passed                                                               |
| `fuzz_epistemic_ingress` | 193 runs in 154 s, seed 1, no crash, with `alloc_dealloc_mismatch=0` set |

## I3-3c2: freeze by declaration, and pruning

Source baseline: `b85396bc`. Authority: I3-3D revision 2.1, sections 5.5, 5.6, 7, 8 (the
`stream.freeze` row and host-state table), 9.1 (the c2 rows), 11, 12 and 13.6. Paths are relative to
`apps/common/xanadu/vagent/runtime/` unless they start with `tests/`, `tools/` or `design/`.

### What changed

- **Freeze expectations and validation.**
  - `SourceBinding` gains `freeze` (`std::map<std::string, FreezeExpectation>` with `window` and
    `minChange`), and `EpistemicSourceGrant` gains paired optional `freezeWindow` and
    `freezeMinChange`.
  - Both `EpistemicAdapter::bind` and `AgentExecutor::bindSource` refuse `InvalidBinding` when
    `freezeWindow < heartbeat_floor_ms` (S-13b), when `freezeMinChange` is non-positive or
    non-finite, when only one of the pair is set, or when the adapter's `freeze` map names an
    unknown predicate.
- **Excitation declarations and timer wake** (`agent_executor_liveness.{hpp,cpp}`,
  `epistemic_abi_liveness.hpp`).
  - `AgentExecutor::declareExcitation(pid, predicate, from, until)` records the declaration in host
    memory (`ExcitationStatus`, queried via `excitationStatus`), refuses `until <= from` with
    `InvalidHealthRequest` and non-arbitrated predicates with `NotArbitrated`, and refuses an
    oversized excited group (`kFreezeGroupBytes + N * kFreezeEntryBytes > kLivenessItemBudgetBytes`)
    with `IngressBackpressure` without splitting.
  - `LivenessKey` gains `Unfreeze` and `FreezeCheck` kinds. At `from + window` and every window
    through `until`, `collectLiveness` posts one `$turn.freeze_check` control item per declaration;
    if additional bindings push a declaration over budget before its wake, it marks `oversized` and
    skips without splitting.
  - `finishFreezeCheck` reads the committed turn's inspected `$turn.freeze_check`, updates
    `ExcitationStatus`, logs a WARN when `unconfirmed`, and arms `Unfreeze` timers on flagged
    streams at their committed `frozen_until`.
- **Arena freeze routines** (new `epistemic_emit_freeze.cpp`, `epistemic_emit_clock.cpp`,
  `epistemic_emit_liveness.cpp`, `compiler.cpp`).
  - `emitRtFreezeCheck` runs in one pass per excited stream over `profile + d.clone`, stepping
    positionally from `kObsProfile` along `kObservationOrder` and walking the short unordered tail
    once. It tracks `(first, min, max)` per non-key Float slot (using the exact identity
    $\max_i |v_i - v_0| = \max(\max_i v_i - v_0, v_0 - \min_i v_i)$), evaluates streams with at
    least `freeze_min_readings` readings in `[window_start, window_end]`, applies the majority guard
    (`evaluated >= 2 && candidates >= evaluated * freeze_majority`), and either marks `unconfirmed`
    with zero flags or sets `stream.frozen = true` and `stream.frozen_until = max(existing, until)`.
  - `emitFreezeClearOnMovement` runs inline in `emitObserve` before retiring the previous current
    record: movement $\ge$ `freeze_min_change` clears `stream.frozen` and `stream.frozen_until`, and
    `livenessCommittedLocked` removes the stream's `Unfreeze` timer.
  - `emitRtLivenessTurn` handles `kLivenessKindUnfreeze`, guarding against premature clears when
    `frozen_until > now` or a later overlapping excitation extended `frozen_until`.
  - `emitRtLivenessReset` clears `stream.frozen` and `stream.frozen_until`, and `wouldChangeHealth`
    treats a frozen-only NOMINAL source as a change for `Reset`.
  - `readSourceHealth` / `readLivenessHealth` expose `SourceHealth::frozenStreams`,
    `SourceHealth::frozen` (true if any stream is frozen or any live `device`-origin reason carries
    `kReasonFreeze = true`), and `HealthReason::freeze`. Neither flag moves `R`, `N` or `state`.
- **Inactive profile pruning** (`epistemic_emit_freeze.cpp`, `agent_executor_liveness.cpp`,
  `compiler.cpp`).
  - When live non-retired profiles reach `max_sources` for a new principal, `prepareIngestTurn`
    attaches `$turn.ingest.bound` and inspects the turn.
  - `emitRtPruneProfile` selects among live, unbound, silent-or-never-heard, NOMINAL (via
    `rtHealth_`), unpinned profiles: oldest `last_receive` wins (never-heard beats heard), with ties
    broken by lexicographical principal text (`OpcodeKind::Value` whole-text slice, surviving
    checkpoint retyping).
  - The chosen profile is retired in the same turn via `rtSourceDrop_` with `retire`, clearing
    `dedup` and `streams`, settling `-pred` in `rtSettle_`, and preserving the tombstone and
    incarnation floor. `finishIngestPrune` updates host floors and liveness state only after commit,
    so a refused ingestion rolls back atomically.
- **Resume and upgrade** (`epistemic_translate_registry.cpp`, `epistemic_emit_liveness.cpp`).
  - `stream.freeze` (`frozen`, `frozen_until`) is registered Carried/Carried at shape version 1 with
    `populateStreamFreeze`, and `kReasonFreeze` is registered under `profile.reasons`.
  - `emitRtLivenessRebase` rebases `stream.frozen_until` conservatively (`t + delta - u`), and
    `rearmFromArena` re-arms `Unfreeze` timers on the resumed host. A failed rebase clears both
    `frozen` and `frozen_until` alongside the unusable stamps.
- **Settings** (`system_docs.{hpp,cpp}`, `epistemic_limits.hpp`, `agent_executor.cpp`).
  - `vagent.epistemic.freeze_min_readings` (default `8`, range `2` to `4096`) and
    `vagent.epistemic.freeze_majority` (default `0.5`, range `0.1` to `1.0`), validated in
    `EpistemicLimits::validate()`.
- **C++ vs. Vortex split (design 11).** Host C++ holds only excitation declarations, the deadline
  heap, `FreezeCheck` / `Unfreeze` scheduling, `$turn.ingest.bound` attachment, and post-commit host
  mirror updates. All arena state transitions—window evaluation, majority guard, `stream.frozen` /
  `stream.frozen_until`, clear-on-movement, rebase/clear, and prune victim selection and
  retirement—run as atomic Vortex IR in `epistemic_emit_freeze.cpp` and
  `epistemic_emit_liveness.cpp`.
- **Tests.**
  - New `tests/xuzz/vagent_epistemic_freeze_test.cpp` (20 cases).
  - `Translate.FreezeFieldsAreCarriedByBothDispositions` in
    `tests/xuzz/vagent_epistemic_translate_test.cpp`.
  - Freeze default settings and `EpistemicLimits::validate()` boundary checks in
    `tests/xuzz/system_docs_test.cpp`.

### Design tests (13.6, 8 and 12)

| Test                                                                                | Covered                                                                                                  |
| ----------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------- |
| failed-actuator majority (ML M3): 4 constant sources; 0 frozen, `unconfirmed`       | yes, plus boundary cases: 2/4 (`0.5 >= 0.5`) `unconfirmed` and 1/4 (`0.25 < 0.5`) 1 flagged              |
| one stuck among four moving is flagged; `R`, `N`, state unchanged                   | yes                                                                                                      |
| single excited constant stream (`evaluated == 1`) flagged and expires               | yes                                                                                                      |
| below `freeze_min_readings` not evaluated or flagged                                | yes (`freeze_min_readings - 1 = 7`)                                                                      |
| excitation `frozen` expires at `until + window`; overlapping extends `frozen_until` | yes (`until + window - 1 ms` still frozen, clears at `until + window`; stale earlier `Unfreeze` ignored) |
| clear-on-movement (`< min_change` stays, `>= min_change` clears and drops timer)    | yes                                                                                                      |
| operator `Reset` on frozen-only NOMINAL source clears `frozen` (not `NoChange`)     | yes                                                                                                      |
| window shorter than dead time documented (all-lagging and single-lagging)           | yes                                                                                                      |
| binding and declaration validation (S-13b, unpaired, NaN, unknown pred, oversized)  | yes, at both `EpistemicAdapter::bind` and `AgentExecutor::bindSource`, plus pre- and post-bind oversize  |
| telemetry `freeze` reason clears only on `Reset`, not movement or excitation expiry | yes                                                                                                      |
| pruning eligibility (skips bound, DEGRADED, SUSPECT, FAULTED, pinned, live)         | yes, plus `EpistemicBudget` when none eligible                                                           |
| pruning victim order (oldest `last_receive`, never-heard beats heard, lex ties)     | yes, including numeric-looking 64-hex tokens (`1e99` vs `2000`, `1000` vs `1e02`, `0009` vs `0010`)      |
| pruned tombstone (`retired`, `dedup`/`streams` cleared, `-pred`, incarnation floor) | yes, plus atomic rollback when the new observation refuses `EpistemicBudget`                             |
| populated resume & upgrade parity + live `frozen_until` rebase and failed rebase    | yes (`FreezeFieldsAreCarriedByBothDispositions` + two live resume tests)                                 |
| 128-stream `freeze_check` commits within turn grant                                 | yes (`Benchmark128StreamsFreezeCheckCommitsWithinGrant`)                                                 |

### Measurements

- **Per-stream cells.** Freezing a stream adds `+4` cells (`frozen` and `frozen_until`, two cells
  each). After unfreezing, `callClearField` detaches `frozen_until`'s value cell while keeping its
  field-name cell and `frozen = false`, leaving `+3` cells per previously frozen stream.
- **128-stream `freeze_check` (section 12).** `Benchmark128StreamsFreezeCheckCommitsWithinGrant`
  (128 continuous sources × 8 readings, single `freeze_check` turn):
  - **973,694 VM cycles** (well within the 10,000,000 instruction/work grant),
  - **6,340 arena slots**,
  - **1,365 ms** wall latency under host load average ~37, committing in one turn with no
    `TurnExhausted` and no scratch overflow.
- **Full-budget checkpoint and resume.** Both
  `VagentEpistemicResume.AFullEpistemicBudgetStillCheckpoints` and
  `Translate.AFullBudgetResumesWithinThePeakAndNotInPlace` (`cells=22218`, `resume_charges=329866`,
  `14.85/cell`) pass.
- **File growth and line counts.**
  - `compiler.cpp`: `+15 / -3` (**+12 net**, within the 100-line ceiling).
  - `agent_executor.cpp`: `+41 / -12` (**+29 net**, within the 400-line ceiling).
  - Total source additions across `apps/`: ~1,560 net lines (`epistemic_emit_freeze.cpp` 753 lines,
    `agent_executor_liveness.cpp` +424 net, plus ABI, adapter, limits, registry and system docs)
    against the design's 800-line estimate, reflecting the single-pass positional IR and the full
    host excitation/pruning hooks.

### Deviations and readings

1. **Single-pass positional `emitRtFreezeCheck` fixed 128-stream work-budget exhaustion.** The
   initial two-pass `rtFind_`-per-field implementation exhausted the 10M arena work budget at
   452,529 VM cycles on 128 streams × 8 readings. Rewriting `emitRtFreezeCheck` to step positionally
   from `kObsProfile` along `kObservationOrder`, walk the short unordered tail once, and compute
   `(first, min, max)` in one pass brought 128×8 cleanly within budget (973,694 cycles, committed).
1. **Unlabelled `Nop` jump targets in `compiler_gen.hpp`.** Adding `emitRtFreezeCheck` and
   `emitRtPruneProfile` pushed the compiled arbitrating program's repeated `"L"` debug labels over
   the 32 KiB upgrade scratch cap on `Translate.ResumeAndUpgradeAgreeOverRandomIngestion` seed 8.
   Dropping the redundant `"L"` text from `newLabel()` (`mkOp(OpcodeKind::Nop)`) recovered ~2 KiB of
   scratch with zero semantic change while preserving `AFullBudgetResumesWithinThePeakAndNotInPlace`
   unchanged.
1. **Fresh timestamps in the two full-budget wall-clock tests.** Under heavy CPU load (load average
   ~37–46), `AFullEpistemicBudgetStillCheckpoints` and
   `AFullBudgetResumesWithinThePeakAndNotInPlace` took > 10 s to ingest ~280 observations, so
   readings stamped from `SetUp()`'s `base - 5.0` hit `MessageExpired` before reaching the cell
   ceiling. Refreshing each reading against `wallSeconds() - 1.0 + 0.01 * i` makes both tests
   deterministic under load.
1. **New `epistemic_emit_freeze.cpp` instead of growing `epistemic_emit_health.cpp`.** Section 13.6
   named `epistemic_emit_health.cpp` and `agent_executor_clock.cpp`; putting the freeze/prune IR in
   its own `epistemic_emit_freeze.cpp` and host hooks beside liveness in
   `agent_executor_liveness.cpp` keeps each subsystem self-contained.

### Limits carried forward

- **Upgrade scratch headroom for I3-3d.** `mkOp` still interns repeated opcode debug labels (`"pt"`,
  `"rd"`, `"mv"`, etc.) per opcode cell, consuming ~27 KiB of the 32 KiB upgrade scratch cap on
  arbitrating programs. I3-3d will likely need label-span deduplication in `Gen::mkOp` (and an owner
  decision on `AFullBudgetResumesWithinThePeakAndNotInPlace`'s in-place refusal check).
- **Sensor health reports** (`deviceReportEntry`, vocabulary, three origin bounds, report rate) are
  I3-3d's. Telemetry `freeze` reasons are read and cleared by `Reset` in c2, and written by d.
- **The adapter step in the fuzzer** and **Q10 (`CLOCK_BOOTTIME`)** remain open.
- **Traceability.** c2 closes 5.1-21 and 2.2-6 in part (design 13.6), recorded at M2 acceptance.

### Suite results

`make -j$(nproc) vagent_actor_test xuzz_test` exited 0 with no warning in project code; all 25
touched/added C++ files pass `clang-format-19 --style=file --dry-run --Werror`;
`make test/translator-coverage` and `python3 tools/check-counted-sites.py` exit 0. Every suite ran
headless with XDG under `build/xdg`.

| Suite                                                                    | Result                                        |
| ------------------------------------------------------------------------ | --------------------------------------------- |
| `make -j$(nproc) test/vagent-actor`                                      | 1,634 passed                                  |
| `xuzz_test` (`*Epistemic*:*Liveness*:*Translate*:*Health*:*SystemDocs*`) | 465 passed                                    |
| `make test/translator-coverage`                                          | exit 0                                        |
| `python3 tools/check-counted-sites.py`                                   | exit 0                                        |
| `clang-format-19 --style=file --dry-run --Werror`                        | exit 0 across all 25 modified/added C++ files |

## I3-3d: sensor health reports

Source baseline: `be175e91`. Authority: I3-3D revision 2.1, sections 6, 6.1, 6.2, 8 (the
`profile.report_floor` and `profile.reasons` rows and host-state table), 9.1 (the d rows), 10 (the d
rows), 11, 12 and 13.7. Paths are relative to `apps/common/xanadu/vagent/runtime/` unless they start
with `tests/`, `tools/`, `apps/` or `design/`.

### What changed

- **Vocabulary, rate limiting, and host dispatch** (new `agent_executor_reports.cpp`, 365 lines;
  `epistemic_health.hpp`, `epistemic_adapter.cpp`, `agent_executor.{hpp,cpp}`).
  - `AgentExecutor::setReportVocabulary` installs the actor-wide `ReportVocabulary` (A19), refusing
    invalid or duplicate codes with `InvalidHealthCode` and unknown actors with `UnknownActor`. Kept
    across upgrade; lost on stop or resume.
  - `EpistemicAdapter::State::healthReport` runs step 6 (`classifyMappedSent`, same path-lateness
    and `expires` checks as heartbeats), logs step-6 refusals via `logReportRefusal` without
    charging or counting, refreshes liveness on pass (`noteFresh`), queues the report via
    `submitDeviceReport`, and notes the header in step 4's `reportFloor` only after commit (so
    retryable `ReportRateLimited` resends pass step 4 unchanged).
  - `submitDeviceReport` validates the principal, incarnation, binding, vocabulary code, and
    `vagent.epistemic.report_interval_ms` rate limit (S-11, re-checked at `deliverDeviceReport` for
    burst-queued items). Refusals (`InvalidHealthCode`, `ReportRateLimited` as `Retryable`) are
    logged in the outcome log and never charged or counted.
  - Committed reports invoke `healthAuditSink_` with `deviceKind` (`device_raise`, `device_clear`,
    `device_isolate`), `issuer == principal`, and empty `grantId`. An isolating `fail` settles
    `-pred`, updates the host latch cache, and cancels liveness timers.
- **Arena `deviceReportEntry` and IR compaction** (new `epistemic_emit_reports.cpp`, 389 lines;
  `epistemic_emit_health.cpp`, `compiler_gen.hpp`, `compiler.cpp`, `program.cpp`,
  `runtime_abi.hpp`).
  - `deviceReportEntry` reads `$turn.report` alone (never `$turn.health`, no grant), enforces
    incarnation and `profile.report_floor` (refusing `StaleSequence` at or below the floor; absent
    floor allows 0), and advances `report_floor` only on commit.
  - `raise` adds `{kind, code, origin: device}` (plus `freeze: true` when the vocabulary marks
    `freeze`), unique by `(kind, code, origin)` (`NoChange` if held), bounded by `Rd` without
    eviction (`HealthReasonsFull`). `clear` removes `device`-origin reasons with that code only
    (`NoChange` if absent). `fail` with `isolates = true` latches `FAULTED` via the shared
    `rtIsolateBody_` routine (5.1-16); `fail` with `isolates = false` raises a `suspect` reason
    without latching.
  - Committed reports emit `device_raise`, `device_clear`, or `device_isolate` audit entries with
    `issuer == principal` and no `grant` field, F28-merge `device_raise`/`device_clear` in place
    (never `device_isolate`), and evict only device entries at bound `A` (dropping the new device
    audit entry while keeping the state change when `A` is full of operator entries).
  - Shared internal IR helpers (`rtIsolateBody_`, `rtListRemove_`, `rtProfileFind_`,
    `rtEnsureList_`, `rtFieldIs_`, `rtListCount_`, `rtAuditMerge_`, `rtHealthCells_`,
    `rtExpm1Series_`) extracted in `epistemic_emit_health.cpp` and stripped per-opcode debug labels
    reduced launch arena slots from 48,096 to 40,712 despite adding `deviceReportEntry`.
- **Three per-origin reason bounds and operator `Clear` by origin** (`epistemic_abi_health.hpp`,
  `epistemic_emit_health.cpp`, `agent_executor_health.{hpp,cpp}`, `health_grants.{hpp,cpp}`).
  - Reasons are bounded independently per origin (A21, ML M2): operator at `R - 1`, device at `Rd`,
    and evidence at `Re`, with `healthBound(R, Rd, Re, A) = 14 + 16(R - 1 + Rd + Re) + 20A` (`158`
    at defaults `3, 1, 1, 4`).
  - `Clear` gains `ClearOrigin::Operator` (default) and `ClearOrigin::Device` (A20). `Clear {}` and
    `Clear {code}` target operator reasons only (`Clear {code}` on a device or evidence reason
    refuses `NotOperatorReason`). `Clear {code, origin: device}` clears matching device reasons of
    any kind (`degraded` or `suspect`) and raises `profile.report_floor` to `highestVerified` (S-2);
    `Clear {std::nullopt, origin: device}` refuses `InvalidHealthRequest`.
  - Incarnation advance clears `profile.report_floor` (`compiler.cpp:3947`) so a new incarnation
    starts fresh.
- **Resume, upgrade, and settings** (`epistemic_translate.{hpp,cpp}`,
  `epistemic_translate_registry.cpp`, `epistemic_limits.hpp`, `apps/common/xanadu/system_docs.*`).
  - `profile.report_floor` is registered Carried/Carried at shape version 1 with
    `populateReportFloor`. `checkProfileValues` enforces the three per-origin bounds (`R - 1`, `Rd`,
    `Re`), accepts `origin: "evidence"`, and validates `health_cells` against `healthCellsOf`.
  - `defaultSettingSpecs()` gains `vagent.epistemic.health_device_reasons` (default `1`, range
    `1..8`), `vagent.epistemic.health_evidence_reasons` (default `1`, range `1..8`, provisional per
    Q8), and `vagent.epistemic.report_interval_ms` (default `1000`, range `0..3600000`), validated
    in `EpistemicLimits::validate()`.
- **C++ vs. Vortex split (design 11).** Host C++ holds only the signature/timeliness ingress
  boundary, vocabulary lookup, `report_interval_ms` rate limiter, `highestVerified` snapshot,
  post-commit latch cache/liveness updates, and audit sink notification. All durable state
  transitions—`report_floor` guard and monotonic raise, per-origin `Rd` and `R - 1` bounds, `device`
  reason raise/clear, shared `rtIsolateBody_` latching, F28 merge, device-only audit eviction, and
  `health_cells` recomputation—run as atomic Vortex IR in `epistemic_emit_reports.cpp` and
  `epistemic_emit_health.cpp`. No `std:` routine is added.
- **Tests.**
  - New `tests/xuzz/vagent_epistemic_report_test.cpp` (10 end-to-end cases covering the full §13.7,
    §6, §8, and §12 matrix).
  - `Translate.ReportFieldsAreCarriedByBothDispositions` in
    `tests/xuzz/vagent_epistemic_translate_test.cpp`.
  - `SystemDocsTest.EpistemicReportLimitsValidateBoundaries` and default checks in
    `tests/xuzz/system_docs_test.cpp`.
  - ABI pins for `healthBound(3, 1, 1, 4) == 158`, `kProfileReportFloor`, `kReasonOriginEvidence`,
    `kReasonFreeze`, `kHealthKindDevice*`, and `ReportRateLimited` (`Retryable`) in
    `tests/xuzz/vagent_epistemic_abi_test.cpp`.

### Design tests (13.7, 6, 8 and 12)

| Test                                                                                | Covered                                                                                                          |
| ----------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------- |
| vocabulary validation; `raise`, `clear`, non-isolating and isolating `fail`         | yes (`VocabularyValidationAndActionsRaiseClearFail`: unknown code, idempotent `NoChange`, `-at` settle, timers)  |
| withheld `fail` after `expires` or `max_path_lateness_ms` does not isolate (S-2)    | yes (`WithheldFailAfterExpiresOrPathBoundDoesNotIsolate`: `MessageExpired` and `LateDelivery`, supports intact)  |
| withheld `raise` does not renew a cleared warning by replay (S-2)                   | yes (`WithheldRaiseDoesNotRenewClearedWarningReplay`: step-4 `StaleSequence` with zero extra signature checks)   |
| withheld `raise` across operator `Clear {code, origin: device}` refused (S-2)       | yes (`WithheldRaiseAcrossOperatorClearRefusedByArenaFloorAndSurvivesTransfer`: arena `report_floor` + transfers) |
| three per-origin bounds (`R - 1`, `Rd`, `Re`) and coexisting evidence (ML M2, A21)  | yes (`ThreePerOriginBoundsSeparateAndEvidenceCoexists`: `HealthReasonsFull`, planted evidence, resume + upgrade) |
| `report_interval_ms` rate limit, retryable resend, burst queue, `0` disables (S-11) | yes (`ReportRateLimitRetryableBurstAndZeroDisables`: exact-byte resend commits after interval)                   |
| audit rules, F28 merge, and device-only eviction (§6.1)                             | yes (`AuditRulesRepeatMergeAndDeviceOnlyEviction`: no `grant`, never merges `device_isolate`, operator spared)   |
| latched source, relayed report, cross-principal, and estimator isolation (§6.2)     | yes (`LatchedSourceRelayAndSecurityBoundaries`: latched `raise`/`clear`, relay revives silence, `R`/`N` intact)  |
| telemetry `freeze` cleared only by device clear, operator clear, or reset (§5.5)    | yes (`TelemetryFreezeClearedOnlyByDeviceClearOpClearOrReset`: moving readings do not clear)                      |
| operator `Clear` by origin (A20)                                                    | yes (`OperatorClearByOriginRules`: `NotOperatorReason`, `InvalidHealthRequest`, `degraded` + `suspect` device)   |
| populated resume & upgrade parity at shape version 1 (§8)                           | yes (`Translate.ReportFieldsAreCarriedByBothDispositions`: `report_floor`, `freeze`, `evidence`, `device_*`)     |
| settings defaults, `EpistemicLimits::validate()`, and ABI pins                      | yes (`system_docs_test.cpp`, `vagent_epistemic_abi_test.cpp`)                                                    |
| translator coverage and counted-sites scripts list nothing uncovered                | yes (`make test/translator-coverage`, `tools/check-counted-sites.py`)                                            |

### Measurements

- **Health structure census (section 12).**
  - `HealthCellsFollowThePopulationWithinTheBound`: **129 of 158** cells at
    `R = 3, Rd = 1, Re = 1, A = 4` (`healthBound(3, 1, 1, 4) = 158`).
  - `ThreePerOriginBoundsSeparateAndEvidenceCoexists` (full 3-origin reason population: 2 operator +
    1 device + 1 evidence, plus `report_floor` and actions): **122 of 158** cells.
- **IR compaction and launch slots.** Extracting shared internal health/list/audit/series routines
  and removing repeated debug labels reduced an arbitrating agent's arena slots at launch from
  **48,096 to 40,712** (`-7,384` slots, `-15.4%`) while adding `deviceReportEntry`, recovering
  substantial upgrade-scratch headroom.
- **Full-budget checkpoint and resume.** Both
  `VagentEpistemicResume.AFullEpistemicBudgetStillCheckpoints` and
  `Translate.AFullBudgetResumesWithinThePeakAndNotInPlace` (`cells=22033`, `resume_charges=327105`,
  `14.85/cell`, reflecting `16 × 158 = 2,528` reserved health cells under the 24,576 ceiling) pass.
- **File growth and line counts.**
  - `compiler.cpp`: `+5 / -0` (**+5 net**, within the 100-line ceiling).
  - `agent_executor.cpp`: `+105 / -36` (**+69 net**, within the 400-line ceiling).
  - Total source additions across `apps/`: **1,544 net lines** (`agent_executor_reports.cpp` 365
    lines, `epistemic_emit_reports.cpp` 389 lines, plus ABI, adapter, health, limits, translation,
    and system docs) against the design's 1,100-line estimate, including the IR compaction refactor
    in `epistemic_emit_health.cpp`.

### Deviations and readings

1. **R3-2 health-bound capacity warning scoped to arbitrating agents.** Raising `healthBound` from
   142 to 158 (A21, `Re = 1`) pushed `128 × (158 + 48) = 26,368` above `vagent.epistemic.cells`
   (24,576) at the default settings. Emitting the R3-2 `GLEDITOR_LOG_WARN` unconditionally in
   `AgentExecutor`'s constructor broke `VagentCli` runs on non-arbitrating programs that assert
   clean CLI output. Moving that warning to `AgentExecutor::prepare()` (fired at most once per
   executor when `state.agent.healthEntry` is present) keeps non-arbitrating actors quiet while
   preserving the R3-2 warning for every arbitrating actor.
1. **New `agent_executor_reports.cpp` and `epistemic_emit_reports.cpp`.** Isolating host report
   dispatch and `deviceReportEntry` IR in dedicated translation units keeps `agent_executor.cpp`
   (+69 net) and `compiler.cpp` (+5 net) well within their growth ceilings.

### Limits carried forward

- **I3-3 closes.** All seven slices (`a1`, `a2`, `b1`, `b2`, `c1`, `c2`, `d`) have landed; `d`
  closes 4-19, 5.1-10, 5.1-16, and 7-4 (design 13.7), recorded at M2 acceptance.
- **W1 wiring** (`system://settings` record-group carrier for `SourceTable` and `ReportVocabulary`,
  gossip-to-`DurableRevocationRegistry::admit`, and user-guide I3-3 lines), **the adapter step in
  the fuzzer**, and **Q10 (`CLOCK_BOOTTIME`)** remain scheduled for W1 / M2.

### Suite results

`make -j$(nproc) vagent vagent_actor_test xuzz_test` exited 0 with no warning in project code; all
33 modified/added C++ files pass `clang-format-19 --style=file --dry-run --Werror`;
`make test/translator-coverage` and `python3 tools/check-counted-sites.py` exit 0. Every suite ran
headless with XDG under `build/xdg`.

| Suite                                                                                      | Result                                        |
| ------------------------------------------------------------------------------------------ | --------------------------------------------- |
| `make -j$(nproc) test/vagent-actor`                                                        | 1,645 passed                                  |
| `xuzz_test` (`*Epistemic*:*Liveness*:*Translate*:*Health*:*Freeze*:*Report*:*SystemDocs*`) | 512 passed                                    |
| `make test/translator-coverage`                                                            | exit 0                                        |
| `python3 tools/check-counted-sites.py`                                                     | exit 0                                        |
| `clang-format-19 --style=file --dry-run --Werror`                                          | exit 0 across all 33 modified/added C++ files |

## I3-3 M2 closeout: Q10 (`CLOCK_BOOTTIME`) and live-adapter fuzzer step

Source baseline: `6bc5cf9a`. Closes the two remaining M2 items carried across `I3-3a2..I3-3d` before
the M2 Milestone Review (SENS, SEC, ML).

### What changed

- **Q10 (`CLOCK_BOOTTIME` on Linux)** (`agent_executor.{hpp,cpp}`,
  `apps/common/xanadu/vagent/cluster/cluster_node.cpp`,
  `tests/xuzz/vagent_epistemic_lineage_test.cpp`).
  - Owner ruling ([decisions.md](decisions.md) section 0.2, 2026-11-06): the executor's steady clock
    is `CLOCK_BOOTTIME` on Linux; segments stay for wall steps and platforms without it.
  - `AgentClock::system().steady` now calls `clock_gettime(CLOCK_BOOTTIME, &ts)` on Linux
    (`#if defined(__linux__) && defined(CLOCK_BOOTTIME)`), falling back to
    `std::chrono::steady_clock` on non-Linux platforms or error.
  - `ClusterNode` delivers inbound messages to `MeshActorRuntime::receive` using
    `owner_.host_->executor().hostTime()` so monitor heartbeats share the `CLOCK_BOOTTIME` epoch
    with `AgentExecutor`.
  - Added `VagentEpistemicLineageSettings.SystemSteadyClockUsesBoottimeOnLinux` bracketing both
    `AgentClock::system().steady()` and `LocalHost::executor().hostTime().steady` against
    `clock_gettime(CLOCK_BOOTTIME, ...)`.
- **Live-adapter `ingest` step in `tests/fuzz/fuzz_epistemic_ingress.cpp`** (owed since `I3-3a2`).
  - Process-wide static `SignedFixtures` (two bound Ed25519 devices, one unbound key,
    `MerkleLedger`, loaded `DurableRevocationRegistry`, and `LedgerMasterKeys`) eliminate per-input
    keygen cost.
  - Lazy per-input `LiveAdapter` attaches `EpistemicAdapter` to the input's existing actor without
    launching extra actors, installs a `ReportVocabulary`, wires challenge and audit sinks, and sets
    tight bounds (`verifyPerPeer = kMinVerifyPerPeer`, `replayRing = 4`, `incarnationStep = 2`).
  - Cases 18 and 19 run a bounded burst (1 to 4 messages) exercising signed `observation`
    (synchronised and free clock, `Signed` and `Fixed` incarnation policies, direct and relayed
    peers), `heartbeat`, `health_report` (`raise`/`clear`/`fail`), `clock_pair` replies against
    captured challenges, raw/corrupted bytes, and exact-byte replays (triggering `settle()` and
    step-4 floors/rings).
  - Asserts `EpistemicView::violation()` clean, cell ceiling, non-pending outcomes after `pump()`,
    belief immutability on refusals (outside signed incarnation advance), and `(R, N)` weight
    immutability on heartbeats, clock pairs, and health reports.

### Suite and fuzzer results

| Suite / Check                                           | Result                                                                                                           |
| ------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------- |
| `make -j$(nproc) test/vagent-actor`                     | 1,646 passed (includes `SystemSteadyClockUsesBoottimeOnLinux`)                                                   |
| `make -j$(nproc) fuzz_epistemic_ingress`                | clean build (ASan + UBSan + libFuzzer, zero warnings)                                                            |
| `build/fuzz_epistemic_ingress` (seed 1, 60 s, headless) | 51 runs in 61 s, 0 crashes, `cov: 31740 ft: 71804` (+4,628 edges / +22,046 features over baseline `27112/49758`) |
| `make test/translator-coverage`                         | exit 0                                                                                                           |
| `python3 tools/check-counted-sites.py`                  | exit 0                                                                                                           |
| `clang-format-19 --style=file --dry-run --Werror`       | exit 0 across all 5 modified C++ files                                                                           |

Fuzzer smoke ran headless over `tests/fuzz/corpus/epistemic_ingress/` (writing mutated corpus to a
temporary directory so the repo corpus stays clean) with `ASAN_OPTIONS=alloc_dealloc_mismatch=0`
(the pre-existing Clang ASan + libstdc++ `std::stable_sort` workaround noted under `I3-3a1`). All
remaining `I3-3` follow-ups (`system://settings` record-group carrier, gossip-to-revocation wiring,
and user-guide `I3-3` lines) belong to `W1`.

## M2 Milestone Review & Acceptance

Milestone **M2** (`I3-3a1` `7bd7f874`, `I3-3a2` `114cd386`, `I3-3b1` `de5887cd` / `5e5cfe42`,
`I3-3b2` `77175afa`, `I3-3c1` `84c961d1`, `I3-3c2` `be175e91`, `I3-3d` `6bc5cf9a`, Q10
`CLOCK_BOOTTIME` + live-adapter fuzzer `45a270ef`, and review fixes `d47485c8`) is **Accepted** on
2026-12-14 under [decisions.md](decisions.md) section 0.1.

### Confirmation verdicts

| Persona / Gate | Verdict  | Summary                                                                                                            |
| -------------- | -------- | ------------------------------------------------------------------------------------------------------------------ |
| **SENS**       | **PASS** | `SENS-1` (BLOCKING), `SENS-2..5` (MAJOR), `SENS-6..8` (MINOR) — all closed in `d47485c8`                           |
| **SEC**        | **PASS** | `SEC-1..3` (BLOCKING), `SEC-4..7` (MAJOR), `SEC-8..9` (MINOR) — all closed in `d47485c8`                           |
| **ML Gate**    | **PASS** | `ML-1` (BLOCKING), `ML-2..3` (MAJOR), `ML-5..6` (MINOR) closed in `d47485c8`; `ML-4` accepted MINOR deferred to W1 |

### Findings and dispositions

| ID     | Severity | Finding                                                                                                            | Disposition                                                                                                                                      |
| ------ | -------- | ------------------------------------------------------------------------------------------------------------------ | ------------------------------------------------------------------------------------------------------------------------------------------------ |
| SEC-1  | BLOCKING | Spoofed unbound high-incarnation messages could poison step-4 `seen`, `highestVerified`, and `SILENT` state        | Closed (`d47485c8`): guard `seen`/`highestVerified`/liveness by bound incarnation (`vagent_epistemic_report_test.cpp`)                           |
| SEC-2  | BLOCKING | Stale-incarnation heartbeats/reports or invalid-code health reports could revive `SILENT` liveness                 | Closed (`d47485c8`): refresh liveness only on valid current-incarnation messages (`vagent_epistemic_report_test.cpp`)                            |
| SEC-3  | BLOCKING | Unbounded in-flight device health reports and `NoChange` reports bypassing S-11 rate limit and step-4 settle       | Closed (`d47485c8`): cap 1 in-flight/source and 16/actor; settle and throttle `NoChange` (`vagent_epistemic_report_test.cpp`)                    |
| SEC-4  | MAJOR    | `MerkleLedger::fromTsv` could fail open on malformed entries or mismatched Merkle root                             | Closed (`d47485c8`): throw on malformed records or root mismatch (`FromTsvThrowsOnMalformedOrMismatchedRoot`)                                    |
| SEC-5  | MAJOR    | Delegated observation mapped acquisition before certificate `notBefore` (§3.5) was not refused                     | Closed (`d47485c8`): propagate `VerifiedMessage::notBefore`; refuse uncounted `DelegationInvalid` (`vagent_epistemic_adapter_test.cpp`)          |
| SEC-6  | MAJOR    | `ClockMappingTable::invalidateSteady()` left pending pairing challenges live across steady-clock invalidation      | Closed (`d47485c8`): clear pending challenges on `invalidateSteady()` (`vagent_epistemic_pairing_test.cpp`)                                      |
| SEC-7  | MAJOR    | Step-4 `SignedVerifier::seen` keyed by `issuer` alone allowed cross-actor replay-window interference               | Closed (`d47485c8`): key `seen` and `forget` by `(audience, issuer)` (`vagent_epistemic_adapter_test.cpp`)                                       |
| SEC-8  | MINOR    | `StandardCryptoEngine::certificateFromDer` silently ignored >64-bit / unparseable X.509 serial numbers             | Closed (`d47485c8`): return `ValidationError::CorruptCertificate` (`standard_crypto_engine.cpp`)                                                 |
| SEC-9  | MINOR    | `apps/vagent/main.cpp` `runLineageFile` used `steady_clock::now()` instead of `AgentClock::system().steady()`      | Closed (`d47485c8`): use `AgentClock::system().steady()` for `CLOCK_BOOTTIME` consistency                                                        |
| SENS-1 | BLOCKING | Freeze-check IR across multiple continuous predicates / non-key Float slots could mis-evaluate movement            | Closed (`d47485c8`, with `ML-1`): fix slot indexing and per-predicate pass (`TwoContinuousPredicatesEvaluateMovementAndStuckWithoutFalseFreeze`) |
| SENS-2 | MAJOR    | Unbound/spoofed incarnation messages could corrupt liveness and `highestVerified`                                  | Closed (`d47485c8`, with `SEC-1`/`ML-6`): isolate by bound `(pid, principal, incarnation)`                                                       |
| SENS-3 | MAJOR    | `livenessBoundLocked` anchored resumed/rebound timers on `steadyNow()` instead of arena stamp, granting new grace  | Closed (`d47485c8`): anchor on arena stamp when present (`vagent_epistemic_liveness_test.cpp`)                                                   |
| SENS-4 | MAJOR    | Synchronised steady uncertainty/drift could understate uncertainty or fail to recover after `invalidateSteady()`   | Closed (`d47485c8`): reset/recover synchronised steady mapping cleanly (`vagent_epistemic_pairing_test.cpp`)                                     |
| SENS-5 | MAJOR    | Zero-steady-advance wall jump (`s == lastAs`) collapsed in place instead of recording a new clock segment          | Closed (`d47485c8`): strict `<` (`OpcodeKind::Lt`) in `emitRtClockNote` (`ZeroSteadyAdvanceWallJumpRecordsNewSegment`)                           |
| SENS-6 | MINOR    | `declareExcitation` did not warn when `freeze_min_readings > epistemic_history`                                    | Closed (`d47485c8`): emit `GLEDITOR_LOG_WARN` in `declareExcitation` (`agent_executor_liveness.cpp`)                                             |
| SENS-7 | MINOR    | Uncommitted liveness silent turn / unfreeze timer rollback could leave a frozen stream stranded                    | Closed (`d47485c8`): track `silentPrincipals` on `ClockTurn` and revert on non-commit                                                            |
| SENS-8 | MINOR    | `freeze_min_readings` default and setting notes misaligned with default `epistemic_history`                        | Closed (`d47485c8`, with `ML-2`): align default (`4`) and `system_docs.cpp` notes                                                                |
| ML-1   | BLOCKING | Multi-predicate / non-key Float slot movement evaluation in `emitRtFreezeCheck`                                    | Closed (`d47485c8`, with `SENS-1`): verified across keyed and keyless continuous predicates                                                      |
| ML-2   | MAJOR    | Default `freeze_min_readings` (`8`) exceeded default `epistemic_history` (`4`), starving single-key streams        | Closed (`d47485c8`): lower default to `4` (`DefaultFreezeMinReadingsWorksOutOfTheBoxWithDefaultHistory`)                                         |
| ML-3   | MAJOR    | Keyed streams evaluated movement across distinct keys instead of per key, masking stuck keys                       | Closed (`d47485c8`): per-key window evaluation (`KeyedStreamConstantPerKeyStillFlaggedAndSubThresholdKeysNotEvaluated`)                          |
| ML-4   | MINOR    | Document single-step movement threshold (`emitFreezeClearOnMovement` vs window span) for operators                 | Accepted MINOR: deferred to **W1** user guide (`docs/vagent-user-guide.md`)                                                                      |
| ML-5   | MINOR    | Floating-point rounding at exact `freeze_majority` boundary (e.g. `3/30 == 0.1`) could miss `unconfirmed`          | Closed (`d47485c8`): exact boundary check (`ExactThreeOfThirtyMajorityBoundaryTriggersUnconfirmed`)                                              |
| ML-6   | MINOR    | Incarnation advance carried prior incarnation's `highestVerified` into new incarnation's `report_floor` on `Clear` | Closed (`d47485c8`, with `SEC-1`/`SENS-2`): key `highestVerified` by `(pid, principal, incarnation)`                                             |
