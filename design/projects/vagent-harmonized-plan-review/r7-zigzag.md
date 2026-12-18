# Round 7 critique: Xanadu / ZigZag Purist (final verification)

**Review Target**: `design/vagent-harmonization-and-missing-features-implementation-plan.md`
(governs P26–P38)\
**Companion**: `design/vagent-agent-language.md` §10.4 (P27 `std:zigzag` surface)\
**Paths**: all paths repo-root-relative; code citations verified against the worktree
(`vortex_stdlib.cpp:99–139, 1700, 2127–2135, 2831–3339, 3677–3856, 3926–3930, 5840–6030,
6366–6382, 6694–6857, 7225–7339, 7429–7497, 7499–7727`; `vortex_stdlib.hpp:345–353, 369–398,
595–639`; `vortex_vm.cpp:2138–2141, 928–1007, 1672–1725`; `vortex_vm.hpp:28–107`;
`vortex_core.hpp:30, 56–59`; `vortex_core.cpp:70–76`; `arena_manifold.cpp:1405–1435,
1799–1924`; `arena_manifold.hpp:575–594`; `dim_vector.hpp:21–23`; `manifold.hpp:154–157`;
`relocation_marks.hpp:43–44, 66–114`; `foreign_op_handle.cpp:98–117`; `lineage.cpp:129–188,
240–357`; `lineage.hpp:48–55`; `checker.cpp:694–699, 724–773, 1042–1082, 1098–1153,
2519–2529, 3470–3483`; `decls.cpp:254–360, 492–532`; `compiler.cpp:938–1244`;
`executor.cpp:1027–1119`; `agent-language.md:1986–2025`).\
**Note**: the plan carries uncommitted edits vs `0a9369ff` and grew 1173→1182 lines during
this review; all citations below verify against the final 1182-line state.\
**Tally**: 0 BLOCKING, 0 MAJOR, 5 MINOR (4 new, 1 carried).

______________________________________________________________________

## 1. Round 6 Finding Dispositions

- **Z6-01 (`CellRef` key payloads are the BST sort key; restatement can invert order) —
  RESOLVED.** New Track 1C item 5 bullet (plan `:300–309`) takes horn (b) of my R6 fix:
  Phase-1 contract is session-scoped `Map<CellRef,V>` — after any `promote`/image boundary
  the program rebuilds (fresh root, `keys_ref` + `set_ref` reinsert under the new payloads);
  promotion-stable surrogate deferred. Every mechanism cite verifies: `compareCellValues`
  numeric int64 arm (`vortex_stdlib.cpp:105–110`); `promote` BFS discovery order
  (`arena_manifold.cpp:1808–1869`) preserved into `mintOrder` minus deferred OpHandles
  (`:1874–1916`); `markedRelocationSlots` iterates `arena.cells()` in slot-allocation order
  (`relocation_marks.hpp:89–103`, loop at `:95`); `+d.step` rank-walk iteration
  (`mapKeys`/`rankAfter`, `vortex_stdlib.cpp:3844–3856`) never compares payloads; `link`
  displacement (`arena_manifold.cpp:1405–1435`); `CellRef = DimRef = uint32_t`
  (`dim_vector.hpp:21–22`); `ephemeralBit` (`manifold.hpp:154–157`). The P37 register row
  and the §7.1 test row both mirror the narrowed claim ("session-scoped across `promote` —
  rebuild per Track 1C item 5"), and Track 1C `:245–246` cross-references the bullet.
- **Z6-02 (`std:zigzag` bridge was checker-only) — RESOLVED.** New Track 4C item 6
  (plan `:918–938`) names the execution path end-to-end: lower the six calls to the
  registered `buildZigzagModule` ops (`vortex_stdlib.cpp:5840`; `moduleBuilders_` entry at
  `vortex_stdlib.hpp:616`; six `#ZZ_*` exports at `:5944–6015`; impls `:7225–7300`) through
  the Track-4E module-dispatch path; emit the host-call form since `#ZZ_*` ops are
  `OpcodeKind::Nop` dispatched inside `VortexStdLib::call` (`:2899–3023`, inside `call` at
  `:2840`) and inert in the VM (`vortex_vm.cpp:2138–2141`, `Nop`→`default: break`). The
  dispatch adapter's marshals are named and check out against the impls (`budget: Opt<Int>`
  → `std::optional<std::size_t>` matches `zzPromote`'s signature `:7267–7268` and the
  `#ZZ_PROMOTE` `>0` gate `:3015–3018`; `bool`→`()` matches `zzSetText`/`zzSetValue`
  `:7236–7248`; the `Result<MicroVersion, ZigzagError>` wrap covers `zzPromote`'s
  `optional<string>` `:7299`). Call-classification is specified correctly:
  `metaVerbNameOf` (`decls.cpp:313–322`) is verified as the single funnel — `isMetaCall`
  (`:325`), `hostVerbOf` (`:333`), `bodyHasHostVerb` (`:353`), `mintHostStep` (`:493`,
  `metaVerbNameOf` call at `:496`) all route through it, and it matches `ExprKind::Field`
  callees by bare `callee.text` with no qualifier check; `make_cell` sits in `kVerbs`
  (`:301`) → `meta:make_cell` host step → `executor.cpp:1078–1092` (scalar→`makeScalarCell`/
  `makeCell`, returns `int64(cell)`). `resolve_dim` coexistence verified: `dim_named` is
  `Str → Opt<Cell>` (`checker.cpp:1131–1132`), `make_cell` is `any → Cell` (`:1137`), and
  `zzResolveDim` returns the dim-name cell as `DimRef == CellRef` (`:7250–7265`). Checker
  admission is named: `std:zigzag` into the allowlist (`checker.cpp:3474–3476`, verified
  admits only `std:agent`/`std:goal`/`std:meta`), the six signatures into a
  qualifier-keyed table mirroring `std:hypertime` (`:1042–1082`), `CellValue`/`ZigzagError`
  into the `validateType` scalars (`:754–757` — verified absent today), `Result<T,E>`
  beside `Opt<T>`/`List<T>` (arity table `:761–763`; `isOptType` at `:26` is the shape to
  extend). Track 1C `:265–268` points at item 6; P37 row gained `decls.cpp`/`executor.cpp`
  and the dispatch/precedence/session-scope summary; Track 4C Target Files gained
  `decls.cpp:313–359, 493–496 + executor.cpp`.

______________________________________________________________________

## 2. Purist Verification of the Fixes (Passed Checks)

- **Session-scope contract is mechanically coherent.** Post-restate+reload, key payloads
  are promotion positions while `d.left`/`d.right` still encode ephemeral-index order —
  `*_ref` descent (`mapKeyCell` shape, `vortex_stdlib.cpp:3679–3700`, `compareCellValues`
  at `:3689`) takes wrong turns → miss; `keys_ref`/iteration walks `+d.step` rank
  (`:3849–3854`) and never compares → survives, exactly the masking the bullet names.
  Rebuild is genuinely repairing, not cosmetic: `keys_ref` yields the restated payload
  positions (rank-walk reads current payloads), and `set_ref` re-mints key slots via
  `refCell` and descends by `compareCellValues` on *those* payloads — the fresh tree's
  branch shape is sorted by the same positions its payloads carry, so post-rebuild
  lookups are self-consistent. Values need no mark machinery because `V` is restricted to
  `CellValue` scalars (`vortex_core.hpp:30` — four alternatives exactly: `string`,
  `double`, `int64_t`, `bool`). Persistent-referent keys also re-promote safely:
  `harvestRelocationTargets` skips non-ephemeral targets (`relocation_marks.hpp:111`) and
  `twinOf` is identity off-ephemeral (`lineage.cpp:136–140`), so restate early-returns
  (`:157`) — position payloads are stable across promotes.
- **"Single funnel" claim is exact.** All `metaVerbNameOf`-family consumers live in
  `decls.cpp` (`:179`, `:1175`, `:1183`, `:1381`, `:1980` use `bodyHasHostVerb`/
  `hostVerbOf`/`mintHostStep`); no file re-implements the bare-name match, so one guard
  ahead of `metaVerbNameOf` does cover every predicate as the plan states. The minted
  `meta:<verb>` label (`decls.cpp:499–500`) is what `executor.cpp` dispatches on, so
  guarding the mint site covers execution too.
- **Host-call form is the only viable emission.** `OpcodeKind::Call` (`vortex_vm.cpp:1672–
  1701`) jumps cursors to op cells; `RunCall` (`:928+`) runs fragment heads; `routineBindings_`
  tail (`vortex_stdlib.cpp:3302–3339`) spawns a VM cursor — but `#ZZ_*` names return inside
  `VortexStdLib::call`'s `#`-dispatch chains (`:2899–3023`) before that tail, and the VM
  `Nop` arm is inert (`:2138–2141`). "Lowering emits the host-call form, never raw opcodes"
  is therefore not stylistic — raw emission would execute nothing.
- **New status-block cites spot-verified**: `vortex_stdlib.hpp:345–353` (zz decls),
  `:2127` `rebindInstance` + `d.params` refusal (`:2133–2135`), `persistRoutineBinding`'s
  `findOrMintDimension("d.params")` (`:1700`), `zzCloneToChain` rank-tail appends
  (`:6366–6382`), `vortex_core.hpp:56–59` (`left`/`right`), `vortex_core.cpp:73–74`,
  `lineage.hpp:51–52`, `buildMapModule` `:7429`, hypertime tail `:7499–7727` (file ends
  `:7727`).

______________________________________________________________________

## 3. New Findings

### MINOR-1 — (Track 1C "Restatement sweep" bullet `:279–285`; P27 row `:1127`; Track 4C
item 6 `:918–938`) `zzPromote`'s promote ceremony is specified only in pieces; the
`extraRoots` harvest half is the easiest to drop

The sweep bullet diagnoses `zzPromote` (`:7267–7300`) as lacking "the twin-map +
`setValue` restate" and prescribes "the P16 twin-restatement sweep"; the P27 row names
"`harvestRelocationTargets` sweep in `zzPromote`"; the ordering bullet describes referents
entering "via `extraRoots` in slot-scan order". Assembled across three locations the full
ceremony is implied — but no single clause states that `zzPromote` must (a) feed
`markedRelocationSlots`' slots+targets into `extraRoots` (the `exportImageToStore:6694–6704`
shape), (b) retain the `Promoted` twin map it currently discards (`:7292–7299`), (c) run
the dims-agnostic restate, (d) repoint after. Part (a) is load-bearing and easy to miss:
`refCell` mints **Int64**+mark slots (`relocation_marks.hpp:80–86`), and promote's BFS
only follows relocation *handles* — `isCellRelocationHandle` requires
`ValueKind::OpHandle` (`foreign_op_handle.cpp:109–117`, gate at
`arena_manifold.cpp:1838–1843`) — so `*_ref` referents are payload-only, unreachable from
`root`, and `zzPromote`'s current `extraRoots` (`dims.dims` + root's own relocation target
+ shadows, `:7272–7285`) never includes them. Without the harvest, referents are absent
from the image, `twinOf` fails, the restate no-ops, and the session-scope contract's "new
payloads" never materialize — silent key loss on the `std:zigzag:promote` path, worse
than the ordering inversion the bullet fixes. Track 4D already routes spawn through
native `zigzag::promote` for exactly this incompleteness (`:953–957`), which shows the
plan knows `zzPromote` is mid-ceremony — but the in-language `promote()` lowering lands
on `zzPromote` regardless. **Fix**: one clause in the sweep bullet naming the full
`zzPromote` port — `extraRoots += markedRelocationSlots` targets (harvest), keep
`promoted`, dims-agnostic restate, `repointCurrentVersion` last.

### MINOR-2 — (Track 1C `*_ref` ops `:273–275`; `relocation_marks.hpp:80–86`;
`vortex_stdlib.cpp:6696–6700`) `refCell` marks unconditionally; rebuilt maps mark
*persistent* referents and trip `exportImageToStore`'s validator

`refCell` always `markCellRelocation`s (`:83–85`). After a session-scope rebuild,
`set_ref` re-mints key slots whose referents are already persistent positions —
harmless for promote paths (`harvestRelocationTargets` skips non-ephemeral `:111`;
`restateRefSlots` identity-skips `:157`) but `exportImageToStore` refuses any marked
slot whose `relocationTarget` is non-ephemeral (`:6696–6700`, "invalid or foreign
target"). A `Map<CellRef,V>` rebuilt per the contract then carries marks that can fail
the whole-arena image export (Track 1E surface). **Fix**: specify `*_ref` ops mint the
mark only when `isEphemeral(referent)` — marks exist to get ephemeral referents
promoted+restated; persistent positions need neither — or relax the validator for
persistent targets.

### MINOR-3 — (Track 1C `:263–265`; Track 4C `:928–934`; `checker.cpp:1042–1082` vs
`:1087–1153`) Checker-side precedence for unqualified `make_cell` under dual import is
unspecified

The exec-side rule is pinned ("unqualified `make_cell` keeps resolving to the landed
`std:meta` verb"), but the signature table's admission rule is not: "mirroring the
qualifier-keyed `std:hypertime` table" copies `qualified = !qualifier || *qualifier ==
alias` (`:1049–1051`), which admits *unqualified* calls. If the zigzag block precedes
`std:meta`'s (`:1042` vs `:1087`) — the hypertime placement — unqualified `make_cell`
type-checks as `CellRef` while executing the meta verb (`any → Cell`, int64-index
`executor.cpp:1078–1092`). Runtime converges for `Str` args (both mint a text cell and
return its index), but the static type flips `Cell`→`CellRef` and the arg domain narrows
`any`→`Str` for existing unqualified uses — a semantic change the "keeps `std:meta`"
clause arguably forbids. **Fix**: one clause — zigzag signature rows admit only
alias-qualified callees for names colliding with `std:meta` verbs (or the block is placed
after meta's so unqualified hits `Cell` first); note qualifiers are single identifiers,
so `std:zigzag.make_cell` in the plan text means "the zigzag-module `make_cell` via the
import alias".

### MINOR-4 — (Track 4C `:925–927`; `agent-language.md:1992–2005`;
`vortex_stdlib.cpp:7225–7300`) Dispatch-adapter marshals name type shapes but not
miss/failure semantics; two §10.4-vs-impl divergences go unremarked

The marshal clause covers `Opt<Int>`→`optional<size_t>`, `bool`→`()`, and the
`Result` wrap, but not the empty-result convention `VortexStdLib::call` uses for failure
(`return {}` at `:2987`, `:3021`, etc.): `text_of` on a bad cell, `set_text`/`set_value`
`false`, and `resolve_dim` miss all collapse to the same `{}` the adapter must map to
`Err(ZigzagError)`/`()`/`noCell` distinctly — unspecified. Two landed divergences from
§10.4 the plan registers without comment: `resolve_dim` spec says "minting it if absent"
(`agent-language.md:2003`) but `zzResolveDim` only searches `d.dims` and returns
`nullopt`→`noCell` (`:7250–7265`); `text_of`'s `Str` return has no specified miss value.
**Fix**: one clause pinning the adapter's failure mapping and noting `resolve_dim` does
not mint (or amending §10.4).

### MINOR-5 — (carried) AVL walk-up still omits `-d.grab`; `consumeWork` still omits
`d.height` writes (plan `:316–319`, unchanged)

The root key cell's parent is `mapRoot` via `-d.grab` (`mapRoot +d.grab → root` minted
at `vortex_stdlib.cpp:3729`; reciprocity gives `root -d.grab → mapRoot`), so the stated
`-d.left`/`-d.right` walk-up has no specified termination at the root; and fuel must
cover the `d.height` scalar `writeValue`s rotations perform, not only link/unlink ops.

______________________________________________________________________

## 4. Verdict

Both R6 MAJORs are fixed correctly and every new citation verifies against live code —
the session-scope contract is mechanically sound (rank-walk enumeration survives,
`set_ref` rebuild re-sorts by the restated payloads, `V`-scalar restriction keeps values
mark-free), and the Track 4C item 6 dispatch spec names a real, working path
(`buildZigzagModule` ops → `VortexStdLib::call` host dispatch → marshal adapter) with the
`metaVerbNameOf` funnel precedence pinned exactly where the collision lives. The residual
items are explicitness pins, not wrong mechanisms: the `zzPromote` ceremony's
`extraRoots` harvest is the subtlest piece and is currently only implied across three
locations (MINOR-1), plus three smaller spec-precision gaps. No BLOCKING, no MAJOR.

```text
VERDICT: CONVERGED
BLOCKING: 0
MAJOR: 0
MINOR: 5 (MINOR-1 zzPromote ceremony specified only in pieces — name the
       extraRoots harvest + twin retention + restate + repoint-last port in one
       clause; Int64-marked refCell referents are unreachable to promote's BFS
       without it. MINOR-2 refCell marks unconditional — persistent-referent
       marks trip exportImageToStore's non-ephemeral refusal; mark only
       isEphemeral. MINOR-3 unqualified make_cell checker-side precedence under
       dual import unspecified — zigzag rows may need alias-qualified admission
       or post-meta placement. MINOR-4 dispatch adapter failure/miss mapping and
       resolve_dim-doesn't-mint divergence unremarked. MINOR-5 carried: AVL
       walk-up omits -d.grab root uplink; consumeWork omits d.height fuel)
```
