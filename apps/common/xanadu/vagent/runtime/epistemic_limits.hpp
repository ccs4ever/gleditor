/**
 * @file epistemic_limits.hpp
 * @brief Shared P19 resource defaults and checked host configuration.
 */
#ifndef COMMON_XANADU_VAGENT_RUNTIME_EPISTEMIC_LIMITS_HPP
#define COMMON_XANADU_VAGENT_RUNTIME_EPISTEMIC_LIMITS_HPP

#include "common/xanadu/zigzag/manifold.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <numbers>
#include <string_view>
#include <utility>

namespace xanadu::vagent::runtime {

inline constexpr std::int64_t kDefaultEpistemicMaxSources    = 128;
inline constexpr std::int64_t kDefaultEpistemicMaxCandidates = 1024;
// A query frame nests record, list and field levels; 32 leaves room for a
// candidate list of scored records inside a result without admitting the
// unbounded recursion a hostile descriptor could request.
inline constexpr std::int64_t kDefaultEpistemicScopeDepth = 32;
// A query may call a ranked sub-query inside its callback; eight levels bound
// the saved caller continuations an actor can hold at once.
inline constexpr std::int64_t kDefaultEpistemicNestedScopes = 8;
// Checked ingestion (I3-1 design section 9). A record costs about 80 cells,
// so these defaults hold about 18 fully active principals in the cell budget.
inline constexpr std::int64_t kDefaultEpistemicHistory               = 4;
inline constexpr std::int64_t kDefaultEpistemicDedup                 = 16;
inline constexpr std::int64_t kDefaultEpistemicKeysPerSource         = 4;
inline constexpr std::int64_t kDefaultEpistemicIngressQueue          = 64;
inline constexpr std::int64_t kDefaultEpistemicIngressQueuePerSource = 8;
inline constexpr std::int64_t kDefaultEpistemicOutcomeLog            = 64;
/// A checkpoint encodes about two operations per epistemic cell, so this
/// stays under mesh.value.max_operations (65536) with the rest of the agent:
/// measured, 24k cells checkpoint and 32k do not.
inline constexpr std::int64_t kDefaultEpistemicCells = 24576;
/// About 20 ms of ingestion per wake at the measured 4.3k cycles a turn, so
/// a flooded actor cannot hold a shared pump for long.
inline constexpr std::int64_t kDefaultEpistemicIngestPerWake = 4;
/// Arena slots past which ingestion refuses ArenaExhausted. Slots are never
/// reused (excision is logical), so this bounds an actor's lifetime between
/// checkpoints: at about 250 slots an ingestion, 2^30 slots is about 50 days
/// at 1 Hz in aggregate. Half the ref space, below the ephemeral bit.
inline constexpr std::int64_t kDefaultEpistemicArenaSlots = std::int64_t{1}
                                                            << 30;

// Source health (I3-2 design section 3.3). The half-life is in counted events,
// not seconds: a slow source keeps its fraction through silence.
inline constexpr std::int64_t kDefaultEpistemicHealthHalfLife = 32;
inline constexpr std::int64_t kMaxEpistemicHealthHalfLife     = 1'000'000;
inline constexpr double kDefaultEpistemicSuspectFraction      = 0.25;
// The weight N at which the fraction starts to decide: N is 7.43 after eight
// events at the default half-life, so the ninth reading is the first that can
// read SUSPECT.
inline constexpr std::int64_t kDefaultEpistemicSuspectMinEvents = 8;
// As many refusals as the per-source queue share can hold at once.
inline constexpr std::int64_t kDefaultEpistemicHealthReplayRing  = 8;
inline constexpr std::int64_t kMaxEpistemicHealthReplayRing      = 4096;
inline constexpr std::int64_t kDefaultEpistemicHealthSequenceGap = 1024;
inline constexpr std::int64_t kMaxEpistemicHealthSequenceGap =
    std::numeric_limits<std::int32_t>::max();
// Health actions and queue bounds (2c1).
inline constexpr std::int64_t kDefaultEpistemicHealthPending         = 16;
inline constexpr std::int64_t kMaxEpistemicHealthPending             = 4096;
inline constexpr std::int64_t kDefaultEpistemicHealthPendingPerGrant = 2;
inline constexpr std::int64_t kDefaultEpistemicControlPerWake        = 32;
inline constexpr std::int64_t kMaxEpistemicControlPerWake = 1'000'000;
// Reasons and audit entries a profile keeps (2c2, I3-3d A21). Operator reasons
// are bounded by `R - 1`, separate from device (`Rd`) and evidence (`Re`)
// reasons so no origin can consume another's slots; the floor of `R` is 2 so
// an operator always holds at least one.
inline constexpr std::int64_t kDefaultEpistemicHealthReasons       = 3;
inline constexpr std::int64_t kMinEpistemicHealthReasons           = 2;
inline constexpr std::int64_t kMaxEpistemicHealthReasons           = 16;
inline constexpr std::int64_t kDefaultEpistemicHealthDeviceReasons = 1;
inline constexpr std::int64_t kMinEpistemicHealthDeviceReasons     = 1;
inline constexpr std::int64_t kMaxEpistemicHealthDeviceReasons     = 8;
// Evidence-origin reason bound (`Q8`, `i4-d2-design.md` §8.2): preserves
// `gate_fraction`, `reference_suspect`, and `gate_excluded` without eviction.
inline constexpr std::int64_t kDefaultEpistemicHealthEvidenceReasons = 3;
inline constexpr std::int64_t kMinEpistemicHealthEvidenceReasons     = 1;
inline constexpr std::int64_t kMaxEpistemicHealthEvidenceReasons     = 8;
inline constexpr std::int64_t kDefaultEpistemicHealthActions         = 4;
// Sensor health report commit interval (I3-3d, design 6.1 S-11): 0 disables
// rate limiting.
inline constexpr std::int64_t kDefaultEpistemicReportIntervalMs = 1000;
inline constexpr std::int64_t kMinEpistemicReportIntervalMs     = 0;
inline constexpr std::int64_t kMaxEpistemicReportIntervalMs     = 3'600'000;

/// The default pause (P19 T1b2) outlasts an ordinary drain, and a pause that
/// is forgotten lapses by itself: 1 s to 10 min bounds both mistakes.
inline constexpr std::int64_t kDefaultAdmissionPauseMs = 30'000;
inline constexpr std::int64_t kMinAdmissionPauseMs     = 1'000;
inline constexpr std::int64_t kMaxAdmissionPauseMs     = 600'000;
/// `upgradeQuiescing` pauses for its timeout plus this, so the swap after a
/// drain that ends on the timeout's last tick still finds admission paused.
/// One second: the swap is one pump of the host thread, far shorter.
inline constexpr std::int64_t kQuiescingPauseMarginMs    = 1'000;
inline constexpr std::int64_t kMinEpistemicHealthActions = 2;
inline constexpr std::int64_t kMaxEpistemicHealthActions = 64;
// `validate()` caps min events at this share of the estimator's weight bound
// 1/(1-b): a larger value would disable SUSPECT without a trace.
inline constexpr double kSuspectMinEventsWeightShare = 0.9;

// Wire bounds on one checked observation, checked before anything is
// stored: an event ID is an identifier and a name is a name, not a payload.
inline constexpr std::size_t kMaxEventIdBytes           = 256;
inline constexpr std::size_t kMaxObservationNameBytes   = 256;
inline constexpr std::size_t kMaxObservationSignedBytes = 64 * 1024;

// Signed ingress (P19 I3-3a, `i3-3-design.md` 9.1). Here rather than beside
// the adapter so `defaultSettingSpecs()` can name them without the adapter.
/// `vagent.epistemic.signed_message_bytes`: an observation is under 1 KiB, and
/// the ceiling is the bound `observe` already holds signed bytes to.
inline constexpr std::size_t kDefaultSignedMessageBytes = 4096;
inline constexpr std::size_t kMinSignedMessageBytes     = 1024;
inline constexpr std::size_t kMaxSignedMessageBytes =
    kMaxObservationSignedBytes;
/// `vagent.epistemic.delegation_cache`: validated chains kept; two sources
/// per slot of the default `max_sources`.
inline constexpr std::size_t kDefaultDelegationCache = 256;
inline constexpr std::size_t kMinDelegationCache     = 16;
inline constexpr std::size_t kMaxDelegationCache     = 4096;
/// `vagent.epistemic.verify_per_peer`: verifications a second one transport
/// peer may cost. Measured at 133 us a verify (I3-3a1), 500 a second is
/// about 7% of one core; the design's 2,000 was priced on a 60 us estimate
/// and would let one peer take about 27%.
inline constexpr std::int64_t kDefaultVerifyPerPeer = 500;
inline constexpr std::int64_t kMinVerifyPerPeer     = 10;
inline constexpr std::int64_t kMaxVerifyPerPeer     = 100'000;
/// `vagent.epistemic.wall_rollback_ms`: larger than an NTP slew step, smaller
/// than any certificate window.
inline constexpr std::int64_t kDefaultWallRollbackMs = 1000;
inline constexpr std::int64_t kMinWallRollbackMs     = 10;
inline constexpr std::int64_t kMaxWallRollbackMs     = 3'600'000;
/// `vagent.epistemic.incarnation_step`: the largest incarnation advance a
/// `signed` binding takes from a message, a thousand unobserved reboots.
inline constexpr std::int64_t kDefaultIncarnationStep = 1024;
inline constexpr std::int64_t kMinIncarnationStep     = 1;
inline constexpr std::int64_t kMaxIncarnationStep     = std::int64_t{1} << 31;

// Clock mapping and pairing (P19 I3-3b1 part B, `i3-3-design.md` 4.2 and 9.1).
/// `vagent.epistemic.clock_drift_ppm`: the drift a device clock is assumed to
/// have when its binding names none; twice a common crystal's +-50 ppm.
inline constexpr std::int64_t kDefaultClockDriftPpm = 100;
inline constexpr std::int64_t kMinClockDriftPpm     = 0;
inline constexpr std::int64_t kMaxClockDriftPpm     = 10'000;
/// `vagent.epistemic.clock_repair_fraction`: a mapping is renewed once its
/// uncertainty reaches this fraction of the tightest bound it must meet, which
/// leaves the other half of the budget for the pairing's own round trip.
inline constexpr double kDefaultClockRepairFraction = 0.5;
inline constexpr double kMinClockRepairFraction     = 0.05;
inline constexpr double kMaxClockRepairFraction     = 0.95;
/// `vagent.epistemic.clock_pair_interval_ms`: at most one new challenge a
/// second per issuer, so a relay replaying readings cannot make the host
/// mint nonces at line rate.
inline constexpr std::int64_t kDefaultClockPairIntervalMs = 1000;
inline constexpr std::int64_t kMinClockPairIntervalMs     = 100;
inline constexpr std::int64_t kMaxClockPairIntervalMs     = 3'600'000;
/// `vagent.epistemic.clock_pair_timeout_ms`: a later reply would give an
/// initial uncertainty above one second, wider than any useful bound.
inline constexpr std::int64_t kDefaultClockPairTimeoutMs = 2000;
inline constexpr std::int64_t kMinClockPairTimeoutMs     = 10;
inline constexpr std::int64_t kMaxClockPairTimeoutMs     = 60'000;
/// `vagent.epistemic.wall_sync_uncertainty_ms`: how far the host's own wall
/// clock may be from true time, as NTP over the internet leaves it. Every
/// wall-basis mapping carries at least this much.
inline constexpr std::int64_t kDefaultWallSyncUncertaintyMs = 100;
inline constexpr std::int64_t kMinWallSyncUncertaintyMs     = 0;
inline constexpr std::int64_t kMaxWallSyncUncertaintyMs     = 60'000;
/// `vagent.epistemic.max_path_lateness_ms`: a congested gateway's delay; it
/// is also the residual a replayed or withheld heartbeat can exploit.
inline constexpr std::int64_t kDefaultMaxPathLatenessMs = 5000;
inline constexpr std::int64_t kMinMaxPathLatenessMs     = 10;
inline constexpr std::int64_t kMaxMaxPathLatenessMs     = 600'000;
/// Clock epochs one issuer's mappings are kept for. An epoch is a device
/// choice, so without a bound a verified device could grow the table; the
/// oldest is dropped, and a dropped epoch only ever refuses (the stream floor
/// already refuses a lower epoch).
inline constexpr std::size_t kMaxMappingEpochsPerIssuer = 64;

// The clock lineage and jump detection (P19 I3-3b2, `i3-3-design.md` 4.4, 4.5
// and 9.1).
/// `vagent.epistemic.clock_lineage`: segments an agent keeps, counting restarts
/// and suspends together; the oldest is evicted past it, and a record whose
/// segment was evicted no longer rebases. A segment costs 11 cells, so the
/// default is 91 and the largest setting 707.
inline constexpr std::int64_t kDefaultClockLineage = 8;
inline constexpr std::int64_t kMinClockLineage     = 2;
inline constexpr std::int64_t kMaxClockLineage     = 64;
/// `vagent.epistemic.steady_drift_ppm`: how far the host's steady clock may
/// run from real time between two readings that agree. A host's monotonic
/// clock is worse than a device crystal, so the default is twice
/// `clock_drift_ppm`.
inline constexpr std::int64_t kDefaultSteadyDriftPpm = 200;
inline constexpr std::int64_t kMinSteadyDriftPpm     = 0;
inline constexpr std::int64_t kMaxSteadyDriftPpm     = 10'000;
/// Cells a lineage costs: the record with its `segments` field, and a
/// segment with all five fields (the last two are absent while the wall
/// clock is unsynchronised, which saves four).
inline constexpr std::size_t kLineageBaseCells    = 3;
inline constexpr std::size_t kLineageSegmentCells = 11;

// Liveness: heartbeats, silence and the timer wake (P19 I3-3c1,
// `i3-3-design.md` 5.1 to 5.3 and 9.1).
/// `vagent.epistemic.heartbeat_floor_ms`: the least any binding duration may
/// be (S-13b). A device chooses its own expectations, so without a floor a
/// 1 ms `data` would make the host wake a thousand times a second for it; 100
/// ms is below any real heartbeat and above a scheduler quantum.
inline constexpr std::int64_t kDefaultHeartbeatFloorMs = 100;
inline constexpr std::int64_t kMinHeartbeatFloorMs     = 10;
inline constexpr std::int64_t kMaxHeartbeatFloorMs     = 60'000;
/// `vagent.epistemic.sequence_gap_note`: a gap between an issuer's consecutive
/// verified sequences above this is counted as a host diagnostic. The sequence
/// space is the issuer's across every kind (m4), so a device with a reading
/// every few hours and heartbeats every few seconds has a legitimate stride in
/// the low thousands per stream but a small one per issuer.
inline constexpr std::int64_t kDefaultSequenceGapNote = 64;
inline constexpr std::int64_t kMinSequenceGapNote     = 1;
inline constexpr std::int64_t kMaxSequenceGapNote     = std::int64_t{1} << 31;

/// The bytes one liveness turn may carry, as the host estimates them. A turn's
/// scratch is bounded by its grant (32 KiB), and its input record and what it
/// writes both draw on it, so one item per agent holds as many entries as fit
/// and a wake that finds more posts a second. Three quarters of the bound,
/// which leaves the routine its own text. Measured: an entry for an existing
/// profile used about 330 bytes (its principal, a record around it and the
/// flags it writes), so it is priced at 336 and an item holds 73. A source
/// never heard has no profile, and its silence makes one with a walk over the
/// profiles there are, so that costs more as they accumulate: 32 fit a turn
/// among few profiles and not among 100, and it is priced at 3,072 (eight to an
/// item). A fleet that all fails to report at once is the case this prices.
inline constexpr std::size_t kLivenessItemBudgetBytes = 24 * 1024;
inline constexpr std::size_t kLivenessEntryBytes      = 336;
inline constexpr std::size_t kLivenessCreateBytes     = 3072;

// Freeze by declaration (I3-3c2, `i3-3-design.md` 5.5).
/// `vagent.epistemic.freeze_min_readings`: the readings a stream must hold in
/// its window to be evaluated, so a window with one reading decides nothing.
/// Four matches `kDefaultEpistemicHistory` out of the box (single-key streams
/// need `freeze_min_readings <= history`) while keeping enough readings that
/// one repeated value is not mistaken for a stuck sensor.
inline constexpr std::int64_t kDefaultFreezeMinReadings = 4;
inline constexpr std::int64_t kMinFreezeMinReadings     = 2;
inline constexpr std::int64_t kMaxFreezeMinReadings     = 4096;
/// `vagent.epistemic.freeze_majority`: the share of the evaluated streams
/// that, all unmoved, says the actuator did not act rather than that the
/// sensors are stuck (the common-cause guard of I4-D1 7.5).
inline constexpr double kDefaultFreezeMajority = 0.5;
inline constexpr double kMinFreezeMajority     = 0.1;
inline constexpr double kMaxFreezeMajority     = 1.0;
/// What the host prices one excited stream at in a `freeze_check` item (its
/// principal as a field of the group's source record, and the flag the turn
/// writes back), and a group's own record. The majority is decided over
/// every excited stream of a declaration at once, so a check is never split:
/// one that would not fit `kLivenessItemBudgetBytes` is not posted and the
/// declaration is reported `Oversized`.
inline constexpr std::size_t kFreezeEntryBytes = 160;
inline constexpr std::size_t kFreezeGroupBytes = 512;

// The time-class diagnostic and the shared-time-source watch (I3-3b1, design
// 4.3 and 9.1). Host memory only: none of these reaches a decision.
/// `vagent.epistemic.time_class_half_life`: readings over which a source's
/// time-class fraction halves its memory; the health half-life, so the two
/// read alike.
inline constexpr std::int64_t kDefaultTimeClassHalfLife = 32;
inline constexpr std::int64_t kMinTimeClassHalfLife     = 8;
inline constexpr std::int64_t kMaxTimeClassHalfLife     = 4096;
/// `vagent.epistemic.time_suspect_fraction`: the I3-2 suspect fraction.
inline constexpr double kDefaultTimeSuspectFraction = 0.25;
inline constexpr double kMinTimeSuspectFraction     = 0.01;
inline constexpr double kMaxTimeSuspectFraction     = 1.0;
/// `vagent.epistemic.common_cause_sources`: three agreeing sources point to a
/// cause the sources share rather than to one device.
inline constexpr std::int64_t kDefaultCommonCauseSources = 3;
inline constexpr std::int64_t kMinCommonCauseSources     = 1;
inline constexpr std::int64_t kMaxCommonCauseSources     = 128;
/// `vagent.epistemic.common_cause_window_ms`: several heartbeats at typical
/// rates.
inline constexpr std::int64_t kDefaultCommonCauseWindowMs = 10'000;
inline constexpr std::int64_t kMinCommonCauseWindowMs     = 100;
inline constexpr std::int64_t kMaxCommonCauseWindowMs     = 3'600'000;

// Residual-gate health bounds (I4-D1 section 7.2, I4-D2 section 2.3).
inline constexpr std::int64_t kDefaultEpistemicGateHalfLife         = 64;
inline constexpr std::int64_t kMinEpistemicGateHalfLife             = 1;
inline constexpr std::int64_t kMaxEpistemicGateHalfLife             = 1'000'000;
inline constexpr double kDefaultEpistemicGateSuspectFraction        = 0.30;
inline constexpr std::int64_t kDefaultEpistemicGateSuspectMinEvents = 16;
inline constexpr double kDefaultEpistemicGateFaultFraction          = 0.70;
inline constexpr std::int64_t kDefaultEpistemicGateFaultMinEvents   = 48;
inline constexpr std::int64_t kDefaultEpistemicGateSlowHalfLife     = 4096;
inline constexpr std::int64_t kMaxEpistemicGateSlowHalfLife         = 1'000'000;
inline constexpr std::int64_t kGateSlowHalfLifeMultiplier           = 8;
inline constexpr double kDefaultEpistemicGateSlowFraction           = 0.70;
inline constexpr std::int64_t kDefaultEpistemicGateSlowMinEvents    = 2048;

// Calibration ledger and commit-point verification token bounds (I4-D2 2.3).
inline constexpr std::int64_t kDefaultEpistemicLedgerCap           = 64;
inline constexpr std::int64_t kMinEpistemicLedgerCap               = 1;
inline constexpr std::int64_t kMaxEpistemicLedgerCap               = 1024;
inline constexpr std::int64_t kDefaultEpistemicLedgerGlobalCap     = 256;
inline constexpr std::int64_t kMaxEpistemicLedgerGlobalCap         = 4096;
inline constexpr std::int64_t kDefaultEpistemicTokenCap            = 32;
inline constexpr std::int64_t kMinEpistemicTokenCap                = 1;
inline constexpr std::int64_t kMaxEpistemicTokenCap                = 512;
inline constexpr std::int64_t kDefaultEpistemicTokenRetentionTurns = 256;
inline constexpr std::int64_t kMinEpistemicTokenRetentionTurns     = 2;
inline constexpr std::int64_t kMaxEpistemicTokenRetentionTurns     = 1'000'000;
inline constexpr std::int64_t kDefaultEpistemicVerifyPendingLifeTurns = 128;
inline constexpr std::int64_t kMinEpistemicVerifyPendingLifeTurns     = 1;
inline constexpr std::int64_t kMaxEpistemicVerifyPendingLifeTurns     = 500'000;
inline constexpr std::int64_t kDefaultEpistemicVerifyRetransmitBoundTurns = 64;
inline constexpr std::int64_t kMinEpistemicVerifyRetransmitBoundTurns     = 1;
inline constexpr std::int64_t kMaxEpistemicVerifyRetransmitBoundTurns = 500'000;

enum class EpistemicLimitError : std::uint8_t {
  InvalidSources,
  InvalidCandidates,
  InvalidScopeDepth,
  InvalidNestedScopes,
  InvalidIngestionBound,
  InvalidHealthHalfLife,
  InvalidSuspectFraction,
  InvalidSuspectMinEvents,
  InvalidHealthReplayRing,
  InvalidHealthSequenceGap,
  InvalidHealthPending,
  InvalidHealthPendingPerGrant,
  InvalidControlPerWake,
  InvalidHealthReasons,
  InvalidHealthDeviceReasons,
  InvalidHealthEvidenceReasons,
  InvalidHealthActions,
  InvalidReportInterval,
  InvalidTimeClassHalfLife,
  InvalidTimeSuspectFraction,
  InvalidCommonCauseSources,
  InvalidCommonCauseWindow,
  InvalidClockLineage,
  InvalidSteadyDrift,
  InvalidWallSyncUncertainty,
  InvalidHeartbeatFloor,
  InvalidFreezeMinReadings,
  InvalidFreezeMajority,
  InvalidGateHalfLife,
  InvalidGateSuspectFraction,
  InvalidGateSuspectMinEvents,
  InvalidGateFaultFraction,
  InvalidGateFaultMinEvents,
  InvalidGateSlowHalfLife,
  InvalidGateSlowFraction,
  InvalidGateSlowMinEvents,
  InvalidLedgerCap,
  InvalidLedgerGlobalCap,
  InvalidTokenCap,
  InvalidTokenRetentionTurns,
  InvalidVerifyPendingLifeTurns,
  InvalidVerifyRetransmitBoundTurns,
};

/// The row a refusal of `validate()` names: the setting an author edits to
/// clear it (for a relation between rows, the row that has to move).
[[nodiscard]] constexpr std::string_view
epistemicLimitErrorKey(EpistemicLimitError error) noexcept {
  switch (error) {
  case EpistemicLimitError::InvalidSources:
    return "vagent.epistemic.max_sources";
  case EpistemicLimitError::InvalidCandidates:
    return "vagent.epistemic.max_candidates";
  case EpistemicLimitError::InvalidScopeDepth:
    return "vagent.epistemic.scope_depth";
  case EpistemicLimitError::InvalidNestedScopes:
    return "vagent.epistemic.nested_scopes";
  case EpistemicLimitError::InvalidIngestionBound:
    return "vagent.epistemic.ingress_queue_per_source";
  case EpistemicLimitError::InvalidHealthHalfLife:
    return "vagent.epistemic.health_half_life";
  case EpistemicLimitError::InvalidSuspectFraction:
    return "vagent.epistemic.suspect_fraction";
  case EpistemicLimitError::InvalidSuspectMinEvents:
    return "vagent.epistemic.suspect_min_events";
  case EpistemicLimitError::InvalidHealthReplayRing:
    return "vagent.epistemic.health_replay_ring";
  case EpistemicLimitError::InvalidHealthSequenceGap:
    return "vagent.epistemic.health_sequence_gap";
  case EpistemicLimitError::InvalidHealthPending:
    return "vagent.epistemic.health_pending";
  case EpistemicLimitError::InvalidHealthPendingPerGrant:
    return "vagent.epistemic.health_pending_per_grant";
  case EpistemicLimitError::InvalidControlPerWake:
    return "vagent.epistemic.control_per_wake";
  case EpistemicLimitError::InvalidHealthReasons:
    return "vagent.epistemic.health_reasons";
  case EpistemicLimitError::InvalidHealthDeviceReasons:
    return "vagent.epistemic.health_device_reasons";
  case EpistemicLimitError::InvalidHealthEvidenceReasons:
    return "vagent.epistemic.health_evidence_reasons";
  case EpistemicLimitError::InvalidHealthActions:
    return "vagent.epistemic.health_actions";
  case EpistemicLimitError::InvalidReportInterval:
    return "vagent.epistemic.report_interval_ms";
  case EpistemicLimitError::InvalidTimeClassHalfLife:
    return "vagent.epistemic.time_class_half_life";
  case EpistemicLimitError::InvalidTimeSuspectFraction:
    return "vagent.epistemic.time_suspect_fraction";
  case EpistemicLimitError::InvalidCommonCauseSources:
    return "vagent.epistemic.common_cause_sources";
  case EpistemicLimitError::InvalidCommonCauseWindow:
    return "vagent.epistemic.common_cause_window_ms";
  case EpistemicLimitError::InvalidClockLineage:
    return "vagent.epistemic.clock_lineage";
  case EpistemicLimitError::InvalidSteadyDrift:
    return "vagent.epistemic.steady_drift_ppm";
  case EpistemicLimitError::InvalidWallSyncUncertainty:
    return "vagent.epistemic.wall_sync_uncertainty_ms";
  case EpistemicLimitError::InvalidHeartbeatFloor:
    return "vagent.epistemic.heartbeat_floor_ms";
  case EpistemicLimitError::InvalidFreezeMinReadings:
    return "vagent.epistemic.freeze_min_readings";
  case EpistemicLimitError::InvalidFreezeMajority:
    return "vagent.epistemic.freeze_majority";
  case EpistemicLimitError::InvalidGateHalfLife:
    return "vagent.epistemic.gate_half_life";
  case EpistemicLimitError::InvalidGateSuspectFraction:
    return "vagent.epistemic.gate_suspect_fraction";
  case EpistemicLimitError::InvalidGateSuspectMinEvents:
    return "vagent.epistemic.gate_suspect_min_events";
  case EpistemicLimitError::InvalidGateFaultFraction:
    return "vagent.epistemic.gate_fault_fraction";
  case EpistemicLimitError::InvalidGateFaultMinEvents:
    return "vagent.epistemic.gate_fault_min_events";
  case EpistemicLimitError::InvalidGateSlowHalfLife:
    return "vagent.epistemic.gate_slow_half_life";
  case EpistemicLimitError::InvalidGateSlowFraction:
    return "vagent.epistemic.gate_slow_fraction";
  case EpistemicLimitError::InvalidGateSlowMinEvents:
    return "vagent.epistemic.gate_slow_min_events";
  case EpistemicLimitError::InvalidLedgerCap:
    return "vagent.epistemic.ledger_cap";
  case EpistemicLimitError::InvalidLedgerGlobalCap:
    return "vagent.epistemic.ledger_global_cap";
  case EpistemicLimitError::InvalidTokenCap:
    return "vagent.epistemic.token_cap";
  case EpistemicLimitError::InvalidTokenRetentionTurns:
    return "vagent.epistemic.token_retention_turns";
  case EpistemicLimitError::InvalidVerifyPendingLifeTurns:
    return "vagent.epistemic.verify_pending_life_turns";
  case EpistemicLimitError::InvalidVerifyRetransmitBoundTurns:
    return "vagent.epistemic.verify_retransmit_bound_turns";
  }
  return {};
}

[[nodiscard]] constexpr std::string_view
epistemicLimitErrorName(EpistemicLimitError error) noexcept {
  switch (error) {
  case EpistemicLimitError::InvalidSources:
    return "InvalidSources";
  case EpistemicLimitError::InvalidCandidates:
    return "InvalidCandidates";
  case EpistemicLimitError::InvalidScopeDepth:
    return "InvalidScopeDepth";
  case EpistemicLimitError::InvalidNestedScopes:
    return "InvalidNestedScopes";
  case EpistemicLimitError::InvalidIngestionBound:
    return "InvalidIngestionBound";
  case EpistemicLimitError::InvalidHealthHalfLife:
    return "InvalidHealthHalfLife";
  case EpistemicLimitError::InvalidSuspectFraction:
    return "InvalidSuspectFraction";
  case EpistemicLimitError::InvalidSuspectMinEvents:
    return "InvalidSuspectMinEvents";
  case EpistemicLimitError::InvalidHealthReplayRing:
    return "InvalidHealthReplayRing";
  case EpistemicLimitError::InvalidHealthSequenceGap:
    return "InvalidHealthSequenceGap";
  case EpistemicLimitError::InvalidHealthPending:
    return "InvalidHealthPending";
  case EpistemicLimitError::InvalidHealthPendingPerGrant:
    return "InvalidHealthPendingPerGrant";
  case EpistemicLimitError::InvalidControlPerWake:
    return "InvalidControlPerWake";
  case EpistemicLimitError::InvalidHealthReasons:
    return "InvalidHealthReasons";
  case EpistemicLimitError::InvalidHealthDeviceReasons:
    return "InvalidHealthDeviceReasons";
  case EpistemicLimitError::InvalidHealthEvidenceReasons:
    return "InvalidHealthEvidenceReasons";
  case EpistemicLimitError::InvalidHealthActions:
    return "InvalidHealthActions";
  case EpistemicLimitError::InvalidReportInterval:
    return "InvalidReportInterval";
  case EpistemicLimitError::InvalidTimeClassHalfLife:
    return "InvalidTimeClassHalfLife";
  case EpistemicLimitError::InvalidTimeSuspectFraction:
    return "InvalidTimeSuspectFraction";
  case EpistemicLimitError::InvalidCommonCauseSources:
    return "InvalidCommonCauseSources";
  case EpistemicLimitError::InvalidCommonCauseWindow:
    return "InvalidCommonCauseWindow";
  case EpistemicLimitError::InvalidClockLineage:
    return "InvalidClockLineage";
  case EpistemicLimitError::InvalidSteadyDrift:
    return "InvalidSteadyDrift";
  case EpistemicLimitError::InvalidWallSyncUncertainty:
    return "InvalidWallSyncUncertainty";
  case EpistemicLimitError::InvalidHeartbeatFloor:
    return "InvalidHeartbeatFloor";
  case EpistemicLimitError::InvalidFreezeMinReadings:
    return "InvalidFreezeMinReadings";
  case EpistemicLimitError::InvalidFreezeMajority:
    return "InvalidFreezeMajority";
  case EpistemicLimitError::InvalidGateHalfLife:
    return "InvalidGateHalfLife";
  case EpistemicLimitError::InvalidGateSuspectFraction:
    return "InvalidGateSuspectFraction";
  case EpistemicLimitError::InvalidGateSuspectMinEvents:
    return "InvalidGateSuspectMinEvents";
  case EpistemicLimitError::InvalidGateFaultFraction:
    return "InvalidGateFaultFraction";
  case EpistemicLimitError::InvalidGateFaultMinEvents:
    return "InvalidGateFaultMinEvents";
  case EpistemicLimitError::InvalidGateSlowHalfLife:
    return "InvalidGateSlowHalfLife";
  case EpistemicLimitError::InvalidGateSlowFraction:
    return "InvalidGateSlowFraction";
  case EpistemicLimitError::InvalidGateSlowMinEvents:
    return "InvalidGateSlowMinEvents";
  case EpistemicLimitError::InvalidLedgerCap:
    return "InvalidLedgerCap";
  case EpistemicLimitError::InvalidLedgerGlobalCap:
    return "InvalidLedgerGlobalCap";
  case EpistemicLimitError::InvalidTokenCap:
    return "InvalidTokenCap";
  case EpistemicLimitError::InvalidTokenRetentionTurns:
    return "InvalidTokenRetentionTurns";
  case EpistemicLimitError::InvalidVerifyPendingLifeTurns:
    return "InvalidVerifyPendingLifeTurns";
  case EpistemicLimitError::InvalidVerifyRetransmitBoundTurns:
    return "InvalidVerifyRetransmitBoundTurns";
  }
  return "Unknown";
}

/// Terms of the `expm1` series of I4-D1 3.3: on `|y| <= 1/2` the first
/// omitted term, `y^19 / 19!`, is below `1.6e-23`.
inline constexpr std::size_t kExpm1SeriesOrder = 18;

/// `1/k!` for `k <= 18` as the nearest doubles: `k!` is exact in a double up
/// to `18!` (below `2^53`), so each quotient is one correctly rounded division,
/// the same bits the reference generator's `float(1/k!)` holds.
inline constexpr auto kExpm1SeriesCoefficients = [] {
  std::array<double, kExpm1SeriesOrder + 1> c{};
  double factorial = 1.0;
  for (std::size_t k = 0; k <= kExpm1SeriesOrder; ++k) {
    if (k > 0) factorial *= static_cast<double>(k);
    c.at(k) = 1.0 / factorial;
  }
  return c;
}();

/// `expm1(y)` for `|y| <= 1/2` by the Horner form of I4-D1 3.3,
/// `y (1 + y/2! + ... + y^17/18!)`. It calls no libm, so it is the same bits on
/// every host (T0); the emitted routine runs the same `Mul`, `Add` sequence.
/// The product and the sum are separate statements so that a compiler allowed
/// to contract only within an expression cannot fuse them into an FMA, which
/// would change the bits the IR (separate opcodes) produces.
[[nodiscard]] inline double expm1Series(double y) {
  double acc = kExpm1SeriesCoefficients[kExpm1SeriesOrder];
  for (std::size_t k = kExpm1SeriesOrder - 1; k >= 1; --k) {
    const double product = y * acc;
    acc                  = kExpm1SeriesCoefficients.at(k) + product;
  }
  return y * acc;
}

/// The per-event decay `b = 2^(-1/H)` and its complement `1 - b`.
struct HealthDecay {
  double b;
  double oneMinusB;
};

/// `b` and `1 - b` as the IR computes them (I4-D1 3.9): `x = ln2 / H <= 0.35`
/// for `H >= 2`, so `b = 1 + expm1(-x)` comes from the series and `1 - b` is
/// `-expm1(-x)`, never the subtraction of nearly equal numbers that moved the
/// `min_events` domain bound by one across hosts at large `H` (NUM m3).
/// `H = 1` is `b = 1/2` exactly. The host and the routine agree bit for bit.
[[nodiscard]] inline HealthDecay healthDecayPair(std::int64_t halfLife) {
  if (halfLife == 1) return {.b = 0.5, .oneMinusB = 0.5};
  const double em = expm1Series(
      -(std::numbers::ln2_v<double> / static_cast<double>(halfLife)));
  return {.b = 1.0 + em, .oneMinusB = -em};
}

/// The per-event decay `b = 2^(-1/H)`.
[[nodiscard]] inline double healthDecay(std::int64_t halfLife) {
  return healthDecayPair(halfLife).b;
}

/// The largest `N` the estimator can reach, `1 / (1 - b)`.
[[nodiscard]] inline double healthWeightCap(std::int64_t halfLife) {
  return 1.0 / healthDecayPair(halfLife).oneMinusB;
}

/// The settle reserve is one 64th of the slot allowance.
inline constexpr std::size_t kSlotReserveDivisor = 64;

/// Exempt entries (isolate, clear, reset, settle; never a degrade, even on a
/// tombstone) may take the cell ceiling this fraction past it: a repair must
/// land on an arena that ingestion has filled.
inline constexpr std::size_t kHeadroomDivisor = 16;

/// Cells a live profile costs before its records and its health reserve: the
/// 44 measured in I3-1 plus the two health weights.
inline constexpr std::size_t kProfileBaseCells = 48;

/// Logical admission bounds; actor cell, byte and fuel grants remain
/// independent.
struct EpistemicLimits {
  std::size_t maxSources{static_cast<std::size_t>(kDefaultEpistemicMaxSources)};
  std::size_t maxCandidates{
      static_cast<std::size_t>(kDefaultEpistemicMaxCandidates)};
  /// Schema and value nesting a scoped query may admit.
  std::size_t maxScopeDepth{
      static_cast<std::size_t>(kDefaultEpistemicScopeDepth)};
  /// Scoped evaluations one actor may have open at once, nesting included.
  std::size_t maxNestedScopes{
      static_cast<std::size_t>(kDefaultEpistemicNestedScopes)};
  /// `vagent.epistemic.history`: records retained per (principal, key) support;
  /// current and pinned records are never excised.
  std::size_t history{static_cast<std::size_t>(kDefaultEpistemicHistory)};
  /// `vagent.epistemic.dedup`: (incarnation, event ID, digest) entries per
  /// source profile; the replay horizon for exact retries.
  std::size_t dedup{static_cast<std::size_t>(kDefaultEpistemicDedup)};
  /// `vagent.epistemic.keys_per_source`: keys one source principal may support
  /// on one predicate.
  std::size_t keysPerSource{
      static_cast<std::size_t>(kDefaultEpistemicKeysPerSource)};
  /// `vagent.epistemic.ingress_queue`: checked observations queued for one
  /// actor.
  std::size_t ingressQueue{
      static_cast<std::size_t>(kDefaultEpistemicIngressQueue)};
  /// `vagent.epistemic.ingress_queue_per_source`: queued observations one
  /// source principal may hold.
  std::size_t ingressQueuePerSource{
      static_cast<std::size_t>(kDefaultEpistemicIngressQueuePerSource)};
  /// `vagent.epistemic.outcome_log`: ingestion outcomes the host log keeps per
  /// source of an actor, so no source's flood evicts another's.
  std::size_t outcomeLog{static_cast<std::size_t>(kDefaultEpistemicOutcomeLog)};
  /// `vagent.epistemic.cells`: maintained epistemic cell ceiling, kept below
  /// mesh.value.max_operations so a full budget still checkpoints.
  std::size_t cells{static_cast<std::size_t>(kDefaultEpistemicCells)};
  /// `vagent.epistemic.ingest_per_wake`: ingestion turns one wake runs before
  /// the pump moves on to other actors.
  std::size_t ingestPerWake{
      static_cast<std::size_t>(kDefaultEpistemicIngestPerWake)};
  /// `vagent.epistemic.arena_slots`: the actor's arena slot allowance.
  std::size_t arenaSlots{static_cast<std::size_t>(kDefaultEpistemicArenaSlots)};
  /// `vagent.epistemic.health_half_life`: counted events over which a source's
  /// refusal fraction halves its memory. Appended after `arenaSlots`:
  /// `checkedEpistemicLimits` initialises the leading fields positionally.
  std::int64_t healthHalfLife{kDefaultEpistemicHealthHalfLife};
  /// `vagent.epistemic.suspect_fraction`: the fraction of counted outcomes
  /// that were unusable at or above which a source reads SUSPECT.
  double suspectFraction{kDefaultEpistemicSuspectFraction};
  /// `vagent.epistemic.suspect_min_events`: the estimator weight below which
  /// the fraction does not decide.
  std::int64_t suspectMinEvents{kDefaultEpistemicSuspectMinEvents};
  /// `vagent.epistemic.health_replay_ring`: counted refusal sequences kept per
  /// stream above its high-water mark, so a replayed refusal counts once.
  std::int64_t healthReplayRing{kDefaultEpistemicHealthReplayRing};
  /// `vagent.epistemic.health_sequence_gap`: how far above its mark a dropped
  /// reading's sequence may sit and still be credited.
  std::int64_t healthSequenceGap{kDefaultEpistemicHealthSequenceGap};
  /// `vagent.epistemic.health_pending`: health actions queued per actor.
  std::int64_t healthPending{kDefaultEpistemicHealthPending};
  /// `vagent.epistemic.health_pending_per_grant`: health actions queued per
  /// grant on one actor.
  std::int64_t healthPendingPerGrant{kDefaultEpistemicHealthPendingPerGrant};
  /// `vagent.epistemic.control_per_wake`: control turns one wake may run before
  /// yielding to other actors.
  std::int64_t controlPerWake{kDefaultEpistemicControlPerWake};
  /// `vagent.epistemic.health_reasons`: live reasons a profile keeps.
  std::int64_t healthReasons{kDefaultEpistemicHealthReasons};
  /// `vagent.epistemic.health_actions`: audit entries a profile keeps.
  std::int64_t healthActions{kDefaultEpistemicHealthActions};
  /// `vagent.epistemic.time_class_half_life`: readings over which a source's
  /// time-class fraction halves its memory.
  std::int64_t timeClassHalfLife{kDefaultTimeClassHalfLife};
  /// `vagent.epistemic.time_suspect_fraction`: the time-class fraction at or
  /// above which the host logs its warning.
  double timeSuspectFraction{kDefaultTimeSuspectFraction};
  /// `vagent.epistemic.common_cause_sources`: sources that agreeing means a
  /// shared cause.
  std::int64_t commonCauseSources{kDefaultCommonCauseSources};
  /// `vagent.epistemic.common_cause_window_ms`: the window those sources
  /// must fall in.
  std::int64_t commonCauseWindowMs{kDefaultCommonCauseWindowMs};
  /// `vagent.epistemic.clock_lineage`: segments the lineage keeps.
  std::int64_t clockLineage{kDefaultClockLineage};
  /// `vagent.epistemic.steady_drift_ppm`: the steady clock's drift bound, the
  /// allowance of the segment rule and of jump detection.
  std::int64_t steadyDriftPpm{kDefaultSteadyDriftPpm};
  /// `vagent.epistemic.wall_sync_uncertainty_ms`: the same setting the adapter
  /// reads for its mappings; here it is the sigma of a wall anchor.
  std::int64_t wallSyncUncertaintyMs{kDefaultWallSyncUncertaintyMs};
  /// `vagent.epistemic.heartbeat_floor_ms`: the same setting the adapter reads;
  /// the executor refuses a grant whose durations are below it, so a direct
  /// `bindSource` cannot bypass the adapter's check.
  std::int64_t heartbeatFloorMs{kDefaultHeartbeatFloorMs};
  /// `vagent.epistemic.freeze_min_readings` and
  /// `vagent.epistemic.freeze_majority` (design 5.5): what a `freeze_check`
  /// needs of a stream to evaluate it, and the share of unmoved streams that
  /// leaves the declaration unconfirmed instead of flagging them.
  std::int64_t freezeMinReadings{kDefaultFreezeMinReadings};
  double freezeMajority{kDefaultFreezeMajority};
  /// `vagent.epistemic.health_device_reasons` and `_evidence_reasons` (A21):
  /// per-origin reason caps separate from the operator cap (`healthReasons -
  /// 1`). `vagent.epistemic.report_interval_ms` (S-11): minimum interval
  /// between committed sensor health reports per source (0 disables).
  std::int64_t healthDeviceReasons{kDefaultEpistemicHealthDeviceReasons};
  std::int64_t healthEvidenceReasons{kDefaultEpistemicHealthEvidenceReasons};
  std::int64_t reportIntervalMs{kDefaultEpistemicReportIntervalMs};
  /// Residual-gate health estimator settings (I4-D1 section 7.2).
  std::int64_t gateHalfLife{kDefaultEpistemicGateHalfLife};
  double gateSuspectFraction{kDefaultEpistemicGateSuspectFraction};
  std::int64_t gateSuspectMinEvents{kDefaultEpistemicGateSuspectMinEvents};
  double gateFaultFraction{kDefaultEpistemicGateFaultFraction};
  std::int64_t gateFaultMinEvents{kDefaultEpistemicGateFaultMinEvents};
  std::int64_t gateSlowHalfLife{kDefaultEpistemicGateSlowHalfLife};
  double gateSlowFraction{kDefaultEpistemicGateSlowFraction};
  std::int64_t gateSlowMinEvents{kDefaultEpistemicGateSlowMinEvents};
  /// Calibration ledger and verification token bounds (I4-D2 section 2.3).
  std::int64_t ledgerCap{kDefaultEpistemicLedgerCap};
  std::int64_t ledgerGlobalCap{kDefaultEpistemicLedgerGlobalCap};
  std::int64_t tokenCap{kDefaultEpistemicTokenCap};
  std::int64_t tokenRetentionTurns{kDefaultEpistemicTokenRetentionTurns};
  std::int64_t verifyPendingLifeTurns{kDefaultEpistemicVerifyPendingLifeTurns};
  std::int64_t verifyRetransmitBoundTurns{
      kDefaultEpistemicVerifyRetransmitBoundTurns};

  /// Slots past `arenaSlots` that only settle turns may use, so a batch of
  /// belief events still settles when the allowance is spent. Zero for a tiny
  /// allowance, and clamped to the room below the arena's ref space: a ref
  /// with a dense index past `ephemeralBit` aliases a lower slot silently, so
  /// a large setting must not let a turn start near that limit.
  [[nodiscard]] std::size_t slotReserve() const noexcept {
    constexpr std::size_t refSpace = zigzag::ephemeralBit;
    const std::size_t room = arenaSlots < refSpace ? refSpace - arenaSlots : 0;
    return std::min(arenaSlots / kSlotReserveDivisor, room);
  }

  /// True when `slotReserve()` is smaller than the divisor rule gives, so the
  /// host can say once that the allowance is too close to the ref space.
  [[nodiscard]] bool slotReserveClamped() const noexcept {
    return slotReserve() < arenaSlots / kSlotReserveDivisor;
  }

  [[nodiscard]] std::expected<void, EpistemicLimitError> validate() const {
    if (maxSources == 0)
      return std::unexpected(EpistemicLimitError::InvalidSources);
    if (maxCandidates == 0)
      return std::unexpected(EpistemicLimitError::InvalidCandidates);
    if (maxScopeDepth == 0)
      return std::unexpected(EpistemicLimitError::InvalidScopeDepth);
    if (maxNestedScopes == 0)
      return std::unexpected(EpistemicLimitError::InvalidNestedScopes);
    for (const auto bound :
         {history, dedup, keysPerSource, ingressQueue, ingressQueuePerSource,
          outcomeLog, cells, ingestPerWake, arenaSlots})
      if (bound == 0)
        return std::unexpected(EpistemicLimitError::InvalidIngestionBound);
    if (ingressQueuePerSource > ingressQueue)
      return std::unexpected(EpistemicLimitError::InvalidIngestionBound);
    if (healthHalfLife < 1 || healthHalfLife > kMaxEpistemicHealthHalfLife)
      return std::unexpected(EpistemicLimitError::InvalidHealthHalfLife);
    if (!std::isfinite(suspectFraction) || suspectFraction <= 0.0 ||
        suspectFraction > 1.0)
      return std::unexpected(EpistemicLimitError::InvalidSuspectFraction);
    // The relation H >= ingress_queue_per_source is deliberately not checked:
    // a legitimate configuration can break it, and it only sizes an order
    // error (design 3.2), so construction warns instead (R3-2).
    if (suspectMinEvents < 1 || static_cast<double>(suspectMinEvents) >
                                    std::floor(kSuspectMinEventsWeightShare *
                                               healthWeightCap(healthHalfLife)))
      return std::unexpected(EpistemicLimitError::InvalidSuspectMinEvents);
    if (healthReplayRing < 1 ||
        healthReplayRing > kMaxEpistemicHealthReplayRing)
      return std::unexpected(EpistemicLimitError::InvalidHealthReplayRing);
    if (healthSequenceGap < 1 ||
        healthSequenceGap > kMaxEpistemicHealthSequenceGap)
      return std::unexpected(EpistemicLimitError::InvalidHealthSequenceGap);
    if (healthPending < 1 || healthPending > kMaxEpistemicHealthPending)
      return std::unexpected(EpistemicLimitError::InvalidHealthPending);
    if (healthPendingPerGrant < 1 || healthPendingPerGrant > healthPending)
      return std::unexpected(EpistemicLimitError::InvalidHealthPendingPerGrant);
    if (controlPerWake < 1 || controlPerWake > kMaxEpistemicControlPerWake)
      return std::unexpected(EpistemicLimitError::InvalidControlPerWake);
    if (healthReasons < kMinEpistemicHealthReasons ||
        healthReasons > kMaxEpistemicHealthReasons)
      return std::unexpected(EpistemicLimitError::InvalidHealthReasons);
    if (healthActions < kMinEpistemicHealthActions ||
        healthActions > kMaxEpistemicHealthActions)
      return std::unexpected(EpistemicLimitError::InvalidHealthActions);
    if (timeClassHalfLife < kMinTimeClassHalfLife ||
        timeClassHalfLife > kMaxTimeClassHalfLife)
      return std::unexpected(EpistemicLimitError::InvalidTimeClassHalfLife);
    if (!std::isfinite(timeSuspectFraction) ||
        timeSuspectFraction < kMinTimeSuspectFraction ||
        timeSuspectFraction > kMaxTimeSuspectFraction)
      return std::unexpected(EpistemicLimitError::InvalidTimeSuspectFraction);
    if (commonCauseSources < kMinCommonCauseSources ||
        commonCauseSources > kMaxCommonCauseSources)
      return std::unexpected(EpistemicLimitError::InvalidCommonCauseSources);
    if (commonCauseWindowMs < kMinCommonCauseWindowMs ||
        commonCauseWindowMs > kMaxCommonCauseWindowMs)
      return std::unexpected(EpistemicLimitError::InvalidCommonCauseWindow);
    if (clockLineage < kMinClockLineage || clockLineage > kMaxClockLineage)
      return std::unexpected(EpistemicLimitError::InvalidClockLineage);
    if (steadyDriftPpm < kMinSteadyDriftPpm ||
        steadyDriftPpm > kMaxSteadyDriftPpm)
      return std::unexpected(EpistemicLimitError::InvalidSteadyDrift);
    if (wallSyncUncertaintyMs < kMinWallSyncUncertaintyMs ||
        wallSyncUncertaintyMs > kMaxWallSyncUncertaintyMs)
      return std::unexpected(EpistemicLimitError::InvalidWallSyncUncertainty);
    if (heartbeatFloorMs < kMinHeartbeatFloorMs ||
        heartbeatFloorMs > kMaxHeartbeatFloorMs)
      return std::unexpected(EpistemicLimitError::InvalidHeartbeatFloor);
    if (freezeMinReadings < kMinFreezeMinReadings ||
        freezeMinReadings > kMaxFreezeMinReadings)
      return std::unexpected(EpistemicLimitError::InvalidFreezeMinReadings);
    if (!std::isfinite(freezeMajority) || freezeMajority < kMinFreezeMajority ||
        freezeMajority > kMaxFreezeMajority)
      return std::unexpected(EpistemicLimitError::InvalidFreezeMajority);
    if (healthDeviceReasons < kMinEpistemicHealthDeviceReasons ||
        healthDeviceReasons > kMaxEpistemicHealthDeviceReasons)
      return std::unexpected(EpistemicLimitError::InvalidHealthDeviceReasons);
    if (healthEvidenceReasons < kMinEpistemicHealthEvidenceReasons ||
        healthEvidenceReasons > kMaxEpistemicHealthEvidenceReasons)
      return std::unexpected(EpistemicLimitError::InvalidHealthEvidenceReasons);
    if (reportIntervalMs < kMinEpistemicReportIntervalMs ||
        reportIntervalMs > kMaxEpistemicReportIntervalMs)
      return std::unexpected(EpistemicLimitError::InvalidReportInterval);
    if (gateHalfLife < kMinEpistemicGateHalfLife ||
        gateHalfLife > kMaxEpistemicGateHalfLife)
      return std::unexpected(EpistemicLimitError::InvalidGateHalfLife);
    if (!std::isfinite(gateSuspectFraction) || gateSuspectFraction <= 0.0 ||
        gateSuspectFraction > 1.0)
      return std::unexpected(EpistemicLimitError::InvalidGateSuspectFraction);
    const double gateFastWeightBound = std::floor(
        kSuspectMinEventsWeightShare * healthWeightCap(gateHalfLife));
    if (gateSuspectMinEvents < 1 ||
        static_cast<double>(gateSuspectMinEvents) > gateFastWeightBound)
      return std::unexpected(EpistemicLimitError::InvalidGateSuspectMinEvents);
    if (!std::isfinite(gateFaultFraction) ||
        gateFaultFraction <= gateSuspectFraction || gateFaultFraction > 1.0)
      return std::unexpected(EpistemicLimitError::InvalidGateFaultFraction);
    if (gateFaultMinEvents < gateSuspectMinEvents ||
        static_cast<double>(gateFaultMinEvents) > gateFastWeightBound)
      return std::unexpected(EpistemicLimitError::InvalidGateFaultMinEvents);
    if (gateSlowHalfLife < kGateSlowHalfLifeMultiplier * gateHalfLife ||
        gateSlowHalfLife > kMaxEpistemicGateSlowHalfLife)
      return std::unexpected(EpistemicLimitError::InvalidGateSlowHalfLife);
    if (!std::isfinite(gateSlowFraction) ||
        gateSlowFraction <= gateSuspectFraction || gateSlowFraction > 1.0)
      return std::unexpected(EpistemicLimitError::InvalidGateSlowFraction);
    if (gateSlowMinEvents < 1 ||
        static_cast<double>(gateSlowMinEvents) >
            std::floor(kSuspectMinEventsWeightShare *
                       healthWeightCap(gateSlowHalfLife)))
      return std::unexpected(EpistemicLimitError::InvalidGateSlowMinEvents);
    if (ledgerCap < kMinEpistemicLedgerCap ||
        ledgerCap > kMaxEpistemicLedgerCap)
      return std::unexpected(EpistemicLimitError::InvalidLedgerCap);
    if (ledgerGlobalCap < ledgerCap ||
        ledgerGlobalCap > kMaxEpistemicLedgerGlobalCap)
      return std::unexpected(EpistemicLimitError::InvalidLedgerGlobalCap);
    if (tokenCap < kMinEpistemicTokenCap || tokenCap > kMaxEpistemicTokenCap)
      return std::unexpected(EpistemicLimitError::InvalidTokenCap);
    if (tokenRetentionTurns < kMinEpistemicTokenRetentionTurns ||
        tokenRetentionTurns > kMaxEpistemicTokenRetentionTurns)
      return std::unexpected(EpistemicLimitError::InvalidTokenRetentionTurns);
    if (verifyPendingLifeTurns < kMinEpistemicVerifyPendingLifeTurns ||
        verifyPendingLifeTurns > kMaxEpistemicVerifyPendingLifeTurns)
      return std::unexpected(
          EpistemicLimitError::InvalidVerifyPendingLifeTurns);
    if (verifyRetransmitBoundTurns < kMinEpistemicVerifyRetransmitBoundTurns ||
        verifyRetransmitBoundTurns > kMaxEpistemicVerifyRetransmitBoundTurns)
      return std::unexpected(
          EpistemicLimitError::InvalidVerifyRetransmitBoundTurns);
    if (tokenRetentionTurns <
        verifyPendingLifeTurns + verifyRetransmitBoundTurns)
      return std::unexpected(EpistemicLimitError::InvalidTokenRetentionTurns);
    return {};
  }

  bool operator==(const EpistemicLimits &) const = default;
};

/// Validate signed system-setting values before converting them to allocation
/// bounds.
[[nodiscard]] inline std::expected<EpistemicLimits, EpistemicLimitError>
checkedEpistemicLimits(std::int64_t sources, std::int64_t candidates) {
  if (sources <= 0 || !std::in_range<std::size_t>(sources))
    return std::unexpected(EpistemicLimitError::InvalidSources);
  if (candidates <= 0 || !std::in_range<std::size_t>(candidates))
    return std::unexpected(EpistemicLimitError::InvalidCandidates);
  return EpistemicLimits{static_cast<std::size_t>(sources),
                         static_cast<std::size_t>(candidates)};
}

[[nodiscard]] inline std::expected<EpistemicLimits, EpistemicLimitError>
checkedEpistemicLimits(std::int64_t sources, std::int64_t candidates,
                       std::int64_t scopeDepth, std::int64_t nestedScopes) {
  auto limits = checkedEpistemicLimits(sources, candidates);
  if (!limits) return limits;
  if (scopeDepth <= 0 || !std::in_range<std::size_t>(scopeDepth))
    return std::unexpected(EpistemicLimitError::InvalidScopeDepth);
  if (nestedScopes <= 0 || !std::in_range<std::size_t>(nestedScopes))
    return std::unexpected(EpistemicLimitError::InvalidNestedScopes);
  limits->maxScopeDepth   = static_cast<std::size_t>(scopeDepth);
  limits->maxNestedScopes = static_cast<std::size_t>(nestedScopes);
  return limits;
}

} // namespace xanadu::vagent::runtime

#endif // COMMON_XANADU_VAGENT_RUNTIME_EPISTEMIC_LIMITS_HPP
