/**
 * @file vpl_catenate_ravel_test.cpp
 * @brief Catenate and ravel never link into an operand's cells: results are
 * fresh cells, operands are untouched, at source level through the real
 * compile-and-run path.
 */
#include <cstdint>
#include <gtest/gtest.h>
#include <string>
#include <vector>

#include "common/xanadu/vpl/vpl_engine.hpp"

namespace xanadu::vpl {
namespace {

using Values = std::vector<std::int64_t>;

class VplCatenateRavelTest : public ::testing::Test {
protected:
  Values values(const std::string &source) {
    const auto view = engine.evaluate(source);
    Values out;
    for (const auto cell : view.collectCells(engine.arena())) {
      const auto value = engine.arena().asInt64(cell);
      EXPECT_TRUE(value.has_value()) << source;
      out.push_back(value.value_or(-1));
    }
    return out;
  }

  std::vector<zigzag::CellRef> cells(const std::string &source) {
    return engine.evaluate(source).collectCells(engine.arena());
  }

  VPLEngine engine;
};

TEST_F(VplCatenateRavelTest, RepeatedPrependsToOneBoundOperandAreIndependent) {
  values("A ← 1 2 3");
  const auto before = cells("A");
  EXPECT_EQ(values("B ← 5 , A"), (Values{5, 1, 2, 3}));
  EXPECT_EQ(values("C ← 6 , A"), (Values{6, 1, 2, 3}));
  EXPECT_EQ(values("B"), (Values{5, 1, 2, 3}));
  EXPECT_EQ(values("A"), (Values{1, 2, 3}));
  EXPECT_EQ(cells("A"), before);
}

TEST_F(VplCatenateRavelTest, TwoPrependsOfTheSameScalarCatenateWhole) {
  values("A ← 1 2 3");
  values("B ← 0 , A");
  values("C ← 0 , A");
  EXPECT_EQ(values("B , C"), (Values{0, 1, 2, 3, 0, 1, 2, 3}));
  EXPECT_EQ(values("A"), (Values{1, 2, 3}));
}

TEST_F(VplCatenateRavelTest, PrependsInsideOneExpressionDoNotShareTheOperand) {
  values("A ← 1 2 3");
  EXPECT_EQ(values("(0 , A) , (0 , A)"), (Values{0, 1, 2, 3, 0, 1, 2, 3}));
  EXPECT_EQ(values("+/ (0 , A) , (9 , A)"), (Values{21}));
  EXPECT_EQ(values("(0 , A) + (9 , A)"), (Values{9, 2, 4, 6}));
  EXPECT_EQ(values("A"), (Values{1, 2, 3}));
}

TEST_F(VplCatenateRavelTest, PrependsToALiteralRankAreIndependent) {
  EXPECT_EQ(values("(0 , 1 2 3) , (0 , 1 2 3)"),
            (Values{0, 1, 2, 3, 0, 1, 2, 3}));
  EXPECT_EQ(values("+/ (0 , 1 2 3) , (9 , 1 2 3)"), (Values{21}));
}

TEST_F(VplCatenateRavelTest, PrependToAnIotaRankLeavesTheRankIntact) {
  values("A ← 3⍳d.1");
  const auto original = values("A");
  EXPECT_EQ(values("B ← 0 , A").size(), original.size() + 1);
  EXPECT_EQ(values("C ← 7 , A").front(), 7);
  EXPECT_EQ(values("B").front(), 0);
  EXPECT_EQ(values("B").size(), original.size() + 1);
  EXPECT_EQ(values("A"), original);
}

TEST_F(VplCatenateRavelTest, RankThenScalarAndRankThenRank) {
  values("A ← 1 2 3");
  EXPECT_EQ(values("A , 4"), (Values{1, 2, 3, 4}));
  EXPECT_EQ(values("A , 5"), (Values{1, 2, 3, 5}));
  EXPECT_EQ(values("A , A"), (Values{1, 2, 3, 1, 2, 3}));
  EXPECT_EQ(cells("A , A").size(), 6u);
  EXPECT_EQ(values("A"), (Values{1, 2, 3}));
}

TEST_F(VplCatenateRavelTest, SelfCatenationMintsFreshCells) {
  values("A ← 1 2 3");
  const auto original = cells("A");
  const auto joined   = cells("A , A");
  ASSERT_EQ(joined.size(), 6u);
  for (const auto cell : joined) {
    for (const auto source : original) EXPECT_NE(cell, source);
  }
  EXPECT_EQ(cells("A"), original);
}

TEST_F(VplCatenateRavelTest, ReversedOperandsReadWholeAndAreUntouched) {
  values("A ← 1 2 3");
  EXPECT_EQ(values("0 , ⌽A"), (Values{0, 3, 2, 1}));
  EXPECT_EQ(values("(⌽A) , 0"), (Values{3, 2, 1, 0}));
  EXPECT_EQ(values("(⌽A) , (⌽A)"), (Values{3, 2, 1, 3, 2, 1}));
  EXPECT_EQ(values("A , ⌽A"), (Values{1, 2, 3, 3, 2, 1}));
  EXPECT_EQ(values("(0 , ⌽A) , (9 , ⌽A)"), (Values{0, 3, 2, 1, 9, 3, 2, 1}));
  EXPECT_EQ(values("A"), (Values{1, 2, 3}));
  EXPECT_EQ(values("⌽A"), (Values{3, 2, 1}));
}

TEST_F(VplCatenateRavelTest, EmptyOperands) {
  // An empty rank cannot be carried between programs, so each case binds it
  // inside the program it is used in.
  values("A ← 1 2 3");
  EXPECT_EQ(values("E ← 0⍳d.1; E , A"), (Values{1, 2, 3}));
  EXPECT_EQ(values("E ← 0⍳d.1; A , E"), (Values{1, 2, 3}));
  EXPECT_EQ(values("E ← 0⍳d.1; E , E").size(), 0u);
  EXPECT_EQ(values("E ← 0⍳d.1; 7 , E"), (Values{7}));
  EXPECT_EQ(values("E ← 0⍳d.1; E , 7"), (Values{7}));
  EXPECT_EQ(values("E ← 0⍳d.1; (5 , E) , (6 , E)"), (Values{5, 6}));
  EXPECT_EQ(values("A"), (Values{1, 2, 3}));
}

TEST_F(VplCatenateRavelTest, RavelOfABoundRankIsAFreshCopy) {
  values("A ← 1 2 3");
  const auto original = cells("A");
  const auto raveled  = cells(", A");
  ASSERT_EQ(raveled.size(), 3u);
  for (std::size_t i = 0; i < raveled.size(); ++i) {
    EXPECT_NE(raveled[i], original[i]);
  }
  EXPECT_EQ(values(", ⌽A"), (Values{3, 2, 1}));
  EXPECT_EQ(cells("A"), original);
}

TEST_F(VplCatenateRavelTest, ScalarCatenationChainsStayIndependent) {
  EXPECT_EQ(values("1 , 2"), (Values{1, 2}));
  values("R ← 1 , 2 , 3");
  EXPECT_EQ(values("0 , R"), (Values{0, 1, 2, 3}));
  EXPECT_EQ(values("9 , R"), (Values{9, 1, 2, 3}));
  EXPECT_EQ(values("R"), (Values{1, 2, 3}));
}

TEST_F(VplCatenateRavelTest, AStrandOfRanksIsRefusedByNameNotFlattened) {
  const std::string form = "strand of ranks";
  for (const auto *source : {"(1 2) (3 4)", "A ← 1 2; B ← 3 4; A B", "(1 2) 3",
                             "1 (2 3)", "≢ (1 2) (3 4)"}) {
    VPLEngine fresh;
    try {
      fresh.evaluate(source);
      FAIL() << source << " was answered";
    } catch (const std::exception &error) {
      EXPECT_NE(std::string{error.what()}.find(form), std::string::npos)
          << source << ": " << error.what();
    }
  }
  EXPECT_EQ(values("1 2 3"), (Values{1, 2, 3}));
}

// An element picked out of a rank is a reference to its cell, and a name's
// value is the name's cell: a strand and a scan have cells of their own.
TEST_F(VplCatenateRavelTest, AStrandCopiesWhatItIsMadeOf) {
  values("V ← 5 6 7");
  const auto before = cells("V");
  EXPECT_EQ(values("(V[1]) 9"), (Values{6, 9}));
  EXPECT_EQ(values("9 (V[1])"), (Values{9, 6}));
  EXPECT_EQ(values("(V[2]) (V[0]) (V[2])"), (Values{7, 5, 7}));
  EXPECT_EQ(values("+/ (V[1]) 9"), (Values{15}));
  EXPECT_EQ(values("+\\ (V[1]) 9 (V[0])"), (Values{6, 15, 20}));
  EXPECT_EQ(values("({⍵ + 1} 7) 5"), (Values{8, 5}));
  EXPECT_EQ(values("{(⍵[1]) 9} 4 5 6"), (Values{5, 9}));
  EXPECT_EQ(values("X ← 5\nA ← X 9\nB ← X 8\nA , B"), (Values{5, 9, 5, 8}));
  EXPECT_EQ(values("X"), (Values{5}));
  EXPECT_EQ(cells("V"), before);
  EXPECT_EQ(values("V"), (Values{5, 6, 7}));
}

} // namespace
} // namespace xanadu::vpl
