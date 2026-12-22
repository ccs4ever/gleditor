# Vortex operand references: making every wing slot a reference, not a cell number

Status: research and design, plus stages 0 and 1 built (2026-12-04, branch `slotaccess`, section
11). Stage 2 onward is not built. The sections below were written before stage 0 and say "no
benchmark was run"; section 11 holds the numbers. Branch `operandrefs`, based on
`feature/vql-completion` at `1fc09b53` (the `promotefix` merge). Every claim about code cites
`path:line` at that commit; paths are under `apps/common/xanadu/` unless they say otherwise. Counts
come from `grep` over the tree at that commit and are stated as line counts, not as sites a person
would edit.

The owner's rule is "the xanadulogical way": a reference is a cell or a link, never an integer. The
control targets (`vortex-export-relocation.md` §11, §12), the handle operands and boxes (cards C1
and C6, branch `handlerefs`) and `RunCall`/`RunResume` (branch `runcallref`) follow it or are
following it. The wing slot itself is the largest integer reference left, and this note prices
converting it.

## 1. Answer in brief

- A wing slot is a bits-only scalar `Int64` cell that holds the operand's arena cell number
  (`vortex/vortex_core.cpp:408-424`). Nothing else about a wing is numeric: the slots hang on
  `+d.grab` and `+d.step` links. The VM never sees a slot cell, only what `VortexCore::wingOf`
  resolves it to (`vortex_core.cpp:382-399`), so the reader side already has one choke point and the
  writer side has one function (`bindInput`/`bindOutput`) that about 1,750 emit sites reach.
- The slot cannot become a **link** to the operand. A cell has one posward and one negward neighbour
  per dimension, so an operand that feeds several consumers (a shared literal, a result read twice,
  a join point) can be linked from at most two slots per dimension. Ordinal dimensions do not help:
  two consumers that read the operand at the same position collide. This is the same fan-in refusal
  as §5.3 and §9 of the export note, and it applies to every link design (section 4.1).
- The slot **can** be a **reference cell**: `ValueKind::OpHandle`, the arena's own typed reference,
  already used by `JumpIndirect` and by return frames (`vortex_core.cpp:444-460`). Fan-out is free
  because a reference cell is a value, not an edge. The VM's fetch cost does not change: the slot
  cell is read once either way, and only the kind test differs. The arena's cell and link cost per
  slot is identical. Promotion already follows such a cell to its target and relocates it
  (`zigzag/arena_manifold.cpp:2988-2994`, `:3029-3050`), which is the root cause the `promotefix`
  note found (`vortex-export-relocation.md` §14: "the operand cell it named is reachable by no
  link").
- Recommended: option B (the slot is an `OpHandle` reference cell), staged as (1) one slot accessor
  that every reader goes through, (2) flip the representation in `bindInput`/`bindOutput`, the
  reader and the two persistence roads together with an ops format version bump, (3) delete what the
  flip makes dead in VAgent, (4) as separate cards, convert the other integer references (descriptor
  records, dimension operands, cursor counters, boxes), after which the relocation map can be
  deleted. The map is **not** deleted by slots alone (section 6.5).
- A finding that stands on its own: `wingOf` guesses. A slot that holds an `Int64` which happens to
  name a cell is read as a reference; any other slot "is itself the operand"
  (`vortex_core.cpp:384-399`). A wing slot that is a data integer smaller than the cell count would
  be silently misread. A typed reference removes the guess (section 5).

## 2. How a wing is laid out today

### 2.1 Slot cells and dimensions

- The opcode cell has two wings on one dimension, `d.grab`, minted off home at genesis
  (`vortex_core.cpp:53`; the model is `design/vortex-hyperstructural-runtime.md` §3.1). Inputs hang
  posward (`+d.grab`), outputs negward (`-d.grab`). Within a wing the slots chain posward on
  `d.step`. There is no ordinal dimension: position is rank order.
- `bindInput` mints `arena_.makeScalarCell(static_cast<std::int64_t>(operand))`
  (`vortex_core.cpp:413`), links the first slot to the opcode on `+d.grab` and each later slot to
  the tail of the `d.step` rank (`:415-424`; `rankTail` is a walk, so binding is quadratic in
  operand count, harmless at 2 to 10). `bindOutput` is the same on `-d.grab`
  (`vortex_core.cpp:426-442`). Both refuse silently when either cell is not in the arena.
- An arena scalar cell carries bits only and no content span (`arena_manifold.hpp`, the
  `makeScalarCell` comment: "an arithmetic-heavy evaluation allocates no content at all"). A slot is
  therefore one `CellSlot` (32 bytes, `zigzag/manifold.hpp:357`) plus one 12-byte `DimLink` for
  `d.step`, and the first slot of a wing also has one for `d.grab` (`manifold.hpp:293-310`): 44
  bytes per slot, 56 for the first. The slot count per op is the operand count.
- The slot is not the operand. The operand is a separate cell: a literal scalar, a temporary, a
  result, a dimension cell, a reference cell. The slot only says which. Shared operands are the
  normal case: the stdlib and the compilers reuse one cell for many ops.
- An exported or promoted program persists a slot as one `MakeCell` operation (64 bytes), one
  `SetLink` for its chain edge (64 bytes), and, because the number is an arena number, one more
  `SetValue` that rewrites the bits (`program_export.cpp:572-578`, after the first `SetValue` loop
  at `:556-567`). Three operations per slot today.

### 2.2 Operand counts, variadics and streams

- The count is data on the opcode, not on the wing. `OpcodeInfo::in` and `out` are
  `{fixed, stride, maxGroups}`; `stride == 0` means exactly `fixed`, a positive stride means
  `fixed` head slots then whole `stride`-sized groups, and `maxGroups` bounds how many (unset is
  unbounded). `acceptsOperands` answers the *canonical* shape; `acceptedFormFor` answers the VM's
  accepted execution forms. VAgent reads only the canonical shape through `vagentInputShape` and
  `vagentOutputShape`, so a legacy VM form is not a form a VAgent fragment may use.
- Accepted execution forms are a finite list of `{in, out, dimension layout}` entries
  (`OpcodeInfo::acceptedForms`) when one canonical `{fixed, stride}` cannot describe the VM's
  behavior. That is how `Add` keeps its unary copy and binary arithmetic, `Link` its 3-input read
  and 4-input write, `New` its mint and pre-bound-output forms, `Value` its read and replacement
  forms, and `Linked` its legacy 3/5-input forms and ignored tail while staying canonically 4 or 6.
  A form can name its own dimension operands: a 5-input `Linked` has no filter dimension at slot
  4, while the 6-input form does. `operandNamesDimension` and `groupDimensionOperandAt` resolve
  layout through the accepted form, so relocation and held-closure capture do not treat an ignored
  tail as a dimension.
- A variadic opcode is just a longer rank. The stdlib's variadic builders and the VQL/VPL emitters
  append slots one by one; `VqlMaskLinks`'s dimension and keep-bits pairs are `stride == 2` groups
  that export walks (`program_export.cpp:326-345`).
- A stream or an iterator is a property of the **operand** cell, kept in VM maps keyed by the
  operand's cell number (`streamSlots_`, `iteratorSlots_`, `cellReferences_` in `vortex_vm.hpp`).
  The wing slot is invisible to them. `VortexVM::runtimeSlot` maps an operand to a frame-local
  backing cell after `wingOf` has resolved it (`vortex_frames.cpp:358-377`). So a representation
  change in the slot touches none of the stream, iterator, frame or group machinery.
- Slots that are pipelines' heads: a parameter cell may head a `+d.spin` pipeline
  (`design/vortex-hyperstructural-runtime.md` §3.2); the pipeline hangs on the **operand** cell, so
  fan-out of an operand shares its pipeline, and export follows it (`program_export.cpp:289-291`).

### 2.3 What is also an integer reference but is not a wing slot

These share the relocation map and are out of scope for the flip, but decide whether the map can be
deleted (section 6.5): frame descriptor records (`vortex_frames.cpp:90-105`), closure and bindings
records (`vortex_closures.cpp:183`, `vortex_bindings.cpp:487`), dimension operands (the **operand
cell** is an `Int64` holding a `DimRef`: `program_export.cpp:310-324`, `:346-368`), cursor program
counters (`program_export.cpp:455-457`), the `d.vql.dim` and `d.vql.nested` boxes
(`program_export.cpp:57-100`, in flight as C6), and VAgent's ref-boxes and convention cells
(`vagent/compiler.cpp:1150-1175`).

## 3. Who writes a slot, and who reads one

### 3.1 Writers

Everything in C++ that creates a slot goes through `VortexCore::bindInput`/`bindOutput`, with one
exception (VAgent). Line counts from `grep -c` over `apps/` and `tests/`:

| writer                                                                                        | `bindInput`/`bindOutput` lines |          emit-site lines through its wrapper |
| --------------------------------------------------------------------------------------------- | -----------------------------: | -------------------------------------------: |
| `vortex/vortex_stdlib.cpp` (builders: arithmetic, `std:goal`, scan, …)                        |                   408 (309+99) |                                            0 |
| `vicon/compiler.cpp`                                                                          |                     96 (80+16) |                                            0 |
| VQL: `vql/compiler.cpp:215,219` wrapper `emitInput`/`emitOutput`                              |                              2 |                  870 over 20 `compile_*.cpp` |
| VPL: `vpl/compiler.cpp:277,282` wrapper                                                       |                              2 | 220 over 10 `lower_*.cpp` + `graph_emit.cpp` |
| vlace: `vlace/lower_context.cpp:148,152` wrapper                                              |                              2 |                                           86 |
| logic compiler (`vortex/logic_compile_core.cpp:404,405,553`)                                  |                              3 |                                            0 |
| `vortex/held_closure.cpp:460,462` (assemble)                                                  |                              2 |                                            0 |
| `vortex/mesh_evaluator.cpp:672,678` (hydrate)                                                 |                              2 |                                            0 |
| `vortex/vortex_core.cpp:620,625` (`std:` entry builder), definitions                          |                              4 |                                            0 |
| **VAgent** `vagent/compiler.cpp:1060-1105`: its own `bindIn`/`bindOut`/`bindInCapture`/`wing` |                   0 (own code) |                                81 call lines |
| tests (62 files) and tools (`vql-shape-probe.cpp`)                                            |                          1,574 |                                            0 |

Apps total: 525 lines that name `bindInput`/`bindOutput`, about 1,200 that reach it through a
wrapper or `bindIn`. None of them passes anything but `(CellRef opcode, CellRef operand)`, so **a
change that keeps that signature touches no call site**. Only the 6 functions in the first rows'
bodies, the VAgent mirror, and tests that build a wing by hand change:

- hand-built wings: `tests/xuzz/transport_and_or_parallel_test.cpp:456,465,633,635`,
  `vortex_closure_test.cpp` (8 lines), `vagent_*` tests (about 60 lines naming `.grab`);
- tests that read a slot as `Int64`: `vagent_fragment_test.cpp:460,479,496`,
  `vagent_lineage_test.cpp:793,809`.

VAgent's mirror matters because it is not a call into the core. `bindIn`/`bindOut` mint the same
`Int64` slot and **also record it** in a per-body inventory (`recRef`, `EmissionRef`,
`vagent/compiler.hpp:73-87`; `compiler.cpp:1060-1070`) so that reify can rebind it to a twin
(`vagent/fragment.cpp:387-410`). `bindInCapture` (`compiler.cpp:1073-1085`) additionally appends the
slot to the binding's `+d.clone` rank tail, so a captured binding is shared and not copied.

### 3.2 Readers

Through the accessor (`inputsOf`/`outputsOf`, which are `wingOf` plus `runtimeSlot`): about 130
lines in 24 files under `apps/` and `tools/`: `vortex_vm.cpp` 59, `program_export.cpp` 10,
`vortex_frames.cpp` 9, `vortex_string.cpp` 8, `vortex_core.cpp/.hpp` 10, `vortex_streams.cpp` 4,
`vortex_resume.cpp` 4, `vagent/meta.cpp:533-534` and `:573`, the two compilers' operand helpers,
`vortex_contracts.cpp:33-34`, `logic_relations.cpp`, `logic_compile_core.cpp`,
`held_closure.cpp:309-313` (capture), `mesh_evaluator.cpp` (seal), `vortex_comparison.cpp:197`,
`vpl/execution.cpp`, `vql/compile_call.cpp`, `tools/vql-rank-benchmark.cpp` and `tools/spikes/`.
Tests: 116 lines. These never see the slot, so they do not change.

Reading the slot cell directly, which does change:

- `VortexCore::wingOf` itself (`vortex_core.cpp:382-399`). The only decoder.
- `program_export.cpp:280-301`: walks both wings, asserts each slot is a non-negative `Int64` naming
  a cell in the arena, registers `slot -> target` in `referenceOperands`, and follows the target's
  pipeline.
- `vortex_vm.cpp:3467-3520` and `:3657-3683`: ref-box lists on `+d.grab`/`+d.step` (they are
  **boxes**, not wings: `Int64` records of an `OpcodeKind` that takes a list). Same shape, separate
  card.
- VAgent lineage and genesis: `vagent/lineage.cpp:150-175` (`restateRefSlots`), `:230-250`
  (`harvestRelocationTargets`), `:500-515`, `vagent/records.hpp:55-70` (`refCell` marker),
  `vagent/p16.cpp` (the re-kind ceremony), `vagent/fragment.cpp:387-410`. These exist because a
  promote cannot see an `Int64` referent (section 6.3).
- Closure, frame and bindings descriptors read their own `Int64` records
  (`vortex_frames.cpp:194-232`, `vortex_closures.cpp:118,624,857,991`,
  `vortex_bindings.cpp:205-210,568`). They are not wings, so they do not move with the flip.

## 4. Design options

### 4.1 Option A: the slot cell is a link to the operand (refused)

The slot becomes a bare cell and a link along an operand dimension names the operand, either ordinal
dimensions (`d.in.0`, `d.in.1`, …) or one dimension.

- **Fan-out fails.** `ArenaManifold::link` maintains both ends and evicts what either end held
  (`zigzag/arena_manifold.cpp:2172-2260`; the header says "exactly as Manifold::applyStructure()'s
  SetLink does"). A slot linked posward to operand `X` on `d.in.0` sets `X`'s negward `d.in.0`
  neighbour to that slot; a second consumer reading `X` at position 0 evicts the first. Using both
  directions on one dimension gets two consumers, not N. A dimension per slot (the slot cell is a
  cell, so it can name a dimension) puts `X`'s link run at one `DimLink` per consumer; the run
  length is a `uint16` and `maxCellLinkRunCount` is 65,535 (`manifold.hpp:346,364`), a ceiling a
  generated program with a shared constant can reach and then has to work around, which the owner's
  "no ceilings users work around" ruling forbids. It also mints a dimension cell per consumer, which
  the dimension directory (`d.dims`) then lists.
- Seventeen `std:goal` holders already named one halt cell (`vortex-export-relocation.md` §12), so
  fan-in is the common case, not the edge case.
- **Hot path.** `linked(slot, dim)` scans the slot's link run, which is in `links_`, a different
  array from the slot (`arena_manifold.cpp:1649-1705`), so the fetch reads two cache lines where it
  reads one today, and a second link run (the operand's) is touched when the operand is read through
  `linked(…, NEG)`. Estimated +1 cache miss per operand; unmeasured.
- **Arena.** Per slot 32 + 12 (`d.step`) + 12 (the operand edge) + 12 on the operand: 68 bytes, 24
  more than today. Persisted: `MakeCell`, `SetLink` (chain), `SetLink` (operand): three operations,
  the same count as today but with no relocation rewrite.
- **Format.** No `CompactOpNode` change, a version bump for the new meaning (the §11 precedent).
- **Benefit it does have.** A link is a real edge, so promote and export walk it with no special
  knowledge and `collectProgramRelocations` loses its wing loop. The cost is that it only works for
  fan-out 1, which is not the data.

### 4.2 Option B: the slot is a reference cell, `ValueKind::OpHandle` (recommended)

The slot stays a bits-only cell, chained exactly as today. Its value kind is `OpHandle` and its bits
name the operand: `core.makeReference`/`setReference`/`referenceTarget` already do this
(`vortex_core.cpp:444-466`, `vortex_core.hpp:297-310`), so `bindInput` is `makeReference(operand)`
followed by the same chain links.

- **Fan-out works.** A reference cell is a value. Any number of slots may name one operand.
- **Hot path: no change in indirections.** `wingOf` today reads the slot with `asInt64(slot)`
  (`arena_manifold.cpp:1852-1873`: one `slot()` lookup, one kind compare, one `bit_cast`), then
  `arena_.contains(ref)`. Option B replaces it with `handleTarget(slot)` (`:1875-1883`: the same
  lookup, the same compare, a `static_cast`). Same cache line (`slots_`), same instruction count.
  What dominates the fetch is outside the slot read: `wingOf` allocates a `std::vector` per call
  (`std::ranges::to<std::vector>`, `vortex_core.cpp:398`), `VortexVM::inputsOf` walks it again
  through `runtimeSlot` (an `activationFrames_.find` when a cursor is active,
  `vortex_frames.cpp:358-371`), and each opcode calls both `inputsOf` and `outputsOf` (for example
  `vortex_vm.cpp:801-802`). That is two heap allocations and at least `2 + n` `linked()` calls per
  executed op. No benchmark isolates it: `VortexBenchmarkTest`
  (`tests/xuzz/vortex_benchmark_test.cpp`) times link allocation and value splice, not operand
  fetch, and `tools/layout-latency-probe.cpp` is a text-layout probe. `tools/vql-rank-benchmark.cpp`
  measures repeated VM execution end to end and is the probe to run before and after (stage 0).
- **Arena growth.** Zero per slot: still one cell plus the same links. Better, one fewer special
  case: today `makeScalarCell(int64)` sets the kind `Int64` and the bits, and `makeReference` sets
  `OpHandle` and the bits (`vortex_core.cpp:455`); both are `mintSlot` plus bits.
- **Format.** No change to `CompactOpNode` (64 bytes, alignment, `offsetof(value) == 56`) and no new
  `ValueKind` (`ops.hpp:155-163`). `OpHandle` already persists with the target as an op index that
  the wire format carries as a `MicroversionId` (`store.cpp:3860-3866`, `:4041-4050`:
  `structureValueTarget`), so a persisted reference is relocated by the existing store serialiser,
  where an `Int64` is opaque to it. A program stored by the old reader has `Int64` slots the new
  `wingOf` will not read; per AGENTS ("bump the version, don't carry a shim") bump
  `opsSegmentFormatVersion` 3 to 4 (`segmented_ops_spool.hpp:58`) so old stores are refused by name,
  as `ctltargets` did 2 to 3. No sample fixture holds a Vortex program (`grep` over
  `tests/samples/`), so nothing is regenerated.
- **Persisted cost.** `MakeCell` with kind `OpHandle` needs its target to exist when it is minted
  (`Store::makeOpHandle` throws otherwise, `store.cpp:847-852`); a cycle (a loop's back edge held as
  a slot) needs the delayed `SetValue` that promote already implements
  (`arena_manifold.cpp:3029-3050`, `:3205-3270`), and export already does as its second loop. Net:
  two operations per slot instead of three, because the bits are written once as the mapped
  persisted target (the pattern at `program_export.cpp:566-570`, which today applies only to
  `referenceHolders`).
- **Reclaim, settle, copy-out.** None of them copies a wing. `ArenaManifold::compact()` rewrites
  storage offsets, not cell numbers (`arena_manifold.cpp:2734-2780`). `copyOut` refuses an
  `OpHandle` value, correctly: "its value is a handle into the program being released"
  (`zigzag/arena_copy_out.cpp:85-88`, `arena_copy_out.hpp:37-38`), and a wing slot is part of the
  program being released. Held closure capture and assembly go through `inputsOf`/`bindInput`
  (`held_closure.cpp:309-313`, `:460-462`), so a held copy gets new slots made by the new
  `bindInput` and nothing else is needed. One unverified risk: the VQL reclaim copy
  (`zigzag/arena_topology_copy.cpp:45-48`) treats handle kinds specially; confirm a program
  reachable from a root survives it before stage 2.
- **Mesh.** The sealed artifact wire form names operands by artifact-local cell index
  (`VortexInstruction::inputs`, hydrated at `mesh_evaluator.cpp:660-680`); the slot is rebuilt by
  `bindInput` on each worker. No wire change.
- **Does it delete the integer rewriting?** For wings, yes. The wing loop in
  `collectProgramRelocations` (`program_export.cpp:280-301`) stops registering `slot -> target` and
  only validates, and the slots are written by the generalised "an `OpHandle` is relocated by what
  it names" rule that today covers `referenceHolders`. Promote follows an `OpHandle` that the caller
  vouches for (`PromotionBudget::relocatedHandles`, `arena_manifold.cpp:2958-2962`, `:2988-2994`),
  mints the target, and orders the mint (`:3029-3050`), so the operand cells that §14 found
  unreachable are reached by the same walk, and the post-promote rewrite in
  `promoteAndAttachToStore` (`vortex_host.cpp:660-700`) drops its wing half. See section 6.5 for
  what remains.
- **What B costs.** (1) `wingOf`'s `Int64` fallback ("the slot is itself the operand") must go or be
  re-expressed (section 5). (2) The vouching list for promote is one `CellRef` per slot, built by
  the same wing walk; a marker per slot (`d.mesh.relocation`, `vagent/records.hpp:55-70`) would add
  a marker cell, a link and a `DimLink` per slot and is refused (section 7). (3) `ascii_visualizer`
  and `zigzag_visualizer` print an `OpHandle` as `OpHandle (@target)`
  (`vql/ascii_visualizer.cpp:694-698`), which is the right rendering and needs no change. (4) A slot
  now reads as no `Int64` (`asInt64` returns nullopt), so every test that reads a slot as a number
  changes (5 lines found).

### 4.3 Option C: the operand cell is the slot (refused)

Link the operand itself into the wing rank, `op +d.grab -> X +d.step -> Y`. `wingOf` already allows
it (the fallback returns `masterOf(slot)`, `vortex_core.cpp:399`).

- **Fan-out is impossible.** `X` has one `d.step` posward neighbour, so `X` can sit in one wing
  once. A literal reused by two ops, or an operand read twice by one op, is the normal case.
- It would also let an operand's own `d.step` links collide with whatever else ranks it on `d.step`
  (every pipeline, every `d.step` list the stdlib builds).
- Kept only as a **degenerate** read path for one reason: today's fallback. It is the ambiguity in
  section 5, and B deletes it.

### 4.4 Option D: the slot is a member of the operand's clone rank (refused)

`vagent/compiler.cpp:1073-1085` (`bindInCapture`) already appends a slot to the binding's `+d.clone`
rank tail, and `wingOf` falls back to `masterOf(slot)`. Made universal, every slot would be a clone
of its operand. It is a link (so promote and export walk it) and fan-out works because a rank has no
fixed arity.

- **Hot path is worse than today and grows with fan-out.** `cloneMaster` follows `-d.clone` to the
  head of the rank (`arena_manifold.cpp`, `cloneMaster`), O(position in the rank); the k-th consumer
  of a shared constant walks k cells, and appending walks `rankTail` (O(N) per bind, quadratic to
  compile N consumers). A constant used by a thousand ops is a thousand-cell chain.
- **Identity is wrong.** A slot appended to the clone rank of an operand that is itself a clone
  resolves to the group's master, not to the operand: `masterOf(slot)` loses which cell was named,
  and the VM's per-operand maps (`streamSlots_`, `iteratorSlots_`, `cellReferences_`,
  `localBacking`) are keyed by the operand cell. `d.clone` is "shared identity" for variables and
  Vlog; using it for "is used by" conflates two meanings in one rank.
- Writes through a clone resolve to the master (`writeValue`, `writeGuard_`), which is a semantic
  change for output wings.

### 4.5 Option E: a link carrying the use, via a per-use cell on a per-operand rank (refused)

An operand-side "uses" rank on a dimension `d.use` whose members are the slot cells:
`X +d.use -> slot1 +d.use -> slot2 …`. Unbounded fan-out, and a reverse index for free ("who reads
X"). But a slot then belongs to **two** `d.use` ranks if it were also read from the opcode side, and
the slot must still name which operand it points at: a slot's `d.use` predecessor chain ends at the
operand, so reading it is a walk to the rank head, the same cost and the same identity problem as D.
Refused with D.

### 4.6 Options compared

| option                 | fan-out | VM fetch cost                         | arena bytes per slot |           persisted ops per slot | `CompactOpNode` | version     | deletes wing rewriting |
| ---------------------- | ------- | ------------------------------------- | -------------------: | -------------------------------: | --------------- | ----------- | ---------------------- |
| today (`Int64` number) | yes     | 1 slot read                           |                   44 |          3 (make, link, rewrite) | unchanged       | n/a         | no                     |
| A link per slot        | **no**  | 2 reads (slot, link run) +1 miss      |                   68 |             3 (make, link, link) | unchanged       | bump        | yes, but unusable      |
| **B reference cell**   | yes     | 1 slot read, same cost                |                   44 | 2 (make, link; bits mapped once) | unchanged       | bump 3 to 4 | **yes** (wings)        |
| C operand is the slot  | **no**  | none                                  |                   12 |                                1 | unchanged       | bump        | yes, but unusable      |
| D clone-rank member    | yes     | O(rank position) walk; wrong identity |                   56 |                                3 | unchanged       | bump        | yes                    |
| E per-operand use rank | yes     | O(rank position) walk                 |                   56 |                                3 | unchanged       | bump        | yes                    |

The byte column is `CellSlot` 32 plus `DimLink` 12 per dimension the slot is on; the A column adds
the operand edge on the slot and a second one on the operand. Persisted operation counts are from
`exportProgram`'s two `SetValue` loops (`program_export.cpp:556-578`) and the `setLink` loop at the
end.

## 5. The guess in `wingOf`, and what a typed reference removes

`wingOf` reads a slot's `Int64`, and **if it names a cell the arena can reach** it is a reference;
otherwise "the slot is itself the operand" (`vortex_core.cpp:384-399`). The test is the value, not
the kind. A slot that is itself an operand and holds the integer 7 in an arena of 100 cells resolves
to cell 7. I did not find a writer that creates such a slot (`bindInput` always mints a reference
slot; `bindInCapture` also mints an `Int64(binding)`), so the branch may be dead, but nothing proves
it and no test pins it. A typed reference makes the question unnecessary: a slot is an `OpHandle` or
it is refused by name. It is the same argument §9 of the export note made against "relocate any
`Int64` that looks like an arena number", applied to the reader.

## 6. Consequences, per area

### 6.1 Blast radius, option B

| area                     | files | approx. lines | what changes                                                                                     |
| ------------------------ | ----: | ------------: | ------------------------------------------------------------------------------------------------ |
| core accessor and writer |     2 |      about 40 | `bindInput`, `bindOutput`, `wingOf` in `vortex_core.{hpp,cpp}`; `slotTarget` accessor            |
| export and promote       |     2 |      about 80 | `program_export.cpp` wing loop, generalised handle rule, `vortex_host.cpp:660-700` rewrite       |
| VAgent                   |     7 |     about 250 | `compiler.cpp:1060-1105`, `fragment.cpp`, `lineage.cpp`, `records.hpp`, `p16.cpp`, `genesis.cpp` |
| format version           |     1 |             2 | `segmented_ops_spool.hpp:58`, plus the by-name refusal text                                      |
| tests                    |   ~12 |     about 150 | tests that read a slot as `Int64`, hand-built wings, the export/promote tests, a new slot test   |
| call sites               |     0 |             0 | the 1,750 emit sites keep `(opcode, operand)`                                                    |

No fixture is regenerated: `tests/samples/` holds no Vortex program, and `CompactOpNode` does not
change. The two arena-level suites that assert layout are `tests/xuzz/vortex_core_test.cpp` (slot
reads), `tests/xuzz/promote_program_test.cpp` and `jump_indirect_test.cpp` (persisted slots).

### 6.2 Risk areas

- **Performance.** The slot read is unchanged; the per-op allocations (section 4.2) are the real
  cost and are independent of this change. Risk is that a surrounding cleanup is attributed to it,
  hence stage 0.
- **Mesh wire format.** Unchanged (section 4.2).
- **VAgent genesis.** The largest risk. VAgent's fragments record each slot as a ref and replay it
  by rebinding (`fragment.cpp:387-410`); an `OpHandle` slot must still be rebound to the twin, by
  setting the handle bits instead of the `Int64`. The lineage restate and the P16 ceremony are
  written for `Int64` and are partly deleted (section 6.3). `vagent_p15_test`, `vagent_p16_test`,
  `vagent_lineage_test`, `vagent_fragment_test`, `vagent_genesis_test` gate it.
- **Stdlib builders.** No change in call shape. Builders that read their own slot back (a handful
  that call `arena.asInt64` on a wing slot) are found by the new `slotTarget` accessor refusing to
  compile against `asInt64`; none was found by `grep` in `vortex_stdlib.cpp`.
- **Promote.** The vouching list is the one new coupling. It must contain every slot cell the walk
  will reach, or promote refuses the program by name ("a reference cell made by a layer that writes
  no marker … is otherwise refused", `arena_manifold.hpp`, `relocatedHandles` comment).

### 6.3 What VAgent can delete once slots are references

The P16 ceremony re-kinds every marked `Int64` ref cell to `OpHandle`, publishes, then restores it,
because "a live `OpHandle` slot reads as no `int64`, so no op may run while re-kinded cells stand"
(`vagent/p16.cpp:9-30`). `restateRefSlots`/`harvestRelocationTargets` exist because "promote cannot
see an `Int64`-carried referent" (`vagent/records.hpp:55-60`; `lineage.cpp:150-250`). For wing slots
both are unnecessary once the slot is an `OpHandle` natively and is vouched for. They stay for the
other four ref classes the inventory lists (a jump/branch/choice reference, a ref-box, a
`dimConstant`, a callsite convention cell; `vagent/compiler.hpp:65-71`) until those convert. So the
deletion is partial: wing slots leave the marker inventory, the harvest and the ceremony's slot set,
and the rest of the machinery shrinks only as the other classes convert.

### 6.4 Reclaim, settle, copy-out

Covered in section 4.2. No path copies a wing; all copy a result. The VQL reclaim copy through
`arena_topology_copy.cpp` is the one to check in stage 2.

### 6.5 Can the relocation map's integer rewriting be deleted entirely

Not by slots alone. `ProgramRelocations::references` (`program_export.hpp:26`) also carries:

1. frame, closure and bindings descriptor records (`addFrameReferences`, `collectClosureReferences`,
   `program_export.cpp:111-170`);
1. dimension operands (the operand cell is an `Int64` naming a `DimRef`: `:310-324`, `:346-368`);
1. cursor program counters (`:455-457`);
1. the `d.vql.dim` / `d.vql.nested` boxes (`collectBoxes`, `:57-100`; C6, in flight).

After B, `references` holds only these, `referenceHolders` becomes "every `OpHandle` in the arena"
(so `collectProgramRelocations` no longer needs to discover them), and the map shrinks to a list of
integers that name cells. Deleting it needs each of the four converted, each a separate card: (1)
descriptor records as reference cells, (2) a dimension operand as a reference cell to the dimension,
(3) the cursor counter as a reference on the cursor cell, (4) C6.

## 7. Refused alternatives

- **A link per slot, ordinal or not** (option A): fan-out breaks it and a per-consumer dimension has
  a ceiling that users would work around.
- **The operand is the slot** (C): fan-out is the normal case.
- **A clone-rank member** (D, and E): O(rank position) per fetch, wrong identity.
- **A marker per slot** (`d.mesh.relocation → "cell"`, as VAgent does for ref-boxes): one extra
  cell, link and `DimLink` per slot (more than 100 bytes persisted) to tell promote what the slot's
  kind already says. Vouching through `relocatedHandles` costs one `CellRef` in a span.
- **Teach `ArenaManifold::promote` that a slot is a reference** (a layer-crossing change the
  `promotefix` note refused: it would carry Vortex's operand layout into the zigzag layer), or make
  promote treat every `OpHandle` as relocating: it is the guess `relocatedHandles` was added to
  avoid ("promote guessing from an OpHandle's kind alone"). Kept as the fallback if building the
  vouching list proves wasteful, and then it is its own core approval.
- **A new `ValueKind` for operand slots.** `ValueKind` is a 3-bit field in `CompactOpNode::flags`
  (`ops.hpp:149-165`), 8 values, 7 used. Spending the last one for a distinction `OpHandle` already
  carries ("this cell names that cell") is not warranted.
- **Keep `Int64`, declare it relocatable** (the export note's option A, §13.9): an integer that
  names a cell is the thing the rule forbids.
- **Remove the VM's two-vector fetch while doing this.** A separate optimisation; bundling it makes
  the performance claim unmeasurable.

## 8. Staged path

Each stage is separately mergeable and testable; stage 2 is the only one with a format bump.

- **Stage 0, baseline, no code.** Run `tools/vql-rank-benchmark` (and add a micro-benchmark in
  `vortex_benchmark_test.cpp` that times `inputsOf`/`outputsOf` on a 3-operand op) headless under
  the XDG redirect, record the numbers in this note. Without it no later cost claim holds.
- **Stage 1, one accessor.** Add `VortexCore::slotTarget(CellRef slot) -> optional<CellRef>` and
  `VortexCore::wingSlots(opcode, side)` and route `wingOf`, the export wing loop
  (`program_export.cpp:280-301`) and VAgent's `restate`/`harvest` through them. No representation
  change, so no format bump and no fixture. **This is the smallest step that pays for itself**: it
  replaces four hand-written `asInt64`-names-a-cell decodes with one, makes the guess in section 5
  visible in a single function (so it can be deleted or pinned by a test), and is the seam stage 2
  flips.
- **Stage 2, flip the representation.** `bindInput`/`bindOutput` mint `makeReference(operand)`;
  `wingOf` and `slotTarget` read `handleTarget`; delete the `Int64` fallback (needs the VM-semantics
  approval below); `program_export` validates and writes slots as reference holders and the wing
  half of the map goes; `promoteAndAttachToStore` vouches for the slots and drops its wing rewrite;
  VAgent's `bindIn`/`bindOut`/`wing` and `bindInCapture` mint the same kind; bump
  `opsSegmentFormatVersion` 3 to 4; update the 5 tests that read a slot as a number. Re-run
  `promote_program_test`, `jump_indirect_test`, `vortex_*_export_test`, the VAgent suites and the
  E2E.
- **Stage 3, delete the VAgent compensation for wing slots** (section 6.3): the slot half of the
  marker inventory, `restateRefSlots`, and the P16 ceremony's slot set.
- **Stage 4, other integer references, one card each** (section 6.5), after which
  `ProgramRelocations::references` is empty and the map is deleted.

## 9. Core changes, each needing its own approval

Per the standing ruling that each core or standard-library change needs its own approval:

1. `VortexCore::bindInput`/`bindOutput`/`wingOf` represent a slot as an `OpHandle` reference cell,
   and `opsSegmentFormatVersion` 3 to 4 (stage 2). Justification: section 4.2.
1. The VM-semantics change that a slot that is not a reference is refused by name, deleting the
   "slot is itself the operand" fallback (stage 2). Justification: section 5.
1. `promoteAndAttachToStore` vouches for every slot through `PromotionBudget::relocatedHandles` (no
   `ArenaManifold` change). If the owner prefers promote to treat every `OpHandle` as relocating,
   that is a separate `ArenaManifold::promote` approval (section 7).
1. VAgent's recording and ceremony changes (stages 2 and 3).
1. Each card of stage 4.

## 10. Open questions for the owner

1. Is an `OpHandle` reference cell the intended reading of "a cell or a link"? The export note
   accepted it for `JumpIndirect` and return frames; this makes it the universal operand form.
1. May the stage 1 accessor land first, on its own, as a pure refactor?
1. Should the per-op `std::vector` allocations in `wingOf` and `VortexVM::inputsOf` be a separate
   card after stage 0 measures them?
1. Should the reclaim copy check (section 4.2) be a stage 1 test, before the flip?

## 11. Stages 0 and 1: results (2026-12-04, branch `slotaccess`)

The owner approved stages 0 and 1 on 2026-12-04. Stage 2 (flip the representation, delete the
fallback, bump the ops format) and everything after it remain unapproved.

### 11.1 Stage 0: the baseline

- `VortexBenchmarkTest.OperandFetchThroughput` (`tests/xuzz/vortex_benchmark_test.cpp`) times
  `inputsOf` then `outputsOf` on every opcode of a compiled VQL program (the rank query and its
  filtered form: 86 opcodes, 161 slots) and on 64 hand-built ops of 3 inputs and 1 output (256
  slots). Each sample is 200 sweeps; the printed figure is the median of 21 samples, nanoseconds per
  `inputsOf`+`outputsOf` pair. It asserts no bound (the machine is not fixed) and prints
  `[ BENCHMARK ]` lines like its neighbours.
- `tools/vql-rank-benchmark` (`make vql-rank-benchmark`, which is not in the default `make`), rank
  size 256, 30 repeats, plain and `--functor`. The figure is `median_run_us` of one 2,065-cycle run.

Baseline, `feature/vql-completion` at `c809a367` plus the benchmark test, nothing else running on
this worktree (median of 5 runs):

| measure                                      | median | runs                          |
| -------------------------------------------- | -----: | ----------------------------- |
| operand fetch, compiled VQL (ns per pair)    |  148.7 | 183.9 144.5 137.8 161.3 148.7 |
| operand fetch, 3 in 1 out (ns per pair)      |  295.2 | 299.8 271.2 264.3 295.2 305.8 |
| `vql-rank-benchmark` plain (`median_run_us`) | 2877.5 | 3441 2747 2921 2877 2920      |
| `vql-rank-benchmark --functor`               | 2909.0 | 3490 2807 2909 2912 2805      |

The first run of each series is cold and runs high.

### 11.2 Stage 1: what changed

One accessor pair and one slot lister, in the Vortex core layer (`vortex/vortex_core.{hpp,cpp}`,
namespace `zigzag::vortex`):

- `slotTarget(arena, slot) -> std::optional<CellRef>`: the one decode of a slot. It is nullopt for a
  cell that is not an `Int64`, a negative value, or a value wider than a `CellRef`. It says what the
  cell holds, not whether that cell exists; a caller that needs a live target adds `arena.contains`.
- `makeSlot(arena, target) -> CellRef`: the one writer of a slot's value, so reader and writer are a
  pair that stage 2 flips together.
- `VortexCore::wingSlots(opcode, side)`: the slot cells of a wing, lazily (a `RankView`), where
  `inputsOf`/`outputsOf` list what the slots name.

Readers and writers routed through them:

| site                                                                               | before                                 | after                                   |
| ---------------------------------------------------------------------------------- | -------------------------------------- | --------------------------------------- |
| `VortexCore::wingOf`                                                               | inline `asInt64` lambda, own rank walk | `slotTarget` + `wingSlots`              |
| `VortexCore::bindInput`/`bindOutput`                                               | `makeScalarCell(int64)`                | `makeSlot`                              |
| `program_export.cpp` wing loop                                                     | own walk, own range checks             | `wingSlots` + `slotTarget` + `contains` |
| `vagent/compiler.cpp` `bindIn`, `bindOut`, `bindInCapture`, `bindInNamed`          | `makeScalarCell(int64)`                | `makeSlot`                              |
| `vagent/records.hpp` `refCell`                                                     | `makeScalarCell(int64)`                | `makeSlot`                              |
| `vagent/lineage.cpp` `restate`, `harvestRelocationTargets`, the marked-ref harvest | `asInt64` + `static_cast<CellRef>`     | `slotTarget`                            |
| `vagent/p16.cpp` re-kind ceremony                                                  | `asInt64` + `static_cast<CellRef>`     | `slotTarget`                            |
| `vagent_fragment_test.cpp` (3 lines), `vagent_lineage_test.cpp` (2 lines)          | `asInt64` compared with a cast         | `slotTarget`                            |

`vagent/fragment.cpp` has no slot decode: the plan's citation (`:387-410`) is the recipe writer,
which records slots but never reads one.

Not converted, on purpose: the other `Int64`-carried references in VAgent that are not wing slots
(the `+d.owner`/`+d.holder` scope arms at `lineage.cpp:106`, the ops-member positions at
`lineage.cpp:331`, the jump/branch/dimension convention cells at `compiler.cpp:1150-1169`, the
callsite argument cell at `:2086`, `records.hpp:104`). They are separate classes of reference that
stage 2 does not flip (section 6.3); routing them through a slot accessor would claim a uniformity
they do not have. They belong to the stage 4 cards.

`program_export`'s wing loop kept its loud cycle refusal: the rank view stops quietly at a ring or a
self-link, so the loop also refuses a wing whose last slot still has a successor.

No representation change, no format change, no fixture.

### 11.3 Where `wingOf` guesses: every case that reaches the fallback

The guess is now one named function, `VortexCore::slotIsOperand`, with a trace-level log line in the
`vortex.slot` category. To find every case, a temporary `stderr` line was put in it and all three
test binaries (`xuzz_test` 5,486 tests, `zigzag_test`, `gleditor_test`) were run against a full
`make` (so the child processes the end-to-end tests launch carried it too, though their stderr is
captured). It was removed afterwards.

It was reached 5 times, in 2 tests, and nowhere else:

| test                                                                                                  | hits | what the slot is                                                  |
| ----------------------------------------------------------------------------------------------------- | ---: | ----------------------------------------------------------------- |
| `TransportAndOrParallelTest.Model1OracleRecomputationFastForwardsWithoutPushingAncestorChoicePoints`  |    4 | a plain (valueless) cell hung on the wing by hand: not an `Int64` |
| `TransportAndOrParallelTest.Model2ShadowDeltaPrefixPreservesParentLogicBindingsAtDepthGreaterThanOne` |    1 | the same                                                          |

Both are in `tests/xuzz/transport_and_or_parallel_test.cpp` (`:456`, `:465`, `:633`, `:635`), which
link the operand cell itself onto `+d.grab` instead of calling `bindInput`. No compiler, stdlib
builder, VAgent emitter or CLI path hit it: every production slot is an `Int64` naming a live cell.
The two sub-cases of the guess are:

1. The slot is not an `Int64`: read as the operand itself through its clone master. Reached by the
   two tests above.
1. The slot is an `Int64` that names no cell the arena holds (negative, wider than a `CellRef`, or
   past the arena's last cell): also read as the operand itself. Reached by nothing in the suite.

The third behaviour is the ambiguity of section 5: an `Int64` operand cell hung on the wing whose
number happens to name a live cell is read as a reference. No test or producer does this.
`VortexCoreTest.AWingSlotThatNamesNoCellIsReadAsTheOperandItself` now pins all three, so removing
the fallback (stage 2, a separate approval) shows up as a deliberate test change. The evidence says
the fallback can be deleted if the two transport tests are changed to build their wings with
`bindInput`; that is the whole cost found.

### 11.4 After: stage 1 is not neutral, it is faster

The machine was heavily loaded when the after run was made (load average 36 on 32 cores, other
agents building), so absolute numbers are about 1.5 times the quiet baseline and the baseline column
above cannot be compared with them. The comparison that holds is an interleaved A/B: the stage 0
binaries and the stage 1 binaries alternated, 9 pairs, median of 9, same load.

| measure                                   | before (`c809a367`) | after (stage 1) | change |
| ----------------------------------------- | ------------------: | --------------: | -----: |
| operand fetch, compiled VQL (ns per pair) |               240.7 |           173.9 |  -28 % |
| operand fetch, 3 in 1 out (ns per pair)   |               421.1 |           257.6 |  -39 % |
| `vql-rank-benchmark` plain (us)           |              4640.5 |          4282.4 |   -8 % |
| `vql-rank-benchmark --functor` (us)       |              4654.8 |          4315.3 |   -7 % |

The cause is in the old lambda, not the new one. `wingOf` ended its chain with
`.value_or(masterOf(slot))`, and `value_or` evaluates its argument eagerly, so every slot paid a
`cloneMaster` walk whether or not the slot was a reference. The fallback now runs only when needed
(`slotIsOperand`). That is a free consequence of making the guess a named branch, and it prices the
guess: it was about a third of operand fetch. The rank benchmark moves less because most of its time
is in the VM around the fetch. Stage 2's flip should be compared against the "after" column.

### 11.5 Linked's row

`Linked`'s row said `in = exactly(4)` while the VAgent compiler emits six operands for a filtered
step (`vagent/compiler.cpp:1727-1735`, the filter's dimension and direction after the follow flag),
and the VM reads at most six (`vortex_vm.cpp:3464-3480`). The table is the truth, so the row is now
`pairsAfter(4)`: four, then any whole number of (dimension, direction) pairs. The table cannot say
"four or six", so it also admits eight and ten, which the VM ignores rather than refuses; the row
carries that comment.

What relied on the old count: `vagent`'s `validate` reads `in.fixed` and the stride from the table
`mintMetaBindSet` fills, so a filtered `Linked` in a fragment was refused by arity before and is
accepted now (`VagentArityTest.LinkedTakesFourOperandsAndAFilterPairAndOneOutput` pins it);
`program_export` consults `in.fixed` for the optional filter dimension (`dimensionOperands`
`{1, 4}`) and does not call `acceptsOperands` for `Linked`, so export was never refused by the
count. `OpcodeTablesAgreeTest.LinkedAcceptsTheFilterPairAndNothingBetween` pins the row. Nothing
else read it: `kCountChecked` does not list `Linked`.

## 12. Stage 2: results (2026-12-09, branch `slotrefs`)

Approved by the owner on 2026-12-08. Three changes, one format bump.

- **The flip.** A wing slot is an `OpHandle` reference cell naming its operand (`makeSlot` calls
  `ArenaManifold::makeReference`, `slotTarget` is `handleTarget`). `bindInput`, `bindOutput` and
  VAgent's `bindIn`, `bindOut`, `bindInCapture` and `bindInNamed` keep their signatures. A target
  the arena does not contain is refused by name. The numbered-Int64 reading survives only as
  `cellNumber`/`makeCellNumber`, for the references stage 4 converts.
- **The fallback is gone.** `slotIsOperand` is deleted; `wingOf` throws "operand slot N of opcode M
  is not a reference cell". The two hand-wired tests in `transport_and_or_parallel_test.cpp` use
  `bindInput`/`bindOutput`, and `VortexCoreTest.AWingSlotThatNamesNoCellIsReadAsTheOperandItself` is
  now the refusal test. `VortexCore::wingOwner(slot)` answers structurally which opcode owns a slot.
- **Promote vouching.** Promote follows an ephemeral handle only when it is vouched
  (`PromotionBudget::relocatedHandles`) or marked. Callers that carry programs pass
  `referenceHandles(arena)`; `ArenaManifold::promote` is unchanged. Export vouches every handle
  through `referenceHolders` already.
- **Format.** `opsSegmentFormatVersion` 4 to 5, version 4 refused by name naming both numbers.
  Export writes two operations per slot, not three. `xudu-dump --section=ops` of every fixture is
  identical before and after; only the header (`format=5`) differs. Fixtures regenerated.
- **C4 pins closed.** `Find`, `FieldSet` (`cellNumberOperand`) and `ProjectTopology`
  (`groupDimensionOperand`) are described in the opcode table, so the one relocation map covers
  them; `gaps()` in `opcode_roundtrip_test.cpp` is empty. A plain VQL `project(...)` outside a
  lambda exported and promoted fine once the table row existed;
  `OpcodeRoundTripTest.AVqlProjectCopyExportsAndPromotesAndRunsTheSame` pins it from VQL source.
- **Reclaim copy.** `CopyOut` carries an `OpHandle` with its target and re-points it, so a program
  reachable from a result survives the release intact
  (`VortexProgramCopyOutTest.AProgramReachableFromAResultSurvivesTheRelease`); `copyTopology`
  refuses a slot by name (`...TheTopologyCopyRefusesAProgramSlotByName`).
- **Measured** (interleaved A/B against `ee97d2f4`, 9 pairs, medians, load about 9): operand fetch
  104.1 to 91.0 ns (compiled VQL, -12.6 %) and 162.2 to 141.3 ns (3 in, 1 out, -12.9 %);
  `vql-rank-benchmark` 2546.7 to 2598.2 us (+2.0 %, noise) and `--functor` 2677.7 to 2532.5 us (-5.4
  %). No regression.
- **What stage 3 can delete.** For wing slots only: P16's re-kind and restore (guarded by
  `wingOwner` now), `restateRefSlots` and the harvest of slot referents, the slot half of the marker
  inventory, and `writeReferent`/`wingOwner` guards. The marked Int64 positions stay until stage 4.

## 13. Stage 3: VAgent's slot compensation, deleted (2026-12-09, branch `slotstage3`)

Approved by the owner on 2026-12-09. Wing slots only; the marked `Int64` positions stay for stage 4.

### 13.1 What the instrumented run showed

A temporary `stderr` line at each site, all of `xuzz_test` (5,486 tests plus the child programs'
output captured), counted what each piece of compensation was handed:

| site                                                 | slot cells seen | what it did to them                                    |
| ---------------------------------------------------- | --------------: | ------------------------------------------------------ |
| `restateRefSlots`' `restate`                         |           2,652 | nothing: `cellNumber` of an `OpHandle` is nullopt      |
| the marked-slot harvest (`harvestRelocationTargets`) |             298 | nothing, same reason                                   |
| P16 `restoreMarked`'s `wingOwner` guard              |               0 | never reached: no test puts a capture head through P16 |
| genesis (e) ordinary arm's `wingOwner` guard         |               0 | never reached, same                                    |

The first two are dead by argument as well: a slot is an `OpHandle` since stage 2, and both read it
through `cellNumber`, which reads `Int64` only. The last two are dead in the tests only because no
test sends a *capture* slot through them; by argument they were live, because every wing slot had a
`+d.refs` record and a `d.mesh.relocation` marker, so `markedCells()` listed it, and an `OpHandle`
in that list is exactly what the restore and (e)'s `OpHandle` arm turn back into an `Int64`. The
guards were the only thing between a live wing and numbers no op can read.

### 13.2 The deletion is at the source: a slot is never marked

Promote follows an operand slot by what it names (`referenceHandles` vouches every slot at every
lineage promote), so the marker and the inventory record that stood in for that were redundant.
Emission no longer writes them, and the three guards go with the cells they guarded.

- `fragment.cpp`: no `+d.refs` record and no marker for a nameless wing slot (`EmissionRef::slot`,
  set by `bindIn`/`bindOut`) or a `cap$N` capture slot. A name-record slot (`bindInNamed`) keeps its
  record: the name is how genesis (e) re-aims the call target, a different job from relocation.
- `meta.cpp` (reify): the copy's `+d.refs` regeneration loses the capture-slot records and markers.
  The ref-capture recipe members and `writeReferent` are untouched: that is how the copy's slot gets
  its value, not compensation.
- `p16.cpp`: the `wingOwner` guard in `restoreMarked` and the `core_` field it needed.
- `genesis.cpp`: the `wingOwner` guard in (e)'s ordinary arm.
- `lineage.cpp`: `restate` no longer follows `+d.refFor` to a slot (the member is restated; the slot
  is a reference), the `refFor` condition in the regenesis harvest filter (a marked cell is never a
  refFor target now), and `restateRefSlots`'s doc, which described a slot population it no longer
  has.

Pinned by `VagentFragmentTest.OperandSlotsTakeNoRefsRecordAndNoRelocationMarker` (a refs record that
marks a wing slot, or a marker on one, in the source or in a reified copy; it fails on the previous
`fragment.cpp`).

### 13.3 What stays, and why

- `writeReferent`'s two spellings and `VortexCore::wingOwner`. Genesis' name arm and reify's
  ref-capture arm write either a slot (`OpHandle`) or an `Int64` dimension constant (`dimRef`,
  `namedRef` cells are not on any wing), and the arm cannot tell them apart without asking the wing.
  They go with the dimension-operand card (stage 4). `wingOwner` is also what the release-closure
  test reads.
- `restateRefSlots`, `harvestRelocationTargets`, `markedRelocationSlots`, and the dense
  `d.mesh.relocation` walk: they now serve only the marked `Int64` cells (recipe members, dimension
  and name-record constants, `refCell` fields).
- P16's re-kind and restore, genesis (e)'s `OpHandle` arm: the same marked cells.
- `referenceHandles(arena)` in both lineage promotes: that is the vouching that lets promote follow
  a slot with no marker.

### 13.4 Left for stage 4

`refCell`/`makeCellNumber` fields and their `d.mesh.relocation` mark; recipe members (position
`Int64`) and the refs records over them; `dimRef`/`namedRef` constants and their name-records;
`restateRefSlots`, the harvests, P16 and (e)'s `OpHandle` arm with them; `writeReferent`'s `Int64`
spelling; the mesh publish fallback; descriptor records, dimension operands, `cellNumberOperand`,
`groupDimensionOperand`, term operands, cursor program counters.

## 14. Stage 4, card 4a: VAgent's record and recipe references (2026-12-09, branch `stage4a`)

Approved by the owner on 2026-12-09 as one card of stage 4. Ruling: references are cells, not
integers.

### 14.1 What changed

- **`refCell` makes a reference cell.** Every record field, member ref, term ref, outbox ref and
  staged-percept ref `refCell` minted as a marked `Int64` is now an `OpHandle` made by
  `makeReference`. It takes no `d.mesh.relocation` mark: both lineage promotes already vouch
  `referenceHandles(arena)`, so promote follows it by what it names. A field naming no cell (an
  absent owner) stays the number 0, the "none" the readers already test. `makeCellNumber` is
  deleted: nothing writes the number spelling through it any more.
- **Readers accept a reference cell.** The `+d.values` reads of those fields in `executor.cpp`,
  `meta.cpp` and `adapter.cpp` go through `referentOf` (handle first, then the number a var slot's
  holder still carries); `intentionField`, `factValue` and the marshalled-args walk (`argValuesOf`)
  read a handle as its referent's number. The kind now says what the mark used to: `argValuesOf`,
  the `bound` store at an awaited percept and the `unmarshalable` refusal for a payload child test
  `handleTarget`, not the marker edge.
- **Recipe members are reference cells.** A member naming a cell (literal, link-tuple endpoint,
  ref-capture, capture slot) is `makeSlot`; the tuple's direction stays a number and the dimension
  anchor stays an `Int64` that is never read (its dimension re-resolves by name). The emitter writes
  no refs records over members. `reify` reads either spelling. **`reify`'s copy keeps marked numbers
  and refs records**: its referents are replay products that genesis re-mints from the patch record,
  and a reference cell makes promote carry them as well, which installed a learned clause twice
  after a checkpoint (`VagentP16Test.LearnCheckpointResumeLearnCheckpointResume`,
  `VagentPlasticityTest.LearnedWeightScheduleSurvivesCheckpointResume`: 2 clauses where 1 is
  expected). The copy's members convert with the learned-clause replay, not before.
- **`Moved`'s rebinding** rewrites a number-carried ref (a var slot's holder) in place, as it should
  have: unlinking the holder orphaned the cell fragment bindings resolved. A reference cell is
  replaced.
- **Mesh publish.** `executeProgram` no longer records operand slots in `references` (they are
  reference cells already), no longer marks any re-kinded cell, and drops the
  `handleTarget.or_else(cellNumber)` fallback: only a reference the artifact carried as a number is
  re-kinded, and publication follows it because every publish vouches its handles.

### 14.2 What was deleted, and what was proved dead

- The recipe-member walk in `restateRefSlots`: deleted; the full suite is green without it.
- The refs records over the emitter's recipe members: deleted (a reified copy keeps its own).
- `refCell`'s marker and `makeCellNumber`: deleted.
- The mesh publish slot marks and the `handleTarget` fallback: deleted; the mesh and opcode
  round-trip tests are green without them.

### 14.3 What stays, and why (measured)

A temporary `stderr` line at the nameless REF-record emission and at P16's `onFlagged` was run
through all of `xuzz_test` (reverted afterwards). Nameless REF-records are still emitted 10 times in
6 tests: `compiler.cpp`'s `reference()` convention cell (a frame-local or member reference, read by
the VM as a number) takes one, so P16's re-kind and restore, genesis (e)'s `OpHandle` arm,
`restateRefSlots`'s refs-record arm, `harvestRelocationTargets` and the dense `d.mesh.relocation`
walk still have real input. The var-slot holder mark written by `storeVarRef` (`executor.cpp`) is
the other input to the dense walk and to the regenesis harvest. Both are VM-read integers, so
converting them is a VM semantics change, which belongs to the later cards (dimension and convention
operands). `namedRef`/`dimRef` constants, `writeReferent` and `wingOwner` are as in section 13.3.

No core change: no VM opcode, arena, promote, opcode table or on-disk format moved, so no version
bump and no fixture regeneration.

### 14.4 Left for stage 4

A reified copy's recipe members (blocked on the learned-clause replay, section 14.1); `reference()`,
`namedRef` and `dimRef` convention cells and the var-slot holder `Int64` mark, then P16's re-kind
and restore, (e)'s `OpHandle` arm, `restateRefSlots`, the harvests and `writeReferent` with them;
the descriptor records' head positions (`decls.cpp`: else, guard, behavior, pattern) and the
`+d.owner`/`+d.holder` scope arms and image ops enumeration; dimension operands,
`cellNumberOperand`, `groupDimensionOperand`, term operands, cursor program counters.

## 15. Stage 4, card 4b: dimension operands (2026-12-09, branch `stage4b`)

### 15.1 What changed

A constant dimension operand is the dimension cell itself, bound as the operand, and the VM reads it
through `resolveCell` (`VortexVM::dimensionOperand`, `groupDimensionOperand`) instead of decoding an
`Int64`. This covers the table's `dimensionOperands` (Link, Break, New, Linked, RankBegin,
ProbeLink, RunCall), the mask rows and ProjectTopology's edge pairs (`groupDimensionOperand`). A
computed dimension comes from `DimByName`, which now `publishesReference`, and is copied with
`CopyCellRefs` rather than `Add`. The VQL, VPL, VLace and VAgent emitters and the stdlib bind the
dimension directly (`shape.first` converts its numeric parameter with `CellOfInt`).

Export no longer rewrites an integer for these operands. A constant operand must be a named cell (it
is refused by name otherwise) and joins the exported axes as the cell it is; references naming
dimensions already joined through `dimensionHolders`. Held closures gained a `HeldDimensionNode`: a
dimension is shared, so the image carries its name and assembly finds it again. The table fields
stay, because the VM now reads them; the export's own `dimensionOperands` map and the mask-dim
special case are deleted.

### 15.2 Format

`opsSegmentFormatVersion` 5 to 6; a version 5 segment is refused naming both numbers. All 18
fixtures regenerated with both scripts. `xudu-dump --section=ops` before and after is identical line
for line on all 18, since a fixture holds no program operands; only the header version differs.

### 15.3 Measurements (A/B against 7276c96c)

`VortexBenchmarkTest.OperandFetchThroughput`, three alternating runs, median ns per inputsOf and
outputsOf pair: base 86.99, 84.71, 92.89; new 103.92, 82.34, 88.55 (noise; no regression).
`vql-rank-benchmark` (rank 256): median run 2361 us base, 2451 us new (about 4%, within run-to-run
spread; compile cell growth 74 to 73).

### 15.4 Not done in this card, with evidence

- `Find` and `FieldSet` subject (`cellNumberOperand`) and VAgent's convention cells (`reference()`,
  `namedRef`, `dimRef` constants) and the var-slot holder mark: VAgent's value model keeps term,
  agent and cell handles as `Int64` cell numbers (`Resolve`/`Bind` outputs, `$owner` ints,
  `cells"..."` ref-boxes). Converting them needs `Resolve`/`Bind` to carry `OpHandle` references: a
  VM and value-model change that is larger than a card and needs its own approval.
- Therefore the dependent deletions stay, because their inputs remain: P16's re-kind and restore,
  genesis (e)'s `OpHandle` arm, `restateRefSlots`, `harvestRelocationTargets` and the dense mark
  walk, `writeReferent`'s `Int64` spelling and `VortexCore::wingOwner`. No instrumented dead count
  was taken because the var-slot holder marks and convention cells still feed each.
- The 4a sentinel (`refCell` fields encoding no cell as 0, about 38 reader sites) is not changed.
- Out of scope as briefed: reified recipe members, descriptor head positions, the
  `+d.owner`/`+d.holder` arms, term operands, cursor program counters, closure records.

### 15.5 Remainder for a stage 4c card

- The VAgent handle value model: `Resolve` and `Bind` carry `OpHandle` references instead of `Int64`
  cell numbers, so `$owner`, term and agent handles and `cells"..."` ref-boxes are cells.
- `Find` and `FieldSet`'s `cellNumberOperand`, and the `reference()`, `namedRef` and `dimRef`
  convention cells with the var-slot holder `Int64` mark.
- The deletions those inputs block: P16's re-kind and restore, genesis (e)'s `OpHandle` arm,
  `restateRefSlots`, `harvestRelocationTargets` and the dense mark walk, `writeReferent`'s `Int64`
  spelling and `VortexCore::wingOwner`, each with a green suite and reverted instrumented counts.
- The 4a sentinel: `refCell` fields encode no cell as 0; absence should be a structural absence and
  readers should return `std::optional` (about 38 sites in `executor.cpp`, `meta.cpp`,
  `adapter.cpp`).

## 16. Stage 4, card 4c: the `refCell` sentinel (2026-12-09, branch `stage4c`)

### 16.1 What changed

A reference field that names no cell is no field. 4a wrote the number 0 for it, and every reader had
to know that 0 meant "none". `refCell` now refuses a referent the arena does not contain (a
`std::logic_error` naming the cause, so a caller that believed the referent existed is told), and
`optionalRefCell` answers `std::optional` for the callers whose referent may be missing. The one
such field is an intention's `owner`: `adoptIntention` writes no `+d.values` link when the owner is
absent, and a new `MetaRuntime::intentionRef` reads a reference field (`owner`, `goal`, `plan`) as
the cell it names or `nullopt`. The executor's `withOwner`, `goalNameOf` and `faultIntention` read
through it instead of testing the number 0. No format or VM change; the Vagent and Vortex suites are
green (1,198 tests), and the full gate is in the progress log.

### 16.2 Not done, with the reason found in the code

Steps 2 to 4 of the card are one change, not three, and it is not a card-sized one.

- `Find` and `FieldSet` read `inputs[0]` as a number (`toInt`) and test `arena.contains`. Their
  subject is nearly always a `Resolve` output. For the subject to be a reference read through
  `resolveCell`, as 4b did for dimension operands, `Resolve` must publish a reference. A dimension
  has `DimByName`, an opcode that only ever yields a cell; `Resolve` yields any value, so it cannot
  join `publishesReference` (`writeCellReferences` would write `noCell` for a string).
- Making `Resolve` carry references means `Bind` writes the bound cell as an `OpHandle` when its
  operand is a published reference, and `Resolve` publishes the target in `cellReferences_` when the
  value cell is a handle, per execution. Both are shared with VQL, VPL and vicon.
- The host side must then bind reference arguments as reference cells. Today `executor.cpp` passes
  `std::vector<CellValue>` (`withOwner` pushes the owner as an `Int64`, `$owner` is
  `intentionField(..).value_or(0)`), and `outcome.result` returns a handle as an `Int64` that
  `refTypedResult` re-reads. `CellValue` has no reference alternative, so the run API needs a
  reference-carrying result and argument form first. That is a VM API change and wants its own
  approval and design.
- Until `Resolve` and `Bind` carry references, the inputs of the dependent deletions are live:
  `compiler.cpp`'s `reference()` and `namedRef` convention cells (VM-read integers) and
  `storeVarRef`'s var-slot holder mark, which feed P16's re-kind and restore, genesis (e)'s
  `OpHandle` arm, `restateRefSlots`, `harvestRelocationTargets`, the dense mark walk,
  `writeReferent`'s `Int64` spelling and `VortexCore::wingOwner`. No instrumented count was taken,
  since nothing that feeds them changed.

### 16.3 Remainder for a card that owns the value model

Design the reference-carrying run API (argument and result), then convert in this order: `Bind` and
`Resolve` publish references; `Find` and `FieldSet` read the subject through `resolveCell` and drop
`cellNumberOperand` with its relocation row; the host binds `$owner`, handles and `cells"..."`
ref-boxes as reference cells; `reference()`, `namedRef` and the var-slot holder become references;
then the deletions of 15.5, each proved dead by an instrumented count. That card changes the ops
format only if the table loses `cellNumberOperand` from a serialised form, which it does not today.

## 17. Stage 4, card 4d: the value model carries references (2026-12-09, branch `stage4d`)

### 17.1 What changed

`CellValue` has a fifth alternative, `CellReference`, so a cell crosses the host and VM boundary as
a reference and never as an Int64 that happens to be its number. `VortexCore::render` reads an
OpHandle cell as a `CellReference`, `writeValue` writes one (refusing a cell the arena does not
hold), and `makeValueCell`/`makeReferenceCell` replace eight per-site visit-and-mint blocks. The run
API needed nothing else: `runFragment`'s arguments and `outcome.result` are `CellValue`, so they
carry references. Every visitor gained a case: VQL comparison (a reference is an identity, equal
only to the same cell, refused by the ordering comparisons), the host's renderer, percept encoding
(a session-local identity is not journalled), vicon's printer, vlace readback (structure is L3's),
the mesh wire (a program names a cell with `VortexReference`).

`Resolve` and `Bind` publish per value. `writeOutput` publishes a `CellReference` output (the slot
names the cell and holds a reference cell) and writes anything else as itself, so `Resolve` needs no
table flag; `writeCellReferences` writes a non-cell value as itself rather than the absent-cell
number. A reference cell is read as the reference, not as the content of the cell it names
(`inputValue`), which is what lets `Value` copy one. `Find` and `FieldSet` read their subject with
`referenceOperand`; `cellNumberOperand` and the relocation map's integer rewrite for it are deleted,
because a term operand is now a reference cell, which the generic reference relocation already
moves. `gaps()` stays empty and the round-trip pins stay equalities. No ops format change: a
reference cell was already an OpHandle, so no version bump and no fixture regeneration.

The host binds `$owner`, frames, payloads, fact values and stored args as references, and the
compiler's `reference()`, `namedRef` and Record literals are reference cells. `CellOfInt` on a
reference is the identity. `Linked`'s ref-boxes (the `cells"..."` ranks) are reference cells.

### 17.2 Not done, with the reason

- Step 5's deletions are not proven dead. The genesis (e) OpHandle arm is live (a copy of a handle
  is now a handle, and the arm counted two where it counted one). P16's re-kind, `restateRefSlots`,
  `harvestRelocationTargets` and the dense walk, `writeReferent`'s Int64 spelling and
  `VortexCore::wingOwner` still have inputs: `storeVarRef`'s var-slot holder still writes an Int64
  with a relocation mark, `refTypedResult` still reads an Int64 result by its descriptor's type (a
  VAgent program's own handle outputs reach `outcome.result` as numbers when an extern returns one),
  and `dimRef` is unchanged. Each is its own conversion, then its own instrumented count.
- Calling a reference's number: `toInt` and `toDouble` of a `CellReference` return the cell number,
  so generic arithmetic does not fault on one. A later card may refuse it.

## 18. Stage 4, card 4e: the last Int64 handles, and the deletions that follow (2026-12-09, branch `stage4e`)

### 18.1 Converted

- `storeVarRef`'s var-slot arm writes a reference into the holder (`writeValue` of a `CellReference`
  makes the holder an OpHandle cell) and mints no `d.mesh.relocation` mark. Promote relocates a
  reference by what it names, so no manifest is needed. The field-initialiser mark in the same file
  goes with it.
- `refTypedResult` is deleted. `MetaRuntime::runFragment` converts a handle-typed Int64 result to a
  `CellReference` at the VM boundary, because the descriptor's declared result type is the only
  honest channel that says which Int64s are cells (`some(5)` and a ref are the same bits). Every
  host caller (`capcall`, field init, `else` recovery, `ask` answers) now sees a reference and reads
  it as one. What is left is the lowering itself: its ops still carry a handle as an Int64 inside
  the VM, and the boundary conversion stands until the compiler emits `MakeReference` for a
  handle-typed result.
- `dimRef`: nothing left. Dimension operands became cells in 4b; only a stale comment named it.
- `toInt` and `toDouble` of a `CellReference` throw a private `ReferenceIsNotANumber`, which
  `executeOpcodeBody` turns into the ordinary typed `Precondition` fault ("a reference names a cell
  and is not a number"). `resolveCell` reads a reference operand as the cell it names. Instrumented
  first: across 5537 xuzz and 267 zigzag tests, no caller reached the old escape hatch.

### 18.2 Deleted, each proven dead

Instrumented counts across the xuzz suite (benchmarks, evidence and subscription excluded) before
the deletion, then a green suite after it.

| deleted                                                                                                           | evidence                                                                                            |
| ----------------------------------------------------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------- |
| `harvestRelocationTargets` and the seed-time call                                                                 | 0 targets in every test; marks exist only after a reify, which follows the seed                     |
| the regenesis state-side marked-ref harvest, `markedRelocationSlots`                                              | its only inputs were var-slot holders and payload cells; both are reference cells now               |
| `restateRefSlots`'s dense mark walk                                                                               | the chain walk reaches every remaining mark (each reify recipe member joins `+d.refs`); suite green |
| the mark minted by fragment emission (`refsRecord`'s nameless branch)                                             | 3 hits, all `reference()` cells, which are reference cells and now take `slot = true`               |
| `storeVar`'s stale-mark clear, `argValuesOf`'s and the ask-reply marked reads, the adapter's marked-Int64 refusal | 0 hits                                                                                              |
| `VortexCore::wingOwner`                                                                                           | its one product caller was `writeReferent`; the spelling now follows the written counterpart's kind |

`writeReferent` takes the kind of an already-written counterpart (the source slot of a reified twin,
the cell itself on a rebind), because a slot that is minted and not yet written has no kind. The
Int64 spelling stays (below).

### 18.3 Kept, with the evidence

All of these have one remaining input: the **recipe members of a reified copy**, which the card list
puts out of scope (they stay marked Int64 positions so genesis can re-mint their referents without
installing the clause twice).

- **P16's re-kind and restore.** 52 re-kinds and 50 restores across 7 tests, every marked cell a
  reify recipe member or its ref-record; `VagentP16Test.LearnCheckpointResumeLearnCheckpointResume`
  and `VagentPlasticityTest.LearnedWeightScheduleSurvivesCheckpointResume` exercise them.
- **Genesis (e)'s OpHandle arm: relocation compensation, not an identity re-aim.** It undoes P16's
  re-kind: promote relocates the re-kinded recipe member as a handle, and the arm writes its target
  back as the Int64 the recipe members are. 94 hits (the P16 and plasticity tests, plus two genesis
  ones). Removing it (an experiment, reverted) fails `VagentP16Test.LearnCheckpoint...` and
  `VagentGenesisTest.FullCeremonyReplaysMutations`, which assert that a rebound slot is an Int64
  again. It goes with P16 when the recipe members become reference cells.
- **`restateRefSlots`'s chain walk.** 89 writes across four genesis tests, all reify recipe members.
- **`writeReferent`'s Int64 spelling.** 25 hits: the ref-capture slots and dimension members of a
  reified copy.
- **The reify-minted marks** (`d.mesh.relocation` on recipe members and on a copy of a ref-record):
  206 and 1908 mints. The mesh evaluator's own marks (`mesh_evaluator.cpp`) belong to the VQL wire
  and are read by `mesh_value`/`mesh_result`; they were not touched.

### 18.4 What is left of stage 4

A reified copy's recipe members (learned-clause replay) as reference cells, which then lets P16, the
genesis OpHandle arm, `restateRefSlots`, `writeReferent`'s Int64 spelling and the reify marks go
together; the compiler emitting `MakeReference` so `runFragment`'s boundary conversion can go; the
decls.cpp descriptor head positions; the `+d.owner`/`+d.holder` scope arms; cursor PCs; closure
records; the library import path.

## 19. Stage 4, card 4f: a reified copy's recipe members are references (2026-12-09, branch `stage4f`)

### 19.1 The root cause of 4a's double install

Written before any code changed. 4a made a copy's recipe members reference cells and saw
`VagentP16Test.LearnCheckpointResumeLearnCheckpointResume` and
`VagentPlasticityTest.LearnedWeightScheduleSurvivesCheckpointResume` end with two learned clauses.
The mechanism, reproduced and confirmed here:

- `runGenesis`'s (d) replay of a `learn_plan`/`learn_handler` record **always mints a clause**, and
  never asks whether the received fold already carries one. It was correct only because nothing the
  checkpoint promoted could reach the installed copy: the clause sits on the host's `d.clause` rank,
  a program-side shadow that `regenesisCycle` deliberately does not seed ("seeding them would
  promote the installed copy the replay then re-mints"), and a number-valued recipe member is opaque
  to promote's walk.
- A reference cell is not opaque: promote follows it by what it names. Any state-side cell that
  reaches a cell of the installed copy therefore carries the copy, and through the copy's back edges
  the clause. The fold then holds the first install and the replay installs a second.
- The invariant "the replay's output is never in the fold" was implicit, and a reference breaks it
  silently. The fix is to state it where it is needed: the replay recognises a carried clause.

Confirmation: with the guard removed, a second `runGenesis` over the resumed arena (a fold that
carries the clause) yields 2 clauses; with it, 1 and the same clause cell. The same experiment on
the 4e tree with only the `Data` members of a reified copy made references (marks, refs records and
P16 all still present) did **not** reproduce the double install on the current base, and neither did
adding a refs record or a marker per member to this tree: in the shipped fixtures nothing state-side
reaches the copy. So 4a's failure came from a reachability that the later cards (4c to 4e) removed
by other means, and the guard is what makes the property hold rather than happen to hold.

### 19.2 What changed

- `reify`'s copy: recipe members naming a cell are `makeSlot` references to the mapped cell; a
  tuple's direction and a dimension anchor stay numbers (the anchor is never read, its dimension
  re-resolves by name). The copy mints no `d.mesh.relocation` mark and no refs record per member;
  only name-records are copied, and a nameless `+d.refs` record is refused by name in `reify` and
  reported as a fault in genesis (e). A ref-capture slot of the copy is a reference to the rebound
  cell.
- `replayPatch` recognises a clause the fold already carries (same `patch:<n>` label on the host's
  rank), keeps its identity, and adds its heads to (e)'s sweep.

### 19.3 Deleted

| deleted                                                                                                                                                              | evidence                                                                                                 |
| -------------------------------------------------------------------------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------- |
| P16's re-kind and restore (`onFlagged`'s `Int64 -> OpHandle` pass, `restoreMarked`, the marked-cell inventory); `makeP16Ceremony` now takes the publish command only | its only input was the reify recipe members; the flag state machine and publish stay                     |
| genesis (e)'s `OpHandle` arm and the whole ordinary ref-record arm; `refRecordsRebound`                                                                              | nothing mints a nameless record; instrumented hits: see 19.5                                             |
| `restateRefSlots` and its three calls                                                                                                                                | its inputs were the same marked members                                                                  |
| `writeReferent`'s `Int64` spelling and its `like` parameter                                                                                                          | every slot is a reference cell                                                                           |
| the reify-minted marks, `FragmentDims::meshRelocation`, `MetaDimensions::meshRelocation`, the vocabulary entry                                                       | nothing in VAgent writes or reads `d.mesh.relocation`; the mesh evaluator's own wire marks are untouched |

### 19.4 Changed assertions

- `VagentP16Test.LearnCheckpointResumeLearnCheckpointResume`: the "marked cells read Int64 again"
  and "resumed positions are persistent Int64" checks are replaced by: exactly one `patch:` clause
  after each resume, the same clause cell after a second genesis, and every recipe member of the
  resumed copy is a reference cell (the only numbers are a direction and a named anchor). The
  re-kind arm tests (`OnFlaggedRekinds...`, `TurnEndPublishes...OpHandle`,
  `PublishRefusalRestoresAndReArms`, `RestoreAllIsIdempotent`, `MissingRefCellVetoes`,
  `InstalledCopiesJoin`, `ReifyRegeneratesOneMarker`) are replaced by four flag-state-machine tests.
- `VagentPlasticityTest.LearnedWeightScheduleSurvivesCheckpointResume`: the ephemeral-position and
  "restored to Int64" checks are dropped with the ceremony arguments.
- `VagentGenesisTest.FullCeremonyReplaysMutations`: `asInt64(slot) == head` becomes
  `handleTarget(slot) == head` (and the same for the call, installed-call and role-less slots) with
  the kind asserted `OpHandle`; the `handleSlot`/`intSlot` ref-record fixtures and
  `refRecordsRebound` go.
- `VagentFragmentTest` (reified copy): recipe members of the source and the copy are references and
  no refs record is nameless; the marker checks go.
  `VagentMetaTest.ReifyReplaysRecipeAndMintsLabels` loses its nameless ref-record and marker check;
  `ReifyRefCaptureRebindsAndAppendsCloneRank` reads the copy slot as a reference.
  `VagentLineageTest` drops the marker alternatives.

### 19.5 Instrumented evidence

A temporary `stderr` line at the genesis (e) nameless-record arm and at `reify`'s nameless refusal
ran through all of `xuzz_test` (5535 passed; the 11 failures are the unchanged baseline): 0 hits at
either. Before the change the same inputs had 52 re-kinds, 50 restores, 94 OpHandle-arm hits, 89
chain-walk writes, 25 Int64-spelled `writeReferent`s and 206/1908 reify marks (section 18.3); the
deleted paths had no producer left. Instrumentation reverted.

## 20. Stage 4, card 4g: VAgent's last Int64 handles (2026-12-09, branch `stage4g`)

### 20.1 What changed

- `runFragment` no longer converts a handle result at its boundary: instrumented over the full
  `xuzz_test` run (5574 tests) the conversion fired 0 times, because every lowered handle is already
  a reference cell. The conversion is deleted.
- Descriptor head positions (else, guard, pattern) are reference cells (step 2).
- The `+d.owner` scope arm (`varsRecord`) and the `+d.holder` edge (`Lowerer::mintHolder`) are
  reference cells naming the owner or the agent; readers compare `handleTarget`, and `apps/vagent`'s
  variable listing does the same. The program image's `ops` enumeration is a rank of reference
  cells, and `registerProgramImage` reads it with `handleTarget`.
- A link tuple's dimension anchor in a recipe is a reference cell naming the dimension, built with
  `makeSlot` in `compileFragment` and in `reify`'s copy. Its dimension still re-resolves by name;
  the reference is what promote relocates. Only the tuple's direction flag (+1/-1) stays a number.

### 20.2 Deleted

`restateScopeArms` and its two calls (promote now relocates a reference by what it names, so a scope
arm needs no restatement), and `seedProgramImage`'s ops-enumeration walk, `varsMember`, the
`arenaPositions` twin map and the per-member `setValue` pass (about 190 lines in `lineage.cpp`).

### 20.3 Fixtures

The four ops-enumeration fixtures (genesis durable program and program image, P16, plasticity)
author their members as `OpHandle` cells (`Store::makeOpHandle`), matching what the engine now
emits. Fixture dim anchors remain scalar; the reader never reads the value.

### 20.4 The `patch:<n>` idempotency guard (review, not changed)

`replayPatch` recognises an already-carried clause by `meta.labelOf(carried) == label`. That is
identity by name. It is sound while `patch:<n>` serials are unique (the one counter in `meta.cpp`,
minted by mint-and-repoint so a serial never repeats), and 4f's experiment showed it is the guard
that makes the property hold. The cell-identity alternative needs the patch record to carry a
reference to the clause it installed (a new `+d.installed`-style edge written at install and read by
replay). That is a new record shape and a new dimension in core VAgent genesis, so it needs owner
approval and is not made here. Refused for now: comparing clause cells directly, since the replay's
output is by design never in the fold except through a reachable reference, which is the case the
guard exists for.

## 21. Stage 4, card 4h: the VM's own records are references (2026-12-09, branch `stage4h`)

### 21.1 What changed

- `VortexVM::writeCursorCell` (`vortex_vm.cpp`) is the one writer of a cursor's program counter: an
  `OpHandle` reference cell, or `None` when the cursor has no next opcode. `setCursorOpcode`, the
  frame return arm and `RestoreBindings` all call it; the three inline `Int64`/`None` spellings are
  gone.
- Frame descriptor records (`ref.entry`, `ref.local`, `ref.argument-*`, `ref.result-*`), closure
  records (`addReferenceRecord` in `vortex_closures.cpp`) and bindings descriptor records
  (`vortex_bindings.cpp`) are `OpHandle` cells read with `handleTarget`. A cell binding with no
  target (formerly `-1`) is a `None` record that names nothing, accepted only under
  `ref.cell.target`; the reader refuses it under any other role, and a non-reference record is
  refused by name ("has an invalid value type").
- Integer rewriting is deleted: `ProgramRelocations::references`, the parsed descriptors'
  `referenceCells` (frame, bindings), and the export/promote loops that renumbered them. The arena
  relocates a reference by what it names, so there is no second list to keep in step.
- Ops segment format 6 to 7 (`segmented_ops_spool.hpp`), refused by number with both versions named
  (`aVersionSixSegmentIsRefusedNamingBothVersions`). Every `ops.nodes` fixture under
  `tests/samples/` is regenerated in the same commit with both scripts; no reader for 6 is kept.

### 21.2 Tests

Changed assertions: `nested_closure_test.cpp` (`lastRecordOf`), `vortex_binding_runtime_test.cpp`,
and three tests that wrote or read a record as `Int64` (`VortexFrameTest.DescriptorLabelsRefuse...`,
`VortexClosureTest.DescriptorAndValueParsersReject...` twice) now use `OpHandle`/`handleTarget`.
Full gate after the rebase onto 4g (`32db0fe2`): xuzz 5536 passed with the 11 baseline failures (IRC
3, Workflow 5, Subscription 3), zigzag 267 with MailDraftEnvelope, gleditor 841 with ButtonFlow.

### 21.3 Measurements

Base is `feature/vql-completion` at `32db0fe2`, same machine, load 5 to 36 (others were building, so
only the cell counts are exact):

| measure                                                  | base      | 4h                                  |
| -------------------------------------------------------- | --------- | ----------------------------------- |
| nested-closure probe, last step cells at n = 10..80      | 172       | 172                                 |
| nested-closure probe, 80 steps, seconds (3 runs)         | 0.75-0.83 | 0.61-0.71                           |
| VortexCore operand fetch, 3 in 1 out, median ns (3 runs) | 225-252   | 229-256                             |
| VortexVM execution rate, instrs/sec                      | 478k-501k | 428k-480k (one 293k run under load) |

Cells per step stay 172: 4h changes what a record holds, not how many records exist, so the 172 of
section 16.8 is the expected figure and is not a win claimed here. Timings are within load noise.

### 21.4 Refused alternatives

- Keep `referenceCells` as a cross-check beside the reference kind: two sources of truth for one
  fact, and the list is what made export rewrite integers. Refused; deleted.
- A `-1` or `0` for "binding without a target": a sentinel outside wire IO. A `None` record says it.
- Dual-reading format 6 and 7: nothing is in production (R11); bump and delete.
minted by mint-and-repoint so a serial never repeats), and 4f's experiment showed it is the guard that
makes the property hold. The cell-identity alternative needs the patch record to carry a reference to
the clause it installed (a new `+d.installed`-style edge written at install and read by replay). That
is a new record shape and a new dimension in core VAgent genesis, so it needs owner approval and is
not made here. Refused for now: comparing clause cells directly, since the replay's output is by
design never in the fold except through a reachable reference, which is the case the guard exists for.

minted by mint-and-repoint so a serial never repeats), and 4f's experiment showed it is the guard that
makes the property hold. The cell-identity alternative needs the patch record to carry a reference to
the clause it installed (a new `+d.installed`-style edge written at install and read by replay). That
is a new record shape and a new dimension in core VAgent genesis, so it needs owner approval and is
not made here. Refused for now: comparing clause cells directly, since the replay's output is by
design never in the fold except through a reachable reference, which is the case the guard exists for.

## 22. Stage 4, card 4g2: the replay guard is the clause cell, and the serial is its own cell (2026-12-09, branch `stage4g2`)

### 22.1 What `patch:<n>` was for

The owner asked why the patch number lives in a `patch:<n>` text label. Read from the code:

- **Where the number comes from.** `MetaRuntime::nextSerial()` draws it from the agent's `meta.serial`
  `d.vars` counter (a scalar cell, mint-and-repoint), the same counter `reify` and `validate` draw.
- **Who wrote the text.** `learnPlan`/`learnHandler` wrote `patch:<n>` as the clause's `+d.name` and as
  the patch record's `+d.name`; `learnWhere`/`learnBody`/`learnMethod` wrote it as the patch's
  `+d.name`. The caller passed the serial twice, once as the label and once as the `ordinal` argument.
- **Who read it.** Nobody extracted the number: no `stoi` or split on `patch:` exists. The text was an
  opaque name: genesis keyed its `fault:`/`unlearn:` tombstones on it, `unlearn` matched a plan's
  `target` against it, and (the reason for this card) `replayPatch` recognised a carried clause by it.
  `reservedName` and the checker's module-path rule test the `patch:` prefix as a namespace guard, so
  no user label can collide with it.
- **The serial already is its own cell.** `mintPatch` also writes the number as the patch's `ordinal`
  field: a `d.vars` record whose `+d.values` is a scalar cell (`makeScalarCell`). Genesis (d) sorts on
  that cell, never on the label. The label was a second, redundant copy of a cell that existed.

So the serial is not deleted: the `ordinal` scalar cell is the one place it lives and the one thing
genesis orders by. The label is demoted to display text derived from it (`MetaRuntime::patchLabel`,
the single place that spells it; `mintPatch` no longer takes a label argument, so the two cannot
drift). The one reader that used the text for identity, the replay guard, is the part that changed.

### 22.2 What changed

- New dimension `d.patch-clause` (the twelfth bind-set dimension, in `kDimNames`, minted by
  `mintMetaBindSet` like the other eleven). `learnPlan`/`learnHandler` write, after minting the patch,
  one edge `patch -> reference cell naming the installed clause` (`linkPatchClause`, mint-and-repoint).
  `replayPatch` writes the same edge for the clause it re-installs.
- `replayPatch`'s guard: read the patch's `d.patch-clause` reference (`patchClause`); the clause is
  "carried" only if that cell is still a member of the host's `d.clause` rank. No text is compared.
  When the edge is absent, or names a clause that left the rank, the replay installs a fresh clause
  and repoints the edge.
- Format: no layout or version change. A new dimension is data minted at bind time, like
  `d.patch-head`; a store whose patches carry no edge installs once more and then carries one.

### 22.3 Tests

- `VagentP16Test.ReplayGuardIsTheClauseCellNotItsLabel`: a clause renamed by hand is still recognised
  (one clause, same cell, after a second genesis); with the real clause off the rank and a foreign
  clause bearing the patch's exact label on it, genesis installs a second clause and repoints the
  patch's edge at it (the label collision does not fool the guard).
- The existing resumed-fold assertions in `LearnCheckpointResumeLearnCheckpointResume` now run against
  the cell-keyed guard unchanged.

### 22.4 Left, with the reason

The `fault:<label>`/`unlearn:<label>` tombstones and `target` fields still use the label as an opaque
name key. They are the durable identities of an installed attachment across genesis, where the
clause is re-minted and a cell cannot be the key; moving them to references needs a decision on
what a tombstone is when the thing it retires is re-minted, and is a separate core change.

## 23. Card G2: tombstones and unlearn targets are keyed by the patch cell (2026-12-10, branch `cardG2`)

### 23.1 The stable identity

§22.4 left `fault:<label>`, `unlearn:<label>` and `unlearn`'s `target` as names, because the clause is
re-minted at each genesis. Read from the code, three cell classes exist across a genesis:

- **The patch record.** It sits on the agent's `d.patch` rank and is the cell genesis iterates; it
  holds the `ordinal` scalar and the `d.patch-clause` edge. Replay mints no patch (`runGenesis` (d)),
  so the same cell is found at every genesis. This is the stable identity.
- **A learned clause or symbol.** `replayPatch` makes a fresh cell each time the carried one has left
  its rank. Unstable; refused as a key.
- **A program-original clause.** It lies in the image band `1..E_ops`, which (a) compares pairwise
  with the lineage, so it is stable across geneses of one lineage.

Refused alternatives: the clause cell (re-minted); a back-edge from clause to patch (the clause is the
thing that is re-minted, and the edge would have to be repaired at each replay); keeping the label and
adding a cell beside it (two keys that can drift).

### 23.2 What changed

- Five dimensions, minted like `d.patch-clause` in `kDimNames`: `d.patch-symbol` (method patch to its
  installed symbol), `d.patch-target` (where/body patch to a program-original clause),
  `d.patch-over` (where/body patch to the patch that installed the learned clause it patched),
  `d.patch-fault` and `d.patch-unlearn` (agent ranks of tombstones).
- A tombstone is a cell on one of the two agent ranks whose `+d.ref` is a reference cell naming the
  patch (a fault's `+d.values` holds the reason). The tombstone arm of genesis, `clausesOf` and
  `symbolNamed` ask whether the patch that installed the clause or symbol is tombstoned, by cell.
- `unlearn` takes the clause or symbol cell and picks the newest patch that concerns it
  (`patchConcerns`: installed it, or re-attached it). `undoPatch`, `priorAttachName` and the replay of
  where/body resolve their clause through `patchTargetClause`, never `planNamed(target)`.
- Deleted: the `fault:`/`unlearn:` `d.vars` records, `markUnlearned(label)`, the `unlearn` name
  derivation (label, then the module-and-rank-head spelling of a symbol), and the
  "learn_where/learn_body refuse a clause with no `+d.name`" refusal, which existed only because the
  key was a name.
- Gained by the change: a later `learn_method` of a re-learned name is no longer killed by an older
  `unlearn:module:name` text record.
- Format: no layout or version change; the dimensions are data. The descriptor `target` text is kept
  for display, and for a method patch as the install spelling (module and symbol name), which is
  content written to the module, not a key that is matched.

### 23.3 The `patch:` prefix guards

`reservedName` and the checker's module-path rule stay. `patch:<n>` is still the display `+d.name` of
an installed clause, and name lookup (`planNamed`, the alias dedupe) still reads clause labels, so a
user label that equalled it would be found by those lookups. They are a namespace guard now, and no
identity depends on them.

### 23.4 Tests

`VagentP16Test.UnlearnTombstoneIsThePatchCellAcrossGenesis` (a tombstone survives a resumed fold; a
renamed resurrected clause stays dead; an impostor bearing the patch's label is not retired),
`VagentP16Test.WherePatchFollowsTheInstallingPatchAcrossGenesis` (unlearn after a genesis re-mints the
clause picks the right patch), and the genesis fixtures now assert the `d.patch-fault` tombstone by
cell. `LearnWhereRefusesAnonymousClause` became `LearnWhereAcceptsAnonymousClauseKeyedByCell`.

### 23.5 Left

Head names (`d.patch-head` chains) are still durable names resolved through `d.code` at replay. They are
registrations by label, not tombstones or unlearn targets, and are not in this card.

## 24. Card G1: `Link` and `DimByName` answer absence explicitly, and `resolveCell` takes no integer (2026-12-10, branch `cardG1`)

### 24.1 The absent answer

Before, a missing neighbour or dimension was `Int64` 0 (`noCell`) in the output slot, and consumers
compared it with a constant 0: a sentinel outside IO. Now the output slot holds the **empty
reference** (`cellReferences_[slot] = nullopt`, which already made a later operand read find no cell)
and its value is the truth value `false` (`absentAnswer()`). A present answer is unchanged and truthy.
A consumer asks "found nothing?" with opcodes that exist: `BranchFalseCell` on the slot, or `Not`.
`writeCellReferences` turns a `false` into the empty reference only for `Link` and `DimByName`
(`answersAbsent`), because every other publishing opcode's `false` is data (a vlace `False` handle
broke `ApplyClosure` when the rule was global).

### 24.2 Refused alternatives

- **An absent branch target on `Link`/`DimByName`.** The opcode table has `ControlTarget`, but it
  changes the operand shape of `Link` at about 55 emit sites and needs an ops format bump, to save one
  `BranchFalseCell` that the front ends already emit.
- **The `None` record.** It is a vlace/Vlog term minted per read; `Link` is the VM's hottest opcode and
  would allocate cells on every miss.
- **A new `IsPresent` opcode.** Truthiness already carries it; a second spelling of the same test.
- **`CellReference{noCell}`.** Puts the sentinel inside the reference type.
- **Keep `Int64` 0.** The status quo; an integer that means "no cell" is what the rule forbids.

### 24.3 Consumers

VQL view probes (2), vlace `dimensionNamed`, `linked`, the thunk probe and the string-pattern term
probe (4); no other site compared the result.
Format: no layout or opcode-shape change, no version bump; stored programs are unchanged.

### 24.4 The `Int64` to `CellRef` cast

`resolveCell` fell back to `static_cast<CellRef>(toInt(inputs[idx]))` when the wing had fewer cells
than the value list. It is deleted: that fallback was reached only by an integer operand, and the full
`xuzz_test`, `zigzag_test` and `gleditor_test` runs are the same before and after (see 24.5). `Unify`,
`IsVar` and the other callers now see an `Int64` as naming nothing.

### 24.5 Tests and measurements

`VortexAbsentAnswerTest` (a missing neighbour is the empty reference and `false`; a real neighbour is
truthy and names its cell; a `Link` on an absent subject stays absent), the updated
`VortexDimByNameTest.UnknownNameWithoutMintReportsAbsenceAndMintsNothing`, and the existing VQL view
and vlace `None` tests. Measurements, interleaved three times on a loaded machine (before / after):
`vql-rank-benchmark --rank-size 2000` median run 21.3, 22.7, 22.8 ms / 22.6, 23.0, 20.2 ms;
`VortexLogicTest.HighThroughputResolutionBenchmark` 39, 37, 33 ms / 39, 36, 28 ms;
`VortexBenchmarkTest.MemoizedVsUnmemoizedExecution` flaked in both builds. No difference beyond noise.
Two more `Eq`/`Neq` 0 consumers turned up in vlace by the run, not by grep for `noCell`: the thunk
probe (`lower_kernel.cpp`, `#vlace_is_thunk`) and the string-pattern term probe (`lower_data.cpp`);
both now branch on the register.

### 24.6 Left, needs approval

`Linked`'s follow mode has the same cast; `Break`, `Value`, `Deref`, `ProbeLink` and `CellOfInt` still
answer `noCell` as `Int64`. Done in §26.

## 25. Card G4: `promote` says why it refused (2026-12-10, branch `cardG4`)

`zigzag::promote` returned an empty optional for ten different reasons, and F3 lost time guessing
which. F4 found it: an answer linked from home, in an arena that holds `VortexStdLib`, shadows the
`d.stdlib` rank, so the walk reaches stdlib reference cells that `relocatedHandles` does not vouch
for. It now returns `std::expected<Promoted, PromoteRefusal>`. The owner approved the core change
(item 9).

### 25.1 The reasons

`PromoteReason`, each taken from a `return std::nullopt` the function had, none invented:

| reason                        | refused when                                                                     |
| ----------------------------- | -------------------------------------------------------------------------------- |
| `RootNotInArena`              | the root is not an arena cell (or is provenance), or a handle's target is not    |
| `BudgetExceeded`              | the reachable cells, plus cyclic handles, exceed `maxOps`                        |
| `HandleWithoutTarget`         | a vouched cell is not a reference and so names nothing                           |
| `UnvouchedReference`          | an ephemeral reference to an ephemeral cell is not in `relocatedHandles`         |
| `ReferenceTargetOutsideWalk`  | a vouched reference names an ephemeral cell the walk did not reach               |
| `TargetNotInDestination`      | a reference names a stored cell the destination store has no operation for       |
| `ForeignTargetUnnameable`     | a foreign reference's address cannot be read                                     |
| `QuotedBytesNotCarriable`     | quoted bytes of another store cannot be named from the destination               |
| `BaseStoreMismatch`           | `commitShadowed` is set and the base manifold's store is not the destination     |

`PromoteRefusal` carries the reason, the cell that refused and, for a reference, the cell it names.
`toString` makes the sentence. A scratch-scroll byte outside the arena and a compact or mark conflict
are not refusals of `promote`: scratch bytes are minted as text there, and `promote` neither compacts
nor takes a mark, so the card names neither.

### 25.2 Callers

Every caller names the reason: the host's `promoteAndAttachToStore` (now
`std::expected<Promoted, std::string>`, since the entry opcode and the relocation collection refuse
too), the duplicate and in-place result writes, the zigzag VQL palette (log, category `zigzag.view`),
`SqlPromotion`, `exportModuleToStore` and `exportStandardLibraryToStore`, VAgent's
`seedProgramImage` and `regenesisCycle`, the mesh value publisher and merger, and `vquery
--in-place` (a warning on stderr). `promote` itself logs each refusal at debug on `zigzag.arena`.

### 25.3 Tests

`tests/xuzz/arena_promote_refusal_test.cpp` covers every reason, and
`ShadowedHomeNamesAStdlibCellNotTheAnswer` is F4's case: the refusal is `UnvouchedReference`, its cell
is not the answer, and it hangs off the `d.stdlib` rank. Three existing negative tests now assert the
reason.

## 26. Card G7: the last numeric cells in the VM, and result rows hold arena cells (2026-12-10, branch `cardG7`)

### 26.1 The VM

- `Linked`'s follow mode no longer casts `toInt(inputs[0])` to a `CellRef`. The follow operand must be a
  `CellReference`; a number is the typed `Precondition` fault "Linked: the follow operand must be a
  reference". (Before, a reference there threw `ReferenceIsNotANumber` and a number was a cell number, so
  the only value that worked was the one the rule forbids.)
- `Break`, `Value`, `Deref`, `ProbeLink` and `CellOfInt` answer `absentAnswer()` where they answered
  `Int64` `noCell`; `answersAbsent` lists all seven opcodes. `Value` is the one whose `false` can also be
  data: a cell that holds `false` and no cell read the same to a consumer that tests truth, which is all
  a consumer may do. Present answers are unchanged (a cell number published as a reference).
- `absentAnswer()` is in `vortex_core.hpp`; the stdlib's `answer` lambda calls it.
- Not touched, because the card did not name them: `Linked`'s own answer (the head cell as `Int64`, and
  `noCell` when there is no subject), `VqlFieldProbe` and the `FindN` answer slots still spell absence
  as `noCell`. They need a card if the owner wants them.

### 26.2 Owner walk and proxy kinds

`ArenaManifold::ownerOf(cell)`: a proxy goes to its foreign cell and to its space's store (the `d.stores`
rank's cell for that space names the same store); a base cell belongs to the arena's own store, since a
promoted or stored cell keeps its number; a minted cell has no owner until `promote()` writes it. It is
`resolveSourceCell` with a named result. `valueKindOf` of a proxy is the foreign cell's kind (it was
`ExternRef`, which no consumer of a proxy's value wanted: `asInt64`, `asDouble`, `asBool`, `contentOf`
and `textOf` already read through). `handleTarget` of a proxy of a stored reference answers the proxy of
the target; `handleTargetMinting` mints it first, and `VortexCore::render` calls that so the reference
reads as one whether or not its target was reached before.

### 26.3 Rows

G5 had named a row's cell as `CellName`, a variant of an arena cell and a `GlobalOpRef`, because a stored
reference read through a loaded store came back as text. With 26.2 that is no longer so, and the arena
cell is enough: the store identity is derived, once, at the point a store is written
(`writeResultSlice`). Refused alternatives: keeping `CellName` (two spellings of one fact, and a store
identity that every producer had to build); a `CellReference` that carries its store (the owner has
said no: a promoted cell's store is intrinsic and a proxy's is a walk).

### 26.4 Tests

`result_reference_test.cpp`: a stored cell written as a handle naming the right operation and read back
as the same arena cell, a reference to a store the reading arena lacks is refused, a minted cell
promoted, a refused promote typed, a text source refused, the VQL result through a loaded store,
`AStoredReferenceReadThroughALoadedStoreIsAReference`, `AnArenaCellKnowsItsOwningStoreAndOperation`.
`vagent_mutation_test.cpp`: `LearnBodyAcceptsAnonymousClauseKeyedByCell` beside the existing `learnWhere`
case.

## 27. Card G8: the last absent answers and the kind test (2026-12-10, branch `cardG8`)

### 27.1 Answers

`Linked`, `VqlFieldProbe` and `Find` no longer answer absence as `Int64` `noCell` (or, for `Find`, a bare
`false`). Each answers `absentAnswer()`; a present `Linked` answers a `CellReference` to its head, a
present `VqlFieldProbe` the neighbour as `Link` does. `Linked` publishes nothing to a slot (the slot is
the head the caller bound), so its answer is the opcode body's output only. `Find` answers the rendered
member as before.

The card's `FindN` is `Find`: no opcode of that name exists. `Find` stays out of `answersAbsent`
because that table turns every `false` an opcode answers into the empty reference, and a `Find` of a
member that holds `false` must stay a `false` value. `Find` sets `findAbsent_` when it found nothing and
`writeOutput` takes it as a parameter.

### 27.2 Telling false from absent

The truth test stays as it is (the empty reference holds `false`; so does a Bool cell). New opcode
`IsAbsent` (109): one slot in, one Bool out, true iff the slot is the empty reference (or names a
released cell), decided from the reference table and never from content. Refused alternatives:
`FreshnessOfCell` (an existing opcode that answers `NoCell` for an absent operand) would work by
comparing text with `"NoCell"` and needs a witness operand, which is two operations and a string to ask
a Bool question; a change to the truth test is the owner's refusal; a sentinel Bool pair is a sentinel.
Priced: one enumerator, one table row, one case; not mesh-runnable (the reference table has no sealed
form), not memoized (identity, like `SameCell`).

Where absence lives. `absentAnswer()` is the value `false`; the empty reference is the slot state the VM
records when it publishes that answer (`cellReferences_[slot] = nullopt`), and `IsAbsent` reads that
state. A cell that holds `false` is a different slot state: a present neighbour is published as a
reference to it (a target in the table), and plain data `false` has no table entry. So `Value` of no
cell and `Value` of a cell holding `false` are told apart (tested), and `Value` stays in
`answersAbsent` for "no cell". Refused: a distinct `CellValue` alternative for absence. It is
the representation the coordinator suggested, but every visitor of `CellValue` (VQL, VPL, vicon, vprolog,
VAgent, the stdlib, mesh) gains a case, and a cell can hold any `CellValue`, so it needs a `ValueKind` on
disk and in the scalar bits: a format change, which this card was told to stop at. Cost of what was
chosen, stated: the distinction lives in VM state, so it does not survive a memo hit (the cached value is
the rendered `false`) or a copy that moves only the value; a consumer that needs it asks the slot
before the value leaves it. The doc comment of `absentAnswer()` called it an empty reference; it is
the value `false`, fixed.

Consumers that conflated them, found by reading every truth test of a `Link`/`DimByName`/probe answer:
vlace `linked` (a neighbour holding `false`, `0` or empty text was `None`) and the VQL view marker probes.
Both ask `IsAbsent` now.

### 27.3 Tests

`vortex_absent_answer_test.cpp`: `IsAbsent` of an absent `Link` versus a neighbour holding `false`, `0`
and empty text, versus a plain Bool `false`; `Value` of no cell versus a cell holding `false`;
`VqlFieldProbe` absent and present; `Find` of a missing member versus a member holding `false`;
`Linked`'s answer (head reference, absent for an absent subject, through `FrameTestAccess::body`).
`vlace_xanadu_names_test.cpp`: a neighbour with falsy text is `Some`. `opcode_roundtrip_test.cpp`: the
new opcode.

## 28. Card G9: absence is a value (2026-12-10, branch `cardG9`, part 1)

### 28.1 What changed

G8 spelled absence as VM slot state: `cellReferences_[slot] = nullopt` beside the value `false`.
That state was lost on a memo hit (the cache holds rendered values), on a value copy, and on every
path that moves only the value. `CellValue` now has an `Absent` alternative.

- `struct Absent { friend bool operator==(...) = default; }`, not `std::monostate`: a
  default-constructed `std::variant` holds its first alternative, but `monostate` is also what a
  variant holds when nobody chose a value, so a deliberate "nothing there" would read the same as an
  uninitialised `CellValue` in any future refactor. Its own type says what it means, and
  `absentText` ("absent") is its one spelling.
- `absentAnswer()` returns it. `evaluateTruthiness(Absent)` is `false`, so `Not`, `BranchFalseCell`,
  `And` and `Or` read it as they read the old `false` and every compiled program keeps working.
- `IsAbsent` tests the value. It is also true when the operand names a cell that was released: that
  is a fact only the reference table knows, and it was `IsAbsent`'s answer in G8.
- In an arena cell, `Absent` is `ValueKind` 8 (`zigzag::absentValueKind`). The three bits an
  operation's flags give a `ValueKind` are full (0 to 7), so no operation can carry it and no store
  can hold it: it is a tag of the in-memory `CellSlot::valueKind` byte only. It is not a new on-disk
  kind and the ops format does not change; what leaves the arena is in 28.3. The arena has
  `setAbsent()` and `holdsAbsent()`; `VortexCore::writeValue(Absent)` and `render()` use them, so a
  memo entry, a copy-out and a topology copy (which move `valueKind` verbatim) all keep it.
- Retired: `answersAbsent`, `writeCellReferences`'s `falseIsAbsent`, `writeOutput`'s `absent`
  parameter and `findAbsent_`. They existed to turn some opcodes' `false` into the empty reference.
  The value says it now, and a `false` an opcode answers is always data.
- Kept: `cellReferences_[slot] = nullopt` for an absent output. Operand reads ask the reference
  table before they read any value (`resolveCell`), and the binding snapshot persists exactly that
  table (`ref.cell.target` with no value). `resolveCell` also treats an arena cell that holds
  `Absent` as naming no cell, so a slot written some other way (a plain `writeValue`) is read the
  same.
- The last `Int64(noCell)` spellings of the VM value path are gone: `inputValue` read an empty reference as it, `writeCellReferences` wrote
  `Int64(noCell)` into a slot whose target is empty, and `CopyCellRefs` answered `Int64(noCell)` for
  an absent source. Both write `Absent`, so a slot-to-slot copy keeps absence.

### 28.2 What each visitor does with Absent

| Consumer                                                   | `Absent`                                                                                                                                                                                         |
| ---------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| truth tests (`evaluateTruthiness`)                         | false                                                                                                                                                                                            |
| `Eq`, `Neq`, `equalByValue`                                | equals nothing, itself included; `Neq` is true                                                                                                                                                   |
| VQL comparison ordering (`classify`)                       | `invalid_argument`, as for a handle                                                                                                                                                              |
| `integerOf`, `realOf`, every arithmetic opcode             | `NotNumber::Absent`, the Precondition fault of H3's path ("an absent value is not a number")                                                                                                     |
| `Link` with an absent target operand                       | `OperandIsAbsent`, a Precondition fault; it used to read the neighbour and answer as if it had written                                                                                           |
| `Unify`, `Vlog::unify`                                     | unifies with nothing; two `Absent` cells are a `ValueMismatch`. The same cell is still the same rank (`x == y`), which asserts no fact about a value                                             |
| `resultText`, `ascii_visualizer`, vicon and host renderers | "absent", never "false"                                                                                                                                                                          |
| percept literals (vagent adapter, executor)                | refused: a percept field with nothing in it is omitted by the sender                                                                                                                             |
| percept render (`renderPercept`)                           | `<absent>`                                                                                                                                                                                       |
| mesh wire (`mesh_evaluator`)                               | refused by name; a mesh program carries no absent value                                                                                                                                          |
| vlace readback                                             | `logic_error`: vlace asks `IsAbsent` before it reads (G8)                                                                                                                                        |
| `makeValueCell(Absent)`                                    | refused with `invalid_argument`. Absence is the lack of a cell, so a fresh cell minted to hold it would be the sentinel this removes. A slot that already exists records it through `writeValue` |

Why unify refuses even `Absent` with `Absent`: unification asserts that two terms are the same term.
Two answers of "no cell" are two failures to find something, not one thing found twice, and `Eq`
says the same for the same reason. The alternative, absent unifying with absent, makes `X = absent`
bind variables to a hole and a clause head that matches a missing field succeeds on data that does
not exist. The price: code that wants "both are absent" asks `IsAbsent` of each, which is what G8
gave it.

### 28.3 Promote and persistence

Part 1 changes no persisted record. Investigated read-only before any persistence code was written;
every path funnels through `zigzag::promote` or `program_export`, except the two row writers.

1. `ArenaManifold::promote` (`arena_manifold.cpp`). It reads a cell's kind, text and bits. G8: an
   absent slot cell held `Bool false` with no content, so it minted a scalar cell `false`. G9 part
   1: the kind is `absentValueKind`; `persistedKindOf()` maps it to `Bool`, so the same scalar cell
   `false` is minted: byte-identical records. A link whose endpoint is absent cannot exist in the
   arena (a link has two cells, and `link()` refuses `UnknownTarget`), so promote never meets one.
   What can exist is an `OpHandle` cell whose target is not a cell (`HandleWithoutTarget`, refused
   by name, G4).
1. Frame, closure and binding records (ops format 7). They persist cells through the same promote
   walk. The binding descriptor already persists absence as structure: a `ref.cell.target` record
   that holds no value (`bindingsDescriptor` reads it back as `std::nullopt`, "not a number to
   mistake for a cell"). So a reloaded frame restores `cellReferences_[slot] = nullopt` from
   structure whatever the slot cell's own value was, and `IsAbsent` (value or table) is true after
   reload. Nothing changed here.
1. `writeCursorCell` writes the program counter as an `OpHandle` value, or `ValueKind::None` with
   bits 0 for no counter: absence as a value-less cell, an existing precedent for (b) below.
1. `program_export` (`:export-lib`). Rejected unknown kinds ("export of handle values requires
   relocation"); an `Absent` cell would have been refused, where G8 exported `false`. Now
   `persistedKindOf` is applied at both sites, so the export is unchanged.
1. `promoteAndAttachToStore` calls `promote`: same as 1.
1. `writeResultSlice` and result rows. A `ResultRow` holds text, a reference or a quote; it has no
   absent form. `vqlResultRows` made the row text from `resultText`, which would now write "absent"
   into a store as text: it keeps `false` for an absent value (a comment says why), as `vpl`'s
   `persistedCellText` does. Both are lossy exactly as G8 was.
1. vagent lineage and genesis records (`lineage.cpp`, `genesis.cpp`, `meta.cpp`) promote through
   `promote` (1). `replayPatch` and tombstones key clauses by cell (G2), not by a value. The one new
   refusal is a percept field that is `Absent`.
1. `Link`, `setLink`, `linkReference` given an absent operand. `Store::setLink`, `linkReference` and
   the arena's `link()` take cells and cannot be given one. The VM `Link` opcode could: an absent
   fourth operand quietly became a read. It now faults (28.2).

Proposal for part 2, which needs the owner (not implemented):

- (a) A link with an absent endpoint cannot be built: done for the VM opcode; every other writer
  takes a cell and needs no change.
- (b) A VM slot or register holding `Absent` at suspend time is persisted as structure: the slot
  cell gets no value and a link along a marker dimension (`d.absent`), which reload turns back into
  `Absent`. No new `ValueKind` and no reserved bits, so ops format 7 does not change. The frame and
  binding records already restore the reference-table half from structure, so the delta is the value
  half. The code to write is in `promote`'s kind switch (`persistedKindOf` becomes "None plus an
  `d.absent` link") and the matching read in `VortexCore::render`/`writeValue` for a cell with that
  link. `cellReferences_` survives untouched. A scalar copy-out already keeps the arena tag.
- (c) A result row or query value that is `Absent` promotes to no cell and no link (the row is
  skipped). The two row writers in item 6 then drop their `false` workaround.
- The alternative to (b), refused here: a reserved Bool bit pattern (`bits == 2`). It is a sentinel
  in the payload, it makes `asBool` lie for the other readers of a stored cell, and Store tooling
  (`xudu-dump`) would print it as `true`.

### 28.4 Tests

`vortex_absent_answer_test.cpp`: `VortexAbsentValueTest` (`IsAbsent` tells Absent from false, 0, 0.0
and empty text; a cell holding Absent renders it, is truth-false and is overwritten cleanly; truth
tests read it as false; it survives a memo hit and the memo table; it survives a slot-to-slot copy;
every opcode of the old `answersAbsent` set answers it; it unifies with nothing; it is not a number,
with the typed fault; it renders as "absent"; `Link` with an absent target faults and links
nothing). The existing `VortexAbsentAnswerTest` expectations that rendered `false` now expect
`Absent`.

### 28.5 G9 part 2: persisted absence (2026-12-10, branch `cardG9p2`)

The owner approved (b) and (c) of 28.3.

**(b) The shape.** A VM slot or register that holds `Absent` when its state is persisted is written
as a cell with no value (`ValueKind::None`, no content) and a self-link along the new system
dimension `d.absent`. On reload `ArenaManifold::holdsAbsent` is true for such a cell: the in-memory
tag (`absentValueKind`) or the structure, and only when all three marks hold (no value, no content,
the self-link), so a user's text cell that happens to sit on the dimension is not read as absence.
`VortexCore::render`, the ascii visualizer and `Vlog::unify` ask `holdsAbsent`, not the kind. The
VM tells the arena which dimension to read (`setAbsentDimension`, a chained setter) at genesis.

Why a self-link and not a shared marker cell: a link gives a cell one neighbour per direction, so a
marker shared by many absent cells would have to be a rank, and a rank orders its members instead
of marking them; the first absent cell would own the marker's posward edge. A self-link makes each
cell carry its own absence, with no ordering between cells, no head to find at promote time, and
no cell that a second promotion could mint twice. The price is a one-cell ring, which no rank walk
visits because nothing walks `d.absent` as a rank. `d.absent` is minted in `VortexCore` genesis
(`SystemDimensions::absent`) and listed in the canonical `kGenesisDimensionNames`; the front ends'
`resolveDimension` copies are not extended, since `mintDimension` finds it by name.

Where it is written: `promote` (`persistedKindOf` is deleted; an absent-tag cell is minted
valueless and its self-link written with the other links, along the arena's `d.absent` when the walk
reached it, otherwise the destination's, minted by `makeDimension` if missing; a destination with no
`d.dims` rank, a fresh store a mesh result is promoted into, gets a plain cell named `d.absent`
instead, because refusing would turn a result holding an absent slot into an error, which G8 and
part 1 never did; such a store does not resolve the dimension by name until it has a rank); and
`program_export` (the `:export-lib` path; frame, closure and binding records reach it through the
slot cells they name, so they need no change of their own). The `d.absent` axis joins an export only
when it holds an absent cell, so existing exports are byte-identical. `promoteAndAttachToStore`
calls `promote`. `cellReferences_[slot] = nullopt` is untouched: the binding record still carries
the reference half, the marker carries the value half.

**(c) Result rows.** An `Absent` result promotes to no cell and no link: `vqlResultRows` and vpl's
`persistedCellText` skip it. Part 1's stopgaps writing "false" are gone.

**Format decision: no bump, ops format stays 8.** `CompactOpNode` is unchanged, no `ValueKind` is
added, no bits are reserved, and a `SetLink` of a cell to itself along a named dimension is an
ordinary operation every version-8 reader folds. An 8 reader that predates this card reads an
absent slot as an empty cell with a self-link, which is what the structure says; nothing refuses
and no existing record changes meaning, so there is no old shape to refuse by number (AGENTS.md:
bump when a Structure operation's cells *mean* something else). Fixtures are unchanged: none holds a
VM slot. `xudu-dump --section=ops` over `tests/samples/` is unaffected because no fixture is
regenerated.

**Fixture and test changes.** `VortexCore` genesis gains one cell, so the captured group-opcode
transcript (`tests/samples/vortex/group_opcode_transcript.txt`) was regenerated: every `cells=` and
state hash moved, and the operation sequence is identical. `VortexDimByNameTest` probed `d.absent` as
its unknown name and now probes `d.nothing-here`.

**Left alone.** A foreign cell read through a proxy in a multi-store arena resolves `d.absent` to
the coordinator's own dimension, not the loaded store's, so a loaded store's absent cell reads as an
empty cell there; resume loads a store as the arena's base, which is the path covered.

**Tests** (`vortex_absent_persist_test.cpp`): a binding record keeps an absent slot absent and a
false slot false; a frame local holding `Absent` survives `:export-lib`; the marker cell has no
value; `promote` writes the marker and a second promotion adds no second one; an `Absent` row is
skipped in a saved vquery result store; `persistedCellText` is nullopt for an absent vpl cell.

## 29. Card TOMBSTONE: audit of the `fault:`/`unlearn:` label keys (2026-12-16, branch `tombstone`)

### 29.1 The ask and the finding

The card asked to finish §22.4 and §23.5: move VAgent's `fault:<label>` and `unlearn:<label>`
tombstones from opaque label keys to references. The owner approved the core change on 2026-12-16.
Read against the tree, §22.4 is closed by card G2 (§23, merged as c2ac668b) and nothing in code is
left:

- `grep` for `"fault:`, `"unlearn:`, `fault:<` and `unlearn:<` over `apps/`, `src/`, `include/`,
  `tests/` finds no key. The remaining `unlearn:` hits in `meta.cpp` are refusal message prefixes.
- `MetaRuntime::markUnlearned(CellRef patch)` and `markFaulted(CellRef patch, why)` call
  `retirePatch`, which mints a cell on `d.patch-unlearn` / `d.patch-fault` whose `+d.ref` is a
  reference cell naming the patch (`meta.cpp:327`, `records.hpp:391-414`). `patchRetired` and
  `clauseRetired` read it by cell. `genesis.cpp:210` tombstones a dead patch the same way.
- `unlearn` takes the clause or symbol cell (`meta.cpp:2675-2697`); no `target` text is matched.

### 29.2 What §23.5 leaves

Head names (`d.patch-head` chains) are registrations resolved through `d.code` at replay. They are
neither tombstones nor unlearn targets, so they are outside this card as §23.5 ruled. Not done:
turning a head registration into a cell reference needs a statement of what the stable cell is when
the head is re-minted at replay, which is the same question §23.1 answered for clauses and has a
different answer for heads (a head has no patch cell of its own). Refused alternative: guess a key
here; a wrong identity would fail silently across genesis.

### 29.3 Stale design text, not code

`design/vagent-metacircular-compiler.md` (lines 301, 371, 392, 554) still specifies a
`fault:<label>` `d.vars` record for the `register` drain. No `registration` verb or drain exists in
code (`registerHead` is the in-process attach step only), so these lines are an unbuilt plan written
before G2. When that verb is built, its fault record follows §23.2: a cell on an agent rank with
`+d.ref` naming the requested head's cell, not a label-keyed `d.vars` record; the "unlabeled input
refuses" rule in that plan existed only because of the shared `fault:` key and falls away.
`design/vagent-actor-executor.md:152` cites "the `unlearn:` convention" for directory delisting;
read it as the §23.2 tombstone-cell convention.

### 29.4 Cost and format

No code, no on-disk change, no `opsSegmentFormatVersion` bump (stays 8), no fixture regeneration, no
new tests. G2's `UnlearnTombstoneIsThePatchCellAcrossGenesis` and
`WherePatchFollowsTheInstallingPatchAcrossGenesis` already cover the behaviour. Stopped here rather
than invent a head-identity change that §23.5 and this audit show is not implied by the card.


## 30. Card RELOCDROP: `ProgramRelocations` loses its holder maps (2026-12-16, branch `relocdrop`)

Owner approved 2026-12-16. Card 4h (section 21) deleted integer rewriting and left the struct that
carried it; its header already says "no integer is rewritten". What survives has two honest jobs
and two redundant ones.

**Redundant.** `referenceHolders` (`program_export.hpp:31`) is written in two places, an operand of a
`viaReference` control target (`program_export.cpp:281`) and then every `OpHandle` of the arena
(`:473`). The second is a superset of the first, so the map *is* "every `OpHandle` in the arena" with
its target beside it, which `arena.handleTarget(holder)` answers on demand. Its two readers want
exactly that: `exportProgram` looks the target up per cell to write the persisted cell's bits
(`:686-689`), and `promoteAndAttachToStore` copies the keys into `PromotionBudget::relocatedHandles`
(`vortex_host.cpp:920`). `dimensionHolders` (`:477`) is a second map whose keys nobody reads
(`program_export.cpp:581` discards `holder`; `handle_refs_test.cpp:265` is its only other reader), and
its values are axes.

**Kept, renamed.** The walk still has to run: it finds the reachable instructions, throws by name for
what no road can carry, and refuses a reference that names no cell (`:466-471`). Its result is two
facts, so the struct becomes `ProgramWalk { instructions; dimensions; }` and
`collectProgramRelocations` becomes `walkProgram`. `dimensions` is the one set of dimension cells the
program names without linking on them: constant dimension operands (was `dimensionOperands`) and the
dimensions a reference names (was `dimensionHolders`' values). Both only ever joined `axes`.

**Added.** `referenceHolders(arena)` returns every `OpHandle` cell of the arena, in cell order, in
`program_export` beside the walk that guarantees each names a cell. It is the one scan: `exportProgram`
and promote call it where they use it, and the walk's refusal loop uses it too.

**Refused alternatives.** Keeping the map as a cache of `handleTarget` (a second copy of what the
arena answers, which `:473` already rebuilds per call). Moving the "names no cell" refusal into the
callers (promote would then refuse a different set than export). Giving promote its own scan for
`OpHandle` cells (two scans that must agree). A deprecated alias for the old names (AGENTS.md: no
shims; the callers are four files).

**Format.** Nothing written changes: the same cells map to the same persisted cells, so ops format
stays 8 and no fixture moves.

**Tests.** `handle_refs_test.cpp`'s "every reference cell is one entry of the relocation map" becomes
"`referenceHolders` is every `OpHandle` and the walk names the rule's dimension"; the throwing tests
(`view_handle_refs_test`, `vortex_logic_test`) change only the name.

## 31. Card PATCHHEAD: the head a patch installed is named by its cell (2026-12-16, branch `patchhead`)

Design only; no code written. Every core change is an approval item in §31.3. §30 (RELOCDROP) landed before this was rebased; §31 follows it. (At
the design's original base, `8e15098b`, §29 was the last section.) The owner's rulings are
recorded in §31.7.

### 31.1 What a head is, and how the name keys it today

A head is the non-op indirection cell at a fragment's root (`+d.entry` to the entry op, `+d.values`
to its descriptor, `+d.name` to its label, `+d.refs`/`+d.recipe` to its relocation and recipe
ranks; `design/vagent-metaprogramming.md:145`). A registered head is one linked onto the agent's
`d.code` rank by `registerHead` (`meta.cpp:2251-2265`), which `learn_*` calls on the copy it keeps
as the durable source. The installed copy, the one on a clause's `+d.grab`/`+d.spin`, is a second
reify of it (`learnCopies`, `meta.cpp:2237-2249`).

Writers and readers of the `+d.patch-head` chain, all by head label text:

| site | what it does with the name |
| ---- | -------------------------- |
| `mintPatch` `meta.cpp:2365-2379` | one record per head, `+d.values` to a fresh text cell of the label; the comment there rules "durable identities are names, never CellRefs" |
| `patchHeadNames` `records.hpp:463-474` | reads the chain back as `std::vector<std::string>` |
| `replayPatch` `genesis.cpp:236-262` | `meta.codeNamed(heads[i])`, then `reify`, to rebuild the clause's test and body |
| `undoPatch` `meta.cpp:2594`, `2632` | `codeNamed(heads[1])` re-attaches the prior head; line 2657-2667 counts namers by text equality and unlinks the registration of a name no survivor names |
| `priorAttachName` `meta.cpp:2305-2328` | returns `names.front()`/`names[1]` as the name to re-point to |
| `codeNamed` `meta.cpp:249-262` | scans `d.code` for `labelOf(head) == label`, then falls through to the program-image label walk |

The chain is positional (`[test, body]` for plan and handler, `[installed, prior?]` for where and
body, `design/vagent-metaprogramming.md:154`), so index meaning is a second implicit key.
`rebindRefs` (`genesis.cpp:428-435`) also calls `codeNamed`, but for `+d.refs` name-records, which
are names by design (a head's relocation marks name a qualified symbol or a head label across the
program/state split). They are not this card.

What the name does not do: `registerHead` never re-mints a registered head at replay. Genesis (b)
sweeps the `d.code` rank (`genesis.cpp:546-559`) and (e) sweeps it again (`genesis.cpp:606-613`);
the heads are state-side cells that the fold carries. So the premise in §29.2, "the head is
re-minted at replay", does not hold: the cell that `codeNamed` finds at replay is the very cell the
patch recorded. Only `undoPatch` retires one (`unlinkRank(*registered, binds_.dims.code)`,
`meta.cpp:2664-2667`), and it retires the patch in the same step.

#### Failures name-keying allows

1. **Rename.** `codeNamed` matches `+d.name` text. A head whose label cell is repointed (a `reify`
   copy renamed, or `d.name` rewritten by a hand-run Vortex program) stops resolving. Genesis drops
   the patch ("recorded head '...' no longer resolves on d.code", `genesis.cpp:249`) and tombstones
   it. The head cell is intact; only its spelling changed. Same shape as the rename failure §22.3
   closed for the clause.
2. **Shadowing.** `codeNamed` falls through from `d.code` to the program-image label walk
   (`meta.cpp:264-290`). If a registration is lost (a lineage folded before clears, a `d.code`
   unlink), a head-shaped image cell with the same label resolves in its place. The patch replays
   against the wrong head, silently. No failure is reported; the install is simply a different
   fragment.
3. **Collision.** `registerHead` refuses a second head with the same label on one agent
   (`meta.cpp:2255-2262`), so two learns of carved-out `code"..."` heads from different modules that
   spell the label alike refuse the second. Labels of `reify` copies are `reify:<serial>`
   (`design/projects/vagent-actor-executor-review/r2-meta.md:14`), so this bites hand-registered
   heads, not the common path. It is a refusal, not corruption, and cannot be fixed by scoping
   without touching `codeNamed`'s contract (a bare label is an agent-wide space).
4. **Export and import.** `promote` follows a reference by what it names (§22.2); text is copied
   verbatim. A text chain is therefore stable under promotion only as long as the destination's
   `d.code` is consistent with the source's. Two stores merged into one lineage keep both heads on
   `d.code` but a label shared by both resolves to whichever the rank walk meets first.
5. **Replay.** Replay uses the same lookup as the original install, so it agrees with itself unless
   1 or 2 happens between. The replay guard for the clause is already the clause cell (§22.2); the
   head the guard's replay reifies is still looked up by name. That is the one remaining name in
   the replay path of a plan or handler patch.

### 31.2 Options for a head's stable identity

Common to every option: the head cell is already stable (§31.1), so an option that mints a new cell
pays for it with no stability gain; a head also has several namers (the carve-out reuses a
registered head as its own registration, `meta.cpp:2237-2241`), so an option that keys a head by
one of its namers is circular.

- **(a) Reference the registered head cell.** Each chain record carries `+d.ref` to the head, by
  `linkReference` (`records.hpp:364-368`), in place of the `+d.values` text. No new cell, no new
  dimension: `d.ref` already exists and the chain stays on `d.patch-head`/`d.step`. Readers change:
  `patchHeadNames` becomes `patchHeads` returning `std::vector<CellRef>` (or a range view);
  `replayPatch::reifyNamed` takes the cell and checks `codeRegistered`, `undoPatch`'s `stillNamed`
  compares cells, `priorAttachName` is renamed `priorAttachHead` and returns a cell. `codeNamed`
  stops being on the replay path; it stays for `code_named` (the user-facing lookup,
  `prelude/meta.vagent:54`) and `rebindRefs`. Rename (1) and shadowing (2) vanish; collision (3)
  stops mattering for patches. Cost: about 90 changed lines in `meta.{hpp,cpp}`, `genesis.cpp`,
  `records.hpp`; one new reader helper. Format: the record shape changes (see §31.4); a bump of
  `opsSegmentFormatVersion`. Fixtures: any checked-in store with a patch chain regenerates; the
  tests build theirs in-process, so none was found (grep of `tests/` finds only the three
  `vagent_*_test.cpp` builders and `vagent_plasticity_test.cpp:468`'s text reader). Export: the
  reference promotes with the head, as clause and symbol references already do. Mesh/sealing: a
  reference to a state cell is the same class as `d.patch-clause`; no new surface. Self-hosted
  `.vagent` stdlib: none of the `meta.vagent` verbs exposes a chain (`prelude/meta.vagent:40-85`
  has `plan_named`, `code_named`, `label_of`, no `patch_heads`), so nothing to change; user code
  continues to name heads through `code_named`.
- **(b) The defining clause or symbol cell as identity.** Refused. §23.1 shows the clause is
  re-minted when the carried one leaves its rank, and a patch has two heads (test and body) for one
  clause, so the clause cannot say which. A symbol has one head but a plan patch has none.
- **(c) The first patch in the chain as identity.** Refused. A head has several namers (the
  carve-out; a `learn_where` over a head a prior patch registered). If the first patch is
  unlearned the head loses its identity while a later patch still names it; the fix would be a
  head-owner back-edge, which is option (a) plus a cell.
- **(d) Names, scoped by the module cell.** Keep `+d.values` text, add `d.target-module` as the
  patch already has (`mintPatch`'s `module` argument, `meta.cpp:2332`). Cost: about 30 lines, no bump (the
  data shape is a superset), but `d.code` heads carry no module (`registerHead` is agent-wide) so
  the scope is the patch's module, not the head's. It fixes collision for module-qualified names
  and nothing else: rename (1) and shadowing (2) remain. A second key beside the name is what §23.1
  refused ("two keys that can drift"). Refused.
- **(e) A new registration cell per head (the owner's "mint a head cell").** A cell on a new
  `d.head-reg` rank carrying `+d.ref` to the head, `+d.name` display text, and a module. Gains over
  (a): a place to hang per-registration state (a refcount, a retirement tombstone) and a rank to
  enumerate learned heads without scanning `d.code`. Costs: a thirteenth bind-set dimension, a
  second cell per head, a repair path when the head is unlinked behind its registration, and the
  `stillNamed` count still has to be done against the chain. Nothing in the current code needs the
  extra state. Refused as premature; reopen if per-head retirement is ever wanted (see Q3).
- **(f) Leave as names; document the guarantee.** No cost; keeps failures 1 and 2. Its one
  argument is that every other identity in the patch record is now a cell (`ordinal`, `d.patch-
  clause`, `d.patch-symbol`, `d.patch-target`, `d.patch-over`, the two tombstone ranks), so the
  head chain would be the sole name-keyed durable identity in the patch record, which §22/§23
  were written to remove. Refused.

### 31.3 Recommendation and approval items

Take **(a)**. It is the smallest change that removes the last name key from a patch record, it
needs no new dimension, and it reuses `linkReference`/`referenceOf` and the retired-by-cell idiom of
§23 exactly. The ruling follows §23.1: a durable identity is a cell that every genesis finds again;
the registered head is one.

Approval items. Each is a core or on-disk change; none is taken.

1. **Chain records name the head by reference.** `mintPatch`'s chain records carry `+d.ref` to the
   registered head instead of `+d.values` text; `patchHeadNames` and its readers return
   cells. Justification: failures 1, 2 and 5 in §31.1 and the sole remaining name key in the patch
   record. `mintPatch` takes `std::span<const CellRef>` in place of `std::vector<std::string>`
   (`meta.hpp:854`).
2. **Replay and undo resolve a head by `codeRegistered(cell)`, not `codeNamed`.** A recorded head
   that left `d.code` is a fault ("recorded head no longer on d.code"), never a fall-through to the
   program-image walk. Justification: shadowing (2) is silent today; a refusal is the safe
   direction. `codeNamed`'s fall-through stays for `code_named` and `rebindRefs`, whose contract
   (§6.7 of `vagent-metaprogramming.md`) is "label, then image".
3. **`opsSegmentFormatVersion` bump** (`segmented_ops_spool.hpp:97`, now 8) with the old text-chain
   reader deleted, per the no-shims rule. Justification: a store with a text chain has no
   `+d.ref` and would fail the new reader; unlike §22.2's `d.patch-clause`, whose absence
   self-heals by one more install, a missing head reference cannot (the head is found only by the
   name the old reader read). Sequencing is in §31.4.
4. **The `d.patch-head` description in the vagent spec** (`vagent-metaprogramming.md:154`, `:409`,
   `:95`) is reworded: "chain of recorded registered-head references". Documentation only; listed
   so the spec cannot disagree with the code.

Not requested: any change to `code_named`, `registerHead`'s duplicate-label refusal (it still
guards the user-facing name space), or `d.refs` name-records.

### 31.4 Tests, format and staging

Format and sequencing. The new chain record shape needs a version bump (item 3). `arenamove` may
also move `opsSegmentFormatVersion` from 8 to 9. The constant is one line; whichever branch merges
second takes the next number, and the bump is its own last commit so a rebase edits one literal.
The reader deletion in commit 3 is independent of the number. Generated fixtures (none found in
`tests/`; confirm with `grep -rn 'formatVersion' tests` at the time) regenerate after the bump
lands, not before.

Tests (all in `tests/xuzz/vagent_p16_test.cpp`, beside G2's; no library test goes in `xuzz_test`
per standing rule, and these exercise `apps/common/xanadu/vagent`, which the existing P16 file
already covers):

- `VagentP16Test.PatchHeadIsTheHeadCellNotItsLabel`: learn a plan, rename the registered head's
  `+d.name`, run a second genesis; the patch replays (today: dropped with a fault).
- `VagentP16Test.LostRegistrationDoesNotFallThroughToTheImage`: unlink the registered head from
  `d.code` while a program-image head bears the same label; genesis drops the patch with the
  fault of item 2 and installs no clause (today: replays against the image head).
- `VagentP16Test.SharedHeadSurvivesUnlearnOfOneNamer`: two patches name one registered head (the
  carve-out); unlearn one; the head stays on `d.code` until the second goes, by cell comparison.
- Update `vagent_plasticity_test.cpp:468`'s reader and its two assertions (`:870`, `:891`) to read
  `+d.ref`; the chain length contract (2 for plan/handler, 1 or 2 for where/body) stays.
- Existing `LearnCheckpointResumeLearnCheckpointResume` and G2's two tests stay green unchanged.

Acceptance: the three new tests pass; `grep -n "codeNamed" apps/common/xanadu/vagent/genesis.cpp`
leaves only the `rebindRefs` sites (`:431`, `:435`); `grep -rn "patchHeadNames"` finds no
`std::string` return; `make check` for the vagent test targets passes; no `d.patch-head` record in
a freshly minted patch carries a `+d.values` cell.

Staging, four commits, about 250 changed lines in all:

1. Record helpers: `linkHeadReference`/`patchHeads` in `records.hpp`; `mintPatch` writes the
   reference (still reading text), tests for the helpers. About 60 lines.
2. Readers move: `replayPatch`, `undoPatch`, `priorAttachName`, `stillNamed`; the lost-registration
   fault; the three tests. About 120 lines.
3. Delete the text reader and `patchHeadNames`'s string overload; update the plasticity reader.
   About 40 lines deleted, 10 added.
4. Version bump and fixture regeneration (if any); spec rewording of item 4. About 30 lines.

### 31.5 Interaction with the stale `fault:<label>` text

`design/vagent-metacircular-compiler.md:301, 371, 392, 554` (§29.3) specify a `register` drain
whose fault record is keyed by label. With (a), the unbuilt `register` verb has a cell to hang the
fault on: the head it registers. When that verb is built, its fault is a tombstone cell with
`+d.ref` naming the head (the §23.2 convention), and the "kind-registered heads" carrier
(`vagent-metacircular-compiler.md:418-421`) should store head references, not labels, so the same
cell is both `d.code` member, patch-chain referent and fault target. This card edits none of that
text; the design doc is updated when `register` is built.

### 31.6 Open questions for the owner

1. **Version number.** Is a bump to 9 acceptable now, with `arenamove` rebasing to 10 if it lands
   after, or should this card wait for `arenamove` and take the next number once?
2. **Hard fault on a lost registration (item 2).** Or should a lost head re-register from the
   patch's `d.recipe` (heads carry the recipe, so the head can be re-minted) and the patch
   repoint to the new cell? That is a larger change (the head's cell is no longer stable) and
   the recommendation does not take it.
3. **Per-head tombstone.** Is a retired head ever to be tombstoned on its own, the way a retired
   patch is? If yes, option (e) earns its rank; if no, (a) is final.
4. **`code_named` by cell.** Should the `.vagent` stdlib gain a `patch_heads(patch: Cell):
   List<Cell>` read, so user code can ask what a patch installed without spelling labels? Not
   needed by the card; it would add a stdlib verb and fall under the "reuse existing stdlib" rule.

### 31.7 Owner rulings (2026-12-16)

- **Approval 1 approved.** Chain records reference the head by `+d.ref` to the registered head
  cell; `mintPatch` and the readers take cells (option (a)).
- **Approval 2 approved.** Replay and undo resolve a head with `codeRegistered(cell)`. `codeNamed`
  is unchanged for `code_named` and `rebindRefs`. A lost head is a HARD FAULT: no re-registration
  from `d.recipe` (Q2 answered: no) and no fall-through to the program-image walk.
- **Approval 3 approved.** Bump `opsSegmentFormatVersion` and delete the old text-chain reader.
  Numbering: whichever branch merges second takes the next number; `arenamove` (unmerged) takes 9
  and `feature/vql-completion` is at 8. The bump is its own last commit, set to one above the
  value on `origin/feature/vql-completion` when the card finishes (Q1 answered). Fixtures that
  carry patch chains are regenerated in that commit (none were found).
- **Approval 4 approved.** Reword `d.patch-head` in `design/vagent-metaprogramming.md`.
- **Q4 approved.** A `patch_heads` stdlib read for `.vagent` code, placed with the existing
  VAgent/meta reads, reusing existing stdlib functions, with arity/type rows and tests.
- **Q3 unknown.** Whether a retired head ever needs its own tombstone is undecided. It is a
  potential later consideration: if it does, option (e) (the `d.head-reg` rank) reopens, because a
  tombstone needs a registration cell to hang on. (a) is not declared final.
