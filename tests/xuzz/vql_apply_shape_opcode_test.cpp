// Card APPLYSHAPE, the opcode (design/projects/vql-shape-dispatch-design.md
// section 11.6): apply_shape of a shape handle read at run time, by the new
// ApplyShape opcode. What is pinned:
//
//  - for every shape the static lowering handles, the opcode leaves the arena
//    as the static program does: the same links, the same boxed scalars, the
//    same refusals, over presence, negated, exact, bidirectional, scalar and
//    path rules and over one subject or several;
//  - the compiler routes a handle to the opcode only where the static lowering
//    cannot read it (a handle another engine made), and keeps the static
//    lowering for the ones it can;
//  - a deep composed shape mutates as its literal does;
//  - every refusal is by name and leaves every subject untouched, whether it
//    is found where the query is compiled or where the opcode runs;
//  - the reciprocal check, the cycle charge and its fuel, the witnesses of the
//    handle, a nested shape and a path, and every table the opcode must be in.
//
// The static engine mints the handle and so has it in its table; a second
// engine over the same core has not, which is what makes its handle one only
// the opcode can apply.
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

#include "../support/scratch_dir.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vagent/meta.hpp"
#include "common/xanadu/vortex/mesh_evaluator.hpp"
#include "common/xanadu/vortex/mesh_result.hpp"
#include "common/xanadu/vortex/path_cells.hpp"
#include "common/xanadu/vortex/program_export.hpp"
#include "common/xanadu/vortex/shape_apply.hpp"
#include "common/xanadu/vortex/shape_cells.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vpl/compiler.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/vql/execution.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace {

using namespace xanadu::vql;
using namespace zigzag::vortex;
using testing::HasSubstr;
using zigzag::CellRef;
using zigzag::DimVector;
using zigzag::vortex::CellValue;
using zigzag::vortex::OpcodeKind;

constexpr std::string_view opcodeMnemonic = "] #APPLY_SHAPE ";

/// Four subjects, each with a tag; a and b have one ref a path over d.ref
/// reaches once, c has none and d has two.
struct Set {
  std::vector<CellRef> cells;
};

struct VQLApplyShapeOpcodeTest : testing::Test {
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
  zigzag::DimRef sub  = stat.resolveDimension("d.sub");

  void SetUp() override {
    // The first shape of a session names the shape dimensions and keeps that
    // query's program, which no test of "no effect" may mistake for an effect.
    (void)stat.execute("let $warm := { +d.warm } return $warm");
  }

  CellRef attach(const CellRef owner, const zigzag::DimRef dim,
                 const char *text) {
    const auto cell = arena.makeCell(text);
    EXPECT_TRUE(arena.link(owner, dim, DimVector::POS, cell));
    return cell;
  }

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
    return set;
  }

  /// Every link of the subjects and of what they reach, as text: what two
  /// runs must agree on, and a refused run must not change.
  std::vector<std::string> describe(const Set &set,
                                    const std::vector<std::size_t> &which) {
    std::set<CellRef> seen;
    std::vector<CellRef> frontier;
    for (const auto at : which) {
      seen.insert(set.cells[at]);
      frontier.push_back(set.cells[at]);
    }
    std::vector<std::string> lines;
    for (std::size_t visit = 0; visit < frontier.size(); ++visit) {
      const CellRef cell = frontier[visit];
      for (const auto &link : arena.dimensionsOf(cell))
        for (const auto direction : {DimVector::POS, DimVector::NEG}) {
          const auto neighbour = link.neighbor(direction);
          if (!neighbour) continue;
          lines.push_back(
              arena.textOf(cell) + " " + arena.textOf(link.dim) +
              (direction == DimVector::POS ? " + " : " - ") +
              arena.textOf(*neighbour) + " kind " +
              std::to_string(static_cast<int>(arena.valueKindOf(*neighbour))));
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
    std::vector<std::string> links;
    Counts counts{};
  };

  /// `apply_shape($subj, $held)` on one engine, over the subjects of @p set
  /// named by @p which.
  Outcome apply(VQLEngine &engine, QueryExecutor &executor, const Set &set,
                const std::vector<std::size_t> &which, const CellRef handle,
                const std::string &query = "apply_shape($subj, $held)") {
    std::vector<CellRef> subjects;
    for (const auto at : which) subjects.push_back(set.cells[at]);
    engine.setVariable("subj", subjects);
    engine.setVariable("held", handle);
    const auto result = executor.execute(query);
    Outcome outcome;
    outcome.ok          = result.has_value();
    outcome.message     = result ? "" : result.error().message;
    outcome.disassembly = std::string{executor.disassembly()};
    outcome.links       = describe(set, which);
    outcome.counts      = counts();
    EXPECT_EQ(arena.outstandingMarks(), 0U) << query;
    return outcome;
  }
  Outcome applyStatic(const Set &set, const std::vector<std::size_t> &which,
                      const CellRef handle) {
    return apply(stat, statExec, set, which, handle);
  }
  Outcome applyRuntime(const Set &set, const std::vector<std::size_t> &which,
                       const CellRef handle) {
    return apply(runtime, runtimeExec, set, which, handle);
  }
};

bool usesOpcode(const std::string &disassembly) {
  return disassembly.find(opcodeMnemonic) != std::string::npos;
}

// -- equivalence
// ---------------------------------------------------------------

struct Case {
  std::string shape;
  std::vector<std::size_t> which;
};

TEST_F(VQLApplyShapeOpcodeTest, TheOpcodeLeavesTheArenaAsTheStaticProgramDoes) {
  const std::vector<std::size_t> one{0}, two{0, 1}, all{0, 1, 2, 3};
  const std::vector<Case> corpus = {
      // presence: the mask alone
      {"{ +d.tag }", one},
      {"{ +d.tag }", all},
      {"{ +d.tag, +d.ref }", two},
      // the wildcard forms, and a shape that keeps nothing
      {"{ * }", all},
      {"{ !* }", all},
      {"{ !* }", one},
      {"{ *, +d.mark: \"x\" }", all},
      {"{ !*, +d.tag, +d.mark: \"x\" }", all},
      // negated and bidirectional
      {"{ *, !d.tag }", all},
      {"{ *, !d.tag, +d.mark: \"x\" }", two},
      {"{ ~d.tag }", all},
      {"{ ~d.tag, +d.mark: \"x\" }", two},
      // exact: a mask that names every link a subject has
      {"{ !*, +d.tag, +d.ref }", two},
      // scalar targets of each type, one subject and several
      {"{ +d.tag, +d.mark: \"x\" }", one},
      {"{ +d.tag, +d.mark: \"x\" }", all},
      {"{ +d.tag, +d.mark: 5 }", all},
      {"{ +d.tag, +d.mark: 2.5 }", two},
      {"{ +d.tag, +d.mark: true }", two},
      {"{ +d.tag, -d.mark: \"x\" }", one},
      {"{ +d.tag, -d.mark: \"x\" }", all},
      {"{ +d.mark: \"x\", +d.sub: \"y\" }", all},
      // a later rule on the same signed edge replaces the earlier assignment
      {"{ +d.mark: \"x\", +d.mark: \"y\" }", all},
      {"{ +d.mark: \"x\", !d.mark }", all},
      {"{ +d.mark: \"x\", *, +d.tag }", all},
      // a path target, one subject and several
      {"{ +d.tag, +d.mark: /+d.ref }", one},
      {"{ +d.tag, +d.mark: /+d.ref }", two},
      {"{ +d.mark: /+d.tag }", all},
      {"{ +d.tag, +d.mark: /+d.tag, +d.sub: \"x\" }", all},
      {"{ *, +d.mark: /+d.ref, -d.sub: \"x\" }", two},
      // a default links only where the subject has no edge on the signed
      // dimension: d.tag is on every subject, d.ref on three of them
      {"{ +d.tag ?: \"x\" }", all},
      {"{ +d.ref ?: \"x\" }", all},
      {"{ +d.ref ?: \"x\" }", one},
      {"{ +d.ref ?: \"x\" }", two},
      {"{ *, +d.mark ?: 5, +d.ref ?: \"x\" }", all},
      {"{ !*, +d.tag ?: \"x\" }", all},
      {"{ !*, +d.ref ?: \"x\" }", all},
      {"{ *, -d.ref ?: \"x\", +d.ref ?: \"y\" }", all},
      // a reverse set beside a default
      {"{ +d.tag ?: \"x\", -d.tag: \"y\" }", all},
      // the fold: a set and a default on one signed edge, in either order, a
      // wildcard or a negation that takes the default back, and a default that
      // stands after one
      {"{ +d.mark: \"x\", +d.mark ?: \"y\" }", all},
      {"{ +d.mark ?: \"y\", +d.mark: \"x\" }", all},
      {"{ +d.mark ?: \"x\", *, +d.tag }", all},
      {"{ +d.mark ?: \"x\", !d.mark }", all},
      {"{ -d.mark ?: \"x\", !d.mark }", all},
      {"{ *, !d.ref, +d.ref ?: \"x\" }", all},
  };
  for (const auto &[shape, which] : corpus) {
    SCOPED_TRACE(shape + " over " + std::to_string(which.size()) +
                 " subject(s)");
    const auto handle   = handleOf(shape);
    const Set viaTable  = makeSet();
    const Set viaOpcode = makeSet();
    const auto expected = applyStatic(viaTable, which, handle);
    const auto actual   = applyRuntime(viaOpcode, which, handle);
    EXPECT_FALSE(usesOpcode(expected.disassembly))
        << "the static lowering stands for a handle it can read";
    EXPECT_TRUE(usesOpcode(actual.disassembly))
        << "a handle another engine made is applied by the opcode";
    ASSERT_EQ(actual.ok, expected.ok)
        << "static: " << expected.message << " opcode: " << actual.message;
    EXPECT_EQ(actual.links, expected.links);
  }
}

TEST_F(VQLApplyShapeOpcodeTest, TheSameRefusalsLeaveTheSubjectsAlone) {
  struct Refused {
    std::string shape;
    std::vector<std::size_t> which;
    std::string text;
  };
  const std::vector<Refused> corpus = {
      {"{ +d.mark: /+d.ref }", {2}, "reaches no cell"},
      {"{ +d.mark: /+d.ref }", {3}, "reaches several cells"},
      {"{ +d.mark: /+d.ref }", {0, 1, 2}, "reaches no cell"},
      {"{ +d.tag, +d.mark: \"x\" , +d.n: /+d.ref }", {0, 3}, "reaches several"},
      // the clone dimension is no assignment's to make
      {"{ +d.clone: \"x\" }", {0}, "clone dimension"},
  };
  for (const auto &[shape, which, text] : corpus) {
    SCOPED_TRACE(shape);
    const auto handle       = handleOf(shape);
    const Set viaTable      = makeSet();
    const Set viaOpcode     = makeSet();
    const auto beforeStatic = describe(viaTable, which);
    const auto beforeOpcode = describe(viaOpcode, which);
    const auto cellsBefore  = counts();
    const auto expected     = applyStatic(viaTable, which, handle);
    EXPECT_FALSE(expected.ok);
    EXPECT_THAT(expected.message, HasSubstr(text));
    const auto opcodeCountsBefore = counts();
    const auto actual             = applyRuntime(viaOpcode, which, handle);
    EXPECT_FALSE(actual.ok);
    EXPECT_THAT(actual.message, HasSubstr(text));
    EXPECT_EQ(actual.links, beforeOpcode) << "a refusal changed a subject";
    EXPECT_EQ(expected.links, beforeStatic);
    EXPECT_EQ(actual.counts, opcodeCountsBefore)
        << "a refusal left cells or a trail behind";
    static_cast<void>(cellsBefore);
  }
}

TEST_F(VQLApplyShapeOpcodeTest, AHandleTheStaticLoweringCanReadStaysStatic) {
  const auto handle  = handleOf("{ +d.tag, +d.mark: \"x\" }");
  const Set set      = makeSet();
  const auto outcome = applyStatic(set, {0, 1}, handle);
  ASSERT_TRUE(outcome.ok) << outcome.message;
  EXPECT_FALSE(usesOpcode(outcome.disassembly));
  // A path target is the static lowering's too (ApplyPath), whoever asks.
  const auto path    = handleOf("{ +d.mark: /+d.tag }");
  const auto viaPath = applyStatic(set, {0}, path);
  ASSERT_TRUE(viaPath.ok) << viaPath.message;
  EXPECT_FALSE(usesOpcode(viaPath.disassembly));
  // A shape written at the call is never a handle.
  runtime.setVariable("subj", std::vector<CellRef>{set.cells[2]});
  ASSERT_TRUE(runtimeExec.execute("apply_shape($subj, { +d.tag })"));
  EXPECT_FALSE(usesOpcode(std::string{runtimeExec.disassembly()}));
}

// -- deep composed shapes
// ----------------------------------------------------------

/// `{ $s<n-1>, +d.m<n>: "v<n>" }` composed @p depth levels over a presence
/// rule: the rules of every level, flattened, one assignment each.
std::string composedOver(const std::size_t depth) {
  std::string script = "let $s0 := { +d.tag }; ";
  for (std::size_t level = 1; level <= depth; ++level)
    script += "let $s" + std::to_string(level) + " := { $s" +
              std::to_string(level - 1) + ", +d.m" + std::to_string(level) +
              ": \"v" + std::to_string(level) + "\" }; ";
  return script + "return $s" + std::to_string(depth);
}

TEST_F(VQLApplyShapeOpcodeTest, ADeepComposedShapeMutatesAsTheStaticOneDoes) {
  for (const std::size_t depth : {1u, 2u, 4u, 8u, 12u}) {
    SCOPED_TRACE("depth " + std::to_string(depth));
    const auto made = stat.tryExecute(composedOver(depth));
    ASSERT_TRUE(made.has_value()) << made.error().message;
    const CellRef handle = made->front();
    const Set viaTable   = makeSet();
    const Set viaOpcode  = makeSet();
    const auto expected  = applyStatic(viaTable, {0, 1, 2, 3}, handle);
    const auto actual    = applyRuntime(viaOpcode, {0, 1, 2, 3}, handle);
    ASSERT_TRUE(expected.ok) << expected.message;
    ASSERT_TRUE(actual.ok) << actual.message;
    EXPECT_TRUE(usesOpcode(actual.disassembly));
    EXPECT_EQ(actual.links, expected.links);
    // Every level's assignment landed on every subject.
    const auto last = arena.linked(
        viaOpcode.cells[2],
        stat.resolveDimension("d.m" + std::to_string(depth)), DimVector::POS);
    ASSERT_TRUE(last.has_value());
    EXPECT_EQ(arena.textOf(*last), "v" + std::to_string(depth));
  }
}

TEST_F(VQLApplyShapeOpcodeTest, ASharedNestIsRefusedByNameAndTouchesNothing) {
  // A rule whose target is a variable holding a shape shares it by a box: it
  // is a nested rule, which apply_shape has never assigned.
  const auto made = stat.tryExecute(
      "let $inner := { +d.sub }; let $s := { +d.tag, +d.mark: $inner } "
      "return $s");
  ASSERT_TRUE(made.has_value()) << made.error().message;
  const Set set      = makeSet();
  const auto before  = describe(set, {0, 1});
  const auto counted = counts();
  for (VQLEngine *engine : {&stat, &runtime}) {
    SCOPED_TRACE(engine == &stat ? "the recorded handle" : "an unrecorded one");
    auto &executor     = engine == &stat ? statExec : runtimeExec;
    const auto outcome = apply(*engine, executor, set, {0, 1}, made->front());
    EXPECT_FALSE(outcome.ok);
    EXPECT_THAT(outcome.message, HasSubstr("nested"));
    EXPECT_EQ(outcome.links, before);
    EXPECT_EQ(outcome.counts, counted);
  }
}

TEST_F(VQLApplyShapeOpcodeTest, ALiteralNestIsRefusedByName) {
  const auto handle  = handleOf("{ +d.tag, +d.mark: { +d.sub } }");
  const Set set      = makeSet();
  const auto before  = describe(set, {0});
  const auto outcome = applyRuntime(set, {0}, handle);
  EXPECT_FALSE(outcome.ok);
  EXPECT_THAT(outcome.message, HasSubstr("nested"));
  EXPECT_EQ(outcome.links, before);
}

TEST_F(VQLApplyShapeOpcodeTest, ALateRuleIsRefusedByName) {
  stat.setVariable("one", std::vector<CellRef>{makeSet().cells[0]});
  const auto made = stat.tryExecute(
      "for $i in $one let $s := { +d.tag, +d.mark: $i } return $s");
  ASSERT_TRUE(made.has_value()) << made.error().message;
  const Set set      = makeSet();
  const auto before  = describe(set, {0});
  const auto outcome = applyRuntime(set, {0}, made->front());
  EXPECT_FALSE(outcome.ok);
  EXPECT_THAT(outcome.message, HasSubstr("d.vortex.late"));
  EXPECT_EQ(outcome.links, before);
}

TEST_F(VQLApplyShapeOpcodeTest, APivotRuleIsRefusedByName) {
  const auto made = stat.tryExecute("let $s := { d.tag <=> d.ref } return $s");
  ASSERT_TRUE(made.has_value()) << made.error().message;
  const Set set      = makeSet();
  const auto before  = describe(set, {0});
  const auto outcome = applyRuntime(set, {0}, made->front());
  EXPECT_FALSE(outcome.ok);
  EXPECT_THAT(outcome.message,
              ::testing::AnyOf(HasSubstr("pivot"), HasSubstr("view")));
  EXPECT_EQ(outcome.links, before);
}

// -- the opcode on its own: what the compiler's checks are not there to catch
// -------------------------------------------------------------------------

/// An ApplyShape step minted by hand, as the compiler emits it but with none of
/// its specialise-time checks, so the opcode's own are what answer.
struct Minted {
  CellRef op;
  CellRef out;
};

struct VQLApplyShapeRunTimeTest : VQLApplyShapeOpcodeTest {
  Minted mint(const CellRef subject, const CellRef handle,
              const ShapeLimits &limits = {}) {
    const auto out = arena.makeCell();
    const auto op  = vm.mintOpcode(OpcodeKind::ApplyShape);
    core.bindInput(op, subject);
    core.bindInput(op, handle);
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
    /// The counts once the cursor exists, and once the step is over.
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

  /// One step; the reason it refused, empty when it did not.
  std::string refused(const CellRef subject, const CellRef handle,
                      const ShapeLimits &limits = {}) {
    const auto [op, out] = mint(subject, handle, limits);
    const auto stepped   = stepOp(op);
    EXPECT_FALSE(stepped.result.success);
    EXPECT_EQ(stepped.after, stepped.before);
    return stepped.result.errorMessage;
  }

  ShapeDimensions shapeDims() const {
    return findShapeDimensions(core).value_or(ShapeDimensions{});
  }
  PathDimensions pathDims() const {
    return findPathDimensions(core).value_or(PathDimensions{});
  }
};

TEST_F(VQLApplyShapeRunTimeTest, ARefusalBeforeTheWritesLeavesTheSubjectAlone) {
  const Set set     = makeSet();
  const auto handle = handleOf("{ +d.tag, +d.mark: \"x\" }");
  const auto before = describe(set, {0});
  // Past the rule ceiling: refused by name, and nothing was boxed or masked.
  ShapeLimits tight = {};
  tight.maxRules    = 1;
  EXPECT_THAT(refused(set.cells[0], handle, tight),
              HasSubstr("maximum size 1 rules"));
  EXPECT_EQ(describe(set, {0}), before);
  // Within it, the same operands apply.
  const auto [op, out] = mint(set.cells[0], handle);
  const auto stepped   = stepOp(op, out);
  ASSERT_TRUE(stepped.result.success) << stepped.result.errorMessage;
  EXPECT_EQ(stepped.cells, std::vector<CellRef>{set.cells[0]});
  const auto linked = arena.linked(set.cells[0], mark, DimVector::POS);
  ASSERT_TRUE(linked.has_value());
  EXPECT_EQ(arena.textOf(*linked), "x");
}

TEST_F(VQLApplyShapeRunTimeTest, ARefusalAfterTheBoxIsMintedUndoesIt) {
  // c has no ref, so the path reaches no cell after the scalar was boxed: the
  // box is gone and every link is as it was.
  const Set set        = makeSet();
  const auto handle    = handleOf("{ +d.sub: \"x\", +d.mark: /+d.ref }");
  const auto before    = describe(set, {2});
  const auto [op, out] = mint(set.cells[2], handle);
  const auto stepped   = stepOp(op);
  EXPECT_FALSE(stepped.result.success);
  EXPECT_THAT(stepped.result.errorMessage, HasSubstr("reaches no cell"));
  EXPECT_EQ(describe(set, {2}), before);
  EXPECT_EQ(stepped.after, stepped.before) << "the box was left behind";
  EXPECT_EQ(arena.outstandingMarks(), 0U);
}

TEST_F(VQLApplyShapeRunTimeTest, AHandleThatIsNotAShapeIsRefusedByName) {
  const Set set = makeSet();
  static_cast<void>(handleOf("{ +d.tag }"));
  const auto before = describe(set, {0});
  EXPECT_THAT(refused(set.cells[0], set.cells[1]),
              HasSubstr("not a shape handle"));
  const auto path = stat.tryExecute("let $p := /+d.ref; return $p");
  ASSERT_TRUE(path.has_value());
  EXPECT_THAT(refused(set.cells[0], path->front()),
              HasSubstr("not a shape handle"));
  EXPECT_EQ(describe(set, {0}), before);
}

TEST_F(VQLApplyShapeRunTimeTest, AStaleOrMissingWitnessIsRefusedByName) {
  const Set set      = makeSet();
  const auto handle  = handleOf("{ +d.tag, +d.mark: \"x\" }");
  const auto before  = describe(set, {0});
  const auto witness = *arena.linked(handle, shapeDims().epoch, DimVector::POS);
  ASSERT_TRUE(arena.setValueBits(witness, xanadu::ValueKind::Int64, 12345));
  EXPECT_THAT(refused(set.cells[0], handle),
              HasSubstr("released and its number reused"));
  ASSERT_TRUE(arena.unlink(handle, shapeDims().epoch, DimVector::POS));
  EXPECT_THAT(refused(set.cells[0], handle), HasSubstr("no epoch witness"));
  EXPECT_EQ(describe(set, {0}), before);
}

TEST_F(VQLApplyShapeRunTimeTest, ANestedShapesWitnessIsCheckedBeforeAnyRule) {
  const Set set     = makeSet();
  const auto handle = handleOf("{ +d.tag, +d.mark: { +d.sub } }");
  const auto first  = *arena.linked(handle, shapeDims().rule, DimVector::POS);
  const auto second = *arena.linked(first, shapeDims().rule, DimVector::POS);
  const auto nested = *arena.linked(second, shapeDims().nested, DimVector::POS);
  ASSERT_TRUE(arena.unlink(nested, shapeDims().epoch, DimVector::POS));
  const auto before = describe(set, {0});
  const auto reason = refused(set.cells[0], handle);
  EXPECT_THAT(reason, HasSubstr("nested in a handle"));
  EXPECT_THAT(reason, HasSubstr("no epoch witness"));
  EXPECT_EQ(describe(set, {0}), before);
}

TEST_F(VQLApplyShapeRunTimeTest, AStalePathWitnessIsRefusedByName) {
  const Set set      = makeSet();
  const auto handle  = handleOf("{ +d.tag, +d.mark: /+d.ref }");
  const auto first   = *arena.linked(handle, shapeDims().rule, DimVector::POS);
  const auto second  = *arena.linked(first, shapeDims().rule, DimVector::POS);
  const auto path    = *arena.linked(second, shapeDims().via, DimVector::POS);
  const auto before  = describe(set, {0});
  const auto witness = *arena.linked(path, pathDims().epoch, DimVector::POS);
  ASSERT_TRUE(arena.setValueBits(witness, xanadu::ValueKind::Int64, 12345));
  EXPECT_THAT(refused(set.cells[0], handle),
              HasSubstr("released and its number reused"));
  core.breakLink(path, pathDims().epoch, false);
  EXPECT_THAT(refused(set.cells[0], handle), HasSubstr("witness is missing"));
  EXPECT_EQ(describe(set, {0}), before);
}

TEST_F(VQLApplyShapeRunTimeTest, ThePathStepCeilingStopsAPathThatIsTooLong) {
  const Set set        = makeSet();
  const auto handle    = handleOf("{ +d.mark: /+d.ref/+d.ref }");
  ShapeLimits shorter  = {};
  shorter.maxPathSteps = 1;
  const auto before    = describe(set, {3});
  EXPECT_THAT(refused(set.cells[3], handle, shorter), HasSubstr("step"));
  EXPECT_EQ(describe(set, {3}), before);
}

TEST_F(VQLApplyShapeRunTimeTest,
       NegatedAssignmentsAndNonCellSubjectsAreRefused) {
  const Set set     = makeSet();
  const auto handle = handleOf("{ +d.tag, !d.mark: \"x\" }");
  const auto before = describe(set, {0});
  EXPECT_THAT(refused(set.cells[0], handle),
              HasSubstr("one signed dimension rule"));
  const auto bidir = handleOf("{ +d.tag, ~d.mark: \"x\" }");
  EXPECT_THAT(refused(set.cells[0], bidir),
              HasSubstr("one signed dimension rule"));
  EXPECT_EQ(describe(set, {0}), before);
  // Operands the opcode does not take.
  const auto op = vm.mintOpcode(OpcodeKind::ApplyShape);
  core.bindInput(op, set.cells[0]);
  core.bindInput(op, handle);
  core.bindInput(op, arena.makeScalarCell(std::int64_t{1}));
  core.bindOutput(op, arena.makeCell());
  const auto short_ = stepOp(op);
  EXPECT_FALSE(short_.result.success);
  EXPECT_THAT(short_.result.errorMessage,
              HasSubstr("rejects 3 input operand(s)"));
}

// -- the reciprocal claims
// ---------------------------------------------------------

TEST_F(VQLApplyShapeOpcodeTest, SubjectsAndPartnersMustNotNameOneSlotTwice) {
  const Set set = makeSet();
  // A repeated subject asks one slot for two partners: the literal is boxed
  // afresh for each, so they differ.
  const auto handle = handleOf("{ +d.mark: \"x\" }");
  const auto before = describe(set, {0, 0});
  auto outcome      = apply(runtime, runtimeExec, set, {0, 0}, handle);
  EXPECT_FALSE(outcome.ok);
  EXPECT_THAT(outcome.message, HasSubstr("shape assignment collision"));
  EXPECT_EQ(outcome.links, before);
}

TEST_F(VQLApplyShapeOpcodeTest, TheCollisionTestIsTheStaticOnesByName) {
  // a and b sit on one rank ending in a shared cell, so a path to the rank's
  // last cell sends both subjects to one partner, whose one reciprocal slot
  // cannot serve two.
  const Set set     = makeSet();
  const auto rank   = stat.resolveDimension("d.rk");
  const auto shared = arena.makeCell("shared");
  ASSERT_TRUE(arena.link(set.cells[0], rank, DimVector::POS, set.cells[1]));
  ASSERT_TRUE(arena.link(set.cells[1], rank, DimVector::POS, shared));
  const auto handle   = handleOf("{ +d.edge: /+d.rk[-1] }");
  const auto before   = describe(set, {0, 1});
  const auto expected = applyStatic(set, {0, 1}, handle);
  EXPECT_FALSE(expected.ok);
  EXPECT_THAT(expected.message, HasSubstr("shape assignment collision"));
  EXPECT_EQ(expected.links, before);
  const auto actual = applyRuntime(set, {0, 1}, handle);
  EXPECT_FALSE(actual.ok);
  EXPECT_THAT(actual.message, HasSubstr("shape assignment collision"));
  EXPECT_EQ(actual.links, before);
}

TEST(VQLApplyShapeCollisionTest, CompatibleClaimsPassAndIncompatibleOnesDoNot) {
  const ShapeApplyPlan forward{
      .assignments = {{.dimension = 1,
                       .direction = DimVector::POS,
                       .kind      = ShapeAssignment::Kind::Scalar,
                       .source    = 0,
                       .name      = "d.x"}}};
  using Ids = std::vector<ShapeCellIdentity>;
  const std::vector<ShapeCellIdentity> subjects{1, 2};
  // Distinct subjects, distinct partners.
  EXPECT_FALSE(
      reciprocalCollision(forward, subjects, std::vector<Ids>{Ids{10, 11}}));
  // One partner for two subjects: its one reciprocal slot is claimed twice.
  EXPECT_TRUE(
      reciprocalCollision(forward, subjects, std::vector<Ids>{Ids{10, 10}}));
  // One subject twice with two partners.
  EXPECT_TRUE(reciprocalCollision(forward, std::vector<ShapeCellIdentity>{1, 1},
                                  std::vector<Ids>{Ids{10, 11}}));
  // The same subject twice with one partner is compatible.
  EXPECT_FALSE(reciprocalCollision(forward,
                                   std::vector<ShapeCellIdentity>{1, 1},
                                   std::vector<Ids>{Ids{10, 10}}));

  ShapeApplyPlan both = forward;
  both.assignments.push_back({.dimension = 1,
                              .direction = DimVector::NEG,
                              .kind      = ShapeAssignment::Kind::Scalar,
                              .source    = 0,
                              .name      = "d.x"});
  // The forward partner of subject 1 is subject 2, and 2's reverse partner is
  // 1: the claims agree (1.POS = 2 and 2.NEG = 1 are one link, twice).
  EXPECT_FALSE(reciprocalCollision(both, subjects,
                                   std::vector<Ids>{Ids{2, 20}, Ids{30, 1}}));
  // Subject 2's reverse partner is 1, yet 1's forward partner is not 2.
  EXPECT_TRUE(reciprocalCollision(both, subjects,
                                  std::vector<Ids>{Ids{10, 20}, Ids{30, 1}}));
}

// -- cycles and fuel
// -------------------------------------------------------------------

TEST_F(VQLApplyShapeRunTimeTest, OneCycleIsChargedForEachRuleRead) {
  const Set set = makeSet();
  std::vector<std::uint64_t> cycles;
  for (const std::size_t rules : {1u, 4u, 16u, 64u}) {
    std::string shape = "{ ";
    for (std::size_t at = 0; at < rules; ++at)
      shape += (at == 0 ? "+d.r" : ", +d.r") + std::to_string(at);
    shape += " }";
    const auto handle    = handleOf(shape);
    const auto [op, out] = mint(set.cells[0], handle);
    const auto ran       = stepOp(op, out, 1000);
    ASSERT_TRUE(ran.result.success) << ran.result.errorMessage;
    cycles.push_back(ran.cycles);
  }
  // The step's own cycle and one for each rule read.
  EXPECT_EQ(cycles, (std::vector<std::uint64_t>{2, 5, 17, 65}));
}

TEST_F(VQLApplyShapeRunTimeTest, ThePathWalkersStepsAreChargedToo) {
  const Set set  = makeSet();
  const auto one = handleOf("{ +d.mark: /+d.ref }");
  const auto two = handleOf("{ +d.mark2: /+d.ref/+d.ref }");
  std::vector<std::uint64_t> cycles;
  for (const auto &[subject, handle] :
       {std::pair{set.cells[0], one}, std::pair{set.cells[3], two}}) {
    const auto [op, out] = mint(subject, handle);
    cycles.push_back(stepOp(op, out, 1000).cycles);
  }
  // The step, the rule, and each step of the path.
  EXPECT_EQ(cycles.front(), 1u + 1u + 1u);
  EXPECT_GE(cycles.back(), 1u + 1u + 1u);
}

TEST_F(VQLApplyShapeRunTimeTest,
       ExhaustedCyclesEndInTheUsualWordsAndUndoNothingHalf) {
  const Set set     = makeSet();
  std::string shape = "{ ";
  for (std::size_t at = 0; at < 200; ++at)
    shape += (at == 0 ? "+d.r" : ", +d.r") + std::to_string(at);
  shape += ", +d.mark: \"x\" }";
  const auto handle    = handleOf(shape);
  const auto before    = describe(set, {0});
  const auto [op, out] = mint(set.cells[0], handle);
  const auto spent     = stepOp(op, out, 50);
  EXPECT_FALSE(spent.result.success);
  EXPECT_EQ(spent.result.errorMessage, "Exceeded max cycles");
  EXPECT_EQ(describe(set, {0}), before);
  const auto [again, answer] = mint(set.cells[0], handle);
  EXPECT_TRUE(stepOp(again, answer, 1000).result.success);
}

TEST_F(VQLApplyShapeOpcodeTest, AQueryUnderACycleLimitIsStoppedAsABudget) {
  const auto handle = handleOf("{ +d.tag, +d.mark: \"x\" }");
  const Set set     = makeSet();
  runtime.setVariable("subj", std::vector<CellRef>{set.cells[0]});
  runtime.setVariable("held", handle);
  QueryExecutor limited{runtime, vm, {.maxCycles = 3}};
  const auto before = describe(set, {0});
  const auto result = limited.execute("apply_shape($subj, $held)");
  ASSERT_FALSE(result.has_value());
  EXPECT_THAT(result.error().message, HasSubstr("cycle"));
  EXPECT_EQ(describe(set, {0}), before);
}

// -- every place a new opcode must be known
// -------------------------------------------

TEST(VQLApplyShapeTablesTest, ItIsAppendedAfterEveryExistingOpcode) {
  EXPECT_EQ(static_cast<std::int64_t>(OpcodeKind::ApplyShape), 102);
  EXPECT_EQ(static_cast<std::int64_t>(OpcodeKind::ApplyShape),
            static_cast<std::int64_t>(OpcodeKind::ShapeHolds) + 1);
  EXPECT_EQ(static_cast<std::int64_t>(OpcodeKind::ShapeHolds), 101);
}

TEST(VQLApplyShapeTablesTest, TheDecodeCeilingsReachItAndStopThere) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  // ApplyShape is not the top ordinal (ShapeProject follows it), so the decode
  // must reach it and go on to the one that is.
  const auto here = static_cast<std::int64_t>(OpcodeKind::ApplyShape);
  EXPECT_EQ(vm.getOpcodeKind(arena.makeScalarCell(here)),
            OpcodeKind::ApplyShape);
  EXPECT_TRUE(
      vm.registerProgramOps(std::vector<CellRef>{arena.makeScalarCell(here)}));
  const auto top = static_cast<std::int64_t>(zigzag::vortex::lastOpcode);
  EXPECT_GE(top, here);
  EXPECT_FALSE(vm.getOpcodeKind(arena.makeScalarCell(top + 1)));
}

TEST(VQLApplyShapeTablesTest, TheNameTablesKnowItOnce) {
  EXPECT_EQ(zigzag::vortex::opcodeMnemonic(OpcodeKind::ApplyShape),
            "APPLY_SHAPE");
  for (const auto other : {OpcodeKind::ShapeHolds, OpcodeKind::ApplyPath,
                           OpcodeKind::ProjectTopology})
    EXPECT_NE(zigzag::vortex::opcodeMnemonic(other),
              zigzag::vortex::opcodeMnemonic(OpcodeKind::ApplyShape));
}

TEST(VQLApplyShapeTablesTest, MeshRefusesItAsImpureNamingTheOpcode) {
  namespace mesh = zigzag::vortex::mesh;
  const mesh::VortexProgram program{
      .cells        = {{}, {}, {CellValue{std::int64_t{5}}, {}}, {}},
      .instructions = {{0, OpcodeKind::ApplyShape, {2, 2, 2, 2, 2}, {3}, 1},
                       {1, OpcodeKind::Halt, {}, {}, {}}},
      .entry        = 0,
      .outputs      = {{3, true}}};
  const auto sealed = mesh::sealVortexProgram(program);
  ASSERT_FALSE(sealed) << "an artifact holding ApplyShape was sealed";
  EXPECT_THAT(sealed.error(), HasSubstr("ApplyShape"));
}

TEST(VQLApplyShapeTablesTest, ExportDoesNotRefuseAProgramApplyingAShape) {
  namespace fs    = std::filesystem;
  const auto base = test_support::scratchRoot() / "applyshape-export-XXXXXX";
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
    const auto op = vm.mintOpcode(OpcodeKind::ApplyShape);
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
  // C2 lifted the table row: the handle travels with the arena. What still
  // refuses by name is a computed handle (handle_export_run_test.cpp).
  EXPECT_EQ(message, "");
}

TEST(VQLApplyShapeTablesTest, VagentHoldsItsArityRowAndCountsItImpure) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  auto binds = xanadu::vagent::mintMetaBindSet(arena, core, arena.makeCell(),
                                               arena.makeCell());
  ASSERT_TRUE(binds.has_value());
  xanadu::vagent::MetaRuntime meta(core, vm, *binds);
  EXPECT_EQ(arena.asInt64(binds->validate.linkedCeiling),
            static_cast<std::int64_t>(zigzag::vortex::lastOpcode));
  const auto shaped = [&](const std::size_t inputs, const std::size_t outputs,
                          const xanadu::vagent::MetaValidateOptions options) {
    const auto op = vm.mintOpcode(OpcodeKind::ApplyShape);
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
  // It writes links, so a fragment declared pure may not hold one.
  const auto pure = shaped(5, 1, {.runReachable = false, .expectPure = true});
  EXPECT_FALSE(pure.ok);
}

} // namespace
