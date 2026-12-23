// Card L8: the evidence adapters' bounds are settings rows. Each family has a
// test that an edit bites and names its row, that hostile input over a bound is
// refused without being echoed, and that a job keeps the bounds it was made
// with (design/projects/limits-as-settings.md, section 7.8).

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <sqlite3.h>

#include <chrono>
#include <filesystem>
#include <memory>
#include <ranges>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>

#include "../support/scratch_dir.hpp"
#include "common/xanadu/evidence/capture.hpp"
#include "common/xanadu/evidence/effect_adapter.hpp"
#include "common/xanadu/evidence/evidence_case.hpp"
#include "common/xanadu/evidence/evidence_limits.hpp"
#include "common/xanadu/evidence/fediverse_transport.hpp"
#include "common/xanadu/evidence/irc_transport.hpp"
#include "common/xanadu/evidence/mail_transport.hpp"
#include "common/xanadu/evidence/query_composition.hpp"
#include "common/xanadu/evidence/window_composition.hpp"
#include "common/xanadu/evidence/workflow.hpp"
#include "common/xanadu/limits.hpp"
#include "common/xanadu/user_permascroll.hpp"

namespace xanadu::evidence {
namespace {

using testing::HasSubstr;
using testing::Not;
using testing::StartsWith;

constexpr std::string_view kHostile = "hostile-secret-7f3a";

std::vector<const LimitEntry *> evidenceRows() {
  std::vector<const LimitEntry *> rows;
  for (const auto &entry : limitRegistry()) {
    if (entry.key.starts_with("evidence.")) rows.push_back(&entry);
  }
  return rows;
}

TEST(EvidenceLimitsTest, EveryRowIsFiniteReadsOnJobStartAndNamesItsUnit) {
  const auto rows = evidenceRows();
  EXPECT_EQ(rows.size(), 82U);
  for (const auto *row : rows) {
    // Zero or a missing row never means unlimited: the floor is positive, the
    // ceiling is finite and holds the default.
    EXPECT_GE(row->min, 1) << row->key;
    EXPECT_GE(row->max, row->fallback) << row->key;
    EXPECT_GE(row->fallback, row->min) << row->key;
    EXPECT_LT(row->max, std::numeric_limits<std::int64_t>::max()) << row->key;
    EXPECT_THAT(row->notes, StartsWith("Role: ")) << row->key;
    EXPECT_THAT(row->notes, HasSubstr("(unit: ")) << row->key;
    EXPECT_THAT(row->notes, HasSubstr("jobs started after it")) << row->key;
  }
}

TEST(EvidenceLimitsTest, EveryRowsGetAndSetReachTheLiveStruct) {
  for (const auto *row : evidenceRows()) {
    EngineLimits limits;
    EXPECT_EQ(row->get(limits), row->fallback) << row->key;
    row->set(limits, row->max);
    EXPECT_EQ(row->get(limits), row->max) << row->key;
    limits.applyEvidence();
    EXPECT_NE(evidenceLimits(), EvidenceLimits{}) << row->key;
    EngineLimits{}.applyEvidence();
  }
  EXPECT_EQ(evidenceLimits(), EvidenceLimits{});
}

TEST(EvidenceLimitsTest, AnEngineLimitsEditReachesTheProcessCopy) {
  EngineLimits limits;
  limits.evidence.capture.maxRows = 3;
  limits.applyEvidence();
  EXPECT_EQ(evidenceLimits().capture.maxRows, 3U);
  EngineLimits{}.applyEvidence();
  EXPECT_EQ(evidenceLimits().capture.maxRows, CaptureLimits{}.maxRows);
}

// -- capture ---------------------------------------------------------------

TEST(EvidenceLimitsTest, ACaptureStopsAtTheEditedRowAndNamesIt) {
  const auto directory =
      test_support::scratchRoot() /
      ("evidence-limits-" + UserPermascroll::generateUniqueDeviceId());
  std::filesystem::create_directories(directory);
  const auto database = (directory / "db.sqlite").string();
  sqlite3 *db         = nullptr;
  ASSERT_EQ(sqlite3_open(database.c_str(), &db), SQLITE_OK);
  ASSERT_EQ(sqlite3_exec(db,
                         "CREATE TABLE t(i INTEGER);"
                         "INSERT INTO t VALUES(1);INSERT INTO t VALUES(2);",
                         nullptr, nullptr, nullptr),
            SQLITE_OK);
  sqlite3_close(db);

  EvidenceLimits edited;
  edited.capture.maxRows = 1;
  const ScopedEvidenceLimits scope(edited);
  Source source{.name    = "bounded",
                .kind    = SourceKind::SQLite,
                .locator = database,
                .query   = "SELECT i FROM t ORDER BY i",
                .limits  = evidenceLimits().capture};
  CaptureJob job;
  ASSERT_TRUE(job.start(source));
  std::optional<CaptureResult> result;
  for (int i = 0; i < 2000 && !result; ++i) {
    result = job.poll();
    if (!result) std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  ASSERT_TRUE(result);
  EXPECT_EQ(result->state, CaptureState::Partial);
  EXPECT_EQ(result->rows.size(), 1U);
  EXPECT_EQ(result->limit, evidence_key::capture_maxRows);
  std::filesystem::remove_all(directory);
}

TEST(EvidenceLimitsTest, ASourceOverTheRowCeilingIsRefusedWithoutItsText) {
  Source source{.name    = std::string(kHostile),
                .kind    = SourceKind::SQLite,
                .locator = "/nonexistent/" + std::string(kHostile),
                .query   = "SELECT 1"};
  source.limits.maxRows = CaptureLimits{}.maxRows * 1000;
  const auto problem    = sourceProblem(source);
  ASSERT_TRUE(problem);
  EXPECT_THAT(*problem, HasSubstr(std::string(evidence_key::capture_maxRows)));
  EXPECT_THAT(*problem, Not(HasSubstr(std::string(kHostile))));
}

// -- effects ---------------------------------------------------------------

TEST(EvidenceLimitsTest, AnEffectOverTheRowCeilingIsRefusedWithoutItsText) {
  EffectRequest request;
  request.kind             = EffectKind::DelayedFake;
  request.target           = std::string(kHostile);
  request.limits.maxFields = 1U << 30;
  const auto problem       = effectProblem(request);
  ASSERT_TRUE(problem);
  EXPECT_THAT(*problem, HasSubstr(std::string(evidence_key::effect_maxFields)));
  EXPECT_THAT(*problem, Not(HasSubstr(std::string(kHostile))));
}

// -- IRC -------------------------------------------------------------------

TEST(EvidenceLimitsTest, AnIrcConnectionOverTheCeilingNamesTheRowOnly) {
  IrcConnectionConfig config = ircConfigInForce();
  config.host                = std::string(kHostile) + ".example";
  config.port                = 6697;
  config.maxLineBytes        = IrcLimits{}.maxLineBytes * 100;
  const auto problem         = ircConnectionProblem(config);
  ASSERT_TRUE(problem);
  EXPECT_THAT(*problem, HasSubstr(std::string(evidence_key::irc_maxLineBytes)));
  EXPECT_THAT(*problem, Not(HasSubstr(std::string(kHostile))));
}

TEST(EvidenceLimitsTest, AnIrcConfigTakesTheRowsInForceWhenItIsMade) {
  EvidenceLimits edited;
  edited.irc.maxEvents = 17;
  IrcConnectionConfig before;
  {
    const ScopedEvidenceLimits scope(edited);
    before = ircConfigInForce();
    EXPECT_EQ(before.maxEvents, 17U);
  }
  // The edit is gone, and the config made under it keeps its number.
  EXPECT_EQ(before.maxEvents, 17U);
  EXPECT_EQ(ircConfigInForce().maxEvents, IrcLimits{}.maxEvents);
}

// -- mail ------------------------------------------------------------------

TEST(EvidenceLimitsTest, AnImapRequestOverTheCeilingNamesTheRowOnly) {
  ImapReadProfile profile{.serverUrl = "imaps://mail.example/",
                          .serverAuthority =
                              *imapServerAuthority("imaps://mail.example/"),
                          .accountScope = std::string(kHostile),
                          .mailbox      = "INBOX"};
  auto request        = imapRequestInForce();
  request.maxMessages = ImapLimits{}.maxMessages * 1000;
  const auto problem  = imapReadProblem(profile, request);
  ASSERT_TRUE(problem);
  EXPECT_THAT(*problem, HasSubstr(std::string(evidence_key::imap_maxMessages)));
  EXPECT_THAT(*problem, Not(HasSubstr(std::string(kHostile))));
}

TEST(EvidenceLimitsTest, AnImapRequestIsMadeFromTheRowsInForce) {
  EvidenceLimits edited;
  edited.imap.maxMessages = 7;
  ImapReadRequest made;
  {
    const ScopedEvidenceLimits scope(edited);
    made = imapRequestInForce();
  }
  EXPECT_EQ(made.maxMessages, 7U);
  EXPECT_EQ(imapRequestInForce().maxMessages, ImapLimits{}.maxMessages);
}

TEST(EvidenceLimitsTest, AnSmtpTimeoutOverTheCeilingNamesTheRowOnly) {
  SmtpSubmissionProfile profile{
      .serverUrl       = "smtps://mail.example/",
      .serverAuthority = *smtpServerAuthority("smtps://mail.example/"),
      .accountScope    = std::string(kHostile)};
  profile.timeoutMilliseconds = SmtpLimits{}.timeoutMs * 1000;
  SerializedMailDraft draft{.messageId          = "<a@example>",
                            .envelopeFrom       = "a@example.org",
                            .envelopeRecipients = {"b@example.org"},
                            .bytes              = "Subject: x\r\n\r\nbody\r\n"};
  const auto problem = smtpSubmissionProblem(profile, draft);
  ASSERT_TRUE(problem);
  EXPECT_THAT(*problem, HasSubstr(std::string(evidence_key::smtp_timeoutMs)));
  EXPECT_THAT(*problem, Not(HasSubstr(std::string(kHostile))));
}

// -- fediverse -------------------------------------------------------------

TEST(EvidenceLimitsTest, AFediverseReadTakesTheRowsInForceAndRefusesOverMax) {
  EvidenceLimits edited;
  edited.fediverse.maxPages = 3;
  {
    const ScopedEvidenceLimits scope(edited);
    EXPECT_EQ(fediverseLimitsInForce().maxPages, 3U);
  }
  EXPECT_EQ(fediverseLimitsInForce().maxPages, FediverseWireLimits{}.maxPages);

  FediverseReadRequest request{.instanceOrigin  = "https://x.example",
                               .accountId       = std::string(kHostile),
                               .accountActorUri = "https://x.example/a"};
  request.limits.maxPages = FediverseWireLimits{}.maxPages * 1000;
  const auto problem      = fediverseReadProblem(request, {});
  ASSERT_TRUE(problem);
  EXPECT_THAT(*problem,
              HasSubstr(std::string(evidence_key::fediverse_maxPages)));
  EXPECT_THAT(*problem, Not(HasSubstr(std::string(kHostile))));
}

// -- workflow, query and window -------------------------------------------

class EvidenceLimitsCaseTest : public ::testing::Test {
protected:
  std::filesystem::path directory =
      test_support::scratchRoot() /
      ("evidence-limits-case-" + UserPermascroll::generateUniqueDeviceId());
  std::shared_ptr<UserPermascroll> scroll = std::make_shared<UserPermascroll>();
  EvidenceCase evidence{scroll};
  void SetUp() override {
    std::filesystem::create_directories(directory);
    evidence.create(directory / "case", "limits");
  }
  void TearDown() override {
    if (evidence.isOpen()) evidence.close();
    std::filesystem::remove_all(directory);
  }
  static WorkflowDefinitionInput twoSteps() {
    return {.name  = "two",
            .steps = {{.key = "a", .label = "A"}, {.key = "b", .label = "B"}},
            .dependencies = {{.prerequisite = "a", .step = "b"}}};
  }
};

TEST_F(EvidenceLimitsCaseTest, AJournalKeepsTheBoundsItWasMadeWith) {
  WorkflowJournal madeBefore(evidence);
  EvidenceLimits edited;
  edited.workflow.maxSteps = 1;
  const ScopedEvidenceLimits scope(edited);
  // Made before the edit: the edit does not reach it.
  EXPECT_NO_THROW(static_cast<void>(madeBefore.define(twoSteps())));
  // Made after: it holds the edited bound and names the row.
  WorkflowJournal madeAfter(evidence);
  try {
    static_cast<void>(madeAfter.define(twoSteps()));
    FAIL() << "the edited bound did not bite";
  } catch (const EvidenceLimitExceeded &error) {
    EXPECT_EQ(error.key(), evidence_key::workflow_maxSteps);
  }
}

TEST_F(EvidenceLimitsCaseTest, AJournalOverTheRowCeilingIsRefusedByKey) {
  WorkflowLimits limits;
  limits.maxSteps = WorkflowLimits{}.maxSteps * 1000;
  try {
    WorkflowJournal journal(evidence, limits);
    FAIL() << "the ceiling did not bite";
  } catch (const EvidenceLimitRefused &error) {
    EXPECT_EQ(error.key(), evidence_key::workflow_maxSteps);
  }
}

TEST(EvidenceLimitsTest, QueryAndWindowRequestsTakeTheRowsWhenMade) {
  EvidenceLimits edited;
  edited.query.maxScanRecords       = 11;
  edited.window.maxInputOccurrences = 13;
  SqliteObservationJoinRequest join;
  SqliteObservationWindowRequest window;
  {
    const ScopedEvidenceLimits scope(edited);
    applyQueryLimitsInForce(join);
    applyWindowLimitsInForce(window);
  }
  EXPECT_EQ(join.maxScanRecords, 11U);
  EXPECT_EQ(window.maxInputOccurrences, 13U);
  SqliteObservationJoinRequest later;
  applyQueryLimitsInForce(later);
  EXPECT_EQ(later.maxScanRecords, QueryCompositionLimits{}.maxScanRecords);
  EXPECT_EQ(limitKeyOf(QueryCompositionErrorCode::ScanLimitExceeded),
            evidence_key::query_maxScanRecords);
  EXPECT_EQ(limitKeyOf(WindowCompositionErrorCode::ScanLimitExceeded),
            evidence_key::window_maxScanRecords);
}

} // namespace
} // namespace xanadu::evidence
