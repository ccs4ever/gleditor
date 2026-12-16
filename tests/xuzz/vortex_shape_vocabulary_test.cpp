/**
 * @file vortex_shape_vocabulary_test.cpp
 * @brief L1: the cell vocabularies and shape logic live in vortex/, the lowest
 *        shared layer, and VQL holds no second copy of them.
 */
#include <gtest/gtest.h>

#include <cstddef>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

#include "common/xanadu/vortex/path_cells.hpp"
#include "common/xanadu/vortex/range_clamp.hpp"
#include "common/xanadu/vortex/shape_apply.hpp"
#include "common/xanadu/vortex/shape_cells.hpp"
#include "common/xanadu/vortex/shape_holds.hpp"
#include "common/xanadu/vortex/shape_limits.hpp"
#include "common/xanadu/vortex/shape_project.hpp"
#include "common/xanadu/vortex/shape_rules.hpp"
#include "common/xanadu/vortex/view_cells.hpp"
#include "common/xanadu/vql/ast.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace {

using namespace zigzag::vortex;
using zigzag::CellRef;
using zigzag::DimVector;

// The AST's clamp is the shared one, not a VQL copy.
static_assert(std::is_same_v<xanadu::vql::RangeClamp, RangeClamp>);

TEST(VortexShapeVocabularyTest, TheCanonicalDimensionNamesLiveInVortex) {
  EXPECT_EQ(viewMarkerDimension, "d.vql.view");
  EXPECT_EQ(shapeMarkerDimension, "d.vql.shape");
  EXPECT_EQ(viewRuleDimension, "d.vql.rule");
  EXPECT_EQ(viewKindDimension, "d.vql.kind");
  EXPECT_EQ(viewToDimension, "d.vql.to");
  EXPECT_EQ(viewNegDimension, "d.vql.neg");
  EXPECT_EQ(viewBidirDimension, "d.vql.bidir");
  EXPECT_EQ(viewDirDimension, "d.vql.dir");
  EXPECT_EQ(viewEpochDimension, "d.vql.epoch");
  EXPECT_EQ(dimensionEdgeDimension, "d.vql.dim");
  EXPECT_EQ(pathMarkerDimension, "d.vql.path");
  EXPECT_EQ(pathStepDimension, "d.vql.step");
  EXPECT_EQ(pathClampDimension, "d.vql.clamp");
  EXPECT_EQ(shapeTargetDimension, "d.vql.target");
  EXPECT_EQ(shapeVoidDimension, "d.vql.void");
  EXPECT_EQ(shapeNestedDimension, "d.vql.nested");
  EXPECT_EQ(shapeLateDimension, "d.vql.late");
  EXPECT_EQ(shapeViaDimension, "d.vql.via");
  EXPECT_EQ(shapeKindDefault, "default");

  const ShapeLimits defaults;
  EXPECT_EQ(defaults.maxRules, defaultShapeMaxRules);
  EXPECT_EQ(defaults.maxDepth, defaultShapeMaxDepth);
  EXPECT_EQ(defaults.maxPathSteps, defaultPathMaxSteps);
  EXPECT_EQ(defaults.reclaimTriggerCells, defaultReclaimTriggerCells);
  EXPECT_EQ(defaults.heldClosureNodes, defaultHeldClosureNodes);
}

TEST(VortexShapeVocabularyTest, EnsureAndFindNameOneSetOfCells) {
  zigzag::ArenaManifold arena;
  VortexCore core(arena);

  const auto view  = ensureViewDimensions(core);
  const auto shape = ensureShapeDimensions(core);
  const auto path  = ensurePathDimensions(core);

  const auto foundView  = findViewDimensions(core);
  const auto foundShape = findShapeDimensions(core);
  const auto foundPath  = findPathDimensions(core);
  ASSERT_TRUE(foundView);
  ASSERT_TRUE(foundShape);
  ASSERT_TRUE(foundPath);
  EXPECT_EQ(foundView->marker, view.marker);
  EXPECT_EQ(foundView->rule, view.rule);
  EXPECT_EQ(foundShape->marker, shape.marker);
  EXPECT_EQ(foundShape->rule, shape.rule);
  EXPECT_EQ(foundShape->epoch, shape.epoch);
  EXPECT_EQ(foundPath->marker, path.marker);
  EXPECT_EQ(foundPath->step, path.step);
  EXPECT_EQ(foundPath->dim, path.dim);
  // The shared dimensions are the same cell in every vocabulary.
  EXPECT_EQ(shape.rule, view.rule);
  EXPECT_EQ(shape.kind, view.kind);
  EXPECT_EQ(shape.epoch, view.epoch);
  EXPECT_EQ(path.dir, view.dir);
  EXPECT_EQ(path.bidir, view.bidir);
  EXPECT_EQ(path.dim, shape.dim);
}

TEST(VortexShapeVocabularyTest, PathCellsMintAndReadInTheSharedLayer) {
  zigzag::ArenaManifold arena;
  VortexCore core(arena);
  const auto dims = ensurePathDimensions(core);

  const std::vector<PathStepSpec> steps{
      {.dimension = "d.fwd"},
      {.dimension     = "d.back",
       .direction     = DimVector::NEG,
       .bidirectional = true,
       .clamp         = RangeClamp{.start = 1, .end = 2}},
  };
  const auto minted = mintPath(core, dims, steps, 64);
  ASSERT_TRUE(minted) << minted.error().message;
  const auto read = readPath(arena, dims, *minted, 64);
  ASSERT_TRUE(read) << read.error().message;
  ASSERT_EQ(read->size(), steps.size());
  EXPECT_EQ((*read)[0].dimension, "d.fwd");
  EXPECT_EQ((*read)[1], steps[1]);
}

TEST(VortexShapeVocabularyTest, ShapeMarkersAndWitnessesReadInTheSharedLayer) {
  zigzag::ArenaManifold arena;
  VortexCore core(arena);
  const auto dims   = ensureShapeDimensions(core);
  const auto handle = arena.makeCell("shape");
  ASSERT_TRUE(arena.link(handle, dims.marker, DimVector::POS, handle));
  recordShapeWitness(arena, dims, handle);
  EXPECT_TRUE(carriesShapeMarker(arena, handle));
  EXPECT_FALSE(staleShapeReason(arena, dims, handle).has_value());
}

} // namespace