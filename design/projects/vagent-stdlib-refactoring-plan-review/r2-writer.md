# Round 2 critique: Technical Writer (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root. Tally: 0 BLOCKING, 1 MAJOR, 5 MINOR.

## Status of previous BLOCKING/MAJOR findings (Rounds 2+ only)

- R1.1 (WS1.3 "delete every def in parser.vagent" contradicts WS3/§7/P2–P4): **RESOLVED** — §3
  item 3 reframes dead code as transitive classification marked `// reserved — awaiting 5.2
  dispatch`, keeps defs identical to C++ counterparts, and explicitly forbids deleting the
  `next_token_*`/`skip_*` roots and "every def in parser.vagent" (`is_binary_operator`→
  `operator_precedence` at `parser.vagent:110` is now cited as the counterexample).
- R1.2 (`byte_at` Track-B sketch could not compile): **RESOLVED** — Track B is removed from
  committed scope (§4 "REMOVED (was unviable)"), §2 records the checker `Opt<Int>` vs emitter
  `Int` split (`checker.cpp:1082–1083` vs `compiler.cpp:1490–1498`), the `?`-unwrap/`== none`
  refusals, OOB backtracking, and gates any revival on `U-1`; the P0 `byte_at` probe is dropped.
- R1.3 (Track A "failure propagates as goal-failure" contradicted the idiom): **RESOLVED** — §4
  now states correctly that `if <scan> then true else false` routes scan-failure through the
  `if`→`Choice` else arm to `false` (`compiler.cpp:3258–3266`), isolates the defect to the
  `let`-init wrapper, and requires auditing callers that relied on goal-failure (`== true`
  guards) as a recorded semantic change.
- R1.4 (WS3 dispatch inventory incomplete; `emit_*` magic ints; wrong `&`/`|`/`&&`/`||` rows):
  **RESOLVED** — §5 now lists `emit_unary_opcode`/`is_jump`/`is_terminal`, the five
  `is_*_decl` classifiers + `decl_disposition`, `parse_path_head` + expand path/kind dispatch,
  and a fragment/emit row; §7 adds the `emit_*` hardcoded-int "third opcode mapping" and the
  57-vs-67 `OpcodeKind` staleness with the `Scan*` gap; `&&`/`||` dead arms are marked for
  removal (the cell itself is truncated — see MINOR-1).
- R1.5 (`in_class` sketch contradicted Track B; composition unspecified): **RESOLVED** — with
  Track B gone, §3 item 1 specifies the single mechanism (`in_class(c, set)` on `?`-scan,
  `if c ? any(set) then true else false`), consistent with §4 Track A, §4 Track C, and §9.2.

## BLOCKING

(none)

## MAJOR

### 1. (§5 `match` table, line 263) `classify_decl_kind` fix calls invented tags "real" and contradicts §7

**Problem:** The wildcard-semantics cell instructs: `fix "decl.method"→`decl.fn`, add real
`decl.module`/`decl.import``. Both halves are wrong. `decl.module` and `decl.import` are **not**
real `kR1AstKinds` tags — the canonical 91-tag list (`r1_ast.hpp:89–111`) has no `decl.module`,
no `decl.import`, no `decl.method`, and no `decl.behavior_use`; the real decl tags end at
`decl.lifecycle` with `decl.fn`/`decl.behavioruse` among them, and the only import-related tag is
the *top-level* `"import"` (`r1_ast.hpp:110`) — there is no `module` tag at all. "Add" is also
wrong on its face: `classify_decl_kind` already emits `"decl.module"`/`"decl.import"` for the
`module`/`import` keywords (`parser.vagent:143–144`). The cell directly contradicts §7
(lines 347–348), which correctly lists `decl.method`/`decl.behavior_use`/`decl.module`/
`decl.import` among the *wrong* tags. An implementer following the §5 row — the operative
conversion spec — would either keep invented tags believing them canonical or stall adjudicating
two sections that disagree; the error would also propagate into the §3.4 oracle-generated
appendix, which cannot contain these tags.

**Evidence:** Plan line 263 vs `apps/common/xanadu/vagent/r1_ast.hpp:89–111` (full decl-tag
roster) and `apps/common/xanadu/vagent/stdlib/parser.vagent:138–151` (`classify_decl_kind` arms
emitting `"decl.method"`/`"decl.module"`/`"decl.import"`/`"decl.unknown"` — `"decl.unknown"` is
likewise not a canonical tag). §7 (plan lines 347–348) states the correct characterization.

**Fix:** Rewrite the cell to match §7, e.g.: `` `_ => "decl.unknown"` pending oracle mapping;
fix `"decl.method"`→`decl.fn`; remap `module`/`import` arms off invented `decl.module`/
`decl.import` to real tags (`import` exists top-level; `module` has no `kR1AstKinds` tag —
decide drop-or-remap against the oracle) ``. State the wildcard's real-tag target explicitly,
since `_ => "…unknown"` currently emits an invented tag too.

## MINOR

### 1. (§5 lines 258, 264) Two malformed table cells; `&`/`|` rows and `is_*_opcode` ints left unspecified

**Problem:** Line 258's wildcard cell is truncated mid-token — `` `_ => fail`; remove dead
`"&&"`/`" `` ends in a stray escaped-backtick + quote; the `"||"` half of the instruction is
missing entirely (the bare `|`s of `"||"` would have split the cell, so the text was likely cut
rather than escaped). Line 264 reproduces the R1 `is_keyword` cell-split bug the disposition
recorded as fixed: `**30** \` | \`-disjuncts` puts "word → Bool" under *wildcard semantics* and
leaves *dispatches on* showing `` `-disjuncts ``; no wildcard arm (`_ => false`) is stated. The
same row's scope note also never says what happens to `emit_binary_opcode`'s `&`/`|` rows
(`emitter.vagent:152–153`) — Tier-3 goal ops per §2 — only `&&`/`||` are marked dead. And the
`emit_unary_opcode`/`is_jump`/`is_terminal` row defers wildcard semantics to "`_ =>` per site"
while `is_jump_opcode`/`is_terminal_opcode` (`emitter.vagent:164–177`) hardcode ints 22/23/25/26 —
the same "third opcode mapping" §7 orders consolidated, but §7 names only `emit_*` defs.

**Evidence:** Raw line 258 ends `` …remove dead `"&&"`/\`" `` (verified byte-level); line 264
contains the literal `` \` | \` `` sequence; `emitter.vagent:152–155` (`"&"→"#AND"`, `"|"→"#OR"`,
`"&&"→"#AND"`, `"||"→"#OR"`, `else "#ADD"`); `emitter.vagent:164–177`.

**Fix:** Complete line 258's cell (`` remove dead `"&&"`/`"||"` arms; decide `&`/`|` per §2
Tier-3 status ``); write line 264's branches cell as `` `|` `` escaped (`**30** `\|`-disjuncts`)
and add `_ => false` to wildcard semantics; extend §7's opcode-int consolidation to
`is_jump_opcode`/`is_terminal_opcode`.

### 2. (§7 lines 349, 357–359) Two factual slips in the cross-cutting corrections

**Problem:** (a) "`is_meta_reserved` has 15 of 24 real names (+2 extras)" miscounts: the def has
15 entries total = **13 of the 24** real reserved names + 2 extras (`reify`/`validate`), missing
11 — §5's own "missing 11+2 extras" is the accurate phrasing. (b) "unused names (`move`/`match`/
`pos` are used-but-not-exports; several imports unused)" gets both halves wrong for `pos`: `pos`
**is** a real `std:goal` export (`vortex_stdlib.cpp:5687`, alongside `scan`/`subject` at
:5633/:5660 — exactly as §2 states), while `move`/`match` are compiler builtins, not module
exports, and are *unused* in both `lexer.vagent` and `parser.vagent` (only `tab`/`many`/`any`/
`upto` are actually called; `pos` appears only as a parameter name in `parser.vagent:45`).

**Evidence:** `checker.vagent:21–38` (15 entries) vs `checker.cpp:147–157` (`isStdMetaReservedName`,
24 names — overlap is exactly 13); `vortex_stdlib.cpp:5633–5687`; grep of stdlib sources shows no
`move(`/`match(`/`upto(` calls in lexer/parser.

**Fix:** "has 13 of 24 real names (+2 extras, missing 11)"; reword the import note to "several
imported names are never referenced (`move`/`match`/`upto` unused; `pos` shadowed by a parameter);
`move`/`match` are compiler builtins behind the capability gate, `pos` is a real export" — or
simply "trim to referenced symbols" and drop the parenthetical.

### 3. (§3.4 — lines 39, 161, 170, 380, 405) Phantom section reference

**Problem:** "§3.4" is cited five times — including as P4's deliverable ("canonical vocabulary
appendix (§3.4) generated from C++ oracles") and in §9.5 — but no §3.4 exists: §3 contains only
the unnumbered `### The duplication (evidence)` and `### Plan` subsections, and no other `§x.y`
numbering scheme appears in the document. The appendix's *content* is fully specified in §3 plan
item 4, so nothing is unbuildable, but the artifact's home and format are undefined — new section
in this doc, appendix file, or generated artifact?

**Evidence:** `grep -n '3\.4'` hits only the five reference sites; `grep -n '^#'` shows no `3.4`
heading (headings at lines 116, 142 are unnumbered).

**Fix:** Either add an explicit `### 3.4 Canonical vocabulary appendix` section (or rename the
references to "§3 plan item 4" / "the canonical vocabulary appendix"), and state where the
generated table lives.

### 4. (§10 header line 11; §10 preamble line 412; §8 lines 385–389) Proposal Register count/scope drift and a broken closing sentence

**Problem:** The header table advertises "Proposal Register (`P-R1`…`P-R7`)" but §10 contains
**P-R8** (`tests/xuzz/vagent_executor_test.cpp` probes). The §10 preamble scopes the register to
"every change to existing `.vagent` files" yet P-R8 touches a `.cpp` test file. §8's closing
paragraph is broken across a paragraph break and a bullet — "it is `.vagent`-source" dangles, then
"- test additions only (the P0 `TEST()`s are new C++ test files…)" — and "new C++ test files"
conflicts with P-R8's target, the *existing* `vagent_executor_test.cpp`.

**Evidence:** Plan lines 11, 385–389, 412–413, 424.

**Fix:** Header → `P-R1`…`P-R8`; preamble → "every change to existing code"; repair §8's last
paragraph into one sentence ("`.vagent`-source + test additions only") and say "new `TEST()`s in
`vagent_executor_test.cpp`" (or new test files, matching whichever P0 actually does).

### 5. (residual carried-over nits) Citation ranges, zero-caller wording, and probe/spec gaps from R1 MINORs

**Problem:** Several R1 MINOR items survive verbatim in the revision: (a) §5's decls row cites
`decls:21–51`, which covers `decl_disposition`/`should_*` but **not** the five `is_*_decl`
classifiers the row is named for — they live at `decls.vagent:60–96`; (b) §5's parser row still
cites `parser:57–118`, spanning `operator_precedence` (`:90–107`, listed separately in the Map
table) and truncating `is_unary_operator` (`:113–122`); (c) §6 still says "delete it, call the
condition directly" for `evaluate_precondition`, which has **zero callers**
(`arbitration.vagent:81–83`, grep-verified) — there is no call site to redirect; (d) §2's match
sketch still shows `{ pat [where g] => body, … }` comma separation though `separators()` accepts
only `Newline|Semicolon` (`parser.cpp:208–209`); (e) the Map-via-agent-`var` hoist sanctioned
twice (§5 lines 250, 275) has no P0 probe — P0 covers `match`, `Map` mutation in a member def, and
`in_class`, but not `Map` literal in agent-`var` init; (f) `is_subtype`/`validate_param_name`/
`infer_*` in checker.vagent are unnamed as rows (the `12–101` range happens to cover them and the
note names `infer_*`), `record_lowered_decl`'s nested kind→counter dispatch
(`decls.vagent:103–111`) and resolve.vagent's `is_local_variable`/`is_agent_field`/`lookup_kind`
dispatches are covered only by P-R6's generic wording, and the fragment/emit row ("spec → cell/op")
names no concrete def — `fragment.vagent` contains no literal→literal dispatch at all.

**Evidence:** `decls.vagent:21–58` vs `:60–96`; `parser.vagent:57–122` def map; `arbitration.vagent:81–83`
+ repo-wide grep (def only, no callers); `parser.cpp:208–209`; §8 P0 row vs §5 hoist note.

**Fix:** Correct the two line ranges (`decls:21–41,60–96`; `parser:57–87,109–122`); reword
`evaluate_precondition` to "delete it (zero callers)"; write the match sketch with `;`/newline
separators; add a `Map`-in-agent-`var`-init probe or drop the hoist sanction; name
`is_subtype`/`record_lowered_decl`/resolve's kind-checks in §5 or state they fall under the
generic rows; replace the fragment row with the actual dispatch sites or mark it "no dispatch —
verify".

VERDICT: NOT CONVERGED
