#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "../support/fragment_descriptor.hpp"
#include "common/xanadu/foreign_op_handle.hpp"
#include "common/xanadu/relocation_marks.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/vagent/bootstrap.hpp"
#include "common/xanadu/vagent/compiler.hpp"
#include "common/xanadu/vagent/genesis.hpp"
#include "common/xanadu/vagent/host_compile.hpp"
#include "common/xanadu/vagent/inlang_checker.hpp"
#include "common/xanadu/vagent/inlang_emitter.hpp"
#include "common/xanadu/vagent/inlang_parser.hpp"
#include "common/xanadu/vagent/lineage.hpp"
#include "common/xanadu/vagent/meta.hpp"
#include "common/xanadu/vagent/p16.hpp"
#include "common/xanadu/vagent/parser.hpp"
#include "common/xanadu/vagent/r1_ast.hpp"
#include "common/xanadu/vagent/records.hpp"
#include "common/xanadu/vortex/worker_context.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/manifold.hpp"

namespace {

using namespace xanadu::vagent;
using zigzag::CellRef;
using zigzag::noCell;
using zigzag::Posward;

struct EmitterHarness {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  CellRef programRoot{noCell};
  CellRef agentCell{noCell};
  std::optional<MetaRuntime> meta;

  EmitterHarness() {
    programRoot = arena.makeCell();
    agentCell   = arena.makeCell();
    auto binds  = mintMetaBindSet(arena, core, programRoot, agentCell);
    EXPECT_TRUE(binds.has_value());
    if (binds) {
      meta.emplace(core, vm, *binds);
    }
  }

  MetaRuntime &rt() { return *meta; }
};

TEST(VAgentEmitterTest, EmitsArithmeticFragmentAndRuns) {
  EmitterHarness h;
  auto &arena      = h.arena;
  const auto &dims = h.core.dims();

  // Expression: (a + b) * 2
  auto parsedExpr = Parser("(a + b) * 2").parseExpression();
  ASSERT_TRUE(parsedExpr.has_value());
  auto r1Root = marshalAstToR1(arena, h.core, **parsedExpr);
  ASSERT_TRUE(r1Root.has_value());

  // Parameters: a: Int, b: Int
  const auto pA = arena.makeCell("a");
  zigzag::expectWritten(
      arena.link(pA, dims.values, Posward, arena.makeCell("Int")));
  const auto pB = arena.makeCell("b");
  zigzag::expectWritten(
      arena.link(pB, dims.values, Posward, arena.makeCell("Int")));
  zigzag::expectWritten(arena.link(pA, dims.step, Posward, pB));

  auto emitRes = runInlangEmitter(arena, h.core, h.vm, h.rt(), "calc:add_mul",
                                  *r1Root, pA);
  ASSERT_TRUE(emitRes.ok) << emitRes.error;
  EXPECT_TRUE(emitRes.head.has_value());

  std::ignore = h.rt().drainPendingRegisters();

  // Run fragment: a = 10, b = 5 -> (10 + 5) * 2 = 30
  auto outcome =
      h.rt().runFragment(*emitRes.head, {std::int64_t{10}, std::int64_t{5}});
  EXPECT_TRUE(outcome.produced);
  ASSERT_TRUE(outcome.result.has_value());
  EXPECT_EQ(std::get<std::int64_t>(*outcome.result), 30);
}

TEST(VAgentEmitterTest, EmitsComparisonLogicFragmentAndRuns) {
  EmitterHarness h;
  auto &arena      = h.arena;
  const auto &dims = h.core.dims();

  // Expression: a > b
  auto parsedExpr = Parser("a > b").parseExpression();
  ASSERT_TRUE(parsedExpr.has_value());
  auto r1Root = marshalAstToR1(arena, h.core, **parsedExpr);
  ASSERT_TRUE(r1Root.has_value());

  const auto pA = arena.makeCell("a");
  zigzag::expectWritten(
      arena.link(pA, dims.values, Posward, arena.makeCell("Int")));
  const auto pB = arena.makeCell("b");
  zigzag::expectWritten(
      arena.link(pB, dims.values, Posward, arena.makeCell("Int")));
  zigzag::expectWritten(arena.link(pA, dims.step, Posward, pB));

  auto emitRes =
      runInlangEmitter(arena, h.core, h.vm, h.rt(), "cmp:gt", *r1Root, pA);
  ASSERT_TRUE(emitRes.ok) << emitRes.error;

  std::ignore = h.rt().drainPendingRegisters();

  // Run fragment: a = 20, b = 10 -> the right operand (a goal check)
  auto outcome =
      h.rt().runFragment(*emitRes.head, {std::int64_t{20}, std::int64_t{10}});
  EXPECT_TRUE(outcome.produced);
  ASSERT_TRUE(outcome.result.has_value());
  EXPECT_EQ(std::get<std::int64_t>(*outcome.result), 10);

  // a = 5, b = 10: the comparison fails rather than producing false.
  auto failed =
      h.rt().runFragment(*emitRes.head, {std::int64_t{5}, std::int64_t{10}});
  EXPECT_FALSE(failed.produced);
}

TEST(VAgentEmitterTest, EmitsUnaryNegationAndRuns) {
  EmitterHarness h;
  auto &arena      = h.arena;
  const auto &dims = h.core.dims();

  // Expression: -x
  auto parsedExpr = Parser("-x").parseExpression();
  ASSERT_TRUE(parsedExpr.has_value());
  auto r1Root = marshalAstToR1(arena, h.core, **parsedExpr);
  ASSERT_TRUE(r1Root.has_value());

  const auto pX = arena.makeCell("x");
  zigzag::expectWritten(
      arena.link(pX, dims.values, Posward, arena.makeCell("Int")));

  auto emitRes =
      runInlangEmitter(arena, h.core, h.vm, h.rt(), "math:neg", *r1Root, pX);
  ASSERT_TRUE(emitRes.ok) << emitRes.error;

  std::ignore = h.rt().drainPendingRegisters();

  // Run fragment: x = 42 -> -42
  auto outcome = h.rt().runFragment(*emitRes.head, {std::int64_t{42}});
  EXPECT_TRUE(outcome.produced);
  ASSERT_TRUE(outcome.result.has_value());
  EXPECT_EQ(std::get<std::int64_t>(*outcome.result), -42);
}

// ---------------------------------------------------------------------------
// Stage 5 Self-Application Equivalence Gate & P16 Round-Trip Helpers
// ---------------------------------------------------------------------------

using xanadu::MicroversionId;
using xanadu::Store;
using zigzag::ArenaManifold;
using zigzag::DimRef;
using zigzag::vortex::CellValue;
using zigzag::vortex::OpcodeKind;
using zigzag::vortex::VortexCore;
using zigzag::vortex::VortexVM;
using zigzag::vortex::WorkerContext;

std::vector<std::string_view> emitterFiledNames() {
  std::vector<std::string_view> out;
  for (const auto name : kGenesisDimensionNames) out.push_back(name);
  for (const auto name : kMetaDimensionNames) out.push_back(name);
  for (const auto name : kAgentDimensionNames) out.push_back(name);
  for (const auto name : kFragmentRecordDimensionNames) out.push_back(name);
  static constexpr std::string_view kExtraDims[] = {
      "d.owner", "d.verb",   "d.varslot",   "d.stateagent",
      "d.dirs",  "d.agents", "d.ast.kinds", "d.scan",
  };
  for (const auto name : kExtraDims) out.push_back(name);
  return out;
}

struct StoreAuthor {
  Store &store;

  CellRef cell(std::string_view text, MicroversionId &at) {
    at             = store.makeCell(at, text);
    const auto ref = store.cellRefOf(at);
    EXPECT_TRUE(ref.has_value());
    return ref.value_or(noCell);
  }

  CellRef scalar(std::int64_t value, MicroversionId &at) {
    at             = store.makeScalarCell(at, value);
    const auto ref = store.cellRefOf(at);
    EXPECT_TRUE(ref.has_value());
    return ref.value_or(noCell);
  }

  CellRef opHandle(std::uint32_t target, MicroversionId &at) {
    at             = store.makeOpHandle(at, target, "");
    const auto ref = store.cellRefOf(at);
    EXPECT_TRUE(ref.has_value());
    return ref.value_or(noCell);
  }

  void link(CellRef from, DimRef dim, CellRef to, MicroversionId &at) {
    at = store.setLink(at, from, dim, Posward, to);
  }
};

struct P16ProgramImage {
  Store store;
  MicroversionId at;
  std::map<std::string, DimRef> dim;
  CellRef programRoot{noCell};
  CellRef sysModule{noCell};
  CellRef libModule{noCell};
  CellRef hostSym{noCell};
  CellRef opA{noCell};
  CellRef opB{noCell};
  CellRef imageRecord{noCell};
  std::uint32_t imageExtent{0};

  DimRef dimAt(std::string_view name) const {
    return dim.at(std::string{name});
  }
};

void buildP16ProgramImage(P16ProgramImage &f) {
  StoreAuthor a{f.store};
  f.at        = a.store.sliceGenesis({});
  auto filing = fileDimensionNames(a.store, f.at, emitterFiledNames());
  ASSERT_TRUE(filing.has_value()) << (filing ? "" : filing.error());
  for (const auto name : emitterFiledNames()) {
    f.dim[std::string{name}] =
        filing->fold.dimensionNamed(name, a.store).value_or(noCell);
  }
  f.at = filing->head;

  f.programRoot = a.cell("program-root", f.at);
  f.sysModule   = a.cell("sys", f.at);
  f.libModule   = a.cell("lib", f.at);
  a.link(f.programRoot, f.dimAt("d.stdlib"), f.sysModule, f.at);
  a.link(f.sysModule, f.dimAt("d.stdlib"), f.libModule, f.at);
  f.hostSym = a.cell("boot", f.at);
  a.link(f.sysModule, f.dimAt("d.vars"), f.hostSym, f.at);

  f.opA = a.scalar(static_cast<std::int64_t>(OpcodeKind::Nop), f.at);
  f.opB = a.scalar(static_cast<std::int64_t>(OpcodeKind::Return), f.at);

  f.imageRecord      = a.cell("image-record", f.at);
  const auto opsRec  = a.cell("ops", f.at);
  const auto opsHead = a.cell("", f.at);
  a.link(opsRec, f.dimAt("d.values"), opsHead, f.at);
  a.link(f.imageRecord, f.dimAt("d.image-ops"), opsRec, f.at);
  CellRef tail = opsHead;
  for (const auto op : {f.opA, f.opB}) {
    const auto m = a.opHandle(op, f.at);
    a.link(tail, f.dimAt("d.step"), m, f.at);
    tail = m;
  }
  f.imageExtent = static_cast<std::uint32_t>(a.store.segmentedOps().size());
}

struct P16Session {
  std::unique_ptr<zigzag::Manifold> fold;
  std::unique_ptr<WorkerContext> ctx;
  CellRef agentCell{noCell};
  MetaBindSet binds;
  std::optional<MetaRuntime> meta;

  ArenaManifold &arena() { return ctx->arena; }
  VortexCore &core() { return ctx->core; }
  VortexVM &vm() { return ctx->vm; }
  MetaRuntime &rt() { return *meta; }
};

P16Session makeP16Session(P16ProgramImage &f) {
  P16Session s;
  s.fold = std::make_unique<zigzag::Manifold>(
      f.store.rebuildManifold(f.store.latest()));
  s.ctx       = std::make_unique<WorkerContext>(s.fold.get(), &f.store);
  std::ignore = s.ctx->core.noneCell();
  std::ignore = s.ctx->core.emptyListCell();
  s.agentCell = s.ctx->arena.makeCell("agent");
  writeLineageShape(s.ctx->arena, s.ctx->core, s.agentCell);
  auto binds =
      mintMetaBindSet(s.ctx->arena, s.ctx->core, f.programRoot, s.agentCell);
  EXPECT_TRUE(binds.has_value()) << (binds ? "" : binds.error());
  binds->ownModule = f.sysModule;
  binds->lineage   = MetaLineage{
        .programRef  = f.programRoot,
        .imageExtent = f.imageExtent,
  };
  s.binds = *binds;
  s.meta.emplace(s.ctx->core, s.ctx->vm, s.binds);
  return s;
}

CellRef buildParamChain(
    ArenaManifold &arena, const VortexCore &core,
    std::span<const std::pair<std::string_view, std::string_view>> params) {
  if (params.empty()) return noCell;
  const auto &dims = core.dims();
  CellRef head     = noCell;
  CellRef tail     = noCell;
  for (const auto &[pName, pType] : params) {
    const auto p = arena.makeCell(pName);
    zigzag::expectWritten(
        arena.link(p, dims.values, Posward, arena.makeCell(pType)));
    if (head == noCell) {
      head = p;
    } else {
      zigzag::expectWritten(arena.link(tail, dims.step, Posward, p));
    }
    tail = p;
  }
  return head;
}

struct FragmentGraphSnapshot {
  std::size_t paramCount{0};
  std::vector<std::pair<std::string, std::string>> params;
  std::string resultType;
  bool pure{false};
  bool closed{false};
  std::vector<OpcodeKind> spineOpKinds;
  std::vector<OpcodeKind> recipeOpKinds;
};

FragmentGraphSnapshot snapshotFragmentGraph(ArenaManifold &arena,
                                            VortexCore &core, VortexVM &vm,
                                            const MetaRuntime &meta,
                                            CellRef head) {
  FragmentGraphSnapshot snap;
  const auto &dims = core.dims();
  const auto binds = meta.binds();

  if (const auto desc = arena.linked(head, dims.values, Posward)) {
    for (auto p                     = arena.linked(*desc, dims.grab, Posward);
         p && arena.contains(*p); p = arena.linked(*p, dims.step, Posward)) {
      snap.paramCount++;
      std::string pName;
      if (const auto nCell = arena.linked(*p, dims.name, Posward)) {
        pName = arena.textOf(*nCell);
      } else {
        pName = arena.textOf(*p);
      }
      std::string pType;
      if (const auto tCell = arena.linked(*p, dims.values, Posward)) {
        pType = arena.textOf(*tCell);
      }
      snap.params.emplace_back(std::move(pName), std::move(pType));
    }

    const auto readDescRec =
        [&](std::string_view key) -> std::optional<CellRef> {
      return xanadu::vagent::test::descriptorRecord(core, *desc, key);
    };

    if (const auto rRec = readDescRec("result")) {
      if (const auto tCell = arena.linked(*rRec, dims.name, Posward)) {
        snap.resultType = arena.textOf(*tCell);
      }
    }
    if (const auto pRec = readDescRec("pure")) {
      if (const auto pVal = arena.linked(*pRec, dims.values, Posward)) {
        snap.pure = arena.asInt64(*pVal).value_or(0) != 0 ||
                    arena.asBool(*pVal).value_or(false);
      }
    }
    if (const auto cRec = readDescRec("closed")) {
      if (const auto cVal = arena.linked(*cRec, dims.values, Posward)) {
        snap.closed = arena.asInt64(*cVal).value_or(0) != 0 ||
                      arena.asBool(*cVal).value_or(false);
      }
    }
  }

  // Spine op-kind walk from +d.entry along +d.spin
  std::set<CellRef> visitedSpine;
  for (auto op = arena.linked(head, binds.dims.entry, Posward);
       op && arena.contains(*op) && visitedSpine.insert(*op).second;
       op = arena.linked(*op, dims.spin, Posward)) {
    if (const auto kind = vm.getOpcodeKind(*op)) {
      snap.spineOpKinds.push_back(*kind);
    }
  }

  // Recipe op kinds
  std::set<CellRef> seenOps;
  for (const auto m : stepChain(arena, head, binds.dims.recipe, dims.step)) {
    if (const auto pos = arena.asInt64(m)) {
      if (*pos > 0) {
        const auto cell = static_cast<CellRef>(*pos);
        if (arena.contains(cell) && seenOps.insert(cell).second) {
          if (const auto kind = vm.getOpcodeKind(cell)) {
            snap.recipeOpKinds.push_back(*kind);
          }
        }
      }
    }
  }
  return snap;
}

std::vector<CellRef> markedOnHead(ArenaManifold &arena,
                                  const MetaBindSet &binds, VortexCore &core,
                                  CellRef head) {
  std::vector<CellRef> out;
  for (auto rec = arena.linked(head, binds.dims.refs, Posward);
       rec && arena.contains(*rec);
       rec = arena.linked(*rec, core.dims().step, Posward)) {
    const auto marked = arena.linked(*rec, binds.dims.ref, Posward);
    if (!marked || arena.linked(*rec, core.dims().name, Posward)) continue;
    out.push_back(*marked);
  }
  return out;
}

TEST(VAgentEmitterTest, BootWriterAndLinkerSelfApplicationEquivalence) {
  P16ProgramImage img;
  buildP16ProgramImage(img);
  auto s0 = makeP16Session(img);

  // Stage 4 C++-minted bootstrap pair in an isolated reference harness so its
  // runtime parameter slots do not attach ephemeral scratch cells to img.store
  EmitterHarness bootH;
  auto boot = ensureBootstrapPair(bootH.core, bootH.vm, bootH.programRoot);
  ASSERT_TRUE(boot.has_value()) << boot.error();

  // 1. Emit self:boot_writer via in-language checker + emitter
  static constexpr std::pair<std::string_view, std::string_view>
      kWriterParams[] = {
          {"target", "Cell"},
          {"source", "Cell"},
      };
  const CellRef writerParamChain =
      buildParamChain(s0.arena(), s0.core(), kWriterParams);
  auto writerR1 = parseSourceToR1(s0.arena(), s0.core(),
                                  "run(boot_writer(), [target, source])");
  ASSERT_TRUE(writerR1.has_value()) << writerR1.error();

  auto checkW = runInlangChecker(s0.arena(), s0.core(), s0.vm(), s0.rt(),
                                 *writerR1, writerParamChain, true);
  ASSERT_TRUE(checkW.ok) << checkW.error;
  EXPECT_FALSE(checkW.pure);
  EXPECT_TRUE(checkW.closed);
  EXPECT_EQ(checkW.arity, 2u);
  EXPECT_EQ(checkW.resultType, "Cell");

  auto emitW =
      runInlangEmitter(s0.arena(), s0.core(), s0.vm(), s0.rt(),
                       "self:boot_writer", *writerR1, writerParamChain);
  ASSERT_TRUE(emitW.ok) << emitW.error;
  ASSERT_TRUE(emitW.head.has_value());
  const CellRef writerHead = *emitW.head;

  // 2. Emit self:boot_linker via in-language checker + emitter
  static constexpr std::pair<std::string_view, std::string_view>
      kLinkerParams[] = {
          {"from", "Cell"},
          {"dim", "Cell"},
          {"dir", "Int"},
          {"to", "Cell"},
      };
  const CellRef linkerParamChain =
      buildParamChain(s0.arena(), s0.core(), kLinkerParams);
  // `to` is lexer keyword KwTo, so parse a placeholder identifier and rewrite
  // the AST leaf to "to" to match bootstrap.cpp:453's 4th parameter name.
  auto parsedLinker =
      Parser("run(boot_linker(), [from, dim, dir, to_cell])").parseExpression();
  ASSERT_TRUE(parsedLinker.has_value())
      << formatDiagnostic(parsedLinker.error());
  ASSERT_GE((*parsedLinker)->children.size(), 3u);
  ASSERT_GE((*parsedLinker)->children[2]->children.size(), 4u);
  (*parsedLinker)->children[2]->children[3]->text = "to";
  auto linkerR1 = marshalAstToR1(s0.arena(), s0.core(), **parsedLinker);
  ASSERT_TRUE(linkerR1.has_value()) << linkerR1.error();

  auto checkL = runInlangChecker(s0.arena(), s0.core(), s0.vm(), s0.rt(),
                                 *linkerR1, linkerParamChain, true);
  ASSERT_TRUE(checkL.ok) << checkL.error;
  EXPECT_FALSE(checkL.pure);
  EXPECT_TRUE(checkL.closed);
  EXPECT_EQ(checkL.arity, 4u);
  EXPECT_EQ(checkL.resultType, "Cell");

  auto emitL =
      runInlangEmitter(s0.arena(), s0.core(), s0.vm(), s0.rt(),
                       "self:boot_linker", *linkerR1, linkerParamChain);
  ASSERT_TRUE(emitL.ok) << emitL.error;
  ASSERT_TRUE(emitL.head.has_value());
  const CellRef linkerHead = *emitL.head;

  // 3. Validate and commit via drainPendingRegisters()
  const auto valW = s0.rt().validate(writerHead);
  EXPECT_TRUE(valW.ok) << valW.detail;
  const auto valL = s0.rt().validate(linkerHead);
  EXPECT_TRUE(valL.ok) << valL.detail;

  std::ignore = s0.rt().drainPendingRegisters();
  EXPECT_EQ(s0.rt().registration(writerHead), "committed");
  EXPECT_EQ(s0.rt().registration(linkerHead), "committed");

  // 4. Structural equivalence / isomorphism against Stage 4 bootstrap pair
  const auto snapBootW = snapshotFragmentGraph(
      bootH.arena, bootH.core, bootH.vm, bootH.rt(), boot->writer);
  const auto snapSelfW = snapshotFragmentGraph(s0.arena(), s0.core(), s0.vm(),
                                               s0.rt(), writerHead);
  EXPECT_EQ(snapSelfW.paramCount, snapBootW.paramCount);
  EXPECT_EQ(snapSelfW.params, snapBootW.params);
  EXPECT_EQ(snapSelfW.resultType, snapBootW.resultType);
  EXPECT_EQ(snapSelfW.pure, snapBootW.pure);
  EXPECT_EQ(snapSelfW.closed, snapBootW.closed);
  const std::vector<OpcodeKind> expectedWriterSpine = {
      OpcodeKind::Resolve, OpcodeKind::Resolve, OpcodeKind::ChoiceDepth,
      OpcodeKind::Choice,  OpcodeKind::Value,   OpcodeKind::Value,
      OpcodeKind::Value,   OpcodeKind::Cut,     OpcodeKind::Value,
      OpcodeKind::Return,
  };
  EXPECT_EQ(snapSelfW.spineOpKinds, expectedWriterSpine);

  const auto snapBootL = snapshotFragmentGraph(
      bootH.arena, bootH.core, bootH.vm, bootH.rt(), boot->linker);
  const auto snapSelfL = snapshotFragmentGraph(s0.arena(), s0.core(), s0.vm(),
                                               s0.rt(), linkerHead);
  EXPECT_EQ(snapSelfL.paramCount, snapBootL.paramCount);
  EXPECT_EQ(snapSelfL.params, snapBootL.params);
  EXPECT_EQ(snapSelfL.resultType, snapBootL.resultType);
  EXPECT_EQ(snapSelfL.pure, snapBootL.pure);
  EXPECT_EQ(snapSelfL.closed, snapBootL.closed);
  const std::vector<OpcodeKind> expectedLinkerSpine = {
      OpcodeKind::Resolve, OpcodeKind::Resolve,     OpcodeKind::Resolve,
      OpcodeKind::Resolve, OpcodeKind::ChoiceDepth, OpcodeKind::Choice,
      OpcodeKind::Value,   OpcodeKind::Value,       OpcodeKind::Link,
      OpcodeKind::Cut,     OpcodeKind::Value,       OpcodeKind::Return,
  };
  EXPECT_EQ(snapSelfL.spineOpKinds, expectedLinkerSpine);

  // 5. Behavioral equivalence against Stage 4 boot->writer and boot->linker
  {
    const CellRef bTgtInt = bootH.arena.makeCell();
    const CellRef bSrcInt = bootH.arena.makeScalarCell(std::int64_t{42});
    const CellRef sTgtInt = s0.arena().makeCell();
    const CellRef srcInt  = s0.arena().makeScalarCell(std::int64_t{42});
    const auto bOutInt    = bootH.rt().runFragment(
        boot->writer, {zigzag::vortex::CellReference{bTgtInt},
                          zigzag::vortex::CellReference{bSrcInt}});
    const auto sOutInt = s0.rt().runFragment(
        writerHead, {zigzag::vortex::CellReference{sTgtInt},
                     zigzag::vortex::CellReference{srcInt}});
    EXPECT_TRUE(bOutInt.produced && sOutInt.produced);
    EXPECT_EQ(bOutInt.result, CellValue{static_cast<std::int64_t>(bTgtInt)});
    EXPECT_EQ(sOutInt.result, CellValue{static_cast<std::int64_t>(sTgtInt)});
    EXPECT_EQ(bootH.arena.asInt64(bTgtInt), 42);
    EXPECT_EQ(s0.arena().asInt64(sTgtInt), 42);

    const CellRef bTgtStr = bootH.arena.makeCell();
    const CellRef bSrcStr = bootH.arena.makeCell("hello from self:boot_writer");
    const CellRef sTgtStr = s0.arena().makeCell();
    const CellRef srcStr  = s0.arena().makeCell("hello from self:boot_writer");
    const auto bOutStr    = bootH.rt().runFragment(
        boot->writer, {zigzag::vortex::CellReference{bTgtStr},
                          zigzag::vortex::CellReference{bSrcStr}});
    const auto sOutStr = s0.rt().runFragment(
        writerHead, {zigzag::vortex::CellReference{sTgtStr},
                     zigzag::vortex::CellReference{srcStr}});
    EXPECT_TRUE(bOutStr.produced && sOutStr.produced);
    EXPECT_EQ(bOutStr.result, CellValue{static_cast<std::int64_t>(bTgtStr)});
    EXPECT_EQ(sOutStr.result, CellValue{static_cast<std::int64_t>(sTgtStr)});
    EXPECT_EQ(bootH.arena.textOf(bTgtStr), "hello from self:boot_writer");
    EXPECT_EQ(s0.arena().textOf(sTgtStr), "hello from self:boot_writer");

    const CellRef bTgtBool = bootH.arena.makeCell();
    const CellRef bSrcBool = bootH.arena.makeScalarCell(true);
    const CellRef sTgtBool = s0.arena().makeCell();
    const CellRef srcBool  = s0.arena().makeScalarCell(true);
    const auto bOutBool    = bootH.rt().runFragment(
        boot->writer, {zigzag::vortex::CellReference{bTgtBool},
                          zigzag::vortex::CellReference{bSrcBool}});
    const auto sOutBool = s0.rt().runFragment(
        writerHead, {zigzag::vortex::CellReference{sTgtBool},
                     zigzag::vortex::CellReference{srcBool}});
    EXPECT_TRUE(bOutBool.produced && sOutBool.produced);
    EXPECT_EQ(bOutBool.result, CellValue{static_cast<std::int64_t>(bTgtBool)});
    EXPECT_EQ(sOutBool.result, CellValue{static_cast<std::int64_t>(sTgtBool)});
    EXPECT_EQ(bootH.arena.asBool(bTgtBool), true);
    EXPECT_EQ(s0.arena().asBool(sTgtBool), true);

    const DimRef bLinkDim = bootH.core.findOrMintDimension("d.seen");
    const DimRef linkDim  = img.dimAt("d.seen");
    const CellRef bFromP  = bootH.arena.makeCell("bFromP");
    const CellRef bToP    = bootH.arena.makeCell("bToP");
    const CellRef sFromP  = s0.arena().makeCell("sFromP");
    const CellRef sToP    = s0.arena().makeCell("sToP");
    const auto bLinkPos   = bootH.rt().runFragment(
        boot->linker, {zigzag::vortex::CellReference{bFromP},
                         zigzag::vortex::CellReference{bLinkDim}, std::int64_t{1},
                         zigzag::vortex::CellReference{bToP}});
    const auto sLinkPos = s0.rt().runFragment(
        linkerHead, {zigzag::vortex::CellReference{sFromP},
                     zigzag::vortex::CellReference{linkDim}, std::int64_t{1},
                     zigzag::vortex::CellReference{sToP}});
    EXPECT_TRUE(bLinkPos.produced && sLinkPos.produced);
    // Link answers the cell it linked to: each run's own `to` cell.
    EXPECT_EQ(bLinkPos.result, CellValue{static_cast<std::int64_t>(bToP)});
    EXPECT_EQ(sLinkPos.result, CellValue{static_cast<std::int64_t>(sToP)});
    EXPECT_EQ(bootH.arena.linked(bFromP, bLinkDim, Posward), bToP);
    EXPECT_EQ(s0.arena().linked(sFromP, linkDim, Posward), sToP);

    const CellRef bFromN = bootH.arena.makeCell("bFromN");
    const CellRef bToN   = bootH.arena.makeCell("bToN");
    const CellRef sFromN = s0.arena().makeCell("sFromN");
    const CellRef sToN   = s0.arena().makeCell("sToN");
    const auto bLinkNeg  = bootH.rt().runFragment(
        boot->linker, {zigzag::vortex::CellReference{bFromN},
                        zigzag::vortex::CellReference{bLinkDim},
                        std::int64_t{-1}, zigzag::vortex::CellReference{bToN}});
    const auto sLinkNeg = s0.rt().runFragment(
        linkerHead, {zigzag::vortex::CellReference{sFromN},
                     zigzag::vortex::CellReference{linkDim}, std::int64_t{-1},
                     zigzag::vortex::CellReference{sToN}});
    EXPECT_TRUE(bLinkNeg.produced && sLinkNeg.produced);
    EXPECT_EQ(bLinkNeg.result, CellValue{static_cast<std::int64_t>(bToN)});
    EXPECT_EQ(sLinkNeg.result, CellValue{static_cast<std::int64_t>(sToN)});
    EXPECT_EQ(bootH.arena.linked(bFromN, bLinkDim, zigzag::Negward), bToN);
    EXPECT_EQ(s0.arena().linked(sFromN, linkDim, zigzag::Negward), sToN);
  }

  // 6. P16 checkpoint + runGenesis round-trip survival
  std::optional<RegenesisResult> cycle;
  auto ceremony = makeP16Ceremony([&]() -> std::expected<void, std::string> {
    auto c =
        regenesisCycle(img.store, s0.arena(), s0.agentCell, img.imageExtent);
    if (!c) return std::unexpected(c.error());
    std::ignore = c->context->core.noneCell();
    std::ignore = c->context->core.emptyListCell();
    cycle       = std::move(*c);
    return {};
  });
  ASSERT_TRUE(ceremony->onFlagged());
  const auto turnEnd0 = ceremony->onFlaggedTurnEnd();
  ASSERT_TRUE(turnEnd0.has_value()) << turnEnd0.error();
  ASSERT_TRUE(cycle.has_value());

  const GenesisRoots roots{
      .programRoot = img.programRoot,
      .agentCell   = cycle->agentCell,
      .ownModule   = img.sysModule,
      .imageRecord = img.imageRecord,
      .imageExtent = img.imageExtent,
  };
  auto &a1  = cycle->context->arena;
  auto &co1 = cycle->context->core;
  auto &vm1 = cycle->context->vm;
  auto out1 = runGenesis(img.store, img.store, a1, co1, vm1, roots);
  ASSERT_TRUE(out1.has_value()) << (out1 ? "" : out1.error());
  EXPECT_EQ(out1->registeredHeadsRehydrated, 2U);
  EXPECT_EQ(out1->registeredHeadsDropped, 0U);
  EXPECT_TRUE(out1->faults.empty());

  MetaRuntime meta1(co1, vm1, out1->binds);
  const auto resumedWriter = meta1.codeNamed("self:boot_writer");
  const auto resumedLinker = meta1.codeNamed("self:boot_linker");
  ASSERT_TRUE(resumedWriter.has_value());
  ASSERT_TRUE(resumedLinker.has_value());
  EXPECT_EQ(meta1.registration(*resumedWriter), "committed");
  EXPECT_EQ(meta1.registration(*resumedLinker), "committed");
  EXPECT_TRUE(meta1.validate(*resumedWriter).ok);
  EXPECT_TRUE(meta1.validate(*resumedLinker).ok);

  for (const auto head : {*resumedWriter, *resumedLinker}) {
    for (const auto marked : markedOnHead(a1, out1->binds, co1, head)) {
      const auto v = a1.asInt64(marked);
      ASSERT_TRUE(v.has_value());
      EXPECT_FALSE(zigzag::isEphemeral(static_cast<CellRef>(*v)));
    }
  }

  // Post-recovery execution of self:boot_writer and self:boot_linker
  const CellRef rTgtInt = a1.makeCell();
  const CellRef rSrcInt = a1.makeScalarCell(std::int64_t{777});
  const auto rOutInt    = meta1.runFragment(
      *resumedWriter, {zigzag::vortex::CellReference{rTgtInt},
                          zigzag::vortex::CellReference{rSrcInt}});
  EXPECT_TRUE(rOutInt.produced);
  EXPECT_EQ(rOutInt.result, CellValue{static_cast<std::int64_t>(rTgtInt)});
  EXPECT_EQ(a1.asInt64(rTgtInt), 777);

  const CellRef rTgtStr = a1.makeCell();
  const CellRef rSrcStr = a1.makeCell("survived P16 genesis");
  const auto rOutStr    = meta1.runFragment(
      *resumedWriter, {zigzag::vortex::CellReference{rTgtStr},
                          zigzag::vortex::CellReference{rSrcStr}});
  EXPECT_TRUE(rOutStr.produced);
  EXPECT_EQ(rOutStr.result, CellValue{static_cast<std::int64_t>(rTgtStr)});
  EXPECT_EQ(a1.textOf(rTgtStr), "survived P16 genesis");

  const DimRef rDim    = img.dimAt("d.seen");
  const CellRef rFromP = a1.makeCell("rFromP");
  const CellRef rToP   = a1.makeCell("rToP");
  const auto rOutLinkP = meta1.runFragment(
      *resumedLinker, {zigzag::vortex::CellReference{rFromP},
                       zigzag::vortex::CellReference{rDim}, std::int64_t{1},
                       zigzag::vortex::CellReference{rToP}});
  EXPECT_TRUE(rOutLinkP.produced);
  EXPECT_EQ(rOutLinkP.result, CellValue{static_cast<std::int64_t>(rToP)});
  EXPECT_EQ(a1.linked(rFromP, rDim, Posward), rToP);

  const CellRef rFromN = a1.makeCell("rFromN");
  const CellRef rToN   = a1.makeCell("rToN");
  const auto rOutLinkN = meta1.runFragment(
      *resumedLinker, {zigzag::vortex::CellReference{rFromN},
                       zigzag::vortex::CellReference{rDim}, std::int64_t{-1},
                       zigzag::vortex::CellReference{rToN}});
  EXPECT_TRUE(rOutLinkN.produced);
  EXPECT_EQ(rOutLinkN.result, CellValue{static_cast<std::int64_t>(rToN)});
  EXPECT_EQ(a1.linked(rFromN, rDim, zigzag::Negward), rToN);
}

TEST(VAgentEmitterTest, ScalarFragmentCorpusEquivalenceAndP16Survival) {
  P16ProgramImage img;
  buildP16ProgramImage(img);
  auto s0 = makeP16Session(img);

  struct TestVector {
    std::vector<CellValue> args;
    bool expectProduced;
    std::optional<CellValue> expectedResult;
  };

  struct CorpusEntry {
    std::string label;
    std::string source;
    std::vector<std::pair<std::string_view, std::string_view>> params;
    std::vector<TestVector> vectors;
  };

  const std::vector<CorpusEntry> corpus = {
      {
          .label  = "corpus:arith_prec",
          .source = "(a + b) * 2 - (a / b) + (a % b)",
          .params = {{"a", "Int"}, {"b", "Int"}},
          .vectors =
              {
                  {{std::int64_t{10}, std::int64_t{3}},
                   true,
                   CellValue{std::int64_t{24}}},
                  {{std::int64_t{25}, std::int64_t{4}},
                   true,
                   CellValue{std::int64_t{53}}},
              },
      },
      {
          .label  = "corpus:float_math",
          .source = "1.5 * 2.0 + 0.5",
          .params = {},
          .vectors =
              {
                  {{}, true, CellValue{3.5}},
              },
      },
      {
          .label  = "corpus:str_concat",
          .source = "s ++ \"_\" ++ int_to_str(n)",
          .params = {{"s", "Str"}, {"n", "Int"}},
          .vectors =
              {
                  {{std::string{"bolt"}, std::int64_t{7}},
                   true,
                   CellValue{std::string{"bolt_7"}}},
              },
      },
      {
          .label  = "corpus:cmp_goal",
          .source = "a < b",
          .params = {{"a", "Int"}, {"b", "Int"}},
          .vectors =
              {
                  {{std::int64_t{2}, std::int64_t{9}},
                   true,
                   CellValue{std::int64_t{9}}},
                  {{std::int64_t{9}, std::int64_t{2}}, false, std::nullopt},
              },
      },
      {
          .label  = "corpus:alt_backtrack",
          .source = "((a | b) == b) & 7",
          .params = {{"a", "Int"}, {"b", "Int"}},
          .vectors =
              {
                  {{std::int64_t{1}, std::int64_t{2}},
                   true,
                   CellValue{std::int64_t{7}}},
              },
      },
      {
          .label  = "corpus:if_else",
          .source = "if a > b then a - b else b - a",
          .params = {{"a", "Int"}, {"b", "Int"}},
          .vectors =
              {
                  {{std::int64_t{10}, std::int64_t{3}},
                   true,
                   CellValue{std::int64_t{7}}},
                  {{std::int64_t{3}, std::int64_t{10}},
                   true,
                   CellValue{std::int64_t{7}}},
              },
      },
      {
          .label  = "corpus:goal_gate",
          .source = "((a > 0) & (flag == 1) & 42) | 99",
          .params = {{"a", "Int"}, {"flag", "Int"}},
          .vectors =
              {
                  {{std::int64_t{5}, std::int64_t{1}},
                   true,
                   CellValue{std::int64_t{42}}},
                  {{std::int64_t{5}, std::int64_t{0}},
                   true,
                   CellValue{std::int64_t{99}}},
                  {{std::int64_t{-1}, std::int64_t{1}},
                   true,
                   CellValue{std::int64_t{99}}},
              },
      },
      {
          .label  = "corpus:not_naf",
          .source = "if not (a < b) then 100 else 200",
          .params = {{"a", "Int"}, {"b", "Int"}},
          .vectors =
              {
                  {{std::int64_t{10}, std::int64_t{5}},
                   true,
                   CellValue{std::int64_t{100}}},
                  {{std::int64_t{3}, std::int64_t{5}},
                   true,
                   CellValue{std::int64_t{200}}},
              },
      },
      {
          .label  = "corpus:let_block",
          .source = "{ let x := a + 1; let y := x * 2; y + b }",
          .params = {{"a", "Int"}, {"b", "Int"}},
          .vectors =
              {
                  {{std::int64_t{4}, std::int64_t{3}},
                   true,
                   CellValue{std::int64_t{13}}},
              },
      },
      {
          .label  = "corpus:str_builtins",
          .source = "str_len(s) + str_len(str_slice(s, 1, 3))",
          .params = {{"s", "Str"}},
          .vectors =
              {
                  {{std::string{"hello"}}, true, CellValue{std::int64_t{7}}},
              },
      },
      {
          .label  = "corpus:str_to_int_backtrack",
          .source = "str_to_int(s) | -1",
          .params = {{"s", "Str"}},
          .vectors =
              {
                  {{std::string{"42"}}, true, CellValue{std::int64_t{42}}},
                  {{std::string{"bad"}}, true, CellValue{std::int64_t{-1}}},
              },
      },
      {
          .label  = "corpus:goal_fallback",
          .source = "(k > 0 & str_to_int(\"42\")) | -1",
          .params = {{"k", "Int"}},
          .vectors =
              {
                  {{std::int64_t{1}}, true, CellValue{std::int64_t{42}}},
                  {{std::int64_t{0}}, true, CellValue{std::int64_t{-1}}},
              },
      },
      {
          .label  = "corpus:byte_at_backtrack",
          .source = "byte_at(t, idx) | -100",
          .params = {{"t", "Str"}, {"idx", "Int"}},
          .vectors =
              {
                  {{std::string{"ABC"}, std::int64_t{1}},
                   true,
                   CellValue{std::int64_t{66}}},
                  {{std::string{"ABC"}, std::int64_t{9}},
                   true,
                   CellValue{std::int64_t{-100}}},
              },
      },
      {
          .label  = "corpus:failing_operand",
          .source = "(str_to_int(s) + 10) | -7",
          .params = {{"s", "Str"}},
          .vectors =
              {
                  {{std::string{"32"}}, true, CellValue{std::int64_t{42}}},
                  {{std::string{"nope"}}, true, CellValue{std::int64_t{-7}}},
              },
      },
      {
          .label  = "corpus:str_to_int_value",
          .source = "str_to_int(s) * 2",
          .params = {{"s", "Str"}},
          .vectors =
              {
                  {{std::string{"21"}}, true, CellValue{std::int64_t{42}}},
              },
      },
      {
          .label  = "corpus:record_field_fallback",
          .source = "(k > 0 & Box { val: 12 }.val) | -5",
          .params = {{"k", "Int"}},
          .vectors =
              {
                  {{std::int64_t{4}}, true, CellValue{std::int64_t{12}}},
                  {{std::int64_t{0}}, true, CellValue{std::int64_t{-5}}},
              },
      },
      {
          .label  = "corpus:scan_tab_upto",
          .source = "s ? (tab(upto(\":\")) | \"none\")",
          .params = {{"s", "Str"}},
          .vectors =
              {
                  {{std::string{"key:value"}},
                   true,
                   CellValue{std::string{"key"}}},
                  {{std::string{"novalue"}},
                   true,
                   CellValue{std::string{"none"}}},
              },
      },
      {
          .label  = "corpus:index_str",
          .source = "s[idx] ++ s[2..4]",
          .params = {{"s", "Str"}, {"idx", "Int"}},
          .vectors =
              {
                  {{std::string{"hello"}, std::int64_t{1}},
                   true,
                   CellValue{std::string{"hell"}}},
              },
      },
      {
          .label  = "corpus:index_list",
          .source = "{ let xs := [10, 20, 30, 40]; xs[idx] + xs[3] }",
          .params = {{"idx", "Int"}},
          .vectors =
              {
                  {{std::int64_t{1}}, true, CellValue{std::int64_t{40}}},
                  {{std::int64_t{4}}, true, CellValue{std::int64_t{70}}},
                  {{std::int64_t{5}}, false, std::nullopt},
              },
      },
      {
          .label  = "corpus:index_map",
          .source = "{ let m := Map { \"a\": 10, \"b\": 25 }; m[k] | -1 }",
          .params = {{"k", "Str"}},
          .vectors =
              {
                  {{std::string{"b"}}, true, CellValue{std::int64_t{25}}},
                  {{std::string{"z"}}, true, CellValue{std::int64_t{-1}}},
              },
      },
      {
          .label  = "corpus:while_loop",
          .source = "{ let i := 0; let acc := 0; "
                    "while i < n do { acc := acc + i; i := i + 1 }; acc }",
          .params = {{"n", "Int"}},
          .vectors =
              {
                  {{std::int64_t{5}}, true, CellValue{std::int64_t{10}}},
                  {{std::int64_t{0}}, true, CellValue{std::int64_t{0}}},
              },
      },
      {
          .label  = "corpus:match_expr",
          .source = "match x with { 0 => \"zero\"; 1 => \"one\"; "
                    "?n where n > 10 => \"big\"; _ => \"other\" }",
          .params = {{"x", "Int"}},
          .vectors =
              {
                  {{std::int64_t{0}}, true, CellValue{std::string{"zero"}}},
                  {{std::int64_t{1}}, true, CellValue{std::string{"one"}}},
                  {{std::int64_t{25}}, true, CellValue{std::string{"big"}}},
                  {{std::int64_t{5}}, true, CellValue{std::string{"other"}}},
              },
      },
  };

  std::vector<CellRef> emittedHeads;
  emittedHeads.reserve(corpus.size());

  for (const auto &entry : corpus) {
    SCOPED_TRACE(entry.label);
    const CellRef pChain = buildParamChain(s0.arena(), s0.core(), entry.params);
    auto r1              = parseSourceToR1(s0.arena(), s0.core(), entry.source);
    ASSERT_TRUE(r1.has_value()) << entry.label << ": " << r1.error();

    auto checkRes = runInlangChecker(
        s0.arena(), s0.core(), s0.vm(), s0.rt(), *r1,
        pChain == noCell ? std::nullopt : std::optional<CellRef>{pChain}, true);
    ASSERT_TRUE(checkRes.ok) << entry.label << ": " << checkRes.error;

    auto emitRes = runInlangEmitter(
        s0.arena(), s0.core(), s0.vm(), s0.rt(), entry.label, *r1,
        pChain == noCell ? std::nullopt : std::optional<CellRef>{pChain});
    ASSERT_TRUE(emitRes.ok) << entry.label << ": " << emitRes.error;
    ASSERT_TRUE(emitRes.head.has_value()) << entry.label;
    const CellRef head = *emitRes.head;

    const auto valReport = s0.rt().validate(head);
    EXPECT_TRUE(valReport.ok) << entry.label << ": " << valReport.detail;
    emittedHeads.push_back(head);

    std::ignore = s0.rt().drainPendingRegisters();
    EXPECT_EQ(s0.rt().registration(head), "committed") << entry.label;

    for (const auto &vec : entry.vectors) {
      const auto outcome = s0.rt().runFragment(head, vec.args);
      EXPECT_EQ(outcome.produced, vec.expectProduced) << entry.label;
      if (vec.expectProduced && vec.expectedResult) {
        ASSERT_TRUE(outcome.result.has_value()) << entry.label;
        EXPECT_EQ(*outcome.result, *vec.expectedResult) << entry.label;
      }

      // Compare against C++ Compiler::compileStatement (vagent_compiler_test's
      // HostHarness oracle) on the same test vector.
      WorkerContext refCtx;
      Compiler refCompiler{refCtx.core, refCtx.vm};
      CompilerBindings bindings;
      ASSERT_EQ(entry.params.size(), vec.args.size());
      for (std::size_t i = 0; i < entry.params.size(); ++i) {
        const auto &[pName, pType] = entry.params[i];
        const CellRef argCell      = std::visit(
            [&](const auto &v) -> CellRef {
              using V = std::decay_t<decltype(v)>;
              if constexpr (std::is_same_v<V, std::string>) {
                return refCtx.arena.makeCell(v);
              } else {
                return zigzag::vortex::makeValueCell(refCtx.arena,
                                                          CellValue{v});
              }
            },
            vec.args[i]);
        bindings.emplace(
            std::string{pName},
            CompilerBinding{argCell, Type{std::string{pType}, {}}, false});
      }
      auto parsedRef = Parser(entry.source).parseExpression();
      ASSERT_TRUE(parsedRef.has_value()) << entry.label;
      auto compiledRef =
          refCompiler.compileStatement(**parsedRef, bindings, ResultUse::Value);
      ASSERT_TRUE(compiledRef.has_value())
          << entry.label << ": " << formatDiagnostic(compiledRef.error());
      const CellRef cursor = refCtx.vm.spawnCursor(compiledRef->entry);
      refCtx.vm.setCursorOpcode(cursor, compiledRef->entry);
      const auto runRes = refCtx.vm.run(cursor);
      EXPECT_TRUE(runRes.success) << entry.label << ": " << runRes.errorMessage;
      const bool refProduced =
          refCtx.arena.asBool(compiledRef->produced).value_or(false);
      EXPECT_EQ(outcome.produced, refProduced) << entry.label;
      if (outcome.produced && refProduced) {
        const auto refVal = refCtx.core.render(compiledRef->result);
        ASSERT_TRUE(outcome.result.has_value() && refVal.has_value())
            << entry.label;
        EXPECT_EQ(*outcome.result, *refVal) << entry.label;
      }
    }
  }

  // P16 checkpoint + runGenesis round-trip over the entire corpus
  std::optional<RegenesisResult> cycle;
  auto ceremony = makeP16Ceremony([&]() -> std::expected<void, std::string> {
    auto c =
        regenesisCycle(img.store, s0.arena(), s0.agentCell, img.imageExtent);
    if (!c) return std::unexpected(c.error());
    std::ignore = c->context->core.noneCell();
    std::ignore = c->context->core.emptyListCell();
    cycle       = std::move(*c);
    return {};
  });
  ASSERT_TRUE(ceremony->onFlagged());
  const auto turnEnd0 = ceremony->onFlaggedTurnEnd();
  ASSERT_TRUE(turnEnd0.has_value()) << turnEnd0.error();
  ASSERT_TRUE(cycle.has_value());

  const GenesisRoots roots{
      .programRoot = img.programRoot,
      .agentCell   = cycle->agentCell,
      .ownModule   = img.sysModule,
      .imageRecord = img.imageRecord,
      .imageExtent = img.imageExtent,
  };
  auto &a1  = cycle->context->arena;
  auto &co1 = cycle->context->core;
  auto &vm1 = cycle->context->vm;
  auto out1 = runGenesis(img.store, img.store, a1, co1, vm1, roots);
  ASSERT_TRUE(out1.has_value()) << (out1 ? "" : out1.error());
  EXPECT_EQ(out1->registeredHeadsRehydrated, corpus.size());
  EXPECT_EQ(out1->registeredHeadsDropped, 0U);
  EXPECT_TRUE(out1->faults.empty());

  MetaRuntime meta1(co1, vm1, out1->binds);
  for (const auto &entry : corpus) {
    SCOPED_TRACE("Post-P16: " + entry.label);
    const auto resumed = meta1.codeNamed(entry.label);
    ASSERT_TRUE(resumed.has_value()) << entry.label;
    EXPECT_EQ(meta1.registration(*resumed), "committed") << entry.label;
    const auto valReport = meta1.validate(*resumed);
    EXPECT_TRUE(valReport.ok) << entry.label << ": " << valReport.detail;

    for (const auto marked : markedOnHead(a1, out1->binds, co1, *resumed)) {
      const auto v = a1.asInt64(marked);
      ASSERT_TRUE(v.has_value()) << entry.label;
      EXPECT_FALSE(zigzag::isEphemeral(static_cast<CellRef>(*v)))
          << entry.label;
    }

    for (const auto &vec : entry.vectors) {
      const auto outcome = meta1.runFragment(*resumed, vec.args);
      EXPECT_EQ(outcome.produced, vec.expectProduced) << entry.label;
      if (vec.expectProduced && vec.expectedResult) {
        ASSERT_TRUE(outcome.result.has_value()) << entry.label;
        EXPECT_EQ(*outcome.result, *vec.expectedResult) << entry.label;
      }
    }
  }
}

TEST(VAgentEmitterTest, CheckerAndEmitterPreserveUnrelatedRelocationMarkers) {
  EmitterHarness h;
  auto &arena = h.arena;
  const DimRef reloc =
      h.core.findOrMintDimension(xanadu::cellRelocationDimension);
  ASSERT_NE(reloc, noCell);

  // Create an unrelated pre-existing ephemeral cell with a d.mesh.relocation
  // marker that is neither reachable from agentCell nor part of any emitted
  // fragment. Both runInlangChecker and runInlangEmitter must leave it intact.
  const CellRef callerTarget = arena.makeCell("caller-owned");
  const CellRef callerSlot   = xanadu::refCell(arena, h.core, callerTarget);
  ASSERT_TRUE(arena.linked(callerSlot, reloc, Posward).has_value());

  static constexpr std::pair<std::string_view, std::string_view> kParams[] = {
      {"x", "Cell"},
  };
  const CellRef pChain = buildParamChain(arena, h.core, kParams);
  // Passing the same variable twice also verifies emit_boot_writer_f does not
  // link shared xenv parameter cells directly on d.step.
  auto r1 = parseSourceToR1(arena, h.core, "run(boot_writer(), [x, x])");
  ASSERT_TRUE(r1.has_value()) << r1.error();

  auto checkRes =
      runInlangChecker(arena, h.core, h.vm, h.rt(), *r1, pChain, true);
  ASSERT_TRUE(checkRes.ok) << checkRes.error;
  {
    const auto m = arena.linked(callerSlot, reloc, Posward);
    ASSERT_TRUE(m.has_value())
        << "runInlangChecker stripped unrelated relocation marker";
    EXPECT_EQ(arena.textOf(*m), xanadu::cellRelocationMarker);
  }

  auto emitRes1 = runInlangEmitter(arena, h.core, h.vm, h.rt(),
                                   "reloc:alias_writer", *r1, pChain);
  ASSERT_TRUE(emitRes1.ok) << emitRes1.error;
  ASSERT_TRUE(emitRes1.head.has_value());
  {
    const auto m = arena.linked(callerSlot, reloc, Posward);
    ASSERT_TRUE(m.has_value())
        << "runInlangEmitter stripped unrelated relocation marker";
    EXPECT_EQ(arena.textOf(*m), xanadu::cellRelocationMarker);
  }

  std::ignore            = h.rt().drainPendingRegisters();
  const CellRef selfCell = arena.makeScalarCell(std::int64_t{123});
  // A Cell argument is a reference: an integer is never a cell.
  const auto aliasOut = h.rt().runFragment(
      *emitRes1.head, {zigzag::vortex::CellReference{selfCell}});
  EXPECT_TRUE(aliasOut.produced);
  // The writer answers the cell it wrote.
  ASSERT_TRUE(aliasOut.result.has_value());
  const auto *wroteRef =
      std::get_if<zigzag::vortex::CellReference>(&*aliasOut.result);
  const auto *wroteNum = std::get_if<std::int64_t>(&*aliasOut.result);
  ASSERT_TRUE(wroteRef != nullptr || wroteNum != nullptr);
  EXPECT_EQ(wroteRef != nullptr ? static_cast<std::int64_t>(wroteRef->cell)
                                : *wroteNum,
            static_cast<std::int64_t>(selfCell));
  EXPECT_EQ(arena.asInt64(selfCell), 123);

  // Second emit call in the same arena must preserve both callerSlot and the
  // first emitted head's relocation markers.
  auto r2 = parseSourceToR1(arena, h.core, "1 + 2");
  ASSERT_TRUE(r2.has_value()) << r2.error();
  auto emitRes2 = runInlangEmitter(arena, h.core, h.vm, h.rt(), "reloc:second",
                                   *r2, std::nullopt);
  ASSERT_TRUE(emitRes2.ok) << emitRes2.error;
  ASSERT_TRUE(emitRes2.head.has_value());
  {
    const auto m = arena.linked(callerSlot, reloc, Posward);
    ASSERT_TRUE(m.has_value())
        << "second runInlangEmitter stripped unrelated relocation marker";
    EXPECT_EQ(arena.textOf(*m), xanadu::cellRelocationMarker);
    // The first head names its cells by reference cells, which carry no
    // relocation marker of their own; it still runs after the second emit.
    const auto again = h.rt().runFragment(
        *emitRes1.head, {zigzag::vortex::CellReference{selfCell}});
    EXPECT_TRUE(again.produced);
  }
}

// A slice of a [Cell] keeps VAgent's 1-based inclusive bounds and from-end
// wrap, lowered to the VM's 0-based #RANK_SLICE; its elements are the cells
// of the rank. #RANK_SLICE is a host op, so WorkerContext serves it.
TEST(VAgentEmitterTest, EmitsCellListSlices) {
  WorkerContext ctx;
  auto &arena      = ctx.arena;
  const auto &dims = ctx.core.dims();
  auto binds =
      mintMetaBindSet(arena, ctx.core, ctx.core.home(), arena.makeCell());
  ASSERT_TRUE(binds.has_value());
  MetaRuntime meta(ctx.core, ctx.vm, *binds);

  const auto sl   = ctx.core.findOrMintDimension("d.sl");
  const auto root = arena.makeCell();
  std::vector<CellRef> rank;
  CellRef tail = root;
  for (const char *const text : {"a", "b", "c"}) {
    const auto cell = arena.makeCell(std::string{text});
    zigzag::expectWritten(arena.link(tail, sl, Posward, cell));
    rank.push_back(cell);
    tail = cell;
  }
  const auto pLo = arena.makeCell("lo");
  zigzag::expectWritten(
      arena.link(pLo, dims.values, Posward, arena.makeCell("Int")));
  const auto pHi = arena.makeCell("hi");
  zigzag::expectWritten(
      arena.link(pHi, dims.values, Posward, arena.makeCell("Int")));
  const auto pR = arena.makeCell("r");
  zigzag::expectWritten(
      arena.link(pR, dims.values, Posward, arena.makeCell("Cell")));
  zigzag::expectWritten(arena.link(pLo, dims.step, Posward, pHi));
  zigzag::expectWritten(arena.link(pHi, dims.step, Posward, pR));

  const auto emit = [&](std::string_view key, std::string_view src) {
    auto r1 = parseSourceToR1(arena, ctx.core, src);
    EXPECT_TRUE(r1.has_value()) << r1.error();
    auto chk = runInlangChecker(arena, ctx.core, ctx.vm, meta, *r1, pLo, true);
    EXPECT_TRUE(chk.ok) << chk.error;
    auto em = runInlangEmitter(arena, ctx.core, ctx.vm, meta, key, *r1, pLo);
    EXPECT_TRUE(em.ok) << em.error;
    std::ignore = meta.drainPendingRegisters();
    return em.head;
  };
  const auto run = [&](const CellRef head, const std::int64_t lo,
                       const std::int64_t hi) -> std::optional<CellRef> {
    const auto out =
        meta.runFragment(head, {lo, hi, zigzag::vortex::CellReference{root}});
    if (!out.produced || !out.result) return std::nullopt;
    const auto *ref = std::get_if<zigzag::vortex::CellReference>(&*out.result);
    if (ref == nullptr) return noCell;
    return ref->cell;
  };

  // The first and (for positive bounds) last cell of `f[lo..hi]`.
  const auto first =
      emit("cells:slice_first", "{ let f := cells\"$r/+d.sl\"; f[lo..hi][1] }");
  const auto last = emit("cells:slice_last",
                         "{ let f := cells\"$r/+d.sl\"; let s := f[lo..hi]; "
                         "s[hi - lo + 1] }");
  ASSERT_TRUE(first.has_value() && last.has_value());
  EXPECT_EQ(run(*first, 2, 3), rank[1]);
  EXPECT_EQ(run(*last, 2, 3), rank[2]);
  EXPECT_EQ(run(*first, 1, 1), rank[0]);
  EXPECT_EQ(run(*last, 1, 1), rank[0]);
  // Negative bounds count from the end: [-2..-1] is the last two.
  EXPECT_EQ(run(*first, -2, -1), rank[1]);
  EXPECT_EQ(run(*first, 2, -1), rank[1]);
  // hi == lo-1 is the empty slice, which has no first element; a bound
  // outside the list fails the slice itself.
  EXPECT_EQ(run(*first, 3, 2), std::nullopt);
  EXPECT_EQ(run(*first, 1, 4), std::nullopt);
  EXPECT_EQ(run(*first, 0, 2), std::nullopt);
}

TEST(VAgentEmitterTest, EmitsComparisonsAsGoals) {
  EmitterHarness h;
  auto &arena      = h.arena;
  const auto &dims = h.core.dims();

  const auto pX = arena.makeCell("x");
  zigzag::expectWritten(
      arena.link(pX, dims.values, Posward, arena.makeCell("Int")));

  const auto emit = [&](std::string_view key, std::string_view src) {
    auto r1 = parseSourceToR1(arena, h.core, src);
    EXPECT_TRUE(r1.has_value()) << r1.error();
    auto chk = runInlangChecker(arena, h.core, h.vm, h.rt(), *r1, pX, true);
    EXPECT_TRUE(chk.ok) << chk.error;
    EXPECT_EQ(chk.resultType, "Int");
    auto em = runInlangEmitter(arena, h.core, h.vm, h.rt(), key, *r1, pX);
    EXPECT_TRUE(em.ok) << em.error;
    std::ignore = h.rt().drainPendingRegisters();
    return em.head;
  };

  // 1. A comparison as an if guard selects a branch by success alone.
  const auto cond = emit("goal:cond", "if x > 0 then 1 else 0");
  ASSERT_TRUE(cond.has_value());
  const auto pos = h.rt().runFragment(*cond, {std::int64_t{5}});
  ASSERT_TRUE(pos.produced && pos.result.has_value());
  EXPECT_EQ(*pos.result, CellValue{std::int64_t{1}});
  const auto neg = h.rt().runFragment(*cond, {std::int64_t{-2}});
  ASSERT_TRUE(neg.produced && neg.result.has_value());
  EXPECT_EQ(*neg.result, CellValue{std::int64_t{0}});

  // 2. `value > 5 | value` — the guide's capped(): a comparison that holds
  //    yields its right operand, and one that fails falls to the right arm.
  const auto capped = emit("goal:capped", "x > 5 | x");
  ASSERT_TRUE(capped.has_value());
  const auto big = h.rt().runFragment(*capped, {std::int64_t{9}});
  ASSERT_TRUE(big.produced && big.result.has_value());
  EXPECT_EQ(*big.result, CellValue{std::int64_t{5}});
  const auto small = h.rt().runFragment(*capped, {std::int64_t{3}});
  ASSERT_TRUE(small.produced && small.result.has_value());
  EXPECT_EQ(*small.result, CellValue{std::int64_t{3}});

  // 3. Membership: `x == (1 | 2)` tries each alternative.
  const auto member = emit("goal:member", "if x == (1 | 2) then 10 else 20");
  ASSERT_TRUE(member.has_value());
  for (const auto &[in, want] :
       {std::pair<std::int64_t, std::int64_t>{1, 10}, {2, 10}, {3, 20}}) {
    SCOPED_TRACE(in);
    const auto out = h.rt().runFragment(*member, {in});
    ASSERT_TRUE(out.produced && out.result.has_value());
    EXPECT_EQ(*out.result, CellValue{want});
  }
}

// Each of these once became other code: an unknown call `Add`, an unknown
// prefix `Sub`, an unknown node `()`, a hex or grouped literal 0.
TEST(VAgentEmitterTest, RefusesByNameWhatItHasNoCodeFor) {
  EmitterHarness h;
  const auto expectRefusal = [&](const std::string &source,
                                 const std::string &what) {
    SCOPED_TRACE(source);
    auto root = parseSourceToR1(h.arena, h.core, source);
    ASSERT_TRUE(root) << root.error();
    const auto out =
        runInlangEmitter(h.arena, h.core, h.vm, h.rt(), "refuse", *root);
    EXPECT_FALSE(out.ok);
    EXPECT_TRUE(out.error.ends_with("has no lowering for " + what))
        << out.error;
  };
  expectRefusal("foo(3, 4)", "call to 'foo'");
  expectRefusal("1 + foo(3)", "call to 'foo'");
  expectRefusal("zz.rotate(1)", "call to '.rotate'");
  expectRefusal("!1", "prefix operator '!'");
  expectRefusal("lazy 1", "prefix operator 'lazy'");
  expectRefusal("0x8000000000000000", "Int literal '0x8000000000000000'");
  expectRefusal("match 1 with { 9_223_372_036_854_775_808 => 1\n _ => 2 }",
                "Int literal '9_223_372_036_854_775_808'");
  expectRefusal("cells\"home/+d.a\"", "the path 'home/+d.a'");

  // A refusal leaves the next tree alone.
  auto root = parseSourceToR1(h.arena, h.core, "1 + 2");
  ASSERT_TRUE(root) << root.error();
  const auto out =
      runInlangEmitter(h.arena, h.core, h.vm, h.rt(), "after", *root);
  EXPECT_TRUE(out.ok) << out.error;
}

TEST(VAgentEmitterTest, EmitsLargeMatchAndNestedScanIfStdlibDefs) {
  const auto readStdlibSource = [](std::string_view stem) -> std::string {
    const std::string rel =
        "apps/common/xanadu/vagent/stdlib/" + std::string{stem} + ".vagent";
    for (const std::string &path : {rel, "../" + rel, "../../" + rel}) {
      if (!std::filesystem::exists(path)) continue;
      std::ifstream in(path);
      if (!in.is_open()) continue;
      std::ostringstream ss;
      ss << in.rdbuf();
      return ss.str();
    }
    return {};
  };

  struct ExtractedR1Def {
    CellRef bodyRoot{noCell};
    CellRef paramChain{noCell};
    std::string returnType;
  };

  const auto extractFn =
      [&](ArenaManifold &arena, VortexCore &core, std::string_view stem,
          const std::string &src,
          std::string_view fnName) -> std::optional<ExtractedR1Def> {
    EXPECT_FALSE(src.empty()) << stem;
    if (src.empty()) return std::nullopt;
    auto parsed = Parser(src).parseProgram();
    EXPECT_TRUE(parsed.has_value())
        << stem << ": "
        << (parsed ? std::string{} : formatDiagnostic(parsed.error()));
    if (!parsed) return std::nullopt;
    auto progR1 = marshalProgramToR1(arena, core, *parsed);
    EXPECT_TRUE(progR1.has_value())
        << stem << ": " << (progR1 ? std::string{} : progR1.error());
    if (!progR1) return std::nullopt;

    const auto &dims = core.dims();
    for (auto top = arena.linked(*progR1, dims.grab, Posward);
         top && arena.contains(*top);
         top = arena.linked(*top, dims.step, Posward)) {
      if (arena.textOf(*top) != "decl.agent") continue;
      for (auto mem = arena.linked(*top, dims.grab, Posward);
           mem && arena.contains(*mem);
           mem = arena.linked(*mem, dims.step, Posward)) {
        if (arena.textOf(*mem) != "decl.fn") continue;
        const auto nameCell = arena.linked(*mem, dims.name, Posward);
        if (!nameCell || arena.textOf(*nameCell) != fnName) continue;

        ExtractedR1Def def;
        if (const auto retCell = arena.linked(*mem, dims.values, Posward)) {
          def.returnType = arena.textOf(*retCell);
        }
        std::vector<std::pair<std::string, std::string>> paramsOwned;
        for (auto ch = arena.linked(*mem, dims.grab, Posward);
             ch && arena.contains(*ch);
             ch = arena.linked(*ch, dims.step, Posward)) {
          const std::string ck = arena.textOf(*ch);
          if (ck == "param") {
            const auto pName = arena.linked(*ch, dims.name, Posward);
            const auto pType = arena.linked(*ch, dims.values, Posward);
            paramsOwned.emplace_back(
                pName ? arena.textOf(*pName) : std::string{},
                pType ? arena.textOf(*pType) : std::string{});
          } else if (ck != "contract") {
            def.bodyRoot = *ch;
          }
        }
        std::vector<std::pair<std::string_view, std::string_view>> paramsView;
        paramsView.reserve(paramsOwned.size());
        for (const auto &[n, t] : paramsOwned) {
          paramsView.emplace_back(n, t);
        }
        def.paramChain = buildParamChain(arena, core, paramsView);
        return def;
      }
    }
    return std::nullopt;
  };

  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
  const CellRef programRoot = arena.makeCell();
  const CellRef agentCell   = arena.makeCell();
  auto binds = mintMetaBindSet(arena, core, programRoot, agentCell);
  ASSERT_TRUE(binds.has_value()) << binds.error();
  binds->limits.maxRegisterOps = 4096;
  MetaRuntime meta{core, vm, *binds};

  // 1. ast:kind_tag_id (87-arm match ending in `_ => -1`, well past 60 AST
  //    nodes — verifies the wildcard arm emits `-1`, never `"__stack_nil__"`).
  {
    const auto def =
        extractFn(arena, core, "ast", readStdlibSource("ast"), "kind_tag_id");
    ASSERT_TRUE(def.has_value()) << "ast:kind_tag_id not found";
    ASSERT_NE(def->bodyRoot, noCell);
    ASSERT_NE(def->paramChain, noCell);

    const auto chk = runInlangChecker(arena, core, vm, meta, def->bodyRoot,
                                      def->paramChain, true);
    ASSERT_TRUE(chk.ok) << "ast:kind_tag_id check: " << chk.error;
    EXPECT_EQ(chk.resultType, "Int");

    const auto em =
        runInlangEmitter(arena, core, vm, meta, "stdlib:ast:kind_tag_id",
                         def->bodyRoot, def->paramChain);
    ASSERT_TRUE(em.ok) << "ast:kind_tag_id emit: " << em.error;
    ASSERT_TRUE(em.head.has_value());

    const auto val = meta.validate(*em.head);
    EXPECT_TRUE(val.ok) << "ast:kind_tag_id validate: " << val.detail;
    std::ignore = meta.drainPendingRegisters();
    EXPECT_EQ(meta.registration(*em.head), "committed");

    const std::vector<std::pair<std::string, std::int64_t>> cases = {
        {"lit.int", 0},      {"ident", 6},    {"for.believes", 27},
        {"splice", 51},      {"program", 80}, {"goalclause", 85},
        {"unknown_tag", -1},
    };
    for (const auto &[tag, expected] : cases) {
      SCOPED_TRACE(tag);
      const auto out = meta.runFragment(*em.head, {tag});
      EXPECT_TRUE(out.produced);
      ASSERT_TRUE(out.result.has_value());
      EXPECT_EQ(*out.result, CellValue{expected});
    }
  }

  // 2. is_cells_ident (sequential `?` scan lets + an `&` chain of
  //    comparisons — verifies op-chain validation, that a matching row
  //    yields the last comparison's right operand, and that the others fail).
  {
    const std::string kExpand = R"(module t:expand
import std:goal (tab, upto)
agent A {
  def is_cells_ident(line: Str) {
    let f1 := line ? (tab(upto("\t")) | "")
    let r1 := str_slice(line, str_len(f1) + 1, str_len(line))
    let f2 := r1 ? (tab(upto("\t")) | "")
    let f3 := str_slice(r1, str_len(f2) + 1, str_len(r1))
    f1 == "tok" & f2 == "Identifier" & f3 == "cells"
  }
}
)";
    const auto def =
        extractFn(arena, core, "expand", kExpand, "is_cells_ident");
    ASSERT_TRUE(def.has_value()) << "expand:is_cells_ident not found";
    ASSERT_NE(def->bodyRoot, noCell);
    ASSERT_NE(def->paramChain, noCell);

    const auto chk = runInlangChecker(arena, core, vm, meta, def->bodyRoot,
                                      def->paramChain, true);
    ASSERT_TRUE(chk.ok) << "expand:is_cells_ident check: " << chk.error;
    EXPECT_EQ(chk.resultType, "Str");

    const auto em =
        runInlangEmitter(arena, core, vm, meta, "stdlib:expand:is_cells_ident",
                         def->bodyRoot, def->paramChain);
    ASSERT_TRUE(em.ok) << "expand:is_cells_ident emit: " << em.error;
    ASSERT_TRUE(em.head.has_value());

    const auto val = meta.validate(*em.head);
    EXPECT_TRUE(val.ok) << "expand:is_cells_ident validate: " << val.detail;
    std::ignore = meta.drainPendingRegisters();
    EXPECT_EQ(meta.registration(*em.head), "committed");

    const std::vector<std::pair<std::string, bool>> cases = {
        {"tok\tIdentifier\tcells", true}, {"tok\tIdentifier\tother", false},
        {"tok\tKeyword\tcells", false},   {"err\tIdentifier\tcells", false},
        {"tok\tNewline\t", false},
    };
    for (const auto &[line, matches] : cases) {
      SCOPED_TRACE(line);
      const auto out = meta.runFragment(*em.head, {line});
      if (!matches) {
        EXPECT_FALSE(out.produced);
        continue;
      }
      EXPECT_TRUE(out.produced);
      ASSERT_TRUE(out.result.has_value());
      EXPECT_EQ(*out.result, CellValue{std::string{"cells"}});
    }
  }

  // 3. Repeated-variable operand aliasing (`x * x + x`, `str_slice(s, 0,
  //    str_len(s))`) — verifies xstack wrapper cells prevent d.step aliasing
  //    when the same variable slot is pushed multiple times before popping.
  {
    static constexpr std::pair<std::string_view, std::string_view> kParams[] = {
        {"x", "Int"},
    };
    const CellRef pChain = buildParamChain(arena, core, kParams);
    auto r1              = parseSourceToR1(arena, core, "x * x + x");
    ASSERT_TRUE(r1.has_value()) << r1.error();
    const auto chk = runInlangChecker(arena, core, vm, meta, *r1, pChain, true);
    ASSERT_TRUE(chk.ok) << chk.error;
    const auto em = runInlangEmitter(arena, core, vm, meta, "alias:repeat_var",
                                     *r1, pChain);
    ASSERT_TRUE(em.ok) << em.error;
    ASSERT_TRUE(em.head.has_value());
    EXPECT_TRUE(meta.validate(*em.head).ok);
    std::ignore = meta.drainPendingRegisters();
    EXPECT_EQ(meta.registration(*em.head), "committed");
    const auto out = meta.runFragment(*em.head, {std::int64_t{7}});
    EXPECT_TRUE(out.produced);
    ASSERT_TRUE(out.result.has_value());
    EXPECT_EQ(*out.result, CellValue{std::int64_t{56}});
  }
}

} // namespace
