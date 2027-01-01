# Round 5 Disposition — vagent-harmonization-and-missing-features-implementation-plan.md

Round 5 re-verified the four R4-REVISE lanes. Codebase lane: runtime shard only (frontend/
backend stayed converged — no frontend/backend citations changed).

## Lane verdicts

| Critic | Verdict | B / M / m |
| :----- | :------ | :-------- |
| writer | **CONVERGED** | 0 / 0 / 4+carried |
| codebase-runtime | **CONVERGED** | 0 / 0 / 2 |
| zigzag | REVISE | 0 / 1 / 5 |
| ergo | REVISE | 0 / 1 / 2+7 carried |

## Dispositions (all ACCEPTED, fixed in plan)

- **zigzag Z5-01 — `V=CellRef` admitted but value-side marks unspecified.** `Map<Str,CellRef>`
  emits plain `std:map:set` (K≠CellRef) so `valueCell` writes the ephemeral index unmarked;
  `Map<CellRef,CellRef>` leaves the value position unspecified; `link` displaces so direct-link
  values aren't a fallback. **FIXED**: `V` restricted to `CellValue` scalars
  `{Str,Int,Float,Bool}` Phase 1 (`CellRef`/compound values → `TypeMismatch`, deferred with
  map deletion); new "Sweep ordering" bullet — restatement must be the generic marked-slot
  tail (`restateRefSlots` early-returns `lineage.cpp:149–152` without vagent dims →
  dims-agnostic entry point) and `repointCurrentVersion` runs *after* restates
  (`zzPromote:7298` currently precedes). Track 4C item 5 now emits type-directed
  `std:map:*_ref` ops when `K=CellRef`; P37 row mirrors.
- **ergo MAJOR — CellRef producibility bridge unspecified.** `import std:zigzag` rejected by
  the checker allowlist (`checker.cpp:3474–3476` admits only agent/goal/meta); no zigzag
  signature table exists; every reachable producer types `Cell` which can't narrow. **FIXED**:
  named bridge — add `std:zigzag` to the import allowlist AND register its signatures
  (`make_cell`/`resolve_dim`/`text_of`/`set_text`/`set_value`/`promote`) in the checker
  signature/builtin table, per companion spec §10.4 (`agent-language.md:1992–1996`). Stale
  "spawn image yields CellRef" claim removed (`spawn image` returns `ActorPid`).
- **ergo carried minor — "same rule as landed Ident-list case" citation** replaced with the
  `planBindings`-absent visibility rule (`checker.cpp:3359–3363`).
- **ergo minor — unwrap-kind consumer work absent from tracks**: Track 2B item 5 now states
  the landed `Unary` unwrap typing/emit for *postfix* forms is retired/migrated (prefix `!`
  generation `checker.cpp:2197–2208` retained; Track 4C item 1 owns emit migration).
- **writer/runtime minors fixed**: `vagent_checker_test.cpp`/`vagent_lineage_test.cpp`/
  `vagent-agent-language.md` basenames; "spec §9.4"→§12.3; "arity rule below"→"arity rules
  (typing and mismatch diagnostic)"; bullet-3 bold lead-in; P33 row dropped wrong `:2297`
  cite (`ExprKind::Binary "?"`, not Unary unwrap).

## Round 6 scope

zigzag + ergo re-verify their MAJOR fixes; codebase-runtime shard re-verifies the ~10 new
citations introduced (`checker.cpp:3474–3476`, `agent-language.md:1992–1996`,
`lineage.cpp:149–152`, `vortex_stdlib.cpp:7298`, `checker.cpp:3359–3363`, test-file paths,
`vortex_core.hpp:30`, Track 4C/2B clause consistency, P33/P37 row wording). Writer,
vortex, architect, codebase-frontend/backend remain converged — changes are confined to
Track 1C item 5 / Track 2B item 5 / Track 3D cites / Track 4C item 5 / §8 rows.
