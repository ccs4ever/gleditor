# Round 10 critique: Technical Writer (`writer`) — P39 "Full-Range Map Values" delta (re-verification)

**Target**: `design/vagent-harmonization-and-missing-features-implementation-plan.md` (~1400 lines)
\+ companion `design/vagent-metacircular-missing-features.md` (§10 register `:997`, P39 row `:1012`)

*Condensed from the agent's full report (Explore mode, no write access; full output preserved in the
session transcript). ~35 citations re-verified against live source.*

## Status of Round-9 findings — all RESOLVED

W9-M1 ("iff `K`/`V` is `Cell`" bit rule), W9-M2 ("thirteen"→"fourteen"), W9-M3 (header companion
list), W9-M4 (`foreign_op_handle.hpp` in register rows), and all five W9 minors ("six-part" count,
§9 "Deferred" label, track titles, VortexCore channel-blind clause, agent-language.md enumeration
sites) verified fixed.

## BLOCKING: none.

## MAJOR

### 1. Register file lists omit `vortex_stdlib.hpp` — the `marks` operand cannot reach `mapSet`'s arms without a declaration change

Track 1C item 5 specifies marks applied *inside* `mapSet`'s payload sites (update path
`writeValue`/fresh-link `valueCell` `:3742–3748`, three insert arms `:3726–3727`/`:3766–3767`/
`:3797–3798`) — interior to `VortexStdLib::mapSet`, whose only declarations are the three overloads
at `vortex_stdlib.hpp:371–374`. Any mechanism delivering `marks` into those arms changes the header;
the same applies to deep-marks write paths plausibly routing through
`valueCell`/`pushBack`/`createList` (`vortex_stdlib.hpp:184–190`, `:565`). Neither P39 row nor P37's
row (whose mechanism cell also claims the `marks: Int` bitmask) lists `vortex_stdlib.hpp` — yet
Track 1C's own target-files list includes it. The register understates the blast radius — same
defect class as r9-M4. `#MAP_SET` dispatch calls `mapSet(mapRoot, key, val)` at
`vortex_stdlib.cpp:3081`; `buildMapModule`'s `inputParams {root,key,val}` `:7449–7450` gains the 4th
`bindInput` per `:1064–1065`. **Fix**: add `vortex_stdlib.hpp` to both P39 rows and P37's row.

## MINOR (8)

- **m1 — "type-directed" glosses survive the emit-channel rewrite** (`:263`, `:1057`, `:1066`).
  Heading still says "type-directed, not runtime" and Track 4C repeats "type-directed" twice — while
  `:288–289` rules the discriminator is "not even its static type alone" and `Opt`'s channel is
  value-dependent. Bodies correct; glosses overclaim.
- **m2 — `:1062` "(every non-scalar lowering already yields one)" overbroad** — pending
  `List`/`Tuple`/`Opt`/`Map` literal lowerings don't exist; value-dependent cases yield
  non-cell-index payloads. Align with `:404–407`.
- **m3 — citation drift `arena_manifold.hpp:238`** (`:387–388`) — `commitStateSide` is at
  `:278–281`; `:238` is the `Values` enum member.
- **m4 — `publication.cpp:586,:689`** (`:373`) — `:586` defines `sealLocalSpool`, `:689` is
  `sealCompound`'s call, not on the `publishValueImpl` path; actual call is `mesh_value.cpp:230`.
  The "no restatement" claim is TRUE; only the call-site cite is off.
- **m5 — channel-delivery mechanism unnamed for non-map write paths** (`:319–325`) — `FieldSet`,
  list `valueCell`s, `writeValue`-family are VM/stdlib-internal and channel-blind; unlike
  `std:map:set` (explicit operand) and `marshalTermExpr` (emit-channel signature), no
  channel-delivery mechanism is named — including whether `std:zigzag:set_value`'s §10.4 signature
  gains one (a doc-sync surface not currently listed).
- **m6 — "and/or" underdetermination** (`:376–379`) — publishValueImpl harvest+restate and P16
  inventory widening address different consumers; "and/or" leaves unclear whether either alone
  satisfies "every promote/publish consumer harvests + restates". Pick "and" or state which consumer
  each covers.
- **m7 — companion P39 row omits two plan-row elements** — conditional
  `ast.hpp`/`parser.cpp`/`resolve.cpp` clause and "session-scope recursive per map instance".
- **m8 — "consolidate, don't add a fourth" ambiguous** about `executor.cpp`/`fragment.cpp` —
  refactor-existing vs new-sites-only changes register scope.

## Observations (not counted)

§9 "Phase-1 `V` covers all data types except these five handle types" omits the builtin-vs-user
`Event` disambiguation (defensible — entry titled "Agent-runtime handle types"). §8.7/§5.9
exception-list amendment appears only inside a parenthetical. Track 3E (`:794`) owns
`checker.cpp:2496–2530` containing the literal-inference site P39 modifies; its deliverables are
LANDED-P37 and P39 enforcement is under Track 1C — title convention holds.

## New-content consistency check — verified clean

Store/read contract, consumer coverage (publishValueImpl promote `mesh_value.cpp:169–170`, P16
`p16.cpp:156–196` `+d.refs`-only, regenesisCycle divergence `lineage.cpp:441–467`,
`harvestRelocationTargets` `relocation_marks.hpp:106–114`), emit-channel partition, deep-marks
enumeration, deferred boundary, §9 entries, register/mermaid/count sync — all internally consistent;
every re-verified citation exact or within a few lines.

## Tally: 0 BLOCKING, 1 MAJOR, 8 MINOR.

VERDICT: **NOT CONVERGED** — pending the one-word register fix (`vortex_stdlib.hpp`) and preferably
m1/m5 clarifications; no redesign required.
