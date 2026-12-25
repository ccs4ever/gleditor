/**
 * @file vagent_language_fuzz_test.cpp
 * @brief Runs a few of the VAgent fuzzer's programs, and holds its list of
 *        known faults to what is still wrong. `make vagent-fuzz` runs more.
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
static void PrintTo(const KnownFault &fault, std::ostream *out) {
  *out << fault.name;
}
} // namespace xanadu::vagent::fuzz

namespace {

using namespace xanadu::vagent::fuzz;

class VagentLanguageKnownFault : public testing::TestWithParam<KnownFault> {};

TEST_P(VagentLanguageKnownFault, IsStillThere) {
  const auto &fault = GetParam();
  const auto ran    = run(fault.source, fault.sends);
  if (!ran) {
    // To refuse the program is to mend it: it is not wrong in silence.
    ASSERT_TRUE(ran.error().refused) << ran.error().detail;
    FAIL() << "The compiler refuses this now: " << ran.error().detail
           << "\nTake it from vagent_language_known.cpp.";
  }
  EXPECT_FALSE(std::ranges::all_of(fault.right,
                                   [&](const auto &field) {
                                     const auto found =
                                         ran->outcome.fields.find(field.first);
                                     return found !=
                                                ran->outcome.fields.end() &&
                                            found->second == field.second;
                                   }))
      << "This does what the design says now: " << fault.what
      << "\nTake it from vagent_language_known.cpp, and what it is about from "
         "kFaulty in vagent_language.cpp.";
}

INSTANTIATE_TEST_SUITE_P(Each, VagentLanguageKnownFault,
                         testing::ValuesIn(knownFaults()),
                         [](const auto &fault) {
                           return std::string{fault.param.name};
                         });

class VagentLanguageProgram : public testing::TestWithParam<std::uint64_t> {};

TEST_P(VagentLanguageProgram, DoesWhatTheDesignSaysOrIsRefused) {
  Choices choices{GetParam()};
  const auto program = generate(choices, Faults::New);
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
  const auto unused = unusedWords(R"(event Go
agent A {
  var n: Int := 0
  def store(value: Int) requires value >= 5 { n := value }
  on Go { store(3) }
})");
  ASSERT_TRUE(unused) << unused.error();
  EXPECT_TRUE(std::ranges::any_of(*unused, [](const Unused &word) {
    return word.word == "5" && word.under == "requires";
  }));
  // What it does read is not reported.
  EXPECT_FALSE(std::ranges::any_of(
      *unused, [](const Unused &word) { return word.line == 5; }));
}

} // namespace
