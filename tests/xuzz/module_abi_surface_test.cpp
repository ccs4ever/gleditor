/**
 * @file module_abi_surface_test.cpp
 * @brief The consumer header of the module ABI names no engine type and
 *        includes no engine header (vortex-module-abi.md §7.1, §15 OAF-11).
 */
#include <gtest/gtest.h>

#include <fstream>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

namespace {

/// The header's text with comments and string literals removed, so a word in
/// a comment that explains what the header does not name is not a use.
std::string codeOf(const std::string &path) {
  std::ifstream in(path);
  EXPECT_TRUE(in.good()) << "cannot read " << path;
  std::stringstream text;
  text << in.rdbuf();
  const std::string source = text.str();
  std::string code;
  for (std::size_t at = 0; at < source.size();) {
    if (source.compare(at, 2, "//") == 0) {
      at = source.find('\n', at);
      if (at == std::string::npos) break;
    } else if (source.compare(at, 2, "/*") == 0) {
      at = source.find("*/", at);
      if (at == std::string::npos) break;
      at += 2;
    } else if (source[at] == '"') {
      const auto close = source.find('"', at + 1);
      code += "\"\"";
      at = close == std::string::npos ? source.size() : close + 1;
    } else {
      code += source[at++];
    }
  }
  return code;
}

TEST(ModuleAbiSurfaceTest, TheConsumerHeaderNamesNoEngineType) {
  const auto code = codeOf("apps/common/xanadu/vortex/module_abi.hpp");
  // "Store" is not banned: ext.capabilities (OAF-36) mints its own
  // ScopeKind::Store and StoreScope, a structured scope naming the host's
  // own name for a store (a std::string field), unrelated to the engine's
  // xanadu::Store, which this header still never names.
  for (const char *word :
       {"CellRef", "DimRef", "VortexVM", "VortexCore", "ArenaManifold",
        "CompactOpNode", "WorkerContext", "ExecutionResult"}) {
    const std::regex use{std::string{"\\b"} + word + "\\b"};
    EXPECT_FALSE(std::regex_search(code, use))
        << "module_abi.hpp names " << word;
  }
}

TEST(ModuleAbiSurfaceTest, TheConsumerHeaderIncludesOnlyItsThreeHeaders) {
  std::ifstream in("apps/common/xanadu/vortex/module_abi.hpp");
  ASSERT_TRUE(in.good());
  const std::vector<std::string> allowed{
      "common/xanadu/vortex/fault_kind.hpp",
      "common/xanadu/vortex/predicate_key.hpp",
      "common/xanadu/vortex/runtime_limits.hpp"};
  const std::regex quoted{R"re(^\s*#\s*include\s+"([^"]+)")re"};
  std::string line;
  std::vector<std::string> found;
  while (std::getline(in, line)) {
    std::smatch match;
    if (std::regex_search(line, match, quoted)) found.push_back(match[1]);
  }
  EXPECT_EQ(found, allowed);
  // Each of the three is itself free of the engine header.
  for (const auto &header : allowed) {
    const auto code = codeOf("apps/" + header);
    EXPECT_EQ(code.find("vortex_core.hpp"), std::string::npos) << header;
    EXPECT_EQ(code.find("logic_compile.hpp"), std::string::npos) << header;
    EXPECT_EQ(code.find("arena_manifold.hpp"), std::string::npos) << header;
  }
}

} // namespace
