# Round 2 critique: Xanadu / ZigZag Purist

**Review Target**: `design/vagent-harmonization-and-missing-features-implementation-plan.md`
(governs P26–P38)\
**Companion**: `design/vagent-metacircular-missing-features.md` §7–§9\
**Paths**: all paths repo-root-relative; code citations verified against worktree HEAD `0a9369ff`
(post `580c211e` whole-space promote/relocation marks, `446337db` stdlib store image).\
**Tally**: 0 BLOCKING, 2 MAJOR, 4 MINOR.

______________________________________________________________________

## 1. Round 1 Finding Dispositions

All five prior findings are **RESOLVED** in the plan text:

- **ZIGZAG-01 (MAJOR) — RESOLVED.** Plan §2.2 D3 (lines 177–184) mandates `d.dims` head +
  `+d.mesh.relocation` targets in `extraRoots` and `boundStore_->repointCurrentVersion()`; D2 adds
  `budget: Opt<Int>` defaulting from `grant.maxCells`. Landed `zzPromote`
  (`vortex_stdlib.cpp:7268–7297`) already does `dims_.dims` + `shadowOrder()` + repoint + `maxOps`;
  the residual relocation-harvest gap is carried as MINOR-5 below.
- **ZIGZAG-02 (MAJOR) — RESOLVED.** Plan §2.3 D6 (lines 210–224) specifies `const CellValue &key`
  with type-aware comparison (lexicographical `Str`, numeric `Int64`, index `CellRef`). Landed
  `mapSet`/`mapGet`/`mapHas`/`mapKeyCell` CellValue overloads + `compareCellValues`
  (`vortex_stdlib.cpp:99–137, 3679–3841`).
- **ZIGZAG-03 (MINOR) — RESOLVED.** Plan §5.1 D1 (lines 551–553) now cites
  `OpcodeKind::Eq`/`Find`/`Linked`/`Branch` — all real (`vortex_vm.hpp:39–105`).
- **ZIGZAG-04 (MINOR) — RESOLVED.** Plan §2.3 D6 (lines 219–224) documents descent tracking plus
  minimum-key splice via `mapRoot`. Landed code achieves the same O(1) via rank-neighbor reads
  (`step(current, d.step, NEG/POS)`, `vortex_stdlib.cpp:3750–3812`).
- **ZIGZAG-05 (MINOR) — RESOLVED.** Plan §2.3 D9 (lines 232–235) forbids `zzDelete` on key cells
  without rebalancing; deletion deferred beyond Phase 1.

The Round 2 problems are new: the plan's Phase 1 describes substrate that has already landed, and
two topological persistence gaps survive in what it specifies and what landed.

______________________________________________________________________

## 2. Topological Verification of Landed Substrate (Passed Checks)

Before the findings, the checks that passed — the plan's manifold claims verify against the real
implementation:

- **2-degree BST**: `mapSet`/`mapKeyCell` (`vortex_stdlib.cpp:3679–3815`) descend `mapRoot +d.grab`
  → root, then `d.left`/`d.right` POS with reciprocal NEG backlinks written by
  `ArenaManifold::link`. Per node: `deg+ ≤ 1`, `deg- ≤ 1` on every dimension. `+d.values` key→value,
  `+d.step` in-order rank with `mapRoot` as head sentinel — the minimum-key splice routes through
  `pred == mapRoot` correctly (`vortex_stdlib.cpp:3750–3760`). No fan-in anywhere.
- **`d.dims` edge handling in promote**: `promote()` skips `d.dims` edges unless `budget.wholeSpace`
  (`arena_manifold.cpp:1845–1848`), discovers every walked edge's dim cell as a non-expanded leaf
  (`discover(edge.dim, false)`, line 1862) so dim endpoints still mint and `real.find(edge.dim)`
  (line 2212) succeeds — links along encountered dims are preserved. The `d.dims` directory rank
  itself requires an `extraRoots` seed or `wholeSpace`, exactly as the plan requires.
- **`zzPromote` hypertime continuity**: parent = `primaryCurrentVersion()`, then
  `repointCurrentVersion(promoted->version)` (`vortex_stdlib.cpp:7289–7296`) — sequential promotions
  chain linearly, matching `vortex_host.cpp:~403`.
- **`std:hypertime`/`Chronofilade`**: `MaxLiftingPower = 18`, `lowestCommonAncestor`,
  `jumpAncestor`, `depth` all real (`chronofilade.hpp:86–118`);
  `Store::children/latest/ currentVersions/primaryCurrentVersion/repointCurrentVersion/chronofilade`
  all exist (`store.hpp:286–290, 856–890`);
  `MicroversionId::parse/str/parent/next/branch/branchLetters/ path/isAncestorOf/operator<=>` all
  exist (`microversion.hpp:103–165`).
- **Spawn-image isolation**: plan §5.4/§6.4 + invariant 3 keep `CellRef` intra-arena and exchange
  only `MicroVersion` across actors; refused alternatives §9.1/§9.5 bar raw `CellRef` and
  stringly-typed versions. No raw `CellRef` leaks specified. 2-degree is preserved because each
  actor rebuilds its own `Manifold` from store ops.
- **`zzCloneToChain`**: already rank-tail appends on both `d.clone` (`symbolOp`) and `d.spin`
  (`targetCell`) — `vortex_stdlib.cpp:6366–6381`.

______________________________________________________________________

## 3. Findings

### 1. (§2, lines 120–278) Phase 1 substrate already landed — the plan must be re-baselined

**Problem:** Tracks 1A–1D instruct work that is already implemented in this worktree, with stale
anchors and divergent signatures. Executed literally, the plan produces duplicate `DimRef` members,
re-registered modules, and re-minted dimensions; more importantly, the real residual work (hardening
divergences below) is invisible because the plan treats the substrate as absent.

**Evidence:**

- `SystemDimensions` already carries `DimRef left`/`right` (`vortex_core.hpp:58–59`), minted in
  `initGenesis` (`vortex_core.cpp:73–74`) and already listed in `kGenesisDimensionNames`
  (`lineage.hpp:46–56`) — Track 1C Deliverables 1–3 are done verbatim.
- All "missing" `std:zigzag` primitives exist: `zzMakeCell`/`zzTextOf`/`zzSetText`/`zzSetValue`/
  `zzResolveDim`/`zzPromote(root, maxOps)` (`vortex_stdlib.cpp:7225–7297`, decls
  `vortex_stdlib.hpp:347–353`); `boundStore_` is already mutable `xanadu::Store *`
  (`vortex_stdlib.hpp:645`); `setArgs` is wired (`main.cpp:137, 206`).
- `std:env`, `std:io` (64 MiB cap + `consumeWork`, `vortex_stdlib.cpp:7346–7389`), `std:map`
  (`buildMapModule` 7429–7497 exporting `create/set/get/has/keys/len`), and `std:hypertime`
  (`buildHypertimeModule` 7680+, all fifteen functions) are registered in `moduleBuilders_`
  (`vortex_stdlib.hpp:623–626`) with live `#ZZ_*`/`#ENV_*`/`#IO_*`/`#MAP_*`/`#HYPER_*` opcode
  handlers (`vortex_stdlib.cpp:2960–3120, 7499–7678`).
- Every Phase-1 file:line anchor is stale: plan's `vortex_stdlib.cpp:2650–2695` ("association
  lists") now holds `#FUNC_FILTER` builders; `2785–2791` ("linear `mapKeyCell` scan") now holds
  `#COLL_POP_BACK`; `4634–4760`/`4760–4850`/`4850–4960`/`5087–5099` (`zzCloneToChain`) all point
  into unrelated opcode-assembly code — actual locations are 3677–3860, 5840+, 7225–7720, 6366.
- Signature divergence: plan prescribes `Result<CellRef, ZigzagError>` /
  `promote(root, budget: Opt<Int>) : Result<Str, ZigzagError>`; landed API is sentinel-free
  `std::optional<CellRef>` / `std::optional<std::string>` with `std::optional<std::size_t> maxOps`
  (`vortex_stdlib.hpp:347–353`).
- The staleness is not confined to Phase 1: `TokenKind::KwMap`/`MicroVersionLiteral`/`Ellipsis`/
  `QuestionDot`/`DoubleQuestion` (`token.hpp:53–63`), `ExprKind::Match`/`SafeNav`/`Coalesce`/`Map`/
  `WildcardPattern`/`CtorPattern`/`MicroVersionLiteral` + `planArms` (`ast.hpp:92–103, 239`), parser
  support (`parser.cpp:449, 692–714, 907–909`), checker `MicroVersion` typing + hypertime builtins
  (`checker.cpp:1055–1081, 1978, 2281–2292, 2359–2376, 2496–2525, 3098`), and multi-arm clause
  lowering (`decls.cpp:2067–2103`, emitting `Name$2..Name$M` exactly as specified) have also landed.

**Fix:** Re-baseline the plan against `580c211e`/`446337db`/`0a9369ff`: convert Tracks 1A–1D into
"verify + harden" deliverables enumerating the residual divergences (MINOR-3..MINOR-6 below),
refresh every file:line anchor, bless or migrate the landed `std::optional` signatures, and audit
Phases 2–4 for the same landed-vs-pending split before execution.

### 2. (§2.3 line 470, §8 line 776) `CellRef` map keys cannot survive `std:zigzag:promote`

**Problem:** The plan sanctions `K ∈ {Str, Int, CellRef}` but gives `CellRef` keys no persistence
semantics. A `CellRef` is an arena-local dense index; stored as bare `Int64` scalar bits it is
untranslatable at promotion — the promoted microversion silently retains a dead index. This violates
Invariant 1 (lines 87–93) for any `Map<CellRef, V>` that reaches `promote`, including inside a
`spawn image(CellRef)` graph (§5.4) — the metacircular compiler's own symbol tables are the stated
motivation (companion §8.1).

**Evidence:**

- Landed `mapSet` mints every non-`Str` key via `arena.makeScalarCell(v)`
  (`vortex_stdlib.cpp:3712–3721, 3756–3765, 3796–3805`) — unmarked scalar bits, no link to the
  referent. `promote()` cannot read scalar `Int64` content as a reference
  (`arena_manifold.cpp:1871–1895`; `lineage.cpp:258–262` documents "scalar bits promote cannot read
  ... would not promote at all").
- The codebase's own convention for persistable cell references is `refCell()` — an `Int64` cell
  bearing the `d.mesh.relocation → "cell"` mark (`relocation_marks.hpp:46–115`;
  `foreign_op_handle.hpp:24–25`), used for intention `goal`/`plan`/`owner` refs with the comment "a
  bare Int64 dead-reads across the fold" (`meta.cpp:1438–1444`). `mapSet` uses neither the mark nor
  a referent link.
- Even with marks, `zzPromote`'s current relocation chase (MINOR-5) would not harvest them.

**Fix:** Specify one of: (a) `CellRef` keys mint via `refCell()` and `zzPromote` sweeps
`harvestRelocationTargets(arena)`; (b) key cells link the referent on a dedicated dimension so the
referent is graph-reachable and promotes naturally; (c) restrict `CellRef` keys to ephemeral maps
and have the checker reject them in persistable/image-spawn contexts. Option (a) preserves Nelsonian
generality; whichever is chosen, state it in Track 1C/3E.

### 3. (§2.3 line 470, §4.1) Landed checker over-admits key types; `MicroVersion` keys misorder

**Problem:** Plan Track 3E restricts `K ∈ {Str, Int, CellRef}`; the landed checker admits
`{Str, Int, Cell, CellRef, MicroVersion, Bool}` (`checker.cpp:2522–2524`) — a strict superset of the
spec. `MicroVersion` values are stringly-typed at the VM boundary (`hyperLca` re-parses via
`tryParseMv`, `vortex_stdlib.cpp:7503–7509`), so `compareCellValues` orders them as `std::string`
lexicographically (`vortex_stdlib.cpp:128–132`). OSMIC names do not sort lexicographically in replay
order (`@2a10` vs `@2a4` inverts), so a `Map<MicroVersion, V>` builds a BST in wrong order — failed
lookups, exactly the inversion class R1's ZIGZAG-02 targeted.

**Fix:** Reconcile the checker's allowed set to the plan's `{Str, Int, CellRef}` (or explicitly add
`Bool`, which `compareCellValues` orders correctly), and either reject `MicroVersion` keys or
specify comparison via `MicroversionId::operator<=>` on parsed identity rather than string bytes.

### 4. (§2.3, §5.3, §7.1, §8) Unbalanced BST; O(log N) claims unqualified

**Problem:** The plan claims "$O(\log N)$ descent" throughout (§2.3 D6–D8, §5.3 D5, §7.1 map test
row, P37 register "O(log N) traversal replaces O(N) linear scans") and the test row requires
"`mapRoot` stable across rebalances". No deliverable anywhere schedules rotations; the landed BST is
a plain unbalanced tree — zero rotate/balance code exists in `vortex_stdlib.cpp`. Sorted insertion —
the stated motivation (compiler keyword/symbol tables, companion §8.1) — degenerates to O(N) per
operation, recreating the cascade P37 exists to eradicate.

**Evidence:** `mapSet`/`mapKeyCell` (`vortex_stdlib.cpp:3679–3815`) contain only descent, link, and
`+d.step` splice — no rotation path; `grep -i "rotat|balance|avl|redblack"` over
`vortex_stdlib.{hpp,cpp}` is empty. The topology already proves rotation safety (Deliverable 9 +
Invariant 2: `+d.step` invariant, `mapRoot +d.grab` update), so the missing piece is purely an
algorithm deliverable.

**Fix:** Either add a balancing deliverable (AVL or red-black on `d.left`/`d.right` using the
already-specified rotation invariants) or qualify every complexity claim as expected-case and drop
"across rebalances" from §7.1 until rotations exist.

### 5. (§2.2 lines 177–184) `zzPromote` relocation harvest is narrower than the canonical pattern

**Problem:** Deliverable 3 requires "any relocation targets (`+d.mesh.relocation`)". The landed
`zzPromote` (`vortex_stdlib.cpp:7273–7281`) only follows `root`'s single `+d.mesh.relocation` POS
link — which yields the marker cell, not the referent: `markCellRelocation` links
`slot +d.mesh.relocation → marker("cell")` (`relocation_marks.hpp:70–78`), while the referent lives
in the slot's `Int64`/`OpHandle` value decoded by `relocationTarget` (`relocation_marks.hpp:44–63`).
The canonical `harvestRelocationTargets(arena)` sweeps all marked slots arena-wide and is what
`seedProgramImage` uses (`lineage.cpp:264–265`, `relocation_marks.hpp:107–115`). `zzPromote` also
never sets `budget.wholeSpace` (`vortex_stdlib.cpp:7287–7291`), relying solely on the `d.dims`
extraRoot — adequate for the directory, but narrower than `exportImageToStore`'s whole-space fold
(`6754–6757`).

**Fix:** In the re-baselined Track 1B, replace the single-link chase with
`harvestRelocationTargets(core_.arena())` appended to `extraRoots`; keep `shadowOrder()` and
`repointCurrentVersion` as landed; consider a `wholeSpace` option for image-grade promotes.

### 6. (§2.4 lines 250–278) `std:hypertime` fabricates answers for foreign-store versions

**Problem:** Track 1D specifies happy-path hypertime queries but no store-membership semantics.
Landed `hyperLca` falls back to common-prefix of `path()` strings when `indexOf`/`chronofilade`
resolution fails (`vortex_stdlib.cpp:7511–7544`); `hyperDepth` falls back to `path().size()`
(7565–7577); `hyperJumpAncestor` falls back to repeated `parent()` (7579–7600); `hyperChildren`
returns `{}` when `boundStore_` is null (7614–7625). `MicroversionId::parse` accepts any well-formed
name, so a `@2a4` minted against store A parses cleanly yet names nothing in store B — the string
fallback then reports a "common ancestor" that is pure name arithmetic, not hypertime truth. In a
swarm exchanging `MicroVersion` values (§6.4, companion §9.5), a foreign-store literal silently
yields fabricated ancestry.

**Fix:** Specify membership validation: for `lca`/`depth`/`jump_ancestor`/`children`,
`segmentedOps().indexOf(mv)` must resolve in the bound store or the call returns
`none`/`HypertimeError` — never a name-prefix approximation. Pure naming primitives
(`parent`/`next`/`branch`/`to_str`/`parse`) may remain name-arithmetic, documented as such.

______________________________________________________________________

## 4. Verdict

The plan's topological specification is purist-sound: the orthogonal `d.left`/`d.right` BST with
`mapRoot` anchor, rotation-invariant `+d.step`, `d.dims`-aware promotion, and `MicroVersion`
spool-mesh exchange all verify against Nelsonian 2-degree reciprocity and the landed substrate.
However, the document describes already-landed Phase 1 work as pending (Finding 1, MAJOR), sanctions
a `CellRef` key type that cannot survive promotion (Finding 2, MAJOR), and carries four residual
spec gaps (MINORs 3–6) that the re-baselined plan must absorb.

```text
VERDICT: REVISE
BLOCKING: 0
MAJOR: 2 (Finding 1 re-baseline, Finding 2 CellRef-key persistence)
MINOR: 4 (key-type over-admission, unbalanced BST, relocation harvest, hypertime fallback)
```
