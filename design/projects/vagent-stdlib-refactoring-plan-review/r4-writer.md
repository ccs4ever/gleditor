# Round 4 critique: Technical Writer (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root. Tally: 0 BLOCKING, 0 MAJOR, 2 MINOR.

## Status of previous BLOCKING/MAJOR findings

None — I converged in R3 with 9 MINOR. All nine were dispositioned ACCEPTED in `r3-disposition.md`
and verified fixed in commit `29ee0672`:

- MINOR-1 (`emit_binary_opcode` mangled cell): **RESOLVED** — line 282 now reads
  `` `_ => fail`; drop arms for non-existent `"&&"`/`"\|\|"` ``. Byte-level check (`od -c`) confirms
  `\|` `\|` inside the code span — correct GFM table escaping (the table parser resolves `\|` before
  inline parsing, so it works inside backticks); the cell terminates at a bare `|` with no stray
  escape, and the row has the correct 5 cells for the §5 match table.
- MINOR-2/3/5 (`is_*_opcode` naming + §7 bullet, `parser:57–118` range, misc. citation/dispatch
  gaps): partially resolved — `checker:12–101`→`checker:12–131`, `decls:21–96`→`decls:21–114`
  (+`record_lowered_decl`), `is_unary_operator` wording corrected, fragment row honestly rewritten
  as "no convertible dispatch", and the new post-table paragraph (lines 295–298) gives the P2
  catch-all rule that covers resolve.vagent's kind-checks. Two citation/name nits survive — see
  MINOR-1/MINOR-2 below.
- MINOR-4 (§8 "new C++ test files" vs P-R8): **RESOLVED** — §8 closing (lines 494–497) now says "new
  `TEST()`s added to the existing `tests/xuzz/vagent_executor_test.cpp`"; consistent with P-R8's
  file column and §10's preamble. File exists.
- MINOR-6 (`match` sketch comma separators): **RESOLVED** — Track-B sketch now uses `;` and notes
  "arms separate on `;`/newline, not `,` — `parser.cpp:208–210,1502–1503`" (lines 247–249).
- MINOR-7 (§7.2-fork broken sentence): **RESOLVED** — lines 412–417 are one clean paragraph ending
  "…once 5.2 dispatch and agent-cell binding land."; the orphan `- agent-cell binding land.` bullet
  and its blank line are gone (verified in the diff and raw bytes).
- MINOR-8 (Appendix A `precedence` truncation): **RESOLVED** — line 567 now reads "13 levels; `?`
  scan at level 2 — above assignment (`:=`/`<-`), below choice (`\|`) and every other binary op";
  well-formed, 3 cells, consistent with §2's "above the assignment-level ops (`:=`/`<-`, level 1),
  below every other binary op".
- MINOR-9 (Appendix A `in_class`/`scan_class` caveats): **RESOLVED** — the semantic-caveats
  paragraph (lines 571–579) now carries all four: `&pos = 1` single-char step, O(len(set)) cost as
  Track-C motivation, the pure-goal `c ? any(set) & true | false` alternative, and `scan_class`'s
  `| ""` total-vs- failing variant.

## BLOCKING

(none)

## MAJOR

(none)

## MINOR

### 1. (§5:283, §7:470) `is_jump`/`is_terminal` misnomers + `is_*_opcode` outside §7 scope

Carry-over from R3 MINOR-2.

**Problem:** The §5 row still reads `` `emit_unary_opcode`/`is_jump`/`is_terminal` `` but the real
def names carry the `_opcode` suffix — `is_jump_opcode`/`is_terminal_opcode`
(`emitter.vagent:164,170`; `grep -n 'def '` confirms no bare `is_jump`/`is_terminal` exist). §7's
bullet still scopes int-hardcoding to "`emit_*` defs" only, omitting the `is_*_opcode` defs which
hardcode `kind == 22`/`23` and `kind == 25`/`26`. The row's wildcard cell still defers to "`_ =>`
per site" though both defs end `else false`. Unchanged by `29ee0672`; the disposition's citation
group did not cover it.

**Fix:** Rename to `is_jump_opcode`/`is_terminal_opcode`, state `_ => false`, and extend §7's bullet
to "`emit_*`/`is_*_opcode` defs hardcode opcode ints".

### 2. (§5:290) `parser:57–118` citation still spans `operator_precedence`

Carry-over from R3 MINOR-3.

**Problem:** The row covers `is_decl_keyword`/`is_stmt_keyword`/`is_unary_operator`/
`is_binary_operator` but cites `parser:57–118`, which includes `operator_precedence`
(`parser.vagent:90–107`) — a def listed separately in the `Map` table at line 304 (`parser:90–107`).
The end bound is now correct (`is_unary_operator` really does end ~`:118`; `classify_statement_kind`
starts `:124`), so only the overlap remains. Suggested split from R3 (`57–87,109–118`) still
unapplied.

**Fix:** Cite `parser:57–88,109–118` (or per-def ranges) so the two dispatch sites don't share a
cited span.

## Verification log (all requested checks)

- `mdformat --check design/vagent-stdlib-refactoring-plan.md` → exit 0 (clean).
- `mdl -i design/vagent-stdlib-refactoring-plan.md` → exit 0 (clean).
- Programmatic table audit: all 8 tables have uniform cell counts per table (header 2, §3 dup 4, §5
  match 5, §5 Map 5, §6b fate 3, §8 phasing 3, §10 register 6, Appendix A 3). The §6b fate table has
  **5 data rows** (the instruction's "6" was a miscount): `can_trigger_plan`,
  `match_belief`/`match_pattern_triple`, `evaluate_maintain_condition`/`should_trigger_restoration`,
  the new `assert_fact`/`retract_fact` (line 381), `holds_fact`/`query_pattern`/
  `query_belief_object` — all render with consistent 3 columns.
- Cross-references: header cites `…-review/r3-disposition.md` (exists);
  §2/§4/§5/§6a/§6b/§7/§8/§9/§10/Appendix A all resolve to real headings; §3.4 fully absent
  (`grep '3\.4'` → nothing); §5.2/§7.2/§8.4/§4.3 occurrences are all qualified external-doc refs
  (metacircular plan, harmonization, spec), not internal links.
- Proposal Register: P-R1…P-R8 all present (lines 536–543); §10 intro's namespace note ("continues
  the register after the companion plans' P26–P39, and numbering may extend past P-R8") is coherent
  and consistent with the register contents.
- Consistency sweep: `()` (Unit) stub wording uniform at §2:120, §6b:420, §9.7:520 (no `()`/`true`
  remnants); "nine names" (§2:98) ≡ "**9**" + identical name list (Appendix A:563); `?` precedence
  wording consistent §2 vs Appendix A; §8's `!= false` audit addition matches §6a's producer-side
  list and P3's gate cell.
- New-defect hunt: no prose lines >100 chars outside tables; no unbalanced emphasis (odd `**` counts
  are cross-line bold spans within paragraphs — valid); no trailing whitespace; no stray artifacts.

VERDICT: CONVERGED
