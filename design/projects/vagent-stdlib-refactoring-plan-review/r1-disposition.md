# Round 1 Disposition — `design/vagent-stdlib-refactoring-plan.md`

Orchestrator rulings on all seven Round-1 critiques
(`r1-{writer,vortex,codebase,architect,ergo, zigzag,harmonization}.md`). Findings are deduplicated
across critics; each entry names the critics that raised it. Verified against `file:line` before
ruling.

**Round-1 tally:** 3 BLOCKING, 28 MAJOR, 56 MINOR — all `VERDICT: NOT CONVERGED`. **Verification
spot-checks performed by orchestrator:** `byte_at` checker/emitter split (`checker.cpp:1082`
`Opt<Int>` vs `compiler.cpp:1496` `Int`); `if`→`Choice` else-routing (`compiler.cpp:3258–3266`);
`is_keyword` disjunct count = 30; `fragment.vagent:64–80` Opt idiom; `bal`/`tab_end` absent from
`kBuiltins` (`compiler.cpp:308`); Proposal Register precedent (`…implementation-plan.md` P26–P39).

______________________________________________________________________

## BLOCKING

### B1 — Track B `byte_at` idiom cannot compile (vortex-B1, ergo-B1, codebase-M3, zigzag-M1, writer-M2, harmonization-M1, architect-M1)

**Ruling: ACCEPTED — remove Track B as committed scope; demote to a contingent dependency.**

Seven-way convergence. Verified: `byte_at` is typed `Opt<Int>` by the checker
(`checker.cpp:1082–1083`) but `Scalar::Int` by emitter preflight (`compiler.cpp:1490–1498`), so
`expr?` unwrap is refused (`compiler.cpp:1018–1020` requires `Scalar::Opt`), `code == none` is a
`TypeMismatch`, and OOB `ByteAt` backtracks rather than producing `none`
(`vortex_vm.cpp:1989–1997`). This is the **already decision-blocked** `byte_at`/`str_to_int`
inconsistency (`…implementation-plan.md:1717–1728`). The plan cited none of this, filed no `P<k>`,
and §8 forbade C++ fixes — P1 rested on a probe expected to fail with no fallback.

**Disposition:** Track B is **removed** from committed scope. Char-class membership stays on the
`in_class`-on-`?` helper (WS1) — `?` is retained per owner ruling, so this is not a regression. A
corrected `byte_at` predicate form is recorded as **contingent on the `byte_at` type unification**
(decision-blocked, out of this plan's scope, filed as a dependency `U-1`). The P0 `byte_at` probe is
dropped.

### B2 — No Proposal Register entries for rewriting 11 `.vagent` files (codebase-B1)

**Ruling: ACCEPTED — add a Proposal Register.**

The standing rule requires every change to existing code be tracked as `P<k>`; companion plans
allocated P26–P39 for the same files. The plan now carries a Proposal Register (§10) covering each
`.vagent` file touched, the "cannot live in caller/compiler" justification, cost, and fallback.

______________________________________________________________________

## MAJOR — convergent themes (each ACCEPTED unless noted)

### M-A — Track A rationale wrong: `if scan then true else false` yields `false`, not goal-failure (vortex-M1, writer-M3, zigzag-M5)

**ACCEPTED.** Verified `compiler.cpp:3258–3266`: the `if` lowers its condition under `Choice` +
`gate(testVal, cut(depth,onTrue), cells_->fail)`; a failing scan routes to the else arm → `false`.
The `let res := c ? any(S)` *init* form is the one that propagates failure; the direct-`if` form
returns `false` correctly. Plan §4 Track A rewritten: the minimal `if <scan> then true else false`
is the correct idiom *because* the Choice catches scan-failure — stated accurately, and the
def-fail→false semantic change vs. the old `let`-init form is called out explicitly.

### M-B — `Map` is wrong for constant literal→literal dispatch; reclassify to `match` (zigzag-M2, architect-M3, vortex-M2)

**ACCEPTED.** A `Map` literal in a `def` body re-emits `#MAP_CREATE` + N×`#MAP_SET` + AVL cell churn
**per call** (`compiler.cpp:4393–4425` → `vortex_stdlib.cpp:4320–4470`) — strictly worse than an
if-chain for hot dispatch, and `match` lowers with **zero cells** (`compiler.cpp:1263–1267`). Opcode
vocabulary already lives as cells (`mintOpcode`) + a C++ `opcodeMap_` side table — a `Map` would be
a fourth drifting copy. **Ruling:** all literal→literal/tag dispatch (`opcode_*`, `classify_*`,
`is_*` classifiers, keyword sets) converts to `match … with` + a mandatory `_ =>`/complete-cover
arm. `Map` is retained **only** for genuinely mutable or name→value tables where per-call rebuild is
priced and justified (or hoisted to an agent `var`); each `Map` site gets explicit pricing. §5 and
§8 P2/P5 rewritten accordingly.

### M-C — Three membership substrates, no decision rule (architect-M2)

**ACCEPTED.** WS1's parameterized `in_class`-on-`?` and Track B's per-class `byte_at` nests were
proposed with no rule for which wins — and `byte_at` ranges cannot express a *parameterized* set
(requires `any(set)`/loop). **Ruling:** single decision rule — near-term char-class membership is
`in_class(c, set)` on `?`-scan (the only parameterized form); `byte_at` ranges are deferred with
Track B; the clean end-state is a `str_contains`/`char_in_set` builtin (Track C, optional C++ work,
`U-2`). §3/§4/§9.2 unified under this rule.

### M-D — "Delete dead defs" uses the wrong criterion; analysis non-transitive (architect-M5, codebase-M4, writer-M1, ergo-M2)

**ACCEPTED.** With no `on` clauses outside `compiler.vagent`/`coordinator.vagent`, **every**
pass/cognitive def is uncalled — they are the *spec of future passes*, not drift. Deleting the lexer
roots (`next_token_*`, `skip_whitespace_and_comments`) cascades to orphan six more defs and kills
the agent; "every def in parser.vagent has no callers" is false
(`is_binary_operator`→`operator_precedence`, `parser.vagent:110`). **Ruling:** dead-code handling is
reframed — defs are classified *transitively* and marked `// reserved`/kept-as-spec, not deleted,
until 5.2 makes them reachable; the only true deletions are verbatim cross-file duplicates kept
identical by the canonical-vocabulary appendix. WS1.3 and §8 P4 rewritten.

### M-E — P0 probes incomplete/misaimed; need C++ `TEST()` additions (architect-M4, codebase-M10)

**ACCEPTED.** The `byte_at`-unwrap probe is refused position-independently (dropped with Track B);
member-def→member-def calls are already proven (`is_expr`→`is_literal`, `VagentExecutorTest`);
`??`/`m[k]`/`Map`-in-`var`-init/`for`-over-`Map` probes were missing; no per-probe fallback; probes
require new C++ `TEST()`s (tension with "nothing changes C++"). **Ruling:** P0 rewritten — probes
are `match`-in-member-def, `Map`-mutation-in-member-def, and `in_class`-helper-call, each via an
`agent { on Ev { … } }` firing clause in a new `TEST()`; the `byte_at` probe removed; each probe has
a stated fallback (defer the idiom to post-5.2).

### M-F — WS3 dispatch-conversion survey incomplete (architect-M6, writer-M4, ergo-M4, zigzag-M1, codebase implied)

**ACCEPTED.** Missed sites added: `expand.vagent` (`parse_path_head` re-encodes five
`SystemDimensions` names as string literals — a dimension-registration duplication;
`expand.vagent:54` invented `"paren"` tag), `fragment.vagent`, `decls.vagent`'s five `is_*_decl`
classifiers + `classify_decl_kind`'s `"decl.module"`/`"decl.import"`, `emitter.vagent`'s
`emit_unary_opcode`/`is_jump`/`is_terminal` + seven `emit_*` defs hardcoding opcode ints (a
**third** opcode mapping), and `checker.vagent`'s `infer_*` *semantic* divergence
(comparisons→`"Bool"` vs real operand-type; `not`→`"Bool"` vs real `Unit`; goal `&`/`|` modeled as
bitwise). §5 tables and §7 rewritten to cover all.

### M-G — Truthiness/`boolGate` and guard leniency misstated (codebase-M2, ergo-M5)

**ACCEPTED.** `boolGate` (`compiler.cpp:641–646`) gates only `Bool`-typed conditions; other produced
values are goal predicates whose value is discarded. Guard leniency is **three-tier**: decl
`where`/`when`/`holds`/`succeed when` guards are lenient; `if`/`while` conditions truthy-gate;
match-arm `where` guards are **strictest** — the compiler requires a single `l cmp r` comparison
(`compiler.cpp:1292–1307`), refusing `n >= 48 & n <= 57`. §2 facts and §5 `match` guidance
corrected.

### M-H — `is_meta_reserved` numbers wrong both directions; `infer_*` divergence missed (codebase-M6, vortex-m3)

**ACCEPTED.** The real reserved set is the C++ `kVerbs` table — 24 names in `checker.cpp:147–157`
(and 52 across the meta surface per vortex); `checker.vagent`'s `is_meta_reserved` has 15, missing
11 (not "6 of 22") plus 2 extras (`reify`, `validate`); `is_impure_call` misses ~14 impure meta
names; `infer_binary_type` returns `"Bool"` for comparisons — contradicting the plan's own §2
operand-type fact. §7 corrected with generated-from-oracle counts.

### M-I — Opcode-table unknown-key wildcard unspecified; dead arms; count off (ergo-M3, writer implied, vortex-m8)

**ACCEPTED.** Each `match` conversion must state its wildcard semantics — opcode unknown-key becomes
an explicit `_ => fail` (goal failure, no sentinel) or `Opt` return, never the silent `0`/`#ADD`
collision; dead `"&&"`/`"||"` arms removed; live `OpcodeKind` enum is **67** entries (57→67 gap is
the `Scan*` range, `vortex_vm.hpp:28–143`), not 68. §5/§7 corrected.

### M-J — `is_decl(kind)`-from-`on`-clause citation fabricated (codebase-M1)

**ACCEPTED.** `is_decl` has zero callers in the stdlib; live modules have `on` clauses but no member
defs. Real sibling-call edges are `is_expr`→`is_literal` (`ast.vagent:15`),
`should_*`→`decl_disposition` (`decls.vagent:45,51`), `mind.vagent:220–222/283/287`,
`fragment.vagent:35–36`, and my `ResolveIdentsPass` test agent (`vagent_executor_test.cpp`). §1/§3
citations corrected to real evidence.

### M-K — WS1 `in_class` sketch contradicts Track B; composition unspecified (writer-M5, architect-M2)

**ACCEPTED.** With Track B removed, `in_class(c, set)` on `?`-scan is the single char-class
mechanism; its body, the `is_*` one-line wrappers, and `scan_class` are now specified coherently in
§3 (no longer "post-WS2").

### M-L — Belief substrate "does not exist" is wrong — it exists in `meta.cpp` (zigzag-M3)

**ACCEPTED.** `MetaRuntime::believe`/`believes`/`forget`/`revise` already implement
`+d.belief`/`+d.clause`/`+d.grab`/`+d.source` (`meta.cpp:967–1149`); intentions ride `d.vars`
records (`meta.cpp:1364–1419`); wired to `believe`/`holds believes` (`executor.cpp:1615,1735–1753`).
The real gap is **5.2 dispatch + agent-cell binding**, not substrate existence. WS4b/§6b
re-justified — deferral stands but for the correct reason.

______________________________________________________________________

## MINOR — thematic rulings (all ACCEPTED as factual/precision corrections unless noted)

- **Counts corrected everywhere** (writer/wortex/codebase/architect/ergo/zigzag/harmonization):
  `kR1AstKinds` = **91** not 100; `is_keyword` = **30** disjuncts not 25; meta-reserved = **24**
  (checker.vagent) / **52** `kVerbs` not 22; `OpcodeKind` = **67** not 68; arbitration slot defs =
  **9** not 7; `classify_*` = 10+**11** not 10+10; "seven copies" enumerates **six**;
  `is_meta_reserved` missing **11**+2 extras. All hand-counts replaced by "generate the canonical
  appendix from C++ oracles" (`kR1AstKinds`, `kVerbs`, `OpcodeKind`, keyword lists).
- **`byte_at` yields a UTF-8 byte, not a "char code"**; `byte_at`/`str_slice` are the sanctioned
  **0-based exceptions** to P31 1-based indexing (`compiler.cpp:4151–4194`) — recorded so nobody
  "fixes" the index or fears a non-applicable `E101`.
- **Scan-builtin list corrected**: checker-admitted
  `tab move tab_end find match upto many any bal subject pos`; compiler-lowered only
  `tab move match many upto any find pos subject` — **`bal`/ `tab_end` are phantom** (admitted, no
  lowering); `subject`/`pos`/`scan` are additionally real `std:goal` exports
  (`vortex_stdlib.cpp:5633–5687`); `pos` is 0-arity.
- **`match` facts completed**: landed patterns include
  tuple/list(`...`-spread)/record/`MicroVersion @<id>`/ctor/`?var`/`_`/literals; **exhaustiveness
  enforced** (non-exhaustive → `TypeMismatch`); `let Pat := e else` requires diverging `else`
  (`E313`); arm separator is `;` not `,`.
- **`Map` facts completed**: key domain includes `Cell`; `m[k]`→`Opt<V>` today but a **tripartite
  lookup rule is pending** (bare `m[k]`→assertive `V`, `m[k]?`→soft, `m.get(k)`→`Opt`) — so
  `m.get(op) ?? 0` is the future-proof spelling, not `m[op] ?? 0`; `Map` persistence/provenance
  unspecified → recorded as open.
- **Sigil/Boolean cluster added to §2**: `not` is goal-negation→`Unit` (not `Bool`); `bool_not` is
  the `Bool→Bool` builtin; prefix `!` generation, postfix `!` hard unwrap, postfix `?` soft unwrap;
  `??` precedence needs parens discipline; `?.` safe-nav.
- **Postfix-`?`/scan disambiguation trap documented**: `opt?` followed by an operand-starting token
  (`- * ( ! [`) parses as a *scan*; `(opt?)[i]`/`(opt?) - 1` need parens
  (`agent-language.md:1752–1757`).
- **`or` cannot replace `|`** in `is_keyword` — comparisons yield `Str`, `or` needs `Bool`
  (`checker.cpp:2457+`); `match` StrLit arms is the correct form (also strictly better: real `Bool`,
  no goal-failure-as-false).
- **Deprecated `on Event [guard]` brackets** still used by the two live files
  (`compiler.vagent:62,77`; `coordinator.vagent:56,63,72,78`); `where` is canonical — added to §7.
- **`#` is not a VAgent comment** (`//` and `/* */` only, `lexer.cpp:420–445`); canonical vocabulary
  appendix must record comment syntax, `cells"…"` adjacency, `@<id>` MicroVersion literals, escape
  set — not just char classes/keywords.
- **`std:chars` should target manifold ranks** (`d.ast.kinds`/`mintOpcode` precedent), not a fifth
  literal table; `Map<Int,…>` cannot express multi-field slot records → slot-table deferral is
  *necessary*, not optional.
- **`if`/`else` itself mints a `Choice`** (`compiler.cpp:3253`) — mechanical-sympathy claims now
  priced, not asserted.
- **`is_plan_tried` is not a thin wrapper**; `import std:goal` characterization half-wrong (no such
  module exists as such — the names are capability-gated compiler builtins).
- **Test-coverage caveat corrected**: member-def `match`/`Map` *is* checker-tested via
  `diagnostics()` (`vagent_checker_test.cpp:132,2121–2230`); only compile/exec is expression-level.
- **Malformed GFM table cell (line 227) + MD013 lint failure (line 266)** — fixed in revision.
- **Ambiguous citations anchored**: `…implementation-plan.md`→full name+lines; `§6.5`, "r2 architect
  review", "Track-4C/5.x", the `is_decl`-from-`on` claim → real locations.
- **`decl.behavior_use` misattribution** to ast.vagent corrected; invented-tag/`stmt.*`/
  `decl.module|import|unknown`/`lit.record` lists completed.
- **`<‑` operator** added to `operator_precedence` missing-ops; cargo-cult scope extended to
  `std:meta`/`std:compiler:*` unused imports; "regenerate from enum" marked infeasible-literal
  (`#NAME`s invented; gap is `Scan*` 57–67).
- **P5 `Map<Int,…>` slot conversion** marked likely-inexpressible (`m[k].field := v` refused —
  assignment LHS is `Identifier`/`Index` only, `compiler.cpp:1041–1045`) → defer to Phase-5
  substrate.
- **No `diagnostics()`-clean baseline exists** for the 11 pass modules → P1 gate strengthened to
  "add a checker-clean baseline test first."
- **Two source-comment bugs** the survey missed (architect-M9) and **import-hygiene inconsistency**
  (architect-M4) — folded into §7.

**Deferred (recorded as open questions `U-<k>`):**

- `U-1`: `byte_at`/`str_to_int`/`str_slice` type unification (checker `Opt` vs emitter `Int`) —
  decision-blocked, prerequisite for any Track-B revival.
- `U-2`: `str_contains`/`char_in_set` `Str,Str→Bool` builtin — optional C++ Track C.
- `U-3`: `?`-scan operator removal — **owner-ruled: keep for now** (sigil-overload concern
  deferred).
- `U-4`: `Map` persistence/provenance semantics if slot/belief tables ever fold to `Store`.

______________________________________________________________________

## Summary of required plan revisions (all accepted)

1. Remove Track B; `in_class`-on-`?` is the char-class mechanism; `byte_at` form contingent on
   `U-1`.
1. Track A rationale corrected (`if`→Choice yields `false`).
1. All literal→literal dispatch → `match` + mandatory exhaustiveness arm; `Map` only for mutable/
   name→value, priced, or agent-`var` hoisted.
1. Add Proposal Register (§10) with `P<k>` per `.vagent` file.
1. Dead-code reframed: transitive classification, `// reserved`/spec-keeping, no root deletion.
1. P0 probes rewritten (real `match`/`Map`/helper-call probes via `on`-firing `TEST()`s; `byte_at`
   probe dropped; fallbacks stated).
1. §2 facts corrected (three-tier guards, sigil cluster, builtin lists, `byte_at` 0-based/byte,
   `not`/`bool_not`, MicroVersion exception, `Cell` Map key).
1. §5/§7 completeness: add expand/fragment/decls/emitter/checker sites; fix all counts via oracles.
1. §6b/WS4b re-justified (substrate exists; gap is 5.2 dispatch).
1. Fix MD013/table-cell/citation defects; add checker-clean baseline gate.
