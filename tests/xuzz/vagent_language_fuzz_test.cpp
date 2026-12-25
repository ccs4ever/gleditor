/**
 * @file vagent_language_fuzz_test.cpp
 * @brief Runs a few of the VAgent fuzzer's programs, and those that showed the
 *        faults found so far. `make vagent-fuzz` runs more.
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <ostream>
#include <string>
#include <variant>

#include "../fuzz/vagent_language.hpp"

namespace xanadu::vagent::fuzz {
/// What GoogleTest names a fault by, not its bytes.
static void PrintTo(const FoundFault &fault, std::ostream *out) {
  *out << fault.name;
}
} // namespace xanadu::vagent::fuzz

namespace {

using namespace xanadu::vagent::fuzz;

class VagentLanguageFoundFault : public testing::TestWithParam<FoundFault> {};

TEST_P(VagentLanguageFoundFault, IsMended) {
  const auto &fault = GetParam();
  const auto ran    = run(fault.source, fault.sends);
  ASSERT_TRUE(ran) << ran.error().detail;
  for (const auto &[name, value] : fault.right) {
    const auto found = ran->outcome.fields.find(name);
    ASSERT_NE(found, ran->outcome.fields.end()) << name;
    EXPECT_EQ(found->second, value) << fault.what << ": " << name;
  }
}

INSTANTIATE_TEST_SUITE_P(Each, VagentLanguageFoundFault,
                         testing::ValuesIn(foundFaults()),
                         [](const auto &fault) {
                           return std::string{fault.param.name};
                         });

class VagentLanguageProgram : public testing::TestWithParam<std::uint64_t> {};

TEST_P(VagentLanguageProgram, DoesWhatTheDesignSaysOrIsRefused) {
  Choices choices{GetParam()};
  const auto program = generate(choices);
  const auto report  = tryProgram(program);
  if (!report) GTEST_SKIP() << "the model has no answer";
  EXPECT_TRUE(report->verdict == Verdict::Right ||
              report->verdict == Verdict::Refused)
      << verdictName(report->verdict) << ": " << report->detail << '\n'
      << sourceOf(program);
}

INSTANTIATE_TEST_SUITE_P(Seeds, VagentLanguageProgram,
                         testing::Range<std::uint64_t>(1, 17));

TEST(VagentLanguageWords, ReportsAWordThatTheCompilerDoesNotRead) {
  // The type of a predicate's argument is the checker's alone.
  const auto unused = unusedWords(R"(event Go
predicate at(x: Int)
agent A {
  var n: Int := 0
  on Go { n := 3 }
})");
  ASSERT_TRUE(unused) << unused.error();
  EXPECT_TRUE(std::ranges::any_of(*unused, [](const Unused &word) {
    return word.word == "Int" && word.under == "predicate";
  }));
  // What it does read is not reported.
  EXPECT_FALSE(std::ranges::any_of(
      *unused, [](const Unused &word) { return word.line == 5; }));
}

} // namespace
