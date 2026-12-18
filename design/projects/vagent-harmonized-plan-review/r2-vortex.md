# Round 2 critique: Vortex & Spool-Mesh Expert

**Reviewer**: Vortex & Spool-Mesh Expert (`vortex`), Round 2\
**Target Document**: `design/vagent-harmonization-and-missing-features-implementation-plan.md`\
**Prior Art**: `design/projects/vagent-harmonized-plan-review/r1-vortex.md`,
`design/projects/vagent-harmonized-plan-review/r1-disposition.md`

**Paths note**: every file reference below is relative to the repository root
(`/data/git/gleditor-restore/.worktrees/metacircular-compiler`).

**Codebase Anchors Cross-Checked**:

- `apps/common/xanadu/vortex/vortex_vm.cpp`, `vortex_vm.hpp`
- `apps/common/xanadu/vortex/vortex_stdlib.cpp`, `vortex_stdlib.hpp`
- `apps/common/xanadu/vortex/vortex_core.cpp`, `vortex_core.hpp`
- `apps/common/xanadu/vortex/mesh_actor.cpp`, `mesh_actor.hpp`
- `apps/common/xanadu/zigzag/arena_manifold.cpp`
- `apps/common/xanadu/vagent/executor.cpp`, `decls.cpp`, `compiler.cpp`, `meta.cpp`, `ast.hpp`
- `apps/vagent/main.cpp`

Tally: 1 BLOCKING, 2 MAJOR, 5 MINOR.

______________________________________________________________________

## Status of previous BLOCKING/MAJOR findings

### R1 BLOCKING 1 — Choice-stack/trail desynchronization on arm rollback: **PARTLY**

The plan now mandates exactly the Round 1 remedy: `cp_arm = vm.choiceStack().size()` captured beside
`m_arm = arena.mark()`, and `vm.cut(cp_arm)` strictly before `arena.release(m_arm)` on arm failure
(plan lines 106–110 and 585–592). `VortexVM::choiceStack()` (`vortex_vm.hpp:270–272`), `cut()`
(`vortex_vm.cpp:349–367`), and the mark-carrying choice point (`vortex_vm.cpp:287–317`) all exist as
described. However, the adopted protocol is still not sufficient: it does not isolate the arm's
cursor, does not cover the success path, and cannot contain a failure cascade that consumes choice
points *below* `cp_arm` (see new BLOCKING 1 below).

### R1 BLOCKING 2 — Intention scheduler arm deliberation and `bodyName`

desynchronization: **RESOLVED**

The plan retargets deliberation to the execution failure site (`executor.cpp:3240–3275`, "execution
failure site (`executor.cpp:3269)`"; the actual `if (!ok) faultIntention(intention, "body")` sits at
`executor.cpp:3272–3274`, inside the cited range). Deliverable 4 now specifies updating `plan`,
`bodyName`, and `owner`, resetting `step := 0`, clearing `faulted`, setting `ready := 1`, appending
the failed clause to a `tried` rank, re-querying `MetaRuntime::selectClause`, and escalating to
`GoalFailed` only when no untried arm remains (plan lines 593–604). This matches the live record
layout (`meta.cpp:1395–1455` adoption fields; `selectClause`'s `tried` set at `meta.cpp:1273–1347`).
Residual specification gaps are logged as MINOR findings below.

### R1 MAJOR 1 — Phantom VM opcode names: **RESOLVED**

Every lowering reference now names real ISA members: `OpcodeKind::Eq`, `OpcodeKind::Find`,
`OpcodeKind::Linked`, `OpcodeKind::Branch` (plan lines 56, 552–553, 741, 769, 795–796). `#Choice`,
`#Fail`, `#Cut`, and `#CutChoiceDepth` appear only as conventional names for real opcodes or as the
`bounded()` compile-time idiom the plan itself defines (`compiler.cpp:1628–1638` emits `ChoiceDepth`
\+ `Choice` + `Cut`). No `#Equal`/`#ExtractField` references remain.

### R1 MAJOR 2 — Missing `std:map` registration and typed key handling

RESOLVED

Track 1C deliverable 4 now requires registering `std:map` in `bootstrap()` exporting `get`, `set`,
`has`, `keys`, `len` (plan lines 206–207). The live code confirms the full implementation:
`buildMapModule` exports all six symbols (`vortex_stdlib.cpp:7428–7497`), the module-builder table
registers `std:map` (`vortex_stdlib.hpp:623–626`), and `mapSet`/`mapGet`/`mapHas`/ `mapKeyCell`
accept `const CellValue &key` with string overloads (`vortex_stdlib.hpp:370–397`). BST descent over
`d.left`/`d.right` with single-point `consumeWork()` fuel accounting exists
(`vortex_stdlib.cpp:3679–3856`). The remaining `Opt<V>` materialization gap on `map.get` is a new
finding (MAJOR 1 below), not a regression of this one.

______________________________________________________________________

## New findings

### 1. (§5.2, lines 585–592) Arm rollback protocol lacks cursor isolation

and the success-path mark lifecycle

**Problem:** Track 4B deliverable 3 specifies `m_arm`/`cp_arm` capture and
`vm.cut(cp_arm); arena.release(m_arm)` on arm failure, but arm bodies still execute on
`exec.cursor`, and nothing specifies what happens to `m_arm` when the arm *succeeds*. Two reachable
hazards follow:

1. **Cascade below `cp_arm`.** `VortexVM::backtrack` only inspects the top choice point's cursor
   (`vortex_vm.cpp:329–332`) and then calls `arena.release(cp.mark)` unconditionally
   (`vortex_vm.cpp:335`). Arm bodies run via `meta.runFragment(..., exec.cursor, ...)`
   (`executor.cpp:3256–3258, 3266–3268`), as do conditions (`runCondition`,
   `executor.cpp:2622–2627`), so exec.cursor choice points pushed *before* `cp_arm` — including the
   per-turn base choice point pushed at `executor.cpp:262` — sit below the barrier. When an arm body
   fails with no arm-local choice points on top (the common case: a deterministic body hitting
   `#Fail`, a failed subgoal, or a hard unwrap), `backtrack(exec.cursor)` consumes that pre-arm
   choice point and releases a mark *older* than `m_arm` while `m_arm` is still outstanding.
   `ArenaManifold::release` truncates every vector to the mark's recorded sizes and pops the *top*
   floor regardless of which mark was passed (`arena_manifold.cpp:1674–1765`); the subsequent
   `arena.release(m_arm)` then executes `slots_.resize(m.cellCount)` (`arena_manifold.cpp:1737`)
   with sizes *larger* than the truncated state, resurrecting default cells — silent arena
   corruption. Worse, `setCursorOpcode(*cursor, cp.altOp)` (`vortex_vm.cpp:340`) redirects
   `exec.cursor` into the stolen pre-arm alternative, so the arm can even "succeed" by executing
   unrelated bytecode.

1. **Leaked `m_arm` on success.** The turn-end invariant requires `arena.outstandingMarks() == 0`
   (`executor.cpp:3354–3355`), and the success path only discards `m0` (`executor.cpp:3349–3351`).
   The plan never says `arena.discard(m_arm)` on arm success, so every committed arm attempt leaks
   one outstanding mark and fails the turn — or, if paired incorrectly, desynchronizes
   `floors_`/`outstandingMarks_` (`arena_manifold.cpp:1630–1672`).

**Evidence:** `executor.cpp:262, 2622–2627, 2721–2725, 3256–3274, 3349–3355`;
`vortex_vm.cpp:287–347`; `arena_manifold.cpp:1630–1765`; `meta.cpp:844`
(`cursor.value_or(vm_.spawnCursor(*entry))`) and `meta.cpp:1341`
(`runFragment(*guard, callArgs, std::nullopt, ...)` — the existing fresh-cursor isolation precedent
for clause-guard evaluation).

**Fix:** Specify cursor isolation per arm attempt: invoke the arm body with a fresh cursor
(`std::nullopt`, letting `runFragment` spawn one, as `selectClause` already does for guards), so the
arm's `#Fail` cascade can only consume choice points carrying the arm cursor — the
`vortex_vm.cpp:330` cursor check then stops exactly at `cp_arm`. On *every* arm exit, success or
failure, execute `vm.cut(cp_arm)` to drop any leftover arm-cursor choice points (a dead-cursor point
left on the stack would otherwise block later `exec.cursor` backtracking via the same top-check).
Then commit with `arena.discard(m_arm)` on success and roll back with `arena.release(m_arm)` on
failure. Audit `pushChoicePoint` callers for disengaged (`nullopt`) cursors, which would bypass the
cursor check (`vortex_vm.cpp:330` only compares when `top.cursor` is engaged).

### 2. (§5.1 line 560, §5.3 lines 620–623, §8 P32) `Opt<T>`/`none`

runtime encoding is unspecified; `tag == 1` contradicts the specified representation and
`std:map:get` cannot produce `none`

**Problem:** Three lowering deliverables depend on an `Opt<T>` runtime test — safe
navigation/coalescing "testing `tag == 1` (`Some`)" (line 560–561), soft/hard map subscripts (lines
620–623), and P32's register row "soft unwrap lowers to branch on tag" (line 771) — but no `tag`
field exists in the representation the companion documents specify: `Some(v)` is a 1-ary functor
term and `none` a 0-ary unit term (`design/vagent-language-harmonization.md` §3, "reuses existing
1-ary and 0-ary cell representations"). There is also no `tag`-bearing record encoding defined
anywhere in the plan. Compounding this, `VortexStdLib`'s `#MAP_GET` dispatch returns an empty result
vector on a missing key (`vortex_stdlib.cpp:3084–3091`), and `VortexStdLib::call` treats empty
results as call failure (`vortex_stdlib.cpp:3302–3339`) — so `std:map:get` currently *cannot
materialize a `none` value* at all. Track 3E types `map.get(k) : Opt<V>`, which is unimplementable
through this op boundary, and the hard/soft subscript distinction collapses: `map[k]`/`map[k]!` must
raise `ActorError::ContractViolation` (plan lines 622–623) but a missing key manifests today as call
failure → `#Fail` → silent backtracking, i.e. soft-unwrap semantics for the assertive form.

**Evidence:** plan lines 560–561, 620–623, 771;
`vortex_stdlib.cpp: 3084–3091, 3302–3339, 7453–7464`; `design/vagent-language-harmonization.md` §3
(`Some`/`none` constructors, `opt?`/`opt!`/`?.`/`??` semantics); no
`ExprKind::None`/`SafeNav`/`Coalesce` handling exists in `compiler.cpp` yet (the emit switches at
`compiler.cpp:450–794, 1647–1919` lack those cases), so the encoding choice is genuinely open.

**Fix:** Define the `Opt<T>` cell encoding once in Track 3B (the companion doc's `Some`/`none`
functor terms are the natural choice) and replace every `tag == 1` reference with the real
discriminator — functor `+d.name == "Some"` or arity via `OpcodeKind::Find`/`Linked`. Specify that
`#MAP_GET` (or a sibling op) *returns the `none` term cell* on a miss so `map.get(k) : Opt<V>`
materializes, and specify the hard-unwrap lowering (`map[k]`, `map[k]!`, `opt!`) as a presence test
that raises `ContractViolation`/`KeyNotFound` rather than relying on call failure.

### 3. (§5.4 lines 640–650, §2.2 lines 174–176) `spawn image` grant model

contradicts `MeshActorRuntime`'s authorizer-issued grants, and the `grant.immutable == false`
promote check conflicts with migration

**Problem:** Track 4D specifies `spawn image(root: CellRef | MicroVersion, grant: ActorGrant)` and
"inherited `ActorGrant`", but `MeshActorRuntime::spawn` never accepts a caller-supplied grant — the
authorizer issues one inside `spawn` (`mesh_actor.hpp:59–74`, `mesh_actor.cpp:145–193`; the local
authorizer at `apps/vagent/main.cpp:175–186` sets `grant.programRef = request.programRef` and
`grant.immutable = true`). Spawn callers pass an `ActorMessage` + `ActorLineage`
(`main.cpp:255–256, 287–288`). An "inherited" grant cannot satisfy the runtime's
`grant->programRef == request.programRef` check for a *different* image microversion, and no
`ActorGrant` reaches `VortexStdLib` at all (no grant member exists in `vortex_stdlib.hpp`), so Track
1B's "verifying `grant.immutable == false`" has no plumbing — and it directly conflicts with
`MeshActorRuntime::redispatch`, which *requires* `grant.immutable == true`
(`mesh_actor.cpp:837–840`). As written, an actor that may promote (mutable grant) can never migrate,
and an actor that may migrate (immutable grant, the local default) can never promote — P27's
`std:zigzag:promote` and P28's swarm image exchange become mutually exclusive.

**Evidence:** plan lines 174–176, 640–650, 768; `mesh_actor.cpp:145–193, 837–840`;
`mesh_actor.hpp:59–74`; `apps/vagent/main.cpp:175–186, 255–256, 272–292`;
`vortex_stdlib.cpp:7268–7300` (`zzPromote` has no grant check today — `budget.maxOps` comes only
from the call argument).

**Fix:** Drop the caller-supplied `grant` parameter: specify that the performative stages a spawn
whose `request.programRef` derives from the `MicroversionId` (e.g. `vagent-image:@<id>`), letting
the existing authorizer issue an attenuated child grant — or specify a new capability bit distinct
from `immutable` (e.g. `mayPromote`) so promote and `redispatch` are not mutually exclusive.
Reconcile the `immutable == false` check explicitly (the real quota is `PromotionBudget::maxOps`).
Also specify the `ActorLineage` for image spawns: base = the cached image `Manifold`, reader = the
bound store's `SpanReader` — the plan mentions only the manifold cache.

______________________________________________________________________

## MINOR findings

- **Stale anchors; already-implemented work described as pending.** The multi-arm precondition
  already reads `if (!decl.body && decl.planArms.empty())` at `decls.cpp:2067` (plan cites
  `decls.cpp: 1984`), and the full multi-arm lowering — `Name`, `Name$2`, … clause synthesis via
  `buildPlanArm` (`decls.cpp:1223–1297`) and `lowerClauseBody` (`decls.cpp:1351–1384`) — already
  exists at `decls.cpp:2081–2104`. `zzCloneToChain` already appends via `rankTail` at
  `vortex_stdlib.cpp:6366–6382` (plan cites `5087–5099`, which is `goalResults`); `zzPromote`
  already passes `d.dims`/relocation/shadow `extraRoots` and calls `repointCurrentVersion` at
  `vortex_stdlib.cpp:7268–7300`; `std:io`/`std:env`/`std:map`/ `std:hypertime` builders live at
  `vortex_stdlib.cpp:7324+/7396+/ 7428+/7499+`, not the cited `4760–4850`/`4850–4960`. Track 4A
  should also cite the existing scalar `match` preflight at `compiler.cpp: 713–788` (which refuses
  `Ctor`/`Tuple`/`List`/`Record` patterns at 754–757) alongside the emit side at
  `compiler.cpp:1863–1895`. Note `buildPlanArm` currently binds pattern variables by *renaming* them
  to goal parameter names (`decls.cpp:1246, 1271–1295`), whereas deliverable 2 describes prologue
  bindings — reconcile the two.

- **`selectClause` invocation under-specified.** Deliverable 4 says only "invoke
  `MetaRuntime::selectClause` passing the updated `tried` set", but the signature is
  `selectClause(host, tried, whereFuel, args)` (`meta.cpp:1273–1276`); omitting `args` (=
  `intentionArgs(intention)`) makes every parameterized goal's guard evaluation `ArityMismatch`-
  refuse, so deliberation would always escalate to `GoalFailed`. Also state explicitly that a
  re-armed intention executes on the *next* settle — the intention loop is a single pass
  (`executor.cpp:2721–2725`), so "intra-turn" covers the rollback and re-selection, not same-turn
  re-execution.

- **`MicroVersionLiteral` pattern wording.** "Comparison against `MicroversionId` bits" (line 554)
  should read parse-then- `operator==`/`operator<=>` (`microversion.hpp:158–165`) — a
  `MicroversionId` is a segment path, not bits. Define the cell encoding for `MicroVersion` values
  (the `std:hypertime` ops take `std::string_view`, `vortex_stdlib.cpp:3112–3197`, so a canonical
  `"@…"` string cell is the pragmatic encoding) since Track 3F bars `Str` coercion at the type level
  only.

- **Track 4D spawn plumbing incomplete.** Beyond the grant issue: the image-spawn path needs a new
  outbox entry kind — `runHostStep`'s `spawn` verb stages a member-cell payload
  (`executor.cpp:1435–1484`) and the adapter's `spawnSender` hardcodes `spawnRequest.programRef`
  (`main.cpp:280–288`); neither carries a `MicroVersion`. Specify the `ActorLineage` `SpanReader`
  source (bound store) as well as the cached `Manifold`.

- **`Result<…>` surface types undefined.** Track 1A/1B specify module signatures
  `Result<Str, IoError>`, `Result<CellRef, ZigzagError>`, `promote(...) : Result<Str, ZigzagError>`
  (lines 143–146, 169–176), but Phase 3 canonizes only `Opt<T>` — `Result` is never defined as a
  surface type, a `ZigzagError`/`IoError` variant set, or a C++-only signature. State which.

______________________________________________________________________

## Verdict

Round 1's four findings are genuinely addressed in the document text, and Phase 1 substrate work
(P26/P27/P37-dims/P38-hypertime bindings) is verified implemented in the live tree. However, the
multi-arm rollback protocol remains unsafe as specified (BLOCKING 1), and the `Opt<T>` encoding plus
spawn-image grant model contain specification defects that will produce silent corruption or dead
features if implemented literally (MAJOR 1–2).

**VERDICT: REVISE** (1 BLOCKING, 2 MAJOR, 5 MINOR).
