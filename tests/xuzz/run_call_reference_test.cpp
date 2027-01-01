/**
 * @file run_call_reference_test.cpp
 * @brief RunCall and RunResume take their head, fail target and args rank as
 * cells, never as numbers: a fixed target is the cell itself and a head chosen
 * at run time is the reference CellOfInt publishes. The opcode table describes
 * the operands, and export relocates a program that uses them
 * (design/projects/vortex-export-relocation.md, section 15). The head is the
 * fragment head itself: the VM follows no front end's symbol and binds every
 * parameter on the caller-bindable chain, whatever its name
 * (design/vortex-module-abi.md, OAF-5).
 */
#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

#include <gmock/gmock.h>

#include "../support/scratch_dir.hpp"
#include "../support/vortex_result_probe.hpp"
#include "common/ui/vortex_host.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vortex/program_export.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace {
using testing::HasSubstr;
using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::DimVector;
using namespace zigzag::vortex;

constexpr std::int64_t kAnswer = 42;
constexpr std::int64_t kFailed = 7;

struct TempDir {
  std::filesystem::path path =
      test_support::scratchRoot() /
      ("run_call_reference_" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  TempDir() { std::filesystem::create_directories(path); }
  ~TempDir() {
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
  }
};

/// How the caller names the callee.
enum class Naming : std::uint8_t {
  Head,   // the head cell itself
  Symbol, // a module symbol whose +d.values lands on the head: not a head
  Run,    // a Code value (a number) turned into a reference by CellOfInt
};

struct Graph {
  zigzag::ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
  std::vector<CellRef> opcodes;

  CellRef op(const OpcodeKind kind) {
    opcodes.push_back(vm.mintOpcode(kind));
    return opcodes.back();
  }
  CellRef num(const std::int64_t value) { return arena.makeScalarCell(value); }
  void next(const CellRef from, const CellRef to) {
    zigzag::expectWritten(
        arena.link(from, core.dims().spin, DimVector::POS, to));
  }
  void link(const CellRef from, const DimRef dim, const CellRef to) {
    zigzag::expectWritten(arena.link(from, dim, DimVector::POS, to));
  }
};

/// The same graph builders over a host's primary context, so a program can be
/// persisted by promoteAndAttachToStore.
struct HostGraph {
  zigzag::ArenaManifold &arena;
  VortexCore &core;
  VortexVM &vm;
  std::vector<CellRef> opcodes;

  explicit HostGraph(WorkerContext &ctx)
      : arena(ctx.arena), core(ctx.core), vm(ctx.vm) {}
  CellRef op(const OpcodeKind kind) {
    opcodes.push_back(vm.mintOpcode(kind));
    return opcodes.back();
  }
  CellRef num(const std::int64_t value) { return arena.makeScalarCell(value); }
  void next(const CellRef from, const CellRef to) {
    zigzag::expectWritten(
        arena.link(from, core.dims().spin, DimVector::POS, to));
  }
  void link(const CellRef from, const DimRef dim, const CellRef to) {
    zigzag::expectWritten(arena.link(from, dim, DimVector::POS, to));
  }
};

/// The pieces of one run: the caller's two ops and what they name.
struct Built {
  CellRef call{};
  CellRef resume{};
  CellRef out{};
  CellRef head{};
  CellRef failHalt{};
  CellRef callerHalt{};
  CellRef failAnswer{};
};

/// head +d.entry -> Return, +d.values -> a descriptor that records produced
/// and result; caller RunCall; RunResume -> out; Halt(out). The fail target is
/// a Halt that answers kFailed.
struct Faults {
  bool produced{true};
  /// Bind a cell holding a number where this opcode's fail target goes.
  std::optional<OpcodeKind> numberFailFor;
  /// Bind a cell holding the head's number, not a reference, as the head.
  bool numberHead{false};
  /// The descriptor's caller-bindable chain, by +d.name label.
  std::vector<std::string> params;
  /// How many values the caller stages on the args rank.
  std::size_t args{0};
  // The callee halts at its entry instead of returning, so a test sees the
  // cursor as the callee does.
  bool haltInCallee{false};
};

template <class G>
Built build(G &g, const Naming naming, const Faults faults = {}) {
  const bool produced = faults.produced;
  Built built;
  const auto entryDim = g.core.findOrMintDimension("d.entry");
  const auto &dims    = g.core.dims();

  const auto ret =
      g.op(faults.haltInCallee ? OpcodeKind::Halt : OpcodeKind::Return);
  built.head = g.arena.makeCell();
  g.link(built.head, entryDim, ret);
  const auto descriptor = g.arena.makeCell();
  g.link(built.head, dims.values, descriptor);
  const auto producedCell  = g.arena.makeScalarCell(produced);
  const auto resultCell    = g.num(kAnswer);
  const auto fragmentField = [&](const DimRef fieldDim, const CellRef value) {
    const auto record = g.arena.makeCell();
    g.link(record, dims.values, value);
    g.link(descriptor, fieldDim, record);
  };
  fragmentField(dims.fragmentProduced, producedCell);
  fragmentField(dims.fragmentResult, resultCell);
  CellRef paramTail = descriptor;
  for (const auto &name : faults.params) {
    const auto param = g.arena.makeCell();
    g.link(param, dims.name, g.arena.makeCell(name));
    g.link(paramTail, paramTail == descriptor ? dims.grab : dims.step, param);
    paramTail = param;
  }

  built.failAnswer = g.num(kFailed);
  built.failHalt   = g.op(OpcodeKind::Halt);
  test_support::attachResultProbe(g.core, g.vm, built.failHalt,
                                  {built.failAnswer});

  built.callerHalt = g.op(OpcodeKind::Halt);
  built.out        = g.arena.makeCell();
  test_support::attachResultProbe(g.core, g.vm, built.callerHalt, {built.out});

  built.resume = g.op(OpcodeKind::RunResume);
  built.call   = g.op(OpcodeKind::RunCall);
  g.next(built.call, built.resume);
  g.next(built.resume, built.callerHalt);

  CellRef headOperand = built.head;
  CellRef first       = built.call;
  if (naming == Naming::Symbol) {
    headOperand = g.arena.makeCell("module:symbol");
    g.link(headOperand, dims.values, built.head);
  } else if (naming == Naming::Run) {
    const auto toHead = g.op(OpcodeKind::CellOfInt);
    headOperand       = g.arena.makeCell();
    g.core.bindInput(toHead, g.num(static_cast<std::int64_t>(built.head)));
    g.core.bindOutput(toHead, headOperand);
    g.next(toHead, built.call);
    first = toHead;
  }
  const auto argsRank = g.arena.makeCell();
  CellRef argTail     = argsRank;
  for (std::size_t i = 0; i < faults.args; ++i) {
    const auto value = g.num(static_cast<std::int64_t>(i));
    g.link(argTail, argTail == argsRank ? dims.grab : dims.step, value);
    argTail = value;
  }
  const auto failFor = [&](const OpcodeKind kind) {
    return faults.numberFailFor == kind
               ? g.num(static_cast<std::int64_t>(built.failHalt))
               : built.failHalt;
  };
  if (faults.numberHead)
    headOperand = g.num(static_cast<std::int64_t>(built.head));
  g.core.bindInput(built.call, headOperand);
  g.core.bindInput(built.call, entryDim);
  g.core.bindInput(built.call, failFor(OpcodeKind::RunCall));
  g.core.bindInput(built.call, argsRank);
  g.core.bindInput(built.resume, headOperand);
  g.core.bindInput(built.resume, failFor(OpcodeKind::RunResume));
  g.core.bindOutput(built.resume, built.out);
  g.next(g.core.home(), first);
  return built;
}

ExecutionResult run(Graph &g, CellRef *cursorOut = nullptr) {
  const auto start =
      g.arena.linked(g.core.home(), g.core.dims().spin, DimVector::POS);
  EXPECT_TRUE(start);
  const auto cursor = g.vm.spawnCursor(*start, "run-call");
  if (cursorOut) *cursorOut = cursor;
  return g.vm.run(cursor, 1000);
}

std::optional<std::int64_t> answer(const Graph &g, const CellRef halt) {
  const auto probe = test_support::resultProbeAfter(g.core, g.vm, halt);
  if (!probe) return std::nullopt;
  const auto inputs = g.core.inputsOf(*probe);
  if (inputs.size() != 1) return std::nullopt;
  const auto cell = g.vm.resultCell(inputs.front());
  return cell ? g.arena.asInt64(*cell) : std::nullopt;
}

// -- The table ---------------------------------------------------------------

TEST(RunCallReferenceTest, TheTableDescribesTheOperandsOfTheRunPair) {
  const auto &call = opcodeInfo(OpcodeKind::RunCall);
  ASSERT_TRUE(call.controlTarget);
  EXPECT_EQ(call.controlTarget->operand, 2);
  EXPECT_TRUE(call.controlTarget->transfers);
  EXPECT_FALSE(call.controlTarget->viaReference);
  EXPECT_EQ(call.headOperand, std::optional<std::uint8_t>{0});
  EXPECT_EQ(call.dimensionOperands.size(), 1U);
  EXPECT_EQ(call.dimensionOperands.front(), 1);
  EXPECT_FALSE(call.exportRefusal);

  const auto &resume = opcodeInfo(OpcodeKind::RunResume);
  ASSERT_TRUE(resume.controlTarget);
  EXPECT_EQ(resume.controlTarget->operand, 1);
  EXPECT_EQ(resume.headOperand, std::optional<std::uint8_t>{0});
  EXPECT_TRUE(resume.dimensionOperands.empty());
  EXPECT_FALSE(resume.exportRefusal);

  for (const auto kind : {OpcodeKind::RunCall, OpcodeKind::RunResume}) {
    const auto &row = opcodeInfo(kind);
    EXPECT_LT(row.controlTarget->operand, row.in.fixed) << row.identifier;
    EXPECT_LT(*row.headOperand, row.in.fixed) << row.identifier;
  }
}

TEST(RunCallReferenceTest, OnlyTheRunPairNamesAHead) {
  for (std::size_t ordinal = 0; ordinal < opcodeCount; ++ordinal) {
    const auto kind = static_cast<OpcodeKind>(ordinal);
    EXPECT_EQ(opcodeInfo(kind).headOperand.has_value(),
              kind == OpcodeKind::RunCall || kind == OpcodeKind::RunResume)
        << opcodeInfo(kind).identifier;
  }
}

// -- The VM ------------------------------------------------------------------

TEST(RunCallReferenceTest, AHeadNamedByItsCellRuns) {
  Graph g;
  const auto built = build(g, Naming::Head);
  ASSERT_TRUE(run(g).success);
  EXPECT_EQ(answer(g, built.callerHalt), std::optional<std::int64_t>{kAnswer});
}

TEST(RunCallReferenceTest, AModuleSymbolIsNotAHead) {
  // The symbol's +d.values does land on a head, but resolving a symbol is the
  // front end's job: the VM takes the operand as the head it names, and a cell
  // with no +d.entry chain is the not-a-head refusal.
  Graph g;
  const auto built = build(g, Naming::Symbol);
  ASSERT_TRUE(run(g).success);
  EXPECT_EQ(answer(g, built.failHalt), std::optional<std::int64_t>{kFailed});
}

TEST(RunCallReferenceTest, EveryParameterOnTheChainIsTheCallers) {
  // A parameter named `$owner` is bound like any other: with no value staged
  // for it the arity check refuses, which it did not while the VM skipped
  // that name for VAgent.
  {
    Graph g;
    const auto built = build(g, Naming::Head, {.params = {"$owner"}});
    ASSERT_TRUE(run(g).success);
    EXPECT_EQ(answer(g, built.failHalt), std::optional<std::int64_t>{kFailed});
  }
  const auto boundNames = [](const Graph &g, const CellRef cursor) {
    std::vector<std::string> names;
    for (const auto var :
         zigzag::rankAfter(g.arena, cursor, g.core.dims().vars))
      names.push_back(std::string{g.arena.textOf(var)});
    return names;
  };
  {
    // Inside the callee both values ride the +d.vars channel under their
    // labels.
    Graph g;
    build(g, Naming::Head,
          {.params = {"n", "$owner"}, .args = 2, .haltInCallee = true});
    CellRef cursor{};
    ASSERT_TRUE(run(g, &cursor).success);
    EXPECT_THAT(boundNames(g, cursor), testing::IsSupersetOf({"n", "$owner"}));
  }
  // The callee's Return restores the caller's scope, so the run answers and
  // its bindings are gone again.
  Graph g;
  const auto built =
      build(g, Naming::Head, {.params = {"n", "$owner"}, .args = 2});
  CellRef cursor{};
  ASSERT_TRUE(run(g, &cursor).success);
  EXPECT_EQ(answer(g, built.callerHalt), std::optional<std::int64_t>{kAnswer});
  EXPECT_THAT(boundNames(g, cursor), testing::IsEmpty());
}

TEST(RunCallReferenceTest, ARunTimeHeadIsAReferenceFromCellOfInt) {
  Graph g;
  const auto built = build(g, Naming::Run);
  ASSERT_TRUE(run(g).success);
  EXPECT_EQ(answer(g, built.callerHalt), std::optional<std::int64_t>{kAnswer});
}

TEST(RunCallReferenceTest, ANumberIsNotAHead) {
  // The operand is a cell holding the head's number, which nothing turned into
  // a reference: it is that cell that is looked up, and it is no head.
  Graph g;
  const auto built = build(g, Naming::Head, {.numberHead = true});
  ASSERT_TRUE(run(g).success);
  EXPECT_EQ(answer(g, built.failHalt), std::optional<std::int64_t>{kFailed});
}

TEST(RunCallReferenceTest, AnUnproducedRunLandsOnTheFailTarget) {
  Graph g;
  const auto built = build(g, Naming::Head, {.produced = false});
  ASSERT_TRUE(run(g).success);
  EXPECT_EQ(answer(g, built.failHalt), std::optional<std::int64_t>{kFailed});
}

TEST(RunCallReferenceTest, ANumberIsNeverAFailTarget) {
  for (const auto kind : {OpcodeKind::RunCall, OpcodeKind::RunResume}) {
    Graph g;
    (void)build(g, Naming::Head, {.numberFailFor = kind});
    const auto result = run(g);
    EXPECT_FALSE(result.success) << opcodeInfo(kind).identifier;
    EXPECT_THAT(result.errorMessage,
                HasSubstr(std::string{opcodeInfo(kind).identifier}));
    EXPECT_THAT(result.errorMessage, HasSubstr("not an instruction"));
  }
}

TEST(RunCallReferenceTest, TheVmNoLongerReadsAnIntegerForTheseOperands) {
  const auto source = std::filesystem::path{__FILE__}
                          .parent_path()
                          .parent_path()
                          .parent_path() /
                      "apps/common/xanadu/vortex/vortex_vm.cpp";
  std::ifstream in{source};
  ASSERT_TRUE(in) << source;
  const std::string text{std::istreambuf_iterator<char>{in}, {}};
  // The pair's bodies: RunCall's, then RunResume's, up to the next case.
  const auto begin  = text.find("case OpcodeKind::RunCall: {");
  const auto resume = text.find("case OpcodeKind::RunResume: {", begin);
  ASSERT_NE(begin, std::string::npos);
  ASSERT_NE(resume, std::string::npos);
  const auto end = text.find("\n  case OpcodeKind::", resume);
  ASSERT_NE(end, std::string::npos);
  const auto body = text.substr(begin, end - begin);
  // The one number the pair reads is the dimension, named by the table.
  EXPECT_EQ(body.find("static_cast<CellRef>(toInt("), std::string::npos);
  EXPECT_EQ(body.find("toInt(inputs[0])"), std::string::npos);
  EXPECT_EQ(body.find("toInt(inputs[2])"), std::string::npos);
  EXPECT_EQ(body.find("toInt(inputs[3])"), std::string::npos);
  EXPECT_EQ(body.find("toInt(inputs[1])"), std::string::npos);
}

TEST(RunCallReferenceTest, TheVmReadsNoFrontEndNamesForThePair) {
  const auto source = std::filesystem::path{__FILE__}
                          .parent_path()
                          .parent_path()
                          .parent_path() /
                      "apps/common/xanadu/vortex/vortex_vm.cpp";
  std::ifstream in{source};
  ASSERT_TRUE(in) << source;
  const std::string text{std::istreambuf_iterator<char>{in}, {}};
  // The pair's bodies: RunCall's, then RunResume's, up to the next case.
  const auto begin  = text.find("case OpcodeKind::RunCall: {");
  const auto resume = text.find("case OpcodeKind::RunResume: {", begin);
  ASSERT_NE(begin, std::string::npos);
  ASSERT_NE(resume, std::string::npos);
  const auto end = text.find("\n  case OpcodeKind::", resume);
  ASSERT_NE(end, std::string::npos);
  const auto body = text.substr(begin, end - begin);
  // No parameter name is special, and no label text is compared.
  EXPECT_EQ(body.find("\"$owner\""), std::string::npos);
  EXPECT_EQ(body.find("textOf(*label) =="), std::string::npos);
}

// -- Export ------------------------------------------------------------------

std::string exportRefusal(Graph &g) {
  auto scroll = std::make_shared<xanadu::UserPermascroll>();
  xanadu::Store store(scroll);
  const auto before = store.latest();
  std::string message;
  try {
    (void)exportProgram(g.core, g.vm, g.opcodes, store);
  } catch (const std::runtime_error &error) {
    message = error.what();
  }
  EXPECT_EQ(store.latest(), before) << "a refusal writes nothing";
  return message;
}

/// Export @p g, reload it into a fresh VM, run it, and answer from the Halt
/// that follows the RunResume.
std::optional<std::int64_t> runReloaded(Graph &g, const bool fromFailure) {
  TempDir temporary;
  auto scroll = std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = temporary.path / "scroll"});
  {
    xanadu::Store store(scroll);
    (void)exportProgram(g.core, g.vm, g.opcodes, store);
    store.save((temporary.path / "program").string());
  }
  xanadu::Store reloaded(scroll);
  reloaded.load((temporary.path / "program").string());
  if (!reloaded.structureHead()) return std::nullopt;
  const auto manifold = reloaded.rebuildManifold(*reloaded.structureHead());
  zigzag::ArenaManifold arena(&manifold, reloaded);
  VortexCore core(arena);
  VortexVM vm(core);
  auto entry = arena.linked(core.home(), core.dims().spin, DimVector::POS);
  if (!entry) return std::nullopt;
  if (vm.getOpcodeKind(*entry) == OpcodeKind::CellOfInt)
    entry = arena.linked(*entry, core.dims().spin, DimVector::POS);
  if (!entry || vm.getOpcodeKind(*entry) != OpcodeKind::RunCall)
    return std::nullopt;
  const auto cursor = vm.spawnCursor(*entry, "reloaded-run-call");
  if (!vm.run(cursor, 1000).success) return std::nullopt;
  const auto landed = vm.getCursorOpcode(cursor);
  if (!landed || vm.getOpcodeKind(*landed) != OpcodeKind::Halt)
    return std::nullopt;
  const auto probe = test_support::resultProbeAfter(core, vm, *landed);
  if (!probe) return std::nullopt;
  const auto inputs = core.inputsOf(*probe);
  if (inputs.size() != 1) return std::nullopt;
  const auto cell = vm.resultCell(inputs.front());
  (void)fromFailure;
  return cell ? arena.asInt64(*cell) : std::nullopt;
}

TEST(RunCallReferenceTest, AProgramWithAHeadFixedAtMintExportsReloadsAndRuns) {
  Graph g;
  (void)build(g, Naming::Head);
  EXPECT_EQ(runReloaded(g, false), std::optional<std::int64_t>{kAnswer});
}

TEST(RunCallReferenceTest, ASymbolHeadRefusesExportByName) {
  // Export follows the callee as the VM would; a symbol is no head to it
  // either.
  Graph g;
  (void)build(g, Naming::Symbol);
  EXPECT_THAT(exportRefusal(g), HasSubstr("cannot export RunCall"));
}

TEST(RunCallReferenceTest, ATakenFailTargetRelocatesWithTheProgram) {
  Graph g;
  (void)build(g, Naming::Head, {.produced = false});
  EXPECT_EQ(runReloaded(g, true), std::optional<std::int64_t>{kFailed});
}

TEST(RunCallReferenceTest, AHeadChosenAtRunTimeRefusesExportByName) {
  Graph g;
  (void)build(g, Naming::Run);
  const auto message = exportRefusal(g);
  EXPECT_THAT(message, HasSubstr("cannot export RunCall"));
  EXPECT_THAT(message, HasSubstr("chosen at run time"));
}

TEST(RunCallReferenceTest, ANumberFailTargetRefusesExportByName) {
  for (const auto kind : {OpcodeKind::RunCall, OpcodeKind::RunResume}) {
    Graph g;
    (void)build(g, Naming::Head, {.numberFailFor = kind});
    const auto message = exportRefusal(g);
    EXPECT_THAT(message, HasSubstr("cannot export " +
                                   std::string{opcodeInfo(kind).identifier}));
    EXPECT_THAT(message, HasSubstr("not an opcode cell"));
  }
}

// -- Promotion: the second persistence road --------------------------------

/// The program persisted by promoteAndAttachToStore, saved, loaded into a fresh
/// store and run from the entry the promotion returned; the answer is read off
/// the Halt it ends on.
std::optional<std::int64_t> runPromoted(const Naming naming,
                                        const Faults faults,
                                        std::string *refusal = nullptr) {
  TempDir temporary;
  auto scroll = std::make_shared<xanadu::UserPermascroll>(
      xanadu::UserPermascroll::Config{.storageDir = temporary.path / "scroll"});
  CellRef entry{};
  {
    xanadu::Store store(scroll);
    auto version      = store.sliceGenesis({});
    version           = store.makeCell(version, "attach here");
    const auto target = *store.cellRefOf(version);
    auto manifold     = store.rebuildManifold(version);
    VortexHost host(&manifold);
    HostGraph g(host.primaryContext());
    const auto built    = build(g, naming, faults);
    const auto promoted = host.promoteAndAttachToStore(
        built.call, target, "d.spin", DimVector::POS, store, version);
    if (!promoted) {
      if (refusal) *refusal = "refused";
      return std::nullopt;
    }
    entry = promoted->cells.front();
    store.save((temporary.path / "slice").string());
  }
  xanadu::Store reloaded(scroll);
  reloaded.load((temporary.path / "slice").string());
  const auto manifold =
      reloaded.rebuildManifold(reloaded.primaryCurrentVersion());
  VortexHost host(&manifold);
  auto &ctx         = host.primaryContext();
  const auto cursor = ctx.vm.spawnCursor(entry, "reloaded-run-call");
  if (!ctx.vm.run(cursor, 1000).success) return std::nullopt;
  const auto landed = ctx.vm.getCursorOpcode(cursor);
  if (!landed || ctx.vm.getOpcodeKind(*landed) != OpcodeKind::Halt)
    return std::nullopt;
  const auto probe = test_support::resultProbeAfter(ctx.core, ctx.vm, *landed);
  if (!probe) return std::nullopt;
  const auto inputs = ctx.core.inputsOf(*probe);
  if (inputs.size() != 1) return std::nullopt;
  const auto cell = ctx.vm.resultCell(inputs.front());
  return cell ? ctx.arena.asInt64(*cell) : std::nullopt;
}

TEST(RunCallReferenceTest, APromotedRunPairSavesLoadsAndRuns) {
  EXPECT_EQ(runPromoted(Naming::Head, {}),
            std::optional<std::int64_t>{kAnswer});
}

TEST(RunCallReferenceTest, APromotedSymbolHeadRefuses) {
  std::string refusal;
  EXPECT_FALSE(runPromoted(Naming::Symbol, {}, &refusal));
  EXPECT_EQ(refusal, "refused");
}

TEST(RunCallReferenceTest, APromotedFailTargetRelocatesWithTheProgram) {
  EXPECT_EQ(runPromoted(Naming::Head, {.produced = false}),
            std::optional<std::int64_t>{kFailed});
}

TEST(RunCallReferenceTest, APromotedRunTimeHeadRefusesByName) {
  std::string refusal;
  EXPECT_FALSE(runPromoted(Naming::Run, {}, &refusal));
  EXPECT_EQ(refusal, "refused");
}

} // namespace
