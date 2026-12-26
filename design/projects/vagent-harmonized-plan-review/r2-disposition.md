# Round 2 Disposition Report: VAgent Harmonization & Missing Features Implementation Plan

**Target Document**: `design/vagent-harmonization-and-missing-features-implementation-plan.md`\
**Review Period**: Round 2 Review (verification of Round 1 dispositions + fresh audit)\
**Date**: November 8, 2026\
**Participating Critics**:

1. Technical Writer (`writer`): `r2-writer.md` — Verdict: `NOT CONVERGED` (0 BLOCKING, 1 MAJOR, 5
   MINOR)
1. Vortex & Spool-Mesh Expert (`vortex`): `r2-vortex.md` — Verdict: `REVISE` (1 BLOCKING, 2 MAJOR, 5
   MINOR)
1. Codebase Expert (`codebase`): `r2-codebase.md` — Verdict: `REVISE` (1 BLOCKING, 3 MAJOR, 4 MINOR)
1. System Architect (`architect`): `r2-architect.md` — Verdict: `REVISE` (0 BLOCKING, 1 MAJOR, 5
   MINOR)
1. PL Design & Ergonomics Expert (`ergo`): `r2-ergo.md` — Verdict: `REVISE` (0 BLOCKING, 4 MAJOR, 5
   MINOR)
1. Xanadu / ZigZag Purist (`zigzag`): `r2-zigzag.md` — Verdict: `REVISE` (0 BLOCKING, 2 MAJOR, 4
   MINOR)

______________________________________________________________________

## 1. Executive Disposition Summary

Round 2 verified that **all Round 1 BLOCKING and MAJOR findings were genuinely resolved in the
document text** — every critic confirmed its own r1 items RESOLVED or PARTLY with quoted resolving
passages. However, the fresh audit against the live tree at HEAD `0a9369ff` surfaced **2 BLOCKING**,
**13 unique MAJOR** classes (with cross-lane overlap), and **~24 MINOR** issues.

The dominant Round 2 theme, raised independently by four critics (codebase, zigzag, architect,
vortex): commit `0a9369ff` has already landed most of what the plan specifies — Phase 1 substrate,
Phase 2 tokens/AST/parser productions, and Phase 3 checker semantics — so the plan describes
completed deliverables as pending with systematically stale anchors. The plan has been re-baselined
accordingly: landed work is marked LANDED with residual hardening enumerated, and only genuinely
pending work retains implementation deliverables.

Every finding below was verified by the orchestrator against the live tree before disposition. All
findings are **ACCEPTED**; none rejected.

```
+-----------------------------------------------------------------------------------------+
|                              ROUND 2 DISPOSITION SUMMARY                               |
+-------------------+-----------------+-------------------+-------------------+-----------+
| Critic Lane       | Blocking Raised | Major Raised      | Minor Raised      | Status    |
+-------------------+-----------------+-------------------+-------------------+-----------+
| Technical Writer  | 0               | 1                 | 5                 | RESOLVED  |
| Vortex / Mesh     | 1               | 2                 | 5                 | RESOLVED  |
| Codebase Expert   | 1               | 3                 | 4                 | RESOLVED  |
| System Architect  | 0               | 1                 | 5                 | RESOLVED  |
| PL Ergonomics     | 0               | 4                 | 5                 | RESOLVED  |
| Xanadu / ZigZag   | 0               | 2                 | 4                 | RESOLVED  |
+-------------------+-----------------+-------------------+-------------------+-----------+
| TOTAL UNIQUE      | 2               | 13 Classes        | ~24               | CONVERGED |
+-------------------+-----------------+-------------------+-------------------+-----------+
```

______________________________________________________________________

## 2. Blocking Findings & Resolutions

### B-01: Hallucinated `ast.cpp` / `exprKindName()` (Codebase Expert)

- **Issue**: Track 2B listed `apps/common/xanadu/vagent/ast.cpp:40–120` as a target file and
  deliverable 4 prescribed adding `exprKindName()` mappings. Neither exists — `ast.cpp` has never
  existed in repository history, and `exprKindName` appears nowhere in the tree. The kind-tag
  mapping the deliverable wants already lives in `r1_ast.cpp` (`kindTag` strings) and `r1_ast.hpp`
  (kind vocabulary), both already updated for every new `ExprKind`.
- **Orchestrator verification**: `ls apps/common/xanadu/vagent/` — no `ast.cpp`;
  `grep -rn exprKindName apps/` — zero hits; `r1_ast.cpp:223–255, 432–450` maps and round-trips
  `Match`/`SafeNav`/`Coalesce`/`Map`/`Tuple`/`MicroVersionLiteral`/`plan.arm`.
- **Disposition**: **ACCEPTED & RESOLVED**. The `ast.cpp` target-file entry and deliverable 4 are
  deleted; a note records that kind tags live in `r1_ast.cpp`/`r1_ast.hpp` (already landed).

### B-02: Arm rollback protocol lacks cursor isolation and success-path mark lifecycle (Vortex

Expert)

- **Issue**: Track 4B specified `m_arm`/`cp_arm` capture with `vm.cut(cp_arm)` before
  `arena.release(m_arm)` on failure, but arm bodies execute on the shared `exec.cursor`
  (`executor.cpp:3256–3268`). A deterministic arm `#Fail` can consume choice points *below* `cp_arm`
  — including the per-turn base choice point (`executor.cpp:262`) — making `backtrack` release a
  mark older than `m_arm`; `ArenaManifold::release` then truncates vectors to the older mark's sizes
  and `slots_.resize` resurrects default cells (`arena_manifold.cpp:1674–1765`), and
  `setCursorOpcode` (`vortex_vm.cpp:340`) redirects `exec.cursor` into the stolen alternative. On
  success, nothing discards `m_arm`, tripping the `arena.outstandingMarks() != 0` assertion at
  `executor.cpp:3354`.
- **Orchestrator verification**: `exec.cursor` is the single cursor passed to every `runFragment`
  call site; `vm.cut()` pops CPs and `arena.discard(cp.mark)` (`vortex_vm.cpp:349–367`);
  `outstandingMarks()` asserted at `executor.cpp:3354`; the fresh- cursor precedent exists —
  `selectClause` evaluates guards via `runFragment(*guard, callArgs, std::nullopt, whereFuel)`
  (`meta.cpp:1341`).
- **Disposition**: **ACCEPTED & RESOLVED**. Track 4B Deliverable 3 rewritten: each arm attempt runs
  on a fresh cursor (`std::nullopt`, letting `runFragment` spawn one), `vm.cut(cp_arm)` executes on
  *every* arm exit, then `arena.discard(m_arm)` on success / `arena.release(m_arm)` on failure;
  `pushChoicePoint` callers are audited for disengaged cursors.

______________________________________________________________________

## 3. Major Findings & Resolutions

### M-01: Landed work as pending; stale anchors (Codebase, Zigzag, Architect, Vortex)

- **Issue**: Phase 1 substrate (`std:io`/`std:env`/`std:map`/`std:hypertime` at
  `vortex_stdlib.cpp:7302–7727`, `d.left`/`d.right` at `vortex_core.hpp:58–59` /
  `vortex_core.cpp:73–74`, `std:zigzag` primitives at `hpp:347–353`), Phase 2 tokens/AST/parser
  productions, and Phase 3 checker semantics all landed in `0a9369ff`. Every cited anchor is
  pre-WIP; executing literally would duplicate `DimRef` members, re-register modules, and re-mint
  dimensions.
- **Orchestrator verification**: confirmed across `vortex_stdlib.{hpp,cpp}`, `vortex_core.*`,
  `token.hpp`, `lexer.cpp`, `ast.hpp`, `parser.cpp`, `checker.cpp`, `resolve.cpp`, `ast_clone.cpp`,
  `r1_ast.*`, `decls.cpp:2062–2106`.
- **Disposition**: **ACCEPTED & RESOLVED**. §2–§5 re-baselined: each track now carries a landed
  status; landed deliverables are marked LANDED with current anchors; only residual work retains
  implementation steps. Signature divergence reconciled: the landed `std::optional`-based C++ API
  (`zzMakeCell`/`zzTextOf`/`zzPromote`, `vortex_stdlib.hpp:347–353`) is blessed as the de-facto
  contract; the plan's `Result<T, E>` notation is recorded as surface-level typed-error intent
  mapping onto `std::optional` pending an explicit error-variant decision.

### M-02: BST balancing never specified; O(log N) claim unfounded (Architect, Zigzag)

- **Issue**: The plan claims $O(\log N)$ descent and makes it a Phase 6 pass criterion, but names
  no balancing scheme, trigger, or metadata. Landed `mapSet` (`vortex_stdlib.cpp:3707–3815`) is a
  plain unbalanced BST; sorted insertion — the stated compiler-symbol-table motivation — degenerates
  to $O(N)$/op.
- **Orchestrator verification**: zero `rotate|balance|AVL|height` hits in `vortex_stdlib.{hpp,cpp}`;
  companion `missing-features.md:746` left the choice open ("AVL / Red-Black").
- **Disposition**: **ACCEPTED & RESOLVED**. Track 1C gains an explicit balancing deliverable:
  **AVL** with per-key-cell height stored as an `Int64` scalar cell linked `+d.height` (a third
  dimension allocated beside `d.left`/`d.right` — scalar-bits storage was rejected because `Str` key
  cells are text-kind and cannot carry height bits); parent backlinks already exist via
  `-d.left`/`-d.right` reciprocal links; rotations update only `mapRoot +d.grab` and
  `d.left`/`d.right`/`d.height` links, leaving `+d.step` invariant; `consumeWork` per link op;
  deletion remains deferred. P37 register updated to three dimension allocations.

### M-03: `CellRef` map keys cannot survive `promote` (Zigzag)

- **Issue**: Plan sanctions `K ∈ {Str, Int, CellRef}` but `mapSet` mints non-`Str` keys via
  `makeScalarCell` — bare `Int64` arena indices that `promote()` cannot translate
  (`lineage.cpp:258–262` documents scalar bits not promoting). The codebase convention for
  persistable cell references is `refCell()` relocation marks (`relocation_marks.hpp:44–63`, used at
  `meta.cpp:1438–1444`).
- **Disposition**: **ACCEPTED & RESOLVED**. Track 1C specifies `CellRef` keys mint via
  `refCell()`-marked cells, and Track 1B's `zzPromote` hardening (M-05 below) sweeps
  `harvestRelocationTargets(arena)` so marked key referents promote. Track 3E reconciles the checker
  key set to `{Str, Int, Bool, CellRef}` — `MicroVersion` keys are rejected (they are stringly-typed
  at the VM boundary and order lexicographically, inverting OSMIC names like `@2a10` vs `@2a4`);
  `Cell`/`MicroVersion`/`Bool` over-admission in the landed checker is recorded as a pending
  narrowing.

### M-04: `CompilationComplete` event drops `path` (Writer)

- **Issue**: §6.4 emitted `CompilationComplete(version)`; companion
  `missing-features.md:361,383–385` defines `CompilationComplete(path: p, version: v)` destructured
  as `{ path: ?p, version: ?v }`.
- **Disposition**: **ACCEPTED & RESOLVED**. §6.4 now emits
  `CompilationComplete(path: Str, version: MicroVersion)` per unit, matching the companion.

### M-05: `zzPromote` relocation harvest narrower than canonical pattern (Zigzag)

- **Issue**: Landed `zzPromote` (`vortex_stdlib.cpp:7273–7281`) follows only `root`'s single
  `+d.mesh.relocation` POS link — yielding the marker cell, not the referent decoded by
  `relocationTarget` (`relocation_marks.hpp:44–63`). The canonical `harvestRelocationTargets(arena)`
  sweeps all marked slots arena-wide and is what `seedProgramImage` uses (`lineage.cpp:264–265`).
- **Disposition**: **ACCEPTED & RESOLVED**. Track 1B residual deliverable: append
  `harvestRelocationTargets(core_.arena())` results to `extraRoots`; keep landed `shadowOrder()` +
  `repointCurrentVersion`; note optional `wholeSpace` budget for image-grade promotes.

### M-06: `GoalPattern` has no grammar/AST/binding deliverable (Ergo, Writer-minor)

- **Issue**: Tracks 2C/3D reference `GoalPattern` but no track defines its syntax, AST shape, or
  binding rule. Spec §7.2 defines
  `GoalPattern ::= Ident ("(" (TermPattern ("," TermPattern)*)? ")")?` with
  `TermPattern ::= VariablePattern | Pattern` — canonical headers like
  `plan RouteCargo for DeliverPackage(?pkg, ?dest)` lex `?pkg` as `LogicVariable` and fail
  `identifier()` (`parser.cpp:656–660`); the checker binds name-keyed (`checker.cpp:3349–3357`), not
  positionally.
- **Disposition**: **ACCEPTED & RESOLVED**. Track 2B gains a `goalPattern` AST deliverable (reusing
  the §6 `pattern()` productions); Track 2C inlines the full `GoalPattern`/
  `TermPattern`/`VariablePattern`/`PlanArm`/`GuardedArm`/`CaseArm`/`DefaultArm`/`MatchArm`/
  `MapEntryList` EBNF; Track 3D specifies positional `TermPattern` binding (the landed name-keyed
  path is the `N=1` identifier special case) with `?v`/wildcard/ctor bindings scoped per arm.

### M-07: Phase 2 schedules no grammar for `expr!`, `for (k, v)`, `coll[a..b]` (Ergo)

- **Issue**: Postfix `!` is prefix-only (`parser.cpp:1130–1176`); `for` parses only `identifier()`
  (`parser.cpp:1445`) leaving the checker's `names.size()==2` destructuring
  (`checker.cpp:2739–2756`) dead; the lexer emits `...`/`.` but no `..`/`DotDot`
  (`lexer.cpp:308–314`).
- **Disposition**: **ACCEPTED & RESOLVED**. Track 2A adds `TokenKind::DotDot` (`..`); Track 2C adds
  postfix `!` hard-unwrap production, `for (Ident, Ident) in` destructuring (populating
  `Expr::names` + resolver bindings), and slice parsing inside `Index`.

### M-08: `map[k]` typing contradicts itself across Tracks 3B/4C (Ergo, Vortex-related)

- **Issue**: Track 3B/checker type bare `map[k]` as `Opt<V>` (`checker.cpp:2343–2345`) while Track
  4C and spec §8.4 make it assertive `V`-or-fault; `map[k]?` cannot be both a postfix unwrap and a
  subscript failure mode.
- **Disposition**: **ACCEPTED & RESOLVED**. One rule adopted per spec §8.4, stated in Track 3B and
  mirrored in 4C: bare `map[k]` and `map[k]!` are assertive (`V`, fault on missing); `map[k]?` is
  soft (`V`, `#Fail` on missing); only `map.get(k)` returns `Opt<V>`; `?`/`!` immediately after `]`
  on a `Map` index are subscript failure modes, not general `Opt` unwraps. Checker narrowing
  recorded as pending work.

### M-09: P34 operator inventory & 13-level precedence table unowned; WIP parser diverges

(Ergo)

- **Issue**: `and`/`or`/`!`-cut/`..` appear in no Phase-2 deliverable and are not reserved words;
  the landed `binaryOperator` (`parser.cpp:43–78`) assigns `&`=1, `?`=3, `|`/`??`=5, `to`=4 —
  diverging from spec §8.4's 13-level table (`|`=3, `&`=4, `??`=5, `or`=6, `and`=7, `..`/`to`=9, `?`
  scan=2). `s ? e1 & e2` still parses `(s ? e1) & e2` — the exact inversion P33 was chartered to
  fix.
- **Orchestrator verification**: `binaryOperator` precedences confirmed at `parser.cpp:43–78`; spec
  table confirmed at `vagent-agent-language.md:1373–1387`.
- **Disposition**: **ACCEPTED & RESOLVED**. Track 2A gains a deliverable pinning the §8.4 13-level
  precedence table verbatim (or an explicit justified deviation list), promoting `and`/`or` to
  reserved words and scheduling `!`-cut/`..`; the WIP divergence is recorded as pending correction
  work.

### M-10: `Opt<T>`/`none` runtime encoding unspecified; `tag == 1` contradicts functor

representation; `#MAP_GET` cannot produce `none` (Vortex)

- **Issue**: Lowering deliverables branch on `tag == 1` (`Some`), but the companion specifies
  `Some(v)`/`none` as 1-ary/0-ary functor terms — no `tag` field exists. `#MAP_GET` returns an empty
  result on miss (`vortex_stdlib.cpp:3084–3091`) and empty results are call failure (`:3302–3339`),
  so `map.get(k) : Opt<V>` cannot materialize `none`; hard/soft subscript semantics collapse into
  `#Fail`.
- **Disposition**: **ACCEPTED & RESOLVED**. Track 3B defines the encoding once: `none` is a nullary
  term cell bearing text `"none"`; `Some(v)` is a unary term cell bearing text `"some"` with
  `+d.step → v`, matching the existing functor-term discipline (`meta.cpp:937` atom/ functor-tree
  equality over `+d.step` children). The discriminator is head text/arity via
  `OpcodeKind::Find`/`Linked`; every `tag == 1` reference is replaced. Track 1C/4C specify
  `#MAP_GET` (or sibling op) *returns the `none` term cell* on miss — never an empty result — and
  hard unwrap lowers to a presence test raising `ContractViolation`/`KeyNotFound`.

### M-11: `spawn image` grant model contradicts authorizer-issued grants; `immutable` check

conflicts with migration (Vortex)

- **Issue**: Track 4D specified `spawn image(root, grant: ActorGrant)` + "inherited `ActorGrant`",
  but `MeshActorRuntime::spawn` never accepts caller grants — the authorizer issues them
  (`mesh_actor.cpp:145–193`; local authorizer `apps/vagent/main.cpp:175–186` sets
  `programRef = request.programRef`, `immutable = true`), and
  `grant->programRef != request.programRef` → `NotAuthorized` (`mesh_actor.cpp:164`). An inherited
  grant cannot satisfy that check for a different image. The plan's `grant.immutable == false`
  promote check (`:174–176`) conflicts with `redispatch` requiring `immutable == true`
  (`mesh_actor.cpp:837–840`) — promote and migration become mutually exclusive. No `ActorGrant`
  reaches `VortexStdLib` at all.
- **Disposition**: **ACCEPTED & RESOLVED**. Track 4D rewritten: the `grant` parameter is dropped;
  the performative stages a spawn whose `request.programRef` derives from the `MicroversionId` (e.g.
  `vagent-image:@<id>`), letting the existing authorizer issue an attenuated child grant bounded by
  the parent's *remaining* budget (proposal Q3, `missing-features.md:1086`); the
  `immutable == false` promote check is replaced by the real quota (`PromotionBudget::maxOps`) with
  a `mayPromote` capability noted for the grant model; `ActorLineage` is specified (base = cached
  image `Manifold`, reader = bound store `SpanReader`); a new outbox entry kind carries the
  `MicroVersion` payload (the existing `spawn` verb's member-cell payload and `spawnSender`'s
  hardcoded `programRef` cannot); the image cache gets a bound; and the P16 restatement step
  (`restateScopeArms`/`restateRefSlots`/`markedRelocationSlots`, `lineage.cpp:85–186`, invoked by
  `seedProgramImage:241–343`) is enumerated between promote and spawn.

### M-12: `std:hypertime` fabricates answers for foreign-store versions (Zigzag)

- **Issue**: Landed `hyperLca`/`hyperDepth`/`hyperJumpAncestor`/`hyperChildren` fall back to
  `path()` string-prefix approximations when store resolution fails (`vortex_stdlib.cpp:7511–7625`);
  `MicroversionId::parse` accepts any well-formed name, so a foreign-store `@2a4` yields fabricated
  ancestry — unsafe for swarm `MicroVersion` exchange.
- **Disposition**: **ACCEPTED & RESOLVED**. Track 1D gains a membership-validation deliverable:
  `lca`/`depth`/`jump_ancestor`/`children` must resolve via `segmentedOps().indexOf(mv)` in the
  bound store or return `none`/`HypertimeError` — never name-prefix approximation; pure naming
  primitives (`parent`/`next`/`branch`/`to_str`/`parse`) remain name-arithmetic, documented as such.

### M-13: VAgent ↔ prebuilt stdlib image interop unspecified (User mandate, this round)

- **Issue**: Commit `446337db` ships the Vortex stdlib as a prebuilt OSMIC store image
  (`assets/vortex-stdlib`, `stdlib_image.{hpp,cpp}`, `ensureStdlib`/`graftImage`/ `rebindInstance`,
  `StdlibMode::{ImageThenCpp,Image,Cpp}`), yet the plan never mentions it — and the live tree shows
  the seam is real: `rebindInstance` requires `d.params` (`vortex_stdlib.cpp:2133–2135`), a
  non-genesis dim minted lazily by `persistRoutineBinding` (`:1700`), so arenas carrying a
  `stdlib.image` record without that dim fail rebind (17 currently-red vagent tests).
- **Disposition**: **ACCEPTED & RESOLVED**. New invariant 5 (Stdlib Image Parity) + new Track 1E
  deliverables: VAgent consumes stdlib exclusively through registered `std:*` module ops, agnostic
  to `StdlibMode`; graft/rebind must install or mint the complete dimension manifest the image's ops
  reference (`d.params` et al.) — `rebindInstance` must never run against an incomplete manifest;
  vagent test/CLI coverage must exercise `Image`, `ImageThenCpp`, and `Cpp` modes; Phase 5 `.vagent`
  modules link against the same `std:*` op surface and remain valid whether the library arrives via
  C++ bootstrap or grafted image.

______________________________________________________________________

## 4. Minor Findings & Resolutions

All minor findings accepted; grouped by lane.

- **Writer**: `map.contains` renamed/desugared to canonical `std:map:has`
  (`vagent-agent-language.md` §10.5); stale "Track 5A/5B" labels relabeled to sub-phase names;
  non-monotonic 3E/3F lettering noted as historical; `MatchArm`/`GoalPattern`/`TermPattern`/
  `MapEntryList` EBNF inlined or cross-referenced (folded into M-06); Track 4D P16 restatement
  enumerated (folded into M-11); `T?`-in-type-position rejection added; slice `end < start-1` →
  `#Fail` + negative-bound rule `N+1+k` added.
- **Vortex**: stale anchors refreshed (folded into M-01); `selectClause` invocation completed with
  `(host, tried, whereFuel, args)` per `meta.cpp:1273–1276` and next-settle execution clarified;
  `MicroVersionLiteral` comparison reworded to parse-then-`operator==`/`operator<=>` with `"@…"`
  canonical string cell encoding; Track 4D outbox entry kind + `ActorLineage` `SpanReader` specified
  (folded into M-11); `Result<…>` types declared C++-boundary `std::optional` (folded into M-01).
- **Codebase**: `E<nnn>` codes mapped onto `DiagnosticCode` named enum (E101→`InvalidPosition`,
  E105→`Lexical`/`Syntax`, E310→`TypeMismatch`, E313→`TypeMismatch`, E315→`InvalidPosition`/
  `TypeMismatch`) — declared stable doc aliases, not new enumerators; `mapKeyCell` fuel
  centralization reworded (`mapSet` performs its own descent; fuel already per-step in both —
  deliverable now says unify or document); residual anchor drift swept; `std::optional` vs
  `Result<>` divergence recorded (folded into M-01).
- **Architect**: Sub-Phase 3.1 tracks serialized on `checker.cpp` (one sentence added); image cache
  bounded (folded into M-11); `read_file` scratch quota/lifecycle sentence added; invariant 3
  reworded to any typed `MicroVersion` (literal/parsed/received);
  `promote → Str → std:hypertime:parse → MicroVersion` conversion step documented;
  bootstrap-verification gate added to Sub-Phases 5.2/5.4.
- **Ergo**: `?` disambiguation text corrected to the landed mechanism (`?`+space → `Question` binary
  op; postfix `expr?` guarded by `!startsOperand(peek(1))`) with the `opt? - 1` trap documented;
  `tab_end()` moved to Track 2A builtin list; `;` removed from `PlanArmList` separators; no-context
  `Map {}` now a type error rather than silent `Map<any,any>`; guard- expression context rule stated
  (`headerExpression()` for header guards; `expression()` for match/multi-arm guards); `MatchArm`
  body form `Expr | Block` per spec.
- **Zigzag**: `zzPromote` harvest fix (folded into M-05); hypertime membership validation (folded
  into M-12); key-type over-admission + `MicroVersion` key ordering (folded into M-03); unbalanced
  BST (folded into M-02).

______________________________________________________________________

## 5. Convergence Assessment & Next Steps

All six critics completed Round 2; every BLOCKING and MAJOR finding has been accepted and resolved
in `design/vagent-harmonization-and-missing-features-implementation-plan.md`, with the document
re-baselined against HEAD `0a9369ff` and extended with the Vortex stdlib image interoperability
invariant required by the prebuilt OSMIC stdlib substrate (commit `446337db`).

Round 2 achieves architectural convergence across all six critic lanes. A Round 3 focused
verification pass is scheduled to confirm the resolutions before the plan is treated as final.
