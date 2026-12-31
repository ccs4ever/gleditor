#include "common/xanadu/vortex/signed_call.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include <gtest/gtest.h>

namespace {

using zigzag::ArenaManifold;
using zigzag::vortex::VortexCore;
using zigzag::vortex::VortexStdLib;
using zigzag::vortex::VortexVM;

TEST(VortexSentinelTest, StructuralNilIsNotAUserString) {
  ArenaManifold arena;
  VortexCore core(arena);
  VortexVM vm(core);
  VortexStdLib stdlib(core, vm);
  auto vlog = core.vlog();

  const auto nil = vlog.makeNil();
  EXPECT_TRUE(vlog.isNil(nil));
  EXPECT_TRUE(stdlib.isEmptyList(nil));
  EXPECT_EQ(arena.textOf(nil), "[]");

  const auto user = arena.makeCell("[]");
  EXPECT_FALSE(vlog.isNil(user));
  EXPECT_FALSE(stdlib.isEmptyList(user));

  // The general role classification rank is not the nil marker: a cell
  // carrying only a d.role self-link is an ordinary cell, not structural nil.
  const auto roleMarked = arena.makeCell("[]");
  zigzag::expectWritten(arena.link(roleMarked, core.dims().role,
                                   zigzag::DimVector::POS, roleMarked));
  EXPECT_FALSE(vlog.isNil(roleMarked));
  EXPECT_FALSE(stdlib.isEmptyList(roleMarked));

  const auto one      = arena.makeScalarCell(std::int64_t{1});
  const auto two      = arena.makeScalarCell(std::int64_t{2});
  const auto list     = stdlib.makeList({one, two});
  const auto elements = stdlib.termElements(list);
  ASSERT_TRUE(elements.has_value());
  ASSERT_EQ(elements->size(), 2u);
  EXPECT_EQ(std::get<std::int64_t>((*elements)[0]), 1);
  EXPECT_EQ(std::get<std::int64_t>((*elements)[1]), 2);
  const auto args = vlog.argumentsOf(list);
  ASSERT_EQ(args.size(), 2u);
  const auto tail     = vlog.deref(args[1]);
  const auto tailArgs = vlog.argumentsOf(tail);
  ASSERT_EQ(tailArgs.size(), 2u);
  EXPECT_TRUE(vlog.isNil(vlog.deref(tailArgs[1])));
}

TEST(VortexSentinelTest, VmMakeTermOfNilIsStructural) {
  ArenaManifold arena;
  VortexCore core(arena);
  VortexVM vm(core);
  auto vlog = core.vlog();

  const auto op      = vm.mintOpcode(zigzag::vortex::OpcodeKind::MakeTerm);
  const auto functor = arena.makeCell("[]");
  core.bindInput(op, functor);
  const auto out = arena.makeCell();
  core.bindOutput(op, out);
  const auto ran = vm.step(vm.spawnCursor(op));
  ASSERT_TRUE(ran.success) << ran.errorMessage;
  const auto held = core.render(out);
  ASSERT_TRUE(held.has_value());
  const auto *id = std::get_if<std::int64_t>(&*held);
  ASSERT_NE(id, nullptr);
  const auto term = static_cast<zigzag::CellRef>(*id);
  EXPECT_TRUE(vlog.isNil(term));
  EXPECT_FALSE(vlog.isNil(functor));
}

TEST(VortexSentinelTest, ListFrameBuildsAStructuralConsTail) {
  using namespace zigzag::vortex;
  ArenaManifold arena;
  VortexCore core(arena);
  VortexVM vm(core);
  auto made = zigzag::vortex::abi::listFrame(core, vm);
  ASSERT_TRUE(made.has_value()) << made.error().message;

  const auto stream = arena.makeCell("stream");
  const auto clear  = vm.mintOpcode(OpcodeKind::StreamClear);
  core.bindOutput(clear, stream);
  const auto value  = arena.makeScalarCell(std::int64_t{1});
  const auto append = vm.mintOpcode(OpcodeKind::StreamAppend);
  core.bindInput(append, value);
  core.bindOutput(append, stream);
  const auto invoke = vm.mintOpcode(OpcodeKind::InvokeFrame);
  core.bindInput(invoke, made->descriptor);
  core.bindInput(invoke, stream);
  const auto out = arena.makeCell("out");
  core.bindOutput(invoke, out);
  const auto halt = vm.mintOpcode(OpcodeKind::Halt);
  for (const auto &[from, to] :
       {std::pair{clear, append}, std::pair{append, invoke},
        std::pair{invoke, halt}}) {
    zigzag::expectWritten(
        arena.link(from, core.dims().spin, zigzag::DimVector::POS, to));
  }
  const auto cursor = vm.spawnCursor(clear);
  const auto ran    = vm.run(cursor, 1000);
  ASSERT_TRUE(ran.success) << ran.errorMessage;
  const auto answer = vm.resultCell(cursor, out);
  ASSERT_TRUE(answer.has_value());
  const auto held = core.render(*answer);
  ASSERT_TRUE(held.has_value());
  zigzag::CellRef listCell = *answer;
  if (const auto *ref = std::get_if<zigzag::vortex::CellReference>(&*held))
    listCell = ref->cell;
  else if (const auto *id = std::get_if<std::int64_t>(&*held))
    listCell = static_cast<zigzag::CellRef>(*id);
  auto vlog       = core.vlog();
  const auto args = vlog.argumentsOf(listCell);
  ASSERT_EQ(args.size(), 2u);
  const auto tail = vlog.deref(args[1]);
  EXPECT_TRUE(vlog.isNil(tail));
}

TEST(VortexSentinelTest, StructuralNilHostPredicate) {
  ArenaManifold arena;
  VortexCore core(arena);
  VortexVM vm(core);
  VortexStdLib stdlib(core, vm);
  const auto op   = arena.makeCell("#IS_EMPTY_LIST");
  const auto nil  = core.vlog().makeNil();
  const auto user = arena.makeCell("[]");
  const auto yes  = stdlib.serviceHostOp(
      op, {zigzag::vortex::CellValue{zigzag::vortex::CellReference{nil}}});
  const auto no = stdlib.serviceHostOp(
      op, {zigzag::vortex::CellValue{zigzag::vortex::CellReference{user}}});
  ASSERT_EQ(yes.size(), 1u);
  ASSERT_EQ(no.size(), 1u);
  EXPECT_EQ(std::get<bool>(yes.front()), true);
  EXPECT_EQ(std::get<bool>(no.front()), false);
}

TEST(VortexSentinelTest, ASentinelMintedInAReleasedMarkIsMintedAgain) {
  ArenaManifold arena;
  VortexCore core(arena);

  const auto m = arena.mark();
  static_cast<void>(core.emptyListCell());
  static_cast<void>(core.noneCell());
  ASSERT_TRUE(arena.release(m));

  const auto reused = arena.makeCell("unrelated");
  EXPECT_NE(core.emptyListCell(), reused);
  EXPECT_NE(core.noneCell(), reused);
  EXPECT_EQ(arena.textOf(core.emptyListCell()), "[]");
  EXPECT_EQ(arena.textOf(core.noneCell()), "none");
  // Asked for again, each answers the same cell.
  EXPECT_EQ(core.emptyListCell(), core.emptyListCell());
  EXPECT_EQ(core.noneCell(), core.noneCell());
}

TEST(VortexSentinelTest, ASentinelOutsideAnyMarkKeepsItsCell) {
  ArenaManifold arena;
  VortexCore core(arena);
  const auto empty = core.emptyListCell();
  const auto m     = arena.mark();
  static_cast<void>(arena.makeCell("scratch"));
  ASSERT_TRUE(arena.release(m));
  EXPECT_EQ(core.emptyListCell(), empty);
}

TEST(VortexSentinelTest, VmPositionalOpsAreZeroBased) {
  ArenaManifold arena;
  VortexCore core(arena);
  VortexVM vm(core);
  VortexStdLib stdlib(core, vm);
  const auto op      = arena.makeCell("#RANK_AT");
  const auto sliceOp = arena.makeCell("#RANK_SLICE");
  const auto sizeOp  = arena.makeCell("#RANK_SIZE");
  const auto one     = arena.makeScalarCell(std::int64_t{10});
  const auto two     = arena.makeScalarCell(std::int64_t{20});
  const auto three   = arena.makeScalarCell(std::int64_t{30});
  const auto list    = stdlib.makeList({one, two, three});

  for (const auto &[index, want] :
       {std::pair{std::int64_t{0}, 10}, std::pair{std::int64_t{1}, 20},
        std::pair{std::int64_t{2}, 30}}) {
    const auto got =
        stdlib.serviceHostOp(op, {zigzag::vortex::CellReference{list}, index});
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(std::get<std::int64_t>(got.front()), want);
  }
  const auto past =
      stdlib.serviceHostOp(op, {zigzag::vortex::CellReference{list}, 3});
  ASSERT_EQ(past.size(), 1u);
  EXPECT_EQ(std::get<zigzag::vortex::CellReference>(past.front()).cell,
            core.noneCell());

  const auto middle =
      stdlib.serviceHostOp(sliceOp, {zigzag::vortex::CellReference{list},
                                     std::int64_t{0}, std::int64_t{1}});
  ASSERT_EQ(middle.size(), 1u);
  const auto middleRef =
      std::get<zigzag::vortex::CellReference>(middle.front()).cell;
  const auto middleItems = stdlib.termElements(middleRef);
  ASSERT_TRUE(middleItems.has_value());
  ASSERT_EQ(middleItems->size(), 2u);
  EXPECT_EQ(std::get<std::int64_t>((*middleItems)[0]), 10);
  EXPECT_EQ(std::get<std::int64_t>((*middleItems)[1]), 20);

  const auto empty =
      stdlib.serviceHostOp(sliceOp, {zigzag::vortex::CellReference{list},
                                     std::int64_t{2}, std::int64_t{1}});
  ASSERT_EQ(empty.size(), 1u);
  const auto emptyRef =
      std::get<zigzag::vortex::CellReference>(empty.front()).cell;
  EXPECT_TRUE(stdlib.isEmptyList(emptyRef));

  const auto size =
      stdlib.serviceHostOp(sizeOp, {zigzag::vortex::CellReference{list}});
  ASSERT_EQ(size.size(), 1u);
  EXPECT_EQ(std::get<std::int64_t>(size.front()), 3);
}

TEST(VortexSentinelTest, StructuralNilAndAUserBracketStringAreDifferent) {
  ArenaManifold arena;
  VortexCore core(arena);
  VortexVM vm(core);
  VortexStdLib stdlib(core, vm);
  auto vlog = core.vlog();

  const auto bracket  = arena.makeCell("[]");
  const auto list     = stdlib.makeList({bracket});
  const auto elements = stdlib.termElements(list);
  ASSERT_TRUE(elements.has_value());
  ASSERT_EQ(elements->size(), 1u);
  EXPECT_EQ(std::get<std::string>((*elements)[0]), "[]");

  const auto at = stdlib.serviceHostOp(
      arena.makeCell("#RANK_AT"),
      {zigzag::vortex::CellReference{list}, std::int64_t{0}});
  ASSERT_EQ(at.size(), 1u);
  EXPECT_EQ(std::get<std::string>(at.front()), "[]");

  const auto nil = vlog.makeNil();
  EXPECT_TRUE(stdlib.isEmptyList(nil));
  EXPECT_FALSE(stdlib.isEmptyList(bracket));
  EXPECT_EQ(stdlib.termElements(nil)->size(), 0u);
}

TEST(VortexSentinelTest, OpenConsTailsAreNotClosedLists) {
  ArenaManifold arena;
  VortexCore core(arena);
  VortexVM vm(core);
  VortexStdLib stdlib(core, vm);
  auto vlog       = core.vlog();
  const auto one  = arena.makeScalarCell(std::int64_t{1});
  const auto open = vlog.makeTerm(".", {one, vlog.makeVar()});
  EXPECT_FALSE(stdlib.termElements(open).has_value());
  EXPECT_TRUE(stdlib.rankElements(open).empty());

  const auto at = stdlib.serviceHostOp(
      arena.makeCell("#RANK_AT"),
      {zigzag::vortex::CellReference{open}, std::int64_t{0}});
  ASSERT_EQ(at.size(), 1u);
  EXPECT_EQ(std::get<zigzag::vortex::CellReference>(at.front()).cell,
            core.noneCell());

  const auto slice = stdlib.serviceHostOp(
      arena.makeCell("#RANK_SLICE"),
      {zigzag::vortex::CellReference{open}, std::int64_t{0}, std::int64_t{0}});
  ASSERT_EQ(slice.size(), 1u);
  EXPECT_EQ(std::get<zigzag::vortex::CellReference>(slice.front()).cell,
            core.noneCell());

  const auto size = stdlib.serviceHostOp(arena.makeCell("#RANK_SIZE"),
                                         {zigzag::vortex::CellReference{open}});
  ASSERT_EQ(size.size(), 1u);
  EXPECT_EQ(std::get<zigzag::vortex::CellReference>(size.front()).cell,
            core.noneCell());

  // A tail of an open list is refused for every drop count: zero and negative
  // counts do not return the open cons as if it were a list.
  for (const std::int64_t skip :
       {std::int64_t{-1}, std::int64_t{0}, std::int64_t{1}, std::int64_t{5}}) {
    SCOPED_TRACE(skip);
    const auto tail =
        stdlib.serviceHostOp(arena.makeCell("#RANK_TAIL"),
                             {zigzag::vortex::CellReference{open}, skip});
    ASSERT_EQ(tail.size(), 1u);
    EXPECT_EQ(std::get<zigzag::vortex::CellReference>(tail.front()).cell,
              core.noneCell());
  }
}

TEST(VortexSentinelTest, ATailIsAFreshProperListForEveryDropCount) {
  ArenaManifold arena;
  VortexCore core(arena);
  VortexVM vm(core);
  VortexStdLib stdlib(core, vm);
  auto vlog      = core.vlog();
  const auto one = arena.makeScalarCell(std::int64_t{1});
  const auto two = arena.makeScalarCell(std::int64_t{2});
  const auto list =
      vlog.makeTerm(".", {one, vlog.makeTerm(".", {two, vlog.makeNil()})});
  const auto tail = [&](const zigzag::CellRef subject,
                        const std::int64_t skip) {
    const auto out =
        stdlib.serviceHostOp(arena.makeCell("#RANK_TAIL"),
                             {zigzag::vortex::CellReference{subject}, skip});
    EXPECT_EQ(out.size(), 1u);
    return std::get<zigzag::vortex::CellReference>(out.front()).cell;
  };
  for (const std::int64_t skip : {std::int64_t{-3}, std::int64_t{0}}) {
    SCOPED_TRACE(skip);
    const auto whole = tail(list, skip);
    EXPECT_NE(whole, list) << "the tail never aliases the subject's spine";
    const auto items = stdlib.termElements(whole);
    ASSERT_TRUE(items.has_value());
    EXPECT_EQ(items->size(), 2u);
  }
  const auto rest = stdlib.termElements(tail(list, 1));
  ASSERT_TRUE(rest.has_value());
  EXPECT_EQ(rest->size(), 1u);
  // An exhausted tail is structural nil.
  EXPECT_TRUE(vlog.isNil(tail(list, 2)));
  EXPECT_TRUE(vlog.isNil(tail(vlog.makeNil(), 0)));
  EXPECT_TRUE(vlog.isNil(tail(vlog.makeNil(), -1)));
}

} // namespace
