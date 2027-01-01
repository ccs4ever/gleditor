// The bootstrap subset (vagent/subset.hpp): the compiler written in VAgent uses
// nothing outside it, and the C++ compiler refuses what is outside by name.
#include "common/xanadu/vagent/subset.hpp"

#include <gtest/gtest.h>

#include <format>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vagent/frontend.hpp"

namespace {

using namespace xanadu::vagent;

std::vector<std::string> refusals(const std::string_view source) {
  FrontendLimits limits;
  limits.subset       = true;
  const auto compiled = compileArtifacts(source, limits);
  std::vector<std::string> out;
  if (!compiled)
    for (const auto &one : compiled.error())
      out.push_back(formatDiagnostic(one));
  return out;
}

class VagentSubsetSourceTest : public testing::TestWithParam<const char *> {};

TEST_P(VagentSubsetSourceTest, TheCompilerIsWrittenInTheSubset) {
  std::ifstream file{
      std::format("apps/common/xanadu/vagent/stdlib/{}.vagent", GetParam())};
  const std::string source{std::istreambuf_iterator<char>{file}, {}};
  ASSERT_FALSE(source.empty());
  EXPECT_EQ(refusals(source), std::vector<std::string>{});
}

INSTANTIATE_TEST_SUITE_P(Stdlib, VagentSubsetSourceTest,
                         testing::Values("lexer", "exprparse", "expand",
                                         "checker", "expr_emitter",
                                         "program", "steps"));

TEST(VagentSubsetTest, TakesAllOfTheSubset) {
  EXPECT_EQ(refusals(R"(module m
import std:goal (tab, upto, any, many)
import std:zigzag as zz
import std:opcode as vx
agent A {
  def f(n: Int, s: Str, c: Cell, x: Float): (Int, Str) {
    let (a, _) := (n - 1, s)
    let low: Int := -a
    if not (n < low & n != 3) then (n, s ++ "\n") else {
      zz.set_text(c, s)
      vx.input(c, vx.cell(vx.float_of("1")))
      match s with {
        "a" => f(n + 1, s, c, x)
        _ => (0, s ? (tab(upto(" ")) | tab(many("a"))))
      }
    }
  }
  def g(n: Int) { match n with { 1 => "one"
    _ => fail } }
  def h(): () { () }
}
)"),
            std::vector<std::string>{});
}

// Each with its place, and all that a source has at once.
TEST(VagentSubsetTest, RefusesTheRestByNameAndPlace) {
  const std::pair<std::string_view, std::string_view> cases[] = {
      {"import std:meta\nagent A { }", "1:1: import of 'std:meta'"},
      {"import lib:geo (area)\nagent A { }", "1:1: import of 'lib:geo'"},
      {"import std:goal (tab, move)\nagent A { }",
       "1:1: import of 'move' from 'std:goal'"},
      {"event Tick\nagent A { }", "1:1: 'event' declaration"},
      {"agent A { }\nagent B { }", "2:1: a second agent, 'B'"},
      {"agent A {\n  var n: Int := 1\n}", "2:3: 'field' declaration"},
      {"agent A {\n  effect def f(): () { () }\n}", "2:3: the modifier of 'f'"},
      {"agent A {\n  def f(n: Int): Int requires n > 0 { n }\n}",
       "2:3: the contract of 'f'"},
      {"agent A {\n  def f(n: [Int]): Int { 1 }\n}", "2:3: the type [Int]"},
      {"agent A {\n  def f(): Float { 1.5 }\n}",
       "2:20: 'lit.float' expression"},
      {"agent A {\n  def f(): Int { 0x10 }\n}", "2:18: the Int literal 0x10"},
      {"agent A {\n  def f(n: Int): Int { n * 2 }\n}",
       "2:24: the operator '*'"},
      {"agent A {\n  def f(): Int { let n := [1, 2]\n n[0] }\n}",
       "2:27: 'list' expression"},
      {"agent A {\n  def f(): Str { to_upper(\"a\") }\n}",
       "2:18: a call of 'to_upper'"},
      {"import std:zigzag as zz\nagent A {\n  def f(c: Cell): Cell { "
       "zz.delete_cell(c) }\n}",
       "3:26: a call of 'zz.delete_cell'"},
      {"agent A {\n  def f(s: Str): Str { match s with { ?t => t } }\n}",
       "the pattern of a 'match' arm, 'variable'"},
      {"agent A {\n  def f(n: Int): Int { match n with { 1 where n > 0 => 1\n "
       "_ "
       "=> 2 } }\n}",
       "the guard of a 'match' arm"},
      {"agent A {\n  def f(): Int { let n := 1\n while n < 3 do { n := n + 1 "
       "}\n n }\n}",
       "'while' expression"},
  };
  for (const auto &[source, why] : cases) {
    const auto found = refusals(source);
    ASSERT_FALSE(found.empty()) << source;
    const auto &first = found.front();
    // The place, and then the words after the ones that every refusal has.
    std::string plain = first;
    constexpr std::string_view common =
        "Unsupported: outside the bootstrap subset: ";
    const auto at = plain.find(common);
    ASSERT_NE(at, std::string::npos) << first;
    plain.erase(at, common.size());
    EXPECT_NE(plain.find(why), std::string::npos) << source << "\n" << first;
  }
  EXPECT_EQ(refusals("event E\nagent A {\n  var n: Int := 1\n}").size(), 2U);
}

} // namespace
