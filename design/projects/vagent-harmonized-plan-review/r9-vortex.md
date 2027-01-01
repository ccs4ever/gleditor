# Round 9 critique: Vortex & Spool-Mesh Expert (P39 delta)

**Reviewer**: Vortex & Spool-Mesh Expert (`vortex`), Round 9\
**Target Document**: `design/vagent-harmonization-and-missing-features-implementation-plan.md`\
**Companion**: `design/vagent-metacircular-missing-features.md` (P39 register row, `:1012`)\
**Baseline**: `design/projects/vagent-harmonized-plan-review/r8-disposition.md`

**Paths note**: every file reference below is relative to the repository root
(`/data/git/gleditor-restore/.worktrees/metacircular-compiler`). The plan file was revised during
this review (1283→1371 lines, uncommitted); all citations are against the current working-tree text.

**Scope of this round**: the P39 "Full-Range Map Values" delta only — value-slot encoding (scalar
`CellValue` vs marked cell index per emit channel), the deep-marks discipline across payload write
paths, nested-structure self-healing, promote/publish consumer coverage, session-scope, deferred
categories, and the `isEphemeral` gate. Vortex execution semantics, trail/backtracking, handle
relocation, and MeshActorRuntime invariants only.

**Codebase Anchors Cross-Checked (live tree)**:

- `apps/common/xanadu/vagent/lineage.cpp` — `restateRefSlots` (`:129–188`; dims early-return
  `:149–152`, `restate` lambda `:153–167` with persistent-slot identity `twinOf` `:136–140`,
  marked-slot tail `:186`), `seedProgramImage` (`harvestRelocationTargets`→`extraRoots` `:264–265`),
  `regenesisCycle` durable harvest (`:441–467`; `!isEphemeral(slot)` filter `:457`,
  `d.ref`/`d.refFor` recipe filter `:454–462`, target-ephemerality `:466`), `commitStateSide` policy
  (`:473–475`), `promote` call (`:476–477`), restate calls (`:483–486`)
- `apps/common/xanadu/relocation_marks.hpp` — `relocationTarget` (`:45–64`),
  `markCellRelocation`/`refCell` (`:66–86`), `markedRelocationSlots` (`:89–103`),
  `harvestRelocationTargets` (target-keyed `isEphemeral` gate `:106–114`)
- `apps/common/xanadu/vortex/vortex_stdlib.cpp` — `#MAP_SET` dispatch (`:3074–3082`, 3-arg),
  `mapSet` four value/keyCell payload sites (root-insert `:3726–3727`, update
  `writeValue`/fresh-link `:3742–3748`, left-insert `:3766–3767`, right-insert `:3797–3798`),
  `zzSetValue`→`writeValue` (`:7243–7248`), `zzPromote` (`:7267–7300`; `extraRoots` `:7272–7285`,
  budget `:7287–7290`, `promote` `:7292–7294`, nullopt `:7295–7297`, repoint `:7298`),
  `exportImageToStore` marked scan (`:6689–6713`), OpHandle coverage sweep (`:6714–6722`),
  owned-edge ephemeral requirement (`:6724–6751`, `:6742`), `wholeSpace` budget (`:6754–6757`),
  `mapped` ephemeral-only (`:6764–6774`), `addRestate`/`markedInt64` restate (`:6784–6804`),
  `compareCellValues` (`:105–110`), `buildMapModule` (`:7428–7452`)
- `apps/common/xanadu/vortex/vortex_core.{hpp,cpp}` — `CellValue` (`hpp:30`), payload-write API
  `writeValue`/`newCell`/`splice`/`insert`/`append` (`cpp:201–304`), `mintNamedDimension`
  trailed-only (`:19–30`), `findDimension`/`mintDimension`/`findOrMintDimension` (`:77–103`)
- `apps/common/xanadu/vortex/vortex_vm.cpp` — `OpcodeKind::Value` write arm (`:1577–1604`),
  `OpcodeKind::FieldSet` (`:895–925`, `writeValue` `:917`), choice-point mark/`release`/`discard`
  plumbing (`pushChoicePoint`/`backtrack`/`cut`)
- `apps/common/xanadu/zigzag/arena_manifold.{hpp,cpp}` — `ShadowCommit`/`commitStateSide`
  (`hpp:232–282`; `Values` is the deferred stage `:238`), `PromotionBudget::maxOps` default 65536
  reachable-cell bound (`hpp:285`), `commitShadowed` consulted only for persistent shadowed cells
  (`cpp:2178–2211` — value/content restatement is *not* emitted under `Clears`-only policy),
  `ensureDimension` `arenaDims_` untrailed map (`cpp:136–147`), promote BFS all-dims pos+neg
  (`:1844–1866`), `promote` returns `std::nullopt` on budget/graph refusal
- `apps/common/xanadu/vagent/executor.cpp` — `storeVar` `var.slot` write + stale-mark unlink
  (`:625–654`, clear `:631–639`), `storeVarRef` mark mint (`:662–686`, `linked()` guard `:677–680`),
  `refTypedResult` scalar exclusions (`:695–709`, `:706–708`)
- `apps/common/xanadu/vagent/compiler.cpp` — `scalarType` 7 cases (`:45–57`),
  `ExprKind::Unit`→`cells_->unit` (`:1653–1654`; `cells_->unit = temporary()`
  `:2184–2185`/`:2215–2216`), Unit binding check `std::string` empty (`:381–383`),
  `ExprKind::Record`→`int64(recordCell)` payload (`:1826–1833`), `preflight` `default:` refusal
  (`:1250–1252`)
- `apps/common/xanadu/vagent/meta.cpp` — `setValues`/`setVar` link-encoded `+d.values` writes
  (`:3028–3044`)
- `apps/common/xanadu/vagent/marshal.hpp` — `marshalTermExpr` static literal marshal, link-encoded
  children (`:49–113`)
- `apps/common/xanadu/vortex/mesh_value.cpp` — `publishValueImpl` `promote` with default-empty
  `extraRoots`, no restatement (`:169–170`); `publication.cpp` `sealLocalSpool` (`:586`, `:689`);
  `p16.cpp` `+d.refs`-chain inventory (`:156–196`)
- `apps/common/xanadu/foreign_op_handle.cpp` — `isCellRelocationHandle` `OpHandle`-kind gate
  (`:109–117`)
- `apps/common/xanadu/zigzag/manifold.hpp` — `ephemeralBit`/`isEphemeral` (`:154–158`)

Tally: 0 BLOCKING, 1 MAJOR, 3 MINOR.

______________________________________________________________________

## Verification of the four assigned questions

### 1. Marks minted inside a VM choice/backtracking branch — trailed and undone? **YES, clean**

Every mark-minting write routes through trailed arena mutation:

- `markCellRelocation` resolves `d.mesh.relocation` via `core.findOrMintDimension` → `findDimension`
  (d.dims rank scan) → `mintDimension` → `mintNamedDimension` (`vortex_core.cpp:77–103`, `:19–30`),
  which mints the dim cell and links it onto the `d.dims` rank — both trailed arena ops. It never
  touches `ArenaManifold::arenaDims_`, the untrailed `unordered_map` that `ensureDimension` writes
  (`arena_manifold.cpp:136–147`) and that `meta.cpp`'s `resolveDimension` refuses to mint under live
  marks for exactly this desync reason. Re-mint after rollback is idempotent: the rank scan finds
  nothing, `mintNamedDimension` re-mints.
- The marker link and payload writes go through `arena.link`/`writeValue`, which trail via
  `setOneSide`/`trail`; `pushChoicePoint` records `arena.mark()`, `backtrack`→`release(cp.mark)`
  restores trailed headers and truncates post-mark allocations (marker cells, payload cells minted
  in-branch all die), `cut`→`discard` commits them — correct choice semantics.
- `linked()`-guard minting (`executor.cpp:677–680` idiom) means a re-mark in a later branch is a
  fresh link on an existing cell — trailed like any link mutation.

No finding. The one caveat worth stating in the plan: mark minting must keep routing through
`markCellRelocation`/`refCell` (plan `:343–345` already says "consolidate, don't add a fourth") — a
hand-rolled mint that bypassed `ArenaManifold::link`/`setValueBits` would escape the trail.

### 2. `promote`'s `maxOps` budget vs deep compound values — surfaced, not silent **YES**

`PromotionBudget::maxOps` is a reachable-cell bound (default 65536, `arena_manifold.hpp:285`); the
BFS counts every discovered cell including `extraRoots` seeds and cyclic handles, so a deep compound
`V` counts its whole subgraph — the bound is honest, not payload-size-based. Every consumer surfaces
failure: `zzPromote` returns `nullopt`→`ZigzagError` (`vortex_stdlib.cpp:7295–7297`),
`publishValueImpl` refuses `"promotion refused"` (`mesh_value.cpp:171–172`), `regenesisCycle`
returns `unexpected` naming over-budget (`lineage.cpp:478–481`), `exportImageToStore` sets
`maxOps = cellCount()` (`vortex_stdlib.cpp:6755`). Callers needing deeper values raise the budget;
nothing silently truncates. No finding.

### 3. Marks on non-map payload slots — harvested/restated by P16? **PARTIALLY — see MAJOR-1**

The *scanner* is already dimension- and role-agnostic: `markedRelocationSlots` iterates every arena
cell and matches the exact `d.mesh.relocation`→`"cell"` marker (`relocation_marks.hpp:89–103`) — map
`valueCell`s, `marshalTermExpr` leaves, `FieldSet` members, `var.slot` holders, and pending
`List`/`Opt`/`Tuple` payloads are all found identically. The *restater* is likewise slot-agnostic:
`restateRefSlots`'s marked-slot tail (`lineage.cpp:186`) calls `restate` on every marked slot, and
`restate` (`:153–167`) writes `setValue` on `twinOf(slot)` — which is the identity for persistent
slots (`:136–140`), so persistent marked slots commit durably *if* a twin exists for their target.

The gap is on the *harvest* side, and only in `regenesisCycle`: its hand-rolled marked-slot loop
adds the target to `durable` extraRoots only when `isEphemeral(slot)` (`lineage.cpp:457`) — a filter
`harvestRelocationTargets` does not have (it gates on target ephemerality only,
`relocation_marks.hpp:111`). For a persistent marked slot holding an ephemeral payload-only referent
— the routine post-first-`promote` map update or meta payload write under P39 — the target never
promotes, `restate` finds `twinOf(target)==noCell` and skips, and the fold keeps the stale payload.
Because `commitStateSide` grants `Clears` but never `Values` to state-side shadows
(`lineage.cpp:473–475`, `arena_manifold.cpp:2178–2211`), the restate `setValue` is the *only*
durable channel for a rewritten payload — disabling it for persistent slots silently reverts exactly
the writes the marks exist to save. Details in MAJOR-1.

### 4. `isEphemeral` gate for all cell-backed types — **holds; locus unspecified (MINOR-2)**

- `()`/`Unit`: `ExprKind::Unit` copies `cells_->unit`, a per-emission `temporary()` whose rendered
  payload is `""` — the binding check requires `std::string` empty (`compiler.cpp:381–383`), and
  `refTypedResult` classifies `"()"`/`Duration`/`Time` with the plain scalars
  (`executor.cpp:706–708`). Scalar channel → stores plain. The plan's `:291–293` claim is exact.
- Compile-time marshaled records: `ExprKind::Record` lowers to `CellValue{int64(recordCell)}`
  (`compiler.cpp:1826–1833`) — a payload cell index, cell-index channel → marked. The referent is a
  compile-arena mint; whether it is ephemeral at store time is exactly what the `isEphemeral` gate
  decides — the plan states the invariant (`:424–426`) correctly.
- `MicroVersion`: persistent referents need no marks; scalar-channel encodings store plain
  (`:383–384`) — consistent with `isEphemeral` checking the high bit (`manifold.hpp:154–158`).
- Deferred `Agent`/`Space`/`Intention`/`Timer`/`Event` + return-type-only `Result` (`:378–384`,
  `:1367–1371`) — matches `validateType`'s scalar set (`checker.cpp:753–773`) and the `Event`
  builtin-vs-user-decl disambiguation (`:380–381`) is now explicit.

The residual is *where* the gate is enforced — see MINOR-2.

______________________________________________________________________

## Findings

### MAJOR-1 — `regenesisCycle`'s harvest drops persistent marked slots the plan never reconciles

**Problem:** The consumer-coverage bullet (plan `:365–377`) correctly identifies that the deep-marks
invariant fails unless *every* promote/publish consumer harvests `markedRelocationSlots` into
`extraRoots` and restates payloads — and it names `publishValueImpl` (`mesh_value.cpp:169–170`,
default-empty `extraRoots`, `sealLocalSpool` with no restatement at `publication.cpp:586`/`:689`)
plus the `+d.refs`-scoped P16 inventory (`p16.cpp:156–196`). But it does not name `regenesisCycle`,
whose *existing* harvest loop is already divergent in two ways that matter for P39:

1. **Slot-ephemerality filter.** `lineage.cpp:457` — `if (!isEphemeral(slot)) continue;` — skips
   every marked slot that is a persistent (shadowed base) cell. `harvestRelocationTargets`, the
   canonical sweep the plan homes in `relocation_marks.hpp`, has no such filter: it keys on *target*
   ephemerality only (`:111`). Under P39 the common case is exactly the skipped one: `std:map:set`
   updating a `valueCell` that survived the last `promote` (persistent), or any
   `writeValue`-family/`FieldSet`/meta payload write into a persistent record member, mints an
   ephemeral referent behind a persistent slot. The target never enters `durable` (`:441–467`),
   `restateRefSlots` computes `twinOf(target)==noCell` and skips (`:156–157`), and — because
   `commitStateSide` grants state-side shadows `Clears` but never `Values` (`lineage.cpp:473–475`;
   the `Values` stage is explicitly deferred, `arena_manifold.hpp:238`) — the fold silently keeps
   the pre-update payload. The mark edge itself commits (edge diffs stage), so the slot stays
   correctly marked while its payload reverts: silent value reversion on the delta's headline
   scenario, indistinguishable from the §9 refused mode except the referent was never promoted
   rather than never marked.
1. **Load-bearing recipe filter the shared helper lacks.** The same loop's `d.ref`/`d.refFor`
   NEG-edge exclusions (`:454–462`) exist because genesis replay re-mints recipe referents — seeding
   one "re-installs the clause beside the replayed copy" (`:450–453`). `harvestRelocationTargets`
   has no recipe awareness, so "just call the shared sweep" is *wrong* for this consumer: the
   correct unified harvest is target-ephemerality-keyed, slot-ephemerality-agnostic, and
   recipe-filtered — a composition no existing helper expresses.

The restate side needs no change — `restateRefSlots`'s marked-slot tail (`:186`) is already
slot-agnostic and writes `setValue` on persistent fold slots correctly (`:153–167`). Only the
harvest filter and the consumer enumeration are missing. This is not hypothetical wiring debt:
`storeVarRef` (`executor.cpp:662–686`) already marks persistent `var.slot` holders today, so the
latent gap predates P39 — P39's "every payload write of cell-backed data" rule makes persistent
marked slots the *common* case rather than the exception.

**Fix:** In the consumer-coverage bullet, name `regenesisCycle` explicitly and specify the unified
harvest semantics for it: drop the `!isEphemeral(slot)` filter (keep the `d.ref`/`d.refFor` recipe
exclusion), or equivalently state that the `relocation_marks.hpp` sweep gains a recipe-exclusion
parameter the regenesis consumer passes. State that `restateRefSlots`'s marked-slot tail already
covers persistent slots once twins exist, so no restate change is needed there.

### MINOR-1 — `:267` still conditions marks bits on `K`/`V` *being* `Cell`

**Problem:** Plan `:266–268` — "sets each bit iff the checker's `K`/`V` is `Cell`, minting
`refCell()` relocation marks" — is leftover Cell-only-era wording. Under P39 the bit must be set iff
the *lowering yields a cell index* (Record literals, `CellList` heads, `code"…"` fragments —
`compiler.cpp:1826–1833`, `:931–935`), which `:285–288` and Track 4C's `:1037–1038` ("bit set iff
the lowering yields a cell index … not a type-name test") state correctly. Read literally, `:267`
would never set bit 1 for `Map<Str, Record>` — the delta's headline case.

**Fix:** Align `:267` with the channel rule: "bit set iff the emit channel yields a cell index for
that slot."

### MINOR-2 — The `isEphemeral` mint gate's enforcement locus is unspecified

**Problem:** `:424–426` — "Marks are minted only for `isEphemeral` referents" — is correct, but the
`marks` operand is computed at lowering from the emit channel/per-store payload kind (`:296–300`,
`:1037–1038`), which cannot see runtime ephemerality. Nothing says *where* the check lives: `mapSet`
must decode the int64 payload to a `CellRef` and test `isEphemeral` before `markCellRelocation`; the
same applies at each `writeValue`-family/`FieldSet`/`marshalTermExpr`/pending-lowering mint site.
Unconditional marking is mostly harmless downstream (harvest/restate skip non-ephemeral targets;
`exportImageToStore`'s `:6698` refusal is unreachable on shadowed arenas since `:6742` already
refuses persistent owned-edge targets) — but it contradicts the stated invariant and litters slots
with dead marks.

**Fix:** One clause: "the marks operand licenses marking; each mint site gates on
`isEphemeral(referent)` — persistent referents store the same int64 payload unmarked."

### MINOR-3 — `mapSet`'s three insert arms are not enumerated alongside the update arms

**Problem:** `:327–329` names only the update path — "the rewritten value slot — `writeValue`
(`:3742–3748`) and the fresh-link `valueCell` arm (`:3745–3748`) both take the marks." `mapSet` has
three further payload sites that store `valueCell(val)` fresh: root-empty insert
(`vortex_stdlib.cpp:3726–3727`), left-descent insert (`:3766–3767`), right-descent insert
(`:3797–3798`) — plus the keyCell mark (bit 0) at every site. The universal deep-marks rule covers
them, but an implementer wiring marks into "both" named arms could leave all inserts unmarked → the
§9 refused corruption on the most common write.

**Fix:** Extend the sentence to "every `valueCell(val)`/`keyCell` payload site — update *and* all
three insert arms — takes the marks operand."

______________________________________________________________________

## Verdict

The P39 mechanism core verifies against the live tree: the emit-channel discriminator is correctly
distinguished from type name (`scalarType`'s 7 cases at `compiler.cpp:45–57`; `()`→`""` scalar
payload proven by `:381–383`; `Duration`/`Time` scalar via `executor.cpp:706–708`); link-encoded
interiors promote wholesale through the all-dims pos+neg BFS (`arena_manifold.cpp:1844–1866`) while
payload-encoded indices need marks — the distinction the plan draws is mechanically exact;
trail/backtracking is clean (all mark writes trailed, `release`/`discard` correct, dim re-mint
idempotent); `maxOps` failure surfaces at every consumer; mark-clearing, non-idempotent minting, the
`linked()` guard, meta link-encoded exemption, consumer coverage of `publishValueImpl`/P16, and the
session-scope contract are all now specified and cited correctly.

One MAJOR remains: the plan's "every promote/publish consumer harvests + restates" does not
reconcile `regenesisCycle`'s existing harvest loop, whose `!isEphemeral(slot)` filter
(`lineage.cpp:457`) silently disables the durable restate channel for persistent marked slots — the
common post-promote map/meta payload write under P39 — while the recipe filter it pairs with
(`:454–462`) is load-bearing and absent from `harvestRelocationTargets`. Three MINORs are
wording/precision fixes. Certification requires naming the consumer and the unified harvest
composition.

VERDICT: NOT CONVERGED
