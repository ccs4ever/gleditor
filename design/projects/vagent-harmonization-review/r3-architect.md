# r3 — System Architect

**VERDICT: CONVERGED — 0 BLOCKING, 0 MAJOR, 3 MINOR.**

## Verified (both fixes confirmed line-by-line)

- `isCapacityCall` narrowing: `Lowerer` member `decls.cpp:289–297`; set from
  Capacity names+extends, Skill implements (`:116–133`); Uses arm removed with
  accurate rationale. Coverage complete — capacities/skills top-level-only,
  uses names resolve to declared capacity or builtin pseudo-capacity
  (`checker.cpp:3440–3448`). Non-`Ident.name` shapes fail safe to scalar path.
  `hostVerbOf`/`bodyHasHostVerb`/`mintHostStep`/`emitSpine` all consult the
  narrowed predicate. Respects C++/Vortex boundary: lowerer classifies syntax,
  runtime resolves topology.
- `payloadMayBeCellRef` marks: helper `compiler.cpp:2378–2420`; all three
  `#MAP_SET` sites with `xanadu::mapSetMarkKey/Value`; runtime layering clean
  (license bits in compiler, ephemerality gated in runtime, constants shared in
  `foreign_op_handle.hpp`/`relocation_marks.hpp`). `resultTypes_` reliability
  confirmed — misses default to safe mark. Regression test pins List→2,
  Int→0, nested-Map→{0,2}, `Opt<Cell>`→2, `Opt<Int>`→0. `Opt<scalar>` none-arm
  hole already dispositioned §6.5 — not re-reported.

## MINOR

1. Track 1C item 6 cite wrong-function: plan `:490` says marks consumed at
   `vortex_stdlib.cpp:8030–8037` (actually `#IO_PRINT` export); real sites
   `mapSet :4202–4237` + module `set` export `:8058–8074`.
2. Track 1D hypertime cites exclude cited functions: plan `:534` cites
   `:8097–8203` but `hyperChildren` at `:8221–8239`; `:537` cites `:8217–8244`
   for `latest`/`head`/`heads`/`repoint_head` actually at `:8253–8280`.
   Substantive claims verified accurate.
3. Residual cite lag: §6.5 marks enumeration omits `Bottom` (landed mid-review —
   since added); `executor.cpp:1078–1092` actually `:1084–1098`; r2-era "verified"
   cites are pre-fix positions (acceptable as historical, U-RB1 class).

## Notes

Files edited during review; cites reflect final on-disk state. Remaining work
is citation re-anchoring under the accepted U-RB1 systemic deferral.
