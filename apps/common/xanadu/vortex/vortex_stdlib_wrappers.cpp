/**
 * @file vortex_stdlib_wrappers.cpp
 * @brief The library functions that put a check, a preprocessing step or a
 *        memory of its answers around a function a program wrote: std:contract,
 *        std:pipeline and std:memoize.
 *
 * The VM attaches conditions, parameter pipelines and memoization to an
 * instruction (runtime design §3.2, §3.3 and §6). These attach the same to a
 * function, as Vortex code: each takes a function and answers one that is
 * called the same way, so any language with functions as values can use them.
 * A wrapped function takes up to kMostArguments values and answers one.
 */
#include <array>
#include <optional>
#include <string_view>
#include <vector>

#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/routine_assembler.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"

namespace zigzag::vortex {

namespace {

constexpr std::size_t kMostArguments     = 8;
constexpr std::int64_t kDefaultTableSize = 100;

// What @p fn answers for the values of the list @p args: a register naming
// it, or no cell. @p applyList is the module's applyToList.
CellRef applied(RoutineAssembler &as, const CellRef applyList, const CellRef fn,
                const CellRef args) {
  const CellRef answer = as.local();
  as.op(OpcodeKind::InvokeFrame, {applyList, fn, args}, {answer});
  return answer;
}

// Stops the run with the text @p message names unless @p rule answers true.
void requireAnswer(RoutineAssembler &as, const CellRef verdict,
                   const CellRef message) {
  as.require(as.present(verdict), "the condition gave no answer");
  as.op(OpcodeKind::Assert, {verdict, message});
}

} // namespace

// apply: fn, list -> what fn answers when the list's values are its
// arguments: one value, or none. An application names its arguments one by
// one, so there is a call for each count.
CellRef VortexStdLib::applyToList(const std::string &path) {
  RoutineAssembler as(core_, vm_, path);
  const CellRef fn       = as.argument();
  const CellRef list     = as.listArgument();
  const CellRef out      = as.result();
  const CellRef iterator = as.local();
  const CellRef held     = as.local();
  const auto done        = as.label();
  as.op(OpcodeKind::StreamBegin, {list}, {iterator});
  const CellRef answer = as.local();
  std::vector<CellRef> actuals;
  for (std::size_t count = 0; count <= kMostArguments; ++count) {
    const CellRef next = as.local();
    const auto more    = as.label();
    const auto apply   = as.label();
    as.op(OpcodeKind::IteratorNext, {iterator}, {next, held});
    as.branchUnless(held, apply).jump(more).placeLabel(apply);
    as.applyInto(answer, fn, actuals);
    as.jump(done).placeLabel(more);
    actuals.push_back(next);
  }
  as.require(as.falsity(), "a wrapped function takes at most 8 arguments");
  as.placeLabel(done);
  as.copyRef(as.firstAnswer(answer, /*single=*/true), out);
  return as.finish();
}

void VortexStdLib::exportWrapper(abi::ModuleInstaller &mod,
                                 const std::string_view name,
                                 const CellRef descriptor,
                                 const std::size_t count) {
  RoutineAssembler as(core_, vm_, mod.path() + " " + std::string{name});
  std::vector<CellRef> captured;
  for (std::size_t i = 0; i < count; ++i) captured.push_back(as.argument());
  const CellRef out = as.result();
  as.copyRef(as.closure(descriptor, captured), out);
  exportFrame(mod, name, as.finish());
}

void VortexStdLib::buildContractFunctions(abi::ModuleInstaller &mod) {
  const CellRef applyList = applyToList(mod.path());
  // check: rule, message, value -> the value, when the rule holds of it
  {
    RoutineAssembler as(core_, vm_, "std:contract check");
    const CellRef rule    = as.argument();
    const CellRef message = as.argument();
    const CellRef value   = as.argument();
    const CellRef out     = as.result();
    requireAnswer(as, as.apply(rule, {value}), message);
    as.copyRef(value, out);
    exportFrame(mod, "check", as.finish());
  }
  // The functions that requires and ensures answer. A condition after the
  // call is told the answer and then the arguments, as the VM's is.
  const auto wrapper = [&](const std::string_view name, const bool before,
                           const bool withArguments) {
    RoutineAssembler body(core_, vm_, "std:contract " + std::string{name});
    const CellRef rule    = body.capture();
    const CellRef message = body.capture();
    const CellRef fn      = body.capture();
    const CellRef args    = body.restArguments();
    const CellRef out     = body.result();
    if (before) {
      requireAnswer(body, applied(body, applyList, rule, args), message);
      body.copyRef(applied(body, applyList, fn, args), out);
    } else {
      const CellRef answer = applied(body, applyList, fn, args);
      const CellRef told   = body.emptyList();
      body.append(told, answer);
      if (withArguments) body.append(told, args);
      requireAnswer(body, applied(body, applyList, rule, told), message);
      body.copyRef(answer, out);
    }
    exportWrapper(mod, name, body.finish(), 3);
  };
  wrapper("requires", true, false);
  wrapper("ensures", false, false);
  wrapper("ensures_of", false, true);
}

void VortexStdLib::buildPipelineFunctions(abi::ModuleInstaller &mod) {
  const CellRef applyList = applyToList(mod.path());
  // before: position, stage, function -> the function, its argument at that
  // position (from 0) passed through the stage first
  {
    RoutineAssembler as(core_, vm_, "std:pipeline before");
    const CellRef position = as.capture();
    const CellRef stage    = as.capture();
    const CellRef fn       = as.capture();
    const CellRef args     = as.restArguments();
    const CellRef out      = as.result();
    const CellRef changed  = as.emptyList();
    const CellRef place    = as.local();
    const CellRef here     = as.local();
    // The place of the argument the loop is at, from 0.
    as.op(OpcodeKind::Sub, {as.zero(), as.one()}, {place});
    as.forEachIn(args, [&](const CellRef item) {
      const auto other = as.label();
      const auto next  = as.label();
      as.op(OpcodeKind::Add, {place, as.one()}, {place});
      as.op(OpcodeKind::Eq, {place, position}, {here});
      as.branchUnless(here, other);
      as.append(changed, as.apply(stage, {item}, /*single=*/true));
      as.jump(next).placeLabel(other);
      as.append(changed, item);
      as.placeLabel(next);
    });
    const CellRef given   = as.local();
    const CellRef inRange = as.local();
    as.op(OpcodeKind::Lte, {position, place}, {given});
    as.op(OpcodeKind::Gte, {position, as.zero()}, {inRange});
    as.op(OpcodeKind::And, {given, inRange}, {given});
    as.require(given, "the call has no argument at that position");
    as.copyRef(applied(as, applyList, fn, changed), out);
    exportWrapper(mod, "before", as.finish(), 3);
  }
  // after: stage, function -> the function, its answer passed through the
  // stage
  {
    RoutineAssembler as(core_, vm_, "std:pipeline after");
    const CellRef stage = as.capture();
    const CellRef fn    = as.capture();
    const CellRef args  = as.restArguments();
    const CellRef out   = as.result();
    as.copyRef(as.apply(stage, {applied(as, applyList, fn, args)},
                        /*single=*/true),
               out);
    exportWrapper(mod, "after", as.finish(), 2);
  }
  // through: list of stages, value -> the value passed through each in turn
  {
    RoutineAssembler as(core_, vm_, "std:pipeline through");
    const CellRef stages = as.listArgument();
    const CellRef value  = as.argument();
    const CellRef out    = as.result();
    as.copyRef(value, out);
    as.forEachIn(stages, [&](const CellRef stage) {
      as.copyRef(as.apply(stage, {out}, /*single=*/true), out);
    });
    exportFrame(mod, "through", as.finish());
  }
}

// A table is a cell whose value is the most entries it keeps, with its entries
// posward on d.cache, the last used first. An entry has the arguments posward
// on d.grab, along d.step, and the answer negward: cells that refer to them,
// as in §6.1. A plain argument is kept as a copy, so a later edit of the cell
// cannot change what was asked.
void VortexStdLib::buildMemoizeModule(abi::ModuleInstaller &mod) {
  const CellRef compare   = termOrder();
  const CellRef applyList = applyToList(mod.path());
  const CellRef cache     = core_.dims().cache;
  const CellRef grab      = core_.dims().grab;
  const CellRef step      = core_.dims().step;
  const auto routine      = [&](const std::string_view name, const auto &body) {
    RoutineAssembler as(core_, vm_, "std:memoize " + std::string{name});
    body(as);
    const CellRef made = as.finish();
    exportFrame(mod, name, made);
    return made;
  };
  // table: the most answers to keep -> a table with none
  const CellRef table = routine("table", [](RoutineAssembler &as) {
    const CellRef most  = as.argument();
    const CellRef out   = as.result();
    const CellRef valid = as.local();
    as.op(OpcodeKind::Gte, {most, as.one()}, {valid});
    as.require(valid, "a table keeps at least one answer");
    as.copyRef(as.copyOf(most), out);
  });
  // size: table -> how many answers it holds
  routine("size", [&](RoutineAssembler &as) {
    const CellRef held  = as.argument();
    const CellRef out   = as.result();
    const CellRef first = as.local();
    const CellRef count = as.local();
    as.op(OpcodeKind::Add, {as.zero(), as.zero()}, {count});
    as.op(OpcodeKind::Link, {held, cache, as.one()}, {first});
    as.forEachFrom(first, cache, as.one(), [&](CellRef) {
      as.op(OpcodeKind::Add, {count, as.one()}, {count});
    });
    as.op(OpcodeKind::BoxScalar, {count}, {out});
  });
  // forget: table -> the table, with none
  routine("forget", [&](RoutineAssembler &as) {
    const CellRef held = as.argument();
    const CellRef out  = as.result();
    as.op(OpcodeKind::Break, {held, cache, as.one()});
    as.copyRef(held, out);
  });

  // The memoized function itself.
  RoutineAssembler as(core_, vm_, "std:memoize memoize");
  const CellRef rule   = as.capture();
  const CellRef held   = as.capture();
  const CellRef fn     = as.capture();
  const CellRef list   = as.restArguments();
  const CellRef args   = as.emptyList();
  const CellRef out    = as.result();
  const CellRef entry  = as.local();
  const CellRef next   = as.local();
  const CellRef at     = as.local();
  const CellRef kept   = as.local();
  const CellRef count  = as.local();
  const CellRef order  = as.local();
  const CellRef test   = as.local();
  const CellRef before = as.local();
  const CellRef inner  = as.local();
  const auto eachEntry = as.label();
  const auto notThis   = as.label();
  const auto found     = as.label();
  const auto miss      = as.label();
  const auto done      = as.label();
  as.forEachIn(list, [&](const CellRef item) {
    const CellRef value = as.local();
    as.op(OpcodeKind::Deref, {item}, {value});
    as.append(args, value);
  });
  as.copyRef(held, before);
  as.op(OpcodeKind::Link, {held, cache, as.one()}, {entry});
  as.placeLabel(eachEntry);
  as.branchUnless(as.present(entry), miss);
  as.op(OpcodeKind::Link, {entry, grab, as.one()}, {at});
  // The kept arguments and the given ones, together to the end of both.
  const CellRef walk     = as.local();
  const CellRef argument = as.local();
  const CellRef more     = as.local();
  const auto eachValue   = as.label();
  const auto ended       = as.label();
  const auto standard    = as.label();
  const auto ruled       = as.label();
  const auto term        = as.label();
  const auto same        = as.label();
  as.op(OpcodeKind::StreamBegin, {args}, {walk});
  as.placeLabel(eachValue);
  as.op(OpcodeKind::IteratorNext, {walk}, {argument, more});
  as.branchUnless(more, ended);
  as.branchUnless(as.present(at), notThis);
  as.op(OpcodeKind::CellOfReference, {at}, {kept});
  as.branchUnless(as.present(rule), standard);
  as.copyRef(as.apply(rule, {kept, argument}), order);
  as.require(as.present(order), "the compare rule gave no answer");
  as.jump(ruled).placeLabel(standard);
  // Unequal values settle it, and equal ones do unless they are terms.
  as.op(OpcodeKind::Eq, {kept, argument}, {test});
  as.branchUnless(test, notThis);
  as.op(OpcodeKind::Link, {argument, grab, as.one()}, {inner});
  as.op(OpcodeKind::Not, {as.present(inner)}, {test});
  as.branchUnless(test, term).jump(same).placeLabel(term);
  as.op(OpcodeKind::InvokeFrame, {compare, kept, argument}, {order});
  as.placeLabel(ruled);
  as.op(OpcodeKind::Eq, {order, as.zero()}, {test});
  as.branchUnless(test, notThis).placeLabel(same);
  as.op(OpcodeKind::Link, {at, step, as.one()}, {at});
  as.jump(eachValue).placeLabel(ended);
  as.op(OpcodeKind::Not, {as.present(at)}, {test});
  as.branchUnless(test, notThis).jump(found).placeLabel(notThis);
  as.copyRef(entry, before);
  as.op(OpcodeKind::Link, {entry, cache, as.one()}, {next});
  as.copyRef(next, entry).jump(eachEntry);

  // Links @p moved in front of the entries.
  const auto toFront = [&](const CellRef moved) {
    const CellRef first = as.local();
    const auto alone    = as.label();
    as.op(OpcodeKind::Link, {held, cache, as.one()}, {first});
    as.op(OpcodeKind::Link, {held, cache, as.one(), moved});
    as.branchUnless(as.present(first), alone);
    as.op(OpcodeKind::Link, {moved, cache, as.one(), first});
    as.placeLabel(alone);
  };

  as.placeLabel(found);
  as.op(OpcodeKind::Link, {entry, grab, as.minusOne()}, {kept});
  as.op(OpcodeKind::CellOfReference, {kept}, {out});
  {
    // Out of its place and in front.
    const auto joined = as.label();
    as.op(OpcodeKind::SameCell, {before, held}, {test});
    const auto move = as.label();
    as.branchUnless(test, move).jump(done).placeLabel(move);
    as.op(OpcodeKind::Link, {entry, cache, as.one()}, {next});
    as.op(OpcodeKind::Break, {before, cache, as.one()});
    as.branchUnless(as.present(next), joined);
    as.op(OpcodeKind::Break, {entry, cache, as.one()});
    as.op(OpcodeKind::Link, {before, cache, as.one(), next});
    as.placeLabel(joined);
    toFront(entry);
    as.jump(done);
  }

  as.placeLabel(miss);
  const CellRef answer = applied(as, applyList, fn, args);
  as.copyRef(answer, out);
  as.branchUnless(as.present(answer), done);
  {
    const CellRef made  = as.local();
    const CellRef refer = as.local();
    as.op(OpcodeKind::BoxScalar, {as.constant(std::string_view{})}, {made});
    as.op(OpcodeKind::MakeReference, {answer}, {refer});
    as.op(OpcodeKind::Link, {made, grab, as.minusOne(), refer});
    as.copyRef(made, at);
    const CellRef along = as.local();
    as.copyRef(grab, along);
    as.forEachIn(args, [&](const CellRef value) {
      const auto whole     = as.label();
      const CellRef inside = as.local();
      as.op(OpcodeKind::Link, {value, grab, as.one()}, {inside});
      as.op(OpcodeKind::IsVar, {value}, {test});
      as.op(OpcodeKind::Or, {test, as.present(inside)}, {test});
      as.copyRef(value, kept);
      as.op(OpcodeKind::Not, {test}, {test});
      as.branchUnless(test, whole);
      as.copyRef(as.copyOf(value), kept);
      as.placeLabel(whole);
      as.op(OpcodeKind::MakeReference, {kept}, {refer});
      as.op(OpcodeKind::Link, {at, along, as.one(), refer});
      as.copyRef(refer, at).copyRef(step, along);
    });
    toFront(made);
    // What follows the last entry the table keeps goes. The walk starts anew:
    // the function may have called itself and added entries meanwhile.
    const auto more = as.label();
    const auto full = as.label();
    as.copyRef(made, entry);
    as.op(OpcodeKind::Add, {as.zero(), as.one()}, {count});
    as.placeLabel(more);
    as.op(OpcodeKind::Lt, {count, held}, {test});
    as.branchUnless(test, full);
    as.op(OpcodeKind::Link, {entry, cache, as.one()}, {next});
    as.branchUnless(as.present(next), done);
    as.op(OpcodeKind::Add, {count, as.one()}, {count});
    as.copyRef(next, entry).jump(more).placeLabel(full);
    as.op(OpcodeKind::Break, {entry, cache, as.one()});
  }
  as.placeLabel(done);
  const CellRef memoized = as.finish();

  // memoize, memoize_in and memoize_by: how much of (rule, table) is given
  routine("memoize", [&](RoutineAssembler &make) {
    const CellRef function = make.argument();
    const CellRef made     = make.result();
    const CellRef own      = make.local();
    make.op(OpcodeKind::InvokeFrame, {table, make.constant(kDefaultTableSize)},
            {own});
    make.copyRef(
        make.closure(memoized, std::array{make.local(), own, function}), made);
  });
  routine("memoize_in", [&](RoutineAssembler &make) {
    const CellRef own      = make.argument();
    const CellRef function = make.argument();
    const CellRef made     = make.result();
    make.copyRef(
        make.closure(memoized, std::array{make.local(), own, function}), made);
  });
  routine("memoize_by", [&](RoutineAssembler &make) {
    const CellRef order    = make.argument();
    const CellRef own      = make.argument();
    const CellRef function = make.argument();
    const CellRef made     = make.result();
    make.copyRef(make.closure(memoized, std::array{order, own, function}),
                 made);
  });
}

} // namespace zigzag::vortex
