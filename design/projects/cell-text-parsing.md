# Cell text parsing: the H cards

Source: the audit at `.logs/w1/audit-cell-text-parsing.md` (2026-12-10), applying the owner's
2026-12-10 ruling: meaning that a string carries inside a cell, result row, record, label or name
is to be modelled as cells and dimensions, not parsed. Parsing of source the user typed, REPL and
CLI lines, wire and disk boundaries, display text, and names compared for equality (a dimension's
name is its cell's text) stay as they are; the audit's "judged legitimate" list is the boundary.

Each H card is a section below, written by the card that implements it.

### H6: vagent patch records and qualified targets

Front end only (`apps/common/xanadu/vagent/`). No change to the VM, `ArenaManifold`, the store or
the ops format. Findings F14 and F15.

**What changed**

| was | now |
| --- | --- |
| `patchField` returned `ordinal`/`priority` as `std::to_string`, `genesis.cpp` re-parsed with `toInt64` | `patchInt` reads the scalar cell with `arena.asInt64`; `toInt64` is deleted |
| `verb` a text record on the patch descriptor, dispatched by `== "learn_plan"` and so on | the patch links along one of five dims (`d.learn-plan`, `d.learn-handler`, `d.learn-where`, `d.learn-body`, `d.learn-method`); `MetaRuntime::patchVerb` answers a `PatchVerb` enum from which dim is occupied |
| `parent` and `target` held `module:name` text, split on the first `:` | the module is a reference cell on `d.target-module` (patch to module cell); `parent` is the symbol name alone, `target` of a method is its dotted symbol name alone |
| `+d.refs` call records spelled `module:Owner.name` and were split in genesis (e) and `verifyClosed` | the record carries a `d.target-module` reference and its `+d.name` is the symbol name; a record with no module reference resolves through `codeNamed` as before |
| `symbolNamed(owner, name)`, `planNamed(q)`, `clauseHost(name)`, `agentOwner(owner)`, `graft_*`/`learn_*` took one qualified string and split it only "when the qualifier resolves as a module" | `SymbolTarget{optional<module>, name}`; the caller states which part is which; `symbolNamed(CellRef, name)` and `planNamed(label, optional<CellRef>)` take the module cell |
| `reservedName` (`patch:` prefix refusal) and the checker's module-path ban on `src`, `reify`, `patch` | removed; a minted label cell carries a `d.apparatus` link, and `planNamed` and the alias dedupe skip apparatus-labelled clauses, so a user label spelled `patch:3` neither collides nor is refused |

`MetaRuntime::patchLabel` (`patch:<n>`) and `reify:<src>:<serial>` stay as display text, written once
and never parsed.

**Why a dim per verb and not a verb cell.** A shared verb cell would need a reference cell per
patch and an anchor to live on. The patch cell already marks `d.patch-clause`, `d.patch-symbol` and
`d.patch-target` by the dim it leaves along; the verb follows the same arrangement, and the dim
names are the only place a verb is spelled.

**Records always carry a concrete module.** A bare name used to defer to the agent's own module at
replay time. The record now stores the resolved own module, so replay is the same lookup for every
record and cannot drift if the own-module binding differs.

**Old stores.** The tree has no lineage or image tag string to bump: the on-disk shape is the
cells themselves. A patch record in the old shape has no verb dim, and genesis refuses it by name
(`patch <label>: record carries no replayable verb`), drops it and tombstones it on
`d.patch-fault`, the existing dead-patch path. There are no binary vagent fixtures under
`tests/samples/vagent`, so none was regenerated.

**Language surface.** `std:meta`'s `graft_*`/`learn_*`/`plan_named`/`symbol_named` still declare
`Str` operands in `prelude/meta.vagent`, and nothing in the executor calls the C++ verbs yet. When
the executor wires them, the two-argument `SymbolTarget` is the shape to take; a single qualified
string must be split at that one call site by the caller who knows its module, never by the runtime.

**Tests.** `vagent_meta_test` (`ColonInANameIsNeverSplit`, `LabelLikeModulePathsAreOrdinary`),
`vagent_mutation_test` (`UserLabelSpelledLikeAMachineLabelDoesNotCollide`,
`LearnMethodKeepsAColonInTheName`, `LearnPlanInstallsClausePatchAndRegistrations` for the verb,
module and scalar ordinal), `vagent_genesis_test` (`PatchRecordStructureReplaysAcrossGenesis`,
`PatchWithoutVerbOrModuleDropsByName`, and the durable fixture now authors the new shape).
