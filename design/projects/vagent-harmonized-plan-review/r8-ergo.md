# Round 8 critique: PL Design & Ergonomics Expert — `Cell`/`CellRef` harmonization + `V=Cell`

**Repo root**: `/data/git/gleditor-restore/.worktrees/metacircular-compiler` — all paths below are
relative to it.

**Target**: `design/vagent-harmonization-and-missing-features-implementation-plan.md`

**Amended specs under review**: `design/vagent-agent-language.md` (§10.4 `:1992–1997` + prose
`:109`, `:335–341`, `:1090–1129`, `:1457`, `:1838`, `:2201`, `:3265–3268`, `:3389`, `:3396–3399`)
and `design/vagent-metacircular-missing-features.md` (§3.1 `:189–197`, §3.2 `:216–261`,
`:304–360`, `:496`, `:915–920`, `:1003–1088`).

**Cross-checked against**: `apps/common/xanadu/vagent/{checker,decls,compiler,executor}.cpp`,
`apps/common/xanadu/vortex/{vortex_stdlib,vortex_core}.hpp/.cpp`,
`apps/common/xanadu/relocation_marks.hpp`, `apps/common/xanadu/vagent/lineage.cpp`,
`apps/common/xanadu/zigzag/{arena_manifold,manifold,dim_vector}.hpp/.cpp`, and the R7 register
(`r7-ergo.md`, `r7-zigzag.md`, `r7-disposition.md`).

Tally: 0 BLOCKING, 0 MAJOR, 5 MINOR (all new precision pins — §3). No unresolved R7 items; the
harmonization regresses none of the R7 fixes (§1).

______________________________________________________________________

## 1. R7 carry-over — verified, none regressed

Every R7 MINOR was dispositioned and the plan text confirms absorption: the `metaVerbNameOf`
funnel predicates are named (`:942–948`, `decls.cpp:325`/`:333`/`:353`/`:493`); `validateType`
annotation coverage is specified (`:256–258`, `checker.cpp:753–773`); the dispatch-adapter marshal
shapes are named (`:936–941`); `make_cell` is qualifier-only checker-side mirroring exec
precedence (`:952–955`); the `zzPromote` ceremony names harvest + twin retention + restate +
repoint-last (`:285–297`, `:309–316`); `isEphemeral`-gated mark minting is stated (`:314–316`);
`-d.grab` walk-up and `d.height` fuel are in the AVL clause (`:324–326`); Target Files and the
§7.1 test row mirror the session-scope contract (`:906–907`, `:1116`). The harmonization touched
none of these sites.

## 2. Ergonomic questions

### (a) `Cell` as the survivor — RIGHT CHOICE, reads naturally

`Cell` is the correct survivor on every axis:

- **Established precedent**: `std:meta` verbs already produce/consume `Cell` pervasively
  (`dim_named: Str → Opt<Cell>`, `checker.cpp:1131–1132`; §8.7 `:1477`, `:1483–1485` — "the one
  identity that is not copied"). §10.4's amended signatures (`agent-language.md:1992–1997`) now
  read uniformly: `make_cell(text: Str): Cell`, `text_of(cell: Cell): Str`,
  `set_text(cell: Cell, text: Str): ()`, `set_value(cell: Cell, value: CellValue): ()`,
  `resolve_dim(name: Str): Cell`, `promote(root: Cell, budget: Opt<Int>):
  Result<MicroVersion, ZigzagError>`. Each reads as intended — a `Cell` is "a ref-box: a scalar
  cell whose `Int` content names a live arena cell" (§5.9 `:745`), and `promote(root: Cell)` →
  `MicroVersion` names the exact persistence boundary.
- **The collision it was meant to fix is closed at the type level**: unqualified `make_cell`
  resolves to `std:meta`'s `any → Cell`; `std:zigzag.make_cell` is `Str → Cell` — *same return
  type either way*, so the qualifier precedence (`:946–955`) now governs only semantics (value
  wrap vs fresh text cell), never the type. That is the clean outcome; `CellRef` would have kept
  the type split visible and forced users to track provenance.
- **`CellRef` survives exactly where it belongs**: `zigzag::CellRef`/`DimRef` = `uint32_t`
  (`dim_vector.hpp:21–22`) inside `vortex_stdlib.cpp`, `relocation_marks.hpp`, and the C++
  signature column of `missing-features.md:189–197` — legitimately C++-internal. Remaining
  surface-doc `CellRef` strings are gone except C++-mechanism contexts (plan `:105`, `:1098`;
  `agent-language.md:3499` `std::optional<CellRef>`) — acceptable.

One wrinkle, not a defect: `make_cell` now exists in two modules with identical return types —
the dual-import rule is pinned (`:946–955`), so the residual ambiguity is semantic, not typal,
and qualified use disambiguates. The alternative survivor (`CellRef`) would have been *worse*:
it would have made `std:meta`'s `Cell` and `std:zigzag`'s `CellRef` distinct types requiring a
conversion the language doesn't have.

### (b) "Scalars store plain; `Cell` payloads store marked" + session-scoped keys — coherent

The communicated rule is at the right altitude — it describes *what promote does to your data*,
not an obligation on the user. Mechanically it verifies end-to-end:

- Marks are **type-directed and synthesized**: `std:map:set` gains `marks: Int`, bit 0 = key
  slot, bit 1 = value slot, "computed from the checker's `K`/`V` — bit set iff the type is
  `Cell`" (`:269–272`, `:278–284`, `:924–928`). Scalar `K`/`V` emit `marks = 0`.
- The bitmask does **not** leak today: the only vagent write path is `m[k] := v` (member-call
  typing covers `get`/`has`/`keys`/`len` only, `checker.cpp:1427–1460`; `import std:map` is
  rejected at `checker.cpp:3474–3476` and no std:map signature table exists). Users never see
  or pass bits — "Cell payloads store marked" stays a behavioral guarantee.
- `V=Cell` self-heal is real, not asserted: value slots mint via `refCell` (Int64 payload +
  `+d.mesh.relocation` mark, `relocation_marks.hpp:80–86`); `harvestRelocationTargets`
  (`:106–114`) feeds referents into `extraRoots`; the dims-agnostic restatement sweep rewrites
  marked slots' payloads in place (`:285–297`); `repointCurrentVersion` runs last (`:294–297`).
  Key and value marks are covered by the *same* sweep (`:292–293`) — no extra machinery.
- Ephemerality-gating makes marks self-limiting: persistent referents store plain and stay
  stable; only ephemeral referents mark (`:314–316`), which also keeps
  `exportImageToStore`'s non-ephemeral refusal (`vortex_stdlib.cpp:6696–6700`) satisfied.
- Session-scope for `K=Cell` keys is an honest Phase-1 contract with a working repair protocol:
  post-restate, `keys()` rank-walks `+d.step` and yields the *restated* (persistent) payloads,
  so `keys` + `set` reinsert rebuilds a tree whose shape is sorted by the same positions its
  payloads carry (`:298–308`; mechanism verified in r7-zigzag §2).

The residual is MINOR-1: the plan never says whether marks is synthesized for *every* typed
`std:map.set` lowering or only the subscript path — see §3.

### (c) `V=Cell` expectation gaps — slots heal; copied-out handles need one clause

`map.get(k) : Opt<Cell>` on a `Map<_,Cell>` returns the *stored slot's current payload* —
post-restate that is the persistent position, so re-reads always yield fresh, valid handles.
The self-heal claim holds **inside the map**.

The gap is at the boundary: a `Cell` copied *out* before a promote/image boundary — via
`map.get`, `keys()`, `make_cell`, `resolve_dim`, or a `tell` payload — is a plain `int64`
position unless the materialization site marks it. `ephemeralBit = 0x8000'0000`
(`manifold.hpp:154`) means ephemeral positions sort as huge int64s vs small persistent ones;
post-reload they name nothing. Track 3B's snapshot rule — "materialization copies scalar values
and re-`refCell`s cell values" (`:644–649`) — was written before `V=Cell` existed and does not
say whether a `Cell` payload counts as a "cell value" for re-`refCell`. If it does, every
fetched handle self-heals like stored slots; if not, copied-out handles are stale-able exactly
like `make_cell` results. Either is defensible; unspecified is not — MINOR-4. For `K=Cell`
*lookup args* the session-scope contract already covers the stale-arg miss (`:298–308`); the
rebuild protocol's `keys` + `set` reinsert is the refresh mechanism, though it omits where
values come from — MINOR-5.

### (d) `CellValue` / `Cell` / `MicroVersion` legibility — two of three legible

- `Cell` (arena reference, session-bound) vs `MicroVersion` (unforgeable sealed store identity,
  cross-actor): the `promote` boundary makes the distinction *operational* — `Cell →
  MicroVersion` is literally what `promote` returns. Clean.
- `CellValue` is the weak member: it appears in `set_value(cell: Cell, value: CellValue)`
  (`agent-language.md:1995`) but is **not a defined surface type** — absent from §8.7's type
  list (`:1476–1481`) and from the checker scalars (`checker.cpp:754–757`; the plan admits it
  for signatures, `:260–265`). Its domain is `{Str, Int, Float, Bool}` (`vortex_core.hpp:30` —
  exactly `CellValue`'s four `std::variant` alternatives), which is also `Map`'s scalar `V`
  subset — a definitional clause ("`CellValue` = the scalar union storable in a cell's value
  slot") would make the trio fully legible and incidentally explain why `set_value` cannot
  store a `Cell` (MINOR-2). The name itself invites the misreading "a `Cell`'s value could be a
  `Cell`" — it cannot; only `std:map`'s marks mint reference payloads.

## 3. New findings — MINOR only

### MINOR-1 — marks synthesis specified only for `m[k] := v`; direct `std:map.set` + §10.5 silence

Track 4C item 5 (`:924–928`) computes `marks` "from the checker's `K`/`V`" for the subscript
lowering, then adds "the operand defaults to `0` for direct `std:map.set` callers so existing
arity is preserved" — without saying whether a typed *direct* `std:map.set(m, k, v)` call (once
`import std:map (set)` is admissible — the spec already shows `import std:map (has, keys, len)`
at `agent-language.md:3319`) gets the same synthesized bitmask or the literal `0`. Literal `0`
with `Cell`-typed `K`/`V` stores an unmarked payload → referent never harvested → silent loss
on `promote`, the exact failure the marks exist to prevent. Latent today (no std:map signature
table, import rejected), but §10.5's `set(map, key, val): Map<K, V>` (`:2014`) shows a 3-ary
signature with no marks and no note — under either reading (synthesized-always vs
user-passable-bitmask) the spec text needs one clause. **Fix**: pin "marks is synthesized for
every typed `std:map:set` lowering — subscript and direct call alike — and is never
user-passable; the operand is internal to the `#MAP_SET` host op" (or declare `set`
non-importable, subscript the only write path).

### MINOR-2 — `CellValue` is an undefined surface type in the `set_value` signature

`set_value(cell: Cell, value: CellValue)` (`agent-language.md:1995`) and
`missing-features.md:245–249` use `CellValue`, which appears in no type list (§8.7 `:1476–1481`)
and no checker scalar set (`checker.cpp:754–757`) until the planned signature-table admission.
Its domain `{Str, Int, Float, Bool}` is precisely `CellValue`'s C++ variant
(`vortex_core.hpp:30`) and `Map`'s scalar `V` subset — one definitional clause ("`CellValue` is
the scalar union a cell's value slot holds; `Cell` is not a `CellValue`") closes both the type
hole and the `Cell`-vs-`CellValue` name-collision hazard. Related consequence worth stating:
`set_value` cannot store a `Cell` reference — reference payloads exist only via `std:map`'s
marks — so "scalars store plain" applies to `set_value` by construction.

### MINOR-3 — `missing-features.md` §3.2 zigzag sigs keep `DimRef`/`Str`/`Result<Cell>` vs §10.4

The CellRef→Cell sweep amended the mermaid and item signatures (`:227–245`, `:253`) but left:
`resolve_dim(name) Result~DimRef, ZigzagError~` (`:231`, `:250` — "the integer `DimRef`") vs
§10.4's `resolve_dim(name: Str): Cell`; `promote(root, budget) Result~Str, ZigzagError~`
(`:232`, `:253`, `:260`) vs `Result<MicroVersion, ZigzagError>`; `set_text`/`set_value`
`Result~Cell, ZigzagError~` (`:229–230`, `:242`, `:245`) vs `()`. These are the same
stale-surface-name class the directive targeted (`DimRef` is `CellRef`'s sibling —
`dim_vector.hpp:21–22` aliases them), and §10.4 is now canonical (`:940–941` — "dimension roots
are manifold cells"; the dispatch adapter wraps `Result<MicroVersion, ZigzagError>`). **Fix**:
amend §3.2 to §10.4's shapes or banner the section "superseded by `vagent-agent-language.md`
§10.4". The `Opt<CellRef>` cells in the §3.1 audit table (`:191–197`) are correct as written —
that column is explicitly "C++ Implementation Signature".

### MINOR-4 — whether surface `Cell` values are minted marked at producer boundaries is unspecified

"`V=Cell` values carry no such constraint" (`:308`) is true for *stored slots* — restatement
heals them — but says nothing about handles copied out. Track 3B's materialization rule
(`:644–649`) — "copies scalar values and re-`refCell`s cell values" — predates `V=Cell` and does
not classify a `Cell` payload. The answer determines the whole `Cell`-lifetime story:
`make_cell`/`resolve_dim` returns, `map.get`→`Opt<Cell>` Some-children, `keys()` elements, and
`tell` payloads could each be minted as marked `refCell` slots (every handle self-heals across
`promote`, uniformly extending the map's guarantee) or as plain int64 positions (only
map-stored payloads heal; copied-out handles are session-bound like ephemeral cells always
were). Either is coherent; the plan must pick one and say where — otherwise "self-heal" reads
as a property of `Cell` generally when it is currently a property of *slots*. **Fix**: one
clause naming the marking rule at each `Cell`-producing boundary (or a blanket "surface `Cell`
values are always marked ref slots" rule).

### MINOR-5 — rebuild protocol omits values; "post-reload" understates the K=Cell breakage point

Two precision pins in the same clause (`:298–308`): (a) "fresh root, `keys` + `set` reinsert
under the new payloads" yields keys only — values must come from `for (k,v) in map` or
`get(k)` per key (2-tuple iteration is spec'd, `agent-language.md:752`; Track 3E item 5);
say so. (b) "post-reload lookups on `K=Cell` maps can miss" — restatement rewrites
payloads *during* `promote` (`lineage.cpp:295,355` precedent; the new sweep runs in `zzPromote`),
so the inversion exists in-session immediately after `promote`, not only post-reload; the
contract sentence ("after any `promote`/image boundary … rebuilds") is correct, but the failure
description should match it so a reader doesn't conclude the map survives until reload. Also
worth half a sentence: `has`/`get`/`[]` on a stale `Cell` arg post-promote returns
miss/`none`/`#Fail` — silent, consistent with the contract, but name it.

## 4. Verdict

The harmonization achieves its aim: `Cell` is the right survivor and reads naturally across
`std:meta`, `std:zigzag`, `std:map`, and `spawn image`; `CellRef` correctly survives only as
the C++-internal `zigzag::CellRef`; "scalars store plain; `Cell` payloads store marked" is a
coherent, communicable contract whose bitmask stays synthesized and invisible on the only live
write path; `V=Cell` self-heal is mechanically real via the same marked-slot sweep that covers
keys. The five MINORs are precision pins — marks coverage on the not-yet-reachable direct
`std:map.set` path, the undefined `CellValue` surface type, `missing-features.md` §3.2's
`DimRef`/`Str`/`Result<Cell>` remnants, the unspecified mark rule at `Cell`-producing
boundaries, and rebuild-protocol wording — none leaves a live hole, an unspecified mechanism on
a reachable path, or a dishonest surface claim.

VERDICT: CONVERGED
