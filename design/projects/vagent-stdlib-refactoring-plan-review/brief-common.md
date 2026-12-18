# Review Brief — `design/vagent-stdlib-refactoring-plan.md`

- **Target Document:** `design/vagent-stdlib-refactoring-plan.md`
- **Companion Documents:** `design/vagent-language-harmonization.md`,
  `design/vagent-agent-language.md`, `design/vagent-open-question-resolutions.md`,
  `design/vagent-harmonization-and-missing-features-implementation-plan.md`,
  `design/vagent-self-hosting-migration.md`, `design/vagent-metacircular-compiler-implementation.md`
- **Code Under Refactor:** `apps/common/xanadu/vagent/stdlib/*.vagent` (13 modules)
- **Language Implementation:**
  `apps/common/xanadu/vagent/{lexer,parser,checker,compiler, executor,meta,r1_ast}.{cpp,hpp}`,
  `apps/common/xanadu/vortex/vortex_stdlib.cpp`
- **Review Directory:** `design/projects/vagent-stdlib-refactoring-plan-review/`

## Context the critics must hold

This is a **pre-load-bearing refactor plan** for the `.vagent` standard library. Every
pass/cognitive module (`lexer`, `parser`, `ast`, `expand`, `resolve`, `checker`, `emitter`, `decls`,
`fragment`, `mind`, `arbitration`) is an `agent` decl containing only `var`s and member `def`s —
**no `on` clauses**, so nothing executes them today. Member `def`s are unreachable outside agent
scope (`VagentLineageTest.MemberDefCallRefusesOutsideAgentScope`) and `import` lines are capability
gates only — there is **no cross-module def dispatch** (the metacircular plan's §5.2 residual). Only
`compiler.vagent` (`behavior StagedCompiler`) and `coordinator.vagent` are live/tested.

Consequences the plan is built around (verify them, don't assume them):

1. Changes are verified by *checker-clean + R1-parse*, not runtime behaviour, until 5.2 lands.
1. "Dedup" cannot mean "extract a shared module" — no top-level `fn`, no cross-module member-def
   call. Only *sibling* member-def calls inside one agent are the proven sharing mechanism.

## Standing Rules (`AGENTS.md` / `GEMINI.md` / `vortex-design-critique`)

- **Argued, not asserted:** Every design choice or stage boundary must cite the code (`file:line`),
  price the cost in bytes/cycles/links/cells, and state what alternative was refused.
- **Cells and dimensions over C++ side tables and bit-packing:** Any durable or runtime structure
  must live in the manifold (`ArenaManifold` / `Store`) on filed dimensions and respect the 2-degree
  ZigZag rank invariant (at most one posward and one negward neighbor per `(cell, dim)`).
- **No sentinels outside wire/on-disk formats:** APIs use `std::optional` or `std::expected`, never
  `noCell`.
- **Vortex over C++:** New C++ code must justify why it isn't written in Vortex/VAgent; new Vortex
  stdlib code must leverage existing stdlib functions.
- **Proposal Register:** Every change to existing code must be tracked in the numbered Proposal
  Register (`P<k>`).
- **Convergence Criterion:** All seven critics (`writer`, `vortex`, `codebase`, `architect`, `ergo`,
  `zigzag`, `harmonization`) must return `VERDICT: CONVERGED` with 0 `BLOCKING` and 0 `MAJOR`
  findings.

## The `?` scan operator — settled context (do NOT re-litigate)

The binary infix `subject ? scan_expr` **is retained** in the language (P33 Form B,
`vagent-language-harmonization.md` §4.2; grammar `'scan' Expr 'with' Block` is the *only* `scan`
keyword form). The owner has ruled it **stays for now** — the overload concern (`?var` / `opt?` /
`??` / `?.` already share the sigil) is recorded but deferred as a "more pressing issues" item.
`scan subject with { ... }` is the recommended multi-statement form. This refactor eliminates the
*Bool-wrapper idiom* `let res := c ? any(SET); if res > 0 then true else false`, **not** the
operator. Critics should evaluate whether the plan's Track A/B/C treatment of `?` is correct *given
that `?` stays*.

## Output Format for Critics

Each critic writes its findings to
`design/projects/vagent-stdlib-refactoring-plan-review/r<N>-<role>.md` using:

```markdown
# Round <N> critique: <Role Name> (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root.
Tally: <B> BLOCKING, <M> MAJOR, <m> MINOR.

## Status of previous BLOCKING/MAJOR findings (Rounds 2+ only)

- R<prev>.1 (<short title>): RESOLVED | PARTLY | OPEN — <one-line reason>

## BLOCKING

### 1. (§X.Y, line L) <Short title under 80 chars>

**Problem:** <Precise statement of the defect or contradiction.>

**Evidence:** <Exact quotes from the doc + file:line citations from the repository.>

**Fix:** <Concrete replacement wording, grammar production, cell/dimension topology, or proposal.>

## MAJOR

### 1. (§X.Y, line L) <Short title under 80 chars>
...

## MINOR

### 1. (§X.Y, line L) <Short title under 80 chars>
...

VERDICT: CONVERGED | NOT CONVERGED
```

## Severity definitions

- **`BLOCKING`**: The plan cannot work as specified, violates a hard invariant, or contradicts
  existing code/docs without a numbered proposal.
- **`MAJOR`**: An implementer would build the wrong thing, hit an unspecified failure/edge case, or
  be blocked; a layer boundary or C++-vs-Vortex rule is violated; a proposal lacks justification,
  pricing, or a fallback.
- **`MINOR`**: Wording polish, table/diagram formatting, minor redundancy, non-blocking
  clarifications.
