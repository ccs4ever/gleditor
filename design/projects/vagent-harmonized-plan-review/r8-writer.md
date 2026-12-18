# Round 8 critique: Technical Writer (`writer`)

**Target**: `design/vagent-harmonization-and-missing-features-implementation-plan.md`
(1199 lines; consistency scan after the surface-type harmonization — `Cell` is the one
surface cell-reference type, `CellRef` C++-internal only)

**Paths**: repo-root-relative to `/data/git/gleditor-restore/.worktrees/metacircular-compiler`.
All line cites are against the current 1199-line text. Checks are grep/awk/read plus
`git diff`/`git status` verification of the three amended spec files
(`vagent-agent-language.md`, `vagent-metacircular-missing-features.md`, and the plan
itself — all modified, uncommitted, on top of `0a9369ff`).

______________________________________________________________________

## Harmonization consistency checks — all pass

- **(a) Surface `CellRef` — clean.** All 13 `CellRef` occurrences are legitimate:
  C++-internal uses (`std::unordered_set<CellRef>` :864, :878–879; raw-pointer
  isolation language :105, :1098, :1167; `zigzag::CellRef` named as the internal
  identifier :244, :249, :1153), descriptions of the *landed* checker allowlist
  (:250–253, verified live at `checker.cpp:2520–2526` — the six-name set
  `Str/Int/Cell/CellRef/MicroVersion/Bool` is really there), and target-state
  negatives ("no `CellRef` whitelist entry, no subtype rule" :264). `CellRef` is
  `std::uint32_t` (`zigzag/dim_vector.hpp:21`) — genuinely internal. No orphaned
  surface-type claim survives; the old "`CellRef` must become a real type" spec is
  gone (diff-verified).
- **(b) `*_ref` op siblings — fully removed.** The only mention is the
  rejected-alternative note at :275–277 ("`*_ref` op siblings — cannot express the
  four K×V combinations without an op family"), which check (b) explicitly permits.
  `setIntentionRef` (:876) is an unrelated C++ intention-field setter.
- **(c) V-restriction wording — consistent.** `V ∈ {Str, Int, Float, Bool, Cell}`
  stated identically at :278 (Track 1C) and :1153 (§8 P37); "compound values
  (`List`/`Record`/`Tuple`) stay deferred" at :279 and "compound values deferred"
  at :1153; "scalars store plain; `Cell` payloads store marked" (:284) mirrored by
  "read ops unchanged" (:1153) and Track 4C item 3 (:919–920). The set is exactly
  `CellValue`'s four `std::variant` alternatives (`vortex_core.hpp:30`) plus `Cell`.
  No stale "V restricted to `CellValue` scalars" or "`CellRef` values deferred"
  anywhere (grep-clean). §9 carries no V/K claims to go stale.
- **(d) K-set — consistent.** `K ∈ {Str, Int, Bool, Cell}` (order varies) at :251,
  :672, :1116, :1153 — identical membership everywhere; `MicroVersion` keys rejected
  at :253–255, :1116, :1153; `Cell` keys "already admitted … lack mark-minting"
  (:252–253) matches the live checker. No "Cell keys rejected"/"CellRef keys"
  leftovers.
- **(e) Spec cross-refs — accurate, one residual (W8-M3).**
  `vagent-agent-language.md` §10.4 (:1986) sig block :1991–1998 is fully
  `Cell`-typed (`make_cell`/`text_of`/`set_text`/`set_value`/`resolve_dim` → `Cell`,
  `promote(root: Cell, …) → Result<MicroVersion, ZigzagError>`) — verified against
  the live amended file; bare "§10.4" is unambiguous (only agent-language has one).
  `missing-features.md`'s `CellRef`→`Cell` substitution landed (:219–232, :236–253)
  but two return types still diverge — see W8-M3.
- **(f) GFM tables — intact.** §7.1: header :1112, separator :1113, **9 data rows**
  :1114–1122, uniform 5 pipes/row, single-line. §8: header :1140, separator :1141,
  **13 data rows P26–P38 in order** :1142–1154; P29 (:1145) and P34 (:1150) show 6
  raw pipes only via the file's two `\|` escapes (`Cell \| MicroVersion`,
  `` `\|` ``) — verified. No other `^|` regions exist.
- **(g) Line lengths — pass.** `awk length>100`: every offender is a table line
  (:1113–1122, :1141–1154); all non-table lines ≤100 cols.
- **(h) Hygiene — pass.** 4 fence lines = 2 balanced blocks (mermaid + sh); no
  trailing whitespace; no TODO/FIXME; backtick parity clean on every non-table,
  non-fence line; invariant count "five" (:85) matches the five numbered invariants.

______________________________________________________________________

## Findings

### New minor findings

- **W8-M1 — Track 4D doc-sync note names the wrong file set (:975–977).** "Doc-sync
  note: companion-spec sites still showing `spawn image(root, grant)`/`with grant`
  (`missing-features.md`, `metaprogramming.md`) are updated by P29" — but
  `vagent-metaprogramming.md` contains **zero** `spawn image` occurrences
  (grep-verified; it covers `Code<T>`/splicing), while `vagent-agent-language.md` —
  the spec this plan cites throughout (`:459`, `:617`, `:651`, `:678`, `:754`) —
  still carries ~10 grant-form sites (:109, :338, :1093, :1106, :1109, :1457,
  :1514, :1838, :2181 proposal-register row, :3883), the most of any doc. The
  enumeration names an irrelevant file and omits the primary spec; "this plan's
  signature is canonical" bounds the harm, but a literal P29 doc-sync sweep would
  miss agent-language.md. FIX: swap `metaprogramming.md` for
  `vagent-agent-language.md` (or say "all spec/companion docs").
- **W8-M3 — companion-spec zigzag sigs still diverge from §10.4 on two returns.**
  `missing-features.md` §3.2 keeps `resolve_dim(name: Str) : Result<DimRef,
  ZigzagError>` (:231, :250 — "the integer `DimRef`") and `promote(root: Cell, …) :
  Result<Str, ZigzagError>` (:232, :253), against amended §10.4's `resolve_dim →
  Cell` (:1996) and `promote → Result<MicroVersion, ZigzagError>` (:1997). The
  `CellRef`→`Cell` substitution landed in both files, so the plan's "amended to
  `Cell`" claim (:247–249) is literally true, but the two spec surfaces still
  disagree on those returns; the plan pins §10.4 canonical (:936) so implementation
  is unambiguous, yet — unlike the spawn-image case — no doc-sync note covers the
  divergence. Pre-existing (`DimRef`/`Str` returns unchanged in the diff), so
  MINOR; worth one clause if spec parity is a goal.
- **W8-M4 — delegated checker work lacks a deliverable-text anchor (:263–265 ↔
  :952–955).** Track 1C item 5 names "the `std:zigzag` import allowlist +
  qualifier-keyed signature table (Track 4C item 6) plus
  `CellValue`/`ZigzagError`/`Result<T,E>` admission", but Track 4C item 6's
  checker-side mirror specifies only the signature-row qualifier admission
  (`checker.cpp:1050–1053`, `:1131–1132`, `:1137`). The import-allowlist widening —
  `Checker::run`'s `supported` check admits only `std:agent`/`std:goal`/`std:meta`
  today (`checker.cpp:3474–3476`, verified live) — and the `CellValue`/
  `ZigzagError`/`Result` type admission have no deliverable-text spec; their only
  file:line anchor is the §8 P37 register row (:1153). Neither Track 1C nor
  Track 4C Target Files lists `checker.cpp` (Tracks 3A–3F own it). Same
  mirror-completeness class as r5 W5-M4, weaker. FIX: one clause in Track 4C item 6
  naming the `:3474–3476` allowlist addition + type admission.

### Unresolved carried item (non-blocking)

- **Bare "spec §8.4" in §8 P34 row (:1150)** — carried from r5-writer's unresolved
  list. The Track 2A site (:458–459) now pins `vagent-agent-language.md:1373–1387`,
  but the register row still says only "spec §8.4"; §8.4 exists in four docs
  (agent-language :1368, missing-features :784, harmonization, metaprogramming
  :2728). One-clause fix.

______________________________________________________________________

Tally: 0 BLOCKING, 0 MAJOR, 3 MINOR (new) + 1 carried MINOR (non-blocking).

## Verdict

Every round-8 consistency check passes: no surface `CellRef` claims remain, `*_ref`
op siblings survive only in the permitted rejected-alternative note, the
`marks: Int` bitmask mechanism is stated identically across Track 1C, Track 4C,
§7.1, and §8 P37, the K-set `{Str,Int,Bool,Cell}` and narrowed session-scope
(K=`Cell` keys only, `V=Cell` self-heals) are uniform, both GFM tables are
structurally intact, and all non-table lines fit 100 cols. The four minors are
one-clause fixes (a wrong file in a doc-sync enumeration, an undocumented
companion-spec divergence, a delegated-work anchor, a carried bare "§8.4") and do
not affect any specification's substance.

```text
VERDICT: CONVERGED
```
