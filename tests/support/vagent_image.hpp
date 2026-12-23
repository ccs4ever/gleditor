#pragma once

// A VAgent program lowered and registered in place: the template module is
// built in the lowering core and its agent registered on that core's home,
// the shape the executor reads (module ABI §11.3). Suites that drive turns
// over the lowering context use this; the runner instantiates an image
// instead.

#include <expected>
#include <vector>

#include "common/xanadu/vagent/decls.hpp"
#include "common/xanadu/vagent/module.hpp"

namespace xanadu::vagent::test {

[[nodiscard]] inline std::expected<LoweredImage, std::vector<Diagnostic>>
lowerRegistered(const Program &program, zigzag::vortex::VortexCore &core,
                zigzag::vortex::VortexVM &vm, ScalarCompilerLimits limits = {},
                Expansion *expansion                = nullptr,
                const FragmentInfoMap *fragmentInfo = nullptr) {
  auto image = lowerProgram(program, core, vm, std::move(limits), expansion,
                            fragmentInfo);
  if (!image || image->agentCell == noCell) return image;
  if (auto registered = registerInPlace(core, *image); !registered)
    return std::unexpected(std::vector<Diagnostic>{
        Diagnostic{.code   = DiagnosticCode::InvalidDeclaration,
                   .detail = registered.error(),
                   .loc    = {}}});
  return image;
}

} // namespace xanadu::vagent::test
