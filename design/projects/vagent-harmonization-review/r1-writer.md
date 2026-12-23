# Round 1 critique: Technical Writer (vagent-harmonization-and-missing-features-implementation-plan.md)

Tally: 4 BLOCKING, 11 MAJOR, 9 MINOR. VERDICT: NOT CONVERGED.

## BLOCKING (condensed)
1. (§2.3–§5.4 doc-wide) Status markers systematically falsify landed state — nearly every
   spot-checked RESIDUAL/PENDING describes landed work (marks pipeline, AVL d.height,
   zigzag dispatch+signatures, checker admissions, image_spawn/rebindInstance,
   and/or/DotDot tokens, goalPattern, SoftUnwrap/HardUnwrap, for(k,v), MatchArm bodies).
2. (§8 P35 vs §3.3) MatchArm bare-Expr: register says residual w/ stale cite, body+code say landed.
3. (§4.1 Track 3B vs §5.1 Track 4A) Two incompatible Opt<T> encodings specified; landed is
   erased payload-or-noneCell, Track 3B functor-term spec never retired.
4. (§3.2/§3.3 vs §4.1/§4.2) Residual-vs-LANDED self-contradictions: GoalPattern AST, unwrap
   nodes, for-destructuring marked residual in early tracks, landed in later ones.

## MAJOR (selected)
- file:line citations pervasively drifted (~500-900 lines in vortex_stdlib.cpp; parser/checker/
  decls/executor/meta/mesh_actor/arena_manifold/foreign_op_handle/vortex_vm all shifted).
- #MAP_GET miss contract + #OPT_UNWRAP_HARD semantics misstated (hard unwrap does NOT fault).
- Track 4C item 2 "translate to 0-based i-1" contradicts landed 1-based ops.
- Test matrix names nonexistent files (vagent_multi_arm_plan_test.cpp, vagent_hypertime_test.cpp),
  omits landed vagent_marks_test.cpp, no Phase-5 row, no status column.
- Track 1C item 5 factual claims false (key set, import allowlist contents).
- Track 2A items 6-8 partially stale; precedence divergence itself VERIFIED REAL.
- Module ordinals inconsistent ("12th"/"13th" vs enumeration).
- Bare §N refs ambiguously mix this doc's sections with companion docs' sections.

## MINOR (selected)
- Quoted diagnostic "M0 lowers one agent decl" doesn't match actual string.
- Track header vocabulary inconsistent (LANDED vs LANDED+RESIDUAL vs PENDING).
- ast.hpp variant count wrong (14 new ExprKinds, not 12).
- P33 row cites parser.cpp:1369 (wrong — that's record()).
- std:zigzag landed surface is 12 ops, not spec'd 6.
- Informal "~:" citation style at line 205.
