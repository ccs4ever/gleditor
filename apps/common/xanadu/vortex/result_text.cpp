#include "common/xanadu/vortex/result_text.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "common/xanadu/scalar.hpp"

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

std::optional<std::string> termText(VortexCore &core, const CellRef term) {
  const auto logic = core.vlog();
  auto &arena      = core.arena();
  const auto deref = [&](const CellRef cell) -> std::optional<CellRef> {
    if (!arena.contains(cell)) return std::nullopt;
    const CellRef held = logic.deref(cell);
    if (!arena.contains(held)) return std::nullopt;
    return held;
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
        if (logic.isUnbound(*cur)) {
          pieces.emplace_back(std::string{"|"});
          pieces.emplace_back(*cur);
          break;
        }
        const std::string cfn = arena.textOf(*cur);
        if (cfn == "[]") break;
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
  if (logic.isUnbound(held) || logic.argumentsOf(held).empty())
    return std::nullopt;
  return termText(core, held);
}

std::string hostText(const HostRequest &request) {
  std::string out;
  const auto logic = request.core.vlog();
  for (const CellRef argument : request.arguments) {
    const CellRef held = logic.deref(argument);
    if (logic.isUnbound(held) || !logic.argumentsOf(held).empty())
      out += termText(request.core, held).value_or(std::string{});
    else if (const auto value = request.core.render(held))
      out += resultText(*value);
  }
  return out;
}

} // namespace zigzag::vortex
