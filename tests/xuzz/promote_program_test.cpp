/**
 * @file promote_program_test.cpp
 * @brief A VQL program persisted the way the zigzag palette persists it runs
 * identically after the store is saved and reloaded
 * (design/projects/vortex-export-relocation.md, section 14).
 *
 * The palette compiles through a VortexHost bound to the slice's manifold and
 * hands the entry opcode to promoteAndAttachToStore. Each case here does the
 * same, then saves the store, loads it into a fresh one and runs the program
 * from the cell the attach link names, and compares what it produced with the
 * same program run without ever being persisted.
 */
#include <gtest/gtest.h>

#include <gmock/gmock.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <unordered_map>
#include <vector>

#include "../support/scratch_dir.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vortex/vortex_host.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"

namespace {
using testing::HasSubstr;
using xanadu::Store;
using zigzag::CellRef;
using zigzag::DimVector;
using namespace zigzag::vortex;

struct TempDir {
  std::filesystem::path path =
      test_support::scratchRoot() /
      ("promote_program_" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  TempDir() { std::filesystem::create_directories(path); }
  ~TempDir() {
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
  }
};

/// A slice with a rank of numbers on d.values, as a user's document would
/// have, and the cell a palette query is attached to.
struct Slice {
  std::shared_ptr<xanadu::UserPermascroll> scroll;
  Store store;
  xanadu::MicroversionId version;
  CellRef target{};

  explicit Slice(std::shared_ptr<xanadu::UserPermascroll> shared)
      : scroll(std::move(shared)), store(scroll) {
    version           = store.sliceGenesis({});
    const auto values = store.makeDimension(version, "d.values");
    version           = values.version;
    auto last         = *store.homeCell();
    for (const auto *text : {"1", "2", "3"}) {
      version         = store.makeCell(version, text);
      const auto cell = *store.cellRefOf(version);
      version = store.setLink(version, last, values.dim, DimVector::POS, cell);
      last    = cell;
    }
    version = store.makeCell(version, "attach here");
    target  = *store.cellRefOf(version);
  }
};

/// What a run left behind that a user can see: the texts of the result slots,
/// then the texts along d.created from home, the dimension found by name on
/// the d.dims rank, or by the arena's own name table where the base manifold
/// has no reader for the rank's text.
std::vector<std::string> observe(const VortexHost &host,
                                 const std::vector<CellRef> &slots) {
  const auto &ctx   = host.primaryContext();
  const auto &arena = ctx.arena;
  std::vector<std::string> seen;
  for (const auto slot : slots)
    for (const auto cell : ctx.vm.resultCells(slot))
      seen.push_back(arena.textOf(cell));
  seen.emplace_back("|");
  if (const auto home = arena.home())
    if (const auto dim = ctx.core.findDimension("d.created").or_else([&] {
          return arena.dimensionNamed("d.created");
        })) {
      auto at = arena.linked(*home, *dim, DimVector::POS);
      for (std::size_t guard = 0; at && guard < 64; ++guard) {
        seen.push_back(arena.textOf(*at));
        at = arena.linked(*at, *dim, DimVector::POS);
      }
    }
  return seen;
}

/// The program's instruction chain as the VM reads it: each opcode's kind with
/// its operand and output counts, so a lost operand wing shows as a number.
std::vector<std::string> shapeOf(const VortexHost &host, const CellRef entry) {
  const auto &ctx = host.primaryContext();
  std::vector<std::string> shape;
  std::vector<std::string> arenaNumbers;
  auto at = std::optional<CellRef>{entry};
  for (std::size_t guard = 0; at && guard < 256; ++guard) {
    const auto kind = ctx.vm.getOpcodeKind(*at);
    std::string row = kind ? std::string{opcodeInfo(*kind).identifier} : "?";
    row += " in=" + std::to_string(ctx.core.inputsOf(*at).size());
    row += " out=" + std::to_string(ctx.core.outputsOf(*at).size());
    shape.push_back(row);
    at = ctx.arena.linked(*at, ctx.core.dims().spin, DimVector::POS);
  }
  return shape;
}

/// Operands that still hold a number of the session arena a program was
/// compiled in: ephemeralBit marks them, and nothing in a store may carry it.
std::vector<std::string> arenaNumbers(const VortexHost &host,
                                      const CellRef entry) {
  const auto &ctx = host.primaryContext();
  std::vector<std::string> found;
  auto at = std::optional<CellRef>{entry};
  for (std::size_t guard = 0; at && guard < 256; ++guard) {
    for (const auto operand : ctx.core.inputsOf(*at))
      if (const auto number = ctx.arena.asInt64(operand);
          number && *number >= 0 &&
          zigzag::isEphemeral(static_cast<CellRef>(*number)))
        found.push_back(std::to_string(*number));
    at = ctx.arena.linked(*at, ctx.core.dims().spin, DimVector::POS);
  }
  return found;
}

struct Outcome {
  bool compiled{false};
  std::vector<std::string> shape;
  std::vector<std::string> arenaNumbers;
  bool promoted{false};
  bool ran{false};
  std::string error;
  std::vector<std::string> seen;
};

/// The program run where it was compiled, never persisted.
Outcome runLive(const std::string &query) {
  Slice slice(std::make_shared<xanadu::UserPermascroll>());
  auto manifold = slice.store.rebuildManifold(slice.version);
  VortexHost host(&manifold);
  auto compiled = host.compileAndAttachVQL(query, slice.target, "d.spin",
                                           DimVector::POS, false);
  Outcome out{.compiled = compiled.success, .error = compiled.errorMessage};
  if (!compiled.success || !compiled.cursor) return out;
  out.shape      = shapeOf(host, *compiled.entryOpcode);
  const auto run = host.primaryContext().vm.run(*compiled.cursor, 100000);
  out.ran        = run.success;
  if (!run.success) out.error = run.errorMessage;
  out.seen = observe(host, compiled.resultSlots);
  return out;
}

/// The program persisted by promoteAndAttachToStore, the store saved and
/// loaded into a fresh one, and the program run from the cell it hangs on.
Outcome runPersisted(const std::string &query) {
  TempDir temporary;
  auto scroll = std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = temporary.path / "scroll"});
  Outcome out;
  CellRef entry{};
  CellRef target{};
  std::vector<CellRef> slots;
  {
    Slice slice(scroll);
    target        = slice.target;
    auto manifold = slice.store.rebuildManifold(slice.version);
    VortexHost host(&manifold);
    auto compiled = host.compileAndAttachVQL(query, slice.target, "d.spin",
                                             DimVector::POS, false);
    out.compiled  = compiled.success;
    out.error     = compiled.errorMessage;
    if (!compiled.success || !compiled.entryOpcode) return out;
    const auto promoted = host.promoteAndAttachToStore(
        *compiled.entryOpcode, slice.target, "d.spin", DimVector::POS,
        slice.store, slice.version);
    out.promoted = promoted.has_value();
    if (!promoted) return out;
    entry = promoted->cells.front();
    std::unordered_map<CellRef, CellRef> real;
    for (std::size_t i = 0; i < promoted->arena.size(); ++i)
      real.emplace(promoted->arena[i], promoted->cells[i]);
    for (const auto slot : compiled.resultSlots)
      if (const auto found = real.find(slot); found != real.end())
        slots.push_back(found->second);
    slice.store.save((temporary.path / "slice").string());
  }
  Store reloaded(scroll);
  reloaded.load((temporary.path / "slice").string());
  const auto manifold =
      reloaded.rebuildManifold(reloaded.primaryCurrentVersion());
  VortexHost host(&manifold);
  auto &ctx = host.primaryContext();
  // The attach link is what a user follows to the program.
  const auto spin = manifold.dimensionNamed("d.spin", reloaded);
  if (!spin || manifold.linked(target, *spin, DimVector::POS) != entry) {
    out.error = "the attach link no longer names the entry";
    return out;
  }
  out.shape         = shapeOf(host, entry);
  out.arenaNumbers  = arenaNumbers(host, entry);
  const auto cursor = ctx.vm.spawnCursor(entry, "reloaded-palette-program");
  const auto run    = ctx.vm.run(cursor, 100000);
  out.ran           = run.success;
  if (!run.success) out.error = run.errorMessage;
  out.seen = observe(host, slots);
  return out;
}

void expectSurvives(const std::string &query) {
  SCOPED_TRACE(query);
  const auto live = runLive(query);
  ASSERT_TRUE(live.compiled) << live.error;
  ASSERT_TRUE(live.ran) << live.error;
  const auto persisted = runPersisted(query);
  ASSERT_TRUE(persisted.compiled) << persisted.error;
  ASSERT_TRUE(persisted.promoted) << "promoteAndAttachToStore refused";
  EXPECT_EQ(persisted.shape, live.shape);
  EXPECT_THAT(persisted.arenaNumbers, testing::IsEmpty());
  EXPECT_TRUE(persisted.ran) << persisted.error;
  EXPECT_EQ(persisted.seen, live.seen);
}

TEST(PromoteProgramTest, ADimensionProgramRunsIdenticallyAfterReload) {
  expectSurvives("##/+d.created%\"Compiled\"");
}

TEST(PromoteProgramTest, ConstantsRunIdenticallyAfterReload) {
  expectSurvives("return %\"hello\"");
}

TEST(PromoteProgramTest, ArithmeticRunsIdenticallyAfterReload) {
  expectSurvives("def pure sum(): Int := 1 + 2; sum()");
}

TEST(PromoteProgramTest, ControlFlowRunsIdenticallyAfterReload) {
  expectSurvives("for $x in ##/d.values where $x >= 2 return $x");
}

} // namespace
