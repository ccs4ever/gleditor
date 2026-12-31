/**
 * @file vpl_module_test.cpp
 * @brief A VPL compilation as a module (vortex-module-abi.md §9.5, §11.2):
 *        the result as a View export whose `vpl.view` record keeps its axes,
 *        reversed flags, bounds, enclosure and dependencies as cells.
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_link.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/module_promotion.hpp"
#include "common/xanadu/vortex/module_runtime.hpp"
#include "common/xanadu/vpl/compiler.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace xanadu::vpl {
namespace {

namespace abi = zigzag::vortex::abi;
using test_support::AbiFixture;
using zigzag::CellRef;
using zigzag::vortex::FaultKind;

[[nodiscard]] CompilationOptions exporting(std::string view = "main") {
  CompilationOptions options;
  options.module = CompilationOptions::ModuleBuild{
      .path = "vpl:view", .version = "1", .view = std::move(view)};
  return options;
}

/// A compiled and built module in a core of its own, with its View's record.
struct Built {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  CompilationResult compiled;
  std::optional<CellRef> record;

  explicit Built(const std::string &source) {
    VPLCompiler compiler(core, vm);
    compiled = compiler.compile(source, exporting());
    EXPECT_TRUE(compiled.success) << compiled.errorMessage;
    if (!compiled.module) return;
    const auto built = compiled.module->build();
    EXPECT_TRUE(built) << built.error().message;
    if (!built) return;
    const auto dims = abi::findModuleDimensions(core);
    EXPECT_TRUE(dims);
    const auto symbol =
        abi::resolveExport(core, *dims, built->module, abi::ExportKey{"main"});
    EXPECT_TRUE(symbol) << symbol.error().message;
    if (!symbol) return;
    const auto entry = abi::exportEntry(core, *symbol);
    EXPECT_TRUE(entry);
    if (entry) record = *entry;
  }

  [[nodiscard]] ViewPayloadDimensions fields() {
    return ensureViewPayloadDimensions(core);
  }
  /// The cell @p row names from @p owner, through its reference cell.
  [[nodiscard]] std::optional<CellRef> named(const CellRef owner,
                                             const zigzag::DimRef row) {
    const auto cell = arena.linked(owner, row, false);
    if (!cell) return std::nullopt;
    return arena.handleTarget(*cell);
  }
  [[nodiscard]] std::vector<CellRef> axes() {
    std::vector<CellRef> out;
    const auto first = arena.linked(*record, fields().axis, false);
    if (!first) return out;
    out.push_back(*first);
    for (const CellRef axis :
         zigzag::rankAfter(arena, *first, core.dims().step))
      out.push_back(axis);
    return out;
  }
  [[nodiscard]] std::optional<bool> flag(const CellRef owner,
                                         const zigzag::DimRef row) {
    const auto cell = arena.linked(owner, row, false);
    if (!cell) return std::nullopt;
    return arena.asBool(*cell);
  }
};

TEST(VPLModuleTest, TheResultIsAViewWhoseRecordNamesItsOrigin) {
  Built m("⍳5");
  ASSERT_TRUE(m.record);
  EXPECT_EQ(m.named(*m.record, m.fields().origin),
            m.compiled.resultSlots.at(0));
  const auto axes = m.axes();
  ASSERT_EQ(axes.size(), 1U);
  EXPECT_EQ(m.arena.handleTarget(axes[0]), m.core.resolveDimension("d.1"));
  EXPECT_EQ(m.flag(axes[0], m.fields().negward), false);
  EXPECT_EQ(m.flag(axes[0], m.fields().reversed), false);
  EXPECT_FALSE(m.arena.linked(axes[0], m.fields().bound, false));
  EXPECT_EQ(m.flag(*m.record, m.fields().enclosed), false);
}

TEST(VPLModuleTest, AReversedAxisKeepsItsFlag) {
  Built m("⌽ ⍳5");
  ASSERT_TRUE(m.record);
  const auto axes = m.axes();
  ASSERT_EQ(axes.size(), 1U);
  EXPECT_EQ(m.flag(axes[0], m.fields().reversed), true);
}

TEST(VPLModuleTest, ATakeKeepsItsBoundRegister) {
  Built m("3↑⍳5");
  ASSERT_TRUE(m.record);
  const auto axes = m.axes();
  ASSERT_EQ(axes.size(), 1U);
  const auto bound = m.named(axes[0], m.fields().bound);
  ASSERT_TRUE(bound) << "a bounded axis is never flattened";
  ASSERT_LT(0U, m.compiled.resultBounds.size());
  EXPECT_EQ(bound, m.compiled.resultBounds[0]);
}

TEST(VPLModuleTest, AnEnclosedResultSaysSo) {
  Built m("⊂ ⍳5");
  ASSERT_TRUE(m.record);
  EXPECT_EQ(m.flag(*m.record, m.fields().enclosed), true);
}

TEST(VPLModuleTest, ADimensionResultRefusesByName) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core(arena);
  zigzag::vortex::VortexVM vm(core);
  VPLCompiler compiler(core, vm);
  const auto compiled = compiler.compile("d.1", exporting());
  ASSERT_FALSE(compiled.success);
  EXPECT_NE(compiled.errorMessage.find("a dimension value is compile-time "
                                       "structure with no cells to export as "
                                       "a view"),
            std::string::npos)
      << compiled.errorMessage;
}

TEST(VPLModuleTest, CompilingAModuleLinksNothingOffHome) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core(arena);
  zigzag::vortex::VortexVM vm(core);
  VPLCompiler compiler(core, vm);
  const auto compiled = compiler.compile("⍳3", exporting());
  ASSERT_TRUE(compiled.success) << compiled.errorMessage;
  EXPECT_FALSE(compiled.cursor);
  EXPECT_FALSE(arena.linked(core.home(), core.dims().spin, false));
}

TEST(VPLModuleTest, AContextWithoutTheViewSchemaRefusesTheModule) {
  AbiFixture f;
  VPLCompiler compiler(f.core, f.vm);
  auto compiled = compiler.compile("⍳4", exporting());
  ASSERT_TRUE(compiled.success) << compiled.errorMessage;
  ASSERT_TRUE(compiled.module);
  // The vpl.view block is required: a host that cannot read it cannot take
  // the module (§6.2, §9.5).
  const auto made = compiled.module->finish(*f.context, {});
  ASSERT_FALSE(made);
  EXPECT_EQ(made.error().kind, FaultKind::Unsupported);
  EXPECT_NE(made.error().message.find(std::string{kViewPayload}),
            std::string::npos)
      << made.error().message;
}

TEST(VPLModuleTest, TheViewReadsThroughTheAbiAsACopyOfItsRecord) {
  AbiFixture f;
  registerPayloadSchemas(*f.runtime);
  VPLCompiler compiler(f.core, f.vm);
  auto compiled = compiler.compile("⌽ ⍳4", exporting());
  ASSERT_TRUE(compiled.success) << compiled.errorMessage;
  ASSERT_TRUE(compiled.module);
  auto made = compiled.module->finish(*f.context, {});
  ASSERT_TRUE(made) << made.error().message;
  const auto info = f.context->inspect(*made);
  ASSERT_TRUE(info);
  // The view, and the Generators another frontend reads its cells through, one
  // by one or as one list.
  ASSERT_EQ(info->exports.size(), 3U);
  const auto kindOf = [&](const std::string &name) {
    const auto found = std::ranges::find(info->exports, abi::ExportKey{name},
                                         &abi::ExportInfo::key);
    return found == info->exports.end()
               ? std::nullopt
               : std::optional<abi::SymbolKind>{found->kind};
  };
  EXPECT_EQ(kindOf("main"), abi::SymbolKind::View);
  EXPECT_EQ(kindOf(abi::viewCellsKey("main")), abi::SymbolKind::Generator);
  EXPECT_EQ(kindOf(abi::viewListKey("main")), abi::SymbolKind::Generator);
  auto done = f.context->publish(std::nullopt, std::array{*made}, {});
  ASSERT_TRUE(done) << done.error().message;
  auto instance = f.context->instantiate(done->set, *info->id, {});
  ASSERT_TRUE(instance) << instance.error().message;
  auto symbol =
      f.context->resolve(done->set, "vpl:view", abi::ExportKey{"main"});
  ASSERT_TRUE(symbol) << symbol.error().message;
  const auto published = abi::symbolEntry(*f.context, *symbol);
  ASSERT_TRUE(published);

  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto read = f.context->readExport(*scope, *symbol, *instance);
  ASSERT_TRUE(read) << read.error().message;
  const auto *view = std::get_if<abi::ViewHandle>(&read->view());
  ASSERT_NE(view, nullptr);
  const auto copy = abi::viewOf(*f.context, *view);
  ASSERT_TRUE(copy) << copy.error().message;
  EXPECT_NE(*copy, *published) << "a copy, never an alias into the module";
  const auto fields = ensureViewPayloadDimensions(f.core);
  EXPECT_TRUE(f.arena.linked(*copy, fields.origin, false));
  const auto axis = f.arena.linked(*copy, fields.axis, false);
  ASSERT_TRUE(axis);
  const auto reversed = f.arena.linked(*axis, fields.reversed, false);
  ASSERT_TRUE(reversed);
  EXPECT_EQ(f.arena.asBool(*reversed), true);
}

TEST(VPLModuleTest, AViewAnchoredOnHomeRefusesAtPromotion) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core(arena);
  zigzag::vortex::VortexVM vm(core);
  VPLCompiler compiler(core, vm);
  // The dyadic iota appends to home's own d.1 rank, which no module carries.
  auto compiled = compiler.compile("5⍳d.1", exporting());
  ASSERT_TRUE(compiled.success) << compiled.errorMessage;
  ASSERT_TRUE(compiled.module);
  const auto built = compiled.module->build();
  ASSERT_TRUE(built) << built.error().message;
  Store store(std::make_shared<UserPermascroll>());
  const auto exported = abi::exportModule(core, built->module, store, {});
  ASSERT_FALSE(exported);
  EXPECT_EQ(exported.error().kind, FaultKind::Unresolved);
}

} // namespace
} // namespace xanadu::vpl
