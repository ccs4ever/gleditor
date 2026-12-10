#include "scratch_dir.hpp"

#include <gtest/gtest.h>

#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

namespace test_support {
namespace {

namespace fs = std::filesystem;

constexpr std::string_view rootPrefix = "gleditor-test-";

/// Owns the per-process directory. The pid is kept because a gtest death test
/// forks: a child that exits normally must not delete its parent's files.
struct Root {
  fs::path path;
  pid_t owner{0};

  Root() : owner(::getpid()) {
    std::string pattern =
        (fs::temp_directory_path() / (std::string(rootPrefix) + "XXXXXX"))
            .string();
    if (nullptr == ::mkdtemp(pattern.data())) {
      throw std::runtime_error("cannot create test scratch directory " +
                               pattern + ": " + std::strerror(errno));
    }
    path = pattern;
  }
  Root(const Root &)            = delete;
  Root &operator=(const Root &) = delete;
  ~Root() {
    if (path.empty() || owner != ::getpid()) return;
    std::error_code ec;
    fs::remove_all(path, ec);
  }
};

Root &root() {
  static Root instance;
  return instance;
}

std::set<std::string> listing() {
  std::set<std::string> names;
  std::error_code ec;
  for (fs::directory_iterator it(fs::temp_directory_path(), ec), end;
       !ec && it != end; it.increment(ec)) {
    names.insert(it->path().filename().string());
  }
  return names;
}

bool isScratchRoot(const std::string &name) {
  return name.starts_with(rootPrefix);
}

/// Records the temp directory at start and, at exit, names whatever a test left
/// there. It looks at $TMPDIR as a whole because the leaks it exists for were
/// made by code that never asked this header for a path. Warns by default; the
/// Makefile sets GLEDITOR_TEST_TMP_STRICT because its TMPDIR is private to the
/// build tree and so cannot hold another run's files. Other processes' scratch
/// roots are ignored so that two binaries sharing a TMPDIR do not trip each
/// other.
class TempLeakGuard final : public ::testing::Environment {
public:
  void SetUp() override { before_ = listing(); }
  void TearDown() override {
    std::vector<std::string> leaked;
    for (const auto &name : listing()) {
      if (!before_.contains(name) && !isScratchRoot(name)) {
        leaked.push_back(name);
      }
    }
    if (leaked.empty()) return;
    std::string message = std::to_string(leaked.size()) + " entries left in " +
                          fs::temp_directory_path().string() + ":";
    constexpr std::size_t shown = 10;
    for (std::size_t i = 0; i < leaked.size() && i < shown; ++i) {
      message += "\n  " + leaked[i];
    }
    if (nullptr != std::getenv("GLEDITOR_TEST_TMP_STRICT")) {
      ADD_FAILURE() << message
                    << "\nUse test_support::scratchPath() or ScopedTempDir "
                       "(tests/support/scratch_dir.hpp).";
    } else {
      std::fprintf(stderr, "[ WARNING ] %s\n", message.c_str());
    }
  }

private:
  std::set<std::string> before_;
};

[[maybe_unused]] const auto *const guardRegistration =
    ::testing::AddGlobalTestEnvironment(new TempLeakGuard);

std::atomic<std::uint64_t> counter{0};

} // namespace

const fs::path &scratchRoot() { return root().path; }

fs::path scratchPath(const std::string_view name) {
  return scratchRoot() / name;
}

fs::path scratchDir(const std::string_view prefix) {
  auto directory = scratchRoot() / (std::string(prefix) + "_" +
                                    std::to_string(counter.fetch_add(1)));
  fs::create_directories(directory);
  return directory;
}

ScopedTempDir::ScopedTempDir(const std::string_view prefix)
    : path_(scratchDir(prefix)) {}

ScopedTempDir::~ScopedTempDir() {
  std::error_code ec;
  fs::remove_all(path_, ec);
}

} // namespace test_support
