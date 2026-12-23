/**
 * @file vql_contract_cells_test.cpp
 * @brief A type contract is a cell tree: it reads back as the type it was
 *        made from, matches as that type does, and text that spells one is not
 *        one.
 */
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "common/xanadu/multi_store.hpp"
#include "common/xanadu/vortex/shape_cells.hpp"
#include "common/xanadu/vql/contracts.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/budget_exhausted.hpp"
#include "contract_cells_test_support.hpp"

namespace {

using namespace xanadu::vql;
using namespace zigzag::vortex;
using zigzag::CellRef;
using zigzag::DimVector;

/// A canonical rendering of a type's structure, so two types are compared by
/// what they are and not by how they were spelled.
std::string show(const TypeExpr &type);

std::string show(const ValueExpr &value) {
  if (const auto *literal = std::get_if<ScalarLiteral>(&value.kind))
    return std::visit(
        [](const auto &scalar) -> std::string {
          using S = std::decay_t<decltype(scalar)>;
          if constexpr (std::is_same_v<S, std::string>)
            return "str:" + scalar;
          else if constexpr (std::is_same_v<S, bool>)
            return scalar ? "bool:true" : "bool:false";
          else if constexpr (std::is_same_v<S, std::int64_t>)
            return "int:" + std::to_string(scalar);
          else
            return "real:" + std::to_string(scalar);
        },
        literal->value);
  return "alias:" + std::get<std::string>(value.kind);
}

std::string show(const DestructurePattern &pattern) {
  std::string out = "{";
  for (const auto &f : pattern.fields) {
    out += f.isContext ? "ctx" : "dim";
    out += "(" + f.dimName + "," + std::to_string(zigzag::toSign(f.direction)) +
           "," + (f.isBidir ? "b" : "-") + ",$" + f.varName + ",";
    out += f.type ? show(*f.type) : "_";
    out += ",";
    out += f.defaultValue ? show(*f.defaultValue) : "_";
    out += ");";
  }
  return out + "}";
}

std::string show(const TypeExpr &type) {
  std::string out;
  for (const auto &m : type.unionType.members) {
    out += std::visit(
        [](const auto &kind) -> std::string {
          using T = std::decay_t<decltype(kind)>;
          if constexpr (std::is_same_v<T, BasicType>)
            return "basic#" + std::to_string(static_cast<int>(kind.kind)) +
                   "/" + kind.name;
          else if constexpr (std::is_same_v<T, GenericType>) {
            std::string g = "generic:" + kind.name + "<";
            for (const auto &a : kind.args) g += show(*a) + ",";
            return g + ">";
          } else if constexpr (std::is_same_v<T, ShapeType>)
            return "shape" + show(kind.pattern);
          else
            return "(" + show(*kind) + ")";
        },
        m.kind);
    if (m.refinement) out += "refine" + show(m.refinement->pattern);
    if (m.isOptional) out += "?";
    out += "|";
  }
  return out;
}

struct Harness {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
};

/// One contract per kind of type the grammar has.
const std::vector<std::string_view> kinds{
    "Cell",
    "Dim",
    "Store",
    "Slice",
    "Version",
    "Int",
    "Float",
    "String",
    "Bool",
    "Any",
    "Int?",
    "Int | String | Bool",
    "Stream<(Cell? | Dim)?> | Stream<Int | Float>",
    "(Cell | Dim)",
    "{ +d.title: String }",
    "Cell { +d.title: $title: String := \"line\\nquote\\\"\\\\\" }",
    "Cell { ~-d.link: $target: Stream<Int?> := $fallback, .: $self }",
    "Cell { .: Int }",
    "Cell { +d.a: Int := 7, +d.b: Float := 1.5, +d.c: Bool := true, "
    "+d.d: String := $name, +d.e: Int := -3 }",
    "Stream<Cell { +d.title: $title: String }>",
};

TEST(VQLContractCellsTest, EveryKindOfTypeReadsBackAsItself) {
  for (const auto syntax : kinds) {
    Harness h;
    const auto source = contract_test::typeOf(syntax);
    const auto root   = xanadu::vql::mintContractCells(h.core, source);
    const auto read   = xanadu::vql::readContractCells(h.core, root);
    EXPECT_EQ(show(read), show(source)) << syntax;
    EXPECT_EQ(contractDefaultVariables(read), contractDefaultVariables(source))
        << syntax;
  }
}

TEST(VQLContractCellsTest, TheTreeMatchesAsTheTypeDoes) {
  struct Probe {
    std::string_view syntax;
    bool titled;
    bool expected;
  };
  for (const auto &probe :
       {Probe{"Cell { +d.title: $t: String }", true, true},
        Probe{"Cell { +d.title: $t: String }", false, false},
        Probe{"Cell { +d.title: Int }", true, false},
        Probe{"Cell | Int", true, true},
        Probe{"Cell { +d.missing: $v: Int := 7 }", false, true}}) {
    Harness h;
    xanadu::MultiStoreCoordinator coordinator(h.core);
    const auto title   = coordinator.resolveDimension("d.title");
    const CellRef cell = h.arena.makeCell("subject");
    if (probe.titled)
      zigzag::expectWritten(
          h.arena.link(cell, title, DimVector::POS, h.arena.makeCell("hi")));
    const auto source = contract_test::typeOf(probe.syntax);
    const auto read   = xanadu::vql::readContractCells(
        h.core, xanadu::vql::mintContractCells(h.core, source));
    const auto defaults = [&](const ValueExpr &, std::optional<CellRef>) {
      return std::vector<CellRef>{h.arena.makeScalarCell(std::int64_t{7})};
    };
    const CellRef subjects[]{cell};
    ContractMatcher direct(h.core, coordinator);
    ContractMatcher viaCells(h.core, coordinator);
    ContractBindings a;
    ContractBindings b;
    const bool want = direct.match(source, subjects, &a, defaults);
    const bool got  = viaCells.match(read, subjects, &b, defaults);
    EXPECT_EQ(got, want) << probe.syntax;
    EXPECT_EQ(want, probe.expected) << probe.syntax;
    EXPECT_EQ(a.size(), b.size()) << probe.syntax;
  }
}

TEST(VQLContractCellsTest, DefaultAliasesHaveDeterministicUniqueOrdering) {
  const auto source = contract_test::typeOf(
      "Cell { +d.first: $first: Int := $z, +d.second: $second: Int := $a, "
      "+d.third: $third: Int := $z }");
  EXPECT_EQ(contractDefaultVariables(source),
            (std::vector<std::string>{"a", "z"}));
}

TEST(VQLContractCellsTest, UnencodableTypesAreRefusedWhenMade) {
  Harness h;
  EXPECT_THROW((void)mintContractCells(
                   h.core, contract_test::typeOf(
                               "{ +d.default: $v := ##/+d.next/-d.prev }")),
               ContractDescriptorError);
  EXPECT_THROW(
      (void)mintContractCells(
          h.core, contract_test::typeOf("{ +d.value: Int := computed(1) }")),
      ContractDescriptorError);
  EXPECT_THROW((void)mintContractCells(h.core, TypeExpr{}),
               ContractDescriptorError);
}

TEST(VQLContractCellsTest, TextThatSpellsAContractIsNotOne) {
  Harness h;
  // The dimensions exist, as in any session that compiled a contract, so the
  // refusal is about the cell and not about missing names.
  (void)mintContractCells(h.core, contract_test::typeOf("Int"));
  for (const std::string_view spelled :
       {"Cell", "Int", "VQL_CONTRACT/4\nInt", "Cell { +d.title: String }"}) {
    const CellRef text = h.arena.makeCell(std::string{spelled});
    EXPECT_THROW((void)readContractCells(h.core, text), ContractDescriptorError)
        << spelled;
  }
  // The retired form is named, so an old program is told from garbage.
  try {
    (void)readContractCells(h.core, h.arena.makeCell("VQL_CONTRACT/4\nInt"));
    FAIL() << "the retired text form must be refused";
  } catch (const ContractDescriptorError &error) {
    EXPECT_NE(std::string(error.what()).find("VQL_CONTRACT/4"),
              std::string::npos);
  }
}

TEST(VQLContractCellsTest, ACellWithTheShapeButNoMarkerIsNotAContract) {
  Harness h;
  const auto root = mintContractCells(h.core, contract_test::typeOf("Int"));
  // A copy of the members on an unmarked cell: structure alone is not a claim.
  const CellRef bare = h.arena.makeCell();
  const auto member  = *h.core.findDimension(contractMemberDimension);
  zigzag::expectWritten(h.arena.link(
      bare, member, false, *h.arena.linked(root, member, DimVector::POS)));
  EXPECT_THROW((void)readContractCells(h.core, bare), ContractDescriptorError);
}

TEST(VQLContractCellsTest, DepthAndSizeAreBoundedWhileReading) {
  Harness h;
  const auto root = mintContractCells(
      h.core, contract_test::typeOf("Stream<Stream<Stream<Int>>>"));
  // A stop at a row names the row as data (card L3).
  const auto stopKey = [&](const ContractLimits limits) {
    try {
      (void)readContractCells(h.core, root, limits);
    } catch (const zigzag::BudgetExhausted &stop) {
      return std::string{stop.limitKey().value_or("")};
    }
    return std::string{};
  };
  EXPECT_EQ(stopKey({.maxNesting = 1}), "vql.contract.max_nesting");
  EXPECT_EQ(stopKey({.maxNodes = 3}), "vql.contract.max_nodes");
  EXPECT_NO_THROW((void)readContractCells(h.core, root));
}

TEST(VQLContractCellsTest, ALoopOfTypesEndsAtTheNodeBound) {
  Harness h;
  const auto root = mintContractCells(h.core, contract_test::typeOf("(Int)"));
  // Point the nested type back at its own root: a hand-written cycle.
  const auto member = *h.arena.linked(
      root, *h.core.findDimension(contractMemberDimension), DimVector::POS);
  zigzag::expectWritten(h.arena.link(
      member, *h.core.findDimension(shapeNestedDimension), false, root));
  EXPECT_THROW((void)readContractCells(h.core, root), zigzag::BudgetExhausted);
}

TEST(VQLContractCellsTest, VortexIncludesNoVqlParser) {
  // The VM reads the tree; it does not parse VQL to learn a contract. Every
  // file under vortex/ is scanned, so a parser or lexer include returning to
  // the contract path is a red test. mesh_evaluator bounds VQL source through
  // vql::checkSourceSyntax, so it needs no lexer include either.
  namespace fs = std::filesystem;
  const fs::path root =
      fs::path(__FILE__).parent_path().parent_path().parent_path() /
      "apps/common/xanadu/vortex";
  ASSERT_TRUE(fs::exists(root)) << root;
  for (const auto &entry : fs::directory_iterator(root)) {
    if (entry.path().extension() != ".cpp" &&
        entry.path().extension() != ".hpp")
      continue;
    const auto name = entry.path().filename().string();
    std::ifstream in(entry.path());
    const std::string text((std::istreambuf_iterator<char>(in)), {});
    EXPECT_EQ(text.find("vql/parser.hpp"), std::string::npos) << name;
    EXPECT_EQ(text.find("vql/lexer.hpp"), std::string::npos) << name;
    EXPECT_EQ(text.find("vql/contract_codec.hpp"), std::string::npos) << name;
  }
  for (const auto *contractFile : {"vortex_contracts.cpp", "vortex_vm.cpp"}) {
    std::ifstream in(root / contractFile);
    const std::string text((std::istreambuf_iterator<char>(in)), {});
    EXPECT_EQ(text.find("vql/parser"), std::string::npos) << contractFile;
  }
}

} // namespace
