#ifndef TESTS_SUPPORT_VAGENT_COMPILERS_HPP
#define TESTS_SUPPORT_VAGENT_COMPILERS_HPP

/// @file vagent_compilers.hpp
/// @brief A VAgent program compiled by either of the two compilers, for tests
///        that want the same of both.

#include <expected>
#include <string>
#include <string_view>

#include <gtest/gtest.h>

#include "common/xanadu/vagent/decls.hpp"
#include "common/xanadu/vagent/frontend.hpp"
#include "common/xanadu/vagent/inlang_program.hpp"
#include "common/xanadu/vagent/meta.hpp"
#include "common/xanadu/vagent/parser.hpp"
#include "common/xanadu/vagent/r1_ast.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"

namespace test_support {

/// The compiler written in C++, or the one written in VAgent.
enum class VagentCompiler { Cpp, InLanguage };

inline std::string
compilerName(const testing::TestParamInfo<VagentCompiler> &info) {
  return info.param == VagentCompiler::Cpp ? "Cpp" : "InLanguage";
}

/// The image of @p source for a module, made on @p core. An error is the first
/// reason why there is none.
inline std::expected<xanadu::vagent::LoweredImage, std::string>
vagentImage(const VagentCompiler compiler, const std::string_view source,
            zigzag::vortex::VortexCore &core, zigzag::vortex::VortexVM &vm,
            const xanadu::vagent::ImportResolver *const imports) {
  namespace vagent = xanadu::vagent;
  if (compiler == VagentCompiler::Cpp) {
    auto artifacts = vagent::compileArtifacts(source, {}, imports);
    if (!artifacts) return std::unexpected(artifacts.error().front().detail);
    auto image =
        vagent::lowerProgram(artifacts->program, core, vm, {},
                             &artifacts->expansion, &artifacts->fragmentInfo);
    if (!image) return std::unexpected(image.error().front().detail);
    // A body that this compiler leaves out is refused by the other.
    if (!image->unlowered.empty())
      return std::unexpected(image->unlowered.front().why.detail);
    return *std::move(image);
  }
  auto &arena = core.arena();
  vagent::Parser parser(source, {});
  const auto parsed = parser.parseProgram();
  if (!parsed) return std::unexpected(parsed.error().detail);
  const auto tree = vagent::marshalProgramToR1(arena, core, *parsed);
  if (!tree) return std::unexpected(tree.error());
  auto binds = vagent::mintMetaBindSet(arena, core, core.home(),
                                       arena.makeCell("compiler"));
  if (!binds) return std::unexpected(binds.error());
  binds->limits.maxRegisterOps     = 8192;
  binds->limits.maxRegisteredHeads = 1024;
  vagent::MetaRuntime meta(core, vm, *std::move(binds));
  auto image =
      vagent::compileInlangModule(arena, core, vm, meta, *tree, imports);
  if (!image) return std::unexpected(image.error().front());
  return *std::move(image);
}

} // namespace test_support

#endif // TESTS_SUPPORT_VAGENT_COMPILERS_HPP
