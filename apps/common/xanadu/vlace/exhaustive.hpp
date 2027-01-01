/**
 * @file exhaustive.hpp
 * @brief Whether the patterns of a `case` cover every value (§5.5).
 */
#ifndef COMMON_XANADU_VLACE_EXHAUSTIVE_HPP
#define COMMON_XANADU_VLACE_EXHAUSTIVE_HPP

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vlace/ast.hpp"

namespace xanadu::vlace {

/// What the check asks about the data types of a program.
class DataTypes {
public:
  DataTypes()                             = default;
  DataTypes(const DataTypes &)            = delete;
  DataTypes &operator=(const DataTypes &) = delete;
  virtual ~DataTypes()                    = default;
  /// Every constructor of the type that @p constructor belongs to, itself
  /// among them; empty when it is none.
  [[nodiscard]] virtual std::vector<std::string>
  siblings(const std::string &constructor) const = 0;
  /// How many parts a value of @p constructor has.
  [[nodiscard]] virtual std::size_t
  arity(const std::string &constructor) const = 0;
  /// The place of a record constructor's field @p field among its parts.
  [[nodiscard]] virtual std::optional<std::size_t>
  fieldPlace(const std::string &constructor, std::string_view field) const = 0;
};

/// A value that none of @p patterns matches, written as a pattern, or nothing
/// when they match every value. Literals never cover a type: there is always
/// another number or text. Patterns so entangled that the answer would take
/// too long count as covering; a value they leave out fails when it is met.
[[nodiscard]] std::optional<std::string>
uncoveredValue(const std::vector<const PatternNode *> &patterns,
               const DataTypes &types);

} // namespace xanadu::vlace

#endif // COMMON_XANADU_VLACE_EXHAUSTIVE_HPP
