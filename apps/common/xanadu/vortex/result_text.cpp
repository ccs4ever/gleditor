#include "common/xanadu/vortex/result_text.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "common/xanadu/scalar.hpp"
#include "common/xanadu/vortex/closure_witness.hpp"
#include "common/xanadu/vortex/lazy_value.hpp"
#include "common/xanadu/vortex/view_cells.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace zigzag::vortex {

std::string referenceText(const CellReference &reference) {
  return "#" + std::to_string(reference.cell);
}

std::string resultText(const CellValue &value) {
  return std::visit(
      [](const auto &held) -> std::string {
        using T = std::decay_t<decltype(held)>;
        if constexpr (std::is_same_v<T, std::string>)
          return held;
        else if constexpr (std::is_same_v<T, CellReference>)
          return referenceText(held);
        else if constexpr (std::is_same_v<T, Absent>)
          return std::string{absentText};
        else
          return xanadu::scalarValue(held).text;
      },
      value);
}

namespace {

/// The cell that holds the value of @p cell: through the variables bound to
/// it, a lazy value already evaluated, and the reference to a lazy value.
/// With @p heldTerms, and in what a lazy value came to, also through a
/// reference to a term, as some languages hold one; elsewhere inside a term
/// such a reference is an answer that names a cell.
/// nullopt for a lazy value that is not evaluated.
std::optional<CellRef> readThrough(const VortexCore &core, CellRef cell,
                                   bool heldTerms = false) {
  const auto &arena = core.arena();
  const auto dim    = core.thunkDimension();
  // Each step is towards a value; the bound is for cells linked by hand.
  constexpr int bound = 64;
  for (int turn = 0; turn < bound; ++turn) {
    cell = arena.cloneMaster(cell, core.dims().clone).value_or(cell);
    if (const auto memo =
            dim ? arena.linked(cell, *dim, DimVector::POS) : std::nullopt) {
      if (arena.asInt64(cell) != lazyDone) return std::nullopt;
      // A function's memo is the closure itself, not a reference to it.
      const auto value =
          isClosureValueRoot(core, *memo) ? memo : core.referenceTarget(*memo);
      if (!value || !arena.contains(*value)) return std::nullopt;
      cell      = *value;
      heldTerms = true;
      continue;
    }
    const auto named = core.referenceTarget(cell);
    if (!named || !arena.contains(*named)) return cell;
    // An op has inputs as a term has arguments, and is told by its number.
    const bool term =
        heldTerms && arena.linked(*named, core.dims().grab, DimVector::POS) &&
        !arena.asInt64(*named) && !isClosureValueRoot(core, *named);
    if (!term && !(dim && arena.linked(*named, *dim, DimVector::POS)))
      return cell;
    cell = *named;
  }
  return cell;
}

} // namespace

std::optional<CellRef> termCell(const VortexCore &core,
                                const zigzag::Vlog &logic, const CellRef cell) {
  const auto &arena = core.arena();
  if (!arena.contains(cell)) return std::nullopt;
  const CellRef held = viewedCell(core, logic.deref(cell));
  if (!arena.contains(held)) return std::nullopt;
  // One not evaluated stays the lazy cell it is.
  return readThrough(core, held).value_or(held);
}

bool isUnevaluated(const VortexCore &core, const CellRef cell) {
  return !readThrough(core, cell);
}

std::optional<std::string> termText(VortexCore &core, const CellRef term) {
  const auto logic = core.vlog();
  auto &arena      = core.arena();
  const auto deref = [&](const CellRef cell) {
    return termCell(core, logic, cell);
  };
  // An explicit work stack, not recursion, so a deep term (a long nest, a
  // list of compound elements) cannot exhaust the C++ stack (PR-18). Each
  // item is a term still to render or text to emit, popped in output order.
  using Piece = std::variant<CellRef, std::string>;
  std::vector<Piece> work{Piece{term}};
  std::vector<Piece> pieces;
  const auto schedule = [&work, &pieces] {
    for (auto piece = pieces.rbegin(); piece != pieces.rend(); ++piece)
      work.push_back(std::move(*piece));
    pieces.clear();
  };
  const auto unevaluated = [&](const CellRef cell) {
    return isUnevaluated(core, cell);
  };
  std::string out;
  while (!work.empty()) {
    Piece item = std::move(work.back());
    work.pop_back();
    if (auto *const text = std::get_if<std::string>(&item)) {
      out += *text;
      continue;
    }
    const auto actual = deref(std::get<CellRef>(item));
    if (!actual) return std::nullopt;
    if (unevaluated(*actual)) {
      out += lazyText;
      continue;
    }
    if (logic.isUnbound(*actual)) {
      // d.var-name, not d.name: a variable standing as a named argument
      // carries its field label on d.name.
      if (const auto display = logic.nameOfVar(*actual);
          display && !display->empty()) {
        out += *display;
      } else {
        out += "_G" + std::to_string(*actual);
      }
      continue;
    }

    // A term that names a cell prints as the cell, never as the number it
    // happens to have: the integer 42 and a reference to cell 42 are
    // different answers.
    if (const auto named = arena.handleTarget(*actual)) {
      out += referenceText(CellReference{.cell = *named});
      continue;
    }

    const auto kind = arena.valueKindOf(*actual);
    if (kind == xanadu::ValueKind::Int64) {
      if (const auto val = arena.asInt64(*actual)) {
        out += std::to_string(*val);
        continue;
      }
    } else if (kind == xanadu::ValueKind::Double) {
      if (const auto val = arena.asDouble(*actual)) {
        out += std::to_string(*val);
        continue;
      }
    } else if (kind == xanadu::ValueKind::Bool) {
      if (const auto val = arena.asBool(*actual)) {
        out += *val ? "true" : "false";
        continue;
      }
    }

    std::string fn  = arena.textOf(*actual);
    const auto args = logic.argumentsOf(*actual);
    if (args.empty()) {
      out += fn;
      continue;
    }

    if (fn == "." && args.size() >= 2) {
      pieces.emplace_back(std::string{"["});
      std::optional<CellRef> cur = actual;
      bool first                 = true;
      std::size_t limit          = arena.cellCount() + 1;
      while (cur && limit-- > 0) {
        cur = deref(*cur);
        if (!cur) return std::nullopt;
        if (unevaluated(*cur) || logic.isUnbound(*cur)) {
          pieces.emplace_back(std::string{"|"});
          pieces.emplace_back(*cur);
          break;
        }
        const std::string cfn = arena.textOf(*cur);
        if (logic.isNil(*cur) || *cur == core.emptyListCell()) break;
        if (cfn == ".") {
          const auto cArgs = logic.argumentsOf(*cur);
          if (!first) pieces.emplace_back(std::string{", "});
          first = false;
          if (!cArgs.empty()) pieces.emplace_back(cArgs[0]);
          if (cArgs.size() < 2) return std::nullopt;
          cur = cArgs[1];
        } else {
          pieces.emplace_back(std::string{"|"});
          pieces.emplace_back(*cur);
          break;
        }
      }
      pieces.emplace_back(std::string{"]"});
      schedule();
      continue;
    }

    pieces.emplace_back(fn + "(");
    for (std::size_t i = 0; i < args.size(); ++i) {
      if (i > 0) pieces.emplace_back(std::string{", "});
      pieces.emplace_back(args[i]);
    }
    pieces.emplace_back(std::string{")"});
    schedule();
  }
  return out;
}

std::optional<std::string> compoundText(VortexCore &core, const CellRef cell) {
  if (!core.arena().contains(cell)) return std::nullopt;
  const auto logic   = core.vlog();
  const CellRef held = logic.deref(cell);
  // A view reads as the value of the cell it is over.
  if (viewedCell(core, held) != held) return termText(core, held);
  if (logic.isUnbound(held) || logic.argumentsOf(held).empty())
    return std::nullopt;
  return termText(core, held);
}

std::string heldText(VortexCore &core, const CellRef cell) {
  const auto logic = core.vlog();
  const auto through =
      readThrough(core, viewedCell(core, logic.deref(cell)), true);
  if (!through) return std::string{lazyText};
  if (logic.isUnbound(*through) || !logic.argumentsOf(*through).empty())
    return termText(core, *through).value_or(std::string{});
  const auto value = core.render(*through);
  return value ? resultText(*value) : std::string{};
}

std::string hostText(const HostRequest &request) {
  std::string out;
  for (const CellRef argument : request.arguments)
    out += heldText(request.core, argument);
  return out;
}

} // namespace zigzag::vortex
