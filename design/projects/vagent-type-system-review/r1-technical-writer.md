# R1 review — technical writer (clarity, structure, citations)

Scope note: per the review brief's division of labor, this pass does **not** adjudicate the
type-system design (D1–D5) or rule on bug-vs-deliberate for the carve-outs — the expert reviewers
do. This pass checks whether `design/vagent-type-system-rationalization.md` is comprehensible,
internally consistent, correctly cited, and convention-clean. ~25 `file:line` citations were
spot-checked against the worktree code; results below.

## Verdict

**Publishable as a draft for expert review; not yet publishable as a finished design document.** The
document is well-organized (inventory → tensions → directions → asks maps cleanly onto the brief),
the prose is mostly precise, and the great majority of citations I checked are accurate — the
investigation underneath it is solid. However it carries one factual error (item 7's "zero doc
presence"), one overclaim (item 20), a duplicated catalog number, a coverage gap between §3 and §4,
and a set of undefined terms that will block a fresh reader. None of these block experts from
reviewing the *content* today; all should be fixed before the document is cited as the record of the
review.

## Errors found

1. **§2.4 numbering is broken — item 14 appears twice.** Lines 127 and 132 are both numbered `14.`
   (`for`/`Opt`-peeling and Map literals). The sequence runs 1–15, 14(dup), 16–24, i.e. **25 items
   numbered to 24**. Fix by renumbering: Map literals → 16, `run`/`reify` → 17, `static` → 18,
   `code"…"` → 19, `cells"…"` → 20, tuple-let → 21, `checker.vagent` → 22, `builtinTypes` → 23,
   `marshalTermExpr` → 24, phantom surfaces → 25. No other section references item numbers, so this
   is safe.

1. **Item 7 (lines 104–105): "zero doc presence" is false.** `ZigzagError` appears at
   `design/vagent-agent-language.md:2158` (the `promote` signature) and repeatedly in
   `design/vagent-metacircular-missing-features.md` (lines 147, 239–247, 266). It *is* absent from
   `docs/vagent-user-guide.md` (verified: zero hits) — the accurate claim is "absent from the user
   guide; present in the spec's `std:zigzag` block." This matters beyond wording: the spec signature
   `promote(root: Cell, budget: Opt<Int>) → Result<MicroVersion, ZigzagError>`
   (agent-language.md:2158) matches the **checker**, which sharpens item 9's "Unresolved" — the
   compiler's arity-1 `#ZZ_PROMOTE` is the outlier against both checker *and* spec. Recommend citing
   2158 in item 9.

1. **Item 20 (lines 147–148): "Tuple pattern-let is irrefutable (no `else`)" overclaims.**
   `isRefutablePattern` (`checker.cpp:41-57`) recurses through `TuplePattern`/`Tuple` children: a
   tuple pattern containing a refutable subpattern (e.g. a constructor pattern) *is* refutable and
   requires a diverging `else` (`checker.cpp:2664-2675`). Correct wording: "tuple patterns are
   irrefutable when every element pattern is."

1. **Item 12 citation doesn't cover the claim (line 124).** `checker.cpp:2484-2491` covers only the
   tail of the `|` branch. Actual spans: `|` → left-anchored is `checker.cpp:2471-2492`; `&` → right
   type is `checker.cpp:2496`. Cite `checker.cpp:2471-2496` (or split). Item 11's `2498-2512` is off
   by one (block is 2497–2512) — trivial, fix while there.

1. **Item 14 (Map literals, line 133) cites the wrong function.** `checker.cpp:886-890` is
   `validateType`'s key-domain check on `Map<K,V>` *type annotations*. Map-*literal* inference is
   `ExprKind::Map` at `checker.cpp:2747-2790` (key-domain `require` at 2777). "Infer key/value from
   entries" needs ~2747–2775; the key restriction can cite 2777 (and/or keep 886–890 for the
   annotation side — say which).

1. **Missing citations — inconsistent with the rest of the catalog:**

   - §2.2 Variance bullet: `compatible()` is never defined or cited → `checker.cpp:754-788`.
   - §2.2 Literal-inference bullet (`[optInt,1]` vs `[1,optInt]`): no cite →
     `checker.cpp:2882-2892`.
   - §2.2 Sentinels bullet: no cite → mint sites `checker.cpp:73-76`.
   - §2.2 "signatures invariant (`signaturesEquivalent` …)": no cite → `checker.cpp:144-153`.
   - Item 8 `std:meta make_cell(any)`: no cite → `checker.cpp:1306`.
   - Item 10: only the *stale comment* is cited; the actual returns are `checker.cpp:3088-3097`
     (`Spawn`→`Agent`, `Adopt`→`Intention`).
   - Item 18 `code"…"` → `Code<T>` / diverging→`Code<()>`: no cite → `checker.cpp:3226-3321` (the
     `bottom→unit` rule is ~3316-3321).
   - Item 19 `cells"…"` → `List<Cell>`, `%` impure: no cite → `checker.cpp:2893-2907`,
     `cell_path.cpp:125-135`.
   - Item 21 `checker.vagent` drift: no cite → `checker.cpp:158-170` (`isStdMetaReservedName`, 29
     names verified) + `stdlib/checker.vagent:31-58` (24 names verified; missing `mint_op`,
     `op_bind_in/out`, `none_cell`, `str_to_double`).
   - Item 24 phantom surfaces: no cite at all → spec marks these (e.g. `vagent-agent-language.md`
     status table line 6, §6.1 ~line 830, §8.9); "actor-executor integration" → spec status table.

1. **§2.4's "Every special case found in the investigation" has a gap.** `scalarType`'s `List<Cell>`
   → `Scalar::CellList` special case (`compiler.cpp:58-60`) was in the investigation findings but
   appears in neither §2.3 nor the catalog. Either add it (as a §2.3 parenthetical or a catalog
   item) or soften "every".

1. **Terminology is overloaded and partially unreconciled:**

   - Four phrasings for the same checked⊋lowerable gap: "checks but refuses at fragment lowering"
     (§2.3), "Checks, never lowers" (items 3, 6), and the spec's "phantom" (item 24). Pick one
     canonical phrase and map the others to it.
   - "Phantom" is spec terminology (`vagent-agent-language.md` §8.9/§10: checker-admitted,
     compiler-refused) but the draft never defines it or says how it relates to the type carve-outs
     — items 3–8 and 22–23 are arguably phantom by the spec's own definition. One sentence
     reconciling (e.g. "phantom = the spec §10 catalog of deferred *surface* features; the type
     carve-outs are the same gap applied to types") prevents a reader assuming item 24 is the only
     phantom set.
   - "carve-out" vs "special case" vs "special form" (group F) vs "pseudo-types" (group B) vs
     "sentinels" vs "quirks" vs "drift": the group labels are defensible as problem-kinds, but
     §2.4's intro should state that groups classify by *kind of problem*, not by type, and that the
     catalog deliberately includes adjacent meta/compiler drift (items 21–24 are not type-system
     items).
   - "sentinel" collides with spec usage: `vagent-agent-language.md:3670` uses "sentinel" for
     rejected sentinel *values* (P27/P32); the draft's sentinels are internal sentinel *types*.
     Distinguish in the glossary.

1. **The `any`/`<any>` duality is under-documented (item 2, lines 84–86).** The item presents it as
   a spelling duality, but the asymmetry is deeper: `compatible()` wildcards **only** the `"<any>"`
   spelling (`checker.cpp:756`, where `any = named("<any>")` at `checker.cpp:75`); the compiler-side
   `"any"` (`resultType`, `compiler.cpp:111`) would *not* wildcard if it ever re-entered the
   checker. One sentence noting checker-recognizes-only-`<any>` makes D2's "unify spelling"
   concrete.

1. **A contradicting in-code comment goes unremarked.** The doc's §2.2 variance claim (`Code<Int>`
   fits `Code<Opt<Int>>`) is *correct* per `compatible()`'s argument recursion
   (`checker.cpp:782-786`), but the comment at `checker.cpp:773-776` still asserts "`Code<T>` stays
   invariant in T (§5.2)". A reader who follows the citation hits a comment that contradicts the
   document. Flag it as a stale comment — itself a documentation carve-out.

1. **§3 tensions → §4 directions mapping is implicit, and T3 has no direction.** T1→D1/D3/D4, T2→D2,
   T4→D2, T5→D2 (document only), T6→D4/D5 are inferable but never stated; **T3 (nominal vs
   structural — "name types as data") is raised in §3 and picked up by no D-item.** Add a small
   mapping table after §4 (or per-direction "addresses Tn" tags) and either fold T3 into a direction
   or state explicitly that no direction addresses it and why.

1. **§4 D1 pre-judges §5(b).** "Fix only the bugs (promote, Option, reserved names, shadow list)"
   adjudicates bug-vs-deliberate before the experts are asked to do exactly that. Reword to "fix
   only the items the review adjudicates as bugs (candidates: …)".

1. **The evidentiary citation is wrong (lines 7–9).** The doc says it "builds on the verified
   investigation in the review brief (`brief-common.md`)" — but `brief-common.md` contains review
   *instructions*, not the investigation. The investigation is `/tmp/vagent_types_findings.md`, an
   ephemeral path outside the repo. Commit it into `design/projects/vagent-type-system-review/`
   (e.g. `findings.md`) and cite that, or the document's evidentiary basis won't survive.

1. **Undefined jargon for a fresh reader** (see glossary section for the full list): `scalarType`
   (only implicitly defined in §2.3 — name the function and its contract), `compatible()` (used
   §2.2, never defined), `context.result` (item 14's expected-type channel), `ground-terms` (item
   23), `goal-directed` (item 11, T5, §5a — a spec term worth one gloss + cite to §8.2/vicon),
   `R1 cell schema` (D3 — needs a pointer), `zz.` prefix (D3 — undefined; the docs spell it
   `std:zigzag`, and even that has three spellings in the wild: `std:zigzag:promote` in the user
   guide, `std:zigzag/promote` in `compiler.cpp:359`, `std:zigzag promote` in item 9 — pick one and
   define `zz.` if kept), and the §5(d) invariants (`Spool-Mesh`, `StagedDriver`, `turn boundaries`,
   `cell topology`) which arrive with no definition or citation.

1. **Item 1's "Unused in tree" (line 83)** is an absolute claim; soften to "no occurrences found in
   the tree" — the investigation supports it, but the hedge costs nothing.

1. **Minor wording:**

   - Line 44 "**Parameterics**" is a neologism; spec/docs say "parameterized" — use that.
   - Line 49 "Sentinels (unspellable)": `<none>` is reachable via the `none` literal and `any`
     collides with a builtin *function* name — tighten to "unspellable as type names in source".
   - Line 19 "`Cell` looked like `Any`": no `Any` type exists — it's the internal wildcard; write
     "looked like an `any` type" to avoid colliding with item 2's `any`/`<any>`.
   - Line 34 is 102 chars (>100 wrap). It's an inline-code grammar production mdformat won't split;
     move it to a fenced `text` block.
   - §2.3 omits that `scalarType` also special-cases `List<Cell>` → `CellList`
     (`compiler.cpp:58-60`) — the one argument-sensitive head; worth a parenthetical since §2.3 is
     the "what lowers" authority.
   - Header conventions: peer design docs (`vagent-metaprogramming.md` et al.) open with a
     `| field | value |` metadata table; this draft's bold status line is fine *for a draft under
     review* but should adopt the table when it lands. §6's forward reference to a future §7 is fine
     for now — just don't let it ship unresolved.

## Revision plan

Apply mechanically, in order:

1. **Fix the evidence base first.** Copy `/tmp/vagent_types_findings.md` into
   `design/projects/vagent-type-system-review/findings.md` (or attach it to the brief); rewrite
   lines 7–9 to cite it correctly.
1. **Renumber §2.4** per error 1 (15→16 … 24→25 after the duplicate-14 fix).
1. **Correct the two factual items**: item 7 → "absent from the user guide; spec presence at
   `vagent-agent-language.md:2158`"; item 20 → "tuple patterns are irrefutable when every element
   pattern is (`checker.cpp:41-57`, `2664-2675`)". Add the 2158 citation to item 9.
1. **Fix citations** per errors 4–6: item 12 → `2471-2496`; item 11 → `2497-2512`; Map-literals →
   `2747-2775` + `2777`; add the ten missing citations listed in error 6.
1. **Complete §2.2/§2.3**: cite `compatible()` (`754-788`), literal inference (`2882-2892`),
   sentinel mints (`73-76`), `signaturesEquivalent` (`144-153`); add the `CellList` parenthetical;
   note the stale `Code<T>` invariance comment (`773-776`).
1. **Add a §2.4 scope paragraph**: define "carve-out" (any special case the investigation found),
   state groups classify by problem-kind, state the catalog intentionally includes meta/compiler
   drift, give the total count (25 after renumbering), and reconcile "phantom" with the spec §10
   catalog.
1. **Sharpen item 2** with the `<any>`-only wildcard asymmetry (`checker.cpp:75,756` vs
   `compiler.cpp:111`).
1. **Add a tension→direction table** after §4 (rows T1–T6, columns direction(s)); explicitly mark T3
   as unaddressed or fold it into D3.
1. **Soften D1**: "the bugs" → "items adjudicated as bugs (candidates: promote, Option, reserved
   names, shadow list)".
1. **Standardize phrasing**: one canonical "checks but never lowers" formulation; one `std:zigzag`
   spelling (define `zz.` if D3 keeps it); "Parameterized types" not "Parameterics"; "unspellable as
   type names"; "an `any` type" in §1.
1. **Move the §2.1 grammar production** to a fenced block (fixes the 102-char line).
1. **Soften item 1** to "no occurrences found in the tree".
1. **Before landing (not required for review)**: adopt the peer docs' metadata-table header; resolve
   the §7 forward reference; ensure `make format-check`/`make lint` pass (the >100-char line is the
   only formatting deviation found).

## Glossary additions needed

A short "Terms" block (or inline first-use glosses) should define:

- **`scalarType`** — `compiler.cpp:57-80` predicate mapping a checked `Type` to a `Scalar` emission
  kind; `nullopt` = "outside the scalar lowering subset" (the checked⊋lowerable gap of §2.3/T2).
- **`compatible()`** — `Checker::compatible`, the value-position type-compatibility predicate
  (`checker.cpp:754-788`); recurses pairwise (covariant); distinct from `signaturesEquivalent`
  (`checker.cpp:144-153`), which is invariant via `Type::operator==`.
- **Sentinel types** — `<bottom>`, `<unknown>`, `<any>`/`any`, `<none>`, `<range>`; unspellable as
  source type names. *Not* the spec's rejected sentinel *values* (`vagent-agent-language.md:3670`).
- **`any` vs `<any>`** — the spelling duality: checker mints `"<any>"` (`checker.cpp:75`), compiler
  `resultType` produces `"any"` (`compiler.cpp:111`); `compatible()` wildcards only `"<any>"`;
  `scalarType` accepts both (`compiler.cpp:78`).
- **`Opt`-peeling** — unwrapping `Opt<T>`→`T` (recursively) at consumption boundaries; `for` peels
  none, `deliveryTarget` peels all (`checker.cpp:796-813` vs `2986-3000`).
- **`context.result`** — the checker's expected-type channel that lets `return []`/`f([])` type
  against the declared result.
- **Phantom / deferred surface** — spec term for checker-admitted, compiler-refused features
  (`vagent-agent-language.md` §8.9/§10); the draft must state how it relates to the type carve-outs.
- **Goal-directed** — vicon-style `#Choice`/`#Fail` evaluation the type system's operator quirks
  leak from; cite spec §8.2 or `vicon-goal-directed-language.md`.
- **`Cell`** — a `Cell` value is a ref-box naming a live arena cell; session-local
  (`docs/vagent-user-guide.md:2027`); opaque nominal scalar at the checker, untyped heterogeneous
  container at runtime.
- **`std:zigzag` surface** — canonical spelling for the `zz.*` verbs (`make_cell`, `follow`,
  `set_link`, `promote`, …); pick one spelling.
- **`R1 cell schema`** (D3) — needs a pointer (likely the `cells"…"`/r1_ast encoding); currently
  unresolvable.
- **`ground-term`** (item 23) — marshal whitelist jargon; one-line gloss.
- **§5(d) invariants** — `Spool-Mesh`, `StagedDriver` migration seam, turn boundaries, cell
  topology: one-line gloss + citation each (metaprogramming doc / self-hosting migration doc /
  runtime grounding doc), or experts can't check them.
- **`CellValue` / `ZigzagError` / `Result<T,E>`** — keep the catalog's labels consistent
  ("return-only pseudo-type", "opaque scalar variant", "opaque error scalar") and cross-reference
  the spec block at `vagent-agent-language.md:2150-2165`.

## Citation audit summary

Format is consistent throughout (`file.cpp:line`, `file.cpp:line-line`, `file.hpp:line`, spec
`§x.y`) — no style violations. Of ~25 citations spot-checked, **22 verified accurate** (including
all of §2.1, §2.3, items 1–6, 9–11, 13–17, 20–23's code claims); **2 ranges wrong** (errors 4–5);
**~10 claims uncited** (error 6); **1 factual error** (error 2); **1 overclaim** (error 3).
Line-number drift is ≤3 lines everywhere else.

Commands run: read/grep/sed verification only; no files modified except this review.
