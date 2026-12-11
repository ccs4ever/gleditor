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
