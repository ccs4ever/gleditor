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
 * A view is a cell seen through a shape: `reach`, `first`, `select` and `holds`
 * follow what the shape shows of it (shape_frames.hpp).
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
#include "common/xanadu/vortex/shape_frames.hpp"
#include "common/xanadu/vortex/shape_writer.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"

namespace zigzag::vortex {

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

  // What views need too.
  ShapeFrames shared(core_, vm_, "std:shape");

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

  const auto copyPath = [&](RoutineAssembler &as, ShapeWriter &write,
                            const CellRef given) {
    return shared.copyPath(as, write, given);
  };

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
  // pivot: dimension, dimension -> the shape of a view whose steps along the
  // first go along the second
  routine("pivot", "_ _ -> _", [&](RoutineAssembler &as, ShapeWriter &write) {
    const std::array given{as.argument(), as.argument()};
    const CellRef out = as.result();
    std::array<CellRef, 2> ends{};
    for (std::size_t i = 0; i < ends.size(); ++i) {
      ends[i]             = along(as, given[i]);
      const CellRef plain = as.local();
      const CellRef other = as.local();
      as.op(OpcodeKind::Neq, {write.neighbour(ends[i], shape.dir), as.one()},
            {other});
      as.op(OpcodeKind::Or, {other, write.neighbour(ends[i], shape.bidir)},
            {other});
      as.op(OpcodeKind::Not, {other}, {plain});
      as.require(plain, "a pivot names two dimensions, not a way along either");
    }
    write.kind(ends[0], viewKindPivot).link(ends[0], shape.to, ends[1]);
    write.only(ends[0], as.falsity(), out);
  });
  // computed: dimension, function -> the shape of a view whose cells have, one
  // step along the dimension, what the function answers for the cell
  // constant: dimension, value -> the same with one value for every cell
  for (const auto &[name, signature] :
       {std::pair<std::string_view, std::string_view>{"computed",
                                                      "_ (_ -> _) -> _"},
        {"constant", "_ _ -> _"}})
    routine(name, signature, [&](RoutineAssembler &as, ShapeWriter &write) {
      const CellRef dimension = as.argument();
      const CellRef given     = as.argument();
      const CellRef out       = as.result();
      const CellRef rule      = along(as, dimension);
      const CellRef oneWay    = as.local();
      as.op(OpcodeKind::Not, {write.neighbour(rule, shape.bidir)}, {oneWay});
      as.require(oneWay, "a computed dimension goes one way");
      write.kind(rule, viewKindComputed);
      as.op(OpcodeKind::InvokeFrame, {shared.answeredBy(), rule, given});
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
                       as.op(OpcodeKind::InvokeFrame, {shared.copyRule(), rule},
                             {made});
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
      as.op(OpcodeKind::InvokeFrame, {shared.copySteps(), given, tail}, {tail});
    }
    as.copyRef(made, out);
  });

  // view: cell, shape -> the cell, seen through the shape
  // source: a cell or a view -> the cell itself
  exportFrame(mod, "view", shared.view(), "_ _ -> _");
  exportFrame(mod, "source", shared.source(), "_ -> _");
  // For a language whose own steps are to follow a view:
  // along: cell or view, dimension, way -> the cells after it along the
  // dimension; the way is 1 or -1, or 0 for both
  // place: view, dimension, way -> the cell that a link written there starts
  // from and its dimension; nothing when the shape hides it
  // like: view, cell -> the cell seen as the view sees its own
  exportFrame(mod, "along", shared.stepNamed(), "_ _ Int -> _*");
  routine("place", "_ _ Int -> _*", [&](RoutineAssembler &as, ShapeWriter &) {
    const std::array given{as.argument(), as.argument(), as.argument()};
    const CellRef out  = as.listResult();
    const CellRef cell = as.local();
    const CellRef rank = as.local();
    const auto hidden  = as.label();
    as.op(OpcodeKind::InvokeFrame,
          {shared.targetNamed(), given[0], given[1], given[2]}, {cell, rank});
    as.branchUnless(as.present(cell), hidden);
    as.append(out, cell).append(out, rank).placeLabel(hidden);
  });
  exportFrame(mod, "like", shared.like(), "_ _ -> _");

  // Whether @p cell has the shape @p given, into @p held. A view's links and a
  // computed rule's answers are the shape's to give, so either is tested by the
  // frame that reads them.
  const auto tested = [&](RoutineAssembler &as, ShapeWriter &write,
                          const CellRef cell, const CellRef given,
                          const CellRef computes, const CellRef held) {
    const CellRef walks = as.local();
    const auto plain    = as.label();
    const auto done     = as.label();
    as.op(OpcodeKind::Or, {computes, shared.isView(as, write, cell)}, {walks});
    as.branchUnless(walks, plain);
    write.requireHandle(given, shape.marker, "an argument is not a shape");
    const CellRef answer = as.local();
    as.op(OpcodeKind::InvokeFrame, {shared.holds(), cell, given}, {answer});
    as.op(OpcodeKind::Or, {answer, as.falsity()}, {held});
    as.jump(done).placeLabel(plain);
    as.op(OpcodeKind::ShapeHolds, {cell, given}, {held});
    as.placeLabel(done);
  };
  // holds: cell, shape -> whether the cell has the shape. The published ABI
  // answer is Bool for the languages that have one (Vprolog true/false,
  // VLACE Bool, VPL 1/0). VAgent has no Bool, so its import boundary converts
  // this direct Bool to Int 1/0; the routine itself stays generic.
  routine("holds", "_ _ -> Bool",
          [&](RoutineAssembler &as, ShapeWriter &write) {
            const CellRef cell  = write.value(as.argument());
            const CellRef given = write.value(as.argument());
            const CellRef out   = as.result();
            const CellRef held  = as.local();
            tested(as, write, cell, given, shared.computes(as, given), held);
            as.op(OpcodeKind::BoxScalar, {held}, {out});
          });
  // select: cells, shape -> those of them that have the shape
  routine("select", "_* _ -> _*",
          [&](RoutineAssembler &as, ShapeWriter &write) {
            const CellRef cells = as.listArgument();
            const CellRef given = write.value(as.argument());
            const CellRef out   = as.listResult();
            const CellRef held  = as.local();
            const CellRef asks  = shared.computes(as, given);
            as.forEachIn(cells, [&](const CellRef cell) {
              const auto next = as.label();
              tested(as, write, cell, given, asks, held);
              as.branchUnless(held, next);
              as.append(out, cell);
              as.placeLabel(next);
            });
          });
  // first: cell, shape, dimension -> the first cell after it along the
  // dimension that has the shape, or none
  routine(
      "first", "_ _ _ -> _?", [&](RoutineAssembler &as, ShapeWriter &write) {
        const CellRef cell      = write.value(as.argument());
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
        const CellRef asks      = shared.computes(as, wanted);
        const auto plain        = as.label();
        const auto done         = as.label();
        const auto offer        = [&](const CellRef item) {
          const auto next = as.label();
          tested(as, write, item, wanted, asks, held);
          as.branchUnless(held, next);
          as.copyRef(item, out).jump(done).placeLabel(next);
        };
        as.op(OpcodeKind::Not, {write.neighbour(way, shape.bidir)}, {oneWay});
        as.require(oneWay, "a search goes one way along a dimension");
        as.branchUnless(shared.isView(as, write, cell), plain);
        const CellRef shown = as.local();
        as.op(OpcodeKind::InvokeFrame,
              {shared.step(), cell, rank, sign, as.truth(true)}, {shown});
        as.forEachIn(shown, offer);
        as.jump(done).placeLabel(plain);
        as.op(OpcodeKind::Link, {cell, rank, sign}, {start});
        as.forEachFrom(start, rank, sign, offer);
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
      const auto whole    = as.label();
      const auto done     = as.label();
      const auto one      = [&](const CellRef cell, const CellRef with) {
        const CellRef only = as.emptyList();
        as.append(only, cell);
        as.op(kind, {only, with}, {made});
      };
      const CellRef seen = as.falsity();
      as.forEachIn(cells, [&](const CellRef cell) {
        as.op(OpcodeKind::Or, {seen, shared.isView(as, write, cell)}, {seen});
      });
      if (kind == OpcodeKind::ApplyPath) {
        as.op(OpcodeKind::InvokeFrame, {aPath, given}, {given});
        as.branchUnless(seen, whole);
        as.forEachIn(cells, [&](const CellRef cell) {
          const auto plain = as.label();
          const auto next  = as.label();
          as.branchUnless(shared.isView(as, write, cell), plain);
          as.op(OpcodeKind::InvokeFrame, {shared.walk(), cell, given}, {made});
          as.append(out, made).jump(next).placeLabel(plain);
          one(cell, given);
          as.append(out, made).placeLabel(next);
        });
      } else {
        // Either reads and writes a cell's own links, and a view has none: they
        // are the cell's it is over, along the dimensions its shape leads to.
        const CellRef none = as.local();
        as.op(OpcodeKind::Not, {seen}, {none});
        as.require(none, std::string{name} +
                             " works on the links of a cell, and a view has "
                             "none of its own: give it source(v), the cell the "
                             "view v is over");
        // A computed rule's answer is each cell's own.
        as.branchUnless(shared.computes(as, given), whole);
        as.forEachIn(cells, [&](const CellRef cell) {
          const CellRef settled = as.local();
          as.op(OpcodeKind::InvokeFrame, {shared.settle(), cell, given},
                {settled});
          one(cell, settled);
          as.append(out, made);
        });
      }
      as.jump(done).placeLabel(whole);
      as.op(kind, {cells, given}, {made});
      as.append(out, made).placeLabel(done);
    });
  };
  each("apply", OpcodeKind::ApplyShape);
  each("project", OpcodeKind::ShapeProject);
  each("reach", OpcodeKind::ApplyPath);
}

} // namespace zigzag::vortex
