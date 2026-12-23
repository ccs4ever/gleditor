# Round 9 critique: Xanadu / ZigZag Purist (P39 "Full-Range Map Values" delta)

**Review Target**: `design/vagent-harmonization-and-missing-features-implementation-plan.md`
(Track 1C item 5 P39 bullets `:280–356`, Track 4C item 5 `:965–979`, §7.1 `:1178`,
§8 P37/P39 rows `:1215`,`:1217`, §9 refused `:1263–1283`)\
**Companion specs**: `design/vagent-metacircular-missing-features.md` (§10 P39 row `:1012`,
§3.2 zigzag surfaces `:219–261`), `design/vagent-agent-language.md` (§10.4 `:1986–2005`,
§10.5 `:2007–2024`)\
**Cross-checks**: `design/store-slice-convergence.md` (R4/R8/R12 `:182–192`,`:330–389`,
`:502–563`), `design/vortex-hyperstructural-runtime.md` (promote/`CellRef` `:1149–1236`)\
**Paths**: all paths repo-root-relative; code citations verified against the worktree at
`0a9369ff` (`arena_manifold.cpp:1380–1437, 1799–1869, 1874–1921, 1967–2162, 2164–2238`;
`relocation_marks.hpp:43–114`; `foreign_op_handle.cpp:98–117`; `foreign_op_handle.hpp:24–25`;
`manifold.hpp:140–158, 234–264`; `vortex_stdlib.cpp:99–139, 2899–3023, 3660–3856,
6690–6751, 6830–6909, 7225–7300, 7428–7497`; `vortex_core.cpp:200–253`;
`lineage.cpp:125–188`; `checker.cpp:748–773, 1130–1187, 3465–3489`;
`compiler.cpp:40–64, 820–845, 2180–2229, 2670–2689`; `marshal.hpp:34–150`;
`executor.cpp:553–686, 1924–1956, 2908–2948`; `meta.cpp:3028–3044, 1720–1799`;
`fragment.cpp:85–111`; `decls.cpp:290–369`).\
**Tally**: 0 BLOCKING, 0 MAJOR, 5 MINOR (all new).

______________________________________________________________________

## 1. Mechanism Verification (Passed Checks)

- **(a) 2-degree on the value slot is clean — the mark lives on a dedicated dim.** A
  cell-backed `V` stores its index as `Int64` bits inside a fresh `valueCell` payload cell
  (`vortex_stdlib.cpp:3746–3747` et al.), itself reached link-encoded via `keyCell
  +d.values`. The mark is `slot +d.mesh.relocation POS → fresh "cell" marker`
  (`relocation_marks.hpp:68–77`) — a *different dimension* than every structural edge the
  slot or its key cell carries (`d.values`/`d.left`/`d.right`/`d.step`/`d.grab`/`d.height`),
  so no (dim, direction) slot is contested. `d.mesh.relocation` is single-purpose: every
  mint site writes the `"cell"` marker (`relocation_marks.hpp:72`,
  `executor.cpp:677–680, 1950–1953`, `meta.cpp:1729–1730, 1737–1738, 1790–1791`,
  `fragment.cpp:98–99`), and `exportImageToStore` enforces single-owner discipline on it
  (`vortex_stdlib.cpp:6732–6734, 6738–6748`) — each fresh marker has exactly one owning
  slot, satisfying 2-degree reciprocity by construction. A marked cell may simultaneously
  be a link *endpoint* on other dims (the `+d.ref`/recipe precedents above), which is
  orthogonal and already landed.
- **(b) Re-marking displaces, never duplicates — but see MINOR-1.** `link()` gives one
  neighbor per (cell, dim, direction) and clears both ends of a displaced edge
  (`arena_manifold.cpp:1405–1435`); a second `markCellRelocation` on the same slot swaps
  the POS neighbor to a fresh marker and orphans the old one. `markedRelocationSlots`
  (`relocation_marks.hpp:89–103`) still detects the slot exactly once — no double harvest,
  no fan-in. Multiple *distinct* marks on one cell are impossible by design and unnecessary:
  the mark is role-agnostic ("this Int64 payload is a referent"), so one covers map slots,
  term leaves, and meta payloads alike.
- **(c) Emit-channel discriminator is the right rule and the plan states it correctly.**
  `scalarType` (`compiler.cpp:45–57`) covers exactly seven cases (`CellList`, `Int`,
  `Float`, `Str`, `Bool`, `Unit`, `Cell`) and `nullopt`s the rest — verified. `()`/`Unit`
  is the proof the channel ≠ the type name: `Scalar::Unit` yet its lowering emits the
  `cells_->unit` *cell* (`compiler.cpp:2184–2185`, `EmissionCells.unit` `:2675–2680`),
  i.e. a cell index that must mark. The plan's "discriminator is the value's **emit
  channel**, not its type name" (`:287–288`) plus the `scalarType`-returns-`nullopt`
  caveat (`:290–293`) is exactly right; `Duration`/`Time`/`Code`/`MicroVersion` and the
  pending `List`/`Opt`/`Tuple`/`Map`/`Record` types all fall out by the same rule, gated by
  lowering coverage (`:318–321`).
- **(d) Link-vs-payload encoding is topologically forced, not a workaround — and carries
  no foreign serialization.** Persisted ops cannot link *to* ephemeral cells: `promote`'s
  link pass translates every ref through the `real{}` twin map and relies on `setLink()`
  refusing untranslated ephemeral refs — "R8's boundary doing the checking for us"
  (`arena_manifold.cpp:2164–2167`; `ephemeralBit`/`isEphemeral` `manifold.hpp:154–158`;
  convergence R8 `:541–552`). A `Cell`-typed map value *must* therefore reach its
  ephemeral referent through payload bits + mark + restatement; a direct `+d.values` link
  would both hit 2-degree displacement (`link` evicts, `:1405–1435`) and R8 refusal.
  The `Int64` payload is a `CellRef` — the substrate's own identity type — not a
  serialization format; "no foreign serialization inside cells" is preserved. Structure
  stays link-encoded (`+d.step` ranks, `+d.name` fields, `+d.marshal` nesting,
  `marshal.hpp:43–48, 83–98`) and promotes wholesale: the BFS iterates `dimensionsOf` —
  all dims, pos and neg (`arena_manifold.cpp:1844–1866`, verified) — and edges are
  re-emitted translated (`:2212–2226`), so link-encoded interiors genuinely need no
  marks.
- **(e) Nested maps compose without dimensional namespace collision.** Map dims are the
  shared genesis dims, but links are per-cell: an inner map's key cells form their own
  `+d.step` rank anchored at the inner `mapRoot`, disjoint from the outer map's cells —
  the same sharing every list already uses. The inner `mapRoot` is *not* BFS-reachable
  through the outer value slot (payload-encoded, not a link), so it enters via
  `markedRelocationSlots → harvestRelocationTargets → extraRoots`
  (`relocation_marks.hpp:89–114`; BFS seeding `arena_manifold.cpp:1819–1826`); the inner
  map's own marked slots are found by the same arena-global scan — "recursion is
  automatic" verified. Aliasing is preserved: two slots holding the same inner root both
  restate to the same twin, so `==` identity semantics (§9 `:1273–1278`) survive promote.
- **(f) Promotion/provenance/OSMIC fold order holds.** `extraRoots` only *add* BFS seeds
  in `markedRelocationSlots` scan order after the root; mint order = discovery order
  (`:1874–1916`), `out.cells` pairs only ephemeral cells (`:2155–2162`), and every link —
  including the mark edges themselves, whose dim cells are discovered at `:1862` — is
  re-emitted translated (`:2212–2226`). Restatement is `Store::setValue` ops on the
  promoted version (`exportImageToStore` precedent `:6846–6857`; `restateRefSlots`
  `lineage.cpp:153–167`), i.e. ordinary hypertime ops — provenance is version-level and
  unbroken. The specified ordering fixes are real: `restateRefSlots`' dims gate
  (`lineage.cpp:149–152`) does early-return before its marked-slot tail (`:186`),
  `zzPromote` repoints at `:7298` with no restate pass (`:7267–7300` verified), and
  `harvestRelocationTargets` already gates `isEphemeral` (`:111`) matching the
  `exportImageToStore` non-ephemeral refusal (`:6696–6700`).
- **(g) Session-scope is correctly scoped — per-map-instance and recursive.** Only
  `K=Cell` payloads are sort keys (`compareCellValues` numeric on the int64 slot,
  `vortex_stdlib.cpp:99–139`; descent `:3684–3698`,`:3736–3740`); value payloads carry no
  ordering dependency, so cell-backed `V` self-heals via in-place restatement — verified
  against `restateRefSlots`' dimension-agnostic tail (`lineage.cpp:184–186`). The
  BFS/`extraRoots` order can indeed invert ephemeral-index order across promote/reload
  (`relocation_marks.hpp:95` scan order vs mint order), justifying rebuild-only for
  `Map<Cell,V>`; nested `Map<Cell,V2>` values are independently session-scoped inside a
  self-healing outer (`:345–349`) — complete. (Persistent-only `Cell` keys would
  over-trigger the contract — `twinOf` is identity for non-ephemeral refs,
  `lineage.cpp:136–140` — but the blanket rule is conservative, not wrong.)
- **(h) Deferred categories are purist-correct, not a cop-out.** `Agent`/`Space`/
  `Intention`/`Timer`/`Event` are exactly the handle types in the `validateType` scalars
  whitelist (`checker.cpp:754–757`) minus data types; they alias *session-scoped mutable
  actor state*, and persisting them into maps would repeat the cursor mistake the
  convergence already ruled on — "a cursor cell's identity persists; its position does
  not" (`store-slice-convergence.md:345–365`). Deferral pending a residency review keeps
  the mechanism (marks+restate would work mechanically) while refusing the semantic
  question honestly. `Result<T,E>` is scoped "where it is return-type-only" — precise,
  since Track 4C item 6 admits `Result` as a type (`:989–990`) and a *data* `Result`
  would be cell-backed like `Opt`.
- **(i) §9 refused-alternatives are consistent with the mechanism.** "Compound values
  without deep-marks" (`:1263–1272`), structural-equality-for-compound-`V` (`:1273–1278`),
  and agent-handle `V` (`:1279–1283`) each name the real hazard and the real answer;
  "external serialization" fallback in the companion row (`missing-features.md:1012`)
  is correctly refused-adjacent — marks are per-slot bits on existing cells, 0 extra dims.

______________________________________________________________________

## 2. New Findings

### MINOR-1 — (plan `:309–310`) "`markCellRelocation`/`refCell` is idempotent, so
re-marking an already-marked slot is a no-op" is inaccurate — re-marking mints and
orphans

`markCellRelocation` (`relocation_marks.hpp:68–77`) unconditionally makes a fresh
`"cell"` marker cell and `link()`s it on `+d.mesh.relocation` POS; `link` *displaces* the
prior POS neighbor and clears its reciprocal (`arena_manifold.cpp:1405–1435`). The old
marker cell is orphaned — still arena-owned, still scanned by `markedRelocationSlots`'s
O(cells) walk (`:95`) and `exportImageToStore`'s owned-dims pass (`:6729–6751`), still
counted in `cellCount()`/`budget.maxOps` (`:1866`,`:1917`). `refCell` (`:80–86`) is not
idempotent at all — it always mints a new slot cell. Observable marked state survives
(the new marker still reads `"cell"`), so correctness holds, but on `mapSet`'s update
path every `set` against a cell-backed `V` leaks one ephemeral marker. The landed idiom
already guards: `if (!arena.linked(*holder, reloc, POS))` before marking
(`executor.cpp:678–680`; the `:1950–1953` site is safe only because the holder is fresh,
per its own comment). **Fix**: pin "mint the mark only when the slot's
`+d.mesh.relocation` POS is unmarked" at the `mapSet` marks-operand application (and
equivalents), or state explicitly that orphaned marker cells are accepted garbage.

### MINOR-2 — (plan `:308–309`) fresh-link `valueCell` arm citation is off by ~3 lines

"`writeValue` (`vortex_stdlib.cpp:3742–3748`) and the fresh-link `valueCell` arm
(`:3749–3751`)" — the match-path fresh-link arm is the `else` branch at `:3745–3748`
(`valueCell(val)` link at `:3747`); `:3749–3751` is `return true; } if (cmp < 0) {`. The
`writeValue` range cite is acceptable (call at `:3744` inside it). **Fix**: re-anchor the
second cite to `:3745–3748`.

### MINOR-3 — (plan `:305`,`:975–976`) the deep-marks write-path enumeration names
verbs that don't write payloads (or don't exist)

"`std:meta.set_value`/`set_values`-family writes of cell-backed payloads" conflates two
families: `std:meta` exposes only `set_values`/`set_var` (`decls.cpp:307–308`;
`checker.cpp:1149–1153`), both **link-encoded** — `MetaRuntime::setValues`/`setVar`
unlink and re-link whole cells on `+d.values` (`meta.cpp:3028–3044`) — exempt under the
plan's own "link-encoded interiors need no marks". The scalar-payload writer is
`std:zigzag:set_value` (`#ZZ_SET_VALUE` → `zzSetValue` → `writeValue`,
`vortex_stdlib.cpp:2998–3004`,`:7243–7248`), whose `CellValue` parameter is the scalar
union (`vortex_core.hpp:30`) — it cannot *receive* a typed cell index, though any cell
handle can be passed as its target (see MINOR-4). **Fix**: enumerate the real
payload-write sites — `std:map:set`'s `marks` operand, `marshalTermExpr` Cell leaves,
the pending `List`/`Opt`/`Tuple` lowerings, and the `writeValue`-family setters — and
mark `set_values`/`set_var` link-encoded/exempt, so an implementer doesn't add a marks
operand to a link verb or believe `set_value` needs one.

### MINOR-4 — (plan `:299–312`) the discipline is one-directional: no rule for clearing
a stale mark on scalar overwrite

"Any payload slot holding a cell index carries the mark" has no converse. `writeValue`
touches only value bits and content, never links (`vortex_core.cpp:227–251`), so
`std:zigzag:set_value`/`set_text` — or any future payload setter — aimed at a
previously-marked slot leaves the mark live: `markedRelocationSlots` (`:89–103`) then
harvests a plain `Int64` as a referent, `relocationTarget` (`:45–64`) decodes it as a
`CellRef`, and the bogus target enters `extraRoots`/restates — the exact corruption
`storeVar` already guards by *unlinking* the mark on scalar overwrite
(`executor.cpp:631–639`). Within P39's own paths the transition can't arise — map `V`
is type-fixed per instance, marshal leaves are fresh, `List`/`Opt`/`Tuple` are pending —
and the generic `set_value` hole predates P39 (var.slot marks exist today), but the plan
calls this "the one real requirement", so the spec of record should state the clearing
half: a payload write replacing a cell-index payload with a scalar unlinks the slot's
`+d.mesh.relocation` POS (the `executor.cpp:635–639` idiom), or marked slots are
restricted to type-fixed containers. (Adjacent nit, same clause: `set_values`/`set_var`
replacing a `+d.values` target orphans the old marked cell — unreachable but still
`holdsOwn`-scanned and harvested, wasting promote budget rather than corrupting.)

### MINOR-5 — (companion `missing-features.md:1012`; plan `:968`) "Scalar discriminator"
/ "outside `Int`/`Float`/`Str`/`Bool`" reintroduce type-name classification the channel
rule exists to avoid

The P39 register row says values store "per the `Scalar` discriminator" — readable as
`scalarType()` (`compiler.cpp:45–57`), which returns `Scalar::Unit` for `()` (a
cell-index lowering via `cells_->unit`, `compiler.cpp:2184–2185`,`:2675–2680` — it *must*
mark) and `nullopt` for most admitted types; an implementer keying marks off the `Scalar`
enum would store `Unit` unmarked — the silent-staleness hazard the marks exist to fix.
The plan's own parenthetical at `:968` — "every admitted type outside
`Int`/`Float`/`Str`/`Bool`" — is a type-name gloss on the channel rule that
`Duration`/`Time` (`checker.cpp:756`) and any future scalar-channel type falsify, though
the plan itself warns "a future scalar-channel type stores plain by the same rule"
(`:292–293`) and those types are lowering-gated today. **Fix**: companion row and the
Track 4C gloss should say "the emit channel the lowering produces", matching `:287–288`.

______________________________________________________________________

## 3. Verdict

The P39 delta is topologically pure and mechanically verified end-to-end: the
payload-index-plus-mark encoding is *forced* by R8's ephemeral-link refusal rather than
chosen over links; the mark rides a dedicated single-purpose dimension whose fresh-marker
per slot satisfies 2-degree and the export single-owner check; deep-marks generalizes a
landed convention (`storeVarRef`/`argValuesOf` already read marked `Int64`s as refs,
`executor.cpp:564–596, 662–686`) to every payload write; nested structures self-heal
through the arena-global mark scan and dimension-agnostic promote BFS with edges remapped
through the `real{}` twin map; restatement lands as ordinary hypertime `SetValue` ops
with the repoint-after-restate ordering pinned; and `Map<Cell,V>` session-scope —
per-instance, recursive — is the correct and only needed constraint since value payloads
carry no ordering dependency. Deferred agent-handle types are the honest call: they alias
session-scoped mutable actor state, the same identity-vs-state boundary the convergence
drew for cursors. All residuals are spec-precision pins — an idempotence overclaim, one
stale line cite, a write-path enumeration that names link verbs, a missing
clear-on-scalar-overwrite clause, and "Scalar discriminator" wording that should read
"emit channel" — none of which changes a mechanism.

```text
VERDICT: CONVERGED
BLOCKING: 0
MAJOR: 0
MINOR: 5 (MINOR-1 re-marking is not a no-op — fresh marker minted + old orphaned per
       mapSet update on cell-backed V; pin the linked() guard executor.cpp:678–680
       already uses. MINOR-2 fresh-link valueCell arm cite :3749–3751 should be
       :3745–3748. MINOR-3 deep-marks write paths name std:meta.set_value (no such
       verb) and link-encoded set_values/set_var; enumerate real payload-write sites.
       MINOR-4 discipline lacks the clearing half — scalar overwrite of a marked slot
       leaves a stale mark → bogus harvest/restate (executor.cpp:631–639 idiom);
       state the converse or restrict to type-fixed containers. MINOR-5 companion
       P39 row "Scalar discriminator" + plan :968 parenthetical should say emit
       channel — scalarType() misclassifies Unit and nullopts most admitted types)
```
