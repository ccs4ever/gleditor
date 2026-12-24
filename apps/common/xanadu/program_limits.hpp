/**
 * @file program_limits.hpp
 * @brief How a standalone program learns its limits: the flags, the discovery
 *        of the author's `system://settings`, the per-row command-line
 *        override and the inspection text
 *        (design/projects/limits-as-settings.md §3.3, §3.4, R4).
 *
 * Device-free. One helper for the ten standalone programs (`vquery`, `vpl`,
 * `vprolog`, `vlace`, `vicon`, `vagent` and the compilers `vqueryc`, `vplc`,
 * `vlacec`, `viconc`), so the flag spelling, the precedence and the table
 * cannot differ between them.
 *
 * Precedence is command line over settings store over compiled default. The
 * author's store is only ever read (`readSettingsStore`): a program never
 * creates, moves or writes it. A missing store is silent, an unreadable one
 * warns once and the program runs on defaults, and a store or a `--limit` the
 * user named that cannot be used is an error.
 */
#ifndef COMMON_XANADU_PROGRAM_LIMITS_HPP
#define COMMON_XANADU_PROGRAM_LIMITS_HPP

#include <array>
#include <cstdint>
#include <exception>
#include <expected>
#include <filesystem>
#include <iosfwd>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "common/xanadu/limits.hpp"

namespace argparse {
class ArgumentParser;
}

namespace xanadu {

/// Where a row's effective value came from. `Store` means the settings store
/// holds a value that is not the compiled default.
enum class LimitSource { Default, Store, CommandLine };

/// The word `--show-limits` prints for @p source.
[[nodiscard]] std::string_view limitSourceName(LimitSource source) noexcept;

/// The options that carry a value, so a program that reorders its arguments
/// (`vprolog`) knows the next token is not a positional.
inline constexpr std::array<std::string_view, 2> kLimitValueOptions{
    "--settings", "--limit"};

/// What the command line said about limits.
struct LimitOptions {
  /// `--settings <path>`: a settings store directory to read instead of the
  /// author's own. Empty when the flag was not given.
  std::string settingsPath;
  /// `--no-settings`: read no store; the compiled defaults.
  bool noSettings{false};
  /// Every `--limit key=value`, in command-line order.
  std::vector<std::string> overrides;
  /// `--show-limits`: print the table and exit.
  bool showLimits{false};
};

/// Adds `--settings`, `--no-settings`, `--limit` (repeatable) and
/// `--show-limits` to @p parser.
void addLimitArguments(argparse::ArgumentParser &parser);
/// The limit options @p parser parsed.
[[nodiscard]] LimitOptions
limitOptionsOf(const argparse::ArgumentParser &parser);
/// For a program that does not use argparse for its own arguments: removes the
/// limit flags (and their values) from @p arguments, which holds the program's
/// arguments without its name, and returns what they said. The grammar is the
/// one `addLimitArguments` declares.
[[nodiscard]] std::expected<LimitOptions, std::string>
takeLimitOptions(std::vector<std::string> &arguments);

/// The limits one program runs on, and where each came from.
class ProgramLimits {
public:
  /// Resolves @p options. Refuses (with a message that names the flag or the
  /// row) a `--limit` that is malformed, names no row or is outside the row's
  /// range, and a `--settings` path that holds no readable settings store.
  /// Anything else the author's store does wrong is a warning written to
  /// @p diagnostics, and the defaults stand. The names in a settings store
  /// are spans of the author's permascroll: @p permascroll, or the default
  /// user's when null (opened only once a store is known to exist, because
  /// opening it creates its directory).
  [[nodiscard]] static std::expected<ProgramLimits, std::string>
  open(const LimitOptions &options, std::ostream &diagnostics,
       std::shared_ptr<UserPermascroll> permascroll = nullptr);

  /// The effective limits.
  [[nodiscard]] const EngineLimits &get() const noexcept { return limits_; }
  /// Where each registry row's value came from, in registry order.
  [[nodiscard]] std::span<const LimitSource> sources() const noexcept {
    return sources_;
  }
  /// Where the settings were read from, in words.
  [[nodiscard]] const std::string &origin() const noexcept { return origin_; }

  /// Reads the store again when its files have changed since the last read
  /// and re-applies the command-line overrides over what it holds; a store
  /// that cannot be read right now (a writer is mid-save) leaves the limits
  /// as they were. True when the effective limits changed, so a REPL
  /// re-applies them to what it built before the next evaluation.
  [[nodiscard]] bool refresh();

  /// The table `--show-limits` and `:limits` print: one line per row with its
  /// effective value, compiled default and source.
  [[nodiscard]] std::string table() const;

private:
  /// The size and modification time of the two files of a store, so a changed
  /// store is told from an unchanged one without opening it.
  using Stamp = std::array<std::pair<std::uintmax_t, std::int64_t>, 2>;

  ProgramLimits() = default;
  [[nodiscard]] static Stamp stampOf(const std::filesystem::path &directory);
  /// Takes `limits_` and `sources_` from @p store.
  void read(const Store &store);
  /// Lays the command-line overrides over `limits_` and `sources_`.
  void layerOverrides();

  EngineLimits limits_;
  std::vector<LimitSource> sources_;
  std::vector<std::pair<std::string, LimitValue>> overrides_;
  std::string origin_;
  /// The store directory being followed: the author's, or the one
  /// `--settings` named; none for `--no-settings`.
  std::optional<std::filesystem::path> followed_;
  Stamp stamp_{};
  std::ostream *diagnostics_{nullptr};
  std::shared_ptr<UserPermascroll> permascroll_;
};

/// What a program's startup does with its limit flags.
struct LimitsStartup {
  /// The limits, when the program goes on to run.
  std::optional<ProgramLimits> limits;
  /// The process exit code, when it does not: a refusal (written to the error
  /// stream, naming the flag or the row) or `--show-limits` (the table, to
  /// the output stream).
  std::optional<int> exitCode;
};
/// Exit code of a program whose limit flags were refused.
inline constexpr int kLimitsRefusedExit = 2;
/// `ProgramLimits::open` over @p options, then `--show-limits`, for the
/// `main` of @p program.
[[nodiscard]] LimitsStartup startLimits(std::string_view program,
                                        const LimitOptions &options,
                                        std::ostream &out, std::ostream &err);

/// True for the REPL line that asks for the table.
[[nodiscard]] bool isLimitsCommand(std::string_view trimmedLine) noexcept;

/// @p message with the row that caused it named, when the stop carried one
/// (`... (vortex.frame.max_depth = 128; raise it with --limit or in
/// system://settings)`), else @p message unchanged. @p key is the data a limit
/// stop carries (`ExecutionResult::limitKey` and the front ends' error types);
/// the message is never read, so rewording it cannot change the row named.
[[nodiscard]] std::string namingTheRow(std::string message,
                                       std::optional<std::string_view> key,
                                       const EngineLimits &limits);

/// The text of @p error with the row that caused it named: the row is the one
/// the exception carries as data (`LimitKeyHolder`), never one read out of its
/// message. An exception that carries none reads as its own text.
[[nodiscard]] std::string namingTheRow(const std::exception &error,
                                       const EngineLimits &limits);

} // namespace xanadu

#endif // COMMON_XANADU_PROGRAM_LIMITS_HPP
