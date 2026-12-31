# Round-3 focused critique — vagent-harmonization plan

Round 3 is a **convergence check**. Round 2 produced 0 BLOCKING / 12 MAJOR; all
were dispositioned in `r2-disposition.md` and the verified code fixes have since
landed. Your job: verify the fixes are real and accurate in the live tree, then
report only **remaining or newly discovered BLOCKING and MAJOR** findings.

## What changed since round 2 (verify these specifically)

1. **`isCapacityCall` narrowed** (`apps/common/xanadu/vagent/decls.cpp`):
   `isCapacityCall`/`hostVerbOf`/`bodyHasHostVerb` are now `Lowerer` members;
   `isCapacityCall` requires the receiver ∈ `capacityNames_` (ctor-populated
   from `DeclKind::Capacity` names + `extends` bases + `Skill` `implements` +
   `Uses` imports) and rejects `:`-qualified bases. Regression test:
   `VagentExecutorTest.MapMethodCallInSpineBodyIsNotACapabilityCall`.
   Check: does the capacity-name set actually cover every receiver a
   `+d.capacity` rank can hold? Any capacity-call form now misrouted to the
   scalar path (e.g. capacity reached via a non-`Ident.name` shape)?

2. **`#MAP_SET` marks precision** (`apps/common/xanadu/vagent/compiler.cpp`):
   new `payloadMayBeCellRef` computes the marks bitmask per payload kind at all
   three `#MAP_SET` sites. `Cell`/`CellList`/`Map`/`Tuple`/`List`/`Any` always
   mark; `Opt<V>` marks iff `V` can carry a cell index (via `resultTypes_`,
   defaulting to mark when unknown); definite scalars stay unmarked.
   Test: `VAgentCompilerTest.MapSetMarksReflectPayloadCellChannels`.
   Check: is the `resultTypes_` lookup reliable at emit time for every Opt
   reaching a map store (misses default to mark — is that the safe direction
   for `Opt<Int>` whose `none` arm is the ephemeral `noneCell`)? Any Scalar
   kind misclassified (e.g. `Unit`, `Record`-typed exprs, `MicroVersion`)?

3. **Plan corrections** (`design/vagent-harmonization-and-missing-features-
   implementation-plan.md`): Track 1C AVL → LANDED; Track 1D hypertime
   residual rewritten (hyperLca/hyperDepth/hyperJumpAncestor/hyperChildren
   already store-validated); Track 4C item 6 rewritten (guard site is
   `isCapacityCall`, now landed); Track 4C item 2 indexing text corrected to
   1-based identity; §6.5 ledger gained entries for marks-audit residual,
   Phase-5.1 prerequisites, `@`-literal/`HEAD` semantics, prefix-`!` owner,
   spec/guide doc-sync, stdlib-image regen path.

## Rules

- Verify every r1/r2 BLOCKING/MAJOR you rely on against the **live tree** —
  line numbers move; cite current `file:line`.
- §6.5 ledger entries are **accepted deferrals**, not open findings — do not
  re-report them unless the ledger text itself is now inaccurate.
- Report format: `VERDICT: CONVERGED` or `VERDICT: NOT CONVERGED`, then
  findings as `BLOCKING-n`/`MAJOR-n`/`MINOR-n` with file:line evidence.
  MINOR findings are welcome but capped at 5.
- Read-only: do not edit files.

## Focus areas by role

- **writer**: plan internal consistency post-fixes; stale claims the r2
  edits may have introduced; §6.5 ledger accuracy.
- **vortex**: opcode/trail/actor semantics of the two code fixes; whether
  `capacityNames_` closure matches `+d.capacity` population exactly;
  marks-bitmask edge cases (`Any`, `Opt` miss-default, `Unit`).
- **codebase**: file:line ground truth for every claim in the changed plan
  sections; whether the two fixes match their descriptions.
- **architect**: layering — did the fixes respect C++-vs-Vortex boundaries;
  any new architectural debt; Proposal Register file lists still stale?
- **ergo**: language coherence — `!`/`not`/`bool_not`/`and`/`or` story;
  whether spec/guide drift noted in r2 is fully captured.
- **zigzag**: 2-degree invariant, serialization/promote() staleness —
  does the marks fix actually close the stale-ref channel for the covered
  kinds; canonical-sentinel (`noneCell`/`emptyListCell`) interaction.
