# r3 — Xanadu/ZigZag Purist

**VERDICT: NOT CONVERGED — 0 BLOCKING, 2 MAJOR, 4 MINOR.**

## Verified sound (no findings)

- `syncMark` (`vortex_stdlib.cpp:4215–4235`) gates minting on
  `licensed && relocationTarget && isEphemeral(target)`; `linked()` guard prevents
  double `+d.mesh.relocation` POS links (2-degree respected); clear path unlinks
  stale marks on scalar overwrite (`:4228–4234`, exercised `:4374`).
  `d.mesh.relocation` filed in `kMetaDimensionNames` (`lineage.hpp:62`).
- Promote pipeline fully wired: `zzPromote` harvests via
  `harvestRelocationTargetsFor` (`:7895–7898`), promotes, `restateMarkedSlots`
  (`:7916`) before `repointCurrentVersion` (`:7918`).
  `relocation_marks.cpp:10–40` correctly rewrites marked Int64 payloads to
  persistent twins; `vagent_marks_test.cpp:214–272` proves harvest→promote→restate
  on fixtures.
- All three `#MAP_SET` sites compute the bitmask: `emitHostCall` (`:2424–2425`),
  `map[k] := v` (`:2855–2856`), `emitMapLiteral` (`:3951–3952`). Arity enforced
  (`:1630`,`:1688`,`:1721`).
- Non-map write paths, nested-content restatement, P16 inventory already ledgered
  (§6.5 :1567–1571) — accepted deferrals.

## MAJOR

### MAJOR-1. `payloadMayBeCellRef` under-marks `Opt<V>` for definite-scalar `V`

Every `Opt`'s *none arm* is `int64(noneCell())` — an ephemeral cell index — for
*every* `V` (`optNoneCell()`, `compiler.cpp:3866–3871`; `#OPT_*` discriminate by
index identity, `vortex_stdlib.cpp:3303–3309`). The comment at `:2374–2376` is
self-contradictory: names "the ephemeral noneCell ref" then concludes "mark iff
the argument can carry a cell index" — the noneCell ref *is* a cell index.

Consequence: `Opt<{Int,Float,Str,Bool,MicroVersion,Range,Bottom}>` values reaching
`#MAP_SET` store `none` **unmarked** → never harvested/restated → stale arena
position across `promote` → `#OPT_IS_SOME` misreads `none`→`Some` and
`#OPT_UNWRAP` hands back a dead index as scalar payload. Not exotic: `#MAP_GET`
miss returns `noneCell` via the VM's empty-host-result arm (`vortex_stdlib.cpp:
3233–3241` → `vortex_vm.cpp:2202–2206`), and typed `Opt<scalar>` exprs propagate
`resultTypes_` faithfully (identifiers `:549`, call results `:1637`,`:1694`,
`map[k]` reads `:1856`). `outer[k] := inner[missing]` with
`inner : Map<Str,Int>` stored into an `Opt<Int>`-valued map is a one-line trigger.
The `none` *literal* escapes only because it is hardcoded `Opt<any>`
(`compiler.cpp:1956` → `Any` → default-mark) — same runtime payload, different
marks by spelling.

Track 4C item 5's rule "bit set iff the lowering yields a cell index" (plan
:1216–1217) is violated — the lowering *does* yield a cell index for `none`.
§6.5 :1561–1567 asserts "Opt<V> marks iff V can carry a cell index" — falsified.
The pin `Opt<Int>`→0 (`vagent_compiler_test.cpp:1730–1733`) encodes the hole.

### MAJOR-2. Canonical sentinels restate to per-promote twins that never equal the per-arena lazy mints

`noneCell()`/`emptyListCell()` are lazily minted **per arena**
(`vortex_core.cpp:363–381`). A marked sentinel payload is harvested and restated
to the **persistent twin** of the old arena's mint — never `==` the fresh mint in
any later arena. Every identity guard then misses:

- `#OPT_IS_SOME`/`#OPT_UNWRAP`/`#OPT_COALESCE` compare
  `int64(args[0]) == int64(core_.noneCell())` (`vortex_stdlib.cpp:3303–3317`) →
  persisted `none` reads as `Some` whether marked (twin) or not (dangling index).
  Marking changes nondeterministic alias → deterministic wrong-identity; does not
  heal.
- `head == core_.emptyListCell()` guards at `vortex_stdlib.cpp:3333`,`:3353`,
  `:3372`,`:3916`,`:3936`,`:3948`,`:3967`,`:3984`,`:3996` all miss for the twin.
  `rank()` yields the start cell unconditionally (`cell_views.hpp:146–163`), so
  `listToVector(twin)` → `rank(twin, step)` = `[twin]` → renders `"[]"` →
  **`["[]"]`, a fabricated one-element list** (`:3937–3941`); `#RANK_SIZE` reports
  **1** (`:3386–3389`); `pushBack` — whose guard exists precisely because
  "mutating it would corrupt every `[]`" (`:3946–3948`) — **links onto the shared
  persistent twin**, corrupting every stored `[]`. Fires in-session post-`promote`,
  not only after reload.

§6.5 :1515–1518 now inaccurate: claims "`none`/`[]` literals … store unmarked" —
post-fix they *are* marked — and offers "marked-ref channel **or** persistent
canonical cells" as co-equal remedies when the marked-ref channel has landed and
provably cannot heal sentinel *identity*. Only persistent canonical cells or a
scalar sentinel (the `storeVarRef` `int64{0}` precedent) close this. No
compiler-emitted `#MAP_SET`→`promote`→reload test exists —
`vagent_marks_test.cpp` uses synthetic fixtures only.

## MINOR

1. `types_.at(expr)` can throw — `payloadMayBeCellRef` (`compiler.cpp:2372`) uses
   `.at()`; a missing `types_` entry crashes compile with `std::out_of_range`
   instead of defaulting to mark. Latent (all sites preflight operands) but a
   `find`-or-mark fallback matches the function's conservative posture.
2. Coincidental-alias window is real corruption — `Scalar::Any`/unknown-`Opt`-arg
   marking licenses `syncMark` to mint on *any* int64 payload naming an ephemeral
   in-arena cell (`relocation_marks.hpp:55–59`, `vortex_stdlib.cpp:4217–4218`): a
   plain `Any`-held integer in `[ephemeralBit, ephemeralBit+cellCount)` is
   rewritten to a cell twin at promote. The comment at `compiler.cpp:2369–2370`
   waves this off; it is corruption, just narrower than a missed ref.
3. No promote-boundary test for the map channel — ledger demands one
   (§6.5 :1518); `MapSetMarksReflectPayloadCellChannels` pins only the bitmask;
   `vagent_marks_test.cpp` uses synthetic fixtures. Exactly the sentinel paths
   are untested.
4. `syncMark` clear-path dim lookup per overwrite — `findDimensionByName`
   (`vortex_core.cpp:93–99`) runs on every non-fresh sync (`vortex_stdlib.cpp:
   4228–4234`), i.e., every map value overwrite at `:4374` even when `marks==0`;
   cacheable per arena. Perf-only.

## Note for parent

Both MAJORs share one root — canonical sentinels are per-arena ephemeral cells
whose identity cannot survive `promote` — but independently actionable:
MAJOR-1 is a classifier coverage hole in just-landed code; MAJOR-2 is the
sentinel-identity defect marks cannot heal (needs persistent canonical cells or
scalar sentinels — the ledger should name that as the *only* option). Genuine
cell refs for covered kinds (`Cell`/`CellList`/`Map`/`Tuple`/`List`/`Any`/
`Opt<cellish>`) ARE verified healed end-to-end. `isCapacityCall` fix not
re-verified — vortex role's lane.
