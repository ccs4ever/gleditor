#include <gtest/gtest.h>

#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "common/xanadu/vql/functor_capture.hpp"

namespace xanadu::vql {
namespace {

TEST(VQLFunctorCaptureTest, MorphismCreationLiteralsConsumeCopyBudget) {
  PathStep step;
  PathMorphism morphism;
  morphism.dimension.emplace();
  morphism.dimension->creates = {
      {.kind = CreateValue::Kind::Literal},
      {.kind = CreateValue::Kind::Literal},
  };
  step.selector = std::move(morphism);
  std::vector<PathStep> body{step};
  const auto emptyWork = functorCaptureCopyWork(body);
  const auto lookup =
      [](std::string_view) -> std::optional<std::span<const PathStep>> {
    return std::nullopt;
  };
  std::size_t baseline = 0;
  const auto measure   = [&](const std::size_t work) { baseline += work; };
  EXPECT_NO_THROW(captureFunctorApplications(body, lookup, measure));

  auto &creates =
      std::get<PathMorphism>(body.front().selector).dimension->creates;
  creates[0].literal = {std::string(1024, 'x')};
  creates[1].literal = {std::string(17, 'y')};
  EXPECT_EQ(functorCaptureCopyWork(body), emptyWork + 1041);

  std::size_t remaining = baseline + 1040;
  const auto charge     = [&](const std::size_t work) {
    if (work > remaining) throw std::runtime_error("copy budget exhausted");
    remaining -= work;
  };
  EXPECT_THROW(captureFunctorApplications(body, lookup, charge),
               std::runtime_error);
  remaining = baseline + 2 * 1041;
  EXPECT_NO_THROW(captureFunctorApplications(body, lookup, charge));
  EXPECT_EQ(remaining, 0u);
}

} // namespace
} // namespace xanadu::vql
