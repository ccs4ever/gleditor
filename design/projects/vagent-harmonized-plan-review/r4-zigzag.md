# Round 4 critique: Xanadu / ZigZag Purist

**Review Target**: `design/vagent-harmonization-and-missing-features-implementation-plan.md`
(governs P26–P38)\
**Companion**: `design/vagent-metacircular-missing-features.md` §7–§9\
**Paths**: all paths repo-root-relative; code citations verified against the worktree
(`vortex_stdlib.cpp:99–139, 3070–3111, 3677–3856, 3926–3930, 6689–6857, 7224–7300`;
`lineage.cpp:84–188, 240–357, 455–486`; `relocation_marks.hpp:43–114`;
`manifold.hpp:154–158`; `arena_manifold.cpp:1405–1435, 1844–1865`;
`checker.cpp:694–699, 719–772, 2496–2529`; `parser.cpp:437–461`;
`foreign_op_handle.hpp:24–25`).
**Tally**: 0 BLOCKING, 1 MAJOR, 5 MINOR.

______________________________________________________________________

## 1. Round 3 Finding Dispositions

- **Z3-01 (`CellRef` key persistence incomplete) — PARTLY.** Sub-point (b), the
  restatement sweep, is now specified and verified (§2 below). Sub-points (a) and
  (c) are *not* resolved: the plan names an on-arena encoding but still never says
  how `mapSet` learns a key is cell-typed, and — new this round — the canonical key
  type `CellRef` is not a type the checker can produce or even validate. Carried
  forward as **Z4-01 (MAJOR)**.
- **Z3-02 (`Opt<T>` aliasing/fan-in) — RESOLVED.** Track 3B item 3 (plan lines
  571–586) now specifies snapshot semantics — "each `Opt` materialization wraps a
  *fresh* `"Some"` term cell" against the verified in-place `writeValue` mutation
  (`vortex_stdlib.cpp:3744`) — and the fan-in precondition — "`ArenaManifold::link`
  *displaces* rather than refuses (`arena_manifold.cpp:1405–1435`), legal only when
  `v` is unranked or freshly copied; materialization copies scalars and re-`refCell`s
  cell values". Both halves verified against live code; discriminator remains head
  text/arity via `Find`/`Linked`, no `tag` field (§2).
- **R3 MINORs**: MINOR-4 (spawn/restate seam) RESOLVED — Track 4D item 2 (lines
  872–877) mandates native `zigzag::promote` retaining `Promoted`. MINOR-5 (manifest
  scope) RESOLVED — Track 1E item 1 (lines 335–344) now says "every dimension the
  image's ops reference", i.e. edge-complete. MINOR-1 (producer coverage), MINOR-2
  (`-d.grab` uplink), MINOR-3 (`#MAP_GET` return channel) carried — see §4.

______________________________________________________________________

## 2. Purist Verification of the Fixes (Passed Checks)

The new claims were audited against the live tree before the findings:

- **The `int64` slot channel is purist-clean — the discriminator is a link, not
  payload bits.** `refCell` (`relocation_marks.hpp:80–86`) mints
  `makeScalarCell(int64(referent))` and marks *that slot* via
  `markCellRelocation` — a `+d.mesh.relocation → "cell"` edge on a dedicated
  dimension (`foreign_op_handle.hpp:24–25`). `relocationTarget`'s contract is
  explicit: "Integer shape alone does not declare a reference"
  (`relocation_marks.hpp:43–44`). The mark is graph structure — the designed
  channel — not a sentinel, reserved value, or tag smuggled into payload bits.
  Degree check: the marked slot gains one POS occupant on one more dimension;
  2-degree is per-dimension, so `+d.values`/`+d.step`/`+d.left`/`+d.right`/
  `+d.height`/`+d.mesh.relocation` coexist legally. This is exactly the R6/R8
  discipline, not the defect class Z3 flagged.
- **`harvestRelocationTargets` + restate is the correct machinery, correctly
  cited.** `zzPromote` (`vortex_stdlib.cpp:7267–7300`) holds `promoted` in hand
  before returning only `version.str()`; the twin map is `promoted->arena[i] →
  promoted->cells[i]` (`arena_manifold.hpp:300–310`), and the restate writes
  `Store::setValue(version, twinSlot, …, Int64, twinTarget)` — the
  `exportImageToStore` precedent (`:6846–6857`) and the `restateRefSlots`
  marked-slot sweep (`lineage.cpp:184–186`, `restate` lambda `:153–167` handles
  both `Int64` and `OpHandle` kinds). `ephemeralBit` (`manifold.hpp:154`) does make
  an un-restated ephemeral payload miss deterministically — the plan's causal
  claim is accurate.
- **Promote-path coverage is now complete for the stated scope.** The turn-boundary
  path (`regenesisCycle`, `lineage.cpp:476–486`) already runs
  `restateScopeArms` + `restateRefSlots`, whose marked-slot sweep is
  arena-wide — any `refCell`-marked map key is covered there. `seedProgramImage`
  (`:284–296, 353–355`) and `exportImageToStore` (`:6753–6857`) already restate.
  The residual was `zzPromote` alone — now specified — plus spawn image, which
  Track 4D routes through native `zigzag::promote` + P16 restatement.
- **`#MAP_GET`'s term-cell channel is convention-consistent.** Cells crossing
  `VortexStdLib::call`'s `std::vector<CellValue>` boundary ride as `int64` indices —
  the `#MAP_CREATE` (`:3072`) / `mapRoot` decode (`:2859`) idiom. Returning
  `int64(noneCell)`/`int64(someCell)` matches it. (The *argument*-side ambiguity
  this creates is Z4-01, below.)
- **Sweep-home layering is acceptable; `relocation_marks.hpp` is the right primary
  home.** It sits at `common/xanadu/` in `namespace xanadu`, is the marks authority,
  and is already included by both consumers (`vortex_stdlib.cpp:24`,
  `lineage.cpp:16`). The read-side helpers (`markedRelocationSlots`,
  `relocationTarget`, `harvestRelocationTargets`) need only `ArenaManifold` — no
  `VortexCore` — so the sweep can live there without new dependencies. A
  `zigzag/` helper is *not* a layering violation either — `zigzag/` already
  includes `foreign_op_handle.hpp` (`arena_manifold.cpp:14`), which owns the mark
  constants — but `relocation_marks.hpp` itself pulls in `vortex_core.hpp` for the
  mint-side helpers, so a zigzag home would require splitting the read side down.
  See MINOR-2.
- **`Opt<T>` encoding remains sentinel-free.** `none` = nullary `"none"` cell,
  `Some(v)` = unary `"Some"` + `+d.step → v`; discriminator is head text/arity via
  `Find`/`Linked`, matching `marshalTerm`/`beliefTermEquals` discipline. Fresh-cell-
  per-materialization also makes `Opt` equality structural (two mints of
  `Some(5)` compare equal), so snapshot semantics do not break `==`.

______________________________________________________________________

## 3. New Findings

### 1. (§2.3 item 5, §4.1 item 1, §4.2 item 1, §5.3 item 5, §7.1, §8 P37)
`CellRef` keys are still unimplementable — the type is unproducible and the
boundary trigger is unspecified

**Problem:** The R4 fix specifies the *storage* encoding (marked `int64` slot via
`refCell`) and the *persistence* machinery (harvest + twin restate), but two gaps
keep `CellRef` keys — and cell-typed values — from actually working:

**(a) `CellRef` is not a type the checker can produce or validate.** The canonical
key set is `K ∈ {Str, Int, Bool, CellRef}` with "`MicroVersion` and generic `Cell`
keys are **rejected**" (plan lines 243–247). Against live code:

- `"CellRef"` appears exactly once in the checker — as a dead string in the map-key
  allowlist (`checker.cpp:2522`). No builtin returns it (every cell builtin is
  `named("Cell")`, `checker.cpp:1105–1181`), no `Type{"CellRef"}` is constructed
  anywhere, and `Parser::type()` (`parser.cpp:437–461`) can only produce it via an
  explicit annotation — which `validateType` then **rejects**: the `scalars`
  whitelist (`checker.cpp:754–757`) contains `"Cell"` but not `"CellRef"`, so
  `x: CellRef` or `Map<CellRef, V>` fails "unknown type 'CellRef'".
- `Cell` is the sole cell type, and `Cell`/`CellRef` do **not** unify —
  `compatible` falls through to `subtype` (`checker.cpp:719–745`), which is name
  equality plus `Event` inheritance only (`:694–699`).

Narrowing `checker.cpp:2520–2526` "accordingly" therefore rejects `Cell`-typed keys
(the only cell keys any expression can have) while admitting `CellRef`-typed keys
(none can exist): **no cell-typed map key can ever typecheck**, and the entire
`refCell`/harvest/restate machinery becomes unreachable spec. Either `CellRef` is
the spec's name for the landed `Cell` type — in which case the plan must say "admit
`Cell` keys" and drop the rejection — or it is a new distinct type, which the plan
must specify (syntax, checker rules, relation to `Cell`). As written the two
spellings are contradictory.

**(b) `mapSet` still cannot discriminate a cell-ref key from an `Int` key.** This
is the R3 question, still unanswered. `CellValue` is
`variant<string, double, int64_t, bool>` (`vortex_core.hpp:30`) — no `CellRef`
alternative. `#MAP_SET` receives `args[1]`/`args[2]` as `CellValue`
(`vortex_stdlib.cpp:3074–3082`); `mapSet` mints `makeScalarCell` for *every* non-`Str`
key (`:3716–3725`, `:3756–3765`, `:3787–3796`) — a `Cell`-typed key arrives as
`CellValue(int64(cellIndex))`, indistinguishable from `CellValue(int64(42))`. The
plan's answer — "`CellRef` keys ride the established `int64(cellRef)` slot channel
… with `refCell` marks on the referent" (lines 249–252) — names the *payload*
convention, which `Int` keys already ride identically. It does not name the
*trigger*: who decides `refCell` vs `makeScalarCell`? The options R3 listed — a
`CellValue` alternative, a dedicated op/signature, an explicit tag, or
type-directed lowering (Track 4C item 5 lowers all `map[key] := val` uniformly to
`std:map:set`, line 849) — are all still absent. Value-based discrimination
(`isEphemeral && contains`) remains the rejected heuristic: it misclassifies
legitimate `Int` keys ≥ 2³¹.

**(c) Cell-typed values inherit both gaps.** `map[k] := v` with `v : Cell` crosses
as `CellValue(int64(cellIndex))`; `valueCell` (`:3926–3930`) writes it unmarked via
`writeValue`. "Same restatement sweep covers them" (lines 258–259) is true only
*if* the slot is marked — and marking needs the same unspecified type trigger at
the value position.

**Fix:** State the `Cell`/`CellRef` relationship (one type, two spellings — most
likely — or a new type with its specification), then name the discrimination
channel. The purist-clean options: (i) `CellValue` gains a `CellRef` alternative so
`mapSet`/`valueCell` see the type at the boundary; (ii) type-directed lowering
emits a cellref-keyed `std:map` variant (`#MAP_SET_REF` or a key-kind argument)
driven by the checker's `K`; (iii) the caller pre-mints the key cell via an
exposed `refCell` op and `mapSet` accepts a pre-minted key cell. Whichever is
chosen, the on-arena encoding already specified (marked `int64` slot) is correct —
do **not** solve it by inspecting payload bits, which would smuggle the
discriminator into the value channel and forfeit `relocationTarget`'s
"integer shape alone does not declare a reference" invariant.

______________________________________________________________________

## 4. Minor Findings

1. **`Opt<Cell>` unwrap result unspecified.** "Materialization … re-`refCell`s cell
   values" (plan line 585) makes `Some`'s `+d.step` child a marked slot holding
   `int64(v)` — but what `opt?`/unwrap yields for `Opt<Cell>` (the refCell slot
   itself vs the referent's content) is unstated, and Track 4C lowering needs it.
2. **Pin the sweep home; note the read-side split.** "`relocation_marks.hpp` or
   zigzag helper" (P37 row, line 1047) should name `relocation_marks.hpp` — it is
   the marks authority and already linked by `vortex_stdlib.cpp`. If a `zigzag/`
   helper is preferred instead, the read-side functions must move down *without*
   `vortex_core.hpp` (which `relocation_marks.hpp` includes for the mint-side
   helpers). Either way, factor the generic marked-slot sweep out of vagent-local
   `restateRefSlots` (`lineage.cpp:184–186`) so `zzPromote`, `seedProgramImage`,
   and `exportImageToStore`'s hand-rolled variant (`:6784–6857`) share one
   implementation rather than three divergent copies.
3. **"`refCell` marks on the referent" misnames the marked cell** (plan line 252).
   `refCell` marks the *slot* — the minted `Int64` cell holding `int64(referent)`;
   the referent is what `harvestRelocationTargets` promotes and the twin map
   restates *to*. Mark and referent are distinct cells; the whole mechanism turns
   on which carries the mark.
4. **(carried) `#MAP_GET` return channel still implicit.** Plan lines 577–579 and
   251–252 assert term cells cross "the `int64(cellRef)` slot channel" but neither
   Track 3B item 3 nor Track 4C states explicitly that `#MAP_GET`'s result is
   `int64(termCellIndex)` requiring deref-as-cell at lowering (the `#MAP_CREATE`
   convention, `vortex_stdlib.cpp:3072`).
5. **(carried) AVL walk-up still omits `-d.grab`.** Plan lines 266–267 are
   unchanged: "parent backlinks already exist via `-d.left`/`-d.right`" misses the
   BST root's uplink (`-d.grab → mapRoot`); walk-up must test `-d.left`, `-d.right`,
   and `-d.grab`, and `consumeWork` must cover `d.height` scalar `writeValue`s, not
   only link ops.

______________________________________________________________________

## 5. Verdict

The Round 4 fixes are substantially correct where they landed: the `Opt<T>`
snapshot/fan-in specification is complete and verified, the restatement sweep is
the right machinery on the right path, the `int64` slot encoding is purist-clean
(discriminator as mark-link, not payload bits), and the sweep home respects the
layering. However, `CellRef`-key persistence remains unimplementable as written:
the canonical key type is one the checker cannot produce or validate (`CellRef`
appears only as a dead allowlist string while `Cell` — the sole cell type — is
"rejected"), and `mapSet` still has no specified way to distinguish a cell-ref key
from an `Int` at the `CellValue` boundary. Cell-valued entries inherit both gaps.
One focused revision — name the `Cell`/`CellRef` relationship and the boundary
channel — closes it.

```text
VERDICT: REVISE
BLOCKING: 0
MAJOR: 1 (Z4-01 CellRef-key persistence still incomplete: unproducible key type
       + unspecified boundary discrimination; cell-values inherit)
MINOR: 5 (Opt<Cell> unwrap, sweep-home pinning, refCell phrasing,
       #MAP_GET channel explicitness, AVL -d.grab uplink)
```
