/**
 * @file host_requests_test.cpp
 * @brief HostRequest: a program asks its host for a service by name, and the
 *        host answers at once, later or not at all.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vortex/result_text.hpp"
#include "common/xanadu/vortex/worker_context.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace {

using testing::ElementsAre;
using testing::HasSubstr;
using zigzag::CellRef;
using namespace zigzag::vortex;

/// Programs of requests written by hand.
struct Asks {
  WorkerContext w;
  CellRef last{zigzag::noCell};

  CellRef text(const std::string_view words) { return w.arena.makeCell(words); }
  CellRef op(const OpcodeKind kind, const std::initializer_list<CellRef> inputs,
             const std::optional<CellRef> output = {}) {
    const CellRef made = w.vm.mintOpcode(kind, "#TEST");
    for (const CellRef input : inputs) w.core.bindInput(made, input);
    if (output) w.core.bindOutput(made, *output);
    if (last != zigzag::noCell)
      zigzag::expectWritten(
          w.arena.link(last, w.core.dims().spin, zigzag::DimVector::POS, made));
    return last = made;
  }
  /// Offers a service that keeps the text of each request in @p into.
  void record(const std::string &service, std::vector<std::string> &into) {
    std::ignore = w.vm.setHostService(
        service, [&into](const HostRequest &request) -> HostAnswer {
          into.push_back(hostText(request));
          return std::nullopt;
        });
  }
};

TEST(HostRequestTest, AServiceIsGivenTheCellsAndItsAnswerIsTheResult) {
  Asks a;
  std::vector<std::string> said;
  std::ignore = a.w.vm.setHostService(
      "greet", [&](const HostRequest &request) -> HostAnswer {
        said.push_back(std::string{request.service} + ":" + hostText(request));
        return request.core.arena().makeCell("welcome");
      });
  a.record("output", said);
  const CellRef answer = a.w.arena.makeCell();
  const CellRef first =
      a.op(OpcodeKind::HostRequest,
           {a.text("greet"), a.text("Ada"), a.text("!")}, answer);
  a.op(OpcodeKind::HostRequest, {a.text("output"), answer});
  const auto ran = a.w.vm.run(a.w.vm.spawnCursor(first), 10);
  EXPECT_TRUE(ran.success) << ran.errorMessage;
  EXPECT_THAT(said, ElementsAre("greet:Ada!", "welcome"));
}

TEST(HostRequestTest, AServiceNoHostOffersIsNamedAndNothingElseRuns) {
  Asks a;
  std::vector<std::string> said;
  a.record("output", said);
  const CellRef first = a.op(OpcodeKind::HostRequest, {a.text("launch")});
  a.op(OpcodeKind::HostRequest, {a.text("output"), a.text("after")});
  const auto ran = a.w.vm.run(a.w.vm.spawnCursor(first), 10);
  EXPECT_FALSE(ran.success);
  EXPECT_EQ(ran.fault, FaultKind::MissingService);
  EXPECT_FALSE(ran.waiting);
  EXPECT_THAT(ran.errorMessage, HasSubstr("asks its host for launch"));
  EXPECT_TRUE(said.empty());
}

TEST(HostRequestTest, AServicesFailureStopsTheRunWithItsWords) {
  Asks a;
  std::ignore =
      a.w.vm.setHostService("launch", [](const HostRequest &) -> HostAnswer {
        return std::unexpected("not today");
      });
  const CellRef first = a.op(OpcodeKind::HostRequest, {a.text("launch")});
  const auto ran      = a.w.vm.run(a.w.vm.spawnCursor(first), 10);
  EXPECT_EQ(ran.fault, FaultKind::Refused);
  EXPECT_EQ(ran.errorMessage, "not today");
}

TEST(HostRequestTest, AHostCanAnswerLaterAndTheRunGoesOnFromThere) {
  Asks a;
  std::vector<std::string> said;
  a.record("output", said);
  std::ignore = a.w.vm.setHostService(
      "ask", [](const HostRequest &) -> HostAnswer { return AnswerLater{}; });
  const CellRef answer = a.w.arena.makeCell();
  const CellRef first =
      a.op(OpcodeKind::HostRequest, {a.text("output"), a.text("before")});
  a.op(OpcodeKind::HostRequest, {a.text("ask"), a.text("a name")}, answer);
  a.op(OpcodeKind::HostRequest, {a.text("output"), answer});
  const CellRef cursor = a.w.vm.spawnCursor(first);
  const auto stopped   = a.w.vm.run(cursor, 10);
  EXPECT_FALSE(stopped.success);
  EXPECT_TRUE(stopped.waiting);
  const auto asked = a.w.vm.pendingRequest(cursor);
  ASSERT_TRUE(asked);
  EXPECT_EQ(asked->service, "ask");
  ASSERT_EQ(asked->arguments.size(), 1U);
  EXPECT_EQ(a.w.arena.textOf(asked->arguments.front()), "a name");

  // Running it again asks again; an answer lets it go on.
  EXPECT_TRUE(a.w.vm.run(cursor, 10).waiting);
  ASSERT_TRUE(a.w.vm.answerRequest(cursor, a.text("Ada")));
  const auto ran = a.w.vm.run(cursor, 10);
  EXPECT_TRUE(ran.success) << ran.errorMessage;
  EXPECT_THAT(said, ElementsAre("before", "Ada"));
}

TEST(HostRequestTest, AServiceIsReplacedAndTakenAwayByName) {
  Asks a;
  std::vector<std::string> one;
  std::vector<std::string> two;
  a.record("output", one);
  EXPECT_TRUE(a.w.vm.offersHostService("output"));
  const auto before = a.w.vm.setHostService(
      "output", [&two](const HostRequest &request) -> HostAnswer {
        two.push_back(hostText(request));
        return std::nullopt;
      });
  EXPECT_TRUE(before);
  const CellRef say =
      a.op(OpcodeKind::HostRequest, {a.text("output"), a.text("hi")});
  EXPECT_TRUE(a.w.vm.run(a.w.vm.spawnCursor(say), 10).success);
  EXPECT_TRUE(one.empty());
  EXPECT_THAT(two, ElementsAre("hi"));
  std::ignore = a.w.vm.setHostService("output", {});
  EXPECT_FALSE(a.w.vm.offersHostService("output"));
  EXPECT_FALSE(a.w.vm.run(a.w.vm.spawnCursor(say), 10).success);
}

TEST(HostRequestTest, AListOfServicesHoldsWhatIsAskedWhileItRuns) {
  Asks a;
  std::vector<std::string> said;
  a.record("output", said);
  const CellRef say =
      a.op(OpcodeKind::HostRequest, {a.text("output"), a.text("hi")});
  const std::vector<std::string> reading{"host.input"};
  const std::vector<std::string> writing{"host.output"};
  EXPECT_FALSE(a.w.vm.setAllowedHostServices(reading));
  const auto refused = a.w.vm.run(a.w.vm.spawnCursor(say), 10);
  EXPECT_EQ(refused.fault, FaultKind::Refused);
  EXPECT_THAT(refused.errorMessage, HasSubstr("its sandbox does not list"));
  EXPECT_TRUE(a.w.vm.setAllowedHostServices(writing));
  EXPECT_TRUE(a.w.vm.run(a.w.vm.spawnCursor(say), 10).success);
  std::ignore = a.w.vm.setAllowedHostServices(std::nullopt);
  EXPECT_THAT(said, ElementsAre("hi"));
}

TEST(HostRequestTest, AServiceCannotRunTheMachineThatAsksIt) {
  Asks a;
  const CellRef first = a.op(OpcodeKind::HostRequest, {a.text("again")});
  const CellRef other = a.w.vm.spawnCursor(first);
  std::optional<ExecutionResult> inside;
  std::ignore =
      a.w.vm.setHostService("again", [&](const HostRequest &) -> HostAnswer {
        inside = a.w.vm.run(other, 10);
        return std::nullopt;
      });
  EXPECT_TRUE(a.w.vm.run(a.w.vm.spawnCursor(first), 10).success);
  ASSERT_TRUE(inside);
  EXPECT_FALSE(inside->success);
}

TEST(HostRequestTest, TheServiceIsATextOfTheProgram) {
  // A computed name would hide from a sandbox what the program asks for.
  Asks a;
  std::vector<std::string> said;
  a.record("output", said);
  const CellRef name  = a.w.arena.makeCell();
  const CellRef first = a.op(OpcodeKind::Value, {a.text("output")}, name);
  a.op(OpcodeKind::HostRequest, {name, a.text("hi")});
  EXPECT_FALSE(a.w.vm.run(a.w.vm.spawnCursor(first), 10).success);
  EXPECT_TRUE(said.empty());
}

} // namespace
