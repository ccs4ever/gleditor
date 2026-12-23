/**
 * @file nested_closure_test.cpp
 * @brief Nested closures (design/projects/vortex-nested-closures.md): a
 * closure that holds closures exports, promotes, survives a collection and is
 * applied by a later query, now that the arena moves closures
 * (design/projects/vortex-arena-moves-closures.md).
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <pthread.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <unordered_set>
#include <vector>

#include "../support/scratch_dir.hpp"
#include "common/ui/vortex_host.hpp"
#include "common/xanadu/multi_store.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/system_docs.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/program_export.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vql/execution.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace zigzag::vortex {
namespace {

using testing::HasSubstr;
namespace fs = std::filesystem;

struct Harness {
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};

  CellRef op(const OpcodeKind kind) { return vm.mintOpcode(kind); }

  /// A frame that returns its capture stream and its applied stream.
  CellRef descriptor() {
    const auto captured = arena.makeCell("captured stream argument");
    const auto applied  = arena.makeCell("applied stream argument");
    const auto ret      = op(OpcodeKind::ReturnFrame);
    const auto frame    = vm.makeFrameDescriptor(FrameDescriptorSpec{
           .entry         = ret,
           .locals        = {captured, applied},
           .argumentPorts = {{captured, FramePortKind::Stream},
                             {applied, FramePortKind::Stream}},
           .resultPorts   = {{captured, FramePortKind::Stream},
                             {applied, FramePortKind::Stream}},
    });
    EXPECT_TRUE(frame);
    core.bindInput(ret, *frame);
    const auto made = vm.makeClosureDescriptor(ClosureDescriptorSpec{
        .frameDescriptor    = *frame,
        .captureStreamCount = 1,
        .maxFormalCount     = 1,
        .frameInputs        = {{ClosureInputSource::Capture, 0},
                               {ClosureInputSource::Applied, 0}},
    });
    EXPECT_TRUE(made);
    return *made;
  }

  CellRef over(const std::vector<CellRef> &captured) {
    const auto value = vm.makeClosureValue(
        descriptor(), std::vector<std::vector<CellRef>>{captured});
    EXPECT_TRUE(value);
    return *value;
  }

  /// Applies @p closure to a cell holding @p text and answers the text of the
  /// applied stream, reading the closure's own body.
  std::optional<std::string> call(const CellRef closure,
                                  const std::string_view text) {
    const auto apply = op(OpcodeKind::ApplyClosure);
    core.bindInput(apply, closure);
    core.bindInput(apply, arena.makeScalarCell(static_cast<std::int64_t>(
                              ClosureCallMode::Explicit)));
    core.bindInput(apply, arena.makeCell("hidden context"));
    core.bindInput(apply, arena.makeScalarCell(std::int64_t{1}));
    core.bindInput(apply, arena.makeCell(""));
    core.bindInput(apply, arena.makeCell(text));
    const auto capture = arena.makeCell("capture out");
    const auto applied = arena.makeCell("applied out");
    core.bindOutput(apply, capture);
    core.bindOutput(apply, applied);
    const auto halt = op(OpcodeKind::Halt);
    EXPECT_TRUE(arena.link(apply, core.dims().spin, DimVector::POS, halt));
    const auto cursor = vm.spawnCursor(apply, "nested_closure_test");
    if (!vm.run(cursor, 100).success) return std::nullopt;
    const auto a = vm.resultCells(cursor, applied);
    if (a.size() != 1) return std::nullopt;
    return arena.textOf(a.front());
  }

  /// Closure values reachable down the first capture of each, iteratively.
  std::size_t depthOf(CellRef closure) {
    std::size_t depth = 0;
    while (const auto parsed = vm.closureValue(closure)) {
      ++depth;
      if (parsed->captures.empty() || parsed->captures.front().empty()) break;
      closure = parsed->captures.front().front();
    }
    return depth;
  }
};

// -- export and promote -----------------------------------------------------

struct TempDir {
  fs::path path =
      test_support::scratchRoot() /
      ("nested_closure_" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  TempDir() { fs::create_directories(path); }
  ~TempDir() {
    std::error_code ignored;
    fs::remove_all(path, ignored);
  }
};

constexpr const char *nestedQuery =
    R"(let $f := \($x) $x + 1; let $g := \($y) $f($y); return $g)";

/// ApplyClosure over @p closure and an integer, its answer read back.
CellRef applyProgram(ArenaManifold &arena, VortexCore &core, VortexVM &vm,
                     const CellRef closure) {
  const auto apply = vm.mintOpcode(OpcodeKind::ApplyClosure);
  core.bindInput(apply, closure);
  core.bindInput(apply, arena.makeScalarCell(static_cast<std::int64_t>(
                            ClosureCallMode::Explicit)));
  core.bindInput(apply, arena.makeCell("context"));
  core.bindInput(apply, arena.makeScalarCell(std::int64_t{1}));
  core.bindInput(apply, arena.makeCell(""));
  core.bindInput(apply, arena.makeScalarCell(std::int64_t{4}));
  core.bindOutput(apply, arena.makeCell("applied out"));
  const auto halt = vm.mintOpcode(OpcodeKind::Halt);
  zigzag::expectWritten(
      arena.link(apply, core.dims().spin, DimVector::POS, halt));
  return apply;
}

std::optional<std::int64_t> answerOf(ArenaManifold &arena, VortexCore &core,
                                     VortexVM &vm, const CellRef apply) {
  const auto outputs = core.outputsOf(apply);
  if (outputs.size() != 1) return std::nullopt;
  const auto cursor = vm.spawnCursor(apply, "nested-run");
  const auto result = vm.run(cursor, 10000);
  if (!result.success) {
    ADD_FAILURE() << result.errorMessage;
    return std::nullopt;
  }
  const auto answers = vm.resultCells(cursor, outputs.front());
  if (answers.size() != 1) return std::nullopt;
  return arena.asInt64(answers.front());
}

std::optional<std::int64_t> runReloaded(xanadu::Store &reloaded,
                                        const std::optional<CellRef> entry) {
  const auto manifold =
      reloaded.rebuildManifold(reloaded.primaryCurrentVersion());
  ArenaManifold arena(&manifold, reloaded);
  VortexCore core(arena);
  VortexVM vm(core);
  const auto start =
      entry ? entry
            : arena.linked(core.home(), core.dims().spin, DimVector::POS);
  if (!start) return std::nullopt;
  return answerOf(arena, core, vm, *start);
}

TEST(NestedClosureProgramTest, AnExportedNestedClosureRunsAsTheLiveOneDoes) {
  TempDir temporary;
  auto scroll = std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = temporary.path / "scroll"});
  std::optional<std::int64_t> live;
  {
    ArenaManifold arena;
    VortexCore core{arena};
    xanadu::MultiStoreCoordinator coordinator{core};
    xanadu::vql::VQLEngine engine{coordinator};
    VortexVM vm{core};
    xanadu::vql::QueryExecutor executor(engine, vm);
    const auto made = executor.execute(nestedQuery);
    ASSERT_TRUE(made) << made.error().message;
    ASSERT_FALSE(executor.programRetainedBecause());
    const auto program = applyProgram(arena, core, vm, made->front());
    zigzag::expectWritten(
        arena.link(core.home(), core.dims().spin, DimVector::POS, program));
    VortexVM machine{core};
    live = answerOf(arena, core, machine, program);
    ASSERT_EQ(live, std::optional<std::int64_t>{5});
    xanadu::Store store(scroll);
    static_cast<void>(
        exportProgram(core, vm, std::vector<CellRef>{program}, store));
    store.save((temporary.path / "program").string());
  }
  xanadu::Store reloaded(scroll);
  reloaded.load((temporary.path / "program").string());
  EXPECT_EQ(runReloaded(reloaded, std::nullopt), live);
}

TEST(NestedClosureProgramTest, APromotedNestedClosureRunsAsTheLiveOneDoes) {
  TempDir temporary;
  auto scroll = std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = temporary.path / "scroll"});
  CellRef entry{};
  std::optional<std::int64_t> live;
  {
    xanadu::Store store(scroll);
    const auto genesis = store.sliceGenesis({});
    const auto base    = store.rebuildManifold(genesis);
    VortexHost host(&base);
    auto &ctx = host.primaryContext();
    xanadu::vql::QueryExecutor executor(host.vqlEngine(), ctx.vm);
    const auto made = executor.execute(nestedQuery);
    ASSERT_TRUE(made) << made.error().message;
    ASSERT_FALSE(executor.programRetainedBecause());
    const auto program =
        applyProgram(ctx.arena, ctx.core, ctx.vm, made->front());
    VortexVM machine{ctx.core};
    live = answerOf(ctx.arena, ctx.core, machine, program);
    ASSERT_EQ(live, std::optional<std::int64_t>{5});
    const auto promoted = host.promoteAndAttachToStore(
        program, zigzag::noCell, "d.spin", DimVector::POS, store, genesis);
    ASSERT_TRUE(promoted.has_value());
    entry = promoted->cells.front();
    store.save((temporary.path / "program").string());
  }
  xanadu::Store reloaded(scroll);
  reloaded.load((temporary.path / "program").string());
  EXPECT_EQ(runReloaded(reloaded, entry), live);
}

// -- N3: a closure that references one an earlier query held ---------------

// Two queries: the second's closure captures the held result of the first,
// which the arena keeps in place, so the held image references it.
constexpr const char *firstOfTwo  = R"(let $f := \($x) $x + 1; return $f)";
constexpr const char *secondOfTwo = R"(let $g := \($y) $f($y); return $g)";

TEST(NestedClosureCrossQueryTest,
     AnExportedReferenceToAHeldClosureRunsAsTheLiveOneDoes) {
  TempDir temporary;
  auto scroll = std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = temporary.path / "scroll"});
  std::optional<std::int64_t> live;
  {
    ArenaManifold arena;
    VortexCore core{arena};
    xanadu::MultiStoreCoordinator coordinator{core};
    xanadu::vql::VQLEngine engine{coordinator};
    VortexVM vm{core};
    xanadu::vql::QueryExecutor executor(engine, vm);
    const auto first = executor.execute(firstOfTwo);
    ASSERT_TRUE(first) << first.error().message;
    ASSERT_FALSE(executor.programRetainedBecause());
    const auto made = executor.execute(secondOfTwo);
    ASSERT_TRUE(made) << made.error().message;
    ASSERT_FALSE(executor.programRetainedBecause());
    const auto program = applyProgram(arena, core, vm, made->front());
    zigzag::expectWritten(
        arena.link(core.home(), core.dims().spin, DimVector::POS, program));
    VortexVM machine{core};
    live = answerOf(arena, core, machine, program);
    ASSERT_EQ(live, std::optional<std::int64_t>{5});
    xanadu::Store store(scroll);
    static_cast<void>(
        exportProgram(core, vm, std::vector<CellRef>{program}, store));
    store.save((temporary.path / "program").string());
  }
  xanadu::Store reloaded(scroll);
  reloaded.load((temporary.path / "program").string());
  EXPECT_EQ(runReloaded(reloaded, std::nullopt), live);
}

TEST(NestedClosureCrossQueryTest,
     APromotedReferenceToAHeldClosureRunsAsTheLiveOneDoes) {
  TempDir temporary;
  auto scroll = std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = temporary.path / "scroll"});
  CellRef entry{};
  std::optional<std::int64_t> live;
  {
    xanadu::Store store(scroll);
    const auto genesis = store.sliceGenesis({});
    const auto base    = store.rebuildManifold(genesis);
    VortexHost host(&base);
    auto &ctx = host.primaryContext();
    xanadu::vql::QueryExecutor executor(host.vqlEngine(), ctx.vm);
    const auto first = executor.execute(firstOfTwo);
    ASSERT_TRUE(first) << first.error().message;
    ASSERT_FALSE(executor.programRetainedBecause());
    const auto made = executor.execute(secondOfTwo);
    ASSERT_TRUE(made) << made.error().message;
    ASSERT_FALSE(executor.programRetainedBecause());
    const auto program =
        applyProgram(ctx.arena, ctx.core, ctx.vm, made->front());
    VortexVM machine{ctx.core};
    live = answerOf(ctx.arena, ctx.core, machine, program);
    ASSERT_EQ(live, std::optional<std::int64_t>{5});
    const auto promoted = host.promoteAndAttachToStore(
        program, zigzag::noCell, "d.spin", DimVector::POS, store, genesis);
    ASSERT_TRUE(promoted.has_value());
    entry = promoted->cells.front();
    store.save((temporary.path / "program").string());
  }
  xanadu::Store reloaded(scroll);
  reloaded.load((temporary.path / "program").string());
  EXPECT_EQ(runReloaded(reloaded, entry), live);
}

// -- the closure-creation cap is a program's (A5) ----------------------------

TEST(NestedClosureBudgetTest,
     OneProgramIsRefusedByNameAtTheCapAndANewOneIsNot) {
  Harness h;
  auto limits             = h.vm.closureLimits();
  limits.maxValuesCreated = 8;
  h.vm.setClosureLimits(limits);
  const auto seed = h.arena.makeCell("seed");
  const auto desc = h.descriptor();
  const std::vector<std::vector<CellRef>> actuals{{seed}};
  for (int i = 0; i < 8; ++i) ASSERT_TRUE(h.vm.makeClosureValue(desc, actuals));
  const auto refused = h.vm.makeClosureValue(desc, actuals);
  ASSERT_FALSE(refused);
  EXPECT_THAT(refused.error().message,
              HasSubstr("closure value creation limit exceeded"));
  // The same VM, a new program: the count starts again.
  EXPECT_EQ(h.vm.beginProgram(), &h.vm);
  EXPECT_EQ(h.vm.closureSpend().values, 0U);
  EXPECT_TRUE(h.vm.makeClosureValue(desc, actuals));
}

TEST(NestedClosureBudgetTest, AReclaimOnTheRunningVmSpendsNothing) {
  ArenaManifold arena;
  VortexCore core{arena};
  xanadu::MultiStoreCoordinator coordinator{core};
  xanadu::vql::VQLEngine engine{coordinator};
  VortexVM vm{core};
  const auto run = [&](const std::string_view query) {
    xanadu::vql::QueryExecutor executor(engine, vm);
    return executor.execute(query);
  };
  ASSERT_TRUE(run(R"(let $f := \($x) $x; return $f)"));
  std::vector<CellRef> none;
  static_cast<void>(engine.reclaim(none));
  for (int i = 0; i < 30; ++i) ASSERT_TRUE(run("let $k := 1; return $k"));
  const auto made = run(nestedQuery);
  ASSERT_TRUE(made) << made.error().message;
  engine.setVariable("g", made->front());
  engine.attachVm(&vm);
  const auto before = vm.closureSpend();
  std::vector<CellRef> results;
  const auto done = engine.reclaim(results);
  engine.attachVm(nullptr);
  ASSERT_TRUE(done);
  const auto after = vm.closureSpend();
  EXPECT_EQ(after.values, before.values);
  EXPECT_EQ(after.environmentCells, before.environmentCells);
  EXPECT_NE(engine.variables().at("g").front(), made->front())
      << "it moved, so an assembly ran on the borrowed VM";
}

} // namespace
} // namespace zigzag::vortex
