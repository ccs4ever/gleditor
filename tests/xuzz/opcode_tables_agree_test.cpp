/**
 * @file opcode_tables_agree_test.cpp
 * @brief Every consumer of the opcode descriptor table reads it.
 *
 * The table (vortex/opcode_table.hpp) describes each opcode once, and the VM
 * decode, the mesh decode and purity allowlist, export,
 * vagent's tables and both front ends' disassembly derive from a row. What
 * used to be a test that the copies agreed is now a test that each consumer
 * answers as the row says, walking every row so the next appended opcode is
 * covered without editing this file. Completeness (a row for every
 * enumerator, ordinals contiguous, a row's kind equal to its ordinal) is a
 * compile error in the header, not a run-time check; the static_asserts below
 * add the properties of the table's contents that no consumer implies.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>

#include "../support/scratch_dir.hpp"
#include "common/xanadu/bencode.hpp"
#include "common/xanadu/provenance.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
#include "common/xanadu/vagent/opcode_policy.hpp"
#include "common/xanadu/vortex/mesh_evaluator.hpp"
#include "common/xanadu/vortex/program_export.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vpl/compiler.hpp"
#include "common/xanadu/vql/compiler.hpp"

namespace zigzag::vortex {
namespace {

namespace mesh = zigzag::vortex::mesh;
using Wire     = xanadu::bencode::Value;
using testing::HasSubstr;
using xanadu::vagent::vagentAcceptsOperands;
using xanadu::vagent::vagentInputShape;
using xanadu::vagent::vagentOutputShape;

constexpr std::int64_t kOrdinalSpace = 256; // OpcodeKind is a uint8_t

// ---------------------------------------------------------------------------
// Properties of the table's contents (compile time)
// ---------------------------------------------------------------------------

constexpr bool namesAreUnique() {
  for (std::size_t first = 0; first < opcodeCount; ++first)
    for (std::size_t second = first + 1; second < opcodeCount; ++second)
      if (opcodeTable[first].name == opcodeTable[second].name) return false;
  return true;
}
static_assert(namesAreUnique(),
              "two opcodes share a mnemonic: a disassembly would be ambiguous");

// Programs store ordinals, so the neutral renames of 64, 66, 68, 76 and 96 and
// the rows kept beside them must not move: a move would be a format change.
static_assert(static_cast<int>(OpcodeKind::VqlCompare) == 58);
static_assert(static_cast<int>(OpcodeKind::ScalarToText) == 64);
static_assert(static_cast<int>(OpcodeKind::VqlAdd) == 65);
static_assert(static_cast<int>(OpcodeKind::BoxScalar) == 66);
static_assert(static_cast<int>(OpcodeKind::ProbeNamedLink) == 68);
static_assert(static_cast<int>(OpcodeKind::MaskLinks) == 76);
static_assert(static_cast<int>(OpcodeKind::RunCall) == 84);
static_assert(static_cast<int>(OpcodeKind::RunResume) == 85);
static_assert(static_cast<int>(OpcodeKind::MaskProbe) == 96);

// Memoization is opt-in per row. This is the reviewed allowlist, repeated here
// so a row that acquires `.memoizable = true` without review fails this test,
// and a pure row that loses it is noticed too. Every other row is false by
// default; there is no second eligibility predicate in the VM.
constexpr bool expectedMemoizable(const OpcodeKind kind) {
  switch (kind) {
  case OpcodeKind::Add:
  case OpcodeKind::Sub:
  case OpcodeKind::Mul:
  case OpcodeKind::Div:
  case OpcodeKind::DivMod:
  case OpcodeKind::Mod:
  case OpcodeKind::Neg:
  case OpcodeKind::Eq:
  case OpcodeKind::Neq:
  case OpcodeKind::Lt:
  case OpcodeKind::Lte:
  case OpcodeKind::Gt:
  case OpcodeKind::Gte:
  case OpcodeKind::And:
  case OpcodeKind::Or:
  case OpcodeKind::Not:
  case OpcodeKind::Abs:
  case OpcodeKind::Min:
  case OpcodeKind::Max:
  case OpcodeKind::Clamp:
  case OpcodeKind::Trim:
  case OpcodeKind::ToLower:
  case OpcodeKind::ToUpper:
  case OpcodeKind::Pow:
  case OpcodeKind::IsNumber:
  // The string and elementary math rows came from the self-hosting compiler's
  // pure set, where they sat beside Trim and ToLower.
  case OpcodeKind::StrLen:
  case OpcodeKind::ByteAt:
  case OpcodeKind::StrSlice:
  case OpcodeKind::IntToStr:
  case OpcodeKind::StrToInt:
  case OpcodeKind::Exp:
  case OpcodeKind::Ln:
  case OpcodeKind::Sqrt:
    return true;
  default:
    return false;
  }
}
static_assert(!OpcodeInfo{}.memoizable,
              "memoization eligibility must default to false");
static_assert(
    [] {
      for (const auto &row : opcodeTable)
        if (row.memoizable != expectedMemoizable(row.kind)) return false;
      return true;
    }(),
    "an opcode row's memoization decision differs from the reviewed "
    "allowlist");

TEST(OpcodeTablesAgreeTest, MemoizationIsExplicitOptInForEveryRow) {
  std::size_t eligible = 0;
  for (const auto &row : opcodeTable) {
    EXPECT_EQ(row.memoizable, expectedMemoizable(row.kind)) << row.identifier;
    if (row.memoizable) ++eligible;
  }
  EXPECT_EQ(eligible, 33U);
}

// OA-P: publication is a route, not a guess from an opcode's name. The
// generic output path uses Reference/AtomicReference and the matching
// publishesReference flag; handlers that publish themselves or leave a
// structural output are separate routes, so they cannot be confused with an
// ordinary scalar result.
constexpr OutputPublication expectedPublication(const OpcodeKind kind) {
  switch (kind) {
  case OpcodeKind::Link:
  case OpcodeKind::Break:
  case OpcodeKind::Value:
  case OpcodeKind::MakeVar:
  case OpcodeKind::MakeTerm:
  case OpcodeKind::Deref:
  case OpcodeKind::CopyCellRefs:
  case OpcodeKind::ClearCellRefs:
  case OpcodeKind::ProbeLink:
  case OpcodeKind::DimByName:
  case OpcodeKind::CellOfInt:
  case OpcodeKind::MakeReference:
  case OpcodeKind::CellOfReference:
  case OpcodeKind::LinkedValue:
  case OpcodeKind::HostRequest:
  case OpcodeKind::Delay:
  case OpcodeKind::ScanPush:
    return OutputPublication::Reference;
  case OpcodeKind::BoxScalar:
  case OpcodeKind::CurrentTimestamp:
    return OutputPublication::AtomicReference;
  case OpcodeKind::MatchContract:
  case OpcodeKind::RequireContract:
  case OpcodeKind::ResumeInit:
  case OpcodeKind::ResumeSet:
  case OpcodeKind::ProbeNamedLink:
  case OpcodeKind::MaskLinks:
  case OpcodeKind::RelationNext:
  case OpcodeKind::Collect:
  case OpcodeKind::Keep:
  case OpcodeKind::Point:
  case OpcodeKind::ScopedEvaluate:
    return OutputPublication::Executor;
  case OpcodeKind::New:
  case OpcodeKind::Clone:
  case OpcodeKind::Linked:
    return OutputPublication::Structural;
  default:
    return OutputPublication::Value;
  }
}

constexpr bool expectedTypedRegisterCarrier(const OpcodeKind kind) {
  switch (kind) {
  case OpcodeKind::CopyCellRefs:
  case OpcodeKind::ClearCellRefs:
  case OpcodeKind::MatchContract:
  case OpcodeKind::RequireContract:
  case OpcodeKind::Keep:
    return true;
  default:
    return false;
  }
}

constexpr bool expectedRawOperandSnapshot(const OpcodeKind kind) {
  switch (kind) {
  case OpcodeKind::VqlCompare:
  case OpcodeKind::CellOfInt:
  case OpcodeKind::IntOfCell:
  case OpcodeKind::EpochOfCell:
  case OpcodeKind::ShapeHolds:
  case OpcodeKind::MakeReference:
  case OpcodeKind::CellOfReference:
  case OpcodeKind::FreshnessOfCell:
  case OpcodeKind::ScopedChoice:
  case OpcodeKind::RelationNext:
  case OpcodeKind::Keep:
  case OpcodeKind::HostRequest:
  case OpcodeKind::Delay:
    return true;
  default:
    return false;
  }
}

constexpr bool expectedFrameCondition(const OpcodeKind kind) {
  switch (kind) {
  case OpcodeKind::InvokeFrame:
  case OpcodeKind::ReturnFrame:
  case OpcodeKind::TailInvokeFrame:
  case OpcodeKind::GroupBegin:
  case OpcodeKind::GroupNext:
  case OpcodeKind::LinkedCall:
  case OpcodeKind::LinkedCallEach:
  case OpcodeKind::Force:
  case OpcodeKind::ForceDeep:
  case OpcodeKind::UnifyLazy:
  case OpcodeKind::ScopedEvaluate:
    return true;
  default:
    return false;
  }
}

constexpr bool expectedTransactionalProbe(const OpcodeKind kind) {
  return kind == OpcodeKind::ProbeLink || kind == OpcodeKind::ProbeNamedLink;
}

static_assert(
    [] {
      for (const auto &row : opcodeTable) {
        const auto publication = expectedPublication(row.kind);
        const bool publishes =
            publication == OutputPublication::Reference ||
            publication == OutputPublication::AtomicReference;
        if (row.outputPublication != publication) return false;
        if (row.publishesReference != publishes) return false;
        if (row.preservesTypedRegisters !=
            (row.kind == OpcodeKind::CopyCellRefs ||
             row.kind == OpcodeKind::ClearCellRefs))
          return false;
        if (row.typedRegisterCarrier != expectedTypedRegisterCarrier(row.kind))
          return false;
        if (row.rawOperandSnapshot != expectedRawOperandSnapshot(row.kind))
          return false;
        if (row.frameCondition != expectedFrameCondition(row.kind))
          return false;
        if (row.transactionalProbe != expectedTransactionalProbe(row.kind))
          return false;
      }
      return true;
    }(),
    "an opcode row's publication/policy metadata differs from the reviewed "
    "groups");

TEST(OpcodeTablesAgreeTest, PublicationAndPolicyAreExplicitForEveryRow) {
  std::array<std::size_t, 5> publicationCounts{};
  std::size_t typedCarriers = 0;
  std::size_t rawSnapshots  = 0;
  std::size_t frameRows     = 0;
  std::size_t probeRows     = 0;
  for (const auto &row : opcodeTable) {
    ++publicationCounts[static_cast<std::size_t>(row.outputPublication)];
    if (row.typedRegisterCarrier) ++typedCarriers;
    if (row.rawOperandSnapshot) ++rawSnapshots;
    if (row.frameCondition) ++frameRows;
    if (row.transactionalProbe) ++probeRows;
  }
  EXPECT_EQ(
      publicationCounts[static_cast<std::size_t>(OutputPublication::Reference)],
      17U);
  EXPECT_EQ(publicationCounts[static_cast<std::size_t>(
                OutputPublication::AtomicReference)],
            2U);
  EXPECT_EQ(
      publicationCounts[static_cast<std::size_t>(OutputPublication::Executor)],
      11U);
  EXPECT_EQ(publicationCounts[static_cast<std::size_t>(
                OutputPublication::Structural)],
            3U);
  EXPECT_EQ(typedCarriers, 5U);
  EXPECT_EQ(rawSnapshots, 13U);
  EXPECT_EQ(frameRows, 11U);
  EXPECT_EQ(probeRows, 2U);
}

TEST(OpcodeTablesAgreeTest,
     CurrentTimestampReadsHostStateAndPublishesAtomically) {
  const auto &row = opcodeInfo(OpcodeKind::CurrentTimestamp);
  EXPECT_TRUE(row.readsHostState);
  EXPECT_FALSE(row.memoizable);
  EXPECT_EQ(row.family, Family::ScalarLeaf);
  EXPECT_EQ(row.outputPublication, OutputPublication::AtomicReference);
  EXPECT_TRUE(row.publishesReference);
}

TEST(OpcodeTablesAgreeTest, FieldSetIsImpureAndGuardAccountedFromItsWriteForm) {
  const auto &row = opcodeInfo(OpcodeKind::FieldSet);
  EXPECT_TRUE(xanadu::vagent::vagentImpure(row.kind));
  EXPECT_EQ(row.sourceMutatingFrom, std::optional<std::uint8_t>{3});
  EXPECT_TRUE(xanadu::vagent::vagentValidates(row.kind));
  EXPECT_EQ(row.outputPublication, OutputPublication::Value);
  EXPECT_FALSE(row.publishesReference);
}

// A condition's opcode row decides which policy refuses it. The ops need no
// operands here: the preflight under test runs before either opcode's body.
struct ConditionPolicyHarness {
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
};

void expectConditionPolicyRefusal(const OpcodeKind kind, const bool post,
                                  const std::string_view message) {
  ConditionPolicyHarness h;
  const auto condition = h.vm.mintOpcode(kind);
  const auto guarded   = h.vm.mintOpcode(OpcodeKind::Nop);
  if (post)
    h.core.attachPostcondition(guarded, condition);
  else
    h.core.attachPrecondition(guarded, condition);
  const auto result = h.vm.step(h.vm.spawnCursor(guarded));
  EXPECT_FALSE(result.success) << opcodeInfo(kind).identifier;
  EXPECT_NE(result.errorMessage.find(message), std::string_view::npos)
      << opcodeInfo(kind).identifier << ": " << result.errorMessage;
}

TEST(OpcodeTablesAgreeTest, FrameGroupAndGuardConditionsUseDescriptorPolicies) {
  for (const auto kind :
       {OpcodeKind::InvokeFrame, OpcodeKind::ReturnFrame,
        OpcodeKind::TailInvokeFrame, OpcodeKind::LinkedCall,
        OpcodeKind::LinkedCallEach, OpcodeKind::Force, OpcodeKind::ForceDeep,
        OpcodeKind::UnifyLazy, OpcodeKind::GroupBegin, OpcodeKind::GroupNext}) {
    for (const bool post : {false, true})
      expectConditionPolicyRefusal(kind, post, "activation-frame opcodes");
  }
  for (const auto kind :
       {OpcodeKind::PushGuard, OpcodeKind::PopGuard, OpcodeKind::CheckGuards,
        OpcodeKind::OpenGuardScope, OpcodeKind::CloseGuardScope,
        OpcodeKind::BeginMutationGroup, OpcodeKind::EndMutationGroup}) {
    for (const bool post : {false, true})
      expectConditionPolicyRefusal(kind, post, "guard opcodes");
  }
}

TEST(OpcodeTablesAgreeTest, ClosureConditionsIncludeApplyLens) {
  for (const auto kind :
       {OpcodeKind::CreateClosure, OpcodeKind::ApplyClosure,
        OpcodeKind::TailApplyClosure, OpcodeKind::CheckClosureCall,
        OpcodeKind::RestoreBindings, OpcodeKind::ApplyLens}) {
    for (const bool post : {false, true})
      expectConditionPolicyRefusal(kind, post, "closure opcodes");
  }
}

TEST(OpcodeTablesAgreeTest, ContractAndResumeConditionsFailClosed) {
  for (const auto kind :
       {OpcodeKind::MatchContract, OpcodeKind::RequireContract,
        OpcodeKind::ResumeInit, OpcodeKind::ResumeSet}) {
    for (const bool post : {false, true}) {
      ConditionPolicyHarness h;
      const auto condition = h.vm.mintOpcode(kind);
      const auto guarded   = h.vm.mintOpcode(OpcodeKind::Nop);
      if (post)
        h.core.attachPostcondition(guarded, condition);
      else
        h.core.attachPrecondition(guarded, condition);
      const auto result = h.vm.step(h.vm.spawnCursor(guarded));
      EXPECT_FALSE(result.success) << opcodeInfo(kind).identifier;
      EXPECT_EQ(result.contractViolation,
                post ? ContractViolationKind::Postcondition
                     : ContractViolationKind::Precondition)
          << opcodeInfo(kind).identifier;
      EXPECT_NE(result.errorMessage.find(post ? "Postcondition violation"
                                              : "Precondition violation"),
                std::string_view::npos)
          << opcodeInfo(kind).identifier;
    }
  }
}

// The canonical spelling: UPPER_SNAKE_CASE, words separated by one underscore.
constexpr bool spelledCanonically(const std::string_view name) {
  if (name.empty() || name.front() == '_' || name.back() == '_') return false;
  for (std::size_t index = 0; index < name.size(); ++index) {
    const char c = name[index];
    const bool ok =
        (c >= 'A' && c <= 'Z') || (c == '_' && name[index - 1] != '_');
    if (!ok) return false;
  }
  return true;
}
constexpr bool everyNameIsCanonical() {
  for (const auto &row : opcodeTable)
    if (!spelledCanonically(row.name)) return false;
  return true;
}
static_assert(everyNameIsCanonical(),
              "a mnemonic is not UPPER_SNAKE_CASE (the one spelling both VQL "
              "and VPL print)");

// Every mnemonic is the enumerator's name in snake case, without exception.
constexpr bool snakeOf(const std::string_view identifier,
                       const std::string_view name) {
  std::size_t at = 0;
  for (std::size_t index = 0; index < identifier.size(); ++index) {
    const char c = identifier[index];
    if (c >= 'A' && c <= 'Z') {
      if (index != 0) {
        if (at >= name.size() || name[at++] != '_') return false;
      }
      if (at >= name.size() || name[at++] != c) return false;
    } else {
      if (at >= name.size() || name[at++] != c - 'a' + 'A') return false;
    }
  }
  return at == name.size();
}
constexpr bool namesFollowIdentifiers() {
  for (const auto &row : opcodeTable)
    if (!snakeOf(row.identifier, row.name)) return false;
  return true;
}
static_assert(namesFollowIdentifiers(),
              "a mnemonic is not its enumerator in snake case: a new opcode's "
              "name should be derivable");

// A row that refuses mesh and export on its own account must not also claim to
// run in a mesh: the two answers would contradict.
constexpr bool refusalsAgreeWithFlags() {
  for (const auto &row : opcodeTable) {
    if (row.meshRunnable && row.meshRefusal) return false;
    if (row.stream && row.meshRunnable) return false;
  }
  return true;
}
static_assert(refusalsAgreeWithFlags());

// ---------------------------------------------------------------------------
// The decode ceilings
// ---------------------------------------------------------------------------

// A sealed one-instruction artifact whose opcode is rewritten to @p kind, as
// a peer's bytes could arrive that were never sealed here.
std::string artifactNaming(const OpcodeKind kind) {
  const mesh::VortexProgram program{
      .cells        = {{}, {}, {CellValue{std::int64_t{5}}, {}}, {}},
      .instructions = {{0, OpcodeKind::Add, {2, 2}, {3}, 1},
                       {1, OpcodeKind::Halt, {}, {}, {}}},
      .entry        = 0,
      .outputs      = {{3, false}}};
  const auto sealed = mesh::sealVortexProgram(program);
  EXPECT_TRUE(sealed) << (sealed ? "" : sealed.error());
  auto envelope         = xanadu::bencode::decode(*sealed);
  auto fields           = envelope.asDict();
  auto body             = xanadu::bencode::decode(fields.at("body").asString());
  auto parts            = body.asDict();
  auto list             = parts.at("instructions").asList();
  auto first            = list.front().asDict();
  first["opcode"]       = Wire::integer(static_cast<std::int64_t>(kind));
  list.front()          = Wire::dict(std::move(first));
  parts["instructions"] = Wire::list(std::move(list));
  const auto encoded    = Wire::dict(std::move(parts)).encode();
  fields["body"]        = Wire::string(encoded);
  fields["sha256"]      = Wire::string(xanadu::sha256Hex(encoded));
  return Wire::dict(std::move(fields)).encode();
}

constexpr mesh::EvaluationBudget kMeshBudget{1'000'000, 100'000, 100,
                                             1'000'000};

std::string meshError(const std::int64_t ordinal) {
  const auto result = mesh::evaluateArtifact(
      artifactNaming(static_cast<OpcodeKind>(ordinal)), kMeshBudget);
  return result ? std::string{} : result.error();
}

TEST(OpcodeTablesAgreeTest, TheVmDecodesExactlyTheTablesOrdinals) {
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
  for (std::int64_t ordinal = 0; ordinal < kOrdinalSpace; ++ordinal) {
    const auto decoded = vm.getOpcodeKind(arena.makeScalarCell(ordinal));
    EXPECT_EQ(decoded.has_value(), opcodeInfoAt(ordinal).has_value())
        << "ordinal " << ordinal;
    if (decoded) EXPECT_EQ(static_cast<std::int64_t>(*decoded), ordinal);
  }
}

TEST(OpcodeTablesAgreeTest, TheMeshDecodeStopsWhereTheTableDoes) {
  for (std::int64_t ordinal = 0; ordinal < kOrdinalSpace; ++ordinal)
    EXPECT_EQ(meshError(ordinal).find("Unknown Vortex artifact opcode") !=
                  std::string::npos,
              !opcodeInfoAt(ordinal).has_value())
        << "ordinal " << ordinal;
}

TEST(OpcodeTablesAgreeTest, AnUnknownOrdinalLooksUpAsNothing) {
  EXPECT_FALSE(opcodeInfoAt(-1));
  EXPECT_FALSE(opcodeKindAt(static_cast<std::int64_t>(opcodeCount)));
  EXPECT_TRUE(opcodeKindAt(static_cast<std::int64_t>(opcodeCount) - 1));
  EXPECT_EQ(opcodeMnemonic(static_cast<OpcodeKind>(kOrdinalSpace - 1)),
            unnamedOpcodeText);
}

// ---------------------------------------------------------------------------
// The mesh allowlist and refusal texts
// ---------------------------------------------------------------------------

TEST(OpcodeTablesAgreeTest, TheMeshRefusesExactlyWhatARowMarksNotRunnable) {
  for (const auto &row : opcodeTable) {
    const auto error = meshError(static_cast<std::int64_t>(row.kind));
    if (row.meshRunnable) {
      EXPECT_EQ(error.find("Invalid, effectful or duplicate"),
                std::string::npos)
          << row.identifier << ": " << error;
      for (const auto &other : opcodeTable)
        if (other.meshRefusal)
          EXPECT_NE(error, *other.meshRefusal) << row.identifier;
      continue;
    }
    EXPECT_EQ(error, row.meshRefusal.value_or(std::string{
                         "Invalid, effectful or duplicate Vortex artifact "
                         "instruction"}))
        << row.identifier;
  }
}

// ---------------------------------------------------------------------------
// Export
// ---------------------------------------------------------------------------

std::string exportError(const OpcodeKind kind) {
  namespace fs        = std::filesystem;
  const auto base     = test_support::scratchRoot() / "opcode-table-XXXXXX";
  std::string pattern = base.string();
  EXPECT_NE(mkdtemp(pattern.data()), nullptr);
  const fs::path dir{pattern};
  std::string message;
  {
    auto scroll = std::make_shared<xanadu::UserPermascroll>(
        xanadu::UserPermascroll::Config{.storageDir = dir / "scroll"});
    ArenaManifold arena;
    VortexCore core{arena};
    VortexVM vm{core};
    const auto op = vm.mintOpcode(kind);
    xanadu::Store store(scroll);
    try {
      static_cast<void>(
          exportProgram(core, vm, std::vector<CellRef>{op}, store));
    } catch (const std::exception &error) {
      message = error.what();
    }
  }
  std::error_code ignored;
  fs::remove_all(dir, ignored);
  return message;
}

TEST(OpcodeTablesAgreeTest, ExportRefusesExactlyTheRowsThatSayNotExportable) {
  for (const auto &row : opcodeTable) {
    if (row.exportable()) continue;
    EXPECT_EQ(exportError(row.kind), *row.exportRefusal) << row.identifier;
  }
}

// ---------------------------------------------------------------------------
// The VM's operand-count checks
// ---------------------------------------------------------------------------

// A one-step program of @p kind with @p inputs scalar operands and @p outputs
// output slots, stepped once. Operands carry no meaning: a wrong count is
// refused before any is read.
ExecutionResult stepWithOperandCounts(const OpcodeKind kind,
                                      const std::size_t inputs,
                                      const std::size_t outputs) {
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
  const auto op = vm.mintOpcode(kind);
  for (std::size_t index = 0; index < inputs; ++index)
    core.bindInput(op, arena.makeScalarCell(std::int64_t{1}));
  for (std::size_t index = 0; index < outputs; ++index)
    core.bindOutput(op, arena.makeCell());
  const auto cursor = vm.spawnCursor(op, "operands");
  return vm.step(cursor);
}

// Kinds whose VM executor refuses a count other than the row's, by name.
constexpr OpcodeKind kCountChecked[] = {
    OpcodeKind::ProbeLink,    OpcodeKind::ProbeNamedLink,
    OpcodeKind::MaskLinks,    OpcodeKind::MaskProbe,
    OpcodeKind::ShapeHolds,   OpcodeKind::CellOfInt,
    OpcodeKind::IntOfCell,    OpcodeKind::EpochOfCell,
    OpcodeKind::ScalarToText, OpcodeKind::VqlAdd,
    OpcodeKind::BoxScalar,    OpcodeKind::CurrentTimestamp,
    OpcodeKind::ResumeInit,   OpcodeKind::ResumeSet,
    OpcodeKind::RankBegin,    OpcodeKind::IteratorNext,
    OpcodeKind::ApplyPath,    OpcodeKind::ApplyShape,
    OpcodeKind::ShapeProject, OpcodeKind::StreamClear,
    OpcodeKind::GroupBegin,   OpcodeKind::GroupNext,
};

// The VM keeps the legacy 3- and 5-input forms and tolerates a tail; the
// canonical form is 4, or 6 with one filter pair. VAgent's canonical arity is
// only 4/6: a legacy VM form is not automatically a valid VAgent fragment.
TEST(OpcodeTablesAgreeTest, LinkedAcceptedFormsAreSeparateFromVagentArity) {
  for (const std::size_t inputs : {3U, 4U, 5U, 6U, 8U})
    EXPECT_TRUE(acceptsOperands(OpcodeKind::Linked, inputs, 1)) << inputs;
  EXPECT_FALSE(acceptsOperands(OpcodeKind::Linked, 2, 1));
  EXPECT_FALSE(acceptsOperands(OpcodeKind::Linked, 4, 0));
  for (const std::size_t inputs : {4U, 6U})
    EXPECT_TRUE(vagentAcceptsOperands(OpcodeKind::Linked, inputs, 1)) << inputs;
  for (const std::size_t inputs : {3U, 5U, 7U, 8U})
    EXPECT_FALSE(vagentAcceptsOperands(OpcodeKind::Linked, inputs, 1))
        << inputs;
  EXPECT_EQ(opcodeInfo(OpcodeKind::Linked).in.fixed, 4);
  EXPECT_EQ(opcodeInfo(OpcodeKind::Linked).in.stride, 2);
  EXPECT_EQ(opcodeInfo(OpcodeKind::Linked).in.maxGroups,
            std::optional<std::uint8_t>{1});
}

TEST(OpcodeTablesAgreeTest, TheVmRefusesAnOperandCountOtherThanTheRows) {
  for (const auto kind : kCountChecked) {
    const auto &row = opcodeInfo(kind);
    ASSERT_FALSE(row.in.variadic() && row.out.variadic()) << row.identifier;
    // One input too many, and (separately) one output too many.
    for (const auto &[inputs, outputs] :
         {std::pair<std::size_t, std::size_t>{row.in.fixed + 1U, row.out.fixed},
          std::pair<std::size_t, std::size_t>{row.in.fixed,
                                              row.out.fixed + 1U}}) {
      if (row.in.variadic() && inputs != row.in.fixed) continue;
      if (row.out.variadic() && outputs != row.out.fixed) continue;
      const auto result = stepWithOperandCounts(kind, inputs, outputs);
      EXPECT_FALSE(result.success)
          << row.identifier << " accepted " << inputs << "/" << outputs;
    }
  }
}

// Representative counts for an OperandCount: its fixed head, one stride group
// when variadic, and its bounded maximum. Every form gets at least one, and
// bounded forms get both ends.
std::vector<std::size_t> operandCountSamples(const OperandCount shape) {
  std::vector<std::size_t> samples{shape.fixed};
  if (shape.stride != 0) {
    samples.push_back(shape.fixed + shape.stride);
    if (shape.maxGroups)
      samples.push_back(shape.fixed + shape.stride * *shape.maxGroups);
  }
  std::ranges::sort(samples);
  samples.erase(std::ranges::unique(samples).begin(), samples.end());
  return samples;
}

TEST(OpcodeTablesAgreeTest, EveryAcceptedFormIsAcceptedByTheVm) {
  for (const auto &row : opcodeTable) {
    if (row.acceptedForms.empty()) {
      for (const auto inputs : operandCountSamples(row.in))
        for (const auto outputs : operandCountSamples(row.out))
          EXPECT_TRUE(acceptsOperands(row.kind, inputs, outputs))
              << row.identifier << " " << inputs << "/" << outputs;
      continue;
    }
    for (const auto &form : row.acceptedForms) {
      for (const auto inputs : operandCountSamples(form.in)) {
        for (const auto outputs : operandCountSamples(form.out)) {
          const auto found = acceptedFormFor(row.kind, inputs, outputs);
          ASSERT_TRUE(found.has_value())
              << row.identifier << " " << inputs << "/" << outputs;
        }
      }
    }
  }
}

TEST(OpcodeTablesAgreeTest, EveryVagentCanonicalFormIsVmAccepted) {
  for (const auto &row : opcodeTable) {
    if (!xanadu::vagent::vagentValidates(row.kind)) continue;
    const auto in  = vagentInputShape(row.kind);
    const auto out = vagentOutputShape(row.kind);
    for (const auto inputs : operandCountSamples(in)) {
      for (const auto outputs : operandCountSamples(out)) {
        EXPECT_TRUE(vagentAcceptsOperands(row.kind, inputs, outputs))
            << row.identifier << " " << inputs << "/" << outputs;
        EXPECT_TRUE(acceptsOperands(row.kind, inputs, outputs))
            << "VAgent canonical form is not VM accepted: " << row.identifier
            << " " << inputs << "/" << outputs;
      }
    }
  }
}

TEST(OpcodeTablesAgreeTest, TheCentralCheckAdmitsEveryAcceptedForm) {
  for (const auto &row : opcodeTable) {
    if (row.acceptedForms.empty() || row.executorChecksOperands) continue;
    for (const auto &form : row.acceptedForms) {
      for (const auto inputs : operandCountSamples(form.in)) {
        for (const auto outputs : operandCountSamples(form.out)) {
          const auto result = stepWithOperandCounts(row.kind, inputs, outputs);
          EXPECT_EQ(result.errorMessage.find("accepted forms"),
                    std::string::npos)
              << row.identifier << " " << inputs << "/" << outputs << ": "
              << result.errorMessage;
        }
      }
    }
  }
}

struct FormRun {
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
  CellRef op{};
  std::vector<CellRef> outputs;

  ExecutionResult runCells(const OpcodeKind kind,
                           const std::vector<CellRef> &inputs,
                           const std::size_t outputCount) {
    op = vm.mintOpcode(kind);
    for (const auto input : inputs) core.bindInput(op, input);
    outputs.clear();
    for (std::size_t index = 0; index < outputCount; ++index) {
      outputs.push_back(arena.makeCell());
      core.bindOutput(op, outputs.back());
    }
    return vm.step(vm.spawnCursor(op, "accepted-form"));
  }

  ExecutionResult run(const OpcodeKind kind,
                      const std::vector<CellValue> &inputs,
                      const std::size_t outputCount) {
    std::vector<CellRef> cells;
    for (const auto &input : inputs)
      cells.push_back(makeValueCell(arena, input));
    return runCells(kind, cells, outputCount);
  }

  CellRef constant(const CellValue &value) {
    return makeValueCell(arena, value);
  }
};

TEST(OpcodeTablesAgreeTest, LegacyArithmeticAndBooleanFormsExecute) {
  FormRun h;
  auto result = h.run(OpcodeKind::Add, {std::int64_t{5}}, 1);
  ASSERT_TRUE(result.success) << result.errorMessage;
  EXPECT_EQ(h.core.render(h.outputs.front()), CellValue{std::int64_t{5}});

  result = h.run(OpcodeKind::Add,
                 {std::int64_t{2}, std::int64_t{3}, std::int64_t{100}}, 1);
  ASSERT_TRUE(result.success) << result.errorMessage;
  EXPECT_EQ(h.core.render(h.outputs.front()), CellValue{std::int64_t{5}});

  result = h.run(OpcodeKind::Sub, {std::int64_t{5}}, 1);
  ASSERT_TRUE(result.success) << result.errorMessage;
  EXPECT_EQ(h.core.render(h.outputs.front()), CellValue{std::int64_t{-5}});

  result = h.run(OpcodeKind::Sub,
                 {std::int64_t{7}, std::int64_t{3}, std::int64_t{100}}, 1);
  ASSERT_TRUE(result.success) << result.errorMessage;
  EXPECT_EQ(h.core.render(h.outputs.front()), CellValue{std::int64_t{4}});

  result = h.run(OpcodeKind::And, {true, false, true}, 1);
  ASSERT_TRUE(result.success) << result.errorMessage;
  EXPECT_EQ(h.core.render(h.outputs.front()), CellValue{false});

  result = h.run(OpcodeKind::Or, {false, true, false}, 1);
  ASSERT_TRUE(result.success) << result.errorMessage;
  EXPECT_EQ(h.core.render(h.outputs.front()), CellValue{true});

  result = h.run(OpcodeKind::Min,
                 {std::int64_t{3}, std::int64_t{2}, std::int64_t{100}}, 1);
  ASSERT_TRUE(result.success) << result.errorMessage;
  EXPECT_EQ(h.core.render(h.outputs.front()), CellValue{std::int64_t{2}});

  result = h.run(
      OpcodeKind::Clamp,
      {std::int64_t{5}, std::int64_t{0}, std::int64_t{10}, std::int64_t{100}},
      1);
  ASSERT_TRUE(result.success) << result.errorMessage;
  EXPECT_EQ(h.core.render(h.outputs.front()), CellValue{std::int64_t{5}});

  // The stdlib mints routine/acknowledgement shells as Nops with arbitrary
  // operand and result wings.
  result = h.run(OpcodeKind::Nop, {std::int64_t{1}, std::int64_t{2}}, 2);
  EXPECT_TRUE(result.success) << result.errorMessage;
}

// A whole number that does not fit is refused, unless a third operand that is
// true has it wrap around.
TEST(OpcodeTablesAgreeTest, ArithmeticWrapsAroundOnlyWhenAsked) {
  FormRun h;
  constexpr auto lowest  = std::numeric_limits<std::int64_t>::min();
  constexpr auto highest = std::numeric_limits<std::int64_t>::max();
  struct Case {
    OpcodeKind kind;
    std::int64_t left;
    std::int64_t right;
    std::int64_t wrapped;
  };
  for (const auto &[kind, left, right, wrapped] :
       {Case{OpcodeKind::Add, highest, 1, lowest},
        Case{OpcodeKind::Sub, lowest, 1, highest},
        Case{OpcodeKind::Mul, highest, 2, -2},
        Case{OpcodeKind::Div, lowest, -1, lowest},
        Case{OpcodeKind::Mod, lowest, -1, 0}}) {
    SCOPED_TRACE(opcodeInfo(kind).identifier);
    std::vector<CellRef> operands{h.constant(left), h.constant(right)};
    EXPECT_FALSE(h.runCells(kind, operands, 1).success);
    for (const bool wraps : {false, true}) {
      operands.resize(2);
      operands.push_back(h.constant(wraps));
      const auto result = h.runCells(kind, operands, 1);
      EXPECT_EQ(result.success, wraps) << result.errorMessage;
      if (wraps) {
        EXPECT_EQ(h.arena.asInt64(h.outputs.front()), wrapped);
      }
    }
  }
}

TEST(OpcodeTablesAgreeTest, LegacyStructuralFormsExecute) {
  FormRun h;
  const auto anchor = h.arena.makeCell("anchor");
  const auto target = h.arena.makeCell("target");
  const auto dim    = h.core.findOrMintDimension("d.oa-o-link");
  zigzag::expectWritten(h.arena.link(anchor, dim, DimVector::POS, target));

  // Link read (3 inputs/1 output).
  auto result = h.runCells(OpcodeKind::Link,
                           {anchor, dim, h.constant(std::int64_t{1})}, 1);
  ASSERT_TRUE(result.success) << result.errorMessage;
  EXPECT_EQ(h.vm.cellReferenceOf(h.outputs.front()), target);

  // Link write (4 inputs), with and without a result slot, and with a
  // legacy ignored tail. The result is the target, and the link is written.
  const auto written = h.arena.makeCell("written");
  for (const std::size_t inputs : {4U, 5U}) {
    std::vector<CellRef> operands{anchor, dim, h.constant(std::int64_t{1}),
                                  written};
    if (inputs == 5U) operands.push_back(h.constant(std::int64_t{99}));
    for (const std::size_t outputs : {0U, 1U}) {
      const auto before = h.arena.makeCell("before");
      zigzag::expectWritten(h.arena.link(anchor, dim, DimVector::POS, before));
      result = h.runCells(OpcodeKind::Link, operands, outputs);
      ASSERT_TRUE(result.success)
          << inputs << "/" << outputs << ": " << result.errorMessage;
      EXPECT_EQ(h.core.readLink(anchor, dim, false),
                std::optional<CellRef>{written});
    }
  }

  // New: output-less mint, and the pre-bound-output form.
  result = h.runCells(OpcodeKind::New,
                      {anchor, dim, h.constant(std::int64_t{1})}, 0);
  ASSERT_TRUE(result.success) << result.errorMessage;
  EXPECT_TRUE(h.core.readLink(anchor, dim, false).has_value());

  result = h.runCells(OpcodeKind::New,
                      {anchor, dim, h.constant(std::int64_t{1})}, 1);
  ASSERT_TRUE(result.success) << result.errorMessage;
  EXPECT_EQ(h.core.readLink(anchor, dim, false),
            std::optional<CellRef>{h.outputs.front()});

  // Value: whole, offset and slice reads, then a replacement write whose
  // result is discarded (VQL's shape).
  const auto text = h.arena.makeCell("abcdef");
  result          = h.runCells(OpcodeKind::Value, {text}, 1);
  ASSERT_TRUE(result.success) << result.errorMessage;
  result =
      h.runCells(OpcodeKind::Value, {text, h.constant(std::int64_t{1})}, 1);
  ASSERT_TRUE(result.success) << result.errorMessage;
  result = h.runCells(
      OpcodeKind::Value,
      {text, h.constant(std::int64_t{0}), h.constant(std::int64_t{2})}, 1);
  ASSERT_TRUE(result.success) << result.errorMessage;
  result = h.runCells(
      OpcodeKind::Value,
      {text, h.constant(std::int64_t{0}), h.constant(std::int64_t{-1}),
       h.constant(CellValue{std::string{"xy"}}), h.constant(std::int64_t{99})},
      0);
  ASSERT_TRUE(result.success) << result.errorMessage;
  EXPECT_EQ(h.core.render(text), CellValue{std::string{"xy"}});

  // Break and Splice are effects for VQL and the mutation-group/P15 paths:
  // their result slots are discarded.
  result = h.runCells(OpcodeKind::Break,
                      {anchor, dim, h.constant(std::int64_t{1})}, 0);
  EXPECT_TRUE(result.success) << result.errorMessage;
  result = h.runCells(
      OpcodeKind::Splice,
      {text, h.constant(std::int64_t{0}), h.constant(std::int64_t{1}),
       h.constant(CellValue{std::string{"Q"}}), h.constant(std::int64_t{99})},
      0);
  EXPECT_TRUE(result.success) << result.errorMessage;

  // VQL's absent `let` source is a one-input Bind declaration; Unify's
  // boolean is discarded by the C++ logic caller.
  result = h.runCells(OpcodeKind::Bind,
                      {h.constant(CellValue{std::string{"unbound"}})}, 0);
  EXPECT_TRUE(result.success) << result.errorMessage;
  result = h.runCells(OpcodeKind::Unify, {anchor, target}, 0);
  EXPECT_TRUE(result.success) << result.errorMessage;
}

TEST(OpcodeTablesAgreeTest, LegacyAssertAndLinkedFormsExecute) {
  FormRun h;
  auto result = h.run(OpcodeKind::Assert, {true}, 0);
  EXPECT_TRUE(result.success) << result.errorMessage;
  result = h.run(OpcodeKind::Assert, {true, std::string{"diagnostic"}}, 0);
  EXPECT_TRUE(result.success) << result.errorMessage;
  result =
      h.run(OpcodeKind::Assert, {false, std::string{"expected diagnostic"}}, 0);
  EXPECT_FALSE(result.success);
  EXPECT_EQ(result.errorMessage, "expected diagnostic");

  const auto anchor = h.arena.makeCell("anchor");
  const auto member = h.arena.makeCell("member");
  const auto dim    = h.core.findOrMintDimension("d.oa-o-linked");
  const auto filter = h.core.findOrMintDimension("d.oa-o-filter");
  zigzag::expectWritten(h.arena.link(anchor, dim, DimVector::POS, member));
  zigzag::expectWritten(h.arena.link(member, filter, DimVector::POS, anchor));

  // Legacy 3-input read, canonical 4, the 5-input ignored tail, one filter
  // pair, and a legacy tail after the filter.
  for (const std::size_t inputs : {3U, 4U, 5U, 6U, 8U}) {
    std::vector<CellRef> operands{anchor, dim, h.constant(std::int64_t{1})};
    if (inputs >= 4U) operands.push_back(h.constant(false));
    if (inputs >= 5U) operands.push_back(h.constant(std::int64_t{77}));
    if (inputs >= 6U) {
      operands[4] = filter;
      operands.push_back(h.constant(std::int64_t{1}));
    }
    if (inputs >= 7U) operands.push_back(h.constant(std::int64_t{88}));
    if (inputs >= 8U) operands.push_back(h.constant(std::int64_t{89}));
    ASSERT_EQ(operands.size(), inputs);
    result = h.runCells(OpcodeKind::Linked, operands, 1);
    ASSERT_TRUE(result.success) << inputs << ": " << result.errorMessage;
    EXPECT_TRUE(h.arena.linked(h.outputs.front(), h.core.dims().grab, false)
                    .has_value());
  }

  // The 5-input legacy form has no filter dimension at operand 4; 6 does.
  EXPECT_TRUE(operandNamesDimension(OpcodeKind::Linked, 5, 1, 1));
  EXPECT_FALSE(operandNamesDimension(OpcodeKind::Linked, 5, 1, 4));
  EXPECT_TRUE(operandNamesDimension(OpcodeKind::Linked, 6, 1, 4));
}

TEST(OpcodeTablesAgreeTest, NegAbsNotRefuseTheZeroInputForm) {
  for (const auto &[kind, expected] :
       {std::pair{OpcodeKind::Neg, CellValue{std::int64_t{3}}},
        std::pair{OpcodeKind::Abs, CellValue{std::int64_t{3}}},
        std::pair{OpcodeKind::Not, CellValue{false}}}) {
    FormRun h;
    auto result = h.run(kind, {}, 1);
    EXPECT_FALSE(result.success) << opcodeInfo(kind).identifier;
    EXPECT_NE(result.errorMessage.find("rejects 0 input"), std::string::npos)
        << result.errorMessage;
    result = h.run(kind, {std::int64_t{-3}}, 1);
    ASSERT_TRUE(result.success) << result.errorMessage;
    EXPECT_EQ(h.core.render(h.outputs.front()), expected)
        << opcodeInfo(kind).identifier;
  }
}

TEST(OpcodeTablesAgreeTest, MakeTermAtomCutAndApplyLensForms) {
  FormRun h;
  auto result = h.run(OpcodeKind::MakeTerm, {std::string{"atom"}}, 1);
  EXPECT_TRUE(result.success) << result.errorMessage;
  // Cut takes exactly its barrier and writes nothing; the zero-input and
  // output-carrying forms are refused, not defaulted.
  result = h.run(OpcodeKind::Cut, {std::int64_t{0}}, 0);
  EXPECT_TRUE(result.success) << result.errorMessage;
  result = h.run(OpcodeKind::Cut, {}, 0);
  EXPECT_FALSE(result.success);
  EXPECT_NE(result.errorMessage.find("Cut rejects 0 input"), std::string::npos)
      << result.errorMessage;
  result = h.run(OpcodeKind::Cut, {std::int64_t{0}}, 1);
  EXPECT_FALSE(result.success);

  EXPECT_TRUE(acceptsOperands(OpcodeKind::ApplyLens, 2, 1));
  EXPECT_TRUE(acceptsOperands(OpcodeKind::ApplyLens, 3, 1));
  EXPECT_FALSE(acceptsOperands(OpcodeKind::ApplyLens, 4, 1));
  EXPECT_FALSE(vagentAcceptsOperands(OpcodeKind::ApplyLens, 2, 1));
}

// ---------------------------------------------------------------------------
// Both front ends print the one mnemonic
// ---------------------------------------------------------------------------

// A chain of one op of every kind along +d.spin, entered at the first.
template <typename Compiler> std::string disassembleEveryOpcode() {
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
  std::optional<CellRef> first;
  std::optional<CellRef> previous;
  for (const auto &row : opcodeTable) {
    const auto op = vm.mintOpcode(row.kind);
    if (previous)
      zigzag::expectWritten(
          arena.link(*previous, core.dims().spin, DimVector::POS, op));
    else
      first = op;
    previous = op;
  }
  Compiler compiler(core, vm);
  return compiler.disassemble(first, opcodeCount + 1);
}

template <typename Compiler> void expectEveryRowPrinted(const char *front) {
  const auto listing = disassembleEveryOpcode<Compiler>();
  for (const auto &row : opcodeTable)
    EXPECT_THAT(listing, HasSubstr("#" + std::string{row.name}))
        << front << " omits " << row.identifier;
  EXPECT_EQ(listing.find(unnamedOpcodeText), std::string::npos) << front;
}

TEST(OpcodeTablesAgreeTest, VqlPrintsTheRowsMnemonicForEveryOrdinal) {
  expectEveryRowPrinted<xanadu::vql::VQLCompiler>("VQL");
}

TEST(OpcodeTablesAgreeTest, VplPrintsTheRowsMnemonicForEveryOrdinal) {
  expectEveryRowPrinted<xanadu::vpl::VPLCompiler>("VPL");
}

TEST(OpcodeTablesAgreeTest, TheTwoFrontEndsListEveryOpcodeIdentically) {
  // The labels differ (each compiler labels what it emits); an unlabelled
  // chain prints the same mnemonics in the same order from either.
  const auto names = [](const std::string &listing) {
    std::vector<std::string> mnemonics;
    for (std::size_t at = listing.find(" #"); at != std::string::npos;
         at             = listing.find(" #", at + 1)) {
      const auto end = listing.find_first_of(" \n", at + 2);
      mnemonics.push_back(listing.substr(at + 2, end - at - 2));
    }
    return mnemonics;
  };
  EXPECT_EQ(names(disassembleEveryOpcode<xanadu::vql::VQLCompiler>()),
            names(disassembleEveryOpcode<xanadu::vpl::VPLCompiler>()));
}

TEST(OpcodeTablesAgreeTest, HaltIsAZeroOperandTerminal) {
  const auto &row = opcodeInfo(OpcodeKind::Halt);
  EXPECT_EQ(row.in.fixed, 0);
  EXPECT_FALSE(row.in.variadic());
  EXPECT_EQ(row.out.fixed, 0);
  EXPECT_FALSE(row.out.variadic());
  EXPECT_TRUE(row.acceptedForms.empty());
  EXPECT_TRUE(acceptsOperands(OpcodeKind::Halt, 0, 0));
  EXPECT_FALSE(acceptsOperands(OpcodeKind::Halt, 1, 0));
  EXPECT_FALSE(acceptsOperands(OpcodeKind::Halt, 0, 1));
}

TEST(OpcodeTablesAgreeTest, TheVmRefusesAHaltOperandWingInStepAndRun) {
  for (const bool output : {false, true}) {
    for (const bool useRun : {false, true}) {
      ArenaManifold arena;
      VortexCore core{arena};
      VortexVM vm{core};
      const auto halt = vm.mintOpcode(OpcodeKind::Halt);
      if (output)
        core.bindOutput(halt, arena.makeCell());
      else
        core.bindInput(halt, arena.makeScalarCell(std::int64_t{7}));
      const auto cursor = vm.spawnCursor(halt, "halt-operand");
      const auto result = useRun ? vm.run(cursor, 10) : vm.step(cursor);
      EXPECT_FALSE(result.success) << "run=" << useRun << " output=" << output;
      ASSERT_TRUE(result.failingClause);
      EXPECT_EQ(*result.failingClause, halt);
      EXPECT_NE(result.errorMessage.find("Halt"), std::string::npos);
    }
  }
}

} // namespace
} // namespace zigzag::vortex
