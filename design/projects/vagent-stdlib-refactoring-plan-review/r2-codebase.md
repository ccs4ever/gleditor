# Round 2 critique: Codebase Expert (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root. Tally: 0 BLOCKING, 2 MAJOR, 5 MINOR.

## Status of previous BLOCKING/MAJOR findings (Rounds 2+ only)

- R1.B1 (No Proposal Register for 11 `.vagent` rewrites): RESOLVED — §10 now carries
  `P-R1`…`P-R7` covering all 13 stdlib files (lexer/parser/ast/checker/emitter individually;
  `decls,expand,fragment,resolve,mind,arbitration` as P-R6; live `compiler,coordinator` as
  P-R7) with per-entry change, "why not in caller/compiler", cost, and fallback columns.
- R1.M1 (Fabricated `is_decl(kind)`-from-`on` citation): RESOLVED — §1 now cites only real
  sibling-call edges; all verified: `is_expr`→`is_literal` (`ast.vagent:15`),
  `should_lower`/`should_stub`→`decl_disposition` (`decls.vagent:45,51`),
  `match_pattern_triple`→`match_belief` + `evaluate_maintain_condition`→`holds_fact` +
  `should_trigger_restoration`→`evaluate_maintain_condition` (`mind.vagent:220–222,283,287`),
  `configure_descriptor`→`is_pure_descriptor`/`is_closed_descriptor`
  (`fragment.vagent:35–36`), and the `ResolveIdentsPass` test agent — which genuinely *executes*
  a member-def call (`isd := is_decl(kind)` inside `on Probe`,
  `tests/xuzz/vagent_executor_test.cpp:5277`), stronger evidence than checker-acceptance.
  `is_decl` itself still has zero callers (`ast.vagent:47` only) — correctly not cited as a call
  site.
- R1.M2 (`boolGate`/truthiness + `where`-guard leniency misstated): RESOLVED — §2 now states the
  three-tier rule accurately: `boolGate` gates only `Scalar::Bool` conditions
  (`compiler.cpp:641–646`), other values are goal predicates whose value is discarded; decl
  `where`/`when`/`holds`/`succeed when` guards pass `allowBareBool=true`
  (`checker.cpp:3312,3573,3620`; plan-arm guards `3598`; await-guard `3100`); match-arm `where`
  guards are strictest (`checker.cpp:2743` default `false`, refusing bare `Bool`, plus the
  single-`l cmp r` requirement at `compiler.cpp:1292–1307`). Verified line-by-line.
- R1.M3 (Track B `byte_at` idiom uncompilable): RESOLVED — Track B removed from committed scope;
  the checker `Opt<Int>` (`checker.cpp:1082–1083`) vs emitter `Int`
  (`compiler.cpp:1490–1498`) split, unwrap refusal (`compiler.cpp:1018–1020`), and OOB
  backtrack (`vortex_vm.cpp:1989–1997`) are all disclosed and correctly cited; revival gated on
  `U-1` (`…implementation-plan.md:1717–1728` verified — the decision-blocked bullet is at
  1718–1729). Contingent form correctly cites the `fragment.vagent:64–80` Opt/`!= none`/`!`
  idiom.
- R1.M4 (Dead-code accounting inconsistent): RESOLVED — WS1.3 reframed as transitive
  classification with `// reserved — awaiting 5.2 dispatch` marking; no root deletion; the false
  "every def in parser.vagent" claim is explicitly retracted (`is_binary_operator`→
  `operator_precedence`, `parser.vagent:109–111` verified).
- R1.M5 (Test-coverage caveat overstated): RESOLVED — §5 now correctly states member-def
  `match`/`Map` *is* checker-tested via `diagnostics()` (`vagent_checker_test.cpp:132` =
  `RejectsBareBoolMatchGuardsAndContracts`, `2121–2230` =
  `PatternMatchingAndExhaustiveness` with `def f` inside `agent A` — verified) and only the
  compile/exec path is expression-level; P0 probes correctly require `agent { on Ev { … } }`
  firing clauses.
- R1.M6 (`is_meta_reserved` numbers wrong): RESOLVED — verified against
  `checker.cpp:147–157` (`isStdMetaReservedName`, exactly 24 names): `checker.vagent:21–38` has
  15 names = 13 of the 24 + 2 extras (`reify`, `validate` — both real `kVerbs` members,
  `decls.cpp:330–374`, just not in the reserved list), missing exactly the 11 claimed
  (`run value_of grab_of step_of values_of set_values set_var link_of links_of set_link
  append_link`). `is_impure_call` (`checker.vagent:74–86`, 10 names) indeed misses the 14-name
  graft/learn/prune/unlearn/set_weight/sprout_synapse impure set (`checker.cpp:1290–1307`).
  `is_bitwise_op`'s `^`/`<<`/`>>` confirmed nonexistent (no such tokens in `lexer.cpp`/
  `parser.cpp`); `infer_binary_type` returning `"Bool"` for comparisons and `infer_unary_type`
  `"Bool"` for `not` both contradict the real semantics (`checker.cpp:2424–2439`, goal-negation
  →`Unit`).

All corrected counts re-verified against the repo: `kR1AstKinds` = **91** (`r1_ast.hpp:13–115`,
counted programmatically); `is_keyword` = **30** `|`-disjuncts (`lexer.vagent:54–59`, counted);
meta-reserved = **24** (`checker.cpp:147–157`); `is_impure_call` gap = **14**; arbitration
four-slot defs = exactly **9** (`enroll_intention`, `get_intention_state`, `get_intention_step`,
`advance_step`, `park_on_event`, `wake_on_percept`, `check_deadlines`, `complete_intention`,
`select_highest_priority_ready` — `reset` touches no slots, so R1's "8–10 incl. reset" was loose
and the plan's 9 is exact); `classify_decl_kind` = 11 arms / `classify_statement_kind` = 10
(`parser.vagent:124–151`); `kind_tag_id` = 27 branches (`ast.vagent:89–118`);
`next_token_kind`/`next_token_text` = 26+10 dispatch arms (`lexer.vagent:65–174`);
`opcode_kind`/`opcode_name` = 57 branches each (`emitter.vagent:18–77,79–138`);
`emit_binary_opcode` = 15 branches incl. dead `"&&"`/`"||"` (`emitter.vagent:140–157`).

## BLOCKING

None.

## MAJOR

### 1. (§7, line 360) "live 67-op enum" is wrong — `OpcodeKind` has 68 enumerators

**Problem:** §7 states "`emitter.vagent` opcode tables stale — 57 entries vs live **67**-op
enum". The `OpcodeKind` enum at `vortex_vm.hpp:28–143` contains **68** enumerators
(`Add`=0 … `ScanSubject`=67), counted two independent ways. The R1 disposition's "correction"
("`OpcodeKind` = 67 entries … not 68") was itself the error: 67 is the *last ordinal*
(`kLastOpcodeKind = ScanSubject`, `vortex_vm.hpp:146`), not the count. The composition is 57
non-scan ops (ordinals 0–56, matching the `.vagent` tables exactly) + 11 `Scan*` ops
(ordinals 57–67: `ScanPush,ScanPop,ScanTab,ScanMove,ScanMatch,ScanMany,ScanUpto,ScanAny,
ScanFind,ScanPos,ScanSubject`). An implementer generating the canonical appendix "from C++
oracles" per §3.4 will produce 68 rows and find the doc asserting 67 — the same
hand-count-vs-oracle drift the plan exists to eliminate.

**Evidence:** Plan line 360; `vortex_vm.hpp:28–143` enumerator list (68 names verified by
extraction); `vortex_vm.hpp:145–146` (`kLastContentDecodableOpcode = FieldSet` (54),
`kLastOpcodeKind = ScanSubject` (67)); `emitter.vagent:15` comment "(57 Vortex Opcodes)" and
its 57-branch tables at `18–77`/`79–138` covering ordinals 0–56 only.

**Fix:** "57 entries vs live **68**-op enum (ordinals 0–67); the `Scan*` range occupies
ordinals 57–67" — or better, per the plan's own rule, cite the oracle and drop the hand-count:
"vs the live `OpcodeKind` enum (`vortex_vm.hpp:28–143`; tables cover ordinals 0–56, `Scan*`
57–67 missing)".

### 2. (§5, line 263) "add real `decl.module`/`decl.import`" — neither tag exists in `kR1AstKinds`

**Problem:** The `classify_statement_kind`/`classify_decl_kind` row instructs: "fix
`"decl.method"`→`decl.fn`, add real `decl.module`/`decl.import`". `decl.module` and
`decl.import` are **not** real tags — they are among the invented tags §7 itself lists as stale
(line 348: "`decls.vagent`/`classify_decl_kind` use `decl.method`/`decl.behavior_use`/
`decl.module`/`decl.import`"). The canonical 91-tag set (`r1_ast.hpp:13–115`, enumerated)
contains 19 `decl.*` tags — `decl.agent, decl.event, decl.record, decl.predicate,
decl.question, decl.capacity, decl.skill, decl.behavior, decl.goal, decl.plan, decl.fn,
decl.answer, decl.handler, decl.field, decl.uses, decl.install, decl.behavioruse,
decl.belief, decl.lifecycle` — with **no** `decl.module`, `decl.import`, `decl.method`,
`decl.param`, or `decl.unknown`. `DeclKind` (`ast.hpp:210–230`) likewise has no Module/Import
enumerator — module/import are program-level (`parser.cpp:330–333` fills
`program.module`/imports, not `Decl` nodes); the only import-ish tag is bare `"import"`
(index 86). §5 tells the implementer to *add* tags that §7 calls stale and that the canonical
vocabulary does not contain — an internal contradiction that would emit invalid kind strings.

**Evidence:** Plan lines 263 vs 344–348; `r1_ast.hpp:13–115` full tag enumeration;
`ast.hpp:210–230`; `parser.cpp:330–333`; `classify_decl_kind` arms at `parser.vagent:138–151`
(emitting `decl.module`/`decl.import`/`decl.unknown` today).

**Fix:** Replace with the real mapping: "`decl.method`→`decl.fn`, `decl.behavior_use`→
`decl.behavioruse`; `module`/`import` are not `Decl` nodes — map `import`→`"import"` and drop
or reroute the `module` arm (no `decl.module`/`decl.import` tag exists)". Restate §7's parenthetical
to name the actual real tags rather than "etc.".

## MINOR

### 1. (§5, line 258; §8, lines 386–389) Two formatting defects the disposition claimed fixed

**Problem:** (a) The `emit_binary_opcode` table cell still ends mangled — `` `_ => fail`;
remove dead `"&&"`/\`" `` (a stray backslash-quote where `"||"` was meant); the R1 "malformed
GFM table cell" was not fixed, only moved. (b) Lines 386–389 break mid-sentence: "…it is
`.vagent`-source" then a blank line and a stray bullet "- test additions only (the P0 `TEST()`s
are new C++ test files…)" — reads as an unintended list item, not the intended parenthetical.

**Evidence:** `design/vagent-stdlib-refactoring-plan.md:258,385–389`.

**Fix:** `` `_ => fail`; remove dead `"&&"`/`"||"` arms ``; rejoin 386–389 as "…it is
`.vagent`-source and test additions only (…)".

### 2. (§3, lines 124–136) Caller-column slips in the duplication table

**Problem:** (a) `is_whitespace`'s only caller is `skip_whitespace_and_comments`
(`lexer.vagent:182`), itself an uncalled root — not "`next_token_*`" (neither
`next_token_kind` nor `next_token_text` calls it; verified by full read + grep). (b)
`is_ident_start` is called only by `next_token_kind:73`/`next_token_text:145` — `scan_ident`
does **not** call it (its body is a single `src ? (tab(many(…)) | "")` scan). (c) "Seven copies
of the scanner shape" enumerates six named defs (`lexer:41–51` ×3, `parser:33–43` ×3); the
seventh site is `parser.skip_whitespace`'s `rest ? (tab(many(…)) | "")` at `parser.vagent:48`,
outside the cited range and unnamed.

**Fix:** Correct the caller cells ("`skip_whitespace_and_comments` (dead root)"; "`next_token_*`
only") and either name `skip_whitespace` as copy #7 with range `parser:33–51` or say "six defs,
seven sites".

### 3. (§5, line 267; §7, lines 344–346) `decls:21–51` doesn't cover the classifiers; `lit.record` still missing

**Problem:** (a) The `is_*_decl classifiers ×5 + decl_disposition` row cites `decls:21–51`, but
the five classifiers (`is_callable_decl`…`is_state_decl`) live at `decls.vagent:60–96` — the
cited range covers only `decl_disposition`/`should_*`. (b) §7's invented-tag examples
(`lit.cell`, `dot`, `scan`, `decl.method`, `decl.param`) still omit `lit.record`
(`ast.vagent:10`), which R1 explicitly flagged and the disposition said would be completed; the
generic "fix stale tags to `kR1AstKinds` (91)" directive covers it, but the enumeration remains
incomplete.

**Fix:** Cite `decls:21–96` (or split rows); add `lit.record` to the §7 list.

### 4. (§7, lines 349, 266) Residual count/wording imprecision

**Problem:** (a) "`is_meta_reserved` has 15 of 24 real names (+2 extras)" — it has 15 names
*total*, of which 13 are in the 24-name reserved list and 2 (`reify`, `validate`) are extras;
"15 of 24" overstates coverage (13 of 24). §5's "missing 11+2 extras" is the accurate phrasing —
use it in §7 too. (b) "`is_unary_operator` (omits `*`, `!` prefix-vs-postfix)" — `!` **is**
present (`parser.vagent:115`); only `*` is missing (level-12 unary per
`agent-language.md:1399`). The prefix-vs-postfix distinction for `!`/`?` is real but the parenthetical
misstates what is omitted.

**Fix:** "13 of the 24 real names + 2 extras (`reify`/`validate`)"; "omits `*`; `!`/`?` need
prefix-vs-postfix disambiguation".

### 5. (§1 line 39, §3 line 170, §8 line 380, §9 line 405) "§3.4" has no such subsection; `P-R<k>` deviates from `P<k>`

**Problem:** "§3.4" is referenced four times as the canonical-vocabulary appendix location, but
§3 contains only "### The duplication (evidence)" and "### Plan" — the appendix is §3 plan
item 4 (line 170). An implementer looking for a §3.4 section finds none. Relatedly, the
register's `P-R1`…`P-R7` ids deviate from the standing `P<k>` convention (justified implicitly by
avoiding collision with companion plans' P26–P39, but never stated).

**Fix:** Either add a "### 3.4 Canonical vocabulary appendix" heading or refer to "§3 plan item
4"; add one clause in §10 noting `P-R<k>` is this plan's register namespace continuing after
P39.

VERDICT: NOT CONVERGED
