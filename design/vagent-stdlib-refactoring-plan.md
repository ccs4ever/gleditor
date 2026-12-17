# VAgent Stdlib Refactoring — Implementation Plan

> **Superseded in part (4.1).** `Bool`, `true`, `false`, `Opt<T>`, `Some(v)`, `opt?`, `opt!`, `?.`
> and `??` have since been removed from VAgent: success and failure are the only truth, and a place
> initialised to `none` may be empty. Read the Option and Boolean-tier material below as history;
> see [the goal-directed truth plan](vagent-goal-directed-truth.md).

|           |                                                                                                                                          |
| --------- | ---------------------------------------------------------------------------------------------------------------------------------------- |
| status    | implementation plan — **CONVERGED** post Round-4 (`…-review/r4-disposition.md`); revised by owner ruling: scan-fragment idiom (§3/§4/§9) |
| companion | `design/vagent-self-hosting-migration.md`,                                                                                               |
|           | `design/vagent-harmonization-and-missing-features-implementation-plan.md`,                                                               |
|           | `design/vagent-agent-language.md`, `design/vagent-language-harmonization.md`                                                             |
| scope     | `apps/common/xanadu/vagent/stdlib/*.vagent` — the 13 self-hosted pipeline/cognitive units                                                |
| baseline  | worktree `metacircular-compiler`, post `ResolveIdentsPass` (`1ddc3a37`)                                                                  |
| proposals | see §10 Proposal Register (`P-R1`…`P-R8`)                                                                                                |

______________________________________________________________________

## 1. Context & the one constraint that shapes everything

The stdlib is a **scaffold, not a running system**. Every pass/cognitive module (`lexer`, `parser`,
`ast`, `expand`, `resolve`, `checker`, `emitter`, `decls`, `fragment`, `mind`, `arbitration`) is an
`agent` decl containing only `var`s and member `def`s — **no `on` clauses anywhere in those files**,
so nothing can fire them. Member `def`s are unreachable outside agent scope
(`VagentLineageTest.MemberDefCallRefusesOutsideAgentScope`, `vagent_lineage_test.cpp:1379`) and
`import` lines are capability gates only — there is **no cross-module def dispatch** (the
metacircular plan's §5.2 residual). Only `compiler.vagent` (`behavior StagedCompiler`) and
`coordinator.vagent` are live/tested. *Sibling* member-def calls inside one agent are proven — e.g.
`is_expr`→`is_literal` (`ast.vagent:15`), `should_*`→`decl_disposition` (`decls.vagent:45,51`),
`mind.vagent:220–222/283/287`, `fragment.vagent:35–36`, and the `ResolveIdentsPass` test agent
(`vagent_executor_test.cpp`).

Two consequences:

1. **This refactor is pre-load-bearing cleanup.** Nothing executes these defs today, so changes are
   verified by *checker-clean + R1-parse*, not runtime behaviour — cheap to do, but a mistake won't
   be caught until the modules become dispatchable. Every workstream ends at a **checker-clean
   gate**, and the risky idioms (`match`, `Map`, `?`, goal forms inside member `def`s) each get a
   small executable probe (P0) before rollout.
1. **"Dedup" cannot mean "extract a shared module."** There is no top-level callable `fn` and no
   cross-module member-def call. The only proven sharing is *sibling* member-def calls inside one
   agent. True sharing awaits the 5.2 residual — so WS1 dedups the *shape* within each agent and
   makes the cross-file *definitions* consistent via a canonical vocabulary appendix (Appendix A)
   generated from C++ oracles, not hand-counts.

______________________________________________________________________

## 2. Verified language facts (corrected per Round-1 critique)

These are the idioms the refactor converges on; each is confirmed against the checker/compiler/tests
and the harmonization docs, not assumed.

- **Comparisons are not `Bool`.** `==`/`!=`/`<`/`<=`/`>`/`>=` return the *operand* type
  (`Str==Str`→`Str`, `Int>=Int`→`Int`), **except** `MicroVersion` comparisons which yield `Bool`
  (`checker.cpp:2424–2439`). A `Bool` value is produced by `if … then true else false`, a
  `def … : Bool` return, a `match` arm body, Map `has` tests and `MicroVersion` comparisons (both
  yield `Bool`), the Tier-2 `and`/`or`/`bool_not` ops on `Bool` operands, or a goal succeed/fail
  materialized through `if`. (`==`/`!=` yield the operand value, so `X == false` can never produce
  `true` — it is a goal-position idiom, not a negation; see §6a.) `and`/`or` are the eager Tier-2
  `Bool→Bool` ops and *require* `Bool` operands (`#BOOL_AND`/`#BOOL_OR`, `checker.cpp:2457+`);
  `&`/`|` are Tier-3 **goal choice-point** conjunction/alternation, not Boolean logic. `not` is
  goal-directed negation yielding `Unit` (not `Bool` negation); `bool_not(b)` is the `Bool→Bool`
  builtin. Prefix `!` is generation/force-unwrap, postfix `!` hard unwrap, postfix `?` soft unwrap,
  `??` null-coalesce, `?.` safe-nav.
- **Truthiness is three-tier, not one.** `boolGate` (`compiler.cpp:641–646`) truthy-gates only
  `Bool`-typed `if`/`while`/`for` conditions; other produced values are goal predicates whose value
  is discarded. Decl-level `where`/`when`/`holds`/`succeed when` guards are lenient; **match-arm
  `where` guards are strictest** — the compiler requires a *single* `l cmp r` comparison
  (`compiler.cpp:1292–1307`), refusing `n >= 48 & n <= 57`.
- **`byte_at(Str,Int)` is a deliberate 0-based exception** to P31 1-based indexing and yields a
  UTF-8 **byte**, bridged to the 1-based VM ops (`compiler.cpp:4151–4156`); `str_slice` is likewise
  0-based end-exclusive. `E101` applies to `[]` subscripts, not call arguments. **However
  `byte_at`'s type is inconsistent**: checker `Opt<Int>` (`checker.cpp:1082–1083`) vs emitter
  preflight `Int` (`compiler.cpp:1490–1498`) — decision-blocked
  (`…implementation-plan.md:1717–1728`), so unwrap/`none`-pattern forms are checker-clean yet
  emitter-refused and OOB `ByteAt` backtracks (`vortex_vm.cpp:1989–1997`). **No `.vagent` code may
  rely on `byte_at` until `U-1` lands.**
- **`match expr with { pat [where g] => body, … }`** exists (P30; `ExprKind::Match`/`MatchArm`,
  `parser.cpp:1474–1513`, `checker.cpp:2720`), lowers deterministically with **zero cells / no
  choice points** (`compiler.cpp:1263–1267,2744–2799`). Landed patterns include literals (`none`,
  `Bool`, `Str`, `Int`, `MicroVersion @<id>`), `_`, `?var`, constructor `S(...)`/`S{...}`, tuples
  `(...)`, lists `[...]` with `...` spread, and records. **Exhaustiveness is enforced** —
  non-exhaustive → `TypeMismatch`; every conversion needs a `_ =>` or complete-cover arm.
  `let Pat := e else {…}` requires a diverging `else` for refutable patterns (`E313`). **Zero uses
  in stdlib.**
- **`Map<K,V>`** is a tree-backed BST map — literals `Map{"k":v}` (colon), `m[k]:=v` mutation,
  `m.get`/`set`/`has`/`keys`/`len` — no `values`; `contains` is checker-admitted but **unlowered**
  (phantom — `mapMethod`/`kBare` carry only `get`/`set`/`has`/`keys`/`len`, `compiler.cpp:423–482`;
  `has` is the working spelling), `for (k,v) in m`; key domain includes `Str`/`Int`/`Bool`/`Cell`.
  `List<T>` is read-only (`xs[k]:=v` refused, `compiler.cpp:1052–1066`); `m[k].field := v` is
  refused (assignment LHS is `Identifier`/`Index` only, `compiler.cpp:1041–1045`). `m[k]`→`Opt<V>`
  today, but a **tripartite lookup rule is pending** (bare `m[k]`→assertive `V`, `m[k]?`→soft,
  `m.get(k)`→`Opt`) — so `m.get(k) ?? default` is the future-proof spelling. **A `Map` literal
  inside a `def` body re-emits `#MAP_CREATE` + N×`#MAP_SET` + AVL cell churn per call**
  (`compiler.cpp:4393–4425` → `vortex_stdlib.cpp:4320–4470`) — strictly worse than `match` for
  constant dispatch; hoist to an agent `var` or use `match`. **Zero uses in stdlib.**
- **`?` is the goal-directed scan operator** (`s ? scan_expr`), retained as P33 Form B alongside
  `scan s with { ... }` Form A (the only `scan` keyword form; both lower to `Binary "?"`,
  `parser.cpp:1550–1561`). Precedence level 2, non-associative — above the assignment-level ops
  (`:=`/`<-`, level 1), below every other binary op (`agent-language.md:1387–1401`). The `?` rule
  itself constrains only the *left* operand to `Str` and returns the right's type
  (`checker.cpp:2441–2444`) — the RHS is any expression, which is what makes `s ? is_x()`
  (member-call RHS) legal. Scan *builtins* admitted behind `import std:goal`:
  `tab move tab_end find match upto many any bal subject pos` (`checker.cpp:1114–1123`); the
  compiler lowers only `tab move match many upto any find pos subject` — nine names
  (`compiler.cpp:313–315,4230–4285`) — **`bal`/`tab_end` are phantom** (admitted, no lowering,
  cannot compile). `subject`/`pos`/`scan` are additionally real `std:goal` exports
  (`vortex_stdlib.cpp:5633–5687`). Postfix-`?` vs infix-`?` disambiguation: a postfix `?` is soft
  unwrap only when the next token cannot start an operand — `opt? - 1`, `opt? (e)`, `opt? !e`,
  `a?[1]` parse as *scans*; unwrap-then-index needs `(opt?)[1]` (`agent-language.md:1752–1757`).
- **Goal/BDI decls — placement & lowering matrix** (verified `parser.cpp:839,853–856,896`,
  `decls.cpp:1466–1467,1700–1770,1851–1904,2056–2057,234–249`):
  - `predicate`/`question`/`event`/`record` are **top-level-only** facts/decls (no body).
  - `goal … achieve|perform|maintain { succeed when|drop when|holds }` is admitted **both**
    top-level and as an agent/behavior member; `succeed when`/`drop when` **cannot** carry
    `believes` — only `holds` clauses get the belief peel (`decls.cpp:1700–1770` vs `1851–1864`), so
    the doc's `succeed when believes …` example does not lower.
  - `plan … for Goal { case…=> }` is admitted **both** top-level and as an agent/behavior member —
    the same `parser.cpp:853–856` branch as `goal`; only Skill/Capacity refuse
    (`checker.cpp:3531–3539` resolves a top-level plan's target via `global`).
  - `on +fact`/`on -fact` belief handlers and `on Event` handlers are **member-only**
    (`parser.cpp:839`); `on Event` accepts `where guard` (canonical) and deprecated `[guard]`
    (`parser.cpp:637–649`) — the two live files still use brackets.
  - `believe`/`revise`/`forget`/`tell`/`untell`/`adopt`/`await`/`achieve` are **host verbs** lowered
    only via `emitSpine` on *clause* bodies — **never** inside a `DeclKind::Method` member `def`
    (which gets no spine, `decls.cpp:1869–1904`); a `believe` there emits a `()` (Unit) stub *and*
    suppresses the `image.stubbed` audit (`decls.cpp:243`) — a latent silent-no-op bug (recorded as
    a residual, §6b).
  - **Phantom belief names:** `believes`/`findall`/`for believes`/scalar `believes` are
    checker-admitted but compiler-refused (`compiler.cpp:2218–2224`) — same class as
    `bal`/`tab_end`; `holds believes` is existential, `from self`-only, maintain-clause-only, with
    no readback (`executor.cpp:3208–3223`, `decls.cpp:1735–1747`).
- **The belief/intention substrate already exists.** `MetaRuntime::believe`/
  `believes`/`forget`/`revise` implement `+d.belief`/`+d.clause`/`+d.grab`/ `+d.source`
  (`meta.cpp:967–1149`); intentions ride `d.vars` records (`meta.cpp:1364–1419`); wired to
  `believe`/`holds believes` (`executor.cpp:1615,1735–1753`). The gap is 5.2 dispatch + agent-cell
  binding, not substrate existence.

______________________________________________________________________

## 3. Workstream 1 — Character classes & repeated scanning (dedup)

### The duplication (evidence)

Nine copies of one predicate shape — `let res := c ? any(SET)` then
`if res > 0 then true else false` — across two modules (counts generated from the files, not
hand-tallied):

| def              | file:lines   | charset                                   | callers (transitive)                |
| ---------------- | ------------ | ----------------------------------------- | ----------------------------------- |
| `is_whitespace`  | lexer:11–14  | `" \t\u{0d}"` (no `\n`)                   | `skip_whitespace_and_comments`      |
| `is_newline`     | lexer:16–19  | `"\n"`                                    | none                                |
| `is_ident_start` | lexer:21–24  | `a-zA-Z_`                                 | `next_token_*`                      |
| `is_ident_part`  | lexer:26–29  | `a-zA-Z_0-9`                              | none                                |
| `is_digit`       | lexer:31–34  | `0-9`                                     | `next_token_*`                      |
| `is_hex_digit`   | lexer:36–39  | `0-9a-fA-F`                               | none                                |
| `is_space`       | parser:18–21 | `" \t\n\u{0d}"` (**diverges — has `\n`**) | none                                |
| `is_digit`       | parser:23–26 | `0-9`                                     | none — verbatim dup of lexer        |
| `is_alpha`       | parser:28–31 | `a-zA-Z_`                                 | none — same set as `is_ident_start` |

Six named copies of the scanner shape `src ? (tab(many(SET)) | "")`, plus one inline use:
`scan_ident`/`scan_digits`/`scan_hex_digits` (lexer:41–51), `scan_whitespace`/
`scan_identifier`/`scan_digits` (parser:33–43) — `scan_identifier`≡`scan_ident`,
`scan_digits`≡`scan_digits` verbatim across modules — and an inline `?`-scan at `parser.vagent:48`.
Two divergent whitespace-skip algorithms (`lexer.skip_whitespace_and_comments` recursive +
`#`-comments vs `parser.skip_whitespace` one-shot, no comments). `#` is **not** a VAgent comment
(`//`/`/* */` only) — it is a comment in the *target* language the lexer scans, which the canonical
vocabulary must record.

### Plan — scan-fragment idiom (owner ruling)

**Scan builtins never take a subject.** `ScanPush`/`ScanPop` — the only *opcode* frame binder,
emitted by `s ? expr` / `scan s with {…}` (`compiler.cpp:3025–3052`, `parser.cpp:1550–1561`; the
woven `std:goal` `scan` routine pushes an equivalent frame via `New`/`Link`/`Value`,
`vortex_stdlib.cpp:5592–5613`) — is the binder;
`any`/`match`/`many`/`upto`/`find`/`tab`/`move`/`pos`/`subject` all read the ambient `d.scan` rank
tail on `home` (`vortex_vm.cpp:1227–1610`). So the dedup target is the **charset data**, not a
helper shape:

1. **`is_*` → ambient scan goals, no subject param.** `def is_digit(): Int { any(DIGITS) }` — a
   goal-native def whose body is the scan fragment (`: Int` is required — an unannotated def
   defaults its result to `()` and the checker refuses the `Int`-yielding `any` body,
   `checker.cpp:3627,3664–3665`). Callers attach the subject themselves: `c ? is_digit()` or inside
   `scan c with { is_digit() & … }`. Bare `is_digit()` outside an open frame fails closed
   (`rankTail(home, d.scan) == home` → no subject → fail, `vortex_vm.cpp:1484–1494`) — accepted per
   owner. The old `is_x(c: Str)` signature dies: a subject param would be dead weight since `any`
   can't see it.

1. **`in_class`/`scan_class`/`scan_*` helpers are dropped.** `in_class(c,set)` re-binds a subject
   per call — unidiomatic and pays a full scan frame (`ScanPush`+`ChoiceDepth`+`Choice`+
   `ScanPop`+`Cut`) for a 1-char test. `scan_*` (`src ? (tab(many(SET)) | "")`) is already one line
   — write it inline; `many`/`upto` take the *charset*, not a predicate, so no `is_*`-as-argument
   form exists. Called `scan_*` defs inline at their call sites and are removed; uncalled ones
   follow the dead-code rule below (verbatim cross-file duplicates removed, unique ones
   `// reserved`-marked — not deleted).

1. **Charsets dedup as data.** Agent `var`s hold each canonical charset once where reused
   (`var DIGITS: Str := "0123456789"` — readable by member defs and usable as `any(DIGITS)`/
   `many(DIGITS)` args); literals inline where single-use. This is the only remaining dedup — the
   surviving `is_*` copies collapse to one-line `any(SET)` defs differing only in the set.

1. **Call-site rewrite rule.** `is_x(c)` → `c ? is_x()` in goal position (`if`/`while`/`&`/`|`/
   `not`/decl-level guards) — **delete** the `== true` compensation (goal position needs no `Bool`;
   `c ? is_x() == true` parses `c ? (is_x() == true)` → `Int == Bool` `TypeMismatch`,
   `checker.cpp:2429`). `?`'s right operand is greedy — `c ? g1 & g2` runs `g2` inside the frame
   (usually intended); write `(c ? is_x()) & y` when `y` must run outside, `not (c ? is_x())` for
   negation (`not` binds tighter than `?`, `parser.cpp:1252`). Where a `Bool` *value* is consumed:
   `if c ? is_x() then true else false` (§6a). A `rest ? is_x()` test on position 1 also replaces
   the `str_slice(rest,0,1)` extraction for single-char tests.

1. **Fix the cross-file divergences** — bugs, not style: `is_whitespace`(lexer, no `\n`) vs
   `is_space`(parser, has `\n`) become distinct charset `var`s; the two whitespace-skip algorithms
   (pick the better — the recursive comment-aware one — and note `#` is a *target*-language comment,
   not VAgent's); the overlapping-but-not-disjoint keyword vocabularies (`is_keyword` ~30
   `|`-disjuncts vs `is_decl_keyword`/`is_stmt_keyword`). Record **one canonical char-class +
   keyword table** in Appendix A.

1. **Dead code — reframe, don't delete.** With no `on` clauses, *every* scaffold def is uncalled;
   they are the spec of future passes, not drift. Classify transitively: defs reachable only through
   dead roots are marked `// reserved — awaiting 5.2 dispatch`, kept identical to their C++
   counterparts; the only true removals are verbatim cross-file duplicates subsumed by the canonical
   vocabulary. Do **not** delete `next_token_*`/ `skip_*` roots (cascades) or "every def in
   parser.vagent" (false — `is_binary_operator`→`operator_precedence`).

1. **Canonical vocabulary appendix (Appendix A)** — generated from C++ oracles (`kR1AstKinds`,
   `kVerbs`, `OpcodeKind`, keyword lists), recording char sets, keyword tables, comment syntax
   (`//`,`/* */`), `cells"…"` adjacency, `@<id>` MicroVersion literals, the escape set, the ambient
   `d.scan` contract, and the sigil cluster — the contract a future `std:chars`/`std:scan` module
   owns once 5.2 lands, and the antidote to hand-count drift.

**Verification:** each touched file still passes `parseProgramToR1` and a new `diagnostics()`-clean
baseline (none exists today for the 11 pass modules — add it first, P1 gate).

______________________________________________________________________

## 4. Workstream 2 — Eliminate the "`a ? b`" Bool-wrapper scan idiom

### What is actually obsolete

`?` itself is **not** obsolete — owner ruled it stays (P33 Form B). What is obsolete is the
**Bool-wrapper idiom**:

```vagent
let res := c ? any("0123456789")
if res > 0 then true else false
```

Three concrete defects (verified):

- **`res > 0` is tautologically true** — `any` on success produces `curPos+1`; the only path
  reaching the `if` already succeeded.
- **Failure propagates through the `let` init, not the `if`.** On no-match the `?` fails → the `let`
  init fails → the whole `def` fails rather than yielding `false`; callers compensate with
  `== true`. **But** the direct form `if c ? any(S) then true else false` is *correct*: the `if`
  lowers its condition under `Choice` + `gate(…, cells_->fail)` (`compiler.cpp:3258–3266`), so
  scan-failure routes to the else arm → `false`. The defect is specifically binding the scan result
  in a `let` before testing it.
- **It spins the full scan machine for a 1-char test** — `ScanPush` cursor, `ChoiceDepth`, `Choice`,
  `ScanAny`, `ScanPop`, `#Cut` — to answer membership.

### Plan — corrected per critique, then per owner ruling

**Track A — scan-fragment idiom (owner ruling): goals compose under one bound subject.** Scan
builtins take no subject argument; `s ? goal` / `scan s with {…}` is the only binder, and every scan
builtin reads the ambient `d.scan` frame (`vortex_vm.cpp:1227–1610`). The Bool-wrapper idiom dies
entirely — the dominant form needs no `Bool` at all:

```vagent
// goal position — if/while/&/|/not/decl-level guards, no materialization:
c ? is_digit()
scan rest with { is_ident_start() & tab(many(IDENT_PARTS)) }

// Bool value consumed — the if→Choice else-arm yields false correctly:
if c ? is_digit() then true else false
```

`is_*` are ambient no-arg defs (`def is_digit(): Int { any(DIGITS) }`, §3); `scan_*` wrappers are
inlined (`src ? (tab(many(SET)) | "")`). In goal positions the rewrite is behaviour-identical — the
old `let res := …; if res > 0` defs were already succeed-or-fail goals in `: Bool` clothing (they
could never return `false`; scan failure propagated through the `let` init). The real deltas live in
**value positions** (`let`/arg/`return`/match-scrutinee) where `c ? is_x()` yields an `Int`
position-or-fail, never a `Bool` — those callers get the `if … then true else false` materialization
per the §6a boundary — and in the producer-side `== false`/`!=` bugs audited under §6a/P3. Rewrite
mechanically per §3.4's rule: delete `== true`, parenthesize `(c ? is_x())` when siblings must run
outside the frame.

**Track B — `byte_at` char-code predicates: REMOVED (was unviable).** The committed sketch could not
compile: `byte_at` is `Opt<Int>` to the checker but `Int` to emitter preflight, so `?`-unwrap is
refused, `== none` is a `TypeMismatch`, and OOB `ByteAt` backtracks not `none`. This is the already
decision-blocked inconsistency (`…implementation-plan.md:1717–1728`, `U-1`). **Contingent form**
(only after `U-1` unifies the type): a corrected sketch using the `fragment.vagent:64–80` idiom —
keep `Opt`, test `!= none`, hard-unwrap `!` inside the branch, or — *if* `U-1` resolves `byte_at` to
`Opt<Int>` — `match byte_at(c,0) with { none => false; Some(?code) => … }` (`?code` alone would bind
the whole `Opt`, not the payload; the exact pattern depends on the `U-1` resolution direction; arms
separate on `;`/newline, not `,` — `parser.cpp:208–210,1502–1503`). Until then char-class membership
stays on `?`-scan.

**Track C — optional `str_contains`/`char_in_set` builtin (deferred, `U-2`).** The clean long-term
fix is a `Str,Str→Bool` membership primitive so char classes stop being hand-rolled — or an ambient
`in_set(set)` scan goal returning position-1-on-match/fail — so `any(SET)` calls stop inlining
charsets. C++ compiler/runtime work — out of this plan's committed scope; recorded as the end-state
the charset `var`s approximate.

**`?` precedence bug (fix regardless):** `parser.vagent`'s `operator_precedence` gives `?`
precedence **8**, inverting spec §8.4 / harmonization §4.3 (level 2, below `|`); the table is also
missing `<-`, `??`, `or`, `and`, `..`, `to`/`by`, `++`. Rewrite as a `match` (WS3) encoding the
canonical 13-level table (`agent-language.md:1387–1401`) — or `Map<Str,Int>` + `m.get(op) ?? 0` if a
name→value table is preferred; the `?`=8 bug is fixed either way.

**Verification:** checker-clean; each rewritten def keeps identical observable behaviour (spot-check
via P0 probes); Track-B revival gated on `U-1`.

______________________________________________________________________

## 5. Workstream 3 — Long if-chains → `match` (primary) / `Map` (narrow)

`match … with` lowers with **zero cells / no choice points** and is deterministic; `Map` literals
rebuild ~3N cells + O(N log N) links **per call**. Therefore: **literal→literal / kind-tag / opcode
dispatch → `match`** (with a mandatory `_ =>` or complete-cover arm — exhaustiveness is enforced);
**`Map` only for genuinely mutable or name→value tables** where the per-call rebuild is priced and
justified (or the table is hoisted to an agent `var`).

### `match` conversions (literal→literal dispatch)

| function                                                                                                                             | file:lines           | branches | dispatches on                            | wildcard semantics                                                                                                                                                                                                                                                                                |
| ------------------------------------------------------------------------------------------------------------------------------------ | -------------------- | -------- | ---------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `opcode_kind`                                                                                                                        | emitter:18–77        | 57       | `"#ADD"`… → Int                          | `_ => fail` (was silent `0`=`#ADD` collision)                                                                                                                                                                                                                                                     |
| `opcode_name`                                                                                                                        | emitter:79–138       | 57       | Int → `"#NAME"`                          | `_ => fail`                                                                                                                                                                                                                                                                                       |
| `emit_binary_opcode`                                                                                                                 | emitter:140–157      | 15       | op → opcode name                         | `_ => fail`; drop arms for non-existent `"&&"`/`"\|\|"`                                                                                                                                                                                                                                           |
| `emit_unary_opcode`/`is_jump_opcode`/`is_terminal_opcode`                                                                            | emitter              | ~        | op → opcode/bool                         | `_ =>` per site                                                                                                                                                                                                                                                                                   |
| `is_literal`/`is_expr`/`is_stmt`/`is_decl`/`is_control_flow`/`is_meta_expr`/`is_container_node`                                      | ast:4–87             | ~60      | kind strings → Bool                      | `_ => false`; **fix stale tags to `kR1AstKinds` (91)**                                                                                                                                                                                                                                            |
| `kind_tag_id`                                                                                                                        | ast:89–118           | 27       | kind → Int ordinal                       | redesign ordinals to `kR1AstKinds`, not just convert                                                                                                                                                                                                                                              |
| `is_reserved_param`/`is_meta_reserved`/`is_numeric`/`is_comparison_op`/`is_arithmetic_op`/`is_bitwise_op`/`is_impure_call`/`infer_*` | checker:12–131       | ~50      | name/op → Bool                           | `_ => false`; **fix `is_meta_reserved` (15 arms vs the 24-name `isStdMetaReservedName` oracle `checker.cpp:147–157` — missing 11, `reify`/`validate` extra though `kVerbs` members), `is_bitwise_op` (`^`/`<<`/`>>` don't exist), `is_impure_call` (~14 missing), `infer_*` semantic divergence** |
| `classify_statement_kind`/`classify_decl_kind`                                                                                       | parser:124–151       | 10+11    | keyword → invented `"stmt.*"`/`"decl.*"` | **redesign, don't convert** — these tags don't exist in `kR1AstKinds`; re-derive against the real structural tags or mark `// reserved` (module/import are program-level, marshalled as bare `"import"` cells, `parser.cpp:330–333`)                                                              |
| `is_keyword`                                                                                                                         | lexer:53–63          | 30       | word → Bool                              | `_ => false`; **stale** — omits keywords the 69-word `isReservedWord` oracle has (`goal`/`predicate`/`believe`/`for`/`in`/`with`…); reconcile against `token.cpp:9–79` (Appendix A)                                                                                                               |
| `next_token_kind`/`next_token_text`                                                                                                  | lexer:65–174         | 26+10    | char → kind/text                         | `match` on 1–2 char prefix **if kept** (else `// reserved`)                                                                                                                                                                                                                                       |
| `is_decl_keyword`/`is_stmt_keyword`/`is_unary_operator`/`is_binary_operator`                                                         | parser:57–89,109–118 | ~30      | keyword/op → Bool                        | `match`; fix `is_unary_operator` (omits `*`; postfix `?` also absent — `!` prefix already listed); `is_binary_operator` is *derived* (calls `operator_precedence`), not literal dispatch — keep as call or fold                                                                                   |
| `is_*_decl` classifiers ×5 + `decl_disposition` + `record_lowered_decl`                                                              | decls:21–114         | ~        | `"decl.*"` → tag/disp                    | `match`; fix invented `decl.method`/`decl.behavior_use`→real `decl.fn`/`decl.behavioruse`; include classifiers at `:60–96`, `record_lowered_decl` `:102–114`, and `lit.record`                                                                                                                    |
| `parse_path_head` + path/kind dispatch                                                                                               | expand               | ~        | path/head → kind                         | `match`; **fix invented `"paren"` tag (`expand.vagent:54`) + re-encoded `SystemDimensions` names → use the filed dimension vocabulary**                                                                                                                                                           |
| fragment dispatch                                                                                                                    | fragment             | none     | —                                        | **no convertible dispatch** — `validate_descriptor_invariants` (`:51–62`) picks error strings via comparison guards + `error_msg` writes that `match` can't express (arm `where` = single `l cmp r`); mark `// reserved` or keep as-is                                                            |

The table is the complete surveyed dispatch set. Anything found during P2 that isn't listed gets the
same treatment: literal→literal scrutinee → `match` + `_ =>`; derived dispatch (a def calling
`operator_precedence`-style helpers) stays a call; guard-chains with side effects stay
`if`/`// reserved`.

### `Map` conversions (name→value, mutable — priced)

| function                  | file:lines       | shape         | `Map` form                                                                                                 | pricing note                                                                                  |
| ------------------------- | ---------------- | ------------- | ---------------------------------------------------------------------------------------------------------- | --------------------------------------------------------------------------------------------- |
| `operator_precedence`     | parser:90–107    | op → Int 1–13 | `match` preferred (literal dispatch); `Map<Str,Int>`+`m.get(op) ?? 0` acceptable if hoisted to agent `var` | per-call rebuild unless hoisted; fix `?`=8 + missing `<-`/`??`/`or`/`and`/`..`/`to`/`by`/`++` |
| mutable name→value stores | (none currently) | —             | `Map<K,V>` + `m[k]:=v`                                                                                     | only where mutation is real; not for constant tables                                          |

### The fixed-slot tables — *not* simple if-chain→`match`/`Map`

`arbitration.vagent` (`i1_*`–`i4_*`, **9** slot defs), `mind.vagent` (`b1_*`–`b8_*`),
`resolve.vagent` (`s1_*`–`s8_*`) are unrolled finite domains — the real "slot table instead of a
store" smell. `Map<Int,…>` **cannot express multi-field slot records** (`m[k].field := v` refused)
and still isn't a store. The *correct* target is the **already-existing** belief/intention substrate
(`meta.cpp:967–1149, 1364–1419`) reached via 5.2 dispatch — a **Phase-5 item**, tracked separately.
Do not half-convert these to `Map`/`match` and call it goal-based; P5 slot conversion is **removed**
(infeasible + contradicts §5).

### Verification caveat (corrected)

`match`/`Map` inside member `def`s **is checker-tested** via `diagnostics()`
(`vagent_checker_test.cpp:132,2121–2230`); only the *compile/exec* path is expression-level. P0
probes must fire member defs through `agent { on Ev { … } }` clauses (bare member defs can't run).
Each `match` conversion states its wildcard semantics and, where behaviour intentionally changes
(bug fixes like `?`=8, `#ADD` collision, stale tags), says so explicitly — "no behaviour change" is
not the gate for deliberate fixes.

______________________________________________________________________

## 6. Workstream 4 — Goal-based programming over Boolean `if`s

The user's target: where a function's whole body is `if <check> then true else false`, and `<check>`
is really a *query*, express it as a succeeded/failed goal rather than Boolean logic.

**Scope honestly — this splits into two very different things:**

### 6a. Classifiers: `def:Bool` vs goal-native `def` — the boundary criterion

Two distinct "goal" targets exist and must not be conflated:

- **`def … : Bool`** — required wherever a *Bool value* is consumed (returned, stored, passed,
  compared) or where C++-`bool`-oracle parity is the contract. Because comparisons yield operand
  types (not `Bool`), the `if cond then true else false` wrapper is the only *total* Bool
  materialization for scan-derived conditions — there is no `match` scrutinee, `let…else` is
  pattern-only, no `succeeded()` builtin, and `predicate` is bodiless/ top-level-only.
  `and`/`or`/`bool_not`/`match` also yield `Bool` but don't apply to a raw scan.
- **Goal-native `def`** — a `def` whose body *is* the goal expression
  (`def has_prefix(s: Str): Int { s ? match("pre") }`, or a `; ()` unit tail) compiles today
  (`compiler.cpp:3193–3201`); block failure propagates as goal failure. Use it where only
  *success/failure* is consumed — `if`/`while`/`&`/`|`/`not`/decl-level guard positions — and the
  `Bool` was a materialization artifact. **This is the real move from Boolean logic to goal logic:**
  keep value-consumed classifiers `def:Bool`; convert condition-only ones to goal-native defs where
  it removes a materialization artifact.
- **Ambient scan-fragment `def`** (owner ruling, §3/§4) — `def is_digit(): Int { any(DIGITS) }`
  takes *no subject param*; its scan reads whatever `?`/`scan` frame the caller opened (dynamically
  scoped `d.scan` rank on `home`, `vortex_vm.cpp:1227–1610`). Valid only inside an open frame — bare
  use fails closed (`tail == home` → no subject → fail). This is the idiomatic form for char-class
  vocabulary: the subject attaches at the composition site (`c ? is_digit()`), not in the def
  signature. **P0-verified** (`AmbientScanFragmentSurvivesMemberCallBoundary`): the ambient frame
  survives the member-call `RunCall` boundary in goal positions — `s ? is_x()` guards,
  `scan s with { is_x() & … }`, and value-position `let` all compose. **Condition position (P0
  follow-up, landed):** member `def` calls are admitted in `if`/`while` conditions — the checker's
  `ImpureCondition` is the semantic purity gate (host ops and `run` stay compiler-refused), and
  `RunCall`/`RunResume` compose under the condition's `Choice`+`cut`.
  `MemberDefCallsComposeInIfConditions` covers the direct call, `s ? is_x()` hit/miss,
  `scan s with {…}`, and bare-fragment fail-closed forms — so the
  `if c ? is_x() then true else false` Bool-materialization now wraps member-def fragments.

**The `== false` trap (corrected):** `==`/`!=` yield the *right operand's value* on success and
*fail* on mismatch (`compiler.cpp:3156–3160`) — so `X == false` can never produce `true`; it is a
goal-position idiom, not a negation. Two live defs are already broken by it:
`should_trigger_restoration` (`mind.vagent:286–288`, doubly inverted) and
`arbitrate_scored_candidate` (`arbitration.vagent:122`, dead then-block → unconditional `false`).
Both sit in P-R6 scope; the audit must cover **producer-side** `== false`/`!= true`/`!= false`
inside def bodies, not just callers (`!= false` is the same goal-trap shape — zero occurrences
today, but the audit pattern list must name it), and the fail→`false` delta is identical only in
*goal* positions — it flips in *value* positions (`let`/arg/`return`/match-scrutinee/`emit`/
`and`/`or`/contracts).

These classifiers are not BDI goals — a char-class test is not a `predicate` fact, `goal` objective,
or `plan`. Forcing them into goal decls would be wrong. The refactor for value-consumed classifiers
is WS1+WS2+WS3; condition-only ones additionally get the goal-native form where it removes a
materialization artifact.

### 6b. Belief/query `def`s → real goal forms — honest Phase-5 spec

The substrate exists but the conversion is **under-specified and partly blocked**; this is the
done-condition, not a commitment to a single target.

**Per-def fate table** — the candidates do not share one fate:

| def                                                        | real nature                                               | fate                                                                                                                                   |
| ---------------------------------------------------------- | --------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------- |
| `can_trigger_plan`                                         | pure `==` over two params (`mind.vagent:273–276`)         | not belief-layer — `match`/inline per WS3                                                                                              |
| `match_belief`/`match_pattern_triple`                      | hand-rolled unification                                   | *deleted* by `?var`/`_` patterns once available — not converted                                                                        |
| `evaluate_maintain_condition`/`should_trigger_restoration` | the maintain-`holds` machinery (`executor.cpp:3141–3249`) | repair/delete, not conversion; fix the `== false` bug (§6a)                                                                            |
| `assert_fact`/`retract_fact`                               | slot-table write/mutate (`mind.vagent:80–199`)            | write/mutate — `believe`/`forget` host verbs or §7.2-fork list mutation; clause-bank side, gated on 5.2 + the member-def host-verb fix |
| `holds_fact`/`query_pattern`/`query_belief_object`         | value-returning belief queries                            | need a *query* lowering that doesn't exist (`findall`/`believes` are phantom)                                                          |

**What lowers today vs what's phantom:**

- Landed: `predicate` facts; `believe Term` agent-member initial-belief declarations
  (`parser.cpp:889–895`, `DeclKind::Belief`); `believe`/`revise`/`forget`/`tell`/`untell` *actions*
  (spine bodies only); `on ±fact(?x)`/`holds believes p(?x)` handlers+clauses; `await <predicate>`
  (`executor.cpp:1603–1632`); `key` params.
- Phantom (checker-admitted, compiler-refused — same class as `bal`/`tab_end`):
  `believes`/`findall`/`for believes`/scalar `believes` (`compiler.cpp:2218–2224`). `forget ?var` is
  a different refusal stage — checker-admitted (`checker.cpp:3010–3015`) but marshal-refused:
  `LogicVariable` hits `marshalTermExpr`'s default (`marshal.hpp:106–111`) via `decls.cpp:1146`.
- `holds` is maintain-goal-clause-only; `on ±fact` reacts to changes, doesn't answer queries;
  `holds believes` is existential, `from self`-only, no readback (`executor.cpp:3208–3223`,
  `decls.cpp:1735–1747`).
- `predicate`/`question`/`event`/`record` are **top-level-only** — conversion must relocate them out
  of the agent (§2 matrix).

**Doc-vs-landed divergences to honor** (`meta.cpp`/`executor.cpp` reality, not the docs): `revise`
has three semantics across doc/meta/executor; `untell` is exact-term `forget` not source-removal;
`d.source` is one `{peer,turn}` record; `believe` never dedups; `?var` captures scalar-leaf
`CellValue`s only (compound args capture lossy functor-name strings); intentions ride `d.vars`
records.

**Sentinel returns are Phase-5 `Opt` cleanup candidates** (house rule: no sentinels in APIs):
`query_belief_object`→`""` (`mind.vagent:248`), `get_intention_state`→`"unknown"`
(`arbitration.vagent:204`), `get_intention_step`→`-1` (`arbitration.vagent:212`),
`lookup_kind`→`"unresolved"` (`resolve.vagent:129`) — each becomes `Opt<T>` when its def's fate
lands, not before (the `?`/`!` unwrap forms are what make that expressible).

**The §7.2 fork (decision required):** harmonization §7.2's `mind.vagent` case study prescribes a
*cheaper* target — `[Belief]` list + `Opt`-returning defs + `on QueryBelief` event-reply — using
`for`/`match`/`Opt`/`++`/`return` that lower *today*, vs the clause-bank gated on 5.2 + unbuilt
query lowering. **Decision rule:** prefer §7.2's list+`Opt`+event-reply for read-only belief
queries; reserve the clause bank for write/mutate (`believe`/`revise`/`forget`) once 5.2 dispatch
and agent-cell binding land.

**Residual — latent bug, now a loud refuse:** belief host verbs inside a member `def` used to emit
a silent `()` (Unit) stub — `emitDeclHead` is always invoked `stubIsBoolean=false` on this path —
with the `image.stubbed` audit suppressed (`decls.cpp:1869–1904,243`) — member-def `emitSpine` is
never invoked and member-def fragments lack agent-cell binding (`$owner` only for skill/behavior
walks; `MetaRuntime::believe` fails without `binds_.agentCell`, `meta.cpp:1078–1081`). **Fixed
(correctness half):** the `Method`/`Answer` lowering path now refuses any body
`bodyHasHostVerb` flags before `emitDeclHead`, so the gap surfaces as an `InvalidDeclaration`
diagnostic instead of a silent wrong-typed stub (`MemberDefHostVerbBodyRefusesNotStubs`). The
member-def *spine* itself — running those verbs, not just refusing them — remains the §5.2
residual and still gates WS4b.

This is **Phase-5**, sequenced after 5.2 dispatch + agent-cell binding — the gap is integration, not
substrate (`meta.cpp:967–1149,1364–1419`).

### Concrete near-term goal-form wins (mechanical, in-scope)

- `evaluate_precondition` (arbitration) is an **identity function with zero callers** — mark
  `// reserved`, don't inline (nothing calls it).
- Thin `should_*`/`is_*` wrappers that are `if x then true else false` over another `def` — inline
  or `match` per WS3.
- `is_keyword`'s 30-way goal-alternation spins ~30 choice points; `match` StrLit arms is the
  Tier-2-clean, zero-cell, real-`Bool` version — and the arm set must be reconciled against the
  69-word `isReservedWord` oracle (`token.cpp:9–79`), not kept at the stale 30.

______________________________________________________________________

## 7. Cross-cutting corrections (fold into the workstreams)

Surfaced by the survey **and** Round-1 critique — fix while touching each file:

- **Stale R1 vocabulary** — `ast.vagent` classifiers use invented tags (`lit.cell`, `dot`, `scan`,
  `decl.method`, `decl.param`) and `kind_tag_id` ordinals diverging from `kR1AstKinds` (**91**
  canonical tags, `r1_ast.hpp:13–115`); `expand.vagent:54` uses invented `"paren"`; `decls.vagent`
  uses invented `decl.method`/`decl.behavior_use` (real: `decl.fn`/`decl.behavioruse`) while
  `classify_decl_kind` emits `decl.method`/`decl.behavior`/`decl.module`/`decl.import`/
  `decl.unknown` — **plus invented `stmt.*`/`decl.unknown` tags with no `kR1AstKinds`/`DeclKind`
  counterpart** — module/import are program-level, marshalled as bare `"import"` cells;
  `checker.vagent` `is_meta_reserved` has 15 arms covering 13 of the 24-name `isStdMetaReservedName`
  oracle (`checker.cpp:147–157`, missing 11, `reify`/`validate` extra though `kVerbs` members),
  `is_impure_call` misses ~14, `is_bitwise_op` lists nonexistent `^`/`<<`/`>>`, and `infer_*`
  returns semantically-wrong types (comparisons→`"Bool"` not operand-type; `not`→`"Bool"` not
  `Unit`; goal `&`/`|` as bitwise).
- **`operator_precedence` `?`=8** inverts spec (level 2) and the table misses
  `<-`/`??`/`or`/`and`/`..`/`to`/`by`/`++` — a stale copy; make canonical.
- **Deprecated `on Event [guard]` brackets** in the two live files (`compiler.vagent:62,77`;
  `coordinator.vagent:56,63,72,78`) → migrate to `where guard` (canonical) or record deferred with
  reason.
- **Cargo-culted `import` gates** in lexer/parser/others — trim to *referenced* symbols or document
  why the gate needs the set; the audit needs exact per-file used-name sets. Note `subject`/`pos`/
  `scan` **are** real `std:goal` exports (`vortex_stdlib.cpp:5633–5687`) while `move`/`match`/`any`/
  `many`/`tab`/`upto`/`find` are compiler-lowered scan builtins behind the same gate — don't drop a
  name that's actually referenced. `std:meta`/`std:compiler:*` also carry unused names.
- **`emitter.vagent` opcode tables stale** — 57 entries vs the live **68**-`OpcodeKind` enum (57
  non-scan ops, ordinals 0–56, + 11 `Scan*` ops, 57–67; `kLastOpcodeKind`=67 is the last *ordinal*,
  not the count — `vortex_vm.hpp:28–143`); the gap is the `Scan*` range; `opcode_kind` unknown→`0`
  collides with `#ADD`; `emit_*` defs hardcode opcode ints (a **third** opcode mapping — consolidate
  to the `opcode_*` tables). `#NAME`s are invented, so "regenerate from enum" is not literal — mark
  tables generated-by-hand.
- **`byte_at`/`str_slice` 0-based exceptions** and the **`byte_at` type split** (`U-1`) — recorded
  so no one "fixes" indexing or relies on unwrap forms.
- **`#` is not a VAgent comment**; canonical vocabulary records `//`/`/* */`.
- **`match`-arm `where` guards are strictest** (single `l cmp r`); don't put compound guards there.
- **Two source-comment bugs** the survey missed (architect-M9) — catalog during P2.

______________________________________________________________________

## 8. Phasing & verification gates

| Phase                        | Scope                                                                                                                                                                                                                                                                                                                                                                                                                                                             | Gate                                                                                                                                                                                                                                                             |
| ---------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| **P0 — probes**              | New `TEST()`s firing member defs via `agent { on Ev { … } }`: (a) `match` in member-def position, (b) `Map` mutation in member-def, (c) sibling helper call, (d) **ambient scan-fragment** — `s ? is_x()` where `is_x` is a member def whose body is bare `any(SET)`, incl. inside `scan s with {…}` (proves `d.scan` composition through the call boundary). `byte_at` probe **dropped** (unviable). Each probe has a stated fallback (defer idiom to post-5.2). | **landed** — all four green in `VagentExecutorTest` + `MemberDefCallsComposeInIfConditions`. Surfaced `m.set` checker gap (fixed, `checker.cpp`) + If/While-condition `RunCall` boundary (fixed, `compiler.cpp` preflight — §6a).                                |
| **P1 — WS1+WS2 foundation**  | Add `diagnostics()`-clean baseline for the 11 pass modules; scan-fragment idiom in **lexer.vagent** only — `is_*`→ambient `any(SET)` defs + charset `var`s, `is_x(c)`→`c ? is_x()` call sites, `scan_*` inlined, Track-A materialization where `Bool` consumed                                                                                                                                                                                                    | **landed** — `StdlibPassModulesStayDiagnosticsClean` (11 modules × `compileArtifacts` + `parseProgramToR1`) + `LexerScanFragmentShapesRunInMemberDefs`; lexer on ambient `any(SET)` defs + SCREAMING charset vars (`screaming()` Field admission, `checker.cpp`) |
| **P2 — WS3 mechanical**      | All literal→literal dispatch → `match`+`_ =>`; `Map` only where priced; fix stale vocab, `?`=8, opcode wildcard, `[guard]`→`where`, import trimming, dead-code `// reserved` marking                                                                                                                                                                                                                                                                              | per-file checker-clean; deliberate fixes documented                                                                                                                                                                                                              |
| **P3 — WS2 Track A rollout** | remaining `let res := …; if res>0` wrappers → goal-position `s ? is_x()` (dominant) or `if <scan> then true else false` where `Bool` consumed (§6a); parser.vagent mirrors lexer canonical tables                                                                                                                                                                                                                                                                 | checker-clean; **caller + producer** `== false`/`!= true`/`!= false` audit; post-conversion "total Bool" contract written                                                                                                                                        |
| **P4 — WS1 cross-file**      | parser.vagent dedup vs lexer canonical sets; canonical vocabulary appendix (Appendix A) generated from C++ oracles                                                                                                                                                                                                                                                                                                                                                | checker-clean; divergence list empty                                                                                                                                                                                                                             |
| **Deferred — WS4b**          | belief/intention/scope stores → per §6b's fate table + §7.2-fork decision; *not* a single clause-bank target                                                                                                                                                                                                                                                                                                                                                      | blocked on 5.2 dispatch + agent-cell binding + member-def host-verb fix (not substrate)                                                                                                                                                                          |
| **Deferred — Track B / U-1** | `byte_at` predicates                                                                                                                                                                                                                                                                                                                                                                                                                                              | blocked on `byte_at`/`str_to_int` type unification (U-1); `str_slice` shares only the 0-based indexing convention, no type split                                                                                                                                 |
| **Deferred — Track C / U-2** | `str_contains`/`char_in_set` builtin                                                                                                                                                                                                                                                                                                                                                                                                                              | optional C++ work                                                                                                                                                                                                                                                |

Every phase is independently committable; P0 unblocks the risky idioms before broad rollout. Nothing
here changes C++ *compiler* code — it is `.vagent`-source changes plus new `TEST()`s added to the
existing `tests/xuzz/vagent_executor_test.cpp` (the sanctioned way to fire member defs; no
engine/compiler C++ is modified).

______________________________________________________________________

## 9. Open decisions for review

1. **`?` scan operator — RULED (owner): keep for now.** `s ? scan_expr` stays; not removed. The
   sigil-overload concern (`?var`/`opt?`/`??`/`?.`/`?` scan) is recorded but deferred — "more
   pressing issues." `scan s with {}` (P33 Form A) is the recommended multi-statement form. This
   refactor removes the *Bool-wrapper idiom*, not the operator. (`U-3`)
1. **Char-class end-state** — ambient `is_*` scan-fragment defs + charset `var`s now (**RULED,
   owner**: `in_class`/`scan_class`/`scan_*` helpers dropped — `any(set)` reads the ambient `d.scan`
   frame, subject attaches via `s ? goal`, bare use fails closed); `byte_at` ranges after `U-1`;
   `str_contains`/`char_in_set` builtin (`U-2`) as the clean target. Confirm the sequencing.
1. **`match` vs `Map` split** — confirmed: `match` for all literal→literal/tag dispatch; `Map` only
   for mutable/name→value, priced or agent-`var`-hoisted.
1. **Slot tables → real substrate** — deferred to Phase-5 (gap is 5.2 dispatch, substrate exists in
   `meta.cpp`); `Map<Int,…>` conversion removed as infeasible.
1. **Canonical vocabulary ownership** — Appendix A generated from C++ oracles now; a
   `std:chars`/`std:scan` manifold module once 5.2 lands.
1. **Belief-query target fork (§6b)** — harmonization §7.2's `[Belief]` list + `Opt`-defs +
   `on QueryBelief` event-reply (lowers today) vs the clause-bank gated on 5.2 + unbuilt query
   lowering. Decision rule proposed in §6b; confirm before any WS4b work.
1. **Member-def host-verb silent stub (latent C++ bug, out of `.vagent` scope)** —
   `believe`/`revise`/`forget`/`tell`/`untell`/`adopt`/`await`/`achieve` inside a member `def` emit
   a `()` (Unit) stub — `emitDeclHead` is always invoked `stubIsBoolean=false` on this path — with
   `image.stubbed` suppressed (`decls.cpp:1869–1904,243`). This is a `decls.cpp`/`emitSpine` gap,
   not a `.vagent` change — it needs its own `P<k>` proposal in the metacircular plan, not this
   register. **Correctness half landed:** the `Method`/`Answer` path now refuses `bodyHasHostVerb`
   bodies loudly (`InvalidDeclaration`) rather than stubbing silently; the member-def *spine* that
   would actually run the verbs is still the open §5.2 residual this register tracks.

______________________________________________________________________

## 10. Proposal Register

Every change to existing `.vagent` files is tracked here (`P-R<k>` — the `P-R` namespace continues
the register after the companion plans' P26–P39, and numbering may extend past P-R8), per the
standing rule. None modifies C++ engine/compiler/runtime — only `.vagent` sources and new `TEST()`s
in `vagent_executor_test.cpp`.

| Prop     | Files touched                                                    | Change                                                                                                                                                                                         | Why not in caller/compiler                                                         | Cost                    | Fallback                                |
| -------- | ---------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------- | ----------------------- | --------------------------------------- |
| **P-R1** | `stdlib/lexer.vagent`                                            | scan-fragment idiom — `is_*`→ambient `any(SET)` defs + charset `var`s, `is_x(c)`→`c ? is_x()` call sites, `scan_*` inlined; `is_keyword`/`next_token_*`→`match`; `// reserved` dead-marking    | helpers are agent-scoped; can't live in C++ without changing the scaffold contract | low; checker-clean gate | revert file; defs are uncalled today    |
| **P-R2** | `stdlib/parser.vagent`                                           | same scan-fragment idiom + `is_*`/`operator_precedence`→`match`; `classify_*` **redesigned** against real `kR1AstKinds` (not converted); `?`=8 + missing-op fix; canonical tables mirror lexer | ditto                                                                              | low                     | revert file                             |
| **P-R3** | `stdlib/ast.vagent`                                              | classifiers → `match`; fix invented tags → `kR1AstKinds` (91); `kind_tag_id` ordinal redesign                                                                                                  | kind vocabulary is manifold data, belongs in-module                                | low                     | revert file                             |
| **P-R4** | `stdlib/checker.vagent`                                          | `is_*`/`infer_*` classifiers → `match`; fix `is_meta_reserved`/`is_impure_call`/`is_bitwise_op`/`infer_*` semantic divergence                                                                  | semantic tables are module data                                                    | low                     | revert file                             |
| **P-R5** | `stdlib/emitter.vagent`                                          | `opcode_*`/`emit_*` → `match`; fix 57→**68** staleness, `#ADD` collision, third opcode mapping                                                                                                 | opcode vocabulary is manifold data (`mintOpcode`)                                  | medium (largest table)  | revert file                             |
| **P-R6** | `stdlib/{decls,expand,fragment,resolve,mind,arbitration}.vagent` | classifiers/dispatch → `match`; fix invented tags/`SystemDimensions` re-encode; **repair `== false` bugs** (`should_trigger_restoration`, `arbitrate_scored_candidate`); `// reserved` marking | ditto                                                                              | low–medium              | revert files                            |
| **P-R7** | `stdlib/{compiler,coordinator}.vagent` (live)                    | `[guard]`→`where guard` migration only                                                                                                                                                         | canonical guard form                                                               | trivial                 | revert; re-verify the two tested agents |
| **P-R8** | `tests/xuzz/vagent_executor_test.cpp` (new TESTs)                | P0 probes: `match`/`Map`/sibling-call/**ambient `any`-in-def via `s ?`+`scan with`** in member-def via `on`-firing agents                                                                      | probes need C++ harness to fire member defs                                        | low                     | drop probes; defer idioms               |

**Fallback for all:** every `.vagent` module is an uncalled scaffold today, so a bad refactor cannot
regress runtime behaviour — worst case is a checker diagnostic, reverted per-file. The two live
files (`compiler`, `coordinator`) are touched only by P-R7's trivial guard migration, re-verified by
their existing tests.

______________________________________________________________________

## Appendix A — Canonical vocabulary contract (P4 deliverable)

Generated from C++ oracles — **never hand-counted** — this is the single source the stdlib modules
converge on and the contract a future `std:chars`/`std:scan` module owns once 5.2 lands. Each entry
names its oracle so drift is detectable.

**P4 verification (mechanical, not hand-counted):** `kR1AstKinds` = 91 tags — `ast.vagent`'s
`kind_tag_id` table diffs **identical** to the oracle; `OpcodeKind` = 68 enumerators (0–67) —
`emitter.vagent`'s `#NAME`→ordinal table is contiguous 0–67 and each ordinal semantically matches
the C++ enum at that position (incl. `Scan*` 57–67); `isReservedWord` = 69 words — `lexer.vagent`'s
`is_keyword` diffs **identical** (incl. capitalized `Map`). `parser.vagent`'s invented `stmt.*` tags
and `decl.unknown`/`stmt.expr` fallbacks are reconciled: statements now emit bare canonical tags
(`let`/`emit`/`tell`/…), `var` reclassified to `decl.field`, unrecognized keywords return `""`.
Remaining intentional subsets: `is_decl_keyword`/`is_stmt_keyword` are context classifiers, not the
full 69-word partition (Appendix A owns that partition).

| domain                    | oracle                                                                                    | notes / traps                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                 |
| ------------------------- | ----------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| R1 AST kinds              | `kR1AstKinds` (`r1_ast.hpp:13–115`)                                                       | **91** tags — stdlib `kind_tag_id` verified identical; statements are bare expr tags (no `stmt.*` ns); module/import are program-level, marshalled as bare `"import"` cells (`parser.cpp:330–333`)                                                                                                                                                                                                                                                                                                                                                            |
| opcodes                   | `OpcodeKind` (`vortex_vm.hpp:28–143`)                                                     | **68** enumerators — 57 non-scan (0–56) + 11 `Scan*` (57–67); `kLastOpcodeKind`=67 is last *ordinal*                                                                                                                                                                                                                                                                                                                                                                                                                                                          |
| keywords / reserved words | `isReservedWord` (`token.cpp:9–79`)                                                       | **69** words — `lexer.vagent` `is_keyword` verified identical (incl. `Map`); `is_decl_keyword`/`is_stmt_keyword` remain intentional context subsets, not the full partition                                                                                                                                                                                                                                                                                                                                                                                   |
| scan builtins             | `checker.cpp:1114–1123` (admitted) vs `compiler.cpp:313–315,4230–4285` (lowered)          | lowered set is **9** — `tab move match many upto any find pos subject`; `subject`/`pos`/`scan` are also real `std:goal` exports (`vortex_stdlib.cpp:5633–5687`); **`bal`/`tab_end` are phantom** (admitted, no lowering → `compiler.cpp:4288`)                                                                                                                                                                                                                                                                                                                |
| scan state                | `vortex_vm.cpp:1227–1251,1272–1614`                                                       | `d.scan` rank on `home` is the **ambient** scan stack — `ScanPush`/`ScanPop` bracket `?`/`scan`; every scan builtin reads `rankTail(home, d.scan)`; **subject is never an argument**; bare scan goals outside a frame fail closed (`tail == home` → no subject → fail); `s ? goal` is the universal attachment form; **query ops are read-only** — `any`/`many`/`match`/`upto`/`find`/`pos`/`subject` yield positions without advancing the cursor; only `tab`/`move` `writeValue` it (`vortex_vm.cpp:1301,1340`) — so `is_a() & is_b()` tests one char twice |
| scan semantics            | `vortex_vm.cpp:1390–1555`, `vortex_stdlib.cpp:5064–5067`                                  | **`find`/`upto` are first-result-only, NOT Icon's resumable generators** — single result, no re-choice opcode (vs `std:goal/to`'s `#GOAL_TO_RECHOICE`); `upto` used once bounded (`lexer.vagent:185`), `find` nowhere; **`many` fails on an empty run** (`vortex_vm.cpp:1424–1431`) — Icon-faithful, and what makes the `\| ""` fallback load-bearing                                                                                                                                                                                                         |
| belief names              | `checker.cpp:2956–2984` vs `compiler.cpp:2218–2224` + `marshal.hpp:106–111`               | **`believes`/`findall`/`for believes`/scalar `believes` are phantom** — checker-admitted, compiler-refused; **`forget ?var` is marshal-refused** instead — `LogicVariable` hits `marshalTermExpr`'s default via `decls.cpp:1146`                                                                                                                                                                                                                                                                                                                              |
| char classes              | C++ scanner char handling (`lexer.cpp`/`token.cpp`) + `is_*` defs as *surface* vocabulary | canonical sets incl. the `is_whitespace`(no `\n`)/`is_space`(has `\n`) divergence to resolve; `#` is a *target*-language comment, VAgent uses `//`/`/* */`; charset `var`s use SCREAMING_CASE (new convention vs lowercase house vars)                                                                                                                                                                                                                                                                                                                        |
| precedence                | `agent-language.md:1387–1401`                                                             | 13 levels; `?` scan at level 2 — above assignment (`:=`/`<-`), below choice (`\|`) and every other binary op                                                                                                                                                                                                                                                                                                                                                                                                                                                  |
| sigil cluster             | `agent-language.md` unwrap/scan sections                                                  | `?var` logic var, `opt?` soft unwrap, `??` coalesce, `?.` safe-nav, `?` scan, postfix `!`/`?` disambiguation (`agent-language.md:1752–1757`)                                                                                                                                                                                                                                                                                                                                                                                                                  |
| escapes / literals        | lexer/parser sources                                                                      | `cells"…"` adjacency, `@<id>` MicroVersion literals, the escape set                                                                                                                                                                                                                                                                                                                                                                                                                                                                                           |

**Semantic caveats to carry into any `std:chars`/`std:scan` design:** `find`/`upto` non-generator
semantics (a resumable-generator form is future work, not planned); `byte_at` 0-based + `U-1` type
split; `pos` 1-arg lowering is checker-unreachable dead code (`checker.cpp:1123` 0-arity vs
`compiler.cpp:4264–4277`); `operator_precedence` `0`-sentinel could be `Opt<Int>` under P32. For the
char-class helpers specifically: `any(set)` tests only the frame's current position without
advancing the cursor — consumption needs `tab`/`move` and runs need `many` composition inside the
same frame; charset membership is O(len(set)) per call — the motivation for a typed set primitive
(Track C); `c ? any(set)` alone is the complete condition-only form — the older
`c ? any(set) & true | false` decoration is semantically inert (`| false` fails via the Bool gate,
`compiler.cpp:3004–3008`) and never yields `false`; and `tab(many(set)) | ""`'s tail is a *total*
empty-string fallback (`many` fails on empty run) — dropping it makes the scan fail instead of
yielding `""`.
