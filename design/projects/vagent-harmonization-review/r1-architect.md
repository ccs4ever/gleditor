# Round 1 critique: System Architect (vagent-harmonization-and-missing-features-implementation-plan.md)

Tally: 2 BLOCKING, 3 MAJOR, 7 MINOR. VERDICT: NOT CONVERGED.

## BLOCKING (condensed)
1. (§6.1-6.3) "Compiler pass migration" has no acceptance oracle; landed modules are inert
   scaffolds/classifier stubs, NOT migrated passes — lexer.vagent is a str_slice char guesser,
   parser.vagent keyword+precedence tables, checker.vagent stringly helpers, emitter.vagent stale
   57-opcode table (enum now 68), ast.vagent divergent kind tags vs kR1AstKinds(42),
   mind/arbitration fixed-slot toys; NO module has an `on` clause; agent decls can't mount
   (only skill/behavior do). §6.1/§6.3 carry no status block at all.
2. (§1, §6-§7) No C++ compiler retirement path — lexer/parser/expand/resolve/checker/compiler/
   decls/frontend/ast_clone/r1_ast (~15k LoC) never addressed: no shim, no deletion, no Makefile
   change, no statement whether C++ frontend is permanent stage-0. Quine criterion under-specified
   (Stage-1/2/3 undefined; Merkle-root criterion weakened to "modulo serial labels" unjustified;
   .vagent emitter prerequisites unnamed).

## MAJOR (condensed)
3. (§6.2 residuals) List incomplete/unsequenced: agents can't be passes (need behavior/module-def
   reshape); StageCompleted product contract unspecified (R1 AST cells on d.ast.kinds?);
   stage order contradicts pipeline (expand before resolve vs real resolve→expand — FIXED in
   compiler.vagent this round); member-def vs cross-module dispatch plausibly one mechanism;
   residuals not tagged by milestone (quine vs swarm).
4. (§6.1-6.3 + stdlib/*.vagent) Systemic DRY violation — modules re-encode engine vocabularies as
   divergent stringly tables (ast kind tags, opcode table, 4th meta-verb copy, keyword subset,
   precedence table); mind/arbitration shadow engine cognition (belief/intention slots invisible
   to real d.clause banks).
5. (§5.4, Track 4D) Spawn-grant attenuation covers spawnImage only; ordinary spawn path has no
   parent-budget wiring (mesh_actor.cpp:150-155 parentBudget=nullptr) — recursive spawn multiplies
   quota; units>2 is unflagged arbitrary ceiling.

## MINOR (selected)
- stage_* defs dead code (behavior members unreachable; walk hardcodes table).
- Blanket PENDING markers stale (moduleCall/host ops/map/marks/image outbox landed).
- CompileCompleted{image: Str} placeholder; CompileAll{units: Int} vs spec's per-path contract.
- emitSpine doesn't recurse — nested-verb fix needs recursive segment splitting, not just reuse.
