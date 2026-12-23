#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <string_view>
#include <tuple>

#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"

namespace {
using namespace zigzag::vortex;

/// The entry cell exported as @p qualified ("std:<module>/<symbol>"), found
/// on the d.stdlib rank as a host would resolve it.
[[nodiscard]] std::optional<zigzag::CellRef>
resolveStd(const zigzag::vortex::VortexCore &core, std::string_view qualified) {
  namespace abi    = zigzag::vortex::abi;
  const auto slash = qualified.rfind('/');
  if (slash == std::string_view::npos) return std::nullopt;
  const auto module = abi::findModuleByPath(core, qualified.substr(0, slash));
  const auto dims   = abi::findModuleDimensions(core);
  if (!module || !dims) return std::nullopt;
  const auto symbol = abi::resolveExport(
      core, *dims, *module, std::string(qualified.substr(slash + 1)));
  if (!symbol) return std::nullopt;
  // The export is a symbol cell; the routine is the entry it names.
  return abi::exportEntry(core, *symbol);
}

TEST(VagentEpistemicExports, SymbolsAreRealExecutableNumericGraphs) {
  zigzag::ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
  VortexStdLib library{core, vm};
  for (const auto &[name, kind, input, expected] :
       {std::tuple{"std:math/exp", OpcodeKind::Exp, 0.0, 1.0},
        std::tuple{"std:math/ln", OpcodeKind::Ln, 1.0, 0.0},
        std::tuple{"std:math/sqrt", OpcodeKind::Sqrt, 9.0, 3.0}}) {
    const auto entry = resolveStd(core, name);
    ASSERT_TRUE(entry) << name;
    EXPECT_EQ(vm.getOpcodeKind(*entry), kind);
    const auto args    = library.routineInputs(*entry);
    const auto outputs = library.routineOutputs(*entry);
    ASSERT_EQ(args.size(), 1U);
    ASSERT_EQ(outputs.size(), 1U);
    ASSERT_TRUE(core.writeValue(args.front(), 0, std::nullopt, input));
    const auto result = vm.run(vm.spawnCursor(*entry));
    ASSERT_TRUE(result.success) << result.errorMessage;
    const auto value = core.render(outputs.front());
    ASSERT_TRUE(value);
    ASSERT_TRUE(std::holds_alternative<double>(*value));
    EXPECT_DOUBLE_EQ(std::get<double>(*value), expected);
    // A host invocation may not reuse a previous argument on an arity error.
    EXPECT_TRUE(library.serviceHostOp(*entry, {}).empty());
    EXPECT_TRUE(library.serviceHostOp(*entry, {input, input}).empty());
  }
}
} // namespace
