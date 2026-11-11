# Round 4 Critique: System Architect

**Target**: `design/vagent-harmonization-and-missing-features-implementation-plan.md` (P26–P38,
Phases 1–6, post-R3-disposition revision)

**Repository Root**: `/data/git/gleditor-restore/.worktrees/metacircular-compiler` — all paths
below are relative to that root.

**Round 4 Protocol**: Re-verify the two R3 MAJOR dispositions (Track 4D image-cache ownership,
Track 4B deliberation-vs-`faultIntention` ordering) against the live tree; confirm the four R3
MINORs; audit the new edits for architectural regressions — widened register file spans (P29
mesh/vortex files, P37 `relocation_marks.hpp` restatement home, P36 frontend files for
`GoalPattern`), the `CellRef`-key int64-slot + `refCell`/restate encoding vs the
`CellValue` variant, and the `d.height` third genesis dimension.

Tally: 0 BLOCKING, 0 MAJOR, 5 MINOR.

______________________________________________________________________

## 1. Disposition of Round 3 Findings

- **MAJOR F1 (image-cache lifetime vs non-owning `ActorLineage.base`) — RESOLVED.** Track 4D
  item 4 (lines 885–893) now mandates `std::shared_ptr<const Manifold>` cache entries (the
  `Space::ownedManifold` idiom, `arena_manifold.hpp:87`) *and* requires the shared ownership be
  "carried into the spawned actor's lineage/context," naming all three former hazards by name —
  LRU eviction, `unordered_map` rehash moves (`rebuildManifold` returns by value), and
  arena-mark-tied residency ("marks govern cells, not `Manifold`s"). Verified against the tree:
  `ActorLineage.base` is `const Manifold *` (`mesh_actor.hpp:120`), consumed by
  `WorkerContext(lineage->base, lineage->reader)` (`mesh_actor.cpp:191–193`) whose arena stores
  `base_` raw (`arena_manifold.hpp:855`, contract "@p base must outlive this" `:324–327`); the
  codebase's own pinning precedent is `RegenesisResult::fold` as
  `std::unique_ptr<Manifold>` (`lineage.hpp:205–207`). The fix closes every R3 escape route:
  shared ownership held by actor-lifetime state (the retained `WorkerContext`/actor record —
  the transient `std::optional<ActorLineage>` spawn parameter cannot satisfy "the spawned
  actor's" reading) keeps `base_` alive for the child's whole life; multiple children sharing
  one cached image each hold a reference, so cache eviction drops only the cache's own ref;
  `const Manifold` matches the read-only COW fallthrough (`worker_context.hpp:14–18`). P29
  register row (line 1039) and the Dynamic Spawning test row (line 1014) both record the
  shared-ownership contract.
  No new lifetime hole: `ActorLineage` aggregate init `ActorLineage{fold.get(), &lineage}`
  (`main.cpp:256, 288`) stays source-compatible with an added defaulted member, `<memory>` is
  already included (`mesh_actor.hpp:12`), and `Manifold` is already reachable via
  `worker_context.hpp`.
- **MAJOR F2 (deliberation vs `faultIntention` ordering) — RESOLVED.** Track 4B item 5 (lines
  798–803) now states the ordering outright: "deliberation runs *before* any fault is recorded —
  on an untried-arm match the re-arm **replaces** the `faultIntention` call entirely (no
  `PlanFailed` event, no `faults++`/`faulted`/`blocked_until` write at `executor.cpp:766–781`) …
  `faultIntention` runs only when `selectClause` finds no untried arm, after which the existing
  faults-cap ladder (`executor.cpp:3038–3095`, `vagent.max_intention_faults`) escalates toward
  `GoalFailed`." Verified: `faultIntention` does raise persisted `PlanFailed` + `faults++` +
  `faulted`/`ready`/`blocked_until` writes (`executor.cpp:766–781`); the ladder gates on
  `blocked_until > turn` (`:3045`, `:3093`), clears `faulted` for sub-cap retry (`:3091`), and
  raises `GoalFailed` cause `"no_untried_plans"` at the cap (`:3083–3086`) — so the
  fault-then-deliberate reading is now impossible and the exhausted-arms path is pinned to the
  ladder, not a direct raise. The re-arm field writes all have named mechanisms:
  `setIntentionField`/`setIntentionRef` for Int64/refCell fields, the `field("bodyName",
  arena.makeCell(...))` text-cell precedent (`meta.cpp:1454`), `host` = the `goal` field cell
  resolved via the `goalOf` shape (`executor.cpp:2597–2602`, field written `meta.cpp:1444`), and
  `args = intentionArgs(intention)` (`executor.cpp:599–606`). `blocked_until` needs no clearing:
  the ladder guarantees it is expired-or-unset at the `!ok` site (`:3272–3274`), and `faults`
  staying monotonic across successful re-arms is a defensible conservative choice. Termination
  is bounded: `tried` grows monotonically per intention record, so arms exhaust into the
  existing cap.
- **MINOR F3 (rebind dim-resolution / twin-mint) — RESOLVED.** Track 1E deliverable 1 (lines
  342–344) now requires `rebindInstance`'s missing-dim mints to "resolve names through the
  `graftDimension` name-safe order (`vortex_stdlib.cpp:1811–1853`) — a naive `findOrMint` can
  twin-mint on split registries." Exactly the requested fix.
- **MINOR F4 (per-arena image graft cost) — NOT ADDRESSED (carried).** Track 1E (lines 333–355)
  still has no cost-model sentence for per-arena `graftImage` under `StdlibMode::Image`/
  `ImageThenCpp` multiplied by P29 spawn storms. See Finding 1.
- **MINOR F5 (AVL trivia + `Opt<T>` encoding residuals) — PARTIALLY RESOLVED.** The `"Some"`
  capital-S discriminator is now pinned (line 574, matching `checker.cpp:2025`; `"none"`
  lowercase matches `parser.cpp:953`). Still open: AVL leaf-height base case and parent-probe
  order (Track 1C item 6, lines 260–270), and the `none` term-cell minting policy (canonical
  per-arena vs fresh-per-miss — `map.get` misses in loops would allocate per call). See Finding 2.
- **MINOR F6 (Track 4D plumbing preconditions) — MOSTLY RESOLVED.** `boundStore_` threading is
  named (lines 908–910: "wired only on the host path (`vortex_host.cpp:162`) — actor
  `WorkerContext`s never receive it … require threading the bound store through actor context
  creation"); `mayPromote` home named (`mesh_actor.hpp`, lines 903–907); cache bound is "a
  documented setting (cells + manifold count), not a silent constant" (lines 912–913). Residual
  imprecision: "ActorGrant consumption counters" — `ActorGrant` carries maxima only
  (`mesh_actor.hpp:60–74`); consumption is observable via `arena.cellCount()`/VM work budget vs
  the limits installed at `mesh_actor.cpp:198–206`. See Finding 3.

______________________________________________________________________

## 2. New-Edit Regression Scan

### 2.1 Register File Spans — NO Layering Violations, NO Cycles

- **P29** (`adapter.cpp`, `main.cpp`, `executor.cpp`, `mesh_actor.hpp`, `mesh_actor.cpp`,
  `worker_context.hpp`, `vortex_host.cpp`): the mesh/vortex files are the correct homes —
  `ActorGrant`/`ActorLineage` (`mesh_actor.hpp:60–74, 119–122`), authorizer + grant check +
  `immutable` gate (`mesh_actor.cpp:145–193, 837–840`), the two-arg `WorkerContext` ctor
  (`worker_context.hpp:59–64`), and the existing `setBoundStore` wiring point
  (`vortex_host.cpp:160–163`). Dependency direction stays vagent → vortex (`zigzag::vortex::mesh`
  never includes vagent headers — verified `mesh_actor.hpp:3–4`); a `shared_ptr<const Manifold>`
  member needs no new include (`<memory>` at `:12`, `manifold.hpp` via `worker_context.hpp:39`).
- **P37** (`…`, `lineage.hpp`, `relocation_marks.hpp`): the restatement-sweep home is correct.
  `relocation_marks.hpp` sits at `apps/common/xanadu/` in `namespace xanadu`, already included by
  *both* consumers — `vagent/lineage.cpp:16` and `vortex/vortex_stdlib.cpp:24` (which also
  already calls `xanadu::refCell`/`markedRelocationSlots`/`relocationTarget` at `:4296`,
  `:6694–6940`). Adding a `Store&`-taking sweep there needs `store.hpp`; `store.hpp`'s include
  list does not reach `relocation_marks.hpp`, so no cycle. The "zigzag helper" alternative is
  also safe — `zigzag::promote` already takes `xanadu::Store&` (`lineage.cpp:284`). Hoisting
  `restateScopeArms`/`restateRefSlots` out of `lineage.cpp`'s anonymous namespace (`:84–188`)
  into the shared header is precisely what lets `zzPromote` (`vortex_stdlib.cpp:7267–7300`,
  which today consumes only `promoted->version` and drops the twin map) and the spawn path share
  one implementation — no duplicated machinery, no vagent-local dependency from vortex.
- **P36** (`decls.cpp`, `executor.cpp`, `meta.cpp`, `parser.cpp`, `ast.hpp`, `checker.cpp`,
  `resolve.cpp`): all vagent frontend/runtime files; `goalPattern` as an `ExprPtr` AST field
  (Track 2B item 4, lines 441–446) needs no vortex internals. One completeness nit — the row
  omits `ast_clone.cpp`/`r1_ast.{hpp,cpp}`, which every other `ExprKind`/`Decl` field requires
  for deep-clone and marshal coverage (P33's row lists them for the unwrap nodes). Finding 5.
- **P37 `d.height`**: third genesis dimension named consistently (`vortex_core.hpp`
  `SystemDimensions`, `initGenesis`, `kGenesisDimensionNames` at `lineage.hpp:46–53` — the list
  the filing sweep enumerates, `lineage.cpp:363–383`). Dimensions are name-keyed
  (`findDimensionByName`, `zzResolveDim` walks `d.dims` by text), so the addition is additive;
  pre-existing folds pick it up through the idempotent filing sweep before pin/inject — the
  established mint/file → fold → pin → first-resolution ordering.

### 2.2 `CellRef`-Key int64-Slot + `refCell`/restate Design — SOUND at Invariant Level

Verified the three-part spec (Track 1B residual item 3, lines 201–210; Track 1C item 5, lines
241–259; P27/P37 rows) against the machinery:

- **Channel is established**: `CellValue` is
  `std::variant<std::string, double, std::int64_t, bool>` (`vortex_core.hpp:30`) with no
  `CellRef` alternative, and the `#MAP_*` opcode boundary
  already encodes cell references as `int64` args/returns (`#MAP_CREATE` returns
  `int64_t(createMap())`, `#MAP_SET`/`#MAP_GET` read `mapRoot` via `toInt64(args[0])`,
  `vortex_stdlib.cpp:3070–3110`). Riding that channel for keys is consistent, not novel.
- **`refCell` marks close the promote hole**: `refCell` (`relocation_marks.hpp:80–86`) mints an
  `Int64` scalar of `static_cast<int64_t>(ref)` plus a `d.mesh.relocation` mark;
  `harvestRelocationTargets` (`:106–114`) feeds referents into `extraRoots`, and the
  twin-map + `Store::setValue` restate (`restateRefSlots`, `lineage.cpp:129–188`;
  `exportImageToStore` precedent `vortex_stdlib.cpp:6846–6857`) rewrites the Int64 payload to
  the persistent twin — exactly the sweep `zzPromote` currently lacks. `CellRef = uint32_t`
  (`dim_vector.hpp:21`) with `ephemeralBit = 0x8000'0000` (`manifold.hpp:154`) means the int64
  cast is always non-negative and inside `relocationTarget`'s decode window (`>= 0`,
  `<= CellRef::max()`, `relocation_marks.hpp:50–56`). Without the restate, `ephemeralBit`-tagged
  payloads do go stale deterministically — the plan's stated motivation is accurate.
- **Collision-freedom**: `compareCellValues` (`vortex_stdlib.cpp:99–139`) cannot discriminate an
  `Int64` key from a `CellRef`-channel key, but `K` is fixed per map type and the checker narrows
  admission to `{Str, Int, Bool, CellRef}` (`checker.cpp:2520–2526` → plan's canonical set,
  `MicroVersion`/`Cell` rejected with the correct `@2a10`-vs-`@2a4` lexicographic-inversion
  rationale). Direct untyped `std:map:*` calls remain substrate-level, as today.
- **Residual**: the mint seam (which function produces the marked key/value cell — a `mapSet`
  overload, compiler-emitted `refCell`, or post-insert marking), the read-back channel
  (`mapKeys`/`mapGet` return `CellValue`, so `CellRef` keys surface as raw positions needing
  int64→`CellRef` re-interpretation), and cell-typed *values'* `refCell` marking (implied by
  "the identical unmarked-slot hole" but not stated where keys get it) are unnamed.
  Implementation-level, not architectural — Finding 4.

______________________________________________________________________

## 3. Findings

### 1. (carried from r3 F4, §2.5) Per-Arena Image Graft Cost Under Spawn Storms Unstated

**Problem:** Track 1E mandates `StdlibMode` parity but never states the materialization cost
model. Under `Image`/`ImageThenCpp`, every `WorkerContext` defaults to `Bootstrap::Automatic`
(`worker_context.hpp:61–62`) and `VortexStdLib`'s ctor runs `ensureStdlib()`
(`vortex_stdlib.cpp:1490–1493`) — so each P29-spawned actor re-grafts the full stdlib image into
its arena. The open image is process-cached (`stdlib_image.cpp`), so the cost is the per-arena
clone, not disk I/O — but it is an O(image) term per spawn the plan's resource story omits.

**Fix:** One sentence in Track 1E: state whether per-arena grafting is accepted as parity with
`bootstrap()`, amortized (lineage-folded arenas already carrying the record take the cheap
`rebindInstance` path), or deferred.

### 2. (carried from r3 F5, §2.3 item 6 / §3B item 3) AVL & `none`-Cell Encoding Residual Trivia

**Problem:** (a) AVL leaf-height base case (height 0 vs 1 for a missing `+d.height` scalar) and
the parent-probe rule (check `-d.left`, else `-d.right` — exactly one is set for non-root nodes)
remain unstated; two implementers can pick different conventions and both pass the stated
criteria with different balance factors. (b) `Opt<T>` casing is now pinned (`"Some"`/`"none"`),
but whether `none` is a per-arena canonical cell or freshly minted per miss is still implicit —
`map.get` misses inside loops would otherwise allocate one cell per call (`Some(v)` must mint
per value regardless, which the plan does state).

**Fix:** Add the base-case/probe sentences to Track 1C item 6; state the `none` minting policy
in Track 3B item 3.

### 3. (carried from r3 F6, §5.4) "ActorGrant Consumption Counters" Mislocates the Data

**Problem:** Deliverable 7 reads "'Parent remaining budget' is read from the spawning actor's
`ActorGrant` consumption counters (name the exact fields at implementation)." `ActorGrant`
carries maxima only — `maxInstructions`/`maxCells`/`maxLiveCells`/`maxOutputBytes`/
`maxSolutions`/`maxMailboxBytes`/`expiresAt`/`immutable` (`mesh_actor.hpp:60–74`); there are no
consumption counters on it. The observables live elsewhere: `arena.cellCount()` against the
`initial + maxCells` ceiling installed at `mesh_actor.cpp:198–206`, and the VM/arena work
budget. The direction (grant-minus-observed-consumption) is right; the named location is wrong,
and "cells" as a cache-bound unit still lacks a referent (per-manifold `cellCount()` summed?
per-entry?).

**Fix:** Reword to "read from the spawning actor's arena/VM consumption against its grant
maxima (name the exact fields at implementation)"; give the cache bound's cell unit a referent.

### 4. (§2.3 item 5 / §4C) `CellRef`-Key Implementation Seams Unnamed

**Problem:** The encoding channel is pinned (int64 slot + `refCell` marks + restate sweep), but
three seams are left to the implementer without invariants: (a) *mint site* — `mapSet`/
`#MAP_SET` take `CellValue`, which cannot carry `CellRef`-ness, so the marked key cell must be
produced either by a `CellRef`-aware `mapSet` overload/op variant, a compiler-emitted `refCell`
before the call, or post-insert marking via `mapKeyCell` — the plan does not say which, and the
choice affects whether untyped `std:map:set` callers can mint unmarked `CellRef`-shaped keys.
(b) *Read-back* — `mapKeys`/`mapGet` return `CellValue`; `CellRef` keys surface as raw int64
positions and need an int64→`CellRef` re-interpretation rule (and a staleness rule after
promote, same as keys). (c) *Values* — "Cell-typed map values share the identical unmarked-slot
hole — same restatement sweep covers them" names the promote-side fix but not the mint-side
`refCell` marking that puts value slots into `markedRelocationSlots` for the sweep to see.

**Fix:** One sentence each: name the mint seam (prefer a `CellRef`-aware `std:map` entry point
so the typed path cannot mint unmarked keys), state that `CellRef` keys/values read back through
the same int64 channel and re-interpret to `CellRef`, and state that cell-typed values mint via
`refCell` exactly as keys do.

### 5. (register/codec nits, §8 / §5.2 item 5 / §5.4 item 6) Small Specification Gaps

**Problem:** Three one-line leftovers. (a) P36's register row omits `ast_clone.cpp` and
`r1_ast.{hpp,cpp}` — the `goalPattern` `ExprPtr` field needs deep-clone and marshal/unmarshal
coverage like every other `ExprKind` (P33's row already lists them for the unwrap nodes).
(b) The `tried` codec says "rank cells hold clause `CellRef`s; materialize by walking
`+d.step`" without saying whether rank members are the clause cells themselves or `refCell`
slots requiring `relocationTarget` decode — the two readings produce different
`unordered_set<CellRef>` contents vs `selectClause`'s `tried.contains(clause)` check
(`meta.cpp:1330`). (c) Deliberation is hooked only at the `"body"` fault site
(`executor.cpp:3272–3274`); the `"succeed_unmet"` site (`:3313`) and the `"subgoal_dropped"`
delegation fault (`:3069`) do not deliberate — a plan whose body completes but whose shared
`succeedTest` fails never re-selects an arm. Defensible scoping, but the asymmetry deserves one
line saying whether it is intended.

**Fix:** Add the two files to the P36 row; pin the `tried` member encoding (clause cells vs
`refCell` slots + decode); state the `succeed_unmet`/`subgoal_dropped` deliberation scope.

______________________________________________________________________

## 4. Verdict

`VERDICT: CONVERGED`

Both Round 3 MAJORs are genuinely resolved with architecturally coherent fixes: the image cache
now has a complete ownership story (`shared_ptr<const Manifold>` + actor-lifetime shared
ownership, all three lifetime hazards named and barred, no new hole against the non-owning
`ActorLineage.base`/`base_` chain), and the deliberation hook is correctly ordered before
`faultIntention` with the exhausted-arms path pinned to the existing faults-cap ladder. The
widened register file spans respect layering — `relocation_marks.hpp` is the right shared home
for the restatement sweep (already included by both `lineage.cpp` and `vortex_stdlib.cpp`, no
cycle through `store.hpp`), the P36 frontend files stay inside vagent, and no vortex code gains
a vagent-local dependency. The `CellRef`-key int64-channel + `refCell`/restate design is sound
against `CellValue`'s variant limitation and the established `#MAP_*` boundary encoding. The
five MINORs are precision leftovers — carried trivia plus unnamed implementation seams — none
blocking.
