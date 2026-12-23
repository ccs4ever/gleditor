# Round 10 critique: Vortex & Spool-Mesh Expert (P39 delta re-verification)

**Reviewer**: Vortex & Spool-Mesh Expert (`vortex`), Round 10 **Target**:
`design/vagent-harmonization-and-missing-features-implementation-plan.md` **Baseline**:
`r9-disposition.md`; prior report `r9-vortex.md`

*Condensed from the agent's full report (Explore mode, no write access; full output preserved in the
session transcript). All cited mechanism was independently verified against live source.*

**Tally**: 0 BLOCKING, 1 MAJOR (new), 3 MINOR (new). All four r9 findings verified FIXED.

## r9 finding re-verification — all FIXED

- **MAJOR-1 (`regenesisCycle` divergent harvest)** — FIXED. Consumer bullet (`:382–396`) names all
  four required facts, each verified: `!isEphemeral(slot)` skip `lineage.cpp:457`;
  `d.ref`/`d.refFor` NEG-edge recipe exclusion `:454–462` (load-bearing — genesis replay re-mints
  recipe referents, comment `:447–453`); `commitStateSide` grants `Clears` never `Values`
  (`lineage.cpp:473–475`, `arena_manifold.hpp:278–282`; `Values` `:238` never consulted — promote
  checks only `Suppress`/`Clears` `arena_manifold.cpp:2185`/`:2188`; persistent cells skip the mint
  loop `:1988–1990`); `restateRefSlots` marked-slot tail `lineage.cpp:186` covers persistent slots
  once twins exist (`twinOf` identity `:136–140`, skip only on `twinOf(target)==noCell` `:156–157`).
  Implementability checked for both slot kinds — dropping `:457` changes behavior only for
  persistent marked slots; persistent targets still fail `isEphemeral(target)` at `:466` correctly.
- **MINOR-1** (`:267` Cell-only wording) — FIXED, per-slot emit-channel rule.
- **MINOR-2** (`isEphemeral` mint-gate locus) — FIXED. Correction to the critic's own r9 aside: the
  `exportImageToStore` `:6698` refusal IS reachable for persistent referents (`:6742` checks edge
  targets only; the referent is scalar payload content).
- **MINOR-3** (`mapSet` insert arms) — FIXED; all four payload cites exact (`:3726–3727`,
  `:3742–3748`/`:3745–3748`, `:3766–3767`, `:3797–3798`).

## Regression checks — store/read contract, emit-channel partition, checkpoint spec: no invariant contradictions

Reference semantics consistent with trail atomicity, mark mint/rollback with choice points, `maxOps`
budget, and handle-relocation machinery. Checkpoint publish spec coherent and
recipe-filter-compatible (publish/import run no replay, so harvesting recipe referents there is
correct).

## NEW MAJOR-1 — `importValue`/`mergeValues` is an unenumerated consumer: Int64-kind marks import stale *and* lose their referents

`importValue` (`mesh_value.cpp:389–513`) rebuilds an `ArenaManifold` from a published snapshot;
`mergeValues` (`:515–548`) calls it (`:534`) then `promote`s (`:541`) — a literal promote consumer
the enumeration misses (live via `mesh_host.cpp:519`). Specific to **Int64-kind `d.mesh.relocation`
marks** — the standard `markCellRelocation`/`refCell`/ `storeVarRef` form and the form P39's map
`valueCell`s will carry:

1. Referents never discovered — BFS (`:395–418`) follows OpHandle relocation handles (`:399–406`)
   and edge pos/neg on all dims except `d.dims` (`:407–414`); a marked slot's referent is reachable
   only through its scalar Int64 payload — no edge points at it.
1. Payloads copy verbatim — non-OpHandle cells minted with `source.slot(ref)->valueBits`
   (`:484–495`, esp. `:493`); post-publish the payload holds a persistent position in `value.store`
   — meaningless (or coincidentally aliasing) in the destination arena.
1. Only OpHandle marks handled — `isCellRelocationHandle` requires `ValueKind::OpHandle`
   (`foreign_op_handle.cpp:111`); the re-construction pass (`:497–505`) covers only P16-window
   re-kinded slots. Int64 marks get neither discovery nor translation.
1. Result — `mergeValues`' promote carries the bogus int64 verbatim into the destination store;
   `relocationTarget` fails `arena.contains` → reads as a plain stale integer — the §9 refused
   corruption on the receive path, slot correctly marked. Not hypothetical: `Cell`-typed marked
   slots flow through this path today; P39 makes Int64 marks the norm. Non-P16 publishes
   (`mesh_jobs.cpp:322`) never re-kind, so the gap is live regardless.

**Fix prescribed**: extend the consumer bullet to name `importValue`/`mergeValues` and specify
receive-side composition — source-side marked-slot discovery equivalent to `markedRelocationSlots`
(note: helper is `ArenaManifold`-only `relocation_marks.hpp:90` while `importValue`'s source is a
`Manifold` `mesh_value.cpp:394` — needs a `Manifold` overload or local scan) to pull marked
referents into `order`, plus Int64-payload translation through `local` at `:493` mirroring the
OpHandle arm `:497–505`. (Alternative: publish marks as OpHandle-kind — changes published format,
still leaves non-P16 Int64 marks needing discovery.)

## NEW MINORs

- **MINOR-1 — `Opt` cited as value-dependent channel contradicts the defined term-cell encoding.**
  Plan `:297–301`/`:340–341` cite the var-slot `Opt` convention (`none`→scalar `0`,
  `Some(ref)`→marked) as the value-dependent example — but that convention governs fragment
  *results* of `Opt` type (`refTypedResult` routing), not the `Opt<T>` *value* encoding. Track 3B
  (`:766–781`) defines `Opt<T>` values as functor-term cells: `none` = nullary `"none"` term cell,
  `Some(v)` = unary `"Some"` term cell — every `Opt<V>` value is a cell → uniformly cell-index →
  uniformly marked when ephemeral, no scalar-0, no marked↔scalar transitions. The handle-shape rule
  (`:366–368`) requires `map[k]` and `map.get(k)?` to agree — an unwrapped `none→0` payload cannot
  produce the `"none"` term cell both paths must yield. Per-store computation and clear-on-scalar
  remain required (channel-blind `writeValue` API; `Bottom`-typed results genuinely vary) — but
  `Opt` should not be the transitioning example. Fix: re-ground on `Bottom`/payload-kind-varying
  encodings.
- **MINOR-2 — blanket "any cell index carries the mark" lacks the `isEphemeral` qualifier.**
  `:307–309` and §9 `:1370–1371` state the rule without the ephemerality carve-out now at
  `:443–448`; read literally the bullets contradict ~135 lines apart.
- **MINOR-3 — citation nits.** `createList` at `vortex_stdlib.cpp:3606–3613` outside cited
  `:3624–3641` (`:321–322`); `Bottom` inference sites are `checker.cpp:2948`/`:2964` with `<bottom>`
  = `named("<bottom>")` at `:73`, not `:3383` (`:283`).

## Verdict

All four r9 findings verify as correctly fixed against live source; the revised store/read contract
and emit-channel partition introduce no Vortex/Spool-Mesh invariant contradictions. However the
consumer-completeness standard applied to publish consumers missed the receive side:
`importValue`/`mergeValues` neither discovers Int64-kind marked referents nor translates their
payloads, reproducing the §9 refused corruption on import.

VERDICT: **NOT CONVERGED** (1 new MAJOR, 3 new MINORs; all r9 items fixed)
