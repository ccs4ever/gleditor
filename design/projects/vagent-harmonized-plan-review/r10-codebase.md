# Round 10 critique: Codebase Expert — runtime+marshal shard, P39 "Full-Range Map Values" delta (re-verification)

**Reviewer**: Codebase Expert shard critic (runtime+marshal), Round 10 **Target Document**:
`design/vagent-harmonization-and-missing-features-implementation-plan.md` (1397 lines) + companion
`design/vagent-metacircular-missing-features.md` §10 P39 row (`:1012`) **Repo root**:
`/data/git/gleditor-restore/.worktrees/metacircular-compiler` — paths below are relative to that
root. Vagent sources under `apps/common/xanadu/vagent/`, vortex under `apps/common/xanadu/vortex/`,
zigzag under `apps/common/xanadu/zigzag/`. **Baseline**: `r9-codebase.md` (2 MAJOR, 5 MINOR) +
`r9-disposition.md` (all findings applied; plan grew 1283→1397 lines).

**Scope**: re-verify the two r9 MAJOR fixes (emit-channel partition ~`:281–306`; deep-marks
write-path enumeration ~`:307–352`), all NEW content since r9 (store/read contract `:353–368`,
consumer coverage `:369–396`, deferred bullet `:397–410`, isEphemeral gate `:439–448`, mapSet arms,
enforcement sites, mint consolidation, constexpr home, §9 copy-on-store, register rows), and sweep
for residual cite drift/overclaim across the whole P39 delta (Track 1C item 5, Track 4C item 5
`:1057–1081`, §7.1 `:1280`, §8 P37/P39 `:1317`/`:1319`, §9 `:1365–1396`, companion `:1012`).

Tally: 0 BLOCKING, 0 MAJOR, 7 MINOR.

______________________________________________________________________

## r9 MAJOR-1 — emit-channel partition: **FIXED, verified exact**

The rewritten bullet (`:281–306`) now partitions by *per-store payload kind*, not type name, and
every cite checks against live source:

- **`()`/`Unit` → empty-string scalar payload** — `ExprKind::Unit` emits
  `copy(output, cells_->unit, …)` (`compiler.cpp:1653–1654`); `cells_->unit` is a per-emission
  `temporary()` (`:2184–2185`, `:2215–2216`), an unvalued cell rendering `""`; the binding
  render-check proves the convention (`Scalar::Unit` ⇔ `holds_alternative<string> && empty()`,
  `compiler.cpp:381–383`). Correctly classified **plain/scalar**.
- **`Duration`/`Time` → scalar** — `refTypedResult` (`executor.cpp:706–708`) returns false (never
  mints refs) for Int64 results of `Int`/`Float`/`Str`/`Bool`/`()`/`Duration`/`Time`. Correctly
  classified **plain** beside the big four. (Note: no `Duration`/`Time` literal lowering exists in
  `compiler.cpp` today — values arrive via descriptor-typed results; the plan's claim is about the
  landed *convention*, which is accurate.)
- **`Opt` → value-dependent** — `storeVarRef` routes `referent == noCell` through
  `storeVar(rec, CellValue{int64{0}})` (`executor.cpp:667–668`) while `Some(ref)` writes the int64 +
  mints the mark under the `linked()` guard (`:675–680`); `storeVar`'s `var.slot` `writeValue`
  unlinks stale marks on scalar overwrite (`:630–639`). "Marks operand computed per-store from the
  actual payload kind, scalar store clears prior mark" — exact.
- **Cell-index channel today** — `Cell` ref-boxes validated as int64+`arena.contains`
  (`compiler.cpp:387–392`); `CellList` heads (`cells"…"` → `Scalar::CellList` at `:829`, emit yields
  `int64(head)` via the Linked op `vortex_vm.cpp:856`); `Record` literals →
  `CellValue{int64(recordCells_.at(&expression))}` (`compiler.cpp:1826–1833`, marshal at
  `:832–844`); `code"…"` fragment heads → `Scalar::Cell` ref-box (`compiler.cpp:931–935`). All
  verified.
- **Partition completeness** — walking `validateType`'s admitted set (`checker.cpp:754–772`: 15
  scalar names + `List`/`Opt`/`Map` arity + user `Record`/`Event` decls + `Code` arity) plus
  inferred-only `Tuple`/`Bottom`: every admitted type now lands in exactly one bucket — scalar (big
  four + `()`/`Duration`/`Time`), cell-index (`Cell`, `CellList`, `Record` literals, `code"…"`
  fragments), value-dependent (`Opt`), deferred (5 handle types + `Result` value-position), open
  (`MicroVersion` — "fits either encoding", honest given `MicroVersionLiteral` lowering is Track-4C
  pending), or pending-lowering-gated (`List`/`Tuple`/`Opt`/`Map` literals → `preflight` `default:`
  `compiler.cpp:1250–1252`, emit `:1923–1925`; `Bottom`-typed results carry the produced channel —
  `#FIND` yields the member's *render*, `vortex_vm.cpp:886`). **No admitted type is left in neither
  partition.**
- Nested-structure claims (`:301–306`) re-verified: promote BFS iterates `dimensionsOf` pos+neg
  dimension-agnostically (`arena_manifold.cpp:1844–1866`); link-encoded interiors
  (`+d.step`/`+d.name`/`+d.marshal`/inner-map `d.left`/`d.right`/`d.values`) promote wholesale;
  `markedRelocationSlots` (`relocation_marks.hpp:95–101`) scans all cells so nested marks are found
  — recursion automatic. Exact.

## r9 MAJOR-2 — write-path enumeration: **FIXED, verified exact**

The rewritten enumeration (`:307–352`) names every r9-identified site with correct cites:

- `std:zigzag:set_value` → `#ZZ_SET_VALUE` → `zzSetValue` →
  `core_.writeValue(cell, 0, nullopt, val)` — `vortex_stdlib.cpp:2998–3004` / `:7243–7248`
  **exact**.
- `VortexCore` payload-write API `writeValue`/`insert`/`append`/`splice`/`newCell` —
  `vortex_core.cpp:200–305` covers all five (`:200–253`, `:255–268`, `:275–299`); "channel-blind,
  marks applied by the writing call site" is literally true — `writeValue` writes raw `CellValue`
  bits/content with no mark awareness.
- `OpcodeKind::FieldSet` owner-field `writeValue(member, …, inputs[2])` — `vortex_vm.cpp:895–925`,
  write at `:917`. Exact.
- List `valueCell` payload cells — `valueCell` itself `:3926–3930` exact; `pushBack` `:3624–3631`
  inside cited `:3624–3641` (which also covers `pushFront` `:3633–3641`). **But see m-R10-03:
  `createList` is at `:3606–3613`, outside both cited ranges.**
- `storeVar` precedent both halves — `executor.cpp:625–654` exact; scalar-store mark-clear
  `:631–639` exact (comment `:631–634` + unlink `:635–639`); `storeVarRef` mint shape `:677–680`
  exact (`findOrMintDimension` `:677`, `linked()` guard `:678`, mark link `:679–680`).
- `set_values`/`set_var` exempt as link-encoded — `MetaRuntime::setValues`/`setVar` unlink+relink
  whole cells on `+d.values`, `meta.cpp:3028–3044`. Exact.
- `mapSet` arms — update path `writeValue` at `:3744` (cited `:3742–3748`, covers the if/else) and
  fresh-link `valueCell(val)` arm `:3745–3748` exact; three insert arms'
  `link(keyCell, +d.values, valueCell(val))` sites: root-empty `:3726–3727`, left-descent
  `:3766–3767`, right-descent `:3797–3798` — all exact (`mapSet` `:3707–3809`).
- Mark-clearing now specified (`:337–341`: scalar-overwrite unlinks `+d.mesh.relocation` POS per
  `executor.cpp:635–639`; required because `Opt` transitions marked↔scalar per store).
- Re-mark non-idempotence stated with correct mechanism (`:334–336`: `markCellRelocation` mints
  fresh marker `relocation_marks.hpp:68–77`; `link` displaces `arena_manifold.cpp:1405–1435`).
  Exact.
- `linked()`-guard mint idiom (`executor.cpp:678–680`) and consolidation clause (`:347–349`)
  verified — see m-R10-05 for the precedent count.
- `marshalTermExpr` leaf-marking correctly gated: marshal is static (`compiler.cpp:836–838` comment
  verified; `marshal.hpp:49–113` handles only Record/Term/String/Integer/Float/Boolean, `default:`
  refuses `:106–112`); callers `decls.cpp:367` and `compiler.cpp:839` both verified.
- Pending `List`/`Opt`/`Tuple` lowerings — `ExprKind::List`/`Map`/`Tuple`/`None`/
  `Duration`/`MicroVersionLiteral` have no `preflight` case → `default:` refuse
  (`compiler.cpp:1250–1252`; emit-side `:1923–1925` `jump(cells_->fail)`). "Opt" has no `ExprKind`
  and zero `Opt`/`Some`/`none` handling in `compiler.cpp` — pending claim true.
- Enforcement sites (`:342–346`): `validateType` `Map` arm region `checker.cpp:761–772` (arity
  ternary `:761–763` + requires `:767–772`) and literal inference `checker.cpp:2519–2528` — the
  `CellRef` surface-name leak confirmed at `:2522` (`keyType.name == "CellRef"` in the allow-list).
  Exact.
- constexpr home — `foreign_op_handle.hpp:24–25` (`cellRelocationDimension`/`Marker`
  `inline constexpr`). Exact.

## NEW content since r9 — citation verification

- **Store/read contract (`:353–368`)** — `agent-language.md:256–261` (V11 "Storing a value copies
  its cells (§5.9)" + O(size) price) and `:1483–1484` ("Values are copied when stored (V11) — except
  `Cell`…") verified; cost cite `:3476` ("Copy on store (V11): O(size) per stored list or map")
  exact. `map.get` structure-root claim consistent with Track 4C `:1051`/`§10.5`
  (`agent-language.md:2013` `get(map,key): Opt<V>`) — but see m-R10-04 for the Track-3B tension.
- **Consumer coverage (`:369–396`)** — all cites exact: `publishValueImpl`'s
  `promote(store,parent,arena,root,{limits.operations})` at `mesh_value.cpp:169–170` passes no
  `extraRoots` → default `{}` (`arena_manifold.hpp:955–958`, default at `:958`); followed by
  `sealLocalSpool` at `mesh_value.cpp:230` with only provenance/primedia work between — **no
  restatement** (grep: sole `sealLocalSpool` hit; no `markedRelocation`/`restate`/`extraRoots` in
  file). `sealLocalSpool` def `publication.cpp:586`, `sealCompound` call `:689` — anchors OK (call
  site `:230` uncited, trivial). P16 inventory `p16.cpp:156–196` walks `+d.refs`→`+d.ref` chains
  only (`:182–191`) — blind to `d.mesh.relocation` marks off the refs inventory. `regenesisCycle`:
  harvest block `lineage.cpp:441–467` exact; `!isEphemeral(slot)` skip `:457` exact;
  `d.ref`/`d.refFor` NEG-edge recipe exclusion `:454–462` exact; `commitStateSide` call `:473–475` →
  `arena_manifold.hpp:278–282` returns `Clears`/`Additive`, never `Values` (cite `:238` is the
  `Values` enum member — see observation o-R10-02); `restateRefSlots` marked-slot tail
  `lineage.cpp:186` exact and its `restate` lambda `:153–167` has no slot-ephemerality check —
  "covers persistent slots once twins exist" is mechanically true (`twinOf` returns persistent refs
  as themselves `:136–140`; skips only when `twinOf(target)==noCell` `:156–157`). `restateRefSlots`
  vagent-dims early-return `:149–152` exact. `harvestRelocationTargets`
  `relocation_marks.hpp:106–114` is target-keyed with `isEphemeral(*target)` gate `:111` — no
  slot-ephemerality check, no recipe filter; "naive unification is wrong" is accurate.
- **isEphemeral gate locus (`:443–448`)** — `exportImageToStore` refuses marked slots whose target
  fails `isEphemeral`/`isProxy`/`contains` (`vortex_stdlib.cpp:6696–6700`) exact; "marks operand
  licenses but cannot see ephemerality; each mint site decodes payload → `CellRef` → gates
  `isEphemeral`" matches `harvestRelocationTargets:111` precedent. Sound.
- **mapSet insert arms (`:332–333`)** — verified above; all three `valueCell(val)` link sites exact,
  plus `keyCell` payload sites named.
- **Enforcement/mint/constexpr** — verified above.
- **§9 copy-on-store entry (`:1381–1390`)** — present, "Refused: Copy-on-store for cell-backed map
  values", same `agent-language.md` cites, accepted-alternative rationale (deep manifold clone,
  O(size)/store) matches `:360–361`. Consistent.
- **Register file lists** — plan §8 P39 row `:1319` and companion `:1012` both carry the extended
  list (`mesh_value.cpp`, `p16.cpp`, `publication.cpp`, `lineage.cpp`, `relocation_marks.hpp`,
  `foreign_op_handle.hpp` + conditional `ast.hpp`/`parser.cpp`/ `resolve.cpp`). Consistent across
  docs — but see m-R10-05.
- **Deferred bullet (`:397–410`)** — builtin-`Event`-vs-user-decl disambiguation is checker-accurate
  (`"Event"` in scalars `:756`; user `DeclKind::Event` via `user` `:759–760`); `Result`
  value-position rule is a forward commitment (Track 4C item 6 `:1089–1093` admits the name);
  preflight cites exact; `#FIND` render `vortex_vm.cpp:886` exact; `Tuple` inferred-only confirmed
  (`:2494` literal inference — `"Tuple"` fails `validateType` like any unlisted name). **`Bottom`
  cite defective — m-R10-01.**
- **Doc-sync claims (`:1071–1081`)** — `missing-features.md` §12 row 4 verified fixed in place
  (`:1088` now reads `Str`, `Int`, `Bool`, `Cell`); §8.4 exists (`:784`) and indeed lacks a K/V
  domain; six `agent-language.md` enumeration sites verified stale at `:10`, `:28`, `:34`, `:67`,
  `:2157`, `:3870` — **but see m-R10-06.**
- **§7.1 row (`:1280`)** — updated with full-range `V` description; consistent.
- **Track 4C item 5 (`:1057–1081`)** — enumeration synced (marks operand, deep-marks write paths,
  `set_values`/`set_var` exemption, doc-sync scope); `buildMapModule` `set` binding
  `vortex_stdlib.cpp:7438–7452`/`inputParams {root,key,val}` `:7449–7450` exact; `#MAP_SET` args
  `CellValue` `:3074–3082` exact. Residual loose phrasing — m-R10-07.

## MINOR

- **m-R10-01 — `checker.cpp:3383` does not evidence `Bottom`.** The plan pairs "inferred-only
  `Tuple`/`Bottom`" with cites `:2494`,`:3383`. `:2494` is the tuple-literal inference
  (`return Type{"Tuple", …}`); `:3383` is *also* a `Type{"Tuple"}` construction — the match-arm
  multi-parameter target (`checker.cpp:3380–3383`), unrelated to `Bottom` or to `Map<Str, Tuple>`
  literal inference. `Bottom` in the checker is `named("<bottom>")` (`checker.cpp:73`), produced at
  e.g. `:2538`,`:2564–2566`,`:2711–2712`,`:2948`,`:2964`, `:3056`; `<bottom>` fails `validateType`
  exactly like `Tuple`, so the *claim* is true — the second cite is just wrong. Suggest `:73` + one
  production site, or drop `/Bottom`'s cite to the `:73` definition.
- **m-R10-02 — `agent-language.md:1477` off-by-one for the `Event` supertype.** The deferred bullet
  cites `:1477` for "the builtin supertype"; the text "Event (the supertype of all events)" sits at
  `:1478` (`:1477` ends the `Space`/`Intention`/`Timer`/`Cell` run-on).
- **m-R10-03 — `createList` cite drift.** Plan `:321–322` names "`pushBack`/`createList`,
  `vortex_stdlib.cpp:3624–3641`, `:3926–3930`". `createList` is `vortex_stdlib.cpp:3606–3613` —
  outside both cited ranges (`:3624–3641` = `pushBack`+`pushFront`; `:3926–3930` = `valueCell` def).
  Widening the first range to `:3606–3641` or adding `:3606–3613` fixes it.
- **m-R10-04 — Track 3B materialization rule unreconciled with P39's handle-shape rule.** Track 3B
  item 3 (`:775–781`) specifies Opt snapshot semantics: "each `Opt` materialization wraps a *fresh*
  `"Some"` term cell … materialization copies scalar values and **re-`refCell`s cell values**".
  P39's store/read contract (`:366–368`) requires `map.get`'s `Opt<V>` to yield "the *structure
  root* … **not a ref-box payload**". Applied literally to cell-backed `V`, Track 3B's re-`refCell`
  mints a *marked* box per materialization — the ref-box payload shape P39 excludes (and mark noise
  `markedRelocationSlots` would harvest). Observably the unwrapped handle is identical
  (`int64(root)` either way), so this is a mechanism-level tension between two RESIDUAL specs, not
  landed-code contradiction — but an implementer following Track 3B verbatim violates P39's stated
  rule. Doc-sync should add a cell-backed-`V` carve-out to `:780`.
- **m-R10-05 — P39 register file lists omit the mint-consolidation touch points.** Both rows
  (`:1319`, companion `:1012`) omit `executor.cpp` and `fragment.cpp` — the two hand-rolled mint
  precedents the "consolidate, don't add a fourth" clause (`:347–349`) implies refactoring onto
  `markCellRelocation`/`refCell`. Moreover `meta.cpp:1729–1730` and `:1737–1738` are *additional*
  hand-rolled `meshRelocation`→`"cell"` mint sites (the reify/copy-record path, alongside the
  `markedCopy` `writeValue` at `:1714–1717`), so "a fourth" undercounts existing precedents. Add
  `executor.cpp`/`fragment.cpp` (and `meta.cpp` if its sites consolidate) to both rows, or soften
  "fourth" to "another".
- **m-R10-06 — doc-sync misses `agent-language.md`'s §11 proposal register row.** The six
  enumerations are correctly scoped (`:10`,`:28`,`:34`,`:67`,`:2157`,`:3870` all verified stale),
  but the §11 register table (`:2162–~2191`) ends at **P38** with no P39 row, and `:2159`'s "all
  twenty-seven proposals" count goes stale. The doc-sync bullet (`:1071–1081`) names enumerations
  and §10.5 but not the register table/count — add it.
- **m-R10-07 — Track 4C retains static-type framing for `marks`.** `:1059–1063` says the operand is
  "computed from the checker's `K`/`V` via the emit channel" and parenthetically "(every non-scalar
  lowering already yields one)". For value-dependent channels (`Opt`: `none`→scalar `0`,
  `Some(ref)`→marked) the bit cannot be computed from the static `V` — Track 1C `:299–301` correctly
  requires per-store payload-kind computation. "Via the emit channel" arguably covers it and the
  text defers to "P39's channel rule", but the "checker `K`/`V`" phrasing and the "every non-scalar
  lowering" universal are the same loose compression r9 flagged in Track 1C. Align or drop the
  parenthetical.

## Observations (not counted)

- **o-R10-01** — `executor.cpp:663–691` cited for `storeVarRef`/`storeVar`: `storeVarRef` spans
  `:662–686`; the range `:663–691` covers its body plus the head of `refTypedResult`'s doc comment.
  Loose but identifies the right code.
- **o-R10-02** — `arena_manifold.hpp:238` cited for "commitStateSide grants Clears but never
  Values": `:238` is the `Values = 1 << 1` enum member; the function is `:278–282`. Identifies the
  right flag; `:278–282` would be the tighter cite.
- **o-R10-03** — Additional `writeValue` call sites exist that the enumeration doesn't name
  individually (`MetaRuntime::joinBatch` "write" tuples `meta.cpp:3527–3537`, routine arg binding
  `vortex_stdlib.cpp:3307`/`:3325`, `decls.cpp:2255–2267` var-slot literal inits,
  `vortex_vm.cpp:455`/`:467`/`:1068`/`:2227`/`:2254`). All are covered by the generic "VortexCore
  payload-write API — marks applied by the writing call site" clause; the enumeration reads as
  categories + API catch-all, which is defensible. `joinBatch`'s verbatim content copy is the one
  site where "cell-index-ness" is genuinely invisible to the writer — worth a sentence if the
  discipline is ever audited exhaustively.
- **o-R10-04** — `publication.cpp:586`/`:689` anchor `sealLocalSpool` but the actual call inside
  `publishValueImpl` is `mesh_value.cpp:230`; adding that cite would tighten the "followed by … with
  no restatement" claim.

VERDICT: **CONVERGED** — both r9 MAJORs are verifiably fixed: the emit-channel partition now
classifies every admitted type correctly with exact cites (empty-string `()`/`Unit`, scalar
`Duration`/`Time`, value-dependent `Opt`, cell-index `Cell`/`CellList`/`Record`/ `code"…"`, honest
open `MicroVersion`, pending-gated `List`/`Tuple`/`Map`/`Bottom`), and the deep-marks write-path
enumeration names the real writers with correct cites including the clear-on-scalar-overwrite half.
All NEW content (store/read contract, consumer coverage incl. the `regenesisCycle` divergent-harvest
analysis, isEphemeral gate locus, mapSet arms, enforcement sites, mint consolidation, constexpr
home, §9 entry, register rows) verifies against live source. Remaining issues are seven MINORs —
cite drift (`:3383`→Bottom, `:1477`→`:1478`, `createList` `:3606`), one cross-track spec tension
(Track 3B re-`refCell` vs P39 structure-root), two file-list/doc-sync completeness gaps, and one
residual static-type phrasing in Track 4C — none affecting landed-code accuracy.
