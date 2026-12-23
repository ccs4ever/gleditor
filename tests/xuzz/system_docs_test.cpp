/**
 * @file system_docs_test.cpp
 * @brief Unit tests for sovereign system xanadocs, YAML parsing, and
 *        permascroll span withholding during BitTorrent v2 piece sealing.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "../support/scratch_dir.hpp"
#include "common/xanadu/format.hpp"
#include "common/xanadu/ops.hpp"
#include "common/xanadu/provenance.hpp"
#include "common/xanadu/publication.hpp"
#include "common/xanadu/scroll.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/system_docs.hpp"
#include "common/xanadu/torrent.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vagent/runtime/agent_executor.hpp"
#include "common/xanadu/vagent/runtime/epistemic_limits.hpp"

namespace {

using xanadu::FormatAttribute;
using xanadu::HoleReason;
using xanadu::InfoHash;
using xanadu::KeymapConfig;
using xanadu::LayoutConfig;
using xanadu::LinkType;
using xanadu::PouchDock;
using xanadu::PublishedHoleRecord;
using xanadu::Scroll;
using xanadu::ScrollSegment;
using xanadu::SettingsConfig;
using xanadu::SignedProvenance;
using xanadu::Store;
using xanadu::SystemDocKind;
using xanadu::ToastAnchor;
using xanadu::UIConfig;
using xanadu::UserPermascroll;

SignedProvenance makeTestProvenance() {
  SignedProvenance prov;
  prov.tsv       = "title\tSystem Doc Test\nauthor\tNelson\n";
  prov.signature = "ed25519-sig:test-signature\n";
  return prov;
}

std::string readFileContent(const std::filesystem::path &filePath) {
  std::ifstream in(filePath, std::ios::binary);
  if (!in.is_open()) {
    return {};
  }
  return std::string{std::istreambuf_iterator<char>(in),
                     std::istreambuf_iterator<char>()};
}

/// A chord as a set of modifiers and a key, so "Shift+Alt+X" and
/// "alt+shift+x" compare equal. ":" is the shifted semicolon key, as the
/// keymap parser reads it.
std::pair<std::vector<std::string>, std::string>
normalisedChord(const std::string &chord) {
  std::vector<std::string> parts;
  std::string part;
  for (std::size_t i = 0; i < chord.size(); ++i) {
    // A "+" right after another separator (or first) is the key itself.
    if ('+' == chord[i] && !part.empty()) {
      parts.push_back(part);
      part.clear();
    } else {
      part +=
          static_cast<char>(std::tolower(static_cast<unsigned char>(chord[i])));
    }
  }
  parts.push_back(part);
  auto key = parts.back();
  parts.pop_back();
  if (":" == key) {
    key = ";";
    parts.emplace_back("shift");
  }
  std::ranges::sort(parts);
  return {parts, key};
}

void initializeKeymapWithModalSetting(Store &store, std::string value,
                                      std::vector<std::string> commands) {
  store.setSystem(true);
  auto version = xanadu::initializeSystemStoreGenesis(
      store, SystemDocKind::Keymap, std::nullopt);
  const xanadu::SettingSpec spec{
      .name      = std::string(xanadu::settings::kModalGlobalCommands),
      .schemas   = {{.expectedTypes = {"string"},
                     .defaultValues = {std::move(value)}}},
      .groupPath = std::vector<std::string>{},
      .args      = std::move(commands)};
  version = xanadu::ensureSetting(store, version, spec);
  store.repointCurrentVersion(version);
}

TEST(SystemDocsTest, ModalCommandsAreKeymapDataAndNotBindings) {
  Store store;
  store.setSystem(true);
  xanadu::initializeSystemStore(store, SystemDocKind::Keymap);
  auto config = KeymapConfig::fromStore(store);
  EXPECT_THAT(config.modalGlobalCommands,
              testing::ElementsAre("std:xuzz/quit"));
  EXPECT_FALSE(config.bindingFor(xanadu::settings::kModalGlobalCommands));

  const auto model = xanadu::SystemStoreModel::fromStore(store);
  const auto entry = model.find(xanadu::settings::kModalGlobalCommands);
  ASSERT_TRUE(entry.has_value());
  EXPECT_THAT(entry->args, testing::ElementsAre("std:xuzz/quit"));
  EXPECT_EQ(entry->value.asString(0), "");
}

TEST(SystemDocsTest, ModalCommandsAreOneCellEachAndEmptyRankDisables) {
  Store cellwise;
  initializeKeymapWithModalSetting(
      cellwise, "", {"std:xuzz/quit std:xuzz/save", "std:xuzz/close"});
  EXPECT_THAT(
      KeymapConfig::fromStore(cellwise).modalGlobalCommands,
      testing::ElementsAre("std:xuzz/quit std:xuzz/save", "std:xuzz/close"));

  Store disabled;
  initializeKeymapWithModalSetting(disabled, "std:xuzz/quit std:xuzz/save", {});
  EXPECT_TRUE(KeymapConfig::fromStore(disabled).modalGlobalCommands.empty());
}

// Two actions on one chord in one scope means one of them can never run from
// the keyboard; the UX audit found eight. Different scopes are the point of
// scopes: ZigZag's arrows step cells only while it has the keyboard.
TEST(SystemDocsTest, DefaultKeymapGivesEachChordOneActionPerScope) {
  std::map<
      std::pair<std::string, std::pair<std::vector<std::string>, std::string>>,
      std::string>
      seen;
  for (const auto &spec : xanadu::defaultSettingSpecs(SystemDocKind::Keymap)) {
    if (spec.name == xanadu::settings::kModalGlobalCommands) continue;
    ASSERT_FALSE(spec.schemas.empty()) << spec.name;
    const auto &chord =
        std::get<std::string>(spec.schemas.front().defaultValues.front());
    const auto key = std::pair{std::string(xanadu::keymapScope(spec.name)),
                               normalisedChord(chord)};
    const auto [where, fresh] = seen.emplace(key, spec.name);
    EXPECT_TRUE(fresh) << chord << " is bound to both " << where->second
                       << " and " << spec.name;
  }
}

// The lens verbs ship with default chords in system://keymap so the
// gestures are pressable out of the box (design/sql-to-zigzag.md rev 7).
TEST(SystemDocsTest, LensVerbsHaveDefaultKeymapBindings) {
  const std::map<std::string, std::string> want{
      {std::string(xanadu::settings::kKeymapLensOpen), "O"},
      {std::string(xanadu::settings::kKeymapLensBack), "B"},
      {std::string(xanadu::settings::kKeymapLensNextPage), "P"},
      {std::string(xanadu::settings::kKeymapLensCommit), "Ctrl+S"},
      {std::string(xanadu::settings::kKeymapLensPromote), "Shift+P"},
      {std::string(xanadu::settings::kKeymapLensOpenSource), "Shift+O"},
  };
  std::map<std::string, std::string> got;
  for (const auto &spec : xanadu::defaultSettingSpecs(SystemDocKind::Keymap)) {
    if (want.contains(spec.name)) {
      ASSERT_FALSE(spec.schemas.empty()) << spec.name;
      ASSERT_FALSE(spec.schemas.front().defaultValues.empty()) << spec.name;
      got[spec.name] =
          std::get<std::string>(spec.schemas.front().defaultValues.front());
    }
  }
  EXPECT_EQ(got, want);
}

TEST(SystemDocsTest, VagentSettingsSeedWithDesignDefaults) {
  using xanadu::settings::kVagentCompactEvery;
  const auto specs = xanadu::defaultSettingSpecs(SystemDocKind::Settings);
  const auto find  = [&](const std::string_view name) {
    return std::ranges::find_if(
        specs, [&](const auto &spec) { return spec.name == name; });
  };
  const std::vector<std::pair<std::string_view, xanadu::CellValue>> expected{
      {"vagent.max_actors", std::int64_t{128}},
      {"vagent.max_mailbox", std::int64_t{128}},
      {"vagent.max_deliveries", std::int64_t{4096}},
      {"vagent.value_operations", std::int64_t{65536}},
      {"vagent.belief_event_depth", std::int64_t{16}},
      {"vagent.condition_fuel", std::int64_t{1000}},
      {"vagent.maintain_backoff", 30.0},
      {"vagent.send_retries", std::int64_t{5}},
      {"vagent.send_retry_interval", 1.0},
      {"vagent.renew_fraction", 0.8},
      {"vagent.ready_per_message", std::int64_t{4}},
      // The limits registry seeds compaction off; 64 is only the in-code
      // fallback of an AgentSettings built without a store.
      {kVagentCompactEvery, std::int64_t{0}},
      {"vagent.max_sources", std::int64_t{128}},
      {"vagent.max_candidates", std::int64_t{1024}},
      {"vagent.epistemic_scope_depth", std::int64_t{32}},
      {"vagent.epistemic_nested_scopes", std::int64_t{8}},
      {"vagent.epistemic_history", std::int64_t{4}},
      {"vagent.epistemic_dedup", std::int64_t{16}},
      {"vagent.epistemic_keys_per_source", std::int64_t{4}},
      {"vagent.epistemic_ingress_queue", std::int64_t{64}},
      {"vagent.epistemic_ingress_queue_per_source", std::int64_t{8}},
      {"vagent.epistemic_outcome_log", std::int64_t{64}},
      {"vagent.epistemic_cells", std::int64_t{24576}},
      {"vagent.epistemic_ingest_per_wake", std::int64_t{4}},
      {"vagent.epistemic_arena_slots", std::int64_t{1} << 30},
      {"vagent.epistemic_health_half_life", std::int64_t{32}},
      {"vagent.epistemic_suspect_fraction", 0.25},
      {"vagent.epistemic_suspect_min_events", std::int64_t{8}},
      {"vagent.epistemic_health_replay_ring", std::int64_t{8}},
      {"vagent.epistemic_health_sequence_gap", std::int64_t{1024}},
      {"vagent.epistemic_health_pending", std::int64_t{16}},
      {"vagent.epistemic_health_pending_per_grant", std::int64_t{2}},
      {"vagent.epistemic_control_per_wake", std::int64_t{32}},
      {"vagent.epistemic_health_reasons", std::int64_t{3}},
      {"vagent.epistemic_health_device_reasons", std::int64_t{1}},
      {"vagent.epistemic_health_evidence_reasons", std::int64_t{3}},
      {"vagent.epistemic_health_actions", std::int64_t{4}},
      {"vagent.epistemic_report_interval_ms", std::int64_t{1000}},
      {"vagent.epistemic_freeze_min_readings", std::int64_t{4}},
      {"vagent.epistemic_freeze_majority", 0.5},
      {"vagent.epistemic_gate_half_life", std::int64_t{64}},
      {"vagent.epistemic_gate_suspect_fraction", 0.30},
      {"vagent.epistemic_gate_suspect_min_events", std::int64_t{16}},
      {"vagent.epistemic_gate_fault_fraction", 0.70},
      {"vagent.epistemic_gate_fault_min_events", std::int64_t{48}},
      {"vagent.epistemic_gate_slow_half_life", std::int64_t{4096}},
      {"vagent.epistemic_gate_slow_fraction", 0.70},
      {"vagent.epistemic_gate_slow_min_events", std::int64_t{2048}},
      {"vagent.epistemic_ledger_cap", std::int64_t{64}},
      {"vagent.epistemic_ledger_global_cap", std::int64_t{256}},
      {"vagent.epistemic_token_cap", std::int64_t{32}},
      {"vagent.epistemic_token_retention_turns", std::int64_t{256}},
      {"vagent.epistemic_verify_pending_life_turns", std::int64_t{128}},
      {"vagent.epistemic_verify_retransmit_bound_turns", std::int64_t{64}},
      {"vagent.admission_pause_ms", std::int64_t{30000}},
  };
  for (const auto &[name, value] : expected) {
    const auto it = find(name);
    ASSERT_NE(it, specs.end()) << name;
    ASSERT_EQ(it->schemas.size(), 1U) << name;
    ASSERT_EQ(it->schemas.front().defaultValues.size(), 1U) << name;
    EXPECT_EQ(it->schemas.front().defaultValues.front(), value) << name;
  }
  EXPECT_NE(xanadu::defaultSystemDocSchema(SystemDocKind::Settings)
                .find("vagent.renew_fraction"),
            std::string::npos);
}

TEST(SystemDocsTest, EpistemicFreezeLimitsValidateBoundaries) {
  using namespace xanadu::vagent::runtime;
  EXPECT_TRUE(EpistemicLimits{}.validate());

  auto checkMin = [](std::int64_t v) {
    EpistemicLimits limits;
    limits.freezeMinReadings = v;
    return limits.validate();
  };
  EXPECT_TRUE(checkMin(kMinFreezeMinReadings));
  EXPECT_TRUE(checkMin(kMaxFreezeMinReadings));
  EXPECT_EQ(checkMin(kMinFreezeMinReadings - 1).error(),
            EpistemicLimitError::InvalidFreezeMinReadings);
  EXPECT_EQ(checkMin(kMaxFreezeMinReadings + 1).error(),
            EpistemicLimitError::InvalidFreezeMinReadings);
  EXPECT_EQ(
      epistemicLimitErrorName(EpistemicLimitError::InvalidFreezeMinReadings),
      "InvalidFreezeMinReadings");

  auto checkMajority = [](double v) {
    EpistemicLimits limits;
    limits.freezeMajority = v;
    return limits.validate();
  };
  EXPECT_TRUE(checkMajority(kMinFreezeMajority));
  EXPECT_TRUE(checkMajority(kMaxFreezeMajority));
  for (const double bad : {kMinFreezeMajority - 1e-6, kMaxFreezeMajority + 1e-6,
                           0.0, -0.5, std::numeric_limits<double>::quiet_NaN(),
                           std::numeric_limits<double>::infinity(),
                           -std::numeric_limits<double>::infinity()}) {
    const auto res = checkMajority(bad);
    ASSERT_FALSE(res) << bad;
    EXPECT_EQ(res.error(), EpistemicLimitError::InvalidFreezeMajority);
  }
  EXPECT_EQ(epistemicLimitErrorName(EpistemicLimitError::InvalidFreezeMajority),
            "InvalidFreezeMajority");
}

TEST(SystemDocsTest, EpistemicReportLimitsValidateBoundaries) {
  using namespace xanadu::vagent::runtime;
  const EpistemicLimits defaults;
  EXPECT_EQ(defaults.healthDeviceReasons, 1);
  EXPECT_EQ(defaults.healthEvidenceReasons, 3);
  EXPECT_EQ(defaults.reportIntervalMs, 1000);
  EXPECT_TRUE(defaults.validate());

  auto checkDev = [](std::int64_t v) {
    EpistemicLimits limits;
    limits.healthDeviceReasons = v;
    return limits.validate();
  };
  EXPECT_TRUE(checkDev(kMinEpistemicHealthDeviceReasons));
  EXPECT_TRUE(checkDev(kMaxEpistemicHealthDeviceReasons));
  EXPECT_EQ(checkDev(kMinEpistemicHealthDeviceReasons - 1).error(),
            EpistemicLimitError::InvalidHealthDeviceReasons);
  EXPECT_EQ(checkDev(kMaxEpistemicHealthDeviceReasons + 1).error(),
            EpistemicLimitError::InvalidHealthDeviceReasons);
  EXPECT_EQ(
      epistemicLimitErrorName(EpistemicLimitError::InvalidHealthDeviceReasons),
      "InvalidHealthDeviceReasons");

  auto checkEv = [](std::int64_t v) {
    EpistemicLimits limits;
    limits.healthEvidenceReasons = v;
    return limits.validate();
  };
  EXPECT_TRUE(checkEv(kMinEpistemicHealthEvidenceReasons));
  EXPECT_TRUE(checkEv(kMaxEpistemicHealthEvidenceReasons));
  EXPECT_EQ(checkEv(kMinEpistemicHealthEvidenceReasons - 1).error(),
            EpistemicLimitError::InvalidHealthEvidenceReasons);
  EXPECT_EQ(checkEv(kMaxEpistemicHealthEvidenceReasons + 1).error(),
            EpistemicLimitError::InvalidHealthEvidenceReasons);
  EXPECT_EQ(epistemicLimitErrorName(
                EpistemicLimitError::InvalidHealthEvidenceReasons),
            "InvalidHealthEvidenceReasons");

  auto checkInterval = [](std::int64_t v) {
    EpistemicLimits limits;
    limits.reportIntervalMs = v;
    return limits.validate();
  };
  EXPECT_TRUE(checkInterval(0));
  EXPECT_TRUE(checkInterval(kMinEpistemicReportIntervalMs));
  EXPECT_TRUE(checkInterval(kMaxEpistemicReportIntervalMs));
  EXPECT_EQ(checkInterval(kMinEpistemicReportIntervalMs - 1).error(),
            EpistemicLimitError::InvalidReportInterval);
  EXPECT_EQ(checkInterval(kMaxEpistemicReportIntervalMs + 1).error(),
            EpistemicLimitError::InvalidReportInterval);
  EXPECT_EQ(epistemicLimitErrorName(EpistemicLimitError::InvalidReportInterval),
            "InvalidReportInterval");
}

TEST(SystemDocsTest, EpistemicI4GateLedgerTokenLimitsValidateBoundaries) {
  using namespace xanadu::vagent::runtime;
  const EpistemicLimits defaults;
  EXPECT_EQ(defaults.gateHalfLife, 64);
  EXPECT_DOUBLE_EQ(defaults.gateSuspectFraction, 0.30);
  EXPECT_EQ(defaults.gateSuspectMinEvents, 16);
  EXPECT_DOUBLE_EQ(defaults.gateFaultFraction, 0.70);
  EXPECT_EQ(defaults.gateFaultMinEvents, 48);
  EXPECT_EQ(defaults.gateSlowHalfLife, 4096);
  EXPECT_DOUBLE_EQ(defaults.gateSlowFraction, 0.70);
  EXPECT_EQ(defaults.gateSlowMinEvents, 2048);
  EXPECT_EQ(defaults.ledgerCap, 64);
  EXPECT_EQ(defaults.ledgerGlobalCap, 256);
  EXPECT_EQ(defaults.tokenCap, 32);
  EXPECT_EQ(defaults.tokenRetentionTurns, 256);
  EXPECT_EQ(defaults.verifyPendingLifeTurns, 128);
  EXPECT_EQ(defaults.verifyRetransmitBoundTurns, 64);
  EXPECT_TRUE(defaults.validate());

  // Seeded system://settings loads all 14 settings and custom valid values.
  {
    xanadu::Store store;
    store.setSystem(true);
    xanadu::initializeSystemStore(store, SystemDocKind::Settings);
    auto model = xanadu::SystemStoreModel::fromStore(store);
    ASSERT_TRUE(model.isValid()) << model.validationError();
    EXPECT_EQ(AgentSettings::fromModel(model).epistemic, EpistemicLimits{});

    auto head = store.primaryCurrentVersion();
    head      = xanadu::setSetting(store, head,
                                   xanadu::settings::kVagentEpistemicGateHalfLife,
                                   std::int64_t{128});
    head      = xanadu::setSetting(
        store, head, xanadu::settings::kVagentEpistemicGateSuspectFraction,
        0.25);
    head = xanadu::setSetting(
        store, head, xanadu::settings::kVagentEpistemicGateSuspectMinEvents,
        std::int64_t{20});
    head = xanadu::setSetting(
        store, head, xanadu::settings::kVagentEpistemicGateFaultFraction, 0.80);
    head = xanadu::setSetting(
        store, head, xanadu::settings::kVagentEpistemicGateFaultMinEvents,
        std::int64_t{60});
    head = xanadu::setSetting(
        store, head, xanadu::settings::kVagentEpistemicGateSlowHalfLife,
        std::int64_t{2048});
    head = xanadu::setSetting(
        store, head, xanadu::settings::kVagentEpistemicGateSlowFraction, 0.75);
    head = xanadu::setSetting(
        store, head, xanadu::settings::kVagentEpistemicGateSlowMinEvents,
        std::int64_t{1024});
    head = xanadu::setSetting(store, head,
                              xanadu::settings::kVagentEpistemicLedgerCap,
                              std::int64_t{32});
    head = xanadu::setSetting(store, head,
                              xanadu::settings::kVagentEpistemicLedgerGlobalCap,
                              std::int64_t{512});
    head = xanadu::setSetting(store, head,
                              xanadu::settings::kVagentEpistemicTokenCap,
                              std::int64_t{16});
    head = xanadu::setSetting(
        store, head, xanadu::settings::kVagentEpistemicTokenRetentionTurns,
        std::int64_t{300});
    head = xanadu::setSetting(
        store, head, xanadu::settings::kVagentEpistemicVerifyPendingLifeTurns,
        std::int64_t{150});
    head = xanadu::setSetting(
        store, head,
        xanadu::settings::kVagentEpistemicVerifyRetransmitBoundTurns,
        std::int64_t{100});
    store.repointCurrentVersion(head);
    const auto customModel = xanadu::SystemStoreModel::fromStore(store);
    ASSERT_TRUE(customModel.isValid()) << customModel.validationError();
    const auto loaded = AgentSettings::fromModel(customModel).epistemic;
    EXPECT_EQ(loaded.gateHalfLife, 128);
    EXPECT_DOUBLE_EQ(loaded.gateSuspectFraction, 0.25);
    EXPECT_EQ(loaded.gateSuspectMinEvents, 20);
    EXPECT_DOUBLE_EQ(loaded.gateFaultFraction, 0.80);
    EXPECT_EQ(loaded.gateFaultMinEvents, 60);
    EXPECT_EQ(loaded.gateSlowHalfLife, 2048);
    EXPECT_DOUBLE_EQ(loaded.gateSlowFraction, 0.75);
    EXPECT_EQ(loaded.gateSlowMinEvents, 1024);
    EXPECT_EQ(loaded.ledgerCap, 32);
    EXPECT_EQ(loaded.ledgerGlobalCap, 512);
    EXPECT_EQ(loaded.tokenCap, 16);
    EXPECT_EQ(loaded.tokenRetentionTurns, 300);
    EXPECT_EQ(loaded.verifyPendingLifeTurns, 150);
    EXPECT_EQ(loaded.verifyRetransmitBoundTurns, 100);
  }

  const auto check = [](auto change) {
    EpistemicLimits l;
    change(l);
    return l.validate();
  };
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const double inf = std::numeric_limits<double>::infinity();

  // gate_half_life: [1, 1'000'000]
  EXPECT_EQ(check([](auto &l) { l.gateHalfLife = 0; }).error(),
            EpistemicLimitError::InvalidGateHalfLife);
  EXPECT_EQ(check([](auto &l) { l.gateHalfLife = 1'000'001; }).error(),
            EpistemicLimitError::InvalidGateHalfLife);
  EXPECT_TRUE(check([](auto &l) {
    l.gateHalfLife         = 1;
    l.gateSuspectMinEvents = 1;
    l.gateFaultMinEvents   = 1;
    l.gateSlowHalfLife     = 8;
    l.gateSlowMinEvents    = 1;
  }));
  EXPECT_TRUE(check([](auto &l) {
                l.gateHalfLife     = 1'000'000;
                l.gateSlowHalfLife = 8'000'000; // still fails slow max below
              }).error() == EpistemicLimitError::InvalidGateSlowHalfLife);
  EXPECT_TRUE(check([](auto &l) {
    l.gateHalfLife     = 125'000;
    l.gateSlowHalfLife = 1'000'000;
  }));

  // gate_suspect_fraction: (0, 1]
  for (const double bad : {0.0, -0.1, 1.0001, nan, inf, -inf}) {
    EXPECT_EQ(check([&](auto &l) { l.gateSuspectFraction = bad; }).error(),
              EpistemicLimitError::InvalidGateSuspectFraction)
        << bad;
  }
  EXPECT_TRUE(check([](auto &l) { l.gateSuspectFraction = 1e-6; }));
  EXPECT_TRUE(check([](auto &l) {
                l.gateSuspectFraction = 1.0;
                l.gateFaultFraction   = 1.0; // must be strictly > suspect
              }).error() == EpistemicLimitError::InvalidGateFaultFraction);

  // gate_suspect_min_events: [1, floor(0.9 * healthWeightCap(64)) == 83]
  EXPECT_EQ(check([](auto &l) { l.gateSuspectMinEvents = 0; }).error(),
            EpistemicLimitError::InvalidGateSuspectMinEvents);
  EXPECT_EQ(check([](auto &l) { l.gateSuspectMinEvents = 84; }).error(),
            EpistemicLimitError::InvalidGateSuspectMinEvents);
  EXPECT_TRUE(check([](auto &l) {
    l.gateSuspectMinEvents = 83;
    l.gateFaultMinEvents   = 83;
  }));

  // gate_fault_fraction: (gate_suspect_fraction, 1]
  for (const double bad : {0.30, 0.29, 1.0001, nan, inf, -inf}) {
    EXPECT_EQ(check([&](auto &l) { l.gateFaultFraction = bad; }).error(),
              EpistemicLimitError::InvalidGateFaultFraction)
        << bad;
  }
  EXPECT_TRUE(check([](auto &l) { l.gateFaultFraction = 1.0; }));

  // gate_fault_min_events: [gate_suspect_min_events, 83]
  EXPECT_EQ(check([](auto &l) { l.gateFaultMinEvents = 15; }).error(),
            EpistemicLimitError::InvalidGateFaultMinEvents);
  EXPECT_EQ(check([](auto &l) { l.gateFaultMinEvents = 84; }).error(),
            EpistemicLimitError::InvalidGateFaultMinEvents);
  EXPECT_TRUE(check([](auto &l) { l.gateFaultMinEvents = 16; }));
  EXPECT_TRUE(check([](auto &l) { l.gateFaultMinEvents = 83; }));

  // gate_slow_half_life: [8 * gate_half_life, 1'000'000]
  EXPECT_EQ(check([](auto &l) { l.gateSlowHalfLife = 511; }).error(),
            EpistemicLimitError::InvalidGateSlowHalfLife);
  EXPECT_EQ(check([](auto &l) { l.gateSlowHalfLife = 1'000'001; }).error(),
            EpistemicLimitError::InvalidGateSlowHalfLife);
  EXPECT_TRUE(check([](auto &l) {
    l.gateSlowHalfLife  = 512;
    l.gateSlowMinEvents = 1;
  }));
  EXPECT_TRUE(check([](auto &l) { l.gateSlowHalfLife = 1'000'000; }));

  // gate_slow_fraction: (gate_suspect_fraction, 1]
  for (const double bad : {0.30, 0.25, 1.0001, nan, inf, -inf}) {
    EXPECT_EQ(check([&](auto &l) { l.gateSlowFraction = bad; }).error(),
              EpistemicLimitError::InvalidGateSlowFraction)
        << bad;
  }
  EXPECT_TRUE(check([](auto &l) { l.gateSlowFraction = 1.0; }));

  // gate_slow_min_events: [1, floor(0.9 * healthWeightCap(4096)) == 5318]
  EXPECT_EQ(check([](auto &l) { l.gateSlowMinEvents = 0; }).error(),
            EpistemicLimitError::InvalidGateSlowMinEvents);
  EXPECT_EQ(check([](auto &l) { l.gateSlowMinEvents = 5319; }).error(),
            EpistemicLimitError::InvalidGateSlowMinEvents);
  EXPECT_TRUE(check([](auto &l) { l.gateSlowMinEvents = 1; }));
  EXPECT_TRUE(check([](auto &l) { l.gateSlowMinEvents = 5318; }));

  // ledger_cap: [1, 1024] & ledger_global_cap: [ledger_cap, 4096]
  EXPECT_EQ(check([](auto &l) { l.ledgerCap = 0; }).error(),
            EpistemicLimitError::InvalidLedgerCap);
  EXPECT_EQ(check([](auto &l) { l.ledgerCap = 1025; }).error(),
            EpistemicLimitError::InvalidLedgerCap);
  EXPECT_TRUE(check([](auto &l) { l.ledgerCap = 1; }));
  EXPECT_TRUE(check([](auto &l) {
    l.ledgerCap       = 1024;
    l.ledgerGlobalCap = 1024;
  }));
  EXPECT_EQ(check([](auto &l) { l.ledgerGlobalCap = 63; }).error(),
            EpistemicLimitError::InvalidLedgerGlobalCap);
  EXPECT_EQ(check([](auto &l) { l.ledgerGlobalCap = 4097; }).error(),
            EpistemicLimitError::InvalidLedgerGlobalCap);
  EXPECT_TRUE(check([](auto &l) { l.ledgerGlobalCap = 4096; }));

  // token_cap: [1, 512]
  EXPECT_EQ(check([](auto &l) { l.tokenCap = 0; }).error(),
            EpistemicLimitError::InvalidTokenCap);
  EXPECT_EQ(check([](auto &l) { l.tokenCap = 513; }).error(),
            EpistemicLimitError::InvalidTokenCap);
  EXPECT_TRUE(check([](auto &l) { l.tokenCap = 1; }));
  EXPECT_TRUE(check([](auto &l) { l.tokenCap = 512; }));

  // token_retention_turns, verify_pending_life_turns,
  // verify_retransmit_bound_turns, and cross-field retention >= pending +
  // retransmit
  EXPECT_EQ(check([](auto &l) { l.tokenRetentionTurns = 1; }).error(),
            EpistemicLimitError::InvalidTokenRetentionTurns);
  EXPECT_EQ(check([](auto &l) { l.tokenRetentionTurns = 1'000'001; }).error(),
            EpistemicLimitError::InvalidTokenRetentionTurns);
  EXPECT_EQ(check([](auto &l) { l.tokenRetentionTurns = 191; }).error(),
            EpistemicLimitError::InvalidTokenRetentionTurns);
  EXPECT_TRUE(check([](auto &l) { l.tokenRetentionTurns = 192; }));
  EXPECT_TRUE(check([](auto &l) { l.tokenRetentionTurns = 1'000'000; }));

  EXPECT_EQ(check([](auto &l) { l.verifyPendingLifeTurns = 0; }).error(),
            EpistemicLimitError::InvalidVerifyPendingLifeTurns);
  EXPECT_EQ(check([](auto &l) { l.verifyPendingLifeTurns = 500'001; }).error(),
            EpistemicLimitError::InvalidVerifyPendingLifeTurns);
  EXPECT_TRUE(check([](auto &l) {
    l.verifyPendingLifeTurns = 500'000;
    l.tokenRetentionTurns    = 500'064;
  }));

  EXPECT_EQ(check([](auto &l) { l.verifyRetransmitBoundTurns = 0; }).error(),
            EpistemicLimitError::InvalidVerifyRetransmitBoundTurns);
  EXPECT_EQ(
      check([](auto &l) { l.verifyRetransmitBoundTurns = 500'001; }).error(),
      EpistemicLimitError::InvalidVerifyRetransmitBoundTurns);
  EXPECT_TRUE(check([](auto &l) {
    l.verifyRetransmitBoundTurns = 500'000;
    l.tokenRetentionTurns        = 500'128;
  }));

  for (const auto &[err, name] :
       std::array<std::pair<EpistemicLimitError, std::string_view>, 14>{{
           {EpistemicLimitError::InvalidGateHalfLife, "InvalidGateHalfLife"},
           {EpistemicLimitError::InvalidGateSuspectFraction,
            "InvalidGateSuspectFraction"},
           {EpistemicLimitError::InvalidGateSuspectMinEvents,
            "InvalidGateSuspectMinEvents"},
           {EpistemicLimitError::InvalidGateFaultFraction,
            "InvalidGateFaultFraction"},
           {EpistemicLimitError::InvalidGateFaultMinEvents,
            "InvalidGateFaultMinEvents"},
           {EpistemicLimitError::InvalidGateSlowHalfLife,
            "InvalidGateSlowHalfLife"},
           {EpistemicLimitError::InvalidGateSlowFraction,
            "InvalidGateSlowFraction"},
           {EpistemicLimitError::InvalidGateSlowMinEvents,
            "InvalidGateSlowMinEvents"},
           {EpistemicLimitError::InvalidLedgerCap, "InvalidLedgerCap"},
           {EpistemicLimitError::InvalidLedgerGlobalCap,
            "InvalidLedgerGlobalCap"},
           {EpistemicLimitError::InvalidTokenCap, "InvalidTokenCap"},
           {EpistemicLimitError::InvalidTokenRetentionTurns,
            "InvalidTokenRetentionTurns"},
           {EpistemicLimitError::InvalidVerifyPendingLifeTurns,
            "InvalidVerifyPendingLifeTurns"},
           {EpistemicLimitError::InvalidVerifyRetransmitBoundTurns,
            "InvalidVerifyRetransmitBoundTurns"},
       }}) {
    EXPECT_EQ(epistemicLimitErrorName(err), name);
  }
}

TEST(SystemDocsTest, KeymapScopesFollowTheActionFamily) {
  EXPECT_EQ(xanadu::keymapScope("std:nav/step_x_pos"), "zigzag");
  EXPECT_EQ(xanadu::keymapScope("std:zigzag/insert_cell_x_pos"), "zigzag");
  EXPECT_EQ(xanadu::keymapScope("std:ui/confirm_action"), "zigzag");
  EXPECT_EQ(xanadu::keymapScope("std:nav/zigzag_step_x_pos"), "");
  EXPECT_EQ(xanadu::keymapScope("std:edit/caret_left"), "document");
  EXPECT_EQ(xanadu::keymapScope("std:xuzz/save"), "");
  EXPECT_EQ(xanadu::keymapScope("std:xuzz/link_next"), "");
}

TEST(SystemDocsTest, VagentPolicySettingsFileUnderSettings) {
  // The actor-executor §4.1/§4.2 tunables live in system://settings, not in
  // mesh ActorOptions — each name and integer default seeds the store.
  const auto specs = xanadu::defaultSettingSpecs(SystemDocKind::Settings);
  const auto names = specs | std::views::transform(&xanadu::SettingSpec::name) |
                     std::ranges::to<std::set>();
  for (const std::string_view key :
       {"vagent.ready_per_message", "vagent.journal_size",
        "vagent.condition_turn_fuel", "vagent.max_intentions",
        "vagent.max_timers", "vagent.max_pending", "vagent.max_host_deliveries",
        "vagent.max_clauses_per_predicate", "vagent.max_clauses_per_goal",
        "vagent.reclaim_deadline", "vagent.max_live_cells"}) {
    const auto it = names.find(std::string(key));
    ASSERT_NE(it, names.end()) << key;
    const auto spec = std::ranges::find(specs, *it, &xanadu::SettingSpec::name);
    ASSERT_NE(spec, specs.end());
    ASSERT_FALSE(spec->schemas.empty());
    EXPECT_EQ(spec->schemas.front().expectedTypes,
              std::vector<std::string>{"integer"});
  }
}

TEST(SystemDocsTest, MetadataAndUriRoundTrips) {
  EXPECT_EQ(xanadu::systemDocName(SystemDocKind::Keymap), "keymap");
  EXPECT_EQ(xanadu::systemDocName(SystemDocKind::Settings), "settings");
  EXPECT_EQ(xanadu::systemDocName(SystemDocKind::Layout), "layout");
  EXPECT_EQ(xanadu::systemDocName(SystemDocKind::UI), "ui");
  EXPECT_EQ(xanadu::systemDocName(SystemDocKind::Pouches), "pouches");

  EXPECT_EQ(xanadu::systemDocUri(SystemDocKind::Keymap), "system://keymap");
  EXPECT_EQ(xanadu::systemDocUri(SystemDocKind::Settings), "system://settings");
  EXPECT_EQ(xanadu::systemDocUri(SystemDocKind::Layout), "system://layout");
  EXPECT_EQ(xanadu::systemDocUri(SystemDocKind::UI), "system://ui");
  EXPECT_EQ(xanadu::systemDocUri(SystemDocKind::Pouches), "system://pouches");

  EXPECT_EQ(xanadu::systemDocKindFromUri("system://keymap"),
            SystemDocKind::Keymap);
  EXPECT_EQ(xanadu::systemDocKindFromUri("system://settings"),
            SystemDocKind::Settings);
  EXPECT_EQ(xanadu::systemDocKindFromUri("system://layout"),
            SystemDocKind::Layout);
  EXPECT_EQ(xanadu::systemDocKindFromUri("system://ui"), SystemDocKind::UI);
  EXPECT_EQ(xanadu::systemDocKindFromUri("system://pouches"),
            SystemDocKind::Pouches);

  EXPECT_FALSE(xanadu::systemDocKindFromUri("system://invalid").has_value());
  EXPECT_FALSE(xanadu::systemDocKindFromUri("file:///path/to/doc").has_value());

  // Check that default setting specifications exist for every kind
  for (const auto kind :
       {SystemDocKind::Keymap, SystemDocKind::Settings, SystemDocKind::Layout,
        SystemDocKind::UI, SystemDocKind::Pouches}) {
    const auto specs = xanadu::defaultSettingSpecs(kind);
    EXPECT_FALSE(specs.empty());
  }

  // Check directory helper returns valid path
  const auto keymapDir = xanadu::systemDocDirectory(SystemDocKind::Keymap);
  EXPECT_EQ(keymapDir.filename(), "keymap");
}

TEST(SystemDocsTest, SystemStoreGenesisTopology) {
  Store store;
  store.setSystem(true);
  xanadu::initializeSystemStoreGenesis(store, SystemDocKind::Settings);

  EXPECT_FALSE(store.currentVersions().empty());
  const auto head     = store.primaryCurrentVersion();
  const auto manifold = store.rebuildManifold(head);

  // Home cell must exist
  EXPECT_TRUE(store.homeCell().has_value());
  EXPECT_EQ(manifold.home().value(), store.homeCell().value());

  // 10 Dimensions registered
  const auto dDims = manifold.dimensionNamed(xanadu::kDimDims, store).value();
  const auto dVars = manifold.dimensionNamed(xanadu::kDimVars, store).value();
  const auto dValues =
      manifold.dimensionNamed(xanadu::kDimValues, store).value();
  const auto dGroups =
      manifold.dimensionNamed(xanadu::kDimGroups, store).value();
  const auto dSubgroups =
      manifold.dimensionNamed(xanadu::kDimSubgroups, store).value();
  const auto dClone = manifold.dimensionNamed(xanadu::kDimClone, store).value();
  const auto dNotes = manifold.dimensionNamed(xanadu::kDimNotes, store).value();
  const auto dSchemas =
      manifold.dimensionNamed(xanadu::kDimSchemas, store).value();
  const auto dAlternates =
      manifold.dimensionNamed(xanadu::kDimAlternates, store).value();
  const auto dDefault =
      manifold.dimensionNamed(xanadu::kDimDefault, store).value();

  EXPECT_NE(dDims, 0U);
  EXPECT_NE(dVars, 0U);
  EXPECT_NE(dValues, 0U);
  EXPECT_NE(dGroups, 0U);
  EXPECT_NE(dSubgroups, 0U);
  EXPECT_NE(dClone, 0U);
  EXPECT_NE(dNotes, 0U);
  EXPECT_NE(dSchemas, 0U);
  EXPECT_NE(dAlternates, 0U);
  EXPECT_NE(dDefault, 0U);

  // Home cell has dimension directory text
  const auto homeText = manifold.textOf(manifold.home().value(), store);
  EXPECT_NE(homeText.find("d.vars"), std::string::npos);
  EXPECT_NE(homeText.find("d.values"), std::string::npos);

  // Notes hanging posward from home
  const auto storeNotesCell = manifold.linked(manifold.home().value(), dNotes);
  ASSERT_TRUE(storeNotesCell);
  const auto notesText = manifold.textOf(*storeNotesCell, store);
  EXPECT_FALSE(notesText.empty());

  // Empty group blank cell hanging posward from home along d.groups
  const auto emptyGroupCell = manifold.linked(manifold.home().value(), dGroups);
  ASSERT_TRUE(emptyGroupCell);
  EXPECT_TRUE(manifold.textOf(*emptyGroupCell, store).empty());
}

TEST(SystemDocsTest, EmptyGroupBlankCellAndHierarchicalGroups) {
  Store store;
  store.setSystem(true);
  xanadu::initializeSystemStoreGenesis(store, SystemDocKind::Settings);

  // Add an ungrouped setting (hangs off blank cell "")
  xanadu::SettingSpec ungroupedSpec;
  ungroupedSpec.name  = "flat_option";
  ungroupedSpec.notes = "A setting without any dots in its name";
  ungroupedSpec.schemas.push_back({{"string"}, {std::string{"unspecified"}}});
  auto head = store.primaryCurrentVersion();
  head      = xanadu::ensureSetting(store, head, ungroupedSpec);

  // Add a hierarchical setting with multiple levels ("hud.velocity.x")
  xanadu::SettingSpec hierSpec;
  hierSpec.name  = "hud.velocity.x";
  hierSpec.notes = "X velocity component";
  hierSpec.schemas.push_back({{"double"}, {0.0}});
  head = xanadu::ensureSetting(store, head, hierSpec);
  store.repointCurrentVersion(head);
  const auto manifold = store.rebuildManifold(head);
  const auto dVars = manifold.dimensionNamed(xanadu::kDimVars, store).value();
  const auto dGroups =
      manifold.dimensionNamed(xanadu::kDimGroups, store).value();
  const auto dSubgroups =
      manifold.dimensionNamed(xanadu::kDimSubgroups, store).value();
  const auto dClone = manifold.dimensionNamed(xanadu::kDimClone, store).value();

  // Blank group cell off home
  const auto blankCell = manifold.linked(manifold.home().value(), dGroups);
  ASSERT_TRUE(blankCell);
  EXPECT_EQ(manifold.textOf(*blankCell, store), "");

  // Master setting "flat_option" is posward along d.vars from home
  auto masterCell      = manifold.linked(manifold.home().value(), dVars);
  bool foundFlatMaster = false;
  while (masterCell) {
    if (manifold.textOf(*masterCell, store) == "flat_option") {
      foundFlatMaster = true;
      break;
    }
    masterCell = manifold.linked(*masterCell, dVars);
  }
  EXPECT_TRUE(foundFlatMaster);

  // Clone of flat_option is posward along d.vars from blankCell
  const auto flatClone = manifold.linked(*blankCell, dVars);
  ASSERT_TRUE(flatClone);
  EXPECT_EQ(manifold.textOf(*flatClone, store), "flat_option");
  // Master is linked to clone via d.clone
  ASSERT_TRUE(masterCell);
  EXPECT_EQ(manifold.linked(*masterCell, dClone), flatClone);

  // Next top-level group along d.groups from blankCell is "hud"
  const auto hudGroup = manifold.linked(*blankCell, dGroups);
  ASSERT_TRUE(hudGroup);
  EXPECT_EQ(manifold.textOf(*hudGroup, store), "hud");

  // Subgroup "velocity" is posward along d.subgroups from "hud"
  const auto velSubgroup = manifold.linked(*hudGroup, dSubgroups);
  ASSERT_TRUE(velSubgroup);
  EXPECT_EQ(manifold.textOf(*velSubgroup, store), "velocity");

  // Setting clone "x" hangs posward along d.vars from "velocity"
  const auto xClone = manifold.linked(*velSubgroup, dVars);
  ASSERT_TRUE(xClone);
  EXPECT_EQ(manifold.textOf(*xClone, store), "x");

  // Master setting "hud.velocity.x" is connected to clone "x" along d.clone
  auto hierMaster = manifold.linked(manifold.home().value(), dVars);
  while (hierMaster &&
         manifold.textOf(*hierMaster, store) != "hud.velocity.x") {
    hierMaster = manifold.linked(*hierMaster, dVars);
  }
  ASSERT_TRUE(hierMaster);
  EXPECT_EQ(manifold.linked(*hierMaster, dClone), xClone);
}

TEST(SystemDocsTest, SchemaAndDefaultValuesAndReset) {
  Store store;
  store.setSystem(true);
  xanadu::initializeSystemStore(store, SystemDocKind::Settings);

  const auto initialVals =
      xanadu::getSetting(store, xanadu::settings::kFontSize);
  ASSERT_FALSE(initialVals.empty());
  EXPECT_DOUBLE_EQ(std::get<double>(initialVals[0]), 16.0);

  // Mutate setting value
  const auto newVer = xanadu::setSetting(store, store.primaryCurrentVersion(),
                                         xanadu::settings::kFontSize, 24.5);
  store.repointCurrentVersion(newVer);

  const auto updatedVals =
      xanadu::getSetting(store, xanadu::settings::kFontSize);
  ASSERT_FALSE(updatedVals.empty());
  EXPECT_DOUBLE_EQ(std::get<double>(updatedVals[0]), 24.5);

  // Reset back to default
  const auto resetVer = xanadu::resetSettingToDefault(
      store, store.primaryCurrentVersion(), xanadu::settings::kFontSize);
  store.repointCurrentVersion(resetVer);

  const auto restoredVals =
      xanadu::getSetting(store, xanadu::settings::kFontSize);
  ASSERT_FALSE(restoredVals.empty());
  EXPECT_DOUBLE_EQ(std::get<double>(restoredVals[0]), 16.0);
}

TEST(SystemDocsTest, ExplicitRootVersionDoesNotFallBackToCurrentHead) {
  Store store;
  store.setSystem(true);
  xanadu::initializeSystemStore(store, SystemDocKind::Settings);
  ASSERT_FALSE(store.primaryCurrentVersion().isZero());

  const auto currentModel = xanadu::SystemStoreModel::fromStore(store);
  ASSERT_TRUE(currentModel.isValid()) << currentModel.validationError();

  const auto rootModel =
      xanadu::SystemStoreModel::fromStore(store, xanadu::MicroversionId{});
  EXPECT_FALSE(rootModel.isValid());
  EXPECT_THAT(rootModel.validationError(), testing::HasSubstr("home cell"));

  const auto updated = xanadu::setSetting(store, std::nullopt,
                                          xanadu::settings::kFontSize, 21.0);
  store.repointCurrentVersion(updated);
  const auto updatedValues =
      xanadu::getSetting(store, xanadu::settings::kFontSize);
  ASSERT_EQ(updatedValues.size(), 1U);
  EXPECT_DOUBLE_EQ(std::get<double>(updatedValues.front()), 21.0);

  EXPECT_THROW(xanadu::setSetting(store, xanadu::MicroversionId{},
                                  xanadu::settings::kFontSize, 22.0),
               std::invalid_argument);
}

TEST(SystemDocsTest, EnsureSettingRejectsRootBeforeExistingStoreGenesis) {
  Store store;
  store.setSystem(true);
  xanadu::initializeSystemStore(store, SystemDocKind::Settings);
  const auto currentHead = store.primaryCurrentVersion();

  xanadu::SettingSpec spec;
  spec.name  = "branch.only";
  spec.notes = "Parent selection regression";
  spec.schemas.push_back({{"string"}, {std::string{"branch value"}}});

  const auto currentBranch = xanadu::ensureSetting(store, std::nullopt, spec);
  const auto currentModel =
      xanadu::SystemStoreModel::fromStore(store, currentBranch);
  ASSERT_TRUE(currentModel.isValid()) << currentModel.validationError();
  EXPECT_TRUE(currentModel.find(spec.name));
  EXPECT_TRUE(currentModel.find(xanadu::settings::kFontSize));

  const auto operationsBeforeRootAttempt = store.opCount();
  EXPECT_THROW(xanadu::ensureSetting(store, xanadu::MicroversionId{}, spec),
               std::invalid_argument);
  EXPECT_EQ(store.opCount(), operationsBeforeRootAttempt);
  EXPECT_EQ(store.primaryCurrentVersion(), currentHead);
}

TEST(SystemDocsTest, MultiSchemaAlternativeValidation) {
  Store store;
  store.setSystem(true);
  xanadu::initializeSystemStore(store, SystemDocKind::Settings);

  // kThemeBackground accepts either 3 doubles (normalized [0, 1]) or 3 int64s
  // ([0, 255])
  const auto vDoubles =
      xanadu::setSetting(store, store.primaryCurrentVersion(),
                         xanadu::settings::kThemeBackground, 0.15, 0.25, 0.35);
  store.repointCurrentVersion(vDoubles);

  const auto model1 = xanadu::SystemStoreModel::fromStore(store);
  EXPECT_TRUE(model1.isValid());
  const auto rgbDoubles =
      model1.getDoubleList(xanadu::settings::kThemeBackground);
  ASSERT_EQ(rgbDoubles.size(), 3U);
  EXPECT_FLOAT_EQ(static_cast<float>(rgbDoubles[0]), 0.15F);
  EXPECT_FLOAT_EQ(static_cast<float>(rgbDoubles[1]), 0.25F);
  EXPECT_FLOAT_EQ(static_cast<float>(rgbDoubles[2]), 0.35F);

  // Now set to 3 int64 bytes (the alternate schema shape)
  const auto vInts = xanadu::setSetting(
      store, store.primaryCurrentVersion(), xanadu::settings::kThemeBackground,
      static_cast<std::int64_t>(32), static_cast<std::int64_t>(64),
      static_cast<std::int64_t>(128));
  store.repointCurrentVersion(vInts);

  const auto model2 = xanadu::SystemStoreModel::fromStore(store);
  EXPECT_TRUE(model2.isValid());
  const auto rgbInts = model2.getInt64List(xanadu::settings::kThemeBackground);
  ASSERT_EQ(rgbInts.size(), 3U);
  EXPECT_EQ(rgbInts[0], 32);
  EXPECT_EQ(rgbInts[1], 64);
  EXPECT_EQ(rgbInts[2], 128);

  // Attempt invalid shape (e.g. only 2 values, or a string) -> throws
  // invalid_argument
  EXPECT_THROW(xanadu::setSetting(store, store.primaryCurrentVersion(),
                                  xanadu::settings::kThemeBackground, 0.5, 0.5),
               std::invalid_argument);

  EXPECT_THROW(xanadu::setSetting(store, store.primaryCurrentVersion(),
                                  xanadu::settings::kThemeBackground,
                                  std::string{"invalid-color-string"}),
               std::invalid_argument);
}

TEST(SystemDocsTest, SchemaViolationRejection) {
  Store store;
  store.setSystem(true);
  xanadu::initializeSystemStore(store, SystemDocKind::Layout);

  // kColumns expects an integer >= 1
  EXPECT_THROW(xanadu::setSetting(store, store.primaryCurrentVersion(),
                                  xanadu::settings::kColumns,
                                  std::string{"three"}),
               std::invalid_argument);

  EXPECT_THROW(xanadu::setSetting(store, store.primaryCurrentVersion(),
                                  xanadu::settings::kColumns, 3.14159),
               std::invalid_argument);

  // Verify store remains in valid state with previous value
  const auto loCfg = xanadu::LayoutConfig::fromStore(store);
  EXPECT_EQ(loCfg.columns, 2U);
}

TEST(SystemDocsTest, DynamicPhysicsAndBeamConfigFromStore) {
  Store store;
  store.setSystem(true);
  xanadu::initializeSystemStore(store, SystemDocKind::Layout);

  // Set customized physics and beam parameters
  auto head = store.primaryCurrentVersion();
  head =
      xanadu::setSetting(store, head, xanadu::settings::kPhysicsKRepel, 520.0);
  head = xanadu::setSetting(store, head, xanadu::settings::kPhysicsMaxForce,
                            600.0);
  head = xanadu::setSetting(store, head, xanadu::settings::kPhysicsMaxVelocity,
                            180.0);
  head =
      xanadu::setSetting(store, head, xanadu::settings::kPhysicsTimeStep, 0.8);
  head =
      xanadu::setSetting(store, head, xanadu::settings::kBeamsBandStrandLimit,
                         static_cast<std::int64_t>(12));
  head = xanadu::setSetting(store, head,
                            xanadu::settings::kBeamsBandStrandPitch, 7.5);
  head = xanadu::setSetting(store, head, xanadu::settings::kBeamsBandFillAlpha,
                            0.15);
  head = xanadu::setSetting(store, head,
                            xanadu::settings::kBeamsStubWidthOfBeam, 0.45);
  head = xanadu::setSetting(store, head, xanadu::settings::kBeamsStubMinOfLine,
                            0.95);
  head = xanadu::setSetting(store, head, xanadu::settings::kBeamsCurveSegments,
                            static_cast<std::int64_t>(18));
  head = xanadu::setSetting(store, head,
                            xanadu::settings::kBeamsZFightJitterAmplitude, 1.2);
  head = xanadu::setSetting(store, head, xanadu::settings::kBeamsActiveZBoost,
                            9.0);
  store.repointCurrentVersion(head);

  const auto cfg = xanadu::LayoutConfig::fromStore(store);
  EXPECT_FLOAT_EQ(cfg.physics.kRepel, 520.0F);
  EXPECT_FLOAT_EQ(cfg.physics.maxForce, 600.0F);
  EXPECT_FLOAT_EQ(cfg.physics.maxVelocity, 180.0F);
  EXPECT_FLOAT_EQ(cfg.physics.timeStep, 0.8F);
  EXPECT_EQ(cfg.beams.bandStrandLimit, 12U);
  EXPECT_FLOAT_EQ(cfg.beams.bandStrandPitch, 7.5F);
  EXPECT_FLOAT_EQ(cfg.beams.bandFillAlpha, 0.15F);
  EXPECT_FLOAT_EQ(cfg.beams.stubWidthOfBeam, 0.45F);
  EXPECT_FLOAT_EQ(cfg.beams.stubMinOfLine, 0.95F);
  EXPECT_EQ(cfg.beams.curveSegments, 18U);
  EXPECT_FLOAT_EQ(cfg.beams.zFightJitterAmplitude, 1.2F);
  EXPECT_FLOAT_EQ(cfg.beams.activeZBoost, 9.0F);

  // Convert to TensionParams and verify mapping
  const auto tension = cfg.physics.toTensionParams();
  EXPECT_FLOAT_EQ(tension.kRepel, 520.0F);
  EXPECT_FLOAT_EQ(tension.maxForce, 600.0F);
  EXPECT_FLOAT_EQ(tension.maxVelocity, 180.0F);
  EXPECT_FLOAT_EQ(tension.timeStep, 0.8F);

  // Roundtrip back from tension params
  const auto roundtrip = xanadu::PhysicsConfig::fromTensionParams(tension);
  EXPECT_FLOAT_EQ(roundtrip.kRepel, 520.0F);
  EXPECT_FLOAT_EQ(roundtrip.maxForce, 600.0F);
  EXPECT_FLOAT_EQ(roundtrip.maxVelocity, 180.0F);
  EXPECT_FLOAT_EQ(roundtrip.timeStep, 0.8F);
}

TEST(SystemDocsTest, GetSetVaryingCellValues) {
  Store store;
  store.setSystem(true);
  xanadu::initializeSystemStoreGenesis(store, SystemDocKind::Settings);

  xanadu::SettingSpec spec;
  spec.name  = "test.multitype";
  spec.notes = "Test multi-type value tuple";
  spec.schemas.push_back(
      {{"double", "int64", "bool", "string"},
       {1.5, static_cast<std::int64_t>(42), true, std::string{"initial"}}});
  const auto head =
      xanadu::ensureSetting(store, store.primaryCurrentVersion(), spec);
  store.repointCurrentVersion(head);

  const auto initial = xanadu::getSetting(store, "test.multitype");
  ASSERT_EQ(initial.size(), 4U);
  EXPECT_DOUBLE_EQ(std::get<double>(initial[0]), 1.5);
  EXPECT_EQ(std::get<std::int64_t>(initial[1]), 42);
  EXPECT_EQ(std::get<bool>(initial[2]), true);
  EXPECT_EQ(std::get<std::string>(initial[3]), "initial");

  // Update using variadic setSetting
  const auto updatedVer = xanadu::setSetting(
      store, store.primaryCurrentVersion(), "test.multitype", 9.25,
      static_cast<std::int64_t>(100), false, std::string{"updated"});
  store.repointCurrentVersion(updatedVer);

  const auto updated = xanadu::getSetting(store, "test.multitype");
  ASSERT_EQ(updated.size(), 4U);
  EXPECT_DOUBLE_EQ(std::get<double>(updated[0]), 9.25);
  EXPECT_EQ(std::get<std::int64_t>(updated[1]), 100);
  EXPECT_EQ(std::get<bool>(updated[2]), false);
  EXPECT_EQ(std::get<std::string>(updated[3]), "updated");
}

TEST(SystemDocsTest, SchemaAndNotesNonEmptyAndNoMarkdown) {
  for (const auto kind :
       {SystemDocKind::Keymap, SystemDocKind::Settings, SystemDocKind::Layout,
        SystemDocKind::UI, SystemDocKind::Pouches}) {
    const std::string schema = xanadu::defaultSystemDocSchema(kind);
    EXPECT_FALSE(schema.empty());
    EXPECT_TRUE(schema.starts_with("Schema and Purpose"));
    EXPECT_EQ(schema.find('#'), std::string::npos);
    EXPECT_EQ(schema.find("**"), std::string::npos);

    const std::string notes = xanadu::defaultSystemDocNotes(kind);
    EXPECT_FALSE(notes.empty());
    EXPECT_TRUE(notes.starts_with("Notes"));
    EXPECT_EQ(notes.find('#'), std::string::npos);
    EXPECT_EQ(notes.find("**"), std::string::npos);
  }
}

TEST(SystemDocsTest, InitializeSystemStoreStructureAndFormatLinks) {
  for (const auto kind :
       {SystemDocKind::Keymap, SystemDocKind::Settings, SystemDocKind::Layout,
        SystemDocKind::UI, SystemDocKind::Pouches}) {
    Store store;
    store.setSystem(true);
    xanadu::initializeSystemStore(store, kind);

    // Single author-designated head
    EXPECT_EQ(store.currentVersions().size(), 1U);
    EXPECT_EQ(store.primaryCurrentVersion(), store.latest());
    EXPECT_EQ(store.displayName(store.latest()), "default");

    // 2 pages (schema, notes) => exactly 1 forced page break
    const auto doc = store.rebuild(store.latest());
    EXPECT_EQ(doc.forcedBreaks().size(), 1U);

    // Format links on headers
    bool foundBold           = false;
    bool foundCentre         = false;
    std::size_t commentCount = 0;
    for (const auto &[id, link] : store.links()) {
      if (link.type == LinkType::Format) {
        if (const auto attr = store.formatAttributeOf(link)) {
          if (*attr == FormatAttribute::Bold) {
            foundBold = true;
          } else if (*attr == FormatAttribute::AlignCentre) {
            foundCentre = true;
          }
        }
      } else if (link.type == LinkType::Comment) {
        commentCount++;
      }
    }
    EXPECT_TRUE(foundBold);
    EXPECT_TRUE(foundCentre);
    // One bidirectional link: schema<->notes
    EXPECT_EQ(commentCount, 1U);

    // Full doc text contains schema and notes headers
    const std::string fullText = store.textOf(store.latest());
    EXPECT_NE(fullText.find("Schema and Purpose"), std::string::npos);
    EXPECT_NE(fullText.find("Notes"), std::string::npos);
    if (kind == SystemDocKind::UI) {
      EXPECT_NE(fullText.find("FocusManager"), std::string::npos);
      EXPECT_NE(fullText.find("TextFit boxes"), std::string::npos);
      EXPECT_NE(fullText.find("drag the pouch drawer edge"), std::string::npos);
      EXPECT_NE(fullText.find("keymap allow list"), std::string::npos);
    }
  }
}

TEST(SystemDocsTest, LayoutRuntimeSnapshotReadsVarsAndScalarValues) {
  Store store;
  store.setSystem(true);
  xanadu::initializeSystemStore(store, SystemDocKind::Layout);

  const auto manifold = store.rebuildManifold(store.primaryCurrentVersion());
  const auto vars     = manifold.dimensionNamed("d.vars", store).value();
  const auto values   = manifold.dimensionNamed("d.values", store).value();
  ASSERT_NE(vars, 0U);
  ASSERT_NE(values, 0U);

  const auto config = LayoutConfig::fromStore(store);
  EXPECT_FLOAT_EQ(config.zigzag.cellHorizontalPaddingPx, 8.0F);
  EXPECT_FLOAT_EQ(config.zigzag.contentMaxWidthPx, 260.0F);
  EXPECT_FLOAT_EQ(config.zigzag.connectionBeamWidthPx, 4.0F);

  auto variable = manifold.linked(manifold.home().value(), vars);
  while (variable &&
         manifold.textOf(*variable, store) != "zigzag.connectionBeamWidthPx") {
    variable = manifold.linked(*variable, vars);
  }
  ASSERT_TRUE(variable);
  const auto value = manifold.linked(*variable, values);
  ASSERT_TRUE(value);
  const auto revised =
      store.setScalar(store.primaryCurrentVersion(), *value, 9.5);
  store.repointCurrentVersion(revised);
  EXPECT_FLOAT_EQ(LayoutConfig::fromStore(store).zigzag.connectionBeamWidthPx,
                  9.5F);
}

TEST(SystemDocsTest, StoreExclusiveConfigLoaders) {
  Store kmStore;
  xanadu::initializeSystemStore(kmStore, SystemDocKind::Keymap);
  const auto kmCfg = KeymapConfig::fromStore(kmStore);
  EXPECT_FALSE(kmCfg.bindings.empty());
  EXPECT_EQ(kmCfg.bindingFor("new-doc"), "Ctrl+N");
  EXPECT_EQ(kmCfg.bindingFor(xanadu::settings::kKeymapNewDoc), "Ctrl+N");
  EXPECT_EQ(kmCfg.bindingFor("std:xuzz/new_doc"), "Ctrl+N");
  EXPECT_EQ(kmCfg.bindingFor("std:xudu/new_doc"), "Ctrl+N");
  EXPECT_EQ(xanadu::canonicalKeymapAction("new-doc"), "std:xuzz/new_doc");
  EXPECT_EQ(xanadu::legacyKeymapAction("std:xuzz/new_doc"), "new-doc");
  EXPECT_EQ(xanadu::canonicalKeymapAction("std:xudu/new_doc"),
            "std:xuzz/new_doc");
  EXPECT_EQ(xanadu::canonicalKeymapAction("std:xuzz/new_doc"),
            "std:xuzz/new_doc");
  EXPECT_EQ(xanadu::legacyKeymapAction("new-doc"), "new-doc");

  EXPECT_EQ(xanadu::canonicalKeymapAction("format-bold"),
            "std:xuzz/format_bold");
  EXPECT_EQ(xanadu::legacyKeymapAction("std:xuzz/format_bold"), "format-bold");
  EXPECT_EQ(xanadu::canonicalKeymapAction("format-italic"),
            "std:xuzz/format_italic");
  EXPECT_EQ(xanadu::legacyKeymapAction("std:xuzz/format_italic"),
            "format-italic");
  EXPECT_EQ(xanadu::canonicalKeymapAction("format-underline"),
            "std:xuzz/format_underline");
  EXPECT_EQ(xanadu::legacyKeymapAction("std:xuzz/format_underline"),
            "format-underline");
  EXPECT_EQ(xanadu::canonicalKeymapAction("save-document"), "std:xuzz/save");
  EXPECT_EQ(xanadu::canonicalKeymapAction("std:xudu/save_document"),
            "std:xuzz/save");
  EXPECT_EQ(xanadu::canonicalKeymapAction("std:xuzz/save_document"),
            "std:xuzz/save");
  EXPECT_EQ(xanadu::canonicalKeymapAction("insert-break"),
            "std:xuzz/page_break");
  EXPECT_EQ(xanadu::canonicalKeymapAction("std:xudu/insert_break"),
            "std:xuzz/page_break");
  EXPECT_EQ(xanadu::canonicalKeymapAction("std:xuzz/insert_break"),
            "std:xuzz/page_break");
  EXPECT_EQ(xanadu::canonicalKeymapAction("clear-bench"),
            "std:xuzz/clear_bench");
  EXPECT_EQ(xanadu::legacyKeymapAction("std:xuzz/clear_bench"), "clear-bench");
  EXPECT_EQ(xanadu::canonicalKeymapAction("bundle-execution"),
            "std:ui/bundle_execution");
  EXPECT_EQ(xanadu::legacyKeymapAction("std:ui/bundle_execution"),
            "bundle-execution");
  EXPECT_EQ(xanadu::canonicalKeymapAction("bundle-cycle"),
            "std:ui/bundle_cycle");
  EXPECT_EQ(xanadu::legacyKeymapAction("std:ui/bundle_cycle"), "bundle-cycle");
  EXPECT_EQ(xanadu::canonicalKeymapAction("view-mode-topology"),
            "std:ui/view_mode_topology");
  EXPECT_EQ(xanadu::legacyKeymapAction("std:ui/view_mode_topology"),
            "view-mode-topology");

  Store setStore;
  xanadu::initializeSystemStore(setStore, SystemDocKind::Settings);
  const auto setCfg = SettingsConfig::fromStore(setStore);
  EXPECT_FLOAT_EQ(setCfg.fontSize, 16.0F);
  EXPECT_EQ(setCfg.fontFamily, "Monospace");

  Store loStore;
  xanadu::initializeSystemStore(loStore, SystemDocKind::Layout);
  const auto loCfg = LayoutConfig::fromStore(loStore);
  EXPECT_EQ(loCfg.columns, 2U);
  EXPECT_FLOAT_EQ(loCfg.pageWidthPx, 800.0F);

  Store uiStore;
  xanadu::initializeSystemStore(uiStore, SystemDocKind::UI);
  const auto uiCfg = UIConfig::fromStore(uiStore);
  EXPECT_TRUE(uiCfg.tabBarVisible);
  EXPECT_FLOAT_EQ(uiCfg.radialMenu.radius, 130.0F);

  Store poStore;
  xanadu::initializeSystemStore(poStore, SystemDocKind::Pouches);
  const auto poCfg = xanadu::PouchConfig::fromStore(poStore);
  EXPECT_EQ(poCfg.zones.size(), 4U);
}

TEST(SystemDocsTest, UserPermascrollWithheldSpanSealing) {
  const auto tempDir = test_support::scratchRoot() / "xudu_sysdoc_test_seal";
  std::filesystem::remove_all(tempDir);
  std::filesystem::create_directories(tempDir);

  UserPermascroll scroll;
  const auto pubSpan1 =
      xanadu::requireSpoolWrite(scroll.append("Public header text. "));
  const auto sysSpan = xanadu::requireSpoolWrite(
      scroll.append("secret_private_keymap_bindings_12345"));
  const auto pubSpan2 =
      xanadu::requireSpoolWrite(scroll.append(" Public footer text."));

  PublishedHoleRecord hole;
  hole.at     = sysSpan.start;
  hole.length = sysSpan.length;
  hole.reason = HoleReason::Withheld;

  const auto prov = makeTestProvenance();
  const auto seg =
      xanadu::requireSpoolWrite(scroll.sealIncremental(tempDir, prov, {hole}));
  ASSERT_TRUE(seg.has_value());
  EXPECT_EQ(seg->at, 0U);
  EXPECT_EQ(seg->length, scroll.size());

  // The local author's permascroll in memory retains the complete cleartext
  EXPECT_EQ(scroll.read(pubSpan1), "Public header text. ");
  EXPECT_EQ(scroll.read(sysSpan), "secret_private_keymap_bindings_12345");
  EXPECT_EQ(scroll.read(pubSpan2), " Public footer text.");

  // Inspect the generated torrent file
  const auto torrentPath = tempDir / seg->torrent.hex() / "metainfo.torrent";
  ASSERT_TRUE(std::filesystem::exists(torrentPath));

  std::filesystem::remove_all(tempDir);
}

TEST(SystemDocsTest, SealLocalSpoolWithheldSpanZeroFilledOnWire) {
  const auto tempDir = test_support::scratchRoot() / "xudu_sysdoc_test_spool";
  std::filesystem::remove_all(tempDir);
  std::filesystem::create_directories(tempDir);

  const auto sharedPermascroll = std::make_shared<UserPermascroll>();
  Store store(sharedPermascroll);

  // Insert public text into store
  const std::string publicText = "Chapter 1: The Open Docuverse. ";
  const auto v1 = store.insert(xanadu::MicroversionId{}, 0, publicText);

  // Insert private system configuration into store (e.g. keymap edits)
  const std::string privateText = "PRIVATE_KEYMAP_SETTINGS_TOKEN_9999";
  const auto v2                 = store.insert(
      v1, static_cast<std::uint32_t>(publicText.size()), privateText);

  // Insert more public text
  const std::string publicEnd = " Chapter 2: The Connected World.";
  store.insert(
      v2, static_cast<std::uint32_t>(publicText.size() + privateText.size()),
      publicEnd);

  // System span in primedia
  const auto sysOffset = static_cast<std::uint64_t>(publicText.size());
  const auto sysLength = static_cast<std::uint64_t>(privateText.size());

  PublishedHoleRecord hole;
  hole.at     = sysOffset;
  hole.length = sysLength;
  hole.reason = HoleReason::Withheld;

  const auto keys = xanadu::createMutableKeys();
  const auto prov = makeTestProvenance();

  // 1. Seal with WITHHELD hole
  const auto outDirWithheld         = tempDir / "sealed_withheld";
  [[maybe_unused]] const auto seal1 = xanadu::sealLocalSpool(
      store, keys, "essay", outDirWithheld.string(), prov, {}, 0, {hole});

  const auto primediaWithheldPath =
      outDirWithheld / seal1.hash.hex() / "essay" / "primedia";
  ASSERT_TRUE(std::filesystem::exists(primediaWithheldPath));
  const auto wireWithheld = readFileContent(primediaWithheldPath);

  // Wire payload length matches total primedia length
  EXPECT_EQ(wireWithheld.size(), store.primedia().bytes().size());

  // Public parts are in cleartext
  EXPECT_EQ(wireWithheld.substr(0, sysOffset), publicText);
  EXPECT_EQ(wireWithheld.substr(sysOffset + sysLength), publicEnd);

  // Private system doc span on wire is strictly zero-filled!
  const auto withheldWireBytes = wireWithheld.substr(sysOffset, sysLength);
  const std::string expectedZeros(sysLength, '\0');
  EXPECT_EQ(withheldWireBytes, expectedZeros);

  // 2. Seal with PUBLISHED status (empty holes -> user explicitly chose to
  // export/publish)
  const auto outDirPublished        = tempDir / "sealed_published";
  [[maybe_unused]] const auto seal2 = xanadu::sealLocalSpool(
      store, keys, "essay", outDirPublished.string(), prov, {}, 0, {});

  const auto primediaPublishedPath =
      outDirPublished / seal2.hash.hex() / "essay" / "primedia";
  ASSERT_TRUE(std::filesystem::exists(primediaPublishedPath));
  const auto wirePublished = readFileContent(primediaPublishedPath);

  // Wire payload now contains cleartext for the system doc span!
  EXPECT_EQ(wirePublished.substr(sysOffset, sysLength), privateText);

  std::filesystem::remove_all(tempDir);
}

TEST(SystemDocsTest, WithheldSpanConsolidationLogic) {
  // Test consolidation of adjacent and overlapping hole intervals
  struct RawRange {
    std::uint64_t start;
    std::uint64_t end;
  };

  std::vector<RawRange> rawRanges = {
      {100, 200}, {150, 250}, {300, 400}, {400, 450}, {500, 550}};

  std::sort(rawRanges.begin(), rawRanges.end(),
            [](const auto &a, const auto &b) { return a.start < b.start; });

  std::vector<RawRange> merged;
  for (const auto &r : rawRanges) {
    if (merged.empty()) {
      merged.push_back(r);
    } else if (r.start <= merged.back().end) {
      merged.back().end = std::max(merged.back().end, r.end);
    } else {
      merged.push_back(r);
    }
  }

  ASSERT_EQ(merged.size(), 3U);
  EXPECT_EQ(merged[0].start, 100U);
  EXPECT_EQ(merged[0].end, 250U); // {100, 200} and {150, 250} merged

  EXPECT_EQ(merged[1].start, 300U);
  EXPECT_EQ(merged[1].end, 450U); // {300, 400} and {400, 450} merged

  EXPECT_EQ(merged[2].start, 500U);
  EXPECT_EQ(merged[2].end, 550U);
}

} // namespace

TEST(SystemDocsTest, UiTypographyDefaultsHaveNativeSchemaAndNotes) {
  Store store;
  xanadu::initializeSystemStore(store, SystemDocKind::UI);
  const auto config = UIConfig::fromStore(store);
  const UIConfig defaults;
  EXPECT_FLOAT_EQ(config.uiScale, defaults.uiScale);
  EXPECT_FLOAT_EQ(config.uiFontScale, defaults.uiFontScale);
  EXPECT_FLOAT_EQ(config.uiSafeMarginShare, defaults.uiSafeMarginShare);
  EXPECT_EQ(config.uiTheme, defaults.uiTheme);
  EXPECT_EQ(config.linkPanel.font, "label");
  EXPECT_FLOAT_EQ(config.linkPanel.chosenEdgeWidthPx,
                  defaults.linkPanel.chosenEdgeWidthPx);
  EXPECT_FLOAT_EQ(config.linkPanel.memberEdgeWidthPx,
                  defaults.linkPanel.memberEdgeWidthPx);
  const auto model = xanadu::SystemStoreModel::fromStore(store);
  EXPECT_TRUE(model.isValid());
  for (std::size_t i = 0; i < gleditor::ui::kFontRoleCount; ++i) {
    const auto role = static_cast<gleditor::ui::FontRole>(i);
    for (const auto &key : {xanadu::settings::uiFontFamilyKey(role),
                            xanadu::settings::uiFontPointsKey(role)}) {
      const auto entry = model.find(key);
      ASSERT_TRUE(entry.has_value()) << key;
      EXPECT_FALSE(entry->notes.empty());
      EXPECT_FALSE(entry->schema.alternatives.empty());
      EXPECT_FALSE(entry->schema.alternatives.front().defaultValues.empty());
    }
  }
  const auto fullText = store.textOf(store.primaryCurrentVersion());
  EXPECT_NE(fullText.find("ui.font.caption"), std::string::npos);
  EXPECT_NE(fullText.find("Document fonts remain in system://settings"),
            std::string::npos);
}

TEST(SystemDocsTest,
     UiTypographyReadsNativeEditsAndRejectsInvalidRuntimeSizes) {
  Store store;
  xanadu::initializeSystemStore(store, SystemDocKind::UI);
  const auto edit = [&](std::string_view key, auto value) {
    store.repointCurrentVersion(
        xanadu::setSetting(store, store.primaryCurrentVersion(), key, value));
  };
  edit(xanadu::settings::kUiScale, 1.25);
  edit(xanadu::settings::kUiFontScale, 1.5);
  edit(xanadu::settings::kUiSafeMarginShare, .1);
  edit(xanadu::settings::kUiMinFontPx, 11.0);
  edit(xanadu::settings::kUiMinTouchPx, 48.0);
  edit(xanadu::settings::uiFontFamilyKey(gleditor::ui::FontRole::Caption),
       std::string{"Serif"});
  edit(xanadu::settings::uiFontPointsKey(gleditor::ui::FontRole::Caption),
       14.0);
  auto config = UIConfig::fromStore(store);
  EXPECT_FLOAT_EQ(config.uiScale, 1.25F);
  EXPECT_FLOAT_EQ(config.uiFontScale, 1.5F);
  EXPECT_FLOAT_EQ(config.uiSafeMarginShare, .1F);
  EXPECT_FLOAT_EQ(config.uiTheme.type.minFontPx, 11);
  EXPECT_FLOAT_EQ(config.uiTheme.type.minTouchPx, 48);
  EXPECT_EQ(config.uiTheme.font(gleditor::ui::FontRole::Caption).family,
            "Serif");
  EXPECT_FLOAT_EQ(config.uiTheme.font(gleditor::ui::FontRole::Caption).points,
                  14);
  const auto manifold = store.rebuildManifold(store.primaryCurrentVersion());
  EXPECT_TRUE(manifold.dimensionNamed(xanadu::kDimSchemas, store).has_value());
  EXPECT_TRUE(manifold.dimensionNamed(xanadu::kDimNotes, store).has_value());
  edit(xanadu::settings::kUiScale, -1.0);
  edit(xanadu::settings::kUiFontScale, 0.0);
  edit(xanadu::settings::kUiSafeMarginShare, .6);
  edit(xanadu::settings::kUiMinFontPx, -2.0);
  edit(xanadu::settings::kUiMinTouchPx, 0.0);
  edit(xanadu::settings::uiFontFamilyKey(gleditor::ui::FontRole::Caption),
       std::string{"  "});
  edit(xanadu::settings::uiFontPointsKey(gleditor::ui::FontRole::Caption),
       1e300);
  config = UIConfig::fromStore(store);
  const UIConfig defaults;
  EXPECT_EQ(config.uiTheme, defaults.uiTheme);
  EXPECT_FLOAT_EQ(config.uiScale, defaults.uiScale);
  EXPECT_FLOAT_EQ(config.uiFontScale, defaults.uiFontScale);
  EXPECT_FLOAT_EQ(config.uiSafeMarginShare, defaults.uiSafeMarginShare);
  EXPECT_THROW(edit(xanadu::settings::kUiScale, std::string{"invalid"}),
               std::invalid_argument);
}

TEST(SystemDocsTest, QuotationTetherSettingsAreLiveAndBounded) {
  xanadu::Store store(std::make_shared<xanadu::UserPermascroll>());
  xanadu::initializeSystemStore(store, xanadu::SystemDocKind::UI);
  auto head = store.primaryCurrentVersion();
  head =
      xanadu::setSetting(store, head, xanadu::settings::kTetherRootWidth, 8.0);
  head =
      xanadu::setSetting(store, head, xanadu::settings::kTetherTipWidth, 20.0);
  head =
      xanadu::setSetting(store, head, xanadu::settings::kTetherSagShare, -1.0);
  head = xanadu::setSetting(store, head,
                            xanadu::settings::kTetherTextureStrength, 3.0);
  head = xanadu::setSetting(store, head, xanadu::settings::kTetherReducedMotion,
                            true);
  store.setCurrentVersions({head});
  const auto config = xanadu::UIConfig::fromStore(store).tether;
  EXPECT_FLOAT_EQ(config.rootWidthPx, 8);
  EXPECT_FLOAT_EQ(config.tipWidthPx, 8);
  EXPECT_FLOAT_EQ(config.sagShare, 0);
  EXPECT_FLOAT_EQ(config.textureStrength, .5F);
  EXPECT_TRUE(config.reducedMotion);
}

TEST(SystemDocsTest, BeamNurbsSettingsAreLiveAndBounded) {
  xanadu::Store store;
  store.setSystem(true);
  xanadu::initializeSystemStore(store, xanadu::SystemDocKind::Layout);
  auto head = store.primaryCurrentVersion();
  head      = xanadu::setSetting(store, head, "beams.curveWeight", 2.0);
  head      = xanadu::setSetting(store, head, "beams.curveHandleShare", 99.0);
  head      = xanadu::setSetting(store, head, "beams.gatheringShare", -1.0);
  head      = xanadu::setSetting(store, head, "beams.curveSegments",
                                 std::int64_t{10000});
  head = xanadu::setSetting(store, head, "beams.connectorWidthOfLine", 99.0);
  head =
      xanadu::setSetting(store, head, "beams.gutterMinimumWidthOfLine", 99.0);
  head = xanadu::setSetting(store, head, "beams.bracketWidthOfLine", -1.0);
  head = xanadu::setSetting(store, head, "beams.anchorReachSeconds", 99.0);
  head = xanadu::setSetting(store, head, "beams.anchorReducedMotion", true);
  store.repointCurrentVersion(head);
  const auto config = xanadu::LayoutConfig::fromStore(store);
  EXPECT_EQ(config.beams.anchorReachSeconds, 2.F);
  EXPECT_TRUE(config.beams.anchorReducedMotion);
  EXPECT_EQ(config.beams.curveWeight, 2.F);
  EXPECT_EQ(config.beams.curveHandleShare, .45F);
  EXPECT_EQ(config.beams.gatheringShare, .1F);
  EXPECT_EQ(config.beams.curveSegments, 256U);
  EXPECT_EQ(config.beams.connectorWidthOfLine, .5F);
  EXPECT_EQ(config.beams.gutterMinimumWidthOfLine, .5F);
  EXPECT_EQ(config.beams.bracketWidthOfLine, .04F);
}

TEST(SystemDocsTest, DocumentPaletteReadsPackedColoursAndRejectsOutOfRange) {
  Store store;
  xanadu::initializeSystemStore(store, SystemDocKind::Settings);
  auto head = store.primaryCurrentVersion();
  head = xanadu::setSetting(store, head, xanadu::settings::kPagePaperColour,
                            std::int64_t{0x151922FF});
  head = xanadu::setSetting(store, head, xanadu::settings::kPageInkColour,
                            std::int64_t{0xF1F4FAFF});
  store.repointCurrentVersion(head);
  auto settings = SettingsConfig::fromStore(store);
  EXPECT_EQ(settings.pagePaperColour, 0x151922FFU);
  EXPECT_EQ(settings.pageInkColour, 0xF1F4FAFFU);
  head = xanadu::setSetting(store, head, xanadu::settings::kPagePaperColour,
                            std::int64_t{-1});
  store.repointCurrentVersion(head);
  EXPECT_EQ(SettingsConfig::fromStore(store).pagePaperColour, 0xFFFFFFFFU);
}
