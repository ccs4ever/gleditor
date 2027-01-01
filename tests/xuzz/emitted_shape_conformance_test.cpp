/**
 * @file emitted_shape_conformance_test.cpp
 * @brief Every front end emits operand shapes the opcode table accepts.
 *
 * OA-T is the emission-side half of the operand-form contract: compile
 * representative VQL, VPL, VAgent, Vicon, Vprolog and VLACE programs, collect
 * each emitted opcode's actual input/output count, and check it against
 * vortex/opcode_table.hpp. acceptsOperands() is the VM's accepted-form
 * predicate; VAgent additionally has its own canonical arity
 * (vagentAcceptsOperands()), because an agent program is not allowed to use
 * the looser forms the VM accepts from other front ends.
 *
 * This test owns no opcode table and no per-front-end copy of one: it only
 * asks the canonical descriptor about shapes the production compilers emit.
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "common/xanadu/multi_store.hpp"
#include "common/xanadu/vagent/compiler.hpp"
#include "common/xanadu/vagent/fragment.hpp"
#include "common/xanadu/vagent/frontend.hpp"
#include "common/xanadu/vagent/meta.hpp"
#include "common/xanadu/vagent/opcode_policy.hpp"
#include "common/xanadu/vagent/parser.hpp"
#include "common/xanadu/vicon/compiler.hpp"
#include "common/xanadu/vlace/compiler.hpp"
#include "common/xanadu/vlace/parser.hpp"
#include "common/xanadu/vortex/program_export.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vpl/compiler.hpp"
#include "common/xanadu/vprolog/compiler.hpp"
#include "common/xanadu/vprolog/parser.hpp"
#include "common/xanadu/vql/compiler.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace {

using zigzag::CellRef;
using zigzag::vortex::OpcodeKind;
using Shape      = std::pair<std::size_t, std::size_t>;
using ShapeMap   = std::map<OpcodeKind, std::set<Shape>>;
using CellRefSet = std::set<CellRef>;

std::string
formatDiagnostics(const std::vector<xanadu::vagent::Diagnostic> &diagnostics) {
  std::string out;
  for (const auto &diagnostic : diagnostics) {
    if (!out.empty()) out += '\n';
    out += xanadu::vagent::formatDiagnostic(diagnostic);
  }
  return out;
}

std::vector<CellRef> opcodeCells(zigzag::ArenaManifold &arena,
                                 zigzag::vortex::VortexVM &vm) {
  std::vector<CellRef> out;
  for (std::uint32_t dense = 0; dense < arena.cellCount(); ++dense) {
    const auto cell = zigzag::ArenaManifold::refOf(dense);
    if (vm.hasOpcodeKind(cell)) out.push_back(cell);
  }
  return out;
}

template <typename KindOf>
ShapeMap shapesOf(zigzag::vortex::VortexCore &core,
                  const std::vector<CellRef> &ops, KindOf kindOf) {
  ShapeMap shapes;
  for (const auto op : ops) {
    const auto kind = kindOf(op);
    EXPECT_TRUE(kind.has_value()) << "emitted opcode cell has no opcode kind";
    if (!kind) continue;
    shapes[*kind].insert({core.inputsOf(op).size(), core.outputsOf(op).size()});
  }
  return shapes;
}

template <typename KindOf>
ShapeMap freshShapes(zigzag::vortex::VortexCore &core,
                     zigzag::ArenaManifold &arena, zigzag::vortex::VortexVM &vm,
                     const CellRefSet &before, KindOf kindOf) {
  std::vector<CellRef> fresh;
  for (const auto op : opcodeCells(arena, vm))
    if (!before.contains(op)) fresh.push_back(op);
  return shapesOf(core, fresh, kindOf);
}

void expectAcceptedShapes(std::string_view frontEnd, const ShapeMap &shapes,
                          bool vagentCanonical) {
  ASSERT_FALSE(shapes.empty()) << frontEnd << " emitted no opcodes";
  for (const auto &[kind, forms] : shapes) {
    const auto &info = zigzag::vortex::opcodeInfo(kind);
    for (const auto &[inputs, outputs] : forms) {
      EXPECT_TRUE(zigzag::vortex::acceptsOperands(kind, inputs, outputs))
          << frontEnd << " emitted " << info.identifier << " with " << inputs
          << " input(s) and " << outputs << " output(s)";
      if (!vagentCanonical) continue;
      EXPECT_TRUE(xanadu::vagent::vagentAcceptsOperands(kind, inputs, outputs))
          << frontEnd << " emitted " << info.identifier << " with " << inputs
          << " input(s) and " << outputs
          << " output(s), outside VAgent canonical arity";
    }
  }
}

/// Every Cut among `ops` names a depth the program read (module ABI §7.5):
/// no front end emits a literal or unproduced barrier. Returns the Cut count
/// so a case that must reach the logic path can say so.
std::size_t expectCutBarriersVerify(std::string_view frontEnd,
                                    zigzag::vortex::VortexCore &core,
                                    zigzag::vortex::VortexVM &vm,
                                    const std::vector<CellRef> &ops) {
  const auto refusal = zigzag::vortex::cutBarrierRefusal(core, vm, ops);
  EXPECT_EQ(refusal, std::nullopt) << frontEnd << ": " << refusal.value_or("");
  return static_cast<std::size_t>(
      std::ranges::count_if(ops, [&](const CellRef op) {
        return vm.getOpcodeKind(op) == OpcodeKind::Cut;
      }));
}

std::vector<CellRef> freshOps(zigzag::ArenaManifold &arena,
                              zigzag::vortex::VortexVM &vm,
                              const CellRefSet &before) {
  std::vector<CellRef> fresh;
  for (const auto op : opcodeCells(arena, vm))
    if (!before.contains(op)) fresh.push_back(op);
  return fresh;
}

void expectTerminal(std::string_view frontEnd, zigzag::vortex::VortexCore &core,
                    zigzag::vortex::VortexVM &vm,
                    const std::optional<CellRef> &terminal,
                    OpcodeKind expectedKind) {
  ASSERT_TRUE(terminal.has_value()) << frontEnd << " has no terminal opcode";
  const auto kind = vm.getOpcodeKind(*terminal);
  ASSERT_TRUE(kind.has_value()) << frontEnd << " terminal has no opcode kind";
  EXPECT_EQ(*kind, expectedKind) << frontEnd << " terminal kind";
  if (*kind == OpcodeKind::Halt) {
    EXPECT_TRUE(core.inputsOf(*terminal).empty())
        << frontEnd << " Halt must not carry result operands";
    EXPECT_TRUE(core.outputsOf(*terminal).empty())
        << frontEnd << " Halt must not carry result slots";
  }
}

TEST(EmittedShapeConformanceTest, VqlExecutableAndModule) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  xanadu::MultiStoreCoordinator coordinator{core};
  zigzag::vortex::VortexVM vm{core};
  const std::vector<std::string> sources = {
      "def pure add($a: Int, $b: Int): Int := $a + $b; add(1, 2)",
      "for $person in ##/d.people where $person/d.age >= 18 return "
      "$person/d.name",
      "return ##/d.people, ##/d.tags",
      "def pure show($value: Int): String := string($value); show(7)",
      // A destructuring contract: its scopes cut to ChoiceDepth and to the
      // depth offsets VQL adds to it.
      "def reveal($items: Stream<Cell { .: $title: String }>): String := "
      "$title; let $title := \"outer\"; let $p := %\"paper\"; "
      "$p/d.items%\"first\"; "
      "reveal($p/d.items)",
      // A def that writes keeps its parameter guard (a read-only def omits it,
      // TAILGEN-a), so this case reaches the guard's cut barrier.
      "def pure replace($owner: Cell { +d.keep: Int }): Cell := { "
      "$owner{*, +d.keep: 1}; return $owner; }; replace(##)",
  };
  std::size_t cuts = 0;
  for (const auto &source : sources) {
    SCOPED_TRACE(source);
    xanadu::vql::VQLCompiler compiler(coordinator, vm);
    xanadu::vql::CompilationOptions options;
    const auto compiled = compiler.compile(source, options);
    ASSERT_TRUE(compiled.success) << compiled.errorMessage;
    expectAcceptedShapes(
        "VQL executable",
        shapesOf(core, compiled.generatedOpcodes,
                 [&](CellRef op) { return vm.getOpcodeKind(op); }),
        false);
    expectTerminal("VQL executable", core, vm, compiled.terminalOpcode,
                   OpcodeKind::Halt);
    cuts += expectCutBarriersVerify("VQL executable", core, vm,
                                    opcodeCells(arena, vm));
  }
  EXPECT_GT(cuts, 0U) << "no VQL case reached a contract Cut";

  xanadu::vql::VQLCompiler compiler(coordinator, vm);
  xanadu::vql::CompilationOptions options;
  options.module = xanadu::vql::CompilationOptions::ModuleBuild{
      .path = "lib:add", .version = "1", .definitions = {"add"}, .entry = true};
  const auto compiled =
      compiler.compile("def pure add($a: Int, $b: Int): Int := $a + $b; "
                       "add(1, 2)",
                       options);
  ASSERT_TRUE(compiled.success) << compiled.errorMessage;
  expectAcceptedShapes(
      "VQL module",
      shapesOf(core, compiled.generatedOpcodes,
               [&](CellRef op) { return vm.getOpcodeKind(op); }),
      false);
  expectTerminal("VQL module", core, vm, compiled.terminalOpcode,
                 OpcodeKind::Halt);
}

TEST(EmittedShapeConformanceTest, VplExecutableAndModule) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  const std::vector<std::string> sources = {
      "3 + 4",   "- 42", "1 2 3 + 4 5 6", "+/ 1 2 3 4 5", "A ← 1 2 3; B ← A; B",
      "1; 2; 3", "- ⍳0", "| ⍳0",          "~ ⍳0",
  };
  for (const auto &source : sources) {
    SCOPED_TRACE(source);
    xanadu::vpl::VPLCompiler compiler(core, vm);
    const auto compiled = compiler.compile(source, {});
    ASSERT_TRUE(compiled.success) << compiled.errorMessage;
    expectAcceptedShapes(
        "VPL executable",
        shapesOf(core, compiled.generatedOpcodes,
                 [&](CellRef op) { return vm.getOpcodeKind(op); }),
        false);
    expectTerminal("VPL executable", core, vm, compiled.terminalOpcode,
                   OpcodeKind::Halt);
  }

  xanadu::vpl::VPLCompiler compiler(core, vm);
  xanadu::vpl::CompilationOptions options;
  options.module = xanadu::vpl::CompilationOptions::ModuleBuild{
      .path = "vpl:add", .version = "1", .view = "main"};
  const auto compiled = compiler.compile("3 + 4", options);
  ASSERT_TRUE(compiled.success) << compiled.errorMessage;
  expectAcceptedShapes(
      "VPL module",
      shapesOf(core, compiled.generatedOpcodes,
               [&](CellRef op) { return vm.getOpcodeKind(op); }),
      false);
  expectTerminal("VPL module", core, vm, compiled.terminalOpcode,
                 OpcodeKind::Halt);
}

TEST(EmittedShapeConformanceTest, VagentScalar) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  xanadu::vagent::Compiler compiler{core, vm};
  const auto before = opcodeCells(arena, vm);
  const CellRefSet beforeSet(before.begin(), before.end());
  const std::vector<std::string> sources = {
      "1 + 2 * 3 - 4 / 2", "2 < 9",
      "1 | 2 | 3",         "if 1 | 2 then (3 | 4) else 5",
      "{ 1 | 2; 3 | 4 }",  "{ let local := 8; local + 1 }",
  };
  for (const auto &source : sources) {
    SCOPED_TRACE(source);
    auto expression = xanadu::vagent::Parser(source).parseExpression();
    ASSERT_TRUE(expression.has_value()) << "VAgent parse failed";
    auto statement = compiler.compileStatement(**expression);
    ASSERT_TRUE(statement.has_value())
        << (statement ? std::string{}
                      : xanadu::vagent::formatDiagnostic(statement.error()));
  }
  expectAcceptedShapes(
      "VAgent scalar",
      freshShapes(core, arena, vm, beforeSet,
                  [&](CellRef op) { return vm.getOpcodeKind(op); }),
      true);
}

TEST(EmittedShapeConformanceTest, VagentFragments) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  xanadu::vagent::Compiler compiler{core, vm};
  auto artifacts = xanadu::vagent::compileArtifacts(R"(
module demo
import std:meta
agent MetaUser {
  def probe(): Int { run(code"w: Int, v: Int | w - v", [10, 3]) }
}
)");
  ASSERT_TRUE(artifacts.has_value())
      << (artifacts ? std::string{} : formatDiagnostics(artifacts.error()));
  const xanadu::vagent::Expr *body = nullptr;
  for (const auto &decl : artifacts->program.declarations)
    for (const auto &member : decl.members)
      if (member.body) body = member.body.get();
  ASSERT_NE(body, nullptr);
  const xanadu::vagent::CompilerBindings bindings;
  xanadu::vagent::FragmentContext context{
      .fragments = &artifacts->expansion.fragments,
      .meta      = &artifacts->expansion.fragmentMeta,
      .captures  = &artifacts->expansion.captures,
      .info      = &artifacts->fragmentInfo,
      .bindings  = &bindings,
      .module    = artifacts->program.module,
      .emitted   = {}};
  const auto before = opcodeCells(arena, vm);
  const CellRefSet beforeSet(before.begin(), before.end());
  auto statement = compiler.compileStatement(
      *body, bindings, xanadu::vagent::ResultUse::Value, &context);
  ASSERT_TRUE(statement.has_value())
      << (statement ? std::string{}
                    : xanadu::vagent::formatDiagnostic(statement.error()));
  expectAcceptedShapes(
      "VAgent fragment",
      freshShapes(core, arena, vm, beforeSet,
                  [&](CellRef op) { return vm.getOpcodeKind(op); }),
      true);
}

TEST(EmittedShapeConformanceTest, Vicon) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  xanadu::vicon::Compiler compiler{core, vm};
  const auto before = opcodeCells(arena, compiler.vm());
  const CellRefSet beforeSet(before.begin(), before.end());
  const std::vector<std::string> sources = {
      "1 to 3",
      "10 | 20 | 30",
      "if 1 to 2 then 7 else 9",
      "(1 to 10) \\ 3",
      "every (1 to 2) do write((1 to 10) \\ 2)",
      "until 2 > 1 do write(4)",
  };
  for (const auto &source : sources) {
    SCOPED_TRACE(source);
    auto program = compiler.compileExpression(source);
    ASSERT_TRUE(program.has_value())
        << (program ? std::string{} : program.error().detail);
  }
  expectAcceptedShapes(
      "Vicon",
      freshShapes(core, arena, compiler.vm(), beforeSet,
                  [&](CellRef op) { return compiler.vm().getOpcodeKind(op); }),
      false);
  EXPECT_GT(expectCutBarriersVerify("Vicon", core, compiler.vm(),
                                    freshOps(arena, compiler.vm(), beforeSet)),
            0U)
      << "until emitted no Cut";
}

TEST(EmittedShapeConformanceTest, Vprolog) {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  zigzag::vortex::VortexVM vm{core};
  xanadu::vprolog::Compiler compiler{core, vm};
  zigzag::vortex::VortexStdLib stdlib{core, vm};
  const auto before = opcodeCells(arena, vm);
  const CellRefSet beforeSet(before.begin(), before.end());
  const std::string programSource = R"(
    parent(pam, bob).
    parent(bob, ann).
    ancestor(X, Y) :- parent(X, Y).
    ancestor(X, Y) :- parent(X, Z), ancestor(Z, Y).
    first(X) :- parent(X, _), !.
    root(X) :- parent(X, _), \+ parent(_, X).
  )";
  xanadu::vprolog::Parser parser(programSource);
  compiler.compileProgram(parser.parseProgram());
  ShapeMap captured;
  std::size_t cuts      = 0;
  bool offsetBarrier    = false;
  const auto readsDepth = [&](const std::vector<CellRef> &ops, CellRef op) {
    return std::ranges::any_of(core.inputsOf(op), [&](CellRef input) {
      return std::ranges::any_of(ops, [&](CellRef writer) {
        return vm.getOpcodeKind(writer) == OpcodeKind::ChoiceDepth &&
               std::ranges::contains(core.outputsOf(writer), input);
      });
    });
  };
  // The cut and negation barriers are ChoiceDepth reads and, inside a
  // negation, the read plus one (logic_compile_core's afterChoice). A query's
  // instructions live only while it runs, so each is checked from inside.
  for (const auto *goal :
       {"ancestor(pam, Descendant)", "first(F)", "root(R)"}) {
    SCOPED_TRACE(goal);
    auto query                = compiler.compileQuery(goal);
    std::size_t solutionCount = 0;
    stdlib.solve(
        query.goals,
        [&](const zigzag::vortex::LogicSolution &) {
          ++solutionCount;
          const auto emitted = freshOps(arena, vm, beforeSet);
          for (const auto op : emitted) {
            const auto kind = vm.getOpcodeKind(op);
            if (!kind) continue;
            captured[*kind].insert(
                {core.inputsOf(op).size(), core.outputsOf(op).size()});
            offsetBarrier |=
                *kind == OpcodeKind::Add && readsDepth(emitted, op);
          }
          cuts += expectCutBarriersVerify("Vprolog", core, vm, emitted);
          return true;
        },
        compiler.customPredicates(), 10);
    EXPECT_GT(solutionCount, 0U);
  }
  expectAcceptedShapes("Vprolog", captured, false);
  EXPECT_GT(cuts, 0U) << "no Vprolog case emitted a Cut";
  EXPECT_TRUE(offsetBarrier) << "the negation emitted no depth offset";
}

TEST(EmittedShapeConformanceTest, Vlace) {
  const std::vector<std::string> sources = {
      "1 + 2 * 3",
      "let x = 10 in x + 5",
      "if 3 < 5 then 100 else 200",
      "let sq = fn x => x * x in sq 7",
      "fact n = if n == 0 then 1 else n * fact (n - 1) ; fact 5",
      "[1, 2, 3]",
      "case [7, 8] of [] => 0 ; (h : t) => h",
      "\"foo\" ++ \"bar\"",
  };
  for (const auto &source : sources) {
    SCOPED_TRACE(source);
    zigzag::ArenaManifold arena;
    zigzag::vortex::VortexCore core{arena};
    zigzag::vortex::VortexVM vm{core};
    xanadu::vlace::Compiler compiler{core, vm};
    const auto before = opcodeCells(arena, vm);
    const CellRefSet beforeSet(before.begin(), before.end());
    xanadu::vlace::Parser parser(source);
    auto program = parser.parseProgram();
    ASSERT_TRUE(program.has_value())
        << (program ? std::string{} : program.error().detail);
    auto value = compiler.evaluateProgram(*program);
    ASSERT_TRUE(value.has_value())
        << (value ? std::string{} : value.error().detail);
    expectAcceptedShapes(
        "VLACE",
        freshShapes(core, arena, vm, beforeSet,
                    [&](CellRef op) { return vm.getOpcodeKind(op); }),
        false);
  }
}

} // namespace