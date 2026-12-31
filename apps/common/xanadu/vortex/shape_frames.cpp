#include "common/xanadu/vortex/shape_frames.hpp"

#include <array>
#include <cstdint>
#include <initializer_list>

#include "common/xanadu/vortex/closure_witness.hpp"
#include "common/xanadu/vortex/view_cells.hpp"
#include "common/xanadu/vortex/vortex_comparison.hpp"

namespace zigzag::vortex {

ShapeFrames::ShapeFrames(VortexCore &core, VortexVM &vm,
                         const std::string_view name)
    : core_(core), vm_(vm), name_(name), shape_(ensureShapeDimensions(core)),
      path_(ensurePathDimensions(core)),
      // Not viewOfDimension: a core that names it has had a view made in it
      // (findViewDimensions), which is what lets a program that meets none
      // step without asking. So it is named by the first view.
      viewed_(core.findOrMintDimension(viewMarkerDimension)) {}

CellRef ShapeFrames::made(std::optional<CellRef> &slot,
                          const std::string_view what, const Body body) {
  if (slot) return *slot;
  RoutineAssembler as(core_, vm_, name_ + ": " + std::string{what});
  ShapeWriter write(as, shape_, core_.dims().grab);
  // Known from here on: a frame may call itself.
  slot = as.self();
  body(as, write);
  slot = as.finish();
  instructions_.insert(instructions_.end(), as.instructions().begin(),
                       as.instructions().end());
  return *slot;
}

void ShapeFrames::demand(RoutineAssembler &as, const CellRef condition,
                         const std::string_view before, const CellRef named,
                         const std::string_view after) {
  const auto refused = as.label();
  const auto go      = as.label();
  as.branchUnless(condition, refused);
  as.jump(go).placeLabel(refused);
  // The text is put together only for a run that stops here.
  const CellRef message =
      as.copyOf(as.constant(std::string{before} + std::string{after}));
  as.op(OpcodeKind::Splice,
        {message, as.constant(static_cast<std::int64_t>(before.size())),
         as.zero(), named},
        {as.local()});
  as.op(OpcodeKind::Assert, {as.truth(false), message});
  as.placeLabel(go);
}

CellRef ShapeFrames::named(RoutineAssembler &as) {
  const CellRef held = as.local();
  as.copyRef(as.argument(), held);
  return held;
}

CellRef ShapeFrames::isView(RoutineAssembler &as, ShapeWriter &write,
                            const CellRef cell) {
  return as.present(write.neighbour(cell, viewed_));
}

CellRef ShapeFrames::isFunction(RoutineAssembler &as, const CellRef value) {
  const CellRef claim = as.local();
  const CellRef held  = as.local();
  as.op(OpcodeKind::Link, {value, *core_.dims().runtimeObjectClaim, as.one()},
        {claim});
  as.op(OpcodeKind::Eq, {claim, as.constant(closureValueClaimText)}, {held});
  return held;
}

CellRef ShapeFrames::computes(RoutineAssembler &as, const CellRef shape) {
  const CellRef found = as.local();
  as.op(OpcodeKind::InvokeFrame, {computesFrame(), shape}, {found});
  return found;
}

CellRef ShapeFrames::computesFrame() {
  return made(
      computes_, "computes", [&](RoutineAssembler &as, ShapeWriter &write) {
        const CellRef shape = as.argument();
        const CellRef out   = as.result();
        const CellRef found = as.falsity();
        as.forEachFrom(
            write.neighbour(shape, shape_.rule), shape_.rule, as.one(),
            [&](const CellRef rule) {
              const auto next  = as.label();
              const auto other = as.label();
              const CellRef called =
                  as.present(write.neighbour(rule, shape_.fn));
              const CellRef is    = as.local();
              const CellRef known = as.local();
              as.op(OpcodeKind::Or, {found, called}, {found});
              as.op(OpcodeKind::Eq,
                    {write.neighbour(rule, shape_.kind),
                     as.constant(viewKindComputed)},
                    {is});
              as.branchUnless(is, other);
              as.op(OpcodeKind::Or,
                    {called, as.present(write.neighbour(rule, shape_.target))},
                    {known});
              demand(as, known, "computed dimension '", rule,
                     "' has no function here: it stands in a shape that was "
                     "written inside another where only the program that wrote "
                     "it can answer it. Give that shape a name first");
              as.jump(next).placeLabel(other);
              as.branchUnless(as.present(write.neighbour(rule, shape_.nested)),
                              next);
              const CellRef inner = as.local();
              as.op(OpcodeKind::InvokeFrame,
                    {as.self(), nestedOf(as, write, rule)}, {inner});
              as.op(OpcodeKind::Or, {found, inner}, {found});
              as.placeLabel(next);
            });
        as.op(OpcodeKind::BoxScalar, {found}, {out});
      });
}

// -- copies -------------------------------------------------------------------

CellRef ShapeFrames::copySteps() {
  return made(
      copySteps_, "copy steps", [&](RoutineAssembler &as, ShapeWriter &write) {
        const CellRef given = as.argument();
        const CellRef tail  = as.argument();
        const CellRef out   = as.result();
        as.copyRef(tail, out);
        as.forEachFrom(
            write.neighbour(given, path_.step), path_.step, as.one(),
            [&](const CellRef step) {
              const CellRef made  = as.copyOf(step);
              const CellRef along = as.local();
              as.op(OpcodeKind::CellOfReference,
                    {write.neighbour(step, path_.dim)}, {along});
              write.refer(made, path_.dim, along);
              for (const DimRef part : {path_.dir, path_.bidir})
                write.link(made, part, as.copyOf(write.neighbour(step, part)));
              const auto whole    = as.label();
              const CellRef first = write.neighbour(step, path_.clamp);
              as.branchUnless(as.present(first), whole);
              const CellRef from = as.copyOf(first);
              write.link(made, path_.clamp, from);
              const CellRef last = write.neighbour(first, path_.clamp);
              as.branchUnless(as.present(last), whole);
              write.link(from, path_.clamp, as.copyOf(last));
              as.placeLabel(whole);
              write.link(out, path_.step, made);
              as.copyRef(made, out);
            });
      });
}

CellRef ShapeFrames::copyPath(RoutineAssembler &as, ShapeWriter &write,
                              const CellRef given) {
  const CellRef copy  = copySteps();
  const CellRef whole = write.handle(path_.marker);
  as.op(OpcodeKind::InvokeFrame, {copy, given, whole}, {as.local()});
  return whole;
}

CellRef ShapeFrames::nestedOf(RoutineAssembler &as, ShapeWriter &write,
                              const CellRef rule) {
  // A shape the rule owns has a witness; a reference to one has none.
  const CellRef held  = write.neighbour(rule, shape_.nested);
  const CellRef inner = as.local();
  const auto shared   = as.label();
  const auto done     = as.label();
  as.branchUnless(as.present(write.neighbour(held, shape_.epoch)), shared);
  as.copyRef(held, inner);
  as.jump(done).placeLabel(shared);
  as.op(OpcodeKind::CellOfReference, {held}, {inner});
  as.placeLabel(done);
  return inner;
}

CellRef ShapeFrames::copyRule() {
  return made(
      copyRule_, "copy rule", [&](RoutineAssembler &as, ShapeWriter &write) {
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
        // What a reference names, named again.
        const auto again = [&](const CellRef from, const DimRef along,
                               const CellRef to) {
          const CellRef named = as.local();
          as.op(OpcodeKind::CellOfReference, {from}, {named});
          write.refer(to, along, named);
        };
        for (const DimRef part :
             {shape_.kind, shape_.neg, shape_.bidir, shape_.dir, shape_.target})
          each(part, [&](const CellRef held) {
            write.link(made, part, as.copyOf(held));
          });
        for (const DimRef mark : {shape_.voided, shape_.late})
          each(mark, [&](CellRef) { write.link(made, mark, made); });
        for (const DimRef reference : {shape_.dim, shape_.fn})
          each(reference,
               [&](const CellRef box) { again(box, reference, made); });
        each(shape_.to, [&](const CellRef held) {
          // A binder's name, or the dimension a pivot goes to, which has an
          // edge.
          const CellRef copy = as.copyOf(held);
          write.link(made, shape_.to, copy);
          const auto none   = as.label();
          const CellRef box = write.neighbour(held, shape_.dim);
          as.branchUnless(as.present(box), none);
          again(box, shape_.dim, copy);
          as.placeLabel(none);
        });
        each(shape_.nested, [&](CellRef) {
          write.refer(made, shape_.nested, nestedOf(as, write, rule));
        });
        each(shape_.via, [&](const CellRef held) {
          write.link(made, shape_.via, copyPath(as, write, held));
        });
        as.copyRef(made, out);
      });
}

CellRef ShapeFrames::answeredBy() {
  return made(
      answeredBy_, "computed", [&](RoutineAssembler &as, ShapeWriter &write) {
        const CellRef rule  = as.argument();
        const CellRef given = write.value(as.argument());
        const auto value    = as.label();
        const auto same     = as.label();
        const auto done     = as.label();
        const CellRef into  = as.local();
        // The rule of another shape answers as it does there.
        as.branchUnless(as.present(write.neighbour(given, shape_.kind)), value);
        as.copyRef(write.neighbour(given, shape_.target), into);
        const auto called = as.label();
        as.branchUnless(as.present(write.neighbour(given, shape_.fn)), called);
        write.refer(rule, shape_.fn, write.named(given, shape_.fn));
        as.jump(done).placeLabel(called);
        demand(as, as.present(into), "computed dimension '", rule,
               "' has nothing to answer it");
        write.link(rule, shape_.target, as.copyOf(into));
        as.jump(done).placeLabel(value);
        as.branchUnless(isFunction(as, given), same);
        write.refer(rule, shape_.fn, given);
        as.jump(done).placeLabel(same);
        write.requirePlain(
            given,
            "a computed dimension is given a function of the cell, "
            "or a plain value",
            {shape_.marker, path_.marker, viewed_});
        write.link(rule, shape_.target, as.copyOf(given));
        as.placeLabel(done);
      });
}

CellRef ShapeFrames::bind() {
  return made(bind_, "bind", [&](RoutineAssembler &as, ShapeWriter &write) {
    const CellRef shape   = as.argument();
    const CellRef answers = as.listArgument();
    const CellRef out     = as.result();
    const CellRef made    = write.handle(shape_.marker);
    const CellRef tail    = as.local();
    const CellRef next    = as.local();
    as.copyRef(made, tail);
    as.op(OpcodeKind::StreamBegin, {answers}, {next});
    as.forEachFrom(write.neighbour(shape, shape_.rule), shape_.rule, as.one(),
                   [&](const CellRef rule) {
                     const CellRef copy   = as.local();
                     const CellRef open   = as.local();
                     const CellRef held   = as.local();
                     const CellRef answer = as.local();
                     const CellRef given  = as.local();
                     const auto linked    = as.label();
                     as.op(OpcodeKind::Eq,
                           {write.neighbour(rule, shape_.kind),
                            as.constant(viewKindComputed)},
                           {open});
                     as.op(OpcodeKind::Or,
                           {as.present(write.neighbour(rule, shape_.fn)),
                            as.present(write.neighbour(rule, shape_.target))},
                           {held});
                     as.op(OpcodeKind::Not, {held}, {held});
                     as.op(OpcodeKind::And, {open, held}, {open});
                     as.op(OpcodeKind::InvokeFrame, {copyRule(), rule}, {copy});
                     as.branchUnless(open, linked);
                     as.op(OpcodeKind::IteratorNext, {next}, {answer, given});
                     demand(as, given, "computed dimension '", rule,
                            "' has nothing to answer it");
                     as.op(OpcodeKind::InvokeFrame,
                           {answeredBy(), copy, answer});
                     as.placeLabel(linked);
                     write.link(tail, shape_.rule, copy);
                     as.copyRef(copy, tail);
                   });
    as.copyRef(made, out);
  });
}

// -- views --------------------------------------------------------------------

CellRef ShapeFrames::wrap() {
  return made(wrap_, "wrap", [&](RoutineAssembler &as, ShapeWriter &write) {
    const CellRef cell  = named(as);
    const CellRef shape = named(as);
    const CellRef out   = as.result();
    // Its value, for whoever takes the view for a value. Taken now: a step
    // reads the cell itself, never this.
    const CellRef made = as.copyOf(cell);
    const CellRef of   = as.local();
    as.op(OpcodeKind::DimByName, {as.constant(viewOfDimension), as.one()},
          {of});
    // Only the new view and cells of its own are linked, so nothing is
    // written on the cell or the shape.
    write.refer(made, core_.dims().grab, made);
    write.refer(made, viewed_, cell).refer(made, of, shape);
    CellRef previous = made;
    for (const CellRef named : {cell, shape}) {
      const CellRef born = as.local();
      as.op(OpcodeKind::EpochOfCell, {named}, {born});
      const CellRef witness = write.boxed(born);
      write.link(previous, shape_.epoch, witness);
      previous = witness;
    }
    as.copyRef(made, out);
  });
}

CellRef ShapeFrames::view() {
  return made(view_, "view", [&](RoutineAssembler &as, ShapeWriter &write) {
    const CellRef cell  = write.value(as.argument());
    const CellRef shape = write.value(as.argument());
    const CellRef out   = as.result();
    as.require(as.present(cell), "a view is made of a cell, and none is given");
    write.requireHandle(shape, shape_.marker,
                        "a view is made of a cell and a shape");
    as.forEachFrom(
        write.neighbour(shape, shape_.rule), shape_.rule, as.one(),
        [&](const CellRef rule) {
          const CellRef kind = write.neighbour(rule, shape_.kind);
          const auto unless  = [&](const std::string_view named,
                                  const RoutineAssembler::Label other) {
            const CellRef is = as.local();
            as.op(OpcodeKind::Eq, {kind, as.constant(named)}, {is});
            as.branchUnless(is, other);
          };
          const auto either = [&](const std::initializer_list<DimRef> parts) {
            const CellRef any = as.falsity();
            for (const DimRef part : parts)
              as.op(OpcodeKind::Or,
                    {any, as.present(write.neighbour(rule, part))}, {any});
            return any;
          };
          const auto notComputed = as.label();
          const auto done        = as.label();
          unless(viewKindComputed, notComputed);
          demand(as, either({shape_.fn, shape_.target, shape_.voided}),
                 "computed dimension '", rule,
                 "' has no function here: it was made where only the program "
                 "that wrote it can answer it");
          as.jump(done).placeLabel(notComputed);
          const auto writes = as.label();
          const auto plain  = as.label();
          unless(shapeKindDim, writes);
          const CellRef none = as.local();
          as.op(OpcodeKind::Not,
                {either({shape_.target, shape_.via, shape_.to, shape_.voided,
                         shape_.late})},
                {none});
          as.branchUnless(none, plain);
          as.jump(done).placeLabel(writes);
          unless(shapeKindNested, done);
          as.placeLabel(plain);
          demand(as, as.truth(false), "a rule with a value ('", rule,
                 ": ...') is not one of a view: a view writes nothing. A value "
                 "for a missing link is written ?:, and one for every cell :=");
          as.placeLabel(done);
        });
    as.op(OpcodeKind::InvokeFrame, {wrap(), cell, shape}, {out});
  });
}

CellRef ShapeFrames::open() {
  return made(open_, "view", [&](RoutineAssembler &as, ShapeWriter &write) {
    const CellRef view   = as.argument();
    const CellRef source = as.result();
    const CellRef shape  = as.result();
    const CellRef of     = as.local();
    as.op(OpcodeKind::DimByName, {as.constant(viewOfDimension), as.zero()},
          {of});
    // What the references name is only as good as the epochs beside them: a
    // cell released and its number made again answers a later one.
    const CellRef first  = write.neighbour(view, shape_.epoch);
    const CellRef second = write.neighbour(first, shape_.epoch);
    struct End {
      CellRef into;
      DimRef along;
      CellRef witness;
      std::string_view what;
    };
    const auto text = [&](const ArenaManifold::Freshness outcome) {
      return as.constant(std::string_view{ArenaManifold::toString(outcome)});
    };
    for (const End &end : {End{source, viewed_, first, "source"},
                           End{shape, of, second, "shape"}}) {
      as.op(OpcodeKind::CellOfReference, {write.neighbour(view, end.along)},
            {end.into});
      const CellRef state = as.local();
      const CellRef fresh = as.local();
      const auto judge    = as.label();
      const auto good     = as.label();
      as.op(OpcodeKind::FreshnessOfCell, {end.into, end.witness}, {state});
      as.op(OpcodeKind::Eq, {state, text(ArenaManifold::Freshness::Fresh)},
            {fresh});
      as.branchUnless(fresh, judge);
      as.jump(good).placeLabel(judge);
      const auto refuse = [&](const ArenaManifold::Freshness outcome,
                              const std::string &message) {
        const CellRef other = as.local();
        as.op(OpcodeKind::Neq, {state, text(outcome)}, {other});
        as.require(other, message);
      };
      const std::string what{end.what};
      refuse(ArenaManifold::Freshness::NoCell,
             "a dynamic view handle names a " + what +
                 " that is no longer a cell: it was released");
      refuse(ArenaManifold::Freshness::Released, viewNumberReusedReason(what));
      as.require(as.truth(false), viewWitnessMissingReason());
      as.placeLabel(good);
    }
  });
}

CellRef ShapeFrames::source() {
  return made(source_, "source", [&](RoutineAssembler &as, ShapeWriter &write) {
    const CellRef given = write.value(as.argument());
    const CellRef out   = as.result();
    const auto again    = as.label();
    const auto done     = as.label();
    as.copyRef(given, out);
    as.placeLabel(again);
    as.branchUnless(isView(as, write, out), done);
    as.op(OpcodeKind::InvokeFrame, {open(), out}, {out, as.local()});
    as.jump(again).placeLabel(done);
  });
}

CellRef ShapeFrames::like() {
  return made(like_, "like", [&](RoutineAssembler &as, ShapeWriter &write) {
    const CellRef view  = as.argument();
    const CellRef cell  = as.argument();
    const CellRef out   = as.result();
    const CellRef under = as.local();
    const CellRef shape = as.local();
    const CellRef seen  = as.local();
    const auto single   = as.label();
    const auto plain    = as.label();
    as.copyRef(cell, out);
    as.branchUnless(isView(as, write, view), plain);
    as.op(OpcodeKind::InvokeFrame, {open(), view}, {under, shape});
    as.copyRef(cell, seen);
    as.branchUnless(isView(as, write, under), single);
    as.op(OpcodeKind::InvokeFrame, {as.self(), under, cell}, {seen});
    as.placeLabel(single);
    as.op(OpcodeKind::InvokeFrame, {wrap(), seen, shape}, {out});
    as.placeLabel(plain);
  });
}

CellRef ShapeFrames::fold() {
  return made(fold_, "rules", [&](RoutineAssembler &as, ShapeWriter &write) {
    const CellRef shape     = as.argument();
    const CellRef dimension = as.argument();
    const CellRef way       = as.argument();
    const CellRef along     = as.result();
    const CellRef computed  = as.result();
    const CellRef fallback  = as.result();
    // Whether the rules so far show the step, and whether any of them is one
    // that leaves the rest of the cell's links out.
    const CellRef shown   = as.falsity();
    const CellRef narrows = as.falsity();
    const auto set        = [&](const CellRef flag) {
      as.op(OpcodeKind::Eq, {as.zero(), as.zero()}, {flag});
    };
    const auto unset = [&](const CellRef flag) {
      as.op(OpcodeKind::Lt, {as.zero(), as.zero()}, {flag});
    };
    const auto drop = [&](const CellRef slot) {
      as.op(OpcodeKind::ClearCellRefs, {}, {slot});
    };
    as.copyRef(dimension, along);
    // Of the rules about a dimension the last decides, so one that shows or
    // hides its own links takes the place of a pivot or a function before it.
    const auto itself = [&] {
      as.copyRef(dimension, along);
      drop(computed);
    };
    as.forEachFrom(
        write.neighbour(shape, shape_.rule), shape_.rule, as.one(),
        [&](const CellRef rule) {
          const auto next    = as.label();
          const CellRef kind = write.neighbour(rule, shape_.kind);
          const CellRef test = as.local();
          const auto unless  = [&](const std::string_view named,
                                  const RoutineAssembler::Label other) {
            as.op(OpcodeKind::Eq, {kind, as.constant(named)}, {test});
            as.branchUnless(test, other);
          };
          const auto oneLink = as.label();
          const auto shows   = as.label();
          unless(shapeKindWildcard, oneLink);
          set(narrows);
          drop(fallback);
          as.branchUnless(write.neighbour(rule, shape_.neg), shows);
          unset(shown);
          itself();
          as.jump(next).placeLabel(shows);
          set(shown);
          as.jump(next).placeLabel(oneLink);

          const CellRef same = as.local();
          as.op(OpcodeKind::SameCell,
                {write.named(rule, shape_.dim), dimension}, {same});
          const CellRef sameWay = as.local();
          const auto directed   = [&] {
            as.op(OpcodeKind::Eq, {write.neighbour(rule, shape_.dir), way},
                    {sameWay});
          };
          const auto notDim   = as.label();
          const auto notPivot = as.label();
          const auto negated  = as.label();
          unless(shapeKindDim, notDim);
          set(narrows);
          as.branchUnless(same, next);
          as.op(OpcodeKind::Not, {write.neighbour(rule, shape_.neg)}, {test});
          as.branchUnless(test, negated);
          directed();
          as.op(OpcodeKind::Or, {write.neighbour(rule, shape_.bidir), sameWay},
                {test});
          as.branchUnless(test, next);
          set(shown);
          drop(fallback);
          itself();
          as.jump(next).placeLabel(negated);
          // A link that must not be there is not there either way.
          unset(shown);
          drop(fallback);
          itself();
          as.jump(next).placeLabel(notDim);

          unless(viewKindPivot, notPivot);
          as.branchUnless(same, next);
          set(shown);
          drop(computed);
          as.copyRef(write.named(write.neighbour(rule, shape_.to), shape_.dim),
                     along);
          as.jump(next).placeLabel(notPivot);

          const auto notDefault = as.label();
          unless(shapeKindDefault, notDefault);
          set(narrows);
          as.branchUnless(same, next);
          directed();
          as.branchUnless(sameWay, next);
          // The first of several is the one that fills the gap.
          as.op(OpcodeKind::Not, {as.present(fallback)}, {test});
          set(shown);
          as.branchUnless(test, next);
          as.copyRef(write.neighbour(rule, shape_.target), fallback);
          as.jump(next).placeLabel(notDefault);

          as.branchUnless(same, next);
          directed();
          as.branchUnless(sameWay, next);
          unless(viewKindComputed, next);
          set(shown);
          as.copyRef(rule, computed);
          as.placeLabel(next);
        });
    const CellRef open = as.local();
    const auto hidden  = as.label();
    const auto done    = as.label();
    as.op(OpcodeKind::Not, {narrows}, {open});
    as.op(OpcodeKind::Or, {shown, open}, {shown});
    as.branchUnless(shown, hidden);
    as.jump(done).placeLabel(hidden);
    for (const CellRef slot : {along, computed, fallback}) drop(slot);
    as.placeLabel(done);
  });
}

CellRef ShapeFrames::computed(RoutineAssembler &as, ShapeWriter &write,
                              const CellRef rule, const CellRef cell) {
  const CellRef found = as.local();
  const auto held     = as.label();
  const auto done     = as.label();
  as.op(OpcodeKind::ClearCellRefs, {}, {found});
  as.branchUnless(as.present(write.neighbour(rule, shape_.fn)), held);
  const CellRef answer  = as.local();
  const CellRef answers = as.emptyList();
  const CellRef next    = as.local();
  const CellRef any     = as.local();
  const CellRef more    = as.local();
  const CellRef single  = as.local();
  as.applyInto(answer, write.named(rule, shape_.fn), std::array{cell});
  as.append(answers, answer);
  as.op(OpcodeKind::StreamBegin, {answers}, {next});
  as.op(OpcodeKind::IteratorNext, {next}, {found, any});
  as.op(OpcodeKind::IteratorNext, {next}, {as.local(), more});
  as.op(OpcodeKind::Not, {more}, {single});
  demand(as, single, "computed dimension '", rule,
         "' answers more than one cell; it is one value for each cell");
  as.jump(done).placeLabel(held);
  const auto none = as.label();
  as.branchUnless(as.present(write.neighbour(rule, shape_.target)), none);
  as.copyRef(as.copyOf(write.neighbour(rule, shape_.target)), found);
  as.placeLabel(none).placeLabel(done);
  return found;
}

CellRef ShapeFrames::step() {
  return made(step_, "step", [&](RoutineAssembler &as, ShapeWriter &write) {
    const CellRef cell      = as.argument();
    const CellRef dimension = named(as);
    const CellRef way       = as.argument();
    const CellRef sole      = as.argument();
    const CellRef out       = as.listResult();
    const CellRef source    = as.local();
    const CellRef shape     = as.local();
    const CellRef along     = as.local();
    const CellRef rule      = as.local();
    const CellRef fallback  = as.local();
    const auto plain        = as.label();
    const auto done         = as.label();
    // Every cell after @p from along @p on: a rank that rings ends where it
    // comes back to.
    const auto walked = [&](const CellRef from, const CellRef on,
                            const auto &body) {
      const CellRef iterator = as.local();
      const CellRef item     = as.local();
      const CellRef held     = as.local();
      const auto again       = as.label();
      const auto end         = as.label();
      as.op(OpcodeKind::RankBegin, {from, on, way}, {iterator});
      as.placeLabel(again);
      as.op(OpcodeKind::IteratorNext, {iterator}, {item, held});
      as.branchUnless(held, end);
      body(item);
      as.jump(again).placeLabel(end);
    };
    as.branchUnless(isView(as, write, cell), plain);
    as.op(OpcodeKind::InvokeFrame, {open(), cell}, {source, shape});
    as.op(OpcodeKind::InvokeFrame, {fold(), shape, dimension, way},
          {along, rule, fallback});
    as.branchUnless(as.present(along), done);

    const auto linked = as.label();
    as.branchUnless(as.present(rule), linked);
    demand(as, sole, "computed dimension '", dimension,
           "' does not take a bidirectional step: it answers one signed "
           "dimension");
    // Of the cell the view is over, so that a dimension cannot be asked for
    // its own answer. What it answers has left the view.
    as.append(out, computed(as, write, rule, source));
    as.jump(done).placeLabel(linked);

    const CellRef found = as.falsity();
    const auto reached  = [&](const CellRef item) {
      const CellRef seen = as.local();
      as.op(OpcodeKind::Eq, {as.zero(), as.zero()}, {found});
      as.op(OpcodeKind::InvokeFrame, {wrap(), item, shape}, {seen});
      as.append(out, seen);
    };
    const auto cells = as.label();
    const auto after = as.label();
    as.branchUnless(isView(as, write, source), cells);
    // A view of a view: what the inner one shows, seen through this one.
    const CellRef inner = as.local();
    as.op(OpcodeKind::InvokeFrame, {as.self(), source, along, way, sole},
          {inner});
    as.forEachIn(inner, [&](const CellRef item) {
      const auto left = as.label();
      const auto next = as.label();
      as.branchUnless(isView(as, write, item), left);
      reached(item);
      as.jump(next).placeLabel(left);
      as.op(OpcodeKind::Eq, {as.zero(), as.zero()}, {found});
      as.append(out, item);
      as.placeLabel(next);
    });
    as.jump(after).placeLabel(cells);
    walked(source, along, reached);
    as.placeLabel(after);

    as.branchUnless(as.present(fallback), done);
    demand(as, sole, "a default rule ('", dimension,
           " ?: ...') does not take a bidirectional step: it supplies one "
           "signed link");
    const CellRef missing = as.local();
    as.op(OpcodeKind::Not, {found}, {missing});
    as.branchUnless(missing, done);
    as.append(out, as.copyOf(fallback));
    as.jump(done).placeLabel(plain);
    walked(cell, dimension, [&](const CellRef item) { as.append(out, item); });
    as.placeLabel(done);
  });
}

CellRef ShapeFrames::stepNamed() {
  return made(
      stepNamed_, "step by name", [&](RoutineAssembler &as, ShapeWriter &) {
        const CellRef cell      = as.argument();
        const CellRef name      = as.argument();
        const CellRef way       = as.argument();
        const CellRef out       = as.listResult();
        const CellRef dimension = as.local();
        const CellRef single    = as.local();
        const CellRef some      = as.local();
        const auto both         = as.label();
        const auto done         = as.label();
        as.op(OpcodeKind::DimByName, {name, as.one()}, {dimension});
        as.op(OpcodeKind::Neq, {way, as.zero()}, {single});
        as.branchUnless(single, both);
        as.op(OpcodeKind::InvokeFrame,
              {step(), cell, dimension, way, as.truth(true)}, {some});
        as.append(out, some);
        as.jump(done).placeLabel(both);
        for (const CellRef each : {as.one(), as.minusOne()}) {
          as.op(OpcodeKind::InvokeFrame,
                {step(), cell, dimension, each, as.truth(false)}, {some});
          as.append(out, some);
        }
        as.placeLabel(done);
      });
}

CellRef ShapeFrames::next() {
  return made(next_, "next", [&](RoutineAssembler &as, ShapeWriter &) {
    const CellRef cell      = as.argument();
    const CellRef dimension = named(as);
    const CellRef way       = as.argument();
    const CellRef out       = as.result();
    const CellRef cells     = as.local();
    const CellRef reached   = as.local();
    as.op(OpcodeKind::InvokeFrame,
          {step(), cell, dimension, way, as.truth(true)}, {cells});
    as.op(OpcodeKind::StreamBegin, {cells}, {reached});
    as.op(OpcodeKind::IteratorNext, {reached}, {out, as.local()});
  });
}

CellRef ShapeFrames::list() {
  return made(list_, "cells", [&](RoutineAssembler &as, ShapeWriter &write) {
    const CellRef cell      = as.argument();
    const CellRef name      = as.argument();
    const CellRef way       = as.argument();
    const CellRef filter    = as.argument();
    const CellRef filterWay = as.argument();
    const CellRef head      = as.argument();
    const CellRef out       = as.result();
    const CellRef cells     = as.local();
    const CellRef tail      = as.local();
    const CellRef old       = as.local();
    const auto cleared      = as.label();
    const auto again        = as.label();
    const DimRef first      = core_.dims().grab;
    const DimRef rest       = core_.dims().step;
    as.op(OpcodeKind::InvokeFrame, {stepNamed(), cell, name, way}, {cells});
    // A list made here before gives way to this one, box by box, so that none
    // of its boxes keeps another.
    as.copyRef(write.neighbour(head, first), old);
    as.branchUnless(as.present(old), cleared);
    as.op(OpcodeKind::Break, {head, first, as.one()}, {as.local()});
    as.placeLabel(again);
    const CellRef following = as.local();
    as.copyRef(write.neighbour(old, rest), following);
    as.branchUnless(as.present(following), cleared);
    as.op(OpcodeKind::Break, {old, rest, as.one()}, {as.local()});
    as.copyRef(following, old).jump(again).placeLabel(cleared);

    const CellRef some = as.falsity();
    as.forEachIn(cells, [&](const CellRef item) {
      const auto shown  = as.label();
      const auto next   = as.label();
      const auto later  = as.label();
      const auto linked = as.label();
      as.branchUnless(filterWay, shown);
      const CellRef has  = as.local();
      const CellRef each = as.local();
      const CellRef held = as.local();
      as.op(OpcodeKind::InvokeFrame, {stepNamed(), item, filter, filterWay},
            {has});
      as.op(OpcodeKind::StreamBegin, {has}, {each});
      as.op(OpcodeKind::IteratorNext, {each}, {as.local(), held});
      as.branchUnless(held, next);
      as.placeLabel(shown);
      const CellRef kept = as.local();
      as.op(OpcodeKind::MakeReference, {item}, {kept});
      as.branchUnless(some, later);
      write.link(tail, rest, kept);
      as.jump(linked).placeLabel(later);
      write.link(head, first, kept);
      as.op(OpcodeKind::Eq, {as.zero(), as.zero()}, {some});
      as.placeLabel(linked);
      as.copyRef(kept, tail).placeLabel(next);
    });
    as.copyRef(head, out);
  });
}

CellRef ShapeFrames::target() {
  return made(target_, "write", [&](RoutineAssembler &as, ShapeWriter &write) {
    const CellRef given    = as.argument();
    const CellRef asked    = named(as);
    const CellRef way      = as.argument();
    const CellRef cell     = as.result();
    const CellRef along    = as.result();
    const CellRef onward   = as.local();
    const CellRef seen     = as.local();
    const CellRef shape    = as.local();
    const CellRef rule     = as.local();
    const CellRef fallback = as.local();
    const CellRef none     = as.local();
    const auto again       = as.label();
    const auto under       = as.label();
    const auto done        = as.label();
    as.copyRef(given, seen).copyRef(asked, onward).placeLabel(again);
    as.branchUnless(isView(as, write, seen), under);
    as.op(OpcodeKind::InvokeFrame, {open(), seen}, {seen, shape});
    as.op(OpcodeKind::InvokeFrame, {fold(), shape, onward, way},
          {onward, rule, fallback});
    as.op(OpcodeKind::Not, {as.present(rule)}, {none});
    demand(as, none, "computed dimension '", asked,
           "' of a dynamic view cannot be written (%): its function only "
           "reads");
    as.op(OpcodeKind::Not, {as.present(fallback)}, {none});
    demand(as, none, "a default rule ('", asked,
           " ?: ...') of a dynamic view cannot be written (%): it is a value "
           "read where there is no link, and there is no cell to write "
           "through");
    as.branchUnless(as.present(onward), done);
    as.jump(again).placeLabel(under);
    as.copyRef(seen, cell).copyRef(onward, along);
    as.placeLabel(done);
  });
}

CellRef ShapeFrames::targetNamed() {
  return made(targetNamed_, "write by name",
              [&](RoutineAssembler &as, ShapeWriter &) {
                const CellRef cell      = as.argument();
                const CellRef name      = as.argument();
                const CellRef way       = as.argument();
                const CellRef out       = as.result();
                const CellRef along     = as.result();
                const CellRef dimension = as.local();
                as.op(OpcodeKind::DimByName, {name, as.one()}, {dimension});
                as.op(OpcodeKind::InvokeFrame, {target(), cell, dimension, way},
                      {out, along});
              });
}

CellRef ShapeFrames::place() {
  return made(place_, "place", [&](RoutineAssembler &as, ShapeWriter &) {
    const CellRef cell      = as.argument();
    const CellRef dimension = named(as);
    const CellRef way       = as.argument();
    const CellRef out       = as.result();
    const CellRef along     = as.result();
    as.op(OpcodeKind::InvokeFrame, {target(), cell, dimension, way},
          {out, along});
    demand(as, as.present(out), "a view does not show '", dimension,
           "', so nothing can be linked there through it");
  });
}

CellRef ShapeFrames::walk() {
  return made(walk_, "path", [&](RoutineAssembler &as, ShapeWriter &write) {
    const CellRef cell  = as.argument();
    const CellRef route = write.value(as.argument());
    const CellRef out   = as.listResult();
    const CellRef some  = as.local();
    write.requireHandle(route, path_.marker, "an argument is not a path");
    as.append(out, cell);
    as.forEachFrom(
        write.neighbour(route, path_.step), path_.step, as.one(),
        [&](const CellRef each) {
          const CellRef reached   = as.emptyList();
          const CellRef dimension = write.named(each, path_.dim);
          const CellRef way       = write.neighbour(each, path_.dir);
          const auto follow       = [&](const CellRef item, const CellRef along,
                                  const bool sole) {
            as.op(OpcodeKind::InvokeFrame,
                        {step(), item, dimension, along, as.truth(sole)}, {some});
            as.append(reached, some);
          };
          as.forEachIn(out, [&](const CellRef item) {
            const auto single = as.label();
            const auto next   = as.label();
            as.branchUnless(write.neighbour(each, path_.bidir), single);
            follow(item, as.one(), false);
            follow(item, as.minusOne(), false);
            as.jump(next).placeLabel(single);
            follow(item, way, true);
            as.placeLabel(next);
          });
          as.op(OpcodeKind::StreamClear, {}, {out});
          // The place or places of a clamp, from 0, or from -1 at the end; one
          // past either end is the end's (path_cells.cpp, clampIndex).
          const auto whole    = as.label();
          const auto done     = as.label();
          const CellRef first = write.neighbour(each, path_.clamp);
          as.branchUnless(as.present(first), whole);
          const CellRef count = as.local();
          const CellRef place = as.local();
          const auto start    = [&](const CellRef number) {
            as.op(OpcodeKind::Add, {as.zero(), as.zero()}, {number});
          };
          start(count);
          as.forEachIn(reached, [&](CellRef) {
            as.op(OpcodeKind::Add, {count, as.one()}, {count});
          });
          const CellRef last = as.local();
          as.op(OpcodeKind::Sub, {count, as.one()}, {last});
          const auto within = [&](const CellRef written) {
            const CellRef at   = as.local();
            const CellRef back = as.local();
            const auto forward = as.label();
            const auto bounded = as.label();
            as.op(OpcodeKind::Lt, {written, as.zero()}, {back});
            as.branchUnless(back, forward);
            as.op(OpcodeKind::Add, {count, written}, {at});
            as.jump(bounded).placeLabel(forward);
            as.op(OpcodeKind::Add, {written, as.zero()}, {at});
            as.placeLabel(bounded);
            as.op(OpcodeKind::Max, {at, as.zero()}, {at});
            as.op(OpcodeKind::Min, {at, last}, {at});
            return at;
          };
          const CellRef from = within(first);
          const CellRef end  = as.local();
          const auto alone   = as.label();
          as.copyRef(first, end);
          as.branchUnless(as.present(write.neighbour(first, path_.clamp)),
                          alone);
          as.copyRef(write.neighbour(first, path_.clamp), end);
          as.placeLabel(alone);
          const CellRef to = within(end);
          // The place of the item the loop is at: -1 before the first.
          as.op(OpcodeKind::Sub, {as.zero(), as.one()}, {place});
          as.forEachIn(reached, [&](const CellRef item) {
            const CellRef after  = as.local();
            const CellRef before = as.local();
            const auto next      = as.label();
            as.op(OpcodeKind::Add, {place, as.one()}, {place});
            as.op(OpcodeKind::Lte, {from, place}, {after});
            as.op(OpcodeKind::Lte, {place, to}, {before});
            as.op(OpcodeKind::And, {after, before}, {after});
            as.branchUnless(after, next);
            as.append(out, item);
            as.placeLabel(next);
          });
          as.jump(done).placeLabel(whole);
          as.append(out, reached);
          as.placeLabel(done);
        });
  });
}

CellRef ShapeFrames::settle() {
  return made(settle_, "settle", [&](RoutineAssembler &as, ShapeWriter &write) {
    const CellRef cell  = as.argument();
    const CellRef shape = as.argument();
    const CellRef out   = as.result();
    const CellRef made  = write.handle(shape_.marker);
    const CellRef tail  = as.local();
    const CellRef plain = as.local();
    as.op(OpcodeKind::Not, {isView(as, write, cell)}, {plain});
    as.copyRef(made, tail);
    as.forEachFrom(
        write.neighbour(shape, shape_.rule), shape_.rule, as.one(),
        [&](const CellRef rule) {
          const CellRef copy = as.local();
          const auto other   = as.label();
          const auto linked  = as.label();
          as.branchUnless(as.present(write.neighbour(rule, shape_.fn)), other);
          as.copyRef(as.copyOf(rule), copy);
          write.refer(copy, shape_.dim, write.named(rule, shape_.dim))
              .link(copy, shape_.dir,
                    as.copyOf(write.neighbour(rule, shape_.dir)))
              .link(copy, shape_.bidir, write.boxed(as.falsity()))
              .kind(copy, shapeKindDim)
              .link(copy, shape_.neg, write.boxed(as.falsity()));
          const CellRef answer = as.local();
          const auto none      = as.label();
          as.copyRef(computed(as, write, rule, cell), answer);
          as.branchUnless(as.present(answer), none);
          write.requirePlain(answer,
                             "a computed dimension answers a number, a text or "
                             "a truth value where a shape is applied or tested",
                             {shape_.marker, path_.marker});
          write.link(copy, shape_.target, as.copyOf(answer));
          as.jump(linked).placeLabel(none);
          // No answer is no value: nothing matches it, and nothing is linked.
          write.link(copy, shape_.voided, copy);
          as.jump(linked).placeLabel(other);
          as.op(OpcodeKind::InvokeFrame, {copyRule(), rule}, {copy});
          // A shape of the neighbour's is settled for the neighbour. The cells
          // a view reaches are tested one by one (holds), each for itself.
          as.branchUnless(as.present(write.neighbour(rule, shape_.nested)),
                          linked);
          as.branchUnless(plain, linked);
          const CellRef inner = nestedOf(as, write, rule);
          as.branchUnless(computes(as, inner), linked);
          const CellRef oneWay = as.local();
          as.op(OpcodeKind::Not, {write.neighbour(rule, shape_.bidir)},
                {oneWay});
          demand(as, oneWay, "shape rule '", rule,
                 "' asks a shape with a computed dimension of the neighbours "
                 "both ways; ask it of each way");
          const CellRef beside = as.local();
          const CellRef whole  = as.local();
          const auto alone     = as.label();
          const auto nested    = as.label();
          as.op(OpcodeKind::Link,
                {cell, write.named(rule, shape_.dim),
                 write.neighbour(rule, shape_.dir)},
                {beside});
          as.branchUnless(as.present(beside), alone);
          as.op(OpcodeKind::InvokeFrame, {as.self(), beside, inner}, {whole});
          as.jump(nested).placeLabel(alone);
          // Whatever it asks, there is no neighbour to have it.
          as.copyRef(write.handle(shape_.marker), whole);
          as.placeLabel(nested);
          write.refer(copy, shape_.nested, whole);
          as.placeLabel(linked);
          write.link(tail, shape_.rule, copy);
          as.copyRef(copy, tail);
        });
    as.copyRef(made, out);
  });
}

CellRef ShapeFrames::holds() {
  return made(holds_, "holds", [&](RoutineAssembler &as, ShapeWriter &write) {
    const CellRef cell  = as.argument();
    const CellRef given = named(as);
    const CellRef out   = as.result();
    const CellRef shape = as.local();
    const CellRef truth = as.local();
    const auto settled  = as.label();
    const auto seen     = as.label();
    const auto fails    = as.label();
    const auto done     = as.label();
    // A shape nested in another is no handle, so whoever has one asks for it.
    as.copyRef(given, shape);
    as.branchUnless(computes(as, given), settled);
    as.op(OpcodeKind::InvokeFrame, {settle(), cell, given}, {shape});
    as.placeLabel(settled);
    as.branchUnless(isView(as, write, cell), seen);

    const CellRef first = write.neighbour(shape, shape_.rule);
    constexpr std::string_view whole =
        "a view says which links of its cell it shows, not which others the "
        "cell has, so it cannot be tested with *, !* or a shape with no rule";
    as.require(as.present(first), whole);
    as.forEachFrom(first, shape_.rule, as.one(), [&](const CellRef rule) {
      const CellRef kind = write.neighbour(rule, shape_.kind);
      const auto unless  = [&](const std::string_view named,
                              const std::string_view before,
                              const std::string_view after) {
        const CellRef other = as.local();
        as.op(OpcodeKind::Neq, {kind, as.constant(named)}, {other});
        demand(as, other, before, rule, after);
      };
      unless(shapeKindWildcard, "",
             std::string{" is no test of a view: "} + std::string{whole});
      unless(shapeKindDefault, "a default rule '",
             "' cannot be tested: a test only reads; a rule with a value "
             "(+d.x: v) compares");
      unless(viewKindPivot, "a pivot rule '",
             "' cannot be tested: it says how a view is stepped through");

      const CellRef dimension = write.named(rule, shape_.dim);
      const CellRef ways      = as.emptyList();
      const CellRef negated   = as.local();
      const CellRef found     = as.falsity();
      const auto oneWay       = as.label();
      const auto chosen       = as.label();
      as.op(OpcodeKind::Or, {write.neighbour(rule, shape_.neg), as.falsity()},
            {negated});
      const CellRef both = as.local();
      as.op(OpcodeKind::Or, {write.neighbour(rule, shape_.bidir), negated},
            {both});
      as.branchUnless(both, oneWay);
      as.append(ways, as.one()).append(ways, as.minusOne());
      as.jump(chosen).placeLabel(oneWay);
      as.append(ways, write.neighbour(rule, shape_.dir));
      as.placeLabel(chosen);
      as.forEachIn(ways, [&](const CellRef way) {
        const auto next      = as.label();
        const auto match     = as.label();
        const CellRef cells  = as.local();
        const CellRef walked = as.local();
        const CellRef linked = as.local();
        const CellRef held   = as.local();
        as.op(OpcodeKind::InvokeFrame,
              {step(), cell, dimension, way, as.truth(true)}, {cells});
        as.op(OpcodeKind::StreamBegin, {cells}, {walked});
        as.op(OpcodeKind::IteratorNext, {walked}, {linked, held});
        as.branchUnless(held, next);
        // A link that must be absent asks no more than whether it is there.
        const auto asked = as.label();
        as.branchUnless(negated, asked);
        as.jump(match).placeLabel(asked);
        const CellRef matter = as.local();
        as.op(OpcodeKind::Not,
              {as.present(write.neighbour(rule, shape_.voided))}, {matter});
        as.branchUnless(matter, next);
        const CellRef value = as.local();
        const CellRef equal = as.local();
        const auto compared = [&](const CellRef with) {
          as.op(OpcodeKind::InvokeFrame, {source(), linked}, {value});
          as.op(
              OpcodeKind::VqlCompare,
              {as.constant(static_cast<std::int64_t>(VqlComparisonKind::Equal)),
               with, value},
              {equal});
          as.branchUnless(equal, next);
          as.jump(match);
        };
        const auto notValue = as.label();
        const auto notPath  = as.label();
        as.branchUnless(as.present(write.neighbour(rule, shape_.target)),
                        notValue);
        compared(write.neighbour(rule, shape_.target));
        as.placeLabel(notValue);
        as.branchUnless(as.present(write.neighbour(rule, shape_.via)), notPath);
        {
          const CellRef there  = as.local();
          const CellRef ended  = as.local();
          const CellRef more   = as.local();
          const CellRef single = as.local();
          const CellRef led    = as.local();
          as.op(OpcodeKind::InvokeFrame,
                {walk(), cell, write.neighbour(rule, shape_.via)}, {cells});
          as.op(OpcodeKind::StreamBegin, {cells}, {there});
          as.op(OpcodeKind::IteratorNext, {there}, {led, ended});
          as.branchUnless(ended, next);
          as.op(OpcodeKind::IteratorNext, {there}, {as.local(), more});
          as.op(OpcodeKind::Not, {more}, {single});
          demand(as, single, "the path of shape rule '", rule,
                 "' reaches several cells; a test needs exactly one");
          const CellRef end = as.local();
          as.op(OpcodeKind::InvokeFrame, {source(), led}, {end});
          compared(end);
        }
        as.placeLabel(notPath);
        as.branchUnless(as.present(write.neighbour(rule, shape_.nested)),
                        match);
        as.op(OpcodeKind::InvokeFrame,
              {as.self(), linked, nestedOf(as, write, rule)}, {equal});
        as.branchUnless(equal, next);
        as.placeLabel(match);
        as.op(OpcodeKind::Eq, {as.zero(), as.zero()}, {found});
        as.placeLabel(next);
      });
      // A rule holds when a link that matches is found, a negated one when
      // none is.
      const CellRef holds = as.local();
      as.op(OpcodeKind::Neq, {found, negated}, {holds});
      as.branchUnless(holds, fails);
    });
    as.op(OpcodeKind::BoxScalar, {as.truth()}, {out});
    as.jump(done).placeLabel(fails);
    as.op(OpcodeKind::BoxScalar, {as.falsity()}, {out});
    as.jump(done).placeLabel(seen);
    as.op(OpcodeKind::ShapeHolds, {cell, shape}, {truth});
    as.op(OpcodeKind::BoxScalar, {truth}, {out});
    as.placeLabel(done);
  });
}

} // namespace zigzag::vortex
