#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

#include "../support/fragment_descriptor.hpp"
#include "common/xanadu/foreign_op_handle.hpp"
#include "common/xanadu/relocation_marks.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/vagent/genesis.hpp"
#include "common/xanadu/vagent/inlang_checker.hpp"
#include "common/xanadu/vagent/inlang_emitter.hpp"
#include "common/xanadu/vagent/inlang_parser.hpp"
#include "common/xanadu/vagent/lineage.hpp"
#include "common/xanadu/vagent/meta.hpp"
#include "common/xanadu/vagent/p16.hpp"
#include "common/xanadu/vagent/records.hpp"
#include "common/xanadu/vagent/staged_driver.hpp"
#include "common/xanadu/vortex/worker_context.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/manifold.hpp"

namespace {

using namespace xanadu::vagent;
using xanadu::MicroversionId;
using xanadu::Store;
using zigzag::ArenaManifold;
using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::noCell;
using zigzag::Posward;
using zigzag::vortex::CellValue;
using zigzag::vortex::OpcodeKind;
using zigzag::vortex::VortexCore;
using zigzag::vortex::VortexVM;
using zigzag::vortex::WorkerContext;

struct QuineHarness {
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
  CellRef programRoot{noCell};
  CellRef agentCell{noCell};
  std::optional<MetaRuntime> meta;

  QuineHarness() {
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

// ---------------------------------------------------------------------------
// Full Graph-Isomorphism Normalizer (modulo base cell offsets & serial labels)
// ---------------------------------------------------------------------------

struct NormalizedOp {
  OpcodeKind kind{OpcodeKind::Nop};
  std::size_t inputArity{0};
  std::size_t outputArity{0};
  std::vector<std::string> inputs;
  std::vector<std::string> outputs;
  std::optional<std::int64_t> spinRelOffset;
  std::optional<std::int64_t> controlTargetRelOffset;

  bool operator==(const NormalizedOp &) const = default;
};

struct NormalizedRecipeTuple {
  std::string fromNorm;
  std::string dimName;
  std::int64_t dir{1};
  std::string toNorm;

  bool operator==(const NormalizedRecipeTuple &) const = default;
};

struct NormalizedRefRecord {
  std::optional<std::string> name;
  std::optional<std::string> role;
  std::string markedCellNorm;
  bool hasRelocMarker{false};
  std::string targetNorm;

  bool operator==(const NormalizedRefRecord &) const = default;
};

struct FragmentStructure {
  std::size_t recipeLength{0};
  std::optional<std::size_t> entryOpIndex;
  std::vector<OpcodeKind> opKinds;
  std::vector<NormalizedOp> ops;
  std::vector<NormalizedRecipeTuple> recipeTuples;
  std::size_t refCount{0};
  std::vector<NormalizedRefRecord> refs;
  std::size_t paramCount{0};
  std::vector<std::pair<std::string, std::string>> params;
  std::string resultType;
  std::string resultSlotNorm;
  std::string producedSlotNorm;
  std::int64_t arity{0};
  bool pure{false};
  bool closed{false};
};

std::optional<CellRef> decodeCellPayload(const ArenaManifold &arena,
                                         CellRef cell) {
  if (const auto v = arena.asInt64(cell); v && *v > 0) {
    const auto candidate = static_cast<CellRef>(*v);
    if (arena.contains(candidate)) return candidate;
  }
  if (const auto h = arena.handleTarget(cell); h && arena.contains(*h)) {
    return *h;
  }
  return std::nullopt;
}

FragmentStructure snapshotFragment(ArenaManifold &arena, VortexCore &core,
                                   const VortexVM &vm, const MetaRuntime &meta,
                                   CellRef head) {
  FragmentStructure snap;
  const auto &dims = core.dims();
  const auto binds = meta.binds();

  // Build dimension lookup so dimension cells normalize by canonical name.
  std::unordered_map<CellRef, std::string> dimNames;
  for (const DimRef d : arena.dimensions()) {
    dimNames.emplace(d, arena.textOf(d));
  }
  const CellRef noneRef      = core.noneCell();
  const CellRef emptyListRef = core.emptyListCell();

  // Canonical dense IDs for all fragment-internal cells in deterministic order.
  std::unordered_map<CellRef, std::size_t> cellToNormId;
  std::unordered_map<CellRef, std::size_t> recipeMemberIdx;
  std::unordered_map<CellRef, std::size_t> opIndexMap;
  std::vector<CellRef> recipeOps;

  const auto assignInternal = [&](CellRef c) -> std::size_t {
    if (const auto it = cellToNormId.find(c); it != cellToNormId.end()) {
      return it->second;
    }
    const std::size_t id = cellToNormId.size();
    cellToNormId.emplace(c, id);
    return id;
  };
  assignInternal(head);

  // 1. Walk +d.recipe to separate body/apparatus cell entries from 4-tuples.
  // Match meta.cpp:1719-1729: exclude +d.refFor capture records from tuple
  // anchor detection; the first +d.name anchor sits at index i (so the 4-tuple
  // starts at i - 1).
  const std::vector<CellRef> recipeMembers =
      stepChain(arena, head, binds.dims.recipe, dims.step);
  snap.recipeLength = recipeMembers.size();
  for (std::size_t i = 0; i < recipeMembers.size(); ++i) {
    recipeMemberIdx.emplace(recipeMembers[i], i);
  }

  std::size_t tupleStart = recipeMembers.size();
  for (std::size_t i = 0; i < recipeMembers.size(); ++i) {
    const CellRef m = recipeMembers[i];
    if (binds.dims.refFor != noCell &&
        arena.linked(m, binds.dims.refFor, Posward).has_value()) {
      continue;
    }
    if (arena.linked(m, dims.name, Posward).has_value()) {
      EXPECT_GE(i, 1u);
      EXPECT_LT(i + 2, recipeMembers.size());
      if (i >= 1u) {
        tupleStart = i - 1;
      }
      break;
    }
  }
  EXPECT_EQ((recipeMembers.size() - tupleStart) % 4u, 0u);

  // Pre-collect reference-bearing cells so normOperand only resolves cell-ref
  // payloads on actual ref-bearing cells (never plain Int64 data literals).
  std::unordered_set<CellRef> refBearingCells;
  for (const CellRef rec : stepChain(arena, head, binds.dims.refs, dims.step)) {
    if (const auto marked = arena.linked(rec, binds.dims.ref, Posward)) {
      refBearingCells.insert(*marked);
    }
  }
  for (const CellRef m : recipeMembers) {
    if (binds.dims.refFor != noCell) {
      if (const auto slot = arena.linked(m, binds.dims.refFor, Posward)) {
        refBearingCells.insert(m);
        refBearingCells.insert(*slot);
      }
    }
    if (arena.linked(m, dims.name, Posward).has_value()) {
      refBearingCells.insert(m);
    }
  }

  // Collect the canonical reachable opcode set from meta.collectCoveredOps so
  // unreachable scratch ops (such as expr_emitter's unreferenced fragfail op,
  // which runGenesis omits when rehydrating opcodeMap_ across P16) are excluded
  // uniformly before and after P16, and verify every covered op is registered
  // in vm.opcodeMap_.
  std::set<CellRef> coveredSet;
  {
    const auto covered = meta.collectCoveredOps(head);
    EXPECT_TRUE(covered.has_value()) << (covered ? "" : covered.error());
    if (covered) {
      for (const CellRef op : *covered) {
        EXPECT_TRUE(vm.hasOpcodeKind(op));
        coveredSet.insert(op);
      }
    }
  }

  for (std::size_t i = 0; i < tupleStart; ++i) {
    const CellRef m = recipeMembers[i];
    if (binds.dims.refFor != noCell &&
        arena.linked(m, binds.dims.refFor, Posward).has_value()) {
      continue;
    }
    if (const auto target = decodeCellPayload(arena, m)) {
      assignInternal(*target);
      // Gate op recognition strictly on vm.hasOpcodeKind && coveredSet so small
      // Int64 data cells (0, 1, 2, ...) are never misclassified as Band-A
      // opcodes and the op sequence matches meta.collectCoveredOps(head) 1:1.
      if (vm.hasOpcodeKind(*target) && coveredSet.contains(*target)) {
        if (const auto kind = vm.getOpcodeKind(*target)) {
          if (!opIndexMap.contains(*target)) {
            opIndexMap.emplace(*target, recipeOps.size());
            recipeOps.push_back(*target);
            snap.opKinds.push_back(*kind);
          }
        }
      }
    }
  }

  // Verify the recognized op set matches meta.collectCoveredOps(head) 1:1.
  {
    const std::set<CellRef> recipeOpSet(recipeOps.begin(), recipeOps.end());
    EXPECT_EQ(recipeOpSet, coveredSet);
  }

  // Record entry op index and verify it is indexed in recipeOps.
  if (const auto entry = arena.linked(head, binds.dims.entry, Posward)) {
    const auto it = opIndexMap.find(*entry);
    EXPECT_NE(it, opIndexMap.end());
    if (it != opIndexMap.end()) {
      snap.entryOpIndex = it->second;
    }
  }

  // Assign deterministic IDs to any wing operand cells that live inside the
  // fragment but weren't listed explicitly before tupleStart.
  for (const CellRef op : recipeOps) {
    for (const CellRef inCell : core.inputsOf(op)) {
      if (inCell != noneRef && inCell != emptyListRef &&
          !dimNames.contains(inCell)) {
        assignInternal(inCell);
      }
    }
    for (const CellRef outCell : core.outputsOf(op)) {
      if (outCell != noneRef && outCell != emptyListRef &&
          !dimNames.contains(outCell)) {
        assignInternal(outCell);
      }
    }
  }

  // Helper to normalize a CellRef identity (without reading mutable payload).
  const auto normCellId = [&](CellRef c) -> std::string {
    if (c == head) return "head";
    if (c == noneRef) return "sentinel:$none";
    if (c == emptyListRef) return "sentinel:$empty_list";
    if (const auto it = dimNames.find(c); it != dimNames.end()) {
      return "dim:" + it->second;
    }
    if (const auto it = opIndexMap.find(c); it != opIndexMap.end()) {
      return "op#" + std::to_string(it->second);
    }
    if (const auto it = recipeMemberIdx.find(c); it != recipeMemberIdx.end()) {
      return "recipe#" + std::to_string(it->second);
    }
    if (const auto it = cellToNormId.find(c); it != cellToNormId.end()) {
      return "cell#" + std::to_string(it->second);
    }
    const auto txt = arena.textOf(c);
    if (!txt.empty()) return "ext:" + txt;
    return "ext:anon";
  };

  // Helper to normalize an operand cell's identity + payload relative to opIdx.
  const auto normOperand = [&](CellRef c, std::size_t curOpIdx) -> std::string {
    std::string out = normCellId(c);
    if (c == noneRef || c == emptyListRef || dimNames.contains(c) ||
        opIndexMap.contains(c)) {
      return out;
    }
    // Restrict cell-ref payload decoding strictly to reference-bearing cells
    // (d.mesh.relocation-marked cells, +d.refs / +d.refFor slots, and
    // ValueKind::OpHandle); plain Int64 data literals always format as
    // [i64:<value>].
    const bool markedReloc =
        xanadu::findDimensionByName(arena, xanadu::cellRelocationDimension)
                .value_or(noCell) != noCell &&
        arena
            .linked(c,
                    xanadu::findDimensionByName(arena,
                                                xanadu::cellRelocationDimension)
                        .value_or(noCell),
                    Posward)
            .has_value();
    const bool isRefBearing =
        markedReloc || refBearingCells.contains(c) ||
        arena.valueKindOf(c) == xanadu::ValueKind::OpHandle;
    if (isRefBearing) {
      if (const auto payloadCell = decodeCellPayload(arena, c)) {
        if (const auto opIt = opIndexMap.find(*payloadCell);
            opIt != opIndexMap.end()) {
          const auto rel = static_cast<std::int64_t>(opIt->second) -
                           static_cast<std::int64_t>(curOpIdx);
          return out + "[ref->op#" + std::to_string(opIt->second) +
                 ",rel=" + std::to_string(rel) + "]";
        }
        if (*payloadCell == noneRef) return out + "[ref->$none]";
        if (*payloadCell == emptyListRef) return out + "[ref->$empty_list]";
        if (const auto dIt = dimNames.find(*payloadCell);
            dIt != dimNames.end()) {
          return out + "[ref->dim:" + dIt->second + "]";
        }
        return out + "[ref->" + normCellId(*payloadCell) + "]";
      }
    }
    switch (arena.valueKindOf(c)) {
    case xanadu::ValueKind::Int64:
      return out + "[i64:" + std::to_string(arena.asInt64(c).value_or(0)) + "]";
    case xanadu::ValueKind::Double:
      return out +
             std::format("[f64:{:.17g}]", arena.asDouble(c).value_or(0.0));
    case xanadu::ValueKind::Bool:
      return out +
             (arena.asBool(c).value_or(false) ? "[bool:true]" : "[bool:false]");
    case xanadu::ValueKind::OpHandle:
      if (const auto h = arena.handleTarget(c)) {
        return out + "[handle->" + normCellId(*h) + "]";
      }
      return out + "[handle:none]";
    case xanadu::ValueKind::None:
    case xanadu::ValueKind::ExternRef:
    case xanadu::ValueKind::Timestamp:
    case xanadu::ValueKind::ForeignOpHandle: {
      const auto txt = arena.textOf(c);
      return txt.empty() ? out + "[empty]" : out + "[str:" + txt + "]";
    }
    }
    return out;
  };

  // Resolve control-flow target op using MetaRuntime::validate's exact
  // two-hop/three-hop convention.
  const auto resolveControlTarget =
      [&](const std::vector<CellRef> &inCells,
          std::size_t slotIdx) -> std::optional<std::size_t> {
    if (slotIdx >= inCells.size()) return std::nullopt;
    const CellRef firstHop = inCells[slotIdx];
    if (const auto it = opIndexMap.find(firstHop); it != opIndexMap.end()) {
      return it->second;
    }
    if (const auto twoHop = decodeCellPayload(arena, firstHop);
        twoHop && !arena.linked(firstHop, dims.spin, Posward).has_value()) {
      if (const auto it = opIndexMap.find(*twoHop); it != opIndexMap.end()) {
        return it->second;
      }
      if (const auto threeHop = decodeCellPayload(arena, *twoHop);
          threeHop && !arena.linked(*twoHop, dims.spin, Posward).has_value()) {
        if (const auto it = opIndexMap.find(*threeHop);
            it != opIndexMap.end()) {
          return it->second;
        }
      }
    }
    return std::nullopt;
  };

  // 2. Normalized per-op wing & control-flow topology.
  snap.ops.reserve(recipeOps.size());
  for (std::size_t i = 0; i < recipeOps.size(); ++i) {
    const CellRef op    = recipeOps[i];
    const auto kind     = vm.getOpcodeKind(op).value_or(OpcodeKind::Nop);
    const auto inCells  = core.inputsOf(op);
    const auto outCells = core.outputsOf(op);

    NormalizedOp nop;
    nop.kind        = kind;
    nop.inputArity  = inCells.size();
    nop.outputArity = outCells.size();
    for (const CellRef inC : inCells) {
      nop.inputs.push_back(normOperand(inC, i));
    }
    for (const CellRef outC : outCells) {
      nop.outputs.push_back(normOperand(outC, i));
    }

    if (const auto nextOp = arena.linked(op, dims.spin, Posward)) {
      const auto it = opIndexMap.find(*nextOp);
      EXPECT_NE(it, opIndexMap.end())
          << "op[" << i << "] +d.spin target missing from recipeOps";
      if (it != opIndexMap.end()) {
        nop.spinRelOffset = static_cast<std::int64_t>(it->second) -
                            static_cast<std::int64_t>(i);
      }
    }

    std::optional<std::size_t> ctrlTarget;
    switch (kind) {
    case OpcodeKind::Jump:
    case OpcodeKind::Call:
    case OpcodeKind::Choice:
    case OpcodeKind::ScanSubject:
      ctrlTarget = resolveControlTarget(inCells, 0);
      break;
    case OpcodeKind::Branch:
    case OpcodeKind::RunResume:
    case OpcodeKind::ScanTab:
    case OpcodeKind::ScanMove:
    case OpcodeKind::ScanMatch:
    case OpcodeKind::ScanMany:
    case OpcodeKind::ScanUpto:
    case OpcodeKind::ScanAny:
    case OpcodeKind::ScanFind:
      ctrlTarget = resolveControlTarget(inCells, 1);
      break;
    case OpcodeKind::RunCall:
      ctrlTarget = resolveControlTarget(inCells, 2);
      break;
    case OpcodeKind::ScanPos:
      if (!inCells.empty()) {
        ctrlTarget = resolveControlTarget(inCells, inCells.size() - 1);
      }
      break;
    default:
      break;
    }
    if (ctrlTarget) {
      nop.controlTargetRelOffset =
          static_cast<std::int64_t>(*ctrlTarget) - static_cast<std::int64_t>(i);
    }

    snap.ops.push_back(std::move(nop));
  }

  // 3. Normalized +d.recipe 4-tuples (from, dimName, dir, to).
  for (std::size_t i = tupleStart; i + 3 < recipeMembers.size(); i += 4) {
    const auto fromCell = decodeCellPayload(arena, recipeMembers[i]);
    const auto dimNameC =
        arena.linked(recipeMembers[i + 1], dims.name, Posward);
    const auto dirVal = arena.asInt64(recipeMembers[i + 2]).value_or(1);
    const auto toCell = decodeCellPayload(arena, recipeMembers[i + 3]);

    NormalizedRecipeTuple tup;
    tup.fromNorm = fromCell ? normCellId(*fromCell) : "none";
    tup.dimName  = dimNameC ? arena.textOf(*dimNameC) : std::string{};
    tup.dir      = dirVal;
    tup.toNorm   = toCell ? normCellId(*toCell) : "none";
    snap.recipeTuples.push_back(std::move(tup));
  }

  // 4. Normalized +d.refs relocation chain.
  for (const CellRef rec : stepChain(arena, head, binds.dims.refs, dims.step)) {
    snap.refCount++;
    NormalizedRefRecord r;
    if (const auto nCell = arena.linked(rec, dims.name, Posward)) {
      r.name = arena.textOf(*nCell);
    }
    if (const auto gCell = arena.linked(rec, dims.grab, Posward)) {
      r.role = arena.textOf(*gCell);
    }
    if (const auto marked = arena.linked(rec, binds.dims.ref, Posward)) {
      r.markedCellNorm = normCellId(*marked);
      r.hasRelocMarker =
          xanadu::findDimensionByName(arena, xanadu::cellRelocationDimension)
                  .value_or(noCell) != noCell &&
          arena
              .linked(*marked,
                      xanadu::findDimensionByName(
                          arena, xanadu::cellRelocationDimension)
                          .value_or(noCell),
                      Posward)
              .has_value();
      const auto rIt        = recipeMemberIdx.find(*marked);
      const bool isTupleDir = rIt != recipeMemberIdx.end() &&
                              rIt->second >= tupleStart &&
                              (rIt->second - tupleStart) % 4u == 2u;
      if (isTupleDir) {
        r.targetNorm =
            "dir:" + std::to_string(arena.asInt64(*marked).value_or(0));
      } else if (const auto target = decodeCellPayload(arena, *marked)) {
        r.targetNorm = normCellId(*target);
      } else if (const auto iv = arena.asInt64(*marked)) {
        r.targetNorm = "i64:" + std::to_string(*iv);
      } else {
        r.targetNorm = "str:" + arena.textOf(*marked);
      }
    }
    snap.refs.push_back(std::move(r));
  }

  // 5. Descriptor records.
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
      if (const auto sCell = arena.linked(*rRec, dims.values, Posward)) {
        snap.resultSlotNorm = normCellId(*sCell);
      }
    }
    if (const auto prRec = readDescRec("produced")) {
      if (const auto sCell = arena.linked(*prRec, dims.values, Posward)) {
        snap.producedSlotNorm = normCellId(*sCell);
      }
    }
    if (const auto pRec = readDescRec("pure")) {
      if (const auto pCell = arena.linked(*pRec, dims.values, Posward)) {
        snap.pure = arena.asInt64(*pCell).value_or(0) != 0 ||
                    arena.asBool(*pCell).value_or(false);
      }
    }
    if (const auto cRec = readDescRec("closed")) {
      if (const auto cCell = arena.linked(*cRec, dims.values, Posward)) {
        snap.closed = arena.asInt64(*cCell).value_or(0) != 0 ||
                      arena.asBool(*cCell).value_or(false);
      }
    }
    if (const auto aRec = readDescRec("arity")) {
      if (const auto aCell = arena.linked(*aRec, dims.values, Posward)) {
        snap.arity = arena.asInt64(*aCell).value_or(0);
      }
    }
  }

  return snap;
}

void expectFragmentsIsomorphic(const FragmentStructure &lhs,
                               const FragmentStructure &rhs,
                               std::string_view ctx) {
  SCOPED_TRACE(std::string(ctx));
  EXPECT_GT(lhs.recipeLength, 0u);
  EXPECT_EQ(lhs.recipeLength, rhs.recipeLength);
  EXPECT_TRUE(lhs.entryOpIndex.has_value());
  EXPECT_EQ(lhs.entryOpIndex, rhs.entryOpIndex);

  EXPECT_FALSE(lhs.opKinds.empty());
  EXPECT_EQ(lhs.opKinds, rhs.opKinds);

  ASSERT_EQ(lhs.ops.size(), rhs.ops.size());
  for (std::size_t i = 0; i < lhs.ops.size(); ++i) {
    EXPECT_EQ(lhs.ops[i].kind, rhs.ops[i].kind) << "op[" << i << "] kind";
    EXPECT_EQ(lhs.ops[i].inputArity, rhs.ops[i].inputArity)
        << "op[" << i << "] inputArity";
    EXPECT_EQ(lhs.ops[i].outputArity, rhs.ops[i].outputArity)
        << "op[" << i << "] outputArity";
    EXPECT_EQ(lhs.ops[i].inputs, rhs.ops[i].inputs) << "op[" << i << "] inputs";
    EXPECT_EQ(lhs.ops[i].outputs, rhs.ops[i].outputs)
        << "op[" << i << "] outputs";
    EXPECT_EQ(lhs.ops[i].spinRelOffset, rhs.ops[i].spinRelOffset)
        << "op[" << i << "] spinRelOffset";
    EXPECT_EQ(lhs.ops[i].controlTargetRelOffset,
              rhs.ops[i].controlTargetRelOffset)
        << "op[" << i << "] controlTargetRelOffset";
  }

  EXPECT_EQ(lhs.recipeTuples, rhs.recipeTuples);

  // Only name-records ride +d.refs: a nameless ref is a typed reference
  // cell that promote relocates by what it names, so a fragment with no
  // labelled run/Code head carries an empty refs chain on both sides.
  EXPECT_EQ(lhs.refCount, rhs.refCount);
  ASSERT_EQ(lhs.refs.size(), rhs.refs.size());
  for (std::size_t i = 0; i < lhs.refs.size(); ++i) {
    EXPECT_EQ(lhs.refs[i].name, rhs.refs[i].name) << "ref[" << i << "] name";
    EXPECT_EQ(lhs.refs[i].role, rhs.refs[i].role) << "ref[" << i << "] role";
    EXPECT_EQ(lhs.refs[i].markedCellNorm, rhs.refs[i].markedCellNorm)
        << "ref[" << i << "] markedCellNorm";
    EXPECT_EQ(lhs.refs[i].hasRelocMarker, rhs.refs[i].hasRelocMarker)
        << "ref[" << i << "] hasRelocMarker";
    EXPECT_EQ(lhs.refs[i].targetNorm, rhs.refs[i].targetNorm)
        << "ref[" << i << "] targetNorm";
  }

  EXPECT_EQ(lhs.paramCount, rhs.paramCount);
  EXPECT_EQ(lhs.params, rhs.params);
  EXPECT_EQ(lhs.resultType, rhs.resultType);
  EXPECT_EQ(lhs.resultSlotNorm, rhs.resultSlotNorm);
  EXPECT_EQ(lhs.producedSlotNorm, rhs.producedSlotNorm);
  EXPECT_EQ(lhs.arity, rhs.arity);
  EXPECT_EQ(lhs.pure, rhs.pure);
  EXPECT_EQ(lhs.closed, rhs.closed);
}

// ---------------------------------------------------------------------------
// Stdlib Source Extraction & R1 Helpers for Real S_comp Compilation
// ---------------------------------------------------------------------------

std::string readStdlibFile(std::string_view name) {
  const std::string rel =
      std::format("apps/common/xanadu/vagent/stdlib/{}.vagent", name);
  const std::string candidates[] = {rel, "../" + rel, "../../" + rel};
  for (const auto &path : candidates) {
    if (!std::filesystem::exists(path)) continue;
    std::ifstream in(path);
    if (!in.is_open()) continue;
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
  }
  return {};
}

struct ExtractedDef {
  std::string moduleFile;
  std::string modulePath;
  std::string name;
  std::vector<std::pair<std::string, std::string>> params;
  std::string returnType;
  std::string bodyExpr;
  std::string fullDefSource;
};

std::string trimAscii(std::string_view sv) {
  while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' ||
                         sv.front() == '\n' || sv.front() == '\r')) {
    sv.remove_prefix(1);
  }
  while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' ||
                         sv.back() == '\n' || sv.back() == '\r')) {
    sv.remove_suffix(1);
  }
  return std::string(sv);
}

std::optional<ExtractedDef> extractDefFromStdlib(std::string_view moduleFile,
                                                 std::string_view modulePath,
                                                 std::string_view defName) {
  const std::string src = readStdlibFile(moduleFile);
  if (src.empty()) return std::nullopt;

  const std::string needle = std::format("def {}(", defName);
  const std::size_t pos    = src.find(needle);
  if (pos == std::string::npos) return std::nullopt;

  const std::size_t paramsStart = pos + needle.size();
  const std::size_t paramsEnd   = src.find(')', paramsStart);
  if (paramsEnd == std::string::npos) return std::nullopt;

  const std::size_t braceOpen = src.find('{', paramsEnd);
  if (braceOpen == std::string::npos) return std::nullopt;

  // Return type lives between "):" and "{"; empty when the def leaves it to
  // inference.
  std::string retType;
  const std::string_view between =
      std::string_view(src).substr(paramsEnd + 1, braceOpen - paramsEnd - 1);
  if (const auto colon = between.find(':'); colon != std::string_view::npos) {
    retType = trimAscii(between.substr(colon + 1));
  }

  // Parse parameter list "a: Str, b: Int".
  std::vector<std::pair<std::string, std::string>> params;
  const std::string_view pList =
      std::string_view(src).substr(paramsStart, paramsEnd - paramsStart);
  std::size_t cur = 0;
  while (cur < pList.size()) {
    const auto comma = pList.find(',', cur);
    const auto item  = trimAscii(pList.substr(
        cur, comma == std::string_view::npos ? std::string_view::npos
                                              : comma - cur));
    if (!item.empty()) {
      const auto cPos = item.find(':');
      if (cPos != std::string::npos) {
        params.emplace_back(trimAscii(item.substr(0, cPos)),
                            trimAscii(item.substr(cPos + 1)));
      }
    }
    if (comma == std::string_view::npos) break;
    cur = comma + 1;
  }

  // Scan matching braces, skipping string literals and // line comments.
  int depth            = 0;
  bool inString        = false;
  bool escaped         = false;
  bool inLineComment   = false;
  std::size_t braceEnd = std::string::npos;
  for (std::size_t i = braceOpen; i < src.size(); ++i) {
    const char ch = src[i];
    if (inLineComment) {
      if (ch == '\n') inLineComment = false;
      continue;
    }
    if (inString) {
      if (escaped) {
        escaped = false;
      } else if (ch == '\\') {
        escaped = true;
      } else if (ch == '"') {
        inString = false;
      }
      continue;
    }
    if (ch == '/' && i + 1 < src.size() && src[i + 1] == '/') {
      inLineComment = true;
      ++i;
      continue;
    }
    if (ch == '"') {
      inString = true;
      continue;
    }
    if (ch == '{') {
      ++depth;
    } else if (ch == '}') {
      --depth;
      if (depth == 0) {
        braceEnd = i;
        break;
      }
    }
  }
  if (braceEnd == std::string::npos) return std::nullopt;

  ExtractedDef out;
  out.moduleFile    = std::string(moduleFile);
  out.modulePath    = std::string(modulePath);
  out.name          = std::string(defName);
  out.params        = std::move(params);
  out.returnType    = std::move(retType);
  out.bodyExpr      = src.substr(braceOpen, braceEnd - braceOpen + 1);
  out.fullDefSource = src.substr(pos, braceEnd - pos + 1);
  return out;
}

CellRef
buildParamChain(ArenaManifold &arena, const VortexCore &core,
                std::span<const std::pair<std::string, std::string>> params) {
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

std::size_t countR1Nodes(const ArenaManifold &arena, const VortexCore &core,
                         CellRef root) {
  if (root == noCell || !arena.contains(root)) return 0;
  const auto &dims  = core.dims();
  std::size_t count = 1;
  for (auto child = arena.linked(root, dims.grab, Posward);
       child && arena.contains(*child);
       child = arena.linked(*child, dims.step, Posward)) {
    count += countR1Nodes(arena, core, *child);
  }
  return count;
}

CellRef cloneR1Subgraph(const ArenaManifold &srcArena,
                        const VortexCore &srcCore, CellRef srcNode,
                        ArenaManifold &dstArena, VortexCore &dstCore) {
  const auto &sDims = srcCore.dims();
  const auto &dDims = dstCore.dims();

  const CellRef dst = dstArena.makeCell(srcArena.textOf(srcNode));
  if (const auto nameC = srcArena.linked(srcNode, sDims.name, Posward)) {
    zigzag::expectWritten(dstArena.link(
        dst, dDims.name, Posward, dstArena.makeCell(srcArena.textOf(*nameC))));
  }
  if (const auto valC = srcArena.linked(srcNode, sDims.values, Posward)) {
    zigzag::expectWritten(dstArena.link(
        dst, dDims.values, Posward, dstArena.makeCell(srcArena.textOf(*valC))));
  }

  CellRef varTail = dst;
  for (const CellRef rec : zigzag::rankAfter(srcArena, srcNode, sDims.vars)) {
    const CellRef dstRec = dstArena.makeCell(srcArena.textOf(rec));
    zigzag::expectWritten(dstArena.link(varTail, dDims.vars, Posward, dstRec));
    varTail = dstRec;
    if (const auto rv = srcArena.linked(rec, sDims.values, Posward)) {
      const bool hasChildren =
          srcArena.linked(*rv, sDims.grab, Posward).has_value() ||
          srcArena.linked(*rv, sDims.name, Posward).has_value();
      const CellRef dstVal =
          hasChildren
              ? cloneR1Subgraph(srcArena, srcCore, *rv, dstArena, dstCore)
              : dstArena.makeCell(srcArena.textOf(*rv));
      zigzag::expectWritten(
          dstArena.link(dstRec, dDims.values, Posward, dstVal));
    }
  }

  CellRef childTail = noCell;
  for (auto child = srcArena.linked(srcNode, sDims.grab, Posward);
       child && srcArena.contains(*child);
       child = srcArena.linked(*child, sDims.step, Posward)) {
    const CellRef dstChild =
        cloneR1Subgraph(srcArena, srcCore, *child, dstArena, dstCore);
    if (childTail == noCell) {
      zigzag::expectWritten(dstArena.link(dst, dDims.grab, Posward, dstChild));
    } else {
      zigzag::expectWritten(
          dstArena.link(childTail, dDims.step, Posward, dstChild));
    }
    childTail = dstChild;
  }
  return dst;
}

struct TestVector {
  std::vector<CellValue> args;
  bool expectProduced{true};
  std::optional<CellValue> expectedResult;
};

struct CompilerSliceItem {
  std::string moduleFile;
  std::string modulePath;
  std::string defName;
  bool verifyAgainstDriverI1{false};
  std::vector<TestVector> vectors;
  /// The checker's inferred result type, for a def that declares none.
  std::string inferredType{};
};

// ---------------------------------------------------------------------------
// P16 Store & Session Helpers (mirrors vagent_emitter_test.cpp)
// ---------------------------------------------------------------------------

std::vector<std::string_view> quineFiledNames() {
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
  CellRef imageRecord{noCell};
  std::uint32_t imageExtent{0};

  DimRef dimAt(std::string_view name) const {
    return dim.at(std::string{name});
  }
};

void buildP16ProgramImage(P16ProgramImage &f) {
  StoreAuthor a{f.store};
  f.at        = a.store.sliceGenesis({});
  auto filing = fileDimensionNames(a.store, f.at, quineFiledNames());
  ASSERT_TRUE(filing.has_value()) << (filing ? "" : filing.error());
  for (const auto name : quineFiledNames()) {
    f.dim[std::string{name}] =
        filing->fold.dimensionNamed(name, a.store).value_or(noCell);
  }
  f.at = filing->head;

  f.programRoot = a.cell("program-root", f.at);
  f.sysModule   = a.cell("sys", f.at);
  a.link(f.programRoot, f.dimAt("d.stdlib"), f.sysModule, f.at);

  const CellRef opA =
      a.scalar(static_cast<std::int64_t>(OpcodeKind::Nop), f.at);
  const CellRef opB =
      a.scalar(static_cast<std::int64_t>(OpcodeKind::Return), f.at);

  f.imageRecord      = a.cell("image-record", f.at);
  const auto opsRec  = a.cell("ops", f.at);
  const auto opsHead = a.cell("", f.at);
  a.link(opsRec, f.dimAt("d.values"), opsHead, f.at);
  a.link(f.imageRecord, f.dimAt("d.image-ops"), opsRec, f.at);
  CellRef tail = opsHead;
  for (const auto op : {opA, opB}) {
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
  s.agentCell = s.ctx->arena.makeCell("quine-agent");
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

// ---------------------------------------------------------------------------
// Tests
// ---------------------------------------------------------------------------

TEST(VAgentMetacircularQuineTest, TwoGenerationMetacircularFixpointIsomorphic) {
  QuineHarness h;
  auto &arena      = h.arena;
  const auto &dims = h.core.dims();

  // Pure parameterized computation: (x * 2) + (y * 3)
  const std::string sComp = "(x * 2) + (y * 3)";

  const auto pX = arena.makeCell("x");
  zigzag::expectWritten(
      arena.link(pX, dims.values, Posward, arena.makeCell("Int")));
  const auto pY = arena.makeCell("y");
  zigzag::expectWritten(
      arena.link(pY, dims.values, Posward, arena.makeCell("Int")));
  zigzag::expectWritten(arena.link(pX, dims.step, Posward, pY));

  // Step 1: Bootstrap compile S_comp to produce image I_1
  auto r1Ast1 = parseSourceToR1(arena, h.core, sComp);
  ASSERT_TRUE(r1Ast1.has_value()) << r1Ast1.error();
  auto check1 =
      runInlangChecker(arena, h.core, h.vm, h.rt(), *r1Ast1, pX, true);
  ASSERT_TRUE(check1.ok) << check1.error;
  auto emit1 =
      runInlangEmitter(arena, h.core, h.vm, h.rt(), "quine:gen1", *r1Ast1, pX);
  ASSERT_TRUE(emit1.ok) << emit1.error;
  ASSERT_TRUE(emit1.head.has_value());
  const CellRef head1 = *emit1.head;
  std::ignore         = h.rt().drainPendingRegisters();
  EXPECT_EQ(h.rt().registration(head1), "committed");
  EXPECT_TRUE(h.rt().validate(head1).ok);

  // Step 2: Self-Compile 1 — Produce Image I_2 from S_comp
  auto r1Ast2 = parseSourceToR1(arena, h.core, sComp);
  ASSERT_TRUE(r1Ast2.has_value()) << r1Ast2.error();
  auto check2 =
      runInlangChecker(arena, h.core, h.vm, h.rt(), *r1Ast2, pX, true);
  ASSERT_TRUE(check2.ok) << check2.error;
  auto emit2 =
      runInlangEmitter(arena, h.core, h.vm, h.rt(), "quine:gen2", *r1Ast2, pX);
  ASSERT_TRUE(emit2.ok) << emit2.error;
  ASSERT_TRUE(emit2.head.has_value());
  const CellRef head2 = *emit2.head;
  std::ignore         = h.rt().drainPendingRegisters();
  EXPECT_EQ(h.rt().registration(head2), "committed");
  EXPECT_TRUE(h.rt().validate(head2).ok);
  const auto snap2 = snapshotFragment(arena, h.core, h.vm, h.rt(), head2);

  // Step 3: Self-Compile 2 — Produce Image I_3 from S_comp in next turn
  auto r1Ast3 = parseSourceToR1(arena, h.core, sComp);
  ASSERT_TRUE(r1Ast3.has_value()) << r1Ast3.error();
  auto check3 =
      runInlangChecker(arena, h.core, h.vm, h.rt(), *r1Ast3, pX, true);
  ASSERT_TRUE(check3.ok) << check3.error;
  auto emit3 =
      runInlangEmitter(arena, h.core, h.vm, h.rt(), "quine:gen3", *r1Ast3, pX);
  ASSERT_TRUE(emit3.ok) << emit3.error;
  ASSERT_TRUE(emit3.head.has_value());
  const CellRef head3 = *emit3.head;
  std::ignore         = h.rt().drainPendingRegisters();
  EXPECT_EQ(h.rt().registration(head3), "committed");
  EXPECT_TRUE(h.rt().validate(head3).ok);
  const auto snap3 = snapshotFragment(arena, h.core, h.vm, h.rt(), head3);

  // Terminal Fixpoint Assertion: full I_2 ≅ I_3 graph isomorphism
  expectFragmentsIsomorphic(snap2, snap3, "TwoGenerationArithmetic");

  // Execution equivalence across all 3 generations
  auto out1 = h.rt().runFragment(head1, {std::int64_t{4}, std::int64_t{5}});
  auto out2 = h.rt().runFragment(head2, {std::int64_t{4}, std::int64_t{5}});
  auto out3 = h.rt().runFragment(head3, {std::int64_t{4}, std::int64_t{5}});
  EXPECT_TRUE(out1.produced && out2.produced && out3.produced);
  ASSERT_TRUE(out1.result.has_value() && out2.result.has_value() &&
              out3.result.has_value());
  EXPECT_EQ(std::get<std::int64_t>(*out1.result), 23);
  EXPECT_EQ(std::get<std::int64_t>(*out2.result), 23);
  EXPECT_EQ(std::get<std::int64_t>(*out3.result), 23);
}

TEST(VAgentMetacircularQuineTest, GoalLogicQuineFixpointIsomorphic) {
  QuineHarness h;
  auto &arena      = h.arena;
  const auto &dims = h.core.dims();

  // Goal-check comparison conjunction: (a > 0) & (b < 100)
  // Succeeds with right operand 100 (Int64) when both hold; fails (produced ==
  // false) when either comparison fails.
  const std::string sComp = "(a > 0) & (b < 100)";

  const auto pA = arena.makeCell("a");
  zigzag::expectWritten(
      arena.link(pA, dims.values, Posward, arena.makeCell("Int")));
  const auto pB = arena.makeCell("b");
  zigzag::expectWritten(
      arena.link(pB, dims.values, Posward, arena.makeCell("Int")));
  zigzag::expectWritten(arena.link(pA, dims.step, Posward, pB));

  // Gen 1
  auto r1Ast1 = parseSourceToR1(arena, h.core, sComp);
  ASSERT_TRUE(r1Ast1.has_value()) << r1Ast1.error();
  auto check1 =
      runInlangChecker(arena, h.core, h.vm, h.rt(), *r1Ast1, pA, true);
  ASSERT_TRUE(check1.ok) << check1.error;
  auto emit1 =
      runInlangEmitter(arena, h.core, h.vm, h.rt(), "quine:goal1", *r1Ast1, pA);
  ASSERT_TRUE(emit1.ok) << emit1.error;
  ASSERT_TRUE(emit1.head.has_value());
  const CellRef head1 = *emit1.head;
  std::ignore         = h.rt().drainPendingRegisters();
  EXPECT_EQ(h.rt().registration(head1), "committed");
  EXPECT_TRUE(h.rt().validate(head1).ok);

  // Gen 2
  auto r1Ast2 = parseSourceToR1(arena, h.core, sComp);
  ASSERT_TRUE(r1Ast2.has_value()) << r1Ast2.error();
  auto check2 =
      runInlangChecker(arena, h.core, h.vm, h.rt(), *r1Ast2, pA, true);
  ASSERT_TRUE(check2.ok) << check2.error;
  auto emit2 =
      runInlangEmitter(arena, h.core, h.vm, h.rt(), "quine:goal2", *r1Ast2, pA);
  ASSERT_TRUE(emit2.ok) << emit2.error;
  ASSERT_TRUE(emit2.head.has_value());
  const CellRef head2 = *emit2.head;
  std::ignore         = h.rt().drainPendingRegisters();
  EXPECT_EQ(h.rt().registration(head2), "committed");
  EXPECT_TRUE(h.rt().validate(head2).ok);
  const auto snap2 = snapshotFragment(arena, h.core, h.vm, h.rt(), head2);

  // Gen 3
  auto r1Ast3 = parseSourceToR1(arena, h.core, sComp);
  ASSERT_TRUE(r1Ast3.has_value()) << r1Ast3.error();
  auto check3 =
      runInlangChecker(arena, h.core, h.vm, h.rt(), *r1Ast3, pA, true);
  ASSERT_TRUE(check3.ok) << check3.error;
  auto emit3 =
      runInlangEmitter(arena, h.core, h.vm, h.rt(), "quine:goal3", *r1Ast3, pA);
  ASSERT_TRUE(emit3.ok) << emit3.error;
  ASSERT_TRUE(emit3.head.has_value());
  const CellRef head3 = *emit3.head;
  std::ignore         = h.rt().drainPendingRegisters();
  EXPECT_EQ(h.rt().registration(head3), "committed");
  EXPECT_TRUE(h.rt().validate(head3).ok);
  const auto snap3 = snapshotFragment(arena, h.core, h.vm, h.rt(), head3);

  // Full graph-isomorphism assertion (opKinds, wings, tuples, refs, descriptor)
  expectFragmentsIsomorphic(snap2, snap3, "GoalComparisonConjunction");
  EXPECT_EQ(snap2.resultType, "Int");

  // Behavioral verification across all 3 generations: succeeding path yields
  // right operand 100 (Int64); failing paths set produced == false.
  for (const CellRef head : {head1, head2, head3}) {
    const auto okOut =
        h.rt().runFragment(head, {std::int64_t{5}, std::int64_t{50}});
    EXPECT_TRUE(okOut.produced);
    ASSERT_TRUE(okOut.result.has_value());
    ASSERT_TRUE(std::holds_alternative<std::int64_t>(*okOut.result));
    EXPECT_EQ(std::get<std::int64_t>(*okOut.result), 100);

    const auto failLeft =
        h.rt().runFragment(head, {std::int64_t{0}, std::int64_t{50}});
    EXPECT_FALSE(failLeft.produced);

    const auto failRight =
        h.rt().runFragment(head, {std::int64_t{5}, std::int64_t{100}});
    EXPECT_FALSE(failRight.produced);

    const auto failBoth =
        h.rt().runFragment(head, {std::int64_t{-3}, std::int64_t{200}});
    EXPECT_FALSE(failBoth.produced);
  }
}

TEST(VAgentMetacircularQuineTest, FullStage7ToStage5MetacircularQuineFixpoint) {
  // -------------------------------------------------------------------------
  // Extract real multi-function S_comp slice directly from the stdlib .vagent
  // compiler modules on disk (parser, exprparse, expand, checker,
  // expr_emitter).
  // -------------------------------------------------------------------------
  const std::vector<CompilerSliceItem> sliceSpec = {
      {
          .moduleFile            = "parser",
          .modulePath            = "std:compiler:parser",
          .defName               = "scan_identifier",
          .verifyAgainstDriverI1 = true,
          .vectors =
              {
                  {{std::string{"operator_precedence(x)"}},
                   true,
                   CellValue{std::string{"operator_precedence"}}},
                  {{std::string{"!not_ident"}},
                   true,
                   CellValue{std::string{""}}},
              },
      },
      {
          .moduleFile            = "parser",
          .modulePath            = "std:compiler:parser",
          .defName               = "is_unary_operator",
          .verifyAgainstDriverI1 = true,
          .vectors =
              {
                  {{std::string{"-"}}, true, CellValue{std::string{"-"}}},
                  {{std::string{"!"}}, true, CellValue{std::string{"!"}}},
                  {{std::string{"not"}}, true, CellValue{std::string{"not"}}},
                  {{std::string{"+"}}, false, std::nullopt},
              },
          .inferredType = "Str",
      },
      {
          .moduleFile            = "parser",
          .modulePath            = "std:compiler:parser",
          .defName               = "line_next",
          .verifyAgainstDriverI1 = true,
          .vectors =
              {
                  {{std::int64_t{10}, std::int64_t{5}, std::int64_t{100}},
                   true,
                   CellValue{std::int64_t{16}}},
                  {{std::int64_t{95}, std::int64_t{8}, std::int64_t{100}},
                   true,
                   CellValue{std::int64_t{100}}},
              },
      },
      {
          .moduleFile            = "exprparse",
          .modulePath            = "std:compiler:exprparse",
          .defName               = "line_at",
          .verifyAgainstDriverI1 = true,
          .vectors =
              {
                  {{std::string{"Ident\tfoo\nPlus\t+\n"}, std::int64_t{0},
                    std::int64_t{17}},
                   true,
                   CellValue{std::string{"Ident\tfoo"}}},
                  {{std::string{"Ident\tfoo\nPlus\t+\n"}, std::int64_t{10},
                    std::int64_t{17}},
                   true,
                   CellValue{std::string{"Plus\t+"}}},
                  {{std::string{"Ident\tfoo\n"}, std::int64_t{10},
                    std::int64_t{10}},
                   true,
                   CellValue{std::string{""}}},
              },
      },
      {
          .moduleFile            = "exprparse",
          .modulePath            = "std:compiler:exprparse",
          .defName               = "kind_of",
          .verifyAgainstDriverI1 = true,
          .vectors =
              {
                  {{std::string{"Ident\tfoo"}},
                   true,
                   CellValue{std::string{"Ident"}}},
                  {{std::string{"Newline\t"}},
                   true,
                   CellValue{std::string{"Newline"}}},
                  {{std::string{""}}, true, CellValue{std::string{"EOF"}}},
              },
      },
      {
          .moduleFile            = "exprparse",
          .modulePath            = "std:compiler:exprparse",
          .defName               = "is_nonassoc",
          .verifyAgainstDriverI1 = true,
          .vectors =
              {
                  {{std::int64_t{2}}, true, CellValue{std::int64_t{2}}},
                  {{std::int64_t{8}}, true, CellValue{std::int64_t{8}}},
                  {{std::int64_t{9}}, true, CellValue{std::int64_t{9}}},
                  {{std::int64_t{10}}, false, std::nullopt},
              },
          .inferredType = "Int",
      },
      {
          .moduleFile            = "exprparse",
          .modulePath            = "std:compiler:exprparse",
          .defName               = "bin_tag",
          .verifyAgainstDriverI1 = true,
          .vectors =
              {
                  {{std::string{"Assign"}, std::string{":="}},
                   true,
                   CellValue{std::string{"assign"}}},
                  {{std::string{"To"}, std::string{"to"}},
                   true,
                   CellValue{std::string{"range"}}},
                  {{std::string{"DotDot"}, std::string{".."}},
                   true,
                   CellValue{std::string{"range"}}},
                  {{std::string{"Plus"}, std::string{"+"}},
                   true,
                   CellValue{std::string{"binary"}}},
              },
      },
      {
          .moduleFile            = "exprparse",
          .modulePath            = "std:compiler:exprparse",
          .defName               = "decode_escape",
          .verifyAgainstDriverI1 = true,
          .vectors =
              {
                  {{std::string{"n"}}, true, CellValue{std::string{"\n"}}},
                  {{std::string{"t"}}, true, CellValue{std::string{"\t"}}},
                  {{std::string{"\""}}, true, CellValue{std::string{"\""}}},
                  {{std::string{"x"}}, false, std::nullopt},
              },
      },
      {
          .moduleFile            = "expand",
          .modulePath            = "std:compiler:expand",
          .defName               = "parse_path_head",
          .verifyAgainstDriverI1 = false,
          .vectors =
              {
                  {{std::string{"d.values"}},
                   true,
                   CellValue{std::string{"d.values"}}},
                  {{std::string{"d.spin"}},
                   true,
                   CellValue{std::string{"d.spin"}}},
                  {{std::string{"d.custom"}},
                   true,
                   CellValue{std::string{"d.custom"}}},
              },
      },
      {
          .moduleFile            = "checker",
          .modulePath            = "std:compiler:checker",
          .defName               = "is_reserved_param",
          .verifyAgainstDriverI1 = false,
          .vectors =
              {
                  {{std::string{"result"}},
                   true,
                   CellValue{std::string{"result"}}},
                  {{std::string{"produced"}},
                   true,
                   CellValue{std::string{"produced"}}},
                  {{std::string{"arity"}},
                   true,
                   CellValue{std::string{"arity"}}},
                  {{std::string{"tok"}}, false, std::nullopt},
              },
          .inferredType = "Str",
      },
      {
          .moduleFile            = "stream_checker",
          .modulePath            = "std:compiler:stream_checker",
          .defName               = "bracket_slot",
          .verifyAgainstDriverI1 = false,
          .vectors =
              {
                  {{std::string{"OpenBrace"}},
                   true,
                   CellValue{std::int64_t{1}}},
                  {{std::string{"CloseParen"}},
                   true,
                   CellValue{std::int64_t{-2}}},
                  {{std::string{"Ident"}}, true, CellValue{std::int64_t{0}}},
              },
      },
      {
          .moduleFile            = "checker",
          .modulePath            = "std:compiler:checker",
          .defName               = "infer_ordered_type",
          .verifyAgainstDriverI1 = false,
          .vectors =
              {
                  {{std::string{"Int"}, std::string{"Int"}},
                   true,
                   CellValue{std::string{"Int"}}},
                  {{std::string{"Str"}, std::string{"Str"}},
                   true,
                   CellValue{std::string{"Str"}}},
                  {{std::string{"Int"}, std::string{"Str"}},
                   true,
                   CellValue{std::string{"type_error"}}},
                  {{std::string{"Bool"}, std::string{"Bool"}},
                   true,
                   CellValue{std::string{"type_error"}}},
              },
      },
      {
          .moduleFile            = "expr_emitter",
          .modulePath            = "std:compiler:expr_emitter",
          .defName               = "starts_with",
          .verifyAgainstDriverI1 = false,
          .vectors =
              {
                  {{std::string{"decl.fn"}, std::string{"decl."}},
                   true,
                   CellValue{std::int64_t{1}}},
                  {{std::string{"expr"}, std::string{"decl."}},
                   true,
                   CellValue{std::int64_t{0}}},
              },
      },
      {
          .moduleFile            = "expr_emitter",
          .modulePath            = "std:compiler:expr_emitter",
          .defName               = "cells_is_space",
          .verifyAgainstDriverI1 = false,
          .vectors =
              {
                  {{std::string{" "}}, true, CellValue{std::int64_t{1}}},
                  {{std::string{"\t"}}, true, CellValue{std::int64_t{1}}},
                  {{std::string{"\n"}}, true, CellValue{std::int64_t{1}}},
                  {{std::string{"a"}}, true, CellValue{std::int64_t{0}}},
              },
      },
  };

  std::vector<ExtractedDef> extractedDefs;
  extractedDefs.reserve(sliceSpec.size());
  std::string assembledModule =
      "module quine:scomp\n\nimport std:goal (tab, many, upto, any)\n\n"
      "agent QuineSlice {\n";
  for (const auto &item : sliceSpec) {
    auto def =
        extractDefFromStdlib(item.moduleFile, item.modulePath, item.defName);
    ASSERT_TRUE(def.has_value())
        << "Failed to extract " << item.defName << " from " << item.moduleFile;
    assembledModule += "  " + def->fullDefSource + "\n\n";
    extractedDefs.push_back(std::move(*def));
  }
  assembledModule += "}\n";

  // -------------------------------------------------------------------------
  // Step 1: Bootstrap Compile I_1 (C++ Stage 3 compiles Stage 7 + 6 + 5)
  // -------------------------------------------------------------------------
  StagedDriver driver;
  for (const char *stageMod : {"lexer", "parser", "exprparse"}) {
    const std::string src = readStdlibFile(stageMod);
    ASSERT_FALSE(src.empty()) << stageMod;
    auto modRes = driver.addModule(src);
    if (!modRes) {
      std::string detail;
      for (const auto &d : modRes.error()) detail += formatDiagnostic(d) + '\n';
      FAIL() << stageMod << ":\n" << detail;
    }
  }

  auto &ctx               = driver.context();
  auto &arena             = ctx.arena;
  auto &core              = ctx.core;
  auto &vm                = ctx.vm;
  const CellRef agentCell = arena.makeCell("quine_compiler_agent");
  auto binds = mintMetaBindSet(arena, core, core.home(), agentCell);
  ASSERT_TRUE(binds.has_value()) << binds.error();
  MetaRuntime meta(core, vm, *binds);

  // Verify Stage 7 full lexAll + parseAll + astProduct decl-skeleton pass over
  // both the real compiler.vagent stdlib module and the assembled S_comp slice.
  {
    const auto &dims = core.dims();
    const std::function<void(CellRef, int, std::vector<std::string> &)>
        walkDecls =
            [&](CellRef node, int depth, std::vector<std::string> &out) {
              const auto kind = arena.textOf(node);
              const bool keep = kind == "program" || kind == "import" ||
                                kind.starts_with("decl.");
              if (!keep) return;
              const auto name = arena.linked(node, dims.name, Posward);
              out.push_back(std::to_string(depth) + " " + kind + " " +
                            (name ? arena.textOf(*name) : std::string{}));
              for (auto child = arena.linked(node, dims.grab, Posward); child;
                   child      = arena.linked(*child, dims.step, Posward)) {
                walkDecls(*child, depth + 1, out);
              }
            };

    for (const auto &[label, modSrc] :
         std::vector<std::pair<std::string, std::string>>{
             {"stdlib/compiler.vagent", readStdlibFile("compiler")},
             {"assembled S_comp", assembledModule},
         }) {
      SCOPED_TRACE(label);
      ASSERT_FALSE(modSrc.empty());
      const auto toks = driver.lexAll(modSrc);
      ASSERT_TRUE(toks.has_value()) << toks.error().detail;
      const auto parsed = driver.parseAll(*toks);
      ASSERT_TRUE(parsed.has_value()) << parsed.error().detail;
      const auto inlangAst = driver.astProduct(*parsed);
      ASSERT_TRUE(inlangAst.has_value()) << inlangAst.error();
      const auto cppAst = parseProgramToR1(arena, core, modSrc);
      ASSERT_TRUE(cppAst.has_value()) << cppAst.error();

      std::vector<std::string> got, want;
      walkDecls(*inlangAst, 0, got);
      walkDecls(*cppAst, 0, want);
      EXPECT_EQ(got, want);
    }
  }

  // Bootstrap-lower Stage 6 (checker.vagent) and Stage 5 (expr_emitter.vagent)
  // into I_1 at marks == 0 so dimensions and compiler modules are resident.
  {
    const auto bootToks = driver.lexAll("1 + 2");
    ASSERT_TRUE(bootToks.has_value()) << bootToks.error().detail;
    const auto bootR1 = driver.exprCells(*bootToks);
    ASSERT_TRUE(bootR1.has_value()) << bootR1.error();
    const auto bootChk =
        runInlangChecker(arena, core, vm, meta, *bootR1, std::nullopt, true);
    ASSERT_TRUE(bootChk.ok) << bootChk.error;
    const auto bootEmit = runInlangEmitter(
        arena, core, vm, meta, "quine:boot_probe", *bootR1, std::nullopt);
    ASSERT_TRUE(bootEmit.ok) << bootEmit.error;
    ASSERT_TRUE(bootEmit.head.has_value());
    std::ignore = meta.drainPendingRegisters();
    EXPECT_EQ(meta.registration(*bootEmit.head), "committed");
  }

  // Helper running one complete self-compilation turn:
  //   Stage 7 (lexer.vagent + exprparse.vagent)
  //   -> Stage 6 (checker.vagent)
  //   -> Stage 5 (expr_emitter.vagent, deferred under turn mark)
  //   -> registerAll + drainPendingRegisters
  struct CompiledGeneration {
    std::vector<CellRef> heads;
    std::vector<FragmentStructure> snapshots;
    std::size_t totalAstNodes{0};
    std::size_t totalEmittedOps{0};
    std::size_t cellsSpent{0};
  };

  const auto compileGeneration =
      [&](std::string_view genTag,
          std::uint32_t d6TurnCellAllowance) -> CompiledGeneration {
    CompiledGeneration gen;
    const std::size_t startCells = arena.liveCells();
    // D6 Arena Discipline: explicitly size this compile turn's maxCells grant.
    const auto turnMaxCells =
        static_cast<std::uint32_t>(startCells + d6TurnCellAllowance);
    std::ignore = arena.setCellCeiling(turnMaxCells);

    // Phase A: Stage 7 (lexAll + exprCells) + Stage 6 (checker.vagent)
    struct PreparedDef {
      CellRef r1Root{noCell};
      std::optional<CellRef> paramChain;
      std::string label;
    };
    std::vector<PreparedDef> prepared;
    prepared.reserve(extractedDefs.size());

    for (std::size_t i = 0; i < extractedDefs.size(); ++i) {
      const auto &def = extractedDefs[i];
      SCOPED_TRACE(std::format("{}:{}", genTag, def.name));

      // Stage 7 Lex (lexer.vagent)
      const auto toks = driver.lexAll(def.bodyExpr);
      EXPECT_TRUE(toks.has_value()) << (toks ? "" : toks.error().detail);
      if (!toks) return gen;

      // Stage 7 ExprParse (exprparse.vagent)
      const auto r1Root = driver.exprCells(*toks);
      EXPECT_TRUE(r1Root.has_value()) << (r1Root ? "" : r1Root.error());
      if (!r1Root) return gen;
      gen.totalAstNodes += countR1Nodes(arena, core, *r1Root);

      const CellRef pChain = buildParamChain(arena, core, def.params);
      const std::optional<CellRef> pOpt =
          pChain == noCell ? std::nullopt : std::optional<CellRef>{pChain};

      // Stage 6 Check (checker.vagent)
      const auto chk =
          runInlangChecker(arena, core, vm, meta, *r1Root, pOpt, true);
      EXPECT_TRUE(chk.ok) << chk.error;
      EXPECT_TRUE(chk.pure);
      EXPECT_TRUE(chk.closed);
      EXPECT_EQ(chk.arity, def.params.size());
      EXPECT_EQ(chk.resultType, def.returnType.empty()
                                    ? sliceSpec[i].inferredType
                                    : def.returnType);

      prepared.push_back(PreparedDef{
          .r1Root     = *r1Root,
          .paramChain = pOpt,
          .label      = std::format("quine:{}:{}", genTag, def.name),
      });
    }

    // Phase B: Stage 5 Emit (expr_emitter.vagent) under a turn mark so every
    // head queues on +d.pending-reg for atomic turn-end registration.
    const auto turnMark = arena.mark();
    for (const auto &p : prepared) {
      SCOPED_TRACE(p.label);
      const auto emitRes = runInlangEmitter(arena, core, vm, meta, p.label,
                                            p.r1Root, p.paramChain);
      EXPECT_TRUE(emitRes.ok) << emitRes.error;
      EXPECT_TRUE(emitRes.head.has_value());
      if (!emitRes.ok || !emitRes.head) {
        zigzag::expectMarkOrder(arena.discard(turnMark));
        return gen;
      }
      EXPECT_EQ(meta.registration(*emitRes.head), "pending");
      gen.heads.push_back(*emitRes.head);
    }

    // Commit turn mark (keep arena writes), then verify registerAll is
    // idempotent over the already-"pending" heads queued by seal_frag() under
    // turnMark before drainPendingRegisters() commits the whole batch
    // atomically.
    zigzag::expectMarkOrder(arena.discard(turnMark));
    const auto regAll = meta.registerAll(gen.heads);
    EXPECT_TRUE(regAll.has_value()) << (regAll ? "" : regAll.error());
    const std::size_t drained = meta.drainPendingRegisters();
    EXPECT_EQ(drained, gen.heads.size());

    gen.snapshots.reserve(gen.heads.size());
    for (std::size_t i = 0; i < gen.heads.size(); ++i) {
      const CellRef head = gen.heads[i];
      EXPECT_EQ(meta.registration(head), "committed");
      EXPECT_TRUE(meta.kindRegistered(head));
      const auto val = meta.validate(head);
      EXPECT_TRUE(val.ok) << prepared[i].label << ": " << val.detail;
      EXPECT_EQ(meta.codeNamed(prepared[i].label),
                std::optional<CellRef>{head});

      auto snap = snapshotFragment(arena, core, vm, meta, head);
      gen.totalEmittedOps += snap.opKinds.size();
      gen.snapshots.push_back(std::move(snap));
    }

    gen.cellsSpent = arena.liveCells() - startCells;
    EXPECT_LE(arena.liveCells(), turnMaxCells)
        << "D6 arena budget exceeded in " << genTag;
    return gen;
  };

  // Explicit D6 arena cell grant per self-compilation turn (covers R1 AST,
  // checker temporaries, emitter builder cells, and emitted op graphs).
  constexpr std::uint32_t kD6TurnCellGrant = 1'500'000;

  // -------------------------------------------------------------------------
  // Step 2: Self-Compile 1 -> Image I_2
  // -------------------------------------------------------------------------
  const auto gen2 = compileGeneration("gen2", kD6TurnCellGrant);
  ASSERT_EQ(gen2.heads.size(), sliceSpec.size());
  ASSERT_EQ(gen2.snapshots.size(), sliceSpec.size());
  EXPECT_GT(gen2.totalAstNodes, 100u);
  EXPECT_GT(gen2.totalEmittedOps, 100u);
  EXPECT_GT(gen2.cellsSpent, 0u);
  EXPECT_LT(gen2.cellsSpent, kD6TurnCellGrant);

  // Execute every head in I_2 on real S_comp inputs (including live token
  // lines produced by driver.lexAll on S_comp itself!) and verify exact parity
  // against I_1's bootstrap-compiled defs via driver.invoke.
  {
    const auto liveTokens = driver.lexAll(extractedDefs.front().bodyExpr);
    ASSERT_TRUE(liveTokens.has_value()) << liveTokens.error().detail;
    ASSERT_FALSE(liveTokens->empty());

    // Drive I_2's own line_at + kind_of + line_next helpers to walk the live
    // serialized token stream produced by lexing S_comp itself.
    std::size_t lineAtIdx   = sliceSpec.size();
    std::size_t kindOfIdx   = sliceSpec.size();
    std::size_t lineNextIdx = sliceSpec.size();
    for (std::size_t i = 0; i < sliceSpec.size(); ++i) {
      if (sliceSpec[i].defName == "line_at") lineAtIdx = i;
      if (sliceSpec[i].defName == "kind_of") kindOfIdx = i;
      if (sliceSpec[i].defName == "line_next") lineNextIdx = i;
    }
    ASSERT_LT(lineAtIdx, sliceSpec.size());
    ASSERT_LT(kindOfIdx, sliceSpec.size());
    ASSERT_LT(lineNextIdx, sliceSpec.size());

    std::string serializedStream;
    const std::size_t tokenCount =
        std::min<std::size_t>(liveTokens->size(), 12u);
    for (std::size_t t = 0; t < tokenCount; ++t) {
      const auto &tok = (*liveTokens)[t];
      serializedStream += tok.kind + "\t" +
                          (tok.kind == "Newline" ? std::string{} : tok.text) +
                          "\n";
    }
    std::int64_t cursorPos = 0;
    const auto streamLen   = static_cast<std::int64_t>(serializedStream.size());
    for (std::size_t t = 0; t < tokenCount; ++t) {
      const auto lOut = meta.runFragment(
          gen2.heads[lineAtIdx], {serializedStream, cursorPos, streamLen});
      ASSERT_TRUE(lOut.produced && lOut.result.has_value());
      const auto line = std::get<std::string>(*lOut.result);

      const auto kOut = meta.runFragment(gen2.heads[kindOfIdx], {line});
      ASSERT_TRUE(kOut.produced && kOut.result.has_value());
      EXPECT_EQ(*kOut.result, CellValue{(*liveTokens)[t].kind});

      const auto nOut = meta.runFragment(
          gen2.heads[lineNextIdx],
          {cursorPos, static_cast<std::int64_t>(line.size()), streamLen});
      ASSERT_TRUE(nOut.produced && nOut.result.has_value());
      cursorPos = std::get<std::int64_t>(*nOut.result);
    }
    EXPECT_EQ(cursorPos, streamLen);

    // Strict variant + value equality across I_1, I_2, and the expected
    // vectors; a classifier that does not match fails in all of them.
    const auto expectEmittedValueMatches = [&](const CellValue &actual,
                                               const CellValue &expected) {
      EXPECT_EQ(actual, expected);
    };

    // Run every head in I_2 against its full test matrix & compare against I_1.
    for (std::size_t i = 0; i < sliceSpec.size(); ++i) {
      SCOPED_TRACE("I_2 exec: " + sliceSpec[i].defName);
      for (const auto &vec : sliceSpec[i].vectors) {
        const auto out2 = meta.runFragment(gen2.heads[i], vec.args);
        EXPECT_EQ(out2.produced, vec.expectProduced);
        if (vec.expectProduced && vec.expectedResult) {
          ASSERT_TRUE(out2.result.has_value());
          expectEmittedValueMatches(*out2.result, *vec.expectedResult);
        }
        if (sliceSpec[i].verifyAgainstDriverI1) {
          const auto out1 = driver.invoke(sliceSpec[i].modulePath,
                                          sliceSpec[i].defName, vec.args);
          if (!vec.expectProduced) {
            EXPECT_EQ(out1.refusal, StageInvoke::Refusal::SoftFail)
                << out1.detail;
            continue;
          }
          EXPECT_EQ(out1.refusal, StageInvoke::Refusal::None) << out1.detail;
          ASSERT_TRUE(out1.result.has_value());
          ASSERT_TRUE(out2.result.has_value());
          expectEmittedValueMatches(*out2.result, *out1.result);
        }
      }
    }
  }

  // -------------------------------------------------------------------------
  // Step 3: Self-Compile 2 -> Image I_3 (next turn)
  // -------------------------------------------------------------------------
  const auto gen3 = compileGeneration("gen3", kD6TurnCellGrant);
  ASSERT_EQ(gen3.heads.size(), gen2.heads.size());
  ASSERT_EQ(gen3.snapshots.size(), gen2.snapshots.size());
  EXPECT_EQ(gen3.totalAstNodes, gen2.totalAstNodes);
  EXPECT_EQ(gen3.totalEmittedOps, gen2.totalEmittedOps);
  EXPECT_LT(gen3.cellsSpent, kD6TurnCellGrant);

  // -------------------------------------------------------------------------
  // Terminal Fixpoint Assertion: Full Graph Isomorphism I_2 ≅ I_3
  // -------------------------------------------------------------------------
  for (std::size_t i = 0; i < sliceSpec.size(); ++i) {
    const auto &item = sliceSpec[i];
    expectFragmentsIsomorphic(gen2.snapshots[i], gen3.snapshots[i],
                              item.defName);
    EXPECT_EQ(meta.registration(gen2.heads[i]), "committed");
    EXPECT_EQ(meta.registration(gen3.heads[i]), "committed");
    EXPECT_TRUE(meta.validate(gen2.heads[i]).ok);
    EXPECT_TRUE(meta.validate(gen3.heads[i]).ok);

    // Identical execution results under runFragment(h_2, args) vs
    // runFragment(h_3, args) — strict native variant + value equality.
    for (const auto &vec : item.vectors) {
      const auto out2 = meta.runFragment(gen2.heads[i], vec.args);
      const auto out3 = meta.runFragment(gen3.heads[i], vec.args);
      EXPECT_EQ(out2.produced, out3.produced) << item.defName;
      EXPECT_EQ(out2.result, out3.result) << item.defName;
      if (vec.expectProduced && vec.expectedResult) {
        ASSERT_TRUE(out2.result.has_value()) << item.defName;
        ASSERT_TRUE(out3.result.has_value()) << item.defName;
        EXPECT_EQ(*out2.result, *out3.result) << item.defName;
        EXPECT_EQ(*out3.result, *vec.expectedResult) << item.defName;
      }
    }
  }
}

TEST(VAgentMetacircularQuineTest, MetacircularQuineSurvivesP16TurnBoundary) {
  // Representative S_comp subset spanning scan (tab/upto), match, if/else,
  // let, str_slice/str_len, and conjunction/disjunction.
  const std::vector<CompilerSliceItem> subset = {
      {
          .moduleFile = "parser",
          .modulePath = "std:compiler:parser",
          .defName    = "scan_identifier",
          .vectors =
              {
                  {{std::string{"scan_identifier(s)"}},
                   true,
                   CellValue{std::string{"scan_identifier"}}},
                  {{std::string{"!bad"}}, true, CellValue{std::string{""}}},
              },
      },
      {
          .moduleFile = "exprparse",
          .modulePath = "std:compiler:exprparse",
          .defName    = "kind_of",
          .vectors =
              {
                  {{std::string{"Ident\tfoo"}},
                   true,
                   CellValue{std::string{"Ident"}}},
                  {{std::string{""}}, true, CellValue{std::string{"EOF"}}},
              },
      },
      {
          .moduleFile = "exprparse",
          .modulePath = "std:compiler:exprparse",
          .defName    = "line_at",
          .vectors =
              {
                  {{std::string{"Ident\tfoo\nPlus\t+\n"}, std::int64_t{0},
                    std::int64_t{17}},
                   true,
                   CellValue{std::string{"Ident\tfoo"}}},
                  {{std::string{"Ident\tfoo\n"}, std::int64_t{10},
                    std::int64_t{10}},
                   true,
                   CellValue{std::string{""}}},
              },
      },
      {
          .moduleFile = "exprparse",
          .modulePath = "std:compiler:exprparse",
          .defName    = "decode_escape",
          .vectors =
              {
                  {{std::string{"t"}}, true, CellValue{std::string{"\t"}}},
                  {{std::string{"z"}}, false, std::nullopt},
              },
      },
      {
          .moduleFile = "stream_checker",
          .modulePath = "std:compiler:stream_checker",
          .defName    = "bracket_slot",
          .vectors =
              {
                  {{std::string{"OpenBrace"}},
                   true,
                   CellValue{std::int64_t{1}}},
                  {{std::string{"CloseParen"}},
                   true,
                   CellValue{std::int64_t{-2}}},
                  {{std::string{"Ident"}}, true, CellValue{std::int64_t{0}}},
              },
      },
      {
          .moduleFile = "expr_emitter",
          .modulePath = "std:compiler:expr_emitter",
          .defName    = "starts_with",
          .vectors =
              {
                  {{std::string{"decl.fn"}, std::string{"decl."}},
                   true,
                   CellValue{std::int64_t{1}}},
                  {{std::string{"expr"}, std::string{"decl."}},
                   true,
                   CellValue{std::int64_t{0}}},
              },
      },
  };

  // Produce Stage-7 R1 ASTs using the real in-language lexer + exprparse.
  StagedDriver driver;
  for (const char *stageMod : {"lexer", "exprparse"}) {
    auto modRes = driver.addModule(readStdlibFile(stageMod));
    ASSERT_TRUE(modRes.has_value()) << stageMod;
  }

  std::vector<ExtractedDef> defs;
  std::vector<CellRef> stage7Roots;
  for (const auto &item : subset) {
    auto def =
        extractDefFromStdlib(item.moduleFile, item.modulePath, item.defName);
    ASSERT_TRUE(def.has_value()) << item.defName;
    const auto toks = driver.lexAll(def->bodyExpr);
    ASSERT_TRUE(toks.has_value()) << toks.error().detail;
    const auto r1 = driver.exprCells(*toks);
    ASSERT_TRUE(r1.has_value()) << r1.error();
    defs.push_back(std::move(*def));
    stage7Roots.push_back(*r1);
  }

  // Turn 1 (Pre-P16): compile I_2 into a Store-backed P16 session.
  P16ProgramImage img;
  buildP16ProgramImage(img);
  auto s0 = makeP16Session(img);

  std::vector<CellRef> gen2Heads;
  std::vector<FragmentStructure> snap2PreP16;
  for (std::size_t i = 0; i < defs.size(); ++i) {
    const CellRef clonedR1 =
        cloneR1Subgraph(driver.context().arena, driver.context().core,
                        stage7Roots[i], s0.arena(), s0.core());
    const CellRef pChain =
        buildParamChain(s0.arena(), s0.core(), defs[i].params);
    const std::optional<CellRef> pOpt =
        pChain == noCell ? std::nullopt : std::optional<CellRef>{pChain};

    const auto chk = runInlangChecker(s0.arena(), s0.core(), s0.vm(), s0.rt(),
                                      clonedR1, pOpt, true);
    ASSERT_TRUE(chk.ok) << defs[i].name << ": " << chk.error;

    const std::string label = "quine:p16:gen2:" + defs[i].name;
    const auto em = runInlangEmitter(s0.arena(), s0.core(), s0.vm(), s0.rt(),
                                     label, clonedR1, pOpt);
    ASSERT_TRUE(em.ok) << defs[i].name << ": " << em.error;
    ASSERT_TRUE(em.head.has_value());
    std::ignore = s0.rt().drainPendingRegisters();
    EXPECT_EQ(s0.rt().registration(*em.head), "committed");
    EXPECT_TRUE(s0.rt().validate(*em.head).ok);
    snap2PreP16.push_back(
        snapshotFragment(s0.arena(), s0.core(), s0.vm(), s0.rt(), *em.head));
    gen2Heads.push_back(*em.head);
  }
  const std::size_t preP16LiveCells = s0.arena().liveCells();

  // P16 Checkpoint Turn Boundary: promote + rebuildManifold + runGenesis.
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
  const auto turnEnd = ceremony->onFlaggedTurnEnd();
  ASSERT_TRUE(turnEnd.has_value()) << turnEnd.error();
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
  EXPECT_EQ(out1->registeredHeadsRehydrated, defs.size());
  EXPECT_EQ(out1->registeredHeadsDropped, 0U);
  EXPECT_TRUE(out1->faults.empty());

  // D6 invariant: P16 checkpoint reclaims Turn 1's dead AST & builder cells.
  EXPECT_LT(a1.liveCells(), preP16LiveCells);

  MetaRuntime meta1(co1, vm1, out1->binds);

  // Snapshot surviving persistent I_2 heads and compile fresh I_3 in Turn 2.
  for (std::size_t i = 0; i < defs.size(); ++i) {
    SCOPED_TRACE("Post-P16: " + defs[i].name);
    const auto resumed = meta1.codeNamed("quine:p16:gen2:" + defs[i].name);
    ASSERT_TRUE(resumed.has_value());
    EXPECT_FALSE(zigzag::isEphemeral(*resumed));
    EXPECT_EQ(meta1.registration(*resumed), "committed");
    const auto val2 = meta1.validate(*resumed);
    EXPECT_TRUE(val2.ok) << val2.detail;

    const auto snap2Post = snapshotFragment(a1, co1, vm1, meta1, *resumed);
    expectFragmentsIsomorphic(snap2PreP16[i], snap2Post,
                              defs[i].name + " (pre vs post P16)");

    // Self-compile I_3 in the post-P16 turn from Stage-7 R1 AST.
    const CellRef clonedR1 = cloneR1Subgraph(
        driver.context().arena, driver.context().core, stage7Roots[i], a1, co1);
    const CellRef pChain = buildParamChain(a1, co1, defs[i].params);
    const std::optional<CellRef> pOpt =
        pChain == noCell ? std::nullopt : std::optional<CellRef>{pChain};

    const auto chk3 =
        runInlangChecker(a1, co1, vm1, meta1, clonedR1, pOpt, true);
    ASSERT_TRUE(chk3.ok) << chk3.error;

    const auto em3 = runInlangEmitter(
        a1, co1, vm1, meta1, "quine:p16:gen3:" + defs[i].name, clonedR1, pOpt);
    ASSERT_TRUE(em3.ok) << em3.error;
    ASSERT_TRUE(em3.head.has_value());
    std::ignore = meta1.drainPendingRegisters();
    EXPECT_EQ(meta1.registration(*em3.head), "committed");
    EXPECT_TRUE(meta1.validate(*em3.head).ok);

    const auto snap3 = snapshotFragment(a1, co1, vm1, meta1, *em3.head);
    expectFragmentsIsomorphic(snap2Post, snap3,
                              defs[i].name + " (post-P16 I_2 vs I_3)");

    // Behavioral equivalence between persistent I_2 and fresh I_3.
    for (const auto &vec : subset[i].vectors) {
      const auto r2 = meta1.runFragment(*resumed, vec.args);
      const auto r3 = meta1.runFragment(*em3.head, vec.args);
      EXPECT_EQ(r2.produced, vec.expectProduced);
      EXPECT_EQ(r3.produced, vec.expectProduced);
      EXPECT_EQ(r2.result, r3.result);
      if (vec.expectProduced && vec.expectedResult) {
        ASSERT_TRUE(r2.result.has_value());
        EXPECT_EQ(*r2.result, *vec.expectedResult);
      }
    }
  }
}

// ---------------------------------------------------------------------------
// R1 Program-Tree Standalone-Leaf Discovery (Zero Host-Side Source Slicing)
// ---------------------------------------------------------------------------

struct DiscoveredR1Def {
  std::string modulePath;
  std::string name;
  std::vector<std::pair<std::string, std::string>> params;
  std::string returnType;
  CellRef bodyRoot{noCell};

  std::string qualifiedKey() const { return modulePath + ":" + name; }
};

bool isScalarLeafType(std::string_view t) {
  return t == "Str" || t == "Int" || t == "Float";
}

bool isStandaloneLeafExprR1(const ArenaManifold &arena, const VortexCore &core,
                            CellRef node,
                            const std::unordered_set<std::string> &agentFields,
                            const std::unordered_set<std::string> &agentDefs) {
  if (node == noCell || !arena.contains(node)) return false;
  const auto &dims      = core.dims();
  const std::string tag = arena.textOf(node);

  static const std::unordered_set<std::string_view> kDisallowedKinds = {
      "assign",    "field",     "safenav",      "emit",        "return",
      "while",     "for",       "for.believes", "spawn",       "tell",
      "untell",    "believe",   "forget",       "revise",      "adopt",
      "achieve",   "ask",       "await.term",   "await.event", "drop",
      "install",   "uninstall", "mount",        "unmount",     "stop",
      "terminate", "yield",     "consume",      "fail",        "static",
      "splice",    "code",      "error",
  };
  if (kDisallowedKinds.contains(tag)) return false;

  if (tag == "ident") {
    const auto nameCell = arena.linked(node, dims.name, Posward);
    const std::string n = nameCell ? arena.textOf(*nameCell) : std::string{};
    if (agentFields.contains(n) || n == "self" || n == "agent_cell") {
      return false;
    }
  } else if (tag == "call") {
    const auto callee = arena.linked(node, dims.grab, Posward);
    if (!callee || arena.textOf(*callee) != "ident") return false;
    const auto calleeNameCell = arena.linked(*callee, dims.name, Posward);
    const std::string calleeName =
        calleeNameCell ? arena.textOf(*calleeNameCell) : std::string{};
    if (calleeName.empty() || agentDefs.contains(calleeName)) return false;
  }

  for (const CellRef rec : zigzag::rankAfter(
           arena, node, core.findDimension(kRecordKeyDimName).value())) {
    const std::string rk = arena.textOf(rec);
    if (rk == "guard" || rk == "initializer" || rk == "deadline") {
      if (const auto sub = arena.linked(rec, dims.values, Posward)) {
        if (!isStandaloneLeafExprR1(arena, core, *sub, agentFields,
                                    agentDefs)) {
          return false;
        }
      }
    }
  }

  for (auto child = arena.linked(node, dims.grab, Posward);
       child && arena.contains(*child);
       child = arena.linked(*child, dims.step, Posward)) {
    if (!isStandaloneLeafExprR1(arena, core, *child, agentFields, agentDefs)) {
      return false;
    }
  }
  return true;
}

std::vector<DiscoveredR1Def> discoverStandaloneLeafDefsFromProgramR1(
    const ArenaManifold &arena, const VortexCore &core, CellRef programRoot) {
  std::vector<DiscoveredR1Def> out;
  const auto &dims    = core.dims();
  const auto modNameC = arena.linked(programRoot, dims.name, Posward);
  const std::string modPath =
      modNameC ? arena.textOf(*modNameC) : std::string{};

  for (auto top = arena.linked(programRoot, dims.grab, Posward);
       top && arena.contains(*top);
       top = arena.linked(*top, dims.step, Posward)) {
    if (arena.textOf(*top) != "decl.agent") continue;

    std::unordered_set<std::string> agentFields;
    std::unordered_set<std::string> agentDefs;
    for (auto mem = arena.linked(*top, dims.grab, Posward);
         mem && arena.contains(*mem);
         mem = arena.linked(*mem, dims.step, Posward)) {
      const std::string mk = arena.textOf(*mem);
      const auto nCell     = arena.linked(*mem, dims.name, Posward);
      if (!nCell) continue;
      if (mk == "decl.field") {
        agentFields.insert(arena.textOf(*nCell));
      } else if (mk == "decl.fn" || mk == "decl.answer") {
        agentDefs.insert(arena.textOf(*nCell));
      }
    }

    for (auto mem = arena.linked(*top, dims.grab, Posward);
         mem && arena.contains(*mem);
         mem = arena.linked(*mem, dims.step, Posward)) {
      if (arena.textOf(*mem) != "decl.fn") continue;
      const auto nameCell = arena.linked(*mem, dims.name, Posward);
      if (!nameCell) continue;
      const std::string fnName = arena.textOf(*nameCell);

      // A def that declares no result type leaves it to inference; the
      // checker pass keeps it only when it infers a scalar leaf type.
      const auto retCell = arena.linked(*mem, dims.values, Posward);
      const std::string retType =
          retCell ? arena.textOf(*retCell) : std::string{};
      if (!retType.empty() && !isScalarLeafType(retType)) continue;

      std::vector<std::pair<std::string, std::string>> params;
      CellRef bodyRoot     = noCell;
      bool allParamsScalar = true;
      for (auto child = arena.linked(*mem, dims.grab, Posward);
           child && arena.contains(*child);
           child = arena.linked(*child, dims.step, Posward)) {
        const std::string ck = arena.textOf(*child);
        if (ck == "param") {
          const auto pNameC = arena.linked(*child, dims.name, Posward);
          const auto pTypeC = arena.linked(*child, dims.values, Posward);
          const std::string pName =
              pNameC ? arena.textOf(*pNameC) : std::string{};
          const std::string pType =
              pTypeC ? arena.textOf(*pTypeC) : std::string{};
          if (pName.empty() || !isScalarLeafType(pType)) {
            allParamsScalar = false;
            break;
          }
          params.emplace_back(pName, pType);
        } else if (ck != "contract") {
          bodyRoot = *child;
        }
      }

      if (!allParamsScalar || params.empty() || bodyRoot == noCell) continue;
      if (!isStandaloneLeafExprR1(arena, core, bodyRoot, agentFields,
                                  agentDefs)) {
        continue;
      }

      out.push_back(DiscoveredR1Def{
          .modulePath = modPath,
          .name       = fnName,
          .params     = std::move(params),
          .returnType = retType,
          .bodyRoot   = bodyRoot,
      });
    }
  }
  return out;
}

TEST(VAgentMetacircularQuineTest, FullModuleSelfHostingQuineViaProgramCells) {
  // -------------------------------------------------------------------------
  // Step 1: Bootstrap I_1 (C++ Stage 3 compiles Stage 7 frontend modules)
  // -------------------------------------------------------------------------
  StagedDriver driver;
  for (const char *stageMod :
       {"ast", "lexer", "parser", "expand", "exprparse"}) {
    const std::string src = readStdlibFile(stageMod);
    ASSERT_FALSE(src.empty()) << stageMod;
    auto modRes = driver.addModule(src);
    if (!modRes) {
      std::string detail;
      for (const auto &d : modRes.error()) detail += formatDiagnostic(d) + '\n';
      FAIL() << stageMod << ":\n" << detail;
    }
  }

  auto &ctx               = driver.context();
  auto &arena             = ctx.arena;
  auto &core              = ctx.core;
  auto &vm                = ctx.vm;
  const CellRef agentCell = arena.makeCell("quine_full_module_agent");
  auto binds = mintMetaBindSet(arena, core, core.home(), agentCell);
  ASSERT_TRUE(binds.has_value()) << binds.error();
  // Large real compiler match tables (e.g. 86-arm ast:kind_tag_id and 69-arm
  // lexer:is_keyword) exceed the 512-op default registration cap, so raise it
  // explicitly for full-module self-compilation.
  binds->limits.maxRegisterOps = 4096;
  MetaRuntime meta(core, vm, *binds);

  // Bootstrap-lower Stage 6 (checker.vagent) and Stage 5 (expr_emitter.vagent)
  // once at marks == 0 so both compiler modules are resident in the shared
  // arena before the D6-budgeted self-compilation turns begin.
  {
    const auto bootToks = driver.lexAll("1 + 2");
    ASSERT_TRUE(bootToks.has_value()) << bootToks.error().detail;
    const auto bootR1 = driver.exprCells(*bootToks);
    ASSERT_TRUE(bootR1.has_value()) << bootR1.error();
    const auto bootChk =
        runInlangChecker(arena, core, vm, meta, *bootR1, std::nullopt, true);
    ASSERT_TRUE(bootChk.ok) << bootChk.error;
    const auto bootEmit = runInlangEmitter(
        arena, core, vm, meta, "quine:progcells:boot", *bootR1, std::nullopt);
    ASSERT_TRUE(bootEmit.ok) << bootEmit.error;
    ASSERT_TRUE(bootEmit.head.has_value());
    std::ignore = meta.drainPendingRegisters();
    EXPECT_EQ(meta.registration(*bootEmit.head), "committed");
  }

  // Feed entire live compiler .vagent module files directly into Stage 7's
  // StagedDriver::programCells(source) — zero host-side def-body extraction or
  // brace scanning.
  const std::vector<std::string> targetModules = {"ast", "lexer", "parser",
                                                  "expand"};
  std::vector<std::pair<std::string, std::string>> moduleSources;
  moduleSources.reserve(targetModules.size());
  for (const auto &modName : targetModules) {
    const std::string src = readStdlibFile(modName);
    ASSERT_FALSE(src.empty()) << modName;
    moduleSources.emplace_back(modName, src);
  }

  // Real execution vectors for every standalone leaf def across ast.vagent,
  // lexer.vagent, parser.vagent, and expand.vagent — verified with strict
  // ValueKind equality across I_1, I_2, and I_3. A classifier that matches
  // yields the alternative it matched; one that does not match fails.
  const std::unordered_map<std::string, std::vector<TestVector>> vectorsByDef =
      {
          {"std:compiler:ast:is_literal",
           {
               {{std::string{"lit.int"}},
                true,
                CellValue{std::string{"lit.int"}}},
               {{std::string{"lit.duration"}},
                true,
                CellValue{std::string{"lit.duration"}}},
               {{std::string{"ident"}}, false, std::nullopt},
           }},
          {"std:compiler:ast:is_expr",
           {
               {{std::string{"lit.int"}},
                true,
                CellValue{std::string{"lit.int"}}},
               {{std::string{"match"}}, true, CellValue{std::string{"match"}}},
               {{std::string{"index"}}, true, CellValue{std::string{"index"}}},
               {{std::string{"decl.agent"}}, false, std::nullopt},
           }},
          {"std:compiler:ast:is_stmt",
           {
               {{std::string{"let"}}, true, CellValue{std::string{"let"}}},
               {{std::string{"terminate"}},
                true,
                CellValue{std::string{"terminate"}}},
               {{std::string{"if"}}, false, std::nullopt},
           }},
          {"std:compiler:ast:is_decl",
           {
               {{std::string{"decl.agent"}},
                true,
                CellValue{std::string{"decl.agent"}}},
               {{std::string{"decl.lifecycle"}},
                true,
                CellValue{std::string{"decl.lifecycle"}}},
               {{std::string{"program"}}, false, std::nullopt},
           }},
          {"std:compiler:ast:is_control_flow",
           {
               {{std::string{"if"}}, true, CellValue{std::string{"if"}}},
               {{std::string{"match"}}, true, CellValue{std::string{"match"}}},
               {{std::string{"let"}}, false, std::nullopt},
           }},
          {"std:compiler:ast:is_meta_expr",
           {
               {{std::string{"static"}},
                true,
                CellValue{std::string{"static"}}},
               {{std::string{"code"}}, true, CellValue{std::string{"code"}}},
               {{std::string{"call"}}, false, std::nullopt},
           }},
          {"std:compiler:ast:is_container_node",
           {
               {{std::string{"program"}},
                true,
                CellValue{std::string{"program"}}},
               {{std::string{"map"}}, true, CellValue{std::string{"map"}}},
               {{std::string{"ident"}}, false, std::nullopt},
           }},
          {"std:compiler:ast:kind_tag_id",
           {
               {{std::string{"lit.int"}}, true, CellValue{std::int64_t{0}}},
               {{std::string{"await.term"}}, true, CellValue{std::int64_t{42}}},
               {{std::string{"goalclause"}}, true, CellValue{std::int64_t{85}}},
               {{std::string{"unknown.tag"}},
                true,
                CellValue{std::int64_t{-1}}},
           }},
          {"std:compiler:lexer:is_duration_suffix",
           {
               {{std::string{"ms"}}, true, CellValue{std::string{"ms"}}},
               {{std::string{"s"}}, true, CellValue{std::string{"s"}}},
               {{std::string{"min"}}, true, CellValue{std::string{"min"}}},
               {{std::string{"hr"}}, false, std::nullopt},
           }},
          {"std:compiler:lexer:number_kind",
           {
               {{std::string{"0xFF"}}, true, CellValue{std::string{"Integer"}}},
               {{std::string{"500ms"}},
                true,
                CellValue{std::string{"Duration"}}},
               {{std::string{"2min"}},
                true,
                CellValue{std::string{"Duration"}}},
               {{std::string{"3.14"}}, true, CellValue{std::string{"Float"}}},
               {{std::string{"1e5"}}, true, CellValue{std::string{"Float"}}},
               {{std::string{"42"}}, true, CellValue{std::string{"Integer"}}},
           }},
          {"std:compiler:lexer:is_keyword",
           {
               {{std::string{"agent"}}, true, CellValue{std::string{"agent"}}},
               {{std::string{"match"}}, true, CellValue{std::string{"match"}}},
               // true and false are names now, not literals or keywords.
               {{std::string{"false"}}, false, std::nullopt},
               {{std::string{"foo_bar"}}, false, std::nullopt},
           }},
          {"std:compiler:parser:scan_identifier",
           {
               {{std::string{"operator_precedence(x)"}},
                true,
                CellValue{std::string{"operator_precedence"}}},
               {{std::string{"!bad"}}, true, CellValue{std::string{""}}},
           }},
          {"std:compiler:parser:is_decl_keyword",
           {
               {{std::string{"agent"}}, true, CellValue{std::string{"agent"}}},
               {{std::string{"var"}}, true, CellValue{std::string{"var"}}},
               {{std::string{"let"}}, false, std::nullopt},
           }},
          {"std:compiler:parser:is_stmt_keyword",
           {
               {{std::string{"emit"}}, true, CellValue{std::string{"emit"}}},
               {{std::string{"return"}},
                true,
                CellValue{std::string{"return"}}},
               {{std::string{"agent"}}, false, std::nullopt},
           }},
          {"std:compiler:parser:operator_precedence",
           {
               {{std::string{":="}}, true, CellValue{std::int64_t{1}}},
               {{std::string{"?"}}, true, CellValue{std::int64_t{2}}},
               {{std::string{"+"}}, true, CellValue{std::int64_t{10}}},
               {{std::string{"*"}}, true, CellValue{std::int64_t{11}}},
               {{std::string{"@@"}}, true, CellValue{std::int64_t{0}}},
           }},
          {"std:compiler:parser:is_unary_operator",
           {
               {{std::string{"-"}}, true, CellValue{std::string{"-"}}},
               {{std::string{"!"}}, true, CellValue{std::string{"!"}}},
               {{std::string{"not"}}, true, CellValue{std::string{"not"}}},
               {{std::string{"+"}}, false, std::nullopt},
           }},
          {"std:compiler:parser:classify_statement_kind",
           {
               {{std::string{"await"}},
                true,
                CellValue{std::string{"await.term"}}},
               {{std::string{"let"}}, true, CellValue{std::string{"let"}}},
               {{std::string{"other"}}, true, CellValue{std::string{""}}},
           }},
          {"std:compiler:parser:classify_decl_kind",
           {
               {{std::string{"def"}}, true, CellValue{std::string{"decl.fn"}}},
               {{std::string{"effect"}},
                true,
                CellValue{std::string{"decl.fn"}}},
               {{std::string{"var"}},
                true,
                CellValue{std::string{"decl.field"}}},
               {{std::string{"nope"}}, true, CellValue{std::string{""}}},
           }},
          {"std:compiler:parser:names_no_decl",
           {
               {{std::string{"Colon"}}, true, CellValue{std::string{"Colon"}}},
               {{std::string{"Newline"}},
                true,
                CellValue{std::string{"Newline"}}},
               {{std::string{"Identifier"}}, false, std::nullopt},
           }},
          {"std:compiler:parser:line_next",
           {
               {{std::int64_t{10}, std::int64_t{5}, std::int64_t{100}},
                true,
                CellValue{std::int64_t{16}}},
               {{std::int64_t{95}, std::int64_t{8}, std::int64_t{100}},
                true,
                CellValue{std::int64_t{100}}},
           }},
          {"std:compiler:expand:is_static_node",
           {
               {{std::string{"static"}},
                true,
                CellValue{std::string{"static"}}},
               {{std::string{"splice"}}, false, std::nullopt},
           }},
          {"std:compiler:expand:is_splice_node",
           {
               {{std::string{"splice"}},
                true,
                CellValue{std::string{"splice"}}},
               {{std::string{"static"}}, false, std::nullopt},
           }},
          {"std:compiler:expand:is_cells_node",
           {
               {{std::string{"cells"}}, true, CellValue{std::string{"cells"}}},
               {{std::string{"record"}}, false, std::nullopt},
           }},
          {"std:compiler:expand:parse_path_head",
           {
               {{std::string{""}}, true, CellValue{std::string{""}}},
               {{std::string{"d.values"}},
                true,
                CellValue{std::string{"d.values"}}},
               {{std::string{"d.spin"}},
                true,
                CellValue{std::string{"d.spin"}}},
               {{std::string{"d.custom"}},
                true,
                CellValue{std::string{"d.custom"}}},
           }},
          {"std:compiler:expand:can_peel_splice",
           {
               {{std::string{"call"}}, true, CellValue{std::string{"call"}}},
               {{std::string{"ident"}}, false, std::nullopt},
           }},
          {"std:compiler:expand:line_next",
           {
               {{std::int64_t{10}, std::int64_t{5}, std::int64_t{100}},
                true,
                CellValue{std::int64_t{16}}},
               {{std::int64_t{95}, std::int64_t{8}, std::int64_t{100}},
                true,
                CellValue{std::int64_t{100}}},
           }},
          {"std:compiler:expand:is_cells_ident",
           {
               {{std::string{"tok\tIdentifier\tcells"}},
                true,
                CellValue{std::string{"cells"}}},
               {{std::string{"tok\tIdentifier\tother"}}, false, std::nullopt},
               {{std::string{"tok\tKeyword\tcells"}}, false, std::nullopt},
               {{std::string{"decl\tdef\tcells"}}, false, std::nullopt},
           }},
          {"std:compiler:expand:is_string_tok",
           {
               {{std::string{"tok\tString\t\"d.values\""}},
                true,
                CellValue{std::string{"String"}}},
               {{std::string{"tok\tIdentifier\tcells"}}, false, std::nullopt},
               {{std::string{"decl\tString\tfoo"}}, false, std::nullopt},
           }},
          {"std:compiler:expand:strip_quotes",
           {
               {{std::string{"\"d.values\""}},
                true,
                CellValue{std::string{"d.values"}}},
               {{std::string{"\"\""}}, true, CellValue{std::string{""}}},
               {{std::string{"\""}}, true, CellValue{std::string{"\""}}},
           }},
      };

  struct ModuleGeneration {
    std::unordered_set<std::string> allParsedFnKeys;
    std::vector<DiscoveredR1Def> defs;
    std::vector<CellRef> heads;
    std::vector<FragmentStructure> snapshots;
    std::size_t totalAstNodes{0};
    std::size_t totalEmittedOps{0};
    std::size_t cellsSpent{0};
  };

  const auto compileFullModulesGeneration =
      [&](std::string_view genTag,
          std::uint32_t d6TurnCellAllowance) -> ModuleGeneration {
    ModuleGeneration gen;
    const std::size_t startCells = arena.liveCells();
    const auto turnMaxCells =
        static_cast<std::uint32_t>(startCells + d6TurnCellAllowance);
    std::ignore = arena.setCellCeiling(turnMaxCells);

    struct PreparedModuleDef {
      CellRef bodyRoot{noCell};
      std::optional<CellRef> paramChain;
      std::string label;
    };
    std::vector<PreparedModuleDef> prepared;

    // Phase A: Full-module Stage 7 StagedDriver::programCells -> walk R1
    // decl.fn cells -> Stage 6 checker.vagent.
    for (const auto &[modName, modSrc] : moduleSources) {
      SCOPED_TRACE(std::format("{}:programCells({})", genTag, modName));
      const auto progRoot = driver.programCells(modSrc);
      EXPECT_TRUE(progRoot.has_value())
          << (progRoot ? std::string{} : progRoot.error());
      if (!progRoot) return gen;

      // Record every decl.fn materialized by programCells (including long
      // multi-helper defs such as lexer:number_kind and lexer:punct_kind).
      const auto &dims    = core.dims();
      const auto modNameC = arena.linked(*progRoot, dims.name, Posward);
      const std::string modPath =
          modNameC ? arena.textOf(*modNameC) : std::string{};
      for (auto top = arena.linked(*progRoot, dims.grab, Posward);
           top && arena.contains(*top);
           top = arena.linked(*top, dims.step, Posward)) {
        if (arena.textOf(*top) != "decl.agent") continue;
        for (auto mem = arena.linked(*top, dims.grab, Posward);
             mem && arena.contains(*mem);
             mem = arena.linked(*mem, dims.step, Posward)) {
          if (arena.textOf(*mem) != "decl.fn") continue;
          if (const auto nC = arena.linked(*mem, dims.name, Posward)) {
            gen.allParsedFnKeys.insert(modPath + ":" + arena.textOf(*nC));
          }
        }
      }

      auto discovered =
          discoverStandaloneLeafDefsFromProgramR1(arena, core, *progRoot);
      EXPECT_FALSE(discovered.empty()) << modName;

      for (auto &def : discovered) {
        SCOPED_TRACE(std::format("{}:{}", genTag, def.qualifiedKey()));

        const CellRef pChain = buildParamChain(arena, core, def.params);
        const std::optional<CellRef> pOpt =
            pChain == noCell ? std::nullopt : std::optional<CellRef>{pChain};

        const auto chk =
            runInlangChecker(arena, core, vm, meta, def.bodyRoot, pOpt, true);
        if (def.returnType.empty()) {
          // Inferred result: only scalar leaf defs take part.
          if (!chk.ok || !isScalarLeafType(chk.resultType)) continue;
          def.returnType = chk.resultType;
        }
        gen.totalAstNodes += countR1Nodes(arena, core, def.bodyRoot);
        EXPECT_TRUE(chk.ok) << def.qualifiedKey() << ": " << chk.error;
        EXPECT_TRUE(chk.pure) << def.qualifiedKey();
        EXPECT_TRUE(chk.closed) << def.qualifiedKey();
        EXPECT_EQ(chk.arity, def.params.size()) << def.qualifiedKey();
        EXPECT_EQ(chk.resultType, def.returnType) << def.qualifiedKey();

        prepared.push_back(PreparedModuleDef{
            .bodyRoot   = def.bodyRoot,
            .paramChain = pOpt,
            .label = std::format("quine:mod:{}:{}:{}", genTag, def.modulePath,
                                 def.name),
        });
        gen.defs.push_back(std::move(def));
      }
    }

    // Phase B: Stage 5 expr_emitter.vagent under a turn mark so every head
    // queues on +d.pending-reg for atomic turn-end registration.
    const auto turnMark = arena.mark();
    for (const auto &p : prepared) {
      SCOPED_TRACE(p.label);
      const auto emitRes = runInlangEmitter(arena, core, vm, meta, p.label,
                                            p.bodyRoot, p.paramChain);
      EXPECT_TRUE(emitRes.ok) << p.label << ": " << emitRes.error;
      EXPECT_TRUE(emitRes.head.has_value()) << p.label;
      if (!emitRes.ok || !emitRes.head) {
        zigzag::expectMarkOrder(arena.discard(turnMark));
        return gen;
      }
      EXPECT_EQ(meta.registration(*emitRes.head), "pending") << p.label;
      gen.heads.push_back(*emitRes.head);
    }

    zigzag::expectMarkOrder(arena.discard(turnMark));
    const auto regAll = meta.registerAll(gen.heads);
    EXPECT_TRUE(regAll.has_value()) << (regAll ? "" : regAll.error());
    const std::size_t drained = meta.drainPendingRegisters();
    EXPECT_EQ(drained, gen.heads.size());

    gen.snapshots.reserve(gen.heads.size());
    for (std::size_t i = 0; i < gen.heads.size(); ++i) {
      const CellRef head = gen.heads[i];
      EXPECT_EQ(meta.registration(head), "committed") << prepared[i].label;
      EXPECT_TRUE(meta.kindRegistered(head)) << prepared[i].label;
      const auto val = meta.validate(head);
      EXPECT_TRUE(val.ok) << prepared[i].label << ": " << val.detail;
      EXPECT_EQ(meta.codeNamed(prepared[i].label),
                std::optional<CellRef>{head});

      auto snap = snapshotFragment(arena, core, vm, meta, head);
      gen.totalEmittedOps += snap.opKinds.size();
      gen.snapshots.push_back(std::move(snap));
    }

    gen.cellsSpent = arena.liveCells() - startCells;
    EXPECT_LE(arena.liveCells(), turnMaxCells)
        << "D6 arena budget exceeded in " << genTag;
    return gen;
  };

  // Explicit D6 per-turn arena grant covering full-module programCells
  // (reclaimed per-declaration via scoped marks), Stage 6 checking, and
  // Stage 5 emission across all discovered module defs.
  constexpr std::uint32_t kD6FullModuleTurnGrant = 3'000'000;

  // -------------------------------------------------------------------------
  // Step 2: Self-Compile 1 -> Image I_2 via StagedDriver::programCells
  // -------------------------------------------------------------------------
  const auto gen2 =
      compileFullModulesGeneration("gen2", kD6FullModuleTurnGrant);
  ASSERT_FALSE(gen2.defs.empty());
  ASSERT_EQ(gen2.heads.size(), gen2.defs.size());
  ASSERT_EQ(gen2.snapshots.size(), gen2.defs.size());
  EXPECT_GT(gen2.totalAstNodes, 500u);
  EXPECT_GT(gen2.totalEmittedOps, 1000u);
  EXPECT_GT(gen2.cellsSpent, 0u);
  EXPECT_LT(gen2.cellsSpent, kD6FullModuleTurnGrant);

  // Confirm long multi-helper defs were parsed cleanly by programCells's 2M
  // cycle budget + scoped arena reclamation.
  for (const char *mustParse : {
           "std:compiler:ast:kind_tag_id",
           "std:compiler:ast:is_expr",
           "std:compiler:lexer:number_kind",
           "std:compiler:lexer:punct_kind",
           "std:compiler:lexer:scan_number",
           "std:compiler:lexer:is_keyword",
           "std:compiler:parser:names_no_decl",
           "std:compiler:parser:parse_stream",
           "std:compiler:expand:is_cells_ident",
           "std:compiler:expand:expand_stream",
       }) {
    EXPECT_TRUE(gen2.allParsedFnKeys.contains(mustParse))
        << "Expected Stage 7 programCells to parse " << mustParse;
  }

  // Confirm every standalone leaf def across all 4 modules was discovered and
  // self-compiled directly from the Stage 7 programCells R1 cell trees, with
  // zero silent skips or duplicates.
  const std::set<std::string> expectedDiscoveredDefs = {
      "std:compiler:ast:is_container_node",
      "std:compiler:ast:is_control_flow",
      "std:compiler:ast:is_decl",
      "std:compiler:ast:is_expr",
      "std:compiler:ast:is_literal",
      "std:compiler:ast:is_meta_expr",
      "std:compiler:ast:is_stmt",
      "std:compiler:ast:kind_tag_id",
      "std:compiler:expand:can_peel_splice",
      "std:compiler:expand:is_cells_ident",
      "std:compiler:expand:is_cells_node",
      "std:compiler:expand:is_splice_node",
      "std:compiler:expand:is_static_node",
      "std:compiler:expand:is_string_tok",
      "std:compiler:expand:line_next",
      "std:compiler:expand:parse_path_head",
      "std:compiler:expand:strip_quotes",
      "std:compiler:lexer:is_duration_suffix",
      "std:compiler:lexer:is_keyword",
      "std:compiler:lexer:number_kind",
      "std:compiler:parser:classify_decl_kind",
      "std:compiler:parser:classify_statement_kind",
      "std:compiler:parser:is_decl_keyword",
      "std:compiler:parser:is_stmt_keyword",
      "std:compiler:parser:is_unary_operator",
      "std:compiler:parser:line_next",
      "std:compiler:parser:names_no_decl",
      "std:compiler:parser:operator_precedence",
      "std:compiler:parser:scan_identifier",
  };
  std::set<std::string> discoveredKeys;
  for (const auto &def : gen2.defs) discoveredKeys.insert(def.qualifiedKey());
  ASSERT_EQ(gen2.defs.size(), expectedDiscoveredDefs.size());
  EXPECT_EQ(discoveredKeys, expectedDiscoveredDefs);

  // -------------------------------------------------------------------------
  // Step 3: Self-Compile 2 -> Image I_3 via StagedDriver::programCells
  // -------------------------------------------------------------------------
  const auto gen3 =
      compileFullModulesGeneration("gen3", kD6FullModuleTurnGrant);
  ASSERT_EQ(gen3.defs.size(), gen2.defs.size());
  ASSERT_EQ(gen3.heads.size(), gen2.heads.size());
  ASSERT_EQ(gen3.snapshots.size(), gen2.snapshots.size());
  EXPECT_EQ(gen3.totalAstNodes, gen2.totalAstNodes);
  EXPECT_EQ(gen3.totalEmittedOps, gen2.totalEmittedOps);
  EXPECT_LT(gen3.cellsSpent, kD6FullModuleTurnGrant);

  // -------------------------------------------------------------------------
  // Terminal Fixpoint Assertion: I_2 ≅ I_3 Isomorphism + I_1 == I_2 == I_3
  // Strict Execution Parity, failures included
  // -------------------------------------------------------------------------
  std::size_t totalVectorsChecked = 0;
  std::size_t failingChecks       = 0;
  for (std::size_t i = 0; i < gen2.defs.size(); ++i) {
    const auto &def = gen2.defs[i];
    const auto key  = def.qualifiedKey();
    SCOPED_TRACE(key);

    EXPECT_EQ(gen3.defs[i].qualifiedKey(), key);
    EXPECT_EQ(meta.registration(gen2.heads[i]), "committed");
    EXPECT_EQ(meta.registration(gen3.heads[i]), "committed");
    EXPECT_TRUE(meta.validate(gen2.heads[i]).ok);
    EXPECT_TRUE(meta.validate(gen3.heads[i]).ok);
    expectFragmentsIsomorphic(gen2.snapshots[i], gen3.snapshots[i], key);

    const auto vecIt = vectorsByDef.find(key);
    ASSERT_NE(vecIt, vectorsByDef.end())
        << "Missing execution vectors for discovered leaf def " << key;

    for (const auto &vec : vecIt->second) {
      const auto out1 = driver.invoke(def.modulePath, def.name, vec.args);
      const auto out2 = meta.runFragment(gen2.heads[i], vec.args);
      const auto out3 = meta.runFragment(gen3.heads[i], vec.args);
      EXPECT_EQ(out2.produced, vec.expectProduced);
      EXPECT_EQ(out3.produced, vec.expectProduced);
      ++totalVectorsChecked;
      if (!vec.expectProduced) {
        // A classifier that does not match fails in every image.
        EXPECT_EQ(out1.refusal, StageInvoke::Refusal::SoftFail) << out1.detail;
        ++failingChecks;
        continue;
      }
      EXPECT_EQ(out1.refusal, StageInvoke::Refusal::None) << out1.detail;
      ASSERT_TRUE(out1.result.has_value());
      ASSERT_TRUE(out2.result.has_value());
      ASSERT_TRUE(out3.result.has_value());

      // Strict variant + value equality across I_1, I_2, I_3, and expected.
      EXPECT_EQ(*out2.result, *out1.result);
      EXPECT_EQ(*out3.result, *out1.result);
      EXPECT_EQ(*out2.result, *out3.result);
      if (vec.expectedResult) {
        EXPECT_EQ(*out3.result, *vec.expectedResult);
      }
    }
  }
  EXPECT_EQ(totalVectorsChecked, 93u);
  // The vectors above that expect no result: classifiers given a kind they
  // do not match.
  EXPECT_EQ(failingChecks, 23u);
}

} // namespace
