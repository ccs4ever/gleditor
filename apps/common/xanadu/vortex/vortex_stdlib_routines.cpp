/**
 * @file vortex_stdlib_routines.cpp
 * @brief The library routines that are Vortex code: sys:array,
 *        std:functional, std:list, std:nav and std:zigzag, and std:goal's
 *        bang and its loops.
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
  // nth: n, list -> its value at place n, counted from 1; none past the end
  routine("nth", [](RoutineAssembler &as) {
    const CellRef n    = as.argument();
    const CellRef list = as.listArgument();
    const CellRef out  = as.result();
    const CellRef i    = counter(as);
    const CellRef here = as.local();
    const auto done    = as.label();
    as.forEachIn(list, [&](const CellRef item) {
      const auto next = as.label();
      increment(as, i);
      as.op(OpcodeKind::Eq, {i, n}, {here});
      as.branchUnless(here, next);
      as.copyRef(item, out).jump(done).placeLabel(next);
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
