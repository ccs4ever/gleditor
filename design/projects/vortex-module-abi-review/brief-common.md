# Common brief: Vortex module ABI design critique

Target document: `design/vortex-module-abi.md` Repository root:
`/data/git/gleditor-restore/.worktrees/vql-completion` Review directory:
`design/projects/vortex-module-abi-review/` Current round: **7**, a focused follow-up round. The
document is now revision 7. Read your own `r6-<role>.md` and `r6-disposition.md`, plus the earlier
dispositions for any refusals that still stand. Open your critique with the "Status of previous
BLOCKING/MAJOR findings" section and mark each round-6 finding RESOLVED, PARTLY or OPEN. Write
`r7-<role>.md` and use `Round 7` in its heading. Revision 7 makes these changes: write confinement
is enforced dynamically through the trail, shadow scan and PR-22; images are built by `importCells`
straight from the base or the arena over `S_img`; VAgent agent-directory registration has changed;
the cell tables are now 18, listed in an X-macro; PR-21 is required; and Vicon exports all use
`VICON_HALT`. FOCUSED RULES: report only BLOCKING and MAJOR findings, plus at most five MINOR
bullets at the end. Do not upgrade polish to BLOCKING or MAJOR. Do not re-raise a refused finding or
refused sub-ask without new evidence. Emit `VERDICT: CONVERGED` when no BLOCKING or MAJOR finding
remains in your lane.

Read `.claude/skills/vortex-design-critique/SKILL.md` and follow the house style, your role's
checklist, severity definitions, and required critique format. The target document was committed as
`18b601d9` immediately before this review. The branch has since merged `origin/main`; verify claims
against the **current tree**, not against the earlier audit reports alone.

## Common rules

- Critics are read-only with respect to the repository. Write only your assigned `r1-<role>.md` file
  in the review directory. Do not edit the design document, source, tests, fixtures, or another
  critic's file. Do not commit, merge, push, create worktrees, or run builds.
- Verify claims against exact `file:line` evidence. Do not invent methods, fields, behavior, or
  invariants. If a claim cannot be verified, say so and classify it according to its impact.
- Every `BLOCKING` and `MAJOR` finding needs a concrete fix, replacement wording, topology, or
  proposal-register entry. A finding must identify a real defect, not merely a preference.
- Apply the house rules: argued and priced decisions, cells/dimensions over side tables,
  `std::optional`/`std::expected` rather than sentinel APIs, no arbitrary ceilings, Vortex over C++
  unless justified, and a Proposal Register for every change to existing engine/core/stdlib/runtime
  code.
- Account for the owner's pre-production correctness ruling: no compatibility shims for incorrect
  forms; make descriptor, emitter, and execution agree.
- Check that the proposal serves all current frontends without freezing their language policy into
  the VM, and that its wildcard extension points do not become unjustified speculative machinery.

## Required output

Write `r1-<role>.md` in the review directory with:

```markdown
# Round 1 critique: <Role Name> (vortex-module-abi.md)

Paths below are relative to the repo root.
Tally: <B> BLOCKING, <M> MAJOR, <m> MINOR.

## BLOCKING

### 1. (§X.Y, line L) <Short title under 80 chars>

**Problem:** ...
**Evidence:** ...
**Fix:** ...

## MAJOR
...

## MINOR
...

VERDICT: CONVERGED | NOT CONVERGED
```

Use `VERDICT: CONVERGED` only when your tally has zero BLOCKING and zero MAJOR findings. Return a
concise summary with your tally, the finding titles, and the path to your critique.
