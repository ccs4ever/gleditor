// The compiler written in VAgent compiles itself. C++ makes stage 1 of the
// compiler's sources, stage 1 makes stage 2 and stage 2 makes stage 3. A stage
// goes from one context to the next through stores, and only stage 1's context
// ever compiles with C++. Stages 2 and 3 must be the same modules.
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "common/xanadu/store.hpp"
#include "common/xanadu/vagent/staged_driver.hpp"
#include "common/xanadu/vortex/worker_context.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace {

using namespace xanadu::vagent;
using zigzag::Posward;
using zigzag::vortex::CellValue;
using zigzag::vortex::abi::ModuleId;

/// The compiler's sources, in the order that every stage takes them.
constexpr std::array<std::string_view, 7> kSources{
    "lexer",        "exprparse", "expand", "checker",
    "expr_emitter", "program",   "steps"};

std::string sourceOf(const std::string_view name) {
  std::ifstream file{
      std::format("apps/common/xanadu/vagent/stdlib/{}.vagent", name)};
  EXPECT_TRUE(file.is_open()) << name;
  return {std::istreambuf_iterator<char>{file}, {}};
}

/// A compiled module outside of any context.
struct Compiled {
  std::shared_ptr<xanadu::Store> store;
  ModuleId id;
  std::vector<std::string> defs;
};

using Outcome = std::expected<Compiled, std::vector<std::string>>;
using Stage   = std::map<std::string, Compiled, std::less<>>;

Outcome stored(StagedDriver &driver, const LoweredImage &image) {
  Compiled out{
      .store = std::make_shared<xanadu::Store>(), .id = {}, .defs = {}};
  const auto id = driver.storeModule(image, *out.store);
  if (!id) return std::unexpected(std::vector{id.error()});
  out.id = *id;
  for (const auto &[name, head] : image.methods) out.defs.push_back(name);
  std::ranges::sort(out.defs);
  return out;
}

Outcome withCpp(const std::string &source) {
  StagedDriver driver;
  if (const auto added = driver.addModule(source); !added)
    return std::unexpected(std::vector{added.error().front().detail});
  const auto &image = driver.modules().back().image;
  if (!image.stubbed.empty() || !image.unlowered.empty())
    return std::unexpected(std::vector<std::string>{"a def is missing"});
  return stored(driver, image);
}

/// Loads @p compiler into @p driver, a new one. A Store keeps a list of its
/// readers, so two threads may not read one at the same time.
void load(StagedDriver &driver, const Stage &compiler) {
  static std::mutex reading;
  const std::scoped_lock lock{reading};
  for (const auto &[name, module] : compiler) {
    const auto added = driver.addStored(*module.store);
    ASSERT_TRUE(added) << name << ": " << added.error();
    ASSERT_THAT(*added, testing::ElementsAre("std:compiler:" + name));
  }
}

/// Compiles @p source with the modules of @p compiler in a context that holds
/// nothing else.
Outcome with(const Stage &compiler, const std::string &source) {
  StagedDriver driver;
  load(driver, compiler);
  const auto image = driver.compileModule(source);
  // A stage that C++ compiles is found from here.
  auto &ctx = driver.context();
  EXPECT_FALSE(ctx.arena.linked(
      ctx.core.home(), ctx.core.findOrMintDimension("d.lineage"), Posward))
      << "C++ compiled a part of the compiler";
  if (!image) return std::unexpected(image.error());
  return stored(driver, *image);
}

/// Every source through @p compile, a few at a time. Fails the test, and leaves
/// the module out, where one is refused.
template <typename Compile> Stage stageBy(const Compile &compile) {
  std::vector<Outcome> made(kSources.size());
  std::atomic<std::size_t> next{0};
  {
    std::vector<std::jthread> workers;
    const auto count = std::clamp(std::thread::hardware_concurrency(), 1U, 4U);
    for (unsigned worker = 0; worker < count; ++worker)
      workers.emplace_back([&] {
        for (std::size_t at = 0; (at = next++) < kSources.size();)
          made[at] = compile(sourceOf(kSources[at]));
      });
  }
  Stage stage;
  for (std::size_t at = 0; at < kSources.size(); ++at) {
    EXPECT_TRUE(made[at]) << kSources[at] << ": "
                          << testing::PrintToString(made[at].error());
    if (made[at]) stage.emplace(kSources[at], *std::move(made[at]));
  }
  return stage;
}

class VAgentSelfCompileTest : public testing::Test {
protected:
  static void SetUpTestSuite() {
    first  = stageBy(withCpp);
    second = stageBy([](const auto &source) { return with(first, source); });
  }

  static void TearDownTestSuite() {
    first.clear();
    second.clear();
  }

  void SetUp() override {
    ASSERT_EQ(first.size(), kSources.size());
    ASSERT_EQ(second.size(), kSources.size());
  }

  static Stage first, second;
};

Stage VAgentSelfCompileTest::first, VAgentSelfCompileTest::second;

TEST_F(VAgentSelfCompileTest, StageTwoAndThreeHaveEqualModuleIds) {
  const auto third =
      stageBy([](const auto &source) { return with(second, source); });
  ASSERT_EQ(third.size(), kSources.size());
  for (const auto name : kSources) {
    SCOPED_TRACE(name);
    const auto &one   = first.find(name)->second,
               &two   = second.find(name)->second,
               &three = third.find(name)->second;
    EXPECT_EQ(three.id.hex(), two.id.hex());
    // C++ makes other code of the same defs.
    EXPECT_NE(two.id.hex(), one.id.hex());
    EXPECT_FALSE(two.defs.empty());
    EXPECT_EQ(two.defs, one.defs);
    EXPECT_EQ(three.defs, one.defs);
  }
}

constexpr std::string_view kSample = R"(module t:sample
import std:goal (tab, upto)
import std:zigzag as zz
import std:meta (run)

agent Sample {
  def sums(a: Int, b: Int): Int { (a + b) * 2 - a % 4 }
  def divided(a: Int, b: Int): Int { (a / b) | 99 }
  def above(a: Int): Int { if a > 5 then a else fail }
  def sizes(a: Int): Str { (if a > 5 then "big" else fail) | "small" }
  def word(s: Str): Str { s ? { tab(upto(",")) } }
  def of(s: Str): Int {
    match s with { "a" => 1
                   _ => 2 }
  }
  def either(s: Str): Int { if s == ("a" | "b") & s != "b" then 1 else 2 }
  def counted(): Str {
    let out := ""
    let i := 0
    while i < 3 do { i := i + 1
      out := out ++ int_to_str(i) }
    out
  }
  def even(n: Int): Int { if n == 0 then 1 else odd(n - 1) }
  def odd(n: Int): Int { if n == 0 then 0 else even(n - 1) }
  def listed(n: Int): Int {
    let xs := [n, if n > 0 then listed(n - 1) else 7, n * 2]
    match xs with { [a, ...rest] => a * 100 + rest[1]
                    _ => 0 }
  }
  def parted(n: Int): Int {
    let (a, b) := (n, n + 1)
    a * 1000 + b
  }
  def kept(s: Str): Str { zz.text_of(zz.make_cell(s)) }
  def summed(add: Code<Int>, n: Int): Int { splice add(splice add(n)) }
  def coded(n: Int): Int {
    let more := code"m: Int | m + n"
    let other := if n > 5 then code"m: Int | m" else more
    summed(more, 1) * 100 + run(other, [2])
  }
}
)";

TEST_F(VAgentSelfCompileTest, StagesOneAndTwoMakeTheSameOfASample) {
  const std::string source{kSample};
  const auto byFirst = with(first, source), bySecond = with(second, source);
  ASSERT_TRUE(byFirst) << testing::PrintToString(byFirst.error());
  ASSERT_TRUE(bySecond) << testing::PrintToString(bySecond.error());
  EXPECT_EQ(bySecond->id.hex(), byFirst->id.hex());

  const auto num = [](const std::int64_t n) { return CellValue{n}; };
  const auto str = [](std::string s) { return CellValue{std::move(s)}; };
  using Refusal  = StageInvoke::Refusal;
  struct Call {
    std::string_view name;
    std::vector<CellValue> arguments;
    std::optional<CellValue> want;
  };
  const Call calls[] = {
      {"sums", {num(7), num(1)}, num(13)},
      {"divided", {num(7), num(0)}, num(99)},
      {"divided", {num(7), num(2)}, num(3)},
      {"above", {num(1)}, std::nullopt},
      {"above", {num(7)}, num(7)},
      {"sizes", {num(1)}, str("small")},
      {"word", {str("ab,c")}, str("ab")},
      {"of", {str("a")}, num(1)},
      {"of", {str("b")}, num(2)},
      {"either", {str("a")}, num(1)},
      {"either", {str("b")}, num(2)},
      {"counted", {}, str("123")},
      {"even", {num(7)}, num(0)},
      {"listed", {num(1)}, num(100 + 7)},
      {"parted", {num(3)}, num(3004)},
      {"kept", {str("hi")}, str("hi")},
      {"coded", {num(3)}, num(705)},
      {"coded", {num(7)}, num(1502)},
  };
  for (const auto *const compiled : {&*byFirst, &*bySecond}) {
    StagedDriver driver;
    ASSERT_TRUE(driver.addStored(*compiled->store));
    for (const auto &[name, arguments, want] : calls) {
      const auto out = driver.invoke("t:sample", name, arguments);
      EXPECT_EQ(out.refusal, want ? Refusal::None : Refusal::SoftFail)
          << name << ": " << out.detail;
      EXPECT_EQ(out.result, want) << name;
    }
  }
}

// The stages that only an agent's variables, handlers, goals, beliefs and
// actions need.
TEST_F(VAgentSelfCompileTest, StagesOneAndTwoMakeTheSameAgent) {
  const std::string source = R"(module t:agent
event Go
event Pong { n: Int, s: Str }
predicate seen(key n: Int, s: Str)
question size(s: Str): Int
goal Kept(a: Int) maintain { holds believes seen(?n, "x") & n > a }
goal Done(a: Int, s: Str) achieve {
  succeed when a > 3
  drop when s == "no"
}
agent Sample {
  var k: Int := 3
  var b: Agent := none
  believe seen(1, "x")
  answer size(s: Str): Int { str_len(s) + k }
  plan restore for Kept { revise seen(a + 1, "x") }
  plan finish for Done {
    case (1, ?w) where w != "" => {
      k := ask self.size(w) within 3s else 0
      await Pong as p [p.n > a & p.ordinal >= 0] within 2s else { k := 1 }
    }
    default => { achieve Kept(a) else { k := 2 } }
  }
  on +seen(?n, ?s) where n > 1 { tell parent seen(n, s ++ "!")
    forget seen(1, "x") }
  on Initialize { adopt Done(k, "a") }
  def told(n: Int): Int { emit Pong{n: n * 2, s: "told"}
    n + 1 }
  on Go as g where (k > 0) {
    let x := told(k)
    let (y, _) := (g.ordinal, x)
    if x > y then { b := spawn Other() in inner
      k := x }
    else match k with { 1 => stop b
      _ => emit Pong{n: y, s: "y"} }
  }
  on Pong as p priority 2 { k := k + p.n
    consume }
}
agent Other { }
)";
  const auto byFirst = with(first, source), bySecond = with(second, source);
  ASSERT_TRUE(byFirst) << testing::PrintToString(byFirst.error());
  ASSERT_TRUE(bySecond) << testing::PrintToString(bySecond.error());
  EXPECT_EQ(bySecond->id.hex(), byFirst->id.hex());
}

TEST_F(VAgentSelfCompileTest, StagesOneAndTwoRefuseTheSame) {
  const std::pair<std::string_view, std::string_view> cases[] = {
      {R"(module t:misfits
agent A {
  def one(n: Int): Int { n }
  def few(): Int { one() }
  def wrong(): Int { one("x") }
  def unknown(): Int { nowhere(1) }
  def other(): Int { "text" }
}
)",
       "few: 'one' takes another number of arguments"},
      {"module m\nagent A { var n: Int := \"x\" }", "expected Int, got Str"},
      {"module m\nagent A { on T { } }", "unknown handled event 'T'"},
      {"module m\nagent A { }\nagent A { }", "a second agent 'A'"},
      {"module m\nevent T\nagent A { on T { while 1 > 0 do emit T{} } }",
       "an action inside a 'while'"},
      {"module m\ncapacity C { def f(): Int }\nagent A { }", "capacity 'C'"},
      {"module m\ngoal G() achieve { drop when 1 > 2 }\nagent A { }",
       "an achieve goal requires succeed when"},
      {"module m\npredicate p(a: Int)\nagent A { believe p(\"x\") }",
       "p: expected Int, got Str"},
      {"module m\nagent A { def f(): Int { 1.5 } }", "f: "},
      {"module m\nagent A { def f(n: Int): Int { splice n } }",
       "'splice' operand 'n' is not a statically-known fragment"},
      {"module m\nagent A { def f(): Int { (1 + } }", ""},
      {"module m\nagent A { def f(): Int { 1 ", ""},
      {"module m\nagent A { def f(): Str { \"open } }", ""},
  };
  for (const auto &[text, why] : cases) {
    SCOPED_TRACE(text);
    const std::string source{text};
    const auto one = with(first, source), two = with(second, source);
    ASSERT_FALSE(one);
    ASSERT_FALSE(two);
    EXPECT_FALSE(one.error().empty());
    EXPECT_EQ(two.error(), one.error());
    EXPECT_THAT(testing::PrintToString(one.error()),
                testing::HasSubstr(std::string{why}));
  }
}

// The control: with one rule of the emitter changed, the next compiler still
// has the old code for it, and the one after has the new code. So it is the
// loaded modules that compile. Only the emitter makes code, so it is the one
// module compiled again.
TEST_F(VAgentSelfCompileTest, AChangedRuleShowsOneStageLater) {
  std::string source             = sourceOf("expr_emitter");
  constexpr std::string_view old = R"(  def jump(there: Cell): Cell {
    let o := vx.mint("Jump")
    vx.input(o, there)
    o
  })";
  // Each jump now goes through an instruction that does nothing.
  constexpr std::string_view changed = R"(  def jump(there: Cell): Cell {
    let o := vx.mint("Jump")
    let pass := vx.mint("Nop")
    vx.next(pass, there)
    vx.input(o, pass)
    o
  })";
  const auto at                      = source.find(old);
  ASSERT_NE(at, std::string::npos);
  source.replace(at, old.size(), changed);

  auto compiler = second;
  std::vector<std::string> ids;
  for (int turn = 0; turn < 3; ++turn) {
    auto next = with(compiler, source);
    ASSERT_TRUE(next) << turn << testing::PrintToString(next.error());
    ids.push_back(next->id.hex());
    compiler.find("expr_emitter")->second = *std::move(next);
  }
  EXPECT_NE(ids[0], second.find("expr_emitter")->second.id.hex());
  EXPECT_NE(ids[1], ids[0]);
  EXPECT_EQ(ids[2], ids[1]);
}

} // namespace
