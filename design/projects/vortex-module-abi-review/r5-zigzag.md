# Round 5 critique: Xanadu/ZigZag Purist (vortex-module-abi.md)

Paths below are relative to the repo root. Line numbers for the target are
`design/vortex-module-abi.md` (revision 5) unless a path is given. `Z/` is
`apps/common/xanadu/zigzag/`, `V/` is `apps/common/xanadu/vortex/`, `X/` is `apps/common/xanadu/`.
Tally: 0 BLOCKING, 2 MAJOR, 4 MINOR.

Focused round: only BLOCKING and MAJOR findings, then at most five MINOR bullets. No refused item is
re-raised. The `W` rules, the journal, and the structural-output writes below are new evidence
against revision 5's text, not a restatement of a refused ask.

## Status of previous BLOCKING/MAJOR findings

- R4.1 (the digest hashes values that an invocation writes): PARTLY. The set `W` is defined (lines
  478-499), a `W` cell hashes without its value (line 490, 502), `verify` refuses a valued `W` cell
  (lines 490-492, 589), "immutable" is reworded, and §16.1 has the export row (line 3102). That
  removes the value from the digest. It does not make a module that has run "again its published
  bytes" (line 494), for two reasons: a structural output writes edges into a `W` cell (MAJOR 1),
  and the call-end journal does not record scalar writes (MAJOR 2).

Round-4 MINOR 1 to 5 are applied: `S_copy` names the three manifest rows and the record fields
(lines 435-440); a foreign opcode cell is `Unresolved` (§6.4 "Where the walk stops"); `home` is
stated for link and reference edges; `verifyAndLink` returns the existing handle (lines 605-608);
`role` is defined and the walk is iterative (lines 445, 504-505).

## Results of the six re-audit points

- **`W` and empty hashing.** The static definition is read from the right places for output wings
  (`V/vortex_core.cpp:556-573`) and the entry's input wings (`V/vortex_stdlib.cpp:822-850`). The
  value is dropped from the hash, so a value written by a call cannot change the id. Edges are still
  hashed, and execution writes edges (MAJOR 1).
- **Verify refusal and digest stability.** Refusing a valued `W` cell at publication is sound: it
  makes a seeded cell a visible refusal. The digest is stable across a call only when the call
  writes values to `W` cells and nothing else, which the VM does not guarantee (MAJOR 1). An export
  after a call can still fail its own `verify` (MAJOR 2).
- **Emptying `W` after calls.** Writing a cell empty touches no link, so the topology that was there
  stays. That is the problem for the three ops whose writes are links (MAJOR 1). The value rows are
  emptied only where the journal sees the write (MAJOR 2).
- **Source-mutating ops.** `W` item 3 names the static first input. The VM writes the cell that
  input resolves to (MAJOR 1).
- **§7.14 regions and call-end unlinking.** The region and floor argument matches `reclaim`'s
  refusal rule (`Z/arena_manifold.cpp:2947-2967`). Unlinking the pool cursor's non-rank links and
  the foreign cursors keeps the 2-degree invariant: each unlink is a same-dimension rank removal or
  a single `unlink`, and `V/vortex_vm.cpp:687-700` already uses the idiom. Edge cases are MINOR 2
  and MINOR 3.
- **Whole topology, fan-in.** None in the static topology. Plural records are `+d.step` chains,
  shared targets are per-referrer reference cells (values, not links), and the back-edges to `M` are
  one per dimension. One run-time overwrite exists: a second run of `New` with a bound output
  re-links that cell and evicts its earlier neighbour (see MAJOR 1). That is eviction of data, not a
  fan-in in the module's own topology.

## BLOCKING

None.

## MAJOR

### 1. (§6.4, lines 478-499; §7.14, lines 1987-2009) Structural outputs write edges into `W` cells

Full title: `New`, `Clone`, and `Linked` write their bound output by linking, so a `W` cell gains
edges that the digest hashes, that "emptying" cannot remove, and that the closure walk then follows
into runtime data. `W` item 3 also names the wrong cell.

**Problem:** §6.4 treats a `W` cell as a place where a call writes a value (items 1 and 2, "the VM
writes it in `writeCellReferences` and `writeOutput`", lines 481-484). Three opcodes do not publish
that way. Their descriptors say `OutputPublication::Structural`, "New/Clone/Linked's bound output is
their structure", and the VM's publication step skips `writeOutput` for them. The op instead links
the bound output into the graph:

- `New` with a bound output calls `core_.setLink(*c, d, neg, fresh)`, so `fresh`, a cell of `W`,
  gets a link to the subject's rank.
- `Clone` links its bound output onto the source's `+d.clone` rank.
- `Linked` builds a `+d.grab`/`+d.step` chain of reference boxes under its bound output head, so a
  `W` cell has a new `+d.grab` edge to cells the call minted.

Consequences against revision 5's own claims:

1. The record hashes `(index, slot, edges)` for a `W` cell (line 490, 502). After a run the cell has
   an edge it did not have at publication, so the recomputed `ModuleId` changes. This is R4.1 again,
   through edges instead of values.
1. The walk follows every link edge except `d.stdlib` and `d.dims` (lines 449-450). From a run `New`
   output it reaches the subject's whole rank (agent state), and from a run `Linked` head it reaches
   every box and member. Those cells enter `S`, the closure bound (line 475), and `S_copy`. Export
   then copies runtime data into the package.
1. "A module that has run is again its published bytes" (lines 493-494) and the §16.1 claim that
   "every cell of `W` is empty between calls" (line 3097) are false for these cells. The call-end
   repair writes a value empty (lines 1992-1998) and unlinks cursors (lines 2000-2009). Nothing
   unlinks a `W` cell.
1. A below-floor `W` cell that links to a cell the call minted makes `reclaim` refuse with
   `LinkedFromOlderCell` (`Z/arena_manifold.cpp:2947-2967`). Every collection then declines and
   pushes a region (lines 1978-1981), so the "stays flat" retention test (line 3097) fails for the
   frontends that emit these forms.
1. A second run of `New` with a bound output links `fresh` again and evicts its earlier neighbour
   (2-degree). Only the append branch has a guard.

Frontends do emit the bound forms. VAgent binds the fresh cell of `New` and the head of `Linked`
(`X/vagent/compiler.cpp:1267-1274`, `:1734-1738`), and §11.3 and OAF-16 export VAgent modules. VQL
and VPL emit the output-less form and read the minted cell back with `Link`
(`X/vql/compile_selector.cpp:100-110`, `X/vpl/graph_emit.cpp:398-413`).

**Item 3.** The static first input of a source-mutating op is not the cell the op writes. The VM
takes `resolveCell(inCells, inputs, cellReferences_, 0, ...)`, which returns the referent when the
slot has a `cellReferences_` entry (`V/vortex_vm.cpp:194-214`; `mutationSubject` at `:4980-4988`).
For a register subject the walk cannot know the referent, and the register is already in `W` by item
1\. For `Link`, `Break`, `New`, and `Splice` the write is also a link, not a value, so the journal's
"write the key's cell empty" (line 1996) does not apply, and line 1998 says the write is not
journaled at all.

**Evidence:** Lines 449-450, 481-488, 490-494, 1976-1980, 1992-2009, 3097. `V/opcode_table.hpp:190`
(the `Structural` comment), `:653` (`New`), `:696` (`Clone`), `:1290` (`Linked`);
`V/vortex_vm.cpp:4100-4140` (`New`, including `setLink` of the bound output at `:4137` and the
single-use refusal "compile a fresh executable" at `:4118-4124`); `:4209-4235` (`Clone`);
`:3743-3830` (`Linked`, which unlinks old boxes and builds new ones under `head`); `:5502-5507` (the
publication step skips `writeOutput` for `Structural`).

**Fix:**

1. Rewrite `W` item 1 to say that for an op whose `outputPublication` is `Structural` the bound
   output is written by linking, and split `W` into value cells and **structural** cells.
1. `verify` refuses a bound output on `New` and on `Clone` (`Malformed`,
   `RefusalReason::MalformedDescriptor`). The VM already treats a bound `New` output as single-use
   (`V/vortex_vm.cpp:4118-4124`), and the output-less `New` followed by a `Link` read is the form
   VQL and VPL use. Record in §11.3 and OAF-16 that VAgent's lowering moves to that form
   (`X/vagent/compiler.cpp:1734-1738`).
1. `Linked` has no output-less form, because the head must exist. For its head: `verify` requires
   the cell to have no link edge at publication, and the journal notes the head so that
   `releaseResults` unlinks its `+d.grab` chain and the `+d.step` chain of boxes at call end (the
   public `unlink`, as `V/vortex_vm.cpp:3815-3825` already does on re-execution). The boxes are then
   garbage, no below-floor link remains, and the head is bare again.
1. Replace item 3 with: "a source-mutating op writes the cell its first input resolves to at run
   time. That cell is outside `S`, or it is a register of `W`. The walk does not try to name it."
   The export-time recomputation of the id is the check: a module whose op wrote one of its own
   cells fails with `IdentityMismatch`, which is refused and never shipped. Keep the sentence at
   line 1998 and say which refusal it is.
1. Add a §16.1 row: run a VAgent-shaped `New` with a bound output, a `Clone`, and a `Linked` under
   `Commit`; export; the recomputed `ModuleId` equals the recorded row, and `S` has the published
   cell count.

### 2. (§7.14, lines 1991-1998; PR-20, line 2885) The journal does not see scalar writes to `W` cells

Full title: `releaseResults` empties only keys the VM journals when it inserts into
`cellReferences_` and its sibling tables, but a scalar output erases its entry and writes the value
straight to the cell, so the common `W` case is never emptied.

**Problem:** Line 1992 to 1994 says the VM "journals every key it inserts into or overwrites in
`cellReferences_`, `streams_`, `iterators_`, `opcodeMap_`, `memoizedOps_`, and `cursorPC_`", and
line 1996 says `releaseResults` "empties the cells of `W` the call wrote, scalars included". PR-20
prices "a journal write at each insert" at about 20 sites (line 2885). A scalar, text, or boolean
output of an op does not insert. `writeCellReferences` and `writeOutput` do
`cellReferences_.erase(slot)` and then `core_.writeValue(slot, ...)`. The value sits on the `W` cell
and no table key names it. The journal never records it, so no call end can empty it. `VqlAdd`, the
§12 example, has exactly this shape: an Int64 sum in the module's output cell.

Consequences:

1. After a `Commit` call the module's output cell holds an Int64. Export copies `S_copy` with that
   value, and the destination `verify` refuses it: a valued `W` cell is `Malformed` (lines 490-492).
   The module that ran cannot be exported, and the loader refuses the exporter's own package. The id
   is still stable, because the value is not hashed, so the failure is at the package, not the id.
1. A later call reads a stale value from a cell that §6.4 and §16.1 promise is empty.
1. The retention row (line 3097) tests `Reference` outputs, which are inserted, and so it would not
   catch the scalar case.

The reference case is covered, because `writeCellReferences` inserts `cellReferences_[slot]` at
`V/vortex_vm.cpp:760`. The gap is the two erase branches only.

**Evidence:** Lines 1991-1998, 2885, 3097. `V/vortex_vm.cpp:744-750` (non-cell scalar: `erase`, then
`writeValue`), `:789-793` (`writeOutput` of a scalar: `erase`, then `writeValue`), `:760` (the
reference insert that is journaled). `V/vortex_core.cpp:293-315` (`writeValue` is the one funnel and
already calls a VM-installed `writeGuard_`).

**Fix:** Journal at the funnel, not at the table inserts. Give `VortexCore` a second VM-installed
observer beside `writeGuard_` that `writeValue` and the other `setValueBits` writes of a call call
with the written master. `journalNote` keys on it. That lists every value written during a call
(scalar, text, reference) and covers the `Linked` head of MAJOR 1. Say in PR-20 that the observer is
one more installed predicate in `V/vortex_core.{hpp,cpp}` and add the file to the register row.
Alternative: `instantiate` records the `W` cells of each module of the closure once, from the
`verify` walk, and each call end empties the `W` cells of the modules the call could reach. That
costs `|W|` per call and keeps the table journal as it is. Add a §16.1 row that runs a `WingRoutine`
with an Int64 output under `Commit`, then reads the output cell empty, then exports and re-imports.

## MINOR

1. **(§7.5, §7.14) The same `WingRoutine` entry can be invoked while one of its activations is
   open.** `beginScope` is legal above a stream (line 1207), and `invoke` there writes the same
   input wing cells and `outCell` as the open generator. The nested call's end then empties them
   (§7.14 item 1), so the suspended generator resumes with empty parameters. State a refusal (for
   example `Reentrancy` or a `Refused` reason) for an `invoke` whose entry has an open activation,
   or say a frontend must not do it.
1. **(§7.14, lines 2005-2009) The foreign-cursor tail is recorded at call entry.** A stream is open
   across calls, so a cursor the host spawns between two `pull`s lies past the recorded tail and is
   unlinked at `close`. Record the tail at each `pull` and `invoke` entry, or state that a host must
   not spawn a cursor while a stream is open.
1. **(§7.14, lines 1987-2015) A `Failed` call is in both lists.** It is "Returned or Failed" for the
   release steps and a truncating end for `forgetCallState`. The trail restores `W` values on a
   `Failed` call, and the foreign cursors are already truncated, so say which steps run for `Failed`
   and that unlinking a truncated cell is skipped (`contains`).
1. **(§6.4, line 485) "The input-wing targets of the entry op" is every wing target of that op.**
   `inputsOf` returns constants too, and `invoke` writes only `min(args, inputs)` of them
   (`V/vortex_stdlib.cpp:842-844`). Take the descriptor's declared input wings, or a constant on an
   entry op is refused as a seeded cell.

VERDICT: NOT CONVERGED
