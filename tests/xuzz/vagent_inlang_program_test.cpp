// Whole programs through the compiler written in VAgent: its front end
// (StagedDriver::programCells), checker and emitter. The compiler's own
// modules are among them.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <expected>
#include <format>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "common/xanadu/store.hpp"
#include "common/xanadu/vagent/body_graph.hpp"
#include "common/xanadu/vagent/inlang_program.hpp"
#include "common/xanadu/vagent/inlang_stage.hpp"
#include "common/xanadu/vagent/meta.hpp"
#include "common/xanadu/vagent/module.hpp"
#include "common/xanadu/vagent/staged_driver.hpp"
#include "common/xanadu/vortex/worker_context.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace {

using namespace xanadu::vagent;
using zigzag::CellRef;
using zigzag::Posward;
using zigzag::vortex::CellValue;
using zigzag::vortex::OpcodeKind;

std::string sourceOf(const std::string_view name) {
  std::ifstream file{
      std::format("apps/common/xanadu/vagent/stdlib/{}.vagent", name)};
  return {std::istreambuf_iterator<char>{file}, {}};
}

class VAgentInlangProgramTest : public testing::Test {
protected:
  void SetUp() override {
    for (const std::string_view name : {"ast", "lexer", "exprparse"}) {
      const auto source = sourceOf(name);
      ASSERT_FALSE(source.empty()) << name;
      ASSERT_TRUE(driver.addModule(source)) << name;
    }
    auto &ctx  = driver.context();
    auto binds = mintMetaBindSet(ctx.arena, ctx.core, ctx.core.home(),
                                 ctx.arena.makeCell("programs"));
    ASSERT_TRUE(binds);
    binds->limits.maxRegisterOps     = 8192;
    binds->limits.maxRegisteredHeads = 1024;
    meta.emplace(ctx.core, ctx.vm, *binds);
  }

  std::optional<CellRef> treeOf(const std::string_view source) {
    const auto tree = driver.programCells(source);
    EXPECT_TRUE(tree) << (tree ? "" : tree.error());
    return tree ? std::optional{*tree} : std::nullopt;
  }

  InlangProgram compile(const CellRef tree) {
    auto &ctx = driver.context();
    return compileInlangProgram(ctx.arena, ctx.core, ctx.vm, *meta,
                                std::format("t{}", ++made), tree);
  }

  static std::string joined(const std::vector<std::string> &lines) {
    std::string all;
    for (const auto &line : lines) all += line + "\n";
    return all;
  }

  std::optional<CellValue> run(const InlangProgram &program,
                               const std::string_view name,
                               const std::vector<CellValue> &arguments) {
    const auto def = std::ranges::find(program.defs, name, &InlangDef::name);
    EXPECT_NE(def, program.defs.end()) << name;
    const auto out = meta->runFragment(def->head, arguments);
    EXPECT_EQ(out.refusal, MetaRunOutcome::Refusal::None) << out.detail;
    return out.produced ? out.result : std::nullopt;
  }

  /// The code of @p head as text: the same for two bodies exactly when they do
  /// the same with cells of their own. A cell is its number in the order of
  /// first mention; one that nothing writes shows what it holds.
  std::string codeOf(const CellRef head,
                     const std::map<CellRef, std::string> &names) {
    auto &ctx        = driver.context();
    auto &arena      = ctx.arena;
    auto &core       = ctx.core;
    const auto &dims = core.dims();
    const auto along = core.findOrMintDimension("d.entry");
    const auto entry = arena.linked(head, along, Posward);
    if (!entry) return "no entry";
    const auto ops = reachableOps(core, ctx.vm, {*entry});
    std::set<CellRef> written;
    for (const auto op : ops) {
      for (const auto out : core.outputsOf(op)) written.insert(out);
      if (const auto inputs = core.inputsOf(op);
          ctx.vm.getOpcodeKind(op) == OpcodeKind::Value && inputs.size() == 4)
        written.insert(inputs[0]);
    }
    std::map<CellRef, std::size_t> numbers;
    std::string text;
    const auto mention = [&](this const auto &self,
                             const CellRef cell) -> void {
      if (const auto named = names.find(cell); named != names.end()) {
        text += " " + named->second;
        return;
      }
      const auto [at, fresh] = numbers.try_emplace(cell, numbers.size());
      text += std::format(" {}", at->second);
      if (!fresh || ctx.vm.hasOpcodeKind(cell)) return;
      if (!written.contains(cell)) {
        if (const auto held = arena.handleTarget(cell)) {
          text += " ->";
          self(*held);
        } else if (const auto value = core.render(cell))
          text += "=" + testing::PrintToString(*value);
      }
      if (const auto first = arena.linked(cell, dims.grab, Posward)) {
        text += " (";
        for (const auto part : zigzag::rank(arena, *first, dims.step))
          self(part);
        text += " )";
      }
    };
    mention(*entry);
    for (const auto op : ops) {
      mention(op);
      text += std::format(": {}", static_cast<int>(*ctx.vm.getOpcodeKind(op)));
      if (ctx.vm.getOpcodeKind(op) == OpcodeKind::Nop)
        text += std::string{arena.textOf(op)};
      for (const auto in : core.inputsOf(op)) mention(in);
      text += " >";
      for (const auto out : core.outputsOf(op)) mention(out);
      if (const auto next = arena.linked(op, dims.spin, Posward)) {
        text += " next";
        mention(*next);
      }
      text += "\n";
    }
    return text;
  }

  std::map<std::string, std::string> codeOf(const InlangProgram &program) {
    std::map<CellRef, std::string> names;
    for (const auto &def : program.defs) names.emplace(def.head, def.name);
    std::map<std::string, std::string> code;
    for (const auto &def : program.defs)
      code.emplace(def.name, codeOf(def.head, names));
    return code;
  }

  StagedDriver driver;
  std::optional<MetaRuntime> meta;
  int made{};
};

TEST_F(VAgentInlangProgramTest, DefsCallEachOtherAndThemselves) {
  const auto tree = treeOf(R"(module t:calls
agent A {
  def even(n: Int): Int { if n == 0 then 1 else odd(n - 1) }
  def odd(n: Int): Int { if n == 0 then 0 else even(n - 1) }
  def fact(n: Int): Int { if n <= 1 then 1 else n * fact(n - 1) }
  def small(n: Int) { n < 10 }
  def pick(n: Int): Str { if small(n) then "small" else "large" }
  def last(n: Int): Int {
    let (a, b) := (n, if n > 0 then last(n - 1) else 100)
    a * 1000 + b
  }
  def nested(n: Int): Int {
    let xs := [n, if n > 0 then nested(n - 1) else 7, n * 2]
    xs[1] + xs[2] + xs[3]
  }
  def head_and_rest(xs: List<Int>): Int {
    match xs with { [a, ...rest] => a * 100 + rest[1]
                    _ => 0 }
  }
  def of_two(n: Int): Int { head_and_rest([n, n + 1]) }
  def twice(s: Str): Str { s ++ s }
  def many_times(s: Str, n: Int): Str {
    if n == 0 then s else many_times(twice(s), n - 1)
  }
}
)");
  ASSERT_TRUE(tree);
  const auto program = compile(*tree);
  ASSERT_TRUE(program.errors.empty()) << joined(program.errors);
  const auto num = [](const std::int64_t n) { return CellValue{n}; };
  EXPECT_EQ(run(program, "even", {num(7)}), num(0));
  EXPECT_EQ(run(program, "odd", {num(7)}), num(1));
  EXPECT_EQ(run(program, "fact", {num(6)}), num(720));
  EXPECT_EQ(run(program, "pick", {num(3)}), CellValue{std::string{"small"}});
  EXPECT_EQ(run(program, "pick", {num(30)}), CellValue{std::string{"large"}});
  EXPECT_EQ(run(program, "small", {num(30)}), std::nullopt);
  // The first parts were read before the inner run wrote its own.
  EXPECT_EQ(run(program, "last", {num(3)}), num(3000 + 2000 + 1000 + 100));
  EXPECT_EQ(run(program, "nested", {num(2)}), num(2 + (1 + 7 + 2) + 4));
  EXPECT_EQ(run(program, "of_two", {num(4)}), num(405));
  EXPECT_EQ(run(program, "many_times", {CellValue{std::string{"ab"}}, num(2)}),
            CellValue{std::string{"abababab"}});
}

TEST_F(VAgentInlangProgramTest, RefusesACallThatDoesNotFitByName) {
  const auto tree = treeOf(R"(module t:misfits
agent A {

  def one(n: Int): Int { n }
  def few(): Int { one() }
  def many(): Int { one(1, 2) }
  def wrong(): Int { one("x") }
  def unknown(): Int { nowhere(1) }
  def outside(): Int { seen + 1 }
  def other(): Int { "text" }
  def fine(): Int { one(2) }
}
)");
  ASSERT_TRUE(tree);
  const auto program = compile(*tree);
  EXPECT_EQ(program.errors,
            (std::vector<std::string>{
                "5:20: few: 'one' takes another number of arguments",
                "6:21: many: 'one' takes another number of arguments",
                "7:22: wrong: 'one' expects Int, got Str",
                "8:24: unknown: unknown method/function 'nowhere'",
                "9:24: outside: 'seen' is neither its own nor a def",
                "10:22: other: the body gives Str where Int is declared"}));
  EXPECT_EQ(run(program, "fine", {}), CellValue{std::int64_t{2}});
}

// An error of the checker or of the emitter has the place of the node that it
// is about.
TEST_F(VAgentInlangProgramTest, AnErrorSaysWhereItIs) {
  const std::pair<std::string_view, std::string_view> cases[] = {
      {"    x + \"a\"",
       "4:5: f: arithmetic requires numeric operands, got Int and Str"},
      {"    let y := x\n    y + z", "5:9: f: 'z' is neither its own nor a def"},
      {"    match x with {\n      1 => 2\n      _ => 1 + str_len(x)\n    }",
       "6:16: f: str_len expects (Str)"},
      {"    let m := Map{\"a\": 1}\n    let l := [1]\n    l[1] := 2\n    x",
       "6:5: f: expr_emitter.vagent has no lowering for an assignment to an "
       "element of a 'List<Int>'"},
      {"    (x + 1) + (\"b\" - 2)",
       "4:16: f: arithmetic requires numeric operands, got Str and Int"},
  };
  for (const auto &[body, why] : cases) {
    const auto tree = treeOf(std::format(
        "module t:places\nagent A {{\n  def f(x: Int): Int {{\n{}\n  }}\n}}\n",
        body));
    ASSERT_TRUE(tree);
    EXPECT_EQ(compile(*tree).errors, std::vector{std::string{why}}) << body;
  }
}

/// Programs with code literals through both compilers. Each is compiled to a
/// module, which another context runs.
class VAgentInlangCodeTest : public VAgentInlangProgramTest {
protected:
  using Answer = std::expected<std::optional<CellValue>, std::string>;

  static std::string programOf(const std::string_view result,
                               const std::string_view body,
                               const std::string_view defs = {}) {
    return std::format("module t:code\nimport std:meta (run)\n"
                       "import std:goal (tab, upto)\nagent A {{\n"
                       "  def main(): {} {{\n{}\n}}\n{}\n}}\n",
                       result, body, defs);
  }

  static Answer answerOf(StagedDriver &by) {
    const auto out = by.invoke("t:code", "main", {}, 1'000'000);
    if (out.refusal == StageInvoke::Refusal::SoftFail) return std::nullopt;
    if (out.refusal != StageInvoke::Refusal::None)
      return std::unexpected("run: " + out.detail);
    return out.result;
  }

  Answer inlang(const std::string &source) {
    const auto image = driver.compileModule(source);
    if (!image) return std::unexpected(image.error().front());
    xanadu::Store store;
    if (const auto id = driver.storeModule(*image, store); !id)
      return std::unexpected("store: " + id.error());
    StagedDriver other;
    if (const auto added = other.addStored(store); !added)
      return std::unexpected("load: " + added.error());
    return answerOf(other);
  }

  static Answer cpp(const std::string &source) {
    StagedDriver other;
    if (const auto added = other.addModule(source); !added)
      return std::unexpected(formatDiagnostic(added.error().front()));
    return answerOf(other);
  }

  static std::string shown(const Answer &answer) {
    return answer ? testing::PrintToString(*answer) : answer.error();
  }
};

TEST_F(VAgentInlangCodeTest, SameAnswerAsCpp) {
  struct Case {
    std::string_view body;
    std::int64_t want;
    std::string_view defs;
  };
  const Case cases[] = {
      {R"(splice code"1 + 2")", 3, ""},
      {"let x := 5\nlet c := code\"x + 1\"\nx := 9\nsplice c", 10, ""},
      {"let c := code\"n: Int, m: Int | n * 10 + m\"\nsplice c(2, 3)", 23, ""},
      {R"(splice code"1 + splice code\"2 * 3\"")", 7, ""},
      {"let f := code\"n: Int | n + 1\"\n"
       "let g := code\"m: Int | splice f(m) * 2\"\nsplice g(4)",
       10, ""},
      {"let c := code\"code\\\"5\\\"\"\nsplice splice c", 5, ""},
      {"let c := code\"5\"\nlet e := c\nsplice e", 5, ""},
      {"let c := code\"{ let y := 4\\ny + 1 }\"\nlet y := 9\nsplice c + y", 14,
       ""},
      {"let s := 0\nlet a := code\"n: Int | s := s + n\"\n"
       "splice a(3)\nsplice a(4)\ns",
       7, ""},
      {"let n := 3\nlet c := code\"match n with { m where m > 2 => m * 2\\n"
       "_ => 0 }\"\nlet m := 100\nsplice c + m",
       106, ""},
      {R"((splice code"fail") | 7)", 7, ""},
      // A value of code, that runs.
      {R"(run(code"n: Int | n + 1", [4]))", 5, ""},
      {"let x := 5\nlet c := code\"x + 1\"\nx := 9\nrun(c)", 10, ""},
      {"let x := 5\nlet c := if x > 3 then code\"x + 1\" else code\"2\"\n"
       "run(c)",
       6, ""},
      {"let c := code\"code\\\"5\\\"\"\nrun(run(c))", 5, ""},
      {"rn(code\"n: Int | n + 4\")", 7,
       "def rn(c: Code<Int>): Int { run(c, [3]) }"},
      {"let g := mk(3)\nrun(g)", 6,
       "def mk(n: Int): Code<Int> { code\"n * 2\" }"},
      {"let c := code\"#named n: Int | n + 1\"\nrun(c, [4]) + splice c(1)", 7,
       ""},
      // Templates.
      {"let x := 6\ntw(code\"x + 1\")", 49,
       "def tw(c: Code<Int>): Int { splice c * splice c }"},
      {"let k := 10\ntwice(code\"n: Int | n * k\", 5)", 500,
       "def twice(f: Code<Int>, k: Int): Int { splice f(splice f(k)) }"},
      {"aa(code\"1\")", 6,
       "def aa(c: Code<Int>): Int { splice c + bb(c) }\n"
       "def bb(c: Code<Int>): Int { splice c * 5 }"},
      {"let t := 0\nrep(code\"t := t + 1\", 3)\nt", 3,
       "def rep(b: Code<()>, n: Int): () { let i := 0\n"
       "while i < n do { splice b\ni := i + 1 } }"},
      {"go(4)", 10,
       "def go(n: Int): Int { if n == 0 then 0 else { "
       "let c := code\"go(n - 1) + n\"\nsplice c } }"},
  };
  for (const auto &[body, want, defs] : cases) {
    SCOPED_TRACE(body);
    const auto source = programOf("Int", body, defs);
    const auto made   = inlang(source);
    EXPECT_EQ(shown(made), shown(Answer{CellValue{want}}));
    EXPECT_EQ(shown(cpp(source)), shown(made));
  }
}

// A name in spliced code is that of the place the code is written in, whatever
// has the name where it is spliced. C++ takes the one it meets there.
TEST_F(VAgentInlangCodeTest, SplicedCodeKeepsItsOwnNames) {
  struct Case {
    std::string_view body;
    std::int64_t want;
    std::string_view defs;
  };
  const Case cases[] = {
      {"let x := 1\nlet c := code\"x\"\n"
       "if x > 0 then { let x := 2\nsplice c } else 0",
       1, ""},
      {"let x := 1\nlet c := code\"n: Int | n + x\"\n"
       "if x > 0 then { let x := 50\nsplice c(x) } else 0",
       51, ""},
      {"let x := 1\nlet c := code\"x + 1\"\nmatch 5 with { x => splice c + x }",
       7, ""},
      {"let x := 1\nlet c := code\"x + 1\"\nlet t := 0\n"
       "for x in [5, 6] do { t := t + splice c + x }\nt",
       15, ""},
      {"let k := 7\naa(code\"k + 1\")", 13,
       "def aa(c: Code<Int>): Int { let k := 5\nsplice c + k }"},
      {"let i := 0\nrep(code\"i := i + 2\", 3)\ni", 6,
       "def rep(b: Code<()>, n: Int): () { let i := 0\n"
       "while i < n do { splice b\ni := i + 1 } }"},
      {"let x := 2\naa(code\"n: Int | n * x\", 3)", 203,
       "def aa(c: Code<Int>, x: Int): Int "
       "{ bb(code\"k: Int | splice c(k) + x\") }\n"
       "def bb(c: Code<Int>): Int { let x := 100\nsplice c(x) }"},
  };
  for (const auto &[body, want, defs] : cases) {
    SCOPED_TRACE(body);
    EXPECT_EQ(shown(inlang(programOf("Int", body, defs))),
              shown(Answer{CellValue{want}}));
  }
}

// The names around code that runs after a call that comes back to its def are
// as they were before the call.
TEST_F(VAgentInlangCodeTest, CodeThatRunsAfterARecursiveCallReadsItsOwn) {
  EXPECT_EQ(shown(inlang(programOf(
                "Int", "deep(3)",
                "def deep(n: Int): Int { let c := code\"n * 2\"\n"
                "let m := if n > 0 then deep(n - 1) else 0\nm + run(c) }"))),
            shown(Answer{CellValue{std::int64_t{12}}}));
}

// The stages name a cell that has links of its own by a handle.
TEST_F(VAgentInlangCodeTest, HeldGivesTheCellThatAHandleNames) {
  constexpr std::string_view source = R"(module t:code
import std:zigzag as zz
import std:opcode as vx
agent A {
  def main(): Str {
    let named := vx.cell(zz.make_cell("it"))
    let plain := zz.make_cell("plain")
    zz.text_of(vx.held(named)) ++ (zz.text_of(vx.held(plain)) | " only")
  }
}
)";
  EXPECT_EQ(shown(inlang(std::string{source})),
            shown(Answer{CellValue{std::string{"it only"}}}));
  EXPECT_EQ(shown(cpp(std::string{source})),
            shown(Answer{CellValue{std::string{"it only"}}}));
}

TEST_F(VAgentInlangCodeTest, RefusesWhatIsNoCode) {
  struct Case {
    std::string_view body;
    std::string_view why;
    std::string_view defs;
    bool cppTakesIt{false};
  };
  constexpr std::string_view kTakes = "def aa(c: Code<Int>): Int { splice c }";
  const Case cases[]                = {
      {"let k := 5\nsplice k",
       "7:8: 'splice' operand 'k' is not a statically-known fragment — a "
       "var-bound name, a field, a call result or an opaque Code parameter "
       "never is",
       ""},
      {"splice nothing",
       "6:8: 'splice' operand 'nothing' is not a statically-known fragment — "
       "it names no binding here",
       ""},
      {"splice 5",
       "6:8: 'splice' operand must name a fragment — a code\"…\" literal or a "
       "let-bound name",
       ""},
      {"let c := code\"5\"\nc := code\"6\"\nsplice c",
       "8:8: 'splice' operand 'c' is not a statically-known fragment — a "
       "var-bound name, a field, a call result or an opaque Code parameter "
       "never is",
       "", true},
      {"splice code\"n: Int | n\"",
       "6:1: splice passes 0 argument(s) to code with 1 parameter(s)", ""},
      {"splice code\"n: Int, n: Int | n\"(1, 2)",
       "6:8+1:9: duplicate code parameter 'n'", "", true},
      {"splice code\"1\" := 2",
       "6:1: 'splice' is never a place — assignment targets must be locals, "
       "fields or indexes",
       ""},
      {"let f := code\"c: Code<Int> | splice c\"\nrun(f, [code\"1\"])",
       "6:10: a Code-parameterized literal is splice-only — it may appear only "
       "as a splice or template actual, never in an evaluated position",
       ""},
      {"aa(code\"1\")",
       "9:29: recursive-template: expansion of 'aa' cycles back to itself — "
       "template cycles are refused, directly or transitively",
       "def aa(c: Code<Int>): Int { splice c + bb(c) }\n"
       "def bb(c: Code<Int>): Int { aa(c) }"},
      {"let x := 1\naa(x)",
       "7:4: argument 'c' of the call of 'aa' 'x' is not a statically-known "
       "fragment — a var-bound name, a field, a call result or an opaque Code "
       "parameter never is",
       kTakes},
      {"aa(code\"1\", 2)",
       "6:1: the call of 'aa' passes 2 argument(s) to code with 1 parameter(s)",
       kTakes},
      {"aa(code\"1\")",
       "8:1: 'return' is refused in a template body — inlined, it would exit "
       "the caller",
       "def aa(c: Code<Int>): Int { return splice c }"},
      // What is wrong in the text of a literal, as C++ says it.
      {"splice code\"1 +\"", "6:8+1:4: Syntax: expected an expression", ""},
      {"splice code\"1 2\"",
       "6:8+1:3: Syntax: unexpected input after a code body expression", ""},
      {"splice code\"n: Int n\"",
       "6:8+1:8: Syntax: expected '|' after the code parameter header", ""},
      {"splice code\"# 1\"",
       "6:8+1:1: Syntax: a '#' label in a code literal is '#' followed by an "
       "identifier",
       ""},
      {"splice code\"static 1\"",
       "6:8+1:1: Unsupported: 'static' is refused inside a code literal", ""},
      {"splice code\"\\\"abc\"",
       "6:8+1:1: Lexical: unterminated string literal", ""},
      {"splice code\"1 + splice code\\\"2 *\\\"\"",
       "6:8+1:12+1:4: Syntax: expected an expression", ""},
      // An error in code that was put in place is where the code is written.
      {"let x := 1\nlet c := code\"x + \\\"a\\\"\"\n"
       "if x > 0 then { let x := 2\nsplice c } else 0",
       "7:10+1:1: main: arithmetic requires numeric operands, got Int and Str",
       ""},
      {"splice code\"nothing + 1\"",
       "6:8+1:1: main: 'nothing' is neither its own nor a def", ""},
  };
  for (const auto &[body, why, defs, cppTakesIt] : cases) {
    SCOPED_TRACE(body);
    const auto source = programOf("Int", body, defs);
    EXPECT_EQ(shown(inlang(source)), why);
    EXPECT_EQ(cpp(source).has_value(), cppTakesIt);
  }
}

class VAgentInlangModuleTest
    : public VAgentInlangProgramTest,
      public testing::WithParamInterface<const char *> {};

/// The compiler's own modules go through the compiler whole.
class VAgentInlangCompilerSourceTest : public VAgentInlangModuleTest {};

TEST_P(VAgentInlangCompilerSourceTest, TheModuleCompiles) {
  const auto tree = treeOf(sourceOf(GetParam()));
  ASSERT_TRUE(tree);
  auto &ctx = driver.context();
  const auto image =
      compileInlangModule(ctx.arena, ctx.core, ctx.vm, *meta, *tree);
  ASSERT_TRUE(image) << joined(image.error());
  EXPECT_FALSE(image->methods.empty());
  auto builder = agentModule(ctx.core, *image);
  ASSERT_TRUE(builder) << builder.error().message;
  const auto built = builder->build();
  EXPECT_TRUE(built) << built.error().message;
}

INSTANTIATE_TEST_SUITE_P(Stdlib, VAgentInlangCompilerSourceTest,
                         testing::Values("ast", "lexer", "exprparse", "expand",
                                         "checker", "program",
                                         "steps"));

// The emitter that C++ compiled compiles its own source. What comes of that
// takes its place, compiles the source again, and must give the same code.
TEST_F(VAgentInlangProgramTest, TheEmitterItCompiledCompilesItToTheSameCode) {
  const auto tree = treeOf(sourceOf("expr_emitter"));
  ASSERT_TRUE(tree);
  const auto second = compile(*tree);
  ASSERT_TRUE(second.errors.empty()) << joined(second.errors);
  const auto wanted = codeOf(second);

  std::vector<std::pair<std::string, CellRef>> heads;
  for (const auto &def : second.defs) heads.emplace_back(def.name, def.head);
  auto &ctx = driver.context();
  installInlangStage(ctx.arena, ctx.core, "std:compiler:expr_emitter", heads);
  const auto third = compile(*tree);
  ASSERT_TRUE(third.errors.empty()) << joined(third.errors);
  const auto got = codeOf(third);
  ASSERT_EQ(got.size(), wanted.size());
  for (const auto &[name, code] : wanted) EXPECT_EQ(got.at(name), code) << name;
}

} // namespace
