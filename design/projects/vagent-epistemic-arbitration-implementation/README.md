# P19 iterative implementation

Authority: approved [P19 v1.5](../../vagent-dynamic-source-weighting-and-epistemic-arbitration.md),
reviewed in [Rounds 8–9](../vagent-epistemic-arbitration-review/r9-disposition.md). Starting code
baseline: `80ebaef1` on `design/vagent-epistemic-arbitration`. The owner authorized implementation
in iterations and requires full ML expert review for everything related to machine learning.
Existing approval is preserved; completion requires running code and acceptance evidence, not the
prior design verdicts.

## Review gate

The ML expert independently reviews the relevant design before its implementation, then the full
source changes, tests, mathematical assumptions and lifecycle behavior before acceptance. This gate
covers Beta calibration, priors/decay, pooling/ranking, physical gates/fusion, feature schemas,
observation/label epoch migration, learning/correction replay and native model completions, as well
as online SGD. No ML-related iteration is accepted or enabled while a BLOCKING or MAJOR finding is
open. A failed gate is fixed and reviewed again; passing tests alone does not close it. Review
records identify the exact iteration input and evidence. The expert does not implement what they
review. Reviews run per milestone, not per slice, under [decisions.md section 0.1](decisions.md).
Reports stay in this project or the existing review record.

## Iterations and evidence

| Iteration | Scope                                                                                                               | State                 | Evidence                                                                                                                                     |
| --------- | ------------------------------------------------------------------------------------------------------------------- | --------------------- | -------------------------------------------------------------------------------------------------------------------------------------------- |
| I1        | Generic Exp/Ln/Sqrt VM contract; trust/epistemic ABI dimensions and setting defaults                                | Accepted              | [I1 validation](i1-validation.md), [ML gate](ml-gate-i1.md)                                                                                  |
| I2        | Typed scoped graph ABI, choice isolation, result transfer/refusal; full upgrade prerequisite and shared translation | I2A, I2U accepted     | Nested scope exits, graph validation, rollback, upgrade/resume tests                                                                         |
| I3        | Checked ingress, per-source observation history, health/clock lifecycle and application verification journals       | I3-1, M1, M2 accepted | [I3 validation](i3-validation.md), [T1 validation](t1-validation.md), [I3-3 validation](i3-3-validation.md), [traceability](traceability.md) |
| I4        | Actor AST/checker/lowering plus analytic scoring, ranked queries, clustering and scalar fusion as Vortex graphs     | I4-D1, I4-D2 accepted | [I4-D1](i4-d1-design.md), [I4-D2](i4-d2-design.md), [S0 spike](i4-d2-evidence/s0-spike.log); M3/M4 implementation pending                    |
| I5        | Online SGD, active labels/corrections, deterministic replay and drift policy as Vortex graphs                       | Accepted (M7)         | [I5-D design](i5-design.md) (Rev 3 accepted, ML Gate PASS & ARCH/VM+NUM PASS)                                                                |
| I6        | Opt-in async native model binding and keyed feature completion                                                      | Accepted (M8)         | [I6-D design](i6-design.md) (Rev 3 accepted, ML Gate PASS & DIST/SEC PASS)                                                                   |
| Final     | Whole-system acceptance and documented user journeys                                                                | Pending               | Appropriate full headless suites, source/format checks, all ML gates closed                                                                  |

The source frontend under `vagent/` remains separate from the actor frontend under
`vagent/runtime/`; P19 targets the latter. P17's generic host upgrade callback is not a complete
vagent migration implementation. State remains inspectable owned graph structure in the actor's
private overlay. Numeric/learning algorithms remain Vortex graphs; C++ owns only justified VM,
clock, transport, authorization and native-effect boundaries. No on-disk layout change is planned.

Tests run headless with isolated XDG state. The lead centralizes builds using `make -j$(nproc)`;
independent agents own disjoint source files. Existing unrelated untracked review artifacts are
preserved. Only accepted iteration files are staged/committed, with material limitations recorded.

## Active I2 slices

- I2A is the generic scalar/control scope foundation: explicit host admission, typed graph
  descriptor, same-cursor continuation, owned value transfer and resource/refusal semantics. It is
  accepted ([validation](i2a-validation.md)) as that foundation only; it does not complete P19.8 or
  enable epistemic queries.
- I2B lands in slices ([validation](i2b-validation.md)). I2B-1 derives each turn's scope grant from
  the actor grant and settings, closing M4. I2B-2 adds typed structural reads and pinned selection
  export; four sonnet persona reviewers pass it and the owner approved the scope-only opcode
  meanings. Composite export, compiler emission and query lowering arrive with I4.
- I2U, supported-agent live upgrade, is accepted ([validation](i2u-validation.md)). Running the
  draft found and fixed two engine defects (dimension identity in the owned-graph copier, member
  plans missing from the upgrade schema) and a `dropped_field` compiler defect. It refuses populated
  P19 roots until the typed epistemic translator exists.
- I3-1, checked ingress and per-source observation history, has an accepted [design](i3-design.md)
  after five review rounds by four sonnet personas ([reports](i3-review/)). It lands as slices 1a
  (policy syntax and checker), 1b with 1c (ingestion and incarnations) and 1d (checkpoint and
  resume), all accepted (see [validation](i3-validation.md)) after three implementation review
  rounds; the open questions for I3-2 and I4 are in [i3-open-questions.md](i3-open-questions.md).
- Milestone M1 (I3-2c1..c3 health actions/grants and T1a..c epistemic state translation) is accepted
  on 2026-11-06 ([I3 validation](i3-validation.md), [T1 validation](t1-validation.md),
  [traceability](traceability.md)).
- Milestone M2 (I3-3a1..d signed ingress adapter, clock pairing/lineage, liveness/freeze/pruning,
  sensor health reports, Q10 `CLOCK_BOOTTIME` and live-adapter fuzzer; review fixes `d47485c8`) is
  accepted on 2026-12-14 after SENS PASS, SEC PASS and ML Gate PASS (`ML-4` accepted MINOR deferred
  to W1 user guide; see [I3-3 validation](i3-3-validation.md) and [traceability](traceability.md)).
- Milestone M3 (`I4-1a` `1f9b7ad0`, `I4-1b` `f57596c2`, `I4-2` `e2f946ac`, `I5-1a` `9817ee80`,
  `I4-3` `114e937a`, `I4-4` `f3564427` epistemic groups, policies, partition admission, settlement,
  and translation; review fixes `4291e843`) is accepted on 2026-12-21 after ML Gate PASS, NUM PASS,
  and EPI PASS (see [I4 validation](i4-validation.md) and [traceability](traceability.md)).
- I4-D2 (the structural design for policy `vagent-policy-3`, calibration records, ledger caps and
  `O(1)` reset, `std:` module harness, `epistemic-scope-1` query ABI, commit-point tokens and cell
  census; anchored by the `S0` spike in [s0-spike.patch](i4-d2-evidence/s0-spike.patch) and
  [s0-spike.log](i4-d2-evidence/s0-spike.log)) is accepted on 2026-12-14 at revision 2 after ML Gate
  PASS and ARCH/VM PASS ([I4-D2 design](i4-d2-design.md)).
- V-D (verification loop design for Milestone M5, covering `I3-4a`..`I3-4c`, `I5-1b`, `W2`,
  specifying signed verification ingestion, `expires` ruling, retransmit schedule, verification
  tokens, ledger updates, and cell census) is accepted on 2026-12-20 at revision 2 after ML Gate
  PASS and DIST/SEC PASS ([V-D design](v-design.md)).
- I5-D (online SGD, defeaters, features, drift epochs for Milestone M7, covering `I5-2`..`I5-5`) is
  accepted on 2026-12-20 at revision 3 after ML Gate PASS and ARCH/VM+NUM PASS
  ([I5-D design](i5-design.md)).
- I6-D (opt-in async native model effects, epoch fencing, and `T2` typed migrations for Milestone
  M8, covering `I6-1`, `I6-2`, `T2`) is accepted on 2026-12-20 at revision 3 after ML Gate PASS and
  DIST/SEC PASS ([I6-D design](i6-design.md)).
- The existing actor compiler has declarations for goal/plan lowering but does not implement the
  complete source-to-intention pipeline. Active-intention upgrade must explicitly refuse where
  compatibility/remapping cannot be proved. This prerequisite remains open; no full P17/P19
  completion is claimed from the generic host callback or adapter-level intention fixtures.

The P19.8 implementation needs narrow read-only arena access to content namespace and remaining
execution budgets. Existing public APIs do not expose quote-space ownership for mixed/storeless
content or the active native-copy allowance. The added accessors expose existing state without new
side tables, layout changes or model evaluation; they let the scope preserve span identity and clamp
native carriers to actor grants. This is implementation support within the approved scoped
result/lifetime proposal, not a separate learned-state mechanism.
