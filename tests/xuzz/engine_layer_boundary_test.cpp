/**
 * @file engine_layer_boundary_test.cpp
 * @brief The engine directory includes nothing from the UI or the program.
 *
 * AGENTS.md: apps/common/xanadu/ never includes apps/common/ui/ or apps/xuzz/,
 * and the Vortex core never includes a source front end.
 * The rule is checked here against the source tree so a new include edge is a
 * red test rather than a review comment.
 */
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

fs::path repoRoot() {
  return fs::path(__FILE__).parent_path().parent_path().parent_path();
}

// Resolves a quoted include the way the compiler does for this tree: first
// beside the including file, then against apps/ (the -I root every
// "common/..." include goes through).
std::optional<fs::path> resolveInclude(const fs::path &includer,
                                       const std::string &name) {
  for (const auto &base : {includer.parent_path(), repoRoot() / "apps"}) {
    const auto candidate = base / name;
    if (fs::exists(candidate)) return fs::weakly_canonical(candidate);
  }
  return std::nullopt;
}

bool isUnder(const fs::path &path, const fs::path &dir) {
  const auto rel = path.lexically_relative(dir);
  return !rel.empty() && *rel.begin() != "..";
}

TEST(EngineLayerBoundaryTest, TheEngineIncludesNoUiOrProgramHeader) {
  const auto engine = repoRoot() / "apps/common/xanadu";
  ASSERT_TRUE(fs::exists(engine)) << engine;
  const auto ui   = fs::weakly_canonical(repoRoot() / "apps/common/ui");
  const auto xuzz = fs::weakly_canonical(repoRoot() / "apps/xuzz");
  const std::regex quoted(R"re(^\s*#\s*include\s*"([^"]+)")re");
  std::vector<std::string> violations;
  std::size_t scanned = 0;
  for (const auto &entry : fs::recursive_directory_iterator(engine)) {
    const auto ext = entry.path().extension();
    if (ext != ".cpp" && ext != ".hpp" && ext != ".h") continue;
    ++scanned;
    std::ifstream in(entry.path());
    std::string line;
    while (std::getline(in, line)) {
      std::smatch match;
      if (!std::regex_search(line, match, quoted)) continue;
      const auto resolved = resolveInclude(entry.path(), match[1].str());
      if (resolved && (isUnder(*resolved, ui) || isUnder(*resolved, xuzz)))
        violations.push_back(entry.path().lexically_relative(engine).string() +
                             " includes " + match[1].str());
    }
  }
  EXPECT_GT(scanned, 0U);
  for (const auto &violation : violations) ADD_FAILURE() << violation;
}

TEST(EngineLayerBoundaryTest, TheVortexCoreIncludesNoFrontEndHeader) {
  // The VM, the stdlib and the mesh core name no source language: frontends
  // reach them through installed seams (the contract executor, §7.9; the mesh
  // source routes, §13.4). design/vortex-module-abi.md leaves no exception.
  const auto vortex = repoRoot() / "apps/common/xanadu/vortex";
  ASSERT_TRUE(fs::exists(vortex)) << vortex;
  std::vector<fs::path> frontends;
  for (const auto *name : {"vql", "vpl", "vlace", "vicon", "vagent", "vprolog"})
    frontends.push_back(
        fs::weakly_canonical(repoRoot() / "apps/common/xanadu" / name));
  const std::set<std::string> allowed{};
  const std::regex quoted(R"re(^\s*#\s*include\s*"([^"]+)")re");
  std::vector<std::string> violations;
  std::size_t scanned = 0;
  for (const auto &entry : fs::recursive_directory_iterator(vortex)) {
    const auto ext = entry.path().extension();
    if (ext != ".cpp" && ext != ".hpp" && ext != ".h") continue;
    ++scanned;
    const auto name = entry.path().lexically_relative(vortex).string();
    std::ifstream in(entry.path());
    std::string line;
    while (std::getline(in, line)) {
      std::smatch match;
      if (!std::regex_search(line, match, quoted)) continue;
      const auto resolved = resolveInclude(entry.path(), match[1].str());
      if (!resolved) continue;
      for (const auto &frontend : frontends)
        if (isUnder(*resolved, frontend) && !allowed.contains(name))
          violations.push_back(name + " includes " + match[1].str());
    }
  }
  EXPECT_GT(scanned, 0U);
  for (const auto &violation : violations) ADD_FAILURE() << violation;
}

TEST(EngineLayerBoundaryTest, VortexHostLivesWithTheUiCompositionLayer) {
  // VortexHost composes the VQL, VPL and vprolog front ends and installs the
  // UI modules, so it sits above the engine (design/vortex-module-abi.md
  // §13.4).
  EXPECT_TRUE(fs::exists(repoRoot() / "apps/common/ui/vortex_host.hpp"));
  EXPECT_TRUE(fs::exists(repoRoot() / "apps/common/ui/vortex_host.cpp"));
}

} // namespace
