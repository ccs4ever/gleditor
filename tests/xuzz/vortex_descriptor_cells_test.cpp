/**
 * @file vortex_descriptor_cells_test.cpp
 * @brief Contract, frame and closure descriptors are cell trees: promoted,
 *        reloaded and run from the cells, with the retired text forms refused
 *        by name.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

#include "../support/contract_executor.hpp"
#include "../support/scratch_dir.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/program_export.hpp"
#include "common/xanadu/zigzag/query_scalar.hpp"
#include "contract_cells_test_support.hpp"

namespace {

using zigzag::CellRef;
using zigzag::DimVector;
using zigzag::vortex::ClosureDescriptorSpec;
using zigzag::vortex::ClosureInputSource;
using zigzag::vortex::FrameDescriptorSpec;
using zigzag::vortex::FramePortKind;
using zigzag::vortex::OpcodeKind;

struct TempDir {
  std::filesystem::path path =
      test_support::scratchRoot() /
      ("vortex_descriptor_cells_" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  TempDir() { std::filesystem::create_directories(path); }
  ~TempDir() {
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
  }
};

struct Harness {
  Harness() { test_support::withContractExecutor(vm); }

  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};

  /// A frame of one Stream slot, as a closure's body needs.
  CellRef frame(const CellRef slot) {
    const auto entry = vm.mintOpcode(OpcodeKind::ReturnFrame);
    const auto made  = vm.makeFrameDescriptor(FrameDescriptorSpec{
         .entry         = entry,
         .locals        = {slot},
         .argumentPorts = {{slot, FramePortKind::Stream}},
         .resultPorts   = {{slot, FramePortKind::Cell}},
    });
    EXPECT_TRUE(made);
    return made.value_or(0);
  }
};

TEST(VortexDescriptorCellsTest, AFrameDescriptorIsCellsAndCarriesNoText) {
  Harness h;
  const auto slot = h.arena.makeCell("slot");
  const auto root = h.frame(slot);
  EXPECT_EQ(h.arena.textOf(root), "");
  const auto marker = h.core.findDimension("d.vortex.frame");
  ASSERT_TRUE(marker);
  EXPECT_EQ(h.arena.linked(root, *marker, DimVector::POS), root);
  const auto sealed = h.core.findDimension("d.vortex.frame.sealed");
  ASSERT_TRUE(sealed);
  EXPECT_EQ(h.arena.linked(root, *sealed, DimVector::POS), root);

  // The port kind is a cell on an edge, so no role spells direction and kind
  // together.
  const auto kindDim = h.core.findDimension("d.vortex.port-kind");
  ASSERT_TRUE(kindDim);
  std::vector<std::string> roles;
  std::vector<std::string> kinds;
  auto record = h.arena.linked(root, h.core.dims().grab, DimVector::POS);
  while (record) {
    roles.push_back(h.arena.textOf(*record));
    if (const auto kind = h.arena.linked(*record, *kindDim, DimVector::POS))
      kinds.push_back(h.arena.textOf(*kind));
    record = h.arena.linked(*record, h.core.dims().step, DimVector::POS);
  }
  EXPECT_THAT(roles, testing::ElementsAre("ref.entry", "ref.local",
                                          "ref.argument", "ref.result"));
  EXPECT_THAT(kinds, testing::ElementsAre("stream", "cell"));

  const auto parsed = h.vm.frameDescriptor(root);
  ASSERT_TRUE(parsed);
  ASSERT_EQ(parsed->argumentPorts.size(), 1u);
  EXPECT_EQ(parsed->argumentPorts[0].kind, FramePortKind::Stream);
  ASSERT_EQ(parsed->resultPorts.size(), 1u);
  EXPECT_EQ(parsed->resultPorts[0].kind, FramePortKind::Cell);
}

TEST(VortexDescriptorCellsTest, AReservedFrameReadsOnlyOnceFinalized) {
  Harness h;
  const auto slot     = h.arena.makeCell("slot");
  const auto reserved = h.vm.reserveFrameDescriptor();
  ASSERT_TRUE(reserved);
  EXPECT_FALSE(h.vm.frameDescriptor(*reserved));
  const auto entry = h.vm.mintOpcode(OpcodeKind::ReturnFrame);
  const FrameDescriptorSpec spec{
      .entry         = entry,
      .locals        = {slot},
      .argumentPorts = {{slot, FramePortKind::Cell}}};
  ASSERT_TRUE(h.vm.finalizeFrameDescriptor(*reserved, spec));
  EXPECT_TRUE(h.vm.frameDescriptor(*reserved));
  EXPECT_FALSE(h.vm.finalizeFrameDescriptor(*reserved, spec));
}

TEST(VortexDescriptorCellsTest, TheRetiredTextTaggedFrameIsRefusedByName) {
  Harness h;
  const auto old = h.arena.makeCell("VORTEX_FRAME/2");
  const auto got = h.vm.frameDescriptor(old);
  ASSERT_FALSE(got);
  EXPECT_THAT(got.error().message, testing::HasSubstr("VORTEX_FRAME/2"));
  EXPECT_FALSE(h.vm.frameDescriptor(h.arena.makeCell("anything else")));
}

TEST(VortexDescriptorCellsTest, AFormalNameIsACellOnTheRecordNotItsRole) {
  Harness h;
  const auto slot  = h.arena.makeCell("slot");
  const auto frame = h.frame(slot);
  const auto made  = h.vm.makeClosureDescriptor(ClosureDescriptorSpec{
       .frameDescriptor    = frame,
       .captureStreamCount = 0,
       .maxFormalCount     = 1,
       .frameInputs        = {{ClosureInputSource::Applied, 0}},
       .formalNames        = std::vector<std::optional<std::string>>{"payload"},
  });
  ASSERT_TRUE(made);

  bool found  = false;
  auto record = h.arena.linked(*made, h.core.dims().grab, DimVector::POS);
  while (record) {
    const auto role = h.arena.textOf(*record);
    EXPECT_EQ(role.find(':'), std::string::npos) << role;
    EXPECT_EQ(role.find("payload"), std::string::npos) << role;
    if (role == "name.formal") {
      const auto name =
          h.arena.linked(*record, h.core.dims().name, DimVector::POS);
      ASSERT_TRUE(name);
      EXPECT_EQ(h.arena.textOf(*name), "payload");
      found = true;
    }
    record = h.arena.linked(*record, h.core.dims().step, DimVector::POS);
  }
  EXPECT_TRUE(found);

  const auto kind =
      h.arena.linked(*made, *h.core.dims().runtimeObjectClaim, DimVector::POS);
  ASSERT_TRUE(kind);
  EXPECT_EQ(h.arena.textOf(*kind), zigzag::closureDescriptorKind);
  const auto parsed = h.vm.closureDescriptor(*made);
  ASSERT_TRUE(parsed);
  ASSERT_TRUE(parsed->formalNames);
  EXPECT_EQ((*parsed->formalNames)[0], "payload");

  // Old shape, by name: the versioned tag and the name spelled into the role.
  const auto restate = [&](const CellRef cell, const std::string_view text) {
    const auto span = h.arena.intern(text);
    const std::vector<xanadu::PrimediaSpan> content{span};
    return h.arena.setContent(cell, content);
  };
  ASSERT_TRUE(restate(*kind, "VORTEX_CLOSURE_DESCRIPTOR/3"));
  EXPECT_FALSE(h.vm.closureDescriptor(*made));
  ASSERT_TRUE(restate(*kind, zigzag::closureDescriptorKind));
  EXPECT_TRUE(h.vm.closureDescriptor(*made));
  auto first = *h.arena.linked(*made, h.core.dims().grab, DimVector::POS);
  while (h.arena.textOf(first) != "name.formal")
    first = *h.arena.linked(first, h.core.dims().step, DimVector::POS);
  ASSERT_TRUE(restate(first, "name.formal:payload"));
  const auto refused = h.vm.closureDescriptor(*made);
  ASSERT_FALSE(refused);
  EXPECT_THAT(refused.error().message, testing::HasSubstr("unknown record"));
}

TEST(VortexDescriptorCellsTest, ContractsRunFromTheirTreesAfterReload) {
  TempDir temporary;
  auto scroll = std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = temporary.path / "scroll"});
  {
    Harness h;
    const auto subject = h.arena.makeScalarCell(std::int64_t{41});
    std::vector<CellRef> program;
    const auto add = [&](const std::string_view syntax) {
      const auto match = h.vm.mintOpcode(OpcodeKind::MatchContract);
      h.core.bindInput(match, contract_test::cellsOf(h.core, syntax));
      h.core.bindInput(match, h.arena.makeScalarCell(std::int64_t{1}));
      h.core.bindInput(match, subject);
      h.core.bindOutput(match, h.arena.makeCell());
      if (!program.empty())
        zigzag::expectWritten(h.arena.link(program.back(), h.core.dims().spin,
                                           DimVector::POS, match));
      program.push_back(match);
    };
    add("Int | String");
    add("Bool");
    add("Stream<Int> | (Int?)");
    const auto halt = h.vm.mintOpcode(OpcodeKind::Halt);
    zigzag::expectWritten(
        h.arena.link(program.back(), h.core.dims().spin, DimVector::POS, halt));
    zigzag::expectWritten(h.arena.link(h.core.home(), h.core.dims().spin,
                                       DimVector::POS, program.front()));
    program.push_back(halt);
    xanadu::Store store(scroll);
    (void)zigzag::vortex::exportProgram(h.core, h.vm, program, store);
    store.save((temporary.path / "program").string());
  }

  xanadu::Store loaded(scroll);
  loaded.load((temporary.path / "program").string());
  ASSERT_TRUE(loaded.structureHead());
  const auto manifold = loaded.rebuildManifold(*loaded.structureHead());
  zigzag::ArenaManifold arena(&manifold, loaded);
  zigzag::vortex::VortexCore core(arena);
  zigzag::vortex::VortexVM vm(core);
  test_support::withContractExecutor(vm);
  std::vector<CellRef> graph;
  auto next = arena.linked(core.home(), core.dims().spin, DimVector::POS);
  while (next) {
    graph.push_back(*next);
    next = arena.linked(*next, core.dims().spin, DimVector::POS);
  }
  ASSERT_EQ(graph.size(), 4u);
  const auto cursor    = vm.spawnCursor(graph.front(), "reloaded-contracts");
  const auto execution = vm.run(cursor, 200);
  ASSERT_TRUE(execution.success) << execution.errorMessage;
  EXPECT_EQ(arena.asBool(core.outputsOf(graph[0]).front()), true);
  EXPECT_EQ(arena.asBool(core.outputsOf(graph[1]).front()), false);
  EXPECT_EQ(arena.asBool(core.outputsOf(graph[2]).front()), true);
}

TEST(VortexDescriptorCellsTest, ARetiredTextContractOperandFaultsByName) {
  Harness h;
  (void)xanadu::vql::mintContractCells(h.core, contract_test::typeOf("Int"));
  const auto match = h.vm.mintOpcode(OpcodeKind::MatchContract);
  const auto halt  = h.vm.mintOpcode(OpcodeKind::Halt);
  zigzag::expectWritten(
      h.arena.link(match, h.core.dims().spin, DimVector::POS, halt));
  h.core.bindInput(match, h.arena.makeCell("VQL_CONTRACT/4\nInt"));
  h.core.bindInput(match, h.arena.makeScalarCell(std::int64_t{1}));
  h.core.bindInput(match, h.arena.makeScalarCell(std::int64_t{3}));
  h.core.bindOutput(match, h.arena.makeCell());
  const auto cursor    = h.vm.spawnCursor(match, "retired-contract");
  const auto execution = h.vm.run(cursor, 10);
  EXPECT_FALSE(execution.success);
  EXPECT_THAT(execution.errorMessage, testing::HasSubstr("VQL_CONTRACT/4"));
}

} // namespace
