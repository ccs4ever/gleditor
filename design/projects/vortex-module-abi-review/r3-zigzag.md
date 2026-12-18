# Round 3 critique: Xanadu/ZigZag Purist (vortex-module-abi.md)

Paths below are relative to the repo root. Line numbers for the target are
`design/vortex-module-abi.md` (revision 3) unless a path is given. `Z/` is
`apps/common/xanadu/zigzag/`, `V/` is `apps/common/xanadu/vortex/`. Tally: 0 BLOCKING, 4 MAJOR, 4
MINOR.

Scope re-audited against the current tree: the bounded promotion edge predicate and the publication
link (§6.7, §6.9, PR-7); how boundary references enter the digest (§6.4); the per-record Int64
ordinal enumerations (§6.2, §6.3, §9.1); retirement as a plain unlink and `DependentsLive` (§6.7,
§7.2); origin as `+d.module.origin` (§6.1, §6.2); `(ModuleId, origin)` idempotency (§6.7); and every
row of the §6.2 table plus §9.1 for fan-in. The three round-1 refusals (the dependency pointer cell,
per-field views as the enumeration mechanism, origin as an intrinsic property) are not re-raised.
The shared role-cell design is gone, so its refusal no longer applies.

Results of the seven re-audit points:

- **Publication link last: holds.** In the store regime `promote` writes links only to cells it
  minted and only the posward edge of each (`Z/arena_manifold.cpp:3688-3747`). A `d.stdlib` neighbor
  that the predicate keeps out of `real` is skipped at `:3738-3740`, so the loader's own tail
  `setLink` is the last op (lines 545-555). The predicate does not bound the walk completely (MAJOR
  2).
- **Ordinals: sound.** Each enumeration is a scalar on its own record, nothing is shared, and a
  range-checked read needs no promotion mapping (lines 318-322, 391-395). One dead field (MINOR 7).
- **Retirement as an unlink: sound for one cell per id.** A middle module is detached from both ends
  (`Z/arena_manifold.hpp:977-1000`). Duplicate generations are not addressable (MAJOR 4).
- **Origin row: sound as a cell.** The row is one cell per module, no fan-in, and `promote` carries
  it (`Z/arena_manifold.cpp:3551-3553`). It is lost or contradicted by the walk set (MAJOR 1).
- **Whole topology, fan-in: none found.** Every plural record is a `+d.step` chain, every
  enumeration or index is a scalar, every shared target is reached by a per-referrer reference cell
  (value, not link), and the dependency and binding records name modules by hex id (lines 324-342,
  385-406, 1742-1777). The two exports of one definition keep separate `+d.values` targets (lines
  337, 402-406).

## Status of previous BLOCKING/MAJOR findings

- R2.1 (declared-root promotion cannot be built on `promote`): PARTLY. PR-7 now adds
  `PromotionBudget::followEdge` over `(from, dimension, direction, to)`, lists `Z/arena_manifold`,
  prices it, and gives a direct-build fallback (lines 654-680). The `pos`/`neg` walk is bounded. The
  relocation branch is not (MAJOR 2).
- R2.2 (clone views write a shared master): RESOLVED. Views and the role cell are deleted. Each
  enumeration is an Int64 ordinal scalar on its own record, with the reasons recorded in §6.3 and
  §18 (lines 387-415, 2918-2922). No remnant of `d.clone` or `d.module.retired` remains outside the
  rejected-alternative text.
- R2.3 (origin lost on import; equal ids collapse): PARTLY. `+d.module.origin` is a
  `ForeignOpHandle` cell and publication compares `(ModuleId, origin)` (lines 296-306, 329,
  556-560). The row sits outside the walk set that `followEdge` allows (MAJOR 1), and the pair is
  not addressable by the ABI or defined for an absent origin (MAJOR 4).
- R2.4 (persisted publication link written before contents): RESOLVED. The loader promotes with no
  `d.stdlib` edge and then writes one `Store::setLink` from the destination tail (lines 545-555,
  670). Verified against the write loop (`Z/arena_manifold.cpp:3688-3747`): no edge to a cell
  outside `real` is emitted, so the tail link cannot precede the contents.
- R2.5 (vouch list omits closure reference cells): RESOLVED. The list is every `OpHandle` the
  closure walk visits (lines 643-653). The interaction with boundary references is MAJOR 2.
- R2.6 (edges leaving the set unspecified): PARTLY. The rule is now stated (lines 437-445) and
  `d.stdlib` is excluded. The set it applies to is wrong for the header cells (MAJOR 1), the
  import-boundary case has no producer (MAJOR 2), and the numbering omits reference targets (MAJOR
  3).
- R2.7 (retirement can break "dependencies are visible"): RESOLVED. `retire` is refused with
  `DependentsLive` and `DependentDetail` while a live generation names the id; a refused retire
  writes nothing (lines 565-572, 904-905, 1380, 1395).

Round-2 MINOR 8, 9, and 10 are also applied (lines 277, 344-349, 561-564).

## BLOCKING

None.

## MAJOR

### 1. (§6.4, line 422) One set `S` serves the digest and promotion, and they need different members

Full title: The closure set `S` is used both as the digest content and as the promotion copy set.

**Problem:** The digest must exclude `ModulePath`, the version label, and the origin (lines
284-286), and cannot contain its own hex id. Promotion must copy the origin row, the id cell, and
the label cells. §6.4 and §6.9 use one set `S` for both. `S` follows "the module's own record chains
along the `d.module.*` dimensions, `d.symbols`, `d.values`, and `d.step`" (lines 426-427). Every
declared root has `M` as a neighbor: the first definition-table cell has `-d.module.definition`, the
first symbol has `-d.symbols`, and the op enumeration has `-d.module.ops`. The depth-first walk
visits all neighbors (lines 449-451), so `M` is numbered with its value, the digest of its
`ModulePath` text (line 326, line 456). From `M` the walk reaches `+d.module.id`,
`+d.module.origin`, and `+d.module.version`. One of two things then happens:

- The three cells are in `S`. The digest includes the path, the version, the origin, and the hex id
  of the `ModuleId` being computed. That is circular, and it contradicts lines 284-286 and OAF-14
  ("equal bytes with different origins keep distinct attributions", line 2678), because different
  origins would then give different ids.
- They are not in `S`. Each edge to them is an edge that leaves `S`, and the rule at line 444
  refuses it with `FaultKind::Unresolved`. If the walk got past that, `followEdge` returns false for
  any `to` outside `S` (lines 656-657), so promotion drops the origin row, the id cell, and the
  version label. The R2 MAJOR 3 fix then never takes effect.

**Evidence:** Lines 284-286, 326-329, 422-427, 449-456, 654-657, 2678. `Z/arena_manifold.cpp:3204`
adds every edge target to `order`, and `:3738-3740` skips a link whose target is not in `real`, so a
cell outside the allowed set is silently not written.

**Fix:** Define two sets in §6.4 and use the second in §6.9.

1. The digest walk treats `M` as the module header. An edge whose neighbor is `M` is emitted as
   `(dimension text, ±1, module)` with no index. `M`'s value, `+d.module.id`, `+d.module.version`,
   and `+d.module.origin` are not numbered or hashed. The manifest records (format, ABI range,
   dependency and binding, service, extension) are hashed in the canonical order of line 281
   straight from their cells, and the walk neither numbers nor re-enters them.
1. `S_copy` is the digest set plus the header cell `M`, the id, version, and origin cells, and the
   manifest records. `followEdge` and the vouch list use `S_copy`. Cost: one more set built in the
   same single walk.

Add to §16.1: "two packages of the same bytes with different path, version label, and origin compute
one `ModuleId`, and promoting either carries its own origin row".

### 2. (§6.9, lines 654-669) Boundary references: the import case has no producer, and the walk bypasses `followEdge`

Full title: Boundary references have no decidable membership test, and promote's relocation branch
bypasses the edge predicate.

**Problem:** Three linked defects.

1. §6.4 follows "the targets of reference cells" (line 428) and also says "a dependency module's
   cells are never in `S`" (line 435). A reference cell whose target is a cell of another module
   satisfies both rules in opposite ways. The text does not say which wins, and does not say how a
   cell is known to belong to another module. The document's own rules say no cell holds a pointer
   to a dependency's cell: a `SymbolRef` is "never a cell number" (line 146), and a dependency
   record "carries the dependency's hex `ModuleId` and no pointer to its module cell" (lines
   404-406). The import bullet (lines 440-441) reads the boundary "from the binding record that
   names it", but a binding record holds an export name and no cell, so there is no map from the
   outside cell to a binding. No cell shape of a call to an import is given, so the digest rule and
   step 5 of §6.9 ("Map imported symbols to the destination's exact dependency modules", line 664)
   describe something no table row produces.
1. `followEdge` is consulted "before it discovers a `pos` or `neg` neighbour" (lines 657-658). The
   relocation branch is a second way into the walk. For a vouched handle it inserts the handle's
   target into `order` and the frontier without any edge check (`Z/arena_manifold.cpp:3180-3188`).
   The vouch list is "every `OpHandle` cell [the closure walk] visits" (lines 643-646), so a
   boundary reference cell is vouched and its target is pulled in. The predicate does not keep "no
   other module, no `home`" out of the walk (lines 657-658).
1. Step 6 relies on `PromoteReason::ReferenceTargetOutsideWalk` "already" refusing an outside target
   (lines 665-667). That check at `Z/arena_manifold.cpp:3243-3246` can fire only when a vouched
   handle's target is not in `seen`. The relocation branch has just put every target of an expanded
   ephemeral handle in `seen`, so for an ephemeral handle the refusal is unreachable. An unvouched
   one is refused as `UnvouchedReference` (`:3236-3244`), but the loader just vouched it.

**Evidence:** Lines 146, 404-406, 428, 435, 440-441, 643-646, 656-669;
`Z/arena_manifold.cpp:3180-3188` (`seen.insert(*target)`, `frontier.push_back(*target)` with no
predicate), `:3236-3246`.

**Fix:** Pick the shape of an import reference in §6.2 and let the rest follow.

1. Preferred, no register entry: a call to an import names it by the binding record's zero-based
   rank position in `M +d.module.dependency` and `+d.module.binding`, as an Int64 scalar, the same
   way `DefinitionRef` is a rank position. Then no cell holds a cross-module link. Delete the import
   bullet at lines 440-441 and step 5 at line 664. Any reference cell whose target belongs to
   another module is refused with `FaultKind::Unresolved` at digest time, which settles the conflict
   between lines 428 and 435. Say how ownership is decided: a target is the module's own exactly
   when the closure walk reached it from `M`'s roots.
1. A reference cell naming `home` is a boundary and is left off the vouch list. `promote` already
   maps a non-ephemeral `home` target (`Z/arena_manifold.cpp:3228-3252`); add that this relies on
   `home` not being ephemeral and test it in a base-less arena.
1. Replace lines 665-667 with the refusals that exist: `Unresolved` from the closure walk, and
   `UnvouchedReference` for a handle not on the vouch list. Delete the `ReferenceTargetOutsideWalk`
   citation, or make `followEdge` also gate the relocation branch and add that to PR-7's price.

### 3. (§6.4, lines 447-458) The canonical numbering visits links only, and the set is larger than its links

Full title: The depth-first numbering covers link edges only, so cells reached by reference or
operand have no position.

**Problem:** `S` contains reference-cell targets and the instruction walk's cells (lines 428-431),
and the text says that walk "follows opcode operands, not links". The numbering paragraph visits
only "neighbors in ascending bytewise order of the dimension cell's text" (lines 449-450). A
reference cell hashes as `(role, index of its target)` (line 457), so its target needs an index. A
cell that is in `S` only by a reference or operand edge is reached by no neighbor visit, and the
text gives it no place in the order. Two implementers will place it differently, and two machines
then compute different `ModuleId`s for the same module. Three smaller ambiguities add to this:

- "ascending order of the dimension text, `POS` before `NEG`" can mean `POS` then `NEG` per
  dimension, or all `POS` edges first.
- Line 426 limits the followed links to `d.module.*`, `d.symbols`, `d.values`, and `d.step`, while
  line 437 emits "every content edge of a numbered cell". Frame and closure records carry other
  dimensions (`d.vortex.*`, line 345), so it is unclear whether those edges are emitted, omitted, or
  refused as leaving `S`.
- A cell can be in the digest by neighbor visit and also be the target of a reference seen earlier.
  Which visit numbers it is not stated.

**Evidence:** Lines 426-431, 437, 447-458.

**Fix:** State the order completely.

1. A numbered cell's neighbors are visited by dimension text ascending, within one dimension `POS`
   then `NEG`. Every dimension of the cell except `d.stdlib`, `d.dims`, and the header exclusions of
   MAJOR 1 is a content edge. The "followed dimensions" list in §6.4 line 426 is deleted.
1. A reference cell has one extra pseudo-edge named `ref` followed by its role text, ordered after
   all dimension edges. An instruction cell has one pseudo-edge per operand wing, named `wing`
   followed by the slot index, in the same position. Visiting a pseudo-edge numbers its target on
   first visit.
1. Add a conformance case to §16.1: the same module built twice with the dimensions minted in a
   different order has one `ModuleId`, and a module whose constant is reached only through an
   operand slot is stable.

### 4. (§6.7, lines 556-560, 603-606; §7.2, lines 905-917) Duplicate generations of one id cannot be addressed

Full title: `(ModuleId, origin)` makes two live cells per id, and the ABI names modules by id alone.

**Problem:** §6.7 allows two live module cells with one `ModuleId` and different origins (lines
556-558). Every entry point that selects a module takes the `ModuleId` only: `retire(base, id)`,
`instantiate(set, id, ...)`, `lookup(...) → ModuleId`, and `SymbolRef` (lines 905-917). Four
questions have no answer in the text:

1. `retire(set, id)` unlinks which cell? If it unlinks one, the other keeps the id live and every
   dependent keeps resolving, so `DependentsLive` was never needed. If it unlinks both, say so.
1. Is an arena-born module with no origin the same pair as an imported copy of the same bytes whose
   row names the author's op? "Absent" is neither equal nor unequal to a concrete origin in the text
   (lines 302-306). The two readings give one generation or two, and the choice shows in the rank.
1. The installer "checks the path and `ModuleId`" before it builds (lines 604-606), while
   publication compares the pair. The standard library, installed twice in one context, is the first
   case where they differ.
1. When is the pair checked? If it is checked at publish, after `promote` has already written the
   cells, a duplicate import leaves a complete unreachable copy in an append-only store. The
   promotion path (lines 643-670) computes the id before writing, so the check can come first.

**Evidence:** Lines 302-306, 556-560, 603-606, 905-917, 2678.

**Fix:** Add four sentences to §6.7.

1. `retire(set, id)` unlinks every live cell with that id, in rank order, and `DependentsLive` is
   evaluated once against dependents outside that group. `instantiate` and `lookup` bind to the
   earliest cell of the id, as `resolve` already does at line 558.
1. An absent origin equals only an absent origin. In a store every cell has an origin (its own
   `MakeCell` op, or the row), so the case arises only in an arena. State that in §6.1.
1. The installer uses the same pair as publication.
1. The pair is computed in `verifyAndLink`, before any cell is written, and a duplicate returns the
   existing generation without calling `promote`.

Add one row to §16.1: retire of an id that has two generations unlinks both, and a dependent of
either blocks it.

## MINOR

### 5. (§6.7, line 565) The retire sentence assumes a successor, and the persisted writer is unnamed

`link(prev, d.stdlib, POS, next)` needs a `next`. When the module is the tail, or the only module,
use `unlink(prev, d.stdlib, POS)` (`Z/arena_manifold.hpp:999-1002`); `prev` is `home` for a sole
module. The doc also says "in a store its history stays in the ops" (line 573) without naming the op
that unlinks. It is a `Store::setLink` with `std::nullopt`, as `promote` writes a clear
(`Z/arena_manifold.cpp:3733-3735`). A `ModuleSetHandle` is also called "a snapshot of that rank"
(line 586) though `publish` takes a `base` that may be older than the rank, so say that a snapshot
is a subset of the rank and that `DependentsLive` reads the rank and not `base`.

### 6. (§6.9, lines 659-661) The closure bound is checked after the walk it bounds, and counts the wrong unit

"The size of `S` is checked against `vortex.module.max_closure_cells` before the walk starts."
Computing `S` needs a walk. Say the closure walk stops at the setting plus one. `promote`'s `maxOps`
compares `order.size()`, which also holds every dimension cell discovered at
`Z/arena_manifold.cpp:3204` and every carried dimension (`:3208`), so `maxOps` must be set to
`|S_copy|` plus the dimension cells or a module inside the bound fails with `BudgetExceeded`.

### 7. (§6.2, lines 319, 349, 1758) A capture-mode ordinal with one legal value

"Capture mode" is listed as a closed enumeration field and `+d.module.mode` is one of the 34 names,
while §9.1 says the core has one capture mode and `CaptureSlot` has only a name (line 1761). A field
whose only legal value is 0 is stored data with nothing to decide. Delete `+d.module.mode` (33
names, PR-12) and reintroduce it with the first second mode, under `ext.migration` or
`ext.resources`.

### 8. (§6.1, lines 296-306) The origin row is an unverified claim

A package states its own origin, and nothing checks it. `verify` should at least require that the
`ForeignOpHandle` descriptor parses (`readForeignOpHandle`, `X/foreign_op_handle.hpp:33-35`), and,
when the author's history is available, that the op is a `MakeCell` whose cell carries the same
`ModuleId`. When the history is not available the origin is recorded as an unverified assertion. The
full answer belongs to the trust root (U-Q12); one sentence in §6.1 is enough for now.

VERDICT: NOT CONVERGED
