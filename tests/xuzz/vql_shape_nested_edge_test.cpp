// The d.vql.nested edge of a composed shape: a rule whose target is a held
// shape handle names that handle by an Int64 box instead of copying its rules
// (design/projects/vql-shape-dispatch-design.md section 11.4). What is pinned:
// the cells grow linearly with the depth, the answers are the copy's, a stale
// inner witness refuses by name, reclamation keeps and renumbers the shared
// handle, and settle carries it without making a second one.
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vql/path_cells.hpp"
#include "common/xanadu/vql/shape_cells.hpp"
#include "common/xanadu/vql/shape_holds.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace {

using namespace xanadu::vql;
using testing::HasSubstr;
using zigzag::CellRef;
using zigzag::DimVector;
using Answer = std::expected<bool, std::string>;

Answer neverAsked(CellRef, bool, std::span<const ShapeMaskRule>) {
  return std::unexpected{std::string{"a presence shape asked the mask probe"}};
}
bool unmetered() { return true; }

/// A composed nest of @p depth levels, each `{ +d.n: $previous }` over a leaf,
/// as one script returning the outermost.
std::string composedScript(const std::size_t depth) {
  std::string script = "let $s0 := { +d.leaf }; ";
  for (std::size_t level = 1; level <= depth; ++level)
    script += "let $s" + std::to_string(level) + " := { +d.n: $s" +
              std::to_string(level - 1) + " }; ";
  return script + "return $s" + std::to_string(depth);
}

/// The same shape written as a literal, which is copied by value by design.
std::string literalShape(const std::size_t depth) {
  std::string open, close;
  for (std::size_t level = 0; level < depth; ++level) {
    open += "+d.n: { ";
    close += " }";
  }
  return "let $s := { " + open + "+d.leaf" + close + " } return $s";
}

struct VQLNestedEdgeTest : testing::Test {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  VQLEngine engine{core};

  void SetUp() override {
    (void)engine.resolveDimension("d.n");
    (void)engine.resolveDimension("d.leaf");
    engine.setShapeLimits({.reclaimTriggerCells = std::size_t{1} << 30});
    // The first shape of a session names the d.vql.* dimensions, which keeps
    // that query's program and pins the arena below it.
    (void)engine.execute("let $warm := { +d.warm } return $warm");
    engine.clearVariables();
  }

  [[nodiscard]] ShapeDimensions shape() const {
    return findShapeDimensions(core).value_or(ShapeDimensions{});
  }
  [[nodiscard]] PathDimensions path() const {
    return findPathDimensions(core).value_or(PathDimensions{});
  }
  CellRef run(const std::string &script) {
    const auto made = engine.tryExecute(script);
    EXPECT_TRUE(made.has_value())
        << script << ": " << (made ? "" : made.error().message);
    return made && made->size() == 1 ? made->front() : zigzag::noCell;
  }
  std::vector<CellRef> rulesOf(const CellRef handle) {
    std::vector<CellRef> rules;
    if (const auto first = arena.linked(handle, shape().rule, DimVector::POS))
      for (const auto rule : zigzag::rank(arena, *first, shape().rule))
        rules.push_back(rule);
    return rules;
  }
  Answer holds(const CellRef candidate, const CellRef handle) {
    return shapeHolds(core, shape(), path(), candidate, handle,
                      engine.shapeLimits(), neverAsked, unmetered);
  }
  /// A chain of @p links d.n links ending in a cell with a d.leaf link.
  CellRef chain(const std::size_t links) {
    const auto n       = *core.findDimension("d.n");
    const auto leaf    = *core.findDimension("d.leaf");
    const CellRef head = arena.makeCell("head");
    CellRef tail       = head;
    for (std::size_t at = 0; at < links; ++at) {
      const CellRef next = arena.makeCell("link");
      EXPECT_TRUE(arena.link(tail, n, DimVector::POS, next));
      tail = next;
    }
    EXPECT_TRUE(arena.link(tail, leaf, DimVector::POS, arena.makeCell("end")));
    return head;
  }
  /// The shape the first rule of @p handle nests.
  std::optional<NestedShape> innerOf(const CellRef handle) {
    const auto rules = rulesOf(handle);
    if (rules.empty()) return std::nullopt;
    return nestedShapeOf(arena, shape(), rules.front());
  }
};

TEST_F(VQLNestedEdgeTest, ACompositionWritesABoxNamingTheHeldHandle) {
  const auto outer = run(composedScript(2));
  const auto inner = innerOf(outer);
  ASSERT_TRUE(inner.has_value());
  ASSERT_TRUE(inner->box.has_value())
      << "a composed nest is shared, not copied";
  // The handle the session holds as $s1, not a second one made for the nest.
  EXPECT_EQ(inner->shape, engine.getVariable("s1").front());
  EXPECT_TRUE(carriesShapeMarker(arena, inner->shape));
  EXPECT_EQ(arena.asInt64(*inner->box),
            static_cast<std::int64_t>(inner->shape));
  // A literal nest is still the rule's own copy.
  const auto literal = innerOf(run(literalShape(2)));
  ASSERT_TRUE(literal.has_value());
  EXPECT_FALSE(literal->box.has_value());
}

// 7(n+1)(n+2)/2 cells with copying (15,015 at depth 64): the second difference
// of the cells added is a constant, so it is zero here.
TEST_F(VQLNestedEdgeTest, CellsGrowLinearlyWithTheDepth) {
  std::vector<std::size_t> added;
  for (std::size_t depth = 1; depth <= 64; ++depth) {
    zigzag::ArenaManifold local;
    zigzag::vortex::VortexCore localCore{local};
    VQLEngine fresh{localCore};
    (void)fresh.resolveDimension("d.n");
    (void)fresh.resolveDimension("d.leaf");
    (void)fresh.execute("let $warm := { +d.warm } return $warm");
    fresh.clearVariables();
    const auto before = local.cellCount();
    ASSERT_TRUE(fresh.tryExecute(composedScript(depth)).has_value()) << depth;
    added.push_back(local.cellCount() - before);
  }
  for (std::size_t at = 2; at < added.size(); ++at)
    EXPECT_EQ(added[at] - added[at - 1], added[at - 1] - added[at - 2])
        << "depth " << at + 1;
  // A level is a handle, its witness, a rule with its kind, three flags and
  // dimension box, and the nested box: nine cells, where a copy is 15,015.
  constexpr std::size_t cellsPerLevel = 9;
  EXPECT_LE(added[63], 64U * cellsPerLevel + cellsPerLevel);
}

TEST_F(VQLNestedEdgeTest, AnswersAreTheLiteralNestsAnswers) {
  const auto composed = run(composedScript(3));
  const auto literal  = run(literalShape(3));
  for (std::size_t links = 0; links <= 5; ++links) {
    const auto candidate = chain(links);
    const auto shared    = holds(candidate, composed);
    const auto copied    = holds(candidate, literal);
    ASSERT_TRUE(shared.has_value()) << shared.error();
    ASSERT_TRUE(copied.has_value()) << copied.error();
    EXPECT_EQ(*shared, *copied) << links << " links";
    EXPECT_EQ(*shared, links == 3) << links << " links";
  }
}

TEST_F(VQLNestedEdgeTest, AQueryOverACompositionAnswersAsTheLiteralDoes) {
  const auto cell = chain(2);
  ASSERT_TRUE(arena.link(core.home(), engine.resolveDimension("d.items"),
                         DimVector::POS, cell));
  const auto composed =
      engine.tryExecute("let $s0 := { +d.leaf }; let $s1 := { +d.n: $s0 }; "
                        "let $s2 := { +d.n: $s1 }; return ##/d.items[$s2]");
  const auto literal = engine.tryExecute("let $l := { +d.n: { +d.n: { +d.leaf "
                                         "} } }; return ##/d.items[$l]");
  ASSERT_TRUE(composed.has_value()) << composed.error().message;
  ASSERT_TRUE(literal.has_value()) << literal.error().message;
  EXPECT_EQ(composed->size(), literal->size());
}

TEST_F(VQLNestedEdgeTest, AStaleInnerWitnessRefusesByName) {
  const auto outer = run(composedScript(2));
  const auto inner = innerOf(outer);
  ASSERT_TRUE(inner.has_value());
  const auto candidate = chain(2);
  ASSERT_EQ(holds(candidate, outer), Answer{true});
  const auto witness =
      *arena.linked(inner->shape, shape().epoch, DimVector::POS);

  // The number is held, but names a cell of another epoch.
  ASSERT_TRUE(arena.setValueBits(witness, xanadu::ValueKind::Int64,
                                 *arena.asInt64(witness) + 1));
  auto refused = holds(candidate, outer);
  ASSERT_FALSE(refused.has_value());
  EXPECT_THAT(refused.error(), HasSubstr("nested in a handle"));
  EXPECT_THAT(refused.error(), HasSubstr("number reused"));
  EXPECT_TRUE(staleShapeReason(arena, shape(), outer).has_value());
}

TEST_F(VQLNestedEdgeTest, AMissingInnerWitnessRefusesAsW2Does) {
  const auto outer = run(composedScript(2));
  const auto inner = innerOf(outer);
  ASSERT_TRUE(inner.has_value());
  zigzag::expectWritten(
      arena.unlink(inner->shape, shape().epoch, DimVector::POS));
  const auto refused = holds(chain(2), outer);
  ASSERT_FALSE(refused.has_value());
  EXPECT_THAT(refused.error(), HasSubstr("has no epoch witness"));
  EXPECT_THAT(refused.error(), HasSubstr("nested in a handle"));
  // The outer handle's own witness is untouched, so the refusal is the inner's.
  EXPECT_TRUE(arena.linked(outer, shape().epoch, DimVector::POS).has_value());
}

TEST_F(VQLNestedEdgeTest, ABoxNamingNoCellRefusesByName) {
  const auto outer = run(composedScript(1));
  const auto inner = innerOf(outer);
  ASSERT_TRUE(inner.has_value() && inner->box.has_value());
  zigzag::expectWritten(
      arena.setValueBits(*inner->box, xanadu::ValueKind::Int64,
                         static_cast<std::uint64_t>(arena.cellCount() + 1000)));
  const auto refused = holds(chain(1), outer);
  ASSERT_FALSE(refused.has_value());
  EXPECT_THAT(refused.error(), HasSubstr("no longer there"));
}

TEST_F(VQLNestedEdgeTest, AShapeComposedFromAStaleHandleIsRefusedAtMint) {
  (void)run("let $a := { +d.leaf } return $a");
  const auto held    = engine.getVariable("a").front();
  const auto witness = *arena.linked(held, shape().epoch, DimVector::POS);
  ASSERT_TRUE(arena.setValueBits(witness, xanadu::ValueKind::Int64, 12345));
  const auto refused = engine.tryExecute("let $b := { +d.n: $a } return $b");
  ASSERT_FALSE(refused.has_value());
  EXPECT_THAT(refused.error().message, HasSubstr("number reused"));
}

/// Garbage first, then the composition, so that a collection moves it.
struct VQLNestedEdgeReclaimTest : VQLNestedEdgeTest {
  /// Rebinds $s0 .. $s(top-1) to numbers, so the session names only $s(top)
  /// and the handles beneath it are named by nothing but its boxes.
  void dropIntermediates(const std::size_t top) {
    std::string script;
    for (std::size_t level = 0; level < top; ++level)
      script += "let $s" + std::to_string(level) + " := 0; ";
    ASSERT_TRUE(engine.tryExecute(script + "return $s0").has_value());
  }
  void makeGarbage() {
    for (int round = 0; round < 12; ++round)
      (void)engine.execute("let $t := { +d.n: " + std::to_string(round) +
                           " } return $t");
  }
};

TEST_F(VQLNestedEdgeReclaimTest, OnlyTheOuterHandleHeldKeepsTheSharedOneAlive) {
  makeGarbage();
  const auto outer       = run(composedScript(4));
  const auto innerBefore = innerOf(outer)->shape;
  // The intermediates are dropped: only $s4 names a handle, and the handles
  // beneath it are named by nothing but its boxes. The host's candidate is
  // made after the last query, as a host's cells are, and kept as a variable.
  dropIntermediates(4);
  const auto candidate = chain(4);
  engine.setVariable("cand", candidate);
  const auto cellsBefore = arena.cellCount();
  std::vector<CellRef> none;
  const auto done = engine.reclaim(none);
  ASSERT_TRUE(done.has_value()) << VQLEngine::toString(done.error().reason);
  EXPECT_LT(done->cellsAfter, cellsBefore);

  const auto moved = engine.getVariable("s4").front();
  const auto inner = innerOf(moved);
  ASSERT_TRUE(inner.has_value() && inner->box.has_value());
  EXPECT_NE(inner->shape, innerBefore) << "the shared handle should have moved";
  EXPECT_TRUE(arena.contains(inner->shape));
  EXPECT_TRUE(carriesShapeMarker(arena, inner->shape));
  EXPECT_EQ(arena.asInt64(*inner->box),
            static_cast<std::int64_t>(inner->shape));
  EXPECT_FALSE(staleShapeReason(arena, shape(), moved).has_value());
  // Every level is still there, and answers as before.
  EXPECT_EQ(holds(engine.getVariable("cand").front(), moved), Answer{true});
  EXPECT_EQ(holds(chain(3), moved), Answer{false});
}

TEST_F(VQLNestedEdgeReclaimTest, ASharedHandleIsKeptOnceHoweverManyShareIt) {
  makeGarbage();
  // Two rules of the outer shape name the same inner handle.
  const auto outer = run("let $s0 := { +d.leaf }; "
                         "let $s1 := { +d.n: $s0, +d.keep: $s0 }; return $s1");
  (void)outer;
  dropIntermediates(1);
  std::vector<CellRef> none;
  const auto done = engine.reclaim(none);
  ASSERT_TRUE(done.has_value()) << VQLEngine::toString(done.error().reason);
  const auto moved = engine.getVariable("s1").front();
  const auto rules = rulesOf(moved);
  ASSERT_EQ(rules.size(), 2U);
  const auto first  = nestedShapeOf(arena, shape(), rules[0]);
  const auto second = nestedShapeOf(arena, shape(), rules[1]);
  ASSERT_TRUE(first && second && first->box && second->box);
  EXPECT_NE(first->box, second->box) << "each rule has a box of its own";
  EXPECT_EQ(first->shape, second->shape);
  EXPECT_FALSE(staleShapeReason(arena, shape(), moved).has_value());
}

TEST_F(VQLNestedEdgeTest, SettleCarriesTheSharedHandleOnceNotACopyOfIt) {
  // One query makes both handles; the inner is held by a variable and by the
  // outer's box, and both must be the one copy settle made.
  const auto outer     = run(composedScript(3));
  const auto innerMost = innerOf(innerOf(innerOf(outer)->shape)->shape);
  ASSERT_TRUE(innerMost.has_value());
  EXPECT_EQ(innerOf(outer)->shape, engine.getVariable("s2").front());
  EXPECT_EQ(innerOf(engine.getVariable("s2").front())->shape,
            engine.getVariable("s1").front());
  EXPECT_EQ(innerMost->shape, engine.getVariable("s0").front())
      << "the leaf is the variable's cell, not a second copy of its rules";
  EXPECT_EQ(rulesOf(innerMost->shape).size(), 1U);
}

} // namespace
