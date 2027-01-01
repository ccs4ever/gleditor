/**
 * @file language_fuzz_test.cpp
 * @brief Runs a few programs of the VQL, Vicon, Vprolog, VLACE and VPL
 *        fuzzers, and those that showed the faults found so far.
 *        `make language-fuzz` builds the tool that runs more.
 */
#include <gtest/gtest.h>

#include <cstdint>
#include <format>
#include <ostream>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include "../fuzz/languages/frame.hpp"

namespace {

using namespace xanadu::fuzz;

/// A fault and the language it is in.
struct Case {
  const Language *language;
  const FoundFault *fault;
};
/// What GoogleTest names a case by, not its bytes.
void PrintTo(const Case &each, std::ostream *out) {
  *out << each.language->name << ": " << each.fault->name;
}

std::vector<Case> cases() {
  std::vector<Case> out;
  for (const auto *language : languages())
    for (const auto &fault : language->found)
      out.push_back({.language = language, .fault = &fault});
  return out;
}

class LanguageFoundFault : public testing::TestWithParam<Case> {};

// An open fault is held to being wrong, so that whoever mends it learns that
// its entry in found.cpp is to say so.
TEST_P(LanguageFoundFault, IsAsItsEntrySays) {
  const auto &[language, fault] = GetParam();
  const Route *route            = &language->routes.front();
  for (const auto &each : language->routes)
    if (each.name == fault->route) route = &each;
  const auto ran = runAlone(*route, fault->source);
  const bool right =
      ran.how == fault->right.how &&
      (ran.how != Ran::How::Answered || ran.text == fault->right.text);
  EXPECT_EQ(right, !fault->open)
      << (right ? "It is mended: say `open = false` in found.cpp, and take it "
                  "off the language's lists of what is known.\n"
                : "It is back.\n")
      << fault->what << '\n'
      << fault->source << "it " << howName(ran.how) << ": " << ran.text;
}

INSTANTIATE_TEST_SUITE_P(Each, LanguageFoundFault, testing::ValuesIn(cases()));

class LanguageProgram : public testing::TestWithParam<
                            std::tuple<const Language *, std::uint64_t>> {};

TEST_P(LanguageProgram, DoesWhatTheDesignSaysOrIsRefused) {
  const auto &[language, seed] = GetParam();
  std::set<std::string, std::less<>> aside;
  for (const auto each : language->aside) aside.emplace(each);
  knownFaults().clear();
  for (const auto each : language->copied) knownFaults().emplace(each);
  Choices choices{seed, aside};
  const auto program = language->generate(choices);
  bool answered      = false;
  for (const auto &route : language->routes) {
    const auto report = tryProgram(*language, route, program);
    if (!report) continue;
    answered = true;
    EXPECT_FALSE(faulty(report->verdict))
        << route.name << " is " << verdictName(report->verdict) << ": "
        << report->detail << '\n'
        << language->sourceOf(program);
  }
  knownFaults().clear();
  if (!answered) GTEST_SKIP() << "the model has no answer";
}

INSTANTIATE_TEST_SUITE_P(Seeds, LanguageProgram,
                         testing::Combine(testing::ValuesIn(languages().begin(),
                                                            languages().end()),
                                          testing::Range<std::uint64_t>(1, 13)),
                         [](const auto &seed) {
                           return std::format("{}{}",
                                              std::get<0>(seed.param)->name,
                                              std::get<1>(seed.param));
                         });

} // namespace
