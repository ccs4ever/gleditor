# The arena moves closures: card ARENAMOVE, the destination of nested closures O4

Status: design, then built in the stages of section 9. Written 2026-12-16 on branch `arenamove` from
`feature/vql-completion` at `1e224788`. Paths are under `apps/common/xanadu/` unless they say
otherwise; line numbers are at that commit. A claim is **read from the code** unless the text says
it was measured, and section 11 holds what was measured once the stages were built.

**Owner approval, 2026-12-16 (recorded here).** The owner approved the ArenaManifold change that
makes a closure movable by the arena: `vortex-nested-closures.md` §5.5 "O4" (l.296-312), the
destination named at l.67 and N4 (l.543-548), and the answer to Q8 of `vortex-closure-recursion.md`
("does the approved stage 4 include the arena moving closures?": **yes**). The approval covers
`zigzag/arena_copy_out.*`, `zigzag/arena_topology_copy.*`, `zigzag/arena_manifold.*` (reclaim), and
`vortex/held_closure.*` with the code that exists only to serve it. It does not cover a new opcode,
a VM semantic, a new dimension or a format change beyond what section 8 shows the card needs; the
card stops and reports before building any such thing (section 10).

Read with [`vortex-nested-closures.md`](vortex-nested-closures.md) (§5.5, §14 to §16 as built),
[`vortex-operand-references.md`](vortex-operand-references.md) (§21, card 4h: closure, frame and
bindings records are `OpHandle` cells, ops format 8),
[`vortex-export-relocation.md`](vortex-export-relocation.md) (§16, §18, §20) and
[`vortex-closure-recursion.md`](vortex-closure-recursion.md) (branch `closurerec`, commit
`812b3feb`: option B2, `ClosureInputSource::Self`, acceptance tests T1 to T13).

## 1. Answer in brief

- **What stage 4 left.** A closure's records are reference cells, so the arena already renumbers
  and relocates every record of a closure on reclaim (`zigzag/arena_manifold.cpp:2974-2981`,
  `:3027-3035`), on export and on promote. What still stops it is three *refusals by claim*, not a
  missing capability: `CopyOut::capture` refuses a claimed cell (`zigzag/arena_copy_out.cpp:74-82`),
  `copyTopology` refuses one (`zigzag/arena_topology_copy.cpp:114`), and reclaim asks its caller's
  `mayMove`, which `reclaimRoots` answers "no" for any claimed cell (`vortex/reclaim_roots.cpp:67`,
  the refusal at `zigzag/arena_manifold.cpp:2989`). The claim was written for records that held
  integers. They no longer do.
- **The change.** A claimed root is an ordinary cell to the arena. Copy-out, topology copy and
  reclaim carry it with everything it reaches and re-point every reference it holds, exactly as
  they do a shape or a reference cell. The claim dimension stays what it is for readers (a
  classifier: `closureValue`, `closureReferences`, export's walk). It stops being a refusal. What
  the arena still refuses is an **integer that names a closure** (a `Int64` is not a reference and
  cannot be re-pointed), by the same wording as today.
- **What rides with a moved cell that the arena cannot see.** The VM keys two persistent tables by
  an instruction's cell number, `opcodeMap_` and `memoizedOps_`
  (`vortex/vortex_vm.hpp:497-513`). Reclaim already renames them (`rekeyAfterReclaim`,
  `vortex/vortex_cell_tables.cpp:240-290`); settle's copy-out re-mints cells, so it needs the
  matching carry (section 4.2). That is the one new function, and it is the same table walk.
- **What is deleted.** The held image (`held_closure.{hpp,cpp}`, 1,598 lines), `d.vortex.held` and
  `d.vortex.uses`, the settle and reclaim wrappers (about 150 lines in `vql/execution.cpp` and
  `vortex/reclaim_roots.cpp`), the three stale-witness readers, the `vql.held_closure.max_nodes`
  setting and `tools/nested-closure-probe.cpp`. N2's joint capture and N3's external node go with
  the image, because a reference cell *is* "name the closure, do not copy it".
- **Format.** No layout change. Ops segment format 8 to 9 because the card deletes a reader (the
  stale-closure loop in export) and a dimension's meaning, and AGENTS says to bump and delete rather
  than keep a reader for a witness nothing writes any more; every `ops.nodes` fixture is
  regenerated in that commit (section 8).
- **Cost.** A closure result costs the cells of the closure and what it reaches, as before; settle
  stops reading it twice. Measured numbers are in section 11.
- **One semantic consequence the owner should see (section 6.1).** A held closure's captured cell is
  no longer a private copy. After the change it is the cell the program minted, carried once, shared
  with every result or variable that names the same cell, as any copied-out result is. That is what
  O4 means by "names it by a reference the arena maintains", and it turns two pins of the by-value
  ruling (route (a)) into their opposite. It is flagged, not hidden.
- **Recursion stays viable.** B2's `Self` is supplied from `application.handle` at apply time and
  stores no cell number, so a moved closure's `Self` is its new root with no rewrite
  (`vortex-closure-recursion.md` §3.3). T1 to T13 are checked in section 7.

## 2. What the code does today

| site                                      | what it does with a closure                                                                                                                                                                                       |
| ----------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `zigzag/arena_copy_out.cpp:12-34, :74-82` | `runtimeObjectOf`: a cell with a link on the claim dimension, or an `Int64` naming one. `capture` refuses it as `RuntimeObject` unless it is an older object an integer names and the VM says every cell is older |
| `zigzag/arena_topology_copy.cpp:114`      | `copyTopology` refuses a claimed subject as `RuntimeObject`                                                                                                                                                       |
| `zigzag/arena_manifold.cpp:2989`          | `reclaim` asks `mayMove(ref)` for every cell it reaches and answers `Unmovable` on "no"                                                                                                                           |
| `vortex/reclaim_roots.cpp:36-92`          | for each held root, `captureClosures`, collect without it, `rekeyAfterReclaim`, `pruneAssemblyState`, `assembleClosures`; `mayMove` is "not claimed"                                                              |
| `vql/execution.cpp:120-215`               | settle: capture every claimed result and binding into one image, release, `CopyOut` the rest, `assembleClosures`, add the new roots to `replacements`                                                             |
| `vortex/held_closure.cpp` (1,208 lines)   | a by-value image of the closure (eight node kinds), its capture refusals, its assembler, `d.vortex.held` and `d.vortex.uses`                                                                                      |
| `vortex/vortex_closures.cpp:1350, :1477`  | `CheckClosureCall` and `ApplyClosure` read `heldClosureStaleReason` before they apply                                                                                                                             |
| `vortex/vortex_apply_lens.cpp:49, :68`    | the same check for a lens's get and put                                                                                                                                                                           |
| `vortex/program_export.cpp:223-232`       | export walks every cell's `d.vortex.held` witness and refuses a stale held closure                                                                                                                                |
| `vortex/vortex_closures.cpp:1276, :1403`  | `CreateClosure` and `ApplyClosure` write the closure's result slot as an `Int64` holding the root, beside the `cellReferences_` entry                                                                             |

What a closure is in the arena today (`vortex/vortex_closures.cpp:795-880`): a root cell with text
`<runtime-object>`, a link on the claim dimension to a tag cell, and a chain of record cells on
`d.grab` and `d.step`; the descriptor and every captured cell are `OpHandle` records
(`addReferenceRecord`). The descriptor reaches a frame descriptor whose entry, locals and ports are
`OpHandle` records, and the entry is an instruction whose operands are wing slots, also `OpHandle`
cells (`vortex-operand-references.md` §12). So everything a closure reaches is a link or a
reference, which `reclaim` follows (`zigzag/arena_manifold.cpp:3003-3013`) and renumbers
(`:3027-3035`). Nothing in the arena has to learn a new edge.

## 3. What "the arena moves closures" means, site by site

1. **Reclaim (compaction by collection).** A closure root listed among the caller's roots is
   reached like any root; its records, descriptor, frame, body and captures are reached through
   their references, and survive or die by reachability. `mayMove` stays, with one honest use:
   `reclaimRoots` answers "no" for a claimed cell only when the VM cannot rename its tables
   (section 4.3). `ArenaManifold::compact()` moves runs, never cells, and is unaffected.
1. **Copy-out (settle).** `CopyOut::capture` describes a claimed cell like any program-minted cell:
   value, content, links, and for an `OpHandle` the cell it names (`names`), which `materialize`
   re-points at the copy when the program minted it (`zigzag/arena_copy_out.cpp:98-110`,
   `:152-160`). A reference to an *older* cell keeps naming it. The refusal that remains is the
   integer: an `Int64` that names a closure, which the program minted, cannot be re-pointed
   (`CopyOutRefusal::RuntimeObject` keeps its meaning, narrowed to that case, and its message says
   "integer").
1. **Topology copy.** `copyTopology` accepts a claimed subject and an `OpHandle` node. A copied
   reference names the cell the source named, or the copy of it when that cell is in the copied
   set. A copied closure is therefore a new root and new records over the *same* descriptor and
   captures: a closure value copy is a new identity with the same behaviour, which is what copying
   an immutable value means. This is the one site where behaviour is new rather than a refusal
   lifted: before it, the opcode answered "refused: runtime object". It is arena code, no opcode or
   row changes, and it is the last stage so the card can stop there (section 9).
1. **Promote and export.** Nothing changes in `promote` or in the relocation walk: they already
   relocate closure cells through the one map and `OpHandle` records
   (`vortex-export-relocation.md` §16). What is deleted is the stale-held-closure loop
   (`vortex/program_export.cpp:223-232`), whose witness no longer exists.
1. **Settle's other holders.** The settle code re-keys results, bindings and the session's tables
   through `replacements` (`vql/execution.cpp:219-221`, `:549-615`); a closure root is now one more
   entry, as a shape handle already is. Its shape and path operands get their witnesses refreshed
   by the existing pass over every replaced cell (`vql/execution.cpp:577-595`), which is why a
   closure that applies a shape needs no code of its own.

## 4. The three pieces that are not "lift a refusal"

### 4.1 Integers that name a closure stay refused

`CreateClosure` writes its result slot as an `Int64` holding the root number and records the slot
in `cellReferences_` (`vortex/vortex_closures.cpp:1276`; `writeCellReferences`,
`vortex/vortex_vm.cpp:638-690`). A slot cell the program minted is therefore an integer naming a
closure and a copy-out of it cannot re-point it. Two answers:

- **A. Write the slot as a `CellReference`.** `writeCellReferences` already publishes a
  `CellReference` as an `OpHandle` cell (`:678-689`), so `CreateClosure` and `ApplyClosure` would
  pass `CellValue{CellReference{*value}}`. A result slot that holds a closure is then a reference
  the arena renumbers, and the refusal above has no case left in a settle. It touches the VM's
  closure opcodes by one expression each. A reader that took the slot as an `Int64` (an
  `IntOfCell` on a closure slot, a test that reads `asInt64`) would see a reference instead.
- **B. Keep the slot an integer and settle only roots.** Settle takes the *roots* the engine
  already collects (`vql/execution.cpp:132-139`): a result or binding that is the claimed root. A
  slot that is an integer naming a closure is not a result (`resultCells` resolves a slot to its
  cell through `cellReferences_`), so the refusal never fires on a normal query and the card needs
  no VM change.

**Chosen: B first, A only if a test finds a slot that reaches copy-out.** B is the card's remit
(arena copy and reclaim), changes no VM semantic, and is what the code does today for roots. A is a
VM change the card does not need until a measured case needs it, and the card stops and reports if
it does (section 10).

### 4.2 The VM's cell-keyed tables ride with a copied cell

Reclaim renames `opcodeMap_` (the instruction kind of a cell) and `memoizedOps_` (its memo key) by
`rekeyAfterReclaim`, which builds new tables aside and swaps them
(`vortex/vortex_cell_tables.cpp:240-290`). A copy-out re-mints cells above a released mark and so
needs the same fact carried to the new numbers, which the image's assembler did by calling
`setOpcodeKind` per node (`vortex/held_closure.cpp:862`). The replacement is two
small members of the VM, `registrationsOf(cells)` before the release (a read) and
`adoptRegistrations(registrations, replacements)` after (`setOpcodeKind` and the memo key per
replaced cell). They are the table walk of `rekeyAfterReclaim` restricted to two persistent tables
and to the cells a copy-out carried, so they live beside it and the table macro
(`VORTEX_VM_CELL_TABLES`) says which rows they cover. This is VM code, but it is the arena-move
bookkeeping the card exists to own, not a semantic: no opcode, no table row, no wire change.

### 4.3 A VM that cannot rename its tables cannot move a closure

`reclaimRoots` rekeys only when the VM is quiescent (`vortex/reclaim_roots.cpp:22-28`,
`vql/reclaim.cpp:189-194`); a host with a live cursor keeps its tables as they were. Today a held
closure is moved anyway, because assembly re-registers its instructions in the VM it is given.
Without the image a closure moved under a non-quiescent VM would leave `opcodeMap_` naming
released cells. So `mayMove` answers "no" for a claimed cell when no table VM was supplied, and the
engine pins as it does for any `Unmovable`. This narrows one case (a host collecting mid-program
with a closure at or above the floor) from "moved" to "pinned, by name". It is a loss of capability
in a case nothing in the tree exercises (section 11 counts tests); it is stated here so the owner
can refuse it.

## 5. Witnesses: what replaces `d.vortex.held`

`d.vortex.held` held, per held closure, a box with the epoch the root was minted in, so that a
number that outlived its cell was refused by name wherever the closure was applied, captured or
exported (`vortex/held_closure.hpp` `heldClosureStaleReason`). `d.vortex.uses` held the same for a
closure a closure captured by reference (N3). Both exist because a held closure was an *assembled
copy* whose number a holder could keep across a release, and an ordinary closure value has no
witness (`vortex-nested-closures.md` §14, §16).

After the change a closure that survives a program or a collection is carried by the arena, and
every holder the arena or the engine can see is re-pointed with it:

- **Cells and references:** renumbered by reclaim and re-pointed by `materialize`; no witness is
  needed because the holder is renumbered with the cell.
- **The session's tables** (`env_`, `hostRoots_`, `sessionMounts_`, results): re-keyed from
  `Reclaimed::moved` (`vql/reclaim.cpp:233-246`) and `replacements` (`vql/execution.cpp:219-221`).
  `hostRoots_` already carries its own epoch (`:86`, `:235`).
- **An integer a user kept** (`IntOfCell` on a closure root, kept in a data cell): the documented
  unprotected-number hazard of every cell (`vortex/opcode_kind.hpp:215-250`), which the user closes
  with `EpochOfCell`. A closure is not special.

**Superseded by section 14.** The owner ruled on 2026-12-16 that this was a loss, not a
simplification: a stale closure must refuse by name, so the witness is back, as one box on the
root (section 14). What follows is the reasoning of the first build, kept because section 14's
refusal of a *holder* witness rests on it.

So the by-name staleness of a *held closure* (message "held closure N is stale") has no remaining
case, and the three readers and their pins are deleted, not re-spelled. A stale closure number now
reads as what it is: no cell, or a cell that is not a closure value ("invalid Vortex closure value
header or version", `vortex/vortex_closures.cpp:884-895`), the answer `ApplyClosure` already gives
a number that names a non-closure.

**Refused: keep `d.vortex.held` as a witness that is refreshed after every move** (as
`refreshShapeWitnesses` does for shapes). It would be a second mechanism for a hazard the
reference cells already remove, a box per closure (the 2 cells of a held root) for nothing the
arena cannot see, and a hook every move site must remember to call. The shape and path witnesses
stay because those handles are held by integer *boxes* in compiled programs; a closure is held by
reference.

## 6. Semantics the owner should read

### 6.1 Captured cells are shared, not copied (route (a) is not kept)

By value was chosen so that a closure owned its captures and "rebinding one cannot reach the other"
(`vortex/held_closure.cpp:190-193`; `vortex-closure-recursion.md` T2). After the change a captured
cell that the program minted is carried by copy-out *once*, with whatever else names the same cell
(a result that is also captured, two closures over one variable), and a captured cell that predates
the program stays where it is and is the very cell. A write through that cell after the query is
seen by the closure, as it was inside the program. The N3 tests already assert identity across
queries (`AcrossQueriesACapturedHeldClosureIsTheSameClosure`); the by-value pins of the held tests
(`a write through the captured cell is not seen`) flip. This follows from §5.5's "names it by a
reference the arena maintains" and from `vortex-operand-references.md` §6.5 item 1. If the owner
prefers by-value, the alternative is O1/O2 as built, which is the image this card deletes.

### 6.2 What a closure carries out of a program

Copy-out follows links and references to cells the program minted, so a captured cell that sits in
the program's own chain (a linked cell: a stream member, a `+d.spin` pipeline head) carries its
linked neighbours with it, as any linked result already does (`zigzag/arena_copy_out.hpp:24-30`
"a linked result keeps its whole topology"). The image refused such a capture by name
("captured cell is linked on dimension"). Where the topology reaches a cell older than the mark,
copy-out still refuses `LinkedCell` and the program is retained, by name, as before. The doc does not
claim the carried set is small: section 11 reports the cells a closure result leaves, per the
probe's cases.

## 7. Recursion (`vortex-closure-recursion.md`) after this card

| test | statement                                    | after this card                                                                                                                                      |
| ---- | -------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------- |
| T1   | first-class                                  | unchanged: bound, passed, returned, applied through `env_` and results                                                                               |
| T2   | lexical capture, by value when held          | **changes by section 6.1**: shared inside a program, by reference after it; the note's T2 should be restated as "by reference, one cell per capture" |
| T3   | escape, same result and cycle count          | holds: settle, reclaim, export, promote carry the cells; cycles are the interpreter's                                                                |
| T4   | direct recursion                             | B2 unchanged: `Self` is `application.handle`                                                                                                         |
| T5   | recursion through an escape                  | holds through the arena: the recursive closure is one root, moved like any                                                                           |
| T6   | identity before and after a reclaim move     | holds: `Self` is supplied from the handle applied, which the holder was re-pointed to                                                                |
| T7   | no cycle, no extra image                     | stronger: there is no image; B2 creates no cell cycle; if B1 were chosen a cycle is the arena's reachability problem, which `reach` already solves   |
| T8   | stale refusal by name                        | restored by section 14: a root's epoch box, checked at every apply, capture, lens use and export                                                     |
| T9   | bounds                                       | unaffected (frame depth)                                                                                                                             |
| T10  | collection returns a dropped closure's cells | holds and is now free: reachability, no image to release                                                                                             |
| T11  | mutual recursion (conditional)               | unaffected; a pair is two roots in one collection with no joint capture to maintain                                                                  |
| T12  | `opcodeCount`, vagent arity, no fixture      | unaffected by REC1; **this card** regenerates fixtures (section 8)                                                                                   |
| T13  | sealing as before                            | unchanged: the closure rows refuse the mesh (`vortex/opcode_table.hpp:366`)                                                                          |

REC1 adds `ClosureInputSource::Self` and a descriptor role, in `vortex_vm.hpp` and
`vortex_closures.cpp`. This card edits neither of those for behaviour (section 12 lists the files),
so the two cards touch disjoint hunks except the format number and the stale-check call sites.

## 8. Format, fixtures, export, sealing

- **No layout change.** `CompactOpNode` (64 bytes), the 64 KiB Merkle pieces and the append-only
  permascroll are untouched. A closure is the same cells it was.
- **Ops segment format 8 to 9** (`segmented_ops_spool.hpp:97`). The card deletes the export reader
  of `d.vortex.held` and the meaning of two dimension names. AGENTS says to bump and delete rather
  than keep a reader; a saved store that still holds `d.vortex.held` links would otherwise load
  with a dead dimension and boxes nothing reads. No reader of 8 is kept. If `closurerec` REC1 also
  bumps, whichever lands second takes the next number; nothing else conflicts.
- **Fixtures.** Every `ops.nodes` under `tests/samples/` (18 files) is regenerated in the same
  commit with `tools/create-sample-xanadocs.sh` and `tools/create-floating-image-sample.sh`
  (`.claude/skills/build-and-test/SKILL.md`, "Binary fixtures"), and the refusal-by-number test
  names both versions as the stage-4h commit did.
- **Export and promote.** A held closure is already "an ordinary closure value" exported with the
  rest (`vortex/program_export.cpp:216-222`); the loop deleted is only its refusal. A moved
  closure's `collectClosureReferences` walk is unchanged.
- **Mesh and sealing.** Closure rows refuse the mesh (`vortex/opcode_table.hpp:1154-1161`, the
  ApplyClosure and CheckClosureCall rows carry `kMeshClosures`, `:366`); no mesh file names a closure
  (`vortex/mesh_evaluator.cpp`, `mesh_value.cpp`, `mesh_result.cpp` contain no match). The held
  closure was never sealed; a moved one is not either.

## 9. Staging

Each stage is a commit that builds and passes its own tests.

1. **`design:`** this note.
1. **S1, the arena moves closures.** `CopyOut` and `copyTopology` stop refusing a claimed root;
   `reclaim`'s `mayMove` answers by "can the VM rename"; `registrationsOf` and `adoptRegistrations`
   on the VM; settle (`vql/execution.cpp`) and reclaim (`vortex/reclaim_roots.cpp`) stop capturing
   and assembling and pass the closure roots as ordinary cells. The image is still compiled and
   still tested by its own unit tests, but no engine path calls it. The by-value pins flip.
1. **S2, topology copy carries a reference** (the opcode-visible behaviour: section 3, item 3),
   with its tests. Separate so it can be dropped without touching S1.
1. **S3, delete the image.** `held_closure.{hpp,cpp}`, `held_closure_limits.hpp`, `d.vortex.held`,
   `d.vortex.uses`, the three stale readers, `vql.held_closure.max_nodes` (the `system://settings`
   row, its `ShapeLimits` member and `vortex_host.cpp` read), `tools/nested-closure-probe.cpp` and
   its Makefile target, and the tests that pinned the image. Ops format 9, fixtures regenerated, in
   this commit.
1. **Results** appended to this note (section 11).

## 10. Approvals and what would stop the card

| id    | what                                                                                        | status                                                  |
| ----- | ------------------------------------------------------------------------------------------- | ------------------------------------------------------- |
| A-AM  | the arena moves closures: copy-out, topology copy, reclaim, the image and its wrappers gone | approved 2026-12-16 (the card)                          |
| A-AM1 | the VM carries `opcodeMap_` and `memoizedOps_` across a copy-out (section 4.2)              | inside A-AM: arena-move bookkeeping                     |
| A-AM2 | the closure result slot as a `CellReference` (section 4.1, answer A)                        | **not taken**; stop and ask if a measured case needs it |
| A-AM3 | ops format 8 to 9 and fixture regeneration (section 8)                                      | inside A-AM: it deletes a reader                        |

The card stops and reports, building nothing, if the work shows a new opcode, a VM semantic beyond
the two table members, a new dimension, or a format change beyond the bump.

## 11. Results

Built as two commits after the design: S1 and S2 together (the topology copy shares
`runtimeObjectOf` with copy-out, and `carriesRuntimeObjectClaim` went with its last caller), then S3.

- **Measured.** `let $k := 10; let $f := \($x) $x + $k; return $f` leaves 114 cells above the
  mark when the query returns and 54 once a collection has run; a second collection finds nothing
  more (`HeldClosureVqlTest.NoCellOfTheProgramIsLeftBehindByTheClosureResult`). The program was
  retained whole at 148 cells before the by-value image. The same query again adds the same cells:
  no per-closure dimension is named any more.
- **Behaviour that changed (the owner should see these).** A closure's captured cell is shared by
  reference, not copied by value (section 6.1). A captured cell that gains a link no longer makes
  a collection decline: it moves with the closure. A stale closure number is no longer detected
  by a witness; it is a cell number like any other, so the three stale-witness tests and the
  image unit tests were deleted with the image.
- **Copy by topology.** `copyTopology` carries a claimed root and a reference cell; an `ExternRef`
  or foreign handle, and a reference that names no cell, still refuse as `HandleValue`.
- **Kept for the lens.** `d.vortex.lens`, `LensParts` and `lensOf` lived in `held_closure.hpp` and
  are the lens record, not the image, so they moved to `vortex/lens_record.hpp` (renamed
  `lensDimensionName`).
- **Also deleted.** `OpcodeInfo::captureRefusal`, which no row set and only the image read.
- **Format.** Ops segment 8 to 9; 18 fixtures regenerated with both scripts; a version 8 segment is
  refused naming both versions.
- **Stale-closure detection.** Dropped here, restored by section 14 (card ARENAWITNESS).

## 12. Files, for conflict planning with the recursion cards

S1 touches `zigzag/arena_copy_out.{hpp,cpp}`, `zigzag/arena_topology_copy.{hpp,cpp}`,
`zigzag/arena_manifold.{hpp,cpp}` (the `mayMove` wording only), `vortex/reclaim_roots.{hpp,cpp}`,
`vortex/vortex_vm.hpp` (two declarations beside `rekeyAfterReclaim`), `vortex/vortex_cell_tables.cpp`,
`vql/execution.cpp`, `vql/reclaim.cpp`. S3 adds `vortex/vortex_closures.cpp` (two call sites),
`vortex/vortex_apply_lens.cpp`, `vortex/program_export.cpp`, `vortex/module_runtime.cpp`,
`vql/compiler.hpp`, `system_docs.{hpp,cpp}`, `ui/vortex_host.cpp`, `segmented_ops_spool.hpp`.
No VQL lambda front-end file (`vql/closure_lambda_syntax.*`, `vql/compile_call.cpp`) is touched.

## 13. Refused alternatives

- **Keep the image and make it a fallback for what the arena refuses.** Two mechanisms for one
  fact; the image is 1,598 lines and eight node kinds that exist only because a record held an
  integer. "No backwards-compatibility shims."
- **Rewrite integer records on move** (a relocation map for the arena, the thing stage 4 deleted).
- **Make `CreateClosure`'s slot a reference now** (section 4.1 A). A VM change the card does not
  need; held in reserve.
- **A witness refreshed on every move** (section 5). A second mechanism for a hazard the references
  remove.
- **Refuse a closure whose capture is linked, to keep by-value.** It would keep the image's
  refusal list alive for no reader.

## 14. The closure witness: stale closures refuse by name (card ARENAWITNESS)

**Owner ruling, 2026-12-16 (recorded here).** Option (a) of section 6.1 is **accepted**: a closure
shares what it captures by reference, and `project($f, {*})` copies a closure as a new identity.
Stale-closure detection, which section 5 dropped, is **restored** and approved. The requirement is
the accepted "true closures" criteria of `vortex-closure-recursion.md` (T8, and the staleness
clauses of T1 to T13): a closure value or number whose cell was reclaimed, or whose arena was
assigned over or reset, and which may have been re-minted since, refuses **by name** where it is
applied, captured or used as a lens, and never silently runs whatever now occupies its number.

### 14.1 What the witness is, and where it lives

It is the machinery the tree already has, not a new one. `ArenaManifold` answers
`epochOfCell(n)` (`zigzag/arena_manifold.cpp:2563`): the release epoch a cell was minted in; a base
cell, and a shadow of one, answers 0 and never changes. `mintWitness(n)` makes a scalar box holding
that epoch; `freshness(n, box)` is "the one reader" (`:2595`): `Fresh` for a base cell always, for an
arena cell exactly while its epoch is the recorded one, and `NoCell`, `Unrecorded`, `NotANumber` or
`Released` otherwise. Views, shapes and paths already keep such a box on `d.vql.epoch`
(`vortex/view_cells.hpp:49`); the deleted held-closure box (`d.vortex.held`) was the same scalar on
another dimension (`git show a42405fe^:apps/common/xanadu/vortex/held_closure.cpp` l.1138-1200).

**The root of a closure value carries one Int64 box, linked on `d.vql.epoch`, holding
`epochOfCell(root)` taken when the root was minted** (`vortex/closure_witness.cpp`
`witnessClosureRoot`, called at the end of `makeClosureValue`). Cells and one dimension, no side
table; the dimension is already named, in the engine's constructor for shapes and paths, so it is
below every mark and copy-out does not meet a dimension minted under one (the refusal at
`zigzag/arena_copy_out.cpp:128`). A VM used with no engine mints it with its first closure, as it
mints the lens dimension, and the tests make one closure first for that reason. No new opcode, no new dimension, no format change: a root with one
more link is a cell with one more link, and ops format 9 already writes both. The 18 fixtures are
unchanged because none holds a closure value.

**Refused: a witness on the holder.** The tempting version records the epoch beside every integer
that names a closure (the slot, the variable, the table entry). It was priced against the code and
refused: a slot's number is rewritten by every opcode that writes a slot, so a box beside it either
goes stale on a legal overwrite (a false refusal) or every write must clear it (a cost on the hottest
path in the VM); the holders that can outlive a collection are already renumbered with the cell
(references, `env_`, `hostRoots_`, results) or already carry their own epoch (`hostRoots_`
`vql/reclaim.cpp:86`, the module callable's `closureEpoch` `module_runtime.cpp:2657`,
`heldEpochs_` for shape variables). A bare integer a *user* keeps is the documented
unprotected-number hazard of every cell (`vortex/opcode_kind.hpp:215-250`), closed with
`EpochOfCell`, and is not made worse here.

### 14.2 What it catches, and what it does not

The box says which epoch the *cell* was minted in; the arena says which epoch the cell *is* in. They
differ exactly when the arena made the cell over without the closure's own minting having run:

- the arena was assigned over or reset (assignment lands strictly above both epochs): every
  closure root refuses, `Released`;
- a cell that was moved, copied or re-minted by anything that copies cells and did not take the
  witness again: stale until it does (this is why every mover below takes it);
- a number whose cell was released refuses `NoCell`; one re-minted as an unrelated cell is no closure
  and is refused by `closureValue`'s own words ("invalid Vortex closure value header"); one
  re-minted as a closure root with no box (a hand-built value) is `Unrecorded`.

It does **not** catch a number that was released and then re-minted *by `CreateClosure`*, because
that is a fresh, correctly witnessed closure and the number is the only thing the holder still has.
Saying that would be a lie of omission, so it is stated here: that case is the bare-integer hazard
above and needs the holder's epoch, which section 14.1 refuses to put on every slot. The tests pin
the cases above, and the one this leaves open is closed by section 15: no integer names a runtime
object at all.

### 14.3 Who checks, and what it costs

One function, `closureStaleReason(core, cell)` (`vortex/closure_witness.cpp`), returns the reason or
nothing. A base cell is fresh without reading anything; an arena cell reads one link and one scalar
and asks `epochOfCell` (a binary search over the epoch runs): about three reads per apply, and the
apply already reads the closure's records. The slow path (a mismatch, a missing box) also reads the
claim tag, so a plain cell that is not a closure is not called "stale". Callers:

| site                                                      | where                                                                             |
| --------------------------------------------------------- | --------------------------------------------------------------------------------- |
| `ApplyClosure`, `TailApplyClosure`, `ApplyLens` callbacks | `applyClosureValue`, the one function they all run (`vortex/vortex_closures.cpp`) |
| `CheckClosureCall`                                        | its own handle read, before the descriptor is parsed                              |
| `ApplyLens` on a write                                    | the lens root (the put is checked by `applyClosureValue`)                         |
| capture (`CreateClosure` over a closure)                  | `makeClosureValue`'s capture loop                                                 |
| export                                                    | `walkProgram`'s claimed-cell loop, before anything is written                     |

A handle that names no cell now says "closure N is stale: NoCell ..." instead of "does not resolve
to a cell". Promote is unchanged: it only reads the arena and the promoted cells are base cells.

### 14.4 Who takes the witness again

Whatever puts a closure root under a new number must record the epoch of the new cell, because
the copy carried the old box's value:

- **settle** (`vql/execution.cpp`, beside the view, shape and path refreshes, over `replaced`);
- **reclaim** (`vortex/reclaim_roots.cpp`, over `Reclaimed::moved`, after the VM's tables are
  renamed: a number the VM still registered is not a cell this may write);
- **topology copy**, hence `project($f, {*})` (`vortex/vortex_streams.cpp`; `copyTopology` returns
  every cell it minted through one optional out parameter). A copy is a new identity with a witness
  of its own: it is fresh, it applies, and the source keeps its box.

`refreshClosureWitnesses` writes a box only for a cell that is a closure root *and* has one, so a
view handle's or a path's epoch scalar, which records another cell's epoch, is never touched.

**A defect found on the way.** `VortexVM::registrationsOf` registered any copied cell whose Int64
content *decodes* as an opcode kind, not only cells that are registered. A witness box holding epoch
31 was registered as `ReturnFrame`; rewriting it then desynchronised the table (P15's own rule: a
write to a registered cell desyncs its kind). It now carries only registered cells; an unregistered
cell is decoded from its own content, which its copy has too.

### 14.5 Mesh, export, reload

Closures are not mesh-pure (`kMeshClosures`, every closure-family row), so the box adds nothing the
mesh could disagree on. Export writes the box with the closure like any linked cell and refuses a
stale root by name, writing nothing. A reloaded program's cells are base cells, fresh by definition
(`freshness`), so there is no load step that re-mints a witness; the test reads the box back from the
loaded arena to show it travelled.

### 14.6 Tests

Restored from the deleted three (adapted to the box on the root): a forged stale box refuses
`ApplyClosure`, a capture over it, and export (`ExportCarriesTheWitnessAndRefusesAStaleClosure`);
new: the root records its own epoch; an arena assigned over refuses; a released number is `NoCell`
and a re-minted plain one is no closure; copy-out is stale until the witness is taken and fresh
after; reclaim and topology copy are fresh at their new numbers; `ApplyLens` refuses a stale lens or
put; a session variable holding a number that outlived its closure never runs what holds it; a
projected copy applies (through a collection too); and the accepted semantics is pinned: a later
write to a captured cell **is** seen by the closure.

### 14.7 Refused alternatives

- **Re-keying `d.vortex.held` and `d.vortex.uses`.** A second dimension and a chain of boxes for what
  one scalar on an existing dimension does; the reference cells need no `uses` box now.
- **A per-closure serial in the box** (to catch a re-mint by `CreateClosure`). The holder still has
  only the number; the serial would have to travel with it.
- **A mutation of `ArenaManifold::release` to retire closure numbers.** A number that is never
  reused is a ceiling users work around, and the arena's epoch already says what is needed.

## 15. The re-minted number: a closure is never a bare integer (card REUSEWITNESS)

Written 2026-12-16 on branch `reusewitness` from `feature/vql-completion` at `46785da9` (ops format
9 here; PATCHHEAD makes it 10, and REC1 on `closurerec` may take 11). Design only: nothing is built
and no approval below is taken. The owner asked for a card to close the case section 14.2 names.

### 15.1 The gap, exactly

Section 14 refuses a number whose cell was released, moved or made over. It cannot refuse a number
whose cell was released and then **re-minted by `CreateClosure`**: that root is correctly
witnessed, its box holds the epoch it was born in (`closure_witness.cpp` `witnessClosureRoot`), and
the holder has only the number (`closureStaleReason`, `closure_witness.cpp:49`, applied once at
`vortex_closures.cpp:1520`). An arena cell is reused because dense numbering is the arena's contract
("a cell number is reused after such a release", `zigzag/arena_manifold.hpp:1088`; `CellRef` is a
`uint32`, `zigzag/dim_vector.hpp:21`, the ephemeral bit plus a dense index), and a reclaim hands
the numbers above its floor to later mints (`zigzag/arena_manifold.cpp:2925-3035`).

What a holder is, by kind, read from the code:

| holder                                                         | survives a release or move?                                | verdict       |
| -------------------------------------------------------------- | ---------------------------------------------------------- | ------------- |
| `OpHandle` reference cell, link end                            | renumbered by reclaim, carried and re-pointed by copy-out  | safe          |
| VM tables (`cellReferences_`, `streams_`, `opcodeMap_`, ...)   | renamed by `rekeyAfterReclaim` (`vortex_cell_tables.cpp:240`) | safe       |
| `env_`, results, `hostRoots_` (own epoch, `vql/reclaim.cpp`)   | re-keyed from `Reclaimed::moved`; `witnessHolds`           | safe          |
| module `Callable` (`closureEpoch`, `module_runtime.cpp:2657`)  | `witnessHolds` on every call; released or moved refuses    | safe          |
| vlace closures in data (`Link` edges, `lower_data.cpp`)        | links are edges the arena follows                          | safe (audit)  |
| **an `Int64` data cell holding a closure number**              | copied out verbatim (`arena_copy_out.cpp:98`, `valueBits`) | **exposed**   |

The closure number is a bare integer in exactly three ways, so the exposure is narrow:

1. **`IntOfCell` of a closure root** writes the number raw "on purpose, a number, not a reference"
   (`vortex_vm.cpp:941-985`), and `CellOfInt` turns any `Int64` back into a reference to whatever
   birth-op cell has that number (`:881-939`; no other check, `opcode_kind.hpp:205-225`).
2. **The result slot of `CreateClosure` and `CheckClosureCall` is an `Int64`**
   (`vortex_closures.cpp:1285`, `:1412`: `CellValue{static_cast<std::int64_t>(...)}`), with the real
   reference only in the VM's `cellReferences_` (`writeCellReferences`, `vortex_vm.cpp:637-690`,
   read first by `forEachResultCell`, `vortex_streams.cpp:82-102`). A copy that takes the slot's
   *content* (a value copy, `BoxScalar`, a result copied out of a settled program) takes the
   number and not the reference. A slot that is an `OpHandle` would copy as a reference.
3. **A number leaving the arena's world**: copy-out and promote carry an `Int64` as data, so it
   survives the release that re-numbers the closure (`IntOfCell`'s own note: promote retargets
   references, not a bare `Int64`, `opcode_kind.hpp:233-238`), and a saved store holds it as data.

Hosts and tables that hold a `CellRef` in C++ are not routes: each is renamed or carries its epoch
(table above). VQL has no numeric view of a closure (`git grep 'IntOfCell\|CellOfInt' vql/` finds
none; the only users are `vagent/compiler.cpp:1967-2010`, list heads, and the shape handle code in
`vortex_stdlib.cpp:3636-3696`, shape cells). Sandboxed modules refuse all three conversions
(`module_sandbox.cpp:121-123`, `host-state`), and the mesh refuses them
(`opcode_table.hpp:367-375`), so a sealed or sandboxed program cannot make a route either.

### 15.2 Routes, each a failing test today (written first, red, in S1)

Every sketch uses `tests/xuzz/closure_reuse_witness_test.cpp` (new), one closure made first so the
`d.vql.epoch` dimension exists (section 14.1), and asserts the *named* refusal at the end.

- **R1, kept across a settle.** Query 1 returns `IntOfCell($f)` as a data cell; settle copies the
  `Int64` out unchanged while `$f`'s root is re-minted or dropped. Query 2 makes a different
  closure `$g` (it lands on the freed number: assert `intOf($g) == kept`), then `CellOfInt(kept)`
  then `ApplyClosure`. Today it runs `$g`; required: refuses by name, never runs `$g`.
- **R2, kept across a collection.** `$f` above the reclaim floor, a number held in a cell below it
  (pinned). A reclaim moves `$f` to a lower number (`Reclaimed::moved`, `refreshClosureWitnesses`
  takes the new box), and the next `CreateClosure` takes the number `$f` left. Same assertion.
- **R3, the slot's content.** `CreateClosure` into slot `S`; `Copy`/`BoxScalar` the slot's value
  into data cell `D`; settle; release the closure; mint another; `CellOfInt(D)`. Today `D` holds
  the number (`:1285`). Required: `D` holds a reference, so it is re-pointed or refuses.
- **R4, `CheckClosureCall`'s handle** (`:1412`): the same as R3 through the checked-handle slot.
- **R5, promote and reload.** `IntOfCell($f)` kept as data, `promote`, save and reload: the number
  now names whatever base cell sits there, and a base cell is `Fresh` by definition
  (`ArenaManifold::freshness`, `arena_manifold.cpp:2595`), so it can be another closure root.
  Required: refuses (a base cell is not reused, but the number was never a base number).
- **R6, `ApplyLens`** on a lens root named by such a number (the lens root is a closure root,
  `vortex_apply_lens.cpp:44-77`): same assertions, read and write.
- **Controls that must stay green:** a reference holder, an `env_` variable, a `hostRoots_` entry,
  a module callable and a Link-held closure all survive release, move and re-mint and run the
  *right* closure or refuse (the table above, one test each); a legitimate `$f` applied twice.

### 15.3 Options, priced

All costs are against the apply path of `applyClosureValue` (`vortex_closures.cpp:1505-1560`, one
epoch read plus `witnessHolds`, section 14.3), the conversion ops, and collection.

**(a) A closure is never a bare integer: refuse the two conversions at the root.** `IntOfCell`
refuses a closure value root, `CellOfInt` refuses a number whose cell is one, both by name, using
the claim test `closure_witness.cpp` already has (`isClosureValueRoot`, made public). Hot path: the
apply path is untouched; each conversion op adds one link read (`arena.linked(cell, claim)`, a
link-vector scan of a handful) and no extra `consumeWork`; the dynamic view dispatch runs
`CellOfInt` per step site (pin about 57 ops, `vm-restoration-coordinator-plan.md`; op count
unchanged, wall time to be measured and re-pinned in the commit, not assumed). Memory: none.
Collection and compaction: untouched (no holder exists). Export and promote: nothing to carry, so
R5 has no source. Mesh, vagent: unchanged (all three conversions are already refused there); no
arity change. Format: none. Recursion: `Self` is the `application.handle` after the check
(`vortex-closure-recursion.md` section 3.3) and stays a reference to the same cell.
*Not enough alone:* it closes R1, R2, R5, R6 at their source but not R3 and R4, where the number is
the slot's own content and no conversion op runs.

**(b) Closure slots are references (the held-in-reserve answer A of section 4.1).** `CreateClosure`
and `CheckClosureCall` write `CellValue{CellReference{*value}}`; `writeCellReferences` already
publishes it as an `OpHandle` cell (`vortex_vm.cpp:678-689`). Hot path: the same single cell write
with another value kind; `forEachResultCell` reads `cellReferences_` first as before. Memory: none
(the slot cell exists). Collection: a closure result slot now keeps its root alive and is
re-pointed by reclaim and copy-out (the reference-cell rule, `arena_manifold.cpp:2994-3000`), which
is what a held result should do; a program's own slot is released with the program as before.
Export: the slots a program writes at run time are not exported, no fixture holds a closure
(section 14.1), so no regeneration. Mesh and vagent: unchanged. Closes R3 and R4 and makes the
content copy a reference copy. *Not enough alone:* it does not stop `IntOfCell` (R1, R2).

**(c) Integer plus epoch, a fat handle, only where an integer leaves the reference world.** A new
`CellOfWitnessedInt` taking the number and the recorded epoch (or `IntOfCell` returning a pair on
two cells), refusing by name on `witnessHolds`. Hot path: none on apply. Cost: a new opcode, so a
row in `opcode_table.hpp` and `opcode_tables_agree_test`, a mesh refusal row, a vagent/sandbox
`host-state` row, an export row (the constant-operand refusal, `program_export.cpp:395-409`), and
a refusal of the bare `CellOfInt` on closures anyway or nothing is closed. It generalises to every
cell (views and shapes already do this by hand, W1/W2), which is a real benefit and a separate card.
Format: a new kind is appended, no layout change, no bump. **Held in reserve: priced, not
recommended**, because nothing in the tree needs a closure number at all (section 15.5, Q1).

**(d) The per-slot epoch of section 14.1, re-priced.** Unchanged verdict, now with a reason in
numbers: a slot is rewritten by every opcode that writes it, so a box beside it goes stale on a
legal overwrite or costs a clear on the hottest path; and after (a)+(b) no slot holds a closure
integer to put a box beside. Refused again.

**(e) Generational numbering or quarantine of released closure numbers.** A number never reused in
an arena epoch needs the cell kept as a tombstone, which is exactly what `release()` exists not to
do (O(trail), `arena_manifold.hpp:206`), and reclaim exists to compact. A ceiling users work around
(memory: no ceilings). Refused. (Bit-packing the epoch into the upper 32 bits of the `Int64`, which
`CellRef`'s width permits, is refused with it: the owner's rule is cells and dimensions, not packed
scalars, and it gives one cell two numbers, which `CellOfInt`'s canonical-birth rule exists to
prevent, `vortex_vm.cpp:931-938`.)

**(f) Reclaim refuses while an integer could name the root (conservative scan).** An `Int64` cell
is indistinguishable from any other integer, so the scan is "every `Int64` equals some live closure
number": O(arena) per collection with false pins on ordinary data, and it cannot cover `release()`
(a rollback, not a decision) or a number held outside the arena. Refused.

**(g) Make `ApplyClosure` accept only a reference slot.** The slot kind check is cheap, but a
reference *to the number's cell* is what `CellOfInt` produces, so the number and the reference are
the same fact after conversion; it moves the problem and breaks the VQL stream path
(`compile_call.cpp:270-335`, a stream of cells). Refused.

### 15.4 Recommendation: (a) with (b); (c) not now

A closure is a reference everywhere the VM can see it and refuses to become a number. That makes
section 14's box sufficient: with no integer to hold, the box's check at apply, capture, lens use
and export covers the one thing it was built for (a cell made over under a *reference* path:
arena assignment, a forged `d.vql.epoch` box, a hand-built root) and the re-mint case has no
holder. It is two small VM edits and one claim test, against a new opcode for something no code
needs. The cost of the refusal is that a program can no longer smuggle a closure through a number;
nothing in the tree does (Q1 audits it by running the suite refusal-first).

Approval items, **none taken**; each is a core change and needs its own approval:

1. **`IntOfCell` refuses a closure value root** (`vortex_vm.cpp:941-985`; wording and
   `opcode_kind.hpp:230-241` comment). Justification: it is the only producer of a bare closure
   number; refusing at the source is cheaper and total, where per-holder witnesses are neither.
2. **`CellOfInt` refuses a number naming a closure value root** (`vortex_vm.cpp:881-939`).
   Justification: a number can also arrive from arithmetic, a constant or a loaded store (R5), so
   the source refusal alone leaves forgery; a closure cannot be conjured from an integer.
3. **`CreateClosure` and `CheckClosureCall` write their result slot as a `CellReference`**
   (`vortex_closures.cpp:1285`, `:1412`): section 4.1's answer A, held in reserve by A-AM2, now
   needed because a slot's content copies out as a number (R3, R4). A-AM2's own stop condition
   ("a measured case needs it") is met by R3.
4. **Make `isClosureValueRoot` public** (`closure_witness.hpp`). Not a core change; listed so the
   header edit is not a surprise.

Not requested: item (c)'s opcode, any change to `ArenaManifold::release` or reclaim, any new
dimension, any ops format change. The card stops and reports if S1 finds a legitimate closure
number (Q1).

### 15.5 Tests, acceptance, staging, size

**Acceptance.** R1 to R6 red before, green after, each asserting the *named* refusal and that the
second closure never ran (a counter closure, as `closure_witness` tests do). The controls of 15.2
stay green. `vortex_closure_test`, `held_closure_test`, `arena_closure_move_test`,
`vortex_cell_int_test`, `vortex_epoch_of_cell_test` and the W1/W2 view tests pass unchanged except
where one used `IntOfCell` on a closure root (then it is rewritten to hold the reference and the
removal is named in the commit). The `vql-rank-benchmark` and the view dispatch op-count pin are
re-run and the figures recorded in section 15.6 on landing.

**Staging**, each a commit that builds and passes:

1. **S1** the six red tests (marked `DISABLED_` with the reason) and the controls.
2. **S2** item 3 (slots are references) with R3, R4 green; measure `vql-rank-benchmark`.
3. **S3** items 1, 2, 4: the two refusals, R1, R2, R5, R6 green; re-pin the view dispatch.
4. **S4** comments (`opcode_kind.hpp`, section 14.2's "does not catch" paragraph points here)
   and results appended as 15.6.

Size: **S** (about 120 lines of code, 300 of tests). Format: **no bump** (no layout, kind or
fixture changes; the closure slots are run-time values and no fixture holds a closure). It composes
with PATCHHEAD's 10 and REC1's possible 11 without touching their hunks; the only shared file is
`vortex_closures.cpp`, at two lines `closurerec` does not edit for behaviour (`Self` is read from
`application.handle` in `applyClosureValue`, not stored).

### 15.6 Open questions for the owner

1. **Does any program legitimately hold a closure as a number?** The grep says no; S1 will run the
   suite with the refusals in first. If something does (an FFI or module host passing `Handle`
   bits), (c) is the answer for that case only, and the card stops and reports.
2. **Roots only, or every claimed runtime object?** Descriptors, frames and lens records are also
   claimed cells. Only the root is ever applied from a number, so this card refuses roots; refusing
   all is a one-line change if the owner prefers the simpler rule.
3. **A general `CellOfWitnessedInt` for every cell** (views, shapes, paths, data) is a better
   answer to "numbers are unprotected" than per-type boxes; it is a separate card, not this one.
4. **Descriptor cells named by a `CreateClosure` input constant** are program cells released with
   the program; confirm no host keeps a descriptor number across a collection (module ABI,
   `module_runtime.cpp:3762`).
5. **vlace data cells**: confirm by test that a closure stored in a data constructor is a `Link`
   or reference (read from `lower_data.cpp`, not run), so it is in the safe row.

### 15.7 Owner rulings, 2026-12-17 (recorded before the build)

The four approval items of section 15.4 are **approved**, and question 2 of section 15.6 is
answered: the refusals cover **every claimed runtime object**, not only closure roots.

1. `IntOfCell` refuses a runtime object. **Approved.**
2. `CellOfInt` refuses a number that names a runtime object. **Approved.**
3. `CreateClosure` and `CheckClosureCall` write their result slot as a `CellReference` (A-AM2).
   **Approved**, and the same reasoning extends to any other opcode that creates a runtime object
   and leaves a bare-integer result slot: it writes a reference too.
4. The root predicate is public. **Approved.** It is generalised from `isClosureValueRoot` to the
   arena's own runtime-object claim (`zigzag::runtimeObjectOf`, `arena_copy_out.hpp`, the claim
   ARENAMOVE introduced): a cell is a runtime object when it carries the `d.runtime-object` claim
   edge in either direction, or the reserved probe text.

**Which kinds that is**, read from the cells that link `d.runtime-object` (`git grep` of the claim
dimension's writers): the closure value root (`VORTEX_CLOSURE_VALUE/1`, which is also what a lens
root is: `ApplyLens` reads it), the closure descriptor (`makeClosureDescriptor`, its kind cell
`closure-descriptor`), and the bindings descriptor (`makeBindingsDescriptor`,
`VORTEX_BINDINGS/1`), plus the shared tag cell each of them links to (the claim edge's other end).
Frames, cursors, views, shapes, paths and the VM's cell-keyed tables carry no claim edge: a frame
descriptor is a cell on `d.vortex.frame`, a view, shape or path handle keeps its own epoch box on
`d.vql.epoch` (W1/W2), and the tables are C++ state renamed with the cell. They are not runtime
objects in this card's sense and their numbers are unchanged.

The reference rule: a *reference* to a runtime object is not refused (it follows the cell), only a
bare number. So `CellOfInt` over a `CellReference` is still the identity on it.

### 15.8 Results (built, 2026-12-17)

Four commits on `reusewitness` after the rulings: S1 (`isRuntimeObject`, the routes red and
`DISABLED_`), S2 (slots are references), S3 (the two refusals, routes enabled), S4 (this section and
the comments). No format bump (ops format stays 10); no new opcode, dimension or fixture.

**What changed.** `zigzag::isRuntimeObject(arena, cell, claim)` (`arena_copy_out.hpp`) is the one
public predicate; `runtimeObjectOf` asks it. `IntOfCell` refuses any cell for which it holds;
`CellOfInt` refuses a *number* naming one (a reference operand is the identity, as before). Both
refuse by name ("... is a runtime object ..."). `CreateClosure` and `CheckClosureCall` write a
`CellReference`. The other creators of a runtime object do not leave an integer result slot:
`makeClosureDescriptor` and `makeBindingsDescriptor` are host calls whose cell is consumed as an
*input* operand (`CreateClosure`'s descriptor, `RestoreBindings`), and a lens root is a closure
value made by `CreateClosure`. So the two opcodes are the only reference-slot changes.

**S1: the suite run refusal-first.** With both refusals in, the whole of `xuzz_test` and
`zigzag_test` passes: nothing in the tree converts a runtime object to or from a number (question 1:
no legitimate holder through the two opcodes). The scan for integers that name a closure found one
thing that is *not* a conversion: vlace's lowering embeds the closure root of a top-level function
and descriptors as **constant operand cells** (`topLevelOperand`, `CreateClosure`'s descriptor
input). They are program cells, read directly by `ApplyClosure` and `CreateClosure`, released with
the program, and an integer naming a runtime object that crosses a copy-out is already refused by
`CopyOut` (`RuntimeObject`). They are not data cells and need no change here; a card that wants
them as references (so a program could be moved as a unit) is a separate decision. The vlace data
test confirms a closure in a data value is reached by links, with no Int64 data cell naming it
(question 5).

**Not done.** `vql-rank-benchmark` stops before it measures ("compiled rank query has unexpected
result register count: 0"; not caused by this card: it never reaches a closure opcode), so no
figure is recorded for it; the view dispatch op-count pin passes unchanged.
