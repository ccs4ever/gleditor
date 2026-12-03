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
