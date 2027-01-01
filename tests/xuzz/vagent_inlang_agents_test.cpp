// Agents that hear events and act, compiled by the compiler written in VAgent.
// Each program goes through both compilers, its agent takes the same turns, and
// what it keeps and sends after each must be the same.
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

  /// The table: each symbol with its bases and clauses, and the steps of each
  /// body that acts. A piece of code is not among them, for the compilers cut
  /// bodies at other places.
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
      out += "\n";
      if (const auto root = arena.linked(symbol, dims.values, Posward))
        steps(*root);
      for (const auto clause : zigzag::rankAfter(arena, symbol, dims.clause)) {
        const auto name = arena.linked(clause, dims.name, Posward);
        out += std::format("  {} of {}", name ? arena.textOf(*name) : "?",
                           owner(clause));
        for (const auto *const key : {"priority", "position"})
          if (const auto value = valueOf(clause, key))
            out += std::format(" {} {}", key, show(*value));
        out += "\n";
        steps(clause);
      }
    }
    for (const auto &[name, why] : image.needAgent)
      out += std::format("{}: {}\n", name, why);
    for (const auto &[name, cell] : image.shared)
      out += std::format("shared {}\n", name);
    return out;
  }

  /// The first turn, one for `Go`, and one for each event that it sends.
  std::string turns() {
    auto &arena       = ctx.arena;
    auto &core        = ctx.core;
    const auto outbox = core.findOrMintDimension("d.outbox");
    VagentExecutor exec;
    std::deque<std::optional<CellRef>> coming{std::nullopt,
                                              arena.makeCell("Go")};
    std::set<CellRef> sent;
    std::string out = variables();
    for (int i = 0; i < 12 && !coming.empty(); ++i) {
      const auto event = coming.front();
      coming.pop_front();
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
      if (const auto name = ctx.arena.textOf(record); !name.starts_with("$"))
        if (const auto value =
                ctx.arena.linked(record, ctx.core.dims().values, Posward))
          out += std::format("  {} = {}\n", name, show(*value));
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
      // Values that code makes before the first handler, or another def, runs.
      {R"(import std:zigzag as zz
event Go
agent A {
  var k: Int := base() + 1
  var c: Cell := zz.make_cell("m")
  var j: Int := 2
  def base(): Int { 41 }
  def read(): Int { k + j }
  def both(): Int { read() + 1 }
  on Go { j := both() }
}
)",
       "j = 45\n"},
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
    const auto host = loadAgentImage(nullptr, nullptr,
                                     one.driver.context().core, *one.image);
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
      {"event Go\nagent A { on Go { return 1 } }", "no lowering for 'return'"},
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
