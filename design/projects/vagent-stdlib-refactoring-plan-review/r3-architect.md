# Round 3 critique: System Architect (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root. Tally: 0 BLOCKING, 0 MAJOR, 7 MINOR.

Scope note: Round 3 verifies my Round-2 findings against the revised plan and re-checks
architecture coherence — P0–P4 phasing (§8), the Proposal Register P-R1…P-R8 (§10), and the new
Appendix A — plus a regression sweep for layering/consistency damage. Every new or changed factual
claim was re-verified against source: `r1_ast.hpp` (91 `kR1AstKinds`, 19 `decl.*`, zero `stmt.*`,
no `decl.module`/`decl.import`/`*.unknown`), `ast.hpp:210–230` (`DeclKind`, 19 enumerators, no
Module/Import), `vortex_vm.hpp:28–146` (**68** `OpcodeKind`, 11 `Scan*`, `kLastOpcodeKind`=
`ScanSubject`), `token.cpp:8–79` (**69** `isReservedWord` literals), `parser.cpp:330–333,837–839,
853–856,896–912,637–649`, `r1_ast.cpp:834–851,1078–1085`, `compiler.cpp:641–646,1041–1066,
1263–1267,1292–1307,1490–1498,2218–2224,2744–2799,3156–3160,3193–3201,4151–4156,4230–4285,
4393–4425`, `checker.cpp:1082–1083,1114–1123,2424–2465,2720,2956–2984,3513–3527`,
`decls.cpp:234–249,1466–1467,1700–1770,1851–1864,1869–1904,2056–2057`, `executor.cpp:1603–1632,
1735–1753,3141–3249,3208–3223`, `meta.cpp:967–1149,1075–1081,1364–1419`, `vortex_vm.cpp:1435–
1555,1989–1997`, `vortex_stdlib.cpp:4320,5064–5067,5633–5687`, `agent-language.md:1387–1401,
1752–1757`, the 13 `stdlib/*.vagent` files, and the test cites (`vagent_executor_test.cpp:5166`,
`vagent_lineage_test.cpp:1379`, `vagent_checker_test.cpp:133,2121`).

## Status of previous BLOCKING/MAJOR findings

- **MAJOR-1 (`classify_*` row asserted invented `decl.module`/`decl.import` as real; `stmt.*`
  unexamined): RESOLVED.** §5 row (line 281) now reads "**redesign, don't convert** — these tags
  don't exist in `kR1AstKinds`; re-derive against the real structural tags or mark `// reserved`
  (module/import are program-level, marshalled as bare `"import"` cells, `parser.cpp:330–333`)" —
  exactly the disposition's mandated fix, and P-R2 (line 509) carries it consistently
  ("redesigned against real `kR1AstKinds` (not converted)"). §7 (lines 425–428) now names the
  invented set explicitly — "`decl.module`/`decl.import`/`stmt.*`/`decl.unknown` tags with no
  `kR1AstKinds`/`DeclKind` counterpart" — and no longer implies `decl.module`/`decl.import` are
  real; `stmt.*` is in the stale-vocabulary list alongside `lit.cell`/`dot`/`scan`/`decl.method`/
  `decl.param` (all verified present in `ast.vagent:5–104`). Verified against source: `kR1AstKinds`
  has 91 entries, 19 real `decl.*`, zero `stmt.*`, no `*.unknown`; `DeclKind` has 19 enumerators,
  no Module/Import; `parser.cpp:330` parses `module` into `program.module` and `:333` loops
  `import` at program level before any decl; `r1_ast.cpp:851` marshals each import as a bare
  `"import"` cell and `:834–836` writes `program.module`. The invented fallbacks (`stmt.expr`,
  `decl.unknown`, `…unknown`) are covered by "re-derive" rather than named — acceptable, since the
  row no longer claims conversion. `parser.vagent:124–151` confirmed to emit exactly the invented
  vocabulary described, and `ast.vagent:33–45`'s `is_stmt` does use the bare real tags — the
  cross-module vocabulary disagreement the row exists to fix is real.
- **R1.6 residual (WS3 survey completeness): RESOLVED except MINOR-4 below.** Every enumerated
  site is now in the §5 table or §6b; the only remainder is the unenumerated small-wrapper sites
  (MINOR-4), downgraded from the r2 PARTLY.

## BLOCKING

None.

## MAJOR

None.

## MINOR

### 1. (carried from r2 MINOR-1a; §5 line 276) The `emit_binary_opcode` wildcard cell is still mangled

`_ => fail`; drop arms for non-existent `"&&"`/`\`"` — the `"||"` arm is still corrupted into
`\`"` (should read `` `"&&"`/`"||"` ``). Verified the underlying claim is real: `emit_binary_opcode`
(`emitter.vagent:140–157`) does carry arms for nonexistent `"&&"`/`"||"` operators and a silent
`else "#ADD"` fallback. The §8 closing-sentence half of r2 MINOR-1 **is** fixed (lines 469–472 now
read as a proper sentence), but this table cell was not repaired.

### 2. (NEW; §6b lines 393–395) Broken sentence + stray bullet — same defect class as fixed r2 MINOR-1b

`…reserve the clause bank for write/mutate (`believe`/`revise`/`forget`) once 5.2` then a blank
line then `- agent-cell binding land.` — a sentence split across a phantom bullet. Should read
"once 5.2 dispatch + agent-cell binding land" (matching line 403's "sequenced after 5.2 dispatch +
agent-cell binding"). The §8 instance of this defect was fixed; this new one in the §6b rewrite was
not swept.

### 3. (NEW; Appendix A line 539) Truncated `precedence` row cell

`13 levels; `?` scan at level 2 (below \`` — unclosed paren, stray `\``, cell ends mid-thought.
Verified the intended content: `agent-language.md:1387–1401` puts `?` at level 2 below `|`
(level 3) — e.g. "(below `|`)". Every other Appendix A row verified complete and correctly cited.

### 4. (carried from r2 MINOR-3; §5 table / P-R6) Residual dispatch sites still unenumerated

`is_plan_tried`/`mark_plan_tried` (`arbitration.vagent:85–108` — verified 8-way `plan_id`→bitmask
dispatch), `record_lowered_decl`'s inner 7-way `kind` chain (`decls.vagent:102–111` — verified),
and `is_local_variable`/`is_agent_field` over `lookup_kind` (`resolve.vagent:119–143` — verified)
remain absent from the §5 table; P-R6's file-level "classifiers/dispatch → `match`" is the only
coverage, so P2's completeness sweep is not per-site checkable for them. Partial mitigation: the
two `mind.vagent` candidates now have explicit §6b fates (`can_trigger_plan` → match/inline,
`match_belief`/`match_pattern_triple` → deleted by `?var`/`_` patterns, lines 365–366 — both defs
verified at `mind.vagent:213–219,273–276`). Add rows or a "remaining small-wrapper sites" note.

### 5. (carried from r2 MINOR-5; four wording/precision items still open)

- §5 line 284 still reads "fix `is_unary_operator` (omits `*`, `!` prefix-vs-postfix)" — `!` **is**
  present (`parser.vagent:115`); the real gap is omitting `*` (spec level 12 has `-`,`not`,`!`,`*`,`?`)
  plus prefix-`!`-vs-postfix disambiguation discipline (`agent-language.md:1752–1757`). Still reads
  as if `!` were missing.
- §5 line 283 `next_token_*` row still says "`match` on 1–2 char prefix **if kept** (else `//
  reserved`)" — still conflates kept-with-reserved; WS1.3/§3.3 keeps these defs (they get
  `// reserved` *and* conversion), and P-R1's flat "`is_keyword`/`next_token_*`→`match`" is the
  correct reading the row should match.
- §9.2 (lines 482–483) still sequences "`byte_at` ranges after `U-1`" then "`str_contains`/
  `char_in_set` (`U-2`)" without stating they are *alternative* contingents (if `U-2` lands, `byte_at`
  ranges are never needed) — the §8 deferred rows and §4 Track C are consistent with the alternative
  reading, only the §9.2 wording lags.
- §1 (lines 31–35) still does not state outright that the perf prices (`~3N cells`+`O(N log N)`
  per-call `Map` rebuild, line 265–267; "zero cells" `match`, line 265; `is_keyword`'s "~30 choice
  points", line 412) are unverifiable estimates until 5.2 dispatch lands — it says changes verify by
  "checker-clean + R1-parse, not runtime behaviour" but never extends that to the prices.

### 6. (NEW wording nits; §5 line 303, Appendix A line 532, §5 line 285)

- "P5 slot conversion is **removed**" uses a phase label that doesn't exist — the phasing table
  defines P0–P4 + Deferred rows, and "Phase-5" elsewhere (lines 302, 356, 403, 486) names the kept
  WS4b/substrate path. "P5" for the *removed* Map/match half-conversion vs "Phase-5" for the kept
  substrate path invites misreading; say "the slot-table `Map`/`match` conversion is removed."
- Appendix A line 532: "`decl.*`/`stmt.*`/`lit.*` invented tags in stdlib are *not* canonical" —
  defensible but loose: `decl.*` and `lit.*` each have *real* canonical members (`decl.fn`,
  `decl.behavioruse`, `lit.int`…`lit.duration` — verified in `kR1AstKinds`); only specific tags
  (`decl.module`/`decl.method`/`decl.param`/`decl.unknown`/`decl.behavior_use`, `lit.cell`,
  `lit.record`, all of `stmt.*`) are invented. In the canonical-vocabulary contract itself, say
  "invented `decl.*`/`stmt.*`/`lit.*` tags" → "the invented tags listed in §5/§7" or name them.
- §5 line 285 attaches "+ `lit.record`" to the **decls.vagent** row, but `lit.record` lives in
  **ast.vagent** (`ast.vagent:10,~94`; verified — `decls.vagent` contains no `lit.*` tag). It is
  already covered by row 278's blanket "fix stale tags to `kR1AstKinds` (91)" for ast.vagent, so
  this is a cross-row pointer slip, not a coverage gap — but an implementer sweeping decls.vagent
  for `lit.record` will find nothing.

### 7. (carried from r2 MINOR-4; §8 P0 line 460) `Map` read-path idioms still unprobed

P0 still probes only (a) `match`-in-member-def, (b) `Map` *mutation`-in-member-def, (c)
`in_class`-helper-call. The read path the plan itself sanctions — `m.get(k) ?? default` inside a
member `def`, and a `Map` literal in an agent `var` initializer (the hoisted-table form §4 line 236
/ §5 line 293 permits for `operator_precedence`) — remains unprobed, and the plan does not state
that `match` is the only committed path (it isn't — the `Map` table row survives). The generic
"defer idiom to post-5.2" fallback covers it, but naming the gap keeps P0 honest.

## Architecture coherence check (the Round-3 question)

- **P0–P4 phasing (§8): coheres.** P0 probes ↔ §5 verification caveat ("fire member defs through
  `agent { on Ev { … } }` clauses") and P-R8; P1 lexer foundation ↔ §3 verification ("add it
  first, P1 gate"); P2 mechanical ↔ §5 table + §7 corrections; P3 Track-A rollout now carries the
  M-I fix verbatim — "**caller + producer** `== false`/`!= true` audit; post-conversion 'total Bool'
  contract written" (line 463); P4 cross-file + Appendix A ↔ §3 item 4 and Appendix A's "(P4
  deliverable)" header. Deferred rows (WS4b, Track B/U-1, Track C/U-2) are consistent with §4, §6b,
  and §9. Every phase independently committable; gates are checker-clean + named audits.
- **Proposal Register P-R1…P-R8 (§10): coheres.** Header fixed to `P-R1`…`P-R8` (line 11); all 13
  stdlib files covered exactly once (P-R1 lexer, P-R2 parser, P-R3 ast, P-R4 checker, P-R5 emitter,
  P-R6 six pipeline modules, P-R7 two live files, P-R8 new TESTs); P-R2/P-R6 carry the
  `classify_*`-redesign and `== false` repairs respectively; P-R5 carries 57→68; the "no C++
  engine/compiler changes" boundary holds — the latent member-def host-verb bug is explicitly
  routed to the metacircular plan's `P<k>` register (§9.7), not this one.
- **Appendix A:** real section now exists (was phantom §3.4; zero `§3.4` references remain — grep
  clean), every row oracle-cited and spot-verified (91 tags / 68 opcodes / 69 keywords / phantom
  `bal`·`tab_end`·`believes`·`findall`·`for believes`·`forget ?var` / `find`·`upto` first-result-only
  / `pos` 0-arity checker vs 1-arg dead lowering). Defects are MINOR-3 and MINOR-6's phrasing nit.
- **Disposition MAJORs M-A…M-I:** all verified resolved in the text — M-A (§5 row 281 + §7 +
  P-R2), M-B (68 everywhere: §7:442–444, P-R5:512, Appendix A:533), M-C (`Some(?code)` sketch +
  `?code`-binds-whole-`Opt` warning + `U-1` gate restated, §4:240–244), M-D (Appendix A created,
  references repointed), M-E (§6b rewritten: per-def fate table lines 363–368 covering all 8
  candidates — each def name verified in `mind.vagent`; phantom list; §2-matrix cross-ref;
  doc-vs-landed divergences; §7.2 fork decision rule lines 389–395; member-def host-verb residual
  lines 397–401 — `decls.cpp:1869–1904` Method/Answer path confirmed to have no `emitSpine` and
  `decls.cpp:243` confirmed to suppress `image.stubbed` on host-verb bodies), M-F (§2 placement
  matrix lines 102–126 — every cite verified, incl. `parser.cpp:896` being exactly the
  `context != Context::Top` guard), M-G (§6a criterion lines 324–340), M-H (`== false` trap +
  both live bugs named, lines 342–349; `compiler.cpp:3156–3160` comparison-yields-right-operand
  verified), M-I (P3 gate producer+caller audit + total-Bool contract, line 463).
- **No layering regression:** still `.vagent` sources + new `TEST()`s only; no committed C++
  change. **No consistency regression found** beyond the MINORs above — the three markup defects
  (one carried, two new) are the only places the revision visibly slipped.

## Notes for the final mechanical sweep

Before sign-off, a formatting pass should fix: line 276's `"&&"`/`\`"` cell, lines 393–395's broken
sentence/bullet, line 539's truncated cell, and re-check the whole §5 table + Appendix A for sibling
cell damage (the table is wide; the same edit that mangled 276 and truncated 539 suggests a
width-related paste error). The wording items in MINOR-5/6 are precision fixes, not blockers.

VERDICT: CONVERGED
