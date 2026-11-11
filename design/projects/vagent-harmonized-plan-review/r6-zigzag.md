# Round 6 critique: Xanadu / ZigZag Purist (final verification)

**Review Target**: `design/vagent-harmonization-and-missing-features-implementation-plan.md`
(governs P26–P38)\
**Companion**: `design/vagent-agent-language.md` §10.4 (P27 `std:zigzag` surface)\
**Paths**: all paths repo-root-relative; code citations verified against the worktree
(`vortex_stdlib.cpp:99–139, 3070–3104, 3677–3856, 3926–3930, 6764–6857, 7225–7300, 5844+`;
`vortex_core.hpp:30, 58–59`; `vortex_core.cpp:201–253`; `arena_manifold.cpp:1405–1435,
1799–1968`; `arena_manifold.hpp:300–310`; `dim_vector.hpp:21–22`; `manifold.hpp:154–158`;
`relocation_marks.hpp:43–44, 66–114`; `lineage.cpp:129–188`; `checker.cpp:694–699, 719–745,
754–757, 1020–1082, 1087–1153, 3470–3483`; `decls.cpp:270–323, 470–529, 1169–1204`;
`compiler.cpp:269–279, 938–1158, 2440–2559`; `executor.cpp:835–837, 1078–1092`;
`agent-language.md:1986–2005`).
**Tally**: 0 BLOCKING, 2 MAJOR, 1 MINOR (carried).

______________________________________________________________________

## 1. Round 5 Finding Dispositions

- **Z5-01 (`V = CellRef` admitted without a mark channel) — RESOLVED.** Track 1C
  item 5's fourth bullet (plan lines 281–288) now reads "Restrict `V` to
  `CellValue` scalars for Phase 1" with `V ∈ {Str, Int, Float, Bool}` — verified
  as exactly the four alternatives of `CellValue`
  (`std::variant<std::string, double, std::int64_t, bool>`,
  `vortex_core.hpp:30`; string→Str, double→Float, int64→Int, bool→Bool).
  `CellRef`/compound values rejected with `TypeMismatch`, deferred post-Phase-1
  alongside map deletion and deletion-side marks. Every cited mechanism verifies:
  `valueCell` (`vortex_stdlib.cpp:3926–3930`) does `makeCell` + `writeValue`
  with no `markCellRelocation`; `#MAP_SET` args arrive as `CellValue`
  (`:3074–3082`); `link` displaces per-dimension (`arena_manifold.cpp:1405–1435`,
  `displacedUs`/`displacedIt` + reciprocal `setOneSide` clears — a shared
  referent would lose its `-d.values` reciprocal, exactly as the bullet argues);
  `Map<Str, CellRef>` under `K≠CellRef` does emit plain `std:map:set` per the
  Track 4C clause that dispatches on `K` only. This is the drop-`CellRef`-from-`V`
  horn of my R5 fix, correctly taken.
- **R5 MINOR-1 (Track 4C lowering stale vs `*_ref` dispatch) — RESOLVED.** Track
  4C item 5 (plan lines 894–896) now carries the type-directed clause: "when the
  checker's `K` is `CellRef`, emit the `std:map:*_ref` sibling ops of Track 1C
  item 5 instead (`set_ref`/`get_ref`/`has_ref`/`keys_ref`), never the generic
  `CellValue` path." Matches the Track 1C spec verbatim.
- **R5 MINOR-2 (`CellRef` producibility bridge unnamed) — PARTLY.** The bridge is
  now named — `std:zigzag` into the import allowlist (`checker.cpp:3474–3476`,
  verified: admits only `std:agent`/`std:goal`/`std:meta`) plus signature-table
  registration per §10.4 (`agent-language.md:1992–1996`; `make_cell`→`CellRef`
  at `:1992`, `resolve_dim`→`CellRef` at `:1996`, `promote` at `:1997` — one line
  outside the cited span, trivial). But the clause is checker-scoped only; the
  lowering/dispatch half my R5 fix named ("qualified-call lowering/dispatch") is
  still unscheduled → **Z6-02 (MAJOR)**.
- **R5 MINOR-3 (gratuitous `Float` exclusion from `V`) — RESOLVED.** `Float` is
  in `V`; `writeValue`/`valueCell` already store `double`
  (`vortex_stdlib.cpp:227–231`, `:3926–3930`).
- **R5 MINOR-4 (sweep must be the generic marked-slot tail + post-restate repoint)
  — RESOLVED.** New "Sweep ordering" bullet (plan lines 289–292) specifies both:
  `restateRefSlots` early-returns at `lineage.cpp:149–152` when any of
  `d.refs`/`d.recipe`/`d.ref`/`d.refFor`/`d.step` is absent — before the
  `markedRelocationSlots` sweep at `:186` — so the `relocation_marks.hpp` home
  needs a dims-agnostic entry point; and `repointCurrentVersion` must run after
  the restates, with `zzPromote`'s current repoint at `vortex_stdlib.cpp:7298`
  correctly cited (it precedes any future restate insertion; `exportImageToStore`'s
  restates demonstrably move the head, `:6846–6857`). Accurate on both counts.
- **R5 MINOR-5 (AVL walk-up omits `-d.grab`; `consumeWork` omits `d.height`
  writes) — CARRIED.** Plan lines 299–302 are unchanged: "parent backlinks
  already exist via `-d.left`/`-d.right` reciprocal links" still misses the root
  key cell's uplink — `mapRoot +d.grab → root` (`vortex_stdlib.cpp:3729`) gives
  the root `-d.grab → mapRoot` by reciprocity, and the walk-up has no stated
  termination there; "`consumeWork` per link/unlink" still omits fuel for
  `d.height` scalar `writeValue`s. See §4.

______________________________________________________________________

## 2. Purist Verification of the Fixes (Passed Checks)

Beyond the dispositions above, the new spec text was audited line-by-line
against the live tree:

- **`CellValue` scalar claim is exact.** `V ∈ {Str, Int, Float, Bool}` covers
  all four `std::variant` alternatives (`vortex_core.hpp:30`); there is no
  compound `CellValue` alternative, so "scalar variants" is precise, and
  `CellRef`/`Cell`/`MicroVersion` values are correctly outside `CellValue`
  entirely — rejected at the type layer with `TypeMismatch`, not at runtime.
- **`valueCell` unmarked-write claim verified.** `valueCell`
  (`vortex_stdlib.cpp:3926–3930`) allocates `makeCell()` then `writeValue`s —
  no `markCellRelocation`, so a `CellRef` payload would ride the int64 slot
  unmarked: `harvestRelocationTargets` (`relocation_marks.hpp:106–114`) scans
  only `markedRelocationSlots` (`:89–103`, the `+d.mesh.relocation → "cell"`
  edge minted by `refCell`/`markCellRelocation`, `:66–86`), and
  `relocationTarget`'s contract — "Integer shape alone does not declare a
  reference" (`:43–44`) — means nothing would ever restate it.
  `ephemeralBit` (`manifold.hpp:154–158`) makes the stale payload a
  deterministic post-reload miss. The causal chain in the bullet is accurate.
- **Direct-link rejection verified.** `ArenaManifold::link` displaces rather
  than refuses (`arena_manifold.cpp:1405–1435`): setting `+d.values → referent`
  would clear the referent's existing `-d.values` occupant — corrupting sibling
  map entries sharing the referent. `refCell`'s fresh-marked-slot design
  (`relocation_marks.hpp:80–86`) exists precisely because of this; the bullet's
  "direct-link values aren't a fallback" is correct.
- **Sweep-ordering cites verified.** `restateRefSlots`
  (`lineage.cpp:129–188`) early-returns `version` at `:149–152` when the
  vagent-emitter dims are absent — the `markedRelocationSlots` tail at `:186`
  is unreachable in non-vagent arenas, so copying it verbatim into `zzPromote`
  would skip marked slots entirely. The dims-agnostic-entry-point requirement
  is real, and `relocation_marks.hpp` is already included by both consumers
  (`vortex_stdlib.cpp`, `lineage.cpp`). `zzPromote` (`:7267–7300`) holds
  `promoted` and currently repoints at `:7298` with no restatement at all —
  "repoint after the restates" is the right ordering (`setValue` appends move
  the head; `exportImageToStore` verifies exactly this at `:6852–6857`).
- **Import-allowlist cite verified.** `checker.cpp:3474–3476` admits exactly
  `std:agent`/`std:goal`/`std:meta`; `checker.cpp` contains zero `zigzag`
  references — "no zigzag signature table or dispatch in the vagent frontend
  today" is accurate. The `std:hypertime` qualified-call table
  (`checker.cpp:1042–1081`) is the correct precedent shape (per-import
  `selected`/`qualified` scan → `builtin(...)` rows).
- **P37 register row mirrors the fixes** (plan line 1094): `K ∈ {Str, Int, Bool,
  CellRef}` with the real-type + `*_ref` + `refCell` persistence story; `V`
  restricted to `{Str,Int,Float,Bool}` Phase 1 with the value-side-marks
  deferral; `MicroVersion`/`Cell` keys rejected. Consistent with Track 1C.

______________________________________________________________________

## 3. New Findings

### 1. (§2.3 item 5 "Restatement sweep"/"Sweep ordering" bullets; §7.1 P37 row)
`CellRef` key payloads are the BST's sort key, and restatement rewrites them —
promotion does not preserve their order, so the persisted tree can violate its
own sortedness

**Problem:** The spec's persistence story for `K = CellRef` is: `*_ref` ops mint
key slots via `refCell()` (`makeScalarCell(int64(referent))` + relocation
mark), `harvestRelocationTargets` promotes the referents, and the marked-slot
tail restates each slot's payload to `twinOf(referent)` — the *persistent
position* (`lineage.cpp:153–167` shape; `exportImageToStore:6846–6851` writes
`int64(target)` the same way). Two orderings are in play and the plan never
reconciles them:

- **BST order** is decided at insert time by `compareCellValues` on the
  payload int64 (`vortex_stdlib.cpp:105–110`) — i.e., by *referent ephemeral
  index* (`dim_vector.hpp:21–22`: `CellRef = DimRef = uint32_t`; ephemeral refs
  carry `ephemeralBit`, `manifold.hpp:154`).
- **Restated payload order** is the referent's *promotion position*, assigned
  in `mintOrder` — the BFS *discovery* order of `promote`
  (`arena_manifold.cpp:1808–1869` builds `order` by frontier walk;
  `mintOrder` preserves it minus deferred `OpHandle`s, `:1874–1916`). Referents
  enter via `extraRoots` in `markedRelocationSlots` scan order
  (`relocation_marks.hpp:95` iterates `arena.cells()` — slot allocation order =
  key insertion order), or earlier via the root walk — neither is referent
  allocation order.

Concrete divergence: allocate `a` (ephemeral 100), `b` (101); insert `m[b]`
then `m[a]` — BST puts `a` left of `b` (100 < 101). Slot scan order is
`[slot_b, slot_a]` → referents promote `b` before `a` → positions `p_b < p_a` →
restated payloads claim `p_a > p_b` on the left and `p_b < p_a` on the right —
inverted. After reload the arena presents payloads = positions under a tree
whose `d.left`/`d.right` links still encode ephemeral-index order: `mapGet`/
`mapHas` descent compares position-payloads while walking ephemeral-ordered
links → wrong turns → **deterministic miss of an existing key**, and a
post-reload `mapSet` attaches by the same wrong comparisons, entrenching the
inversion. In-session everything is consistent (payloads stay ephemeral); the
corruption is born exactly at the promote+reload boundary the machinery exists
to cross. Iteration (`keys_ref`, `for (k,v) in map`) survives — it walks
`+d.step` rank, never comparing — which is why "survive promote" can look
verified while lookup is broken.

**Fix (one clause, either horn):** (a) specify `*_ref` key ordering by a
promotion-stable surrogate — e.g., order by referent *content* where the
referent bears text (the `make_cell("k")` case the tests will use), falling
back to a documented session-scope rule for contentless referents; or (b)
declare `Map<CellRef,V>` lookup session-scoped for Phase 1 — post-restate the
map guarantees structural survival and rank-order enumeration
(`keys_ref`/`for`-iteration yielding persistent-position keys), while binary
lookup is guaranteed only within the building arena session — mirroring the
"map key deletion deferred beyond Phase 1" caveat style, and narrowing the P37
test row to "CellRef keys survive promote" = survive *enumerably*, with
get-after-reload either specified-via-(a) or explicitly out of scope. Silent
wrong-answer on the flagship persistence claim is not an acceptable default.

### 2. (§2.3 item 5 first bullet; §8 P27/P37 rows)
The `std:zigzag` producibility bridge is checker-only — 5 of 6 registered
signatures have no lowering or dispatch path, and `make_cell` works only by
name collision

**Problem:** The clause adds `std:zigzag` to the import allowlist
(`checker.cpp:3474–3476`) and registers `make_cell`, `resolve_dim`, `text_of`,
`set_text`, `set_value`, `promote` in the checker signature/builtin table. That
makes the calls *type-check*. Nothing schedules them *running*:

- `resolve_dim`, `text_of`, `set_text`, `set_value`, `promote` are in no
  verb/builtin table: `metaVerbNameOf` matches only the `kVerbs` name set
  (`decls.cpp:270–311` — `make_cell` is a member at `:301`, the other five are
  absent), `isBuiltinCall` likewise (`compiler.cpp:269–279`), and every other
  callee refuses — `decls.cpp` host-verb path degrades to a stub segment
  (`:1196–1204`), scalar `preflight` refuses "scalar lowering resolves calls
  only against member `def`s" (`compiler.cpp:1127–1131`) or "only the 'run'
  special form" (`:1155–1158`). These five are **check-only phantoms**:
  `let d := resolve_dim("d.left")` passes the checker, then dies at lowering.
  The clause's own justification — "without this `Map<CellRef,V>` stays
  declarable-but-uninhabitable" — remains true one level down for every
  producer but one.
- `make_cell` executes only *accidentally*: the bare name collides with the
  `std:meta` verb (`kVerbs` `decls.cpp:301` → `meta:make_cell` host step →
  `executor.cpp:1078–1092`, which maps string args to `arena.makeCell(text)`
  and returns `int64(cell)`) *and* with the scalar compiler's builtin emit
  (`compiler.cpp:2468–2488`, `New`+`Value` ops — for a `Str` arg `writeValue`'s
  string arm lands content spans, `vortex_core.cpp:241–250`, so it converges
  for the spec'd `Str` signature). `metaVerbNameOf`/`isMetaCall` fire on the
  bare name with **no import check** (`decls.cpp:313–327`) — the path exists
  because the name was already taken, not because `std:zigzag` was wired. If
  both `std:meta` and `std:zigzag` are imported, unqualified `make_cell`
  resolves to whichever `functionType` block runs first (`checker.cpp:1098`
  meta block vs the new zigzag block) — `Cell` vs `CellRef` — and the plan
  specifies no precedence.
- Two of the six §10.4 signatures reference types absent from the checker's
  vocabulary: `set_value(cell: CellRef, value: CellValue)` and
  `promote(...) -> Result<MicroVersion, ZigzagError>` (`agent-language.md:1995,
  1997`). `validateType`'s scalars whitelist (`checker.cpp:754–757`) contains
  neither `CellValue`, `Result`, nor `ZigzagError`; builtin rows construct
  `Type`s directly so the table *can* carry them, but user annotations and any
  `compatible`/`subtype` reasoning over `Result<MicroVersion, ZigzagError>`
  have no defined meaning — the same `Result<T,E>` gap `std:io`'s
  `read_file`/`read_stdin` (`agent-language.md:1961–1962`) will hit next.
  Map them (`CellValue`→`any`, `Result`→`Opt`) or extend the vocabulary —
  unspecified either way.
- This is not hypothetical scheduling debt: invariant 1 names
  `std:zigzag:promote` as *the* promotion path (plan line 91), the P26/P27 test
  row expects `make_cell`/`text_of`/`promote` to "work without sentinels"
  (line 1055), and Track 4D routes spawn through *native* `zigzag::promote`
  precisely because the stdlib surface is incomplete (lines 920–924). The
  `std:hypertime` precedent shows the plan knows the full pattern — signature
  table now (`checker.cpp:1042–1081`), lowering later (Track 4E item 3) — but
  no track schedules zigzag's lowering half.

**Fix (one clause in the same bullet, mirrored in P27/P37 rows):** name the
execution path. Either (a) extend the meta-verb mechanism — a `zigzag:` verb
family in `decls.cpp`'s `kVerbs`/`mintHostStep` plus `executor.cpp` dispatch to
the landed `zz*` impls/`#ZZ_*` ops (`vortex_stdlib.cpp:5844+`, `:2899–3012`),
with qualifier-aware dispatch so `std:zigzag:make_cell` cannot collide with
`std:meta:make_cell`; or (b) schedule qualified-call lowering in Track 4C/4E
the way hypertime calls are — `std:zigzag:<fn>` → `#ZZ_*` opcode emission —
plus the `CellValue`/`Result` type-vocabulary decision. Until then the bridge
makes `Map<CellRef,V>` type-inhabitable but leaves `resolve_dim` and four
siblings unexecutable.

______________________________________________________________________

## 4. Minor Findings

1. **(carried) AVL walk-up still omits `-d.grab`; `consumeWork` still omits
   `d.height` writes** (plan lines 299–302): the root key cell's parent is
   `mapRoot` via `-d.grab` (`mapRoot +d.grab → root` minted at
   `vortex_stdlib.cpp:3729`; reciprocity gives `root -d.grab → mapRoot`) — the
   `-d.left`/`-d.right` backlinks terminate one level below the root, so the
   stated walk-up has no specified stop condition; and fuel must cover the
   `d.height` scalar `writeValue`s rotations perform, not only link/unlink ops.

______________________________________________________________________

## 5. Verdict

The R6 revision lands the R5 MAJOR correctly: `V` is now honestly restricted to
the four `CellValue` scalars with `CellRef`/compound values rejected
`TypeMismatch` and deferred — every cite in the bullet verifies against live
code (`valueCell:3926–3930`, `CellValue:vortex_core.hpp:30`,
link-displacement `arena_manifold.cpp:1405–1435`), the Track 4C `*_ref`
dispatch clause mirrors Track 1C, the sweep-ordering bullet correctly names the
`restateRefSlots` early-return (`lineage.cpp:149–152`) and the
repoint-after-restate requirement (`:7298`), and the P37 row mirrors all of it.
But verification surfaced two new holes in the same persistence story: the
`CellRef` *key* payload is the BST sort key, and the specified restatement
rewrites it to promotion positions that discovery-order minting does not keep
sorted — a promote+reload can silently break lookup on the flagship key type;
and the producibility bridge schedules only the checker's half, leaving
`resolve_dim`/`text_of`/`set_text`/`set_value`/`promote` type-checkable but
unexecutable (refused at `compiler.cpp:1127–1131`/`:1155–1158`) while `make_cell`
survives on a pre-existing name collision. Both fixes are one clause each —
a session-scope-or-stable-surrogate statement for `CellRef` keys, and a named
lowering/dispatch path (or explicit deferral) for the zigzag call surface.

```text
VERDICT: REVISE
BLOCKING: 0
MAJOR: 2 (Z6-01 CellRef-key restatement can invert BST sort order —
       promote mints in discovery order, payloads are the compareCellValues
       sort key, post-reload lookup misses; fix via stable surrogate or
       documented session-scope. Z6-02 std:zigzag bridge is checker-only —
       no lowering/dispatch for 5/6 signatures, make_cell works by name
       collision, CellValue/Result types unspecified; name the exec path)
MINOR: 1 (carried: AVL walk-up omits -d.grab root uplink; consumeWork omits
       d.height writeValue fuel)
```
