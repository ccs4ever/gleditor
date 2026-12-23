/**
 * @file real_rows_test.cpp
 * @brief Real-valued rows of the limit registry (card REALROWS): the type
 *        rules, the exact print-and-read round trip, the stored range, a real
 *        row biting at an edited value, the dotted epistemic keys and the
 *        warning for a key that nothing reads any more.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <clocale>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "common/xanadu/limit_number.hpp"
#include "common/xanadu/limits.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/system_docs.hpp"
#include "common/xanadu/vagent/runtime/agent_executor.hpp"
#include "common/xanadu/vagent/runtime/epistemic_adapter.hpp"

namespace {

using testing::HasSubstr;

constexpr const char *kSuspect     = "vagent.epistemic.suspect_fraction";
constexpr const char *kGateSuspect = "vagent.epistemic.gate_suspect_fraction";
constexpr const char *kGateFault   = "vagent.epistemic.gate_fault_fraction";

std::unique_ptr<xanadu::Store> seededStore() {
  auto store = std::make_unique<xanadu::Store>();
  store->setSystem(true);
  xanadu::initializeSystemStore(*store, xanadu::SystemDocKind::Settings);
  return store;
}

bool sameBits(const double a, const double b) {
  return std::memcmp(&a, &b, sizeof a) == 0;
}

const std::vector<double> kAwkward{
    0.0,
    0.1,
    0.25,
    0.3,
    0.7,
    1.0 / 3.0,
    2.0 / 3.0,
    1.0,
    std::numeric_limits<double>::denorm_min(),
    std::numeric_limits<double>::min(),
    std::numeric_limits<double>::epsilon(),
    std::nextafter(1.0, 0.0),
    std::nextafter(1.0, 2.0),
    1e-300,
    1e300,
    std::numeric_limits<double>::max(),
    std::numeric_limits<double>::lowest(),
    -0.5,
    123456789.123456789,
    4294967.295,
};

TEST(RealRowsTest, TheRegistryHoldsBothTypesAndEachRowHasOne) {
  const auto suspect = xanadu::findLimit(kSuspect);
  ASSERT_TRUE(suspect);
  EXPECT_TRUE(suspect->get().real);
  EXPECT_EQ(suspect->get().realFallback, 0.25);
  const auto depth = xanadu::findLimit("vortex.frame.max_depth");
  ASSERT_TRUE(depth);
  EXPECT_FALSE(depth->get().real);
  // The seven epistemic thresholds and the lease fraction and spacings.
  for (const auto *key :
       {"vagent.epistemic.suspect_fraction",
        "vagent.epistemic.time_suspect_fraction",
        "vagent.epistemic.freeze_majority",
        "vagent.epistemic.gate_suspect_fraction",
        "vagent.epistemic.gate_fault_fraction",
        "vagent.epistemic.gate_slow_fraction",
        "vagent.epistemic.clock_repair_fraction", "vagent.renew_fraction",
        "vagent.maintain_backoff", "vagent.send_retry_interval"}) {
    const auto row = xanadu::findLimit(key);
    ASSERT_TRUE(row) << key;
    EXPECT_TRUE(row->get().real) << key;
  }
}

TEST(RealRowsTest, AnIntegerRowRefusesARealAndARealRowAcceptsAnInteger) {
  xanadu::EngineLimits limits;
  const auto real = limits.set("vortex.frame.max_depth", 1.5);
  ASSERT_FALSE(real);
  EXPECT_EQ(real.error().key, "vortex.frame.max_depth");
  EXPECT_THAT(real.error().reason, HasSubstr("integer"));
  // A whole real is still a real: nothing is converted.
  EXPECT_FALSE(limits.set("vortex.frame.max_depth", 64.0));
  EXPECT_TRUE(limits.set("vortex.frame.max_depth", std::int64_t{64}));

  ASSERT_TRUE(limits.set(kGateSuspect, std::int64_t{1}));
  EXPECT_EQ(limits.number(kGateSuspect), (xanadu::LimitValue{1.0}));
  ASSERT_TRUE(limits.set(kSuspect, 0.5));
  EXPECT_EQ(limits.vagent.epistemic.suspectFraction, 0.5);
  // The integer reader does not see a real row.
  EXPECT_FALSE(limits.value(kSuspect));
}

TEST(RealRowsTest, ARealRowRefusesNotANumberInfinityAndOutOfRange) {
  xanadu::EngineLimits limits;
  for (const double bad :
       {std::numeric_limits<double>::quiet_NaN(),
        std::numeric_limits<double>::infinity(),
        -std::numeric_limits<double>::infinity(), 0.0, 1.5, -0.1}) {
    const auto set = limits.set(kSuspect, bad);
    ASSERT_FALSE(set) << bad;
    EXPECT_EQ(set.error().key, kSuspect);
  }
  EXPECT_EQ(limits.vagent.epistemic.suspectFraction, 0.25);
  // The ends are inside: 1 itself, and the smallest real above 0.
  EXPECT_TRUE(limits.set(kSuspect, 1.0));
  EXPECT_TRUE(limits.set(kSuspect, std::numeric_limits<double>::denorm_min()));
}

TEST(RealRowsTest, TextIsReadStrictlyAndWithoutTheLocale) {
  EXPECT_EQ(xanadu::parseLimitInteger("12"), std::optional<std::int64_t>{12});
  for (const char *bad : {"1.5", "12abc", "", " 1", "1 ", "+1", "0x10", "1e3"})
    EXPECT_FALSE(xanadu::parseLimitInteger(bad)) << bad;
  EXPECT_EQ(xanadu::parseLimitReal("2"), std::optional<double>{2.0});
  EXPECT_EQ(xanadu::parseLimitReal("0.25"), std::optional<double>{0.25});
  EXPECT_EQ(xanadu::parseLimitReal("1e-3"), std::optional<double>{1e-3});
  for (const char *bad : {"", " 1", "1 ", "1.5x", "1,5", "nan", "inf", "-inf",
                          "NaN", "infinity", "1e999", "0x1p3", "+1.5", "."})
    EXPECT_FALSE(xanadu::parseLimitReal(bad)) << bad;

  // A locale that writes a comma changes neither reading nor printing.
  const std::string saved = std::setlocale(LC_ALL, nullptr);
  for (const char *name : {"de_DE.UTF-8", "fr_FR.UTF-8", "de_DE", "fr_FR"}) {
    if (std::setlocale(LC_ALL, name) == nullptr) continue;
    EXPECT_EQ(xanadu::formatLimitReal(0.25), "0.25") << name;
    EXPECT_EQ(xanadu::parseLimitReal("0.25"), std::optional<double>{0.25})
        << name;
    EXPECT_FALSE(xanadu::parseLimitReal("0,25")) << name;
  }
  std::setlocale(LC_ALL, saved.c_str());
}

TEST(RealRowsTest, APrintedValueReadsBackToExactlyTheSameNumber) {
  for (const double value : kAwkward) {
    const auto text = xanadu::formatLimitReal(value);
    ASSERT_FALSE(text.empty()) << value;
    const auto back = xanadu::parseLimitReal(text);
    ASSERT_TRUE(back) << text;
    EXPECT_TRUE(sameBits(*back, value)) << text;
  }
  // Very small and very large, as the rows will show them.
  EXPECT_EQ(xanadu::formatLimitReal(std::numeric_limits<double>::denorm_min()),
            "5e-324");
}

TEST(RealRowsTest, AValueSurvivesTheStoreTheEditorAndTheLoaderBitForBit) {
  // A row whose range holds the awkward values: the lease fraction's seconds
  // twin has 0 to 4294967.295, so use the values inside it.
  for (const double value :
       {0.0, 0.1, 1.0 / 3.0, 30.0, 4294967.295, 123456.789, 1e-300 * 1e300,
        std::numeric_limits<double>::denorm_min()}) {
    auto store = seededStore();
    auto head  = store->primaryCurrentVersion();
    head = xanadu::setSetting(*store, head, "vagent.maintain_backoff", value);
    store->repointCurrentVersion(head);
    const auto loaded =
        xanadu::EngineLimits::load(xanadu::SystemStoreModel::fromStore(*store));
    ASSERT_TRUE(loaded.refused.empty()) << value;
    EXPECT_TRUE(sameBits(
        std::get<double>(*loaded.limits.number("vagent.maintain_backoff")),
        value))
        << xanadu::formatLimitReal(value);
  }
}

TEST(RealRowsTest, EveryDefaultIsTheCompiledInNumberBitForBit) {
  // The default of a real row is read from the member's initialiser, and a
  // seeded store gives it back unchanged, so a value that feeds a wire value
  // or a replay is the same one it was.
  const xanadu::EngineLimits defaults;
  const auto store = seededStore();
  const auto loaded =
      xanadu::EngineLimits::load(xanadu::SystemStoreModel::fromStore(*store));
  EXPECT_TRUE(loaded.refused.empty());
  const auto &e = loaded.limits.vagent.epistemic;
  const xanadu::vagent::runtime::EpistemicLimits compiled{};
  EXPECT_TRUE(sameBits(e.suspectFraction, compiled.suspectFraction));
  EXPECT_TRUE(sameBits(e.timeSuspectFraction, compiled.timeSuspectFraction));
  EXPECT_TRUE(sameBits(e.freezeMajority, compiled.freezeMajority));
  EXPECT_TRUE(sameBits(e.gateSuspectFraction, compiled.gateSuspectFraction));
  EXPECT_TRUE(sameBits(e.gateFaultFraction, compiled.gateFaultFraction));
  EXPECT_TRUE(sameBits(e.gateSlowFraction, compiled.gateSlowFraction));
  EXPECT_EQ(compiled.suspectFraction, 0.25);
  EXPECT_EQ(compiled.gateFaultFraction, 0.70);
  EXPECT_TRUE(sameBits(loaded.limits.vagent.adapter.clockRepairFraction,
                       xanadu::vagent::runtime::kDefaultClockRepairFraction));
  EXPECT_TRUE(sameBits(loaded.limits.vagent.runtime.renewFraction, 0.8));
  EXPECT_EQ(loaded.limits, defaults);
  // The settings the executor builds from the store are the compiled ones.
  const auto settings = xanadu::vagent::runtime::AgentSettings::fromModel(
      xanadu::SystemStoreModel::fromStore(*store));
  EXPECT_EQ(settings.epistemic, compiled);
  EXPECT_TRUE(sameBits(settings.renewFraction, 0.8));
  EXPECT_EQ(settings.maintainBackoff, std::chrono::milliseconds{30000});
  EXPECT_EQ(settings.sendRetryInterval, std::chrono::milliseconds{1000});
}

TEST(RealRowsTest, TheEditorHoldsARealRowToItsStoredRange) {
  auto store       = seededStore();
  const auto head  = store->primaryCurrentVersion();
  const auto model = xanadu::SystemStoreModel::fromStore(*store, head);
  const auto entry = model.find(kSuspect);
  ASSERT_TRUE(entry);
  ASSERT_FALSE(entry->schema.alternatives.empty());
  const auto &shape = entry->schema.alternatives.front();
  EXPECT_EQ(shape.expectedTypes.front(), "float");
  ASSERT_FALSE(shape.realBounds.empty());
  EXPECT_EQ(shape.realBounds.front().min,
            std::optional{std::numeric_limits<double>::denorm_min()});
  EXPECT_EQ(shape.realBounds.front().max, std::optional{1.0});
  EXPECT_THAT(entry->notes, HasSubstr("range: 5e-324 to 1"));

  EXPECT_NO_THROW((void)xanadu::setSetting(*store, head, kSuspect, 0.5));
  EXPECT_NO_THROW(
      (void)xanadu::setSetting(*store, head, kSuspect, std::int64_t{1}));
  for (const double bad :
       {1.5, 0.0, -1.0, std::numeric_limits<double>::quiet_NaN(),
        std::numeric_limits<double>::infinity()})
    EXPECT_ANY_THROW((void)xanadu::setSetting(*store, head, kSuspect, bad))
        << bad;
  // Text is one number and nothing after it.
  EXPECT_NO_THROW(
      (void)xanadu::setSetting(*store, head, kSuspect, std::string{"0.5"}));
  EXPECT_ANY_THROW(
      (void)xanadu::setSetting(*store, head, kSuspect, std::string{"0.5x"}));
  EXPECT_ANY_THROW(
      (void)xanadu::setSetting(*store, head, kSuspect, std::string{"nan"}));
  // An integer row takes no fraction.
  EXPECT_ANY_THROW(
      (void)xanadu::setSetting(*store, head, "vortex.frame.max_depth", 1.5));
  EXPECT_ANY_THROW((void)xanadu::setSetting(
      *store, head, "vortex.frame.max_depth", std::string{"12abc"}));
}

TEST(RealRowsTest, ARefreshRewritesAChangedRealRange) {
  auto store      = seededStore();
  auto head       = store->primaryCurrentVersion();
  auto specs      = xanadu::seedLimitSpecs();
  const auto spec = std::ranges::find(specs, std::string{kSuspect},
                                      &xanadu::SettingSpec::name);
  ASSERT_NE(spec, specs.end());
  auto narrowed                       = *spec;
  narrowed.schemas.front().realBounds = {{.min = 0.125, .max = 0.75}};
  head = xanadu::ensureSetting(*store, head, narrowed);
  store->repointCurrentVersion(head);
  const auto model = xanadu::SystemStoreModel::fromStore(*store, head);
  const auto entry = model.find(kSuspect);
  ASSERT_TRUE(entry);
  const auto &bounds = entry->schema.alternatives.front().realBounds.front();
  EXPECT_EQ(bounds.min, std::optional{0.125});
  EXPECT_EQ(bounds.max, std::optional{0.75});
}

TEST(RealRowsTest, ARealRowBitesAtAnEditedValueAndCarriesItsKey) {
  // Edited alone each fraction is in range; together the gate fault fraction
  // must stay above the suspect fraction, and the stop names a row.
  auto store = seededStore();
  auto head  = store->primaryCurrentVersion();
  head       = xanadu::setSetting(*store, head, kGateSuspect, 0.9);
  store->repointCurrentVersion(head);
  const auto settings = xanadu::vagent::runtime::AgentSettings::fromModel(
      xanadu::SystemStoreModel::fromStore(*store));
  // The whole block is refused and the defaults stand.
  EXPECT_EQ(settings.epistemic, xanadu::vagent::runtime::EpistemicLimits{});
  const auto checked = xanadu::EngineLimits::fromModel(
                           xanadu::SystemStoreModel::fromStore(*store))
                           .vagent.epistemic.validate();
  ASSERT_FALSE(checked);
  EXPECT_EQ(xanadu::vagent::runtime::epistemicLimitErrorKey(checked.error()),
            kGateFault);
}

TEST(RealRowsTest, AnEditedLeaseFractionReachesTheSettingsTheExecutorReads) {
  auto store = seededStore();
  auto head  = store->primaryCurrentVersion();
  head       = xanadu::setSetting(*store, head, "vagent.renew_fraction", 0.65);
  head = xanadu::setSetting(*store, head, "vagent.send_retry_interval", 2.5);
  store->repointCurrentVersion(head);
  const auto settings = xanadu::vagent::runtime::AgentSettings::fromModel(
      xanadu::SystemStoreModel::fromStore(*store));
  EXPECT_EQ(settings.renewFraction, 0.65);
  EXPECT_EQ(settings.sendRetryInterval, std::chrono::milliseconds{2500});
}

TEST(RealRowsTest, NoEpistemicKeyIsLeftWithTheFlatPrefix) {
  for (const auto &entry : xanadu::limitRegistry())
    EXPECT_FALSE(entry.key.starts_with("vagent.epistemic_")) << entry.key;
  for (const auto &spec :
       xanadu::defaultSettingSpecs(xanadu::SystemDocKind::Settings))
    EXPECT_FALSE(spec.name.starts_with("vagent.epistemic_")) << spec.name;
  EXPECT_TRUE(xanadu::findLimit("vagent.epistemic.history"));
  EXPECT_FALSE(xanadu::findLimit("vagent.epistemic_history"));
}

TEST(RealRowsTest, AKeyNothingReadsAnyMoreIsNamedWithoutItsValue) {
  auto store = seededStore();
  auto head  = store->primaryCurrentVersion();
  // What a user's store holds after the rename: the old key, with a value.
  xanadu::SettingSpec old{.name    = "vagent.epistemic_history",
                          .notes   = "a row nobody reads",
                          .schemas = {{.expectedTypes = {"integer"},
                                       .defaultValues = {std::int64_t{777}}}}};
  head = xanadu::ensureSetting(*store, head, old);
  store->repointCurrentVersion(head);
  const auto before = store->opCount();
  const auto model  = xanadu::SystemStoreModel::fromStore(*store);
  EXPECT_EQ(xanadu::unknownVagentKeys(model),
            (std::vector<std::string>{"vagent.epistemic_history"}));
  // A seeded store alone has none.
  EXPECT_TRUE(xanadu::unknownVagentKeys(
                  xanadu::SystemStoreModel::fromStore(*seededStore()))
                  .empty());
  // The warning is a log line; it neither writes nor guesses a name.
  xanadu::warnUnknownVagentKeys(model);
  EXPECT_EQ(store->opCount(), before);
}

std::vector<const xanadu::LimitEntry *> realRows() {
  std::vector<const xanadu::LimitEntry *> rows;
  for (const auto &entry : xanadu::limitRegistry())
    if (entry.real) rows.push_back(&entry);
  return rows;
}

TEST(RealRowsTest, TheRegistryHoldsExactlyTheRealRows) {
  std::vector<std::string> keys;
  for (const auto *row : realRows()) keys.emplace_back(row->key);
  std::ranges::sort(keys);
  EXPECT_EQ(keys, (std::vector<std::string>{
                      "vagent.epistemic.clock_repair_fraction",
                      "vagent.epistemic.freeze_majority",
                      "vagent.epistemic.gate_fault_fraction",
                      "vagent.epistemic.gate_slow_fraction",
                      "vagent.epistemic.gate_suspect_fraction",
                      "vagent.epistemic.suspect_fraction",
                      "vagent.epistemic.time_suspect_fraction",
                      "vagent.maintain_backoff", "vagent.renew_fraction",
                      "vagent.send_retry_interval"}));
}

TEST(RealRowsTest, EveryRealRowCarriesItsRangeInTheSchemaTheNotesAndTheEditor) {
  auto store       = seededStore();
  auto head        = store->primaryCurrentVersion();
  const auto model = xanadu::SystemStoreModel::fromStore(*store, head);
  const auto specs = xanadu::seedLimitSpecs();
  for (const auto *row : realRows()) {
    const xanadu::RealBounds expected{.min = row->realMin, .max = row->realMax};
    const auto spec = std::ranges::find(specs, std::string{row->key},
                                        &xanadu::SettingSpec::name);
    ASSERT_NE(spec, specs.end()) << row->key;
    EXPECT_EQ(spec->schemas.front().expectedTypes.front(), "float");
    EXPECT_EQ(spec->schemas.front().realBounds.front(), expected) << row->key;
    EXPECT_EQ(spec->schemas.front().defaultValues.front(),
              xanadu::CellValue{row->realFallback})
        << row->key;
    const auto entry = model.find(row->key);
    ASSERT_TRUE(entry) << row->key;
    EXPECT_EQ(entry->schema.alternatives.front().realBounds.front(), expected)
        << row->key;
    const auto range = "range: " + xanadu::formatLimitReal(row->realMin) +
                       " to " + xanadu::formatLimitReal(row->realMax);
    EXPECT_THAT(row->notes, HasSubstr(range)) << row->key;
    EXPECT_THAT(entry->notes, HasSubstr(range)) << row->key;
    EXPECT_THAT(row->notes, testing::StartsWith("Role: ")) << row->key;
    EXPECT_THAT(row->notes, HasSubstr("(unit: ")) << row->key;

    // The editor: one step outside either end is refused, the ends are values.
    const auto below = std::nextafter(row->realMin, -1e308);
    const auto above = std::nextafter(row->realMax, 1e308);
    if (std::isfinite(below))
      EXPECT_ANY_THROW((void)xanadu::setSetting(*store, head, row->key, below))
          << row->key;
    if (std::isfinite(above))
      EXPECT_ANY_THROW((void)xanadu::setSetting(*store, head, row->key, above))
          << row->key;
    for (const double edge : {row->realMin, row->realMax}) {
      auto edited     = xanadu::setSetting(*store, head, row->key, edge);
      const auto read = xanadu::SystemStoreModel::fromStore(*store, edited)
                            .getDouble(row->key, -1.0);
      EXPECT_TRUE(sameBits(read, edge)) << row->key;
    }
  }
}

TEST(RealRowsTest, TheReaderRefusesAHandEditedRealOutsideItsRangeAndNamesIt) {
  for (const auto *row : realRows()) {
    for (const double bad : {std::nextafter(row->realMin, -1e308),
                             std::nextafter(row->realMax, 1e308)}) {
      if (!std::isfinite(bad)) continue;
      auto store       = seededStore();
      auto head        = store->primaryCurrentVersion();
      const auto model = xanadu::SystemStoreModel::fromStore(*store, head);
      const auto entry = model.find(row->key);
      ASSERT_TRUE(entry && entry->value.valueCells.size() == 1) << row->key;
      head = store->setScalar(head, entry->value.valueCells.front(), bad);
      store->repointCurrentVersion(head);
      const auto loaded = xanadu::EngineLimits::load(
          xanadu::SystemStoreModel::fromStore(*store));
      ASSERT_EQ(loaded.refused.size(), 1U) << row->key;
      EXPECT_EQ(loaded.refused.front().key, row->key);
      // The default stands.
      EXPECT_EQ(loaded.limits.number(row->key),
                std::optional<xanadu::LimitValue>{row->realFallback})
          << row->key;
    }
  }
}

} // namespace
