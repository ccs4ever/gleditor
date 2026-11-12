# VAgent Stdlib Refactoring — Implementation Plan

|           |                                                                                               |
| --------- | --------------------------------------------------------------------------------------------- |
| status    | implementation plan (revised post Round-1 vortex critique — see `…-review/r1-disposition.md`) |
| companion | `design/vagent-self-hosting-migration.md`,                                                    |
|           | `design/vagent-harmonization-and-missing-features-implementation-plan.md`,                    |
|           | `design/vagent-agent-language.md`, `design/vagent-language-harmonization.md`                  |
| scope     | `apps/common/xanadu/vagent/stdlib/*.vagent` — the 13 self-hosted pipeline/cognitive units     |
| baseline  | worktree `metacircular-compiler`, post `ResolveIdentsPass` (`1ddc3a37`)                       |
| proposals | see §10 Proposal Register (`P-R1`…`P-R7`)                                                     |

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
   makes the cross-file *definitions* consistent via a canonical vocabulary appendix (§3.4)
   generated from C++ oracles, not hand-counts.

______________________________________________________________________

## 2. Verified language facts (corrected per Round-1 critique)

These are the idioms the refactor converges on; each is confirmed against the checker/compiler/tests
and the harmonization docs, not assumed.

- **Comparisons are not `Bool`.** `==`/`!=`/`<`/`<=`/`>`/`>=` return the *operand* type
  (`Str==Str`→`Str`, `Int>=Int`→`Int`), **except** `MicroVersion` comparisons which yield `Bool`
  (`checker.cpp:2424–2439`). A `Bool` value is produced only by `if … then true else false`, a
  `def … : Bool` return, a `match` arm, or a `predicate`/`goal` succeed-fail. `and`/`or` are the
  eager Tier-2 `Bool→Bool` ops and *require* `Bool` operands (`#BOOL_AND`/`#BOOL_OR`,
  `checker.cpp:2457+`); `&`/`|` are Tier-3 **goal choice-point** conjunction/alternation, not
  Boolean logic. `not` is goal-directed negation yielding `Unit` (not `Bool` negation);
  `bool_not(b)` is the `Bool→Bool` builtin. Prefix `!` is generation/force-unwrap, postfix `!` hard
  unwrap, postfix `?` soft unwrap, `??` null-coalesce, `?.` safe-nav.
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
  `m.get/has/keys/len/values`, `for (k,v) in m`; key domain includes `Str`/`Int`/`Bool`/`Cell`.
  `List<T>` is read-only (`xs[k]:=v` refused, `compiler.cpp:1052–1066`); `m[k].field := v` is
  refused (assignment LHS is `Identifier`/`Index` only, `compiler.cpp:1041–1045`). `m[k]`→`Opt<V>`
  today, but a **tripartite lookup rule is pending** (bare `m[k]`→assertive `V`, `m[k]?`→soft,
  `m.get(k)`→`Opt`) — so `m.get(k) ?? default` is the future-proof spelling. **A `Map` literal
  inside a `def` body re-emits `#MAP_CREATE` + N×`#MAP_SET` + AVL cell churn per call**
  (`compiler.cpp:4393–4425` → `vortex_stdlib.cpp:4320–4470`) — strictly worse than `match` for
  constant dispatch; hoist to an agent `var` or use `match`. **Zero uses in stdlib.**
- **`?` is the goal-directed scan operator** (`subject ? scan_expr`), retained as P33 Form B
  alongside `scan subject with { ... }` Form A (the only `scan` keyword form; both lower to
  `Binary "?"`, `parser.cpp:1550–1561`). Precedence level 2, non-associative, below every other
  binary op (`agent-language.md:1387–1401`). Operands: checker-admitted
  `tab move tab_end find match upto many any bal subject pos` (`checker.cpp:1114–1123`); the
  compiler lowers only `tab move match many upto any find pos subject`
  (`compiler.cpp:313–315,4230–4285`) — **`bal`/`tab_end` are phantom** (admitted, no lowering,
  cannot compile). `subject`/`pos`/`scan` are additionally real `std:goal` exports
  (`vortex_stdlib.cpp:5633–5687`); the rest are compiler builtins behind the `import std:goal (…)`
  capability gate. Postfix-`?` vs infix-`?` disambiguation: a postfix `?` is soft unwrap only when
  the next token cannot start an operand — `opt? - 1`, `opt? (e)`, `opt? !e`, `a?[1]` parse as
  *scans*; unwrap-then-index needs `(opt?)[1]` (`agent-language.md:1752–1757`).
- **Goal decls**: `predicate name(args)` is a *top-level fact with no body*;
  `goal … achieve|perform|maintain { succeed when|drop when|holds }` is a top-level BDI objective;
  `plan … for Goal { case…=> }` is an agent/behavior *member*;
  `believe`/`revise`/`forget`/`tell`/`untell` are *actions*; `holds` is a goal *clause*;
  `on +fact`/`on -fact` are belief *handlers*. `on Event` accepts both `where guard` (canonical) and
  deprecated `[guard]` (`parser.cpp:637–649`) — the two live files still use brackets.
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
| `is_whitespace`  | lexer:11–14  | `" \t\u{0d}"` (no `\n`)                   | `next_token_*` (dead chain)         |
| `is_newline`     | lexer:16–19  | `"\n"`                                    | none                                |
| `is_ident_start` | lexer:21–24  | `a-zA-Z_`                                 | `scan_ident`/`next_token_*`         |
| `is_ident_part`  | lexer:26–29  | `a-zA-Z_0-9`                              | none                                |
| `is_digit`       | lexer:31–34  | `0-9`                                     | `next_token_*`                      |
| `is_hex_digit`   | lexer:36–39  | `0-9a-fA-F`                               | none                                |
| `is_space`       | parser:18–21 | `" \t\n\u{0d}"` (**diverges — has `\n`**) | none                                |
| `is_digit`       | parser:23–26 | `0-9`                                     | none — verbatim dup of lexer        |
| `is_alpha`       | parser:28–31 | `a-zA-Z_`                                 | none — same set as `is_ident_start` |

Seven copies of the scanner shape `src ? (tab(many(SET)) | "")`:
`scan_ident`/`scan_digits`/`scan_hex_digits` (lexer:41–51), `scan_whitespace`/
`scan_identifier`/`scan_digits` (parser:33–43) — `scan_identifier`≡`scan_ident`,
`scan_digits`≡`scan_digits` verbatim across modules. Two divergent whitespace-skip algorithms
(`lexer.skip_whitespace_and_comments` recursive + `#`-comments vs `parser.skip_whitespace` one-shot,
no comments). `#` is **not** a VAgent comment (`//`/`/* */` only) — it is a comment in the *target*
language the lexer scans, which the canonical vocabulary must record.

### Plan

1. **Within each agent, collapse the shape to one parameterized helper.** Member defs may call
   sibling member defs, so introduce `in_class(c, set)` / `scan_class(src, set)` and reduce each
   `is_*`/`scan_*` to a one-line wrapper — *keeping `?`-scan* (the owner ruled `?` stays; this is
   the only parameterized membership form). Canonical end-state shape:

   ```vagent
   def in_class(c: Str, set: Str): Bool {
     if c ? any(set) then true else false    // if→Choice yields false on scan-fail (§4 Track A)
   }
   def is_digit(c: Str): Bool { in_class(c, "0123456789") }
   ```

1. **Fix the cross-file divergences** — bugs, not style: `is_whitespace`(lexer, no `\n`) vs
   `is_space`(parser, has `\n`); the two whitespace-skip algorithms (pick the better — the recursive
   comment-aware one — and note `#` is a *target*-language comment, not VAgent's); the
   overlapping-but-not-disjoint keyword vocabularies (`is_keyword` ~30 `|`-disjuncts vs
   `is_decl_keyword`/`is_stmt_keyword`). Record **one canonical char-class + keyword table** in
   §3.4.

1. **Dead code — reframe, don't delete.** With no `on` clauses, *every* scaffold def is uncalled;
   they are the spec of future passes, not drift. Classify transitively: defs reachable only through
   dead roots are marked `// reserved — awaiting 5.2 dispatch`, kept identical to their C++
   counterparts; the only true removals are verbatim cross-file duplicates subsumed by the canonical
   vocabulary. Do **not** delete `next_token_*`/ `skip_*` roots (cascades) or "every def in
   parser.vagent" (false — `is_binary_operator`→`operator_precedence`).

1. **Canonical vocabulary appendix (§3.4)** — generated from C++ oracles (`kR1AstKinds`, `kVerbs`,
   `OpcodeKind`, keyword lists), recording char sets, keyword tables, comment syntax (`//`,`/* */`),
   `cells"…"` adjacency, `@<id>` MicroVersion literals, the escape set, and the sigil cluster — the
   contract a future `std:chars`/`std:scan` module owns once 5.2 lands, and the antidote to
   hand-count drift.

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

### Plan — corrected per critique

**Track A — genuine scanning keeps `?`, drops the `let`-init wrapper.** Where a Bool is needed from
a scan, write the minimal idiom — the `if`→`Choice` else-arm returns `false` correctly:

```vagent
if c ? any("0123456789") then true else false
```

Callers that previously relied on goal-failure semantics (`== true` guards) must be audited — the
def now returns `false` where it used to fail; that is the *intended* fix but is a semantic change
to record.

**Track B — `byte_at` char-code predicates: REMOVED (was unviable).** The committed sketch could not
compile: `byte_at` is `Opt<Int>` to the checker but `Int` to emitter preflight, so `?`-unwrap is
refused, `== none` is a `TypeMismatch`, and OOB `ByteAt` backtracks not `none`. This is the already
decision-blocked inconsistency (`…implementation-plan.md:1717–1728`, `U-1`). **Contingent form**
(only after `U-1` unifies the type): a corrected sketch using the `fragment.vagent:64–80` idiom —
keep `Opt`, test `!= none`, hard-unwrap `!` inside the branch, or
`match byte_at(c,0) with { none => false, ?code => … }`. Until then char-class membership stays on
`in_class`-on-`?`.

**Track C — optional `str_contains`/`char_in_set` builtin (deferred, `U-2`).** The clean long-term
fix is a `Str,Str→Bool` membership primitive so char classes stop being hand-rolled. C++
compiler/runtime work — out of this plan's committed scope; recorded as the end-state the `in_class`
helpers approximate.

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

| function                                                                                                                   | file:lines      | branches  | dispatches on                   | wildcard semantics                                                                                                                                                                  |
| -------------------------------------------------------------------------------------------------------------------------- | --------------- | --------- | ------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `opcode_kind`                                                                                                              | emitter:18–77   | 57        | `"#ADD"`… → Int                 | `_ => fail` (was silent `0`=`#ADD` collision)                                                                                                                                       |
| `opcode_name`                                                                                                              | emitter:79–138  | 57        | Int → `"#NAME"`                 | `_ => fail`                                                                                                                                                                         |
| `emit_binary_opcode`                                                                                                       | emitter:140–157 | 15        | op → opcode name                | `_ => fail`; remove dead `"&&"`/\`"                                                                                                                                                 |
| `emit_unary_opcode`/`is_jump`/`is_terminal`                                                                                | emitter         | ~         | op → opcode/bool                | `_ =>` per site                                                                                                                                                                     |
| `is_literal`/`is_expr`/`is_stmt`/`is_decl`/`is_control_flow`/`is_meta_expr`/`is_container_node`                            | ast:4–87        | ~60       | kind strings → Bool             | `_ => false`; **fix stale tags to `kR1AstKinds` (91)**                                                                                                                              |
| `kind_tag_id`                                                                                                              | ast:89–118      | 27        | kind → Int ordinal              | redesign ordinals to `kR1AstKinds`, not just convert                                                                                                                                |
| `is_reserved_param`/`is_meta_reserved`/`is_numeric`/`is_comparison_op`/`is_arithmetic_op`/`is_bitwise_op`/`is_impure_call` | checker:12–101  | ~50       | name/op → Bool                  | `_ => false`; **fix `is_meta_reserved` (24 real, missing 11+2 extras), `is_bitwise_op` (`^`/`<<`/`>>` don't exist), `is_impure_call` (~14 missing), `infer_*` semantic divergence** |
| `classify_statement_kind`/`classify_decl_kind`                                                                             | parser:124–151  | 10+11     | keyword → `"stmt.*"`/`"decl.*"` | `_ => "…unknown"`; fix `"decl.method"`→`decl.fn`, add real `decl.module`/`decl.import`                                                                                              |
| `is_keyword`                                                                                                               | lexer:53–63     | **30** \` | \`-disjuncts                    | word → Bool                                                                                                                                                                         |
| `next_token_kind`/`next_token_text`                                                                                        | lexer:65–174    | 26+10     | char → kind/text                | `match` on 1–2 char prefix **if kept** (else `// reserved`)                                                                                                                         |
| `is_decl_keyword`/`is_stmt_keyword`/`is_unary_operator`/`is_binary_operator`                                               | parser:57–118   | ~30       | keyword/op → Bool               | `match`; fix `is_unary_operator` (omits `*`, `!` prefix-vs-postfix)                                                                                                                 |
| `is_*_decl` classifiers ×5 + `decl_disposition`                                                                            | decls:21–51     | ~         | `"decl.*"` → tag/disp           | `match`; fix `decl.method`/`decl.behavior_use`→`decl.fn`/`decl.behavioruse`                                                                                                         |
| `parse_path_head` + path/kind dispatch                                                                                     | expand          | ~         | path/head → kind                | `match`; **fix invented `"paren"` tag (`expand.vagent:54`) + re-encoded `SystemDimensions` names → use the filed dimension vocabulary**                                             |
| fragment/emit dispatch                                                                                                     | fragment        | ~         | spec → cell/op                  | `match` per site                                                                                                                                                                    |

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

### 6a. Pure classifiers stay `def … : Bool` — the `if`-wrapper is *required* and now understood

Because comparisons yield operand types (not `Bool`), the `if cond then true else false` wrapper is
the *only* way these `def`s produce a `Bool`. They are not BDI goals — a char-class test is not a
`predicate` fact (no body), a `goal` objective, or a `plan`. Forcing them into goal decls would be
wrong. Moreover the corrected Track-A semantics show `if <scan> then true else false` already
behaves goal-like: the `if`→`Choice` else-arm returns `false` on scan-failure, which *is* the
failed-goal-as-false the user wants — expressed in the one idiom the language supports for a
`Bool`-returning def. The refactor for these is WS1+WS2+WS3: collapse the shape, drop the dead
`res > 0`/`let`-init, move dispatch to `match`.

### 6b. Belief/query `def`s → real goal forms over the *existing* substrate

The genuine goal-based candidates are `mind.vagent`'s belief layer: `holds_fact`, `query_pattern`,
`query_belief_object`, `match_belief`, `match_pattern_triple`, `can_trigger_plan`,
`evaluate_maintain_condition`, `should_trigger_restoration`. The substrate **already exists** —
`MetaRuntime::believe`/`believes`/`forget`/`revise` over `+d.belief`/`+d.clause` ranks
(`meta.cpp:967–1149`), intentions on `d.vars` (`meta.cpp:1364–1419`). The idiomatic target is
`predicate` decls + `believe`/`revise`/`forget` *actions* + `on ±fact` *handlers* + `holds believes`
goal *clauses* — **not** the fixed `b*` slots. This is a **Phase-5 item** sequenced after 5.2
dispatch lands; record it as the done-condition with the correct justification (gap is
dispatch/binding, not substrate).

### Concrete near-term goal-form wins (mechanical, in-scope)

- `evaluate_precondition` (arbitration) is an **identity function** — delete it, call the condition
  directly.
- Thin `should_*`/`is_*` wrappers that are `if x then true else false` over another `def` — inline
  or `match` per WS3.
- `is_keyword`'s ~30-way `|` goal-alternation spins ~30 choice points; `match` StrLit arms is the
  Tier-2-clean, zero-cell, real-`Bool` version.

______________________________________________________________________

## 7. Cross-cutting corrections (fold into the workstreams)

Surfaced by the survey **and** Round-1 critique — fix while touching each file:

- **Stale R1 vocabulary** — `ast.vagent` classifiers use invented tags (`lit.cell`, `dot`, `scan`,
  `decl.method`, `decl.param`) and `kind_tag_id` ordinals diverging from `kR1AstKinds` (**91**
  canonical tags, `r1_ast.hpp:13–115`); `expand.vagent:54` uses invented `"paren"`;
  `decls.vagent`/`classify_decl_kind` use `decl.method`/`decl.behavior_use`/
  `decl.module`/`decl.import` (real: `decl.fn`/`decl.behavioruse`/etc.); `checker.vagent`
  `is_meta_reserved` has 15 of 24 real names (+2 extras), `is_impure_call` misses ~14,
  `is_bitwise_op` lists nonexistent `^`/`<<`/`>>`, and `infer_*` returns semantically-wrong types
  (comparisons→`"Bool"` not operand-type; `not`→`"Bool"` not `Unit`; goal `&`/`|` as bitwise).
- **`operator_precedence` `?`=8** inverts spec (level 2) and the table misses
  `<-`/`??`/`or`/`and`/`..`/`to`/`by`/`++` — a stale copy; make canonical.
- **Deprecated `on Event [guard]` brackets** in the two live files (`compiler.vagent:62,77`;
  `coordinator.vagent:56,63,72,78`) → migrate to `where guard` (canonical) or record deferred with
  reason.
- **Cargo-culted `import` gates** in lexer/parser/others — unused names (`move`/`match`/`pos` are
  used-but-not-exports; several imports unused); `std:meta`/`std:compiler:*` also carry unused
  names. Trim to referenced symbols or document why the gate needs the set.
- **`emitter.vagent` opcode tables stale** — 57 entries vs live **67**-op enum; gap is the `Scan*`
  range (`vortex_vm.hpp:28–143`); `opcode_kind` unknown→`0` collides with `#ADD`; `emit_*` defs
  hardcode opcode ints (a **third** opcode mapping — consolidate to the `opcode_*` tables). `#NAME`s
  are invented, so "regenerate from enum" is not literal — mark tables generated-by-hand.
- **`byte_at`/`str_slice` 0-based exceptions** and the **`byte_at` type split** (`U-1`) — recorded
  so no one "fixes" indexing or relies on unwrap forms.
- **`#` is not a VAgent comment**; canonical vocabulary records `//`/`/* */`.
- **`match`-arm `where` guards are strictest** (single `l cmp r`); don't put compound guards there.
- **Two source-comment bugs** the survey missed (architect-M9) — catalog during P2.

______________________________________________________________________

## 8. Phasing & verification gates

| Phase                        | Scope                                                                                                                                                                                                                                                                       | Gate                                                              |
| ---------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ----------------------------------------------------------------- |
| **P0 — probes**              | New `TEST()`s firing member defs via `agent { on Ev { … } }`: (a) `match` in member-def position, (b) `Map` mutation in member-def, (c) `in_class` sibling-helper call. `byte_at` probe **dropped** (unviable). Each probe has a stated fallback (defer idiom to post-5.2). | each probe `exec`s green in `VagentExecutorTest` style            |
| **P1 — WS1+WS2 foundation**  | Add `diagnostics()`-clean baseline for the 11 pass modules; `in_class`/`scan_class` collapse + Track-A `if`-idiom in **lexer.vagent** only                                                                                                                                  | checker-clean baseline + `parseProgramToR1`; behaviour spot-check |
| **P2 — WS3 mechanical**      | All literal→literal dispatch → `match`+`_ =>`; `Map` only where priced; fix stale vocab, `?`=8, opcode wildcard, `[guard]`→`where`, import trimming, dead-code `// reserved` marking                                                                                        | per-file checker-clean; deliberate fixes documented               |
| **P3 — WS2 Track A rollout** | remaining `let res := …; if res>0` wrappers → `if <scan> then true else false`; parser.vagent mirrors lexer canonical tables                                                                                                                                                | checker-clean; caller `== true`/`== false` audit                  |
| **P4 — WS1 cross-file**      | parser.vagent dedup vs lexer canonical sets; canonical vocabulary appendix (§3.4) generated from C++ oracles                                                                                                                                                                | checker-clean; divergence list empty                              |
| **Deferred — WS4b**          | belief/intention/scope stores → real `predicate`/`believe`/`holds believes`/`on ±fact` over the *existing* `meta.cpp` substrate                                                                                                                                             | blocked on 5.2 dispatch + agent-cell binding (not substrate)      |
| **Deferred — Track B / U-1** | `byte_at` predicates                                                                                                                                                                                                                                                        | blocked on `byte_at`/`str_to_int`/`str_slice` type unification    |
| **Deferred — Track C / U-2** | `str_contains`/`char_in_set` builtin                                                                                                                                                                                                                                        | optional C++ work                                                 |

Every phase is independently committable; P0 unblocks the risky idioms before broad rollout. Nothing
here changes C++ *compiler* code — it is `.vagent`-source

- test additions only (the P0 `TEST()`s are new C++ test files, which is the sanctioned way to
  probe; no engine/compiler C++ is modified).

______________________________________________________________________

## 9. Open decisions for review

1. **`?` scan operator — RULED (owner): keep for now.** `subject ? scan_expr` stays; not removed.
   The sigil-overload concern (`?var`/`opt?`/`??`/`?.`/`?` scan) is recorded but deferred — "more
   pressing issues." `scan subject with {}` (P33 Form A) is the recommended multi-statement form.
   This refactor removes the *Bool-wrapper idiom*, not the operator. (`U-3`)
1. **Char-class end-state** — `in_class`-on-`?` now; `byte_at` ranges after `U-1`;
   `str_contains`/`char_in_set` builtin (`U-2`) as the clean target. Confirm the sequencing.
1. **`match` vs `Map` split** — confirmed: `match` for all literal→literal/tag dispatch; `Map` only
   for mutable/name→value, priced or agent-`var`-hoisted.
1. **Slot tables → real substrate** — deferred to Phase-5 (gap is 5.2 dispatch, substrate exists in
   `meta.cpp`); `Map<Int,…>` conversion removed as infeasible.
1. **Canonical vocabulary ownership** — §3.4 appendix generated from C++ oracles now; a
   `std:chars`/`std:scan` manifold module once 5.2 lands.

______________________________________________________________________

## 10. Proposal Register

Every change to existing `.vagent` files is tracked here (`P-R<k>`), per the standing rule. None
modifies C++ engine/compiler/runtime — only `.vagent` sources and new `TEST()` probes.

| Prop     | Files touched                                                    | Change                                                                                                                        | Why not in caller/compiler                                                         | Cost                    | Fallback                                |
| -------- | ---------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------- | ----------------------- | --------------------------------------- |
| **P-R1** | `stdlib/lexer.vagent`                                            | `in_class`/`scan_class` collapse; Track-A `if`-idiom; `is_keyword`/`next_token_*`→`match`; `// reserved` dead-marking         | helpers are agent-scoped; can't live in C++ without changing the scaffold contract | low; checker-clean gate | revert file; defs are uncalled today    |
| **P-R2** | `stdlib/parser.vagent`                                           | same collapse + `classify_*`/`is_*`/`operator_precedence`→`match`; `?`=8 + missing-op fix; canonical tables mirror lexer      | ditto                                                                              | low                     | revert file                             |
| **P-R3** | `stdlib/ast.vagent`                                              | classifiers → `match`; fix invented tags → `kR1AstKinds` (91); `kind_tag_id` ordinal redesign                                 | kind vocabulary is manifold data, belongs in-module                                | low                     | revert file                             |
| **P-R4** | `stdlib/checker.vagent`                                          | `is_*`/`infer_*` classifiers → `match`; fix `is_meta_reserved`/`is_impure_call`/`is_bitwise_op`/`infer_*` semantic divergence | semantic tables are module data                                                    | low                     | revert file                             |
| **P-R5** | `stdlib/emitter.vagent`                                          | `opcode_*`/`emit_*` → `match`; fix 57→67 staleness, `#ADD` collision, third opcode mapping                                    | opcode vocabulary is manifold data (`mintOpcode`)                                  | medium (largest table)  | revert file                             |
| **P-R6** | `stdlib/{decls,expand,fragment,resolve,mind,arbitration}.vagent` | classifiers/dispatch → `match`; fix invented tags/`SystemDimensions` re-encode; `// reserved` marking                         | ditto                                                                              | low–medium              | revert files                            |
| **P-R7** | `stdlib/{compiler,coordinator}.vagent` (live)                    | `[guard]`→`where guard` migration only                                                                                        | canonical guard form                                                               | trivial                 | revert; re-verify the two tested agents |
| **P-R8** | `tests/xuzz/vagent_executor_test.cpp` (new TESTs)                | P0 probes: `match`/`Map`/helper-call in member-def via `on`-firing agents                                                     | probes need C++ harness to fire member defs                                        | low                     | drop probes; defer idioms               |

**Fallback for all:** every `.vagent` module is an uncalled scaffold today, so a bad refactor cannot
regress runtime behaviour — worst case is a checker diagnostic, reverted per-file. The two live
files (`compiler`, `coordinator`) are touched only by P-R7's trivial guard migration, re-verified by
their existing tests.
