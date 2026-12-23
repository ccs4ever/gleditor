# Round 4 critique: Xanadu/ZigZag Purist (vortex-module-abi.md)

Paths below are relative to the repo root. Line numbers for the target are
`design/vortex-module-abi.md` (revision 4) unless a path is given. `Z/` is
`apps/common/xanadu/zigzag/`, `V/` is `apps/common/xanadu/vortex/`, `X/` is `apps/common/xanadu/`.
Tally: 0 BLOCKING, 1 MAJOR, 5 MINOR.

Focused round: only BLOCKING and MAJOR findings, then at most five MINOR bullets. Refused sub-asks
(S2 the import position, S3 the `wing` pseudo-edge, S4 the `(ModuleId, origin)` pair) are not
re-raised. S3 is conceded: operand wings are `+d.grab` and `+d.step` slot chains
(`V/vortex_core.cpp:538-575`), so link edges reach each slot and `ref` reaches what it names.

## Status of previous BLOCKING/MAJOR findings

- R3.1 (one set `S` serves the digest and promotion): RESOLVED. §6.4 (lines 437-452) now has the
  digest set `S` and the copy set `S_copy`. `M` is the anchor and its header rows are copied and
  never hashed, so no row is both an input to the digest and its result. One enumeration gap in
  `S_copy` is MINOR 1.
- R3.2 (boundary references: no producer, and the relocation branch bypasses `followEdge`):
  RESOLVED. The import-boundary case is deleted (lines 474-479, §18). `followEdge` is consulted for
  a relocating handle's target (lines 703-711), checked against `Z/arena_manifold.cpp:3178-3188` and
  `:3243-3246`: a rejected target is not added to `seen`, so the later check refuses it. Two
  residues are MINOR 2 and MINOR 3.
- R3.3 (numbering visits links only): RESOLVED for structure. The order is total (lines 455-466):
  link edges by dimension text, `POS` before `NEG`, then one `ref` pseudo-edge. Every cell reached
  by link or `ref` has a position. The same audit found that the hashed values are not stable (MAJOR
  1).
- R3.4 (duplicate generations of one id cannot be addressed): RESOLVED. One id has one cell, the id
  is checked before any write (lines 586-594, 700-701), and `retire`, `instantiate`, and `lookup`
  address the id alone. The path consequence is MINOR 4.

Round-3 MINOR 5 to 8 are applied (§6.7 `unlink` and snapshot wording, the closure bound, the
capture-mode dimension deleted, the origin row stated as unverified at lines 322-323).

Results of the seven re-audit points:

- **Digest set and promotion set: separate.** `S` is hashed,
  `S_copy = S + M + header + manifest chains` is written (lines 445-452), and `followEdge` returns
  true exactly for `S_copy` members (lines 703-706). The header cannot feed the digest.
- **Module-cell back-edge: sound as a topology.** Every chain head has one `NEG` edge to `M` on its
  own dimension, `M` has one `POS` neighbour per dimension, and `M`'s own edges are not followed
  (lines 441-443, 470-471). No fan-in.
- **Boundary membership: decidable only for part of the cases.** See MINOR 2.
- **`followEdge` in the relocation branch: resolved.** By construction the target of a vouched
  handle is already in `S_copy`, so the new clause is a guard that fires only if the walk and the
  vouch list disagree (MINOR 3).
- **Numbering, reference and operand targets: deterministic in structure, unstable in value.** See
  MAJOR 1.
- **One id, one generation: sound.** The id is computed before any write (line 700), a duplicate
  returns the existing cell, and retire unlinks the one cell.
- **Whole topology, fan-in: none found.** Every plural record is a `+d.step` chain, every
  enumeration is a per-record scalar, every shared target is named by a per-referrer reference cell
  (a value, not a link), and the frame descriptor's self-link
  (`V/vortex_frames.cpp:132-137,160-169`) is a loop on one cell and not a fan-in. The two exports of
  one definition keep separate `+d.values` targets.

## BLOCKING

None.

## MAJOR

### 1. (§6.4, line 483; §7.6, line 1409) The digest hashes values that an invocation writes

Full title: The `ModuleId` hashes the value of every numbered cell, and `invoke`, `run`, and `pull`
write values into module cells, so the id of a module changes after it runs.

**Problem:** §6.4 emits `(index, value, edges)` for every numbered cell, where "the value is the
scalar, or the digest of the text bytes" (lines 483-484). The document also says published code is
immutable (lines 215, 562, 1908) and that a `ModuleId` "resolves to one immutable verified
artifact". The call entry then writes into the published cells. For a `WingRoutine`, `invoke`
"writes the actuals into the descriptor's declared input wings" (lines 1409-1410), a `Generator`'s
item goes to its `YieldPoint::outCell` (lines 1416-1417, 1960), and a `GraphEntry` writes its
`outputs`. Every instruction writes its output wing. Those cells are in `S`: they are the operand
targets that the `ref` pseudo-edge numbers. Their value is a runtime value, and a `Commit` scope
keeps it.

Consequences, each of which breaks a stated guarantee:

1. §6.9 step 2 says "the walk also yields the `ModuleId`" (lines 700-701), run over the source
   module, with no pristine requirement. Export from an arena after a committed call (lineage
   seeding, `exportModuleToStore`, and the other two roads) then computes an id that differs from
   the `+d.module.id` row. The promoted copy carries the old row and the new content, so the
   loader's recomputation (§6.8) refuses its own package as `IdentityMismatch` or
   `MalformedPackage`.
1. If the exporter writes the recomputed id instead, the destination compares it with the id on its
   rank (lines 586-594), finds none, and publishes a second generation of what is the same code. One
   id, one generation fails for the module that ran.
1. A dependent pins the pristine id (§6.5). After the run, the module on the rank no longer hashes
   to the id the dependent names.

The document asserts "Published code is immutable" while §7.6 specifies an in-place write to those
same cells, so two sections contradict each other and the digest follows the wrong one.

**Evidence:** Lines 215, 483-484, 562, 700-701, 1409-1410, 1416-1417, 1908, 1960.
`V/vortex_stdlib.cpp:826` and `:844` (`core_.writeValue(bindings.inputParams[i], ...)` and
`core_.writeValue(inCells[i], ...)` into the routine's parameter cells before `run`),
`V/vortex_stdlib.cpp:2519` (the item is rendered from `outCell` after the producing run), and
`V/vortex_core.cpp:538-575` (`bindOutput` makes the written cell an operand target, so the walk
numbers it).

**Fix:** Separate the code of a module from the state its calls write, in the digest and at verify.

1. Define the **written set** `W` of a module: every cell named by an output wing slot, every cell
   named by the input wing of an entry opcode of a `WingRoutine`, `Generator`, `Initializer`, or
   `GraphEntry` export, every `YieldPoint::outCell`, every `GraphEntry` output slot, and every
   operand named by an opcode that carries `sourceMutatingFrom` (`V/opcode_table.hpp:619-697`). The
   closure walk computes `W` from the cells it already reaches.
1. In §6.4, a cell of `W` hashes as `(index, slot, edges)`: its value is not hashed. Add a verify
   rule: a cell of `W` holds no value at publication (`valueKind` none), refused as
   `FaultKind::Malformed` with `RefusalReason::MalformedDescriptor`. An in-place accumulator that a
   frontend seeds is then a visible refusal and not a hidden digest input. The orchestrator should
   check VQL, VPL, and Vprolog emitters for seeded output cells before accepting this rule. If one
   seeds values, hash the seed as a separate constant cell that is copied into the slot, which is
   what a `Const` instruction already is.
1. Replace "Published code is immutable" (lines 215, 562) with "Published code is not rewritten;
   execution writes only the cells of `W`".
1. Add one row to §16.1: run a `WingRoutine` and a `GraphEntry` under a `Commit` scope, export the
   module, and check that the recomputed `ModuleId` equals the recorded row and that a second import
   into the first context writes nothing.

If the owner prefers that a call never writes a published cell, the alternative is a per-call copy
of the entry's wing cells in the call's cell range, which costs `|wings|` cells per call and changes
OAF-8's trampoline for wing routines. That alternative is more work than fix 1 to 4 and leaves
`GraphEntry` outputs unsolved.

## MINOR

1. **(§6.4, lines 448-450) `S_copy` omits three manifest scalar rows.** `S_copy` is "`S`, plus `M`,
   the module header (id, version, and origin cells), and the manifest record chains". The manifest
   part also reads `+d.module.format`, `+d.module.abi-min`, and `+d.module.abi-major` (lines
   292-296, 346). They are neither a header row nor a chain, so `followEdge` rejects them (`to` not
   in `S_copy`) and `promote` skips the link (`Z/arena_manifold.cpp:3738-3740`). The destination
   copy then fails its own digest recomputation. Name them in the `S_copy` sentence and say that the
   fields of each manifest record (arity, required, min-version) are included.
1. **(§6.4, lines 474-476) The "another module's cell" test sees only cells that link back to its
   module cell.** "Every record of a module reaches \[`M`\] through its back-edge" holds for chain
   heads and exported entries (`V/vortex_core.cpp:217-224` links the symbol to the entry, and the
   entry's `-d.values` reaches the symbol rank). It does not hold for a non-exported instruction
   chain (`assembleSequence` links `+d.spin` only, `V/vortex_vm.cpp:518-527`) or a frame descriptor
   (a detached self-linked cell, `V/vortex_frames.cpp:132-137,160-169`). A reference into another
   module's helper frame is therefore absorbed into `S` and copied, and neither `Unresolved` (line
   477\) nor the §6.5 rule that code never holds a dependency's cell (line 523) fires. A reference to
   a dependency's exported entry is caught. Add a rule that the op enumeration decides ownership of
   instruction cells: a reached cell with an opcode value that this module's op enumeration does not
   name is `Unresolved`. A foreign leaf constant is copied, and §6.4 can say so. No `d.module.*`
   change is needed.
1. **(§6.4 lines 470-472, 485-486; §6.9 lines 703-715) Handling of `home` and the new clause need
   one more sentence each.** A link edge to `home` is hashed as `(dimension, ±1, home)`, yet the
   predicate returns true only for `S_copy` members, so `home` is rejected and the edge is not
   written; the copy then hashes differently. No cell of the walk links to `home` today, so state
   that none may, and refuse one as `Unresolved`. A reference cell naming `home` has no index, so
   give its form `(role, home)`; and say plainly that such a module is unexportable from a base-less
   arena (line 715), because `home` is ephemeral there. Also say that the relocation-branch clause
   of PR-7 is a guard: the target of a vouched handle is in `S_copy` by construction, so its refusal
   fires only when the walk and the vouch list disagree.
1. **(§6.7, lines 589-591) A second path for equal bytes cannot be resolved.** "The existing cell
   keeps its path" is right for identity, and §6.1 says the path is "a label bound at publication"
   (lines 298-300). `lookup(set, path)` for the dropped path then misses, and a source `import` of
   that path reports a missing module. Say so in §6.7 and have `verifyAndLink` return the existing
   handle with the path it actually has, so the frontend can report the mismatch and not a missing
   module.
1. **(§6.4, lines 457-460, 485-486) The `role` input and the walk's recursion are unspecified.** A
   reference cell hashes as `(role, index)`, and the role table is "data in the module subsystem"
   (line 391) that the document does not give. Define `role` as the dimension text of the edge the
   cell was reached through, or `slot` for an operand slot, so two implementations hash alike. State
   that the depth-first walk is iterative: `+d.symbols` and `+d.step` chains can hold as many cells
   as `vortex.module.max_closure_cells`, and a recursive walk would reach the call-stack limit
   before the setting.

VERDICT: NOT CONVERGED
