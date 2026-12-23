# Round 6 critique: Xanadu/ZigZag Purist (vortex-module-abi.md)

Paths below are relative to the repo root. Line numbers for the target are
`design/vortex-module-abi.md` (revision 6) unless a path is given. `Z/` is
`apps/common/xanadu/zigzag/`, `V/` is `apps/common/xanadu/vortex/`, `X/` is `apps/common/xanadu/`.
Tally: 0 BLOCKING, 4 MAJOR, 4 MINOR.

Focused round: only BLOCKING and MAJOR findings, then at most five MINOR bullets. No refused item is
re-raised. The refused sub-asks S1 to S3 (bound `New`/`Clone` refusal, `Linked` unlinking, and a
`VortexCore` observer or journal) stand, and none of the findings below depends on them. The §18
rejection of a run-time write guard also stands: the link writes are spread over about 19 direct
`arena().link` sites in `V/vortex_vm.cpp`, so MAJOR 3 asks for a narrower control.

## Status of previous BLOCKING/MAJOR findings

- R5.1 (structural outputs write edges into `W` cells): RESOLVED. `W` is deleted. For shared code
  `verify` now refuses a bound `New` or `Clone` output, a `sourceMutatingFrom` subject, and any
  `Linked` that is not a local of the frame (lines 497-501), so `New`, `Clone`, and `Linked` link
  only frame backing cells or call-minted cells. For image code the links land on image cells (line
  495). `Linked` reads `core_` wings (`V/vortex_vm.cpp:3750-3751`), so refusing it in a frame is
  correct. Residual gaps are MAJOR 2 and MAJOR 3 below.
- R5.2 (the journal does not see scalar writes): RESOLVED by deletion. Nothing is emptied after a
  call, so no write needs to be seen. The writes to image registers persist by design (line 495).

Round-5 MINOR 1 to 4 are applied or moot: `ActivationOpen` is stated (lines 660-661, 1457-1459); the
foreign-cursor tail is recorded at `invoke` (§7.14 "Foreign cursors"); `Failed` is a truncating end;
the input-wing sentence went with `W`.

## Results of the six re-audit points

- **Published code immutable and digest-stable.** For the cells a call writes through its own output
  wings and mutation subjects, yes: `InvokeFrame` mints a backing cell per local and
  `inputsOf`/`outputsOf` redirect to it (`V/vortex_frames.cpp:429-455,618-625`), and the static rule
  makes a non-local write a refusal. It is not stable in two cases: a `Call` callee body is not
  checked (MAJOR 2), and the ABI itself hands out references to published cells (MAJOR 3).
- **Image provenance and fan-in.** An image is a private import, so it adds no edge to the template
  and no fan-in: each cell is minted by the importer (`V/vortex_stdlib.cpp:3694`) and each link is a
  pair copied from the scratch store. The copied header carries the `+d.module.id` and
  `+d.module.origin` rows, so the id and the author's `GlobalOpRef` survive. Provenance to the
  template is the id row and a registry entry, not a cell (MINOR 1). The image cannot be built at
  all from a base-resident template (MAJOR 1).
- **Linking writes confined.** `New`, `Clone`, and `Linked` are confined to locals and image cells
  where the check runs. The check does not run over a `Call` callee body (MAJOR 2).
- **Static check and the residual `IdentityMismatch` hole.** The hole is wider than "a subject a
  program computes" (MAJOR 3).
- **Image symbol ranks for VAgent graft/learn.** The rank rewrite itself is sound: `graft_*` unlinks
  a symbol with `unlinkRank` and appends at `rankTail` (`X/vagent/genesis.cpp:335-355`), the same
  verbs on the image's `M`. The instance registry and the manifest rows do not follow it (MAJOR 4).
- **Whole topology, fan-in.** None. Plural records are `+d.step` chains, shared targets are
  per-referrer reference cells, the origin is one row per module, the image is a disjoint copy, and
  the `d.stdlib` rank holds one cell per `ModuleId`. No revision-6 text adds a many-to-one link.

## BLOCKING

None.

## MAJOR

### 1. (§6.7 lines 652-661, §6.9 lines 751-773, §7.10 line 1941) An image cannot be built from a base-resident template

Full title: `instantiate` promotes `S_copy` into a scratch store, but `promote` copies only
ephemeral cells, so a module published into a store (a base cell) yields an empty scratch store and
the image refuses `NoModule`.

**Problem:** §6.7 says `instantiate` "promotes the module's `S_copy` into a scratch store and
imports it" (lines 654-656), with no case split. The central durable path is a module a context sees
as base cells: the loader promotes the closure into the store and writes one `setLink` (lines
603-613), and §7.10 says "a published module that is base-resident (promoted into the store) costs a
context nothing" (line 1941). `promote` does not copy a base cell. It expands only ephemeral cells
and held shadows; any other cell is a read-through endpoint (`Z/arena_manifold.cpp:3171-3179`). In
the mint loop a non-ephemeral cell is mapped to itself and minted nothing
(`Z/arena_manifold.cpp:3421-3425`), and only ephemeral cells reach `out.cells`
(`Z/arena_manifold.cpp:3617-3622`). So the root `M` of a store-published module maps to itself, the
scratch store keeps its genesis cells, and the importer finds none: `order.empty()` returns
`LibraryImportRefusal::Reason::NoModule` (`V/vortex_stdlib.cpp:3672-3675`). Every image-class export
of a store-published module (every VAgent module, every `GraphEntry`, wing-bound
`Routine`/`Generator`, `Initializer`, and `Fragment`) then fails `instantiate`. An arena-resident
template (cells minted ephemeral) works, which is why the argument from "the importer and the
held-closure precedent" (r5-disposition §11) does not surface it. The importer also reads text
through `srcManifold.textOf(srcRef, srcStore)` (`V/vortex_stdlib.cpp:3693`), so the source it needs
for a base module is the base manifold and store, not a scratch store.

**Evidence:** Lines 603-613, 654-661, 751-773, 1941-1945. `Z/arena_manifold.cpp:3171-3179`,
`:3421-3425`, `:3617-3622`; `V/vortex_stdlib.cpp:3672-3675`.

**Fix:**

1. Split the instance-image step in §6.7 by where the template lives. For an arena-resident template
   (ephemeral cells) keep the promote and import.
1. For a base-resident template, import from the base without a scratch store: factor the second
   half of `importModuleFromStore` (the cell loop, the handle re-aim, the link loop, from
   `V/vortex_stdlib.cpp:3687-3751`) into
   `importCells(const Manifold &src, const Store &textSource, std::span<const CellRef> order)`,
   where `order` is `S_copy` from the §6.4 walk. The image then copies exactly `S_copy` and nothing
   else. This is part of the PR-7 importer change, which already covers `:3553-3791`; say so in the
   PR-7 row and in OAF-11.
1. Add to §16.1 "Serialization" the case: instantiate an image-class module from a store-published
   module (base cells) and from an arena-built one, and run the same entry on both.

### 2. (§6.4 lines 502-505) The frame rule "stopping at a callee" leaves `Call` bodies unchecked

Full title: a frame's ops are walked "along spin and control-target edges, stopping at a callee",
but `Call` is a control-target edge, its callee runs under the frame's activation, and a callee
output that is not a frame local is written in place on a published cell.

**Problem:** Line 502-503 defines the ops of a frame as those reached from its entry by spin and
control-target edges, "stopping at a callee". The same phrase "along spin and control-target edges"
is used for `haltOp` reachability at lines 1472 and 2290, where `Call` must be followed. `Call` is a
control target with `transfers = true` (`V/opcode_table.hpp:729-730`), and its body runs inside the
caller's activation. The redirection covers only the innermost frame's `localBacking`: any other
slot passes through `runtimeSlot` unchanged (`V/vortex_frames.cpp:429-436`). So a subroutine called
from a frame body with `Call`, whose ops output into cells that are not in the frame's `locals`,
writes published cells in place, and the static check never sees its ops. The tree already has this
shape. VQL's dynamic-view routines are subroutines emitted "on a chain of their own" with fixed
slots made by `arena.makeCell()` (`X/vql/compile_view_steps.cpp:109-118`) with
`compilingFrameDefinition_ = false` (`:116`), so `emitOutput` does not add those slots to
`frameMutableSlots_` (`X/vql/compiler.cpp:207`), and `finalizeNativeFrame` therefore does not make
them locals (`X/vql/compile_call.cpp:962-974`). A def whose body steps a view calls them with
`emitCallRoutine` (`X/vql/compile_view_steps.cpp:72-75,487`). The call-site `Value` writes
(`emitWrite`, `:77-84`) are in the frame body and are caught; the routine bodies are not. If the
text is meant to follow `Call`, the VQL def is a visible refusal (and OAF-14's first step must list
it as a coverage loss). If it is meant to stop, the published slots are written at run time and only
export notices.

**Evidence:** Lines 502-505, 1472, 2290. `V/opcode_table.hpp:729-730`;
`V/vortex_frames.cpp:429-455`; `X/vql/compile_view_steps.cpp:72-84,109-118,487`;
`X/vql/compiler.cpp:207`; `X/vql/compile_call.cpp:962-974`.

**Fix:** Replace "stopping at a callee" with: "A frame's ops are those reached from its entry by
spin edges and by control-target edges, including `Call` and `Choice` targets. The walk stops at
`InvokeFrame`, `ApplyClosure`, `RunCall`, and `RunResume`, whose callee is a frame, closure, or
fragment that `verify` checks as its own export or definition. Every frame descriptor in `S` is
checked, whether or not it is exported." Add the VQL view-routine case to OAF-14's first step as an
expected refusal or a fix to `finalizeNativeFrame`, and a §16.1 "Serialization" row: a frame body
that `Call`s a subroutine whose output is a non-local is `Malformed{WritesPublishedCode}`.

### 3. (§6.4 lines 505-509, §7.3, §9.5 line 2424) The ABI hands out aliases to published cells, so the residual hole is reachable without a program bug

Full title: `readExport` of a `Data` or `View` export returns a `Reference` to a cell of `S`,
`invoke` accepts any `Reference` as an actual, and a frame op writing through its parameter passes
the static check and writes the published cell; the mismatch is found only at export.

**Problem:** Lines 505-509 call the residual hole "a local that holds a run-time reference to a cell
of `S`" and "a mutation subject that a program computes". The hole is not limited to computed
subjects. A `Data` export is "an immutable scalar or cell tree read with `readExport`" (line 2424),
`readExport` returns a `Value` (line 1056), and a `Value` may be a `Reference` to a cell (line
1118). The host passes it as an actual to a `Cell` port (line 1410). `InvokeFrame` stores it as the
parameter's `cellReferences_` entry (`V/vortex_frames.cpp:671-673`), and a mutation subject that is
that local resolves to the referent (`V/vortex_vm.cpp:194-203,4980-4983`). The op's first input is a
local, so the static check passes. The write lands on the published `Data` cell, in this context,
with no program error: VQL assigns through a parameter by design. After it, the context holds a
generation whose cells differ from its `ModuleId` row. Nothing checks that until an export.
Meanwhile `verifyAndLink` of an equal-id package returns this mutated generation (lines 614-621,
"one generation per id"), `instantiate` builds an image from it, and a dependent resolves it by id.
The id then no longer authenticates the bytes in use. For a base-resident `Data` cell the write
shadows the base cell in the arena (`ArenaManifold::holdsOwn`), so the store keeps the original and
the context silently diverges from it.

The §18 rejection of a published-range write guard stands, because links have no single funnel. The
two cheaper controls are not in the document.

**Evidence:** Lines 505-509, 614-621, 1056, 1118, 1410, 2424, 3404-3406.
`V/vortex_frames.cpp:671-673`; `V/vortex_vm.cpp:194-214,4980-4983`.

**Fix:**

1. `readExport` of a `Data` or `View` export returns scalars and text by value and copies a cell
   tree into the call's range, as activation cells, so the host never holds an alias to `S`. Price
   it as O(tree) per read in §7.3 and §12. A frontend that needs read-only sharing of a large table
   uses a `FrameRoutine` that reads it.
1. The §6.4 sentence becomes: "The ABI returns no `Reference` into `S`. A program that computes a
   subject in `S` is the one residual case."
1. Image creation already walks `S_copy` (§6.7, §6.9 step 2). Have `instantiate` compare the walk's
   recomputed id with the id row and refuse `IdentityMismatch` there, at no extra walk, so a mutated
   template never seeds an image. For a module with no image the recomputation stays at export.
1. Add a §16.1 row: read a `Data` tree, pass it to a frame that assigns through its parameter, and
   check that the published cells and the recomputed id are unchanged.

### 4. (§6.7 lines 657-658, 669-671; §11.3 lines 2565-2575; PR-17) Graft and learn rewrite the image's rank, but the registry and the manifest rows do not follow

Full title: `bind` addresses the image "by export key in the image's own symbol rank" and also from
a registry vector built once at `instantiate`, and a grafted symbol carries no kind, arity, or
signature row, so the ABI and VAgent disagree about the export after the first graft.

**Problem:** Two statements about one lookup conflict. Line 657-658 says `bind`, `invoke`, and `run`
for an image-class export find the image's cell "by export key in the image's own symbol rank".
Lines 669-671 say `instantiate` "resolves the whole definition table into the registry once, so a
call indexes a vector", and §7.4 says a `CallableHandle` from `bind` is "a (symbol, instance) pair
in the registry, with no cell" (line 1202). A VAgent graft or learn then unlinks a symbol from the
image's `d.symbols` rank and appends a new one that points `+d.values` at a fresh copy
(`X/vagent/genesis.cpp:335-355`). It writes no `+d.module.kind`, `+d.module.arity`,
`+d.module.signature`, or `+d.module.output` row on the new symbol, and it does not touch the
definition table, the op enumeration (`M +d.module.ops`), or the registry. Consequences:

1. If `bind` indexes the registry, an ABI `invoke` of a grafted method runs the pre-graft head while
   VAgent's executor, which follows `symbol +d.values -> head`, runs the new one.
1. If `bind` re-reads the rank, `describe` of the grafted symbol meets a symbol with no kind row.
   §6.2 says a reader refuses an out-of-range or missing ordinal as `Malformed` (lines 336-339), so
   a grafted export becomes unreachable from the ABI by a mislabeled fault.
1. The new code is minted at run time in the image and was never `verify`'d, so an ABI call into it
   runs unverified ops inside an instance of a verified module. Line 2585 leaves closedness to
   VAgent policy, which is right, but the document must say the ABI's guarantees cover the template
   only.

**Evidence:** Lines 336-339, 654-671, 1202, 2565-2576, 2991 (PR-17), 3043.
`X/vagent/genesis.cpp:335-355` (the symbol, `dims.values`, and `dims.symbols` links only);
`V/vortex_stdlib.cpp` importer (`:3687-3751`) copies the template's rows only.

**Fix:** Pick one statement and state the consequences:

1. The ABI's view of an image is the registry built at `instantiate` and is a snapshot of the
   template's exports. `bind` and `resolve` never see a grafted or learned symbol, and VAgent's
   executor reaches those through the image's cells. Replace "found by export key in the image's own
   symbol rank" (line 657) with "found by export key in the registry built at `instantiate`", add
   that "a symbol written by graft or learn is outside the ABI", and add the unverified-code
   sentence for the image.
1. If a host must call grafted symbols, give VAgent one call, `refreshExport(instance, key)`, that
   writes the kind and signature rows and the registry entry (the cost is one cell per row, as for
   any export). That is a new function in OAF-16's card and a line in PR-17.
1. Add a §16.1 row: graft a method on an instance, `bind` the old key and `invoke`, and check that
   the ABI answers the pre-graft head (option 1) or the post-graft head (option 2), and that the
   published template recomputes its `ModuleId`.

## MINOR

1. **(§6.7, lines 652-661) Provenance to the template is the id row and the registry, not a cell.**
   The copied `+d.module.id` and (when present) `+d.module.origin` rows survive, but a locally
   minted template has no origin row, and the image has no cell naming which published generation it
   came from. A per-image reference cell naming the template `M` would be a pattern-3 record with no
   fan-in, at the price of one cell and one dimension; say in §6.7 which is chosen, so that
   `inspect` on an instance can answer "which generation".
1. **(lines 660-661, 1457-1459) `ActivationOpen` is stated per entry, but registers are per image.**
   Two different image entries that call one subroutine chain (a Vicon or VPL routine shared by
   exports) share its slots. Say the refusal is per instance for image-class entries, or that a
   frontend must not share a subroutine across image exports.
1. **(§6.9 step 4, lines 744-747) A module that names `home` cannot get an image in a base-less
   arena.** `promote` refuses the unvouched reference there. VAgent roots its module off `home`
   (`X/vagent/genesis.cpp:195-200`), so say that `instantiate` of such a module in a base-less arena
   refuses, as export does.
1. **(§6.4 lines 508-509, §7.10 lines 1927-1930) Installer ids are exempt from recomputation but not
   from `verifyAndLink`.** The installers run in place and write their own cells, so a package of
   equal bytes imports as the already-mutated generation. Say `verifyAndLink` of an installer id
   returns the installer's handle without a recomputation claim.

VERDICT: NOT CONVERGED
