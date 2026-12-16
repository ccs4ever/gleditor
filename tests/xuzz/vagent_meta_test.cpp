#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vagent/checker.hpp"
#include "common/xanadu/vagent/frontend.hpp"
#include "common/xanadu/vagent/meta.hpp"
#include "common/xanadu/vagent/parser.hpp"

namespace {
using namespace xanadu::vagent;
using zigzag::CellRef;
using zigzag::DimVector;
using zigzag::Negward;
using zigzag::Posward;
using zigzag::vortex::CellValue;
using zigzag::vortex::OpcodeKind;

// ---------------------------------------------------------------------------
// Checker-side helpers: the full parse → resolve → expand → check pipeline
// so code"…" literals carry fragment records.
// ---------------------------------------------------------------------------

std::vector<Diagnostic> diagnostics(std::string_view source) {
  auto program = compile(source);
  return program ? std::vector<Diagnostic>{} : std::move(program.error());
}

std::string describe(const std::vector<Diagnostic> &errors) {
  std::string result;
  for (const auto &error : errors) result += formatDiagnostic(error) + '\n';
  return result;
}

void rejects(std::string_view source, DiagnosticCode code) {
  const auto errors = diagnostics(source);
  EXPECT_FALSE(errors.empty());
  EXPECT_TRUE(std::ranges::any_of(errors, [&](const Diagnostic &error) {
    return error.code == code;
  })) << describe(errors);
}

void accepts(std::string_view source) {
  const auto errors = diagnostics(source);
  EXPECT_TRUE(errors.empty()) << describe(errors);
}

// ---------------------------------------------------------------------------
// Engine-side harness: one arena, one core/VM, a minted bind set.
// ---------------------------------------------------------------------------

struct MetaHarness {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  CellRef programRoot{zigzag::noCell};
  CellRef agentCell{zigzag::noCell};
  std::optional<MetaRuntime> meta;

  MetaHarness() {
    programRoot = arena.makeCell();
    agentCell   = arena.makeCell();
    auto binds  = mintMetaBindSet(arena, core, programRoot, agentCell);
    EXPECT_TRUE(binds.has_value()) << (binds ? "" : binds.error());
    if (binds) meta.emplace(core, vm, *binds);
  }
  MetaRuntime &rt() { return *meta; }
  const MetaBindSet &binds() { return meta->binds(); }
};

/// A module cell labelled `name` filed on the program root's +d.stdlib.
CellRef mintModule(MetaHarness &h, std::string_view name) {
  const auto module = h.arena.makeCell(name);
  zigzag::expectWritten(
      h.arena.link(h.programRoot, h.core.dims().stdlib, Posward, module));
  return module;
}

/// A symbol cell whose *content* is `name` — §6.1's "symbols are cell
/// content" — on the module's +d.vars rank.
CellRef mintSymbol(MetaHarness &h, CellRef module, std::string_view name) {
  const auto symbol = h.arena.makeCell(name);
  zigzag::expectWritten(
      h.arena.link(module, h.core.dims().vars, Posward, symbol));
  return symbol;
}

/// A clause carrying label `label` on `cell`'s +d.clause rank.
CellRef mintClause(MetaHarness &h, CellRef cell, std::string_view label) {
  const auto clause = h.arena.makeCell();
  zigzag::expectWritten(h.arena.link(clause, h.core.dims().name, Posward,
                                     h.arena.makeCell(label)));
  zigzag::expectWritten(
      h.arena.link(cell, h.core.dims().clause, Posward, clause));
  return clause;
}

/// A fragment head: `+d.entry → entry` plus `+d.name → label`.
CellRef mintHead(MetaHarness &h, CellRef entry, std::string_view label) {
  const auto head = h.arena.makeCell();
  zigzag::expectWritten(
      h.arena.link(head, h.binds().dims.entry, Posward, entry));
  if (!label.empty())
    zigzag::expectWritten(h.arena.link(head, h.core.dims().name, Posward,
                                       h.arena.makeCell(label)));
  return head;
}

/// A descriptor cell with `result`/`produced` records on +d.vars.
struct Descriptor {
  CellRef cell;
  CellRef result;
  CellRef produced;
  CellRef resultRec;
};
Descriptor mintDescriptor(MetaHarness &h, CellRef head) {
  const auto descriptor = h.arena.makeCell();
  zigzag::expectWritten(
      h.arena.link(head, h.core.dims().values, Posward, descriptor));
  Descriptor out{descriptor, h.arena.makeCell(), h.arena.makeScalarCell(false),
                 zigzag::noCell};
  const auto record = [&](std::string_view key, CellRef value) {
    const auto rec = h.arena.makeCell(key);
    zigzag::expectWritten(
        h.arena.link(rec, h.core.dims().values, Posward, value));
    zigzag::expectWritten(
        h.arena.link(zigzag::rankTail(h.arena, descriptor, h.core.dims().vars),
                     h.core.dims().vars, Posward, rec));
    return rec;
  };
  out.resultRec = record("result", out.result);
  (void)record("produced", out.produced);
  return out;
}

// ===========================================================================
// Checker tests
// ===========================================================================

TEST(VagentMetaTest, StdMetaImportAccepted) {
  accepts(R"(
import std:meta
agent MetaUser {
  def probe(): Int { 0 }
}
)");
}

TEST(VagentMetaTest, ReadSurfaceMembersCheck) {
  accepts(R"(
import std:meta
agent MetaUser {
  def probe(): Int {
    let root := program()
    let mine := agent_cell()
    let mod := module_named("demo")
    let sym := symbol_named("demo", "Forager")
    let plans := clauses_of(root)
    let t := test_of(root)
    let b := body_of(root)
    let p := plan_named("demo:Forager.f")
    let c := code_named("demo:Forager.f")
    let l := label_of(root)
    let ok := validate(root)
    let w := weight_of(root)
    let v := value_of(root)
    let r := next_rand(root)
    0
  }
}
)");
}

TEST(VagentMetaTest, RunIsReservedOnlyUnderTheImport) {
  // Without the import a user `run` is an ordinary decl.
  accepts(R"(
agent Plain {
  def run(): Int { 1 }
  def use(): Int { run() }
}
)");
  // With it, declarations and bindings may not shadow run/value_of.
  rejects(R"(
import std:meta
agent MetaUser {
  def run(): Int { 1 }
}
)",
          DiagnosticCode::InvalidIdentifier);
  rejects(R"(
import std:meta
agent MetaUser {
  def probe(): Int {
    let run := 1
    run
  }
}
)",
          DiagnosticCode::InvalidIdentifier);
  rejects(R"(
import std:meta
agent MetaUser {
  def value_of(x: Cell): Int { 0 }
}
)",
          DiagnosticCode::InvalidIdentifier);
}

TEST(VagentMetaTest, ReservedModulePrefixesRefused) {
  rejects("module src:demo\nagent A { def f(): Int { 0 } }\n",
          DiagnosticCode::InvalidIdentifier);
  // Module-path segments are words — the reserved head is what the
  // refusal keys on, so `reify:m`/`patch:x` exercise it.
  rejects("module reify:m\nagent A { def f(): Int { 0 } }\n",
          DiagnosticCode::InvalidIdentifier);
  rejects("module patch:x\nagent A { def f(): Int { 0 } }\n",
          DiagnosticCode::InvalidIdentifier);
  // A qualified-looking name outside the reserved heads stays legal.
  accepts("module demo:mirror\nagent A { def f(): Int { 0 } }\n");
}

TEST(VagentMetaTest, RunSpecialFormTypesResultAndList) {
  // run(c) on a nullary fragment gives back the body's result type.
  accepts(R"(
import std:meta
agent MetaUser {
  def probe(): Int { run(code"40 + 2") }
}
)");
  // Heterogeneous argument lists are legal — the only call form that
  // allows them.
  accepts(R"(
import std:meta
agent MetaUser {
  def probe(): Int { run(code"n: Int, s: Str | n", [1, "x"]) }
}
)");
  // The second operand must be a list literal.
  rejects(R"(
import std:meta
agent MetaUser {
  def probe(): Int { run(code"1", 5) }
}
)",
          DiagnosticCode::TypeMismatch);
  // A statically-known fragment checks arity at compile time.
  rejects(R"(
import std:meta
agent MetaUser {
  def probe(): Int { run(code"n: Int, m: Int | n", [1]) }
}
)",
          DiagnosticCode::TypeMismatch);
  // … and element types against the declared signature.
  rejects(R"(
import std:meta
agent MetaUser {
  def probe(): Int { run(code"n: Int | n", ["oops"]) }
}
)",
          DiagnosticCode::TypeMismatch);
  // A Code-parameterized fragment is splice-only: a named refusal.
  rejects(R"(
import std:meta
agent MetaUser {
  def probe(): Int { run(code"p: Code<Int> | splice p", [code"1"]) }
}
)",
          DiagnosticCode::InvalidDeclaration);
  // The operand itself must be a fragment.
  rejects(R"(
import std:meta
agent MetaUser {
  def probe(): Int { run(7) }
}
)",
          DiagnosticCode::TypeMismatch);
}

TEST(VagentMetaTest, RunIsAnAction) {
  // A pure context refuses run like every other action.
  rejects(R"(
import std:meta
agent MetaUser {
  var x: Int := run(code"1")
}
)",
          DiagnosticCode::ImpureCondition);
}

TEST(VagentMetaTest, ReifySpecialForm) {
  accepts(R"(
import std:meta
agent MetaUser {
  def probe(): Code<Int> { reify(code"1") }
}
)");
  rejects(R"(
import std:meta
agent MetaUser {
  def probe(): Int { reify(3) }
}
)",
          DiagnosticCode::TypeMismatch);
  rejects(R"(
import std:meta
agent MetaUser {
  def probe(): Int { reify(code"1", code"2") }
}
)",
          DiagnosticCode::TypeMismatch);
}

TEST(VagentMetaTest, MetaMembersQualifiedThroughAlias) {
  accepts(R"(
import std:meta as m
agent MetaUser {
  def probe(): Int {
    let r := m.program()
    let v := m.value_of(r)
    0
  }
}
)");
}

// ===========================================================================
// Engine tests
// ===========================================================================

TEST(VagentMetaTest, BindMintRefusesUnderLiveMarks) {
  MetaHarness h;
  const auto extra   = h.arena.makeCell();
  const auto mark    = h.arena.mark();
  const auto refused = mintMetaBindSet(h.arena, h.core, h.programRoot, extra);
  EXPECT_FALSE(refused.has_value());
  EXPECT_TRUE(h.arena.release(mark));
}

TEST(VagentMetaTest, ModuleSymbolAndPlanNamed) {
  MetaHarness h;
  const auto demo    = mintModule(h, "demo");
  const auto forager = mintSymbol(h, demo, "Forager");
  const auto clause  = mintClause(h, forager, "demo:Forager.f");

  EXPECT_EQ(h.rt().program(), h.programRoot);
  EXPECT_EQ(h.rt().agentCell(), h.agentCell);
  EXPECT_EQ(h.rt().moduleNamed("demo"), demo);
  EXPECT_FALSE(h.rt().moduleNamed("absent").has_value());
  // Symbols are cell content on the module's d.vars rank.
  EXPECT_EQ(h.rt().symbolNamed("demo", "Forager"), forager);
  EXPECT_FALSE(h.rt().symbolNamed("demo", "Absent").has_value());
  EXPECT_FALSE(h.rt().symbolNamed("absent", "Forager").has_value());
  // clauses_of walks the symbol's +d.clause rank.
  EXPECT_EQ(h.rt().clausesOf(forager).size(), 1U);
  EXPECT_EQ(h.rt().clausesOf(forager).front(), clause);
  // plan_named matches the full qualified spelling on the clause's
  // +d.name label, and the module arm narrows on a resolvable
  // qualifier.
  EXPECT_EQ(h.rt().planNamed("demo:Forager.f"), clause);
  EXPECT_FALSE(h.rt().planNamed("Forager.f").has_value());
  // label_of is the +d.name text.
  EXPECT_EQ(h.rt().labelOf(clause), "demo:Forager.f");
}

TEST(VagentMetaTest, CodeNamedTreatsLabelsAsOpaque) {
  MetaHarness h;
  const auto entry = h.vm.mintOpcode(OpcodeKind::Return);
  const auto head  = mintHead(h, entry, "demo:Forager.f");
  zigzag::expectWritten(
      h.arena.link(h.agentCell, h.binds().dims.code, Posward, head));
  // The registered head rank wins…
  EXPECT_EQ(h.rt().codeNamed("demo:Forager.f"), head);
  // …and a first-`:` split never reroutes to a module arm.
  mintModule(h, "demo");
  EXPECT_EQ(h.rt().codeNamed("demo:Forager.f"), head);
  EXPECT_FALSE(h.rt().codeNamed("Forager.f").has_value());
}

TEST(VagentMetaTest, CodeNamedFallsBackToProgramImage) {
  MetaHarness h;
  const auto demo    = mintModule(h, "demo");
  const auto forager = mintSymbol(h, demo, "Forager");
  const auto entry   = h.vm.mintOpcode(OpcodeKind::Return);
  // A head buried in the program image: symbol +d.values → head.
  const auto head = mintHead(h, entry, "demo:Forager.f");
  zigzag::expectWritten(
      h.arena.link(forager, h.core.dims().values, Posward, head));
  // Nothing on the agent's d.code rank — the program walk finds it.
  EXPECT_EQ(h.rt().codeNamed("demo:Forager.f"), head);
}

TEST(VagentMetaTest, HeadVsOpAttachResolution) {
  MetaHarness h;
  const auto op   = h.vm.mintOpcode(OpcodeKind::Return);
  const auto head = mintHead(h, op, "h");
  const auto bare = h.arena.makeCell();
  EXPECT_EQ(h.rt().graphRoot(op), op);
  EXPECT_EQ(h.rt().graphRoot(head), op);
  EXPECT_FALSE(h.rt().graphRoot(bare).has_value());
}

TEST(VagentMetaTest, TestAndBodyWrapMemoizesClauseSide) {
  MetaHarness h;
  const auto entry  = h.vm.mintOpcode(OpcodeKind::Return);
  const auto attach = mintHead(h, entry, "demo:key");
  const auto clause = h.arena.makeCell();
  zigzag::expectWritten(
      h.arena.link(clause, h.core.dims().grab, Posward, attach));
  zigzag::expectWritten(
      h.arena.link(clause, h.core.dims().spin, Posward, attach));

  const auto first  = h.rt().testOf(clause);
  const auto second = h.rt().testOf(clause);
  ASSERT_TRUE(first.has_value());
  EXPECT_EQ(first, second) << "same clause + same key must memo-hit";

  // The wrapper is a session-side head: +d.entry delegates to the
  // attach (a second +d.entry → entry edge would evict the attach's —
  // -d edges are single-valued), so the chain resolves attach → entry.
  EXPECT_EQ(h.arena.linked(*first, h.binds().dims.entry, Posward), attach);
  EXPECT_EQ(h.arena.linked(attach, h.binds().dims.entry, Posward), entry);
  EXPECT_TRUE(
      zigzag::rankAfter(h.arena, h.agentCell, h.binds().dims.code).empty());

  const auto body = h.rt().bodyOf(clause);
  ASSERT_TRUE(body.has_value());
  EXPECT_NE(body, first) << "test/body memo records coexist";

  // The memo record: clause +d.code → {+d.values → wrapper, +d.name →
  // kind, +d.grab → fresh scalar key cell}.
  const auto record = h.arena.linked(clause, h.binds().dims.code, Posward);
  ASSERT_TRUE(record.has_value());
  EXPECT_EQ(h.arena.linked(*record, h.core.dims().values, Posward), first);
  const auto kind = h.arena.linked(*record, h.core.dims().name, Posward);
  ASSERT_TRUE(kind.has_value());
  EXPECT_EQ(h.arena.textOf(*kind), "test");
  const auto keyCell = h.arena.linked(*record, h.core.dims().grab, Posward);
  ASSERT_TRUE(keyCell.has_value());
  EXPECT_EQ(h.arena.textOf(*keyCell), "demo:key");
}

TEST(VagentMetaTest, LabellessAttachNeverMemoizes) {
  MetaHarness h;
  const auto entry  = h.vm.mintOpcode(OpcodeKind::Return);
  const auto attach = mintHead(h, entry, "");
  const auto clause = h.arena.makeCell();
  zigzag::expectWritten(
      h.arena.link(clause, h.core.dims().grab, Posward, attach));

  const auto first  = h.rt().testOf(clause);
  const auto second = h.rt().testOf(clause);
  ASSERT_TRUE(first.has_value());
  ASSERT_TRUE(second.has_value());
  EXPECT_NE(first, second) << "a label-less attach rewraps every time";
  EXPECT_FALSE(h.arena.linked(clause, h.binds().dims.code, Posward).has_value())
      << "…and no memo record is created";
}

TEST(VagentMetaTest, HeadlessRunRefuses) {
  MetaHarness h;
  const auto op      = h.vm.mintOpcode(OpcodeKind::Return);
  const auto outcome = h.rt().runFragment(op, {});
  EXPECT_EQ(outcome.refusal, MetaRunOutcome::Refusal::NotAHead);
  const auto bare = h.arena.makeCell();
  EXPECT_EQ(h.rt().runFragment(bare, {}).refusal,
            MetaRunOutcome::Refusal::NotAHead);
}

TEST(VagentMetaTest, RunChecksDescriptorArityAndSpills) {
  MetaHarness h;
  // A fragment whose body writes `produced := true` then returns: a
  // Value op on the descriptor's produced cell + a Return tail.
  const auto ret   = h.vm.mintOpcode(OpcodeKind::Return);
  const auto write = h.vm.mintOpcode(OpcodeKind::Value);
  zigzag::expectWritten(h.arena.link(write, h.core.dims().spin, Posward, ret));

  const auto head       = mintHead(h, write, "demo:frag");
  const auto descriptor = mintDescriptor(h, head);
  // Value's in-wing: [target cell, off, len, replacement]. The
  // replacement operand is a cell whose content is `true`.
  const auto zero = h.arena.makeScalarCell(std::int64_t{0});
  const auto yes  = h.arena.makeScalarCell(true);
  h.core.bindInput(write, descriptor.produced);
  h.core.bindInput(write, zero);
  h.core.bindInput(write, zero);
  h.core.bindInput(write, yes);
  const auto sink = h.arena.makeCell();
  h.core.bindOutput(write, sink);

  // A param cell on +d.grab enforces arity.
  const auto param = h.arena.makeCell();
  zigzag::expectWritten(
      h.arena.link(param, h.core.dims().name, Posward, h.arena.makeCell("n")));
  zigzag::expectWritten(
      h.arena.link(descriptor.cell, h.core.dims().grab, Posward, param));
  EXPECT_EQ(h.rt().runFragment(head, {}).refusal,
            MetaRunOutcome::Refusal::ArityMismatch);
  zigzag::expectWritten(
      h.arena.unlink(descriptor.cell, h.core.dims().grab, Posward));

  // Spill: produced=false before the run; the body writes true; the
  // outcome reports the post-run flag and the descriptor is restored.
  const auto outcome = h.rt().runFragment(head, {});
  EXPECT_EQ(outcome.refusal, MetaRunOutcome::Refusal::None) << outcome.detail;
  EXPECT_TRUE(outcome.produced);
  EXPECT_EQ(h.arena.asBool(descriptor.produced), false)
      << "descriptor spill must restore produced";
}

TEST(VagentMetaTest, ValidateWalksOpGraph) {
  MetaHarness h;
  const OpcodeKind ops[] = {OpcodeKind::Nop, OpcodeKind::Return};
  const auto sequence    = h.vm.assembleSequence(ops);
  ASSERT_TRUE(sequence.has_value());
  EXPECT_TRUE(h.rt().validate(*sequence).ok);

  // A run-reachable graph tailing on anything but Return fails.
  const auto dangling = h.vm.mintOpcode(OpcodeKind::Nop);
  const auto report   = h.rt().validate(dangling);
  EXPECT_FALSE(report.ok);
  EXPECT_NE(report.detail.find("Return"), std::string::npos);

  // An out-of-range op int64 fails on the bound ceiling.
  const auto bogus = h.arena.makeScalarCell(std::int64_t{9999});
  EXPECT_FALSE(h.rt().validate(bogus).ok);

  // A bound-output New in a run-reachable graph fails.
  const auto alloc = h.vm.mintOpcode(OpcodeKind::New);
  const auto fin   = h.vm.mintOpcode(OpcodeKind::Return);
  zigzag::expectWritten(h.arena.link(alloc, h.core.dims().spin, Posward, fin));
  const auto cell = h.arena.makeCell();
  const auto dim  = h.arena.makeScalarCell(std::int64_t{h.binds().dims.weight});
  const auto pos  = h.arena.makeScalarCell(std::int64_t{1});
  h.core.bindInput(alloc, cell);
  h.core.bindInput(alloc, dim);
  h.core.bindInput(alloc, pos);
  const auto outSlot = h.arena.makeCell();
  h.core.bindOutput(alloc, outSlot);
  EXPECT_TRUE(h.rt().validate(alloc).ok);

  // An impure op (New) under a pure-flagged descriptor fails.
  MetaValidateOptions pure{.runReachable = true, .expectPure = true};
  EXPECT_FALSE(h.rt().validate(alloc, pure).ok);
}

TEST(VagentMetaTest, ValidateRejectsBrokenControlTargets) {
  MetaHarness h;
  // A Jump whose target slot names a non-op cell.
  const auto jump    = h.vm.mintOpcode(OpcodeKind::Jump);
  const auto notAnOp = h.arena.makeCell("text");
  h.core.bindInput(jump, notAnOp);
  EXPECT_FALSE(h.rt().validate(jump, {.runReachable = false}).ok);
  // A Jump with no slot at all fails the missing-target check.
  const auto bare = h.vm.mintOpcode(OpcodeKind::Jump);
  EXPECT_FALSE(h.rt().validate(bare, {.runReachable = false}).ok);
  // A Jump to an op is fine when the graph isn't run-reachable.
  const auto landing = h.vm.mintOpcode(OpcodeKind::Return);
  const auto good    = h.vm.mintOpcode(OpcodeKind::Jump);
  h.core.bindInput(good, landing);
  EXPECT_TRUE(h.rt().validate(good, {.runReachable = false}).ok);
}

TEST(VagentMetaTest, ValidateReadsEmissionShapeControlTargets) {
  MetaHarness h;
  // Pad the arena so the referent's position exceeds the op-kind ceiling —
  // `isOpCell` on the ref-box then reads a large position, not an opcode.
  for (int i = 0; i < 64; ++i) (void)h.arena.makeCell();
  // The emission convention is two hops: the wing slot holds int64(refBox),
  // the ref-box holds int64(referent) (compiler.cpp bindIn/reference).
  const auto landing = h.vm.mintOpcode(OpcodeKind::Return);
  const auto refBox =
      h.arena.makeScalarCell(static_cast<std::int64_t>(landing));
  const auto jump = h.vm.mintOpcode(OpcodeKind::Jump);
  h.core.bindInput(jump,
                   h.arena.makeScalarCell(static_cast<std::int64_t>(refBox)));
  EXPECT_TRUE(h.rt().validate(jump, {.runReachable = false}).ok);
}

TEST(VagentMetaTest, ValidateAdmitsScanOps) {
  MetaHarness h;
  const auto fail = h.vm.mintOpcode(OpcodeKind::Fail);
  const auto fin  = h.vm.mintOpcode(OpcodeKind::Return);

  // The `?`/scan-builtin emission shapes: (arg, fail-ref) → out, spin on.
  // ScanAny is a pure query — it validates under expectPure.
  const auto any = h.vm.mintOpcode(OpcodeKind::ScanAny);
  h.core.bindInput(any, h.arena.makeCell("0123456789"));
  h.core.bindInput(any, fail);
  h.core.bindOutput(any, h.arena.makeCell());
  zigzag::expectWritten(h.arena.link(any, h.core.dims().spin, Posward, fin));
  EXPECT_TRUE(h.rt().validate(any).ok);
  EXPECT_TRUE(h.rt().validate(any, {.expectPure = true}).ok);

  // ScanTab mutates the cursor — impure, refused under expectPure.
  const auto tab = h.vm.mintOpcode(OpcodeKind::ScanTab);
  h.core.bindInput(tab, h.arena.makeScalarCell(std::int64_t{2}));
  h.core.bindInput(tab, fail);
  h.core.bindOutput(tab, h.arena.makeCell());
  zigzag::expectWritten(h.arena.link(tab, h.core.dims().spin, Posward, fin));
  EXPECT_TRUE(h.rt().validate(tab).ok);
  EXPECT_FALSE(h.rt().validate(tab, {.expectPure = true}).ok);

  // ScanPos validates on both arities: pos() binds only the fail ref.
  const auto pos = h.vm.mintOpcode(OpcodeKind::ScanPos);
  h.core.bindInput(pos, fail);
  h.core.bindOutput(pos, h.arena.makeCell());
  zigzag::expectWritten(h.arena.link(pos, h.core.dims().spin, Posward, fin));
  EXPECT_TRUE(h.rt().validate(pos).ok);

  // ScanPush/ScanPop bracket a frame with no failure target.
  const auto push = h.vm.mintOpcode(OpcodeKind::ScanPush);
  h.core.bindInput(push, h.arena.makeCell("subject"));
  h.core.bindOutput(push, h.arena.makeCell());
  const auto pop = h.vm.mintOpcode(OpcodeKind::ScanPop);
  h.core.bindInput(pop, h.arena.makeCell());
  zigzag::expectWritten(h.arena.link(push, h.core.dims().spin, Posward, pop));
  zigzag::expectWritten(h.arena.link(pop, h.core.dims().spin, Posward, fin));
  EXPECT_TRUE(h.rt().validate(push).ok);
  EXPECT_FALSE(h.rt().validate(push, {.expectPure = true}).ok);
}

TEST(VagentMetaTest, WeightValueLabelAndNextRand) {
  MetaHarness h;
  // Junction arm: +d.weight scalar.
  const auto junction = h.arena.makeCell();
  zigzag::expectWritten(h.arena.link(junction, h.binds().dims.weight, Posward,
                                     h.arena.makeScalarCell(0.75)));
  EXPECT_EQ(h.rt().weightOf(junction), 0.75);

  // Labelled arm: the agent's d.vars record keyed by the label.
  const auto named = h.arena.makeCell();
  zigzag::expectWritten(h.arena.link(named, h.core.dims().name, Posward,
                                     h.arena.makeCell("syn:key")));
  const auto record = h.arena.makeCell("syn:key");
  zigzag::expectWritten(h.arena.link(record, h.core.dims().values, Posward,
                                     h.arena.makeScalarCell(1.25)));
  zigzag::expectWritten(
      h.arena.link(zigzag::rankTail(h.arena, h.agentCell, h.core.dims().vars),
                   h.core.dims().vars, Posward, record));
  EXPECT_EQ(h.rt().weightOf(named), 1.25);

  // value_of is the rendered content; label_of the +d.name text.
  const auto text = h.arena.makeCell("hello");
  EXPECT_EQ(h.rt().valueOf(text), CellValue(std::string{"hello"}));
  const auto scalar = h.arena.makeScalarCell(std::int64_t{7});
  EXPECT_EQ(h.rt().valueOf(scalar), CellValue(std::int64_t{7}));
  EXPECT_EQ(h.rt().labelOf(named), "syn:key");

  // next_rand: deterministic LCG over the seed cell's Int.
  const auto seed  = h.arena.makeScalarCell(std::int64_t{1});
  const auto first = h.rt().nextRand(seed);
  EXPECT_EQ(first, h.rt().nextRand(seed));
  const auto other = h.arena.makeScalarCell(std::int64_t{2});
  EXPECT_NE(first, h.rt().nextRand(other));
}

// ===========================================================================
// reify
// ===========================================================================

/// A recipe member cell: int64 `pos` content, plus an optional name /
/// refFor / values edge.
struct Recipe {
  /// `from +dim(dir) → to` tuple, expressed as four sequential members.
  static void linkTuple(MetaHarness &h, std::vector<CellRef> &out, CellRef from,
                        std::int64_t dir, std::string_view dim, CellRef to) {
    out.push_back(h.arena.makeScalarCell(static_cast<std::int64_t>(from)));
    const auto anchor = h.arena.makeScalarCell(std::int64_t{0});
    zigzag::expectWritten(h.arena.link(anchor, h.core.dims().name, Posward,
                                       h.arena.makeCell(dim)));
    out.push_back(anchor);
    out.push_back(h.arena.makeScalarCell(dir));
    out.push_back(h.arena.makeScalarCell(static_cast<std::int64_t>(to)));
  }
  /// A literal-born field naming `pos` — the source cell whose content
  /// the twin copies.
  static CellRef literal(MetaHarness &h, CellRef pos) {
    return h.arena.makeScalarCell(static_cast<std::int64_t>(pos));
  }
  /// A ref-capture member: +d.refFor → the source slot, optional
  /// +d.name (dimension ref) and +d.values (cap$N binding hint).
  static CellRef refCapture(MetaHarness &h, CellRef slot,
                            std::string_view dimName = {}, bool mark = false) {
    const auto member = h.arena.makeScalarCell(static_cast<std::int64_t>(slot));
    zigzag::expectWritten(
        h.arena.link(member, h.binds().dims.refFor, Posward, slot));
    if (!dimName.empty())
      zigzag::expectWritten(h.arena.link(member, h.core.dims().name, Posward,
                                         h.arena.makeCell(dimName)));
    // A +d.values edge marks a cap$N capture member. It points at the
    // slot — never the binding itself, whose -d.values is
    // single-occupancy; the binding rides the slot's int64.
    if (mark)
      zigzag::expectWritten(
          h.arena.link(member, h.core.dims().values, Posward, slot));
    return member;
  }
  /// Chain members onto the head's +d.recipe (+d.step links).
  static void chain(MetaHarness &h, CellRef head,
                    const std::vector<CellRef> &members) {
    for (std::size_t i = 0; i < members.size(); ++i) {
      if (i == 0)
        zigzag::expectWritten(
            h.arena.link(head, h.binds().dims.recipe, Posward, members[i]));
      else
        zigzag::expectWritten(h.arena.link(members[i - 1], h.core.dims().step,
                                           Posward, members[i]));
    }
  }
};

/// The head's `+d.refs` inventory: head `+d.refs → first record`, then
/// `+d.step` links between records (the §6.1 unified schema).
inline std::vector<CellRef> refsOf(MetaHarness &h, CellRef head) {
  std::vector<CellRef> out;
  for (auto rec = h.arena.linked(head, h.binds().dims.refs, Posward);
       rec && h.arena.contains(*rec);
       rec = h.arena.linked(*rec, h.core.dims().step, Posward))
    out.push_back(*rec);
  return out;
}

TEST(VagentMetaTest, ReifyReplaysRecipeAndMintsLabels) {
  MetaHarness h;
  const auto dim = h.core.findOrMintDimension("d.reify.test");
  ASSERT_NE(dim, zigzag::noCell);

  // Source fragment: a head + two graph cells linked a +d.reify.test→ b.
  const auto a = h.arena.makeCell("content-a");
  const auto b = h.arena.makeCell();
  zigzag::expectWritten(h.arena.link(a, dim, Posward, b));
  const auto entry = h.vm.mintOpcode(OpcodeKind::Return);
  const auto head  = mintHead(h, entry, "src:demo");

  // +d.refs name-record + ref-record on the source head.
  const auto nameRecord = h.arena.makeCell();
  const auto nameCell   = h.arena.makeCell("a");
  zigzag::expectWritten(
      h.arena.link(nameRecord, h.binds().dims.ref, Posward, a));
  zigzag::expectWritten(
      h.arena.link(nameRecord, h.core.dims().name, Posward, nameCell));
  const auto refRecord = h.arena.makeCell();
  zigzag::expectWritten(
      h.arena.link(refRecord, h.binds().dims.ref, Posward, b));
  zigzag::expectWritten(
      h.arena.link(head, h.binds().dims.refs, Posward, nameRecord));
  zigzag::expectWritten(
      h.arena.link(nameRecord, h.core.dims().step, Posward, refRecord));

  // Recipe: literal a, literal b, the link tuple a +d.reify.test→ b.
  std::vector<CellRef> members;
  members.push_back(Recipe::literal(h, a));
  members.push_back(Recipe::literal(h, b));
  Recipe::linkTuple(h, members, a, 1, "d.reify.test", b);
  Recipe::chain(h, head, members);

  const auto copy = h.rt().reify(head);
  ASSERT_TRUE(copy.has_value()) << (copy ? "" : copy.error());
  // The minted label is reify:<src>:<serial> off the shared counter.
  EXPECT_EQ(h.rt().labelOf(*copy), "reify:src:demo:0");

  // Find the twins via the copy's own +d.refs: name-record ref → twinA.
  CellRef twinA{zigzag::noCell};
  for (const auto rec : refsOf(h, *copy)) {
    const auto target = h.arena.linked(rec, h.binds().dims.ref, Posward);
    const auto name   = h.arena.linked(rec, h.core.dims().name, Posward);
    ASSERT_TRUE(target.has_value());
    if (name && h.arena.textOf(*name) == "a") twinA = *target;
  }
  ASSERT_NE(twinA, zigzag::noCell);
  EXPECT_NE(twinA, a);
  EXPECT_EQ(h.arena.textOf(twinA), "content-a");
  const auto twinBLink = h.arena.linked(twinA, dim, Posward);
  ASSERT_TRUE(twinBLink.has_value()) << "the tuple must replay";
  EXPECT_NE(*twinBLink, b);

  // The re-pointed cells carry fresh d.mesh.relocation markers on
  // ref-records; name-records carry none.
  bool sawMarker = false;
  for (const auto rec : refsOf(h, *copy)) {
    const auto target = h.arena.linked(rec, h.binds().dims.ref, Posward);
    const auto name   = h.arena.linked(rec, h.core.dims().name, Posward);
    if (!name && target &&
        h.arena.linked(*target, h.binds().dims.meshRelocation, Posward))
      sawMarker = true;
  }
  EXPECT_TRUE(sawMarker);

  // The copy's own recipe is self-describing — reify again and the
  // replay yields a third graph (serial ticks the counter).
  const auto again = h.rt().reify(*copy);
  ASSERT_TRUE(again.has_value()) << (again ? "" : again.error());
  EXPECT_EQ(h.rt().labelOf(*again), "reify:reify:src:demo:0:1");
}

TEST(VagentMetaTest, ReifyRefCaptureRebindsAndAppendsCloneRank) {
  MetaHarness h;
  const auto a     = h.arena.makeCell();
  const auto entry = h.vm.mintOpcode(OpcodeKind::Return);
  const auto head  = mintHead(h, entry, "src:slots");

  // A cap$N slot naming an *external* binding — the shape real
  // emission mints: the member's +d.values marks the slot itself, and
  // the binding rides the slot's int64 (external → verbatim, shared
  // never copied).
  const auto binding = h.arena.makeCell();
  const auto slot = h.arena.makeScalarCell(static_cast<std::int64_t>(binding));

  std::vector<CellRef> members;
  members.push_back(Recipe::literal(h, a));
  members.push_back(Recipe::refCapture(h, slot, {}, /*mark=*/true));
  Recipe::chain(h, head, members);

  const auto copy = h.rt().reify(head);
  ASSERT_TRUE(copy.has_value()) << (copy ? "" : copy.error());

  // The slot twin re-appends onto the same binding's +d.clone tail and
  // names the binding verbatim. `d.clone` resolves on the d.dims
  // rank — a native system dim, so the arena-local name table does not
  // carry it.
  const auto cloneDim = h.core.findDimension("d.clone");
  ASSERT_TRUE(cloneDim.has_value());
  const auto clones = std::ranges::to<std::vector>(
      zigzag::rankAfter(h.arena, binding, *cloneDim));
  ASSERT_EQ(clones.size(), 1U);
  const auto newSlot = clones.front();
  EXPECT_NE(newSlot, slot);
  const auto referent = h.arena.asInt64(newSlot);
  ASSERT_TRUE(referent.has_value());
  EXPECT_EQ(static_cast<CellRef>(*referent), binding);
}

TEST(VagentMetaTest, ReifyRefusesDimensionMintUnderMarks) {
  MetaHarness h;
  const auto a     = h.arena.makeCell();
  const auto entry = h.vm.mintOpcode(OpcodeKind::Return);
  const auto head  = mintHead(h, entry, "src:dim");
  std::vector<CellRef> members;
  Recipe::linkTuple(h, members, a, 1, "d.never.filed", a);
  Recipe::chain(h, head, members);

  const auto mark = h.arena.mark();
  const auto copy = h.rt().reify(head);
  EXPECT_FALSE(copy.has_value());
  if (!copy) EXPECT_NE(copy.error().find("live marks"), std::string::npos);
  EXPECT_TRUE(h.arena.release(mark));

  // Outside marks the same dim mints and the replay proceeds.
  const auto after = h.rt().reify(head);
  EXPECT_TRUE(after.has_value()) << (after ? "" : after.error());
}

TEST(VagentMetaTest, ReifyRefusesNonHeadOperand) {
  MetaHarness h;
  const auto bare = h.arena.makeCell();
  EXPECT_FALSE(h.rt().reify(bare).has_value());
  const auto op = h.vm.mintOpcode(OpcodeKind::Return);
  EXPECT_FALSE(h.rt().reify(op).has_value());
}

CellRef makeValidFragment(MetaHarness &h, std::string_view label,
                          std::string_view resultType = "()",
                          bool pure                   = false) {
  const auto retOp = h.vm.mintOpcode(OpcodeKind::Return);
  const auto head  = mintHead(h, retOp, label);
  const auto desc  = mintDescriptor(h, head);
  zigzag::expectWritten(h.arena.link(desc.resultRec, h.core.dims().name,
                                     Posward, h.arena.makeCell(resultType)));
  if (pure) {
    const auto pureRec = h.arena.makeCell("pure");
    zigzag::expectWritten(
        h.arena.link(pureRec, h.core.dims().values, Posward,
                     h.arena.makeScalarCell(std::int64_t{1})));
    zigzag::expectWritten(
        h.arena.link(zigzag::rankTail(h.arena, desc.cell, h.core.dims().vars),
                     h.core.dims().vars, Posward, pureRec));
  }
  std::vector<CellRef> members;
  members.push_back(Recipe::literal(h, retOp));
  Recipe::chain(h, head, members);

  // refs
  const auto refRec = h.arena.makeCell();
  zigzag::expectWritten(
      h.arena.link(refRec, h.binds().dims.ref, Posward, retOp));
  zigzag::expectWritten(h.arena.link(retOp, h.binds().dims.meshRelocation,
                                     Posward, h.arena.makeCell("cell")));
  zigzag::expectWritten(
      h.arena.link(head, h.binds().dims.refs, Posward, refRec));
  return head;
}

TEST(VagentMetaTest, ReifySplicesTwinsOntoLineageRank) {
  MetaHarness h;
  const auto sourceHead = makeValidFragment(h, "src:source");

  const auto twin1 = h.rt().reify(sourceHead);
  ASSERT_TRUE(twin1.has_value()) << (twin1 ? "" : twin1.error());

  const auto twin2 = h.rt().reify(sourceHead);
  ASSERT_TRUE(twin2.has_value()) << (twin2 ? "" : twin2.error());

  // Strict 2-degree rank: twin2 +d.lineage -> twin1 +d.lineage -> sourceHead
  EXPECT_EQ(h.arena.linked(*twin2, h.binds().dims.lineage, Posward), *twin1);
  EXPECT_EQ(h.arena.linked(*twin1, h.binds().dims.lineage, Posward),
            sourceHead);
  EXPECT_EQ(h.arena.linked(sourceHead, h.binds().dims.lineage, Negward),
            *twin1);
  EXPECT_EQ(h.arena.linked(*twin1, h.binds().dims.lineage, Negward), *twin2);
}

TEST(VagentMetaTest, RegisterCodeImmediateCommitAndUnderMark) {
  MetaHarness h;
  const auto frag  = makeValidFragment(h, "src:frag1");
  const auto entry = *h.arena.linked(frag, h.binds().dims.entry, Posward);

  EXPECT_EQ(h.rt().registration(frag), "absent");
  EXPECT_FALSE(h.rt().kindRegistered(frag));

  // Immediate commit when marks == 0
  const auto res = h.rt().registerCode(frag);
  ASSERT_TRUE(res.has_value()) << (res ? "" : res.error());
  EXPECT_EQ(*res, frag);
  EXPECT_EQ(h.rt().registration(frag), "committed");
  EXPECT_TRUE(h.rt().kindRegistered(frag));
  EXPECT_TRUE(h.vm.hasOpcodeKind(entry));

  // Under a live mark: queues onto d.pending-reg
  const auto frag2 = makeValidFragment(h, "src:frag2");
  const auto m     = h.arena.mark();
  const auto res2  = h.rt().registerCode(frag2);
  ASSERT_TRUE(res2.has_value()) << (res2 ? "" : res2.error());
  EXPECT_EQ(h.rt().registration(frag2), "pending");
  EXPECT_FALSE(h.rt().kindRegistered(frag2));

  // Unwinds cleanly on release
  EXPECT_TRUE(h.arena.release(m));
  EXPECT_EQ(h.rt().registration(frag2), "absent");

  // Under mark with discard: commits via drainPendingRegisters
  const auto frag3 = makeValidFragment(h, "src:frag3");
  const auto m2    = h.arena.mark();
  const auto res3  = h.rt().registerCode(frag3);
  ASSERT_TRUE(res3.has_value());
  EXPECT_EQ(h.rt().registration(frag3), "pending");
  EXPECT_TRUE(h.arena.discard(m2));

  const auto drained = h.rt().drainPendingRegisters();
  EXPECT_EQ(drained, 1U);
  EXPECT_EQ(h.rt().registration(frag3), "committed");
  EXPECT_TRUE(h.rt().kindRegistered(frag3));
}

TEST(VagentMetaTest, RegisterAllMutuallyRecursiveHeads) {
  MetaHarness h;

  const auto retA  = h.vm.mintOpcode(OpcodeKind::Return);
  const auto callA = h.vm.mintOpcode(OpcodeKind::Call);
  const auto retB  = h.vm.mintOpcode(OpcodeKind::Return);
  const auto callB = h.vm.mintOpcode(OpcodeKind::Call);

  const auto refBoxB = h.arena.makeScalarCell(static_cast<std::int64_t>(callB));
  h.core.bindInput(callA, refBoxB);
  zigzag::expectWritten(h.arena.link(callA, h.core.dims().spin, Posward, retA));

  const auto refBoxA = h.arena.makeScalarCell(static_cast<std::int64_t>(callA));
  h.core.bindInput(callB, refBoxA);
  zigzag::expectWritten(h.arena.link(callB, h.core.dims().spin, Posward, retB));

  const auto headA = mintHead(h, callA, "fragA");
  const auto descA = mintDescriptor(h, headA);
  zigzag::expectWritten(h.arena.link(descA.result, h.core.dims().name, Posward,
                                     h.arena.makeCell("()")));

  std::vector<CellRef> membersA;
  membersA.push_back(Recipe::literal(h, callA));
  membersA.push_back(Recipe::literal(h, refBoxB));
  membersA.push_back(Recipe::literal(h, retA));
  Recipe::chain(h, headA, membersA);

  const auto refRecA1 = h.arena.makeCell();
  zigzag::expectWritten(
      h.arena.link(refRecA1, h.binds().dims.ref, Posward, callA));
  zigzag::expectWritten(h.arena.link(callA, h.binds().dims.meshRelocation,
                                     Posward, h.arena.makeCell("cell")));
  const auto refRecA2 = h.arena.makeCell();
  zigzag::expectWritten(
      h.arena.link(refRecA2, h.binds().dims.ref, Posward, retA));
  zigzag::expectWritten(h.arena.link(retA, h.binds().dims.meshRelocation,
                                     Posward, h.arena.makeCell("cell")));
  const auto nameRecA = h.arena.makeCell();
  zigzag::expectWritten(h.arena.link(nameRecA, h.core.dims().name, Posward,
                                     h.arena.makeCell("fragB")));
  zigzag::expectWritten(h.arena.link(nameRecA, h.core.dims().grab, Posward,
                                     h.arena.makeCell("call")));
  zigzag::expectWritten(
      h.arena.link(headA, h.binds().dims.refs, Posward, refRecA1));
  zigzag::expectWritten(
      h.arena.link(refRecA1, h.core.dims().step, Posward, refRecA2));
  zigzag::expectWritten(
      h.arena.link(refRecA2, h.core.dims().step, Posward, nameRecA));

  const auto headB = mintHead(h, callB, "fragB");
  const auto descB = mintDescriptor(h, headB);
  zigzag::expectWritten(h.arena.link(descB.result, h.core.dims().name, Posward,
                                     h.arena.makeCell("()")));

  std::vector<CellRef> membersB;
  membersB.push_back(Recipe::literal(h, callB));
  membersB.push_back(Recipe::literal(h, refBoxA));
  membersB.push_back(Recipe::literal(h, retB));
  Recipe::chain(h, headB, membersB);

  const auto refRecB1 = h.arena.makeCell();
  zigzag::expectWritten(
      h.arena.link(refRecB1, h.binds().dims.ref, Posward, callB));
  zigzag::expectWritten(h.arena.link(callB, h.binds().dims.meshRelocation,
                                     Posward, h.arena.makeCell("cell")));
  const auto refRecB2 = h.arena.makeCell();
  zigzag::expectWritten(
      h.arena.link(refRecB2, h.binds().dims.ref, Posward, retB));
  zigzag::expectWritten(h.arena.link(retB, h.binds().dims.meshRelocation,
                                     Posward, h.arena.makeCell("cell")));
  const auto nameRecB = h.arena.makeCell();
  zigzag::expectWritten(h.arena.link(nameRecB, h.core.dims().name, Posward,
                                     h.arena.makeCell("fragA")));
  zigzag::expectWritten(h.arena.link(nameRecB, h.core.dims().grab, Posward,
                                     h.arena.makeCell("call")));
  zigzag::expectWritten(
      h.arena.link(headB, h.binds().dims.refs, Posward, refRecB1));
  zigzag::expectWritten(
      h.arena.link(refRecB1, h.core.dims().step, Posward, refRecB2));
  zigzag::expectWritten(
      h.arena.link(refRecB2, h.core.dims().step, Posward, nameRecB));

  std::vector<CellRef> batch = {headA, headB};
  const auto res             = h.rt().registerAll(batch);
  ASSERT_TRUE(res.has_value()) << (res ? "" : res.error());
  EXPECT_EQ(res->size(), 2U);
  EXPECT_EQ(h.rt().registration(headA), "committed");
  EXPECT_EQ(h.rt().registration(headB), "committed");
}

TEST(VagentMetaTest, AsBodyDimNamedVarOf) {
  MetaHarness h;
  // dimNamed
  EXPECT_EQ(h.rt().dimNamed("d.code"), h.binds().dims.code);
  EXPECT_EQ(h.rt().dimNamed("d.nonexistent"), std::nullopt);

  // varOf
  const auto owner = h.arena.makeCell();
  EXPECT_EQ(h.rt().varOf(owner, "my_var"), std::nullopt);
  const auto rec = h.arena.makeCell("my_var");
  const auto val = h.arena.makeCell("value_text");
  zigzag::expectWritten(h.arena.link(rec, h.core.dims().values, Posward, val));
  zigzag::expectWritten(h.arena.link(owner, h.core.dims().vars, Posward, rec));
  EXPECT_EQ(h.rt().varOf(owner, "my_var"), val);

  // asBody
  const auto validHead = makeValidFragment(h, "src:body", "()");
  EXPECT_EQ(h.rt().asBody(validHead), validHead);

  const auto nonVoidHead = makeValidFragment(h, "src:non_void", "Int");
  EXPECT_EQ(h.rt().asBody(nonVoidHead), std::nullopt);

  const auto bareCell = h.arena.makeCell();
  EXPECT_EQ(h.rt().asBody(bareCell), std::nullopt);
}

TEST(VagentMetaTest, JoinBatchWriteAndLink) {
  MetaHarness h;
  const auto batch = h.arena.makeCell();

  // Create target cell for write
  const auto targetCell = h.arena.makeCell();
  const auto targetBox =
      h.arena.makeScalarCell(static_cast<std::int64_t>(targetCell));
  const auto valCell = h.arena.makeScalarCell(std::int64_t{42});

  // Tuple 1: "write"
  const auto tuple1 = h.arena.makeCell("write");
  zigzag::expectWritten(
      h.arena.link(tuple1, h.core.dims().grab, Posward, targetBox));
  zigzag::expectWritten(
      h.arena.link(targetBox, h.core.dims().step, Posward, valCell));

  // Tuple 2: "link"
  const auto cellA = h.arena.makeCell();
  const auto cellB = h.arena.makeCell();
  const auto boxA  = h.arena.makeScalarCell(static_cast<std::int64_t>(cellA));
  const auto boxDim =
      h.arena.makeScalarCell(static_cast<std::int64_t>(h.binds().dims.weight));
  const auto dirCell = h.arena.makeScalarCell(std::int64_t{1});
  const auto boxB    = h.arena.makeScalarCell(static_cast<std::int64_t>(cellB));

  const auto tuple2 = h.arena.makeCell("link");
  zigzag::expectWritten(
      h.arena.link(tuple2, h.core.dims().grab, Posward, boxA));
  zigzag::expectWritten(
      h.arena.link(boxA, h.core.dims().step, Posward, boxDim));
  zigzag::expectWritten(
      h.arena.link(boxDim, h.core.dims().step, Posward, dirCell));
  zigzag::expectWritten(
      h.arena.link(dirCell, h.core.dims().step, Posward, boxB));

  // Chain tuples on batch +d.grab -> +d.step
  zigzag::expectWritten(
      h.arena.link(batch, h.core.dims().grab, Posward, tuple1));
  zigzag::expectWritten(
      h.arena.link(tuple1, h.core.dims().step, Posward, tuple2));

  EXPECT_TRUE(h.rt().joinBatch(batch));
  EXPECT_EQ(h.arena.asInt64(targetCell), 42);
  EXPECT_EQ(h.arena.linked(cellA, h.binds().dims.weight, Posward), cellB);

  // joinBatch refuses writing to an opcode cell
  const auto opCell   = h.vm.mintOpcode(OpcodeKind::Return);
  const auto badBatch = h.arena.makeCell();
  const auto badTuple = h.arena.makeCell("write");
  const auto opBox = h.arena.makeScalarCell(static_cast<std::int64_t>(opCell));
  zigzag::expectWritten(
      h.arena.link(badTuple, h.core.dims().grab, Posward, opBox));
  zigzag::expectWritten(
      h.arena.link(opBox, h.core.dims().step, Posward, valCell));
  zigzag::expectWritten(
      h.arena.link(badBatch, h.core.dims().grab, Posward, badTuple));
  EXPECT_FALSE(h.rt().joinBatch(badBatch));
}

TEST(VagentMetaTest, BuildFragmentFromSpec) {
  MetaHarness h;
  const auto retOp = h.vm.mintOpcode(OpcodeKind::Return);

  const auto spec     = h.arena.makeCell("src:spec_test");
  const auto entryRec = h.arena.makeCell("entry");
  zigzag::expectWritten(
      h.arena.link(entryRec, h.core.dims().values, Posward,
                   h.arena.makeScalarCell(static_cast<std::int64_t>(retOp))));
  zigzag::expectWritten(
      h.arena.link(spec, h.core.dims().vars, Posward, entryRec));

  const auto frag = h.rt().buildFragmentFromSpec(spec);
  ASSERT_TRUE(frag.has_value());
  EXPECT_EQ(h.arena.linked(*frag, h.binds().dims.entry, Posward), retOp);
  EXPECT_EQ(h.rt().labelOf(*frag), "src:spec_test");
}

TEST(VagentMetaTest, LearnGateValidatesOpGraphAndPurity) {
  // Build a harness with program lineage so learn_* reaches learnGate's
  // structural validate arm (P8).
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core(arena);
  zigzag::vortex::VortexVM vm(core);
  const auto programRoot   = arena.makeCell();
  const auto imageBoundary = arena.makeCell();
  const auto agentCell     = arena.makeCell();
  auto binds = mintMetaBindSet(arena, core, programRoot, agentCell);
  ASSERT_TRUE(binds.has_value()) << (binds ? "" : binds.error());
  binds->lineage = MetaLineage{
      programRoot,
      static_cast<std::uint32_t>(arena.denseOf(imageBoundary).value_or(0) + 1)};
  const auto demo = arena.makeCell("demo");
  zigzag::expectWritten(
      arena.link(programRoot, core.dims().stdlib, Posward, demo));
  binds->ownModule = demo;
  const auto goal  = arena.makeCell("Feed");
  zigzag::expectWritten(arena.link(demo, core.dims().vars, Posward, goal));
  MetaRuntime rt(core, vm, *binds);

  const auto &dims        = core.dims();
  const auto mintHeadWith = [&](CellRef entry, std::string_view label,
                                bool pureFlag, std::string_view resultType) {
    const auto head = arena.makeCell();
    zigzag::expectWritten(arena.link(head, binds->dims.entry, Posward, entry));
    zigzag::expectWritten(
        arena.link(head, dims.name, Posward, arena.makeCell(label)));
    const auto desc = arena.makeCell();
    zigzag::expectWritten(arena.link(head, dims.values, Posward, desc));
    const auto addField = [&](std::string_view key, CellRef val) {
      const auto rec = arena.makeCell(key);
      zigzag::expectWritten(arena.link(rec, dims.values, Posward, val));
      zigzag::expectWritten(arena.link(zigzag::rankTail(arena, desc, dims.vars),
                                       dims.vars, Posward, rec));
      return rec;
    };
    const auto resRec = addField("result", arena.makeCell());
    zigzag::expectWritten(
        arena.link(resRec, dims.name, Posward, arena.makeCell(resultType)));
    (void)addField("produced", arena.makeScalarCell(false));
    (void)addField("pure", arena.makeScalarCell(pureFlag));
    (void)addField("closed", arena.makeScalarCell(true));
    (void)addField("arity", arena.makeScalarCell(std::int64_t{0}));
    const auto m = [&](CellRef c) {
      return arena.makeScalarCell(static_cast<std::int64_t>(c));
    };
    const auto anchor = m(binds->dims.entry);
    zigzag::expectWritten(
        arena.link(anchor, dims.name, Posward, arena.makeCell("d.entry")));
    const CellRef rec[] = {m(head),
                           m(entry),
                           m(head),
                           anchor,
                           arena.makeScalarCell(std::int64_t{1}),
                           m(entry)};
    zigzag::expectWritten(
        arena.link(head, binds->dims.recipe, Posward, rec[0]));
    for (std::size_t i = 0; i + 1 < std::size(rec); ++i)
      zigzag::expectWritten(arena.link(rec[i], dims.step, Posward, rec[i + 1]));
    return head;
  };

  // 1. Malformed wing arity (Add with 0 inputs instead of 2) is refused.
  const auto badAdd   = vm.mintOpcode(OpcodeKind::Add);
  const auto badHead  = mintHeadWith(badAdd, "src:bad_arity", true, "Bool");
  const auto okBody   = mintHeadWith(vm.mintOpcode(OpcodeKind::Return),
                                     "src:ok_body", false, "()");
  const auto badArity = rt.learnPlan("demo:Feed", "a1", badHead, okBody);
  ASSERT_FALSE(badArity.has_value());
  EXPECT_NE(badArity.error().find("wing arity"), std::string::npos);

  // 2. Impure op (Link with valid 4-in/1-out arity) smuggled behind a pure=1
  //    descriptor is refused on a pure-required test arm.
  const auto linkOp = vm.mintOpcode(OpcodeKind::Link);
  for (int i = 0; i < 4; ++i) core.bindInput(linkOp, arena.makeCell());
  core.bindOutput(linkOp, arena.makeCell());
  const auto retAfterLink = vm.mintOpcode(OpcodeKind::Return);
  zigzag::expectWritten(arena.link(linkOp, dims.spin, Posward, retAfterLink));
  const auto forgedPure =
      mintHeadWith(linkOp, "src:forged_pure", /*pureFlag=*/true, "Bool");
  const auto badPure = rt.learnPlan("demo:Feed", "a2", forgedPure, okBody);
  ASSERT_FALSE(badPure.has_value());
  EXPECT_NE(badPure.error().find("impure op"), std::string::npos);

  // 3. Valid closed pure test + body passes, and learnCopies preserves the
  //    two-twin contract (only registered twins land on d.code, not installed).
  const auto goodTest = mintHeadWith(vm.mintOpcode(OpcodeKind::Return),
                                     "src:good_test", true, "Bool");
  const auto learned  = rt.learnPlan("demo:Feed", "a3", goodTest, okBody);
  ASSERT_TRUE(learned.has_value()) << learned.error();
  std::size_t codeCount = 0;
  for (const auto _ : zigzag::rankAfter(arena, agentCell, binds->dims.code)) {
    (void)_;
    ++codeCount;
  }
  EXPECT_EQ(codeCount, 2U);
}

} // namespace
