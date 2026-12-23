# Card BASEFIX: the 24 failures on the vagent branch

Status: done on branch `basefix` (2026-12-23); see "Outcome" at the end. Written from test logs
only; the causes below were leads, and the outcome records what they turned out to be.

## What was measured

The untouched tip of `vagent/goal-directed-truth-selfhost` at `1df35cfc`, with none of the
limits-as-settings work. Build, lint, format, `gleditor_test` (842) and `zigzag_test` (271) pass. In
`xuzz_test`, 24 tests fail in the full run or its follow-up shards and again when run alone.

Not measured: the network suites, `VAgentInlangFrontendTest.StagedDriver*` (one test took 21
minutes, another was stopped after about 40) and
`VAgentMetacircularQuineTest.FullModuleSelfHostingQuineViaProgramCells` (no result in 15 minutes).

## Group 1: schema upgrade refused (15 tests, do this first)

An agent whose schema is upgraded cannot carry its epistemic state across. Every message names the
`UpgradeSchema` route or fails in the test's `upgradeA()` helper. Three print the reason:

| test                                                                          | needed | limit  |
| ----------------------------------------------------------------------------- | ------ | ------ |
| `Translate.NumericAndBooleanLookingTextAgreesOnBothRoads`                     | 39,818 | 39,808 |
| `Translate.PopulatedStateSurvivesResumeAndUpgrade`                            | 41,112 | 39,808 |
| `VagentEpistemicLedger.ResumeUpgradeBitEqualParityAndFull256LedgerCheckpoint` | 50,330 | 39,808 |

The refusal is `PeakCopyBudget`, subject "scratch bytes". Lead: one cause for the group, where the
state or its encoding grew in the merge and the scratch budget did not.

The others are `VagentEpistemicGroups.ResumeAndUpgradeParityWithin32KiBScratchCap`,
`VagentEpistemicHealthActions.ACommittedSchemaUpgradeClearsTheCacheAndTheArenaRelearnsIt` (both
report `Runtime(route=UpgradeSchema)`, which may be a different cause), and these `Translate` tests:
`AFailingTranslatorRollsBack`, `ALatchAndReasonsSurviveBothRoads`,
`ANumericLookingClockInstanceDigestsAlikeOnBothRoads`,
`AnUpgradeWithinTheScratchBudgetCarriesAndIsMeasured`,
`BindingsSurviveAnUnchangedPolicyAndAChangedOneIsRefused`, `DoublesCrossByBitPattern`,
`FreezeFieldsAreCarriedByBothDispositions`, `LivenessFieldsAreCarriedByBothDispositions`,
`ReportFieldsAreCarriedByBothDispositions` and `ResumeAndUpgradeAgreeOverRandomIngestion`.

Do not simply raise the number. First find what grew and whether it should have. If the budget is a
tunable, it becomes a row in the limits registry; if it is derived from a protocol size, correct the
derivation.

## Group 2: expectations a merge probably left behind (4 tests)

| test                                                        | message                               |
| ----------------------------------------------------------- | ------------------------------------- |
| `ClosureSelfLifecycleTest.NoOpcodeWasAddedForSelf`          | expects 113 opcodes, finds 134        |
| `LimitsRegistryTest.TheRegistryHoldsExactlyTheMigratedRows` | expects 34 rows, finds 35             |
| `SystemDocsTest.VagentSettingsSeedWithDesignDefaults`       | a seeded default is 0, expected 64    |
| `VagentSettingsTest.DefaultFallbacksFromEmptyManifold`      | fallback settings differ from default |

The registry test is already fixed by card L5 on `limits-int`. Card L3 is expected to fix the two
settings tests; the 0 against 64 may be a real missing default, not a stale test. For the opcode
test, pin what it means to protect (that `$self` added no opcode), not a total that every new opcode
breaks.

## Group 3: separate problems (5 tests)

- `VagentGenesisTest.PatchReferencingKindRegisteredHeadSucceeds` throws `map::at`.
- `VortexStdLibEpistemicScoreTest.I4D1CommittedTsvVectors` gets no result where it expects one.
- `ScopedStructureTest.MinMaxClampPropagateNaNAndAbortScopedEvaluate`: NaN is not propagated.
- `EpistemicShapeTest.TheSavedHeaderIsComparedAndNotCopied`: a rank does not start at the program's
  own header, so the saved one may have been copied.
- `AgentTuiTest.QuotedCommandFieldValuesStayText`: an empty field is not the unit value.

## Also worth settling

`VAgentInlangFrontendTest.StagedDriver*` and the full quine test are too slow for any normal gate.
Find out whether they regressed or were always this slow, and either speed them up or move them to
their own target.

## Acceptance

- Each of the 24 is fixed in the code, or its expectation is corrected with the reason in the commit
  message. No test is skipped, disabled or loosened to pass.
- No new failure against the baseline, and the network suites pass.
- Any VM core, stdlib, ABI or on-disk change goes to the owner first.
- Fixes that do not depend on the limits work are separate commits, so the vagent branch can take
  them alone.

## Outcome

Branch `basefix` is `limits-int` (750eec0e) merged with upstream `97d4e4ac`. After the merge all 24
tests pass, and the gates pass with zero failures (`gleditor_test` 842, `zigzag_test` 271,
`xuzz_test` 8,413 without the network, swarm, mutable-name, staged-driver and quine suites).

**Fixed upstream, by `f67432c8` ("Make the merged branches' tests agree on Ubuntu 26.04").** The
merge diff shows the commit editing exactly these areas:

- Group 1 (schema upgrade refused, 15 tests): the VM now keeps one scratch copy of each opcode label
  (`VortexVM::opcodeLabels_`), where a compiled agent used to copy a label per op and fill the
  upgrade's scratch cap.
- `ScopedStructureTest.MinMaxClampPropagateNaNAndAbortScopedEvaluate`: Min, Max and Clamp return NaN
  for a NaN operand.
- `ClosureSelfLifecycleTest.NoOpcodeWasAddedForSelf`, `VagentGenesisTest.PatchReferencing...`,
  `VortexStdLibEpistemicScoreTest.I4D1CommittedTsvVectors`,
  `EpistemicShapeTest.TheSavedHeaderIsComparedAndNotCopied` and `AgentTuiTest.QuotedCommand...`:
  expectations and the TUI field reader.

**Fixed by the L-cards:** `LimitsRegistryTest.TheRegistryHoldsExactlyTheMigratedRows` (L5) and the
settings registry rows (L3).

**Fixed by BASEFIX:**

- The one textual conflict, in `SystemDocsTest.VagentSettingsSeedWithDesignDefaults`.
- `vagent.executor.compact_every` is 0 (off) in the registry, the registry test, the settings tests,
  the user guide and `design/vagent-agent-language.md`. It was 64 under L3, which changed the
  original executor's effective behaviour: it read the key with a fallback of 0 and so never
  compacted. The row's minimum is 0 and its notes say 0 means off.
  `VagentSettingsTest.DefaultFallbacksFromInitializedStore` and `...FromManifold` now expect 0 from
  a seeded store.

**Compaction, both executors.** Original executor (`executor.cpp`): reads the registry row, 0, so it
does not compact, as before. Runtime executor (`agent_executor.cpp`): `AgentSettings::compactEvery`
keeps its in-code default of 64, used only when a store has no `compact_every` key
(`DefaultFallbacksFromEmptyStore`); a seeded store or manifold gives 0 through the row. That in-code
64 is a second default for one setting and is left for the owner to decide.

**VM label sharing, reviewed.** Safe. A cached span is used only when `scratchTextOf` returns text
equal to the label (the lookup clamps to the scratch size), so a rollback, compaction or reuse that
puts other text there makes it intern afresh. It consumes the same fuel as an intern. Digests read
cell text, not span offsets. It lowers measured scratch bytes, which is the intent. The cache is
never pruned; it grows with the number of distinct labels, which the compiler fixes.

**Left:** the staged-driver and quine tests stay out of the normal gate; their times after label
sharing are recorded in the hand-off report, not optimised here.
