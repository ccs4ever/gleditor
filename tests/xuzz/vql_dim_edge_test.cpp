// The d.vortex.dim edge: a shape rule or path step names its dimension cell, so
// a reader follows one link instead of finding the dimension by its text
// (VortexCore::findDimension walks the d.dims rank). DISABLED_Measure is the
// before/after measurement of design/projects/vql-shape-dispatch-design.md
// section 7.5.9; run it one case per process, Release build, headless:
//   DIM_EDGE_CASE=presence,64,8,0 xuzz_test --gtest_also_run_disabled_tests
//     --gtest_filter='VQLDimEdgeMeasureTest.DISABLED_Measure'
// where the case is kind,rules,dims,unrelated-dimensions.
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <iostream>
#include <limits>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <vector>

#include "common/xanadu/vortex/path_cells.hpp"
#include "common/xanadu/vortex/shape_cells.hpp"
#include "common/xanadu/vortex/shape_holds.hpp"
#include "common/xanadu/vortex/view_cells.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace {

using namespace xanadu::vql;
using namespace zigzag::vortex;
using testing::HasSubstr;
using zigzag::CellRef;
using zigzag::DimVector;
using Answer = std::expected<bool, std::string>;

/// The probe a presence-only shape never calls.
Answer neverAsked(CellRef, bool, std::span<const ShapeMaskRule>) {
  return std::unexpected{std::string{"a presence shape asked the mask probe"}};
}

/// These tests read rules, not cost: no cycle budget stands behind them.
bool unmetered() { return true; }

struct VQLDimEdgeTest : testing::Test {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  VQLEngine engine{core};

  [[nodiscard]] ShapeDimensions shape() const {
    return findShapeDimensions(core).value_or(ShapeDimensions{});
  }
  [[nodiscard]] PathDimensions path() const {
    return findPathDimensions(core).value_or(PathDimensions{});
  }
  CellRef make(const std::string &source) {
    const auto made = engine.tryExecute("let $s := " + source + " return $s");
    EXPECT_TRUE(made.has_value());
    return made ? made->front() : zigzag::noCell;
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
};

// Every dimension rule, at every nesting level, names the cell of the
// dimension its text names, in a handle a query settled (copy-out); a wildcard
// names none.
TEST_F(VQLDimEdgeTest, EveryRuleAtEveryLevelNamesItsDimensionCell) {
  const auto handle = make("{ +d.a, ~d.b, +d.c: { +d.d, +d.e: { +d.f } } }");
  std::size_t read  = 0;
  const auto check  = [&](const CellRef level, const auto &self) -> void {
    for (const auto rule : rulesOf(level)) {
      const auto named =
          readDimensionEdge(arena, shape().dim, rule, "a shape rule");
      ASSERT_TRUE(named.has_value()) << named.error();
      EXPECT_EQ(core.findDimension(arena.textOf(rule)), *named);
      ++read;
      if (const auto inner = arena.linked(rule, shape().nested, DimVector::POS))
        self(*inner, self);
    }
  };
  check(handle, check);
  EXPECT_EQ(read, 6U);
  const auto wild  = make("{ *, +d.a }");
  const auto rules = rulesOf(wild);
  ASSERT_EQ(rules.size(), 2U);
  EXPECT_FALSE(arena.linked(rules[0], shape().dim, DimVector::POS).has_value());
  EXPECT_TRUE(arena.linked(rules[1], shape().dim, DimVector::POS).has_value());
}

// A link evicts, so the edge is a reference cell per rule: many rules over one
// dimension must each keep theirs.
TEST_F(VQLDimEdgeTest, ManyRulesOverOneDimensionEachKeepTheirEdge) {
  const auto handle = make("{ +d.p, +d.p, ~d.p, +d.p: 1 }");
  const auto rules  = rulesOf(handle);
  ASSERT_EQ(rules.size(), 4U);
  const auto expected = core.findDimension("d.p");
  ASSERT_TRUE(expected.has_value());
  for (const auto rule : rules)
    EXPECT_EQ(readDimensionEdge(arena, shape().dim, rule, "a rule"), *expected);
}

TEST_F(VQLDimEdgeTest, EqualShapesStillInternToOneHandleAndHoldAsBefore) {
  const auto first  = make("{ +d.a, +d.b: 1 }");
  const auto second = make("{ +d.a, +d.b: 1 }");
  EXPECT_EQ(first, second);
  EXPECT_EQ(engine.shapeCount(), 1U);
  const auto candidate = arena.makeCell("c");
  for (const auto *name : {"d.a", "d.b"})
    ASSERT_TRUE(arena.link(candidate, *core.findDimension(name), DimVector::POS,
                           arena.makeCell("1")));
  EXPECT_EQ(holds(candidate, first), Answer{true});
}

// The shape is made before anything names its dimension, and a link written
// along it afterwards is seen, as a search by text at the test would have.
TEST_F(VQLDimEdgeTest, ADimensionNamedLaterThanTheShapeIsStillSeen) {
  const auto handle = make("{ +d.later }");
  const auto cell   = arena.makeCell("c");
  EXPECT_EQ(holds(cell, handle), Answer{false});
  ASSERT_TRUE(arena.link(cell, engine.resolveDimension("d.later"),
                         DimVector::POS, arena.makeCell("x")));
  EXPECT_EQ(holds(cell, handle), Answer{true});
}

TEST_F(VQLDimEdgeTest, AMissingEdgeIsRefusedByNameNotSearchedByText) {
  const auto handle = make("{ +d.a, +d.b }");
  const auto cell   = arena.makeCell("c");
  const auto rules  = rulesOf(handle);
  zigzag::expectWritten(arena.unlink(rules[1], shape().dim, DimVector::POS));
  const auto refused = holds(cell, handle);
  ASSERT_FALSE(refused.has_value());
  EXPECT_THAT(refused.error(), HasSubstr("d.vortex.dim"));
  EXPECT_THAT(refused.error(), HasSubstr("'d.b'"));
}

// Nested levels are read too, not only the outermost.
TEST_F(VQLDimEdgeTest, AMissingEdgeInANestedShapeIsRefused) {
  const auto handle = make("{ +d.a: { +d.b } }");
  const auto outer  = rulesOf(handle).front();
  const auto inner  = *arena.linked(outer, shape().nested, DimVector::POS);
  zigzag::expectWritten(
      arena.unlink(rulesOf(inner).front(), shape().dim, DimVector::POS));
  const auto cell = arena.makeCell("c");
  ASSERT_TRUE(arena.link(cell, *core.findDimension("d.a"), DimVector::POS,
                         arena.makeCell("a")));
  const auto refused = holds(cell, handle);
  ASSERT_FALSE(refused.has_value());
  EXPECT_THAT(refused.error(), HasSubstr("d.vortex.dim"));
}

TEST_F(VQLDimEdgeTest, AnEdgeNamingAnotherDimensionIsRefusedNotTrusted) {
  const auto handle = make("{ +d.a }");
  (void)engine.resolveDimension("d.other");
  const auto box =
      *arena.linked(rulesOf(handle)[0], shape().dim, DimVector::POS);
  zigzag::expectWritten(arena.setValueBits(box, xanadu::ValueKind::OpHandle,
                                           *core.findDimension("d.other")));
  const auto refused = holds(arena.makeCell("c"), handle);
  ASSERT_FALSE(refused.has_value());
  EXPECT_THAT(refused.error(), HasSubstr("another name"));
}

TEST_F(VQLDimEdgeTest, APathStepNamesItsDimensionAndAMissingEdgeIsRefused) {
  const auto made = engine.tryExecute("let $p := /+d.fwd[1]; return $p");
  ASSERT_TRUE(made.has_value());
  const auto steps = readPath(arena, path(), made->front(), 8);
  ASSERT_TRUE(steps.has_value());
  EXPECT_EQ(steps->front().cell, core.findDimension("d.fwd"));
  const auto first = *arena.linked(made->front(), path().step, DimVector::POS);
  zigzag::expectWritten(arena.unlink(first, path().dim, DimVector::POS));
  const auto refused = readPath(arena, path(), made->front(), 8);
  ASSERT_FALSE(refused.has_value());
  EXPECT_THAT(refused.error().message, HasSubstr("d.vortex.dim"));
  const auto walked =
      walkPath(core, path(), arena.makeCell("c"), made->front());
  EXPECT_FALSE(walked.has_value());
}

/// A plain cell used as a dimension is the one dimension reclamation moves
/// (34009885): the registered ones sit under the identity floor. A rule's box
/// is pointed at one by hand, as no query writes a shape over such a cell.
struct VQLDimEdgeReclaimTest : VQLDimEdgeTest {
  CellRef held{};
  CellRef axis{};

  void SetUp() override {
    // Named first: a dimension minted after the garbage would pin it.
    (void)engine.resolveDimension("d.hand");
    engine.setShapeLimits({.reclaimTriggerCells = 1U << 20});
    for (int round = 0; round < 15; ++round)
      (void)engine.execute("let $t := { +d.n: " + std::to_string(round) +
                           " } return $t");
    held = make("{ +d.hand }");
    engine.setVariable("held", held);
    axis = arena.makeCell("d.hand");
    const auto box =
        arena.linked(rulesOf(held)[0], shape().dim, DimVector::POS);
    ASSERT_TRUE(box.has_value());
    zigzag::expectWritten(
        arena.setValueBits(*box, xanadu::ValueKind::OpHandle, axis));
  }
};

TEST_F(VQLDimEdgeReclaimTest, ACellUsedAsADimensionIsReachedByTheEdgeAlone) {
  std::vector<CellRef> none;
  ASSERT_TRUE(engine.reclaim(none).has_value());
  const auto handle = engine.getVariable("held").front();
  EXPECT_NE(handle, held) << "the garbage under it should have been dropped";
  const auto named =
      readDimensionEdge(arena, shape().dim, rulesOf(handle)[0], "a rule");
  ASSERT_TRUE(named.has_value()) << named.error();
  EXPECT_NE(*named, axis) << "the dimension cell should have moved";
  EXPECT_EQ(arena.textOf(*named), "d.hand");
}

TEST_F(VQLDimEdgeReclaimTest, TheEdgeFollowsTheMoveAndTheShapeStillHolds) {
  const auto cand = arena.makeCell("cand");
  ASSERT_TRUE(arena.link(cand, axis, DimVector::POS, arena.makeCell("x")));
  engine.setVariable("cand", cand);
  ASSERT_EQ(holds(cand, held), Answer{true});
  std::vector<CellRef> none;
  ASSERT_TRUE(engine.reclaim(none).has_value());
  const auto handle = engine.getVariable("held").front();
  const auto moved  = engine.getVariable("cand").front();
  EXPECT_NE(handle, held);
  EXPECT_EQ(holds(moved, handle), Answer{true});
  EXPECT_EQ(holds(arena.makeCell("bare"), handle), Answer{false});
}

/// Rounds a measured case is timed over, after the warm-up.
constexpr std::size_t measureRuns = 31;
constexpr std::size_t warmupRuns  = 5;
/// Work budget the fuel bisection starts from.
constexpr std::size_t fuelCeiling = std::size_t{1} << 26;

struct MeasureCase {
  std::string kind{"presence"}; // presence | nested
  std::size_t rules{1};         // rule count, or nest depth
  std::size_t dims{8};          // distinct dimensions the rules cycle over
  std::size_t unrelated{0};     // dimensions minted first that no rule names
};

MeasureCase parseCase(const std::string &text) {
  MeasureCase out;
  std::stringstream stream{text};
  std::string field;
  std::size_t at = 0;
  while (std::getline(stream, field, ',')) {
    if (at == 0) out.kind = field;
    if (at == 1) out.rules = std::stoul(field);
    if (at == 2) out.dims = std::stoul(field);
    if (at == 3) out.unrelated = std::stoul(field);
    ++at;
  }
  return out;
}

TEST(VQLDimEdgeMeasureTest, DISABLED_Measure) {
  const char *env = std::getenv("DIM_EDGE_CASE");
  const auto spec = parseCase(env ? env : "presence,1,8");
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  VQLEngine engine{core};
  for (std::size_t i = 0; i < spec.unrelated; ++i)
    (void)engine.resolveDimension("d.x" + std::to_string(i));

  const auto name = [&](const std::size_t i) {
    return "d.p" + std::to_string(i % spec.dims);
  };
  std::string rules;
  if (spec.kind == "nested") {
    std::string open, close;
    for (std::size_t i = 0; i < spec.rules; ++i) {
      open += "+d.n: { ";
      close += " }";
    }
    rules = open + "+d.leaf" + close;
  } else {
    for (std::size_t i = 0; i < spec.rules; ++i)
      rules += (i ? ", +" : "+") + name(i);
  }
  // A candidate that holds every rule.
  const CellRef candidate = arena.makeCell("m");
  if (spec.kind == "nested") {
    CellRef at = candidate;
    for (std::size_t i = 0; i < spec.rules; ++i) {
      const CellRef next = arena.makeCell("n");
      zigzag::expectWritten(
          arena.link(at, engine.resolveDimension("d.n"), DimVector::POS, next));
      at = next;
    }
    zigzag::expectWritten(arena.link(at, engine.resolveDimension("d.leaf"),
                                     DimVector::POS, arena.makeCell("v")));
  } else {
    for (std::size_t i = 0; i < std::min(spec.dims, spec.rules); ++i)
      zigzag::expectWritten(arena.link(candidate,
                                       engine.resolveDimension(name(i)),
                                       DimVector::POS, arena.makeCell("v")));
  }
  const auto made = engine.tryExecute("let $s := { " + rules + " } return $s");
  ASSERT_TRUE(made.has_value());
  ASSERT_EQ(made->size(), 1U);
  const CellRef handle = made->front();

  zigzag::vortex::VortexVM vm(core);
  const auto &limits = engine.shapeLimits();
  const auto out     = arena.makeCell();
  const auto op      = vm.mintOpcode(zigzag::vortex::OpcodeKind::ShapeHolds);
  core.bindInput(op, candidate);
  core.bindInput(op, handle);
  for (const auto operand : {static_cast<std::int64_t>(limits.maxRules),
                             static_cast<std::int64_t>(limits.maxDepth),
                             static_cast<std::int64_t>(limits.maxPathSteps)})
    core.bindInput(op, arena.makeScalarCell(operand));
  core.bindOutput(op, out);
  const auto cursor = vm.spawnCursor(op);
  const auto run    = [&]() -> bool {
    vm.setCursorOpcode(cursor, op);
    return vm.step(cursor).success;
  };
  const auto unlimited = [&] {
    arena.setExecutionLimits(std::numeric_limits<std::uint32_t>::max(),
                             fuelCeiling,
                             std::numeric_limits<std::size_t>::max());
  };
  unlimited();
  std::vector<double> times;
  for (std::size_t i = 0; i < warmupRuns + measureRuns; ++i) {
    const auto start = std::chrono::steady_clock::now();
    ASSERT_TRUE(run());
    const auto elapsed = std::chrono::steady_clock::now() - start;
    if (i >= warmupRuns)
      times.push_back(
          std::chrono::duration<double, std::micro>{elapsed}.count());
  }
  std::ranges::sort(times);
  const auto value = core.render(out);
  ASSERT_TRUE(value && std::holds_alternative<bool>(*value));
  ASSERT_TRUE(std::get<bool>(*value));
  const auto cycles = vm.totalCycles();
  std::size_t low = 0, high = fuelCeiling;
  while (low < high) {
    const auto mid = low + (high - low) / 2;
    arena.setExecutionLimits(std::numeric_limits<std::uint32_t>::max(), mid,
                             std::numeric_limits<std::size_t>::max());
    if (run())
      high = mid;
    else
      low = mid + 1;
  }
  unlimited();
  std::cout << "DIMEDGE " << spec.kind << " rules=" << spec.rules
            << " dims=" << spec.dims << " unrelated=" << spec.unrelated
            << " ops_total=" << cycles / (warmupRuns + measureRuns)
            << " fuel=" << low << " median_us=" << times[times.size() / 2]
            << '\n';
}

} // namespace
