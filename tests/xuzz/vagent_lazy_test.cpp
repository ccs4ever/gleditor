/**
 * @file vagent_lazy_test.cpp
 * @brief Where a VAgent program may write `lazy`, `force` and `Lazy<T>`. What
 *        they do when they run is in polyglot_module_test.cpp.
 */
#include <gtest/gtest.h>

#include <string>
#include <string_view>

#include "common/xanadu/vagent/frontend.hpp"
#include "common/xanadu/vagent/parser.hpp"

namespace {

/// The first thing the compiler says of an agent with @p members, or nothing.
std::string complaint(const std::string_view members) {
  const std::string source = "event Boot\nrecord Pair { a: Int, b: Int }\n"
                             "agent A {\n  var n: Int := 0\n" +
                             std::string{members} + "\n  on Boot { }\n}\n";
  const auto made = xanadu::vagent::compileArtifacts(source);
  return made ? std::string{} : made.error().front().detail;
}

void expectRefused(const std::string_view members,
                   const std::string_view because) {
  const auto said = complaint(members);
  EXPECT_NE(said.find(because), std::string::npos)
      << members << "\nsaid: " << said;
}

TEST(VagentLazyTest, ALazyValueIsALocalOrAParameter) {
  EXPECT_EQ(complaint("  def f(i: Int): Int { let x := lazy i + 1\n x }"), "");
  EXPECT_EQ(complaint("  def g(x: Lazy<Int>): Int { x }\n"
                      "  def f(i: Int): Int { g(lazy i) + g(i) }"),
            "");
  EXPECT_EQ(complaint("  def f(i: Int): Int { let x: Lazy<Int> := i\n x }"),
            "");
  constexpr std::string_view kPlace = "lives only in a local or a parameter";
  expectRefused("  var x: Lazy<Int> := 1", kPlace);
  expectRefused("  def f(i: Int): Lazy<Int> { lazy i }", kPlace);
  expectRefused("  def f(x: List<Lazy<Int>>): Int { 1 }", kPlace);
  expectRefused("  def f(x: Lazy<Int, Int>): Int { 1 }",
                "wrong number of type arguments");
}

TEST(VagentLazyTest, ReadingOneGivesItsType) {
  expectRefused("  def f(i: Int): Str { let x := lazy i + 1\n x }", "Int");
  expectRefused("  def f(i: Int): Int { let x := lazy \"a\"\n x + 1 }",
                "arithmetic requires numeric operands");
  // What is stored is the value.
  EXPECT_EQ(complaint("  def f(i: Int) { let x := lazy i + 1\n n := x }"), "");
}

TEST(VagentLazyTest, ALazyExpressionIsPure) {
  constexpr std::string_view kPure = "takes a pure expression";
  expectRefused("  def set(i: Int): Int { n := i\n i }\n"
                "  def f(i: Int): Int { let x := lazy set(i)\n x }",
                kPure);
}

TEST(VagentLazyTest, AnyOperandMayFollowTheTwoWords) {
  for (const std::string_view word : {"lazy", "force"})
    for (const std::string_view operand :
         {"i", "1", "1.5", "1s", "\"a\"", "(i)", "{ i }", "[1, 2]", "-i",
          "!true", "*i", "true", "none", "self", "not true",
          "if true then 1 else 2"}) {
      const auto parsed =
          xanadu::vagent::Parser(
              "agent A { def f(i: Int): Int { let x := " + std::string{word} +
              " " + std::string{operand} + "\n i } }")
              .parseProgram();
      EXPECT_TRUE(parsed) << word << " " << operand;
    }
}

TEST(VagentLazyTest, TheTwoWordsNameNoDeclaration) {
  EXPECT_NE(complaint("  def lazy(i: Int): Int { i }"), "");
  EXPECT_NE(complaint("  def force(i: Int): Int { i }"), "");
}

} // namespace
