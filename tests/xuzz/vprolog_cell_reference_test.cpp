/**
 * @file vprolog_cell_reference_test.cpp
 * @brief Card F3 of design/projects/vortex-operand-references-frontends.md: a
 *        Prolog term that names a cell is a reference, unifies by the cell it
 *        names, prints as a cell, and relocates on promote.
 *
 * What would have been caught before F3: cell_value/cell_link/cell_span/
 * bridge_edge answered a cell id as an Int64 scalar, so `C = 42` unified with
 * the cell numbered 42, `X is C + 1` computed with a cell number, the answer
 * printed as data, and a promoted answer kept the arena's number and named
 * some other cell.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "common/xanadu/microversion.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vprolog/compiler.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/vlog.hpp"

namespace {

using namespace zigzag;
using namespace zigzag::vortex;

struct Harness {
  ArenaManifold arena;
  VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  xanadu::vprolog::Compiler compiler{core, vm};

  explicit Harness(const Manifold *base = nullptr) : arena(base) {}

  std::vector<LogicSolution> solve(const std::string &query) {
    return compiler.solve(compiler.compileQuery(query), 100);
  }
  std::vector<std::string> all(const std::string &query,
                               const std::string &var) {
    std::vector<std::string> out;
    for (const auto &sol : solve(query)) out.push_back(sol.formatted.at(var));
    return out;
  }
  CellRef reference(const CellRef target) {
    const auto ref = arena.makeReference(target);
    EXPECT_TRUE(ref.has_value());
    return ref.value_or(target);
  }
  std::vector<LogicSolution> equate(const CellRef left, const CellRef right) {
    return compiler.stdlib().solveQuery(
        compiler.stdlib().makeTerm("=", {left, right}));
  }
};

// The question the card asks of unify(): is a reference compared by the cell it
// names, and is it never the number that equals that cell's?
TEST(VprologCellReferenceTest, UnifyComparesAReferenceByTheCellItNames) {
  Harness h;
  auto vlog           = Vlog::over(h.arena);
  const CellRef cell  = h.arena.makeCell("named");
  const CellRef other = h.arena.makeCell("other");
  const CellRef number =
      h.arena.makeScalarCell(static_cast<std::int64_t>(cell));

  EXPECT_FALSE(vlog.unify(h.reference(cell), number).has_value())
      << "a reference unified with the integer equal to its cell";
  EXPECT_FALSE(vlog.unify(number, h.reference(cell)).has_value());
  EXPECT_TRUE(vlog.unify(h.reference(cell), h.reference(cell)).has_value())
      << "two references to one cell must unify";
  EXPECT_FALSE(vlog.unify(h.reference(cell), h.reference(other)).has_value());
  // A reference is not an atom either: its text is empty, as is the atom ''.
  EXPECT_FALSE(vlog.unify(h.reference(cell), h.arena.makeCell("")).has_value());
}

// The same, through the solver: the compiled Unify path copies terms, and a
// copy that lost the reference would turn it into the empty atom.
TEST(VprologCellReferenceTest, SolverKeepsTheDistinctionAcrossAClauseCopy) {
  Harness h;
  const CellRef cell = h.arena.makeCell("named");
  const CellRef number =
      h.arena.makeScalarCell(static_cast<std::int64_t>(cell));

  EXPECT_EQ(h.equate(h.reference(cell), h.reference(cell)).size(), 1U);
  EXPECT_TRUE(h.equate(h.reference(cell), number).empty());
  EXPECT_TRUE(h.equate(number, h.reference(cell)).empty());
  EXPECT_TRUE(h.equate(h.reference(cell), h.arena.makeCell("")).empty());

  // A clause whose argument is a reference: each activation gets a copy that
  // still names the cell.
  auto &stdlib       = h.compiler.stdlib();
  const CellRef pred = stdlib.createPredicate("names");
  stdlib.addClause(pred, stdlib.makeTerm("names", {h.reference(cell)}), {});
  const std::array<CellRef, 1> custom{pred};
  EXPECT_EQ(
      stdlib.solveQuery(stdlib.makeTerm("names", {h.reference(cell)}), custom)
          .size(),
      1U);
  EXPECT_TRUE(
      stdlib.solveQuery(stdlib.makeTerm("names", {number}), custom).empty());
  EXPECT_TRUE(
      stdlib
          .solveQuery(stdlib.makeTerm("names", {h.arena.makeCell("")}), custom)
          .empty());
}

TEST(VprologCellReferenceTest, ACellAnswerPrintsAsACellAndNotAsANumber) {
  Harness h;
  const CellRef alpha = h.arena.makeCell("alpha");
  const CellRef beta  = h.arena.makeCell("beta");
  const CellRef dim   = h.core.mintDimension("d.test");
  ASSERT_TRUE(h.arena.link(alpha, dim, DimVector::POS, beta));

  const auto to = h.all("cell_link(F, 'd.test', 1, T).", "T");
  ASSERT_EQ(to.size(), 1U);
  EXPECT_EQ(to.front(), "#" + std::to_string(beta));
  const auto from = h.all("cell_link(F, 'd.test', 1, T).", "F");
  ASSERT_EQ(from.size(), 1U);
  EXPECT_EQ(from.front(), "#" + std::to_string(alpha));
}

// An answer is a reference a later goal can use, and only a reference.
TEST(VprologCellReferenceTest, AnAnswerFeedsTheNextGoalAsACell) {
  Harness h;
  const CellRef alpha = h.arena.makeCell("alpha");
  const CellRef beta  = h.arena.makeCell("beta");
  const CellRef dim   = h.core.mintDimension("d.test");
  ASSERT_TRUE(h.arena.link(alpha, dim, DimVector::POS, beta));

  EXPECT_EQ(h.all("cell_link(F, 'd.test', 1, T), cell_value(T, V).", "V"),
            (std::vector<std::string>{"beta"}));
  EXPECT_EQ(h.all("cell_link(F, 'd.test', 1, T), cell_link(T, 'd.test', -1, "
                  "B), cell_value(B, V).",
                  "V"),
            (std::vector<std::string>{"alpha"}));
}

TEST(VprologCellReferenceTest, AnIntegerDoesNotNameACell) {
  Harness h;
  auto &stdlib        = h.compiler.stdlib();
  const CellRef alpha = h.arena.makeCell("alpha");
  const CellRef number =
      h.arena.makeScalarCell(static_cast<std::int64_t>(alpha));
  const CellRef value = stdlib.makeVar("V");

  EXPECT_THROW(
      (void)stdlib.solveQuery(stdlib.makeTerm("cell_value", {number, value})),
      std::exception);
  EXPECT_EQ(stdlib
                .solveQuery(
                    stdlib.makeTerm("cell_value", {h.reference(alpha), value}))
                .size(),
            1U);

  // A reference whose target the arena no longer holds names nothing.
  const CellRef stale = h.arena.makeCell();
  ASSERT_TRUE(h.arena.setValueBits(stale, xanadu::ValueKind::OpHandle,
                                   std::uint64_t{1} << 40U));
  EXPECT_TRUE(
      stdlib.solveQuery(stdlib.makeTerm("cell_value", {stale, value})).empty());
}

TEST(VprologCellReferenceTest, ArithmeticOnACellIsATypeError) {
  Harness h;
  const CellRef alpha  = h.arena.makeCell("alpha");
  const CellRef num    = h.arena.makeScalarCell(std::int64_t{1});
  auto &stdlib         = h.compiler.stdlib();
  const CellRef result = stdlib.makeVar("R");
  const CellRef sum    = stdlib.makeTerm("+", {h.reference(alpha), num});
  try {
    (void)stdlib.solveQuery(stdlib.makeTerm("is", {result, sum}));
    FAIL() << "a cell was added to a number";
  } catch (const std::exception &error) {
    EXPECT_THAT(error.what(), testing::HasSubstr("#" + std::to_string(alpha)));
  }
}

// What the card is done by: an answer that names a cell survives promote, as a
// cell. An integer would keep the arena's number.
TEST(VprologCellReferenceTest, AnAnswerNamingACellRelocatesWhenPromoted) {
  auto scroll = std::make_shared<xanadu::UserPermascroll>();
  xanadu::Store store{scroll};
  auto head       = store.sliceGenesis(xanadu::MicroversionId{});
  const auto dim  = store.makeDimension(head, "d.refs");
  head            = store.latest();
  const auto base = store.rebuildManifold(head);

  Harness h{&base};
  const CellRef alpha = h.arena.makeCell("named by the answer");
  const CellRef test  = h.core.mintDimension("d.test");
  const CellRef beta  = h.arena.makeCell("beta");
  ASSERT_TRUE(h.arena.link(alpha, test, DimVector::POS, beta));

  const auto solutions = h.solve("cell_link(F, 'd.test', 1, T).");
  ASSERT_EQ(solutions.size(), 1U);
  // The solution's cells are released with the solve, so the answer is
  // checked as it was printed and then re-minted as the reference it named.
  ASSERT_EQ(solutions.front().formatted.at("F"), "#" + std::to_string(alpha));
  // The reference is re-minted in a bare arena over the same base: promote
  // refuses a walk that reaches the ephemeral cells a Harness mints.
  ArenaManifold fresh{&base};
  const CellRef gamma  = fresh.makeCell("named by the answer");
  const CellRef answer = fresh.makeReference(gamma).value();

  ASSERT_TRUE(
      fresh.link(store.homeCell().value(), dim.dim, DimVector::POS, answer));
  const std::array<CellRef, 1> targets{gamma};
  PromotionBudget budget;
  const std::array<CellRef, 1> vouched{answer};
  budget.relocatedHandles = vouched;
  const auto promoted = promote(store, head, fresh, answer, budget, targets);
  ASSERT_TRUE(promoted.has_value());
  const auto after = store.rebuildManifold(promoted->version);
  const auto saved =
      after.linked(store.homeCell().value(), dim.dim, DimVector::POS);
  ASSERT_TRUE(saved.has_value());
  const auto named = after.handleTarget(*saved);
  ASSERT_TRUE(named.has_value()) << "the promoted answer is not a reference";
  EXPECT_EQ(after.textOf(*named, store), "named by the answer");
  EXPECT_EQ(after.refusedOps(), 0U);
}

// The REPL hands each line to Compiler::compileQuery(string_view), so these
// tests are what a user typing `cell_value(#N, V)` reaches.
TEST(VprologCellReferenceLiteralTest, TypedHandleReadsTheCellItNames) {
  Harness h;
  const CellRef cell = h.arena.makeCell("typed at the prompt");
  const auto text = h.all("cell_value(#" + std::to_string(cell) + ", V).", "V");
  ASSERT_EQ(text.size(), 1U);
  EXPECT_EQ(text.front(), "typed at the prompt");
}

TEST(VprologCellReferenceLiteralTest,
     LiteralIsAReferenceNotTheIntegerEqualToIt) {
  Harness h;
  const CellRef cell  = h.arena.makeCell("named");
  const std::string n = std::to_string(cell);
  EXPECT_EQ(h.solve("X = #" + n + ", Y = #" + n + ", X = Y.").size(), 1U);
  EXPECT_TRUE(h.solve("#" + n + " = " + n + ".").empty())
      << "#N unified with the integer N";
  const auto printed = h.all("X = #" + n + ".", "X");
  ASSERT_EQ(printed.size(), 1U);
  EXPECT_EQ(printed.front(), "#" + n);
}

TEST(VprologCellReferenceLiteralTest, CellTheArenaDoesNotHoldIsRefusedByName) {
  Harness h;
  const std::string beyond = std::to_string(h.arena.cellCount() + 1000);
  try {
    h.compiler.compileQuery("cell_value(#" + beyond + ", V).");
    FAIL() << "a literal naming a missing cell was accepted";
  } catch (const std::exception &error) {
    EXPECT_THAT(std::string(error.what()), testing::HasSubstr("#" + beyond));
    EXPECT_THAT(std::string(error.what()), testing::HasSubstr("does not hold"));
  }
}

TEST(VprologCellReferenceLiteralTest, MalformedLiteralsAreSyntaxErrors) {
  Harness h;
  EXPECT_ANY_THROW(h.compiler.compileQuery("cell_value(#, V)."));
  EXPECT_ANY_THROW(h.compiler.compileQuery("cell_value(#x, V)."));
  EXPECT_ANY_THROW(h.compiler.compileQuery("cell_value(#99999999999, V)."));
}

} // namespace
