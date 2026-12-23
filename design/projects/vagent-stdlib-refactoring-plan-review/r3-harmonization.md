# Round 3 critique: VAgent Harmonization Expert (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root. Re-checked against the *current* harmonized spec
(`vagent-language-harmonization.md`, `vagent-agent-language.md` §8.4/§8.9/§9.3, and
`vagent-open-question-resolutions.md`), and every load-bearing `file:line` cite re-verified against
the worktree. Tally: 0 BLOCKING, 0 MAJOR, 4 MINOR.

## Status of Round-2 findings

### MAJOR

- **R2.M1 — invented `decl.module`/`decl.import`/`stmt.*`/`decl.unknown` tags (§5): RESOLVED.**
  The `classify_statement_kind`/`classify_decl_kind` row (plan line 281) now reads "**redesign,
  don't convert** — these tags don't exist in `kR1AstKinds`; re-derive against the real structural
  tags or mark `// reserved` (module/import are program-level, marshalled as bare `"import"`
  cells, `parser.cpp:330–333`)". §7 (lines 426–428) and Appendix A (line 532) now consistently
  classify all four as *invented* tags to remove, not add. Verified: `kR1AstKinds`
  (`r1_ast.hpp:13–115`) has exactly **91** tags — 19 `decl.*` kinds, no `decl.module`/
  `decl.import`/`decl.method`/`decl.param`/`decl.behavior_use` (the real spellings are `decl.fn`,
  `decl.behavioruse`, plus structural `"param"`/`"plan.arm"`/`"contract"`/`"goalclause"`);
  `DeclKind` (`ast.hpp:210–231`) has no `Module`/`Import`; `parser.cpp:330–345` puts module on
  `program.module` and imports on `program.imports`. No surviving text directs an implementer to
  emit the invented tags. P-R2's register row matches ("redesigned against real `kR1AstKinds`
  (not converted)").

### MINOR

- **R2.m1 — Track-B `?code` binds whole `Opt<Int>`: RESOLVED.** Plan lines 241–243 now state
  "`?code` alone would bind the whole `Opt`, not the payload" and prescribe
  `match byte_at(c,0) with { none => false, Some(?code) => … }`, gated on `U-1`'s resolution
  direction, with the `fragment.vagent:64–80` `!= none` + `!` idiom kept as primary (verified at
  `fragment.vagent:66–80`: `if head != none then { let h := head! … }`). Verified against
  `emitPatternTest` (`compiler.cpp:2754–2775`): `LogicVariable` copies the entire subject cell;
  the `Some` ctor arm tests the sub-pattern against the payload cell itself (erased-Opt encoding).
- **R2.m2 — `operator_precedence` wildcard semantics: PARTLY RESOLVED.** The `Map` form now spells
  `m.get(op) ?? 0` explicitly (plan line 293), preserving the `else 0` that `is_binary_operator`
  (`parser.vagent:109–111`, `operator_precedence(op) > 0`) depends on. But `match` is the *preferred*
  form and its `_ =>` arm is still unstated — `_ => 0` preserves behavior, `_ => fail` changes
  unknown-op handling (goal-failure propagates through the `if operator_precedence(op) > 0`
  condition to `else false` — observably similar here, but other callers would differ). See MINOR-1.
- **R2.m3 — `is_meta_reserved` count phrasing: RESOLVED.** §7 line 428 now reads "13 of 24 real
  names (+2 extras `reify`/`validate`)" and §5 line 280 "(24 real, missing 11+2 extras)" — consistent.
  Verified exactly: `checker.vagent:21–38` has 15 entries = 13 of the 24-name `isStdMetaReservedName`
  oracle (`checker.cpp:147–157`) + `reify`/`validate`; the 11 missing are `run`, `value_of`,
  `grab_of`, `step_of`, `values_of`, `set_values`, `set_var`, `link_of`, `links_of`, `set_link`,
  `append_link`.
- **R2.m4 — "seven copies" enumeration: RESOLVED.** §3 lines 150–153 now read "Six named copies of
  the scanner shape … plus one inline use … and an inline `?`-scan at `parser.vagent:48`." Verified:
  six `scan_*` defs (`lexer.vagent:41–51`, `parser.vagent:33–43`) + the inline
  `rest ? (tab(many(" \t\n\u{0d}")) | "")` at `parser.vagent:48`.
- **R2.m5 — formatting defects: PARTLY RESOLVED.** Fixed: §8 closing sentence (lines 469–472 now
  coherent), header cites `r2-disposition.md`, the `is_keyword` row's stray `|` is gone, and the
  count phrasing is aligned. **Still broken:** the `emit_binary_opcode` cell (line 276) still ends
  `drop arms for non-existent `"&&"`/`"` — the intended `"&&"`/`"||"` dead-arm note (verified real
  at `emitter.vagent:154–155`) remains garbled. **New defect:** Appendix A's precedence row
  (line 539) is truncated mid-cell — "13 levels; `?` scan at level 2 (below `" ends in an unclosed
  backtick and an incomplete sentence. Header still says "Round-2 **vortex** critique", again
  underselling the twelve-critic `r2-disposition.md`. See MINOR-2.

### Carryover note (R1.m3)

The precedence/associativity table is still only *cited* (`agent-language.md:1387–1401`), not
inlined — but Appendix A now at least *names* the domain (line 539), half-closing the gap my r2
PARTLY flagged; the cell being truncated keeps it PARTLY.

## Harmonization re-verification (this round's core check)

Re-checked the plan against the current spec on every axis named in the brief:

- **Dual-form scan (`subject ? expr` + `scan subject with {}`):** §2 lines 90–93 correctly state
  Form B (`?`, P33-retained) alongside Form A (`scan … with`, "the only `scan` keyword form"), both
  lowering to `Binary "?"` — verified `parser.cpp:1550–1561` desugars `scan s with {…}` to
  `Binary "?"`. `?` at precedence level 2, non-associative, below every other binary op — matches
  `agent-language.md:1387–1401` (level 2) and the `Scan ::= ToExpr [ '?' ToExpr ]` grammar
  (single optional `?` ⇒ non-associative). §9.1 correctly calls Form A "the recommended
  multi-statement form" per spec §4.2.
- **Sigil disambiguation:** §2 lines 57–59 + Appendix A line 540 match spec exactly — `?var`
  logic var, `opt?` soft unwrap (`#Fail` on `none`), `opt!`/prefix-`!` generation-or-force-unwrap
  (`agent-language.md:1298–1301` — the plan's "generation/force-unwrap" is the spec's own wording),
  postfix `!` hard unwrap, `??`, `?.`. The operand-start disambiguation (`opt? - 1`, `opt? (e)`,
  `a?[1]` parse as scans; `(opt?)[1]` required) matches `agent-language.md:1752–1758`.
- **Precedence:** the `?`=8 bug claim verified — `parser.vagent:104` gives `?` precedence 8 vs spec
  level 2 (below `|`/`&`); the table misses `<-`/`??`/`or`/`and`/`..`/`to`/`by`/`++` (verified
  `parser.vagent:90–107`). The 13-level canonical table lives at `agent-language.md:1387–1401`.
- **Unwrap forms:** `opt?`/`opt!`/`?.`/`??` lowering rows verified (`agent-language.md:1873–1875`).
- **`match`:** pattern inventory (literals/`_`/`?var`/ctor/tuple/list-spread/record) matches the
  landed `emitPatternTest`/`preflightPattern` (`compiler.cpp:2744–2800+`); exhaustiveness→
  `TypeMismatch`, `_ =>` requirement, `E313` diverging-`else`, and the strictest match-arm `where`
  (single `l cmp r`, `compiler.cpp:1292–1307`) all verified. "Zero cells / no choice points" is
  imprecise — see MINOR-4.
- **`Map`:** `Map{"k":v}` literals, `m[k]`→`Opt<V>` reads (`checker.cpp:2515–2518`), `m[k]:=v`
  Map-only (`compiler.cpp:~1052–1066`), `m[k].field := v` refused (LHS `Identifier`/`Index` only,
  `compiler.cpp:1041–1045`), per-call `#MAP_CREATE`+N×`#MAP_SET` rebuild (`compiler.cpp:4393–4425`)
  all verified. The pending tripartite lookup rule is real
  (`vagent-harmonization-and-missing-features-implementation-plan.md:834–862`), so `m.get(k) ?? 0`
  is correctly future-proof.
- **Goal semantics:** the §2 placement/lowering matrix and §6b are now accurate — `predicate`/
  `question`/`event`/`record` top-level-only (`parser.cpp:895–896` gate), `goal`/`plan` top-level +
  agent/behavior member (`parser.cpp:851–856`, Skill/Capacity refused), `on` member-only
  (`parser.cpp:839`), `holds` maintain-clause-only (`checker.cpp:3513–3527`), the belief peel
  existing only for `Holds` clauses (`decls.cpp:1700–1770` vs the direct `emitHead` refusal path
  for succeed/drop at `decls.cpp:1851–1864` — so the spec's own `succeed when believes …` example
  genuinely does not lower), `believes`/`findall`/`for believes`/scalar `believes` phantom
  (checker-admitted `checker.cpp:2956–2984`, compiler-refused `compiler.cpp:2218–2224` + default),
  `forget ?var` marshal-refused in host-step position (`decls.cpp:446` comment + `marshalTermExpr`
  ground-terms-only), `await <predicate>` belief form (`executor.cpp:1603–1632`), `key` params
  (`parser.cpp:529`, `checker.cpp:905–908`), host verbs spine-only on clause bodies
  (`decls.cpp:1466–1467,2056–2057`; `DeclKind::Method` gets `emitDeclHead` with no spine,
  `decls.cpp:1869–1904`; `image.stubbed` suppression at `decls.cpp:243`; `MetaRuntime::believe`
  fails without `binds_.agentCell`, `meta.cpp:~967–970,1078–1081`), substrate real
  (`meta.cpp:967–1149` belief banks on `d.belief`/`d.clause`/`d.source`/`d.grab`, intentions on
  `d.vars` at `meta.cpp:1364–1419`, `d.source` = `{peer,turn}` record at `meta.cpp:1091–1103`,
  executor wiring `executor.cpp:1735–1753`), maintain machinery at `executor.cpp:3141–3249`.
  `?`-scan operand admission split verified (`checker.cpp:1114–1123` admits `bal`/`tab_end`;
  `compiler.cpp:313–315` lowers only the other nine — `bal`/`tab_end` phantom; `subject`/`pos`/
  `scan` real `std:goal` exports at `vortex_stdlib.cpp:5633–5687`). Opcode count 68 verified
  (`vortex_vm.hpp:28–143`: 57 non-scan 0–56 + 11 `Scan*` 57–67, `kLastOpcodeKind`=67 ordinal).
  Keyword oracle 69 verified (`token.cpp:8–79`, counted). Byte-at split verified
  (`checker.cpp:1082–1083` `Opt<Int>` vs `compiler.cpp:1490–1498` `Int`; OOB backtracks
  `vortex_vm.cpp:1989–1997`; 0-based bridge `compiler.cpp:4151–4156`; `pos` 1-arg dead code
  `compiler.cpp:4264–4277` vs checker 0-arity `checker.cpp:1123`). Match/`if`→`Choice`+`gate`
  (`compiler.cpp:3258–3266`), `==` yields right-operand value (`compiler.cpp:3156–3160`),
  `boolGate` (`compiler.cpp:641–646`), `and`/`or` Bool-only (`checker.cpp:2457+`), MicroVersion
  comparisons→`Bool` (`checker.cpp:2424–2439`), `holds_fact`/`query_pattern`/
  `query_belief_object`/`can_trigger_plan`/`match_belief`/`match_pattern_triple`/
  `evaluate_maintain_condition`/`should_trigger_restoration` all verified at the cited
  `mind.vagent` lines (the `== false` double-inversion at `mind.vagent:286–288` and the dead
  then-block at `arbitration.vagent:121–129` confirmed). `evaluate_precondition` is a true
  identity with zero callers (`arbitration.vagent:81–83`, sole grep hit). Slot-table counts
  verified: mind `b1_*`–`b8_*` (48 vars), resolve `s1_*`–`s8_*`, arbitration `i1_*`–`i4_*` with
  exactly 9 slot defs (enroll/get_state/get_step/advance/park/wake/deadlines/complete/select).
  Stale-vocab inventory verified: `ast.vagent` `lit.cell`/`lit.record`/`decl.param` invented,
  `expand.vagent:54` `"paren"`, `decls.vagent` `decl.method`/`decl.behavior_use`,
  `emitter.vagent` 57-entry tables with `else 0`/`else "#ADD"` collisions, `is_keyword` 30
  disjuncts (`lexer.vagent:53–63`) vs 69-word oracle, `is_meta_reserved`/`is_impure_call`/
  `is_bitwise_op`/`infer_*` divergence claims consistent with `checker.vagent`. `[guard]` brackets
  confirmed at `compiler.vagent:62,77` + `coordinator.vagent:56,63,72,78`; `on`-clause census
  confirms only those two files are live (all 11 pass modules have zero `on` decls).
  `import std:goal` cargo-cult confirmed — e.g. `move`/`match`/`pos` imported but unreferenced in
  `lexer.vagent`/`parser.vagent` (`pos` is even shadowed by a parameter name at
  `parser.vagent:45`).

- **§6b §7.2-fork + phantom-name honesty vs the harmonization doc's own `mind.vagent` case
  study:** RESOLVED in substance. §6b now cites "harmonization §7.2's `mind.vagent` case study"
  explicitly, describes it accurately (`[Belief]` list + `Opt`-returning defs + `on QueryBelief`
  event-reply), enumerates `for`/`match`/`Opt`/`++`/`return` — all five verified to lower today —
  and states a real decision rule (list+`Opt`+event-reply for read-only queries; clause bank for
  write/mutate once 5.2 + agent-cell binding land). The per-def fate table, phantom-name list,
  placement matrix, doc-vs-landed divergences, and the member-def host-verb residual are all
  present and verified. Two residual nuances recorded as MINOR-3.

## BLOCKING

None.

## MAJOR

None.

## MINOR

### 1. (§5 `Map` table, line 293) `operator_precedence`'s preferred `match` form still lacks a stated wildcard arm

Carryover from R2.m2, now narrower. The `Map` variant spells `m.get(op) ?? 0` (preserves the
`else 0` semantics `is_binary_operator` relies on, `parser.vagent:106–111`), but the row prefers
`match` and never says whether the fallthrough arm is `_ => 0` (behavior-preserving) or
`_ => fail` (goal-failure propagation — changes unknown-op handling for any caller beyond
`is_binary_operator`). §5's own blanket rule ("Each `match` conversion states its wildcard
semantics", lines 311–312) makes the omission conspicuous.

**Fix:** append to the cell: "`match` arm `_ => 0` preserves `is_binary_operator`; `_ => fail`
propagates goal-failure — pick deliberately and audit callers."

### 2. Formatting: one carryover + one new broken cell + header undersell

- Line 276 (`emit_binary_opcode` row): still ends `drop arms for non-existent `"&&"`/`"` — the
  `"||"` half of the dead-arm note is still mangled (the dead `"&&"`/`"||"` arms are real,
  `emitter.vagent:154–155`; `&&`/`||` are not VAgent operators — the Tier-3 forms are `&`/`|`).
  Correct GFM needs the pipes escaped, e.g. `` `"&&"`/`"\|\|"` `` or reworded prose.
- Line 539 (Appendix A `precedence` row): truncated mid-cell — "13 levels; `?` scan at level 2
  (below `" — unclosed backtick, incomplete sentence. Presumably meant "(below `|`/`&`, above
  `:=`)" per `agent-language.md:1387–1401`; finish or cut the parenthetical.
- Line 5: "revised post Round-2 **vortex** critique" again names only one critic; the revision
  followed the full twelve-report `r2-disposition.md` (same undersell class as R1's header nit).

### 3. (§6b / §5 slot-tables / Appendix A) Harmonization §3.4 sentinel banishment is unrecorded for in-scope files

`vagent-language-harmonization.md` §3.4 explicitly names `mind.vagent` and `arbitration.vagent`:
"all optional fields and return values are harmonized to `Opt<T>`", banning `""`/`-1`/`0`
sentinels. Live violations sit exactly in this plan's deferred scope and nowhere does the plan
record the requirement:

- `query_belief_object` returns `""` on miss (`mind.vagent:248`) — the flagship §3.4 example.
- `get_intention_step` returns `-1` (`arbitration.vagent:213`); `get_intention_state` returns
  `"unknown"` (`arbitration.vagent:205`); `lookup_kind` returns `"unresolved"`
  (`resolve.vagent:131`) — magic-value returns of the banned class.
- Slot sentinel *initializers*: `i*_state := "idle"`, `s*_depth := -1` (the "0 for inactive
  states" analogue).

All are Phase-5/WS4b-scope defs (the slot-table paragraph already defers them to the substrate),
so nothing committed breaks — but §6b's "honest Phase-5 spec" and Appendix A's vocabulary
contract are precisely where a Phase-5 implementer would look, and the Opt-ification obligation
is absent. **Fix:** one line in §6b (or Appendix A) noting that the §7.2/slot-store conversions
must also Opt-ify these returns per harmonization §3.4.

### 4. (§6b §7.2-fork) Two accuracy nuances in the "lowers today" claim

- The §7.2 sketch's `beliefs.len()` is **not** landed: `len` method syntax is Map-gated
  (`checker.cpp:1592,1637,2541`; `compiler.cpp:430,478` `#MAP_LEN`), no `List.len` builtin or
  `std:collections` length export exists (`std:collections` is C++-internal plumbing,
  `vortex_stdlib.cpp:4012+`). The five constructs the plan *does* enumerate (`for`/`match`/`Opt`/
  `++`/`return`) all verified landed — the fork stands — but the target needs that one
  adaptation (count var, helper def, or dropped bound check) noted so "lowers today" isn't read
  as "verbatim".
- The §7.2 fork replaces the *store*, not just the query path: `add_belief` as a `[Belief]`-list
  append bypasses `d.clause`/`d.belief` entirely, so those beliefs are invisible to `believes`,
  `holds believes`, `await`, `on ±fact` triggers and `tell`/`untell` source tracking. The
  decision rule's read-vs-write framing ("reserve the clause bank for write/mutate") only
  partially captures this — under §7.2 even writes are plain defs; the real fork is
  *private-list-store* vs *shared-belief-bank*. Worth one clarifying clause since §6b is the
  Phase-5 spec.

Related wording nit (fold into MINOR-2's pass or ignore): "zero cells / no choice points" (§2
line 74, §5 line 264) is literally inaccurate — `match` lowering mints temporaries and literal
cells; the precise claim per `compiler.cpp:1266–1267` and `agent-language.md:1849` is "zero
`#Choice`/`#Fail` opcodes for pattern tests / no trail destruction".

## What did NOT change (affirmed)

The Round-1/2 architecture stands and survived re-verification: `match` over `Map` for literal
dispatch; `in_class`-on-`?` as the char-class mechanism (`?` stays per owner ruling, dual-form
scan intact); Track-B/`byte_at` removed pending `U-1` with the corrected `Some(?code)` contingent
sketch; belief substrate exists (`meta.cpp`) with the gap being 5.2 dispatch + agent-cell binding,
not substrate; phantom names (`bal`/`tab_end`/`believes`/`findall`/`for believes`/scalar
`believes`/`forget ?var`) consistently flagged; dead scaffold defs are `// reserved` spec;
value-consumed classifiers stay `def:Bool` with the §6a goal-native criterion and the `== false`
trap + producer-side audit now specified; Appendix A exists as the oracle-generated contract.

VERDICT: CONVERGED
