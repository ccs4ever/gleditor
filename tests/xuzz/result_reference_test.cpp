/**
 * @file result_reference_test.cpp
 * @brief A result row holds the cell it names, and the output store links to
 *        that cell instead of quoting its number.
 */
#include "../support/scratch_dir.hpp"
#include "common/xanadu/foreign_op_handle.hpp"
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
#include <tuple>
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

using zigzag::vortex::CellReference;

TEST(ResultReferenceTest, AStoredCellIsWrittenAsAReferenceCellNamingIt) {
  Source source;
  zigzag::ArenaManifold arena;
  const auto space =
      xanadu::attachResultStore(arena, source.store, source.store.latest());
  const auto second = arena.proxyFor(space, source.second);
  const auto first  = arena.proxyFor(space, source.first);
  Store output(std::make_shared<xanadu::UserPermascroll>());
  const std::vector<xanadu::ResultRow> rows{
      {.text      = "#" + std::to_string(second),
       .reference = CellReference{second},
       .sources   = {CellReference{first}}}};
  const auto version = xanadu::writeResultSlice(output, rows, arena);

  const auto manifold = output.rebuildManifold(version);
  const auto result   = manifold.dimensionNamed("d.result", output).value();
  const auto row =
      manifold.linked(manifold.home().value(), result, zigzag::DimVector::POS);
  ASSERT_TRUE(row);
  // A reference cell, not text that spells a number.
  EXPECT_EQ(manifold.valueKindOf(*row), xanadu::ValueKind::ForeignOpHandle);
  // The handle is the one place a store's identity appears: it names the
  // operation that made the cell.
  const auto target = xanadu::foreignOpTarget(manifold, *row, output);
  ASSERT_TRUE(target.has_value());
  EXPECT_EQ(target->scroll, "store:" + source.store.documentId().str());
  EXPECT_EQ(target->produces, source.store.segmentedOps().idOf(source.second));

  const auto read = xanadu::readResultSlice(output, version, arena);
  ASSERT_EQ(read.size(), 1U);
  EXPECT_EQ(read[0], rows[0]);
  ASSERT_TRUE(read[0].reference.has_value());
  EXPECT_EQ(read[0].reference->cell, second);
}

TEST(ResultReferenceTest, AReferenceToAStoreTheArenaLacksIsRefused) {
  Source source;
  zigzag::ArenaManifold writer;
  const auto space =
      xanadu::attachResultStore(writer, source.store, source.store.latest());
  Store output(std::make_shared<xanadu::UserPermascroll>());
  const std::vector<xanadu::ResultRow> rows{
      {.reference = CellReference{writer.proxyFor(space, source.second)}}};
  const auto version = xanadu::writeResultSlice(output, rows, writer);
  zigzag::ArenaManifold stranger;
  EXPECT_THROW(std::ignore = xanadu::readResultSlice(output, version, stranger),
               std::invalid_argument);
}

TEST(ResultReferenceTest, SkippedSourcesNeedNoAttachedStore) {
  Source source;
  zigzag::ArenaManifold writer;
  const auto space =
      xanadu::attachResultStore(writer, source.store, source.store.latest());
  Store output(std::make_shared<xanadu::UserPermascroll>());
  const std::vector<xanadu::ResultRow> rows{
      {.text    = "fact",
       .sources = {CellReference{writer.proxyFor(space, source.first)}}}};
  const auto version = xanadu::writeResultSlice(output, rows, writer);
  zigzag::ArenaManifold stranger;
  const auto read = xanadu::readResultSlice(output, version, stranger,
                                            xanadu::SourceCells::Skip);
  ASSERT_EQ(read.size(), 1U);
  EXPECT_TRUE(read[0].sources.empty());
  EXPECT_THROW(std::ignore = xanadu::readResultSlice(output, version, stranger),
               std::invalid_argument);
}

TEST(ResultReferenceTest, AMintedCellIsCarriedThroughPromote) {
  zigzag::ArenaManifold arena;
  const auto minted = arena.makeCell("constructed by the query");
  Store output(std::make_shared<xanadu::UserPermascroll>());
  const std::vector<xanadu::ResultRow> rows{
      {.text      = "#" + std::to_string(minted),
       .reference = CellReference{minted}}};
  const auto version = xanadu::writeResultSlice(output, rows, arena);
  const auto read    = xanadu::readResultSlice(output, version, arena);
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
       .reference = CellReference{*handle}}};
  try {
    std::ignore = xanadu::writeResultSlice(output, rows, arena);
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
  zigzag::ArenaManifold arena;
  EXPECT_THROW(std::ignore = xanadu::readResultSlice(store, at, arena),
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
  // The row holds the arena cell, whose owner is the input store.
  EXPECT_EQ(rows[0].reference, CellReference{target});
  EXPECT_EQ(arena.ownerOf(target),
            (zigzag::ArenaManifold::CellOwner{info.store.get(), named}));

  Store output(perma);
  const auto written = xanadu::writeResultSlice(output, rows, arena);
  const auto read    = xanadu::readResultSlice(output, written, arena);
  ASSERT_EQ(read.size(), 1U);
  EXPECT_EQ(read[0].reference, rows[0].reference);
  // After promote the reference still names the input's operation.
  const auto manifold = output.rebuildManifold(written);
  const auto result   = manifold.dimensionNamed("d.result", output).value();
  const auto row =
      manifold.linked(manifold.home().value(), result, zigzag::DimVector::POS);
  ASSERT_TRUE(row);
  const auto op = xanadu::foreignOpTarget(manifold, *row, output);
  ASSERT_TRUE(op.has_value());
  EXPECT_EQ(op->produces, info.store->segmentedOps().idOf(named));
}

// A stored reference cell read through a loaded store is a reference: the
// arena's kind of a proxy is the kind of the cell it stands for, and the
// reference names the proxy of the stored target.
TEST(ResultReferenceTest, AStoredReferenceReadThroughALoadedStoreIsAReference) {
  const auto dir      = test_support::scratchDir("result_reference_proxy");
  auto perma          = std::make_shared<xanadu::UserPermascroll>();
  const auto inputDir = dir / "input";
  zigzag::CellRef target{};
  zigzag::CellRef holder{};
  {
    Store input(perma);
    auto head = input.sliceGenesis(MicroversionId{});
    head      = input.makeCell(head, "the target");
    target    = input.cellRefOf(head).value();
    head      = input.makeOpHandle(head, target);
    holder    = input.cellRefOf(head).value();
    input.setCurrentVersions({head});
    input.save(inputDir.string());
  }
  xanadu::MultiStoreCoordinator coordinator;
  coordinator.loadAndAddStore("input", "primary", inputDir.string(), perma);
  const auto space = coordinator.stores().front().spaceId;
  auto &arena      = coordinator.arena();
  const auto proxy = arena.proxyFor(space, holder);

  EXPECT_EQ(arena.valueKindOf(proxy), xanadu::ValueKind::OpHandle);
  const auto value = coordinator.core().render(proxy);
  ASSERT_TRUE(value.has_value());
  const auto *named = std::get_if<CellReference>(&*value);
  ASSERT_NE(named, nullptr) << "a stored reference rendered as text";
  EXPECT_EQ(named->cell, arena.proxyFor(space, target));
  EXPECT_EQ(arena.textOf(named->cell), "the target");
}

TEST(ResultReferenceTest, AnArenaCellKnowsItsOwningStoreAndOperation) {
  const auto dir      = test_support::scratchDir("result_reference_owner");
  auto perma          = std::make_shared<xanadu::UserPermascroll>();
  const auto inputDir = dir / "input";
  zigzag::CellRef named{};
  {
    Store input(perma);
    auto head = input.sliceGenesis(MicroversionId{});
    head      = input.makeCell(head, "stored");
    named     = input.cellRefOf(head).value();
    input.setCurrentVersions({head});
    input.save(inputDir.string());
  }
  xanadu::MultiStoreCoordinator coordinator;
  coordinator.loadAndAddStore("input", "primary", inputDir.string(), perma);
  auto &arena      = coordinator.arena();
  const auto store = coordinator.stores().front().store.get();
  const auto proxy =
      arena.proxyFor(coordinator.stores().front().spaceId, named);

  // A proxy walks to the foreign cell and its space's store.
  EXPECT_EQ(arena.ownerOf(proxy),
            (zigzag::ArenaManifold::CellOwner{store, named}));
  // A cell the evaluation minted has no owner until promote() writes it.
  EXPECT_FALSE(arena.ownerOf(arena.makeCell("minted")).has_value());
  // A cell of the arena's own base belongs to that base's store, by number.
  const auto folded = store->rebuildManifold(store->primaryCurrentVersion());
  const zigzag::ArenaManifold overlay(&folded, store);
  EXPECT_EQ(overlay.ownerOf(named),
            (zigzag::ArenaManifold::CellOwner{store, named}));
}

} // namespace
