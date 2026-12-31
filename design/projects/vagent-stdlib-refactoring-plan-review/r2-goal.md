# Round 2 critique: Goal-Directed Programming Language Expert (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root (`.worktrees/metacircular-compiler`).
Tally: 0 BLOCKING, 4 MAJOR, 6 MINOR.

Scope note: this critic is **added in Round 2** — there is no Round-1 goal-directed review to
re-verify, so the status section is N/A by construction. The analysis below re-reads §6
(Workstream 4) and the goal/Boolean boundary across §2, §4, §5 and the deferred table against
`checker.cpp`, `compiler.cpp`, `decls.cpp`, `executor.cpp`, `meta.cpp`, `parser.cpp`,
`vortex_stdlib.cpp`, and the three design docs that own the semantics
(`vagent-agent-language.md` §6, `vagent-language-harmonization.md` §4/§7,
`vicon-goal-directed-language.md` §2). The `?`-scan retention is taken as settled per
`brief-common.md` and is not re-litigated.

## Status of previous BLOCKING/MAJOR findings

N/A — added critic in Round 2; no prior goal-directed findings exist to disposition.

## BLOCKING

None.

## MAJOR

### 1. (§6b lines 317–327) The belief-layer target conflates decl-forms, actions, handlers and clauses — and omits the mutation and query defs that actually need them

**Problem:** §6b names eight *query/condition* defs (`holds_fact`, `query_pattern`,
`query_belief_object`, `match_belief`, `match_pattern_triple`, `can_trigger_plan`,
`evaluate_maintain_condition`, `should_trigger_restoration` — `mind.vagent:201–288`) and then
prescribes a target list — "`predicate` decls + `believe`/`revise`/`forget` *actions* + `on ±fact`
*handlers* + `holds believes` goal *clauses*" — without mapping form→def, and without naming the
forms the query defs actually need. Three concrete gaps:

- **The mutation defs are missing from the candidate list.** `assert_fact`
  (`mind.vagent:80–155`), `retract_fact` (`mind.vagent:156–199`), `stage_percept`
  (`mind.vagent:255–262`) and `clear_percept` (`mind.vagent:264–271`) are the defs whose natural
  target *is* `believe`/`revise`/`forget`/`tell` actions — yet §6b lists only the read-side defs,
  so the action half of its own target list has no assigned candidates.
- **The query expressions are missing from the target list.** The canonical replacements for
  `holds_fact`/`query_pattern`/`query_belief_object`/`match_*` are the Tier-4 relational forms —
  `believes pred(subj, ?obj)` producing one result per matching fact
  (`vagent-agent-language.md:776`), `for believes … do body` (`:779`), `findall(?x, pred(…))`
  (`:780`), and `await pred(…)` belief-suspension (`:1030–1031`). None of these appears in §6b's
  target list; `holds` is *not* a substitute — it is a `maintain`-goal clause kind only
  (`checker.cpp:3513–3516`), and `on ±fact` handlers react to belief *changes*, they do not answer
  queries.
- **The lowering-position constraints are unstated.** `believes`, `findall` and `for believes`
  have **no scalar-lowering case at all** — `ExprKind::Believes`/`FindAll`/`ForBelieves` are absent
  from `compiler.cpp`'s emit switch and `ForBelieves` is explicitly refused
  (`compiler.cpp:2218–2221`, "loop constructs are not supported by the scalar lowering
  iteration"). `believes` survives today only where `decls.cpp` intercepts it *before* scalar
  lowering: the `holds believes … [& scalar]` goal-clause pattern marshal
  (`decls.cpp:1702–1750`) and the `await pred(…)` belief marker (`decls.cpp:1672–1678`,
  `executor.cpp:1603–1632`). A `where` guard carrying `believes` is refused outright
  (`vagent_executor_test.cpp:2110–2112`). So converting `query_pattern` into "use `believes`" is
  not a def-body rewrite — it is a restructuring into goal/plan declarations gated on compiler
  work the plan does not enumerate.

The plan's own §2 bullet (lines 100–105) already collapses several of these distinctions
(`goal` is called "a top-level BDI objective" though `goal`/`plan` are also agent/behavior members,
`parser.cpp:853–856`; `holds` is not marked maintain-only). For a workstream whose entire deliverable
is "record the done-condition with the correct justification," the justification "gap is
dispatch/binding, not substrate" (`§6b` line 327) is incomplete: the gap is *also* a
lowering-position gap for the query expressions and a body-kind gap for the actions (see MAJOR-2).

**Evidence:** `mind.vagent:80–288` (all fourteen defs); `checker.cpp:3504–3529` (clause-kind
restrictions), `2956–2983`/`3009–3040`/`3077–3101`/`3139–3144` (`believes`/`findall`/`for
believes`/`await`/`yield` typing); `compiler.cpp:2218–2221` (`ForBelieves` refused), no
`Believes`/`FindAll` emit case; `decls.cpp:1702–1750` (`holds believes` marshal), `1672–1678`
(`await`-belief marker); `vagent_executor_test.cpp:2099–2112` (`where believes` refuses);
`vagent-agent-language.md:776–780,1030–1031` (the query forms); plan lines 317–327.

**Fix:** Replace the single target sentence with a per-def→per-form table, e.g.:
`assert_fact`/`retract_fact`/`stage_percept`/`clear_percept` → `believe`/`revise`/`forget`/
`tell` *actions* (spine bodies only — see MAJOR-2); `holds_fact`/`query_pattern`/
`query_belief_object`/`match_*` → `holds believes … from self [& scalar]` in `maintain` goals,
`await pred(…)`/`believes`/`findall`/`for believes` once those expressions lower; `evaluate_
maintain_condition`/`should_trigger_restoration`/`can_trigger_plan` → restructure into real
`goal … maintain { holds believes … }` + `plan … for Goal` + `on +fact` handlers; `predicate`
decls are *top-level signatures* the bank is minted from (`decls.cpp:1664–1678`), not queries.
State the residual explicitly: general `believes`/`findall`/`for believes` lowering is compiler
work beyond 5.2 dispatch.

### 2. (§6b line 324) `believe`/`revise`/`forget` actions cannot live in the member `def`s being converted — and a `believe` inside one fails *silently*

**Problem:** §6b prescribes `believe`/`revise`/`forget` *actions* as the target for the belief
layer, but every def it names is an agent **member `def`** (`DeclKind::Method`), and member defs
cannot host host-verbs today:

- Host verbs (`believe`, `forget`, `revise`, `adopt`, `await`, `achieve`, `tell`, `untell`,
  `emit`, … — `isHostVerb`, `decls.cpp:283–308`) lower **only** through `emitSpine`, which is
  invoked exclusively for clause bodies — handlers/plans (`decls.cpp:1466–1467`) and skill
  lifecycle members (`decls.cpp:2056–2057`). The `DeclKind::Method` case
  (`decls.cpp:1869–1904`) calls `emitDeclHead` and *never* `emitSpine`.
- A member `def` containing `believe fact(…)` passes the checker — `actionAllowed` refuses actions
  only in pure conditions/read-only answers, and `Body::Method` is neither
  (`checker.cpp:1409–1414`, `3623–3666`) — then fails scalar emission (`ExprKind::Believe` has no
  `compiler.cpp` case). `emitDeclHead` (`decls.cpp:234–249`) catches the failure and emits a `()`
  or `true` stub; because `bodyHasHostVerb(body)` is *true*, the `!bodyHasHostVerb` guard
  **skips `image.stubbed.push_back`** — the def silently becomes a no-op and is masked from the
  degraded audit that exists precisely to record unloweable bodies.

So the conversion §6b gestures at — turning `assert_fact`'s slot-allocation body into belief
mutations — cannot be written as "put `believe` inside the def." It requires restructuring the
logic into `on`/`plan` bodies (which do get spines) or a member-def spine residual the plan never
names. An implementer reading "`believe`/`revise`/`forget` actions" as in-def actions would
produce code that checks clean and silently does nothing — the worst failure mode this refactor
can teach.

**Evidence:** `decls.cpp:283–308` (`isHostVerb`), `415–441` (`hostVerbOf`/`bodyHasHostVerb`),
`234–249` (`emitDeclHead` stub + audit skip), `1466–1467`/`2056–2057` (the only `emitSpine`
sites), `1869–1904` (Method has none); `compiler.cpp` emit switch has no `Believe`/`Forget`/
`Revise`/`Adopt`/`Await*`/`Achieve`/`Tell`/`Untell` case; `checker.cpp:1409–1414`,
`3623–3666`; `mind.vagent:80–199,255–271` (the mutation defs are member defs).

**Fix:** Add a "position constraints" paragraph to §6b: belief actions are spine-body-only;
member `def`s are scalar fragments. Either (a) scope WS4b to restructuring belief mutation into
`on ±fact`/`plan` bodies and record "member-def host-verb spine" as a named residual (it also
fixes the silent-stub audit gap — file it), or (b) state that `assert_fact`-style defs remain
plain mutators until that residual lands. At minimum, add a P0-style probe asserting a
`believe`-in-member-def lowers *and records* `image.stubbed`, so the silent path is pinned.

### 3. (§6b lines 317–327 vs harmonization §7.2) The prescribed clause-bank target ignores the harmonization doc's own simpler, today-viable alternative for the same module

**Problem:** `vagent-language-harmonization.md` §7 is literally a "Stdlib Harmonization Case
Study: `mind.vagent`" and prescribes a **different** target than §6b: replace the `b*` slots with
`var beliefs: [Belief] := []` + `def add_belief(…): Bool` + `def find_belief(…): Opt<Belief>`
(using `for b in beliefs`, `match … with { Some(?b) => …, none => … }`, `beliefs ++ […]`) plus an
`on QueryBelief { … } as q` event handler answering with `emit BeliefFound/BeliefNotFound`
(`vagent-language-harmonization.md:498–543`). That architecture uses only features that lower
**today** — `for`-over-`List` (`compiler.cpp:3300–3344`), `++` on `List` (`checker.cpp:2445–2450`),
`Opt`/`Some`/`none`/`match` (P32, landed), `return` (`parser.cpp:1684–1688`), and `on`-handler +
`emit` spine bodies — with **no** 5.2 dispatch and **no** clause bank.

§6b commits to the heavier `predicate`/`believe`/`holds believes`/`on ±fact` clause-bank target —
which needs 5.2 dispatch *and* the unbuilt `believes`/`findall` lowering (MAJOR-1) — without citing
§7.2 or stating why the clause bank supersedes the list+`Opt`+event-reply design for an actor whose
queries are request/reply. The two targets are not equivalent: the clause bank gives provenance
(`+d.source`), `tell`/`untell` source sets, `holds believes … from self` scoping and `+fact`/`-fact`
triggers (`vagent-agent-language.md:760–790`); the §7.2 list gives mutable actor-local state with
no provenance. Which one `mind.vagent` should spec is a real architectural decision the plan makes
silently.

**Evidence:** `vagent-language-harmonization.md:459–543` (the case study, including the "After"
code at 502–543); `compiler.cpp:3300–3344` (`for` over List), `checker.cpp:2445–2450` (`++` List),
`parser.cpp:1684–1688` (`return`); plan lines 317–327 (no §7.2 citation, no alternative).

**Fix:** Cite `vagent-language-harmonization.md §7.2` in §6b and add a decision rule: clause bank
when the module needs belief *provenance/sources/scoped queries/`±fact` triggers* (the full
`agent-language.md §6.1` model); `[Belief]` list + `Opt` defs + `on`-handler replies when queries
are actor-local request/reply with no provenance. Record the fork as an open decision (`U-5`) if
undecided — do not let Phase-5 inherit an unexamined choice. Note the §7.2 path is the cheaper
interim: it needs no 5.2 dispatch.

### 4. (§6a lines 306–315; §6 preamble 299–302) The `def:Bool` vs goal-native `def` boundary is never drawn — the actual "succeeded/failed goal" form for classifiers is unexamined

**Problem:** §6's stated goal is "where a function's whole body is `if <check> then true else
false`, and `<check>` is really a *query*, express it as a succeeded/failed goal rather than
Boolean logic" (lines 301–302). §6a then keeps **every** classifier as `def … : Bool` +
`if … then true else false`, justifying only that (a) they are "not BDI goals" and (b) the
if-wrapper "is the *only* way these `def`s produce a `Bool`." That frames the choice as
`def:Bool` vs `predicate`/`goal`/`plan` — a false binary that omits the third, correct option:

- **A goal-native `def`** — a `def` whose body *is* the goal expression, succeeding/failing
  rather than returning `Bool`. For `is_digit`/`in_class` the check is already a goal
  (`c ? any(set)` produces a position or fails). Both forms compile today:
  `def is_digit(c: Str): Int { c ? any("0123456789") }` (returns the scan position as a witness),
  or a unit-bodied `def is_digit(c: Str) { c ? any("0123456789"); () }` — block children sequence
  along the continuation with no per-statement catch (`compiler.cpp:3193–3201`), so a failing scan
  fails the def before `()` produces. In goal position (`if`, `&`, `|`, `not`, conditions) these
  behave exactly as "succeeded/failed goal"; the `if`-`Choice` materialization is skipped entirely.
- The decision **criterion** is never stated: `Bool` is the right contract iff the result is
  *consumed as a value* — stored, `== true`/`== false`-compared, composed with `and`/`or`/
  `bool_not`, matched, returned across a `Bool` signature, or mirroring a C++ `bool` oracle (these
  defs transliterate C++ pass functions). Goal-native is right iff the def is used only in goal
  position. `def:Bool` is also the *compatible* contract — it works in both positions via the
  truthiness gate (`compiler.cpp:641–646`) — which is a real argument for the C++-parity classifiers
  the plan never makes.

Keeping `def:Bool` is probably the *right outcome* for most of these classifiers (C++ `bool`
oracle parity + dual-position compatibility for unknown future callers), but the plan reaches it
without acknowledging the alternative or stating the rule — so a future author cannot tell when a
new classifier should be goal-native. For a workstream titled "goal-based programming over Boolean
`if`s," the missing decision rule is the workstream's core deliverable. (r2-vortex MINOR-5(a)
flagged the "only way to produce a `Bool`" overstatement — `match` arms and `and`/`or`/`bool_not`
also yield `Bool`; this finding goes further to the goal-native `def` itself.)

**Evidence:** plan lines 299–315; `compiler.cpp:3193–3201` (block failure propagates), `641–646`
(`boolGate`), `982–983` (`not`→`Unit`), `3025–3052` (`?`-scan lowers); `checker.cpp:3627,3664–3665`
(omitted `: T` ⇒ `()`, body must match); `parser.cpp:1453` (`()` ⇒ `ExprKind::Unit`);
`vicon-goal-directed-language.md:14–16,180–183` ("no boolean type… no `false` cell");
`vagent-language-harmonization.md:348–351` (the four tiers).

**Fix:** Add a short "Bool vs goal-native" decision rule to §6a: keep `def … : Bool` where the
result is value-consumed or mirrors a C++ `bool` signature; use a goal-native `def` (body = the
goal expr, `: Int` witness or `; ()` unit tail) where the def is condition-only — noting the
constraint that a goal-native def **fails** rather than returning `false`, so it cannot be
`let`-bound, `== true`-tested, or composed with `and`/`or`/`bool_not`. Apply it to `in_class`
specifically: offer `def in_class(c,set): Bool` (compatible) vs `def in_class(c,set): Int`
(goal-native witness) and pick by intended call sites. This is the honest reading of the user's
"succeeded/failed goal rather than Boolean logic."

## MINOR

### 1. (§2 lines 100–105) The "Goal decls" bullet misplaces `goal`/`plan` and omits half the belief/goal vocabulary

**Problem:** "`goal … achieve|perform|maintain { succeed when|drop when|holds }` is a top-level
BDI objective" — `goal` and `plan` are also valid **agent/behavior members** (only skill/capacity
exclude them, `parser.cpp:853–856`); the tests declare goals at top level but nothing requires
it. `holds` is not marked maintain-only, `succeed when` not achieve-only, `drop when` not
any-kind (`checker.cpp:3509–3527`). The bullet omits `await pred(…)` belief-suspension,
`adopt`/`achieve` intention actions, the `believes`/`findall`/`for believes` query expressions,
`tell`/`untell`, and the `believe Term` *member decl* (creation belief, `parser.cpp:889–894` —
distinct from the `believe` action).

**Fix:** Expand the bullet or cross-reference `agent-language.md §6.1–6.2`: goal/plan are
top-level-or-member; `predicate` is top-level-only; `holds`⇔maintain, `succeed when`⇔achieve,
`drop when`⇔any; list the query expressions and the `believe`-member-decl vs `believe`-action
distinction.

### 2. (§6a line 311–313) "failed-goal-as-false" conflates a produced `false` value with goal failure

**Problem:** "the `if`→`Choice` else-arm returns `false` on scan-failure, which *is* the
failed-goal-as-false the user wants." Mechanically true, philosophically wrong for this workstream:
in the vicon model there is no `false` — failure is an empty production
(`vicon-goal-directed-language.md:180–183`). The else-arm produces a `false` **cell** — a value —
where the goal would have produced nothing. That is a faithful Bool *materialization* of the
failure, not goal failure itself; calling it "failed-goal-as-false" blurs exactly the
Boolean/goal boundary WS4 exists to police.

**Fix:** "…returns a `false` value on scan-failure — a `Bool` materialization of the goal's
failure, the correct adapter for a `Bool`-contract def (goal-native defs, §6a fix, skip it)."

### 3. (§6 line 333; `mind.vagent:286–288`) `should_trigger_restoration`'s `== false` has a cleaner goal form the plan doesn't name

**Problem:** `should_trigger_restoration` is `evaluate_maintain_condition(…) == false`
(`mind.vagent:286–288`). For a `Bool` contract `bool_not`/`== false` is fine; but the goal-native
form is `not holds_fact(…)` — `not` is goal-negation yielding `Unit` (`checker.cpp:2308–2312`,
`compiler.cpp:982–983`), and a `Bool`-typed operand is truthiness-gated (`compiler.cpp:641–646`),
so `not <bool-call>` works in goal position. The plan lists the def as a candidate but doesn't note
the `not`/`bool_not` choice when converting — the same succeed/fail-vs-Boolean point as MAJOR-4.

**Fix:** When converting, prefer `not holds_fact(…)` (goal-native, `Unit`) over `== false`/
`bool_not` where the result is condition-only; keep `bool_not` only for a `Bool` contract.

### 4. (`mind.vagent:239–249`) `query_belief_object` returns `""` as an absence sentinel — name it as goal-shaped evidence

**Problem:** `query_belief_object` ends `else ""` (`mind.vagent:248`) — a sentinel for "no
matching fact," the exact anti-pattern the no-sentinels rule and P32 `Opt` exist to kill
(`vagent-language-harmonization.md:555`). It is the clearest single def proving the belief-query
layer is goal-shaped: its contract is "produce the object or nothing," which is `believes`-binding
or `Opt`, not `Str`-or-`""`. §6b lists it as a candidate but doesn't cite the sentinel as evidence.

**Fix:** In §6b, annotate `query_belief_object` (and `query_belief_object`'s `""`-returning
siblings) as sentinel-violating query defs whose target is a `believes`-bound `?obj` or `Opt<Str>`
— never a `""` fallback.

### 5. (§5 slot-table paragraph 278–286; §6b) `resolve`/`arbitration` slot-*search* defs aren't flagged as goal-conversion candidates

**Problem:** The slot-table paragraph defers the `b*`/`i*`/`s*` *stores* to Phase-5, and r2-architect
MINOR-3 flagged `is_plan_tried`/`mark_plan_tried`/`is_local_variable`/`is_agent_field`/
`match_belief`/`can_trigger_plan` as unenumerated `match` sites — but neither names the
slot-*search* defs as **goal-shaped**: `resolve.lookup_kind`/`is_local_variable`/`is_agent_field`
(`resolve.vagent`) walk s8→s1 scope slots (a find-binding-or-fail chain); `arbitration.
wake_on_percept`/`check_deadlines`/`select_highest_priority_ready` search intention slots for a
ready/max-priority candidate — generator-shaped "produce the match or fail" contracts currently
hand-rolled as imperative `&`-condition ladders returning `Bool`/`Int`/sentinels.

**Fix:** Extend §6b's candidate list (or the deferred table) to name these search defs alongside
the `mind` belief layer — they are the same "fixed-slot store → real substrate" conversion, and
their query half is goal-native (`holds believes`-style or `findall`-style once it lowers).

### 6. (§6/§9) The parser/lexer scanning defs are the paradigm goal-directed parser — worth one future-direction line

**Problem:** `lexer.scan_ident`/`scan_digits`/`scan_hex_digits` and `parser.scan_whitespace`/
`scan_identifier`/`scan_digits`/`skip_whitespace`/`next_token_*` already evaluate goal-directed
(`?`-scan + `|` alternation, Track A keeps it) — they are Icon scanners yielding substrings/cursors
through backtracking, the canonical vicon use case (`vicon-goal-directed-language.md:94–95`). The
plan treats them as WS1/WS3 mechanical dedup and never states the end-state: a `tokens(src)`/
`parse(src)` *generator* architecture where parsing is recursive-descent-over-generators, not a
library of value-returning `def:Str`/`def:Int` functions. This is the largest goal-directed
opportunity in the stdlib and it is invisible in WS4.

**Fix:** Add one line to §6b or §9 recording the direction: post-5.2, the lexer/parser scanning
defs are candidates to become generators (`many`/`upto`/`find`/`tab`/`move` composition yielding
tokens/AST nodes) rather than `def`-wrapped value functions — flagged, not committed.

VERDICT: NOT CONVERGED
