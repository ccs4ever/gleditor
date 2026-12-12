#include <gtest/gtest.h>

#include <string>

#include "common/xanadu/vql/vql_engine.hpp"

namespace {

using xanadu::vql::VQLEngine;
using zigzag::DimVector;

class VQLSemanticShapeVmTest : public ::testing::Test {
protected:
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  VQLEngine engine{core};

  zigzag::CellRef subject = arena.makeCell("subject");
  zigzag::CellRef kept    = arena.makeCell("kept");
  zigzag::CellRef omitted = arena.makeCell("omitted");
  zigzag::DimRef keep     = engine.resolveDimension("d.keep");
  zigzag::DimRef omit     = engine.resolveDimension("d.omit");
  zigzag::DimRef edge     = engine.resolveDimension("d.edge");

  void SetUp() override {
    ASSERT_TRUE(arena.link(subject, keep, DimVector::POS, kept));
    ASSERT_TRUE(arena.link(subject, omit, DimVector::POS, omitted));
    engine.setVariable("s", subject);
  }

  void expectUntouched() {
    EXPECT_EQ(arena.linked(subject, keep, DimVector::POS), kept);
    EXPECT_EQ(arena.linked(kept, keep, DimVector::NEG), subject);
    EXPECT_EQ(arena.linked(subject, omit, DimVector::POS), omitted);
    EXPECT_EQ(arena.linked(omitted, omit, DimVector::NEG), subject);
  }

  std::string refusalOf(const std::string &query) {
    try {
      engine.execute(query);
    } catch (const std::runtime_error &error) {
      return error.what();
    }
    return {};
  }
};

TEST_F(VQLSemanticShapeVmTest, ApplyShapeMasksInPlaceAndReturnsSubject) {
  EXPECT_EQ(engine.execute("apply_shape($s, {+d.keep})"),
            std::vector<zigzag::CellRef>{subject});
  EXPECT_EQ(arena.linked(subject, keep, DimVector::POS), kept);
  EXPECT_FALSE(arena.linked(subject, omit, DimVector::POS));
  EXPECT_FALSE(arena.linked(omitted, omit, DimVector::NEG));
}

TEST_F(VQLSemanticShapeVmTest, ApplyShapeWildcardKeepsRuleOrder) {
  engine.execute("apply_shape($s, {*, !d.omit})");
  EXPECT_EQ(arena.linked(subject, keep, DimVector::POS), kept);
  EXPECT_FALSE(arena.linked(subject, omit, DimVector::POS));
}

TEST_F(VQLSemanticShapeVmTest, ApplyShapeAssignsReciprocally) {
  const auto target = arena.makeCell("target");
  engine.setVariable("target", target);
  EXPECT_EQ(engine.execute("apply_shape($s, {+d.edge: $target})"),
            std::vector<zigzag::CellRef>{subject});
  EXPECT_EQ(arena.linked(subject, edge, DimVector::POS), target);
  EXPECT_EQ(arena.linked(target, edge, DimVector::NEG), subject);
  EXPECT_FALSE(arena.linked(subject, keep, DimVector::POS));
  EXPECT_FALSE(arena.linked(subject, omit, DimVector::POS));
}

TEST_F(VQLSemanticShapeVmTest, TargetsAreResolvedBeforeTheMaskSevers) {
  engine.execute("apply_shape($s, {+d.edge: $s/+d.omit})");
  EXPECT_EQ(arena.linked(subject, edge, DimVector::POS), omitted);
  EXPECT_FALSE(arena.linked(subject, omit, DimVector::POS));
}

TEST_F(VQLSemanticShapeVmTest, ApplyShapeMasksEveryStreamSubject) {
  const auto other = arena.makeCell("other");
  const auto leaf  = arena.makeCell("leaf");
  ASSERT_TRUE(arena.link(other, omit, DimVector::POS, leaf));
  engine.setVariable("both", std::vector<zigzag::CellRef>{subject, other});
  const auto result = engine.execute("apply_shape($both, {+d.keep})");
  EXPECT_EQ(result, (std::vector<zigzag::CellRef>{subject, other}));
  EXPECT_FALSE(arena.linked(subject, omit, DimVector::POS));
  EXPECT_FALSE(arena.linked(other, omit, DimVector::POS));
  EXPECT_EQ(arena.linked(subject, keep, DimVector::POS), kept);
}

// Two subjects sharing one reciprocal target collide; the check runs at run
// time over cell identity, so the failure is a named collision, not a compile
// refusal, and it comes before the mask.
TEST_F(VQLSemanticShapeVmTest, AssignmentsOverSeveralSubjectsCollideByName) {
  const auto other  = arena.makeCell("other");
  const auto target = arena.makeCell("target");
  engine.setVariable("both", std::vector<zigzag::CellRef>{subject, other});
  engine.setVariable("target", target);
  const auto message = refusalOf("apply_shape($both, {+d.edge: $target})");
  EXPECT_NE(message.find("shape assignment collision"), std::string::npos)
      << message;
  expectUntouched();
  EXPECT_FALSE(arena.linked(target, edge, DimVector::NEG));
}

TEST_F(VQLSemanticShapeVmTest, UnsupportedRulesRefuseBeforeAnyEffect) {
  const auto message =
      refusalOf("apply_shape($s, {+d.keep, d.keep <=> d.omit})");
  EXPECT_NE(message.find("supports only wildcard"), std::string::npos)
      << message;
  expectUntouched();
}

TEST_F(VQLSemanticShapeVmTest, NestedShapeAssignmentRefuses) {
  const auto message =
      refusalOf("apply_shape($s, {+d.edge: {+d.inner: \"expected\"}})");
  EXPECT_NE(message.find("nested shape"), std::string::npos) << message;
  expectUntouched();
}

TEST_F(VQLSemanticShapeVmTest, BidirectionalAssignmentRefuses) {
  engine.setVariable("target", arena.makeCell("target"));
  const auto message = refusalOf("apply_shape($s, {~d.edge: $target})");
  EXPECT_NE(message.find("shape assignments require"), std::string::npos)
      << message;
  expectUntouched();
}

TEST_F(VQLSemanticShapeVmTest, WrongArityRefuses) {
  const auto message = refusalOf("apply_shape($s)");
  EXPECT_NE(message.find("requires 2 argument"), std::string::npos) << message;
  expectUntouched();
}

TEST_F(VQLSemanticShapeVmTest, CloneDimensionAssignmentRefusesBeforeEffects) {
  engine.setVariable("target", arena.makeCell("target"));
  const auto message = refusalOf("apply_shape($s, {+d.clone: $target})");
  EXPECT_NE(message.find("clone dimension"), std::string::npos) << message;
  expectUntouched();
}

TEST_F(VQLSemanticShapeVmTest, SelfTargetOnOneDirectionCollidesAndRefuses) {
  const auto other = arena.makeCell("other");
  engine.setVariable("other", other);
  const auto message =
      refusalOf("apply_shape($s, {*, +d.edge: $s, -d.edge: $other})");
  EXPECT_NE(message.find("reciprocal collision"), std::string::npos) << message;
  EXPECT_NE(message.find("cell-identity"), std::string::npos) << message;
  expectUntouched();
  EXPECT_FALSE(arena.linked(subject, edge, DimVector::POS));
  EXPECT_FALSE(arena.linked(other, edge, DimVector::POS));
}

TEST_F(VQLSemanticShapeVmTest, DistinctTargetsOnOppositeDirectionsRefuse) {
  engine.setVariable("first", arena.makeCell("first"));
  engine.setVariable("second", arena.makeCell("second"));
  const auto message =
      refusalOf("apply_shape($s, {+d.edge: $first, -d.edge: $second})");
  EXPECT_NE(message.find("reciprocal collision"), std::string::npos) << message;
  expectUntouched();
}

TEST_F(VQLSemanticShapeVmTest, SameVariableOnOppositeDirectionsIsAccepted) {
  const auto target = arena.makeCell("target");
  engine.setVariable("target", target);
  engine.execute("apply_shape($s, {+d.edge: $target, -d.edge: $target})");
  EXPECT_EQ(arena.linked(subject, edge, DimVector::POS), target);
  EXPECT_EQ(arena.linked(subject, edge, DimVector::NEG), target);
}

TEST_F(VQLSemanticShapeVmTest, ValuePositionUseLowersThroughTheValuePath) {
  // A comparison operand is compiled by compileValueExpr, not as an argument.
  const auto result = engine.execute(
      "let $x := ## where apply_shape($s, {+d.keep}) == $s return $x");
  (void)result;
  EXPECT_FALSE(arena.linked(subject, omit, DimVector::POS));
  EXPECT_EQ(arena.linked(subject, keep, DimVector::POS), kept);
}

// A shape variable is resolved while compiling (Q-SHAPEVAR), so what refuses
// here is a variable nothing bound, and it is named.
TEST_F(VQLSemanticShapeVmTest, ShapeHeldInAVariableRefusesByName) {
  const auto message = refusalOf("apply_shape($s, $shape)");
  EXPECT_NE(message.find("$shape is not bound"), std::string::npos) << message;
  expectUntouched();
}

TEST_F(VQLSemanticShapeVmTest, ShapeValueOfAnotherFormRefusesByName) {
  const auto message = refusalOf("apply_shape($s, ./+d.shape)");
  EXPECT_NE(message.find("requires a shape literal"), std::string::npos)
      << message;
  expectUntouched();
}

// project lowers to ProjectTopology (vortex_project_topology_test.cpp); what it
// still refuses is a shape that assigns, which is apply_shape's.
TEST_F(VQLSemanticShapeVmTest, ProjectRefusesAssignmentsByNameWithoutEffects) {
  const auto message = refusalOf("project($s, {+d.keep: $s})");
  EXPECT_NE(message.find("project"), std::string::npos) << message;
  EXPECT_NE(message.find("apply_shape"), std::string::npos) << message;
  expectUntouched();
}

TEST_F(VQLSemanticShapeVmTest, ProjectCopiesTopologyWithoutMutatingSource) {
  const auto result = engine.execute("project($s, {+d.keep})");
  ASSERT_EQ(result.size(), 1u);
  EXPECT_NE(result.front(), subject);
  EXPECT_EQ(arena.textOf(result.front()), "subject");
  expectUntouched();
}

} // namespace
