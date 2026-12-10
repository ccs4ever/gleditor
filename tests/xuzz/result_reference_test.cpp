/**
 * @file result_reference_test.cpp
 * @brief A result row holds the cell it names, and the output store links to
 *        that cell instead of quoting its number.
 */
#include "../support/scratch_dir.hpp"
#include "common/xanadu/microversion.hpp"
#include "common/xanadu/multi_store.hpp"
#include "common/xanadu/result_slice.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/result_text.hpp"
#include "common/xanadu/vql/result_rows.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/manifold.hpp"
#include <filesystem>
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <vector>

namespace {

using xanadu::MicroversionId;
using xanadu::Store;

/// A store with two cells; the operation index of each is its CellRef.
struct Source {
  Store store{std::make_shared<xanadu::UserPermascroll>()};
  zigzag::CellRef first{};
  zigzag::CellRef second{};
  Source() {
    auto at = store.sliceGenesis(MicroversionId{});
    at      = store.makeCell(at, "first");
    first   = store.cellRefOf(at).value();
    at      = store.makeCell(at, "second");
    second  = store.cellRefOf(at).value();
  }
};

TEST(ResultReferenceTest, AStoredCellIsWrittenAsAReferenceCellNamingIt) {
  Source source;
  Store output(std::make_shared<xanadu::UserPermascroll>());
  const auto named = xanadu::storeCellRef(source.store, source.second).value();
  const std::vector<xanadu::ResultRow> rows{
      {.text      = "#" + std::to_string(source.second),
       .reference = xanadu::CellName{named},
       .sources   = {xanadu::CellName{
           xanadu::storeCellRef(source.store, source.first).value()}}}};
  const auto version = xanadu::writeResultSlice(output, rows);

  const auto manifold = output.rebuildManifold(version);
  const auto result   = manifold.dimensionNamed("d.result", output).value();
  const auto row =
      manifold.linked(manifold.home().value(), result, zigzag::DimVector::POS);
  ASSERT_TRUE(row);
  // A reference cell, not text that spells a number.
  EXPECT_EQ(manifold.valueKindOf(*row), xanadu::ValueKind::ForeignOpHandle);

  const auto read = xanadu::readResultSlice(output, version);
  ASSERT_EQ(read.size(), 1U);
  EXPECT_EQ(read[0], rows[0]);
  ASSERT_TRUE(read[0].reference.has_value());
  // It names the right operation: the one that made the cell, by its store's
  // identity.
  const auto *op = std::get_if<xanadu::GlobalOpRef>(&*read[0].reference);
  ASSERT_NE(op, nullptr);
  EXPECT_EQ(op->scroll, "store:" + source.store.documentId().str());
  EXPECT_EQ(op->produces, source.store.segmentedOps().idOf(source.second));
}

TEST(ResultReferenceTest, AMintedCellIsCarriedThroughPromote) {
  zigzag::ArenaManifold arena;
  const auto minted = arena.makeCell("constructed by the query");
  Store output(std::make_shared<xanadu::UserPermascroll>());
  const std::vector<xanadu::ResultRow> rows{
      {.text      = "#" + std::to_string(minted),
       .reference = xanadu::ArenaCell{.arena = &arena, .cell = minted}}};
  const auto version = xanadu::writeResultSlice(output, rows);
  const auto read    = xanadu::readResultSlice(output, version);
  ASSERT_EQ(read.size(), 1U);
  // The cell itself relocated: its content, at an address of the output store.
  EXPECT_EQ(read[0].text, "constructed by the query");
  EXPECT_FALSE(read[0].reference.has_value());
}

TEST(ResultReferenceTest, ARefusedPromoteReportsItsTypedReason) {
  zigzag::ArenaManifold arena;
  const auto target = arena.makeCell("named but never vouched for");
  const auto handle = arena.makeReference(target);
  ASSERT_TRUE(handle.has_value());
  Store output(std::make_shared<xanadu::UserPermascroll>());
  const std::vector<xanadu::ResultRow> rows{
      {.text      = "#" + std::to_string(target),
       .reference = xanadu::ArenaCell{.arena = &arena, .cell = *handle}}};
  try {
    std::ignore = xanadu::writeResultSlice(output, rows);
    FAIL() << "promote should have refused";
  } catch (const xanadu::ResultCellRefused &refused) {
    EXPECT_EQ(refused.refusal().reason,
              zigzag::PromoteReason::UnvouchedReference);
    EXPECT_EQ(refused.refusal().cell, *handle);
    EXPECT_EQ(refused.refusal().target, target);
  }
}

TEST(ResultReferenceTest, ASourceThatIsTextIsRefusedNotParsed) {
  Store store(std::make_shared<xanadu::UserPermascroll>());
  auto at           = store.sliceGenesis(MicroversionId{});
  const auto result = store.makeDimension(at, "d.result");
  at                = result.version;
  const auto source = store.makeDimension(at, "d.source");
  at                = source.version;
  at                = store.makeCell(at, "row");
  const auto row    = store.cellRefOf(at).value();
  at                = store.setLink(at, store.homeCell().value(), result.dim,
                                    zigzag::DimVector::POS, row);
  at                = store.makeCell(at, "/some/store#cell=42");
  const auto origin = store.cellRefOf(at).value();
  at = store.setLink(at, row, source.dim, zigzag::DimVector::POS, origin);
  EXPECT_THROW(std::ignore = xanadu::readResultSlice(store, at),
               std::invalid_argument);
}

// What vquery writes for a result that names a cell: the row is a reference
// cell in the output store, naming the right operation of the input store,
// and the text output still spells it "#N".
TEST(ResultReferenceTest, AVqlResultNamingACellWritesAReferenceToIt) {
  const auto dir      = test_support::scratchDir("result_reference");
  auto perma          = std::make_shared<xanadu::UserPermascroll>();
  const auto inputDir = dir / "input";
  zigzag::CellRef named{};
  {
    Store input(perma);
    auto head = input.sliceGenesis(MicroversionId{});
    head      = input.makeCell(head, "the named cell");
    named     = input.cellRefOf(head).value();
    input.setCurrentVersions({head});
    input.save(inputDir.string());
  }
  xanadu::MultiStoreCoordinator coordinator;
  coordinator.loadAndAddStore("input", "primary", inputDir.string(), perma);
  const auto &info = coordinator.stores().front();
  auto &arena      = coordinator.arena();
  // The query's answer: a reference cell whose value is the stored cell.
  const auto target = arena.proxyFor(info.spaceId, named);
  const auto answer = arena.makeReference(target);
  ASSERT_TRUE(answer.has_value());

  const auto rows = xanadu::vqlResultRows(coordinator, {*answer});
  ASSERT_EQ(rows.size(), 1U);
  EXPECT_EQ(rows[0].text, "#" + std::to_string(target));
  ASSERT_TRUE(rows[0].reference.has_value());
  EXPECT_EQ(*rows[0].reference,
            xanadu::CellName{xanadu::storeCellRef(*info.store, named).value()});

  Store output(perma);
  const auto written = xanadu::writeResultSlice(output, rows);
  const auto read    = xanadu::readResultSlice(output, written);
  ASSERT_EQ(read.size(), 1U);
  EXPECT_EQ(read[0].reference, rows[0].reference);
  // After promote the reference still names the input's operation.
  const auto *op = std::get_if<xanadu::GlobalOpRef>(&*read[0].reference);
  ASSERT_NE(op, nullptr);
  EXPECT_EQ(op->produces, info.store->segmentedOps().idOf(named));
}

} // namespace
