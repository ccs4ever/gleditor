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
#include <variant>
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

/// What a source is to come to, but for a value: any success, or a failure.
struct Holds {};
struct Fails {};

struct Case {
  std::string source, result;
  std::variant<CellValue, Holds, Fails> want;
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
    const auto added = driver.addModule(
        std::format("module {}\nimport std:zigzag as zz\nimport std:goal (tab, "
                    "move, match, many, upto, any, find, pos, subject)\n"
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

  /// Both compilers' code for each source gives what the case wants.
  void expectBoth(const std::vector<Argument> &arguments,
                  const std::vector<Case> &cases) {
    for (const auto &[source, result, want] : cases) {
      SCOPED_TRACE(source);
      const Row row{.source = source, .result = result, .arguments = arguments};
      const auto check = [&](const Answer &got, const char *const who) {
        const auto *const value = std::get_if<CellValue>(&want);
        const bool fails        = std::holds_alternative<Fails>(want);
        EXPECT_EQ(got.kind, fails ? Answer::Kind::Failed : Answer::Kind::Value)
            << who << ": " << testing::PrintToString(got);
        if (value != nullptr) EXPECT_EQ(got.value, *value) << who;
      };
      check(throughCpp(row), "C++");
      check(throughVAgent(row, true), "VAgent");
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
      {"\"\\u{4A}\\u{7D}\\u{2f}\"", "Str", {}},
      {"s ? { tab(upto(\",\")) }", "Str", {{"s", "Str", std::string{"ab,c"}}}},
      {"match s with { \"a\" => 1\n _ => 2 }",
       "Int",
       {{"s", "Str", std::string{"a"}}}},
      {"zz.text_of(zz.make_cell(\"hi\"))", "Str", {}},
      {"if s == (\"a\" | \"b\") then 1 else 2",
       "Int",
       {{"s", "Str", std::string{"b"}}}},
      {"if s == (\"a\" | \"b\") & s != \"b\" then 1 else 2",
       "Int",
       {{"s", "Str", std::string{"b"}}}},
      {"if (a > 1 & b > 1) | a == 7 then a else b",
       "Int",
       {{"a", "Int", seven}, {"b", "Int", one}}},
      {"{ let x := a\n a := a + 1\n x * 10 + a }", "Int", {{"a", "Int", one}}},
      {"{ let out := \"\"\n let i := 0\n while i < 3 do { i := i + 1\n "
       "out := out ++ int_to_str(i) }\n out }",
       "Str",
       {}},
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
      {"static (1 + 2)", "Int", {}, Covered::OnlyCpp},
      {"0x1f", "Int", {}, Covered::OnlyCpp},
      {"1_000", "Int", {}, Covered::OnlyCpp},
      {"{ let s := 0\n for x in [1, 2] do { s := s + x }\n s }",
       "Int",
       {},
       Covered::OnlyCpp},
  });
}

const std::vector<Argument> kNumbers8{{"x", "Int", std::int64_t{5}},
                                      {"y", "Int", std::int64_t{8}},
                                      {"z", "Int", zero}};
const std::vector<Argument> kNumbers10{{"x", "Int", std::int64_t{5}},
                                       {"y", "Int", std::int64_t{10}},
                                       {"z", "Int", zero}};
const std::vector<Argument> kSubjects{{"sh", "Str", std::string{"hello world"}},
                                      {"st", "Str", std::string{"left\tright"}},
                                      {"sn", "Str", std::string{"plain"}},
                                      {"sk", "Str", std::string{"key:value"}},
                                      {"sa", "Str", std::string{"a123"}},
                                      {"se", "Str", std::string{}},
                                      {"sx", "Str", std::string{"xyz"}}};

TEST_F(VAgentInlangParityTest, BuiltinsAndArithmetic) {
  expectBoth(kNumbers8,
             {
                 {"1 + 2", "Int", std::int64_t{3}},
                 {"x + y", "Int", std::int64_t{13}},
                 {"-x", "Int", std::int64_t{-5}},
                 {"abs(3 - 10)", "Int", std::int64_t{7}},
                 {"str_len(\"hello\")", "Int", std::int64_t{5}},
                 {"str_to_int(\"42\")", "Int", std::int64_t{42}},
                 {"int_to_str(42)", "Str", std::string{"42"}},
                 {"trim(\"  hi  \")", "Str", std::string{"hi"}},
                 {"to_lower(\"AbC\")", "Str", std::string{"abc"}},
                 {"to_upper(\"aBc\")", "Str", std::string{"ABC"}},
                 {"byte_at(\"abc\", 2)", "Int", std::int64_t{99}},
                 {"byte_at(\"abc\", 0)", "Int", std::int64_t{97}},
                 {"clamp(5, 1, 3)", "Int", std::int64_t{3}},
                 {"str_slice(\"hello\", 1, 3)", "Str", std::string{"el"}},
                 {"str_slice(\"hello\", 0, 1)", "Str", std::string{"h"}},
                 {"str_slice(\"hello\", 0, 5)", "Str", std::string{"hello"}},
                 {"min(abs(x), y)", "Int", std::int64_t{5}},
                 {"clamp(x, 0, abs(y - 20))", "Int", std::int64_t{5}},
                 {"str_len(to_upper(\"ab\"))", "Int", std::int64_t{2}},
                 {"(x > 9 | y) + 1", "Int", std::int64_t{9}},
                 {"(x > 3 | y) + 1", "Int", std::int64_t{4}},
                 {"(x > 3 & y) + 1", "Int", std::int64_t{9}},
                 {"if not (x > 9) then { x + 1 } else { x * 2 }", "Int",
                  std::int64_t{6}},
                 {"if x > 3 & y > 9 then { x + 1 } else { x * 2 }", "Int",
                  std::int64_t{10}},
                 {"if x > 9 | y > 3 then { x + 1 } else { x * 2 }", "Int",
                  std::int64_t{6}},
                 {"1.5 + 2.5", "Float", 4.0},
                 {"2.5 * 4.0", "Float", 10.0},
                 {"(1.5 + 2.5) * 2.0", "Float", 8.0},
                 {"1_000.5 - 0.5", "Float", 1000.0},
                 {"{ let xs := 1..3\n xs[2] + xs[3] }", "Int", std::int64_t{5}},
                 {"{ let xs := 1 to 5 by 2\n xs[3] }", "Int", std::int64_t{5}},
                 {"{ let xs := (x - 4)..(x + 1)\n xs[1] * 10 + xs[6] }", "Int",
                  std::int64_t{16}},
             });
}

TEST_F(VAgentInlangParityTest, ConditionsBlocksAndAlternatives) {
  expectBoth(
      kNumbers10,
      {
          {"{ 1 + 2 }", "Int", std::int64_t{3}},
          {"{ 1 + 2; 3 * 4; x + 1 }", "Int", std::int64_t{6}},
          {"{ 1 + 1; x * 2 }", "Int", std::int64_t{10}},
          {"{ { 1 + 1; 2 + 2 }; x * 2 }", "Int", std::int64_t{10}},
          {"{ let y := 10; x + 1 }", "Int", std::int64_t{6}},
          {"if x > 3 then { x + 10 } else { x * 2 }", "Int", std::int64_t{15}},
          {"if x > 9 then { x + 10 } else { x * 2 }", "Int", std::int64_t{10}},
          {"if x > 3 then 10 else 20", "Int", std::int64_t{10}},
          {"if x > 9 then 10 else 20", "Int", std::int64_t{20}},
          {"if x > 3 then x + 1 else 20", "Int", std::int64_t{6}},
          {"if x > 9 then 10 else x * 2", "Int", std::int64_t{10}},
          {"{ x + 1; if x > 1 then 10 else 20; x * 2 }", "Int",
           std::int64_t{10}},
          {"if 0 then { x + 1 } else { x * 2 }", "Int", std::int64_t{6}},
          {"if 1 then { x + 1 } else { x * 2 }", "Int", std::int64_t{6}},
          {"if x then { x + 1 } else { x * 2 }", "Int", std::int64_t{6}},
          {"if not (x > 3) then { x + 1 } else { x * 2 }", "Int",
           std::int64_t{10}},
          {"if not (x > 9) then { x + 1 } else { x * 2 }", "Int",
           std::int64_t{6}},
          {"if not 0 then { x + 1 } else { x * 2 }", "Int", std::int64_t{10}},
          {"if not 1 then { x + 1 } else { x * 2 }", "Int", std::int64_t{10}},
          {"x | 7", "Int", std::int64_t{5}},
          {"5 | 7", "Int", std::int64_t{5}},
          {"7 | x", "Int", std::int64_t{7}},
          {"x | y", "Int", std::int64_t{5}},
          {"x + 1 | y * 2", "Int", std::int64_t{6}},
          {"2 * 3 | x", "Int", std::int64_t{6}},
          {"x + 1 | 99", "Int", std::int64_t{6}},
          {"(x | 7) + 1", "Int", std::int64_t{6}},
          {"(if x > 3 then 10 else 20) * 2", "Int", std::int64_t{20}},
          {"(x & y) + 1", "Int", std::int64_t{11}},
          {"if x > 3 then (if y > 20 then 1 else 2) else 3", "Int",
           std::int64_t{2}},
          {"if x > 3 then x > 9 | 4 else 0", "Int", std::int64_t{4}},
          {"x > 9 | x", "Int", std::int64_t{5}},
          {"x | y | 3", "Int", std::int64_t{5}},
          {"x > 9 | y > 20 | 9", "Int", std::int64_t{9}},
          {"(x > 9 | 7) + 1", "Int", std::int64_t{8}},
          {"(x > 9 & 3) | 4", "Int", std::int64_t{4}},
          {"(x | y) > 7", "Int", std::int64_t{7}},
          {"str_to_int(\"abc\") | 7", "Int", std::int64_t{7}},
          {"str_to_int(\"abc\") | x * 2", "Int", std::int64_t{10}},
          {"str_to_int(\"12\") | 7", "Int", std::int64_t{12}},
          {"x + 1 & y", "Int", std::int64_t{10}},
          {"x & y * 2", "Int", std::int64_t{20}},
          {"x + 1 & y * 2", "Int", std::int64_t{20}},
          {"(x + 1) & (y - 3)", "Int", std::int64_t{7}},
          {"7 & x + 1", "Int", std::int64_t{6}},
          {"if z == 0 then 10 else 20", "Int", std::int64_t{10}},
          {"if x == 0 then 10 else 20", "Int", std::int64_t{20}},
          {"if (x > 3) & (z == 0) then 10 else 20", "Int", std::int64_t{10}},
          {"if (x > 3) & (z == 1) then 10 else 20", "Int", std::int64_t{20}},
          {"if (x > 9) | (z == 0) then 10 else 20", "Int", std::int64_t{10}},
          {"if (x > 9) | (z == 1) then 10 else 20", "Int", std::int64_t{20}},
          {"((x == 5) & 10) | 20", "Int", std::int64_t{10}},
          {"((x == 9) & 10) | 20", "Int", std::int64_t{20}},
          {"(x == 9) | (x == 5)", "Int", std::int64_t{5}},
          {"(x < 3 & 10) | (x < 10 & 20) | 30", "Int", std::int64_t{20}},
          {"if (x > 3 & y < 20) then (if z == 0 | x == 9 then 100 else 200) "
           "else 300",
           "Int", std::int64_t{100}},
          {"if (x > 9 | y > 20) then 100 else (if not (x == 5) then 200 else "
           "300)",
           "Int", std::int64_t{300}},
          {"if (if x > 3 then y == 10 else z == 0) then 42 else 99", "Int",
           std::int64_t{42}},
          {"if (if x > 9 then y == 10 else z == 1) then 42 else 99", "Int",
           std::int64_t{99}},
      });
}

TEST_F(VAgentInlangParityTest, ComparisonsAndNegation) {
  expectBoth(kNumbers8,
             {
                 {"x == 5", "Int", std::int64_t{5}},
                 {"z == 0", "Int", std::int64_t{0}},
                 {"x != 6", "Int", std::int64_t{6}},
                 {"(x + y) < 20", "Int", std::int64_t{20}},
                 {"x <= 5", "Int", std::int64_t{5}},
                 {"y > x", "Int", std::int64_t{5}},
                 {"x >= 5", "Int", std::int64_t{5}},
                 {"\"ab\" == \"ab\"", "Str", std::string{"ab"}},
                 {"\"ab\" != \"cd\"", "Str", std::string{"cd"}},
                 {"x == 6", "Int", Fails{}},
                 {"x != 5", "Int", Fails{}},
                 {"y < x", "Int", Fails{}},
                 {"y <= x", "Int", Fails{}},
                 {"x > y", "Int", Fails{}},
                 {"x >= y", "Int", Fails{}},
                 {"\"ab\" == \"cd\"", "Str", Fails{}},
                 {"not (x == 5)", "()", Fails{}},
                 {"not (x == 6)", "()", Holds{}},
                 {"not (x != 5)", "()", Holds{}},
                 {"not (x != 6)", "()", Fails{}},
                 {"not (x < 5)", "()", Holds{}},
                 {"not (x <= 5)", "()", Fails{}},
                 {"not (x > 5)", "()", Holds{}},
                 {"not (x >= 5)", "()", Fails{}},
                 {"not (z == 0)", "()", Fails{}},
                 {"not (x == 0)", "()", Holds{}},
                 {"not (x == 5) & 10", "Int", Fails{}},
                 {"not (x == 6) & 10", "Int", std::int64_t{10}},
                 {"(not (x == 5) & 10) | 20", "Int", std::int64_t{20}},
                 {"(not (x == 6) & 10) | 20", "Int", std::int64_t{10}},
                 {"not ((x > 3) & (y > 20))", "()", Holds{}},
                 {"not ((x > 3) & (z == 0))", "()", Fails{}},
                 {"not (not (x > 3))", "()", Holds{}},
                 {"not (not (x > 9))", "()", Fails{}},
                 {"not x", "()", Fails{}},
             });
}

TEST_F(VAgentInlangParityTest, Scans) {
  expectBoth(
      kSubjects,
      {
          {"sh ? match(\"hello\")", "Int", std::int64_t{6}},
          {"sh ? match(\"world\")", "Int", Fails{}},
          {"sh ? move(5)", "Str", std::string{"hello"}},
          {"sh ? move(99)", "Str", Fails{}},
          {"sh ? tab(6)", "Str", std::string{"hello"}},
          {"sh ? tab(99)", "Str", Fails{}},
          {"st ? (tab(upto(\"\\t\")) | \"\")", "Str", std::string{"left"}},
          {"sn ? (tab(upto(\"\\t\")) | \"\")", "Str", std::string{""}},
          {"sa ? (tab(any(\"abc\")) ++ tab(many(\"0123456789\")))", "Str",
           std::string{"a123"}},
          {"sn ? (tab(any(\"abc\")) ++ tab(many(\"0123456789\")))", "Str",
           Fails{}},
          {"sa ? (any(\"abc\") & many(\"a123\"))", "Int", std::int64_t{5}},
          {"sk ? find(\":\")", "Int", std::int64_t{4}},
          {"sn ? find(\":\")", "Int", Fails{}},
          {"sk ? (move(2) & pos())", "Int", std::int64_t{3}},
          {"sk ? subject()", "Str", std::string{"key:value"}},
          {"se ? subject()", "Str", std::string{""}},
          {"sk ? (tab(upto(\":\")) & move(1) & tab(0))", "Str",
           std::string{"value"}},
          {"sk ? (tab(upto(\":\")) & (sx ? match(\"xy\")) & move(1) & tab(0))",
           "Str", std::string{"value"}},
          {"sk ? (tab(upto(\":\")) & (sn ? match(\"xy\")) & move(1) & tab(0))",
           "Str", Fails{}},
          {"if (sh ? match(\"hello\")) then 10 else 20", "Int",
           std::int64_t{10}},
          {"if (sn ? match(\"hello\")) then 10 else 20", "Int",
           std::int64_t{20}},
          {"if (sn ? (tab(upto(\"\\t\")) | \"\")) then 10 else 20", "Int",
           std::int64_t{10}},
          {"if (se ? subject()) then 10 else 20", "Int", std::int64_t{10}},
          {"(sn ? match(\"hello\")) | 99", "Int", std::int64_t{99}},
          {"(sh ? match(\"hello\")) | 99", "Int", std::int64_t{6}},
      });
}

} // namespace
