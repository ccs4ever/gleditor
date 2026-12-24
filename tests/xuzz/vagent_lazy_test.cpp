/**
 * @file vagent_lazy_test.cpp
 * @brief Where a VAgent program may write `lazy`, `force` and `Lazy<T>`. What
 *        they do when they run is in polyglot_module_test.cpp.
 */
#include <gtest/gtest.h>

#include <string>
#include <string_view>

#include "common/xanadu/vagent/frontend.hpp"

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

TEST(VagentLazyTest, TheTwoWordsNameNoDeclaration) {
  EXPECT_NE(complaint("  def lazy(i: Int): Int { i }"), "");
  EXPECT_NE(complaint("  def force(i: Int): Int { i }"), "");
}

} // namespace
