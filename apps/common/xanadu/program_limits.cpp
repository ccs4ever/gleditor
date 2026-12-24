/**
 * @file program_limits.cpp
 * @brief Flags, discovery, override and inspection text for the limits of a
 *        standalone program (design/projects/limits-as-settings.md §3.3).
 */
#include "common/xanadu/program_limits.hpp"

#include <algorithm>
#include <charconv>
#include <format>
#include <ostream>
#include <ranges>

#include <argparse/argparse.hpp>

#include "common/xanadu/limit_stop.hpp"

namespace xanadu {

namespace {

constexpr std::string_view kSettingsFlag   = "--settings";
constexpr std::string_view kNoSettingsFlag = "--no-settings";
constexpr std::string_view kLimitFlag      = "--limit";
constexpr std::string_view kShowLimitsFlag = "--show-limits";
constexpr std::string_view kLimitsCommand  = ":limits";
constexpr std::string_view kListHint       = "--show-limits lists every row";
constexpr std::array<std::string_view, 4> kTableHeader{"limit", "value",
                                                       "default", "source"};
constexpr std::size_t kColumnGap = 2;
constexpr std::array<std::string_view, 2> kStoreFiles{"ops.nodes",
                                                      "store.tables"};

/// The text a limit prints as: an integer's digits, or the shortest text a real
/// reads back from exactly.
std::string numberText(const LimitValue &value) {
  return std::holds_alternative<double>(value)
             ? formatLimitReal(std::get<double>(value))
             : std::format("{}", std::get<std::int64_t>(value));
}

/// A row's compiled-in default, of the row's own type.
LimitValue fallbackOf(const LimitEntry &entry) {
  return entry.real ? LimitValue{entry.realFallback}
                    : LimitValue{entry.fallback};
}

using Override = std::pair<std::string, LimitValue>;

/// `key=value` as a key and a number of the row's own type, or why it is
/// neither. An integer row reads an integer and nothing else (`1.5` and `12abc`
/// are refused); a real row reads any finite number, an integer included.
std::expected<Override, std::string> parseOverride(const std::string_view arg) {
  const auto eq = arg.find('=');
  if (eq == std::string_view::npos || eq == 0) {
    return std::unexpected(std::format(
        "--limit {} refused: expected key=value ({})", arg, kListHint));
  }
  const auto key  = arg.substr(0, eq);
  const auto text = arg.substr(eq + 1);
  const auto row  = findLimit(key);
  if (row && row->get().real) {
    if (const auto value = parseLimitReal(text))
      return Override{std::string{key}, *value};
    return std::unexpected(
        std::format("--limit {} refused: {} must be a finite number, not '{}'",
                    arg, key, text));
  }
  if (const auto value = parseLimitInteger(text))
    return Override{std::string{key}, *value};
  // An unknown key reaches `set`, which names it; a known integer row says so.
  if (!row) return Override{std::string{key}, std::int64_t{0}};
  return std::unexpected(std::format(
      "--limit {} refused: {} must be an integer, not '{}'", arg, key, text));
}

/// Every override, each checked against its row's range, or the first refusal.
std::expected<std::vector<Override>, std::string>
parseOverrides(const std::vector<std::string> &args) {
  std::vector<Override> parsed;
  EngineLimits scratch;
  for (const auto &arg : args) {
    auto one = parseOverride(arg);
    if (!one) return std::unexpected(std::move(one.error()));
    if (const auto set = scratch.set(one->first, one->second); !set) {
      return std::unexpected(std::format("--limit {} refused: {} ({})", arg,
                                         set.error().reason, kListHint));
    }
    parsed.push_back(std::move(*one));
  }
  return parsed;
}

bool holdsAStore(const std::filesystem::path &directory) {
  std::error_code ec;
  return std::ranges::any_of(kStoreFiles, [&](const std::string_view name) {
    return std::filesystem::exists(directory / name, ec);
  });
}

/// The store in @p directory over the author's permascroll, read-only. The
/// permascroll is only opened once a store is known to be there, because
/// opening it creates its directory on a machine that has none.
std::expected<std::unique_ptr<Store>, SettingsStoreRefusal>
openStore(const std::filesystem::path &directory,
          std::shared_ptr<UserPermascroll> permascroll) {
  if (!holdsAStore(directory)) {
    return std::unexpected(SettingsStoreRefusal{SettingsStoreAbsent{}});
  }
  return readSettingsStore(
      directory, permascroll ? std::move(permascroll)
                             : PermascrollRegistry::instance().defaultUser());
}

std::string unreadableText(const SettingsStoreRefusal &refusal) {
  const auto *unreadable = std::get_if<SettingsStoreUnreadable>(&refusal);
  return unreadable == nullptr ? std::string{} : unreadable->what;
}

} // namespace

std::string_view limitSourceName(const LimitSource source) noexcept {
  switch (source) {
  case LimitSource::Default:
    return "default";
  case LimitSource::Store:
    return "store";
  case LimitSource::CommandLine:
    return "command line";
  }
  return "default";
}

void addLimitArguments(argparse::ArgumentParser &parser) {
  parser.add_argument(std::string{kSettingsFlag})
      .help("Read limits from the settings store in this directory instead "
            "of the author's system://settings")
      .default_value(std::string{});
  parser.add_argument(std::string{kNoSettingsFlag})
      .help("Read no settings store: run on the compiled-in limits")
      .default_value(false)
      .implicit_value(true);
  parser.add_argument(std::string{kLimitFlag})
      .help("Override one limit row, key=value (repeatable); checked against "
            "the row's range, and wins over the settings store")
      .append()
      .default_value(std::vector<std::string>{});
  parser.add_argument(std::string{kShowLimitsFlag})
      .help("Print every limit with its value, default and source, then exit")
      .default_value(false)
      .implicit_value(true);
}

LimitOptions limitOptionsOf(const argparse::ArgumentParser &parser) {
  return LimitOptions{
      .settingsPath = parser.get<std::string>(std::string{kSettingsFlag}),
      .noSettings   = parser.get<bool>(std::string{kNoSettingsFlag}),
      .overrides =
          parser.get<std::vector<std::string>>(std::string{kLimitFlag}),
      .showLimits = parser.get<bool>(std::string{kShowLimitsFlag}),
  };
}

std::expected<LimitOptions, std::string>
takeLimitOptions(std::vector<std::string> &arguments) {
  argparse::ArgumentParser parser("limits", "",
                                  argparse::default_arguments::none);
  addLimitArguments(parser);
  std::vector<std::string> raw{"limits"};
  raw.insert(raw.end(), arguments.begin(), arguments.end());
  try {
    arguments = parser.parse_known_args(raw);
  } catch (const std::exception &error) {
    return std::unexpected(std::string{error.what()});
  }
  return limitOptionsOf(parser);
}

namespace {

/// Refuses a `--limit` set that leaves the epistemic rows inconsistent with
/// each other (a queue per source above the queue, a token retention shorter
/// than the verify window): each row is in range alone, the relation is what
/// fails. The refusal names the row to move. Only checked when the command
/// line touched a vagent row: what the author's own store does wrong is a
/// warning and the defaults stand, as for every other row.
std::optional<std::string> epistemicRelationRefusal(
    const EngineLimits &limits,
    const std::vector<std::pair<std::string, LimitValue>> &overrides) {
  const bool touched = std::ranges::any_of(overrides, [](const auto &entry) {
    return entry.first.starts_with("vagent.");
  });
  if (!touched) return std::nullopt;
  const auto checked = limits.vagent.epistemic.validate();
  if (checked) return std::nullopt;
  const auto key = vagent::runtime::epistemicLimitErrorKey(checked.error());
  return std::format(
      "--limit {}: the epistemic limits do not fit together ({}); change "
      "{} or the rows it must stay within (--show-limits lists them)",
      key, vagent::runtime::epistemicLimitErrorName(checked.error()), key);
}

} // namespace

std::expected<ProgramLimits, std::string>
ProgramLimits::open(const LimitOptions &options, std::ostream &diagnostics,
                    std::shared_ptr<UserPermascroll> permascroll) {
  if (options.noSettings && !options.settingsPath.empty()) {
    return std::unexpected(std::format("{} and {} contradict each other",
                                       kSettingsFlag, kNoSettingsFlag));
  }
  auto overrides = parseOverrides(options.overrides);
  if (!overrides) return std::unexpected(std::move(overrides.error()));

  ProgramLimits program;
  program.overrides_   = std::move(*overrides);
  program.diagnostics_ = &diagnostics;
  program.permascroll_ = std::move(permascroll);
  if (options.noSettings) {
    program.origin_ = std::format("none ({})", kNoSettingsFlag);
    program.sources_.assign(limitRegistry().size(), LimitSource::Default);
    program.layerOverrides();
    if (const auto refusal =
            epistemicRelationRefusal(program.limits_, program.overrides_))
      return std::unexpected(*refusal);
    return program;
  }

  const bool named     = !options.settingsPath.empty();
  const auto directory = named ? std::filesystem::path{options.settingsPath}
                               : systemDocDirectory(SystemDocKind::Settings);
  program.followed_    = directory;
  program.stamp_       = stampOf(directory);
  program.sources_.assign(limitRegistry().size(), LimitSource::Default);
  auto store = openStore(directory, program.permascroll_);
  if (store) {
    program.origin_ = std::format("{}", directory.string());
    program.read(**store);
    // Once, at the start: a value saved under a key that is gone stays in the
    // store, read by nothing.
    for (const auto &key :
         unknownVagentKeys(SystemStoreModel::fromStore(**store))) {
      diagnostics << "warning: the settings store holds " << key
                  << ", which no limit or setting reads; it is ignored and "
                     "left as it is\n";
    }
  } else if (std::holds_alternative<SettingsStoreAbsent>(store.error())) {
    if (named) {
      return std::unexpected(std::format("{} {}: there is no settings store "
                                         "there (no ops.nodes or store.tables)",
                                         kSettingsFlag, directory.string()));
    }
    program.origin_ =
        std::format("none found at {}; compiled defaults", directory.string());
  } else if (named) {
    return std::unexpected(std::format("{} {}: cannot read it: {}",
                                       kSettingsFlag, directory.string(),
                                       unreadableText(store.error())));
  } else {
    diagnostics << "warning: system://settings at " << directory.string()
                << " is unreadable (" << unreadableText(store.error())
                << "); running on the compiled-in limits\n";
    program.origin_ =
        std::format("unreadable at {}; compiled defaults", directory.string());
  }
  program.layerOverrides();
  if (const auto refusal =
          epistemicRelationRefusal(program.limits_, program.overrides_))
    return std::unexpected(*refusal);
  return program;
}

ProgramLimits::Stamp
ProgramLimits::stampOf(const std::filesystem::path &directory) {
  Stamp stamp{};
  std::error_code ec;
  for (std::size_t i = 0; i < kStoreFiles.size(); ++i) {
    const auto path = directory / kStoreFiles[i];
    const auto size = std::filesystem::file_size(path, ec);
    if (ec) continue;
    const auto when = std::filesystem::last_write_time(path, ec);
    if (ec) continue;
    stamp[i] = {size,
                static_cast<std::int64_t>(when.time_since_epoch().count())};
  }
  return stamp;
}

void ProgramLimits::read(const Store &store) {
  const auto model = SystemStoreModel::fromStore(store);
  auto loaded      = EngineLimits::load(model);
  for (const auto &refusal : loaded.refused) {
    if (diagnostics_ != nullptr) {
      *diagnostics_ << "warning: ignoring " << refusal.key
                    << " in the settings store: " << refusal.reason
                    << "; keeping the default\n";
    }
  }
  limits_ = std::move(loaded.limits);
  sources_.clear();
  for (const auto &entry : limitRegistry()) {
    const bool refused =
        std::ranges::any_of(loaded.refused, [&](const auto &refusal) {
          return refusal.key == entry.key;
        });
    // A seeded store holds every row at its default, so a row is the store's
    // only when the store's value is not the compiled default.
    sources_.push_back(!refused && limits_.number(entry.key) !=
                                       std::optional{fallbackOf(entry)}
                           ? LimitSource::Store
                           : LimitSource::Default);
  }
}

void ProgramLimits::layerOverrides() {
  for (const auto &[key, value] : overrides_) {
    // Checked against the same ranges in `open`, so this cannot refuse.
    (void)limits_.set(key, value);
    const auto index = static_cast<std::size_t>(
        std::ranges::find(limitRegistry(), key, &LimitEntry::key) -
        limitRegistry().begin());
    sources_[index] = LimitSource::CommandLine;
  }
  // Every program that reads limits has the mesh rows in force from here on:
  // mesh objects read them where they check, not from a copy.
  limits_.applyMesh();
  limits_.applyLanguages();
  limits_.applyArena();
  limits_.applyQuotation();
  limits_.applyEvidence();
  limits_.applyStoreAndNetwork();
}

bool ProgramLimits::refresh() {
  if (!followed_) return false;
  const auto stamp = stampOf(*followed_);
  if (stamp == stamp_) return false;
  // A store that is mid-save, or newly unreadable, leaves the limits as they
  // were; the stamp is not taken, so the next call reads again.
  auto store = openStore(*followed_, permascroll_);
  if (!store && !std::holds_alternative<SettingsStoreAbsent>(store.error())) {
    return false;
  }
  stamp_                   = stamp;
  const auto before        = limits_;
  const auto sourcesBefore = sources_;
  if (store) {
    read(**store);
  } else {
    limits_ = EngineLimits{};
    sources_.assign(limitRegistry().size(), LimitSource::Default);
  }
  layerOverrides();
  return limits_ != before || sources_ != sourcesBefore;
}

std::string ProgramLimits::table() const {
  const auto registry = limitRegistry();
  std::vector<std::array<std::string, 4>> rows;
  rows.push_back({std::string{kTableHeader[0]}, std::string{kTableHeader[1]},
                  std::string{kTableHeader[2]}, std::string{kTableHeader[3]}});
  for (std::size_t i = 0; i < registry.size(); ++i) {
    const auto &entry = registry[i];
    rows.push_back({std::string{entry.key},
                    numberText(limits_.number(entry.key).value_or(0.0)),
                    numberText(fallbackOf(entry)),
                    std::string{limitSourceName(sources_[i])}});
  }
  std::array<std::size_t, 4> widths{};
  for (const auto &row : rows) {
    for (std::size_t c = 0; c < widths.size(); ++c) {
      widths[c] = std::max(widths[c], row[c].size());
    }
  }
  std::string out = std::format("limits (settings: {})\n", origin_);
  for (const auto &row : rows) {
    for (std::size_t c = 0; c + 1 < widths.size(); ++c) {
      out += row[c];
      out.append(widths[c] + kColumnGap - row[c].size(), ' ');
    }
    out += row.back();
    out += '\n';
  }
  return out;
}

LimitsStartup startLimits(const std::string_view program,
                          const LimitOptions &options, std::ostream &out,
                          std::ostream &err) {
  auto opened = ProgramLimits::open(options, err);
  if (!opened) {
    err << program << ": " << opened.error() << '\n';
    return {.limits = std::nullopt, .exitCode = kLimitsRefusedExit};
  }
  if (options.showLimits) {
    out << opened->table();
    return {.limits = std::nullopt, .exitCode = 0};
  }
  return {.limits = std::move(*opened), .exitCode = std::nullopt};
}

bool isLimitsCommand(const std::string_view trimmedLine) noexcept {
  return trimmedLine == kLimitsCommand;
}

std::string namingTheRow(std::string message,
                         const std::optional<std::string_view> key,
                         const EngineLimits &limits) {
  const auto value = key.and_then(
      [&](const std::string_view row) { return limits.number(row); });
  if (!value) return message;
  return std::format("{} ({} = {}; raise it with --limit or in "
                     "system://settings)",
                     message, *key, numberText(*value));
}

std::string namingTheRow(const std::exception &error,
                         const EngineLimits &limits) {
  return namingTheRow(error.what(), limitKeyOf(error), limits);
}

} // namespace xanadu
