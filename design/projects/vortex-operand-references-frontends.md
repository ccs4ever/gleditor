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
