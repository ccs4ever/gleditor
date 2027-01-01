# Round 6 Disposition — vagent-harmonization-and-missing-features-implementation-plan.md

Round 6 re-verified the R5 fixes. Codebase lane: runtime shard only (it owned the new
citations; frontend/backend unchanged regions stayed converged).

## Lane verdicts

| Critic | Verdict | B / M / m |
| :----- | :------ | :-------- |
| codebase-runtime | **CONVERGED** | 0 / 0 / 4 |
| zigzag | REVISE | 0 / 2 / 1 carried |
| ergo | REVISE | 0 / 1 / 4 |

## Dispositions (all ACCEPTED, fixed in plan)

- **zigzag Z6-01 — `CellRef` key payloads are the BST sort key; promotion can invert order.**
  `compareCellValues` compares the int64 slot numerically (`vortex_stdlib.cpp:105–110`);
  `promote` mints in BFS discovery order (`arena_manifold.cpp:1808–1916`) and referents enter
  via `extraRoots` in `markedRelocationSlots` slot-scan order (`relocation_marks.hpp:89–100`) —
  restated payloads can invert the ephemeral-index order the persisted `d.left`/`d.right`
  shape encodes → post-reload `*_ref` lookups miss while rank-walk iteration masks it.
  **FIXED**: new Track 1C item 5 bullet — Phase-1 contract is session-scoped
  `Map<CellRef,V>`; after any `promote`/image boundary the program rebuilds via fresh root +
  `keys_ref`/`set_ref` reinsert; promotion-stable sort surrogate deferred.
- **zigzag Z6-02 / ergo residual MAJOR — checker-only bridge; no exec path.** Verified deeper
  than reported: `metaVerbNameOf` matches `ExprKind::Field` callees by bare name with **no
  qualifier check** (`decls.cpp:313–322`) so `std:zigzag.make_cell` would mint `meta:make_cell`;
  `#ZZ_*` ops are `OpcodeKind::Nop` dispatched host-side in `VortexStdLib::call`
  (`vortex_stdlib.cpp:2899–3012`), inert in the VM (`vortex_vm.cpp:2139–2141`);
  `resolve_dim`/`text_of`/`set_text`/`set_value`/`promote` have no route at all
  (`compiler.cpp:1155–1158` refuses non-`run` calls); `dim_named` (`checker.cpp:1131–1132`)
  and `make_cell` (`:1137`, `any → Cell`) are landed std:meta signatures.
  **FIXED**: new Track 4C item 6 — lower `std:zigzag` calls to `buildZigzagModule` ops
  (`vortex_stdlib.cpp:5840`/`vortex_stdlib.hpp:616`, impls `:7225–7300`) via the Track-4E
  module-dispatch path; emit host-call form (never raw Nop opcodes); zigzag dispatch check
  precedes `isMetaCall` matching; unqualified `make_cell` keeps `std:meta` semantics;
  `resolve_dim`/`dim_named` coexistence documented. Track 1C item 5 bridge clause now names
  `CellValue`/`ZigzagError`/`Result<T,E>` checker admission and points at item 6. P37 row
  gained `decls.cpp`/`executor.cpp` + the dispatch/precedence/session-scope summary.
- **ergo minors fixed**: `HardUnwrap`/`SoftUnwrap` added to Track 4C item 1 case list;
  V-restriction enforcement site named (`Map<K,V>` type-formation beside key whitelist,
  `checker.cpp:2520–2526`); duplicated justification sentence removed.
- **runtime minors fixed**: `tab_end()` cite `checker.cpp:1039–1040`→`:1034` (2 sites);
  Track 4C item 3 read-side ops now carry the type-directed `*_ref` qualifier
  (`get_ref`/`has_ref`/`keys_ref`); Track 2B item 5 "retired/migrated" overclaim corrected —
  no postfix emit cases exist, `preflight` refuses `Unary "?"`/`"!"` at
  `compiler.cpp:530–531`, Track 4C item 1 owns the real cases; `dim_named` overlap clause
  added to Track 4C item 6.

## Round 7 scope

zigzag + ergo re-verify Z6-01/Z6-02 dispositions. Runtime stays CONVERGED — its four minors
were mechanical citation/clause fixes verified against the same live source it checked.
Writer, vortex, architect, codebase-frontend/backend remain converged.
