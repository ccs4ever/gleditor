# Round 3 Critique: System Architect

**Target**: `design/vagent-harmonization-and-missing-features-implementation-plan.md` (P26–P38,
Phases 1–6, re-baselined at `0a9369ff` + stdlib-image parity)

**Repository Root**: `/data/git/gleditor-restore/.worktrees/metacircular-compiler` — all paths
below are relative to that root.

**Round 3 Protocol**: Prior findings re-verified against the current document; fresh audit of the
two biggest additions — Track 1E (Vortex Stdlib Image Parity) and the rewritten Track 4D
(authorizer-issued sub-grants, bounded image cache, new outbox kind) — plus the new AVL balancing
spec (Track 1C item 6), the Track 4B fresh-cursor protocol, and the `Opt<T>` functor-term
encoding. Codebase cross-checks performed against the live tree (`mesh_actor.{hpp,cpp}` grant and
lineage model, `worker_context.hpp`, `arena_manifold.hpp`, `stdlib_image.{hpp,cpp}`,
`vortex_stdlib.cpp` graft/rebind/persist paths, `meta.cpp`/`executor.cpp` deliberation sites).

Tally: 0 BLOCKING, 2 MAJOR, 4 MINOR.

______________________________________________________________________

## 1. Disposition of Round 2 Findings

- **MAJOR (r2 Finding 1, unbalanced BST vs claimed $O(\log N)$) — RESOLVED.** Track 1C item 6
  (lines 244–254) now specifies AVL concretely: a third genesis dimension `d.height` beside
  `d.left`/`d.right` (`vortex_core.hpp`, `initGenesis`, `kGenesisDimensionNames`), each key cell
  linking `+d.height` to an `Int64` scalar height cell; parent backlinks via the
  `-d.left`/`-d.right` reciprocals; insertion walks back up recomputing heights with single/double
  rotations at $|\text{balance}| > 1$; rotations touch only `mapRoot +d.grab`, branch links, and
  height scalars; `+d.step` in-order rank rotation-invariant; `consumeWork` per link op; deletion
  honestly deferred (item 8, lines 261–263). Track 4C item 4 (lines 745–747) conditions the
  $O(\log N)$ subscript claim on it, the P37 register records "3 dimension allocations" (lines
  983–986), and the Phase 6 map test makes sorted-insert logarithmic and rotation stability pass
  criteria (lines 894–897). The scheme is implementable as written — verified against the
  2-regular link model (a node's parent is its unique `-d.left` or `-d.right` target; probing both
  is $O(1)$). Residual trivia (leaf-height base case, probe order) is implementation detail —
  Finding 5.
- **MINOR (r2 Finding 2, Sub-Phase 3.1 `checker.cpp` collisions) — RESOLVED.** Lines 488–489 state
  tracks within 3.1 "are **serialized** (executed in track order 3A → 3B → 3E → 3F); parallel
  execution is not assumed."
- **MINOR (r2 Finding 3, child grant bound + image-cache lifecycle) — PARTLY.** The attenuation rule
  is now specified (lines 787–794: authorizer-issued sub-grant, `child.maxCells ≤
  parent.remainingCells`, `child.maxInstructions ≤ parent.remainingInstructions`, `mayPromote`
  capability) and the cache is declared bounded (lines 778–780). But "remaining" has no named
  source, only two of the grant's budget fields are covered, and the cache bound says nothing about
  *who may evict what* — which is exactly where the new lifetime hole lives (Finding 1).
- **MINOR (r2 Finding 4, `read_file` scratch lifecycle/quota) — RESOLVED.** Track 1A item 2 residual
  (lines 171–174) now requires quota-bounded ingest (`Err(IoError:ResourceLimit)`-class refusal when
  the arena's remaining budget cannot hold the payload) and states the host buffer is freed on
  return while cell-side text follows normal arena reclamation.
- **MINOR (r2 Finding 5, `MicroVersion` wording + conversion step) — RESOLVED.** Invariant 3
  (lines 105–107) now reads "a `CellRef` or a typed `MicroVersion` value (literal `@<id>`, produced
  by `std:hypertime:parse`, or received via `tell`)"; Track 4D item 2 (line 771) documents
  `promote → Str → std:hypertime:parse → MicroVersion` before cache keying.
- **MINOR (r2 Finding 6, stale 5A/5B labels + missing bootstrap gate) — RESOLVED.** §6.2/§6.4 are
  titled by sub-phase (lines 836, 859); bootstrap-verification gates are stated for both new
  `.vagent` artifacts (lines 848–849, 875–876).

______________________________________________________________________

## 2. Verification of the New Machinery

### 2.1 AVL Spec (Track 1C item 6) — IMPLEMENTABLE

Every element the r2 finding demanded is present: scheme named (AVL), metadata storage named (third
dimension `d.height` → `Int64` scalar cell, with the rejected scalar-bits alternative and its
reason), trigger (walk-back-up height recompute, rotate at $|\text{balance}| > 1$), rotation
inventory (single/double), parent access (`-d.left`/`-d.right` reciprocals — correct under the
2-regular model: each node has at most one parent edge, so at most one of the two negward links is
targeted), the preserved invariant (`+d.step` rotation-invariance, `mapRoot` stability), and fuel
(`consumeWork` per link op). Deletion deferral is stated, matching the landed code which has no
delete path (`mapSet`/`mapGet`/`mapHas`/`mapKeys` only,
`vortex_stdlib.cpp:3677–3856`). No BLOCKING/MAJOR residual.

### 2.2 Track 1E (Stdlib Image Parity) — SOUND, One Precision Gap

Anchors verified: `StdlibMode`/`setStdlibSource` at `stdlib_image.hpp:24–46`;
`ensureStdlib`/`graftImage`/`rebindInstance` at `vortex_stdlib.cpp:1495/1856/2127`;
`persistRoutineBinding` minting `d.params` via `findOrMintDimension` at `:1700`;
`rebindInstance`'s bare `findDimension("d.params")` refusal at `:2133–2135` — exactly the gap the
plan describes. `graftImage` already installs the image's dimension registry through
`graftDimension` (`:1811–1852`, `:1917–1925`, `:1947`), which resolves system dims via
`core_.dims()`, then `findDimensionByName`, then mints — the safe order. The open image itself is
process-cached (`stdlib_image.cpp:833–859`), so per-arena cost is the graft clone, not disk I/O.
Invariant 5 (lines 122–131) plus deliverables 1–4 correctly scope the work to the C++ engine layer
— no layer violation, no duplicated machinery. The residual precision gap is Finding 3.

### 2.3 Track 4B Fresh-Cursor Protocol — VERIFIED AGAINST THE TREE

The protocol (lines 686–705) matches the machinery: `runFragment(head, args,
std::optional<CellRef> cursor, …)` spawns a cursor when absent (`meta.cpp:775–778, 844` — "cursor
absent spawns a fresh cursor — the kernel-simulable shape", `meta.hpp:325`); the
`selectClause` guard precedent is real (`meta.cpp:1341`); the cursor-mismatch stop in `backtrack`
(`vortex_vm.cpp:330`) and `setCursorOpcode` redirect (`:340`) are as described; `vm.cut` pops to a
size barrier with `discard` per CP mark (`vortex_vm.cpp:349–367`); the turn-end
`outstandingMarks() != 0` assertion is at `executor.cpp:3354`; the base CP precedes `m0`
(`executor.cpp:258–263`), so `cp_arm ≥` base and the cut can never reach it. `selectClause`'s full
signature `(host, tried, whereFuel, args)` matches `meta.cpp:1273–1276`, and `args =
intentionArgs(intention)` (`executor.cpp:599`, used at `:3267`) is the right call — the same arg
vector the body run consumes. `tried` is minted at `meta.cpp:1446` and never written — confirmed
by grep. The scheduler-deliberation field updates (`plan`/`bodyName`/`owner`/`step`/`faulted`/
`ready`) correctly target the `liveName != bodyName` → `"body_replaced"` check at
`executor.cpp:3233–3238`. One ordering gap remains — Finding 2.

### 2.4 Track 4D Rewrite — Mechanism Correct, Lifetime Unspecified

Verified: `ActorGrant` fields (`mesh_actor.hpp:60–74`) — `programRef`/`baseRef`/`maxInstructions`/
`maxCells`/`maxLiveCells`/`maxOutputBytes`/`maxSolutions`/`maxMailboxBytes`/`expiresAt`/`immutable`,
**no "remaining" counters and no capability bits**; the authorizer issues grants inside
`MeshActorRuntime::spawn` (`mesh_actor.cpp:145–193`) with the `programRef` equality check at
`:164`; `redispatch` requires `immutable == true` (`:837–840` region per r2, consistent with
`NotImmutable` at `mesh_actor.hpp:47`); `spawnSender` hardcodes `spawnRequest.programRef`
(`main.cpp:284`) — hence the new outbox entry kind is genuinely needed; `ActorLineage` is two raw
pointers (`mesh_actor.hpp:119–122`); P16 restatement (`restateScopeArms`/`restateRefSlots`,
`lineage.cpp:85–186`, invoked at `:292–295`/`:353–355`) is correctly enumerated. The grant-model
rewrite is right. The cache spec is not — Finding 1.

______________________________________________________________________

## 3. Findings

### 1. (§5.4, lines 778–780, 785–786) Image-Cache Lifetime vs Non-Owning `ActorLineage.base` — UAF

**Problem:** Track 4D anchors the rebuilt `Manifold` in "a runtime image cache keyed by
`MicroversionId`, bounded (LRU cap in cells/manifolds, or residency tied to the spawning turn's
arena mark)", then specifies `ActorLineage`: "base = the cached image `Manifold`". But the lineage
base is a **non-owning raw pointer**: `ActorLineage::base` is `const Manifold *`
(`mesh_actor.hpp:120`), handed to `WorkerContext(baseManifold, reader)` (`mesh_actor.cpp:191–193`)
whose arena stores it as `base_` — and `ArenaManifold`'s contract is explicit: "@p base must
outlive this" (`arena_manifold.hpp:324–327`, member at `:855`). The codebase's own precedent for
exactly this hazard is `RegenesisResult::fold` — `std::unique_ptr<Manifold>`, "heap-pinned — the
context's arena holds a raw pointer into the fold" (`lineage.hpp:205–207`). The plan's cache
specifies no equivalent pinning.

Three independent ways the specified bounds break the child:

- **LRU eviction**: a child spawned from image `@X` runs "cooperatively on subsequent runtime
  turns" (deliverable 7) and reads its entire program image through `base_` fallthrough
  (`arena_manifold.hpp:576`, `:341–344`). Evicting `@X` while any child overlays it dangles
  `base_` — use-after-free on the child's next turn. Multiple children may share one cached image,
  so eviction needs a liveness/refcount rule the plan never states.
- **Container move**: `Store::rebuildManifold` returns `Manifold` **by value**
  (`store.hpp:451`), and `Manifold` is movable (`manifold.hpp:335–336`). A
  `std::unordered_map<MicroversionId, Manifold>` cache invalidates every `base_` pointer on
  rehash — pointer stability must be specified (node-based container or `shared_ptr`).
- **"Residency tied to the spawning turn's arena mark"**: this option is category-confused —
  arena marks govern `ArenaManifold` cell allocation (`arena.release`/`discard`), not `Manifold`
  object lifetime. Read literally it reaps the image at end of the spawning turn while the child
  needs it for its whole life; read charitably it means "drop unreferenced entries at turn end,"
  which is just LRU-by-liveness and still needs the reference rule.

**Evidence:** plan lines 778–780, 785–786, 795; `mesh_actor.hpp:119–122`;
`worker_context.hpp:59–64`; `arena_manifold.hpp:324–327, 855`; `lineage.hpp:205–207`;
`mesh_actor.cpp:191–193`; `store.hpp:451`; `manifold.hpp:335–336`.

**Fix:** Specify cache ownership in Deliverable 4/5: store `std::shared_ptr<const Manifold>` (the
`Space::ownedManifold` idiom already exists at `arena_manifold.hpp:87`) or heap-pin
`unique_ptr<Manifold>` in a node-stable container, and require the spawned actor's lineage/context
to hold shared ownership for the child's lifetime — `ActorLineage` gains an owning member alongside
the raw `base`/`reader` (or `WorkerContext` takes the `shared_ptr`), with eviction restricted to
entries no live actor references. Drop or rewrite the arena-mark option; it cannot govern a
`Manifold`.

### 2. (§5.2, lines 706–717) Arm Deliberation vs `faultIntention` Ordering Unspecified

**Problem:** Track 4B item 5 hooks "the `!ok` failure site … `faultIntention(intention, "body")`"
and prescribes re-arm field updates (`plan`, `bodyName`, `owner`, `step := 0`, clear `faulted`,
`ready := 1`) plus "Escalate to `GoalFailed` only when no untried arm remains." It never states
the ordering against `faultIntention` itself — which is not a passive marker. `faultIntention`
(`executor.cpp:766–781`) **raises a persisted `PlanFailed` event**, increments `faults`, sets
`faulted = 1`, `ready = 1`, and `blocked_until = turn + intention_backoff`. The faulted ladder
(`executor.cpp:3038–3095`) gates on `blocked_until > turn` and only reaches `GoalFailed` at the
`max_intention_faults` cap (`:3075–3088`, cause `"no_untried_plans"`).

Two coherent readings, observably different:

- **Deliberate-then-fault** (the only sane one): on arm match, skip `faultIntention` entirely —
  no `PlanFailed` raise, no `faults++`, no `blocked_until`. Then "clear `faulted`" is defensive
  normalization and `blocked_until` needs no clearing (expired or never set). But the plan never
  says the skip, and its field list reads as if fault state already exists.
- **Fault-then-deliberate**: `faultIntention` runs first — a *persisted* `PlanFailed` event fires
  for a deliberation that succeeds, `faults` inflates toward the cap on non-failures, and
  `blocked_until` parks the intention — directly contradicting the plan's own "re-armed intention
  executes on the next settle," since `blocked_until > turn` skips it (`:3045`, `:3095`). The
  re-arm updates omit `blocked_until` and `faults`, so this reading cannot be repaired by the
  stated field writes.

The exhausted-arms path is equally unpinned: "escalate to `GoalFailed`" does not say whether that
means one `faultIntention` call into the existing backoff/cap ladder (three faults and several
turns before `GoalFailed`, re-deliberating an exhausted `tried` set each retry) or a direct
`GoalFailed` raise bypassing the ladder — a semantic change the companion spec does not announce.

**Evidence:** plan lines 706–717; `executor.cpp:766–781` (`faultIntention`), `:3038–3095` (faulted
ladder, `blocked_until` gates), `:3075–3088` (`GoalFailed` at faults cap); `meta.cpp:1446` (`tried`
minted, never written — so `selectClause`'s `tried` filter starts empty and must be fed by the new
append, which the plan does specify).

**Fix:** One paragraph in item 5: state that deliberation runs *before* `faultIntention` at the
`!ok` site; a successful `selectClause` match updates `plan`/`bodyName`/`owner`, resets `step`,
clears any prior `faulted`/`blocked_until`, sets `ready`, and **skips `faultIntention`** (no
`PlanFailed`, no `faults++`, no backoff); arm exhaustion falls through to the existing fault path
(or states the direct-`GoalFailed` rule and its effect on the faults cap); state whether `tried`
is per-intention-record and resets on re-adoption. (Lane note: this overlaps the vortex critic's
executor-semantics remit; flagged here because it is a spec-ordering defect in newly written text.)

### 3. (§2.5, lines 314–321) Rebind Dim-Resolution Discipline Unspecified — Twin-Mint Hazard

**Problem:** Deliverable 1 offers "Either `graftImage` installs the image's full dimension manifest
via `d.dims`, or `rebindInstance` mints missing dims before probing." Two precision gaps.
`graftImage` *already* installs registry dims — through `graftDimension`
(`vortex_stdlib.cpp:1811–1852`), which resolves in the safe order: `core_.dims()` system map →
`findDimensionByName` broad search → `findOrMintDimension`. That order exists because
`findOrMintDimension`'s chain walk "cannot reach dims genesis linked off base-owned cells" on
split base/local registries (`:1805–1810`) and would "mint a second `d.vars`" — the exact twin-mint
split-rank corruption the graft code was built to avoid (`:1842–1847`). If `rebindInstance`'s new
mint path uses bare `findOrMintDimension`/`findDimension`, a record-carrying arena whose `d.params`
lives in the base fold but outside the chain walk gets a **twin** `d.params` — grafted/image edges
then land under a dimension rebind never reads, silently corrupting routine bindings. Second, the
"either/or" is really asymmetric: graft already does its half; the residual is rebind on arenas
that acquired the record by promotion/hydration rather than graft.

**Evidence:** plan lines 314–321 vs `vortex_stdlib.cpp:1811–1852` (`graftDimension`), `:1842–1847`
(split-registry comment), `:2133–2135` (current bare `findDimension` refusal);
`exportImageToStore`'s `ownedDimensions` already lists `"d.params"` as a non-genesis owned dim
(`:6725`).

**Fix:** State that rebind resolves missing dims through the same `graftDimension` discipline
(system-dims → `findDimensionByName` → mint) — i.e., name the function or the order — and recast
deliverable 1 as "graft already installs the registry manifest (verify); `rebindInstance` must
resolve-then-mint missing dims (incl. `d.params`) via name-safe resolution before probing, or
refuse cleanly."

### 4. (§2.5) Per-Arena Image Graft Cost Under Spawn Storms Unstated

**Problem:** Track 1E mandates mode parity but never states the materialization cost model.
`VortexStdLib`'s constructor runs `ensureStdlib()` under `Bootstrap::Automatic`
(`vortex_stdlib.cpp:1490–1493`), and every actor `WorkerContext` defaults to `Automatic`
(`worker_context.hpp:61–62`) — so under `StdlibMode::Image`/`ImageThenCpp` *each spawned actor*
re-grafts the full stdlib image manifold into its arena (`graftImage`,
`vortex_stdlib.cpp:1856`+), the same order of work `bootstrap()` performs in `Cpp` mode. The open
image is process-cached (`stdlib_image.cpp:833–859`), so the cost is the per-arena cell clone, not
disk I/O — but P29's `spawn image` multiplies actor count, making this a per-spawn O(image) term
the plan's resource story never mentions.

**Evidence:** plan lines 296–332 (Track 1E — no cost/performance deliverable); `vortex_stdlib.cpp:
1490–1555`; `worker_context.hpp:59–64`; `mesh_actor.cpp:191–193`.

**Fix:** One sentence in Track 1E: state that image grafting is per-arena today (parity with
`bootstrap()`), and whether spawn-storm cost is accepted, amortized (e.g., lineage-folded arenas
already carrying the record take the cheap `rebindInstance` path at `:1514–1517`), or deferred.

### 5. (§2.3 item 6 / §3B item 3 / §4C) AVL & `Opt<T>` Encoding Residual Trivia

**Problem:** Two small spec-precision leftovers, both one line each. (a) AVL: the leaf-height base
case (height 0 vs 1 for a missing `+d.height` scalar) and the parent-probe rule (check `-d.left`,
else `-d.right` — exactly one is set for non-root nodes) are unstated; two implementers can pick
different conventions and both "pass" the stated criteria while producing different balance
factors. (b) `Opt<T>`: the surface constructor is `Some` (`checker.cpp:2025`, `:2596`) but the
plan's cell text is lowercase `"some"` (line 538) — pin the exact discriminator text/casing, since
`Find`/`Linked` head-text comparison is case-sensitive; and state whether `none` is a per-arena
canonical cell or freshly minted per miss — `map.get` misses inside loops would otherwise allocate
one cell per call (mechanical sympathy; `Some(v)` must mint per value regardless).

**Evidence:** plan lines 244–254, 535–543; `checker.cpp:2025, 2596`; `parser.cpp:953` (`none`
parses to `ExprKind::None`).

**Fix:** Add the base-case/probe sentences to Track 1C item 6; pin `"some"`/`"none"` (or
`"Some"`/`"none"`) as the canonical head texts and state the `none` sharing policy in Track 3B
item 3.

### 6. (§2.5 / §5.4 / §6) Track 4D Plumbing Preconditions & Cache-Bound Source Unnamed

**Problem:** Track 4D names the right mechanisms but not where three of them live. (a) The
`CellRef` path promotes "via `std:zigzag:promote`", yet `zzPromote` needs `boundStore_` — which is
wired **only** by `vortex_host.cpp:162` (`primary_.stdlib.setBoundStore(store)`); no vagent/actor
path calls `setBoundStore` (grep: zero hits under `apps/common/xanadu/vagent/`, `apps/vagent/`).
Actor `WorkerContext`s are built at `mesh_actor.cpp:191–193` with `boundStore_ == nullptr`, so the
promote deliverable cannot execute until the plan says which Store each actor context binds (the
`ActorLineage.reader` Store is the obvious candidate) and how concurrent actor promotes serialize
against one lineage Store's `repointCurrentVersion`. (b) "`parent.remainingCells` /
`remainingInstructions`" — `ActorGrant` carries only maxima (`mesh_actor.hpp:60–74`); "remaining"
must be defined as grant-minus-observed-consumption (arena `cellCount()` vs the `initial +
maxCells` limit installed at `mesh_actor.cpp:198–206`) and the attenuation should cover the other
budget fields (`maxOutputBytes`, `maxSolutions`, `maxMailboxBytes`, `maxLiveCells`, `expiresAt`)
or say why two suffice. (c) The `mayPromote` bit's home is unnamed — `ActorGrant` has no capability
field; say whether it extends the grant, derives from the `programRef` scheme, or lives in the
authorizer policy. (d) The cache bound's units and configured value are unstated ("LRU cap in
cells/manifolds" — cells of what, manifolds of what size, capped where — house rule: no naked magic
numbers; a `vagent.*` setting or grant-derived bound should be named).

**Evidence:** plan lines 764–795; `vortex_stdlib.hpp:254–258, 645`; `vortex_host.cpp:161–162`;
`mesh_actor.cpp:191–206`; `mesh_actor.hpp:60–74`; `main.cpp:255–256, 287–288` (lineage fold +
`SpanReader` already threaded through spawn).

**Fix:** Add a "plumbing" sentence cluster to Track 4D: name the per-actor bound Store and its
wiring point, define `remaining*` and extend attenuation to all budget fields (or justify the
subset), locate `mayPromote`, and give the cache bound units + configuration source.

______________________________________________________________________

## 4. Lane Checklist Summary

- **Phase DAG**: $1 \to 2 \to 3 \to 4 \to 5 \to 6$ intact; 3.1 serialization now explicit;
  Sub-Phase 5.1→5.4 ordering re-verified (`StagedCompiler` consumes migrated passes +
  `fragment.vagent`; `CompilerCoordinator` consumes typed `MicroVersion` exchange). No inversions.
- **Spool-Mesh isolation**: `CellRef | MicroVersion` typing consistent; new outbox entry kind +
  `vagent-image:@<id>` `programRef` derivation correctly routed through the authorizer rather than
  caller grants. Child-lifetime manifold ownership unspecified → Finding 1.
- **Resource bounds**: 64 MiB cap + fuel + scratch-quota residual present; sub-grant attenuation
  direction correct but "remaining" undefined and field coverage partial → Finding 6; image cache
  bounded in name only → Finding 1.
- **Layer separation / DRY**: Track 1E correctly stays in `vortex_stdlib`/`stdlib_image` and
  reuses `ensureStdlib`/`graftImage`/`rebindInstance`/`graftDimension` — no duplicated machinery;
  `Opt<T>` reuses the functor-term discipline; AVL extends the landed `std:map` C++ substrate
  (justified: arena-cell data-structure primitive, consistent with landed status). No unjustified
  new C++ helpers.
- **Mechanical sympathy / config hygiene**: per-arm-attempt cursor+arg cells match the existing
  `selectClause` precedent and are mark-scoped; per-arena image graft cost under spawn storms
  unstated → Finding 4; `none`-cell allocation policy unstated → Finding 5;
  `StdlibMode` is process-global policy with `resetStdlibPolicyForTesting` for per-mode coverage —
  adequate; cache bound lacks a named configuration source → Finding 6.

______________________________________________________________________

## 5. Verdict

`VERDICT: REVISE`

The Round 2 MAJOR (AVL balancing) is genuinely resolved — the spec is now implementable end to
end — and all five Round 2 MINORs are addressed. Track 1E is architecturally clean. Two new MAJORs
remain, both in the newest machinery: the Track 4D image cache specifies eviction bounds but no
ownership rule for the non-owning `ActorLineage.base` pointer a child's arena overlays for its
whole life (Finding 1 — memory safety), and Track 4B's deliberation hook never orders itself
against `faultIntention`'s persisted `PlanFailed` raise and backoff parking (Finding 2 — spec
ambiguity at an event-emitting fork). Findings 3–6 are one-paragraph precision fixes. Resolve
Findings 1–2 to reach convergence.
