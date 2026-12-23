# Round 3 verification: Succeed/Fail-vs-Boolean Boundary Expert (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root (`.worktrees/metacircular-compiler`). Plan line numbers
are the revised `design/vagent-stdlib-refactoring-plan.md` (546 lines).
Tally: 0 BLOCKING, 0 MAJOR open (2/2 resolved), 5 MINOR tracked — 0 resolved-as-written,
3 partial, 2 open. All residual items are advisory; none changes a decision or lets a bug ship.

Method: re-read §2 (lines 44–126), §4 (198–258), §6/§6a/§6b (317–414), §7 (418–452), §8 gates
(456–472), §10 register (501–520), Appendix A (524–546); re-verified both live `== false` defs
against `stdlib/mind.vagent:286–288` and `stdlib/arbitration.vagent:121–130`; re-checked
`compiler.cpp:641–646` (`boolGate` excludes comparison binaries — comparisons are never
truthy-gated, so `== false` in a bare `if` condition is a *correct* goal negation and only the
two value-position defs are bugs).

## MAJOR findings — both RESOLVED

### MAJOR-1 (`== false` trap; two live broken defs; producer-side audit) — RESOLVED

- **Yield fact now stated twice.** §2:53–54 — "`==`/`!=` yield the operand value, so `X == false`
  can never produce `true` — it is a goal-position idiom, not a negation; see §6a." §6a:342–344
  states the full rule: "`==`/`!=` yield the *right operand's value* on success and *fail* on
  mismatch (`compiler.cpp:3156–3160`)". Matches the emit (`gate(matches, copy(output,
  rightValue, continuation), cells_->fail)`).
- **Both defs named with correct diagnoses.** §6a:344–346 — `should_trigger_restoration`
  (`mind.vagent:286–288`, "doubly inverted") and `arbitrate_scored_candidate`
  (`arbitration.vagent:122`, "dead then-block → unconditional `false`"). Re-verified live: the
  first's body is literally `evaluate_maintain_condition(…) == false`; the second's guard is
  `((guard_pass == true) & (is_plan_tried(tried_mask, plan_id) == false)) == true` — the inner
  `== false` yields `false`, the `&` propagates it, the outer `== true` always fails.
- **Explicit repair scoped to P-R6.** §10:513 — P-R6 row now reads "**repair `== false` bugs**
  (`should_trigger_restoration`, `arbitrate_scored_candidate`)"; both files are in P-R6's file
  set. Naming the defs (not "all `== false`") is correct: the eight `bN_active == false`
  if-conditions (`mind.vagent:81–144`) are goal position — `boolGate` excludes comparisons
  (`compiler.cpp:644–645`), so they branch on success/failure and are *not* bugs.
- **Producer-side audit mandated.** §6a:347–349 — "the audit must cover **producer-side**
  `== false`/`!= true` inside def bodies, not just callers"; P3 gate (:463) — "**caller +
  producer** `== false`/`!= true` audit". Both live bugs sit in producer position; a caller-side
  grep finds neither.

### MAJOR-2 (P3 audit callers-only; "total Bool" contract unwritten) — RESOLVED

- P3 gate (:463) now carries both halves as named deliverables: "caller + producer `== false`/
  `!= true` audit; post-conversion 'total Bool' contract written".
- The position-dependent delta is stated in §6a:348–349: "identical only in *goal* positions —
  it flips in *value* positions (`let`/`arg`/`return`/match-scrutinee/`emit`/`and`/`or`/
  contracts)" — matching my goal/value enumeration (the strict-guard tier is subsumed: match-arm
  `where` refuses def calls outright via the `l cmp r` rule, §2:63–64).
- Execution-detail notes (not gaps vs the disposition): the per-def call-site *table* I sketched
  is left to the audit's execution — the gate requires the audit, and §6a supplies the
  goal-vs-value taxonomy it classifies against; the contract paragraph is a P3 *deliverable*
  rather than pre-written, which is reasonable since it describes post-conversion state — its
  substantive content (total `Bool`, never fails, `== false` now meaningful) is already implied
  by §6a:330–332 + the trap paragraph.

## MINOR findings — status

### MINOR-1 (`== true` goal-position hygiene bullet in §7) — OPEN

No §7 bullet. §7 (418–452) has nothing on dropping `== true`/`== false` noise where a `Bool` def
feeds only goal positions. The ~40 `== true` condition sites (`ast.vagent:15`,
`checker.vagent:89–125`, `mind.vagent:220–247`, `lexer.vagent:73–182`, …) each cost an extra
`#EQ`+gate vs a bare call (`compiler.cpp:3156–3160` vs `:3262–3265`). §4:232's caller audit and
§6a's trap cover the *semantic* side only. Advisory: the audit will surface the sites anyway;
the rule is one sentence.

### MINOR-2 (guard-position asymmetry in §2) — PARTIAL

Match-arm `where` strictness is stated (§2:63–64 "requires a *single* `l cmp r` comparison",
repeated §7:451). The method-contract tier is still absent: contracts (`checker.cpp:3662`,
`allowBareBool=false`) refuse `Bool`-typed non-comparisons but admit non-`Bool` failing defs — a
failing-goal `def` is strictly *more* permissive in contract position, a real point for r2-goal
MAJOR-4's boundary rule. One §2 line would record it. Advisory.

### MINOR-3 (§6b: cite goal-style defs as the pre-5.2 model) — OPEN

§6b's fate table (:368) lists `holds_fact`/`query_pattern`/`query_belief_object` as "value-
returning belief queries | need a *query* lowering that doesn't exist" — accurate, but the
requested citation is missing: these defs (plus `retract_fact`, `mind.vagent:156–199`) already
compose goals the Tier-3 way — `&`-chained comparisons in `if` conditions
(`mind.vagent:158–197,202–211,240–249`), `== true` decorations that are pure noise. §6b should
name this shape as the model for what goal-style query defs look like until 5.2 dispatch lands,
so WS4's near-term work reads as "delete `evaluate_precondition`, repair the `== false` defects,
drop `== true` noise" rather than conversion. Advisory — the fate table's substance is right.

### MINOR-4 (`else fail` partial-Bool alternative; "only way" qualification) — PARTIAL

The load-bearing half landed: §6a:330–332 now scopes the claim correctly — "the `if cond then
true else false` wrapper is the only *total* Bool materialization **for scan-derived
conditions**", with the reasons (`match` has no goal scrutinee, `let…else` is pattern-only, no
`succeeded()`, `predicate` bodiless/top-level-only). The unrecorded-alternative half did not:
`if <scan> then true else fail` (partial `Bool`, OLD-failure-compatible, `compiler.cpp:2922–
2923` + `agent-language.md:1308–1309`) appears nowhere, and §4:233–234 still says "the *intended*
fix … a semantic change to record" without naming both options. With MAJOR-2's producer+caller
audit and contract now gating P3, the missing menu is documentation completeness, not a
correctness exposure. Advisory.

### MINOR-5 (negation menu: `bool_not` / `not` / `!= true` / `== false`) — PARTIAL (substance covered)

Every constituent fact is now in the document, scattered rather than tabulated: `not`→`Unit`
goal-negation and `bool_not(b)`→`Bool→Bool` (§2:57–58); the `==`/`!=` yield rule + `== false`
trap (§6a:342–344); `!= true` inside the audit scope (§6a:347, P3:463). What `!= true` yields
(`true`-or-fails — usable but partial) is derivable from the stated yield rule but never spelled
out, and no single sentence connects the four spellings "exactly where MAJOR-1's bugs live".
Advisory.

## New observations (not re-litigated; for the record)

- **Audit pattern coverage.** The gate names `== false`/`!= true`. The full Bool-literal trap
  family is four spellings — `== true` (yields `true`, accidentally correct), `== false` (yields
  `false`-or-fails — the trap), `!= true` (yields `true`-or-fails — partial), **`!= false`**
  (yields `false`-or-*inverted*-as-goal — worst of both). `!= false` is absent from the stdlib
  today (grep: zero hits) and the stated yield rule covers it, so the named pair is adequate for
  the committed scope — but the audit instruction would be tighter as "any `==`/`!=` against a
  `Bool` literal feeding a `Bool` position." Trivial.
- **The eight `bN_active == false` sites are confirmed non-bugs.** `boolGate` excludes comparison
  binaries (`compiler.cpp:644–645`), so in `if`/`else-if` condition position `X == false`
  succeeds→then / fails→else — correct goal negation. P-R6 correctly names only the two
  value-position defs; no over-repair risk.
- **`query_pattern`'s `((…) & (… == true)) == true` guards** (`mind.vagent:228–235`) are the same
  noise-not-bug shape as arbitration minus the `== false` — inner `== true` yields `true`, `&`
  propagates it, outer `== true` succeeds. Correct today; hygiene only.

## VERDICT: CONVERGED

Both MAJORs are resolved as dispositioned: the yield-value fact is stated (§2 + §6a), both live
broken defs are named, diagnosed, and scoped to an explicit P-R6 repair, and the P3 gate now
audits caller *and* producer positions with the "total Bool" contract as a named deliverable.
The five MINORs are advisory documentation-completeness items (a missing §7 hygiene bullet, an
unstated contract-position asymmetry, an uncited pre-5.2 model, an unrecorded `else fail`
alternative, an unconsolidated negation menu) — per the Round-2 disposition's own standard,
MINORs do not block convergence, and none leaves a correctness gap the audit won't catch.
