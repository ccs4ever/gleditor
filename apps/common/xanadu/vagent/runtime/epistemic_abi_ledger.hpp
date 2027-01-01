/**
 * @file epistemic_abi_ledger.hpp
 * @brief Names and cell budgets for `LabelLedgerEntry`, `VerificationVersion`,
 *        and `$turn.ledger` (`I5-1a`, `i4-d2-design.md` §5, `remaining-plan.md`
 *        §4.2) shared between the executor, emitted routines, and translator.
 */
#ifndef COMMON_XANADU_VAGENT_RUNTIME_EPISTEMIC_ABI_LEDGER_HPP
#define COMMON_XANADU_VAGENT_RUNTIME_EPISTEMIC_ABI_LEDGER_HPP

#include <cstdint>
#include <string_view>

namespace xanadu::vagent::runtime {

/// `LabelLedgerEntry` record on `CalibrationRecord.ledger` (`+d.grab`,
/// `+d.step`). Active entries only (`len == CalibrationRecord.label_count`),
/// in strictly ascending `ordinal` order (`ML-3`).
inline constexpr std::string_view kLedgerEntryRecordName  = "LabelLedgerEntry";
inline constexpr std::string_view kLedgerTargetObsId      = "target_obs_id";
inline constexpr std::string_view kLedgerTargetVersion    = "target_version";
inline constexpr std::string_view kLedgerCalibrationEpoch = "calibration_epoch";
inline constexpr std::string_view kLedgerModelEpoch       = "model_epoch";
inline constexpr std::string_view kLedgerFeatureSchema    = "feature_schema";
inline constexpr std::string_view kLedgerEffectiveId      = "effective_id";
inline constexpr std::string_view kLedgerY                = "y";
inline constexpr std::string_view kLedgerQ                = "q";
inline constexpr std::string_view kLedgerOrdinal          = "ordinal";
inline constexpr std::string_view kLedgerEvidenceRef      = "evidence_ref";
inline constexpr std::string_view kLedgerPredecessor      = "predecessor";
inline constexpr std::string_view kLedgerFeatures         = "features";

inline constexpr std::int64_t kLedgerBaseCells        = 21;
inline constexpr std::int64_t kLedgerMaxCellsPerEntry = 29;

/// Immutable `VerificationVersion` record on `agent + d.epistemic`
/// (`i4-d2-design.md` §5.1, `v-design.md` §3.4).
inline constexpr std::string_view kVerVerRecordName  = "VerificationVersion";
inline constexpr std::string_view kVerVerEvidenceRef = "evidence_ref";
inline constexpr std::string_view kVerVerIssuer      = "issuer";
inline constexpr std::string_view kVerVerIncarnation = "incarnation";
inline constexpr std::string_view kVerVerSequence    = "sequence";
inline constexpr std::string_view kVerVerAction      = "action";
inline constexpr std::string_view kVerVerWall        = "wall";
inline constexpr std::string_view kVerVerGrantId     = "grant_id";
inline constexpr std::int64_t kVerVerCells           = 15;

/// `$turn.ledger` input record for `ledgerEntry` (`I5-1a` harness & `M5`).
inline constexpr std::string_view kTurnLedger            = "ledger";
inline constexpr std::string_view kLedgerTurnSource      = "source";
inline constexpr std::string_view kLedgerTurnPredicate   = "predicate";
inline constexpr std::string_view kLedgerTurnDomain      = "domain";
inline constexpr std::string_view kLedgerTurnTargetObsId = "target_obs_id";
inline constexpr std::string_view kLedgerTurnEffectiveId = "effective_id";
inline constexpr std::string_view kLedgerTurnPredecessor = "predecessor";
inline constexpr std::string_view kLedgerTurnY           = "y";
inline constexpr std::string_view kLedgerTurnQ           = "q";
inline constexpr std::string_view kLedgerTurnEvidenceRef = "evidence_ref";
inline constexpr std::string_view kLedgerTurnIssuer      = "issuer";
inline constexpr std::string_view kLedgerTurnIncarnation = "incarnation";
inline constexpr std::string_view kLedgerTurnSequence    = "sequence";
inline constexpr std::string_view kLedgerTurnAction      = "action";
inline constexpr std::string_view kLedgerTurnWall        = "wall";
inline constexpr std::string_view kLedgerTurnGrantId     = "grant_id";
inline constexpr std::string_view kLedgerTurnFeatures    = "features";
inline constexpr std::string_view kLedgerTurnCap         = "cap";
inline constexpr std::string_view kLedgerTurnGlobalCap   = "global_cap";
inline constexpr std::string_view kLedgerTurnNowSteady   = "now_steady";
inline constexpr std::string_view kLedgerTurnNowWall     = "now_wall";
inline constexpr std::string_view kLedgerTurnDriftPpm    = "drift_ppm";

/// Refusal codes emitted by `ledgerApply` (`i4-d2-design.md` §9.1).
inline constexpr std::string_view kTurnResultVerificationConflict =
    "VerificationConflict";
inline constexpr std::string_view kTurnResultExpiredLabel = "ExpiredLabel";
inline constexpr std::string_view kTurnResultFrozenObservation =
    "FrozenObservation";
inline constexpr std::string_view kTurnResultInvalidEpistemicState =
    "InvalidEpistemicState";

/// Observation verdict values stamped by `ledgerApply`.
inline constexpr std::string_view kObsVerdictAccepted = "ACCEPTED";
inline constexpr std::string_view kObsVerdictRejected = "REJECTED";

} // namespace xanadu::vagent::runtime

#endif // COMMON_XANADU_VAGENT_RUNTIME_EPISTEMIC_ABI_LEDGER_HPP
