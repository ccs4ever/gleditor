# VAgent Stdlib Refactoring — Implementation Plan

|           |                                                                                           |
| --------- | ----------------------------------------------------------------------------------------- |
| status    | implementation plan (draft for review)                                                    |
| companion | `design/vagent-self-hosting-migration.md`,                                                |
|           | `design/vagent-harmonization-and-missing-features-implementation-plan.md`,                |
|           | `design/vagent-agent-language.md`                                                         |
| scope     | `apps/common/xanadu/vagent/stdlib/*.vagent` — the 13 self-hosted pipeline/cognitive units |
| baseline  | worktree `metacircular-compiler`, post `ResolveIdentsPass` (`1ddc3a37`)                   |

______________________________________________________________________

## 1. Context & the one constraint that shapes everything

The stdlib is a **scaffold, not a running system**. Every pass/cognitive module (`lexer`, `parser`,
`ast`, `expand`, `resolve`, `checker`, `emitter`, `decls`, `fragment`, `mind`, `arbitration`) is an
`agent` decl containing only `var`s and member `def`s — **no `on` clauses anywhere**, so nothing can
ever fire them. Member `def`s are unreachable outside agent scope
(`VagentLineageTest.MemberDefCallRefusesOutsideAgentScope`) and `import` lines are capability gates
only — there is **no cross-module def dispatch** (the 5.2 residual). Only `compiler.vagent`
(`behavior StagedCompiler`) and `coordinator.vagent` are live/tested.

Two consequences:

1. **This refactor is pre-load-bearing cleanup.** Nothing executes these defs today, so changes are
   verified by *checker-clean + R1-parse*, not runtime behaviour — cheap to do, but also means a
   mistake won't be caught by a test until the modules become dispatchable. Every workstream below
   therefore ends at a **checker-clean gate**, and the risky idioms (`match`, `Map`, `?`, goal forms
   inside member `def`s) each get a small executable probe before being rolled out.
1. **"Dedup" cannot mean "extract a shared module."** There is no top-level callable `fn` and no
   cross-module member-def call. The only proven sharing is *sibling* member-def calls inside one
   agent (`is_decl(kind)` from an `on` clause; `is_expr`→`is_literal` inside `ast.vagent`). True
   sharing awaits the 5.2 residual — so WS1 dedups the *shape* within each agent and makes the
   cross-file *definitions* consistent, and records the canonical vocabulary a future shared
   `std:scan`/`std:chars` module would own.

______________________________________________________________________

## 2. What "good" `.vagent` looks like here (verified language facts)

These are the idioms the refactor converges on; each is confirmed against the
checker/compiler/tests, not assumed.

- **Comparisons are not `Bool`.** `==`/`!=`/`<`/`>`/`<=`/`>=` return the *operand* type
  (`Str==Str`→`Str`, `Int>=Int`→`Int`), not `Bool` (`checker.cpp:2424–2439`). A `Bool` value is
  produced only by `if … then true else false`, a `def … : Bool` return, a `match` arm, or
  `predicate`/`goal` succeed-fail. `and`/`or` are the eager Tier-2 Bool ops and *require* `Bool`
  operands; `&`/`|` are Tier-3 **goal choice-point** conjunction/alternation (backtracking), not
  Boolean logic. Conditions (`if`/`while`/`where`) are lenient — any produced value drives
  truthiness (`boolGate`, `compiler.cpp:641`) — so `if x == y then …` is legal even though `x == y`
  is `Str`-typed.
- **`byte_at(Str, Int) → Opt<Int>`** yields a char code — the scan-free way to test character
  classes (`checker.cpp:1082`).
- **`match expr with { pat [where g] => body, … }`** exists (P30; `ExprKind::Match`/`MatchArm`,
  `parser.cpp:1474–1513`, `checker.cpp:2720`), supports
  `StrLit`/`IntLit`/`BoolLit`/`none`/`?var`/`_`/ctor patterns + `where` guards, lowers
  deterministically (no choice points). **Zero uses in stdlib.**
- **`Map<K,V>`** is fully implemented — literals, `m[k]→Opt<V>`, `m.get/has/ keys/len`, `m[k]:=v`,
  `for (k,v) in m` (`checker.cpp` + `vagent_compiler_test`). **Zero uses in stdlib.** Key domain is
  canonical scalars (`Str`/`Int`/`Bool`).
- **`?` is the goal-directed scan operator** (`subject ? scan_expr`), lowering to
  `ScanPush`/cursor/`Choice`/`ScanPop`/`#Cut` backtracking (`compiler.cpp:3025–3053`). Its operands
  are the scan builtins `tab move match many upto any find pos subject bal tab_end` — *compiler
  builtins*, not real `std:goal` exports (the `import std:goal (…)` in lexer/parser is a checker
  capability gate, `checker.cpp:1103–1124`; several imported names are unused and several used names
  aren't exports — cargo-culted).
- **Goal decls**: `predicate name(args)` is a *top-level fact with no body* (`parser.cpp:910–921`);
  `goal … achieve|perform|maintain { succeed when| drop when|holds }` is a top-level BDI objective;
  `plan p for G {…}`/`case…=>` is the agent-member executable. None of these is a drop-in for a
  computing `def … : Bool`.
- **`List<T>` is read-only** — `xs[i]`/`for`/slices work, `xs[k]:=v` refused
  (`compiler.cpp:1052–1066`). Only `Map` mutates by key.

______________________________________________________________________

## 3. Workstream 1 — Character classes & repeated scanning (dedup)

### The duplication (evidence)

Nine copies of one predicate shape — `let res := c ? any(SET)` then
`if res > 0 then true else false` — across two modules:

| def              | file:lines   | charset                                   | status                                  |
| ---------------- | ------------ | ----------------------------------------- | --------------------------------------- |
| `is_whitespace`  | lexer:11–14  | `" \t\u{0d}"` (no `\n`)                   | used L182                               |
| `is_newline`     | lexer:16–19  | `"\n"`                                    | **dead**                                |
| `is_ident_start` | lexer:21–24  | `a-zA-Z_`                                 | used                                    |
| `is_ident_part`  | lexer:26–29  | `a-zA-Z_0-9`                              | **dead**                                |
| `is_digit`       | lexer:31–34  | `0-9`                                     | used                                    |
| `is_hex_digit`   | lexer:36–39  | `0-9a-fA-F`                               | **dead**                                |
| `is_space`       | parser:18–21 | `" \t\n\u{0d}"` (**diverges — has `\n`**) | **dead**                                |
| `is_digit`       | parser:23–26 | `0-9`                                     | **dead — verbatim dup of lexer**        |
| `is_alpha`       | parser:28–31 | `a-zA-Z_`                                 | **dead — same set as `is_ident_start`** |

Seven copies of the scanner shape `src ? (tab(many(SET)) | "")`:
`scan_ident`/`scan_digits`/`scan_hex_digits` (lexer:41–51), `scan_whitespace`/
`scan_identifier`/`scan_digits` (parser:33–43) — `scan_identifier`≡`scan_ident`,
`scan_digits`≡`scan_digits` verbatim across modules. Plus two divergent whitespace-skip algorithms
(`lexer.skip_whitespace_and_comments` recursive + `#`-comments vs `parser.skip_whitespace` one-shot,
no comments).

### Plan

1. **Within each agent, collapse the shape.** Member defs may call sibling member defs, so introduce
   one parameterized helper per agent and reduce each `is_*`/`scan_*` to a one-line wrapper. Target
   shape (post-WS2):

   ```vagent
   def in_class(c: Str, set: Str): Bool { … }        // the only ?-scan, once
   def is_digit(c: Str): Bool   { in_class(c, "0123456789") }
   def is_ident_start(c: Str): Bool { in_class(c, "abc…XYZ_") }
   ```

   `scan_*` similarly collapse to `scan_class(src, set)` wrappers.

1. **Fix the cross-file divergences** — they are bugs, not style: `is_whitespace`(lexer, no `\n`) vs
   `is_space`(parser, has `\n`); the two whitespace-skip algorithms; the three disjoint keyword
   vocabularies (`is_keyword` 25 `|`-disjuncts vs `is_decl_keyword`/`is_stmt_keyword`). Establish
   **one canonical char-class + keyword table** in the plan's appendix and make lexer/parser agree;
   where a difference is intentional (lexer treats `\n` as a token, parser folds it into space) say
   so in a comment.

1. **Delete dead defs.** `is_newline`, `is_ident_part`, `is_hex_digit`, `scan_hex_digits`,
   `next_token_kind`, `next_token_text`, `skip_whitespace_and_comments` (lexer) and *every* def in
   parser.vagent have no callers. Dead code in a scaffold is pure drift — remove it or mark it
   `// reserved` deliberately. Do not keep uncalled parallel copies (§6.5).

1. **Record the canonical vocabulary** as the contract a future `std:scan`/`std:chars` module will
   own once 5.2 lands — name the exact char sets and keyword lists so lexer/parser can't diverge
   again.

**Verification:** each touched file still passes `parseProgramToR1` and `diagnostics()` clean;
`is_digit`-family wrappers keep identical observable behaviour (spot-check via a tiny executable
probe if a def→def call is used).

______________________________________________________________________

## 4. Workstream 2 — Eliminate the "`a ? b`" Bool-wrapper scan idiom

### What is actually obsolete

`?` itself is **not** obsolete — it is the designed VIcon goal-scan mechanism and the only
string-subject parser combinator the language has. What is obsolete/awkward is the **Bool-wrapper
idiom** wrapped around it:

```vagent
let res := c ? any("0123456789")
if res > 0 then true else false
```

Three concrete defects (evidence: `vortex_vm.cpp:1476–1515`, `compiler.cpp:3025–3053`):

- **`res > 0` is tautologically true.** `any` on success produces `curPos+1` (≥ 2); the only path
  reaching the `if` already succeeded. The check is dead.
- **Failure propagates, it doesn't return `false`.** On no-match the `?` expression *fails* → the
  `let` init fails → the whole `def` fails rather than yielding `false`. Callers compensate with
  `== true` (`lexer.vagent:73–76`), so "false" is really "the goal failed" — correct by accident of
  goal semantics, not by the `Bool` return type.
- **It spins the full scan machine for a 1-char test** — `ScanPush` cursor cell, `ChoiceDepth`,
  `Choice` point, `ScanAny`, `ScanPop`, `#Cut` — to answer a membership question.

### Plan — two replacement tracks, chosen per call site

**Track A — genuine PEG scanning keeps `?`, but drops the wrapper.** The real scanners
(`src ? (tab(many(SET)) | "")`, `rest ? (tab(upto("\n")) | "")`) are legitimate uses. Where a Bool
is needed from a scan, write the minimal idiom — non-Bool conditions are legal:

```vagent
if c ? any("0123456789") then true else false
```

No `let res`, no `res > 0`. Failure still propagates as goal-failure, which is the *intended*
semantics — document that these defs are goal predicates, not pure functions.

**Track B — char-class membership moves off `?` entirely** onto `byte_at` codes, for the classes
that are range-expressible. `byte_at(c, 0)` → `Opt<Int>` char code; unwrap once and compare ranges.
`is_digit` becomes a pure `Int` range test — no scan machinery, no choice point:

```vagent
// 48..57 — '0'..'9'
def is_digit(c: Str): Bool {
  let code := byte_at(c, 0)?        // soft-unwrap; none on empty → else arm
  if code == none then false
  else if code >= 48 then if code <= 57 then true else false
  else false
}
```

Multi-range classes (`is_ident_start` = `a-z`|`A-Z`|`_`) nest the same way or share one `in_class`
helper (WS1). This is the honest "`a ? b` → gone" path for the *predicate* uses; it is more verbose
per-class, which is exactly why WS1's single-helper collapse matters.

**Optional Track C — a real `str_contains`/`char_in_set` builtin.** The clean long-term fix is a
`Str,Str → Bool` membership primitive so char classes stop being hand-rolled entirely. That is
compiler/runtime work, not stdlib — record it as a Track-4C/5.x candidate, not part of this
refactor's committed scope.

**`?` precedence bug (fix regardless):** `parser.vagent:105` gives `?` precedence **8**, inverting
spec §8.4 (level 2, below `|`; `design/vagent-agent-language.md:1390`; already flagged in the r2
architect review). The table is also missing `??`, `or`, `and`, `..`, `to`/`by`, `++` — a third
stale copy. Rewrite `operator_precedence` as a `Map<Str,Int>` (WS3) or correct the table and mark it
canonical.

**Verification:** checker-clean; for Track B defs, a tiny executable probe (`byte_at` unwrap + range
`if`-nest) before rollout since `Opt<Int>` unwrap in member-def position is unproven.

______________________________________________________________________

## 5. Workstream 3 — Long if-chains → `match` / `Map`

`match … with` is implemented and tested (P30) but **unused in all 13 files**; `Map<K,V>` likewise.
Every dispatch below is currently `if/else if`. Convert literal→literal dispatch to `match`;
name→value tables to `Map`.

### `match` candidates (kind/tag/opcode literal dispatch)

| function                                                                                                                   | file:lines      | branches         | dispatches on                   | note                                                                                      |
| -------------------------------------------------------------------------------------------------------------------------- | --------------- | ---------------- | ------------------------------- | ----------------------------------------------------------------------------------------- |
| `opcode_kind`                                                                                                              | emitter:18–77   | 57               | `"#ADD"`… → Int                 | **bug-shaped**: unknown→`0`=`#ADD`; table stale vs live 68-op enum                        |
| `opcode_name`                                                                                                              | emitter:79–138  | 57               | Int → `"#NAME"`                 | bidirectional pair with `opcode_kind` — a `Map` round-trips both                          |
| `emit_binary_opcode`                                                                                                       | emitter:140–157 | 15               | op → opcode name                | `else "#ADD"` same collision                                                              |
| `is_literal`/`is_expr`/`is_stmt`/`is_decl`/`is_control_flow`/`is_meta_expr`/`is_container_node`                            | ast:4–87        | 6+15+10+15+5+3+3 | kind strings → Bool             | **stale vocab** vs `kR1AstKinds` — fix tags *and* convert                                 |
| `kind_tag_id`                                                                                                              | ast:89–118      | 27               | kind → Int ordinal              | ordinals diverge from `kR1AstKinds` entirely — redesign, not just convert                 |
| `is_reserved_param`/`is_meta_reserved`/`is_numeric`/`is_comparison_op`/`is_arithmetic_op`/`is_bitwise_op`/`is_impure_call` | checker:12–101  | ~50 total        | name/op strings → Bool          | `is_meta_reserved` stale (22 real names); `is_bitwise_op` lists nonexistent `^`/`<<`/`>>` |
| `classify_statement_kind`/`classify_decl_kind`                                                                             | parser:124–151  | 10+10            | keyword → `"stmt.*"`/`"decl.*"` | `def`→`"decl.method"` non-R1                                                              |
| `is_keyword`                                                                                                               | lexer:53–63     | 25 \`            | \`-disjuncts                    | word → Bool                                                                               |
| `next_token_kind`/`next_token_text`                                                                                        | lexer:65–174    | 26+10            | char → kind/text                | **delete if dead** (WS1) else `match` on the 1–2 char prefix                              |
| `is_decl_keyword`/`is_stmt_keyword`/`is_unary_operator`/`is_binary_operator`                                               | parser:57–118   | ~30              | keyword/op → Bool               | disjoint/stale vocab vs lexer                                                             |

### `Map` candidates (name → value tables)

| function                    | file:lines    | shape                                  | `Map` form                                                                                |
| --------------------------- | ------------- | -------------------------------------- | ----------------------------------------------------------------------------------------- |
| `operator_precedence`       | parser:90–107 | op → Int 1–8                           | `Map<Str,Int>` literal; `m[op] ?? 0` — **fix the `?`=8 bug here**                         |
| `opcode_kind`/`opcode_name` | emitter       | bidirectional                          | two `Map`s or one `Map<Str,Int>` + inverse walk                                           |
| `decl_disposition`          | decls:21–42   | `"decl.*"` → `"lower"/"stub"/"refuse"` | `Map<Str,Str>` — **fix `decl.method`/`decl.behavior_use` → `decl.fn`/`decl.behavioruse`** |

### The fixed-slot tables — *not* simple if-chain→Map

`arbitration.vagent` (`i1_*`–`i4_*` intention slots, 7 defs × 4 copy-pasted blocks), `mind.vagent`
(`b1_*`–`b8_*` belief slots, 4 defs × 8-slot scans), `resolve.vagent` (`s1_*`–`s8_*` scope slots)
are **unrolled finite domains** — the real "slot table instead of a store" smell.
`Map<Int,Bool>`/`Map<Int,…>` is the mechanical near-term fix (only `Map` mutates by key; `List` is
read-only), but the *correct* target is real stores: beliefs → `predicate` + `believe` +
`holds believes` over `d.clause` ranks; intentions/scopes → the engine's own records. That is the
plan doc's named done-condition (`…implementation-plan.md:1576–1580`) and a **Phase-5 substrate
item**, tracked separately — do not half-convert these to `Map` and call it goal-based.

### Verification caveat

`match`/`Map` inside **member `def`s of an `agent`** is unexercised in `.vagent` form — all
match/Map tests drive expressions/statements via `Parser().parseExpression()`, not agent member
defs. Low risk, unproven on this exact surface. Gate each conversion on `diagnostics()` clean
**plus** one executable probe of `match`/`Map` inside a member `def` before the first broad rollout.

______________________________________________________________________

## 6. Workstream 4 — Goal-based programming over Boolean `if`s

The user's target: where a function's whole body is `if <check> then true else false`, and `<check>`
is really a *query*, express it as a succeeded/failed goal rather than Boolean logic.

**Scope honestly — this splits into two very different things:**

### 6a. Pure classifiers stay `def … : Bool` — the `if…then true else false` is *required*, not a smell

Because comparisons yield operand types (not `Bool`), the `if cond then true else false` wrapper is
the *only* way these `def`s produce a `Bool`. They are not BDI goals — a char-class test is not a
`predicate` fact (no body allowed), a `goal` objective, or a `plan`. Forcing them into goal decls
would be wrong. The refactor for these is WS1+WS2+WS3: collapse the shape, drop the dead `res > 0`,
move membership to `byte_at` ranges or `match`, and where a def is *only*
`if <scan> then true else false` prefer the minimal `if <scan> then true else false` (the
goal-failure *is* the false). That is already "goal-based" in the sense the language intends — the
`?`-scan's produce/fail drives the answer.

### 6b. Belief/query `def`s → real `predicate`/`believe`/`holds believes`

The genuine goal-based candidates are `mind.vagent`'s belief layer: `holds_fact`, `query_pattern`,
`query_belief_object`, `match_belief`, `match_pattern_triple`, `can_trigger_plan`,
`evaluate_maintain_condition`, `should_trigger_restoration` — all hand-rolled
`if…then true else false` over the fixed `b*` slots. The idiomatic form is `predicate` facts +
`believe` + `holds believes`/`revise`/`forget` over `d.clause` ranks — **but that requires the
rank-based belief substrate that does not exist yet** (the `b*`/`i*`/`s*` slots are precisely the
layer-hazard the plan doc flags). This is a **Phase-5 item**, sequenced after the read/write cell
surface and pass migrations — record it as the done-condition, do not attempt it inside this
stdlib-cleanup refactor.

### Concrete near-term goal-form wins (mechanical, in-scope)

- `evaluate_precondition` (arbitration:81–83) is an **identity function** — delete it, call the
  condition directly.
- `is_binary_operator`/`is_plan_tried`/`int_to_bool` and the thin `should_*`/`is_*` wrappers that
  are `if x then true else false` over another `def` — inline or convert per WS3 rather than
  wrapping.
- `is_keyword`'s 25-way `|` goal-alternation is already goal-flavoured but spins 25 choice points; a
  `match`/`or`/set form is the Tier-2-clean version.

______________________________________________________________________

## 7. Cross-cutting corrections (fold into the workstreams, not separate)

These are correctness bugs surfaced by the survey — fix while touching each file:

- **Stale R1 vocabulary** — `ast.vagent` classifiers use invented tags (`lit.cell`, `dot`, `scan`,
  `decl.method`, `decl.param`, `"decl.behavior_use"`) and `kind_tag_id` ordinals that diverge from
  `kR1AstKinds` (100 canonical tags, `r1_ast.hpp:13–115`). `decls.vagent` uses
  `decl.method`/`decl.behavior_use` (real: `decl.fn`/`decl.behavioruse`). `checker.vagent`
  `is_meta_reserved` is missing 6 of the 22 real `std:meta` reserved names; `is_bitwise_op` lists
  `^`/`<<`/`>>` which **do not exist** in VAgent.
- **`operator_precedence` `?`=8** inverts spec §8.4 (level 2) and the table is missing
  `??`/`or`/`and`/`..`/`to`/`by`/`++` — a third stale copy; make it canonical (WS3 `Map`).
- **Cargo-culted `import std:goal (…)`** in lexer/parser — imports unused names
  (`move`/`match`/`pos`) and treats compiler builtins as module exports. Trim to the symbols
  actually referenced, or document why the gate needs the full set.
- **`emitter.vagent` opcode tables stale** — 57 entries vs the live 68-op enum; `opcode_kind`
  unknown→`0` collides with `#ADD`. Regenerate from the enum or mark the table generated.

______________________________________________________________________

## 8. Phasing & verification gates

| Phase                                        | Scope                                                                                                                                                                               | Gate                                                            |
| -------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | --------------------------------------------------------------- |
| **P0 — probes**                              | One executable `.vagent` probe each for: member-def→member-def call, `match` inside a member `def`, `Map` inside a member `def`, `byte_at` `Opt<Int>` unwrap in member-def position | each probe passes `exec` in `VagentExecutorTest` style          |
| **P1 — WS2 Track B foundation**              | `byte_at` char-code predicates + the `in_class`/`scan_class` helper collapse (WS1 shape) in **lexer.vagent** only                                                                   | `diagnostics()` clean; `parseProgramToR1`; behaviour spot-check |
| **P2 — WS3 mechanical**                      | `operator_precedence`, `classify_*`, `opcode_*`, `is_keyword`, ast classifiers → `match`/`Map`; fix stale vocab + `?`=8 bug + dead defs                                             | per-file checker-clean; no behaviour change intended            |
| **P3 — WS2 Track A**                         | remaining genuine `?`-scans drop the `res>0` wrapper → `if … then true else false`; parser.vagent mirrors lexer canonical tables                                                    | checker-clean                                                   |
| **P4 — WS1 cross-file**                      | parser.vagent dedup against lexer canonical sets; delete dead defs everywhere; record canonical vocabulary appendix                                                                 | checker-clean; divergence list empty                            |
| **P5 — WS3 slot tables (optional/deferred)** | `Map<Int,…>` for `i*`/`b*`/`s*` slots **only if** P0 proves `Map` mutation in member defs — else defer to Phase-5 substrate                                                         | probe-gated                                                     |
| **Deferred — WS4b**                          | belief/intention/scope stores → real `predicate`/`believe`/`holds believes` + engine records                                                                                        | blocked on rank-based belief substrate (plan done-condition)    |

Every phase is independently committable; P0 unblocks the risky idioms before any broad rollout.
Nothing here changes C++ — it is `.vagent`-source-only until the modules become dispatchable (5.2).

______________________________________________________________________

## 9. Open decisions for review

1. **`?` scan operator's future.** Keep it as the designed VIcon mechanism (recommended — it *is*
   the string parser), or deprecate binary `?` once a `str_contains`/real parse builtin lands?
   Affects whether Track B (`byte_at`) or Track A (idiomatic `?`) is the end-state for char classes.
1. **`str_contains`/`char_in_set` builtin** — add to compiler/runtime (clean, but C++ work) vs keep
   hand-rolled `byte_at` ranges (stdlib-only, verbose)?
1. **`match` vs `Map` preference** for literal dispatch — `match` is more idiomatic for kind/opcode
   tags; `Map` better for name→value tables and bidirectional lookups. Confirm the split above.
1. **Slot tables → `Map<Int,…>` now vs defer to real stores** — `Map` is proven mutable-by-key but
   semantically still a fixed-domain table; real belief/intention stores are the honest target.
   Recommend defer (P5 optional).
1. **Canonical char-class/keyword vocabulary ownership** — a documented appendix now, a `std:chars`
   module once 5.2 lands?
