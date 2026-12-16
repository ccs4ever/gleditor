# Round 7 critique: Xanadu/ZigZag Purist (vortex-module-abi.md)

Paths below are relative to the repo root. Line numbers for the target are
`design/vortex-module-abi.md` (revision 7) unless a path is given. `Z/` is
`apps/common/xanadu/zigzag/`, `V/` is `apps/common/xanadu/vortex/`, `X/` is `apps/common/xanadu/`.
Tally: 0 BLOCKING, 2 MAJOR, 5 MINOR.

Focused round: only BLOCKING and MAJOR findings, then at most five MINOR bullets. No refused item is
re-raised. The refusals R5 (`refreshExport`) and R6 (a per-image reference cell naming the template)
of `r6-disposition.md` stand, and neither finding below depends on them. Nothing here was run. Every
claim is read from the current tree.

## Status of previous BLOCKING/MAJOR findings

- R6.1 (an image cannot be built from a base-resident template): RESOLVED. `instantiate` now calls
  `importCells` over `S_img` straight from the base `Manifold` or the arena, with no promote (lines
  856-869). The four reads the importer needs exist on the base type: `slot`, `dimensionsOf`,
  `handleTarget`, and `textOf(ref, reader)` (`Z/manifold.hpp:446,491,508,537`), and the arena
  answers the same four. The importer today needs a store only for text
  (`V/vortex_stdlib.cpp:3693`), and `ContextBase::reader` supplies that.
- R6.2 (the frame rule "stopping at a callee" leaves `Call` bodies unchecked): RESOLVED. The frame's
  ops now include `Call` and `Choice` targets, the walk stops at `InvokeFrame`, `ApplyClosure`,
  `RunCall`, and `RunResume`, and every frame descriptor in `S` is checked (lines 532-543). The VQL
  view-routine case is named as a visible refusal (lines 548-552), and the §16.1 Serialization row
  has the `Call` callee case (line 3403). The trail scan covers what the static check cannot.
- R6.3 (the ABI hands out aliases to published cells): PARTLY. `readExport` of a `Data` or `View`
  export no longer returns a `Reference` into `S` (lines 1265-1270), and `instantiate`, the
  exporter, and the packager compare the recomputed id before they build (lines 553-556, 864-866).
  The copy is manifold-grounded: activation cells in the call's range, with each reference cell
  re-aimed. The walk that makes the copy is not bounded, so the copy is not the tree that the text
  prices (MAJOR 2).
- R6.4 (graft and learn rewrite the image's rank, but the registry and the manifest rows do not
  follow): RESOLVED. Option 1 is taken. The registry is the ABI's whole view of an image, a grafted
  symbol is never found by `bind`, and no `verify` saw its code (lines 703-708, 2727-2733). The
  §16.2 VAgent row tests the pre-graft answer (lines 3419-3421), and §18 records the refused
  `refreshExport` (lines 3607-3610). The rank rewrite itself acts on the image's own `d.symbols`
  rank, which `instantiate` relinks onto `M_img` (lines 861-863).

## Results of the six re-audit points

- **Image by `importCells` over `S_img`: provenance, relinking, fan-in.** Sound. The image is a
  disjoint copy: each cell is minted by the importer, each link is a pair copied from the source,
  and nothing on `d.stdlib` or `d.dims` is copied (lines 835-836). The header rows (`id`, `origin`)
  are not in `S_img` because the walk does not follow `M`'s edges (lines 464-465), so the image
  carries no id row. That is consistent with refused R6: the registry names the generation. The
  importer skips every `d.symbols` link, and `d.symbols` is used only for symbol ranks in the tree
  (`V/vortex_core.cpp:222-223`, `X/vagent/genesis.cpp:344-354`, `X/vagent/meta.cpp:2122-2132`), so
  nothing but symbol edges is dropped. `instantiate` relinks the image-class symbols in rank order
  with `link(prev, d.symbols, POS, next)` onto an `M_img` that holds no `+d.symbols` edge, so no
  link evicts another. A reference cell is re-aimed by value (`OpHandle` bits), and no link is
  added. No fan-in. One leak of the walk across an entry cell's back-edge is in MAJOR 2.
- **Dimension identification by `d.dims` membership.** Correct. `Store::sliceGenesis` and `promote`
  file dimensions on the `d.dims` rank, and `Manifold::dimensions()` is that rank walked from home
  (`Z/manifold.hpp:539-540`). One enumeration trap and one missing refusal are in MINOR 1.
- **VAgent agent directory on `home +d.dirs`: fan-in or 2-degree.** No 2-degree violation. Each
  directory is a distinct cell on a `+d.dirs` chain from `home`, and each agent is a member of the
  directory's `+d.agents` chain, so no cell has two referrers on one dimension. The registration is
  wrong for a context whose base already holds a directory, which is every spawn and resume (MAJOR
  1).
- **Published-generation ranges and the `WritesPublishedCode` trail scan.** The mechanism is sound
  against the tree: `setOneSide`, `setContent`, and `setValueBits` all call `trail`, a base cell is
  shadowed above the mark and listed in `shadowOrder_`
  (`Z/arena_manifold.cpp:2432-2471,2473-2483, 2543-2545`), and the importer's contiguous run is a
  valid arena-built range because dimensions are mapped before any cell is minted. Three loose ends
  are in MINOR 3.
- **`readExport` copies manifold-grounded.** The copy is cells, not a C++ struct, and it carries no
  alias. The walk that selects the cells leaks (MAJOR 2).
- **Whole topology, fan-in.** None in the revision-7 text. Plural records are `+d.step` chains,
  shared targets are per-referrer reference cells, the origin is one row per module, `d.stdlib`
  holds one cell per `ModuleId`, the image and the `readExport` copy are disjoint, and the directory
  is a chain. The one runtime duplicate is the two-agent ledger of MAJOR 1, which is a count error
  and not a fan-in.

## BLOCKING

None.

## MAJOR

### 1. (§11.3 lines 2751-2768) Registration assumes an empty `home +d.dirs`

Full title: the runner registers a new directory on `home +d.dirs`, but a spawn or resume runs over
a fold that already carries the last cycle's directory and agent, and the registration omits the
`imageRecord` and `imageExtent` records that lowering files on `home`.

**Problem:** Lines 2756-2760 say the runner "registers \[the agent\]: a directory on `home +d.dirs`
with the agent at `+d.agents`", and that `agentCellOf` and `directoryMembers` "find the image's
agent unchanged". That holds only for a first start in a context with no directory. The tree's own
comments say the directory persists in the fold: `agentCellOf` is "walked, never cached, so the read
survives re-genesis" (`X/vagent/executor.cpp:44-46`), and the adapter reads the member as "index 0
in the home directory" when "the arena overlays a lineage fold, spawn's pinned fold or resume's
rebuild" (`X/vagent/adapter.cpp:322-330`). `regenesisCycle` promotes the agent root every cycle
(`X/vagent/lineage.cpp:237`), the agent's `-d.agents` edge reaches its directory, and lowering made
that directory a promote-visible cell on purpose (`X/vagent/decls.cpp:1196-1199`). So the next
cycle's base holds `home +d.dirs → directory +d.agents → agent'` with `agent'` the persisted twin. A
runner that appends a second directory (lines 2756-2758) leaves two entries on one ledger, and every
reader takes the first:

1. `agentCellOf` returns `members[wanted]` of the first directory that has enough members
   (`X/vagent/executor.cpp:52-55`), which is the twin, not the image's agent.
1. The adapter's `self` is `members.front()` (`X/vagent/adapter.cpp:325`), the twin again, and a
   moved or spawned peer appends to the first directory and stops (`:211-219`, `:386-391`), so the
   peers sit with the twin and the image's agent sits alone in the second directory.
1. The image's code reaches its agent through `+d.holder` reference cells that name the image's
   agent (`X/vagent/decls.cpp:1037-1047`), so the executor and the image disagree about which agent
   they serve. This is a miscount of ledger members, not a link collision: the `link` calls succeed.

The registration is also more than a directory. Lowering files `imageRecord` and `imageExtent` as
`home +d.vars` records (`X/vagent/decls.cpp:2036-2046`), and the adapter binds the lineage ceremony
only when both are present, "stays skipped rather than refused" otherwise
(`X/vagent/adapter.cpp:332-361`). Neither record is reachable from a symbol, since the op
enumeration refers to ops by reference cells only (`X/vagent/fragment.cpp:433-455`), so neither is
in `S_copy` or `S_img`. In a context that instantiated the module, the ceremony is silently skipped
unless the runner files them. The text names the directory only.

**Evidence:** Lines 2751-2768, PR-17 (line 3169), line 3421. `X/vagent/executor.cpp:44-58`;
`X/vagent/adapter.cpp:211-219,322-361,386-391`; `X/vagent/lineage.cpp:237`;
`X/vagent/decls.cpp:1196-1209,1037-1047,2036-2046`; `X/vagent/fragment.cpp:433-455`. The point that
the persisted directory survives the fold is read from the code's comments and the promote walk and
was not run.

**Fix:** Replace the registration sentence of §11.3 with a find-or-replace, and list the other
`home` records:

1. The runner finds the first directory on `home +d.dirs`. If there is none (a first start), it
   mints one at the tail. It never mints a second.
1. If that directory's `+d.agents` rank already has a head (the fold's twin), the runner replaces
   it: `link(directory, +d.agents, POS, imageAgent)`, then
   `link(imageAgent, +d.agents, POS, oldSecond)` when a second member exists. Each `link` evicts
   from both ends, so the twin leaves the rank, the rank stays one chain, and the peers keep their
   order. The image's agent has no `-d.agents` neighbor at that point, because lowering no longer
   registers it.
1. The runner files `imageRecord` and `imageExtent` on `home +d.vars` for the image, or states what
   replaces them and what `imageExtent` bounds when the image is minted mid-arena. Without them
   `adapter.cpp:332-361` skips genesis without saying so.
1. Add to §16.2 VAgent: a spawn and a resume over a fold. After registration `agentCellOf(1)` is the
   image's agent, `directoryMembers` lists each member once, and a moved peer appends after the
   image's agent.

### 2. (§7.3 line 1266, §6.9 line 859) The tree walk follows an entry back to its symbol

Full title: `readExport` copies "a cell tree ... the walk of §6.4 from the export's entry", `S_img`
is the same walk started from symbols, and a walk from an entry cell takes its `-d.values` edge to
the export's symbol and from there the `d.symbols` edges to every sibling export, so the copy is not
`O(tree)`.

**Problem:** The §6.4 walk takes "every link edge" of a numbered cell, bytewise by dimension, `POS`
before `NEG`, and excludes only `d.stdlib` and `d.dims` (lines 451-453). It stops only at `M`,
`home`, and another module's cell (lines 464-479). The entry of an export is `S +d.values`, "the
definition's entry cell" (line 355), and a link maintains both ends
(`Z/arena_manifold.hpp:977-980`), so the entry cell has a `-d.values` edge back to `S`. A copy that
starts at the entry (line 1266) therefore reaches `S`, takes `S`'s `d.symbols` edges to every
sibling symbol (and to `M`, where it stops), and copies each sibling's kind, signature, entry, and
code. The `readExport` of one `Data` table becomes a copy of the module, charged to the call's cell
budget, and the `O(tree)` price of line 1267 is wrong. A module that exports a `Data` cell next to a
frame routine copies the routine's descriptor and code on every read.

The same leak widens `S_img`. Line 859-861 cuts the `d.symbols` edge "from one symbol to the next",
which covers symbols reached from symbols. It does not cut a symbol reached through the back-edge of
a shared entry. An image-class export that shares its definition with an earlier export reaches the
entry by a reference cell (the first exporter links the entry directly, and the later ones get
reference cells: lines 355, 2033). The entry's `-d.values` edge names the first exporter, a symbol
that may be shared code. That symbol is numbered, and so are its signature record and the frame
descriptors and code behind it. The image then holds cells of an export it never runs.
`cells(image)` (line 2043) and the "image holds the `S_img` cells only" test (line 3403) read the
set as the closure of the image-class exports, and the walk, as written, is larger.

**Evidence:** Lines 355, 451-453, 464-479, 859-863, 1265-1270, 2033, 2043.
`Z/arena_manifold.hpp:977-980` (a link maintains both ends).

**Fix:** State one boundary rule in §6.4 and apply it to both walks: "A `-d.values` edge from an
entry cell to a symbol cell is a boundary and is not followed, and a `d.symbols` edge is not
followed from a symbol in a partial walk. The walk of `S_img` and of `readExport` start at a
symbol's own entry or at the entry cell and take only edges away from the symbols." Then price
`readExport` as the cells of the tree and `cells(image)` as the cells of that bounded walk. Add two
§16.1 rows. First, `readExport` of a `Data` export next to a frame routine and two other exports
mints exactly the tree's cells and none of the routine's. Second, an image of an image-class export
that shares a definition with a shared-code export holds no cell of that export's signature record.

## MINOR

1. **(§6.9 lines 823-834) The dimension enumeration and the unmapped case.**
   `ArenaManifold:: dimensions()` is the base's dimensions plus the `arenaDims_` map
   (`Z/arena_manifold.cpp:39-51`), and `VortexCore::mintNamedDimension` files a dimension on the
   `d.dims` rank with `makeCell` and `link` and no `arenaDims_` entry (`V/vortex_core.cpp:22-34`).
   So for an arena source the rank is not `dimensions()`. Say that `importCells` walks the `d.dims`
   rank from `home` for both source types. The in-tree importer also skips a link whose dimension
   has no counterpart, silently (`V/vortex_stdlib.cpp:3725-3726`); the doc should say a link along a
   dimension that is not a member of the source's rank is `Malformed{MalformedPackage}`, checked
   before the first mint as the reference check is (`:3677-3687`), so an image never drops a hashed
   edge.
1. **(§6.9 lines 839-845, 856-869) `importCells` returns module cells only.** `instantiate` needs
   the source-to-image cell map to register the image's ops (`VortexVM::registerProgramOps` reads a
   recorded enumeration, never a value scan, `V/vortex_vm.cpp:293-296`) and to build the registry.
   The importer's `cellMapping` (`V/vortex_stdlib.cpp:3685`) is that map; say it is returned.
1. **(§6.4 lines 526-531, §6.9 lines 864-866) Three loose ends of the ranges.** (a) The range is
   "the run of cells the importer minted" for an arena-built generation and `S_copy` for a
   base-resident one. State that both exclude the dimension cells, which are shared across modules
   and are written when a dimension is appended to the `d.dims` rank (`V/vortex_core.cpp:29-31`).
   (b) Line 526 says the ranges are "recorded at publication" and line 527 says the base-resident
   vector comes from "its first `instantiate`"; say the second is the only record for a
   base-resident generation. (c) Say the digest walk of the cross-check reads through the context's
   arena, so that a base cell shadowed by a host write is seen, while the image import reads the
   base.
1. **(§6.2 line 361, §9.1 lines 2458-2477, §11.3 line 2756) Where `vagent.declarations` hangs.** The
   builder has no module-level payload call (lines 980-993), and `Export` carries `payloads`, so the
   block hangs on a symbol. `S_img` starts from image-class symbols only (lines 859-861), so the
   runner can read the agent from `imageModule` only if the carrying export is image-class. Name it
   (the `Initializer` is the natural one).
1. **(§6.7 lines 729-731, §11.3 lines 2766-2768) `unload` and the registration.** `unload` leaves
   the images as garbage, and the directory link on `home` roots the image's agent until VAgent's
   teardown unlinks it. Say the runner unlinks before `unload` and that the §16.1 10,000-cycle
   scenario includes a registered VAgent module, or the table grows by one agent per cycle.

VERDICT: NOT CONVERGED
