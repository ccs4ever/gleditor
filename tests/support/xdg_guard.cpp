// Linked into gleditor_test, xuzz_test and zigzag_test (one copy, see the
// Makefile's TEST_SUPPORT_SRCS). A test run that resolves its data, config or
// cache directory to the developer's real ones writes a permascroll, settings
// and publication folders there; this refuses to start such a run.
#include <gtest/gtest.h>

#include <pwd.h>
#include <unistd.h>

#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>

namespace {

namespace fs = std::filesystem;

struct XdgVariable {
  std::string_view name;
  /// The default the variable stands in for, relative to the home directory.
  std::string_view homeDefault;
};

constexpr std::array<XdgVariable, 3> xdgVariables{{
    {"XDG_DATA_HOME", ".local/share"},
    {"XDG_CONFIG_HOME", ".config"},
    {"XDG_CACHE_HOME", ".cache"},
}};

constexpr int refusalExitCode = 2;

/// The account's home from the password database, not $HOME: a run whose HOME
/// was pointed at a scratch directory must still be measured against the real
/// one, and a run that left HOME alone is the one this exists to catch.
fs::path realHome() {
  if (const passwd *entry = getpwuid(getuid());
      nullptr != entry && nullptr != entry->pw_dir && '\0' != *entry->pw_dir) {
    return entry->pw_dir;
  }
  return {};
}

/// Lexical-and-symlink-resolved, so a redirect through a symlink into the real
/// home is still seen as inside it.
fs::path resolved(const fs::path &path) {
  std::error_code ec;
  auto result = fs::weakly_canonical(path, ec);
  return ec ? path.lexically_normal() : result;
}

bool isWithin(const fs::path &candidate, const fs::path &directory) {
  const auto relative = candidate.lexically_relative(directory);
  return !relative.empty() && *relative.begin() != "..";
}

class XdgRedirectGuard final : public ::testing::Environment {
public:
  void SetUp() override {
    std::string problems;
    const auto home = realHome();
    for (const auto &variable : xdgVariables) {
      const std::string name(variable.name);
      const char *value = std::getenv(name.c_str());
      if (nullptr == value || '\0' == *value) {
        problems += "  " + name + " is not set\n";
        continue;
      }
      if (home.empty()) continue;
      const fs::path inside = resolved(home / variable.homeDefault);
      if (isWithin(resolved(value), inside)) {
        problems += "  " + name + "=" + value + " is inside the real " +
                    inside.string() + "\n";
      }
    }
    if (problems.empty()) return;
    std::fprintf(
        stderr,
        "refusing to run: this test binary would read and write your real "
        "data, config or cache directories.\n%s\nSet XDG_DATA_HOME, "
        "XDG_CONFIG_HOME and XDG_CACHE_HOME to scratch directories, as `make "
        "test` does (AGENTS.md, \"Everything runs headless\"):\n\n  "
        "SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy "
        "LIBGL_ALWAYS_SOFTWARE=1 \\\n    XDG_DATA_HOME=$PWD/build/xdg/data "
        "XDG_CONFIG_HOME=$PWD/build/xdg/config \\\n    "
        "XDG_CACHE_HOME=$PWD/build/xdg/cache <test binary>\n",
        problems.c_str());
    std::fflush(stderr);
    std::_Exit(refusalExitCode);
  }
};

// Registered at load time so no test file has to opt in, and ahead of every
// fixture's SetUp because environments run before any test.
[[maybe_unused]] const auto *const guardRegistration =
    ::testing::AddGlobalTestEnvironment(new XdgRedirectGuard);

} // namespace
