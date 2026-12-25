/**
 * @file shape_frames.hpp
 * @brief The frames that make a view of a cell and step through one, for every
 *        program that needs them: std:shape, and a compiler whose own steps
 *        may meet a view.
 *
 * A view is a cell of its own over a cell and a shape (view_cells.hpp). A step
 * from it reads the shape's rules, in order, and answers what they show: the
 * links of the cell it is over, those of another dimension (a pivot), the
 * answer of a function (a computed dimension) or a value where there is no link
 * (a default). Each cell the step reaches is given as a view of the same shape,
 * so the steps after it are the shape's too. Nothing is written on the cell or
 * on the shape.
 *
 * Each frame is assembled when it is first asked for, so a program holds only
 * the ones it calls.
 */
#ifndef COMMON_XANADU_VORTEX_SHAPE_FRAMES_HPP
#define COMMON_XANADU_VORTEX_SHAPE_FRAMES_HPP

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <gleditor/cpp26.hpp>

#include "common/xanadu/vortex/path_cells.hpp"
#include "common/xanadu/vortex/routine_assembler.hpp"
#include "common/xanadu/vortex/shape_cells.hpp"
#include "common/xanadu/vortex/shape_writer.hpp"

namespace zigzag::vortex {

class ShapeFrames {
public:
  /// @p name labels the frames' instructions and opens their refusals.
  ShapeFrames(VortexCore &core, VortexVM &vm, std::string_view name);

  // -- copies ---------------------------------------------------------------
  /// path, tail -> the new tail: the steps of the path, copied after the tail.
  /// A rule keeps a path of its own, as a cell has one neighbour a side.
  CellRef copySteps();
  /// rule -> a copy of it, for another shape.
  CellRef copyRule();
  /// Within a routine: a new path with the steps of @p given.
  CellRef copyPath(RoutineAssembler &as, ShapeWriter &write, CellRef given);
  /// rule, answer -> nothing: what answers the computed rule, a function, a
  /// plain value, or a computed rule of another shape, whose answer it takes.
  CellRef answeredBy();
  /// shape, answers -> a new shape with the same rules, whose computed rules
  /// with nothing to answer them yet take the answers given, in order.
  CellRef bind();

  // -- views ----------------------------------------------------------------
  /// cell, shape -> a view of the cell, once the shape is one a view can have.
  CellRef view();
  /// cell, shape -> a view of the cell. For a shape known to be fit for one.
  CellRef wrap();
  /// view -> the cell it is over, its shape. Refuses a view that has outlived
  /// either.
  CellRef open();
  /// cell or view -> the cell under every view of it.
  CellRef source();
  /// cell or view, cell -> the second as the first sees its own cells: itself,
  /// or a view of the same shape.
  CellRef like();
  /// cell or view, dimension, way, sole -> the cells a step reaches. Without
  /// `sole` it is half of a step both ways, which a rule that supplies one
  /// signed link cannot answer.
  CellRef step();
  /// step() for a dimension given by its name and a way of -1, 1 or, for both,
  /// 0.
  CellRef stepNamed();
  /// cell or view, dimension, way -> the first cell a step reaches, or none.
  CellRef next();
  /// cell or view, dimension's name, way, a second name and way, head -> the
  /// cells a step reaches, as references on a rank below the cell @p head
  /// (`d.grab`, then `d.step`), which held any earlier such list. Unless the
  /// second way is 0, only those with a link there.
  CellRef list();
  /// cell or view, dimension, way -> the cell a link written there starts from
  /// and its dimension; neither when the shape hides it.
  CellRef target();
  /// target() for a dimension given by its name.
  CellRef targetNamed();
  /// target(), which stops the run when the shape hides the place.
  CellRef place();
  /// cell or view, path -> the cells the path leads to.
  CellRef walk();
  /// cell or view, shape -> whether it has the shape.
  CellRef holds();
  /// cell, shape -> the shape with each computed rule's answer for the cell in
  /// its place, and in a shape of a neighbour's the answers for that, for a
  /// reader that takes values only.
  CellRef settle();

  /// Within a routine: a register that is true when @p cell names a view.
  CellRef isView(RoutineAssembler &as, ShapeWriter &write, CellRef cell);
  /// Within a routine: a register that is true when a rule of the shape
  /// @p shape, or of one in it, is computed by a function.
  CellRef computes(RoutineAssembler &as, CellRef shape);
  /// Within a routine: a register that is true when @p value is a function.
  CellRef isFunction(RoutineAssembler &as, CellRef value);

  /// Every instruction of the frames made so far: what a program that calls
  /// them lists among its own.
  [[nodiscard]] const std::vector<CellRef> &instructions() const noexcept {
    return instructions_;
  }

private:
  using Body = gleditor::cpp26::function_ref<void(RoutineAssembler &as,
                                                  ShapeWriter &write)>;
  /// The frame @p slot holds, assembled from @p body on first use.
  CellRef made(std::optional<CellRef> &slot, std::string_view what, Body body);

  /// shape, dimension, way -> the dimension the step goes along (absent when
  /// it is hidden), the computed rule that answers it, the value that stands in
  /// for a missing link.
  CellRef fold();

  /// shape -> whether a function computes a rule of it, or of one in it.
  CellRef computesFrame();

  /// Goes on when @p condition is true; else stops the run with @p before, the
  /// text of @p named and @p after.
  static void demand(RoutineAssembler &as, CellRef condition,
                     std::string_view before, CellRef named,
                     std::string_view after);
  /// The next argument in a register the frame writes. Export knows a cell the
  /// program names from a number in one by the instruction that wrote it, and
  /// an argument has none.
  static CellRef named(RoutineAssembler &as);
  CellRef nestedOf(RoutineAssembler &as, ShapeWriter &write, CellRef rule);
  /// The answer of the computed rule @p rule for @p cell, or absent.
  CellRef computed(RoutineAssembler &as, ShapeWriter &write, CellRef rule,
                   CellRef cell);

  VortexCore &core_;
  VortexVM &vm_;
  std::string name_;
  ShapeDimensions shape_;
  PathDimensions path_;
  DimRef viewed_;
  std::vector<CellRef> instructions_;
  std::optional<CellRef> copySteps_, copyRule_, answeredBy_, bind_, view_,
      wrap_, open_, source_, like_, step_, stepNamed_, target_, walk_,
      targetNamed_, place_, next_, list_, holds_, settle_, computes_, fold_;
};

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_SHAPE_FRAMES_HPP
