# Round 4 critique: Vortex & Spool-Mesh Expert (regression check)

**Reviewer**: Vortex & Spool-Mesh Expert (`vortex`), Round 4\
**Target Document**: `design/vagent-harmonization-and-missing-features-implementation-plan.md`\
**Prior Art**: `design/projects/vagent-harmonized-plan-review/r3-vortex.md` (CONVERGED),
`design/projects/vagent-harmonized-plan-review/r3-disposition.md`

**Paths note**: every file reference below is relative to the repository root
(`/data/git/gleditor-restore/.worktrees/metacircular-compiler`).

**Scope of this round**: regression check only. The document gained ~30 surgical
fixes since R3 (Track 1D store-membership residual rewording, Track 1E
Cpp→`bootstrap()` note + widened target ranges, Track 3B tripartite citation
fix, Track 3D Bool-guard residual gap, Track 3F `checker.cpp:2280–2284`
correction, Track 4A Eq/Branch-only match claim, Track 4B goal-field host +
`intentionArgs` use-list + `pruneCursors` + bounded-by-`cp_arm` wording, Track
4D `markedRelocationSlots`/`lineage.cpp:240–357` citations, §8 register-row
extensions + Track-1E ownership note, ~20 minor citation corrections). Every
load-bearing Vortex/runtime semantics claim was re-verified against the live
tree.

**Codebase Anchors Cross-Checked (live tree)**:

- `apps/common/xanadu/vortex/vortex_vm.cpp` — `setCursorOpcode`/`cursorPC_`
  (`:203–208`), `spawnCursor` `+d.cursors` rank link (`:220–234`), `pruneCursors`
  (`:241–260`), `pushChoicePoint` (`:287–317`), `backtrack` cursor check
  (`:319–347`, top-check `:330`, `release(cp.mark)` `:335`,
  `setCursorOpcode(*cursor, cp.altOp)` `:340`), `cut` (`:349–367`),
  `runPipeline`/`evaluateCondition` disengaged-cursor
  `executeOpcodeBody(..., std::nullopt, ...)` (`:442`, `:512`), `Choice`/`Fail`/
  `Cut` bodies (`:2086–2134`), `step` call sites (`:2172, 2186, 2266, 2283`),
  `stepScheduler` cursor loop (`:2364–2375`), `ByteAt`/`StrSlice` 1-based
  (`:1888–1948`)
- `apps/common/xanadu/vortex/vortex_vm.hpp` — `ChoicePoint` (`:160–169`)
- `apps/common/xanadu/vagent/meta.cpp` — `validate` (`:506`), `runFragment`
  (`:775`, spawn at `:844`, ranks-restore rethrow `:904–911`),
  `beliefTermEquals` (`:937–953`), `selectClause` signature
  (`:1273–1278`), guard `runFragment(..., std::nullopt, ...)` (`:1341`),
  `selectClause(goal, {}, whereFuel, args)` (`:1395`), intention fields —
  `goal` `:1444`, `plan` `:1445`, `tried` `:1446`, `bodyName` `:1454` —
  `setIntentionField`/`setIntentionRef` (`:1363–1385`)
- `apps/common/xanadu/vagent/executor.cpp` — base CP + `m0` (`:262–263`),
  `intentionArgs` lambda (`:599–606`) + all eight use sites (`:848, :2625,
  :2679, :2831, :3121, :3191, :3257, :3267`), `stageOutbox` (`:360–373`),
  `faultIntention` (`:766–781`), `goalOf` (`:2597–2602`), `runCondition`
  (`:2622–2627`), `runElse` fresh cursor (`:2695`), single-pass intention loop
  (`:2721–2725`), faults-cap ladder → `GoalFailed` (`:3038–3095`),
  `body_replaced` (`:3230–3238`), arm run sites (`:3257, :3267`), `!ok` →
  `faultIntention(intention, "body")` (`:3272–3274`), turn-end
  `outstandingMarks()` assertion (`:3354`), spawn verb (`:1435–1485`), outbox
  route (`:3426–3440`)
- `apps/common/xanadu/vortex/mesh_actor.{hpp,cpp}` — `ActorGrant` fields
  (`hpp:60–74`), `ActorLineage{base, reader}` non-owning (`hpp:119–122`),
  `Authorizer` (`hpp:165–166`), `spawn` grant checks + `programRef` (`cpp:145–
  193`, `:164`), `pruneCursors` call sites (`cpp:213, 345`), `redispatch`
  `immutable` (`cpp:837–840`), actor stop on `ExecutionFailed` (`cpp:685–690`)
- `apps/common/xanadu/zigzag/arena_manifold.{hpp,cpp}` — `Space::ownedManifold`
  `shared_ptr<const Manifold>` (`hpp:87`), `base_` overlay (`hpp:324–327, 855`),
  `consumeWork` throw (`hpp:496–504`, `:500`), `link` displaces
  (`cpp:1405–1435`), `mark`/`discard`/`release` LIFO (`cpp:1630–1766`,
  `slots_.resize` `:1737`)
- `apps/common/xanadu/vortex/vortex_stdlib.{hpp,cpp}` — `ensureStdlib`
  `stdlib.image` probe + `StdlibMode::Cpp`→`bootstrap()` (`cpp:1495–1560`,
  `:1520–1524`), `graftDimension` name-safe order (`:1811–1853`),
  `graftImage` (`:1856`), `persistRoutineBinding` `d.params` mint (`:1700`),
  `rebindInstance` `findDimension` refusal (`:2127`, `:2133–2135`), `#MAP_GET`
  empty-result miss (`:3084–3091`), `VortexStdLib::call` spawns + `{}` failure
  (`:3302–3339`), `compareCellValues` (`:99–139`), BST (`:3677–3856`, `consumeWork`
  `:3686/:3715/:3737`, `writeValue` `:3744`, `mapKeys` `rankAfter` `:3822–3856`),
  `buildMapModule` (`:7429–7497`), hypertime impls + fallbacks
  (`:7499–7727`; `hyperLca` `:7511`, path-prefix fallback `:7530–7543`,
  `hyperDepth` fallback `:7576`, `hyperJumpAncestor` fallback `:7595–7599`,
  `hyperChildren` fail-closed `:7614–7625`, sixteen-symbol registration
  `:7709–7724`), `zzCloneToChain` (`:6366–6382`), `zzPromote`
  (`:7267–7300`), env/io (`:7302–7426`), `exportImageToStore` `wholeSpace`
  (`:6754–6757`) + restate sweep (`:6846–6857`); decls `hpp:254–258, 345–419,
  623–626, 645–646`
- `apps/common/xanadu/vortex/stdlib_image.hpp` — `StdlibMode` trio +
  `setStdlibSource` (`:24–46`)
- `apps/common/xanadu/vortex/vortex_host.cpp` — `setBoundStore` sole call site
  (`:162`); `apps/common/xanadu/vortex/worker_context.hpp` — no `Store*` member
- `apps/common/xanadu/vagent/lineage.cpp` — `restateScopeArms` (`:85`),
  `restateRefSlots` (`:130–188`, `markedRelocationSlots` use `:186`),
  `seedProgramImage` (`:241–357`, `harvestRelocationTargets`→`extraRoots`
  `:264–265`)
- `apps/common/xanadu/relocation_marks.hpp` — `relocationTarget` (`:45–64`),
  `refCell` (`:80–86`), `markedRelocationSlots` (`:90`),
  `harvestRelocationTargets` (`:97–113`)
- `apps/common/xanadu/store.cpp` — `Store::children` `opsSpool.contains`
  verification (`:2066–2084`); `apps/common/xanadu/segmented_ops_spool.hpp` —
  `indexOf`→`optional<uint32_t>` (`:281–282`); `apps/common/xanadu/store.hpp` —
  `segmentedOps()` (`:183–186`), `children`/`latest`/`currentVersions`/
  `repointCurrentVersion` (`:856–890`)
- `apps/common/xanadu/enfilade/chronofilade.hpp` — `Chronofilade`,
  `MaxLiftingPower = 18` (`:86`), LCA/jump/depth (`:80–140`)
- `apps/common/xanadu/vagent/checker.cpp` — `tab_end` (`:1034`), hypertime sigs
  (`:1055–1081`), `MicroVersionLiteral` pattern (`:1978`) and type (`:3098`),
  `"Some"` capital-S (`:2025`), unary `!` (`:2197–2208`), literal-0 (`:1568–1573,
  2326–2332`), bare `map[k]`→`Opt<V>` (`:2343–2345`), `SafeNav`/`Coalesce`
  (`:2359–2398`), map method typing incl. `get`/`contains`/`has` (`:1431–1459`),
  `Map {}`→`Map<any,any>` (`:2502`), key-type set `{Str,Int,Cell,CellRef,
  MicroVersion,Bool}` (`:2520–2526`), `Match` infer + exhaustiveness
  (`:2531–2618`; msgs `:2587/:2607/:2612`), for-`names.size()==2` (`:2739–2756`),
  `condition()` purity-without-Bool-requirement (`:1677–1689`; calls `:3366/:3391`),
  `parameters.find(name)` (`:3349`), nullary-goal diagnostic (`:3368–3393`),
  `MicroVersion` relational→`Bool` (`:2280–2284`)
- `apps/common/xanadu/vagent/compiler.cpp` — static-eval cursor unlink
  (`:219–224`), `preflight` `default:` refuse (`:1250–1252`), `Match` preflight
  + pattern refuse (`:713–788`, `:754–757`), `findOp`/`linkedOp`
  (`:1540–1562`), `gate()`→`OpcodeKind::Branch` (`:1505–1510`), scalar `Match`
  emit (`:1863–1896`), `emitValue` `default:`→`fail` (`:1923–1925`)
- `apps/common/xanadu/vagent/decls.cpp` — `buildPlanArm` + rename-to-parameter
  (`:1223–1297`, `:1246`, `:1271–1295`), `Plan` case + `planArms` guard
  (`:2062–2106`, `:2067`, `:2085–2104`)
- `apps/common/xanadu/vagent/{token,lexer,parser,ast,ast_clone,r1_ast,resolve}` —
  token enum + reserved-word table (`token.hpp:50–65`, `token.cpp:8–77`; `and`/
  `or` absent), `binaryOperator` divergences (`parser.cpp:43–78`), `PlanArm`/
  `planArms`/`target`/`planBindings` (`ast.hpp:92–103, 196–201, 234–239`),
  `ast_clone` (`:59–66`), `resolve` plan-arm walk (`:850–858`), parser
  productions (`:488–491, 656–660, 662–664, 693–699, 704–720, 882, 907,
  1093, 1130–1176, 1295–1413, 1445`)
- `apps/common/xanadu/microversion.hpp` — `operator==`/`operator<=>`
  (`:158–165`); `apps/common/xanadu/zigzag/manifold.hpp` — `ephemeralBit`
  (`:154`)
- `apps/vagent/main.cpp` — `setArgs` (`:137, 206`), `spawnSender` programRef
  hardcode (`:255–292`, `:284`)
- `design/vagent-language-harmonization.md:161` (`"Some"` functor),
  `design/vagent-agent-language.md:1506–1507` + §10.5 (`:2007, :2024`)

Tally: 0 BLOCKING, 0 MAJOR, 2 MINOR.

______________________________________________________________________

## Regression verification of the ~30 surgical fixes

### Track 1D store-membership residual (plan lines 304–314): **VERIFIED**

- `hyperChildren` fails closed exactly as rewritten: `{}` when
  `!boundStore_` (`vortex_stdlib.cpp:7615`), else `boundStore_->children(*mv)`
  (`:7617`) whose candidates are `opsSpool.contains`-verified
  (`store.cpp:2066–2084` — `id.next()` and each `id.branch(ordinal)`). The
  doc's "surface 'no bound store' distinctly from 'no children'" is a spec
  deliverable against today's collapsed `{}` — correctly framed as residual.
- `hyperLca`/`hyperDepth`/`hyperJumpAncestor` do fall back to
  `path()`/name-prefix approximations when store resolution fails
  (`:7530–7543`, `:7576`, `:7595–7599`) while attempting
  `segmentedOps().indexOf(mv)` first (`:7517–7518, :7568, :7584`) —
  `indexOf`→`optional<uint32_t>` (`segmented_ops_spool.hpp:281–282`) is the
  right resolution primitive for the specified `none`/`HypertimeError`
  refusal.
- "Pure naming primitives (`parent`/`next`/`branch`/`to_str`/`parse`) remain
  name-arithmetic" — verified: `hyperParent`/`hyperNext`/`hyperBranch` dispatch
  to `MicroversionId::parent()/next()/branch()` (`:7602–7625`) with no store
  consult.

### Track 1E Cpp→`bootstrap()` note + widened ranges (plan lines 141–155,
316–355): **VERIFIED**

- `StdlibMode::Cpp` → `bootstrap()` at `vortex_stdlib.cpp:1520–1524` inside
  `ensureStdlib` (`:1495`); the `stdlib.image` `present()` probe requires the
  `d.values` link (`:1502–1511`) — no false-positive `stdlib.image` record.
- `rebindInstance` uses `findDimension` (no mint) and refuses
  `"missing d.params dimension"` (`:2133–2135`); `persistRoutineBinding` mints
  `d.params` lazily via `findOrMintDimension` (`:1700`) — `d.params` is indeed
  *not* a genesis dim (absent from `kGenesisDimensionNames`,
  `lineage.hpp:46–53`).
- `graftDimension`'s name-safe order verified (`:1811–1853`): `core_.dims()`
  system table first (incl. `d.left`/`d.right` at `:1834–1835`), then
  `findDimensionByName`, then `findOrMintDimension` only when truly absent —
  the twin-mint hazard the doc names is real.
- Target-file ranges `:1495–1560, 1856–2125, 2127–2352` cover
  `ensureStdlib`/`graftImage`/`rebindInstance` correctly; `assets/vortex-stdlib`
  and `tools/vortex_stdlib_gen.cpp` exist.

### Track 3B tripartite citation fix (plan lines 587–597): **VERIFIED**

- `vagent-agent-language.md:1506–1507` names `map[key]?`/`map[key]!`/
  `map.get(key)`; bare `map[k]` typing is genuinely unspecified there (§10.5
  `:2007–2024` covers only the `std:map:get`/`set` *lowering*) — the doc's
  "plan-level decision requiring spec sign-off" framing is accurate, not a
  spec quotation.
- Landed checker types bare `map[k]` as `Opt<V>` (`checker.cpp:2343–2345`,
  `return optional(value.arguments[1])`); method typing already accepts both
  `contains` and `has` (`:1444–1449`) so the `contains`→`has` desugar claim is
  consistent.
- `#MAP_GET` returns `{}` on miss (`vortex_stdlib.cpp:3084–3091`); `mapSet`
  mutates `valueCell` in place via `writeValue` (`:3744`) while `ArenaManifold::
  link` displaces rather than refuses (`arena_manifold.cpp:1405–1435`) — the
  snapshot/fan-in preconditions are mechanically correct.
- `"Some"` capital-S now matches `checker.cpp:2025` (`pat.text == "Some"`) and
  `vagent-language-harmonization.md:161`; `none` lowercase in both. The R3
  MINOR-4 spelling divergence is closed.

### Track 3D Bool-guard residual gap (plan lines 667–671): **VERIFIED**

- `Checker::condition` (`checker.cpp:1677–1689`) sets `pure`, calls `infer`,
  and requires Bool-*typed* conditions to be explicit comparisons — but returns
  `value` unconditionally, so a non-`Bool` guard type-checks silently. Called
  for plan guards at `:3366` (decl) and `:3391` (arm). The residual-gap
  wording is precise.

### Track 3F `checker.cpp:2280–2284` citation (plan lines 629–633): **VERIFIED**

- `if (comparison(expression.text)) { if (left.name == "MicroVersion" ||
  right.name == "MicroVersion") { expectType(...); return named("Bool"); } }`
  — the `named("Bool")` return sits at `:2283` inside the `:2280–2284` branch;
  `:2290–2293` is indeed the ordered-comparison operand `require(...)`
  diagnostic tail (spans ~`:2286–2292`).

### Track 4A Eq/Branch-only match claim (plan lines 713–732): **VERIFIED**

- Scalar `match` emit uses `OpcodeKind::Eq` + `gate()`→`OpcodeKind::Branch`
  (`compiler.cpp:1883–1893`; `gate` mints `Branch` at `:1505–1510`) with
  `cells_->fail` exhaustion fallthrough; `findOp`/`linkedOp`
  (`:1540–1562`) are `#FIND`/`#LINKED` member-access ops, not match ops —
  "`OpcodeKind::Eq`/`Find`/`Linked`/`Branch` only" in the test row is the
  decision-tree vocabulary, accurate.
- `MicroversionId::operator==`/`operator<=>` at `microversion.hpp:158–165`;
  hypertime ops take `std::string_view` (`vortex_stdlib.cpp:3112–3202`).

### Track 4B goal-field host + `intentionArgs` + `pruneCursors` + bounded
wording (plan lines 689–818, 103–114): **VERIFIED**

- Intention record layout exact: `goal` `meta.cpp:1444`, `plan` `:1445`,
  `tried` `arena.makeCell()` `:1446`, `bodyName` `arena.makeCell(bodyName)`
  `:1454` — the doc's host-vs-plan distinction is correct (`clausesOf(host)`
  needs the goal cell; `plan` holds the clause cell), and `goalOf`
  (`executor.cpp:2597–2602`) decodes the `refCell`-marked `goal` field via
  `varsRecord`→`values`→`asInt64`.
- `intentionArgs` lambda at `executor.cpp:599–606`; the doc's eight-site use
  list (`:848, :2625, :2679, :2831, :3121, :3191, :3257, :3267`) matches grep
  exactly.
- `pruneCursors` exists at `vortex_vm.cpp:241–260`, called at
  `mesh_actor.cpp:213, 345` — the new arm-cursor-disposal citation is real.
- Fresh-cursor protocol intact: `runFragment` spawns via
  `cursor.value_or(vm_.spawnCursor(*entry))` (`meta.cpp:844`); `selectClause`
  guard precedent `runFragment(*guard, callArgs, std::nullopt, whereFuel)`
  (`meta.cpp:1341`); `runElse` precedent (`executor.cpp:2695`).
- "bounded by `cp_arm`" wording accurate: `backtrack`'s top-check
  (`vortex_vm.cpp:330`) stops an arm cursor at any CP carrying a different
  engaged cursor — including the `executor.cpp:262` base CP — while
  `backtrack(nullopt)` bypass is exactly the audited exception
  (`runPipeline` `:442`, `evaluateCondition` `:512`).
- `vm.cut(cp_arm)` pops-and-`discard`s above the barrier (`:349–367`);
  `faultIntention` writes `faults`/`faulted`/`ready`/`blocked_until` +
  `PlanFailed` (`executor.cpp:766–781`); faults-cap ladder → `GoalFailed`
  once via `goalFailed` flag (`:3038–3095`); `!ok` site `:3272–3274`;
  `body_replaced` `:3230–3238`; single-pass loop `:2721–2725`;
  `outstandingMarks()` assert `:3354`; `consumeWork` throw
  `arena_manifold.hpp:500` with `runFragment` ranks-restore rethrow
  (`meta.cpp:904–911`). The RAII-guard requirement correctly covers the
  exceptional exit the R3 review flagged.

### Track 4D spawn image (plan lines 851–914, 1087–1094): **VERIFIED**

- `seedProgramImage` at `lineage.cpp:241–357` calls native `zigzag::promote`
  with `extra` roots incl. `harvestRelocationTargets` (`:264–265`) and runs
  `restateScopeArms`/`restateRefSlots` (`:293–295, :353–355`); `zzPromote`
  (`vortex_stdlib.cpp:7267–7300`) indeed consumes only `promoted->version` and
  discards the `Promoted` twin map — "pairing `std:zigzag:promote` with P16
  restatement cannot work as written" is accurate.
- `markedRelocationSlots` defined at `relocation_marks.hpp:90`, used at
  `lineage.cpp:186` (and `:456`) — exact.
- `shared_ptr<const Manifold>` cache: `Space::ownedManifold` idiom
  (`arena_manifold.hpp:87`); `ActorLineage.base` is non-owning `const Manifold*`
  (`mesh_actor.hpp:120`) overlaid as `ArenaManifold::base_`
  (`arena_manifold.hpp:324–327, 855`) — the lifetime argument holds.
- Authorizer-issued grants: `authorizer_(identity, request)` inside
  `MeshActorRuntime::spawn` (`mesh_actor.cpp:161`), `programRef` check `:164`;
  `redispatch` requires `immutable` (`:837–840`); `ActorGrant` fields
  (`mesh_actor.hpp:60–74`) support the attenuated-sub-grant spec; "parent
  remaining budget … name the exact fields at implementation" is an honest
  hedge (`ActorGrant` carries `max*` limits, not consumption counters —
  consumption lives in `setExecutionLimits`/`workRemaining_`).
- Bound-store threading claim verified: `setBoundStore` has exactly one call
  site (`vortex_host.cpp:162`); `WorkerContext` holds no `Store*`
  (`worker_context.hpp:44–70`).

### §8 register + invariants (plan lines 83–131, 1030–1055): **VERIFIED**

- P27 row assigns `mayPromote` to P29 (`mesh_actor.hpp` home) — consistent
  with Track 4D item 6 and the Track-1E ownership note (`:1050–1055`).
- P37 row's "P16 twin-restatement sweep home (`relocation_marks.hpp` or zigzag
  helper — `restateRefSlots` is vagent-local at `lineage.cpp:129–188`)" is
  accurate (`restateRefSlots` signature `:130–132`, body through `:188`).
- Invariant 3's fresh-cursor/`m_arm`/`cp_arm`/`vm.cut`/`discard`/`release`
  protocol and Invariant 5's three-`StdlibMode`/`d.params`-manifest wording
  match the verified mechanisms.

______________________________________________________________________

## New findings

### 1. (MINOR) §8 P38 row cites `vortex_stdlib.cpp:7511–7600` for store-
membership validation incl. `children`, but `hyperChildren` sits at
`:7614–7625` (and `hyperNext` at `:7608–7612`) — just outside the range

**Problem:** The register row (plan line 1048) cites `:7511–7600` as the
hypertime impl block for "store-membership validation on
`lca`/`depth`/`jump_ancestor`/`children`". The range covers `hyperLca`
(`:7511`) through ~`hyperJumpAncestor`'s fallback (`:7599`), but `hyperNext`
(`:7608`) and `hyperChildren` (`:7614–7625`) fall outside it. Track 1D item 3
cites `:7614–7625` correctly, so this is register-row imprecision only — a
reader following the §8 anchor alone would miss the `children` fail-closed
implementation the row describes.

**Fix:** Widen the §8 citation to `:7511–7625` (or cite Track 1D's per-function
anchors).

### 2. (MINOR) `body_replaced` fault site cited as `executor.cpp:3236`; the
`faultIntention` call is `:3237`

**Problem:** Plan line 815 cites the `liveName != bodyName` → `"body_replaced"`
fault at `executor.cpp:3236`; that line is the `if` — the
`faultIntention(intention, "body_replaced")` call is `:3237` (the
`executor.cpp:3230–3238` Target-File range already covers both). Trivial
off-by-one, no semantic impact.

**Fix:** None required; optionally `:3236–3237`.

______________________________________________________________________

## Verdict

Every surgical fix since R3 verifies against the live tree with no semantic
regressions: the cursor-isolation protocol citations are exact
(`meta.cpp:844/:1341`, `vortex_vm.cpp:330/:442/:512`, `pruneCursors`
`:241–260` + `mesh_actor.cpp:213/:345`); the `Opt<T>` functor-term encoding,
snapshot, and fan-in preconditions match `checker.cpp:2025`,
`vortex_stdlib.cpp:3084–3091/:3744`, `arena_manifold.cpp:1405–1435`; the
spawn-image grant model, P16 restatement chain (`lineage.cpp:85–188`,
`relocation_marks.hpp:90`), `shared_ptr<const Manifold>` lineage ownership,
and host-only `boundStore_` wiring all hold; the Track-1D store-membership
rewording accurately describes `hyperChildren`'s fail-closed
`opsSpool.contains` path and the `lca`/`depth`/`jump_ancestor` de-approximation
gap; the Track-1E `d.params`/graft/rebind manifest claims and all three
`StdlibMode`s check out; the AVL `d.left`/`d.right`/`d.height` substrate and
`CellRef`-key `refCell`/restatement residuals are correctly scoped. The two
residual items are citation nits only.

**VERDICT: CONVERGED** (0 BLOCKING, 0 MAJOR, 2 MINOR).
