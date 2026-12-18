# Round 3 critique: Technical Writer (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root. Tally: 0 BLOCKING, 0 MAJOR, 9 MINOR.

## Status of previous BLOCKING/MAJOR findings (Rounds 3+ only)

- R2-MAJOR-1 (§5 `classify_decl_kind`/`classify_statement_kind` row called invented
  `decl.module`/`decl.import` tags "real" and contradicted §7): **RESOLVED** — the row
  (line 281) now reads `keyword → invented "stmt.*"/"decl.*"` with wildcard cell
  "**redesign, don't convert** — these tags don't exist in `kR1AstKinds`; re-derive against
  the real structural tags or mark `// reserved` (module/import are program-level,
  marshalled as bare `"import"` cells, `parser.cpp:330–333`)". This matches §7
  (lines 425–427, which now correctly lists `decl.module`/`decl.import`/`stmt.*`/
  `decl.unknown` as invented), P-R2 ("redesigned against real `kR1AstKinds` (not
  converted)", line 509), and Appendix A (line 532). No remaining contradiction.

## BLOCKING

(none)

## MAJOR

(none)

## MINOR

### 1. (§5 line 276) `emit_binary_opcode` cell still truncated — verbatim carry-over from R2

**Problem:** The disposition recorded "malformed GFM cells (line 258 truncated `"&&"`)" as
ACCEPTED and fixed; the `is_keyword` cell was fixed but this one was not. Byte-level
verification (`od -c`) shows the wildcard-semantics cell still ends
`` `_ => fail`; drop arms for non-existent `"&&"`/\`" `` — an escaped backtick followed by a
bare `"`, with the `"||"` half of the instruction missing entirely and the `&`/`|` arm fate
(§2 Tier-3 goal ops) still unstated. An implementer cannot tell from this row whether `"||"`
is also dropped or what happens to `&`/`|`.

**Evidence:** `sed -n '276p' … | od -c` — cell terminates `` …` / \ ` " <spaces> | ``;
`emitter.vagent:152–155` has `"&"→"#AND"`, `"|"→"#OR"`, `"&&"→"#AND"`, `"||"→"#OR"`,
`else "#ADD"`.

**Fix:** Complete the cell, e.g. `` `_ => fail`; drop dead `"&&"`/`"||"` arms; `&`/`|` are
Tier-3 goal ops per §2 — keep or drop per their real lowering `` (state which).

### 2. (§5 line 277 + §7 lines 445–446) `is_*_opcode` int-mapping still outside consolidation scope; row misnames the defs

**Problem:** Carried from R2 MINOR-1(c), only half-fixed. §7 still says only "`emit_*` defs
hardcode opcode ints" — but `emit_binary_opcode`/`emit_unary_opcode` return `"#NAME"`
strings, not ints; the int-hardcoding `emit_*` defs are `emit_resolve_param` (29),
`emit_scan_success_cut` (50), `emit_epilogue_and_return` (19/25), `emit_branch` (23),
`emit_jump` (22), `emit_member_find` (53), `emit_member_set` (54) (`emitter.vagent:224–258`)
— **plus** `is_jump_opcode` (`kind == 22`/`23`, `:164–168`) and `is_terminal_opcode`
(`kind == 25`/`26`, `:170–174`), which are `is_*` defs and remain outside the stated
consolidation. The §5 row also calls them `is_jump`/`is_terminal` (actual names carry the
`_opcode` suffix) and still defers wildcard semantics to "`_ =>` per site" though both defs
already end `else false`.

**Evidence:** `emitter.vagent:164–174` vs plan lines 277, 445–446.

**Fix:** Extend §7's bullet to "`emit_*`/`is_*_opcode` defs hardcode opcode ints"; correct
the row's def names; state `_ => false` (current behaviour) explicitly.

### 3. (§5 line 284) `parser:57–118` citation still spans `operator_precedence` and truncates `is_unary_operator`

**Problem:** Carried verbatim from R2 MINOR-5(b). The row covers
`is_decl_keyword`/`is_stmt_keyword`/`is_unary_operator`/`is_binary_operator` but cites
`parser:57–118`, which still (a) spans `operator_precedence` (`parser.vagent:90–107`) —
listed separately in the `Map` table at line 293 — and (b) truncates `is_unary_operator`
(`:113–~122`; `classify_statement_kind` starts at `:124`). The suggested `57–87,109–122`
split was not applied.

**Evidence:** `grep -n 'def ' parser.vagent` def map; plan line 284.

**Fix:** Cite `parser:57–87,109–122` (or per-def ranges).

### 4. (§8 lines 469–472 vs §10 line 515) "new C++ test files" still contradicts P-R8's existing-file target

**Problem:** The broken §8 sentence was repaired into one paragraph and the header now says
`P-R1`…`P-R8`, but the closing still claims "the P0 `TEST()`s are new C++ test files" while
P-R8 names `tests/xuzz/vagent_executor_test.cpp` (new TESTs) — and that file **exists**
(`ls tests/xuzz/` confirms). Either the probes are new files (then P-R8's file column is
wrong) or they are `TEST()`s added to the existing file (then §8's wording is wrong).
§10's preamble scope note ("only `.vagent` sources and new `TEST()` probes") is the
disposition-sanctioned fix and is acceptable, but this files-vs-TESTs mismatch survives.

**Evidence:** Plan lines 470–472, 515; `tests/xuzz/vagent_executor_test.cpp` present.

**Fix:** Pick one: "new `TEST()`s in `vagent_executor_test.cpp`" (matching P-R8) or name the
new probe files in P-R8.

### 5. (§5 lines 280, 285, 287) Citation ranges still miss named dispatches; fragment row still names no real dispatch

**Problem:** Carried from R2 MINOR-5(f), partially improved:
(a) `checker:12–101` still doesn't cover `infer_binary_type`/`infer_unary_type`
(`checker.vagent:103–~140`) even though the row now explicitly names "`infer_*` semantic
divergence" — the range should be ~`12–140`;
(b) `decls:21–96` now correctly covers `decl_disposition` + the five `is_*_decl` classifiers
(`is_state_decl` ends exactly at `:96`), but `record_lowered_decl`'s nested kind→counter
dispatch (`decls.vagent:102–114`, `kind == "decl.agent"` etc.) remains outside the range and
unnamed — covered only by P-R6's generic wording;
(c) resolve.vagent's kind-checks (`is_local_variable`/`is_agent_field`/`resolve_ident`,
`k == "local"`/`"param"`/`"field"`/`"unresolved"`, `:132–152`) still have no §5 row and are
not stated to fall under the generic rows;
(d) the fragment row (line 287) is unchanged: "fragment/emit dispatch … `match` per site"
names no concrete def, and `fragment.vagent` verifiably contains **no** literal→literal
dispatch (`build_and_register`:64–81 calls `build_fragment`/`validate`/`register`;
`status_of`:83–85 is a passthrough; `is_*_descriptor` are flag tests).

**Evidence:** `checker.vagent:103,123`; `decls.vagent:102–114`; `resolve.vagent:132–152`;
`fragment.vagent:64–85`; plan lines 280, 285, 287.

**Fix:** Widen `checker` range to include `infer_*`; extend the decls row or add a note that
`record_lowered_decl` + resolve's kind-checks fall under P-R6's generic dispatch→`match`;
replace the fragment row with "no literal dispatch — verify" or the actual sites (e.g.
emitter's `build_spec` passthrough, `emitter.vagent:260–262`).

### 6. (§2 line 73) `match` sketch still shows comma separation; no separator note anywhere

**Problem:** Carried from R2 MINOR-5(d). The syntax sketch still reads
`` `match expr with { pat [where g] => body, … }` `` although `separators()` accepts only
`Newline|Semicolon` (`parser.cpp:208–209`); `grep` finds no "separator"/`Newline`/`Semicolon`
note anywhere in the document. The disposition listed this as fixed.

**Fix:** Write the sketch with `;`/newline separators or add "(arms separated by `;` or
newline)".

### 7. (§6b lines 393–395) NEW: broken sentence in the §7.2-fork decision rule

**Problem:** The decision rule's closing clause is mangled across a paragraph break:
"…reserve the clause bank for write/mutate (`believe`/`revise`/`forget`) once 5.2" [blank
line] "- agent-cell binding land." — the intended "once 5.2 dispatch + agent-cell binding
land." lost "dispatch +" (or equivalent) and acquired a stray `- `. Same defect class as the
§8 sentence that *was* repaired this round; the needed content survives at lines 403–404
("sequenced after 5.2 dispatch + agent-cell binding") so it is recoverable.

**Evidence:** `sed -n '393,395p'` raw bytes; plan lines 389–404.

**Fix:** Join into one sentence: "…once 5.2 dispatch + agent-cell binding land."

### 8. (Appendix A line 539) NEW: `precedence` row truncated mid-cell

**Problem:** The new Appendix A table's precedence row ends
`` 13 levels; `?` scan at level 2 (below \` | `` — cut mid-phrase (almost certainly
"(below `|`)", the `|` needing `\|` escaping). Introduced by the Appendix-A rewrite; the
precedence facts themselves are stated correctly elsewhere (§2 lines 92–93, §4 line 252).

**Fix:** Complete the cell with the escaped pipe, e.g. `` `?` scan at level 2 (below `\|`) ``.

### 9. (Appendix A lines 543–546) NEW: disposition-accepted `in_class`/`scan_class` semantic caveats absent

**Problem:** The r2-disposition's MINOR group records as ACCEPTED "Semantic caveats recorded
in Appendix A": the `in_class` pure-goal `c ? any(set) & true | false` alternative, the
`&pos`=1 precondition, the linear `Str`-charset cost, and the `scan_class` `| ""`
total-vs-failing variant. Appendix A's caveats paragraph covers `find`/`upto`, `byte_at`/`U-1`,
`pos` dead code, and the `operator_precedence` sentinel — but none of the four
`in_class`/`scan_class` caveats appear anywhere in the document (`grep` for `&pos`, `any(set)
&`, `linear`, `""` variant: no hits). §3 prescribes both helpers (lines 162–171) without these
constraints, so an implementer could pick the wrong `scan_class` variant or miss the
precondition.

**Fix:** Add the four caveats to Appendix A's semantic-caveats paragraph (or §3 plan item 1).

## Notes on verified-resolved R2 MINORs (no action needed)

- `is_meta_reserved` now "13 of 24 real names (+2 extras `reify`/`validate`)" (§7:428) and
  "24 real, missing 11+2 extras" (§5:280) — accurate.
- `pos`/`subject`/`scan` correctly stated as real `std:goal` exports (§2:97–98, §7:439,
  Appendix A:535); `bal`/`tab_end` phantom status consistent in §2:96 and Appendix A:535.
- §3.4 fully eliminated: Appendix A exists (line 524); all five former reference sites now
  say "Appendix A" (lines 39, 178, 282, 464, 489); `grep '3\.4'` returns nothing.
- `OpcodeKind` = 68 with correct 57+11 breakdown (§7:442–444, P-R5:512, Appendix A:533).
- `evaluate_precondition` now "identity function with zero callers — mark `// reserved`"
  (lines 408–409); independently verified zero call sites (`arbitration.vagent:81` only).
- `== false` trap + producer-side audit + "total Bool" contract: §6a:342–349 and P3 gate:463.
- §6b rewrite covers the disposition's M-E checklist: per-def fate table (363–368), phantom
  names (375–376), placement matrix (§2:102–121 + 380–381), doc-vs-landed divergences
  (383–387), §7.2 fork + decision rule (389–395, modulo MINOR-7), member-def host-verb
  residual (397–401, 493–497).
- §3 caller column verified against sources: `is_newline`/`is_ident_part`/`is_hex_digit`/
  `is_space`/`is_alpha` genuinely uncalled; `is_ident_start`/`is_digit`/`is_whitespace` caller
  attributions accurate; inline `?`-scan at `parser.vagent:48` confirmed.
- Map-agent-`var` probe: deferred per disposition (P0 extension, deferred with reason) —
  acceptably deferred.
- `match`/`Map`/`in_class` probes, `byte_at` probe dropped, P0–P4 gates, P-R1…P-R8 register:
  internally consistent.

VERDICT: CONVERGED
