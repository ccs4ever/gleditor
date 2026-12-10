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

### H9: vagent executor role marks

Front end only (`apps/common/xanadu/vagent/`). No change to the VM, `ArenaManifold`, the store or the
ops format. Finding F16. The roles live in `vagent/step_marks.hpp`.

**What changed**

| was | now |
| --- | --- |
| a host-step cell carried `+d.verb` with the verb's spelling; `runHostStep` compared `verb == "tell"` and nineteen more | the step leaves along one `d.host-<verb>` dim (`HostVerb`, twenty verbs); `StepMarks::verbOf` answers the enum, and "is this member a host step" is the same lookup |
| a declared `var`'s holder carried `+d.name "var.slot"`, read by `textOf` in `storeVar` and `storeVarRef` | the holder sits on `d.var-slot` |
| a predicate symbol carried a `symKind` record whose value was the text `predicate`, read by the `await ready(x)` belief form | the symbol sits on `d.predicate-symbol` |
| a peer operand was recognised as `parent` by comparing the name cell's text at run time | the compiler marks that peer name cell on `d.parent-peer` once, off the AST; the executor asks the mark |
| `deliveryFailed` took a free `string_view cause`; five spellings were scattered over the executor and adapter | `DeliveryCause` enum; the spelling a program's `occurrence.cause` reads is produced once, in `deliveryCauseName` |
| `VagentAdapter` natives keyed by `capacity + "." + method` | keyed by the `(capacity, method)` pair, so `a.b`+`c` and `a`+`b.c` cannot collide |

**Why a dim per role and not a shared constant cell.** A dimension gives a cell one inbound slot, so
one shared "tell" cell cannot be the target of every tell step's link. The role is the dim the cell
leaves along, with a fresh empty cell at the far end, as H6 did for the patch verb and
`d.apparatus`. The spelling of a role lives in one table (`kHostVerbDimNames`) and is filed with the
agent dims in `kAgentDimensionNames` (a test checks they agree), so a session never mints one under
a live mark.

**Kept as text, and why**

- The outbox `kind` (`tell`, `ask`, `effect`, ...), `Delivery::kind` and the inbox record's
  `+d.verb`: the kind is the message performative that crosses the wire as `__kind`
  (`adapter.cpp`), which is a wire boundary, and `DeliveryFailed.kind` is a `Str` a program reads.
  `d.verb` now names only that inbox kind; host steps no longer use it.
- `DeliveryFailed.cause` as a `Str` on the percept payload: it is the value a user's `on` handler
  compares (`occurrence.cause == "transport"`), so the text is the language surface. Only the C++
  callers are typed.
- The `self` and `parent` spellings in `checker.cpp:1539` and `resolve.cpp:162`: reserved words of
  the source, resolved on the AST.
- The keyed `+d.vars` record idiom (`"peer"`, `"payload"`, `"awaitEvent"`): lookup by field name.

**Old stores.** There is no image tag string to bump: the shape is the cells. A program image minted
before H9 has host steps with no verb dim; `verbOf` answers nothing, so the member runs as a
fragment and fails by the existing refusal rather than as a different verb. Images are regenerated
from source, and no `tests/samples/vagent` fixtures exist.

**Tests.** `vagent_decls_test` (`HostStepsMarkTheirVerbAsADimension`,
`StepMarkDimsAreInTheAgentFilingSet`, `DeclaredVarHolderIsMarkedOnItsDim`,
`PredicateSymbolIsMarkedOnItsDim`, `ParentPeerIsMarkedAndAnOrdinaryNameIsNot`),
`vagent_executor_test` (a `tell` to `parent`, a declared slot written through, `await ready` on a
predicate, each by behaviour), `vagent_adapter_test` (natives whose joined keys would collide stay
distinct), and `vagent_lineage_test` (the var slot survives genesis/relearn on `d.var-slot`).
