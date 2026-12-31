# Round 11 critique: Vortex & Spool-Mesh Expert (P39 delta re-verification)

**Reviewer**: Vortex & Spool-Mesh Expert (`vortex`), Round 11 **Target**:
`design/vagent-harmonization-and-missing-features-implementation-plan.md` **Baseline**:
`r10-vortex.md`

*Condensed from the agent's full report (Explore mode, no write access; full output preserved in the
session transcript). All mechanism verified against worktree source — `relocation_marks.hpp` exists
only in the worktree at `apps/common/xanadu/relocation_marks.hpp`.*

**Tally**: 0 BLOCKING, 0 MAJOR, 2 MINOR (new). All four r10 findings verified FIXED; every mechanism
claim in the new receive-side spec checks against live source; the prescribed fix is implementable.

## r10 finding re-verification — all FIXED

- **MAJOR-1 (`importValue`/`mergeValues` receive side)** — FIXED. Consumer bullet (`:383–425`) names
  `importValue`/`mergeValues` (`mesh_value.cpp:389–548`; live via `mesh_host.cpp:519`, verified
  `mergeValues(*store, client.job.parent, values, options_.worker.values)`). Every mechanism claim
  verified: BFS discovers referents only via OpHandle handles (`:399–406`) + edge pos/neg
  (`:407–414`, `d.dims` skip `:408`); Int64-kind marks invisible (`isCellRelocationHandle` requires
  `ValueKind::OpHandle`, `foreign_op_handle.cpp:100`/`:111`); payloads copy `valueBits` verbatim
  (`:484–495`,`:493`); only OpHandle marks re-constructed (`:497–505`); `markedRelocationSlots` is
  `ArenaManifold`-only (`relocation_marks.hpp:90`); `importValue`'s source is `Manifold`
  (`mesh_value.cpp:394`; `ReceivedValue::manifold` is `unique_ptr<Manifold>` `mesh_value.hpp:103`) —
  a `Manifold`-level scan is implementable (`cells()` `:407`, `slot()` `:390`, `valueKindOf` `:444`,
  `asInt64` `:436`, `dimensionsOf` `:469`, `linked` `:342`, `textOf` `:423`, `dimensionNamed` `:478`
  all exist).
- **MINOR-1 (`Opt` contradiction)** — FIXED. `Opt<V>` *map values* uniformly cell-index under Track
  3B's functor-term cells — consistent with Track 3B (`:795–810`); value-dependent examples
  re-grounded on `Bottom`-typed results + var-slot `Opt` fragment-result convention; `Bottom` cites
  verified (`checker.cpp:2948`/`2964`, `<bottom>` `:73`, `Tuple` `:2494`).
- **MINOR-2 (ephemeral qualifier)** — FIXED (`:311–312`, §9 `:1406`).
- **MINOR-3 (citation nits)** — FIXED (`createList`/`pushBack`/`pushFront` `:3606–3641`; `valueCell`
  `:3926–3930`; `Bottom` cites).

## Register rows — FIXED

Plan P39 row (`:1355`) and companion `missing-features.md:1012` both carry `vortex_stdlib.hpp`,
`mesh_value.cpp` "publish *and* `importValue`/`mergeValues` receive side", conditional
`executor.cpp`/`fragment.cpp`/`meta.cpp`/`bootstrap.cpp` (all eight mint sites verified by grep),
and the receive-side mechanism in the mechanism column.

## Regression sweep — no new contradictions

Spot-verified remaining cites: `publishValueImpl` `mesh_value.cpp:169–170`; `extraRoots` default
`arena_manifold.hpp:955–958`; `sealLocalSpool` `mesh_value.cpp:230` + `publication.cpp:586`/`:689`;
P16 `p16.cpp:156–196`; promote BFS `arena_manifold.cpp:1844–1866`; `regenesisCycle`
`lineage.cpp:441–467`; `commitStateSide` `arena_manifold.hpp:278–282`; persistent mint skip
`arena_manifold.cpp:1988–1990`; `restateRefSlots` `lineage.cpp:186`/ `:149–152`/`:136–140`;
constexpr home `foreign_op_handle.hpp:24–25`; emit-channel cites; `setValues`/`setVar`
`meta.cpp:3028–3044`; `factValue`/`bindingCell` `meta.cpp:1013–1034`/`:1178–1194`; `FieldSet`
`vortex_vm.cpp:895–925`, `#FIND` `:886`; all eight mint sites. Track 4C `:1086–1101` and §9
`:1401–1410` consistent.

## NEW MINORs

- **MINOR-A — `mergeValues`' `promote` call's harvest+restate is implicit, not explicit.** The
  receive-side fix repairs `importValue`'s graph rebuild, but `mergeValues` then calls
  `promote(destination, parent, *imports[i].arena, imports[i].root, {limits.operations})`
  (`mesh_value.cpp:541–542`) with default `extraRoots = {}` and no twin-map restate — promote's BFS
  is equally blind to payload-only referents. Arguably subsumed by the bullet's opening invariant,
  but the concrete prescription named only "discovery + translation". Fix applied: added the clause
  that `mergeValues`' promote call gains the `extraRoots` harvest + restate like `publishValueImpl`.
- **MINOR-B — two precision items in the receive-side fix spec.** (1) "pulls marked referents into
  `order`" must be `order` *and* `frontier` (the OpHandle arm pushes both `:404–405`; a
  minted-but-unexpanded referent leaves its edges unwalked and the link pass silently skips edges to
  unminted cells `mesh_value.cpp:508`); (2) "Int64 payloads translate through `local` at the `:493`
  site" — `:493` sits inside the single-pass mint loop where `local` fills progressively (`:495`),
  so in-pass translation fails for forward references; the OpHandle arm is a *post*-pass
  (`:497–505`). Fix applied: wording now says "into `order` *and* `frontier`" and "in a post-mint
  pass mirroring the OpHandle arm".

## Verdict

All four r10 findings verify as correctly fixed; receive-side mechanism claims exact; the
`Manifold`-level discovery + `local` translation spec implementable. Two MINOR polish items remained
(mergeValues promote completeness clause; order/frontier + post-mint wording) — both applied
post-report.

VERDICT: **CONVERGED** (0 BLOCKING, 0 MAJOR, 2 MINOR — both dispositioned)
