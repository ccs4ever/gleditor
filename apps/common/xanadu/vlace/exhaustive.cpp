/**
 * @file exhaustive.cpp
 * @brief Maranget's check ("Warnings for pattern matching", 2007): the rows of
 *        patterns are taken apart constructor by constructor until a row of
 *        values is found that no row of patterns matches, or none is left.
 */
#include "common/xanadu/vlace/exhaustive.hpp"

#include <algorithm>
#include <ranges>
#include <span>
#include <utility>
#include <variant>

namespace xanadu::vlace {

namespace {

/// The name that stands for the constructor of every tuple.
const std::string kTuple{"(,)"};

/// How many rows the check may look at, and how deep it may go, before it
/// gives up: the work can double with each column.
constexpr std::size_t kMostRows  = 200'000;
constexpr std::size_t kMostDepth = 500;

/// A pattern, or null for one that matches anything.
using Cell = const PatternNode *;
using Row  = std::vector<Cell>;

bool matchesAll(const Cell cell) {
  return cell == nullptr || std::holds_alternative<PWildcard>(cell->node) ||
         std::holds_alternative<PVar>(cell->node);
}

/// The constructor @p cell looks for, if it looks for one.
std::optional<std::string> constructorOf(const Cell cell) {
  if (cell == nullptr) return std::nullopt;
  if (const auto *term = std::get_if<PConstructor>(&cell->node))
    return term->ctor;
  if (const auto *record = std::get_if<PRecord>(&cell->node))
    return record->ctor;
  if (std::holds_alternative<PTuple>(cell->node)) return kTuple;
  return std::nullopt;
}

std::string writtenValue(const std::string &constructor,
                         const std::span<const std::string> parts) {
  const auto joined = [&](const std::string_view between) {
    std::string out;
    for (const auto &part : parts) {
      if (!out.empty()) out += between;
      out += part;
    }
    return out;
  };
  if (constructor == "Nil") return "[]";
  if (constructor == "Cons") return "(" + joined(" : ") + ")";
  if (constructor == kTuple) return "(" + joined(", ") + ")";
  return parts.empty() ? constructor
                       : "(" + constructor + " " + joined(" ") + ")";
}

class Search {
public:
  explicit Search(const DataTypes &types) : types_(types) {}

  /// Values for @p width columns that no row of @p rows matches.
  std::optional<std::vector<std::string>> missed(const std::vector<Row> &rows,
                                                 const std::size_t width) {
    if (rows.empty()) return std::vector<std::string>(width, "_");
    looked_ += rows.size();
    if (width == 0 || looked_ > kMostRows || depth_ >= kMostDepth)
      return std::nullopt;
    ++depth_;
    auto out = ofFirstColumn(rows, width);
    --depth_;
    return out;
  }

private:
  std::optional<std::vector<std::string>>
  ofFirstColumn(const std::vector<Row> &rows, const std::size_t width) {
    std::vector<std::string> met;
    for (const auto &row : rows)
      if (auto constructor = constructorOf(row.front());
          constructor && !std::ranges::contains(met, *constructor))
        met.push_back(*std::move(constructor));

    std::vector<std::string> all;
    if (!met.empty())
      all = met.front() == kTuple ? met : types_.siblings(met.front());
    const auto unmet = std::ranges::find_if(all, [&](const std::string &name) {
      return !std::ranges::contains(met, name);
    });
    if (!all.empty() && unmet == all.end()) {
      for (const auto &constructor : all) {
        const auto arity = arityOf(constructor, rows);
        auto rest =
            missed(takenApart(rows, constructor, arity), arity + width - 1);
        if (!rest) continue;
        const auto parts = std::span{*rest}.first(arity);
        std::vector out{writtenValue(constructor, parts)};
        out.insert(out.end(),
                   rest->begin() + static_cast<std::ptrdiff_t>(arity),
                   rest->end());
        return out;
      }
      return std::nullopt;
    }

    // Some value of this column is met only by the patterns that match all.
    std::vector<Row> others;
    for (const auto &row : rows)
      if (matchesAll(row.front()))
        others.emplace_back(row.begin() + 1, row.end());
    auto rest = missed(others, width - 1);
    if (!rest) return std::nullopt;
    std::string first{"_"};
    if (unmet != all.end())
      first = writtenValue(*unmet,
                           std::vector<std::string>(types_.arity(*unmet), "_"));
    rest->insert(rest->begin(), std::move(first));
    return rest;
  }

  std::size_t arityOf(const std::string &constructor,
                      const std::vector<Row> &rows) const {
    if (constructor != kTuple) return types_.arity(constructor);
    std::size_t widest = 0;
    for (const auto &row : rows)
      if (row.front() != nullptr)
        if (const auto *tuple = std::get_if<PTuple>(&row.front()->node))
          widest = std::max(widest, tuple->elems.size());
    return widest;
  }

  /// The rows that may match a value of @p constructor, its parts in place of
  /// the first column.
  std::vector<Row> takenApart(const std::vector<Row> &rows,
                              const std::string &constructor,
                              const std::size_t arity) const {
    std::vector<Row> out;
    for (const auto &row : rows) {
      const Cell first = row.front();
      const bool any   = matchesAll(first);
      if (!any && constructorOf(first) != constructor) continue;
      Row parts(arity, nullptr);
      const auto place = [&](const std::size_t at, const Pattern &part) {
        if (at < arity) parts[at] = part.get();
      };
      if (!any) {
        if (const auto *term = std::get_if<PConstructor>(&first->node)) {
          for (std::size_t i = 0; i < term->args.size(); ++i)
            place(i, term->args[i]);
        } else if (const auto *tuple = std::get_if<PTuple>(&first->node)) {
          for (std::size_t i = 0; i < tuple->elems.size(); ++i)
            place(i, tuple->elems[i]);
        } else if (const auto *record = std::get_if<PRecord>(&first->node)) {
          for (const auto &[name, part] : record->fields)
            if (const auto at = types_.fieldPlace(constructor, name))
              place(*at, part);
        }
      }
      parts.insert(parts.end(), row.begin() + 1, row.end());
      out.push_back(std::move(parts));
    }
    return out;
  }

  const DataTypes &types_;
  std::size_t looked_{0};
  std::size_t depth_{0};
};

} // namespace

std::optional<std::string>
uncoveredValue(const std::vector<const PatternNode *> &patterns,
               const DataTypes &types) {
  std::vector<Row> rows;
  rows.reserve(patterns.size());
  for (const auto *pattern : patterns) rows.push_back({pattern});
  auto missed = Search{types}.missed(rows, 1);
  if (!missed) return std::nullopt;
  return std::move(missed->front());
}

} // namespace xanadu::vlace
