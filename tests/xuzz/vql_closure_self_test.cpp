/**
 * @file vql_closure_self_test.cpp
 * @brief REC3 of design/projects/vortex-closure-recursion.md: `$self`, inside
 * a lambda body, names the closure being applied, and lowers to a `Self` frame
 * input. A recursive lambda is held by settle, moves with a collection, is
 * applied after its program is gone, refuses by name when stale, stops at the
 * frame depth as a budget, and costs about what the self-passing fixpoint
 * costs (REC0's baseline) and less than the Z fixpoint.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <expected>
#include <format>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

#include "common/xanadu/multi_store.hpp"
#include "common/xanadu/vortex/closure_witness.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vql/execution.hpp"
#include "common/xanadu/vql/vql_engine.hpp"
#include "common/xanadu/zigzag/arena_copy_out.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"

namespace xanadu::vql {
namespace {

using testing::HasSubstr;
using zigzag::CellRef;

struct Session {
  zigzag::ArenaManifold arena;
  zigzag::vortex::VortexCore core{arena};
  MultiStoreCoordinator coordinator{core};
  VQLEngine engine{coordinator};
  std::optional<std::string> retained;
  zigzag::vortex::VortexVM::ClosureSpend spent{};
  std::size_t cycles{};

  std::expected<std::vector<CellRef>, QueryExecutionError>
  run(const std::string_view query) {
    zigzag::vortex::VortexVM vm{core};
    QueryExecutor executor(engine, vm);
    const auto before = vm.totalCycles();
    auto result       = executor.execute(query);
    retained          = executor.programRetainedBecause();
    spent             = vm.closureSpend();
    cycles            = vm.totalCycles() - before;
    return result;
  }

  /// The one integer a query answers, or nullopt (a refusal is also nullopt;
  /// the message is in @p message).
  std::optional<std::int64_t> number(const std::string_view query,
                                     std::string *message = nullptr) {
    const auto result = run(query);
    if (!result) {
      if (message) *message = result.error().message;
      return std::nullopt;
    }
    return result->size() == 1 ? arena.asInt64(result->front()) : std::nullopt;
  }

  bool isHeld(const CellRef cell) const {
    const auto object =
        zigzag::runtimeObjectOf(arena, cell, core.dims().runtimeObjectClaim);
    return object && *object == cell;
  }

  void collect() {
    std::vector<CellRef> none;
    ASSERT_TRUE(engine.reclaim(none));
  }

  void makeGarbage(const int queries) {
    for (int i = 0; i < queries; ++i)
      ASSERT_TRUE(run("let $k := 1; return $k"));
  }

  /// The first hold of a session names d.vortex dimensions, which writes older
  /// cells; one throwaway collection moves the pin past them.
  void settleTheDimension() {
    ASSERT_TRUE(run(R"(let $f := \($x) $x; return $f)"));
    collect();
  }

  /// The closure a query returned, bound to @p name for the queries after.
  CellRef hold(const std::string &name, const std::string_view query) {
    const auto made = run(query);
    EXPECT_TRUE(made) << (made ? "" : made.error().message);
    EXPECT_FALSE(retained) << retained.value_or("");
    if (!made || made->size() != 1) return 0;
    engine.setVariable(name, made->front());
    return made->front();
  }
};

// sum(n) = n + sum(n - 1): VQL has no multiplication in a value expression,
// so this is the recursion the design note's factorial stands for. `+ -1` is
// the subtraction a value expression has.
constexpr std::string_view sumLambda = R"(\($n) {
    if $n > 0 return ($n + $self($n + -1)) else return (0)
  })";

constexpr std::string_view fibLambda = R"(\($n) {
    if $n > 1 return ($self($n + -1) + $self($n + -2)) else return ($n)
  })";

std::string held(const std::string_view lambda) {
  return std::format("let $f := {}; return $f", lambda);
}

// T4: direct recursion by a name the body writes.
TEST(VqlClosureSelfTest, ALambdaAppliesItselfBy$self) {
  Session s;
  s.hold("sum", held(sumLambda));
  for (const std::int64_t n : {0, 1, 5, 20, 100})
    EXPECT_EQ(s.number(std::format("return $sum({})", n)),
              std::optional{n * (n + 1) / 2})
        << n;
}

TEST(VqlClosureSelfTest, ATreeRecursionThroughSelfIsFibonacci) {
  Session s;
  s.hold("fib", held(fibLambda));
  EXPECT_EQ(s.number("return $fib(10)"), std::optional<std::int64_t>{55});
  EXPECT_EQ(s.number("return $fib(0)"), std::optional<std::int64_t>{0});
  EXPECT_EQ(s.number("return $fib(1)"), std::optional<std::int64_t>{1});
}

TEST(VqlClosureSelfTest, TheAnswerIsTheDefsAndTheSelfPassingFixpointsAndCosts) {
  Session s;
  s.hold("sum", held(sumLambda));
  s.hold("passing", R"(let $f := \($self, $n) {
      if $n > 0 return ($n + $self($self, $n + -1)) else return (0)
    }; return $f)");
  const auto viaDef = s.number(R"(
    def pure total($n: Int): Int := {
      if $n > 0 return ($n + total($n + -1)) else return (0);
    };
    return total(20))");
  ASSERT_EQ(viaDef, std::optional<std::int64_t>{210});
  const auto self         = s.number("return $sum(20)");
  const auto selfCycles   = s.cycles;
  const auto selfClosures = s.spent.values;
  EXPECT_EQ(self, viaDef);
  const auto passing       = s.number("return $passing($passing, 20)");
  const auto passingCycles = s.cycles;
  EXPECT_EQ(passing, viaDef);
  EXPECT_EQ(selfClosures, 0U) << "recursing through $self creates no closure";
  std::cerr << std::format(
      "REC3 cost (n=20): $self {} cycles, self-passing {} cycles\n", selfCycles,
      passingCycles);
  EXPECT_LE(selfCycles, passingCycles)
      << "$self costs what self-passing does, without passing";
  // The Z fixpoint is what recursion costs a user without $self (REC0).
  s.hold("z", R"(
    def fix($f) := {
      return (\($x) $f(\($v) { let $g := fix($f); return ($g($v)) }, $x))
    };
    let $f := fix(\($rec, $n) {
      if $n > 0 return ($n + $rec($n + -1)) else return (0)
    }); return $f)");
  ASSERT_EQ(s.number("return $z(20)"), viaDef);
  EXPECT_LT(selfCycles * 2, s.cycles)
      << "against the Z fixpoint's " << s.cycles;
  EXPECT_GT(s.spent.values, 0U);
}

// T1/T2: first-class and capture still hold with $self around.
TEST(VqlClosureSelfTest, ASelfLambdaAlsoCapturesWhatItsScopeBinds) {
  Session s;
  s.hold("up", R"(let $step := 3; let $f := \($n) {
      if $n > 0 return ($step + $self($n + -1)) else return (0)
    }; return $f)");
  EXPECT_EQ(s.number("return $up(4)"), std::optional<std::int64_t>{12});
}

TEST(VqlClosureSelfTest, ASelfLambdaTakesSeveralFormalsAndIsPassedAndReturned) {
  Session s;
  // pow-like accumulation with two formals: count down, adding step each time.
  s.hold("times", R"(let $f := \($n, $step) {
      if $n > 0 return ($step + $self($n + -1, $step)) else return (0)
    }; return $f)");
  EXPECT_EQ(s.number("return $times(6, 7)"), std::optional<std::int64_t>{42});
  // Passed to a def and applied there, then returned from one.
  EXPECT_EQ(s.number(R"(def pure through($g, $n) := $g($n, 2);
                        return through($times, 5))"),
            std::optional<std::int64_t>{10});
}

// T3, T5: settle holds it, the program is gone, a collection moves it.
TEST(VqlClosureSelfTest,
     ASelfLambdaIsHeldNotRetainedAndAppliedAfterItsProgram) {
  Session s;
  s.settleTheDimension();
  const auto before = s.arena.cellCount();
  const auto root   = s.hold("sum", held(sumLambda));
  ASSERT_NE(root, 0U);
  EXPECT_TRUE(s.isHeld(root));
  const auto added = s.arena.cellCount() - before;
  EXPECT_EQ(s.number("return $sum(9)"), std::optional<std::int64_t>{45});
  EXPECT_FALSE(s.retained) << s.retained.value_or("");
  // The same query again adds the same: no dimension, nothing per closure but
  // its own cells.
  const auto second = s.arena.cellCount();
  s.hold("again", held(sumLambda));
  EXPECT_EQ(s.arena.cellCount() - second, added);
  // A collection finds nothing of the program left: what remains is the
  // closure's own, and a second collection finds nothing more.
  s.collect();
  const auto once = s.arena.cellCount();
  s.collect();
  EXPECT_EQ(s.arena.cellCount(), once);
}

TEST(VqlClosureSelfTest, ASelfLambdaSurvivesCollectionsWithTheSameCycles) {
  Session s;
  s.settleTheDimension();
  s.makeGarbage(40);
  const auto root = s.hold("sum", held(sumLambda));
  ASSERT_NE(root, 0U);
  ASSERT_EQ(s.number("return $sum(12)"), std::optional<std::int64_t>{78});
  const auto liveCycles = s.cycles;
  s.collect();
  const auto moved = s.engine.variables().at("sum").front();
  EXPECT_NE(moved, root) << "the collection moved it";
  EXPECT_TRUE(s.isHeld(moved));
  ASSERT_EQ(s.number("return $sum(12)"), std::optional<std::int64_t>{78});
  EXPECT_EQ(s.cycles, liveCycles);
  s.makeGarbage(20);
  s.collect();
  ASSERT_EQ(s.number("return $sum(12)"), std::optional<std::int64_t>{78});
  EXPECT_EQ(s.cycles, liveCycles);
}

// T6: the cell $self names is the callee, before and after the move.
TEST(VqlClosureSelfTest, SelfIsTheCalleeBeforeAndAfterACollection) {
  Session s;
  s.settleTheDimension();
  s.makeGarbage(40);
  s.hold("me", R"(let $f := \($x) $self; return $f)");
  const auto answered = s.run("return $me(1)");
  ASSERT_TRUE(answered) << answered.error().message;
  ASSERT_EQ(answered->size(), 1U);
  EXPECT_EQ(answered->front(), s.engine.variables().at("me").front());
  s.collect();
  const auto moved = s.engine.variables().at("me").front();
  const auto after = s.run("return $me(1)");
  ASSERT_TRUE(after) << after.error().message;
  ASSERT_EQ(after->size(), 1U);
  EXPECT_EQ(after->front(), moved)
      << "the moved closure supplies its new number, not the one it left";
}

// T5: recursion through an escaped closure: a maker returns a recursive one.
TEST(VqlClosureSelfTest, AMakerReturnsARecursiveClosureThatEscapes) {
  Session s;
  s.settleTheDimension();
  s.makeGarbage(40);
  s.hold("make", R"(let $m := \($step) \($n) {
      if $n > 0 return ($step + $self($n + -1)) else return (0)
    }; return $m)");
  s.hold("by5", "return $make(5)");
  EXPECT_EQ(s.number("return $by5(4)"), std::optional<std::int64_t>{20});
  s.hold("by2", "return $make(2)");
  s.collect();
  EXPECT_EQ(s.number("return $by5(4)"), std::optional<std::int64_t>{20});
  EXPECT_EQ(s.number("return $by2(4)"), std::optional<std::int64_t>{8})
      << "each made closure supplies itself, not the one before it";
}

// project($f, {*}) copies a closure as a new identity: the copy is its own
// self.
TEST(VqlClosureSelfTest, AProjectedCopyIsItsOwnSelf) {
  Session s;
  s.settleTheDimension();
  s.makeGarbage(40);
  const auto source = s.hold("me", R"(let $f := \($x) $self; return $f)");
  const auto copied = s.run("return project($me, {*})");
  ASSERT_TRUE(copied) << copied.error().message;
  ASSERT_EQ(copied->size(), 1U);
  const auto copy = copied->front();
  ASSERT_NE(copy, source);
  s.engine.setVariable("copy", copy);
  const auto answered = s.run("return $copy(1)");
  ASSERT_TRUE(answered) << answered.error().message;
  ASSERT_EQ(answered->size(), 1U);
  EXPECT_EQ(answered->front(), copy)
      << "the copy supplies itself, not the closure it was copied from";
  // A recursive one still computes through the copy.
  s.hold("sum", held(sumLambda));
  const auto sumCopy = s.run("return project($sum, {*})");
  ASSERT_TRUE(sumCopy) << sumCopy.error().message;
  s.engine.setVariable("sumCopy", sumCopy->front());
  EXPECT_EQ(s.number("return $sumCopy(6)"), std::optional<std::int64_t>{21});
}

// T10: dropping the last reference returns the cells.
TEST(VqlClosureSelfTest, DroppingTheLastReferenceReturnsTheCells) {
  Session s;
  s.settleTheDimension();
  s.makeGarbage(40);
  s.engine.clearVariables();
  s.collect();
  const auto before = s.arena.cellCount();
  s.hold("sum", held(sumLambda));
  ASSERT_EQ(s.number("return $sum(5)"), std::optional<std::int64_t>{15});
  s.collect();
  EXPECT_GT(s.arena.cellCount(), before) << "it is held while it is bound";
  s.engine.clearVariables();
  s.collect();
  EXPECT_EQ(s.arena.cellCount(), before)
      << "reachability: nothing of the closure outlives its last binding";
}

// T8: stale by name; the arena assigned over refuses the closure it held.
TEST(VqlClosureSelfTest, AnAssignedArenaRefusesTheSelfLambdaItHeldByName) {
  Session s;
  s.settleTheDimension();
  s.hold("sum", held(sumLambda));
  ASSERT_EQ(s.number("return $sum(3)"), std::optional<std::int64_t>{6});
  const zigzag::ArenaManifold snapshot = s.arena;
  s.arena                              = snapshot;
  std::string message;
  EXPECT_FALSE(s.number("return $sum(3)", &message));
  EXPECT_THAT(message, HasSubstr("is stale"));
}

// T9: the frame depth is a Depth budget stop, by name, and costs the arena
// nothing it did not already hold.
TEST(VqlClosureSelfTest,
     PastTheFrameDepthIsABudgetStopThatLeavesTheArenaAlone) {
  Session s;
  s.hold("sum", held(sumLambda));
  ASSERT_EQ(s.number("return $sum(120)"),
            std::optional<std::int64_t>{120 * 121 / 2});
  const auto before  = s.arena.cellCount();
  const auto refused = s.run("return $sum(400)");
  ASSERT_FALSE(refused);
  EXPECT_THAT(refused.error().message,
              HasSubstr("activation frame depth limit exceeded"));
  EXPECT_EQ(refused.error().category, QueryErrorCategory::Budget);
  EXPECT_EQ(s.arena.cellCount(), before);
  EXPECT_EQ(s.number("return $sum(3)"), std::optional<std::int64_t>{6})
      << "the closure is intact after the stop";
}

// -- the name: where it is bound and what shadows it -------------------------

TEST(VqlClosureSelfTest, SelfOutsideALambdaIsRefusedByName) {
  Session s;
  for (const char *query :
       {"return $self", "return $self(3)", "let $x := $self; return $x",
        "def pure f($n) := $self; return f(1)",
        "def pure f($n) := $self($n); return f(1)"}) {
    std::string message;
    EXPECT_FALSE(s.number(query, &message)) << query;
    EXPECT_THAT(message, HasSubstr("$self names the closure a lambda body"))
        << query;
  }
}

TEST(VqlClosureSelfTest, AFormalOrALetNamedSelfShadowsIt) {
  Session s;
  // The self-passing spelling of REC0 still means what it did.
  EXPECT_EQ(s.number(R"(let $f := \($self, $n) $n + 1; return $f(0, 41))"),
            std::optional<std::int64_t>{42});
  // A let inside the body shadows the closure name from there on.
  EXPECT_EQ(s.number(R"(let $f := \($n) { let $self := 7; return ($self + $n) };
                        return $f(1))"),
            std::optional<std::int64_t>{8});
}

TEST(VqlClosureSelfTest, InANestedLambdaSelfNamesTheInnermost) {
  Session s;
  // The inner closure recurses on itself, not on the outer one.
  EXPECT_EQ(s.number(R"(let $mk := \($n) \($m) {
                          if $m > 0 return ($m + $self($m + -1)) else return (0)
                        };
                        let $g := $mk(0); return $g(4))"),
            std::optional<std::int64_t>{10});
  // The outer closure is reached through an alias bound where it is named.
  EXPECT_EQ(s.number(R"(let $outer := \($n) {
                          let $mine := $self;
                          let $inner := \($m) {
                            if $m > 0 return ($m + $mine($m + -1)) else return (100)
                          };
                          return ($inner($n))
                        };
                        return $outer(2))"),
            std::optional<std::int64_t>{103});
}

TEST(VqlClosureSelfTest, AnOuterVariableCalledSelfIsNotCapturedByALambda) {
  Session s;
  // $self inside the lambda is the closure, even though the scope binds a
  // variable of that name: the lambda's own name is nearer.
  const auto made =
      s.run(R"(let $self := 5; let $f := \($n) $self; return $f)");
  ASSERT_TRUE(made) << made.error().message;
  s.engine.setVariable("f", made->front());
  const auto answered = s.run("return $f(1)");
  ASSERT_TRUE(answered) << answered.error().message;
  ASSERT_EQ(answered->size(), 1U);
  EXPECT_EQ(answered->front(), made->front());
}

TEST(VqlClosureSelfTest, ASelfLambdaWalksAChainAsAPathStep) {
  Session s;
  const auto leaf = s.arena.makeCell("leaf");
  const auto mid  = s.arena.makeCell("mid");
  const auto top  = s.arena.makeCell("top");
  const auto next = s.coordinator.resolveDimension("d.next");
  ASSERT_TRUE(s.arena.link(top, next, zigzag::DimVector::POS, mid));
  ASSERT_TRUE(s.arena.link(mid, next, zigzag::DimVector::POS, leaf));
  // The last cell of a chain, found by a lambda that steps to the next cell
  // and applies itself there.
  s.hold("last", R"(let $f := \($c) {
      if $c/+d.next return ($c/+d.next/$self) else return ($c)
    }; return $f)");
  s.engine.setVariable("start", top);
  const auto found = s.run("return $start/$last");
  ASSERT_TRUE(found) << found.error().message;
  // Every cell the walk answers is the last one (the step's own result
  // grouping may repeat it; that is the step's, not recursion's).
  ASSERT_FALSE(found->empty());
  EXPECT_TRUE(std::ranges::all_of(
      *found, [&](const CellRef cell) { return cell == leaf; }));
}

// Through a lens callback: a lens made inside a def has closure callbacks, so
// `$self` names the get closure and a get may walk a chain by recursing on
// itself. A lens bound where it is written is syntax the compiler resolves, not
// a closure, and has no closure for `$self` to name.
constexpr std::string_view recursiveGet = R"(
    \(.) { if ./+d.next return (./+d.next/$self) else return (.) })";

TEST(VqlClosureSelfTest, ALensGetMayRecurseThroughSelf) {
  Session s;
  const auto leaf = s.arena.makeCell("leaf");
  const auto top  = s.arena.makeCell("top");
  const auto next = s.coordinator.resolveDimension("d.next");
  ASSERT_TRUE(s.arena.link(top, next, zigzag::DimVector::POS, leaf));
  s.engine.setVariable("item", top);
  const auto read = s.run(
      std::format("def mk() := lens(get: {}); let $l := mk(); return $item/$l",
                  recursiveGet));
  ASSERT_TRUE(read) << read.error().message;
  ASSERT_FALSE(read->empty());
  EXPECT_TRUE(std::ranges::all_of(
      *read, [&](const CellRef cell) { return cell == leaf; }));
}

TEST(VqlClosureSelfTest, AStaticLensGetHasNoClosureForSelfToName) {
  Session s;
  s.engine.setVariable("item", s.arena.makeCell("top"));
  std::string message;
  EXPECT_FALSE(s.number(
      std::format("let $l := lens(get: {}); return $item/$l", recursiveGet),
      &message));
  EXPECT_THAT(message, HasSubstr("$self"));
}

} // namespace
} // namespace xanadu::vql
