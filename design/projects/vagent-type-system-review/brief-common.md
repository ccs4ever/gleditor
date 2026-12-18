# Review Brief — `design/vagent-type-system-rationalization.md`

- **Repo root:** `/data/git/gleditor-restore/.worktrees/metacircular-compiler`
- **Target document under review:** `design/vagent-type-system-rationalization.md`
- **Review directory:** `design/projects/vagent-type-system-review/`
- **Round 1 records:** `findings.md` (verified investigation), `r1-*.md` (eight expert reviews),
  `r1-disposition.md` (orchestrator rulings → doc §7).

## Context

The target document takes a whole-system look at the VAgent type system: a verified inventory of the
grammar, checker knowledge, lowering subset, and a 27-item carve-out catalog (§2.4); six design
tensions (§3); five rationalization directions D1–D5 (§4); and a round-1 disposition (§7) adopting
**D2 minimal coherence now → D3 Cell-formalized end-state → D4-lite only if earned; D5 rejected**.

Your job in rounds 2+ is to critique the *document as it stands*: are its factual claims true, are
its dispositions sound, does the adopted direction actually rationalize the carve-outs it catalogs,
and are §7.4's open questions resolved correctly for your domain.

## Companion documents

- `design/projects/vagent-type-system-review/findings.md` — the verified codebase investigation that
  §2 summarizes; the primary evidence base.
- `design/vagent-agent-language.md` — canonical spec (§8.7 types, §8.9 grammar, §1 status table).
- `design/vagent-metaprogramming.md`, `design/vagent-runtime-grounding.md`,
  `design/vagent-self-hosting-migration.md`.
- `docs/vagent-user-guide.md`.
- `~/.agents/skills/vagent-expert/SKILL.md` — distilled VAgent expert knowledge.
- Code: `apps/common/xanadu/vagent/` (`checker.cpp/.hpp`, `compiler.cpp`, `parser.cpp/.hpp`,
  `ast.hpp`, `r1_ast.cpp/.hpp`, `meta.cpp/.hpp`, `executor.cpp`, `staged_driver.cpp/.hpp`,
  `materialize.cpp`, `decls.cpp/.hpp`, `marshal.hpp`, `prelude/meta.vagent`), `stdlib/*.vagent`, and
  the ZigZag substrate `apps/common/xanadu/zigzag/` (`arena_manifold`, `manifold`, `cell_views`,
  `dimension_registry`) plus `apps/common/xanadu/vortex/` (`vortex_vm`, `vortex_stdlib`,
  `mesh_actor`).

## The eight critics

| Role               | Lane                                                                                       |
| ------------------ | ------------------------------------------------------------------------------------------ |
| `vagent-codebase`  | `checker.cpp`/`compiler.cpp`/`parser.cpp`/`decls.cpp`/`materialize.cpp` ground truth; cost |
|                    | and risk of each Phase-1 fix; hunt for carve-outs §2.4 missed                              |
| `vortex-codebase`  | VM/arena substrate: what the cell graph can express, turn-boundary/choicepoint/arena       |
|                    | invariants the type model must respect                                                     |
| `vagent-expert`    | documented design intent, SARL harmony, phantom-surface discipline, self-hosting needs     |
| `technical-writer` | clarity, structure, citation accuracy (`file:line`), cross-reference correctness           |
| `julia-expert`     | `Union`/`Any`/parametrics — the closest living relative; expected-type propagation         |
| `haskell-expert`   | ADTs done right; bottoms, options, opaque references; `cast_cell<T>`                       |
| `rust-expert`      | enums-as-only-heterogeneity, no-implicit-conversion discipline, `Result`/`Option`          |
| `sarl-expert`      | agent-language harmonization; nominal `Object`/`Cell` analogy, actor isolation             |

## Severity definitions

- **`BLOCKING`**: The document cannot be implemented as specified, asserts something false about the
  code, violates a hard invariant (goal-directed truth semantics, 2-degree ZigZag rank, arena/turn
  boundaries, Spool-Mesh isolation), or the adopted direction contradicts the carve-out evidence it
  catalogs.
- **`MAJOR`**: An implementer would build the wrong thing, hit an unspecified failure/edge case, or
  be blocked; a Phase-1 "fix" would itself introduce incoherence; an open question in §7.4 is
  resolved wrongly for the domain; a carve-out is misclassified as bug-vs-deliberate.
- **`MINOR`**: Wording polish, table/formatting issues, minor redundancy, non-blocking
  clarifications.

## Output format — `r<N>-<role>.md`

```markdown
# Round <N> critique: <Role Name> (<doc-filename>)

Paths below are relative to the repo root.
Tally: <B> BLOCKING, <M> MAJOR, <m> MINOR.

## Status of previous BLOCKING/MAJOR findings (Rounds 2+ only)

- R<prev>.<k> (<short title>): RESOLVED | PARTLY | OPEN — <one-line reason>

## BLOCKING

### 1. (§X.Y, line L) <Short title under 80 chars>

Full title: <Full descriptive title if shortened above>

**Problem:** <Precise statement of the defect or contradiction.>

**Evidence:** <Exact quotes from the doc + `file:line` citations from the repository.>

**Fix:** <Concrete replacement wording, design change, or ruling.>

## MAJOR
...

## MINOR
...

VERDICT: CONVERGED | NOT CONVERGED
```

## Standing rules

- **Argued, not asserted:** every finding cites `file:line` evidence; every proposed fix states what
  it costs and what alternative it refuses.
- **Invariants that may not be traded away** (doc §7.3): no implicit coercion into `Cell`; goal-
  directed `#Fail`/`ContractViolation` unwrap semantics; metamodel decls never become types;
  signature invariance + value covariance as-is; every type-surface addition mirrorable in-language
  (G21 drift bound); phantom/deferred marking discipline; Spool-Mesh isolation.
- **Round 2+ focus:** verify the §7 dispositions actually landed in the document text; rule on the
  six open questions in §7.4 from your domain's perspective (one paragraph each, under
  `## Open-question rulings`); report only `BLOCKING`/`MAJOR` plus at most 5 `MINOR` bullets.
- **Convergence gate:** `VERDICT: CONVERGED` requires 0 `BLOCKING` and 0 `MAJOR`. Do not upgrade
  minor polish to keep the review alive; do not re-litigate a `Refused` disposition in
  `r1-disposition.md` without new evidence.
