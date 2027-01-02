#include "common/xanadu/vagent/self_compiler.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <ranges>

#include "common/xanadu/vagent/frontend.hpp"
#include "common/xanadu/vagent/inlang_stage.hpp"

namespace xanadu::vagent {

namespace {

/// The stages that StagedDriver runs itself. The others are made when a source
/// first needs them (runInlangStage).
constexpr std::array<std::string_view, 2> kReaders{"lexer", "exprparse"};

} // namespace

std::expected<void, std::string> SelfCompiler::addReaders() {
  if (ready_) return {};
  for (const auto stage : kReaders) {
    const auto source = stageSource(stage);
    if (!source) return std::unexpected(source.error());
    if (const auto added = driver_.addModule(*source); !added)
      return std::unexpected(
          std::format("the compiler's {}.vagent: {}", stage,
                      formatDiagnostic(added.error().front())));
  }
  ready_ = true;
  return {};
}

bool declaresAgent(const Program &program) {
  return std::ranges::contains(program.declarations, DeclKind::Agent,
                               &Decl::kind);
}

std::expected<LoweredImage, std::vector<std::string>>
SelfCompiler::compile(const std::string_view source, const bool toRun) {
  const auto resolver = moduleImports(context().vm);
  // checker.vagent lets some mistakes through that the C++ checker refuses, and
  // such a program would run and answer wrongly.
  const auto checked = vagent::compile(source, {}, &resolver);
  if (!checked)
    return std::unexpected(checked.error() |
                           std::views::transform(formatDiagnostic) |
                           std::ranges::to<std::vector>());
  if (toRun && !declaresAgent(*checked))
    return std::unexpected(std::vector<std::string>{"it declares no agent"});
  if (const auto ready = addReaders(); !ready)
    return std::unexpected(std::vector{ready.error()});
  return driver_.compileModule(source, &resolver);
}

} // namespace xanadu::vagent
