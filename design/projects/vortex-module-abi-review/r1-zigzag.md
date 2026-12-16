# Round 1 critique: Xanadu/ZigZag Purist (vortex-module-abi.md)

Paths below are relative to the repo root. Line numbers for the target are
`design/vortex-module-abi.md` unless a path is given. Tally: 1 BLOCKING, 7 MAJOR, 3 MINOR.

Scope checked: strict 2-degree/no-fan-in topology, clone-view patterns, manifold-grounded records
against side tables and serialized text, hypertime/OSMIC persistence (R7, R8, R12), Store-Slice
convergence (R4, R6), transclusion/origin provenance, and Nelsonian identity. The sections that
matter are §6.2 (cell projection), §6.5–§6.8 (lifecycle, packaging, promotion, mesh), §7.15 (hot
reload), and §13.1 (migration table). The pure-C++ ABI surface (§7) is out of this lane except where
it names a persisted or portable reference.

## BLOCKING

### 1. (§6.2, line 380) `+d.module.kind` is many-to-one on one dimension

**Problem:** The projection makes every symbol cell link `+d.module.kind` to "the canonical
`SymbolKind` role cell". There are ten `SymbolKind`s (§6.4) and far more symbols, so many symbol
cells would point along `+d.module.kind` at the same few role cells. A cell holds one `neg` end per
dimension. Each further `link(symbol, d.module.kind, POS, roleCell)` evicts the previous symbol from
`roleCell`'s `-d.module.kind` end. After two exports of kind `Routine`, the first export's `kind` is
silently cleared (its `+d.module.kind` becomes empty), so `resolve` cannot tell what it is. The
document states the opposite of its own topology: "Field identity is a dimension or canonical role
cell" (lines 386–387).

**Evidence:**

- `design/vortex-module-abi.md:378–382`
  (`symbol ... +d.module.kind → canonical SymbolKind role cell`), with the role cells minted once
  from `kSymbolKindNames` (lines 389–391).
- `apps/common/xanadu/zigzag/arena_manifold.hpp:978–981`: `link()` "Maintains both ends and evicts
  whatever either end held, exactly as Manifold::applyStructure()'s SetLink does." The same applies
  to the persisted regime because `Manifold::applyStructure` has the same semantics.
- The in-tree precedent avoids fan-in on roles:
  `apps/common/xanadu/vortex/vortex_frames.cpp:128–141` gives each record its own cell whose value
  bits are an `OpHandle` naming the target, and
  `apps/common/xanadu/vortex/logic_relations.cpp:138–142,158,165` answers a role with
  `makeReference(roleCell(...))`, a fresh reference cell per use, never a second link to the role
  cell. `VortexCore::roleOf` (`vortex_core.hpp:444`) then compares by `CellRef`.
- Clone views are the ZigZag-native fix: `ArenaManifold::cloneMaster()`
  (`arena_manifold.hpp:869–877`) follows `d.clone` negward, and `VortexCore::readValue` resolves
  content through the master (`vortex_core.cpp:277`).

**Fix:** Replace line 380 with a per-symbol clone view of the role cell:

```text
roleCell(Routine)  (one per kind, on d.role like the SystemRole cells)
  +d.clone → c1 → c2 → ...            (each ci is one symbol's view; always posward of the master)
symbol_i
  +d.module.kind → ci                 (ci = that symbol's own clone cell)
```

Reading `ci` yields the role text via the clone master (no text parsing), and
`cloneMaster(ci, d.clone) == roleCell(kind)` is the kind test, a `CellRef` comparison as `roleOf`
does today. Cost: one cell and two links per symbol. Cloning a clone is not needed: always append to
the master's rank. The alternative (a reference cell holding an `OpHandle` to the role cell, as
`vortex_frames.cpp:128–141` does) is acceptable but needs the `d.mesh.relocation` marker on
persistence (see finding 6); the clone view relocates by construction because `d.clone` is a
dimension, not a value-bit reference. State in §6.2 that the same rule governs every other
many-to-one reference in the projection (findings 2 and 3), and add one conformance case to §15.1:
"two exports of one kind both resolve their kind after install."

## MAJOR

### 2. (§6.2, line 359) `DefinitionRef` table is a C++ side table with no cells

**Problem:** `DefinitionRef` is "a module-local index into a definition table" that "maps each entry
to a store cell, frame descriptor, fragment head, predicate key, native entry, or data value", and
the mapping "is private to the VM". It is the only place a descriptor acquires a `CellRef`. The cell
projection (lines 368–382) has no rank for it. After reload from a store, nothing in the cells says
which entry cell `DefinitionRef 3` names, so the table must be rebuilt from the bencode (finding 4)
or from a C++ structure. That is the "side table instead of cells" house rule's exact violation. It
also leaves many-to-one sharing undefined. §12.3 says "the public six symbols share its definition
table" (1838–1839); if two symbols' `+d.values` target one entry cell, the second link evicts the
first (`arena_manifold.hpp:978–981`), exactly the defect the existing `exportSymbol` has today
(`vortex_core.cpp:216–223` links `symCell +d.values → entryOp` unconditionally).

**Evidence:** Lines 359–362, 378–379, 1837–1839; `vortex_core.cpp:216–223`;
`design/store-slice-convergence.md:502–510` (R12: structure is cells on dimensions, "ordinary
zzstructure, not a registry bolted to the side").

**Fix:** Add a module-owned `d.module.definition` rank off the module cell, one record per
definition in canonical order, `DefinitionRef` being its zero-based position on that rank
(replayable from the fold, derived in memory by `rank()`, cached only as a view). Each record is a
reference cell (value kind `OpHandle`, as `vortex_frames.cpp:128–141`) naming the entry cell, the
frame descriptor, the fragment head, the predicate cell, or the data cell. A symbol's `+d.values`
points at its own record (or a clone-view cell of the entry, as in finding 1), never at a shared
entry cell. Say explicitly that `DefinitionRef` is a rank position and that six symbols sharing one
template have six `+d.values` records whose `OpHandle` bits name the same template head. Add the
rank to the §6.2 diagram and to the relocation walk in §6.7.

### 3. (§6.2, line 373) Dependency and import-binding records lack topology

**Problem:** `Dependency.resolved` is a `ModuleId` and each `ImportBinding` names a remote export,
but the cell projection says only "dependency records, `+d.step` chained" (line 373). It does not
say how a record names the dependency's module cell, the remote symbol cell, or the local alias.
Three readings exist and two are defects:

- a link from each record to the dependency's module cell fans in as soon as two modules depend on
  `std:scalar` (the module cell has one `neg` end per dimension; the second dependent evicts the
  first);
- storing the `ModuleId` as 32 raw bytes in cell text puts a foreign serialization in a cell and
  makes every dependency walk a text-keyed lookup;
- a `d.symbols` rank membership cannot do it, because a symbol cell is already on its own module's
  `d.symbols` rank.

Fan-in is common here by design: §6.3 says an installed graph is a DAG in which many modules share
leaf dependencies (`std:scalar`, `std:logic`, `std:goal`).

**Evidence:** Lines 296–310, 373, 1983 (OAF-11 owns `d.module.*`); `arena_manifold.hpp:978–981`;
`vortex_core.cpp:216–223` (the current symbol→entry link has the same single-neighbor limit).

**Fix:** Specify the record shape in §6.2:

```text
module
  +d.module.dependency → depRecord1 -d.step→ depRecord2 ...      (chain, unique per dependent)
depRecord
  content: hex(ModuleId)                         (text key is acceptable for the commitment itself,
                                                  but it is never the lookup path)
  +d.module.ref → refCell                        (refCell is a reference cell (OpHandle) naming the
                                                  dependency's module cell in the same store, or a
                                                  ForeignOpHandle naming a GlobalOpRef elsewhere)
  +d.module.binding → bindingRecord1 -d.step→ ... (one per ImportBinding; each binding has its own
                                                  reference cell naming the remote symbol cell)
```

Each dependent has its own `refCell`, so there is no fan-in. Name the existing mechanisms:
`ForeignOpHandle` (`apps/common/xanadu/foreign_op_handle.hpp:13–45`) and the `d.mesh.relocation`
marker (`foreign_op_handle.hpp:24–25`). A reference cell that crosses a store needs that marker or
`promote()` does not carry it.

### 4. (§6.6, line 493) The manifest has two sources of truth

**Problem:** The module is stored twice: as cells (§6.2) and as `module.bencode`, a "canonical
manifest and package index" (lines 480–483). Line 387–389 says "One serializer produces both", and
lines 493–495 make the loader "verify that they agree", with disagreement being `MalformedPackage`.
Two renderings that must agree is a consistency check bolted on to a design that has no stated
authority. In Xanadu terms the cells are the document and the bencode is a derived view; the text
gives no direction of derivation. `+d.module.manifest → manifest record` (line 372) is also
undefined: is it a cell tree, or the bencode blob stored as a cell's text (foreign serialization in
a cell)?

**Evidence:** Lines 372, 387–389, 480–483, 493–495; `design/store-slice-convergence.md:234–290` (R6:
a persistent cell's span is real permascroll text and its typed value is bits, so a cell that holds
a bencode string is a transcludable string, not a structured record).

**Fix:** Declare the cells authoritative. Say: "`module.bencode` is a transport rendering produced
from the cell projection at package time and consumed at import time by building cells; the loader
reads the cells, recomputes the `ModuleId` from them (finding 6), and checks it against the
`module.bencode` digest. The bencode is never an independent source of fields." Delete
`+d.module.manifest` from the projection unless it names the module's own scalar fields (`format`,
`abi`) as a rank of records; if so, list those records. Drop "verifies that they agree" in favor of
"verifies the digest".

### 5. (§6.2, line 325) Frontend payloads are opaque byte vectors

**Problem:** `ExtensionBlock::payload` and `ContractRef::payload` are `std::vector<std::byte>`. The
projection places them under `+d.module.payload → namespaced frontend payload records` (line 382),
which suggests records, while the C++ type is a blob. Yet §6.7 requires promotion to "walk typed
references, closure captures, frame descriptors, view dependencies, and frontend payload references"
(lines 499–504), and §11.2 says the `vpl.view` payload contains "origin, ordered axes/dimensions,
reversed flags, bounds, enclosure, and dependency references" (line 1583). A reference inside a byte
string cannot be relocated: the relocator cannot find it, the closure hash sees bytes rather than
structure, and a `CellRef` embedded in one is the raw-identity leak §4.3 forbids. The design cannot
both treat payloads as opaque and promote the references inside them.

**Evidence:** Lines 321–328, 382, 499–504, 1281, 1583;
`apps/common/xanadu/vortex/vortex_frames.cpp:128–141` (records are cells with reference values, the
form that does relocate); `apps/common/xanadu/vortex/program_export.cpp:660–720` (persisted bindings
are record cells, not a blob).

**Fix:** Split a payload into two parts in §6.2. (a) A cell-graph part, a rank of record cells under
`+d.module.payload` whose references are reference cells and whose scalars are R6 scalar cells; this
is what relocation, the closure digest, and mesh see. (b) An optional scalar-only blob for frontends
that really carry opaque data (a version-tagged string with no references), declared `opaque` in the
`ExtensionBlock` and excluded from relocation. A payload that contains references must use (a);
reject it by name (`MalformedDescriptor`) otherwise. Change `ExtensionBlock` and `ContractRef` to
`{namespaceId, version, DefinitionRef records, std::optional<OpaqueScalar> data}`.

### 6. (§6.1, line 246) `ModuleId` is content equality with no origin

**Problem:** "A `ModuleId` is a SHA-256 commitment to the canonical manifest and code closure" and
"It excludes signatures, filesystem paths, timestamps, local `CellRef`s, home ordinals" (lines
256–258). Two authors who independently write the same code get the same `ModuleId`, and the loader
treats them as one module. Nothing in the identity, the manifest, or `StoreModuleLocator` (line 512)
records which scroll span or `GlobalOpRef` authored the module. The convergence design rejects the
same move for values: "sharing a coordinate is not an optimisation, it is a claim"
(`apps/common/xanadu/user_permascroll.hpp:153`), and "Two people typing `3.14` have not quoted each
other" (`design/store-slice-convergence.md:272`, R6). Content equality is a good integrity pin for
dependencies, but it must not stand in for authorship: without an origin, a published module cannot
carry transcopyright, an attribution, or a reason to prefer one copy over another. §6.6 also leaves
the permascroll out of the package ("records required permascroll/publication bindings", lines
488–490) without saying that those bindings are `GlobalSpan`s, so a loader verifying a `ModuleId`
over text it cannot read has nothing to check.

**Evidence:** Lines 32–33, 246–258, 488–490, 512; `design/store-slice-convergence.md:182–210` (R4:
`GlobalOpRef`, "an actual point in hypertime"), `apps/common/xanadu/extern_ref.hpp:57–74`,
`apps/common/xanadu/publication.hpp:69–79` (`GlobalSpan`).

**Fix:** Add to §6.1: "A `ModuleId` names a code commitment; it is an equivalence class, not an
origin. Every published module also records its origin as the `GlobalOpRef` of the `MakeCell` op
that minted its module cell (R4/R7) and, for its text content, the `GlobalSpan`s of the manifest and
constants. Two modules with equal `ModuleId` and different origins are equivalent and distinct.
Dependency pins use `ModuleId`; attribution, signatures, and `ModuleLocator` use the origin." Add
`+d.module.origin → reference cell (ForeignOpHandle with the GlobalOpRef)` to §6.2. In §6.6 state
that `module.bencode` lists the required `GlobalSpan`s and that missing primedia is
`MalformedPackage`, not a silent skip. Add one test to §15.1: equal bytes with different origin keep
distinct attributions.

### 7. (§6.1, line 251) The code-closure digest has no defined traversal

**Problem:** The digest commits to "opcode ordinals, reference roles, descriptors, constants,
dimension names, and frontend payloads" but excludes local `CellRef`s. The module is a cell graph
that may contain cycles (loops and `d.grab`/`d.step` back edges). Producing the same bytes on two
machines with different home/dimension ordinals requires a deterministic walk that numbers cells by
visit order. The document names the inputs but gives no order, no cycle rule, no treatment of
unreachable cells, and no way to hash a clone view or a reference cell.

**Evidence:** Lines 251–253 and 2067–2068 (OAF-14: "Two nodes with different home/dimension ordinals
resolve the same `ModuleId`s"). Counterpart: `vortex_frames.cpp:324–356` reads records by role text
and position, so the walk order is already positional.

**Fix:** Specify in §6.1: "Roots are the export records in rank order of `d.symbols`. From each
root, walk dimensions in ascending byte order of the dimension cell's text, `POS` before `NEG`,
numbering each cell on first visit; emit
`(visit index, role, scalar bits or text hash, [(dim name, dir, visit index of neighbor)])`. A
reference cell hashes as `(role, visit index of its target)`; a clone view hashes as
`(clone, visit index of its master)`. Unreachable cells are excluded. The 2-degree rule gives every
cell at most one neighbor per dimension and direction, so the order is unambiguous." This is the one
place the strict 2-degree invariant helps rather than constrains; use it.

### 8. (§6.5, line 452) Publication and generations lack hypertime topology

**Problem:** Publication "atomically installs an immutable module generation into a `ModuleSet`"
(line 452). `ModuleSet` is a C++ snapshot (`ModuleSetHandle`, line 692), "a path index" rejects
ambiguity (line 1920), and generation switching is "atomically switch the `ModuleSetHandle`" (line
1188). None of these have a structural form. Consequences:

- the persisted store records module cells on `+d.stdlib` but not which generation was current at a
  past microversion, so replay claims in §7.10 ("pins module closure") have no store-side witness;
- "Retired" (line 443) and "Draining" (line 444) are C++ states, not arrangements of cells, so a
  reloaded store cannot tell a retired generation from a live one (the frame marker precedent
  `d.vortex.frame.sealed`, `vortex_frames.cpp:19–31`, shows how the codebase makes state a cell
  arrangement);
- "atomic" is not tied to an op. In OSMIC one `SetLink` is atomic, a batch is not. Building a module
  is many `MakeCell`/`SetLink` ops, and any failure after the third leaves a half-visible rank in
  the document history;
- R8 splits arena cells from store cells and `applyStructure` rejects a link to an ephemeral target
  (`design/store-slice-convergence.md:317, 545–551`). The document says "private module cells" (line
  455\) for instances without saying that they live in the arena regime and are never persisted.

**Evidence:** Lines 444–455, 692, 1182–1188, 1920; `design/store-slice-convergence.md:291–310` (R7:
a cell's micro-history is the intrusive `sourceOpIndex` chain, scrubbable in hypertime), 317 (R8),
545–551.

**Fix:** Add to §6.5: "Publication builds the generation's cells unreachable (no link from the
`d.stdlib` rank), validates them, then performs one `SetLink` that makes the head module cell
reachable. That op is the publication; a failed build leaves unreachable cells and no visible
change. A module set at time T is the fold of `ancestralPath(T)`, so the set of generations current
at any microversion is recoverable without a side file. Retirement is an op, not a flag: it splices
the old generation out of the `d.stdlib` rank and links it on a `d.module.retired` rank off `home`
(the 2-degree rule makes the splice two `SetLink`s, one per neighbor). `ModuleSet` and the path
index are in-memory caches derived from that rank, not sources of truth. Instance state (§6.5, line
455\) lives only in the `ArenaManifold` regime and is never `promote()`d." Cite R7 and R8 in §6.5,
and replace "path index" in §13.1 with "a cache keyed by path, derived from the `d.stdlib` rank,
rebuilt on any structural change."

## MINOR

### 9. (§6.2, line 372) Raw 32-byte `ModuleId` in cell content

`+d.module.id → ModuleId bytes` puts non-UTF-8 bytes in a cell whose content span is permascroll
text (R6, `design/store-slice-convergence.md:234–248`; `ValueKind` has no bytes variant,
`apps/common/xanadu/ops.hpp:154–163`). Store the lowercase hex of the digest (64 bytes) as the cell
text, and parse it only at the ABI boundary.

### 10. (§9.4, line 1392) `PredicateSet` symbol cell has no arity field

The symbol cell's content is `SymbolName`, but a predicate's identity is `(functor, arity)`.
`resolve(module, "append/2")` is said to be "only a display spelling" (lines 1392–1393), which
leaves a text-parsed form as the obvious storage. Give predicate symbols a functor cell plus a
`d.module.arity` link to an R6 scalar cell (Int64 bits, text as shortest decimal), so that the arity
is a typed value and never parsed. This also fixes the current `getOrCreatePredicate` bug at
`apps/common/xanadu/vprolog/compiler.cpp:20–29`, which ignores the arity parameter and keys its
`unordered_map` by name text.

### 11. (§6.2, lines 385–386 and §13.1, line 1922) Naming and one stale statement

The module dimensions are named `d.module.*` while the existing dimension-owning subsystem for
frames uses `d.vortex.*` (`vortex_frames.cpp:19–31`). Pick one prefix in §6.2 and state it. Line
1922 also says "Existing stores are read only through the new versioned manifest", which reads as a
legacy reader; the house ruling (§2.4, line 130) is that a format change deletes the old reader and
refuses the old form by name. Replace with "existing `d.stdlib` modules without a manifest are
refused by name, and regenerated."

VERDICT: NOT CONVERGED
