/**
 * @file shape_literal.hpp
 * @brief The shape and dimension literals of the languages other than VQL.
 *
 * Vicon, Vprolog, VLACE, VPL and VAgent write a shape as VQL does, in braces:
 *
 *     { +d.step: 2, !d.tag, * }
 *
 * A literal is calls of std:shape, the library whose shapes are VQL's cell for
 * cell, so a parser reads one into the calls its language already has and the
 * compiler learns nothing. The rules are read here, once for all five. A
 * dimension outside braces is a value: `d.x` (or `+d.x`) is the dimension's
 * own cell, and `-d.x` and `~d.x` are a path of one step, which holds that
 * cell and the way along it.
 *
 * Device-free and free of any one language: a parser hands in the tokens and
 * the nodes (readShapeRule's Syntax).
 */
#ifndef COMMON_XANADU_SHAPE_LITERAL_HPP
#define COMMON_XANADU_SHAPE_LITERAL_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "common/xanadu/vortex/module_signature.hpp"

namespace xanadu {

/// The library a literal calls.
inline constexpr std::string_view shapeModulePath = "std:shape";

/// How many characters of @p text, from its start, are a dimension literal: a
/// sign, if there is one, then `d.` and names joined by dots, with nothing
/// between them. Zero when it starts with none.
[[nodiscard]] constexpr std::size_t
dimensionLiteralLength(const std::string_view text) {
  const auto named = [&](const std::size_t at) {
    return at < text.size() &&
           ((text[at] >= 'a' && text[at] <= 'z') ||
            (text[at] >= 'A' && text[at] <= 'Z') ||
            (text[at] >= '0' && text[at] <= '9') || text[at] == '_');
  };
  std::size_t at =
      text.starts_with('+') || text.starts_with('-') || text.starts_with('~')
          ? 1
          : 0;
  if (!text.substr(at).starts_with("d.") || !named(at + 2)) return 0;
  ++at;
  while (at < text.size() && text[at] == '.' && named(at + 1)) {
    ++at;
    while (named(at)) ++at;
  }
  return at;
}

/// What a parser tells apart in a shape rule beside a dimension.
enum class ShapeMark : std::uint8_t {
  All,      ///< `*`
  Nothing,  ///< `!*`
  Not,      ///< `!` before a dimension
  Value,    ///< `:`
  Default,  ///< `?:`
  Computed, ///< `:=`
  Pivot,    ///< `<=>`
};

/// The routines of std:shape the literals of one program call, each under a
/// name no program can write, so none hides it.
class ShapeRoutines {
public:
  /// The name a call of the routine @p routine is written with.
  std::string use(const std::string_view routine) {
    used_.emplace(routine);
    return local(routine);
  }
  [[nodiscard]] static std::string local(const std::string_view routine) {
    return "{" + std::string{routine} + "}";
  }
  /// Whether a call of @p name is one that a literal is written as.
  [[nodiscard]] static bool isLocal(const std::string_view name) {
    return name.starts_with('{');
  }
  /// The routines another program part calls, too.
  void add(const ShapeRoutines &other) {
    used_.insert(other.used_.begin(), other.used_.end());
  }
  [[nodiscard]] bool empty() const noexcept { return used_.empty(); }
  /// What the program imports of std:shape for its literals.
  [[nodiscard]] std::vector<zigzag::vortex::abi::ImportedName> imports() const {
    std::vector<zigzag::vortex::abi::ImportedName> out;
    for (const auto &routine : used_)
      out.emplace_back(routine).local = local(routine);
    return out;
  }

private:
  std::set<std::string, std::less<>> used_;
};

/// The call that makes the value of the dimension literal @p written.
/// @p syntax is readShapeRule's.
template <class Syntax>
typename Syntax::Expr dimensionValue(Syntax &syntax, std::string written) {
  const bool signedWay = written.starts_with('-') || written.starts_with('~');
  if (written.starts_with('+')) written.erase(0, 1);
  std::vector<typename Syntax::Expr> arguments;
  arguments.push_back(syntax.text(std::move(written)));
  return syntax.call(signedWay ? "step" : "dimension", std::move(arguments));
}

/// Reads one rule of a shape literal, up to the separator or the brace after
/// it, into the expression that makes the shape of that rule alone. An
/// expression that opens with no dimension or mark is a shape itself.
///
/// @p Syntax has the types Expr and Error, and
///   - `bool take(ShapeMark)`: takes the mark when it comes next;
///   - `std::optional<std::string> dimension()`: takes a dimension literal
///     when it comes next, its sign too;
///   - `std::expected<Expr, Error> value()`: an expression of the language;
///   - `static bool plain(const Expr &)`: whether it is a literal scalar;
///   - `Expr text(std::string)`: a text literal;
///   - `Expr call(std::string_view routine, std::vector<Expr>)`;
///   - `Error error(std::string message)`.
template <class Syntax>
std::expected<typename Syntax::Expr, typename Syntax::Error>
readShapeRule(Syntax &syntax) {
  using Expr      = typename Syntax::Expr;
  const auto call = [&](const std::string_view routine, auto &&...arguments) {
    std::vector<Expr> given;
    (given.push_back(std::forward<decltype(arguments)>(arguments)), ...);
    return syntax.call(routine, std::move(given));
  };
  const auto refuse = [&](std::string message) {
    return std::unexpected(syntax.error(std::move(message)));
  };
  if (syntax.take(ShapeMark::Nothing))
    return call("wildcard", syntax.text("!*"));
  if (syntax.take(ShapeMark::All)) return call("wildcard", syntax.text("*"));
  const bool negated = syntax.take(ShapeMark::Not);
  const auto written = syntax.dimension();
  if (!written) {
    if (negated) return refuse("a '!' in a shape stands before a dimension");
    return syntax.value();
  }
  const std::string rule = (negated ? "!" : "") + *written;
  const bool pivots      = syntax.take(ShapeMark::Pivot);
  const bool computes    = !pivots && syntax.take(ShapeMark::Computed);
  if (negated && (pivots || computes))
    return refuse("the shape rule '" + rule +
                  "' says there is no link, so it " +
                  (pivots ? "goes along no other dimension" : "has no value"));
  if (pivots) {
    const auto to = syntax.dimension();
    if (!to)
      return refuse("the shape rule '" + rule +
                    " <=>' goes along another dimension, written after it");
    for (const auto &each : {*written, *to})
      if (each.starts_with('-') || each.starts_with('~'))
        return refuse(
            "a pivot names two dimensions, not a way along either: '" + each +
            "'");
    return call("pivot", syntax.text(*written), syntax.text(*to));
  }
  if (computes) {
    if (written->starts_with('~'))
      return refuse("the shape rule '" + rule +
                    "' goes both ways; a computed dimension goes one");
    auto answer = syntax.value();
    if (!answer) return answer;
    // A name alone may be a function's, so only a literal is known for a value
    // that every cell has.
    const bool constant = Syntax::plain(*answer);
    return call(constant ? "constant" : "computed", syntax.text(*written),
                std::move(*answer));
  }
  const bool fallback = syntax.take(ShapeMark::Default);
  if (!fallback && !syntax.take(ShapeMark::Value))
    return call(negated ? "lacks" : "has", syntax.text(*written));
  if (negated)
    return refuse("the shape rule '" + rule +
                  "' says there is no link, so it takes no value");
  if (fallback && written->starts_with('~'))
    return refuse("the shape rule '" + rule +
                  "' goes both ways; a default links one");
  auto value = syntax.value();
  if (!value) return value;
  return call(fallback ? "fallback" : "has_value", syntax.text(*written),
              std::move(*value));
}

/// The shape with the rules of each of @p shapes, in order. @p shapes is not
/// empty.
template <class Syntax>
typename Syntax::Expr combinedShape(Syntax &syntax,
                                    std::vector<typename Syntax::Expr> shapes) {
  // Halves, so that a rule is copied once for each doubling and not once for
  // each rule after it.
  while (shapes.size() > 1) {
    std::vector<typename Syntax::Expr> halved;
    for (std::size_t i = 0; i + 1 < shapes.size(); i += 2) {
      std::vector<typename Syntax::Expr> both;
      both.push_back(std::move(shapes[i]));
      both.push_back(std::move(shapes[i + 1]));
      halved.push_back(syntax.call("combine", std::move(both)));
    }
    if (shapes.size() % 2 != 0) halved.push_back(std::move(shapes.back()));
    shapes = std::move(halved);
  }
  return std::move(shapes.front());
}

/// What `{}` is told where braces hold nothing but a shape.
inline constexpr std::string_view emptyShapeMessage =
    "an empty shape is written {!*}: a cell with no links";

} // namespace xanadu

#endif // COMMON_XANADU_SHAPE_LITERAL_HPP
