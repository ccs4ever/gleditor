// The one place a test gets scratch files from (linked into gleditor_test,
// xuzz_test and zigzag_test via the Makefile's TEST_SUPPORT_SRCS).
//
// Every path comes from a per-process directory under
// std::filesystem::temp_directory_path() -- so $TMPDIR is honoured and nothing
// is hardcoded to /tmp -- that is removed when the process exits, whether the
// tests passed, failed an ASSERT or returned early. A test that keeps a store
// open across a reload simply keeps using its path; nothing is removed until
// the whole binary is done, and nothing is named by anything but its owner's
// pid, so parallel runs cannot collide.
#pragma once

#include <filesystem>
#include <string_view>

namespace test_support {

/// The per-process scratch directory, created on first use and removed (with
/// everything under it) at process exit. Forked children never remove it.
const std::filesystem::path &scratchRoot();

/// scratchRoot() / name. The directory is not created: the code under test
/// creates what it needs, exactly as it would under temp_directory_path().
std::filesystem::path scratchPath(std::string_view name);

/// A fresh, empty, uniquely named directory under scratchRoot() for tests that
/// build several stores from one prefix.
std::filesystem::path scratchDir(std::string_view prefix);

/// RAII scope for a test that wants its files gone before the process ends:
/// creates a unique directory and removes it on destruction, ASSERT paths
/// included.
class ScopedTempDir {
public:
  explicit ScopedTempDir(std::string_view prefix = "scoped");
  ScopedTempDir(const ScopedTempDir &)            = delete;
  ScopedTempDir &operator=(const ScopedTempDir &) = delete;
  ~ScopedTempDir();

  [[nodiscard]] const std::filesystem::path &path() const noexcept {
    return path_;
  }
  [[nodiscard]] std::filesystem::path operator/(std::string_view name) const {
    return path_ / name;
  }

private:
  std::filesystem::path path_;
};

} // namespace test_support
