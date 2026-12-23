# Round 1 critique: Technical Writer (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root. Tally: 0 BLOCKING, 5 MAJOR, 6 MINOR.

## BLOCKING

(none)

## MAJOR

### 1. (§3 WS1.3, lines 124–127) "Delete every def in parser.vagent" contradicts WS3/§7/P2–P4, which convert, mirror and dedup those same defs

**Problem:** WS1.3 orders deletion of "every def in parser.vagent", but three later sections assume
those defs survive to be converted, mirrored and deduplicated. The plan gives contradictory
instructions for the same code, and the "have no callers" justification is literally false. The
dead-code criterion is also applied non-transitively: deleting
`next_token_kind`/`next_token_text`/`skip_whitespace_and_comments` orphans five lexer defs the plan
keeps, and the plan never says whether retained caller-less defs are "reserved".

**Evidence:** Plan line 124–127: "`is_newline`, `is_ident_part`, `is_hex_digit`, `scan_hex_digits`,
`next_token_kind`, `next_token_text`, `skip_whitespace_and_comments` (lexer) and *every* def in
parser.vagent have no callers." But `operator_precedence` has a caller — `is_binary_operator` calls
it at `apps/common/xanadu/vagent/stdlib/parser.vagent:110`
(`if operator_precedence(op) > 0 then true else false`). Meanwhile: the WS3 table (plan lines
226–229) lists `classify_statement_kind`/`classify_decl_kind` (parser:124–151),
`is_decl_keyword`/`is_stmt_keyword`/`is_unary_operator`/`is_binary_operator` (parser:57–118) as
`match` candidates and `operator_precedence` (parser:90–107) as a `Map` candidate; §7 (plan lines
311–312) orders the `?`=8 fix "while touching each file"; P2 (line 327) converts
"`operator_precedence`, `classify_*` … → `match`/`Map`"; P3 (line 328) has "parser.vagent mirrors
lexer canonical tables"; P4 (line 329) has "parser.vagent dedup against lexer canonical sets". On
the lexer side, after the WS1.3 deletions, `is_whitespace` (only caller
`skip_whitespace_and_comments`, lexer.vagent:182), `is_ident_start` (lexer.vagent:73,145),
`is_digit` (lexer.vagent:76,147), `scan_ident` (lexer.vagent:74,146), `scan_digits`
(lexer.vagent:148) and `is_keyword` (lexer.vagent:75) all lose their only callers — yet the plan
retains them for WS1/WS2/WS3 without marking them `// reserved`, which its own sentence ("remove it
or mark it `// reserved` deliberately") requires.

**Fix:** Define "dead" precisely (direct vs transitive) and split WS1.3 into two lists: (a) defs
deleted outright — the lexer list plus parser.vagent's scanner duplicates (`is_space`, `is_digit`,
`is_alpha`, `scan_whitespace`, `scan_identifier`, `scan_digits`, `skip_whitespace`); (b)
parser.vagent defs that survive for WS3 (`operator_precedence`, `is_decl_keyword`,
`is_stmt_keyword`, `is_unary_operator`, `is_binary_operator`, `classify_*`, `record_parsed_*`,
`reset`). State explicitly that retained defs with no live callers are the canonical vocabulary and
mark them `// reserved`, or delete them too. Reconcile P4's "parser.vagent dedup" wording with
whatever survives.

### 2. (§4 WS2 Track B, lines 180–188) The `byte_at` sketch contradicts the plan's own language facts and fails its checker-clean gate

**Problem:** The worked `is_digit` example misdescribes postfix `?` and produces a type error.
`byte_at(c, 0)?` is `ExprKind::SoftUnwrap`: `Opt<T>` yields `T`, and `none` emits `#Fail` — it does
not yield `none` to an "else arm". On an empty string the `let` init fails and the whole `def`
fails; the `if code == none` arm is unreachable *and* ill-typed, because post-unwrap `code` is
`Int`, and `Int == none` (`<none>`/`absent`) is a `TypeMismatch` under the comparison rules the plan
itself cites. As written the sketch cannot pass the plan's own "`diagnostics()` clean" verification.

**Evidence:** Plan lines 183–186:
`let code := byte_at(c, 0)? // soft-unwrap; none on empty → else arm` then
`if code == none then false`. Actual semantics: `apps/common/xanadu/vagent/ parser.cpp:1302–1314` —
postfix `?` makes `ExprKind::SoftUnwrap`, "goal-directed: `none?` emits #Fail and backtracks";
`apps/common/xanadu/vagent/checker.cpp:2353–2363` — SoftUnwrap returns the `Opt` element type and
"`none` emits #Fail at run time"; `checker.cpp:2279–2280` + `:76` — the `none` literal types as
`absent` (`<none>`); `checker.cpp:2424–2439` + `:768–774` — `code == none` runs
`expectType(<none>, Int)` → `subtype("<none>","Int")` is false → `TypeMismatch`.
(`byte_at(Str,Int)→Opt<Int>` itself is correctly cited at `checker.cpp:1082`.)

**Fix:** Drop the `?`-unwrap-plus-`== none` shape. Minimal conforming sketch:

```vagent
def is_digit(c: Str): Bool {
  let code := byte_at(c, 0)?        // none → #Fail → def fails (goal-false)
  if code >= 48 then if code <= 57 then true else false
  else false
}
```

— empty input fails the def, which is the goal-predicate semantics §6a describes; or keep
`code: Opt<Int>` un-unwrapped and use `match … with { none => false, ?v => … }` / `??`-style
handling if a non-failing `false` is wanted. Fix the comment: soft-unwrap *propagates* failure, it
does not route to an else arm.

### 3. (§4 WS2 Track A, lines 165–174) "Failure still propagates as goal-failure" contradicts the shown idiom, §6a, and defect #2

**Problem:** Track A claims the minimal idiom `if c ? any(SET) then true else false` keeps "failure
… as goal-failure, which is the *intended* semantics — document that these defs are goal predicates,
not pure functions." But under that exact idiom the scan's failure is caught by the `if`'s else arm
and the def *returns `false`* — failure does not propagate out of the def. This contradicts §6a's
own correct description ("the goal-failure *is* the false"), and contradicts WS2 defect #2, which
lists "the whole `def` fails rather than yielding `false`" as a *defect being removed* — i.e.,
yielding `false` is the desired outcome, not "intended" failure-propagation.

**Evidence:** Plan line 173–174 vs plan lines 273–274 ("(the goal-failure *is* the false)") and
lines 156–159 (defect #2). Mechanism: `apps/common/xanadu/vagent/compiler.cpp:3249–3271` —
`ExprKind::If` binds the `Choice`'s failure continuation to the else arm (`onFalse`); the condition
is emitted with `cut(depth, onTrue)` as its success continuation, so a failing condition (including
a failed `?`-scan) lands in `else` → `false`.

**Fix:** Rewrite the Track A closing sentence to match §6a: the `?` still works by produce-or-fail
internally, but the `if … else` converts no-match into a `false` result; these defs are
Bool-returning predicates whose scan failure is absorbed — document the residual choice-point cost,
not "goal predicates, not pure functions."

### 4. (§5 WS3, lines 216–229) The dispatch inventory is incomplete: same-shaped literal dispatches are omitted, including a third opcode mapping

**Problem:** WS3 presents its tables as the dispatch inventory ("Every dispatch below is currently
`if/else if`"), yet omits defs of exactly the listed shapes — most notably decls.vagent's five
`is_*_decl` classifiers, emitter.vagent's `emit_unary_opcode` (the unary twin of listed
`emit_binary_opcode`), `is_jump_opcode`/`is_terminal_opcode`, the `emit_*` defs that bypass
`opcode_kind` with magic opcode integers, and expand.vagent's path/kind dispatch.
`emit_binary_opcode`'s own rows are also wrong in a way §7's "stale vocab" sweep should catch but
doesn't name.

**Evidence:** Omitted but in-scope: `decls.vagent:60–96` — `is_callable_decl`, `is_structural_decl`,
`is_event_decl`, `is_modular_decl`, `is_state_decl` (~18 kind→Bool branches, same shape as the
listed ast classifiers); `emitter.vagent:159–174` — `emit_unary_opcode`, `is_jump_opcode`,
`is_terminal_opcode`; `emitter.vagent:224–258` — `emit_resolve_param` (`emit_instruction(29, …)`),
`emit_scan_success_cut` (`50`), `emit_epilogue_and_return` (`19`,`25`), `emit_branch` (`23`),
`emit_jump` (`22`), `emit_member_find` (`53`), `emit_member_set` (`54`) hardcode opcode ints
*correct today* but forming a third name↔int mapping beside `opcode_kind`/`opcode_name` — precisely
the "parallel stringly copies" hazard the harmonization plan's §6.5 residual names;
`expand.vagent:12–56` — `is_static_node`/`is_splice_node`/`is_cells_node`/`parse_path_head` (5-way
literal dispatch)/ `can_peel_splice`. Also `emitter.vagent:152–155` maps `"&"→"#AND"`, `"|"→"#OR"`,
`"&&"→"#AND"`, `"||"→"#OR"` — but `&`/`|` are Tier-3 goal ops (plan §2; `compiler.cpp:3055`),
`&&`/`||` are not VAgent operators at all (`parser.cpp:60–99` `binaryOperator`), and surface
`and`/`or` lower to `#BOOL_AND`/`#BOOL_OR` host calls (`compiler.cpp:3129–3137`).

**Fix:** Either extend the WS3 tables to cover these defs or state explicitly which dispatch shapes
are out of scope and why. Add the `emit_*` magic-int defs to §7's emitter-staleness item (route them
through `opcode_kind`/the generated table); correct or delete the `&`/`|`/`&&`/`||` rows of
`emit_binary_opcode` in the same pass.

### 5. (§3 WS1.1, lines 105–115) The "post-WS2" `in_class` sketch contradicts WS2 Track B; the end-state composition is unspecified

**Problem:** WS1.1's target sketch shows `is_digit(c) { in_class(c, "0123456789") }` and labels
`in_class` "the only `?`-scan, once" — i.e., `in_class` retains a `?`-scan. WS2 Track B then makes
`is_digit` a `byte_at` Int-range test with "no scan machinery, no choice point," and every stdlib
char class is range-expressible, so under Track B `in_class` has no predicate callers at all.
`in_class`'s body is `{ … }` — the plan never says whether it keeps `c ? any(set)` or is implemented
via `byte_at` + a set-membership walk — and P1 (line 326) schedules "`byte_at` char-code predicates
\+ the `in_class`/`scan_class` helper collapse (WS1 shape)" in lexer.vagent simultaneously. Two
workstreams specify different bodies for the same defs with no stated resolution.

**Evidence:** Plan lines 107–113 (sketch + "the only `?`-scan, once") vs plan lines 176–192
("char-class membership moves off `?` entirely onto `byte_at` codes, for the classes that are
range-expressible … `is_digit` becomes a pure `Int` range test") and line 191–192 ("it is more
verbose per-class, which is exactly why WS1's single-helper collapse matters" — which only makes
sense if `in_class` *is* the Track-B vehicle, a reading the sketch's `?`-scan comment denies).

**Fix:** State the final composition in one place, e.g.: "`in_class(c, set)` is implemented once via
`byte_at(c,0)?` + a membership scan over `set`'s bytes — no `?`-scan — and every `is_*` wraps it;
`scan_class(src, set)` keeps the Track-A `src ? (tab(many(set)) | "")` shape." Then fix the sketch
comment ("the only char-class test, once" — there is no remaining `?`-scan in the predicate path)
and align P1's wording.

## MINOR

### 1. (§3/§5/§6/§7) Evidence counts don't match the cited code

**Problem:** Several asserted counts are wrong; the standing "argued, not asserted" rule needs the
evidence column to be exact.

**Evidence:**

- `is_keyword` has **30** `w == "…"` disjuncts (`lexer.vagent:53–63`, counted), not "25
  `|`-disjuncts" as claimed at plan lines 119, 227 and "spins 25 choice points" at line 296.
- `kR1AstKinds` has **91** entries (`r1_ast.hpp:13–115`, counted), not "100 canonical tags" (plan
  line 307).
- `isStdMetaReservedName` lists **24** names (`checker.cpp:147–157`); `checker.vagent`'s
  `is_meta_reserved` has 15 entries of which `reify`/`validate` are not in that reserved list (they
  are `kVerbs`/special forms, `decls.cpp:331–332`, `checker.cpp:1441–1442`). The file misses **11**
  of the 24, not "6 of the 22" (plan lines 309–310).
- "Seven copies of the scanner shape" (plan line 96) names only six defs; the seventh occurrence is
  the inline `rest ? (tab(many(" \t\n\u{0d}")) | "")` at `parser.vagent:48` inside `skip_whitespace`
  — unnamed there and separately counted as a "divergent whitespace-skip algorithm."
- `classify_decl_kind` has 11 keyword branches, not 10 — "10+10" (plan line 226) should be "10+11"
  (`parser.vagent:124–151`).
- "three disjoint keyword vocabularies" (plan line 118–119): they overlap —
  `{agent,on,plan,def,import}` is shared by `is_keyword` and `is_decl_keyword`,
  `{let,var,return,fail}` by `is_keyword` and `is_stmt_keyword`.

**Fix:** Recount and correct each figure (30, 91, 24/missing-11-of-24-or-name-the-real-set,
six-plus-one-inline, 10+11, "overlapping" not "disjoint").

### 2. (§5 WS3 table, line 227) Malformed table cell: `25 \` | \`-disjuncts\`

**Problem:** The `is_keyword` row's "branches"/"dispatches on" cells were meant to carry "25
`|`-disjuncts"-style text, but the `|` inside the code span is a bare cell separator and the
backticks were escaped (``` \``), so the row renders as two mangled cells ("25  ```" and
"\`-disjuncts") instead of the intended content. The row still has five cells so the columns
survive, but the text is broken.

**Evidence:** Raw line 227 contains `| 25 \` |
\`-disjuncts`— backslash-backtick, space, bare`|`, space, backslash-backtick. In GFM tables a literal pipe must be `|\`
even inside code spans.

**Fix:** Write the cell as `` `\|`-disjuncts `` or reword to "pipe-disjuncts"; also fix the count
per MINOR-1 (30, not 25).

### 3. (§6a heading, line 266) MD013 line-length violation fails the `mdl` lint gate

**Problem:** The `### 6a.` heading is 103 characters; `.mdl_style.rb` sets MD013 to 100 for prose
(tables and code blocks exempt). `mdl` flags it — a blocking CI lint failure for the document as
committed.

**Evidence:** `mdl design/vagent-stdlib-refactoring-plan.md` → `MD013 Line length` at line 266.
(`mdformat --check` passes; only `mdl` objects.)

**Fix:** Shorten the heading below 100 chars, e.g. "### 6a. Pure classifiers stay `def … : Bool` —
the `if…then true else false` is required, not a smell" → "### 6a. Pure classifiers:
`if…then true else false` is required, not a smell".

### 4. (§7, lines 305–310) Stale-vocab attribution is wrong/incomplete for `decl.behavior_use`, the invented-tag list, and `is_bitwise_op`

**Problem:** `"decl.behavior_use"` is listed among *ast.vagent*'s invented tags but occurs only in
`decls.vagent:40,87`; ast.vagent uses `decl.behavior`, which is a real `kR1AstKinds` tag. The
invented-tag list is also incomplete — ast.vagent's `is_decl` omits eight real decl tags
(`decl.predicate`, `decl.question`, `decl.capacity`, `decl.answer`, `decl.uses`, `decl.install`,
`decl.behavioruse`, `decl.lifecycle`) and wrongly includes the structural tags `program`/`import`
plus invented `decl.param`. And the `is_bitwise_op` correction names only `^`/`<<`/`>>` as
nonexistent — but `&` and `|` in that def aren't bitwise either; per the plan's own §2 they are
Tier-3 goal choice-point ops, so the whole classifier is miscategorized, not just three entries.

**Evidence:** `grep behavior_use ast.vagent` → no match; `decls.vagent:40,87` → two matches;
`ast.vagent:47–64` vs `r1_ast.hpp:89–107` (19 real decl tags); `checker.vagent:65–72` lists
`&`,`|`,`^`,`<<`,`>>`; `parser.cpp:60–99` has no `^`/`<<`/`>>` and treats `&`/`|` as goal ops.

**Fix:** Move `"decl.behavior_use"` to the decls.vagent clause only; enumerate ast.vagent's full
divergence (missing real tags + invented `lit.cell`/`dot`/`scan`/`decl.method`/
`decl.param`/structural-tag leakage); restate the `is_bitwise_op` fix as "delete or empty — VAgent
has no bitwise operators; `&`/`|` are goal ops per §2."

### 5. (misc) Unanchored or ambiguous cross-references

**Problem:** Several citations can't be resolved to a unique target.

**Evidence:**

- Plan line 33: "(`is_decl(kind)` from an `on` clause; …)" — no stdlib `on` clause calls `is_decl`
  (ast.vagent has no `on` clauses and member defs can't be called cross-module). The proven
  sibling-call evidence is the test fixture at `tests/xuzz/vagent_executor_test.cpp:5061–5100`
  (agent `C`'s `is_decl` invoked from `isd := is_decl(kind)` inside `on Probe`). Cite the test.
- Plan line 247–248: "`…implementation-plan.md:1576–1580`" — the ellipsis suffix matches at least
  five design docs; it resolves to
  `design/vagent-harmonization-and-missing-features-implementation-plan.md:1576–1580` (verified: the
  "Done-condition: rank-based belief/intention stores" text is there). Name the file.
- Plan line 127: "(§6.5)" doesn't name its document — it resolves to the harmonization plan's §6.5
  ("Round-1 Critique Residuals", which does contain the "parallel stringly copies"/"dead parallel
  copies" text at lines ~1647, ~1671). Write
  `vagent-harmonization-and-missing-features-implementation-plan.md §6.5`.
- Plan line 200: "the r2 architect review" — two review projects contain `r2-architect.md`
  (`vagent-harmonization-review/`, `vagent-harmonized-plan-review/`); the `?`-precedence flag is
  verified at `design/projects/vagent-harmonization-review/r2-architect.md` (its stdlib survey names
  `parser.vagent:90-107` inverting spec §8.4). Name the project.
- Plan line 196: "Track-4C/5.x" doesn't say which plan's tracks — presumably the harmonization
  plan's Track 4C (`:1181`) / Phase 5; say so.
- Plan line 229: the `is_decl_keyword/…/is_binary_operator` row cites `parser:57–118`, which
  includes `operator_precedence` (parser.vagent:90–107) already listed as a `Map` candidate — the
  range should be `57–84` + `109–118`.

**Fix:** Resolve each to a unique `path:line` or `doc §x.y` citation.

### 6. (§2/§5/§6) Small factual and precision slips

**Problem:** A cluster of minor inaccuracies an implementer will trip on.

**Evidence:**

- Plan line 61: Map "Key domain is canonical scalars (`Str`/`Int`/`Bool`)" — `checker.cpp:2705`
  allows "`Str`, `Int`, `Bool` or `Cell`" keys; `Cell` is missing.
- Plan lines 47–48: "A `Bool` value is produced only by `if … then true else false`, a
  `def … : Bool` return, a `match` arm, or `predicate`/`goal` succeed-fail" — omits `and`/`or`
  (→`Bool`, `checker.cpp:2465`), `true`/`false` literals, `bool_not`, and `MicroVersion` comparisons
  (→`Bool`, `checker.cpp:2427`). "Only" is too strong.
- Plan lines 50–52: conditions are "lenient — any produced value drives truthiness (`boolGate`,
  `compiler.cpp:641`)" — `boolGate` covers only the Bool-typed non-comparison case; the actual
  leniency is `condition(…, allowBareBool=true)` (`checker.cpp:2888`, `:2908`, `:1815–1832`) plus
  the produce-or-fail `Choice` (`compiler.cpp:3262–3268`). For non-Bool conditions nothing evaluates
  "truthiness" — production itself is the test; the citation and wording are both imprecise.
- Plan line 56: "`match expr with { pat [where g] => body, … }`" — arm separators are `;` or newline
  only (`parser.cpp:1503` `separators()` accepts `Newline|Semicolon`), not commas.
- Plan line 112: sketch charset `"abc…XYZ_"` uses an ellipsis inside what §3.1 itself requires to be
  an exact string ("name the exact char sets"); write the full set or mark the elision.
- Plan lines 291–292: "`evaluate_precondition` … delete it, call the condition directly" — it has
  zero callers (`arbitration.vagent:81–83` is a dead identity); there is nothing to "call directly,"
  just delete.
- Verification baseline: no existing test asserts `diagnostics()`-clean for the 11 pass modules —
  `StdlibCompilerModulesCheckClean` covers only `compiler.vagent`/`coordinator.vagent`
  (`tests/xuzz/vagent_checker_test.cpp:2276–2288`) and `ParseAllStdlibModulesToR1Ast` is parse-only
  (`tests/xuzz/vagent_cognitive_test.cpp:73–104`). The plan's "checker-clean" gate presumes a
  baseline nobody has measured; P0 should sweep `diagnostics()` over all 13 files first (verified
  today: both existing tests pass —
  `./build/xuzz_test --gtest_filter='VAgentCognitiveTest.ParseAllStdlibModulesToR1Ast:VagentCheckerTest.StdlibCompilerModulesCheckClean'`).

**Fix:** Correct each item; for the baseline, add an explicit P0 step (or extend
`StdlibCompilerModulesCheckClean`'s file list) so pre-existing diagnostics aren't mistaken for
refactor regressions.

VERDICT: NOT CONVERGED
