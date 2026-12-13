# Review record: Vortex module ABI

Target: [`design/vortex-module-abi.md`](../../vortex-module-abi.md), now at revision 8. The
conditional VQL scalar extraction moved to
[`design/vortex-vql-scalar-extraction.md`](../../vortex-vql-scalar-extraction.md) (revision 1) in
round 7.

The review followed `.claude/skills/vortex-design-critique/SKILL.md`. Six read-only critics took
part: writer, vortex, codebase, architect, ergo, and zigzag. All of them ran on `claude-sonnet-5.5`.
After each round a lead editor checked every BLOCKING and MAJOR finding against the tree, wrote a
disposition, and revised the document. Rounds 1 to 3 were full rounds. Rounds 4 to 7 were focused
rounds: they reported only BLOCKING and MAJOR findings, plus at most five MINOR bullets.

## Outcome

The owner stopped the review after round 7. **It did not converge.** All six critics returned
`NOT CONVERGED` on revision 7. Revision 8 accepts every round-7 finding (see
[`r7-disposition.md`](r7-disposition.md)), but no critic has reviewed revision 8. Its round-7 fixes
have not been checked by a critic.

No BLOCKING finding has been raised since round 2. MAJOR findings fell from 64 to 13, but did not
fall steadily, because each structural fix exposed new detail. The round-7 MAJOR findings dealt with
these mechanisms:

- the keyspace and lifetime of the write-scan ranges, and when the scan runs
- the dimension source for `importCells`, and its import without a scratch store
- the hand-off of the VAgent image to actor contexts
- the coverage of the VM cell-table X-macro

## Round summary

| Round | Mode    | Doc revision reviewed | BLOCKING | MAJOR | MINOR | Converged critics | Disposition                              |
| ----- | ------- | --------------------- | -------: | ----: | ----: | ----------------: | ---------------------------------------- |
| 1     | Full    | 1                     |        5 |    64 |    35 |               0/6 | [`r1-disposition.md`](r1-disposition.md) |
| 2     | Full    | 2                     |        2 |    38 |    33 |               0/6 | [`r2-disposition.md`](r2-disposition.md) |
| 3     | Full    | 3                     |        0 |    26 |    29 |               0/6 | [`r3-disposition.md`](r3-disposition.md) |
| 4     | Focused | 4                     |        0 |    16 |    29 |               0/6 | [`r4-disposition.md`](r4-disposition.md) |
| 5     | Focused | 5                     |        0 |    13 |    29 |               0/6 | [`r5-disposition.md`](r5-disposition.md) |
| 6     | Focused | 6                     |        0 |    18 |    27 |               0/6 | [`r6-disposition.md`](r6-disposition.md) |
| 7     | Focused | 7                     |        0 |    13 |    29 |               0/6 | [`r7-disposition.md`](r7-disposition.md) |

Counts are the critics' own tallies before merging. Each critic's file is `r<N>-<role>.md` in this
directory.

## Main design changes made under review

- The Proposal Register (`PR-1`..`PR-22`) gives every change to existing engine, VM, arena, store,
  or mesh code its files, price, and fallback.
- The module topology has no fan-in. Cells are authoritative. Enumerations are per-record ordinal
  scalars. A generation is published with one `SetLink`, and retirement is an unlink.
- The ABI is split into a required core tier and an unfunded extension tier. The wildcard scenarios
  became conformance constraints, not funded machinery.
- Existing mechanisms are reused: `ActorGrant`, arena fuel, VM cycles, `FaultKind`, `CellValue`, and
  the `scalar.hpp` limits. Every limit has a unit, a default, and a `system://settings` key.
- Retention is one subsystem, in §7.14: a stack of durable regions, a cursor pool in the base
  region, a shared capture/reassemble of held closures, and a rekey through `Reclaimed::moved`.
- Shared code and image code are separated. Image code runs in private per-instance images built by
  `importCells`. Published code is never written. A dynamic trail and shadow scan enforces this, and
  a static check gives an early diagnostic.
- `VqlAdd` and `VqlCompare`: the honest template price fails the recommended gate. Under the U-Q1
  default, opcodes 58 and 65 stay VQL-owned, and the extraction is a conditional card in the
  separate document.

## Owner decisions outstanding

- **Proposal Register approval:** `PR-1`..`PR-22` are core changes and each needs owner approval.
  `PR-21` (reclaim `olderLinksOwned`) and `PR-22` (`trailSince`) are now required, not optional.
- **Open questions:** `U-Q1`..`U-Q19` in §19 of the target document. `U-Q17` is closed. Each open
  question records a default.
- **Further review:** before implementation, decide whether to run one more focused round on
  revision 8.
