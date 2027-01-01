#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vagent/checker.hpp"
#include "common/xanadu/vagent/parser.hpp"

namespace {
using namespace xanadu::vagent;

std::vector<Diagnostic> diagnostics(std::string_view source) {
  auto program = Parser(source).parseProgram();
  if (!program) {
    ADD_FAILURE() << "checker test must first parse: "
                  << formatDiagnostic(program.error());
    return {program.error()};
  }
  auto result = check(*program);
  return result ? std::vector<Diagnostic>{} : std::move(result.error());
}

std::string describe(const std::vector<Diagnostic> &errors) {
  std::string result;
  for (const auto &error : errors) result += formatDiagnostic(error) + '\n';
  return result;
}

void rejects(std::string_view source, DiagnosticCode code) {
  const auto errors = diagnostics(source);
  EXPECT_FALSE(errors.empty());
  EXPECT_TRUE(std::ranges::any_of(errors, [&](const Diagnostic &error) {
    return error.code == code;
  })) << describe(errors);
}

TEST(VagentCheckerTest, AllTwentyThreeDesignExamplesCheck) {
  for (int index = 1; index <= 23; ++index) {
    std::ostringstream path;
    path << "tests/samples/vagent/mini_" << std::setw(2) << std::setfill('0')
         << index << ".vagent";
    SCOPED_TRACE(path.str());
    std::ifstream input(path.str());
    ASSERT_TRUE(input.is_open());
    const std::string source{std::istreambuf_iterator<char>(input), {}};
    const auto errors = diagnostics(source);
    EXPECT_TRUE(errors.empty()) << describe(errors);
  }
}

TEST(VagentCheckerTest, AllowsEmptiableFieldAssignmentsAndReads) {
  const auto errors = diagnostics(R"(
    event Tick
    goal Work() perform
    agent Worker {
      var task: Intention := none
      on Tick {
        task := adopt Work()
        if task then drop task
        task := none
      }
      plan work for Work { yield }
    }
  )");
  EXPECT_TRUE(errors.empty()) << describe(errors);
}

TEST(VagentCheckerTest, PreservesQueryBindingsOnlyInTheirSuccessScope) {
  const auto valid = diagnostics(R"(
    predicate position(value: Int)
    event Tick
    goal Work() perform
    agent Worker {
      var result: Int := 0
      on Tick { if believes position(?x) then result := x }
      plan work for Work where believes position(?x) { result := x }
    }
  )");
  EXPECT_TRUE(valid.empty()) << describe(valid);
  rejects(R"(
    predicate position(value: Int)
    event Tick
    agent Worker {
      var result: Int := 0
      on Tick {
        if believes position(?x) then result := x
        result := x
      }
    }
  )",
          DiagnosticCode::UnknownName);
}

TEST(VagentCheckerTest, AwaitBindingsAreAvailableAfterResumption) {
  const auto errors = diagnostics(R"(
    predicate position(value: Int)
    goal Work() perform
    agent Worker {
      var result: Int := 0
      plan work for Work {
        await position(?x) within 1s
        result := x
      }
    }
  )");
  EXPECT_TRUE(errors.empty()) << describe(errors);
}

TEST(VagentCheckerTest, PlanGoalPatternsBindPositionally) {
  // `?v` binds the parameter at its position for the whole PlanBody;
  // a parameter under a wildcard position stays visible by name.
  EXPECT_TRUE(diagnostics(R"(
    goal Work(a: Int, b: Int) perform
    agent A {
      plan p for Work(_, ?y) { let z := y + a }
    }
  )")
                  .empty());
  // Arity is checked against the goal's parameter count.
  rejects(R"(
    goal Work(a: Int, b: Int) perform
    agent A { plan p for Work(?x) { } }
  )",
          DiagnosticCode::TypeMismatch);
  // Literal arguments type-check against their parameter's type.
  rejects(R"(
    goal Work(a: Int, b: Int) perform
    agent A { plan p for Work("s", ?y) { } }
  )",
          DiagnosticCode::TypeMismatch);
  // `G()` binds no parameters — goal parameters are not visible.
  rejects(R"(
    goal Work(a: Int) perform
    agent A { plan p for Work() { let z := a } }
  )",
          DiagnosticCode::UnknownName);
  // A bare `G` keeps every parameter visible by name.
  EXPECT_TRUE(diagnostics(R"(
    goal Work(a: Int) perform
    agent A { plan p for Work { let z := a } }
  )")
                  .empty());
}

TEST(VagentCheckerTest, HasNoBooleanTypeOrLiterals) {
  // Success and failure are the only truth: a yes-or-no fact is a
  // nullary predicate, and `true`/`false` are ordinary unknown names.
  rejects(R"(event Tick agent A { var enabled: Bool := 0 })",
          DiagnosticCode::UnknownName);
  rejects(R"(event Tick agent A { on Tick { true & () } })",
          DiagnosticCode::UnknownName);
  rejects(R"(event Tick agent A { on Tick { not false } })",
          DiagnosticCode::UnknownName);
  const auto flag = diagnostics(R"(
    event Enable
    event Tick
    predicate enabled()
    agent A {
      on Enable { believe enabled() }
      on Tick [believes enabled()] {}
    }
  )");
  EXPECT_TRUE(flag.empty()) << describe(flag);
}

TEST(VagentCheckerTest, RejectsTransitiveImpureConditions) {
  rejects(R"(
    event Tick
    agent A {
      var count: Int := 0
      def mutate(): Int { count := count + 1; count }
      def indirectly(): Int { mutate() }
      on Tick [indirectly() > 0] {}
    }
  )",
          DiagnosticCode::ImpureCondition);
}

TEST(VagentCheckerTest, RejectsActionsAndReversibleWritesInConditions) {
  rejects(R"(event Tick event Output agent A { on Tick [emit Output{}] {} })",
          DiagnosticCode::ImpureCondition);
  rejects(R"(event Tick agent A { var n: Int := 0 on Tick [n <- 1] {} })",
          DiagnosticCode::ImpureCondition);
}

TEST(VagentCheckerTest, ReadOnlyAnswersAreTransitivelyChecked) {
  rejects(R"(
    question total(): Int
    agent A {
      var count: Int := 0
      def mutate(): Int { count := 1; count }
      answer total(): Int { mutate() }
    }
  )",
          DiagnosticCode::ImpureCondition);
}

TEST(VagentCheckerTest, FieldInitializersMustBePure) {
  rejects(R"(
    event Tick
    agent A {
      var count: Int := mutate()
      def mutate(): Int { count := 1; count }
    }
  )",
          DiagnosticCode::ImpureCondition);
}

TEST(VagentCheckerTest, IrreversibleAssignmentIsNotAnOperandOfSearch) {
  rejects(
      R"(event Tick agent A { var count: Int := 0 on Tick { (count := 1) & () } })",
      DiagnosticCode::InvalidPosition);
  const auto errors = diagnostics(
      R"(event Tick agent A { var count: Int := 0 on Tick { (count <- 1) & () } })");
  EXPECT_TRUE(errors.empty()) << describe(errors);
}

TEST(VagentCheckerTest, EffectsRequireNativeImplementationAndPositiveDeadline) {
  rejects(R"(capacity Device { effect def run() })",
          DiagnosticCode::MissingDeadline);
  rejects(R"(capacity Device { effect def run() within 0s })",
          DiagnosticCode::MissingDeadline);
  rejects(R"(
    capacity Device { effect def run() within 1s }
    skill Bad implements Device { effect def run() within 1s {} }
  )",
          DiagnosticCode::InvalidDeclaration);
  rejects(R"(capacity Device { def run() } native skill Bad implements Device)",
          DiagnosticCode::InvalidDeclaration);
}

TEST(VagentCheckerTest, EffectsCannotHideInsideExpressionsOrMethods) {
  rejects(R"(
    capacity Device { effect def read(): Int within 1s }
    native skill Host implements Device
    goal Work() perform
    agent A { uses Device install Host()
      plan work for Work { let value := 1 + read() }
    }
  )",
          DiagnosticCode::InvalidPosition);
  rejects(R"(
    capacity Device { effect def read(): Int within 1s }
    native skill Host implements Device
    agent A { uses Device install Host()
      def helper(): Int { read() }
    }
  )",
          DiagnosticCode::InvalidPosition);
}

TEST(VagentCheckerTest, HandlerMayStageAnEffectButCannotReadItsResult) {
  const auto valid = diagnostics(R"(
    event Tick
    capacity Device { effect def read(): Int within 1s }
    native skill Host implements Device
    agent A { uses Device install Host() on Tick { read() } }
  )");
  EXPECT_TRUE(valid.empty()) << describe(valid);
  rejects(R"(
    event Tick
    capacity Device { effect def read(): Int within 1s }
    native skill Host implements Device
    agent A { uses Device install Host() on Tick { let result := read() } }
  )",
          DiagnosticCode::InvalidPosition);
}

TEST(VagentCheckerTest, AskAndYieldArePlanSuspensionStatements) {
  rejects(
      R"(question count(): Int event Tick agent A(peer: Agent) { on Tick { let n := ask peer.count() within 1s } })",
      DiagnosticCode::InvalidPosition);
  rejects(R"(event Tick agent A { on Tick { yield } })",
          DiagnosticCode::InvalidPosition);
}

TEST(VagentCheckerTest, BeliefLoopsCannotSuspend) {
  rejects(R"(
    predicate item(value: Int)
    goal Work() perform
    agent A { plan work for Work { for believes item(?x) do yield } }
  )",
          DiagnosticCode::InvalidPosition);
}

TEST(VagentCheckerTest, WaitDeadlineOperandsMustBeDurations) {
  rejects(
      R"(predicate ready() goal Work() perform agent A { plan work for Work { await ready() within "soon" } })",
      DiagnosticCode::TypeMismatch);
  const auto errors = diagnostics(
      R"(predicate ready() goal Work() perform agent A(wait: Duration) { plan work for Work { await ready() within wait } })");
  EXPECT_TRUE(errors.empty()) << describe(errors);
}

TEST(VagentCheckerTest, ReturnTypesAndPositionsAreChecked) {
  rejects(R"(agent A { def count(): Int { "wrong" } })",
          DiagnosticCode::TypeMismatch);
  rejects(R"(agent A { def count(): Int { return "wrong" } })",
          DiagnosticCode::TypeMismatch);
  rejects(R"(event Tick agent A { on Tick { return 1 } })",
          DiagnosticCode::InvalidPosition);
}

TEST(VagentCheckerTest, DefWithoutResultTypeTakesItFromItsBody) {
  // The goal-directed `capped`: no `: Int`, no `if`, no `return`.
  const auto capped = diagnostics(R"(
    event Set { value: Int }
    agent Limits {
      var stored: Int := 0
      on Set { stored := capped(occurrence.value) }
      def capped(value: Int) { value > 5 | value }
    }
  )");
  EXPECT_TRUE(capped.empty()) << describe(capped);
  // Every `return` joins the body's own value.
  const auto returns = diagnostics(R"(
    event Set { value: Int }
    agent Limits {
      var stored: Int := 0
      def pick(n: Int) {
        if n > 3 then return 3
        n
      }
      def note(n: Int) { stored := n }
      on Set { stored := pick(occurrence.value); note(1) }
    }
  )");
  EXPECT_TRUE(returns.empty()) << describe(returns);
  // The inferred type is the one a caller sees.
  rejects(
      R"(event Set { value: Int } agent A { var s: Str := "" def capped(value: Int) { value > 5 | value } on Set { s := capped(occurrence.value) } })",
      DiagnosticCode::TypeMismatch);
  rejects(R"(agent A { def label(n: Int) {
             if n > 3 then return "big"
             n
           } })",
          DiagnosticCode::TypeMismatch);
  // A recursive def must say what it produces.
  rejects(R"(agent A { def count(n: Int) { n > 0 & count(n - 1) | 0 } })",
          DiagnosticCode::TypeMismatch);
  const auto declared = diagnostics(
      R"(agent A { def count(n: Int): Int { n > 0 & count(n - 1) | 0 } })");
  EXPECT_TRUE(declared.empty()) << describe(declared);
  // A capacity signature still means what it declares.
  rejects(
      R"(capacity Scale { def adjust(n: Int) } skill Broken implements Scale { def adjust(n: Int): Int { n } })",
      DiagnosticCode::TypeMismatch);
}

TEST(VagentCheckerTest, InferredResultTypesAreWrittenBackForLowering) {
  auto program = Parser(R"(
    agent Limits { def capped(value: Int) { value > 5 | value } }
  )")
                     .parseProgram();
  ASSERT_TRUE(program.has_value());
  const auto checked = check(*program);
  ASSERT_TRUE(checked.has_value()) << describe(checked.error());
  const auto &method = program->declarations.front().members.front();
  ASSERT_TRUE(method.result.has_value());
  EXPECT_EQ(method.result->name, "Int");
}

TEST(VagentCheckerTest,
     CallsCheckArityArgumentTypesAndCapacityImplementations) {
  rejects(
      R"(event Tick agent A { def count(n: Int): Int { n } on Tick { count("wrong") } })",
      DiagnosticCode::TypeMismatch);
  rejects(
      R"(event Tick agent A { def count(n: Int): Int { n } on Tick { count() } })",
      DiagnosticCode::TypeMismatch);
  rejects(
      R"(capacity Scale { def adjust(n: Int): Int } skill Broken implements Scale {})",
      DiagnosticCode::InvalidDeclaration);
  rejects(
      R"(capacity Scale { def adjust(n: Int): Int } skill Broken implements Scale { def adjust(n: Str): Int { 1 } })",
      DiagnosticCode::TypeMismatch);
}

TEST(VagentCheckerTest, TypeNamesAndNameConventionsAreChecked) {
  rejects(R"(agent lower {})", DiagnosticCode::InvalidIdentifier);
  rejects(R"(agent A { var Count: Int := 0 })",
          DiagnosticCode::InvalidIdentifier);
  rejects(R"(agent A { var value: Missing := 0 })",
          DiagnosticCode::UnknownName);
  rejects(R"(agent A { var value: Map<Int> := none })",
          DiagnosticCode::TypeMismatch);
}

TEST(VagentCheckerTest, HasNoOptTypeOnlyEmptiablePlaces) {
  // Emptiness belongs to a place declared `:= none`, never to a type or a
  // value: `Opt` is an ordinary unknown name, a place that starts full
  // can't be emptied, and results, fields and arguments are always
  // present.
  rejects(R"(agent A { var value: Opt<Int> := none })",
          DiagnosticCode::UnknownName);
  rejects(R"(event Tick agent A { var count: Int := 0
                                  on Tick { count := none } })",
          DiagnosticCode::TypeMismatch);
  rejects(R"(agent A { def f(): Int { none } })", DiagnosticCode::TypeMismatch);
  rejects(R"(event Note { text: Str } event Tick
             agent A { on Tick { emit Note{text: none} } })",
          DiagnosticCode::TypeMismatch);
  rejects(R"(event Tick agent A { on Tick { let x := none } })",
          DiagnosticCode::TypeMismatch);
  // An emptiable place reads as its value type, and a plan local may be
  // declared emptiable too.
  const auto errors = diagnostics(R"(
    event Tick
    event Seen { who: Agent }
    goal Work() perform
    agent A {
      var last: Agent := none
      on Tick { emit Seen{who: last} }
      on Seen as s { last := s.who }
      plan work for Work {
        let next: Int := none
        next := 2
        next > 1
      }
    }
  )");
  EXPECT_TRUE(errors.empty()) << describe(errors);
}

TEST(VagentCheckerTest, FieldNamesAdmitScreamingCaseCharsets) {
  // Stdlib-plan §3 rule 3: agent `var`s may carry canonical charsets in
  // SCREAMING_CASE; PascalCase and methods keep their refusals.
  EXPECT_TRUE(
      diagnostics(R"(agent A { var DIGITS: Str := "0123456789" })").empty());
  EXPECT_TRUE(
      diagnostics(R"(agent A { var IDENT_PART_CHARS: Str := "abc_019" })")
          .empty());
  rejects(R"(agent A { var Count: Int := 0 })",
          DiagnosticCode::InvalidIdentifier);
  rejects(R"(agent A { var Digits_123: Str := "x" })",
          DiagnosticCode::InvalidIdentifier);
  rejects(R"(agent A { def DIGITS(): Int { 1 } })",
          DiagnosticCode::InvalidIdentifier);
}

TEST(VagentCheckerTest, RejectsDuplicateNamesAndNonLeadingPredicateKeys) {
  rejects(R"(event Tick event Tick)", DiagnosticCode::DuplicateName);
  rejects(R"(agent A { var count: Int := 0 var count: Int := 1 })",
          DiagnosticCode::DuplicateName);
  rejects(R"(predicate item(value: Int, key id: Str))",
          DiagnosticCode::InvalidDeclaration);
}

TEST(VagentCheckerTest, BeliefAndQuestionSignaturesAreNotUntypedEscapeHatches) {
  rejects(
      R"(predicate item(value: Int) event Tick agent A { on Tick { believe item("wrong") } })",
      DiagnosticCode::TypeMismatch);
  rejects(
      R"(predicate item(value: Int) event Tick agent A { on Tick { believe item(?x) } })",
      DiagnosticCode::UnknownName);
  rejects(
      R"(question count(): Int agent A { answer count(): Str { "wrong" } })",
      DiagnosticCode::TypeMismatch);
  rejects(R"(agent A { answer absent(): Int { 0 } })",
          DiagnosticCode::UnknownName);
}

TEST(VagentCheckerTest, EventsHaveImplicitTypedMetadataAndInheritance) {
  const auto errors = diagnostics(R"(
    event Base { value: Int }
    event Detail extends Base { tag: Str }
    agent A {
      on Base as e { let value := e.value; let source := e.source; let time := e.time }
      on Detail as e { let value := e.value; let tag := e.tag }
    }
  )");
  EXPECT_TRUE(errors.empty()) << describe(errors);
  rejects(R"(event Bad { source: Agent })", DiagnosticCode::InvalidDeclaration);
  rejects(R"(event Base { value: Int } event Bad extends Base { value: Int })",
          DiagnosticCode::DuplicateName);
  rejects(R"(event A extends B event B extends A)",
          DiagnosticCode::InvalidDeclaration);
}

TEST(VagentCheckerTest, RecordFieldsAreCheckedByNameAndType) {
  rejects(
      R"(record Point { x: Int } event Tick agent A { on Tick { let p := Point{} } })",
      DiagnosticCode::TypeMismatch);
  rejects(
      R"(record Point { x: Int } event Tick agent A { on Tick { let p := Point{x: "wrong"} } })",
      DiagnosticCode::TypeMismatch);
  rejects(
      R"(record Point { x: Int } event Tick agent A { on Tick { let p := Point{x: 1, x: 2} } })",
      DiagnosticCode::DuplicateName);
}

TEST(VagentCheckerTest, UnknownNamesAndUnavailableModulesAreRefused) {
  rejects(R"(event Tick agent A { on Tick { missing() } })",
          DiagnosticCode::UnknownName);
  rejects(R"(import other:module agent A {})",
          DiagnosticCode::InvalidDeclaration);
  rejects(R"(agent A { uses Missing })", DiagnosticCode::UnknownName);
}

TEST(VagentCheckerTest, NumericTypesDoNotCoerceAndIntMinimumIsContextual) {
  rejects(R"(agent A { var count: Int := 1.0 })", DiagnosticCode::TypeMismatch);
  rejects(R"(agent A { var count: Int := 9223372036854775808 })",
          DiagnosticCode::TypeMismatch);
  const auto errors =
      diagnostics(R"(agent A { var count: Int := -9223372036854775808 })");
  EXPECT_TRUE(errors.empty()) << describe(errors);
}

TEST(VagentCheckerTest, GoalKindsRequireTheirDeclaredConditions) {
  rejects(R"(goal Ready() achieve agent A { on Initialize { adopt Ready() } })",
          DiagnosticCode::InvalidDeclaration);
  rejects(
      R"(goal Ready() maintain agent A { on Initialize { adopt Ready() } })",
      DiagnosticCode::InvalidDeclaration);
  rejects(R"(goal Work() perform { succeed when 1 == 1 })",
          DiagnosticCode::InvalidDeclaration);
}

TEST(VagentCheckerTest, NominalRecordsHaveNoInventedOrdering) {
  rejects(R"(record Point { x: Int } event Tick agent A {
    on Tick { if Point{x: 1} < Point{x: 2} then () }
  })",
          DiagnosticCode::TypeMismatch);
  const auto errors = diagnostics(R"(event Tick agent A {
    on Tick { if "a" < "b" then () }
  })");
  EXPECT_TRUE(errors.empty()) << describe(errors);
}

TEST(VagentCheckerTest, BuiltinTypeNamesCannotBeShadowed) {
  rejects(R"(record Int { value: Str })", DiagnosticCode::DuplicateName);
  rejects(R"(agent Agent {})", DiagnosticCode::DuplicateName);
  // `Map` is a reserved word (the `Map{…}` literal), so the parser
  // refuses it as a name before the checker sees it.
  auto mapRecord = Parser(R"(record Map { value: Int })").parseProgram();
  ASSERT_FALSE(mapRecord.has_value());
  EXPECT_EQ(mapRecord.error().code, DiagnosticCode::Syntax);
}

TEST(VagentCheckerTest, InheritedCapacitySignaturesMustAgree) {
  rejects(R"(
    capacity First { def value(n: Int): Int }
    capacity Second { def value(n: Str): Int }
    capacity Both extends First, Second {}
  )",
          DiagnosticCode::TypeMismatch);
  rejects(R"(
    capacity First { effect def value() within 1s }
    capacity Second { effect def value() within 2s }
    capacity Both extends First, Second {}
  )",
          DiagnosticCode::TypeMismatch);
  rejects(R"(
    capacity First { effect def value() within 1s }
    capacity Second { def value() }
    capacity Both extends First, Second {}
  )",
          DiagnosticCode::TypeMismatch);
  rejects(R"(
    capacity First { effect preempts def value() within 1s }
    capacity Second { effect def value() within 1s }
    capacity Both extends First, Second {}
  )",
          DiagnosticCode::TypeMismatch);
  rejects(R"(
    capacity First { def value(n: Int): Int }
    capacity Second { def value(n: Str): Int }
    skill Both implements First, Second { def value(n: Str): Int { 0 } }
  )",
          DiagnosticCode::TypeMismatch);
  const auto errors = diagnostics(R"(
    capacity First { effect def value() within 1s }
    capacity Second { effect def value() within 1_000ms }
    capacity Both extends First, Second {}
    native skill Host implements Both
  )");
  EXPECT_TRUE(errors.empty()) << describe(errors);
}

TEST(VagentCheckerTest, NestedInitializerExpressionsCannotSuspend) {
  rejects(R"(
    capacity Device { effect def read(): Int within 1s }
    native skill Host implements Device
    goal Work() perform
    agent A { uses Device install Host()
      plan work for Work {
        let value := if 1 == 1 then read() else read()
      }
    }
  )",
          DiagnosticCode::InvalidPosition);
  const auto errors = diagnostics(R"(
    capacity Device { effect def read(): Int within 1s }
    native skill Host implements Device
    goal Work() perform
    agent A { uses Device install Host()
      plan work for Work { if 1 == 1 then read() else read() }
    }
  )");
  EXPECT_TRUE(errors.empty()) << describe(errors);
}

TEST(VagentCheckerTest, ReversibleAssignmentsCannotWrapSuspension) {
  rejects(R"(
    capacity Device { effect def read(): Int within 1s }
    native skill Host implements Device
    goal Work() perform
    agent A { uses Device install Host() var result: Int := 0
      plan work for Work { result <- read() }
    }
  )",
          DiagnosticCode::InvalidPosition);
  rejects(R"(
    question count(): Int
    goal Work() perform
    agent A(peer: Agent) { var result: Int := 0
      plan work for Work { result <- ask peer.count() within 1s }
    }
  )",
          DiagnosticCode::InvalidPosition);
}

TEST(VagentCheckerTest, NegationDoesNotExportFailedQueryBindings) {
  rejects(R"(
    predicate item(value: Int)
    event Tick
    agent A { var result: Int := 0
      on Tick { if not believes item(?x) then result := x }
    }
  )",
          DiagnosticCode::UnknownName);
}

TEST(VagentCheckerTest, OnlySuccessfulAlternativesConstrainDefiniteBindings) {
  for (const auto condition :
       {"(believes item(?x) | fail)", "(fail | believes item(?x))"}) {
    const auto errors =
        diagnostics(std::string("predicate item(value: Int) event Tick agent A "
                                "{ var result: Int := 0 on Tick { if ") +
                    condition + " then result := x } }");
    EXPECT_TRUE(errors.empty()) << describe(errors);
  }
}

TEST(VagentCheckerTest, PureHelpersMayReadTopLevelIntentionContents) {
  const auto errors = diagnostics(R"(
    event Tick
    agent A {
      def how_many(): Int { *intentions() }
      on Tick [how_many() > 0] {}
    }
  )");
  EXPECT_TRUE(errors.empty()) << describe(errors);
}

TEST(VagentCheckerTest, DerivedCapacityImplementationProvidesPureBaseMethod) {
  const auto errors = diagnostics(R"(
    capacity Base { def sample(): Int }
    capacity Derived extends Base {}
    skill Implementation implements Derived { def sample(): Int { 1 } }
    event Tick
    agent A { uses Base install Implementation()
      on Tick [sample() > 0] {}
    }
  )");
  EXPECT_TRUE(errors.empty()) << describe(errors);
}

TEST(VagentCheckerTest,
     WildcardFactsMustNotBeAssertedAndBindingsHaveValueNames) {
  rejects(R"(predicate item(value: Int) event Tick agent A {
    on Tick { believe item(?_) }
  })",
          DiagnosticCode::InvalidPosition);
  rejects(R"(predicate item(value: Int) event Tick agent A {
    on Tick { tell parent item(?_) }
  })",
          DiagnosticCode::InvalidPosition);
  rejects(R"(predicate item(value: Int) event Tick agent A {
    on Tick [believes item(?Value)] {}
  })",
          DiagnosticCode::InvalidIdentifier);
  const auto errors =
      diagnostics(R"(predicate item(value: Int) event Tick agent A {
    on Tick { forget item(?_) }
  })");
  EXPECT_TRUE(errors.empty()) << describe(errors);
}

TEST(VagentCheckerTest,
     SignedMinimumMagnitudeIsParsedRatherThanSpellingMatched) {
  for (const auto literal : {"-0x08000000000000000", "-09223372036854775808",
                             "-0X8000000000000000"}) {
    const auto errors = diagnostics(
        std::string("agent A { var minimum: Int := ") + literal + " }");
    EXPECT_TRUE(errors.empty()) << describe(errors);
  }
  rejects(R"(agent A { var minimum: Int := 0x08000000000000000 })",
          DiagnosticCode::TypeMismatch);
}

TEST(VagentCheckerTest, InheritanceDiamondsVisitCompletedSubgraphsOnce) {
  std::string source = "capacity C0 {} capacity C1 extends C0 {} ";
  for (int i = 2; i <= 24; ++i)
    source += "capacity C" + std::to_string(i) + " extends C" +
              std::to_string(i - 1) + ", C" + std::to_string(i - 2) + " {} ";
  const auto errors = diagnostics(source);
  EXPECT_TRUE(errors.empty()) << describe(errors);
}

TEST(VagentCheckerTest, EffectRecoveryHasTypedCauseAndValueFallback) {
  const auto errors = diagnostics(R"(
    event Problem { cause: Str }
    capacity Device { effect def read(): Int within 1s }
    native skill Host implements Device
    goal Work() perform
    agent A { uses Device install Host() var result: Int := 0
      plan work for Work {
        result := read() else 0
        let next := read() else { emit Problem{cause: cause}; 0 }
        result := next
      }
    }
  )");
  EXPECT_TRUE(errors.empty()) << describe(errors);
  rejects(R"(
    capacity Device { effect def read(): Int within 1s }
    native skill Host implements Device
    goal Work() perform
    agent A { uses Device install Host()
      plan work for Work { let value := read() else "wrong" }
    }
  )",
          DiagnosticCode::TypeMismatch);
}

TEST(VagentCheckerTest, DiscardedEffectResultAllowsRecoveryActionsAndWaits) {
  const auto errors = diagnostics(R"(
    predicate ready()
    event Problem { cause: Str }
    capacity Device { effect def read(): Int within 1s }
    native skill Host implements Device
    goal Work() perform
    agent A { uses Device install Host()
      plan work for Work {
        read() else { emit Problem{cause: cause}; await ready() within 1s }
      }
    }
  )");
  EXPECT_TRUE(errors.empty()) << describe(errors);
}

TEST(VagentCheckerTest, RecoveryDoesNotTurnOrdinaryCallsIntoEffectStatements) {
  rejects(R"(
    goal Work() perform
    agent A { def value(): Int { 1 }
      plan work for Work { let result := value() else 0 }
    }
  )",
          DiagnosticCode::InvalidPosition);
  rejects(R"(
    capacity Device { def read(): Int }
    skill Host implements Device { def read(): Int { 1 } }
    goal Work() perform
    agent A { uses Device install Host()
      plan work for Work { read() else 0 }
    }
  )",
          DiagnosticCode::InvalidPosition);
}

TEST(VagentCheckerTest, HandlerEffectsHaveNoSynchronousRecoveryBranch) {
  rejects(R"(
    event Tick
    capacity Device { effect def read(): Int within 1s }
    native skill Host implements Device
    agent A { uses Device install Host()
      on Tick { read() else 0 }
    }
  )",
          DiagnosticCode::InvalidPosition);
}

TEST(VagentCheckerTest, EffectRecoveryCauseDoesNotEscapeItsBranch) {
  rejects(R"(
    capacity Device { effect def read(): Int within 1s }
    native skill Host implements Device
    goal Work() perform
    agent A { uses Device install Host()
      plan work for Work { read() else 0; Logging.info(cause) }
    }
  )",
          DiagnosticCode::UnknownName);
}

TEST(VagentCheckerTest, DeepFlatCapacityChainsUsePreparedIterativeInterfaces) {
  constexpr int depth = 8000;
  std::string source;
  for (int i = depth; i > 0; --i)
    source += "capacity C" + std::to_string(i) + " extends C" +
              std::to_string(i - 1) + " {} ";
  source +=
      "capacity C0 { def value(): Int } skill Implementation implements C" +
      std::to_string(depth) +
      " { def value(): Int { 1 } } "
      "event Tick agent A { uses C0 install Implementation() "
      "on Tick [value() > 0] {} }";
  const auto errors = diagnostics(source);
  EXPECT_TRUE(errors.empty()) << describe(errors);
}

TEST(VagentCheckerTest, DeepFlatEventChainsRetainTypedInheritedFields) {
  constexpr int depth = 2000;
  std::string source;
  for (int i = depth; i > 0; --i)
    source += "event E" + std::to_string(i) + " extends E" +
              std::to_string(i - 1) + " {} ";
  source += "event E0 { value: Int } agent A { on E" + std::to_string(depth) +
            " as e { let value := e.value } }";
  const auto errors = diagnostics(source);
  EXPECT_TRUE(errors.empty()) << describe(errors);
}

TEST(VagentCheckerTest, DeepInheritanceCycleIsDiagnosedWithoutNativeRecursion) {
  constexpr int depth = 8000;
  std::string source;
  for (int i = depth; i > 0; --i)
    source += "capacity C" + std::to_string(i) + " extends C" +
              std::to_string(i - 1) + " {} ";
  source += "capacity C0 extends C" + std::to_string(depth) + " {}";
  rejects(source, DiagnosticCode::InvalidDeclaration);
}

TEST(VagentCheckerTest, InheritanceWorkLimitsRefuseWithoutPartialSuccess) {
  auto program =
      Parser(
          "capacity Base { def value(): Int } capacity Derived extends Base {}")
          .parseProgram();
  ASSERT_TRUE(program.has_value());
  auto limited = check(*program, CheckLimits{.maxInheritanceWork = 1});
  ASSERT_FALSE(limited.has_value());
  EXPECT_TRUE(std::ranges::any_of(limited.error(), [](const Diagnostic &error) {
    return error.detail.find("CheckLimits::maxInheritanceWork") !=
           std::string::npos;
  }));
  auto ample = check(*program, CheckLimits{.maxInheritanceWork = 100});
  EXPECT_TRUE(ample.has_value());
}

TEST(VagentCheckerTest, FlattenedInterfaceWorkIsAccountedNotJustGraphDepth) {
  std::string source = "capacity C0 { def m0(): Int } ";
  for (int i = 1; i <= 100; ++i)
    source += "capacity C" + std::to_string(i) + " extends C" +
              std::to_string(i - 1) + " { def m" + std::to_string(i) +
              "(): Int } ";
  auto program = Parser(source).parseProgram();
  ASSERT_TRUE(program.has_value());
  auto limited = check(*program, CheckLimits{.maxInheritanceWork = 1000});
  ASSERT_FALSE(limited.has_value());
  EXPECT_TRUE(std::ranges::any_of(limited.error(), [](const Diagnostic &error) {
    return error.detail.find("CheckLimits::maxInheritanceWork") !=
           std::string::npos;
  }));
  auto ample = check(*program, CheckLimits{.maxInheritanceWork = 100'000});
  EXPECT_TRUE(ample.has_value()) << (ample ? "" : describe(ample.error()));
}

TEST(VagentCheckerTest, PublicAstExpressionDepthIsCheckedBeforePurity) {
  auto program = Parser("agent A { def value(): Int { 1 } }").parseProgram();
  ASSERT_TRUE(program.has_value());
  auto &body = program->declarations.front().members.front().body;
  for (int i = 0; i < 300; ++i) {
    auto unary  = std::make_unique<Expr>();
    unary->kind = ExprKind::Unary;
    unary->text = "-";
    unary->children.push_back(std::move(body));
    body = std::move(unary);
  }
  auto limited = check(*program);
  ASSERT_FALSE(limited.has_value());
  EXPECT_NE(describe(limited.error()).find("maxExpressionDepth"),
            std::string::npos);
  auto ample = check(*program, CheckLimits{.maxExpressionDepth = 400});
  EXPECT_TRUE(ample.has_value()) << (ample ? "" : describe(ample.error()));
}

TEST(VagentCheckerTest, PublicAstExpressionNodeBudgetCountsWideTrees) {
  auto program =
      Parser("agent A { def values(): [Int] { [1] } }").parseProgram();
  ASSERT_TRUE(program.has_value());
  auto &body = program->declarations.front().members.front().body;
  body       = std::make_unique<Expr>();
  body->kind = ExprKind::List;
  for (int i = 0; i < 300; ++i) {
    auto value  = std::make_unique<Expr>();
    value->kind = ExprKind::Integer;
    value->text = "1";
    body->children.push_back(std::move(value));
  }
  auto limited = check(*program, CheckLimits{.maxExpressionNodes = 100});
  ASSERT_FALSE(limited.has_value());
  EXPECT_NE(describe(limited.error()).find("maxExpressionNodes"),
            std::string::npos);
  EXPECT_TRUE(check(*program).has_value());
}

TEST(VagentCheckerTest, PreflightVisitsEveryExpressionMetadataEdge) {
  for (const auto member : {&Expr::scope, &Expr::recipients, &Expr::deadline,
                            &Expr::guard, &Expr::recovery}) {
    auto program = Parser("agent A { def value(): Int { 1 } }").parseProgram();
    ASSERT_TRUE(program.has_value());
    auto &body   = program->declarations.front().members.front().body;
    Expr *cursor = body.get();
    for (int i = 0; i < 300; ++i) {
      cursor->*member = std::make_unique<Expr>();
      cursor          = (cursor->*member).get();
    }
    auto limited = check(*program);
    ASSERT_FALSE(limited.has_value());
    EXPECT_NE(describe(limited.error()).find("maxExpressionDepth"),
              std::string::npos);
  }
}

TEST(VagentCheckerTest, PublicAstDeclarationAndTypeNestingHaveLimits) {
  Program program;
  program.declarations.emplace_back();
  Decl *cursor = &program.declarations.back();
  for (int i = 0; i < 300; ++i) {
    cursor->members.emplace_back();
    cursor = &cursor->members.back();
  }
  auto declarations = check(program);
  ASSERT_FALSE(declarations.has_value());
  EXPECT_NE(describe(declarations.error()).find("maxDeclarationDepth"),
            std::string::npos);

  auto typed = Parser("agent A { def value(): Int { 1 } }").parseProgram();
  ASSERT_TRUE(typed.has_value());
  Type *type = &*typed->declarations.front().members.front().result;
  for (int i = 0; i < 300; ++i) {
    type->name = "List";
    type->arguments.emplace_back();
    type = &type->arguments.back();
  }
  type->name = "Int";
  auto types = check(*typed);
  ASSERT_FALSE(types.has_value());
  EXPECT_NE(describe(types.error()).find("maxTypeDepth"), std::string::npos);
}

TEST(VagentCheckerTest, PublicAstTotalNodeBudgetAndEventShapeAreValidated) {
  Program program;
  program.declarations.resize(300);
  auto total = check(program, CheckLimits{.maxAstNodes = 100});
  ASSERT_FALSE(total.has_value());
  EXPECT_NE(describe(total.error()).find("maxAstNodes"), std::string::npos);
  program.declarations.resize(1);
  auto &event = program.declarations.front();
  event.kind  = DeclKind::Event;
  event.name  = "Derived";
  event.names = {"Base", "Other"};
  auto shape  = check(program);
  ASSERT_FALSE(shape.has_value());
  EXPECT_NE(describe(shape.error()).find("only one base event"),
            std::string::npos);
}

TEST(VagentCheckerTest, PurityWorkBoundsRepeatedReverseCallChainPasses) {
  std::string source = "event Tick agent A { var count: Int := 0 ";
  for (int i = 0; i < 80; ++i)
    source += "def m" + std::to_string(i) + "(): Int { m" +
              std::to_string(i + 1) + "() } ";
  source += "def m80(): Int { count := count + 1; count } ";
  auto program = Parser(source + "}").parseProgram();
  ASSERT_TRUE(program.has_value());
  auto limited = check(*program, CheckLimits{.maxPurityWork = 2000});
  ASSERT_FALSE(limited.has_value());
  EXPECT_NE(describe(limited.error()).find("CheckLimits::maxPurityWork"),
            std::string::npos);
  auto ample = check(*program, CheckLimits{.maxPurityWork = 100'000});
  EXPECT_TRUE(ample.has_value()) << (ample ? "" : describe(ample.error()));

  auto guarded = Parser(source + "on Tick [m0() > 0] {} }").parseProgram();
  ASSERT_TRUE(guarded.has_value());
  auto impure = check(*guarded, CheckLimits{.maxPurityWork = 100'000});
  ASSERT_FALSE(impure.has_value());
  EXPECT_TRUE(std::ranges::any_of(impure.error(), [](const Diagnostic &error) {
    return error.code == DiagnosticCode::ImpureCondition;
  })) << describe(impure.error());
}

TEST(VagentCheckerTest, LargeFlatOwnerResolvesLastMethodWithoutRepeatedScans) {
  std::string source = "agent A { ";
  for (int i = 0; i < 8000; ++i)
    source += "def m" + std::to_string(i) + "(): Int { last() } ";
  source += "def last(): Int { 1 } }";
  auto program = Parser(source).parseProgram();
  ASSERT_TRUE(program.has_value());
  auto result = check(*program);
  EXPECT_TRUE(result.has_value()) << (result ? "" : describe(result.error()));
}

TEST(VagentCheckerTest, ResolutionWorkRefusalCanBeRetriedWithLargerBudget) {
  auto program = Parser(R"(
    capacity Reader { def read(): Int }
    skill Host implements Reader { def read(): Int { 1 } }
    event Tick
    agent A { uses Reader install Host()
      var count: Int := 0
      def value(): Int { read() }
      on Tick [value() > 0] { count := value() }
    }
  )")
                     .parseProgram();
  ASSERT_TRUE(program.has_value());
  auto limited = check(*program, CheckLimits{.maxResolutionWork = 20});
  ASSERT_FALSE(limited.has_value());
  EXPECT_NE(describe(limited.error()).find("CheckLimits::maxResolutionWork"),
            std::string::npos);
  auto ample = check(*program, CheckLimits{.maxResolutionWork = 10'000});
  EXPECT_TRUE(ample.has_value()) << (ample ? "" : describe(ample.error()));
}

TEST(VagentCheckerTest, RepeatedInheritedSignatureComparisonsDebitTypeWeight) {
  std::string parameters;
  for (int i = 0; i < 80; ++i) {
    if (i != 0) parameters += ", ";
    parameters += "p" + std::to_string(i) + ": [[Int]]";
  }
  std::string source = "capacity C0 { def value(" + parameters +
                       "): Int } capacity Other { def value(" + parameters +
                       "): Int } ";
  for (int i = 1; i <= 60; ++i)
    source += "capacity C" + std::to_string(i) + " extends C" +
              std::to_string(i - 1) + ", Other {} ";
  auto program = Parser(source).parseProgram();
  ASSERT_TRUE(program.has_value());
  auto limited = check(*program, CheckLimits{.maxResolutionWork = 3000});
  ASSERT_FALSE(limited.has_value());
  EXPECT_NE(describe(limited.error()).find("CheckLimits::maxResolutionWork"),
            std::string::npos);
  auto ample = check(*program, CheckLimits{.maxResolutionWork = 100'000});
  EXPECT_TRUE(ample.has_value()) << (ample ? "" : describe(ample.error()));
}

TEST(VagentCheckerTest, LargeGoalPlanBindingsUseIndexedParameterNames) {
  constexpr int count = 3000;
  std::string source  = "goal Work(";
  for (int i = 0; i < count; ++i) {
    if (i != 0) source += ", ";
    source += "p" + std::to_string(i) + ": Int";
  }
  source += ") perform agent A { plan work for Work(";
  for (int i = count - 1; i >= 0; --i) {
    if (i != count - 1) source += ", ";
    source += "?p" + std::to_string(i);
  }
  source += ") { let value := p2999 + p0 } }";
  auto program = Parser(source).parseProgram();
  ASSERT_TRUE(program.has_value());
  auto limited = check(*program, CheckLimits{.maxResolutionWork = 100});
  ASSERT_FALSE(limited.has_value());
  EXPECT_NE(describe(limited.error()).find("CheckLimits::maxResolutionWork"),
            std::string::npos);
  auto ample = check(*program);
  EXPECT_TRUE(ample.has_value()) << (ample ? "" : describe(ample.error()));
  rejects("goal Work() perform agent A { plan work for Work(missing) {} }",
          DiagnosticCode::TypeMismatch);
}

TEST(VagentCheckerTest, ManyGlobalGoalsRetainConcreteCheckedOwnerContexts) {
  std::string source = "goal G0() achieve { succeed when count > 0 } ";
  for (int i = 1; i < 4000; ++i)
    source += "goal G" + std::to_string(i) + "() perform ";
  source += "agent A { var count: Int := 1 ";
  for (int i = 0; i < 4000; ++i)
    source +=
        "plan p" + std::to_string(i) + " for G" + std::to_string(i) + " {} ";
  source += "}";
  auto program = Parser(source).parseProgram();
  ASSERT_TRUE(program.has_value());
  auto result = check(*program);
  EXPECT_TRUE(result.has_value()) << (result ? "" : describe(result.error()));
}

TEST(VagentCheckerTest, CellsPathsTypeAsCellLists) {
  const auto errors = diagnostics(R"(
    event Tick
    agent A {
      var head: [Cell] := cells"##"
      def members(target: Cell): [Cell] { cells"$target" }
      on Tick { let found := cells"##/d.items" }
    }
  )");
  EXPECT_TRUE(errors.empty()) << describe(errors);
}

TEST(VagentCheckerTest, CellsPathsCheckAnchorsAgainstTheEnvironment) {
  rejects(R"(agent A { def members(target: Int): [Cell] { cells"$target" } })",
          DiagnosticCode::TypeMismatch);
  rejects(R"(agent A { def members(): [Cell] { cells"$ghost" } })",
          DiagnosticCode::UnknownName);
}

TEST(VagentCheckerTest, CellsCreationIsImpure) {
  rejects(R"(event Tick agent A { on Tick [cells"##/+d.x%\"y\""] {} })",
          DiagnosticCode::ImpureCondition);
  rejects(R"(question members(): [Cell]
             agent A { answer members(): [Cell] { cells"##/+d.x%\"y\"" } })",
          DiagnosticCode::ImpureCondition);
  const auto traversal = diagnostics(R"(
    question members(): [Cell]
    agent A { answer members(): [Cell] { cells"##/d.x" } }
  )");
  EXPECT_TRUE(traversal.empty()) << describe(traversal);
}

TEST(VagentCheckerTest, CellsPathsReportEmbeddedSyntaxAndUnsupportedForms) {
  rejects(R"(agent A { var v: [Cell] := cells"##/d.x/d.y" })",
          DiagnosticCode::InvalidDeclaration);
  rejects(R"(agent A { var v: [Cell] := cells"(((" })", DiagnosticCode::Syntax);
  rejects(R"(agent A { var v: [Cell] := cells"##[+d.x]" })",
          DiagnosticCode::InvalidDeclaration);
}

// ---- §5.5 'static' staged evaluation ------------------------------------

std::vector<Diagnostic> diagnostics(Program &program,
                                    const FragmentTable &fragments) {
  auto result = check(program, fragments);
  return result ? std::vector<Diagnostic>{} : std::move(result.error());
}

const Expr *findKind(const Expr &expression, ExprKind kind) {
  if (expression.kind == kind) return &expression;
  for (const auto &child : expression.children)
    if (child)
      if (const auto *hit = findKind(*child, kind)) return hit;
  for (const ExprPtr *slot :
       {&expression.scope, &expression.recipients, &expression.deadline,
        &expression.guard, &expression.recovery})
    if (*slot)
      if (const auto *hit = findKind(**slot, kind)) return hit;
  return nullptr;
}

const Expr *findKind(const Decl &decl, ExprKind kind) {
  for (const ExprPtr *slot : {&decl.initializer, &decl.body, &decl.guard,
                              &decl.trigger, &decl.deadline})
    if (*slot)
      if (const auto *hit = findKind(**slot, kind)) return hit;
  for (const auto &contract : decl.contracts)
    if (contract.condition)
      if (const auto *hit = findKind(*contract.condition, kind)) return hit;
  for (const auto &clause : decl.goalClauses)
    if (clause.condition)
      if (const auto *hit = findKind(*clause.condition, kind)) return hit;
  for (const auto &member : decl.members)
    if (const auto *hit = findKind(member, kind)) return hit;
  return nullptr;
}

const Expr *findKind(const Program &program, ExprKind kind) {
  for (const auto &decl : program.declarations)
    if (const auto *hit = findKind(decl, kind)) return hit;
  return nullptr;
}

// A code"…" record keyed on the literal's own loc — the shape expand's
// fragment table carries, minted here without an expand pass.
FragmentRecord codeRecord(std::string_view inner, bool closed = true) {
  auto body = Parser::parseCodeBody(inner);
  EXPECT_TRUE(body.has_value()) << (body ? "" : formatDiagnostic(body.error()));
  FragmentRecord record;
  if (body) record.body = std::move(*body);
  record.closed = closed;
  return record;
}

TEST(VagentCheckerTest, StaticFoldsPureClosedScalars) {
  const auto errors = diagnostics(R"(
    event Tick
    agent A {
      var started: Int := static (2 * 3)
      var count: Int := 0
      def measure(): Int { static (60 * 1000) }
      def offset(): Int {
        let base := 5
        let shifted := static (base * 2)
        let folded := static (static (3) + 1)
        shifted + folded + count + static { let a := 2; a * 3 }
      }
      on Tick [static (1 < 2)] { count := count + 1 }
    }
  )");
  EXPECT_TRUE(errors.empty()) << describe(errors);
}

TEST(VagentCheckerTest, StaticOperandAdmitsPureMemberCalls) {
  // A pure, non-effect member `def` of the enclosing agent is a
  // stage-0 callable — order-free, since the eval runs after the
  // member walk links every `sym +d.values → head`.
  const auto errors = diagnostics(R"(
    agent A {
      def calls(): Int { let base := 4
                         static (later(2, 3)) + static (later(0, base)) }
      def later(a: Int, b: Int): Int { a * 10 + b }
      def nested(): Int { static (later(1, static (5))) }
    }
  )");
  EXPECT_TRUE(errors.empty()) << describe(errors);
  // Impure members stay refused at the purity arm.
  rejects(R"(agent A { var count: Int := 0
             def bump(): Int { count := count + 1 }
             def f(): Int { static (bump()) } })",
          DiagnosticCode::ImpureCondition);
  // A call under a non-agent owner has no stage-0 callable surface.
  rejects(R"(capacity Nav { def probe(): Int }
             skill S implements Nav {
               def helper(): Int { 1 }
               def probe(): Int { static (helper()) }
             })",
          DiagnosticCode::InvalidPosition);
}

TEST(VagentCheckerTest, StaticOperandMustBePure) {
  rejects(R"(agent A { var count: Int := 0
             def f(): Int { static (count := 1) } })",
          DiagnosticCode::ImpureCondition);
  rejects(R"(agent A { var count: Int := 0
             def f(): Int { static (count <- 1) } })",
          DiagnosticCode::ImpureCondition);
  // A mutating cells"…" is impure and an arena read — both arms name it.
  const auto errors = diagnostics(
      R"(agent A { def f(): Int { static (cells"##/+d.x%\"y\"") } })");
  EXPECT_TRUE(std::ranges::any_of(errors, [](const Diagnostic &error) {
    return error.code == DiagnosticCode::ImpureCondition;
  })) << describe(errors);
}

TEST(VagentCheckerTest, StaticOperandBarsArenaReadingAndRuntimeForms) {
  // Non-mutating traversal is pureBody-pure yet still an arena read.
  rejects(R"(agent A { def f(): Int { static (cells"##/d.x") } })",
          DiagnosticCode::InvalidPosition);
  rejects(R"(predicate p() agent A { def f(): Int { static (believes p()) } })",
          DiagnosticCode::InvalidPosition);
  rejects(R"(predicate p(x: Int)
             agent A { def f(): Int { static (findall(?x, p(?x))) } })",
          DiagnosticCode::InvalidPosition);
  // Stage-0's callables are pure member defs only — `run`, builtins
  // and qualified calls are not stage-0 callables.
  rejects(R"(agent A { def f(): Int { static (run(f)) } })",
          DiagnosticCode::InvalidPosition);
  rejects(R"(agent A { def f(): Int { static (text(1)) } })",
          DiagnosticCode::InvalidPosition);
  rejects(R"(agent A { def f(): Int { static (self.f()) } })",
          DiagnosticCode::InvalidPosition);
  // The implicit names name arena positions, not values.
  rejects(R"(agent A { var count: Int := 0
             def f(): Int { static (self.count) } })",
          DiagnosticCode::InvalidPosition);
  rejects(R"(event Tick agent A {
             on Tick { let n := static (occurrence); n }
           })",
          DiagnosticCode::InvalidPosition);
}

TEST(VagentCheckerTest, StaticOperandBarsRuntimeBoundNames) {
  // var fields, parameters and lets of run-time values are not closed.
  rejects(R"(agent A { var count: Int := 0
             def f(): Int { static (count) } })",
          DiagnosticCode::InvalidPosition);
  rejects(R"(agent A { def f(target: Int): Int { static (target) } })",
          DiagnosticCode::InvalidPosition);
  rejects(R"(agent A { var count: Int := 0
             def f(): Int { let a := count; static (a) } })",
          DiagnosticCode::InvalidPosition);
  rejects(R"(agent A { def g(): Int { 1 }
             def f(): Int { let a := g(); static (a) } })",
          DiagnosticCode::InvalidPosition);
  // A composite initializer is a runtime value too — only literal-,
  // static- and closed-alias inits mint manifest cells.
  rejects(R"(agent A { def f(): Int { let a := 2 + 3; static (a) } })",
          DiagnosticCode::InvalidPosition);
}

TEST(VagentCheckerTest, StaticResultMustBeLiteralExpressible) {
  // A Cell-typed name is also not closed; the type arm still names itself.
  const auto cell = diagnostics(
      R"(agent A { def f(target: Cell): Int { static (target) } })");
  EXPECT_TRUE(std::ranges::any_of(cell, [](const Diagnostic &error) {
    return error.code == DiagnosticCode::TypeMismatch;
  })) << describe(cell);
  rejects(R"(agent A { def f(): Int { static ([1, 2]) } })",
          DiagnosticCode::TypeMismatch);
  rejects(R"(agent A { def f(): Int { static (1s) } })",
          DiagnosticCode::TypeMismatch);
  rejects(R"(agent A { def f(): Int { static (fail) } })",
          DiagnosticCode::TypeMismatch);
}

TEST(VagentCheckerTest, ResidualSpliceIsANamedRefusal) {
  rejects(R"(agent A { def f(): Int { splice x } })",
          DiagnosticCode::Unsupported);
}

TEST(VagentCheckerTest, CodeLiteralWithoutAFragmentRecordIsANamedRefusal) {
  // check() without a table cannot honor a code"…" literal — the expand
  // stage's record is the literal's checked shape.
  rejects(R"(agent A { def f(): Int { static { code"1"; 5 } } })",
          DiagnosticCode::InvalidDeclaration);
  rejects(R"(agent A { def f(): Int { let c := code"1"; 5 } })",
          DiagnosticCode::InvalidDeclaration);
}

TEST(VagentCheckerTest, StaticOperandEmbedsOnlyClosedFragments) {
  const std::string source =
      R"(agent A { def f(): Int { static { code"1"; 5 } } })";
  auto program = Parser(source).parseProgram();
  ASSERT_TRUE(program.has_value()) << formatDiagnostic(program.error());
  const auto *literal = findKind(*program, ExprKind::Code);
  ASSERT_NE(literal, nullptr);
  FragmentTable table;
  table[{literal->loc, std::nullopt}] = codeRecord("1", false);
  const auto errors                   = diagnostics(*program, table);
  EXPECT_TRUE(std::ranges::any_of(errors, [](const Diagnostic &error) {
    return error.code == DiagnosticCode::InvalidPosition;
  })) << describe(errors);
}

TEST(VagentCheckerTest, StaticOperandReadsClosedFragments) {
  const std::string source =
      R"(agent A { def f(): Int { static { code"1"; 5 } } })";
  auto program = Parser(source).parseProgram();
  ASSERT_TRUE(program.has_value()) << formatDiagnostic(program.error());
  const auto *literal = findKind(*program, ExprKind::Code);
  ASSERT_NE(literal, nullptr);
  FragmentTable table;
  table[{literal->loc, std::nullopt}] = codeRecord("1", true);
  const auto errors                   = diagnostics(*program, table);
  EXPECT_TRUE(errors.empty()) << describe(errors);
}

TEST(VagentCheckerTest, StaticOnACodeLiteralIsATypeRefusal) {
  // A closed fragment is a fine *operand member*; a code"…" *result* is not
  // literal-expressible — the value type arm, not closedness, refuses it.
  const std::string source = R"(agent A { def f(): Int { static (code"1") } })";
  auto program             = Parser(source).parseProgram();
  ASSERT_TRUE(program.has_value()) << formatDiagnostic(program.error());
  const auto *literal = findKind(*program, ExprKind::Code);
  ASSERT_NE(literal, nullptr);
  FragmentTable table;
  table[{literal->loc, std::nullopt}] = codeRecord("1", true);
  const auto errors                   = diagnostics(*program, table);
  EXPECT_TRUE(std::ranges::any_of(errors, [](const Diagnostic &error) {
    return error.code == DiagnosticCode::TypeMismatch;
  })) << describe(errors);
}

// ---- §5.3 env records (cap$N capture aliases) ---------------------------

std::unique_ptr<Expr> makeExpr(ExprKind kind, std::string text = {}) {
  auto expr  = std::make_unique<Expr>();
  expr->kind = kind;
  expr->text = std::move(text);
  return expr;
}

TEST(VagentCheckerTest, EnvRecordsSeedCapAliasesIntoTheBody) {
  const std::string source = R"(agent A {
    var count: Int := 0
    def f(): Int { let c := code"ignored"; count }
  })";
  auto program             = Parser(source).parseProgram();
  ASSERT_TRUE(program.has_value()) << formatDiagnostic(program.error());
  const auto *literal = findKind(*program, ExprKind::Code);
  ASSERT_NE(literal, nullptr);
  // The record's env names 'cap$0' as the alias of 'count'; the body reads
  // the alias as count's own binding.
  auto sum = makeExpr(ExprKind::Binary, "+");
  sum->children.push_back(makeExpr(ExprKind::Identifier, "cap$0"));
  sum->children.push_back(makeExpr(ExprKind::Integer, "1"));
  auto record         = codeRecord("1");
  record.body.body    = std::move(sum);
  record.env["cap$0"] = "count";
  FragmentTable table;
  table[{literal->loc, std::nullopt}] = std::move(record);
  const auto errors                   = diagnostics(*program, table);
  EXPECT_TRUE(errors.empty()) << describe(errors);
}

TEST(VagentCheckerTest, CapAliasesAreReadOnlyAndUnvaluedInStatic) {
  const std::string source = R"(agent A {
    var count: Int := 0
    def f(): Int { let c := code"ignored"; count }
  })";
  auto program             = Parser(source).parseProgram();
  ASSERT_TRUE(program.has_value()) << formatDiagnostic(program.error());
  const auto *literal = findKind(*program, ExprKind::Code);
  ASSERT_NE(literal, nullptr);

  const auto recordWith = [&](ExprPtr body) {
    auto record         = codeRecord("1");
    record.body.body    = std::move(body);
    record.env["cap$0"] = "count";
    FragmentTable table;
    table[{literal->loc, std::nullopt}] = std::move(record);
    return diagnostics(*program, table);
  };

  // A capture is never a place — splice substitution never writes one.
  {
    auto assign = makeExpr(ExprKind::Binary, ":=");
    assign->children.push_back(makeExpr(ExprKind::Identifier, "cap$0"));
    assign->children.push_back(makeExpr(ExprKind::Integer, "3"));
    const auto errors = recordWith(std::move(assign));
    EXPECT_TRUE(std::ranges::any_of(errors, [](const Diagnostic &error) {
      return error.code == DiagnosticCode::InvalidPosition;
    })) << describe(errors);
  }
  // The capture names a cell, not a literal value — unvalued for 'static'.
  {
    auto staged = makeExpr(ExprKind::Static);
    staged->children.push_back(makeExpr(ExprKind::Identifier, "cap$0"));
    const auto errors = recordWith(std::move(staged));
    EXPECT_TRUE(std::ranges::any_of(errors, [](const Diagnostic &error) {
      return error.code == DiagnosticCode::InvalidPosition;
    })) << describe(errors);
  }
}

TEST(VagentCheckerTest, RefusesReservedDescriptorKeysAsDefParameterNames) {
  const char *reserved[] = {"result", "produced", "pure", "closed", "arity"};
  for (const char *name : reserved) {
    const std::string source =
        std::string("agent A { def f(") + name + ": Int): Int { 1 } }";
    rejects(source, DiagnosticCode::InvalidIdentifier);
  }
}

TEST(VagentCheckerTest,
     RefusesReservedDescriptorKeysAsCodeFragmentParameterNames) {
  const char *reserved[] = {"result", "produced", "pure", "closed", "arity"};
  for (const char *name : reserved) {
    const std::string source =
        "agent A { def f(): Int { let c := code\"placeholder\"; 1 } }";
    auto program = Parser(source).parseProgram();
    ASSERT_TRUE(program.has_value()) << formatDiagnostic(program.error());
    const auto *literal = findKind(*program, ExprKind::Code);
    ASSERT_NE(literal, nullptr);
    const std::string inner = std::string(name) + ": Int | " + name;
    FragmentTable table;
    table[{literal->loc, std::nullopt}] = codeRecord(inner, true);
    const auto errors                   = diagnostics(*program, table);
    EXPECT_TRUE(std::ranges::any_of(errors,
                                    [](const Diagnostic &error) {
                                      return error.code ==
                                             DiagnosticCode::InvalidIdentifier;
                                    }))
        << "Expected InvalidIdentifier for reserved name: " << name << "\n"
        << describe(errors);
  }
}

TEST(VagentCheckerTest, StdMetaNewBuiltinsTypecheckWithImport) {
  const std::string source = R"(
    import std:meta
    agent A {
      def test_builtins(c: Cell): Int {
        let r1 := register(c)
        let r2 := register_all([c])
        let s1: Str := registration(c)
        let d1 := dim_named("v")
        let b1 := as_body(code"1")
        let h1: Cell := head_of(code"1")
        let v1 := var_of(c, "x")
        let m1: Cell := make_cell(42)
        let w1 := boot_writer()
        let l1 := boot_linker()
        let j1: () := join_batch(c)
        let f1 := build_fragment(c)
        let cf1 := compile_fragment("mod", ["arg"], "res", c)
        1
      }
    }
  )";
  auto program             = Parser(source).parseProgram();
  ASSERT_TRUE(program.has_value()) << formatDiagnostic(program.error());
  FragmentTable table;
  for (const auto &decl : program->declarations) {
    if (decl.kind == DeclKind::Agent) {
      for (const auto &member : decl.members) {
        if (member.kind == DeclKind::Method && member.body) {
          std::vector<const Expr *> stack{member.body.get()};
          while (!stack.empty()) {
            const auto *e = stack.back();
            stack.pop_back();
            if (e->kind == ExprKind::Code) {
              table[{e->loc, std::nullopt}] = codeRecord("1", true);
            }
            for (const auto &child : e->children) {
              if (child) stack.push_back(child.get());
            }
          }
        }
      }
    }
  }
  const auto errors = diagnostics(*program, table);
  EXPECT_TRUE(errors.empty()) << describe(errors);
}

TEST(VagentCheckerTest, StdMetaNewNamesAreReservedUnderImport) {
  const char *metaNames[] = {
      "register",        "register_all", "registration", "dim_named",
      "as_body",         "head_of",      "var_of",       "make_cell",
      "boot_writer",     "boot_linker",  "join_batch",   "build_fragment",
      "compile_fragment"};
  for (const char *name : metaNames) {
    const std::string source = std::string("import std:meta\nagent A { def ") +
                               name + "(): Int { 1 } }";
    rejects(source, DiagnosticCode::InvalidIdentifier);

    const std::string sourceLet =
        std::string("import std:meta\nagent A { def f(): Int { let ") + name +
        " := 1; 1 } }";
    rejects(sourceLet, DiagnosticCode::InvalidIdentifier);
  }
}

TEST(VagentCheckerTest, StdMetaNewBuiltinsRequireImport) {
  const char *metaCalls[] = {
      "register(c)",
      "register_all([c])",
      "registration(c)",
      "dim_named(\"v\")",
      "as_body(code\"1\")",
      "head_of(code\"1\")",
      "var_of(c, \"x\")",
      "make_cell(42)",
      "boot_writer()",
      "boot_linker()",
      "join_batch(c)",
      "build_fragment(c)",
      "compile_fragment(\"mod\", [\"arg\"], \"res\", c)"};
  for (const char *call : metaCalls) {
    const std::string source =
        std::string("agent A { def f(c: Cell): Int { ") + call + "; 1 } }";
    rejects(source, DiagnosticCode::UnknownName);
  }
}

TEST(VagentCheckerTest, ScalarStringAndIntegerBuiltinsTypecheckAsPure) {
  const std::string source = R"(
    question test_scalars(): Int
    agent A {
      answer test_scalars(): Int {
        let len: Int := str_len("hello")
        let b: Int := byte_at("hello", 1)
        let sub: Str := str_slice("hello", 1, 3)
        let s: Str := int_to_str(42)
        let n: Int := str_to_int("42")
        len
      }
    }
  )";
  const auto errors        = diagnostics(source);
  EXPECT_TRUE(errors.empty()) << describe(errors);
}

TEST(VagentCheckerTest, UniversalOneBasedIndexingHarmonization) {
  // A Str counts from 1: s[0] is refused with DiagnosticCode::InvalidPosition.
  rejects(
      R"(
    agent A {
      def f(): Str {
        let s: Str := "hello"
        s[0]
      }
    }
  )",
      DiagnosticCode::InvalidPosition);

  // Lists count from 1 too, for reads, writes and slices.
  const auto valid = diagnostics(R"(
    agent A {
      def f(): Int {
        let xs: List<Int> := [10, 20, 30]
        let s: Str := "world"
        let first: Int := xs[1]
        xs[1] := 99
        let ch: Str := s[1]
        let tail: List<Int> := xs[2..3]
        first
      }
    }
  )");
  EXPECT_TRUE(valid.empty()) << describe(valid);

  rejects(
      R"(
    agent A {
      def f(): Int {
        let xs: List<Int> := [10, 20, 30]
        xs[0]
      }
    }
  )",
      DiagnosticCode::InvalidPosition);
  rejects(
      R"(
    agent A {
      def f(): Int {
        let xs: List<Int> := [10, 20, 30]
        xs[0] := 99
        xs[1]
      }
    }
  )",
      DiagnosticCode::InvalidPosition);
  rejects(
      R"(
    agent A {
      def f(): Int {
        let xs: List<Int> := [10, 20, 30]
        xs[-1]
      }
    }
  )",
      DiagnosticCode::InvalidPosition);

  // A map index is a key, not a position, so 0 is valid there.
  const auto mapKey = diagnostics(R"(
    agent A {
      def f(): Str {
        let m: Map<Int, Str> := Map { 0: "zero" }
        m[0]
      }
    }
  )");
  EXPECT_TRUE(mapKey.empty()) << describe(mapKey);
}

TEST(VagentCheckerTest, AMissingAnswerFailsAndAlternationSuppliesTheFallback) {
  // There is no optional value: a lookup that finds nothing fails, and
  // `a | b` takes b when a fails. Both arms must agree on a type.
  const auto valid = diagnostics(R"(
    record Item { id: Int, label: Str }
    agent A {
      def first_id(items: List<Item>): Int { items[1].id | 42 }
      def count(m: Map<Str, Int>): Int { m["k"] | 0 }
      def parsed(text: Str): Int { str_to_int(text) | 0 }
    }
  )");
  EXPECT_TRUE(valid.empty()) << describe(valid);

  rejects(R"(
    agent A {
      def f(n: Int): Int { n | "fallback" }
    }
  )",
          DiagnosticCode::TypeMismatch);

  // `Opt<T>` and `Option<T>` are not type names.
  rejects(R"(agent A { def f(a: Opt<Int>): Int { 1 } })",
          DiagnosticCode::UnknownName);
  rejects(R"(agent A { def f(a: Option<Int>): Int { 1 } })",
          DiagnosticCode::UnknownName);
}

TEST(VagentCheckerTest, MapTypeSynthesisMethodsAndSubscript) {
  const auto valid = diagnostics(R"(
    agent A {
      def test_map(): Int {
        let m: Map<Str, Int> := Map { "alpha": 1, "beta": 2 }
        let empty: Map<Str, Int> := Map {}
        let found: Int := m["alpha"]
        let got: Int := m.get("beta")
        let has: () := m.contains("alpha")
        let has2: () := m.has("beta")
        let keys: List<Str> := m.keys()
        let count: Int := m.len()
        let mutable_map: Map<Str, Int> := Map {}
        mutable_map["key"] := 100
        count
      }
      def test_loop(m: Map<Str, Int>): Int {
        for (k, v) in m do {
          let key_name: Str := k
          let val_num: Int := v
        }
        for k in m do {
          let key_name: Str := k
        }
        1
      }
    }
  )");
  EXPECT_TRUE(valid.empty()) << describe(valid);

  // Disallowed map key type
  rejects(
      R"(
    agent A {
      def f(): Int {
        let m := Map { [1, 2]: "bad" }
        1
      }
    }
  )",
      DiagnosticCode::TypeMismatch);

  // Subscript assignment type mismatch
  rejects(
      R"(
    agent A {
      def f(): Int {
        let m: Map<Str, Int> := Map {}
        m[42] := 10
        1
      }
    }
  )",
      DiagnosticCode::TypeMismatch);

  rejects(
      R"(
    agent A {
      def f(): Int {
        let m: Map<Str, Int> := Map {}
        m["key"] := "not an int"
        1
      }
    }
  )",
      DiagnosticCode::TypeMismatch);
}

TEST(VagentCheckerTest, MapKeyDomainAdmitsOnlyCanonicalScalars) {
  const auto valid = diagnostics(R"(
    agent A {
      def keys(c: Cell): Int {
        let by_str: Map<Str, Int> := Map { "k": 1 }
        let by_int: Map<Int, Str> := Map { 7: "v" }
        let by_cell: Map<Cell, Str> := Map { c: "cell" }
        let lit_cell: Map<Cell, Int> := Map { c: 0 }
        1
      }
    }
  )");
  EXPECT_TRUE(valid.empty()) << describe(valid);

  // Float is a scalar but not an ordered canonical key.
  rejects(
      R"(
    agent A {
      def f(): Int {
        let m: Map<Float, Int> := Map {}
        1
      }
    }
  )",
      DiagnosticCode::TypeMismatch);

  // CellRef is a C++-internal name, never a surface key type.
  rejects(
      R"(
    agent A {
      def f(): Int {
        let m: Map<CellRef, Int> := Map {}
        1
      }
    }
  )",
      DiagnosticCode::TypeMismatch);

  // MicroVersion orders lexicographically at the VM boundary — it may be
  // a value but never a key.
  rejects(
      R"(
    agent A {
      def f(): Int {
        let m: Map<MicroVersion, Int> := Map {}
        1
      }
    }
  )",
      DiagnosticCode::TypeMismatch);

  rejects(
      R"(
    agent A {
      def f(): Int {
        let m: Map<List<Int>, Str> := Map {}
        1
      }
    }
  )",
      DiagnosticCode::TypeMismatch);

  // The same domains bind literal inference, not just annotations.
  rejects(
      R"(
    agent A {
      def f(): Int {
        let m := Map { 1.5: "x" }
        1
      }
    }
  )",
      DiagnosticCode::TypeMismatch);

  rejects(
      R"(
    agent A {
      def f(): Int {
        let m := Map { @HEAD: 1 }
        1
      }
    }
  )",
      DiagnosticCode::TypeMismatch);
}

TEST(VagentCheckerTest, MapValueDomainAdmitsTypesAndDefersCategories) {
  const auto valid = diagnostics(R"(
    event Ping
    agent A {
      def values(c: Cell): Int {
        let scalars: Map<Str, Float> := Map {}
        let cell_map: Map<Str, Cell> := Map {}
        let list_map: Map<Str, List<Int>> := Map {}
        let nested: Map<Str, Map<Int, Str>> := Map {}
        let code_map: Map<Str, Code> := Map {}
        let version_map: Map<Str, MicroVersion> := Map {}
        let scalar_union: Map<Str, CellValue> := Map {}
        let err_map: Map<Str, ZigzagError> := Map {}
        let unit_map: Map<Str, ()> := Map {}
        let event_map: Map<Str, Ping> := Map {}
        1
      }
    }
  )");
  EXPECT_TRUE(valid.empty()) << describe(valid);

  // Every deferred agent-runtime handle category rejects at formation.
  for (const std::string_view deferred :
       {"Agent", "Space", "Intention", "Timer", "Event"}) {
    SCOPED_TRACE(std::string(deferred));
    const std::string source = std::string(R"(
    agent A {
      def f(): Int {
        let m: Map<Str, )") + std::string(deferred) +
                               R"(> := Map {}
        1
      }
    }
  )";
    rejects(source, DiagnosticCode::TypeMismatch);
  }

  // Result is return-type-only — rejected in map value position.
  rejects(
      R"(
    agent A {
      def f(): Int {
        let m: Map<Str, Result<Int, Str>> := Map {}
        1
      }
    }
  )",
      DiagnosticCode::TypeMismatch);

  // Literal inference applies the same deferred rule.
  rejects(
      R"(
    agent A {
      def f(a: Agent): Int {
        let m := Map { "k": a }
        1
      }
    }
  )",
      DiagnosticCode::TypeMismatch);

  rejects(
      R"(
    agent A {
      def f(e: Event): Int {
        let m := Map { "k": e }
        1
      }
    }
  )",
      DiagnosticCode::TypeMismatch);
}

TEST(VagentCheckerTest, ResultTypeIsAdmittedOnlyAsSignatureResult) {
  const auto valid = diagnostics(R"(
    import std:zigzag as zz
    agent A {
      def seal(c: Cell): MicroVersion {
        zz.promote(c, 0)
      }
      // Result has no producer (Q3), so the signature is admitted over a
      // self-call rather than a constructor.
      def sealed_result(c: Cell): Result<MicroVersion, ZigzagError> {
        sealed_result(c)
      }
    }
  )");
  EXPECT_TRUE(valid.empty()) << describe(valid);

  // A let annotation is a value position.
  rejects(
      R"(
    agent A {
      def f(): Int {
        let r: Result<Int, Str> := 0
        1
      }
    }
  )",
      DiagnosticCode::TypeMismatch);

  // A parameter is a value position.
  rejects(
      R"(
    agent A {
      def f(r: Result<Int, Str>): Int { 1 }
    }
  )",
      DiagnosticCode::TypeMismatch);

  // A record field is a value position.
  rejects(
      R"(
    record Box { r: Result<Int, Str> }
  )",
      DiagnosticCode::TypeMismatch);

  // Result nested inside another type argument is still a value position.
  rejects(
      R"(
    agent A {
      def f(): List<Result<Int, Str>> { [] }
    }
  )",
      DiagnosticCode::TypeMismatch);

  // A user declaration named Result shadows the builtin generic and
  // stays an ordinary value type.
  const auto shadowed = diagnostics(R"(
    record Result { ok: Int }
    agent A {
      def f(r: Result): Int { 1 }
    }
  )");
  EXPECT_TRUE(shadowed.empty()) << describe(shadowed);
}

TEST(VagentCheckerTest, ZigzagSurfaceIsQualifierKeyedAndImportGated) {
  const auto valid = diagnostics(R"(
    import std:zigzag as zz
    agent A {
      def exercise(c: Cell, v: CellValue): Int {
        let made: Cell := zz.make_cell("hello")
        let text: Str := zz.text_of(made)
        zz.set_text(made, "world")
        zz.set_value(made, v)
        zz.set_value(made, "scalar")
        zz.set_value(made, 42)
        zz.set_value(made, 1.5)
        zz.set_value(made, 1)
        let dim: Cell := zz.resolve_dim("d.x")
        let sealed := zz.promote(made, 0)
        let sealed_budget := zz.promote(made, 100)
        1
      }
      def seal(c: Cell): MicroVersion {
        zz.promote(c, 0)
      }
      // Result has no producer (Q3), so the signature is admitted over a
      // self-call rather than a constructor.
      def sealed_result(c: Cell): Result<MicroVersion, ZigzagError> {
        sealed_result(c)
      }
    }
  )");
  EXPECT_TRUE(valid.empty()) << describe(valid);

  // Without the import the qualified spelling resolves nothing.
  rejects(
      R"(
    agent A {
      def f(): Int {
        let c := zz.make_cell("x")
        1
      }
    }
  )",
      DiagnosticCode::UnknownName);

  // The import alone admits no unqualified row — every §10.4 verb is
  // qualifier-keyed.
  rejects(
      R"(
    import std:zigzag
    agent A {
      def f(): Int {
        let c := make_cell("x")
        1
      }
    }
  )",
      DiagnosticCode::UnknownName);

  rejects(
      R"(
    import std:zigzag as zz
    agent A {
      def f(c: Cell): Int {
        let t := text_of(c)
        1
      }
    }
  )",
      DiagnosticCode::UnknownName);

  // make_cell's Str parameter is enforced under the zigzag qualifier.
  rejects(
      R"(
    import std:zigzag as zz
    agent A {
      def f(): Int {
        let c := zz.make_cell(42)
        1
      }
    }
  )",
      DiagnosticCode::TypeMismatch);

  // Cell is not a CellValue member — the union is scalars only.
  rejects(
      R"(
    import std:zigzag as zz
    agent A {
      def f(c: Cell): Int {
        zz.set_value(c, c)
        1
      }
    }
  )",
      DiagnosticCode::TypeMismatch);

  // Unqualified make_cell still resolves to std:meta's (any) -> Cell row:
  // the int argument only fits the meta signature, never §10.4's Str.
  const auto metaKeepsResolution = diagnostics(R"(
    import std:meta
    import std:zigzag as zz
    agent A {
      def f(): Int {
        let c: Cell := make_cell(42)
        let e: Cell := zz.make_cell("x")
        1
      }
    }
  )");
  EXPECT_TRUE(metaKeepsResolution.empty()) << describe(metaKeepsResolution);
}

TEST(VagentCheckerTest, MicroVersionTypeCheckingAndIsolation) {
  const auto valid = diagnostics(R"(
    import std:hypertime
    agent A {
      def test_mv(): MicroVersion {
        let v1: MicroVersion := @HEAD
        let v2: MicroVersion := @2a4
        let eq: MicroVersion := v1 == v2
        let ne: MicroVersion := v1 != v2
        let lt: MicroVersion := v1 < v2
        let lte: MicroVersion := v1 <= v2
        let gt: MicroVersion := v1 > v2
        let gte: MicroVersion := v1 >= v2
        eq
      }
      def test_hypertime(v: MicroVersion): () {
        let p: MicroVersion := parent(v)
        let anc: () := is_ancestor_of(p, v)
        let n: Int := depth(v)
        anc
      }
    }
  )");
  EXPECT_TRUE(valid.empty()) << describe(valid);

  // Strict isolation: MicroVersion does not unify with Str or Int
  rejects(
      R"(
    agent A {
      def f(): MicroVersion {
        "HEAD"
      }
    }
  )",
      DiagnosticCode::TypeMismatch);

  rejects(
      R"(
    agent A {
      def f(): MicroVersion {
        42
      }
    }
  )",
      DiagnosticCode::TypeMismatch);

  rejects(
      R"(
    agent A {
      def f(): MicroVersion {
        @HEAD == "HEAD"
      }
    }
  )",
      DiagnosticCode::TypeMismatch);
}

TEST(VagentCheckerTest, PatternMatchingAndExhaustiveness) {
  // Exhaustive literal match: a variable arm covers the rest
  const auto validLiteral = diagnostics(R"(
    agent A {
      def f(n: Int): Int {
        match n with {
          0 => { 1 }
          ?x => { x }
        }
      }
    }
  )");
  EXPECT_TRUE(validLiteral.empty()) << describe(validLiteral);

  // Non-exhaustive literal match
  rejects(
      R"(
    agent A {
      def f(n: Int): Int {
        match n with {
          0 => { 1 }
        }
      }
    }
  )",
      DiagnosticCode::TypeMismatch);

  // `none` is not a pattern: a value is never empty
  rejects(
      R"(
    agent A {
      def f(n: Int): Int {
        match n with {
          none => { 0 }
          _ => { 1 }
        }
      }
    }
  )",
      DiagnosticCode::TypeMismatch);

  // MicroVersion pattern match
  const auto validMvMatch = diagnostics(R"(
    agent A {
      def f(v: MicroVersion): Int {
        match v with {
          @HEAD => { 1 }
          _ => { 0 }
        }
      }
    }
  )");
  EXPECT_TRUE(validMvMatch.empty()) << describe(validMvMatch);

  // Tuple pattern
  const auto validTuple = diagnostics(R"(
    agent A {
      def f(p: (Int, Str)): Int {
        match p with {
          (?n, ?s) => { n }
        }
      }
    }
  )");
  EXPECT_TRUE(validTuple.empty()) << describe(validTuple);

  // Let refutable pattern with diverging else
  const auto validLet = diagnostics(R"(
    agent A {
      def f(p: (Int, Str)): Str {
        let (1, ?s) := p else { return "other" }
        s
      }
    }
  )");
  EXPECT_TRUE(validLet.empty()) << describe(validLet);

  // Let refutable pattern without else is rejected
  rejects(
      R"(
    agent A {
      def f(p: (Int, Str)): Str {
        let (1, ?s) := p
        s
      }
    }
  )",
      DiagnosticCode::TypeMismatch);

  // Let refutable pattern with non-diverging else is rejected
  rejects(
      R"(
    agent A {
      def f(p: (Int, Str)): Str {
        let (1, ?s) := p else { let y := 1 }
        s
      }
    }
  )",
      DiagnosticCode::TypeMismatch);
}

TEST(VagentCheckerTest, MultiArmPlansAndPatternScoping) {
  // Multi-arm plan with pattern and guard
  const auto valid = diagnostics(R"(
    goal Compute(n: Int) perform
    agent Worker {
      plan compute for Compute {
        case 0 => { yield }
        case ?n where n > 0 => { yield }
        default => { yield }
      }
    }
  )");
  EXPECT_TRUE(valid.empty()) << describe(valid);

  // Multi-arm plan matching pattern on nullary goal rejected
  rejects(
      R"(
    goal Work() perform
    agent Worker {
      plan work for Work {
        case 0 => { yield }
        default => { yield }
      }
    }
  )",
      DiagnosticCode::InvalidPosition);
}

TEST(VagentCheckerTest, StdlibCompilerModulesCheckClean) {
  const std::vector<std::string> stdlibFiles = {
      "apps/common/xanadu/vagent/stdlib/exprparse.vagent",
      "apps/common/xanadu/vagent/stdlib/program.vagent",
      "apps/common/xanadu/vagent/stdlib/steps.vagent",
  };

  for (const auto &path : stdlibFiles) {
    SCOPED_TRACE(path);
    std::ifstream input(path);
    ASSERT_TRUE(input.is_open()) << "Missing file: " << path;
    const std::string source{std::istreambuf_iterator<char>(input), {}};
    const auto errors = diagnostics(source);
    EXPECT_TRUE(errors.empty()) << describe(errors);
  }
}

} // namespace

TEST(VagentCheckerTest, DeclarationsMayNotShadowBuiltinTypesOrEvents) {
  for (const char *name : {"Cell", "MicroVersion", "CellValue", "ZigzagError"})
    rejects(std::string("record ") + name + " { x: Int }\n",
            DiagnosticCode::DuplicateName);
  rejects("event EffectDone\n", DiagnosticCode::DuplicateName);
  // The deliberate, pinned shadow stays legal.
  EXPECT_TRUE(diagnostics("record Result { x: Int }\n").empty());
}
