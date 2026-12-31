# Round 2 critique: System Architect (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root. Tally: 0 BLOCKING, 1 MAJOR, 5 MINOR.

Scope note: Round 2 verifies the six Round-1 MAJORs against the revised plan and re-checks
layering (all changes `.vagent` + new `TEST()`s only — holds), DRY (in-agent sibling helpers +
oracle-generated canonical vocabulary is the only available mechanism pre-5.2 — holds), and
pricing (Map per-call rebuild and `match` zero-cell are now priced; `if`→`Choice` mechanics are
cited, residual wording noted in MINOR-5). Every `.vagent` claim below was re-verified against
`apps/common/xanadu/vagent/stdlib/*.vagent` and the C++ oracles (`r1_ast.hpp`, `ast.hpp`,
`r1_ast.cpp`, `vortex_stdlib.cpp`, `vagent_executor_test.cpp`).

## Status of previous BLOCKING/MAJOR findings

- R1.1 (`byte_at` `Opt<Int>` idiom cannot compile): **RESOLVED** — Track B removed from
  committed scope (§4, lines 219–226); the type split is recorded in §2 (lines 63–70) with "No
  `.vagent` code may rely on `byte_at` until `U-1` lands"; the contingent form correctly cites the
  `fragment.vagent:64–80` `Opt`/`!= none`/`!` idiom (verified — `build_and_register` returns
  `Opt<Cell>`, tests `head != none`, hard-unwraps `head!`); the `byte_at` P0 probe is dropped (§8
  P0, line 376).
- R1.2 (three membership substrates, no decision rule): **RESOLVED** — one committed mechanism:
  `in_class(c, set)`/`scan_class(src, set)` on `?`-scan, "the only parameterized membership form"
  (§3.1, lines 144–154); `byte_at` ranges deferred with Track B/`U-1`; `str_contains`/
  `char_in_set` recorded as the `U-2` clean end-state (§4 Track C, §9.2).
- R1.3 (`Map` materialization unspecified): **RESOLVED** — §5 states the split rule up front
  (lines 246–250): literal→literal/tag/opcode dispatch → `match`; `Map` only for mutable or
  name→value tables where the per-call rebuild is priced or the table is hoisted to an agent
  `var`. Per-call cost is now priced: "`Map` literals rebuild ~3N cells + O(N log N) links **per
  call**" (line 247) — consistent with `mapSet` minting key/value cells plus AVL link/height
  work per `#MAP_SET` (`vortex_stdlib.cpp:4320–4470`). `opcode_kind`/`opcode_name` moved to the
  `match` table; `operator_precedence` prefers `match`, `Map` acceptable only if hoisted (§5 Map
  table, line 275).
- R1.4 (P0 probes incomplete/misaimed, no fallbacks): **RESOLVED** — probes are now
  `match`-in-member-def, `Map`-mutation-in-member-def, and `in_class`-helper-call, each fired via
  `agent { on Ev { … } }` in a new `TEST()` (P-R8), `byte_at` probe dropped, each with a stated
  fallback (defer idiom to post-5.2) (§8 P0, lines 376, 388–389; §5 caveat, line 292). The
  mechanism is proven, not speculative: `ResolveIdentsPass` already fires member def `is_decl`
  from an `on Probe` clause (`vagent_executor_test.cpp:5166–5352`). Residual probe gap for the
  `Map` *read* path (`??`/`m.get`, agent-`var` initializer) noted in MINOR-4.
- R1.5 ("delete dead defs" wrong criterion): **RESOLVED** — §3.3 (lines 163–168) reframes dead
  code as spec-keeping: transitive classification, `// reserved — awaiting 5.2 dispatch` marking,
  roots kept, only verbatim cross-file duplicates removed; the false "every def in
  parser.vagent" claim is explicitly corrected (`is_binary_operator`→`operator_precedence`,
  `parser.vagent:110` — verified). P2 gate carries the `// reserved` marking (§8, line 378).
- R1.6 (WS3 dispatch-conversion survey incomplete): **PARTLY** — every site the Round-1
  disposition enumerated is now present: `expand.vagent` `parse_path_head` `SystemDimensions`
  re-encode + invented `"paren"` (`expand.vagent:31–39,54` — verified), `fragment` dispatch,
  `decls.vagent` five `is_*_decl` classifiers + `decl_disposition` (`decls.vagent:21–96` —
  verified), `emitter.vagent` `emit_unary_opcode`/`is_jump_opcode`/`is_terminal_opcode`
  (`emitter.vagent:159–174` — verified) and the seven `emit_*` defs hardcoding opcode ints
  (`emitter.vagent:224–258` — verified, a genuine third opcode mapping), and `checker.vagent`
  `infer_*`/`is_*` semantic divergence (`checker.vagent:65–131` — verified: `is_bitwise_op`
  lists `^`/`<<`/`>>`, comparisons infer `"Bool"`, goal `&`/`|` route through the bitwise arm).
  However the survey still omits real dispatch sites in `arbitration`/`decls`/`resolve`/`mind`
  (MINOR-3), and the `classify_*` row now asserts canonical tags that do not exist (MAJOR-1).

## BLOCKING

None.

## MAJOR

### 1. (§5 `classify_*` row, line 263; §7, lines 347–348) "Add real `decl.module`/`decl.import`" — those tags do not exist; `stmt.*` outputs have no oracle either

**Problem:** The revised WS3 table instructs the implementer to "fix `"decl.method"`→`decl.fn`,
add real `decl.module`/`decl.import`". There are no real `decl.module` or `decl.import` tags to
add: `kR1AstKinds` (`r1_ast.hpp:89–115`) contains 19 `decl.*` tags — `decl.agent` …
`decl.lifecycle` — and **no** `decl.module`, `decl.import`, `decl.unknown`, or any `stmt.*`
entry; the `DeclKind` enum (`ast.hpp:210–230`) has exactly 19 enumerators with no `Module` or
`Import`. Module/import are program-level constructs, never `Decl`s: `program.module` is a name
cell on the program root and each import marshals as a bare `"import"` structural cell
(`r1_ast.cpp:834–851`). The arms the plan calls "real" (`parser.vagent:146–147`) are invented
tags that can never match a marshalled node — precisely the stale-vocabulary defect WS3/§7 exist
to eliminate, now re-asserted as canonical. Worse, the same row leaves `classify_statement_kind`'s
entire output vocabulary (`"stmt.let"`…`"stmt.expr"`, `parser.vagent:124–136`) unexamined —
`kR1AstKinds` has no `stmt.*` tags at all (statement kinds are bare: `"let"`, `"emit"`, …), and
the sibling classifier `ast.vagent`'s `is_stmt` already uses those bare real tags
(`ast.vagent:33–45`), so the two stdlib modules disagree on the statement-kind vocabulary. The
proposed wildcard `_ => "…unknown"` is itself invented — neither `decl.unknown` nor
`stmt.unknown` exists; the current fallbacks are `"decl.unknown"`/`"stmt.expr"`
(`parser.vagent:135,150`), also non-oracle. §7's "(real: `decl.fn`/`decl.behavioruse`/etc.)"
glosses over all of this.

**Evidence:** `r1_ast.hpp:89–115` (full `kR1AstKinds`; structural tags are `"program"`,
`"import"`, `"param"`, `"plan.arm"`, `"contract"`, `"goalclause"`, `"match.arm"` — no
`decl.module`/`decl.import`/`stmt.*`/`*.unknown`); `ast.hpp:210–230` (`DeclKind`, 19 kinds);
`r1_ast.cpp:834–851` (module→`program.module` field, imports→`"import"` cells);
`parser.vagent:124–151`; `ast.vagent:33–45`; plan line 263 vs plan lines 344–351.

**Fix:** Rewrite the row's fix-note to: "align both classifiers' outputs to `kR1AstKinds`:
`decl.method`→`decl.fn`, `decl.behavior_use`→`decl.behavioruse` (as already specified for
`decls.vagent`); **delete** the `decl.module`/`decl.import` arms — module/import are not `Decl`
kinds (real structural tag is bare `"import"`, `r1_ast.cpp:851`); `classify_statement_kind`'s
`stmt.*` outputs have no oracle — either map to the bare `kR1AstKinds` tags or record the
taxonomy as parser-internal in §3.4; replace the invented fallbacks (`stmt.expr`,
`decl.unknown`, `…unknown`) with a stated real fallback (e.g. `""`/refuse) per site." Update §7's
parenthetical so it does not imply `decl.module`/`decl.import` are real, and add `stmt.*` to the
stale-vocabulary list alongside `lit.cell`/`dot`/`scan`/`decl.param`.

## MINOR

### 1. (§5 line 258; §8 lines 385–389) Two revision-introduced markup defects

- Line 258's wildcard cell reads `` `_ => fail`; remove dead `"&&"`/\`" `` — the `"||"` arm was
  mangled into `/\`"` during the Round-1 table repair; restore `` remove dead `"&&"`/`"||"` ``.
- Lines 385–389 read "it is `.vagent`-source\n\n- test additions only" — a broken sentence and a
  stray bullet; should read "`.vagent`-source + test additions only" (or two proper bullets).

### 2. (header line 11 vs §10) Proposal Register header range is stale

Line 11 advertises "`P-R1`…`P-R7`" but the register defines `P-R1` through `P-R8` (`P-R8` = the
new `TEST()` probes, line 424). Fix the header to `P-R1`…`P-R8`.

### 3. (§5 table / P-R6, lines 254–269, 422) Residual dispatch sites still unenumerated

Beyond the fixed-slot deferral, real literal→literal dispatch sites remain absent from the §5
table though P-R6's file-level "classifiers/dispatch → `match`" implies coverage: arbitration's
`is_plan_tried`/`mark_plan_tried` (`arbitration.vagent:85–108` — 8-way `plan_id`→bitmask
dispatch, `match`-able on `Int` literals), `record_lowered_decl`'s inner 7-way `kind` chain
(`decls.vagent:105–111`), `is_local_variable`/`is_agent_field` wrappers over `lookup_kind`
(`resolve.vagent:119–143`), and `match_belief`/`can_trigger_plan`
(`mind.vagent:213–217,273–276`). Add rows or an explicit "remaining sites / small-wrapper scope"
statement so P2's completeness sweep is checkable.

### 4. (§8 P0, line 376) `Map` *read*-path idioms unprobed

Probes cover `Map` mutation in member-def position but not the read path the plan itself
sanctions — `m.get(k) ?? default` (`??`/`Coalesce`) inside a member `def`, nor a `Map` literal in
an agent `var` initializer (the hoisted-table form §4 line 236 / §5 line 275 permits for
`operator_precedence`). Both are needed only if a `Map` conversion is chosen over `match`; either
add probes or state that `match` is the only committed path so the gap cannot trigger. The stated
fallback ("defer idiom to post-5.2") covers it generically, but naming it keeps P0 honest.

### 5. (§5 line 266, §4 lines 224–226, §9.2, §1) Small wording/precision items

- "fix `is_unary_operator` (omits `*`, `!` prefix-vs-postfix)" — `!` **is** present
  (`parser.vagent:115`); presumably means omits `*` and that prefix-`!` vs postfix-`!`/`?`
  disambiguation needs parens discipline (`agent-language.md:1752–1757`). Say so.
- `next_token_*` row "`match` on 1–2 char prefix **if kept** (else `// reserved`)" conflates
  kept with reserved-marked — WS1.3 keeps these defs (they are the lexer roots); they get
  `// reserved` *and* conversion, not one or the other.
- §9.2 lists "`byte_at` ranges after `U-1`" and "`str_contains`/`char_in_set` (`U-2`)" as a
  sequence — state they are *alternative* contingents (if `U-2` lands, `byte_at` ranges are never
  needed), matching the R1 decision rule.
- §1 implies but never states that all perf prices (the new `~3N cells`, `~30 choice points`,
  zero-cell `match`) are unverifiable until 5.2 dispatch lands — say it outright next to the
  "verified by checker-clean + R1-parse" consequence.

VERDICT: NOT CONVERGED
