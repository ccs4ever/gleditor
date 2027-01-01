# Round 3 critique: Technical Writer (`writer`)

**Target**: `design/vagent-harmonization-and-missing-features-implementation-plan.md` (1018 lines;
governs proposals P26–P38)

**Paths**: all paths below are repo-root-relative to
`/data/git/gleditor-restore/.worktrees/metacircular-compiler`.

**Review-snapshot note**: the target changed on disk *during* this review — 1030 → 1018 lines,
mtime 2026-11-10 20:16:09 — between the initial full read and the markdown-hygiene pass. All
line citations below refer to the current 1018-line text. The §7.1/§8 table damage reported as
B-01 is present in the current text and was introduced by that rewrite (the earlier 1030-line
snapshot still carried every `**Pnn**` register row).

______________________________________________________________________

## Status of previous BLOCKING/MAJOR findings

Round 2 raised 0 BLOCKING, 1 MAJOR, 5 MINOR. Verified against the current text:

- **R2-MAJOR `CompilationComplete` drops `path` — RESOLVED.** §6.4 Deliverable 1 (lines
  869–874) now emits `CompilationComplete(path: Str, version: MicroVersion)` per unit and
  explicitly cites the companion's two-field record; `missing-features.md:361` (sequence
  diagram) and `:383–385` (`on UnitCompiled { path: ?p, version: ?v }` → `emit
  CompilationComplete(path: p, version: v)`) confirmed as the matching authority.
- **R2-minor `map.contains` vs `has` — PARTLY.** Track 3E item 3 (lines 565–568) now names `has`
  canonical (`std:map:has`, `vagent-agent-language.md` §10.5, `buildMapModule`) but leaves the
  choice open: "either renames to `has` or desugars to `std:map:has` — specify which."
- **R2-minor stale "Track 5A/5B" labels — RESOLVED** for Phase 5 (§6.2/§6.4 headers and
  sub-headings now read "Sub-Phase 5.2"/"Sub-Phase 5.4", lines 838–865). **PARTLY** for the
  3E/3F-before-3C/3D lettering: the §4.1 preamble (lines 488–489) adds an execution-order note
  but no historical-lettering note.
- **R2-minor referenced-but-undefined EBNF nonterminals — RESOLVED.** `GoalPattern`/
  `TermPattern`/`VariablePattern` inlined (lines 440–442); the `PlanArm`/`GuardedArm`/`CaseArm`/
  `DefaultArm` family cross-referenced to `missing-features.md:582–592` (verified: productions
  occupy exactly those lines); `MatchArm`'s `Pattern ("where" Expr)? "=>" (Expr | Block)` body
  form stated inline (line 450); `MapEntryList` pointed at `missing-features.md:789` (verified).
- **R2-minor Track 4D lifecycle compression — RESOLVED.** Deliverable 2 (lines 771–777) now
  enumerates validate → relocation marking/`extraRoots` → promote → **P16 slot restatement**
  (`restateRefSlots`/`restateScopeArms`/`markedRelocationSlots`) → rebuild+cache →
  `MeshActorRuntime::spawn` → P4 wake.
- **R2-minor `T?`-in-type + slice-edge omissions — RESOLVED.** Type-position `?` rejection added
  as Track 2C item 9 (lines 474–476); `end < start - 1` → `#Fail` and `N + 1 + k` negative
  bounds added as Track 3A item 4 (lines 515–518).

All Round 1 items (W-01–W-11) were verified resolved in Round 2 and remain unaffected by this
revision; spot-checks (`std:io`/`std:env` inventory, `?.`/`??` tokens, `scan with`,
`vortex_vm.cpp` 1-based opcodes, test-matrix coverage labels) still hold in the current text.

______________________________________________________________________

Tally: 1 BLOCKING, 0 MAJOR, 5 MINOR.

## Detailed Review Findings

### B-01 — §7.1/§8 tables mangled to pipe text; §8 loses all proposal IDs (lines 889–979)

**Problem**: The revision re-wrapped the document's only two GFM tables into a multi-line
pipe-fragment format that no CommonMark/GFM renderer parses as a table — and in §8 the re-wrap
also *deleted content*: all thirteen `**P26**`–`**P38**` row labels, all proposal titles, the
entire "Files Touched" column, and trailing fragments of mechanism/cost cells.

**Evidence**:

- Feeding lines 889–923 to the mdformat parser (the same `markdown-it` engine `make
  format-check` uses) yields a single `paragraph` token spanning `[2, 37]`, not a `table`:
  the delimiter row is split across lines 889–891 (`| … | | :--- |` / `:\---…` /
  `:\---…`), header and rows wrap mid-cell, and continuation lines begin with bare `|` or
  `:`. This is invalid GFM table syntax; rendered output is literal pipe soup.
- §8 (lines 941–979) is worse than formatting — it is data loss:
  - `grep '\*\*P'` over the file returns zero hits inside §8: no `**P26**` … `**P38**` IDs
    survive. Titles are gone too — "Epistemic Ingestion", "Metacircular Swarm",
    "Dynamic Image Spawning", "Algebraic Pattern Matching", "Banishment of `;`",
    "Multi-Arm Plan Guards", "MicroVersion Literals & Hypertime" appear only in the mermaid
    diagram and track headers, never in the register.
  - Line 970 truncates mid-token: `` `binaryOperator` divergence (`&`/`?`/\ `` — a dangling
    backslash where the old row continued `` `|`/`??`/`to`). | 0 runtime overhead; cleaner AST
    precedence. | ``; the P34 cost cell and all of P35's leading cells are absent.
  - Lines 947–948 are empty padding rows; line 950 begins a fragment ("quota.") with no row
    context. What remains is ~35 lines of unattributable cell fragments — the "complete
    register of substrate and surface proposals" no longer registers any proposal.
- Regression, not house style: `git show HEAD:…plan.md` has proper single-line GFM tables
  (`| Test Suite | Test File | … |` / `| :--- |` delimiter at old lines 736–737, 764), and the
  sibling companions (`vagent-metacircular-missing-features.md:190`,
  `vagent-language-harmonization.md:120`) use canonical one-line-row tables throughout.
- The CI gates are green *because* the block parses as a paragraph: `mdformat --check
  --extensions gfm --extensions dollarmath --extensions frontmatter --wrap 100` exits 0 (API
  round-trip is byte-identical — mdformat does not recognize the block as a table and leaves
  it untouched), and `mdl -i` exits 0. Green `format-check`/`lint` therefore do not catch this;
  only rendered-output inspection does.
- §7.1's content survived intact — all eight suite rows and every "Proposals Covered" label
  (P26,P27 / P37 / P31–P35 / P30 / P36 / P29,P38 / P38 / P28,P26–P38) are still present — so its
  damage is format-only. §8's damage is content loss.

**Fix**: Restore both regions as canonical GFM tables — header row, single-line `|:---|`
delimiter, one physical line per row — re-applying the r3 content deltas on top (LANDED /
residual annotations, the `CompilationComplete(path, version)` wording, the Track 1E parity
clause in the ingestion row). §8 must be rebuilt from the pre-rewrite snapshot or the companion
proposal registers; it cannot be salvaged line-by-line because the row boundaries and IDs are
gone.

______________________________________________________________________

## Minor findings

- **"four fundamental invariants" vs five enumerated (§1.1).** Line 85 still says "four
  fundamental invariants" but five numbered items follow (Nelsonian :87, 2-Degree :95,
  Spool-Mesh :103, 1-Based :116, Stdlib Image Parity :122 — the r3 addition). Change "four" to
  "five".
- **Track 1E has no status label and no parity row (§2.5, §7.1).** Every other track header
  carries a `— LANDED` / `— PARTIALLY LANDED` / `— PENDING` / `— LANDED + RESIDUAL` suffix;
  `### 2.5 Track 1E` (line 296) has none, and the Phase-1 preamble (lines 141–154) declares
  "Tracks 1A–1D are LANDED" while silent on 1E — yet its deliverables are pending work (the
  `d.params` rebind gap, "currently fails vagent genesis/lineage/executor tests", line 318).
  Track 1E item 3 also promises "the Phase 6 matrix gains an explicit stdlib-image parity row"
  (lines 326–328), but §7.1 has no such row — parity appears only as a clause inside the
  P26/P27 ingestion row (line 895). Add a `— PENDING` suffix and either the promised row or a
  reworded deliverable. While here, consider unifying the two landed-with-residual vocabularies
  (`— PARTIALLY LANDED` on 1C/2A/2C/4A/4B vs `— LANDED + RESIDUAL` on 3B/3E/3D) or stating the
  distinction.
- **"per spec §8.4" is ambiguous (§4.1 Track 3B item 4, line 544).** Two companions have a §8.4:
  `vagent-metacircular-missing-features.md` §8.4 (Map surface syntax — holds the tripartite
  `map[key]?`/`map[key]!`/`map.get(key)` rule, the intended target) and
  `vagent-agent-language.md` §8.4 (Precedence — the reading Track 2A item 6 establishes for
  "spec §8.4" at line 376). Name the document (`missing-features.md` §8.4, or agent-language
  §8.7 where the same lookups bullet lives at :1505–1507).
- **`map.contains` vs `has` decision still open (§4.1 Track 3E item 3, lines 565–568).** The
  residual names `has` canonical but defers the choice ("specify which"). The shipped
  `buildMapModule` exports `has` and `vagent-agent-language.md` §10.5 uses `has`; pick one in
  the plan rather than leaving it to the implementer.
- **3E/3F-before-3C/3D lettering still unexplained (§4.1 vs §4.2).** Document order runs
  3A→3B→3E→3F (lines 498–583) then 3C→3D (lines 588–626); the r2-requested "historical
  lettering" note was not added — only the serialization order (lines 488–489). One clause
  ("3C/3D lettering is historical; sub-phase grouping is authoritative") closes it.

______________________________________________________________________

## Verdict

```text
VERDICT: NOT CONVERGED
```

The single Round 2 MAJOR (`CompilationComplete` schema) is verifiably resolved, and every other
r2 finding is resolved or carried as an explicit residual — but the 20:16:09 rewrite destroyed
§8's proposal register (all P26–P38 IDs, titles, and ~60% of cell content lost; the block no
longer parses as a table) and left §7.1/§8 as non-table pipe text that renders as literal
fragments. Both CI gates stay green only because the malformed block parses as a paragraph.
Restoring the two tables — with §8 rebuilt, not patched — is required before convergence.
