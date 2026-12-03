// P1 ShapeHolds: the opcode that tests whether a cell holds a shape handle's
// rules, read from the shape's cells, and the wiring of a path as a shape
// target (d.vql.via) through the bounded walker. The match reading is the
// compiled predicate's (a captured scalar compared by value, d.vql.void never
// matching, an unbound `$name` a binder), the witnesses are checked where the
// shape is specialised, where it runs and where settle() copies it out, and
// every place a new opcode must be known is pinned.
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vagent/meta.hpp"
#include "common/xanadu/vortex/mesh_evaluator.hpp"
#include "common/xanadu/vortex/mesh_result.hpp"
#include "common/xanadu/vortex/program_export.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vpl/compiler.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/vql/path_cells.hpp"
#include "common/xanadu/vql/shape_cells.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace {

using namespace xanadu::vql;
using testing::HasSubstr;
using zigzag::CellRef;
using zigzag::DimVector;
using zigzag::vortex::CellValue;
using zigzag::vortex::OpcodeKind;

/// Items a, b, c hang off home on d.items. Each has a tag and, except c, a
/// ref the path /+d.ref reaches: a's ref equals its tag, b's differs, c has
/// none. d's ref leads to two cells, so a path over it reaches several.
struct VQLShapeHoldsTest : testing::Test {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  VQLEngine engine{core};
  zigzag::DimRef items = engine.resolveDimension("d.items");
  zigzag::DimRef tag   = engine.resolveDimension("d.tag");
  zigzag::DimRef ref   = engine.resolveDimension("d.ref");
  zigzag::DimRef sub   = engine.resolveDimension("d.sub");
  zigzag::DimRef fwd   = engine.resolveDimension("d.fwd");
  CellRef a{arena.makeCell("a")};
  CellRef b{arena.makeCell("b")};
  CellRef c{arena.makeCell("c")};
  CellRef d{arena.makeCell("d")};

  void SetUp() override {
    ASSERT_TRUE(arena.link(core.home(), items, DimVector::POS, a));
    ASSERT_TRUE(arena.link(a, items, DimVector::POS, b));
    ASSERT_TRUE(arena.link(b, items, DimVector::POS, c));
    ASSERT_TRUE(arena.link(c, items, DimVector::POS, d));
    const auto tagged = [&](const CellRef owner, const char *text) -> CellRef {
      const auto cell = arena.makeCell(text);
      EXPECT_TRUE(arena.link(owner, tag, DimVector::POS, cell));
      return cell;
    };
    static_cast<void>(tagged(a, "red"));
    const auto blueTag = tagged(b, "blue");
    static_cast<void>(tagged(c, "red"));
    static_cast<void>(tagged(d, "red"));
    ASSERT_TRUE(arena.link(blueTag, sub, DimVector::POS, arena.makeCell("s")));
    ASSERT_TRUE(arena.link(a, ref, DimVector::POS, arena.makeCell("red")));
    ASSERT_TRUE(arena.link(b, ref, DimVector::POS, arena.makeCell("red")));
    // d's ref is followed by a second cell on the same rank, so the walk
    // from d reaches two cells.
    const auto first = arena.makeCell("red");
    ASSERT_TRUE(arena.link(d, ref, DimVector::POS, first));
    ASSERT_TRUE(arena.link(first, ref, DimVector::POS, arena.makeCell("red")));
  }

  [[nodiscard]] PathDimensions pathDims() const {
    return findPathDimensions(core).value_or(PathDimensions{});
  }
  [[nodiscard]] ShapeDimensions shapeDims() const {
    return findShapeDimensions(core).value_or(ShapeDimensions{});
  }

  /// The handle a query returns.
  CellRef handleOf(const std::string &query) {
    const auto result = engine.tryExecute(query);
    EXPECT_TRUE(result.has_value())
        << query << ": " << (result ? "" : result.error().message);
    if (!result || result->size() != 1) return zigzag::noCell;
    return result->front();
  }

  std::string refusal(const std::string &query) {
    const auto result = engine.tryExecute(query);
    EXPECT_FALSE(result.has_value()) << query;
    return result ? "" : result.error().message;
  }

  std::vector<CellRef> run(const std::string &query) {
    const auto result = engine.tryExecute(query);
    EXPECT_TRUE(result.has_value())
        << query << ": " << (result ? "" : result.error().message);
    return result ? *result : std::vector<CellRef>{};
  }

  struct Answer {
    zigzag::vortex::ExecutionResult execution;
    std::optional<bool> holds;
  };

  /// A ShapeHolds opcode with the ceilings given, as the compiler emits it,
  /// and the cell it answers in.
  struct Minted {
    CellRef op;
    CellRef out;
  };
  Minted mint(const CellRef candidate, const CellRef handle,
              const ShapeLimits &limits) {
    const auto out = arena.makeCell();
    const auto op  = vm.mintOpcode(OpcodeKind::ShapeHolds);
    core.bindInput(op, candidate);
    core.bindInput(op, arena.makeScalarCell(static_cast<std::int64_t>(handle)));
    core.bindInput(
        op, arena.makeScalarCell(static_cast<std::int64_t>(limits.maxRules)));
    core.bindInput(
        op, arena.makeScalarCell(static_cast<std::int64_t>(limits.maxDepth)));
    core.bindInput(op, arena.makeScalarCell(
                           static_cast<std::int64_t>(limits.maxPathSteps)));
    core.bindOutput(op, out);
    return {.op = op, .out = out};
  }

  [[nodiscard]] std::optional<bool> answerIn(const CellRef out) const {
    if (const auto value = core.render(out))
      if (const auto *flag = std::get_if<bool>(&*value)) return *flag;
    return std::nullopt;
  }

  /// One ShapeHolds run with the ceilings given, as the compiler emits it.
  Answer ask(const CellRef candidate, const CellRef handle,
             const ShapeLimits &limits = {}) {
    const auto [op, out] = mint(candidate, handle, limits);
    Answer answer{.execution = vm.step(vm.spawnCursor(op)), .holds = {}};
    if (answer.execution.success) answer.holds = answerIn(out);
    return answer;
  }

  /// One run() of the opcode under @p maxCycles, and the cycles it cost.
  struct Metered {
    zigzag::vortex::ExecutionResult execution;
    std::uint64_t cycles;
    std::optional<bool> holds;
  };
  Metered ranWithin(const CellRef candidate, const CellRef handle,
                    const std::size_t maxCycles,
                    const ShapeLimits &limits = {}) {
    const auto [op, out] = mint(candidate, handle, limits);
    const auto before    = vm.totalCycles();
    Metered metered{.execution = vm.run(vm.spawnCursor(op), maxCycles),
                    .cycles    = 0,
                    .holds     = {}};
    metered.cycles = vm.totalCycles() - before;
    if (metered.execution.success) metered.holds = answerIn(out);
    return metered;
  }

  /// The four candidates a, b, c, d as the opcode answers them.
  std::vector<bool> over(const CellRef handle, const ShapeLimits &limits = {}) {
    std::vector<bool> answers;
    for (const CellRef candidate : {a, b, c, d}) {
      const auto answer = ask(candidate, handle, limits);
      EXPECT_TRUE(answer.execution.success) << answer.execution.errorMessage;
      answers.push_back(answer.holds.value_or(false));
    }
    return answers;
  }

  /// The reason the opcode refused, empty when it did not.
  std::string refused(const CellRef candidate, const CellRef handle,
                      const ShapeLimits &limits = {}) {
    const auto answer = ask(candidate, handle, limits);
    EXPECT_FALSE(answer.execution.success);
    return answer.execution.errorMessage;
  }
};

using Bools = std::vector<bool>;

// -- the match reading
// ---------------------------------------------------------

TEST_F(VQLShapeHoldsTest, APresenceRuleHoldsWhereTheLinkIs) {
  EXPECT_EQ(over(handleOf("let $s := { +d.tag } return $s")),
            (Bools{true, true, true, true}));
  EXPECT_EQ(over(handleOf("let $s := { +d.ref } return $s")),
            (Bools{true, true, false, true}));
}

TEST_F(VQLShapeHoldsTest, ACapturedScalarMatchesByValueAndMismatchFails) {
  EXPECT_EQ(over(handleOf("let $s := { +d.tag: \"red\" } return $s")),
            (Bools{true, false, true, true}));
  EXPECT_EQ(over(handleOf("let $s := { +d.tag: \"blue\" } return $s")),
            (Bools{false, true, false, false}));
}

TEST_F(VQLShapeHoldsTest, AComputedTargetIsComparedAsTheValueItHadAtMint) {
  engine.setVariable("want", arena.makeCell("red"));
  const auto handle = handleOf("let $s := { +d.tag: $want } return $s");
  // Rebinding what it read changes nothing the shape matches.
  engine.setVariable("want", arena.makeCell("blue"));
  EXPECT_EQ(over(handle), (Bools{true, false, true, true}));
}

TEST_F(VQLShapeHoldsTest, ANumberAndItsTextCompareByValue) {
  const auto five = arena.makeScalarCell(std::int64_t{5});
  const auto n    = engine.resolveDimension("d.n");
  ASSERT_TRUE(arena.link(a, n, DimVector::POS, five));
  ASSERT_TRUE(arena.link(b, n, DimVector::POS, arena.makeScalarCell(5.0)));
  EXPECT_EQ(over(handleOf("let $s := { +d.n: 5 } return $s")),
            (Bools{true, true, false, false}));
}

TEST_F(VQLShapeHoldsTest, NoValueAtMintIsTheVoidMarkerAndNeverMatches) {
  const auto handle = handleOf("let $s := { +d.tag: ##/+d.missing } return $s");
  EXPECT_EQ(over(handle), (Bools{false, false, false, false}));
}

TEST_F(VQLShapeHoldsTest, AnUnboundNameIsABinderWhichOnlyNeedsTheLink) {
  EXPECT_EQ(over(handleOf("let $s := { +d.ref: $t } return $s")),
            (Bools{true, true, false, true}));
}

TEST_F(VQLShapeHoldsTest, ANestedShapeMustHoldOfTheNeighbour) {
  EXPECT_EQ(over(handleOf("let $s := { +d.tag: { +d.sub } } return $s")),
            (Bools{false, true, false, false}));
  EXPECT_EQ(over(handleOf("let $s := { +d.tag: { !d.sub } } return $s")),
            (Bools{true, false, true, true}));
}

TEST_F(VQLShapeHoldsTest, AbsenceBidirectionAndTheWildcardForms) {
  EXPECT_EQ(over(handleOf("let $s := { !d.ref } return $s")),
            (Bools{false, false, true, false}));
  EXPECT_EQ(over(handleOf("let $s := { ~d.tag: \"red\" } return $s")),
            (Bools{true, false, true, true}));
  // `{*, ...}` needs a link; `{}` and `{!*}` are exact.
  EXPECT_EQ(over(handleOf("let $s := { * } return $s")),
            (Bools{true, true, true, true}));
  EXPECT_EQ(over(handleOf("let $s := { !* } return $s")),
            (Bools{false, false, false, false}));
  EXPECT_EQ(over(handleOf("let $s := { !*, +d.tag, ~d.items, +d.ref } "
                          "return $s")),
            (Bools{true, true, false, true}));
  // Exactness counts every link: a's own link back to home is not allowed.
  EXPECT_EQ(over(handleOf("let $s := { !*, +d.tag, +d.items, +d.ref } "
                          "return $s")),
            (Bools{false, false, false, false}));
}

TEST_F(VQLShapeHoldsTest, TheOpcodeAnswersWhatTheCompiledPredicateDoes) {
  // The same shapes through the compiled predicate, which is the oracle.
  for (const char *shape :
       {"{ +d.tag }", "{ +d.tag: \"red\" }", "{ !d.ref }",
        "{ +d.tag: { +d.sub } }", "{ !*, +d.tag, ~d.items, +d.ref }",
        "{ !*, +d.tag, +d.items }", "{ *, +d.tag }", "{ ~d.tag: \"blue\" }"}) {
    SCOPED_TRACE(shape);
    const auto handle =
        handleOf(std::string{"let $s := "} + shape + " return $s");
    std::vector<CellRef> expected;
    for (const CellRef item : {a, b, c, d})
      if (ask(item, handle).holds == true) expected.push_back(item);
    EXPECT_EQ(run(std::string{"##/d.items["} + shape + "]"), expected);
  }
}

// -- a path as a shape target
// ------------------------------------------------------

TEST_F(VQLShapeHoldsTest, APathTargetIsOneEdgeToARuleOwnedPathCell) {
  const auto handle =
      handleOf("let $p := /+d.ref; let $s := { +d.tag: $p } return $s");
  ASSERT_NE(handle, zigzag::noCell);
  const auto first = arena.linked(handle, shapeDims().rule, DimVector::POS);
  ASSERT_TRUE(first.has_value());
  const auto via = arena.linked(*first, shapeDims().via, DimVector::POS);
  ASSERT_TRUE(via.has_value());
  EXPECT_TRUE(isPathCell(arena, pathDims(), *via));
  EXPECT_FALSE(stalePathReason(arena, pathDims(), *via).has_value());
  EXPECT_FALSE(arena.linked(*first, shapeDims().target, DimVector::POS));
  EXPECT_EQ(
      arena.textOf(*arena.linked(*first, shapeDims().kind, DimVector::POS)),
      "dim");
}

TEST_F(VQLShapeHoldsTest, APathTargetMatchesTheNeighbourByValue) {
  const auto handle =
      handleOf("let $p := /+d.ref; let $s := { +d.tag: $p } return $s");
  // a: tag red = ref red. b: blue vs red. c: the path reaches nothing, so
  // the rule fails. d: the path reaches two cells, which refuses.
  EXPECT_TRUE(ask(a, handle).holds == true);
  EXPECT_TRUE(ask(b, handle).holds == false);
  EXPECT_TRUE(ask(c, handle).holds == false);
  EXPECT_THAT(refused(d, handle), HasSubstr("exactly one"));
}

TEST_F(VQLShapeHoldsTest, AnInlineFunctorIsATargetToo) {
  const auto handle = handleOf("let $s := { +d.tag: /+d.ref[1] } return $s");
  EXPECT_TRUE(ask(a, handle).holds == true);
  EXPECT_TRUE(ask(b, handle).holds == false);
  // A clamp makes the walk from d reach one cell.
  EXPECT_TRUE(ask(d, handle).holds == true);
}

TEST_F(VQLShapeHoldsTest, APathValueHeldBySessionVariableIsATargetToo) {
  const auto path = handleOf("let $p := /+d.ref; return $p");
  engine.setVariable("held", path);
  const auto handle = handleOf("let $s := { +d.tag: $held } return $s");
  EXPECT_TRUE(ask(a, handle).holds == true);
  EXPECT_TRUE(ask(b, handle).holds == false);
}

TEST_F(VQLShapeHoldsTest, ABareBracketPredicateTestsAHeldPathShape) {
  EXPECT_EQ(run("let $p := /+d.ref[1]; let $s := { +d.tag: $p }; "
                "return ##/d.items[$s]"),
            (std::vector<CellRef>{a, d}));
  const auto handle = handleOf("let $s := { +d.tag: /+d.ref[1] } return $s");
  engine.setVariable("held", handle);
  EXPECT_EQ(run("##/d.items[$held]"), (std::vector<CellRef>{a, d}));
  // Beside ordinary rules in the same shape.
  const auto both =
      handleOf("let $s := { +d.tag: /+d.ref[1], +d.items } return $s");
  engine.setVariable("both", both);
  EXPECT_EQ(run("##/d.items[$both]"), (std::vector<CellRef>{a}));
}

TEST_F(VQLShapeHoldsTest, AFreeVariableInAPathTargetStaysRefused) {
  EXPECT_THAT(refusal("let $n := 1; let $p := /+d.ref[$n]; "
                      "let $s := { +d.tag: $p } return $s"),
              HasSubstr("$p"));
  EXPECT_THAT(refusal("let $n := 1; let $s := { +d.tag: /+d.ref[$n] } "
                      "return $s"),
              HasSubstr("closed functor"));
}

TEST_F(VQLShapeHoldsTest,
       StaticConsumersOtherThanApplyShapeRefuseAPathShapeByName) {
  const auto handle = handleOf("let $s := { +d.tag: /+d.ref[1] } return $s");
  engine.setVariable("held", handle);
  EXPECT_THAT(refusal("##/d.items[{ $held, +d.items }]"),
              HasSubstr("path target"));
  EXPECT_THAT(refusal("project($a, $held)"), HasSubstr("path target"));
  // apply_shape alone reads a path target (it applies it to each subject, see
  // vql_shape_consumers_test.cpp), so it is no longer refused for one.
}

// -- ceilings
// -------------------------------------------------------------------

TEST_F(VQLShapeHoldsTest, ThePathStepCeilingIsHonouredByMintAndByTheOpcode) {
  const auto handle =
      handleOf("let $s := { +d.tag: /+d.items/+d.items } return $s");
  ShapeLimits lowered  = {};
  lowered.maxPathSteps = 1;
  EXPECT_THAT(refused(a, handle, lowered), HasSubstr("vql.path.max_steps"));
  // And a mint under a lowered ceiling refuses before any cell.
  ShapeLimits engineLimits  = engine.shapeLimits();
  engineLimits.maxPathSteps = 1;
  engine.setShapeLimits(engineLimits);
  EXPECT_THAT(refusal("let $s := { +d.tag: /+d.items/+d.items } return $s"),
              HasSubstr("vql.path.max_steps"));
}

TEST_F(VQLShapeHoldsTest, TheRuleCeilingIsHonouredByTheOpcode) {
  const auto handle   = handleOf("let $s := { +d.tag, +d.ref, +d.items } "
                                   "return $s");
  ShapeLimits lowered = {};
  lowered.maxRules    = 2;
  EXPECT_THAT(refused(a, handle, lowered), HasSubstr("maximum size 2 rules"));
  lowered.maxRules = 3;
  EXPECT_TRUE(ask(a, handle, lowered).holds == true);
}

TEST_F(VQLShapeHoldsTest, TheDepthCeilingIsHonouredByTheOpcode) {
  const auto handle =
      handleOf("let $s := { +d.tag: { +d.sub: { +d.tag } } } return $s");
  ShapeLimits lowered = {};
  lowered.maxDepth    = 1;
  EXPECT_THAT(refused(b, handle, lowered),
              HasSubstr("maximum nesting depth 1"));
  lowered.maxDepth = 2;
  EXPECT_TRUE(ask(b, handle, lowered).execution.success);
}

TEST_F(VQLShapeHoldsTest, ANegativeCeilingOrAMissingOperandRefuses) {
  const auto handle = handleOf("let $s := { +d.tag } return $s");
  const auto op     = vm.mintOpcode(OpcodeKind::ShapeHolds);
  core.bindInput(op, a);
  core.bindInput(op, arena.makeScalarCell(static_cast<std::int64_t>(handle)));
  core.bindOutput(op, arena.makeCell());
  const auto short_ = vm.step(vm.spawnCursor(op));
  EXPECT_FALSE(short_.success);
  EXPECT_THAT(short_.errorMessage, HasSubstr("ceilings"));
  const auto negative = vm.mintOpcode(OpcodeKind::ShapeHolds);
  core.bindInput(negative, a);
  core.bindInput(negative,
                 arena.makeScalarCell(static_cast<std::int64_t>(handle)));
  for (const std::int64_t value :
       {std::int64_t{-1}, std::int64_t{1}, std::int64_t{1}})
    core.bindInput(negative, arena.makeScalarCell(value));
  core.bindOutput(negative, arena.makeCell());
  const auto result = vm.step(vm.spawnCursor(negative));
  EXPECT_FALSE(result.success);
  EXPECT_THAT(result.errorMessage, HasSubstr("non-negative"));
}

TEST_F(VQLShapeHoldsTest, AnExhaustedWorkBudgetRefusesTheTest) {
  const auto handle =
      handleOf("let $s := { +d.tag: /+d.items[1]/+d.items[1] } return $s");
  EXPECT_TRUE(ask(a, handle).execution.success);
  arena.setExecutionLimits(1u << 20, 2, 1024);
  bool refused = false;
  try {
    refused = !ask(a, handle).execution.success;
  } catch (const std::runtime_error &spent) {
    refused = std::string{spent.what()}.find("budget") != std::string::npos;
  }
  arena.setExecutionLimits(1u << 20, 1u << 20, 1024);
  EXPECT_TRUE(refused);
}

// -- witnesses
// ------------------------------------------------------------------

TEST_F(VQLShapeHoldsTest, AStaleShapeWitnessRefusesAtRunTimeNamingTheShape) {
  const auto handle  = handleOf("let $s := { +d.tag } return $s");
  const auto witness = *arena.linked(handle, shapeDims().epoch, DimVector::POS);
  ASSERT_TRUE(arena.setValueBits(witness, xanadu::ValueKind::Int64, 12345));
  EXPECT_THAT(refused(a, handle), HasSubstr("released and its number reused"));
}

TEST_F(VQLShapeHoldsTest, ANestedShapesStaleWitnessRefusesToo) {
  const auto handle  = handleOf("let $s := { +d.tag: { +d.sub } } return $s");
  const auto rule    = *arena.linked(handle, shapeDims().rule, DimVector::POS);
  const auto nested  = *arena.linked(rule, shapeDims().nested, DimVector::POS);
  const auto witness = *arena.linked(nested, shapeDims().epoch, DimVector::POS);
  ASSERT_TRUE(arena.setValueBits(witness, xanadu::ValueKind::Int64, 12345));
  EXPECT_THAT(refused(b, handle), HasSubstr("nested in a handle"));
}

// W2: a witness must be present. A handle copied by value, or rebuilt from
// its number, carries no epoch rank, and absent is refused, not unchecked.
TEST_F(VQLShapeHoldsTest, AHandleWithoutAWitnessRefusesAtRunTimeByName) {
  const auto handle = handleOf("let $s := { +d.tag } return $s");
  ASSERT_TRUE(
      arena.unlink(handle, shapeDims().epoch, DimVector::POS).has_value());
  EXPECT_THAT(refused(a, handle), HasSubstr("no epoch witness"));
}

TEST_F(VQLShapeHoldsTest,
       ANestedShapeWithoutAWitnessCannotHideUnderAValidOuter) {
  const auto handle = handleOf("let $s := { +d.tag: { +d.sub } } return $s");
  const auto rule   = *arena.linked(handle, shapeDims().rule, DimVector::POS);
  const auto nested = *arena.linked(rule, shapeDims().nested, DimVector::POS);
  ASSERT_TRUE(
      arena.unlink(nested, shapeDims().epoch, DimVector::POS).has_value());
  EXPECT_THAT(refused(b, handle), HasSubstr("nested in a handle"));
  EXPECT_THAT(refused(b, handle), HasSubstr("no epoch witness"));
}

TEST_F(VQLShapeHoldsTest, ACopiedHandleWithItsMarkerButNoWitnessRefuses) {
  const auto handle = handleOf("let $s := { +d.tag } return $s");
  // The copy a host makes by value: marker and rules, none of the witness.
  const auto copy = arena.makeCell("copy");
  ASSERT_TRUE(arena.link(copy, shapeDims().marker, DimVector::POS, copy));
  ASSERT_TRUE(
      arena.link(copy, shapeDims().rule, DimVector::POS,
                 *arena.linked(handle, shapeDims().rule, DimVector::POS)));
  EXPECT_THAT(refused(a, copy), HasSubstr("no epoch witness"));
}

TEST_F(VQLShapeHoldsTest, AStalePathTargetWitnessRefusesAtRunTime) {
  const auto handle  = handleOf("let $s := { +d.tag: /+d.ref[1] } return $s");
  const auto rule    = *arena.linked(handle, shapeDims().rule, DimVector::POS);
  const auto path    = *arena.linked(rule, shapeDims().via, DimVector::POS);
  const auto witness = *arena.linked(path, pathDims().epoch, DimVector::POS);
  ASSERT_TRUE(arena.setValueBits(witness, xanadu::ValueKind::Int64, 12345));
  EXPECT_THAT(refused(a, handle), HasSubstr("released and its number reused"));
  core.breakLink(path, pathDims().epoch, false);
  EXPECT_THAT(refused(a, handle), HasSubstr("witness is missing"));
}

TEST_F(VQLShapeHoldsTest, AStalePathHiddenBehindAFailingRuleStillRefuses) {
  // a has no d.sub, so the first rule fails before the path rule is read.
  const auto handle =
      handleOf("let $s := { +d.sub, +d.tag: /+d.ref[1] } return $s");
  EXPECT_TRUE(ask(a, handle).holds == false);
  const auto rule    = *arena.linked(handle, shapeDims().rule, DimVector::POS);
  const auto second  = *arena.linked(rule, shapeDims().rule, DimVector::POS);
  const auto path    = *arena.linked(second, shapeDims().via, DimVector::POS);
  const auto witness = *arena.linked(path, pathDims().epoch, DimVector::POS);
  ASSERT_TRUE(arena.setValueBits(witness, xanadu::ValueKind::Int64, 12345));
  EXPECT_THAT(refused(a, handle), HasSubstr("released and its number reused"));
}

TEST_F(VQLShapeHoldsTest, ALateRuleBesideAPathTargetRefusesWhereNamed) {
  engine.setVariable("one", std::vector<CellRef>{a});
  const auto handle = handleOf(
      "for $i in $one let $s := { +d.tag: $i, +d.ref: /+d.ref[1] } return $s");
  engine.setVariable("held", handle);
  EXPECT_THAT(refusal("##/d.items[$held]"), HasSubstr("read at each use"));
}

TEST_F(VQLShapeHoldsTest, AStaleWitnessAlsoRefusesWhereTheShapeIsSpecialised) {
  const auto handle = handleOf("let $s := { +d.tag: /+d.ref[1] } return $s");
  engine.setVariable("held", handle);
  const auto rule    = *arena.linked(handle, shapeDims().rule, DimVector::POS);
  const auto path    = *arena.linked(rule, shapeDims().via, DimVector::POS);
  const auto witness = *arena.linked(path, pathDims().epoch, DimVector::POS);
  ASSERT_TRUE(arena.setValueBits(witness, xanadu::ValueKind::Int64, 12345));
  EXPECT_THAT(refusal("##/d.items[$held]"),
              HasSubstr("released and its number reused"));
  const auto shapeWitness =
      *arena.linked(handle, shapeDims().epoch, DimVector::POS);
  ASSERT_TRUE(
      arena.setValueBits(shapeWitness, xanadu::ValueKind::Int64, 12345));
  EXPECT_THAT(refusal("##/d.items[$held]"), HasSubstr("shape value '$held'"));
}

TEST_F(VQLShapeHoldsTest, AStalePathValueRefusesWhereItIsMadeATarget) {
  const auto path    = handleOf("let $p := /+d.ref; return $p");
  const auto witness = *arena.linked(path, pathDims().epoch, DimVector::POS);
  ASSERT_TRUE(arena.setValueBits(witness, xanadu::ValueKind::Int64, 12345));
  engine.setVariable("held", path);
  EXPECT_THAT(refusal("let $s := { +d.tag: $held } return $s"),
              HasSubstr("released and its number reused"));
}

TEST_F(VQLShapeHoldsTest, ANumberThatIsNotAShapeOrNamesNothingRefuses) {
  static_cast<void>(handleOf("let $s := { +d.tag } return $s"));
  EXPECT_THAT(refused(a, 1ull << 30), HasSubstr("names no cell"));
  EXPECT_THAT(refused(a, b), HasSubstr("names no shape"));
}

TEST_F(VQLShapeHoldsTest, AnUnmarkedNumberIsRefusedAsNotAShapeHandle) {
  const auto shape = handleOf("let $s := { +d.tag: \"red\" } return $s");
  const auto path  = handleOf("let $p := /+d.ref; return $p");
  // Past the arena, and at an ordinary cell: neither is read as a value.
  EXPECT_THAT(refused(a, 1ull << 30), HasSubstr("not a shape handle"));
  EXPECT_THAT(refused(a, b), HasSubstr("not a shape handle"));
  // A reused number names an ordinary cell that was minted after the release.
  const auto mark = arena.mark();
  const auto gone = arena.makeCell("made, then released");
  ASSERT_TRUE(arena.release(mark));
  const auto reused = arena.makeCell("an ordinary cell");
  ASSERT_EQ(reused, gone);
  EXPECT_THAT(refused(a, gone), HasSubstr("not a shape handle"));
  // A path handle where a shape is expected.
  EXPECT_THAT(refused(a, path), HasSubstr("not a shape handle"));
  // A valid handle still answers.
  EXPECT_TRUE(ask(a, shape, {}).execution.success);
}

TEST_F(VQLShapeHoldsTest, ALateRuleRefusesByNameInsteadOfReadingAsPresence) {
  engine.setVariable("two", std::vector<CellRef>{a, b});
  const auto handles = run("for $i in $two let $s := { +d.tag: $i } return $s");
  ASSERT_EQ(handles.size(), 2u);
  EXPECT_THAT(refused(a, handles.front()), HasSubstr("d.vql.late"));
}

TEST_F(VQLShapeHoldsTest, ASettledHandleCarriesItsPathAndAnswersAfterwards) {
  const auto before = arena.cellCount();
  const auto handle = handleOf("let $s := { +d.tag: /+d.ref[1] } return $s");
  const auto rule   = *arena.linked(handle, shapeDims().rule, DimVector::POS);
  const auto path   = *arena.linked(rule, shapeDims().via, DimVector::POS);
  // The copy is a cell of the epoch the release began, and its witnesses say
  // so, for the shape and for the path it carried out with it.
  EXPECT_EQ(
      arena.asInt64(*arena.linked(handle, shapeDims().epoch, DimVector::POS)),
      static_cast<std::int64_t>(*arena.epochOfCell(handle)));
  EXPECT_FALSE(stalePathReason(arena, pathDims(), path).has_value());
  EXPECT_LT(arena.cellCount() - before, 64u);
  EXPECT_TRUE(ask(a, handle).holds == true);
  for (int round = 0; round < 3; ++round) {
    engine.setVariable("held", handle);
    EXPECT_EQ(run("##/d.items[$held]"), (std::vector<CellRef>{a, d}));
  }
}

// -- every place a new opcode must be known
// -------------------------------------

TEST(VQLShapeHoldsOpcodeTest, ShapeHoldsIsAppendedAfterEveryExistingOpcode) {
  EXPECT_EQ(static_cast<std::int64_t>(OpcodeKind::ShapeHolds), 101);
  EXPECT_EQ(static_cast<std::int64_t>(OpcodeKind::ShapeHolds),
            static_cast<std::int64_t>(OpcodeKind::ApplyPath) + 1);
  EXPECT_EQ(static_cast<std::int64_t>(OpcodeKind::ApplyPath), 100);
}

TEST(VQLShapeHoldsOpcodeTest, TheDecodeCeilingReachesItAndStopsThere) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  EXPECT_EQ(vm.getOpcodeKind(arena.makeScalarCell(
                static_cast<std::int64_t>(OpcodeKind::ShapeHolds))),
            OpcodeKind::ShapeHolds);
  EXPECT_FALSE(vm.getOpcodeKind(arena.makeScalarCell(
      static_cast<std::int64_t>(OpcodeKind::ShapeProject) + 1)));
  EXPECT_TRUE(vm.registerProgramOps(std::vector<CellRef>{arena.makeScalarCell(
      static_cast<std::int64_t>(OpcodeKind::ShapeHolds))}));
}

TEST(VQLShapeHoldsOpcodeTest, TheNameTablesKnowIt) {
  EXPECT_EQ(xanadu::vpl::VPLCompiler::opcodeMnemonic(OpcodeKind::ShapeHolds),
            "SHAPE_HOLDS");
  EXPECT_EQ(xanadu::vql::VQLCompiler::opcodeMnemonic(OpcodeKind::ShapeHolds),
            "SHAPEHOLDS");
}

TEST(VQLShapeHoldsOpcodeTest, RawStdlibCallsRefuseIt) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  zigzag::vortex::VortexStdLib stdlib{core, vm};
  const auto opcode = vm.mintOpcode(OpcodeKind::ShapeHolds);
  EXPECT_THROW(static_cast<void>(stdlib.call(opcode, {})),
               std::invalid_argument);
}

TEST(VQLShapeHoldsOpcodeTest, MeshRefusesItAsImpureNamingTheOpcode) {
  namespace mesh = zigzag::vortex::mesh;
  const mesh::VortexProgram program{
      .cells        = {{}, {}, {CellValue{std::int64_t{5}}, {}}, {}},
      .instructions = {{0, OpcodeKind::ShapeHolds, {2, 2, 2, 2, 2}, {3}, 1},
                       {1, OpcodeKind::Halt, {}, {}, {}}},
      .entry        = 0,
      .outputs      = {{3, true}}};
  const auto sealed = mesh::sealVortexProgram(program);
  ASSERT_FALSE(sealed) << "an artifact holding ShapeHolds was sealed";
  EXPECT_THAT(sealed.error(), HasSubstr("ShapeHolds"));
}

TEST(VQLShapeHoldsOpcodeTest, ExportRefusesAProgramTestingAShapeByName) {
  namespace fs        = std::filesystem;
  const auto base     = fs::temp_directory_path() / "p1-export-XXXXXX";
  std::string pattern = base.string();
  ASSERT_NE(mkdtemp(pattern.data()), nullptr);
  const fs::path dir{pattern};
  std::string message;
  {
    auto scroll = std::make_shared<xanadu::UserPermascroll>(
        xanadu::UserPermascroll::Config{.storageDir = dir / "scroll"});
    zigzag::ArenaManifold arena;
    zigzag::vortex::VortexCore core{arena};
    zigzag::vortex::VortexVM vm{core};
    const auto op = vm.mintOpcode(OpcodeKind::ShapeHolds);
    core.bindInput(op, arena.makeCell());
    for (int ceiling = 0; ceiling < 4; ++ceiling)
      core.bindInput(op, arena.makeScalarCell(std::int64_t{1}));
    core.bindOutput(op, arena.makeCell());
    xanadu::Store store(scroll);
    try {
      static_cast<void>(zigzag::vortex::exportProgram(
          core, vm, std::vector<CellRef>{op}, store));
    } catch (const std::exception &error) {
      message = error.what();
    }
  }
  std::error_code ignored;
  fs::remove_all(dir, ignored);
  EXPECT_THAT(message, HasSubstr("cannot export ShapeHolds"));
}

// -- the cycle charge (card H)
// ----------------------------------------------------------

/// A shape of @p count presence rules, each on a dimension of its own.
std::string presenceShape(const std::size_t count) {
  std::string rules;
  for (std::size_t at = 0; at < count; ++at)
    rules += (at == 0 ? "+d.r" : ", +d.r") + std::to_string(at);
  return "let $s := { " + rules + " } return $s";
}

TEST_F(VQLShapeHoldsTest, CyclesGrowWithTheNumberOfRulesRead) {
  // Nothing has these dimensions, so the fold fails at the first rule's link,
  // yet every rule was read to build the mask: the charge is for the read.
  std::vector<std::uint64_t> cycles;
  for (const std::size_t count : {1u, 4u, 16u, 64u}) {
    const auto handle = handleOf(presenceShape(count));
    const auto run    = ranWithin(a, handle, 1000);
    ASSERT_TRUE(run.execution.success) << run.execution.errorMessage;
    EXPECT_EQ(run.cycles, 1 + count);
    cycles.push_back(run.cycles);
  }
  EXPECT_TRUE(std::ranges::is_sorted(cycles, std::less_equal<>{}));
}

TEST_F(VQLShapeHoldsTest, NestedRulesAreChargedToo) {
  const auto flat   = handleOf("let $s := { +d.tag, +d.sub } return $s");
  const auto nested = handleOf("let $s := { +d.tag: { +d.sub, +d.tag } } "
                               "return $s");
  const auto outer  = ranWithin(b, flat, 1000);
  const auto inner  = ranWithin(b, nested, 1000);
  ASSERT_TRUE(outer.execution.success && inner.execution.success);
  EXPECT_EQ(outer.cycles, 1 + 2);
  // b holds the outer rule, so its neighbour's two rules are read as well.
  EXPECT_EQ(inner.cycles, 1 + 1 + 2);
}

// A composed nest reads its inner rules through a d.vql.nested box instead of
// a copy of them, and they cost what the copy's cost: one cycle each.
TEST_F(VQLShapeHoldsTest, ASharedNestsRulesAreChargedAsTheCopysAre) {
  const auto literal  = handleOf("let $s := { +d.tag: { +d.sub, +d.tag } } "
                                  "return $s");
  const auto composed = handleOf("let $in := { +d.sub, +d.tag }; "
                                 "let $s := { +d.tag: $in } return $s");
  const auto copied   = ranWithin(b, literal, 1000);
  const auto shared   = ranWithin(b, composed, 1000);
  ASSERT_TRUE(copied.execution.success && shared.execution.success);
  EXPECT_EQ(shared.cycles, copied.cycles);
  EXPECT_EQ(shared.cycles, 1 + 1 + 2);
  EXPECT_EQ(shared.holds, copied.holds);
}

TEST_F(VQLShapeHoldsTest, ADeepComposedNestIsChargedPerRuleAndStoppedByFuel) {
  std::string script          = "let $s0 := { +d.tag };";
  constexpr std::size_t depth = 8;
  for (std::size_t level = 1; level <= depth; ++level)
    script += " let $s" + std::to_string(level) + " := { +d.sub: $s" +
              std::to_string(level - 1) + " };";
  const auto handle = handleOf(script + " return $s" + std::to_string(depth));
  // No candidate has d.sub, so only the outermost rule is read: the walk stops
  // at the first failing link, whatever lies beneath.
  const auto first = ranWithin(a, handle, 1000);
  ASSERT_TRUE(first.execution.success) << first.execution.errorMessage;
  EXPECT_EQ(first.cycles, 1 + 1);
  // The rule read is still charged, so a fuel of one runs out on it.
  const auto spent = ranWithin(a, handle, 1);
  EXPECT_FALSE(spent.execution.success);
  EXPECT_EQ(spent.execution.errorMessage, "Exceeded max cycles");
}

TEST_F(VQLShapeHoldsTest, APathTargetsStepsAreChargedWithItsRule) {
  const auto one = handleOf("let $s := { +d.tag: /+d.ref[1] } return $s");
  const auto two =
      handleOf("let $s := { +d.tag: /+d.items[1]/+d.items[1] } return $s");
  const auto single = ranWithin(a, one, 1000);
  const auto pair   = ranWithin(a, two, 1000);
  ASSERT_TRUE(single.execution.success && pair.execution.success);
  // The step's own cycle, the rule, and each step of the path walked.
  EXPECT_EQ(single.cycles, 1 + 1 + 1);
  EXPECT_EQ(pair.cycles, 1 + 1 + 2);
}

TEST_F(VQLShapeHoldsTest, AFuelLimitStopsALargeShapeByTheUsualExhaustion) {
  const auto handle = handleOf(presenceShape(200));
  const auto spent  = ranWithin(a, handle, 50);
  EXPECT_FALSE(spent.execution.success);
  // The words run() itself ends in, which the query layer sorts as a budget.
  EXPECT_EQ(spent.execution.errorMessage, "Exceeded max cycles");
  EXPECT_LE(spent.cycles, 50u);
  // The same run with the cycles it needs completes.
  EXPECT_TRUE(ranWithin(a, handle, 300).execution.success);
}

TEST_F(VQLShapeHoldsTest, AFuelLimitStopsAViaPathWalkToo) {
  const auto handle =
      handleOf("let $s := { +d.tag: /+d.items[1]/+d.items[1]/+d.items[1] } "
               "return $s");
  const auto spent = ranWithin(a, handle, 4);
  EXPECT_FALSE(spent.execution.success);
  EXPECT_EQ(spent.execution.errorMessage, "Exceeded max cycles");
  EXPECT_TRUE(ranWithin(a, handle, 20).execution.success);
}

TEST_F(VQLShapeHoldsTest, ASmallShapeStillPassesUnderTheDefaultFuel) {
  const auto handle = handleOf("let $s := { +d.tag: \"red\", +d.ref } "
                               "return $s");
  const auto run    = ranWithin(a, handle, 100000);
  ASSERT_TRUE(run.execution.success) << run.execution.errorMessage;
  EXPECT_EQ(run.holds, true);
}

// P4: vagent knows the opcode's five operands and one output, so a graph that
// holds it validates, and the same graph runs and answers.
TEST_F(VQLShapeHoldsTest, VagentValidatesAndRunsAGraphHoldingIt) {
  auto binds = xanadu::vagent::mintMetaBindSet(arena, core, arena.makeCell(),
                                               arena.makeCell());
  ASSERT_TRUE(binds.has_value());
  xanadu::vagent::MetaRuntime meta(core, vm, *binds);
  const auto handle    = handleOf("let $s := { +d.tag: \"red\" } return $s");
  const auto [op, out] = mint(a, handle, ShapeLimits{});
  const auto ret       = vm.mintOpcode(OpcodeKind::Return);
  ASSERT_TRUE(arena.link(op, core.dims().spin, DimVector::POS, ret));
  const auto report = meta.validate(op, {.runReachable = true});
  EXPECT_TRUE(report.ok) << report.detail;
  const auto done = vm.run(vm.spawnCursor(op), 100000);
  ASSERT_TRUE(done.success) << done.errorMessage;
  EXPECT_EQ(answerIn(out), true);
}

TEST_F(VQLShapeHoldsTest, VagentRefusesAShapeHoldsWithTheWrongOperandCount) {
  auto binds = xanadu::vagent::mintMetaBindSet(arena, core, arena.makeCell(),
                                               arena.makeCell());
  ASSERT_TRUE(binds.has_value());
  xanadu::vagent::MetaRuntime meta(core, vm, *binds);
  const auto op = vm.mintOpcode(OpcodeKind::ShapeHolds);
  for (int operand = 0; operand < 4; ++operand)
    core.bindInput(op, arena.makeScalarCell(std::int64_t{1}));
  core.bindOutput(op, arena.makeCell());
  const auto report = meta.validate(op, {.runReachable = false});
  EXPECT_FALSE(report.ok);
  EXPECT_THAT(report.detail, HasSubstr("wing arity differs"));
}

} // namespace
