/**
 * @file logic_relations_errors_test.cpp
 * @brief The stdlib, store and arena relations: errors for ill-typed
 * arguments, the cells an enumeration may see, and the settings model cache.
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <exception>
#include <set>
#include <string>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/ops.hpp"
#include "common/xanadu/provenance.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/system_docs.hpp"
#include "common/xanadu/vortex/logic_compile.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vprolog/compiler.hpp"
#include "common/xanadu/vprolog/parser.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace zigzag::vortex::logic {
// Defined in logic_relations.cpp: how many times a provider has built the
// settings model from a bound store. A test seam, like ownedGoalSignatures().
std::size_t settingsModelBuilds() noexcept;
} // namespace zigzag::vortex::logic

namespace {

using namespace zigzag;
using namespace zigzag::vortex;

// A cell answer reads "#N": the cell's number, spelled as a cell.
std::uint64_t idOf(const std::string &text) {
  EXPECT_TRUE(text.starts_with('#')) << text;
  return std::stoull(text.substr(1));
}

struct RelationHarness {
  ArenaManifold arena;
  VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  xanadu::vprolog::Compiler compiler{core, vm};

  std::vector<std::string> all(const std::string &query, const std::string &var,
                               std::size_t max = 100000) {
    const auto compiled = compiler.compileQuery(query);
    std::vector<std::string> out;
    for (const auto &sol : compiler.solve(compiled, max)) {
      const auto it = sol.formatted.find(var);
      out.push_back(it == sol.formatted.end() ? "?" : it->second);
    }
    return out;
  }

  // The message of the exception the query raises, or "" when it ran.
  std::string errorOf(const std::string &query) {
    try {
      (void)all(query, "X", 1);
    } catch (const std::exception &err) {
      return err.what();
    }
    return {};
  }
};

// Every relation, one argument position at a time, bound to a value of the
// wrong type. Each is an ISO type error naming the relation, not a quiet
// `false.`, the way arithmetic on a non-number is.
TEST(LogicRelationErrorsTest, WrongTypeArgumentsRaiseNamedTypeErrors) {
  const std::vector<std::pair<std::string, std::string>> cases{
      {"cell_value(foo, V).", "cell_value/2"},
      {"cell_value(1, V).", "cell_value/2"},
      {"cell_link(1, 7, pos, T).", "cell_link/4"},
      {"cell_value(1.5, V).", "cell_value/2"},
      {"cell_value(f(x), V).", "cell_value/2"},
      {"cell_link(foo, D, R, T).", "cell_link/4"},
      {"cell_link(1, 2, R, T).", "cell_link/4"},
      {"cell_link(1, 7, 3, T).", "cell_link/4"},
      {"cell_link(1, 7, pos, baz).", "cell_link/4"},
      {"cell_span(foo, S, L).", "cell_span/3"},
      {"cell_span(1, 2, 3).", "cell_span/3"},
      {"cell_span(C, a, 3).", "cell_span/3"},
      {"cell_span(C, 2, b).", "cell_span/3"},
      {"bridge_edge(foo, D).", "bridge_edge/2"},
      {"bridge_edge(1, foo).", "bridge_edge/2"},
      {"bridge_edge(foo, D, V).", "bridge_edge/3"},
      {"bridge_edge(1, D, V).", "bridge_edge/3"},
      {"bridge_edge(U, 2, V).", "bridge_edge/3"},
      {"bridge_edge(U, D, foo).", "bridge_edge/3"},
      {"vortex_module(1).", "vortex_module/1"},
      {"stdlib_module(f(x)).", "stdlib_module/1"},
      {"vortex_function(1).", "vortex_function/1"},
      {"vortex_function(a, 2).", "vortex_function/2"},
      {"stdlib_function(1, f).", "stdlib_function/2"},
      {"vortex_instruction(1, s, S, L).", "vortex_instruction/4"},
      {"vortex_instruction(m, 2, S, L).", "vortex_instruction/4"},
      {"vortex_instruction(m, s, one, L).", "vortex_instruction/4"},
      {"vortex_contract(m, s, 1, L).", "vortex_contract/4"},
      {"vortex_param(m, s, input, slot, T).", "vortex_param/5"},
      {"vortex_param(m, s, input, 1, target).", "vortex_param/5"},
      {"cell_link(C, D, pos, T).", "cell_link/4"},
      {"setting(1, V).", "setting/2"},
      {"setting_shape(1, V).", "setting_shape/2"},
      {"setting_default(f(x), V).", "setting_default/2"},
      {"transclude(1, S, T).", "transclude/3"},
      {"xanalink(L, 2, R).", "xanalink/3"},
  };
  for (const auto &[goal, name] : cases) {
    RelationHarness h;
    const std::string err = h.errorOf(goal);
    EXPECT_NE(err.find("type error"), std::string::npos) << goal << ": " << err;
    EXPECT_NE(err.find(name), std::string::npos) << goal << ": " << err;
  }
}

// An unbound variable is the generative mode, and a well-typed bound argument
// that matches nothing is an ordinary failure: neither is an error.
TEST(LogicRelationErrorsTest, WellTypedArgumentsAreNotErrors) {
  for (const std::string goal :
       {"cell_value(C, V).", "cell_link(C, D, R, T).", "cell_span(C, S, L).",
        "bridge_edge(U, D).", "bridge_edge(U, 'd.role', V).",
        "vortex_module(nosuch).", "vortex_function(F).",
        "vortex_instruction(m, s, 0, L).", "vortex_param(m, s, input, 1, T).",
        "setting(nosuch, V).", "transclude(a, b, c).", "xanalink(l, t, r)."}) {
    RelationHarness h;
    EXPECT_EQ(h.errorOf(goal), "") << goal;
  }
}

// A known relation called at an arity it does not have names the arities it
// does; a name that no one has is an existence error.
TEST(LogicRelationErrorsTest, RelationAtTheWrongArityRefusesByName) {
  RelationHarness h;
  const std::string err = h.errorOf("cell_link(foo, 2, 3).");
  EXPECT_NE(err.find("cell_link/3"), std::string::npos) << err;
  EXPECT_NE(err.find("cell_link/4"), std::string::npos) << err;
  EXPECT_NE(h.errorOf("nosuch_relation(1, 2, 3).").find("existence error"),
            std::string::npos);
}

// The rule for a scan with an unbound cell argument: it visits the cells that
// existed when the solve started and were minted after the engine's own
// bootstrap, each once. Cells the query mints while it runs (terms, compiled
// ops, activation frames) and the bootstrap machinery (dimensions, std
// modules, seeded clauses) are never answers.
TEST(LogicRelationScanTest, ScanSeesOnlyUserCellsExistingAtSolveStart) {
  RelationHarness h;
  auto &arena         = h.core.arena();
  const CellRef alpha = arena.makeCell("alpha");
  const CellRef seven = arena.makeScalarCell(std::int64_t{7});
  const CellRef dim   = h.core.mintDimension("d.test");
  ASSERT_TRUE(arena.link(alpha, dim, DimVector::POS, seven));

  const auto compiled =
      h.compiler.compileQuery("cell_value(C, V), T = f(C, V, g(C)).");
  const std::size_t first = h.compiler.stdlib().bootstrapCellCount();
  const std::size_t last  = arena.cellCount();
  ASSERT_GT(last, first);

  const auto idsOf = [&] {
    std::vector<std::uint64_t> ids;
    for (const auto &sol : h.compiler.solve(compiled, 100000))
      ids.push_back(idOf(sol.formatted.at("C")));
    return ids;
  };
  const auto firstRun = idsOf();
  // The run minted terms and frames above the snapshot; none is visible, and a
  // second run of the same query sees exactly the same cells.
  EXPECT_EQ(arena.cellCount(), last);
  EXPECT_EQ(idsOf(), firstRun);

  std::set<std::uint64_t> distinct(firstRun.begin(), firstRun.end());
  EXPECT_EQ(distinct.size(), firstRun.size()) << "a cell was visited twice";
  EXPECT_EQ(firstRun.size(), last - std::max<std::size_t>(first, 1));
  EXPECT_EQ(*distinct.begin(), ArenaManifold::refOf(static_cast<std::uint32_t>(
                                   std::max<std::size_t>(first, 1))));
  EXPECT_EQ(*distinct.rbegin(),
            ArenaManifold::refOf(static_cast<std::uint32_t>(last - 1)));
  EXPECT_TRUE(distinct.contains(alpha));
  EXPECT_TRUE(distinct.contains(seven));

  const auto values = h.all("cell_value(C, V).", "V");
  EXPECT_NE(std::find(values.begin(), values.end(), "alpha"), values.end());
  EXPECT_EQ(std::find(values.begin(), values.end(), "d.dims"), values.end())
      << "an engine dimension cell was enumerated";
}

TEST(LogicRelationScanTest, LinkAndSpanScansUseTheSameRange) {
  RelationHarness h;
  auto &arena         = h.core.arena();
  const CellRef alpha = arena.makeCell("alpha");
  const CellRef beta  = arena.makeCell("beta");
  const CellRef dim   = h.core.mintDimension("d.test");
  ASSERT_TRUE(arena.link(alpha, dim, DimVector::POS, beta));

  const auto from = h.all("cell_link(F, 'd.test', 1, T).", "F");
  ASSERT_EQ(from.size(), 1U);
  EXPECT_EQ(from.front(), "#" + std::to_string(alpha));
  // No engine link (a dimension rank, a clause chain) appears for an unbound
  // dimension either: every answer starts at a cell minted after bootstrap.
  const std::uint64_t floor = ArenaManifold::refOf(static_cast<std::uint32_t>(
      std::max<std::size_t>(h.compiler.stdlib().bootstrapCellCount(), 1)));
  for (const auto &id : h.all("cell_link(F, D, R, T).", "F"))
    EXPECT_GE(idOf(id), floor) << id;
  for (const auto &id : h.all("cell_span(C, S, L).", "C"))
    EXPECT_GE(idOf(id), floor) << id;
  for (const auto &id : h.all("bridge_edge(U, D, V).", "U"))
    EXPECT_GE(idOf(id), floor) << id;
}

// Enumerating the settings of a bound store used to rebuild the whole model on
// every answer, quadratic in the settings. One solve builds it once, and the
// next solve builds a fresh one (the store may have changed between them).
TEST(LogicRelationSettingsTest, BoundStoreModelIsBuiltOncePerSolve) {
  RelationHarness h;
  xanadu::Store store;
  store.setSystem(true);
  xanadu::initializeSystemStore(store, xanadu::SystemDocKind::Settings);
  h.compiler.stdlib().setBoundStore(&store);

  const std::size_t before = logic::settingsModelBuilds();
  const auto names         = h.all("setting(K, V).", "K");
  ASSERT_GE(names.size(), 5U);
  EXPECT_EQ(logic::settingsModelBuilds() - before, 1U);

  // The three relations of one solve share the model.
  (void)h.all("setting(K, V), setting_default(K, D), setting_shape(K, S).",
              "K");
  EXPECT_EQ(logic::settingsModelBuilds() - before, 2U);
}

// Module names contain a colon, which the Prolog lexer reads as an operator,
// so `std:math` does not parse as an atom. The supported spelling is the quoted
// atom; the answers print the module unquoted.
TEST(LogicRelationErrorsTest, ModuleNamesAreWrittenAsQuotedAtoms) {
  RelationHarness h;
  EXPECT_EQ(h.all("vortex_module('std:math').", "X").size(), 1U);
  EXPECT_EQ(h.all("vortex_module(M), M = 'std:math'.", "M"),
            std::vector<std::string>{"std:math"});
  EXPECT_TRUE(h.all("\\+ vortex_module('std:math').", "X").empty());
  EXPECT_EQ(h.all("\\+ vortex_module('std:nosuch').", "X").size(), 1U);
  EXPECT_THROW((void)h.all("vortex_module(std:math).", "X"), std::exception);
}

// H4: the relations that took a "module/symbol" path now take the module and
// the symbol as two arguments, so a name holding the old separator is an
// ordinary name. Two exports whose joined spellings are identical ("a/b/c")
// are still two different symbols.
TEST(LogicRelationNamesTest, SlashAndCommaInNamesAreNotSeparators) {
  RelationHarness h;
  const auto clamp = test_support::exportedEntry(h.core, "std:math", "clamp");
  const auto max   = test_support::exportedEntry(h.core, "std:math", "max");
  const auto div   = test_support::exportedEntry(h.core, "std:math", "div");
  ASSERT_TRUE(clamp && max && div);
  // An op hangs off one symbol only, so what each answers is read before the
  // exports move them.
  const auto count = [&](const std::string &goal, const std::string &var) {
    return h.all(goal, var).size();
  };
  const auto clampParams =
      count("vortex_param('std:math', clamp, W, S, T).", "W");
  const auto maxParams = count("vortex_param('std:math', max, W, S, T).", "W");
  const auto maxSteps =
      count("vortex_instruction('std:math', max, S, L).", "L");
  ASSERT_GT(clampParams, 0U);
  ASSERT_GT(maxParams, 0U);
  // Each export is installed as its own module through the public
  // installer, which gives it the records the relations read; the entry an
  // export shares with std:math is reached through a reference cell (§6.3).
  const auto install = [&](const std::string &path, const std::string &name,
                           const CellRef entry) {
    const auto id = zigzag::vortex::abi::ModuleId::fromHex(
        xanadu::sha256Hex("test:" + path));
    ASSERT_TRUE(id);
    auto installer = zigzag::vortex::abi::ModuleInstaller::create(
        h.compiler.stdlib(), path, "1", *id);
    ASSERT_TRUE(installer);
    ASSERT_TRUE(installer->addExport(name, entry));
    ASSERT_TRUE(installer->install());
  };
  install("a", "b/c", *clamp);
  install("a/b", "c", *max);
  install("m,1", "f,[2,3]/g", *div);

  EXPECT_EQ(h.all("vortex_instruction(a, 'b/c', S, L).", "L"),
            (std::vector<std::string>{"#CLAMP_MAX", "#CLAMP_MIN"}));
  // Each export answers as the operation it names: "a"+"b/c" is clamp and
  // "a/b"+"c" is max, though both spell "a/b/c" when joined.
  EXPECT_EQ(count("vortex_param(a, 'b/c', W, S, T).", "W"), clampParams);
  EXPECT_EQ(count("vortex_param('a/b', c, W, S, T).", "W"), maxParams);
  EXPECT_EQ(count("vortex_instruction('a/b', c, S, L).", "L"), maxSteps);

  EXPECT_EQ(h.all("vortex_function('m,1', S).", "S"),
            (std::vector<std::string>{"f,[2,3]/g"}));
  EXPECT_EQ(h.all("vortex_function(M, 'f,[2,3]/g').", "M"),
            (std::vector<std::string>{"m,1"}));
  EXPECT_EQ(
      h.all("vortex_contract('m,1', 'f,[2,3]/g', K, L), cell_value(K, N).",
            "N"),
      (std::vector<std::string>{"precondition"}));
  // Neither half of either spelling names anything by itself.
  EXPECT_TRUE(h.all("vortex_function(m, S).", "S").empty());
  EXPECT_TRUE(h.all("vortex_instruction(a, b, S, L).", "S").empty());
  EXPECT_TRUE(h.all("vortex_instruction('a/b/c', _, S, L).", "S").empty());
}

TEST(LogicRelationNamesTest, TheJoinedPathRelationsAreGone) {
  RelationHarness h;
  for (const std::string goal : {"vortex_function(m, f, 'm/f').",
                                 "vortex_instruction('std:math/clamp', S, L).",
                                 "vortex_contract('std:math/div', T, L).",
                                 "vortex_param('std:math/max', W, S, T)."}) {
    const std::string err = h.errorOf(goal);
    EXPECT_NE(err.find("is not a relation"), std::string::npos)
        << goal << ": " << err;
  }
}

// H4: a direction is the sign DimVector already is and a span is a start and a
// length, both read and answered as numbers.
TEST(LogicRelationValuesTest, DirectionIsASignAndSpanIsTwoNumbers) {
  RelationHarness h;
  auto &arena         = h.core.arena();
  const CellRef alpha = arena.makeCell("alpha");
  const CellRef beta  = arena.makeCell("beta");
  const CellRef dim   = h.core.mintDimension("d.test");
  ASSERT_TRUE(arena.link(alpha, dim, DimVector::POS, beta));

  EXPECT_EQ(h.all("cell_link(F, 'd.test', D, T).", "D"),
            (std::vector<std::string>{"1", "-1"}));
  // The answer is arithmetic, not a word.
  EXPECT_EQ(h.all("cell_link(F, 'd.test', D, T), X is D * 10.", "X"),
            (std::vector<std::string>{"10", "-10"}));
  EXPECT_EQ(h.all("cell_link(F, 'd.test', -1, T).", "F"),
            (std::vector<std::string>{"#" + std::to_string(beta)}));
  EXPECT_EQ(h.all("cell_link(F, 'd.test', 1, T).", "F"),
            (std::vector<std::string>{"#" + std::to_string(alpha)}));
  // The old spelling is refused by name, as is any other number.
  EXPECT_NE(h.errorOf("cell_link(F, 'd.test', pos, T).").find("cell_link/4"),
            std::string::npos);
  EXPECT_NE(h.errorOf("cell_link(F, 'd.test', 3, T).").find("cell_link/4"),
            std::string::npos);

  const CellRef spanned = arena.makeCell(xanadu::PrimediaSpan{
      .scroll = 1,
      .start  = 42,
      .length = 10,
  });
  EXPECT_EQ(h.all("cell_span(C, 42, L), E is 42 + L.", "E"),
            (std::vector<std::string>{"52"}));
  EXPECT_EQ(h.all("cell_span(C, 42, 10).", "C"),
            (std::vector<std::string>{"#" + std::to_string(spanned)}));
  EXPECT_TRUE(h.all("cell_span(C, 42, 11).", "C").empty());
  EXPECT_TRUE(h.all("cell_span(C, 43, L).", "C").empty());
  EXPECT_EQ(h.all("cell_span(C, S, 10), S = 42.", "S").size(), 1U);
}

// H4b: a dimension is the cell, never its text. Two dimensions on the d.dims
// rank may carry the same name; a reference tells them apart, and a name
// written in a query's source resolves to a cell as the query is lowered.
TEST(LogicRelationDimensionsTest, EqualNamesAreToldApartByCell) {
  RelationHarness h;
  auto &arena          = h.core.arena();
  auto &stdlib         = h.compiler.stdlib();
  const CellRef first  = h.core.mintDimension("d.dup");
  const CellRef second = arena.makeCell("d.dup");
  ASSERT_TRUE(
      arena.link(rankTail(arena, h.core.dims().dims, h.core.dims().dims),
                 h.core.dims().dims, DimVector::POS, second));
  const CellRef a = arena.makeCell("a");
  const CellRef b = arena.makeCell("b");
  const CellRef c = arena.makeCell("c");
  const CellRef d = arena.makeCell("d");
  ASSERT_TRUE(arena.link(a, first, DimVector::POS, b));
  ASSERT_TRUE(arena.link(c, second, DimVector::POS, d));

  const auto from = [&](const CellRef dim) {
    const CellRef var = stdlib.makeVar("F");
    const CellRef dir = arena.makeScalarCell(std::int64_t{1});
    const CellRef to  = stdlib.makeVar("T");
    const auto sols   = stdlib.solveQuery(stdlib.makeTerm(
        "cell_link", {var, arena.makeReference(dim).value(), dir, to}));
    std::vector<std::string> out;
    for (const auto &sol : sols) out.push_back(sol.formatted.at("F"));
    return out;
  };
  EXPECT_EQ(from(first), (std::vector<std::string>{"#" + std::to_string(a)}));
  EXPECT_EQ(from(second), (std::vector<std::string>{"#" + std::to_string(c)}));
  // The name in source is the first dimension that carries it.
  EXPECT_EQ(h.all("cell_link(F, 'd.dup', 1, T).", "F"),
            (std::vector<std::string>{"#" + std::to_string(a)}));
  // The dimension answer is the dimension cell itself, so the two links that
  // share a name still answer two different cells.
  const auto dims =
      h.all("cell_link(F, D, 1, T), cell_value(D, N), N = 'd.dup'.", "D");
  EXPECT_EQ(dims, (std::vector<std::string>{"#" + std::to_string(first),
                                            "#" + std::to_string(second)}));
}

TEST(LogicRelationDimensionsTest, ANonDimensionArgumentIsRefused) {
  RelationHarness h;
  auto &arena        = h.core.arena();
  auto &stdlib       = h.compiler.stdlib();
  const CellRef ab   = arena.makeCell("d.plain"); // a cell, but not a dimension
  const CellRef dir  = arena.makeScalarCell(std::int64_t{1});
  const auto refused = [&](const CellRef dim) {
    try {
      (void)stdlib.solveQuery(stdlib.makeTerm(
          "cell_link", {stdlib.makeVar("F"), dim, dir, stdlib.makeVar("T")}));
    } catch (const std::exception &err) {
      return std::string(err.what());
    }
    return std::string{};
  };
  for (const CellRef bad : {
           arena.makeReference(ab).value(),
           arena.makeScalarCell(std::int64_t{7}),
       }) {
    const std::string err = refused(bad);
    EXPECT_NE(err.find("type error"), std::string::npos) << err;
    EXPECT_NE(err.find("dimension cell"), std::string::npos) << err;
  }
  // A name bound at run time is text, not a dimension: only source is parsed.
  const std::string late = h.errorOf("N = 'd.role', cell_link(F, N, 1, T).");
  EXPECT_NE(late.find("dimension cell"), std::string::npos) << late;
  // A dimension that does not exist is refused by name as the query lowers.
  const std::string unknown = h.errorOf("cell_link(F, 'd.nosuch', 1, T).");
  EXPECT_NE(unknown.find("unknown dimension 'd.nosuch'"), std::string::npos)
      << unknown;
  // A name that is a cell but sits off the rank is no dimension either.
  const std::string off = h.errorOf("cell_link(F, 'd.plain', 1, T).");
  EXPECT_NE(off.find("unknown dimension"), std::string::npos) << off;
}

// FB: bridge_edge takes its dimension as a cell, as cell_link does.
TEST(LogicRelationDimensionsTest, BridgeEdgeToldApartDimensionsWithOneName) {
  RelationHarness h;
  auto &arena          = h.core.arena();
  auto &stdlib         = h.compiler.stdlib();
  const CellRef first  = h.core.mintDimension("d.dup");
  const CellRef second = arena.makeCell("d.dup");
  ASSERT_TRUE(
      arena.link(rankTail(arena, h.core.dims().dims, h.core.dims().dims),
                 h.core.dims().dims, DimVector::POS, second));
  const CellRef a = arena.makeCell("a");
  const CellRef b = arena.makeCell("b");
  const CellRef c = arena.makeCell("c");
  const CellRef d = arena.makeCell("d");
  ASSERT_TRUE(arena.link(a, first, DimVector::POS, b));
  ASSERT_TRUE(arena.link(c, second, DimVector::POS, d));

  const auto from = [&](const CellRef dim) {
    const auto sols = stdlib.solveQuery(stdlib.makeTerm(
        "bridge_edge", {stdlib.makeVar("U"), arena.makeReference(dim).value(),
                        stdlib.makeVar("V")}));
    std::vector<std::string> out;
    for (const auto &sol : sols) out.push_back(sol.formatted.at("U"));
    return out;
  };
  EXPECT_EQ(from(first), (std::vector<std::string>{"#" + std::to_string(a)}));
  EXPECT_EQ(from(second), (std::vector<std::string>{"#" + std::to_string(c)}));
  // The answer's dimension is the dimension cell, not its name.
  EXPECT_EQ(h.all("bridge_edge(U, D, V), cell_value(D, N), N = 'd.dup'.", "D"),
            (std::vector<std::string>{"#" + std::to_string(first),
                                      "#" + std::to_string(second)}));
}

TEST(LogicRelationDimensionsTest, BridgeEdgeRefusesNonDimensionArguments) {
  RelationHarness h;
  auto &arena       = h.core.arena();
  auto &stdlib      = h.compiler.stdlib();
  const CellRef ab  = arena.makeCell("d.plain");
  const auto refuse = [&](const CellRef dim) {
    try {
      (void)stdlib.solveQuery(stdlib.makeTerm(
          "bridge_edge", {stdlib.makeVar("U"), dim, stdlib.makeVar("V")}));
    } catch (const std::exception &err) {
      return std::string(err.what());
    }
    return std::string{};
  };
  for (const CellRef bad : {arena.makeReference(ab).value(),
                            arena.makeScalarCell(std::int64_t{7})}) {
    const std::string err = refuse(bad);
    EXPECT_NE(err.find("dimension cell"), std::string::npos) << err;
  }
  // A plain text cell in this argument is a source name, so lowering refuses
  // it before the relation runs; a runtime text value is the `late` case below.
  const std::string source = refuse(ab);
  EXPECT_NE(source.find("unknown dimension 'd.plain'"), std::string::npos)
      << source;
  const std::string unknown = h.errorOf("bridge_edge(U, 'd.nosuch', V).");
  EXPECT_NE(unknown.find("unknown dimension 'd.nosuch'"), std::string::npos)
      << unknown;
  const std::string late = h.errorOf("N = 'd.role', bridge_edge(U, N, V).");
  EXPECT_NE(late.find("dimension cell"), std::string::npos) << late;
}

// FB: a role is one canonical cell, minted at genesis, so it is the same cell
// in every query.
TEST(LogicRelationRolesTest, ARoleIsTheSameCellAcrossSolves) {
  RelationHarness h;
  auto &arena       = h.core.arena();
  const auto first  = h.all("vortex_contract('std:math', div, K, L).", "K");
  const auto second = h.all("vortex_param('std:math', max, K, S, T).", "K");
  const auto third  = h.all("vortex_contract('std:math', div, K, L).", "K");
  ASSERT_FALSE(first.empty());
  ASSERT_FALSE(second.empty());
  EXPECT_EQ(first, third);
  EXPECT_EQ(first.front(),
            "#" + std::to_string(h.core.roleCell(SystemRole::Precondition)));
  EXPECT_EQ(second.front(),
            "#" + std::to_string(h.core.roleCell(SystemRole::Input)));
  EXPECT_NE(first.front(), second.front());
  // Canonical means the cells were minted at genesis and survive every solve:
  // a per-solve cell can only look stable when an arena release reuses its id.
  const auto bootstrap = h.compiler.stdlib().bootstrapCellCount();
  for (const SystemRole role : kSystemRoles) {
    const CellRef cell = h.core.roleCell(role);
    ASSERT_TRUE(arena.contains(cell));
    const auto dense = arena.denseOf(cell);
    ASSERT_TRUE(dense.has_value());
    EXPECT_LT(*dense, bootstrap) << roleName(role);
  }
}

// H4b: a contract kind and a parameter side are d.role cells.
TEST(LogicRelationRolesTest, RoleAnswersAreCells) {
  RelationHarness h;
  const auto kinds = h.all("vortex_contract('std:math', div, K, L).", "K");
  ASSERT_FALSE(kinds.empty());
  idOf(kinds.front());
  // The answer is a cell, readable and sitting on the d.role rank.
  EXPECT_EQ(
      h.all("vortex_contract('std:math', div, K, L), cell_value(K, N).", "N"),
      (std::vector<std::string>{"precondition"}));
  EXPECT_EQ(
      h.all("vortex_contract('std:math', abs, K, L), cell_value(K, N).", "N"),
      (std::vector<std::string>{"postcondition"}));
  EXPECT_EQ(h.all("vortex_contract('std:math', div, K, L), "
                  "vortex_contract('std:math', div, K, M).",
                  "M"),
            h.all("vortex_contract('std:math', div, K, L).", "L"));
  // The same role is the same cell across relations and goals; a source atom
  // is that cell, so it selects by identity.
  EXPECT_EQ(h.all("vortex_contract('std:math', div, precondition, L).", "L"),
            h.all("vortex_contract('std:math', div, K, L).", "L"));
  EXPECT_TRUE(h.all("vortex_contract('std:math', div, postcondition, L).", "L")
                  .empty());
  const auto sides = h.all("vortex_param('std:math', max, W, S, T).", "W");
  ASSERT_EQ(sides.size(), 3U);
  EXPECT_EQ(sides[0], sides[1]);
  EXPECT_NE(sides[0], sides[2]);
  EXPECT_EQ(h.all("vortex_param('std:math', max, output, S, T).", "S"),
            (std::vector<std::string>{"0"}));
}

TEST(LogicRelationRolesTest, ATextCellThatSpellsARoleIsNotThatRole) {
  RelationHarness h;
  auto &arena             = h.core.arena();
  auto &stdlib            = h.compiler.stdlib();
  const CellRef lookalike = arena.makeCell("precondition");
  const CellRef goal      = stdlib.makeTerm(
      "vortex_contract",
      {arena.makeCell("std:math"), arena.makeCell("div"),
            arena.makeReference(lookalike).value(), stdlib.makeVar("L")});
  try {
    (void)stdlib.solveQuery(goal);
    FAIL() << "a cell with a role's text was taken for the role";
  } catch (const std::exception &err) {
    EXPECT_NE(std::string(err.what()).find("role cell"), std::string::npos)
        << err.what();
  }
  // A role of the other relation is not this relation's role, and an unknown
  // word is refused where the query is lowered.
  EXPECT_NE(h.errorOf("vortex_contract('std:math', div, input, L).")
                .find("unknown role 'input'"),
            std::string::npos);
  EXPECT_NE(h.errorOf("vortex_param('std:math', max, bogus, S, T).")
                .find("unknown role 'bogus'"),
            std::string::npos);
}

} // namespace
