/**
 * @file lens_repl_test.cpp
 * @brief LensRepl: the ":lens" surface every Vortex frontend shares --
 *        open/mount/unmount/next/commit/close over openLensUri, with
 *        the meta: fold a frontend binds itself.
 */
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include <unistd.h>

#include <gtest/gtest.h>

#include "../support/scratch_dir.hpp"
#include "common/xanadu/zigzag/lens_repl.hpp"

namespace {

namespace fs = std::filesystem;
using zigzag::LensRepl;

struct LensReplFixture {
  fs::path dir;
  LensReplFixture() {
    dir = test_support::scratchRoot() /
          ("lens-repl-" + std::to_string(::getpid()));
    fs::remove_all(dir);
    fs::create_directories(dir / "repo");
    run("git init -q -b main " + (dir / "repo").string());
    run("git -C " + (dir / "repo").string() +
        " config user.email t@t && "
        "git -C " +
        (dir / "repo").string() + " config user.name t");
    run("git -C " + (dir / "repo").string() + " commit -q --allow-empty -m c1");
    {
      std::ofstream f(dir / "cfg.json");
      f << "{\"a\":1}\n";
    }
  }
  ~LensReplFixture() { fs::remove_all(dir); }
  static void run(const std::string &cmd) {
    EXPECT_EQ(::system(cmd.c_str()), 0) << cmd;
  }
};

TEST(LensReplTest, HandlesOnlyItsOwnPrefix) {
  EXPECT_TRUE(LensRepl::handles(":lens"));
  EXPECT_TRUE(LensRepl::handles(":lens /tmp"));
  EXPECT_FALSE(LensRepl::handles(":lenses"));
  EXPECT_FALSE(LensRepl::handles("lens"));
  EXPECT_FALSE(LensRepl::handles(":quit"));
}

TEST(LensReplTest, OpenPrintsTheTreeWithKeysAndCloseClears) {
  LensReplFixture fix;
  LensRepl repl;
  std::ostringstream out;
  const auto opened = repl.run(":lens " + fix.dir.string(), out);
  EXPECT_TRUE(opened.succeeded());
  EXPECT_TRUE(opened.cellCount.has_value());
  EXPECT_EQ(opened.exitStatus(), 0);
  EXPECT_NE(out.str().find("cells,"), std::string::npos);
  EXPECT_NE(out.str().find("repo  [dir"), std::string::npos);
  EXPECT_NE(out.str().find("fs:"), std::string::npos) << "keys shown";

  out.str("");
  EXPECT_TRUE(repl.run(":lens close", out).succeeded());
  out.str("");
  repl.run(":lens", out);
  EXPECT_NE(out.str().find("nothing open"), std::string::npos);
}

TEST(LensReplTest, MountAndUnmountRoundTripThroughAFileBrowser) {
  LensReplFixture fix;
  LensRepl repl;
  std::ostringstream out;
  repl.run(":lens " + fix.dir.string(), out);
  // The repo row prints its basename and its fs: key on the same line.
  const auto repoAt = out.str().find("repo  [dir");
  ASSERT_NE(repoAt, std::string::npos);
  const auto fsKey = out.str().find("fs:", repoAt);
  ASSERT_NE(fsKey, std::string::npos);
  const auto key = out.str().substr(fsKey, out.str().find('\n', fsKey) - fsKey);
  const auto end = key.find_last_not_of(" ");
  const auto trimmed = key.substr(0, end + 1);

  out.str("");
  repl.run(":lens mount " + trimmed, out);
  EXPECT_NE(out.str().find("git.repo"), std::string::npos) << out.str();

  out.str("");
  repl.run(":lens unmount " + trimmed, out);
  EXPECT_EQ(out.str().find("git.repo"), std::string::npos);
  EXPECT_EQ(out.str().find("unmount refused"), std::string::npos);
}

TEST(LensReplTest, BadUriRefusesWithoutLosingTheSession) {
  LensReplFixture fix;
  LensRepl repl;
  std::ostringstream out;
  repl.run(":lens " + fix.dir.string(), out);
  out.str("");
  repl.run(":lens sql://nonsense::", out);
  // A refused open reports; the earlier session is untouched.
  out.str("");
  repl.run(":lens", out);
  EXPECT_NE(out.str().find("cells,"), std::string::npos);
}

TEST(LensReplTest, RefusalIsTypedAndExitStatusFollowsIt) {
  LensRepl repl;
  std::ostringstream out;
  const auto refused = repl.run(":lens sql://nonsense::", out);
  EXPECT_FALSE(refused.succeeded());
  ASSERT_TRUE(refused.refusal.has_value());
  EXPECT_FALSE(refused.cellCount.has_value());
  EXPECT_EQ(refused.exitStatus(), 1);
}

TEST(LensReplTest, MetaWithoutAStoreRefuses) {
  LensRepl repl;
  std::ostringstream out;
  const auto refused = repl.run(":lens meta:x", out);
  EXPECT_FALSE(refused.succeeded());
  EXPECT_EQ(refused.exitStatus(), 1);
}

TEST(LensReplTest, ReplyTextContainingCellsDoesNotDecideTheOutcome) {
  LensRepl repl;
  std::ostringstream out;
  // The refusal echoes the URI, so the reply contains the old marker.
  const auto refused = repl.run(":lens sql://x -> 9 cells, 1 root(s)::", out);
  EXPECT_NE(out.str().find(" cells,"), std::string::npos);
  EXPECT_FALSE(refused.succeeded());
  EXPECT_EQ(refused.exitStatus(), 1);
}

TEST(LensReplTest, InformationalRepliesAreNotRefusals) {
  LensRepl repl;
  std::ostringstream out;
  const auto idle = repl.run(":lens", out);
  EXPECT_TRUE(idle.succeeded());
  EXPECT_FALSE(idle.cellCount.has_value());
  EXPECT_EQ(idle.exitStatus(), 1) << "nothing was projected";
}

TEST(LensReplTest, ProjectionCountMatchesTheTreeHeader) {
  LensReplFixture fix;
  LensRepl repl;
  std::ostringstream out;
  const auto opened = repl.run(":lens " + fix.dir.string(), out);
  ASSERT_TRUE(opened.cellCount.has_value());
  EXPECT_NE(
      out.str().find("-> " + std::to_string(*opened.cellCount) + " cells,"),
      std::string::npos);
}

} // namespace
