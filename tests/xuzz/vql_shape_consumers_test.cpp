// The static shape consumers and the shapes the run-time reader owns: a held
// shape whose rule targets a path (d.vortex.via) is assigned by apply_shape,
// and a held shape that shares another by a d.vortex.nested box is tested by
// ShapeHolds where the static lowering would need the inner handle's name in
// scope (design/projects/vql-shape-dispatch-design.md section 11.6). What is
// pinned: apply_shape and ShapeHolds agree on a path target, what neither can
// do is refused by name, a deep composed predicate answers as its literal nest
// does, and the cycles the reader charges are still charged.
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "common/xanadu/vortex/path_cells.hpp"
#include "common/xanadu/vortex/shape_cells.hpp"
#include "common/xanadu/vortex/shape_holds.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vql/execution.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace {

using namespace xanadu::vql;
using namespace zigzag::vortex;
using testing::HasSubstr;
using zigzag::CellRef;
using zigzag::DimVector;
using Answer = std::expected<bool, std::string>;

Answer neverAsked(CellRef, bool, std::span<const ShapeMaskRule>) {
  return std::unexpected{std::string{"a presence shape asked the mask probe"}};
}
bool unmetered() { return true; }

/// A composed nest of @p depth levels, each `{ +d.n: $previous }` over a leaf,
/// ending in `return $s<depth>`; @p tail replaces the return when given.
std::string composed(const std::size_t depth, const std::string &tail = "") {
  std::string script = "let $s0 := { +d.leaf }; ";
  for (std::size_t level = 1; level <= depth; ++level)
    script += "let $s" + std::to_string(level) + " := { +d.n: $s" +
              std::to_string(level - 1) + " }; ";
  return script + (tail.empty() ? "return $s" + std::to_string(depth) : tail);
}

/// The same nest written as a literal, which the static lowering copies.
std::string literalNest(const std::size_t depth) {
  std::string open, close;
  for (std::size_t level = 0; level < depth; ++level) {
    open += "+d.n: { ";
    close += " }";
  }
  return "{ " + open + "+d.leaf" + close + " }";
}

/// a, b, c, d on d.items, each with a tag; a and b have a ref the path
/// /+d.ref reaches once, c has none and d's reaches two. Behind them hang
/// chains of 0..maxChain d.n links ending in a d.leaf cell, so the shape of
/// depth k holds at exactly the chain of k links.
struct VQLShapeConsumersTest : testing::Test {
  static constexpr std::size_t maxChain = 14;
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  VQLEngine engine{core};
  QueryExecutor executor{engine, vm};
  zigzag::DimRef items = engine.resolveDimension("d.items");
  zigzag::DimRef tag   = engine.resolveDimension("d.tag");
  zigzag::DimRef ref   = engine.resolveDimension("d.ref");
  zigzag::DimRef mark  = engine.resolveDimension("d.mark");
  zigzag::DimRef n     = engine.resolveDimension("d.n");
  zigzag::DimRef leaf  = engine.resolveDimension("d.leaf");
  CellRef a{arena.makeCell("a")};
  CellRef b{arena.makeCell("b")};
  CellRef c{arena.makeCell("c")};
  CellRef d{arena.makeCell("d")};
  std::vector<CellRef> chains;

  void SetUp() override {
    CellRef last = core.home();
    for (const CellRef cell : {a, b, c, d}) {
      ASSERT_TRUE(arena.link(last, items, DimVector::POS, cell));
      last = cell;
    }
    const auto attach = [&](const CellRef owner, const zigzag::DimRef dim,
                            const char *text) {
      const auto cell = arena.makeCell(text);
      EXPECT_TRUE(arena.link(owner, dim, DimVector::POS, cell));
      return cell;
    };
    for (const CellRef cell : {a, b, c, d}) attach(cell, tag, "red");
    attach(a, ref, "red");
    attach(b, ref, "blue");
    const auto first = attach(d, ref, "red");
    attach(first, ref, "red");
    for (std::size_t links = 0; links <= maxChain; ++links) {
      const CellRef head = arena.makeCell("head");
      CellRef tail       = head;
      for (std::size_t at = 0; at < links; ++at) tail = attach(tail, n, "link");
      attach(tail, leaf, "end");
      EXPECT_TRUE(arena.link(last, items, DimVector::POS, head));
      last = head;
      chains.push_back(head);
    }
    // The first shape of a session names the shape dimensions, which keeps
    // that query's program and pins the arena below it.
    (void)engine.execute("let $warm := { +d.warm } return $warm");
  }

  [[nodiscard]] ShapeDimensions shape() const {
    return findShapeDimensions(core).value_or(ShapeDimensions{});
  }
  [[nodiscard]] PathDimensions path() const {
    return findPathDimensions(core).value_or(PathDimensions{});
  }
  CellRef handleOf(const std::string &query) {
    const auto result = engine.tryExecute(query);
    EXPECT_TRUE(result.has_value())
        << query << ": " << (result ? "" : result.error().message);
    return result && result->size() == 1 ? result->front() : zigzag::noCell;
  }
  std::string refusal(const std::string &query) {
    const auto result = executor.execute(query);
    EXPECT_FALSE(result.has_value()) << query;
    return result ? "" : result.error().message;
  }
  std::vector<CellRef> run(const std::string &query) {
    const auto result = executor.execute(query);
    EXPECT_TRUE(result.has_value())
        << query << ": " << (result ? "" : result.error().message);
    return result ? *result : std::vector<CellRef>{};
  }
  Answer holds(const CellRef candidate, const CellRef handle) {
    return shapeHolds(core, shape(), path(), candidate, handle,
                      engine.shapeLimits(), neverAsked, unmetered);
  }
  /// The chain heads a predicate keeps, as chain lengths.
  std::vector<std::size_t> lengthsKept(const std::string &query) {
    std::vector<std::size_t> lengths;
    for (const CellRef kept : run(query))
      for (std::size_t at = 0; at < chains.size(); ++at)
        if (chains[at] == kept) lengths.push_back(at);
    return lengths;
  }
  /// What running @p query cost the machine, in cycles.
  std::uint64_t cyclesOf(const std::string &query) {
    const auto before = vm.totalCycles();
    (void)run(query);
    return vm.totalCycles() - before;
  }
};

// -- (a) a path target is assigned where it can be resolved
// ---------------------------------------------------------

TEST_F(VQLShapeConsumersTest,
       ApplyShapeAssignsAHeldPathTargetAsAnInlineOneDoes) {
  // The mask keeps only what the shape names, so the shape names the tag its
  // path reads and the answer ShapeHolds gives can be compared afterwards.
  const auto handle =
      handleOf("let $s := { +d.tag, +d.mark: /+d.tag } return $s");
  engine.setVariable("held", handle);
  engine.setVariable("one", a);
  engine.setVariable("two", b);
  const auto tagA = arena.linked(a, tag, DimVector::POS);
  const auto tagB = arena.linked(b, tag, DimVector::POS);
  EXPECT_EQ(holds(a, handle), Answer{false});
  run("apply_shape($one, $held)");
  run("apply_shape($two, { +d.tag, +d.mark: /+d.tag })");
  // Each subject links its mark to the cell its path reaches: the held shape
  // and the literal alike.
  EXPECT_EQ(arena.linked(a, mark, DimVector::POS), tagA);
  EXPECT_EQ(arena.linked(b, mark, DimVector::POS), tagB);
  ASSERT_TRUE(tagA.has_value());
  // And the run-time reader agrees on the answer the assignment made true.
  EXPECT_EQ(holds(a, handle), Answer{true});
  EXPECT_EQ(holds(b, handle), Answer{true});
}

TEST_F(VQLShapeConsumersTest, ApplyShapeTakesAPathValueHeldByAVariable) {
  const auto path = handleOf("let $p := /+d.tag; return $p");
  engine.setVariable("p", path);
  const auto handle = handleOf("let $s := { +d.tag, +d.mark: $p } return $s");
  engine.setVariable("held", handle);
  engine.setVariable("one", a);
  const auto tagA = arena.linked(a, tag, DimVector::POS);
  run("apply_shape($one, $held)");
  EXPECT_EQ(arena.linked(a, mark, DimVector::POS), tagA);
  EXPECT_EQ(holds(a, handle), Answer{true});
}

TEST_F(VQLShapeConsumersTest, ApplyShapeKeepsAPathRuleBesideAScalarRule) {
  const auto handle = handleOf(
      "let $s := { +d.tag, +d.mark: /+d.tag, +d.flag: \"on\" } return $s");
  engine.setVariable("held", handle);
  engine.setVariable("one", a);
  const auto tagA = arena.linked(a, tag, DimVector::POS);
  run("apply_shape($one, $held)");
  EXPECT_EQ(arena.linked(a, mark, DimVector::POS), tagA);
  const auto flag = *core.findDimension("d.flag");
  const auto on   = arena.linked(a, flag, DimVector::POS);
  ASSERT_TRUE(on.has_value());
  EXPECT_EQ(arena.textOf(*on), "on");
}

TEST_F(VQLShapeConsumersTest, ApplyShapeComposesAPathShapeInBraces) {
  const auto handle = handleOf("let $s := { +d.mark: /+d.tag } return $s");
  engine.setVariable("held", handle);
  engine.setVariable("one", a);
  const auto tagA = arena.linked(a, tag, DimVector::POS);
  run("apply_shape($one, { $held, +d.tag })");
  EXPECT_EQ(arena.linked(a, mark, DimVector::POS), tagA);
}

TEST_F(VQLShapeConsumersTest, ApplyShapeRefusesAPathThatReachesSeveralCells) {
  const auto handle = handleOf("let $s := { +d.mark: /+d.ref } return $s");
  engine.setVariable("held", handle);
  engine.setVariable("many", d);
  // ShapeHolds refuses a path reaching several (Q10) once the cell has the
  // link to compare with; the assignment refuses it before writing.
  EXPECT_THAT(refusal("apply_shape($many, $held)"),
              HasSubstr("reaches several cells"));
  EXPECT_FALSE(arena.linked(d, mark, DimVector::POS).has_value());
}

TEST_F(VQLShapeConsumersTest, ApplyShapeRefusesAPathThatReachesNothing) {
  const auto handle = handleOf("let $s := { +d.mark: /+d.ref } return $s");
  engine.setVariable("held", handle);
  engine.setVariable("none", c);
  // The reader says no match; a link needs a partner, so the write refuses.
  EXPECT_EQ(holds(c, handle), Answer{false});
  EXPECT_THAT(refusal("apply_shape($none, $held)"),
              HasSubstr("reaches no cell"));
  EXPECT_FALSE(arena.linked(c, mark, DimVector::POS).has_value());
}

TEST_F(VQLShapeConsumersTest, ApplyShapeAppliesEachSubjectsOwnPath) {
  const auto handle = handleOf("let $s := { +d.mark: /+d.ref } return $s");
  engine.setVariable("held", handle);
  engine.setVariable("both", std::vector<CellRef>{a, b});
  const auto refA = arena.linked(a, ref, DimVector::POS);
  const auto refB = arena.linked(b, ref, DimVector::POS);
  run("apply_shape($both, $held)");
  EXPECT_EQ(arena.linked(a, mark, DimVector::POS), refA);
  EXPECT_EQ(arena.linked(b, mark, DimVector::POS), refB);
  EXPECT_NE(refA, refB);
}

TEST_F(VQLShapeConsumersTest, ApplyShapeRefusesAStalePathByName) {
  const auto handle = handleOf("let $s := { +d.mark: /+d.ref } return $s");
  engine.setVariable("held", handle);
  const auto vias =
      viaTargets(arena, shape(), handle).value_or(std::vector<CellRef>{});
  ASSERT_EQ(vias.size(), 1u);
  // Take the path's witness away: a reader refuses it, so does the lowering.
  const auto pathDims = path();
  EXPECT_TRUE(arena.unlink(vias.front(), pathDims.epoch, DimVector::POS));
  engine.setVariable("one", a);
  EXPECT_THAT(refusal("apply_shape($one, $held)"), HasSubstr("path"));
}

TEST_F(VQLShapeConsumersTest, ProjectAndNestingRefuseAPathTargetByName) {
  const auto handle = handleOf("let $s := { +d.mark: /+d.ref } return $s");
  engine.setVariable("held", handle);
  engine.setVariable("one", a);
  // project takes a mask and refuses every target; a path is a target.
  EXPECT_THAT(refusal("project($one, $held)"), HasSubstr("path target"));
  EXPECT_THAT(refusal("project($one, { $held, +d.tag })"),
              HasSubstr("path target"));
  // A path target is not nested under another shape's rule.
  EXPECT_THAT(refusal("let $s := { +d.n: $held } return $s"),
              HasSubstr("path target"));
  // Nor does a bare predicate compose it with a rule of its own.
  EXPECT_THAT(refusal("##/d.items[{ $held, +d.tag }]"),
              HasSubstr("path target"));
}

// -- (b) a deep composed predicate is the reader's
// ---------------------------------------------------------

TEST_F(VQLShapeConsumersTest,
       ADeepComposedPredicateAnswersAsItsLiteralNestDoes) {
  for (const std::size_t depth : {1u, 2u, 3u, 4u, 6u, 12u}) {
    const auto composedKept = lengthsKept(
        composed(depth, "return ##/d.items[$s" + std::to_string(depth) + "]"));
    const auto literalKept =
        lengthsKept("##/d.items[" + literalNest(depth) + "]");
    EXPECT_EQ(composedKept, literalKept) << "depth " << depth;
    EXPECT_EQ(composedKept, (std::vector<std::size_t>{depth}))
        << "depth " << depth;
  }
}

TEST_F(VQLShapeConsumersTest, ADeepComposedHandleHeldAcrossQueriesIsTested) {
  // The handle outlives the variables it was composed from, so the table's
  // copy names variables that are no longer bound: only the cells say what it
  // holds.
  const auto handle = handleOf(composed(9));
  engine.setVariable("held", handle);
  EXPECT_EQ(lengthsKept("##/d.items[$held]"), (std::vector<std::size_t>{9}));
  // The same through a quantifier, which compiles the predicate the same way.
  EXPECT_THAT(run("count(##/d.items[$held])"), testing::SizeIs(1));
}

TEST_F(VQLShapeConsumersTest, ADeepComposedHandleIsATargetInABracedShape) {
  const auto handle = handleOf(composed(7));
  engine.setVariable("held", handle);
  // One more level, written at the use: the target is the held shape.
  EXPECT_EQ(lengthsKept("##/d.items[{ +d.n: $held }]"),
            (std::vector<std::size_t>{8}));
  // Beside an ordinary rule on the same cell.
  EXPECT_EQ(lengthsKept("##/d.items[{ +d.n: $held, +d.leaf }]"),
            (std::vector<std::size_t>{}));
}

TEST_F(VQLShapeConsumersTest, ARuleReadThroughTheBoxIsStillChargedACycle) {
  // Held by a variable as soon as it is made, or the next query reclaims it.
  const auto shallow = handleOf(composed(2));
  engine.setVariable("shallow", shallow);
  const auto deep = handleOf(composed(10));
  engine.setVariable("deep", deep);
  const auto cheap     = cyclesOf("##/d.items[$shallow]");
  const auto expensive = cyclesOf("##/d.items[$deep]");
  // The deep nest has eight more rules per candidate that gets that far, each
  // read costing one cycle.
  EXPECT_GE(expensive, cheap + 8);
}

TEST_F(VQLShapeConsumersTest, ADeepComposedPredicateIsStoppedByTheCycleLimit) {
  const auto handle = handleOf(composed(10));
  engine.setVariable("held", handle);
  QueryExecutor limited{engine, vm, {.maxCycles = 40}};
  const auto result = limited.execute("##/d.items[$held]");
  ASSERT_FALSE(result.has_value());
  EXPECT_THAT(result.error().message, HasSubstr("cycle"));
}

TEST_F(VQLShapeConsumersTest, AStaleSharedHandleIsRefusedByNameWhereItIsUsed) {
  const auto handle = handleOf(composed(3));
  engine.setVariable("held", handle);
  const auto rules = arena.linked(handle, shape().rule, DimVector::POS);
  ASSERT_TRUE(rules.has_value());
  const auto inner = nestedShapeOf(arena, shape(), *rules);
  ASSERT_TRUE(inner.has_value());
  EXPECT_TRUE(arena.unlink(inner->shape, shape().epoch, DimVector::POS));
  EXPECT_THAT(refusal("##/d.items[$held]"), HasSubstr("epoch witness"));
}

} // namespace
