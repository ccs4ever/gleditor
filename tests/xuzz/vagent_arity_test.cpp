#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <set>
#include <string>
#include <vector>

#include "common/xanadu/vagent/meta.hpp"
#include "common/xanadu/vagent/opcode_policy.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

// vagent's `validate` knows an op kind only through the bound arity table,
// which mintMetaBindSet builds from VAgent's opcode policy and the VM's opcode
// table. These tests prove that build: a kind the VM decodes is in vagent's
// table exactly when the policy validates it, with the row's arity and strides
// and the policy's impurity.
namespace {

using zigzag::CellRef;
using zigzag::vortex::lastOpcode;
using zigzag::vortex::opcodeInfo;
using zigzag::vortex::OpcodeKind;

constexpr auto kLastOrdinal          = static_cast<std::int64_t>(lastOpcode);
constexpr std::int64_t kOrdinalSpace = 256; // OpcodeKind is a uint8_t

struct Harness {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  std::optional<xanadu::vagent::MetaRuntime> meta;

  Harness() {
    auto binds = xanadu::vagent::mintMetaBindSet(arena, core, arena.makeCell(),
                                                 arena.makeCell());
    EXPECT_TRUE(binds.has_value()) << (binds ? "" : binds.error());
    if (binds) meta.emplace(core, vm, *binds);
  }

  /// An op of @p kind with @p inputs scalar operands and @p outputs output
  /// slots, validated as a lone (not run-reachable) op.
  xanadu::vagent::MetaValidateReport validateShape(
      OpcodeKind kind, std::size_t inputs, std::size_t outputs,
      xanadu::vagent::MetaValidateOptions options = {.runReachable = false}) {
    const auto op = vm.mintOpcode(kind);
    for (std::size_t i = 0; i < inputs; ++i)
      core.bindInput(op, arena.makeScalarCell(std::int64_t{1}));
    for (std::size_t i = 0; i < outputs; ++i)
      core.bindOutput(op, arena.makeCell());
    return meta->validate(op, options);
  }
};

bool refusedAsAbsent(const xanadu::vagent::MetaValidateReport &report) {
  return !report.ok &&
         report.detail.find("absent from the arity table") != std::string::npos;
}

TEST(VagentArityTest, TheCeilingIsTheLastOrdinalTheVmDecodes) {
  Harness h;
  std::int64_t lastDecoded = -1;
  for (std::int64_t ordinal = 0; ordinal < kOrdinalSpace; ++ordinal)
    if (h.vm.getOpcodeKind(h.arena.makeScalarCell(ordinal)))
      lastDecoded = ordinal;
  EXPECT_EQ(lastDecoded, kLastOrdinal)
      << "the VM's decode ceiling moved: mirror it in vagent/meta.cpp";
  EXPECT_EQ(h.arena.asInt64(h.meta->binds().validate.linkedCeiling),
            lastDecoded);
}

TEST(VagentArityTest, EveryOpcodeIsInTheTableExactlyWhenItsRowSaysSo) {
  Harness h;
  for (std::int64_t ordinal = 0; ordinal <= kLastOrdinal; ++ordinal) {
    const auto kind   = static_cast<OpcodeKind>(ordinal);
    const auto op     = h.vm.mintOpcode(kind);
    const auto report = h.meta->validate(op, {.runReachable = false});
    EXPECT_EQ(refusedAsAbsent(report), !xanadu::vagent::vagentValidates(kind))
        << "opcode ordinal " << ordinal << ": " << report.detail;
  }
}

TEST(VagentArityTest, TheBoundTablesCarryTheRowsArityStrideAndImpurity) {
  Harness h;
  const auto &binds = h.meta->binds().validate;
  const auto step   = h.core.dims().step;
  const auto ints   = [&](const zigzag::CellRef head) {
    std::vector<std::int64_t> values;
    for (const auto cell : zigzag::rankAfter(h.arena, head, step))
      values.push_back(h.arena.asInt64(cell).value_or(-1));
    return values;
  };
  std::vector<std::int64_t> arity, strides, impure;
  for (const auto &row : zigzag::vortex::opcodeTable) {
    const auto ordinal = static_cast<std::int64_t>(row.kind);
    if (!xanadu::vagent::vagentValidates(row.kind)) continue;
    const auto in  = xanadu::vagent::vagentInputShape(row.kind);
    const auto out = xanadu::vagent::vagentOutputShape(row.kind);
    arity.insert(arity.end(), {ordinal, in.fixed, out.fixed});
    // A read of a link has a row of its own after the write's.
    if (row.kind == OpcodeKind::Link)
      arity.insert(arity.end(),
                   {ordinal,
                    static_cast<std::int64_t>(xanadu::vagent::kLinkReadInputs),
                    1});
    // A `#`-labelled Nop is a host call: one (Nop, n, 1) row per admitted
    // input count follows the bare row.
    if (row.kind == OpcodeKind::Nop)
      for (std::size_t n = 0; n <= xanadu::vagent::kHostCallMaxInputs; ++n)
        arity.insert(arity.end(), {ordinal, static_cast<std::int64_t>(n), 1});
    if (in.variadic())
      strides.insert(
          strides.end(),
          {ordinal, in.stride,
           static_cast<std::int64_t>(zigzag::vortex::maximumInputCount(in))});
    if (xanadu::vagent::vagentImpure(row.kind)) impure.push_back(ordinal);
  }
  EXPECT_EQ(ints(binds.arityTable), arity);
  EXPECT_EQ(ints(binds.variadicKinds), strides);
  EXPECT_EQ(ints(binds.impureKinds), impure);
}

// The bound tables exactly as mintMetaBindSet built them before OAF-2 moved
// VAgent's policy out of the opcode table (captured from that build). The
// derived tests above recompute the expectation from the same policy they
// check, so only a fixed capture proves the move changed no cell. A card that
// changes which kinds VAgent accepts, or a canonical shape, updates it on
// purpose.
TEST(VagentArityTest, TheBoundTablesMatchTheCaptureTakenBeforeOaf2) {
  struct Triple {
    OpcodeKind kind;
    std::int64_t a;
    std::int64_t b;
  };
  constexpr std::array kArity{
      Triple{OpcodeKind::Add, 2, 1},
      Triple{OpcodeKind::Sub, 2, 1},
      Triple{OpcodeKind::Mul, 2, 1},
      Triple{OpcodeKind::Div, 2, 1},
      Triple{OpcodeKind::DivMod, 2, 2},
      Triple{OpcodeKind::Mod, 2, 1},
      Triple{OpcodeKind::Neg, 1, 1},
      Triple{OpcodeKind::Eq, 2, 1},
      Triple{OpcodeKind::Neq, 2, 1},
      Triple{OpcodeKind::Lt, 2, 1},
      Triple{OpcodeKind::Lte, 2, 1},
      Triple{OpcodeKind::Gt, 2, 1},
      Triple{OpcodeKind::Gte, 2, 1},
      Triple{OpcodeKind::And, 2, 1},
      Triple{OpcodeKind::Or, 2, 1},
      Triple{OpcodeKind::Not, 1, 1},
      Triple{OpcodeKind::Link, 4, 1},
      // The read of a link, which a loop along a list takes.
      Triple{OpcodeKind::Link, 3, 1},
      Triple{OpcodeKind::Break, 3, 1},
      Triple{OpcodeKind::New, 4, 1},
      Triple{OpcodeKind::Value, 4, 1},
      Triple{OpcodeKind::Splice, 4, 1},
      Triple{OpcodeKind::Clone, 1, 1},
      Triple{OpcodeKind::Jump, 1, 0},
      Triple{OpcodeKind::Branch, 2, 0},
      Triple{OpcodeKind::Call, 1, 0},
      Triple{OpcodeKind::Return, 0, 0},
      Triple{OpcodeKind::Halt, 0, 0},
      Triple{OpcodeKind::Nop, 0, 0},
      // The host-call wings the self-hosted compiler's `#` ops validate as.
      Triple{OpcodeKind::Nop, 0, 1},
      Triple{OpcodeKind::Nop, 1, 1},
      Triple{OpcodeKind::Nop, 2, 1},
      Triple{OpcodeKind::Nop, 3, 1},
      Triple{OpcodeKind::Nop, 4, 1},
      Triple{OpcodeKind::Bind, 2, 1},
      Triple{OpcodeKind::Resolve, 1, 1},
      Triple{OpcodeKind::Assert, 1, 0},
      Triple{OpcodeKind::Abs, 1, 1},
      Triple{OpcodeKind::Min, 2, 1},
      Triple{OpcodeKind::Max, 2, 1},
      Triple{OpcodeKind::Clamp, 3, 1},
      Triple{OpcodeKind::Trim, 1, 1},
      Triple{OpcodeKind::ToLower, 1, 1},
      Triple{OpcodeKind::ToUpper, 1, 1},
      Triple{OpcodeKind::Unify, 2, 1},
      Triple{OpcodeKind::IsVar, 1, 1},
      Triple{OpcodeKind::MakeVar, 0, 1},
      Triple{OpcodeKind::MakeTerm, 2, 1},
      Triple{OpcodeKind::Deref, 1, 1},
      Triple{OpcodeKind::Choice, 1, 0},
      Triple{OpcodeKind::Fail, 0, 0},
      Triple{OpcodeKind::Cut, 1, 0},
      Triple{OpcodeKind::ChoiceDepth, 0, 1},
      Triple{OpcodeKind::Linked, 4, 1},
      Triple{OpcodeKind::Find, 2, 1},
      Triple{OpcodeKind::FieldSet, 3, 1},
      Triple{OpcodeKind::RunCall, 4, 0},
      Triple{OpcodeKind::RunResume, 2, 1},
      // Appended with the self-hosted emitter's record fields.
      Triple{OpcodeKind::SameCell, 2, 1},
      Triple{OpcodeKind::ProjectTopology, 3, 1},
      Triple{OpcodeKind::MaskProbe, 2, 1},
      Triple{OpcodeKind::CellOfInt, 1, 1},
      Triple{OpcodeKind::ApplyPath, 3, 1},
      Triple{OpcodeKind::ShapeHolds, 5, 1},
      Triple{OpcodeKind::ApplyShape, 5, 1},
      Triple{OpcodeKind::ShapeProject, 5, 1},
      // Whether a name that may hold none does.
      Triple{OpcodeKind::IsAbsent, 1, 1},
      // Appended by the self-hosted compiler's string and scanning kinds.
      Triple{OpcodeKind::StrLen, 1, 1},
      Triple{OpcodeKind::ByteAt, 2, 1},
      Triple{OpcodeKind::StrSlice, 3, 1},
      Triple{OpcodeKind::IntToStr, 1, 1},
      Triple{OpcodeKind::StrToInt, 1, 1},
      Triple{OpcodeKind::ScanPush, 1, 1},
      Triple{OpcodeKind::ScanPop, 1, 0},
      Triple{OpcodeKind::ScanTab, 2, 1},
      Triple{OpcodeKind::ScanMove, 2, 1},
      Triple{OpcodeKind::ScanMatch, 2, 1},
      Triple{OpcodeKind::ScanMany, 2, 1},
      Triple{OpcodeKind::ScanUpto, 2, 1},
      Triple{OpcodeKind::ScanAny, 2, 1},
      Triple{OpcodeKind::ScanFind, 2, 1},
      Triple{OpcodeKind::ScanPos, 1, 1},
      Triple{OpcodeKind::ScanSubject, 1, 1},
  };
  constexpr std::array kVariadic{
      Triple{OpcodeKind::Linked, 2, 6},
      Triple{OpcodeKind::ProjectTopology, 2, 255},
      Triple{OpcodeKind::MaskProbe, 2, 255},
      Triple{OpcodeKind::ScanPos, 1, 2},
  };
  constexpr std::array kImpure{
      OpcodeKind::Link,       OpcodeKind::Break,    OpcodeKind::New,
      OpcodeKind::Value,      OpcodeKind::Splice,   OpcodeKind::FieldSet,
      OpcodeKind::ApplyShape, OpcodeKind::ScanPush, OpcodeKind::ScanPop,
      OpcodeKind::ScanTab,    OpcodeKind::ScanMove,
  };
  const auto flatten = [](const auto &triples) {
    std::vector<std::int64_t> values;
    for (const Triple &t : triples)
      values.insert(values.end(),
                    {static_cast<std::int64_t>(t.kind), t.a, t.b});
    return values;
  };
  std::vector<std::int64_t> impure;
  for (const auto kind : kImpure)
    impure.push_back(static_cast<std::int64_t>(kind));

  Harness h;
  const auto &binds = h.meta->binds().validate;
  const auto step   = h.core.dims().step;
  const auto ints   = [&](const zigzag::CellRef head) {
    std::vector<std::int64_t> values;
    for (const auto cell : zigzag::rankAfter(h.arena, head, step))
      values.push_back(h.arena.asInt64(cell).value_or(-1));
    return values;
  };
  // 112 before the self-hosted compiler, the epistemic runtime and OAF-23
  // appended their kinds.
  EXPECT_EQ(h.arena.asInt64(binds.linkedCeiling), std::int64_t{143});
  EXPECT_EQ(ints(binds.arityTable), flatten(kArity));
  EXPECT_EQ(ints(binds.variadicKinds), flatten(kVariadic));
  EXPECT_EQ(ints(binds.impureKinds), impure);
}

TEST(VagentArityTest, AnAbsentKindIsRefusedNamingItsOrdinal) {
  Harness h;
  const auto report = h.validateShape(OpcodeKind::GroupNext, 0, 0);
  ASSERT_TRUE(refusedAsAbsent(report)) << report.detail;
  EXPECT_NE(report.detail.find(
                std::to_string(static_cast<int>(OpcodeKind::GroupNext))),
            std::string::npos)
      << report.detail;
}

TEST(VagentArityTest, ProjectTopologyTakesAHeadAndEdgePairsAndOneOutput) {
  Harness h;
  // subject, wildcard, added-count, then (dimension, sign) pairs.
  for (const std::size_t inputs : {3U, 5U, 9U}) {
    const auto report = h.validateShape(OpcodeKind::ProjectTopology, inputs, 1);
    EXPECT_TRUE(report.ok) << inputs << " inputs: " << report.detail;
  }
  for (const std::size_t inputs : {0U, 2U, 4U, 6U}) {
    const auto report = h.validateShape(OpcodeKind::ProjectTopology, inputs, 1);
    EXPECT_FALSE(report.ok) << inputs << " inputs";
    EXPECT_NE(report.detail.find("arity"), std::string::npos) << report.detail;
  }
  for (const std::size_t outputs : {0U, 2U})
    EXPECT_FALSE(h.validateShape(OpcodeKind::ProjectTopology, 3, outputs).ok)
        << outputs << " outputs";
}

TEST(VagentArityTest, MaskProbeTakesOwnerDefaultAndMaskPairsAndOneOutput) {
  Harness h;
  // owner, default, then (dimension, mask) pairs.
  for (const std::size_t inputs : {2U, 4U, 8U}) {
    const auto report = h.validateShape(OpcodeKind::MaskProbe, inputs, 1);
    EXPECT_TRUE(report.ok) << inputs << " inputs: " << report.detail;
  }
  for (const std::size_t inputs : {0U, 1U, 3U, 5U}) {
    const auto report = h.validateShape(OpcodeKind::MaskProbe, inputs, 1);
    EXPECT_FALSE(report.ok) << inputs << " inputs";
    EXPECT_NE(report.detail.find("arity"), std::string::npos) << report.detail;
  }
  for (const std::size_t outputs : {0U, 2U})
    EXPECT_FALSE(h.validateShape(OpcodeKind::MaskProbe, 2, outputs).ok)
        << outputs << " outputs";
}

TEST(VagentArityTest, LinkedTakesFourOperandsAndAFilterPairAndOneOutput) {
  Harness h;
  // subject, dimension, direction, follow, then the filter's dimension and
  // direction: the six the VAgent compiler emits for a filtered step.
  for (const std::size_t inputs : {4U, 6U}) {
    const auto report = h.validateShape(OpcodeKind::Linked, inputs, 1);
    EXPECT_TRUE(report.ok) << inputs << " inputs: " << report.detail;
  }
  for (const std::size_t inputs : {0U, 3U, 5U, 7U, 8U}) {
    const auto report = h.validateShape(OpcodeKind::Linked, inputs, 1);
    EXPECT_FALSE(report.ok) << inputs << " inputs";
    EXPECT_NE(report.detail.find("arity"), std::string::npos) << report.detail;
  }
}

TEST(VagentArityTest, VagentCanonicalShapesAreNotTheVmsLegacyAcceptedForms) {
  Harness h;
  struct Case {
    OpcodeKind kind;
    std::size_t vagentInputs;
    std::size_t vmOnlyInputs;
  };
  for (const auto &[kind, canonical, legacy] : {
           Case{OpcodeKind::Add, 2, 1},
           Case{OpcodeKind::Sub, 2, 1},
           Case{OpcodeKind::New, 4, 3},
           Case{OpcodeKind::Value, 4, 1},
           Case{OpcodeKind::Assert, 1, 2},
           Case{OpcodeKind::Linked, 4, 3},
           Case{OpcodeKind::Linked, 6, 5},
           Case{OpcodeKind::Linked, 6, 8},
           Case{OpcodeKind::MakeTerm, 2, 1},
           Case{OpcodeKind::And, 2, 3},
           Case{OpcodeKind::Find, 2, 3},
           Case{OpcodeKind::FieldSet, 3, 4},
       }) {
    EXPECT_TRUE(xanadu::vagent::vagentAcceptsOperands(
        kind, canonical, xanadu::vagent::vagentOutputShape(kind).fixed))
        << zigzag::vortex::opcodeInfo(kind).identifier;
    EXPECT_FALSE(xanadu::vagent::vagentAcceptsOperands(
        kind, legacy, xanadu::vagent::vagentOutputShape(kind).fixed))
        << zigzag::vortex::opcodeInfo(kind).identifier;
    EXPECT_TRUE(zigzag::vortex::acceptsOperands(
        kind, legacy, xanadu::vagent::vagentOutputShape(kind).fixed))
        << zigzag::vortex::opcodeInfo(kind).identifier;
    EXPECT_TRUE(h.validateShape(kind, canonical,
                                xanadu::vagent::vagentOutputShape(kind).fixed)
                    .ok)
        << zigzag::vortex::opcodeInfo(kind).identifier;
    EXPECT_FALSE(h.validateShape(kind, legacy,
                                 xanadu::vagent::vagentOutputShape(kind).fixed)
                     .ok)
        << zigzag::vortex::opcodeInfo(kind).identifier;
  }
}

TEST(VagentArityTest, VmOnlyOutputAndEmptyOperandFormsAreNotVagentCanonical) {
  struct Case {
    OpcodeKind kind;
    std::size_t inputs;
    std::size_t outputs;
  };
  for (const auto &[kind, inputs, outputs] : {
           Case{OpcodeKind::Break, 3, 0},
           Case{OpcodeKind::Splice, 4, 0},
           Case{OpcodeKind::Unify, 2, 0},
           Case{OpcodeKind::Bind, 1, 0},
           Case{OpcodeKind::Nop, 2, 2},
       }) {
    EXPECT_TRUE(zigzag::vortex::acceptsOperands(kind, inputs, outputs))
        << zigzag::vortex::opcodeInfo(kind).identifier;
    EXPECT_FALSE(xanadu::vagent::vagentAcceptsOperands(kind, inputs, outputs))
        << zigzag::vortex::opcodeInfo(kind).identifier;
  }
}

// OAF-3 removed these forms outright: neither the VM nor VAgent accepts them.
TEST(VagentArityTest, RemovedZeroInputAndOutputCutFormsAreRefusedByBoth) {
  struct Case {
    OpcodeKind kind;
    std::size_t inputs;
    std::size_t outputs;
  };
  for (const auto &[kind, inputs, outputs] : {
           Case{OpcodeKind::Neg, 0, 1},
           Case{OpcodeKind::Abs, 0, 1},
           Case{OpcodeKind::Not, 0, 1},
           Case{OpcodeKind::Cut, 0, 0},
           Case{OpcodeKind::Cut, 1, 1},
           Case{OpcodeKind::Cut, 2, 0},
       }) {
    EXPECT_FALSE(zigzag::vortex::acceptsOperands(kind, inputs, outputs))
        << zigzag::vortex::opcodeInfo(kind).identifier;
    EXPECT_FALSE(xanadu::vagent::vagentAcceptsOperands(kind, inputs, outputs))
        << zigzag::vortex::opcodeInfo(kind).identifier;
  }
  EXPECT_TRUE(zigzag::vortex::acceptsOperands(OpcodeKind::Cut, 1, 0));
  EXPECT_TRUE(xanadu::vagent::vagentAcceptsOperands(OpcodeKind::Cut, 1, 0));
}

TEST(VagentArityTest, ApplyPathTakesSubjectsHandleCeilingAndOneOutput) {
  Harness h;
  EXPECT_TRUE(h.validateShape(OpcodeKind::ApplyPath, 3, 1).ok);
  // Fixed, not variadic: a missing or extra operand must still refuse.
  for (const std::size_t inputs : {0U, 2U, 4U, 6U}) {
    const auto report = h.validateShape(OpcodeKind::ApplyPath, inputs, 1);
    EXPECT_FALSE(report.ok) << inputs << " inputs";
    EXPECT_NE(report.detail.find("arity"), std::string::npos) << report.detail;
  }
  for (const std::size_t outputs : {0U, 2U})
    EXPECT_FALSE(h.validateShape(OpcodeKind::ApplyPath, 3, outputs).ok)
        << outputs << " outputs";
}

TEST(VagentArityTest, ShapeHoldsTakesCandidateHandleThreeCeilingsAndOneOutput) {
  Harness h;
  EXPECT_TRUE(h.validateShape(OpcodeKind::ShapeHolds, 5, 1).ok);
  for (const std::size_t inputs : {0U, 2U, 4U, 6U, 10U}) {
    const auto report = h.validateShape(OpcodeKind::ShapeHolds, inputs, 1);
    EXPECT_FALSE(report.ok) << inputs << " inputs";
    EXPECT_NE(report.detail.find("arity"), std::string::npos) << report.detail;
  }
  for (const std::size_t outputs : {0U, 2U})
    EXPECT_FALSE(h.validateShape(OpcodeKind::ShapeHolds, 5, outputs).ok)
        << outputs << " outputs";
}

TEST(VagentArityTest, TheNewKindsAreNotImpureStructuralWrites) {
  // ProjectTopology mints detached ephemeral cells and MaskProbe only
  // reads; neither writes a Structure operation, so a pure-flagged fragment
  // may hold them (Clone is the precedent for minting without impurity).
  Harness h;
  const xanadu::vagent::MetaValidateOptions pure{.runReachable = false,
                                                 .expectPure   = true};
  EXPECT_TRUE(h.validateShape(OpcodeKind::ProjectTopology, 3, 1, pure).ok);
  EXPECT_TRUE(h.validateShape(OpcodeKind::MaskProbe, 2, 1, pure).ok);
  // ApplyPath and ShapeHolds only read links, as MaskProbe does.
  EXPECT_TRUE(h.validateShape(OpcodeKind::ApplyPath, 3, 1, pure).ok);
  EXPECT_TRUE(h.validateShape(OpcodeKind::ShapeHolds, 5, 1, pure).ok);
  EXPECT_FALSE(h.validateShape(OpcodeKind::New, 4, 1, pure).ok);
}

TEST(VagentArityTest, FieldSetIsRejectedInAPureFragmentAsAWrite) {
  Harness h;
  const xanadu::vagent::MetaValidateOptions pure{.runReachable = false,
                                                 .expectPure   = true};
  const auto impure = h.validateShape(OpcodeKind::FieldSet, 3, 1, pure);
  EXPECT_FALSE(impure.ok);
  EXPECT_NE(impure.detail.find("impure"), std::string::npos) << impure.detail;
  EXPECT_TRUE(h.validateShape(OpcodeKind::FieldSet, 3, 1).ok);
}

TEST(VagentArityTest, FixedKindsStayExact) {
  Harness h;
  EXPECT_TRUE(h.validateShape(OpcodeKind::Add, 2, 1).ok);
  EXPECT_FALSE(h.validateShape(OpcodeKind::Add, 4, 1).ok);
}

} // namespace
