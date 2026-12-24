/**
 * @file vlace_vlog_bridge_test.cpp
 * @brief One compound value shape across frontends (OAF-23 step 5): a VLACE
 *        value rebuilt as the Vlog term Vprolog, Vicon and VAgent beliefs
 *        share, a Vlog term rebuilt as a VLACE value, the round trip, and the
 *        values that have no counterpart.
 */
#include <gtest/gtest.h>

#include <array>
#include <string>
#include <string_view>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/vlace/compiler.hpp"
#include "common/xanadu/vlace/parser.hpp"
#include "common/xanadu/zigzag/vlog.hpp"

namespace xanadu::vlace {
namespace {

using test_support::AbiFixture;
using zigzag::CellRef;

struct Bridge : AbiFixture {
  Bridge() {
    runtime->enableExtension(std::string{zigzag::vortex::kTailCallExtension});
    runtime->enableExtension(std::string{zigzag::vortex::kLazyExtension});
  }
  Compiler compiler{core, vm};

  ValuePtr eval(const std::string_view source) {
    Parser parser(source);
    const auto prog = parser.parseProgram();
    EXPECT_TRUE(prog) << prog.error().detail;
    const auto value = compiler.evaluateProgram(*prog);
    EXPECT_TRUE(value) << value.error().detail;
    return *value;
  }

  /// @p term written as Vlog reads it: `f(a, b)`, `[a, b]`, numbers and atoms
  /// as they are.
  std::string vlogText(const CellRef term) {
    auto vlog          = core.vlog();
    const CellRef cell = vlog.deref(term);
    const auto args    = vlog.argumentsOf(cell);
    if (args.empty()) {
      const auto content = core.render(cell);
      if (!content) return "?";
      if (const auto *i = std::get_if<std::int64_t>(&*content))
        return std::to_string(*i);
      if (const auto *s = std::get_if<std::string>(&*content)) return *s;
      return "?";
    }
    const std::string functor = arena.textOf(cell);
    if (functor == "." && args.size() == 2) {
      std::string out = "[" + vlogText(args[0]);
      CellRef tail    = vlog.deref(args[1]);
      while (true) {
        const auto rest = vlog.argumentsOf(tail);
        if (arena.textOf(tail) != "." || rest.size() != 2) break;
        out += ", " + vlogText(rest[0]);
        tail = vlog.deref(rest[1]);
      }
      return out +
             (arena.textOf(tail) == "[]" ? "]" : "|" + vlogText(tail) + "]");
    }
    std::string out = functor + "(";
    for (std::size_t i = 0; i < args.size(); ++i)
      out += (i == 0 ? "" : ", ") + vlogText(args[i]);
    return out + ")";
  }

  std::string toVlog(const std::string_view source) {
    const auto term = compiler.toVlogTerm(eval(source));
    return term ? vlogText(*term) : "ERR:" + term.error().detail;
  }
};

constexpr std::string_view kShapes = "data Shape = Circle Int | Square Int;\n"
                                     "data Pair = Pair Shape [Int];\n";

TEST(VlaceVlogBridgeTest, AConstructorIsATermWithItsFieldsAsArguments) {
  Bridge f;
  EXPECT_EQ(f.toVlog(std::string{kShapes} + "Circle 3"), "Circle(3)");
  EXPECT_EQ(f.toVlog(std::string{kShapes} + "Pair (Square 2) [1, 2]"),
            "Pair(Square(2), [1, 2])");
}

TEST(VlaceVlogBridgeTest, AListBoolAndScalarsTakeVlogsOwnShape) {
  Bridge f;
  EXPECT_EQ(f.toVlog("[1, 2, 3]"), "[1, 2, 3]");
  EXPECT_EQ(f.toVlog("[]"), "[]");
  EXPECT_EQ(f.toVlog("True"), "true");
  EXPECT_EQ(f.toVlog("\"hi\""), "hi");
  EXPECT_EQ(f.toVlog("42"), "42");
}

TEST(VlaceVlogBridgeTest, ALazyFieldIsForcedOnTheWay) {
  Bridge f;
  EXPECT_EQ(f.toVlog(std::string{kShapes} + "f x = x * 2;\nCircle (f 21)"),
            "Circle(42)");
}

TEST(VlaceVlogBridgeTest, TheTermUnifiesWithAVlogPattern) {
  Bridge f;
  const auto term =
      f.compiler.toVlogTerm(f.eval(std::string{kShapes} + "Circle 7"));
  ASSERT_TRUE(term) << term.error().detail;
  auto vlog            = f.core.vlog();
  const CellRef radius = vlog.makeVar();
  const CellRef shape  = vlog.makeTerm("Circle", {radius});
  ASSERT_TRUE(vlog.unify(*term, shape));
  EXPECT_EQ(f.vlogText(radius), "7");
}

TEST(VlaceVlogBridgeTest, AVlogTermIsAVlaceValue) {
  Bridge f;
  auto vlog            = f.core.vlog();
  const std::array one = {f.arena.makeScalarCell(std::int64_t{1})};
  const CellRef nil    = f.arena.makeCell("[]");
  const CellRef list   = vlog.makeTerm(
      ".",
      {f.arena.makeScalarCell(std::int64_t{1}),
         vlog.makeTerm(".", {f.arena.makeScalarCell(std::int64_t{2}), nil})});
  const CellRef term =
      vlog.makeTerm("Point", {one[0], list, f.arena.makeCell("true")});
  const auto value = f.compiler.fromVlogTerm(term);
  ASSERT_TRUE(value) << value.error().detail;
  EXPECT_EQ((*value)->kind, Value::Kind::Ctor);
  EXPECT_EQ((*value)->tag, "Point");
  EXPECT_EQ(f.compiler.render(*value), "Point 1 [1, 2] True");
}

TEST(VlaceVlogBridgeTest, ABoundVariableIsFollowed) {
  Bridge f;
  auto vlog         = f.core.vlog();
  const CellRef x   = vlog.makeVar();
  const CellRef box = vlog.makeTerm("Some", {x});
  ASSERT_TRUE(vlog.unify(x, f.arena.makeScalarCell(std::int64_t{5})));
  const auto value = f.compiler.fromVlogTerm(box);
  ASSERT_TRUE(value) << value.error().detail;
  EXPECT_EQ(f.compiler.render(*value), "Some 5");
}

TEST(VlaceVlogBridgeTest, AValueSurvivesTheRoundTrip) {
  Bridge f;
  const auto source = std::string{kShapes} + "Pair (Circle 1) [3, 4]";
  const auto value  = f.eval(source);
  const auto term   = f.compiler.toVlogTerm(value);
  ASSERT_TRUE(term) << term.error().detail;
  const auto back = f.compiler.fromVlogTerm(*term);
  ASSERT_TRUE(back) << back.error().detail;
  EXPECT_EQ(f.compiler.render(*back), f.compiler.render(value));
}

TEST(VlaceVlogBridgeTest, AFunctionAndAnUnboundVariableAreRefused) {
  Bridge f;
  EXPECT_NE(f.toVlog("fn x => x").find("a function has no Vlog term"),
            std::string::npos);
  auto vlog = f.core.vlog();
  const auto value =
      f.compiler.fromVlogTerm(vlog.makeTerm("Some", {vlog.makeVar()}));
  ASSERT_FALSE(value);
  EXPECT_NE(value.error().detail.find("unbound variable"), std::string::npos);
}

} // namespace
} // namespace xanadu::vlace
