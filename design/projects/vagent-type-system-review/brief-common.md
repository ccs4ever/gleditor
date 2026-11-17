# Shared brief — VAgent type-system rationalization review (round 1)

You are reviewing a draft design document:

**`design/vagent-type-system-rationalization.md`** (in worktree
`/data/git/gleditor-restore/.worktrees/metacircular-compiler`)

Supporting material:

- `design/projects/vagent-type-system-review/findings.md` — the verified investigation this draft is
  built on (type inventory, carve-outs, checker/compiler citations).
- `~/.agents/skills/vagent-expert/SKILL.md` — distilled VAgent expert knowledge (docs + verified
  code facts).
- Canonical docs: `docs/vagent-user-guide.md`, `design/vagent-agent-language.md` (§8.7 Types, §8.9
  Grammar, §1 status table), `design/vagent-metaprogramming.md`.
- Code: `apps/common/xanadu/vagent/` (`checker`, `compiler`, `parser`, `ast`,
  `r1_ast`, `meta`, `executor`, `staged_driver`, `marshal` `.cpp`/`.hpp`),
  `stdlib/*.vagent`, `prelude/meta.vagent`.

## The question

VAgent's type system has accreted special cases: `Option` alias that fails at lowering, `Result`
return-only, `CellValue`/`ZigzagError` opaque types, internal `<any>`/`<bottom>`/`<none>`/`<range>`
sentinels with an `any`/`<any>` spelling duality, a checked-set ⊋ lowerable-set gap,
`run`/`reify`/`static` special forms, first-element literal inference anchoring, signature
invariance vs value covariance, `promote` checker/compiler signature mismatch, `for` vs
`deliveryTarget` `Opt`-peeling disagreement, `m[k]` read/write asymmetry, comparisons yielding the
right operand's type, and a structural-only self-hosted checker.

The draft proposes five rationalization directions (D1 status quo, D2 minimal coherence, D3
Cell-formalized, D4 real sum types, D5 full ADT) and asks whether the system should change and how.

## Your task

1. Read the draft and enough supporting material to judge it from YOUR expertise lens (specified in
   your task prompt).
1. Write your review to `design/projects/vagent-type-system-review/r1-<yourname>.md` in the
   worktree, using this structure:
   - **Verdict**: which direction(s) you endorse and why, in 3-6 sentences.
   - **Carve-out adjudication**: for the catalog items relevant to your lens, bug vs deliberate —
     with reasoning.
   - **Proposal**: your concrete recommended end-state (or amendments to the draft's directions),
     specific enough to implement.
   - **Invariants**: what must not change.
   - **Objections**: where you disagree with the draft or other likely positions.
1. Return a ≤15-line summary of your verdict + the file path.

Rules: cite file:line for code claims; distinguish doc-spec vs implementation vs your own inference;
be willing to say the draft is wrong. This is a design review, not an implementation task — do not
modify any file other than your review file.
