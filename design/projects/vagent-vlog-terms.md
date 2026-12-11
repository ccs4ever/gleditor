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
  positional only, as `noCell` used to. `clone`, `grab`, `step` and `vars` are not converted: every
  Vlog needs them, so an optional would only add an unreachable branch to each rank walk. Their
  `{noCell}` default is left for a follow-up if the owner wants a constructor that refuses them.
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
(`RecordKeyIsNotAVariable`). Still on `d.vars`: module symbols, and the fragment-descriptor records
(`produced`, `result`, the image record's `ops`) that the VM's `fragment.cpp` writes; moving those is
a VM change and none of them is reachable from a pattern.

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

