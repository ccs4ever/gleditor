# Round 2 critique: Goal-Directed PL Expert — Icon/Vicon (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root (`.worktrees/metacircular-compiler`).
Tally: 0 BLOCKING, 1 MAJOR, 6 MINOR.

Lane scope: Icon/GDP fidelity of the `?`-scan + `std:goal` treatment — whether the kept
scans are genuine goal scans, whether `in_class`'s Bool production betrays the goal model,
whether `|`→`match` loses goal semantics the code wants, whether any generator/search def is
flattened to imperative code, and whether `not`/`bool_not` are used correctly. Verified
against `vortex_vm.cpp` Scan* opcodes, `vortex_stdlib.cpp` `buildGoalModule`,
`vagent/{compiler,checker,parser,token}.cpp`, the stdlib `.vagent` files, and
`design/vicon-goal-directed-language.md` / `design/vagent-agent-language.md` /
`design/vagent-language-harmonization.md`.

## Status of previous BLOCKING/MAJOR findings (Rounds 2+ only)

- (none — this lane first reports in Round 2; no `r1-goal-icon.md` exists. The R1
  goal-adjacent findings — Track-A `if`→`Choice` semantics, `|`→`match` reclassification —
  are re-verified below as RESOLVED where they touch my lane.)

## BLOCKING

None.

## MAJOR

### 1. (§2 `?` bullet lines 88–99 / §3.4 lines 170–174) `find`/`upto` result cardinality unrecorded — first-result-only, not Icon generators

**Problem:** The plan keeps `?`-scans (owner ruling, §9.1) and designates §3.4 the canonical
vocabulary "the contract a future `std:chars`/`std:scan` module owns" — but nowhere records
that two of the admitted scan builtins are **not** the resumable generators Icon and the
project's own vicon spec describe. `ScanFind` and `ScanUpto` emit exactly one result and
push no re-choice opcode, so `find`/`upto` are first-match tests, not generators. Icon's
`find(s)` produces *every* occurrence position (`every i := find("or", sentence)` → 3, 23,
33) and `upto(cset)` produces *every* cset-char position (`every write(upto('aeiou'))` on
`"bouncer"` → 2 3 6); `design/vicon-goal-directed-language.md` §6.2 specifies `find(sub)` as
"a **generator**: it produces the first position where `sub` occurs, and on resume produces
the next," and §9.2 drives it with `line ? every write(find("the"))`;
`design/vagent-language-harmonization.md:377` likewise names `upto` among "generators
… [that] create backtracking choice points." A vocabulary/§2-facts section that omits this
cardinality distinction lets a future `std:scan` implementer (or a `.vagent` author reaching
for Icon idioms like `tab(upto(X)) | alt` under downstream failure) silently get
first-result-only semantics.

**Evidence:** `vortex_vm.cpp:1516–1555` (`ScanFind`: one `subj.find(needle, offset)` →
single `outputs.emplace_back`, `spin(op, jump(continuation))`, no `Choice`/`RECHOICE`) and
`vortex_vm.cpp:1435–1474` (`ScanUpto`: one `find_first_of` → single output, same shape).
Contrast the goal machinery that *does* re-choose: `std:goal/to`'s explicit
`#GOAL_TO_RECHOICE` frame (`vortex_stdlib.cpp:5064–5067`) and the `every`/`alt` host routines
(`vortex_stdlib.cpp:5707–5724`). The `goal*` C++ helpers mirror the same flattening
(`goalUpto` `find_first_of` once `vortex_stdlib.cpp:6024–6029`; `goalFind` `subj.find` once
`6052–6071`). No current `.vagent` code breaks: `upto` is used once
(`lexer.vagent:185`, bounded `tab(upto("\n"))` where first-result is intended) and `find` is
in no `import std:goal (…)` list (`lexer.vagent:4`, `parser.vagent:5`). Also note
`many`/`any`/`match`/`tab`/`move`/`pos`/`subject` *are* Icon-faithful single-result
producers — Icon's `many` is itself single-result (end-of-run position, fails on empty run;
CS451 `icon155-164.pdf`), matching `ScanMany`'s `count > 0 → curPos+count` else fail
(`vortex_vm.cpp:1424–1431`).

**Fix:** Add a "result cardinality" note to the §2 `?` bullet and a row/column in §3.4:
`tab move match many any pos subject` produce ≤1 result per activation today; `find`/`upto`
produce first-result-only (no re-choice) — a recorded divergence from Icon's resumable
generators and from `vicon-goal-directed-language.md` §6.2/§9.2. State the intent explicitly:
either "known-divergence, deferred" or file a `U-<k>` for generator-faithful lowering
(engine work, outside this plan's `.vagent`-only scope — same posture as `U-1`/`U-2`). Also
correct `vagent-language-harmonization.md:377`'s loose claim that `many` creates backtracking
choice points (Icon's `many` is single-result; only `find`/`upto`/`bal` are generators) or
annotate it as aspirational. No `.vagent` source change required.

## MINOR

### 1. (§3 item 1, lines 144–154 / §4 Track A) `in_class` is goal-correct — record the pure-goal spelling and the single-char/charset caveats

**Problem:** The canonical `def in_class(c: Str, set: Str): Bool { if c ? any(set) then true
else false }` is the right Bool production — verified, not assumed: the `?` lowers to
`ScanPush`+`ChoiceDepth`+`Choice`+`ScanPop`/`#Cut` (`compiler.cpp:3025–3053`), the `if`
lowers its condition under `Choice`+`cut(depth,onTrue)` so scan-failure routes to the else
arm → `false` (`compiler.cpp:3249–3271`), and `c ? any(set)` produces `Int` (non-`Bool`, so
no `boolGate` truthiness gate — `compiler.cpp:641–646`) making the `if` a pure success/failure
test. Two things are worth one line each in §3/§4 so the appendix is honest about what the
idiom is and isn't.

**Evidence:** (a) A pure-goal alternative exists and parses as intended — `?` is level 2,
*looser* than `|`(3)/`&`(4) (`parser.cpp:60–71`), so `c ? any(set) & true | false` groups as
`c ? ((any(set) & true) | false)`: scan success → `& true` yields `Bool true`; scan failure →
`| false` yields `Bool false`. No procedural `if`, no `Choice`-for-else — arguably the most
Icon-native Bool-of-a-goal spelling. The `if` form is clearer; record it as considered, not
required. (b) `in_class` tests only `&pos = 1`: `ScanAny` reads `subj[curPos-1]` with
`curPos` always 1 on entry (`vortex_vm.cpp:1495–1506`), so a multi-char `c` silently tests
position 1 — all current callers pass 1-char slices, but the precondition belongs in §3.4.
(c) `set: Str` is a *linearly searched* charset (`charset.find(ch)` per test,
`vortex_vm.cpp:1505`), not an Icon `cset` (bitmap, O(1)) — for the 63-char ident sets that's
≤63 comparisons per character lexed; note it as motivation for Track C/U-2's
`char_in_set`, which should take a real set-typed argument rather than another `Str`.

**Fix:** In §3 item 1 add a sentence: "`in_class` assumes `c` is the single character to test
(`any` reads `&pos`=1 only) and `set` is a `Str` scanned linearly — the `str_contains`/
`char_in_set` builtin (U-2) is the cset-typed end-state." Optionally footnote the
`c ? any(set) & true | false` spelling as the goal-algebra alternative; keep the `if` form.

### 2. (§3 item 1) `scan_class`'s `| ""` makes the scanner total — record the failure-preserving variant

**Problem:** `src ? (tab(many(SET)) | "")` never fails: `ScanMany` fails on an empty run
(`count == 0` → `failOp`, `vortex_vm.cpp:1424–1431`), the `|` alternation then produces
`""`. That is a deliberate, Icon-legal idiom (Icon's `many` fails identically on empty run),
but it converts goal-failure into a *value* — the exact "Boolean-test-in-disguise" smell the
workstream exists to remove — and every current caller (`next_token_kind`, `skip_*`)
distinguishes "no match" only via `str_len(result) > 0` afterward. The goal-pure variant
`src ? tab(many(set))` (no `| ""`) fails cleanly and lets callers backtrack; both forms are
legitimate, and §3.4 — the canonical contract — should record which is canonical and why.

**Evidence:** `lexer.vagent:41–51` (`scan_ident`/`scan_digits`/`scan_hex_digits`),
`parser.vagent:33–43`, `parser.vagent:48`; `|` lowers to `Choice` (`compiler.cpp:2998–3023`);
`many` single-result semantics verified Icon-faithful (end-of-run position, fails on empty).

**Fix:** §3.4 records: canonical scanner = `src ? (tab(many(set)) | "")` (total, returns `""`
on empty run — matches all current callers); the failing form `src ? tab(many(set))` is the
variant for callers that want failure-as-control. No code change required; this is a
vocabulary-completeness note.

### 3. (§5 `is_keyword` row line 264 / §6 line 335) `|` was genuine goal-alternation — `match` loses nothing *used*; arms must come from the oracle, not the stale 30

**Problem:** Worth stating precisely because it is the one place the refactor removes real
Tier-3 machinery: `is_keyword`'s `w == "lit" | …` chain *is* idiomatic goal alternation —
each `==` produces its right operand or fails (`Str==Str`→`Str`, operand type per
`checker.cpp:2424–2439` as cited in §2), `|` mints ~29 `Choice` points
(`compiler.cpp:2998–3023`), and Icon's own `case` is sugar over `|`+comparison
(`vicon-goal-directed-language.md` §7.2). The `match` conversion is still correct — but for
the right reason: the `if`'s `cut(depth, onTrue)` (`compiler.cpp:3265/3268`) discards the
alternation's choice points at first success under bounded-statement semantics (V13,
`agent-language.md:1305–1307`), so the `|` was *never resumable* in this position; `match`
loses no goal semantics the code exercises. The conversion's real hazard is the arm list:
`is_keyword` has 30 disjuncts + 4 non-reserved extras (`code`/`cells`/`static`/`splice`) and
misses 44 of the 69 `isReservedWord` entries (`token.cpp:9–79`) — transliterating the 30 into
`match` arms would bake the staleness in.

**Evidence:** `lexer.vagent:53–63`; `token.cpp:8–79` (69 reserved words); the three keyword
lists legitimately differ (`is_keyword` serves the *lexer*'s target-language tokens incl.
contextual `cells"…"`/`code`/`static`/`splice`; `is_decl_keyword`/`is_stmt_keyword` partition
the declaration/statement subsets, `parser.vagent:57–84`).

**Fix:** §5's `is_keyword` row and §3.4 should state: (a) `match` is chosen because the `|`'s
choice points are cut at the `if` boundary anyway — observable behaviour identical, ~29
fewer cells per call; (b) arms are generated from `isReservedWord` (`token.cpp`) plus the four
contextual forms, and §3.4 records *which* oracle each of the three keyword classifiers
mirrors so the lists stop being hand-synced.

### 4. (§4 Track A / §8 P3 line 379) The `== true`/`== false` caller audit misses the positions that actually flip

**Problem:** Track A changes `is_*` defs from goal-failure-on-mismatch to `false`-on-mismatch.
The plan audits "`== true` guards," but the semantic flip bites hardest in *negated* and
*bare-value* positions: `is_x(c) == false` goes from whole-expression-failure (condition
fails → else) to `false == false` succeeding (condition succeeds → then) — an actual
then/else inversion, not just a guard tweak; `bool_not(is_x(c))` goes from failure to `true`;
`let b := is_x(c)` goes from init-failure to `b = false`. (`not is_x(c)` is coincidentally
stable: `not` of a failed goal and `not (false == true)` both succeed → `Unit`, per the
truthiness-gate rules `agent-language.md:1280–1290`.)

**Evidence:** `agent-language.md:1276–1295` (`not`→`Unit` goal-negation, `bool_not` the
`Bool→Bool` builtin, implicit `== true` gate only for bare `Bool` operands); current callers
use `is_ident_start(c) == true` / `is_digit(c) == true` (`lexer.vagent:73,76,145,147`), which
are the *safe* direction — the audit must specifically grep for `== false`, `bool_not(`,
`not `, and bare `let … := is_*` bindings across all 13 modules before P3 rolls out.

**Fix:** P3's gate text: "caller audit covers `== true`, `== false`, `bool_not`, `not`, and
bare-value `let` bindings — the def-fail→`false` flip inverts `== false` conditions and
revives `bool_not` calls." One-line change; prevents the one real behavioural regression the
idiom swap can cause.

### 5. (§2 `?` bullet) `pos` has a checker-unreachable 1-arg lowering; record arity in §3.4

**Problem:** `checker.cpp:1123` admits `pos` as `builtin({}, Int)` — 0-arity only — but
`compiler.cpp:4264–4277` lowers a 1-arg `pos(target)` form (emits `ScanPos` comparing
`curPos == target`, succeeding only on equality). That branch is dead: no checked program can
produce it. `subject()` is likewise 0-arity `Str` (`checker.cpp:1122`). Meanwhile the import
lists mix real `std:goal` exports with capability-gated builtins: `scan`/`subject`/`pos` are
the only genuine exports (`vortex_stdlib.cpp:5633,5660,5687`); `tab move match many upto any
find bal tab_end` are compiler builtins behind the same import gate
(`checker.cpp:1114–1123`) lowered to `Scan*` opcodes (`compiler.cpp:4230–4285`). The plan's
§2/§7 covers the gate-vs-export split; §3.4 should also record arity so the dead branch is a
documented curiosity, not a latent trap.

**Evidence:** `checker.cpp:1114–1123`; `compiler.cpp:4264–4286`; `vortex_stdlib.cpp:5633–5687`;
`lexer.vagent:4` / `parser.vagent:5` import lists.

**Fix:** §3.4 vocabulary rows for `pos`/`subject`/`scan` record 0-arity signatures and note
`pos(i)`'s lowering is unreachable pending a checker signature change (file under cross-cutting
notes or a `U-<k>`; no `.vagent` action).

### 6. (§5 `operator_precedence` row, line 275) `0`-as-"not an operator" is a sentinel the `match` conversion will bake in — consider `Opt<Int>`

**Problem:** `operator_precedence` returns `0` for unknown ops (`parser.vagent:106` `else 0`)
and `is_binary_operator` tests `> 0` (`parser.vagent:110`). Since P32, `Opt<Int>`/`none` is
the honest encoding — "not an operator" is absence, not precedence level 0 — and `match`'s
`_ =>` arm is exactly where the sentinel would be perpetuated. Weighed and acceptable to keep
for the scaffold (the def is uncalled; `0` is a domain value callers never confuse with a
real level since levels start at 1), but the choice should be recorded rather than inherited
silently.

**Evidence:** `parser.vagent:90–111`; `agent-language.md` P32 `Opt<T>`/`none` semantics
(`agent-language.md:317–321`); plan §2 `Opt` facts.

**Fix:** §5 row note: "wildcard `_ => 0` preserves the existing not-an-operator sentinel;
`Opt<Int>` (`none`) is the P32-clean alternative if the signature is ever touched — deferred,
not required." Keeps the refactor mechanical while flagging the sentinel for the canonical
vocabulary.

## Verdict rationale

The goal-semantics core of the revision is sound: Track A's `if <scan> then true else false`
is the correct minimal Bool production (the `if`→`Choice` else-arm yields `false`, verified
`compiler.cpp:3249–3271`); `in_class`/`scan_class` are genuine Icon scan idioms
(`tab(many(cset))` maximal-munch + `|` fallback is *the* canonical Icon word-scan shape);
`match` for `is_keyword`/dispatch loses no goal semantics the bounded `if` context could
exercise; WS4's 6a/6b split is right — classifiers are not BDI `predicate`/`goal`/`plan`
decls, and the belief layer correctly waits on 5.2 dispatch over the existing `meta.cpp`
substrate; `not` (goal-negation→`Unit`) vs `bool_not` (`Bool→Bool`) is stated correctly in
§2 and unmisused in the files (neither appears in the stdlib). The single MAJOR is a
contract-completeness gap, not a design error: the plan's own §3.4 deliverable must record
that `find`/`upto` are first-result-only — divergent from Icon's resumable generators and
from `vicon-goal-directed-language.md` §6.2/§9.2 — before it becomes the canonical record a
future `std:scan` module inherits.

VERDICT: NOT CONVERGED
