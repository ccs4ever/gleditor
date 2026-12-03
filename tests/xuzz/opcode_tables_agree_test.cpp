/**
 * @file opcode_tables_agree_test.cpp
 * @brief Every table that names an opcode agrees on how far the numbering
 *        runs: the VM decode, the mesh decode, the VQL and VPL mnemonics and
 *        vagent's validate ceiling.
 *
 * Opcode numbers are append-only and serialized, so a new opcode that one
 * table does not know is decoded by one layer and called unknown by the next.
 * These checks walk every ordinal up to the top one instead of naming the
 * latest opcodes, so the next addition is caught without editing this file.
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <set>
#include <string>
#include <string_view>

#include "common/xanadu/bencode.hpp"
#include "common/xanadu/provenance.hpp"
#include "common/xanadu/vagent/meta.hpp"
#include "common/xanadu/vortex/mesh_evaluator.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vpl/compiler.hpp"
#include "common/xanadu/vql/compiler.hpp"

namespace zigzag::vortex {
namespace {

namespace mesh = zigzag::vortex::mesh;
using Wire     = xanadu::bencode::Value;

constexpr auto kTopKind              = OpcodeKind::ShapeProject;
constexpr auto kTopOrdinal           = static_cast<std::int64_t>(kTopKind);
constexpr std::int64_t kOrdinalSpace = 256; // OpcodeKind is a uint8_t

constexpr std::string_view kUnknownMnemonic = "UNKNOWN";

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

bool meshCallsUnknown(const std::int64_t ordinal) {
  const auto result = mesh::evaluate(
      mesh::Frontend::Vortex, artifactNaming(static_cast<OpcodeKind>(ordinal)),
      kMeshBudget);
  return !result && result.error().find("Unknown Vortex artifact opcode") !=
                        std::string::npos;
}

TEST(OpcodeTablesAgreeTest, TheVmDecodesExactlyTheOrdinalsUpToTheTopOne) {
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
  for (std::int64_t ordinal = 0; ordinal < kOrdinalSpace; ++ordinal)
    EXPECT_EQ(vm.getOpcodeKind(arena.makeScalarCell(ordinal)).has_value(),
              ordinal <= kTopOrdinal)
        << "ordinal " << ordinal;
}

TEST(OpcodeTablesAgreeTest, TheMeshDecodeStopsWhereTheVmDecodeDoes) {
  for (std::int64_t ordinal = 0; ordinal <= kTopOrdinal + 1; ++ordinal)
    EXPECT_EQ(meshCallsUnknown(ordinal), ordinal > kTopOrdinal)
        << "ordinal " << ordinal;
}

// Ordinals a front end has never named, recorded as they stood when this
// check was written (VPL emits a small subset; VQL's three are a gap, not a
// choice). The list may only shrink: a new opcode missing from a table is
// not on it, so it fails here.
bool vplNeverNamed(const std::int64_t ordinal) {
  constexpr std::int64_t firstGap = 47, lastGap = 80;
  constexpr std::int64_t named[] = {67, 68};
  return ordinal >= firstGap && ordinal <= lastGap &&
         std::ranges::find(named, ordinal) == std::end(named);
}
bool vqlNeverNamed(const std::int64_t ordinal) {
  constexpr std::int64_t gaps[] = {80, 93, 94};
  return std::ranges::find(gaps, ordinal) != std::end(gaps);
}

TEST(OpcodeTablesAgreeTest, VqlAndVplNameEveryOrdinalUpToTheTopOneOnceEach) {
  std::set<std::string> vqlNames;
  std::set<std::string> vplNames;
  for (std::int64_t ordinal = 0; ordinal <= kTopOrdinal; ++ordinal) {
    const auto kind = static_cast<OpcodeKind>(ordinal);
    const std::string vql{xanadu::vql::VQLCompiler::opcodeMnemonic(kind)};
    const std::string vpl{xanadu::vpl::VPLCompiler::opcodeMnemonic(kind)};
    EXPECT_EQ(vql == kUnknownMnemonic, vqlNeverNamed(ordinal))
        << "VQL name table, ordinal " << ordinal << ": " << vql;
    EXPECT_EQ(vpl == kUnknownMnemonic, vplNeverNamed(ordinal))
        << "VPL name table, ordinal " << ordinal << ": " << vpl;
    if (vql != kUnknownMnemonic)
      EXPECT_TRUE(vqlNames.insert(vql).second)
          << "VQL names two ordinals " << vql;
    if (vpl != kUnknownMnemonic)
      EXPECT_TRUE(vplNames.insert(vpl).second)
          << "VPL names two ordinals " << vpl;
  }
}

TEST(OpcodeTablesAgreeTest, NoNameTableNamesAnOrdinalPastTheTopOne) {
  for (std::int64_t ordinal = kTopOrdinal + 1; ordinal < kOrdinalSpace;
       ++ordinal) {
    const auto kind = static_cast<OpcodeKind>(ordinal);
    EXPECT_EQ(xanadu::vql::VQLCompiler::opcodeMnemonic(kind), kUnknownMnemonic)
        << ordinal;
    EXPECT_EQ(xanadu::vpl::VPLCompiler::opcodeMnemonic(kind), kUnknownMnemonic)
        << ordinal;
  }
}

TEST(OpcodeTablesAgreeTest, VagentsCeilingIsTheTopOrdinal) {
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
  auto binds = xanadu::vagent::mintMetaBindSet(arena, core, arena.makeCell(),
                                               arena.makeCell());
  ASSERT_TRUE(binds.has_value());
  EXPECT_EQ(arena.asInt64(binds->validate.linkedCeiling), kTopOrdinal);
}

} // namespace
} // namespace zigzag::vortex
