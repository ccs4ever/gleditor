# Round 5 critique: Goal-Directed PL Expert — Icon/Vicon (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root (`.worktrees/metacircular-compiler`). Plan line numbers
cite `design/vagent-stdlib-refactoring-plan.md` (618 lines, owner-revised per commit `03b47a8c` —
scan-fragment idiom). Delta scope: §3 WS1 (lines 136–215), §4 WS2 (217–294), §6a (365–403), §8
P0/P1/P3 (519–525), §9.2 (543–546), Appendix A scan/char-class rows (601–607, 614–618). Tally: 0
BLOCKING, 0 MAJOR, 9 MINOR.

The owner ruling — ambient scan-fragment goals `def is_x() { any(SET) }` called as `c ? is_x()` /
inside `scan c with {…}`, subject never a def parameter — is mechanically sound, spec-aligned, and
*more* Icon-faithful than the helper-param shape it replaces. Every semantic claim in the revision
was re-verified against `parser.cpp`, `checker.cpp`, `compiler.cpp`, `vortex_vm.cpp`, and the live
`.vagent` sources; details under the seven answers below.

## Status of previous BLOCKING/MAJOR findings (Rounds 2+ only)

- R2.MAJOR (`find`/`upto` first-result-only cardinality): **RESOLVED** — carried intact at Appendix
  A "scan semantics" (plan:603), oracle `vortex_vm.cpp:1435–1555` + `vortex_stdlib.cpp:5064–5067`
  re-verified (`ScanUpto`:1435, `ScanFind`:1516, single output, no re-choice).
- R3.MINOR-1 (`in_class` caveats — `&pos`=1, linear-`Str` charset, pure-goal spelling):
  **MOOT→absorbed.** `in_class`/`scan_class` are dropped per owner ruling; the position-1 and
  O(len(set)) caveats survive at Appendix A:614–615 ("`any(set)` tests only the frame's current
  position… charset membership is O(len(set)) per call"). The `c ? any(set) & true | false` footnote
  landed at :617 — see MINOR-8 (it is semantically inert as written).
- R3.MINOR-2 (`scan_class` total-vs-failing `| ""`): **RESOLVED, improved** — the defs are dropped
  and the caveat now names the exact inline form: "`tab(many(set)) | ""`'s tail is a *total*
  empty-string fallback — dropping it makes the scan fail instead of yielding `""`" (plan:617–618).
  Verified: `ScanMany` fails on `count==0` (`vortex_vm.cpp:1424–1431`), `|` lowers to `Choice`
  (`compiler.cpp:2998–3023`).
- R3.MINOR-3 (truncated `precedence` cell): **RESOLVED** — plan:606 now reads complete ("`?` scan at
  level 2 — above assignment (`:=`/`<-`), below choice (`|`) and every other binary op"), matching
  `agent-language.md:1387–1401`.

## BLOCKING

None.

## MAJOR

None.

## Answers to the seven review questions

**Q1 — Is `def is_digit() { any(DIGITS) }` + `c ? is_digit()` the right Icon-style formulation?**

Yes. Verified end-to-end: `?` is level-2 non-associative (`parser.cpp:65–67`), lowering to
`ScanPush → ChoiceDepth → Choice → goal → ScanPop/Cut` (`compiler.cpp:3025–3052`); `scan s with {…}`
produces the identical `Binary "?"` node (`parser.cpp:1550–1561`). Member calls are `RunCall` on the
*same cursor and same `home`* (`compiler.cpp:4016–4049`; `vortex_vm.cpp:1013– 1168`), so
`rankTail(home, dims.scan)` inside the callee's `any` sees the caller's frame — dynamic scope
confirmed at the VM level, and `backtrack` restores the `d.stack` frame recorded at
`pushChoicePoint` (`vortex_vm.cpp:320–323, 372–378`), so failure inside the def unwinds both the
choice point and the call frame correctly. `any(SET)` is the *correct* builtin — `match(s)` is
literal-prefix (`ScanMatch`), not charset; `many`/`upto`/`find` take charset/needle `Str` args, none
predicate-valued (`checker.cpp:1118–1120` `{Str}→Int`).

On "should `is_*` even be defs": Icon's own idiom *is* bare `any(cset)` — the def is a
GDP-legitimate named scan fragment, not a function in disguise (its body is a goal, its "return" is
a position `Int` consumed only as success/failure). It earns its keep through (a) reuse (`is_digit`
has two call sites in `lexer.vagent`), (b) vocabulary canonization (Appendix A names the sets), (c)
the Track-C `in_set`/`char_in_set` evolution point (§4:281–285), and (d) `// reserved` marking for
dead predicates (§3.6). For a genuinely single-use predicate, `c ? any(SET)` inline is equally valid
and cheaper (no `RunCall` frame) — the plan's "literals inline where single-use" (§3.3) could be
extended to predicates, but this is optional, not a defect.

**Q2 — Fail-closed default and the `?` precedence trap.**

Fail-closed is the *right* default, and no explicit-subject variant def is needed. `rankTail`
returns `home` itself on an empty rank (`cell_views.hpp:258–262`), every `Scan*` op maps
`tail==home`/missing subject to `failOp` (`vortex_vm.cpp:1484–1494` and siblings) — a subject-less
scan goal has no meaning, and goal-failure is the honest GDP answer (loud in goal position, never a
wrong answer). `s ? is_digit()` *is* the explicit-subject form; a `def is_digit_of(s: Str)` would
only re-wrap the same attachment. The signature change (`is_digit(c)` → `is_digit()`) turns stale
call sites into checker arity errors, not silent mis-binding.

Precedence **verified**: `?`=2 non-associative; its right operand parses at minimum 3
(`parser.cpp:1223`), so `&`(4), `|`(3), `??`(5), `or`(6), `and`(7), `==`(8), `..`(9),
arithmetic(10–11) **all bind inside the scan**. `c ? is_digit() & x` parses as
`c ? (is_digit() & x)` — confirmed, and it is *specified* behaviour (`agent-language.md:1390` "s ?
e1 & e2 parses as s ? (e1 & e2)"; harmonization §4.3:321). This is precisely Track A's "goals
compose under one bound subject." The flip side — `(c ? is_x()) & y` with parens when `y` must run
*outside* the frame — is undocumented; see MINOR-1. `not` likewise needs parens: `not`'s operand
parses at minimum 8 (`parser.cpp:1252`), so `not c ? is_x()` is `(not c) ? is_x()`.

**Q3 — `scan rest with { is_ident_start() & tab(many(IDENT_PARTS)) }`.**

`&` is correct — Tier-3 goal conjunction (level 4; `parser.cpp:70–71`, `compiler.cpp:3055–3070`:
non-`Bool` operands sequence with value discarded, failure propagates). Cursor semantics verified:
`any`/`many`/`upto`/`find`/`match`/`pos`/`subject` are **read-only** — they yield position values
and never write the cursor cell (`vortex_vm.cpp:1380, 1425, 1466, 1506, 1547, 1590, 1611`); only
`tab`/`move` mutate via `writeValue(tail,…)` (`vortex_vm.cpp:1301, 1340`). So `is_ident_start()` (=
`any`) tests the char at pos 1 *without consuming*; `many(IDENT_PARTS)` re-reads pos 1, counts the
run (fails on 0 — `vortex_vm.cpp:1424–1431`), yields the end position; `tab(end)` moves the cursor
and yields the text. This is exactly Icon's lookahead-guard + maximal-munch composition, and the `&`
guard is load-bearing (rejects digit-first input that bare `many(IDENT_PARTS)` would accept). One
precision note: `many` here requires ≥1 char — Icon-faithful per R2's CS451 citation — which is what
makes `| ""` load-bearing (Q4).

**Q4 — Dropping `scan_*`; `src ? (tab(many(SET)) | "")` inline.**

The `| ""` fallback is preserved correctly: `many` fails on an empty run, `|`'s `Choice` alternative
yields `""` — a total `Str` function matching every current caller (`lexer.vagent:41–51`,
`parser.vagent:33–43,48`). Inlining is the right call *for defs with callers*: the form is already
one line, the charset `var` carries the dedup, and a `scan_*` def would only re-wrap `src ? (…)`
behind a `RunCall`. The ambiguity is the *uncalled* `scan_*` defs — parser.vagent's
`scan_whitespace`/`scan_identifier`/`scan_digits` have no call sites to inline into; "dropped" must
be reconciled with §3.6's "reframe, don't delete" — see MINOR-2.

**Q5 — Bool materialization and the "`== true` evaporates" claim.**

`if c ? is_digit() then true else false` is correct: the `?` expression types as the right operand's
type (`Int`, `checker.cpp:2441–2444`) → non-`Bool` → no `boolGate` →
`emit(cond, temp, cut(depth,onTrue))`; scan failure routes through the `?`'s internal
`Choice`/`popFail`/`ScanPop`/`fail` into the `if`'s else arm → `false` (`compiler.cpp:3249–3271`,
`3025–3052`). The "`== true` compensation mostly evaporates" claim is **safe — and stronger than
stated**: the current `is_*` defs can never return `false` at all (`let res := c ? any(SET)` fails
on no-match before the `if` runs; `res > 0` is tautological — the plan proves this itself at
§4:236–243). They were already succeed-or-fail goals wearing `: Bool` annotations, so `== true` was
dead compensation. The genuine deltas are exactly where the plan fences them: value positions (§6a
materialization rule) and producer-side `== false`/`!= true`/`!= false` bugs (P3 audit,
§6a:394–398). Two wording hazards: the naive textual rewrite `is_x(c) == true` →
`c ? is_x() == true` parses `c ? (is_x() == true)` → `Int == Bool` `TypeMismatch`
(`checker.cpp:2429`) — loud, not silent, but the rule should say "delete `== true`"; and §4's "where
the old `def:Bool` returned `false`" describes a counterfactual — see MINOR-9.

**Q6 — Charsets as agent `var`s.**

Idiomatic for this codebase: member defs read/write agent vars pervasively (`mind.vagent:80–269` —
`b1_active`, `total_beliefs`, `inbox_*`; `parser.vagent:153–156` — `parsed_decl_count`).
`any(DIGITS)` type-checks (`any` is `{Str}→Int`, `checker.cpp:1118–1120`; `DIGITS: Str` ✓) and
lowers to a var-read into `arg0` — `ScanAny` accepts any `Str` value, literal or not
(`vortex_vm.cpp:1478–1480`). A mutable `var` for constant data is the only agent-scoped mechanism
available (no top-level `const`); the SCREAMING_CASE spelling (`DIGITS`, `IDENT_PARTS`) is a new
convention vs the lowercase house vars (`error_msg`, `cur_line`) — worth one convention note in
Appendix A, non-blocking.

**Q7 — Internal consistency of the revised §3/§4/§6a/§8/§9/Appendix A.**

The ruling itself is stated consistently in all six places (§3.1–3.4, §4 Track A, §6a bullet 3, §8
P0(d)/P1/P3, §9.2, Appendix A:602). The inconsistencies found are all wording-level: MINOR-2 through
MINOR-9 below. No contradiction rises to MAJOR — the plan's mechanical claims (`ScanPush` only
binder, ambient `d.scan`, fail-closed, `| ""` totality, `many`/`find`/`upto` cardinalities) all
re-verified true.

## MINOR

### 1. (§3.4 / §4 Track A) `?`'s greedy right operand needs an explicit parenthesization rule

**Problem:** `?` is the *loosest* binary operator (level 2); everything tighter to its right joins
the frame. `c ? is_x() & y` = `c ? (is_x() & y)` — spec'd (`agent-language.md:1390`) and exactly
what Track A wants for scan composition, but a mechanical rewrite of `is_x(c) == true & y` →
`c ? is_x() & y` silently pulls `y` inside the scan: any bare `any`/`pos`/`subject`/`tab`/`move` in
`y` now reads `c`'s frame instead of failing closed. No current call site has such siblings (all are
`== true` inside `else if … then`, where `then` delimits), so this is prospective — but P1/P3
rewrite ~15 sites and future callers will copy the pattern. Same for `not`: `not (c ? is_x())`
requires parens (`not` operand min 8 > `?` level 2). And the rule should explicitly forbid retaining
`== true`: `c ? is_x() == true` parses `c ? (is_x() == true)` → `Int == Bool` `TypeMismatch`
(`checker.cpp:2429`) — a loud checker error, but the plan should say "delete `== true`" rather than
"it evaporates."

**Evidence:** `parser.cpp:60–100` (precedence table), `parser.cpp:1223` (right operand at
`precedence+1`), `parser.cpp:1252` (`not` operand min 8), `agent-language.md:1390,1403`,
`vagent-language-harmonization.md:321–322`, `checker.cpp:2424–2444`.

**Fix:** One sentence in §3.4/§4 Track A: "`?`'s right operand is greedy — `c ? g1 & g2` runs `g2`
inside the frame (usually intended); write `(c ? is_x()) & y` when `y` must run outside,
`not (c ? is_x())` for negation, and never append `== true` after `c ? is_x()`."

### 2. (§3.2 lines 180–184 / §3.6) Fate of *uncalled* `scan_*` defs is ambiguous

**Problem:** "Helpers are dropped … write it inline" only makes sense for defs with callers.
`lexer.scan_ident`/`scan_digits` are called (`lexer.vagent:74,146,148`); `lexer.scan_hex_digits` and
all three `parser.vagent` `scan_*` defs are dead scaffold. `parser.scan_identifier` and
`parser.scan_digits` are verbatim cross-file duplicates of the lexer defs → removable per §3.6;
`parser.scan_whitespace` is unique dead vocabulary → should be `// reserved`-marked, not deleted. As
written, an implementer could either delete reserved spec or keep inconsistent dead defs.

**Evidence:** `lexer.vagent:41–51`, `parser.vagent:33–43`; §3.6 lines 204–209 ("the only true
removals are verbatim cross-file duplicates … mark `// reserved — awaiting 5.2 dispatch`").

**Fix:** One clause in §3.2: "called `scan_*` defs inline at their call sites and are removed;
uncalled ones follow §3.6 — verbatim cross-file duplicates removed, unique ones
`// reserved`-marked."

### 3. (§3.1 line 189) "collapse to nine one-line `any(SET)` defs" — stale count

**Problem:** Nine copies exist, but §3.6 removes the two verbatim cross-file duplicates
(`parser.is_digit` ≡ `lexer.is_digit`; `parser.is_alpha` ≡ `lexer.is_ident_start` set-wise — both
`a-zA-Z_`/`0-9` literals, `lexer.vagent:21–34`, `parser.vagent:23–31`). Seven defs survive (six
lexer + `is_space`), not nine.

**Fix:** "the surviving `is_*` copies collapse to one-line `any(SET)` defs differing only in the
set" — or name the count after the §3.6 removals.

### 4. (§6a lines 375–381 vs 382–387) Stale pre-ruling example shares the `is_digit` name

**Problem:** The "goal-native `def`" bullet still illustrates with
`def is_digit(c:Str): Int { c ? any(S) }` — the *subject-param* shape the owner ruling killed —
while the next bullet gives `def is_digit() { any(DIGITS) }`. Same name, two signatures; a reader
could miss that char-class predicates specifically use the ambient form.

**Fix:** Relabel the bullet-2 example to a non-char-class predicate (e.g. a hypothetical
`def at_end() { … }`) or annotate "(pre-ruling shape — char classes use the ambient form below)."

### 5. (`subject ? goal` metavariable) Collides with the real `subject` builtin

**Problem:** `subject` is a genuine `std:goal` export — `builtin({}→Str)`, lowered to `ScanSubject`
(`checker.cpp:1122`, `compiler.cpp:4280–4286`, `vortex_stdlib.cpp:5633–5687`). The plan uses
`subject ? goal` / `scan subject with {…}` as *schema metavariables* in §3.1, §4 Track A, §8
P0(d)/P3, §9.1, and Appendix A:602 — a literal reading scans over `subject()`'s yield (the current
frame's subject string), which outside a frame fails closed. Confusing in a document whose whole
point is precision about this operator.

**Fix:** Rename the metavariable: `s ? goal`, `expr ? goal`, or `⟨subj⟩ ? goal`.

### 6. (§3.4 line 191 / §4 line 255) "guards" is ambiguous — match-arm `where` refuses scans

**Problem:** The goal-position list includes "guards," but match-arm `where` guards are the
*strictest* form — the compiler requires a single `l cmp r` comparison (`compiler.cpp:1292–1307` per
§2:64–65) and would refuse `where c ? is_x()`. Only decl-level guards (`on`/`plan`/`goal … where`,
`holds`, `succeed when`) are lenient.

**Fix:** "guards" → "decl-level guards (`on`/`plan`/`goal` clauses, `holds`)" — match-arm `where`
stays comparison-only.

### 7. (Appendix A:605, 614–615) Char-class oracle is circular; `many` fail-on-empty unnamed

**Problem:** The "char classes" row names its oracle as "the `is_*`/`scan_*` defs" — the very defs
being rewritten; they cannot oracle themselves. Every other row names a C++ oracle (`kR1AstKinds`,
`OpcodeKind`, `isReservedWord`). The real reference is the C++ lexer's identifier/whitespace
handling (`lexer.cpp`, `token.cpp:9–79` for the keyword side already named at :600). Also, `many`'s
fail-on-empty (`vortex_vm.cpp:1424–1431`) is the fact that makes `| ""` necessary — :617–618 implies
it but doesn't name it beside the `find`/`upto` cardinality note at :603.

**Fix:** Name the oracle ("the C++ scanner's char classes — `lexer.cpp`/`token.cpp` — plus the
`is_whitespace`/`is_space` `\n` divergence recorded here") or state plainly "Vagent-surface
vocabulary, no C++ counterpart"; add "`many` fails on empty run (Icon-faithful)" to the scan
semantics/caveats rows.

### 8. (Appendix A) `c ? any(set) & true | false` is semantically inert — never yields `false`

**Problem:** Recorded as "the pure-goal alternative … for condition-only callers," but the `| false`
arm is a `Bool`-typed `|` operand → `boolGate` → falsy → `cells_->fail` (`compiler.cpp:3004–3008`) —
the arm *always fails*. Net effect ≡ `c ? any(set)` plus a dead `Choice` arm and a no-op `& true`;
it does **not** materialize `Bool false` (the R2 suggestion this footnote came from had the same
error — `false` gated is failure, not a yielded value). As canonized it could mislead a reader into
thinking a Bool-of-goal spelling exists.

**Fix:** Annotate: "…exists for condition-only callers — semantically `≡ c ? any(set)`; the
`& true | false` decoration is inert (`| false` fails via the Bool gate) and recorded only to close
the question." Or drop the decoration and keep `c ? any(set)`.

### 9. (§4 Track A line 264–266) "where the old `def:Bool` returned `false`" is counterfactual

**Problem:** The current `is_*` defs can never return `false` — `let res := c ? any(SET)` propagates
scan failure before the `if`, and `res > 0` is tautological (the plan's own §4 defect list,
:236–243, proves this). The sentence describes the *intermediate* `def:Bool` design
(`if c ? any(S) then true else false`), not the code being rewritten. The audit intent is right; the
premise is wrong and could confuse the caller-audit's expected delta.

**Fix:** Reword to the actual delta: "in goal positions the rewrite is behaviour-identical
(fail-or-succeed both ways); the deltas live in value positions — `let`/arg/`return`/
match-scrutinee — where `c ? is_x()` yields an `Int` position-or-fail, never a `Bool` — and in the
`== false`/`!=` producer bugs audited under §6a/P3."

## Verdict rationale

The owner ruling is the *more* idiomatic formulation, not a compromise: scan builtins taking no
subject and reading the ambient `d.scan` rank is exactly Icon's model (`any`/`many`/`tab`/ `move`
over an implicit scan state), the subject-attachment-at-composition-site (`c ? is_x()`,
`scan c with {…}`) matches `agent-language.md` §8.4's spec'd precedence, and dropping the param'd
helpers removes a full `ScanPush`+`Choice`+`ScanPop`+`Cut` frame per 1-char test. Every load-bearing
mechanical claim re-verified against source: `ScanPush` sole binder, ambient rank on `home`,
fail-closed empty-rank, read-only query ops vs cursor-mutating `tab`/`move`, `if`→`Choice` else-arm
Bool materialization, `RunCall` same-cursor/same-home composition with `d.stack` restore on
backtrack, `any`'s `{Str}→Int` signature accepting a `var`. The P0(d) probe remains the right gate
for the one thing static analysis can't prove (scan-through-`RunCall` at runtime), with an honest
post-5.2 fallback. All nine MINORs are wording/completeness fixes — none blocks execution; MINOR-1
(parenthesization rule) and MINOR-2 (dead `scan_*` fate) are the two an implementer is most likely
to trip on during P1/P3.

VERDICT: CONVERGED
