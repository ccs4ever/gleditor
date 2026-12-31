/**
 * @file vlace_mesh_test.cpp
 * @brief A VLACE program sent as a mesh job: a list result is bounded by the
 *        job's cells and cycles and by nothing else, its cycle budget counts
 *        VM cycles, and no lazy value leaves the arena
 *        (design/vortex-module-abi-extensions.md §18.8, §18.9).
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstddef>
#include <expected>
#include <format>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "../support/lazy_code.hpp"
#include "../support/scratch_dir.hpp"
#include "common/xanadu/frontend_runner.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/lazy_value.hpp"
#include "common/xanadu/vortex/mesh_evaluator.hpp"
#include "common/xanadu/vortex/mesh_result.hpp"
#include "common/xanadu/vortex/mesh_value.hpp"

namespace zigzag::vortex::mesh {
namespace {

using ::testing::HasSubstr;

/// Room for any list below; each test narrows the member it is about.
constexpr EvaluationBudget roomy{.maxCycles      = 50'000'000,
                                 .maxCells       = 20'000'000,
                                 .maxSolutions   = 10,
                                 .maxOutputBytes = 50'000'000};

constexpr std::string_view generator =
    "from n = n : from (n + 1);\n"
    "upTo n xs = if n == 0 then [] else (case xs of [] => [] ; (y : ys) => "
    "y : upTo (n - 1) ys);\n"
    "count n acc = if n == 0 then acc else count (n - 1) (acc + 1);\n";

std::expected<EvaluatedValue, std::string>
vlace(const std::string_view program, const EvaluationBudget budget = roomy) {
  return xanadu::frontend_runner::evaluate(
      Frontend::Vlace, std::string{generator} + std::string{program}, budget);
}

std::optional<CellRef> below(const ArenaManifold &arena, const CellRef from,
                             const std::string_view name) {
  for (const auto &edge : arena.dimensionsOf(from))
    if (arena.textOf(edge.dim) == name && edge.pos != noCell) return edge.pos;
  return std::nullopt;
}

/// The value the argument record @p record holds.
std::optional<CellRef> argument(const ArenaManifold &arena,
                                const std::optional<CellRef> record) {
  if (!record) return std::nullopt;
  const auto wrapper = below(arena, *record, "d.mesh.value");
  if (!wrapper) return std::nullopt;
  const auto target = readOccurrenceTarget(arena, *wrapper);
  return target ? std::optional{*target} : std::nullopt;
}

struct ListRead {
  std::size_t length{0};
  bool inOrder{true};
  bool ended{false};
};

/// Walks a list of 1, 2, 3, … that begins at @p cell.
ListRead readList(const ArenaManifold &arena, CellRef cell) {
  ListRead out;
  for (;;) {
    const auto head = below(arena, cell, "d.mesh.arguments");
    if (!head) {
      out.ended = arena.textOf(cell) == "Nil";
      return out;
    }
    const auto item = argument(arena, head);
    const auto tail = argument(arena, below(arena, *head, "d.mesh.arguments"));
    if (!item || !tail) return out;
    ++out.length;
    out.inOrder &=
        arena.asInt64(*item) == static_cast<std::int64_t>(out.length);
    cell = *tail;
  }
}

class VlaceMeshListTest : public ::testing::TestWithParam<std::size_t> {};

TEST_P(VlaceMeshListTest, AListOfAnyLengthComesBackWhole) {
  const auto length = GetParam();
  const auto result = vlace(std::format("upTo {} (from 1)", length));
  ASSERT_TRUE(result) << result.error();
  const auto cells = readResultCells(*result);
  ASSERT_TRUE(cells) << cells.error();
  ASSERT_EQ(cells->size(), 1U);
  const auto list = readList(result->context->arena, cells->front());
  EXPECT_EQ(list.length, length);
  EXPECT_TRUE(list.inOrder);
  EXPECT_TRUE(list.ended);
}

/// 512 was the longest a list could be.
INSTANTIATE_TEST_SUITE_P(Lengths, VlaceMeshListTest,
                         ::testing::Values(0, 1, 510, 511, 512, 513, 2'000,
                                           10'000));

/// What arrives is what was made: a long list goes through its signed carrier
/// and back like a short one.
TEST(VlaceMeshTest, ALongListSurvivesPublication) {
  constexpr std::size_t length = 2'000;
  const auto dir               = test_support::scratchDir("vlace-mesh-publish");
  const auto keys              = xanadu::createMutableKeys();
  const NodeId identity{"vlace-mesh-author", keys.publicKey.hex(), 1};
  const auto evaluated = vlace(std::format("upTo {} (from 1)", length));
  ASSERT_TRUE(evaluated) << evaluated.error();
  const auto scroll = [&](const std::string_view name) {
    return std::make_shared<xanadu::UserPermascroll>(
        xanadu::UserPermascroll::Config{.storageDir = dir / name});
  };
  xanadu::Store publisher(scroll("author-scroll"));
  const auto seed = publishValue(
      publisher, {}, evaluated->context->arena, evaluated->root, keys, identity,
      {"fixture authorship", "fixture signature"}, dir / "seed");
  ASSERT_TRUE(seed) << seed.error();

  xanadu::DirectoryContentSource content;
  for (const auto &payload : seed->payloads)
    content.add(payload.torrent.file, payload.path.string());
  content.add(seed->history.torrentFile,
              (dir / "seed" / seed->history.hash.hex()).string());
  content.add(seed->carrier.file, seed->carrierPath.string());
  const auto received =
      fetchValue(seed->carrier.hash, content, scroll("receiver-scroll"));
  ASSERT_TRUE(received) << received.error();
  const auto rows =
      readResultCells(*received->manifold, received->root, *received->store);
  ASSERT_TRUE(rows) << rows.error();
  EXPECT_EQ(rows->size(), 1U);
}

/// What @p program costs the VM, from a run with room to spare.
std::size_t cyclesOf(const std::string_view program) {
  const auto result = vlace(program);
  EXPECT_TRUE(result) << result.error();
  return result ? result->context->vm.totalCycles() : 0;
}

/// The budget is the VM's own count: a program passes on what it costs and is
/// stopped one cycle short of that, however much arena work a cycle does.
class VlaceMeshCyclesTest : public ::testing::TestWithParam<std::string_view> {
};

TEST_P(VlaceMeshCyclesTest, TheBudgetIsWhatTheVmCounts) {
  const auto cycles = cyclesOf(GetParam());
  ASSERT_GT(cycles, 1'000U);
  auto budget      = roomy;
  budget.maxCycles = cycles;
  const auto fits  = vlace(GetParam(), budget);
  EXPECT_TRUE(fits) << fits.error();
  budget.maxCycles   = cycles - 1;
  const auto stopped = vlace(GetParam(), budget);
  ASSERT_FALSE(stopped);
  EXPECT_THAT(stopped.error(), HasSubstr("cycles"));
}

/// One run, and an answer whose parts take a run each to copy out: the runs
/// share the budget, so an endless answer is stopped as an endless loop is.
INSTANTIATE_TEST_SUITE_P(Programs, VlaceMeshCyclesTest,
                         ::testing::Values("count 300 0", "upTo 200 (from 1)"));

TEST(VlaceMeshTest, AnEndlessAnswerStopsOnTheJobsBudget) {
  auto budget      = roomy;
  budget.maxCycles = 50'000;
  const auto cut   = vlace("from 1", budget);
  ASSERT_FALSE(cut);
  EXPECT_THAT(cut.error(), HasSubstr("cycles"));

  budget          = roomy;
  budget.maxCells = 200'000;
  const auto full = vlace("from 1", budget);
  ASSERT_FALSE(full);
  EXPECT_THAT(full.error(), HasSubstr("cannot allocate"));
}

/// A route whose program leaves three lazy values in its answer: a number and a
/// term it evaluated, and one it never looked at.
class LazyRoute final : public SourceFrontend {
public:
  std::expected<void, std::string>
  checkSyntax(std::string_view /*source*/,
              SyntaxLimits /*limits*/) const override {
    return {};
  }
  void evaluate(WorkerContext &context, ResultBuilder &result, CellRef &tail,
                std::string_view /*source*/,
                EvaluationBudget /*budget*/) const override {
    auto &vm       = context.vm;
    auto &arena    = context.arena;
    const auto num = [&](const std::int64_t n) {
      return arena.makeScalarCell(n);
    };
    const auto term = context.core.vlog().makeTerm("pair", {num(5), num(6)});
    const auto sum =
        test_support::lazyOf(vm, OpcodeKind::Add, {num(3), num(4)});
    const auto pair   = test_support::lazyOf(vm, OpcodeKind::Value, {term});
    const auto unread = test_support::lazyOf(vm, OpcodeKind::Fail, {});
    const auto mode   = num(static_cast<std::int64_t>(LazyMode::Trap));
    for (const CellRef lazy : {sum, pair}) {
      const auto force = vm.mintOpcode(OpcodeKind::Force);
      context.core.bindInput(force, lazy);
      context.core.bindInput(force, mode);
      context.core.bindOutput(force, arena.makeCell());
      expectWritten(arena.link(force, context.core.dims().spin, DimVector::POS,
                               vm.mintOpcode(OpcodeKind::Halt)));
      const auto done = vm.run(vm.spawnCursor(force, "force"), 100);
      if (!done.success) throw std::runtime_error(done.errorMessage);
    }
    for (const CellRef lazy : {sum, pair, unread}) result.append(tail, lazy);
  }
};

TEST(MeshLazyResultTest, AnEvaluatedLazyValueLeavesAsItsValue) {
  SourceRoutes routes;
  routes.install(Frontend::Vicon, std::make_shared<LazyRoute>());
  const auto result = evaluate(routes, Frontend::Vicon, "", roomy);
  ASSERT_TRUE(result) << result.error();
  const auto cells = readResultCells(*result);
  ASSERT_TRUE(cells) << cells.error();
  ASSERT_EQ(cells->size(), 3U);
  auto &vm          = result->context->vm;
  const auto &arena = result->context->arena;
  for (const CellRef cell : {(*cells)[0], (*cells)[1]})
    EXPECT_FALSE(vm.lazyCell(cell));
  EXPECT_EQ(arena.asInt64((*cells)[0]), 7);
  const auto parts = result->context->core.vlog().argumentsOf((*cells)[1]);
  ASSERT_EQ(parts.size(), 2U);
  EXPECT_EQ(arena.asInt64(parts[1]), 6);
  // Nothing is run to publish an answer, so this one stays what it is.
  const auto unread = vm.lazyCell((*cells)[2]);
  ASSERT_TRUE(unread);
  EXPECT_FALSE(unread->done());
}

} // namespace
} // namespace zigzag::vortex::mesh
