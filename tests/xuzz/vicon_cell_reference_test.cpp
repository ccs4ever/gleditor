/**
 * @file vicon_cell_reference_test.cpp
 * @brief Card F4 of design/projects/vortex-operand-references-frontends.md:
 *        a std:goal generator that yields cells yields references, and a cell
 *        never crosses the host boundary as the number it happens to have.
 *
 * What would have been caught before F4: the #GOAL_ host routines read their
 * operands with toInt64 and answered a list of cell numbers as Int64, so a
 * generator over a rank gave integers, an integer equal to a cell's number
 * was accepted as that cell, and Driver::render kept its own "#N" spelling.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <variant>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/microversion.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vicon/driver.hpp"
#include "common/xanadu/vortex/result_text.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace {

using namespace zigzag;
using namespace zigzag::vortex;

struct Harness {
  zigzag::vortex::abi::ContextBase over;
  test_support::AbiFixture abi;
  ArenaManifold &arena = abi.arena;
  VortexCore &core     = abi.core;
  VortexVM &vm         = abi.vm;
  VortexStdLib &stdlib = abi.stdlib;

  explicit Harness(const Manifold *base = nullptr)
      : over{.manifold = base, .reader = nullptr, .setup = {}},
        abi({}, base != nullptr ? &over : nullptr) {}

  CellValue reference(const CellRef cell) {
    return CellReference{.cell = cell};
  }

  /// A generator over two cells: Choice (alternative: the second produce)
  /// then the first produce. Each produce copies a reference cell into `out`
  /// and suspends on the halt op, as a vicon produce does.
  struct Generator {
    CellRef entry;
    CellRef out;
  };
  Generator yieldsCells(const CellRef first, const CellRef second) {
    const CellRef out  = arena.makeCell();
    const auto produce = [&](const CellRef cell) {
      const CellRef value   = core.makeReference(cell).value();
      const CellRef prod    = vm.mintOpcode(OpcodeKind::Value, "#TEST_YIELD");
      const CellRef suspend = vm.mintOpcode(OpcodeKind::Jump, "#TEST_SUSPEND");
      const CellRef zero    = arena.makeScalarCell(std::int64_t{0});
      const CellRef negOne  = arena.makeScalarCell(std::int64_t{-1});
      core.bindInput(prod, out);
      core.bindInput(prod, zero);
      core.bindInput(prod, negOne);
      core.bindInput(prod, value);
      core.bindInput(suspend, stdlib.goalHaltOp());
      EXPECT_TRUE(arena.link(prod, core.dims().spin, DimVector::POS, suspend));
      return prod;
    };
    const CellRef a      = produce(first);
    const CellRef b      = produce(second);
    const CellRef choice = vm.mintOpcode(OpcodeKind::Choice, "#TEST_ALT");
    core.bindInput(choice, b);
    EXPECT_TRUE(arena.link(choice, core.dims().spin, DimVector::POS, a));
    return {choice, out};
  }
};

// A generator that yields cells yields references, on the first answer and on
// every answer reached by backtracking into a Choice.
TEST(ViconCellReferenceTest,
     AGeneratorOverCellsYieldsReferencesThroughBacktracking) {
  Harness h;
  const CellRef alpha = h.arena.makeCell("alpha");
  const CellRef beta  = h.arena.makeCell("beta");
  const auto gen      = h.yieldsCells(alpha, beta);

  const auto values =
      h.stdlib.goalResults(gen.entry, gen.out, h.stdlib.goalHaltOp());
  ASSERT_EQ(values.size(), 2U);
  EXPECT_EQ(values[0], h.reference(alpha));
  EXPECT_EQ(values[1], h.reference(beta));

  // The same generator, resumed one answer at a time as the driver does:
  // Fail then Choice must keep the distinction.
  const auto cursor =
      h.stdlib.goalProduce(gen.entry, h.stdlib.goalHaltOp(), "f4");
  ASSERT_TRUE(cursor.has_value());
  EXPECT_EQ(h.core.render(gen.out),
            std::optional<CellValue>{h.reference(alpha)});
  ASSERT_TRUE(
      h.stdlib.goalResume(*cursor, h.stdlib.goalFailOp(), h.stdlib.goalHaltOp())
          .has_value());
  EXPECT_EQ(h.core.render(gen.out),
            std::optional<CellValue>{h.reference(beta)});
  EXPECT_FALSE(
      h.stdlib.goalResume(*cursor, h.stdlib.goalFailOp(), h.stdlib.goalHaltOp())
          .has_value());
}

// !x yields the cells of a rank. They come back as references in a list.
TEST(ViconCellReferenceTest, BangYieldsEachCellOfARankAsAReference) {
  Harness h;
  const CellRef a = h.arena.makeCell("a");
  const CellRef b = h.arena.makeCell("b");
  const CellRef c = h.arena.makeCell("c");
  ASSERT_TRUE(h.arena.link(a, h.core.dims().step, DimVector::POS, b));
  ASSERT_TRUE(h.arena.link(b, h.core.dims().step, DimVector::POS, c));

  const auto answer = h.abi.call("std:goal", "bang", {h.reference(a)});
  ASSERT_EQ(answer.size(), 1U);
  const auto *head = std::get_if<CellReference>(&answer.front());
  ASSERT_NE(head, nullptr) << "the list head crossed as a number";
  const auto items =
      test_support::rankValues(h.core, head->cell, h.core.dims().step);
  ASSERT_EQ(items.size(), 3U);
  const std::array<CellRef, 3> expected{a, b, c};
  for (std::size_t i = 0; i < items.size(); ++i) {
    EXPECT_EQ(items[i], h.reference(expected[i])) << "element " << i;
  }
}

// The number that equals a cell's address is not that cell.
TEST(ViconCellReferenceTest, AnIntegerEqualToACellNumberNamesNoCell) {
  Harness h;
  const CellRef a = h.arena.makeCell("a");
  const CellRef b = h.arena.makeCell("b");
  ASSERT_TRUE(h.arena.link(a, h.core.dims().step, DimVector::POS, b));

  EXPECT_TRUE(
      h.abi.call("std:goal", "bang", {static_cast<std::int64_t>(a)}).empty());
  const auto gen = h.yieldsCells(a, b);
  EXPECT_TRUE(
      h.abi
          .call("std:goal", "every",
                {static_cast<std::int64_t>(gen.entry), h.reference(gen.out)})
          .empty());
  const auto every = h.abi.call("std:goal", "every",
                                {h.reference(gen.entry), h.reference(gen.out)});
  ASSERT_EQ(every.size(), 1U);
  ASSERT_TRUE(std::holds_alternative<CellReference>(every.front()));
}

// The driver spells a reference result with the one shared spelling and a
// number as data.
TEST(ViconCellReferenceTest, DriverRendersAReferenceAsACellAndANumberAsData) {
  xanadu::vicon::Driver driver;
  const CellRef target = driver.core().arena().makeCell("target");
  const CellRef ref    = driver.core().makeReference(target).value();
  const CellRef number =
      driver.core().arena().makeScalarCell(static_cast<std::int64_t>(target));
  EXPECT_EQ(driver.render(ref),
            zigzag::vortex::referenceText(CellReference{.cell = target}));
  EXPECT_EQ(driver.render(number), std::to_string(target));
  EXPECT_NE(driver.render(ref), driver.render(number));
}

// An answer naming a cell relocates when promoted. It hangs off a cell the
// store made, not off the store's home: the standard library files its module
// graph on the home cell's d.stdlib rank, so an answer linked from home puts
// that whole ephemeral graph in promote's walk, and promote refuses it (the
// F3 refusal; see the card's section of the frontends document).
TEST(ViconCellReferenceTest, AYieldedReferenceRelocatesWhenPromoted) {
  auto scroll = std::make_shared<xanadu::UserPermascroll>();
  xanadu::Store store{scroll};
  auto head            = store.sliceGenesis(xanadu::MicroversionId{});
  const auto dim       = store.makeDimension(head, "d.refs");
  head                 = store.makeCell(store.latest(), "anchor");
  const CellRef anchor = store.cellRefOf(head).value();
  const auto base      = store.rebuildManifold(head);

  Harness h{&base};
  const CellRef named = h.arena.makeCell("named by the generator");
  const CellRef other = h.arena.makeCell("other");
  const auto gen      = h.yieldsCells(named, other);
  const auto values =
      h.stdlib.goalResults(gen.entry, gen.out, h.stdlib.goalHaltOp());
  ASSERT_EQ(values.size(), 2U);
  const auto *yielded = std::get_if<CellReference>(&values.front());
  ASSERT_NE(yielded, nullptr);

  const CellRef answer = h.core.makeReference(yielded->cell).value();
  ASSERT_TRUE(h.arena.link(anchor, dim.dim, DimVector::POS, answer));
  const std::array<CellRef, 1> targets{yielded->cell};
  PromotionBudget budget;
  const std::array<CellRef, 1> vouched{answer};
  budget.relocatedHandles = vouched;
  const auto promoted = promote(store, head, h.arena, answer, budget, targets);
  ASSERT_TRUE(promoted.has_value()) << "promote refused the harness arena";
  const auto after = store.rebuildManifold(promoted->version);
  const auto saved = after.linked(anchor, dim.dim, DimVector::POS);
  ASSERT_TRUE(saved.has_value());
  const auto relocated = after.handleTarget(*saved);
  ASSERT_TRUE(relocated.has_value())
      << "the promoted answer is not a reference";
  EXPECT_EQ(after.textOf(*relocated, store), "named by the generator");
  EXPECT_EQ(after.refusedOps(), 0U);
}

} // namespace
