# Round 3 critique: Vortex & Spool-Mesh Expert

**Reviewer**: Vortex & Spool-Mesh Expert (`vortex`), Round 3\
**Target Document**: `design/vagent-harmonization-and-missing-features-implementation-plan.md`\
**Prior Art**: `design/projects/vagent-harmonized-plan-review/r2-vortex.md`,
`design/projects/vagent-harmonized-plan-review/r2-disposition.md`

**Paths note**: every file reference below is relative to the repository root
(`/data/git/gleditor-restore/.worktrees/metacircular-compiler`).

**Codebase Anchors Cross-Checked (live tree)**:

- `apps/common/xanadu/vortex/vortex_vm.{hpp,cpp}` — `ChoicePoint` (`:160–169`),
  `pushChoicePoint` (`:287–317`), `backtrack` cursor check (`:319–347`), `cut`
  (`:349–367`), `spawnCursor`/`+d.cursors` rank link (`:220–234`), `step`'s
  `evaluateCondition`/`runPipeline` call sites (`:2172, 2186, 2266, 2283`),
  disengaged-cursor `executeOpcodeBody` callers (`:442, 512`), `Choice`/`Fail`/
  `Cut` opcode bodies (`:2086–2134`), `run`/`stepScheduler` (`:2149–2389`)
- `apps/common/xanadu/vagent/meta.{hpp,cpp}` — `runFragment` signature and
  `cursor.value_or(vm_.spawnCursor(*entry))` (`meta.cpp:775–929`, spawn at
  `:844`), `selectClause(host, tried, whereFuel, args)` (`:1272–1348`, guard
  `runFragment(..., std::nullopt, ...)` at `:1341`), intention record fields
  (`:1395–1455`, `tried` minted `:1446`), `setIntentionField`/`setIntentionRef`
  (`:1363–1385`), `validate` (`:506`), `beliefTermEquals` (`:937–953`)
- `apps/common/xanadu/vagent/executor.cpp` — base CP + `m0` ordering (`:258–273`),
  `runCondition`/`runElse` fresh-cursor precedent (`:2622–2627, 2695`),
  intention single-pass loop (`:2721–2725`), fault ladder → `GoalFailed`
  (`:3038–3087`), arm run sites (`:3256–3268`), `!ok` failure site
  (`:3272–3274`), `body_replaced` check (`:3230–3238`), turn-end
  `outstandingMarks()` assertion (`:3349–3355`), `stageOutbox` arena-only
  staging (`:360–373`), `faultIntention` (`:766–781`)
- `apps/common/xanadu/zigzag/arena_manifold.{hpp,cpp}` — `Mark` (`hpp:170–186`),
  `mark()`/`discard()`/`release()` LIFO floor discipline
  (`cpp:1630–1766`), `outstandingMarks()`/`liveMarks()` (`hpp:758–763`,
  `cpp:82–86`), `consumeWork` throw (`hpp:496–504`)
- `apps/common/xanadu/vortex/mesh_actor.{hpp,cpp}` — `ActorGrant` fields
  (`hpp:60–74`), `Authorizer` signature (`hpp:165–166`), `spawn` grant checks
  (`cpp:145–193`, `programRef` check `:164`), `redispatch` `immutable`
  requirement (`cpp:837–840`), actor stop on `ExecutionFailed` (`cpp:685–690`),
  `ActorLineage{base,reader}` (`hpp:119–122`), `setExecutionLimits`
  (`cpp:332–336`), `pruneCursors` call sites (`cpp:213, 345`)
- `apps/common/xanadu/vagent/decls.cpp` — `buildPlanArm` (`:1223`), plan-arm
  lowering loop (`:2062–2106`)
- `apps/common/xanadu/vagent/lineage.cpp` — `restateScopeArms`/`restateRefSlots`/
  `markedRelocationSlots` (`:85–186`), `seedProgramImage` +
  `harvestRelocationTargets` extraRoots (`:241–265`)
- `apps/common/xanadu/relocation_marks.hpp` — `relocationTarget`/`refCell`/
  `markedRelocationSlots`/`harvestRelocationTargets` (`:44–113`)
- `apps/common/xanadu/vortex/vortex_stdlib.{hpp,cpp}` — `zzPromote`
  single-marker chase (`:7268–7300`), `hyperLca` `path()`-prefix fallback
  (`:7511–7545`), `ensureStdlib`/`graftImage`/`rebindInstance`
  (`:1495/:1856/:2127`), `d.params` mint vs `findDimension` refusal
  (`:1700`, `:2133–2135`), `VortexStdLib::call` empty-result failure
  (`:3302–3339`), `MarkGuard` RAII precedent (`:1896–1903`), `std:gc/sweep`
  (`:6042–6048`)
- `apps/common/xanadu/stdlib_image.hpp` — `StdlibMode`/`setStdlibSource`
  (`:24–46`); `apps/common/xanadu/segmented_ops_spool.hpp` — `indexOf`
  (`:282`); `apps/common/xanadu/store.hpp` — `segmentedOps()` (`:183–186`)
- `apps/vagent/main.cpp` — local authorizer (`:175–188`), `spawnSender`
  hardcoded `programRef` (`:272–292`)
- `design/vagent-language-harmonization.md` §3 — `Some`/`none` constructor spec
  (`:161–163`); `design/vagent-metacircular-missing-features.md` Q3 (`:1086`)

Tally: 0 BLOCKING, 0 MAJOR, 5 MINOR.

______________________________________________________________________

## Status of previous BLOCKING/MAJOR findings

### R2 BLOCKING 1 — Arm rollback protocol lacks cursor isolation and the

success-path mark lifecycle: **RESOLVED**

Track 4B deliverable 3 (plan lines 686–705) and invariant 3 (lines 108–114) now
specify the full protocol, and every load-bearing claim verifies against the
live tree:

- **Fresh cursor per attempt**: `runFragment(head, args, std::nullopt,
  maxCycles)` spawns a cursor via `cursor.value_or(vm_.spawnCursor(*entry))`
  (`meta.cpp:844`); the precedent is real and now doubled — `selectClause`
  guards (`meta.cpp:1341`) *and* `runElse` (`executor.cpp:2695`). The arm's
  `#Fail` cascade then hits `backtrack(cur_arm)`, whose engaged-cursor check
  (`vortex_vm.cpp:330`) stops exactly at pre-arm choice points carrying
  `exec.cursor` — the `executor.cpp:262` base CP included. The r2 corruption
  path (consuming a below-`cp_arm` CP → `release` of an older mark →
  `slots_.resize` resurrection at `arena_manifold.cpp:1737`) is closed for
  every engaged-cursor choice point.
- **`vm.cut(cp_arm)` on every exit**: `cut(cutBarrier)` pops while
  `choiceStack_.size() > barrier` and `arena.discard(cp.mark)` per point
  (`vortex_vm.cpp:349–367`) — exactly the dead-cursor unblock the plan
  motivates (a leftover arm-cursor CP would make `backtrack(exec.cursor)`
  return false at `:330–332`, turning a later `#Fail` into spurious
  "no remaining choice points" failure at `:2114–2122`).
- **Mark lifecycle**: `arena.discard(m)`/`release(m)` exist and are strictly
  LIFO (`arena_manifold.cpp:1654–1766` — `floors_.pop_back()` regardless of
  the passed mark); after `vm.cut(cp_arm)` removes every post-`m_arm` CP mark,
  `m_arm` is the top floor, so `discard` (success, commits arm effects) /
  `release` (failure, truncates vectors + restores trail, `:1723–1742`)
  pair correctly. The turn-end `outstandingMarks() != 0` assertion
  (`executor.cpp:3354–3355`) is the cited invariant. Speculative
  `+d.outbox` entries are ordinary arena cells/links minted inside `m0`
  (`stageOutbox`, `executor.cpp:360–373`) — `release(m_arm)` truncation does
  un-stage them, as claimed.
- **Disengaged-cursor audit**: mandated at plan lines 704–705; the check it
  cites (`vortex_vm.cpp:330` compares only when `top.cursor` is engaged) is
  accurate. Two known-positive sites already exist — see MINOR 1.

Residual specification gaps are logged as MINOR findings; none rises to a
correctness hole in the common path.

### R2 MAJOR 1 — `Opt<T>`/`none` runtime encoding unspecified; `tag == 1`

contradicts the representation; `#MAP_GET` cannot produce `none`: **RESOLVED**

Track 3B item 3 (plan lines 535–543) now defines the encoding once: `none` is
a nullary term cell bearing text `"none"`; `Some(v)` is a unary term cell
bearing text `"some"` with `+d.step → v`; the discriminator is head
text/arity via `OpcodeKind::Find`/`Linked` — explicitly *not* a `tag` field.
This matches the atom/functor-tree equality discipline at `meta.cpp:937–953`
(content + pairwise `+d.step` children). `#MAP_GET` returning the `none` term
cell on miss (never the empty result that `VortexStdLib::call` treats as
failure at `vortex_stdlib.cpp:3302–3339`) and the hard-unwrap presence test
raising `ContractViolation`/`KeyNotFound` are both specified, and Track 4C
item 3 (lines 741–744) mirrors the tripartite `map[k]`/`map[k]?`/`map.get(k)`
rule consistently. Every `tag == 1` reference is gone from the document. One
case-spelling nit remains (MINOR 4).

### R2 MAJOR 2 — `spawn image` grant model contradicts authorizer-issued

grants; `immutable == false` promote check conflicts with migration:
**RESOLVED**

Track 4D is rewritten (plan lines 762–795): the caller-supplied `grant`
parameter is dropped; `request.programRef` derives from the `MicroversionId`
(`vagent-image:@<id>`) so the existing authorizer-issued grant satisfies
`grant->programRef == request.programRef` (`mesh_actor.cpp:164`); the
attenuated sub-grant bounded by parent remaining budget cites proposal Q3
(`missing-features.md:1086`); the `immutable == false` check is replaced by
the real `PromotionBudget::maxOps` quota with a `mayPromote` capability bit
reconciling `redispatch`'s `immutable == true` requirement
(`mesh_actor.cpp:837–840`); P16 restatement (`restateScopeArms`/
`restateRefSlots`/`markedRelocationSlots`, `lineage.cpp:85–186`, as
`seedProgramImage` does at `:241–343`) is enumerated between promote and
spawn; `ActorLineage{base = cached image Manifold, reader = bound store
SpanReader}` matches `mesh_actor.hpp:119–122`; the bounded image cache and
the new outbox entry kind are specified. Refused-alternatives entry 6
(lines 1023–1030) records the rejected caller-grant design. Residual
plumbing under-specification is MINOR 3/5.

______________________________________________________________________

## New findings

### 1. (Track 4B item 3, plan lines 704–705) The disengaged-cursor audit

names the mechanism but not the sites, and misses the `backtrack(nullopt)`
half of the hazard

**Problem:** The audit targets "`pushChoicePoint` callers for disengaged
(`nullopt`) cursors," but the two unconditional sites are already identifiable
and serve *both* halves of the hazard: `runPipeline` (`vortex_vm.cpp:442`) and
`evaluateCondition` (`vortex_vm.cpp:512`, reached from `step`'s
precondition/postcondition evaluation at `:2172, 2283`) call
`executeOpcodeBody(..., std::nullopt, ...)`. Through that path an opcode body
inside a pipeline chain or a `-d.contract`/`+d.contract` clause can (a) push a
`ChoicePoint` with `cursor = nullopt` (`Choice` at `vortex_vm.cpp:2108` →
`pushChoicePoint` `:287–317`), which *any* cursor's `backtrack` may then
consume because the `:330` check requires `top.cursor` engaged; and (b) execute
`Fail` → `backtrack(std::nullopt)` (`:2113–2123`), which skips the cursor
check entirely (`cursor &&` fails at `:330`), pops the stack top, releases its
mark (`:335`), and redirects *no* cursor — silently consuming a pre-arm CP
below `cp_arm` if the arm's own points are exhausted. That is the r2 cascade
through a narrower door: `release(cp.mark)` on a below-`m_arm` mark followed by
`arena.release(m_arm)` re-truncating to `m_arm`'s recorded sizes
(`arena_manifold.cpp:1737–1742`) while `floors_` pops mismatched entries.

**Evidence:** `vortex_vm.cpp:330, 335, 340, 442, 512, 2108, 2114`;
`executor.cpp:2172–2283` reachability via `step`; plan lines 704–705 scope the
audit to `pushChoicePoint` callers only; the Phase-6 test row (plan lines
906–908) asserts the fresh-cursor/`vm.cut`/`discard`/`release` mechanics but
adds no case exercising a `Choice`/`Fail` inside a pipeline or contract
clause during an arm attempt.

**Fix:** Name the two known sites in the deliverable and state the required
outcome — either thread the active cursor through `runPipeline`/
`evaluateCondition` (they are invoked from `step(cursor)` at `:2186, 2266,
2172, 2283`, so the cursor is in scope) or refuse `Choice`/`Fail` in
pipeline/condition opcode bodies. Extend the audit wording to cover
`backtrack(nullopt)` callers, not only `pushChoicePoint` callers, and add a
multi-arm test row exercising an arm body that traverses a pipeline or
contract clause containing `Choice`/`Fail`.

### 2. (Track 4B item 3) Arm-attempt cursor lifecycle and exceptional exits

are unspecified

**Problem:** `runFragment(..., std::nullopt, ...)` mints a fresh cursor via
`spawnCursor`, which links it onto `home +d.cursors` (`vortex_vm.cpp:229–232`)
and records `cursorPC_[cur]` (`:208`) — and nothing ever removes either:
`runFragment` returns only `MetaRunOutcome` (`meta.cpp:775–929`, no cursor
out-param, no rank unlink), `cursorPC_` has no erase path, and the only
cursor-rank cleanup in the tree is the `static`-eval unlink at
`compiler.cpp:219–224` plus `pruneCursors` at actor spawn/resume
(`mesh_actor.cpp:213, 345`). On arm *success*, `arena.discard(m_arm)` commits
the cursor cell, its rank links, and its `cursorPC_` entry — a dead `Halt`-
terminated cursor that `stepScheduler` re-visits every tick
(`vortex_vm.cpp:2364–2375`) until the actor next respawns. On *failure*,
`release(m_arm)` truncates the cells but leaves a dangling `cursorPC_` entry
keyed by a dense index the arena will reuse. (The same leak pre-exists for
`selectClause` guards, `runElse`, and every `VortexStdLib::call` spawn at
`vortex_stdlib.cpp:3309/3327` — the plan amplifies a codebase-wide pattern
rather than inventing it, and `std:gc/sweep` exists at `:6042` — but a
specified protocol should still state the disposal rule.) Additionally,
`consumeWork` throws `std::runtime_error` on budget exhaustion
(`arena_manifold.hpp:496–504`), `runFragment` restores ranks and rethrows
(`meta.cpp:904–911`), and the executor has no `try`/`catch` — so "on *every*
arm exit — success or failure" does not literally cover the exceptional exit;
the throw reaches `mesh_actor.cpp:617–624`, which stops the actor
(`:685–690`) — a loud failure, not silent corruption — but the spec should
say so explicitly.

**Evidence:** `meta.cpp:844, 887–928`; `vortex_vm.cpp:208, 220–234, 270–272,
2364–2375`; `compiler.cpp:216–224`; `mesh_actor.cpp:213, 345, 617–624,
685–690`; `arena_manifold.hpp:496–504`; `vortex_stdlib.cpp:1896–1903`
(`MarkGuard` RAII precedent); plan lines 686–705.

**Fix:** Specify arm-cursor disposal on every exit — e.g. `runFragment`
returning the spawned cursor (or a cursor-pool/reuse API), plus the
`compiler.cpp:219–224`-style `+d.cursors` unlink and a `cursorPC_` erase —
or explicitly adopt cursor reuse per intention. Wrap the attempt in an RAII
guard (`MarkGuard` precedent) so `vm.cut(cp_arm)` + `discard`/`release(m_arm)`
run on exceptional exits too, and state that a `consumeWork` throw fails the
turn/actor rather than leaking `m_arm` into a live context.

### 3. (Track 4B item 4, plan lines 706–717) Deliberation field writes and

`selectClause` arguments are still under-specified at the setter level

**Problem:** The deliverable correctly names the hook site
(`executor.cpp:3272–3274` verified), the full `selectClause` signature
(`meta.cpp:1273–1276`), `args = intentionArgs(intention)`, next-settle
re-execution (single-pass loop, `executor.cpp:2721–2725`), and the
`bodyName`/`owner`/`plan` consistency requirement (`body_replaced` at
`executor.cpp:3230–3238`). Three concrete gaps remain:

- `bodyName` is a **plain text-cell** field — minted via
  `field("bodyName", arena.makeCell(bodyName))` (`meta.cpp:1454`) and read via
  `arena.textOf` (`executor.cpp:3215–3222`). Neither existing setter fits:
  `setIntentionField` writes an `Int64` scalar (`meta.cpp:1363–1374`) and
  `setIntentionRef` writes a `refCell` (`:1376–1385`); an Int64 `bodyName`
  would `textOf`-mismatch forever and fault every re-armed intention
  `body_replaced`. Specify a text-cell repoint (unlink + link a fresh
  `makeCell(name)`, recomputed from the new clause's `+d.spin`→`+d.name` head
  per `meta.cpp:1407–1410`).
- `tried` is minted as an empty cell (`meta.cpp:1446`) but `selectClause`
  consumes `const std::unordered_set<CellRef> &` (`meta.cpp:1274`) — specify
  the rank↔set codec (which dim chains the tried clauses, and where the set
  is rebuilt each settle).
- Name the remaining `selectClause` inputs: `host` should be the
  intention's `goal` field (adoption calls `selectClause(goal, {}, whereFuel,
  args)` at `meta.cpp:1395`), and `whereFuel` needs a source (the adoption
  parameter has no intention-field equivalent today). Also state whether arm
  exhaustion routes through `faultIntention`'s faults-cap ladder
  (`executor.cpp:3038–3087`, `GoalFailed` raised once at `:3083–3086`) or
  raises `GoalFailed` directly — the plan's "escalate to `GoalFailed`" reads
  ambiguously against the existing dropTest/backoff boundary.

**Fix:** Add the three sentences above to deliverable 4; the Phase-6 row
(plan lines 905–908) already asserts `bodyName`/`owner`/`plan` consistency, so
the acceptance criterion exists — the write path just needs naming.

### 4. (Track 3B item 3, plan line 538) `"some"` vs the companion's `"Some"`

functor name

**Problem:** The encoding specifies a unary term cell "bearing text `"some"`"
but the companion spec fixes the constructor as functor `"Some"` —
`vagent-language-harmonization.md:161` ("`Some(v)`: Constructs a present option
containing value $v$ (functor `"Some"` with 1-ary value…)"). Pattern lowering
for `let Some(?t) := opt` must test the same head text the `Some` constructor
emits; a lowercase/snake mismatch would make every `Opt` unwrap silently
miss. (`none` is lowercase in both — only the `Some` arm diverges.)

**Fix:** Pin the head text to `"Some"`/`"none"` (or state explicitly that the
runtime spelling is lowercase and both ctor and matcher lower to it) so the
encoding, the constructor lowering, and the pattern tests share one spelling.

### 5. (Track 1C item 5 / Track 1B item 3) `CellRef` map keys: referent

promotion is specified, slot restatement is not

**Problem:** The revised text correctly routes `CellRef` keys through
`refCell()` relocation marks (`relocation_marks.hpp:80–86`) and
`harvestRelocationTargets(arena)` → `extraRoots` (`lineage.cpp:263–265`
precedent; `zzPromote` residual at plan lines 199–208). But `refCell` keys are
`Int64` scalar cells whose stored value is an *ephemeral arena position*:
`zigzag::promote` writes scalar bits verbatim (only `OpHandle`-kind cells get
deferred-mint translation, `arena_manifold.cpp:1874–1916`), and the twin
restatement that rewrites marked `Int64` slots to their promoted positions is
the separate P16 sweep — `restateRefSlots`/`markedRelocationSlots` →
`twinOf` → `setValue` (`lineage.cpp:~120–186`), invoked by `seedProgramImage`,
not by `zzPromote` (`vortex_stdlib.cpp:7268–7300`). Track 4D item 2
enumerates that sweep for the spawn-image path only. A `std:zigzag:promote`d
map with `CellRef` keys that is later reloaded (actor resume, image graft)
has keys naming dead ephemeral positions — `compareCellValues` then misses
every lookup. The Phase-6 row's "`CellRef` keys survive `promote` via `refCell`
marks" (plan line 897) is true of the *referent* but unverified for the
*key slot*.

**Fix:** State whether `std:zigzag:promote` of `CellRef`-bearing structures
owes the same restatement sweep Track 4D item 2 enumerates (a
`restateRefSlots`-equivalent over `harvestRelocationTargets` results inside
`zzPromote`, or a documented caller obligation), and scope the test-matrix
claim accordingly — referent persistence vs post-reload key lookup are
different pass criteria.

______________________________________________________________________

## MINOR findings

(See "New findings" 1–5 above — all classified MINOR. No additional items.)

______________________________________________________________________

## Verdict

Round 2's one BLOCKING and two MAJOR findings are genuinely resolved in both
document text and verified mechanism: the fresh-cursor + `vm.cut(cp_arm)` +
`discard`/`release(m_arm)` protocol is sound against the live VM/arena
semantics for every engaged-cursor choice point, the `Opt<T>` functor-term
encoding is defined once and consistently, and the spawn-image grant model now
matches the authorizer-issued, attenuated, `mayPromote`-reconciled design.
New Track 1D/1E/1C-AVL claims also verify (`segmentedOps().indexOf`,
`StdlibMode`/`ensureStdlib`/`graftImage`/`rebindInstance`/`d.params`,
`d.height` as a third 2-degree-legal dimension with `-d.left`/`-d.right`
parent backlinks). The five residual items are specification sharpenings —
audit scope, cursor disposal/exception exits, setter-level field writes,
constructor spelling, and promote-restatement scope — none of which blocks
implementation as written.

**VERDICT: CONVERGED** (0 BLOCKING, 0 MAJOR, 5 MINOR).
