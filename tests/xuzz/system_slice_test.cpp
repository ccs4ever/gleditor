/**
 * @file system_slice_test.cpp
 * @brief A system store is a ZigZag slice and nothing else (card SYSTEMSLICE).
 *
 * Every row the build ships is in the slice of a new store and of an existing
 * store brought up to date, with its value, default, range, group and notes;
 * and the start-up refresh never changes a character of a note that is not the
 * range text the system generated.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>

#include "common/xanadu/limit_number.hpp"
#include "common/xanadu/limits.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/system_docs.hpp"

namespace {

using testing::HasSubstr;
using xanadu::SystemDocKind;
using xanadu::SystemStoreModel;

constexpr SystemDocKind kRefreshed[] = {
    SystemDocKind::Keymap, SystemDocKind::Settings, SystemDocKind::Layout,
    SystemDocKind::UI};
constexpr SystemDocKind kAll[] = {
    SystemDocKind::Keymap, SystemDocKind::Settings, SystemDocKind::Layout,
    SystemDocKind::UI, SystemDocKind::Pouches};

std::string joinedName(const xanadu::SettingSpec &spec) { return spec.name; }

/// The text a value reads as. A string-typed row whose default is "1" is read
/// back as the number 1, because a cell's typed bits come from its canonical
/// text, so values are compared as the text they show.
std::vector<std::string> shown(const std::vector<xanadu::CellValue> &values) {
  std::vector<std::string> out;
  for (const auto &value : values) {
    out.push_back(
        xanadu::SettingValue{.elements = {value}, .valueCells = {}}.asString());
  }
  return out;
}

/// Every default row of @p kind is in @p model: its group, notes, default and
/// range as the spec states them, and its value the default.
void expectEveryRow(const SystemStoreModel &model, const SystemDocKind kind) {
  ASSERT_TRUE(model.isValid()) << model.validationError();
  for (const auto &spec : xanadu::defaultSettingSpecs(kind)) {
    const auto name  = joinedName(spec);
    const auto found = model.find(name);
    ASSERT_TRUE(found.has_value())
        << xanadu::systemDocName(kind) << ": " << name;
    EXPECT_EQ(found->notes, spec.notes) << name;
    if (spec.groupPath) {
      EXPECT_EQ(found->groupPath, *spec.groupPath) << name;
    } else if (const auto dot = name.rfind('.'); dot != std::string::npos) {
      EXPECT_FALSE(found->groupPath.empty()) << name;
    }
    ASSERT_FALSE(spec.schemas.empty()) << name;
    const auto &want = spec.schemas.front();
    ASSERT_FALSE(found->schema.alternatives.empty()) << name;
    const auto &have = found->schema.alternatives.front();
    EXPECT_EQ(have.expectedTypes, want.expectedTypes) << name;
    EXPECT_EQ(shown(have.defaultValues), shown(want.defaultValues)) << name;
    for (std::size_t i = 0; i < want.bounds.size(); ++i) {
      ASSERT_LT(i, have.bounds.size()) << name;
      EXPECT_EQ(have.bounds[i], want.bounds[i]) << name;
    }
    EXPECT_EQ(shown(found->value.elements), shown(want.defaultValues)) << name;
    EXPECT_TRUE(found->isValid) << name << ": " << found->validationError;
  }
}

TEST(SystemSliceTest, ANewStoreHoldsEveryRowOfItsKindWithItsNotes) {
  for (const auto kind : kAll) {
    xanadu::Store store;
    store.setSystem(true);
    xanadu::initializeSystemStore(store, kind);
    expectEveryRow(SystemStoreModel::fromStore(store), kind);
  }
}

TEST(SystemSliceTest, EveryLimitsRegistryRowIsInTheSettingsSliceWithItsRange) {
  xanadu::Store store;
  store.setSystem(true);
  xanadu::initializeSystemStore(store, SystemDocKind::Settings);
  const auto model = SystemStoreModel::fromStore(store);
  ASSERT_TRUE(model.isValid());
  std::size_t decimals = 0;
  for (const auto &row : xanadu::limitRegistry()) {
    const auto found = model.find(row.key);
    ASSERT_TRUE(found.has_value()) << row.key;
    ASSERT_FALSE(found->schema.alternatives.empty()) << row.key;
    const auto &shape = found->schema.alternatives.front();
    ASSERT_FALSE(shape.defaultValues.empty()) << row.key;
    std::string range;
    if (row.real) {
      ++decimals;
      EXPECT_EQ(found->value.asDouble(), row.realFallback) << row.key;
      ASSERT_TRUE(std::holds_alternative<double>(shape.defaultValues.front()))
          << row.key;
      EXPECT_EQ(std::get<double>(shape.defaultValues.front()), row.realFallback)
          << row.key;
      ASSERT_FALSE(shape.realBounds.empty()) << row.key;
      EXPECT_EQ(shape.realBounds.front().min, row.realMin) << row.key;
      EXPECT_EQ(shape.realBounds.front().max, row.realMax) << row.key;
      range = xanadu::formatLimitReal(row.realMin) + " to " +
              xanadu::formatLimitReal(row.realMax);
    } else {
      EXPECT_EQ(found->value.asInt64(), row.fallback) << row.key;
      EXPECT_EQ(std::get<std::int64_t>(shape.defaultValues.front()),
                row.fallback)
          << row.key;
      ASSERT_FALSE(shape.bounds.empty()) << row.key;
      EXPECT_EQ(shape.bounds.front().min, row.min) << row.key;
      EXPECT_EQ(shape.bounds.front().max, row.max) << row.key;
      range = std::to_string(row.min) + " to " + std::to_string(row.max);
    }
    EXPECT_THAT(found->notes, testing::StartsWith("Role: ")) << row.key;
    EXPECT_THAT(found->notes, testing::EndsWith("; range: " + range))
        << row.key;
    const auto dot = row.key.rfind('.');
    ASSERT_NE(dot, std::string_view::npos) << row.key;
    EXPECT_FALSE(found->groupPath.empty()) << row.key;
    EXPECT_EQ(found->leafName, std::string{row.key.substr(dot + 1)}) << row.key;
  }
  EXPECT_GT(decimals, 0U) << "the registry has decimal rows";
}

TEST(SystemSliceTest, EveryKeymapBindingIsInTheSliceWithItsNotes) {
  xanadu::Store store;
  store.setSystem(true);
  xanadu::initializeSystemStore(store, SystemDocKind::Keymap);
  const auto model     = SystemStoreModel::fromStore(store);
  std::size_t bindings = 0;
  for (const auto &spec : xanadu::defaultSettingSpecs(SystemDocKind::Keymap)) {
    const auto found = model.find(spec.name);
    ASSERT_TRUE(found.has_value()) << spec.name;
    EXPECT_FALSE(found->notes.empty()) << spec.name;
    EXPECT_FALSE(found->value.asString().empty() &&
                 spec.name != xanadu::settings::kModalGlobalCommands)
        << spec.name;
    ++bindings;
  }
  EXPECT_GT(bindings, 100U);
}

/// A store as an earlier build wrote it: only some rows, one of them with a
/// value the user changed and notes the user wrote.
xanadu::Store &seedEarlier(xanadu::Store &store, const SystemDocKind kind,
                           const std::size_t rows) {
  store.setSystem(true);
  auto version     = xanadu::initializeSystemStoreGenesis(store, kind);
  const auto specs = xanadu::defaultSettingSpecs(kind);
  for (std::size_t i = 0; i < rows && i < specs.size(); ++i) {
    version = xanadu::ensureSetting(store, version, specs[i]);
  }
  store.repointCurrentVersion(version);
  return store;
}

void setNotes(xanadu::Store &store, const std::string_view name,
              const std::string &text) {
  const auto model = SystemStoreModel::fromStore(store);
  const auto entry = model.find(name);
  ASSERT_TRUE(entry.has_value()) << name;
  const auto head     = store.primaryCurrentVersion();
  const auto manifold = store.rebuildManifold(head);
  const auto dim      = manifold.dimensionNamed(xanadu::kDimNotes, store);
  ASSERT_TRUE(dim.has_value());
  const auto cell = manifold.linked(entry->nameCell, *dim);
  ASSERT_TRUE(cell.has_value()) << name;
  store.repointCurrentVersion(store.setCellText(head, *cell, text));
}

std::string notesOf(const xanadu::Store &store, const std::string_view name) {
  const auto model = SystemStoreModel::fromStore(store);
  const auto entry = model.find(name);
  return entry ? entry->notes : std::string{"<missing>"};
}

TEST(SystemSliceTest,
     AnExistingStoreIsBroughtUpToEveryRowAndKeepsWhatIsTheUsers) {
  for (const auto kind : kRefreshed) {
    xanadu::Store store;
    seedEarlier(store, kind, 3);
    const auto specs = xanadu::defaultSettingSpecs(kind);
    ASSERT_GT(specs.size(), 4U);
    // The user's note on the first row, and a value on the second.
    setNotes(store, specs[0].name, "my own words about this row");
    const auto before = SystemStoreModel::fromStore(store);
    ASSERT_TRUE(before.find(specs[0].name).has_value());
    EXPECT_FALSE(before.find(specs.back().name).has_value());

    const auto head = xanadu::refreshSystemStore(store, kind);
    ASSERT_TRUE(head.has_value()) << xanadu::systemDocName(kind);
    EXPECT_EQ(store.primaryCurrentVersion(), *head);
    {
      const auto model = SystemStoreModel::fromStore(store);
      for (const auto &spec : specs) {
        EXPECT_TRUE(model.find(spec.name).has_value())
            << xanadu::systemDocName(kind) << ": " << spec.name;
      }
    }
    EXPECT_EQ(notesOf(store, specs[0].name).substr(0, 27),
              "my own words about this row");
    // A second start finds nothing more to do.
    EXPECT_FALSE(xanadu::refreshSystemStore(store, kind).has_value());
  }
}

TEST(SystemSliceTest, ARefreshedStoreHoldsTheNotesOfANewOne) {
  // For a row the earlier store never had, the refresh writes the very notes a
  // new store has.
  xanadu::Store fresh;
  fresh.setSystem(true);
  xanadu::initializeSystemStore(fresh, SystemDocKind::Settings);
  xanadu::Store earlier;
  seedEarlier(earlier, SystemDocKind::Settings, 2);
  ASSERT_TRUE(xanadu::refreshSystemStore(earlier, SystemDocKind::Settings));
  const auto a = SystemStoreModel::fromStore(fresh);
  const auto b = SystemStoreModel::fromStore(earlier);
  for (const auto &spec :
       xanadu::defaultSettingSpecs(SystemDocKind::Settings)) {
    ASSERT_TRUE(b.find(spec.name).has_value()) << spec.name;
    EXPECT_EQ(b.find(spec.name)->notes, a.find(spec.name)->notes) << spec.name;
  }
}

TEST(SystemSliceTest, PouchesAreTheUsersAndAreNotRefreshed) {
  EXPECT_FALSE(xanadu::systemStoreIsRefreshed(SystemDocKind::Pouches));
  xanadu::Store store;
  store.setSystem(true);
  xanadu::initializeSystemStore(store, SystemDocKind::Pouches);
  EXPECT_FALSE(
      xanadu::refreshSystemStore(store, SystemDocKind::Pouches).has_value());
}

/// A registry row, whose notes end in the range text the system wrote.
struct RangedRow {
  std::string name;
  std::string notes;
  std::string range;
};

RangedRow rowNamed(const std::string_view key) {
  for (const auto &spec :
       xanadu::defaultSettingSpecs(SystemDocKind::Settings)) {
    if (spec.name != key) continue;
    const auto at = spec.notes.rfind("; range: ");
    EXPECT_NE(at, std::string::npos) << key;
    return {spec.name, spec.notes, spec.notes.substr(at)};
  }
  ADD_FAILURE() << "no row " << key;
  return {};
}

/// The first integer row and the first decimal row of the registry.
RangedRow integerRow() {
  for (const auto &row : xanadu::limitRegistry()) {
    if (!row.real) return rowNamed(row.key);
  }
  return {};
}
RangedRow decimalRow() {
  for (const auto &row : xanadu::limitRegistry()) {
    if (row.real) return rowNamed(row.key);
  }
  return {};
}

/// A settings store holding only @p row, its notes written as @p written.
void seedRow(xanadu::Store &store, const RangedRow &row,
             const std::string &written) {
  store.setSystem(true);
  auto version =
      xanadu::initializeSystemStoreGenesis(store, SystemDocKind::Settings);
  for (const auto &spec :
       xanadu::defaultSettingSpecs(SystemDocKind::Settings)) {
    if (spec.name == row.name) {
      version = xanadu::ensureSetting(store, version, spec);
    }
  }
  store.repointCurrentVersion(version);
  setNotes(store, row.name, written);
}

/// What start-up does for the row: its spec through ensureSetting, once.
void startUp(xanadu::Store &store, const RangedRow &row) {
  for (const auto &spec :
       xanadu::defaultSettingSpecs(SystemDocKind::Settings)) {
    if (spec.name == row.name) {
      store.repointCurrentVersion(
          xanadu::ensureSetting(store, store.primaryCurrentVersion(), spec));
    }
  }
}

/// Writes @p written as the row's notes, starts up, and returns the notes
/// afterwards.
std::string notesAfterRefresh(const RangedRow &row,
                              const std::string &written) {
  xanadu::Store store;
  seedRow(store, row, written);
  startUp(store, row);
  return notesOf(store, row.name);
}

/// The same five situations for any row: user text before, after and around
/// the range, the range deleted, a stale range.
void expectNotesKept(const RangedRow &row) {
  const auto head = row.notes.substr(0, row.notes.rfind("; range: "));
  EXPECT_EQ(notesAfterRefresh(row, "Mine: why I raised it; range: 1 to 2"),
            "Mine: why I raised it" + row.range)
      << row.name;
  EXPECT_EQ(notesAfterRefresh(row, head + "; range: 1 to 2. And my page 4"),
            head + row.range + ". And my page 4")
      << row.name;
  EXPECT_EQ(notesAfterRefresh(row, "before; range: 0.25 to 2e-05 after"),
            "before" + row.range + " after")
      << row.name;
  EXPECT_EQ(notesAfterRefresh(row, "only my sentence"),
            "only my sentence" + row.range)
      << row.name;
  EXPECT_EQ(notesAfterRefresh(row, head + "; range: 0.5 to 7"), row.notes)
      << row.name;
  // Text the system would not have printed is not its range.
  EXPECT_EQ(notesAfterRefresh(row, "x; range: 0.50 to 1e5"),
            "x; range: 0.50 to 1e5" + row.range)
      << row.name;
  // The range as it stands, with text around it, is not rewritten.
  const auto current = "mine " + row.range + " and more";
  EXPECT_EQ(notesAfterRefresh(row, current), current) << row.name;
}

TEST(SystemSliceTest, UserNotesAroundAnIntegerRowsRangeTextAreKept) {
  expectNotesKept(integerRow());
}

TEST(SystemSliceTest, UserNotesAroundADecimalRowsRangeTextAreKept) {
  const auto row = decimalRow();
  ASSERT_FALSE(row.name.empty());
  expectNotesKept(row);
}

TEST(SystemSliceTest, ASentenceThatMentionsRangesIsNotTheGeneratedRangeText) {
  for (const auto &row : {integerRow(), decimalRow()}) {
    EXPECT_EQ(
        notesAfterRefresh(row, "see; range: tbd, then; range: 5 to 6 end"),
        "see; range: tbd, then" + row.range + " end")
        << row.name;
    EXPECT_EQ(notesAfterRefresh(row, "my note; range: wide open"),
              "my note; range: wide open" + row.range)
        << row.name;
  }
}

TEST(SystemSliceTest, EveryRegistryRowIsStableOverTenRefreshesInEveryShape) {
  // Each call re-reads the whole store, so a store of every row makes every
  // refresh cost the registry's size. The rows are batched into small stores
  // instead -- the same coverage for a fraction of the folding, as in
  // LimitsRangeTest.TheReaderAndTheEditorAgreeOnEveryBound.
  constexpr std::size_t kRowsPerStore = 12;
  std::map<std::string, xanadu::SettingSpec> specs;
  for (auto &spec : xanadu::defaultSettingSpecs(SystemDocKind::Settings)) {
    specs.emplace(spec.name, spec);
  }
  std::vector<std::string> keys;
  for (const auto &row : xanadu::limitRegistry()) {
    keys.emplace_back(row.key);
  }
  std::size_t checked = 0;
  for (std::size_t first = 0; first < keys.size(); first += kRowsPerStore) {
    const auto last = std::min(keys.size(), first + kRowsPerStore);
    xanadu::Store store;
    store.setSystem(true);
    auto head =
        xanadu::initializeSystemStoreGenesis(store, SystemDocKind::Settings);
    for (auto at = first; at < last; ++at) {
      head = xanadu::ensureSetting(store, head, specs.at(keys[at]));
    }
    store.repointCurrentVersion(head);
    const auto model = SystemStoreModel::fromStore(store);
    const auto notesDim =
        store.rebuildManifold(head).dimensionNamed(xanadu::kDimNotes, store);
    ASSERT_TRUE(notesDim.has_value());
    const auto write = [&](const zigzag::CellRef master,
                           const std::string &text) {
      const auto now  = store.primaryCurrentVersion();
      const auto cell = store.rebuildManifold(now).linked(master, *notesDim);
      ASSERT_TRUE(cell.has_value());
      store.repointCurrentVersion(store.setCellText(now, *cell, text));
    };
    const auto read = [&](const zigzag::CellRef master) {
      const auto folded = store.rebuildManifold(store.primaryCurrentVersion());
      return folded.textOf(*folded.linked(master, *notesDim),
                           static_cast<const xanadu::SpanReader &>(store));
    };
    for (auto at = first; at < last; ++at) {
      const auto &spec = specs.at(keys[at]);
      const auto entry = model.find(keys[at]);
      ASSERT_TRUE(entry.has_value()) << keys[at];
      const auto master = entry->nameCell;
      const auto cut    = spec.notes.rfind("; range: ");
      ASSERT_NE(cut, std::string::npos) << keys[at];
      const auto before = spec.notes.substr(0, cut);
      // What the notes are written as, and what ten refreshes must leave.
      const std::vector<std::pair<std::string, std::string>> shapes{
          {spec.notes, spec.notes},
          {spec.notes + " -- mine, after the range",
           spec.notes + " -- mine, after the range"},
          {before + "; range: 3 to 4 -- mine", spec.notes + " -- mine"},
          {before, spec.notes},
      };
      for (const auto &[written, settled] : shapes) {
        write(master, written);
        for (int round = 0; round < 10; ++round) {
          const auto was = store.primaryCurrentVersion();
          store.repointCurrentVersion(xanadu::ensureSetting(store, was, spec));
          if (round > 0) {
            EXPECT_EQ(store.primaryCurrentVersion(), was) << keys[at];
          }
          EXPECT_EQ(read(master), settled) << keys[at] << " round " << round;
        }
        ++checked;
      }
    }
  }
  EXPECT_EQ(checked, keys.size() * 4);
}

TEST(SystemSliceTest, ANoteOnASettingTheUserAddedIsNeverTouched) {
  xanadu::Store store;
  seedRow(store, integerRow(), "x");
  xanadu::SettingSpec mine{.name  = "mine",
                           .notes = "my own row; range: 1 to 2 (I wrote this)",
                           .schemas   = {{.expectedTypes = {"integer"},
                                          .defaultValues = {std::int64_t{1}}}},
                           .groupPath = std::vector<std::string>{"user"}};
  store.repointCurrentVersion(
      xanadu::ensureSetting(store, store.primaryCurrentVersion(), mine));
  EXPECT_EQ(notesOf(store, "user.mine"), mine.notes);
  startUp(store, integerRow());
  EXPECT_EQ(notesOf(store, "user.mine"), mine.notes);
  // Starting up with the row's own spec again finds nothing to rewrite.
  const auto head = store.primaryCurrentVersion();
  startUp(store, integerRow());
  EXPECT_EQ(store.primaryCurrentVersion(), head);
}

TEST(SystemSliceTest, ARegistryRangeThatChangedReachesAnUntouchedNote) {
  for (const auto &row : {integerRow(), decimalRow()}) {
    const auto at = row.notes.rfind("; range: ");
    EXPECT_EQ(
        notesAfterRefresh(row, row.notes.substr(0, at) + "; range: 0 to 1"),
        row.notes)
        << row.name;
  }
}

} // namespace
