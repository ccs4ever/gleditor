/**
 * @file function_wrappers_test.cpp
 * @brief std:contract, std:pipeline and std:memoize as functions that wrap a
 *        function: a condition, a preprocessing step or a memory of answers a
 *        program in any language can put on a function of its own.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <expected>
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
using namespace zigzag::vortex;
namespace abi = zigzag::vortex::abi;

CellValue num(const std::int64_t n) { return CellValue{n}; }
CellValue text(const std::string_view words) {
  return CellValue{std::string{words}};
}
CellValue refTo(const CellRef cell) {
  return CellValue{CellReference{.cell = cell}};
}

struct Wrappers : test_support::AbiFixture {
  using AbiFixture::AbiFixture;

  /// The routine @p body writes as a function value.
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

  /// fn(x) = x op operand, counting its calls in @p calls.
  CellValue counting(const OpcodeKind kind, const std::int64_t operand) {
    return function([&](RoutineAssembler &as) {
      const CellRef x   = as.argument();
      const CellRef out = as.result();
      const CellRef raw = as.local();
      as.op(OpcodeKind::Add, {calls, as.one()}, {calls});
      as.op(kind, {x, as.constant(operand)}, {raw});
      as.op(OpcodeKind::BoxScalar, {raw}, {out});
    });
  }
  CellValue called() { return *core.render(calls); }

  /// The one cell the library function answers.
  CellValue made(const std::string_view path, const std::string_view name,
                 const std::vector<CellValue> &args) {
    const auto answer = invoke(path, name, args);
    if (!answer || answer->size() != 1) {
      ADD_FAILURE() << path << ' ' << name << ": "
                    << (answer ? "no answer" : answer.error().message);
      return CellValue{};
    }
    return answer->front();
  }
  /// What @p fn answers for each of @p items, or why the run stopped.
  std::expected<std::vector<CellValue>, std::string>
  each(const CellValue &fn, const std::vector<CellValue> &items) {
    const DimRef from = core.findOrMintDimension("d.from");
    const DimRef to   = core.findOrMintDimension("d.to");
    std::vector<std::string> texts;
    texts.reserve(4);
    std::vector<abi::Value> values;
    for (const auto &arg : {refTo(*test_support::makeRank(core, items, from)),
                            refTo(from), refTo(to), fn})
      values.push_back(*toValue(arg, texts));
    const auto callee = callable("std:functional", "map");
    auto scope        = context->beginScope({});
    const auto done =
        context->invoke(*scope, abi::CallRequest{.callee       = *callee,
                                                 .positional   = values,
                                                 .named        = {},
                                                 .budget       = {},
                                                 .cancellation = {}});
    for (const auto &value : values)
      std::ignore = context->release(std::get<abi::Reference>(value).target);
    std::expected<std::vector<CellValue>, std::string> out;
    // Read before the scope ends: the rank is a cell of the scope.
    if (const auto *failed = std::get_if<abi::Failed>(&done.outcome))
      out = std::unexpected(failed->fault.message);
    else if (const auto *returned = std::get_if<abi::Returned>(&done.outcome))
      out = test_support::rankValues(
          core,
          std::get<CellReference>(cellValue(returned->values.front())).cell,
          to);
    std::ignore = scope->end(abi::ScopeEnd::Commit);
    return out;
  }

  CellRef calls = zigzag::vortex::makeValueCell(arena, num(0));
};

// -- std:memoize --------------------------------------------------------------

TEST(FunctionWrappersTest, AMemoizedFunctionRunsOncePerArgument) {
  Wrappers w;
  const auto triple = w.counting(OpcodeKind::Mul, 3);
  const auto memo   = w.made("std:memoize", "memoize", {triple});
  EXPECT_THAT(*w.each(memo, {num(2), num(5), num(2), num(5), num(2)}),
              ElementsAre(num(6), num(15), num(6), num(15), num(6)));
  EXPECT_EQ(w.called(), num(2));
  EXPECT_THAT(*w.each(memo, {num(5)}), ElementsAre(num(15)));
  EXPECT_EQ(w.called(), num(2)) << "it remembers across runs";
  // A float and a text are other arguments than the integer.
  EXPECT_THAT(*w.each(memo, {CellValue{2.0}}), ElementsAre(CellValue{6.0}));
  EXPECT_EQ(w.called(), num(3));
}

TEST(FunctionWrappersTest, ATableForgetsTheAnswerUsedLongestAgo) {
  Wrappers w;
  const auto table = w.made("std:memoize", "table", {num(2)});
  const auto memo  = w.made("std:memoize", "memoize_in",
                            {table, w.counting(OpcodeKind::Add, 1)});
  const auto size  = [&] {
    return *w.core.render(
        std::get<CellReference>(w.made("std:memoize", "size", {table})).cell);
  };
  EXPECT_EQ(size(), num(0));
  ASSERT_TRUE(w.each(memo, {num(1), num(2), num(1), num(3)}));
  EXPECT_EQ(w.called(), num(3));
  EXPECT_EQ(size(), num(2));
  ASSERT_TRUE(w.each(memo, {num(1), num(3)}));
  EXPECT_EQ(w.called(), num(3)) << "2 was the one to go";
  ASSERT_TRUE(w.each(memo, {num(2)}));
  EXPECT_EQ(w.called(), num(4));
  w.made("std:memoize", "forget", {table});
  EXPECT_EQ(size(), num(0));
  ASSERT_TRUE(w.each(memo, {num(2)}));
  EXPECT_EQ(w.called(), num(5));
  EXPECT_FALSE(w.invoke("std:memoize", "table", {num(0)}));
}

TEST(FunctionWrappersTest, ATableComparesByAnyLanguagesRule) {
  Wrappers w;
  // To VQL the text "2" and the number 2 are equal.
  const auto rule = [&] {
    const auto entry = *w.entry("std:vql", "compare");
    return w.function([&](RoutineAssembler &as) {
      const CellRef a   = as.argument();
      const CellRef b   = as.argument();
      const CellRef out = as.result();
      as.op(OpcodeKind::InvokeFrame, {entry, a, b}, {out});
    });
  }();
  const auto table = w.made("std:memoize", "table", {num(10)});
  const auto memo  = w.made("std:memoize", "memoize_by",
                            {rule, table, w.counting(OpcodeKind::Add, 1)});
  EXPECT_THAT(*w.each(memo, {num(2), text("2")}), ElementsAre(num(3), num(3)));
  EXPECT_EQ(w.called(), num(1));
}

// -- std:contract -------------------------------------------------------------

TEST(FunctionWrappersTest, AConditionRunsBeforeOrAfterTheFunction) {
  Wrappers w;
  const auto positive = w.function([](RoutineAssembler &as) {
    const CellRef x    = as.argument();
    const CellRef out  = as.result();
    const CellRef test = as.local();
    as.op(OpcodeKind::Gt, {x, as.zero()}, {test});
    as.op(OpcodeKind::BoxScalar, {test}, {out});
  });
  const auto less     = w.counting(OpcodeKind::Sub, 3);
  const auto guarded =
      w.made("std:contract", "requires",
             {positive, text("a positive number, please"), less});
  EXPECT_THAT(*w.each(guarded, {num(5), num(1)}), ElementsAre(num(2), num(-2)));
  EXPECT_THAT(w.each(guarded, {num(0)}).error(),
              HasSubstr("a positive number, please"));
  EXPECT_EQ(w.called(), num(2))
      << "the function is not run when it does not hold";

  const auto checked =
      w.made("std:contract", "ensures",
             {positive, text("the answer fell to zero"), less});
  EXPECT_THAT(*w.each(checked, {num(5)}), ElementsAre(num(2)));
  EXPECT_THAT(w.each(checked, {num(3)}).error(),
              HasSubstr("the answer fell to zero"));

  // ensures_of is told the answer and what it was called with.
  const auto below = w.function([](RoutineAssembler &as) {
    const CellRef answer = as.argument();
    const CellRef given  = as.argument();
    const CellRef out    = as.result();
    const CellRef test   = as.local();
    as.op(OpcodeKind::Lt, {answer, given}, {test});
    as.op(OpcodeKind::BoxScalar, {test}, {out});
  });
  EXPECT_THAT(*w.each(w.made("std:contract", "ensures_of",
                             {below, text("not below"), less}),
                      {num(5)}),
              ElementsAre(num(2)));
  EXPECT_THAT(
      w.each(w.made("std:contract", "ensures_of",
                    {below, text("not below"), w.counting(OpcodeKind::Add, 0)}),
             {num(5)})
          .error(),
      HasSubstr("not below"));
  EXPECT_EQ(*w.core.render(
                std::get<CellReference>(w.made("std:contract", "check",
                                               {positive, text("no"), num(4)}))
                    .cell),
            num(4));
  EXPECT_FALSE(
      w.invoke("std:contract", "check", {positive, text("no"), num(-4)}));
}

// -- std:pipeline -------------------------------------------------------------

TEST(FunctionWrappersTest, AStageRunsBeforeAnArgumentOrAfterTheAnswer) {
  Wrappers w;
  const auto plusOne = w.counting(OpcodeKind::Add, 1);
  const auto twice   = w.counting(OpcodeKind::Mul, 2);
  EXPECT_THAT(
      *w.each(w.made("std:pipeline", "before", {num(0), plusOne, twice}),
              {num(3)}),
      ElementsAre(num(8)));
  EXPECT_THAT(
      *w.each(w.made("std:pipeline", "after", {plusOne, twice}), {num(3)}),
      ElementsAre(num(7)));
  EXPECT_THAT(w.each(w.made("std:pipeline", "before", {num(1), plusOne, twice}),
                     {num(3)})
                  .error(),
              HasSubstr("no argument at that position"))
      << "a position counts from 0, so 1 is past the only argument";
  EXPECT_THAT(
      w.each(w.made("std:pipeline", "before", {num(-1), plusOne, twice}),
             {num(3)})
          .error(),
      HasSubstr("no argument at that position"));
  // One wrapper is a function, so another goes around it.
  const auto both = w.made(
      "std:pipeline", "after",
      {plusOne,
       w.made("std:memoize", "memoize",
              {w.made("std:pipeline", "before", {num(0), plusOne, twice})})});
  EXPECT_THAT(*w.each(both, {num(3), num(3)}), ElementsAre(num(9), num(9)));
}

TEST(FunctionWrappersTest, ATableOutlivesTheCellsACallLeavesBehind) {
  // The context drops the cells no root reaches after every so many; what a
  // held function remembers is reached from it.
  Wrappers w;
  const DimRef held = w.core.findOrMintDimension("d.held");
  zigzag::expectWritten(w.arena.link(
      w.core.home(), held, zigzag::DimVector::POS,
      std::get<CellReference>(
          w.made("std:memoize", "memoize", {w.counting(OpcodeKind::Mul, 3)}))
          .cell));
  zigzag::expectWritten(w.arena.link(w.core.home(),
                                     w.core.findOrMintDimension("d.counted"),
                                     zigzag::DimVector::POS, w.calls));
  std::vector<CellValue> items;
  for (int i = 0; i < 100; ++i) items.push_back(num(i % 10));
  const auto counted = [&] {
    return *w.core.render(
        *w.arena.linked(w.core.home(), w.core.findOrMintDimension("d.counted"),
                        zigzag::DimVector::POS));
  };
  for (int round = 0; round < 20; ++round) {
    const auto memo =
        *w.arena.linked(w.core.home(), held, zigzag::DimVector::POS);
    const auto answers = w.each(refTo(memo), items);
    ASSERT_TRUE(answers) << answers.error();
    ASSERT_EQ(answers->size(), 100U);
    EXPECT_EQ(answers->back(), num(27));
  }
  EXPECT_EQ(counted(), num(10));
}

} // namespace
