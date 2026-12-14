/**
 * @file engine_layer_boundary_test.cpp
 * @brief The engine directory includes nothing from the UI or the program.
 *
 * AGENTS.md: apps/common/xanadu/ never includes apps/common/ui/ or apps/xuzz/,
 * and the Vortex core never includes a source front end. The module ABI's
 * deletions stay deleted (design/vortex-module-abi.md §13.1, §15 OAF-10): no
 * source names the old module API, and the opcode table names no source
 * language beyond the two VQL-owned rows U-Q1 keeps. The consumer header's
 * three includes are checked in module_abi_surface_test.cpp.
 * The rules are checked here against the source tree so a new include edge or
 * a returning name is a red test rather than a review comment.
 */
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <optional>
#include <regex>
#include <set>
#include <sstream>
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

bool isSource(const fs::path &path) {
  const auto ext = path.extension();
  return ext == ".cpp" || ext == ".hpp" || ext == ".h";
}

std::string textOf(const fs::path &path) {
  std::ifstream in(path);
  std::stringstream text;
  text << in.rdbuf();
  return text.str();
}

/// @p source with comments removed, so a comment that explains what the code
/// no longer has is not a use.
std::string withoutComments(const std::string &source) {
  std::string code;
  for (std::size_t at = 0; at < source.size();) {
    if (source.compare(at, 2, "//") == 0) {
      at = source.find('\n', at);
      if (at == std::string::npos) break;
    } else if (source.compare(at, 2, "/*") == 0) {
      at = source.find("*/", at);
      if (at == std::string::npos) break;
      at += 2;
    } else {
      code += source[at++];
    }
  }
  return code;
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

TEST(EngineLayerBoundaryTest, NoSourceNamesADeletedModuleSymbol) {
  // OAF-15 and OAF-17 deleted these; a grep over every tree that holds code
  // finds none of them, comments included. This file spells them, so it is
  // the one file left out.
  const std::regex deleted(
      R"re(\b(findModule|getOrCreateModule|exportSymbol|targetLibrary|)re"
      R"re(rawCallRefusal)\b|VortexStdLib::(resolve|has|call)\b)re");
  const auto self = fs::weakly_canonical(fs::path(__FILE__));
  std::vector<std::string> violations;
  std::size_t scanned = 0;
  for (const auto *tree : {"apps", "src", "include", "tests", "tools"}) {
    const auto root = repoRoot() / tree;
    if (!fs::exists(root)) continue;
    for (const auto &entry : fs::recursive_directory_iterator(root)) {
      if (!entry.is_regular_file() || !isSource(entry.path())) continue;
      if (fs::weakly_canonical(entry.path()) == self) continue;
      ++scanned;
      std::ifstream in(entry.path());
      std::string line;
      for (std::size_t number = 1; std::getline(in, line); ++number) {
        std::smatch match;
        if (std::regex_search(line, match, deleted))
          violations.push_back(
              entry.path().lexically_relative(repoRoot()).string() + ":" +
              std::to_string(number) + " names " + match[0].str());
      }
    }
  }
  EXPECT_GT(scanned, 0U);
  for (const auto &violation : violations) ADD_FAILURE() << violation;

  // The first-match resolver and the raw call are gone from the class, not
  // only renamed at their callers: VortexStdLib declares no member of those
  // names.
  const auto code = withoutComments(
      textOf(repoRoot() / "apps/common/xanadu/vortex/vortex_stdlib.hpp"));
  const auto begin = code.find("class VortexStdLib {");
  ASSERT_NE(begin, std::string::npos);
  const auto end = code.find("\n};", begin);
  ASSERT_NE(end, std::string::npos);
  const std::string body = code.substr(begin, end - begin);
  const std::regex member(R"re(\b(resolve|has|call)\s*\()re");
  std::smatch found;
  EXPECT_FALSE(std::regex_search(body, found, member))
      << "VortexStdLib declares " << found[0].str();
}

TEST(EngineLayerBoundaryTest, TheOpcodeTableNamesNoSourceLanguage) {
  // OAF-1 renamed the VQL-named rows that are not VQL policy; U-Q1 keeps 58
  // and 65 VQL-owned until a cheaper extraction exists. Every other
  // enumerator, table identifier and family is language-neutral.
  const std::set<std::string> kept{"VqlCompare", "VqlAdd"};
  const std::regex frontend(
      R"re(^(Vql|VQL|Vpl|VPL|Vagent|VAgent|Vicon|Vprolog|Prolog|Vlace|VLACE))re");
  const auto vortex = repoRoot() / "apps/common/xanadu/vortex";

  const auto kinds = withoutComments(textOf(vortex / "opcode_kind.hpp"));
  const auto open  = kinds.find("enum class OpcodeKind");
  ASSERT_NE(open, std::string::npos);
  const auto body = kinds.substr(open, kinds.find("};", open) - open);
  const std::regex enumerator(R"re(\b([A-Z][A-Za-z0-9]*)\s*,)re");
  std::set<std::string> named;
  for (auto it = std::sregex_iterator(body.begin(), body.end(), enumerator);
       it != std::sregex_iterator(); ++it)
    named.insert((*it)[1].str());
  EXPECT_GT(named.size(), 100U) << "the enum was not read";

  const auto table = withoutComments(textOf(vortex / "opcode_table.hpp"));
  const std::regex identifier(R"re(\.identifier\s*=\s*"([^"]+)")re");
  std::size_t identifiers = 0;
  for (auto it = std::sregex_iterator(table.begin(), table.end(), identifier);
       it != std::sregex_iterator(); ++it, ++identifiers)
    named.insert((*it)[1].str());
  EXPECT_GT(identifiers, 100U) << "the table was not read";
  const auto family = table.find("enum class Family");
  ASSERT_NE(family, std::string::npos);
  const auto families = table.substr(family, table.find("};", family) - family);
  for (auto it =
           std::sregex_iterator(families.begin(), families.end(), enumerator);
       it != std::sregex_iterator(); ++it)
    named.insert((*it)[1].str());

  for (const auto &name : named)
    if (std::regex_search(name, frontend) && !kept.contains(name))
      ADD_FAILURE() << "the opcode table names " << name;
  for (const auto &name : kept)
    EXPECT_TRUE(named.contains(name)) << name << " is gone: update U-Q1";
}

} // namespace
