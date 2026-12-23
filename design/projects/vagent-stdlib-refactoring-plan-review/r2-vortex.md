# Round 2 critique: Vortex & Spool-Mesh Expert (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root (`.worktrees/metacircular-compiler`).
Tally: 0 BLOCKING, 0 MAJOR, 5 MINOR.

Scope note: re-verified the revision against `compiler.cpp`, `checker.cpp`, `parser.cpp`,
`vortex_vm.cpp`, `vortex_stdlib.cpp`, and every touched `stdlib/*.vagent`, focusing on the
corrected Track-A/Track-B/`match`/`Map` claims and any new semantic errors.

## Status of previous BLOCKING/MAJOR findings

- R1.B1 (`byte_at` unwrap idiom cannot compile): **RESOLVED** — Track B is removed from
  committed scope (§4 lines 219–226, §8 "Deferred — Track B / U-1"), the plan now cites the
  real split (`checker.cpp:1082–1083` `Opt<Int>` vs `compiler.cpp:1490–1498` `Int`; unwrap
  refused at `compiler.cpp:1018–1020`; OOB backtracks at `vortex_vm.cpp:1989–1997`) and the
  prior decision-block record (`…implementation-plan.md:1717–1728`). The P0 `byte_at` probe
  is dropped and char-class membership correctly stays on `in_class`-on-`?`.
- R1.M1 (Track A "goal-failure" misstatement): **RESOLVED** — §4 Track A (lines 208–217) and
  §3's `in_class` sketch comment (line 151) now state the `if`→`Choice` else-arm yields
  `false`, matching `compiler.cpp:3249–3271` (non-`boolGate` conditions emit
  `spin(choice, emit(cond, temporary(), cut(depth, onTrue)))` — scan failure routes to the
  else arm). The def-fail→`false` semantic change and the `== true`/`== false` caller audit
  are explicitly recorded (P3 gate, line 379).
- R1.M2 (`Map` per-call rebuild unpriced): **RESOLVED** — §5 (lines 244–250, 271–276) makes
  `match` mandatory for literal→literal/tag dispatch, retains `Map` only for mutable/
  name→value tables with per-call pricing (`~3N cells + O(N log N)` links vs `emitMapLiteral`'s
  `#MAP_CREATE` + N×`#MAP_SET` at `compiler.cpp:4391–4424`), and offers agent-`var` hoisting
  as the priced alternative.

## BLOCKING

None.

## MAJOR

None.

## MINOR

### 1. (§5 lines 258, 264) Two malformed table cells in the `match`-conversion table

**Problem:** The `is_keyword` row's branches cell is written `` **30** ` | `-disjuncts `` —
the `|` inside the intended code span is unescaped, so GFM splits the cell early: "dispatches
on" renders as `` `-disjuncts `` and "word → Bool" lands in the wildcard-semantics column,
leaving that row with no stated wildcard (the §5 preamble's mandatory-`_ =>` rule still
covers it, but the row is broken). The `emit_binary_opcode` row's tail `` `"&&"`/\`" `` is a
mangled `"&&"`/`"||"` — the dead arms it refers to are real (`emitter.vagent:154–155`,
duplicating `&`/`|`→`#AND`/`#OR`; `&&`/`||` are not produced by `next_token_kind`,
`lexer.vagent:125–128`).

**Fix:** Write `` **30** `\|`-disjuncts `` (escaped pipe) and restore `"&&"`/`"||"`.

### 2. (§4 lines 223–226) Contingent Track-B `?code` pattern binds `Opt<Int>`, not the `Int` payload

**Problem:** The contingent sketch `match byte_at(c,0) with { none => false, ?code => … }`
binds `code` to the *scrutinee* type `Opt<Int>` — `checkPattern`'s `LogicVariable` arm assigns
`targetType` verbatim (`checker.cpp:2095–2100`). The payload-typed binder is `Some(code)`
(`checker.cpp:2169–2177` recurses into `targetType.arguments.front()`). Also, `!= none` is
operand-order-sensitive: `x != none` typechecks (`compatible`'s `actual == absent` clause,
`checker.cpp:737–741`; `none` infers as `absent`, `checker.cpp:2280`) but `none != x` is
refused — the sketch should pin the order. This is contingent on `U-1` anyway, and the
`!= none` + `!` form correctly mirrors the live `fragment.vagent:64–80` idiom
(`if head != none then { let h := head! … }`), so impact is low.

**Fix:** Write `Some(code) =>` (or note `?code` yields `Opt<Int>` needing unwrap), and spell
`byte_at(c, 0) != none` with the value on the left.

### 3. (§7 line 357) "`move`/`match`/`pos` are used-but-not-exports" is wrong on both counts

**Problem:** (a) None of `move`/`match`/`pos` is *used* in any stdlib body — the only scan
builtins actually referenced are `any`/`tab`/`many`/`upto` (lexer.vagent:12–50,185;
parser.vagent:19–48); (b) `pos` **is** a real `std:goal` export
(`vortex_stdlib.cpp:5687`, alongside `scan`/`subject` at 5633/5660), which §2 itself states
correctly at lines 95–96 — an internal contradiction that could mislead the P2 import-trim.
`move`/`match`/`tab`/`many`/`upto`/`any`/`find` are correctly "builtin-only" (in `kBuiltins`,
`compiler.cpp:307–318`, absent from `exportSymbol`).

**Fix:** Say the unused imports are `move`/`match`/`find`/`pos`/`subject` (builtin-or-export
names never referenced); drop `pos` from the not-exports list.

### 4. (§3 lines 134–137) "Seven copies" of the scanner shape names only six defs

**Problem:** The count is right but the enumeration isn't: the seventh occurrence is the
inline `let sp := rest ? (tab(many(" \t\n\u{0d}")) | "")` at `parser.vagent:48` inside
`skip_whitespace` — the exact site Round 1 flagged as missed. It is arguably covered by the
adjacent "two divergent whitespace-skip algorithms" sentence, but an implementer counting
the named defs gets six and may not realise the inline scan is in-scope for the WS1 collapse.
Related off-by-ones in §5: `next_token_kind`/`next_token_text` are "26+10" branches but have
~27/~11 top-level arms (`lexer.vagent:65–174`); `operator_precedence` "Int 1–13" describes
the canonical target while the current table is compressed 1–8 (`parser.vagent:90–107` vs
`agent-language.md:1387–1401`).

**Fix:** Name `parser.vagent:48` as the seventh site (or say "six defs + one inline"); relax
the §5 counts to `~` or recount.

### 5. (§6a line 311; §5 line 275) Two small overstatements/unprobed paths

**Problem:** (a) "the `if cond then true else false` wrapper is the *only* way these `def`s
produce a `Bool`" is too broad — `match` arms yielding `true`/`false` literals produce `Bool`
(the plan's own `is_keyword`→`match` conversion, §5 line 264), as do `and`/`or`/`bool_not`;
the claim is only airtight for *scan-derived* checks where no scrutinee value exists to
match. (b) The `Map`-hoisted-to-agent-`var` path offered for `operator_precedence` has no P0
probe — P0 covers `match`-in-member-def, `Map`-*mutation*-in-member-def, and the `in_class`
call, but not a `Map` literal in agent-`var` init position; if that option is taken it is
unverified. (Optional, from R1's verified notes: a post-probe
`choiceDepth()==0 && outstandingMarks()==0` assertion — the `MeshActorRuntime::checkpointView`
quiescence contract — would prove the new idioms leave no trail residue.)

**Fix:** Qualify §6a to scan/comparison-derived classifiers; either add a
`Map`-literal-in-`var`-init probe to P0 or mark the hoist path "unprobed — prefer `match`".

VERDICT: CONVERGED
