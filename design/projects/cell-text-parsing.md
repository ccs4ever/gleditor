# Cell text parsing: the H cards

Source: the audit at `.logs/w1/audit-cell-text-parsing.md` (2026-12-10), applying the owner's
2026-12-10 ruling: meaning that a string carries inside a cell, result row, record, label or name is
to be modelled as cells and dimensions, not parsed. Parsing of source the user typed, REPL and CLI
lines, wire and disk boundaries, display text, and names compared for equality (a dimension's name
is its cell's text) stay as they are; the audit's "judged legitimate" list is the boundary.

Each H card is a section below, written by the card that implements it.

### H6: vagent patch records and qualified targets

Front end only (`apps/common/xanadu/vagent/`). No change to the VM, `ArenaManifold`, the store or
the ops format. Findings F14 and F15.

**What changed**

| was                                                                                                                                                                                            | now                                                                                                                                                                                                           |
| ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `patchField` returned `ordinal`/`priority` as `std::to_string`, `genesis.cpp` re-parsed with `toInt64`                                                                                         | `patchInt` reads the scalar cell with `arena.asInt64`; `toInt64` is deleted                                                                                                                                   |
| `verb` a text record on the patch descriptor, dispatched by `== "learn_plan"` and so on                                                                                                        | the patch links along one of five dims (`d.learn-plan`, `d.learn-handler`, `d.learn-where`, `d.learn-body`, `d.learn-method`); `MetaRuntime::patchVerb` answers a `PatchVerb` enum from which dim is occupied |
| `parent` and `target` held `module:name` text, split on the first `:`                                                                                                                          | the module is a reference cell on `d.target-module` (patch to module cell); `parent` is the symbol name alone, `target` of a method is its dotted symbol name alone                                           |
| `+d.refs` call records spelled `module:Owner.name` and were split in genesis (e) and `verifyClosed`                                                                                            | the record carries a `d.target-module` reference and its `+d.name` is the symbol name; a record with no module reference resolves through `codeNamed` as before                                               |
| `symbolNamed(owner, name)`, `planNamed(q)`, `clauseHost(name)`, `agentOwner(owner)`, `graft_*`/`learn_*` took one qualified string and split it only "when the qualifier resolves as a module" | `SymbolTarget{optional<module>, name}`; the caller states which part is which; `symbolNamed(CellRef, name)` and `planNamed(label, optional<CellRef>)` take the module cell                                    |
| `reservedName` (`patch:` prefix refusal) and the checker's module-path ban on `src`, `reify`, `patch`                                                                                          | removed; a minted label cell carries a `d.apparatus` link, and `planNamed` and the alias dedupe skip apparatus-labelled clauses, so a user label spelled `patch:3` neither collides nor is refused            |

`MetaRuntime::patchLabel` (`patch:<n>`) and `reify:<src>:<serial>` stay as display text, written
once and never parsed.

**Why a dim per verb and not a verb cell.** A shared verb cell would need a reference cell per patch
and an anchor to live on. The patch cell already marks `d.patch-clause`, `d.patch-symbol` and
`d.patch-target` by the dim it leaves along; the verb follows the same arrangement, and the dim
names are the only place a verb is spelled.

**Records always carry a concrete module.** A bare name used to defer to the agent's own module at
replay time. The record now stores the resolved own module, so replay is the same lookup for every
record and cannot drift if the own-module binding differs.

**Old stores.** The tree has no lineage or image tag string to bump: the on-disk shape is the cells
themselves. A patch record in the old shape has no verb dim, and genesis refuses it by name
(`patch <label>: record carries no replayable verb`), drops it and tombstones it on `d.patch-fault`,
the existing dead-patch path. There are no binary vagent fixtures under `tests/samples/vagent`, so
none was regenerated.

**Language surface.** `std:meta`'s `graft_*`/`learn_*`/`plan_named`/`symbol_named` still declare
`Str` operands in `prelude/meta.vagent`, and nothing in the executor calls the C++ verbs yet. When
the executor wires them, the two-argument `SymbolTarget` is the shape to take; a single qualified
string must be split at that one call site by the caller who knows its module, never by the runtime.

**Tests.** `vagent_meta_test` (`ColonInANameIsNeverSplit`, `LabelLikeModulePathsAreOrdinary`),
`vagent_mutation_test` (`UserLabelSpelledLikeAMachineLabelDoesNotCollide`,
`LearnMethodKeepsAColonInTheName`, `LearnPlanInstallsClausePatchAndRegistrations` for the verb,
module and scalar ordinal), `vagent_genesis_test` (`PatchRecordStructureReplaysAcrossGenesis`,
`PatchWithoutVerbOrModuleDropsByName`, and the durable fixture now authors the new shape).

### H4: logic relation providers without text-typed arguments

Core (`apps/common/xanadu/vortex/logic_relations*.cpp`). No change to the VM, `VortexStdLib`, the
store or any on-disk format. Finding F7.

**What changed**

| was                                                                                            | now                                                                                                                                                                    |
| ---------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `cell_link/4` direction was the atom `pos`/`neg`, compared by text                             | an `Int64` sign, the value `DimVector` already is (`1`, `-1`), as the `#ZZ_*` operands carry it; any other bound value is a `RelationError` naming `cell_link/4`       |
| `cell_span/2` answered the text `"[start,len]"`, matched by text equality                      | `cell_span/3`: the cell, the start and the length as two `Int64` scalar cells, each compared as a number                                                               |
| `vortex_instruction/3`, `vortex_contract/3`, `vortex_param/4` took `'module/symbol'`, re-split | `vortex_instruction/4`, `vortex_contract/4`, `vortex_param/5` take the module and the symbol as two arguments; `symbolEntries` walks `d.stdlib` then `d.symbols` by cells |
| `vortex_function/3` (and `stdlib_function/3`) answered the joined path                         | removed; `/1` and `/2` already answer module and symbol                                                                                                                |
| collectors resolved `m + "/" + s` through `VortexStdLib::resolve` and `symbolsInModule`        | `symbolEntries` reads each symbol's `d.values` entry op directly, so a name holding `/` or `,` is an ordinary name                                                     |
| contract kind was the text `"precondition"`/`"postcondition"` built at collection              | a `ContractKind` enum; its atom is spelled once, at the answer, and a bound atom is compared against that spelling                                                     |

**Left as names (done in H4b below).** A dimension was still matched by its cell's text
(`'d.test'`), and the wing of `vortex_param` is still `input`/`output`: a name compared for equality
is the audit's own boundary. The `cell_link` dimension answer for an unnamed dimension still reads
`d.<id>`; nothing parses it back. Contract kind as a `d.role` cell was not done: the kind is a
closed pair, held as an enum.

**Consequence for queries.** The old spellings are refused loudly: `cell_link(F, D, pos, T)` is a
type error, and the old arities fall to the wrong-arity refusal that names the arities that exist.
Design-document examples of `cell_link` were updated to `1`/`-1`.

**Tests.** `logic_relations_errors_test`: `SlashAndCommaInNamesAreNotSeparators` (two exports whose
joined spelling is the same `a/b/c` stay distinct, a module or symbol holding `,` and `/` answers),
`TheJoinedPathRelationsAreGone`, `DirectionIsASignAndSpanIsTwoNumbers` (arithmetic on the answers,
the old atom refused). The existing relation tests (`vortex_logic_test`, `vprolog_compiler_test`,
`vprolog_e2e_test`, `lens_vprolog_gate_test`, `sql_lens_test`, `vprolog_cell_reference_test`,
`logic_compile_core_test`) were moved to the new shapes and assert the same answers.

### H4b: dimension and role arguments of the logic relations as cells

Front end only (`apps/common/xanadu/vortex/logic_relations*.{hpp,cpp}`). No change to the VM, core,
`ArenaManifold`, Vlog, the store or the ops format. Finishes what H4 left as names (finding F7).

**What changed**

| was                                                                                      | now                                                                                                                                                 |
| ---------------------------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------- |
| `cell_link/4` matched its dimension by the cell's text; the answer was a fresh text cell | `ArgKind::Dimension`: a reference to a cell on the `d.dims` rank. The filter compares cells; the answer is a reference to the dimension cell itself |
| an unnamed dimension answered the text `d.<id>`                                          | no fallback: the answer is the cell                                                                                                                 |
| `vortex_contract` answered the text `precondition`/`postcondition`, matched by text      | `ArgKind::Role`: the answer is a `d.role` cell; `ContractKind` stays an internal enum and maps to `RelationRole`                                    |
| `vortex_param` answered the text `input`/`output`, matched by text                       | the same, with `ParamSide` mapping to `RelationRole`                                                                                                |

**Source names resolve once, at lowering.** `emitRelationGoal` asks the provider to resolve an atom
written where a dimension or role is wanted (`CoreBoundProvider::resolveName`): a dimension by
`VortexCore::findDimension`, a role from the provider's own two roles. Resolution is source parsing
and runs as the goal is lowered; at run time a relation only compares cells. A name that is nothing
is a `LogicRefusal` (`unknown dimension 'x'`, `unknown role 'x'`). A name bound to a variable at run
time is text and is refused by `checkArguments` as `must be a dimension cell` / `a role cell`, as is
an integer, a reference to a cell off the rank, or a reference to a cell that merely spells a role.

**Role cells.** There was no shared role-cell mechanism for answers (the existing `d.role` uses hang
one role cell off each subject, and a dimension gives a cell one inbound slot), and contract items
are cells of the store that a read-only relation may not link. `RoleCells` mints, once per solve and
on first use, a rank along `d.role` of four cells (precondition, postcondition, input, output). Each
is an ordinary arena cell; the only spelling of a role is `roleName`, written as that cell's text.
They are minted above the scan range, so no enumeration sees them, and `beginSolve` forgets them
with the marks that release them. A role is told apart by cell identity, not by its text.

**Interaction with H10.** H10 may change how contracts are stored; `collectContracts` is the only
reader and keeps answering `ContractKind`, so only that collector adapts.

**Tests.** `logic_relations_errors_test`: `LogicRelationDimensionsTest.EqualNamesAreToldApartByCell`
(two rank dimensions with one name, told apart by reference), `ANonDimensionArgumentIsRefused`,
`LogicRelationRolesTest.RoleAnswersAreCells`, `ATextCellThatSpellsARoleIsNotThatRole`. Existing
relation tests now mint their dimensions through `mintDimension` and read role answers with
`cell_value`; every other answer is unchanged.

### FB: canonical role cells; `bridge_edge` takes its dimension as a cell

Front end plus the lowest shared layer (`VortexCore` genesis). No change to the VM, the store, the
ops format or `ArenaManifold`.

**What changed**

| was                                                                                     | now                                                                                                                                |
| --------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------- |
| `RoleCells` minted four `d.role` cells per solve, so one query's role was not another's | `VortexCore::initGenesis` mints `SystemRole`'s four cells once, as a rank along `d.role` off home; `roleCell(role)`/`roleOf(cell)` |
| `RelationRole`, `roleName` lived in `logic_relations_internal.hpp`                      | `SystemRole`/`roleName` live in `vortex_core.hpp`; `RelationRole` is an alias; `RoleCells` and `beginSolve` reset are deleted      |
| `bridge_edge/3` matched its dimension by the cell's text and answered a fresh text cell | `ArgKind::Dimension`: resolved at lowering, refused when unknown or not a dimension cell; the answer is the dimension cell         |

**Why genesis.** A role has to be the same cell in every query, so it must outlive a solve's marks;
the only layer every front end shares is the core, which already mints the system dimensions the
same way (find by text over a base that holds them, else mint). The roles hang off home along
`d.role` like the stdlib modules off `d.stdlib`. Genesis gains four cells, so
`tests/samples/vortex/group_opcode_transcript.txt` is regenerated; only `cells=` and hashes move.

**Existing vocabulary.** Every other `d.role` use (the lenses' `sql.row`, `git.commit`, the
projector's `xudu_span`) hangs a text classifier cell off each subject; it names what a cell is, not
a side of a relation, and nothing compares it by identity. Those stay as they are; folding them into
canonical cells is a separate decision.

**Tests.** `VortexCoreTest.SystemRoleCellsAreOneCanonicalGenesisRank`,
`LogicRelationRolesTest.ARoleIsTheSameCellAcrossSolves`; the H4b `RoleAnswersAreCells` and
`ATextCellThatSpellsARoleIsNotThatRole` still hold;
`LogicRelationDimensionsTest. BridgeEdgeToldApartDimensionsWithOneName` and
`BridgeEdgeRefusesNonDimensionArguments`. The relation error cases keep source names
(`unknown dimension 'd.nosuch'`) distinct from runtime type refusals (`must be a dimension cell`).

### H7: vagent pid as cells

Front end only (`apps/common/xanadu/vagent/`). No change to the VM, `ArenaManifold`, the store or
the ops format. Finding F13 (the pid part).

**What changed**

| was                                                                                                                                            | now                                                                                                                                                                                              |
| ---------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| the `pid` and `$parentPid` records held `<nlen>:<node><clen>:<cursor>:<epoch>:<seq>` text, split back with `find(':')` and `std::stoull`       | the record's value is a pid cell; node and cursor are text cells on `d.pid-node` and `d.pid-cursor`, epoch and sequence are scalar cells on `d.pid-epoch` and `d.pid-sequence`; nothing is split |
| members were found by comparing two rendered strings (`memberForPid`, the stop-from-parent check, the `Moved` rebind, the drain's remote test) | the same lookups compare `ActorPid` values read from the cells (`readPid` / `writePid` in `records.hpp`, shared by the adapter and the executor)                                                 |
| `renderPid` / `parsePid` in the adapter, a private copy of `MeshActorRuntime::pidKey`                                                          | deleted; `wireRequestSuffix` renders the pid into a wire `requestId` at the send boundary, written once and never read back                                                                      |

**Why dims per component.** The old form needed a length prefix because a node or cursor could
contain the separator; a cell holds its text whole, so a node named `a1:b` or a cursor `1:b:c` can
no longer be mistaken for a boundary (two different pids used to be able to render alike). The four
dims are filed in `kAgentDimensionNames` with the other role dims. Epoch and sequence are `uint64`;
the scalar cell is signed, so the bits cross by `bit_cast` both ways and the full range round-trips.

**The wire.** `ActorMessage` already carries `ActorPid` as a structure, not text, so nothing about
the pid is parsed on receipt. The only text the pid still produces is the `requestId` dedupe suffix
(`entry.id:<pid text>`), which the receiving side treats as an opaque key. That encoder sits in
`adapter.cpp` beside the send and is the only place a pid is rendered.

**Old stores.** There is no tag string to bump: the shape is the cells. A `pid` record in the old
text shape has no pid cell parts, so `readPid` answers nothing and the member is treated as having
no wire identity (a local-delivery target) until genesis rewrites it. Agent stores regenerate from
source and no `tests/samples/vagent` fixtures exist.

**Tests.** `vagent_adapter_test` (`PidIsCellsAndSeparatorLookalikesDoNotConfuseIt`: a pid with a
colon-and-digits node versus a lookalike, the parts as cells, full-width `uint64`;
`MovedFromParentRenamesParentPidAndRebinds` and the stop-from-parent tests now author `$parentPid`
through `writePid`) and `vagent_lineage_test` (`PidCellsSurviveRegenesis`).

### H8: vagent pattern variables as Vlog variable cells

Front end only (`apps/common/xanadu/vagent/`). No change to the VM, `ArenaManifold`, `Vlog`, the
store or the ops format. Findings F11 and F17.

**What changed**

| was                                                                                                     | now                                                                                                                                                                   |
| ------------------------------------------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `marshalPatternExpr` minted a `?name` text cell per variable                                            | a `Vlog` variable cell (a bare cell on the `d.vars` rank, via `Vlog::makeVar`); its name is a display cell on the new `d.pattern-name` dim, `_` has no name           |
| `termUnifies`, `unifyCollect`, `varOrder` tested `text.front() == '?'` and stripped it with `substr(1)` | `PatternVars::isVar` asks rank membership; `nameOf` reads the display name only to key the capture map and order the handler's parameters                             |
| `unifyCollect` compared and captured by hand                                                            | variables are bound with `Vlog::unify` under an `ArenaManifold` mark that is always released, then the env is read off `deref(var)`; a name already in env constrains |
| a repeated `?x` was two cells sharing a spelling                                                        | the later cell is unified with the first at marshal time, so one name is one clone rank                                                                               |
| `factValue` parsed text with `strtoll`/`strtod` and mapped `"true"`/`"false"`                           | deleted: typed bits, else the text. Every fact cell is minted typed (`marshalTermExpr`, `makeScalarCell`)                                                             |
| `decls.cpp` stripped a leading `?` from `LogicVariable` text                                            | removed; the lexer never includes the `?` in the name                                                                                                                 |

The `?x` that a user writes in vagent source is still parsed by the lexer and parser into a
`LogicVariable` node; that is source parsing and stays. What is gone is any later reading of a
cell's text to decide that it is a variable.

**Why a new name dim.** A record pattern `P{a: ?x}` already has the field name on `+d.name` of the
argument cell, so the variable's name cannot share it. `d.pattern-name` is filed in
`kAgentDimensionNames`.

**Why mark and release.** A pattern is shared by every fact it is tried against, so bindings made on
its variable cells must not outlive one attempt. The mark restores the clone links; the captured
values are copied out first.

**Kept as is.** Facts are flat on `+d.step`, not on `+d.grab` as `Vlog::makeTerm` builds, so the
structural walk (functor text, arity, children) stays in vagent and only variable nodes go through
`Vlog::unify`. Nested compound captures still compare by functor text, as before.

**Old stores.** The shape is the cells, so there is no tag to bump. An old pattern cell with the
text `?x` is now an ordinary constant and will not capture; programs regenerate from `.vagent`
source.

**Tests.** `vagent_meta_test` (`PatternVariableBindsByUnification`,
`RepeatedVariableAndSeededNameConstrain`, `ConstantStartingWithQuestionMarkIsNotAVariable`,
`TextIsNotCoercedToANumberWhenRead`), `vagent_lineage_test`
(`PatternVariableCellsSurviveRegenesis`); the existing believe/forget/holds/handler tests exercise
the executor paths.

### H9: vagent executor role marks

Front end only (`apps/common/xanadu/vagent/`). No change to the VM, `ArenaManifold`, the store or
the ops format. Finding F16. The roles live in `vagent/step_marks.hpp`.

**What changed**

| was                                                                                                                          | now                                                                                                                                                                 |
| ---------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| a host-step cell carried `+d.verb` with the verb's spelling; `runHostStep` compared `verb == "tell"` and nineteen more       | the step leaves along one `d.host-<verb>` dim (`HostVerb`, twenty verbs); `StepMarks::verbOf` answers the enum, and "is this member a host step" is the same lookup |
| a declared `var`'s holder carried `+d.name "var.slot"`, read by `textOf` in `storeVar` and `storeVarRef`                     | the holder sits on `d.var-slot`                                                                                                                                     |
| a predicate symbol carried a `symKind` record whose value was the text `predicate`, read by the `await ready(x)` belief form | the symbol sits on `d.predicate-symbol`                                                                                                                             |
| a peer operand was recognised as `parent` by comparing the name cell's text at run time                                      | the compiler marks that peer name cell on `d.parent-peer` once, off the AST; the executor asks the mark                                                             |
| `deliveryFailed` took a free `string_view cause`; five spellings were scattered over the executor and adapter                | `DeliveryCause` enum; the spelling a program's `occurrence.cause` reads is produced once, in `deliveryCauseName`                                                    |
| `VagentAdapter` natives keyed by `capacity + "." + method`                                                                   | keyed by the `(capacity, method)` pair, so `a.b`+`c` and `a`+`b.c` cannot collide                                                                                   |

**Why a dim per role and not a shared constant cell.** A dimension gives a cell one inbound slot, so
one shared "tell" cell cannot be the target of every tell step's link. The role is the dim the cell
leaves along, with a fresh empty cell at the far end, as H6 did for the patch verb and
`d.apparatus`. The spelling of a role lives in one table (`kHostVerbDimNames`) and is filed with the
agent dims in `kAgentDimensionNames` (a test checks they agree), so a session never mints one under
a live mark.

**Kept as text, and why**

- The outbox `kind` (`tell`, `ask`, `effect`, ...), `Delivery::kind` and the inbox record's
  `+d.verb`: the kind is the message performative that crosses the wire as `__kind` (`adapter.cpp`),
  which is a wire boundary, and `DeliveryFailed.kind` is a `Str` a program reads. `d.verb` now names
  only that inbox kind; host steps no longer use it.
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

### H1: typed faults on `ExecutionResult`; vlace runtime failures as cells

Core change (owner approved). No change to `CompactOpNode`, the store or any on-disk format. Finding
F1 and the vpl and vlace parts of F2. `classifyCompilerFailure` (the exception-message markers in
`vql/compiler.cpp`) is H2's and is untouched.

**What changed**

| was                                                                                                                                                                                                                                        | now                                                                                                                                                                                                                                                                                                                                |
| ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `ExecutionResult` carried failure only as `errorMessage`; front ends tested the text                                                                                                                                                       | `ExecutionResult::fault` (`std::optional<FaultKind>`: `Budget`, `Contract`); `faultKind()` also reports `Contract` when `contractViolation` is set; `budgetExhausted()` for consumers. `errorMessage` is display only                                                                                                              |
| the VM's budget sites (cycle limit in six opcodes, frame depth, guard-scope, guard budgets, mutation-group depth/participants/cycles, scoped-choice limits, retained-Groups budget, the mask planners' limits) returned or threw bare text | they return `ExecutionResult::budgetFailure(...)` / `.spentBudget()`, or throw `zigzag::BudgetExhausted` (`zigzag/budget_exhausted.hpp`, derives `std::runtime_error`); every `catch` that built an `ExecutionResult` from `error.what()` now passes the exception through `faultOf`/`causedBy`, so a thrown budget keeps its kind |
| the mask planners returned `std::string` errors                                                                                                                                                                                            | they return `Refusal{message, fault}`; a spent limit is a Budget whichever opcode asked                                                                                                                                                                                                                                            |
| `vql/execution.cpp` `budgetFailure()`: ten lowercase substring tests                                                                                                                                                                       | deleted; `execution.budgetExhausted()` for VM results, a `dynamic_cast` to `BudgetExhausted` for thrown exceptions                                                                                                                                                                                                                 |
| VQL compile-time `std::invalid_argument("... budget exhausted")`                                                                                                                                                                           | `QueryRefusal(QueryErrorCategory::Budget, ...)`, the type that already existed; frame eligibility reports `FrameEligibilityError::budgetExhausted` and `compile_call.cpp` throws by that flag                                                                                                                                      |
| `vpl/execution.cpp`: `errorMessage == "Exceeded max cycles"`                                                                                                                                                                               | `execution.budgetExhausted()`                                                                                                                                                                                                                                                                                                      |
| `vortex/logic_compile_core.cpp` (vprolog driver): `errorMessage == kVmCycleBudgetMessage`                                                                                                                                                  | `result.budgetExhausted()`; the constant is deleted                                                                                                                                                                                                                                                                                |
| vlace `budgetTexts[]` and `rewordBudgetFailure`                                                                                                                                                                                            | deleted; `failureToEval` reads `fault`, `exceptionToEval` and its two siblings read the exception type (`budgetErrorOf`)                                                                                                                                                                                                           |
| vlace `encodeRuntimeFailure`/`decodeRuntimeFailure`: `VLACE\|Code\|line:col\|detail` in the Assert message                                                                                                                                 | the Assert's message cell holds the detail text alone and links to three scalar cells on `d.failcode`, `d.failline`, `d.failcolumn` (minted by `LowerState::kernelDims`); `readRuntimeFailure` reads the failing clause's second input and `asInt64`s the three. A detail containing `\|` is only text                             |

**Behaviour that moved.** The rule is now "a spent limit is a Budget", where the old rule was "the
message happens to contain one of ten phrases". So `ApplyShape` and `ShapeHolds` limit refusals
(which carried no marker word) report Budget, and the vpl `Budget` stage and the vprolog
`BudgetSpent` outcome cover every VM budget rather than the cycle limit alone. Limits that are
configuration errors (`... limit is zero`, `... limit is invalid`) keep their old classification
where the old text decided it; closure and binding "limit exceeded" refusals, which no marker
matched, stay Runtime. `ShapeHolds`' probe returns a string through `vql::shapeHolds` and stays
untyped.

**Wire.** Nothing: `ExecutionResult` is never serialised.

**Not done, deliberately.** `Precondition`, `Postcondition` and `KindImmutability` remain on
`contractViolation`; `FaultKind::Contract` is the unified view of them rather than a second store.
`classifyCompilerFailure` (H2), `toInt`/`toDouble` (H3) and the `LensRepl` exit-code decoding (H2)
are untouched.

**Tests.** `execution_fault_kind_test` (a spent cycle budget is typed; budget wording in an `Assert`
message is not a budget; contract views; `faultOf`/`causedBy`; arena fuel throws `BudgetExhausted`),
`vlace_lower_context_test` (`TypedBudgetFaultBecomesBudgetExhausted`,
`BudgetWordsWithoutAFaultAreNotABudget`, `ThrownBudgetExhaustedIsTypedNotSniffed`,
`DetailWithOldSeparatorsStaysDetail`, the emitted failure reading back code, line and column),
`vortex_mutation_groups_test` (typed assertion beside each cycle-limit message), and the existing
Budget-category tests in `vql_*` and `vpl_*`, which now pass only through the typed path.

### H3: stdlib routines found by their cell; one numeric coercion

Core change (owner approved). No change to `CompactOpNode`, the store or any on-disk format: the
stdlib is rebuilt per VM. Findings F3 and F6. Minting inference (`makeScalarCell`, `promote`) is a
separate owner ruling and is untouched.

**What changed**

| was                                                                                                                                                                             | now                                                                                                                                                                                                                                                   |
| ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `VortexStdLib::call(CellRef)` read `arena.textOf(fnOp)` and branched on `starts_with("#ARRAY_")`, `"#ZZ_"`, `"#NAV_"`, `"#UI_"`, `"#BRIDGE_"`, `"#GOAL_"` and on 21 exact names | `RoutineKind` (`vortex_stdlib.hpp`) and `VortexStdLib::routineKinds_`, a map keyed by cell filled by `mintRoutine` / `mintAcknowledgement`, the shape of `VortexVM::opcodeMap_`; `call` switches on `routineOf(fnOp)`                                 |
| the label was both display text and dispatch key                                                                                                                                | `kRoutineTable` is the one table of kinds and labels; the label is written on the cell and never read back. Any cell whose text spells a routine is not one and falls through to the bindings like any other opcode cell                              |
| `#UI_*` and `#BRIDGE_*` of any spelling answered 1                                                                                                                              | every cell minted by `buildUiModule` / `buildBridgeModule` is registered `Acknowledge`; the `#ZZ_*` and `#NAV_*` extras that never matched an exact name stay unregistered and keep running through their bindings, as they did                       |
| `VortexHost::cloneSymbolToChain` minted a text cell for any path starting with `#`                                                                                              | `opcodeInfoLabelled` (`opcode_table.hpp`) answers a palette entry from the opcode table, and the clone is a real opcode cell (`VortexVM::mintOpcode`) labelled with the entry; a `#` path naming no opcode is no longer a cell, it resolves as a path |
| `toDouble`/`toInt` (VM), `toInt64`/`toDoubleVal` (stdlib), `stoll` in `mesh_evaluator.cpp` and `checkedValueIndex`: `stod`/`stoll` of a string, `0` on failure                  | `numeric_coercion.hpp`: `integerOf`/`realOf` return `std::expected<T, NotNumber>`; `requireInteger`/`requireReal` throw `OperandIsNotANumber` for sites that cannot continue                                                                          |

**The fault.** A string operand is a typed `Precondition` fault, the path `ReferenceIsNotANumber`
already had: the VM catches `OperandIsNotANumber` at the opcode boundary, the result carries
`ContractViolationKind::Precondition` and so `faultKind() == FaultKind::Contract`. No `FaultKind`
was added: a refused operand is a refused precondition, and a second kind would split one consumer
decision into two. The stdlib's direct calls surface it as `std::invalid_argument` (the type derives
from it), their existing refusal. A sealed mesh artifact carrying a string operand is refused with a
`std::runtime_error`, as its other bad operands are. `checkedValueIndex` answers `nullopt` for a
string.

**The numeric type test.** `vpl` (`emitIsNumeric`) and `vprolog` (`emitNumericTest`) asked "is this
a number" by trial, `x + 0` equal to `x`, which only worked while the VM read text as 0. They now
ask `IsNumber`, a new opcode appended at ordinal 110 (no layout, no persisted integer moves): Int64
or Double is true, a Bool is not a number, as in Prolog. This is the one addition beyond the card's
list, forced by the fault; it is mesh-runnable and pure. `vpl`'s `=` runs its order comparisons only
behind a branch on both operands being numbers, so `"x" = 0` stays false instead of faulting.

**Behaviour that moved.** A string `CellValue` is no number at all, `"12"` included: a number is
made a number when its cell is minted, so a string that reaches arithmetic is text that never
inferred to a scalar. It faulted nowhere before; it read as 0, or as its leading digits. A reference
given to a stdlib `countArg`/`directionArg` also faults now where it read as 0.

**Not done, deliberately.** `compareValues` and the other string-aware comparison paths are not
numeric coercions and are untouched. `vagent/meta.cpp`'s read-time `strtoll`/`strtod` (F17) waits on
F11.

**Tests.** `vortex_routine_registry_test`: every exported routine is found by its cell; the table's
labels are distinct; a cell whose text spells `#ARRAY_IOTA`, `#UI_VIEW`, `#GC_SWEEP` and the like is
not a routine and runs nothing natively; a registered routine still runs; `integerOf`/`realOf` name
why a value is no number; stdlib math and VM `Add` refuse text instead of reading 0 (a typed
Precondition fault, nothing written) and leave typed arithmetic alone. `opcode_roundtrip_test`
(IsNumber) and `vortex_host_test` (`OpcodeAndSymbolCloning`) asserts the clone is an executable
opcode. ||||||| 4a1b314c

### H2: typed lens outcomes; compiler failures classified by type

Front end only. No change to vortex, the VM, `ArenaManifold`, the store, any on-disk format or the
stdlib. Finding F2's front-end half; the vpl budget part was H1's.

**What changed**

| was                                                                                                                                 | now                                                                                                                                                                                                             |
| ----------------------------------------------------------------------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `LensRepl::run` returned `true` always; `vquery --lens meta:...` and `vpl --lens meta:...` exited `buf.str().contains(" cells,")`   | `run` returns `zigzag::LensOutcome{cellCount, refusal}` (both `std::optional`); `LensOutcome::exitStatus()` is 0 exactly when a projection was printed. The reply text is printed as before and decides nothing |
| `LensRepl::open`/`adopt` printed their refusals and returned `bool`                                                                 | they return `LensOutcome`; each refusal site calls `refuse(message)`, which chains, and prints the same `lens: ...` line                                                                                        |
| `classifyCompilerFailure` (file-local) searched `what()` for "unknown compiled function" / "unknown VQL function" to pick `Unknown` | public in `vql/compiler.hpp`, decides by exception type alone: `QueryRefusal` carries its category, `ParseError` is Parse, `TypeContractError` is TypeContract, any other exception is Unsupported              |

**Why the marker list could simply go.** No throw site contained either phrase any more: the
unresolved-function sites already throw `QueryRefusal(QueryErrorCategory::Unknown | Unsupported)`
through `throwUnresolvedFunction`, and the type was tested before the markers. The markers were dead
text matching that could only misfire, for instance on a refusal echoing a user's identifier, so
they are deleted rather than converted. The remaining untyped throw sites (about 260) refuse the
whole query and stay Unsupported by type; annotating them is not needed for correctness.

**Behaviour that moved.** An untyped exception whose message contains the old marker phrases was
`Unknown` and is now `Unsupported`. Nothing in the tree produces one. `:lens next`, `commit`,
`mount` and `unmount` failures are now also `refusal`s in the outcome (they only printed before);
the one-shot `--lens` path uses `open`, so its exit status is unchanged. Idle replies
(`nothing open`, `no deferred page`, `closed`) are not refusals and have no `cellCount`.

**Not done.** `vprolog` and `vlace` ignore the outcome, as before (no `--lens` exit path there).
`runLensRaster` already returned a typed status.

**Tests.** `lens_repl_test`: `RefusalIsTypedAndExitStatusFollowsIt`, `MetaWithoutAStoreRefuses`,
`ReplyTextContainingCellsDoesNotDecideTheOutcome` (a refused reply containing ` cells,` still exits
1), `InformationalRepliesAreNotRefusals`, `ProjectionCountMatchesTheTreeHeader`, and the open test
asserting the success exit status. `vql_query_error_test`:
`CompilerFailureCategoryComesFromTheExceptionType` (every category, by type) and
`OldMarkerWordsInAMessageDoNotReclassify`.

### H5: host action arguments, macro membership, module cells and mount keys

Core (`apps/common/xanadu/vortex/`, `system_docs`, `vql`) with one front-end wiring change in
`apps/xuzz/xuzz_app.cpp` and `ZigzagVisualizer`. No change to `CompactOpNode`, `ops.nodes` or
`store.tables`; the only on-disk shape that moves is the system keymap's. Findings F8, F9, F10.

**What changed**

| was                                                                                                                | now                                                                                                                                                                                   |
| ------------------------------------------------------------------------------------------------------------------ | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| action `"view dx dy dz"` or `"std:ui/view dx dy dz"`, split by `find(' ')` and `istringstream` in `dispatchAction` | `VortexHost::dispatchCall(routine, args, axes)`; `view` takes exactly three argument values. The spaced string is no action and `dispatchAction` returns false for it                 |
| a binding's arguments were words in the setting's name                                                             | a binding keeps them as one cell each on the new dimension `d.args` from its master cell; `KeymapConfig::arguments` carries them, `xuzz_app` registers a call with them               |
| macro iff the setting's name `starts_with("macro.")`, name = `substr(6)`                                           | macro iff the setting is a member of the keymap's top-level `macro` group (`kKeymapMacroGroup`), name = the member's own text                                                         |
| `ensureSetting` split every name on `.` into groups, so a macro called `a.b` landed in group `macro/a`             | `SettingSpec::groupPath` (optional) gives the path; the leaf is verbatim. Macros and macro key bindings use it; shipped defaults still use dotted names                               |
| `SettingEntry::groupPath` was the name split on `.`                                                                | read off the group cells (clone on `d.vars` under its group, `d.clone` back to the master); `leafName` is the clone's text. A store with no clone cells falls back to the old reading |
| library import took a cell for a module iff its text began `std:` and held no `/`                                  | a module is a cell on the `d.stdlib` rank or the head of a `d.symbols` symbol rank (has `+d.symbols`, no `-d.symbols`); a dimension is met as the cell a link names, by its text               |
| session mounts filed under both `friends` and `d.friends`, unmounted by `substr(2)`                                | one entry per dimension under `vql::mountKey`; the REPL spelling is settled where a name enters or is looked up                                                                       |

**Left as names.** Dimension names and action names are compared for equality. The command bar's
`:call std:ui/view a b c` and `:view ...` are user-typed command lines, a boundary, and still split
their line; they now call the same `applyView` the keymap call does. `resolve("module/symbol")`
parses a typed path and stays. `modalGlobalCommands`, which is a whitespace-separated value in
`system_docs.cpp`'s keymap loader, was outside this card; FC below models it as cells. Mount keys
are the `d.`-qualified name, not a `DimRef`: a mount may name a dimension that has no cell yet.

**Old keymaps: refused by name.** `requireKeymapShape` throws `KeymapShapeUnreadable` for a keymap
whose dimensions resolve but which has no `d.args`. `Session::systemStoreIndex()` catches it beside
`OpsSegmentUnreadable`/`StoreTablesUnreadable`, moves the store to `keymap.unreadable[.n]` and
writes the default, with the warning it already prints. Regeneration was not chosen: an old keymap
may spell a binding's arguments in the name (`view d.a d.b d.c` split into groups on its dots), and
quietly adding `d.args` would keep a binding that no longer dispatches. A store whose names cannot
be read at all (another permascroll) is left alone, as the UI store is. Cost: a user's keymap
customisations are kept aside and not carried over. A keymap with arguments allows one binding per
routine, which is what the keymap already allowed (one setting per action name).

**Default bindings.** No shipped binding changed shape and none needed a new chord; `std:ui/view`
has no default chord because it needs three arguments a user chooses.

**Tests.** `cell_text_h5_test`: `AViewActionTakesItsAxesAsSeparateArguments` (a name holding a
space), `TheSpacedViewStringIsNoLongerAnAction`, `ACallWithTheWrongArgumentsIsRefusedNotTrimmed`,
`BindingArgumentsRoundTripAsCells`, `AMacroIsAMemberOfTheMacroGroupNotAPrefix` (macro `a.b`; a
binding named `macro.decoy` is no macro), `AKeymapWithoutArgumentsDimensionIsRefusedByName`,
`ALibraryModuleIsRecognisedByItsSymbolsNotItsSpelling` (`mylib` registered, `std:decoy` not),
`AMountIsFiledUnderOneKeyWhicheverWayItIsSpelled`. `system_ui_config_test`:
`AnOldKeymapIsMovedAsideAndADefaultIsWritten`, `EveryDefaultBindingStillReadsBack`.
`vortex_host_test` moved to `dispatchCall`; `VQLMacroRegistrationAndSystemStorePersistence` covers
the group round trip.

### H10: contracts, frame descriptors and closure descriptors as cell trees

Core (`apps/common/xanadu/vql/contract_cells.*`, `vortex/vortex_contracts.cpp`, `vortex_frames.cpp`,
`vortex_closures.cpp`, `zigzag/query_scalar.*`). `CompactOpNode` and `store.tables` are untouched;
the ops format moves from 7 to 8. Findings F4 and F5.

**What changed**

| was                                                                                             | now                                                                                                                                                                            |
| ----------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| contract operand: a constant cell holding `VQL_CONTRACT/4\n<VQL type syntax>`, parsed by the VM | a cell tree the compiler writes (`mintContractCells`) and the VM reads (`readContractCells`); no parser, no text                                                               |
| `vortex_contracts.cpp` and `vortex_vm.cpp` included `vql/contract_codec.hpp`, hence the parser  | `contract_codec.*` deleted; neither file includes a parser or lexer, and `vortex_host.cpp`'s unused `vql/parser.hpp` include went with them                                    |
| frame descriptor: root text `VORTEX_FRAME/2`, reserved root text `VORTEX_FRAME/RESERVED/2`      | root with a one-cell closed rank on `d.vortex.frame` (the `d.vql.shape` marker idiom); finished is a second such rank on `d.vortex.frame.sealed`; reserved is the marker alone |
| port roles `ref.argument-cell`, `ref.result-stream`, ... (direction and kind in one string)     | role `ref.argument` or `ref.result`, and the port's kind as a cell (`cell`, `stream`, `groups`) on the edge `d.vortex.port-kind` from the record                               |
| closure descriptor kind text `VORTEX_CLOSURE_DESCRIPTOR/3`                                      | kind word `closure-descriptor` (`zigzag::closureDescriptorKind`, one definition for the VM, the classifier and export)                                                         |
| formal name spelled into the role: `name.formal:<name>`                                         | role `name.formal`, value the formal's index, and the name a text cell on `d.name` from the record (`d.name` is the existing naming rank)                                      |

**The contract tree.** It reuses the shape vocabulary where a field is a rule: a field cell's text
is its dimension, `d.vql.kind` says `dim` or `context`, `d.vql.dir` and `d.vql.bidir` are scalar
cells, `d.vql.to` holds the variable it binds, and fields are a rank on `d.vql.rule` (as a shape's
rules are). `d.vql.nested` carries a parenthesised type. New dimensions, because shapes have no type
of their own: `d.vql.contract` (marker, a self-link on every type root), `d.vql.member` (the union
members, in order), `d.vql.arg` (a generic's arguments, each a type root), `d.vql.refine` (the
`Cell { ... }` shape), `d.vql.optional` (a member linked to itself is `?`), `d.vql.type` (a field's
type root), `d.vql.default` (a typed scalar cell) and `d.vql.alias` (the name of a captured
variable). A default is exactly one of the last two, so a string literal and a variable name cannot
be mistaken for one another. A member's `d.vql.kind` is `basic`, `contextual`, `generic`, `shape` or
`nested`; a basic member's own text is the type's spelling and is compared whole, as every dimension
name is. `ContractMatcher` still takes the `TypeExpr` AST: the VM reads the tree into one (bounded
by node count and nesting, both refused by name), so the matching rules were not rewritten and a
type read back is the type written (tested over every kind of type, and by matching both).

**Text is not a contract.** The reader requires the marker on every type root. A cell whose text
spells a type (`Int`, `Cell { +d.title: String }`), or the members of a real contract copied onto an
unmarked cell, is refused. The retired `VQL_CONTRACT/4` text is recognised only to be named in the
refusal.

**Format decision: bump the ops format, 7 to 8.** The node layout did not change, but a version 7
segment holds contracts as VQL source text and descriptors as text-tagged records that this build
does not read; the project's own precedent for exactly this (versions 4 to 7 each changed what a
Structure operation's cells mean, not the node) is to bump and refuse by number, and AGENTS.md says
not to carry a reader for the old shape. The tags carried a version in their text (`/3`, `/2`); that
version is now the ops format's, so no text carries one. Every `ops.nodes` header in
`tests/samples/` was regenerated in this commit (`create-sample-xanadocs.sh`,
`create-floating-image-sample.sh`). `xudu-dump --section=ops` over all 18 fixtures is byte-identical
before and after (none holds a contract, frame or closure; the dumps were taken with the same tool
before and after regenerating), and `--section=header` shows `format=8`. A version 7 segment is
refused naming both numbers (`aVersionSevenSegmentIsRefusedNamingBothVersions`). A bare old record
met in a loaded arena is refused by name too: `VORTEX_FRAME/2` ("the retired text-tagged form"), a
closure descriptor kind `VORTEX_CLOSURE_DESCRIPTOR/3` or a role `name.formal:payload` ("unknown
record role"), a `VQL_CONTRACT/4` operand.

**Coordination with G9 part 2 (not implemented).** Part 2 would persist an absent slot value as a
valueless cell plus a `d.absent` link on the slot cell. None of these trees holds a slot's value:
frame records name slots by reference (`OpHandle`), port kinds are cells on a different edge, and a
contract's defaults are scalar cells that cannot be absent (`ScalarLiteral` has no absent form). So
absence lands on the slot cell, which is the thing a frame record points at, and no record or tree
changes shape; part 2 is a change to `promote`'s kind switch and `VortexCore::render` only. The one
thing to watch is that the reader of `d.vortex.port-kind` and the future `d.absent` reader are on
different dimensions and different cells, so neither sees the other's link.

**Left as it was.** The runtime-object probe text `<runtime-object>`, `VORTEX_CLOSURE_VALUE/1` and
`VORTEX_BINDINGS/1` tags, and the plain role words of closure records (`count.min-formals`,
`input.capture`, ...) are not composite and not in this card. `vortex/` still includes other `vql/`
headers (`vortex_host.hpp`: `compiler`, `execution`, `vql_engine`; `held_closure`, `program_export`,
`vortex_apply_shape`, `vortex_shape_project`, `vortex_streams`: `path_cells`, `shape_*`,
`view_cells`; `vortex_vm.cpp`: `shape_holds`; `vortex_contracts.cpp`: `contracts.hpp`, the matcher;
`mesh_evaluator.cpp`: `vql/lexer.hpp`, by design, for source that arrives over the mesh wire). None
is a parser on the contract path; moving the matcher below the parser-free line would be its own
card.

**Tests.** `vql_contract_cells_test`: `EveryKindOfTypeReadsBackAsItself` (twenty contracts, every
basic type, union, optional, generic, parenthesised, shape, refinement, context field, every default
kind), `TheTreeMatchesAsTheTypeDoes`, `TextThatSpellsAContractIsNotOne`,
`ACellWithTheShapeButNoMarkerIsNotAContract`, depth and size bounds, a hand-made cycle,
`UnencodableTypesAreRefusedWhenMade`, and `VortexIncludesNoVqlParser` (scans `vortex/`).
`vortex_descriptor_cells_test`: frame and closure descriptors are cells, a reserved frame reads only
once finalized, the retired texts are refused, `ContractsRunFromTheirTreesAfterReload` (export,
reload, run). The existing `vortex_closure_export_test` and `vortex_frame_export_test` round-trip
frames and closures with a formal name through promote, reload and resume. The atomicity and stream
contract tests build their operands from trees; their fuel figures are the tree's measured read work
where they were the descriptor's byte count.

### H11: VQL's signed dimension is grammar, not a string

Front end only (`apps/common/xanadu/vql/`: parser, compiler, tests). No change to the VM, core,
`ArenaManifold`, Vlog, the store or the ops format. Closes finding F12.

**What was found.** The parser already produced `SignedDimensionStep` for `link(+d.x, ...)`, and
every test and design example already used it. Two string forms survived underneath: `link`'s first
argument, when a string literal, was split on its first character into a direction and a name
(`compile_selector.cpp`), and a `PathMorphism`'s subject (`$p/+d.comment => [...]`) was the parsed
step re-packed by `parser.cpp` into the string `"+d.comment"` that `compile_path_morphism.cpp` split
again. The second was the real one: nothing a user wrote, a parser-to-compiler string round trip.

**What changed**

| was                                                               | now                                                                                                                 |
| ----------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------- |
| `link("-x", t)` accepted; a string's first character was the sign | refused (`Malformed`) with a message naming `link(+d.name, target)`; no shim                                        |
| `link`'s first argument not a path silently left the name empty   | refused: it must be one signed dimension, plain `d.name`, no `$var`, `~`, `::placement`, `%` creation or predicates |
| `link(+edge, t)` minted a dimension called `edge`                 | refused: a dimension is spelled `d.name`                                                                            |
| `PathMorphism::subject` held `"+d.x"` as a `ScalarLiteral`        | `PathMorphism::dimension`, an `optional<SignedDimensionStep>`; absent means `d.content`                             |
| a modifier on the step before `=>` was dropped by the re-packing  | refused by the compiler (`+d.x%"a" => ...`, `~d.x =>`, `$lens =>`)                                                  |

**Decisions**

- **Bare `link(d.x, t)` is the positive direction.** A bare dimension step is `POS` everywhere else
  in VQL (`SignedDimensionStep::direction` defaults to `POS`, the parser's unsigned branch), so link
  agrees with a bare `/d.x` rather than getting a rule of its own.
- **An unminted `d.name` is not an error.** Every VQL step resolves a dimension by
  `findOrMintDimension`, and a first `link` into a new dimension is how a rank begins; refusing it
  would make `link` the one verb that could not start one. "Unknown" therefore means *not a
  dimension name* (no `d.` prefix, empty, a `$` variable): those are compile errors.
- **Hyphens.** The lexer takes `-` inside an identifier (`d.pin-cur-sor`), so the sign is only the
  token in front of the name; `link(-d.pin-cur-sor, t)` is the negative direction of that dimension.
- `VQLCompiler::resolveDimension` already returns the dimension's cell (`DimRef`); the compiler
  keeps passing it to the `Link` opcode with a `+1`/`-1` constant, as before.

**Other front ends.** Not converted; listed as follow-up candidates in the card report: VPL and
vicon/vlace were checked for the same pattern (see the report).

**Tests.** `vql_semantics_repair_test`: `LinkTakesASignedDimensionInEitherDirection`,
`BareLinkDimensionIsThePositiveDirection`, `LinkDimensionNameMayContainHyphens`,
`LinkStringDimensionIsRefusedNamingTheSyntax`, `LinkRefusesAnArgumentThatIsNotARealDimension`. The
existing path-morphism tests (`vql_path_morphism_vm_regression_test`, `vql_perspective_test`,
`vql_hooks_test`) cover the morphism subject through the parser.

### FC: `modalGlobalCommands` as cells

Front end only (`apps/common/xanadu/system_docs.*`, the keymap loader). No change to the VM, the
store, `ArenaManifold`, `CompactOpNode` or any on-disk format. This is owner-approved follow-up 1
from 2026-12-11, the H5 leftover.

**What changed**

| was                                                                                                | now                                                                                                                   |
| -------------------------------------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------- |
| `input.modalGlobalCommands` had one string value; `KeymapConfig::fromStore` split it on whitespace | the setting's `d.args` rank holds one allowed command per cell; the loader assigns `s.args` and never reads the value |
| the default was the value `"std:xuzz/quit"`                                                        | the default is one `d.args` cell, `std:xuzz/quit`; the setting's value is an empty string                             |
| an empty string value disabled modal globals                                                       | an empty `d.args` rank disables them; a whitespace-containing cell is one command, not several                        |

**Why `d.args`.** It is already the system model's ordered, cell-valued rank for information that
belongs to a setting but is not its scalar value. H5 uses it for a binding's call arguments. A
command list has the same shape, and putting it there avoids changing the fixed-shape value schema
or the ops format. `SettingEntry::args` is the one read path for both.

The setting's value is deliberately inert for this name. A store that still has the old
whitespace-separated value gets no commands from it; none of the old separators is interpreted. The
current default writes no command text in `d.values`, so a fresh keymap shows the representation in
the model rather than only in the loader.

**Tests.** `SystemDocsTest.ModalCommandsAreKeymapDataAndNotBindings` (the default is an args cell
and not a binding), `ModalCommandsAreOneCellEachAndEmptyRankDisables` (a command containing spaces
is one cell; a setting value that spells the old list is ignored; an empty rank disables), and the
existing keymap default/shape tests, with the chord-uniqueness check skipping this non-binding
setting.
### FD: module symbols and VM fragment records off `d.vars`; re-genesis checks the shape

Core (`apps/common/xanadu/vortex/`, `apps/common/xanadu/vagent/`). No change to
`CompactOpNode`, `store.tables`, the ops format or the store's on-disk shape. Owner follow-ups 6 and
7 from 2026-12-11. This is the last piece of the overload V1c's R3 named: `d.vars` is the Vlog
variable rank and the cursor's name-keyed binding channel, not a general record rank.

**What changed**

| was                                                                                                                              | now                                                                                                                                                                                                                                  |
| -------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| an exported module symbol hung on the module's `+d.vars`; `VortexStdLib::resolve`, `symbolsInModule`, `importModuleFromStore`, the logic relations' `symbolEntries`, and vagent's declaration, metadata and genesis walks all read that rank | `d.symbols`: `VortexCore::exportSymbol` writes the module's symbol rank there and every reader walks it. `d.vars` keeps Vlog variables and cursor bindings. `importModuleFromStore` recognises a module by a `+d.symbols` rank, as it already did by `+d.stdlib` |
| a fragment descriptor's `produced`, `result`, `pure`, `closed`, `arity` and per-parameter type records were keyed by text on `+d.vars` | each field has its own dimension on the descriptor: `d.fragment-result`, `d.fragment-produced`, `d.fragment-pure`, `d.fragment-closed`, `d.fragment-arity`, `d.fragment-param`. A parameter record carries its name on `+d.name`; every record's value is on `+d.values`. The dimension says what the field is, so no key is read back |
| the program-image record's `floor` and `ops` records were keyed by text on `+d.vars`                                              | `d.image-floor` and `d.image-ops` on the image record; `VortexVM::registerProgramImage` reads the op enumeration through `d.image-ops`                                                                                              |
| vagent's lineage shape version was 3                                                                                             | version 4: an old store's symbol and fragment records have the old shape, and the matchers do not read them. The version is written at lowering and refused by number, as before                                                     |
| `checkLineageShape` ran on the first-genesis/resume path only                                                                     | `regenesisCycle` checks it too, before it promotes or files anything. The no-core overload resolves `d.record-key`, `d.values` and `d.owner` read-only, so the check itself mints nothing                                             |

**Why dimensions, not role cells.** H6 and H9 use one dimension per role when a dimension gives the
subject one outbound slot. A descriptor's fields are exactly that shape: the descriptor is one
subject, and each field has one record. A shared role cell would need a reference cell per field and
an anchor to live on, as H6 already found for patch verbs. `d.symbols` is the same choice at the
module: the symbol is a member of one rank, and the rank's name is its role.

**What stays on `d.vars`.** Cursor arguments and locals (`#BIND`/`#RESOLVE`, `runFragment`), Vlog
variables, and the vagent keyed records that were deliberately moved to `d.record-key` by V1c are
unaffected. A parameter cell on the descriptor's `+d.grab` signature chain is still the executable
signature; `d.fragment-param` is its type-record twin, with the name on `+d.name`.

**Genesis and fixtures.** The nine new system dimensions are minted by `VortexCore::initGenesis`
and filed in `kGenesisDimensionNames`, so they exist in every context and `dimensionVocabulary`
files them. That changes the genesis cell count, so
`tests/samples/vortex/group_opcode_transcript.txt` is regenerated; only `cells=` and the hashes
move. No fixture under `tests/samples/xudu` changes: no `CompactOpNode` or ops format changed.

**Tests.** `vagent_fragment_test` (descriptor fields and the image record by dimension), the
run-call reference tests (the VM's descriptor reader), `vagent_decls_test`, `vagent_meta_test`,
`vagent_mutation_test`, `vagent_genesis_test` and `vagent_lineage_test` moved to the new shapes.
`vagent_lineage_test` adds `RegenesisChecksTheLineageShapeBeforePromoting` (missing and old
versions, with the lineage store's operation count unchanged across the refusal) and the
regenesis fixtures write the current shape before cycling. `vql_compiler_test`,
`vpl_compiler_test`, `cell_text_h5_test` and `VortexGroupJournalTest` cover the other readers.
### FA: one canonical `resolveDimension`; Vlog and SystemDimensions require dimensions

Core (`apps/common/xanadu/vortex/vortex_core.*`, `zigzag/vlog.*`, `multi_store.*`, `vql/`, `vpl/`).
No change to `CompactOpNode`, the store or any on-disk format. Owner follow-ups 4 and 5 from
2026-12-11.

**What changed**

| was                                                                                                       | now                                                                                                                                                                                                                                  |
| --------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| VQL, VPL and `MultiStoreCoordinator` each carried the same `if (name == "d.…")` table, then fell through to `findOrMintDimension` | `VortexCore::resolveDimension` is the one canonical resolver: one table of system-coordinate members, then the `d.dims` rank's `findOrMintDimension` fallback. The three front-end copies delegate to it. |
| VPL's `Executor::resolveDimension` constructed a throwaway `VPLCompiler` to answer a name                 | it calls `core_.resolveDimension` directly; the VPL compiler wrapper is only for compile-time callers.                                                                                                                              |
| `Vlog` had `clone`, `grab`, `step`, `vars` default-initialised to `noCell`, so an omitted argument was a silent rank absence | `Vlog` has a constructor taking the arena and all seven dimensions. The four required ones cannot be omitted, and `name`, `open`, `varName` are explicit `std::optional<DimRef>` arguments; `noCell` is refused. |
| `SystemDimensions` was an aggregate of `DimRef{noCell}` fields, so it existed in a partially zeroed state during genesis | `SystemDimensions` has a required-argument constructor (all 30 coordinates plus the optional runtime-object claim) and rejects `noCell`. `VortexCore` mints into locals and `emplace`s the complete record at the end of `initGenesis`; its `dims()` accessor is never partially initialised. |

**Why the `std::optional` on `dims_`.** The required-coordinate constructor cannot be called until
the end of genesis, and the no-sentinel rule forbids a dummy default value. The optional holds the
construction gap: during genesis the core uses local coordinates, and every public reader runs
after `emplace`.

**One table, not three.** The fixed members are resolved by a pointer-to-member table in
`VortexCore::resolveDimension`; `findOrMintDimension` remains the lower-level operation that walks
or extends the `d.dims` rank. Generic lens names such as `d.contains`, `d.mime` and newly minted
query names need no entry in the fixed table: they all reach that same rank through one function.
VAgent keeps its separate mark-aware resolver because its rule is different (it refuses to mint
under a live mark), not because it is another copy of the system-name table.

**Tests.** `VortexCoreTest.EveryFrontEndResolvesTheSameDimensionCells` (VQL, VPL, multi-store and
the core all answer the same cell for system and custom names), `SystemDimensionsRequiresEveryCoordinate`
(a complete construction and a `noCell` refusal), `SystemGenesisMintsAllDimensionsOffHome` (all
required coordinates), and `VlogTest.constructionRequiresRealDimensions` (all dimensions,
explicitly absent optionals, and `noCell` refusals). The existing Vlog aggregate test constructions
now pass their dimensions explicitly.
### L1: shared cell vocabularies and shape logic in `vortex/`; mesh off the VQL lexer; G9's two weak points

Core (owner follow-up 8 from 2026-12-11, run alone last). No change to `CompactOpNode`,
`store.tables` or the ops format (still 8). The cell vocabularies and shape logic every front end
shares now live in the lowest shared layer, in namespace `zigzag::vortex`.

**Moved files**

| was in `vql/` | now in `vortex/` | what it holds |
| --- | --- | --- |
| `shape_limits.hpp` | `shape_limits.hpp` | `ShapeLimits` and the four defaults |
| `view_cells.{hpp,cpp}` | `view_cells.{hpp,cpp}` | view/shape marker and rule dimension vocabulary, `ViewDimensions`, marker and witness readers |
| `shape_cells.{hpp,cpp}` | `shape_cells.{hpp,cpp}` | `ShapeDimensions`, rule targets, nested shapes, witnesses |
| `shape_rules.{hpp,cpp}` | `shape_rules.{hpp,cpp}` | rule reading and mask folds |
| `shape_holds.{hpp,cpp}` | `shape_holds.{hpp,cpp}` | `shapeHolds`, the cell-level shape test |
| `shape_apply.{hpp,cpp}` | `shape_apply.{hpp,cpp}` | `ShapeApplyPlan`, `planShapeApply`, assignment/mask planning |
| `shape_project.{hpp,cpp}` | `shape_project.{hpp,cpp}` | `planShapeProject` |
| `path_cells.{hpp,cpp}` | `path_cells.{hpp,cpp}` | `PathDimensions`, `PathStepSpec`, mint/read/walk of path cells |

`vortex_vm.cpp`, `vortex_apply_shape.cpp`, `vortex_shape_project.cpp`, `program_export.cpp`,
`held_closure.cpp`, `vortex_streams.cpp`, `vql/`, VPL and the tests all include the one set from
`vortex/`. VQL's `compiler.hpp` carries `using` declarations for the names it reads unqualified; there
is no second table.

**The syntax half stayed in VQL.** `path_cells.cpp` used the VQL AST to classify a rootless path,
which the shared layer must not include. That part is now `vql/path_syntax.{hpp,cpp}`
(`classifyFunctorPath`, `classifyFunctorSteps`), and `RangeClamp`, the one AST type the cell
vocabulary holds, moved to `vortex/range_clamp.hpp`; `vql/ast.hpp` aliases it, so a `PathStepSpec` and
a parsed step name the same clamp type. `path_cells.cpp` keeps minting, reading and walking cells and
has no AST include.

**Mesh evaluator off the VQL lexer.** The token/nesting preflight was a template in
`mesh_evaluator.cpp` instantiated on `vql::Lexer`. It is now `checkTokenBudget` in
`apps/common/xanadu/source_budget.hpp`, and the VQL instantiation is `vql::checkSourceSyntax` in
`vql/vql_engine.cpp`, beside the lexer it uses. `mesh_evaluator.cpp` includes neither `vql/lexer.hpp`
nor `vql::Lexer`; its `Frontend::Vquery` case calls the front end's check. The H10 guard
(`VortexIncludesNoVqlParser`) now scans `mesh_evaluator.cpp` too.

**G9 weak points**

- *A store with no `d.dims` rank.* `promote` used to fall back to a bare cell named `d.absent` when
  the destination had no dimension rank: not a dimension of that store, and invisible to a rank
  minted later. It now establishes the rank first. With no home it calls `sliceGenesis`; with a home
  but no `d.dims` (the store's first cell, by R5) it mints the `d.dims` cell and its self-link, then
  files `d.absent` on the rank with `makeDimension`. The bare-cell fallback is gone. A result store
  therefore carries real `d.dims` rank edges, so `mesh_value.cpp`'s `importValue` now links only
  edges whose dimension it imported, mirroring the `d.dims` skip its collection walk already had;
  otherwise a received result's rank edge was a `local.at(d.dims)` failure.
- *A proxied absent cell read as empty.* `ArenaManifold::holdsAbsent` asked the proxy with the local
  arena's `d.absent`, which is a different cell from the owning manifold's, so a stored absent cell
  fell through to `textOf` and read as `""`. It now resolves the proxy's owning manifold and checks
  that cell's kind, empty content and self-link along the owner's own `d.absent`; `render` returns
  `Absent` for the proxy.

**Tests.** `VortexShapeVocabularyTest` (the canonical names and limits, one set of dimension cells
across the view/shape/path vocabularies, path mint/read and shape marker/witness in the shared
layer, and `RangeClamp` being one type), `MeshEvaluatorTest.VquerySourceBudgetRunsThroughTheFrontend`
and `TheEvaluatorDoesNotIncludeTheVqlLexer`, `VortexAbsentPersistTest.
PromoteIntoAStoreWithNoDimensionRankFilesAbsent` and `AnAbsentCellReadThroughAProxyIsAbsent`, and
the H10 include guard now covering the mesh evaluator. Existing VQL, VPL, vprolog, vagent and vortex
suites compile against the moved headers unchanged in behaviour.