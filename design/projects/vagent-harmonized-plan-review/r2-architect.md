# Round 2 Critique: System Architect

**Target**: `design/vagent-harmonization-and-missing-features-implementation-plan.md` (P26–P38,
Phases 1–6)

**Repository Root**: `/data/git/gleditor-restore/.worktrees/metacircular-compiler` — all paths below
are relative to that root.

**Round 2 Protocol**: Prior findings re-verified against the current document; fresh audit of the
phase DAG, Spool-Mesh isolation, resource bounds, and C++-vs-Vortex division of labor. Codebase
cross-checks performed against the live tree (Phase 1 substrate is already landed: `std:env`,
`std:io`, `std:map`, `std:hypertime` at `apps/common/xanadu/vortex/vortex_stdlib.cpp:7302–7727`;
`d.left`/`d.right` minted at `vortex_core.cpp:73–74`; new tokens at `token.hpp:53–63`; 1-based VM
opcodes at `vortex_vm.cpp:1898–1937`).

Tally: 0 BLOCKING, 1 MAJOR, 5 MINOR.

______________________________________________________________________

## 1. Disposition of Round 1 Findings

- **MAJOR-ARCH-01 (Quine bit-for-bit fallacy) — RESOLVED.** §7.1 line 745 now requires graph
  isomorphism of opcode/descriptor manifolds modulo serial labels and base offsets, identical wing
  topologies, and functional fixpoint $I_2(P) \equiv I_3(P)$, extended to a Stage-3 chain. This
  matches the authoritative protocol in
  `design/vagent-metacircular-compiler-implementation.md:819–825`.
- **MAJOR-ARCH-02 (Phase 5 dependency inversion) — RESOLVED.** §6 is now Sub-Phases 5.1 (compiler
  passes `lexer..decls.vagent`) → 5.2 (`StagedCompiler`, `compiler.vagent`) → 5.3 (`mind`,
  `arbitration.vagent`) → 5.4 (`CompilerCoordinator`, `coordinator.vagent`). The order is correct;
  verified in §2.2 below.
- **MAJOR-ARCH-03 (`spawn image` cannot ingest `MicroversionId`) — RESOLVED.** §5.4 line 641
  specifies `spawn image(root: CellRef | MicroVersion, grant: ActorGrant)`. Invariant 1.1(3) (lines
  105–106), §6.4 `tell UnitCompiled(path: Str, version: MicroVersion)` (line 722), the P29 register
  (line 768), and §9's refusal of stringly-typed microversions (lines 803–807) are mutually
  consistent. Strongly typed `MicroVersion` is strictly better than the `Str` overload originally
  recommended.
- **MAJOR-ARCH-04 (Phase 3 parallelizability & layering leak) — PARTLY.** The layering leak is
  fixed: Track 3A no longer touches `compiler.cpp`; VM opcode indexing moved to
  `vortex_vm.cpp:1898–1937` and subscript lowering is consolidated in Track 4C
  (`compiler.cpp:770–790, 1730–1765`, line 613). The 3.1/3.2 sub-phase split is implemented (lines
  415–533). Residual: Tracks 3A/3B/3E/3F still share `checker.cpp` at overlapping ranges inside
  Sub-Phase 3.1 — Finding 2.
- **MINOR-ARCH-01 (fuel/quota in `read_file`) — PARTLY.** Fuel deduction via `consumeWork` is now
  mandated (lines 90, 144, 147) and implemented (`vortex_stdlib.cpp:7356, 7378`). Arena quota
  enforcement via `setExecutionLimits` and scratch lifecycle remain unspecified — Finding 4.
- **MINOR-ARCH-02 (`budget` param in `promote`) — RESOLVED.** Line 174:
  `promote(root: CellRef, budget: Opt<Int>) : Result<Str, ZigzagError>` with
  `PromotionBudget::maxOps` defaulted from `grant.maxCells`.
- **MINOR-ARCH-03 (mapRoot splice spec) — PARTLY.** $O(1)$ predecessor/successor descent tracking
  and minimum-key splicing are now specified (lines 219–224) and correctly implemented
  (`vortex_stdlib.cpp:3771–3811`). Empty-map first-insert anchor and balance-metadata storage remain
  unspecified — subsumed by Finding 1.

______________________________________________________________________

## 2. Verification of Claimed Round 1 Fixes

### 2.1 Quine Criterion (MAJOR-ARCH-01) — VERIFIED

Line 745 replaces bit-for-bit identity with graph isomorphism modulo serial labels and base offsets
plus functional fixpoint $I_2(P) \equiv I_3(P)$, and extends the chain to Stage-3 self-compilation.
This matches the authoritative protocol in
`design/vagent-metacircular-compiler-implementation.md:819–825` (isomorphism modulo serial-keyed
labels, identical `+d.refs` relocation chains, `registration(h) == "committed"`). RESOLVED.

### 2.2 Phase 5 Restructure (MAJOR-ARCH-02) — VERIFIED, No New Inversion

The four sub-phases order correctly: migrated passes (5.1) → pipeline composing them (5.2) → runtime
modules (5.3) → swarm coordinator consuming both (5.4). `StagedCompiler` mounts `fragment.vagent`
(line 701), which lands in 5.1 — no inversion. `CompilerCoordinator` spawns workers running the
compiled pipeline and receives typed `MicroVersion` handles (line 722); it depends on 5.2 and on P38
hypertime plumbing from Phases 1–4, all of which precede Phase 5. The 11-file stdlib inventory (9 +
`mind.vagent` + `arbitration.vagent`) matches the corrected list from disposition M-08;
`compiler.vagent`/`coordinator.vagent` are correctly absent from the on-disk `stdlib/` directory
pending 5.2/5.4. No new dependency inversion found.

### 2.3 `spawn image` Typing (MAJOR-ARCH-03) — VERIFIED

`CellRef | MicroVersion` closes the Spool-Mesh gap without reopening the stringly-typed hole that §9
explicitly refuses (lines 803–807). `std:hypertime:parse` (line 278) provides the
`Str → MicroVersion` bridge for coordinator-side handles. Consistent across invariant, deliverable,
register, and test matrix (line 743: "Arbitrary `Str` rejected").

______________________________________________________________________

## 3. Findings

### 1. (§2.3, lines 212–776) BST Balancing Algorithm Never Specified — O(log N) Claim Unfounded

**Problem:** Track 1C claims $O(\log N)$ descent on `d.left`/`d.right` (line 212), $O(\log N)$
lookup replacing the $O(N)$ `+d.vars` scan (lines 225–226), and the test matrix makes "$O(\log N)$
descent" and "`mapRoot` stable across rebalances" pass criteria (line 739); the register repeats
"$O(\log N)$ traversal replaces $O(N)$ linear scans" (line 776). Yet no balancing scheme, trigger
condition, or balance-metadata storage is specified anywhere in the plan. The companion proposal
left the choice open — "balancing rotations (AVL / Red-Black)"
(`design/vagent-metacircular-missing-features.md:746`) — and the plan, which exists to resolve such
choices, never does. Invariant 1.1(2) and §2.3 Deliverable 8 discuss rotation *invariance* of
`+d.step` but never say when rotations happen or what triggers them.

**Evidence:** The landed implementation confirms the gap: `VortexStdLib::mapSet`
(`apps/common/xanadu/vortex/vortex_stdlib.cpp:3707–3815`) is a plain unbalanced BST — descent,
insert, and `+d.step` splicing only; `grep -n "rotat\|balance\|AVL\|height"` over
`vortex_stdlib.cpp/.hpp` returns zero hits. Sorted-key insertion — the dominant real-world pattern
for compiler symbol tables, the stated motivation at `vagent-metacircular-missing-features.md:54` —
degenerates the tree into a linked list: $O(N)$ descent per operation, strictly worse constants than
the linear rank scan it replaces, and $O(N^2)$ to build. The Phase 6 pass criterion is then
unverifiable as written.

**Fix:** Specify the balancing contract in §2.3: choose a scheme (AVL with per-node height in scalar
bits via `ArenaManifold::setValueBits`, weight-balanced, or scapegoat — the scalar-bits option
preserves the 2-degree topology with zero extra cells/dimensions), state the rebalance trigger and
its amortized bound, and state where parent pointers live (needed for rotations under the deg$^-
\le 1$ constraint — `d.left`/`d.right` give child links; a parent backlink dimension or
stack-discipline descent must be named). Alternatively, descope honestly: declare expected-case
$O(\log N)$ with a documented rebuild/compaction policy and weaken the test criterion accordingly.
As written, an implementer following the plan produces a structure that fails its own stated
complexity guarantee.

### 2. (§4.1, lines 421–422, 443, 464, 486) Sub-Phase 3.1 Tracks Still Collide on `checker.cpp`

**Problem:** The 3.1/3.2 split serializes the cross-sub-phase hazards, but inside Sub-Phase 3.1 four
tracks still target overlapping `checker.cpp` ranges: 3A `1380–1405, 1960–1985`; 3B
`700–740, 1850–1890, 1960–1990`; 3E `1385–1395, 2060–2085, 2450–2490`; 3F `1970–2020, 2450–2500`.
The ranges `1380–1405 ∩ 1385–1395`, `1960–1985 ∩ 1960–1990 ∩ 1970–2020`, and `2450–2490 ∩ 2450–2500`
are direct overlaps. The plan never states whether tracks within a sub-phase may execute in
parallel; if they may, the merge-collision hazard from R1 persists at half strength.

**Evidence:** Line ranges as cited above; `P31sub --> P32sub` (line 52) is the only intra-Phase-3
ordering edge in the DAG.

**Fix:** Add one sentence to §4 stating tracks within a sub-phase are serialized (or assign each
track disjoint helper-function ownership inside `checker.cpp`, e.g. per-proposal `infer*`/`check*`
methods, so parallel execution is file-safe). Cheap fix; removes ambiguity for the orchestrating
workflow.

### 3. (§5.4, lines 648–650) Child `ActorGrant` Bound and Image-Cache Lifecycle Unspecified

**Problem:** Two resource-lifecycle gaps in Track 4D. (a) Lines 649–650 grant the child "inherited
`ActorGrant`" with no subordination constraint, but the accepted proposal resolution requires "a
sub-grant bounded by the parent's `ActorGrant`"
(`design/vagent-metacircular-missing-features.md:1086`, Open Question 3 — Accepted). Without an
explicit `child.maxCells ≤ parent.remainingCells` /
`child.maxInstructions ≤ parent.remainingInstructions` bound, an actor can multiply its effective
quota by spawning children recursively. (b) Line 648 anchors rebuilt manifolds "in a runtime image
cache keyed by `MicroversionId`" with no capacity bound or eviction policy; each cached `Manifold`
can be large, and swarm workloads cycling many microversions grow the cache without limit across
turns.

**Evidence:** Plan lines 648–650 as cited; proposal Q3 at
`vagent-metacircular-missing-features.md:1086`; no cache-bound language anywhere in §5.4 or §9.

**Fix:** Specify the sub-grant constraint explicitly in Deliverable 5 (child grant fields clamped to
the parent's *remaining* budget, not merely copied), and give the image cache a bound (e.g. an LRU
cap in cells/manifolds, or tie residency to the spawning turn's arena mark so caches are reaped at
commit).

### 4. (§2.1, lines 89–90, 143–147) `read_file` Scratch Lifecycle & Memory Quota Still Vague

**Problem:** MINOR-ARCH-01 is half-fixed: fuel deduction via `consumeWork` is now mandated (lines
90, 144, 147) and implemented (`vortex_stdlib.cpp:7356, 7378`). But "ephemeral scratch string" never
says *where* the scratch lives or how it is reaped: the implementation buffers up to 64 MiB in a
host `std::string` (`ioReadFile`, `vortex_stdlib.cpp:7347–7367`) before materializing a cell, so a
single call can transiently hold ~64 MiB host-side plus the encoded cell payload, and repeated calls
are only throttled by fuel, not by any arena/quota check (`ArenaManifold::setExecutionLimits`,
`arena_manifold.hpp:483`). No `arena.mark()`/`release()` scoping is specified for the ingest path.

**Evidence:** Plan lines 89–90 ("capped at 64 MiB and deducting fuel"), 143–145 ("ephemeral scratch
string"); implementation `ioReadFile`/`ioReadStdin` at `vortex_stdlib.cpp:7347–7386` show host-side
buffering with per-chunk `consumeWork` but no quota refusal path.

**Fix:** One sentence in §2.1: state that ingest is bounded by the actor's configured scratch quota
— refuse with `Err(IoError:ResourceLimit)` when the arena's remaining cell/work budget cannot hold
the payload — and specify the scratch lifetime (host buffer freed on return; cell-side text subject
to normal arena reclamation). Keeps the Nelsonian read-only posture while closing the last DoS seam
R1 flagged.

### 5. (§1.1/§5.4/§2.2) `MicroVersion` Plumbing Wording & Undocumented Conversion Step

**Problem:** Two small consistency gaps in the typed-handle story. (a) Invariant 1.1(3) says
`spawn image` accepts "unforgeable `MicroVersion` literals `@<id>`" (lines 105–106), but Track 4D
accepts *any* strongly typed `MicroVersion` — necessarily so, since coordinator handles arrive via
`tell` and via `std:hypertime` navigation (`parent`, `next`, `parse`), not only literals. The
invariant's narrower phrasing should match the deliverable. (b) `promote` returns `Str` (line 174),
yet Track 4D keys the image cache by `MicroversionId` and spawns by `MicroVersion` (lines 646–648);
the `Str → MicroVersion` conversion via `std:hypertime:parse` (line 278) is never mentioned in the
spawn flow, leaving an undocumented mandatory step (or an invitation to re-stringify, which §9
refuses).

**Evidence:** Lines 105–106 vs 641; line 174 vs 278 and 646–648.

**Fix:** Reword invariant 3 to "a `CellRef` or a typed `MicroVersion` (literal `@<id>`, parsed, or
received)"; add one clause to Track 4D Deliverables 1–2 noting the
`promote → Str → std:hypertime:parse → MicroVersion` conversion before cache keying.

### 6. (§6.2 line 692, §6.4 line 713) Stale Track Labels; Missing Bootstrap-Verification Gate

**Problem:** §6.2 labels itself "Track 5A" and §6.4 "Track 5B" — leftovers from the pre-split Phase
5 where 5A/5B meant different groupings (old 5B was the stdlib migration now spread across 5.1/5.3).
Sub-Phases 5.1 and 5.3 carry no track labels, so the naming is asymmetric and misleading.
Additionally, only Sub-Phase 5.1 states "verified using the C++ bootstrap compiler" (line 678); the
two *new* `.vagent` artifacts (`compiler.vagent`, `coordinator.vagent`) have no stated verification
gate, though they are precisely the files least likely to be exercised by existing tests before
Phase 6.

**Evidence:** Lines 692, 713 vs 676–688, 703–709.

**Fix:** Relabel §6.2/§6.4 as Track 5A′/5B′ or drop track labels entirely in favor of sub-phase
numbers; add "each new module is compiled and smoke-executed by the C++ bootstrap compiler before
the sub-phase closes" to the Deliverables of 5.2 and 5.4.

______________________________________________________________________

## 4. Lane Checklist Summary

- **Phase DAG**: $1 \to 2 \to 3 \to 4 \to 5 \to 6$ holds; Sub-Phase 5.1→5.4 ordering verified
  against module dependencies (`StagedCompiler` needs migrated passes + `fragment.vagent`;
  `CompilerCoordinator` needs `StagedCompiler` + typed `MicroVersion` exchange). No new inversions.
  Residual intra-3.1 file overlap → Finding 2.
- **Spool-Mesh isolation**: `CellRef | MicroVersion` typing is consistent and superior to the R1
  `Str` recommendation; zero raw `CellRef` leaks mandated (lines 724–725). Literal-vs-value wording
  nit → Finding 5.
- **Resource bounds**: 64 MiB cap + `consumeWork` fuel present; quota enforcement, sub-grant
  bounding, and image-cache bounds missing → Findings 3, 4.
- **C++-vs-Vortex division of labor / duplication**: No unjustified new C++ helpers. Phase 1
  proposals are the already-landed `std:io`/`std:env`/`std:map`/`std:hypertime` modules — bindings
  over existing `MicroversionId`/`Chronofilade`/`ArenaManifold` APIs, not duplicated value-encoding
  or rank-walking. `zzPromote` correctly reuses `extraRoots` + `repointCurrentVersion`
  (`vortex_stdlib.cpp:7268–7300`). The `.vagent` stdlib passes mirroring C++ passes are the
  sanctioned bootstrap/hosted duality, not a DRY violation.
- **Performance/memory sympathy**: map BST balancing unspecified → Finding 1. Per-lookup
  `CellValue(std::string(key))` copies in the `string_view` overloads (`vortex_stdlib.hpp:378–387`)
  are a code-level nit outside this document's scope.

______________________________________________________________________

## 5. Verdict

`VERDICT: REVISE`

All four Round 1 MAJOR findings are resolved or substantially remediated, and the Phase 5
restructure is architecturally correct. One new MAJOR remains: the tree-backed map's balancing
contract — the mechanism that makes its headline $O(\log N)$ claim true — is specified nowhere, and
the landed code confirms the gap. Findings 2–6 are MINOR specification tightenings. Resolve Finding
1 to reach convergence.
