// Card SHAPEDEFAULT (design/projects/vql-shape-dispatch-design.md section
// 11.15): a default rule in a shape literal, `+d.x ?: v`, links its value only
// where the subject has no edge on that signed dimension. What is pinned:
//
//  - the three routes that write (`$owner{...}`, the static `apply_shape` for
//    one subject and for a stream, and the `ApplyShape` opcode) leave an
//    existing edge alone and link a fresh scalar where there is none;
//  - the fold: a later set, wildcard or negation takes an earlier default
//    back, a default after a negation or a wildcard stands, and an exact mask
//    `{!*, +d.x ?: 5}` keeps an existing `+d.x`;
//  - the reciprocal check counts every default as if it applied, so a refusal
//    never depends on which subject holds the edge;
//  - a default is refused by name where a write has no meaning (a predicate,
//    project), and a closed value only is accepted, captured where the shape
//    is made;
//  - a set still overwrites (a plain target through apply_shape).
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "../support/scratch_dir.hpp"
#include "common/xanadu/multi_store.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/shape_cells.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vql/execution.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace {

using namespace xanadu::vql;
using testing::AllOf;
using testing::HasSubstr;
using zigzag::CellRef;
using zigzag::DimVector;

constexpr std::string_view opcodeMnemonic = "] #APPLY_SHAPE ";

/// `bare` has no edge at all, `held` has `+d.x -> old` and `-d.y -> back`.
struct VQLShapeDefaultTest : testing::Test {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  VQLEngine stat{core};
  VQLEngine runtime{core};
  QueryExecutor statExec{stat, vm};
  QueryExecutor runtimeExec{runtime, vm};
  zigzag::DimRef x    = stat.resolveDimension("d.x");
  zigzag::DimRef y    = stat.resolveDimension("d.y");
  zigzag::DimRef peer = stat.resolveDimension("d.peer");
  zigzag::DimRef tag  = stat.resolveDimension("d.tag");
  CellRef bare{arena.makeCell("bare")};
  CellRef held{arena.makeCell("held")};
  CellRef old{arena.makeCell("old")};
  CellRef back{arena.makeCell("back")};

  void SetUp() override {
    ASSERT_TRUE(arena.link(held, x, DimVector::POS, old));
    ASSERT_TRUE(arena.link(held, y, DimVector::NEG, back));
    // The first shape of a session names the d.vql.* dimensions.
    (void)stat.execute("let $warm := { +d.warm } return $warm");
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

  std::optional<CellRef> edge(const CellRef cell, const zigzag::DimRef dim,
                              const DimVector direction = DimVector::POS) {
    return arena.linked(cell, dim, direction);
  }
  std::string text(const std::optional<CellRef> cell) {
    if (!cell) return "-";
    if (const auto number = arena.asInt64(*cell))
      return std::to_string(*number);
    return arena.textOf(*cell);
  }

  /// A fresh bare cell and a fresh cell that holds `+d.x`.
  CellRef makeBare(const char *name) { return arena.makeCell(name); }
  CellRef makeHeld(const char *name) {
    const CellRef cell = arena.makeCell(name);
    EXPECT_TRUE(arena.link(cell, x, DimVector::POS, arena.makeCell("old")));
    return cell;
  }

  /// Which way a handle is applied: the static lowering reads the table of the
  /// engine that made it, the second engine only has the cells and so runs
  /// the opcode.
  enum class Route { Static, Opcode };
  std::string_view disassembly(const Route route) const {
    return route == Route::Static ? statExec.disassembly()
                                  : runtimeExec.disassembly();
  }
  auto applyHandle(const Route route, const CellRef handle,
                   const std::vector<CellRef> &subjects) {
    VQLEngine &engine       = route == Route::Static ? stat : runtime;
    QueryExecutor &executor = route == Route::Static ? statExec : runtimeExec;
    engine.setVariable("subj", subjects);
    engine.setVariable("held", handle);
    return executor.execute("apply_shape($subj, $held)");
  }
  static bool usesOpcode(const std::string_view disassembly) {
    return disassembly.find(opcodeMnemonic) != std::string_view::npos;
  }
};

// -- the mask route -----------------------------------------------------------

TEST_F(VQLShapeDefaultTest, AMaskDefaultLinksOnlyWhereNoEdgeExists) {
  stat.setVariable("owner", bare);
  ASSERT_TRUE(stat.tryExecute("$owner{*, +d.x ?: 5}").has_value());
  ASSERT_TRUE(edge(bare, x));
  EXPECT_EQ(text(edge(bare, x)), "5");

  stat.setVariable("owner", held);
  ASSERT_TRUE(stat.tryExecute("$owner{*, +d.x ?: 5}").has_value());
  EXPECT_EQ(edge(held, x), old) << "the present edge is untouched";
  EXPECT_EQ(edge(old, x, DimVector::NEG), held) << "and so is its back-link";
}

TEST_F(VQLShapeDefaultTest, AReverseMaskDefaultReadsTheNegativeSign) {
  // `held` has `-d.y` but no `-d.x`; `+d.x` is not the edge it asks about.
  stat.setVariable("owner", held);
  ASSERT_TRUE(stat.tryExecute("$owner{*, -d.x ?: 7}").has_value());
  EXPECT_EQ(text(edge(held, x, DimVector::NEG)), "7");
  EXPECT_EQ(edge(held, x), old);
  stat.setVariable("owner", held);
  ASSERT_TRUE(stat.tryExecute("$owner{*, -d.y ?: 7}").has_value());
  EXPECT_EQ(edge(held, y, DimVector::NEG), back);
}

// -- apply_shape, static -----------------------------------------------------

TEST_F(VQLShapeDefaultTest, ApplyShapeDefaultLinksOnlyWhereNoEdgeExists) {
  stat.setVariable("subj", std::vector<CellRef>{bare});
  ASSERT_TRUE(
      stat.tryExecute("apply_shape($subj, {*, +d.x ?: 5})").has_value());
  EXPECT_EQ(text(edge(bare, x)), "5");
  stat.setVariable("subj", std::vector<CellRef>{held});
  ASSERT_TRUE(
      stat.tryExecute("apply_shape($subj, {*, +d.x ?: 5})").has_value());
  EXPECT_EQ(edge(held, x), old);

  // A mixed stream takes the lockstep path: each subject its own answer.
  const CellRef one = makeBare("one"), two = makeHeld("two"),
                three = makeBare("three");
  const auto kept     = edge(two, x);
  stat.setVariable("subj", std::vector<CellRef>{one, two, three});
  const auto outcome = statExec.execute("apply_shape($subj, {*, +d.x ?: 5})");
  ASSERT_TRUE(outcome.has_value()) << outcome.error().message;
  EXPECT_EQ(text(edge(one, x)), "5");
  EXPECT_EQ(edge(two, x), kept);
  EXPECT_EQ(text(edge(three, x)), "5");
  EXPECT_NE(edge(one, x), edge(three, x)) << "one fresh scalar for each";
}

TEST_F(VQLShapeDefaultTest, AnExactMaskDefaultKeepsAnExistingEdge) {
  // Ruling 4: `{!*, +d.x ?: 5}` keeps `+d.x` as the set rule would, and drops
  // everything else. Through the mask route, then both lowerings.
  stat.setVariable("owner", held);
  ASSERT_TRUE(stat.tryExecute("$owner{!*, +d.x ?: 5}").has_value());
  EXPECT_EQ(edge(held, x), old);
  EXPECT_FALSE(edge(held, y, DimVector::NEG));

  const CellRef other = makeBare("other");
  ASSERT_TRUE(arena.link(other, y, DimVector::NEG, arena.makeCell("b2")));
  stat.setVariable("owner", other);
  ASSERT_TRUE(stat.tryExecute("$owner{!*, +d.x ?: 5}").has_value());
  EXPECT_EQ(text(edge(other, x)), "5");
  EXPECT_FALSE(edge(other, y, DimVector::NEG));

  const CellRef third  = makeHeld("third");
  const auto thirdEdge = edge(third, x);
  ASSERT_TRUE(arena.link(third, y, DimVector::NEG, arena.makeCell("b3")));
  stat.setVariable("subj", std::vector<CellRef>{third});
  ASSERT_TRUE(
      stat.tryExecute("apply_shape($subj, {!*, +d.x ?: 5})").has_value());
  EXPECT_EQ(edge(third, x), thirdEdge);
  EXPECT_FALSE(edge(third, y, DimVector::NEG));
}

TEST_F(VQLShapeDefaultTest,
       ADefaultAfterANegationStandsAndBeforeOneIsTakenBack) {
  // `{!d.x, +d.x ?: 5}`: the negation hides both signs, the default after it
  // stands and keeps an existing `+d.x`, so only `-d.x` goes.
  const CellRef both = makeHeld("both");
  ASSERT_TRUE(arena.link(both, x, DimVector::NEG, arena.makeCell("rev")));
  stat.setVariable("subj", std::vector<CellRef>{both});
  ASSERT_TRUE(
      stat.tryExecute("apply_shape($subj, {*, !d.x, +d.x ?: 5})").has_value());
  EXPECT_TRUE(edge(both, x));
  EXPECT_EQ(text(edge(both, x)), "old");
  EXPECT_FALSE(edge(both, x, DimVector::NEG));

  // `{+d.x ?: 5, !d.x}` and `{-d.x ?: 5, !d.x}`: a later negation takes a
  // default of either sign back, and nothing refuses.
  for (const std::string &shape :
       {"{*, +d.x ?: 5, !d.x}", "{*, -d.x ?: 5, !d.x}"}) {
    SCOPED_TRACE(shape);
    const CellRef subject = makeBare("subject");
    stat.setVariable("subj", std::vector<CellRef>{subject});
    const auto outcome = stat.tryExecute("apply_shape($subj, " + shape + ")");
    ASSERT_TRUE(outcome.has_value()) << outcome.error().message;
    EXPECT_FALSE(edge(subject, x));
    EXPECT_FALSE(edge(subject, x, DimVector::NEG));
  }
  // A wildcard after it takes it back too.
  const CellRef wild = makeBare("wild");
  stat.setVariable("subj", std::vector<CellRef>{wild});
  ASSERT_TRUE(
      stat.tryExecute("apply_shape($subj, {+d.x ?: 5, *})").has_value());
  EXPECT_FALSE(edge(wild, x));
}

TEST_F(VQLShapeDefaultTest, ASetAndADefaultOnOneSignedEdgeFoldToTheSet) {
  const CellRef one = makeBare("one"), two = makeHeld("two");
  for (const std::string &shape : {"{*, +d.x: \"set\", +d.x ?: \"dflt\"}",
                                   "{*, +d.x ?: \"dflt\", +d.x: \"set\"}"}) {
    SCOPED_TRACE(shape);
    stat.setVariable("subj", std::vector<CellRef>{one, two});
    ASSERT_TRUE(
        stat.tryExecute("apply_shape($subj, " + shape + ")").has_value());
    EXPECT_EQ(text(edge(one, x)), "set");
    EXPECT_EQ(text(edge(two, x)), "set") << "the set overwrites";
  }
}

TEST_F(VQLShapeDefaultTest,
       APlainTargetOverwritesAnExistingEdgeThroughApplyShape) {
  const CellRef subject = makeHeld("subject");
  const auto before     = edge(subject, x);
  stat.setVariable("subj", std::vector<CellRef>{subject});
  ASSERT_TRUE(
      stat.tryExecute("apply_shape($subj, {*, +d.x: \"new\"})").has_value());
  EXPECT_EQ(text(edge(subject, x)), "new");
  EXPECT_NE(edge(subject, x), before);
  EXPECT_FALSE(arena.linked(*before, x, DimVector::NEG))
      << "the old partner lost its back-link";

  // The same through the opcode, on a handle the second engine cannot read
  // from a table.
  const CellRef again = makeHeld("again");
  const auto handle   = handleOf("{ *, +d.x: \"new\" }");
  const auto outcome  = applyHandle(Route::Opcode, handle, {again});
  ASSERT_TRUE(outcome.has_value()) << outcome.error().message;
  EXPECT_TRUE(usesOpcode(disassembly(Route::Opcode)));
  EXPECT_EQ(text(edge(again, x)), "new");
}

// -- the reciprocal check counts every default as if it applied ---------------

TEST_F(VQLShapeDefaultTest, ADefaultCollisionIsDataIndependent) {
  // `b` holds `d.peer -> a`, so the reverse set `-d.x: /+d.peer` writes a's
  // `+d.x` slot from b's side while the default would write it from a's own,
  // with a fresh partner. The refusal is the same whether or not a holds the
  // edge, and it leaves the arena as it found it.
  const std::string shape = "{ *, +d.x ?: 5, -d.x: /+d.peer }";
  for (const bool withEdge : {false, true}) {
    for (const Route route : {Route::Static, Route::Opcode}) {
      SCOPED_TRACE(std::string{withEdge ? "with" : "without"} + " edge, " +
                   (route == Route::Static ? "static" : "opcode"));
      const CellRef a = withEdge ? makeHeld("a") : makeBare("a");
      const CellRef b = makeBare("b");
      ASSERT_TRUE(arena.link(b, peer, DimVector::POS, a));
      ASSERT_TRUE(arena.link(a, peer, DimVector::POS, b));
      const auto handle  = handleOf(shape);
      const auto before  = edge(a, x);
      const auto outcome = applyHandle(route, handle, {a, b});
      ASSERT_FALSE(outcome.has_value());
      EXPECT_THAT(outcome.error().message,
                  HasSubstr("shape assignment collision: incompatible "
                            "reciprocal targets"));
      EXPECT_EQ(edge(a, x), before) << "no scalar linked on refusal";
      EXPECT_FALSE(edge(a, x, DimVector::NEG));
      EXPECT_FALSE(edge(b, x, DimVector::NEG));
      EXPECT_FALSE(edge(b, x));
    }
  }
}

TEST_F(VQLShapeDefaultTest, ADuplicateSubjectRefusesWithOrWithoutTheEdge) {
  for (const bool withEdge : {false, true}) {
    for (const Route route : {Route::Static, Route::Opcode}) {
      SCOPED_TRACE(std::string{withEdge ? "with" : "without"} + " edge, " +
                   (route == Route::Static ? "static" : "opcode"));
      const CellRef a    = withEdge ? makeHeld("a") : makeBare("a");
      const auto handle  = handleOf("{ *, +d.x ?: 5 }");
      const auto outcome = applyHandle(route, handle, {a, a});
      ASSERT_FALSE(outcome.has_value());
      EXPECT_THAT(outcome.error().message, HasSubstr("shape assignment "
                                                     "collision"));
    }
  }
}

TEST_F(VQLShapeDefaultTest, TwoDefaultsOnTwoSubjectsGetFreshPartners) {
  for (const Route route : {Route::Static, Route::Opcode}) {
    SCOPED_TRACE(route == Route::Static ? "static" : "opcode");
    const CellRef a = makeBare("a"), b = makeBare("b");
    const auto handle  = handleOf("{ *, +d.x ?: 5 }");
    const auto outcome = applyHandle(route, handle, {a, b});
    ASSERT_TRUE(outcome.has_value()) << outcome.error().message;
    EXPECT_EQ(text(edge(a, x)), "5");
    EXPECT_EQ(text(edge(b, x)), "5");
    EXPECT_NE(edge(a, x), edge(b, x));
  }
}

// -- the opcode reads a store-backed subject's edge ---------------------------

TEST_F(VQLShapeDefaultTest, TheOpcodeAndTheStaticLoweringAgreeOnAMixedStream) {
  const std::vector<std::string> shapes = {
      "{ *, +d.x ?: \"x\" }",
      "{ *, +d.tag ?: \"x\" }",
      "{ !*, +d.x ?: \"x\" }",
      "{ *, +d.x ?: \"x\", +d.y ?: 4 }",
      "{ *, +d.x: \"x\", +d.x ?: \"y\" }",
      "{ *, +d.x ?: \"y\", +d.x: \"x\" }",
      "{ *, +d.x ?: \"x\", *, +d.tag }",
      "{ *, -d.x ?: \"x\" }",
  };
  const auto describe = [&](const std::vector<CellRef> &cells) {
    std::string out;
    for (const CellRef cell : cells) {
      for (const zigzag::DimRef dim : {x, y, tag})
        for (const DimVector dir : {DimVector::POS, DimVector::NEG})
          out += text(edge(cell, dim, dir)) + ",";
      out += "|";
    }
    return out;
  };
  for (const auto &shape : shapes) {
    SCOPED_TRACE(shape);
    const auto handle                    = handleOf(shape);
    const std::vector<CellRef> viaTable  = {makeBare("p"), makeHeld("q"),
                                            makeBare("r"), makeHeld("s")};
    const std::vector<CellRef> viaOpcode = {makeBare("p"), makeHeld("q"),
                                            makeBare("r"), makeHeld("s")};
    for (const auto *cells : {&viaTable, &viaOpcode}) {
      ASSERT_TRUE(
          arena.link((*cells)[0], tag, DimVector::POS, arena.makeCell("t")));
      ASSERT_TRUE(
          arena.link((*cells)[2], y, DimVector::NEG, arena.makeCell("u")));
    }
    const auto expected = applyHandle(Route::Static, handle, viaTable);
    const auto actual   = applyHandle(Route::Opcode, handle, viaOpcode);
    ASSERT_EQ(actual.has_value(), expected.has_value())
        << (expected ? "" : expected.error().message) << " / "
        << (actual ? "" : actual.error().message);
    EXPECT_FALSE(usesOpcode(disassembly(Route::Static)));
    EXPECT_TRUE(usesOpcode(disassembly(Route::Opcode)));
    EXPECT_EQ(describe(viaOpcode), describe(viaTable));
  }
}

// -- refusals ----------------------------------------------------------------

TEST_F(VQLShapeDefaultTest, ADefaultIsRefusedInAPredicateAndByProject) {
  const auto predicate = HasSubstr("default rule");
  EXPECT_THAT(refusal("return ##/d.items[{ +d.x ?: 1 }]"), predicate);
  EXPECT_THAT(refusal("return any(##/d.items, { +d.x ?: 1 })"), predicate);
  EXPECT_THAT(refusal("return all(##/d.items, { +d.x ?: 1 })"), predicate);
  EXPECT_THAT(refusal("return none(##/d.items, { +d.x ?: 1 })"), predicate);
  const auto handle = handleOf("{ *, +d.x ?: 1 }");
  stat.setVariable("held", handle);
  stat.setVariable("subj", std::vector<CellRef>{held});
  EXPECT_THAT(refusal("return ##/d.items[$held]"), predicate);
  EXPECT_THAT(
      refusal("project($subj, { *, +d.x ?: 1 })"),
      AllOf(HasSubstr("project accepts dimension masks"), HasSubstr("d.x")));
  EXPECT_THAT(refusal("project($subj, $held)"), HasSubstr("d.x"));
  EXPECT_EQ(edge(held, x), old) << "the subject is untouched";
  runtime.setVariable("held", handle);
  runtime.setVariable("subj", std::vector<CellRef>{held});
  EXPECT_THAT(refusal(runtime, "project($subj, $held)"),
              HasSubstr("default rule"));
}

TEST_F(VQLShapeDefaultTest, AColonDefaultAfterADefaultTargetRefuses) {
  EXPECT_THAT(refusal("let $s := { +d.tag ?: 5 := 6 } return $s"),
              AllOf(HasSubstr("':=' default"), HasSubstr("d.tag")));
  EXPECT_THAT(refusal("let $s := { +d.tag ?:= 6 } return $s"),
              AllOf(HasSubstr("?:="), HasSubstr("d.tag")));
  EXPECT_THAT(refusal("let $s := { +d.tag ?:: 6 } return $s"),
              AllOf(HasSubstr("?::"), HasSubstr("d.tag")));
  EXPECT_THAT(refusal("let $s := { +d.tag ? : 6 } return $s"), HasSubstr("?:"));
}

TEST_F(VQLShapeDefaultTest, ARefusalAtMintNamesWhatIsNotClosed) {
  EXPECT_THAT(refusal("let $s := { +d.x ?: ./+d.y } return $s"),
              HasSubstr("relative to the subject"));
  EXPECT_THAT(refusal("let $s := { +d.x ?: \\(v) v } return $s"),
              HasSubstr("closure"));
  EXPECT_THAT(refusal("let $s := { +d.x ?: /+d.fwd[1] } return $s"),
              HasSubstr("a path is read per subject"));
  EXPECT_THAT(refusal("let $s := { +d.x ?: { +d.q } } return $s"),
              HasSubstr("shape"));
  EXPECT_THAT(refusal("let $s := { +d.x ?: $unbound } return $s"),
              HasSubstr("not bound"));
  EXPECT_THAT(refusal("let $s := { !d.x ?: 1 } return $s"),
              HasSubstr("one signed dimension rule"));
  EXPECT_THAT(refusal("let $s := { ~d.x ?: 1 } return $s"),
              HasSubstr("one signed dimension rule"));
  stat.setVariable("subj", std::vector<CellRef>{bare});
  EXPECT_THAT(refusal("apply_shape($subj, { +d.clone ?: 1 })"),
              HasSubstr("clone dimension"));
  stat.setVariable("none", std::vector<CellRef>{});
  EXPECT_THAT(refusal("let $s := { +d.x ?: $none } return $s"),
              HasSubstr("no value"));
  stat.setVariable("two", std::vector<CellRef>{bare, held});
  EXPECT_THAT(refusal("let $s := { +d.x ?: $two } return $s"),
              HasSubstr("several values"));
}

// -- any closed expression, captured at the mint ------------------------------

TEST_F(VQLShapeDefaultTest, ADefaultMayBeAnyClosedExpressionCapturedOnce) {
  const CellRef source = arena.makeScalarCell(std::int64_t{7});
  stat.setVariable("n", source);
  const auto handle = handleOf("{ *, +d.x ?: $n + 1 }");
  // Edit the cell and rebind the name: the shape holds what it was made with.
  ASSERT_TRUE(arena.setValueBits(source, xanadu::ValueKind::Int64, 40));
  stat.setVariable("n", arena.makeScalarCell(std::int64_t{99}));
  for (int turn = 0; turn < 2; ++turn) {
    const CellRef subject = makeBare("subject");
    const auto outcome    = applyHandle(Route::Static, handle, {subject});
    ASSERT_TRUE(outcome.has_value()) << outcome.error().message;
    EXPECT_TRUE(usesOpcode(disassembly(Route::Static)))
        << "an expression's value is read from the cells";
    EXPECT_EQ(text(edge(subject, x)), "8") << "turn " << turn;
  }
  // Inline, evaluated once for the application and copied to each subject.
  const CellRef one = makeBare("one"), two = makeBare("two");
  stat.setVariable("subj", std::vector<CellRef>{one, two});
  // Applied to several subjects, the value is read once and copied to each.
  // (The handle is made by an earlier query, as a computed value's is: a shape
  // made and applied in one query is specialised before it has been made.)
  stat.setVariable("held", handle);
  const auto inlineApply = statExec.execute("apply_shape($subj, $held)");
  ASSERT_TRUE(inlineApply.has_value()) << inlineApply.error().message;
  EXPECT_EQ(text(edge(one, x)), "8");
  EXPECT_EQ(text(edge(two, x)), "8");
  EXPECT_NE(edge(one, x), edge(two, x));
  // And through the mask route.
  const CellRef owner = makeBare("owner");
  stat.setVariable("owner", owner);
  const auto masked = stat.tryExecute("$owner{*, +d.x ?: $n + 1}");
  ASSERT_TRUE(masked.has_value()) << masked.error().message;
  // A set of the same expression is the reference for what is linked.
  const CellRef plain = makeBare("plain");
  stat.setVariable("owner", plain);
  ASSERT_TRUE(stat.tryExecute("$owner{*, +d.x: $n + 1}").has_value());
  stat.setVariable("owner", owner);
  ASSERT_TRUE(edge(owner, x)) << "the default links";
  EXPECT_EQ(text(edge(owner, x)), text(edge(plain, x)));
}

TEST_F(VQLShapeDefaultTest, ADefaultKeepsItsKindThroughTheCells) {
  const auto handle = handleOf("{ *, +d.x ?: 5 }");
  const auto dims   = zigzag::vortex::findShapeDimensions(core);
  ASSERT_TRUE(dims);
  const auto first = arena.linked(handle, dims->rule, DimVector::POS);
  ASSERT_TRUE(first);
  const auto second = arena.linked(*first, dims->rule, DimVector::POS);
  ASSERT_TRUE(second);
  EXPECT_EQ(arena.textOf(*arena.linked(*second, dims->kind, DimVector::POS)),
            std::string{zigzag::vortex::shapeKindDefault});
  EXPECT_TRUE(arena.linked(*second, dims->target, DimVector::POS));
}

// -- a store-backed subject's edge is an edge ---------------------------------

TEST(VQLShapeDefaultStoreTest, ARunTimeDefaultReadsAStoreBackedSubjectsEdge) {
  // The subject's `d.text` edge lives in a loaded store that nothing has
  // proxied yet. Read with `linked` it would look absent and the default would
  // overwrite it; ApplyShape reads with `linkedMinting`, which answers the
  // edge.
  const auto directory =
      test_support::scratchRoot() / "shape_default_store_test";
  std::filesystem::remove_all(directory);
  {
    xanadu::UserPermascroll::Config config;
    config.storageDir  = directory;
    auto scroll        = std::make_shared<xanadu::UserPermascroll>(config);
    auto store         = std::make_shared<xanadu::Store>(scroll);
    const auto genesis = store->sliceGenesis(xanadu::MicroversionId{});
    const auto dim     = store->makeDimension(genesis, "d.text");
    const auto cell    = store->makeCell(dim.version, "quoted bytes");
    const auto linked = store->setLink(cell, store->homeCell().value(), dim.dim,
                                       false, store->cellRefOf(cell).value());
    xanadu::MultiStoreCoordinator coordinator;
    coordinator.addStore("source", "primary", store, linked);
    VQLEngine maker(coordinator);
    VQLEngine applier(coordinator.core());
    zigzag::vortex::VortexVM vm{coordinator.core()};
    QueryExecutor makerExec{maker, vm};
    QueryExecutor applierExec{applier, vm};
    (void)maker.execute("let $warm := { +d.warm } return $warm");
    const auto home = maker.execute("##source");
    ASSERT_EQ(home.size(), 1U);
    auto &arena     = coordinator.arena();
    const auto text = maker.resolveDimension("d.text");
    const auto made =
        maker.tryExecute("let $s := { *, +d.text ?: 1 + 1 } return $s");
    ASSERT_TRUE(made.has_value()) << made.error().message;
    applier.setVariable("subj", std::vector<CellRef>{home.front()});
    applier.setVariable("held", made->front());
    const auto outcome = applierExec.execute("apply_shape($subj, $held)");
    ASSERT_TRUE(outcome.has_value()) << outcome.error().message;
    EXPECT_TRUE(applierExec.disassembly().find(opcodeMnemonic) !=
                std::string::npos);
    const auto kept = arena.linkedMinting(home.front(), text, DimVector::POS);
    ASSERT_TRUE(kept);
    EXPECT_EQ(arena.textOf(*kept), "quoted bytes")
        << "the store's own edge survives the default";
  }
  std::filesystem::remove_all(directory);
}

} // namespace
