// Agents that hear events, have goals and beliefs and act, compiled by the
// compiler written in VAgent. Each program goes through both compilers, its
// agent takes the same turns, and what it keeps, believes and sends after each
// must be the same.
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <expected>
#include <format>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "common/xanadu/store.hpp"
#include "common/xanadu/vagent/decls.hpp"
#include "common/xanadu/vagent/executor.hpp"
#include "common/xanadu/vagent/frontend.hpp"
#include "common/xanadu/vagent/inlang_program.hpp"
#include "common/xanadu/vagent/meta.hpp"
#include "common/xanadu/vagent/module.hpp"
#include "common/xanadu/vagent/records.hpp"
#include "common/xanadu/vagent/staged_driver.hpp"
#include "common/xanadu/vagent/step_marks.hpp"
#include "common/xanadu/vortex/worker_context.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace {

using namespace xanadu::vagent;
using zigzag::CellRef;
using zigzag::Posward;
using zigzag::vortex::OpcodeKind;
using zigzag::vortex::WorkerContext;

using Lowered = std::expected<LoweredImage, std::vector<std::string>>;

/// An agent and what it does, told in text that no cell number is in.
class Told {
public:
  Told(WorkerContext &context, const LoweredImage &lowered)
      : ctx(context), image(lowered) {}

  /// The table: each symbol with its bases, records and clauses, and the steps
  /// of each body that acts. A piece of code is not among them, for the
  /// compilers cut bodies at other places.
  std::string shape() {
    auto &arena       = ctx.arena;
    auto &core        = ctx.core;
    const auto &dims  = core.dims();
    const auto marks  = StepMarks::resolve(core);
    const auto holder = core.findOrMintDimension("d.holder");
    std::string out;
    const auto steps = [&](const CellRef root) {
      for (const auto step : zigzag::rankAfter(arena, root, dims.step)) {
        const auto verb = marks.verbOf(arena, step);
        if (!verb) continue;
        out += std::format("    {}", hostVerbName(*verb));
        for (const auto record :
             zigzag::rankAfter(arena, step, recordKeyDim(core)))
          out += std::format(" {}", arena.textOf(record));
        out += "\n";
      }
    };
    const auto owner = [&](const CellRef cell) {
      const auto named = arena.linked(cell, holder, Posward);
      return named ? show(*named) : "nobody";
    };
    for (const auto symbol :
         zigzag::rankAfter(arena, image.declarations, declarationDim(core))) {
      out += std::format("{} of {}", arena.textOf(symbol), owner(symbol));
      for (const auto base : zigzag::rankAfter(
               arena, symbol, core.findOrMintDimension("d.extends")))
        out += std::format(" < {}", arena.textOf(base));
      for (const auto *const key : {"keys", "goalKind"})
        if (const auto value = valueOf(symbol, key))
          out += std::format(" {} {}", key, show(*value));
      for (const auto *const key : {"succeedTest", "dropTest", "holdsTest"})
        if (valueOf(symbol, key)) out += std::format(" {}", key);
      if (const auto facts = valueOf(symbol, "holdsBelief"))
        for (const auto fact : zigzag::rankAfter(arena, *facts, dims.step))
          out += std::format(" holds {}", show(fact));
      out += "\n";
      if (const auto root = arena.linked(symbol, dims.values, Posward))
        steps(*root);
      clauses(symbol, owner, steps, out);
    }
    for (const auto agent : image.agents)
      if (const auto table = valueOf(agent, "beliefHandlers"))
        for (const auto key : zigzag::rankAfter(arena, *table, dims.step)) {
          out += std::format("{}\n", arena.textOf(key));
          clauses(key, owner, steps, out);
        }
    for (const auto &[name, why] : image.needAgent)
      out += std::format("{}: {}\n", name, why);
    for (const auto &[name, cell] : image.shared)
      out += std::format("shared {}\n", name);
    return out;
  }

  /// The first turn, one for `Go`, one for each event that it sends, and
  /// enough after them for what it waits for to come or not.
  std::string turns() {
    auto &arena       = ctx.arena;
    auto &core        = ctx.core;
    const auto outbox = core.findOrMintDimension("d.outbox");
    VagentExecutor exec;
    std::deque<std::optional<CellRef>> coming{std::nullopt,
                                              arena.makeCell("Go")};
    std::set<CellRef> sent;
    std::string out = variables();
    for (int i = 0; i < 12; ++i) {
      const auto event = coming.empty() ? std::nullopt : coming.front();
      if (!coming.empty()) coming.pop_front();
      out += std::format("{}: {}\n", event ? show(*event) : "wakes",
                         takeTurn(exec, event));
      out += variables();
      for (const auto entry :
           zigzag::rankAfter(arena, image.agentCell, outbox)) {
        if (!sent.insert(entry).second) continue;
        for (const auto *const key : {"kind", "payload", "target", "scope"})
          if (const auto value = valueOf(entry, key))
            out += std::format(" {}", show(*value));
        out += "\n";
        const auto payload = valueOf(entry, "payload");
        if (payload && arena.textOf(*valueOf(entry, "kind")) == "emit")
          coming.push_back(arena.handleTarget(*payload));
      }
    }
    return out;
  }

private:
  /// The clauses of @p host, each with its pattern and its steps.
  void clauses(const CellRef host, const auto &owner, const auto &steps,
               std::string &out) {
    auto &arena      = ctx.arena;
    const auto &dims = ctx.core.dims();
    auto vlog        = ctx.core.vlog();
    for (const auto clause : zigzag::rankAfter(arena, host, dims.clause)) {
      const auto name = arena.linked(clause, dims.name, Posward);
      out += std::format("  {} of {}", name ? arena.textOf(*name) : "?",
                         owner(clause));
      for (const auto *const key : {"priority", "position", "pattern"})
        if (const auto value = valueOf(clause, key)) {
          out += std::format(" {} {}", key, show(*value));
          if (const auto term = arena.handleTarget(*value))
            for (const auto var : vlog.variablesOf(*term))
              out += std::format(" ?{}", vlog.nameOfVar(var).value_or("_"));
        }
      out += "\n";
      steps(clause);
    }
  }

  std::optional<CellRef> valueOf(const CellRef cell,
                                 const std::string_view key) {
    const auto record = varsRecord(ctx.arena, ctx.core, cell, key, false);
    return record ? ctx.arena.linked(*record, ctx.core.dims().values, Posward)
                  : std::nullopt;
  }

  std::string show(const CellRef cell, const int depth = 0) {
    auto &arena      = ctx.arena;
    const auto &dims = ctx.core.dims();
    if (depth > 8) return "...";
    if (const auto target = arena.handleTarget(cell)) {
      for (std::size_t i = 0; i < image.agents.size(); ++i)
        if (image.agents[i] == *target) return std::format("agent {}", i);
      return show(*target, depth + 1);
    }
    std::string out{arena.textOf(cell)};
    if (const auto value = ctx.core.render(cell)) {
      if (const auto *n = std::get_if<std::int64_t>(&*value))
        out = std::to_string(*n);
      else if (const auto *f = std::get_if<double>(&*value))
        out = std::format("{:.2f}", *f);
    }
    if (const auto first = arena.linked(cell, dims.grab, Posward)) {
      out += "(";
      for (const auto part : zigzag::rank(arena, *first, dims.step)) {
        const auto name = arena.linked(part, dims.name, Posward);
        out += std::format("{} {} ", name ? arena.textOf(*name) : "",
                           show(part, depth + 1));
      }
      out += ")";
    }
    return out;
  }

  std::string variables() {
    std::string out;
    for (const auto record :
         zigzag::rankAfter(ctx.arena, image.agentCell, recordKeyDim(ctx.core)))
      if (const auto name = ctx.arena.textOf(record);
          !name.starts_with("$") && !name.starts_with("meta.") &&
          name != "beliefHandlers")
        if (const auto value =
                ctx.arena.linked(record, ctx.core.dims().values, Posward))
          out += std::format("  {} = {}\n", name, show(*value));
    MetaRuntime meta(ctx.core, ctx.vm,
                     MetaBindSet{.agentCell = image.agentCell});
    for (const auto symbol : zigzag::rankAfter(
             ctx.arena, image.declarations, declarationDim(ctx.core)))
      for (const auto belief : meta.beliefsOf(ctx.arena.textOf(symbol)))
        if (const auto fact =
                ctx.arena.linked(belief, ctx.core.dims().grab, Posward))
          out += std::format("  believes {}\n", show(*fact));
    return out;
  }

  std::string takeTurn(VagentExecutor &exec,
                       const std::optional<CellRef> event) {
    auto &arena = ctx.arena;
    auto &core  = ctx.core;
    if (event) {
      const auto pending = core.findOrMintDimension("d.pending");
      const auto cell    = arena.makeCell(std::string{arena.textOf(*event)});
      if (const auto rec = varsRecord(arena, core, cell, "grab", true))
        zigzag::expectWritten(arena.link(*rec, core.dims().values, Posward,
                                         refCell(arena, core, *event)));
      zigzag::expectWritten(
          arena.link(zigzag::rankTail(arena, image.agentCell, pending), pending,
                     Posward, cell));
    }
    zigzag::vortex::mesh::ActorExecution turn;
    turn.pid    = {"worker", "agent", 1, 1};
    turn.grant  = {.programRef      = "sha256:p",
                   .baseRef         = "sha256:b",
                   .maxInstructions = 100'000,
                   .maxCells        = 10'000};
    turn.cursor = ctx.vm.spawnCursor(ctx.vm.mintOpcode(OpcodeKind::Halt), "t");
    const auto ran = exec(turn, ctx);
    std::string out = ran ? *ran : "fault " + exec.fault();
    for (const auto &note : exec.notes()) out += "; " + note;
    return out;
  }

  WorkerContext &ctx;
  const LoweredImage &image;
};

/// One context, where @p source is compiled and its agent is the only one.
class Compiled {
public:
  Compiled(const std::string_view source, const bool cpp)
      : image(cpp ? inCpp(source) : inVAgent(source)) {}

  Told told() { return {driver.context(), *image}; }

  void registerAgent() {
    const auto done = registerInPlace(driver.context().core, *image);
    ASSERT_TRUE(done) << done.error();
  }

private:
  Lowered inVAgent(const std::string_view source) {
    for (const std::string_view name : {"lexer", "exprparse"}) {
      std::ifstream file{
          std::format("apps/common/xanadu/vagent/stdlib/{}.vagent", name)};
      const std::string text{std::istreambuf_iterator<char>{file}, {}};
      if (!driver.addModule(text))
        return std::unexpected(std::vector{std::string{name}});
    }
    return driver.compileModule(source);
  }

  Lowered inCpp(const std::string_view source) {
    const auto why = [](const std::vector<Diagnostic> &found) {
      std::vector<std::string> out;
      for (const auto &one : found) out.push_back(formatDiagnostic(one));
      return out;
    };
    const auto artifacts = std::make_unique<
        std::decay_t<decltype(compileArtifacts(source))>>(
        compileArtifacts(source));
    if (!*artifacts) return std::unexpected(why(artifacts->error()));
    auto &made = **artifacts;
    auto &ctx  = driver.context();
    auto out   = lowerProgram(made.program, ctx.core, ctx.vm, {},
                              &made.expansion, &made.fragmentInfo);
    if (!out) return std::unexpected(why(out.error()));
    if (!out->unlowered.empty())
      return std::unexpected(why({out->unlowered.front().why}));
    return std::move(*out);
  }

public:
  StagedDriver driver;
  Lowered image;
};

struct Sample {
  const char *name;
  const char *source;
};

void PrintTo(const Sample &sample, std::ostream *out) { *out << sample.name; }

class VagentAgentsBothCompilersTest : public testing::TestWithParam<Sample> {};

TEST_P(VagentAgentsBothCompilersTest, DoTheSame) {
  std::string shapes[2], turns[2];
  for (const bool cpp : {true, false}) {
    Compiled one{GetParam().source, cpp};
    ASSERT_TRUE(one.image) << testing::PrintToString(one.image.error());
    one.registerAgent();
    shapes[cpp] = one.told().shape();
    turns[cpp]  = one.told().turns();
  }
  EXPECT_EQ(shapes[0], shapes[1]);
  EXPECT_EQ(turns[0], turns[1]);
  // Each sample is there to do something.
  EXPECT_THAT(turns[1], testing::HasSubstr("Go"));
}

constexpr Sample kSamples[] = {
    {"Variables", R"(module t
import std:meta (agent_cell)
event Go
agent A {
  var k: Int := 3
  var big: Int := 1_000
  var s: Str := "x"
  var f: Float := -1.5
  var n: Int := -4
  var c: Cell := agent_cell()
  var m: Cell := none
  def up(): Int { k := k + 1
    k }
  def text(): Str { s ++ "y" }
  on Go { n := up() + up() + big
    s := text()
    m := c }
}
)"},
    {"Handlers", R"(module t
event Go
event Pong { n: Int, s: Str }
agent A {
  var k: Int := 3
  var s: Str := ""
  on Initialize { k := 10 }
  on Go where (k > 20) { k := 0 }
  on Go priority 5 { k := k + 1 }
  on Go as g { s := s ++ "g" }
  on Go { emit Pong{n: k * 2, s: s} }
  on Pong as p { k := p.n
    s := s ++ p.s }
  on Pong where (k > 5) { s := s ++ "!" }
}
)"},
    {"Conditions", R"(module t
event Go
event Pong { n: Int }
agent A {
  var k: Int := 0
  on Go { k := k + 1
    if k == 1 then { if k > 0 then emit Pong{n: 1} else emit Pong{n: 2}
      k := 5
      if k == 5 then { emit Pong{n: 3}
        k := 1 } }
    else if k == 2 then emit Pong{n: 4}
    else emit Pong{n: 6}
    emit Pong{n: k} }
}
)"},
    {"Arms", R"(module t
event Go
event Pong { n: Int, s: Str }
agent A {
  var k: Int := 0
  var s: Str := "b"
  on Go { match s with {
      "a" => emit Pong{n: 1, s: "a"}
      "b" where (k > 0) => emit Pong{n: 2, s: "b"}
      "b" => { emit Pong{n: 3, s: "c"}
        s := "a" }
      _ => emit Pong{n: 4, s: "d"}
    }
    k := k + 1 }
  on Pong as p { s := p.s }
}
)"},
    {"DefsThatAct", R"(module t
event Go
event Pong { n: Int, s: Str }
agent A {
  var k: Int := 3
  def tell_it(n: Int, s: Str): Int { emit Pong{n: n, s: s}
    n + 1 }
  def twice(n: Int): Int { let a := tell_it(n, "a")
    let b := tell_it(a, "b")
    a + b }
  def last(n: Int): Int { let z := n + 1
    tell_it(z, "last") }
  on Go { k := twice(k)
    let q := last(k)
    tell_it(q, "x" ++ "y") }
}
)"},
    // Each call of `down` has names of its own.
    {"Recursion", R"(module t
event Go
event Pong { n: Int }
agent A {
  var k: Int := 0
  def down(n: Int): Int { let here := n * 10
    if n > 0 then { let sub := down(n - 1)
      k := k + sub }
    emit Pong{n: here}
    here }
  on Go { let t := down(3)
    k := k * 1000 + t }
}
)"},
    {"Loops", R"(module t
event Go
event P { n: Int }
agent A {
  var k: Int := 0
  on Go { let i := 0
    while i < 4 do i := i + 1
    emit P{n: i}
    for j in 0 to 3 do k := k + j
    emit P{n: k}
    if i == 4 then { let i := 9
      emit P{n: i} }
    emit P{n: i} }
}
)"},
    {"OneLetInTwoEvents", R"(module t
event Go
event Pong { n: Int, m: Int }
event Zap { v: Int }
agent A {
  var k: Int := 0
  on Go { let x := 4
    emit Pong{n: x, m: x}
    emit Zap{v: x}
    k := x }
  on Pong as p { k := p.n * 10 + p.m }
  on Zap as z { k := k + z.v }
}
)"},
    {"EventsThatExtend", R"(module t
event Base { a: Int }
event More extends Base { b: Str }
event Go
event Deep extends More { c: Int }
agent A {
  var k: Int := 0
  var s: Str := ""
  on Go { emit Deep{a: 1, b: "x", c: 3} }
  on Base as e { k := k + e.a }
  on More as e { s := s ++ e.b }
  on Deep as e { k := k + e.c * 10 }
  on Event { s := s ++ "!" }
}
)"},
    {"TheEventItself", R"(module t
event Go
event Pong { n: Int, p: Int, occurrence: Int }
agent A {
  var k: Int := 0
  on Go as g { k := g.ordinal
    emit Pong{n: 1, p: 2, occurrence: 3} }
  on Pong as p where (p.n == 1 & k == 0) {
    k := p.n * 100 + p.p * 10 + p.occurrence
    emit p }
}
)"},
    {"Peers", R"(module t
event Go
event Pong { n: Int }
agent A {
  var b: Agent := none
  on Go { b := spawn A()
    let c := spawn A() in inner
    emit Pong{n: 1} for b
    emit Pong{n: 2} for parent
    emit Pong{n: 3} in outer for self
    stop c
    stop b
    consume }
  on Go { emit Pong{n: 4} }
}
)"},
    {"SeveralAgents", R"(module t
event Go
event Ping { n: Int }
event Pong
agent Parent {
  var child: Agent := none
  var k: Int := 0
  def up(n: Int): Int { k := k + n
    k }
  on Initialize { child := spawn Child() in inner
    emit Ping{n: 1} in inner for child }
  on Pong { up(1) }
  on Go { up(2) }
}
agent Child {
  var k: Int := 5
  def down(): Int { k := k - 1
    k }
  on Ping as p { down()
    emit Pong{} in outer for parent }
  on Go { emit Pong{} }
}
agent Third { }
)"},
    {"CodeInHandlers", R"(module t
event Go
event P { n: Int }
agent A {
  var k: Int := 1
  def twice(f: Code<Int>, n: Int): Int { splice f(splice f(n)) }
  on Go where (splice code"x: Int | x + 1"(k) > 1) {
    let inc := code"n: Int | n + 1"
    let next := splice inc(k)
    emit P{n: splice inc(next)} for self
    k := twice(code"m: Int | m * 3", next)
  }
  on P as p {
    let c := code"p.n * 10"
    k := splice c()
  }
}
)"},
    {"EmptyBodies", R"(module t
event Go
agent A {
  var k: Int := 0
  on Go { }
  on Initialize { emit Go{} }
  def f() { emit Go{} }
}
)"},
    {"Goals", R"(module t
event Go
goal G(x: Int, s: Str) achieve {
  succeed when x > 3
  drop when s == "no"
}
goal N(f: Float) perform
plan outside for N where f > 2.0 { let half := f / 2.0
  half }
agent A {
  var n: Int := 0
  var t: Str := ""
  goal H(a: Int) perform
  plan first for G(?k, _) where k > 4 { n := k }
  plan second for G { n := x + 100
    t := s }
  plan third for H(7) { n := 1 }
  plan fourth for H(?b) { n := n + b }
  plan fifth for N { t := t ++ "f" }
  on Initialize { adopt G(5, "a")
    adopt G(4, "no") }
  on Go { adopt H(7)
    adopt H(n)
    adopt N(2.5)
    adopt N(1.0) }
}
)"},
    {"ArmsOfAPlan", R"(module t
event Go
goal G(x: Int, s: Str) perform
agent A {
  var n: Int := 0
  var t: Str := ""
  plan p for G {
    case (1, _) => { n := 1 }
    case (k, "b") where k > 2 => { n := k
      t := s }
    case (_, w) where x == 2 => { t := w }
    default => { n := 99 }
  }
  on Initialize { adopt G(1, "x")
    adopt G(7, "b") }
  on Go { adopt G(2, "q")
    adopt G(3, "z") }
}
)"},
    {"AStatementThatFails", R"(module t
event Go
goal G(x: Int) perform
agent A {
  var n: Int := 0
  var m: Int := 0
  var t: Str := ""
  plan p for G { let y := x * 2
    n := y
    if x > 1 then fail
    m := 2 }
  plan q for G { let (a, b) := (x, x + 1)
    m := a * b
    fail }
  on PlanFailed as f { t := t ++ f.plan }
  on GoalFailed as f { t := t ++ f.goal }
  on Go { adopt G(5) }
}
)"},
    {"MaintainedGoals", R"(module t
event Go
predicate ready(key id: Int, s: Str)
goal M(a: Int) maintain { holds believes ready(?i, "x") & i > a }
goal N(a: Int) maintain {
  holds a > 3
  drop when a == 4
}
goal O() maintain {
  holds believes ready(1, ?s) from self & believes ready(?_, ?s)
}
agent A {
  believe ready(1, "x")
  believe ready(2, "y")
  plan p for M { revise ready(a + 1, "x") }
  plan q for N { () }
  plan r for O { believe ready(3, "x") }
  on Go { adopt M(1)
    adopt N(2)
    adopt O() }
}
)"},
    {"Beliefs", R"(module t
record R { a: Int, b: Str }
predicate p(key a: Int, b: Str)
predicate shape(x: R, f: Float)
predicate nothing()
event Go
agent A {
  var n: Int := 0
  var s: Str := ""
  believe p(1, "one")
  believe shape(R{a: 4, b: "x"}, 2.5)
  believe shape(R{b: "y", a: 3}, 2.0)
  believe nothing()
  on +p(?k, ?t) where k > 1 { n := k
    s := t }
  on +p(?k, "three") priority 2 { n := k + 1000 }
  on -p(?k, ?_) { n := 0 - k }
  on +shape(R{a: ?a, b: ?b}, ?f) { n := a
    s := b
    if f > 1.0 then believe p(a + 1, b) }
  on Initialize { believe p(2, "two")
    believe p(1 + 2, "three") }
  on Go { let x := n * 2
    revise p(2, "deux")
    forget p(1, "one")
    believe shape(R{a: x, b: s}, 1.5)
    believe p(x, "a")
    believe p(x, "b")
    forget nothing() }
}
)"},
    {"TellingAndAsking", R"(module t
predicate p(a: Int)
question q(n: Int, s: Str): Int
question w(): Str
event Go
goal G(x: Int) perform
agent A {
  var b: Agent := none
  var n: Int := 0
  var t: Str := ""
  var i: Intention := none
  answer q(n: Int, s: Str): Int { n + 1 }
  answer w(): Str { if 1 > 2 then "a" else "b" }
  plan g for G { let y := 4
    tell self p(y)
    tell self p(y + 1)
    untell self p(3)
    n := ask self.q(x * 2, "z") within 5s else 7
    t := ask self.w() within 3s else cause
    achieve G(1) by parent within 2s else { () } }
  on Initialize { i := adopt G(3)
    b := spawn B() }
  on Go { drop i
    tell b p(5)
    adopt G(6) }
}
agent B { on +p(?x) { tell parent p(x + 1) } }
)"},
    {"Waiting", R"(module t
predicate p(a: Int, b: Str)
event Go
event E { n: Int }
goal G(x: Int) perform
goal H() perform
agent A {
  var n: Int := 0
  plan g for G { let y := 4
    await E as e [e.n > x & e.ordinal >= 0] within 5s
    n := y
    await p(x, "x") within 2s else { n := 7 }
    n := n + 1
    await Go as g within 1s else { n := n * 10 } }
  plan h for H { await E as e within 2s
    achieve G(3) else { n := 11 } }
  on Initialize { adopt G(3)
    adopt H() }
  on Go { emit E{n: 2}
    emit E{n: 9}
    believe p(3, "x") }
}
)"},
    // A handler hears of a belief that is written after it.
    {"BeliefsAmongHandlers", R"(module t
predicate p(a: Int)
event Go
agent A {
  var n: Int := 0
  believe p(1)
  on +p(?k) { n := n + k }
  believe p(3)
  on +p(?k) { n := n + 100 }
  on Go { believe p(5) }
}
)"},
    {"CodeInBeliefsAndGoals", R"vagent(module t
predicate p(a: Int, b: Str)
question q(n: Int): Str
event Go
agent A {
  var n: Int := 2
  believe p(3, "a")
  answer q(m: Int): Str { splice code"a: Int | int_to_str(a + m)"(1) }
  on +p(?k, ?_) where splice code"a: Int | a > k"(7) {
    n := splice code"a: Int | a + k"(1)
  }
  on Go { believe p(4, "a")
    believe p(9, "b") }
}
)vagent"},
    {"LazyValues", R"(module t
event Go
event Out { s: Int }
agent A {
  var n: Int := 1
  var s: Str := ""
  def boom(k: Int): Int { 1 / (k - k) }
  def pick(c: Int, a: Lazy<Int>, b: Lazy<Int>): Int { if c == 1 then a else b }
  def later(k: Int): Int { let y := lazy k * 100
    y + 0 }
  on Go { let y := lazy n * 2
    n := 7
    n := pick(1, y, lazy boom(1)) + n
    let unused := lazy boom(2)
    let l := lazy [n, n + 1]
    for x in l do { s := s ++ int_to_str(x) ++ "," }
    n := later(n)
    if pick(2, lazy boom(3), y) > 0 then { emit Out{s: l[2]} } }
  on Out as o { n := n + o.s }
}
)"},
    {"FunctionsAsValues", R"(module t
event Go
event Out { s: Int }
agent A {
  var n: Int := 1
  var s: Str := "a"
  def half(k: Int): Int { k / 2 }
  def add(k: Int): Int { n := n + k
    s := s ++ "b"
    n }
  def odd(k: Int): Int { if k % 2 == 1 then k else fail }
  def twice(f: (Int) -> Int, k: Int): Int { f(f(k)) }
  def pick(w: Int): (Int) -> Int { if w == 1 then half else add }
  def both(k: Int): [Int] { [k, k * 2] }
  def sum(f: (Int) -> List<Int>): Int { let t := 0
    for x in f(4) do { t := t + x }
    t }
  def fact(k: Int): Int { if k < 2 then 1 else k * twice(once, k) }
  def once(k: Int): Int { if k < 2 then 1 else k - 1 }
  on Go { let f := half
    let g := pick(2)
    f := once
    n := f(10) + twice(half, 40) + g(3) + sum(both)
    let z := odd(4) | 5
    let h := odd
    h(z + 1) else "none"
    if twice(odd, z) > 4 then { emit Out{s: twice(half, n)} } }
  on Out as o { n := n * 100 + o.s + fact(3) }
}
)"},
    {"ValuesMadeBeforeAnyTurn", R"(module t
event Go
agent A {
  var k: Int := base() + 1
  var j: Int := 2
  def base(): Int { 41 }
  def read(): Int { k + j }
  def both(): Int { read() + 1 }
  on Go { j := both() }
}
)"},
    {"DefsOutsideAnAgent", R"(module t
event Go
def two(n: Int): Int { n * 2 }
def big(n: Int): Int { if n > 1 then n else fail }
agent A {
  var base: Int := 40 + 2
  var more: Int := base * 2 + two(1)
  def add(n: Int): Int { base + n }
  on Go where big(two(1)) > 1 { base := add(four(more)) }
}
def four(n: Int): Int { two(two(n)) }
)"},
};

INSTANTIATE_TEST_SUITE_P(Samples, VagentAgentsBothCompilersTest,
                         testing::ValuesIn(kSamples),
                         [](const auto &info) { return info.param.name; });

// What C++ has no code for. The last line of each is what the agent keeps.
TEST(VagentInlangAgentsTest, RunWhatCppDoesNotCompile) {
  const std::pair<std::string_view, std::string_view> cases[] = {
      // Names of a pattern on both sides of an action.
      {R"(event Go
event P { n: Int }
agent A {
  var k: Int := 7
  def part(x: Int): (Int, Int) { (x, x + 1) }
  on Go { let (a, b) := part(k)
    emit P{n: a + b}
    k := a * 10 + b }
}
)",
       "k = 78\n"},
      // Names of an arm, and a number that is matched.
      {R"(event Go
event Pong { n: Int }
event Zap { v: Int }
agent A {
  var k: Int := 5
  on Go { emit Pong{n: 2} }
  on Pong as p { match p.n with {
      1 => emit Zap{v: 1}
      b where (b < 5) => { emit Zap{v: b * 100}
        k := k + b }
      _ => k := p.n
    } }
  on Zap as z { k := k + z.v }
}
)",
       "k = 207\n"},
      // A record and a list in an event.
      {R"(event Go
record P { x: Int, y: Int }
event At { p: P, xs: List<Int> }
agent A {
  var k: Int := 0
  on Go { let v := 3
    emit At{p: P{x: 1, y: v}, xs: [v, 4]} }
  on At as a { let q := a.p
    k := q.x * 10 + q.y
    for x in a.xs do k := k * 10 + x }
}
)",
       "k = 1334\n"},
      // A name of the plan's in an `else`, and code in its arms.
      {R"vagent(event Go
goal G(x: Int) perform
goal H(x: Int) perform
agent A {
  var k: Int := 0
  plan g for G { let y := x * 2
    achieve H(y) else { k := y + 1 } }
  plan h for H { case 8 => { k := splice code"m: Int | m * x"(5)
      fail } }
  on Go { adopt G(4) }
}
)vagent",
       "k = 9\n"},
      // What an agent forgets may be worked out.
      {R"(predicate p(a: Int)
event Go
agent A {
  var k: Int := 3
  believe p(4)
  believe p(5)
  on -p(?a) { k := k * 10 + a }
  on Go { let b := k + 1
    forget p(b)
    forget p(b * 2)
    forget p(k + 2) }
}
)",
       "k = 345\n"},
  };
  for (const auto &[source, keeps] : cases) {
    Compiled one{source, false};
    ASSERT_TRUE(one.image)
        << source << testing::PrintToString(one.image.error());
    one.registerAgent();
    EXPECT_THAT(one.told().turns(), testing::EndsWith(std::string{keeps}))
        << source;
    EXPECT_FALSE(Compiled(source, true).image) << source;
  }
}

// A lazy value reads the variables as they were where it stands. An action
// takes what it gives, where C++ hands it a reference.
TEST(VagentInlangAgentsTest, AnActionTakesWhatALazyValueGives) {
  Compiled one{R"(event Go
event Out { s: Int }
agent A {
  var n: Int := 3
  on Go { let y := lazy n * 2
    n := 100
    emit Out{s: y}
    n := n + y }
  on Out as o { n := n * 10 + o.s }
}
)",
               false};
  ASSERT_TRUE(one.image) << testing::PrintToString(one.image.error());
  one.registerAgent();
  EXPECT_THAT(one.told().turns(), testing::EndsWith("n = 1066\n"));
}

// A runner makes its agent from the module, in a context of its own. Every
// context makes the same module.
TEST(VagentInlangAgentsTest, AnAgentThatActsIsStoredAndLoaded) {
  for (const auto &sample : kSamples) {
    SCOPED_TRACE(sample.name);
    Compiled kept{sample.source, false};
    ASSERT_TRUE(kept.image) << testing::PrintToString(kept.image.error());
    xanadu::Store store;
    const auto id = kept.driver.storeModule(*kept.image, store);
    ASSERT_TRUE(id) << id.error();
    Compiled one{sample.source, false};
    ASSERT_TRUE(one.image);
    const auto host = loadAgentImage(
        nullptr, nullptr, one.driver.context().core, *one.image, {},
        {.enable = [](zigzag::vortex::abi::Runtime &runtime) {
          runtime.enableExtension(
              std::string{zigzag::vortex::kLinkedCallsExtension});
        }});
    ASSERT_TRUE(host) << host.error();
    EXPECT_EQ(host->id.hex(), id->hex());
    const auto &arena = host->vm->core().arena();
    const auto name   = arena.linked(host->registration.agent,
                                     host->vm->core().dims().name, Posward);
    ASSERT_TRUE(name);
    EXPECT_EQ(arena.textOf(*name),
              std::string_view{sample.name} == "SeveralAgents" ? "Parent"
                                                               : "A");
  }
}

TEST(VagentInlangAgentsTest, RefuseTheSame) {
  const std::pair<std::string_view, std::string_view> cases[] = {
      {"event Go\nagent A { var k: Int := 3\non Go { let k := spawn A()\n"
       "k := 3 } }",
       "expected Agent, got Int"},
      {"event Go\nagent A { on Go { self := self } }",
       "2:19: on:Go: assignment target is read-only"},
      {"event Go\nagent A { on Go { emit \"a\" } }",
       "2:19: on:Go: emit requires an event value"},
      {"event P { n: Int }\nagent A { var k: Int := 0\n"
       "on P as p { k := p.m } }",
       "on:P: unknown field 'm' on P"},
      {"agent A { on Nope { } }", "1:11: unknown handled event 'Nope'"},
      {"event Go\nagent A { on Go { spawn B() } }",
       "on:Go: unknown action target 'B'"},
      {"event Go\nagent A { on Go { spawn A(3) } }",
       "on:Go: wrong number of call arguments"},
      {"event Go\nagent A { on Go where (emit Go{}) { } }",
       "on:Go: action is not allowed in a pure condition or read-only answer"},
      {"event Go\nagent A { var k: Int := 0\non Go { emit Go{} for k } }",
       "recipients must be an Agent or list of Agents"},
      {"event Go\nagent A { on Go { emit Go{} in self } }",
       "expected Space, got Agent"},
      {"event P { n: Int }\nagent A { on P { emit P{n: \"x\"} } }",
       "record field 'n' expects Int, got Str"},
      {"event P { n: Int }\nagent A { on P { emit P{} } }",
       "missing record field 'n'"},
      {"event P extends Q { n: Int }\nevent Q extends P { m: Int }\n"
       "agent A { on P { } }",
       "1:1: inheritance cycle is reachable from 'P'"},
      {"event P { n: Int }\nevent Q extends P { n: Int }\nagent A { }",
       "event field duplicates an inherited field 'n'"},
      {"event Q extends Nope { n: Int }\nagent A { }",
       "1:1: unknown or invalid base type 'Nope'"},
      {"agent A { var k: Int := \"x\" }", "1:11: expected Int, got Str"},
      {"agent A { var k: Int := 1\ndef k(): Int { 1 } }",
       "2:1: duplicate member 'k'"},
      {"event Go\nagent A { var k: Int := 3\n"
       "on Go { while k > 0 do { emit Go{}\nk := k - 1 } } }",
       "no steps for an action inside a 'while'"},
      {"event Go\nagent A { var c: Cell := none\non Go { c := self } }",
       "on:Go: 'self' is neither its own nor a def"},
      {"event Go\nagent A { var t: Time := none\non Go as g { t := g.time } }",
       "the 'time' of an event is not kept yet; its 'source' and 'ordinal' "
       "are"},
      {"event Go\nagent A { on Go { let (a, b) := spawn A() } }",
       "no steps for a pattern for what an action gives"},
      {"agent A { }\nagent A { }", "2:1: program.vagent has no lowering for a "
                                   "second agent 'A'"},
      {"agent A { def f(): Int { 1 } }\nagent B { def g(): Int { f() } }",
       "g: unknown method/function 'f'"},
      {"agent A { var k: Int := 1 }\nagent B { def g(): Int { k } }",
       "g: 'k' is neither its own nor a def"},
      {"event Go\nagent A { on Go { return 1 } }",
       "2:19: on:Go: return belongs to a bounded method/answer position"},
      // Goals.
      {"goal G() achieve { drop when 1 > 2 }\nagent A { }",
       "1:1: an achieve goal requires succeed when"},
      {"goal G() maintain { drop when 1 > 2 }\nagent A { }",
       "1:1: a maintain goal requires holds"},
      {"goal G() perform { succeed when 1 > 2 }\nagent A { }",
       "1:20: succeed when belongs to an achieve goal"},
      {"goal G() perform { holds 1 > 2 }\nagent A { }",
       "1:20: holds belongs to a maintain goal"},
      {"goal G() achieve { succeed when 1 > 2\nsucceed when 1 > 3 }\n"
       "agent A { }",
       "2:1: duplicate goal clause"},
      {"goal G() achieve { succeed when k > 2 }\n"
       "agent A { var k: Int := 1 }",
       "G: 'k' is neither its own nor a def"},
      {"predicate p(a: Int)\n"
       "goal G(o: Agent) maintain { holds believes p(1) from o }\n"
       "agent A { }",
       "queries a remote bank the turn cannot evaluate"},
      {"agent A { goal G() perform }\nagent B { goal G() perform }",
       "1:11: duplicate symbol 'G'"},
      {"agent A { plan p for G { () } }", "1:11: unknown goal for plan 'p'"},
      {"goal G(x: Int) perform\nagent A { plan p for G(1, 2) { () } }",
       "plan goal pattern has 2 arguments for 1 goal parameters"},
      {"goal G() perform\nagent A { plan p for G { case 1 => { () } } }",
       "Cannot match pattern on nullary goal; use where or default"},
      {"goal G(x: Int) perform\nagent A { plan p for G() { let y := x } }",
       "p: 'x' is neither its own nor a def"},
      {"goal G(x: Int) perform\nagent A { def p() { }\nplan p for G { () } }",
       "3:1: duplicate member 'p'"},
      // Beliefs, questions and what is done with them.
      {"agent A { believe p(1) }", "p: unknown predicate 'p'"},
      {"predicate p(a: Int)\nagent A { believe p(1, 2) }",
       "p: wrong number of predicate arguments"},
      {"predicate p(a: Int)\nagent A { believe p(\"a\") }",
       "p: expected Int, got Str"},
      {"predicate p(a: Int)\nagent A { believe p(1 + 2) }",
       "an argument here must be a literal, not a computed value"},
      {"predicate p(a: Int)\nevent Go\nagent A { on Go { believe p(?x) } }",
       "asserted facts must be ground; unbound 'x'"},
      {"predicate p(a: Int)\nevent Go\nagent A { on Go { tell self p(_) } }",
       "asserted facts cannot contain a wildcard"},
      {"record R { a: Int }\npredicate p(a: R)\n"
       "agent A { on +p(R{b: ?x}) { () } }",
       "missing record field 'a'"},
      {"question q(): Int\nagent A { answer q(): Str { \"a\" } }",
       "2:11: answer result type differs from question"},
      {"question q(): Int\nagent A { answer q(): Int { \"a\" } }",
       "q: the body gives Str where Int is declared"},
      {"agent A { answer q(): Int { 1 } }",
       "1:11: answer has no declared question 'q'"},
      {"event Go\nagent A { on Go { adopt G() } }",
       "on:Go: unknown action target 'G'"},
      {"event Go\ngoal G(x: Int) perform\nagent A { on Go { adopt G() } }",
       "on:Go: wrong number of call arguments"},
      {"event Go\ngoal G() perform\nagent A { on Go { achieve G() } }",
       "on:Go: achieve is a plan suspension statement"},
      {"event Go\ngoal G() perform\nagent A { var k: Int := 1\n"
       "on Go { drop k } }",
       "expected Intention, got Int"},
      {"event Go\ngoal G() perform\nagent A { var i: Intention := none\n"
       "on Go { let i := adopt G() } }",
       "'i' cannot keep what this answers"},
      {"goal G() perform\nagent A { plan p for G { await E as e within 1s } }",
       "p: unknown awaited event 'E'"},
      {"event E\ngoal G() perform\n"
       "agent A { plan p for G { await E as e within 0s } }",
       "p: a literal deadline must be positive"},
      {"goal G() perform\n"
       "agent A { plan p for G { ask self.q() within 1s } }",
       "p: unknown question 'q'"},
      {"question q(): Int\ngoal G() perform\nagent A { var k: Int := 1\n"
       "plan p for G { k := ask self.q() within 1s else \"a\" } }",
       "p: expected Int, got Str"},
      // Lazy values.
      {"event Go\nevent P { n: Lazy<Int> }\nagent A { }",
       "2:11: a Lazy<T> lives only in a local or a parameter of a def"},
      {"event Go\nagent A { var n: Int := 1\n"
       "on Go { let y := lazy { n := 2\nn } } }",
       "'lazy' takes a pure expression"},
      {"event Go\nagent A { def f(): Int { n := 2\nn }\nvar n: Int := 1\n"
       "on Go where f() > 1 { } }",
       "5:13: on:Go: called method is not transitively pure"},
      // Functions.
      {"agent A { var f: (Int) -> Int := g\ndef g(k: Int): Int { k } }",
       "a function lives only in a local, or in a parameter or the result of a "
       "def"},
      {"event Go\nagent A { var l: [Int] := [1]\n"
       "def g(k: Int): Int { l := [k, k]\nk }\non Go { let f := g } }",
       "'g' makes cells or changes a list"},
      {"event Go\nagent A { var n: Int := 1\n"
       "def g(k: Int): Int { n := k\nk }\n"
       "def ap(f: (Int) -> Int): Int { f(1) }\non Go where ap(g) > 1 { } }",
       "'g' changes what the agent holds"},
      {"event Go\nagent A { def g(k: Int): Int { k }\n"
       "on Go { let f: (Str) -> Int := g } }",
       "expected (Str) -> Int, got (Int) -> Int"},
      {"event Go\nagent A { def g(k: Int): Int { k }\n"
       "on Go { let f := g\nlet n := f(1, 2) } }",
       "4:10: on:Go: wrong number of call arguments"},
      {"event Go\nevent P { n: Int }\nagent A { def g(k: Int): Int { k }\n"
       "on Go { let f := g\nemit P{n: 1}\nlet n := f(1) } }",
       "the function 'f' after an action"},
      // Defs outside an agent.
      {"def f(n: Int): Int { n + k }\nagent A { var k: Int := 1 }",
       "'k' is neither its own nor a def"},
      {"def f(n: Int): Int { g() }\nagent A { def g(): Int { 1 } }",
       "unknown method/function 'g'"},
      {"def f(): Int { 1 }\nagent A { def f(): Int { 2 } }",
       "f: defined twice"},
      {"import lib:geo (area)\nagent A { }",
       "1:1: module loading is not available for import 'lib:geo'"},
  };
  // One context for all of them: nothing of a refused program is left that the
  // next one could meet.
  StagedDriver driver;
  for (const std::string_view name : {"lexer", "exprparse"}) {
    std::ifstream file{
        std::format("apps/common/xanadu/vagent/stdlib/{}.vagent", name)};
    const std::string text{std::istreambuf_iterator<char>{file}, {}};
    ASSERT_TRUE(driver.addModule(text)) << name;
  }
  for (const auto &[body, why] : cases) {
    const auto source = std::string{body};
    EXPECT_FALSE(Compiled(source, true).image) << source;
    const auto image = driver.compileModule(source);
    ASSERT_FALSE(image) << source;
    EXPECT_THAT(testing::PrintToString(image.error()),
                testing::HasSubstr(std::string{why}))
        << source;
  }
}

} // namespace
