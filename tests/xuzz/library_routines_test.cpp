/**
 * @file library_routines_test.cpp
 * @brief The library routines that are Vortex code (sys:array,
 *        std:functional, std:nav, std:goal's bang), called through a module
 *        context, applied from inside a running routine, and re-entered.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/vortex/routine_assembler.hpp"

namespace {

using testing::ElementsAre;
using testing::HasSubstr;
using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::DimVector;
using namespace zigzag::vortex;

CellValue num(const std::int64_t n) { return CellValue{n}; }
CellValue refTo(const CellRef cell) {
  return CellValue{CellReference{.cell = cell}};
}

struct Library : test_support::AbiFixture {
  using AbiFixture::AbiFixture;

  DimRef dim(const std::string_view name) {
    return core.findOrMintDimension(name);
  }
  CellRef rankOf(const std::vector<CellValue> &items, const DimRef along) {
    return test_support::makeRank(core, items, along).value();
  }
  /// The cell a routine answers, or nothing when it answers none.
  std::optional<CellRef> cell(const std::string_view path,
                              const std::string_view name,
                              const std::vector<CellValue> &args) {
    const auto answer = invoke(path, name, args);
    if (!answer) {
      ADD_FAILURE() << path << ' ' << name << ": " << answer.error().message;
      return std::nullopt;
    }
    if (answer->size() != 1) return std::nullopt;
    const auto *ref = std::get_if<CellReference>(&answer->front());
    if (ref == nullptr) {
      EXPECT_TRUE(std::holds_alternative<Absent>(answer->front()));
      return std::nullopt;
    }
    return ref->cell;
  }
  std::vector<CellValue> rank(const std::string_view path,
                              const std::string_view name,
                              const std::vector<CellValue> &args,
                              const DimRef along) {
    const auto head = cell(path, name, args);
    if (!head) return {};
    EXPECT_FALSE(arena.linked(*head, along, DimVector::NEG))
        << "the answer is not the first cell of its rank";
    return test_support::rankValues(core, *head, along);
  }
  std::optional<CellValue> value(const std::string_view path,
                                 const std::string_view name,
                                 const std::vector<CellValue> &args) {
    const auto found = cell(path, name, args);
    return found ? core.render(*found) : std::nullopt;
  }
  std::string refusal(const std::string_view path, const std::string_view name,
                      const std::vector<CellValue> &args) {
    const auto answer = invoke(path, name, args);
    return answer ? "it returned" : answer.error().message;
  }

  /// A routine whose result port is a list answers as a materialized stream.
  /// Collect it into the values a caller sees, so a list-shaped routine can
  /// be tested directly.
  std::expected<std::vector<CellValue>, zigzag::vortex::abi::Fault>
  invokeValues(const std::string_view path, const std::string_view name,
               const std::vector<CellValue> &args) {
    namespace abi = zigzag::vortex::abi;
    auto callee   = callable(path, name);
    if (!callee) return std::unexpected(callee.error());
    auto scope = context->beginScope({});
    if (!scope) return std::unexpected(scope.error());
    std::vector<std::string> texts;
    std::vector<abi::Value> values;
    for (const auto &arg : args) {
      auto value = toValue(arg, texts);
      if (!value) return std::unexpected(value.error());
      values.push_back(*value);
    }
    const auto release = [&] {
      for (const auto &value : values)
        if (const auto *ref = std::get_if<abi::Reference>(&value))
          std::ignore = context->release(ref->target);
    };
    const auto done =
        context->invoke(*scope, abi::CallRequest{.callee       = *callee,
                                                 .positional   = values,
                                                 .named        = {},
                                                 .budget       = {},
                                                 .cancellation = {}});
    std::vector<CellValue> results;
    const auto collect = [&](const std::vector<abi::OwnedValue> &owned) {
      for (const auto &value : owned) results.push_back(cellValue(value));
    };
    if (const auto *failed = std::get_if<abi::Failed>(&done.outcome)) {
      release();
      std::ignore = scope->end(abi::ScopeEnd::Rollback);
      return std::unexpected(failed->fault);
    }
    if (const auto *returned = std::get_if<abi::Returned>(&done.outcome)) {
      collect(returned->values);
    } else if (const auto *yielded = std::get_if<abi::Yielded>(&done.outcome)) {
      while (true) {
        const auto pulled = context->pull(yielded->stream, {});
        if (const auto *item = std::get_if<abi::Item>(&pulled.outcome)) {
          collect(item->values);
          continue;
        }
        if (std::holds_alternative<abi::End>(pulled.outcome)) break;
        if (const auto *failed = std::get_if<abi::Failed>(&pulled.outcome)) {
          std::ignore =
              context->close(yielded->stream, abi::CloseMode::Abandon);
          release();
          std::ignore = scope->end(abi::ScopeEnd::Rollback);
          return std::unexpected(failed->fault);
        }
        break;
      }
      std::ignore = context->close(yielded->stream, abi::CloseMode::Commit);
    } else {
      release();
      std::ignore = scope->end(abi::ScopeEnd::Rollback);
      return std::unexpected(abi::fault(zigzag::vortex::FaultKind::Internal,
                                        "the call did not return values"));
    }
    release();
    // Read before the scope ends: a Reference names a cell of the scope.
    std::ignore = scope->end(abi::ScopeEnd::Commit);
    return results;
  }

  /// The routine @p body writes as a function value: what a program in any
  /// language passes for `fn`.
  template <typename Body> CellValue function(Body body) {
    RoutineAssembler as(core, vm, "test function");
    body(as);
    const CellRef frame = as.finish();
    const auto ports    = vm.frameDescriptor(frame)->argumentPorts.size();
    ClosureDescriptorSpec spec{.frameDescriptor     = frame,
                               .captureStreamCount  = 0,
                               .minFormalCount      = {},
                               .maxFormalCount      = ports,
                               .frameInputs         = {},
                               .variadicFormalIndex = {},
                               .formalNames         = {}};
    for (std::size_t i = 0; i < ports; ++i)
      spec.frameInputs.push_back(
          {.source = ClosureInputSource::Applied, .index = i});
    const auto descriptor = vm.makeClosureDescriptor(spec);
    EXPECT_TRUE(descriptor) << descriptor.error().message;
    const auto made = vm.makeClosureValue(*descriptor, {});
    EXPECT_TRUE(made) << made.error().message;
    return refTo(*made);
  }
  /// fn(a) = a op operand, or fn(a, b) = a op b with no operand.
  CellValue arithmetic(const OpcodeKind kind,
                       const std::optional<std::int64_t> operand) {
    return function([&](RoutineAssembler &as) {
      const CellRef a   = as.argument();
      const CellRef b   = operand ? as.constant(*operand) : as.argument();
      const CellRef out = as.result();
      const CellRef raw = as.local();
      as.op(kind, {a, b}, {raw});
      as.op(OpcodeKind::BoxScalar, {raw}, {out});
    });
  }
};

// -- sys:array ----------------------------------------------------------------

TEST(LibraryRoutinesTest, IotaMakesTheNumbersFromOneAlongADimension) {
  Library lib;
  const DimRef d = lib.dim("d.test");
  EXPECT_THAT(lib.rank("sys:array", "iota", {num(4), refTo(d)}, d),
              ElementsAre(num(1), num(2), num(3), num(4)));
  EXPECT_THAT(lib.rank("sys:array", "iota", {num(2)}, lib.core.dims().step),
              ElementsAre(num(1), num(2)))
      << "a dimension left out is d.step";
  EXPECT_FALSE(lib.cell("sys:array", "iota", {num(0), refTo(d)}))
      << "the empty rank is named by no cell";
}

TEST(LibraryRoutinesTest, TakeAndReverseCopyAndDropShares) {
  Library lib;
  const DimRef d     = lib.dim("d.test");
  const CellRef head = lib.rankOf(
      {num(7), CellValue{2.5}, CellValue{true}, CellValue{std::string{"end"}}},
      d);
  const auto taken =
      lib.cell("sys:array", "take", {refTo(head), refTo(d), num(2)});
  ASSERT_TRUE(taken);
  EXPECT_NE(*taken, head);
  EXPECT_THAT(test_support::rankValues(lib.core, *taken, d),
              ElementsAre(num(7), CellValue{2.5}));
  EXPECT_EQ(
      lib.rank("sys:array", "take", {refTo(head), refTo(d), num(9)}, d).size(),
      4U);
  EXPECT_FALSE(lib.cell("sys:array", "take", {refTo(head), refTo(d), num(0)}));

  EXPECT_EQ(lib.cell("sys:array", "drop", {refTo(head), refTo(d), num(1)}),
            lib.arena.linked(head, d, DimVector::POS));
  EXPECT_EQ(lib.cell("sys:array", "drop", {refTo(head), refTo(d), num(0)}),
            head);
  EXPECT_FALSE(lib.cell("sys:array", "drop", {refTo(head), refTo(d), num(4)}));

  EXPECT_THAT(lib.rank("sys:array", "reverse", {refTo(head), refTo(d)}, d),
              ElementsAre(CellValue{std::string{"end"}}, CellValue{true},
                          CellValue{2.5}, num(7)));
  EXPECT_THAT(test_support::rankValues(lib.core, head, d),
              ElementsAre(num(7), CellValue{2.5}, CellValue{true},
                          CellValue{std::string{"end"}}))
      << "the operand is as it was";
}

TEST(LibraryRoutinesTest, TallyAndShapeCountEachDimension) {
  Library lib;
  const DimRef x     = lib.dim("d.x");
  const DimRef y     = lib.dim("d.y");
  const CellRef head = lib.rankOf({num(1), num(2), num(3)}, x);
  zigzag::expectWritten(
      lib.arena.link(head, y, DimVector::POS, lib.arena.makeCell("below")));
  EXPECT_EQ(lib.value("sys:array", "tally", {refTo(head), refTo(x)}), num(3));
  EXPECT_EQ(lib.value("sys:array", "tally", {refTo(head)}), num(1));
  const DimRef step = lib.core.dims().step;
  EXPECT_THAT(
      lib.rank("sys:array", "shape", {refTo(head), refTo(x), refTo(y)}, step),
      ElementsAre(num(3), num(2)));
  EXPECT_THAT(lib.rank("sys:array", "shape", {refTo(head)}, step),
              ElementsAre(num(1)));
}

TEST(LibraryRoutinesTest, ARingIsWalkedOnce) {
  Library lib;
  const DimRef d     = lib.dim("d.ring");
  const CellRef head = lib.rankOf({num(1), num(2), num(3)}, d);
  const CellRef tail = zigzag::rankTail(lib.arena, head, d, DimVector::POS);
  zigzag::expectWritten(lib.arena.link(tail, d, DimVector::POS, head));
  EXPECT_EQ(lib.value("sys:array", "tally", {refTo(head), refTo(d)}), num(3));
}

TEST(LibraryRoutinesTest, ABadOperandIsRefusedByName) {
  Library lib;
  const DimRef d     = lib.dim("d.test");
  const CellRef head = lib.rankOf({num(1)}, d);
  EXPECT_THAT(lib.refusal("sys:array", "iota", {num(-1)}),
              HasSubstr("sys:array iota: the count is negative"));
  EXPECT_THAT(lib.refusal("sys:array", "take",
                          {refTo(head), refTo(d), CellValue{std::string{"x"}}}),
              HasSubstr("not a number"));
  EXPECT_THAT(lib.refusal("sys:array", "tally", {}), HasSubstr("actual"));
  EXPECT_THAT(lib.refusal("std:functional", "map",
                          {refTo(head), refTo(d), refTo(d), num(3)}),
              HasSubstr("closure"));
}

// -- std:nav and bang ---------------------------------------------------------

TEST(LibraryRoutinesTest, NavigationAnswersTheCellsThemselves) {
  Library lib;
  const DimRef d       = lib.dim("d.nav");
  const CellRef first  = lib.rankOf({num(1), num(2), num(3)}, d);
  const CellRef middle = *lib.arena.linked(first, d, DimVector::POS);
  const CellRef last   = *lib.arena.linked(middle, d, DimVector::POS);
  EXPECT_EQ(lib.cell("std:nav", "hop_head", {refTo(middle), refTo(d)}), first);
  EXPECT_EQ(lib.cell("std:nav", "hop_head", {refTo(first), refTo(d)}), first);
  EXPECT_EQ(lib.cell("std:nav", "hop_tail", {refTo(middle), refTo(d)}), last);
  EXPECT_EQ(lib.cell("std:nav", "jump_home", {}), lib.core.home());
  // A number is a cell that holds it, never the cell of that number.
  EXPECT_NE(lib.cell("std:nav", "hop_head",
                     {num(static_cast<std::int64_t>(middle)), refTo(d)}),
            first);
}

TEST(LibraryRoutinesTest, BangAnswersAReferenceToEachCell) {
  Library lib;
  const DimRef d     = lib.dim("d.bang");
  const DimRef step  = lib.core.dims().step;
  const CellRef head = lib.rankOf({num(1), num(2)}, d);
  EXPECT_THAT(lib.rank("std:goal", "bang", {refTo(head), refTo(d)}, step),
              ElementsAre(refTo(head),
                          refTo(*lib.arena.linked(head, d, DimVector::POS))));
}

// -- std:functional -----------------------------------------------------------

TEST(LibraryRoutinesTest, MapFilterAndFoldApplyAFunction) {
  Library lib;
  const DimRef in       = lib.dim("d.in");
  const DimRef out      = lib.dim("d.out");
  const CellRef head    = lib.rankOf({num(1), num(2), num(3), num(4)}, in);
  const auto twice      = lib.arithmetic(OpcodeKind::Mul, 2);
  const auto overTwo    = lib.arithmetic(OpcodeKind::Gt, 2);
  const auto minus      = lib.arithmetic(OpcodeKind::Sub, std::nullopt);
  const auto functional = [&](const std::string_view name,
                              const CellValue &fn) {
    return lib.rank("std:functional", name,
                    {refTo(head), refTo(in), refTo(out), fn}, out);
  };
  EXPECT_THAT(functional("map", twice),
              ElementsAre(num(2), num(4), num(6), num(8)));
  EXPECT_THAT(functional("filter", overTwo), ElementsAre(num(3), num(4)));
  EXPECT_THAT(functional("filter", lib.arithmetic(OpcodeKind::Gt, 9)),
              testing::IsEmpty());
  // Subtraction does not commute, so the order of the fold shows.
  EXPECT_EQ(lib.value("std:functional", "fold",
                      {refTo(head), refTo(in), num(100), minus}),
            num(90));
  EXPECT_THAT(test_support::rankValues(lib.core, head, in),
              ElementsAre(num(1), num(2), num(3), num(4)));
}

TEST(LibraryRoutinesTest, ZipPairsUpToTheShorterRank) {
  Library lib;
  const DimRef a      = lib.dim("d.a");
  const DimRef b      = lib.dim("d.b");
  const DimRef out    = lib.dim("d.pairs");
  const CellRef left  = lib.rankOf({num(1), num(2), num(3)}, a);
  const CellRef right = lib.rankOf({num(10), num(20)}, b);
  const auto head =
      lib.cell("std:functional", "zip",
               {refTo(left), refTo(right), refTo(a), refTo(b), refTo(out)});
  ASSERT_TRUE(head);
  std::vector<std::pair<CellValue, CellValue>> pairs;
  for (const CellRef pair : zigzag::rank(lib.arena, *head, out))
    pairs.emplace_back(
        *lib.core.render(*lib.arena.linked(pair, a, DimVector::NEG)),
        *lib.core.render(*lib.arena.linked(pair, b, DimVector::POS)));
  EXPECT_THAT(pairs, ElementsAre(std::pair{num(1), num(10)},
                                 std::pair{num(2), num(20)}));
}

// What a native routine could not do: the function is itself a routine that
// calls the library, so map runs inside map in one run of the VM.
TEST(LibraryRoutinesTest, AFunctionMayCallTheLibraryAgain) {
  Library lib;
  const DimRef in    = lib.dim("d.in");
  const DimRef out   = lib.dim("d.out");
  const CellRef iota = *lib.entry("sys:array", "iota");
  const CellRef fold = *lib.entry("std:functional", "fold");
  const auto plus    = lib.arithmetic(OpcodeKind::Add, std::nullopt);
  // triangle(n) = fold(iota(n), +)
  const auto triangle = lib.function([&](RoutineAssembler &as) {
    const CellRef n      = as.argument();
    const CellRef answer = as.result();
    const CellRef range  = as.local();
    const CellRef made   = as.local();
    const CellRef add    = as.local();
    as.op(OpcodeKind::CreateClosure, {iota}, {range});
    as.copyRef(as.apply(range, {n}), made);
    as.copyRef(std::get<CellReference>(plus).cell, add);
    as.op(OpcodeKind::InvokeFrame,
          {fold, made, lib.core.dims().step, as.zero(), add}, {answer});
  });
  const CellRef head  = lib.rankOf({num(1), num(2), num(3), num(10)}, in);
  EXPECT_THAT(lib.rank("std:functional", "map",
                       {refTo(head), refTo(in), refTo(out), triangle}, out),
              ElementsAre(num(1), num(3), num(6), num(55)));
}

// -- std:goal's loops
// ----------------------------------------------------------

/// A function of no arguments that answers each of @p answers in turn, one
/// each time it is resumed, and then fails: with none, it only fails.
CellValue generator(Library &lib, const std::vector<std::int64_t> &answers) {
  return lib.function([&](RoutineAssembler &as) {
    const CellRef out = as.result();
    const auto done   = as.label();
    for (const std::int64_t answer : answers) {
      const auto next = as.label();
      as.op(OpcodeKind::Choice, {next.op});
      as.copyRef(as.constant(answer), out).jump(done).placeLabel(next);
    }
    as.op(OpcodeKind::Fail, {});
    as.placeLabel(done);
  });
}

TEST(LibraryRoutinesTest, EveryListsAllTheAnswersOfAGenerator) {
  Library lib;
  const auto every = [&](const CellValue &function) {
    std::vector<CellValue> values;
    for (const CellValue &box :
         lib.rank("std:goal", "every", {function}, lib.core.dims().step))
      if (const auto *ref = std::get_if<CellReference>(&box))
        values.push_back(*lib.core.render(ref->cell));
    return values;
  };
  EXPECT_THAT(every(generator(lib, {3, 1, 2})),
              ElementsAre(num(3), num(1), num(2)));
  EXPECT_THAT(every(generator(lib, {})), testing::IsEmpty());
}

TEST(LibraryRoutinesTest, IfTakesTheArmTheConditionChooses) {
  Library lib;
  const auto one   = generator(lib, {1, 2});
  const auto two   = generator(lib, {20, 30});
  const auto fails = generator(lib, {});
  const auto zero  = generator(lib, {0});
  EXPECT_EQ(lib.value("std:goal", "if", {one, two, one}), num(20));
  EXPECT_EQ(lib.value("std:goal", "if", {fails, two, one}), num(1));
  EXPECT_EQ(lib.value("std:goal", "if", {zero, two}), num(20))
      << "a condition holds when it answers, whatever it answers";
  EXPECT_FALSE(lib.cell("std:goal", "if", {fails, two}));
  EXPECT_FALSE(lib.cell("std:goal", "if", {one, fails, two}))
      << "a failing arm does not fall through to the other";
}

TEST(LibraryRoutinesTest, WhileAndUntilCountTheRoundsOfTheirBody) {
  Library lib;
  const CellRef total = lib.arena.makeScalarCell(std::int64_t{0});
  // Adds one to the cell, or fails to answer once it holds five.
  const auto step     = lib.function([&](RoutineAssembler &as) {
    const CellRef out = as.result();
    const CellRef sum = as.local();
    as.op(OpcodeKind::Add, {total, as.one()}, {sum});
    as.op(OpcodeKind::Value, {total, as.zero(), as.minusOne(), sum});
    as.copyRef(total, out);
  });
  const auto compared = [&](const OpcodeKind kind) {
    return lib.function([&](RoutineAssembler &as) {
      const CellRef out  = as.result();
      const CellRef held = as.local();
      const auto no      = as.label();
      as.op(kind, {total, as.constant(std::int64_t{5})}, {held});
      as.branchUnless(held, no);
      as.copyRef(total, out).placeLabel(no);
    });
  };
  EXPECT_EQ(lib.value("std:goal", "while", {compared(OpcodeKind::Lt), step}),
            num(5));
  EXPECT_EQ(lib.core.render(total), num(5));
  EXPECT_EQ(lib.value("std:goal", "until", {compared(OpcodeKind::Gt), step}),
            num(1));
  EXPECT_EQ(lib.value("std:goal", "while", {compared(OpcodeKind::Lt), step}),
            num(0));
}

TEST(LibraryRoutinesTest, ALoopThatNeverEndsStopsAtTheCallsBudget) {
  Library lib;
  const auto always = generator(lib, {1});
  EXPECT_THAT(lib.refusal("std:goal", "while", {always, always}),
              HasSubstr("cycle"));
}

// -- std:list in the order of a caller's rule ---------------------------------

/// The first value std:list @p name answers for the values of the rank
/// @p items under @p rule, then the next, until it has no more.
std::vector<CellValue> inOrder(Library &lib, const std::string_view name,
                               const CellValue &rule,
                               const std::vector<CellValue> &items) {
  const DimRef along    = lib.dim("d.items");
  const CellRef routine = *lib.entry("std:list", name);
  const CellRef nth     = *lib.entry("std:list", "nth");
  const CellRef head    = lib.rankOf(items, along);
  const CellRef compare = std::get<CellReference>(rule).cell;
  const auto pick       = lib.function([&](RoutineAssembler &as) {
    const CellRef place = as.argument();
    const CellRef out   = as.result();
    const CellRef list  = as.emptyList();
    const CellRef made  = as.emptyList();
    as.forEachFrom(head, along, as.one(),
                         [&](const CellRef item) { as.append(list, item); });
    as.op(OpcodeKind::InvokeFrame, {routine, compare, list}, {made});
    const CellRef found = as.local();
    as.op(OpcodeKind::InvokeFrame, {nth, place, made}, {found});
    as.copyRef(as.copyOf(found), out);
  });
  std::vector<CellValue> out;
  for (std::int64_t at = 0; at < static_cast<std::int64_t>(items.size());
       ++at) {
    const DimRef one = lib.dim("d.one");
    const auto found = lib.rank("std:functional", "map",
                                {refTo(lib.rankOf({num(at)}, one)), refTo(one),
                                 refTo(lib.dim("d.found")), pick},
                                lib.dim("d.found"));
    out.insert(out.end(), found.begin(), found.end());
  }
  return out;
}

TEST(LibraryRoutinesTest, LengthOfTermList) {
  Library lib;
  const auto one   = lib.arena.makeScalarCell(std::int64_t{1});
  const auto two   = lib.arena.makeScalarCell(std::int64_t{2});
  const auto list  = lib.stdlib.makeList({one, two});
  const auto value = lib.value("std:list", "length", {refTo(list)});
  ASSERT_TRUE(value.has_value());
  EXPECT_EQ(*value, num(2));
}

TEST(LibraryRoutinesTest, TakeOfStructuralNilIsEmpty) {
  Library lib;
  const auto nil = lib.core.vlog().makeNil();
  const auto values =
      lib.invokeValues("std:list", "take", {num(1), refTo(nil)});
  ASSERT_TRUE(values.has_value()) << values.error().message;
  EXPECT_TRUE(values->empty());
}

TEST(LibraryRoutinesTest, TermItemsAcceptsStructuralNilAndRejectsOpenTails) {
  Library lib;
  auto vlog = lib.core.vlog();

  const auto nil     = vlog.makeNil();
  const auto one     = lib.arena.makeScalarCell(std::int64_t{1});
  const auto bracket = lib.arena.makeCell("[]");
  const auto list    = lib.stdlib.makeList({one, bracket});
  const auto values  = lib.invokeValues("std:term", "items", {refTo(list)});
  ASSERT_TRUE(values.has_value()) << values.error().message;
  ASSERT_EQ(values->size(), 2u);
  const auto *first  = std::get_if<CellReference>(&(*values)[0]);
  const auto *second = std::get_if<CellReference>(&(*values)[1]);
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);
  EXPECT_EQ(lib.core.render(first->cell), num(1));
  EXPECT_EQ(lib.core.render(second->cell), CellValue{std::string{"[]"}});
  EXPECT_EQ(second->cell, bracket);
  EXPECT_FALSE(vlog.isNil(second->cell));

  const auto empty = lib.invokeValues("std:term", "items", {refTo(nil)});
  ASSERT_TRUE(empty.has_value()) << empty.error().message;
  EXPECT_TRUE(empty->empty());

  const auto open =
      vlog.makeTerm(".", {lib.arena.makeScalarCell(std::int64_t{1}),
                          lib.stdlib.makeVar("Tail")});
  const auto refused = lib.invokeValues("std:term", "items", {refTo(open)});
  EXPECT_FALSE(refused.has_value());
}

TEST(LibraryRoutinesTest, SortTakesAnyCompareRuleAndKeepsEqualsInOrder) {
  Library lib;
  const auto rising  = lib.arithmetic(OpcodeKind::Sub, std::nullopt);
  const auto falling = lib.function([](RoutineAssembler &as) {
    const CellRef a   = as.argument();
    const CellRef b   = as.argument();
    const CellRef out = as.result();
    const CellRef raw = as.local();
    as.op(OpcodeKind::Sub, {b, a}, {raw});
    as.op(OpcodeKind::BoxScalar, {raw}, {out});
  });
  const std::vector<CellValue> items{num(3), num(1), num(2), num(5), num(4)};
  EXPECT_THAT(inOrder(lib, "sort", rising, items),
              ElementsAre(num(1), num(2), num(3), num(4), num(5)));
  EXPECT_THAT(inOrder(lib, "sort", falling, items),
              ElementsAre(num(5), num(4), num(3), num(2), num(1)));
  // Even before odd, and each as it came.
  const auto parity = lib.function([](RoutineAssembler &as) {
    const CellRef a   = as.argument();
    const CellRef b   = as.argument();
    const CellRef out = as.result();
    const CellRef x   = as.local();
    const CellRef y   = as.local();
    as.op(OpcodeKind::Mod, {a, as.constant(std::int64_t{2})}, {x});
    as.op(OpcodeKind::Mod, {b, as.constant(std::int64_t{2})}, {y});
    as.op(OpcodeKind::Sub, {x, y}, {x});
    as.op(OpcodeKind::BoxScalar, {x}, {out});
  });
  EXPECT_THAT(inOrder(lib, "sort", parity, items),
              ElementsAre(num(2), num(4), num(3), num(1), num(5)));
}

/// What the rule @p module exports as `compare` says of @p a and @p b.
std::int64_t ruled(Library &lib, const std::string_view module,
                   const CellValue &a, const CellValue &b) {
  const auto order = lib.value(module, "compare", {a, b});
  EXPECT_TRUE(order && std::holds_alternative<std::int64_t>(*order));
  return order ? std::get<std::int64_t>(*order) : 99;
}

TEST(LibraryRoutinesTest, EachLanguagesOrderIsItsOwnFunction) {
  Library lib;
  const CellValue ten{std::string{"10"}};
  const CellValue nine{std::string{"9"}};
  // VQL reads the number a text spells beside a number; Prolog puts every
  // number before every text. Neither is known to the sort, or to the other.
  EXPECT_EQ(ruled(lib, "std:vql", ten, num(9)), 1);
  EXPECT_EQ(ruled(lib, "std:vql", num(9), ten), -1);
  EXPECT_EQ(ruled(lib, "std:vql", ten, nine), -1);
  EXPECT_EQ(ruled(lib, "std:vql", num(9), nine), 0);
  EXPECT_EQ(ruled(lib, "std:logic", nine, num(10)), 1);
  EXPECT_EQ(ruled(lib, "std:logic", num(10), nine), -1);
  EXPECT_EQ(ruled(lib, "std:logic", CellValue{1.0}, num(1)), -1);
  EXPECT_EQ(ruled(lib, "std:logic", num(1), num(1)), 0);
}

} // namespace
