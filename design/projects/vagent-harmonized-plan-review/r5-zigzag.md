# Round 5 critique: Xanadu / ZigZag Purist

**Review Target**: `design/vagent-harmonization-and-missing-features-implementation-plan.md`
(governs P26–P38)\
**Companion**: `design/vagent-metacircular-missing-features.md` §8 (P37)\
**Paths**: all paths repo-root-relative; code citations verified against the worktree
(`checker.cpp:694–699, 753–773, 2496–2529, 3470–3483`; `vortex_stdlib.cpp:99–139,
3070–3111, 3677–3856, 3926–3930, 6764–6857, 7224–7300, 7429–7497`;
`relocation_marks.hpp:43–114`; `lineage.cpp:129–188, 255–296`;
`foreign_op_handle.hpp:24–25`; `vortex_core.hpp:30, 58–59`; `manifold.hpp:154–157`;
`arena_manifold.hpp:300–310, 956`).
**Tally**: 0 BLOCKING, 1 MAJOR, 5 MINOR.

______________________________________________________________________

## 1. Round 4 Finding Dispositions

- **Z4-01 (`CellRef` keys unproducible + boundary trigger unnamed) — PARTLY.** All
  three facets are now *specified*, and two are verified sound against live code
  (§2). Facet (c) — cell-valued `V` — is only half-fixed: compound values are
  rejected, but `CellRef` itself is admitted to `V` with no specified mark channel.
  Carried forward as **Z5-01 (MAJOR)**.
- **R4 MINORs**: MINOR-3 ("refCell marks on the referent" phrasing) RESOLVED — the
  new text says ops "mint key cells via `refCell()` directly"
  (`relocation_marks.hpp:80–86` mints the marked slot that *is* the stored key
  cell). MINOR-2 (sweep-home pinning) PARTLY — Track 1B item 3 pins
  `relocation_marks.hpp`, but the P37 register row keeps the "or zigzag helper"
  hedge and the factor-out caveat is unstated (see MINOR-4). MINOR-1 (`Opt<Cell>`
  unwrap), MINOR-4 (`#MAP_GET`/`*_ref` return channel), MINOR-5 (AVL `-d.grab`
  uplink — plan lines 285–288 unchanged) CARRIED.

______________________________________________________________________

## 2. Purist Verification of the Fixes (Passed Checks)

The new spec was audited against the live tree before the findings:

- **Facet (1) — `CellRef` as a real type: specified correctly.** The plan now
  names all three gaps precisely and they verify: `"CellRef"` is indeed a dead
  allowlist string (`checker.cpp:2520–2526` — the only occurrence in the checker);
  `validateType`'s `scalars` whitelist (`checker.cpp:754–757`) contains `"Cell"`
  but not `"CellRef"`, so `x: CellRef` fails "unknown type"; and `subtype`
  (`checker.cpp:694–699`) is name-equality plus `Event` inheritance only, so
  `Cell`/`CellRef` cannot unify today. The prescribed fix — whitelist entry,
  `CellRef <: Cell`, constructor-surface production — is the right shape (see
  MINOR-2 for the reachability caveat).
- **`CellRef <: Cell` with no implicit narrowing is the correct lattice shape.**
  `compatible` falls through to `subtype` on name mismatch (`checker.cpp:739`), so
  one `subtype("CellRef","Cell")` arm gives widening-only subsumption: `Cell`
  parameters accept `CellRef` arguments, `Cell` never narrows. That is exactly
  the discipline a phantom-ish refinement type wants — a `CellRef` is a `Cell`
  with a provenance promise (constructor-minted, usable as a stable reference),
  and the promise must not be forgeable by widening. Sound.
- **Facet (2) — type-directed `*_ref` emission is honest; no discriminator is
  smuggled into payload bits.** This was the defect class Z4 flagged, and the fix
  avoids it cleanly: the *static type* `K` selects a different operation
  (`std:map:set_ref`/`get_ref`/`has_ref`/`keys_ref`), and the operation uses the
  designed channel — `refCell` (`relocation_marks.hpp:80–86`) mints
  `makeScalarCell(int64(referent))` and marks *that slot* via
  `markCellRelocation`, a `+d.mesh.relocation → "cell"` edge
  (`foreign_op_handle.hpp:24–25`). `relocationTarget`'s contract — "Integer shape
  alone does not declare a reference" (`relocation_marks.hpp:43–44`) — is
  preserved: nothing inspects payload bits; the mark *link* is the discriminator.
  The `int64`-index crossing at the `VortexStdLib::call` boundary is the
  established `#MAP_CREATE`/`mapRoot` decode idiom (`:3072`, `:3075–3076`), not a
  new sentinel. Rejecting the `CellValue` `CellRef` variant is correct — wider
  blast radius (`variant` is shared by every `std:*` consumer) for no benefit once
  lowering is type-directed.
- **`*_ref` op selection is forced, not optional.** `CellValue` is
  `variant<string, double, int64_t, bool>` (`vortex_core.hpp:30`) — verified, no
  `CellRef` alternative. `#MAP_SET` receives `args[1]`/`args[2]` as `CellValue`
  (`:3074–3082`) and `mapSet` mints `makeScalarCell` for every non-`Str` key via
  `std::visit` (`:3716–3725`, `:3756–3765`, `:3787–3796`) — a cell-typed key
  arrives as `CellValue(int64(cellIndex))`, bit-identical to an `Int` key.
  Runtime discrimination is impossible without payload inspection; only the
  checker's `K` can direct the mint. The spec names the trigger correctly.
- **Facet (3) partial — the `K` narrowing and `V` restriction are coherent for
  scalars.** Canonical `K ∈ {Str, Int, Bool, CellRef}`: `Bool` orders correctly
  under `compareCellValues` (`:133–137`); `MicroVersion`/`Cell` rejection is
  justified (`MicroversionId` is a segment path — `@2a10` sorts before `@2a4`
  lexicographically, inverting OSMIC names; generic `Cell` has no provenance
  promise). The landed allowlist (`checker.cpp:2520–2526`) is indeed wider than
  spec. `valueCell` (`:3926–3930`) does write unmarked via `writeValue`, and
  `ephemeralBit` (`manifold.hpp:154–157`) does make stale payloads miss — the
  plan's causal chain is accurate.
- **P16 sweep machinery verified.** `zzPromote` (`:7267–7300`) holds `promoted`
  in hand, chases only `root`'s single `+d.mesh.relocation` POS link — which
  yields the *marker* cell, not the referent (`relocationTarget`,
  `relocation_marks.hpp:45–64`) — and returns only `version.str()`, discarding
  the twin map (`Promoted{version, cells, arena}`, `arena_manifold.hpp:306–310`).
  `exportImageToStore`'s twin-map + `setValue` restate (`:6764–6799`,
  `:6846–6857`) and `restateRefSlots`' marked-slot sweep (`lineage.cpp:153–167`,
  `:184–186`) are real and correctly cited; `harvestRelocationTargets`
  (`relocation_marks.hpp:106–114`) is already used arena-wide by
  `seedProgramImage` (`lineage.cpp:264–265`). Both consumers include the header
  (`vortex_stdlib.cpp:24`, `lineage.cpp:16`) — layering is clean (see MINOR-4 for
  the factor-out caveat).

______________________________________________________________________

## 3. New Findings

### 1. (§2.3 item 5, fourth bullet; §7.1 map row; §8 P37 row)
`V = CellRef` is admitted with no specified mark channel — the `valueCell` defect
the bullet cites survives for the one cell-value type it keeps

**Problem:** The V bullet reads: "`valueCell` writes cell-typed values unmarked,
and 'same sweep covers them' presumes marks nothing mints. Specify `V ∈ {Str,
Int, Bool, CellRef}` mirroring `K` (compound cell values rejected…)". The
restriction removes *compound* cell values (`Cell`, records, lists) — but
`CellRef` is itself a cell-typed value: it is an ephemeral arena index crossing
as `CellValue(int64)`, exactly the payload shape that goes stale on promote. The
bullet's own rationale therefore applies to a member of the admitted set.

Concretely, against the specified lowering:

- `Map<Str, CellRef>` — `K ≠ CellRef`, so Track 4C emits plain `std:map:set`
  (plan line 875). `mapSet` calls `valueCell(val)` (`:3747`, `:3767`, `:3798` →
  `:3926–3930`), which `writeValue`s the `int64` unmarked. No `*_ref` op is ever
  emitted — the type-directed dispatch is keyed on `K` only — so the value slot
  is never `refCell`-minted, `harvestRelocationTargets` never sees its referent,
  and the P16 restate sweep (which covers only *marked* slots,
  `relocation_marks.hpp:90–103`, `lineage.cpp:186`) skips it. After promote +
  reload the payload names a dead ephemeral index: deterministic miss — the
  precise failure the bullet exists to prevent.
- `Map<CellRef, CellRef>` — `set_ref` "mints **key** cells via `refCell()`
  directly" (plan lines 262–264). The value position is unspecified: `set_ref`'s
  `CellValue` val argument cannot express "this int64 is a cellref" (the same
  discrimination gap, one position over), and no `*_vref`/`*_ref_ref` variant or
  value-kind argument is named. An implementer following the letter of the spec
  writes the value unmarked.

Direct-linked values (`+d.values → referent`) are not a fallback: `link`
*displaces* per-dimension (`arena_manifold.cpp:1405–1435`, the fan-in precedent
at plan lines 603–606), so a shared referent would lose its `-d.values`
reciprocal and corrupt sibling entries — which is exactly why `refCell` mints a
fresh marked slot per reference instead of linking the referent.

**Fix:** Either extend the type-directed emission to the value position — the
`*_ref` family discriminates on `(K, V)` cellref-ness (e.g. `set_ref` vs a
value-ref variant, or an explicit op-selected kind), minting `refCell` slots on
`+d.values` when `V = CellRef` — or drop `CellRef` from `V` for Phase 1
(`V ∈ {Str, Int, Bool}`), revisiting with map deletion as the text already
provides. Admitting the type while leaving its persistence channel unnamed
reproduces Z4-01(c) verbatim.

______________________________________________________________________

## 4. Minor Findings

1. **Track 4C item 5 is stale relative to the new spec** (plan line 875): "For
   `map[key] := val`, lower to `std:map:set(map, key, val)`" — no `*_ref`
   dispatch, and `Map { … }` literals (`ExprKind::Map`) plus `for (k, v) in map`
   iteration over `CellRef` keys are likewise unspecified (does iteration decode
   key slots via `relocationTarget`, or does it emit `keys_ref`?). The
   type-directed rule lives only in Track 1C; the track that owns the lowering
   contradicts it by omission.
2. **`CellRef` producibility needs its checker surface named.** "Production is
   the `std:zigzag` constructor surface" is correct in intent, but
   `std:zigzag`/`std:map`/`std:io`/`std:env` have *no* presence in the vagent
   checker — the supported-import gate admits only `std:agent`/`std:goal`/
   `std:meta` (`checker.cpp:3474–3476`) and `functionType` has no `std:zigzag`
   rows (the `std:hypertime` qualified-call table at `:1042–1081` is the
   precedent to copy). Until `make_cell`/`resolve_dim` yield `CellRef`-typed
   results, the admitted key type is still unproducible in source. Two
   corollaries the plan should state: `spawn image` *returns* `ActorPid`
   (Track 4D item 1) — the `CellRef` is its input, so "spawn image results yield
   `CellRef`-typed values" (plan lines 255–256) mislabels the direction; and
   with no implicit narrowing, `Cell`-typed `std:meta` results (`agent_cell`,
   `program`, `clauses_of`) can *never* seed a `CellRef` — the constructor
   surface is the sole producer and must actually be wired.
3. **`V`'s exclusion of `Float` is gratuitous.** `CellValue` has a `double`
   alternative (`vortex_core.hpp:30`) and `writeValue`/`valueCell` already store
   it; ordering concerns that justify `Float`-less `K` do not apply to `V`.
   "Mirroring `K`" sweeps in a restriction the persistence machinery does not
   require — harmless for Phase 1, but say it is deliberate or admit `Float`.
4. **Pin the sweep as the *generic marked-slot* tail, not `restateRefSlots`
   verbatim.** `restateRefSlots` (`lineage.cpp:129–188`) early-returns at
   `:149–152` when the vagent-emitter dims (`d.refs`/`d.recipe`/`d.ref`/`d.refFor`)
   are absent — before reaching the `markedRelocationSlots` sweep at `:186` — so
   copying it into `zzPromote` would skip marked slots entirely in non-vagent
   arenas. Factor the twin-map + `relocationTarget` + `setValue` tail into
   `relocation_marks.hpp` (which the P37 row's "or zigzag helper" hedge should
   drop — Track 1B item 3 already pins the home), and specify that
   `repointCurrentVersion` runs *after* the restates: `zzPromote` currently
   repoints to `promoted->version` (`:7298`), but appended `setValue`s move the
   head (`exportImageToStore` verifies this at `:6852–6857`).
5. **(carried) AVL walk-up still omits `-d.grab`.** Plan lines 285–288 are
   unchanged: "parent backlinks already exist via `-d.left`/`-d.right`" misses
   the BST root's uplink (`-d.grab → mapRoot`), and `consumeWork` must cover
   `d.height` scalar `writeValue`s, not only link ops.

______________________________________________________________________

## 5. Verdict

The R5 revision gets the hard parts right: `CellRef` is now a real, validatable
type with a sound one-way lattice (`CellRef <: Cell`, no narrowing), the
boundary discrimination is honestly type-directed — the mark *link*, not payload
bits, remains the discriminator, exactly the discipline `relocationTarget`'s
contract demands — and the rejected `CellValue` variant would indeed have been
wider blast radius for nothing. But the `V` bullet reproduces the defect it cites:
`CellRef` values are admitted for every `K`, `Map<Str, CellRef>` never reaches a
`*_ref` op, and no channel mints the value-side mark — so an admitted map type
still writes unmarked ephemeral payloads that die on promote. One focused
revision — extend type-directed emission to `V` or drop `CellRef` from `V`
Phase 1 — closes it; the MINORs are precision pins, not design changes.

```text
VERDICT: REVISE
BLOCKING: 0
MAJOR: 1 (Z5-01 V=CellRef admitted without a specified mark channel —
       valueCell defect survives for the kept cell-value type; fix by
       (K,V)-directed *_ref emission or V={Str,Int,Bool} Phase 1)
MINOR: 5 (Track 4C lowering text stale vs *_ref dispatch; std:zigzag
       checker-surface/producibility wiring + spawn-image phrasing;
       gratuitous Float exclusion from V; sweep must be the generic
       marked-slot tail + post-restate repoint; carried AVL -d.grab)
```
