// ext.sandbox (vortex-module-abi-extensions.md §4, OAF-35, PR-26): the three
// opcode profiles and the golden file that pins Isolated, strict opcode
// decoding in the VM, the refusals by name, the per-instance quota, and what
// the sandbox does not stop.
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/vagent/decls.hpp"
#include "common/xanadu/vagent/frontend.hpp"
#include "common/xanadu/vortex/module_extensions.hpp"
#include "common/xanadu/vortex/module_sandbox.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/vql/contract_executor.hpp"
#include "module_package_support.hpp"

namespace module_test {
namespace {

using test_support::AbiFixture;
using ::testing::HasSubstr;

constexpr std::string_view kContract = "vql.contract-executor";

SandboxProfile profile(const OpcodeProfile opcodes,
                       std::vector<std::string> services = {},
                       const BudgetLimit &lifetime       = {}) {
  return SandboxProfile{.opcodes  = opcodes,
                        .services = std::move(services),
                        .lifetime = lifetime};
}

// -- the golden file ----------------------------------------------------------

struct GoldenLine {
  std::string identifier;
  bool allow{};
  std::string reason;
};
/// Every line of a file, by ordinal, so a duplicate is visible.
using Golden = std::map<std::size_t, std::vector<GoldenLine>>;

Golden parseGolden(std::istream &in) {
  Golden out;
  std::string line;
  while (std::getline(in, line)) {
    if (line.empty() || line.front() == '#') continue;
    std::istringstream fields{line};
    std::size_t ordinal{};
    std::string identifier, verdict, reason, extra;
    fields >> ordinal >> identifier >> verdict >> reason;
    EXPECT_FALSE(fields.fail()) << "malformed line: " << line;
    EXPECT_FALSE(static_cast<bool>(fields >> extra))
        << "text after the reason: " << line;
    EXPECT_TRUE(verdict == "allow" || verdict == "deny") << line;
    out[ordinal].push_back({identifier, verdict == "allow", reason});
  }
  return out;
}

Golden readGolden() {
  std::ifstream in("tests/samples/vortex/sandbox_isolated.txt");
  EXPECT_TRUE(in.is_open()) << "run the tests from the repository root";
  return parseGolden(in);
}

/// The ordinals of the opcode table that @p golden has no line for.
std::vector<std::size_t> unclassified(const Golden &golden) {
  std::vector<std::size_t> out;
  for (std::size_t ordinal = 0; ordinal < opcodeCount; ++ordinal)
    if (!golden.contains(ordinal)) out.push_back(ordinal);
  return out;
}

TEST(SandboxGoldenTest, EveryRowOfTheTableHasOneLineAndTheCodeAgreesWithIt) {
  const Golden golden = readGolden();
  EXPECT_EQ(unclassified(golden), std::vector<std::size_t>{})
      << "a row was appended to the opcode table: classify it in "
         "tests/samples/vortex/sandbox_isolated.txt and in isolatedDecision()";
  EXPECT_EQ(golden.size(), opcodeCount) << "a line names no row of the table";
  for (const auto &row : opcodeTable) {
    const auto found = golden.find(static_cast<std::size_t>(row.kind));
    if (found == golden.end()) continue; // reported above
    ASSERT_EQ(found->second.size(), 1U) << row.identifier;
    const auto &line    = found->second.front();
    const auto decision = isolatedDecision(row.kind);
    EXPECT_EQ(line.identifier, row.identifier);
    EXPECT_EQ(decision.allow, line.allow) << row.identifier;
    EXPECT_EQ(decision.reason, line.reason) << row.identifier;
    EXPECT_NE(decision.reason, "unclassified")
        << row.identifier << " has no decision in module_sandbox.cpp";
  }
}

TEST(SandboxGoldenTest,
     NoAllowedRowReadsHostStateOrChoosesItsTargetOrHeadLate) {
  std::size_t allowed = 0;
  std::size_t denied  = 0;
  for (const auto &row : opcodeTable) {
    if (!isolatedDecision(row.kind).allow) {
      ++denied;
      continue;
    }
    ++allowed;
    EXPECT_FALSE(row.readsHostState) << row.identifier;
    EXPECT_FALSE(row.controlTarget && row.controlTarget->viaReference)
        << row.identifier;
    EXPECT_FALSE(row.headOperand.has_value()) << row.identifier;
  }
  // Pinned so a changed decision shows up in review, with the file.
  EXPECT_EQ(allowed, 111U);
  EXPECT_EQ(denied, 33U);
}

TEST(SandboxGoldenTest, TheRowsTheDesignNamesAreDenied) {
  for (const auto kind : {OpcodeKind::PinHistorical, OpcodeKind::JumpIndirect,
                          OpcodeKind::RunCall, OpcodeKind::RunResume,
                          OpcodeKind::CurrentTimestamp, OpcodeKind::Hypertime,
                          OpcodeKind::CellOfInt, OpcodeKind::IntOfCell,
                          OpcodeKind::RelationNext, OpcodeKind::DimByName})
    EXPECT_FALSE(isolatedDecision(kind).allow) << opcodeInfo(kind).identifier;
  // PinHistorical sets only `stream`, so no flag would have denied it.
  EXPECT_FALSE(opcodeInfo(OpcodeKind::PinHistorical).readsHostState);
  EXPECT_EQ(isolatedDecision(OpcodeKind::PinHistorical).reason, "host-space");
  for (const auto &row : opcodeTable)
    if (row.readsHostState)
      EXPECT_FALSE(isolatedDecision(row.kind).allow) << row.identifier;
}

TEST(SandboxGoldenTest, AnAppendedRowIsDeniedAndTheGuardSeesAMissingLine) {
  const auto appended = static_cast<OpcodeKind>(opcodeCount);
  EXPECT_FALSE(isolatedDecision(appended).allow);
  EXPECT_EQ(isolatedDecision(appended).reason, "unclassified");
  const ExtensionRegistry none;
  const OpcodeInfo row{.kind = appended, .identifier = "Appended"};
  const auto denial = rowDenial(row, OpcodeProfile::Isolated, {}, none);
  ASSERT_TRUE(denial);
  EXPECT_EQ(denial->reason, RefusalReason::OpcodeForbidden);
  EXPECT_THAT(denial->why, HasSubstr("unclassified"));

  // The check the guard test makes, run over a file that lost two lines.
  Golden golden = readGolden();
  golden.erase(0);
  golden.erase(opcodeCount - 1);
  EXPECT_EQ(unclassified(golden),
            (std::vector<std::size_t>{0, opcodeCount - 1}));
}

// -- the profiles -------------------------------------------------------------

TEST(SandboxProfileTest,
     SealedIsTheMeshAllowlistLessRowsThatNeedAnExtOrService) {
  const ExtensionRegistry none;
  std::size_t mesh   = 0;
  std::size_t sealed = 0;
  for (const auto &row : opcodeTable) {
    const bool expected = row.meshRunnable && row.extension.empty() &&
                          row.requiresService.empty();
    EXPECT_EQ(!rowDenial(row, OpcodeProfile::Sealed, {}, none).has_value(),
              expected)
        << row.identifier;
    mesh += row.meshRunnable ? 1 : 0;
    sealed += expected ? 1 : 0;
  }
  // meshRunnable is what the sealed-artifact evaluator accepts (pinned by
  // OpcodeTablesAgreeTest). The two contract rows are the difference: a sealed
  // artifact is decoded where no service is installed.
  EXPECT_EQ(mesh, 69U);
  EXPECT_EQ(sealed, 67U);
  for (const auto kind :
       {OpcodeKind::MatchContract, OpcodeKind::RequireContract}) {
    EXPECT_TRUE(opcodeInfo(kind).meshRunnable);
    const std::vector<std::string> listed{std::string{kContract}};
    EXPECT_TRUE(
        rowDenial(opcodeInfo(kind), OpcodeProfile::Sealed, listed, none))
        << "listing a service does not make a row sealable";
  }
}

TEST(SandboxProfileTest,
     FullAdmitsEveryRowExceptAServiceNotListedOrAnExtNotOn) {
  ExtensionRegistry registry;
  for (const auto &row : opcodeTable)
    EXPECT_EQ(rowDenial(row, OpcodeProfile::Full, {}, registry).has_value(),
              !row.requiresService.empty() || !row.extension.empty())
        << row.identifier;

  const auto &match = opcodeInfo(OpcodeKind::MatchContract);
  EXPECT_EQ(match.requiresService, kContract);
  EXPECT_EQ(opcodeInfo(OpcodeKind::RequireContract).requiresService, kContract);
  const auto refused = rowDenial(match, OpcodeProfile::Full, {}, registry);
  ASSERT_TRUE(refused);
  EXPECT_EQ(refused->reason, RefusalReason::ServiceForbidden);
  EXPECT_THAT(refused->why, HasSubstr("vql.contract-executor"));
  const std::vector<std::string> other{"some.other-service"};
  EXPECT_TRUE(rowDenial(match, OpcodeProfile::Full, other, registry))
      << "a service the row does not name is no grant";
  const std::vector<std::string> listed{std::string{kContract}};
  EXPECT_FALSE(rowDenial(match, OpcodeProfile::Full, listed, registry));

  // A row of an extension: admitted only where the runtime has enabled it.
  const OpcodeInfo extRow{
      .kind = OpcodeKind::Add, .identifier = "Ext", .extension = "ext.row"};
  const auto off = rowDenial(extRow, OpcodeProfile::Full, {}, registry);
  ASSERT_TRUE(off);
  EXPECT_EQ(off->reason, RefusalReason::OpcodeForbidden);
  EXPECT_THAT(off->why, HasSubstr("ext.row"));
  registry.enable("ext.row");
  EXPECT_FALSE(rowDenial(extRow, OpcodeProfile::Full, {}, registry));
  EXPECT_FALSE(rowDenial(extRow, OpcodeProfile::Isolated, {}, registry))
      << "Add is allowed by the golden file, and the extension is on";
}

TEST(SandboxProfileTest, IsolatedIsTheGoldenFileAndStillGatesServices) {
  const ExtensionRegistry none;
  const std::vector<std::string> listed{std::string{kContract}};
  for (const auto &row : opcodeTable) {
    const bool golden = isolatedDecision(row.kind).allow;
    // A row of an extension the runtime has not enabled is denied whatever the
    // golden file says: the file classifies the row, the registry admits it.
    EXPECT_EQ(rowDenial(row, OpcodeProfile::Isolated, {}, none).has_value(),
              !golden || !row.requiresService.empty() || !row.extension.empty())
        << row.identifier;
    EXPECT_EQ(rowDenial(row, OpcodeProfile::Isolated, listed, none).has_value(),
              !golden || !row.extension.empty())
        << row.identifier;
  }
}

TEST(SandboxProfileTest, ProfileNamesAreStable) {
  EXPECT_EQ(profileName(OpcodeProfile::Sealed), "Sealed");
  EXPECT_EQ(profileName(OpcodeProfile::Isolated), "Isolated");
  EXPECT_EQ(profileName(OpcodeProfile::Full), "Full");
}

// -- the check over a module's op enumeration ---------------------------------

std::vector<OpRow> rowsOf(const std::vector<OpcodeKind> &kinds) {
  std::vector<OpRow> rows;
  CellRef cell = 100;
  for (const auto kind : kinds)
    rows.push_back({.op = cell++, .ordinal = static_cast<std::int64_t>(kind)});
  return rows;
}

TEST(SandboxCheckTest, TheFirstViolationNamesTheModuleThePositionAndTheRow) {
  const ExtensionRegistry none;
  const auto rows =
      rowsOf({OpcodeKind::Add, OpcodeKind::Halt, OpcodeKind::CellOfInt});
  const auto isolated = checkOpcodeProfile(
      rows, "lib:probe", profile(OpcodeProfile::Isolated), none);
  ASSERT_FALSE(isolated);
  EXPECT_EQ(isolated.error().kind, FaultKind::Refused);
  EXPECT_EQ(refusalOf(isolated.error()), RefusalReason::OpcodeForbidden);
  EXPECT_THAT(isolated.error().message,
              testing::AllOf(HasSubstr("lib:probe"), HasSubstr("op 2"),
                             HasSubstr("CellOfInt"), HasSubstr("ordinal 97"),
                             HasSubstr("Isolated")));
  EXPECT_TRUE(checkOpcodeProfile(rows, "lib:probe",
                                 profile(OpcodeProfile::Full), none));
  const auto sealed = checkOpcodeProfile(rows, "lib:probe",
                                         profile(OpcodeProfile::Sealed), none);
  ASSERT_FALSE(sealed);
  EXPECT_THAT(sealed.error().message, HasSubstr("CellOfInt"));
}

TEST(SandboxCheckTest, AServiceNeedsTheProfileToListItAndIsRecordedOnce) {
  const ExtensionRegistry none;
  const auto rows = rowsOf({OpcodeKind::Add, OpcodeKind::MatchContract,
                            OpcodeKind::RequireContract});
  const auto bare = checkOpcodeProfile(rows, "lib:contract",
                                       profile(OpcodeProfile::Full), none);
  ASSERT_FALSE(bare);
  EXPECT_EQ(refusalOf(bare.error()), RefusalReason::ServiceForbidden);
  EXPECT_THAT(bare.error().message, HasSubstr("MatchContract"));
  const auto listed = checkOpcodeProfile(
      rows, "lib:contract",
      profile(OpcodeProfile::Full, {std::string{kContract}}), none);
  ASSERT_TRUE(listed) << listed.error().message;
  EXPECT_EQ(*listed, std::vector<std::string>{std::string{kContract}});
}

TEST(SandboxCheckTest, AHostRequestNeedsItsServiceListedByName) {
  // The request names a service, and that name is what a profile allows.
  zigzag::vortex::WorkerContext w;
  const CellRef ask = w.vm.mintOpcode(OpcodeKind::HostRequest, "#TEST");
  w.core.bindInput(ask, w.arena.makeCell("output"));
  const ExtensionRegistry none;
  const std::vector<OpRow> rows{opRowOf(w.core, ask)};
  const auto bare =
      checkOpcodeProfile(rows, "lib:say", profile(OpcodeProfile::Full), none);
  ASSERT_FALSE(bare);
  EXPECT_EQ(refusalOf(bare.error()), RefusalReason::ServiceForbidden);
  EXPECT_THAT(bare.error().message, HasSubstr("host.output"));
  EXPECT_FALSE(checkOpcodeProfile(
      rows, "lib:say", profile(OpcodeProfile::Full, {"host.input"}), none));
  const auto listed = checkOpcodeProfile(
      rows, "lib:say", profile(OpcodeProfile::Full, {"host.output"}), none);
  ASSERT_TRUE(listed) << listed.error().message;
  EXPECT_EQ(*listed, std::vector<std::string>{"host.output"});
  EXPECT_FALSE(checkOpcodeProfile(
      rows, "lib:say", profile(OpcodeProfile::Isolated, {"host.output"}),
      none));
  const CellRef unnamed = w.vm.mintOpcode(OpcodeKind::HostRequest, "#TEST");
  w.core.bindInput(unnamed, w.arena.makeCell());
  const std::vector<OpRow> hidden{opRowOf(w.core, unnamed)};
  EXPECT_FALSE(checkOpcodeProfile(
      hidden, "lib:say", profile(OpcodeProfile::Full, {"host.output"}), none));
}

TEST(SandboxCheckTest, ACellThatIsNoRowOfTheTableIsRefusedNotAdmitted) {
  const ExtensionRegistry none;
  const std::vector<OpRow> rows{{.op = 7, .ordinal = std::nullopt},
                                {.op = 8, .ordinal = std::int64_t{9999}}};
  const auto refused =
      checkOpcodeProfile(rows, "lib:x", profile(OpcodeProfile::Full), none);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refusalOf(refused.error()), RefusalReason::OpcodeForbidden);
  const std::vector<OpRow> beyond{{.op = 8, .ordinal = std::int64_t{9999}}};
  EXPECT_FALSE(
      checkOpcodeProfile(beyond, "lib:x", profile(OpcodeProfile::Full), none));
}

TEST(SandboxCheckTest,
     TheModuleGateNowNeedsTheContractServiceListedForTheRows) {
  const auto rows = rowsOf({OpcodeKind::MatchContract});
  const auto bare = checkOpcodeRows(rows, "lib:c", {}, {});
  ASSERT_TRUE(bare);
  EXPECT_EQ(bare->kind, FaultKind::Malformed);
  EXPECT_THAT(bare->message, HasSubstr("vql.contract-executor"));
  const std::vector<ServiceRequirement> services{
      {.service = std::string{kContract}, .minVersion = 1, .required = true}};
  EXPECT_FALSE(checkOpcodeRows(rows, "lib:c", {}, services));
}

// -- an instance's state ------------------------------------------------------

TEST(SandboxStateTest,
     ServicesTheInstanceMayNoLongerUseRefuseBeforeAnythingRuns) {
  SandboxState state{.profile   = profile(OpcodeProfile::Full, {"svc.a"}),
                     .used      = {"svc.a", "svc.b"},
                     .remainder = {}};
  const auto refused = checkServices(state);
  ASSERT_TRUE(refused);
  EXPECT_EQ(refused->kind, FaultKind::Refused);
  EXPECT_EQ(refusalOf(*refused), RefusalReason::ServiceForbidden);
  EXPECT_THAT(refused->message, HasSubstr("svc.b"));
  state.used = {"svc.a"};
  EXPECT_FALSE(checkServices(state));
}

TEST(SandboxStateTest, ADimensionAtZeroIsABudgetFaultThatNamesItAndTheQuota) {
  const auto spent = [](BudgetLimit left) {
    return spentQuota(SandboxState{.profile   = profile(OpcodeProfile::Full),
                                   .used      = {},
                                   .remainder = left});
  };
  EXPECT_FALSE(spent({}));
  EXPECT_FALSE(spent({.fuel = 1, .cycles = 1, .cells = 1, .scratchBytes = 1}));
  const std::array<std::pair<BudgetLimit, BudgetDimension>, 4> cases{{
      {BudgetLimit{.fuel = 0}, BudgetDimension::Fuel},
      {BudgetLimit{.cycles = 0}, BudgetDimension::Cycles},
      {BudgetLimit{.cells = 0}, BudgetDimension::Cells},
      {BudgetLimit{.scratchBytes = 0}, BudgetDimension::ScratchBytes},
  }};
  for (const auto &[left, dimension] : cases) {
    const auto fault = spent(left);
    ASSERT_TRUE(fault);
    EXPECT_EQ(fault->kind, FaultKind::Budget);
    EXPECT_EQ(budgetDimensionOf(*fault), dimension);
    EXPECT_THAT(fault->message, HasSubstr("instance quota"));
  }
  // The activation depth caps each call and is not spent.
  EXPECT_FALSE(spent({.activationDepth = 0}));
}

TEST(SandboxStateTest, NarrowerSpendAndTheQuotaBoundWork) {
  const auto least =
      narrower({.fuel = 5, .cells = 2}, {.fuel = 3, .cycles = 9, .cells = 4});
  EXPECT_EQ(least.fuel, std::optional<std::uint64_t>{3});
  EXPECT_EQ(least.cycles, std::optional<std::uint64_t>{9});
  EXPECT_EQ(least.cells, std::optional<std::uint32_t>{2});
  EXPECT_FALSE(least.scratchBytes);

  BudgetLimit left{.fuel = 10, .cycles = 5, .cells = 3, .activationDepth = 4};
  spendQuota(left,
             Usage{.fuel = 4, .cycles = 9, .cells = 1, .scratchBytes = 77});
  EXPECT_EQ(left.fuel, std::optional<std::uint64_t>{6});
  EXPECT_EQ(left.cycles, std::optional<std::uint64_t>{0}) << "never below zero";
  EXPECT_EQ(left.cells, std::optional<std::uint32_t>{2});
  EXPECT_FALSE(left.scratchBytes) << "an unbounded dimension stays unbounded";
  EXPECT_EQ(left.activationDepth, std::optional<std::uint32_t>{4});

  // The quota bound only the dimensions where it is the smaller allowance.
  const auto bound =
      quotaBound({.fuel = 3, .cells = 100}, {.fuel = 10, .cells = 7});
  EXPECT_TRUE(bound.test(static_cast<std::size_t>(BudgetDimension::Fuel)));
  EXPECT_FALSE(bound.test(static_cast<std::size_t>(BudgetDimension::Cells)));
  EXPECT_FALSE(bound.test(static_cast<std::size_t>(BudgetDimension::Cycles)));

  Fault stop{.kind    = FaultKind::Budget,
             .detail  = BudgetDetail{BudgetDimension::Fuel},
             .message = "work fuel exhausted"};
  noteQuota(stop, bound);
  EXPECT_EQ(stop.message, "instance quota: work fuel exhausted");
  Fault other{.kind    = FaultKind::Budget,
              .detail  = BudgetDetail{BudgetDimension::Cells},
              .message = "cell ceiling"};
  noteQuota(other, bound);
  EXPECT_EQ(other.message, "cell ceiling") << "the quota did not bind cells";
  Fault contract{.kind = FaultKind::Contract, .message = "x"};
  noteQuota(contract, bound);
  EXPECT_EQ(contract.message, "x");
}

// -- strict opcode decoding in the VM (PR-26) ---------------------------------

CellRef number(Engine &e, const std::int64_t value) {
  return e.arena.makeScalarCell(value);
}

TEST(StrictOpcodesTest, ItIsOffByDefaultAndRegisteredOpsRunUnderIt) {
  Engine e;
  EXPECT_FALSE(e.vm.strictOpcodes());
  const Chain chain = makeChain(e);
  EXPECT_EQ(e.vm.setStrictOpcodes(true), &e.vm) << "setters chain";
  EXPECT_TRUE(e.vm.strictOpcodes());
  const auto run = e.vm.run(e.vm.spawnCursor(chain.entry), 100);
  EXPECT_TRUE(run.success) << run.errorMessage;
  EXPECT_FALSE(run.unregisteredOpcode);
}

TEST(StrictOpcodesTest, ACellThatOnlyHoldsAnOpcodesNumberIsRefusedAndNamed) {
  Engine e;
  const CellRef forged = number(e, static_cast<std::int64_t>(OpcodeKind::Nop));
  const CellRef halt   = e.vm.mintOpcode(OpcodeKind::Halt);
  ASSERT_TRUE(e.arena.link(forged, e.core.dims().spin, DimVector::POS, halt));

  // Off, the decode reads the number and the cell runs as a Nop.
  EXPECT_TRUE(e.vm.run(e.vm.spawnCursor(forged), 100).success);

  e.vm.setStrictOpcodes(true);
  const auto run = e.vm.run(e.vm.spawnCursor(forged), 100);
  ASSERT_FALSE(run.success);
  EXPECT_EQ(run.unregisteredOpcode, std::optional<CellRef>{forged});
  EXPECT_EQ(run.faultKind(), FaultKind::Refused);
  EXPECT_THAT(run.errorMessage, HasSubstr("not a registered opcode"));
  // A registered cell is still an op, and strictness is a switch.
  e.vm.setStrictOpcodes(false);
  EXPECT_TRUE(e.vm.run(e.vm.spawnCursor(forged), 100).success);
}

/// `Add a b -> forged; forged; Halt`, where `forged` is a cell the program
/// owns that holds no number until the Add writes one. With strict decoding
/// off the cell then runs as the opcode the number names; @p withOutput binds
/// a result wing to it ahead of time, as an attacker's data would. (A forged
/// Halt would end the run in run() before any step decodes it, so the forged
/// ops here are never Halt.)
struct Forge {
  Engine e;
  CellRef forged{};
  CellRef out{};
  CellRef entry{};

  Forge(const std::int64_t a, const std::int64_t b, const bool withOutput) {
    forged = e.arena.makeCell();
    if (withOutput) {
      out = e.arena.makeCell();
      e.core.bindOutput(forged, out);
    }
    const CellRef writer = e.vm.mintOpcode(OpcodeKind::Add);
    e.core.bindInput(writer, number(e, a));
    e.core.bindInput(writer, number(e, b));
    e.core.bindOutput(writer, forged);
    const CellRef halt = e.vm.mintOpcode(OpcodeKind::Halt);
    EXPECT_TRUE(
        e.arena.link(writer, e.core.dims().spin, DimVector::POS, forged));
    EXPECT_TRUE(e.arena.link(forged, e.core.dims().spin, DimVector::POS, halt));
    entry = writer;
  }
  ExecutionResult run() { return e.vm.run(e.vm.spawnCursor(entry), 100); }
};

TEST(StrictOpcodesTest, AProgramThatWritesANumberIntoItsOwnCellCannotRunIt) {
  // 13 + 14 = 27, which is Nop.
  Forge off{13, 14, false};
  const auto ran = off.run();
  EXPECT_TRUE(ran.success) << ran.errorMessage << ": the forged Nop decoded";
  EXPECT_FALSE(ran.unregisteredOpcode);

  Forge on{13, 14, false};
  on.e.vm.setStrictOpcodes(true);
  const auto stopped = on.run();
  ASSERT_FALSE(stopped.success);
  EXPECT_EQ(stopped.unregisteredOpcode, std::optional<CellRef>{on.forged});
  EXPECT_EQ(stopped.faultKind(), FaultKind::Refused);
}

TEST(StrictOpcodesTest, AForgedHaltEndsTheRunAndExecutesNothing) {
  // run() ends on a Halt before any step decodes it, so the strict test sits
  // after the Halt case (PR-26): a forged Halt can only stop the program that
  // forged it.
  Forge on{13, 13, false};
  on.e.vm.setStrictOpcodes(true);
  const auto run = on.run();
  EXPECT_TRUE(run.success) << run.errorMessage;
  EXPECT_FALSE(run.unregisteredOpcode);
}

TEST(StrictOpcodesTest, AForgedClockReadRunsWithoutItAndIsStoppedWithIt) {
  const auto clock = static_cast<std::int64_t>(OpcodeKind::CurrentTimestamp);
  Forge off{clock / 2, clock / 2, true};
  const auto ran = off.run();
  EXPECT_TRUE(ran.success) << "the attack fixture: " << ran.errorMessage;
  EXPECT_FALSE(ran.unregisteredOpcode);

  Forge on{clock / 2, clock / 2, true};
  on.e.vm.setStrictOpcodes(true);
  const auto stopped = on.run();
  ASSERT_FALSE(stopped.success);
  EXPECT_EQ(stopped.unregisteredOpcode, std::optional<CellRef>{on.forged});
}

TEST(StrictOpcodesTest, ALinkWalkNeedsNoOpcodeTheProfileDenies) {
  // §4.5, the last row: code that holds Link and a dimension reads any cell it
  // can reach, and no profile or strict decoding stops it. The cells are the
  // program's: a cell it was handed, a neighbour, and the neighbour's
  // neighbour that it was not handed.
  Engine e;
  const CellRef handed   = e.arena.makeCell();
  const CellRef hop      = e.arena.makeCell();
  const CellRef secret   = number(e, 4242);
  const DimRef dimension = e.core.findOrMintDimension("d.sandbox-walk");
  ASSERT_TRUE(e.arena.link(handed, dimension, DimVector::POS, hop));
  ASSERT_TRUE(e.arena.link(hop, dimension, DimVector::POS, secret));

  const CellRef first = e.vm.mintOpcode(OpcodeKind::Link);
  const CellRef r1    = e.arena.makeCell();
  e.core.bindInput(first, handed);
  e.core.bindInput(first, dimension);
  e.core.bindInput(first, number(e, 1));
  e.core.bindOutput(first, r1);
  const CellRef second = e.vm.mintOpcode(OpcodeKind::Link);
  const CellRef r2     = e.arena.makeCell();
  e.core.bindInput(second, r1);
  e.core.bindInput(second, dimension);
  e.core.bindInput(second, number(e, 1));
  e.core.bindOutput(second, r2);
  const CellRef halt = e.vm.mintOpcode(OpcodeKind::Halt);
  ASSERT_TRUE(e.arena.link(first, e.core.dims().spin, DimVector::POS, second));
  ASSERT_TRUE(e.arena.link(second, e.core.dims().spin, DimVector::POS, halt));

  // Link and Halt are rows the Isolated profile admits, and strict decoding
  // has nothing to refuse: every op here is registered.
  const ExtensionRegistry none;
  for (const auto kind : {OpcodeKind::Link, OpcodeKind::Halt})
    EXPECT_FALSE(
        rowDenial(opcodeInfo(kind), OpcodeProfile::Isolated, {}, none));
  e.vm.setStrictOpcodes(true);
  const auto run = e.vm.run(e.vm.spawnCursor(first), 100);
  ASSERT_TRUE(run.success) << run.errorMessage;
  // The second hop's result is a reference to the cell it was not handed,
  // and no number was named on the way.
  EXPECT_EQ(e.vm.cellReferenceOf(r2), std::optional<CellRef>{secret});
  EXPECT_EQ(e.arena.asInt64(secret), std::optional<std::int64_t>{4242});
}

// -- the runtime
// ---------------------------------------------------------------

/// A fixture over modules built in the context itself, as module_call_test's.
struct Sandboxed : AbiFixture {
  explicit Sandboxed(const bool enable       = true,
                     const ContextBase *base = nullptr)
      : AbiFixture({}, base) {
    if (enable) runtime->enableExtension(std::string{kSandboxExtension});
  }

  CellRef op(const OpcodeKind kind, const std::vector<CellRef> &inputs,
             const std::vector<CellRef> &outputs = {}) {
    const CellRef made = vm.mintOpcode(kind, "#TEST");
    for (const CellRef input : inputs) core.bindInput(made, input);
    for (const CellRef output : outputs) core.bindOutput(made, output);
    ops.push_back(made);
    return made;
  }
  void spin(const CellRef from, const CellRef to) {
    EXPECT_TRUE(arena.link(from, core.dims().spin, DimVector::POS, to));
  }
  CellRef frame(const std::vector<CellRef> &locals,
                const std::vector<FramePort> &arguments,
                const std::vector<FramePort> &results,
                const std::function<CellRef(CellRef)> &body) {
    const auto reserved = vm.reserveFrameDescriptor();
    EXPECT_TRUE(reserved);
    const CellRef entry = body(*reserved);
    const auto done =
        vm.finalizeFrameDescriptor(*reserved, {.entry         = entry,
                                               .locals        = locals,
                                               .argumentPorts = arguments,
                                               .resultPorts   = results});
    EXPECT_TRUE(done) << done.error().message;
    return *reserved;
  }
  /// `Add a a -> r; ReturnFrame`.
  CellRef doubler() {
    const CellRef a = arena.makeCell();
    const CellRef r = arena.makeCell();
    return frame({a, r}, {{a, FramePortKind::Cell}}, {{r, FramePortKind::Cell}},
                 [&](const CellRef self) {
                   const CellRef add = op(OpcodeKind::Add, {a, a}, {r});
                   spin(add, op(OpcodeKind::ReturnFrame, {self}));
                   return add;
                 });
  }
  /// `Add 13 14 -> out; <out is also an op's cell>; Halt`: the forged-op
  /// routine. `out` holds no number until the Add writes 27, which is Nop.
  CellRef forger(CellRef *forgedOut = nullptr) {
    const CellRef forged = arena.makeCell();
    const CellRef add    = op(OpcodeKind::Add,
                              {arena.makeScalarCell(std::int64_t{13}),
                               arena.makeScalarCell(std::int64_t{14})},
                              {forged});
    spin(add, forged);
    spin(forged, op(OpcodeKind::Halt, {}));
    if (forgedOut != nullptr) *forgedOut = forged;
    return add;
  }
  /// `CellOfInt n -> out; Halt`, n the number of @p target.
  CellRef numberNamer(const CellRef target) {
    const CellRef n   = arena.makeScalarCell(static_cast<std::int64_t>(target));
    const CellRef out = arena.makeCell();
    const CellRef named = op(OpcodeKind::CellOfInt, {n}, {out});
    spin(named, op(OpcodeKind::Halt, {}));
    return named;
  }

  struct Published {
    ModuleSetHandle set;
    ModuleId id;
  };
  /// Finishes and publishes the module @p add fills with every op minted
  /// since the last one.
  Published publish(const std::string &path,
                    const std::function<void(ModuleBuilder &)> &add) {
    auto b = ModuleBuilder::create(core, path, "1");
    EXPECT_TRUE(b) << b.error().message;
    add(*b);
    for (const CellRef made : ops) EXPECT_TRUE(b->addOp(made));
    ops.clear();
    auto made = b->finish(*context, {});
    EXPECT_TRUE(made) << made.error().message;
    const auto info = context->inspect(*made);
    auto done       = context->publish(std::nullopt, std::array{*made}, {});
    EXPECT_TRUE(done) << done.error().message;
    return {done->set, *info->id};
  }
  std::function<void(ModuleBuilder &)> one(const std::string &name,
                                           const SymbolKind kind,
                                           const CellRef entry,
                                           const bool frameSignature = true) {
    return [=](ModuleBuilder &b) {
      const auto def = b.addDefinition(entry);
      EXPECT_TRUE(def);
      EXPECT_TRUE(b.addExport({.key            = name,
                               .kind           = kind,
                               .definition     = *def,
                               .routine        = {},
                               .frameSignature = frameSignature}));
    };
  }
  Result<InstanceHandle> instantiate(const Published &m,
                                     std::optional<SandboxProfile> sandbox) {
    return context->instantiate(m.set, m.id,
                                {.budget = {}, .sandbox = std::move(sandbox)});
  }
  Result<CallableHandle> bound(const Published &m,
                               const InstanceHandle instance,
                               const std::string &path, const ExportKey &key) {
    auto symbol = context->resolve(m.set, path, key);
    if (!symbol) return std::unexpected(symbol.error());
    return context->bind(*symbol, instance);
  }
  Invocation call(CallScope &scope, const CallableHandle callee,
                  const std::vector<Value> &positional = {}) {
    return context->invoke(scope, {.callee       = callee,
                                   .positional   = positional,
                                   .named        = {},
                                   .budget       = {},
                                   .cancellation = {}});
  }
  std::optional<std::int64_t> intOf(const OwnedValue &value) {
    const Value &v = value.view();
    if (const auto *i = std::get_if<std::int64_t>(&v)) return *i;
    const auto *ref = std::get_if<Reference>(&v);
    if (ref == nullptr) return std::nullopt;
    auto read = context->read(ref->target);
    if (!read) return std::nullopt;
    if (const auto *i = std::get_if<std::int64_t>(&read->view())) return *i;
    return std::nullopt;
  }
  static const Fault *faultOf(const Invocation &done) {
    const auto *failed = std::get_if<Failed>(&done.outcome);
    return failed == nullptr ? nullptr : &failed->fault;
  }
  std::vector<CellRef> ops;
};

TEST(SandboxRuntimeTest, ASandboxOnARuntimeWithoutTheExtensionIsUnsupported) {
  Sandboxed f{false};
  const auto m =
      f.publish("lib:wing", f.one("f", SymbolKind::Routine, f.forger(), false));
  const auto cells   = f.arena.cellCount();
  const auto refused = f.instantiate(m, profile(OpcodeProfile::Full));
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Unsupported);
  const auto *detail = std::get_if<ExtensionDetail>(&refused.error().detail);
  ASSERT_NE(detail, nullptr);
  EXPECT_EQ(detail->id, kSandboxExtension);
  EXPECT_EQ(f.arena.cellCount(), cells) << "nothing was imported or run";
  // No sandbox: nothing changes, extension or not.
  EXPECT_TRUE(f.instantiate(m, std::nullopt));
  f.runtime->enableExtension(std::string{kSandboxExtension});
  EXPECT_TRUE(f.instantiate(m, profile(OpcodeProfile::Full)));
}

TEST(SandboxRuntimeTest, NoSandboxMeansNothingChangesAndStrictDecodingIsOff) {
  Sandboxed f;
  const CellRef d = f.doubler();
  const auto m = f.publish("lib:frame", f.one("twice", SymbolKind::Routine, d));
  const auto inst = f.instantiate(m, std::nullopt);
  ASSERT_TRUE(inst) << inst.error().message;
  const auto callee = f.bound(m, *inst, "lib:frame", ExportKey{"twice"});
  ASSERT_TRUE(callee);
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto done      = f.call(*scope, *callee, {std::int64_t{21}});
  const auto *returned = std::get_if<Returned>(&done.outcome);
  ASSERT_NE(returned, nullptr);
  EXPECT_EQ(f.intOf(returned->values.at(0)), 42);
  EXPECT_FALSE(f.vm.strictOpcodes());
}

TEST(SandboxRuntimeTest, SealedRefusesAModuleHoldingAFrameNamingTheOpAndRow) {
  Sandboxed f;
  const CellRef d = f.doubler();
  const auto m = f.publish("lib:frame", f.one("twice", SymbolKind::Routine, d));
  const auto cells   = f.arena.cellCount();
  const auto refused = f.instantiate(m, profile(OpcodeProfile::Sealed));
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Refused);
  EXPECT_EQ(refusalOf(refused.error()), RefusalReason::OpcodeForbidden);
  EXPECT_THAT(refused.error().message,
              testing::AllOf(HasSubstr("lib:frame"), HasSubstr("ReturnFrame"),
                             HasSubstr("ordinal 63"), HasSubstr("Sealed")));
  EXPECT_EQ(f.arena.cellCount(), cells) << "nothing was imported";
  // The same module under Isolated: calls, loops and frames are allowed.
  EXPECT_TRUE(f.instantiate(m, profile(OpcodeProfile::Isolated)));
}

TEST(SandboxRuntimeTest, IsolatedStopsAModuleThatNamesACellByNumber) {
  Sandboxed f;
  const CellRef secret = f.arena.makeScalarCell(std::int64_t{1234});
  const auto m = f.publish("lib:peek", f.one("peek", SymbolKind::Routine,
                                             f.numberNamer(secret), false));
  // With no profile the module reads any cell of the context by its number.
  const auto free = f.instantiate(m, std::nullopt);
  ASSERT_TRUE(free) << free.error().message;
  const auto callee = f.bound(m, *free, "lib:peek", ExportKey{"peek"});
  ASSERT_TRUE(callee) << callee.error().message;
  {
    auto scope = f.context->beginScope({});
    ASSERT_TRUE(scope);
    const auto done      = f.call(*scope, *callee);
    const auto *returned = std::get_if<Returned>(&done.outcome);
    ASSERT_NE(returned, nullptr)
        << (Sandboxed::faultOf(done) ? Sandboxed::faultOf(done)->message : "");
    // The result names the cell that was reached by its number.
    EXPECT_EQ(f.intOf(returned->values.at(0)),
              static_cast<std::int64_t>(secret));
  }
  const auto cells = f.arena.cellCount();
  for (const auto opcodes : {OpcodeProfile::Sealed, OpcodeProfile::Isolated}) {
    const auto refused = f.instantiate(m, profile(opcodes));
    ASSERT_FALSE(refused) << profileName(opcodes);
    EXPECT_EQ(refusalOf(refused.error()), RefusalReason::OpcodeForbidden);
    EXPECT_THAT(refused.error().message, HasSubstr("CellOfInt"));
  }
  EXPECT_EQ(f.arena.cellCount(), cells);
  const auto full = f.instantiate(m, profile(OpcodeProfile::Full));
  EXPECT_TRUE(full) << "Full has no opcode restriction";
}

TEST(SandboxRuntimeTest,
     AForgedOpRunsWithoutASandboxAndIsRefusedUnderAnyProfile) {
  Sandboxed f;
  CellRef forged{};
  const auto m = f.publish(
      "lib:forge", f.one("f", SymbolKind::Routine, f.forger(&forged), false));
  const auto free = f.instantiate(m, std::nullopt);
  ASSERT_TRUE(free) << free.error().message;
  {
    const auto callee = f.bound(m, *free, "lib:forge", ExportKey{"f"});
    ASSERT_TRUE(callee) << callee.error().message;
    auto scope = f.context->beginScope({});
    ASSERT_TRUE(scope);
    const auto done      = f.call(*scope, *callee);
    const auto *returned = std::get_if<Returned>(&done.outcome);
    ASSERT_NE(returned, nullptr)
        << "the attack fixture: "
        << (Sandboxed::faultOf(done) ? Sandboxed::faultOf(done)->message : "");
    EXPECT_EQ(f.intOf(returned->values.at(0)), 27);
  }
  for (const auto opcodes : {OpcodeProfile::Isolated, OpcodeProfile::Full}) {
    const auto inst = f.instantiate(m, profile(opcodes));
    ASSERT_TRUE(inst) << profileName(opcodes) << ": " << inst.error().message;
    const auto callee = f.bound(m, *inst, "lib:forge", ExportKey{"f"});
    ASSERT_TRUE(callee);
    auto scope = f.context->beginScope({});
    ASSERT_TRUE(scope);
    const auto done   = f.call(*scope, *callee);
    const auto *fault = Sandboxed::faultOf(done);
    ASSERT_NE(fault, nullptr) << profileName(opcodes);
    EXPECT_EQ(fault->kind, FaultKind::Refused);
    EXPECT_EQ(refusalOf(*fault), RefusalReason::OpcodeForbidden);
    EXPECT_THAT(fault->message, HasSubstr("not a registered opcode"));
    ASSERT_TRUE(fault->blame) << "the failed call names the export";
    EXPECT_EQ(std::get<std::string>(fault->blame->key), "f");
    EXPECT_FALSE(f.vm.strictOpcodes()) << "restore puts the switch back";
    ASSERT_TRUE(scope->end(ScopeEnd::Rollback));
  }
  // The context is usable afterwards, and the unsandboxed call still runs.
  const auto callee = f.bound(m, *free, "lib:forge", ExportKey{"f"});
  ASSERT_TRUE(callee);
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  EXPECT_TRUE(
      std::holds_alternative<Returned>(f.call(*scope, *callee).outcome));
}

// -- services
// ------------------------------------------------------------------

/// VQL modules run in a context whose setup installs the contract executor.
const ContextBase kVqlBase{.manifold = nullptr,
                           .reader   = nullptr,
                           .setup    = xanadu::vql::installContractExecutor};

struct VqlSandboxed : Sandboxed {
  VqlSandboxed() : Sandboxed(true, &kVqlBase) {}

  /// `checked` has a typed formal, which a contract opcode checks.
  Published compile(const std::string &source) {
    xanadu::vql::CompilationOptions options;
    options.module =
        xanadu::vql::CompilationOptions::ModuleBuild{.path        = "lib:vql",
                                                     .version     = "1",
                                                     .definitions = {"checked"},
                                                     .entry       = false};
    xanadu::vql::VQLCompiler compiler(core, vm);
    auto compiled = compiler.compile(source, options);
    EXPECT_TRUE(compiled.success) << compiled.errorMessage;
    auto made = compiled.module->finish(*context, {});
    EXPECT_TRUE(made) << made.error().message;
    const auto info = context->inspect(*made);
    auto done       = context->publish(std::nullopt, std::array{*made}, {});
    EXPECT_TRUE(done) << done.error().message;
    return {done->set, *info->id};
  }
};

constexpr const char *kChecked =
    "def pure checked($n: Int): Int := $n + $n; ##";

TEST(SandboxServiceTest, TheContractExecutorRunsOnlyWhereTheProfileListsIt) {
  VqlSandboxed f;
  const auto m = f.compile(kChecked);
  // No profile: reachable, as today.
  ASSERT_TRUE(f.instantiate(m, std::nullopt));
  for (const auto opcodes : {OpcodeProfile::Full, OpcodeProfile::Isolated}) {
    const auto before  = f.arena.cellCount();
    const auto refused = f.instantiate(m, profile(opcodes));
    ASSERT_FALSE(refused) << profileName(opcodes);
    EXPECT_EQ(refused.error().kind, FaultKind::Refused);
    EXPECT_EQ(refusalOf(refused.error()), RefusalReason::ServiceForbidden);
    EXPECT_THAT(refused.error().message,
                testing::AllOf(HasSubstr("lib:vql"),
                               HasSubstr("vql.contract-executor")));
    EXPECT_EQ(f.arena.cellCount(), before);
  }
  // Sealed cannot name a service at all.
  const auto sealed = f.instantiate(m, profile(OpcodeProfile::Sealed));
  ASSERT_FALSE(sealed);
  EXPECT_EQ(refusalOf(sealed.error()), RefusalReason::OpcodeForbidden);

  // Listed, the module runs under strict decoding: its closure descriptors
  // and the trampoline the call builds are registered by trusted code.
  for (const auto opcodes : {OpcodeProfile::Full, OpcodeProfile::Isolated}) {
    const auto inst =
        f.instantiate(m, profile(opcodes, {std::string{kContract}}));
    ASSERT_TRUE(inst) << profileName(opcodes) << ": " << inst.error().message;
    const auto callee = f.bound(m, *inst, "lib:vql", ExportKey{"checked"});
    ASSERT_TRUE(callee) << callee.error().message;
    auto scope = f.context->beginScope({});
    ASSERT_TRUE(scope);
    const auto done     = f.call(*scope, *callee, {std::int64_t{21}});
    const auto *yielded = std::get_if<Yielded>(&done.outcome);
    ASSERT_NE(yielded, nullptr)
        << profileName(opcodes) << ": "
        << (Sandboxed::faultOf(done) ? Sandboxed::faultOf(done)->message : "");
    const auto pulled = f.context->pull(yielded->stream, {});
    const auto *item  = std::get_if<Item>(&pulled.outcome);
    ASSERT_NE(item, nullptr);
    EXPECT_EQ(f.intOf(item->values.at(0)), 42);
    EXPECT_TRUE(f.context->close(yielded->stream, CloseMode::Abandon));
    EXPECT_FALSE(f.vm.strictOpcodes());
  }
}

// -- the quota
// -----------------------------------------------------------------

/// A second instance of the installer module @p path with @p sandbox, and the
/// callable for its export @p symbol.
struct Quota {
  InstanceHandle instance;
  CallableHandle callee;
};
Quota quotaInstance(Sandboxed &f, const std::string &path,
                    const std::string &symbol, const SandboxProfile &sandbox) {
  const auto set = f.context->moduleSet();
  EXPECT_TRUE(set);
  const auto id = f.context->lookup(*set, path);
  EXPECT_TRUE(id) << id.error().message;
  const auto inst =
      f.context->instantiate(*set, *id, {.budget = {}, .sandbox = sandbox});
  EXPECT_TRUE(inst) << inst.error().message;
  const auto resolved = f.context->resolve(*set, path, ExportKey{symbol});
  EXPECT_TRUE(resolved) << resolved.error().message;
  const auto callee = f.context->bind(*resolved, *inst);
  EXPECT_TRUE(callee) << callee.error().message;
  return {*inst, *callee};
}

TEST(SandboxQuotaTest,
     TheThirdOfThreeCallsOfFortyPercentFailsNamingFuelAndTheQuota) {
  Sandboxed f;
  const auto plain = f.callable("sys:array", "iota");
  ASSERT_TRUE(plain);
  const std::vector<Value> twenty{std::int64_t{20}};
  const auto measure = [&] {
    auto scope = f.context->beginScope({});
    EXPECT_TRUE(scope);
    return f.call(*scope, *plain, twenty);
  };
  const auto baseline = measure();
  ASSERT_TRUE(std::holds_alternative<Returned>(baseline.outcome));
  const std::uint64_t each = baseline.usage.fuel;
  ASSERT_GT(each, 10U);

  // The quota is two and a half calls: 40 percent each.
  const auto ceiling = f.arena.allocationLimit();
  const auto scratch = f.arena.scratchLimit();
  const auto fuel    = f.arena.workRemaining();
  const auto frames  = f.vm.frameLimits();
  const auto quota =
      quotaInstance(f, "sys:array", "iota",
                    profile(OpcodeProfile::Full, {}, {.fuel = each * 5 / 2}));
  const auto run = [&] {
    auto scope = f.context->beginScope({});
    EXPECT_TRUE(scope);
    return f.call(*scope, quota.callee, twenty);
  };
  EXPECT_TRUE(std::holds_alternative<Returned>(run().outcome));
  EXPECT_TRUE(std::holds_alternative<Returned>(run().outcome));
  const auto third  = run();
  const auto *fault = Sandboxed::faultOf(third);
  ASSERT_NE(fault, nullptr);
  EXPECT_EQ(fault->kind, FaultKind::Budget);
  EXPECT_EQ(budgetDimensionOf(*fault), BudgetDimension::Fuel);
  EXPECT_THAT(fault->message, HasSubstr("instance quota"));
  // The quota is spent: the next call fails before anything runs.
  const auto cells  = f.arena.cellCount();
  const auto fourth = run();
  const auto *spent = Sandboxed::faultOf(fourth);
  ASSERT_NE(spent, nullptr);
  EXPECT_EQ(spent->kind, FaultKind::Budget);
  EXPECT_EQ(budgetDimensionOf(*spent), BudgetDimension::Fuel);
  EXPECT_THAT(spent->message, HasSubstr("instance quota"));
  EXPECT_EQ(f.arena.cellCount(), cells);
  EXPECT_EQ(fourth.usage.fuel, 0U);
  // The owner's limits came back after every call, failed or not.
  EXPECT_EQ(f.arena.allocationLimit(), ceiling);
  EXPECT_EQ(f.arena.scratchLimit(), scratch);
  EXPECT_EQ(f.arena.workRemaining(), fuel);
  EXPECT_EQ(f.vm.frameLimits().maxDepth, frames.maxDepth);
  EXPECT_FALSE(f.vm.strictOpcodes());
  // Another instance of the module has its own quota, and the unsandboxed one
  // is not limited.
  EXPECT_TRUE(std::holds_alternative<Returned>(measure().outcome));
}

TEST(SandboxQuotaTest,
     CellsAreCountedMintedAndALimitedCallerIsNotBlamedWrongly) {
  Sandboxed f;
  const auto plain = f.callable("sys:array", "iota");
  ASSERT_TRUE(plain);
  const std::vector<Value> ten{std::int64_t{10}};
  auto first = f.context->beginScope({});
  ASSERT_TRUE(first);
  const auto baseline = f.call(*first, *plain, ten);
  ASSERT_TRUE(std::holds_alternative<Returned>(baseline.outcome));
  const std::uint32_t each = baseline.usage.cells;
  ASSERT_GT(each, 0U);
  ASSERT_TRUE(first->end(ScopeEnd::Commit));

  const auto quota = quotaInstance(
      f, "sys:array", "iota",
      profile(OpcodeProfile::Full, {}, {.cells = each + each / 2}));
  const auto run = [&] {
    auto scope = f.context->beginScope({});
    EXPECT_TRUE(scope);
    auto done = f.call(*scope, quota.callee, ten);
    EXPECT_TRUE(scope->end(ScopeEnd::Rollback));
    return done;
  };
  EXPECT_TRUE(std::holds_alternative<Returned>(run().outcome));
  // The first call's cells were truncated with its scope, and the quota
  // still counts them: it is cells minted, not cells live.
  const auto second = run();
  const auto *fault = Sandboxed::faultOf(second);
  ASSERT_NE(fault, nullptr);
  EXPECT_EQ(budgetDimensionOf(*fault), BudgetDimension::Cells);
  EXPECT_THAT(fault->message, HasSubstr("instance quota"));
}

TEST(SandboxQuotaTest, AnOwnersTighterLimitIsNotCalledTheQuota) {
  Sandboxed f;
  const auto quota =
      quotaInstance(f, "sys:array", "iota",
                    profile(OpcodeProfile::Full, {},
                            {.fuel = 1'000'000, .cells = 1'000'000}));
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto done = f.context->invoke(
      *scope, {.callee       = quota.callee,
               .positional   = std::vector<Value>{std::int64_t{50}},
               .named        = {},
               .budget       = {.cells = 3},
               .cancellation = {}});
  const auto *fault = Sandboxed::faultOf(done);
  ASSERT_NE(fault, nullptr);
  EXPECT_EQ(budgetDimensionOf(*fault), BudgetDimension::Cells);
  EXPECT_THAT(fault->message, testing::Not(HasSubstr("instance quota")));
}

// -- trusted code runs under strict decoding
// -----------------------------------

TEST(SandboxTrustedCodeTest, AHostRoutineRunsUnderStrictDecoding) {
  Sandboxed f;
  const auto quota =
      quotaInstance(f, "std:math", "abs", profile(OpcodeProfile::Isolated));
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto done      = f.call(*scope, quota.callee, {std::int64_t{-3}});
  const auto *returned = std::get_if<Returned>(&done.outcome);
  ASSERT_NE(returned, nullptr)
      << (Sandboxed::faultOf(done) ? Sandboxed::faultOf(done)->message : "");
  EXPECT_EQ(f.intOf(returned->values.at(0)), 3);
  EXPECT_FALSE(f.vm.strictOpcodes());
}

TEST(SandboxTrustedCodeTest, AFrameAndAWingRoutineRunUnderIsolated) {
  Sandboxed f;
  const CellRef d = f.doubler();
  const auto m = f.publish("lib:frame", f.one("twice", SymbolKind::Routine, d));
  const auto inst = f.instantiate(m, profile(OpcodeProfile::Isolated));
  ASSERT_TRUE(inst) << inst.error().message;
  const auto callee = f.bound(m, *inst, "lib:frame", ExportKey{"twice"});
  ASSERT_TRUE(callee);
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  // The frame trampoline is minted by the runtime and uses opcodes that
  // Isolated denies (CellOfReference); it is not in the module's enumeration,
  // so the profile never sees it, and it is registered, so it runs.
  const auto done      = f.call(*scope, *callee, {std::int64_t{21}});
  const auto *returned = std::get_if<Returned>(&done.outcome);
  ASSERT_NE(returned, nullptr)
      << (Sandboxed::faultOf(done) ? Sandboxed::faultOf(done)->message : "");
  EXPECT_EQ(f.intOf(returned->values.at(0)), 42);
  EXPECT_FALSE(f.vm.strictOpcodes());
}

TEST(SandboxTrustedCodeTest, ACreateCallableClosureRunsUnderIsolated) {
  Sandboxed f;
  const CellRef c    = f.arena.makeCell();
  const CellRef a    = f.arena.makeCell();
  const CellRef r    = f.arena.makeCell();
  const CellRef body = f.frame(
      {c, a, r}, {{c, FramePortKind::Stream}, {a, FramePortKind::Stream}},
      {{r, FramePortKind::Stream}}, [&](const CellRef self) {
        const CellRef append = f.op(OpcodeKind::StreamAppend, {c, a}, {r});
        f.spin(append, f.op(OpcodeKind::ReturnFrame, {self}));
        return append;
      });
  const auto closure = f.vm.makeClosureDescriptor(
      {.frameDescriptor     = body,
       .captureStreamCount  = 1,
       .minFormalCount      = 1,
       .maxFormalCount      = 1,
       .frameInputs         = {{ClosureInputSource::Capture, 0},
                               {ClosureInputSource::Applied, 0}},
       .variadicFormalIndex = {},
       .formalNames         = std::vector<std::optional<std::string>>{"x"}});
  ASSERT_TRUE(closure) << closure.error().message;
  const auto m = f.publish(
      "lib:lambda", f.one("plus", SymbolKind::ClosureTemplate, *closure));
  const auto inst = f.instantiate(m, profile(OpcodeProfile::Isolated));
  ASSERT_TRUE(inst) << inst.error().message;
  auto symbol = f.context->resolve(m.set, "lib:lambda", ExportKey{"plus"});
  ASSERT_TRUE(symbol);
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const std::array<Value, 1> captures{std::int64_t{7}};
  const auto callable =
      f.context->createCallable(*scope, *symbol, *inst, captures);
  ASSERT_TRUE(callable) << callable.error().message;
  const auto done     = f.call(*scope, *callable, {std::int64_t{1}});
  const auto *yielded = std::get_if<Yielded>(&done.outcome);
  ASSERT_NE(yielded, nullptr)
      << (Sandboxed::faultOf(done) ? Sandboxed::faultOf(done)->message : "");
  std::vector<std::int64_t> items;
  for (;;) {
    const auto pulled = f.context->pull(yielded->stream, {});
    const auto *item  = std::get_if<Item>(&pulled.outcome);
    if (item == nullptr) {
      EXPECT_TRUE(std::holds_alternative<End>(pulled.outcome));
      break;
    }
    items.push_back(f.intOf(item->values.at(0)).value_or(-1));
  }
  EXPECT_EQ(items, (std::vector<std::int64_t>{7, 1}));
  EXPECT_TRUE(f.context->close(yielded->stream, CloseMode::Commit));
}

TEST(SandboxTrustedCodeTest, AFragmentRunsThroughRunCallUnderIsolated) {
  Sandboxed f;
  const DimRef entryDim = f.core.findOrMintDimension("d.entry");
  const auto &dims      = f.core.dims();
  const CellRef head    = f.arena.makeCell();
  const CellRef body    = f.op(OpcodeKind::Return, {});
  ASSERT_TRUE(f.arena.link(head, entryDim, DimVector::POS, body));
  const CellRef descriptor = f.arena.makeCell();
  ASSERT_TRUE(f.arena.link(head, dims.values, DimVector::POS, descriptor));
  const auto field = [&](const DimRef dim, const CellRef value) {
    const CellRef record = f.arena.makeCell();
    EXPECT_TRUE(f.arena.link(record, dims.values, DimVector::POS, value));
    EXPECT_TRUE(f.arena.link(descriptor, dim, DimVector::POS, record));
  };
  field(dims.fragmentResult, f.arena.makeScalarCell(std::int64_t{42}));
  field(dims.fragmentProduced, f.arena.makeScalarCell(true));
  const CellRef param = f.arena.makeCell();
  ASSERT_TRUE(f.arena.link(param, dims.name, DimVector::POS,
                           f.arena.makeCell(std::string_view{"x"})));
  ASSERT_TRUE(f.arena.link(descriptor, dims.grab, DimVector::POS, param));
  const auto m =
      f.publish("lib:frag", f.one("answer", SymbolKind::Fragment, head, false));
  const auto inst = f.instantiate(m, profile(OpcodeProfile::Isolated));
  ASSERT_TRUE(inst) << inst.error().message;
  const auto callee = f.bound(m, *inst, "lib:frag", ExportKey{"answer"});
  ASSERT_TRUE(callee) << callee.error().message;
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto done      = f.call(*scope, *callee, {std::int64_t{1}});
  const auto *returned = std::get_if<Returned>(&done.outcome);
  ASSERT_NE(returned, nullptr)
      << (Sandboxed::faultOf(done) ? Sandboxed::faultOf(done)->message : "");
  EXPECT_EQ(f.intOf(returned->values.at(0)), 42);
}

/// The clauses `list([])`, `list([1])`, `list([1, 2])`.
CellRef listFacts(Sandboxed &f) {
  auto vlog       = f.core.vlog();
  const auto nil  = [&] { return f.arena.makeCell(std::string_view{"[]"}); };
  const auto cons = [&](const CellRef h, const CellRef t) {
    return vlog.makeTerm(".", std::vector<CellRef>{h, t});
  };
  const auto num = [&](const std::int64_t n) {
    return f.arena.makeScalarCell(n);
  };
  const CellRef predicate = f.arena.makeCell(std::string_view{"list"});
  for (const CellRef list :
       {nil(), cons(num(1), nil()), cons(num(1), cons(num(2), nil()))})
    f.stdlib.addClause(predicate,
                       vlog.makeTerm("list", std::vector<CellRef>{list}));
  return predicate;
}

struct ListModule {
  Sandboxed::Published published;
  SymbolHandle predicate;
};
ListModule publishList(Sandboxed &f) {
  const CellRef facts = listFacts(f);
  const PredicateKey key{"list", 1};
  auto published = f.publish("lib:list", [&](ModuleBuilder &b) {
    const auto def = b.addDefinition(facts);
    ASSERT_TRUE(def);
    ASSERT_TRUE(b.addExport({.key        = key,
                             .kind       = SymbolKind::PredicateSet,
                             .definition = *def,
                             .logic      = LogicDescriptor{}}));
  });
  auto predicate = f.context->resolve(published.set, "lib:list", key);
  EXPECT_TRUE(predicate) << predicate.error().message;
  return {published, *predicate};
}

std::size_t drainQuery(Sandboxed &f, const StreamHandle stream,
                       std::optional<Fault> *stopped = nullptr) {
  std::size_t items = 0;
  for (;;) {
    const auto pulled = f.context->pull(stream, {});
    if (const auto *failed = std::get_if<Failed>(&pulled.outcome)) {
      if (stopped != nullptr) *stopped = failed->fault;
      break;
    }
    if (std::get_if<Item>(&pulled.outcome) == nullptr) break;
    ++items;
  }
  return items;
}

StreamHandle openList(Sandboxed &f, CallScope &scope, const ListModule &m,
                      const InstanceHandle inst) {
  const std::array<QueryArgument, 1> args{Unbound{}};
  auto stream = f.context->query(scope, {.predicate    = m.predicate,
                                         .instance     = inst,
                                         .arguments    = args,
                                         .budget       = {},
                                         .cancellation = {}});
  EXPECT_TRUE(stream) << stream.error().message;
  return *stream;
}

TEST(SandboxTrustedCodeTest,
     AQueryRunsUnderIsolatedThoughItsLoweringUsesDeniedRows) {
  Sandboxed f;
  const auto m = publishList(f);
  const auto inst =
      f.instantiate(m.published, profile(OpcodeProfile::Isolated));
  ASSERT_TRUE(inst) << inst.error().message;
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  // The lowered query reads relations through RelationNext, which Isolated
  // denies; it is minted by the logic lowering, not enumerated.
  const auto stream = openList(f, *scope, m, *inst);
  std::optional<Fault> stopped;
  EXPECT_EQ(drainQuery(f, stream, &stopped), 3U);
  EXPECT_FALSE(stopped) << stopped->message;
  EXPECT_TRUE(f.context->close(stream, CloseMode::Abandon));
  EXPECT_FALSE(f.vm.strictOpcodes());
}

TEST(SandboxQuotaTest, EveryPullOfAStreamSpendsTheQuotaAndCloseStillSucceeds) {
  Sandboxed f;
  const auto m = publishList(f);
  // The cycles the three solutions and the end take, with no sandbox.
  std::uint64_t cycles = 0;
  {
    const auto free = f.instantiate(m.published, std::nullopt);
    ASSERT_TRUE(free);
    auto scope = f.context->beginScope({});
    ASSERT_TRUE(scope);
    const auto stream = openList(f, *scope, m, *free);
    for (;;) {
      const auto pulled = f.context->pull(stream, {});
      cycles += pulled.usage.cycles;
      if (std::get_if<Item>(&pulled.outcome) == nullptr) break;
    }
    ASSERT_TRUE(f.context->close(stream, CloseMode::Abandon));
    ASSERT_GT(cycles, 4U);
  }
  const auto inst =
      f.instantiate(m.published, profile(OpcodeProfile::Isolated, {},
                                         {.cycles = cycles / 2}));
  ASSERT_TRUE(inst) << inst.error().message;
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto stream = openList(f, *scope, m, *inst);
  std::optional<Fault> stopped;
  const auto items = drainQuery(f, stream, &stopped);
  EXPECT_LT(items, 3U);
  ASSERT_TRUE(stopped) << "the quota ran out across pulls";
  EXPECT_EQ(stopped->kind, FaultKind::Budget);
  EXPECT_EQ(budgetDimensionOf(*stopped), BudgetDimension::Cycles);
  EXPECT_THAT(stopped->message, HasSubstr("instance quota"));
  EXPECT_TRUE(f.context->close(stream, CloseMode::Abandon));
  EXPECT_FALSE(f.vm.strictOpcodes());
}

// -- VAgent under the profiles (E-Q2)
// -------------------------------------------

/// What the profile makes of the op enumeration of the module a VAgent source
/// lowers to, with no services: nullopt when it does not lower.
struct Fit {
  std::size_t ops{};
  std::optional<Fault> refusal;
};
std::optional<Fit> vagentFit(const std::string_view source,
                             const OpcodeProfile opcodes) {
  WorkerContext ctx;
  auto artifacts = xanadu::vagent::compileArtifacts(source);
  if (!artifacts) return std::nullopt;
  auto image = xanadu::vagent::lowerProgram(artifacts->program, ctx.core,
                                            ctx.vm, {}, &artifacts->expansion,
                                            &artifacts->fragmentInfo);
  if (!image) return std::nullopt;
  std::vector<OpRow> rows;
  for (const CellRef op : image->ops)
    rows.push_back({.op = op, .ordinal = ctx.arena.asInt64(op)});
  // A list is read with the opcodes of lazy values.
  ExtensionRegistry lazy;
  lazy.enable(std::string{kLazyExtension});
  auto checked = checkOpcodeProfile(rows, image->path, profile(opcodes), lazy);
  if (checked) return Fit{rows.size(), std::nullopt};
  return Fit{rows.size(), std::move(checked.error())};
}

std::string readFile(const std::string &path) {
  std::ifstream in(path);
  if (!in.is_open()) return {};
  std::ostringstream text;
  text << in.rdbuf();
  return text.str();
}

// The design expected VAgent not to fit Isolated because its fragments use
// RunCall. Measured over the ten mini samples: Full admits every one, and
// Isolated refuses mini_06, for a RunResume (the logic-fragment call), and
// mini_07, for a ScanPush: its `?` string scan reads the open scan from the
// arena, which the opcode table marks as host state.
// The enumeration is all this sees: ops that graft and learn mint at run time
// are registered and in no enumeration (§4.4), so the fit says nothing of them.
TEST(SandboxVagentFitTest, EightOfTheTenSamplesFitIsolatedAndAllFitFull) {
  std::vector<int> refused;
  for (int n = 1; n <= 10; ++n) {
    char name[64];
    std::snprintf(name, sizeof name, "tests/samples/vagent/mini_%02d.vagent",
                  n);
    const auto source = readFile(name);
    ASSERT_FALSE(source.empty()) << name;
    const auto full = vagentFit(source, OpcodeProfile::Full);
    const auto iso  = vagentFit(source, OpcodeProfile::Isolated);
    ASSERT_TRUE(full && iso) << name << " does not lower";
    EXPECT_FALSE(full->refusal) << name;
    if (iso->refusal) {
      refused.push_back(n);
      EXPECT_EQ(refusalOf(*iso->refusal), RefusalReason::OpcodeForbidden);
      EXPECT_THAT(iso->refusal->message,
                  HasSubstr(n == 7 ? "ScanPush" : "RunResume"))
          << name;
    }
  }
  EXPECT_EQ(refused, (std::vector<int>{6, 7}));
}

// -- the base is the boundary
// ---------------------------------------------------

/// A store holding one frame module that no context imported, and a base over
/// it: its shared code is in the base and was never registered here.
struct MountedFrame {
  Engine engine;
  xanadu::Store store;
  BuiltModule built;
  Manifold manifold;
  ContextBase base;

  MountedFrame() {
    auto &vm            = engine.vm;
    const CellRef a     = engine.arena.makeCell();
    const CellRef r     = engine.arena.makeCell();
    const auto reserved = vm.reserveFrameDescriptor();
    EXPECT_TRUE(reserved);
    const CellRef add = vm.mintOpcode(OpcodeKind::Add, "#TEST");
    engine.core.bindInput(add, a);
    engine.core.bindInput(add, a);
    engine.core.bindOutput(add, r);
    const CellRef ret = vm.mintOpcode(OpcodeKind::ReturnFrame, "#TEST");
    engine.core.bindInput(ret, *reserved);
    EXPECT_TRUE(
        engine.arena.link(add, engine.core.dims().spin, DimVector::POS, ret));
    EXPECT_TRUE(vm.finalizeFrameDescriptor(
        *reserved, {.entry         = add,
                    .locals        = {a, r},
                    .argumentPorts = {{a, FramePortKind::Cell}},
                    .resultPorts   = {{r, FramePortKind::Cell}}}));
    auto builder = ModuleBuilder::create(engine.core, "lib:base-frame", "1");
    EXPECT_TRUE(builder) << builder.error().message;
    const auto def = builder->addDefinition(*reserved);
    EXPECT_TRUE(def);
    EXPECT_TRUE(builder->addOp(add));
    EXPECT_TRUE(builder->addOp(ret));
    EXPECT_TRUE(builder->addExport({.key            = "twice",
                                    .kind           = SymbolKind::Routine,
                                    .definition     = *def,
                                    .routine        = {},
                                    .frameSignature = true}));
    auto made = builder->build();
    EXPECT_TRUE(made) << made.error().message;
    built = *made;
    authorStore(engine, built.module, store);
    manifold = store.rebuildManifold(store.primaryCurrentVersion());
    base = ContextBase{.manifold = &manifold, .reader = &store, .setup = {}};
  }
};

TEST(SandboxBaseTest,
     SharedCodeInTheBaseRunsBecauseInstantiateRegisteredItsOps) {
  MountedFrame mounted;
  Sandboxed over{true, &mounted.base};
  const auto set = over.context->moduleSet();
  ASSERT_TRUE(set);
  const auto id = over.context->lookup(*set, "lib:base-frame");
  ASSERT_TRUE(id) << id.error().message;
  const auto inst = over.context->instantiate(
      *set, *id, {.budget = {}, .sandbox = profile(OpcodeProfile::Isolated)});
  ASSERT_TRUE(inst) << inst.error().message;
  const auto symbol =
      over.context->resolve(*set, "lib:base-frame", ExportKey{"twice"});
  ASSERT_TRUE(symbol) << symbol.error().message;
  const auto callee = over.context->bind(*symbol, *inst);
  ASSERT_TRUE(callee) << callee.error().message;
  auto scope = over.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto done      = over.call(*scope, *callee, {std::int64_t{21}});
  const auto *returned = std::get_if<Returned>(&done.outcome);
  ASSERT_NE(returned, nullptr)
      << (Sandboxed::faultOf(done) ? Sandboxed::faultOf(done)->message : "");
  EXPECT_EQ(over.intOf(returned->values.at(0)), 42);
}

TEST(SandboxBaseTest, TheOpEnumerationOfABaseModuleIsCheckedAtInstantiate) {
  MountedFrame mounted;
  Sandboxed over{true, &mounted.base};
  const auto set = over.context->moduleSet();
  ASSERT_TRUE(set);
  const auto id = over.context->lookup(*set, "lib:base-frame");
  ASSERT_TRUE(id);
  const auto refused = over.context->instantiate(
      *set, *id, {.budget = {}, .sandbox = profile(OpcodeProfile::Sealed)});
  ASSERT_FALSE(refused);
  EXPECT_EQ(refusalOf(refused.error()), RefusalReason::OpcodeForbidden);
  EXPECT_THAT(refused.error().message, HasSubstr("lib:base-frame"));
}

} // namespace
} // namespace module_test
