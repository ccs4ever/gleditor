#pragma once

// vagent's one way to build and read a term: Vlog's shape. A term is a cell
// whose content is the functor, whose first argument hangs off +d.grab and
// whose remaining arguments chain on +d.step from the first (vlog.hpp). A
// record is the same shape with each argument labelled on +d.name. Nesting is
// ordinary because grab and step are two dimensions: an argument that is
// itself a term keeps its own grab chain.
//
// An argument is a *position* in the chain, which carries the field label,
// and a *value*, which is the position dereferenced: Vlog gives a term a clone
// of an argument already sitting in another chain, so a reader that wants the
// content must follow the clone and one that wants the label must not.

#include <bit>
#include <cstdint>
#include <deque>
#include <format>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "common/xanadu/scalar.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/vlog.hpp"

namespace xanadu::vagent {

struct TermArg {
  zigzag::CellRef position;
  zigzag::CellRef value;
  std::optional<std::string> name;
};

/// @p term's arguments in order. Empty for an atom, a number, a reference.
[[nodiscard]] inline std::vector<TermArg>
termArgs(zigzag::vortex::VortexCore &core, zigzag::CellRef term) {
  const auto vlog = core.vlog();
  std::vector<TermArg> out;
  for (const auto position : vlog.argumentsOf(term))
    out.push_back(
        TermArg{position, vlog.deref(position), vlog.fieldNameOf(position)});
  return out;
}

/// The value of @p term's field @p name, if it has one.
[[nodiscard]] inline std::optional<zigzag::CellRef>
termField(zigzag::vortex::VortexCore &core, zigzag::CellRef term,
          std::string_view name) {
  const auto vlog = core.vlog();
  if (const auto position = vlog.fieldOf(term, name))
    return vlog.deref(*position);
  return std::nullopt;
}

/// Whether @p cell carries arguments of its own. The only definition of
/// "compound": a cell's following siblings say nothing about it.
[[nodiscard]] inline bool isCompound(zigzag::vortex::VortexCore &core,
                                     zigzag::CellRef cell) {
  return !core.vlog().argumentsOf(cell).empty();
}

/// Collects arguments, then mints the term in one go: a term's arguments are
/// settled together (a duplicate field is refused before anything is linked),
/// which an append-as-you-go writer could not promise. Setters chain.
///
/// For callers whose field names are fixed by the program. A name that comes
/// from outside goes through Vlog::makeRecord, which reports the refusal.
class TermBuilder {
public:
  TermBuilder(zigzag::vortex::VortexCore &core, std::string_view functor)
      : core_(core), functor_(functor) {}

  /// A positional argument.
  TermBuilder *arg(zigzag::CellRef value) {
    args_.push_back(zigzag::Argument{value, std::nullopt});
    return this;
  }
  /// A labelled argument.
  TermBuilder *field(std::string_view name, zigzag::CellRef value) {
    args_.push_back(zigzag::Argument{value, names_.emplace_back(name)});
    return this;
  }

  /// Mint the term. A duplicate field is a bug in the caller.
  [[nodiscard]] zigzag::CellRef build() {
    auto vlog = core_.vlog();
    if (const auto term = vlog.makeRecord(functor_, args_)) return *term;
    throw std::logic_error("TermBuilder: a term names one field twice");
  }

private:
  zigzag::vortex::VortexCore &core_;
  std::string functor_;
  std::vector<zigzag::Argument> args_;
  // Stable addresses: an Argument's name is a view into this.
  std::deque<std::string> names_;
};

/// The cell a runtime value marshals to: typed bits for the bound-value
/// readers beside the text a wire render and a fact walk read — the same two
/// channels marshalTermExpr gives a literal. Absent is refused: a field with no
/// value is no term, and the sender omits it.
[[nodiscard]] inline zigzag::CellRef
valueCell(zigzag::ArenaManifold &arena,
          const zigzag::vortex::CellValue &value) {
  return std::visit(
      [&](const auto &v) -> zigzag::CellRef {
        using T = std::decay_t<decltype(v)>;
        if constexpr (std::is_same_v<T, std::string>) {
          return arena.makeCell(v);
        } else if constexpr (std::is_same_v<T, zigzag::vortex::CellReference>) {
          return zigzag::vortex::makeReferenceCell(arena, v);
        } else if constexpr (std::is_same_v<T, zigzag::vortex::Absent>) {
          throw std::invalid_argument(
              "a percept field cannot carry an absent value");
        } else if constexpr (std::is_same_v<T, bool>) {
          const auto cell = arena.makeCell(v ? "true" : "false");
          zigzag::expectWritten(arena.setValueBits(
              cell, xanadu::ValueKind::Bool, static_cast<std::uint64_t>(v)));
          return cell;
        } else if constexpr (std::is_same_v<T, std::int64_t>) {
          const auto cell = arena.makeCell(std::format("{}", v));
          zigzag::expectWritten(arena.setValueBits(
              cell, xanadu::ValueKind::Int64, std::bit_cast<std::uint64_t>(v)));
          return cell;
        } else {
          const auto cell = arena.makeCell(std::format("{}", v));
          zigzag::expectWritten(arena.setValueBits(
              cell, xanadu::ValueKind::Double, xanadu::canonicalDoubleBits(v)));
          return cell;
        }
      },
      value);
}

/// @p term with the values it has now, for a reader that keeps it: a cell in it
/// may be a variable's. Nullopt where one holds nothing.
[[nodiscard]] inline std::optional<zigzag::CellRef>
settledTerm(zigzag::vortex::VortexCore &core, const zigzag::CellRef term) {
  auto &arena = core.arena();
  if (!isCompound(core, term)) {
    if (arena.holdsAbsent(term)) return std::nullopt;
    if (const auto target = arena.handleTarget(term))
      return zigzag::vortex::makeReferenceCell(
          arena, zigzag::vortex::CellReference{*target});
    if (const auto n = arena.asInt64(term))
      return valueCell(arena, zigzag::vortex::CellValue{*n});
    if (const auto d = arena.asDouble(term))
      return valueCell(arena, zigzag::vortex::CellValue{*d});
    if (const auto b = arena.asBool(term))
      return valueCell(arena, zigzag::vortex::CellValue{*b});
    return arena.makeCell(arena.textOf(term));
  }
  TermBuilder copy{core, arena.textOf(term)};
  for (const auto &[position, value, name] : termArgs(core, term)) {
    const auto held = settledTerm(core, value);
    if (!held) return std::nullopt;
    if (name)
      copy.field(*name, *held);
    else
      copy.arg(*held);
  }
  return copy.build();
}

/// A payload term named @p functor with one labelled argument per field.
[[nodiscard]] inline zigzag::CellRef marshalFields(
    zigzag::vortex::VortexCore &core, std::string_view functor,
    const std::vector<std::pair<std::string, zigzag::vortex::CellValue>>
        &fields) {
  TermBuilder builder{core, functor};
  for (const auto &[name, value] : fields)
    builder.field(name, valueCell(core.arena(), value));
  return builder.build();
}

/// Appends @p value as the next labelled field of a cell that already exists
/// (an agent, a behavior instance, a skill frame). makeRecord cannot mint
/// those: they are made before their first field and gain more as slots are
/// seeded. The label rides the position cell, so Find and FieldSet reach the
/// value through Vlog::fieldOf like any record's.
inline void appendField(zigzag::vortex::VortexCore &core, zigzag::CellRef owner,
                        zigzag::CellRef value, std::string_view name) {
  auto &arena          = core.arena();
  const auto positions = core.vlog().argumentsOf(owner);
  zigzag::expectWritten(arena.link(value, core.dims().name, zigzag::Posward,
                                   arena.makeCell(name)));
  if (positions.empty())
    zigzag::expectWritten(
        arena.link(owner, core.dims().grab, zigzag::Posward, value));
  else
    zigzag::expectWritten(
        arena.link(positions.back(), core.dims().step, zigzag::Posward, value));
}

} // namespace xanadu::vagent
