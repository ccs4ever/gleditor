# Round 3 critique: ZigZag (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root (`apps/common/xanadu/vagent/` for compiler/checker
sources, `apps/common/xanadu/vagent/stdlib/` for `.vagent`). Tally: **0 BLOCKING, 0 MAJOR, 5 MINOR**
(3 carried from Round 2, 2 new). Both of my Round-2 MAJORs are resolved; what remains is MINOR-grade.

## Status of my Round-2 findings

- **MAJOR-1** (§4 Track B contingent sketch — `?code` binds whole `Opt<Int>`, both alternatives presume
  U-1 resolution (a)): **RESOLVED** — plan lines 240–244 now gate the whole contingent form on
  "only after `U-1` unifies the type", offer the verified `fragment.vagent:64–80` idiom
  (`let head := …; if head != none then { let h := head! … }` — confirmed at
  `fragment.vagent:64–74`), and use the corrected payload pattern
  `match byte_at(c,0) with { none => false, Some(?code) => … }` explicitly gated on "*if* `U-1`
  resolves `byte_at` to `Opt<Int>`", with the note "`?code` alone would bind the whole `Opt`, not the
  payload". `Some(?code)` is the tested Opt-payload form (`vagent_checker_test.cpp:2163–2173`). The
  U-1 resolutions are as I cited (`…implementation-plan.md:1717–1728` =
  `vagent-harmonization-and-missing-features-implementation-plan.md`: (a) ops produce `none` /
  `Opt<Int>` preserved, (b) fail-on-bad-input / checker `Int`); `none`/`Some` patterns require the
  Opt target, so the gating is direction-consistent. Residual nit (not a finding): the (b)-direction
  revival (`if`-wrapped comparisons, no `let`-bound `byte_at`) is acknowledged only as "the exact
  pattern depends on the `U-1` resolution direction" — acceptable since Track B is deferred anyway.
- **MAJOR-2** (§5 `classify_*` row prescribed invented `decl.module`/`decl.import`): **RESOLVED** —
  the row (plan line 281) now reads `keyword → invented "stmt.*"/"decl.*"` with fix "**redesign,
  don't convert** — these tags don't exist in `kR1AstKinds`; re-derive against the real structural
  tags or mark `// reserved` (module/import are program-level, marshalled as bare `"import"` cells,
  `parser.cpp:330–333`)". Verified `parser.cpp:330–333`: `program.module = modulePath()` and
  `while (word("import"))` — program-level constructs, not `DeclKind`s. `decl.module`/
  `decl.import`/`decl.unknown`/`stmt.*` now appear only as *named-invented* in §5, §7 (lines
  425–428) and Appendix A (line 532); the "add real" instruction is gone everywhere.
- **MINOR-1** (`operator_precedence` kept an unpriced `Map` escape hatch): **RESOLVED** — §5's Map
  row (line 293) now reads "`match` preferred (literal dispatch); `Map<Str,Int>`+`m.get(op) ?? 0`
  acceptable if hoisted to agent `var`" with pricing "per-call rebuild unless hoisted" — exactly the
  hoisting-target + pricing my fix asked for. §4's parenthetical ("or `Map<Str,Int>` … if a
  name→value table is preferred", lines 253–255) is unchanged but explicitly delegates to WS3, where
  the constraint now lives; cosmetic residual only.
- **MINOR-2** (`fragment` row a stub — "match per site" names no functions): **NOT RESOLVED** —
  carried forward as MINOR-1 below.
- **MINOR-3** (`std:chars` "manifold module" doesn't pin rank topology): **NOT RESOLVED** — carried
  forward as MINOR-2 below.
- **MINOR-4** (malformed GFM rows): **PARTIAL** — the `is_keyword` row is fixed (the
  `**30** \|`-disjuncts` phrasing is gone; branches column is now plain `30`). The
  `emit_binary_opcode` row (line 276) is still truncated mid-token — the cell ends `` `" `` with a
  dangling `/` and unclosed code span; the intended note was evidently "drop arms for non-existent
  `"&&"`/`"||"`" (both dead arms confirmed at `emitter.vagent:154–155`), but `"||"` contains pipes
  that split GFM cells and would need `\|` escaping. Carried forward as MINOR-3 below.

## BLOCKING

None. Committed scope remains `.vagent`-source-only; the revised text introduces no new cell,
dimension, or topology claims — verified below.

## MAJOR

None.

## MINOR

### 1. (carried, was R2 MINOR-2) §5 `fragment` row still a stub — "match per site" names no functions

Plan line 287 is unchanged: `fragment/emit dispatch | fragment | ~ | spec → cell/op | match per site`.
The actual dispatch sites remain unnamed anywhere in the plan: `is_pure_descriptor`/
`is_closed_descriptor` (`fragment.vagent:21–27`), `validate_descriptor_invariants` (`:51`), and the
`Opt` flow in `build_and_register` (`:64–80` — the very idiom §4 Track B now cites). P-R6 lists
`fragment.vagent` in scope but adds no per-def detail. An implementer must still survey the file
unaided. Non-blocking: P-R6's file-level scope plus the plan's generate-counts-from-files method
cover it, but the row is the only one in the table with zero specifics.

### 2. (carried, was R2 MINOR-3) `std:chars`/`std:scan` still doesn't pin the rank topology

§9.5 (line 489) says "a `std:chars`/`std:scan` manifold module once 5.2 lands"; §3 item 4 and
Appendix A say "module". Nowhere does the plan state the contract my fix asked for: file the
canonical keyword/char-class vocabulary as cells on a `d.*` rank resolved by rank walk (the
`d.ast.kinds`/`mintOpcode` precedent), with `Str`-literal `match`/`Map` tables interim-only,
anchored by Appendix A. Appendix A itself is now real and oracle-generated (good), but it doesn't
draw the interim-vs-filed-rank distinction. Non-blocking: the module is deferred past 5.2 and the
disposition deferred its design, but the one-sentence pin costs nothing and prevents a fifth drift.

### 3. (carried, was R2 MINOR-4 partial) `emit_binary_opcode` row still truncated mid-token

Plan line 276's wildcard cell ends `` drop arms for non-existent `"&&"`/`" `` — dangling `/`,
unclosed code span, and the second dead arm (`"||"`, confirmed at `emitter.vagent:155`) is lost.
Fix properly: `` drop arms for non-existent `"&&"`/`"\|\|"` `` (pipes inside the code span must be
backslash-escaped or the cell splits).

### 4. (new) §6b decision-rule sentence is broken across a blank line into an orphan bullet

Plan lines 392–395: "…reserve the clause bank for write/mutate (`believe`/`revise`/`forget`) once
5.2" — blank line — "- agent-cell binding land." Renders as an incomplete sentence plus a stray
list item; evidently meant "once 5.2 dispatch + agent-cell binding land." Same defect class as the
§8 closing-sentence bug the disposition already fixed once.

### 5. (new) Appendix A is missing the `in_class`/`scan_class` caveats the disposition recorded as accepted

`r2-disposition.md` lists under "Semantic caveats recorded in Appendix A (ACCEPTED)": the
`in_class` pure-goal `c ? any(set) & true | false` alternative, the `&pos`=1 precondition, the
linear `Str`-charset cost, and the `scan_class` `| ""` total-vs-failing variant. Appendix A's
char-class row (line 538) and closing caveats paragraph (lines 543–546) cover the whitespace
divergence, `#`-comment, `find`/`upto`, `byte_at`/`U-1`, `pos` dead code, and the
`operator_precedence` sentinel — but none of those four. They matter for the deferred
`std:chars` design (the `&pos`=1 precondition and per-call charset scan are exactly the costs a
rank-filed vocabulary would amortize). Non-blocking, but the disposition's "recorded" claim is
currently unmet.

## Purity re-verification (the Round-3 focus areas)

- **Appendix A oracle table (lines 530–541): pure.** Every row names an existing C++ oracle —
  `kR1AstKinds` (**91**, `r1_ast.hpp:13–115`), `OpcodeKind` (**68** = 57 non-scan + 11 `Scan*`,
  `vortex_vm.hpp:28–143`), `isReservedWord` (**69** words, `token.cpp:9–79` — `words[]` array
  confirmed), scan builtins admitted-vs-lowered with `bal`/`tab_end` phantom, `find`/`upto`
  first-result-only (no re-choice opcode vs `std:goal/to`'s `#GOAL_TO_RECHOICE`), belief phantom
  names, precedence/sigil/escape domains. Spot-verified the new cites: `checker.cpp:2956–2984`
  admits `ForBelieves`/`Believes`/`FindAll`; `compiler.cpp:2218–2224` refuses them ("loop
  constructs are not supported…"/default); `checker.cpp:1123` types `pos` 0-arity while
  `compiler.cpp:4264–4277` lowers a 1-arg form — the "checker-unreachable dead code" caveat is
  accurate. No invented ranks or dimensions; `std:chars` is deferred and Appendix A is a doc
  contract, not cells.
- **`match` zero-cell vs `Map` cell-rebuild pricing: pure and accurate.** §5 (lines 264–268)
  states `match` lowers deterministically with zero cells / no choice points for literal→literal,
  kind-tag and opcode dispatch (consistent with my R2 verification — scalar `match` → Eq/Branch
  chain, `compiler.cpp:1269–1271`), and prices the `Map` literal per-call rebuild (~3N cells +
  N×`#MAP_SET` + AVL churn, `compiler.cpp:4393–4425` → `vortex_stdlib.cpp:4320–4477`). The `Map`
  table is "(none currently)"; `operator_precedence` carries the hoisting + pricing constraint.
  No proposed topology writes a second posward/negward neighbor on any `(cell, dim)`.
- **§6b belief-substrate honesty: substantially delivered.** Per-def fate table (lines 363–368)
  covers all eight candidates with correct fates — every def name verified live in `mind.vagent`
  (`holds_fact`:201, `match_belief`:213, `match_pattern_triple`:219, `query_pattern`:227,
  `query_belief_object`:239, `can_trigger_plan`:273, `evaluate_maintain_condition`:282,
  `should_trigger_restoration`:286 — the `== false` bug confirmed at :287). Phantom list
  (`believes`/`findall`/`for believes`/scalar `believes`/`forget ?var`), landed list, top-level-only
  placement pointer, all six doc-vs-landed divergences, the §7.2 fork with a decision rule, and
  the member-def host-verb residual (`decls.cpp:1869–1904,243` + `meta.cpp:1078–1081`) are all
  present — only the decision-rule sentence itself is malformed (MINOR-4).
- **No new invented vocabulary:** `decl.module`/`decl.import`/`stmt.*`/`decl.unknown` now appear
  only as named-invented (§5:281, §7:426, App A:532); `expand`'s `"paren"` tag and
  `SystemDimensions` re-encode route to "the filed dimension vocabulary" (line 286) — filed ranks,
  not new ones; belief/intention targets remain the existing `d.*` ranks (`d.belief`, `+d.clause`,
  `d.vars`, `meta.cpp:967–1149,1364–1419`).

VERDICT: CONVERGED
