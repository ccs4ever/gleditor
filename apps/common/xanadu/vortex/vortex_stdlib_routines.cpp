/**
 * @file vortex_stdlib_routines.cpp
 * @brief The library routines that are Vortex code: sys:array,
 *        std:functional, std:list, std:term, std:nav and std:zigzag, and
 *        std:goal's bang and its loops.
 *
 * Each is a frame (routine_assembler.hpp), so a program in any language calls
 * it while it runs, by a linked call or by applying it. An argument and an
 * answer is a cell: a rank is named by its first cell, an empty rank by no
 * cell, and a number is the value of the cell that holds it. A dimension left
 * out is d.step.
 */
#include <string_view>

#include "common/xanadu/vortex/routine_assembler.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"

namespace zigzag::vortex {

namespace {

// Stops the run unless the count @p count is zero or more, and answers the
// register that says so.
void requireCount(RoutineAssembler &as, const CellRef count) {
  const CellRef valid = as.local();
  as.op(OpcodeKind::Gte, {count, as.zero()}, {valid});
  as.require(valid, "the count is negative");
}

// Clears a counter to zero as a plain integer.
CellRef counter(RoutineAssembler &as) {
  const CellRef count = as.local();
  as.op(OpcodeKind::Add, {as.zero(), as.zero()}, {count});
  return count;
}

void increment(RoutineAssembler &as, const CellRef count) {
  as.op(OpcodeKind::Add, {count, as.one()}, {count});
}

// What the compare rule @p rule says of @p a and @p b: a register true when
// a's place is before b's (@p holds Lt), after it (Gt) or the same (Eq).
CellRef ordered(RoutineAssembler &as, const CellRef rule, const CellRef a,
                const OpcodeKind holds, const CellRef b) {
  const CellRef order = as.apply(rule, {a, b});
  as.require(as.present(order), "the compare rule gave no answer");
  const CellRef told = as.local();
  as.op(OpcodeKind::IsNumber, {order}, {told});
  as.require(told, "a compare rule answers a number: below zero, zero or "
                   "above zero");
  const CellRef answer = as.local();
  as.op(holds, {order, as.zero()}, {answer});
  return answer;
}

} // namespace

void VortexStdLib::buildArrayModule(abi::ModuleInstaller &mod) {
  const CellRef step = core_.dims().step;

  // iota: n, [dim] -> the rank 1..n
  {
    RoutineAssembler as(core_, vm_, "sys:array iota");
    const CellRef n     = as.argument();
    const CellRef dim   = as.optionalArgument(step);
    const CellRef out   = as.result();
    const CellRef i     = counter(as);
    const CellRef more  = as.local();
    const CellRef fresh = as.local();
    requireCount(as, n);
    RoutineAssembler::Rank made(as, dim);
    const auto again = as.label();
    const auto done  = as.label();
    as.placeLabel(again);
    as.op(OpcodeKind::Lt, {i, n}, {more});
    as.branchUnless(more, done);
    increment(as, i);
    as.op(OpcodeKind::BoxScalar, {i}, {fresh});
    made.append(fresh);
    as.jump(again).placeLabel(done);
    made.headInto(out);
    exportFrame(mod, "iota", as.finish());
  }

  // shape: origin, [dim...] -> the extent along each dimension, a rank on
  // d.step; along d.step alone when none is given
  {
    RoutineAssembler as(core_, vm_, "sys:array shape");
    const CellRef origin = as.argument();
    const CellRef dims   = as.restArguments();
    const CellRef out    = as.result();
    const CellRef named  = as.local();
    const CellRef extent = as.local();
    RoutineAssembler::Rank made(as, step);
    const auto measure = [&](const CellRef dim) {
      as.op(OpcodeKind::Add, {as.zero(), as.zero()}, {extent});
      as.forEachFrom(origin, dim, as.one(),
                     [&](CellRef) { increment(as, extent); });
      const CellRef fresh = as.local();
      as.op(OpcodeKind::BoxScalar, {extent}, {fresh});
      made.append(fresh);
    };
    as.op(OpcodeKind::Add, {as.zero(), as.zero()}, {named});
    as.forEachIn(dims, [&](const CellRef dim) {
      increment(as, named);
      measure(dim);
    });
    const auto some  = as.label();
    const CellRef no = as.local();
    as.op(OpcodeKind::Not, {named}, {no});
    as.branchUnless(no, some);
    measure(step);
    as.placeLabel(some);
    made.headInto(out);
    exportFrame(mod, "shape", as.finish());
  }

  // take: origin, dim, count -> a copy of the first count cells
  {
    RoutineAssembler as(core_, vm_, "sys:array take");
    const CellRef origin = as.argument();
    const CellRef dim    = as.argument();
    const CellRef count  = as.argument();
    const CellRef out    = as.result();
    const CellRef i      = counter(as);
    const CellRef more   = as.local();
    requireCount(as, count);
    RoutineAssembler::Rank made(as, dim);
    const auto done = as.label();
    as.forEachFrom(origin, dim, as.one(), [&](const CellRef item) {
      as.op(OpcodeKind::Lt, {i, count}, {more});
      as.branchUnless(more, done);
      increment(as, i);
      made.append(as.copyOf(item));
    });
    as.placeLabel(done);
    made.headInto(out);
    exportFrame(mod, "take", as.finish());
  }

  // drop: origin, dim, count -> the cell count steps on, on the same rank
  {
    RoutineAssembler as(core_, vm_, "sys:array drop");
    const CellRef origin = as.argument();
    const CellRef dim    = as.argument();
    const CellRef count  = as.argument();
    const CellRef out    = as.result();
    const CellRef i      = counter(as);
    const CellRef more   = as.local();
    requireCount(as, count);
    const auto done = as.label();
    as.forEachFrom(origin, dim, as.one(), [&](const CellRef item) {
      const auto next = as.label();
      const auto here = as.label();
      as.op(OpcodeKind::Lt, {i, count}, {more});
      as.branchUnless(more, here);
      increment(as, i);
      as.jump(next).placeLabel(here).copyRef(item, out).jump(done);
      as.placeLabel(next);
    });
    as.placeLabel(done);
    exportFrame(mod, "drop", as.finish());
  }

  // reverse: origin, [dim] -> a copy of the rank, last cell first
  {
    RoutineAssembler as(core_, vm_, "sys:array reverse");
    const CellRef origin = as.argument();
    const CellRef dim    = as.optionalArgument(step);
    const CellRef out    = as.result();
    const CellRef cells  = as.local();
    as.op(OpcodeKind::StreamClear, {}, {cells});
    as.forEachFrom(origin, dim, as.one(), [&](const CellRef item) {
      as.op(OpcodeKind::StreamAppend, {item}, {cells});
    });
    RoutineAssembler::Rank made(as, dim);
    as.forEachIn(
        cells, [&](const CellRef item) { made.append(as.copyOf(item)); },
        /*reversed=*/true);
    made.headInto(out);
    exportFrame(mod, "reverse", as.finish());
  }

  // tally: origin, [dim] -> how many cells the rank has from origin on
  {
    RoutineAssembler as(core_, vm_, "sys:array tally");
    const CellRef origin = as.argument();
    const CellRef dim    = as.optionalArgument(step);
    const CellRef out    = as.result();
    const CellRef count  = counter(as);
    as.forEachFrom(origin, dim, as.one(),
                   [&](CellRef) { increment(as, count); });
    as.op(OpcodeKind::BoxScalar, {count}, {out});
    exportFrame(mod, "tally", as.finish());
  }
}

void VortexStdLib::buildFunctionalModule(abi::ModuleInstaller &mod) {
  // map: head, inDim, outDim, fn -> a rank on outDim of fn's answers
  {
    RoutineAssembler as(core_, vm_, "std:functional map");
    const CellRef head   = as.argument();
    const CellRef inDim  = as.argument();
    const CellRef outDim = as.argument();
    const CellRef fn     = as.argument();
    const CellRef out    = as.result();
    RoutineAssembler::Rank made(as, outDim);
    as.forEachFrom(head, inDim, as.one(), [&](const CellRef item) {
      const CellRef answer = as.apply(fn, {item});
      as.require(as.present(answer), "the function gave no answer");
      made.append(as.copyOf(answer));
    });
    made.headInto(out);
    exportFrame(mod, "map", as.finish());
  }

  // filter: head, inDim, outDim, pred -> a rank on outDim of copies of the
  // cells pred answers true for
  {
    RoutineAssembler as(core_, vm_, "std:functional filter");
    const CellRef head   = as.argument();
    const CellRef inDim  = as.argument();
    const CellRef outDim = as.argument();
    const CellRef pred   = as.argument();
    const CellRef out    = as.result();
    RoutineAssembler::Rank made(as, outDim);
    as.forEachFrom(head, inDim, as.one(), [&](const CellRef item) {
      const auto skip      = as.label();
      const CellRef answer = as.apply(pred, {item});
      as.branchUnless(as.present(answer), skip);
      as.branchUnless(answer, skip);
      made.append(as.copyOf(item));
      as.placeLabel(skip);
    });
    made.headInto(out);
    exportFrame(mod, "filter", as.finish());
  }

  // fold: head, inDim, initial, fn -> fn(... fn(fn(initial, a), b) ...)
  {
    RoutineAssembler as(core_, vm_, "std:functional fold");
    const CellRef head    = as.argument();
    const CellRef inDim   = as.argument();
    const CellRef initial = as.argument();
    const CellRef fn      = as.argument();
    const CellRef out     = as.result();
    as.copyRef(initial, out);
    as.forEachFrom(head, inDim, as.one(), [&](const CellRef item) {
      const CellRef answer = as.apply(fn, {out, item});
      as.require(as.present(answer), "the function gave no answer");
      as.copyRef(answer, out);
    });
    exportFrame(mod, "fold", as.finish());
  }

  // zip: headA, headB, dimA, dimB, outDim -> a rank on outDim of pair cells,
  // each with its A cell negward on dimA and its B cell posward on dimB
  {
    RoutineAssembler as(core_, vm_, "std:functional zip");
    const CellRef headA  = as.argument();
    const CellRef headB  = as.argument();
    const CellRef dimA   = as.argument();
    const CellRef dimB   = as.argument();
    const CellRef outDim = as.argument();
    const CellRef out    = as.result();
    // Both ranks are read whole before any pair is linked: a pair linked onto
    // dimA would otherwise stand on the rank still being walked.
    const CellRef cellsA = as.local();
    const CellRef cellsB = as.local();
    as.op(OpcodeKind::StreamClear, {}, {cellsA});
    as.op(OpcodeKind::StreamClear, {}, {cellsB});
    as.forEachFrom(headA, dimA, as.one(), [&](const CellRef item) {
      as.op(OpcodeKind::StreamAppend, {item}, {cellsA});
    });
    as.forEachFrom(headB, dimB, as.one(), [&](const CellRef item) {
      as.op(OpcodeKind::StreamAppend, {item}, {cellsB});
    });
    const CellRef others = as.local();
    const CellRef b      = as.local();
    const CellRef more   = as.local();
    const CellRef blank  = as.constant(std::string_view{});
    const auto done      = as.label();
    RoutineAssembler::Rank made(as, outDim);
    as.op(OpcodeKind::StreamBegin, {cellsB}, {others});
    as.forEachIn(cellsA, [&](const CellRef a) {
      const CellRef pair = as.local();
      as.op(OpcodeKind::IteratorNext, {others}, {b, more});
      as.branchUnless(more, done);
      as.op(OpcodeKind::BoxScalar, {blank}, {pair});
      as.op(OpcodeKind::Link, {pair, dimA, as.minusOne(), a});
      as.op(OpcodeKind::Link, {pair, dimB, as.one(), b});
      made.append(pair);
    });
    as.placeLabel(done);
    made.headInto(out);
    exportFrame(mod, "zip", as.finish());
  }
}

// Lists as the languages pass them between modules: a stream of values, not a
// rank of cells, so an answer of one is an argument of the next in any
// language. Every routine takes a fixed number of arguments.
void VortexStdLib::buildListModule(abi::ModuleInstaller &mod) {
  const auto routine = [&](const std::string_view name, const auto &body) {
    RoutineAssembler as(core_, vm_, "std:list " + std::string{name});
    body(as);
    exportFrame(mod, name, as.finish());
  };
  // range: n -> 1..n
  routine("range", [](RoutineAssembler &as) {
    const CellRef n     = as.argument();
    const CellRef out   = as.listResult();
    const CellRef i     = counter(as);
    const CellRef more  = as.local();
    const CellRef fresh = as.local();
    const auto again    = as.label();
    const auto done     = as.label();
    requireCount(as, n);
    as.placeLabel(again);
    as.op(OpcodeKind::Lt, {i, n}, {more});
    as.branchUnless(more, done);
    increment(as, i);
    as.op(OpcodeKind::BoxScalar, {i}, {fresh});
    as.append(out, fresh).jump(again).placeLabel(done);
  });
  // length: list -> how many values it has
  routine("length", [](RoutineAssembler &as) {
    const CellRef list  = as.listArgument();
    const CellRef out   = as.result();
    const CellRef count = counter(as);
    as.forEachIn(list, [&](CellRef) { increment(as, count); });
    as.op(OpcodeKind::BoxScalar, {count}, {out});
  });
  // reverse: list -> its values, last first
  routine("reverse", [](RoutineAssembler &as) {
    const CellRef list = as.listArgument();
    const CellRef out  = as.listResult();
    as.forEachIn(
        list, [&](const CellRef item) { as.append(out, item); },
        /*reversed=*/true);
  });
  // take and drop: count, list -> its first count values, or the rest
  const auto cut = [&](const std::string_view name, const bool taking) {
    routine(name, [taking](RoutineAssembler &as) {
      const CellRef count  = as.argument();
      const CellRef list   = as.listArgument();
      const CellRef out    = as.listResult();
      const CellRef i      = counter(as);
      const CellRef inside = as.local();
      const auto done      = as.label();
      requireCount(as, count);
      as.forEachIn(list, [&](const CellRef item) {
        as.op(OpcodeKind::Lt, {i, count}, {inside});
        if (taking) {
          as.branchUnless(inside, done);
          increment(as, i);
          as.append(out, item);
        } else {
          const auto keep = as.label();
          const auto next = as.label();
          as.branchUnless(inside, keep);
          increment(as, i);
          as.jump(next).placeLabel(keep).append(out, item).placeLabel(next);
        }
      });
      as.placeLabel(done);
    });
  };
  cut("take", true);
  cut("drop", false);
  // nth: n, list -> its value at place n, counted from 0; none past the end
  routine("nth", [](RoutineAssembler &as) {
    const CellRef n    = as.argument();
    const CellRef list = as.listArgument();
    const CellRef out  = as.result();
    const CellRef i    = counter(as);
    const CellRef here = as.local();
    const auto done    = as.label();
    as.forEachIn(list, [&](const CellRef item) {
      const auto next = as.label();
      as.op(OpcodeKind::Eq, {i, n}, {here});
      as.branchUnless(here, next);
      as.copyRef(item, out).jump(done).placeLabel(next);
      increment(as, i);
    });
    as.placeLabel(done);
  });
  // map: fn, list -> fn's answer for each value
  routine("map", [](RoutineAssembler &as) {
    const CellRef fn   = as.argument();
    const CellRef list = as.listArgument();
    const CellRef out  = as.listResult();
    as.forEachIn(list, [&](const CellRef item) {
      const CellRef answer = as.apply(fn, {item});
      as.require(as.present(answer), "the function gave no answer");
      as.append(out, answer);
    });
  });
  // filter: pred, list -> the values pred answers true for
  routine("filter", [](RoutineAssembler &as) {
    const CellRef pred = as.argument();
    const CellRef list = as.listArgument();
    const CellRef out  = as.listResult();
    as.forEachIn(list, [&](const CellRef item) {
      const auto skip      = as.label();
      const CellRef answer = as.apply(pred, {item});
      as.branchUnless(as.present(answer), skip);
      as.branchUnless(answer, skip);
      as.append(out, item).placeLabel(skip);
    });
  });
  // fold: fn, initial, list -> fn(... fn(fn(initial, a), b) ...)
  routine("fold", [](RoutineAssembler &as) {
    const CellRef fn      = as.argument();
    const CellRef initial = as.argument();
    const CellRef list    = as.listArgument();
    const CellRef out     = as.result();
    as.copyRef(initial, out);
    as.forEachIn(list, [&](const CellRef item) {
      const CellRef answer = as.apply(fn, {out, item});
      as.require(as.present(answer), "the function gave no answer");
      as.copyRef(answer, out);
    });
  });
}

// The list routines that put values in order. The order is the caller's
// compare rule, a function of two values that answers a number below zero,
// zero or above zero, so a language with an order of its own passes its rule
// (std:logic compare, std:vql compare) and the VM holds none of them.
void VortexStdLib::buildOrderRoutines(abi::ModuleInstaller &mod) {
  const auto routine = [&](const std::string_view name, const auto &body) {
    RoutineAssembler as(core_, vm_, "std:list " + std::string{name});
    body(as);
    exportFrame(mod, name, as.finish());
  };
  // sort: rule, list -> its values in the rule's order; values the rule calls
  // equal keep the order they came in
  routine("sort", [](RoutineAssembler &as) {
    const CellRef rule  = as.argument();
    const CellRef list  = as.listArgument();
    const CellRef out   = as.listResult();
    const CellRef count = counter(as);
    const CellRef test  = as.local();
    const auto done     = as.label();
    const auto split    = as.label();
    as.forEachIn(list, [&](CellRef) { increment(as, count); });
    as.op(OpcodeKind::Lte, {count, as.one()}, {test});
    as.branchUnless(test, split);
    as.forEachIn(list, [&](const CellRef item) { as.append(out, item); });
    as.jump(done).placeLabel(split);

    const CellRef half  = as.local();
    const CellRef odd   = as.local();
    const CellRef front = as.emptyList();
    const CellRef back  = as.emptyList();
    const CellRef i     = counter(as);
    as.op(OpcodeKind::DivMod, {count, as.constant(std::int64_t{2})},
          {half, odd});
    as.forEachIn(list, [&](const CellRef item) {
      const auto toBack = as.label();
      const auto next   = as.label();
      as.op(OpcodeKind::Lt, {i, half}, {test});
      increment(as, i);
      as.branchUnless(test, toBack);
      as.append(front, item).jump(next);
      as.placeLabel(toBack).append(back, item).placeLabel(next);
    });
    const CellRef left  = as.emptyList();
    const CellRef right = as.emptyList();
    as.op(OpcodeKind::InvokeFrame, {as.self(), rule, front}, {left});
    as.op(OpcodeKind::InvokeFrame, {as.self(), rule, back}, {right});

    // The merge: one of the right-hand half goes first only when the rule
    // puts it strictly before, which keeps equals in order.
    const CellRef leftAt  = as.local();
    const CellRef rightAt = as.local();
    const CellRef x       = as.local();
    const CellRef y       = as.local();
    const CellRef hasX    = as.local();
    const CellRef hasY    = as.local();
    const auto merge      = as.label();
    const auto takeLeft   = as.label();
    const auto restRight  = as.label();
    const auto restLeft   = as.label();
    as.op(OpcodeKind::StreamBegin, {left}, {leftAt});
    as.op(OpcodeKind::StreamBegin, {right}, {rightAt});
    as.op(OpcodeKind::IteratorNext, {leftAt}, {x, hasX});
    as.op(OpcodeKind::IteratorNext, {rightAt}, {y, hasY});
    as.placeLabel(merge);
    as.branchUnless(hasX, restRight).branchUnless(hasY, restLeft);
    as.branchUnless(ordered(as, rule, y, OpcodeKind::Lt, x), takeLeft);
    as.append(out, y);
    as.op(OpcodeKind::IteratorNext, {rightAt}, {y, hasY});
    as.jump(merge).placeLabel(takeLeft).append(out, x);
    as.op(OpcodeKind::IteratorNext, {leftAt}, {x, hasX});
    as.jump(merge);
    as.placeLabel(restLeft).branchUnless(hasX, done).append(out, x);
    as.op(OpcodeKind::IteratorNext, {leftAt}, {x, hasX});
    as.jump(restLeft);
    as.placeLabel(restRight).branchUnless(hasY, done).append(out, y);
    as.op(OpcodeKind::IteratorNext, {rightAt}, {y, hasY});
    as.jump(restRight).placeLabel(done);
  });
  // unique: rule, list -> its values without one the rule calls equal to the
  // value kept before it; after sort, each value once
  routine("unique", [](RoutineAssembler &as) {
    const CellRef rule = as.argument();
    const CellRef list = as.listArgument();
    const CellRef out  = as.listResult();
    const CellRef last = as.local();
    as.op(OpcodeKind::ClearCellRefs, {}, {last});
    as.forEachIn(list, [&](const CellRef item) {
      const auto keep = as.label();
      const auto next = as.label();
      as.branchUnless(as.present(last), keep);
      as.branchUnless(ordered(as, rule, last, OpcodeKind::Eq, item), keep);
      as.jump(next).placeLabel(keep).append(out, item).copyRef(item, last);
      as.placeLabel(next);
    });
  });
  // max and min: rule, list -> its last or first value in the rule's order,
  // the earliest of equals; none of an empty list
  const auto extreme = [&](const std::string_view name,
                           const OpcodeKind better) {
    routine(name, [better](RoutineAssembler &as) {
      const CellRef rule = as.argument();
      const CellRef list = as.listArgument();
      const CellRef out  = as.result();
      as.op(OpcodeKind::ClearCellRefs, {}, {out});
      as.forEachIn(list, [&](const CellRef item) {
        const auto take = as.label();
        const auto next = as.label();
        as.branchUnless(as.present(out), take);
        as.branchUnless(ordered(as, rule, item, better, out), next);
        as.placeLabel(take).copyRef(item, out).placeLabel(next);
      });
    });
  };
  extreme("max", OpcodeKind::Gt);
  extreme("min", OpcodeKind::Lt);
}

namespace {

// Answers -1 or 1 and leaves by @p done when @p a and @p b differ in the
// machine's own order (two numbers, or two texts); goes on when they do not.
void answerDifference(RoutineAssembler &as, const CellRef a, const CellRef b,
                      const CellRef out, const RoutineAssembler::Label done) {
  const CellRef test  = as.local();
  const auto notBelow = as.label();
  const auto same     = as.label();
  as.op(OpcodeKind::Lt, {a, b}, {test});
  as.branchUnless(test, notBelow);
  as.op(OpcodeKind::BoxScalar, {as.minusOne()}, {out});
  as.jump(done).placeLabel(notBelow);
  as.op(OpcodeKind::Gt, {a, b}, {test});
  as.branchUnless(test, same);
  as.op(OpcodeKind::BoxScalar, {as.one()}, {out});
  as.jump(done).placeLabel(same);
}

} // namespace

// Prolog's compare rule, the standard order of terms: a variable before a
// number before a text before a compound; variables by age, numbers by value
// and a float before the integer it equals, texts by their characters,
// compounds by arity, then name, then arguments from the left.
void VortexStdLib::buildTermOrder(abi::ModuleInstaller &mod) {
  const CellRef compare = termOrder();
  exportFrame(mod, "compare", compare);
  buildKeyOrder(mod, compare);
}

CellRef VortexStdLib::termOrder() {
  RoutineAssembler as(core_, vm_, "std:logic compare");
  const CellRef grab  = core_.dims().grab;
  const CellRef step  = core_.dims().step;
  const CellRef left  = as.argument();
  const CellRef right = as.argument();
  const CellRef out   = as.result();
  const CellRef x     = as.local();
  const CellRef y     = as.local();
  const CellRef a     = as.local();
  const CellRef b     = as.local();
  const CellRef test  = as.local();
  const CellRef argsA = as.local();
  const CellRef argsB = as.local();
  const CellRef numA  = as.local();
  const CellRef numB  = as.local();
  const CellRef varA  = as.local();
  const CellRef varB  = as.local();
  const auto again    = as.label();
  const auto differ   = as.label();
  const auto done     = as.label();
  as.copyRef(left, x).copyRef(right, y).placeLabel(again);
  as.op(OpcodeKind::Deref, {x}, {a});
  as.op(OpcodeKind::Deref, {y}, {b});
  as.op(OpcodeKind::SameCell, {a, b}, {test});
  as.branchUnless(test, differ);
  as.op(OpcodeKind::BoxScalar, {as.zero()}, {out});
  as.jump(done).placeLabel(differ);

  // 0 a variable, 1 a number, 2 a text, 3 a compound.
  const auto classify = [&](const CellRef term, const CellRef isVar,
                            const CellRef isNumber, const CellRef args) {
    const CellRef kind = as.local();
    const auto number  = as.label();
    const auto other   = as.label();
    const auto known   = as.label();
    as.op(OpcodeKind::Add, {as.zero(), as.zero()}, {kind});
    as.op(OpcodeKind::ClearCellRefs, {}, {args});
    as.op(OpcodeKind::Lt, {as.zero(), as.zero()}, {isNumber});
    as.op(OpcodeKind::IsVar, {term}, {isVar});
    as.branchUnless(isVar, number).jump(known).placeLabel(number);
    increment(as, kind);
    as.op(OpcodeKind::IsNumber, {term}, {isNumber});
    as.branchUnless(isNumber, other).jump(known).placeLabel(other);
    increment(as, kind);
    as.op(OpcodeKind::Link, {term, grab, as.one()}, {args});
    as.branchUnless(as.present(args), known);
    increment(as, kind);
    as.placeLabel(known);
    return kind;
  };
  const CellRef kindA = classify(a, varA, numA, argsA);
  const CellRef kindB = classify(b, varB, numB, argsB);
  answerDifference(as, kindA, kindB, out, done);

  const auto notVars = as.label();
  as.branchUnless(varA, notVars);
  {
    const CellRef ageA = as.local();
    const CellRef ageB = as.local();
    as.op(OpcodeKind::IntOfCell, {a}, {ageA});
    as.op(OpcodeKind::IntOfCell, {b}, {ageB});
    answerDifference(as, ageA, ageB, out, done);
  }
  as.placeLabel(notVars);
  const auto notNumbers = as.label();
  const auto equal      = as.label();
  as.branchUnless(numA, notNumbers);
  {
    answerDifference(as, a, b, out, done);
    // Of one value: 1.0 before 1. Eq tells a float from an integer.
    const auto isInteger = [&](const CellRef number) {
      const CellRef asFloat = as.local();
      const CellRef integer = as.local();
      as.op(OpcodeKind::Add, {number, as.constant(0.0)}, {asFloat});
      as.op(OpcodeKind::Neq, {number, asFloat}, {integer});
      const CellRef flag = counter(as);
      const auto counted = as.label();
      as.branchUnless(integer, counted);
      increment(as, flag);
      as.placeLabel(counted);
      return flag;
    };
    const CellRef intA = isInteger(a);
    const CellRef intB = isInteger(b);
    answerDifference(as, intA, intB, out, done);
    as.jump(equal);
  }
  as.placeLabel(notNumbers);
  const CellRef textA  = as.local();
  const CellRef textB  = as.local();
  const auto compounds = as.label();
  const auto byText    = [&] {
    as.op(OpcodeKind::ScalarToText, {a}, {textA});
    as.op(OpcodeKind::ScalarToText, {b}, {textB});
    answerDifference(as, textA, textB, out, done);
  };
  as.op(OpcodeKind::SameCell, {argsA, argsA}, {test});
  const auto texts = as.label();
  as.branchUnless(test, texts).jump(compounds).placeLabel(texts);
  byText();
  as.placeLabel(equal);
  as.op(OpcodeKind::BoxScalar, {as.zero()}, {out});
  as.jump(done);

  as.placeLabel(compounds);
  const auto arityOf = [&](const CellRef args) {
    const CellRef count = counter(as);
    as.forEachFrom(args, step, as.one(),
                   [&](CellRef) { increment(as, count); });
    return count;
  };
  const CellRef arityA = arityOf(argsA);
  const CellRef arityB = arityOf(argsB);
  answerDifference(as, arityA, arityB, out, done);
  byText();
  // Every argument but the last by a call, and the last in this activation,
  // so a list is as long as it likes.
  const CellRef nextA = as.local();
  const CellRef nextB = as.local();
  const CellRef order = as.local();
  const auto each     = as.label();
  const auto last     = as.label();
  const auto go       = as.label();
  as.placeLabel(each);
  as.op(OpcodeKind::Link, {argsA, step, as.one()}, {nextA});
  as.op(OpcodeKind::Link, {argsB, step, as.one()}, {nextB});
  as.branchUnless(as.present(nextA), last);
  as.op(OpcodeKind::InvokeFrame, {as.self(), argsA, argsB}, {order});
  as.op(OpcodeKind::Neq, {order, as.zero()}, {test});
  as.branchUnless(test, go);
  as.copyRef(order, out).jump(done).placeLabel(go);
  as.copyRef(nextA, argsA).copyRef(nextB, argsB).jump(each);
  as.placeLabel(last);
  as.copyRef(argsA, x).copyRef(argsB, y).jump(again);
  as.placeLabel(done);
  return as.finish();
}

// Terms for every language: a constructor, a tuple and a list as another
// language passes one is a logic term, which these make and take apart. A
// term's arguments and a list's values cross as a stream, so a list made here
// is the argument of any std:list routine and the other way round.
void VortexStdLib::buildTermModule(abi::ModuleInstaller &mod) {
  const CellRef grab = core_.dims().grab;
  const CellRef step = core_.dims().step;
  const auto routine = [&](const std::string_view name, const auto &body) {
    RoutineAssembler as(core_, vm_, "std:term " + std::string{name});
    body(as);
    exportFrame(mod, name, as.finish());
  };
  // The cell @p term stands for, and its first argument.
  const auto opened = [&](RoutineAssembler &as, const CellRef term) {
    struct Opened {
      CellRef cell;
      CellRef first;
    };
    const Opened out{.cell = as.local(), .first = as.local()};
    as.op(OpcodeKind::Deref, {term}, {out.cell});
    as.op(OpcodeKind::Link, {out.cell, grab, as.one()}, {out.first});
    return out;
  };
  // make: name, list -> the term of that name over the list's values
  routine("make", [](RoutineAssembler &as) {
    const CellRef name = as.argument();
    const CellRef list = as.listArgument();
    const CellRef out  = as.result();
    const CellRef text = as.local();
    as.op(OpcodeKind::ScalarToText, {name}, {text});
    as.op(OpcodeKind::MakeTerm, {text, list}, {out});
  });
  // name: term -> its name; of a value that is no term, the value's text
  routine("name", [&](RoutineAssembler &as) {
    const CellRef term = as.argument();
    const CellRef out  = as.result();
    const CellRef cell = as.local();
    const CellRef open = as.local();
    const CellRef test = as.local();
    as.op(OpcodeKind::Deref, {term}, {cell});
    as.op(OpcodeKind::IsVar, {cell}, {open});
    as.op(OpcodeKind::Not, {open}, {test});
    as.require(test, "instantiation error: an unbound variable has no name");
    as.op(OpcodeKind::ScalarToText, {cell}, {out});
  });
  // arity: term -> how many arguments it has
  routine("arity", [&](RoutineAssembler &as) {
    const CellRef term  = as.argument();
    const CellRef out   = as.result();
    const CellRef count = counter(as);
    as.forEachFrom(opened(as, term).first, step, as.one(),
                   [&](CellRef) { increment(as, count); });
    as.op(OpcodeKind::BoxScalar, {count}, {out});
  });
  // arg: n, term -> its argument at place n, counted from 0; none past the end
  routine("arg", [&](RoutineAssembler &as) {
    const CellRef n    = as.argument();
    const CellRef term = as.argument();
    const CellRef out  = as.result();
    const CellRef i    = counter(as);
    const CellRef here = as.local();
    const auto done    = as.label();
    as.forEachFrom(opened(as, term).first, step, as.one(),
                   [&](const CellRef item) {
                     const auto next = as.label();
                     as.op(OpcodeKind::Eq, {i, n}, {here});
                     as.branchUnless(here, next);
                     as.op(OpcodeKind::Deref, {item}, {out});
                     as.jump(done).placeLabel(next);
                     increment(as, i);
                   });
    as.placeLabel(done);
  });
  // args: term -> its arguments, none for a variable, number or text
  routine("args", [&](RoutineAssembler &as) {
    const CellRef term = as.argument();
    const CellRef out  = as.listResult();
    as.forEachFrom(opened(as, term).first, step, as.one(),
                   [&](const CellRef item) { as.append(out, item); });
  });
  // items: a list term -> its values; a list with an open end or a
  // term that is none stops the run
  routine("items", [&](RoutineAssembler &as) {
    const CellRef list  = as.argument();
    const CellRef out   = as.listResult();
    const CellRef at    = as.local();
    const CellRef cell  = as.local();
    const CellRef head  = as.local();
    const CellRef test  = as.local();
    const auto again    = as.label();
    const auto closed   = as.label();
    const auto terminal = as.label();
    const auto done     = as.label();
    as.copyRef(list, at).placeLabel(again);
    as.op(OpcodeKind::Deref, {at}, {cell});
    as.op(OpcodeKind::IsVar, {cell}, {test});
    as.branchUnless(test, closed);
    as.require(as.falsity(), "instantiation error: the list has an open end");
    as.placeLabel(closed);
    as.op(OpcodeKind::Link, {cell, grab, as.one()}, {head});
    const CellRef pair = as.present(head);
    as.branchUnless(pair, terminal);
    as.op(OpcodeKind::Eq, {cell, as.constant(".")}, {test});
    as.require(test, "type error: a list is needed");
    as.append(out, head);
    as.op(OpcodeKind::Link, {head, step, as.one()}, {at});
    as.jump(again).placeLabel(terminal);
    const CellRef structural = as.structuralNil(cell, core_.dims().role);
    as.require(structural, "type error: a list is needed");
    as.placeLabel(done);
  });
  // list: list -> the one list term of its values
  routine("list", [](RoutineAssembler &as) {
    const CellRef list = as.listArgument();
    const CellRef out  = as.result();
    const CellRef made = as.local();
    // The empty tail is structural nil, not a text cell: a user string "[]"
    // must stay an ordinary element.
    as.op(OpcodeKind::MakeTerm, {as.constant("[]")}, {out});
    as.forEachIn(
        list,
        [&](const CellRef item) {
          as.op(OpcodeKind::MakeTerm, {as.constant("."), item, out}, {made});
          as.copyRef(made, out);
        },
        /*reversed=*/true);
  });
}

// The compare rules Prolog's keysort passes std:list's sort.
void VortexStdLib::buildKeyOrder(abi::ModuleInstaller &mod,
                                 const CellRef compare) {
  const CellRef grab = core_.dims().grab;
  const auto routine = [&](const std::string_view name, const auto &body) {
    RoutineAssembler as(core_, vm_, "std:logic " + std::string{name});
    body(as);
    exportFrame(mod, name, as.finish());
  };
  // compare_keys and compare_keys_down: the standard order of the keys of two
  // Key-Value pairs, and its reverse
  const auto byKey = [&](const std::string_view name, const bool down) {
    routine(name, [&, down](RoutineAssembler &as) {
      const CellRef x    = as.argument();
      const CellRef y    = as.argument();
      const CellRef out  = as.result();
      const CellRef test = as.local();
      const auto keyOf   = [&](const CellRef pair) {
        const CellRef bound = as.local();
        const CellRef key   = as.local();
        as.op(OpcodeKind::Deref, {pair}, {bound});
        as.op(OpcodeKind::Link, {bound, grab, as.one()}, {key});
        as.require(as.present(key), "type error: a Key-Value pair is needed");
        as.op(OpcodeKind::Eq, {bound, as.constant("-")}, {test});
        as.require(test, "type error: a Key-Value pair is needed");
        return key;
      };
      const CellRef a = keyOf(x);
      const CellRef b = keyOf(y);
      as.op(OpcodeKind::InvokeFrame, {compare, down ? b : a, down ? a : b},
            {out});
    });
  };
  byKey("compare_keys", false);
  byKey("compare_keys_down", true);
}

// VQL's compare rule: two texts by their characters, and a text beside a
// number by the number the text spells, else as texts.
void VortexStdLib::buildQueryModule(abi::ModuleInstaller &mod) {
  RoutineAssembler as(core_, vm_, "std:vql compare");
  const CellRef a    = as.argument();
  const CellRef b    = as.argument();
  const CellRef out  = as.result();
  const CellRef test = as.local();
  const auto notLess = as.label();
  const auto same    = as.label();
  const auto done    = as.label();
  const auto holds   = [&](const VqlComparisonKind kind) {
    as.op(OpcodeKind::VqlCompare,
            {as.constant(static_cast<std::int64_t>(kind)), a, b}, {test});
  };
  holds(VqlComparisonKind::LessThan);
  as.branchUnless(test, notLess);
  as.op(OpcodeKind::BoxScalar, {as.minusOne()}, {out});
  as.jump(done).placeLabel(notLess);
  holds(VqlComparisonKind::GreaterThan);
  as.branchUnless(test, same);
  as.op(OpcodeKind::BoxScalar, {as.one()}, {out});
  as.jump(done).placeLabel(same);
  as.op(OpcodeKind::BoxScalar, {as.zero()}, {out});
  as.placeLabel(done);
  exportFrame(mod, "compare", as.finish());
}

void VortexStdLib::buildNavModule(abi::ModuleInstaller &mod) {
  // hop_head and hop_tail: cursor, [dim] -> the rank's first or last cell
  const auto hop = [&](const std::string_view name, const bool toHead) {
    RoutineAssembler as(core_, vm_, "std:nav " + std::string{name});
    const CellRef cursor = as.argument();
    const CellRef dim    = as.optionalArgument(core_.dims().step);
    const CellRef out    = as.result();
    as.forEachFrom(cursor, dim, toHead ? as.minusOne() : as.one(),
                   [&](const CellRef item) { as.copyRef(item, out); });
    exportFrame(mod, name, as.finish());
  };
  hop("hop_head", true);
  hop("hop_tail", false);

  // jump_home: -> the home cell
  {
    RoutineAssembler as(core_, vm_, "std:nav jump_home");
    const CellRef out = as.result();
    as.copyRef(core_.home(), out);
    exportFrame(mod, "jump_home", as.finish());
  }
}

// The cell edits a program makes on the arena. `dir` is below zero for the
// negward side of a dimension. An answer is absent where there is no cell to
// name.
void VortexStdLib::buildZigzagModule(abi::ModuleInstaller &mod) {
  const auto routine = [&](const std::string_view name, const auto &body) {
    RoutineAssembler as(core_, vm_, "std:zigzag " + std::string{name});
    body(as);
    exportFrame(mod, name, as.finish());
  };
  // step: cursor, dim, dir -> the neighbour
  routine("step", [](RoutineAssembler &as) {
    const CellRef cursor = as.argument();
    const CellRef dim    = as.argument();
    const CellRef dir    = as.argument();
    as.op(OpcodeKind::Link, {cursor, dim, dir}, {as.result()});
  });
  // insert: cursor, dim, dir, text -> a fresh cell linked there
  routine("insert", [](RoutineAssembler &as) {
    const CellRef cursor = as.argument();
    const CellRef dim    = as.argument();
    const CellRef dir    = as.argument();
    const CellRef text   = as.argument();
    const CellRef fresh  = as.copyOf(text);
    as.op(OpcodeKind::Link, {cursor, dim, dir, fresh});
    as.copyRef(fresh, as.result());
  });
  // unlink: cursor, dim, dir -> the cell that was the neighbour
  routine("unlink", [](RoutineAssembler &as) {
    const CellRef cursor = as.argument();
    const CellRef dim    = as.argument();
    const CellRef dir    = as.argument();
    as.op(OpcodeKind::Link, {cursor, dim, dir}, {as.result()});
    as.op(OpcodeKind::Break, {cursor, dim, dir});
  });
  // link: cellA, cellB, dim, dir -> cellB
  routine("link", [](RoutineAssembler &as) {
    const CellRef cellA = as.argument();
    const CellRef cellB = as.argument();
    const CellRef dim   = as.argument();
    const CellRef dir   = as.argument();
    as.op(OpcodeKind::Link, {cellA, dim, dir, cellB});
    as.copyRef(cellB, as.result());
  });
  // delete: cell -> the cell, with no link left on any dimension
  routine("delete", [&](RoutineAssembler &as) {
    const CellRef cell = as.argument();
    as.op(OpcodeKind::MaskLinks,
          {cell, core_.arena().makeScalarCell(/*value=*/false)});
    as.copyRef(cell, as.result());
  });
  // clone_to_chain: symbol, target -> a clone of symbol, run after target
  routine("clone_to_chain", [&](RoutineAssembler &as) {
    const CellRef symbol = as.argument();
    const CellRef target = as.argument();
    const CellRef clone  = as.local();
    as.op(OpcodeKind::BoxScalar, {as.constant(std::string_view{})}, {clone});
    as.op(OpcodeKind::Link, {symbol, core_.dims().clone, as.one(), clone});
    as.op(OpcodeKind::Link, {target, core_.dims().spin, as.one(), clone});
    as.copyRef(clone, as.result());
  });
  // duplicate: cell -> a copy of its content, on the cell's d.clone rank
  routine("duplicate", [&](RoutineAssembler &as) {
    const CellRef cell   = as.argument();
    const CellRef out    = as.result();
    const CellRef copies = as.local();
    // A copy of the cell along no dimension: its text and its value.
    as.op(OpcodeKind::ProjectTopology, {cell, as.zero(), as.zero()}, {copies});
    as.forEachIn(copies, [&](const CellRef copy) {
      as.op(OpcodeKind::Link, {cell, core_.dims().clone, as.one(), copy});
      as.copyRef(copy, out);
    });
  });

  // The cell access the self-hosted compiler calls: each entry is a
  // `#`-labelled Nop that serviceHostOp() answers (host_ops.cpp).
  const auto hostOp = [&](const std::string_view name,
                          const std::string_view label,
                          const std::size_t inputs) {
    std::vector<CellRef> ins;
    for (std::size_t i = 0; i < inputs; ++i)
      ins.push_back(core_.arena().makeCell());
    const CellRef out = core_.arena().makeCell();
    const CellRef op  = vm_.mintOpcode(OpcodeKind::Nop, label);
    for (const CellRef in : ins) core_.bindInput(op, in);
    core_.bindOutput(op, out);
    routineBindings_[op] = {.inputParams = ins, .outputParams = {out}};
    exportTo(mod, name, op);
  };
  // make_cell: text -> cell
  hostOp("make_cell", "#ZZ_MAKE_CELL", 1);
  // text_of: cell -> text
  hostOp("text_of", "#ZZ_TEXT_OF", 1);
  // set_text: cell, text -> bool
  hostOp("set_text", "#ZZ_SET_TEXT", 2);
  // set_value: cell, val -> bool
  hostOp("set_value", "#ZZ_SET_VALUE", 2);
  // resolve_dim: name -> dim
  hostOp("resolve_dim", "#ZZ_RESOLVE_DIM", 1);
  // promote: root, maxOps -> ver
  hostOp("promote", "#ZZ_PROMOTE", 2);
}

// The goal routines that run whole: Icon's !x read at once, and its control
// structures over functions of no arguments. A function succeeds when it
// answers a cell, whatever the cell holds, and fails when it answers none.
// The lazy forms, one result per resume, are what the vicon compiler emits
// inline.
void VortexStdLib::buildGoalLoops(abi::ModuleInstaller &mod) {
  const CellRef step = core_.dims().step;
  // bang: head, [dim] -> a rank on d.step of references to head's rank
  {
    RoutineAssembler as(core_, vm_, "std:goal bang");
    const CellRef head = as.argument();
    const CellRef dim  = as.optionalArgument(step);
    const CellRef out  = as.result();
    RoutineAssembler::Rank made(as, step);
    as.forEachFrom(head, dim, as.one(), [&](const CellRef item) {
      const CellRef box = as.local();
      as.op(OpcodeKind::MakeReference, {item}, {box});
      made.append(box);
    });
    made.headInto(out);
    exportFrame(mod, "bang", as.finish());
  }

  // every: generator -> a rank on d.step of references to each of its answers
  {
    RoutineAssembler as(core_, vm_, "std:goal every");
    const CellRef generator = as.argument();
    const CellRef out       = as.result();
    const CellRef answers   = as.local();
    const auto drained      = as.label();
    const auto dry          = as.label();
    as.op(OpcodeKind::Collect, {drained.op, as.zero(), as.zero()}, {answers});
    const CellRef answer = as.apply(generator, {});
    as.branchUnless(as.present(answer), dry);
    as.op(OpcodeKind::Keep, {answer});
    as.placeLabel(dry).op(OpcodeKind::Fail, {});
    as.placeLabel(drained);
    RoutineAssembler::Rank made(as, step);
    as.forEachIn(answers, [&](const CellRef item) {
      const CellRef box = as.local();
      as.op(OpcodeKind::MakeReference, {item}, {box});
      made.append(box);
    });
    made.headInto(out);
    exportFrame(mod, "every", as.finish());
  }

  // if: condition, then, [else] -> what the chosen arm answers
  {
    RoutineAssembler as(core_, vm_, "std:goal if");
    const CellRef condition = as.argument();
    const CellRef then      = as.argument();
    const CellRef otherwise = as.optionalArgument(as.local());
    const CellRef out       = as.result();
    const auto elseArm      = as.label();
    const auto done         = as.label();
    as.branchUnless(as.present(as.firstOf(condition)), elseArm);
    as.copyRef(as.firstOf(then), out).jump(done).placeLabel(elseArm);
    as.branchUnless(as.present(otherwise), done);
    as.copyRef(as.firstOf(otherwise), out).placeLabel(done);
    exportFrame(mod, "if", as.finish());
  }

  // while and until: condition, body -> how often the body ran
  const auto loop = [&](const std::string_view name, const bool whileHolds) {
    RoutineAssembler as(core_, vm_, "std:goal " + std::string{name});
    const CellRef condition = as.argument();
    const CellRef body      = as.argument();
    const CellRef out       = as.result();
    const CellRef rounds    = counter(as);
    const auto again        = as.label();
    const auto done         = as.label();
    as.placeLabel(again);
    const CellRef holds = as.present(as.firstOf(condition));
    if (whileHolds) {
      as.branchUnless(holds, done);
    } else {
      const CellRef fails = as.local();
      as.op(OpcodeKind::Not, {holds}, {fails});
      as.branchUnless(fails, done);
    }
    std::ignore = as.firstOf(body);
    increment(as, rounds);
    as.jump(again).placeLabel(done);
    as.op(OpcodeKind::BoxScalar, {rounds}, {out});
    exportFrame(mod, name, as.finish());
  };
  loop("while", true);
  loop("until", false);
}

} // namespace zigzag::vortex
