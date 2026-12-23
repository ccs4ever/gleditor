/**
 * @file quotation_limits.hpp
 * @brief The bounds of quotation resolution and of the quotation builder's
 *        preview as `system://settings` rows, and the snapshot their readers
 *        consult (design/projects/limits-as-settings.md §1.9, card L6).
 *
 * Standard library only. Three callers each spend a budget of cells and op
 * bytes, and each has its own default, so each has its own pair of rows:
 *
 *  - `quotation.resolve.*`: `resolveQuotations`, which folds a foreign store
 *    into an arena (`QuotationBudget{}`);
 *  - `quotation.preview.*`: `QuotationBuilder::recomputePreview()` when its
 *    caller names no budget;
 *  - `quotation.overlay.*`: the quotation-builder overlay, whose preview runs
 *    on a tighter budget so it stays interactive.
 *
 * `QuotationBudget` also declares a depth, a descriptor-byte, a session-byte
 * and a proxy ceiling and a deadline. Nothing reads them, so they are not
 * rows (§1.9 of the design says which and why): a row for a field that bounds
 * nothing would be a setting that lies.
 *
 * A reader asks `quotationLimits()` where it checks, so an edit reaches a
 * builder or an overlay that already exists. `EngineLimits::applyQuotation`
 * is the one writer.
 */
#ifndef COMMON_XANADU_QUOTATION_LIMITS_HPP
#define COMMON_XANADU_QUOTATION_LIMITS_HPP

#include <array>
#include <cstdint>
#include <string_view>
#include <utility>

#include "common/xanadu/limit_row.hpp"
#include "common/xanadu/live_limits.hpp"

namespace xanadu {

/// The ceiling of a byte row: a terabyte is no budget any fold meets, and it
/// keeps products of byte bounds inside 64 bits.
inline constexpr std::int64_t kQuotationByteCeiling = std::int64_t{1} << 40;

/// The keys of the quotation rows.
namespace quotation_key {
inline constexpr std::string_view resolveCells = "quotation.resolve.max_cells";
inline constexpr std::string_view resolveOpBytes =
    "quotation.resolve.max_op_bytes";
inline constexpr std::string_view previewCells = "quotation.preview.max_cells";
inline constexpr std::string_view previewOpBytes =
    "quotation.preview.max_op_bytes";
inline constexpr std::string_view overlayCells = "quotation.overlay.max_cells";
inline constexpr std::string_view overlayOpBytes =
    "quotation.overlay.max_op_bytes";
} // namespace quotation_key

/// What `resolveQuotations` may select and fold.
struct ResolveCeilings {
  std::uint32_t maxCells{10'000};
  std::uint64_t maxOpBytes{10 * 1024 * 1024};
  bool operator==(const ResolveCeilings &) const = default;
};

/// What a builder's preview may select and fold when its caller names no
/// budget.
struct PreviewCeilings {
  std::uint32_t maxCells{500};
  std::uint64_t maxOpBytes{10 * 1024 * 1024};
  bool operator==(const PreviewCeilings &) const = default;
};

/// What the quotation-builder overlay's preview may select and fold.
struct OverlayCeilings {
  std::uint32_t maxCells{200};
  std::uint64_t maxOpBytes{1024 * 1024};
  bool operator==(const OverlayCeilings &) const = default;
};

inline constexpr std::array kResolveLimitRows{
    limitRow<&ResolveCeilings::maxCells>(
        quotation_key::resolveCells, "cells",
        "cells one quotation's selector may select when it is resolved into "
        "an arena; past it the quotation is left unresolved as too large"),
    limitRow<&ResolveCeilings::maxOpBytes>(
        quotation_key::resolveOpBytes, "bytes",
        "bytes of operations a foreign store may hold for a quotation of it "
        "to be resolved; a larger store is left unresolved as too large",
        "", {.max = kQuotationByteCeiling}),
};

inline constexpr std::array kPreviewLimitRows{
    limitRow<&PreviewCeilings::maxCells>(
        quotation_key::previewCells, "cells",
        "cells a quotation builder's preview may select when its caller names "
        "no budget; past it the preview is too large"),
    limitRow<&PreviewCeilings::maxOpBytes>(
        quotation_key::previewOpBytes, "bytes",
        "bytes of operations a foreign store may hold for a builder's preview "
        "when its caller names no budget; a larger store is too large",
        "", {.max = kQuotationByteCeiling}),
};

inline constexpr std::array kOverlayLimitRows{
    limitRow<&OverlayCeilings::maxCells>(
        quotation_key::overlayCells, "cells",
        "cells the quotation-builder overlay's preview may select; past it "
        "the preview is too large"),
    limitRow<&OverlayCeilings::maxOpBytes>(
        quotation_key::overlayOpBytes, "bytes",
        "bytes of operations a foreign store may hold for the overlay's "
        "preview; a larger store is too large",
        "", {.max = kQuotationByteCeiling}),
};

/// Every quotation limit in force for the process.
struct QuotationLimits {
  ResolveCeilings resolve{};
  PreviewCeilings preview{};
  OverlayCeilings overlay{};
  bool operator==(const QuotationLimits &) const = default;
};

/// The process-wide holder of the limits in force.
[[nodiscard]] inline LiveLimits<QuotationLimits> &liveQuotationLimits() {
  static LiveLimits<QuotationLimits> live;
  return live;
}
/// The limits in force now; read where a bound is checked.
[[nodiscard]] inline const QuotationLimits &quotationLimits() noexcept {
  return liveQuotationLimits().get();
}
/// Replaces the limits in force. Thread-safe.
inline void setQuotationLimits(QuotationLimits limits) {
  liveQuotationLimits().publish(std::move(limits));
}

/// Puts @p limits in force and restores what was in force when it goes.
class ScopedQuotationLimits {
public:
  explicit ScopedQuotationLimits(QuotationLimits limits)
      : scope_(liveQuotationLimits(), std::move(limits)) {}

private:
  ScopedLiveLimits<QuotationLimits> scope_;
};

} // namespace xanadu

#endif // COMMON_XANADU_QUOTATION_LIMITS_HPP
