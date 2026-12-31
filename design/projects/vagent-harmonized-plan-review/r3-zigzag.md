# Round 3 critique: Xanadu / ZigZag Purist

**Review Target**: `design/vagent-harmonization-and-missing-features-implementation-plan.md`
(governs P26–P38)\
**Companion**: `design/vagent-metacircular-missing-features.md` §7–§9\
**Paths**: all paths repo-root-relative; code citations verified against worktree HEAD `0a9369ff`
(post `580c211e` whole-space promote/relocation marks, `446337db` stdlib store image).\
**Tally**: 0 BLOCKING, 2 MAJOR, 5 MINOR.

______________________________________________________________________

## 1. Round 2 Finding Dispositions

Both Round 2 MAJORs were re-audited against the revised text; the four MINORs are dispositioned
compactly below.

- **R2-1 (MAJOR) — re-baseline landed Phase 1 — RESOLVED.** §2 now carries an explicit
  "Implementation status (re-baselined at `0a9369ff`)" block (lines 141–154) and every Track
  1A–1E deliverable is marked LANDED / RESIDUAL with refreshed anchors (`vortex_stdlib.cpp:7225–
  7300`, `3677–3856`, `7429–7497`, `7499–7727`; `vortex_core.hpp:58–59`; `lineage.hpp:46–53`). The
  `std::optional`-vs-`Result<T,E>` divergence is recorded as a signature note (lines 150–154).
  Phases 2–4 carry the same landed/pending split.
- **R2-2 (MAJOR) — `CellRef` map keys cannot survive `promote` — PARTLY.** Track 1C item 5
  (lines 237–243) adopts `refCell()` marks and rejects `MicroVersion`/`Cell` keys; Track 1B item
  3 (lines 199–208) replaces the single-link chase with `harvestRelocationTargets`. Both halves
  are necessary and correctly specified — but the specification is still incomplete: nothing
  discriminates `CellRef` keys from `Int` keys at the `CellValue` boundary, and nothing restates
  the marked slots' `Int64` payloads after promotion. Carried forward as **Z3-01 (MAJOR)**.
- **R2-MINOR-3 (key-type over-admission, `MicroVersion` ordering) — RESOLVED.** Canonical set
  `K ∈ {Str, Int, Bool, CellRef}` stated at lines 239–243 and mirrored in Track 3E item 1 (line
  561) and the §7.1 map row (line 897); `compareCellValues` orders `Bool` correctly
  (`vortex_stdlib.cpp:133–137`) and `CellRef` positions form a consistent total order. The landed
  superset at `checker.cpp:2520–2523` is recorded as pending narrowing.
- **R2-MINOR-4 (unbalanced BST) — RESOLVED.** Track 1C item 6 (lines 244–254) specifies AVL with
  `d.height` as a third rank; verified topologically sound in §2 below.
- **R2-MINOR-5 (relocation harvest) — RESOLVED as written, but see Z3-01.** The harvest itself is
  now correctly specified; the missing half is payload restatement, not harvesting.
- **R2-MINOR-6 (hypertime foreign-store fabrication) — RESOLVED.** Track 1D item 3 (lines
  287–294) mandates `segmentedOps().indexOf(mv)` membership or `none`/`HypertimeError`; mirrored
  in Track 4E item 3 (line 812) and the §7.1 hypertime row (lines 916–917).

______________________________________________________________________

## 2. Topological Verification of the New Claims (Passed Checks)

The new substrate claims were audited against the live tree before the findings:

- **`d.height` as a third rank is 2-degree legal.** Each key cell gets `+d.height →` a private
  `Int64` scalar leaf: `deg+(d.height) ≤ 1` on the key cell, `deg-(d.height) ≤ 1` on the scalar,
  no outgoing links on the scalar — identical shape to `+d.values → valueCell`. The scalar is
  *data*, not a position: its `Int64` (subtree height) promotes verbatim and needs no
  restatement. `promote()`'s discovery walk traverses every dimension except `d.lineage` and
  (unless `wholeSpace`) `d.dims` (`arena_manifold.cpp:1844–1865`), so `d.height` scalars,
  `d.mesh.relocation` markers, `d.left`/`d.right` children, and `+d.step` rank members are all
  discovered — no link stripping.
- **AVL rotations preserve the specified invariants.** BST rotations preserve in-order by
  definition, so the `+d.step` rank (`mapRoot +d.step → min-key → …`, spliced at
  `vortex_stdlib.cpp:3771–3811`) is genuinely rotation-invariant; `mapRoot +d.grab →` subtree
  root is the only anchor edge a rotation can move, exactly as the plan states (line 98–101,
  252–253). Parent walk-up is available: a node's uplink is `-d.left`, `-d.right`, or `-d.grab`
  (root → `mapRoot`) — see MINOR-2 for the omitted `-d.grab` case.
- **`Opt<T>` functor-term encoding matches landed discipline.** `none` = nullary `"none"` text
  cell and `some(v)` = unary `"some"` with `+d.step → v` is exactly `marshalTerm`'s shape
  (`decls.cpp:362–368, 442–449`: `makeCell(name)` + `rankTail(step)` args) and the equality
  `beliefTermEquals` already assumes (`meta.cpp:937–953`, children via `rankAfter(step)`;
  the flat-marshal caveat at `meta.cpp:1018–1022` does not affect arity-0/1 terms). `none`/`Some`
  are already checker constructors (`checker.cpp:25–28, 1971–1973, 2591–2610`).
- **`#MAP_GET` can return a term cell through the existing channel.** Opcode handlers return
  `std::vector<CellValue>`; cell references already cross as `int64` indices (`#MAP_CREATE`
  returns `int64(createMap())`, `vortex_stdlib.cpp:3072`; `mapRoot` args decode via `toInt64`,
  `:2859`). Returning `int64(noneCell)`/`int64(someCell)` is the established convention —
  intra-arena, consistent with Invariant 3.
- **Stdlib image graft respects clone-master/instance rules.** `graftImage`
  (`vortex_stdlib.cpp:1856–2125`) clones image cells into fresh arena cells, resolves every `d.*`
  edge dim by name via `graftDimension` (`:1917–1950`), replays edges pos-side only under strict
  ownership checks (`preExisting`/`mergedModules`/`registryDims`, `rankContains` guard
  `:1996–2035`), and translates every ref-valued `Int64`/`OpHandle`/record-member payload
  image→arena through the clone map (`:2039–2118`) — the graft-time equivalent of restatement,
  honoring the R7 `CellRef = MakeCell`-index convention. The image store opens read-only
  (`stdlib_image.cpp:428–437`); no disk writes — Invariant 1 and 5 hold. Track 1E's
  manifest-completeness residual correctly targets the real gap: `rebindInstance` probes
  `d.params` with `findDimension` (no mint) and refuses at `:2133–2135`.
- **Spawn-image topology is sound.** `spawn image` promotes in-arena, exchanges only
  `MicroVersion` across actors, and each actor rebuilds its own `Manifold` — 2-degree is
  per-arena and cannot be violated by the exchange. The enumerated P16 restatement
  (`lineage.cpp:85–186`) is the correct machinery — modulo the seam noted in MINOR-4.
- **No new sentinels or foreign serialization.** `Opt.none` is a real cell, not a reserved
  value; `std::optional` remains the C++ boundary; `MicroVersion`'s `"@…"` string cell is a
  *name* (consistent with `MicroversionId` being a segment path), now protected by key-type
  rejection and parse-then-`operator<=>` comparison.

______________________________________________________________________

## 3. New Findings

### 1. (§2.3 items 5–6, §2.2 item 3, §7.1) `CellRef` key persistence is still incomplete —
discrimination and restatement gaps

**Problem:** The R2 fix specifies `refCell()` marks plus `harvestRelocationTargets`, but three
gaps keep `CellRef` keys — and cell-typed values — from actually surviving `promote`:

**(a) No `CellRef`/`Int` discrimination at the `std:map` boundary.** `CellValue` is
`variant<string, double, int64_t, bool>` (`vortex_core.hpp:30`) — no `CellRef` alternative.
`mapSet`/`#MAP_SET` receives every non-`Str` key as a bare `int64`; a `CellRef`-typed key and an
`Int`-typed key are indistinguishable (`vortex_stdlib.cpp:3074–3082, 3716–3725, 3756–3765,
3787–3796` mint `makeScalarCell` for all of them). The plan never says how `mapSet` learns a key
is `CellRef`-typed — a `CellValue` alternative, a dedicated op/signature, or an explicit tag —
so "`CellRef` keys mint via `refCell()`" is unimplementable as written. Keys would keep minting
as bare scalar `Int64`, the exact R2-MAJOR-2 defect. (An `isEphemeral && contains` heuristic
misclassifies legitimate `Int` keys ≥ 2³¹.)

**(b) Harvest promotes referents; nothing restates the payload.** `harvestRelocationTargets`
(`relocation_marks.hpp:106–114`) only appends *referents* to `extraRoots`. The marked key cell
itself is reachable through the map graph and promotes with its `Int64` bits **verbatim** —
scalar bits promote cannot read (`lineage.cpp:257–262`). Post-reload the key names a dead
*ephemeral* index: `ephemeralBit = 0x8000'0000` (`manifold.hpp:154–158`) guarantees an ephemeral
position can never equal a persistent op-index `CellRef`, so `compareCellValues` misses
deterministically — "`CellRef` keys survive `promote`" (§7.1, line 897) fails on reload. The
canonical restate exists twice — `restateRefSlots`'s `markedRelocationSlots` sweep
(`lineage.cpp:130–188`, especially 184–186) and `exportImageToStore`'s twin-map + `setValue`
pass (`vortex_stdlib.cpp:6764–6857`) — and `zzPromote` (`:7268–7300`) holds `promoted` in hand,
yet the Track 1B residual specifies only the harvest, not the restate.

**(c) Cell-typed values share the hole, unmarked.** `map[k] := v` with a compound `v` crosses
`std:map:set` as a bare `int64` index stored inside `valueCell`
(`vortex_stdlib.cpp:3926–3928`) — no relocation mark, no restate — dangling identically. Track
3E restricts only `K`; `V` is unconstrained.

**Fix:** Specify (a) a discrimination mechanism (`CellValue` gains a `CellRef` alternative, or
`std:map` gains cellref-keyed variants); (b) a marked-slot restate sweep in the Track 1B
residual using `promoted->arena`/`promoted->cells` + `boundStore_->setValue` (the
`exportImageToStore:6846–6857` precedent) — or explicitly scope `CellRef` keys *and* cell-valued
entries to contexts where P16 restatement runs (spawn image, Track 4D) with checker rejection
elsewhere; (c) extend `refCell` marking to cell-valued entries or restrict `V` to scalar types.

### 2. (§3.1 item 3, §4.1 item 3, §5.3) `Some(v)` `+d.step → v` aliases mutable map storage;
the encoding's fan-in precondition is undocumented

**Problem:** Two gaps in the specified `Opt<T>` encoding:

**(a) Snapshot semantics unspecified — `map.get` can return a live reference.** The natural
implementation links `some +d.step →` the map's *stored* `valueCell` (`keyCell +d.values →
valueCell`, minted per set at `vortex_stdlib.cpp:3926–3928`). `mapSet` on an existing key mutates
that cell **in place** (`writeValue(*valCell, 0, …)`, `:3741–3748`). An outstanding
`some → valueCell` then observes the overwrite:

```text
opt = map.get("k")     // some → cellX ("a")
map["k"] := "b"        // writeValue(cellX, "b") — same cell
opt?                   // yields "b", not "a"
```

`map.get`'s "safe lookup" (P37's charter) returns a mutable alias into map storage — silently
wrong under ordinary use. Specify that the `some` child is a fresh snapshot cell (copy of the
stored value), or document aliasing as intended semantics.

**(b) Fan-in precondition undocumented.** `ArenaManifold::link` does not refuse a second
`-d.step` occupant — it **displaces** (`arena_manifold.cpp:1405–1435`): linking
`some +d.step → v` where `v` already has a rank predecessor silently severs `pred +d.step → v`,
amputating `v`'s rank (`head → … → pred` dead-ends; `v → …` unreachable). The encoding is safe
today only because map `valueCell`s have a free `-d.step`; the plan should state the precondition
(`v` must be a dedicated value cell, not a rank member) or route the child link through a
dedicated dimension / fresh proxy cell.

______________________________________________________________________

## 4. Minor Findings

1. **`none`/`Some` producer coverage and minting policy.** `ExprKind::None` currently lowers to
   an *empty* cell (`decls.cpp:2269–2270`, `break` — nothing written to the holder); under the
   new encoding the `none` literal and `Some(v)` constructor expressions must mint the same
   term cells `#MAP_GET` returns, or `x = none` and `map.get(miss)` diverge under the
   discriminator. Specify fresh-cell-per-construction (recommended — a shared singleton is
   mutable via `zzSetText`/`zzSetValue`) vs canonical interning; note head text `"none"`/`"some"`
   is forgeable through `zzMakeCell`+`zzSetText` — acceptable under the typed discipline, worth
   one sentence.
2. **AVL walk-up omits the root's uplink.** "Parent backlinks already exist via `-d.left`/
   `-d.right`" (line 250) misses the BST root's parent: `-d.grab → mapRoot`. Walk-up must test
   `-d.left`, `-d.right`, and `-d.grab` (or carry the parent during descent). Also state the
   height-update mechanism: `writeValue` on the stable `+d.height` scalar (preferred — zero link
   churn, promotes as data) vs remint-and-relink, and whether `consumeWork` covers the value
   writes, not only link ops.
3. **`#MAP_GET` return-channel convention.** Returning the `none`/`some` term cell crosses
   `VortexStdLib::call`'s `CellValue` boundary as `int64(cellRef)` — the `#MAP_CREATE` /
   `mapRoot` convention (`vortex_stdlib.cpp:3072, 2859`). State it explicitly so Track 4C
   lowering dereferences the index as a cell, not an integer; confirm `consumeWork` covers the
   per-miss term-cell mint.
4. **Spawn-image promote/restate seam.** Track 4D says "promote … via `std:zigzag:promote`" then
   enumerates P16 restatement — but `zzPromote` returns only `version.str()` and discards
   `Promoted`, the twin map `restateRefSlots` requires (`lineage.cpp:130–135`). Specify that the
   spawn path calls `zigzag::promote` natively (retaining `Promoted`) or that `zzPromote`
   exposes the mapping — otherwise the enumerated restatement cannot run and image graphs
   carrying marked slots (intention `goal`/`plan`/`owner` refs, `meta.cpp:1438–1444`) spawn with
   dead references.
5. **Track 1E manifest completeness — registry vs edge coverage.** `graftImage` mints dims
   lazily per `d.*` edge (`graftDimension`, `vortex_stdlib.cpp:1917–1950`); dim names registered
   in the image's `d.dims` rank but referenced by no grafted edge are not filed into the arena's
   registry. `openStdlibImage` already collects `dimensionNames` (`stdlib_image.cpp:496–504`) —
   state whether "complete dimension manifest" means registry-complete or edge-complete, since
   `rebindInstance` probes dims (`d.params`) that only signature-record edges reference.

______________________________________________________________________

## 5. Verdict

The Round 3 revisions are substantially sound: the re-baseline is honest, AVL-on-`d.height`
verifies as a clean third rank with genuinely rotation-invariant `+d.step`, the `Opt<T>`
functor-term encoding matches landed term discipline, key-type narrowing is correct, and the
stdlib-image graft machinery already honors clone/instance and ref-translation rules. However,
the `CellRef`-key persistence story remains half-specified — no boundary discrimination, no
payload restatement, and an unmarked cell-valued-entry hole — and the `Some(v)` encoding ships
without snapshot semantics or a stated fan-in precondition. Both are spec gaps with clear
fixes, not design errors.

```text
VERDICT: REVISE
BLOCKING: 0
MAJOR: 2 (Z3-01 CellRef-key persistence incomplete; Z3-02 Opt encoding aliasing/precondition)
MINOR: 5 (producer coverage, AVL uplink, return channel, spawn/restate seam, manifest scope)
```
