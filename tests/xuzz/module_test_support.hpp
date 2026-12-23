/**
 * @file module_test_support.hpp
 * @brief Small modules for the module ABI data-layer suites: an arena with a
 *        core and a VM, and a code chain to export.
 */
#pragma once

#include <gtest/gtest.h>

#include <cstdint>
#include <string>

#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_identity.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/opcode_kind.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace module_test {

using namespace zigzag;
using namespace zigzag::vortex;
using namespace zigzag::vortex::abi;

struct Engine {
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
};

/// Two instructions: `Add constant -> out` then `Halt`, the constant an Int64
/// that @p constant sets, so two chains differ only by it.
struct Chain {
  CellRef entry;
  CellRef halt;
};

template <class E = Engine>
Chain makeChain(E &engine, const std::int64_t constant = 7) {
  const CellRef value = engine.arena.makeScalarCell(constant);
  const CellRef out   = engine.arena.makeCell();
  const CellRef add   = engine.vm.mintOpcode(OpcodeKind::Add, "#ADD");
  engine.core.bindInput(add, value);
  engine.core.bindInput(add, value);
  engine.core.bindOutput(add, out);
  const CellRef halt = engine.vm.mintOpcode(OpcodeKind::Halt, "#HALT");
  EXPECT_TRUE(
      engine.arena.link(add, engine.core.dims().spin, DimVector::POS, halt));
  return {.entry = add, .halt = halt};
}

inline RoutineDescriptor wingRoutine() {
  return RoutineDescriptor{.convention = CallConvention::WingRoutine};
}

/// A module over one chain with one Routine export named @p name.
template <class E = Engine>
ModuleBuilder oneRoutine(E &engine, const std::string &path,
                         const std::string &name     = "f",
                         const std::int64_t constant = 7) {
  const Chain chain = makeChain(engine, constant);
  auto builder      = ModuleBuilder::create(engine.core, path, "1.0");
  EXPECT_TRUE(builder) << builder.error().message;
  const auto def = builder->addDefinition(chain.entry);
  EXPECT_TRUE(def);
  EXPECT_TRUE(builder->addOp(chain.entry));
  EXPECT_TRUE(builder->addOp(chain.halt));
  EXPECT_TRUE(builder->addExport({.key        = name,
                                  .kind       = SymbolKind::Routine,
                                  .definition = *def,
                                  .routine    = wingRoutine()}));
  return std::move(*builder);
}

inline Result<ModuleClosure>
walk(Engine &engine, const CellRef module,
     const std::size_t maxCells = RuntimeLimits{}.moduleMaxClosureCells) {
  const auto dims = dimensionRank(engine.core);
  return walkModuleClosure(engine.arena, nullptr,
                           {.module     = module,
                            .home       = engine.core.home(),
                            .dimensions = dims,
                            .maxCells   = maxCells});
}

} // namespace module_test
