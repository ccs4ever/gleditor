// P5 std:shape: thin Vortex wrappers over ShapeHolds, the one run-time shape
// predicate. Each test runs the wrapper beside the opcode it wraps and holds
// the two to the same answer, the same refusal and the same per-rule cycle
// charge, so a wrapper that grew predicate logic of its own would disagree.
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/vortex/shape_cells.hpp"
#include "common/xanadu/vortex/shape_limits.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace {

using namespace xanadu::vql;
using namespace zigzag::vortex;
using testing::HasSubstr;
using zigzag::CellRef;
using zigzag::DimVector;
using zigzag::vortex::CellValue;
using zigzag::vortex::OpcodeKind;

/// How many cycles a wrapper spends before ShapeHolds runs: its entry Nop and
/// the CellOfInt that turns the candidate number into a cell reference.
constexpr std::uint64_t holdsPrologue = 3;

/// Items a, b, c, d hang off home on d.items; a, c and d are tagged red, b
/// blue, and only b's tag has a d.sub neighbour.
struct StdShapeTest : testing::Test {
  test_support::AbiFixture abi;
  zigzag::ArenaManifold &arena     = abi.arena;
  zigzag::vortex::VortexCore &core = abi.core;
  zigzag::vortex::VortexVM &vm     = abi.vm;
  VQLEngine engine{core};
  zigzag::vortex::VortexStdLib &stdlib = abi.stdlib;
  zigzag::DimRef items                 = engine.resolveDimension("d.items");
  zigzag::DimRef tag                   = engine.resolveDimension("d.tag");
  zigzag::DimRef sub                   = engine.resolveDimension("d.sub");
  CellRef a{arena.makeCell("a")};
  CellRef b{arena.makeCell("b")};
  CellRef c{arena.makeCell("c")};
  CellRef d{arena.makeCell("d")};
  ShapeLimits limits{};

  void SetUp() override {
    ASSERT_TRUE(arena.link(core.home(), items, DimVector::POS, a));
    ASSERT_TRUE(arena.link(a, items, DimVector::POS, b));
    ASSERT_TRUE(arena.link(b, items, DimVector::POS, c));
    ASSERT_TRUE(arena.link(c, items, DimVector::POS, d));
    for (const auto [owner, text] :
         {std::pair{a, "red"}, {b, "blue"}, {c, "red"}, {d, "red"}})
      ASSERT_TRUE(arena.link(owner, tag, DimVector::POS, arena.makeCell(text)));
    ASSERT_TRUE(arena.link(*arena.linked(b, tag, DimVector::POS), sub,
                           DimVector::POS, arena.makeCell("s")));
  }

  [[nodiscard]] ShapeDimensions shapeDims() const {
    return findShapeDimensions(core).value_or(ShapeDimensions{});
  }

  CellRef handleOf(const std::string &query) {
    const auto result = engine.tryExecute(query);
    EXPECT_TRUE(result.has_value())
        << query << ": " << (result ? "" : result.error().message);
    if (!result || result->size() != 1) return zigzag::noCell;
    return result->front();
  }

  static std::int64_t number(const std::uint64_t cell) {
    return static_cast<std::int64_t>(cell);
  }

  /// The ceilings as the routines take them, in their parameter order.
  [[nodiscard]] std::vector<CellValue> ceilings() const {
    return {number(limits.maxRules), number(limits.maxDepth),
            number(limits.maxPathSteps)};
  }

  /// The opcode itself, minted as the compiler emits it: the oracle.
  struct Direct {
    zigzag::vortex::ExecutionResult execution;
    std::optional<bool> holds;
    std::uint64_t cycles{};
  };
  Direct direct(const CellRef candidate, const CellRef handle,
                const std::size_t maxCycles = 1000) {
    const auto out = arena.makeCell();
    const auto op  = vm.mintOpcode(OpcodeKind::ShapeHolds);
    core.bindInput(op, candidate);
    core.bindInput(op, handle);
    for (const auto operand : {number(limits.maxRules), number(limits.maxDepth),
                               number(limits.maxPathSteps)})
      core.bindInput(op, arena.makeScalarCell(operand));
    core.bindOutput(op, out);
    const auto before = vm.totalCycles();
    Direct answer{.execution = vm.run(vm.spawnCursor(op), maxCycles),
                  .holds     = {}};
    answer.cycles = vm.totalCycles() - before;
    if (answer.execution.success)
      if (const auto value = core.render(out))
        if (const auto *flag = std::get_if<bool>(&*value)) answer.holds = *flag;
    return answer;
  }

  /// One run of a std:shape routine under @p maxCycles, with its outputs.
  struct Routine {
    zigzag::vortex::ExecutionResult execution;
    std::vector<CellValue> outputs;
    std::uint64_t cycles{};
  };
  Routine routine(const std::string &symbol, const std::vector<CellValue> &args,
                  const std::size_t maxCycles = 1000) {
    const auto entry = abi.entry("std:shape", symbol);
    EXPECT_TRUE(entry.has_value()) << symbol;
    if (!entry) return {};
    const auto wings = stdlib.wingParameters(*entry);
    EXPECT_TRUE(wings.has_value()) << symbol;
    if (!wings) return {};
    const auto inputs = wings->inputs;
    EXPECT_EQ(inputs.size(), args.size()) << symbol;
    for (std::size_t at = 0; at < std::min(inputs.size(), args.size()); ++at)
      core.writeValue(inputs[at], 0, std::nullopt, args[at]);
    const auto before = vm.totalCycles();
    const auto cursor = vm.spawnCursor(*entry);
    Routine ran{.execution = vm.run(cursor, maxCycles)};
    // A run stopped inside first's loop leaves its iterator owning the VM's
    // one stream cursor; retiring the cursor frees it for the next run.
    vm.setCursorOpcode(cursor, std::nullopt);
    ran.cycles = vm.totalCycles() - before;
    if (ran.execution.success)
      for (const auto out : wings->outputs)
        ran.outputs.push_back(core.render(out).value());
    return ran;
  }

  Routine holds(const CellRef candidate, const CellValue &handle,
                const std::size_t maxCycles = 1000) {
    std::vector<CellValue> args{number(candidate), handle};
    for (auto &limit : ceilings()) args.push_back(limit);
    return routine("holds", args, maxCycles);
  }

  Routine first(const CellRef anchor, const CellValue &handle,
                const std::size_t maxCycles = 1000) {
    std::vector<CellValue> args{number(anchor), number(items), std::int64_t{1},
                                handle};
    for (auto &limit : ceilings()) args.push_back(limit);
    return routine("first", args, maxCycles);
  }

  /// The candidates a to d, in rank order, for which the opcode answers true.
  std::vector<CellRef> holders(const CellRef handle) {
    std::vector<CellRef> held;
    for (const CellRef item : {a, b, c, d}) {
      const auto answer = direct(item, handle);
      EXPECT_TRUE(answer.execution.success) << answer.execution.errorMessage;
      if (answer.holds == true) held.push_back(item);
    }
    return held;
  }
};

constexpr const char *corpus[] = {
    "let $s := { +d.tag } return $s",
    "let $s := { +d.tag: \"red\" } return $s",
    "let $s := { !d.sub } return $s",
    "let $s := { +d.tag: { +d.sub } } return $s",
    "let $s := { +d.tag: { !d.sub } } return $s",
    "let $in := { +d.sub }; let $s := { +d.tag: $in } return $s",
    "let $s := { !*, +d.tag, ~d.items, +d.items } return $s",
};

TEST_F(StdShapeTest, TheModuleIsRegisteredWithItsWrappers) {
  EXPECT_TRUE(abi.has("std:shape"));
  EXPECT_TRUE(abi.has("std:shape", "holds"));
  EXPECT_TRUE(abi.has("std:shape", "first"));
  EXPECT_THAT(stdlib.symbolsInModule("std:shape"),
              testing::UnorderedElementsAre("holds", "first"));
}

TEST_F(StdShapeTest, HoldsGivesTheAnswersOfTheOpcode) {
  for (const char *query : corpus) {
    SCOPED_TRACE(query);
    const auto handle = handleOf(query);
    for (const CellRef item : {a, b, c, d}) {
      const auto want = direct(item, handle);
      const auto got  = holds(item, number(handle));
      ASSERT_TRUE(want.execution.success) << want.execution.errorMessage;
      ASSERT_TRUE(got.execution.success) << got.execution.errorMessage;
      ASSERT_EQ(got.outputs.size(), 1u);
      EXPECT_EQ(got.outputs.front(), CellValue{*want.holds});
    }
  }
}

TEST_F(StdShapeTest, HoldsIsCallableThroughTheHostStdlibCall) {
  const auto handle = handleOf("let $s := { +d.tag: { +d.sub } } return $s");
  const auto answer =
      abi.call("std:shape", "holds",
               {number(b), number(handle), number(limits.maxRules),
                number(limits.maxDepth), number(limits.maxPathSteps)});
  ASSERT_EQ(answer.size(), 1u);
  EXPECT_EQ(answer.front(), CellValue{true});
}

TEST_F(StdShapeTest, FirstFindsWhatTheOpcodeFirstAccepts) {
  for (const char *query : corpus) {
    SCOPED_TRACE(query);
    const auto handle = handleOf(query);
    const auto held   = holders(handle);
    // Walk every anchor: home, then each item, so each suffix of the rank is
    // searched and an empty one reports not found.
    std::vector<CellRef> anchors{core.home(), a, b, c, d};
    for (const CellRef anchor : anchors) {
      const auto got = first(anchor, number(handle));
      ASSERT_TRUE(got.execution.success) << got.execution.errorMessage;
      ASSERT_EQ(got.outputs.size(), 2u);
      const auto after = std::ranges::find(anchors, anchor);
      std::optional<CellRef> want;
      for (const CellRef item : held)
        if (std::ranges::find(after, anchors.end(), item) != anchors.end() &&
            item != anchor) {
          want = item;
          break;
        }
      EXPECT_EQ(got.outputs[0], CellValue{want.has_value()});
      if (want) EXPECT_EQ(got.outputs[1], CellValue{number(*want)});
    }
  }
}

TEST_F(StdShapeTest, EveryRuleReadStillCostsACycleThroughHolds) {
  for (const std::size_t count : {1u, 4u, 16u, 64u}) {
    std::string rules;
    for (std::size_t at = 0; at < count; ++at)
      rules += (at == 0 ? "+d.r" : ", +d.r") + std::to_string(at);
    const auto handle = handleOf("let $s := { " + rules + " } return $s");
    const auto want   = direct(a, handle);
    const auto got    = holds(a, number(handle));
    ASSERT_TRUE(want.execution.success && got.execution.success);
    EXPECT_EQ(want.cycles, 1 + count);
    EXPECT_EQ(got.cycles, want.cycles + holdsPrologue);
  }
}

TEST_F(StdShapeTest, AFuelLimitStopsAWrappedShapeByTheUsualExhaustion) {
  std::string rules;
  for (std::size_t at = 0; at < 200; ++at)
    rules += (at == 0 ? "+d.r" : ", +d.r") + std::to_string(at);
  const auto handle = handleOf("let $s := { " + rules + " } return $s");
  const auto spent  = holds(a, number(handle), 50);
  EXPECT_FALSE(spent.execution.success);
  EXPECT_EQ(spent.execution.errorMessage, "Exceeded max cycles");
  EXPECT_LE(spent.cycles, 50u);
  EXPECT_TRUE(holds(a, number(handle), 300).execution.success);
}

TEST_F(StdShapeTest, FirstChargesEachCandidatesRulesAndIsStoppedByFuel) {
  const auto handle = handleOf("let $s := { +d.sub } return $s");
  // Only b's tag has d.sub, and a is not a holder, so a loop that reads rules
  // for a, b and c spends at least what three opcodes would.
  const auto spent = first(core.home(), number(handle), 3);
  EXPECT_FALSE(spent.execution.success);
  EXPECT_EQ(spent.execution.errorMessage, "Exceeded max cycles");
  const auto each = direct(a, handle).cycles;
  const auto got  = first(core.home(), number(handle));
  ASSERT_TRUE(got.execution.success) << got.execution.errorMessage;
  EXPECT_GE(got.cycles, 4 * each);
}

TEST_F(StdShapeTest, AnUnmarkedNumberIsRefusedAsNotAShapeHandle) {
  static_cast<void>(handleOf("let $s := { +d.tag } return $s"));
  const auto path = handleOf("let $p := /+d.items; return $p");
  for (const CellValue &bad :
       {CellValue{number(b)}, CellValue{number(1ull << 30)},
        CellValue{number(path)}}) {
    const auto got = holds(a, bad);
    EXPECT_FALSE(got.execution.success);
    EXPECT_THAT(got.execution.errorMessage, HasSubstr("not a shape handle"));
    const auto walk = first(core.home(), bad);
    EXPECT_FALSE(walk.execution.success);
    EXPECT_THAT(walk.execution.errorMessage, HasSubstr("not a shape handle"));
  }
}

TEST_F(StdShapeTest, AStaleWitnessRefusesByNameThroughTheWrappers) {
  const auto handle  = handleOf("let $s := { +d.tag } return $s");
  const auto witness = *arena.linked(handle, shapeDims().epoch, DimVector::POS);
  ASSERT_TRUE(arena.setValueBits(witness, xanadu::ValueKind::Int64, 12345));
  const auto want = direct(a, handle);
  const auto got  = holds(a, number(handle));
  EXPECT_FALSE(got.execution.success);
  EXPECT_THAT(got.execution.errorMessage,
              HasSubstr("released and its number reused"));
  EXPECT_EQ(got.execution.errorMessage, want.execution.errorMessage);
  const auto walk = first(core.home(), number(handle));
  EXPECT_FALSE(walk.execution.success);
  EXPECT_THAT(walk.execution.errorMessage,
              HasSubstr("released and its number reused"));
}

TEST_F(StdShapeTest, AHandleWithoutAWitnessRefusesThroughTheWrappers) {
  const auto handle = handleOf("let $s := { +d.tag } return $s");
  ASSERT_TRUE(
      arena.unlink(handle, shapeDims().epoch, DimVector::POS).has_value());
  EXPECT_THAT(holds(a, number(handle)).execution.errorMessage,
              HasSubstr("no epoch witness"));
}

TEST_F(StdShapeTest, ACandidateThatNamesNoCellIsRefusedNotAnsweredFalse) {
  const auto handle = handleOf("let $s := { +d.tag } return $s");
  const auto got    = holds(1ull << 30, number(handle));
  EXPECT_FALSE(got.execution.success);
  EXPECT_THAT(got.execution.errorMessage, HasSubstr("not a cell reference"));
}

TEST_F(StdShapeTest, AComposedShapeWorksThroughTheWrappersAndSharesItsInner) {
  const auto literal = handleOf("let $s := { +d.tag: { +d.sub } } return $s");
  const auto composed =
      handleOf("let $in := { +d.sub }; let $s := { +d.tag: $in } return $s");
  const auto nested =
      nestedShapeOf(arena, shapeDims(),
                    *arena.linked(composed, shapeDims().rule, DimVector::POS));
  ASSERT_TRUE(nested.has_value());
  // The composed rule reads the inner shape through a box, not a copy.
  EXPECT_TRUE(nested->box.has_value());
  const auto inner = nested->shape;
  for (const CellRef item : {a, b, c, d}) {
    const auto copy   = holds(item, number(literal));
    const auto shared = holds(item, number(composed));
    ASSERT_TRUE(copy.execution.success && shared.execution.success);
    EXPECT_EQ(shared.outputs, copy.outputs);
    EXPECT_EQ(shared.outputs.front(), CellValue{*direct(item, composed).holds});
    EXPECT_EQ(shared.cycles, direct(item, composed).cycles + holdsPrologue);
  }
  const auto found = first(core.home(), number(composed));
  ASSERT_TRUE(found.execution.success) << found.execution.errorMessage;
  EXPECT_EQ(found.outputs.front(), CellValue{true});
  EXPECT_EQ(found.outputs.back(), CellValue{number(b)});
  // A stale witness on the inner shape refuses through the wrapper too.
  const auto witness = *arena.linked(inner, shapeDims().epoch, DimVector::POS);
  ASSERT_TRUE(arena.setValueBits(witness, xanadu::ValueKind::Int64, 12345));
  EXPECT_THAT(holds(b, number(composed)).execution.errorMessage,
              HasSubstr("nested in a handle"));
}

} // namespace
