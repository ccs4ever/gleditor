# Round 1 critique: Programming Language Design & Ergonomics Expert (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root. Tally: 1 BLOCKING, 5 MAJOR, 5 MINOR.

Verified correct and worth saying up front: the plan's core semantic claims check out — comparisons
yield operand types (`checker.cpp:2424–2439`), `and`/`or` are strict eager Bool ops
(`checker.cpp:2457–2465`), `&`/`|` are goal choice-point operators (`compiler.cpp:2994–3071`),
`match`/`Map` are implemented but unused in stdlib, `byte_at` is deliberately 0-based
(`compiler.cpp:4151–4171`), the opcode table really is 57-vs-68 (`emitter.vagent` vs
`vortex_vm.hpp:28–143`), `predicate` is top-level-only with no body (`parser.cpp:910–921`), `holds`
is maintain-only (`checker.cpp:3512–3527`), and member defs do compile and execute when called from
`on` clauses (`VagentExecutorTest.R1AccessorsViaMemberDefs`,
`tests/xuzz/vagent_executor_test.cpp:5507`), so the P0 probes are feasible. The `?`-scan treatment
correctly removes only the Bool-wrapper idiom, not the operator. WS4a's refusal to BDI-ify pure
classifiers is right, and WS4b's deferral to the rank-based belief substrate is honest — the spec's
own `holds believes battery(?level) from self & level > floor`
(`design/vagent-agent-language.md:803`) shows the target idiom needs stores that don't exist.

## BLOCKING

### 1. (§4 Track B, lines 176–192) `byte_at(c,0)?` fails on `none`; `== none` arm unreachable

**Problem:** The plan's flagship Track B sketch unwraps `byte_at` with the postfix soft-unwrap `?`
and then tests `code == none`. Soft unwrap does the opposite of what the comment claims: on `none`
it *fails the goal* (`#Fail`/backtrack); it does not bind `none` to `code`. Two consequences: (a) on
empty/out-of-range input the `let` initializer fails, the whole `def` fails — the exact "false is
really goal-failed" accident §4 itself criticizes at lines 156–159, reintroduced inside the
`def … : Bool` classifiers §6a says must return real `false`; (b) `SoftUnwrap` returns the Opt's
payload type, so `code` is `Int` and `code == none` compares `Int` to `absent` — the sketch likely
fails the plan's own checker-clean gate outright.

**Evidence:**

- Plan: `let code := byte_at(c, 0)?        // soft-unwrap; none on empty → else arm` then
  `if code == none then false` (lines 183–184). There is no "else arm": `let` has no else for
  unwraps, and soft unwrap emits `#Fail` on `none`.
- `apps/common/xanadu/vagent/ast.hpp:104–106`: "`expr?` is the goal-directed soft unwrap (none emits
  #Fail/backtrack) and `expr!` the assertive hard unwrap (none raises ContractViolation)."
- `apps/common/xanadu/vagent/checker.cpp:2353–2363`: `SoftUnwrap` — "`Opt<T>` yields `T`, `none`
  emits #Fail at run time", returns `value.arguments.front()` (`Int` for `byte_at`).
- `byte_at` returns `Opt<Int>` (`checker.cpp:1082–1083`); on `""` the VM `ByteAt` op fails → `none`.
- The established Opt idiom is compare-then-unwrap: executor tests use `while vr != none do` on
  `Opt<Cell>` (`tests/xuzz/vagent_executor_test.cpp:5546`), and `??`/`?.`/`unwrap()` exist
  (`checker.cpp:1575,1598–1603`).

**Fix:** Keep the `Opt<Int>` un-unwrapped and dispatch on `none` explicitly. Minimal corrected
sketch (nested-if style preserved):

```vagent
def is_digit(c: Str): Bool {
  let code := byte_at(c, 0)
  if code == none then false
  else if code! >= 48 & code! <= 57 then true
  else false
}
```

`code == none` is the landed Opt test; `code!` is safe because the `none` arm already returned
`false`; `&` (not `and`) conjoins the two operand-typed comparisons — `and` would reject the
`Int`-typed operands (`checker.cpp:2457–2465`). Equally valid:
`match byte_at(c, 0) with { none => false, Some(n) => if n >= 48 & n <= 57 then true else false }` —
`Some(n)` payload binding is implemented (`checker.cpp:2168–2182`) and `Opt` exhaustiveness needs
exactly `none`+`Some` (`checker.cpp:2780–2799`) — or `let code := byte_at(c, 0) ?? -1` with plain
range checks (`-1` outside every byte range; prefer the explicit `none` forms to avoid the magic
value). Update the plan text and the §8 P0 probe expectation accordingly: the probe should assert
`is_digit("")` returns `false`, not goal-failure.

## MAJOR

### 1. (§6, lines 296–297) `or` cannot replace `|` in `is_keyword` — the comparisons are not `Bool`

**Problem:** "a `match`/`or`/set form is the Tier-2-clean version" lists `or` as an option for
`is_keyword`'s 30-way `w == "…" | …` chain. Each `w == "agent"` yields `Str` (operand type), and
`or` requires `Bool` operands — `w == "agent" or w == "on"` is a `TypeMismatch`, full stop. This
also contradicts the plan's own §6a: you cannot get `Bool` operands for `or` without the very
`if … then true else false` wrapper §6a calls required. An implementer picking the `or` option
builds something that does not check.

**Evidence:** Plan line 297; `apps/common/xanadu/vagent/stdlib/lexer.vagent:54–59` (the `|` chain
yields `Str`-typed comparisons); `checker.cpp:2457–2465` (`'and'/'or' require Bool operands` —
confirmed by probe: `TypeMismatch`); `compiler.cpp:639–640` comment and `boolGate`
(`compiler.cpp:641–646`) show only `Bool` operands get the truthiness gate — `Str` operands pass
through as goal values, which is why the current `|` chain "works" by failure semantics.

**Fix:** Strike `or` from the suggestion. The correct replacements, in order of idiom:

- `match w with { "agent" => true, "on" => true, …, _ => false }` — literal patterns lower to an
  `Eq`/`Branch` chain with **no choice points**
  (`VAgentCompilerTest.MatchLowersToEqBranchChainWithoutChoicePoints`,
  `tests/xuzz/vagent_compiler_test.cpp:1394`), strictly better than 29 `Choice` ops. The `_`
  wildcard arm is mandatory — a `Str` scrutinee is non-exhaustive without it
  (`checker.cpp:2800–2803`).
- A `Map<Str,Bool>` (or `Map<Str,Int>`) literal + `.has(w)`/`.contains(w)` → `Bool`
  (`checker.cpp:1577–1586`), or `m[w] ?? false` on `Map<Str,Bool>` — the WS3 "set" form, and the
  better long-term shape since the table is data, not control flow.
- Keep `|` and document the choice-point cost — it is goal-correct today.

### 2. (§3.3, lines 124–127) Dead-code analysis is one level deep; labels wrong

**Problem:** The plan marks `is_ident_start`/`is_digit` "used" and deletes their only callers
(`next_token_kind`, `next_token_text`, `skip_whitespace_and_comments`), which makes them dead by the
plan's own criterion. It also claims "*every* def in parser.vagent have no callers" — false:
`is_binary_operator` calls `operator_precedence` (`parser.vagent:109–111`); that caller is itself
dead, so `operator_precedence` is only *transitively* dead, but the blanket sentence is inaccurate
as written. Deeper still: with no `on` clauses in any scaffold agent and member defs unreachable
outside agent scope (plan §1; `MemberDefCallRefusesOutsideAgentScope`,
`tests/xuzz/vagent_lineage_test.cpp:1379`), **every** def in the 11 modules is dead until 5.2 —
"used" can only mean "kept as the canonical vocabulary record," a distinction the plan never states.

**Evidence:** `lexer.vagent:73–76` (`next_token_kind` calls `is_ident_start`, `is_digit`,
`scan_ident`, `is_keyword`), `:145–148` (`next_token_text` same), `:182–183`
(`skip_whitespace_and_comments` calls `is_whitespace`); plan's own delete list at lines 124–126;
`parser.vagent:109–111`. Call edges: `is_expr`→`is_literal` (`ast.vagent:15`) is the plan's cited
"proven sharing" — also intra-agent only.

**Fix:** State the liveness rule explicitly: a def survives iff reachable from a kept canonical def
or an `on` clause (none exist). Recompute the delete set transitively — after removing
`next_token_*`/`skip_whitespace_and_comments`, lexer retains `is_whitespace`…`is_hex_digit`,
`scan_*`, `is_keyword` only if WS1.4 deliberately keeps them as the vocabulary record; say which.
For parser.vagent, name the actual dead set and note `operator_precedence`'s sole caller
(`is_binary_operator`) is itself dead — or keep the precedence table as canonical per WS3 and say
so. The "canonical vocabulary" appendix (WS1.4) should record keep/delete decisions per def, not
just char sets.

### 3. (§5 lines 220–222, §7) Opcode-table unknown-key behavior unspecified

**Problem:** The plan flags `opcode_kind`'s "unknown→`0`=`#ADD`" collision and
`emit_binary_opcode`'s `else "#ADD"` but never says what the *corrected* behavior is. Every `match`
conversion needs a wildcard arm for `Str`/`Int` scrutinees (`checker.cpp:2800–2803`), and the arm's
meaning is a real semantic choice the plan leaves open: `_ => fail` (goal failure — honest,
Vicon-consistent, no sentinel), `Opt<Int>`/`Opt<Str>` returns with caller unwrap (the `m[k]`
precedent, `checker.cpp:2516–2519`), or a documented sentinel (`-1`/`""` — the same smell AGENTS.md
bans in C++ APIs). "Regenerate from the enum or mark the table generated" doesn't answer it. Also
`emit_binary_opcode`'s `"&&"`/`"||"` arms are dead — the real lexer has no such tokens.

**Evidence:** `apps/common/xanadu/vagent/stdlib/emitter.vagent:18–77,79–138,140–157`; live enum
`apps/common/xanadu/vortex/vortex_vm.hpp:28–143` — 68 ops (`kLastOpcodeKind = ScanSubject`, `:146`);
the emitter's 57 cover `Add`..`RunResume` = 0..56 and miss `ScanPush`..`ScanSubject` = 57..67;
`fail` is a first-class expression (`parser.cpp:1683` → `ExprKind::Fail`).

**Fix:** Specify per function. Recommend `opcode_kind(name): Int` →
`match name with { …, _ => fail }` — an unknown opcode name is a compile-time bug that must never
silently emit `#ADD`; `opcode_name(kind): Str` likewise `_ => fail` (or `Opt<Str>` if a total
function is genuinely needed — say which callers need it). Delete the dead `"&&"`/`"||"` arms in
`emit_binary_opcode`. State the table is generated from `OpcodeKind` and add the 11 missing `Scan*`
entries to the canonical vocabulary appendix.

### 4. (§5 tables, §7) The stale-vocabulary survey is incomplete and partly lexical-only

**Problem:** §7 calls these "correctness bugs surfaced by the survey," implying exhaustiveness, but
the survey misses files and misses *semantic* divergence, not just wrong tag strings:

- `expand.vagent` appears in no table. `can_peel_splice` (`expand.vagent:52–56`) tests `"paren"` —
  not an R1 kind (`r1_ast.hpp:13–115`; parenthesized expressions mint no node) — an always-false
  stale tag of exactly the class §7 fixes elsewhere. `parse_path_head` (`expand.vagent:31–39`) is a
  clean `match` candidate (5 literal arms + identity wildcard) omitted from the §5 table.
- `fragment.vagent` is unexamined: `is_pure_descriptor`/`is_closed_descriptor` (`:21–27`) are
  `Int`→`Bool` wrappers; `validate_descriptor_invariants` (`:51–62`) is an if-chain;
  `build_and_register` (`:64–81`) is an `Opt` flow worth a §6 look.
- `decls.vagent`'s `is_callable_decl`/`is_structural_decl`/`is_event_decl` (`:60–80`) are omitted
  from the match-candidate table (only `decl_disposition` is listed, under `Map`).
- `classify_decl_kind` emits `"decl.module"` and `"decl.import"` (`parser.vagent:146–147`) — neither
  exists in `kR1AstKinds`; the real structural tags are `"program"`/`"import"`
  (`r1_ast.hpp:109–110`). The plan flags only `"decl.method"`.
- `checker.vagent`'s `infer_binary_type`/`infer_unary_type` model wrong *semantics*, not just vocab:
  comparisons → `"Bool"` (`checker.vagent:112–114`) contradicts the real operand-type result
  (`checker.cpp:2424–2439`); `not` → `"Bool"` (`:127–129`) vs real goal-negation → `Unit`;
  `is_bitwise_op` lists goal `&`/`|` as `Int` bitwise plus nonexistent `^`/`<<`/`>>`
  (`:65–72,115–120`) — real `&`/`|` yield the right operand's type under goal sequencing
  (`compiler.cpp:2994–3071`). Converting these classifiers to `match` while keeping the wrong result
  types bakes the error into the "canonical" tables.

**Evidence:** citations above; `kR1AstKinds` full list `r1_ast.hpp:13–115`.

**Fix:** Extend the §5/§7 tables to all 13 modules (compiler.vagent/coordinator.vagent can be listed
as "surveyed — live modules, no scaffold patterns" if true). The canonical-vocabulary appendix must
record the *real* checker semantics — operand-typed comparisons, `Unit`-yielding `not`, goal
`&`/`|`, the 91-tag kind list, the 24-name meta-reserved list — generated from
`r1_ast.hpp`/`checker.cpp`, not hand-copied from the scaffold's invented model.

### 5. (§2, lines 50–52) Guard leniency misstated — match-arm `where` is strictest

**Problem:** "Conditions (`if`/`while`/`where`) are lenient — any produced value drives truthiness"
flattens three different rules into one. Decl-level `where`/`when`/`holds`/`succeed when`/
`drop when` guards and handler/plan/await guards *are* lenient (`allowBareBool=true`, and
`emitWrapped` applies `boolGate` to Bool condition fragments, `compiler.cpp:3799–3806`), but
**match-arm `where` guards are the strictest position in the language**: the checker rejects a bare
`Bool` there, and the compiler then requires the guard to be *syntactically* a single `l cmp r`
comparison — `where n >= 48 & n <= 57` or `where flag` are refused with "a match guard must be an
explicit comparison" (`compiler.cpp:1292–1307`), and the node is force-typed `Bool`. Contract
conditions sit between: checker-strict on bare `Bool` but not comparison-shaped. Since WS3's
mechanism is `match`, an implementer reaching for a guarded arm — the natural shape for range
dispatch — hits refusals the plan implicitly said were legal.

**Evidence:** `checker.cpp:1815–1833` (`condition()` — `!allowBareBool` rejection at `:1827–1831`);
checker call sites: strict `:2743` (match arm guard, default `false`) and `:3662` (contract);
lenient `:2888` (if), `:2908` (while), `:3100` (await guard), `:3312` (goal clauses),
`:3573`/`:3598` (plan guard/arm guard), `:3620` (handler `on … where`). Compiler side:
`compiler.cpp:1292–1307` — match guard must be `ExprKind::Binary` + `comparison(guard.text)` + 2
children, else `refuse(…, "a match guard must be an explicit comparison")`, then
`types_[&guard] = Scalar::Bool`; guard lowering at `:3422–3429`. Note the in-code comment at
`checker.cpp:1821–1826` still says "decl-level conditions … still require the explicit comparison" —
stale relative to its own call sites; the plan should not inherit that reading.

**Fix:** Replace the bullet with the three-tier rule: "(a) expression-level conditions (`if`/`while`
tests, `not`/`&`/`|` operands) and declaration `where`/`when`/`holds`/ `succeed when`/`drop when`
guards are lenient — a bare `Bool` routes through the truthiness gate (`compiler.cpp:641–646`,
`:3799–3806`). (b) Contract conditions reject a bare `Bool` — write `== true`/`== false`. (c)
Match-arm `where` guards are strictest: the guard must be one `operand cmp operand` comparison — no
`&`/`|`/`and`/`or`, no calls as the guard itself (calls are fine as operands); compound conditions
need nested `match` or an `if` in the arm body." Cite the sites above.

## MINOR

### 1. (§2, §7) Factual counts in "verified" claims are wrong

- "100 canonical tags, `r1_ast.hpp:13–115`" → the array holds **91** tags (count lines 15–114).
- "`is_meta_reserved` is missing 6 of the 22 real `std:meta` reserved names" →
  `isStdMetaReservedName` (`checker.cpp:147–157`) lists **24** names; `checker.vagent:21–38` has 15
  entries including two non-members (`reify`, `validate` — callables/special forms, not reserved
  identifiers) and misses 11 (`run`, `value_of`, `grab_of`, `step_of`, `values_of`, `set_values`,
  `set_var`, `link_of`, `links_of`, `set_link`, `append_link`).
- "`is_keyword` 25 `|`-disjuncts" → 30 comparisons / 29 `|` operators (`lexer.vagent:54–59`), i.e.
  ~29 `Choice` cells, not 25.
- "A `Bool` value is produced only by `if … then true else false`, a `def … : Bool` return, a
  `match` arm, or `predicate`/`goal` succeed-fail" (line 47) omits `and`/`or`, `bool_not`,
  `map.has`/`contains`, `== true` comparisons, and `holds believes` — say "typically produced by" or
  enumerate.

**Fix:** Correct the counts; for the vocabulary appendix, generate the reserved-name and kind lists
from `checker.cpp:147–157` and `r1_ast.hpp:13–115` rather than asserting numbers.

### 2. (§4/§5) `operator_precedence` target is underspecified

The plan says "correct the table and mark it canonical" / "`Map<Str,Int>`" but not *which* table:
spec §8.4's 13 levels (`design/vagent-agent-language.md:1387–1401`, `?` at level 2) or this helper's
8-level climbing subset. Also `<-` is missing entirely — `is_binary_operator("<-")` →
`operator_precedence` → `0` → `false` (`parser.vagent:109–111`), so reversible assignment isn't even
recognized as a binary op by the scaffold model. The `m[op] ?? 0` mechanics (plan line 235) are
correct — `m[op]` yields `Opt<Int>`, `?? 0` preserves `else 0`. **Fix:** pin the exact
productions/values in the canonical appendix (recommend mirroring §8.4's levels so the scaffold
models the real grammar, with a comment that unary/`?.`/postfix ops sit outside the binary climbing
table).

### 3. (§2 lines 62–67, §7) `import std:goal` characterization is half-wrong

"several imported names are unused and several used names aren't exports" — the used names
(`tab`/`many`/`upto`/`any`) *are* inside the fabricated gate surface (`checker.cpp:1114–1124`); the
real defects are the unused imports (`move`, `match`, `pos` — `lexer.vagent:4`, `parser.vagent:5`)
and that **no `std:goal.vagent` module exists** — these are checker-hardcoded builtins gated by the
import, not module exports. Also note `match` as an import symbol sits awkwardly next to the `match`
keyword. **Fix:** reword to "imports three unused symbols and gates checker-fabricated builtins; no
`std:goal` module exists to export them — trim to `(tab, many, upto, any)` or document the gate
requirement."

### 4. (§4 Track B, §2) Two `byte_at`/scan precisions worth one line each

- `byte_at` is deliberately **0-based** at source level while VAgent collections are 1-based — the
  lowering clamps and shifts (`compiler.cpp:4151–4171`). Say so explicitly so nobody "fixes" it to
  1-based; `str_slice` is likewise 0-based end-exclusive (`checker.cpp:1084–1085`).
- `byte_at`/`ScanAny` operate on **bytes** (`vortex_vm.cpp:1504–1506` indexes `subj[offset]`
  directly) — fine for the ASCII classes in scope, worth a comment before anyone points the helpers
  at UTF-8 input.
- WS4b's target idioms exist but are unnamed: `for believes Term do …`, `believes Term [from A]`,
  `findall(template, term)` (`parser.cpp:1584–1628`), and spec-level `holds believes …`
  (`design/vagent-agent-language.md:803`). Name them so the deferred work has a concrete target;
  `findall` is currently unmentioned anywhere in the plan.

### 5. (§5) Match-exhaustiveness nuance and live-module coverage

Guarded arms do **not** count toward exhaustiveness (`checker.cpp:2742–2747`) — a `match` whose last
arm is `where`-guarded still needs an unguarded wildcard/variable arm for non-`Bool`/`Opt`
scrutinees (`:2800–2803`). Relevant if any conversion reaches for guards (see MAJOR 5). Separately,
`compiler.vagent` and `coordinator.vagent` — the only live modules — get no survey note; state that
they were checked and need no changes (or why they're excluded) so the "13 modules" scope claim is
auditable.

VERDICT: NOT CONVERGED
