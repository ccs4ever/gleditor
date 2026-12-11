/**
 * @file vortex_vlog_terms_test.cpp
 * @brief The VM's Unify opcode, Find and FieldSet over Vlog's named and open
 *        terms, and the two genesis dimensions that make them possible.
 */
#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <string_view>

#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/vlog.hpp"

namespace zigzag::vortex {
namespace {

struct Harness {
  zigzag::ArenaManifold arena;
  VortexCore core{arena};
  VortexVM vm{core};
  Vlog vlog = core.vlog();

  CellRef atom(std::string_view text) { return arena.makeCell(text); }

  CellRef record(std::string_view functor, std::initializer_list<Argument> args,
                 bool open = false) {
    const auto made = vlog.makeRecord(functor, args);
    EXPECT_TRUE(made.has_value());
    if (open) vlog.markOpen(*made);
    return *made;
  }

  /// The VM's Unify opcode over @p a and @p b, as the Bool it answers.
  bool unifyOp(const CellRef a, const CellRef b) {
    const auto op  = vm.mintOpcode(OpcodeKind::Unify);
    const auto out = arena.makeCell("unified");
    core.bindInput(op, a);
    core.bindInput(op, b);
    core.bindOutput(op, out);
    const auto result = vm.step(vm.spawnCursor(op));
    EXPECT_TRUE(result.success) << result.errorMessage;
    const auto answer = core.render(out);
    EXPECT_TRUE(answer && std::holds_alternative<bool>(*answer));
    return answer && std::get<bool>(*answer);
  }

  CellValue find(const CellRef term, std::string_view field) {
    const auto op   = vm.mintOpcode(OpcodeKind::Find);
    const auto slot = arena.makeCell("find-answer");
    core.bindInput(op, core.makeReference(term).value());
    core.bindInput(op, arena.makeCell(field));
    core.bindOutput(op, slot);
    const auto result = vm.step(vm.spawnCursor(op));
    EXPECT_TRUE(result.success) << result.errorMessage;
    return core.render(slot).value_or(absentAnswer());
  }

  bool fieldSet(const CellRef term, std::string_view field,
                const CellRef value) {
    const auto op   = vm.mintOpcode(OpcodeKind::FieldSet);
    const auto slot = arena.makeCell("set-answer");
    core.bindInput(op, core.makeReference(term).value());
    core.bindInput(op, arena.makeCell(field));
    core.bindInput(op, value);
    core.bindOutput(op, slot);
    const auto result = vm.step(vm.spawnCursor(op));
    EXPECT_TRUE(result.success) << result.errorMessage;
    const auto answer = core.render(slot);
    return answer && std::holds_alternative<bool>(*answer) &&
           std::get<bool>(*answer);
  }
};

TEST(VortexVlogTermsTest, GenesisMintsOpenAndVarNameOnTheDimsRank) {
  Harness h;
  EXPECT_NE(h.core.dims().open, noCell);
  EXPECT_NE(h.core.dims().varName, noCell);
  EXPECT_EQ(h.core.findDimension("d.open"),
            std::optional<DimRef>{h.core.dims().open});
  EXPECT_EQ(h.core.findDimension("d.var-name"),
            std::optional<DimRef>{h.core.dims().varName});
  EXPECT_EQ(h.vlog.open, std::optional<DimRef>{h.core.dims().open});
  EXPECT_EQ(h.vlog.varName, std::optional<DimRef>{h.core.dims().varName});
}

TEST(VortexVlogTermsTest, UnifyOpcodeMatchesNamedTermsInAnyFieldOrder) {
  Harness h;
  const auto left  = h.record("P", {{h.atom("1"), "a"}, {h.atom("2"), "b"}});
  const auto right = h.record("P", {{h.atom("2"), "b"}, {h.atom("1"), "a"}});
  EXPECT_TRUE(h.unifyOp(left, right));
}

TEST(VortexVlogTermsTest, UnifyOpcodeBindsAVariableStandingInAField) {
  Harness h;
  const auto x     = h.vlog.makeVar();
  const auto left  = h.record("P", {{x, "a"}, {h.atom("2"), "b"}});
  const auto right = h.record("P", {{h.atom("2"), "b"}, {h.atom("1"), "a"}});
  EXPECT_TRUE(h.unifyOp(left, right));
  EXPECT_EQ(h.arena.textOf(h.vlog.deref(x)), "1");
}

TEST(VortexVlogTermsTest, UnifyOpcodeMatchesOpenTermsOnTheirOwnFields) {
  Harness h;
  const auto pattern = h.record("P", {{h.atom("1"), "a"}}, true);
  const auto fact    = h.record("P", {{h.atom("1"), "a"}, {h.atom("2"), "b"}});
  EXPECT_TRUE(h.unifyOp(pattern, fact));
}

TEST(VortexVlogTermsTest,
     UnifyOpcodeFailsOnAClosedFieldMismatchWithFieldMismatch) {
  Harness h;
  const auto closed = h.record("P", {{h.atom("1"), "a"}});
  const auto wider  = h.record("P", {{h.atom("1"), "a"}, {h.atom("2"), "b"}});
  EXPECT_FALSE(h.unifyOp(closed, wider));

  // The opcode answers a Bool; the reason is Vlog's, and it is the same
  // unifier, so the failure names the field rather than an arity.
  const auto again  = h.record("P", {{h.atom("1"), "a"}});
  const auto result = h.vlog.unify(again, wider);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error(), UnifyFailure::FieldMismatch);
}

TEST(VortexVlogTermsTest, UnifyOpcodeFailsWhenAnOpenSidesNameIsMissing) {
  Harness h;
  const auto pattern = h.record("P", {{h.atom("1"), "z"}}, true);
  const auto fact    = h.record("P", {{h.atom("1"), "a"}});
  EXPECT_FALSE(h.unifyOp(pattern, fact));
}

TEST(VortexVlogTermsTest, FindReadsAVlogRecordByFieldName) {
  Harness h;
  const auto term =
      h.record("S", {{h.arena.makeScalarCell(std::int64_t{7}), "n"},
                     {h.arena.makeScalarCell(false), "flag"}});
  EXPECT_EQ(h.find(term, "n"), CellValue{std::int64_t{7}});
  // A member holding false is data; a missing member is Absent.
  EXPECT_EQ(h.find(term, "flag"), CellValue{false});
  EXPECT_EQ(h.find(term, "nothing"), absentAnswer());
}

TEST(VortexVlogTermsTest, FindAndFieldSetStillReadTheFlatStepShape) {
  Harness h;
  const auto term   = h.arena.makeCell("term");
  const auto member = h.arena.makeScalarCell(std::int64_t{3});
  ASSERT_TRUE(h.arena.link(term, h.core.dims().step, DimVector::POS, member));
  ASSERT_TRUE(h.arena.link(member, h.core.dims().name, DimVector::POS,
                           h.arena.makeCell("field")));
  EXPECT_EQ(h.find(term, "field"), CellValue{std::int64_t{3}});
  EXPECT_EQ(h.find(term, "other"), absentAnswer());
  EXPECT_TRUE(
      h.fieldSet(term, "field", h.arena.makeScalarCell(std::int64_t{9})));
  EXPECT_EQ(h.find(term, "field"), CellValue{std::int64_t{9}});
  EXPECT_FALSE(
      h.fieldSet(term, "other", h.arena.makeScalarCell(std::int64_t{1})));
}

TEST(VortexVlogTermsTest, FieldSetWritesAVlogRecordMember) {
  Harness h;
  const auto term =
      h.record("S", {{h.arena.makeScalarCell(std::int64_t{1}), "n"}});
  EXPECT_TRUE(h.fieldSet(term, "n", h.arena.makeScalarCell(std::int64_t{5})));
  EXPECT_EQ(h.find(term, "n"), CellValue{std::int64_t{5}});
  EXPECT_FALSE(
      h.fieldSet(term, "missing", h.arena.makeScalarCell(std::int64_t{1})));
}

} // namespace
} // namespace zigzag::vortex
