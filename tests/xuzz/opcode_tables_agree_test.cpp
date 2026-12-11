/**
 * @file opcode_tables_agree_test.cpp
 * @brief Every consumer of the opcode descriptor table reads it.
 *
 * The table (vortex/opcode_table.hpp) describes each opcode once, and the VM
 * decode, the mesh decode and purity allowlist, export, raw stdlib calls,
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
#include <memory>
#include <set>
#include <string>
#include <string_view>

#include "../support/scratch_dir.hpp"
#include "common/xanadu/bencode.hpp"
#include "common/xanadu/provenance.hpp"
#include "common/xanadu/store.hpp"
#include "common/xanadu/user_permascroll.hpp"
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
  EXPECT_EQ(eligible, 25U);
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
  const auto result = mesh::evaluate(
      mesh::Frontend::Vortex, artifactNaming(static_cast<OpcodeKind>(ordinal)),
      kMeshBudget);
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
// Export and raw stdlib calls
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

TEST(OpcodeTablesAgreeTest, RawStdlibCallsRefuseWhatTheRowsRefuse) {
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
  VortexStdLib stdlib{core, vm};
  for (const auto &row : opcodeTable) {
    if (!row.rawCallRefusal) continue;
    const auto opcode = vm.mintOpcode(row.kind);
    try {
      static_cast<void>(stdlib.call(opcode, {}));
      ADD_FAILURE() << row.identifier << " was not refused";
    } catch (const std::invalid_argument &error) {
      EXPECT_EQ(std::string{error.what()}, *row.rawCallRefusal)
          << row.identifier;
    }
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
    OpcodeKind::ProbeLink,    OpcodeKind::VqlFieldProbe,
    OpcodeKind::VqlMaskLinks, OpcodeKind::VqlMaskProbe,
    OpcodeKind::ShapeHolds,   OpcodeKind::CellOfInt,
    OpcodeKind::IntOfCell,    OpcodeKind::EpochOfCell,
    OpcodeKind::VqlString,    OpcodeKind::VqlAdd,
    OpcodeKind::VqlBoxScalar, OpcodeKind::CurrentTimestamp,
    OpcodeKind::ResumeInit,   OpcodeKind::ResumeSet,
    OpcodeKind::RankBegin,    OpcodeKind::IteratorNext,
    OpcodeKind::ApplyPath,    OpcodeKind::ApplyShape,
    OpcodeKind::ShapeProject, OpcodeKind::StreamClear,
    OpcodeKind::GroupBegin,   OpcodeKind::GroupNext,
};

// The compilers emit Linked with four operands, or six when the step has a
// filter (subject, dimension, direction, follow, then the filter's dimension
// and direction). The row is what export and vagent's validate consult, so it
// must say both forms; it cannot say "exactly 4 or 6", so a group of two after
// the head is the nearest honest statement.
TEST(OpcodeTablesAgreeTest, LinkedAcceptsTheFilterPairAndNothingBetween) {
  EXPECT_TRUE(acceptsOperands(OpcodeKind::Linked, 4, 1));
  EXPECT_TRUE(acceptsOperands(OpcodeKind::Linked, 6, 1));
  EXPECT_FALSE(acceptsOperands(OpcodeKind::Linked, 3, 1));
  EXPECT_FALSE(acceptsOperands(OpcodeKind::Linked, 5, 1));
  EXPECT_FALSE(acceptsOperands(OpcodeKind::Linked, 6, 2));
  EXPECT_EQ(opcodeInfo(OpcodeKind::Linked).in.fixed, 4);
  EXPECT_EQ(opcodeInfo(OpcodeKind::Linked).in.stride, 2);
}

TEST(OpcodeTablesAgreeTest, TheVmRefusesAnOperandCountOtherThanTheRows) {
  for (const auto kind : kCountChecked) {
    const auto &row = opcodeInfo(kind);
    ASSERT_FALSE(row.in.variadic() && row.out.variadic()) << row.identifier;
    // One input too many, and (separately) one output too many.
    for (const auto [inputs, outputs] :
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

} // namespace
} // namespace zigzag::vortex
