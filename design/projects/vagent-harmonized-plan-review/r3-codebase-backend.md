# R3 Codebase Review — VAgent Backend Shard (compiler / decls / executor / meta / lineage)

Verified against the live tree at `0a9369ff`. Scope: every anchor in
`design/vagent-harmonization-and-missing-features-implementation-plan.md` citing
`compiler.{cpp,hpp}`, `decls.cpp`, `executor.cpp`, `meta.{cpp,hpp}`, `lineage.{cpp,hpp}`,
plus the cross-file semantics the new claims lean on (`arena_manifold.{hpp,cpp}`,
`vortex_vm.cpp`, `relocation_marks.hpp`, `mesh_actor.hpp`).

Tally: **BLOCKING 0 · MAJOR 2 · MINOR 8**

## BLOCKING

None. Every cited file, function, field and line range exists; no fabricated APIs.

## MAJOR

### M-01 — Scalar `match` emit does not use `Find`/`Linked` (Track 4A item 1; P30 row)

- Doc (`…-plan.md:693–695`): "`match ... with` lowers to deterministic decision
  trees using `OpcodeKind::Eq`, `OpcodeKind::Find`, `OpcodeKind::Linked`,
  `OpcodeKind::Branch` (`compiler.cpp:1863–1896`)". Repeated at `:1008` (P30 row).
- Evidence: `compiler.cpp:1863–1896` mints only `OpcodeKind::Eq` (`:1889`),
  `gate()`→`OpcodeKind::Branch` (`:1505–1511`), plus `copy`/`emit`/`arithmetic`
  helpers and the shared `cells_->fail` fallthrough (`:1867`, itself a minted
  `OpcodeKind::Fail` per statement at `:2185`/`:2216`). `Find`/`Linked` are minted
  solely by `findOp`/`linkedOp` (`:1540–1562`) for `term.field` member access —
  never inside the `ExprKind::Match` arm.
- FIX: drop `Find`/`Linked` from the landed opcode list (they belong to the
  residual ctor/record-pattern work), or cite the member-access helpers.

### M-02 — Deliberation `host` names the wrong intention field (Track 4B item 3)

- Doc (`…-plan.md:781`): "`host` = the intention's `plan` goal host cell".
- Evidence: `plan` holds the *clause* cell — `meta.cpp:1445`
  `field("plan", refCell(arena, core_, clause))` where `clause` is
  `selectClause`'s pick — and the executor reads it as the spine carrier
  (`executor.cpp:3208–3214`, `+d.spin`/`+d.step`). The goal host cell is the
  `goal` field (`meta.cpp:1444`), the same cell `adoptGoal` passed to
  `selectClause` (`meta.cpp:1395`). `selectClause` enumerates `clausesOf(host)`
  (`meta.cpp:1291`, a `+d.clause` rank walk) plus behavior plans tables keyed by
  `textOf(host)` (`meta.cpp:1317`); a clause cell has an empty `+d.clause` rank
  and a clause label, so deliberation would always find zero untried arms.
- FIX: `host` = the intention's `goal` field cell — resolve the `goal`
  varsRecord → `+d.values` Int64 ref, the `goalOf` shape at
  `executor.cpp:2597–2602`.

## MINOR

### m-01 — `intentionArgs` use-site list is incomplete

- Doc (`…-plan.md:769–770`): "also used at `:2625, :2679, :2831, :3121, :3191`".
- Evidence: those five are real (`executor.cpp:2625, 2679, 2831, 3121, 3191`), but
  the lambda is also called at `:848` (subfrag `runFragment` args), `:3257` and
  `:3267` (`withOwner(intentionArgs(intention), intention)`). The lambda itself
  is confirmed at `executor.cpp:599–606`.
- FIX: mark the list non-exhaustive ("e.g.") or add `:848, :3257, :3267`.

### m-02 — `seedProgramImage` range truncates the function tail

- Doc (`…-plan.md:843`): "as `seedProgramImage` does at `lineage.cpp:241–343`";
  same range at `:830`.
- Evidence: `seedProgramImage` spans `lineage.cpp:240–357`; the cited range ends
  mid-function. The `restateScopeArms`/`restateRefSlots` calls and `return` sit
  at `:353–356` — outside the range, and exactly the P16 tail Track 4D item 2
  leans on. `zigzag::promote` itself is at `:284–285` (inside).
- FIX: cite `lineage.cpp:241–357` (or `:240–357`).

### m-03 — `markedRelocationSlots` attributed to `lineage.cpp` range

- Doc (`…-plan.md:849`): "(`restateRefSlots`/`restateScopeArms`/
  `markedRelocationSlots`, `lineage.cpp:85–186`)".
- Evidence: `restateScopeArms` (`lineage.cpp:85–118`) and `restateRefSlots`
  (`:130–188`, closes two lines past the cited `:186`) are defined there;
  `markedRelocationSlots` is only *called* at `lineage.cpp:186` — it is defined
  in `apps/common/xanadu/relocation_marks.hpp:90–103` (`harvestRelocationTargets`
  `:107–114`, `relocationTarget` `:46–64`).
- FIX: cite `relocation_marks.hpp:90–114` for the sweep helpers, or say "used at".

### m-04 — "zero `#Choice`/`#Fail`" overstates the landed match lowering

- Doc (`…-plan.md:695,703–704`): "zero `#Choice`/`#Fail` for the covered scalar
  cases" / "zero `#Choice`/`#Fail` for pattern matching".
- Evidence: the emit chains to `cells_->fail` (`compiler.cpp:1867`), a minted
  `OpcodeKind::Fail` cell (`:2185`,`:2216`) reachable whenever every arm guard
  refuses — the code's own comment says "An exhausted chain falls to #Fail"
  (`:1865–1866`). Accurate claim: no `#Choice`/`#Fail` is *minted for pattern
  tests*; zero choice points on `choiceStack_`.
- FIX: reword to "no `#Choice` minted; the chain's fallthrough is the
  statement's shared `#Fail` cell".

### m-05 — "only `compiler.cpp:219–224` unlinks a finished cursor" overlooks `pruneCursors`

- Doc (`…-plan.md:755`): "today only `compiler.cpp:219–224` unlinks a finished
  cursor".
- Evidence: `compiler.cpp:219–224` confirmed (static-eval cursor unlink on
  `+d.cursors` NEG/POS). But `VortexVM::pruneCursors` (`vortex_vm.cpp:241–260`)
  bulk-unlinks every `home+d.cursors` member except `keep`, called at actor
  spawn/resume (`mesh_actor.cpp:213,345`) — its own comment notes "the rank
  still carries prior incarnations' dead cursor cells". `cursorPC_` indeed never
  erases (`vortex_vm.cpp:208` insert-only), so the lifecycle concern stands.
- FIX: qualify "per-run" — "no per-run cursor disposal exists; only the
  static-eval path unlinks its own cursor, and `pruneCursors` sweeps dead
  cursors at actor boundaries".

### m-06 — Arm-cascade "stops exactly at `cp_arm`" is stronger than `:330` delivers

- Doc (`…-plan.md:740–742`): "the arm's `#Fail` cascade can only consume choice
  points carrying the arm cursor and stops exactly at `cp_arm` (`vortex_vm.cpp:
  330` cursor check)".
- Evidence: `vortex_vm.cpp:330` is `if (cursor && top.cursor && *top.cursor !=
  *cursor) return false;` — it fires only when *both* cursors are engaged. A
  `nullopt`-owned top CP is consumed by *any* cursor's `backtrack` (and
  `backtrack(nullopt)` pops regardless), so a stray nullopt CP below `cp_arm`
  would be eaten and its older mark released — the exact `floors_`/`slots_`
  hazard the item describes. The doc's own audit bullet (`:758–762`) concedes
  the nullopt bypass; executor.cpp:2695 already passes `std::nullopt` today.
- FIX: soften to "stops at the first engaged different-cursor CP; nullopt CPs
  below `cp_arm` remain a hazard — covered by the audit bullet", or require the
  audit to land first.

### m-07 — `executor.cpp:3354` is a check-and-return, not an assert

- Doc (`…-plan.md:749`): "`arena.outstandingMarks() == 0`, asserted at
  `executor.cpp:3354`".
- Evidence: `executor.cpp:3354–3355` is
  `if (arena.outstandingMarks() != 0) return std::unexpected(ActorError::
  ExecutionFailed);` — a runtime guard, not `assert()`. `arena_manifold.hpp:
  758` confirms `outstandingMarks()` is the raw floor count.
- FIX: "checked"/"guarded" instead of "asserted".

### m-08 — `decls.cpp:2085–2104` "Plan case loop" includes non-loop lines

- Doc (`…-plan.md:726`): "the `Plan` case loop (`:2085–2104`)".
- Evidence: `case DeclKind::Plan` opens `:2062` (guard confirmed at `:2067`);
  the multi-arm `for` loop proper is `:2091–2104` — `:2085–2090` is the
  explanatory comment plus `params`/`ordinal` setup. `Name`/`Name$k` synthesis
  confirmed at `:2101–2103`; `buildPlanArm` rename claim confirmed at `:1246`
  and `:1271–1295`.
- FIX: cite `:2091–2104` for the loop, or keep `:2085–2104` as the block.

## Verified-clean anchors (no action)

- `compiler.cpp:1250–1252` preflight `default:` refusal; `:1923–1925`
  `emitValue` `default:` (`jump(cells_->fail)`); `:1696+` `Binary` arm;
  `compiler.hpp:158–169` scalar-`Compiler` comment block.
- `compiler.cpp:713–788` scalar `Match` preflight; refusal of
  Ctor/Tuple/List/Record patterns at `:754–757` (`default:` arm).
- `decls.cpp:1223–1297` `buildPlanArm`; `:2062–2106` `DeclKind::Plan` case;
  `:2067` `!decl.body && decl.planArms.empty()` guard.
- `executor.cpp:262` per-turn base CP (`pushChoicePoint(exec.cursor, failOp)`
  before `m0`); `:599–606` `intentionArgs` lambda; `:766–781` `faultIntention`
  (PlanFailed + faults/faulted/ready/blocked_until); `:1435–1485` `spawn` verb
  (`stageOutbox("spawn", child, {})` at `:1479`); `:2721–2725` single-pass
  intention loop over a materialized rank snapshot; `:3038–3095` faults ladder
  (`vagent.max_intention_faults` `:3047`, `GoalFailed` `:3083–3085`);
  `:3208–3347` plan/body region; `:3230–3236` `liveName != bodyName` →
  `body_replaced` (`:3236–3237`); `:3272–3274` `!ok` → `faultIntention(i,
  "body")`; `:3426–3440` inside `route()` (spawn early-return `:3428`).
- `meta.cpp:1273–1348` `selectClause` (`std::unordered_set<CellRef> tried` at
  `:1274`, contains-check `:1330`); `:1341` `runFragment(*guard, callArgs,
  std::nullopt, whereFuel)` fresh-cursor precedent; `:844`
  `cursor.value_or(vm_.spawnCursor(*entry))`; `meta.hpp:327–329,430–434`
  signatures; `:1395` adoptGoal's `selectClause(goal, {}, whereFuel, args)`;
  `:1446` `field("tried", arena.makeCell())` — only `"tried"` occurrence in the
  tree, never written; `:1454` `field("bodyName", arena.makeCell(bodyName))`
  exact; `:506–711` `validate`; `:937`/`beliefTermEquals` `+d.step` term
  equality (`termEquals` wrapper `:992`); `:267` `planNamed`.
- `lineage.cpp:85–118` `restateScopeArms`; `:130–188` `restateRefSlots`;
  `:264–265` `harvestRelocationTargets` → `extraRoots` inside
  `seedProgramImage`; `:184–186` marked-slot restatement loop.
- `arena_manifold.hpp:746–758` `mark`/`release`/`discard`/`outstandingMarks`
  semantics match the doc's discard-on-success / release-on-failure spec;
  `arena_manifold.cpp:1674–1765` `release` LIFO `floors_.pop_back()` hazard;
  `arena_manifold.hpp:500` `consumeWork` throw; `:87` `Space::ownedManifold`
  `shared_ptr<const Manifold>`; `:324–327` overlay ctor.
- `vortex_vm.cpp:330` engaged-cursor top check; `:340`
  `setCursorOpcode(*cursor, cp.altOp)` redirect; `:349–367` `cut` pops to
  barrier + `discard(cp.mark)`; `:442` `runPipeline` and `:512`
  `evaluateCondition` pass `std::nullopt` to `executeOpcodeBody`; `:220–234`
  `spawnCursor` registers on `home+d.cursors` + `cursorPC_`.
- `meta.cpp:1372–1373`/`1376–1384`: `setIntentionField` writes
  `makeScalarCell` (Int64), `setIntentionRef` writes `refCell` — neither can
  write the text cell `bodyName` needs; the `field` lambda + `makeCell(string)`
  at `:1454` is the correct precedent.
- `vm.choiceStack()` exists (`vortex_vm.hpp:270`, span) so
  `cp_arm = vm.choiceStack().size()` is valid; cut-then-discard/release order
  is required and correct (young CP marks must pop before `m_arm`).
- `mesh_actor.hpp:120` `ActorLineage.base` is `const Manifold *` (non-owning);
  `lineage.hpp:51–52` `"d.left"`/`"d.right"` in `kGenesisDimensionNames`.
