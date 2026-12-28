/**
 * @file vlog_bridge.cpp
 * @brief The one compound value shape across frontends (OAF-23 step 5): a
 *        VLACE value converted to and from the Vlog term that Vprolog, Vicon
 *        and VAgent beliefs share.
 *
 * A VLACE term keeps an arity header on `+d.grab` and its fields as slots
 * that may be thunks (lower_data.cpp); a Vlog term keeps its first argument
 * on `+d.grab` (zigzag/vlog.cpp). The layouts stay as they are, because the
 * header is what keeps VLACE's pattern match total with type checking off
 * and the slots are what keep it lazy; the converter forces a VLACE value
 * deeply and builds the Vlog term, and builds a VLACE term from a Vlog one.
 */
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <type_traits>
#include <variant>
#include <vector>

#include "common/xanadu/vlace/compiler.hpp"
#include "common/xanadu/vlace/lower_cards.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/vlog.hpp"

namespace xanadu::vlace {

namespace {

using zigzag::CellRef;
using zigzag::DimVector;

/// How deep a value may nest before the converter refuses it, so a cyclic
/// Vlog term (a rational tree) or a runaway structure stops.
constexpr std::size_t kMaxDepth = 10000;

std::unexpected<EvalError> refusal(std::string detail) {
  return std::unexpected(EvalError{.code   = CompileError::TypeMismatch,
                                   .detail = "vlace: " + std::move(detail),
                                   .loc    = {}});
}

} // namespace

std::expected<CellRef, EvalError> Compiler::toVlogTerm(const ValuePtr &value) {
  auto vlog   = core_.vlog();
  auto &arena = core_.arena();
  const auto convert =
      [&](const auto &self, const ValuePtr &v,
          const std::size_t depth) -> std::expected<CellRef, EvalError> {
    if (depth > kMaxDepth)
      return refusal("a value nested deeper than " + std::to_string(kMaxDepth) +
                     " has no Vlog term");
    auto forced = forceValue(v);
    if (!forced) return std::unexpected(std::move(forced.error()));
    const Value &w = **forced;
    switch (w.kind) {
    case Value::Kind::Int:
      return arena.makeScalarCell(w.i);
    case Value::Kind::Float:
      return arena.makeScalarCell(w.f);
    case Value::Kind::Bool:
      return arena.makeCell(w.b ? "true" : "false");
    case Value::Kind::Str:
      return arena.makeCell(w.s);
    case Value::Kind::Ctor: {
      if (w.args.size() < w.ctorArity)
        return refusal("the partial constructor " + w.tag +
                       " has no Vlog term");
      if (w.tag == "Nil") return vlog.makeNil();
      if (w.tag == "True" || w.tag == "False")
        return arena.makeCell(w.tag == "True" ? "true" : "false");
      std::vector<CellRef> args;
      args.reserve(w.args.size());
      for (const auto &arg : w.args) {
        arena.consumeWork();
        auto made = self(self, arg, depth + 1);
        if (!made) return made;
        args.push_back(*made);
      }
      const std::string functor = w.tag == "Cons" ? "." : w.tag;
      if (args.empty()) return arena.makeCell(functor);
      return vlog.makeTerm(functor, std::span<const CellRef>{args});
    }
    case Value::Kind::Closure:
      return refusal("a function has no Vlog term");
    case Value::Kind::Reference:
      return refusal("a cell reference has no Vlog term");
    case Value::Kind::Thunk:
      break;
    }
    return refusal("a value that does not force has no Vlog term");
  };
  return convert(convert, value, 0);
}

std::expected<ValuePtr, EvalError> Compiler::fromVlogTerm(const CellRef term) {
  const auto vlog  = core_.vlog();
  auto &arena      = core_.arena();
  const auto &dims = core_.dims();
  // The VLACE term shape (lower_data.cpp): the tag, an arity-plus-one header
  // on +d.grab, then each field cell on +d.step.
  const auto construct = [&](const std::string &tag,
                             const std::vector<CellRef> &fields) {
    const CellRef root = arena.makeCell(tag);
    const CellRef header =
        arena.makeScalarCell(static_cast<std::int64_t>(fields.size()) + 1);
    zigzag::expectWritten(arena.link(root, dims.grab, DimVector::POS, header));
    CellRef previous = header;
    for (const CellRef field : fields) {
      zigzag::expectWritten(
          arena.link(previous, dims.step, DimVector::POS, field));
      previous = field;
    }
    return root;
  };
  const auto build =
      [&](const auto &self, const CellRef ref,
          const std::size_t depth) -> std::expected<CellRef, EvalError> {
    if (depth > kMaxDepth)
      return refusal("a Vlog term nested deeper than " +
                     std::to_string(kMaxDepth) + " has no VLACE value");
    const CellRef cell = vlog.deref(ref);
    if (vlog.isUnbound(cell))
      return refusal("an unbound variable has no VLACE value");
    if (vlog.isNil(cell) || cell == core_.emptyListCell())
      return construct("Nil", {});
    const auto args = vlog.argumentsOf(cell);
    if (args.empty()) {
      const auto content = core_.render(cell);
      if (!content) return refusal("a Vlog term that holds nothing");
      return std::visit(
          [&](const auto &held) -> std::expected<CellRef, EvalError> {
            using T = std::decay_t<decltype(held)>;
            if constexpr (std::is_same_v<T, std::int64_t> ||
                          std::is_same_v<T, double> ||
                          std::is_same_v<T, bool>) {
              return arena.makeScalarCell(held);
            } else if constexpr (std::is_same_v<T, std::string>) {
              if (held == "true" || held == "false")
                return arena.makeScalarCell(held == "true");
              return arena.makeCell(held);
            } else {
              return refusal("a Vlog term that is neither a number, an atom "
                             "nor a compound has no VLACE value");
            }
          },
          *content);
    }
    std::string tag = arena.textOf(cell);
    if (tag == "." && args.size() == 2) tag = "Cons";
    std::vector<CellRef> fields;
    fields.reserve(args.size());
    for (const CellRef arg : args) {
      arena.consumeWork();
      auto made = self(self, arg, depth + 1);
      if (!made) return made;
      fields.push_back(*made);
    }
    return construct(tag, fields);
  };
  const auto root = build(build, term, 0);
  if (!root) return std::unexpected(root.error());
  return lower::readbackCell(*this, *root);
}

} // namespace xanadu::vlace
