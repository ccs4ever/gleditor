// Typed query failures shared by the compiler, the executor and VQLEngine.
#pragma once

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "common/xanadu/zigzag/budget_exhausted.hpp"

namespace xanadu::vql {

/// Why a query did not produce cells. This is the one category enum for the
/// compiler (CompilationResult), the executor and VQLEngine::tryExecute.
enum class QueryErrorCategory : std::uint8_t {
  Parse,        ///< source text is not VQL
  Malformed,    ///< well-formed syntax that the caller got wrong (arguments)
  Unsupported,  ///< a feature the Vortex lowering does not cover yet
  Unknown,      ///< a name (function, generator) that is not defined
  TypeContract, ///< a type or contract violation
  Runtime,      ///< the VM or a store failed while running the program
  Budget,       ///< a work, cycle or depth limit was exhausted
  /// Pre-typed spelling of "the compiler refused this query": every
  /// compile-time refusal is Unsupported unless a throw site says otherwise.
  Compile = Unsupported,
};

struct QueryError {
  using Category = QueryErrorCategory;

  Category category{Category::Runtime};
  std::string message;
  /// The `system://settings` row a limit stop names; data carried from the
  /// VM stop, never read back out of the message.
  std::optional<std::string_view> limitKey;
};

/// A refusal that is not a malformed request: Unsupported, Unknown, Runtime
/// or Budget. Derives from runtime_error so callers can tell it apart from
/// std::invalid_argument, which is reserved for Malformed source.
class QueryRefusal : public std::runtime_error {
public:
  QueryRefusal(QueryErrorCategory category, const std::string &message)
      : std::runtime_error(message), category_(category) {}
  /// A refusal at a limit that is a `system://settings` row: @p limitKey is
  /// that row's key, held as data and never read back out of the message.
  QueryRefusal(QueryErrorCategory category, const std::string &message,
               const std::string_view limitKey)
      : std::runtime_error(message), category_(category), limitKey_(limitKey) {}

  [[nodiscard]] QueryErrorCategory category() const noexcept {
    return category_;
  }
  [[nodiscard]] std::optional<std::string_view> limitKey() const noexcept {
    return limitKey_;
  }

private:
  QueryErrorCategory category_;
  std::optional<std::string_view> limitKey_;
};

/// A limit stop of a syntax walk that has always reported by
/// `std::invalid_argument` (the capture scan): the same type, so no handler
/// changes, carrying the row's key.
class LimitedInvalidArgument : public std::invalid_argument {
public:
  LimitedInvalidArgument(const std::string &message,
                         const std::string_view limitKey)
      : std::invalid_argument(message), limitKey_(limitKey) {}
  [[nodiscard]] std::string_view limitKey() const noexcept { return limitKey_; }

private:
  std::string_view limitKey_;
};

/// The row key a caught compile failure stands for, or nothing when its site
/// names none. Dispatches on the type, never on the message.
[[nodiscard]] inline std::optional<std::string_view>
compileLimitKeyOf(const std::exception &error) noexcept {
  if (const auto *refusal = dynamic_cast<const QueryRefusal *>(&error))
    return refusal->limitKey();
  if (const auto *limited =
          dynamic_cast<const LimitedInvalidArgument *>(&error))
    return limited->limitKey();
  return zigzag::limitKeyOf(error);
}

} // namespace xanadu::vql
