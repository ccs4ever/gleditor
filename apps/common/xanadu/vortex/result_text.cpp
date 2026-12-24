#include "common/xanadu/vortex/result_text.hpp"

#include <algorithm>
#include <optional>
#include <type_traits>
#include <variant>
#include <vector>

#include "common/xanadu/scalar.hpp"
#include "common/xanadu/vortex/lazy_value.hpp"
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

/// How deep a term may nest before its text says "...": text for a person, not
/// a way to store one.
constexpr int termTextDepth = 200;

/// The cell that holds the value of @p cell: through a reference, a bound
/// variable and a finished lazy value. nullopt for a lazy value not evaluated.
std::optional<CellRef> readThrough(const VortexCore &core, CellRef cell) {
  const auto &arena = core.arena();
  const auto dim    = core.thunkDimension();
  // Each step is towards a value; the bound is for cells linked by hand.
  constexpr int bound = 64;
  for (int turn = 0; turn < bound; ++turn) {
    cell = arena.cloneMaster(cell, core.dims().clone).value_or(cell);
    if (const auto memo =
            dim ? arena.linked(cell, *dim, DimVector::POS) : std::nullopt) {
      if (arena.asInt64(cell) != lazyDone) return std::nullopt;
      const auto value = core.referenceTarget(*memo);
      if (!value || !arena.contains(*value)) return std::nullopt;
      cell = *value;
      continue;
    }
    const auto named = core.referenceTarget(cell);
    if (!named || !arena.contains(*named)) return cell;
    if (!arena.linked(*named, core.dims().grab, DimVector::POS) &&
        !(dim && arena.linked(*named, *dim, DimVector::POS)))
      return cell;
    cell = *named;
  }
  return cell;
}

std::string termTextAt(const VortexCore &core, const CellRef cell,
                       const int depth) {
  const auto root = readThrough(core, cell);
  if (!root) return "_lazy";
  if (depth > termTextDepth) return "...";
  const auto &arena   = core.arena();
  const auto &dims    = core.dims();
  const auto fieldsOf = [&](const CellRef term) {
    std::vector<CellRef> fields;
    for (auto field = arena.linked(term, dims.grab, DimVector::POS);
         field && !std::ranges::contains(fields, *field);
         field = arena.linked(*field, dims.step, DimVector::POS))
      fields.push_back(*field);
    return fields;
  };
  const auto plain = [&](const CellRef held) {
    return resultText(core.render(held).value_or(CellValue{Absent{}}));
  };
  auto fields = fieldsOf(*root);
  if (fields.empty()) return plain(*root);
  if (arena.textOf(*root) != "." || fields.size() != 2) {
    std::string text = arena.textOf(*root) + "(";
    for (std::size_t index = 0; index < fields.size(); ++index)
      text +=
          (index == 0 ? "" : ", ") + termTextAt(core, fields[index], depth + 1);
    return text + ")";
  }
  // The spine of a list is walked in a loop, so a long one nests nothing.
  std::string text = "[" + termTextAt(core, fields.front(), depth + 1);
  while (true) {
    const auto rest = readThrough(core, fields.back());
    if (!rest) return text + " | _lazy]";
    auto more = fieldsOf(*rest);
    if (more.empty()) {
      const std::string end = plain(*rest);
      return end == "[]" ? text + "]" : text + " | " + end + "]";
    }
    if (arena.textOf(*rest) != "." || more.size() != 2)
      return text + " | " + termTextAt(core, *rest, depth + 1) + "]";
    text += ", " + termTextAt(core, more.front(), depth + 1);
    fields = std::move(more);
  }
}

} // namespace

std::string termText(const VortexCore &core, const CellRef cell) {
  return termTextAt(core, cell, 0);
}

} // namespace zigzag::vortex
