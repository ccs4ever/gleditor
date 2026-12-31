# r3 — Vortex Expert (opcode/trail/actor semantics)

**VERDICT: CONVERGED — 0 BLOCKING, 0 MAJOR, 5 MINOR.**

## Verified sound

- `isCapacityCall` narrowing (`decls.cpp`): `capacityNames_` ctor-populated
  (`:116–130`) from Capacity `decl.name` + `extends` bases, Skill `implements`.
  `+d.capacity` rank populated from the same two source sets (`decls.cpp:
  1962–1975`) — every legal receiver covered; extras harmless (capcall
  honest-refuses unprovided capacities, `executor.cpp:1909–1910`).
  `isCapacityCall` (`:286–294`) requires Call→Field→Identifier base, no `:`,
  name ∈ set — the only capcall call shape the checker admits. Module-qualified
  and map/opt receivers fall to `moduleCallee`/`mapMethod`, never `capcall`.
  `hostVerbOf`/`bodyHasHostVerb`/`mintHostStep` gate consult the same member —
  spine gate and minter cannot disagree. Actor/trail semantics unchanged.
  Regression test `MapMethodCallInSpineBodyIsNotACapabilityCall` present.
- `payloadMayBeCellRef` marks: all three `#MAP_SET` sites wired with named
  constants; runtime protocol matches (`mapSet` reads `args[3]`, `syncMark`
  gates `isEphemeral`, clears stale marks on overwrite). Edge cases verified:
  `Any`→mark; `types_`/`resultTypes_` misses→mark; `Unit`→unmarked (int64(0)
  literal can't alias); `Record`→`Scalar::Cell`→mark; `MicroVersion`→unmarked
  (`"@…"` strings); `Scalar::Bottom`→mark in both switches (r3-codebase fix,
  landed mid-review, correct). `Opt<V>` definite scalars stay unmarked —
  deliberate and dispositioned (zigzag M1/M2).

## MINOR

1. Dead `DeclKind::Uses` arm + inaccurate coverage claim — corroborates
   codebase MINOR-1/writer MINOR-3. **[FIXED: arm removed]**
2. Pseudo-capacity builtins (`Clock`/`Schedules`/`Logging`/`Accepts`) now
   compile-refuse where they runtime-refused — fail-fast arguably better,
   unrecorded behavior change.
3. `Opt` marks differ by producer spelling (`m[k]`→`Opt<V>` refined vs
   `m.get(k)`→`Opt<any>` unrefined) — over-marking safe; `receiverRich`
   unused for refinement. Corroborates codebase MINOR-3.
4. `Opt<()>` marks while `Opt<Int>` doesn't — exotic edge, harmless direction.
5. `effectSigs_` populated during ordered decl walk, not upfront — pre-existing
   asymmetry; clause body preceding its `capacity` decl mints `capcall` not
   `effectcall`.

## Notes

Tree moved during review (Bottom→mark, find-fallback, Opt rationale comment
landed mid-pass) — verified final state. Line cites reflect final on-disk.
