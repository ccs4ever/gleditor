# Round 1 critique: Vortex & Spool-Mesh Expert (vagent-harmonization-and-missing-features-implementation-plan.md)

Tally: 4 BLOCKING, 2 MAJOR, 3 MINOR. VERDICT: NOT CONVERGED.

## BLOCKING (condensed)
1. (§1.3, §5.2 Track 4B) runArm cursor mechanism misstated — plan prescribes nullopt-cursor;
   landed code explicitly spawnCursor("plan_arm") + disposeCursor on all exits.
2. (§5.3 Track 4C item 6) metaVerbNameOf "no qualifier check" premise FALSE — decls.cpp:342-345
   already refuses module-qualified callees; the feared misclassification cannot occur.
3. (§2.3/§5.4/§8 P27-P39) P39 harvest→promote→restate pipeline specified as missing but LANDED —
   zzPromote restates before repointCurrentVersion; publishValueImpl/importValue/mergeValues all
   harvest+restate; P16 inventory already dims-agnostic; Track 1B contradicts Track 1C item 5.
4. (§5.3-5.5, §2.3-2.4) Lowering/checker/marks/AVL/hypertime store checks landed but marked
   pending/residual — moduleCall tables, real preflight/emit cases, #MAP_SET 4-arg marks,
   AVL height code, store-membership checks all verified present.

## MAJOR
- Systematic file:line citation drift across the document.
- Track 4D ~80% landed but marked wholesale PENDING; actual remaining surface work unnamed
  (spawn image(...) syntax, executor staging of "image" kind, setImageSender wiring).

## MINOR
- Quoted "M0 lowers one agent decl" diagnostic doesn't exist verbatim.
- Track 4C item 1 "i-1 bridge" contradicts landed 1-based VM op semantics.
- "Parent remaining budget" counter fields unnamed though quota machinery exists.
