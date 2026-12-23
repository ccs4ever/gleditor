/**
 * @file epistemic_abi_calibration.hpp
 * @brief Names and helpers for per-source `CalibrationRecord` envelopes
 *        (P19 I4-1b, `i4-d2-design.md` §3.2) shared between the executor,
 *        the emitted routines, and the translator registry.
 */
#ifndef COMMON_XANADU_VAGENT_RUNTIME_EPISTEMIC_ABI_CALIBRATION_HPP
#define COMMON_XANADU_VAGENT_RUNTIME_EPISTEMIC_ABI_CALIBRATION_HPP

#include <cstdint>
#include <string>
#include <string_view>

namespace xanadu::vagent::runtime {

/// Parent: `profile + d.epistemic` rank (`X-6`). Retired observation records
/// hang under `CalibrationRecord + d.epistemic`.
inline constexpr std::string_view kCalibRecordName = "CalibrationRecord";

// Six key fields (A22: `incarnation` is deliberately excluded so auto-advance
// cannot whitewash calibration history).
inline constexpr std::string_view kCalibPrincipal        = "principal";
inline constexpr std::string_view kCalibPredicate        = "predicate";
inline constexpr std::string_view kCalibDomain           = "domain";
inline constexpr std::string_view kCalibCalibrationEpoch = "calibration_epoch";
inline constexpr std::string_view kCalibModelEpoch       = "model_epoch";
inline constexpr std::string_view kCalibFeatureSchema    = "feature_schema";

// Nine always-present fields (1 root + 15 * 2 = 31 cells at creation).
inline constexpr std::string_view kCalibKeyHash     = "key_hash";
inline constexpr std::string_view kCalibPolicyView  = "policy_view";
inline constexpr std::string_view kCalibAlpha       = "alpha";
inline constexpr std::string_view kCalibBeta        = "beta";
inline constexpr std::string_view kCalibLabelCount  = "label_count";
inline constexpr std::string_view kCalibNextOrdinal = "next_ordinal";
inline constexpr std::string_view kCalibLedgerCells = "ledger_cells";
inline constexpr std::string_view kCalibCountedCodesVersion =
    "counted_codes_version";
inline constexpr std::string_view kCalibLedger = "ledger";

// Two optional residual-gate counters (`I4-8`, +4 cells when written).
inline constexpr std::string_view kCalibGateRejected = "gate_rejected";
inline constexpr std::string_view kCalibGateEvents   = "gate_events";

// Three absent-under-Beta SGD fields (`I5-3`/`I5-4`).
inline constexpr std::string_view kCalibWeights    = "weights";
inline constexpr std::string_view kCalibBias       = "bias";
inline constexpr std::string_view kCalibNormalizer = "normalizer";

inline constexpr std::int64_t kCalibBaseCells = 31;

/// Optional trailing field of `$turn.ingest` carrying the precomputed SHA-256
/// accelerator for the current observation's calibration key.
inline constexpr std::string_view kIngestCalibKeyHash = "calib_key_hash";

/// Canonical SHA-256 key-hash accelerator over the 6 key fields (A22).
/// Lookup always confirms exact typed equality on all 6 fields afterward.
[[nodiscard]] std::string
calibrationKeyHash(std::string_view principal, std::string_view predicate,
                   std::string_view domain, std::int64_t calibrationEpoch,
                   std::int64_t modelEpoch, std::int64_t featureSchema);

} // namespace xanadu::vagent::runtime

#endif // COMMON_XANADU_VAGENT_RUNTIME_EPISTEMIC_ABI_CALIBRATION_HPP
