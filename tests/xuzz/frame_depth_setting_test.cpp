/**
 * @file frame_depth_setting_test.cpp
 * @brief DEPTHTAIL-a of design/projects/vortex-closure-recursion.md section 8:
 * `FrameLimits::maxDepth` is the `vortex.frame.max_depth` setting. The default
 * is the 128 it always was, a store that sets a higher or a lower depth
 * changes where a recursion stops, and a value that is not a positive integer
 * is refused (by the row's schema when it is written, by the host's reader
 * when it is read).
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "common/ui/vortex_host.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/system_docs.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"

namespace zigzag::vortex {
namespace {

using testing::HasSubstr;
namespace keys = xanadu::settings;

/// A settings store holding the one row @p name with @p value.
std::unique_ptr<xanadu::Store>
storeWith(const std::string_view name, const xanadu::CellValue &value,
          const std::string_view type = "integer") {
  auto owned  = std::make_unique<xanadu::Store>();
  auto &store = *owned;
  store.setSystem(true);
  auto head = xanadu::initializeSystemStoreGenesis(
      store, xanadu::SystemDocKind::Settings);
  xanadu::SettingSpec spec;
  spec.name  = std::string{name};
  spec.notes = "test";
  spec.schemas.push_back({{std::string{type}}, {value}});
  head = xanadu::ensureSetting(store, head, spec);
  store.repointCurrentVersion(head);
  return owned;
}

/// sum(n) = n + sum(n - 1) through `$self`: one frame per level, not a tail
/// call, so the depth it needs is n plus the program's own frame.
std::string sumTo(const int n) {
  return "let $f := \\($n) { if $n > 0 return ($n + $self($n + -1)) else "
         "return (0) }; return $f(" +
         std::to_string(n) + ")";
}

std::optional<std::int64_t> runSum(VortexHost &host, const int n,
                                   std::string *message = nullptr) {
  const auto result = host.executeVQLChecked(sumTo(n));
  if (!result) {
    if (message) *message = result.error().message;
    return std::nullopt;
  }
  return result->size() == 1 ? host.arena().asInt64(result->front())
                             : std::nullopt;
}

TEST(FrameDepthSettingTest, TheDefaultIsTheOneHundredAndTwentyEightItWas) {
  EXPECT_EQ(defaultFrameMaxDepth, 128U);
  EXPECT_EQ(FrameLimits{}.maxDepth, defaultFrameMaxDepth);
  EXPECT_EQ(VortexHostConfig{}.frameMaxDepth, defaultFrameMaxDepth);
  const auto specs =
      xanadu::defaultSettingSpecs(xanadu::SystemDocKind::Settings);
  const auto row =
      std::ranges::find(specs, std::string{keys::kVortexFrameMaxDepth},
                        &xanadu::SettingSpec::name);
  ASSERT_NE(row, specs.end()) << "the row is seeded";
  ASSERT_EQ(row->schemas.size(), 1U);
  EXPECT_EQ(row->schemas.front().expectedTypes,
            std::vector<std::string>{"integer"});
  ASSERT_EQ(row->schemas.front().defaultValues.size(), 1U);
  EXPECT_EQ(row->schemas.front().defaultValues.front(),
            xanadu::CellValue{static_cast<std::int64_t>(defaultFrameMaxDepth)});
  EXPECT_THAT(row->notes, HasSubstr("frames"));
}

TEST(FrameDepthSettingTest, ADefaultHostStopsARecursionWhereItAlwaysDid) {
  VortexHost host;
  EXPECT_EQ(host.vm().frameLimits().maxDepth, defaultFrameMaxDepth);
  EXPECT_EQ(runSum(host, 100), std::optional<std::int64_t>{5050});
  std::string message;
  EXPECT_FALSE(runSum(host, 200, &message));
  EXPECT_THAT(message, HasSubstr("activation frame depth limit exceeded"));
}

TEST(FrameDepthSettingTest, AHigherConfiguredDepthLetsADeeperRecursionRun) {
  const auto store = storeWith(keys::kVortexFrameMaxDepth, std::int64_t{600});
  EXPECT_EQ(VortexHostConfig::fromStore(*store).frameMaxDepth, 600U);
  VortexHost host;
  host.loadConfigFromStore(*store);
  EXPECT_EQ(host.vm().frameLimits().maxDepth, 600U);
  EXPECT_EQ(runSum(host, 500), std::optional<std::int64_t>{125250});
  std::string message;
  EXPECT_FALSE(runSum(host, 700, &message));
  EXPECT_THAT(message, HasSubstr("activation frame depth limit exceeded"));
}

TEST(FrameDepthSettingTest, ALowerConfiguredDepthStopsARecursionSooner) {
  const auto store = storeWith(keys::kVortexFrameMaxDepth, std::int64_t{10});
  VortexHost host;
  host.loadConfigFromStore(*store);
  EXPECT_EQ(runSum(host, 8), std::optional<std::int64_t>{36});
  std::string message;
  EXPECT_FALSE(runSum(host, 20, &message));
  EXPECT_THAT(message, HasSubstr("activation frame depth limit exceeded"));
}

TEST(FrameDepthSettingTest, AWorkerContextHoldsTheConfiguredDepthToo) {
  const auto store = storeWith(keys::kVortexFrameMaxDepth, std::int64_t{42});
  VortexHost host;
  host.loadConfigFromStore(*store);
  EXPECT_EQ(host.makeWorkerContext().vm.frameLimits().maxDepth, 42U);
}

TEST(FrameDepthSettingTest, ASettingThatIsNotAPositiveIntegerIsNotTaken) {
  // Zero would refuse every call, and a negative number is not a depth: the
  // reader keeps the default, as it does for the other limits.
  for (const std::int64_t value : {std::int64_t{0}, std::int64_t{-5}}) {
    const auto store = storeWith(keys::kVortexFrameMaxDepth, value);
    EXPECT_EQ(VortexHostConfig::fromStore(*store).frameMaxDepth,
              defaultFrameMaxDepth)
        << value;
  }
  const auto text =
      storeWith(keys::kVortexFrameMaxDepth, std::string{"deep"}, "string");
  EXPECT_EQ(VortexHostConfig::fromStore(*text).frameMaxDepth,
            defaultFrameMaxDepth);
}

TEST(FrameDepthSettingTest, TheRowsSchemaRefusesAValueThatIsNotAnInteger) {
  const auto specs =
      xanadu::defaultSettingSpecs(xanadu::SystemDocKind::Settings);
  const auto row =
      std::ranges::find(specs, std::string{keys::kVortexFrameMaxDepth},
                        &xanadu::SettingSpec::name);
  ASSERT_NE(row, specs.end());
  const xanadu::SettingSchema schema{.alternatives = row->schemas};
  std::string error;
  const auto accepts = [&](const xanadu::CellValue &value) {
    return xanadu::SystemStoreModel::validate(
        schema, std::span<const xanadu::CellValue>{&value, 1}, &error);
  };
  EXPECT_TRUE(accepts(std::int64_t{256}));
  EXPECT_FALSE(accepts(std::string{"deep"}));
  EXPECT_FALSE(accepts(2.5));
}

} // namespace
} // namespace zigzag::vortex
