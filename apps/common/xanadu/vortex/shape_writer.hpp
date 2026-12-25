/**
 * @file shape_writer.hpp
 * @brief The instructions that read and write the cells of a shape, a path or
 *        a view, for a routine a RoutineAssembler makes.
 */
#ifndef COMMON_XANADU_VORTEX_SHAPE_WRITER_HPP
#define COMMON_XANADU_VORTEX_SHAPE_WRITER_HPP

#include <cstdint>
#include <initializer_list>
#include <string_view>

#include "common/xanadu/vortex/routine_assembler.hpp"
#include "common/xanadu/vortex/shape_cells.hpp"

namespace zigzag::vortex {

/// The instructions that write one shape or path, for the routine @p as.
class ShapeWriter {
public:
  ShapeWriter(RoutineAssembler &as, const ShapeDimensions &shape,
              const CellRef grab)
      : as_(as), shape_(shape), grab_(grab) {}

  /// What @p slot names, a bound logic variable read through.
  CellRef value(const CellRef slot) {
    const CellRef read = as_.local();
    as_.op(OpcodeKind::Deref, {slot}, {read});
    return read;
  }
  CellRef boxed(const CellRef scalar) {
    const CellRef box = as_.local();
    as_.op(OpcodeKind::BoxScalar, {scalar}, {box});
    return box;
  }
  CellRef neighbour(const CellRef cell, const DimRef along) {
    const CellRef found = as_.local();
    as_.op(OpcodeKind::Link, {cell, along, as_.one()}, {found});
    return found;
  }
  ShapeWriter &link(const CellRef from, const DimRef along, const CellRef to) {
    as_.op(OpcodeKind::Link, {from, along, as_.one(), to});
    return *this;
  }
  /// A link to a new reference cell that names @p named.
  ShapeWriter &refer(const CellRef from, const DimRef along,
                     const CellRef named) {
    const CellRef box = as_.local();
    as_.op(OpcodeKind::MakeReference, {named}, {box});
    return link(from, along, box);
  }

  /// A new handle with @p marker on it and no rule or step yet.
  CellRef handle(const DimRef marker) {
    const CellRef made = boxed(as_.constant(std::string_view{}));
    link(made, marker, made);
    refer(made, grab_, made);
    const CellRef born = as_.local();
    as_.op(OpcodeKind::EpochOfCell, {made}, {born});
    link(made, shape_.epoch, boxed(born));
    return made;
  }
  /// Stops the run unless @p given is a handle that carries @p marker and is
  /// still the cell it was made as.
  void requireHandle(const CellRef given, const DimRef marker,
                     const std::string_view what) {
    as_.require(as_.present(given), what);
    as_.require(as_.present(neighbour(given, marker)), what);
    const CellRef state = as_.local();
    const CellRef fresh = as_.local();
    as_.op(OpcodeKind::FreshnessOfCell, {given, neighbour(given, shape_.epoch)},
           {state});
    as_.op(OpcodeKind::Eq, {state, as_.constant(std::string_view{"Fresh"})},
           {fresh});
    as_.require(fresh, "a shape or path was released since it was made");
  }

  /// The cell the reference along @p along from @p cell names.
  CellRef named(const CellRef cell, const DimRef along) {
    const CellRef found = as_.local();
    as_.op(OpcodeKind::CellOfReference, {neighbour(cell, along)}, {found});
    return found;
  }
  /// The cells that say which way a rule or a step goes.
  ShapeWriter &sign(const CellRef cell, const CellRef way,
                    const CellRef either) {
    return link(cell, shape_.dir, boxed(way))
        .link(cell, shape_.bidir, boxed(either));
  }
  ShapeWriter &kind(const CellRef rule, const std::string_view name) {
    return link(rule, shape_.kind, boxed(as_.constant(name)));
  }
  /// The shape whose one rule is @p rule, into @p out.
  void only(const CellRef rule, const CellRef negated, const CellRef out) {
    link(rule, shape_.neg, boxed(negated));
    const CellRef made = handle(shape_.marker);
    link(made, shape_.rule, rule);
    as_.copyRef(made, out);
  }

  /// Stops the run when @p given is not a number, a text or a truth value: an
  /// unbound variable, a term, or a cell with a link on one of @p marks.
  void requirePlain(const CellRef given, const std::string_view message,
                    const std::initializer_list<DimRef> marks = {}) {
    const CellRef other = as_.local();
    const CellRef plain = as_.local();
    as_.op(OpcodeKind::IsVar, {given}, {other});
    const auto refuse = [&](const DimRef mark) {
      as_.op(OpcodeKind::Or, {other, as_.present(neighbour(given, mark))},
             {other});
    };
    refuse(grab_);
    for (const DimRef mark : marks) refuse(mark);
    as_.op(OpcodeKind::Not, {other}, {plain});
    as_.require(plain, message);
  }

private:
  RoutineAssembler &as_;
  const ShapeDimensions &shape_;
  CellRef grab_;
};

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_SHAPE_WRITER_HPP
