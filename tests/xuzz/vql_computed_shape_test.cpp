// Card COMPUTEDVAL (design/projects/vql-shape-dispatch-design.md section
// 11.10): a computed shape rule, `+d.x := expr`, captured by value when the
// shape is made (route (a) of section 8). What is pinned:
//
//  - the value is evaluated once, where the shape is minted, and stored in the
//    rule's cells as an ordinary target, so ShapeHolds, ApplyShape and
//    ShapeProject read it as they read a literal's: the answers match the
//    literal rule's, in the opcodes and in the static lowering of a literal;
//  - changing the inputs after the mint changes nothing the shape holds or
//    assigns;
//  - zero values, several values, a non-scalar and a handle refuse by name, as
//    does an expression that reads the candidate, which needs route (b);
//  - a cell-valued result is copied: the stored target is a fresh cell, never
//    the source cell, and the handle's witness still guards the whole;
//  - composed and shared handles (d.vortex.nested) read the stored value;
//  - the cycles: what the mint costs, and that a reader pays a literal's price.
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <set>
#include <string>
#include <vector>

#include "common/xanadu/vortex/shape_cells.hpp"
#include "common/xanadu/vortex/shape_limits.hpp"
#include "common/xanadu/vortex/view_cells.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vql/execution.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace {

using namespace xanadu::vql;
using namespace zigzag::vortex;
using testing::AllOf;
using testing::HasSubstr;
using zigzag::CellRef;
using zigzag::DimVector;

/// Items a, b, c, d hang off home on d.items. Tags are red, blue, red, red and
/// d.n is 6, 7, 6 and absent, so `{+d.n: 6}` holds for a and c.
struct VQLComputedShapeTest : testing::Test {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  VQLEngine stat{core};
  VQLEngine runtime{core};
  QueryExecutor statExec{stat, vm};
  QueryExecutor runtimeExec{runtime, vm};
  zigzag::DimRef items = stat.resolveDimension("d.items");
  zigzag::DimRef tag   = stat.resolveDimension("d.tag");
  zigzag::DimRef num   = stat.resolveDimension("d.n");
  zigzag::DimRef mark  = stat.resolveDimension("d.mark");
  CellRef a{arena.makeCell("a")};
  CellRef b{arena.makeCell("b")};
  CellRef c{arena.makeCell("c")};
  CellRef d{arena.makeCell("d")};

  void SetUp() override {
    ASSERT_TRUE(arena.link(core.home(), items, DimVector::POS, a));
    ASSERT_TRUE(arena.link(a, items, DimVector::POS, b));
    ASSERT_TRUE(arena.link(b, items, DimVector::POS, c));
    ASSERT_TRUE(arena.link(c, items, DimVector::POS, d));
    const char *tags[]  = {"red", "blue", "red", "red"};
    const CellRef all[] = {a, b, c, d};
    for (std::size_t at = 0; at < 4; ++at)
      ASSERT_TRUE(
          arena.link(all[at], tag, DimVector::POS, arena.makeCell(tags[at])));
    ASSERT_TRUE(arena.link(a, num, DimVector::POS,
                           arena.makeScalarCell(std::int64_t{6})));
    ASSERT_TRUE(arena.link(b, num, DimVector::POS,
                           arena.makeScalarCell(std::int64_t{7})));
    ASSERT_TRUE(arena.link(c, num, DimVector::POS,
                           arena.makeScalarCell(std::int64_t{6})));
    // The first shape of a session names the shape dimensions.
    (void)stat.execute("let $warm := { +d.warm } return $warm");
    stat.setVariable("n", arena.makeScalarCell(std::int64_t{5}));
    runtime.setVariable("n", arena.makeScalarCell(std::int64_t{5}));
  }

  CellRef handleOf(VQLEngine &engine, const std::string &shape) {
    const auto result = engine.tryExecute("let $s := " + shape + " return $s");
    EXPECT_TRUE(result.has_value())
        << shape << ": " << (result ? "" : result.error().message);
    return result && result->size() == 1 ? result->front() : zigzag::noCell;
  }
  CellRef handleOf(const std::string &shape) { return handleOf(stat, shape); }

  std::string refusal(VQLEngine &engine, const std::string &query) {
    const auto result = engine.tryExecute(query);
    EXPECT_FALSE(result.has_value()) << query;
    return result ? "" : result.error().message;
  }
  std::string refusal(const std::string &query) { return refusal(stat, query); }

  /// Which of a, b, c, d the bare predicate `[$held]` keeps.
  std::string kept(VQLEngine &engine, const CellRef handle) {
    engine.setVariable("held", handle);
    const auto result = engine.tryExecute("return ##/d.items[$held]");
    EXPECT_TRUE(result.has_value()) << (result ? "" : result.error().message);
    std::string text;
    if (result)
      for (const CellRef cell : *result) text += arena.textOf(cell);
    return text;
  }
  std::string kept(const CellRef handle) { return kept(stat, handle); }

  /// The disassembly of the query the executor last ran.
  static bool usesOpcode(const std::string_view disassembly,
                         const std::string_view mnemonic) {
    return disassembly.find(mnemonic) != std::string_view::npos;
  }

  /// What each of a..d holds on d.mark afterwards, as text ("-" for nothing).
  std::string marks() {
    std::string text;
    for (const CellRef cell : {a, b, c, d}) {
      const auto link = arena.linked(cell, mark, DimVector::POS);
      if (!link) {
        text += "-";
      } else if (const auto number = arena.asInt64(*link)) {
        text += std::to_string(*number);
      } else {
        text += arena.textOf(*link);
      }
      text += ' ';
    }
    return text;
  }
  void clearMarks() {
    for (const CellRef cell : {a, b, c, d})
      if (arena.linked(cell, mark, DimVector::POS))
        (void)arena.unlink(cell, mark, DimVector::POS);
  }
};

// -- the same answers as the literal rule
// -------------------------------------------

TEST_F(VQLComputedShapeTest, ShapeHoldsAnswersAsTheLiteralRuleDoes) {
  struct Pair {
    std::string computed;
    std::string literal;
  };
  const std::vector<Pair> corpus = {
      {"{ +d.n := $n + 1 }", "{ +d.n: 6 }"},
      {"{ +d.n := 6 }", "{ +d.n: 6 }"},
      {"{ +d.tag := \"red\" }", "{ +d.tag: \"red\" }"},
      {"{ +d.tag := \"blue\" }", "{ +d.tag: \"blue\" }"},
      {"{ *, +d.n := $n + 1 }", "{ *, +d.n: 6 }"},
      {"{ +d.tag, +d.n := $n + 2 }", "{ +d.tag, +d.n: 7 }"},
      {"{ !*, +d.tag, +d.n := $n + 1 }", "{ !*, +d.tag, +d.n: 6 }"},
      {"{ +d.n := $n + 100 }", "{ +d.n: 105 }"},
  };
  for (const auto &[computed, literal] : corpus) {
    SCOPED_TRACE(computed);
    const auto viaComputed = kept(handleOf(computed));
    EXPECT_EQ(viaComputed, kept(handleOf(literal)));
  }
  EXPECT_EQ(kept(handleOf("{ +d.n := $n + 1 }")), "ac");
}

TEST_F(VQLComputedShapeTest, ApplyShapeAssignsAsTheLiteralRuleDoes) {
  struct Pair {
    std::string computed;
    std::string literal;
  };
  const std::vector<Pair> corpus = {
      {"{ +d.tag, +d.mark := $n + 1 }", "{ +d.tag, +d.mark: 6 }"},
      {"{ +d.tag, +d.mark := \"x\" }", "{ +d.tag, +d.mark: \"x\" }"},
      {"{ *, +d.mark := 2.5 }", "{ *, +d.mark: 2.5 }"},
      {"{ +d.mark := true }", "{ +d.mark: true }"},
      {"{ +d.tag, -d.mark := $n }", "{ +d.tag, -d.mark: 5 }"},
  };
  for (const auto &[computed, literal] : corpus) {
    SCOPED_TRACE(computed);
    // The literal through the static lowering, the computed one through the
    // opcode: they must leave the same marks.
    const auto staticHandle = handleOf(literal);
    stat.setVariable("subj", std::vector<CellRef>{a, b, c, d});
    stat.setVariable("held", staticHandle);
    clearMarks();
    ASSERT_TRUE(statExec.execute("apply_shape($subj, $held)").has_value());
    EXPECT_FALSE(usesOpcode(statExec.disassembly(), "] #APPLY_SHAPE "));
    const auto expected = marks();
    clearMarks();

    const auto handle = handleOf(computed);
    stat.setVariable("held", handle);
    const auto outcome = statExec.execute("apply_shape($subj, $held)");
    ASSERT_TRUE(outcome.has_value()) << outcome.error().message;
    EXPECT_TRUE(usesOpcode(statExec.disassembly(), "] #APPLY_SHAPE "))
        << "a computed rule's value is read from the cells by the opcode";
    EXPECT_EQ(marks(), expected);
    clearMarks();
  }
}

TEST_F(VQLComputedShapeTest,
       ShapeProjectRefusesTheStoredTargetAsItDoesALiterals) {
  const auto computed = handleOf("{ +d.tag, +d.n := $n + 1 }");
  const auto literal  = handleOf("{ +d.tag, +d.n: 6 }");
  runtime.setVariable("subj", std::vector<CellRef>{a});
  runtime.setVariable("held", computed);
  const auto viaComputed = refusal(runtime, "project($subj, $held)");
  runtime.setVariable("held", literal);
  const auto viaLiteral = refusal(runtime, "project($subj, $held)");
  EXPECT_THAT(viaComputed, HasSubstr("project accepts dimension masks"));
  EXPECT_THAT(viaComputed, HasSubstr("d.n"));
  EXPECT_EQ(viaComputed, viaLiteral);
}

TEST_F(VQLComputedShapeTest, AMaskOnlyComputedFreeShapeStillProjects) {
  // Only a rule with a target is refused; the rest of the shape is untouched.
  const auto handle = handleOf("{ +d.tag }");
  runtime.setVariable("subj", std::vector<CellRef>{a});
  runtime.setVariable("held", handle);
  EXPECT_TRUE(runtime.tryExecute("project($subj, $held)").has_value());
}

// -- evaluated once, at the mint
// -----------------------------------------------------

TEST_F(VQLComputedShapeTest, ChangingTheInputsAfterTheMintChangesNothing) {
  const CellRef source = arena.makeScalarCell(std::int64_t{5});
  stat.setVariable("n", source);
  const auto handle = handleOf("{ +d.n := $n + 1 }");
  ASSERT_EQ(kept(handle), "ac");

  // Rebind the name, and edit the cell it named.
  stat.setVariable("n", arena.makeScalarCell(std::int64_t{99}));
  ASSERT_TRUE(arena.setValueBits(source, xanadu::ValueKind::Int64, 41));
  EXPECT_EQ(kept(handle), "ac");

  // The assignment is the value the shape was made with, every time.
  stat.setVariable("subj", std::vector<CellRef>{a, b});
  stat.setVariable("held", handleOf("{ +d.tag, +d.mark := $n }"));
  ASSERT_TRUE(statExec.execute("apply_shape($subj, $held)").has_value());
  EXPECT_EQ(marks(), "99 99 - - ");
  clearMarks();
  stat.setVariable("n", arena.makeScalarCell(std::int64_t{1}));
  ASSERT_TRUE(statExec.execute("apply_shape($subj, $held)").has_value());
  EXPECT_EQ(marks(), "99 99 - - ") << "applying twice assigns the same value";
}

TEST_F(VQLComputedShapeTest, AHandleOfAnotherEngineIsReadFromItsCellsToo) {
  const auto handle = handleOf("{ +d.tag, +d.mark := $n + 1 }");
  stat.setVariable("n", arena.makeScalarCell(std::int64_t{50}));
  // The second engine has no table entry for it, so only the cells can answer.
  runtime.setVariable("subj", std::vector<CellRef>{a, b});
  runtime.setVariable("held", handle);
  const auto outcome = runtimeExec.execute("apply_shape($subj, $held)");
  ASSERT_TRUE(outcome.has_value()) << outcome.error().message;
  EXPECT_TRUE(usesOpcode(runtimeExec.disassembly(), "] #APPLY_SHAPE "));
  EXPECT_EQ(marks(), "6 6 - - ");
}

// -- refused by name
// ---------------------------------------------------------------

TEST_F(VQLComputedShapeTest, ZeroValuesRefuseByName) {
  const auto message =
      refusal("let $s := { +d.mark := ##/+d.missing } return $s");
  EXPECT_THAT(message, HasSubstr("computed shape rule 'd.mark'"));
  EXPECT_THAT(message, HasSubstr("yields no value"));
}

TEST_F(VQLComputedShapeTest, SeveralValuesRefuseByName) {
  const auto message = refusal("let $s := { +d.mark := ##/d.items } return $s");
  EXPECT_THAT(message, HasSubstr("computed shape rule 'd.mark'"));
  EXPECT_THAT(message, HasSubstr("yields several values"));
}

TEST_F(VQLComputedShapeTest, ANonScalarOrAHandleRefusesByName) {
  const auto inner = handleOf("{ +d.tag }");
  stat.setVariable("held", inner);
  EXPECT_THAT(
      refusal("let $s := { +d.mark := $held } return $s"),
      AllOf(HasSubstr("computed shape rule 'd.mark'"), HasSubstr("handle")));
  // A shape literal is not a value either; a function answers for each cell.
  EXPECT_THAT(refusal("let $s := { +d.mark := { +d.tag } } return $s"),
              HasSubstr("has a shape as its value"));
  EXPECT_THAT(refusal("let $s := { +d.mark := \\(x) x }; "
                      "return ##/d.items[$s]"),
              HasSubstr("a function answers the rule"));
  // Only a name is known to hold a handle while the shape is compiled. A
  // handle reached through a path has no scalar content and is copied as the
  // empty text it reads as, exactly as a plain `d.x: expr` target is: pinned so
  // the limit is a known one (section 11.10).
  const auto ptr = stat.resolveDimension("d.ptr");
  ASSERT_TRUE(arena.link(a, ptr, DimVector::POS, inner));
  const auto reached = handleOf("{ +d.mark := ##/d.items/+d.ptr }");
  const auto dims    = findShapeDimensions(core);
  ASSERT_TRUE(dims.has_value());
  const auto rule = arena.linked(reached, dims->rule, DimVector::POS);
  ASSERT_TRUE(rule.has_value());
  const auto copy = arena.linked(*rule, dims->target, DimVector::POS);
  ASSERT_TRUE(copy.has_value());
  EXPECT_NE(*copy, inner);
  EXPECT_TRUE(arena.textOf(*copy).empty());
}

TEST_F(VQLComputedShapeTest, AnUnboundNameIsNotABinder) {
  const auto message = refusal("let $s := { +d.mark := $nobody } return $s");
  EXPECT_THAT(message, HasSubstr("computed shape rule 'd.mark'"));
  EXPECT_THAT(message, HasSubstr("not bound"));
  // The plain rule still binds it.
  EXPECT_TRUE(
      stat.tryExecute("let $s := { +d.mark: $nobody } return $s").has_value());
}

TEST_F(VQLComputedShapeTest, ARuleThatReadsTheCandidateIsNoTestHere) {
  // It makes a shape, which a view and std:shape take, but the opcodes that
  // read a shape run no function.
  const auto handle = handleOf("{ +d.label := ./value() }");
  stat.setVariable("held", handle);
  const auto holds = refusal("return ##/d.items[$held]");
  EXPECT_THAT(holds, HasSubstr("computed rule 'd.label'"));
  EXPECT_THAT(holds, HasSubstr("a function answers the rule"));
  stat.setVariable("subj", std::vector<CellRef>{a});
  const auto applied = refusal("apply_shape($subj, $held)");
  EXPECT_THAT(applied, HasSubstr("a function answers the rule"));
  const auto projected = refusal("project($subj, $held)");
  EXPECT_THAT(projected, HasSubstr("a function answers the rule"));
  // The same refusal where another engine's opcode reads the cells.
  runtime.setVariable("subj", std::vector<CellRef>{a});
  runtime.setVariable("held", handle);
  EXPECT_THAT(refusal(runtime, "apply_shape($subj, $held)"),
              HasSubstr("a function answers the rule"));
}

TEST_F(VQLComputedShapeTest, ARuleMadeInALoopOrAFunctionKeepsItsRefusal) {
  // One handle cell serves every turn, so no value is captured for it.
  stat.setVariable("items", std::vector<CellRef>{a, b});
  const auto handles = stat.execute(
      "for $i in $items let $s := { +d.mark := $n + 1 } return $s");
  ASSERT_EQ(handles.size(), 2u);
  stat.setVariable("held", handles.front());
  EXPECT_THAT(refusal("return ##/d.items[$held]"),
              HasSubstr("a function answers the rule"));
  runtime.setVariable("subj", std::vector<CellRef>{a});
  runtime.setVariable("held", handles.front());
  EXPECT_THAT(refusal(runtime, "apply_shape($subj, $held)"),
              HasSubstr("a function answers the rule"));
}

// -- witnesses
// -------------------------------------------------------------------

TEST_F(VQLComputedShapeTest,
       ACellValuedResultIsCopiedAndTheHandleStaysWitnessed) {
  const CellRef source = arena.makeCell("red");
  stat.setVariable("tint", source);
  const auto handle = handleOf("{ +d.tag := $tint }");
  ASSERT_EQ(kept(handle), "acd");

  // The stored target is a cell of the shape's own, not the cell it read.
  const auto dims = findShapeDimensions(core);
  ASSERT_TRUE(dims.has_value());
  const auto first = arena.linked(handle, dims->rule, DimVector::POS);
  ASSERT_TRUE(first.has_value());
  const auto target = arena.linked(*first, dims->target, DimVector::POS);
  ASSERT_TRUE(target.has_value());
  EXPECT_NE(*target, source);
  EXPECT_FALSE(arena.linked(*first, dims->late, DimVector::POS).has_value());

  // Editing the source cell moves nothing the shape holds.
  const std::array<xanadu::PrimediaSpan, 1> blue{arena.intern("blue")};
  ASSERT_TRUE(arena.setContent(source, blue));
  EXPECT_EQ(kept(handle), "acd");

  // The witness covers the handle: a stale number refuses where it is read.
  EXPECT_TRUE(carriesShapeMarker(arena, handle));
  EXPECT_FALSE(
      staleShapeReason(arena, *dims, handle, defaultShapeMaxDepth).has_value());
}

// -- composed and shared
// -----------------------------------------------------------

TEST_F(VQLComputedShapeTest, ASharedComputedHandleIsReadThroughItsBox) {
  // d.ref leads from each item to a cell that itself carries d.n.
  const auto ref              = stat.resolveDimension("d.ref");
  const CellRef targets[]     = {a, b, c, d};
  const std::int64_t values[] = {6, 7, 6, 8};
  for (std::size_t at = 0; at < 4; ++at) {
    const auto hop = arena.makeCell("hop");
    ASSERT_TRUE(arena.link(targets[at], ref, DimVector::POS, hop));
    ASSERT_TRUE(
        arena.link(hop, num, DimVector::POS, arena.makeScalarCell(values[at])));
  }
  const auto computed = stat.tryExecute(
      "let $inner := { +d.n := $n + 1 }; let $outer := { +d.ref: $inner } "
      "return $outer");
  ASSERT_TRUE(computed.has_value()) << computed.error().message;
  const auto literal = handleOf("{ +d.ref: { +d.n: 6 } }");
  EXPECT_EQ(kept(computed->front()), kept(literal));
  EXPECT_EQ(kept(computed->front()), "ac");

  // The nest is shared, not copied: the outer rule carries a box.
  const auto dims = findShapeDimensions(core);
  ASSERT_TRUE(dims.has_value());
  const auto boxes =
      sharedShapeBoxes(arena, *dims, computed->front(), defaultShapeMaxDepth);
  ASSERT_TRUE(boxes.has_value());
  EXPECT_EQ(boxes->size(), 1u);

  // Rebinding afterwards changes nothing it holds, through the box either.
  stat.setVariable("n", arena.makeScalarCell(std::int64_t{70}));
  EXPECT_EQ(kept(computed->front()), "ac");
}

// -- cycles
// ----------------------------------------------------------------------

TEST_F(VQLComputedShapeTest, ACostIsChargedAtTheMintAndAReaderPaysALiterals) {
  const auto cyclesOf = [&](QueryExecutor &executor, const std::string &query) {
    const auto before = vm.totalCycles();
    const auto result = executor.execute(query);
    EXPECT_TRUE(result.has_value()) << (result ? "" : result.error().message);
    return vm.totalCycles() - before;
  };
  const auto literalMint =
      cyclesOf(statExec, "let $l := { +d.n: 6 } return $l");
  const auto computedMint =
      cyclesOf(statExec, "let $k := { +d.n := $n + 1 } return $k");
  EXPECT_GT(computedMint, literalMint)
      << "the evaluation and the copy are paid where the shape is made";

  const auto literal  = handleOf("{ +d.n: 6 }");
  const auto computed = handleOf("{ +d.n := $n + 1 }");
  // The one reader, the opcode itself, over the same candidate.
  const auto holdsCycles = [&](const CellRef handle) {
    const auto out = arena.makeCell();
    const auto op  = vm.mintOpcode(zigzag::vortex::OpcodeKind::ShapeHolds);
    core.bindInput(op, a);
    core.bindInput(op, handle);
    const ShapeLimits limits{};
    core.bindInput(
        op, arena.makeScalarCell(static_cast<std::int64_t>(limits.maxRules)));
    core.bindInput(
        op, arena.makeScalarCell(static_cast<std::int64_t>(limits.maxDepth)));
    core.bindInput(op, arena.makeScalarCell(
                           static_cast<std::int64_t>(limits.maxPathSteps)));
    core.bindOutput(op, out);
    const auto before = vm.totalCycles();
    const auto run    = vm.run(vm.spawnCursor(op), 1000);
    EXPECT_TRUE(run.success) << run.errorMessage;
    return vm.totalCycles() - before;
  };
  EXPECT_EQ(holdsCycles(computed), holdsCycles(literal))
      << "a stored value is a plain read: one cycle per rule, as a literal";
  stat.setVariable("held", computed);

  // The rule read through the opcode is still charged against the budget.
  QueryExecutor tight{stat, vm, QueryExecutionOptions{.maxCycles = 4}};
  const auto starved = tight.execute("return ##/d.items[$held]");
  ASSERT_FALSE(starved.has_value());
  EXPECT_EQ(starved.error().category, QueryExecutionError::Category::Budget);
}

TEST_F(VQLComputedShapeTest, AMintOutOfCyclesLeavesNoShapeToRead) {
  QueryExecutor tight{stat, vm, QueryExecutionOptions{.maxCycles = 3}};
  const auto starved = tight.execute("let $k := { +d.n := $n + 1 } return $k");
  ASSERT_FALSE(starved.has_value());
  EXPECT_EQ(starved.error().category, QueryExecutionError::Category::Budget);
}

} // namespace
