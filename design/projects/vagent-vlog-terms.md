# Vagent on Vlog terms

This project retires vagent's own term walks in favour of one term format, owned by Vlog, the lowest
layer that needs it. It follows the read-only investigation in
`.logs/w1/v1-investigation.md` (every vagent walk site, its needs, adopt versus extend) and the
owner rulings recorded as "V1 approved" and "V1a-V1e approved": one format in Vlog, vagent adopts it,
and Vlog gains what is general. Belief metadata (revision, retraction, source) stays as cells on
separate dimensions beside the term. Rulings carried here: O1 (open records have no rest variables
for now), O2 (retracting or revising a belief keeps the old belief), O3 (old agent stores are
refused by a lineage-shape version cell), R3 (`varsRecord` keys off the `d.vars` rank) and R4
(`argValuesOf` non-last text arguments).

## Cards

| card | scope                                                                                                            |
| ---- | ---------------------------------------------------------------------------------------------------------------- |
| V1a  | Vlog: named arguments, open terms, `FieldMismatch`, `variablesOf`, `d.var-name`                                  |
| V1b  | VM `Find` and `FieldSet` read the Vlog term shape, so there is one shape                                         |
| V1c  | vagent marshal emits the Vlog shape; `d.marshal` deleted; patterns on `d.var-name`; R3 and R4                    |
| V1d  | vagent replaces `unifyCollect`, `termUnifies`, `beliefTermEquals` and `varOrder` with `Vlog::unify`/`variablesOf` |
| V1e  | belief retraction and revision keep the old belief as cells (O2); lineage-shape version cell (O3)                |

## V1a: Vlog named arguments and open terms

**Done in** `apps/common/xanadu/zigzag/vlog.{hpp,cpp}`; the rules are specified in
[`vlog-logic-extension.md`](../vlog-logic-extension.md) §4.5.

- **Named arguments (B1).** An argument cell carries a `+d.name` link to its field. Term shape is
  unchanged. All-named terms match by name in any order; all-positional terms are untouched; a mixed
  term matches the positional arguments by position and the named ones by name. Duplicate names are
  refused (`TermRefusal::DuplicateField` from `makeRecord`, `FieldMismatch` from `unify` for a term
  built by hand).
- **Open terms (B2).** A root on the `d.open` rank is open. Closed against closed: equal name sets.
  Open against closed: every open name present on the closed side, extras ignored. Open against
  open: the names both carry unify, the rest are ignored. No rest variables (O1). A missing field
  fails the match, and `Absent` never reaches the unifier.
- **`UnifyFailure::FieldMismatch`** names the failure; the name check runs before any binding.
- **`Vlog::variablesOf` (B4)**: unbound variables in first-appearance order, each once.
- **`d.var-name` (B5)**: a variable's display name. vprolog's one use of `d.name` for variables is
  now `Vlog::nameVar`, and the readers in `VortexStdLib::renderTerm`, `makeVar` and the logic query
  solution names were moved with it. vagent's `d.pattern-name` is untouched; V1c retires it.
- **Seams left for later cards.** `Vlog` gained `name`, `open` and `varName` dimensions that default
  to `noCell`, which keeps a caller that has not set them positional. The VM's own `Vlog`
  constructions still leave them unset, so the Unify opcode is positional until V1b gives them the
  dimensions.
- **No operation, ops-format or opcode change.** Everything is cells and links in the arena.

## V1b: the VM builds and reads Vlog terms of one shape

V1a left the VM's own Vlog constructions positional-only, because the bulk `vortex/` edit was denied
by the auto-mode check. V1b (owner-approved, see `.logs/w1/owner-rulings.md`) finishes it.

- **Genesis.** `SystemDimensions` gains `open` and `varName`, minted after `d.absent` as `d.open` and
  `d.var-name`, and both are in `kGenesisDimensionNames` (`vagent/lineage.hpp`), the table that
  filed `d.absent` in G9 part 2. `VortexCore::vlog()` is the one place a Vlog is assembled from the
  core, with every dimension, so the Unify, IsVar, MakeVar, MakeTerm and Deref opcodes, the stdlib
  (`makeVar`, `makeTerm`, `isVar`, `deref`, `unify`, `argumentsOf`, `renderTerm`), the logic
  compiler's `SolutionDriver` and the vprolog compiler all see named and open terms. The by-name
  `findDimension("d.var-name")` lookups are gone.
- **No sentinels.** `Vlog::name`, `open` and `varName` are `std::optional<DimRef>`; unset means
  positional only, as `noCell` used to. `clone`, `grab`, `step` and `vars` are not optional: every
  Vlog needs them. FA's constructor requires all seven dimension arguments (three of them as
  explicit optionals), rejects a `noCell` in any position, and `SystemDimensions` likewise has a
  constructor that requires every system coordinate; neither has a default-construction path.
- **Find and FieldSet.** `Vlog::fieldOf(term, name)` is the one definition of "the argument filling
  field X" (`argumentsOf` filtered by `fieldNameOf`), and `VortexVM::fieldMemberOf` uses it. A term
  with no `+d.grab` arguments is still read as vagent marshals it today, fields chained directly on
  `+d.step`, label by `fieldNameOf`; V1c deletes that fallback when marshal emits the Vlog shape.
  Missing member: `Absent`. Member holding false: `false`.
- **Users of Find and FieldSet.** Only vagent's compiler emits them (`findOp`, the owner-relative
  field write); VQL, VPL, vlace, vicon, vprolog and the vagent adapter emit neither (VQL's
  `#FIND_*` are labels on unrelated ops; vlace's `find` is a type-table entry). Their behaviour is
  unchanged.

## V1c: vagent writes and reads Vlog terms

Owner-approved with R3, R4 and O3 folded in. The one Vlog change is deleting V1b's flat-shape
fallback in `VortexVM::fieldMemberOf`; Vlog itself is untouched and no operations format changed.

**Shape before.** A vagent term was a cell whose content was the functor, with its arguments chained
straight on `+d.step` off that cell. A record labelled each argument on `+d.name`, and a nested
compound was told from a sibling by a `+d.marshal` mark, because a nested term's own arguments
spliced into the enclosing rank as apparent siblings. Pattern variables were named on
`d.pattern-name`, and vagent's keyed records (`varsRecord`) sat on the `d.vars` rank beside module
symbols and Vlog variables.

**Shape after.** Vlog's: the functor, the first argument on `+d.grab`, the rest on `+d.step` from the
first, a record's argument labelled on `+d.name` through `Vlog::makeRecord`. Nesting needs no mark,
`d.marshal` is gone, and a variable's display name is Vlog's `d.var-name` (`nameVar`/`nameOfVar`).
`term_args.hpp` is vagent's one way in: `TermBuilder` and `marshalFields` write, `termArgs`,
`termField` and `isCompound` read, `appendField` adds a labelled field to a cell that already exists
(agents, behavior instances, skill frames), so `Find` and `FieldSet` reach it through
`Vlog::fieldOf`.

**Producers moved.** `marshal.hpp` (`termOf`), `decls.cpp` (call, goal-call, capacity, ask and event
payloads), the wire read and the `EffectFailed` and `stageSend` payloads in `adapter.cpp`, the
percept and outcome payload builders and `injectPercept` in `executor.cpp`, the pending-belief
record and the adopt arguments in `meta.cpp`. `replyField` and `perceptField` are deleted.
`parsePercept` now refuses a duplicate field name, as `makeRecord` does. The wire codec stays
scalars only: a field that is compound, unlabelled or a reference is refused as `Unmarshalable`.

**Readers.** `VortexVM::fieldMemberOf` is `Vlog::fieldOf` then `deref`, nothing else. A holdsBelief
container used `+d.grab` as its membership rank, which a term's own first argument now shares, so
its patterns ride `+d.step` instead (the maintain tests caught it).

**Marked for V1d.** `unifyCollect`, `beliefTermEquals` and `varOrder` in `meta.cpp` are adapted only
to read the new shape and carry a "retired in V1d" comment. They compare field labels, so `P{a:1}`
and `P{b:1}` are different facts already (tested); record argument order is still significant until
`Vlog::unify` replaces them.

**R3.** vagent's keyed records moved to their own dimension, `d.record-key`
(`kRecordKeyDimName`, `recordKeyDim`), and the dimension is in the lineage name table. A record key
is no longer on `d.vars`, so `PatternVars::isVar` (rank membership) cannot take it for a variable
(`RecordKeyIsNotAVariable`). Module symbols and the VM's fragment-descriptor records (`produced`,
`result`, the image record's `ops`) were still on `d.vars` at this point; FD, below, moves them to
`d.symbols` and their own field dimensions.

**R4.** Confirmed first, against the old code: `argValuesOf` called an argument compound when
`rankAfter(arg, step)` was non-empty, which is true of every non-last sibling in a flat chain, so a
non-last text argument was passed as a reference and `where a == "x"` read false
(`AdoptBindsNonLastTextArgsAsText` failed before the fix, passes after). It now asks
`isCompound`, which looks at the argument's own arguments.

**O3.** `$lineageShape` is a record on the agent cell (`kLineageShapeVersion` = 2), written at
lowering and checked first in `runGenesis` by `checkLineageShape`, which reads without minting. A
missing or older version is refused with `LineageShapeRefusal`, naming the version found and the one
supported. Shape 1 was the flat shape above, with no version.
Tests: `StoreWithoutLineageShapeVersionIsRefused`, `StoreOfAnOlderLineageShapeIsRefusedNamingBoth`.

**Tests.** Added: nested facts marshal and match, different field names are different facts, a
record survives re-genesis, percept duplicate-field refusal and round trip, R3, R4, O3. Updated:
fixtures that hand-built the flat shape or `d.vars` keyed records now use `makeTerm`, `TermBuilder`
and `recordKeyDim`; `FindAndFieldSetStillReadTheFlatStepShape` became
`AFlatStepChainIsNoLongerReadAsFields`, since the fallback it pinned is deleted.

## V1d: Vlog::unify is the only unifier

Owner-approved. vagent only: Vlog and the VM are untouched, no operations format changed, and
retraction stays destructive (V1e is the next card).

**Retired.** `unifyCollect`, `termUnifies`, `beliefTermEquals`, `termEquals` and the `varOrder`
lambda are gone. Three `MetaRuntime` functions replace them, each over `Vlog::unify` under an
`ArenaManifold` mark that is always released:

| function         | what it is for                                                                        |
| ---------------- | ------------------------------------------------------------------------------------- |
| `termMatches`    | the yes/no question: `believes`, `forget`, the belief `await`, the event wake       |
| `match`          | the capturing form: named variables in first-appearance order, or no match            |
| `matchInto`      | `match` merged into an environment, where a name already bound is a constraint        |

**Sites.** `stageBeliefTriggers` and `factValue` (meta.cpp), and in executor.cpp the belief-form
`await`, the event wake, the `holds`/`maintain` solver, `forget`, `revise`, `tell` and `untell`.
`revise` still clears the bank and `forget` still unlinks: V1e changes that.

**Captures.** `match` takes `Vlog::variablesOf(pattern)` before unifying (it reports only what is
still unbound) and reads each name's value off `deref`. `variablesOf` gives first-appearance order, a
repeated name once, so the order is the one `varOrder` produced and the one the handler's params are
laid out in. A wildcard captures nothing. A variable left unbound captures nothing either, and a
field the fact lacks fails the match first, so a capture is never `Absent`. A compound subterm is
captured as `CellReference` to the term itself, where `factValue` used to return its functor text;
the pending record's `bindingCell` mints a reference cell for it.

**Open patterns.** Where a pattern names only some fields it is marked open (`Vlog::markOpen`), and
so matches a record with extra fields. A record in a pattern is marked at marshal time
(`marshalPatternExpr`), which covers `holds` and handler patterns, and an `await` term is now
marshalled as a pattern for the same reason (`await seen(Loc{x: 9})` waits on `x` only; the grammar
takes a term, `name(...)`, so the root is positional and only records inside it are open). Positional
terms stay closed, so arity still counts. Owner ruling O1 holds: there
are no rest variables. A pattern naming a field the fact lacks does not match, open or closed.

**Field order** no longer matters: named arguments unify by name, so `P{a:1, b:2}` and
`P{b:2, a:1}` are the same fact; `P{a:1}` and `P{b:1}` are still different ones.

**Behaviour changes, intended.** A typed `4` no longer equals the text `"4"` (Vlog compares kind and
bits), so the fixtures that minted `price("oil", "4")` and `level("9")` as text cells to compare
with a typed literal now mint typed cells, as `believe` does. A capture
seeded into an environment by an adopted argument compares a compound capture by cell identity.

**The guard.** `tests/xuzz/vagent_unifier_guard_test.cpp` scans `apps/common/xanadu/vagent/` with
comments stripped: no retired walker name; `.unify(` only in `meta.cpp` (twice) and `marshal.hpp`
(once, sharing a repeated variable name); `termArgs(`, `argumentsOf(` and `fieldNameOf(` only at
the listed reader sites and counts; no `std::function<bool|void(CellRef, CellRef)>` two-cell walker.
Comparing two cells' names, or reading one term's arguments to build a value, is not a unifier and is
not flagged. A new reader site is a deliberate edit of the table in the test.

**Tests.** Added: field order irrelevant, open pattern matches a superset and captures, a missing
field fails (open and closed), nested fact matches and captures its subterm as a term, a failed
match leaves nothing bound and no mark outstanding, capture order equals `varOrder`'s, typed versus
text, and an executor test where an `await` naming one field of a nested record is satisfied by a fuller
fact with its fields in another order and not by one with another value.


## V1e: retraction and revision keep the old belief

Owner-approved, ruling O2: retracting or revising a belief keeps the old belief; plan for the worst
case of update frequency; consider a history dimension so bank scans never see retracted ones.
vagent only: Vlog, the VM and the operations format are untouched.

**What was there.** A belief is `agent -d.belief-> bank -d.clause-> clause -d.grab-> term`
(`MetaRuntime::believe`, `meta.cpp`). `forget` called `unlinkRank(clause, d.clause)` and the host
`revise` verb did the same to every clause on the bank before asserting (`executor.cpp`, the
`HostVerb::Revise` arm), so a retracted belief was reachable from nothing and never promoted. The
meta-level `revise` was `forget` then `believe`, and the host verb fired no `on -p` for what it
cleared. `unlinkRank` is retired from every one of those sites: `forget`, `revise`, `untell` and the host
`revise` verb.

**Design.** Retiring a clause moves it, it does not drop it.

| edge                                    | meaning                                                              |
| --------------------------------------- | -------------------------------------------------------------------- |
| `bank -d.belief-history-> clause`       | the retired clauses of the bank, most recently retired first         |
| `clause -d.belief-history-> clause`     | the chain: each retired clause names the one retired before it       |
| `clause -d.retracted-> scalar`          | the turn it was retired on, when the retiring caller had a turn      |
| `newClause -d.supersedes-> oldClause`   | what a revise replaced; walking it is that belief's own revision log |

- **The live rank is untouched in shape.** `beliefsOf` walks `bank -d.clause->` exactly as before, so
  `believes`, the belief `await`, `holds`/`maintain` and `stageBeliefTriggers` never see a retired
  clause. There is no filter and no flag to test: a retired clause is on another rank.
- **O(1) retire.** The history is prepended at the bank (unlink the bank's edge, link the new head
  to the old head, link the bank to the new head), never appended: `rankTail` walks the rank, so an
  append would make the Nth retraction cost N. Reading `d.belief-history` walks newest first, which
  is the order a reader wants.
- **Retired-at.** `believe` already records the turn a belief was learned on (`d.source` ->
  `turn`). The retirement turn is a scalar cell on its own dimension, `d.retracted`, written only
  when the caller has a turn (the host verbs `forget`, `revise` and `untell` do; a direct
  `MetaRuntime::forget(pred, term)` passes none and none is invented). It is a single value, so it
  is a bare scalar rather than a `d.source`-style keyed record. Who retracted is not recorded:
  `forget` has no peer, and `d.source` on the clause already names who asserted.
- **Supersession.** `revise(old, new)` links the new clause to the first clause it retired. The
  host's one-term `revise` retires the whole bank, so it links the most recently retired clause.
  A revise that retired nothing links nothing, so `d.supersedes` never points at an invention.
- **Dimension names** `d.belief-history`, `d.retracted` and `d.supersedes` are filed in
  `kAgentDimensionNames` (`lineage.hpp`), or a session mint would fork the fold's resolution into a
  twin (`lineage.hpp`, the comment above the table).
- **New API**: `beliefHistoryOf(predicate)`, `supersededBy(clause)`, `retractedAt(clause)`,
  `reviseBank(predicate, term, peer, turn)`; `forget` gained an optional turn.

### Trigger semantics

`on -p` fires **once for each live belief that leaves the live rank, at the moment it leaves**, by
whichever verb retired it, staged against the fact as it stood (`retireClause` stages before moving).

| action                                   | `on -p`                              | `on +p`           |
| ---------------------------------------- | ------------------------------------ | ----------------- |
| `forget p(x)`, `untell p(x)`             | once per live clause matching `p(x)` | no                |
| `revise p(y)` (host verb, one term)      | once per live clause on the bank     | once, for `p(y)`  |
| `MetaRuntime::revise(p, old, new)`       | once per live clause matching `old`  | once, for `new`   |
| `forget` matching nothing                | no                                   | no                |
| anything reading `d.belief-history`      | no (it is a read, nothing moves)     | no                |

The one change from before: the host `revise` verb cleared the bank by `unlinkRank` and fired no
`on -p` for the clauses it removed, while the meta-level `revise` did. That was an inconsistency,
not a rule, and one definition is simpler: a retirement fires, whoever does it. The existing
`BeliefRetractRunsTheMinusTrigger` is unchanged and still says what it said.

### Worst case: a belief revised every turn

A sensor reading revised once per turn is the case O2 names. Measured, not estimated (the tests
below print the numbers):

- **Live path: constant.** The live bank is one clause at any time, so `beliefsOf` returns one
  clause after 1 revise and after 1,000. `ARevisedEveryTurnBeliefKeepsTheLiveBankAtOneClause`
  asserts it, and asserts the cells one revise mints are the same for the 10th and the 1,000th.
- **Cells per revise: 9** (arena cells minted by one `revise`, the same at the 10th and the
  1,000th). The clause, the `d.source` record with its `peer` and `turn` keyed records and scalars
  and so on are what `believe` always minted; the retirement itself adds one cell, the
  `d.retracted` scalar, and four link writes (two when the history is empty).
- **Operations per revise: 23** (`ARevisePromotesTheSameOperationsEveryTime`: 50, 100 and 200
  revises promote 7,099, 8,249 and 10,549 operations over a fixed base, so 50 more revises cost
  1,150 operations and 100 more cost 2,300, exactly linear). This is append-only growth, linear in
  revisions, and unavoidable: each revision is a fact that happened. A 1,000-revise chain
  promotes without recursing (`RetiredBeliefsSurviveRegenesis`).
- **What it replaces.** Before, the retired clause was unreachable and promote never carried it, so
  the persisted growth was zero per revise. I did not measure that on the old build; it follows
  from promote's reachability rule, and it is exactly the loss O2 rules out.
- **At one revise per turn** the history grows by that many operations per turn per revised belief,
  for ever. It is never walked on the live path, so it costs storage and promote time (promote
  carries what is reachable from the agent, and the history is reachable), not matching time.

**Chosen: the history is a chain nothing on the live path touches, with no summary and no ceiling.**
Its price is the linear growth above, paid in the lineage store only.

### Alternatives refused

- **A flag on the clause (`d.retracted` filtered by `beliefsOf`)**. Every scan would walk every
  retired clause to skip it, so the live path would cost O(revisions). This is the shape the owner
  asked us to avoid ("bank scans never see retracted ones").
- **A per-belief summary or compaction policy with a system setting** (keep the last N, summarise
  the rest). It needs a tunable and a number, and the number is a ceiling a user has to work around:
  an agent that wants its full history must raise it and one that does not pays to keep it. It also
  rewrites what happened. Append-only already keeps the superseded operations in the store's
  hypertime, so a bound would only hide history from the live arena, not reclaim anything. No
  setting is added, so there is no `defaultSettingSpecs()` entry. If someone later needs a bound,
  it is a reader's view over this chain (stop walking after N), not a deletion.
- **Promotion only at turn boundaries.** Promote already runs at the settle; delaying it would
  not reduce what is minted, and would leave a revision a crash could lose.
- **A separate history bank cell per predicate.** One more cell per predicate to allocate and
  find, for a rank the bank cell already carries on its own dimension.
- **Appending to the history.** Costs a rank walk per retirement (see above).
- **Linking the history only through `d.supersedes`.** A plain `forget` has no successor, so a
  retracted belief that was never revised would hang off nothing and be lost: the bank needs its
  own rank.

### Lineage

Retired beliefs are reachable from their bank, which hangs off the agent, and `regenesisCycle`
promotes everything reachable from the agent root. **The history therefore survives genesis and
relearn, by decision**, not by accident: a history that vanished at the first checkpoint would make
O2 a promise kept only until the next restart. The `.vagent` source mints initial beliefs at genesis
through `believe` (`decls.cpp`), which writes no history, so source-minted beliefs start with none.

The persisted shape changes (three new dimensions, and a store of the old shape does not name them),
so `kLineageShapeVersion` became **3** (`records.hpp`). A store at 2 is refused by number
(`StoreOfAnOlderLineageShapeIsRefusedNamingBoth` takes version-1 programmatically;
`AStoreOfLineageShapeTwoIsRefused` pins the literal 2), by the check V1c added. FD later raised the
version to **4** and also put the check on the re-genesis path; see below.

A retirement made on a persisted belief also crosses the next fold: the clause leaves the live rank
and joins the history, and both reach the next arena (`ARetirementOnAPersistedBeliefReachesTheNextFold`).
That is the case `regenesisCycle`'s comment warns about (a removed base edge does not cross), and
the test is what shows it holds here; the mechanism was not traced further.

### Also closed here (V1d's two open items)

- **A seeded compound compares structurally.** `matchInto` compared a captured `CellValue` with
  `==`, which for a compound capture (a `CellReference`) is cell identity: an adopted argument
  holding `Inner(1)` and a fact holding another cell for the same term did not agree. `sameValue`
  now compares two references by identity and, failing that, by `termMatches` (`Vlog::unify` under
  a released mark). Test: `ASeededCompoundCaptureComparesByStructure`.
- **The open marking is load-bearing.** With the `markOpen` call at `marshal.hpp:157` replaced by a
  no-op and the tree rebuilt, `AwaitOnAFieldSubsetWakesOnAFullerFact` fails (the outbox holds 0
  answers where 1 was expected); with it restored the test passes. The change was reverted and is
  not in this commit.
## FD: the last two record classes off `d.vars`, and the re-genesis shape check

Owner follow-ups 6 and 7 (2026-12-11). The ops format and `CompactOpNode` are unchanged.

**Module symbols.** `d.symbols` is a system dimension minted by `VortexCore::initGenesis`. A
module's exported symbols hang there, not on the Vlog variable rank. `VortexCore::exportSymbol`,
`VortexStdLib::resolve`/`symbolsInModule`/`importModuleFromStore`, the logic relations' symbol
collector, and vagent's declaration, replay and metadata walks all use it. A module is still
recognised structurally, by its symbol rank or its place on `d.stdlib`, never by its spelling.

**VM fragment records.** A fragment descriptor's fields are dimensions on the descriptor, one
record per field, value on `+d.values`: `d.fragment-result`, `d.fragment-produced`,
`d.fragment-pure`, `d.fragment-closed`, `d.fragment-arity`, and the parameter-type records on
`d.fragment-param` (name on `+d.name`). The program-image record uses `d.image-floor` and
`d.image-ops`. VAgent's `registerProgramImage` (`genesis.cpp`) reads the op enumeration through
`d.image-ops`; the VM's fragment runner and `MetaRuntime` read result/produced/arity/purity through their
dimensions. No field key is read back, and none of these records is on `d.vars`.

**Why the lineage version moves to 4.** The cells are the persisted shape: an agent stored by the
old code has symbols on `d.vars` and field records with text keys, and the new readers must not
mistake that for the new shape. `kLineageShapeVersion` is **4**, so such a store is refused by
number and regenerated from source. The nine new dimensions join `kGenesisDimensionNames`; the
Vortex group transcript is regenerated for the higher genesis cell count, with only `cells=` and
hashes changing.

**Re-genesis.** `runGenesis` already checked the version before reading a received store.
`regenesisCycle`, the promote → file → fresh-context path, now checks the same version before it
promotes anything, using a read-only no-`VortexCore` overload: an old or unversioned agent root is
refused before its records can fold into the next lineage. The overload resolves dimensions by
name without minting, so the check has no side effect on an old store.

**Tests.** `RegenesisChecksTheLineageShapeBeforePromoting` covers a missing version and an old
version, and checks that the lineage store's operation count does not move across either refusal.
The existing regenesis fixtures write the current shape before cycling; the symbol and fragment
fixtures move to `d.symbols` and the field dimensions (`vagent_fragment_test`,
`run_call_reference_test`, `cell_text_h5_test`, the vagent suites, the VQL/VPL compiler tests, and
the regenerated `group_opcode_transcript.txt`).
