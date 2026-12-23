# Card BASEFIX: the 24 failures on the vagent branch

Status: open, queued after the L3 settings card. Written 2026-12-23 from test logs only. Nobody has
read the code behind these failures yet, so every cause below is a lead to check, not a finding.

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

| test                                                                     | needed | limit  |
| ------------------------------------------------------------------------ | ------ | ------ |
| `Translate.NumericAndBooleanLookingTextAgreesOnBothRoads`                | 39,818 | 39,808 |
| `Translate.PopulatedStateSurvivesResumeAndUpgrade`                       | 41,112 | 39,808 |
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

| test                                                       | message                              |
| ---------------------------------------------------------- | ------------------------------------ |
| `ClosureSelfLifecycleTest.NoOpcodeWasAddedForSelf`         | expects 113 opcodes, finds 134       |
| `LimitsRegistryTest.TheRegistryHoldsExactlyTheMigratedRows` | expects 34 rows, finds 35            |
| `SystemDocsTest.VagentSettingsSeedWithDesignDefaults`      | a seeded default is 0, expected 64   |
| `VagentSettingsTest.DefaultFallbacksFromEmptyManifold`     | fallback settings differ from default |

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
