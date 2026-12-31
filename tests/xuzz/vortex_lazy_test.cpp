/**
 * @file vortex_lazy_test.cpp
 * @brief ext.lazy at the VM: Delay, Force, ForceDeep and UnifyLazy over
 *        hand-assembled bodies, so no front end's lowering stands between a
 *        test and the operations it is about.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <functional>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

#include "common/xanadu/vortex/collapse_lazy.hpp"
#include "common/xanadu/vortex/kept_term.hpp"
#include "common/xanadu/vortex/lazy_value.hpp"
#include "common/xanadu/vortex/result_text.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/vlog.hpp"

namespace zigzag::vortex {
namespace {

using ::testing::ElementsAre;
using ::testing::HasSubstr;

/// A straight line of opcodes, from its first.
class Code {
public:
  explicit Code(VortexVM &vm) : vm_(&vm) {}

  CellRef add(const OpcodeKind kind, const std::initializer_list<CellRef> in,
              const std::optional<CellRef> out = std::nullopt) {
    auto &core    = vm_->core();
    const auto op = vm_->mintOpcode(kind);
    for (const CellRef cell : in) core.bindInput(op, cell);
    if (out) core.bindOutput(op, *out);
    append(op);
    return op;
  }
  void append(const CellRef op) {
    if (last_)
      expectWritten(vm_->core().arena().link(*last_, vm_->core().dims().spin,
                                             DimVector::POS, op));
    else
      first_ = op;
    last_ = op;
  }
  [[nodiscard]] CellRef first() const { return *first_; }

private:
  VortexVM *vm_;
  std::optional<CellRef> first_;
  std::optional<CellRef> last_;
};

struct Rig {
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
  Vlog vlog{core.vlog()};

  CellRef num(const std::int64_t value) { return arena.makeScalarCell(value); }
  CellRef mode(const LazyMode mode) {
    return num(static_cast<std::int64_t>(mode));
  }
  CellRef slot() { return arena.makeCell(); }

  /// A closure of no argument over a frame whose one local is its result.
  /// @p fill writes the body, given that local.
  CellRef closure(const std::function<void(Code &, CellRef)> &fill) {
    const auto result = slot();
    Code body{vm};
    body.add(OpcodeKind::Nop, {});
    fill(body, result);
    const auto ret   = body.add(OpcodeKind::ReturnFrame, {});
    const auto frame = vm.makeFrameDescriptor(FrameDescriptorSpec{
        .entry = body.first(), .locals = {result}, .resultPorts = {result}});
    if (!frame) throw std::runtime_error("invalid frame");
    core.bindInput(ret, *frame);
    const auto descriptor = vm.makeClosureDescriptor(
        ClosureDescriptorSpec{.frameDescriptor    = *frame,
                              .captureStreamCount = 0,
                              .maxFormalCount     = 0});
    if (!descriptor) throw std::runtime_error("invalid closure descriptor");
    const auto handle = slot();
    Code create{vm};
    create.add(OpcodeKind::CreateClosure, {*descriptor}, handle);
    create.add(OpcodeKind::Halt, {});
    const auto made = vm.run(vm.spawnCursor(create.first(), "create"), 10);
    if (!made.success) throw std::runtime_error(made.errorMessage);
    return vm.resultCell(handle).value();
  }
  /// The descriptor of a closure that captures one stream and does nothing.
  CellRef capturing() {
    const auto held = slot();
    Code body{vm};
    const auto ret   = body.add(OpcodeKind::ReturnFrame, {});
    const auto frame = vm.makeFrameDescriptor(
        FrameDescriptorSpec{.entry         = body.first(),
                            .locals        = {held},
                            .argumentPorts = {{held, FramePortKind::Stream}},
                            .resultPorts   = {{held, FramePortKind::Stream}}});
    if (!frame) throw std::runtime_error("invalid frame");
    core.bindInput(ret, *frame);
    const auto descriptor = vm.makeClosureDescriptor(ClosureDescriptorSpec{
        .frameDescriptor    = *frame,
        .captureStreamCount = 1,
        .maxFormalCount     = 0,
        .frameInputs        = {{ClosureInputSource::Capture, 0}}});
    if (!descriptor) throw std::runtime_error("invalid closure descriptor");
    return *descriptor;
  }
  CellRef lazy(const std::function<void(Code &, CellRef)> &fill) {
    return vm.makeLazy(closure(fill));
  }
  /// A lazy value that adds @p value and 0.
  CellRef lazyNum(const std::int64_t value) {
    return lazy([&](Code &body, const CellRef result) {
      body.add(OpcodeKind::Add, {num(value), num(0)}, result);
    });
  }
  /// A lazy value whose body fails.
  CellRef lazyFail() {
    return lazy([&](Code &body, CellRef) { body.add(OpcodeKind::Fail, {}); });
  }
  /// A lazy value that is @p cell itself.
  CellRef lazyCopy(const CellRef cell) {
    return lazy([&](Code &body, const CellRef result) {
      body.add(OpcodeKind::Value, {cell}, result);
    });
  }

  ExecutionResult run(const std::function<void(Code &)> &fill) {
    Code main{vm};
    main.add(OpcodeKind::Nop, {});
    fill(main);
    main.add(OpcodeKind::Halt, {});
    return vm.run(vm.spawnCursor(main.first(), "lazy_test"), 200'000);
  }

  std::optional<std::int64_t> intAt(const CellRef slot) {
    const auto value = vm.resultCell(slot);
    return value ? arena.asInt64(*value) : std::nullopt;
  }
  std::vector<std::int64_t> intsAt(const CellRef slot) {
    std::vector<std::int64_t> out;
    for (const CellRef cell : vm.resultCells(slot))
      out.push_back(arena.asInt64(cell).value_or(-1));
    return out;
  }
  [[nodiscard]] std::uint64_t bodies() const { return vm.lazyCounts().bodies; }
};

TEST(VortexLazyTest, TheRowsAreAppendedAndNameTheirExtension) {
  for (const auto kind : {OpcodeKind::Delay, OpcodeKind::Force,
                          OpcodeKind::ForceDeep, OpcodeKind::UnifyLazy}) {
    const auto &row = opcodeInfo(kind);
    EXPECT_EQ(row.extension, "ext.lazy") << row.identifier;
    EXPECT_FALSE(row.meshRunnable) << row.identifier;
    EXPECT_TRUE(row.exportable()) << row.identifier;
  }
}

TEST(VortexLazyTest, DelayRunsNothingAndForceRunsTheBodyOnce) {
  Rig r;
  const auto code = r.closure([&](Code &body, const CellRef result) {
    body.add(OpcodeKind::Add, {r.num(3), r.num(4)}, result);
  });
  const auto lazy = r.slot();
  const auto a    = r.slot();
  const auto b    = r.slot();
  auto done =
      r.run([&](Code &main) { main.add(OpcodeKind::Delay, {code}, lazy); });
  ASSERT_TRUE(done.success) << done.errorMessage;
  EXPECT_EQ(r.bodies(), 0U);
  const auto cell = r.vm.resultCell(lazy).value();
  ASSERT_TRUE(r.vm.lazyCell(cell));
  EXPECT_FALSE(r.vm.lazyCell(cell)->done());
  EXPECT_FALSE(r.vm.settledValue(cell));

  done = r.run([&](Code &main) {
    main.add(OpcodeKind::Force, {lazy, r.mode(LazyMode::Propagate)}, a);
    main.add(OpcodeKind::Force, {lazy, r.mode(LazyMode::Trap)}, b);
  });
  ASSERT_TRUE(done.success) << done.errorMessage;
  EXPECT_EQ(r.intAt(a), 7);
  EXPECT_EQ(r.intAt(b), 7);
  EXPECT_EQ(r.bodies(), 1U);
  EXPECT_EQ(r.arena.asInt64(r.vm.settledValue(cell).value()), 7);
}

TEST(VortexLazyTest, ANumberIsItsOwnValue) {
  Rig r;
  const auto out  = r.slot();
  const auto done = r.run([&](Code &main) {
    main.add(OpcodeKind::Force, {r.num(9), r.mode(LazyMode::Trap)}, out);
  });
  ASSERT_TRUE(done.success) << done.errorMessage;
  EXPECT_EQ(r.intAt(out), 9);
  EXPECT_EQ(r.bodies(), 0U);
}

TEST(VortexLazyTest, TwoLazyValuesOfOneClosureEachKeepTheirCode) {
  Rig r;
  const auto code   = r.closure([&](Code &body, const CellRef result) {
    body.add(OpcodeKind::Add, {r.num(3), r.num(4)}, result);
  });
  const auto first  = r.vm.makeLazy(code);
  const auto second = r.vm.makeLazy(code);
  const auto a      = r.slot();
  const auto b      = r.slot();
  const auto done   = r.run([&](Code &main) {
    main.add(OpcodeKind::Force, {second, r.mode(LazyMode::Trap)}, b);
    main.add(OpcodeKind::Force, {first, r.mode(LazyMode::Trap)}, a);
  });
  ASSERT_TRUE(done.success) << done.errorMessage;
  EXPECT_EQ(r.intAt(a), 7);
  EXPECT_EQ(r.intAt(b), 7);
  EXPECT_EQ(r.bodies(), 2U);
}

TEST(VortexLazyTest, AKeptFunctionsLazyPartsHaveTheirNamesAndTheirCode) {
  Rig r;
  const auto code   = r.closure([&](Code &body, const CellRef result) {
    body.add(OpcodeKind::Add, {r.num(3), r.num(4)}, result);
  });
  const auto holder = r.capturing();
  const auto before = r.vm.makeLazy(code);
  const auto since  = r.arena.mark();
  // Two lazy values of one closure, and one of them in two fields.
  const auto named = [&](const CellRef cell) {
    const auto variable = r.vlog.makeVar();
    r.vlog.bind(variable, cell);
    return variable;
  };
  const auto shared = r.vm.makeLazy(code);
  const auto other  = r.vm.makeLazy(code);
  const auto record = r.vlog.makeRecord(
      "sums", {Argument{.value = named(shared), .name = "left"},
               Argument{.value = named(shared), .name = "right"},
               Argument{.value = named(other), .name = "other"}});
  ASSERT_TRUE(record);
  const auto function = r.vm.makeClosureValue(
      holder, std::vector<std::vector<CellRef>>{{*record}});
  ASSERT_TRUE(function) << function.error().message;
  KeptCells cells;
  const auto kept = keepAnswer(r.vm, r.core, *function, since, cells);
  ASSERT_TRUE(kept.term);
  ASSERT_TRUE(r.arena.release(since));

  const auto made = r.vm.closureValue(
      mintAnswer(r.vm, r.core, kept, mintCells(r.vm, r.core, cells)));
  ASSERT_TRUE(made);
  const auto again = made->captures.at(0).at(0);
  std::vector<CellRef> lazies{before};
  for (const auto *field : {"left", "right", "other"}) {
    const auto part = r.vlog.fieldOf(again, field);
    ASSERT_TRUE(part) << field;
    lazies.push_back(r.vlog.deref(*part));
  }
  EXPECT_EQ(lazies[1], lazies[2]);
  EXPECT_NE(lazies[1], lazies[3]);
  for (const CellRef lazy : lazies) {
    ASSERT_TRUE(r.vm.lazyCell(lazy));
    const auto out  = r.slot();
    const auto done = r.run([&](Code &main) {
      main.add(OpcodeKind::Force, {lazy, r.mode(LazyMode::Trap)}, out);
    });
    ASSERT_TRUE(done.success) << done.errorMessage;
    EXPECT_EQ(r.intAt(out), 7);
  }
  EXPECT_EQ(r.bodies(), 3U);
}

TEST(VortexLazyTest, ALazyValueOfALazyValueSettlesBoth) {
  Rig r;
  const auto inner = r.lazyNum(5);
  const auto outer = r.lazyCopy(r.lazyCopy(inner));
  const auto a     = r.slot();
  const auto done  = r.run([&](Code &main) {
    main.add(OpcodeKind::Force, {outer, r.mode(LazyMode::Trap)}, a);
  });
  ASSERT_TRUE(done.success) << done.errorMessage;
  EXPECT_EQ(r.intAt(a), 5);
  EXPECT_EQ(r.bodies(), 3U);
  EXPECT_EQ(r.vm.settledValue(outer), r.vm.settledValue(inner));
}

TEST(VortexLazyTest, ABodyForcesOtherLazyValues) {
  // Two deep: the outer body forces an inner value in the middle of its own
  // frame and goes on after it.
  Rig r;
  const auto inner = r.lazyNum(20);
  const auto held  = r.slot();
  const auto outer = r.lazy([&](Code &body, const CellRef result) {
    body.add(OpcodeKind::Force, {inner, r.mode(LazyMode::Trap)}, held);
    body.add(OpcodeKind::Add, {held, r.num(1)}, result);
  });
  const auto out   = r.slot();
  const auto done  = r.run([&](Code &main) {
    main.add(OpcodeKind::Force, {outer, r.mode(LazyMode::Trap)}, out);
  });
  ASSERT_TRUE(done.success) << done.errorMessage;
  EXPECT_EQ(r.intAt(out), 21);
}

TEST(VortexLazyTest, AStreamIsForcedElementByElement) {
  Rig r;
  const auto stream = r.slot();
  const auto out    = r.slot();
  const auto two    = r.lazyNum(2);
  const auto done   = r.run([&](Code &main) {
    main.add(OpcodeKind::StreamAppend, {r.num(1)}, stream);
    main.add(OpcodeKind::StreamAppend, {two}, stream);
    main.add(OpcodeKind::StreamAppend, {r.lazyNum(3)}, stream);
    main.add(OpcodeKind::Force, {stream, r.mode(LazyMode::Trap)}, out);
  });
  ASSERT_TRUE(done.success) << done.errorMessage;
  EXPECT_THAT(r.intsAt(out), ElementsAre(1, 2, 3));
}

TEST(VortexLazyTest, AFailingBodyFailsTheForcingExpression) {
  // Propagate: the choice point before the force takes over.
  Rig r;
  const auto out         = r.slot();
  const auto alternative = r.vm.mintOpcode(OpcodeKind::Add);
  r.core.bindInput(alternative, r.num(40));
  r.core.bindInput(alternative, r.num(2));
  r.core.bindOutput(alternative, out);
  const auto done = r.run([&](Code &main) {
    main.add(OpcodeKind::Choice, {alternative});
    main.add(OpcodeKind::Force, {r.lazyFail(), r.mode(LazyMode::Propagate)},
             out);
    main.add(OpcodeKind::Halt, {});
    main.append(alternative);
  });
  ASSERT_TRUE(done.success) << done.errorMessage;
  EXPECT_EQ(r.intAt(out), 42);
}

TEST(VortexLazyTest, AFailingBodyIsAFaultWhereTheLanguageHasNoFailure) {
  Rig r;
  const auto out         = r.slot();
  const auto alternative = r.vm.mintOpcode(OpcodeKind::Nop);
  const auto done        = r.run([&](Code &main) {
    main.add(OpcodeKind::Choice, {alternative});
    main.add(OpcodeKind::Force, {r.lazyFail(), r.mode(LazyMode::Trap)}, out);
    main.add(OpcodeKind::Halt, {});
    main.append(alternative);
  });
  EXPECT_FALSE(done.success);
  ASSERT_TRUE(done.fault);
  EXPECT_EQ(done.fault->kind, FaultKind::LazyFailed) << done.errorMessage;
}

TEST(VortexLazyTest, ABodyBacktracksWithinItselfUnderTrap) {
  // The body's own choice point is its business: only running out is a fault.
  Rig r;
  const auto lazy = r.lazy([&](Code &body, const CellRef result) {
    const auto alternative = r.vm.mintOpcode(OpcodeKind::Add);
    r.core.bindInput(alternative, r.num(5));
    r.core.bindInput(alternative, r.num(0));
    r.core.bindOutput(alternative, result);
    body.add(OpcodeKind::Choice, {alternative});
    body.add(OpcodeKind::Fail, {});
    body.append(alternative);
  });
  const auto out  = r.slot();
  const auto done = r.run([&](Code &main) {
    main.add(OpcodeKind::Force, {lazy, r.mode(LazyMode::Trap)}, out);
  });
  ASSERT_TRUE(done.success) << done.errorMessage;
  EXPECT_EQ(r.intAt(out), 5);
}

TEST(VortexLazyTest, OnlyTheFirstAnswerOfABodyIsItsValue) {
  // The body leaves a choice point that would answer 2; a later failure must
  // not come back into it.
  Rig r;
  const auto lazy        = r.lazy([&](Code &body, const CellRef result) {
    const auto alternative = r.vm.mintOpcode(OpcodeKind::Add);
    r.core.bindInput(alternative, r.num(2));
    r.core.bindInput(alternative, r.num(0));
    r.core.bindOutput(alternative, result);
    const auto join = r.vm.mintOpcode(OpcodeKind::Nop);
    body.add(OpcodeKind::Choice, {alternative});
    body.add(OpcodeKind::Add, {r.num(1), r.num(0)}, result);
    body.add(OpcodeKind::Jump, {join});
    body.append(alternative);
    body.append(join);
  });
  const auto log         = r.slot();
  const auto out         = r.slot();
  const auto alternative = r.vm.mintOpcode(OpcodeKind::Nop);
  const auto done        = r.run([&](Code &main) {
    main.add(OpcodeKind::Choice, {alternative});
    main.add(OpcodeKind::Force, {lazy, r.mode(LazyMode::Propagate)}, out);
    main.add(OpcodeKind::Fail, {});
    main.append(alternative);
    main.add(OpcodeKind::Force, {lazy, r.mode(LazyMode::Propagate)}, log);
  });
  ASSERT_TRUE(done.success) << done.errorMessage;
  EXPECT_EQ(r.intAt(log), 1);
  EXPECT_EQ(r.bodies(), 2U);
}

TEST(VortexLazyTest, BacktrackingPastAForceUndoesItsMemo) {
  Rig r;
  r.vm.countLazyRepeats(true);
  const auto lazy        = r.lazyNum(6);
  const auto out         = r.slot();
  const auto alternative = r.vm.mintOpcode(OpcodeKind::Nop);
  const auto done        = r.run([&](Code &main) {
    main.add(OpcodeKind::Choice, {alternative});
    main.add(OpcodeKind::Force, {lazy, r.mode(LazyMode::Propagate)}, out);
    main.add(OpcodeKind::Fail, {});
    main.append(alternative);
    main.add(OpcodeKind::Force, {lazy, r.mode(LazyMode::Propagate)}, out);
  });
  ASSERT_TRUE(done.success) << done.errorMessage;
  EXPECT_EQ(r.intAt(out), 6);
  EXPECT_EQ(r.bodies(), 2U);
  EXPECT_EQ(r.vm.lazyCounts().repeated, 1U);
}

TEST(VortexLazyTest, AMemoMadeBeforeTheChoiceSurvivesBacktracking) {
  Rig r;
  r.vm.countLazyRepeats(true);
  const auto lazy        = r.lazyNum(6);
  const auto out         = r.slot();
  const auto alternative = r.vm.mintOpcode(OpcodeKind::Nop);
  const auto done        = r.run([&](Code &main) {
    main.add(OpcodeKind::Force, {lazy, r.mode(LazyMode::Propagate)}, out);
    main.add(OpcodeKind::Choice, {alternative});
    main.add(OpcodeKind::Fail, {});
    main.append(alternative);
    main.add(OpcodeKind::Force, {lazy, r.mode(LazyMode::Propagate)}, out);
  });
  ASSERT_TRUE(done.success) << done.errorMessage;
  EXPECT_EQ(r.intAt(out), 6);
  EXPECT_EQ(r.bodies(), 1U);
  EXPECT_EQ(r.vm.lazyCounts().repeated, 0U);
}

TEST(VortexLazyTest, AValueThatDemandsItselfIsALoop) {
  Rig r;
  // The body reads the lazy cell through a slot filled in afterwards.
  const auto self = r.slot();
  const auto lazy = r.lazy([&](Code &body, const CellRef result) {
    body.add(OpcodeKind::Force, {self, r.mode(LazyMode::Trap)}, result);
  });
  const auto out  = r.slot();
  const auto done = r.run([&](Code &main) {
    main.add(OpcodeKind::Value, {lazy}, self);
    main.add(OpcodeKind::Force, {lazy, r.mode(LazyMode::Trap)}, out);
  });
  EXPECT_FALSE(done.success);
  ASSERT_TRUE(done.fault) << done.errorMessage;
  EXPECT_EQ(done.fault->kind, FaultKind::Loop);
  EXPECT_THAT(done.errorMessage, HasSubstr("<<loop>>"));
}

TEST(VortexLazyTest, ALoopThroughTwoLanguagesIsALoop) {
  // One body forces as VLACE does, the other as a language that backtracks
  // does, each asking for the other's value.
  Rig r;
  const auto there       = r.slot();
  const auto vlace       = r.lazy([&](Code &body, const CellRef result) {
    body.add(OpcodeKind::Force, {there, r.mode(LazyMode::Trap)}, result);
  });
  const auto vicon       = r.lazy([&](Code &body, const CellRef result) {
    body.add(OpcodeKind::Force, {vlace, r.mode(LazyMode::Propagate)}, result);
  });
  const auto out         = r.slot();
  const auto alternative = r.vm.mintOpcode(OpcodeKind::Nop);
  const auto done        = r.run([&](Code &main) {
    main.add(OpcodeKind::Value, {vicon}, there);
    main.add(OpcodeKind::Choice, {alternative});
    main.add(OpcodeKind::Force, {vicon, r.mode(LazyMode::Propagate)}, out);
    main.append(alternative);
  });
  // A fault, which the choice point before it does not take for a failure.
  EXPECT_FALSE(done.success);
  ASSERT_TRUE(done.fault) << done.errorMessage;
  EXPECT_EQ(done.fault->kind, FaultKind::Loop);
}

TEST(VortexLazyTest, ARunThatStoppedInsideABodyLeavesNoLoopBehind) {
  // The epoch of a run that ended is stale, so its half-done values run again.
  Rig r;
  const auto lazy = r.lazy([&](Code &body, const CellRef result) {
    for (int i = 0; i < 20; ++i) body.add(OpcodeKind::Nop, {});
    body.add(OpcodeKind::Add, {r.num(8), r.num(0)}, result);
  });
  const auto out  = r.slot();
  Code first{r.vm};
  first.add(OpcodeKind::Force, {lazy, r.mode(LazyMode::Trap)}, out);
  first.add(OpcodeKind::Halt, {});
  EXPECT_FALSE(r.vm.run(r.vm.spawnCursor(first.first(), "short"), 5).success);
  const auto done = r.run([&](Code &main) {
    main.add(OpcodeKind::Force, {lazy, r.mode(LazyMode::Trap)}, out);
  });
  ASSERT_TRUE(done.success) << done.errorMessage;
  EXPECT_EQ(r.intAt(out), 8);
}

TEST(VortexLazyTest, ForceStopsAtTheOutermostLayer) {
  Rig r;
  const auto part = r.lazyNum(1);
  const auto pair = r.vlog.makeTerm("pair", std::vector{part, r.lazyFail()});
  const auto out  = r.slot();
  const auto done = r.run([&](Code &main) {
    main.add(OpcodeKind::Force, {r.lazyCopy(pair), r.mode(LazyMode::Trap)},
             out);
  });
  ASSERT_TRUE(done.success) << done.errorMessage;
  EXPECT_EQ(r.vm.resultCell(out), pair);
  EXPECT_EQ(r.bodies(), 1U);
}

TEST(VortexLazyTest, ForceDeepLeavesNoLazyPart) {
  Rig r;
  const auto inner = r.vlog.makeTerm("in", std::vector{r.lazyNum(2)});
  const auto pair =
      r.vlog.makeTerm("pair", std::vector{r.lazyNum(1), r.lazyCopy(inner)});
  const auto out  = r.slot();
  const auto done = r.run([&](Code &main) {
    main.add(OpcodeKind::ForceDeep, {pair, r.mode(LazyMode::Trap)}, out);
  });
  ASSERT_TRUE(done.success) << done.errorMessage;
  EXPECT_EQ(r.bodies(), 3U);
  // A scalar part is the scalar, for a reader that knows nothing of these.
  const auto args = r.vlog.argumentsOf(pair);
  ASSERT_EQ(args.size(), 2U);
  EXPECT_FALSE(r.vm.lazyCell(args[0]));
  EXPECT_EQ(r.arena.asInt64(args[0]), 1);
  EXPECT_EQ(r.vm.settledValue(args[1]), inner);
  EXPECT_EQ(r.arena.asInt64(r.vlog.argumentsOf(inner).at(0)), 2);
}

TEST(VortexLazyTest, ForceDeepOfAnInfiniteValueStopsAtTheSetting) {
  Rig r;
  r.vm.setLazyLimits({.maxDeepNodes = 25});
  // A cell whose second part is a lazy copy of ever more: here a term chain
  // longer than the setting, built ahead, since only its length matters.
  CellRef list = r.vlog.makeTerm("nil", std::vector<CellRef>{});
  for (int i = 0; i < 40; ++i)
    list = r.vlog.makeTerm("cons", std::vector{r.num(i), r.lazyCopy(list)});
  const auto out  = r.slot();
  const auto done = r.run([&](Code &main) {
    main.add(OpcodeKind::ForceDeep, {list, r.mode(LazyMode::Trap)}, out);
  });
  EXPECT_FALSE(done.success);
  EXPECT_THAT(done.errorMessage, HasSubstr("more than 25 parts"));
  EXPECT_THAT(done.errorMessage, HasSubstr("vortex.lazy.max_deep_nodes"));
}

TEST(VortexLazyTest, ForceDeepCountsOnlyWhatItEvaluates) {
  Rig r;
  CellRef list = r.vlog.makeTerm("nil", std::vector<CellRef>{});
  for (int i = 0; i < 40; ++i)
    list = r.vlog.makeTerm("cons", std::vector{r.num(i), r.lazyCopy(list)});
  const auto out  = r.slot();
  const auto deep = [&] {
    return r.run([&](Code &main) {
      main.add(OpcodeKind::ForceDeep, {list, r.mode(LazyMode::Trap)}, out);
    });
  };
  const auto first = deep();
  ASSERT_TRUE(first.success) << first.errorMessage;
  ASSERT_EQ(r.bodies(), 40U);
  // Nothing in it is unevaluated any more, so the setting has nothing to stop.
  r.vm.setLazyLimits({.maxDeepNodes = 25});
  const auto again = deep();
  EXPECT_TRUE(again.success) << again.errorMessage;
  EXPECT_EQ(r.bodies(), 40U);
}

TEST(VortexLazyTest, CollapsingLeavesTheValueInPlaceOfAFinishedLazyValue) {
  Rig r;
  const auto scalar = r.lazyNum(7);
  const auto inner  = r.vlog.makeTerm("in", std::vector{r.num(2)});
  const auto held   = r.lazyCopy(inner);
  const auto pair   = r.vlog.makeTerm("pair", std::vector{held, r.num(1)});
  const auto a      = r.slot();
  const auto b      = r.slot();
  const auto done   = r.run([&](Code &main) {
    main.add(OpcodeKind::Force, {scalar, r.mode(LazyMode::Trap)}, a);
    main.add(OpcodeKind::Force, {held, r.mode(LazyMode::Trap)}, b);
  });
  ASSERT_TRUE(done.success) << done.errorMessage;
  const auto part = r.vlog.argumentsOf(pair).at(0);
  ASSERT_TRUE(r.vm.lazyCell(part));

  EXPECT_TRUE(collapseLazy(r.vm, scalar));
  EXPECT_FALSE(r.vm.lazyCell(scalar));
  EXPECT_EQ(r.arena.asInt64(scalar), 7);

  // A term is bound to it, so its place in the pair and its own place stay.
  EXPECT_TRUE(collapseLazy(r.vm, part));
  EXPECT_FALSE(r.vm.lazyCell(part));
  const auto args = r.vlog.argumentsOf(pair);
  ASSERT_EQ(args.size(), 2U);
  EXPECT_EQ(r.vlog.deref(args[0]), r.vlog.deref(inner));
  EXPECT_EQ(r.arena.asInt64(args[1]), 1);
  EXPECT_EQ(r.arena.asInt64(r.vlog.argumentsOf(inner).at(0)), 2);
  EXPECT_FALSE(collapseLazy(r.vm, part)) << "there is nothing left to do";
}

TEST(VortexLazyTest, CollapsingRunsNothingAndLeavesAnUnevaluatedValue) {
  Rig r;
  const auto waiting = r.lazyNum(7);
  EXPECT_FALSE(collapseLazy(r.vm, waiting));
  EXPECT_FALSE(collapseLazy(r.vm, r.num(3)));
  EXPECT_EQ(r.bodies(), 0U);
  const auto lazy = r.vm.lazyCell(waiting);
  ASSERT_TRUE(lazy);
  EXPECT_FALSE(lazy->done());
}

TEST(VortexLazyTest, AFinishedFunctionDoesNotReadAsUnevaluated) {
  Rig r;
  const auto code = r.closure([&](Code &body, const CellRef result) {
    body.add(OpcodeKind::Add, {r.num(1), r.num(2)}, result);
  });
  // An exported function is made finished, its memo the closure itself.
  const auto made = r.vm.makeLazy(code);
  EXPECT_EQ(heldText(r.core, made), "_lazy");
  r.core.writeValue(made, 0, std::nullopt, CellValue{lazyDone});
  EXPECT_NE(heldText(r.core, made), "_lazy");
}

TEST(VortexLazyTest, UnifyLazyForcesOnlyWhatMeetsAValue) {
  Rig r;
  const auto never    = r.lazyFail();
  const auto variable = r.vlog.makeVar();
  const auto left     = r.vlog.makeTerm("f", std::vector{r.lazyNum(7), never});
  const auto right    = r.vlog.makeTerm("f", std::vector{r.num(7), variable});
  const auto out      = r.slot();
  const auto done     = r.run(
      [&](Code &main) { main.add(OpcodeKind::UnifyLazy, {left, right}, out); });
  ASSERT_TRUE(done.success) << done.errorMessage;
  EXPECT_EQ(r.core.render(r.vm.resultCell(out).value_or(out)), CellValue{true});
  EXPECT_EQ(r.bodies(), 1U);
  EXPECT_EQ(r.vlog.deref(variable), never);
  EXPECT_FALSE(r.vm.lazyCell(variable)->done());
}

TEST(VortexLazyTest, UnifyLazyAnswersFalseForDifferentValues) {
  Rig r;
  const auto left  = r.vlog.makeTerm("f", std::vector{r.lazyNum(7)});
  const auto right = r.vlog.makeTerm("f", std::vector{r.lazyNum(8)});
  const auto out   = r.slot();
  const auto done  = r.run(
      [&](Code &main) { main.add(OpcodeKind::UnifyLazy, {left, right}, out); });
  ASSERT_TRUE(done.success) << done.errorMessage;
  EXPECT_EQ(r.core.render(r.vm.resultCell(out).value_or(out)),
            CellValue{false});
  EXPECT_EQ(r.bodies(), 2U);
}

TEST(VortexLazyTest, UnifyLazyFailsTheGoalWhenABodyFails) {
  Rig r;
  const auto left        = r.vlog.makeTerm("f", std::vector{r.lazyFail()});
  const auto right       = r.vlog.makeTerm("f", std::vector{r.num(1)});
  const auto out         = r.slot();
  const auto alternative = r.vm.mintOpcode(OpcodeKind::Add);
  r.core.bindInput(alternative, r.num(1));
  r.core.bindInput(alternative, r.num(1));
  r.core.bindOutput(alternative, out);
  const auto done = r.run([&](Code &main) {
    main.add(OpcodeKind::Choice, {alternative});
    main.add(OpcodeKind::UnifyLazy, {left, right}, out);
    main.add(OpcodeKind::Halt, {});
    main.append(alternative);
  });
  ASSERT_TRUE(done.success) << done.errorMessage;
  EXPECT_EQ(r.intAt(out), 2);
}

} // namespace
} // namespace zigzag::vortex
