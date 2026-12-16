# R10 — System Architect critique (P39 "Full-Range Map Values" delta, re-verification)

**Scope**: re-verify the six R9 architect findings against the revised plan, plus architectural
review of new material (store/read contract, emit-channel partition rewrite, deep-marks write-path
expansion, consumer coverage, deferred bullet, §9 copy-on-store, Track 4C doc-sync, both register
rows). Every load-bearing citation re-verified against the live tree.

*Condensed from the agent's full report (Explore mode, no write access; full output preserved in the
session transcript).*

## R9 finding dispositions — all RESOLVED

1. **MAJOR-1 (consumer coverage)** — RESOLVED. Consumer bullet (`:369–396`) enumerates the complete
   consumer set. `publishValueImpl` promote verified (`mesh_value.cpp:169–170`, `extraRoots` default
   empty `arena_manifold.hpp:956–958`); `sealLocalSpool` at `mesh_value.cpp:230`
   (`publication.cpp:586`/`:689`); no restatement confirmed. P16 `markedCells` (`p16.cpp:156–196`)
   verified `+d.refs`-scoped (comment `:41–43` calls the records "the enumeration the ceremony walks
   because a lone marker is undiscoverable"). `regenesisCycle` reconciliation verified in detail
   (`lineage.cpp:441–467`; `:457` skip; `:454–462` recipe exclusion; `commitStateSide`
   `arena_manifold.hpp:278–282` returns `Clears`/`Additive`, never `Values` — `:238` names the
   enumerator; `restateRefSlots` tail `:186`, `twinOf` persistent identity `:136–140`, `foldSlot`
   resolves persistent slots, dims early-return `:149–152`). Unified-harvest composition check:
   `harvestRelocationTargets` (`relocation_marks.hpp:106–114`) already target-keyed +
   slot-ephemerality-agnostic; the only divergences are the slot skip and recipe exclusion — the
   plan's "target-keyed, slot-ephemerality-agnostic, recipe-filtered" (`:392–394`) is the right
   factoring; the exclusion is per-consumer policy (only `regenesisCycle` needs it — genesis replay
   re-mints recipe referents `lineage.cpp:447–453`). **Consumer-set completeness audit**: enumerated
   every `zigzag::promote` call site — `seedProgramImage` (`lineage.cpp:284`, harvests `:264–265` +
   restates `:293–295`), `exportImageToStore` (`:6757`) already comply; `mergeValues`
   (`mesh_value.cpp:541`) promotes *imported* arenas whose payloads are already persistent — safe
   under `isEphemeral(target)`; `vquery`/ `vortex_host`/`sql_promotion` promotes cannot carry P39
   marks (marks minted only by vagent-session write paths; `std:map` not importable
   `checker.cpp:3474–3476`).
1. **MINOR-2 (`marshalTermExpr` trigger)** — RESOLVED. Gated on a cell-valued leaf form existing;
   marshal static (`compiler.cpp:836–838`; `marshal.hpp:76–112` only String/Integer/Float/Boolean +
   Record/Term, `default:` refuses `:106–111`); callers
   `decls.cpp:367`/`compiler.cpp:839`/`marshal.hpp:147` all named.
1. **MINOR-3 (formation-rejection wording)** — RESOLVED (`:342–343`).
1. **MINOR-4 (§9 write-path sync)** — RESOLVED (`:1370–1374` enumeration synced).
1. **MINOR-5 (dual enforcement sites)** — RESOLVED (`:344–346` names `validateType` `:761–772` +
   literal inference `:2519–2528`; `CellRef` leak at `:2522` confirmed; literal inference applies no
   `valType` domain check — `Map<Int, Agent>` literals pass today, so dual-site is real).
1. **MINOR-6 (register completeness)** — RESOLVED (with new caveat N1).

## New architectural review — all sound

- **Store/read contract** — sound; reference semantics is the `Cell` contract generalized;
  promote-staleness mechanism-accurate (restatement rewrites stored payloads in place while
  copied-out int64 handles keep old positions); `map.get` structure-root rule is the right
  divergence guard (`mapGet` renders the valueCell payload directly `vortex_stdlib.cpp:3822–3829`);
  "detaches prior aliases for that slot only" verified (`writeValue` updates in place `:3744`; old
  referent survives unlinked).
- **Emit-channel partition** — sound; `scalarType` 7 cases + `nullopt`-for-rest
  (`compiler.cpp:45–57`); `()`/`Unit` empty-string payload (`:1653–1654`, binding `:381–383`,
  `cells_->unit` unvalued `temporary()`); `Duration`/`Time` scalar via `refTypedResult`
  (`executor.cpp:706–708`); `Cell` ref-boxes (`:387–392`); `Record` literals (`:1830–1833`);
  `code"…"` (`:931–935`); `Opt` value-dependence real and correctly handled (`storeVarRef`
  `noCell`→`storeVar` `:667–669`, guarded hand-mint `:677–680`; `storeVar` unlink `:635–639`).
  Nested recursion verified (BFS all dims `arena_manifold.cpp:1844–1866`, `markedRelocationSlots`
  arena-global `relocation_marks.hpp:95`, inner-map edges promote wholesale). Correctly rejects
  type-name *and* static-type discrimination.
- **§9 "Refused: Copy-on-store"** — sound; consistent with "Refused: Structural equality".
- **Deep-marks write-path expansion** — verified accurate: `writeValue`-family
  (`vortex_stdlib.cpp:2998–3004`/`:7243–7248`), `VortexCore` API channel-blind
  (`vortex_core.cpp:200–305`; `erase` correctly omitted), `FieldSet` (`vortex_vm.cpp:895–925`), list
  `valueCell`s (`:3926–3930`, `pushBack`/`pushFront` `:3624–3641`), `storeVar` precedent
  (`executor.cpp:625–654`), `set_values`/`set_var` link-encoded exemption (`meta.cpp:3028–3044`).
  Mint-gate load-bearing and correct: `exportImageToStore` hard- refuses non-ephemeral targets
  (`vortex_stdlib.cpp:6696–6700`) — unconditional marking is a correctness bug. `linked()`-guard
  non-idempotence verified (`relocation_marks.hpp:68–77`; `arena_manifold.cpp:1405–1435` link
  displacement). `constexpr` home beside `cellRelocationDimension`/`cellRelocationMarker`
  (`foreign_op_handle.hpp:24–25`). `#FIND` member-render (`vortex_vm.cpp:886`).
- **Deferred bullet** — Event/Result precision verified (`agent-language.md:1477`→`:1478`; user
  `DeclKind::Event` `checker.cpp:760`; `Result` absent from `:754–757` scalars; `Tuple`/`Bottom`
  inferred-only).
- **Track 4C doc-sync** — all targets verified (§10.5 `:2007–2024`; `missing-features.md:1088`
  already fixed; §8.4 `:784–808` domain-free; six enumerations `:10`/`:28`/`:34`/`:67`/`:2157`/
  `:3870` stale).
- **Layering/DRY** — consistent; discipline stated once in Track 1C item 5, cross-referenced
  elsewhere; P29/P16 boundaries respected.

## New findings

### N1. MINOR — mint-consolidation clause undercounts existing hand-rolled sites; register scope ambiguous

`:347–349` names only 2 of **8** hand-rolled
`arena.link(X, <reloc-dim>, POS, arena.makeCell("cell"))` mints: misses `meta.cpp:1730`, `:1738`,
`:1791`, `:3772` (reify/ ref-record regeneration), `executor.cpp:1953` (mount `seedFields` ref-typed
field write), `bootstrap.cpp:177` (bootstrap ref-records). If "consolidate" means refactor-existing,
`executor.cpp`/`fragment.cpp`/`meta.cpp`/`bootstrap.cpp` become touched files absent from both
register rows; if new-sites-only, the clause should say so. (The r9 structural note supplied the
incomplete two-site enumeration; the fix inherited it.)

### N2. MINOR — deep-marks enumeration misses the `factValue`→`bindingCell` consumer chain (latent)

`meta.cpp:1178–1194` (`bindingCell`) writes `CellValue` int64s via `makeScalarCell` unmarked into
pending-record `+d.step` ranks (`:1258–1261`); `factValue` (`meta.cpp:1013–1034`) returns `asInt64`
positions verbatim, so `unifyCollect` env values (`:1036–1062`) *can* carry cell positions once
cell-valued fact args exist. Unreachable today (no cell-valued literal leaves — the very gap the
marshal deferral names) but activates under the same Track-4C trigger; `setIntentionField`
(`meta.cpp:1363–1374`) and the Track-4B `tried`-rank codec (`:1009–1010`) are the same latent class.
One audit clause closes it.

## Observations (no finding)

- Consumer bullet's "and/or" leaves checkpoint fix underdetermined between publishValueImpl-side
  harvest+restate and P16-inventory widening; both registered, both satisfy the invariant — naming a
  primary would help but latitude is honest.
- P39 cost column "marks are per-slot bits on existing payload cells" is loose — each mark is a
  marker cell + dim edge + link ops against `maxOps` (`arena_manifold.hpp:285`).
- `createList` at `vortex_stdlib.cpp:3605–3613`, outside cited `:3624–3641`.
- `commitStateSide` tighter cite `arena_manifold.hpp:278–282`; `:238` names the `Values` enumerator.
- Companion `:1012` omits the conditional `ast.hpp`/`parser.cpp`/`resolve.cpp` clause — acceptable
  asymmetry.
- `refCell` (`relocation_marks.hpp:80–86`) marks unconditionally; the `isEphemeral` gate correctly
  scopes to new payload-slot mint sites; `exportImageToStore`'s refusal (`:6696–6700`) means
  pre-existing persistent-target marks fail loudly.

## Verdict

All six R9 findings verified fixed; consumer set complete and unified harvest composes correctly
(target-keyed core + per-consumer recipe filter). Two new MINORs (N1 mint-site enumeration/register
ambiguity; N2 latent `bindingCell` write path) are advisory precision items, not design flaws.

VERDICT: **CONVERGED** — 0 blocking, 0 major, 2 new minors (advisory)
