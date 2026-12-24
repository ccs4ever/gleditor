/**
 * @file vicon_module_test.cpp
 * @brief A Vicon program as a module (vortex-module-abi.md §11.4): `main`
 *        and one export stub per procedure, each a wing-bound Generator that
 *        yields at the program's VICON_HALT and resumes by failing, with
 *        std:goal as a dependency.
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/vicon/compiler.hpp"
#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/result_text.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace xanadu::vicon {
namespace {

namespace abi = zigzag::vortex::abi;
using test_support::AbiFixture;
using zigzag::vortex::FaultKind;

constexpr std::string_view kProcedures = R"(
procedure upto(n) 1 to n end
procedure chatty(n) write(n); n + 1 end
procedure forever() 1 to 1000000000 end
procedure pick(a, b) a | b end
5 | 6
)";

/// A program compiled in its own arena, then finished into the fixture's
/// context, published and instantiated.
struct Vicon : AbiFixture {
  zigzag::ArenaManifold sourceArena;
  zigzag::vortex::VortexCore sourceCore{sourceArena};
  zigzag::vortex::VortexVM sourceVm{sourceCore};
  Compiler compiler{sourceCore, sourceVm};
  CompiledProgram program{};
  struct Published {
    abi::ModuleSetHandle set;
    abi::InstanceHandle instance;
    abi::ModuleInfo info;
  };
  Published m;

  explicit Vicon(const std::string_view source = kProcedures)
      : m(load(source)) {}

  Published load(const std::string_view source) {
    compiler.withExports();
    auto compiled = compiler.compileSource(source);
    if (!compiled) throw std::runtime_error(compiled.error().detail);
    program     = *compiled;
    auto module = compiler.moduleOf(program, "lib:vicon", "1");
    if (!module) throw std::runtime_error(module.error().message);
    auto made = module->finish(*context, {});
    if (!made) throw std::runtime_error(made.error().message);
    auto inspected = context->inspect(*made);
    if (!inspected || !inspected->id) throw std::runtime_error("no module id");
    auto done = context->publish(std::nullopt, std::array{*made}, {});
    if (!done) throw std::runtime_error(done.error().message);
    std::ignore = context->release(*made);
    auto inst   = context->instantiate(done->set, *inspected->id, {});
    if (!inst) throw std::runtime_error(inst.error().message);
    return {done->set, *inst, std::move(*inspected)};
  }

  abi::CallableHandle bound(const std::string &name) {
    auto symbol = context->resolve(m.set, "lib:vicon", abi::ExportKey{name});
    if (!symbol) throw std::runtime_error(symbol.error().message);
    auto callee = context->bind(*symbol, m.instance);
    std::ignore = context->release(*symbol);
    if (!callee) throw std::runtime_error(callee.error().message);
    return *callee;
  }

  std::optional<std::int64_t> intOf(const abi::OwnedValue &value) {
    const abi::Value &v = value.view();
    if (const auto *i = std::get_if<std::int64_t>(&v)) return *i;
    const auto *ref = std::get_if<abi::Reference>(&v);
    if (ref == nullptr) return std::nullopt;
    auto read = context->read(ref->target);
    if (!read) return std::nullopt;
    if (const auto *i = std::get_if<std::int64_t>(&read->view())) return *i;
    return std::nullopt;
  }

  /// The Int64 items of @p name called with @p args, at most @p limit, and
  /// the outcome that ended the pulls (End unless the limit stopped them).
  struct Drained {
    std::vector<std::int64_t> items;
    bool ended{false};
  };
  Drained drain(const std::string &name, const std::vector<abi::Value> &args,
                const std::size_t limit = 100) {
    auto scope = context->beginScope({});
    EXPECT_TRUE(scope);
    const auto done     = context->invoke(*scope, {.callee       = bound(name),
                                                   .positional   = args,
                                                   .named        = {},
                                                   .budget       = {},
                                                   .cancellation = {}});
    const auto *yielded = std::get_if<abi::Yielded>(&done.outcome);
    EXPECT_NE(yielded, nullptr)
        << (std::holds_alternative<abi::Failed>(done.outcome)
                ? std::get<abi::Failed>(done.outcome).fault.message
                : "the call did not yield");
    Drained out;
    if (yielded == nullptr) return out;
    while (out.items.size() < limit) {
      const auto pulled = context->pull(yielded->stream, {});
      const auto *item  = std::get_if<abi::Item>(&pulled.outcome);
      if (item == nullptr) {
        out.ended = std::holds_alternative<abi::End>(pulled.outcome);
        EXPECT_TRUE(out.ended)
            << std::get<abi::Failed>(pulled.outcome).fault.message;
        break;
      }
      out.items.push_back(intOf(item->values.at(0)).value_or(-1));
    }
    EXPECT_TRUE(context->close(yielded->stream, abi::CloseMode::Abandon));
    EXPECT_TRUE(scope->end(abi::ScopeEnd::Rollback));
    return out;
  }
};

TEST(ViconModuleTest, MainAndEachProcedureAreGeneratorsOverWingStubs) {
  Vicon f;
  std::vector<std::string> names;
  for (const auto &exported : f.m.info.exports) {
    EXPECT_EQ(exported.kind, abi::SymbolKind::Generator);
    ASSERT_TRUE(exported.routine);
    EXPECT_EQ(exported.routine->convention, abi::CallConvention::WingRoutine);
    EXPECT_TRUE(exported.routine->yield);
    names.push_back(std::get<std::string>(exported.key));
  }
  std::ranges::sort(names);
  EXPECT_EQ(names, (std::vector<std::string>{"chatty", "forever", "main",
                                             "pick", "upto"}));
  ASSERT_EQ(f.m.info.dependencies.size(), 1U);
  const auto goal = f.context->lookup(f.m.set, "std:goal");
  ASSERT_TRUE(goal) << goal.error().message;
  EXPECT_EQ(*goal, f.m.info.dependencies.front().id);
}

TEST(ViconModuleTest, MainYieldsTheProgramsResults) {
  Vicon f;
  const auto main = f.drain("main", {});
  EXPECT_EQ(main.items, (std::vector<std::int64_t>{5, 6}));
  EXPECT_TRUE(main.ended);
}

TEST(ViconModuleTest, AProcedureOfThreeValuesYieldsThreeItemsThenEnd) {
  Vicon f;
  const auto three = f.drain("upto", {std::int64_t{3}});
  EXPECT_EQ(three.items, (std::vector<std::int64_t>{1, 2, 3}));
  EXPECT_TRUE(three.ended);
  // Zero results is End at once.
  const auto none = f.drain("upto", {std::int64_t{0}});
  EXPECT_TRUE(none.items.empty());
  EXPECT_TRUE(none.ended);
  const auto pick = f.drain("pick", {std::int64_t{8}, std::int64_t{9}});
  EXPECT_EQ(pick.items, (std::vector<std::int64_t>{8, 9}));
}

TEST(ViconModuleTest, AWriteInABodyGoesToTheHostAndIsNoResult) {
  Vicon f;
  std::string written;
  std::ignore =
      f.vm.setHostService(std::string{zigzag::vortex::kOutputService},
                          [&](const zigzag::vortex::HostRequest &request)
                              -> zigzag::vortex::HostAnswer {
                            written += zigzag::vortex::hostText(request);
                            return std::nullopt;
                          });
  const auto chatty = f.drain("chatty", {std::int64_t{4}});
  EXPECT_EQ(chatty.items, (std::vector<std::int64_t>{5}));
  EXPECT_TRUE(chatty.ended);
  EXPECT_EQ(written, "4\n");
}

TEST(ViconModuleTest, TwoResultsOfAnUnboundedProcedureLeaveBoundedState) {
  Vicon f;
  const auto before = f.context->retention().cells;
  for (int i = 0; i < 50; ++i) {
    const auto two = f.drain("forever", {}, 2);
    ASSERT_EQ(two.items, (std::vector<std::int64_t>{1, 2}));
  }
  // Each call's cells go with its rolled-back scope.
  EXPECT_LE(f.context->retention().cells, before + 64);
}

TEST(ViconModuleTest, ASurplusActualIsAnArityMismatch) {
  Vicon f;
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const std::vector<abi::Value> two{std::int64_t{1}, std::int64_t{2}};
  const auto done    = f.context->invoke(*scope, {.callee       = f.bound("upto"),
                                                  .positional   = two,
                                                  .named        = {},
                                                  .budget       = {},
                                                  .cancellation = {}});
  const auto *failed = std::get_if<abi::Failed>(&done.outcome);
  ASSERT_NE(failed, nullptr);
  EXPECT_EQ(abi::refusalOf(failed->fault), abi::RefusalReason::ArityMismatch);
}

/// A body named directly as a generator's entry reaches its Return, which
/// has no caller there, so verify refuses it, with or without a `write`.
void expectBodyRefused(const std::string_view source,
                       const std::string &procedure) {
  AbiFixture f;
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  Compiler compiler{core, vm};
  compiler.withExports();
  auto compiled = compiler.compileSource(source);
  ASSERT_TRUE(compiled) << compiled.error().detail;
  CompiledProgram bodyFirst = *compiled;
  for (auto &stub : bodyFirst.exports)
    for (const auto &[name, body] : bodyFirst.procedures)
      if (stub.name == procedure && name == procedure) stub.entry = body;
  auto module = compiler.moduleOf(bodyFirst, "lib:body", "1");
  ASSERT_TRUE(module) << module.error().message;
  const auto made = module->finish(*f.context, {});
  ASSERT_FALSE(made);
  EXPECT_EQ(abi::refusalOf(made.error()),
            abi::RefusalReason::MalformedDescriptor)
      << made.error().message;
}

TEST(ViconModuleTest, ABodyNamedAsAnExportEntryIsMalformed) {
  expectBodyRefused("procedure upto(n) 1 to n end\n0", "upto");
  expectBodyRefused("procedure chatty(n) write(n); n end\n0", "chatty");
}

TEST(ViconModuleTest, RecursionStaysRefused) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  Compiler compiler{core, vm};
  compiler.withExports();
  const auto compiled = compiler.compileSource("procedure f() f() end; f()");
  ASSERT_FALSE(compiled);
  EXPECT_EQ(compiled.error().code, CompileError::UnsupportedConstruct);
}

// A suspended program holds choice points, whose marks a build would
// truncate, so its resume state cannot be exported.
TEST(ViconModuleTest, ASuspendedProgramCannotBeExported) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  Compiler compiler{core, vm};
  compiler.withExports();
  const auto compiled = compiler.compileSource("1 to 3");
  ASSERT_TRUE(compiled);
  const auto cursor =
      compiler.stdlib().goalProduce(compiled->entry, compiled->haltOp, "vicon");
  ASSERT_TRUE(cursor);
  ASSERT_NE(arena.outstandingMarks(), 0U);
  auto module = compiler.moduleOf(*compiled, "lib:live", "1");
  ASSERT_TRUE(module) << module.error().message;
  const auto built = module->build();
  ASSERT_FALSE(built);
  EXPECT_EQ(built.error().kind, FaultKind::OpenScope);
}

TEST(ViconModuleTest, AProgramCompiledWithoutExportsHasNoModule) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  Compiler compiler{core, vm};
  const auto compiled = compiler.compileSource("1 to 3");
  ASSERT_TRUE(compiled);
  EXPECT_TRUE(compiled->exports.empty());
  const auto module = compiler.moduleOf(*compiled, "lib:none", "1");
  ASSERT_FALSE(module);
  EXPECT_EQ(module.error().kind, FaultKind::InvalidState);
}

// A Vicon generator uses choice points and no stream opcode, so the
// Stream-port limit of nested calls (OAF-12, OAF-15) does not reach it: a
// second instance's generator runs in a scope above an open stream. The
// stream's own instance refuses, since its image's cells are in use.
TEST(ViconModuleTest, AGeneratorRunsInAScopeAboveAnOpenStream) {
  Vicon f;
  // Instantiating mints cells, which an open scope refuses, so first.
  const auto second = f.context->instantiate(f.m.set, *f.m.info.id, {});
  ASSERT_TRUE(second) << second.error().message;
  auto symbol =
      f.context->resolve(f.m.set, "lib:vicon", abi::ExportKey{"upto"});
  ASSERT_TRUE(symbol);
  const auto other = f.context->bind(*symbol, *second);
  ASSERT_TRUE(other) << other.error().message;

  auto outer = f.context->beginScope({});
  ASSERT_TRUE(outer);
  const std::vector<abi::Value> three{std::int64_t{3}};
  const auto open    = f.context->invoke(*outer, {.callee       = f.bound("upto"),
                                                  .positional   = three,
                                                  .named        = {},
                                                  .budget       = {},
                                                  .cancellation = {}});
  const auto *stream = std::get_if<abi::Yielded>(&open.outcome);
  ASSERT_NE(stream, nullptr);
  const auto first = f.context->pull(stream->stream, {});
  ASSERT_TRUE(std::holds_alternative<abi::Item>(first.outcome));

  auto inner = f.context->beginScope({});
  ASSERT_TRUE(inner) << inner.error().message;
  const std::vector<abi::Value> two{std::int64_t{2}};
  const auto same  = f.context->invoke(*inner, {.callee       = f.bound("upto"),
                                                .positional   = two,
                                                .named        = {},
                                                .budget       = {},
                                                .cancellation = {}});
  const auto *busy = std::get_if<abi::Failed>(&same.outcome);
  ASSERT_NE(busy, nullptr);
  EXPECT_EQ(abi::refusalOf(busy->fault), abi::RefusalReason::ActivationOpen);
  const auto nested  = f.context->invoke(*inner, {.callee       = *other,
                                                  .positional   = two,
                                                  .named        = {},
                                                  .budget       = {},
                                                  .cancellation = {}});
  const auto *deeper = std::get_if<abi::Yielded>(&nested.outcome);
  ASSERT_NE(deeper, nullptr)
      << std::get<abi::Failed>(nested.outcome).fault.message;
  std::vector<std::int64_t> items;
  for (;;) {
    const auto pulled = f.context->pull(deeper->stream, {});
    const auto *item  = std::get_if<abi::Item>(&pulled.outcome);
    if (item == nullptr) {
      EXPECT_TRUE(std::holds_alternative<abi::End>(pulled.outcome));
      break;
    }
    items.push_back(f.intOf(item->values.at(0)).value_or(-1));
  }
  EXPECT_EQ(items, (std::vector<std::int64_t>{1, 2}));
  ASSERT_TRUE(f.context->close(deeper->stream, abi::CloseMode::Commit));
  ASSERT_TRUE(inner->end(abi::ScopeEnd::Rollback));
  // The outer stream resumes where it stood.
  const auto next  = f.context->pull(stream->stream, {});
  const auto *item = std::get_if<abi::Item>(&next.outcome);
  ASSERT_NE(item, nullptr);
  EXPECT_EQ(f.intOf(item->values.at(0)), 2);
  ASSERT_TRUE(f.context->close(stream->stream, abi::CloseMode::Abandon));
}

} // namespace
} // namespace xanadu::vicon
