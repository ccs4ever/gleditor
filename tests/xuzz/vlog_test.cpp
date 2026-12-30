/**
 * @file vlog_test.cpp
 * @brief Unification as a program over link and value: Vlog §4.
 *
 * The document's claim is that a resolution engine needs no primitive of its
 * own. These tests are what would catch that being false -- each is a case
 * where a conventional Prolog reaches for machinery (a trail, a heap, an
 * occurs check, a binding environment) that is not present here.
 */
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/vlog.hpp"

namespace {

using zigzag::ArenaManifold;
using zigzag::Argument;
using zigzag::CellRef;
using zigzag::noCell;
using zigzag::TermRefusal;
using zigzag::UnifyFailure;
using zigzag::Vlog;

struct Engine {
  ArenaManifold arena;
  Vlog v = Vlog::over(arena);
};

TEST(VlogTest, constructionRequiresRealDimensions) {
  Engine e;
  EXPECT_NO_THROW(Vlog(e.arena, e.v.clone, e.v.grab, e.v.step, e.v.vars,
                       e.v.name, e.v.open, e.v.varName, e.v.nilDim));
  EXPECT_NO_THROW(Vlog(e.arena, e.v.clone, e.v.grab, e.v.step, e.v.vars,
                       std::nullopt, std::nullopt, std::nullopt, e.v.nilDim));
  EXPECT_THROW(Vlog(e.arena, noCell, e.v.grab, e.v.step, e.v.vars, e.v.name,
                    e.v.open, e.v.varName, e.v.nilDim),
               std::invalid_argument);
  EXPECT_THROW(Vlog(e.arena, e.v.clone, e.v.grab, e.v.step, e.v.vars,
                    std::optional<zigzag::DimRef>{noCell}, e.v.open,
                    e.v.varName, e.v.nilDim),
               std::invalid_argument);
}

TEST(VlogTest, aFreshVariableIsUnboundAndAnAtomIsNot) {
  Engine e;
  const auto x = e.v.makeVar();
  EXPECT_TRUE(e.v.isUnbound(x));

  // The rank membership is what tells an unbound variable from the atom '',
  // which is otherwise the same cell: bare content, no value.
  const auto emptyAtom = e.arena.makeCell("");
  EXPECT_FALSE(e.v.isUnbound(emptyAtom));
  EXPECT_FALSE(e.v.isUnbound(e.arena.makeCell("foo")));
}

TEST(VlogTest, bindingAVariableToAnAtomIsOneLink) {
  Engine e;
  const auto x   = e.v.makeVar();
  const auto foo = e.arena.makeCell("foo");

  ASSERT_TRUE(e.v.unify(x, foo));
  EXPECT_FALSE(e.v.isUnbound(x));
  EXPECT_EQ(e.v.deref(x), foo);
  EXPECT_EQ(e.arena.textOf(e.v.deref(x)), "foo");
}

TEST(VlogTest, theVarVarCaseIsWhatDecidesWhetherBindingIsCorrect) {
  Engine e;
  const auto x = e.v.makeVar();
  const auto y = e.v.makeVar();

  // X = Y with both unbound: nothing to copy, and no pointer installed that a
  // later step would have to overwrite.
  ASSERT_TRUE(e.v.unify(x, y));
  EXPECT_TRUE(e.v.isUnbound(x));
  EXPECT_EQ(e.v.deref(x), e.v.deref(y));

  // Y = foo, and X must now read foo. The clone rank's own headline property
  // is the propagation that makes this work.
  const auto foo = e.arena.makeCell("foo");
  ASSERT_TRUE(e.v.unify(y, foo));
  EXPECT_EQ(e.v.deref(x), foo);
  EXPECT_FALSE(e.v.isUnbound(x));
}

TEST(VlogTest, atomsUnifyByContentAndRefuseWhenTheyDiffer) {
  Engine e;
  EXPECT_TRUE(e.v.unify(e.arena.makeCell("a"), e.arena.makeCell("a")));
  EXPECT_FALSE(e.v.unify(e.arena.makeCell("a"), e.arena.makeCell("b")));
}

TEST(VlogTest, numbersUnifyByTheirBitsAndNeverByParsingText) {
  Engine e;
  // Two cells holding 3.14 are two cells at two addresses -- R6 refuses to
  // make numeric coincidence into quotation -- so equality has to come from
  // the bits, and this is the test that it does.
  EXPECT_TRUE(
      e.v.unify(e.arena.makeScalarCell(3.14), e.arena.makeScalarCell(3.14)));
  EXPECT_FALSE(
      e.v.unify(e.arena.makeScalarCell(3.14), e.arena.makeScalarCell(2.72)));

  // A number and a flag are different things, and reading one as the other is
  // not unification's decision to make.
  EXPECT_FALSE(
      e.v.unify(e.arena.makeScalarCell(1.0), e.arena.makeScalarCell(true)));
  EXPECT_FALSE(e.v.unify(e.arena.makeScalarCell(1.0), e.arena.makeCell("1.0")));
}

TEST(VlogTest, compoundTermsUnifyArgumentwise) {
  Engine e;
  const auto x = e.v.makeVar();
  const auto y = e.v.makeVar();

  // f(X, b) = f(a, Y)
  const auto left  = e.v.makeTerm("f", {x, e.arena.makeCell("b")});
  const auto right = e.v.makeTerm("f", {e.arena.makeCell("a"), y});

  ASSERT_TRUE(e.v.unify(left, right));
  EXPECT_EQ(e.arena.textOf(e.v.deref(x)), "a");
  EXPECT_EQ(e.arena.textOf(e.v.deref(y)), "b");
}

TEST(VlogTest, aFunctorOrArityMismatchFails) {
  Engine e;
  const auto a = e.arena.makeCell("a");
  EXPECT_FALSE(e.v.unify(e.v.makeTerm("f", {a}), e.v.makeTerm("g", {a})));
  EXPECT_FALSE(e.v.unify(e.v.makeTerm("f", {a}), e.v.makeTerm("f", {a, a})));
  // An atom is not a term of arity zero with the same name -- it *is* one, and
  // this is the case that says so.
  EXPECT_TRUE(e.v.unify(e.arena.makeCell("f"), e.arena.makeCell("f")));
}

TEST(VlogTest, nestedTermsRecurse) {
  Engine e;
  const auto x     = e.v.makeVar();
  const auto inner = e.v.makeTerm("g", {e.arena.makeCell("deep")});
  const auto left  = e.v.makeTerm("f", {e.v.makeTerm("g", {x})});

  ASSERT_TRUE(e.v.unify(left, e.v.makeTerm("f", {inner})));
  EXPECT_EQ(e.arena.textOf(e.v.deref(x)), "deep");
}

TEST(VlogTest, occursCheckOffMeansXEqualsFOfXBuildsARationalTerm) {
  Engine e;
  const auto x  = e.v.makeVar();
  const auto fx = e.v.makeTerm("f", {x});

  // Deliberately not ISO (§4.4): a zzstructure is happy with a cycle, and
  // cloneMaster()'s guard -- written for an unrelated reason -- is what stops
  // this spinning rather than a check anyone added for it.
  ASSERT_TRUE(e.v.unify(x, fx));
  EXPECT_NE(e.v.deref(x), noCell);
  EXPECT_EQ(e.arena.textOf(e.v.deref(x)), "f");
}

TEST(VlogTest, aFailedUnificationIsUndoneByReleasingTheMark) {
  Engine e;
  const auto x = e.v.makeVar();
  const auto y = e.v.makeVar();

  // f(X, a) against f(b, c): X binds, then the second argument refuses. The
  // partial binding is left behind on purpose -- unwinding one binding at a
  // time is what §5.2 exists to avoid.
  const auto left = e.v.makeTerm("f", {x, e.arena.makeCell("a")});
  const auto right =
      e.v.makeTerm("f", {e.arena.makeCell("b"), e.arena.makeCell("c")});

  const auto mark = e.arena.mark();
  EXPECT_FALSE(e.v.unify(left, right));
  EXPECT_FALSE(e.v.isUnbound(x));

  EXPECT_TRUE(e.arena.release(mark));
  EXPECT_TRUE(e.v.isUnbound(x));
  EXPECT_TRUE(e.v.isUnbound(y));
}

TEST(VlogTest, retryingAfterAReleaseBindsTheOtherWay) {
  Engine e;
  const auto x = e.v.makeVar();

  // The shape of a two-clause predicate, without a solver: try, fail, undo,
  // try the next. Neither attempt knows about the other.
  const auto first = e.arena.mark();
  ASSERT_TRUE(e.v.unify(x, e.arena.makeCell("one")));
  EXPECT_EQ(e.arena.textOf(e.v.deref(x)), "one");
  EXPECT_TRUE(e.arena.release(first));

  const auto second = e.arena.mark();
  ASSERT_TRUE(e.v.unify(x, e.arena.makeCell("two")));
  EXPECT_EQ(e.arena.textOf(e.v.deref(x)), "two");
  EXPECT_TRUE(e.arena.discard(second));

  // Discarded rather than released: this one succeeded, so the binding stands.
  EXPECT_EQ(e.arena.textOf(e.v.deref(x)), "two");
}

TEST(VlogTest, unifyingACellWithItselfSucceedsWithoutBinding) {
  Engine e;
  const auto x = e.v.makeVar();
  EXPECT_TRUE(e.v.unify(x, x));
  EXPECT_TRUE(e.v.isUnbound(x));
}

// -- named arguments and open terms (V1a) ----------------------------------

CellRef atom(Engine &e, std::string_view text) {
  return e.arena.makeCell(text);
}

CellRef record(Engine &e, std::string_view functor,
               std::initializer_list<Argument> args, bool open = false) {
  const auto made = e.v.makeRecord(functor, args);
  EXPECT_TRUE(made.has_value());
  if (open) {
    e.v.markOpen(*made);
  }
  return *made;
}

UnifyFailure failureOf(const zigzag::UnifyResult &r) {
  EXPECT_FALSE(r.has_value());
  return r.has_value() ? UnifyFailure::ValueMismatch : r.error();
}

TEST(VlogNamedTest, fieldOrderIsIrrelevant) {
  Engine e;
  const auto x = e.v.makeVar();
  const auto left =
      record(e, "P", {{atom(e, "1"), "a"}, {x, "b"}, {atom(e, "3"), "c"}});
  const auto right = record(
      e, "P", {{atom(e, "3"), "c"}, {atom(e, "2"), "b"}, {atom(e, "1"), "a"}});
  ASSERT_TRUE(e.v.unify(left, right));
  EXPECT_EQ(e.arena.textOf(e.v.deref(x)), "2");
}

TEST(VlogNamedTest, aNameIsNotAPosition) {
  Engine e;
  // The same values under different names must not unify: this is the
  // latent bug flat vagent terms had, where P{a:1} equalled P{b:1}.
  const auto left  = record(e, "P", {{atom(e, "1"), "a"}});
  const auto right = record(e, "P", {{atom(e, "1"), "b"}});
  EXPECT_EQ(failureOf(e.v.unify(left, right)), UnifyFailure::FieldMismatch);
  EXPECT_EQ(e.v.fieldNameOf(e.v.argumentsOf(left).front()), "a");
}

TEST(VlogNamedTest, valuesUnderOneNameStillMustAgree) {
  Engine e;
  const auto left  = record(e, "P", {{atom(e, "1"), "a"}, {atom(e, "2"), "b"}});
  const auto right = record(e, "P", {{atom(e, "2"), "b"}, {atom(e, "9"), "a"}});
  EXPECT_EQ(failureOf(e.v.unify(left, right)), UnifyFailure::FunctorMismatch);
}

TEST(VlogNamedTest, closedAgainstClosedNeedsEqualNameSets) {
  Engine e;
  const auto ab = record(e, "P", {{atom(e, "1"), "a"}, {atom(e, "2"), "b"}});
  const auto a  = record(e, "P", {{atom(e, "1"), "a"}});
  const auto ac = record(e, "P", {{atom(e, "1"), "a"}, {atom(e, "2"), "c"}});
  EXPECT_EQ(failureOf(e.v.unify(ab, a)), UnifyFailure::FieldMismatch);
  EXPECT_EQ(failureOf(e.v.unify(a, ab)), UnifyFailure::FieldMismatch);
  EXPECT_EQ(failureOf(e.v.unify(ab, ac)), UnifyFailure::FieldMismatch);
  EXPECT_TRUE(e.v.unify(
      ab, record(e, "P", {{atom(e, "2"), "b"}, {atom(e, "1"), "a"}})));
}

TEST(VlogNamedTest, openAgainstClosedNeedsEveryOpenNameOnTheClosedSide) {
  Engine e;
  const auto y    = e.v.makeVar();
  const auto open = record(e, "P", {{y, "b"}}, true);
  const auto closed =
      record(e, "P", {{atom(e, "1"), "a"}, {atom(e, "2"), "b"}});
  // The closed side's extra field "a" is ignored, in both argument orders.
  ASSERT_TRUE(e.v.unify(open, closed));
  EXPECT_EQ(e.arena.textOf(e.v.deref(y)), "2");

  const auto y2 = e.v.makeVar();
  EXPECT_TRUE(e.v.unify(closed, record(e, "P", {{y2, "a"}}, true)));
  EXPECT_EQ(e.arena.textOf(e.v.deref(y2)), "1");
}

TEST(VlogNamedTest, openAgainstClosedFailsWhenTheClosedSideLacksAName) {
  Engine e;
  const auto open   = record(e, "P", {{atom(e, "1"), "z"}}, true);
  const auto closed = record(e, "P", {{atom(e, "1"), "a"}});
  EXPECT_EQ(failureOf(e.v.unify(open, closed)), UnifyFailure::FieldMismatch);
  EXPECT_EQ(failureOf(e.v.unify(closed, open)), UnifyFailure::FieldMismatch);
}

TEST(VlogNamedTest, closedAgainstOpenIsTheSameAsOpenAgainstClosed) {
  Engine e;
  const auto closed = record(e, "P", {{atom(e, "1"), "a"}});
  const auto open =
      record(e, "P", {{atom(e, "1"), "a"}, {atom(e, "2"), "b"}}, true);
  // The open term is the one that ignores: here it is the larger, so the
  // closed side lacks "b" and the match fails.
  EXPECT_EQ(failureOf(e.v.unify(closed, open)), UnifyFailure::FieldMismatch);
  EXPECT_TRUE(e.v.isOpen(open));
  EXPECT_FALSE(e.v.isOpen(closed));
}

TEST(VlogNamedTest, openAgainstOpenUnifiesWhatTheyBothName) {
  Engine e;
  const auto x = e.v.makeVar();
  const auto left =
      record(e, "P", {{x, "a"}, {atom(e, "1"), "only-left"}}, true);
  const auto right =
      record(e, "P", {{atom(e, "7"), "a"}, {atom(e, "2"), "r"}}, true);
  ASSERT_TRUE(e.v.unify(left, right));
  EXPECT_EQ(e.arena.textOf(e.v.deref(x)), "7");

  // Disagreement on a shared name still fails, and disjoint names agree
  // vacuously because neither side speaks about the other's fields.
  EXPECT_FALSE(e.v.unify(record(e, "P", {{atom(e, "1"), "a"}}, true),
                         record(e, "P", {{atom(e, "2"), "a"}}, true)));
  EXPECT_TRUE(e.v.unify(record(e, "P", {{atom(e, "1"), "a"}}, true),
                        record(e, "P", {{atom(e, "2"), "b"}}, true)));
}

TEST(VlogNamedTest, aMissingFieldFailsAndBindsNothing) {
  Engine e;
  const auto x     = e.v.makeVar();
  const auto y     = e.v.makeVar();
  const auto left  = record(e, "P", {{x, "a"}, {y, "missing"}}, true);
  const auto right = record(e, "P", {{atom(e, "1"), "a"}});
  EXPECT_EQ(failureOf(e.v.unify(left, right)), UnifyFailure::FieldMismatch);
  // Names are settled before any argument is unified, so nothing to release.
  EXPECT_TRUE(e.v.isUnbound(x));
  EXPECT_TRUE(e.v.isUnbound(y));
}

TEST(VlogNamedTest, aDuplicateFieldIsRefused) {
  Engine e;
  const auto made =
      e.v.makeRecord("P", {{atom(e, "1"), "a"}, {atom(e, "2"), "a"}});
  ASSERT_FALSE(made.has_value());
  EXPECT_EQ(made.error(), TermRefusal::DuplicateField);

  // A term assembled by hand with the same defect is refused by unify.
  const auto term = e.v.makeTerm("P", {atom(e, "1"), atom(e, "2")});
  for (const auto arg : e.v.argumentsOf(term)) {
    ASSERT_TRUE(
        e.arena.link(arg, *e.v.name, zigzag::DimVector::POS, atom(e, "dup")));
  }
  EXPECT_EQ(failureOf(e.v.unify(term, record(e, "P", {{atom(e, "1"), "dup"}}))),
            UnifyFailure::FieldMismatch);
}

TEST(VlogNamedTest, namedRecordsNest) {
  Engine e;
  const auto x = e.v.makeVar();
  const auto left =
      record(e, "Order",
             {{record(e, "Item", {{x, "sku"}, {atom(e, "2"), "qty"}}), "item"},
              {atom(e, "paid"), "state"}});
  const auto right = record(
      e, "Order",
      {{atom(e, "paid"), "state"},
       {record(e, "Item", {{atom(e, "2"), "qty"}, {atom(e, "A1"), "sku"}}),
        "item"}});
  ASSERT_TRUE(e.v.unify(left, right));
  EXPECT_EQ(e.arena.textOf(e.v.deref(x)), "A1");
}

TEST(VlogNamedTest, anOpenTermNestedInsideAClosedOne) {
  Engine e;
  const auto x = e.v.makeVar();
  const auto pattern =
      record(e, "Order", {{record(e, "Item", {{x, "sku"}}, true), "item"}});
  const auto fact = record(
      e, "Order",
      {{record(e, "Item", {{atom(e, "A1"), "sku"}, {atom(e, "2"), "qty"}}),
        "item"}});
  ASSERT_TRUE(e.v.unify(pattern, fact));
  EXPECT_EQ(e.arena.textOf(e.v.deref(x)), "A1");
}

TEST(VlogNamedTest, mixedArgumentsMatchPositionalByPositionAndNamedByName) {
  Engine e;
  const auto x = e.v.makeVar();
  // f(1, a: X) against f(a: 2, 1): the positional lists [1] and [1] agree,
  // the names agree, and where each appears in the chain is irrelevant.
  const auto left  = record(e, "f", {{atom(e, "1"), std::nullopt}, {x, "a"}});
  const auto right = record(e, "f", {{atom(e, "2"), "a"}, {atom(e, "1"), {}}});
  ASSERT_TRUE(e.v.unify(left, right));
  EXPECT_EQ(e.arena.textOf(e.v.deref(x)), "2");

  // A positional argument never stands in for a named one, nor the reverse.
  EXPECT_EQ(failureOf(e.v.unify(record(e, "f", {{atom(e, "1"), {}}}),
                                record(e, "f", {{atom(e, "1"), "a"}}))),
            UnifyFailure::ArityMismatch);
  EXPECT_EQ(failureOf(e.v.unify(
                record(e, "f", {{atom(e, "1"), {}}, {atom(e, "1"), "a"}}),
                record(e, "f", {{atom(e, "1"), {}}, {atom(e, "1"), "b"}}))),
            UnifyFailure::FieldMismatch);
}

TEST(VlogNamedTest, allPositionalTermsBehaveAsBefore) {
  Engine e;
  const auto x = e.v.makeVar();
  ASSERT_TRUE(e.v.unify(e.v.makeTerm("f", {x, atom(e, "b")}),
                        e.v.makeTerm("f", {atom(e, "a"), atom(e, "b")})));
  EXPECT_EQ(e.arena.textOf(e.v.deref(x)), "a");
  EXPECT_EQ(
      failureOf(e.v.unify(e.v.makeTerm("f", {atom(e, "a")}),
                          e.v.makeTerm("f", {atom(e, "a"), atom(e, "b")}))),
      UnifyFailure::ArityMismatch);
}

TEST(VlogNamedTest, releaseRestoresBindingsMadeWhileMatchingNamedTerms) {
  Engine e;
  const auto x = e.v.makeVar();
  const auto y = e.v.makeVar();
  const auto z = e.v.makeVar();
  const auto left =
      record(e, "P", {{x, "a"}, {record(e, "Q", {{y, "k"}}, true), "q"}});
  const auto right = record(
      e, "P",
      {{record(e, "Q", {{atom(e, "5"), "k"}, {atom(e, "6"), "other"}}), "q"},
       {atom(e, "1"), "a"}});

  const auto mark = e.arena.mark();
  ASSERT_TRUE(e.v.unify(left, right));
  EXPECT_FALSE(e.v.isUnbound(x));
  EXPECT_FALSE(e.v.isUnbound(y));
  EXPECT_TRUE(e.arena.release(mark));
  EXPECT_TRUE(e.v.isUnbound(x));
  EXPECT_TRUE(e.v.isUnbound(y));

  // A failure part-way through (the first by name binds, the second refuses)
  // is undone the same way as a positional one.
  const auto bad = record(e, "P", {{atom(e, "2"), "b"}, {atom(e, "1"), "a"}});
  const auto pattern = record(e, "P", {{z, "a"}, {atom(e, "9"), "b"}});
  const auto second  = e.arena.mark();
  EXPECT_FALSE(e.v.unify(pattern, bad));
  EXPECT_FALSE(e.v.isUnbound(z));
  EXPECT_TRUE(e.arena.release(second));
  EXPECT_TRUE(e.v.isUnbound(z));
  // And the same variable binds afresh the other way.
  ASSERT_TRUE(e.v.unify(z, atom(e, "again")));
}

TEST(VlogVariablesTest, variablesOfReportsFirstAppearanceOrderOnce) {
  Engine e;
  const auto x = e.v.makeVar();
  const auto y = e.v.makeVar();
  const auto z = e.v.makeVar();
  // f(g(Y, X), Z, X, a: Y): first appearance is Y, X, Z; repeats are dropped.
  const auto term = record(e, "f",
                           {{e.v.makeTerm("g", {y, x}), std::nullopt},
                            {z, std::nullopt},
                            {x, std::nullopt},
                            {y, "a"}});
  EXPECT_THAT(e.v.variablesOf(term), testing::ElementsAre(y, x, z));
  EXPECT_TRUE(e.v.variablesOf(atom(e, "ground")).empty());
}

TEST(VlogTruthTest, aBooleanIsTheAtomNamingItAndNoOtherText) {
  Engine e;
  // The kind a store gives a text it reads back when that looks like a truth.
  const auto stored = [&](const std::string_view text, const bool truth) {
    const auto cell = atom(e, std::string{text});
    zigzag::expectWritten(
        e.arena.setValueBits(cell, xanadu::ValueKind::Bool, truth ? 1 : 0));
    return cell;
  };
  const auto yes = e.arena.makeScalarCell(true);
  EXPECT_TRUE(e.v.unify(yes, atom(e, "true")));
  EXPECT_FALSE(e.v.unify(yes, atom(e, "false")));
  EXPECT_TRUE(e.v.unify(stored("true", true), yes));
  EXPECT_TRUE(e.v.unify(stored("on", true), atom(e, "on")));
  EXPECT_FALSE(e.v.unify(stored("on", true), stored("yes", true)));
  EXPECT_FALSE(e.v.unify(stored("off", false), stored("no", false)));
  EXPECT_FALSE(e.v.unify(stored("on", true), yes));
}

TEST(VlogVariablesTest, aBoundVariableIsFollowedNotReported) {
  Engine e;
  const auto x    = e.v.makeVar();
  const auto y    = e.v.makeVar();
  const auto term = e.v.makeTerm("f", {x, y});
  ASSERT_TRUE(e.v.unify(x, e.v.makeTerm("g", {y})));
  EXPECT_THAT(e.v.variablesOf(term), testing::ElementsAre(y));
}

TEST(VlogVariablesTest, aCyclicTermIsWalkedOnce) {
  Engine e;
  const auto x  = e.v.makeVar();
  const auto y  = e.v.makeVar();
  const auto fx = e.v.makeTerm("f", {x, y});
  ASSERT_TRUE(e.v.unify(x, fx));
  EXPECT_THAT(e.v.variablesOf(fx), testing::ElementsAre(y));
}

TEST(VlogVariablesTest, aVariableNameLivesOnVarNameAndLeavesNameFree) {
  Engine e;
  const auto x = e.v.makeVar();
  e.v.nameVar(x, "Count");
  EXPECT_EQ(e.v.nameOfVar(x), "Count");
  EXPECT_FALSE(e.arena.linked(x, *e.v.name, zigzag::DimVector::POS));
  EXPECT_FALSE(e.v.fieldNameOf(x));

  // The same cell can now stand as a named field value: its field label is
  // on d.name and its own name is still there.
  const auto term = record(e, "P", {{x, "count"}});
  const auto arg  = e.v.argumentsOf(term).front();
  EXPECT_EQ(e.v.fieldNameOf(arg), "count");
  EXPECT_EQ(e.v.nameOfVar(e.v.deref(arg)), "Count");
  EXPECT_TRUE(e.v.isUnbound(arg));
  ASSERT_TRUE(e.v.unify(term, record(e, "P", {{atom(e, "3"), "count"}})));
  EXPECT_EQ(e.arena.textOf(e.v.deref(x)), "3");
}

} // namespace
