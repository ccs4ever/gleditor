# R4 Codebase Review — VAgent Backend Shard (compiler / decls / executor / meta / lineage)

Verified against the live tree at `0a9369ff` (plan edits uncommitted in the worktree). Scope:
re-verified every R3 backend anchor plus all NEW backend citations introduced by other lanes'
R3 fixes — the Track 4D P29 register row/deliverables, the Track 1E widened
`vortex_stdlib.cpp:1495–1560, 1856–2125, 2127–2352` ranges, and the rewritten invariants 4–5.

Tally: **BLOCKING 0 · MAJOR 0 · MINOR 3**

## BLOCKING

None. Every cited file, function, field and line range exists; no fabricated APIs.

## MAJOR

None. Both R3 majors verified fixed:

- **M-01 RESOLVED** — Track 4A item 1 (`…-plan.md:713–718`) now claims `OpcodeKind::Eq` +
  `gate()`→`Branch` chains with the shared `cells_->fail` exhaustion fallthrough; `Find`/`Linked`
  correctly attributed to member access (`findOp`/`linkedOp`, `compiler.cpp:1540–1562` — mints
  confirmed at `:1542`/`:1554`). Match emit confirmed `compiler.cpp:1863–1896` (`cells_->fail`
  `:1867`, `Eq` `:1889`, `gate()` `:1880`/`:1891`, comment `:1865–1866`). P30 row (`:1040`) carries
  the same correction.
- **M-02 RESOLVED** — Track 4B item 3 (`:808–812`) now names `host` = the intention's `goal`
  field cell (`meta.cpp:1444` `field("goal", refCell(arena, core_, goal))`), explicitly *not* `plan`
  (`meta.cpp:1445` holds the clause cell). `goalOf` shape confirmed `executor.cpp:2597–2602`
  (varsRecord → `+d.values` POS → `asInt64`), matching `refCell`'s Int64 slot encoding
  (`relocation_marks.hpp:80–86`).

## MINOR

### m-01 — "LANDED invariant" bullet retains the `#Fail` overstatement (R3 m-04, 2nd site)

- Doc (`…-plan.md:726–727`): "zero `#Choice`/`#Fail` for pattern matching".
- Item 1 was fixed (`:715–717` notes the `cells_->fail` fallthrough), but this parallel bullet
  keeps the unqualified claim; the emit chains every arm chain to `cells_->fail`
  (`compiler.cpp:1867`), a minted `OpcodeKind::Fail` (`:2185`/`:2216`). Read as "mints no
  `#Choice`/`#Fail` *for* pattern tests" it matches the code comment (`compiler.cpp:716–717`),
  but as written it still overstates what the lowering produces.
- FIX: "zero `#Choice`; the chain's fallthrough is the statement's shared `#Fail` cell".

### m-02 — "asserted at `executor.cpp:3354`" still says asserted (unresolved R3 m-07)

- Doc (`…-plan.md:774`): "`arena.outstandingMarks() == 0`, asserted at `executor.cpp:3354`".
- `executor.cpp:3354–3355` is `if (arena.outstandingMarks() != 0) return
  std::unexpected(ActorError::ExecutionFailed);` — a runtime guard, not `assert()`. (The code
  comment at `:3352` does call it "the §3.2 residual assertion", so the wording is half-defensible.)
- FIX: "checked"/"guarded".

### m-03 — Residual unqualified `Find`/`Linked` in P30 diagram node and test-matrix row (new)

- Doc (`…-plan.md:56`): `P30low["P30: Deterministic Trees (OpcodeKind::Eq/Find/Linked/Branch)"]`;
  `:1012` test matrix: "`OpcodeKind::Eq`/`Find`/`Linked`/`Branch` only".
- Neither carries the "member-access ops, not match ops" qualification the corrected `:1040` P30
  row and Track 4A item 1 now give. Defensible as end-state P30 scope (the residual
  ctor/record-pattern work is what would use them), but a reader of the diagram/matrix alone gets
  the pre-fix claim.
- FIX: qualify both as "landed scalar subset: `Eq`/`Branch`; `Find`/`Linked` reserved for member
  access / residual patterns", or add a scope note.

## Verified-fixed R3 anchors (no action)

- **Track 4A item 1 / P30 row** — see MAJOR M-01 above; `compiler.cpp:713–788` preflight with
  `Ctor`/`Tuple`/`List`/`Record` refusal at `:754–757`, `compiler.cpp:1250–1252`/`:1923–1925`
  `default:` refusals, `:1696+` `Binary` arm all re-confirmed.
- **Track 4B item 3** — `intentionArgs` use-list now complete: lambda `executor.cpp:599–606`,
  call sites `:848, :2625, :2679, :2831, :3121, :3191, :3257, :3267` all grep-confirmed
  (m-01 RESOLVED). `selectClause` takes `const std::unordered_set<CellRef> &tried`
  (`meta.cpp:1273–1278`, param at `:1274`). `bodyName` text cell `meta.cpp:1454`
  (`arena.makeCell(bodyName)`); `tried` minted `meta.cpp:1446`; `setIntentionField` Int64 /
  `setIntentionRef` refCell confirmed `:1363–1385` — neither writes text, so the `field` lambda
  precedent stands. Deliberation-before-`faultIntention` ordering paragraph present (`:798–803`);
  faults ladder `executor.cpp:3038–3095` (`vagent.max_intention_faults`, `GoalFailed`),
  `faultIntention` `:766–781`, single-pass loop `:2721–2725`, `body_replaced` `:3230–3237`, real
  `!ok` site `:3272–3274` all confirmed.
- **Arm-cursor lifecycle** — doc `:779–783` now cites `pruneCursors` (`vortex_vm.cpp:241–260`,
  bulk-unlinks every `home+d.cursors` member except `keep`) called at `mesh_actor.cpp:213,345`,
  alongside the static-eval unlink `compiler.cpp:219–224`. `cursorPC_` insert-only confirmed
  (`vortex_vm.cpp:208`). "bounded by `cp_arm`" wording landed (`:765`); `vortex_vm.cpp:330`
  engaged-cursor check, `:442`/`:512` `std::nullopt` sites, `cut` `:349–367` re-confirmed.
- **Lineage anchors** — `seedProgramImage` `lineage.cpp:240–357` exact (signature `:240–242`,
  close `:357`); native `zigzag::promote` at `:284–285`; `harvestRelocationTargets` `:264–265`;
  `restateScopeArms`/`restateRefSlots` calls `:353–355` inside range; `restateScopeArms`
  `:85–118`, `restateRefSlots` `:130–188` (union `:85–188`); `markedRelocationSlots` defined
  `relocation_marks.hpp:90` (body `:89–103`), used `lineage.cpp:186`; `ArenaManifold::release`
  `arena_manifold.cpp:1674–1766` exact (`floors_.pop_back()` `:1764`). m-02/m-03/m-05 RESOLVED.
- **decls.cpp** — `buildPlanArm` `:1223–1297`; rename claim `:1246` + `:1271–1295`; `Plan` case
  `:2062`, guard `:2067`, loop block `:2085–2104` retained per m-08's allowed option (loop proper
  `:2091–2104`, `Name$k` `:2101–2103`) — m-08 RESOLVED as worded.
- **Cross-file semantics** — `executor.cpp:262` base CP before `m0`; `meta.cpp:1341`
  `runFragment(*guard, callArgs, std::nullopt, whereFuel)` precedent; `meta.cpp:1395`
  `selectClause(goal, {}, whereFuel, args)`; `executor.cpp:1435–1485` spawn verb
  (`stageOutbox("spawn", child, {})` ~`:1479`); `executor.cpp:3426–3440` `route()` spawn
  early-return `:3428`; `MeshActorRuntime::spawn` `mesh_actor.cpp:145–193` with
  `grant->programRef != request.programRef` `:164`; `redispatch` immutable gate `:837–840`;
  `ActorLineage.base` non-owning `mesh_actor.hpp:120`; `ownedManifold`
  `std::shared_ptr<const Manifold>` `arena_manifold.hpp:87`; overlay ctor `:324–327`;
  `consumeWork` throw `arena_manifold.hpp:500`; mark/release/discard/outstandingMarks
  `:746–758`; `arena_manifold.cpp:1405–1435` link displacement; `vortex_vm.cpp:340`
  `setCursorOpcode` redirect; `vortex_vm.cpp:1888–1948` `ByteAt`/`StrSlice`.

## New-citation verification (other lanes' R3 fixes)

- **Track 4D P29 register row** (`:1039`) — file list `adapter.cpp`, `main.cpp`, `executor.cpp`,
  `mesh_actor.hpp`, `mesh_actor.cpp`, `worker_context.hpp`, `vortex_host.cpp` all exist;
  deliverable cites verified: `main.cpp:255–292` spawnSender lambda with
  `request.programRef = spawnRequest.programRef` at `:284` (doc `:280–288`),
  `adapter.cpp:140–185` (`setSpawnSender` `:144`, `stageSend` `:154`),
  `vortex_host.cpp:162` `setBoundStore` host-path-only wiring.
- **Track 1E widened ranges** (`:328`) — `ensureStdlib` `vortex_stdlib.cpp:1495–1555` (doc range
  `1495–1560` covers it plus helpers); `graftImage` `:1856–2125` exact; `rebindInstance`
  `:2127–2352` exact. Supporting cites verified: `persistRoutineBinding` `d.params` mint `:1700`;
  `"missing d.params dimension"` refusal `:2133–2135` via `findDimension` (no mint);
  `graftDimension` `:1811–1853`; `StdlibMode::Cpp`→`bootstrap()` `:1521–1523` (doc `:1520–1524`);
  `stdlib_image.hpp:24` `enum class StdlibMode`, `:46` `setStdlibSource`.
- **Other new backend cites spot-verified** — `vortex_stdlib.hpp:254–258` (`setBoundStore`),
  `:347–353` (zz* decls), `:355–367` (env/io), `:369–398` (map), `:400–419` (hypertime),
  `:623–626` (`moduleBuilders_` entries), `:645–646` (`boundStore_`/`cliArgs_`); impls
  `vortex_stdlib.cpp:7225–7300` (zz*), `:7267–7300` (`zzPromote`, `repointCurrentVersion` `:7299`),
  `:7302–7426` (env/io modules; `ioReadFile` `:7346` whole-file `consumeWork` `:7356`,
  `ioReadStdin` `:7365` per-chunk `:7377`), `:7429–7497` (`buildMapModule`), `:7499–7727`
  (hypertime; exports `:7709–7724`), `:3112–3202` (`#HYPER_*` dispatch), `:6366–6382`
  (`zzCloneToChain` `rankTail` appends), `:99–139` (`compareCellValues`), `:3677–3856` (BST;
  `createMap` `:3677`, `mapKeyCell` `consumeWork` `:3686`), `:3084–3091` (`#MAP_GET` `return {}`
  on miss), `:3744` (`writeValue` in `mapSet`), `:6754–6757` (`exportImageToStore` `wholeSpace`),
  `:7391–7426` (`buildIoModule` print/eprint registrations `:7410–7424`);
  `vortex_core.hpp:30` (`CellValue` has no `CellRef` alternative), `:58–59` (`left`/`right`),
  `vortex_core.cpp:73–74` (mint), `lineage.hpp:51–52` (`"d.left"`/`"d.right"` genesis names),
  `microversion.hpp:158–165` (`operator==`/`operator<=>`), `lineage.cpp:129–188` (P37-row
  `restateRefSlots` cite), `lineage.cpp:184–186` (marked-slot loop comment + call).

## Residual R3 minors — disposition check

- m-01/m-02/m-03/m-05/m-06/m-08: RESOLVED (see above).
- m-04: PARTIAL — item 1 fixed; the `:726` "LANDED invariant" bullet retains the overstatement
  (reported as m-01 above).
- m-07: UNRESOLVED wording (reported as m-02 above).

VERDICT: CONVERGED — 0 BLOCKING / 0 MAJOR / 3 MINOR (all wording-level; two are carried-over R3
minors, one is a residual unqualified `Find`/`Linked` mention in the diagram/test matrix).
