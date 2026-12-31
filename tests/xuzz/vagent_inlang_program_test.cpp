// Whole programs through the compiler written in VAgent: its front end
// (StagedDriver::programCells), checker and emitter. The compiler's own
// modules are among them.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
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
  var seen: Int := 0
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
                         testing::Values("ast", "lexer", "exprparse", "checker",
                                         "program"));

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
