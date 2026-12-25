/**
 * @file shape_text.hpp
 * @brief What the cells of a shape and of a path say, as text, so a test can
 *        compare two made by different makers.
 */
#pragma once

#include <string>
#include <vector>

#include "common/xanadu/vortex/path_cells.hpp"
#include "common/xanadu/vortex/shape_cells.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace test_support {

/// The steps of the path @p path, as VQL writes them.
inline std::string pathSteps(const zigzag::vortex::VortexCore &core,
                             const zigzag::CellRef path) {
  const auto dims = zigzag::vortex::findPathDimensions(core);
  if (!dims) return "no path dimensions";
  const auto steps = zigzag::vortex::readPath(core.arena(), *dims, path, 64);
  if (!steps) return steps.error().message;
  std::string out;
  for (const auto &step : *steps) {
    out += "/";
    out += step.bidirectional                         ? "~"
           : step.direction == zigzag::DimVector::POS ? "+"
                                                      : "-";
    out += step.dimension;
    if (step.clamp) {
      out += "[" + std::to_string(step.clamp->start);
      if (step.clamp->end) out += "," + std::to_string(*step.clamp->end);
      out += "]";
    }
  }
  return out;
}

/// What each rule of the shape @p handle says: the dimension's name, the
/// rule's kind, whether it refuses the link, its two cells of direction, its
/// value, and whether it names the dimension's own cell.
inline std::vector<std::string>
shapeRules(const zigzag::vortex::VortexCore &core,
           const zigzag::CellRef handle) {
  using zigzag::CellRef;
  using zigzag::DimVector;
  using namespace std::string_literals;
  std::vector<std::string> out;
  const auto &arena = core.arena();
  const auto dims   = zigzag::vortex::findShapeDimensions(core);
  if (!dims) return {"no shape dimensions"};
  const auto part = [&](const CellRef rule, const zigzag::DimRef along) {
    const auto cell = arena.linked(rule, along, DimVector::POS);
    if (!cell) return std::string{"-"};
    if (const auto truth = arena.asBool(*cell)) return *truth ? "yes"s : "no"s;
    if (const auto whole = arena.asInt64(*cell)) return std::to_string(*whole);
    if (const auto real = arena.asDouble(*cell)) return std::to_string(*real);
    return "'" + arena.textOf(*cell) + "'";
  };
  for (const CellRef rule : zigzag::rankAfter(arena, handle, dims->rule)) {
    std::string line = arena.textOf(rule);
    for (const auto along :
         {dims->kind, dims->neg, dims->bidir, dims->dir, dims->target})
      line += " " + part(rule, along);
    if (arena.linked(rule, dims->dim, DimVector::POS))
      line +=
          zigzag::vortex::readDimensionEdge(arena, dims->dim, rule, "a rule")
              ? " edge"
              : " broken";
    if (const auto to = arena.linked(rule, dims->to, DimVector::POS))
      line += " to " + arena.textOf(*to) +
              (arena.linked(*to, dims->dim, DimVector::POS) ? " edge" : "");
    if (arena.linked(rule, dims->fn, DimVector::POS)) line += " function";
    if (const auto inner = zigzag::vortex::nestedShapeOf(arena, *dims, rule)) {
      line += " {";
      for (const auto &nested : shapeRules(core, inner->shape))
        line += nested + ";";
      line += "}";
    }
    if (const auto via = arena.linked(rule, dims->via, DimVector::POS))
      line += " via " + pathSteps(core, *via);
    out.push_back(line);
  }
  return out;
}

} // namespace test_support
