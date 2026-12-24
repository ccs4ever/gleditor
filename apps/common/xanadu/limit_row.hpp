/**
 * @file limit_row.hpp
 * @brief One limit as data: its `system://settings` key, bounds, unit, notes
 *        and the member of its owning struct it reads and writes
 *        (design/projects/limits-as-settings.md §3.1).
 *
 * Standard library only, so a header that owns a limits struct can put its
 * table beside the struct (`runtime_limits.hpp` is the model) without
 * depending on `system_docs` or `limits.hpp`, which sit above it. The table is
 * the one source for the seeded row, the reader, the notes and the tests: a
 * default is the member initialiser of the struct and is read back from it,
 * never written a second time.
 */
#ifndef COMMON_XANADU_LIMIT_ROW_HPP
#define COMMON_XANADU_LIMIT_ROW_HPP

#include <algorithm>
#include <cstdint>
#include <limits>
#include <string_view>
#include <type_traits>

#include "common/xanadu/native_stack.hpp"

namespace xanadu {

/// The integer range a row accepts, both ends inclusive. A bound a setting
/// does not state is the member's own type maximum (clamped to int64, the type
/// a setting is stored as).
struct LimitBounds {
  std::int64_t min{1};
  std::int64_t max{std::numeric_limits<std::int64_t>::max()};
};

/// The real range a real row accepts, both ends inclusive. A bound a real row
/// does not state is the member's own finite range, so a value the member
/// cannot hold is refused, never rounded.
struct RealLimitBounds {
  double min{std::numeric_limits<double>::lowest()};
  double max{std::numeric_limits<double>::max()};
};

/// One limit of the struct @p Owner. `get` and `set` are stateless, so a row
/// is a literal type and a table of them is `constexpr`. A row has one type:
/// an integer row fills `min`, `max`, `fallback`, `get` and `set`; a real row
/// (`real` true) fills `realMin`, `realMax`, `realFallback`, `getReal` and
/// `setReal` and leaves the integer fields zero. Neither converts to the
/// other.
template <class Owner> struct LimitRow {
  std::string_view
      key; ///< `system://settings` name, e.g. `vql.shape.max_depth`
  std::string_view unit; ///< what one unit is: "frames", "bytes", "cells"
  std::string_view role; ///< what the limit bounds
  std::string_view cost; ///< what raising it costs; empty when nothing to say
  std::int64_t min;
  std::int64_t max;
  std::int64_t
      fallback; ///< the default, read from `Owner{}` when the row is built
  std::int64_t (*get)(const Owner &) noexcept;
  void (*set)(Owner &, std::int64_t) noexcept;
  bool real{false};
  double realMin{0.0};
  double realMax{0.0};
  double realFallback{0.0};
  double (*getReal)(const Owner &) noexcept {nullptr};
  void (*setReal)(Owner &, double) noexcept {nullptr};
};

/// The most a settings edit may raise a hostile-input guard above its default,
/// when nothing the code already enforced is larger (approval 7: a ceiling a
/// setting cannot exceed, so raising the bound never removes the protection).
inline constexpr std::int64_t kHostileCeilingFactor = 16;

/// The `max` of a duration row (milliseconds) that is not a guard against
/// untrusted input: a day is longer than any retry or wait a person means, and
/// keeps a millisecond count inside 32 bits.
inline constexpr std::int64_t kDurationCeilingMs = 86'400'000;

/// The bounds of a row that guards against untrusted input whose default is
/// @p fallback: `max` is `kHostileCeilingFactor` times the default, or
/// @p enforcedCeiling when the code already refused nothing above that and it
/// is larger. Never unbounded, and never below the default.
[[nodiscard]] consteval LimitBounds
hostileBounds(const std::int64_t fallback,
              const std::int64_t enforcedCeiling = 0,
              const std::int64_t min             = 1) {
  return {.min = min,
          .max = std::max(fallback * kHostileCeilingFactor, enforcedCeiling)};
}

/// The bounds of a row whose value is a depth the code reaches by native
/// recursion (design/projects/limits-as-settings.md §3.5): `max` is the most
/// levels that fit the native-stack budget when one level costs
/// @p bytesPerLevel, the worst frame measured for the row, rounded up. The
/// measurement is `tests/xuzz/native_stack_limits_test.cpp`, which fails when
/// a level costs more than the number written here.
///
/// @p defaultDepth is the row's own default, for a row whose default already
/// costs more than the budget: its `max` is the default, so no setting adds to
/// it, and the test holds it to the whole stack instead of the budget. §3.5
/// lists every such row. @p ceiling is a max the row already had (four times
/// the default for a recursion over hostile input): the stack budget may only
/// lower a max, never raise one.
[[nodiscard]] consteval LimitBounds
nativeDepthBounds(const std::int64_t bytesPerLevel,
                  const std::int64_t defaultDepth = 0,
                  const std::int64_t ceiling = std::numeric_limits<std::int64_t>::max()) {
  return {.min = 1,
          .max = std::min(ceiling,
                          std::max(static_cast<std::int64_t>(
                                       kNativeStackBudgetBytes) /
                                       bytesPerLevel,
                                   defaultDepth))};
}

namespace detail {

template <class Member> struct MemberTraits;
template <class Owner, class Field> struct MemberTraits<Field Owner::*> {
  using owner = Owner;
  using field = Field;
};

} // namespace detail

/// The row for `Member`, a pointer to an unsigned or signed integral member of
/// a literal struct. Its default is that member's initialiser, and its `max` is
/// the member type's, so a value the member cannot hold is refused, not
/// truncated.
template <auto Member>
[[nodiscard]] consteval auto
limitRow(const std::string_view key, const std::string_view unit,
         const std::string_view role, const std::string_view cost = {},
         const LimitBounds bounds = {}) {
  using Traits = detail::MemberTraits<decltype(Member)>;
  using Owner  = typename Traits::owner;
  using Field  = typename Traits::field;
  static_assert(std::is_integral_v<Field> && !std::is_same_v<Field, bool>,
                "a limit row reads an integral member");
  constexpr auto typeMax =
      static_cast<std::uint64_t>(std::numeric_limits<Field>::max());
  constexpr auto int64Max =
      static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
  const auto ceiling =
      static_cast<std::int64_t>(std::min<std::uint64_t>(typeMax, int64Max));
  return LimitRow<Owner>{
      .key      = key,
      .unit     = unit,
      .role     = role,
      .cost     = cost,
      .min      = bounds.min,
      .max      = std::min(bounds.max, ceiling),
      .fallback = static_cast<std::int64_t>(Owner{}.*Member),
      .get =
          [](const Owner &owner) noexcept {
            return static_cast<std::int64_t>(owner.*Member);
          },
      .set =
          [](Owner &owner, const std::int64_t value) noexcept {
            owner.*Member = static_cast<Field>(value);
          },
  };
}

/// The row for `Member`, a pointer to a double member of a literal
/// struct. Its default is that member's initialiser, bit for bit: it is read
/// from `Owner{}`, never written a second time. `bounds` must be finite and
/// hold the default; a non-finite value is never a value of the row.
template <auto Member>
[[nodiscard]] consteval auto
realRow(const std::string_view key, const std::string_view unit,
        const std::string_view role, const std::string_view cost = {},
        const RealLimitBounds bounds = {}) {
  using Traits = detail::MemberTraits<decltype(Member)>;
  using Owner  = typename Traits::owner;
  using Field  = typename Traits::field;
  static_assert(std::is_same_v<Field, double>,
                "a real row reads a double member, so no bit is lost");
  const double fallback = static_cast<double>(Owner{}.*Member);
  if (!(bounds.min <= fallback && fallback <= bounds.max) ||
      !(bounds.min > -std::numeric_limits<double>::infinity()) ||
      !(bounds.max < std::numeric_limits<double>::infinity()))
    throw "a real row's range must be finite and hold its default";
  return LimitRow<Owner>{
      .key          = key,
      .unit         = unit,
      .role         = role,
      .cost         = cost,
      .min          = 0,
      .max          = 0,
      .fallback     = 0,
      .get          = nullptr,
      .set          = nullptr,
      .real         = true,
      .realMin      = bounds.min,
      .realMax      = bounds.max,
      .realFallback = fallback,
      .getReal =
          [](const Owner &owner) noexcept {
            return static_cast<double>(owner.*Member);
          },
      .setReal =
          [](Owner &owner, const double value) noexcept {
            owner.*Member = static_cast<Field>(value);
          },
  };
}

} // namespace xanadu

#endif // COMMON_XANADU_LIMIT_ROW_HPP
