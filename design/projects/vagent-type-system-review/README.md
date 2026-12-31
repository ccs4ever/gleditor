# VAgent type-system rationalization — review archive

Multi-round expert critique of `design/vagent-type-system-rationalization.md`, run under the
`vortex-design-critique` protocol (`brief-common.md`): severity-tagged findings
(BLOCKING/MAJOR/MINOR), a disposition after every round, doc revisions between rounds, and a
convergence gate of zero BLOCKING + zero MAJOR from every critic.

## Panel

| critic             | lens                                                            |
| ------------------ | --------------------------------------------------------------- |
| `vagent-codebase`  | `checker.cpp`/`compiler.cpp`/`parser.cpp`/`decls`/`materialize` |
| `vortex-codebase`  | VM, arena, turn-boundary, choicepoint, cell substrate           |
| `vagent-expert`    | documented VAgent intent, SARL harmony, phantom surfaces        |
| `technical-writer` | citations, structure, clarity, format gates                     |
| `julia-expert`     | `Union`/`Any`/parametrics, expected-type propagation            |
| `haskell-expert`   | ADTs, `Dynamic`, checked narrowing, bottoms, opaque refs        |
| `rust-expert`      | enums/`Option`/`Result`, no-implicit-conversion discipline      |
| `sarl-expert`      | agent-language harmonization, nominal `Object`/`Cell`           |

## Rounds

| round | scope                          | reports                                      | verdict                                                     |
| ----- | ------------------------------ | -------------------------------------------- | ----------------------------------------------------------- |
| R1    | free-form expert reviews       | `findings.md`, `r1-*.md` (8)                 | direction: D2→D3→D4-lite; D5 rejected (`r1-disposition.md`) |
| R2    | all 8, severity format + Q1–Q8 | `r2-*.md` (8), `r2-disposition.md`           | 1B/8M/37m — all folded                                      |
| R3    | all 8, verify R2 folds         | `r3-*.md` (8), `r3-disposition.md`           | 5 converged; 3 not — all MAJORs folded                      |
| R4    | 3 non-converged                | `r4-*.md` (3), `r4-disposition.md`           | 2 converged; hypertime five-way + none-yield folded         |
| R5    | 1 non-converged                | `r5-vagent-codebase.md`, `r5-disposition.md` | **CONVERGED — gate met**                                    |

Final state: every critic's last verdict is `VERDICT: CONVERGED` with 0 BLOCKING + 0 MAJOR. MINOR
findings were folded each round; none remained unresolved at convergence.

## Outcome

The review ratified **D2 minimal coherence now → D3 Cell-formalized end-state → D4-lite only if
earned**, rejected D5 (full ADT/parametric sums), and produced a 16-item Phase-1 bug list, a 5-item
Phase-2 plan, and gated Phase-3 options — all in the target doc's §7. The process surfaced four
findings no single reviewer caught alone: the false scalar-comparison premise (R2), the
`emitPatternTest` MicroVersion pattern bug (R3), the `Result` spellability self-contradiction (R3),
and the `std:hypertime` five-site/spec divergence with its none-yield class (R4).
