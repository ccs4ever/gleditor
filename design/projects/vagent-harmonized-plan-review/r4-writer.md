# Round 4 critique: Technical Writer (`writer`)

**Target**: `design/vagent-harmonization-and-missing-features-implementation-plan.md`
(1118 lines post-format; governs proposals P26–P38)

**Paths**: repo-root-relative to `/data/git/gleditor-restore/.worktrees/metacircular-compiler`.
All line cites are against the current 1118-line text.

**Review-snapshot note (important for the parent)**: the target changed twice during this
review. (1) At ~20:55 it grew 1094 → 1123 lines (+20 in Track 1C item 5, +8 in Track 3D
item 3, +1 in Track 4A item 4, in-place edits incl. the mermaid `P30low` label and the §8
register rows). (2) I then ran `mdformat --extensions gfm --extensions dollarmath
--extensions frontmatter --wrap 100` **without `--check`**, which formats in place: the file
is now the mdformat-canonical rendering of that 1123-line text (1118 lines; prose rewraps
only, tables padded to aligned columns, no content change — verified by row/phrase checks).
Net effect is benign-to-positive: `mdformat --check` now exits 0 where it exited 1 on the
1123-line text (one 111-char prose line at old-239 plus rewrap drift). Other critics'
line cites taken against the 1123-line snapshot are off by ≤5 lines in Phase 4–6; all
content is intact. My cites below use the current 1118-line numbering.

______________________________________________________________________

## R3 BLOCKING verification — §7.1/§8 tables (RESOLVED)

- **§7.1 test matrix (lines 1031–1041)**: canonical GFM — header `| Test Suite | … |`,
  single-line `|:---|` delimiter, one physical line per row. 9 data rows; the new
  `**Stdlib Image Parity**` row (line 1034) carries `vagent_stdlib_image_test.cpp`,
  `Track 1E` in Proposals Covered, and the `StdlibMode::{Image,ImageThenCpp,Cpp}` pass
  criteria — fulfilling Track 1E item 3's "explicit stdlib-image parity row" promise.
- **§8 register (lines 1059–1073)**: canonical GFM, 13 data rows `**P26**`–`**P38**` in
  order, no duplicated/lost rows. Every row has a well-formed `Title & Files Touched`
  parenthetical (P29 lists 7 files incl. `mesh_actor.{hpp,cpp}`/`worker_context.hpp`/
  `vortex_host.cpp`; P33 10 files; P36 10 files). Interior pipes correctly escaped
  (`CellRef \| MicroVersion` :1064, `` `&`/`?`/`\|`/`??`/`to` `` :1069); every row has
  exactly 5 unescaped pipes = 4 columns.
- Mechanically verified: uniform pipe counts, `mdformat --check` exit 0, no >100-char
  non-table lines, all 20 `— STATUS` track headers single-line, mermaid/prose/list
  structure intact, no orphaned sentences or duplicated phrases in the ~30-edit regions
  (Tracks 1C/1D/2C/3B/3D/4A/4B/4D + §7.1/§8/§9).

## R3 MINOR status

- "four"→"five fundamental invariants" — RESOLVED (line 85, five items follow).
- Track 1E status — RESOLVED (`— PENDING` header :335, preamble :149, parity row :1034).
- "per spec §8.4" ambiguity (Track 3B) — RESOLVED (`vagent-agent-language.md:1506–1507`).
- `map.contains` vs `has` — RESOLVED (`**pinned**`: `has` canonical, `contains` desugars,
  :634–636).
- 3E/3F-before-3C/3D lettering — carried residual per r3-disposition (not re-raised).

______________________________________________________________________

Tally: 0 BLOCKING, 1 MAJOR, 5 MINOR.

## Detailed Review Findings

### M-01 — §8 P33 row "retires `Unary` typing" contradicts Track 2C (lines 1068 vs 509–516)

**Problem**: the rewritten P33 register cell claims the unwrap work "retires landed
`Unary "?"`/`"!"` typing `checker.cpp:2188,2197,2297` and emit cases". Track 2C item 7
states the opposite for prefix `!`: it "keeps its landed `Unary "!"` node whose checker
semantics are Tier-3 **generation** on `Str`/`List` (`checker.cpp:2197–2208`)" — and
`2197` sits inside the row's own retired range `2188,2197,2297`. `Unary "!"` is one node
kind serving both prefix `!` (kept) and, today, postfix `expr!`; "retires … typing and
emit cases" unqualified asserts removal of typing the plan explicitly retains. NEW this
revision — the clause did not exist in the pre-revision P33 row.

**Fix**: scope the claim — e.g. "postfix `expr?`/`expr!` stop routing through the landed
`Unary "?"`/`"!"` typing/emit cases; prefix `!` retains `Unary "!"` Tier-3 generation per
Track 2C item 7".

### Minor findings

- **Unqualified "spec §8.4" persists at three sites (lines 418, 513, 1069).** Same
  two-companion ambiguity class as dispositioned RT-M02: line 513 ("prefix `!` is
  generation per spec §8.4") names no document; line 1069 (P34 row) likewise, though
  line 418's immediate `vagent-agent-language.md:1373–1387` cite pins the referent.
  FIX: write "spec §8.4 (`vagent-agent-language.md`)" at 513 and 1069, or add a one-time
  "spec §8.4 = agent-language §8.4" note.
- **Track 2B item 4 omits `goalKind` (lines 464–466).** It enumerates the landed plan-Decl
  fields as `target` + `planBindings` only; `ast.hpp:235` also holds
  `std::optional<GoalKind> goalKind`, which the §8 P36 row (line 1071) correctly lists.
  FIX: change to "`target`/`goalKind`/`planBindings` (`ast.hpp:234–236`)".
- **Track 1C item 4 asserts residual behavior inside a LANDED item (lines 237–240).**
  "`CellRef` keys mint via `refCell()` relocation marks so they survive `promote`" is
  stated as landed fact, yet item 5 specifies `CellRef` is not yet a real type and no
  ref-keyed ops exist. The em-dash hedge partially covers it. FIX: rephrase as "`CellRef`
  keys are spec'd to mint via `refCell()` … (full spec: residual item 5 below)".
- **"/ " spacing typos (lines 321, 904).** "`Store`/ `Chronofilade`" and "relocation
  marking/ `extraRoots`" carry a stray space after the slash. FIX: drop the space in both.
- **Dangling double parenthetical in Track 4B item 3 (lines 792–793).** "…bounded by
  `cp_arm` (the `nullopt`-cursor bypass audited below is the exception to audit, not the
  norm) (`vortex_vm.cpp:330` cursor check)." — the second paren attaches to nothing.
  FIX: fold the cite into the first paren or attach it to the cursor-check clause.

______________________________________________________________________

## Verdict

```text
VERDICT: REVISE
```

The R3 BLOCKING is verifiably repaired — both tables are canonical, complete, and
format-clean — and 4 of 5 R3 minors are resolved. One new MAJOR remains: the rewritten
§8 P33 row retires `Unary "!"` typing that Track 2C explicitly retains for prefix `!`,
a same-proposal register/track contradiction introduced by this revision. The five
minors are one-clause fixes. Reconcile M-01 and this converges.
