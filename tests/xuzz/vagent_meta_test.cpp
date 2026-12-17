#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vagent/checker.hpp"
#include "common/xanadu/vagent/frontend.hpp"
#include "common/xanadu/vagent/marshal.hpp"
#include "common/xanadu/vagent/meta.hpp"
#include "common/xanadu/vagent/parser.hpp"
#include "common/xanadu/vagent/pattern_vars.hpp"
#include "common/xanadu/vagent/records.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"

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
/// content" — on the module's declaration rank (+d.decl).
CellRef mintSymbol(MetaHarness &h, CellRef module, std::string_view name) {
  const auto symbol = h.arena.makeCell(name);
  zigzag::expectWritten(
      h.arena.link(module, declarationDim(h.core), Posward, symbol));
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

/// A descriptor cell with `result`/`produced` records on their dimensions.
struct Descriptor {
  CellRef cell;
  CellRef result;
  CellRef produced;
};
Descriptor mintDescriptor(MetaHarness &h, CellRef head) {
  const auto descriptor = h.arena.makeCell();
  zigzag::expectWritten(
      h.arena.link(head, h.core.dims().values, Posward, descriptor));
  Descriptor out{descriptor, h.arena.makeCell(), h.arena.makeScalarCell(false)};
  const auto record = [&](DimRef fieldDim, CellRef value) {
    const auto rec = h.arena.makeCell();
    zigzag::expectWritten(
        h.arena.link(rec, h.core.dims().values, Posward, value));
    zigzag::expectWritten(
        h.arena.link(zigzag::rankTail(h.arena, descriptor, fieldDim), fieldDim,
                     Posward, rec));
  };
  record(h.core.dims().fragmentResult, out.result);
  record(h.core.dims().fragmentProduced, out.produced);
  return out;
}

// ===========================================================================
// Checker tests
// ===========================================================================

// ---------------------------------------------------------------------------
// Pattern variables are Vlog variable cells
// ---------------------------------------------------------------------------

/// A term cell in the shape marshalTermExpr writes: Vlog's.
CellRef mintTerm(MetaHarness &h, std::string_view functor,
                 std::initializer_list<CellRef> args) {
  return h.core.vlog().makeTerm(functor, args);
}

TEST(VagentMetaTest, PatternVariableBindsByUnification) {
  MetaHarness h;
  auto vars       = PatternVars::over(h.core);
  const auto x    = vars.make("x");
  const auto y    = vars.make("y");
  const auto pat  = mintTerm(h, "price", {x, y});
  const auto fact = mintTerm(
      h, "price",
      {h.arena.makeCell("oil"), h.arena.makeScalarCell(std::int64_t{4})});
  std::map<std::string, CellValue, std::less<>> env;
  ASSERT_TRUE(h.rt().matchInto(pat, fact, env));
  EXPECT_EQ(env.at("x"), CellValue{std::string{"oil"}});
  EXPECT_EQ(env.at("y"), CellValue{std::int64_t{4}});
  // Bindings are taken under a choice point: the shared pattern is unbound
  // again, so the next fact binds afresh.
  EXPECT_TRUE(vars.vlog.isUnbound(x));
  const auto other = mintTerm(
      h, "price",
      {h.arena.makeCell("gas"), h.arena.makeScalarCell(std::int64_t{9})});
  std::map<std::string, CellValue, std::less<>> env2;
  ASSERT_TRUE(h.rt().matchInto(pat, other, env2));
  EXPECT_EQ(env2.at("x"), CellValue{std::string{"gas"}});
}

TEST(VagentMetaTest, RepeatedVariableAndSeededNameConstrain) {
  MetaHarness h;
  auto vars    = PatternVars::over(h.core);
  const auto a = vars.make("v");
  const auto b = vars.make("v");
  ASSERT_TRUE(vars.vlog.unify(a, b));
  const auto pat  = mintTerm(h, "pair", {a, b});
  const auto same = mintTerm(h, "pair",
                             {h.arena.makeScalarCell(std::int64_t{1}),
                              h.arena.makeScalarCell(std::int64_t{1})});
  const auto diff = mintTerm(h, "pair",
                             {h.arena.makeScalarCell(std::int64_t{1}),
                              h.arena.makeScalarCell(std::int64_t{2})});
  std::map<std::string, CellValue, std::less<>> env;
  EXPECT_TRUE(h.rt().matchInto(pat, same, env));
  env.clear();
  EXPECT_FALSE(h.rt().matchInto(pat, diff, env));
  env["v"] = CellValue{std::int64_t{5}};
  EXPECT_FALSE(h.rt().matchInto(pat, same, env));
}

TEST(VagentMetaTest, ConstantStartingWithQuestionMarkIsNotAVariable) {
  MetaHarness h;
  auto vars           = PatternVars::over(h.core);
  const auto constant = h.arena.makeCell("?x");
  EXPECT_FALSE(vars.isVar(constant));
  const auto pat = mintTerm(h, "p", {constant});
  const auto oil = mintTerm(h, "p", {h.arena.makeCell("oil")});
  const auto lit = mintTerm(h, "p", {h.arena.makeCell("?x")});
  std::map<std::string, CellValue, std::less<>> env;
  EXPECT_FALSE(h.rt().matchInto(pat, oil, env));
  EXPECT_TRUE(h.rt().matchInto(pat, lit, env));
  EXPECT_TRUE(env.empty());
  // And a real variable captures a fact whose text begins with `?`.
  const auto var = vars.make("q");
  const auto vp  = mintTerm(h, "p", {var});
  EXPECT_TRUE(h.rt().matchInto(vp, lit, env));
  EXPECT_EQ(env.at("q"), CellValue{std::string{"?x"}});
}

std::unique_ptr<Expr> intExpr(std::string text) {
  auto e  = std::make_unique<Expr>();
  e->kind = ExprKind::Integer;
  e->text = std::move(text);
  return e;
}

std::unique_ptr<Expr>
recordExpr(std::string functor,
           std::vector<std::pair<std::string, std::unique_ptr<Expr>>> fields) {
  auto e  = std::make_unique<Expr>();
  e->kind = ExprKind::Record;
  e->text = std::move(functor);
  for (auto &[name, value] : fields) {
    e->names.push_back(std::move(name));
    e->children.push_back(std::move(value));
  }
  return e;
}

CellRef marshalled(MetaHarness &h, const Expr &expr) {
  const auto cell = marshalTermExpr(h.arena, h.core, expr);
  EXPECT_TRUE(cell.has_value());
  return cell.value_or(zigzag::noCell);
}

// V1c: a nested compound keeps its own arguments instead of splicing them into
// the enclosing term's rank (the old shape needed a mark for that).
TEST(VagentMetaTest, NestedFactsMarshalAndMatch) {
  MetaHarness h;
  std::vector<std::pair<std::string, std::unique_ptr<Expr>>> inner1, outer1;
  inner1.emplace_back("x", intExpr("1"));
  outer1.emplace_back("loc", recordExpr("Inner", std::move(inner1)));
  outer1.emplace_back("n", intExpr("7"));
  const auto fact = marshalled(h, *recordExpr("Outer", std::move(outer1)));

  auto vlog         = h.core.vlog();
  const auto fields = vlog.argumentsOf(fact);
  ASSERT_EQ(fields.size(), 2U) << "Inner's argument must not join Outer's";
  const auto loc = vlog.fieldOf(fact, "loc");
  ASSERT_TRUE(loc.has_value());
  EXPECT_EQ(h.arena.textOf(vlog.deref(*loc)), "Inner");
  EXPECT_EQ(vlog.argumentsOf(vlog.deref(*loc)).size(), 1U);

  // A pattern with a variable inside the nested record captures through it.
  auto vars = PatternVars::over(h.core);
  PatternScope scope;
  auto innerPattern = recordExpr("Inner", {});
  auto var          = std::make_unique<Expr>();
  var->kind         = ExprKind::LogicVariable;
  var->text         = "q";
  innerPattern->names.push_back("x");
  innerPattern->children.push_back(std::move(var));
  std::vector<std::pair<std::string, std::unique_ptr<Expr>>> outer2;
  outer2.emplace_back("loc", std::move(innerPattern));
  outer2.emplace_back("n", intExpr("7"));
  const auto pattern = marshalPatternExpr(
      h.arena, h.core, *recordExpr("Outer", std::move(outer2)), vars, scope);
  ASSERT_TRUE(pattern.has_value());
  std::map<std::string, CellValue, std::less<>> env;
  EXPECT_TRUE(h.rt().matchInto(*pattern, fact, env));
  EXPECT_EQ(env.count("q"), 1U);

  // The same shape with a different nested value does not match.
  std::vector<std::pair<std::string, std::unique_ptr<Expr>>> inner3, outer3;
  inner3.emplace_back("x", intExpr("2"));
  outer3.emplace_back("loc", recordExpr("Inner", std::move(inner3)));
  outer3.emplace_back("n", intExpr("7"));
  const auto other = marshalled(h, *recordExpr("Outer", std::move(outer3)));
  EXPECT_FALSE(h.rt().believes("o", other));
  ASSERT_TRUE(h.rt().believe("o", fact, h.arena.makeCell("peer"), 1));
  EXPECT_TRUE(h.rt().believes("o", fact));
  EXPECT_FALSE(h.rt().believes("o", other));
}

// V1c: field names are part of a record's identity, so P{a:1} and P{b:1} are
// different facts; field order is not part of it (V1d).
TEST(VagentMetaTest, RecordsWithDifferentFieldNamesAreDifferentFacts) {
  MetaHarness h;
  const auto make = [&](std::string field) {
    std::vector<std::pair<std::string, std::unique_ptr<Expr>>> f;
    f.emplace_back(std::move(field), intExpr("1"));
    return marshalled(h, *recordExpr("P", std::move(f)));
  };
  const auto a    = make("a");
  const auto b    = make("b");
  const auto twin = make("a");
  ASSERT_TRUE(h.rt().believe("p", a, h.arena.makeCell("peer"), 1));
  EXPECT_TRUE(h.rt().believes("p", twin));
  EXPECT_FALSE(h.rt().believes("p", b));
  std::map<std::string, CellValue, std::less<>> env;
  EXPECT_FALSE(h.rt().matchInto(b, a, env));
}

// R3: a record key is a cell with text and no value, as unlike a variable as a
// cell gets, but it used to sit on the same d.vars rank Vlog reads as "these
// are variables", so a rank-membership test took it for one.
TEST(VagentMetaTest, RecordKeyIsNotAVariable) {
  MetaHarness h;
  auto vars = PatternVars::over(h.core);
  const auto record =
      varsRecord(h.arena, h.core, h.agentCell, "priority", true);
  ASSERT_TRUE(record.has_value());
  EXPECT_FALSE(vars.isVar(*record));
  EXPECT_FALSE(vars.vlog.isUnbound(*record));
  EXPECT_NE(recordKeyDim(h.core), h.core.dims().vars);
  EXPECT_TRUE(h.arena.linked(h.agentCell, recordKeyDim(h.core), Posward));
  EXPECT_FALSE(h.arena.linked(h.agentCell, h.core.dims().vars, Posward));
  // And a real variable still is one.
  EXPECT_TRUE(vars.isVar(vars.make("v")));
}

TEST(VagentMetaTest, TextIsNotCoercedToANumberWhenRead) {
  MetaHarness h;
  EXPECT_EQ(h.rt().factValue(h.arena.makeCell("4")),
            CellValue{std::string{"4"}});
  EXPECT_EQ(h.rt().factValue(h.arena.makeCell("true")),
            CellValue{std::string{"true"}});
  EXPECT_EQ(h.rt().factValue(h.arena.makeScalarCell(std::int64_t{4})),
            CellValue{std::int64_t{4}});
}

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
    let heads := patch_heads(root)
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

TEST(VagentMetaTest, LabelLikeModulePathsAreOrdinary) {
  // Nothing splits a `:` any more, so a module path that reads like a
  // machine-minted label cannot reroute a lookup: the prefix guard is gone
  // and machine labels are marked by structure (`d.apparatus`) instead.
  accepts("module src:demo\nagent A { def f(): Int { 0 } }\n");
  accepts("module reify:m\nagent A { def f(): Int { 0 } }\n");
  accepts("module patch:x\nagent A { def f(): Int { 0 } }\n");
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

TEST(VagentMetaTest, ColonInANameIsNeverSplit) {
  MetaHarness h;
  const auto demo = mintModule(h, "demo");
  // A second module goes on the rank behind the first; two links off the
  // root would evict one.
  const auto other = h.arena.makeCell("other");
  zigzag::expectWritten(
      h.arena.link(demo, h.core.dims().stdlib, Posward, other));
  // `demo` resolves as a module, so the old first-`:` rule would have read
  // "demo:Thing" on `other` as symbol "Thing" on `demo`.
  const auto demoThing  = mintSymbol(h, demo, "Thing");
  const auto otherThing = mintSymbol(h, other, "demo:Thing");
  EXPECT_EQ(h.rt().symbolNamed("other", "demo:Thing"), otherThing);
  EXPECT_EQ(h.rt().symbolNamed(other, "demo:Thing"), otherThing);
  EXPECT_EQ(h.rt().symbolNamed("demo", "Thing"), demoThing);
  // The two-argument form states the module; a qualified spelling in the
  // owner slot names no module at all.
  EXPECT_FALSE(h.rt().symbolNamed("other:demo", "Thing").has_value());
  // A clause whose label contains `:` is found by its whole label.
  const auto clause = mintClause(h, otherThing, "x:y:z");
  EXPECT_EQ(h.rt().planNamed("x:y:z", other), clause);
  EXPECT_FALSE(h.rt().planNamed("y:z").has_value());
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
  // plan_named matches the whole label on the clause's +d.name text;
  // a module cell narrows the walk and never rewrites the label.
  EXPECT_EQ(h.rt().planNamed("demo:Forager.f", demo), clause);
  // A bare label is the agent's own table's: with none bound, it finds
  // nothing rather than the first module's.
  EXPECT_FALSE(h.rt().planNamed("demo:Forager.f").has_value());
  // A module that holds no such clause finds nothing, rather than the
  // lookup falling back to another module's.
  const auto other = h.arena.makeCell("other");
  zigzag::expectWritten(
      h.arena.link(demo, h.core.dims().stdlib, Posward, other));
  EXPECT_FALSE(h.rt().planNamed("demo:Forager.f", other).has_value());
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

  // A d.fragment-param record, the full signature the executor binds,
  // enforces arity.
  const auto param = h.arena.makeCell();
  zigzag::expectWritten(
      h.arena.link(param, h.core.dims().name, Posward, h.arena.makeCell("n")));
  zigzag::expectWritten(h.arena.link(
      descriptor.cell, fragmentRecordDims(h.core).param, Posward, param));
  EXPECT_EQ(h.rt().runFragment(head, {}).refusal,
            MetaRunOutcome::Refusal::ArityMismatch);
  zigzag::expectWritten(h.arena.unlink(
      descriptor.cell, fragmentRecordDims(h.core).param, Posward));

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
  EXPECT_FALSE(h.rt().validate(alloc).ok);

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
  // Pad the arena so the referent's position exceeds the RunResume ceiling —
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
  // Known defect (design/vagent-metacircular-compiler.md §2): validate's
  // control-target arm resolves only the slot's first hop — the ref-box —
  // and isOpCell-reads its int64(referent) content, so every real
  // emitWrapped body (all carry a Choice) false-negatives today.
  EXPECT_FALSE(h.rt().validate(jump, {.runReachable = false}).ok);
}

TEST(VagentMetaTest, WeightValueLabelAndNextRand) {
  MetaHarness h;
  // Junction arm: +d.weight scalar.
  const auto junction = h.arena.makeCell();
  zigzag::expectWritten(h.arena.link(junction, h.binds().dims.weight, Posward,
                                     h.arena.makeScalarCell(0.75)));
  EXPECT_EQ(h.rt().weightOf(junction), 0.75);

  // Labelled arm: the agent's keyed record for the label.
  const auto named = h.arena.makeCell();
  zigzag::expectWritten(h.arena.link(named, h.core.dims().name, Posward,
                                     h.arena.makeCell("syn:key")));
  const auto record = h.arena.makeCell("syn:key");
  zigzag::expectWritten(h.arena.link(record, h.core.dims().values, Posward,
                                     h.arena.makeScalarCell(1.25)));
  zigzag::expectWritten(
      h.arena.link(zigzag::rankTail(h.arena, h.agentCell, recordKeyDim(h.core)),
                   recordKeyDim(h.core), Posward, record));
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

  // +d.refs name-record on the source head.
  const auto nameRecord = h.arena.makeCell();
  const auto nameCell   = h.arena.makeCell("a");
  zigzag::expectWritten(
      h.arena.link(nameRecord, h.binds().dims.ref, Posward, a));
  zigzag::expectWritten(
      h.arena.link(nameRecord, h.core.dims().name, Posward, nameCell));
  zigzag::expectWritten(
      h.arena.link(head, h.binds().dims.refs, Posward, nameRecord));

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
  const auto slot    = zigzag::vortex::makeSlot(h.arena, binding);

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
  const auto referent = h.arena.handleTarget(newSlot);
  ASSERT_TRUE(referent.has_value());
  EXPECT_EQ(*referent, binding);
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

} // namespace

// ---------------------------------------------------------------------------
// V1d: Vlog::unify is the one unifier
// ---------------------------------------------------------------------------

namespace v1d {

CellRef record(MetaHarness &h, std::string_view functor,
               std::vector<std::pair<std::string, CellRef>> fields) {
  std::vector<zigzag::Argument> args;
  for (const auto &[name, value] : fields)
    args.push_back(zigzag::Argument{value, std::string_view{name}});
  const auto term = h.core.vlog().makeRecord(functor, args);
  EXPECT_TRUE(term.has_value());
  return term.value_or(zigzag::noCell);
}

CellRef integer(MetaHarness &h, std::int64_t n) {
  return h.arena.makeScalarCell(n);
}

} // namespace v1d

TEST(VagentMetaTest, FieldOrderDoesNotMatter) {
  MetaHarness h;
  const auto ab = v1d::record(
      h, "P", {{"a", v1d::integer(h, 1)}, {"b", v1d::integer(h, 2)}});
  const auto ba = v1d::record(
      h, "P", {{"b", v1d::integer(h, 2)}, {"a", v1d::integer(h, 1)}});
  const auto other = v1d::record(
      h, "P", {{"b", v1d::integer(h, 1)}, {"a", v1d::integer(h, 2)}});
  EXPECT_TRUE(h.rt().termMatches(ab, ba));
  EXPECT_FALSE(h.rt().termMatches(ab, other)) << "same names, other values";
  ASSERT_TRUE(h.rt().believe("p", ab, h.arena.makeCell("peer"), 1));
  EXPECT_TRUE(h.rt().believes("p", ba));
  EXPECT_EQ(h.rt().forget("p", ba), 1u);
}

TEST(VagentMetaTest, AnOpenPatternMatchesASupersetOfFields) {
  MetaHarness h;
  auto vars          = PatternVars::over(h.core);
  const auto q       = vars.make("q");
  const auto pattern = v1d::record(h, "P", {{"b", q}});
  h.core.vlog().markOpen(pattern);
  const auto fact     = v1d::record(h, "P",
                                    {{"a", v1d::integer(h, 1)},
                                     {"b", v1d::integer(h, 7)},
                                     {"c", v1d::integer(h, 3)}});
  const auto captured = h.rt().match(pattern, fact);
  ASSERT_TRUE(captured.has_value());
  ASSERT_EQ(captured->size(), 1u);
  EXPECT_EQ(captured->front().first, "q");
  EXPECT_EQ(captured->front().second, CellValue{std::int64_t{7}});
  // The same pattern, closed, is a different question.
  const auto closed = v1d::record(h, "P", {{"b", vars.make("r")}});
  EXPECT_FALSE(h.rt().termMatches(closed, fact));
}

TEST(VagentMetaTest, AnOpenPatternNamingAMissingFieldFails) {
  MetaHarness h;
  // P{a:1} must not match P{b:1}, open or closed: a missing field is a failed
  // match, and nothing is captured for it.
  const auto wantsA = v1d::record(h, "P", {{"a", v1d::integer(h, 1)}});
  const auto hasB   = v1d::record(h, "P", {{"b", v1d::integer(h, 1)}});
  EXPECT_FALSE(h.rt().termMatches(wantsA, hasB));
  h.core.vlog().markOpen(wantsA);
  EXPECT_FALSE(h.rt().termMatches(wantsA, hasB));
  auto vars        = PatternVars::over(h.core);
  const auto asksA = v1d::record(h, "P", {{"a", vars.make("x")}});
  h.core.vlog().markOpen(asksA);
  EXPECT_FALSE(h.rt().match(asksA, hasB).has_value());
}

TEST(VagentMetaTest, ANestedFactMatchesAndCapturesASubterm) {
  MetaHarness h;
  auto vars       = PatternVars::over(h.core);
  const auto fact = v1d::record(
      h, "Outer",
      {{"loc", v1d::record(h, "Inner", {{"x", v1d::integer(h, 1)}})},
       {"n", v1d::integer(h, 7)}});
  const auto whole = vars.make("whole");
  const auto pattern =
      v1d::record(h, "Outer", {{"loc", whole}, {"n", v1d::integer(h, 7)}});
  const auto captured = h.rt().match(pattern, fact);
  ASSERT_TRUE(captured.has_value());
  ASSERT_EQ(captured->size(), 1u);
  const auto *ref =
      std::get_if<zigzag::vortex::CellReference>(&captured->front().second);
  ASSERT_NE(ref, nullptr) << "a subterm is captured as the term, not its text";
  EXPECT_EQ(h.arena.textOf(ref->cell), "Inner");
  EXPECT_FALSE(
      std::holds_alternative<zigzag::vortex::Absent>(captured->front().second));
}

TEST(VagentMetaTest, AFailedMatchLeavesNothingBound) {
  MetaHarness h;
  auto vars      = PatternVars::over(h.core);
  const auto x   = vars.make("x");
  const auto y   = vars.make("y");
  const auto pat = mintTerm(h, "pair", {x, y});
  // x binds to 1 before the second argument mismatches.
  const auto fact =
      mintTerm(h, "pair", {v1d::integer(h, 1), v1d::integer(h, 2)});
  const auto wrong = mintTerm(h, "pair", {v1d::integer(h, 1)});
  EXPECT_FALSE(h.rt().match(pat, wrong).has_value());
  EXPECT_TRUE(vars.vlog.isUnbound(x));
  EXPECT_TRUE(vars.vlog.isUnbound(y));
  EXPECT_EQ(h.arena.outstandingMarks(), 0u);
  // And a success is released too: the pattern is reusable.
  EXPECT_TRUE(h.rt().match(pat, fact).has_value());
  EXPECT_TRUE(vars.vlog.isUnbound(x));
  EXPECT_EQ(h.arena.outstandingMarks(), 0u);
}

// The order variablesOf reports is the order the retired varOrder walk gave,
// because the handler's params are laid out in it: first appearance, depth
// first, a repeated name once, a wildcard not at all.
TEST(VagentMetaTest, CapturesComeInFirstAppearanceOrder) {
  MetaHarness h;
  auto vars     = PatternVars::over(h.core);
  const auto b1 = vars.make("b");
  const auto b2 = vars.make("b");
  ASSERT_TRUE(vars.vlog.unify(b1, b2));
  const auto a     = vars.make("a");
  const auto c     = vars.make("c");
  const auto inner = mintTerm(h, "Q", {a, b2});
  const auto pat   = mintTerm(h, "P", {b1, inner, vars.make(""), c});
  const auto one   = v1d::integer(h, 1);
  const auto fact =
      mintTerm(h, "P",
               {one, mintTerm(h, "Q", {v1d::integer(h, 2), v1d::integer(h, 1)}),
                v1d::integer(h, 9), v1d::integer(h, 3)});
  std::vector<std::string> order;
  for (const auto var : vars.vlog.variablesOf(pat))
    if (const auto name = vars.nameOf(var)) order.push_back(*name);
  EXPECT_EQ(order, (std::vector<std::string>{"b", "a", "c"}));
  const auto captured = h.rt().match(pat, fact);
  ASSERT_TRUE(captured.has_value());
  ASSERT_EQ(captured->size(), 3u);
  EXPECT_EQ((*captured)[0].first, "b");
  EXPECT_EQ((*captured)[1].first, "a");
  EXPECT_EQ((*captured)[2].first, "c");
  EXPECT_EQ((*captured)[1].second, CellValue{std::int64_t{2}});
}

TEST(VagentMetaTest, ATypedNumberIsNotItsDecimalText) {
  MetaHarness h;
  const auto typed = mintTerm(h, "p", {v1d::integer(h, 4)});
  const auto text  = mintTerm(h, "p", {h.arena.makeCell("4")});
  EXPECT_FALSE(h.rt().termMatches(typed, text));
}

// ---------------------------------------------------------------------------
// V1e: retraction and revision keep the old belief (O2)
// ---------------------------------------------------------------------------

namespace v1e {

CellRef reading(MetaHarness &h, std::int64_t value) {
  return mintTerm(h, "reading", {v1d::integer(h, value)});
}

} // namespace v1e

TEST(VagentMetaTest, ARetractedBeliefIsInvisibleToScansButOnHistory) {
  MetaHarness h;
  const auto peer   = h.arena.makeCell("peer");
  const auto term   = v1e::reading(h, 5);
  const auto clause = h.rt().believe("reading", term, peer, 3);
  ASSERT_TRUE(clause.has_value());
  EXPECT_EQ(h.rt().forget("reading", v1e::reading(h, 5), 4), 1u);

  EXPECT_FALSE(h.rt().believes("reading", term));
  EXPECT_TRUE(h.rt().beliefsOf("reading").empty());
  const auto history = h.rt().beliefHistoryOf("reading");
  ASSERT_EQ(history.size(), 1u);
  EXPECT_EQ(history.front(), *clause);
  // The retired clause is whole: its term and the turn it left on.
  EXPECT_EQ(h.arena.linked(*clause, h.core.dims().grab, Posward),
            std::optional{term});
  EXPECT_EQ(h.rt().retractedAt(*clause), std::optional<std::int64_t>{4});
  EXPECT_FALSE(h.rt().supersededBy(*clause).has_value());

  // A caller with no turn writes none; nothing is invented.
  const auto second = h.rt().believe("reading", term, peer, 5);
  ASSERT_TRUE(second.has_value());
  EXPECT_EQ(h.rt().forget("reading", term), 1u);
  EXPECT_FALSE(h.rt().retractedAt(*second).has_value());
  EXPECT_EQ(h.rt().beliefHistoryOf("reading").size(), 2u);
  EXPECT_EQ(h.rt().beliefHistoryOf("reading").front(), *second)
      << "most recently retired first";
}

TEST(VagentMetaTest, ReviseLinksItsPredecessor) {
  MetaHarness h;
  const auto peer = h.arena.makeCell("peer");
  const auto c1   = h.rt().believe("reading", v1e::reading(h, 1), peer, 1);
  ASSERT_TRUE(c1.has_value());
  const auto c2 =
      h.rt().revise("reading", v1e::reading(h, 1), v1e::reading(h, 2), peer, 2);
  ASSERT_TRUE(c2.has_value());
  const auto c3 =
      h.rt().revise("reading", v1e::reading(h, 2), v1e::reading(h, 3), peer, 3);
  ASSERT_TRUE(c3.has_value());

  EXPECT_EQ(h.rt().beliefsOf("reading"), (std::vector<CellRef>{*c3}));
  EXPECT_EQ(h.rt().beliefHistoryOf("reading"),
            (std::vector<CellRef>{*c2, *c1}));
  EXPECT_EQ(h.rt().supersededBy(*c3), std::optional{*c2});
  EXPECT_EQ(h.rt().supersededBy(*c2), std::optional{*c1});
  EXPECT_FALSE(h.rt().supersededBy(*c1).has_value());
  EXPECT_EQ(h.rt().retractedAt(*c1), std::optional<std::int64_t>{2});
  EXPECT_EQ(h.rt().retractedAt(*c2), std::optional<std::int64_t>{3});
  EXPECT_FALSE(h.rt().retractedAt(*c3).has_value()) << "still live";

  // A revise of nothing is a plain believe: there is no predecessor to name.
  const auto fresh =
      h.rt().revise("other", v1e::reading(h, 9), v1e::reading(h, 8), peer, 4);
  ASSERT_TRUE(fresh.has_value());
  EXPECT_FALSE(h.rt().supersededBy(*fresh).has_value());
}

TEST(VagentMetaTest, ReviseBankRetiresEverythingAndNamesTheLastRetired) {
  MetaHarness h;
  const auto peer = h.arena.makeCell("peer");
  const auto a    = h.rt().believe("reading", v1e::reading(h, 1), peer, 1);
  const auto b    = h.rt().believe("reading", v1e::reading(h, 2), peer, 1);
  ASSERT_TRUE(a.has_value() && b.has_value());
  const auto c = h.rt().reviseBank("reading", v1e::reading(h, 3), peer, 2);
  ASSERT_TRUE(c.has_value());
  EXPECT_EQ(h.rt().beliefsOf("reading"), (std::vector<CellRef>{*c}));
  EXPECT_EQ(h.rt().beliefHistoryOf("reading"), (std::vector<CellRef>{*b, *a}));
  EXPECT_EQ(h.rt().supersededBy(*c), std::optional{*b});
}

// The worst case the owner named: a sensor revised every turn. The live bank
// stays one clause, the history is a chain the scans never touch, and what a
// revise mints does not depend on how many came before it.
TEST(VagentMetaTest, ARevisedEveryTurnBeliefKeepsTheLiveBankAtOneClause) {
  MetaHarness h;
  const auto peer        = h.arena.makeCell("peer");
  constexpr int kRevises = 1000;
  ASSERT_TRUE(
      h.rt().believe("reading", v1e::reading(h, 0), peer, 0).has_value());
  std::size_t earlyCells = 0, lateCells = 0;
  for (int i = 1; i <= kRevises; ++i) {
    // The terms are minted outside the measure: what a revise itself costs is
    // the question, not what the caller's literal costs.
    const auto oldTerm = v1e::reading(h, i - 1);
    const auto newTerm = v1e::reading(h, i);
    const auto before  = h.arena.cellCount();
    ASSERT_TRUE(
        h.rt().revise("reading", oldTerm, newTerm, peer, i).has_value());
    const auto cells = h.arena.cellCount() - before;
    if (i == 10) earlyCells = cells;
    if (i == kRevises) lateCells = cells;
    EXPECT_EQ(h.rt().beliefsOf("reading").size(), 1u);
  }
  EXPECT_EQ(earlyCells, lateCells)
      << "the Nth revise mints what the 10th did: no cost grows with history";
  std::fprintf(stderr, "V1e: cells minted per revise: %zu\n", lateCells);
  EXPECT_EQ(h.rt().beliefHistoryOf("reading").size(),
            static_cast<std::size_t>(kRevises));
  EXPECT_TRUE(h.rt().believes("reading", v1e::reading(h, kRevises)));
  EXPECT_FALSE(h.rt().believes("reading", v1e::reading(h, 1)))
      << "a retired reading is never believed again";
  EXPECT_EQ(h.arena.outstandingMarks(), 0u);
}

// V1d's open item: a compound capture seeded into an environment by an
// adopted argument is a different cell from the fact's, and equal to it.
TEST(VagentMetaTest, ASeededCompoundCaptureComparesByStructure) {
  MetaHarness h;
  auto vars        = PatternVars::over(h.core);
  const auto inner = [&](std::int64_t n) {
    return mintTerm(h, "Inner", {v1d::integer(h, n)});
  };
  const auto fact    = mintTerm(h, "Outer", {inner(1)});
  const auto pattern = mintTerm(h, "Outer", {vars.make("w")});

  MetaRuntime::CaptureEnv same;
  same.emplace("w", CellValue{zigzag::vortex::CellReference{inner(1)}});
  EXPECT_TRUE(h.rt().matchInto(pattern, fact, same))
      << "the same term in another cell is the same term";
  MetaRuntime::CaptureEnv other;
  other.emplace("w", CellValue{zigzag::vortex::CellReference{inner(2)}});
  EXPECT_FALSE(h.rt().matchInto(pattern, fact, other));
  EXPECT_EQ(h.arena.outstandingMarks(), 0u);
}
