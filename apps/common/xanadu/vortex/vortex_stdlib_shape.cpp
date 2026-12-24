/**
 * @file vortex_stdlib_shape.cpp
 * @brief std:shape: shapes and paths for a program in any language.
 *
 * A shape is a value: a cell whose rules are cells on the dimensions of
 * shape_cells.hpp, whichever language made it. VQL writes one as `{ +d.x: 1 }`;
 * these routines make the same cells, so a shape made here is one VQL can use
 * and the other way round. Each routine that makes a shape answers one of one
 * rule, and `combine` puts the rules of several into one, as VQL's braces do.
 * None changes a shape it is given. A path is made the same way, of steps.
 *
 * What a shape says of a cell is not decided here: ShapeHolds is the one test,
 * and ApplyShape, ShapeProject and ApplyPath the one reading of each other
 * use. They are given no ceilings, so the host's hold.
 *
 * A dimension is given as VQL writes one: its name, which `+` may precede, or
 * `-` for the other way or `~` for either. Its own cell, whose text is that
 * name, serves as well. Every routine takes a fixed number of arguments, so a
 * language that has no optional ones can import it.
 */
#include <array>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vortex/path_cells.hpp"
#include "common/xanadu/vortex/routine_assembler.hpp"
#include "common/xanadu/vortex/shape_cells.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"

namespace zigzag::vortex {

namespace {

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

  struct Direction {
    CellRef sign;
    CellRef either;
  };
  struct Named {
    CellRef cell;
    CellRef dimension;
    Direction way;
  };
  /// A new cell with the name of the dimension @p given, and the edge to the
  /// dimension itself, which is made when it is not there yet; and the way a
  /// sign before the name says.
  Named named(const CellRef given) {
    const Named made{.cell      = as_.copyOf(value(given)),
                     .dimension = as_.local(),
                     .way       = {.sign = as_.local(), .either = as_.local()}};
    const CellRef head  = as_.local();
    const CellRef test  = as_.local();
    const auto signless = as_.label();
    const auto strip    = as_.label();
    as_.op(OpcodeKind::Add, {as_.zero(), as_.one()}, {made.way.sign});
    as_.op(OpcodeKind::Lt, {as_.zero(), as_.zero()}, {made.way.either});
    as_.op(OpcodeKind::Value, {made.cell, as_.zero(), as_.one()}, {head});
    const auto unless = [&](const std::string_view sign,
                            const RoutineAssembler::Label other) {
      as_.op(OpcodeKind::Eq, {head, as_.constant(sign)}, {test});
      as_.branchUnless(test, other);
    };
    const auto back = as_.label();
    const auto both = as_.label();
    unless("+", back);
    as_.jump(strip).placeLabel(back);
    unless("-", both);
    as_.op(OpcodeKind::Add, {as_.zero(), as_.minusOne()}, {made.way.sign});
    as_.jump(strip).placeLabel(both);
    unless("~", signless);
    as_.op(OpcodeKind::Eq, {as_.zero(), as_.zero()}, {made.way.either});
    as_.placeLabel(strip);
    as_.op(OpcodeKind::Splice,
           {made.cell, as_.zero(), as_.one(), as_.constant(std::string_view{})},
           {as_.local()});
    as_.placeLabel(signless);
    as_.op(OpcodeKind::DimByName, {made.cell, as_.one()}, {made.dimension});
    refer(made.cell, shape_.dim, made.dimension);
    return made;
  }
  /// The cells that say which way a rule or a step goes.
  ShapeWriter &sign(const CellRef cell, const Direction &way) {
    return link(cell, shape_.dir, boxed(way.sign))
        .link(cell, shape_.bidir, boxed(way.either));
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

} // namespace

void VortexStdLib::buildShapeModule(abi::ModuleInstaller &mod) {
  const ShapeDimensions shape = ensureShapeDimensions(core_);
  const PathDimensions path   = ensurePathDimensions(core_);
  const CellRef grab          = core_.dims().grab;
  const auto assembled = [&](const std::string_view name, const auto &body) {
    RoutineAssembler as(core_, vm_, "std:shape " + std::string{name});
    ShapeWriter write(as, shape, grab);
    body(as, write);
    return as.finish();
  };
  // Each says what it takes and answers, so a language with types knows a
  // shape from a number.
  const auto routine = [&](const std::string_view name,
                           const std::string_view signature, const auto &body) {
    exportFrame(mod, name, assembled(name, body), signature);
  };
  constexpr std::string_view notShape = "an argument is not a shape";
  constexpr std::string_view notPath  = "an argument is not a path";

  // The steps of the path given last, copied after the tail: path, tail -> the
  // new tail. A rule keeps a path of its own, as a cell has one neighbour a
  // side.
  const CellRef copySteps =
      assembled("copy steps", [&](RoutineAssembler &as, ShapeWriter &write) {
        const CellRef given = as.argument();
        const CellRef tail  = as.argument();
        const CellRef out   = as.result();
        as.copyRef(tail, out);
        as.forEachFrom(
            write.neighbour(given, path.step), path.step, as.one(),
            [&](const CellRef step) {
              const CellRef made  = as.copyOf(step);
              const CellRef along = as.local();
              as.op(OpcodeKind::CellOfReference,
                    {write.neighbour(step, path.dim)}, {along});
              write.refer(made, path.dim, along);
              for (const DimRef part : {path.dir, path.bidir})
                write.link(made, part, as.copyOf(write.neighbour(step, part)));
              const auto whole    = as.label();
              const CellRef first = write.neighbour(step, path.clamp);
              as.branchUnless(as.present(first), whole);
              const CellRef from = as.copyOf(first);
              write.link(made, path.clamp, from);
              const CellRef last = write.neighbour(first, path.clamp);
              as.branchUnless(as.present(last), whole);
              write.link(from, path.clamp, as.copyOf(last));
              as.placeLabel(whole);
              write.link(out, path.step, made);
              as.copyRef(made, out);
            });
      });
  const auto copyPath = [&](RoutineAssembler &as, ShapeWriter &write,
                            const CellRef given) {
    const CellRef made = write.handle(path.marker);
    as.op(OpcodeKind::InvokeFrame, {copySteps, given, made}, {as.local()});
    return made;
  };
  // rule -> a copy of it, for another shape
  const CellRef copyRule =
      assembled("copy rule", [&](RoutineAssembler &as, ShapeWriter &write) {
        const CellRef rule = as.argument();
        const CellRef out  = as.result();
        const CellRef made = as.copyOf(rule);
        const auto each    = [&](const DimRef along, const auto &body) {
          const auto none     = as.label();
          const CellRef found = write.neighbour(rule, along);
          as.branchUnless(as.present(found), none);
          body(found);
          as.placeLabel(none);
        };
        for (const DimRef part : {shape.kind, shape.neg, shape.bidir, shape.dir,
                                  shape.target, shape.to})
          each(part, [&](const CellRef held) {
            write.link(made, part, as.copyOf(held));
          });
        for (const DimRef mark : {shape.voided, shape.late})
          each(mark, [&](CellRef) { write.link(made, mark, made); });
        each(shape.dim, [&](const CellRef box) {
          const CellRef along = as.local();
          as.op(OpcodeKind::CellOfReference, {box}, {along});
          write.refer(made, shape.dim, along);
        });
        each(shape.nested, [&](const CellRef held) {
          // A shape the rule owns has a witness; a reference to one has none.
          const CellRef inner = as.local();
          const auto owned    = as.label();
          const auto refer    = as.label();
          const CellRef named = as.local();
          as.op(OpcodeKind::Not,
                {as.present(write.neighbour(held, shape.epoch))}, {named});
          as.branchUnless(named, owned);
          as.op(OpcodeKind::CellOfReference, {held}, {inner});
          as.jump(refer).placeLabel(owned);
          as.copyRef(held, inner);
          as.placeLabel(refer);
          write.refer(made, shape.nested, inner);
        });
        each(shape.via, [&](const CellRef held) {
          write.link(made, shape.via, copyPath(as, write, held));
        });
        as.copyRef(made, out);
      });

  // has: dimension -> the shape of a cell with such a link
  routine("has", "Str -> _", [&](RoutineAssembler &as, ShapeWriter &write) {
    const CellRef dimension = as.argument();
    const CellRef out       = as.result();
    const auto rule         = write.named(dimension);
    write.sign(rule.cell, rule.way).kind(rule.cell, shapeKindDim);
    write.only(rule.cell, as.falsity(), out);
  });
  // lacks: dimension -> the shape of a cell with no such link either way
  routine("lacks", "Str -> _", [&](RoutineAssembler &as, ShapeWriter &write) {
    const CellRef dimension = as.argument();
    const CellRef out       = as.result();
    const auto rule         = write.named(dimension);
    write.sign(rule.cell, {.sign = as.one(), .either = as.falsity()})
        .kind(rule.cell, shapeKindDim);
    write.only(rule.cell, as.truth(), out);
  });
  // has_value: dimension, value -> the shape of a cell whose neighbour there
  // has the value, or the shape, or is what the path reaches
  routine(
      "has_value", "Str _ -> _", [&](RoutineAssembler &as, ShapeWriter &write) {
        const CellRef dimension = as.argument();
        const CellRef given     = as.argument();
        const CellRef out       = as.result();
        const auto rule         = write.named(dimension);
        const CellRef target    = write.value(given);
        const auto notNested    = as.label();
        const auto notVia       = as.label();
        const auto done         = as.label();
        write.sign(rule.cell, rule.way);
        as.branchUnless(as.present(write.neighbour(target, shape.marker)),
                        notNested);
        write.requireHandle(target, shape.marker, notShape);
        write.refer(rule.cell, shape.nested, target)
            .kind(rule.cell, shapeKindNested);
        as.jump(done).placeLabel(notNested);
        write.kind(rule.cell, shapeKindDim);
        as.branchUnless(as.present(write.neighbour(target, path.marker)),
                        notVia);
        write.requireHandle(target, path.marker, notPath);
        write.link(rule.cell, shape.via, copyPath(as, write, target));
        as.jump(done).placeLabel(notVia);
        write.requirePlain(target, "the value is not a number, a text, a truth "
                                   "value, a shape or a path");
        write.link(rule.cell, shape.target, as.copyOf(target));
        as.placeLabel(done);
        write.only(rule.cell, as.falsity(), out);
      });
  // fallback: dimension, value -> the shape that apply gives a cell with no
  // such link yet
  routine("fallback", "Str _ -> _",
          [&](RoutineAssembler &as, ShapeWriter &write) {
            const CellRef dimension = as.argument();
            const CellRef given     = as.argument();
            const CellRef out       = as.result();
            const auto rule         = write.named(dimension);
            const CellRef target    = write.value(given);
            write.requirePlain(target, "the value is not a plain value",
                               {shape.marker, path.marker});
            write.sign(rule.cell, rule.way)
                .link(rule.cell, shape.target, as.copyOf(target))
                .kind(rule.cell, shapeKindDefault);
            write.only(rule.cell, as.falsity(), out);
          });
  // Copies of the rules of the shape @p each after the cell @p tail names,
  // which then names the last of them. Without @p wildcards a wildcard rule
  // is left out, so that one the caller wrote first is the one that counts.
  const auto addRules = [&](RoutineAssembler &as, ShapeWriter &write,
                            const CellRef each, const CellRef tail,
                            const bool wildcards = true) {
    const CellRef given = write.value(each);
    write.requireHandle(given, shape.marker, notShape);
    as.forEachFrom(write.neighbour(given, shape.rule), shape.rule, as.one(),
                   [&](const CellRef rule) {
                     const auto copy = [&] {
                       const CellRef made = as.local();
                       as.op(OpcodeKind::InvokeFrame, {copyRule, rule}, {made});
                       write.link(tail, shape.rule, made);
                       as.copyRef(made, tail);
                     };
                     if (wildcards) {
                       copy();
                       return;
                     }
                     const auto skip     = as.label();
                     const CellRef other = as.local();
                     as.op(OpcodeKind::Neq,
                           {write.neighbour(rule, shape.kind),
                            as.constant(shapeKindWildcard)},
                           {other});
                     as.branchUnless(other, skip);
                     copy();
                     as.placeLabel(skip);
                   });
  };
  // combine: shape, shape -> the shape with the rules of both, in order
  routine("combine", "_ _ -> _", [&](RoutineAssembler &as, ShapeWriter &write) {
    const std::array both{as.argument(), as.argument()};
    const CellRef out  = as.result();
    const CellRef made = write.handle(shape.marker);
    const CellRef tail = as.local();
    as.copyRef(made, tail);
    for (const CellRef each : both) addRules(as, write, each, tail);
    as.copyRef(made, out);
  });
  // open: shape -> the shape, any other link kept
  // exact: shape -> the shape, no other link allowed
  // Either says so in place of any wildcard the shape has, and keeps its
  // other rules.
  for (const bool keeps : {true, false})
    routine(keeps ? "open" : "exact", "_ -> _",
            [&](RoutineAssembler &as, ShapeWriter &write) {
              const CellRef given = as.argument();
              const CellRef out   = as.result();
              const CellRef rule =
                  write.boxed(as.constant(viewNoDimensionName));
              write.sign(rule, {.sign = as.one(), .either = as.falsity()})
                  .kind(rule, shapeKindWildcard);
              write.only(rule, keeps ? as.falsity() : as.truth(), out);
              const CellRef tail = as.local();
              as.copyRef(rule, tail);
              addRules(as, write, given, tail, /*wildcards=*/false);
            });

  // step: dimension -> the path of that step
  // step_at: dimension, place -> only the cell at that place, from 1, or from
  // -1 at the end
  // step_between: dimension, first, last -> the cells from the first place to
  // the last
  // A path reads a bound as an Int64, so a Double bound is kept only when it
  // is a whole number an Int64 holds, and is kept as that Int64.
  constexpr std::string_view notWhole =
      "a place along a step is a whole number an Int64 holds";
  // -2^63 and 2^63: every Double from the first up to, not including, the
  // second truncates to an Int64.
  constexpr double lowest =
      static_cast<double>(std::numeric_limits<std::int64_t>::min());
  constexpr double beyond = -lowest;
  const auto step         = [&](const std::string_view name,
                        const std::string_view signature,
                        const std::size_t bounds) {
    routine(name, signature, [&](RoutineAssembler &as, ShapeWriter &write) {
      const CellRef dimension = as.argument();
      std::vector<CellRef> given;
      for (std::size_t i = 0; i < bounds; ++i) given.push_back(as.argument());
      const CellRef out = as.result();
      const auto made   = write.named(dimension);
      write.sign(made.cell, made.way);
      CellRef after = made.cell;
      for (const CellRef bound : given) {
        const CellRef held   = write.value(bound);
        const CellRef number = as.local();
        as.op(OpcodeKind::IsNumber, {held}, {number});
        as.require(number, "a place along a step is a number");
        // The range is tested before DivMod truncates: its cast of NaN, an
        // infinity or a Double past the Int64 range has no defined answer. An
        // Int64 is in range whatever its Double rounds to.
        const CellRef real    = as.local();
        const CellRef integer = as.local();
        const CellRef ordered = as.local();
        const CellRef above   = as.local();
        const CellRef below   = as.local();
        const CellRef fits    = as.local();
        as.op(OpcodeKind::Add, {held, as.constant(0.0)}, {real});
        // Eq tells a Double from an Int64, and NaN from itself.
        as.op(OpcodeKind::Neq, {held, real}, {integer});
        as.op(OpcodeKind::Eq, {real, real}, {ordered});
        as.op(OpcodeKind::And, {integer, ordered}, {integer});
        as.op(OpcodeKind::Lte, {as.constant(lowest), real}, {above});
        as.op(OpcodeKind::Lt, {real, as.constant(beyond)}, {below});
        as.op(OpcodeKind::And, {above, below}, {fits});
        as.op(OpcodeKind::Or, {integer, fits}, {fits});
        as.require(fits, notWhole);
        const CellRef truncated = as.local();
        const CellRef remainder = as.local();
        const CellRef back      = as.local();
        const CellRef same      = as.local();
        as.op(OpcodeKind::DivMod, {held, as.one()}, {truncated, remainder});
        // A fraction is lost in the truncation, so the Double differs from
        // the Int64 it became.
        as.op(OpcodeKind::Add, {truncated, as.constant(0.0)}, {back});
        as.op(OpcodeKind::Eq, {back, real}, {same});
        as.require(same, notWhole);
        const CellRef copy = write.boxed(truncated);
        write.link(after, path.clamp, copy);
        after = copy;
      }
      const CellRef whole = write.handle(path.marker);
      write.link(whole, path.step, made.cell);
      as.copyRef(whole, out);
    });
  };
  step("step", "Str -> _", 0);
  step("step_at", "Str _ -> _", 1);
  step("step_between", "Str _ _ -> _", 2);
  // join: path, path -> the path of the steps of both, in order
  routine("join", "_ _ -> _", [&](RoutineAssembler &as, ShapeWriter &write) {
    const std::array both{as.argument(), as.argument()};
    const CellRef out  = as.result();
    const CellRef made = write.handle(path.marker);
    const CellRef tail = as.local();
    as.copyRef(made, tail);
    for (const CellRef each : both) {
      const CellRef given = write.value(each);
      write.requireHandle(given, path.marker, notPath);
      as.op(OpcodeKind::InvokeFrame, {copySteps, given, tail}, {tail});
    }
    as.copyRef(made, out);
  });

  // holds: cell, shape -> whether the cell has the shape
  routine("holds", "_ _ -> Bool",
          [&](RoutineAssembler &as, ShapeWriter &write) {
            const CellRef cell  = write.value(as.argument());
            const CellRef given = write.value(as.argument());
            const CellRef out   = as.result();
            const CellRef held  = as.local();
            as.op(OpcodeKind::ShapeHolds, {cell, given}, {held});
            as.op(OpcodeKind::BoxScalar, {held}, {out});
          });
  // select: cells, shape -> those of them that have the shape
  routine("select", "_* _ -> _*",
          [&](RoutineAssembler &as, ShapeWriter &write) {
            const CellRef cells = as.listArgument();
            const CellRef given = write.value(as.argument());
            const CellRef out   = as.listResult();
            const CellRef held  = as.local();
            as.forEachIn(cells, [&](const CellRef cell) {
              const auto next = as.label();
              as.op(OpcodeKind::ShapeHolds, {cell, given}, {held});
              as.branchUnless(held, next);
              as.append(out, cell);
              as.placeLabel(next);
            });
          });
  // first: cell, shape, dimension -> the first cell after it along the
  // dimension that has the shape, or none
  routine(
      "first", "_ _ Str -> _?", [&](RoutineAssembler &as, ShapeWriter &write) {
        const CellRef cell      = as.argument();
        const CellRef given     = as.argument();
        const CellRef dimension = as.argument();
        const CellRef out       = as.result();
        const CellRef wanted    = write.value(given);
        const auto along        = write.named(dimension);
        const CellRef start     = as.local();
        const CellRef held      = as.local();
        const CellRef oneWay    = as.local();
        const auto done         = as.label();
        as.op(OpcodeKind::Not, {along.way.either}, {oneWay});
        as.require(oneWay, "a search goes one way along a dimension");
        as.op(OpcodeKind::Link,
              {write.value(cell), along.dimension, along.way.sign}, {start});
        as.forEachFrom(start, along.dimension, along.way.sign,
                       [&](const CellRef item) {
                         const auto next = as.label();
                         as.op(OpcodeKind::ShapeHolds, {item, wanted}, {held});
                         as.branchUnless(held, next);
                         as.copyRef(item, out).jump(done).placeLabel(next);
                       });
        as.placeLabel(done);
      });
  // apply: cells, shape -> the cells, given the links the shape names
  // project: cells, shape -> copies of them with the links the shape keeps
  // reach: cells, path -> the cells the path leads to from them
  const auto each = [&](const std::string_view name, const OpcodeKind kind) {
    routine(name, "_* _ -> _*", [&](RoutineAssembler &as, ShapeWriter &write) {
      const CellRef cells = as.listArgument();
      const CellRef given = write.value(as.argument());
      const CellRef out   = as.listResult();
      const CellRef made  = as.local();
      as.op(kind, {cells, given}, {made});
      as.append(out, made);
    });
  };
  each("apply", OpcodeKind::ApplyShape);
  each("project", OpcodeKind::ShapeProject);
  each("reach", OpcodeKind::ApplyPath);
}

} // namespace zigzag::vortex
