/**
 * @file nested_closure_test.cpp
 * @brief Card N1 of design/projects/vortex-nested-closures.md: a held closure
 * may hold closures. One flat graph per image, a closure node per source
 * closure (memoised), assembled inner-first, a cycle refused by name, no host
 * recursion, and the node limit a single total.
 *
 * The VM-level cases build closures over the Harness of held_closure_test so
 * a chain can be deeper than the compiler's currying budget allows; the VQL
 * cases that need the compiler are in held_closure_test.cpp.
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
#include "common/xanadu/multi_store.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/system_docs.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/held_closure.hpp"
#include "common/xanadu/vortex/program_export.hpp"
#include "common/xanadu/vortex/vortex_host.hpp"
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

std::size_t closureNodes(const HeldClosureImage &image) {
  std::size_t count = 0;
  for (const auto &node : image.nodes)
    if (std::holds_alternative<HeldClosureNode>(node)) ++count;
  // The roots are nodes since N2; the cases below count the closures a root
  // captured, as they did when a root was the image's own fields.
  const std::unordered_set<std::size_t> distinct(image.roots.begin(),
                                                 image.roots.end());
  return count - distinct.size();
}

TEST(NestedClosureTest, ACapturedClosureIsHeldAsANodeWithAWitnessOfItsOwn) {
  Harness h;
  const auto inner = h.over({h.arena.makeCell("seed")});
  const auto outer = h.over({inner});
  const auto image = captureClosure(h.vm, outer);
  ASSERT_TRUE(image) << image.error().message;
  EXPECT_EQ(closureNodes(*image), 1U);
  ASSERT_EQ(image->closureOrder.size(), 2U) << "the root and the inner";
  const auto held = assembleClosure(h.vm, *image);
  ASSERT_TRUE(held) << held.error().message;
  const auto parsed = h.vm.closureValue(*held);
  ASSERT_TRUE(parsed);
  const auto heldInner = parsed->captures.front().front();
  EXPECT_NE(heldInner, inner) << "a copy: identity is within one image";
  const auto dimension = heldClosureDimension(h.core);
  ASSERT_TRUE(dimension);
  EXPECT_TRUE(heldClosureIsCurrent(h.arena, *dimension, *held));
  EXPECT_TRUE(heldClosureIsCurrent(h.arena, *dimension, heldInner));
  EXPECT_EQ(h.call(*held, "x"), h.call(outer, "x"));
}

// A closure two others capture is one node, not two.
TEST(NestedClosureTest, ASharedInnerClosureIsOneNode) {
  Harness h;
  const auto inner = h.over({h.arena.makeCell("seed")});
  const auto left  = h.over({inner});
  const auto right = h.over({inner});
  const auto top   = h.over({left, right});
  const auto image = captureClosure(h.vm, top);
  ASSERT_TRUE(image) << image.error().message;
  EXPECT_EQ(closureNodes(*image), 3U) << "left, right and one inner";
  const auto held = assembleClosure(h.vm, *image);
  ASSERT_TRUE(held) << held.error().message;
  const auto parsed = h.vm.closureValue(*held);
  ASSERT_TRUE(parsed);
  ASSERT_EQ(parsed->captures.front().size(), 2U);
  const auto innerOf = [&](const CellRef side) {
    return h.vm.closureValue(side)->captures.front().front();
  };
  EXPECT_EQ(innerOf(parsed->captures.front()[0]),
            innerOf(parsed->captures.front()[1]))
      << "both copies of the sides name the one copy of the inner";
  // Without sharing the graph would hold the inner twice: a chain over the
  // same inner is no bigger than its parts, so the diamond adds one node of
  // each side and the inner once.
  const auto single = captureClosure(h.vm, left);
  ASSERT_TRUE(single);
  const auto both = captureClosure(h.vm, h.over({inner, inner}));
  ASSERT_TRUE(both);
  EXPECT_EQ(closureNodes(*both), 1U) << "the same closure twice is one node";
}

// The chain is built at the VM: the compiler refuses currying beyond 62.
TEST(NestedClosureTest, AThousandNestedClosuresNeedNoHostStack) {
  Harness h;
  constexpr std::size_t depth = 1000;
  auto top                    = h.over({h.arena.makeCell("seed")});
  for (std::size_t level = 1; level < depth; ++level) top = h.over({top});
  ASSERT_EQ(h.depthOf(top), depth);

  struct Job {
    Harness *h;
    CellRef top;
    std::optional<CellRef> held;
    std::string refusal;
  } job{&h, top, std::nullopt, {}};
  // A stack a recursive walk of 1,000 levels could not fit in: the capture,
  // the assembly and the destruction of the image all run on it.
  pthread_attr_t attributes;
  ASSERT_EQ(pthread_attr_init(&attributes), 0);
  ASSERT_EQ(pthread_attr_setstacksize(&attributes, 128U * 1024U), 0);
  pthread_t thread;
  const auto run = +[](void *argument) -> void * {
    auto &work = *static_cast<Job *>(argument);
    {
      const auto image = captureClosure(work.h->vm, work.top);
      if (!image) {
        work.refusal = image.error().message;
        return nullptr;
      }
      const auto made = assembleClosure(work.h->vm, *image);
      if (made)
        work.held = *made;
      else
        work.refusal = made.error().message;
    }
    return nullptr;
  };
  ASSERT_EQ(pthread_create(&thread, &attributes, run, &job), 0);
  ASSERT_EQ(pthread_join(thread, nullptr), 0);
  pthread_attr_destroy(&attributes);
  ASSERT_TRUE(job.held) << job.refusal;
  EXPECT_EQ(h.depthOf(*job.held), depth);
  const auto dimension = heldClosureDimension(h.core);
  ASSERT_TRUE(dimension);
  // Every level of the copy has its own witness.
  auto walk = *job.held;
  for (std::size_t level = 0; level < depth; ++level) {
    EXPECT_TRUE(heldClosureIsCurrent(h.arena, *dimension, walk)) << level;
    const auto parsed = h.vm.closureValue(walk);
    ASSERT_TRUE(parsed);
    if (level + 1 == depth) break;
    walk = parsed->captures.front().front();
  }
  EXPECT_EQ(h.call(*job.held, "x"), h.call(top, "x"));
}

// A record rewritten after the value was made so that it names its own root:
// no honest closure can do this, so the guard refuses by name at capture.
TEST(NestedClosureTest, AClosureThatCapturesItselfIsRefusedByName) {
  Harness h;
  const auto seed   = h.arena.makeCell("seed");
  const auto inner  = h.over({seed});
  const auto outer  = h.over({inner});
  const auto parsed = h.vm.closureValue(inner);
  ASSERT_TRUE(parsed);
  ASSERT_FALSE(parsed->referenceCells.empty());
  // Point the inner's captured-cell record at the outer: outer -> inner ->
  // outer.
  const auto record = parsed->referenceCells.back().first;
  ASSERT_TRUE(h.arena.setValueBits(record, xanadu::ValueKind::Int64,
                                   static_cast<std::uint64_t>(outer)));
  const auto image = captureClosure(h.vm, outer);
  ASSERT_FALSE(image);
  EXPECT_THAT(image.error().message, HasSubstr("captures itself"));
  EXPECT_THAT(image.error().message, HasSubstr(std::to_string(inner)));
  // The arena is as it was: capture is read-only.
  const auto cells = h.arena.cellCount();
  EXPECT_FALSE(captureClosure(h.vm, outer));
  EXPECT_EQ(h.arena.cellCount(), cells);
  // A closure that names itself directly.
  const auto solo   = h.over({seed});
  const auto soloRc = h.vm.closureValue(solo);
  ASSERT_TRUE(soloRc);
  ASSERT_FALSE(soloRc->referenceCells.empty());
  ASSERT_TRUE(h.arena.setValueBits(soloRc->referenceCells.back().first,
                                   xanadu::ValueKind::Int64,
                                   static_cast<std::uint64_t>(solo)));
  const auto direct = captureClosure(h.vm, solo);
  ASSERT_FALSE(direct);
  EXPECT_THAT(direct.error().message, HasSubstr("captures itself"));
}

// One image, one limit: the nested closures count toward it.
TEST(NestedClosureTest, TheNodeLimitIsOneTotalForTheWholeImage) {
  Harness h;
  const auto inner = h.over({h.arena.makeCell("seed")});
  const auto outer = h.over({inner});
  const auto whole = captureClosure(h.vm, outer);
  ASSERT_TRUE(whole);
  const auto innerOnly = captureClosure(h.vm, inner);
  ASSERT_TRUE(innerOnly);
  const auto total = whole->nodes.size();
  ASSERT_GT(total, innerOnly->nodes.size());
  EXPECT_TRUE(captureClosure(h.vm, outer, total));
  const auto refused = captureClosure(h.vm, outer, total - 1);
  ASSERT_FALSE(refused);
  EXPECT_THAT(refused.error().message, HasSubstr("exceeds its limit"));
  // The inner alone fits where the pair does not: the limit is not per level.
  EXPECT_TRUE(captureClosure(h.vm, inner, total - 1));
}

TEST(NestedClosureTest, ALensPutIsANodeOfTheSameImageAndCountsTowardTheLimit) {
  Harness h;
  const auto lensDimension = h.core.findOrMintDimension(heldLensDimensionName);
  const auto get           = h.over({h.arena.makeCell("get")});
  const auto put           = h.over({h.arena.makeCell("put")});
  const auto record        = h.arena.makeCell();
  ASSERT_TRUE(h.arena.link(get, lensDimension, DimVector::POS, record));
  ASSERT_TRUE(h.arena.link(record, lensDimension, DimVector::POS, put));
  const auto image = captureClosure(h.vm, get);
  ASSERT_TRUE(image) << image.error().message;
  ASSERT_TRUE(
      std::get<HeldClosureNode>(image->nodes[image->roots.front()]).lens);
  ASSERT_TRUE(
      std::get<HeldClosureNode>(image->nodes[image->roots.front()]).lens->put);
  EXPECT_TRUE(std::holds_alternative<HeldClosureNode>(
      image
          ->nodes[*std::get<HeldClosureNode>(image->nodes[image->roots.front()])
                       .lens->put]));
  const auto total   = image->nodes.size();
  const auto refused = captureClosure(h.vm, get, total - 1);
  ASSERT_FALSE(refused) << "today's limit was per callback; this is one";
  EXPECT_THAT(refused.error().message, HasSubstr("exceeds its limit"));
  const auto held = assembleClosure(h.vm, *image);
  ASSERT_TRUE(held) << held.error().message;
  const auto parts = lensOf(h.core, *held);
  ASSERT_TRUE(parts);
  ASSERT_TRUE(parts->put);
  EXPECT_FALSE(heldClosureStaleReason(h.core, *held));
  EXPECT_FALSE(heldClosureStaleReason(h.core, *parts->put));
}

// A closure that captures a lens: the lens record travels with the node.
TEST(NestedClosureTest, ACapturedLensKeepsItsRecordAndPut) {
  Harness h;
  const auto lensDimension = h.core.findOrMintDimension(heldLensDimensionName);
  const auto get           = h.over({h.arena.makeCell("get")});
  const auto put           = h.over({h.arena.makeCell("put")});
  const auto record        = h.arena.makeCell();
  ASSERT_TRUE(h.arena.link(get, lensDimension, DimVector::POS, record));
  ASSERT_TRUE(h.arena.link(record, lensDimension, DimVector::POS, put));
  const auto outer = h.over({get});
  const auto held  = holdClosure(h.vm, outer);
  ASSERT_TRUE(held) << held.error().message;
  const auto heldGet = h.vm.closureValue(*held)->captures.front().front();
  const auto parts   = lensOf(h.core, heldGet);
  ASSERT_TRUE(parts) << "the captured lens is still a lens";
  ASSERT_TRUE(parts->put);
  EXPECT_NE(*parts->put, put);
  EXPECT_FALSE(heldClosureStaleReason(h.core, heldGet));
  EXPECT_FALSE(heldClosureStaleReason(h.core, *parts->put));
}

/// A closure whose body is @p entry (an instruction chain that leaves its
/// answer in @p answer), applied to one stream.
CellRef bodyClosure(Harness &h, const CellRef entry, const CellRef local,
                    const CellRef cap, const CellRef answer,
                    const std::vector<CellRef> &locals) {
  const auto ret = h.op(OpcodeKind::ReturnFrame);
  auto tail      = entry;
  while (const auto following =
             h.arena.linked(tail, h.core.dims().spin, DimVector::POS))
    tail = *following;
  EXPECT_TRUE(h.arena.link(tail, h.core.dims().spin, DimVector::POS, ret));
  const auto frame = h.vm.makeFrameDescriptor(
      FrameDescriptorSpec{.entry         = entry,
                          .locals        = locals,
                          .argumentPorts = {{local, FramePortKind::Stream}},
                          .resultPorts   = {{cap, FramePortKind::Stream},
                                            {answer, FramePortKind::Stream}}});
  EXPECT_TRUE(frame);
  h.core.bindInput(ret, *frame);
  const auto descriptor = h.vm.makeClosureDescriptor(
      ClosureDescriptorSpec{.frameDescriptor = *frame,
                            .maxFormalCount  = 1,
                            .frameInputs = {{ClosureInputSource::Applied, 0}}});
  EXPECT_TRUE(descriptor);
  const auto value = h.vm.makeClosureValue(*descriptor, {});
  EXPECT_TRUE(value);
  return *value;
}

// Reading C: an instruction whose operand is a closure value is held by
// copying that closure as a node; a bindings record operand is still refused.
TEST(NestedClosureTest, AClosureConstantOperandIsHeldAndABindingsRecordIsNot) {
  Harness h;
  const auto inner  = h.over({h.arena.makeCell("seed")});
  const auto local  = h.arena.makeCell("applied subject");
  const auto cap    = h.arena.makeCell("capture out");
  const auto answer = h.arena.makeCell("answer");
  const auto body   = h.op(OpcodeKind::ApplyClosure);
  h.core.bindInput(body, inner);
  h.core.bindInput(body, h.arena.makeScalarCell(static_cast<std::int64_t>(
                             ClosureCallMode::Explicit)));
  h.core.bindInput(body, h.arena.makeCell("hidden context"));
  h.core.bindInput(body, h.arena.makeScalarCell(std::int64_t{1}));
  h.core.bindInput(body, h.arena.makeCell(""));
  h.core.bindInput(body, local);
  h.core.bindOutput(body, cap);
  h.core.bindOutput(body, answer);
  const auto outer =
      bodyClosure(h, body, local, cap, answer, {local, cap, answer});
  const auto image = captureClosure(h.vm, outer);
  ASSERT_TRUE(image) << image.error().message;
  EXPECT_EQ(closureNodes(*image), 1U);
  const auto held = assembleClosure(h.vm, *image);
  ASSERT_TRUE(held) << held.error().message;
  EXPECT_EQ(h.call(*held, "v"), std::optional<std::string>{"v"});
  EXPECT_EQ(h.call(*held, "v"), h.call(outer, "v"));

  RuntimeBindingSnapshot snapshot;
  snapshot.cellReferences.emplace(h.arena.makeCell("slot"),
                                  h.arena.makeCell("target"));
  const auto record = h.vm.makeBindingsDescriptor(snapshot);
  ASSERT_TRUE(record);
  const auto nop = h.op(OpcodeKind::Nop);
  h.core.bindInput(nop, record.value());
  const auto refused =
      bodyClosure(h, nop, local, cap, answer, {local, cap, answer});
  const auto none = captureClosure(h.vm, refused);
  ASSERT_FALSE(none);
  EXPECT_THAT(none.error().message, HasSubstr("bindings record"));
}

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

// -- the setting ------------------------------------------------------------

TEST(NestedClosureSettingTest, TheLimitIsASettingSeededWithItsDefault) {
  std::optional<std::int64_t> seeded;
  for (const auto &spec :
       xanadu::defaultSettingSpecs(xanadu::SystemDocKind::Settings))
    if (spec.name == xanadu::settings::kVqlHeldClosureMaxNodes &&
        !spec.schemas.empty() && !spec.schemas.front().defaultValues.empty()) {
      EXPECT_THAT(spec.notes, HasSubstr("Role:"));
      EXPECT_THAT(spec.notes, HasSubstr("unit: cells"));
      EXPECT_EQ(spec.schemas.front().expectedTypes,
                std::vector<std::string>{"integer"});
      if (const auto *value = std::get_if<std::int64_t>(
              &spec.schemas.front().defaultValues.front()))
        seeded = *value;
    }
  EXPECT_EQ(seeded, static_cast<std::int64_t>(defaultHeldClosureNodeLimit));
  EXPECT_EQ(xanadu::settings::kVqlHeldClosureMaxNodes,
            "vql.held_closure.max_nodes");
}

TEST(NestedClosureSettingTest, AHostReadsTheLimitLiveAndTheEngineHonoursIt) {
  xanadu::Store store;
  xanadu::initializeSystemStore(store, xanadu::SystemDocKind::Settings);
  EXPECT_EQ(VortexHostConfig::fromStore(store).shapeLimits.heldClosureNodes,
            defaultHeldClosureNodeLimit);
  auto head = store.primaryCurrentVersion();
  head      = xanadu::setSetting(
      store, head, xanadu::settings::kVqlHeldClosureMaxNodes, std::int64_t{40});
  store.repointCurrentVersion(head);
  const auto config = VortexHostConfig::fromStore(store);
  ASSERT_EQ(config.shapeLimits.heldClosureNodes, 40U);

  zigzag::Manifold base;
  VortexHost host(&base);
  host.setConfig(config);
  EXPECT_EQ(host.vqlEngine().shapeLimits().heldClosureNodes, 40U);

  // A nested closure needs more than 40 nodes, so settle refuses it by name
  // and keeps the program: the closure still runs, and nothing is lost.
  auto &ctx = host.primaryContext();
  xanadu::vql::QueryExecutor executor(host.vqlEngine(), ctx.vm);
  const auto made = executor.execute(nestedQuery);
  ASSERT_TRUE(made) << made.error().message;
  const auto why = executor.programRetainedBecause();
  ASSERT_TRUE(why);
  EXPECT_THAT(*why, HasSubstr("exceeds its limit of 40"));

  // A limit of zero is not a limit, so it is not taken.
  head = xanadu::setSetting(
      store, head, xanadu::settings::kVqlHeldClosureMaxNodes, std::int64_t{0});
  store.repointCurrentVersion(head);
  EXPECT_EQ(VortexHostConfig::fromStore(store).shapeLimits.heldClosureNodes,
            defaultHeldClosureNodeLimit);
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

TEST(NestedClosureBudgetTest, SettleAndReclaimAssembliesSpendNothing) {
  Harness h;
  const auto inner          = h.over({h.arena.makeCell("seed")});
  const auto outer          = h.over({inner});
  const auto spentByProgram = h.vm.closureSpend();
  EXPECT_EQ(spentByProgram.values, 2U);
  auto image = captureClosure(h.vm, outer, defaultHeldClosureNodeLimit,
                              WorkCharge::Uncharged);
  ASSERT_TRUE(image) << image.error().message;
  // Even a program that has spent its whole cap does not stop the engine's
  // own assembly, and the assembly leaves the count as it found it.
  auto limits             = h.vm.closureLimits();
  limits.maxValuesCreated = spentByProgram.values;
  h.vm.setClosureLimits(limits);
  const auto held = assembleClosure(h.vm, *image, WorkCharge::Uncharged);
  ASSERT_TRUE(held) << held.error().message;
  EXPECT_EQ(h.vm.closureSpend().values, spentByProgram.values);
  EXPECT_EQ(h.vm.closureSpend().environmentCells,
            spentByProgram.environmentCells);
  // A direct, charged hold is a caller's own work and does spend.
  const auto charged = assembleClosure(h.vm, *image);
  ASSERT_FALSE(charged);
  EXPECT_THAT(charged.error().message, HasSubstr("limit exceeded"));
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

// -- joint capture (N2) -----------------------------------------------------

CellRef firstCaptureOf(Harness &h, const CellRef closure) {
  return h.vm.closureValue(closure)->captures.front().front();
}

// $f and a $g that captured $f, held together: $g's capture is $f's own held
// cell, so a write through the cell $f captured is read through $g.
TEST(JointCaptureTest, ARootAndItsCapturerStayOneClosure) {
  Harness h;
  const auto seed = h.arena.makeScalarCell(std::int64_t{7});
  const auto f    = h.over({seed});
  const auto g    = h.over({f});
  const std::array<CellRef, 2> roots{f, g};
  const auto joint = captureClosures(h.vm, roots);
  ASSERT_EQ(joint.perRoot.size(), 2U);
  ASSERT_TRUE(joint.perRoot[0]) << joint.perRoot[0].error().message;
  ASSERT_TRUE(joint.perRoot[1]) << joint.perRoot[1].error().message;
  EXPECT_EQ(closureNodes(joint.image), 0U) << "g's capture is the root f";
  const auto held = assembleClosures(h.vm, joint.image);
  ASSERT_TRUE(held) << held.error().message;
  ASSERT_EQ(held->size(), 2U);
  const auto heldF = (*held)[*joint.perRoot[0]];
  const auto heldG = (*held)[*joint.perRoot[1]];
  EXPECT_EQ(firstCaptureOf(h, heldG), heldF);
  const auto cell = firstCaptureOf(h, heldF);
  ASSERT_TRUE(h.arena.setValueBits(cell, h.arena.valueKindOf(cell), 99U));
  const auto through = firstCaptureOf(h, firstCaptureOf(h, heldG));
  EXPECT_EQ(h.arena.asInt64(through), std::int64_t{99});
  // The one-root capture of g alone is the old behaviour: a copy of f.
  const auto alone = assembleClosure(h.vm, *captureClosure(h.vm, g));
  ASSERT_TRUE(alone);
  EXPECT_NE(firstCaptureOf(h, *alone), heldF);
}

// Two closures sharing one inner: the inner is one held closure.
TEST(JointCaptureTest, ADiamondAcrossRootsIsOneHeldInner) {
  Harness h;
  const auto inner = h.over({h.arena.makeCell("seed")});
  const auto left  = h.over({inner});
  const auto right = h.over({inner});
  const std::array<CellRef, 2> roots{left, right};
  const auto joint = captureClosures(h.vm, roots);
  ASSERT_TRUE(joint.perRoot[0] && joint.perRoot[1]);
  EXPECT_EQ(closureNodes(joint.image), 1U) << "one inner for both roots";
  const auto held = assembleClosures(h.vm, joint.image);
  ASSERT_TRUE(held) << held.error().message;
  EXPECT_EQ(firstCaptureOf(h, (*held)[0]), firstCaptureOf(h, (*held)[1]));
  // Alone, each root copies the inner (the sum, not the union).
  const auto a = captureClosure(h.vm, left);
  const auto b = captureClosure(h.vm, right);
  ASSERT_TRUE(a && b);
  EXPECT_LT(joint.image.nodes.size(), a->nodes.size() + b->nodes.size());
}

// A chain with every link a root: linear in the chain, not the sum of prefixes.
TEST(JointCaptureTest, EveryLinkOfAChainAsARootIsCopiedOnce) {
  Harness h;
  std::vector<CellRef> chain{h.over({h.arena.makeCell("seed")})};
  for (std::size_t level = 1; level < 40; ++level)
    chain.push_back(h.over({chain.back()}));
  std::size_t sum = 0;
  for (const auto root : chain) sum += captureClosure(h.vm, root)->nodes.size();
  const auto joint = captureClosures(h.vm, chain);
  for (const auto &outcome : joint.perRoot) ASSERT_TRUE(outcome);
  EXPECT_EQ(joint.image.nodes.size(),
            captureClosure(h.vm, chain.back())->nodes.size())
      << "the union of the prefixes is the longest one";
  EXPECT_LT(joint.image.nodes.size() * 10, sum);
}

// A refused root leaves the others held, as reclaim needs.
TEST(JointCaptureTest, ARefusedRootDoesNotTakeTheOthersWithIt) {
  Harness h;
  const auto good  = h.over({h.arena.makeCell("a")});
  const auto other = h.over({good});
  const auto slice = h.arena.makeCell("positioned");
  const auto next  = h.arena.makeCell("neighbour");
  ASSERT_TRUE(h.arena.link(slice, h.core.dims().spin, DimVector::POS, next));
  const auto bad = h.over({slice});
  const std::array<CellRef, 3> roots{good, bad, other};
  const auto joint = captureClosures(h.vm, roots);
  ASSERT_EQ(joint.perRoot.size(), 3U);
  EXPECT_TRUE(joint.perRoot[0]);
  ASSERT_FALSE(joint.perRoot[1]);
  EXPECT_THAT(joint.perRoot[1].error().message, HasSubstr("linked"));
  ASSERT_TRUE(joint.perRoot[2]) << joint.perRoot[2].error().message;
  ASSERT_EQ(joint.image.roots.size(), 2U);
  const auto held = assembleClosures(h.vm, joint.image);
  ASSERT_TRUE(held) << held.error().message;
  EXPECT_EQ(firstCaptureOf(h, (*held)[*joint.perRoot[2]]),
            (*held)[*joint.perRoot[0]]);
}

// The node limit is each root's own, counting what it adds: joining roots
// refuses none that would be held alone, and one root over the limit is
// refused by name without refusing the rest.
TEST(JointCaptureTest, TheNodeLimitIsEachRootsOwnAndCountsOnlyWhatItAdds) {
  Harness h;
  const auto inner = h.over({h.arena.makeCell("seed")});
  const auto outer = h.over({inner});
  const auto alone = captureClosure(h.vm, outer);
  ASSERT_TRUE(alone);
  const auto total = alone->nodes.size();
  const std::array<CellRef, 2> roots{inner, outer};
  // Inner first: outer then adds only what is beyond the inner.
  const auto fits = captureClosures(h.vm, roots, total);
  ASSERT_TRUE(fits.perRoot[0] && fits.perRoot[1]);
  EXPECT_GT(fits.image.nodes.size(), 0U);
  const std::array<CellRef, 2> reversed{outer, inner};
  const auto small = captureClosures(h.vm, reversed, total - 1);
  ASSERT_FALSE(small.perRoot[0]);
  EXPECT_THAT(small.perRoot[0].error().message, HasSubstr("exceeds its limit"));
  EXPECT_TRUE(small.perRoot[1]) << "the other root is held";
}

// A cycle through a root is refused by name for that root alone, and the
// roll-back leaves the others' nodes alone.
TEST(JointCaptureTest, ACycleThroughARootIsRefusedByNameForThatRootAlone) {
  Harness h;
  const auto seed   = h.arena.makeCell("seed");
  const auto solo   = h.over({seed});
  const auto fine   = h.over({h.arena.makeCell("x")});
  const auto parsed = h.vm.closureValue(solo);
  ASSERT_TRUE(parsed);
  ASSERT_FALSE(parsed->referenceCells.empty());
  ASSERT_TRUE(h.arena.setValueBits(parsed->referenceCells.back().first,
                                   xanadu::ValueKind::Int64,
                                   static_cast<std::uint64_t>(solo)));
  const std::array<CellRef, 3> roots{fine, solo, fine};
  const auto joint = captureClosures(h.vm, roots);
  EXPECT_TRUE(joint.perRoot[0]);
  ASSERT_FALSE(joint.perRoot[1]);
  EXPECT_THAT(joint.perRoot[1].error().message, HasSubstr("captures itself"));
  EXPECT_TRUE(joint.perRoot[2]);
  const auto held = assembleClosures(h.vm, joint.image);
  ASSERT_TRUE(held) << held.error().message;
  EXPECT_EQ(held->size(), 2U);
}

// -- N3: a reference to an already-held inner closure -----------------------

std::size_t externals(const HeldClosureImage &image) {
  return static_cast<std::size_t>(
      std::ranges::count_if(image.nodes, [](const HeldNode &node) {
        return std::holds_alternative<HeldExternalClosure>(node);
      }));
}

constexpr auto charged = WorkCharge::Charged;

/// The dense count a settle's mark would carry: everything minted so far is
/// below it, and what the next program mints is above.
std::uint32_t floorNow(const Harness &h) {
  return static_cast<std::uint32_t>(h.arena.cellCount());
}

TEST(HeldReferenceTest,
     ACapturedHeldClosureIsReferencedAndStaysTheSameClosure) {
  Harness h;
  const auto seed = h.arena.makeScalarCell(std::int64_t{7});
  const auto held = holdClosure(h.vm, h.over({seed}));
  ASSERT_TRUE(held) << held.error().message;
  const auto floor  = floorNow(h);
  const auto outer  = h.over({*held});
  const auto copied = captureClosure(h.vm, outer);
  const auto image =
      captureClosure(h.vm, outer, defaultHeldClosureNodeLimit, charged, floor);
  ASSERT_TRUE(copied && image) << (image ? "" : image.error().message);
  EXPECT_EQ(externals(*copied), 0U);
  EXPECT_EQ(externals(*image), 1U);
  EXPECT_LT(image->nodes.size(), copied->nodes.size())
      << "the inner's nodes are not counted again";
  const auto assembled = assembleClosure(h.vm, *image);
  ASSERT_TRUE(assembled) << assembled.error().message;
  EXPECT_EQ(firstCaptureOf(h, *assembled), *held) << "the same closure";
  const auto cell = firstCaptureOf(h, *held);
  ASSERT_TRUE(h.arena.setValueBits(cell, h.arena.valueKindOf(cell), 99U));
  EXPECT_EQ(h.arena.asInt64(firstCaptureOf(h, firstCaptureOf(h, *assembled))),
            std::int64_t{99})
      << "a write through the captured cell is seen through both";
  EXPECT_FALSE(heldClosureStaleReason(h.core, *assembled));
  EXPECT_EQ(h.call(*assembled, "x"), h.call(outer, "x"));
}

// A held closure at or above the floor is not referenced: it may move.
TEST(HeldReferenceTest, AClosureAtOrAboveTheFloorIsCopiedAsBefore) {
  Harness h;
  const auto held = holdClosure(h.vm, h.over({h.arena.makeCell("seed")}));
  ASSERT_TRUE(held);
  const auto outer = h.over({*held});
  const auto image = captureClosure(h.vm, outer, defaultHeldClosureNodeLimit,
                                    charged, std::uint32_t{0});
  ASSERT_TRUE(image) << image.error().message;
  EXPECT_EQ(externals(*image), 0U);
}

// A closure with no witness (made by a program, never held) cannot be told
// from a reused number, so it is copied even below the floor.
TEST(HeldReferenceTest, AClosureWithNoWitnessIsCopiedEvenBelowTheFloor) {
  Harness h;
  const auto plain = h.over({h.arena.makeCell("seed")});
  const auto floor = floorNow(h);
  const auto image = captureClosure(
      h.vm, h.over({plain}), defaultHeldClosureNodeLimit, charged, floor);
  ASSERT_TRUE(image) << image.error().message;
  EXPECT_EQ(externals(*image), 0U);
}

// The referenced number's epoch no longer holding (its cell released and the
// number given to another) refuses by name where the closure is applied and
// where it is exported or captured, never a wrong answer.
TEST(HeldReferenceTest, AReferenceWhoseEpochNoLongerHoldsRefusesByName) {
  Harness h;
  const auto held = holdClosure(h.vm, h.over({h.arena.makeCell("seed")}));
  ASSERT_TRUE(held);
  const auto floor = floorNow(h);
  const auto outer = holdClosure(h.vm, h.over({*held}));
  ASSERT_TRUE(outer);
  const auto image = captureClosure(
      h.vm, h.over({*held}), defaultHeldClosureNodeLimit, charged, floor);
  ASSERT_TRUE(image);
  const auto assembled = assembleClosure(h.vm, *image);
  ASSERT_TRUE(assembled);
  ASSERT_TRUE(h.call(*assembled, "x")) << "fresh, it applies";
  const auto uses = h.core.findDimension(heldClosureUsesDimensionName);
  ASSERT_TRUE(uses);
  const auto reference = h.arena.linked(*assembled, *uses, DimVector::POS);
  ASSERT_TRUE(reference);
  const auto box = h.arena.linked(*reference, *uses, DimVector::POS);
  ASSERT_TRUE(box);
  const auto recorded = h.arena.asInt64(*box);
  ASSERT_TRUE(recorded);
  // The box is the epoch the number was taken in; another epoch stands for
  // the number having been released and reused since.
  ASSERT_TRUE(h.arena.setValueBits(*box, xanadu::ValueKind::Int64,
                                   static_cast<std::uint64_t>(*recorded + 5)));
  const auto stale = heldClosureStaleReason(h.core, *assembled);
  ASSERT_TRUE(stale);
  EXPECT_THAT(*stale, HasSubstr("stale"));
  EXPECT_THAT(*stale, HasSubstr("Released"));
  EXPECT_FALSE(h.call(*assembled, "x")) << "applying it is refused";
  const auto again = captureClosure(h.vm, *assembled);
  ASSERT_FALSE(again);
  EXPECT_THAT(again.error().message, HasSubstr("stale"));
}

// An image whose referenced number changed epoch between the capture and the
// assembly is refused by name before any cell is made.
TEST(HeldReferenceTest, AnImageWhoseReferenceChangedEpochIsNotAssembled) {
  Harness h;
  const auto held = holdClosure(h.vm, h.over({h.arena.makeCell("seed")}));
  ASSERT_TRUE(held);
  const auto floor = floorNow(h);
  auto image       = captureClosure(h.vm, h.over({*held}),
                                    defaultHeldClosureNodeLimit, charged, floor);
  ASSERT_TRUE(image);
  for (auto &node : image->nodes)
    if (auto *external = std::get_if<HeldExternalClosure>(&node))
      external->epoch += 3;
  const auto refused = assembleClosure(h.vm, *image);
  ASSERT_FALSE(refused);
  EXPECT_THAT(refused.error().message, HasSubstr("another epoch"));
}

// A step-by-step chain: each step holds a closure over the previous held one.
// The image of a step is the same size however long the chain is, where a copy
// grows with it, and the last closure still answers as the first does.
TEST(HeldReferenceTest, AChainOfHeldStepsIsLinearAndStaysOneChain) {
  Harness h;
  auto current = holdClosure(h.vm, h.over({h.arena.makeCell("seed")}));
  ASSERT_TRUE(current);
  std::vector<std::size_t> sizes;
  const auto base = h.call(*current, "x");
  for (int step = 0; step < 300; ++step) {
    const auto floor = floorNow(h);
    const auto outer = h.over({*current});
    const auto image = captureClosure(h.vm, outer, defaultHeldClosureNodeLimit,
                                      charged, floor);
    ASSERT_TRUE(image) << step << ": " << image.error().message;
    sizes.push_back(image->nodes.size());
    const auto next = assembleClosure(h.vm, *image);
    ASSERT_TRUE(next) << step << ": " << next.error().message;
    current = *next;
  }
  EXPECT_EQ(sizes.front(), sizes.back());
  EXPECT_EQ(h.call(*current, "x"), base);
  EXPECT_FALSE(heldClosureStaleReason(h.core, *current));
}

} // namespace
} // namespace zigzag::vortex
