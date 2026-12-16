#include "persisted_text.hpp"

#include "common/xanadu/scalar.hpp"

namespace xanadu::vpl {

std::optional<std::string> persistedCellText(const zigzag::ArenaManifold &arena,
                                             const zigzag::CellRef cell) {
  if (arena.holdsAbsent(cell)) return std::nullopt;
  if (const auto value = arena.asInt64(cell))
    return xanadu::scalarValue(*value).text;
  if (const auto value = arena.asDouble(cell))
    return xanadu::scalarValue(*value).text;
  if (const auto value = arena.asBool(cell))
    return xanadu::scalarValue(*value).text;
  return arena.textOf(cell);
}

} // namespace xanadu::vpl
