/**
 * @file language_limits_test.cpp
 * @brief Card L3 of design/projects/limits-as-settings.md, the VQL and vlace
 * half: the compile and static ceilings and the vlace nesting and closure
 * ceilings are `system://settings` rows. Each is seeded with the value it had
 * as a constant, bites when edited, reaches a live host, and a stop carries
 * its row's key as data.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

#include "common/ui/vortex_host.hpp"
#include "common/xanadu/limits.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/system_docs.hpp"
#include "common/xanadu/vlace/driver.hpp"
#include "common/xanadu/vlace/run_limits.hpp"
#include "common/xanadu/vql/compile_limits.hpp"

namespace {

using testing::HasSubstr;

/// A row as it was a constant: its key and the value it had, written out here
/// so a changed default or a lost row fails.
struct Seeded {
  std::string_view key;
  std::int64_t value;
};

constexpr Seeded kSeeded[]{
    {"vql.compile.max_named_frame_variants", 1024},
    {"vql.compile.max_generated_opcodes", 100'000},
    {"vql.compile.max_frame_descriptor_records", 100'000},
    {"vql.compile.max_closed_functor_template_work", 1'000'000},
    {"vql.compile.max_closure_capture_work", 1'000'000},
    {"vql.compile.max_contract_emissions", 65'536},
    {"vql.contract.max_nodes", 65'536},
    {"vql.contract.max_nesting", 128},
    {"vql.static_functor.max_nodes", 100'000},
    {"vql.static_functor.max_depth", 256},
    {"vql.static_functor.max_work", 1'000'000},
    {"vql.frame_eligibility.max_nodes", 100'000},
    {"vql.frame_eligibility.max_depth", 256},
    {"vql.frame_eligibility.max_work", 1'000'000},
    {"vql.functor_capture.max_nodes", 100'000},
    {"vql.functor_capture.max_depth", 256},
    {"vql.shape.max_follow_depth", 64},
    {"vql.join.max_policy_bytes", 4096},
    {"vlace.expr.max_nesting", 1000},
    {"vlace.run.max_closure_values", 1 << 24},
    {"vlace.run.max_closure_environment_cells", 1 << 28},
};

std::unique_ptr<xanadu::Store> storeWith(const std::string_view name,
                                         const std::int64_t value) {
  auto owned  = std::make_unique<xanadu::Store>();
  auto &store = *owned;
  store.setSystem(true);
  auto head = xanadu::initializeSystemStoreGenesis(
      store, xanadu::SystemDocKind::Settings);
  xanadu::SettingSpec spec;
  spec.name  = std::string{name};
  spec.notes = "test";
  spec.schemas.push_back(
      {{std::string{"integer"}}, {xanadu::CellValue{value}}});
  head = xanadu::ensureSetting(store, head, spec);
  store.repointCurrentVersion(head);
  return owned;
}

constexpr std::string_view kSum =
    "let $f := \\($n) { if $n > 0 return ($n + $self($n + -1)) else "
    "return (0) }; return $f(20)";

TEST(LanguageLimitsTest, EveryRowIsSeededWithItsOldDefaultAndNamesItsRole) {
  for (const auto &[key, value] : kSeeded) {
    const auto row = xanadu::findLimit(key);
    ASSERT_TRUE(row) << key << " is not a registry row";
    EXPECT_EQ(row->get().fallback, value) << key;
    EXPECT_THAT(row->get().notes, HasSubstr("Role: ")) << key;
    EXPECT_THAT(row->get().notes, HasSubstr("(unit: ")) << key;
    EXPECT_EQ(xanadu::EngineLimits{}.value(key), value) << key;
  }
}

TEST(LanguageLimitsTest, TheOpcodeBudgetBitesAtAnEditedValueAndNamesItsRow) {
  zigzag::vortex::VortexHost host;
  EXPECT_TRUE(host.executeVQLChecked(std::string{kSum}));
  const auto store = storeWith("vql.compile.max_generated_opcodes", 3);
  host.loadConfigFromStore(*store);
  const auto stopped = host.executeVQLChecked(std::string{kSum});
  ASSERT_FALSE(stopped);
  EXPECT_EQ(stopped.error().limitKey, "vql.compile.max_generated_opcodes");
}

TEST(LanguageLimitsTest, AnEditedRowReachesTheLiveSnapshot) {
  const xanadu::vql::ScopedVqlCompileLimits restore{
      xanadu::vql::vqlCompileSnapshot(), *xanadu::vql::vqlCompileLimits()};
  auto limits = xanadu::EngineLimits{};
  ASSERT_TRUE(limits.set("vql.contract.max_nesting", 7));
  limits.applyLanguages();
  EXPECT_EQ(xanadu::vql::vqlCompileLimits()->contractMaxNesting, 7U);
}

TEST(LanguageLimitsTest, TheVlaceNestingRowBitesAndTheStopNamesIt) {
  const xanadu::vlace::ScopedVlaceLimits restore{
      xanadu::vlace::vlaceSnapshot(), *xanadu::vlace::vlaceSnapshot().get()};
  auto limits = xanadu::EngineLimits{};
  ASSERT_TRUE(limits.set("vlace.expr.max_nesting", 4));
  limits.applyLanguages();
  xanadu::vlace::Driver driver;
  driver.withTypeChecking(false);
  const auto stopped = driver.run("((((((((((1))))))))))");
  ASSERT_FALSE(stopped);
  EXPECT_EQ(stopped.error().limitKey, "vlace.expr.max_nesting");
}

} // namespace
