// V1d: Vlog::unify is the only unifier vagent has. This is a source scan, not
// a behaviour test, because the failure it guards against is a second
// structural term walk quietly reappearing beside it (the retired
// unifyCollect, beliefTermEquals and varOrder were three of them).
//
// The rules, applied to apps/common/xanadu/vagent/ with comments stripped:
//   1. None of the retired walkers' names appears.
//   2. `.unify(` is called only where a Vlog unification is intended: the
//      matcher in meta.cpp and the shared-name binding in marshal.hpp.
//   3. `termArgs(`, `argumentsOf(` and `fieldNameOf(` (the readers that give a
//      term's arguments one by one, which is what a hand-written walk is built
//      from) are used only at the listed reader sites, with at most the
//      listed count per file. A new site is a deliberate edit of this table.
//   4. No two-cell recursive walker: a `std::function<bool(CellRef, CellRef)>`
//      (or void) is what the old lambdas were.
// Rules 3 and 4 are narrow on purpose: comparing two cells' names, or reading
// one term's arguments to build a message, is not a unifier.

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <regex>
#include <string>

namespace {

namespace fs = std::filesystem;

fs::path vagentDir() {
  return fs::path{__FILE__}.parent_path().parent_path().parent_path() /
         "apps/common/xanadu/vagent";
}

std::string withoutComments(const std::string &text) {
  std::string out;
  out.reserve(text.size());
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (text.compare(i, 2, "//") == 0) {
      while (i < text.size() && text[i] != '\n') ++i;
      out += '\n';
    } else if (text.compare(i, 2, "/*") == 0) {
      const auto end = text.find("*/", i + 2);
      i              = end == std::string::npos ? text.size() : end + 1;
    } else {
      out += text[i];
    }
  }
  return out;
}

std::size_t count(const std::string &text, const std::regex &pattern) {
  return static_cast<std::size_t>(
      std::distance(std::sregex_iterator(text.begin(), text.end(), pattern),
                    std::sregex_iterator()));
}

std::map<std::string, std::string> sources() {
  std::map<std::string, std::string> out;
  for (const auto &entry : fs::directory_iterator(vagentDir())) {
    const auto ext = entry.path().extension();
    if (ext != ".cpp" && ext != ".hpp") continue;
    std::ifstream in{entry.path()};
    out[entry.path().filename().string()] =
        withoutComments(std::string{std::istreambuf_iterator<char>{in}, {}});
  }
  return out;
}

} // namespace

TEST(VagentUnifierGuardTest, TheSourceTreeIsFound) {
  EXPECT_GT(sources().size(), 10u) << vagentDir();
}

TEST(VagentUnifierGuardTest, RetiredWalkersAreGone) {
  const std::regex retired{
      R"(\b(unifyCollect|termUnifies|beliefTermEquals|varOrder|termEquals)\b)"};
  for (const auto &[file, text] : sources())
    EXPECT_EQ(count(text, retired), 0u) << file;
}

TEST(VagentUnifierGuardTest, UnifyIsCalledOnlyWhereAVlogUnificationIsIntended) {
  const std::map<std::string, std::size_t> allowed{{"meta.cpp", 2},
                                                   {"marshal.hpp", 1}};
  const std::regex call{R"(\.unify\()"};
  for (const auto &[file, text] : sources()) {
    const auto it = allowed.find(file);
    EXPECT_LE(count(text, call), it == allowed.end() ? 0u : it->second) << file;
  }
}

TEST(VagentUnifierGuardTest, ArgumentReadersAreUsedOnlyAtTheListedSites) {
  // argument-by-argument readers: wire payload read, the host-verb argument
  // values, the belief trigger's bound values, the key arguments of a new and
  // of a held fact, a list's cons cells, and the readers' own header.
  const std::map<std::string, std::size_t> allowed{{"adapter.cpp", 1},
                                                   {"executor.cpp", 2},
                                                   {"meta.cpp", 2},
                                                   {"staged_driver.cpp", 2},
                                                   {"term_args.hpp", 5}};
  const std::regex reader{R"(\b(termArgs|argumentsOf|fieldNameOf)\()"};
  for (const auto &[file, text] : sources()) {
    const auto it = allowed.find(file);
    EXPECT_LE(count(text, reader), it == allowed.end() ? 0u : it->second)
        << file;
  }
}

TEST(VagentUnifierGuardTest, NoTwoCellRecursiveWalker) {
  const std::regex walker{
      R"(std::function<\s*(bool|void)\s*\(\s*(zigzag::)?CellRef\s*,\s*(zigzag::)?CellRef\s*\)\s*>)"};
  for (const auto &[file, text] : sources())
    EXPECT_EQ(count(text, walker), 0u) << file;
}
