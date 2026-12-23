# Round 2 critique: Succeed/Fail-vs-Boolean Boundary Expert (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root (`.worktrees/metacircular-compiler`).
Tally: 0 BLOCKING, 2 MAJOR, 5 MINOR.

Scope note: re-verified the revision's §2 truthiness facts, §4 Track A, §6 WS4 and the P3
audit gate against `checker.cpp`, `compiler.cpp`, `parser.cpp`, `decls.cpp`,
`vortex_vm.cpp`, `agent-language.md` §8.2/§8.4 and every `stdlib/*.vagent`, focusing on
when a construct is genuinely a `Bool` predicate vs a goal that should succeed/fail, how
failure propagates (`#Fail`/backtrack vs return value), and whether
`if cond then true else false` is forced or avoidable. Sibling lanes already filed: the
`def:Bool`-vs-goal-native boundary rule (r2-goal MAJOR-4), the caller-side audit
positions (r2-goal-icon MINOR-4), the §2 `Bool`-producer enumeration error
(r2-goal-runtime MINOR-3, r2-ergo MINOR-3), and the §6b belief-layer target defects
(r2-goal MAJOR-1/2/3, r2-goal-unification MAJOR-1/2/3, r2-goal-runtime MAJOR-2). This
review keeps only what those lanes miss — chiefly the comparison *yield-value* semantics
and its two live casualties.

## Status of previous BLOCKING/MAJOR findings

- R1.B1 (`byte_at` unwrap idiom cannot compile): **RESOLVED** — Track B removed from
  committed scope, contingent on `U-1`; char-class membership correctly stays on
  `in_class`-on-`?`.
- R1.M-A (Track A "goal-failure" misstatement): **RESOLVED** — §4 Track A (lines 208–217)
  now states the `if`→`Choice` else-arm yields `false`, matching
  `compiler.cpp:3249–3271` (`spin(choice, emit(cond, temporary(), cut(depth, onTrue)))`
  for non-`boolGate` conditions — scan failure routes to the else arm). The def-fail→`false`
  semantic change is recorded.
- R1.M-G (truthiness/`boolGate` + guard leniency misstated): **RESOLVED** — §2's three-tier
  rule is accurate. Verified: `boolGate` gates only `Scalar::Bool` non-comparison operands
  (`compiler.cpp:641–646`); `allowBareBool=true` at `if`/`while` (`checker.cpp:2888,2908`),
  `await` guard (`:3100`), goal clauses (`:3312`), plan/handler guards (`:3573,3598,3620`);
  strict at match-arm guards (`checker.cpp:2743` default-false + compiler requires a single
  `l cmp r`, `compiler.cpp:1292–1307`) and method contracts (`checker.cpp:3662`, default
  `allowBareBool=false` at `:332–333`).

## BLOCKING

None.

## MAJOR

### 1. (§6 WS4 / §7, `mind.vagent:287` + `arbitration.vagent:122`) `== false` is a goal, not a negation — two live inverted/dead defs the audit gate cannot see

**Problem:** The plan's §2 records that comparisons "return the *operand* type" but never
states the load-bearing runtime fact the spec does: **a comparison produces the *right
operand's value* on success and fails on mismatch** (`agent-language.md:1276` — "`a < b`
produces `b` or fails; `a == b` produces `b` or fails"; harmonization plan `:2163` —
"Comparisons keep yielding their right operand on success"; emit at
`compiler.cpp:3156–3160` — `gate(matches, copy(output, rightValue, continuation),
cells_->fail)`). Consequence the stdlib already demonstrates twice:

- `X == true` is *accidentally correct everywhere*: it yields `true` on success, so it is
  simultaneously a valid goal ("X holds") and a valid Bool producer. This is why the
  idiom looks harmless.
- `X == false` is a **goal, not a Bool negation**: it succeeds yielding `false` when X is
  false and *fails* when X is true — it can never produce `true`.

Two defs are already broken by exactly this, and neither matches the
`let res := …; if res > 0` shape WS2/WS3 will touch, so the plan's mechanical passes will
ship both intact (P-R6 covers `mind.vagent`+`arbitration.vagent` — plan line 422 — but
gives no fix instruction):

- **`should_trigger_restoration` (`mind.vagent:286–288`)** — `def …: Bool { evaluate_
  maintain_condition(…) == false }`. When the maintain condition does *not* hold
  (`evaluate_maintain_condition` → `false`), `false == false` succeeds yielding the right
  operand `false` → the def returns `false` — it should return `true`. When the condition
  *does* hold, `true == false` fails → the def fails outright — it should return `false`.
  The def is doubly inverted: it can never return `true`, and it fails precisely on the
  case where `false` was the right answer. §6b/§8 name this def a Phase-5 deletion
  candidate (r2-goal-unification MAJOR-3's fate table) while missing that it is already
  wrong in the committed scope. (This also corrects r2-goal MINOR-3's "for a `Bool`
  contract `bool_not`/`== false` is fine" — `== false` is *not* fine in value position.)
- **`arbitrate_scored_candidate` (`arbitration.vagent:121–130`)** — guard
  `((guard_pass == true) & (is_plan_tried(tried_mask, plan_id) == false)) == true`. `&`
  sequences and yields the *right* operand's value (`checker.cpp:2423` `return right`;
  emit `compiler.cpp:3055–3070` — right emits into `output`), so the inner `== false`
  yields `false`, the `&` yields `false`, and the outer `== true` compares `false == true`
  → fails **always**. The utility-arbitration then-block (lines 123–128) is dead code;
  the def unconditionally returns `false`. (Dropping only the outer `== true` does not
  fix it: `(A & B)` is `Bool`-typed, so `boolGate` falsy-gates the `false` yield to the
  same else arm — the inner `== false` must go regardless.)

**Evidence:** quotes above; `checker.cpp:2423` (`&` returns right type), `:2398–2419`
(`|` requires same type); `compiler.cpp:3055–3070` (`&` emit), `:3140–3161` (comparison
gate→`copy(output, rightValue)`); `checker.cpp:2308–2312` + `compiler.cpp:2946–2962`
(`not` is goal-negation → `Unit`, the honest negation for goal position);
`checker.cpp:1078` (`bool_not` is the `Bool→Bool` builtin for value position).

**Fix:** (a) Add the yield fact to §2: "a comparison succeeds yielding its *right*
operand and fails on mismatch — `X == true` is goal+value dual-use; `X == false` is a
goal that can never yield `true`." (b) Fix both defs in this pass (P-R6 already touches
both files): `should_trigger_restoration` → `bool_not(evaluate_maintain_condition(…))`
(total `Bool→Bool`) or `if not evaluate_maintain_condition(…) then true else false`; the
arbitration guard → replace `is_plan_tried(…) == false` with `bool_not(is_plan_tried(…))`
or `is_plan_tried(…) != true` (yields `true`-or-fails — works, if less honest than
`bool_not`). (c) The P3 audit must include a **producer-side Bool-semantics pass** (see
MAJOR-2): every `==`/`!=` whose result feeds a `Bool`-typed position — def body,
`&`/`|` operand, `let`/`var` init, call arg, match scrutinee, emit payload — checked
against the yield-value rule. Both bugs are checker-clean today; only this audit catches
them.

### 2. (§8 P3 line 379) The audit gate covers callers only — the producer side and the post-conversion contract are missing

**Problem:** P3's gate is "caller `== true`/`== false` audit." r2-goal-icon MINOR-4 already
showed the caller-side enumeration is incomplete (`== false` conditions invert,
`bool_not` revives, bare `let` bindings flip). This finding is the other half, which no
lane has filed:

- **Producer side missed entirely** — see MAJOR-1: `== false`/`!= true` *inside* def
  bodies is where the two live bugs sit; a caller-side grep finds none of it.
- **The semantic delta is position-dependent and the contract is unstated.** OLD
  `let res := c ? any(S)` propagates scan failure through the `let` init → the def
  *fails* (RunResume's produced-gate fails the call, `compiler.cpp:3975–3980,4021–4026`;
  body failure → `emitWrapped` `produced=false`, `:3787–3815`). NEW
  `if c ? any(S) then true else false` returns `false` successfully. Identical observable
  behaviour **only in goal positions** — `if`/`while` conditions, `&`/`|`/`not` operands
  (all `boolGate`-bridged, `compiler.cpp:2956–2961,3004–3021,3059–3069`), and
  `allowBareBool` decl guards (`checker.cpp:2888,2908,3100,3312,3573,3598,3620`).
  **Different** in value positions: `let`/`var` init, call arguments, `return`, match
  scrutinee, `emit` payloads, `and`/`or` operands, and strict contract conditions
  (`checker.cpp:3662`) — there OLD failed the enclosing goal, NEW binds/returns/passes
  `false`.
- **No contract is written.** Post-conversion `in_class`/`is_*` are *total* `Bool`
  functions that never fail; §4 says "semantic change to record" but never states the
  contract future (5.2-era) callers must be written against — e.g. that `== true` guards
  remain correct-but-noisy and `== false` callers now actually work (they were
  unreachable under OLD partiality).

Today's caller surface is small and safe — of the nine Track-A `let res := …` defs, only
three are called at all: `is_whitespace` (`lexer.vagent:182`), `is_ident_start` (`:73,145`)
and `is_digit` (`:76,147`), every call site an `== true` test in an `if` condition (goal
position); `is_newline`, `is_ident_part`, `is_hex_digit` and parser's `is_space`/`is_digit`/
`is_alpha` are uncalled. The audit *method* must still be "enumerate each converted def's
call sites and classify goal vs value vs strict-guard position" (r2-goal-icon MINOR-4's
caller list plus this producer pass), not a textual grep, and the contract must be
written down for the 5.2-era callers that do not exist yet.

**Fix:** Rewrite the P3 gate as: (a) per-def call-site position audit table (goal /
value / strict-guard) for every def WS2/WS3 converts — union of r2-goal-icon MINOR-4's
caller positions and the producer-side `Bool`-feed check from MAJOR-1; (b) a
one-paragraph contract in §4 or §3.4 — "post-WS2 `in_class`/`is_*`/`is_keyword` are
total `Bool` functions; they never fail; goal-position callers may drop `== true`;
`== false` is now meaningful"; (c) fold the `== false`-yield fact (MAJOR-1a) into §2.

## MINOR

### 1. (§7 cross-cutting) `== true` in goal position is a semantic no-op that costs an extra `#EQ`+gate — a hygiene rule is missing

**Problem:** `x == true` on a `Bool` x compiles to `#EQ` + `gate(matches, …, fail)`
(`compiler.cpp:3156–3160`) while bare `x` compiles to one `boolGate` `#Branch`
(`compiler.cpp:3262–3265`) — identical branch behaviour, strictly more ops. The stdlib
has ~40 such sites in condition position (`ast.vagent:15`, `checker.vagent:89–125`,
`arbitration.vagent:98,111,122`, `mind.vagent:220–222,228–235,240–247`, `lexer.vagent:73–
182`, `fragment.vagent:69`, `decls.vagent:103`). §6's "thin wrappers" bullet covers only
`evaluate_precondition`; a general "drop `== true`/`== false` in goal position" rule
belongs in §7 — with the MAJOR-1 caveat that `== false` must never appear in value
position at all.

**Fix:** Add the hygiene bullet; where a `Bool` def's result feeds only goal positions,
spell the bare call.

### 2. (§2 boundary facts) Guard-position asymmetry cuts both ways for the Bool-vs-goal decision

**Problem:** Two strict positions refuse *every* `def` call regardless of form — match-arm
`where` guards require a single `l cmp r` `Binary` comparison (`compiler.cpp:1292–1307`),
so neither a `Bool` classifier nor a failing `Int` goal predicate is admitted there —
while method contracts (`checker.cpp:3662`, `allowBareBool=false`) refuse `Bool`-typed
non-comparisons but *accept* non-`Bool` failing defs (the check only fires on
`value.name == "Bool"`, `checker.cpp:1827–1831`). A failing-goal `def…:Int` is therefore
strictly *more* permissive in contract position than a `Bool` def — an asymmetry worth
one §2 line since it is a real (if narrow) point in favour of the goal form that
r2-goal MAJOR-4's boundary rule should record.

**Fix:** Note both strict tiers in §2's truthiness bullet: match guards admit only
`l cmp r`; contracts admit any non-`Bool` goal but `Bool` only via `== true`.

### 3. (§6b) `holds_fact`/`query_pattern`/`retract_fact`/`query_belief_object` are already goal-style — cite them as the pre-5.2 model

**Problem:** mind.vagent's belief defs already compose goals the Tier-3 way —
comparisons as succeed-or-fail goals chained by `&` (`mind.vagent:158–197,202–211,
240–249`), `if`-else condition chains over comparisons in `match_belief`/`holds_fact`
(`:201–217`), and the one attempted negation via `== false` (`:287`, broken — MAJOR-1).
Their `== true` decorations are noise, not semantics. This complements (does not
duplicate) r2-goal-unification MAJOR-3's per-def fate table: §6b should also cite this
shape as the *model* for what goal-style query defs look like until 5.2 dispatch lands,
rather than only listing them as conversion candidates.

**Fix:** One sentence in §6b: "the `&`-chained comparison guards in `holds_fact`/
`query_pattern` are already goal composition; WS4's near-term work there is deleting
`evaluate_precondition`, fixing the `== false` defects (MAJOR-1), and dropping `== true`
noise — the `predicate`/`believe`/`holds believes` end-state stays Phase-5."

### 4. (§6a line 311; complements r2-goal MAJOR-4) `if <scan> then true else fail` — the OLD-semantics Bool materialization the plan never examined

**Problem:** r2-goal MAJOR-4 establishes the `def:Bool`-vs-goal-native boundary and the
goal-native forms (`def…:Int { c ? any(S) }`, `def… { c ? any(S); () }`). One
materialization remains unexamined on the Bool side: `if c ? any(S) then true else fail`
— **partial** Bool: member→`true`, non-member→def *fails*, preserving the OLD `let`-init
failure semantics exactly while dropping the dead `res > 0`, at `Bool` type. `fail` is
`ExprKind::Fail` → `jump(cells_->fail)` (`compiler.cpp:2922–2923`); the spec documents
this as "the failing form" (`agent-language.md:1308–1309`). The plan chose `else false`
(total) deliberately — "that is the *intended* fix" (§4 line 216) — but never records
that the compatibility-preserving alternative existed or why total won; the "semantic
change to record" should name both options. For the Bool *interface* specifically,
`if <scan> then true else false` **is** the only *total* producer: `match` cannot test
goal success (no scrutinee; a failing scrutinee fails the whole match), `let Pat := e
else` is refutable-pattern-only (`compiler.cpp:3224–3237`), no `succeeded(g)` builtin
exists (`checker.cpp:1078,1241,1262,1270–1281` list the complete Bool builtins), and
`predicate`/`goal`/`holds believes` yield `Unit`/lists (`checker.cpp:2966–2974`,
`term()`→`unit` at `:1812`) — the §2 lines 49–52 enumeration error is already filed by
r2-goal-runtime MINOR-3/r2-ergo MINOR-3 and not re-litigated here.

**Fix:** In §4 Track A or §6a, record the three-way choice per classifier: `else false`
(total `Bool`, chosen), `else fail` (partial `Bool`, OLD-compatible), goal-native `def`
(r2-goal MAJOR-4) — with the consumer audit (MAJOR-2) deciding. Qualify §6a's "only way"
claim to scan/comparison-derived conditions as above.

### 5. (§6 / §7) The negation menu is undocumented — `bool_not` vs `not` vs `!= true` vs the `== false` trap

**Problem:** §2's sigil cluster names `not`→`Unit` and `bool_not`→`Bool→Bool` but §6/§7
never connect them to Bool materialization, and the four spellings differ exactly where
MAJOR-1's bugs live: `bool_not(b)` is the total value-position `Bool→Bool`;
`not g` is goal-negation → `Unit` (`checker.cpp:2308–2312`, `compiler.cpp:2946–2962`);
`b != true` yields `true`-or-fails — accidentally correct value-position negation;
`b == false` yields `false`-or-fails — the trap that produced both bugs. One table or
sentence prevents the next `== false`.

**Fix:** Add to §2 or §6: "Bool negation: `bool_not(b)` total value form; `not g` goal
form → `Unit`; `b != true` yields `true`-or-fails (usable but partial); `b == false`
yields `false`-or-fails — never use in value position."

VERDICT: NOT CONVERGED
