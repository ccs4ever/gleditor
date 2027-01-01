# Round 9 critique: Technical Writer (`writer`) — P39 "Full-Range Map Values" delta

**Target**: `design/vagent-harmonization-and-missing-features-implementation-plan.md`
**Companion**: `design/vagent-metacircular-missing-features.md` (§10 register `:997`, P39 row `:1012`)

**Paths**: repo-root-relative to `/data/git/gleditor-restore/.worktrees/metacircular-compiler`.
All line cites are against the current **1371-line** text (md5 `ae24c95c…`, stable across
polling). Note for disposition: the plan was amended *during* this round — the delta grew
from the r8-certified 1283-line text (the version `r9-zigzag.md`/`r9-ergo.md`/
`r9-architect.md` cite, e.g. their `:280–356`/`:965–979`/`:1215` anchors) to the current
1371-line text, which already absorbs their majors (store/read contract `:349–364`,
consumer coverage `:365–377`, `()`/`Duration`/`Time` scalar-channel fix `:291–293`,
`Bottom`-channel fix `:389–391`, copy-on-store refused item `:1357–1366`, expanded P39
file list `:1295`). This review assesses only the current text.

Checks: full read of the delta regions (Track 1C item 5 `:241–426`, Track 4C items 5–6
`:1025–1094`, §7 `:1245–1272`, §8 `:1276–1301`, §9 `:1305–1371`), grep sweeps for stale
enumerations/counts/V-domain wording, and file:line verification of ~30 citations against
live source (`compiler.cpp:45–57, 381–383, 387–392, 836–839, 1653–1654`; `checker.cpp:
753–773, 2494–2496, 2519–2528, 3380–3386`; `vortex_core.cpp:200–305`; `vortex_vm.cpp:
886, 895–925`; `vortex_stdlib.cpp:2998–3004, 3624–3641, 3742–3751, 3926–3930, 7243–7248`;
`executor.cpp:625–691, 706–708`; `meta.cpp:3028–3044`; `marshal.hpp:50`; `relocation_marks
.hpp:43–44, 68–77, 80–86, 90–114`; `foreign_op_handle.hpp:24`, `foreign_op_handle.cpp:
109–117`; `arena_manifold.cpp:1844–1866`; `arena_manifold.hpp:955–958`; `lineage.cpp:
130, 149–152, 184–186`; `mesh_value.cpp:155, 169–170`; `publication.cpp:586, 689`;
`p16.cpp:156–196`; `fragment.cpp:97–99`; `agent-language.md:256–261, 1474–1485, 2007,
3476`). mdformat/mdl cleanliness taken as verified per round rules.

______________________________________________________________________

## Status of previous BLOCKING/MAJOR findings

- r8-writer W8-M1 (doc-sync file set): **RESOLVED** — Track 4D `:1115–1116` now names
  `vagent-agent-language.md` ~10 sites.
- r8-writer W8-M3 (companion zigzag sig divergence): **RESOLVED as pending doc-sync** —
  Track 4C item 6 `:1090–1094` names the `missing-features.md` §3.2 `Result<DimRef,…>`/
  `Result<Str,…>`/`Result<Cell,…>` divergence explicitly (verified live at
  `missing-features.md:231–232, 250–253`).
- r8-writer W8-M4 (delegated checker work unanchored): **RESOLVED** — Track 4C item 6
  `:1065–1068` now enumerates the `:3474–3476` allowlist + `CellValue`/`ZigzagError`/`Result`
  admission.
- r8-writer carried "spec §8.4" bare cite: **RESOLVED** — §8 P34 row `:1290` now pins
  `vagent-agent-language.md` §8.4.
- r9 codebase/ergo/architect majors (emit-channel enumeration, copy-vs-reference contract,
  checkpoint-publish consumer): **RESOLVED in current text** — see header note.

______________________________________________________________________

## BLOCKING

None.

## MAJOR

### 1. (§2.3 Track 1C item 5, lines 266–268) Stale "iff `K`/`V` is `Cell`" bit rule contradicts P39's emit-channel rule

**Problem:** The "Boundary discrimination" bullet — written for the r8 scalar+`Cell` V
domain — still specifies: "Track 4C's lowering sets each bit **iff the checker's `K`/`V` is
`Cell`**". Under P39 that is false for the value slot: bit 1 must be set for *every*
cell-index-channel `V` (`List`, `Opt`-`Some`, `Map`, `Record`, `Tuple`, `CellList`,
`code"…"`, …), not only `V = Cell`. The same item states the correct generalized rule
twice — `:285–288` ("a bit records 'this slot's payload is a cell index needing
restatement', **not 'the type is `Cell`'**") and Track 4C `:1037–1038` ("bit set iff the
lowering yields a cell index (per P39's channel rule — **not a type-name test**)",
register rows `:1293`/`:1295` "per the emit channel (not the type name)"). An
implementer following the Boundary-discrimination bullet literally sets bit 1 only for
`V = Cell`, leaving every other cell-backed `V` unmarked — the silent-corruption class
P39 exists to prevent (§9 `:1341–1345`).

**Evidence:** `checker.cpp:754–757` scalars whitelist verified (includes `Agent`,
`Space`, `Intention`, `Timer`, `Event`, `Code`, `MicroVersion`, `Duration`, `Time`,
`()`, `Cell`); `user` Record/Event decls + `List`/`Opt`(1)/`Map`(2) arity + `Code`
0-or-1 arity verified at `checker.cpp:758–772`; literal `K` allow-list with the
`CellRef` leak verified at `checker.cpp:2519–2528`; `validateType` has **no** `Tuple`/
`Bottom`/`Result` arm → inferred-only claim verified (`Tuple` synthesized at
`checker.cpp:2494`, goal-param tuple at `:3383`). `scalarType` seven cases verified at
`compiler.cpp:45–57` (`CellList`, `Int`, `Float`, `Str`, `Bool`, `Unit`, `Cell`);
`()`→`cells_->unit` emit `compiler.cpp:1653–1654` + `Scalar::Unit`↔empty-string binding
check `:381–383`; `Cell` ref-box `:387–392`; `Duration`/`Time` scalar classification
`executor.cpp:706–708`; `Record`→`marshalTermExpr` `compiler.cpp:836–839`, callers
`decls.cpp:367`; `storeVar`/`storeVarRef` mark+clear idiom `executor.cpp:625–691`
(`:631–639` stale-mark unlink, `:677–680` `!linked` guard); `#ZZ_SET_VALUE`→`zzSetValue`
→`core_.writeValue` `vortex_stdlib.cpp:2998–3004`/`:7243–7248`; `FieldSet`→
`core_.writeValue(member,…)` `vortex_vm.cpp:895–925`; `#FIND` member render `:886`;
list `valueCell`/`pushBack` `vortex_stdlib.cpp:3624–3641`,`:3926–3930`; `setValues`/
`setVar` link-encoded `meta.cpp:3028–3044`; `markCellRelocation` non-idempotent mint
`relocation_marks.hpp:68–77` (+ `link` displacement `arena_manifold.cpp:1405–1435`);
"integer shape alone does not declare a reference" `:43–44`; `markedRelocationSlots`
dims-agnostic all-cell scan `:90–103`, `harvestRelocationTargets` `:107–114`;
`isCellRelocationHandle` OpHandle gate `foreign_op_handle.cpp:109–117`; promote BFS
`dimensionsOf` all-dims pos+neg `arena_manifold.cpp:1844–1866`; `publishValueImpl`
promote `mesh_value.cpp:155,169–170` with `extraRoots = {}` default
`arena_manifold.hpp:955–958`; `sealLocalSpool` `publication.cpp:586`, call `:689`;
P16 `markedCells` `+d.refs`-only inventory `p16.cpp:156–196`; V11 `agent-language.md:
256–261`, copy-on-store `:1483–1484`, cost `:3476`, §8.7 `:1474`/§5.9 `:733`/§10.5
`:2007`, builtin `Event` supertype `:1477` — all verified.

**Fix:** In the Boundary-discrimination bullet, replace "iff the checker's `K`/`V` is
`Cell`" with the channel rule, e.g. "sets each bit iff that slot's lowering yields a cell
index — bit 0 per `K`'s channel (`Cell` today), bit 1 per `V`'s channel per the P39 rule
below" — or add "(superseded for `V` by the emit-channel rule in the next bullet)".

### 2. (§7, line 1247) Phase-6 objective still says "all thirteen proposals"

**Problem:** "**Objective**: Comprehensive verification of all thirteen proposals…" —
P26 through P39 is **fourteen** proposals (§1 `:15` "fourteen numbered proposals (P26
through P39)"; §8 register has 14 rows P26–P39 `:1282–1295`; the §7.1 matrix itself
covers P39 at `:1256` and the quine row ranges "P26–P39" `:1262`). "Thirteen" is the
pre-P39 count (P26–P38); the delta updated every other enumeration and missed this one.

**Evidence:** `:15` vs `:1247` in the same document; register row count verified.

**Fix:** "all fourteen proposals".

### 3. (header, line 5) Companion-documents list omits P39

**Problem:** "`design/vagent-metacircular-missing-features.md` (Proposals P26–P30,
P36–P38)" — the companion's own §10 register now reads "(P26–P30, P36–P39)"
(`missing-features.md:997`) and carries the P39 row (`:1012`). The plan's doc-map — the
first thing a reader uses to locate a proposal's spec — does not list P39 where its
register row actually lives.

**Evidence:** plan `:5` vs `missing-features.md:997, 1012`.

**Fix:** "(Proposals P26–P30, P36–P39)".

### 4. (§8 P39 row, line 1295; mirrored `missing-features.md:1012`) Register file list omits `foreign_op_handle.hpp`

**Problem:** Track 1C item 5 assigns a concrete deliverable to a file neither register row
lists: "The `marks` bitmask bits are cross-TU protocol constants — a named `constexpr`
beside `cellRelocationDimension` (`foreign_op_handle.hpp:24–25`) is their home" (`:346–347`).
`cellRelocationDimension` is verified at `apps/common/xanadu/foreign_op_handle.hpp:24`.
The P39 row's "Files Touched" (`checker.cpp`, `compiler.cpp`, `marshal.hpp`, `decls.cpp`,
`vortex_stdlib.cpp`, `vortex_vm.cpp`, `mesh_value.cpp`, `p16.cpp`, `publication.cpp`,
`lineage.cpp`, `relocation_marks.hpp`, conditional `ast.hpp`/`parser.cpp`/`resolve.cpp`)
omits it — the register understates the proposal's blast radius by one assigned file.

**Evidence:** plan `:346–347` vs `:1295`; companion `:1012` has the same 11-file list.

**Fix:** Add `foreign_op_handle.hpp` to both P39 rows (or move the constexpr home to
`relocation_marks.hpp`, which is already listed, and amend `:346–347`).

## MINOR

- **m1 — "six-part" count stale (`:256`).** "`Cell`-payload persistence is six-part and
  currently incomplete" now introduces **11** sub-bullets (`:257`,`:263`,`:280`,`:306`,
  `:349`,`:365`,`:378`,`:392`,`:400`,`:404`,`:420`). Drop the count or update it.
- **m2 — "Refused" vs "Deferred" terminology (`:1367–1371`).** §9 titles the item
  "Refused: Agent-runtime handle types … as `V`", but the design *defers* them pending a
  residency review (Track 1C `:378–384`; the mitigation itself says "Deferred category").
  "Refused for Phase 1" or "Deferred:" would match the mechanism; "Phase-1 `V` covers all
  data types" also glosses that the deferred five are excluded.
- **m3 — Track titles don't carry P39 (`:214`, `:1002`).** Track 1C is titled "(P37)" and
  Track 4C "(P31, P37)" yet both host P39's engine/lowering deliverables; the `(P39)` tags
  on the bullets compensate but break the header proposal-listing convention (cf. Track
  2A "(P33–P35, P37–P38)", Track 4A "(P30, P38)"). Consider "+P39" in both titles.
- **m4 — `writeValue`-family mark locus unspecified (`:315–320`).** The deep-marks write
  paths enumerate `VortexCore::writeValue`/`insert`/`append`/`splice`/`newCell`
  (`vortex_core.cpp:200–305`, decls `vortex_core.hpp:193–250`), but `CellValue` cannot
  distinguish a cell-index int64 from a plain one — marking must be caller-side (the
  `storeVar` precedent). One clause ("marks are applied by the writing call site;
  `VortexCore::writeValue` itself is channel-blind") would also settle whether
  `vortex_core.*` belongs in P39's file list.
- **m5 — agent-language.md proposal enumerations outside the doc-sync scope.** Its
  "P26–P38"/"P26–P30, P36–P38" sites (`vagent-agent-language.md:10, 28, 34, 67, 2157,
  3870`) have zero P39 and are not named in Track 4C's doc-sync lists (`:1049–1057`,
  `:1090–1094` cover §10.5/§8.7/§5.9/V11/§3.2 only); the sync pass should include them.

______________________________________________________________________

Tally: 0 BLOCKING, 4 MAJOR, 5 MINOR.

## Verdict

The P39 mechanism itself is now stated correctly and consistently — emit-channel
discriminator, generalized bit semantics, deep-marks write paths with mark-clearing,
store/read contract (reference semantics + V11 amendment), consumer coverage, deferred
categories, recursive session-scope — and every citation I verified is exact. What remains
is residue from the delta's own expansion: one pre-P39 bit-rule clause that contradicts the
rule stated twice later in the same item, two stale proposal enumerations (`thirteen`,
`P36–P38`), a "six-part" count, and a register file list missing the file the track text
explicitly assigns the marks-bitmask constants to. All are one-clause fixes; none requires
redesign.

VERDICT: NOT CONVERGED
