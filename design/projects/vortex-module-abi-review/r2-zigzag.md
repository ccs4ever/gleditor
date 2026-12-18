# Round 2 critique: Xanadu/ZigZag Purist (vortex-module-abi.md)

Paths below are relative to the repo root. Line numbers for the target are
`design/vortex-module-abi.md` (revision 2) unless a path is given. `Z/` is
`apps/common/xanadu/zigzag/`, `V/` is `apps/common/xanadu/vortex/`. Tally: 1 BLOCKING, 6 MAJOR, 3
MINOR.

Scope re-audited against the current tree: every `d.module.*` rank and link in the §6.2 table (lines
299-313) for fan-in; the clone-view direction rule (§6.3 form 2, lines 354-362); cells as the
authority (§6.8); the closure digest traversal (§6.4); generation publication, retirement, and the
module set (§6.7); and the persisted path (§6.9), which is where the OSMIC/hypertime claims meet
`zigzag::promote`. The three r1 refusals (the dependency pointer cell, per-field views kept as the
enumeration mechanism, origin as an intrinsic property) are not re-raised as preferences. Where a
refused item reappears below it carries new evidence read from `Z/arena_manifold.cpp`.

## Status of previous BLOCKING/MAJOR findings

- R1.1 (`+d.module.kind` is many-to-one): PARTLY. The eviction defect is gone in one arena: each
  symbol now owns a view cell, and the view sits posward of the master (lines 354-359), which is the
  direction `cloneMaster` needs (`Z/arena_manifold.cpp:1803-1806`). The replacement is defective in
  two ways found this round: it writes into a shared master before publication, and promotion does
  not map the master across stores (R2 MAJOR 2).
- R1.2 (`DefinitionRef` is a side table): RESOLVED. It is a rank position on
  `M +d.module.definition` (line 306), one reference cell per definition, and a definition with
  several exports gets one reference cell per export (lines 309, 370-372). No two `+d.values` edges
  meet.
- R1.3 (dependency and binding topology): RESOLVED. Records chain on `+d.step`, carry the hex
  `ModuleId`, and bindings are their own chain (lines 302-303, 372-374). The refused pointer-cell
  sub-ask is not re-raised: the hex id plus a derived index is sound, and no new evidence has
  appeared against it.
- R1.4 (two sources of truth): RESOLVED. Cells are authoritative, the bencode is a rendering checked
  by digest, and `+d.module.manifest` is dropped (lines 524-530, 2200-2202).
- R1.5 (opaque payload byte vectors): RESOLVED. `+d.module.payload-root` names a cell subtree and
  the opaque part is one scalar cell that may hold no reference (lines 313, 326-334). The vouching
  of those references is wrong in §6.9 (R2 MAJOR 5).
- R1.6 (`ModuleId` is equality with no origin): PARTLY. The doc now says a `ModuleId` is an
  equivalence class and the origin is the `MakeCell` op (lines 275-282), but the origin does not
  survive the import path the doc itself prescribes, and §6.7 de-duplicates by `ModuleId` alone (R2
  MAJOR 3).
- R1.7 (digest has no traversal): PARTLY. §6.4 now gives the set, order, and record. The set is
  defined by the op walk, the order by topology, and the edge-leaving-the-set case is unspecified;
  with views on a shared chain the result depends on install history (R2 MAJOR 6).
- R1.8 (publication lacks hypertime topology): PARTLY. The arena regime is right (build unreachable,
  one `SetLink`, retire as ops, set derived from the rank, instances arena-only). The persisted
  regime and retirement are not covered (R2 MAJOR 4, MAJOR 7).

## BLOCKING

### 1. (§6.9, line 539) Declared-root promotion cannot be built on `zigzag::promote`

**Problem:** §6.9 says "Promotion starts from declared module roots, not every arena cell" and
"`home` does not leak by reachability" (lines 539, 555-556). The only promotion primitive the doc
names is the shared promote path (line 550). That path takes one root and follows every dimension in
both directions from every cell it reaches. A module's cells are tied to everything else:

- `M -d.stdlib` reaches the previous module or `home`, and `home` links `d.stdlib`, `d.role`, and
  the rest of the genesis ranks.
- Each symbol's `-d.symbols` reaches `M`, and a view's `-d.clone` reaches the shared role cell (§6.3
  form 2), whose `+d.clone` chain holds every other module's views and, through their
  `-d.module.kind` ends, every other module's symbols.

So `promote(M)` reaches the whole arena, not the closure set of §6.4. In a fresh arena (the host and
every mesh worker) none of these cells is a base cell, so the walk does not stop at them. The
reachable count then trips `PromotionBudget::maxOps`, or the module is carried with every sibling.
Step 6 ("refuse every other external reference by name before writing") is not reachable either,
because the walk has already pulled the siblings in as ordinary cells. §6.4 then defines the digest
set as "what module promotion reaches" (line 380), so the digest inherits the same ambiguity.

The Proposal Register does not cover this. P7 lists `V/vortex_stdlib.cpp`, `V/vortex_host.cpp`,
`V/program_export.cpp`, `X/vagent/lineage.cpp`, and `V/mesh_value.cpp`, and no file under `Z/`.

**Evidence:**

- `Z/arena_manifold.cpp:3176-3206`: the frontier loop skips only an unheld base cell or a proxy,
  then does `discover(edge.pos, true)` and `discover(edge.neg, true)` for every edge of the cell
  except `d.dims`. There is no edge filter.
- `Z/arena_manifold.hpp:386-408`: `PromotionBudget` has `maxOps`, `commitShadowed`,
  `relocatedHandles`, and `carriedDimensions`, and no edge selection. A walk that excludes edges
  exists only in `copyTopology` (`Z/arena_topology_copy.hpp:25`, `EdgeSelection`), which writes
  arena cells and not a store.
- Today's `exportModuleToStore` is the same call (`V/vortex_stdlib.cpp:3565-3570`). The 100000
  literal at `:3566` is what bounds it, and §6.9 line 561 keeps it as a setting. The doc therefore
  keeps the reachability bound and calls it a declared-root bound.
- P7 row, line 1891 (files column).

**Fix:** Pick one of two designs and write it into §6.9 and P7.

1. Add `PromotionBudget::edges` (an `EdgeSelection`, or an allow-list of `DirectedDim`) to
   `Z/arena_manifold.{hpp,cpp}` and list both files in P7. For a module the selection excludes
   `d.stdlib` (both directions), `d.role`, `d.clone` posward of a view, and `d.symbols` negward of a
   root symbol. A reference to a cell outside the selection is `ReferenceTargetOutsideWalk`, which
   already exists (`Z/arena_manifold.cpp:3243-3246`) and gives step 6 its by-name refusal. Fallback
   if the owner declines: the loader builds the generation directly in the destination store with
   `Store::makeCell`/`setLink` in an order it controls (this also fixes R2 MAJOR 4), and `promote`
   is not used for modules.
1. Define the §6.4 set in terms of the same filter, not "what promotion reaches".

This finding disappears for the role-cell chain if R2 MAJOR 2 is taken (no shared master). The
`d.stdlib` and `home` reach remains, so the register entry is needed either way.

## MAJOR

### 2. (§6.3, line 354) Clone views write a shared master and do not cross stores

Full title: Clone views mutate a shared master before publication and do not cross stores.

**Problem:** Form 2 inserts each view "immediately posward of the master" (lines 356-358). The
master is the one canonical role cell per context, so every module publication in a context writes
`master +d.clone` and the old first view's `-d.clone`. Three consequences:

1. The atomicity claim fails. Line 200 and line 483 say a failed build "leaves unreachable cells and
   no visible change". A view linked into the master's chain is reachable from the role cell, and a
   failed build leaves it there. In the persisted regime each such link is a `SetLink` on a shared
   cell (R7 micro-history), so publishing two modules makes two writes to the same cells and
   serializes their histories.
1. Nothing reaps views. Retirement splices `d.stdlib` and appends to `d.module.retired` (lines
   491-493) and does not unlink the module's views from the master. Failed builds and every retired
   generation leave views on the chain for the life of the arena, and the chain is walked by
   `cloneMaster` callers and by promotion (BLOCKING 1). That is an unbounded retention path under
   hot replacement.
1. "A view relocates by construction because `d.clone` is a dimension" (line 361) is false for the
   master. `promote` maps exactly two things across stores: the source `home`
   (`Z/arena_manifold.cpp:3228-3230`, `standsForSourceHome`) and dimensions re-found by name
   (`:3351-3380`, `refiled`). A role cell is neither. A view promoted from another arena or store
   drags its role cell in as an ordinary cell, which mints a second "Routine" role cell in the
   destination. `cloneMaster(view) == roleCell(kind)` (line 359) then compares against the
   destination's canonical cell and fails, so a promoted module's kinds read as unknown.

**Evidence:** Lines 200, 354-362, 483, 491-494; `Z/arena_manifold.hpp:977-980` (a link evicts and
edits both ends); `V/vortex_core.cpp:110-120` (role cells are found by text only at genesis, so
there is no role mapping to reuse on promotion).

**Fix:** Do not use clone views for the closed enumerations. A symbol kind, call convention,
presence, capture mode, and result arity are small closed sets already stored as typed scalars in
the same table (`+d.module.format`, `+d.module.arity`, `+d.module.required`, lines 301, 310). Store
each as an Int64 scalar cell holding the enumerator's ordinal (R6 bits plus shortest-decimal text,
one cell per field, never shared), decode with a range check against the ABI's enumerator table, and
refuse an out-of-range ordinal as `MalformedDescriptor`. Cost: one cell and one link per field,
against one cell and two links today, with no shared write, no chain to reap, nothing for promotion
to map, and a digest record that is a plain scalar. Delete the role-cell paragraph (line 335) and
form 2 of §6.3, and state "enumerator ordinals are append-only per ABI major (§7.11)". If the owner
prefers role cells for the same reason `SystemRole` uses them, the alternative is a per-field
reference cell (form 3) plus a role mapping in promotion (match by role text on the destination's
`d.role` rank, the same way `refiled` re-finds a dimension), and P7 then lists `Z/arena_manifold`.
Either way remove the sentence at line 361.

### 3. (§6.1, line 281; §6.7, line 486) Origin lost on import; equal ids collapse

**Problem:** §6.1 says the origin is intrinsic: the `GlobalOpRef` of the `MakeCell` op that minted
the module cell (lines 270-282). That holds for the module's first author. The doc's own transfer
paths mint a new op: §6.8 "consumed at import time by building cells" and §6.9 "a writable
destination receives a promoted copy" (lines 524-530, 561-563). In `promote` every ephemeral cell is
written by a fresh `store.makeCell(...)` in the destination (`Z/arena_manifold.cpp:3519-3561`), so
the imported module cell's `MakeCell` op belongs to the importer. The original author's origin is
then recorded nowhere, because the cell table (lines 299-313) has no origin row and §6.8 does not
list one in `module.bencode`. "Equal `ModuleId` with different origins are equivalent and distinct"
(line 281) cannot be true of an imported copy.

§6.7 also contradicts it: "Publishing a `ModuleId` that is already published is idempotent and
returns the existing generation" (line 486). A second author's identical module is never published,
so the OAF-14 test "Equal bytes with different origins keep distinct attributions" (OAF-14,
"Required edge behavior") has no way to pass.

**Evidence:** Lines 270-282, 299-313, 486, 524-530, 561-563, OAF-14;
`Z/arena_manifold.cpp:3519-3561`; `design/store-slice-convergence.md:234-290` (R6) and
`apps/common/xanadu/extern_ref.hpp:57-74`.

**Fix:** Add one row to §6.2: `M +d.module.origin` names a `ForeignOpHandle` cell (value kind
`ForeignOpHandle`, which promotion already carries by `foreignOpTarget`,
`Z/arena_manifold.cpp:3551-3553`) with the `GlobalOpRef` of the original `MakeCell`. The packager
writes it into `module.bencode`; the importer writes it as a cell. A module minted locally and never
imported has no origin row, and its own `MakeCell` is the origin (line 277). Change line 486 to:
"Publishing a `(ModuleId, origin)` pair that is already published is idempotent. Equal `ModuleId`
with a different origin is a second generation cell, and id lookup returns all cells with that id,
earliest first." Say which one a dependency resolves to when several are published (the first, by
rank position; they are equivalent by definition).

### 4. (§6.7, line 481) Persisted publication link is written before the contents

Full title: The persisted path writes the publication link before the module's contents.

**Problem:** §6.7 says the set at any microversion T "is the fold of the `d.stdlib` rank at T
(`ancestralPath(T)`)", and the publication is one `SetLink` after the cells are built (lines
481-484, 496-499). In the arena that holds. In the store, the only writer the doc names is
`promote`. `promote` mints all cells first, then writes links in the order the walk discovered the
cells (`Z/arena_manifold.cpp:3688` for the loop, `:3734`/`:3747` for `setLink`). The walk is breadth
first from the root, so the publication edge (`prev +d.stdlib → M`, written when `prev` is visited
at depth 1) is emitted before the links of the module's definitions, instruction chains, and payload
subtrees at depth 2 and below. At every microversion between, `ancestralPath` folds a module that is
reachable from `home` with a partial body. The store's current version is repointed only after the
last op (`V/vortex_stdlib.cpp:3574`, `repointCurrentVersion`), but the doc claims scrubbing to any
microversion recovers the module set, and R7 makes every op a microversion. A failure inside the
write loop (I/O) also leaves exactly the half-visible rank that §6.7 says cannot happen.

**Evidence:** Lines 481-484, 496-499, 539-557; `Z/arena_manifold.cpp:3625-3634,3688-3747` (links
last, in discovery order); `V/vortex_stdlib.cpp:3565-3574`;
`design/store-slice-convergence.md:291-310` (R7).

**Fix:** State the persisted ordering rule in §6.7: "In a store, the link that makes the generation
reachable is the last op written." Implement it either as a `PromotionBudget` field naming the one
cell whose inbound edge is emitted last (P7 then lists `Z/arena_manifold.{hpp,cpp}`, with BLOCKING
1), or by having the loader write the generation into the store directly in that order. Narrow the
sentence at line 497 to "the module set current at any microversion that is not inside a
publication". A reader that scrubs mid-publication sees no partial module because the link is last.

### 5. (§6.9, line 544) The derived vouch list omits the reference cells of the closure itself

**Problem:** Step 3 derives `relocatedHandles` from "every per-export reference cell,
definition-table cell, op-enumeration cell, and payload-root cell" and says module relocation
"vouches exactly the module's own reference cells" (lines 367-368, 544-546). The closure set of §6.4
also contains every operand slot of every instruction, every frame-descriptor record, and every
closure-descriptor record. These are `OpHandle` reference cells made by `makeSlot` and
`vortex_frames.cpp`. `promote` refuses an ephemeral reference to an ephemeral cell unless the caller
vouched it (`UnvouchedReference`). Today the roads pass `referenceHandles(arena)`, which includes
all of them (`V/vortex_core.cpp:520-529`, whose comment lists "the operand slots of its programs").
The doc's narrower list would refuse every module that has an instruction with an operand.

**Evidence:** Lines 367-368, 544-549; `Z/arena_manifold.cpp:3236-3244`
(`return refuse(PromoteReason::UnvouchedReference, cell, *target)`);
`V/vortex_core.cpp:502-510,520-529` (`makeSlot` returns `arena.makeReference(target)`);
`V/program_export.cpp:293` (slots are reference cells in the wing walk).

**Fix:** Say the vouch list is "every `OpHandle` cell the closure walk (§6.4) visits, collected
during that walk". The walk already stops at the closure boundary, so this is as narrow as the set
and requires no whole-arena scan. Keep the table of module-owned cells as examples only. P7's "from
the module's own tables" becomes "from the closure walk".

### 6. (§6.4, line 391) Edges leaving the set are unspecified in the digest

Full title: Edges leaving the set are unspecified, so the digest can depend on install history.

**Problem:** The digest record is `(index, value, [(dimension text, ±1, neighbor index)])` per
numbered cell (line 393), "Edges to cells outside the set are not followed" (line 391). The text
does not say whether such an edge is dropped from the record or recorded with no index. If it is
recorded, a cell's record changes when a neighbor happens to be outside. If it is dropped, the rule
must say so. The case that matters is the clone chain: `master +d.clone` threads views of every
module in publication order (lines 356-358). A view's `+d.clone` neighbor is in the set when it is
this module's own next view and outside when it belongs to another module, so two machines that
installed other modules in different orders compute different records for the same module. Line 395
hashes "a clone view as `(clone, index of its master)`", which suggests a special case, but it does
not exclude the view's own `+d.clone` neighbor edge or the master's edges from the general record
rule above it. OAF-14 requires that two nodes with different ordinals compute the same `ModuleId`
(OAF-14, "Required edge behavior").

**Evidence:** Lines 354-362, 380-396, OAF-14; `Z/arena_manifold.hpp:977-980` (insertion edits the
old first view's neighbor).

**Fix:** If MAJOR 2's fix is taken, no view or master exists and this reduces to one sentence: add
"an edge whose neighbor is outside the set is omitted from the record". If views stay, add that "a
view contributes only its edge to its master, and the master contributes only its text; no
`+d.clone` edge is emitted on either side". Add a conformance case to §16: "the same module
installed after one sibling and after three siblings has one `ModuleId`".

### 7. (§6.7, lines 484-494) Retirement can break the "dependencies are visible" invariant

**Problem:** Line 484-485 states "every visible module has all its dependencies visible at every
instant". Retirement removes a module from `d.stdlib` (line 491) and the retire condition is "no
`ModuleSetHandle` snapshot, instance, `CallableHandle`, or open scope names it" (line 494). A
published module whose dependency record names the retired `ModuleId` is none of those. After the
retirement the dependent is still on the rank, the id index (derived from the rank, line 497) no
longer finds its dependency, and the next `instantiate` or index rebuild reports `MissingModule` for
a module that was visible and valid a moment before. Retirement itself is a topology operation and
must preserve the rank-level invariant the doc states.

**Evidence:** Lines 484-485, 491-499, 302-303 (dependency records name the id).

**Fix:** Add a retire precondition: "retirement is refused while any published module's dependency
record names the id; retire dependents first, in reverse topological order". Add one test to §16.1:
retire a leaf under a live dependent returns `InvalidState` and leaves the rank unchanged.

## MINOR

### 8. (§6.2, lines 301, 313) One dimension, two value types

`+d.module.version` is a text label on `M` (line 301) and an Int64 on a payload block (line 313).
Both are "records under a dimension", but a reader or the serializer that walks `d.module.version`
by dimension alone sees two types. Rename the payload one `+d.module.payload-version`, or state that
the dimension's type is per owner record kind. The same applies to `+d.module.required` (Bool on
three record kinds, consistent) and `+d.module.arity` (Int64 on two, consistent), which need no
change. P12 then counts 32 names, not 31.

### 9. (§6.2, line 310) Predicate symbols have two names for one field

A predicate symbol cell holds the functor as text and `+d.module.arity` as an Int64 (lines 308,
310), and the binding record holds the remote functor text and its own `+d.module.arity` (line 303).
§9.4 says the `append/2` spelling is "display only" (§9.4). Say in §6.2 that `ExportKey` equality
for a predicate is functor text equality plus the scalar's bits, and that no code parses
`name/arity`. The line is implied but never stated, and a resolver written from the table alone
could key an index on the display string.

### 10. (§6.7, line 489) "Last live module cell with that path" is a tail scan

Path lookup scans the `d.stdlib` rank from the tail. That is fine for the derived index the doc
already calls a cache (line 497), and wrong as a store query. Say in §6.7 that the path lookup is
answered by the derived index only, and that a cache miss rebuilds it from the rank in rank order.

VERDICT: NOT CONVERGED
