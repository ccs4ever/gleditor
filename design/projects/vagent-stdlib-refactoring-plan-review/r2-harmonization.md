# Round 2 critique: VAgent Harmonization Expert (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root. Tally: 0 BLOCKING, 1 MAJOR, 5 MINOR.

## Status of previous BLOCKING/MAJOR findings (Rounds 2+ only)

- R1.M1 (`byte_at` Track-B sketch ill-typed): **RESOLVED** — Track B removed from committed
  scope and gated on `U-1` (§4 lines 219–226); the corrected `fragment.vagent:64–80`
  `!= none` + `!` idiom is cited as the contingent form; §2 lines 63–70 now state the
  checker `Opt<Int>` vs emitter `Int` split, the OOB-backtrack caveat, and "No `.vagent`
  code may rely on `byte_at` until `U-1` lands"; the P0 `byte_at` probe is dropped (§8 P0).
- R1.m1 (scan-builtin list mislabeled): **RESOLVED** — §2 lines 91–97 now splits
  checker-admitted (`tab move tab_end find match upto many any bal subject pos`,
  `checker.cpp:1114–1123`) from compiler-lowered (`tab move match many upto any find pos
  subject`, `compiler.cpp:308–315`), marks `bal`/`tab_end` phantom, and names
  `subject`/`pos`/`scan` as the real `std:goal` exports (`vortex_stdlib.cpp:5633–5687`).
  Verified against all three sources.
- R1.m2 (`match` pattern grammar + exhaustiveness omitted): **RESOLVED** — §2 lines 71–78
  lists literals/`MicroVersion @<id>`/`_`/`?var`/ctor/tuple/list-spread/record, states
  enforced exhaustiveness → `TypeMismatch`, the `_ =>`/complete-cover requirement, and the
  `E313` diverging-`else` rule.
- R1.m3 (`operator_precedence` canonical table + `m.get` spelling + `is_unary_operator`):
  **PARTLY** — `m.get(op) ?? 0` is used throughout (§2:84, §4:236, §5:275) and
  `is_unary_operator` is in the stale-vocab sweep (§5:266), but the 13-level table is still
  only *cited* (`agent-language.md:1387–1401`), not inlined, and §3.4's oracle-generated
  appendix list (char sets, keywords, comments, `cells"…"`, `@<id>`, escapes, sigils) does
  not name the precedence/associativity table — the exact artifact the `?`=8 bug lives in.
- R1.m4 (`or` cannot replace `|` in `is_keyword`): **RESOLVED** — §6 lines 335–336 drops
  `or` and prescribes `match` StrLit arms ("Tier-2-clean, zero-cell, real-`Bool`").
- R1.m5 (postfix-`?`/scan disambiguation trap undocumented): **RESOLVED** — §2 lines 97–99
  states the operand-start rule with the `opt? - 1` / `opt? (e)` / `opt? !e` / `a?[1]`
  examples and the `(opt?)[1]` fix.
- R1.m6 (`byte_at`/`str_slice` 0-based exceptions): **RESOLVED** — §2 lines 63–65 and §7
  lines 364–365 record the deliberate 0-based contract, the UTF-8-byte yield, the
  `E101`-on-subscripts-only scope, and the `compiler.cpp:4151–4156` bridge.
- R1.m7 (verification caveat overstated; P0 probes need firing agents): **RESOLVED** —
  §5 lines 288–292 corrects the caveat (`diagnostics()`-tested at
  `vagent_checker_test.cpp:132,2121–2230`; only compile/exec unexercised) and §8 P0 fires
  member defs via `agent { on Ev { … } }` `TEST()`s.
- R1.m8 (deprecated `on Event [guard]` brackets): **RESOLVED** — §2 lines 104–105 and §7
  lines 354–356 name both live files with line cites; P-R7 owns the migration.
- R1.m9 (`#` is not a VAgent comment): **RESOLVED** — §3 lines 139–140, §3.4 lines 171–172,
  and §7 line 366 record `//`/`/* */` as the comment forms and `#` as target-language-only.
- R1.m10 (`not`/`bool_not`/`!`/`?` sigil cluster missing from §2): **RESOLVED** — §2 lines
  55–57 states goal-negation `not`→`Unit`, `bool_not`, prefix `!` generation, postfix `!`
  hard unwrap, postfix `?` soft unwrap, `??`, `?.`; §3.4 carries the sigil cluster.
- R1.m11 (`is_keyword` count): **RESOLVED** — "~30" (§3:159) and "30" (§5:264); verified 30
  `==`-disjuncts at `lexer.vagent:53–63`.
- R1.m12 (§6b goal-form layer precision): **RESOLVED** — §6b lines 321–325 now reads
  "`predicate` decls + `believe`/`revise`/`forget` *actions* + `on ±fact` *handlers* +
  `holds believes` goal *clauses*", matching the prescribed wording; all eight named
  `mind.vagent` defs verified present (`mind.vagent:201–289`).

## BLOCKING

None.

## MAJOR

### 1. (§5 `match` table, line 263) "add real `decl.module`/`decl.import`" directs invented tags the canonical vocabulary does not contain

**Problem:** The `classify_statement_kind`/`classify_decl_kind` row's fix text reads:
`_ => "…unknown"`; fix `"decl.method"`→`decl.fn`, **add real `decl.module`/`decl.import`**.
Neither `decl.module` nor `decl.import` exists anywhere in the landed vocabulary:

- `kR1AstKinds` (`r1_ast.hpp:13–115`) has 19 `decl.*` kinds — `decl.agent`…`decl.lifecycle`
  — and **no** `decl.module`, `decl.import`, `decl.method`, `decl.param`, or
  `decl.behavior_use`. `"import"` appears only as a bare *structural* kind
  (`r1_ast.hpp:110`, alongside `"program"`); there is no `"module"` kind at all.
- `DeclKind` (`ast.hpp:210–231`) has no `Module`/`Import` enumerators; `module` is the
  program header field (`parser.cpp:330`, `program.module = modulePath()`) and `import`
  populates `program.imports` (`parser.cpp:333–345`) — neither is a decl.
- The plan's own §7 (lines 347–348) lists `decl.module`/`decl.import` among the *stale*
  tags to fix — §5 and §7 contradict each other, and §5's instruction is the wrong one.

An implementer executing P2 mechanically from the §5 table would emit `decl.module`/
`decl.import` arms — re-injecting invented tags, the exact defect WS3 exists to remove.

**Evidence:** Plan line 263 vs. plan lines 344–348; `r1_ast.hpp:89–115` (decl kinds +
`"import"` structural kind); `ast.hpp:210–231`; `parser.cpp:330,333–345`; current wrong
arms at `parser.vagent:144–147` (`decl.method`, `decl.module`, `decl.import`).

**Fix:** Replace the cell text with: "`_ => "…unknown"`; fix `"decl.method"`→`decl.fn`;
**drop** the invented `"decl.module"`/`"decl.import"` arms — `module` is the program
header and `import` the bare structural kind `"import"`, not `decl.*` kinds (see §7)."

## MINOR

### 1. (§4 Track B contingent sketch, line 225) `?code` arm binds the whole `Opt<Int>`, not the payload

**Problem:** The contingent form reads `match byte_at(c,0) with { none => false, ?code =>
… }`. A `?var`/`LogicVariable` pattern copies the *entire subject cell* into the variable
(`compiler.cpp:2754–2756`), so `code : Opt<Int>` — not the `Int` payload. The obvious
reading ("`code` is the byte") is a type error; only inside a `Some(…)` ctor pattern does
the sub-pattern see the payload cell (`compiler.cpp:2763–2775`, erased-Opt encoding).

**Fix:** Write `Some(?code) => …` (exhaustive with `none`), or keep the primary
recommendation — the `fragment.vagent:64–80` `!= none` + `!` idiom, which is already
correct as stated.

### 2. (§5 `Map` table, line 275) `operator_precedence` wildcard semantics unspecified — `_ => fail` would change `is_binary_operator`

**Problem:** Every other `match` row states its wildcard semantics, and §5's own caveat
(line 293) requires it, but `operator_precedence`'s row gives none. The current `else 0`
(parser.vagent:106) is load-bearing: `is_binary_operator` is
`operator_precedence(op) > 0` (parser.vagent:109–111), so `_ => fail` converts "unknown
op → `0` → `false`" into goal-failure propagating through the caller's `let`-init — a
semantic change, not a mechanical one.

**Fix:** State the arm explicitly: `_ => 0` (preserves behavior) or `_ => fail` (if
failure-propagation is the intended fix — then audit `is_binary_operator` callers).

### 3. (§7 line 349 vs §5 line 262) `is_meta_reserved` count phrasing inconsistent — 15 entries total, 13 real + 2 extras

**Problem:** §7 says "`is_meta_reserved` has 15 of 24 real names (+2 extras)", implying 15
real names present. The def has **15 entries total**: 13 of the 24 oracle names plus the
2 extras `reify`/`validate`, i.e. 11 missing (`checker.vagent:21–38`). §5's own parenthetical
"(24 real, missing 11+2 extras)" is correct — align §7 to it.

**Fix:** "`is_meta_reserved` has 15 entries — 13 of 24 real names, missing 11, +2
extras (`reify`, `validate`)".

### 4. (§3 line 134) "Seven copies of the scanner shape" enumerates only six defs

**Problem:** The sentence names six defs — `scan_ident`/`scan_digits`/`scan_hex_digits`
(lexer.vagent:41–51) and `scan_whitespace`/`scan_identifier`/`scan_digits`
(parser.vagent:33–43). The seventh occurrence of `src ? (tab(many(SET)) | "")` is the
*inline* use inside `parser.skip_whitespace` (`rest ? (tab(many(" \t\n\u{0d}")) | "")`,
parser.vagent:48) — which §3 itself treats separately as one of the "two divergent
whitespace-skip algorithms".

**Fix:** Either say "six `scan_*` defs plus one inline use in `skip_whitespace`", or drop
the count to "six defs / seven sites".

### 5. Formatting defects (same class the disposition claimed fixed)

- §5 line 258: the `emit_binary_opcode` cell ends `remove dead `"&&"`/\`"` — the
  `"||"` arm mention is garbled (unescaped pipes in a table cell); the intended
  `"&&"`/`"||"` dead-arm note (verified real at `emitter.vagent:154–155`) is illegible.
- §5 line 264: `**30** \` | \`-disjuncts` places a bare `|` inside the intended
  `` `|`-disjuncts `` code span, splitting it across two cells — the row renders with
  nonsense in the `branches`/`dispatches on` columns. Correct GFM: `` `\|` `` inside the
  span, i.e. `` **30** `\|`-disjuncts ``.
- §8 lines 386–389: broken bullet — "it is `.vagent`-source\n\n- test additions only"
  should read "`.vagent`-source **+** test additions only".
- Header line 5: "revised post Round-1 **vortex** critique" undersells — the revision
  followed the full seven-critic `r1-disposition.md`.

VERDICT: NOT CONVERGED
