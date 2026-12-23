# r3 — Technical Writer

**VERDICT: NOT CONVERGED — 0 BLOCKING, 1 MAJOR, 4 MINOR.**

## MAJOR-1 — `and`/`or` lowering landed but two plan passages still claimed refusal

Plan self-contradicted its own §6.5 ledger (`:1610`) and P34 row (`:1672`).
Stale passages: Track 2A residual `:632–634` (writer read a pre-edit snapshot —
already corrected to "type Bool→Bool AND lower" before this report landed) and
§10.1 `:1808` "still unimplemented, separate residual" — **FIXED**: now records
landed eager `#BOOL_OR` + the real residual (spec says short-circuiting;
eager-vs-short-circuit diverges for failable Bool operands — semantic/doc
decision owed).

## MINOR-1 — Track 4C "corrected" cites point at wrong functions; ~15 stale line refs

- `:1183`/`:1191–1192` claim `compiler.cpp:2000–2002`/`:3045–3047` are "the
  `default:` refusal arms" — actually malformed-`@` refuse and member-def-wins
  check. Real arms: preflight `default:` `compiler.cpp:2019–2021`, emit
  `default:` `:3116–3118`.
- checker cites stale: import allowlist `:3474–3476`→`:3652–3656`; hypertime
  `:1050–1081`→`:1124–1163`; `dim_named` `:1131–1132`→`:1244–1245`; meta
  `make_cell` `:1137`→`:1250`; `validateType` `:754–757`→`:809`.
- item-6 paragraph cites: `metaVerbNameOf decls.cpp:329`→`:349`; `:`-check
  `:342–345`→`:362–365`; `isCapacityCall :268–274`→`:286–294`; `hostVerbOf
  :358–374`→`:378–394`; `emitSpine :1200–1208`→`~:1180`; `mintHostStep
  :625–666`→`:538+`; `decls.cpp:301`→`~:337`.
- Track 1D hypertime cites stale: `hyperLca` actual `vortex_stdlib.cpp:8133`,
  `hyperDepth :8175`, `hyperJumpAncestor :8190`, `hyperChildren :8222`.

## MINOR-2 — Track 4C item 2 names nonexistent `#STR_AT`

`:1206` says indexing lowers to `#MAP_GET`/`#STR_AT`/`#RANK_AT`-family
(`compiler.cpp:3829–3867`). No `#STR_AT` exists — string indexing is
`ternaryOp(OpcodeKind::StrSlice)` at `compiler.cpp:3916`; `emitIndex` is
`:3890–3928`.

## MINOR-3 — `capacityNames_` name-collision edge

`isCapacityCall` (`decls.cpp:286–294`) keys on program-wide `capacityNames_`
(`:116–130`) which includes `Uses` imports — names on `+d.uses`, not `+d.capacity`
(plan `:1274` "exactly the names a `+d.capacity` rank can hold" overclaims). A
capacity-named local colliding with a map/opt variable in spine position still
mints `capcall`; harmless without the skill installed, silently dispatches the
wrong method if one is. Worth a comment or type-aware follow-up.

## MINOR-4 — `payloadMayBeCellRef` leaves every `Opt`'s none arm unmarked for scalar `V`

Independent convergence with r3-zigzag MAJOR-1: `Opt<Int>`/`Opt<Str>`/…→marks 0
(`compiler.cpp:2384–2391`), test pins `Opt<Int>`→0. `none` payload is
`int64(noneCell())` — ephemeral; across a fresh-core spawn the stale index ≠ new
`noneCell` → `none` misreads as `some`. `Opt<Bottom>` sharpest (payload always
the ephemeral index). Disposition recorded in §6.5 (marks can't heal sentinel
identity; persistent canonical cells or scalar sentinel is the only remedy).

## Verified accurate (no findings)

`capacityNames_` population/dispatch (`decls.cpp:116–130`,`:1962–1975`;
`executor.cpp:1866–1910`,`:1997–2037`); `payloadMayBeCellRef` safe-default;
all three marks sites; `syncMark` gating + clear; harvest/restate consumers;
§6.5 Phase-5.1/`@`-literal/prefix-`!`/stdlib-image entries; guide bare-Bool and
spec operator drift accurately recorded.
