/**
 * @file vagent_language_found.cpp
 * @brief The faults that were found in VAgent, each as the smallest program
 *        that showed it, so that none comes back.
 */
#include <cstdint>
#include <vector>

#include "vagent_language.hpp"

namespace xanadu::vagent::fuzz {
namespace {

Value n(const std::int64_t value) { return Value{value}; }

} // namespace

const std::vector<FoundFault> &foundFaults() {
  static const std::vector<Sent> kGo{{.event = "Go"}};
  static const std::vector<Sent> kTwice{{.event = "Go"}, {.event = "Go"}};
  static const std::vector<FoundFault> kFaults{
      // -- Code that the compiler leaves out without a word
      {.name   = "Requires",
       .what   = "a def's requires is not checked",
       .source = R"(event Go
agent A {
  var n: Int := 0
  def store(value: Int) requires value >= 0 { n := value }
  on Go { store(-2) }
})",
       .sends  = kGo,
       .right  = {{"n", n(0)}}},
      {.name   = "Ensures",
       .what   = "a def's ensures is not checked",
       .source = R"(event Go
agent A {
  var n: Int := 0
  def store(value: Int) ensures n >= 0 { n := value }
  on Go { store(-2) }
})",
       .sends  = kGo,
       .right  = {{"n", n(0)}}},
      {.name   = "CapacityRequires",
       .what   = "the requires of a capacity's method is not checked",
       .source = R"(event Go
capacity Scale { def adjust(value: Int): Int requires value >= 100 }
skill Double implements Scale { def adjust(value: Int): Int { value * 2 } }
agent A {
  uses Scale
  install Double()
  var n: Int := 0
  on Go { n := Scale.adjust(3) }
})",
       .sends  = kGo,
       .right  = {{"n", n(0)}}},
      {.name   = "Extends",
       .what   = "a handler of an event does not hear the ones that extend it",
       .source = R"(event Seen
event Go extends Seen
agent A {
  var n: Int := 0
  on Seen { n := 1 }
})",
       .sends  = kGo,
       .right  = {{"n", n(1)}}},
      {.name   = "EmitLocal",
       .what   = "emit of a local sends an event with the local's name",
       .source = R"(event Go
event Out
agent A {
  var n: Int := 0
  on Go {
    let made := Out{}
    emit made
  }
  on Out { n := 1 }
})",
       .sends  = kGo,
       .right  = {{"n", n(1)}}},
      {.name   = "Key",
       .what   = "revise takes the facts with other keys away too",
       .source = R"(event Go
predicate at(key who: Int, x: Int)
agent A {
  var n: Int := 0
  on Go {
    believe at(1, 1)
    revise at(2, 1)
  }
  on -at(?who, ?x) { n := n + 1 }
})",
       .sends  = kGo,
       .right  = {{"n", n(0)}}},
      {.name = "BehaviorFieldFromCall",
       .what = "a behavior's field that starts from a skill's method is unset",
       .source = R"(event Go
event Out
capacity Num { def seven(): Int }
skill Seven implements Num { def seven(): Int { 7 } }
behavior B {
  uses Num
  var amount: Int := Num.seven()
  on Go [amount == 7] { emit Out{} }
}
agent A {
  uses Num
  install Seven()
  behavior B()
  var n: Int := 0
  on Out { n := 1 }
})",
       .sends  = kGo,
       .right  = {{"n", n(1)}}},
      {.name   = "BehaviorFieldGivenCall",
       .what   = "what a skill's method gives a behavior's field goes to the "
                 "agent's record",
       .source = R"(event Go
event Out
capacity Num { def seven(): Int }
skill Seven implements Num { def seven(): Int { 7 } }
behavior B {
  uses Num
  var amount: Int := 0
  on Go { amount := Num.seven() }
  on Go [amount == 7] { emit Out{} }
}
agent A {
  uses Num
  install Seven()
  behavior B()
  var n: Int := 0
  on Out { n := 1 }
})",
       .sends  = kTwice,
       .right  = {{"n", n(1)}}},
      // -- What a run does otherwise than the design says
      {.name   = "SameFactAgain",
       .what   = "believing what is believed already raises its event again",
       .source = R"(event Go
predicate at(x: Int)
agent A {
  var n: Int := 0
  on Go { believe at(1) }
  on +at(?x) { n := n + 1 }
})",
       .sends  = kTwice,
       .right  = {{"n", n(1)}}},
      {.name   = "InstallAgain",
       .what   = "a handler that installs a skill stops the agent when it runs "
                 "for the second time",
       .source = R"(event Go
capacity Num { def seven(): Int }
skill Seven implements Num { def seven(): Int { 7 } }
agent A {
  var n: Int := 0
  on Go {
    install Seven()
    n := n + 1
  }
})",
       .sends  = kTwice,
       .right  = {{"n", n(2)}}},
      {.name   = "MethodFails",
       .what   = "a skill's method that fails stops the agent, not the handler",
       .source = R"(event Go
event Next
capacity Num { def bad(): Int }
skill Bad implements Num { def bad(): Int { 7 / 0 } }
agent A {
  uses Num
  install Bad()
  var n: Int := 0
  var got: Int := 0
  on Go { got := Num.bad() }
  on Next { n := 1 }
})",
       .sends  = {{.event = "Go"}, {.event = "Next"}},
       .right  = {{"n", n(1)}}},
      {.name   = "HandlerFailsLate",
       .what   = "a handler that fails after an emit has sent the event",
       .source = R"(event Go
event Out
agent A {
  var n: Int := 0
  on Go {
    emit Out{}
    fail
  }
  on Out { n := 1 }
})",
       .sends  = kGo,
       .right  = {{"n", n(0)}}},
      {.name   = "PlanFails",
       .what   = "a goal whose only plan fails counts as achieved",
       .source = R"(event Go
goal Work() perform
agent A {
  var n: Int := 0
  on Go { adopt Work() }
  on GoalAchieved { n := 1 }
  plan only for Work { fail }
})",
       .sends  = kGo,
       .right  = {{"n", n(0)}}},
      {.name   = "PlanKeeps",
       .what   = "a plan that fails loses what its earlier statements did",
       .source = R"(event Go
goal Work() perform
agent A {
  var n: Int := 0
  on Go { adopt Work() }
  plan only for Work {
    n := 1
    fail
  }
})",
       .sends  = kGo,
       .right  = {{"n", n(1)}}},
      {.name   = "MixedPlan",
       .what   = "a goal whose plan has a verb after a plain statement never "
                 "ends",
       .source = R"(event Go
event Out
goal Work() perform
agent A {
  var n: Int := 0
  var done: Int := 0
  on Go { adopt Work() }
  on GoalAchieved { done := 1 }
  plan only for Work {
    n := 1
    emit Out{}
  }
})",
       .sends  = kGo,
       .right  = {{"done", n(1)}}},
      {.name   = "CallsItself",
       .what   = "a def that calls itself loses the values it had",
       .source = R"(event Go
agent A {
  var n: Int := 0
  def factorial(of: Int): Int {
    if of <= 1 then 1 else of * factorial(of - 1)
  }
  on Go { n := factorial(5) }
})",
       .sends  = kGo,
       .right  = {{"n", n(120)}}},
      {.name   = "CallsEachOther",
       .what   = "two defs that call each other lose the values they had",
       .source = R"(event Go
agent A {
  var n: Int := 0
  def twice(of: Int): Int { if of == 0 then 1 else once(of - 1) * 10 + of }
  def once(of: Int): Int { if of == 0 then 2 else twice(of - 1) * 10 + of }
  on Go { n := twice(3) }
})",
       .sends  = kGo,
       .right  = {{"n", n(2123)}}},
      {.name = "BaseHandlerFirst",
       .what = "a handler of an extended event runs after those of the event, "
               "though it is declared first",
       .source = R"(event Seen
event Go extends Seen
agent A {
  var n: Int := 0
  on Seen { n := 1 }
  on Go { consume }
})",
       .sends  = kGo,
       .right  = {{"n", n(1)}}},
      {.name   = "GuardedWait",
       .what   = "a wait for a fact that is there already forgets its guard",
       .source = R"(event Go
predicate at(x: Int)
goal Work() perform
agent A {
  var n: Int := 0
  var gate: Int := 0
  on Go {
    believe at(1)
    adopt Work()
  }
  plan only for Work {
    await at(1) [gate > 5] within 5s
    n := 1
  }
})",
       .sends  = kGo,
       .right  = {{"n", n(0)}}},
      {.name = "FieldNamedStopped",
       .what = "a field named like a mark of the runtime's own stops the agent",
       .source = R"(event Go
agent A {
  var stopped: Int := 5
  var destroying: Int := 5
  var n: Int := 0
  on Go { n := stopped + destroying }
})",
       .sends  = kTwice,
       .right  = {{"n", n(10)}}},
      {.name   = "FieldNamedLikeTheEvents",
       .what   = "an event's field hides the agent's field of the same name",
       .source = R"(event Go { n: Int }
agent A {
  var n: Int := 1
  var kept: Int := 0
  on Go as it {
    kept := n
    n := it.n
  }
})",
       .sends  = {{.event = "Go", .fields = {{"n", 7}}}},
       .right  = {{"kept", n(1)}, {"n", n(7)}}},
      {.name   = "LoopCallsADef",
       .what   = "a loop over a list fails when its body calls a def",
       .source = R"(event Go
agent A {
  var n: Int := 0
  def same(value: Int): Int { value }
  on Go { for x in [1, 2, 3] do n := n * 10 + same(x) }
})",
       .sends  = kGo,
       .right  = {{"n", n(123)}}},
      {.name = "LoopCallsALoop",
       .what = "a loop over a list loses its place to one in the def it calls",
       .source = R"(event Go
agent A {
  var n: Int := 0
  def each(value: Int): Int {
    for x in [1, 2] do n := n * 10 + x
    value
  }
  on Go { for x in [1, 2] do each(x) }
})",
       .sends  = kGo,
       .right  = {{"n", n(1212)}}},
      {.name   = "PairsApart",
       .what   = "a def's next pair is written over its last one",
       .source = R"(event Go
agent A {
  var n: Int := 0
  def pair(value: Int): (Int, Int) { (value, value + 1) }
  on Go {
    let a := pair(1)
    let b := pair(3)
    let (p, q) := a
    let (r, s) := b
    n := p * 1000 + q * 100 + r * 10 + s
  }
})",
       .sends  = kGo,
       .right  = {{"n", n(1234)}}},
      {.name   = "DefThatEmits",
       .what   = "a program with a def that acts on the host does not start",
       .source = R"(event Go
event Out { at: Int }
agent A {
  var n: Int := 0
  var heard: Int := 0
  def tell_it(value: Int): Int {
    emit Out{at: value}
    value * 2
  }
  on Go {
    let a := tell_it(3)
    n := tell_it(a)
  }
  on Out as it { heard := heard * 10 + it.at }
})",
       .sends  = kGo,
       .right  = {{"n", n(12)}, {"heard", n(36)}}},
      {.name = "BranchChangesItsCondition",
       .what =
           "a branch stops halfway when it changes what its condition reads",
       .source = R"(event Go
event Out { at: Int }
agent A {
  var n: Int := 1
  var heard: Int := 0
  on Go {
    if n < 3 then {
      emit Out{at: n}
      n := 5
      emit Out{at: n}
    }
  }
  on Out as it { heard := heard * 10 + it.at }
})",
       .sends  = kGo,
       .right  = {{"n", n(5)}, {"heard", n(15)}}},
      {.name   = "MethodThatEmits",
       .what   = "a capacity's method that acts on the host does nothing",
       .source = R"(event Go
event Out { at: Int }
capacity Scale { def adjust(value: Int): Int }
skill Double implements Scale {
  var calls: Int := 0
  def adjust(value: Int): Int {
    calls := calls + 1
    emit Out{at: value + calls}
    value * 2
  }
}
agent A {
  uses Scale
  install Double()
  var n: Int := 0
  var heard: Int := 0
  on Go {
    let first := adjust(3)
    let next := Scale.adjust(4)
    n := first + next
  }
  on Out as it { heard := heard * 10 + it.at }
})",
       .sends  = kGo,
       .right  = {{"n", n(14)}, {"heard", n(46)}}},
      {.name   = "SentAsItWas",
       .what   = "an event says what a field became after it was sent",
       .source = R"(event Go
event Out { at: Int }
agent A {
  var n: Int := 1
  var heard: Int := 0
  on Go {
    emit Out{at: n}
    n := 2
  }
  on Out as it { heard := it.at }
})",
       .sends  = kGo,
       .right  = {{"n", n(2)}, {"heard", n(1)}}},
      {.name   = "PlansKeepTheirOwn",
       .what   = "two plans of one goal share the names they declare",
       .source = R"(event Go
event Out { at: Int }
goal Count(from: Int) perform
agent A {
  var sum: Int := 0
  on Go {
    adopt Count(1)
    adopt Count(10)
  }
  plan count for Count(from) {
    let next := from + 1
    emit Out{at: next}
    sum := sum + next
  }
})",
       .sends  = kGo,
       .right  = {{"sum", n(13)}}},
      {.name   = "UnusedLetOfAnEmptyPlace",
       .what   = "a let that nothing reads goes, with the read that fails",
       .source = R"(event Go
agent A {
  var held: Int := none
  var done: Int := 0
  on Go {
    let read := held
    done := 1
  }
})",
       .sends  = kGo,
       .right  = {{"held", {}}, {"done", n(0)}}},
  };
  return kFaults;
}

} // namespace xanadu::vagent::fuzz
