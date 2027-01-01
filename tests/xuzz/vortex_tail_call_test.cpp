// ext.tail-call (vortex-module-abi-extensions.md §8, OAF-25, PR-27): the rows
// TailInvokeFrame and TailApplyClosure, which replace the active frame instead
// of stacking on it.
//
// Two layers. The VM suites build frames by hand and read the activation
// stack, the register tables and the arena, because depth and cells are what
// the extension promises or does not promise (§8.3): constant depth, linear
// cells. The module suites go through the ABI Context, where the extension id
// is the gate (§3.3), budgets and cancellation apply (§8.5), and the sandbox
// profiles decide the two rows (§4.3).
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <variant>
#include <vector>

#include "../support/vortex_abi_fixture.hpp"
#include "common/xanadu/segmented_ops_spool.hpp"
#include "common/xanadu/vortex/module_abi.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_extensions.hpp"
#include "common/xanadu/vortex/module_sandbox.hpp"
#include "common/xanadu/vortex/opcode_table.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "vortex_frame_test_access.hpp"

namespace zigzag::vortex::abi {
namespace {

using test_support::AbiFixture;
using ::testing::HasSubstr;

constexpr std::int64_t kDeepLoop = 1'000'000;

// -- the rows
// ------------------------------------------------------------------

TEST(TailCallRowsTest, TheTwoRowsAreAppendedAndNameTheirExtension) {
  EXPECT_EQ(static_cast<std::size_t>(OpcodeKind::TailInvokeFrame),
            kFirstExtensionOrdinal);
  EXPECT_EQ(static_cast<std::size_t>(OpcodeKind::TailApplyClosure),
            kFirstExtensionOrdinal + 1);
  // The string, scanner, math and scoped-evaluation rows came after, then
  // OAF-23's linked-call, host-request and lazy rows; the last of them closes
  // the table.
  EXPECT_EQ(opcodeCount, static_cast<std::size_t>(OpcodeKind::UnifyLazy) + 1)
      << "a later card appends after these; this pin moves with it";
  for (const auto kind :
       {OpcodeKind::TailInvokeFrame, OpcodeKind::TailApplyClosure}) {
    const auto &row = opcodeInfo(kind);
    EXPECT_EQ(row.extension, "ext.tail-call") << row.identifier;
    EXPECT_EQ(row.extension, kTailCallExtension);
    EXPECT_TRUE(row.requiresService.empty()) << row.identifier;
    EXPECT_FALSE(row.meshRunnable) << row.identifier;
    EXPECT_TRUE(row.meshRefusal.has_value()) << row.identifier;
    EXPECT_EQ(row.out.fixed, 0U) << "a tail call has no outputs of its own";
    EXPECT_FALSE(row.out.variadic()) << row.identifier;
    EXPECT_TRUE(isTailCall(kind)) << row.identifier;
  }
  EXPECT_EQ(opcodeInfo(OpcodeKind::TailInvokeFrame).family, Family::Frame);
  EXPECT_EQ(opcodeInfo(OpcodeKind::TailApplyClosure).family, Family::Closure);
  EXPECT_FALSE(isTailCall(OpcodeKind::InvokeFrame));
  EXPECT_FALSE(isTailCall(OpcodeKind::ApplyClosure));
  EXPECT_EQ(opcodeInfo(OpcodeKind::IsNumber).extension, "")
      << "no core row names an extension";
}

TEST(TailCallRowsTest, NothingPersistedChanged) {
  // Appended rows add integers to the opcode-kind space and change no
  // layout: the ops format, the module manifest and the ABI version stay.
  EXPECT_EQ(xanadu::opsSegmentFormatVersion, 10U);
  EXPECT_EQ(kModuleManifestFormat, 1);
  EXPECT_EQ(kAbiVersion, (AbiVersion{1, 0}));
  EXPECT_EQ(static_cast<int>(OpcodeKind::IsNumber), 110);
}

// -- the sandbox profiles' decisions for the two rows ----------------------

TEST(TailCallSandboxTest, SealedRefusesBothRowsAsNotMeshRunnable) {
  ExtensionRegistry enabled;
  enabled.enable(std::string{kTailCallExtension});
  for (const auto kind :
       {OpcodeKind::TailInvokeFrame, OpcodeKind::TailApplyClosure}) {
    const auto denial =
        rowDenial(opcodeInfo(kind), OpcodeProfile::Sealed, {}, enabled);
    ASSERT_TRUE(denial) << opcodeInfo(kind).identifier;
    EXPECT_EQ(denial->reason, RefusalReason::OpcodeForbidden);
    EXPECT_THAT(denial->why, HasSubstr("sealed mesh allowlist"));
  }
}

TEST(TailCallSandboxTest,
     IsolatedAndFullAdmitBothRowsOnlyWhereTheExtensionIsOn) {
  const ExtensionRegistry none;
  ExtensionRegistry on;
  on.enable(std::string{kTailCallExtension});
  for (const auto kind :
       {OpcodeKind::TailInvokeFrame, OpcodeKind::TailApplyClosure}) {
    const auto &row = opcodeInfo(kind);
    // The golden file classifies the row as a call, like InvokeFrame.
    EXPECT_TRUE(isolatedDecision(kind).allow) << row.identifier;
    EXPECT_EQ(isolatedDecision(kind).reason, "core") << row.identifier;
    for (const auto profile : {OpcodeProfile::Isolated, OpcodeProfile::Full}) {
      const auto off = rowDenial(row, profile, {}, none);
      ASSERT_TRUE(off) << row.identifier << " " << profileName(profile);
      EXPECT_EQ(off->reason, RefusalReason::OpcodeForbidden);
      EXPECT_THAT(off->why, HasSubstr("ext.tail-call"));
      EXPECT_FALSE(rowDenial(row, profile, {}, on))
          << row.identifier << " " << profileName(profile);
    }
  }
}

TEST(TailCallSandboxTest, ARowListIsCheckedAgainstTheProfileByName) {
  const std::vector<OpRow> rows{
      {.op      = 10,
       .ordinal = static_cast<std::int64_t>(OpcodeKind::TailInvokeFrame)},
      {.op      = 11,
       .ordinal = static_cast<std::int64_t>(OpcodeKind::TailApplyClosure)}};
  ExtensionRegistry on;
  on.enable(std::string{kTailCallExtension});
  const auto sealed = checkOpcodeProfile(
      rows, "lib:tail", SandboxProfile{.opcodes = OpcodeProfile::Sealed}, on);
  ASSERT_FALSE(sealed);
  EXPECT_THAT(sealed.error().message,
              testing::AllOf(HasSubstr("lib:tail"), HasSubstr("op 0"),
                             HasSubstr("TailInvokeFrame"),
                             HasSubstr("ordinal 111"), HasSubstr("Sealed")));
  EXPECT_TRUE(checkOpcodeProfile(
      rows, "lib:tail", SandboxProfile{.opcodes = OpcodeProfile::Isolated},
      on));
  EXPECT_FALSE(checkOpcodeProfile(
      rows, "lib:tail", SandboxProfile{.opcodes = OpcodeProfile::Isolated},
      ExtensionRegistry{}));
}

TEST(TailCallSandboxTest, NeitherRowIsLegalInAnInlineTemplate) {
  for (const auto kind :
       {OpcodeKind::TailInvokeFrame, OpcodeKind::TailApplyClosure}) {
    EXPECT_EQ(templateRefusal(opcodeInfo(kind)),
              std::optional{TemplateRefusal::NotMeshRunnable})
        << opcodeInfo(kind).identifier;
    EXPECT_FALSE(templateLegal(opcodeInfo(kind)));
  }
}

// -- the VM ----------------------------------------------------------------

/// A bare engine with the helpers frame programs are built from.
struct Machine {
  ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
  const CellRef zero{arena.makeScalarCell(std::int64_t{0})};
  const CellRef one{arena.makeScalarCell(std::int64_t{1})};

  CellRef cell() { return arena.makeCell(); }
  CellRef num(const std::int64_t value) { return arena.makeScalarCell(value); }
  CellRef text(const char *value) { return arena.makeCell(value); }

  CellRef op(const OpcodeKind kind, const std::vector<CellRef> &inputs = {},
             const std::vector<CellRef> &outputs = {}) {
    const CellRef made = vm.mintOpcode(kind);
    for (const CellRef input : inputs) core.bindInput(made, input);
    for (const CellRef output : outputs) core.bindOutput(made, output);
    return made;
  }
  void next(const CellRef from, const CellRef to) {
    ASSERT_TRUE(arena.link(from, core.dims().spin, DimVector::POS, to));
  }
  /// A frame whose body @p body builds from its reserved descriptor and
  /// answers with the entry op.
  CellRef frame(const std::vector<CellRef> &locals,
                const std::vector<FramePort> &arguments,
                const std::vector<FramePort> &results,
                const std::function<CellRef(CellRef)> &body) {
    const auto reserved = vm.reserveFrameDescriptor();
    EXPECT_TRUE(reserved);
    const CellRef entry = body(*reserved);
    const auto done =
        vm.finalizeFrameDescriptor(*reserved, {.entry         = entry,
                                               .locals        = locals,
                                               .argumentPorts = arguments,
                                               .resultPorts   = results});
    EXPECT_TRUE(done) << done.error().message;
    return *reserved;
  }
  /// A cursor at @p first, with a Halt after the chain.
  CellRef start(const CellRef first) {
    const CellRef halt = op(OpcodeKind::Halt);
    CellRef tail       = first;
    while (const auto following =
               arena.linked(tail, core.dims().spin, DimVector::POS))
      tail = *following;
    next(tail, halt);
    return vm.spawnCursor(first, "tail_call_test");
  }
  std::optional<std::int64_t> answer(const CellRef cursor, const CellRef slot) {
    const auto found = vm.resultCell(cursor, slot);
    if (!found) return std::nullopt;
    const auto value = core.render(*found);
    if (!value) return std::nullopt;
    if (const auto *number = std::get_if<std::int64_t>(&*value)) return *number;
    return std::nullopt;
  }
  /// Frame limits for a loop: @p depth deep, and no ceiling on backing cells,
  /// which is a cumulative count and would end a long loop before its own
  /// budget does.
  void limit(const std::size_t depth) {
    auto limits            = vm.frameLimits();
    limits.maxDepth        = depth;
    limits.maxBackingCells = std::numeric_limits<std::size_t>::max();
    vm.setFrameLimits(limits);
  }

  /// `count(n, acc)`: the number of steps down from n, by tail call or, for the
  /// comparison, by a call that stacks.
  CellRef countFrame(const bool tail) {
    const CellRef n = cell(), acc = cell(), nextN = cell(), nextAcc = cell(),
                  res = cell();
    return frame(
        {n, acc, nextN, nextAcc, res},
        {{n, FramePortKind::Cell}, {acc, FramePortKind::Cell}},
        {{res, FramePortKind::Cell}}, [&](const CellRef self) {
          const CellRef done = op(OpcodeKind::CopyCellRefs, {acc}, {res});
          next(done, op(OpcodeKind::ReturnFrame, {self}));
          const CellRef eq  = op(OpcodeKind::Eq, {n, zero}, {res});
          const CellRef br  = op(OpcodeKind::Branch, {res, done});
          const CellRef sub = op(OpcodeKind::Sub, {n, one}, {nextN});
          const CellRef add = op(OpcodeKind::Add, {acc, one}, {nextAcc});
          next(eq, br);
          next(br, sub);
          next(sub, add);
          if (tail) {
            next(add, op(OpcodeKind::TailInvokeFrame, {self, nextN, nextAcc}));
          } else {
            const CellRef call =
                op(OpcodeKind::InvokeFrame, {self, nextN, nextAcc}, {res});
            next(add, call);
            next(call, op(OpcodeKind::ReturnFrame, {self}));
          }
          return eq;
        });
  }
  /// A frame whose whole body is a tail call of itself.
  CellRef spinFrame() {
    const CellRef x = cell(), res = cell();
    return frame({x, res}, {{x, FramePortKind::Cell}},
                 {{res, FramePortKind::Cell}}, [&](const CellRef self) {
                   return op(OpcodeKind::TailInvokeFrame, {self, x});
                 });
  }
  /// The call of @p callee with @p arguments from a bare cursor.
  struct Call {
    CellRef cursor;
    CellRef out;
  };
  Call call(const CellRef callee, const std::vector<CellRef> &arguments) {
    const CellRef out = cell();
    std::vector<CellRef> inputs{callee};
    inputs.insert(inputs.end(), arguments.begin(), arguments.end());
    return {start(op(OpcodeKind::InvokeFrame, inputs, {out})), out};
  }
};

// The loop only has to outrun the one-frame limit it runs under, not reach a
// million iterations (kDeepLoop, which the ABI tests below still use): 2,000
// is far past a depth of 1 and still pins the five-cells-per-iteration growth.
constexpr std::int64_t kModestLoop = 2'000;

TEST(TailCallVmTest, ADeepSelfTailLoopRunsAtConstantActivationDepth) {
  Machine m;
  // One frame at most: a call that stacked a second would fail at once.
  m.limit(1);
  const CellRef loop = m.countFrame(true);
  const auto call    = m.call(loop, {m.num(kModestLoop), m.num(0)});
  const auto before  = m.arena.cellCount();
  const auto run     = m.vm.run(call.cursor, 100'000'000);
  ASSERT_TRUE(run.success) << run.errorMessage;
  EXPECT_EQ(m.answer(call.cursor, call.out), kModestLoop);
  EXPECT_EQ(m.vm.activationDepth(call.cursor), 0U);
  EXPECT_FALSE(m.vm.hasActiveFrames());
  // §8.3: depth is constant and cells are not. Every iteration minted a
  // backing cell for each of the five locals, and nothing freed one.
  EXPECT_GE(m.arena.cellCount() - before,
            static_cast<std::size_t>(kModestLoop) * 5);
}

TEST(TailCallVmTest, TheStackNeverGrowsWhileTheLoopRuns) {
  Machine m;
  const CellRef loop  = m.countFrame(true);
  const auto call     = m.call(loop, {m.num(50), m.num(0)});
  std::size_t deepest = 0;
  std::size_t tails   = 0;
  for (std::size_t steps = 0; steps < 1000; ++steps) {
    const auto pc = m.vm.getCursorOpcode(call.cursor);
    if (!pc) break;
    const auto kind = m.vm.getOpcodeKind(*pc);
    if (kind == OpcodeKind::Halt) break;
    if (kind == OpcodeKind::TailInvokeFrame) ++tails;
    const auto stepped = m.vm.step(call.cursor);
    ASSERT_TRUE(stepped.success) << stepped.errorMessage;
    deepest = std::max(deepest, m.vm.activationDepth(call.cursor));
  }
  EXPECT_EQ(tails, 50U);
  EXPECT_EQ(deepest, 1U);
  EXPECT_EQ(m.answer(call.cursor, call.out), 50);
}

TEST(TailCallVmTest, TheSameRecursionByInvokeFrameFailsAtTheDepthLimit) {
  Machine stacked;
  const auto plain = stacked.call(stacked.countFrame(false),
                                  {stacked.num(10'000), stacked.num(0)});
  const auto fails = stacked.vm.run(plain.cursor, 10'000'000);
  ASSERT_FALSE(fails.success);
  EXPECT_THAT(fails.errorMessage,
              HasSubstr("activation frame depth limit exceeded"));
  EXPECT_EQ(fails.budgetDimension(), BudgetDimension::Depth);

  Machine tail;
  const auto fine =
      tail.call(tail.countFrame(true), {tail.num(10'000), tail.num(0)});
  const auto passes = tail.vm.run(fine.cursor, 10'000'000);
  ASSERT_TRUE(passes.success) << passes.errorMessage;
  EXPECT_EQ(tail.answer(fine.cursor, fine.out), 10'000)
      << "the default depth limit is 128";
  EXPECT_EQ(tail.vm.frameLimits().maxDepth, 128U);
}

/// `isEven(n)` and `isOdd(n)` by tail calls of each other.
struct EvenOdd {
  CellRef even, odd;
};

EvenOdd evenOdd(Machine &m) {
  const auto evenSelf = m.vm.reserveFrameDescriptor();
  const auto oddSelf  = m.vm.reserveFrameDescriptor();
  EXPECT_TRUE(evenSelf && oddSelf);
  const auto define = [&](const CellRef self, const CellRef other,
                          const CellRef base) {
    const CellRef n = m.cell(), nextN = m.cell(), res = m.cell();
    const CellRef done = m.op(OpcodeKind::CopyCellRefs, {base}, {res});
    m.next(done, m.op(OpcodeKind::ReturnFrame, {self}));
    const CellRef eq   = m.op(OpcodeKind::Eq, {n, m.zero}, {res});
    const CellRef br   = m.op(OpcodeKind::Branch, {res, done});
    const CellRef sub  = m.op(OpcodeKind::Sub, {n, m.one}, {nextN});
    const CellRef tail = m.op(OpcodeKind::TailInvokeFrame, {other, nextN});
    m.next(eq, br);
    m.next(br, sub);
    m.next(sub, tail);
    const auto finished = m.vm.finalizeFrameDescriptor(
        self, {.entry         = eq,
               .locals        = {n, nextN, res},
               .argumentPorts = {{n, FramePortKind::Cell}},
               .resultPorts   = {{res, FramePortKind::Cell}}});
    EXPECT_TRUE(finished) << finished.error().message;
  };
  define(*evenSelf, *oddSelf, m.one);
  define(*oddSelf, *evenSelf, m.zero);
  return {*evenSelf, *oddSelf};
}

TEST(TailCallVmTest, MutualTailCallsAlternateAtConstantDepth) {
  for (const auto &[n, even] : {std::pair{std::int64_t{100'000}, 1},
                                std::pair{std::int64_t{100'001}, 0}}) {
    Machine m;
    m.limit(1);
    const auto frames = evenOdd(m);
    const auto call   = m.call(frames.even, {m.num(n)});
    const auto run    = m.vm.run(call.cursor, 10'000'000);
    ASSERT_TRUE(run.success) << run.errorMessage;
    EXPECT_EQ(m.answer(call.cursor, call.out), even) << n;
    const auto odd = m.call(frames.odd, {m.num(n)});
    ASSERT_TRUE(m.vm.run(odd.cursor, 10'000'000).success);
    EXPECT_EQ(m.answer(odd.cursor, odd.out), 1 - even) << n;
  }
}

TEST(TailCallVmTest, TheResultReachesTheCallersSlotAndItsContinuation) {
  Machine m;
  const CellRef loop = m.countFrame(true);
  const CellRef out = m.cell(), after = m.cell();
  const CellRef call =
      m.op(OpcodeKind::InvokeFrame, {loop, m.num(1000), m.num(5)}, {out});
  const CellRef then = m.op(OpcodeKind::Add, {out, m.one}, {after});
  m.next(call, then);
  const CellRef cursor = m.start(call);
  const auto run       = m.vm.run(cursor, 1'000'000);
  ASSERT_TRUE(run.success) << run.errorMessage;
  // The callee that finished was the one the chain ended in, and it returned
  // to the continuation of the first call.
  EXPECT_EQ(m.answer(cursor, out), 1005);
  EXPECT_EQ(m.answer(cursor, after), 1006);
}

TEST(TailCallVmTest, AStreamResultForwardsToTheOriginalCaller) {
  Machine m;
  const CellRef a = m.cell(), r = m.cell();
  const CellRef echo =
      m.frame({a, r}, {{a, FramePortKind::Stream}},
              {{r, FramePortKind::Stream}}, [&](const CellRef self) {
                const CellRef append = m.op(OpcodeKind::StreamAppend, {a}, {r});
                m.next(append, m.op(OpcodeKind::ReturnFrame, {self}));
                return append;
              });
  const CellRef b = m.cell(), s = m.cell();
  const CellRef forward =
      m.frame({b, s}, {{b, FramePortKind::Stream}},
              {{s, FramePortKind::Stream}}, [&](const CellRef) {
                return m.op(OpcodeKind::TailInvokeFrame, {echo, b});
              });

  const CellRef x = m.text("x"), y = m.text("y");
  const CellRef stream = m.cell(), out = m.cell();
  const CellRef build = m.op(OpcodeKind::StreamAppend, {x, y}, {stream});
  const CellRef call  = m.op(OpcodeKind::InvokeFrame, {forward, stream}, {out});
  m.next(build, call);
  const CellRef cursor = m.start(build);
  const auto run       = m.vm.run(cursor, 1000);
  ASSERT_TRUE(run.success) << run.errorMessage;
  EXPECT_EQ(m.vm.resultCells(cursor, out), (std::vector<CellRef>{x, y}));
  EXPECT_EQ(m.vm.activationDepth(cursor), 0U);
}

// -- closures --------------------------------------------------------------

/// A closure over @p frame whose formals are the frame's applied inputs.
CellRef appliedClosure(Machine &m, const CellRef frame,
                       const std::size_t formals,
                       const std::vector<std::string> &names) {
  std::vector<ClosureFrameInput> inputs;
  for (std::size_t index = 0; index < formals; ++index)
    inputs.push_back({ClosureInputSource::Applied, index});
  std::vector<std::optional<std::string>> formalNames;
  for (const auto &name : names) formalNames.emplace_back(name);
  const auto made = m.vm.makeClosureDescriptor(
      ClosureDescriptorSpec{.frameDescriptor = frame,
                            .minFormalCount  = formals,
                            .maxFormalCount  = formals,
                            .frameInputs     = inputs,
                            .formalNames     = formalNames});
  EXPECT_TRUE(made) << made.error().message;
  return *made;
}

TEST(TailCallVmTest, ADeepLoopThroughTailApplyClosureRunsAtConstantDepth) {
  Machine m;
  m.limit(1);
  const CellRef mode =
      m.num(static_cast<std::int64_t>(ClosureCallMode::Explicit));
  const CellRef two = m.num(2), name = m.text("");
  const CellRef h = m.cell(), n = m.cell(), nextN = m.cell(), ctx = m.cell(),
                res = m.cell();
  // `h` is the closure itself, passed along so the body can apply it again.
  const CellRef frame =
      m.frame({h, n, nextN, ctx, res},
              {{h, FramePortKind::Cell}, {n, FramePortKind::Cell}},
              {{res, FramePortKind::Cell}}, [&](const CellRef self) {
                const CellRef done = m.op(OpcodeKind::CopyCellRefs, {n}, {res});
                m.next(done, m.op(OpcodeKind::ReturnFrame, {self}));
                const CellRef eq  = m.op(OpcodeKind::Eq, {n, m.zero}, {res});
                const CellRef br  = m.op(OpcodeKind::Branch, {res, done});
                const CellRef sub = m.op(OpcodeKind::Sub, {n, m.one}, {nextN});
                const CellRef tail =
                    m.op(OpcodeKind::TailApplyClosure,
                         {h, mode, ctx, two, name, h, name, nextN});
                m.next(eq, br);
                m.next(br, sub);
                m.next(sub, tail);
                return eq;
              });
  const CellRef descriptor = appliedClosure(m, frame, 2, {"h", "n"});
  const CellRef handle = m.cell(), out = m.cell(), outerCtx = m.cell();
  const CellRef create =
      m.op(OpcodeKind::CreateClosure, {descriptor}, {handle});
  constexpr std::int64_t iterations = 20'000;
  const CellRef apply =
      m.op(OpcodeKind::ApplyClosure,
           {handle, mode, outerCtx, two, name, handle, name, m.num(iterations)},
           {out});
  m.next(create, apply);
  const CellRef cursor = m.start(create);
  const auto run       = m.vm.run(cursor, 10'000'000);
  ASSERT_TRUE(run.success) << run.errorMessage;
  EXPECT_EQ(m.answer(cursor, out), 0) << "n counted down to zero";
  EXPECT_FALSE(m.vm.hasActiveFrames());
}

TEST(TailCallVmTest, ATailAppliedClosureSeesItsCapturesAfterThePop) {
  Machine m;
  // The closure adds what it captured to what it is applied to.
  const CellRef c = m.cell(), a = m.cell(), r = m.cell();
  const CellRef inner =
      m.frame({c, a, r}, {{c, FramePortKind::Cell}, {a, FramePortKind::Cell}},
              {{r, FramePortKind::Cell}}, [&](const CellRef self) {
                const CellRef add = m.op(OpcodeKind::Add, {c, a}, {r});
                m.next(add, m.op(OpcodeKind::ReturnFrame, {self}));
                return add;
              });
  const auto made = m.vm.makeClosureDescriptor(ClosureDescriptorSpec{
      .frameDescriptor    = inner,
      .captureStreamCount = 1,
      .minFormalCount     = 1,
      .maxFormalCount     = 1,
      .frameInputs        = {{ClosureInputSource::Capture, 0},
                             {ClosureInputSource::Applied, 0}},
      .formalNames        = std::vector<std::optional<std::string>>{"a"}});
  ASSERT_TRUE(made) << made.error().message;

  // The outer frame computes a local, captures it, and tail-applies. After
  // the pop the local's backing cell is gone from every table; the cell it
  // held is the closure's capture.
  const CellRef mode =
      m.num(static_cast<std::int64_t>(ClosureCallMode::Explicit));
  const CellRef one = m.num(1), name = m.text(""), five = m.num(5);
  const CellRef x = m.cell(), t = m.cell(), h = m.cell(), ctx = m.cell(),
                res   = m.cell();
  const CellRef outer = m.frame(
      {x, t, h, ctx, res}, {{x, FramePortKind::Cell}},
      {{res, FramePortKind::Cell}}, [&](const CellRef) {
        const CellRef bump   = m.op(OpcodeKind::Add, {x, m.one}, {t});
        const CellRef create = m.op(OpcodeKind::CreateClosure, {*made, t}, {h});
        const CellRef tail =
            m.op(OpcodeKind::TailApplyClosure, {h, mode, ctx, one, name, five});
        m.next(bump, create);
        m.next(create, tail);
        return bump;
      });
  const auto call = m.call(outer, {m.num(36)});
  const auto run  = m.vm.run(call.cursor, 1000);
  ASSERT_TRUE(run.success) << run.errorMessage;
  EXPECT_EQ(m.answer(call.cursor, call.out), 42) << "(36 + 1) + 5";
  EXPECT_EQ(m.vm.activationDepth(call.cursor), 0U);
}

// -- ext.tail-call.cell-result (TAILGEN-b) ------------------------------------

/// A Cell-result frame `id(a) -> r` whose body copies a to r.
CellRef cellIdentity(Machine &m) {
  const CellRef a = m.cell(), r = m.cell();
  return m.frame({a, r}, {{a, FramePortKind::Cell}}, {{r, FramePortKind::Cell}},
                 [&](const CellRef self) {
                   const CellRef copy =
                       m.op(OpcodeKind::CopyCellRefs, {a}, {r});
                   m.next(copy, m.op(OpcodeKind::ReturnFrame, {self}));
                   return copy;
                 });
}

TEST(TailCallCellResultTest, ACellClosureReplacingAStreamFrameAnswersAStream) {
  Machine m;
  m.limit(1); // the tail call must not stack: one frame is all there is
  const CellRef mode =
      m.num(static_cast<std::int64_t>(ClosureCallMode::Explicit));
  const CellRef one = m.num(1), name = m.text("");
  const CellRef inner      = cellIdentity(m);
  const CellRef descriptor = appliedClosure(m, inner, 1, {"a"});

  // `outer(h, x) -> Stream`: clears its result as VQL's frames do, then
  // tail-applies the closure h to x.
  const CellRef h = m.cell(), x = m.cell(), ctx = m.cell(), res = m.cell();
  const CellRef outer = m.frame(
      {h, x, ctx, res}, {{h, FramePortKind::Cell}, {x, FramePortKind::Cell}},
      {{res, FramePortKind::Stream}}, [&](const CellRef) {
        const CellRef clear = m.op(OpcodeKind::StreamClear, {}, {res});
        m.next(clear, m.op(OpcodeKind::TailApplyClosure,
                           {h, mode, ctx, one, name, x}));
        return clear;
      });
  const CellRef seven  = m.num(7);
  const CellRef handle = m.cell(), out = m.cell();
  const CellRef create =
      m.op(OpcodeKind::CreateClosure, {descriptor}, {handle});
  const CellRef call =
      m.op(OpcodeKind::InvokeFrame, {outer, handle, seven}, {out});
  m.next(create, call);
  const CellRef cursor = m.start(create);
  const auto run       = m.vm.run(cursor, 1000);
  ASSERT_TRUE(run.success) << run.errorMessage;
  // Written as a Cell it would sit beside the cleared stream and be lost.
  EXPECT_EQ(m.vm.resultCells(cursor, out), std::vector<CellRef>{seven});
  EXPECT_EQ(m.vm.activationDepth(cursor), 0U);
}

TEST(TailCallCellResultTest,
     ACellCalleeThatAnswersNothingAnswersAnEmptyStream) {
  Machine m;
  const CellRef a = m.cell(), r = m.cell();
  // Returns without writing r: a Cell of zero cells.
  const CellRef none =
      m.frame({a, r}, {{a, FramePortKind::Cell}}, {{r, FramePortKind::Cell}},
              [&](const CellRef self) {
                return m.op(OpcodeKind::ReturnFrame, {self});
              });
  const CellRef x = m.cell(), res = m.cell();
  const CellRef outer =
      m.frame({x, res}, {{x, FramePortKind::Cell}},
              {{res, FramePortKind::Stream}}, [&](const CellRef) {
                return m.op(OpcodeKind::TailInvokeFrame, {none, x});
              });
  const auto call = m.call(outer, {m.num(1)});
  const auto run  = m.vm.run(call.cursor, 1000);
  ASSERT_TRUE(run.success) << run.errorMessage;
  EXPECT_TRUE(m.vm.resultCells(call.cursor, call.out).empty());
}

TEST(TailCallCellResultTest, AChainOfStreamCellCellKeepsAskingForAStream) {
  Machine m;
  const CellRef inner = cellIdentity(m);
  // mid(y) -> Cell tail-calls inner; it is itself a replacement of a Stream
  // frame, so the kind its own caller reads is forwarded to inner.
  const CellRef y = m.cell(), mr = m.cell();
  const CellRef mid =
      m.frame({y, mr}, {{y, FramePortKind::Cell}}, {{mr, FramePortKind::Cell}},
              [&](const CellRef) {
                return m.op(OpcodeKind::TailInvokeFrame, {inner, y});
              });
  const CellRef x = m.cell(), res = m.cell();
  const CellRef outer =
      m.frame({x, res}, {{x, FramePortKind::Cell}},
              {{res, FramePortKind::Stream}}, [&](const CellRef) {
                const CellRef clear = m.op(OpcodeKind::StreamClear, {}, {res});
                m.next(clear, m.op(OpcodeKind::TailInvokeFrame, {mid, x}));
                return clear;
              });
  m.limit(1);
  const CellRef nine = m.num(9);
  const auto call    = m.call(outer, {nine});
  const auto run     = m.vm.run(call.cursor, 1000);
  ASSERT_TRUE(run.success) << run.errorMessage;
  EXPECT_EQ(m.vm.resultCells(call.cursor, call.out),
            std::vector<CellRef>{nine});
  EXPECT_EQ(m.vm.activationDepth(call.cursor), 0U);
}

TEST(TailCallCellResultTest, AChoicePointBeforeTheTailCallRestoresTheFrame) {
  Machine m;
  // G fails; H answers its argument as a Cell.
  const CellRef gx = m.cell(), gr = m.cell();
  const CellRef g =
      m.frame({gx, gr}, {{gx, FramePortKind::Cell}},
              {{gr, FramePortKind::Cell}}, [&](const CellRef self) {
                const CellRef fail = m.op(OpcodeKind::Fail);
                m.next(fail, m.op(OpcodeKind::ReturnFrame, {self}));
                return fail;
              });
  const CellRef h = cellIdentity(m);
  // F(x) -> Stream: first tail-calls G (which fails and backtracks into F),
  // then, restored, tail-calls H. Had the first replacement leaked its
  // expected kinds into the restored frame, H's result would be mis-written.
  const CellRef x = m.cell(), r = m.cell();
  CellRef alternative{};
  const CellRef f =
      m.frame({x, r}, {{x, FramePortKind::Cell}}, {{r, FramePortKind::Stream}},
              [&](const CellRef) {
                const CellRef clear = m.op(OpcodeKind::StreamClear, {}, {r});
                const CellRef first = m.op(OpcodeKind::TailInvokeFrame, {g, x});
                alternative         = m.op(OpcodeKind::TailInvokeFrame, {h, x});
                m.next(clear, first);
                return clear;
              });
  const CellRef five = m.num(5), out = m.cell();
  const CellRef call   = m.op(OpcodeKind::InvokeFrame, {f, five}, {out});
  const CellRef cursor = m.start(call);
  ASSERT_TRUE(m.vm.step(cursor).success); // the call: F is the active frame
  ASSERT_TRUE(m.vm.step(cursor).success); // F's StreamClear
  m.vm.pushChoicePoint(cursor, alternative);
  const auto run = m.vm.run(cursor, 100);
  ASSERT_TRUE(run.success) << run.errorMessage;
  EXPECT_EQ(m.vm.resultCells(cursor, out), std::vector<CellRef>{five});
  EXPECT_EQ(m.vm.activationDepth(cursor), 0U);
}

// -- refusals ----------------------------------------------------------------

/// Steps @p cursor until its next op is a tail row, and answers the failure of
/// that step, with the VM's tables and the arena as they were before it.
struct Refused {
  ExecutionResult result;
  std::string tablesBefore;
  std::string tablesAfter;
  std::size_t cellsBefore{};
  std::size_t cellsAfter{};
};

Refused stepTheTailCall(Machine &m, const CellRef cursor) {
  for (std::size_t guard = 0; guard < 1000; ++guard) {
    const auto pc = m.vm.getCursorOpcode(cursor);
    EXPECT_TRUE(pc);
    if (!pc) break;
    const auto kind = m.vm.getOpcodeKind(*pc);
    if (kind && isTailCall(*kind)) break;
    const auto stepped = m.vm.step(cursor);
    EXPECT_TRUE(stepped.success) << stepped.errorMessage;
    if (!stepped.success) break;
  }
  Refused out;
  out.tablesBefore = FrameTestAccess::digest(m.vm);
  out.cellsBefore  = m.arena.cellCount();
  out.result       = m.vm.step(cursor);
  out.tablesAfter  = FrameTestAccess::digest(m.vm);
  out.cellsAfter   = m.arena.cellCount();
  return out;
}

/// One section of FrameTestAccess::digest, by name.
std::string digestRow(const std::string &digest, const std::string &name) {
  const auto begin = digest.find(name + "|");
  if (begin == std::string::npos) return {};
  return digest.substr(begin, digest.find('\n', begin) - begin);
}

void expectRefusedUntouched(const Refused &refused, const char *needle) {
  EXPECT_FALSE(refused.result.success)
      << "expected a refusal naming " << needle;
  EXPECT_THAT(refused.result.errorMessage, HasSubstr(needle));
  EXPECT_EQ(refused.tablesAfter, refused.tablesBefore)
      << "a refused tail call changed the VM";
  EXPECT_EQ(refused.cellsAfter, refused.cellsBefore);
}

/// A frame `callee(x) -> r` whose body is `Copy x -> r; ReturnFrame`.
CellRef identityFrame(Machine &m, const std::size_t results = 1,
                      const FramePortKind kind = FramePortKind::Cell) {
  const CellRef x = m.cell();
  std::vector<CellRef> locals{x};
  std::vector<FramePort> outs;
  for (std::size_t index = 0; index < results; ++index) {
    locals.push_back(m.cell());
    outs.push_back({locals.back(), kind});
  }
  return m.frame(locals, {{x, FramePortKind::Cell}}, outs,
                 [&](const CellRef self) {
                   const CellRef copy = m.op(kind == FramePortKind::Cell
                                                 ? OpcodeKind::CopyCellRefs
                                                 : OpcodeKind::StreamAppend,
                                             {x}, {locals[1]});
                   m.next(copy, m.op(OpcodeKind::ReturnFrame, {self}));
                   return copy;
                 });
}

/// A frame `outer(x)` whose body is @p prologue (when given) then a tail call
/// of @p callee with @p actuals copies of x, run from a bare cursor up to the
/// tail call. @p decorate may change the tail op once the frame exists.
struct FromFrame {
  std::vector<FramePortKind> results{FramePortKind::Cell};
  std::function<CellRef()> prologue;
  std::function<void(CellRef)> decorate;
};

Refused callFromFrame(Machine &m, const CellRef callee,
                      const std::size_t actuals, const FromFrame &shape = {}) {
  const CellRef x = m.cell();
  std::vector<CellRef> locals{x};
  std::vector<FramePort> outs;
  for (const auto kind : shape.results) {
    locals.push_back(m.cell());
    outs.push_back({locals.back(), kind});
  }
  CellRef tail{};
  const CellRef outer =
      m.frame(locals, {{x, FramePortKind::Cell}}, outs, [&](const CellRef) {
        std::vector<CellRef> inputs{callee};
        for (std::size_t index = 0; index < actuals; ++index)
          inputs.push_back(x);
        tail = m.op(OpcodeKind::TailInvokeFrame, inputs);
        if (!shape.prologue) return tail;
        const CellRef first = shape.prologue();
        CellRef last        = first;
        while (const auto following =
                   m.arena.linked(last, m.core.dims().spin, DimVector::POS))
          last = *following;
        m.next(last, tail);
        return first;
      });
  if (shape.decorate) shape.decorate(tail);
  std::vector<CellRef> sinks;
  for (std::size_t index = 0; index < outs.size(); ++index)
    sinks.push_back(m.cell());
  const CellRef call = m.op(OpcodeKind::InvokeFrame, {outer, m.num(7)}, sinks);
  const CellRef cursor = m.start(call);
  return stepTheTailCall(m, cursor);
}

TEST(TailCallVmRefusalTest, ATailCallOutsideAnyFrameIsRefused) {
  Machine m;
  const CellRef callee = identityFrame(m);
  const CellRef tail   = m.op(OpcodeKind::TailInvokeFrame, {callee, m.num(1)});
  // No Halt after it: a tail row ends its frame and has no successor.
  const CellRef cursor = m.vm.spawnCursor(tail, "tail_call_test");
  const auto refused   = stepTheTailCall(m, cursor);
  expectRefusedUntouched(refused, "requires an active frame");
  EXPECT_THAT(refused.result.errorMessage, HasSubstr("TailInvokeFrame"));
}

TEST(TailCallVmRefusalTest, WrongArityIsRefusedByName) {
  Machine m;
  const CellRef callee = identityFrame(m);
  const auto refused   = callFromFrame(m, callee, 2);
  expectRefusedUntouched(refused, "port arity does not match its descriptor");
  EXPECT_THAT(refused.result.errorMessage, HasSubstr("TailInvokeFrame"));
}

TEST(TailCallVmRefusalTest, AResultPortCountMismatchIsRefused) {
  Machine m;
  const CellRef callee = identityFrame(m, 2);
  const auto refused   = callFromFrame(m, callee, 1);
  expectRefusedUntouched(refused, "callee has 2 result port(s)");
}

TEST(TailCallVmRefusalTest, AResultPortKindMismatchIsRefused) {
  Machine m;
  // The replaced frame answers a Cell, the callee a Stream: the reverse of
  // ext.tail-call.cell-result stays refused, naming the direction.
  const CellRef callee = identityFrame(m, 1, FramePortKind::Stream);
  const auto refused   = callFromFrame(m, callee, 1);
  expectRefusedUntouched(refused, "returns a stream where the replaced "
                                  "frame's caller reads a cell");
}

TEST(TailCallVmRefusalTest, ATailRowWithASuccessorIsRefusedWhereItRuns) {
  Machine m;
  const CellRef callee = identityFrame(m);
  const auto refused =
      callFromFrame(m, callee, 1, {.decorate = [&](const CellRef tail) {
                      m.next(tail, m.op(OpcodeKind::ReturnFrame, {callee}));
                    }});
  expectRefusedUntouched(refused, "cannot have a successor");
}

TEST(TailCallVmRefusalTest, ATailRowWithOutputsIsRefused) {
  Machine m;
  const CellRef callee = identityFrame(m);
  const auto refused =
      callFromFrame(m, callee, 1, {.decorate = [&](const CellRef tail) {
                      m.core.bindOutput(tail, m.cell());
                    }});
  expectRefusedUntouched(refused, "has no outputs");
}

TEST(TailCallVmRefusalTest, AnOwnedMutationGroupIsNamed) {
  Machine m;
  const CellRef callee = identityFrame(m);
  const auto refused   = callFromFrame(
      m, callee, 1, {.prologue = [&] {
        return m.op(OpcodeKind::BeginMutationGroup, {}, {m.cell()});
      }});
  // Any failed step aborts the cursor's open groups, which is why this case
  // does not ask for tables identical to before: the group's own token goes.
  EXPECT_FALSE(refused.result.success);
  EXPECT_THAT(refused.result.errorMessage, HasSubstr("owned mutation group"));
  EXPECT_THAT(refused.result.errorMessage, HasSubstr("TailInvokeFrame"));
  EXPECT_EQ(digestRow(refused.tablesAfter, "activationFrames"),
            digestRow(refused.tablesBefore, "activationFrames"))
      << "the replaced frame is still the active one";
}

TEST(TailCallVmRefusalTest, AnOwnedActiveGuardIsNamed) {
  Machine m;
  const CellRef callee = identityFrame(m);
  // The validator frame is built as the guard tests build theirs.
  const CellRef g = m.cell(), b = m.cell(), result = m.cell();
  const CellRef copy = m.op(OpcodeKind::CopyCellRefs, {b}, {result});
  const CellRef ret  = m.op(OpcodeKind::ReturnFrame);
  m.next(copy, ret);
  const auto validator = m.vm.makeFrameDescriptor(FrameDescriptorSpec{
      .entry         = copy,
      .locals        = {g, b, result},
      .argumentPorts = {{g, FramePortKind::Cell}, {b, FramePortKind::Cell}},
      .resultPorts   = {{result, FramePortKind::Cell}}});
  ASSERT_TRUE(validator);
  m.core.bindInput(ret, *validator);
  const auto refused =
      callFromFrame(m, callee, 1, {.prologue = [&] {
                      return m.op(OpcodeKind::PushGuard,
                                  {*validator, m.text("a guard"), m.cell(),
                                   m.arena.makeScalarCell(true)},
                                  {m.cell()});
                    }});
  expectRefusedUntouched(refused, "owned guard active");
}

TEST(TailCallVmRefusalTest, AnOwnedGuardScopeIsNamed) {
  Machine m;
  const CellRef callee = identityFrame(m);
  const auto refused =
      callFromFrame(m, callee, 1, {.prologue = [&] {
                      return m.op(OpcodeKind::OpenGuardScope, {}, {m.cell()});
                    }});
  expectRefusedUntouched(refused, "owned guard scope");
}

TEST(TailCallVmRefusalTest,
     ATailApplyClosureOutsideAFrameOrOutOfArityIsRefused) {
  Machine m;
  const CellRef mode =
      m.num(static_cast<std::int64_t>(ClosureCallMode::Explicit));
  const CellRef x = m.cell(), r = m.cell();
  const CellRef body =
      m.frame({x, r}, {{x, FramePortKind::Cell}}, {{r, FramePortKind::Cell}},
              [&](const CellRef self) {
                const CellRef copy = m.op(OpcodeKind::CopyCellRefs, {x}, {r});
                m.next(copy, m.op(OpcodeKind::ReturnFrame, {self}));
                return copy;
              });
  const CellRef descriptor = appliedClosure(m, body, 1, {"x"});
  const CellRef handle = m.cell(), ctx = m.cell(), name = m.text("");
  const CellRef create =
      m.op(OpcodeKind::CreateClosure, {descriptor}, {handle});
  const CellRef bare = m.op(OpcodeKind::TailApplyClosure,
                            {handle, mode, ctx, m.num(1), name, m.num(3)});
  m.next(create, bare);
  const auto outside =
      stepTheTailCall(m, m.vm.spawnCursor(create, "tail_call_test"));
  expectRefusedUntouched(outside, "requires an active frame");
  EXPECT_THAT(outside.result.errorMessage, HasSubstr("TailApplyClosure"));

  // Inside a frame, with two actuals for a one-formal closure.
  Machine n;
  const CellRef nx = n.cell(), nr = n.cell();
  const CellRef nbody =
      n.frame({nx, nr}, {{nx, FramePortKind::Cell}},
              {{nr, FramePortKind::Cell}}, [&](const CellRef self) {
                const CellRef copy = n.op(OpcodeKind::CopyCellRefs, {nx}, {nr});
                n.next(copy, n.op(OpcodeKind::ReturnFrame, {self}));
                return copy;
              });
  const CellRef ndescriptor = appliedClosure(n, nbody, 1, {"x"});
  const CellRef nmode =
      n.num(static_cast<std::int64_t>(ClosureCallMode::Explicit));
  const CellRef h = n.cell(), c = n.cell(), nm = n.text(""), ores = n.cell();
  const CellRef outer = n.frame(
      {h, c, ores}, {}, {{ores, FramePortKind::Cell}}, [&](const CellRef) {
        const CellRef create =
            n.op(OpcodeKind::CreateClosure, {ndescriptor}, {h});
        const CellRef tail =
            n.op(OpcodeKind::TailApplyClosure,
                 {h, nmode, c, n.num(2), nm, n.num(1), nm, n.num(2)});
        n.next(create, tail);
        return create;
      });
  const auto call  = n.call(outer, {});
  const auto arity = stepTheTailCall(n, call.cursor);
  expectRefusedUntouched(arity, "supplies more actuals than formal slots");
}

// -- backtracking, faults and stops
// --------------------------------------------

TEST(TailCallVmTest, BacktrackingRestoresTheFrameTheTailCallReplaced) {
  Machine m;
  // F(x) tail-calls G, which fails. A choice point taken inside F, before the
  // tail call, resumes F's alternative with F's frame back on the stack.
  const CellRef gx = m.cell(), gr = m.cell();
  const CellRef g =
      m.frame({gx, gr}, {{gx, FramePortKind::Cell}},
              {{gr, FramePortKind::Cell}}, [&](const CellRef self) {
                const CellRef fail = m.op(OpcodeKind::Fail);
                m.next(fail, m.op(OpcodeKind::ReturnFrame, {self}));
                return fail;
              });
  const CellRef x = m.cell(), r = m.cell();
  CellRef alternative{};
  const CellRef f =
      m.frame({x, r}, {{x, FramePortKind::Cell}}, {{r, FramePortKind::Cell}},
              [&](const CellRef self) {
                const CellRef tail = m.op(OpcodeKind::TailInvokeFrame, {g, x});
                alternative        = m.op(OpcodeKind::CopyCellRefs, {x}, {r});
                m.next(alternative, m.op(OpcodeKind::ReturnFrame, {self}));
                return tail;
              });
  const CellRef seven  = m.num(7);
  const CellRef out    = m.cell();
  const CellRef call   = m.op(OpcodeKind::InvokeFrame, {f, seven}, {out});
  const CellRef cursor = m.start(call);
  ASSERT_TRUE(m.vm.step(cursor).success);
  ASSERT_EQ(m.vm.activationDepth(cursor), 1U);
  m.vm.pushChoicePoint(cursor, alternative);
  const auto run = m.vm.run(cursor, 100);
  ASSERT_TRUE(run.success) << run.errorMessage;
  EXPECT_EQ(m.answer(cursor, out), 7) << "the alternative ran inside F";
  EXPECT_EQ(m.vm.activationDepth(cursor), 0U);
}

TEST(TailCallVmTest, TheTailCallRollsBackAtEveryStatement) {
  Machine m;
  const auto call = m.call(m.countFrame(true), {m.num(3), m.num(0)});
  for (;;) {
    const auto pc = m.vm.getCursorOpcode(call.cursor);
    ASSERT_TRUE(pc);
    if (m.vm.getOpcodeKind(*pc) == OpcodeKind::TailInvokeFrame) break;
    ASSERT_TRUE(m.vm.step(call.cursor).success);
  }
  const auto digest    = FrameTestAccess::digest(m.vm);
  const auto cells     = m.arena.cellCount();
  std::size_t failures = 0;
  bool finished        = false;
  for (std::size_t nth = 1; nth <= 512 && !finished; ++nth) {
    FrameTestAccess::arm(m.vm, nth);
    const auto result = m.vm.step(call.cursor);
    if (result.success) {
      FrameTestAccess::arm(m.vm, std::nullopt);
      finished = true;
      break;
    }
    EXPECT_THAT(result.errorMessage, HasSubstr("failpoint")) << nth;
    EXPECT_EQ(FrameTestAccess::digest(m.vm), digest)
        << "failing after statement " << nth << " did not restore the VM";
    EXPECT_EQ(m.arena.cellCount(), cells) << "statement " << nth;
    ++failures;
  }
  EXPECT_TRUE(finished) << "the failpoint never stopped firing";
  EXPECT_GE(failures, 8U) << "the pop and the push each have statements";
}

TEST(TailCallVmTest, AnUnboundedTailLoopEndsAtCyclesAndStaysResumable) {
  Machine m;
  m.limit(1);
  const auto call = m.call(m.spinFrame(), {m.num(1)});
  const auto run  = m.vm.run(call.cursor, 5000);
  ASSERT_FALSE(run.success);
  EXPECT_TRUE(run.budgetExhausted());
  EXPECT_EQ(run.budgetDimension(), BudgetDimension::Cycles);
  EXPECT_EQ(m.vm.activationDepth(call.cursor), 1U)
      << "a tail loop escapes the depth limit and nothing else";
}

TEST(TailCallVmTest, TheCellCeilingEndsALoopAndLeavesTheFrameInPlace) {
  Machine m;
  m.limit(1);
  const auto call = m.call(m.spinFrame(), {m.num(1)});
  ASSERT_TRUE(m.vm.step(call.cursor).success); // into the frame
  const auto before = m.arena.cellCount();
  m.arena.setCellCeiling(static_cast<std::uint32_t>(before + 40));
  const auto run = m.vm.run(call.cursor, 1'000'000);
  ASSERT_FALSE(run.success);
  EXPECT_TRUE(run.budgetExhausted());
  EXPECT_EQ(run.budgetDimension(), BudgetDimension::Cells);
  // N iterations of L=2 locals each minted cells until the ceiling; the step
  // that hit it changed nothing, so the frame is the last good one.
  EXPECT_EQ(m.vm.activationDepth(call.cursor), 1U);
  EXPECT_LE(m.arena.cellCount(), before + 40);
  EXPECT_GE(m.arena.cellCount() - before, 20U)
      << "cells are linear in iterations";
}

TEST(TailCallVmTest, AStopMidLoopLeavesTheLoopResumableAtConstantDepth) {
  Machine m;
  m.limit(1);
  const auto call  = m.call(m.countFrame(true), {m.num(1000), m.num(0)});
  const auto first = m.vm.run(call.cursor, 777);
  ASSERT_FALSE(first.success);
  ASSERT_EQ(first.budgetDimension(), BudgetDimension::Cycles);
  ASSERT_EQ(m.vm.activationDepth(call.cursor), 1U);

  std::stop_source stop;
  stop.request_stop();
  const auto stopped = m.vm.run(call.cursor, 1'000'000, stop.get_token());
  EXPECT_TRUE(stopped.stopped);
  EXPECT_FALSE(stopped.success);
  EXPECT_EQ(m.vm.activationDepth(call.cursor), 1U);

  const auto resumed = m.vm.run(call.cursor, 1'000'000);
  ASSERT_TRUE(resumed.success) << resumed.errorMessage;
  EXPECT_EQ(m.answer(call.cursor, call.out), 1000);
  EXPECT_EQ(m.vm.activationDepth(call.cursor), 0U);
}

// -- the module ABI ----------------------------------------------------------

/// A runtime with the extension on, and modules built over frames in its own
/// context, as module_call_test builds them.
struct Tails : AbiFixture {
  explicit Tails(const bool enable = true) {
    if (enable) runtime->enableExtension(std::string{kTailCallExtension});
  }

  CellRef zero{arena.makeScalarCell(std::int64_t{0})};
  CellRef one{arena.makeScalarCell(std::int64_t{1})};

  CellRef op(const OpcodeKind kind, const std::vector<CellRef> &inputs,
             const std::vector<CellRef> &outputs = {}) {
    const CellRef made = vm.mintOpcode(kind, "#TEST");
    for (const CellRef input : inputs) core.bindInput(made, input);
    for (const CellRef output : outputs) core.bindOutput(made, output);
    ops.push_back(made);
    return made;
  }
  void spin(const CellRef from, const CellRef to) {
    EXPECT_TRUE(arena.link(from, core.dims().spin, DimVector::POS, to));
  }
  CellRef frame(const std::vector<CellRef> &locals,
                const std::vector<FramePort> &arguments,
                const std::vector<FramePort> &results,
                const std::function<CellRef(CellRef)> &body) {
    const auto reserved = vm.reserveFrameDescriptor();
    EXPECT_TRUE(reserved);
    const CellRef entry = body(*reserved);
    const auto done =
        vm.finalizeFrameDescriptor(*reserved, {.entry         = entry,
                                               .locals        = locals,
                                               .argumentPorts = arguments,
                                               .resultPorts   = results});
    EXPECT_TRUE(done) << done.error().message;
    return *reserved;
  }
  /// `count(n, acc)`: n steps down by a tail call, answering n + acc.
  CellRef countFrame() {
    const CellRef n = arena.makeCell(), acc = arena.makeCell(),
                  nextN = arena.makeCell(), nextAcc = arena.makeCell(),
                  res = arena.makeCell();
    return frame(
        {n, acc, nextN, nextAcc, res},
        {{n, FramePortKind::Cell}, {acc, FramePortKind::Cell}},
        {{res, FramePortKind::Cell}}, [&](const CellRef self) {
          const CellRef done = op(OpcodeKind::CopyCellRefs, {acc}, {res});
          spin(done, op(OpcodeKind::ReturnFrame, {self}));
          // verify reads a control target with no predecessor on +d.spin as a
          // parameter pipeline, so the branch target hangs off an op that
          // nothing runs, as a compiled join does off its fallthrough.
          spin(op(OpcodeKind::Nop, {}), done);
          const CellRef eq  = op(OpcodeKind::Eq, {n, zero}, {res});
          const CellRef br  = op(OpcodeKind::Branch, {res, done});
          const CellRef sub = op(OpcodeKind::Sub, {n, one}, {nextN});
          const CellRef add = op(OpcodeKind::Add, {acc, one}, {nextAcc});
          spin(eq, br);
          spin(br, sub);
          spin(sub, add);
          spin(add, op(OpcodeKind::TailInvokeFrame, {self, nextN, nextAcc}));
          return eq;
        });
  }

  struct Built {
    ModuleSetHandle set;
    InstanceHandle instance;
    ModuleId id;
  };
  /// A module over one frame export `count`, requiring the extension unless
  /// @p requireIt is false.
  Result<ModuleHandle> finish(const std::string &path, const CellRef entry,
                              const bool requireIt = true) {
    auto b = ModuleBuilder::create(core, path, "1");
    EXPECT_TRUE(b) << b.error().message;
    const auto def = b->addDefinition(entry);
    EXPECT_TRUE(def);
    EXPECT_TRUE(b->addExport({.key            = std::string{"count"},
                              .kind           = SymbolKind::Routine,
                              .definition     = *def,
                              .routine        = {},
                              .frameSignature = true}));
    if (requireIt)
      EXPECT_TRUE(b->addExtension(std::string{kTailCallExtension}, true));
    for (const CellRef made : ops) EXPECT_TRUE(b->addOp(made));
    ops.clear();
    return b->finish(*context, {});
  }
  Built publish(const std::string &path, const CellRef entry,
                const std::optional<SandboxProfile> sandbox = std::nullopt) {
    auto made = finish(path, entry);
    EXPECT_TRUE(made) << made.error().message;
    const auto info = context->inspect(*made);
    auto done       = context->publish(std::nullopt, std::array{*made}, {});
    EXPECT_TRUE(done) << done.error().message;
    auto inst = context->instantiate(done->set, *info->id,
                                     {.budget = {}, .sandbox = sandbox});
    EXPECT_TRUE(inst) << inst.error().message;
    return {done->set, *inst, *info->id};
  }
  Result<CallableHandle> bound(const Built &m, const std::string &path) {
    auto symbol = context->resolve(m.set, path, ExportKey{"count"});
    if (!symbol) return std::unexpected(symbol.error());
    return context->bind(*symbol, m.instance);
  }
  Invocation call(CallScope &scope, const CallableHandle callee,
                  const std::int64_t n, const BudgetLimit &budget = {},
                  const std::stop_token stop = {}) {
    const std::vector<Value> args{n, std::int64_t{0}};
    return context->invoke(scope, {.callee       = callee,
                                   .positional   = args,
                                   .named        = {},
                                   .budget       = budget,
                                   .cancellation = stop});
  }
  std::optional<std::int64_t> intOf(const OwnedValue &value) {
    const Value &v = value.view();
    if (const auto *i = std::get_if<std::int64_t>(&v)) return *i;
    const auto *ref = std::get_if<Reference>(&v);
    if (ref == nullptr) return std::nullopt;
    auto read = context->read(ref->target);
    if (!read) return std::nullopt;
    if (const auto *i = std::get_if<std::int64_t>(&read->view())) return *i;
    return std::nullopt;
  }
  static const Fault *faultOf(const Invocation &done) {
    const auto *failed = std::get_if<Failed>(&done.outcome);
    return failed == nullptr ? nullptr : &failed->fault;
  }
  std::vector<CellRef> ops;
};

std::vector<std::pair<std::string, std::string>> tableRows(const VortexVM &vm) {
  auto sections = FrameTestAccess::sections(vm);
  std::erase_if(sections,
                [](const auto &section) { return section.first == "scalars"; });
  return sections;
}

TEST(TailCallModuleTest, ATailLoopRunsThroughTheAbiUnderTheDefaultDepth) {
  Tails f;
  const auto m      = f.publish("lib:tail", f.countFrame());
  const auto callee = f.bound(m, "lib:tail");
  ASSERT_TRUE(callee) << callee.error().message;
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  // 10,000 frames deep would be refused at the call's depth limit of 128.
  const auto done      = f.call(*scope, *callee, 10'000, {.cycles = 2'000'000});
  const auto *returned = std::get_if<Returned>(&done.outcome);
  ASSERT_NE(returned, nullptr)
      << (Tails::faultOf(done) ? Tails::faultOf(done)->message : "");
  EXPECT_EQ(f.intOf(returned->values.at(0)), 10'000);
  EXPECT_GE(done.usage.cells, 10'000U * 5) << "cells are linear (§8.3)";
}

TEST(TailCallModuleTest,
     TheCellsBudgetEndsALoopNamingCellsAndTheScopeRecovers) {
  Tails f;
  const auto m      = f.publish("lib:tail", f.countFrame());
  const auto callee = f.bound(m, "lib:tail");
  ASSERT_TRUE(callee);
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto atRest = tableRows(f.vm);
  const auto cells  = f.arena.cellCount();

  const auto spent = f.call(*scope, *callee, kDeepLoop, {.cells = 4000});
  ASSERT_NE(Tails::faultOf(spent), nullptr);
  EXPECT_EQ(Tails::faultOf(spent)->kind, FaultKind::Budget);
  EXPECT_EQ(budgetDimensionOf(*Tails::faultOf(spent)), BudgetDimension::Cells);
  EXPECT_EQ(tableRows(f.vm), atRest) << "a faulted loop leaves no frame";
  EXPECT_EQ(f.arena.cellCount(), cells);

  const auto cycles = f.call(*scope, *callee, kDeepLoop, {.cycles = 1000});
  ASSERT_NE(Tails::faultOf(cycles), nullptr);
  EXPECT_EQ(Tails::faultOf(cycles)->kind, FaultKind::Budget);
  EXPECT_EQ(budgetDimensionOf(*Tails::faultOf(cycles)),
            BudgetDimension::Cycles);
  EXPECT_EQ(tableRows(f.vm), atRest);

  // The scope still takes a call.
  const auto again     = f.call(*scope, *callee, 50, {.cycles = 100'000});
  const auto *returned = std::get_if<Returned>(&again.outcome);
  ASSERT_NE(returned, nullptr);
  EXPECT_EQ(f.intOf(returned->values.at(0)), 50);
  EXPECT_FALSE(f.vm.hasActiveFrames());
}

TEST(TailCallModuleTest, AStopTokenCancelsALoopAndLeavesNothingBehind) {
  Tails f;
  const auto m      = f.publish("lib:tail", f.countFrame());
  const auto callee = f.bound(m, "lib:tail");
  ASSERT_TRUE(callee);
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto atRest = tableRows(f.vm);
  const auto cells  = f.arena.cellCount();

  std::stop_source before;
  before.request_stop();
  EXPECT_TRUE(std::holds_alternative<Cancelled>(
      f.call(*scope, *callee, kDeepLoop, {}, before.get_token()).outcome));
  EXPECT_EQ(tableRows(f.vm), atRest);

  // A stop that arrives while the loop is running. The loop has more than a
  // second of work under the default cell ceiling, and the stop comes after
  // two milliseconds.
  std::stop_source during;
  std::thread stopper([&during] {
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    during.request_stop();
  });
  const auto done = f.call(*scope, *callee, kDeepLoop, {.cycles = 100'000'000},
                           during.get_token());
  stopper.join();
  EXPECT_TRUE(std::holds_alternative<Cancelled>(done.outcome))
      << (Tails::faultOf(done) ? Tails::faultOf(done)->message : "returned");
  EXPECT_EQ(tableRows(f.vm), atRest);
  EXPECT_EQ(f.arena.cellCount(), cells) << "the call's cells were rolled back";

  const auto again = f.call(*scope, *callee, 20, {.cycles = 100'000});
  EXPECT_TRUE(std::holds_alternative<Returned>(again.outcome));
}

TEST(TailCallModuleTest, AModuleHoldingATailRowMustRequireTheExtension) {
  Tails f;
  const auto refused = f.finish("lib:tail", f.countFrame(), false);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Malformed);
  EXPECT_EQ(refusalOf(refused.error()), RefusalReason::MalformedDescriptor);
  EXPECT_THAT(refused.error().message, HasSubstr("ext.tail-call"));
}

TEST(TailCallModuleTest, ARuntimeWithoutTheExtensionRefusesTheModuleByName) {
  Tails f{false};
  const auto refused = f.finish("lib:tail", f.countFrame());
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Unsupported);
  const auto *detail = std::get_if<ExtensionDetail>(&refused.error().detail);
  ASSERT_NE(detail, nullptr);
  EXPECT_EQ(detail->id, kTailCallExtension);
  // Once the host enables it the same module builds.
  f.runtime->enableExtension(std::string{kTailCallExtension});
  EXPECT_TRUE(f.finish("lib:tail", f.countFrame()));
}

TEST(TailCallModuleTest, ARuntimeWithoutCellResultRefusesTheModuleByName) {
  Tails f; // ext.tail-call enabled, ext.tail-call.cell-result not
  const auto build = [&] {
    auto b = ModuleBuilder::create(f.core, "lib:cell-result", "1");
    EXPECT_TRUE(b) << b.error().message;
    const auto def = b->addDefinition(f.countFrame());
    EXPECT_TRUE(def);
    EXPECT_TRUE(b->addExport({.key            = std::string{"count"},
                              .kind           = SymbolKind::Routine,
                              .definition     = *def,
                              .routine        = {},
                              .frameSignature = true}));
    EXPECT_TRUE(b->addExtension(std::string{kTailCallExtension}, true));
    EXPECT_TRUE(
        b->addExtension(std::string{kTailCallCellResultExtension}, true));
    for (const CellRef made : f.ops) EXPECT_TRUE(b->addOp(made));
    f.ops.clear();
    return b->finish(*f.context, {});
  };
  const auto refused = build();
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Unsupported);
  const auto *detail = std::get_if<ExtensionDetail>(&refused.error().detail);
  ASSERT_NE(detail, nullptr);
  EXPECT_EQ(detail->id, kTailCallCellResultExtension);
  EXPECT_THAT(refused.error().message, HasSubstr("ext.tail-call.cell-result"));
  f.runtime->enableExtension(std::string{kTailCallCellResultExtension});
  EXPECT_TRUE(build());
}

TEST(TailCallModuleTest, VerifyRefusesATailRowWithASuccessor) {
  Tails f;
  const CellRef x = f.arena.makeCell(), r = f.arena.makeCell();
  const CellRef entry =
      f.frame({x, r}, {{x, FramePortKind::Cell}}, {{r, FramePortKind::Cell}},
              [&](const CellRef self) {
                const CellRef tail =
                    f.op(OpcodeKind::TailInvokeFrame, {self, x});
                f.spin(tail, f.op(OpcodeKind::ReturnFrame, {self}));
                return tail;
              });
  const auto refused = f.finish("lib:tail", entry);
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Malformed);
  EXPECT_EQ(refusalOf(refused.error()), RefusalReason::MalformedDescriptor);
  EXPECT_THAT(
      refused.error().message,
      testing::AllOf(HasSubstr("TAIL_INVOKE_FRAME"), HasSubstr("successor")));
}

TEST(TailCallModuleTest, VerifyRefusesATailRowOutsideAnyFrameBody) {
  Tails f;
  const CellRef callee = f.frame({}, {}, {}, [&](const CellRef self) {
    return f.op(OpcodeKind::ReturnFrame, {self});
  });
  // A wing routine: a chain that is no frame's body.
  const CellRef tail = f.op(OpcodeKind::TailInvokeFrame, {callee});
  const CellRef lead = f.op(OpcodeKind::Nop, {});
  f.spin(lead, tail);
  auto b = ModuleBuilder::create(f.core, "lib:wing", "1");
  ASSERT_TRUE(b) << b.error().message;
  const auto def = b->addDefinition(lead);
  ASSERT_TRUE(def);
  ASSERT_TRUE(b->addExport({.key        = "wing",
                            .kind       = SymbolKind::Routine,
                            .definition = *def,
                            .routine    = RoutineDescriptor{
                                   .convention = CallConvention::WingRoutine}}));
  ASSERT_TRUE(b->addExtension(std::string{kTailCallExtension}, true));
  for (const CellRef made : f.ops) ASSERT_TRUE(b->addOp(made));
  const auto refused = b->finish(*f.context, {});
  ASSERT_FALSE(refused);
  EXPECT_EQ(refused.error().kind, FaultKind::Malformed);
  EXPECT_THAT(refused.error().message, HasSubstr("outside every frame body"));
}

TEST(TailCallModuleTest, AnIsolatedInstanceRunsTheLoopUnderStrictDecoding) {
  Tails f;
  f.runtime->enableExtension("ext.sandbox");
  const auto m      = f.publish("lib:tail", f.countFrame(),
                                SandboxProfile{.opcodes = OpcodeProfile::Isolated});
  const auto callee = f.bound(m, "lib:tail");
  ASSERT_TRUE(callee) << callee.error().message;
  auto scope = f.context->beginScope({});
  ASSERT_TRUE(scope);
  const auto done      = f.call(*scope, *callee, 2000, {.cycles = 200'000});
  const auto *returned = std::get_if<Returned>(&done.outcome);
  ASSERT_NE(returned, nullptr)
      << (Tails::faultOf(done) ? Tails::faultOf(done)->message : "");
  EXPECT_EQ(f.intOf(returned->values.at(0)), 2000);
  EXPECT_FALSE(f.vm.strictOpcodes());
}

} // namespace
} // namespace zigzag::vortex::abi
