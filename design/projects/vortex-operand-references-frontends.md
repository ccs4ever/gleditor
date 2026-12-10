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

| kind                                                                                                                                       | sites                                   | class                                              |
| ------------------------------------------------------------------------------------------------------------------------------------------ | --------------------------------------- | -------------------------------------------------- |
| direction signs, counts, modes, limits, mask bits, clamp indexes (`emitInputConstant(..., int64)` in `compile_*.cpp`, `path_cells.cpp:183`) | about 60 emit sites                     | data                                               |
| `PinHistorical`'s space ordinal (`compile_history.cpp:306`)                                                                                | 1                                       | data: an arena space id, not a cell                |
| `LiteralCellId` anchors (`compiler.cpp:830`, `compile_projection.cpp:147,224`)                                                             | 3                                       | the query text's own `#N` notation, an IO boundary |
| the absent-neighbour probe (`compile_view_steps.cpp:440`, `compile_dynamic_view.cpp:656`)                                                  | 2                                       | VM contract (below)                                |
| `VqlBoxScalar` boxes (`#BOX_SCALAR`, lens record)                                                                                          | 8                                       | data                                               |
| host consumers of a result value: `vquery/main.cpp` rows and text output                                                                  | 2                                       | cell: read a reference as text or dropped it       |
| `vql_engine.cpp` watch topology keys, `noCell` as "no neighbour"                                                                           | 6                                       | cell: a sentinel outside IO                        |
| `--cells` output `#N`, `ascii_visualizer.cpp` (`#N`, `@N` for an OpHandle target)                                                          | prints a cell number for a person to read | presentation, already handles OpHandle; no change  |
| `vql-shape-probe`, `vql-rank-benchmark`                                                                                                    | 0 cell crossings                        | data (limits as scalar cells)                      |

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
`CellReference` and not `Int64`; every `CellValue` alternative has a spelling and a reference differs
from the number equal to it; a reference result promoted to a store (handle vouched, target carried)
names the promoted cell, by its text, where an integer would keep the arena's number.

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

## Card F3: vprolog and Vlog (`apps/common/xanadu/vprolog/`, `zigzag/vlog.*`)

- Two vprolog files mention `Int64`. None use references.
- The core question: when a Prolog term names a cell, does it bind to a reference, and does
  `unify()` compare references by cell identity rather than by number?
- `unify()` is in the core (`zigzag/vlog.cpp`). If the trail or unification needs a reference arm,
  that is a core change, so this card proposes it for owner approval before making it.
- Done when an answer substitution that names a cell prints as a cell and survives `promote`.

## Card F4: vicon (`apps/common/xanadu/vicon/`)

- About 5 files mention `Int64`. One already uses references.
- Generators are Vlog choice points, so this card follows F3 and reuses its answer about
  unification.
- New standard-library code lives in Vortex, in `std:goal`, and reuses existing functions.
- Done when a generator yielding cells yields references.

## Card F5: vlace (`apps/common/xanadu/vlace/`)

- About 15 files mention `Int64`. None use references.
- The Hindley–Milner pass needs a reference type that is distinct from `Int`, so that type checking
  refuses arithmetic on a cell. This is the card's part of the type system, not a VM change.
- New standard-library code lives in `std:fun`, written in Vortex.
- Done when a value of cell type reaches the VM as a `CellReference`, and `cell + 1` is a type
  error.

## Order

1. F1 and F2 first. They are the busiest emitters and are independent of each other, so they can run
   in parallel.
1. F3 next. Then F4, which depends on F3's answer about unification.
1. F5 can run at any point after 4h.

The file counts above are greps taken on 2026-12-09 at `30d8a8bc`. Each card's survey replaces them
with a classified site list.
