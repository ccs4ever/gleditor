# r3 — Codebase Expert

**VERDICT: NOT CONVERGED — 0 BLOCKING, 1 MAJOR, 5 MINOR.**

## Verified landed correctly

- `isCapacityCall`/`hostVerbOf`/`bodyHasHostVerb` are `Lowerer` members
  (`decls.cpp:286–294`,`:378–405`); `capacityNames_` ctor-populated
  (`:116–130`, member `:1160`) from Capacity `decl.name` + `extends`, Skill
  `implements`, Uses `decl.names`. `:`-qualified bases rejected (`:293`).
  Traced end-to-end: skill `+d.capacity` ranks get transitive closure
  (`decls.cpp:1962–1975`); executor `capcall` matches instance `+d.capacity` POS
  text (`executor.cpp:1866–1910`); install writes one instance per capacity name.
  Every runtime-resolvable receiver is a declared `DeclKind::Capacity` name.
  `uses`-admitted names are declared capacities (covered) or four builtin
  pseudo-capacities (`Clock`/`Schedules`/`Logging`/`Accepts`,
  `checker.cpp:3443–3444`,`:1089–1101`) — correctly excluded.
- Marks fix at all three sites: `payloadMayBeCellRef` (`compiler.cpp:2371–2407`)
  → `emitHostCall` auto 4th operand (`:2422–2426`), `map[k] := v`
  (`:2854–2856`), `emitMapLiteral` (`:3950–3953`). Runtime layering clean:
  `#MAP_SET` reads optional marks arg, `mapSet`/`syncMark` decodes, gates
  `isEphemeral`, mints via `markCellRelocation` under `linked()` guard, clears
  stale marks on scalar overwrite (`vortex_stdlib.cpp:4202–4237`,`:4252–4253`,
  `:4281–4282`,`:4374–4377`). `Record`→`Scalar::Cell` marks correctly; `Unit`→
  `scalar(int64 0)` plain, correct.
- Plan corrections verified: Track 1C AVL LANDED; Track 1D residual matches live
  code (`hyperLca`/`hyperDepth`/`hyperJumpAncestor`/`hyperChildren` store-validated
  `vortex_stdlib.cpp:8133–8239`; `hyperPath`/`hyperIsAncestorOf`/`hyperParent`/
  `hyperNext`/`hyperBranch` name-arithmetic `:8156–8246`); Track 4C item 2
  identity-lowering accurate (`emitIndex` `:3890–3928` verbatim); §6.5 entries
  accurate (`:1545–1609`).

## MAJOR-1 — `payloadMayBeCellRef` under-marks `Scalar::Bottom`

`compiler.cpp:2396–2406`: outer switch returns `false` for every non-listed
scalar → `Scalar::Bottom` unmarked. But Bottom-typed exprs CAN yield cell-index
payloads:

- `term.field` (`ExprKind::Field`) types `Scalar::Bottom` (`compiler.cpp:1338`),
  emits `#FIND` — "yields the member's *render*… a cell index only for
  cell-content members" (plan `:445–447`). `m[k] := r.field` on a cell-content
  field stores an ephemeral index with marks=0 → stale across promote.
- Dynamic `run` with statically-unknown `Code` types Bottom
  (`compiler.cpp:1769–1779`, `resultTypes_` unset when fragment type unknown).
- Plan names it: "inferred-only `Bottom`-typed results carry whatever channel
  the produced payload has" (`plan:301–302`); marks operand "computed per-store
  from the actual payload kind" (`plan:304`,`:1219–1223`); `Map<Str,…Bottom…>`
  values admitted as inferred-only (`plan:283–285`).

Helper's own rule violated: "`any` marks because its payload is unknown — a
missed cell ref is certain corruption" (`compiler.cpp:2369–2370`). `Any` marks
for identical uncertainty; `Opt<unknown-V>` marks via `!arg.has_value()→true`
(`:2381–2382`) — bare `Bottom` is the inconsistent outlier. §6.5 marks residual
doesn't cover Bottom under-marking — not an accepted deferral. Remedy:
`case Scalar::Bottom: return true` (matching `Any`), or explicit §6.5 entry.
**[APPLIED: Bottom→mark in both switches]**

## MINOR

1. **Dead `DeclKind::Uses` branch in `capacityNames_` ctor** (`decls.cpp:127–128`)
   can never fire: `uses` is member-only (`parser.cpp:863` fails at `Context::Top`),
   ctor doesn't recurse `decl.members`, R1-AST decode never emits `Uses`
   (`r1_ast.cpp:707–719`). Comment claims uses imports are "capacities a skill can
   still provide" — but `Uses` lowers to `+d.uses` (`decls.cpp:1894–1908`), never
   `+d.capacity`; `capcall` matches only `+d.capacity` (`executor.cpp:1875–1877`).
   Harmless dead code, wrong comment — delete or fix.
2. **Marks bitmask raw `1`/`2` literals** at all three compiler sites
   (`compiler.cpp:2424–2425`,`:2855–2856`,`:3950–3952`); protocol constants exist
   (`foreign_op_handle.hpp:33–34`, `mapSetMarkKey=0x1`/`mapSetMarkValue=0x2`) and
   stdlib uses them (`vortex_stdlib.cpp:4236–4237`) — compiler.cpp doesn't even
   include the header. Silent divergence risk. **[APPLIED]**
3. **`Opt<any>` imprecision**: `moduleCall`/`bareStdlibCall`/`mapMethod` fix
   `get`→`Opt<any>` (`compiler.cpp:335`,`:409`,`:457`) assigned unconditionally
   (`:1637`,`:1694`,`:1727`), while Index `m[k]` refines `Opt<V>` (`:1849–1856`).
   `Map<Str,Int>` via `m[k]`→`Opt<Int>`→unmarked; via `m.get(k)`→`Opt<any>`→
   marked — identical payloads, different marks; exposes definite-scalar payloads
   to the alias window `Opt<Int>` avoids. Over-marking is safe; `receiverRich`
   already in hand — unused-refinement inconsistency, not a correctness hole.
4. **Proposal Register file lists stale** (deferred U-RB2 — status confirmation):
   P31 omits `vortex_core`/`vortex_stdlib`; P38 omits parser/ast/resolve/checker/
   store/microversion; P34 omits `checker.cpp`+`vortex_stdlib.cpp`; P30 omits AST
   plumbing. Audit still pending.
5. **Track 4C item 6 stale cites** (U-RB1 drift): `metaVerbNameOf decls.cpp:329`→
   `:349`; `:`-guard `:342–345`→`:362–365`; `hostVerbOf :358–374`→`:378–394`;
   `emitSpine :1200–1208`→`:1180+`; `mintHostStep :625–666`→~`:643–685`;
   `make_cell decls.cpp:301`→`:337`; `emitIndex compiler.cpp:3829–3867`→`:3890–3928`.
   **[APPLIED — cite fixes in progress]**
