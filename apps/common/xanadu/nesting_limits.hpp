/**
 * @file nesting_limits.hpp
 * @brief The nesting bounds of values that are read or written by native
 *        recursion and have no parser of their own, as `system://settings`
 *        rows (design/projects/limits-as-settings.md §3.5, card L4).
 *
 * Standard library only. Three kinds of value nest without a source language
 * parsing them:
 *
 *  - a result a mesh evaluation hands back (a VPL enclosure, a Prolog term, a
 *    Vlace value), copied into cells by a function that recurses once per
 *    level;
 *  - a lens URI that names other lenses (`union:a|b|c`), opened by a function
 *    that opens each member the same way;
 *  - a JSON config document, read and written by recursive descent.
 *
 * Each had a constant in the code or no bound at all; a result of 100000
 * nested enclosures, a `union:union:union:...` URI or a config file of 100000
 * open brackets was a crash. Every row's `max` is the stack one level costs,
 * from `tests/xuzz/native_stack_limits_test.cpp`.
 */
#ifndef COMMON_XANADU_NESTING_LIMITS_HPP
#define COMMON_XANADU_NESTING_LIMITS_HPP

#include <array>
#include <cstddef>
#include <string_view>

#include "common/xanadu/limit_row.hpp"
#include "common/xanadu/limit_snapshot.hpp"

namespace xanadu {

namespace nesting_key {
inline constexpr std::string_view vplEnclosure =
    "mesh.result.max_vpl_enclosure";
inline constexpr std::string_view prologTerm = "mesh.result.max_prolog_nesting";
inline constexpr std::string_view vlaceValue = "mesh.result.max_vlace_nesting";
inline constexpr std::string_view lensUnion  = "lens.union.max_nesting";
inline constexpr std::string_view configJson = "config.json.max_nesting";
} // namespace nesting_key

struct NestingLimits {
  /// Enclosures one VPL result may nest. The two defaults below were
  /// constants in `frontend_runner.cpp`.
  std::size_t vplEnclosure{64};
  /// Arguments one Prolog result term may nest.
  std::size_t prologTerm{512};
  /// Constructors one Vlace result value may nest.
  std::size_t vlaceValue{512};
  /// Lenses one `union:` URI may open inside another. The deepest in this
  /// repository's sources and tests is 1.
  std::size_t lensUnion{64};
  /// Arrays and objects one JSON config document may nest. The deepest
  /// document in this repository's sources and tests is 4.
  std::size_t configJson{64};
  bool operator==(const NestingLimits &) const = default;
};

inline constexpr std::array kNestingLimitRows{
    limitRow<&NestingLimits::vplEnclosure>(
        nesting_key::vplEnclosure, "levels",
        "enclosures one VPL result may nest before the mesh refuses to hand "
        "it back",
        "each level is native recursion in the function that copies the "
        "result into cells",
        nativeDepthBounds(1024)),
    limitRow<&NestingLimits::prologTerm>(
        nesting_key::prologTerm, "levels",
        "arguments one Prolog result term may nest before the mesh refuses to "
        "hand it back",
        "each level is native recursion in the function that captures the "
        "term",
        nativeDepthBounds(2560)),
    limitRow<&NestingLimits::vlaceValue>(
        nesting_key::vlaceValue, "levels",
        "constructors one Vlace result value may nest before the mesh "
        "refuses to hand it back",
        "each level is native recursion in the function that forces and "
        "copies the value",
        nativeDepthBounds(1024)),
    limitRow<&NestingLimits::lensUnion>(
        nesting_key::lensUnion, "levels",
        "lenses one `union:` lens URI may open inside another",
        "each level is native recursion in the function that opens the URI",
        nativeDepthBounds(1024)),
    limitRow<&NestingLimits::configJson>(
        nesting_key::configJson, "levels",
        "arrays and objects one JSON config document may nest",
        "each level is native recursion in the function that reads or writes "
        "the document",
        nativeDepthBounds(2048)),
};

/// The nesting limits in force, read where a result is copied, a lens URI is
/// opened and a config document is read. `EngineLimits::applyLanguages` is the
/// writer.
[[nodiscard]] inline LimitSnapshot<NestingLimits> &nestingSnapshot() {
  static LimitSnapshot<NestingLimits> snapshot;
  return snapshot;
}
using ScopedNestingLimits = ScopedLimitSnapshot<NestingLimits>;

} // namespace xanadu

#endif // COMMON_XANADU_NESTING_LIMITS_HPP
