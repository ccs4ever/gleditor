#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "../support/scratch_dir.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/program_export.hpp"

namespace {

using zigzag::CellRef;
using zigzag::DimVector;
using zigzag::vortex::ClosureCallMode;
using zigzag::vortex::ClosureDescriptorSpec;
using zigzag::vortex::ClosureFrameInput;
using zigzag::vortex::ClosureInputSource;
using zigzag::vortex::FrameDescriptorSpec;
using zigzag::vortex::FramePortKind;
using zigzag::vortex::OpcodeKind;

struct TempDir {
  std::filesystem::path path =
      test_support::scratchRoot() /
      ("vortex_closures_" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  TempDir() { std::filesystem::create_directories(path); }
  ~TempDir() {
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
  }
};

struct Harness {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};

  CellRef op(const OpcodeKind kind) { return vm.mintOpcode(kind); }

  void next(const CellRef from, const CellRef to) {
    ASSERT_TRUE(arena.link(from, core.dims().spin, DimVector::POS, to));
  }

  std::pair<CellRef, CellRef> emptyStream(const std::string_view label) {
    const auto slot  = arena.makeCell(label);
    const auto clear = op(OpcodeKind::StreamClear);
    core.bindOutput(clear, slot);
    return {clear, slot};
  }

  CellRef explicitMode() {
    return arena.makeScalarCell(
        static_cast<std::int64_t>(ClosureCallMode::Explicit));
  }
};

TEST(VortexClosureExportTest,
     ProgramReferencesPreserveClosureCaptureStreamsAcrossReload) {
  TempDir temporary;
  auto scroll = std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = temporary.path / "scroll"});
  std::vector<CellRef> originalCaptures;
  std::vector<CellRef> originalApplied;
  std::vector<zigzag::vortex::CellValue> expectedCaptures;
  std::vector<zigzag::vortex::CellValue> expectedApplied;
  {
    Harness h;
    const auto frameCapture = h.arena.makeCell("frame capture stream");
    const auto frameApplied = h.arena.makeCell("frame applied stream");
    const auto ret          = h.op(OpcodeKind::ReturnFrame);
    const auto frame        = h.vm.makeFrameDescriptor(FrameDescriptorSpec{
               .entry         = ret,
               .locals        = {frameCapture, frameApplied},
               .argumentPorts = {{frameCapture, FramePortKind::Stream},
                                 {frameApplied, FramePortKind::Stream}},
               .resultPorts   = {{frameCapture, FramePortKind::Stream},
                                 {frameApplied, FramePortKind::Stream}},
    });
    ASSERT_TRUE(frame);
    h.core.bindInput(ret, *frame);
    const auto closureDescriptor =
        h.vm.makeClosureDescriptor(ClosureDescriptorSpec{
            .frameDescriptor    = *frame,
            .captureStreamCount = 1,
            .maxFormalCount     = 1,
            .frameInputs        = {{ClosureInputSource::Capture, 0},
                                   {ClosureInputSource::Applied, 0}},
            .formalNames = std::vector<std::optional<std::string>>{"payload"},
        });
    ASSERT_TRUE(closureDescriptor);

    const auto repeatedCapture = h.arena.makeCell("capture α");
    const auto typedDouble     = h.arena.makeScalarCell(1.5);
    const auto misleadingText  = h.arena.intern("not a numeric rendering");
    const std::vector<xanadu::PrimediaSpan> doubleContent{misleadingText};
    ASSERT_TRUE(h.arena.setContent(typedDouble, doubleContent));
    originalCaptures = {repeatedCapture,
                        h.arena.makeScalarCell(std::int64_t{41}),
                        repeatedCapture, typedDouble};
    originalApplied  = {h.arena.makeCell("applied β"),
                        h.arena.makeScalarCell(std::int64_t{99}),
                        h.arena.makeCell("applied β")};
    expectedCaptures = {zigzag::vortex::CellValue{std::string{"capture α"}},
                        zigzag::vortex::CellValue{std::int64_t{41}},
                        zigzag::vortex::CellValue{std::string{"capture α"}},
                        zigzag::vortex::CellValue{1.5}};
    expectedApplied  = {zigzag::vortex::CellValue{std::string{"applied β"}},
                        zigzag::vortex::CellValue{std::int64_t{99}},
                        zigzag::vortex::CellValue{std::string{"applied β"}}};
    const auto captureStream  = h.arena.makeCell("capture stream source");
    const auto appliedStream  = h.arena.makeCell("applied stream source");
    const auto appendCaptures = h.op(OpcodeKind::StreamAppend);
    for (const auto cell : originalCaptures)
      h.core.bindInput(appendCaptures, cell);
    h.core.bindOutput(appendCaptures, captureStream);
    const auto appendApplied = h.op(OpcodeKind::StreamAppend);
    for (const auto cell : originalApplied)
      h.core.bindInput(appendApplied, cell);
    h.core.bindOutput(appendApplied, appliedStream);
    const auto closureHandle = h.arena.makeCell("closure result slot");
    const auto create        = h.op(OpcodeKind::CreateClosure);
    h.core.bindInput(create, *closureDescriptor);
    h.core.bindInput(create, captureStream);
    h.core.bindOutput(create, closureHandle);
    const auto [clearContext, contextStream] =
        h.emptyStream("empty hidden context");
    const auto outputCapture = h.arena.makeCell("capture output");
    const auto outputApplied = h.arena.makeCell("applied output");
    const auto apply         = h.op(OpcodeKind::ApplyClosure);
    h.core.bindInput(apply, closureHandle);
    h.core.bindInput(apply, h.explicitMode());
    h.core.bindInput(apply, contextStream);
    h.core.bindInput(apply, h.arena.makeScalarCell(std::int64_t{1}));
    h.core.bindInput(apply, h.arena.makeCell(""));
    h.core.bindInput(apply, appliedStream);
    h.core.bindOutput(apply, outputCapture);
    h.core.bindOutput(apply, outputApplied);
    const auto halt = h.op(OpcodeKind::Halt);
    h.next(appendCaptures, appendApplied);
    h.next(appendApplied, create);
    h.next(create, clearContext);
    h.next(clearContext, apply);
    h.next(apply, halt);
    h.next(h.core.home(), appendCaptures);

    const std::vector<CellRef> program{
        appendCaptures, appendApplied, create, clearContext, apply, halt, ret};
    xanadu::Store store(scroll);
    const auto exported =
        zigzag::vortex::exportProgram(h.core, h.vm, program, store);
    EXPECT_FALSE(exported.isZero());
    store.save((temporary.path / "program").string());
  }

  xanadu::Store loaded(scroll);
  loaded.load((temporary.path / "program").string());
  ASSERT_TRUE(loaded.structureHead());
  const auto manifold = loaded.rebuildManifold(*loaded.structureHead());
  zigzag::ArenaManifold arena(&manifold, loaded);
  zigzag::vortex::VortexCore core(arena);
  zigzag::vortex::VortexVM vm(core);
  const auto first =
      arena.linked(core.home(), core.dims().spin, DimVector::POS);
  ASSERT_TRUE(first);
  std::vector<CellRef> graph;
  auto next = first;
  while (next) {
    graph.push_back(*next);
    next = arena.linked(*next, core.dims().spin, DimVector::POS);
  }
  ASSERT_GE(graph.size(), 5u);
  ASSERT_EQ(vm.getOpcodeKind(graph[2]), OpcodeKind::CreateClosure);
  ASSERT_EQ(vm.getOpcodeKind(graph[4]), OpcodeKind::ApplyClosure);

  const auto cursor    = vm.spawnCursor(*first, "reloaded-closure");
  const auto execution = vm.run(cursor, 200);
  ASSERT_TRUE(execution.success) << execution.errorMessage;
  const auto outputs = core.outputsOf(graph[4]);
  ASSERT_EQ(outputs.size(), 2u);
  const auto captured = vm.resultCells(cursor, outputs[0]);
  const auto applied  = vm.resultCells(cursor, outputs[1]);
  ASSERT_EQ(captured.size(), originalCaptures.size());
  ASSERT_EQ(applied.size(), originalApplied.size());
  EXPECT_NE(captured.front(), originalCaptures.front());
  EXPECT_NE(applied.front(), originalApplied.front());
  EXPECT_EQ(captured[0], captured[2]);
  for (std::size_t i = 0; i < captured.size(); ++i)
    EXPECT_EQ(core.render(captured[i]), std::optional{expectedCaptures[i]});
  for (std::size_t i = 0; i < applied.size(); ++i)
    EXPECT_EQ(core.render(applied[i]), std::optional{expectedApplied[i]});
  EXPECT_EQ(arena.asInt64(captured[1]), std::optional{std::int64_t{41}});
  EXPECT_EQ(arena.asInt64(applied[1]), std::optional{std::int64_t{99}});
  EXPECT_EQ(arena.asDouble(captured[3]), std::optional{1.5});
  EXPECT_EQ(arena.textOf(captured[3]), "not a numeric rendering");
  const auto handleOutputs = core.outputsOf(graph[2]);
  ASSERT_EQ(handleOutputs.size(), 1u);
  const auto handle = vm.resultCell(cursor, handleOutputs.front());
  ASSERT_TRUE(handle);
  const auto closure = vm.closureValue(*handle);
  ASSERT_TRUE(closure);
  ASSERT_TRUE(closure->descriptor);
  const auto parsedDescriptor = vm.closureDescriptor(*closure->descriptor);
  ASSERT_TRUE(parsedDescriptor);
  ASSERT_TRUE(parsedDescriptor->formalNames);
  ASSERT_EQ(parsedDescriptor->formalNames->size(), 1u);
  EXPECT_EQ((*parsedDescriptor->formalNames)[0], "payload");
  ASSERT_TRUE(parsedDescriptor->presenceTrue);
  ASSERT_TRUE(parsedDescriptor->presenceFalse);
  EXPECT_EQ(arena.asBool(*parsedDescriptor->presenceTrue), true);
  EXPECT_EQ(arena.asBool(*parsedDescriptor->presenceFalse), false);
}

TEST(VortexClosureExportTest,
     ClosedFrameReturnedClosureHandleAppliesInFreshReloadedVM) {
  TempDir temporary;
  auto scroll = std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = temporary.path / "scroll"});
  {
    Harness h;
    const auto innerArgument = h.arena.makeCell("inner capture");
    const auto innerReturn   = h.op(OpcodeKind::ReturnFrame);
    const auto unusedReturn  = h.op(OpcodeKind::ReturnFrame);
    const auto innerBranch   = h.op(OpcodeKind::BranchFalseCell);
    h.core.bindInput(innerBranch, h.arena.makeScalarCell(false));
    h.core.bindInput(innerBranch, innerReturn);
    h.next(innerBranch, unusedReturn);
    const auto innerFrame = h.vm.makeFrameDescriptor(FrameDescriptorSpec{
        .entry         = innerBranch,
        .locals        = {innerArgument},
        .argumentPorts = {{innerArgument, FramePortKind::Stream}},
        .resultPorts   = {{innerArgument, FramePortKind::Stream}},
    });
    ASSERT_TRUE(innerFrame);
    h.core.bindInput(innerReturn, *innerFrame);
    h.core.bindInput(unusedReturn, *innerFrame);
    const auto closureDescriptor =
        h.vm.makeClosureDescriptor(ClosureDescriptorSpec{
            .frameDescriptor    = *innerFrame,
            .captureStreamCount = 1,
            .maxFormalCount     = 0,
            .frameInputs        = {{ClosureInputSource::Capture, 0}},
        });
    ASSERT_TRUE(closureDescriptor);

    const auto frameInput   = h.arena.makeCell("value boxed inside frame");
    const auto localData    = h.arena.makeCell("frame local data");
    const auto closureLocal = h.arena.makeCell("frame local closure");
    const auto box          = h.op(OpcodeKind::VqlBoxScalar);
    h.core.bindInput(box, frameInput);
    h.core.bindOutput(box, localData);
    const auto create = h.op(OpcodeKind::CreateClosure);
    h.core.bindInput(create, *closureDescriptor);
    h.core.bindInput(create, localData);
    h.core.bindOutput(create, closureLocal);
    const auto outerReturn = h.op(OpcodeKind::ReturnFrame);
    h.next(box, create);
    h.next(create, outerReturn);
    const auto outerFrame = h.vm.makeFrameDescriptor(FrameDescriptorSpec{
        .entry       = box,
        .locals      = {localData, closureLocal},
        .resultPorts = {closureLocal},
    });
    ASSERT_TRUE(outerFrame);
    h.core.bindInput(outerReturn, *outerFrame);

    const auto invoke = h.op(OpcodeKind::InvokeFrame);
    h.core.bindInput(invoke, *outerFrame);
    const auto returnedHandle = h.arena.makeCell("returned handle slot");
    h.core.bindOutput(invoke, returnedHandle);
    const auto [clearContext, contextStream] =
        h.emptyStream("empty runtime-bound context");
    const auto applyOutput = h.arena.makeCell("fresh vm result");
    const auto apply       = h.op(OpcodeKind::ApplyClosure);
    h.core.bindInput(apply, returnedHandle);
    h.core.bindInput(apply, h.explicitMode());
    h.core.bindInput(apply, contextStream);
    h.core.bindInput(apply, h.arena.makeScalarCell(std::int64_t{0}));
    h.core.bindOutput(apply, applyOutput);
    const auto halt = h.op(OpcodeKind::Halt);
    h.next(invoke, clearContext);
    h.next(clearContext, apply);
    h.next(apply, halt);
    h.next(h.core.home(), invoke);
    const auto originalCursor =
        h.vm.spawnCursor(invoke, "closure-export-source");
    const auto originalRun = h.vm.run(originalCursor, 100);
    ASSERT_TRUE(originalRun.success) << originalRun.errorMessage;
    const auto originalClosure =
        h.vm.resultCell(originalCursor, returnedHandle);
    ASSERT_TRUE(originalClosure);
    ASSERT_TRUE(h.vm.closureValue(*originalClosure));
    h.vm.setCursorOpcode(originalCursor, std::nullopt);
    h.next(h.core.home(), clearContext);

    xanadu::Store store(scroll);
    const std::vector<CellRef> runtimeBoundProgram{invoke, clearContext, apply,
                                                   halt};
    const auto runtimeExported =
        zigzag::vortex::exportProgram(h.core, h.vm, runtimeBoundProgram, store);
    EXPECT_FALSE(runtimeExported.isZero());
    store.save((temporary.path / "runtime-bound-closure").string());

    // A materialized value is portable graph data; the VM register referring
    // to it requires a separate runtime-binding initialization protocol.
    const auto portableApply  = h.op(OpcodeKind::ApplyClosure);
    const auto portableOutput = h.arena.makeCell("portable result");
    const auto [clearPortableContext, portableContext] =
        h.emptyStream("empty portable context");
    h.core.bindInput(portableApply, *originalClosure);
    h.core.bindInput(portableApply, h.explicitMode());
    h.core.bindInput(portableApply, portableContext);
    h.core.bindInput(portableApply, h.arena.makeScalarCell(std::int64_t{0}));
    h.core.bindOutput(portableApply, portableOutput);
    const auto portableHalt = h.op(OpcodeKind::Halt);
    h.next(clearPortableContext, portableApply);
    h.next(portableApply, portableHalt);
    h.next(h.core.home(), clearPortableContext);
    const std::vector<CellRef> program{clearPortableContext, portableApply,
                                       portableHalt};
    const auto exported =
        zigzag::vortex::exportProgram(h.core, h.vm, program, store);
    EXPECT_FALSE(exported.isZero());
    store.save((temporary.path / "materialized-closure").string());
  }

  xanadu::Store runtimeLoaded(scroll);
  runtimeLoaded.load((temporary.path / "runtime-bound-closure").string());
  ASSERT_TRUE(runtimeLoaded.structureHead());
  const auto runtimeManifold =
      runtimeLoaded.rebuildManifold(*runtimeLoaded.structureHead());
  zigzag::ArenaManifold runtimeArena(&runtimeManifold, runtimeLoaded);
  zigzag::vortex::VortexCore runtimeCore(runtimeArena);
  zigzag::vortex::VortexVM runtimeVM(runtimeCore);
  const auto runtimeFirst = runtimeArena.linked(
      runtimeCore.home(), runtimeCore.dims().spin, DimVector::POS);
  ASSERT_TRUE(runtimeFirst);
  const auto runtimeCursor =
      runtimeVM.spawnCursor(*runtimeFirst, "restored-runtime-closure");
  const auto runtimeExecution = runtimeVM.run(runtimeCursor, 200);
  ASSERT_TRUE(runtimeExecution.success) << runtimeExecution.errorMessage;
  std::optional<CellRef> runtimeOutput;
  for (const auto &cell : runtimeManifold.cells())
    if (runtimeArena.textOf(cell.birthOp) == "fresh vm result")
      runtimeOutput = cell.birthOp;
  ASSERT_TRUE(runtimeOutput);
  const auto runtimeValues =
      runtimeVM.resultCells(runtimeCursor, *runtimeOutput);
  ASSERT_EQ(runtimeValues.size(), 1u);
  EXPECT_EQ(runtimeCore.render(runtimeValues.front()),
            std::optional{zigzag::vortex::CellValue{
                std::string{"value boxed inside frame"}}});

  xanadu::Store loaded(scroll);
  loaded.load((temporary.path / "materialized-closure").string());
  ASSERT_TRUE(loaded.structureHead());
  const auto manifold = loaded.rebuildManifold(*loaded.structureHead());
  zigzag::ArenaManifold arena(&manifold, loaded);
  zigzag::vortex::VortexCore core(arena);
  zigzag::vortex::VortexVM vm(core);
  const auto initializer =
      arena.linked(core.home(), core.dims().spin, DimVector::POS);
  ASSERT_TRUE(initializer);
  ASSERT_EQ(vm.getOpcodeKind(*initializer), OpcodeKind::RestoreBindings);
  const auto clearContext =
      arena.linked(*initializer, core.dims().spin, DimVector::POS);
  ASSERT_TRUE(clearContext);
  ASSERT_EQ(vm.getOpcodeKind(*clearContext), OpcodeKind::StreamClear);
  const auto apply =
      arena.linked(*clearContext, core.dims().spin, DimVector::POS);
  ASSERT_TRUE(apply);
  ASSERT_EQ(vm.getOpcodeKind(*apply), OpcodeKind::ApplyClosure);
  const auto cursor =
      vm.spawnCursor(*initializer, "closure-export-destination");
  const auto execution = vm.run(cursor, 100);
  ASSERT_TRUE(execution.success) << execution.errorMessage;
  const auto outputs = core.outputsOf(*apply);
  ASSERT_EQ(outputs.size(), 1u);
  const auto values = vm.resultCells(cursor, outputs.front());
  ASSERT_EQ(values.size(), 1u);
  EXPECT_EQ(core.render(values.front()),
            std::optional{zigzag::vortex::CellValue{
                std::string{"value boxed inside frame"}}});
}

TEST(VortexClosureExportTest,
     NumericChoiceInDisconnectedFrameRefusesBeforeStoreWrites) {
  Harness h;
  const auto alternative = h.op(OpcodeKind::ReturnFrame);
  const auto choice      = h.op(OpcodeKind::Choice);
  h.core.bindInput(
      choice, h.arena.makeScalarCell(static_cast<std::int64_t>(alternative)));
  h.next(choice, alternative);
  const auto frame = h.vm.makeFrameDescriptor(FrameDescriptorSpec{
      .entry = choice,
  });
  ASSERT_TRUE(frame);
  h.core.bindInput(alternative, *frame);
  const auto descriptor = h.vm.makeClosureDescriptor(ClosureDescriptorSpec{
      .frameDescriptor = *frame,
  });
  ASSERT_TRUE(descriptor);
  const auto value = h.vm.makeClosureValue(*descriptor, {});
  ASSERT_TRUE(value);
  const auto apply = h.op(OpcodeKind::ApplyClosure);
  const auto [clearContext, contextStream] =
      h.emptyStream("empty malformed test context");
  h.core.bindInput(apply, *value);
  h.core.bindInput(apply, h.explicitMode());
  h.core.bindInput(apply, contextStream);
  h.core.bindInput(apply, h.arena.makeScalarCell(std::int64_t{0}));
  h.next(clearContext, apply);
  h.next(h.core.home(), clearContext);
  const std::vector<CellRef> program{clearContext, apply};
  auto scroll = std::make_shared<xanadu::UserPermascroll>();
  xanadu::Store store(scroll);
  const auto before = store.latest();
  try {
    (void)zigzag::vortex::exportProgram(h.core, h.vm, program, store);
    ADD_FAILURE() << "a numeric Choice target must refuse export";
  } catch (const std::runtime_error &error) {
    EXPECT_THAT(std::string{error.what()},
                testing::HasSubstr("cannot export Choice: its control target "
                                   "is a computed value"));
  }
  EXPECT_EQ(store.latest(), before);
}

TEST(VortexClosureExportTest,
     RuntimeBoundStreamHandleAppliesAfterFreshVmReload) {
  TempDir temporary;
  Harness h;
  const auto ret = h.op(OpcodeKind::ReturnFrame);
  const auto frame =
      h.vm.makeFrameDescriptor(FrameDescriptorSpec{.entry = ret});
  ASSERT_TRUE(frame);
  h.core.bindInput(ret, *frame);
  const auto descriptor = h.vm.makeClosureDescriptor(
      ClosureDescriptorSpec{.frameDescriptor = *frame});
  ASSERT_TRUE(descriptor);
  const auto value = h.vm.makeClosureValue(*descriptor, {});
  ASSERT_TRUE(value);
  const auto handleStream = h.arena.makeCell("runtime handle stream");
  const auto append       = h.op(OpcodeKind::StreamAppend);
  h.core.bindInput(append, *value);
  h.core.bindOutput(append, handleStream);
  const auto [clearContext, contextStream] =
      h.emptyStream("empty bound-stream context");
  const auto apply = h.op(OpcodeKind::ApplyClosure);
  h.core.bindInput(apply, handleStream);
  h.core.bindInput(apply, h.explicitMode());
  h.core.bindInput(apply, contextStream);
  h.core.bindInput(apply, h.arena.makeScalarCell(std::int64_t{0}));
  const auto halt = h.op(OpcodeKind::Halt);
  h.next(append, clearContext);
  h.next(clearContext, apply);
  h.next(apply, halt);
  h.next(h.core.home(), append);
  const auto cursor    = h.vm.spawnCursor(append, "bound-stream-export");
  const auto execution = h.vm.run(cursor, 100);
  ASSERT_TRUE(execution.success) << execution.errorMessage;
  h.vm.setCursorOpcode(cursor, std::nullopt);
  h.next(h.core.home(), clearContext);
  auto scroll = std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = temporary.path / "scroll"});
  xanadu::Store store(scroll);
  const std::vector<CellRef> program{clearContext, apply, halt};
  const auto exported =
      zigzag::vortex::exportProgram(h.core, h.vm, program, store);
  EXPECT_FALSE(exported.isZero());
  store.save((temporary.path / "bound-stream").string());
  xanadu::Store loaded(scroll);
  loaded.load((temporary.path / "bound-stream").string());
  ASSERT_TRUE(loaded.structureHead());
  const auto manifold = loaded.rebuildManifold(*loaded.structureHead());
  zigzag::ArenaManifold arena(&manifold, loaded);
  zigzag::vortex::VortexCore core(arena);
  zigzag::vortex::VortexVM vm(core);
  const auto entry =
      arena.linked(core.home(), core.dims().spin, DimVector::POS);
  ASSERT_TRUE(entry);
  ASSERT_EQ(vm.getOpcodeKind(*entry), OpcodeKind::RestoreBindings);
  const auto restoredCursor = vm.spawnCursor(*entry, "restored-stream-handle");
  const auto result         = vm.run(restoredCursor, 100);
  ASSERT_TRUE(result.success) << result.errorMessage;
  std::optional<CellRef> restoredSlot;
  for (const auto &cell : manifold.cells())
    if (arena.textOf(cell.birthOp) == "runtime handle stream")
      restoredSlot = cell.birthOp;
  ASSERT_TRUE(restoredSlot);
  const auto handles = vm.resultCells(*restoredSlot);
  ASSERT_EQ(handles.size(), 1u);
  EXPECT_TRUE(vm.closureValue(handles.front()));
}

} // namespace
