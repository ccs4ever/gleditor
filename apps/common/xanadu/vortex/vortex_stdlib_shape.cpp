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
 * name, serves as well, and so does a path of one step, which is a dimension
 * and a way along it in one value (`-d.x` in the languages that write one).
 * `reach` takes a dimension for the path of one step along it.
 * Every routine takes a fixed number of arguments, so a language that has no
 * optional ones can import it.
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

  // The dimension given as a cell of its own: its name, with the edge to the
  // dimension itself, which is made when it is not there yet, and the cells
  // that say which way along it: the links a rule and a step both have.
  const CellRef signedDimension =
      assembled("dimension", [&](RoutineAssembler &as, ShapeWriter &write) {
        const CellRef given     = write.value(as.argument());
        const CellRef out       = as.result();
        const CellRef sign      = as.local();
        const CellRef either    = as.local();
        const CellRef dimension = as.local();
        const auto text         = as.label();
        const auto made         = as.label();
        as.branchUnless(as.present(write.neighbour(given, path.marker)), text);
        // A path of one step names a dimension and a way.
        write.requireHandle(given, path.marker, notPath);
        const CellRef step  = write.neighbour(given, path.step);
        const CellRef more  = as.local();
        const CellRef plain = as.local();
        as.op(OpcodeKind::Or,
              {as.present(write.neighbour(step, path.step)),
               as.present(write.neighbour(step, path.clamp))},
              {more});
        as.op(OpcodeKind::Not, {more}, {plain});
        as.require(plain, "a path names a dimension when it is one whole step");
        as.copyRef(as.copyOf(step), out);
        as.op(OpcodeKind::Add, {write.neighbour(step, path.dir), as.zero()},
              {sign});
        as.op(OpcodeKind::Or, {write.neighbour(step, path.bidir), as.falsity()},
              {either});
        as.copyRef(write.named(step, path.dim), dimension);
        as.jump(made).placeLabel(text);

        as.copyRef(as.copyOf(given), out);
        const CellRef head  = as.local();
        const CellRef test  = as.local();
        const auto signless = as.label();
        const auto strip    = as.label();
        const auto back     = as.label();
        const auto both     = as.label();
        as.op(OpcodeKind::Add, {as.zero(), as.one()}, {sign});
        as.op(OpcodeKind::Lt, {as.zero(), as.zero()}, {either});
        as.op(OpcodeKind::Value, {out, as.zero(), as.one()}, {head});
        const auto unless = [&](const std::string_view written,
                                const RoutineAssembler::Label other) {
          as.op(OpcodeKind::Eq, {head, as.constant(written)}, {test});
          as.branchUnless(test, other);
        };
        unless("+", back);
        as.jump(strip).placeLabel(back);
        unless("-", both);
        as.op(OpcodeKind::Add, {as.zero(), as.minusOne()}, {sign});
        as.jump(strip).placeLabel(both);
        unless("~", signless);
        as.op(OpcodeKind::Eq, {as.zero(), as.zero()}, {either});
        as.placeLabel(strip);
        as.op(OpcodeKind::Splice,
              {out, as.zero(), as.one(), as.constant(std::string_view{})},
              {as.local()});
        as.placeLabel(signless);
        as.op(OpcodeKind::DimByName, {out, as.one()}, {dimension});

        as.placeLabel(made);
        write.refer(out, shape.dim, dimension).sign(out, sign, either);
      });
  // A new rule or step along the dimension @p given, with no kind yet.
  const auto along = [&](RoutineAssembler &as, const CellRef given) {
    const CellRef made = as.local();
    as.op(OpcodeKind::InvokeFrame, {signedDimension, given}, {made});
    return made;
  };

  // The path given: one, or a dimension, which is the path of one whole step
  // along it. What is neither is given back for its reader to refuse.
  const CellRef aPath = assembled("path", [&](RoutineAssembler &as,
                                              ShapeWriter &write) {
    const CellRef given  = write.value(as.argument());
    const CellRef out    = as.result();
    const CellRef number = as.local();
    const CellRef empty  = as.local();
    const CellRef other  = as.local();
    const auto done      = as.label();
    as.copyRef(given, out);
    as.op(OpcodeKind::IsNumber, {given}, {number});
    // A shape's handle holds no text.
    as.op(OpcodeKind::Eq, {given, as.constant(std::string_view{})}, {empty});
    as.op(OpcodeKind::Or,
          {as.present(write.neighbour(given, path.marker)), number}, {other});
    as.op(OpcodeKind::Or, {other, empty}, {other});
    const CellRef names = as.local();
    as.op(OpcodeKind::Not, {other}, {names});
    as.branchUnless(names, done);
    const CellRef whole = write.handle(path.marker);
    write.link(whole, path.step, along(as, given));
    as.copyRef(whole, out);
    as.placeLabel(done);
  });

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
  // lacks: dimension -> the shape of a cell with no such link either way
  for (const bool there : {true, false})
    routine(there ? "has" : "lacks", "_ -> _",
            [&](RoutineAssembler &as, ShapeWriter &write) {
              const CellRef dimension = as.argument();
              const CellRef out       = as.result();
              const CellRef rule      = along(as, dimension);
              write.kind(rule, shapeKindDim);
              write.only(rule, there ? as.falsity() : as.truth(), out);
            });
  // has_value: dimension, value -> the shape of a cell whose neighbour there
  // has the value, or the shape, or is what the path reaches
  routine("has_value", "_ _ -> _",
          [&](RoutineAssembler &as, ShapeWriter &write) {
            const CellRef dimension = as.argument();
            const CellRef given     = as.argument();
            const CellRef out       = as.result();
            const CellRef rule      = along(as, dimension);
            const CellRef target    = write.value(given);
            const auto notNested    = as.label();
            const auto notVia       = as.label();
            const auto done         = as.label();
            as.branchUnless(as.present(write.neighbour(target, shape.marker)),
                            notNested);
            write.requireHandle(target, shape.marker, notShape);
            write.refer(rule, shape.nested, target).kind(rule, shapeKindNested);
            as.jump(done).placeLabel(notNested);
            write.kind(rule, shapeKindDim);
            as.branchUnless(as.present(write.neighbour(target, path.marker)),
                            notVia);
            write.requireHandle(target, path.marker, notPath);
            write.link(rule, shape.via, copyPath(as, write, target));
            as.jump(done).placeLabel(notVia);
            write.requirePlain(target, "the value is not a number, a text, a "
                                       "truth value, a shape or a path");
            write.link(rule, shape.target, as.copyOf(target));
            as.placeLabel(done);
            write.only(rule, as.falsity(), out);
          });
  // fallback: dimension, value -> the shape that apply gives a cell with no
  // such link yet
  routine("fallback", "_ _ -> _",
          [&](RoutineAssembler &as, ShapeWriter &write) {
            const CellRef dimension = as.argument();
            const CellRef given     = as.argument();
            const CellRef out       = as.result();
            const CellRef rule      = along(as, dimension);
            const CellRef target    = write.value(given);
            write.requirePlain(target, "the value is not a plain value",
                               {shape.marker, path.marker});
            write.link(rule, shape.target, as.copyOf(target))
                .kind(rule, shapeKindDefault);
            write.only(rule, as.falsity(), out);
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
  // The rule that says whether a link no other rule names is @p kept: into
  // @p out, the shape of that rule alone.
  const auto others = [](RoutineAssembler &as, ShapeWriter &write,
                         const CellRef refused, const CellRef out) {
    const CellRef rule = write.boxed(as.constant(viewNoDimensionName));
    write.sign(rule, as.one(), as.falsity()).kind(rule, shapeKindWildcard);
    write.only(rule, refused, out);
    return rule;
  };
  // wildcard: "*" -> the shape that keeps every link, "!*" -> the one that
  // allows none
  routine(
      "wildcard", "Str -> _", [&](RoutineAssembler &as, ShapeWriter &write) {
        const CellRef written = write.value(as.argument());
        const CellRef out     = as.result();
        const CellRef all     = as.local();
        const CellRef none    = as.local();
        const CellRef either  = as.local();
        as.op(OpcodeKind::Eq, {written, as.constant(viewNoDimensionName)},
              {all});
        as.op(OpcodeKind::Eq,
              {written, as.constant("!" + std::string{viewNoDimensionName})},
              {none});
        as.op(OpcodeKind::Or, {all, none}, {either});
        as.require(either, "a wildcard is written \"*\" or \"!*\"");
        others(as, write, none, out);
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
              const CellRef tail  = as.local();
              as.copyRef(
                  others(as, write, keeps ? as.falsity() : as.truth(), out),
                  tail);
              addRules(as, write, given, tail, /*wildcards=*/false);
            });

  // dimension: dimension -> its own cell, whichever way it is given
  routine("dimension", "_ -> _", [&](RoutineAssembler &as, ShapeWriter &write) {
    const CellRef given = as.argument();
    const CellRef out   = as.result();
    as.copyRef(write.named(along(as, given), shape.dim), out);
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
      const CellRef out  = as.result();
      const CellRef made = along(as, dimension);
      CellRef after      = made;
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
      write.link(whole, path.step, made);
      as.copyRef(whole, out);
    });
  };
  step("step", "_ -> _", 0);
  step("step_at", "_ _ -> _", 1);
  step("step_between", "_ _ _ -> _", 2);
  // join: path, path -> the path of the steps of both, in order
  routine("join", "_ _ -> _", [&](RoutineAssembler &as, ShapeWriter &write) {
    const std::array both{as.argument(), as.argument()};
    const CellRef out  = as.result();
    const CellRef made = write.handle(path.marker);
    const CellRef tail = as.local();
    as.copyRef(made, tail);
    for (const CellRef each : both) {
      const CellRef given = as.local();
      as.op(OpcodeKind::InvokeFrame, {aPath, each}, {given});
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
      "first", "_ _ _ -> _?", [&](RoutineAssembler &as, ShapeWriter &write) {
        const CellRef cell      = as.argument();
        const CellRef given     = as.argument();
        const CellRef dimension = as.argument();
        const CellRef out       = as.result();
        const CellRef wanted    = write.value(given);
        const CellRef way       = along(as, dimension);
        const CellRef rank      = write.named(way, shape.dim);
        const CellRef sign      = write.neighbour(way, shape.dir);
        const CellRef start     = as.local();
        const CellRef held      = as.local();
        const CellRef oneWay    = as.local();
        const auto done         = as.label();
        as.op(OpcodeKind::Not, {write.neighbour(way, shape.bidir)}, {oneWay});
        as.require(oneWay, "a search goes one way along a dimension");
        as.op(OpcodeKind::Link, {write.value(cell), rank, sign}, {start});
        as.forEachFrom(start, rank, sign, [&](const CellRef item) {
          const auto next = as.label();
          as.op(OpcodeKind::ShapeHolds, {item, wanted}, {held});
          as.branchUnless(held, next);
          as.copyRef(item, out).jump(done).placeLabel(next);
        });
        as.placeLabel(done);
      });
  // apply: cells, shape -> the cells, given the links the shape names
  // project: cells, shape -> copies of them with the links the shape keeps
  // reach: cells, path -> the cells the path leads to from them; a dimension
  // is a path of one step
  const auto each = [&](const std::string_view name, const OpcodeKind kind) {
    routine(name, "_* _ -> _*", [&](RoutineAssembler &as, ShapeWriter &write) {
      const CellRef cells = as.listArgument();
      const CellRef given = write.value(as.argument());
      const CellRef out   = as.listResult();
      const CellRef made  = as.local();
      if (kind == OpcodeKind::ApplyPath)
        as.op(OpcodeKind::InvokeFrame, {aPath, given}, {given});
      as.op(kind, {cells, given}, {made});
      as.append(out, made);
    });
  };
  each("apply", OpcodeKind::ApplyShape);
  each("project", OpcodeKind::ShapeProject);
  each("reach", OpcodeKind::ApplyPath);
}

} // namespace zigzag::vortex
