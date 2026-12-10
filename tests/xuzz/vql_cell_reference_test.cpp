/**
 * @file vql_cell_reference_test.cpp
 * @brief Card F1 of design/projects/vortex-operand-references-frontends.md: a
 *        query result that names a cell reaches the host as a CellReference,
 *        reads as a cell and not as a number, and relocates on promote.
 *
 * Three things are held here. A reference cell that a query returns renders as
 * the CellReference alternative (a host that read it as text or as an Int64
 * would throw or print the target's number as data). resultText gives every
 * alternative a spelling, so no consumer needs a case of its own. And a
 * reference result promoted to a store names the promoted cell: an integer
 * would keep the arena's number and name some other cell, or none.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <memory>
#include <string>

#include "common/xanadu/microversion.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/result_text.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace {

using namespace xanadu::vql;
using namespace zigzag::vortex;
using zigzag::DimVector;
using zigzag::vortex::CellReference;
using zigzag::vortex::CellValue;

TEST(VqlCellReferenceTest, AReferenceResultReachesTheHostAsAReference) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core(arena);
  VQLEngine engine(core);

  const auto dim    = engine.resolveDimension("d.refs");
  const auto target = arena.makeCell("the cell the result names");
  const auto ref    = arena.makeReference(target);
  ASSERT_TRUE(ref.has_value());
  ASSERT_TRUE(arena.link(core.home(), dim, DimVector::POS, *ref));

  const auto results = engine.execute("##/d.refs");
  ASSERT_EQ(results.size(), 1U);
  const auto value = core.render(results.front());
  ASSERT_TRUE(value.has_value());
  const auto *named = std::get_if<CellReference>(&*value);
  ASSERT_NE(named, nullptr) << "a cell arrived as something other than a cell";
  EXPECT_EQ(named->cell, target);
  EXPECT_FALSE(std::holds_alternative<std::int64_t>(*value));
}

TEST(VqlCellReferenceTest, EveryResultAlternativeHasASpelling) {
  EXPECT_EQ(resultText(CellValue{std::string{"text"}}), "text");
  EXPECT_EQ(resultText(CellValue{std::int64_t{42}}), "42");
  EXPECT_EQ(resultText(CellValue{true}), "true");
  EXPECT_EQ(resultText(CellValue{CellReference{7}}), "#7");
  // A cell and the number that happens to equal it read differently.
  EXPECT_NE(resultText(CellValue{CellReference{42}}),
            resultText(CellValue{std::int64_t{42}}));
}

TEST(VqlCellReferenceTest, AReferenceResultRelocatesWhenPromoted) {
  auto scroll = std::make_shared<xanadu::UserPermascroll>();
  xanadu::Store store{scroll};
  auto head       = store.sliceGenesis(xanadu::MicroversionId{});
  const auto dim  = store.makeDimension(head, "d.refs");
  head            = store.latest();
  const auto base = store.rebuildManifold(head);
  zigzag::ArenaManifold arena{&base};
  zigzag::vortex::VortexCore core(arena);
  VQLEngine engine(core);

  const auto target = arena.makeCell("named by the result");
  const auto ref    = arena.makeReference(target);
  ASSERT_TRUE(ref.has_value());
  ASSERT_TRUE(
      arena.link(store.homeCell().value(), dim.dim, DimVector::POS, *ref));

  // Promote relocates a handle only when its caller vouches for it, and the
  // cell it names must be part of what is written.
  const std::array<zigzag::CellRef, 1> targets{target};
  zigzag::PromotionBudget budget;
  const std::array<zigzag::CellRef, 1> vouched{*ref};
  budget.relocatedHandles = vouched;
  const auto promoted =
      zigzag::promote(store, head, arena, *ref, budget, targets);
  ASSERT_TRUE(promoted.has_value());
  const auto after = store.rebuildManifold(promoted->version);
  const auto saved =
      after.linked(store.homeCell().value(), dim.dim, DimVector::POS);
  ASSERT_TRUE(saved.has_value());
  const auto named = after.handleTarget(*saved);
  ASSERT_TRUE(named.has_value()) << "the promoted result is not a reference";
  EXPECT_EQ(after.textOf(*named, store), "named by the result")
      << "the reference was carried as a number, not relocated";
  EXPECT_EQ(after.refusedOps(), 0U);
}

} // namespace
