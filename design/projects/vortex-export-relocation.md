# Vortex export and control flow: can Jump, Branch, Call and Choice be relocated

Status: research and design only. Nothing was built, no production file was changed and nothing was
run. Branch `exportreloc`, based on `feature/vql-completion` at `b6eecda0`. Every claim about code
cites `path:line` at that commit; paths are under `apps/common/xanadu/vortex/` unless they say
otherwise.

The owner's question: "investigate teaching control flow export to relocate (Jump, Branch, Call,
Choice) and any other op that is not relocatable solely due to their arguments being positionals, if
this is possible".

## 1. Answer in brief

- The four opcodes are refused for a reason much smaller than "export cannot relocate positions". A
  target is not a position at all. It is the **absolute cell number of the target opcode**, held as
  an `Int64` in a scalar operand cell. Export already relocates exactly that kind of thing for other
  operands (parameter wings, dimension operands, closure descriptors) through one map. What is
  missing is a *declaration* that this operand is a reference, and nothing declares it.
- The table's refusal list is exactly eight rows. Four are positional (P): `Jump`, `Branch`, `Call`,
  `Choice`. The other four (`ApplyPath`, `ShapeHolds`, `ApplyShape`, `ShapeProject`) are arena-bound
  handles (A), one of them also effectful (I). The claim "P is exactly those four" holds for the
  table. It does not hold for export as a whole: section 4.3 lists refusals and silent gaps that are
  not table rows.
- Relocation is possible and cheap for constant targets. The recommended option (A, section 5.1)
  adds one table field naming each opcode's target operand and one export step, with no format
  change and no VM change. It also lets three duplicate "which operand is the target" lists in other
  files be deleted.
- Two hazards must travel with it, because they exist the moment a program containing these ops can
  be exported after running: live `d.stack` return frames and live plain choice points are not
  carried (section 3.4).

## 2. How the four encode a target today

### 2.1 The encoding

- The compiler mints a scalar cell whose value is the target op's cell number and binds it as the
  op's input: `opIdCell` makes `makeScalarCell(asOpId(op))` (`logic_compile_core.cpp:172-176`; the
  comment at `:171-172` says the VM reads the value, not the cell). `emitChoice`, `emitJump` and
  `emitBranchIf` bind it at input 0, 0 and 1 (`logic_compile_core.cpp:574-592`). The stdlib does the
  same with its own `opref` lambda (`vortex_stdlib.cpp:1798-1800`), and VAgent with `reference()`
  (`vagent/compiler.cpp:1148-1153`).
- The VM reads the value and treats it as a cell: `Jump` does `toInt(inputs[0])` then
  `setCursorOpcode(*cursor, targetOp)` (`vortex_vm.cpp:3930-3937`); `Branch` does the same on
  `inputs[1]` when input 0 is truthy (`:3938-3946`); `Call` pushes a return frame cell holding the
  fall-through op as an `Int64` on the cursor's `d.stack`, then sets the cursor to the target
  (`:3947-3969`); `Return` pops it (`:3971-3987`); `Choice` requires an `Int64` operand in the
  `CellRef` range that names an existing opcode cell, then pushes a choice point or follows the
  oracle path (`:4244-4290`).
- So the target is **neither an instruction index nor an offset**. It is the arena `CellRef`
  (`ArenaManifold` slot reference; in a base-backed arena this equals the store's operation index,
  AGENTS.md "zigzag/manifold"). There is no program counter besides the cursor's own cell, which
  export already relocates (`program_export.cpp:286-288`).
- The graph-target idiom already exists beside it. `BranchFalseCell` and `ScopedChoice` take the
  *opcode cell itself* as an input (`vortex_vm.cpp:3917-3929`, `:4291-4310`), and export walks to it
  and relocates it with no refusal (`program_export.cpp:171-183`). The VQL compiler already lowers
  an unconditional jump as `BranchFalseCell(false, target)` (`vql/compile_view_steps.cpp:54-58`),
  but still lowers a routine call as a numeric `Call` (`:60-63`, used at `:380`, `:463`, `:481`), so
  a VQL step that uses the view routines cannot be exported today.

### 2.2 Why export refuses them

The refusal is a single table string, `kExportNumericControl` ("numeric control targets require
relocation before export", `opcode_table.hpp:184-185`), attached to four rows (`:401-427`, `:575`
region) and thrown by one line of the export walk (`program_export.cpp:184-189`).

It is a **missing relocation declaration**, not an encoding or a structural problem:

- Export treats every `Int64` payload as data unless "the graph schema declares them as references"
  (`program_export.cpp:218-219`, the comment above the type switch at `:289-299`). The schema it
  consults is a short list of cases: grab-wing slots (`:190-206`), dimension operands for `Link`,
  `New`, `Break`, `RankBegin`, `ProbeLink` (`:216-231`) and the mask ops (`:246-268`), and frame,
  closure and bindings descriptors (`:34-83`). A Jump's operand is none of these, so rewriting it
  would be a guess and refusing is the honest answer.
- The relocation machinery itself is general. `referenceOperands` maps a slot cell to the target
  cell; every target is first given a persistent birth, so cycles are fine (the comment at
  `:407-412`), and the slot's value is then rewritten to `cells.at(target)` (`:413-419`). The
  reloaded arena is a copy-on-write view over the rebuilt manifold, so persisted cell numbers are
  the live ones (`tests/xuzz/vortex_frame_export_test.cpp:96-111`).
- Nothing about Jump targets crosses a program boundary: the target op is always in the same arena
  (`Choice` checks `arena.contains` and `getOpcodeKind`, `vortex_vm.cpp:4262-4265`). A stdlib
  function reached by `Call` is minted into the same arena (`vortex_stdlib.cpp:1831-1846`), and
  export persists the whole arena, not only the walked chain (`program_export.cpp:331-345`,
  `:369-376`).

Three real hazards sit behind the refusal and are not about the encoding (section 3.4): live return
frames, live choice points, and targets that are computed rather than constant.

### 2.3 Four parallel lists of "which operand is the target"

The same fact, written four times by hand:

- the VM's validator (`vortex_vm.cpp:4456-4457`, `:4551-4552`);
- the mesh seal: Jump, Call, Choice at input 0 and Branch at input 1 (`mesh_evaluator.cpp:243-248`),
  with the check that the operand cell is a `VortexReference` to an instruction (`:249-258`);
- the VPL graph validator, a `switch` over `BranchFalseCell`, `Branch`, `Jump`, `Call`
  (`vpl/execution.cpp:280-302`);
- VAgent's `validate`, a `switch` over `Jump`, `Call`, `Choice`, `Branch`
  (`vagent/meta.cpp:582-596`).

This violates the "one canonical table in the lowest shared layer" preference, and any export fix
that adds a fifth list repeats the fault.

## 3. The mesh already does this

`sealVortexProgram` has the declaration export lacks. A mesh artifact's cell literal may be a
`VortexReference{cell}`, "artifact-local ordinals, relocated on each worker" that "never carry the
sender's CellRef" (`mesh_evaluator.hpp:31-36`). Seal rejects a control instruction whose target
operand is not such a reference to an instruction in the artifact (`mesh_evaluator.cpp:249-258`),
and execution hydrates each reference as an `Int64` holding the worker's cell number (`:622-626`).
The four ops are `meshRunnable` and pure (`opcode_table.hpp:401-427`, `:575`).

So a relocatable control target already exists in the repository as a type: an `Int64` operand cell
that is declared to be a reference. Export needs the same declaration, from the same place.

## 4. Every row with an export refusal

### 4.1 The table

Classes: P positional only, A arena- or session-bound handle, I impure or effectful in a way export
must not carry, O other.

| opcode (ordinal)     | refusal text (table)    | class | operands                                      | evidence                                          |
| -------------------- | ----------------------- | ----- | --------------------------------------------- | ------------------------------------------------- |
| `Jump` (22)          | numeric control targets | P     | 1 in; target is input 0                       | `opcode_table.hpp:401-408`; VM `:3930`            |
| `Branch` (23)        | numeric control targets | P     | 2 in; target is input 1                       | `opcode_table.hpp:410-417`; VM `:3938`            |
| `Call` (24)          | numeric control targets | P     | 1 in; target is input 0                       | `opcode_table.hpp:419-426`; VM `:3947`            |
| `Choice` (43)        | numeric control targets | P     | 1 in; alternative is input 0                  | `opcode_table.hpp:575-582`; VM `:4244`            |
| `ApplyPath` (100)    | run-time path handle    | A     | 3 in, 1 out; `stream`, `readsHostState`       | `opcode_table.hpp:1038-1048`; mesh refusal `:148` |
| `ShapeHolds` (101)   | shape handle            | A     | 5 in, 1 out; `readsHostState`                 | `opcode_table.hpp:1049-1059`                      |
| `ApplyShape` (102)   | shape handle            | A + I | 5 in, 1 out; `impure`, `sourceMutatingFrom=0` | `opcode_table.hpp:1060-1073`                      |
| `ShapeProject` (103) | shape handle            | A     | 5 in, 1 out; `stream`, `readsHostState`       | `opcode_table.hpp:1074-1085`                      |

The claim holds for the table: **P is exactly `Jump`, `Branch`, `Call`, `Choice`**, and there are no
other P rows. The eight rows are the whole of `exportRefusal` (a grep for the field finds only the
rows, `program_export.cpp:187` and the agreement test
`tests/xuzz/opcode_tables_agree_test.cpp:244`).

### 4.2 Why the shape rows are A and not P

The refusal text says it: "a shape handle is a cell of this session's arena and has no exported
form" (`opcode_table.hpp:172-183`), and the comment above says the cell "has no sealed form until
lenses (V6) give a descriptor a home". The mesh refuses the same four for the same reason
(`:148-157`). The operand is a cell number *plus an epoch witness* (design
`vql-shape-dispatch-design.md` 11.6) and the evaluation reads host state. It is not a program
position, and a number cannot be rewritten into a handle whose cells are not in the export.

### 4.3 Refusals and gaps that are not table rows

The question "is P exactly these four" has a second reading: which *other* operands are positional
but not refused. I did not audit every opcode; these are the ones found while reading export.

- **Refused in code, outside the table.** A constant `CellOfInt` or `EpochOfCell` operand
  (`program_export.cpp:238-283`): a cell number as data, class A-like (the number names a cell of
  this arena). `IntOfCell` is accepted. Handle `ValueKind`s (`:289-299`), foreign or base-backed
  cells (`:101-104`, `:300-302`), live guards and groups (`:109-120`), live frames (`:121-123`) and
  a live scoped choice (`:137-141`).
- **Silent gap 1: the return stack.** `Call` mints a frame cell holding an `Int64` return op on the
  cursor's `d.stack` (`vortex_vm.cpp:3951-3963`). That cell is an ordinary arena cell with an
  `Int64`, so export's value-kind check passes (`program_export.cpp:289-298`) and the number is
  written as data. Today this cannot arise because `Call` is refused, but it will the moment `Call`
  is exportable after a program has run partway.
- **Silent gap 2: live ordinary choice points.** The refusal at `program_export.cpp:112-120` looks
  only at guard, group and scope fields of each choice point. A plain choice point (`altOp`, a
  `Mark`, a Dewey path; `vortex_vm.hpp:452-477`) lives in the VM's C++ stack and is not a cell, so
  export drops it without error. Unreachable now because `Choice` is refused; reachable through
  `pushChoicePoint` from a host, as the tests do
  (`tests/xuzz/vortex_scoped_choice_routes_test.cpp:94`).
- **Unaudited.** Other opcodes that read an `Int64` as a cell number (`Value`, `Splice` and `Bind`
  are in the mesh's integer-converting list, `mesh_evaluator.cpp:548-555`) carry no export refusal
  and no relocation. I did not trace them. If any treats an operand as a cell number rather than a
  value, it is a silent wrong export of the same shape. This is a follow-up audit, not a claim.

## 5. Options for the four P opcodes

All three keep the preferences: no sentinel (a target is `std::optional` or a thrown refusal, never
a reserved value), no shim, and each core change is its own approval (section 6).

### 5.1 Option A: declare the operand in the table, relocate through the existing map (recommended)

**What.** Add one field to the descriptor row naming the operand that is a control target. A natural
shape is `std::optional<std::size_t> controlTarget`, set to 0 for `Jump`, `Call`, `Choice` and 1 for
`Branch` (`BranchFalseCell` and `ScopedChoice` need nothing: they are already graph targets). In
`exportProgram`, replace the throw at `program_export.cpp:184-189` for those four with:

1. read `core.inputsOf(opcode)[target]` and require an `Int64` whose value is the cell number of an
   opcode (`vm.getOpcodeKind` succeeds, `arena.contains`);
1. require the operand to be a constant: not in `core.outputsOf` of any visited instruction (the
   same shape as the `numberOperands` post-walk check at `:273-283`, inverted);
1. require the operand cell not to be read as data by another operand of a different role
   (`dimensionOperands` and `referenceOperands` use `emplace`, so a shared cell is first-wins and
   silent; make a conflict a thrown refusal);
1. `referenceOperands.emplace(operandCell, target)` and push the target onto `instructions`, as the
   `BranchFalseCell` case does at `:178-183`, so an unexportable opcode cannot hide behind a jump.

The existing loop at `:413-419` then rewrites the operand's value to the persisted cell number.

**VM, import, promote, format.** No VM change. No import change: a reloaded arena keeps persisted
cell numbers. No Structure operation or on-disk format change, so no version bump and no fixture
regeneration. `ArenaManifold::promote()` already maps refs rather than trusting them, and
`promoteAndAttachToStore()` persists a compiled program through that road; this option leaves it
alone (a control operand is an ordinary cell, so promote carries it; whether promote also remaps the
`Int64` payload, rather than just the cell, is not something I verified and must be a test, section
7).

**Call resolution.** The callee is an opcode cell in the same arena. A stdlib function is minted
into that arena and exported with it (`program_export.cpp:331-345`). A call to a program in another
store is refused as today: `arena.contains` fails, or the cell is a proxy (`:300-302`). Cross-store
would be a separate design using `GlobalOpRef` (`opRefOf`/`localiseOpRef`).

**Choice, back-edges, loops.** A `Choice` op exports as a static alternative reference; the choice
point it pushes exists only at run time. Cycles are not a problem: relocation runs after every cell
has a persistent birth (`:407-412`), and `d.spin` cycles already export. Back-edge targets are no
different from forward ones.

**Seal, mesh purity, epochs.** The four ops stay `meshRunnable`. The mesh seal can then read the
same table field instead of its list (`mesh_evaluator.cpp:243-248`), as can VPL and VAgent (section
2.3). None of the four has an epoch witness, so no witness is involved; `EpochOfCell` stays refused
by the mesh (`opcode_table.hpp:148-152`).

**Cost.** One table field, about 25 lines in export, one test row change
(`tests/xuzz/opcode_tables_agree_test.cpp:244` asserts the refusal text per row), new export tests
(section 7). Deleting three duplicate lists is optional and separately approvable.

**Risk.** Computed targets refused (none found: every emitter reviewed passes a constant; VAgent
passes a "ref-box cell", `vagent/compiler.cpp:1148-1153`). A target operand shared with a data use
refused loudly. The two silent gaps of section 4.3 must be closed in the same change or `Call` and
`Choice` become exportable into a wrong state.

### 5.2 Option B: make the target the opcode cell itself (the graph-target idiom)

**What.** `Jump`, `Branch`, `Call`, `Choice` take the target opcode cell as the operand, as
`BranchFalseCell` and `ScopedChoice` do (`vortex_vm.cpp:3917-3929`, `:4291-4310`): the operand wing
slot *is* the reference, so the export walk at `program_export.cpp:190-206` relocates it and follows
the target with no new code. This is the "program is cells, a jump is a link" answer in its purest
form.

**Cost.** Large. About 60 `vm_.mintOpcode(Jump|Choice|Branch)` sites in the stdlib alone
(`vortex_stdlib.cpp:1560`, `:1831-2300`), the logic compiler, VQL, VPL, VAgent
(`vagent/compiler.cpp:1186`, `:1946`) and the mesh seal and hydrate. Changing the meaning of
ordinals 22, 23, 24, 43 breaks every stored program, so the safe form is four new opcodes appended
to the enum and the old four deleted later; that is a format change (the ordinal is stored: export
writes `RestoreBindings` by ordinal at `program_export.cpp:469-472`) and needs a version bump and
fixture regeneration under AGENTS.md. It also removes computed targets for good.

**Benefit over A.** The target is visible to link traversal, and the Spanfilade-style "who refers to
this" question is the incoming wing edge. It removes the *need* for a declaration. A is the cheap
step towards it: once the table says where the target is, the front ends can migrate one at a time.

### 5.3 Option C: a dimension link from the op to its target, or labels and a symbol table (refused)

- **A link along a dimension (for example `d.flow`).** A rank cell has one POS and one NEG neighbour
  per dimension, so only one op could target a given cell. A join point such as `#GOAL_TO_JOIN` is
  targeted by several jumps (`vortex_stdlib.cpp:1839-1851`). Making it work needs a per-jump slot
  cell between op and target, which is exactly the wing slot of option B. Refused as a separate
  mechanism.
- **A label or symbol table.** It would be a side table in the representation, which the owner has
  ruled against, and the compile-time `Label` the logic compiler already has is *compile-time only*:
  `markTargeted` and `kLabelPlaced` flags sit in a cell but the target is still written as an op id
  (`logic_compile_core.cpp:574-592`). Export would still need the rewrite of option A. Refused.
- **Rewrite indices on load.** Writing source cell numbers and relocating at import instead of at
  export. The export map is available only at export and the reloaded arena needs no pass; moving it
  later costs a load-time scan of every operand for no gain. Refused.

## 6. Recommendation and the core changes that each need approval

Take option A, as three separately approvable steps, and treat option B as a later migration that A
makes incremental.

1. **Table field and export step** (option A as written). Core: `opcode_table.hpp` and
   `program_export.cpp`. Cost: small; no format change.
1. **Close the two silent gaps with the same change or before it.** Refuse export when any cursor
   has a non-empty `d.stack`, and when the VM's choice stack holds any plain choice point (or
   persist them, which is a larger design). Alternatively add the return frame cells to
   `referenceOperands`; they are plain `Int64` refs to opcode cells and the relocation is identical.
   The choice stack cannot be carried as cells today, so refusal is the cheap answer. Core:
   `program_export.cpp`.
1. **Delete three duplicate target lists** by reading the table field: the mesh seal, the VPL
   validator, VAgent's `validate`. Core in the mesh and in two front ends; each its own approval.
1. **Optional later:** option B, one front end at a time, with the version bump and fixtures. Needs
   its own plan and approval; not recommended before the A-class question settles.

I do not recommend teaching export to relocate a *computed* target. It would need data-flow analysis
in export to prove the number is a reference and would reintroduce the guess this table exists to
remove.

## 7. How it would be verified (for whoever builds it)

None of this was run. A build would need the submodules and a headless, XDG-redirected run per
AGENTS.md. Tests, in the style of `vortex_frame_export_test.cpp`:

- export a loop (`Jump` back-edge), reload into a fresh VM, run to completion;
- `Branch` taken and not taken, `Call` then `Return`, `Choice` then `Fail` enumerating two
  alternatives;
- a stdlib goal program (`#GOAL_TO`) round trip;
- refusals before the first Store mutation: a computed target, a target that is not an opcode, a
  shared operand cell, a live `d.stack`, a live plain choice point;
- `promoteAndAttachToStore()` of a program with a `Jump`, and `xudu-dump --section=ops` before and
  after to diff meaning, not bytes;
- the agreement test updated for the four rows now exportable.

## 8. A-class refusals, separately and briefly

This is a different question from the above and should not ride on the same approval.

- A handle is an arena cell number *and* an epoch witness (`vql-shape-dispatch-design.md` 11.6,
  11.8), and the opcodes read host state. A **constant** handle, a marked cell in the program's own
  arena, could be exported by value with its rule cells through the same `referenceOperands` map,
  exactly like a control target. A **run-time** handle held in a variable cannot: it does not exist
  until the program runs.
- The witness cannot be copied. It states "this cell has not been released since I looked", which is
  session-bound; the loaded program would have to re-mint it, or drop the check for a closed
  program. That is a decision about what the witness means across a reload, and the table's own text
  ties it to lenses (V6, `opcode_table.hpp:169-171`).
- `ApplyShape` is effectful (`impure`, `sourceMutatingFrom = 0`), which is not by itself a bar
  because other impure ops export. I did not verify the operand roles of the five inputs, so which
  of them is the handle and which the witness is an open item.

Verdict: possible in principle for constant handles, not recommended until V6 gives descriptors a
home, and not part of the control-flow approval.

## 9. Refused alternatives, in one place

- Relocate a constant `Int64` only if it "looks like" an opcode cell number: a guess, and a data
  integer that happens to equal a cell number would be corrupted.
- Fix export for `Jump` only and leave `Call` and `Choice`: the return stack and choice stack
  hazards are exactly what `Call` and `Choice` add.
- A parallel "relocatable operand" list inside export: a fifth copy of section 2.3.
- Persisting the C++ choice stack as cells now: out of scope; refuse instead.
- Link-per-op along one dimension: fan-in breaks it (section 5.3).

## 10. Open questions for the owner

1. Is a constant-only target acceptable, with computed targets refused by name?
1. Should step 2 refuse live `d.stack` and choice points, or should return frames be relocated too
   (cheap) while choice points stay refused?
1. Is the audit of other cell-number-reading opcodes (`Value`, `Splice`, `Bind`) wanted as its own
   card?

## 11. Built: option B (2026-12-03, branch `ctltargets`)

The owner accepted option B, "the xanadulogical way". It is built as follows. Paths are under
`apps/common/xanadu/vortex/` unless they say otherwise.

- **The operand.** The target operand of Jump, Branch, Call and Choice is bound to the target opcode
  cell itself (`core.bindInput(op, target)`), so the operand wing slot is the reference that
  `program_export.cpp` already relocates for BranchFalseCell. The VM reads it through
  `controlTargetCell` and `directControlTarget` (`vortex_vm.cpp`).
- **One table field.** `OpcodeInfo::controlTarget` (`opcode_table.hpp`, §11.11 of the shape-dispatch
  design) names the operand for the six control opcodes. Read from it now: the VM (pipeline skip,
  transfer lists), export, the mesh seal and hydration, the VPL validator (`vpl/execution.cpp`),
  vagent's `validate` (`vagent/meta.cpp`) and held-closure capture (`held_closure.cpp`). No
  hand-written copy is left.
- **Mint sites changed.** Stdlib: the `opref` lambda is now the identity, which converts every
  static site in `std:goal` at once. Logic compiler: `emitJumpToOp`, `emitChoice`, `emitBranchIf`
  and `emitFailNow` (`logic_compile_core.cpp`, `logic_compile_builtins.cpp`). vicon: `opref`. VQL:
  `emitCallRoutine`. VAgent: `jump`, `gate`, six Choice sites and the Call site
  (`vagent/compiler.cpp`).
- **Format.** `opsSegmentFormatVersion` 2 to 3 (`segmented_ops_spool.hpp`). The node layout did not
  change, but a version 2 segment holds control operands that mean something else. It is refused by
  name (`OpsSegmentUnreadable`, both versions in the text). Every fixture was regenerated.
- **Silent gaps: refuse, not relocate.** Export refuses, before writing anything, a live `d.stack`
  return frame and a live plain choice point. That is the smaller honest step: a return frame could
  be made a reference, but the choice stack lives in C++ and cannot become cells without a larger
  design, and one half done would leave the other half silent.
- **Runtime-computed targets remain, and export refuses them (superseded by section 12).** A target
  that is not an opcode cell is still read as an Int64, because std:goal generators take their
  continuation in a `cont` operand a caller writes at run time, and vicon's procedure entry and
  return indirections are patched or written the same way. Replacing those needs an indirect jump,
  which would be a new opcode and needs approval. Export refuses such a target by name ("its control
  target is a computed value, not an opcode cell"), and so does held-closure capture.
- **Mesh.** The artifact wire form is unchanged: the target is a `VortexReference` to an
  instruction. Hydration binds the instruction cell itself. The seal now reads the table, so
  BranchFalseCell, which had no check, is held to the same rule.
- **Refused and untouched.** The A-class rows (ApplyPath, ShapeHolds, ShapeProject, ApplyShape) keep
  their export refusals and await the owner's review after V6. Route (b) is not touched.
- **Held closures.** Capture treats a control target as an instruction to copy and relocate, tested
  by capturing a closure whose entry is a Jump, releasing the source program and running the copy.
  The refusal for Jump is lifted accordingly; computed targets still refuse.

## 12. Built: the indirect jump (2026-12-03, branch `jumpind`)

The owner approved one new opcode for computed control targets, with the target held as a reference
and never an integer. Paths are under `apps/common/xanadu/vortex/` unless they say otherwise.

- **The opcode.** `JumpIndirect`, `JUMP_INDIRECT`, the next append-only number (105 once ApplyLens
  took 104; one enumerator in `opcode_kind.hpp`, one row in `opcode_table.hpp`, no other table
  edited). One input, no outputs, `Family::Plain`, not impure. The name is the enumerator in snake
  case, as the table's naming test requires, and says what differs from `Jump`: the operand is read
  through a reference. Not mesh-runnable (the row's `meshRefusal` says a reference cell is a cell of
  the evaluating arena and has no sealed form); no `exportRefusal`, because export relocates it.
- **How the table describes it.** `ControlTarget` gained `viaReference`. The row is
  `{operand 0, transfers, viaReference}`: the operand is the holder, not the instruction. Consumers
  that want an operand that is an opcode cell (mesh seal, VPL's unplaced-label check, vagent's
  `validate`) skip it; export and held-closure capture handle it.
- **The reference.** A reference cell is an `OpHandle`-kind arena cell, the arena's own typed
  reference (`ArenaManifold::handleTarget`), which reads as no Int64 and which promotion already
  relocates. `VortexCore::makeReference`, `setReference` and `referenceTarget` are the whole API.
  Refused alternative: an Int64 relocated "because it names a cell", which export rejects in section
  9; and a link per holder, which fan-in breaks (section 5.3), since seventeen holders name one
  halt.
- **VM semantics.** `JumpIndirect` sets the cursor to the instruction its holder names. A holder
  that names no cell, or a cell that is no instruction, fails the step by name. `controlTargetCell`
  is the one reader and takes no values: the Int64 fallback is deleted, and so is the Int64 branch
  of Choice and `directControlTarget`. Jump, Branch, Call and Choice given a number fail by name.
- **Return frames became references.** Call (and RunCall) push a reference cell naming the successor
  instruction, and Return reads it, so no control transfer reads an integer. Export still refuses a
  live `d.stack` frame, by name: the frame could now be relocated like any holder, but a live frame
  also needs the cursor's stack and counter restored, which is not claimed here.
- **Converted sites.** `vortex_stdlib.cpp`: the fourteen `std:goal` produce Jumps whose operand is a
  `cont` cell are `JumpIndirect`, and `contCell` is a reference to `goalHalt_`; a caller points it
  with `setReference`. vicon (`vicon/compiler.cpp`): entry and return are `Call` and `Return`; the
  call site's successor is its produce continuation, an entry `Nop` per procedure is linked to the
  body once it exists, and `__vicon_ret`, `Resolve` and the patched indirection cell are gone. VPL,
  VQL, the logic compiler and VAgent's static sites were already direct (section 11).
- **Not converted.** VAgent's `RunCall` and `RunResume` read their fail target, and `RunCall` its
  head box, as Int64 operands. They are not control-target rows; converting them needs a table
  description of those operands and is for the owner.
- **Export.** The walk follows the instruction a holder names, and export writes the holder with its
  bits mapped to the persisted birth. Kept refusals, each by name: a `JumpIndirect` whose operand is
  not a reference cell; a reference naming a cell that is no instruction; any other handle value; a
  live return frame; a live choice point (section 11).
- **Held closures.** Capture copies a holder by what it names (`HeldDataNode::names`), so the copy
  jumps inside the copy; a holder naming no instruction refuses.
- **Format.** No on-disk shape changed: a reference cell is an ordinary `SetValue` with an existing
  kind, and the sample stores hold no exported indirect jump. `opsSegmentFormatVersion` stays 3.
- **Promotion.** `zigzag::promote` copies no operand wing and no relocation for a reference cell (a
  plain `Halt` with one input loses its input the same way), so `promoteAndAttachToStore` refuses a
  program containing a `JumpIndirect` by name and writes nothing; `exportProgram` is the road that
  relocates it, and `JumpIndirectTest` round-trips it through export, save, load and run.
- **Still Int64.** VAgent `RunCall` / `RunResume` fail targets and the head box still read Int64;
  converting them needs owner approval.

## 13. Arena-bound handles: can the A-class opcodes be exported

Status: research and design only. Nothing was built and nothing was run. Branch `handleexport`, from
`feature/vql-completion` at `c3fd12b9` (V6 merged). The number is 13 because the `jumpind` branch
holds 12 (the indirect jump); paths are under `apps/common/xanadu/` and every line number is at the
base commit. Where a claim rests on `jumpind`, which is in flight, it says so. This answers §8,
which left the operand roles unverified.

### 13.1 Answer in brief

- A handle operand is **two things that today look like one**. The compiler binds a fresh scalar
  cell holding an `Int64` that is the shape's (or path's) cell number
  (`vql/compile_shape_cells.cpp:688`, `vql/compile_dynamic_view.cpp:253`,
  `vql/compile_semantic_shape.cpp:96-150`), and the VM reads that number back and re-checks it
  (`vortex/vortex_vm.cpp:1105-1135`, `vortex/vortex_apply_shape.cpp:60-77`,
  `vortex/vortex_streams.cpp:820-850`). The number is a reference written as an integer. Export
  cannot relocate it for the reason §9 gave for control targets, and the fix is the same: **bind the
  handle cell itself as the operand** (option B), so the operand wing slot is the reference that
  `program_export.cpp:218-232` already relocates.
- The four shape and path opcodes (101, 102, 103, 100) can then be exported **by value**: the
  shape's cells already travel, because export writes the whole arena
  (`program_export.cpp:318-400, 423-460`). What does not travel correctly is the shape's *own*
  integer references, three kinds of box, and its witnesses. Those are the real work (13.3, 13.4).
- `ApplyLens` (104) is a different case. Its lens is already a wing reference (the operand is a
  stream built by `AppendStream` over the lens cell, `vql/compile_dynamic_view.cpp:822-836`), so it
  has no integer to fix. It is refused for two other reasons: the row, and the **arena-wide scan
  that refuses any held closure** (`program_export.cpp:168-173`), which a lens always is.
- A **computed** handle cannot be exported and is refused by name; a **session variable** is a
  constant by the time it is compiled (13.5).
- **Finding, by reading and not run:** export already ships shape and path cells it does not refuse,
  with their `d.vql.dim` and `d.vql.nested` boxes unrelocated (13.3). That is a silent gap today,
  before any opcode is lifted, and it should be closed first whatever the owner decides about the
  rest.
- **Finding:** `jumpind`'s note that a reference cell is something "promotion already relocates"
  does not match `ArenaManifold::promote` (13.6). Only `exportProgram` relocates it.

### 13.2 What each handle points at

| opcode             | operand that is a handle                                  | what it names                                                                               | witness read                      |
| ------------------ | --------------------------------------------------------- | ------------------------------------------------------------------------------------------- | --------------------------------- |
| `ApplyPath` 100    | input 1, `Int64` constant                                 | a path cell: self-link on `d.vql.path`, steps on `d.vql.step`                               | `d.vql.epoch` box on the path     |
| `ShapeHolds` 101   | input 1, `Int64` constant                                 | a shape root: marker `d.vql.shape`, rules on `d.vql.rule`                                   | `d.vql.epoch` on each shape level |
| `ApplyShape` 102   | input 1, `Int64` constant                                 | the same root; the op also writes links on its subjects (`sourceMutatingFrom = 0`)          | the same                          |
| `ShapeProject` 103 | input 1, `Int64` constant                                 | the same root; writes no existing cell                                                      | the same                          |
| `ApplyLens` 104    | input 0, a stream whose one member is the lens (get) root | a held closure root with a `d.vortex.held` box and a `d.vortex.lens` record to the put root | `d.vortex.held` box, per callback |

Inputs 2 to 4 of the shape opcodes (rule, depth and path-step ceilings) and input 2 of `ApplyPath`
are ordinary integers and stay so. Each reader refuses a number that names no cell or a cell born
under another operation (`birthOp != handle`).

What the cells are, each one a place where a cell number hides:

- **Rule cells** (`vql/shape_cells.hpp:1-50`, `vql/compile_dynamic_view.cpp:274-297`): the rule's
  text is its dimension's name; kind, direction, negation and bidirectionality are cells on their
  own dimensions; a target is a scalar on `d.vql.target`. These are data and need no relocation.
- **`d.vql.dim` boxes** (`vql/view_cells.hpp:56`, `vql/view_cells.cpp:203-241`): an `Int64` cell
  holding the **number of a dimension cell**, read back and checked against the rule's text. The
  header gives the reason it is a box (a link would evict a neighbour, since a cell has one
  neighbour a side). It is an integer reference.
- **`d.vql.nested` boxes** (`vql/shape_cells.cpp:70-86`): when a rule shares another shape the edge
  reaches an `Int64` box holding **that handle's number**; a literal nest is the shape's own copy
  and needs nothing. Also an integer reference.
- **`d.vql.via`** is a real link from the rule to a shared path cell. It is relocated as an edge.
- **Path steps** carry `d.vql.dim` boxes the same way (`vql/path_cells.hpp:60-85`).
- **Witnesses** are `Int64` boxes on `d.vql.epoch` holding `epochOfCell(level)` at mint time
  (`vql/shape_cells.cpp:61-68`), read by `staleShapeReason` (`vql/shape_cells.cpp:274-312`) with
  "absent means refuse" at every level (W2). The value is a **count of releases in the session's
  arena**, which is not a cell number but is session state. A held closure keeps the same thing on
  `d.vortex.held` (`vortex/held_closure.cpp:532-560`).
- **Held closure and lens cells** are the closure value the VM already reads (descriptor, frame,
  body, captured cells) plus the box and the lens record. A closure's own cell numbers sit in
  descriptor records that export already declares and relocates for a non-held closure
  (`program_export.cpp:44-95`, `vortex_closure_export_test.cpp`).

### 13.3 Constant handles, by value, through the reference map

**Can export copy the handle's cells along with the program?** Yes, and it already does, because
`exportProgram` does not walk reachability: it writes every cell of the arena and every positive
edge (`program_export.cpp:318-400`, `423-460`), so no image of the shape is needed. The `cells` map
(`program_export.cpp:421-428`) gives every arena cell its persisted birth, so a box naming a cell
can be written as that cell's persisted number by the same `referenceOperands` step that writes wing
slots (`program_export.cpp:433-441`). The consequences:

- **The operand.** With option B the wing slot is the reference and needs no new export code. What
  remains is one walk step: `controlTargetOf`'s sibling for handles, a table field naming the handle
  operand so export checks it is a cell carrying the marker.
- **Dimension identity.** `d.vql.dim` boxes are exactly the pattern `dimensionOperands` serves for
  `VqlMaskLinks` and the structural opcodes (`program_export.cpp:246-258, 286-298`): register the
  box as a dimension operand and the dimension joins `axes` and is created in the store by
  `DimensionRegistry::getOrCreate` by name, and the box is rewritten to the persisted dimension
  cell. A rule whose dimension has no link yet in the arena is why it must be registered this way
  and not found through `link.dim` (`program_export.cpp:334-340`): the box is the only thing naming
  it. `readDimensionEdge` checks the dimension's text against the rule's, which holds after the
  move.
- **Shared nests.** A box naming a handle maps to `cells.at(handle)`. The handle is one cell, so it
  is written once, and every box naming it is rewritten to it. Nothing is duplicated, and the shared
  case costs what it costs in the session: seven cells a level (`vql/shape_cells.hpp:20-26`).
- **The silent gap.** Nothing in `program_export.cpp` mentions `d.vql.dim`, `d.vql.nested` or
  `d.vql.epoch`: the value switch lets `Int64` through as data (`program_export.cpp:318-327`). So an
  arena that holds any shape or path (every session that has run a shape query does) exports its
  boxes holding **arena numbers**, which name other cells or none in the loaded store. The reader
  would refuse most of these by name (`readDimensionEdge` checks the text), but a number that lands
  on a cell of the same name would not be refused. This needs a test before anyone relies on it, and
  the repair is the same registration the opcodes need, so it is the first step of any route.
- **Export is arena-wide, so one bad shape blocks everything.** A stale shape, a `d.vql.late` rule
  or a computed rule anywhere in the arena would be written with boxes that name released cells and
  `cells.at` would have nothing to map them to. Export must validate every shape and path it finds
  (`staleShapeReason`, `stalePathReason`) and refuse by name, as it already refuses a held closure
  anywhere. Precedent exists; the price is that one dead variable in a session blocks an unrelated
  export. The better cure, writing only what the program reaches, is how `promote` works and is a
  larger change (13.6).

**The epoch witness: re-mint, carry and validate, or drop.**

- *Carry* is wrong. The value is a count of releases in the session that wrote it. A loaded arena
  answers `epochOfCell` of a base cell with `epochs_.floor` (`zigzag/arena_manifold.cpp:2474-2482`),
  which is 0 for a fresh overlay and larger after an assignment or hydrate (`:3748`). A carried 7
  would make `staleShapeReason` call every loaded shape stale. (The header says a base cell "answers
  epoch 0" at `arena_manifold.hpp:955-957`; the code answers the floor. Both agree on a fresh arena.
  It is a doc defect worth a line.)
- *Drop* is attractive because a persisted cell cannot be released, so what the witness guards
  cannot happen. But W2 says an absent witness is refused at every level
  (`vql/shape_cells.cpp:285-292`), and dropping it means a second regime in four readers
  (`staleShapeReason`, `stalePathReason`, `staleHandleReason`, `heldClosureStaleReason`): "no
  witness is fine on a base cell". That is a change to what the witness means, and it trusts any
  store that carries shape cells, not only an exported one.
- *Re-mint* keeps W2 universal. Export **validates** each shape and path is current first (a stale
  one refused by name, otherwise export would launder a dead number into a valid-looking one), then
  writes the witness box as 0, and a load step calls `refreshShapeWitnesses`, `refreshPathWitnesses`
  and the held-closure assembly's box write (`vql/shape_cells.cpp:158-182`,
  `vql/reclaim.cpp:355-362`) over every marked cell. Zero is already right for a fresh overlay, so
  the load step only matters once the floor has moved, and the failure when it is missed is a named
  refusal, not a wrong answer. **Recommended.** Cost: writing the box shadows the base cell into the
  arena (copy on write, per shape level, once), and there is no single loader to call: the tests
  build `ArenaManifold(&manifold, store)` and run
  (`tests/xuzz/vql_contract_export_test.cpp:95-96, 411-412`). The hook belongs where a program is
  opened to run, which is a decision for the owner.

### 13.4 Held closures and lenses (ApplyLens)

- Its operands need no conversion: the lens and subject cells are wing references already, appended
  to a stream by `emitAppendStream` (`vql/compile_call.cpp:941-945`), and the replacement is a cell.
- Two refusals remain. The row (`opcode_table.hpp:1128`), and the arena-wide scan that throws for
  any cell linked on `d.vortex.held` (`program_export.cpp:168-173`). The scan's stated reason is
  provenance: the closure's body "is a copy this arena made outside any program", so the store could
  not show where it came from.
- That reason does not hold for the code as it is. Export already walks a closure's frame entry
  (`addFrameReferences`, `program_export.cpp:35-42`), so a held closure's body ops are visited and
  checked like any program's, and its descriptor records are relocated by the existing claim
  machinery. A held closure is an ordinary closure value plus the epoch box and the lens record
  (`vortex/held_closure.hpp:22-30`), and `d.vortex.lens` is an ordinary link. What is missing is
  what 13.3 already needs for shapes: a freshness check and a re-minted box. The lens record's put
  root is a second held closure with its own box.
- The cost is real, and larger than the shape opcodes: a lens's callbacks may contain any opcode a
  closure body may, so lifting the scan means every opcode in a lens body is held to export's rules
  (they already are, by the walk), and a held closure whose body holds a shape opcode inherits 13.3.
- **Do not lift the row without checking capture.** `captureClosure` refuses an instruction whose
  row has an `exportRefusal` (`vortex/held_closure.cpp:272-276`). That refusal is what stops a
  copied closure body from keeping an `Int64` handle that names the *source's* shape. Lifting a row
  to make export work silently lifts it for capture, settle and reclaim too. Under option B capture
  refuses the body anyway, by its own data rule (an operand cell with links,
  `held_closure.cpp: 198-212`, names a live cell by position), so the by-name message is lost and
  nothing else. If capture is to *accept* such a body, the shape must be copied by value too, which
  is a shape image alongside `HeldClosureImage`, and is a larger change this section does not ask
  for.

### 13.5 Run-time handles

A handle held in a session variable is resolved to a cell at compile time (`runTimeShapeHandle`,
`vql/compile_shape_cells.cpp:580-640`), so by the time a program exists it is a constant and 13.3
applies. A handle **computed in the program** (an `IntOfCell` result fed to a shape opcode) is a
number that depends on the arena it is run in. Under option B the VM reads the operand as a cell, so
a computed handle can only arrive through `CellOfInt`'s reference slot, and export's existing rule
for `CellOfInt` (a constant operand refused, a computed one allowed,
`program_export.cpp:262-278, 301-308`) governs it unchanged. **No sound way to export a computed
number as a handle exists, and none is needed: it is refused by name**, in the same words export
uses for a computed control target.

### 13.6 Persistence target: what promotes as an ordinary cell

The two writers are not equal.

- **`exportProgram`** (what VQL and VPL call, `vql/compiler_export.cpp:9`, `vpl/compiler.cpp:1314`)
  maps every ref itself and relocates declared references. This is where handles go.
- **`ArenaManifold::promote`** (`zigzag/arena_manifold.cpp:2949-3300`) writes only what is reachable
  from a root, by links, and copies an `Int64` payload **verbatim** (`:3199-3201`). A wing slot is
  an `Int64` holding an arena number, so `promoteAndAttachToStore` persists a program's operands as
  raw arena numbers; its one test compiles a VQL expression and checks the attachment link
  (`tests/xuzz/vortex_host_test.cpp:274-287`), not the operands. This is true of control targets
  too, so it is not new with handles. Handles would add a worse one: the shape is not reachable by
  any link from the opcode, so promote would leave it behind and write a number naming nothing. Do
  not route handles through promote until promote relocates wing slots, which is its own card.

Per part:

| part                                   | ordinary persisted cell?                                                                                                                                                                                               |
| -------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| rule, step, kind, direction, target    | yes: scalars, text and links                                                                                                                                                                                           |
| scratch content                        | yes: `exportProgram` re-spools text into the permascroll (`program_export.cpp:424-430`); promote does so too                                                                                                           |
| `d.vql.dim` and `d.vql.nested` boxes   | **no, integer references**: need relocating as above or converting to reference cells                                                                                                                                  |
| epoch witnesses                        | no: session state; re-mint (13.3)                                                                                                                                                                                      |
| `ephemeralBit` in a number             | every arena number carries bit 31 (`zigzag/manifold.hpp:199`); a stored copy is meaningless unrelocated                                                                                                                |
| `OpHandle` reference cells (`jumpind`) | export relocates them (`jumpind`'s walk); **promote refuses** an ephemeral one without a `d.mesh.relocation` marker (`arena_manifold.cpp:3024-3033`, `foreign_op_handle.cpp:109-117`), and `makeReference` writes none |
| settle's copy-out                      | refuses any `OpHandle` cell (`zigzag/arena_copy_out.cpp:85-88`): a shape that held reference cells would stop settling                                                                                                 |
| held closure box and lens record       | the box is session state (re-mint); the record is a link                                                                                                                                                               |

**The integer-reference finding.** `d.vql.dim` and `d.vql.nested` boxes hold cell numbers as
`Int64`, which is what the owner's rule forbids. They were made integers deliberately and the reason
is sound: a link would evict, so the box is a cell of its own. The xanadulogical form of a box is a
**reference cell**, the `OpHandle` kind `jumpind` introduced (`VortexCore::makeReference`), which is
a cell of its own, evicts nothing and reads as no integer. Converting is correct in kind but has
three prices that make it a separate decision: `copy-out` refuses `OpHandle` cells (a reference-cell
shape cannot settle until copy-out maps them), `promote` needs the marker (above), and `reclaim`'s
hand-written rewriting of boxes (`vql/reclaim.cpp:233-248, 365-385`) would be replaced by a generic
map, which is a simplification and also the largest edit. So the recommendation is in two steps:
relocate the integer boxes by declaration now (the same shape as `VqlMaskLinks`, which is also an
integer dimension number and is tolerated), and convert them to reference cells as a separate
approval that includes copy-out and promote.

### 13.7 Mesh

By-value export does not make any of these mesh-runnable and nothing is recommended. Every row is
`readsHostState` or mutates a subject's links, the mesh refusals say the handle has no sealed form
(`opcode_table.hpp:171-190`), and a mesh evaluator would need the shape's cells copied into its own
arena first, which is a shape image (13.4) and not an export. Exported cells would be the input to
that, if it were ever built.

### 13.8 Recommendation, per opcode

| opcode             | route                                                                        | needs                                                              |
| ------------------ | ---------------------------------------------------------------------------- | ------------------------------------------------------------------ |
| `ShapeHolds` 101   | export by value, re-minted witness                                           | C1, C2, C3, C4                                                     |
| `ShapeProject` 103 | the same                                                                     | the same                                                           |
| `ApplyPath` 100    | the same; path boxes and path witness                                        | the same, and C2 covers path steps                                 |
| `ApplyShape` 102   | the same                                                                     | the same; mutation group is already in the program, so nothing new |
| `ApplyLens` 104    | **keep refusing for now**; export with re-minted witness once C5 is approved | C3, C4, C5                                                         |

Core changes, each separately approvable, in order. Prices are in files touched and what changes for
a reader who does not use export.

- **C0. Close the silent gap (no opcode lifted).** Export registers every `d.vql.dim` box as a
  dimension operand and every `d.vql.nested` box as a reference, validates every shape and path in
  the arena as current and refuses a stale or late one by name, and a test that exports a session
  holding a shape and reads it back. About 60 lines in `program_export.cpp`, one new test, no format
  change. **First and independent**: it fixes a defect that exists without the opcodes.
- **C1. Handle operand by reference, option B.** The four emit sites bind the handle cell
  (`emitInput` in place of `emitInputConstant`); the four readers take the operand as the cell and
  delete the `Int64` form and its `birthOp` check; a table field names the handle operand, read by
  export, mesh seal and capture as `controlTarget` is. No format version: a program is not stored in
  the old shape. Price: roughly eight files, the readers' refusals for a number given where a cell
  is expected, and `opcode_tables_agree_test`'s four rows. This is the change that makes the opcode
  exportable by the same map as a jump.
- **C2. Lift the four rows' `exportRefusal`** and split capture's use of it
  (`held_closure.cpp:272-276`) so capture keeps refusing by name until a shape image exists. One
  table edit, one test edit (`vortex_control_target_test.cpp:337`,
  `opcode_tables_agree_test.cpp: 241`), one new row field or a local check in capture.
- **C3. Witness re-mint.** Export writes 0 after validating; a load step refreshes. Price: one
  function plus a decision on where a program is opened to run, and the doc fix at
  `arena_manifold.hpp:955`. If the owner prefers *drop*, the price is a reader change in four places
  instead, and a second meaning for W2.
- **C4. Tests.** Per opcode: export, reload into an overlay arena, run, compare with the unexported
  run; a stale shape refused; a shared nest exported once (count cells); a rule on a dimension that
  has no link yet. Headless, with the XDG redirect.
- **C5. Held closure export.** Lift the arena-wide scan for a closure whose body walks clean, and
  re-mint its box. Larger and needed only for `ApplyLens`; it also makes held closures exportable in
  general, which no one asked for yet. Do not bundle it with C1 to C3.
- **C6 (separate, optional). Reference cells for boxes**, with copy-out and promote taught to map
  `OpHandle`, and reclaim's box rewriting deleted. The xanadulogical end state; not needed for
  export.

### 13.9 Refused alternatives

- **Declare the `Int64` operand relocatable (option A) and leave the number.** Cheapest, no VM
  change, and refused for the reason §11 accepted B: an integer that names a cell is the thing the
  rule forbids, and a table that says "this integer is a reference" is the fifth list §9 warned of.
- **Relocate any `Int64` that looks like an arena number.** A guess; §9 already refused it.
- **Carry the witness unchanged.** Wrong in any arena whose floor is not the source's epoch.
- **Drop the witness on a persisted shape.** Two meanings of W2 in four readers, and it trusts any
  store that happens to carry shape cells. Kept as the fallback if re-mint's load step cannot find a
  home.
- **Export through `promote`.** It copies an `Int64` verbatim and walks by link, so the shape is
  unreachable from the opcode and the handle would be a dangling number. Fix promote's wing slots
  first, as its own card.
- **Write only the reachable cells, not the whole arena.** Better in the end (it also stops an
  unrelated stale shape blocking an export), but it is a rewrite of the writer, not a handle change.
- **A shape image for export.** `HeldClosureImage` is needed to move a closure between arenas under
  a mark. Export moves nothing between arenas; the cells are already there.
- **Lift the lens refusal with the shape rows.** Lenses need held-closure export (C5), which is a
  larger change with its own approval.
- **Make mesh runnable by sealing the shape.** Not asked, and the rows read host state.

### 13.10 Open questions for the owner

1. Is C0 wanted at once, as a defect fix that does not depend on anything else here?
1. Re-mint with a load step, or drop in the readers (13.3)? Re-mint needs a place where a program is
   opened to run.
1. Is a held closure exportable at all (C5), or should a lens stay unexportable on principle, a lens
   being a session value?
1. Convert the boxes to reference cells (C6) before or after export, given that copy-out refuses
   `OpHandle`?

### 13.11 Built: C0, the Int64 boxes (2026-12-03, branch `c0boxes`)

The finding of 13.3 was made by reading. It is now shown by running, and closed.

- **The test first.** `tests/xuzz/vortex_export_boxes_test.cpp` mints two shapes (one nesting the
  other through a shared handle) and a path, exports, saves, reloads and reads the boxes back.
  Against the unfixed export all four tests failed. The reloaded `d.vql.dim` boxes of cells 65, 87
  and 95 each "name no cell", and the `d.vql.nested` box names a cell that is not a shape handle:
  the boxes went out holding arena numbers. The export did not refuse; it wrote the wrong cells.
- **The fix.** `program_export.cpp`: `collectBoxes` finds every declared box by the text of its edge
  dimension, so a box another core wrote is found too. A `d.vql.dim` box becomes a dimension
  operand, which also puts the dimension in the exported axes; a `d.vql.nested` box naming a handle
  becomes a reference to it, so a shared handle is written once. A box naming no cell, or a
  dimension cell whose text is not its owner's, is refused by name before anything is written. Path
  steps and view rules write their dimension edge on `d.vql.dim`, so one entry covers shape rules,
  path steps and view rules.
- **Refusals, arena-wide.** `refuseUntrustedShapes` runs `staleShapeReason` and `hasLateRule` on
  every shape handle and `stalePathReason` on every path, and refuses "export refuses a stale
  shape", "a late shape" and "a stale path" by name. One dead handle in a session blocks an
  unrelated export, the price 13.3 named.
- **Where the declaration lives, for C6 to delete.** The `BoxEdge` table (`boxEdges`) and
  `collectBoxes` in `program_export.cpp`. It is the only list of box kinds in export; the edge names
  come from `view_cells.hpp` and `shape_cells.hpp`, not copied. C6 turns the boxes into reference
  cells, which the existing reference map relocates, and deletes the table, the scan and the
  box-naming refusals. `refuseUntrustedShapes` outlives C6 only until C3.
- **Not done, on purpose.** The witness boxes (`d.vql.epoch`) are exported as they are and a loaded
  shape is not yet current (C3). Dynamic view handles keep their source and view boxes, which this
  step does not relocate: they are not in the card. No opcode, no link-semantics change, no format
  change.

## 14. Built: one relocation map for the two persistence roads (2026-12-03, branch `promotefix`)

**The bug.** `VortexHost::promoteAndAttachToStore`, which the zigzag VQL palette calls to persist a
compiled program, did not persist a runnable program. The first report said `promote` writes no
operand wing at all. The tests (`tests/xuzz/promote_program_test.cpp`) show a narrower and worse
fact. Each wing slot (`+d.grab` inputs, `-d.grab` outputs) is linked, so promote minted it, but a
slot is an Int64 that names its operand by arena cell number. Promote copied the number verbatim, so
the persisted slot held a number with `ephemeralBit` set, and the operand cell it named is reachable
by no link, so promote never minted it either. After save and load the program had the right opcodes
and operand counts and every operand pointed at nothing.

- **Evidence, before the fix.** Four VQL programs, compiled by a host bound to the slice's manifold
  as the palette does, persisted, saved, loaded into a fresh store and run from the attach link. A
  dimension program (`##/+d.created%"Compiled"`) and a control-flow program (`for ... where ...`)
  ran with `IteratorNext input is not an iterator`; a constant program (`return %"hello"`) with
  `EndMutationGroup token is not the current activation's top group`; an arithmetic program
  (`def pure ... 1 + 2`) with `IteratorNext input is not an iterator`. Each produced no result where
  the unpersisted run produced one. Lost: the operand cells (constants, targets, results), the wing
  slots' numbers (raw arena numbers survived), control-target opcode cells, and dimension operands.
  A reference cell (`OpHandle`) is a separate failure: promote refuses any ephemeral one without the
  `d.mesh.relocation` marker, and `makeReference` writes none, so a `JumpIndirect` could not be
  promoted at all (the stopgap refusal of section 12).
- **The fix.** One road, as the owner asked: `collectProgramRelocations`
  (`vortex/program_export.{hpp,cpp}`) is the walk that used to sit inside `exportProgram`, now
  returning what each wing slot, dimension operand, descriptor record and reference cell names, with
  every by-name refusal it already made. `exportProgram` reads it; `promoteAndAttachToStore` reads
  the same result, hands the named cells to `promote` as extra roots so they are minted, and after
  promote rewrites each slot to the persisted number of what it names. Refused alternative: routing
  through `exportProgram` itself. It writes a whole standalone arena as new cells and refuses a
  base-backed arena, while the palette's arena is a copy-on-write view over the document; making it
  attach would rebuild promote's base mapping beside promote. Refused alternative: teaching
  `ArenaManifold::promote` about wings. It would carry Vortex's operand layout into the zigzag
  layer.
- **One parameter.** `PromotionBudget::relocatedHandles` lets a caller vouch that named ephemeral
  reference cells are to be relocated like marked ones. It is how the `JumpIndirect` holder gets
  through; it changes no link semantics.
- **Deleted.** The `JumpIndirect` refusal and its frontier walk in `promoteAndAttachToStore`, and
  the walk's duplicate copy inside `exportProgram`. `JumpIndirectTest` promotes, saves, loads and
  runs one; a number standing as the operand is refused by name and writes nothing.
- **Raw Int64 references that remain.** The wing slots themselves, the dimension operands and the
  descriptor `referenceCells` are Int64s relocated through the map. This is the one existing
  mechanism, not a new one; cards C1 and C6 (handle operands and boxes becoming reference cells)
  retire it, and the map is the single place to change. A computed `CellOfInt` and similar operands
  are still refused by name.
- **Not touched.** No opcode, no format version, no A-class refusal, no `ArenaManifold` link
  semantics.

## 15. Built: the run pair takes cells (2026-12-03, branch `runcallref`)

The owner approved converting VAgent's `RunCall` and `RunResume` from Int64 cell numbers to cells,
"the xanadulogical way". Paths are under `apps/common/xanadu/` unless they say otherwise.

- **The operand map.** `RunCall` has four inputs and `RunResume` two. Before: the head box
  (`RunCall` 0, `RunResume` 0) was an Int64 cell holding a head or module-symbol number; the fail
  target (`RunCall` 2, `RunResume` 1) an Int64 cell holding an opcode number; the args rank
  (`RunCall` 3) an Int64 cell holding a cell number; the entry dimension (`RunCall` 1) an Int64 cell
  holding `d.entry`'s number. Writers: `vagent/compiler.cpp` `emitRunDynamic` and `emitMemberCall`
  (each through the `reference()` helper); readers: the two cases in `vortex/vortex_vm.cpp`, by
  `toInt`.
- **Converted.** The fail target, the args rank and a member call's module symbol are bound as the
  cell itself, as option B binds a Jump target: nothing is written at run time. A head chosen at run
  time is the Code value's number, which the compiler now turns into a reference with the existing
  `CellOfInt` (a fresh temp whose cell-reference is the head) before `RunCall`; the VM reads head
  operands through `resolveCell` and so never reads a number. No new opcode: `CellOfInt` was already
  there. Its row stays without `vagentValidates`, because `vortex_cell_int_test` pins vagent's
  refusal of it by ordinal (a constant number would let a vagent graph read any cell by number), so
  the meta verb `validate` now refuses a fragment body that holds a dynamic `run` ("absent from the
  arity table"). Running such a body is unaffected. Whether `validate` should accept a `CellOfInt`
  whose operand is computed is the owner's call.
- **Not converted: the dimension.** `RunCall`'s entry dimension stays a cell whose Int64 is
  `d.entry`'s number, as `Link`'s dimension does. A dimension is re-found by name at genesis and
  persisted by name at export, so binding the dimension cell directly would strand the wing slot on
  a stale number. It is read as a number, named by the table, and is the one integer left.
- **One table.** `OpcodeInfo` gained `headOperand` (RunCall 0, RunResume 0) and `dimensionOperand`.
  `controlTarget` now also describes the fail target of both (`transfers` true: the opcode goes
  there when the run is refused). Every consumer of the control-target field (the VM's pipeline
  skip, export's walk, the mesh seal, the VPL and vagent validators, held-closure capture) now sees
  the two fail targets with no list of its own. Export's hand-written dimension-operand list
  (`Link`, `New`, `Break`, `RankBegin`, `ProbeLink`) was moved into `dimensionOperand`, so `RunCall`
  joins it without a second list. The VPL mask opcodes' dimension pairs are still named in
  `program_export.cpp`.
- **Genesis.** No genesis code named these slots: the old operand cells were ordinary ref-records
  (`+d.refs`), re-kinded by P16 and written back by rule (e). They are gone, and the wing slots that
  replace them are the ordinary ref-records every other bound operand already has, so (e) and reify
  handle them unchanged. The Code literal's `run`-role name-record still rewrites the Code value's
  Int64 head, which `CellOfInt` reads at run time. The dead `MetaRuntime::runBox`, which read a head
  box as an Int64, is deleted.
- **Export.** Fail targets, head cells and args ranks relocate through the operand wing. The walk
  now follows a `RunCall` into its callee's entry instruction (through the module symbol's
  `+d.values` when the operand is a symbol), so the body is validated and relocated; before, a
  callee body was exported with its operands unrelocated. Refusals lifted: none existed to lift, but
  an exported run pair used to write the dimension and the fail target as stale numbers without a
  word. Refusals kept, each by name: a fail target that is not an opcode cell ("its control target
  is a computed value, not an opcode cell"); a `RunCall` whose head is chosen at run time ("its head
  is chosen at run time, not a head fixed at mint"), because the Code value that carries it is a
  number export cannot relocate; a live return frame; a live choice point.
- **Promotion.** Untouched. If promote is routed through `exportProgram`, a dynamic `run` will be
  refused by the rule above until Code values are references.
- **Format.** No on-disk shape changed: the operands are ordinary cells and `SetValue` kinds.
  `opsSegmentFormatVersion` stays 3, and no fixture is regenerated.
- **Still Int64.** The Code value itself (a head number in a VAgent local) and the entry dimension.
  Making Code values references is VAgent's value model and is for the owner.

## 16. Built: C1 and C6, handles and boxes as reference cells (2026-12-03, branch `handlerefs`)

- **C1.** `ApplyPath`, `ShapeHolds`, `ApplyShape` and `ShapeProject` take their handle as the handle
  cell itself. A new `OpcodeInfo::handleOperand` field names the operand (index 1 on all four);
  `VortexVM::handleCellOf` reads it, and the `Int64` form and `ShapeHolds`' `birthOp` check are
  deleted. A scalar holding a handle's number is now refused as "not a shape handle". The std:shape
  wrappers turn their numeric parameter into a reference with `CellOfInt` (one more cycle, so
  `holdsPrologue` is 3). Export refuses a handle that is computed by the program, by name.
- **C6.** The boxes that held cell numbers are `OpHandle` reference cells
  (`ArenaManifold::makeReference`, `handleTarget`): `d.vql.dim` on shape rules and path steps, and
  `d.vql.nested`. A reference cell and not a link, because a link evicts the cell's one neighbour a
  side.
- **Deleted.** C0's declaration (`BoxNames`, `BoxEdge`, `boxEdges`, `collectBoxes`), reclaim's shape
  and path box rewriting, `rewriteSharedShape`, `rewriteDimensionEdge`, `ruleDimensionBoxes`,
  `stepDimensionBoxes`, and `settle`'s `SharedToCarry` block and its depth parameter.
- **Taught.** `reclaim` follows and renumbers `OpHandle` targets (and refuses `LinkedFromOlderCell`
  when a reference below the floor names a cell that would move); `copy_out` carries them and no
  longer refuses `OpHandle`, still refusing `ExternRef`, `ForeignOpHandle` and a reference naming no
  cell; export and `promoteAndAttachToStore` take every reference cell from the one map
  (`referenceHolders`, `dimensionHolders`), refusing one that names no cell.
- **Format.** `opsSegmentFormatVersion` 3 to 4, version 3 refused by name, fixtures regenerated. The
  operations of the checked-in fixtures are otherwise identical.
- **Not built, needs approval.** Dynamic view handles' own source and view boxes (`numberIn` in
  `vql/view_cells.cpp`, the wrap and resolve routines in `vql/compile_view_steps.cpp`) stay `Int64`,
  with their hand-written rewrite in `reclaim.cpp` and `execution.cpp`. They are made *at run time*
  from an `IntOfCell` result and read back with `CellOfInt`; no opcode makes a reference cell from a
  cell reference or reads one back into a reference slot. It would need one: `MakeReference` (cell
  reference in, reference cell out) with `VqlBoxScalar`'s or `CellOfInt`'s reading of it extended,
  which is a new opcode and so is not built here. The A-class `exportRefusal` rows stay (C2).

## 17. Built: C2, the four handle rows export (2026-12-03, branch `c2lift`)

- **Lifted.** `ApplyPath`, `ShapeHolds`, `ApplyShape` and `ShapeProject` no longer carry an
  `exportRefusal`. What made them unexportable was the handle: a number naming a cell and boxes
  naming cells by number. C1 made the handle the cell itself and C6 made the boxes reference cells,
  and export writes the whole arena and relocates every reference through the one map, so the shape
  or path travels with the program. `exportProgram` and `promoteAndAttachToStore` both take the four
  rows.
- **Split, not deleted.** The refusal text did double duty: `fillOp` in `held_closure.cpp` read the
  same field to refuse a held closure whose body applies a handle. A closure image copies only the
  cells its body reaches and has no image of a shape (C5's ground), so that refusal stays. It is a
  new table field, `OpcodeInfo::captureRefusal`, with its own text per row (`kCaptureApplyPath` and
  its three siblings, each beginning "cannot capture"), read only by capture. `exportRefusal` is now
  set for `ApplyLens` alone among these rows.
- **Still refused, by name.** A handle the program computes (a `CellOfInt` output standing as the
  handle) is refused by `collectProgramRelocations` as "its handle is computed by the program": it
  names a cell only in the session that ran it. Capture of any of the four stays refused.
  `ApplyLens` stays refused (C5).
- **Tests.** `handle_export_run_test.cpp`, for each opcode over a plain, a nested and a path-step
  shape (`ShapeProject` takes masks, so it has no path-step case). `ApplyPath` is exported, saved,
  loaded and run, and its results and the subject's links equal the run where it was built; the
  shape opcodes are refused by name when run (gap 1 below), and the four are refused by name after
  `promoteAndAttachToStore` (gap 2). The computed handle is refused by name for each opcode.
  `held_closure_test.cpp` pins the capture refusal for all four; the table tests now say exportable
  and not capturable.
- **What does not yet run after a reload, found by those tests (not built, needs approval).** Both
  are pinned as refusals by name, so closing either turns an assertion into an equality.
  1. **Export of a shape: the epoch witness (C3's ground).** A shape made by a query carries the
     release epoch of the session that made it (the query's own mark and release moves it off 0),
     export copies it, and a reloaded arena is epoch 0, so the opcode refuses the handle as
     "released and its number reused". Export now succeeds and the reloaded program refuses when
     run, by name. This is the witness re-mint of §13.8 C3; it was not built here. Paths made
     directly (`mintPath` with no release before it) carry 0 and run.
  1. **Promote does not carry the `d.vql.*` dimensions onto the core's rank.** The opcodes find
     their dimensions with `VortexCore::findDimension` (a walk of the `d.dims` rank, which promote
     does not rebuild), so a promoted program reloaded into a fresh core refuses all four as "no
     shape (or path) was ever made here". `promoteAndAttachToStore` itself succeeds and the handle
     cells and boxes relocate (C6's test reads them), so the persisted data is whole; the loader
     side does not find the names. Export writes the whole arena, `d.dims` rank included, and does
     not have this gap.
- **No format version changes.**

## 18. Built: C3, the freshness witness lives in the arena (2026-12-03, branch `c2lift`)

- **The ruling.** Options 0 and 1 together. There is no load hook: a cell of the saved store (the
  base) is fresh by definition, because `release()` cannot truncate it and its number is never
  reused. The witness is lifted out of the four places that each compared an epoch by hand into one
  arena facility, so there is no second mechanism.
- **The facility** (`ArenaManifold`, next to `epochOfCell`): `mintWitness(named)` makes the scalar
  box a holder links beside the number it keeps; `refreshWitness(box, named)` takes it again for a
  cell a release re-minted (it chains); `witnessHolds(cell, recorded)` is the comparison for a
  holder that keeps the epoch in a table; `freshness(named, box)` is the one reader, answering
  `Fresh`, `NoCell`, `Unrecorded`, `NotANumber` or `Released`. A base cell answers `Fresh` whatever
  was recorded, with or without a box. A cell this arena made is `Fresh` only while its epoch is the
  recorded one, and one with no witness is refused (W2 stands for arena cells).
- **The header/code disagreement.** The header said a base cell answers epoch 0; the code answered
  the arena's `floor`, which is nonzero after an assignment. `epochOfCell` now answers 0 for any
  non-ephemeral cell, as documented, and `floor` applies only to arena cells born before the first
  release run.
- **Migrated, and deleted.** Shape (`staleShapeReason`, `recordShapeWitness`,
  `refreshShapeWitnesses`), path (`stalePathReason`, `mintPath`, `refreshPathWitnesses`), dynamic
  view handle (`staleHandleReason`, `recordViewWitnesses`, `refreshViewWitnesses`), held closure
  (`heldClosureIsCurrent`, assembly) and the VQL engine's session tables (`shapeEpochs_`,
  `heldEpochs_`, the host roots of reclaim) all call the arena. The hand-written epoch comparisons
  and the per-site "record `epochOfCell` into a scalar" code are gone. The `d.vql.epoch` and
  `d.vortex.held` boxes remain as data (a program is cells and travels through export), but nothing
  but the arena reads them.
- **Not moved: the in-graph view check.** `compile_view_steps.cpp` compares `EpochOfCell` with the
  recorded box inside a Vortex routine for a dynamic view handle. Moving that onto the arena rule
  needs an opcode that answers freshness, a new opcode, which this ruling does not cover. A reloaded
  dynamic view handle therefore still refuses there; the four opcodes of C2 do not use it.
- **Tests.** `handle_export_run_test.cpp`: each of the four opcodes over a plain, a nested and (not
  for `ShapeProject`) a path-step shape, exported, saved, reloaded and run, equal to the run where
  it was built (the pinned refusal is now an equality). The same file proves the stale refusal still
  fires for a handle whose number was released and reused, in the arena that made it.
  `arena_release_epoch_test.cpp`: a base cell is epoch 0 and fresh whatever was recorded, an arena
  cell is fresh only while its epoch holds, and a genuinely released and reused number answers
  `Released`. The existing stale tests of shapes, paths and held closures pass through the new
  reader unchanged. The promote refusals of section 17 (gap 2) are untouched.
- **No format version changes.**

## 19. Built: C4, a round trip for every row of the table (2026-12-04, branch `c4roundtrip`)

`tests/xuzz/opcode_roundtrip_test.cpp` makes the "exportable" claim of the opcode table checkable
row by row. It keeps no opcode list: it iterates `opcodeCount` and `opcodeInfo`, and a row with no
minimal program is a failure by name, so a new opcode cannot slip through. Each program is run where
it was built, then persisted by each of the two roads (`exportProgram`, and
`promoteAndAttachToStore`), saved, loaded into a fresh arena and run again. What each run left
behind is compared as text: the verdict, each instruction reached with the cells its outputs hold, a
traversal's rank, the links of the plain cells it read and the VM's bindings. Cell numbers and clock
readings that differ between arenas for good reason are rendered by what they name, or only as
present (`Norm`). A row whose `exportRefusal` is set (only `ApplyLens`) is built and must be refused
at export, and at promote, by the text the row carries.

**Coverage.** 108 rows, 108 programs. 107 rows are exportable and 1 refuses.

| road                          | equal to the live run | pinned (found not equal) |
| ----------------------------- | --------------------- | ------------------------ |
| `exportProgram`               | 101                   | 6                        |
| `promoteAndAttachToStore`     | 94                    | 13                       |
| refused by the row's own text | 1 (`ApplyLens`)       | none                     |

Seven rows run live as a refusal and not as a success, so their equality is the equality of the
refusal and not of an answer: `MatchContract`, `RequireContract` (a contract descriptor is made by
the VQL compiler), `PinHistorical` (needs an attached historical space), `GroupBegin`, `GroupNext`
(need a variadic frame port), `ApplyLens` and `Cut` (a program whose last step is the failure it
tests). `VqlFieldProbe` runs but its probe needs a contract coordinator and returns nothing here.
Building real programs for those is the open part of C4. `RelationNext` registers its provider on
every machine that runs it, as the embedding does, because a provider is host state and is not part
of a program.

**Gaps, pinned by name and not fixed.** Each pin names the row, the road and the text observed
instead of equality; a fix turns it into a failure that says to remove it.

1. **A constant Int64 naming a cell, refused at export by name though the row says exportable**:
   `CellOfInt` and `EpochOfCell` ("operand is a constant Int64 cell number that export cannot
   relocate"). Both roads refuse. Loud and honest, but the table's `exportable()` is not the whole
   truth for these two: the refusal depends on the operand and is not a row field.
1. **A number naming a cell, exported unrelocated, answers differently and says nothing**, found by
   running (not by reading):
   - `Find` and `FieldSet` take the term's cell number as an Int64 operand. Live they find the
     member (`seen`, `true`); after either road's reload they answer `false`.
   - `Linked` takes its dimension (operand 1, and the filter dimension at 4) as an Int64. It is not
     in the table's `dimensionOperand`, so it is not relocated: the reloaded traversal yields an
     empty rank where the live one yields the member.
   - `ProjectTopology`'s edge dimensions are Int64 operands in the same way, and the reloaded run is
     refused ("edge operand does not name a dimension"), loudly but at run time and not at export.
1. **Promote does not carry what export does** (section 17's gap 2, now measured): the four handle
   opcodes find no shape or path after a promoted reload, and the closure trio (`CreateClosure`,
   `CheckClosureCall`, `ApplyClosure`) is refused at run with "closure descriptor contains an
   unknown record role", so the closure descriptor's records do not survive promotion. This one is
   new.

**Pinned expected refusals that are not defects.** A `RunCall` whose head is chosen at run time is
refused at export and at promote by name (section 15), tested separately. Capture of any handle
opcode in a held closure, and `ApplyLens`, stay refused until C5.

**What the first run of the test taught about observing.** The live arena makes a scalar without its
spooled text, so `textOf` differs from a loaded store's for the same cell, and an opcode kind is
decodable from any Int64, so a program's instructions are told from its data only by the table's
`controlTarget`, not by decoding.

No production code changed.

## 20. Built: C5, held closures export (2026-12-04, branch `c5held`)

- **What was lifted.** `ApplyLens` loses its `exportRefusal` (`kExportApplyLens` is deleted), so no
  row of the table refuses export any more. The arena-wide scan in `collectProgramRelocations` that
  threw for any cell linked on `d.vortex.held` is replaced by the one check that was ever true of
  it: a held closure that is **stale** (`heldClosureStaleReason`, which asks the arena's
  `freshness()`) is refused by name, "export refuses a stale held closure". Section 13.4 said the
  provenance reason did not hold, and it did not: a held closure is an ordinary closure value (its
  descriptor, frame and body are claimed runtime objects, which export already walks and relocates)
  plus a witness box and, for a lens, a record on `d.vortex.lens` whose put root is a second held
  closure. All of it is cells of the arena, so export writes it with the rest.
- **No re-mint.** C3's ruling made it unnecessary: the box records an epoch, and a loaded arena's
  cells are base cells, which are fresh by definition whatever the box says. Nothing is written at
  export and nothing is refreshed on load. The box and the two dimensions travel as data.
- **The closure promote fix.** Section 19 found that a promoted reload refused `CreateClosure`,
  `CheckClosureCall` and `ApplyClosure` with "closure descriptor contains an unknown record role".
  The mechanism is in `ArenaManifold::promote`, not in closures: a descriptor, value or bindings
  record is a cell whose **text is its role** (`count.min-formals`) and whose **value is its
  payload**, and promote minted every `Int64`, `Double` and `Bool` cell with `makeScalarCell`, which
  spools the value's own rendering and so replaces the role with `1`. The reader then found no role.
  Export copies the operations, so it never lost it. A scalar whose text is not its own rendering
  (and whose content is one span) is now minted as text and given its value in a second pass
  (`setValue`, one fold of the store for all such cells). A plain scalar, which has no text in the
  arena, takes the old path. This is not text inference: the value is set from the arena's bits, as
  before.
- **What stays refused, by name.** Capture of `ApplyPath`, `ShapeHolds`, `ApplyShape` and
  `ShapeProject` in a held closure's body (`captureRefusal`): a closure image copies only the cells
  its body reaches and has no image of a shape, which is a card of its own (13.4), so those four
  rows were not lifted for capture. A closure captured by a held closure stays refused. Out of scope
  and still pinned in section 19's test: `Find` and `FieldSet`, `Linked`, `ProjectTopology`,
  `CellOfInt` and `EpochOfCell`, and the four shape opcodes after a promoted reload (the `d.dims`
  rank).
- **Found, and pinned, not built: a lens after a promoted reload.** `lensOf` finds `d.vortex.lens`
  by name on the `d.dims` rank, which `promote` does not rebuild (the gap of section 17, gap 2, for
  the four shape opcodes). A promoted held closure runs, because `ApplyClosure` only asks the held
  dimension for a staleness check and a missing one reads as "not held"; a promoted lens refuses "it
  carries no lens record". Teaching promote to put the dimensions it carries on the rank is one
  change in `promote` that closes this and the four shape opcodes together, and it is a core change
  outside C5, so it awaits approval.
- **Tests.** `opcode_roundtrip_test.cpp`: the `ApplyLens` row runs a real held lens and equals the
  live run on the export road; a new test does the same for `ApplyClosure` over a held closure and
  for a lens with a put callback, and checks the held closure on the promote road too. The three
  closure pins are deleted: the trio is an equality on the promote road. `ApplyLens` on the promote
  road is a new pin, with the shape opcodes'. The "refused row" test no longer needs a refused row
  to exist. `held_closure_test.cpp`: export writes a held closure and refuses a stale one by name.
  `vql_apply_lens_test.cpp`: the row is exportable.
- **No format version changes.** A promoted store now holds record cells with their role text, which
  the readers always expected; no layout moved.

## 21. Built: promote carries the dimensions (2026-12-04, branch `promotedims`)

- **The gap.** Sections 17 and 20 found that a promoted program reloaded into a fresh core refused
  `ApplyPath`, `ShapeHolds`, `ApplyShape` and `ShapeProject` ("no shape/path was ever made here")
  and `ApplyLens` ("it carries no lens record"). The opcodes find their dimensions by name on the
  `d.dims` rank (`VortexCore::findDimension`, `lensOf`), and the rank of a promoted store did not
  have them.
- **Why the existing filing was not enough.** `ArenaManifold::promote` already filed, at the
  destination's rank tail, each minted dimension that a written link runs along. A dimension the
  opcodes look up by name but that no link of the answer runs along (the path's `d.vql.clamp`, a
  shape's epoch dimension in a plain program) was never minted. The set of dimensions an opcode
  finds at run time is not a property of the cells' links, so the walk cannot know it.
- **The layer.** Two layers each know half. `promote` knows what a rank is for the destination (it
  files, and now re-finds by name), and the host knows which dimensions the session minted: its
  arena's own `d.dims` rank, which is the same rank export writes whole. So the host reads its
  arena's rank and hands the ephemeral dimensions to `promote` as a new budget field,
  `PromotionBudget::carriedDimensions`; `promote` mints each as a cell of the answer, files it on
  the destination's rank, and does not copy the arena's own `d.dims` chain edges (the destination's
  tail is where it goes). A dimension is a cell on a rank, not a side table; nothing new is stored.
- **No duplicate.** Before minting, `promote` looks each carried or link-used ephemeral dimension up
  by text on the destination's rank as of `parent` and, when found, maps the arena's cell to that
  cell, mints nothing and files nothing, as genesis re-finds a base dimension. Two sessions built
  over the store before either promoted therefore leave one cell per name on the rank. Such a
  dimension does not appear in `Promoted::cells`, which lists only what was minted. The cost is one
  fold of the store at `parent`, taken only when a dimension is carried.
- **Tests.** `opcode_roundtrip_test.cpp`: the five pins on the promote road are deleted and each row
  is an equality with the live run. `handle_export_run_test.cpp`: the promoted reload of the four
  opcodes over every form equals the live run (it asserted the refusal before), and a new test
  promotes one program twice into one store and requires every name on the rank once.
- **Still pinned elsewhere.** whatever section 22 leaves pinned in the round-trip test is unchanged.
  No format version changes.

## 22. Built: tablefix, Linked's dimensions and the two cell-number rows (2026-12-04, branch `tablefix`)

Three small changes the owner approved on 2026-12-04, all following from the findings of section 19.
(Section 21 is taken by another branch; renumber on merge if the next free number differs.)

- **Linked relocates its dimensions.** `dimensionOperand` named one operand, so the field became
  `dimensionOperands`, a bounded list of at most two. `Linked` names `{1, 4}`: the dimension it
  walks and the filter dimension. The filter is optional (the instruction carries six operands only
  when it filters), which the table already says: a slot at or past `in.fixed` is skipped when
  absent, and a slot inside it is required. `collectProgramRelocations` reads the list, so export
  and promote both relocate them. Live found one member, the reload none and no error: both pins on
  the round-trip test became equalities.
- **`CellOfInt` and `EpochOfCell` say what export does.** Their rows said exportable and export
  refused by name. Finding: the refusal is for a *constant* Int64 operand only. A number computed by
  an instruction of the same program exports and runs the same after a reload (the number is made
  where it runs). A bare `exportRefusal` would have refused the whole row, which is false, so the
  row now has two fields: `exportRefusal`, the exact text, and `computedOperand`, the operand that
  must be computed. `exportable()` is false only for a refusal with no `computedOperand`. The
  hand-written refusal text in `program_export.cpp` is gone; the walk reads the row's text. A held
  closure still refuses on `exportable()`, so a body holding a `CellOfInt` is captured as before.
- **vagent `validate` accepts a computed `CellOfInt`.** The meta verb refused the opcode by ordinal,
  so a fragment body with `run(c, ..)` over a Code value (which lowers to a `CellOfInt`) could never
  validate. The row is now `vagentValidates` and `computedOperand` makes validate refuse an
  instruction whose operand is not an output of an op in the fragment. A constant stays refused, by
  name, because a constant number would let a vagent graph read any cell by number. `IntOfCell` and
  `EpochOfCell` stay out of the arity table.
- **Tests.** `opcode_roundtrip_test.cpp`: the `CellOfInt`/`EpochOfCell` pins are gone; the two rows
  are held to their row's exact text on both roads, and a new test exports and runs the same
  conversion over a computed number. `vortex_cell_int_test.cpp`: the constant stays refused; a
  dynamic `run` body validates and its constant twin does not.
- **Left pinned, out of scope.** `Find`, `FieldSet` and `ProjectTopology` (operand-slot stage 2).
  `Linked`'s table row says exactly four operands while the compiler emits six with a filter; the VM
  and export accept both, and the row was not changed here.
- **No format change.**

## 23. Built: dynamic view handles are reference cells (2026-12-04, branch `viewrefs`)

Finishes the last parts of sections 16 (C1/C6) and 18 (C3): the dynamic view handle's own boxes and
its in-graph freshness check.

- **Three opcodes, appended** (ordinals 106 to 108, so no persisted opcode integer moves and no
  format version changes). `MakeReference` (106): one cell in, a new reference cell
  (`ArenaManifold::makeReference`, an `OpHandle`) out, published as a reference slot.
  `CellOfReference` (107): one cell naming a reference cell in, the cell it names out as a reference
  slot (the VM's absent reference when that cell was released, as `CellOfInt` answers an unknown
  number; a cell that is not a reference cell is refused by name). `FreshnessOfCell` (108): a cell
  and an optional witness box in, the arena's `freshness()` outcome out as its own name text
  (`Fresh`, `NoCell`, `Unrecorded`, `NotANumber`, `Released`; `ArenaManifold::toString`). An absent
  cell answers `NoCell` and an absent box `Unrecorded`, answers and not faults, so a routine can
  refuse by the outcome's name.
- **Why three and not an extension.** Extending `CellOfInt` to read a reference cell would make an
  "Int64 to cell" opcode answer for something that is not an Int64, and its `computedOperand` rule
  would have to say which operand kind it applies to. A reference cell is a cell, so a separate
  reading opcode has no number rule to carry. `FreshnessOfCell` returns text because a number would
  be a second encoding of an enumeration the arena already names.
- **Table rows.** All three: `readsHostState` (they read or mint host state, so never memoized or
  run as a condition), mesh refused (a reference is a cell of the evaluating arena), raw stdlib
  calls refused, exportable (no `exportRefusal`), no `captureRefusal`, not in vagent's `validate`
  table. `MakeReference` and `CellOfReference` set `publishesReference`.
- **The security rule.** `MakeReference` never reads a number. Its operand is resolved as a cell
  (the cell the slot is, or the cell a reference slot names), so a scalar holding a live cell's
  number yields a reference to the scalar itself, never to the cell the number names. `CellOfInt`
  stays the only road from a number to a cell, with its `computedOperand` rule. So `MakeReference`
  needs no `computedOperand`: a constant operand is the program's own cell, which export relocates
  as any operand. `CellOfReference` refuses an Int64 operand as "not a reference cell". Tests pin
  both.
- **The view routines.** The wrap routine makes the source and view boxes with `MakeReference`; the
  resolve routine reads them with `CellOfReference`, then asks `FreshnessOfCell` of each end with
  the witness chain it links from the handle, and refuses by outcome name (the same texts as
  before). The hand-written `Add`/`Sub` Int64 check of a witness and the per-end `EpochOfCell`
  comparison are gone; the witness boxes themselves are still the scalar boxes `mintWitness` makes.
  The compiler mints a constant handle's boxes with `makeReference`, and a handle made at run time
  wraps the program's own view cell (`CopyCellRefs`) instead of a constant number.
- **Deleted, and why each is dead.** `handleParts` and `HandleParts` (read two Int64 boxes; the
  boxes are references now, replaced by `viewEndsOf`, which reads `handleTarget` and carries no box
  cells); `staleHandleReason` (host judgement of a handle's boxes: the compile-time call in
  `compile_steps` only duplicated the graph's refusal of the same handle, and reclaim now asks the
  arena rule directly through `viewHandleIsFresh`); `numberIn`; the Int64 view boxes; the
  hand-written box rewrite in `reclaim.cpp` (the arena's own move renumbers references) and in
  `execution.cpp`'s `settle` (the carry-the-view block and the `ViewToCarry` table, the same shape
  as C6's `SharedToCarry`: `CopyOut` carries a reference cell). `refreshViewWitnesses` stays: a
  moved cell has a new epoch, and a witness is data the holder keeps.
- **Tests.** `view_handle_refs_test.cpp`: a constant number is not turned into a reference to its
  cell; a number is not a reference cell; the freshness outcomes by name; a dynamic view stepped at
  run time is exported, saved, loaded and run, and promoted, saved, loaded and run, equal to the
  live run. `opcode_roundtrip_test.cpp`: a minimal program per new row. The view tests that forged
  or repointed Int64 boxes now repoint reference cells, and a handle whose boxes are numbers is
  refused by name.
- **STOP, found by this card (not built, needs approval).** A dimension step through a view
  (`##{ d.1 <=> d.priority }/+d.1/value()`) is refused at export and at promote: "structural
  dimension operand of RankBegin is not relocatable". The fold chooses the physical dimension at run
  time (`DimByName` output feeding the walk's `RankBegin`), and export requires a `RankBegin`
  dimension operand to be a constant it can relocate. Relocating a computed dimension operand is a
  change to `collectProgramRelocations` (a `computedOperand`-style rule for dimension operands, as
  `CellOfInt` has for numbers), so it is not built here. The handle machinery itself, the boxes, the
  resolve routine and the freshness check, exports, reloads and runs equal (a view stepped through
  `value()`); the walk is pinned as a refusal by name in
  `ViewHandleProgramTest.AViewWalkedAtRunTimeIsRefusedAtExportByName`, so closing it turns that into
  an equality. The export message now names the opcode.
- **Observed, not on this card.** A computed rule's candidate view is compared by the view cell's
  number against a constant the compiler wrote (`emitViewStep`); that number is session-bound and
  would be wrong after a reload. It needs the view compared as a cell (`SameCell`), a separate
  change.

## 24. Built: a held closure carries the shapes and paths its body applies (2026-12-04, branch `shapecapture`)

Lifts the capture half of section 17's split: `ApplyPath`, `ShapeHolds`, `ApplyShape` and
`ShapeProject` may stand in the body of a held closure.

- **The choice: by value.** Two options were weighed. By reference, the image would hold `OpHandle`
  reference cells to the live shape cells, which settle, reclaim, copy-out, export and promote
  already carry since C6. It fails on lifetime, the ground the image exists for: capture runs inside
  the program area and assembly after its release (section 11.12 of `vql-shape-dispatch-design.md`),
  so a shape the query minted is gone at assembly and a reference to it would dangle; a shape older
  than the program would survive, so the closure would behave differently by where the shape was
  made, and a reclaim that moved the shape would need a second walker over closures. By value, the
  image copies the shape or path with everything it owns, and assembly mints that copy. This is the
  same ruling as section 11.10's route (a) for computed rules, which are evaluated once where the
  shape is made and stored as a fresh scalar child (the value is copied, never the cell): a shape is
  a value, a closure that holds one holds its own copy, and editing, releasing or reclaiming the
  source cannot reach it. Route (b), re-entry per candidate, is not touched.
- **The image.** A fifth node kind, `HeldGraphNode`, is one cell of a handle's graph: content and
  value, its positive-direction links named by the dimension's text (the image holds no cell
  number), a reference cell's target as another node (a shared nested shape) or as a dimension name
  (a rule's or step's `d.vql.dim` box), and a `witnessed` flag. The handle operand of the four rows
  (`OpcodeInfo::handleOperand`) is discovered as `Role::Graph` when it carries a shape or path
  marker; the walk is closed over the shape and path dimensions (`ShapeDimensions`,
  `PathDimensions`, the one list) and any link on another dimension is refused by name as a position
  in a slice. A cell used as an operand and as a shape is refused as any role clash is. No new
  dimension names and no table of them: the dimensions are read from the core.
- **Freshness.** Capture asks the arena's `freshness()` of every marked or witnessed cell and
  refuses by name ("shape or path cell N is stale (Released)"), so a handle whose number was
  released and reused is never copied. The source's witness box is not copied: assembly mints the
  copy's own with `mintWitness` and links it on `d.vql.epoch`, so the copy is fresh in the epoch it
  was assembled in, a reclaim re-captures and re-assembles it with the closure, and an export or a
  promote makes it a base cell, fresh by definition (section 18). Dimensions the image names are
  found or minted before the assembly savepoint, as `d.vortex.held` is.
- **Lifted.** The four `captureRefusal` rows and their `kCapture*` texts are deleted.
  `held_closure.cpp` still reads the field, and no row sets it now; it stays as C2 made it, a place
  for a future row that exports but cannot be copied by value. A handle operand that carries a link
  and is neither a shape nor a path still refuses as any linked operand does.
- **Not lifted.** A closure captured by a held closure (nested closures) stays refused, as does a
  handle the program computes (`CellOfInt`), which export refuses by name already.
- **Tests.** `handle_export_run_test.cpp`: each opcode over a plain, a nested and (not
  `ShapeProject`) a path-step shape, in the body of a held closure, run live, exported and reloaded,
  and promoted and reloaded, equal to the bare run; a stale handle refuses capture by name.
  `held_closure_test.cpp`: a linked non-handle operand refuses; reclaim keeps a captured
  `ApplyShape` closure alive and applying after the shape it was written over is garbage. The three
  table tests say capturable.
- **Found, not built.** A VQL lambda cannot put these opcodes in a body today: a shape variable
  named inside `\($x) apply_shape($x, $s)` is a captured cell, and the compiler refuses it as "not a
  shape handle and not statically known" (a literal shape in the body is expanded statically and
  emits no opcode). So the opcodes reach a held closure through the VM (as the tests build them) and
  through any front end that binds the handle cell as the operand. Settle runs the same
  `captureClosure` and `assembleClosure` that reclaim and `holdClosure` do, which the tests cover,
  but no VQL query can exercise settle over one of these bodies until the compiler binds a captured
  handle as a constant operand; that is a compiler change, left for its own card.
- **No format version changes.** A held closure is ordinary cells and dimensions.

## 25. Built: viewdims, a computed dimension operand and the view compared as a cell (2026-12-08, branch `viewdims`)

Closes the two items section 23 reported: a dimension step through a dynamic view, and the computed
rule's view comparison.

- **The rule.** `collectProgramRelocations` now treats a dimension operand like the section 22 cell
  number operand. A dimension operand that an instruction of the same program computes (a view's
  fold picks the physical dimension with `DimByName` feeding `RankBegin`) is the producer's output,
  already in the program, so nothing is relocated and export accepts it. A constant keeps its
  handling: relocated by the dimension it names, and a number that names none is refused by name
  ("structural dimension operand of X is not relocatable"). The check waits for the end of the walk,
  when every output is known, as the number rows do. There is one rule and one list: the
  `dimensionOperands` field of the opcode table, whose comment now says what computed means there;
  no second table. Promote shares the map, so it follows.
- **The run-time path after reload.** The view wrap routine runs only on a dimension step, so
  `ViewHandleProgramTest.AViewWalkedAtRunTimeRunsAsBuiltAfterExportAndPromote` is its first run
  after a reload: it makes the handles of the reached cells, and the export-reload-run and
  promote-reload-run results equal the live run.
- **emitViewStep compares by cell.** A computed rule's candidate view was matched by
  `IntOfCell(view)` against a constant number the compiler wrote, which names another cell once
  loaded. The candidate is now a reference to the program's own view cell (`CopyCellRefs`, which
  export and promote relocate like any operand) compared with the step's view by `SameCell`. The
  resolve routine's `IntOfCell` and its `resolveNumber` slot had no other reader and are deleted.
- **Evidence.** The test `AComputedRuleFindsItsViewAfterAReload` was written first. Before the fix,
  live run `Alice`; after export and reload, and after promote and reload,
  `refused: VQL computed dimension 'd.top' of a dynamic view handle this session cannot resolve is not compiled to Vortex`
  (the stale number matched no candidate). After the fix all three agree on `Alice`.
- **Tests.** `view_handle_refs_test.cpp`: the walk and the computed rule are each run live,
  exported, reloaded and promoted, reloaded; a constant dimension operand naming no dimension is
  still refused. The former refusal pin is replaced by the equality. No format change, no fixture
  regeneration.

## 26. Built: a VQL lambda names a shape, a path or a lens variable (2026-12-08, branch `vqlcapture`)

Closes the gap section 24 reported: the VM could hold a closure whose body applies a shape or a
path, and no VQL source could write one. The owner approved the fix ("VQL should be fixed to reach
the opcodes").

- **The cause.** `compileClosureLambda` turned every free name of the body into a capture stream, so
  inside the frame `$s` was a run-time slot. The slot carries no shape marker, `handleKindOf` said
  `None`, and `shapeOfVariable` refused "not a shape handle and is not statically known". A static
  lens was refused earlier still, by name, because a lens exists only while the query compiles.
- **The change.** A free name of the lambda whose one outer cell is a shape (recorded or not), a
  path value or a static lens is no longer a capture stream. `frameStaticHandles_` records the pair
  (name, handle cell) by frame name, and `compileFrameDefinition` binds the name in the body to the
  handle cell itself, as a top-level `let` binding is bound. Every existing consumer then sees what
  it sees outside a lambda: `emitApplyPath`, `emitShapeHolds`, `compileApplyShapeOpcode` and
  `compileShapeProjectOpcode` take the handle's own cell as the operand
  (`OpcodeInfo::handleOperand`), a reference cell and never a number, and export, promote, reclaim
  and the held-closure image read it as they read any handle operand since C2, C6 and section 24.
  Nothing in the VM changed.
- **The opcode, not the table.** A plain recorded shape outside a lambda is expanded from the table
  and emits no opcode (`runTimeApplyShapeHandle`, `runTimeShapeHandle`). Inside a lambda the owner's
  point is that the opcode is reached, so a handle bound by the lambda (`boundAsLambdaHandle`, which
  also checks the name was not rebound in the body) takes the opcode route even when it is plain.
  Where the opcode's plan would refuse a shape the table expands (a pivot, a target on `project`),
  the lambda falls back to the static expansion rather than refuse: the opcode is preferred there,
  never required. A stale handle is still refused by name at specialise time by either route.
- **Literal shapes stay static.** A shape literal written in the body has no cell to name: using the
  same route would mint a handle cell on every run of the closure, plus its witness, to obtain what
  the expansion already gives for nothing, and the closure would carry a copy of what its own code
  holds. It is also the case the existing tests pin. Simpler and equal were not both true, so the
  literal keeps the static expansion.
- **A lens variable.** The static lens table entry is bound in the body the same way, and
  `compileLensApplication` expands its callbacks where the lambda applies it, so the closure holds
  nothing for it and the "not statically known inside a closure" refusal is kept only for a lens
  name that is not bound this way (a contract default). A write through the lens (`weave`) cannot
  stand in a lambda body, which is a value expression; that is the closure syntax's limit and not
  this card's. The VM-level capture of a run-time lens (section 14 of `vortex-nested-closures.md`)
  is unchanged and still tested there.
- **Genuinely computed handles** (`CellOfInt`) are not touched and stay refused by name at export. A
  name bound to several cells, to a view, or to a handle used as a contract default is not bound
  statically and takes the old road.
- **Tests.** `tests/xuzz/vql_capture_test.cpp`, written in VQL source. The corpus is `apply_shape`,
  `project`, a shape predicate (`$x/+d.ref[$s]`) and a path value applied as `$x/$h`, over a plain,
  a nested and (not `project`) a path-step shape, plus a lens read. Each case is applied live, held
  by settle and applied after the program is released (the closure is checked held and the program
  not retained), and compiled, exported (and the program's opcodes checked to contain the opcode),
  promoted, reloaded and run, equal to the live run. A stale session shape is refused by name where
  the lambda is compiled; a stale path is refused by name when applied and is never copied into a
  held closure.
- **Found on the way.** Before the opcode route, the static expansion of `project` in a lambda
  exported to a program that failed to run ("ProjectTopology edge operand does not name a
  dimension"); the opcode route does not meet it. Whether the static expansion fails the same way
  outside a lambda was not examined; it is not part of this card.
- **No format change, no fixture regeneration.**

## 27. Built: a lens write (`weave`) stands in a VQL lambda body (2026-12-09, branch `lambdaweave`)

The owner ruled on 2026-12-09 that lens writes must be supported inside VQL lambda bodies. Section
26 had left it as "the closure syntax's limit". It was a limit of the syntax analyzer only.

**Design, answered in the order the card asked.**

1. **Syntax.** Nothing new is spelled. A lambda already takes a block body, and a `weave` statement
   is already a statement of a block, so `\($x, $v) { weave $x/$l%$v }` is the form; its value is
   what the last statement leaves, and the weave leaves the written cells (the source cell for each
   replacement, as `compileLensApplication` returns them). Because a weave is only a path evaluated
   for effect, the value-expression body `\($x, $v) $x/$l%$v` is the same write and means the same.
   A new keyword or a weave-as-expression would add a second spelling of one operation, which the
   owner's single-source rule refuses. The cause of the old refusal: `frame_eligibility.cpp` marked
   an effect clause and a `%` creation as "not reusable frame bodies" for every scan, and a lambda
   is scanned with that code and then refused as "outside the supported closure syntax". The two
   refusals are kept for a `def` frame, which is a reusable program shape; they are lifted when the
   scan is of a value lambda (`inValueLambdaBody_`). That is the whole production change.
1. **Which arena.** The applier's. The body's opcodes run in the VM of the program that applies the
   closure (`applyClosureValue`), against that program's `ArenaManifold`. A cell of a store is a
   base cell there, and a write shadows its slot in the arena (copy on write), so the store is
   unchanged and no operation is minted. Only `promote()` writes operations. Confirmed by a test
   over a store-backed arena: `Store::opCount()` is the same after the write, and a rebuilt manifold
   of the store shows the cell without the value. A write to a cell older than the applying program
   keeps that program and pins the arena below it, as a write to a session cell always did; that is
   the existing rule, not a new one.
1. **Settle, reclaim, export, promote.** A static lens is expanded in the body, so the held image is
   the put's own opcodes and its mutation-group brackets, which capture copies like any body. A
   run-time lens is a held closure with a lens record, which the lambda captures as a closure node
   (N1) with the put as a node of the same image; the lambda applies it with `ApplyLens`, whose
   write path was already built (section 20). Export and promote carry both (tests below), so no
   change.
1. **Identity (N2, N3).** The lens a lambda captures is the same closure as the one another lambda
   or a variable holds: two lambdas over one run-time lens in one query share one image node (N2),
   and a lambda made after an earlier query held the lens names it through `d.vortex.uses` (N3). A
   write through either is read back through the other and through `$l` itself.
1. **Stays refused, by name.** A lens with no `put:` ("has no put: callback, so it cannot be written
   through", at compile time for a static lens, at apply time for a run-time one); a stale held lens
   (`heldClosureStaleReason`, "stale"); and, unchanged, effect clauses and creations in a `def`
   frame. A weave whose target is a base or store cell is **not** refused: R8 forbids writing the
   store, not writing through the arena, which is exactly the shadow above.

**No VM, arena, opcode or promote change was needed**, so there is no STOP item. No format change,
no fixture regenerated.

**Tests.** `tests/xuzz/vql_lambdaweave_test.cpp`, written in VQL source: static and run-time lenses,
block and path spellings, and a put that grows the subject, each applied live, held by settle and
applied after the program is released, and compiled, exported, promoted, reloaded and run, equal to
the live run (the run-time cases check `ApplyLens` was emitted). A base-cell test checks the arena
shadow and that no operation is minted. Identity tests cover N2 (shared image, both lambdas write
through one lens) and N3 (`d.vortex.uses`). Refusals: no put (static and run-time) and a stale lens.

## 28. Built: operand slots are reference cells (2026-12-09, branch `slotrefs`)

Stage 2 of `vortex-operand-references.md` (section 12). The wing loop in `program_export.cpp` only
validates now: a slot that is not a reference cell is refused by name, and the slot is relocated by
the generic rule that relocates every `OpHandle` cell by what it names, so
`ProgramRelocations.references` holds only Int64 numbers that name cells (descriptor records,
dimension operands, term operands, cursor PCs). A slot costs two operations, not three. The table
gained `groupDimensionOperand` (ProjectTopology's edge dimensions) and `cellNumberOperand` (Find,
FieldSet), which closes their round-trip pins. The restore-bindings operand slot is written as
`OpHandle`. Ops format 5; fixtures regenerated.

### 28.1 The `:export-lib` refusal: what the slot targets are (2026-12-09)

`ZigzagVisualizerTest.CommandOmnibarViewAndLibraryCommands` fails at `:export-lib std:ui <path>`.
`VortexHost::exportLibrary` promotes the module into a fresh `xanadu::Store` (0 operations), and
`promote` refuses at the check that a handle's persistent target exists in the destination
(`arena_manifold.cpp`, `store.getCompactOp(*target)`). Instrumented, the refused slot is an
ephemeral handle whose target is cell 2, text `home`, a persistent cell held by the visualizer's own
engine store: the host is built over `&engine_->manifold()`, so the arena's base manifold is the
user's slice and `home` is that slice's root cell, not a cell the library minted. Before the flip
such a slot was an Int64 number promote never checked, so the exported module carried a number
naming a cell of another store. By the owner's ruling this is a cell of another store, not the
library's own, so option A (copy the stored target) does not apply.

**Ruling and what was built (owner, 2026-12-09).** A reference to the source arena's `home` is
mapped onto the destination store's own `home`, the way dimensions are re-found by name; no other
stored cell is mapped. In `promote` (which `exportModuleToStore`, `exportStandardLibraryToStore` and
`promoteAndAttachToStore` all call) a persistent handle target equal to the source's home, when the
source's store is not the destination, is not required to exist in the destination: the
destination's `homeCell()` stands for it, and a `home` cell is minted first when the destination has
none. Any other stored target missing from the destination is still refused. On import
(`importModuleFromStore`) the exporting store's home (the manifold's first cell, text `home`) is not
copied and none of its links are written: references to it are re-aimed at the importer's home, and
every reference to a cell of the module is re-aimed at the importer's counterpart. A reference
naming an operation that is not a cell of the module keeps its number, as before.

Price: one comparison per persistent handle target in promote's walk, one extra `home` cell in a
library store that had none, and a loop over the imported references. The format is unchanged.
Pinned by `VortexStdLibTest.AReferenceToHomeResolvesToTheImportersHome`, where a module over store X
that names X's home is promoted to a store with no home, imported into store Y whose home is a
different cell number, and resolves to Y's home; a stored cell other than home is refused.

### 28.2 An import carries what its modules reach, and refuses what it cannot aim (2026-12-09)

**Finding.** After 28.1 one reference on library import still kept its raw number: in the stdlib
export, a handle naming op 7942 in a 3944-cell manifold of 7950 operations
(`VortexHostTest.SovereignLibraryPackaging`: export, save, load, import). Nothing in the standard
library emits it. Op 7942 is the last `SetLink` of the promotion, the version tip, and the holder is
the `OpHandle` cell `Store::designateEdition` mints for the store's `current` edition. `Store::save`
calls it through `sealPendingMetadataAsCells`, so the record exists only after a save: the in-memory
round trip never saw it. The cell sat next to the `d.editions` and `d.edition-of` dimension cells at
the tail of the store. It is the exporting store's bookkeeping about its own versions, not a module
cell (nothing to carry), not a well-known core cell (nothing to map it to), and foreign by nature. A
refusal alone would have made every saved library unimportable, since every saved store holds one.

**Ruling (owner, 2026-12-09, option 1) and what was built.** The ruling was that an import carries
what the module reaches, from the module's own roots, so that bookkeeping stays behind by
construction. The roots cannot be found cleanly. A module is named `std:<module>`, but a library
file is read without the author's permascroll (a store holds no primedia, and `importLibrary(path)`
loads into a default `Store`), so every cell's text is empty on that path and no cell can be
recognised by name; the existing `home` test, which compared the text to `home`, was already blind
there. Per the owner's fallback, the boundary is an explicit skip list found **by shape**, never by
name: the exporting store's `home` (`Manifold::home()`, mapped to the importer's as in 28.1), and
the edition records, a cell hung off home whose only other link is to an `OpHandle` that names no
cell (exactly what `designateEdition` writes: the rank cell, the handle, and the `d.editions` and
`d.edition-of` dimension cells go with it). A module cell has more than two links, so a stray
reference inside a module is not mistaken for bookkeeping.

Every other cell is imported, and before the first one is minted every reference among them is
checked: its target must be an imported cell (its own birth operation, not a later operation of a
cell, which `contains()` also answers for) or the exporting `home`. Otherwise the import returns
`std::unexpected(LibraryImportRefusal)`, reason `UnmappedReference`, naming the holder and the
operation, and the importer's arena is untouched. A store with nothing left after the skip list is
refused as `NoModule`. `importModuleFromStore` now returns
`std::expected<CellRef, LibraryImportRefusal>`, and `VortexHost::importLibrary` logs the message
under `vortex.library`.

**Price.** One walk over home's ranks and one pass over the imported cells' references, both made
before any write. The shape test is a heuristic for a kind of record, so a new kind of store
bookkeeping off home needs its own entry and, until it has one, is refused by name rather than
imported with a raw number. Left open: a library file imported without its author's permascroll
loses every name, so `std:` modules are not registered on the importer's `d.stdlib` rank on that
path (they were not before either); carrying the permascroll with a library is its own card. The
format is unchanged. Pinned by `VortexHostTest.SovereignLibraryPackaging` (the saved library holds
an edition handle that names no cell; after import every reference resolves to an arena cell),
`VortexStdLibTest.AReferenceToHomeResolvesToTheImportersHome` (home still maps) and
`VortexStdLibTest.AReferenceOutsideTheModuleIsRefusedByName`.
