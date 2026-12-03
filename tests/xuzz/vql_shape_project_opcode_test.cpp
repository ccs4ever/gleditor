// Card P2, ShapeProject (design/projects/vql-shape-dispatch-design.md section
// 11.9): project of a shape handle read at run time, by the new ShapeProject
// opcode, and the charge both it and ProjectTopology now make for every cell
// they copy. What is pinned:
//
//  - for every shape the static lowering handles, the opcode answers a copy
//    with the structure the static program's copy has: presence, negated,
//    exact, bidirectional, wildcard-led, replaced rules, composed handles, over
//    one subject or several;
//  - the compiler routes a handle to the opcode only where the static lowering
//    cannot read it, and every shape the static lowering reads stays static;
//  - a rule with any target is refused by name by both paths, a refusal leaves
//    no cell and no trail behind, and so does a stale or missing witness;
//  - the cycle charge: the step's own cycle, one per rule read, and one per
//    cell copied, by ShapeProject and ProjectTopology alike, and a run whose
//    cycles are spent ends in the usual words with nothing minted;
//  - every table a new opcode must be in.
//
// The static engine mints the handle and so has it in its table; a second
// engine over the same core has not, which is what makes its handle one only
// the opcode can read.
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vagent/meta.hpp"
#include "common/xanadu/vortex/mesh_evaluator.hpp"
#include "common/xanadu/vortex/program_export.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vpl/compiler.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/vql/execution.hpp"
#include "common/xanadu/vql/shape_cells.hpp"
#include "common/xanadu/vql/shape_project.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/arena_topology_copy.hpp"

namespace {

using namespace xanadu::vql;
using testing::HasSubstr;
using zigzag::CellRef;
using zigzag::DimVector;
using zigzag::vortex::CellValue;
using zigzag::vortex::OpcodeKind;

constexpr std::string_view opcodeMnemonic = "SHAPEPROJECT";

struct Set {
  std::vector<CellRef> cells;
};

struct VQLShapeProjectOpcodeTest : testing::Test {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  VQLEngine stat{core};
  VQLEngine runtime{core};
  QueryExecutor statExec{stat, vm};
  QueryExecutor runtimeExec{runtime, vm};
  zigzag::DimRef tag  = stat.resolveDimension("d.tag");
  zigzag::DimRef ref  = stat.resolveDimension("d.ref");
  zigzag::DimRef mark = stat.resolveDimension("d.mark");

  void SetUp() override {
    // The first shape of a session names the d.vql.* dimensions and keeps that
    // query's program, which no test of "nothing left behind" may mistake for
    // an effect.
    (void)stat.execute("let $warm := { +d.warm } return $warm");
  }

  CellRef attach(const CellRef owner, const zigzag::DimRef dim,
                 const char *text, const DimVector side = DimVector::POS) {
    const auto cell = arena.makeCell(text);
    EXPECT_TRUE(arena.link(owner, dim, side, cell));
    return cell;
  }

  /// Four subjects with a tag each; a and b have one ref, c none, d a chain of
  /// two, and b also has a negward link on d.mark: every sign is present.
  Set makeSet() {
    Set set;
    for (const char *name : {"a", "b", "c", "d"})
      set.cells.push_back(arena.makeCell(name));
    const char *tags[] = {"red", "blue", "red", "red"};
    for (std::size_t at = 0; at < set.cells.size(); ++at)
      attach(set.cells[at], tag, tags[at]);
    attach(set.cells[0], ref, "red");
    attach(set.cells[1], ref, "blue");
    const auto first = attach(set.cells[3], ref, "red");
    attach(first, ref, "red");
    attach(set.cells[1], mark, "m", DimVector::NEG);
    attach(set.cells[2], mark, "n");
    return set;
  }

  /// The structure reachable from @p roots, as text with no cell number in it:
  /// what two copies of one source must agree on.
  std::vector<std::string> structureOf(const std::vector<CellRef> &roots) {
    std::set<CellRef> seen(roots.begin(), roots.end());
    std::vector<CellRef> frontier = roots;
    std::vector<std::string> lines;
    for (std::size_t visit = 0; visit < frontier.size(); ++visit) {
      const CellRef cell = frontier[visit];
      for (const auto &link : arena.dimensionsOf(cell))
        for (const auto direction : {DimVector::POS, DimVector::NEG}) {
          const auto neighbour = link.neighbor(direction);
          if (!neighbour) continue;
          lines.push_back(arena.textOf(cell) + " " + arena.textOf(link.dim) +
                          (direction == DimVector::POS ? " + " : " - ") +
                          arena.textOf(*neighbour));
          if (seen.insert(*neighbour).second) frontier.push_back(*neighbour);
        }
    }
    std::ranges::sort(lines);
    return lines;
  }

  struct Counts {
    std::size_t cells;
    std::size_t trail;
    bool operator==(const Counts &) const = default;
  };
  Counts counts() const { return {arena.cellCount(), arena.trailSize()}; }

  CellRef handleOf(const std::string &shape) {
    const auto result = stat.tryExecute("let $s := " + shape + " return $s");
    EXPECT_TRUE(result.has_value())
        << shape << ": " << (result ? "" : result.error().message);
    return result && result->size() == 1 ? result->front() : zigzag::noCell;
  }

  struct Outcome {
    bool ok{false};
    std::string message;
    std::string disassembly;
    std::vector<std::string> copy;
    std::vector<CellRef> cells;
    Counts before{};
    Counts after{};
  };

  /// `project($subj, $held)` on one engine, over the subjects of @p set named
  /// by @p which.
  Outcome project(VQLEngine &engine, QueryExecutor &executor, const Set &set,
                  const std::vector<std::size_t> &which, const CellRef handle,
                  const std::string &query = "project($subj, $held)") {
    std::vector<CellRef> subjects;
    for (const auto at : which) subjects.push_back(set.cells[at]);
    engine.setVariable("subj", subjects);
    engine.setVariable("held", handle);
    Outcome outcome;
    outcome.before      = counts();
    const auto result   = executor.execute(query);
    outcome.ok          = result.has_value();
    outcome.message     = result ? "" : result.error().message;
    outcome.disassembly = std::string{executor.disassembly()};
    if (result) {
      outcome.cells = *result;
      outcome.copy  = structureOf(*result);
    }
    outcome.after = counts();
    EXPECT_EQ(arena.outstandingMarks(), 0U) << query;
    return outcome;
  }
};

bool usesOpcode(const std::string &disassembly) {
  return disassembly.find(opcodeMnemonic) != std::string::npos;
}

struct Case {
  std::string shape;
  std::vector<std::size_t> which;
};

// -- equivalence
// ---------------------------------------------------------------

TEST_F(VQLShapeProjectOpcodeTest, TheOpcodeCopiesAsTheStaticProgramDoes) {
  const std::vector<std::size_t> one{0}, two{0, 1}, all{0, 1, 2, 3};
  const std::vector<Case> corpus = {
      // presence, one sign and both
      {"{ +d.tag }", one},
      {"{ +d.tag }", all},
      {"{ +d.tag, +d.ref }", two},
      {"{ +d.tag, +d.ref }", all},
      {"{ +d.ref, -d.mark }", all},
      {"{ -d.mark }", all},
      // negated: absence on both signs, and a wildcard that keeps the rest
      {"{ *, !d.tag }", all},
      {"{ *, !d.tag, !d.ref }", all},
      {"{ !d.tag }", all},
      {"{ +d.tag, !d.tag }", all},
      // exact and everything
      {"{ * }", all},
      {"{ * }", one},
      {"{ !* }", all},
      {"{ !*, +d.tag, +d.ref }", all},
      {"{ !*, +d.tag }", two},
      // bidirectional
      {"{ ~d.tag }", all},
      {"{ ~d.mark }", all},
      {"{ *, ~d.mark }", all},
      {"{ ~d.mark, !d.mark }", all},
      {"{ !d.mark, ~d.mark }", all},
      // a later rule on one signed edge replaces an earlier one, and a
      // wildcard forgets every rule before it
      {"{ +d.tag, !d.tag, +d.tag }", all},
      {"{ +d.tag, *, +d.ref }", all},
      {"{ +d.tag, !*, +d.ref }", all},
      {"{ *, !d.tag, *, !d.ref }", all},
      {"{ *, !d.tag, !*, +d.ref }", all},
      // no rules and a name no subject has
      {"{ }", all},
      {"{ +d.nothing }", all},
      {"{ *, !d.nothing }", all},
  };
  for (const auto &[shape, which] : corpus) {
    SCOPED_TRACE(shape + " over " + std::to_string(which.size()) +
                 " subject(s)");
    const auto handle   = handleOf(shape);
    const Set viaTable  = makeSet();
    const Set viaOpcode = makeSet();
    const auto expected = project(stat, statExec, viaTable, which, handle);
    const auto actual = project(runtime, runtimeExec, viaOpcode, which, handle);
    EXPECT_FALSE(usesOpcode(expected.disassembly))
        << "the static lowering stands for a handle it can read";
    EXPECT_TRUE(usesOpcode(actual.disassembly))
        << "a handle another engine made is projected by the opcode";
    ASSERT_EQ(actual.ok, expected.ok)
        << "static: " << expected.message << " opcode: " << actual.message;
    EXPECT_EQ(actual.copy, expected.copy);
    EXPECT_EQ(actual.cells.size(), expected.cells.size());
    // The copy mints as many cells as the static one does.
    EXPECT_EQ(actual.after.cells - actual.before.cells,
              expected.after.cells - expected.before.cells);
  }
}

TEST_F(VQLShapeProjectOpcodeTest, TheCopyIsDetachedAndTheSubjectsAreUntouched) {
  const Set set      = makeSet();
  const auto handle  = handleOf("{ +d.tag, +d.ref }");
  const auto before  = structureOf(set.cells);
  const auto outcome = project(runtime, runtimeExec, set, {0, 3}, handle);
  ASSERT_TRUE(outcome.ok) << outcome.message;
  EXPECT_TRUE(usesOpcode(outcome.disassembly));
  ASSERT_EQ(outcome.cells.size(), 2u);
  for (const CellRef copy : outcome.cells)
    EXPECT_TRUE(std::ranges::none_of(set.cells, [&](const CellRef source) {
      return source == copy;
    })) << "a copy is a new cell";
  EXPECT_EQ(structureOf(set.cells), before);
}

/// `{ $s<n-1>, +d.m<n> }` composed @p depth levels over a presence rule.
std::string composedOver(const std::size_t depth) {
  std::string script = "let $s0 := { +d.tag }; ";
  for (std::size_t level = 1; level <= depth; ++level)
    script += "let $s" + std::to_string(level) + " := { $s" +
              std::to_string(level - 1) + ", " + (level % 2 == 0 ? "-" : "+") +
              "d.ref }; ";
  return script + "return $s" + std::to_string(depth);
}

TEST_F(VQLShapeProjectOpcodeTest, AComposedHandleProjectsAsItsLiteralDoes) {
  for (const std::size_t depth : {1u, 2u, 4u, 8u, 12u}) {
    SCOPED_TRACE("depth " + std::to_string(depth));
    const auto made = stat.tryExecute(composedOver(depth));
    ASSERT_TRUE(made.has_value()) << made.error().message;
    const CellRef handle = made->front();
    const Set viaTable   = makeSet();
    const Set viaOpcode  = makeSet();
    const auto expected =
        project(stat, statExec, viaTable, {0, 1, 2, 3}, handle);
    const auto actual =
        project(runtime, runtimeExec, viaOpcode, {0, 1, 2, 3}, handle);
    ASSERT_TRUE(expected.ok) << expected.message;
    ASSERT_TRUE(actual.ok) << actual.message;
    EXPECT_TRUE(usesOpcode(actual.disassembly));
    EXPECT_EQ(actual.copy, expected.copy);
  }
}

TEST_F(VQLShapeProjectOpcodeTest, AHandleHeldInASecondQueryIsProjectedByIt) {
  // The handle outlives the query that made it, as a session variable does.
  const auto handle = handleOf("{ +d.tag, !d.ref }");
  const Set set     = makeSet();
  runtime.setVariable("held", handle);
  runtime.setVariable("subj", std::vector<CellRef>{set.cells[0]});
  const auto first = runtimeExec.execute("project($subj, $held)");
  const auto again = runtimeExec.execute("project($subj, $held)");
  ASSERT_TRUE(first.has_value() && again.has_value());
  EXPECT_EQ(structureOf(*first), structureOf(*again));
  EXPECT_NE(first->front(), again->front());
}

TEST_F(VQLShapeProjectOpcodeTest, AHandleTheStaticLoweringCanReadStaysStatic) {
  const auto handle  = handleOf("{ +d.tag, +d.ref }");
  const Set set      = makeSet();
  const auto outcome = project(stat, statExec, set, {0, 1}, handle);
  ASSERT_TRUE(outcome.ok) << outcome.message;
  EXPECT_FALSE(usesOpcode(outcome.disassembly));
  // A shape written at the call is never a handle.
  runtime.setVariable("subj", std::vector<CellRef>{set.cells[2]});
  ASSERT_TRUE(runtimeExec.execute("project($subj, { +d.tag })"));
  EXPECT_FALSE(usesOpcode(std::string{runtimeExec.disassembly()}));
}

// -- refusals
// ------------------------------------------------------------------

TEST_F(VQLShapeProjectOpcodeTest,
       AnyTargetIsRefusedByNameByBothPathsAndLeavesNothing) {
  const std::vector<std::string> shapes = {
      "{ +d.tag, +d.mark: \"x\" }", "{ +d.tag, +d.mark: 5 }",
      "{ +d.tag, !d.mark: \"x\" }", "{ +d.tag, ~d.mark: \"x\" }",
      "{ +d.mark: /+d.ref }",       "{ +d.tag, +d.mark: { +d.ref } }",
  };
  for (const auto &shape : shapes) {
    SCOPED_TRACE(shape);
    const Set viaTable  = makeSet();
    const Set viaOpcode = makeSet();
    const auto handle   = handleOf(shape);
    const auto expected = project(stat, statExec, viaTable, {0, 1}, handle);
    const auto actual =
        project(runtime, runtimeExec, viaOpcode, {0, 1}, handle);
    EXPECT_FALSE(expected.ok);
    EXPECT_FALSE(actual.ok);
    EXPECT_THAT(actual.message, HasSubstr("project accepts dimension masks"))
        << "the opcode's refusal names project and what it takes";
    EXPECT_EQ(actual.after, actual.before) << "a refusal left cells behind";
    EXPECT_EQ(expected.after, expected.before);
  }
}

TEST_F(VQLShapeProjectOpcodeTest, ASharedNestIsRefusedByNameAndMintsNothing) {
  // A rule whose target is a variable holding a shape shares it by a box: a
  // nested rule, which is a target, which project never takes.
  const auto made = stat.tryExecute(
      "let $inner := { +d.ref }; let $s := { +d.tag, +d.mark: $inner } "
      "return $s");
  ASSERT_TRUE(made.has_value()) << made.error().message;
  const Set set = makeSet();
  for (VQLEngine *engine : {&stat, &runtime}) {
    SCOPED_TRACE(engine == &stat ? "the recorded handle" : "an unrecorded one");
    auto &executor     = engine == &stat ? statExec : runtimeExec;
    const auto outcome = project(*engine, executor, set, {0, 1}, made->front());
    EXPECT_FALSE(outcome.ok);
    EXPECT_THAT(outcome.message, ::testing::AnyOf(HasSubstr("dimension masks"),
                                                  HasSubstr("nested")));
    EXPECT_EQ(outcome.after, outcome.before);
  }
}

TEST_F(VQLShapeProjectOpcodeTest, ALateOrPivotRuleIsRefusedByName) {
  stat.setVariable("one", std::vector<CellRef>{makeSet().cells[0]});
  const auto late = stat.tryExecute(
      "for $i in $one let $s := { +d.tag, +d.mark: $i } return $s");
  ASSERT_TRUE(late.has_value()) << late.error().message;
  const Set set = makeSet();
  const auto refusedLate =
      project(runtime, runtimeExec, set, {0}, late->front());
  EXPECT_FALSE(refusedLate.ok);
  EXPECT_EQ(refusedLate.after, refusedLate.before);

  const auto pivot = stat.tryExecute("let $s := { d.tag <=> d.ref } return $s");
  ASSERT_TRUE(pivot.has_value()) << pivot.error().message;
  const auto refusedPivot =
      project(runtime, runtimeExec, set, {0}, pivot->front());
  EXPECT_FALSE(refusedPivot.ok);
  EXPECT_THAT(refusedPivot.message,
              ::testing::AnyOf(HasSubstr("pivot"), HasSubstr("view")));
  EXPECT_EQ(refusedPivot.after, refusedPivot.before);
}

// -- the opcode on its own: what the compiler's checks are not there to catch
// -------------------------------------------------------------------------

struct Minted {
  CellRef op;
  CellRef out;
};

struct VQLShapeProjectRunTimeTest : VQLShapeProjectOpcodeTest {
  Minted mint(const CellRef subject, const CellRef handle,
              const ShapeLimits &limits = {}) {
    const auto out = arena.makeCell();
    const auto op  = vm.mintOpcode(OpcodeKind::ShapeProject);
    core.bindInput(op, subject);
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

  /// A stream opcode takes the machine's one stream cursor and a refused step
  /// does not give it back, so each step runs on a machine of its own.
  struct Stepped {
    zigzag::vortex::ExecutionResult result;
    Counts before{};
    Counts after{};
    std::uint64_t cycles{0};
    std::vector<CellRef> cells;
  };
  Stepped stepOp(const CellRef op, const std::optional<CellRef> out = {},
                 const std::optional<std::size_t> maxCycles = {}) {
    zigzag::vortex::VortexVM machine{core};
    const auto cursor = machine.spawnCursor(op);
    Stepped stepped;
    stepped.before = counts();
    stepped.result =
        maxCycles ? machine.run(cursor, *maxCycles) : machine.step(cursor);
    stepped.after  = counts();
    stepped.cycles = machine.totalCycles();
    if (out) stepped.cells = machine.resultCells(*out);
    return stepped;
  }

  std::string refused(const CellRef subject, const CellRef handle,
                      const ShapeLimits &limits = {}) {
    const auto [op, out] = mint(subject, handle, limits);
    const auto stepped   = stepOp(op);
    EXPECT_FALSE(stepped.result.success);
    EXPECT_EQ(stepped.after, stepped.before) << "a refusal left cells behind";
    return stepped.result.errorMessage;
  }

  ShapeDimensions shapeDims() const {
    return findShapeDimensions(core).value_or(ShapeDimensions{});
  }
};

TEST_F(VQLShapeProjectRunTimeTest, AHandleThatIsNotAShapeIsRefusedByName) {
  const Set set = makeSet();
  static_cast<void>(handleOf("{ +d.tag }"));
  EXPECT_THAT(refused(set.cells[0], 1ull << 30),
              HasSubstr("not a shape handle"));
  EXPECT_THAT(refused(set.cells[0], set.cells[1]),
              HasSubstr("not a shape handle"));
  const auto path = stat.tryExecute("let $p := /+d.ref; return $p");
  ASSERT_TRUE(path.has_value());
  EXPECT_THAT(refused(set.cells[0], path->front()),
              HasSubstr("not a shape handle"));
}

TEST_F(VQLShapeProjectRunTimeTest, AStaleOrMissingWitnessIsRefusedByName) {
  const Set set      = makeSet();
  const auto handle  = handleOf("{ +d.tag, +d.ref }");
  const auto witness = *arena.linked(handle, shapeDims().epoch, DimVector::POS);
  ASSERT_TRUE(arena.setValueBits(witness, xanadu::ValueKind::Int64, 12345));
  EXPECT_THAT(refused(set.cells[0], handle),
              HasSubstr("released and its number reused"));
  ASSERT_TRUE(arena.unlink(handle, shapeDims().epoch, DimVector::POS));
  EXPECT_THAT(refused(set.cells[0], handle), HasSubstr("no epoch witness"));
}

TEST_F(VQLShapeProjectRunTimeTest, ANestedShapesWitnessIsCheckedBeforeAnyRule) {
  const Set set     = makeSet();
  const auto handle = handleOf("{ +d.tag, +d.mark: { +d.ref } }");
  const auto first  = *arena.linked(handle, shapeDims().rule, DimVector::POS);
  const auto second = *arena.linked(first, shapeDims().rule, DimVector::POS);
  const auto nested = *arena.linked(second, shapeDims().nested, DimVector::POS);
  ASSERT_TRUE(arena.unlink(nested, shapeDims().epoch, DimVector::POS));
  const auto reason = refused(set.cells[0], handle);
  EXPECT_THAT(reason, HasSubstr("nested in a handle"));
  EXPECT_THAT(reason, HasSubstr("no epoch witness"));
}

TEST_F(VQLShapeProjectRunTimeTest, TheRuleCeilingIsEnforcedByName) {
  const Set set     = makeSet();
  const auto handle = handleOf("{ +d.tag, +d.ref }");
  ShapeLimits tight = {};
  tight.maxRules    = 1;
  EXPECT_THAT(refused(set.cells[0], handle, tight),
              HasSubstr("maximum size 1 rules"));
  const auto [op, out] = mint(set.cells[0], handle);
  const auto stepped   = stepOp(op, out);
  ASSERT_TRUE(stepped.result.success) << stepped.result.errorMessage;
  EXPECT_EQ(stepped.cells.size(), 1u);
}

TEST_F(VQLShapeProjectRunTimeTest, OperandsTheOpcodeDoesNotTakeAreRefused) {
  const Set set     = makeSet();
  const auto handle = handleOf("{ +d.tag }");
  const auto op     = vm.mintOpcode(OpcodeKind::ShapeProject);
  core.bindInput(op, set.cells[0]);
  core.bindInput(op, arena.makeScalarCell(static_cast<std::int64_t>(handle)));
  core.bindOutput(op, arena.makeCell());
  const auto short_ = stepOp(op);
  EXPECT_FALSE(short_.result.success);
  EXPECT_THAT(short_.result.errorMessage, HasSubstr("expects subjects"));
  EXPECT_EQ(short_.after, short_.before);
}

// -- cycles and fuel
// -------------------------------------------------------------------

std::string presenceRules(const std::size_t count) {
  std::string shape = "{ ";
  for (std::size_t at = 0; at < count; ++at)
    shape += (at == 0 ? "+d.r" : ", +d.r") + std::to_string(at);
  return shape + " }";
}

TEST_F(VQLShapeProjectRunTimeTest,
       CyclesAreTheStepOneForEachRuleAndOneForEachCellCopied) {
  const Set set = makeSet();
  // d reaches three cells through tag and the ref chain: itself, its tag and
  // two refs; a shape naming none of them copies the subject alone.
  struct Row {
    std::string shape;
    std::size_t rules;
    std::size_t copied;
  };
  const std::vector<Row> rows = {
      {"{ }", 0, 1},
      {"{ +d.nothing }", 1, 1},
      {"{ +d.tag }", 1, 2},
      {"{ +d.tag, +d.ref }", 2, 4},
      {"{ * }", 1, 4},
      {presenceRules(16), 16, 1},
      {presenceRules(64), 64, 1},
  };
  for (const auto &row : rows) {
    SCOPED_TRACE(row.shape);
    const auto handle    = handleOf(row.shape);
    const auto [op, out] = mint(set.cells[3], handle);
    const auto ran       = stepOp(op, out, 10000);
    ASSERT_TRUE(ran.result.success) << ran.result.errorMessage;
    EXPECT_EQ(ran.after.cells - ran.before.cells, row.copied);
    EXPECT_EQ(ran.cycles, 1 + row.rules + row.copied);
  }
}

TEST_F(VQLShapeProjectRunTimeTest,
       ProjectTopologyChargesOneCyclePerCellCopiedToo) {
  const Set set  = makeSet();
  const auto dim = [&](const zigzag::DimRef d) {
    return arena.makeScalarCell(static_cast<std::int64_t>(d));
  };
  struct Row {
    std::vector<zigzag::DimRef> edges;
    std::size_t copied;
  };
  const std::vector<Row> rows = {{{}, 1}, {{tag}, 2}, {{tag, ref}, 4}};
  for (const auto &row : rows) {
    const auto out = arena.makeCell();
    const auto op  = vm.mintOpcode(OpcodeKind::ProjectTopology);
    core.bindInput(op, set.cells[3]);
    core.bindInput(op, arena.makeScalarCell(std::int64_t{0}));
    core.bindInput(
        op, arena.makeScalarCell(static_cast<std::int64_t>(row.edges.size())));
    for (const auto edge : row.edges) {
      core.bindInput(op, dim(edge));
      core.bindInput(op, arena.makeScalarCell(std::int64_t{1}));
    }
    core.bindOutput(op, out);
    const auto ran = stepOp(op, out, 10000);
    ASSERT_TRUE(ran.result.success) << ran.result.errorMessage;
    EXPECT_EQ(ran.after.cells - ran.before.cells, row.copied);
    EXPECT_EQ(ran.cycles, 1 + row.copied)
        << "the step's own cycle and one for each cell copied";
  }
}

TEST_F(VQLShapeProjectRunTimeTest,
       SpentCyclesEndInTheUsualWordsAndMintNothing) {
  const Set set = makeSet();
  // The fold's own charge is spent first: 200 rules against 50 cycles.
  {
    const auto handle    = handleOf(presenceRules(200));
    const auto [op, out] = mint(set.cells[3], handle);
    const auto spent     = stepOp(op, out, 50);
    EXPECT_FALSE(spent.result.success);
    EXPECT_EQ(spent.result.errorMessage, "Exceeded max cycles");
    EXPECT_EQ(spent.after, spent.before);
  }
  // Then the copy's: the rules fit, the cells copied do not. The charge is
  // made before the first copy is minted, so none is left.
  {
    const auto handle    = handleOf("{ *, +d.tag }");
    const auto [op, out] = mint(set.cells[3], handle);
    const auto spent     = stepOp(op, out, 3);
    EXPECT_FALSE(spent.result.success);
    EXPECT_EQ(spent.result.errorMessage, "Exceeded max cycles");
    EXPECT_EQ(spent.after, spent.before);
    const auto [again, answer] = mint(set.cells[3], handle);
    EXPECT_TRUE(stepOp(again, answer, 1000).result.success);
  }
  // The static opcode answers the same way.
  {
    const auto out = arena.makeCell();
    const auto op  = vm.mintOpcode(OpcodeKind::ProjectTopology);
    core.bindInput(op, set.cells[3]);
    core.bindInput(op, arena.makeScalarCell(std::int64_t{1}));
    core.bindInput(op, arena.makeScalarCell(std::int64_t{0}));
    core.bindOutput(op, out);
    const auto spent = stepOp(op, out, 2);
    EXPECT_FALSE(spent.result.success);
    EXPECT_EQ(spent.result.errorMessage, "Exceeded max cycles");
    EXPECT_EQ(spent.after, spent.before);
  }
}

TEST_F(VQLShapeProjectOpcodeTest, AQueryUnderACycleLimitIsStoppedAsABudget) {
  const auto handle = handleOf("{ *, +d.tag }");
  const Set set     = makeSet();
  runtime.setVariable("subj", std::vector<CellRef>{set.cells[3]});
  runtime.setVariable("held", handle);
  QueryExecutor limited{runtime, vm, {.maxCycles = 4}};
  const auto before = counts();
  const auto result = limited.execute("project($subj, $held)");
  ASSERT_FALSE(result.has_value());
  EXPECT_THAT(result.error().message, HasSubstr("cycle"));
  EXPECT_EQ(counts(), before);
  // The same bound stops the static program, which charges its copy too.
  QueryExecutor limitedStatic{stat, vm, {.maxCycles = 4}};
  stat.setVariable("subj", std::vector<CellRef>{set.cells[3]});
  const auto staticResult =
      limitedStatic.execute("project($subj, { *, +d.tag })");
  ASSERT_FALSE(staticResult.has_value());
  EXPECT_THAT(staticResult.error().message, HasSubstr("cycle"));
}

// -- every place a new opcode must be known
// -------------------------------------------

TEST(VQLShapeProjectTablesTest, ItIsAppendedAfterEveryExistingOpcode) {
  EXPECT_EQ(static_cast<std::int64_t>(OpcodeKind::ShapeProject), 103);
  EXPECT_EQ(static_cast<std::int64_t>(OpcodeKind::ShapeProject),
            static_cast<std::int64_t>(OpcodeKind::ApplyShape) + 1);
  EXPECT_EQ(static_cast<std::int64_t>(OpcodeKind::ApplyShape), 102);
}

TEST(VQLShapeProjectTablesTest, TheDecodeCeilingsReachItAndStopThere) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  const auto top = static_cast<std::int64_t>(OpcodeKind::ShapeProject);
  EXPECT_EQ(vm.getOpcodeKind(arena.makeScalarCell(top)),
            OpcodeKind::ShapeProject);
  EXPECT_FALSE(vm.getOpcodeKind(arena.makeScalarCell(top + 1)));
  EXPECT_TRUE(
      vm.registerProgramOps(std::vector<CellRef>{arena.makeScalarCell(top)}));
  EXPECT_FALSE(vm.registerProgramOps(
      std::vector<CellRef>{arena.makeScalarCell(top + 1)}));
}

TEST(VQLShapeProjectTablesTest, TheNameTablesKnowItOnce) {
  EXPECT_EQ(xanadu::vpl::VPLCompiler::opcodeMnemonic(OpcodeKind::ShapeProject),
            "SHAPE_PROJECT");
  EXPECT_EQ(xanadu::vql::VQLCompiler::opcodeMnemonic(OpcodeKind::ShapeProject),
            "SHAPEPROJECT");
  for (const auto other : {OpcodeKind::ShapeHolds, OpcodeKind::ApplyShape,
                           OpcodeKind::ProjectTopology}) {
    EXPECT_NE(
        xanadu::vql::VQLCompiler::opcodeMnemonic(other),
        xanadu::vql::VQLCompiler::opcodeMnemonic(OpcodeKind::ShapeProject));
    EXPECT_NE(
        xanadu::vpl::VPLCompiler::opcodeMnemonic(other),
        xanadu::vpl::VPLCompiler::opcodeMnemonic(OpcodeKind::ShapeProject));
  }
}

TEST(VQLShapeProjectTablesTest, RawStdlibCallsRefuseIt) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  zigzag::vortex::VortexStdLib stdlib{core, vm};
  const auto opcode = vm.mintOpcode(OpcodeKind::ShapeProject);
  EXPECT_THROW(static_cast<void>(stdlib.call(opcode, {})),
               std::invalid_argument);
}

TEST(VQLShapeProjectTablesTest, MeshRefusesItAsImpureNamingTheOpcode) {
  namespace mesh = zigzag::vortex::mesh;
  const mesh::VortexProgram program{
      .cells        = {{}, {}, {CellValue{std::int64_t{5}}, {}}, {}},
      .instructions = {{0, OpcodeKind::ShapeProject, {2, 2, 2, 2, 2}, {3}, 1},
                       {1, OpcodeKind::Halt, {}, {}, {}}},
      .entry        = 0,
      .outputs      = {{3, true}}};
  const auto sealed = mesh::sealVortexProgram(program);
  ASSERT_FALSE(sealed) << "an artifact holding ShapeProject was sealed";
  EXPECT_THAT(sealed.error(), HasSubstr("ShapeProject"));
}

TEST(VQLShapeProjectTablesTest, ExportRefusesAProgramProjectingAShapeByName) {
  namespace fs    = std::filesystem;
  const auto base = fs::temp_directory_path() / "shapeproject-export-XXXXXX";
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
    const auto op = vm.mintOpcode(OpcodeKind::ShapeProject);
    core.bindInput(op, arena.makeCell());
    for (int operand = 0; operand < 4; ++operand)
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
  EXPECT_THAT(message, HasSubstr("cannot export ShapeProject"));
}

TEST(VQLShapeProjectTablesTest, VagentHoldsItsArityRowAndIsNotImpure) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  auto binds = xanadu::vagent::mintMetaBindSet(arena, core, arena.makeCell(),
                                               arena.makeCell());
  ASSERT_TRUE(binds.has_value());
  xanadu::vagent::MetaRuntime meta(core, vm, *binds);
  EXPECT_EQ(arena.asInt64(binds->validate.linkedCeiling),
            static_cast<std::int64_t>(OpcodeKind::ShapeProject));
  const auto shaped = [&](const std::size_t inputs, const std::size_t outputs,
                          const xanadu::vagent::MetaValidateOptions options) {
    const auto op = vm.mintOpcode(OpcodeKind::ShapeProject);
    for (std::size_t at = 0; at < inputs; ++at)
      core.bindInput(op, arena.makeScalarCell(std::int64_t{1}));
    for (std::size_t at = 0; at < outputs; ++at)
      core.bindOutput(op, arena.makeCell());
    return meta.validate(op, options);
  };
  // Five operands and one output are what the VM takes.
  const auto good = shaped(5, 1, {.runReachable = false});
  EXPECT_TRUE(good.ok) << good.detail;
  const auto fewer = shaped(4, 1, {.runReachable = false});
  EXPECT_FALSE(fewer.ok);
  EXPECT_THAT(fewer.detail, testing::Not(HasSubstr("absent from the arity")));
  EXPECT_FALSE(shaped(5, 2, {.runReachable = false}).ok);
  // It mints cells and writes no link of any existing cell, as ProjectTopology
  // does, so a fragment declared pure may hold one.
  const auto pure = shaped(5, 1, {.runReachable = false, .expectPure = true});
  EXPECT_TRUE(pure.ok) << pure.detail;
}

} // namespace
