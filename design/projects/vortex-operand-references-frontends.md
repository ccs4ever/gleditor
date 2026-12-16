# Operand references: front-end cards

Stage 4 of [`vortex-operand-references.md`](vortex-operand-references.md) moves the VM and VAgent to
cell references: operand slots are reference cells, dimension operands are dimension cells, and a
cell travelling as a value is `CellValue`'s `CellReference` alternative, never the `Int64` that
happens to be its number. Cards 4a–4h cover the opcode table, the VM, the export relocation map and
VAgent. Each front end that also handles cells needs its own card, listed here. They start after 4g
and 4h have merged, so each one builds against the finished VM.

## Rules every card shares

The owner's rulings in the stage 4 plan apply to every card:

- References are cells, not integers.
- A cell handed to the VM, bound in a frame or returned to the host is a `CellReference`, and the
  emitter places it with `MakeReference`.
- An `Int64` is only ever data.
- There are no sentinels outside wire and on-disk IO. "No cell" is `std::optional` or
  `std::expected`.
- No front-end tables. A front end spells an opcode or dimension by reading the VM's table
  (`opcode_table.hpp`).
- Formats change shape: if a card changes a stored program's shape, it bumps the version,
  regenerates fixtures in the same commit and deletes the old reader.
- Any change to the core (VM, `ArenaManifold`, store) that stage 4 did not already approve needs its
  own owner approval. A card that reaches such a change stops and proposes it instead of making it.

Each card does the following, in this order:

1. **Survey.** Count, with file and line, every place the front end:
   - turns a `CellRef` into an `Int64`, or back;
   - reads `toInt` from a cell-valued operand;
   - passes a cell number through a host call;
   - prints a cell as a number. Classify each one as a cell or as data. Record the survey in the
     card's section of this document.
1. **Convert.** Make the cell sites emit and consume references. Any site that turns out to be data
   stays, with the evidence written down.
1. **Delete.** Remove what the conversion makes dead, and prove each removal dead: it has no
   callers, and the gate stays green.
1. **Prove.** Add a test that would have caught a cell crossing the boundary as a number. Since 4e,
   a reference reaching `toInt` faults with `ReferenceIsNotANumber`, so a test can exercise the path
   and assert that no fault occurs. Also add a promote and export round trip, so a reference
   relocates where an integer would not.
1. **Measure.** Run an A/B against the base on the front end's own benchmark, if it has one.
1. **Gate and merge.** Run the stage 4 gate and merge procedure: `--no-ff`, re-gate if the base
   moved, check that the merged tree equals the gated tree, and push both branches.

## Card F1: VQL (`apps/common/xanadu/vql/`)

VQL handles cells more than any other front end, and it emits code through the wrappers
`emitInput`/`emitOutput` in `vql/compiler.cpp`.

- About 33 files mention `Int64`/`int64_t`. Five already use references.
- Starting points:
  - the `d.vql.dim` and `d.vql.nested` boxes (`collectBoxes`);
  - `compile_call.cpp`'s host calls;
  - the reclaim copy (an unverified risk recorded in the stage 4 plan);
  - the rendering in `ascii_visualizer.cpp`, which the plan judged to need no change; this card
    confirms that.
- Also check the `vql-shape-probe` and `vql-rank-benchmark` tools.
- Done when a query result that names a cell reaches the host as a `CellReference` and survives
  `promote` to a store.

### F1 survey and results (2026-12-09, branch `cardF1`)

**Survey.** About 2000 `Int64`/`int64_t`/`CellRef` mentions across `vql/`, `apps/vquery`,
`apps/vqueryc` and the two tools. After the 4a-4h work the emitter wrappers already bind operand
slots as reference cells (`emitInput`/`emitOutput` call `bindInput`/`bindOutput`), and the
`d.vql.dim`/`d.vql.nested` boxes are OpHandle cells with the reader in `view_cells.cpp` (the old
`collectBoxes` is gone). Classification, by kind:

| kind                                                                                                                                        | sites                                     | class                                              |
| ------------------------------------------------------------------------------------------------------------------------------------------- | ----------------------------------------- | -------------------------------------------------- |
| direction signs, counts, modes, limits, mask bits, clamp indexes (`emitInputConstant(..., int64)` in `compile_*.cpp`, `path_cells.cpp:183`) | about 60 emit sites                       | data                                               |
| `PinHistorical`'s space ordinal (`compile_history.cpp:306`)                                                                                 | 1                                         | data: an arena space id, not a cell                |
| `LiteralCellId` anchors (`compiler.cpp:830`, `compile_projection.cpp:147,224`)                                                              | 3                                         | the query text's own `#N` notation, an IO boundary |
| the absent-neighbour probe (`compile_view_steps.cpp:440`, `compile_dynamic_view.cpp:656`)                                                   | 2                                         | VM contract (below)                                |
| `VqlBoxScalar` boxes (`#BOX_SCALAR`, lens record)                                                                                           | 8                                         | data                                               |
| host consumers of a result value: `vquery/main.cpp` rows and text output                                                                    | 2                                         | cell: read a reference as text or dropped it       |
| `vql_engine.cpp` watch topology keys, `noCell` as "no neighbour"                                                                            | 6                                         | cell: a sentinel outside IO                        |
| `--cells` output `#N`, `ascii_visualizer.cpp` (`#N`, `@N` for an OpHandle target)                                                           | prints a cell number for a person to read | presentation, already handles OpHandle; no change  |
| `vql-shape-probe`, `vql-rank-benchmark`                                                                                                     | 0 cell crossings                          | data (limits as scalar cells)                      |

**Converted.**

- `vquery` rendered a result value with `std::get<std::string>` as the fallback arm, so a result
  cell holding a reference threw `bad_variant_access` in row mode and was silently dropped in text
  mode. Both now go through `vql/result_text.{hpp,cpp}` (`resultText`, `referenceText`: `#N`, the
  spelling vicon and the host already use), a single spelling for every `CellValue` alternative.
- The watch topology's "no neighbour on this side" is `std::optional<WatchSourceKey>` instead of
  `{nullptr, noCell}`.

**Kept, with the evidence.**

- The absent-neighbour probe compares a `Link` answer with the Int64 `noCell` constant because the
  VM answers a missing neighbour that way (`vortex_vm.cpp` `writeCellReferences`). Replacing it with
  an opcode that answers "is there a neighbour" is a core change and is proposed for owner approval,
  not made.
- Result rows written by `--output-store` carry text; a reference result is written as its `#N`
  spelling. A row that is itself a reference cell needs a `ResultRow` change shared with VPL.

**Deleted.** Nothing was proved dead: VQL has no remaining integer handle for a cell. The reclaim
copy risk is closed by `VortexProgramCopyOutTest` (see section 12 of the stage 4 plan); no VQL path
needed a change. `ascii_visualizer.cpp` already prints an OpHandle by its target (`@N`); confirmed,
unchanged.

**Tests** (`tests/xuzz/vql_cell_reference_test.cpp`): a query result holding a reference renders as
`CellReference` and not `Int64`; every `CellValue` alternative has a spelling and a reference
differs from the number equal to it; a reference result promoted to a store (handle vouched, target
carried) names the promoted cell, by its text, where an integer would keep the arena's number.

**Gate.** xuzz 5540 passed, the 11 baseline failures, 28 skipped; zigzag 267 passed, 1 baseline
failure (MailDraftEnvelope); gleditor 841 passed, 1 baseline failure (ButtonFlow); format-check and
lint pass; no scratch leaks.

**Measured.** `vql-rank-benchmark`, interleaved A/B (A = base `vql_engine.*`, B = this card), 7
pairs, median of medians: 2473.6 us to 2460.3 us (-0.5 %, noise). No regression.

**Needs owner approval (not made).** An opcode answering "has this cell a neighbour on this
dimension" would replace the Int64 `noCell` constant the view probes compare a `Link` answer with
(`compile_view_steps.cpp:440`, `compile_dynamic_view.cpp:656`). It is a VM change.

## Card F2: VPL (`apps/common/xanadu/vpl/`)

- About 15 files mention `Int64`. None use references yet.
- Starting points:
  - the emitter wrapper in `vpl/compiler.cpp`;
  - the `lower_*.cpp` files and `graph_emit.cpp`;
  - `execution.cpp`.
- The question this card must settle: is an array of cells (a lattice grid's cell axis) an array of
  references, or an array of numbers that index cells? Owner ruling 5 ("solve with cells and
  dimensions") points to references, with each element its own cell.
- Done when a grid's cell elements reach the host as references and survive `promote`.

### F2 survey and result (2026-12-10, base `5559a3c0`)

**Verdict on the key question.** A lattice grid's cell axis is neither an array of numbers that
index cells nor an array of `CellReference` values. It is the thing a reference stands for: a rank
of cells, one cell per element, linked along a dimension cell (`compileVector` links the element
cells along `d.step` with `linkChain` and records the origin cell and the axis in `rankAxes_`; every
lowering mints its result the same way). The host holds a `VplView`, an origin `CellRef` plus
`DirectedDim` axes, and reads elements by walking links in the arena. No grid element ever travels
as an `Int64`, so owner ruling 5 ("solve with cells and dimensions") is already how VPL is built and
no core change is needed.

**Survey.** 86 `Int64`/`int64_t` mentions in 16 files of `vpl/`, `apps/vpl` and `apps/vplc`, plus
`asInt64` reads. Classified:

- Cell crossing as a number, to convert: **0**.
- Data, kept: 83 mentions.
  - Source literals: `ast.hpp`, `token.hpp`, and `literalPermutation` in `lower_views.cpp`.
  - Sign of a direction: `asValue` in `lower_iota.cpp`, `graph_emit.cpp` and `lower_enclose.cpp`,
    plus `lower_support.hpp` and `lower_outer_reshape.cpp`. Counters and identities such as
    `kNoneYet`, `kOneStep`, `kLeastCount`, `kTruncate`, `kBoolTrue`, the fold identities and the
    iota origin and count.
  - Coordinates and extents in `view.hpp`.
  - The scalar payload read from the origin cell by `makeRankView` and `makeView`: the cell's value.
    Its comment said "the first cell's number"; reworded.
  - `Hypertime`'s result, a count of operations (the high-water mark), which is a time, not a cell.
- Cell printed as a number (diagnostics, kept): 4 sites.
  - `compiler.cpp` disassembly, `c#<n>` for an input and an output slot.
  - `apps/vpl/main.cpp`, `formatCell`'s last fallback.
  - `execution.cpp`, `unplacedBranchTarget`'s message.
  - These label a cell for a person reading a listing; nothing reads them back.

Every cell-valued operand VPL emits is a slot bound with `bindInput`/`bindOutput`. Dimension, handle
and control-target operands (the table's `dimensionOperands`, `handleOperand`, `controlTarget`) are
bound to cells; none is an `Int64` constant. VPL emits none of `Resolve`, `Find`, `FieldSet`,
`MakeReference`, `CellOfInt` and no frame or closure opcode; cells move between registers through
`CopyCellRefs`/`ClearCellRefs`, which the VM keeps in its own cell-reference channel
(`vortex_streams.cpp`). `Bind` (`compileAssign`) writes a value cell's value; the executor's
`bindings_` map holds the variable's `VplView`, so no cell identity rides through `Bind`'s Int64.

**Convert.** No cell crossed as a number, so there is nothing to convert. The round trip did find a
defect of the same family on the host side: `VplView::shape` and `collectCells` bounded their walks
by `arena.cellCount()`, the arena's own slots, which cuts a grid whose cells live in a loaded store
(the base) short at the arena's own size. They now use `traversalBound()`, which `ArenaManifold`
provides for exactly this. **Delete.** Nothing is dead: `Bind` is exercised by `vpl_compiler_test`
and `vpl_graph_emit_test`, and the three diagnostics are live.

**Prove.** `tests/xuzz/vpl_cell_reference_test.cpp`:

- `NamingOperandsAreCellsNotNumbers`: audits every emitted opcode of seven grid programs against the
  opcode table; a dimension, handle or control-target operand bound to an Int64 would fail it.
- `GridElementsAreCellsAlongTheRankDimension`: each element is its own distinct cell and the run
  raises no `ReferenceIsNotANumber` fault.
- `GridProgramRelocatesThroughExport`: with filler cells ahead of the program so every cell number
  changes on export, the saved program loads and runs in a fresh VM and yields the same elements.

## Card F3: vprolog and Vlog (`apps/common/xanadu/vprolog/`, `zigzag/vlog.*`)

- Two vprolog files mention `Int64`. None use references.
- The core question: when a Prolog term names a cell, does it bind to a reference, and does
  `unify()` compare references by cell identity rather than by number?
- `unify()` is in the core (`zigzag/vlog.cpp`). If the trail or unification needs a reference arm,
  that is a core change, so this card proposes it for owner approval before making it.
- Done when an answer substitution that names a cell prints as a cell and survives `promote`.

### F3 survey and result (2026-12-10, base `895206f3`)

Survey, cell versus data. `vprolog/` and `apps/vprolog` have no crossing: an `Int64` in the AST is a
Prolog integer, which is data. The crossings sat in the Prolog runtime under `vortex/`, about 14
places, all cells reported as numbers: the arena relations `cell_value/2`, `cell_link/4`,
`cell_span/2` and `bridge_edge/2,3` minted `Int64` scalar cells for cell ids; `cellRefArgument`
accepted an `Int64` as a cell; the target of `vortex_param/4`; `emitTermTracked` dropped a reference
leaf to an empty atom; and `renderTerm` had no reference arm.

Unification verdict: no core change. `Vlog::unify()` compares `valueKind` and then `valueBits`, so a
reference does not unify with `Int64` 42, two references to one cell unify, and a reference does not
unify with the empty atom. `vlog.cpp` is untouched. The tests prove it, including that the
distinction survives a clause copy, so the VM `Unify` opcode did not read a reference through to its
target in the paths exercised.

Converted: `ArgKind::Cell`; `cellRefArgument` accepts only a handle whose target is held (an integer
is refused); `referenceTo(arena, cell)`, with which every relation above now answers;
`emitTermTracked` copies reference leaves; `renderTerm` prints `#N` through
`xanadu::vql::referenceText`.

Tests: `tests/xuzz/vprolog_cell_reference_test.cpp` (7 tests: relations answer references, 42 versus
`#42` neither unify nor print alike, same-cell references unify, a clause copy keeps the
distinction, an integer is refused where a cell is wanted, and a reference written to a store
relocates under `promote`), plus the updated expectations in the logic, lens and SQL-lens tests.

A/B on `VortexLogicTest.HighThroughputResolutionBenchmark`: measured against the F1 build (median of
six interleaved runs, inferences per second: base 383k, F3 380k, ranges 326k-390k and 366k-384k;
parity within noise on a loaded machine).

Findings for the owner:

- (a) vprolog has no reference literal, so a user cannot type `cell_value(42, V)`; a cell can only
  be reached through a relation. A `#N` literal is a front-end-only change in the lexer, AST, parser
  and compiler. Not built; it is a UX finding.
- (b) `result_text` would sit better in `vortex/` than in `vql/`, since Prolog and VPL now print
  through it.
- (c) The VM's `Unify`/`resolveCell` still has `static_cast<CellRef>(toInt(...))` near line 250 of
  `vortex_vm.cpp`. Changing it is a VM core change and needs approval.

## Card F4: vicon (`apps/common/xanadu/vicon/`)

- About 5 files mention `Int64`. One already uses references.
- Generators are Vlog choice points, so this card follows F3 and reuses its answer about
  unification.
- New standard-library code lives in Vortex, in `std:goal`, and reuses existing functions.
- Done when a generator yielding cells yields references.

### Survey (at `7069573e`)

The vicon front end itself carries no cell as a number: the language has no cell-valued expression
(no `#N` literal, no cell builtin), and stage 4 already made every static Jump/Branch/Choice/Call
operand the opcode cell itself.

| site                                                 | class                  | disposition                                                                      |
| ---------------------------------------------------- | ---------------------- | -------------------------------------------------------------------------------- |
| `lexer.cpp:216-232`, `token.hpp:100`, `ast.hpp:30`   | data (integer literal) | stays                                                                            |
| `compiler.cpp:167` `mintScalar`, `:886-888` 0/1/-1   | data (offsets, step)   | stays                                                                            |
| `compiler.cpp:254-260` literal cells                 | data                   | stays                                                                            |
| `compiler.cpp:174` `opref`                           | cell, already a cell   | comment was stale ("stay numbers"); fixed                                        |
| `compiler.hpp:45-49,104-115,162-182` `noCell` fields | cell, compile-time     | not crossing; see finding (a)                                                    |
| `driver.cpp:87` `"#" + to_string(v.cell)`            | cell, a private copy   | now `vql::referenceText`                                                         |
| `vortex_stdlib.cpp` `#GOAL_BANG`/`EVERY`/`IF`        | cell, **crossed as**   | converted to `CellReference` in and out                                          |
| `vortex_stdlib.cpp` `#GOAL_WHILE`/`UNTIL`            | `Int64`                | operands converted; iteration count is data                                      |
| `apps/vicon/main.cpp`, `apps/viconc/main.cpp`        | cell number printed    | `viconc --dump` prints `entry: cell N`, a diagnostic address, not a value; stays |

The sites that mattered were the five `std:goal` host routines (the synchronous forms of `every`,
`!x`, `if`, `while`, `until`): they read every operand with `toInt64`, so an integer equal to a cell
number named that cell, and they answered a list head and `!x` elements as `Int64`.

### Result

- The routines read operands as `CellReference` only; an integer operand reads as absent and the
  routine answers nothing. `bang` and `every` answer a reference to the list head, and `bang`'s
  elements are references. The `refArg`/`optionalRefArg` pair with its `noCell` sentinel is deleted
  (it had no other callers).
- `Driver::render` spells a reference through `xanadu::vql::referenceText`.
- Tests, `tests/xuzz/vicon_cell_reference_test.cpp` (5): a generator over cells yields references on
  the first answer and on each answer reached by `Fail` into a `Choice` (both `goalResults` and the
  driver's `goalProduce`/`goalResume` loop); `bang` yields references in a list whose head is a
  reference; an integer equal to a cell number names no cell for `bang` or `every`; `Driver::render`
  spells a reference as `#N` through `referenceText` and a number as data; a yielded reference
  relocates through `promote`.
- Deleted: `refArg` and the integer `optionalRefArg` in `call()`, and the private `"#"` spelling in
  `Driver::render`. No vicon code converted a cell to or from a number, so no other deletion is
  proven.
- A/B: none. vicon has no benchmark (no tool under `tools/`, no benchmark test), and the change is
  confined to five host routines that no program in the tree calls.

Findings for the owner:

- (a) `compiler.hpp` still carries `zigzag::noCell` as the "not yet minted" default of about 25
  members (`CompiledProgram::entry`, `haltOp_`, `failOp_`, ...) and `emitCall`'s `body`. They are
  compile-time bookkeeping and never reach the VM, so they are not the crossing this card is about,
  but they are sentinels outside IO. Converting them to `std::optional<CellRef>` is a mechanical
  vicon-only change; not done here, as it widens the card.
- (b) Promote refusal in a Harness arena. `promote` returned nothing for a reference answer when the
  answer hung off the store's home cell, and succeeded for the same answer in a bare arena, with a
  `VortexCore` alone, and with core plus VM. Cause: `VortexStdLib` files its module graph on
  `core_.home()`'s `d.stdlib` rank. When the home is the base store's home, linking the answer there
  shadows it, so `promote`'s walk reaches the stdlib's ephemeral cells, and an ephemeral reference
  that `relocatedHandles` does not vouch for is refused. This is correct core behaviour and a
  test-harness matter, not a defect: hang the answer on a cell the store made, as the new test does.
  The refusal returns an empty optional with no reason, which is why F3 could not tell. Giving
  `promote` a refusal reason would be a core change (not made, needs approval).
- (c) F3's note (c) stands: `vortex_stdlib.cpp`'s `#ZZ_`/`#NAV_`/`#ARRAY_` routines still read cell
  operands with `toInt64`; they are outside vicon and are not touched here.

## Card F5: vlace (`apps/common/xanadu/vlace/`)

- About 15 files mention `Int64`. None use references.
- The Hindley–Milner pass needs a reference type that is distinct from `Int`, so that type checking
  refuses arithmetic on a cell. This is the card's part of the type system, not a VM change.
- New standard-library code lives in `std:fun`, written in Vortex.
- Done when a value of cell type reaches the VM as a `CellReference`, and `cell + 1` is a type
  error.

### F5 survey and result (2026-12-10, base `895206f3`)

**Verdict on the key question.** The type already exists. `Cell` and `Dim` are type constructors of
their own in the Hindley–Milner pass (`types.cpp`, `tycon("Cell")`), and arithmetic is pinned to
`Int`/`Float` (`pinGround({"Int", "Float"})`), so `cell + 1` is a `TypeMismatch` in phase `type`.
Nothing implicit converts between `Cell` and `Int`; `if`, `==` and the verbs refuse a cell where a
number is expected and the reverse. No type-system change was needed; it is now tested. The gap was
below the type system: the runtime payload of a `Cell` term was a number in places.

**Survey.** 40 `Int64`/`int64_t` lines in 15 files of `vlace/`, none in `apps/vlace` or
`apps/vlacec`, plus the cell-register sites that carry a cell number without naming `Int64`.
Classified:

- Cell crossing as a number, converted: **10**, in `lower_effects.cpp` and `lower_xanadu.cpp`.
  - The three `Cell` terms the lens verbs build (`lensMount`, `lensNext`, `lensStub`) carried the
    cell as an `Int64` constant.
  - `openLens` minted each root through `Deref`, whose output is the cell's number.
  - `resolveCellArg` read the term's payload back as an `Int64` and cast it to a cell. The payload
    slot is a forwarder thunk, so what it read was the thunk's status code (0 or 2): every lens verb
    on a projected root answered "cell is not session-owned" (a defect that predates the card and
    was untested).
  - The four builders of `Cell`/`Dim` terms in the program (`makeText`, `makeDim`, `dimensionNamed`,
    `linked`) stored the VM register that holds the cell's number, and `unwrapCell` read it back
    with `Value`, so the cell travelled as an `Int64` through the term. They now store a
    `MakeReference` of it, and `unwrapCell` reads it with `CellOfReference`.
- Cell compared with the number 0 as "absent", kept: **2** (`lower_xanadu.cpp:292`, `:387`,
  `dimensionNamed` and `linked`). The VM's `Link` and `DimByName` answer an absent neighbour as cell
  0 in an `Int64` register. That is a sentinel in the VM's output convention, so replacing it needs
  a VM change (an absent reference, as `CellOfReference` has) and owner approval. Proposed, not
  made.
- Data, kept: every other `Int64` line. Source literals (`ast.hpp`, `token.hpp`, `lexer.cpp`,
  `compiler.hpp`'s `Value::i`), link directions (`linkPosward`, the `1` direction operand), term
  headers and arities (`headerOf`, `lower_data.cpp:218`, `:837`, `:846`), thunk status codes
  (`kernel.hpp`), the closure call mode and argument flag (`lower_kernel.cpp:120`), the epoch
  counter, the default result `0`, and three counts the effects return: `IO.Promote` (the arena's
  cell count; it is not a store promote), `lensCommit` (rows applied) and `lensDirty` (dirty count).
- Cell printed as a number: **0**. A reference now reads back as `Value::Kind::Reference` and `show`
  spells it with `xanadu::vql::referenceText` (`#N`), not a copy.

**Convert.** Every `Cell` and `Dim` term now holds a reference cell. The host mints one (`CellValue`
holding a `CellReference`) for the three lens results and every `openLens` root; the program mints
one with `MakeReference` in `makeText`, `makeDim`, `dimensionNamed` and `linked`. `unwrapCell` turns
the payload back into the cell with `CellOfReference` before `Link`, `VqlString` or `DimByName` sees
it. The host decoder (`cellOfCellTerm`) forces the payload and accepts only a reference; a number
never names a cell. `readbackScalar` read a reference as "not lowered"; it now answers
`Value::Kind::Reference`, for a reference cell and for a register that names one. The visible
change: a cell or dimension prints as `Cell #N` and `Dim #N` (`referenceText`), where it printed the
content of the cell it held.

**Delete.** vlace no longer emits `Deref` (its one use was the root deref), and the `Int64` branch
of `resolveCellArg` and its `cellReferenceOf` pre-step are gone. Nothing else is dead: the `Neq 0`
absence checks are live until the VM change above.

**Prove.** `tests/xuzz/vlace_cell_reference_test.cpp`:

- `ArithmeticOnACellIsATypeError`, `ACellIsNotAnIntOrAFloatOrABool`: `cell + 1`, `1 + cell`, a
  lambda over a cell, `cell * n`, `if cell`, `cell == 1`, `cellText 1` all fail in phase `type`.
- `AProjectedRootReachesTheProgramAsAReference`, `ACellAndADimensionTheProgramMakesAreReferences`: a
  root, `makeText` and `makeDim` read back as `Cell #N` / `Dim #N`, not a number or its content.
- `ALinkedCellSurvivesTheReferenceItIsHeldAs`: `setLink` then `linked` then `cellText` round trips
  through the references.
- `ALensVerbResolvesTheReferenceItWasHanded`, `ACellWithNoSessionIsRefusedByName`: the verb finds
  the session through the reference and runs with no `ReferenceIsNotANumber` fault; a cell no
  session owns is refused by name.
- `AReferenceConstantRelocatesThroughExport`: vlace's reference constant, exported with filler cells
  ahead so every number moves, loads in a fresh VM and still reaches the named cell.

**Measure.** There is no vlace benchmark (`tools/` and `tests/` have none), so no A/B was run.

## Order

1. F1 and F2 first. They are the busiest emitters and are independent of each other, so they can run
   in parallel.
1. F3 next. Then F4, which depends on F3's answer about unification.
1. F5 can run at any point after 4h.

The file counts above are greps taken on 2026-12-09 at `30d8a8bc`. Each card's survey replaces them
with a classified site list.

## Follow-up cards G1–G6 (approved 2026-12-10)

Cards F1–F5 turned up nine follow-ups, and the owner approved all nine on 2026-12-10. This section
groups them into cards so that two cards running in parallel do not touch the same files. Every card
keeps the shared rules above, and each one, when it lands, adds its survey and results under its own
heading below.

- **G1, VM absent answers and the `Unify` cast (items 2, 5).**
  - `Link` and `DimByName` answer a missing result explicitly instead of `Int64` 0 or `noCell`. Two
    front ends follow: VQL's view probes (`compile_view_steps.cpp:440`,
    `compile_dynamic_view.cpp:656`) and vlace's `Neq 0` checks (`lower_xanadu.cpp:292`, `:387`).
  - `Unify` and `resolveCell` stop casting `toInt` to a `CellRef` (`vortex_vm.cpp` near line 250).
- **G2, VAgent tombstones (item 1).** The `fault:` and `unlearn:` tombstones, and `unlearn`'s
  `target`, key a clause by cell instead of by its label. Card 4g2's `d.patch-clause` edge is the
  precedent. The clause is minted again at each genesis, so the card has to settle which cell is the
  stable identity.
- **G3, the stdlib cell routines (item 8).** The `#ZZ_`, `#NAV_` and `#ARRAY_` routines in
  `vortex_stdlib.cpp` take and answer `CellReference`s, the way F4 converted `std:goal`.
- **G4, `promote` says why it refused (item 9).** `ArenaManifold::promote` returns `std::expected`
  with a typed refusal: an unvouched ephemeral reference, a stray scratch byte, and so on. Callers
  name the reason.
- **G5, `ResultRow` holds references (item 3).** A result row, and VPL's row source
  (`<store>#cell=<N>`), carry the cell rather than its `#N` spelling, through `--output-store`.
- **G6, small front-end work (items 4, 6, 7).**
  - `result_text` moves from `vql/` to `vortex/`.
  - vprolog gets a `#N` reference literal (lexer, AST, parser, compiler).
  - vicon's compiler's `noCell` defaults become `std::optional<CellRef>`.
- **G7, the rest of the VM's numeric cells and the result rows (approved 2026-12-10).**
  - `Linked`'s follow mode takes a reference, and `Break`, `Value`, `Deref`, `ProbeLink` and
    `CellOfInt` answer absence as `absentAnswer()`, which the stdlib shares.
  - `ArenaManifold` says which store owns a cell and follows a proxy's kind; `ResultRow` holds plain
    `CellReference`s again and `CellName` is deleted.

Order:

1. G1 and G2 run first. They are independent: one is the VM, the other VAgent.
1. G3 and G4 run next.
1. G5 runs after G4, so that a row's reference can be promoted with a stated reason.
1. G6 can fill any free slot, provided it lands before any other card adds a new
   `vql/result_text.hpp` include.

### G1

Result: `Link` and `DimByName` answer a missing neighbour or dimension as the empty reference, whose
value is `false`; see §24 of [`vortex-operand-references.md`](vortex-operand-references.md) for the
design, the refused alternatives and the A/B.

- VQL: both view probes (`compile_view_steps.cpp`, `compile_dynamic_view.cpp`) negate the probe with
  `Not` (new `VQLCompiler::emitNot`) instead of comparing with a `noCell` constant.
- vlace: `dimensionNamed` and `linked` branch on the register itself (`BranchFalseCell`); the two
  `Neq 0` checks are gone.
- No other emitter or stdlib routine compared a `Link`/`DimByName` result with 0 or `noCell`; the
  rest already branch on truthiness.
- `resolveCell` no longer casts an `Int64` operand to a `CellRef`.
- Left, needs separate approval: the `Linked` opcode's follow mode (`vortex_vm.cpp`,
  `referenced = static_cast<CellRef>(toInt(inputs[0]))`) is the same cast, and `Break`, `Value`,
  `Deref`, `ProbeLink` and `CellOfInt` still answer `Int64` `noCell`.

### G2

The stable identity is the patch record's cell: it persists across geneses (replay mints no patch),
and it owns the `ordinal` and the `d.patch-clause` edge. A re-minted clause or symbol cannot be the
key; a program-original clause is an image cell, stable within one lineage. Tombstones are cells on
the agent's `d.patch-fault` / `d.patch-unlearn` ranks whose `+d.ref` names the patch; `unlearn` and
a where/body patch's target resolve by cell (`d.patch-over`, `d.patch-target`, `d.patch-symbol`).
Nothing matches a tombstone or an unlearn target by label text. The `patch:` prefix guards stay as
namespace guards. Details, refused alternatives and tests are in `vortex-operand-references.md` §23.

### G3

Result: the `#ARRAY_`, `#ZZ_` and `#NAV_` branches of `VortexStdLib::call` read every cell, and
every dimension (a dimension is a cell), as a `CellReference` and answer one. An integer equal to a
cell's number names nothing, whatever the routine.

- Operands: one `refArg` helper (the F4 `optionalRefArg`, now shared by the `std:goal` branch) reads
  a reference or nothing. Counts (`n`, `count`) and directions (the sign of an integer) are data and
  stay numbers; `#ZZ_INSERT`'s text stays text.
- Answers: a cell comes back as a `CellReference`. "No cell" (an empty array, the end of a rank, a
  refused operand, a failed edit) is `CellValue{false}`, the empty reference's value that `Link` and
  `DimByName` answer (`absentAnswer()` in `vortex_vm.cpp`; not exported, since exporting it is a VM
  change, so the stdlib spells the same value). A consumer tests it with `Not` or `BranchFalseCell`.
  `#NAV_JUMP_HOME` answers a reference. The old `value_or(noCell)` answers are gone.
- `#ARRAY_TALLY` keeps its two documented outcomes with the new vocabulary: the absent answer as
  origin is the empty array and tallies 0; an integer, a missing operand, or a reference to a cell
  the arena lacks throws `std::invalid_argument`.
- Callers: the only callers of these routines through `call()` are the command bar's
  `:call <fn> [args]` and tests. The keymap actions in `system://keymap` reach `zzStep`, `hopHead`,
  `zzInsert` and the rest through `VortexHost::executeAction`, which already passes `CellRef` to the
  typed C++ methods; `#NAV_STEP_*` and the other extra action routines have no `call()` branch and
  take no operands. No stored program shape changed, so there is no format bump and no fixture
  change. `:call` now parses `#N` as a reference (a bare number stays data), so a user can still
  reach these routines from the command bar.
- Deleted: none. Every routine is reachable by name through `call()` and the command-bar palette, so
  zero callers cannot be proven for any of them.
- Tests (`tests/xuzz/vortex_stdlib_test.cpp`): `NavRoutinesTakeAndAnswerReferences`,
  `ZzRoutinesTakeAndAnswerReferences`, `ArrayRoutinesTakeAndAnswerReferences` (a reference works; an
  integer equal to the cell's number gives the absent answer or, for tally, is refused; the empty
  array is the absent answer), and the existing array `call()` test moved to references.
- A/B (`ArrayfiladeBenchmarkTest`, base against branch, interleaved, three rounds, loaded machine):
  Arrayfilade subscripting 708-740 us both; parallel reduction 137-154 us both; predicate pushdown
  47-52 us both, within noise. The change is dispatch in `call()`, which no benchmark calls; there
  is no NAV or ZZ benchmark. No Arrayfilade flake showed in six runs on either binary.
- Gate: `xuzz_test` has the 11 baseline failures;
  `E2EBinaryOrchestrationTest. aDraggedSelectionLandsWhereItIsDropped` failed once in the full run
  and passed three times in isolation. `gleditor_test` had `ButtonFlow`, and `PdfTextSourceTest`
  once under load (passes alone and on rerun).

### G4

`promote` returns `std::expected<Promoted, PromoteRefusal>`; the reason is one of nine, each from a
refusal the function already had, and the refusal names the cell. A stray scratch byte and a compact
or mark conflict are not refusals of `promote`, so they are not reasons. Every caller names the
reason. F4's shadowed-home case is a test: the refusal is `UnvouchedReference` on a cell of the
`d.stdlib` rank. Details are in `vortex-operand-references.md` §25.

### G5

Front-end and result-slice only; no VM, `ArenaManifold` or `Store` change.

- **Row shape.** `ResultRow` (`result_slice.hpp`) keeps `text` for rows that are typed or quoted and
  gains `reference`, the cell the row *is*, and `sources`, the cells it came from. Both are a
  `CellName`: an `ArenaCell` (the producer's arena and a cell in it) or a `GlobalOpRef` (a store's
  identity and the operation that made the cell). The `<store>#cell=<N>` string is gone; so is the
  `source` text field and `resultRows`' `transientPath` parameter.
- **Writing.** `writeResultSlice` writes a `GlobalOpRef` as a foreign operation handle cell. An
  `ArenaCell` goes through `promote()`: a proxy of a loaded store's cell becomes the same handle, a
  cell the query minted is relocated with its content. A row's sources are handle cells chained
  along `d.source` (a rank, so several sources are several cells, not a `;`-joined string). A
  refused promote throws `ResultCellRefused`, whose `refusal()` is the `PromoteRefusal`; `vquery`
  prints its sentence and exits 1 instead of aborting.
- **Identity.** `storeCellRef(store, cell)` names a stored cell by `"store:" + DocumentId` and the
  operation's `MicroversionId`. It replaces the path-or-`store:` split, so a source no longer
  depends on where the file happened to be. `promote()` names a loaded store's proxies by the
  scroll's global key or the space's label; rows built by `vquery` use `storeCellRef` for stored
  cells and reach `promote()` only for cells the query minted, so one convention appears in a result
  store.
- **Reading.** `readResultSlice` answers a handle cell as a `reference` (`GlobalOpRef`) and a source
  cell the same way. A source that is text (a store written before G5) is refused with
  `std::invalid_argument`, not parsed. No version bump: a result store has no header of its own, and
  the slice's dimensions did not change name or shape.
- **Producers converted.** `vquery` `resultRows` (a result whose `CellValue` is a `CellReference`
  becomes a reference row; the source is the foreign cell's `storeCellRef`), `vpl` `resultRows`
  (each dependency a source), `vprolog` (`openFactStore` returns an `InputProvenance` with the path,
  which the `meta:` lookup had been mistaking for the `path#cell=` string, and the cells).
  Consumers: `readResultSlice` in `vprolog`'s `openFactStore` and the tests.
- **Text and JSON output** are untouched: they print `resultText` from the producer's own value,
  `#N` for a reference. A row's `text` for a reference row is the same spelling, for display only.
- **Dropped.** The `d.source` text on a `find()` line hit (`identity#version=V&at=N`, minted by
  `prose_hits.cpp` in the engine) named a text position, not a cell. It is not carried; the row's
  `quote` already addresses those bytes in the permascroll.
- **Typed host error.** `VortexHost::promoteAndAttachToStore` returns
  `std::expected<Promoted, HostPromoteError>`, a `std::variant` of `MissingEntryOpcode`,
  `RelocationCollectionFailed`, `NothingPromoted` and the unwrapped `PromoteRefusal`;
  `toString(HostPromoteError)` is what callers log. The first two are the two named in the card;
  `NothingPromoted` was a third string case, "promote wrote no cell for the program".
- **Tests.** `result_reference_test.cpp`: handle written and read back, minted cell relocated,
  `UnvouchedReference` reported typed, text source refused, and `vqlResultRows` over a loaded store
  (a result naming a cell writes a reference cell that names the right operation after the write and
  read back; the text is still `#N`). `VortexHostTest.APromotionThatWritesNothing...` covers the
  host error. `xuzz_test` 5591 passed with the 11 baseline failures; `zigzag_test` 267 passed
  (MailDraftEnvelope); `gleditor_test` 841 passed (ButtonFlow); no leaks; `format-check` and `lint`
  clean.
- **Moved.** The VQL row builder left `apps/vquery/main.cpp` for `vql/result_rows.{hpp,cpp}`
  (`vqlResultRows`) so it can be tested; a stored OpHandle read through a loaded store's proxy
  renders as text, not a `CellReference` (the arena's `valueKindOf` does not follow a proxy), so a
  query reaches a reference row only through a reference cell the query or program made. That is a
  VM/arena matter and needs separate approval if it is to change.
- **UX.** Headless: `vquery -o`, `vpl --store -o` write stores whose sources are `foreign_op_handle`
  cells (`xudu-dump`); `vquery` and `vpl` reopen the saved result; text output unchanged.

### G6

Front-end only; no core change.

- **`result_text` moved.** `vql/result_text.{hpp,cpp}` is now `vortex/result_text.{hpp,cpp}`, in
  namespace `zigzag::vortex` like the rest of `vortex/` (it needs only `vortex_core`). Includers
  updated: `vortex_stdlib.cpp`, vlace's `compiler.cpp`, vicon's `driver.cpp`, `apps/vquery/main.cpp`
  and the two reference tests. No forwarding header; the Makefile globs sources.
- **vprolog `#N` literal.** Spelling `#N` (decimal digits straight after `#`), the spelling every
  other front end prints. `#` has no meaning in this dialect (not an operator, not a comment
  character; comments are `%`), so there was no collision and no reason to pick a different
  spelling. A new `CellReference` token, an AST `Reference` term, a parser primary and a compiler
  arm that calls `ArenaManifold::makeReference`. A cell the arena does not hold throws
  `LogicRefusal` naming it ("reference #N names a cell the arena does not hold"); a `#` with no
  digits, or a number beyond `CellRef`, is a lexer error. The literal never becomes an integer, so
  `#42 = 42` fails. REPL-level tests (they go through `Compiler::compileQuery(string)`, which is
  what the REPL calls) are `VprologCellReferenceLiteralTest` in `vprolog_cell_reference_test.cpp`.
- **vicon optionals.** The `noCell` defaults were of three kinds. Per-program plumbing (`haltOp_`,
  `failOp_`, `resultCell_`, `nullCell_`, `scratchCell_`, `zero_`, `one_`, `negOne_`, `retResolve_`,
  and the produce context) exists as a group from the start of `compile()`, so one
  `std::optional<Plumbing>` guards them and `plumbing()` states the misuse once, instead of 11
  `.value()` calls. `procRes_` is a real `std::optional<CellRef>` that replaces `insideProc_`.
  `CompiledProgram`'s four cells are always set on success and carry no default. `LoopContext`'s
  five fields are optionals. Dead `EmitResult` and `scanSubject_` were deleted; `emitLiteral`'s
  `lit` and `emitCall`'s `body` became lambda results. No bug surfaced: `LoopContext` is never
  pushed, so `break`/`next` are always refused as outside a loop.

### G7

Closes the two items G1 and G5 left open, each with the owner's approval of 2026-12-10. Detail,
refused alternatives and tests are in `vortex-operand-references.md` §26.

- **VM.** `Linked`'s follow mode reads its subject as a `CellReference`; any other value is a typed
  `Precondition` fault ("the follow operand must be a reference"), as G1 did for `resolveCell`. `Break`,
  `Value`, `Deref`, `ProbeLink` and `CellOfInt` answer `absentAnswer()` (the empty reference, value
  `false`) where they answered `Int64` `noCell`. `absentAnswer()` moved to `vortex_core.hpp` next to
  `CellValue`, so the VM and the stdlib's `answer` lambda use one definition.
- **Owner walk.** `ArenaManifold::ownerOf(cell)` answers `std::optional<CellOwner>` (the owning
  `Store *` and the operation in it): a proxy is walked to the foreign cell and its space's store, a base
  cell's store is the arena's own, a minted cell has none. `valueKindOf` follows a proxy as `asInt64` and
  its kin already did, and `handleTarget` answers the proxy of a stored reference's target
  (`handleTargetMinting` mints it, and `VortexCore::render` uses that), so a stored `OpHandle` read through
  a loaded store is a `CellReference`, not text.
- **Rows.** `ResultRow::reference` and `::sources` are `CellReference`s again, cells of the arena the row
  was produced in or read into; `CellName` and `ArenaCell` are deleted. `writeResultSlice` takes that
  arena: a cell with an owner is written as a foreign operation handle built from `ownerOf`, one without
  goes through `promote()`. `GlobalOpRef` appears only inside that function and in `readResultSlice`,
  which resolves a handle against the stores the arena has attached and refuses (by name) a store it has
  not. `attachResultStore` and `resultCells` give the cells of a result rank as arena cells.
  `SourceCells::Skip` lets a reader that names the rows themselves as provenance (`vprolog`'s opened fact
  stores) skip sources that name stores it never opened.
- **Lifetimes.** A row names an arena cell, so it is written or printed while its arena lives. `vquery`
  and `vpl` build rows and write them in the same scope. `vprolog` keeps every opened fact store alive in
  an `OpenedStores` list, because the arena holds each as a space by pointer, and the input's rows are
  its sources.
- **Unnamed clauses.** `learn_where` and `learn_body` accept a clause with no `+d.name`
  (`LearnWhereAcceptsAnonymousClauseKeyedByCell`, `LearnBodyAcceptsAnonymousClauseKeyedByCell`).

### G8

Closes the last three spellings of absence as `Int64` `noCell` and gives consumers a way to ask
absence of an answer's kind. Detail, the refused alternatives and the tests are in
`vortex-operand-references.md` §27.

- **VM.** `Linked` answers a `CellReference` to its head, or `absentAnswer()` when it has no subject.
  `VqlFieldProbe` answers the neighbour, or `absentAnswer()` (it published `noCell` as an `Int64`).
  `Find` answers `absentAnswer()` where it answered a bare `false`. The card named `FindN`; no such
  opcode exists and `Find` is the named-member read whose missing answer was spelled `false`. `Linked`
  and `VqlFieldProbe` are in `answersAbsent`. `Find` is not: its present answer is a rendered value
  that can itself be `false`, so it flags its own absence (`findAbsent_`) and `writeOutput` publishes the
  empty reference only then.
- **`IsAbsent`** (new opcode, ordinal 109, one slot in, one Bool out): true iff the operand is the empty
  reference. The truth test is unchanged. There was no existing kind test: `FreshnessOfCell` answers
  text about freshness and needs a witness operand.
- **VQL.** The view probes (`compile_view_steps.cpp`, `compile_dynamic_view.cpp`) ask `IsAbsent` of the
  marker read (`emitNot` is now `emitIsAbsent`). Truth of the marker's content was the question
  asked before, which a marker box holding a falsy value would have answered wrongly.
- **vlace.** `linked` branches on `IsAbsent` (`LowerContext::branchIfAbsent`). It branched on truth, so
  a neighbour holding `false`, `0` or empty text was `None`. `dimensionNamed` is unchanged: a dimension is
  never a falsy value.
- **No change needed.** VPL, vprolog and vicon read none of the three answers; vagent's `Find`
  consumer (`term.field`) still sees `false` for a missing member, and its `Linked` answer is unread.
  Stdlib and the `.vagent` sources read none of them by truth.

### G9

Absence is a `CellValue` (`Absent`), where G8 kept it in VM slot state. The core change, the
per-visitor table, the unify decision and the promote investigation are in
`vortex-operand-references.md` §28.

- **Front ends needing a case.** The compiler named every `CellValue` visitor that had no generic
  fallback: `resultText`, vicon's driver, the vagent adapter, executor and percept codec, vlace
  readback, the mesh evaluator and the VQL comparison. vql, vpl and vprolog read results through
  `resultText` and `render`, so they print "absent". vpl's `persistedCellText` and `vqlResultRows`
  keep writing `false` for an absent cell (part 1 changes no persisted record).
- **No change needed.** The VQL view probes and vlace `linked` already ask `IsAbsent` (G8); it now
  reads the value as well as the table. vagent's `Find` consumer (`term.field`) reads a missing
  member as a falsy value, still true of `Absent`.

#### G9 part 2

- **vquery.** `vqlResultRows` skips an `Absent` result: no row, so a saved result store holds no
  "false" for it. A query that returns only absent values writes an empty slice.
- **vpl.** `persistedCellText` moved to `common/xanadu/vpl/persisted_text` and answers
  `std::optional<std::string>`; `resultRows` skips a cell for which it answers nullopt. vpl's own
  scalar-view path is unchanged (a scalar view is never absent).
- **vprolog, vicon, vlace, vagent.** Nothing persists absence through them except via `promote`
  and `program_export`, which now write the marker (see §28.5). The front ends need no dimension
  table entry: they find `d.absent` by name like any other dimension, and the canonical list is
  `kGenesisDimensionNames`.
