# Round 2 critique: Vortex `std:goal` runtime & goal/backtracking lowering (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root.
Tally: 0 BLOCKING, 2 MAJOR, 5 MINOR.

Lane scope: whether the §6b/WS4 goal conversions compile through `std:goal` and the
Vortex executor; the `import std:goal (…)` capability-gate semantics; which
combinators can replace Boolean-wrapper idioms; phantom checker-admitted names; and
the accuracy of deferring WS4b belief conversions to Phase 5.

## Status of previous BLOCKING/MAJOR findings (Rounds 2+ only)

- R1.B1 (`byte_at` unwrap idiom cannot compile — checker `Opt<Int>` vs emitter `Int`):
  RESOLVED — Track B removed from committed scope; recorded as deferred/U-1 (§4, §8).
- R1.M1 (`if`-wrapper rationale misstated the `if` lowering): RESOLVED — §4/§6a now
  state the `Choice` else-arm yields `false` on scan failure correctly.
- R1.M2 (`Map` table conversion unpriced, wrong default for literal dispatch):
  RESOLVED — §5 routes literal→literal dispatch to `match`, `Map` only for
  mutable/name→value cases.
- R1 belief-substrate finding (substrate "does not exist" was wrong): PARTLY —
  §2/§6b now credit `meta.cpp`, but the goal-form spec still omits which BDI forms
  actually lower; see MAJOR-1/MAJOR-2 below.

## BLOCKING

(none)

## MAJOR

### 1. (§2 "Goal decls", lines 100–105) Goal-declaration facts misstate placement and omit the lower-unreachable BDI forms

**Problem:** The "verified language facts" bullet gets the decl-placement matrix
wrong in both directions and never records which goal-adjacent forms the compiler
cannot lower — precisely the facts a WS4b/Phase-5 implementer needs, since §6b's
whole premise is converting `def`s into these forms.

**Evidence:**

- `goal` and `plan` are **not** split the way the bullet implies. The parser admits
  both in every context except Skill/Capacity — top-level *and* agent/behavior
  members (`parser.cpp:853–856`: `word("goal") || word("plan")` rejected only for
  `Context::Skill`/`Context::Capacity`). A behavior `goal` member even shares the
  goal's symbol (`decls.cpp:2113–2128`). The bullet's "`goal` … is a top-level BDI
  objective; `plan` … is an agent/behavior *member*" is wrong for both.
- `predicate`/`question`/`event`/`record` are **top-level only**:
  `parser.cpp:896` `if (context != Context::Top) fail("unexpected member
  declaration")` fires before the predicate branch (`parser.cpp:910–921`). §6b's
  mind.vagent conversion therefore *must* relocate belief predicates out of
  `agent AgentMind` to module scope — the plan never states this structural
  requirement.
- `on` handlers are **member-only**: `parser.cpp:839` requires
  `context != Context::Top` — they cannot be declared top-level.
- `succeed when`/`drop when` clauses **cannot carry `believes`**. Only
  `GoalClause::Kind::Holds` gets the belief peel (`decls.cpp:1700–1770` marshals
  `Believes` conjuncts into `holdsBelief` pattern containers); other clause kinds
  go straight to `emitHead` (`decls.cpp:1851–1864`), where `ExprKind::Believes`
  hits the compiler's default refuse → `errors.push_back` → whole-program lowering
  fails. The design doc's own headline example — `goal Reach … achieve { succeed
  when believes position(location) }` (`design/vagent-agent-language.md`) — does
  not lower today.
- `for believes`, `findall`, and scalar-position `believes` are the same phantom
  class as `bal`/`tab_end`: the checker admits all three
  (`checker.cpp:2956–2964` ForBelieves, `2968–2974` Believes, `2975–2984` FindAll)
  but the compiler has no lowering — `ForBelieves` refuses outright
  (`compiler.cpp:2218–2221`), `FindAll`/`Believes` hit the default refuse
  (`compiler.cpp:~2224`) and degrade to audited stubs via `emitDeclHead`
  (`decls.cpp:235–248`). Only `holds`-clause `believes` lowers.
- `pos` arity asymmetry: the checker admits `pos` as 0-arity only
  (`checker.cpp:1123` `builtin({}, Int)`); the compiler accepts 0-or-1
  (`compiler.cpp:1645–1653` preflight, `4264–4278` emit). `pos(x)` is
  checker-refused though compiler-ready — harmless direction, but the "verified"
  bullet should note it.

**Fix:** Rewrite the bullet as a placement/lowering matrix: top-level-only =
`predicate`/`question`/`event`/`record`/`capacity`/`agent`/`behavior`/`skill`;
member-only = `on`/`def`/`answer`/`believe`-member/`uses`/`install`/`var`; both =
`goal`/`plan` (not inside skill/capacity). Then add the lower-unreachable list:
`bal`, `tab_end`, `for believes`, `findall`, scalar `believes` (works only peeled
inside `holds` clauses), and `succeed when`/`drop when believes` (loud lowering
refusal, not a stub).

### 2. (§6b lines 317–327; §8 deferred row line 381) WS4b done-condition misprices the BDI conversion — named forms can't express the defs they target, and one trap stubs silently

**Problem:** The deferral direction is right (substrate exists; gap is integration),
but the done-condition as written would send a Phase-5 implementer into unspecified
failures: it misclassifies pure classifiers as goal candidates, treats `holds
believes` as a callable query, ignores that value-returning belief queries have no
goal form, and misses that `believe`-family actions cannot live in member `def`
bodies at all — they stub *silently*.

**Evidence:**

- The candidate list mixes §6a material with real BDI candidates.
  `match_belief` (`mind.vagent:213–217`), `match_pattern_triple` (`219–225`) and
  `can_trigger_plan` (`273–276`, literally `event_tag == plan_event`) are string/`==`
  classifiers — they stay `def … : Bool` per the plan's own §6a logic. Only
  `assert_fact`/`retract_fact`/`holds_fact`/`query_pattern`/
  `query_belief_object`/`evaluate_maintain_condition`/`should_trigger_restoration`
  touch the belief bank.
- `holds believes` is a **maintain-goal clause**, not a query: `decls.cpp:1700–1770`
  marshals `Believes` conjuncts into `holdsBelief` pattern containers and the
  executor's monitor rung unifies/backtracks them against the bank
  (`executor.cpp:3141–3239`). Converting `evaluate_maintain_condition`
  (`mind.vagent:282–284`) means restructuring into a real `goal … maintain` decl +
  adoption machinery — a redesign, not a def-body swap.
- Value-returning queries have no goal form: `query_belief_object` returns `Str`
  ("first match's obj or `''`", `mind.vagent:239–249`); `believes` is existential
  and returns `unit` (`checker.cpp:2968–2974`); the collector `findall` is phantom
  (see MAJOR-1). No specified form produces "first match or default".
- `believe`/`revise`/`forget` lower **only** as host-verb spine steps in clause
  bodies: `isHostVerb` (`decls.cpp:283–310`), `hostVerbOf` recognizes only
  top-level statements or `x := <verb>`/`let x := <verb>` hoists
  (`decls.cpp:415–433`), and `emitSpine` (`decls.cpp:1217–1302`) is invoked for
  clause bodies (`1466–1467`) and lifecycle members (`2056–2057`) — **never** for
  `DeclKind::Method` (`decls.cpp:1870–1901` routes straight to `emitDeclHead`). A
  member `def` containing `believe p(x)` passes the checker (`actionAllowed` blocks
  only pure/readonly contexts, `checker.cpp:1409–1414`), fails `compileFragment`,
  and `emitDeclHead` emits a vacuous stub — and because `bodyHasHostVerb` returns
  true the stub is **not** recorded in `image.stubbed` (`decls.cpp:243`) → silent
  degradation. `assert_fact`/`retract_fact` cannot "become `believe` actions" in
  place; they must become plan/handler/lifecycle members — a call-graph redesign.
- Member-def fragments lack agent-cell binding for meta verbs: `$owner` is minted
  only inside skill/behavior member walks (`memberPrefix_`,
  `decls.cpp:205–213`, set at `2013`/`2101`); the Agent case sets only
  `context.methods` (`decls.cpp:1594–1610`). `MetaRuntime::believe` requires
  `binds_.agentCell` and fails "believe: no agent cell bound" without it
  (`meta.cpp:1078–1081`). Even if a def could host the verb, its `RunCall`
  fragment carries no agent cell.
- The stated gap "5.2 dispatch + agent-cell binding (not substrate)" is accurate
  about substrate but incomplete as a done-condition — it omits predicate
  relocation, the succeed/drop-when-`believes` refusal, the value-query gap, the
  silent-stub trap, and the classifier misclassification above.

**Fix:** Rewrite §6b and the §8 row to enumerate: (a) the real candidate set
(bank-backed defs only — `assert_fact`, `retract_fact`, `holds_fact`,
`query_pattern`, `query_belief_object`, `evaluate_maintain_condition`,
`should_trigger_restoration`); (b) required restructuring — predicates to module
top level, verbs into plan/handler/lifecycle bodies (never member `def`s),
`holds believes` only inside `goal … maintain` clauses; (c) the phantom forms to
avoid (`findall`, `for believes`, scalar `believes`, `succeed/drop when
believes`); (d) agent-cell binding for any fragment-executed belief op; (e) 5.2
dispatch for cross-module reach.

## MINOR

### 1. (§2 lines 95–97) The converse of the capability-gate fact is unstated — the real `std:goal` module's other ~13 exports are unreachable from `.vagent`

**Problem:** The bullet correctly says `subject`/`pos`/`scan` are real `std:goal`
exports and "the rest are compiler builtins behind the `import std:goal (…)`
capability gate", but never closes the loop: `buildGoalModule` exports
`to from seq repeat write writeSeq limit limit_gate limit_killflag limit_killop
limit_result cmp alt halt fail sentinel succeed scan subject pos every bang if
while until` (`vortex_stdlib.cpp:5131–5725`), and **none** of the non-scan ones are
callable from `.vagent` source. The checker goal gate admits only the 11 scan names
(`checker.cpp:1114–1124`), so `to`/`seq`/`repeat`/`succeed` type-check as
UnknownName before lowering is even reached; and `moduleCall`'s table covers only
`std:map`/`std:zigzag`/`std:hypertime` (`compiler.cpp:331–388`), so a qualified
`std:goal.to(1,10)` that did reach emission would refuse "unknown std:goal
export" (`compiler.cpp:3473–3477`). Bare `to`/`seq`/`repeat`/`succeed`/`every`/
`if`/`while`/`until` are neither builtins, member defs, nor `bareStdlibCall` names
(`compiler.cpp:423–461`) → `emitRun`/UnknownName.
`goalBoundedFirst`/`goalResults` are C++-side collectors
(`vortex_stdlib.cpp:5770–5800`), not module functions. `if`/`while`/`for` exist as
`.vagent` keyword constructs (`parser.cpp:1576–1607` → `compiler.cpp:3249–3309`
Choice/ChoiceDepth loops) — syntax, not callable exports; `until`/`repeat` have no
`.vagent` spelling at all.

**Fix:** Extend the bullet: "the remaining `std:goal` exports are Vortex-module
routines with no `.vagent` spelling — the reachable goal surface is the `?`-scan
builtins plus `|`/`&`/`not` and the `if`/`while`/`for` keyword forms; do not cite
`to`/`seq`/`repeat`/`every`/`alt`/`cmp`/`succeed`/`halt`/`sentinel`/`if`/`while`/
`until` as available idioms."

### 2. (`bal`/`tab_end` follow-ons) `pos`/`subject` are scan-frame builtins; `pos` arity is asymmetric

**Problem:** Worth one line in the same bullet: `pos`/`subject` lower to
`ScanPos`/`ScanSubject` (`compiler.cpp:4264–4286`), which read the active scan
cursor — meaningful only inside a `?`/`scan … with` RHS. And the checker admits
`pos` 0-arity only (`checker.cpp:1123`) while the compiler accepts 0-or-1
(`compiler.cpp:1645–1653`, `4264–4278`) — `pos(x)` is checker-refused though
compiler-ready.

**Fix:** Note "`pos`/`subject` are scan-frame builtins (0-arity in the checker;
the compiler also accepts `pos(x)`), meaningless outside a scan."

### 3. (§2 line 52) "A `Bool` value is produced only by …" — the disjunct list is wrong

**Problem:** "or a `predicate`/`goal` succeed-fail" is not a Bool-producing
expression: `predicate` decls have no bodies (`parser.cpp:910–921` parses
name+params only), and goal `succeed when`/`drop when` are intention lifecycle
conditions evaluated by the executor's clause machinery, not values a `def` can
return. The list also omits real Bool producers: `and`/`or` (eager Bool ops),
`bool_not`, `== true`/`== false` compositions, `is_ancestor_of`-style `#`-op
results, and `match`-arm values.

**Fix:** Replace the disjunct with "an `and`/`or`/`bool_not`/`== true` composition
or a host `#`-op `Bool` result".

### 4. (§6b/WS4b) Host-verb nesting limitation is unrecorded

**Problem:** `hostVerbOf` (`decls.cpp:415–433`) recognizes verbs only as
top-level clause-body statements or `x := <verb>`/`let x := <verb>` hoists; a
`believe` nested inside `if`/`while`/a nested block is not a host verb → scalar
segment → `compileFragment` refuse → audited stub (`image.stubbed` *is* recorded
here since `bodyHasHostVerb` is false — `decls.cpp:243`). WS4b conversions wanting
conditional belief updates need this stated, since the natural spelling
(`if c then believe p(x)`) silently degrades to a stub.

**Fix:** Add to the WS4b done-condition: "belief verbs are spine-top-level only;
nested/conditional belief updates need a plan-arm or handler-body restructure."

### 5. (§7 lines 357–359) Import-trim precision — exact used-name sets, and the parenthetical is garbled

**Problem:** Actual call usage is narrower than the import lists. lexer.vagent
calls `tab`(4)/`many`(3)/`upto`(1)/`any`(6) — `move`/`match`/`pos` are
imported-unused (`match` appears only as a string literal in `is_keyword`,
lexer.vagent:58). parser.vagent calls `tab`/`many`/`any` — `move`/`match`/`upto`/
`pos` unused (`pos` occurrences are the `pos: Int` parameter of
`skip_whitespace`, parser.vagent:45–49, which also shadows the builtin name in
that scope). Trim targets: lexer → `std:goal (tab, many, upto, any)`; parser →
`std:goal (tab, many, any)`. The parenthetical "(`move`/`match`/`pos` are
used-but-not-exports…)" is garbled: `pos` **is** a real `std:goal` export
(`vortex_stdlib.cpp:5687`); `move`/`match` are compiler-only builtins, not module
exports; and none of the three is *called* in these files.

**Fix:** Replace with the exact per-file used sets above and "imported-but-uncalled"
phrasing.

## Verified — no defect (for the record)

- `import std:goal (…)` **is** a capability gate, not a module call — the plan's
  §2 line 96–97 states this correctly. The checker admits the 11 names only when
  the import selects them (`checker.cpp:1103–1124`); the compiler lowers them to
  `Scan*` opcodes inline (`compiler.cpp:306–318`, `4230–4286`), driven by the
  `?`/`scan … with` → `Binary "?"` lowering (`compiler.cpp:3025–3052`). No
  `.vagent` `import` ever loads the real `std:goal` Vortex module
  (`checker.cpp:3681–3696` treats all supported imports as acknowledged gates).
- `predicate`/`goal`/`plan`/`believe`/`holds`/`on ±fact`/`achieve`/`await`/
  `tell`/`untell`/`for believes`/`findall`/`believes` are parser/checker/decls/
  meta/executor machinery — **not** `std:goal` exports. §6b names the right layer.
- No `std:goal` combinator improves the Boolean-wrapper collapse:
  `alt`/`seq`/`repeat`/`limit`/`cmp`/`succeed`/`halt`/`sentinel`/`every`/`to`/
  `from`/`if`/`while`/`until` are all unreachable from `.vagent` (MINOR-1). The
  reachable goal surface — `?`-scan builtins, `|`/`&`/`not` goal ops, `if`/`while`/
  `for` keyword constructs, the `fail` action — already expresses
  `if <scan> then true else false` as the idiomatic Bool bridge: the `if`→`Choice`
  else-arm returns `false` on scan failure (`compiler.cpp:3249–3271` over
  `3025–3052`). Track A is optimal within the reachable surface.
- Member-def dispatch: sibling calls work via the per-agent methods table +
  `emitMemberCall`/`RunCall`/`RunResume` (`decls.cpp:1594–1610`,
  `compiler.cpp:3458–3460`, `4016–4047`); cross-module calls refuse — no
  `moduleCall`/`bareStdlibCall` entries exist for `.vagent` modules and the checker
  states "No module references a sibling's symbols statically"
  (`checker.cpp:3681–3685`). The plan's "no cross-module def dispatch" claim holds.
- WS4b deferral direction is correct: the belief/intention substrate exists —
  `MetaRuntime::believe`/`believes`/`forget`/`revise` over `+d.belief`/`+d.clause`
  (`meta.cpp:967–1149`), `stageBeliefTriggers` (`meta.cpp:1151+`), intentions as
  `d.vars` records (`meta.cpp:1364+`), `holds`/`holdsBelief` monitor lowering
  (`decls.cpp:1700–1770`) and evaluation (`executor.cpp:3141–3239`), `on ±fact`
  belief-handler tables (`decls.cpp:2288+`), and peer/deadline fields on `achieve`.
  The gap is integration — but see MAJOR-2 for what the done-condition omits.

VERDICT: NOT CONVERGED
