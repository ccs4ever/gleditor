// The two VAgent compilers over the same sources: the C++ one, and the passes
// written in VAgent (lexer, exprparse, checker, expr_emitter). Whatever both
// compile must behave the same.
#include <gtest/gtest.h>

#include <cstdint>
#include <format>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "common/xanadu/vagent/frontend.hpp"
#include "common/xanadu/vagent/inlang_checker.hpp"
#include "common/xanadu/vagent/inlang_emitter.hpp"
#include "common/xanadu/vagent/inlang_parser.hpp"
#include "common/xanadu/vagent/meta.hpp"
#include "common/xanadu/vagent/staged_driver.hpp"
#include "common/xanadu/vortex/worker_context.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace {

using namespace xanadu::vagent;
using zigzag::CellRef;
using zigzag::Posward;

/// Who gives an answer: both, only the C++ compiler (the VAgent one refuses
/// it by name, a gap to close), or neither.
enum class Covered { Both, OnlyCpp, Neither };

struct Argument {
  std::string name, type;
  CellValue value;
};

struct Row {
  std::string source, result;
  std::vector<Argument> arguments;
  Covered covered{Covered::Both};
};

/// What compiling and running came to.
struct Answer {
  enum class Kind { Refused, Failed, Value } kind{Kind::Refused};
  CellValue value;
  std::string why;

  friend bool operator==(const Answer &a, const Answer &b) {
    return a.kind == b.kind && (a.kind != Kind::Value || a.value == b.value);
  }
  friend void PrintTo(const Answer &answer, std::ostream *out) {
    *out << (answer.kind == Kind::Refused ? "refused: " + answer.why
             : answer.kind == Kind::Failed
                 ? std::string{"failed"}
                 : testing::PrintToString(answer.value));
  }
};

Answer refused(std::string why) {
  return {.kind = Answer::Kind::Refused, .value = {}, .why = std::move(why)};
}

class VAgentInlangParityTest : public testing::Test {
protected:
  void SetUp() override {
    for (const std::string_view name : {"ast", "lexer", "exprparse"}) {
      const auto source = loadStdlibSource(name);
      ASSERT_FALSE(source.empty()) << name;
      ASSERT_TRUE(driver.addModule(source)) << name;
    }
    auto &ctx        = driver.context();
    const auto agent = ctx.arena.makeCell("parity");
    auto binds = mintMetaBindSet(ctx.arena, ctx.core, ctx.core.home(), agent);
    ASSERT_TRUE(binds);
    meta.emplace(ctx.core, ctx.vm, *binds);
  }

  static std::string loadStdlibSource(std::string_view name) {
    std::ifstream file{
        std::format("apps/common/xanadu/vagent/stdlib/{}.vagent", name)};
    return {std::istreambuf_iterator<char>{file}, {}};
  }

  static std::vector<CellValue> valuesOf(const Row &row) {
    std::vector<CellValue> out;
    for (const auto &argument : row.arguments) out.push_back(argument.value);
    return out;
  }

  Answer throughCpp(const Row &row) {
    std::string parameters;
    for (const auto &argument : row.arguments)
      parameters += std::format("{}{}: {}", parameters.empty() ? "" : ", ",
                                argument.name, argument.type);
    const auto name  = std::format("t:row{}", ++made);
    const auto added = driver.addModule(std::format(
        "module {}\nimport std:zigzag as zz\nimport std:goal (tab, upto)\n"
        "agent A {{ def f({}): {} {{ {} }} }}\n",
        name, parameters, row.result, row.source));
    if (!added) return refused(formatDiagnostic(added.error().front()));
    const auto &image = driver.modules().back().image;
    if (!image.stubbed.empty() || !image.unlowered.empty())
      return refused("at lowering");
    const auto out = driver.invoke(name, "f", valuesOf(row));
    if (out.refusal == StageInvoke::Refusal::SoftFail)
      return {.kind = Answer::Kind::Failed, .value = {}, .why = {}};
    if (out.refusal != StageInvoke::Refusal::None || !out.result)
      return refused(out.detail);
    return {.kind = Answer::Kind::Value, .value = *out.result, .why = {}};
  }

  Answer throughVAgent(const Row &row, const bool checked) {
    auto &ctx         = driver.context();
    const auto &dims  = ctx.core.dims();
    const auto tokens = driver.lexAll(row.source);
    if (!tokens) return refused(tokens.error().detail);
    const auto root = driver.exprCells(*tokens);
    if (!root) return refused(root.error());
    std::optional<CellRef> parameters, last;
    for (const auto &argument : row.arguments) {
      const auto cell = ctx.arena.makeCell(argument.name);
      zigzag::expectWritten(ctx.arena.link(cell, dims.values, Posward,
                                           ctx.arena.makeCell(argument.type)));
      if (last)
        zigzag::expectWritten(ctx.arena.link(*last, dims.step, Posward, cell));
      else
        parameters = cell;
      last = cell;
    }
    if (checked) {
      const auto held = runInlangChecker(ctx.arena, ctx.core, ctx.vm, *meta,
                                         *root, parameters, true);
      if (!held.ok) return refused(held.error);
      // An open fragment is what a code literal may be, and no def's body.
      if (!held.closed) return refused("it reads a name that nothing binds");
    }
    const auto emitted =
        runInlangEmitter(ctx.arena, ctx.core, ctx.vm, *meta,
                         std::format("parity:{}", ++made), *root, parameters);
    if (!emitted.ok || !emitted.head) return refused(emitted.error);
    std::ignore    = meta->drainPendingRegisters();
    const auto out = meta->runFragment(*emitted.head, valuesOf(row));
    if (out.refusal != MetaRunOutcome::Refusal::None)
      return refused(out.detail);
    if (!out.produced || !out.result)
      return {.kind = Answer::Kind::Failed, .value = {}, .why = {}};
    return {.kind = Answer::Kind::Value, .value = *out.result, .why = {}};
  }

  void expectSame(const std::vector<Row> &rows) {
    for (const auto &row : rows) {
      SCOPED_TRACE(row.source);
      const auto cpp = throughCpp(row);
      EXPECT_EQ(cpp.kind == Answer::Kind::Refused,
                row.covered == Covered::Neither)
          << testing::PrintToString(cpp);
      for (const bool checked : {true, false}) {
        const auto self = throughVAgent(row, checked);
        if (row.covered == Covered::Both)
          EXPECT_EQ(self, cpp) << (checked ? "checked" : "unchecked");
        else
          EXPECT_EQ(self.kind, Answer::Kind::Refused)
              << (checked ? "checked: " : "unchecked: ")
              << testing::PrintToString(self);
      }
    }
  }

  StagedDriver driver;
  std::optional<MetaRuntime> meta;
  int made{};
};

const CellValue one{std::int64_t{1}}, seven{std::int64_t{7}},
    zero{std::int64_t{0}};

TEST_F(VAgentInlangParityTest, SameAnswerOrBothRefuse) {
  expectSame({
      {"(a + b) * 2", "Int", {{"a", "Int", seven}, {"b", "Int", one}}},
      {"(a % b) | 99", "Int", {{"a", "Int", seven}, {"b", "Int", zero}}},
      {"(a / b) | 99", "Int", {{"a", "Int", seven}, {"b", "Int", zero}}},
      {"a / b", "Int", {{"a", "Int", seven}, {"b", "Int", zero}}},
      {"if x > 5 then x else fail", "Int", {{"x", "Int", one}}},
      {"if x > 5 then x else fail", "Int", {{"x", "Int", seven}}},
      {"(if x > 5 then \"big\" else fail) | \"small\"",
       "Str",
       {{"x", "Int", one}}},
      {"a / 2 + a % 4", "Int", {{"a", "Int", seven}}},
      {"\"\\u{41}\\u{7a}\\n\"", "Str", {}},
      {"s ? { tab(upto(\",\")) }", "Str", {{"s", "Str", std::string{"ab,c"}}}},
      {"match s with { \"a\" => 1\n _ => 2 }",
       "Int",
       {{"s", "Str", std::string{"a"}}}},
  });
}

TEST_F(VAgentInlangParityTest, AListOrTupleIsAValueOfItsOwn) {
  expectSame({
      {"{ let i := 0\n let first := [9]\n let cur := [9]\n while i < 2 do { "
       "cur := [i]\n if i == 0 then first := cur\n i := i + 1 }\n first[1] }",
       "Int",
       {}},
      {"{ let (a, b) := (1, 2)\n a + b }", "Int", {}},
      {"{ let (a, (b, c)) := (1, (\"x\", \"y\"))\n b ++ c }", "Str", {}},
      {"{ let xs := [10, 20]\n xs[2] }", "Int", {}},
  });
}

TEST_F(VAgentInlangParityTest, WhatOneCompilerLacksItRefuses) {
  expectSame({
      {"foo(3, 4)", "Int", {}, Covered::Neither},
      {"y", "Str", {}, Covered::Neither},
      {"{ y := 5\n 1 }", "Int", {}, Covered::Neither},
      {"!s", "Str", {{"s", "Str", std::string{"a"}}}, Covered::Neither},
      {"9223372036854775808", "Int", {}, Covered::Neither},
      {"{ let xs := [1, 2]\n xs[1] := 5\n xs[1] }",
       "Int",
       {},
       Covered::Neither},
      {"2s", "Duration", {}, Covered::Neither},
      {"zz.text_of(zz.make_cell(\"hi\"))", "Str", {}, Covered::OnlyCpp},
      {"0x1f", "Int", {}, Covered::OnlyCpp},
      {"1_000", "Int", {}, Covered::OnlyCpp},
      {"{ let s := 0\n for x in [1, 2] do { s := s + x }\n s }",
       "Int",
       {},
       Covered::OnlyCpp},
  });
}

} // namespace
