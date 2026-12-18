# Round 5 critique: Technical Writer (`writer`)

**Target**: `design/vagent-harmonization-and-missing-features-implementation-plan.md`
(1119 lines, mdformat-canonical; governs proposals P26–P38)

**Paths**: repo-root-relative to `/data/git/gleditor-restore/.worktrees/metacircular-compiler`.
All line cites are against the current 1119-line text. No mdformat re-run (file already
canonical); checks are grep/awk/read only.

______________________________________________________________________

## R4 item verification — all RESOLVED

- **M-01 — §8 P33 row vs Track 2C (RESOLVED)**: row (:1069) now reads "supersedes the
  landed `Unary`-spelling unwrap typing `checker.cpp:2188,2197,2297` for the *postfix*
  forms — prefix `!` retains its `Unary "!"` node and Tier-3 generation typing
  `checker.cpp:2197–2208` per Track 2C item 7". Supersession is scoped to postfix; the
  prefix-`!` retention is explicit, so the shared cite `2197` no longer contradicts.
  Verified consistent with Track 2C item 7 (:510–516), Track 2B item 5 (:467–470), and
  the landed checker — `checker.cpp:2197–2208` is indeed the `Unary "!"` Str/List
  generation case.
- **Track 3D absent-parens clause (PRESENT, :709–716)**: bare `plan P for G` binds
  parameters by name (`planBindings`-absent), explicitly distinct from `G()` (binds *no*
  parameters) and from positional `G(?x, Some(?y), _)` `TermPattern`s; arity scoped to
  the parenthesized form. Spot-verified against `parser.cpp:656–660` (`planBindings` is
  set only inside `accept(OpenParen)`, so `G()` yields an engaged-but-empty vector) and
  the `checker.cpp:3345–3363` else-branch (all `target->parameters` enter `env`).
- **Track 1C item 5 four-part CellRef spec (PRESENT, :241–278)**: (1) real type —
  `validateType` whitelist + `CellRef <: Cell` + `std:zigzag` production; (2) type-directed
  `std:map:{set,get,has,keys}_ref` ops, relocation mark *link* as discriminator, `CellValue`
  variant rejected; (3) P16 twin-restatement sweep, home `relocation_marks.hpp`; (4) `V`
  restricted to scalars+`CellRef` Phase 1. P37 row (:1073) mirrors all four parts.
- **§8 rows**: P35 (:1071) "`MatchArm` `Block` bodies landed — bare-`Expr` arm bodies
  residual (Track 2C item 3, `parser.cpp:1369`)" ✓; P36 (:1072) gained
  `ast_clone.cpp`/`r1_ast.hpp`/`r1_ast.cpp` (10 files) ✓; P33 (:1069) gained
  `checker.cpp`/`compiler.cpp` (10 files) ✓; P38 (:1074) `vortex_stdlib.cpp:7511–7625` ✓.
- **Track 2B `goalKind` (RESOLVED)**: :463–465 now cites `ast.hpp:234–236` —
  `target`/`goalKind`/`planBindings`; verified `ast.hpp:234–236` holds exactly those
  fields (`target` :234, `goalKind` :235, `planBindings` :236).

## Unresolved R4 items (carried minors — non-blocking)

- **"spec §8.4" still unqualified at two sites (:514, :1070)** — R4 minor partially
  fixed: :418's referent is pinned by the adjacent `vagent-agent-language.md:1373–1387`
  cite, but Track 2C item 7 ("per spec §8.4", :514) and the P34 row ("Pin spec §8.4 …",
  :1070) still name no document. One-clause fix; does not block.
- Carried per `r4-disposition.md` (persist, not re-litigated): "`/ `" spacing at :321,
  :496, :551, :905; dangling double parenthetical in Track 4B item 3 (:792–794).

## Mechanical checks — all pass

- §7.1: 9 data rows (:1034–1042), uniform 5 pipes/row, single-line rows.
- §8: 13 data rows **P26**–**P38** in order (:1062–1074), 5 *unescaped* pipes/row —
  P29 (:1065) and P34 (:1070) show 6 raw pipes only because of `\|` escapes.
- No non-table line exceeds 100 cols; all 20 track status headers single-line; no
  trailing whitespace; no TODO/FIXME; backtick balance clean outside fences; sections
  1–9 and the mermaid block intact; no orphaned sentences or duplicated phrases in the
  surgically edited regions (Tracks 1C/2B/3D, §7.1/§8).

______________________________________________________________________

## New findings

### Minor findings

- **W5-M1 — Track 3D cite cluster uses unresolvable basenames (:709–711).** "live sites
  `checker_test.cpp:1800` `Compute(n:Int)`, `lineage_test.cpp:652` `Keep(v:Int)`, spec
  §9.4 `agent-language.md:2421` `plan survey for Survey`": the actual files are
  `tests/xuzz/vagent_checker_test.cpp` / `vagent_lineage_test.cpp` and
  `design/vagent-agent-language.md` — the doc uses the full `vagent-` names everywhere
  else (e.g. :419, :574, :608, :635; §7.1 uses full `tests/xuzz/vagent_*_test.cpp`
  paths). "spec §9.4" is also ambiguous — all three companions have a §9.4 — and the
  paired line cite `:2421` sits in agent-language §12.3, not §9.4 (whose own
  absent-parens example is `plan Step for Goal` at ~:1901). The *content* claims are
  accurate (`:1800` `goal Compute(n: Int)`, `:652` `goal Keep(v: Int)`, `:2421`
  `plan survey for Survey` all verified); only cite precision is defective.
  FIX: restore the `vagent_` prefixes and either drop "§9.4" or cite §12.3.
- **W5-M2 — "The arity rule below" directional ambiguity (:715).** The item's primary
  arity typing rule (`N=1` direct / `N>1` tuple, :699–700) sits *above* the bullet
  list; the only arity rule below is the mismatch diagnostic in the last bullet
  (:719–720). FIX: "the arity rules" or "the arity-mismatch rule below".
- **W5-M3 — Track 1C item 5 bullet 3 lacks the bold lead-in (:268).** Bullets 1/2/4 of
  the announced "four-part" spec open with bold labels ("**`CellRef` must become a real
  type first**", "**Boundary discrimination is type-directed, not runtime**",
  "**Restrict `V` to scalars + `CellRef` for Phase 1**"); the restatement bullet opens
  bare on `` `harvestRelocationTargets` ``. Cosmetic parallel-structure break.
- **W5-M4 — Track 4C lacks the `*_ref` lowering mirror.** Track 1C item 5 bullet 2
  (:261–267) specifies "Track 4C's map lowering is type-directed — when the checker's
  `K` is `CellRef` it emits the ref-keyed module ops (`std:map:set_ref`/`get_ref`/
  `has_ref`/`keys_ref`) … never the generic `CellValue` path", but Track 4C items 3/5
  (:868–875) still specify only generic `std:map:get`/`std:map:set` lowering. The doc's
  own convention mirrors shared rules both ways (the tripartite rule is mirrored
  Track 3B item 4 ↔ Track 4C item 3); this one is not, so Track 4C's checklist omits
  the dispatch the narrowed `K`-set requires. FIX: one deferring clause in Track 4C
  items 3/5 pointing at Track 1C item 5 for `K = CellRef`.

______________________________________________________________________

Tally: 0 BLOCKING, 0 MAJOR, 4 MINOR (new) + carried R4 minors persist (non-blocking).

## Verdict

The R4 MAJOR is verifiably repaired and every enumerated R4 fix landed correctly; table
integrity, line lengths, and header formatting all check clean post-mdformat. The four
new minors are one-clause fixes (cite prefixes, a directional word, a bold lead-in, a
mirror clause) and do not affect any specification's substance.

```text
VERDICT: CONVERGED
```
