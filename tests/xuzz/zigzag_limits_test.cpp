/**
 * @file zigzag_limits_test.cpp
 * @brief The arena and quotation rows of the limits registry (card L6): each
 * seeded with the constant it replaced, an edit reaching a live object, and a
 * refusal that names its row as data.
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/limits.hpp"
#include "common/xanadu/program_limits.hpp"
#include "common/xanadu/quotation_builder.hpp"
#include "common/xanadu/quotation_limits.hpp"
#include "common/xanadu/quoted_structure.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/zigzag/arena_limits.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/manifold.hpp"
#include "common/xanadu/zigzag/query_scalar.hpp"

namespace {

using zigzag::ArenaManifold;
using zigzag::DimensionLookupBudget;
using zigzag::DimensionLookupLimits;
using zigzag::DimensionLookupRefusal;
using zigzag::DimVector;
using zigzag::ScopedZigzagLimits;
using zigzag::zigzagLimits;

/// A row as it stood before the registry: its key and the constant it
/// replaced. Written out here, not read from the registry, so a changed
/// default or a lost row fails.
struct Seeded {
  std::string_view key;
  std::int64_t fallback;
};

constexpr Seeded kRows[]{
    {"arena.dimension_lookup.max_directory_cells", 4096},
    {"arena.dimension_lookup.max_content_spans", 4096},
    {"arena.dimension_lookup.max_bytes", 1'048'576},
    {"arena.dimension_lookup.max_work", 16'384},
    {"arena.prefix.max_slots", 1'000'000},
    {"arena.prefix.max_links", 4'000'000},
    {"arena.prefix.max_content_runs", 4'000'000},
    {"arena.prefix.max_shadows", 1'000'000},
    {"arena.prefix.max_dimensions", 100'000},
    {"arena.runtime_object.max_root_relations", 64},
    {"arena.runtime_object.max_mapping_work", 4096},
    {"arena.frontier.max_steps", 100},
    {"lens.sqlite.max_blob_bytes", 65'536},
    {"lens.sqlite.statement_slice_ms", 5000},
    {"lens.sqlite.busy_wait_ms", 250},
    {"quotation.resolve.max_cells", 10'000},
    {"quotation.resolve.max_op_bytes", 10'485'760},
    {"quotation.preview.max_cells", 500},
    {"quotation.preview.max_op_bytes", 10'485'760},
    {"quotation.overlay.max_cells", 200},
    {"quotation.overlay.max_op_bytes", 1'048'576},
};

bool isL6Row(const std::string_view key) {
  return key.starts_with("arena.") || key.starts_with("quotation.") ||
         key.starts_with("lens.sqlite.");
}

TEST(ZigzagLimitsTest, EveryRowIsSeededWithTheConstantItReplaced) {
  const xanadu::EngineLimits defaults;
  for (const auto &[key, fallback] : kRows) {
    const auto found = xanadu::findLimit(key);
    ASSERT_TRUE(found) << key;
    const auto &row = found->get();
    EXPECT_EQ(row.fallback, fallback) << key;
    EXPECT_EQ(defaults.value(key), std::optional{fallback}) << key;
    EXPECT_GE(row.fallback, row.min) << key;
    EXPECT_LE(row.fallback, row.max) << key;
    EXPECT_TRUE(row.notes.starts_with("Role: ")) << key;
    EXPECT_NE(row.notes.find("(unit: "), std::string::npos) << key;
  }
  const auto ours =
      std::ranges::count_if(xanadu::limitRegistry(), [](const auto &entry) {
        return isL6Row(entry.key);
      });
  EXPECT_EQ(ours, static_cast<std::ptrdiff_t>(std::size(kRows)));
}

TEST(ZigzagLimitsTest, TheLiveDefaultsAreTheCompiledDefaults) {
  EXPECT_EQ(zigzagLimits(), zigzag::ZigzagLimits{});
  EXPECT_EQ(zigzagLimits().promotionCells,
            xanadu::EngineLimits{}.stdlib.promoteMaxCells);
  EXPECT_EQ(xanadu::quotationLimits(), xanadu::QuotationLimits{});
  // The hostile-input rows carry a ceiling a setting cannot exceed.
  const auto slots = xanadu::findLimit("arena.prefix.max_slots");
  ASSERT_TRUE(slots);
  EXPECT_EQ(slots->get().max, 1'000'000 * zigzag::kHostileCeilingFactor);
}

TEST(ZigzagLimitsTest, AnEditedValueIsRefusedOutOfRange) {
  xanadu::EngineLimits limits;
  EXPECT_FALSE(limits.set("arena.prefix.max_slots", 0));
  EXPECT_FALSE(limits.set("arena.prefix.max_slots", 16'000'001));
  EXPECT_TRUE(limits.set("arena.prefix.max_slots", 16'000'000));
  EXPECT_FALSE(limits.set("arena.runtime_object.max_root_relations", 256));
  EXPECT_FALSE(limits.set("quotation.resolve.max_cells", -1));
}

TEST(ZigzagLimitsTest, ApplyingAnEditReplacesTheLiveValuesAndNothingMore) {
  const ScopedZigzagLimits restoreArena{zigzag::ZigzagLimits{}};
  const xanadu::ScopedQuotationLimits restoreQuotation{
      xanadu::QuotationLimits{}};
  const auto &before = zigzagLimits();
  xanadu::EngineLimits limits;
  ASSERT_TRUE(limits.set("arena.frontier.max_steps", 7));
  ASSERT_TRUE(limits.set("vortex.promote.max_cells", 77));
  ASSERT_TRUE(limits.set("quotation.overlay.max_cells", 9));
  limits.applyArena();
  limits.applyQuotation();
  EXPECT_EQ(zigzagLimits().frontier.maxSteps, 7U);
  EXPECT_EQ(zigzagLimits().promotionCells, 77U);
  EXPECT_EQ(zigzag::PromotionBudget{}.maxOps, 77U);
  EXPECT_EQ(xanadu::quotationLimits().overlay.maxCells, 9U);
  EXPECT_EQ(before.frontier.maxSteps, 100U)
      << "a value already read is not changed under its reader";
}

// -- dimension lookup --------------------------------------------------------

TEST(ZigzagLimitsTest, ALookupBudgetAndAnExistingArenaFollowTheEditedRows) {
  ArenaManifold arena; // made before the edit
  EXPECT_EQ(arena.dimensionLookupLimits(), DimensionLookupLimits{});
  auto edited                           = zigzagLimits();
  edited.dimensionLookup.directoryCells = 3;
  edited.dimensionLookup.work           = 11;
  {
    const ScopedZigzagLimits scope{edited};
    EXPECT_EQ(arena.dimensionLookupLimits().directoryCells, 3U);
    const DimensionLookupBudget budget;
    EXPECT_EQ(budget.directoryCellsRemaining, 3U);
    EXPECT_EQ(budget.workRemaining, 11U);
    // An owner that set its own bounds for a larger source keeps them.
    arena.setDimensionLookupLimits(DimensionLookupLimits{.work = 99});
    EXPECT_EQ(arena.dimensionLookupLimits().work, 99U);
  }
}

TEST(ZigzagLimitsTest, ALookupRefusalNamesTheRowItRanOutOf) {
  EXPECT_EQ(zigzag::limitKeyOf(DimensionLookupRefusal::DirectoryLimitExceeded),
            std::optional{zigzag::arena_key::lookupDirectoryCells});
  EXPECT_EQ(
      zigzag::limitKeyOf(DimensionLookupRefusal::ContentSpanLimitExceeded),
      std::optional{zigzag::arena_key::lookupContentSpans});
  EXPECT_EQ(zigzag::limitKeyOf(DimensionLookupRefusal::ByteLimitExceeded),
            std::optional{zigzag::arena_key::lookupBytes});
  EXPECT_EQ(zigzag::limitKeyOf(DimensionLookupRefusal::WorkLimitExceeded),
            std::optional{zigzag::arena_key::lookupWork});
  // The caller's own fuel and a malformed request are not a setting.
  EXPECT_FALSE(zigzag::limitKeyOf(DimensionLookupRefusal::FuelLimitExceeded));
  EXPECT_FALSE(zigzag::limitKeyOf(DimensionLookupRefusal::InvalidRequest));
}

TEST(ZigzagLimitsTest, ALookupBitesAtTheEditedByteRowAndNamesIt) {
  xanadu::Store store;
  auto head           = store.sliceGenesis(xanadu::MicroversionId{});
  const auto created  = store.makeDimension(head, "d.first");
  head                = created.version;
  const auto manifold = store.rebuildManifold(head);
  const auto lookup   = [&] {
    DimensionLookupBudget budget; // the rows in force
    return manifold.dimensionNamedBounded("d.first", store, budget);
  };
  EXPECT_TRUE(lookup());
  auto edited                  = zigzagLimits();
  edited.dimensionLookup.bytes = 2;
  const ScopedZigzagLimits scope{edited};
  const auto refused = lookup();
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error(), DimensionLookupRefusal::ByteLimitExceeded);
  EXPECT_EQ(zigzag::limitKeyOf(refused.error()),
            std::optional{zigzag::arena_key::lookupBytes});
}

// -- arena prefix ------------------------------------------------------------

TEST(ZigzagLimitsTest, AnArenaPrefixIsRefusedAtTheEditedRowAndNamesIt) {
  ArenaManifold arena;
  for (int i = 0; i < 4; ++i) (void)arena.makeCell();
  const auto mark   = arena.mark();
  const auto prefix = arena.exportPrefix(mark);
  ASSERT_TRUE(prefix.has_value());
  const auto wire = zigzag::encodeArenaPrefix(*prefix);
  ASSERT_TRUE(zigzag::decodeArenaPrefix(wire).has_value());
  EXPECT_FALSE(arena.prefixLimitStop(mark));

  auto edited            = zigzagLimits();
  edited.prefix.maxSlots = 2;
  const ScopedZigzagLimits scope{edited};

  // Export refuses, and says which row.
  const auto refused = arena.exportPrefix(mark);
  ASSERT_FALSE(refused.has_value());
  EXPECT_EQ(refused.error(), zigzag::ArenaRefusal::PrefixLimitExceeded);
  EXPECT_EQ(arena.prefixLimitStop(mark),
            std::optional{zigzag::arena_key::prefixSlots});
  // Encoding throws a length_error that carries the row as data.
  try {
    (void)zigzag::encodeArenaPrefix(*prefix);
    ADD_FAILURE() << "the encoder accepted a prefix over the row";
  } catch (const zigzag::LimitExceeded &stop) {
    EXPECT_EQ(stop.limitKey(), zigzag::arena_key::prefixSlots);
  }
  // Decoding refuses bytes a peer sent, with the row, not as malformed.
  const auto decoded = zigzag::decodeArenaPrefix(wire);
  ASSERT_FALSE(decoded.has_value());
  EXPECT_EQ(decoded.error().limit,
            std::optional{zigzag::arena_key::prefixSlots});
  // Malformed bytes name no row.
  const auto garbage = zigzag::decodeArenaPrefix("APF2");
  ASSERT_FALSE(garbage.has_value());
  EXPECT_FALSE(garbage.error().limit);
}

// -- runtime object ----------------------------------------------------------

TEST(ZigzagLimitsTest, ARuntimeObjectReadFollowsTheEditedRowAndNamesIt) {
  ArenaManifold arena;
  const auto claim = arena.ensureDimension(
      std::string{zigzag::runtimeObjectClaimDimensionName});
  const auto root = arena.makeCell(zigzag::runtimeObjectProbeText);
  const auto kind = arena.makeCell("closure-descriptor");
  ASSERT_TRUE(arena.link(root, claim, DimVector::POS, kind));
  // Under the defaults a root with one relation is read (a claim).
  EXPECT_NE(zigzag::classifyRuntimeObjectRoot(arena, root, claim),
            zigzag::RuntimeObjectClaimResult::RootRelationsExceeded);

  auto edited                           = zigzagLimits();
  edited.runtimeObject.maxRootRelations = 0;
  const ScopedZigzagLimits scope{edited};
  const auto result = zigzag::classifyRuntimeObjectRoot(arena, root, claim);
  EXPECT_EQ(result, zigzag::RuntimeObjectClaimResult::RootRelationsExceeded);
  EXPECT_EQ(zigzag::limitKeyOf(result),
            std::optional{zigzag::arena_key::objectRootRelations});
  EXPECT_FALSE(zigzag::limitKeyOf(zigzag::RuntimeObjectClaimResult::Claimed));
}

// -- frontier ----------------------------------------------------------------

TEST(ZigzagLimitsTest, AFrontierPreMintStopsAtTheEditedStepRow) {
  xanadu::Store store;
  auto head     = store.sliceGenesis(xanadu::MicroversionId{});
  const auto d1 = store.makeDimension(head, "d.1");
  head          = d1.version;
  std::vector<zigzag::CellRef> cells;
  for (int i = 0; i < 6; ++i) {
    head = store.makeCell(head, "c" + std::to_string(i));
    cells.push_back(store.cellRefOf(head).value());
  }
  for (std::size_t i = 0; i + 1 < cells.size(); ++i) {
    head = store.setLink(head, cells[i], d1.dim, false, cells[i + 1]);
  }
  auto manifold = store.rebuildManifold(head);

  const auto minted = [&](const std::size_t steps) {
    auto edited              = zigzagLimits();
    edited.frontier.maxSteps = steps;
    const ScopedZigzagLimits scope{edited};
    ArenaManifold arena;
    const auto space =
        arena.attach(zigzag::Space{.manifold = &manifold, .store = &store});
    arena.ensureDimension("d.1");
    arena.materializeFrontier(space, cells[0], d1.dim);
    std::size_t count = 0;
    for (const auto cell : cells) {
      if (arena.findExistingProxy(space, cell)) ++count;
    }
    return count;
  };
  const auto few  = minted(2);
  const auto many = minted(100);
  EXPECT_LT(few, many);
  EXPECT_EQ(many, cells.size());
}

// -- quotation ---------------------------------------------------------------

TEST(ZigzagLimitsTest, TheQuotationBudgetsAreTheRowsInForceAndNameThem) {
  auto edited               = xanadu::quotationLimits();
  edited.resolve.maxCells   = 3;
  edited.preview.maxOpBytes = 1;
  edited.overlay.maxCells   = 9;
  const xanadu::ScopedQuotationLimits scope{edited};
  const auto resolve = xanadu::resolveBudget();
  EXPECT_EQ(resolve.maxCells, 3U);
  EXPECT_EQ(resolve.cellsLimit, xanadu::quotation_key::resolveCells);
  const auto preview = xanadu::previewBudget();
  EXPECT_EQ(preview.maxOpBytes, 1U);
  EXPECT_EQ(preview.opBytesLimit, xanadu::quotation_key::previewOpBytes);
  EXPECT_EQ(xanadu::overlayBudget().maxCells, 9U);
  // A budget a caller wrote by hand names no row.
  EXPECT_TRUE(xanadu::QuotationBudget{}.cellsLimit.empty());
}

TEST(ZigzagLimitsTest, ABuilderPreviewStopsAtTheEditedRowAndNamesIt) {
  xanadu::Store store;
  auto head          = store.sliceGenesis(xanadu::MicroversionId{});
  head               = store.makeCell(head, "root");
  const auto rootRef = store.cellRefOf(head).value();
  xanadu::QuotationBuilder builder;
  builder.setForeignStore("scroll", &store);
  builder.setRootCell(rootRef);
  builder.setMode(xanadu::Selector::Kind::Cell);

  auto edited               = xanadu::quotationLimits();
  edited.preview.maxOpBytes = 1; // any store holds more than a byte of ops
  const xanadu::ScopedQuotationLimits scope{edited};
  builder.recomputePreview();
  EXPECT_FALSE(builder.preview().isValid);
  EXPECT_EQ(builder.preview().state, xanadu::QuotationState::TooLarge);
  EXPECT_EQ(builder.preview().limit, xanadu::quotation_key::previewOpBytes);
}

} // namespace
