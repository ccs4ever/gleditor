/**
 * @file answer.cpp
 * @brief Reads a solution's cells back as the terms they stand for.
 */
#include "common/xanadu/vprolog/answer.hpp"

#include <memory>
#include <optional>
#include <string_view>
#include <utility>

#include "common/xanadu/shape_literal.hpp"
#include "common/xanadu/vortex/result_text.hpp"
#include "common/xanadu/vortex/string_mark.hpp"

namespace xanadu::vprolog {

namespace {

using zigzag::CellRef;

/// How deep terms may stand in one another: the writer recurses on them. A
/// list's elements stand side by side, however many.
constexpr std::size_t deepestTerm = 1000;

class TermReader {
public:
  explicit TermReader(zigzag::vortex::VortexCore &core)
      : core_(core), logic_(core.vlog()) {}

  /// The term @p cell stands for; nullopt for one that is too deep or names a
  /// cell that is not there.
  std::optional<Term> read(const CellRef cell, const std::size_t depth = 0) {
    const auto held = zigzag::vortex::termCell(core_, logic_, cell);
    if (!held || depth > deepestTerm) return std::nullopt;
    if (zigzag::vortex::isUnevaluated(core_, *held))
      return Var{.name = std::string{zigzag::vortex::lazyText}};
    if (logic_.isUnbound(*held)) {
      const auto name = logic_.nameOfVar(*held);
      return Var{.name = name && !name->empty() ? *name
                                                : "_G" + std::to_string(*held)};
    }
    auto &arena = core_.arena();
    if (const auto named = arena.handleTarget(*held)) return Reference{*named};
    switch (arena.valueKindOf(*held)) {
    case ValueKind::Int64:
      if (const auto number = arena.asInt64(*held)) return Number{*number};
      break;
    case ValueKind::Double:
      if (const auto number = arena.asDouble(*held)) return Number{*number};
      break;
    case ValueKind::Bool:
      if (const auto truth = arena.asBool(*held))
        return Atom{*truth ? "true" : "false"};
      break;
    default:
      break;
    }
    std::string text{arena.textOf(*held)};
    const auto args = logic_.argumentsOf(*held);
    if (args.empty()) return readText(*held, std::move(text));
    if (text == "." && args.size() == 2) return readList(*held, depth);
    Compound call{.functor = std::move(text)};
    for (const auto each : args) {
      auto argument = read(each, depth + 1);
      if (!argument) return std::nullopt;
      call.args.push_back(std::move(*argument));
    }
    return call;
  }

private:
  Term readText(const CellRef cell, std::string text) {
    if (isEmptyList(cell)) return Atom{"[]"};
    if (zigzag::vortex::isString(core_, cell)) return String{std::move(text)};
    // The value of the literal d.x is that dimension's own cell.
    if (dimensionLiteralLength(text) == text.size() && !text.empty() &&
        core_.findDimension(text) == cell)
      return Compound{.functor = "dimension",
                      .args    = {String{std::move(text)}},
                      .literal = true};
    return Atom{std::move(text)};
  }

  [[nodiscard]] bool isEmptyList(const CellRef cell) const {
    return logic_.isNil(cell) || cell == core_.emptyListCell();
  }

  std::optional<Term> readList(const CellRef first, const std::size_t depth) {
    List list;
    CellRef rest = first;
    for (std::size_t limit = core_.arena().cellCount() + 1; limit > 0;
         --limit) {
      const auto cell = zigzag::vortex::termCell(core_, logic_, rest);
      if (!cell) return std::nullopt;
      const bool open = zigzag::vortex::isUnevaluated(core_, *cell) ||
                        logic_.isUnbound(*cell);
      if (!open && isEmptyList(*cell)) return list;
      const auto args =
          open ? std::vector<CellRef>{} : logic_.argumentsOf(*cell);
      if (args.size() != 2 || core_.arena().textOf(*cell) != ".") {
        auto tail = read(*cell, depth + 1);
        if (!tail) return std::nullopt;
        list.tail = std::make_shared<Term>(std::move(*tail));
        return list;
      }
      auto element = read(args[0], depth + 1);
      if (!element) return std::nullopt;
      list.elements.push_back(std::move(*element));
      rest = args[1];
    }
    return std::nullopt;
  }

  zigzag::vortex::VortexCore &core_;
  zigzag::Vlog logic_;
};

/// `X = value`, with the value's plain text where no term can be read: it goes
/// round, or is too deep.
std::string equation(TermReader &reader, const std::string &name,
                     const CellRef cell,
                     const zigzag::vortex::LogicSolution &solution) {
  const auto plain = solution.formatted.find(name);
  if (plain == solution.formatted.end()) return name + " = _";
  if (plain->second != zigzag::vortex::logic::kCyclicText)
    if (auto value = reader.read(cell))
      return formatTerm(Compound{
          .functor = "=", .args = {Var{.name = name}, std::move(*value)}});
  return name + " = " + plain->second;
}

} // namespace

Answers answersTo(Compiler &compiler, const CompiledQuery &query,
                  const std::size_t maxSolutions) {
  Answers answers;
  TermReader reader(compiler.core());
  compiler.eachSolution(
      query,
      [&](const zigzag::vortex::LogicSolution &solution) {
        std::string shown;
        for (const auto &[name, cell] : query.variables) {
          if (!shown.empty()) shown += ", ";
          shown += equation(reader, name, cell, solution);
        }
        answers.solutions.push_back(solution);
        answers.shown.push_back(std::move(shown));
        return true;
      },
      maxSolutions);
  return answers;
}

} // namespace xanadu::vprolog
