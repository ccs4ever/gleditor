/**
 * @file standalone_limits_test.cpp
 * @brief Card L1 of design/projects/limits-as-settings.md: the ten standalone
 * programs read the author's `system://settings` (read-only), take
 * `--settings` / `--no-settings`, override any row with `--limit key=value`,
 * print `--show-limits`, and refuse a bad key or an out-of-range value by
 * name. Every case runs the real binary under build/ as a child process, so
 * the wiring in each `main`, not only the helper, is what is tested.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <sys/wait.h>

#include <sstream>
#include <thread>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../support/scratch_dir.hpp"
#include "common/xanadu/limits.hpp"
#include "common/xanadu/program_limits.hpp"
#include "common/xanadu/segmented_ops_spool.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/system_docs.hpp"
#include "common/xanadu/user_permascroll.hpp"

namespace {

namespace fs = std::filesystem;
using testing::HasSubstr;
using testing::Not;

constexpr std::string_view kDepthRow  = "vortex.frame.max_depth";
constexpr std::string_view kCyclesRow = "vortex.logic.max_cycles";

/// The ten programs and an invocation of each that needs no input but the
/// limit flags (`--show-limits` stops before any input is read).
struct Program {
  std::string_view name;
};
constexpr Program kPrograms[]{{"vquery"}, {"vpl"},    {"vprolog"}, {"vlace"},
                              {"vicon"},  {"vagent"}, {"vqueryc"}, {"vplc"},
                              {"vlacec"}, {"viconc"}};

struct Ran {
  int exitCode{-1};
  std::string output; ///< stdout and stderr, interleaved
};

/// A sandbox: its own config directory (so `systemDocDirectory(Settings)` is
/// `<root>/system/settings`) and its own data directory (so the author's
/// permascroll, which the setting names live in, is `<root>/data/...`).
class StandaloneLimitsTest : public ::testing::Test {
protected:
  void SetUp() override {
    root_ = test_support::scratchDir("standalone-limits");
    fs::create_directories(root_ / "data");
  }

  [[nodiscard]] fs::path settingsDir() const {
    return root_ / "system" / "settings";
  }
  [[nodiscard]] fs::path permascrollDir() const {
    return root_ / "data" / "xuzz" / "permascroll" / "default";
  }

  /// A settings store holding @p edits over the seeded defaults, saved to
  /// @p directory, whose names live in this sandbox's permascroll.
  void writeStore(
      const fs::path &directory,
      const std::vector<std::pair<std::string, std::int64_t>> &edits) const {
    xanadu::UserPermascroll::Config config;
    config.storageDir = permascrollDir();
    auto permascroll  = std::make_shared<xanadu::UserPermascroll>(config);
    xanadu::Store store(permascroll);
    store.setSystem(true);
    xanadu::initializeSystemStore(store, xanadu::SystemDocKind::Settings);
    auto head = store.primaryCurrentVersion();
    for (const auto &[key, value] : edits) {
      head = xanadu::setSetting(store, head, key, value);
    }
    store.repointCurrentVersion(head);
    fs::create_directories(directory);
    store.save(directory.string());
  }

  /// Runs build/@p program with @p args under the sandbox. @p addressSpaceKiB
  /// caps the child's address space (`ulimit -v`) when given.
  [[nodiscard]] Ran
  run(std::string_view program, const std::string &args,
      std::optional<std::uint64_t> addressSpaceKiB = std::nullopt,
      const std::string &stdinText                 = "") const {
    const auto binary = fs::current_path() / "build" / std::string{program};
    if (!fs::exists(binary)) return {-1, binary.string() + " not found"};
    const auto cache  = fs::current_path() / "build" / "xdg";
    const auto script = root_ / "run.sh";
    {
      std::ofstream out(script);
      out << "export XUZZ_CONFIG='" << (root_ / "config.tsv").string()
          << "' XDG_DATA_HOME='" << (root_ / "data").string()
          << "' XDG_CONFIG_HOME='" << (root_ / "xdg-config").string()
          << "' XDG_CACHE_HOME='" << (cache / "cache").string()
          << "' SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy "
             "LIBGL_ALWAYS_SOFTWARE=1\nunset XUDU_CONFIG\n";
      if (addressSpaceKiB) out << "ulimit -v " << *addressSpaceKiB << "\n";
      out << "exec " << binary.string() << " " << args << "\n";
    }
    std::string cmd = "sh '" + script.string() + "' 2>&1";
    if (!stdinText.empty()) {
      const auto input = root_ / "stdin.txt";
      std::ofstream(input) << stdinText;
      cmd += " < '" + input.string() + "'";
    } else {
      cmd += " < /dev/null";
    }
    FILE *pipe = popen(cmd.c_str(), "r");
    if (pipe == nullptr) return {-1, "popen failed: " + cmd};
    std::string out;
    char buffer[512];
    while (fgets(buffer, sizeof(buffer), pipe) != nullptr) out += buffer;
    const int status = pclose(pipe);
    return {WIFEXITED(status) ? WEXITSTATUS(status) : -1, out};
  }

  /// The `--show-limits` line of @p key, split on runs of spaces:
  /// {key, value, default, source...}.
  [[nodiscard]] static std::vector<std::string> rowOf(const std::string &output,
                                                      std::string_view key) {
    std::size_t at = 0;
    while (at < output.size()) {
      const auto end = output.find('\n', at);
      const auto line =
          output.substr(at, end == std::string::npos ? end : end - at);
      if (line.starts_with(key) && line.size() > key.size() &&
          line[key.size()] == ' ') {
        std::vector<std::string> fields;
        std::size_t i = 0;
        while (i < line.size()) {
          const auto begin = line.find_first_not_of(' ', i);
          if (begin == std::string::npos) break;
          auto stop = line.find("  ", begin);
          if (stop == std::string::npos) stop = line.size();
          fields.push_back(line.substr(begin, stop - begin));
          i = stop;
        }
        return fields;
      }
      if (end == std::string::npos) break;
      at = end + 1;
    }
    return {};
  }

  fs::path root_;
};

// -- discovery, for each of the ten programs ---------------------------------

TEST_F(StandaloneLimitsTest, EveryProgramPicksUpAValueFromTheAuthorsStore) {
  writeStore(settingsDir(), {{std::string{kDepthRow}, 600}});
  for (const auto &[name] : kPrograms) {
    const auto ran = run(name, "--show-limits");
    ASSERT_EQ(ran.exitCode, 0) << name << ": " << ran.output;
    const auto row = rowOf(ran.output, kDepthRow);
    ASSERT_EQ(row.size(), 4U) << name << ": " << ran.output;
    EXPECT_EQ(row[1], "600") << name;
    EXPECT_EQ(row[2], "128") << name;
    EXPECT_EQ(row[3], "store") << name;
    EXPECT_THAT(ran.output, HasSubstr(settingsDir().string())) << name;
  }
}

TEST_F(StandaloneLimitsTest, WithNoStoreEveryProgramRunsOnTheCompiledDefaults) {
  for (const auto &[name] : kPrograms) {
    const auto ran = run(name, "--show-limits");
    ASSERT_EQ(ran.exitCode, 0) << name << ": " << ran.output;
    const auto row = rowOf(ran.output, kDepthRow);
    ASSERT_EQ(row.size(), 4U) << name << ": " << ran.output;
    EXPECT_EQ(row[1], "128") << name;
    EXPECT_EQ(row[3], "default") << name;
    EXPECT_THAT(ran.output, Not(HasSubstr("warning"))) << name;
  }
  EXPECT_FALSE(fs::exists(settingsDir()))
      << "a program never creates the author's store";
}

// Card L7: the store, publication, swarm, identity and interaction rows are in
// every program's `--show-limits`, each with its compiled default.
TEST_F(StandaloneLimitsTest, ShowLimitsListsTheL7RowsWithTheirDefaults) {
  constexpr std::pair<std::string_view, std::string_view> kL7[]{
      {"store.session_container.max_package_bytes", "268435456"},
      {"store.piece_cache.max_bytes", "4194304"},
      {"publication.inbox.max_dependencies", "4096"},
      {"swarm.session.max_connections", "128"},
      {"swarm.bencode.max_depth", "128"},
      {"identity.hashcash.max_mint_iterations", "10000000"},
      {"identity.actor_queue.max_per_peer", "128"},
      {"link.alignment.max_candidates", "129"},
      {"ui.collaborator.lifetime_ms", "15000"},
  };
  for (const auto &[name] : kPrograms) {
    const auto ran = run(name, "--show-limits");
    ASSERT_EQ(ran.exitCode, 0) << name << ": " << ran.output;
    for (const auto &[key, value] : kL7) {
      const auto row = rowOf(ran.output, key);
      ASSERT_EQ(row.size(), 4U) << name << " " << key;
      EXPECT_EQ(row[1], value) << name << " " << key;
    }
  }
}

TEST_F(StandaloneLimitsTest, NoSettingsGivesTheCompiledDefaults) {
  writeStore(settingsDir(), {{std::string{kDepthRow}, 600}});
  for (const auto &[name] : kPrograms) {
    const auto ran = run(name, "--no-settings --show-limits");
    ASSERT_EQ(ran.exitCode, 0) << name << ": " << ran.output;
    const auto row = rowOf(ran.output, kDepthRow);
    ASSERT_EQ(row.size(), 4U) << name << ": " << ran.output;
    EXPECT_EQ(row[1], "128") << name;
    EXPECT_EQ(row[3], "default") << name;
    EXPECT_THAT(ran.output, HasSubstr("--no-settings")) << name;
  }
}

TEST_F(StandaloneLimitsTest, SettingsReadsThatStoreInsteadOfTheAuthors) {
  const auto other = root_ / "another-store";
  writeStore(settingsDir(), {{std::string{kDepthRow}, 600}});
  writeStore(other, {{std::string{kDepthRow}, 777}});
  for (const auto &[name] : kPrograms) {
    const auto ran =
        run(name, "--settings '" + other.string() + "' --show-limits");
    ASSERT_EQ(ran.exitCode, 0) << name << ": " << ran.output;
    const auto row = rowOf(ran.output, kDepthRow);
    ASSERT_EQ(row.size(), 4U) << name << ": " << ran.output;
    EXPECT_EQ(row[1], "777") << name;
    EXPECT_EQ(row[3], "store") << name;
  }
}

TEST_F(StandaloneLimitsTest, ASettingsPathWithNoStoreIsAnErrorNotADefault) {
  const auto missing = root_ / "nothing-here";
  for (const auto &[name] : kPrograms) {
    const auto ran =
        run(name, "--settings '" + missing.string() + "' --show-limits");
    EXPECT_EQ(ran.exitCode, xanadu::kLimitsRefusedExit) << name;
    EXPECT_THAT(ran.output, HasSubstr("--settings")) << name;
    EXPECT_THAT(ran.output, HasSubstr(missing.string())) << name;
  }
  EXPECT_FALSE(fs::exists(missing));
}

TEST_F(StandaloneLimitsTest, AnUnreadableAuthorsStoreWarnsOnceAndIsNotMoved) {
  fs::create_directories(settingsDir());
  std::ofstream(settingsDir() / "ops.nodes") << "not an operations segment";
  for (const auto &[name] : kPrograms) {
    const auto ran = run(name, "--show-limits");
    ASSERT_EQ(ran.exitCode, 0) << name << ": " << ran.output;
    EXPECT_THAT(ran.output, HasSubstr("warning: system://settings")) << name;
    const auto row = rowOf(ran.output, kDepthRow);
    ASSERT_EQ(row.size(), 4U) << name;
    EXPECT_EQ(row[1], "128") << name;
  }
  EXPECT_TRUE(fs::exists(settingsDir() / "ops.nodes"));
  EXPECT_FALSE(fs::exists(settingsDir().string() + ".unreadable"));
}

// -- --limit ------------------------------------------------------------------

TEST_F(StandaloneLimitsTest, LimitOverridesBothTheStoreAndTheDefault) {
  writeStore(settingsDir(), {{std::string{kDepthRow}, 600}});
  for (const auto &[name] : kPrograms) {
    // Over the store's 600.
    auto ran = run(name, "--limit vortex.frame.max_depth=700 --show-limits");
    ASSERT_EQ(ran.exitCode, 0) << name << ": " << ran.output;
    auto row = rowOf(ran.output, kDepthRow);
    ASSERT_EQ(row.size(), 4U) << name << ": " << ran.output;
    EXPECT_EQ(row[1], "700") << name;
    EXPECT_EQ(row[3], "command line") << name;
    // Over the compiled default, with no store read.
    ran = run(name, "--no-settings --limit vortex.frame.max_depth=900 "
                    "--limit vql.shape.max_depth=7 --show-limits");
    ASSERT_EQ(ran.exitCode, 0) << name << ": " << ran.output;
    row = rowOf(ran.output, kDepthRow);
    ASSERT_EQ(row.size(), 4U) << name;
    EXPECT_EQ(row[1], "900") << name;
    EXPECT_EQ(row[3], "command line") << name;
    EXPECT_EQ(rowOf(ran.output, "vql.shape.max_depth").at(1), "7")
        << name << " (the flag repeats)";
    // A row the command line did not name keeps its own source.
    EXPECT_EQ(rowOf(ran.output, "vql.path.max_steps").at(3), "default") << name;
  }
}

TEST_F(StandaloneLimitsTest, EveryProgramListsTheMeshRowsAndTakesAnOverride) {
  for (const auto &[name] : kPrograms) {
    auto ran = run(name, "--show-limits");
    ASSERT_EQ(ran.exitCode, 0) << name << ": " << ran.output;
    for (const std::string_view key :
         {"mesh.actor.max_actors", "mesh.host.max_requests",
          "mesh.job.max_queued", "mesh.transport.max_lane_queue",
          "mesh.syntax.max_bytes", "mesh.value.max_manifest_bytes",
          "mesh.result.max_items", "mesh.checkpoint.max_records",
          "mesh.lens.frontier_depth", "mesh.cli.max_run_seconds"}) {
      const auto row = rowOf(ran.output, key);
      ASSERT_EQ(row.size(), 4U) << name << " " << key << ": " << ran.output;
      EXPECT_EQ(row[3], "default") << name << " " << key;
    }
    ran = run(name, "--limit mesh.actor.max_actors=3 --show-limits");
    ASSERT_EQ(ran.exitCode, 0) << name << ": " << ran.output;
    const auto row = rowOf(ran.output, "mesh.actor.max_actors");
    ASSERT_EQ(row.size(), 4U) << name;
    EXPECT_EQ(row[1], "3") << name;
    EXPECT_EQ(row[3], "command line") << name;
  }
}

TEST_F(StandaloneLimitsTest, EveryProgramListsTheArenaAndQuotationRows) {
  for (const auto &[name] : kPrograms) {
    auto ran = run(name, "--show-limits");
    ASSERT_EQ(ran.exitCode, 0) << name << ": " << ran.output;
    for (const std::string_view key :
         {"arena.dimension_lookup.max_work", "arena.prefix.max_slots",
          "arena.runtime_object.max_root_relations", "arena.frontier.max_steps",
          "lens.sqlite.max_blob_bytes", "quotation.resolve.max_cells",
          "quotation.preview.max_op_bytes", "quotation.overlay.max_cells"}) {
      const auto row = rowOf(ran.output, key);
      ASSERT_EQ(row.size(), 4U) << name << " " << key << ": " << ran.output;
      EXPECT_EQ(row[3], "default") << name << " " << key;
    }
    ran = run(name, "--limit arena.prefix.max_slots=5 --show-limits");
    ASSERT_EQ(ran.exitCode, 0) << name << ": " << ran.output;
    const auto row = rowOf(ran.output, "arena.prefix.max_slots");
    ASSERT_EQ(row.size(), 4U) << name;
    EXPECT_EQ(row[1], "5") << name;
    EXPECT_EQ(row[3], "command line") << name;
  }
}

TEST_F(StandaloneLimitsTest,
       EveryProgramListsTheEvidenceRowsAndTakesAnOverride) {
  for (const auto &[name] : kPrograms) {
    auto ran = run(name, "--show-limits");
    ASSERT_EQ(ran.exitCode, 0) << name << ": " << ran.output;
    for (const std::string_view key :
         {"evidence.capture.max_rows", "evidence.effect.max_input_bytes",
          "evidence.communication.max_records", "evidence.mime.max_headers",
          "evidence.irc.max_line_bytes", "evidence.imap.max_messages",
          "evidence.smtp.max_message_bytes", "evidence.window.max_work",
          "evidence.query.max_join_output_pairs",
          "evidence.credential.max_lease_ms"}) {
      const auto row = rowOf(ran.output, key);
      ASSERT_EQ(row.size(), 4U) << name << " " << key << ": " << ran.output;
      EXPECT_EQ(row[3], "default") << name << " " << key;
    }
    ran = run(name, "--limit evidence.capture.max_rows=5 --show-limits");
    ASSERT_EQ(ran.exitCode, 0) << name << ": " << ran.output;
    const auto row = rowOf(ran.output, "evidence.capture.max_rows");
    ASSERT_EQ(row.size(), 4U) << name;
    EXPECT_EQ(row[1], "5") << name;
    EXPECT_EQ(row[3], "command line") << name;
  }
}

TEST_F(StandaloneLimitsTest, ABadKeyIsRefusedByName) {
  for (const auto &[name] : kPrograms) {
    const auto ran = run(name, "--limit vql.no.such_row=3 --show-limits");
    EXPECT_EQ(ran.exitCode, xanadu::kLimitsRefusedExit) << name;
    EXPECT_THAT(ran.output, HasSubstr("vql.no.such_row")) << name;
    EXPECT_THAT(ran.output, HasSubstr("there is no such limit")) << name;
    EXPECT_THAT(ran.output, Not(HasSubstr("source"))) << name << ": no table";
  }
}

TEST_F(StandaloneLimitsTest, AnOutOfRangeValueIsRefusedByName) {
  for (const auto &[name] : kPrograms) {
    // Below the range of one row, and above the 32 bits of another.
    for (const std::string limit :
         {"vortex.frame.max_depth=0", "vortex.frame.max_depth=-5",
          "vortex.abi.max_handles=5000000000"}) {
      const auto value = limit.substr(limit.find('=') + 1);
      const auto entry = xanadu::findLimit(limit.substr(0, limit.find('=')));
      ASSERT_TRUE(entry) << limit;
      const auto range = std::to_string(entry->get().min) + " to " +
                         std::to_string(entry->get().max);
      const auto ran = run(name, "--limit " + limit + " --show-limits");
      EXPECT_EQ(ran.exitCode, xanadu::kLimitsRefusedExit)
          << name << " " << limit;
      EXPECT_THAT(ran.output, HasSubstr("--limit " + limit + " refused: " +
                                        value + " is outside " + range))
          << name << " " << limit << ": " << ran.output;
    }
  }
}

TEST_F(StandaloneLimitsTest, ARealRowTakesARealOverrideAndShowsItExactly) {
  for (const auto &[name] : kPrograms) {
    const auto ran = run(
        name, "--limit vagent.epistemic.suspect_fraction=0.4 --show-limits");
    ASSERT_EQ(ran.exitCode, 0) << name << ": " << ran.output;
    const auto row = rowOf(ran.output, "vagent.epistemic.suspect_fraction");
    ASSERT_EQ(row.size(), 4U) << name << ": " << ran.output;
    EXPECT_EQ(row[1], "0.4") << name;
    EXPECT_EQ(row[2], "0.25") << name;
    EXPECT_EQ(row[3], "command line") << name;
  }
  // A real row accepts a whole number.
  const auto whole =
      run("vlace", "--limit vagent.epistemic.suspect_fraction=1 --show-limits");
  ASSERT_EQ(whole.exitCode, 0) << whole.output;
  EXPECT_EQ(rowOf(whole.output, "vagent.epistemic.suspect_fraction")[1], "1");
}

TEST_F(StandaloneLimitsTest, TheTypeRulesHoldOnTheCommandLine) {
  for (const std::string bad :
       {"vortex.frame.max_depth=1.5", "vortex.frame.max_depth=12abc",
        "vagent.epistemic.suspect_fraction=nan",
        "vagent.epistemic.suspect_fraction=inf",
        "vagent.epistemic.suspect_fraction=0.5x",
        "vagent.epistemic.suspect_fraction=0,5",
        "vagent.epistemic.suspect_fraction=1.5",
        "vagent.epistemic.suspect_fraction=0"}) {
    const auto ran = run("vlace", "--limit '" + bad + "' --show-limits");
    EXPECT_EQ(ran.exitCode, xanadu::kLimitsRefusedExit) << bad;
    EXPECT_THAT(ran.output, HasSubstr("--limit " + bad + " refused:")) << bad;
  }
  // The relation between rows still refuses, naming the row to move.
  const auto relation =
      run("vlace", "--limit vagent.epistemic.gate_suspect_fraction=0.9 "
                   "--show-limits");
  EXPECT_EQ(relation.exitCode, xanadu::kLimitsRefusedExit) << relation.output;
  EXPECT_THAT(relation.output,
              HasSubstr("vagent.epistemic.gate_fault_fraction"));
}

TEST_F(StandaloneLimitsTest,
       ASavedKeyNothingReadsIsWarnedAboutOnceWithoutItsValue) {
  xanadu::UserPermascroll::Config config;
  config.storageDir = permascrollDir();
  {
    auto permascroll = std::make_shared<xanadu::UserPermascroll>(config);
    xanadu::Store store(permascroll);
    store.setSystem(true);
    xanadu::initializeSystemStore(store, xanadu::SystemDocKind::Settings);
    auto head = store.primaryCurrentVersion();
    head      = xanadu::ensureSetting(
        store, head,
        xanadu::SettingSpec{
                 .name    = "vagent.epistemic_history",
                 .notes   = "left over from before the rename",
                 .schemas = {{.expectedTypes = {"integer"},
                              .defaultValues = {std::int64_t{31337}}}}});
    store.repointCurrentVersion(head);
    fs::create_directories(settingsDir());
    store.save(settingsDir().string());
  }
  const auto size = fs::file_size(settingsDir() / "ops.nodes");
  for (const auto &[name] : kPrograms) {
    const auto ran = run(name, "--show-limits");
    ASSERT_EQ(ran.exitCode, 0) << name << ": " << ran.output;
    const auto first = ran.output.find("vagent.epistemic_history");
    ASSERT_NE(first, std::string::npos) << name << ": " << ran.output;
    EXPECT_EQ(ran.output.find("vagent.epistemic_history", first + 1),
              std::string::npos)
        << name << " named it twice";
    EXPECT_THAT(ran.output, HasSubstr("which no limit or setting reads"));
    EXPECT_THAT(ran.output, Not(HasSubstr("31337")));
    EXPECT_THAT(ran.output, Not(HasSubstr("vagent.epistemic.history is")));
  }
  EXPECT_EQ(fs::file_size(settingsDir() / "ops.nodes"), size);
}

TEST_F(StandaloneLimitsTest, AMalformedLimitIsRefused) {
  for (const std::string bad :
       {"vortex.frame.max_depth", "=5", "vortex.frame.max_depth=deep",
        "vortex.frame.max_depth=", "vortex.frame.max_depth=12x"}) {
    const auto ran = run("vlace", "--limit '" + bad + "' --show-limits");
    EXPECT_EQ(ran.exitCode, xanadu::kLimitsRefusedExit) << bad;
    EXPECT_THAT(ran.output, HasSubstr("--limit " + bad + " refused:")) << bad;
  }
  const auto both = run("vlace", "--no-settings --settings /x --show-limits");
  EXPECT_EQ(both.exitCode, xanadu::kLimitsRefusedExit);
  EXPECT_THAT(both.output, HasSubstr("contradict"));
}

TEST_F(StandaloneLimitsTest,
       ShowLimitsListsEveryRowWithItsValueDefaultAndSource) {
  writeStore(settingsDir(), {{std::string{kCyclesRow}, 5000}});
  const auto ran = run("vlace", "--limit vql.path.max_steps=9 --show-limits");
  ASSERT_EQ(ran.exitCode, 0) << ran.output;
  EXPECT_THAT(ran.output, HasSubstr("limit"));
  EXPECT_THAT(ran.output, HasSubstr("value"));
  EXPECT_THAT(ran.output, HasSubstr("default"));
  EXPECT_THAT(ran.output, HasSubstr("source"));
  for (const auto &entry : xanadu::limitRegistry()) {
    EXPECT_FALSE(rowOf(ran.output, entry.key).empty()) << entry.key;
  }
  EXPECT_EQ(rowOf(ran.output, kCyclesRow),
            (std::vector<std::string>{std::string{kCyclesRow}, "5000",
                                      "10000000", "store"}));
  EXPECT_EQ(rowOf(ran.output, "vql.path.max_steps"),
            (std::vector<std::string>{"vql.path.max_steps", "9", "64",
                                      "command line"}));
  EXPECT_EQ(rowOf(ran.output, "vql.shape.max_depth").at(3), "default")
      << "a seeded store holds every row, so only a value that differs from "
         "the compiled default reads as the store's";
}

// -- the REPLs ---------------------------------------------------------------

TEST_F(StandaloneLimitsTest, EveryReplHasALimitsCommand) {
  writeStore(settingsDir(), {{std::string{kDepthRow}, 600}});
  struct Repl {
    std::string_view program;
    std::string input;
  };
  const Repl repls[]{{"vquery", ":limits\n:quit\n"},
                     {"vpl", ":limits\n:quit\n"},
                     {"vprolog", ":limits\n:quit\n"},
                     {"vlace", ":limits\n:quit\n"},
                     {"vicon", ":limits\n:quit\n"}};
  for (const auto &[program, input] : repls) {
    const auto ran =
        run(program, "--limit vql.path.max_steps=9", std::nullopt, input);
    EXPECT_EQ(ran.exitCode, 0) << program << ": " << ran.output;
    const auto depth = rowOf(ran.output, kDepthRow);
    ASSERT_EQ(depth.size(), 4U) << program << ": " << ran.output;
    EXPECT_EQ(depth[1], "600") << program;
    EXPECT_EQ(depth[3], "store") << program;
    EXPECT_EQ(rowOf(ran.output, "vql.path.max_steps").at(3), "command line")
        << program;
  }
}

TEST_F(StandaloneLimitsTest, AReplReadsAChangedStoreBeforeTheNextEvaluation) {
  const auto dir = root_ / "followed";
  writeStore(dir, {{std::string{kDepthRow}, 600}});
  std::ostringstream diagnostics;
  xanadu::UserPermascroll::Config config;
  config.storageDir = permascrollDir();
  auto opened       = xanadu::ProgramLimits::open(
      {.settingsPath = dir.string(), .overrides = {"vql.path.max_steps=9"}},
      diagnostics, std::make_shared<xanadu::UserPermascroll>(config));
  ASSERT_TRUE(opened) << opened.error();
  EXPECT_EQ(opened->get().frame.maxDepth, 600U);
  EXPECT_FALSE(opened->refresh()) << "an unchanged store is not read again";

  std::this_thread::sleep_for(std::chrono::milliseconds{20});
  writeStore(dir, {{std::string{kDepthRow}, 321}});
  EXPECT_TRUE(opened->refresh());
  EXPECT_EQ(opened->get().frame.maxDepth, 321U);
  EXPECT_EQ(opened->get().shape.maxPathSteps, 9U)
      << "the command line still wins after a re-read";
  EXPECT_FALSE(opened->refresh());
  EXPECT_EQ(diagnostics.str(), "");
}

// -- behaviour: the value reaches the engine and the stop names the row -------

/// sum(n) = n + sum(n - 1) through `$self`: one frame per level.
std::string vqlSum(const int n) {
  return "let $f := \\($n) { if $n > 0 return ($n + $self($n + -1)) else "
         "return (0) }; return $f(" +
         std::to_string(n) + ")";
}

TEST_F(StandaloneLimitsTest,
       VqueryMeetsTheStopWhereTheStoreSaysAndNamesTheRow) {
  const auto query = " --headless --format cells -e '" + vqlSum(200) + "'";
  auto ran         = run("vquery", query);
  EXPECT_NE(ran.exitCode, 0) << ran.output;
  EXPECT_THAT(ran.output, HasSubstr("activation frame depth limit exceeded"));
  EXPECT_THAT(ran.output,
              HasSubstr("(vortex.frame.max_depth = 128; raise it with --limit "
                        "or in system://settings)"));

  writeStore(settingsDir(), {{std::string{kDepthRow}, 600}});
  ran = run("vquery", query);
  EXPECT_EQ(ran.exitCode, 0) << ran.output;
  EXPECT_THAT(ran.output, Not(HasSubstr("depth limit exceeded")));

  // The command line wins over the store.
  ran = run("vquery", "--limit vortex.frame.max_depth=100" + query);
  EXPECT_NE(ran.exitCode, 0) << ran.output;
  EXPECT_THAT(ran.output, HasSubstr("(vortex.frame.max_depth = 100;"));
}

TEST_F(StandaloneLimitsTest, VlaceMeetsTheStopWhereTheStoreSaysAndNamesTheRow) {
  // A non-tail recursion 600 deep: past the 512 frames of vlace's own row
  // (`vlace.eval.max_depth`), inside the 700 the store raises it to.
  const std::string program =
      "-e 'letrec sum = fn n => if n == 0 then 0 else n + sum (n - 1) in sum "
      "600'";
  auto ran = run("vlace", program);
  EXPECT_NE(ran.exitCode, 0) << ran.output;
  EXPECT_THAT(ran.output, HasSubstr("activation frame depth limit exceeded"));
  EXPECT_THAT(ran.output, HasSubstr("(vlace.eval.max_depth = 512; raise it"));

  writeStore(settingsDir(), {{"vlace.eval.max_depth", 700}});
  ran = run("vlace", program);
  EXPECT_EQ(ran.exitCode, 0) << ran.output;
  EXPECT_THAT(ran.output, HasSubstr("180300"));

  ran = run("vlace", "--no-settings " + program);
  EXPECT_NE(ran.exitCode, 0) << "--no-settings is the default again";

  ran = run("vlace", "--limit vlace.eval.max_depth=2000 " + program);
  EXPECT_EQ(ran.exitCode, 0) << ran.output;
}

TEST_F(StandaloneLimitsTest,
       VprologMeetsTheCycleBudgetTheStoreSetsAndNamesTheRow) {
  const auto file = root_ / "count.pl";
  std::ofstream(file) << "count(0).\n"
                         "count(N) :- N > 0, M is N-1, count(M).\n";
  const std::string query = "'" + file.string() + "' -e 'count(3000).'";
  auto ran                = run("vprolog", query);
  EXPECT_EQ(ran.exitCode, 0) << ran.output;
  EXPECT_THAT(ran.output, HasSubstr("true."));

  writeStore(settingsDir(), {{std::string{kCyclesRow}, 1000}});
  ran = run("vprolog", query);
  EXPECT_NE(ran.exitCode, 0) << ran.output;
  EXPECT_THAT(ran.output, HasSubstr("exceeded its cycle budget of 1000"));
  EXPECT_THAT(ran.output, HasSubstr("(vortex.logic.max_cycles = 1000; raise it "
                                    "with --limit or in system://settings)"));

  ran = run("vprolog", "--limit vortex.logic.max_cycles=10000000 " + query);
  EXPECT_EQ(ran.exitCode, 0)
      << "the command line wins over the store: " << ran.output;
}

// -- the reservation fallback under RLIMIT_AS --------------------------------

/// An address space the 8 GiB reservation of an operations spool cannot fit
/// in, and a program (a few hundred MiB of mappings) still can.
constexpr std::uint64_t kAddressSpaceKiB = 3ULL * 1024 * 1024;

TEST_F(StandaloneLimitsTest,
       AStoreIsStillReadWhereTheEightGiBReservationCannotSucceed) {
  ASSERT_GT(xanadu::defaultOpsReservation, kAddressSpaceKiB * 1024)
      << "the limit under test must be below the reservation";
  writeStore(settingsDir(), {{std::string{kDepthRow}, 600}});
  for (const std::string_view name : {"vlace", "vquery"}) {
    // The control: the program itself runs in that address space.
    const auto bare =
        run(name, "--no-settings --show-limits", kAddressSpaceKiB);
    ASSERT_EQ(bare.exitCode, 0) << name << ": " << bare.output;

    const auto ran = run(name, "--show-limits", kAddressSpaceKiB);
    ASSERT_EQ(ran.exitCode, 0) << name << ": " << ran.output;
    EXPECT_THAT(ran.output, Not(HasSubstr("warning"))) << name;
    const auto row = rowOf(ran.output, kDepthRow);
    ASSERT_EQ(row.size(), 4U) << name << ": " << ran.output;
    EXPECT_EQ(row[1], "600") << name;
    EXPECT_EQ(row[3], "store") << name;
  }
}

// Card L2: `--limit` reaches the run-cycle row of each language, and the
// refusal names that row from the stop's data.
TEST_F(StandaloneLimitsTest, ALimitFlagBitesTheRunCycleRowOfEachLanguage) {
  const std::string loop = (root_ / "loop.pl").string();
  std::ofstream(loop) << "loop :- loop.\n";
  const std::string count =
      "'letrec count = fn n => if n == 0 then 0 else 1 + count (n - 1) in "
      "count 100'";
  struct Case {
    std::string_view program;
    std::string args;
    std::string_view row;
  };
  const Case cases[]{
      {"vquery",
       "--no-settings --headless --limit vql.run.max_cycles=3 -e "
       "'let $f := \\($n) { if $n > 0 return ($n + $self($n + -1)) else "
       "return (0) }; return $f(20)'",
       "vql.run.max_cycles"},
      {"vpl",
       "--no-settings --headless --limit vpl.run.max_cycles=1 -e '1 + 2 + 3'",
       "vpl.run.max_cycles"},
      {"vlace",
       "--no-settings --headless --no-typecheck --limit "
       "vlace.run.max_cycles=20 -e " +
           count,
       "vlace.run.max_cycles"},
      {"vprolog",
       "--no-settings --headless --limit vortex.logic.max_cycles=1000 " + loop +
           " -e 'loop.'",
       "vortex.logic.max_cycles"},
  };
  for (const auto &c : cases) {
    const auto ran = run(c.program, c.args);
    EXPECT_THAT(ran.output, HasSubstr(std::string{c.row} + " = "))
        << c.program << ": " << ran.output;
    EXPECT_THAT(ran.output, HasSubstr("raise it with --limit")) << c.program;
  }
}

TEST_F(StandaloneLimitsTest, VlaceDepthIsItsOwnRowAndCanBeLoweredBelow512) {
  const auto ran = run(
      "vlace",
      "--no-settings --headless --no-typecheck --limit vlace.eval.max_depth=20 "
      "-e 'letrec count = fn n => if n == 0 then 0 else 1 + count (n - 1) in "
      "count 100'");
  EXPECT_THAT(ran.output, HasSubstr("vlace.eval.max_depth = 20")) << ran.output;
  const auto fine = run(
      "vlace",
      "--no-settings --headless --no-typecheck -e 'letrec count = fn n => if n "
      "== 0 then 0 else 1 + count (n - 1) in count 100'");
  EXPECT_EQ(fine.exitCode, 0) << fine.output;
  EXPECT_THAT(fine.output, HasSubstr("100"));
}

} // namespace
