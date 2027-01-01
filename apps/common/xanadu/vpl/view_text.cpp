/**
 * @file view_text.cpp
 * @brief Printing VPL values (view_text.hpp).
 */
#include "common/xanadu/vpl/view_text.hpp"

#include <cstddef>
#include <sstream>

#include "common/xanadu/vpl/execution.hpp"

namespace xanadu::vpl {

using zigzag::CellRef;

namespace {

std::string formatCell(zigzag::vortex::VortexCore &core, CellRef c) {
  const auto &arena = core.arena();
  if (auto term = heldTermText(core, c)) return *std::move(term);
  if (auto iVal = arena.asInt64(c)) return std::to_string(*iVal);
  if (auto dVal = arena.asDouble(c)) {
    std::ostringstream ss;
    ss << *dVal;
    return ss.str();
  }
  // A comparison mints a boolean cell; APL prints it as 1 or 0, as `+` reads
  // it.
  if (auto bVal = arena.asBool(c)) return *bVal ? "1" : "0";
  std::string txt = arena.textOf(c);
  if (!txt.empty()) return txt;
  return "c#" + std::to_string(c);
}

} // namespace

std::string viewText(const VplView &view, zigzag::vortex::VortexCore &core) {
  const auto &arena = core.arena();
  if (view.isScalar()) {
    if (view.isString()) return view.scalarString();
    if (view.isFloat()) {
      std::ostringstream ss;
      ss << view.scalarFloat();
      return ss.str();
    }
    return std::to_string(view.scalarInt());
  }

  if (view.isEnclosed() && view.enclosedView()) {
    return "< " + viewText(*view.enclosedView(), core) + " >";
  }

  auto sh    = view.shape(arena);
  auto cells = view.collectCells(arena);
  if (cells.empty()) return "";

  if (sh.size() <= 1) {
    std::ostringstream oss;
    for (std::size_t i = 0; i < cells.size(); ++i) {
      if (i > 0) oss << " ";
      oss << formatCell(core, cells[i]);
    }
    return oss.str();
  }

  if (sh.size() == 2) {
    std::size_t rows = sh[0];
    std::size_t cols = sh[1];
    std::ostringstream oss;
    std::size_t idx = 0;
    for (std::size_t r = 0; r < rows; ++r) {
      if (r > 0) oss << "\n";
      for (std::size_t c = 0; c < cols; ++c) {
        if (c > 0) oss << " ";
        if (idx < cells.size()) {
          oss << formatCell(core, cells[idx++]);
        }
      }
    }
    return oss.str();
  }

  std::ostringstream oss;
  for (std::size_t i = 0; i < cells.size(); ++i) {
    if (i > 0) oss << " ";
    oss << formatCell(core, cells[i]);
  }
  return oss.str();
}

} // namespace xanadu::vpl
