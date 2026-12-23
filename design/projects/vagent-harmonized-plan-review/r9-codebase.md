# Round 9 critique: Codebase Expert — runtime+marshal shard, P39 "Full-Range Map Values" delta

**Reviewer**: Codebase Expert shard critic (runtime+marshal), Round 9
**Target Document**: `design/vagent-harmonization-and-missing-features-implementation-plan.md`
(1283 lines) + companion `design/vagent-metacircular-missing-features.md` §10 P39 row (`:1012`)
**Repo root**: `/data/git/gleditor-restore/.worktrees/metacircular-compiler` — paths below are
relative to that root. Vagent sources under `apps/common/xanadu/vagent/`, vortex under
`apps/common/xanadu/vortex/`, zigzag under `apps/common/xanadu/zigzag/`.
**Baseline**: `r8-disposition.md` + `r8-codebase-runtime.md` (pre-P39 cites already certified;
this round verifies only the NEW P39 claims).

**Scope**: Track 1C item 5 P39 bullets (`:280–356`), Track 4C item 5 (`:965–979`), §7.1 test row
(`:1178`), §8 P37/P39 register rows (`:1215`/`:1217`), §9.7 (`:1263–1272`), §9.9 (`:1279–1283`),
companion §10 P39 row.

Tally: 0 BLOCKING, 2 MAJOR, 5 MINOR.

______________________________________________________________________

## Brief-item verification

**Verified exact / claim-true:**

- **`scalarType` coverage — claim true, cite drifts ±2.** `compiler.cpp:45–57` (cited `:43–58`)
  returns non-`nullopt` for exactly seven cases: `List<Cell>`→`CellList` (`:46–48`), `Int`
  (`:50`), `Float` (`:51`), `Str` (`:52`), `Bool` (`:53`), `"()"`→`Unit` (`:54`), `Cell` (`:55`);
  `nullopt` otherwise (`:49`,`:56`). Unit DOES map — via the `"()"` type name, not a `Unit`
  type name. `Scalar::Bottom` is a lattice value `scalarType` never returns. "Seven landed
  cases … `nullopt` for the rest" is accurate.
- **Promote BFS — exact.** `arena_manifold.cpp:1844–1866` is precisely the
  `for (const auto &edge : from.dimensionsOf(current))` loop plus the `maxOps` check: every
  dimension's `pos` AND `neg` are discovered-and-expanded (`:1863–1864`), the dim cell itself
  recorded unexpanded (`:1862`). Dim-level filtering is only `d.lineage` (`:1846`) and
  `d.dims`-unless-`wholeSpace` (`:1847`); cell-level filters are proxy (`:1835`),
  non-ephemeral-unowned base cells (`:1834`), `noCell`/`!contains`/`isProvenanceCell`
  (`:1851–1853`). "All dims, pos+neg … nothing dim-filtered beyond
  `d.lineage`/`d.dims`/proxy/provenance" — TRUE. Link-encoded interiors (`+d.step` ranks,
  `+d.name` fields, `+d.marshal`, inner-map `d.left`/`d.right`/`d.values`) therefore promote
  wholesale with edges remapped — confirmed against the mint/remap tail (`:1874–1916` and
  r8-verified `:1808–1916` range).
- **`marshalTermExpr` — exact.** `marshal.hpp:49–113` is the function verbatim. Records/Terms
  mint a functor-name cell (`:79`), args rank-linked on `+d.step` via `rankTail`
  (`:95–97`), record fields carry `+d.name`→name-cell (`:83–85`), nested Record/Term children
  carry the `+d.marshal` marker (`:86–94`); leaves go through `namedLiteral` —
  `makeCell(text)` + `setValueBits` `Int64`/`Double`/`Bool` for Integer/Float/Boolean
  (`:53–75`), String leaves text-only, `default:` refuses (`:106–112`). "Record literals
  already emit cell indices" confirmed at the emit site: `compiler.cpp:1826–1833` copies
  `CellValue{int64(recordCells_.at(&expression))}` — an int64 payload naming the preflight-
  marshaled term cell (`:832–844`). A payload+`refCell` Cell-leaf extension is mechanically
  feasible — `refCell(arena, core, ref)` (`relocation_marks.hpp:80–86`) needs only the
  `arena`/`core` params `marshalTermExpr` already holds (`marshal.hpp:50–51`) — but see
  m-R9-03: no Cell-valued `ExprKind` exists (`ast.hpp:38–103`) and the function has no
  binding resolver, so *what* a "Cell-typed leaf" syntactically is remains unspecified.
- **`validateType` admitted set — exact.** `checker.cpp:753–773`: scalars literal at
  `:754–757` = {Int, Float, Str, Bool, `()`, Duration, Time, Agent, Space, Intention, Timer,
  Event, Cell, Code, MicroVersion} (15 names); `List`/`Opt`-or-`Option` arity-1, `Map` arity-2
  (`:761–763`, `isOptType` `:26–27`); user `Record`/`Event` decls (`:759–760`); `Code` arity
  0-or-1 (`:766`). The design's admitted-set description matches.
- **Non-scalar lowering yields cell index — partially true.** `Cell` bindings are int64
  ref-boxes validated at `compiler.cpp:387–392`; `cells"…"` paths yield `int64(head)` via the
  `Linked` op (`vortex_vm.cpp:856`, emit `compiler.cpp:2037`+); `Record` literals yield
  `int64(recordCell)` (above); `code"…"` yields a head-valued ref (`compiler.cpp:931–935`,
  emit `:1899–1908`). `CellValue` is `variant<string,double,int64_t,bool>`
  (`vortex_core.hpp:30`) — cell indices ride the int64 slot, as claimed. **But see MAJOR-1:
  the enumeration is false for `()`, Duration, Time, nested-Map roots, and is not universal
  for `Bottom`-typed field results.**
- **`markedRelocationSlots` — exact.** `relocation_marks.hpp:89–103` iterates
  `arena.cells()`, keeps `holdsOwn` cells, and collects any cell whose `d.mesh.relocation`
  POS link points at a `"cell"` marker (`:95–101`) — fully role-agnostic; it finds marks on
  term leaves, meta-set payloads, map key AND value slots alike. `relocationTarget`
  (`:45–64`) decodes only `Int64`/`OpHandle` payloads and gates on `arena.contains`
  (`:63`) — "integer shape alone does not declare a reference" (`:43–44`) exact.
- **Session-scope recursion — mechanism sound.** A nested `Map<Cell,V2>` root stored as a
  marked int64 payload in the outer value slot is harvested by
  `harvestRelocationTargets` (`relocation_marks.hpp:106–114`, `isEphemeral` gate `:111`)
  into `extraRoots` (`arena_manifold.cpp:1819–1826`); the BFS then promotes the inner map's
  link-encoded interior dimension-agnostically; the outer slot's payload restates via the
  marked-slot sweep; the inner map's own marked key slots are found by the same all-cell
  scan and restate in place — leaving its BST shape stale exactly like a top-level
  `Map<Cell,_>`. "Independent session-scope inside a self-healing outer map" is accurate.
- **Write-path cites that DO exist — exact.** `#MAP_SET` `CellValue` args
  `vortex_stdlib.cpp:3074–3082` (r8-certified); `mapSet` update path `writeValue` arm
  `:3742–3748` (call at `:3744`); `buildMapModule` `set` binding `inputParams {root,key,val}`
  at `:7449–7450` inside `:7438–7452` — the "gains the 4th `bindInput`" deliverable is
  correctly located; `link` displacement `arena_manifold.cpp:1405–1435`; `foreign_op_handle
  .cpp:109–117` `isCellRelocationHandle` requires `ValueKind::OpHandle` (`:111`) so
  Int64-marked payloads are NOT BFS-followed — the `extraRoots` harvest requirement is real;
  `restateRefSlots` marked-slot tail `lineage.cpp:184–186` and its vagent-dims early-return
  `:149–152`; `zzPromote` `:7267–7300` / repoint `:7298`; `ephemeralBit` `manifold.hpp:154`;
  `image.stubbed` exists (`decls.hpp:79`, populated `decls.cpp:179/1452/2226/2285`).
- **Bitmask consistency — no contradiction.** P39 preserves bit0=K / bit1=V and only
  generalizes bit semantics ("payload is a cell index needing restatement", plan `:285–286`),
  consistent with the r8-certified `marks: Int` design; read ops unchanged; provenance
  lowering-only (`std:map` outside the allowlist, `checker.cpp:3474–3476`).

## MAJOR

- **M1 — The emit-channel enumeration is false for `()`, `Duration`, `Time`, and
  overclaimed for `Map` roots and `Bottom` field results (plan `:284–293`, `:318–321`,
  `:967–969`).** The design asserts "every other admitted type's lowering yields a cell
  index (marked) — `Cell`, `CellList`, `()`/`Unit` (the `cells_->unit` cell), `Record`
  literals, nested `Map` roots", and repeats "every admitted type outside
  `Int`/`Float`/`Str`/`Bool`" as the bit-set rule. Against live source:
  - **`()`/`Unit` yields a string payload, not a cell index.** `ExprKind::Unit` emits
    `copy(output, cells_->unit, …)` (`compiler.cpp:1653–1654`); `cells_->unit` is a
    per-emission `temporary()` (`:2184–2185`, `:2215–2216`) — an unvalued cell rendering
    as `""`, so the `Value` op writes an empty-**string** payload
    (`vortex_core.cpp:322–339` render → `textOf`). The binding render-check proves the
    convention: `Scalar::Unit` matches `holds_alternative<string> && empty`
    (`compiler.cpp:381–383`). `executor.cpp:706–708` (`refTypedResult`) independently
    classifies `"()"` with the plain scalars — Int64 results of `()`/`Duration`/`Time`
    type "never mint" refs. So `()` is scalar-channel today; marking its slot claims an
    int64-index payload that isn't there (benign — `relocationTarget` returns `nullopt`
    for non-Int64 — but the stated channel is wrong, and `""` also collides with `Str`).
    If P39 instead intends `()` to store `int64(cells_->unit)`, that is a *lowering
    change* the text does not acknowledge — and `cells_->unit` is a fresh ephemeral temp
    per emission, not a stable singleton referent.
  - **`Duration`/`Time` are admitted, non-deferred, and scalar-channel — and appear in
    neither list.** `validateType` admits them (`checker.cpp:755–756`); the deferred
    categories (`:313–317`) name only agent handles + `Result`; the plain set names only
    the big four. `refTypedResult` (`executor.cpp:706–708`) treats produced Int64s of
    `Duration`/`Time` type as scalar values, not refs — the landed convention. If a
    future Duration/Time lowering yields an Int64 payload and the type-name shortcut
    "every admitted type outside Int/Float/Str/Bool → bit set" is followed, the slot is
    marked while holding a scalar: `relocationTarget` (`relocation_marks.hpp:50–56`)
    decodes any non-negative Int64 ≤ `CellRef` max as a referent, so a Duration payload
    that happens to name a live ephemeral cell is harvested into `extraRoots` and its
    payload rewritten at restatement — the exact §9.7 corruption class, one type over.
    The design's own primary rule ("the discriminator is the emit channel, not its type
    name", `:287–288`) would classify them correctly; the parenthetical and the
    deferred/scalar partition contradict it. Fix: move `()`/`Duration`/`Time` into the
    plain/deferred accounting explicitly (or justify cell-index representations).
  - **"Already true today for … nested `Map` roots" is not true today.** No Map-value
    lowering exists: `ExprKind::Map` hits `preflight`'s `default:` refusal
    (`compiler.cpp:1250–1252`) — Track 4C pending. The gating clause ("storability gated
    by the value expression's lowering yielding a cell index") covers it, but "already
    true today" misstates landed coverage.
  - **"`Bottom`-typed field results" do not universally yield a cell index.** `#FIND`
    yields the member's *rendered* `CellValue` (`vortex_vm.cpp:886`): int64 index only
    when the member's content is one; a nested-record member renders its functor-name
    **string** (the `marshalTermExpr` head cell's `textOf`), a scalar field renders its
    scalar. Only cell-content members qualify — the claim needs the same channel
    qualification.
- **M2 — The deep-marks write-path enumeration names a nonexistent verb, mis-categorizes
  link writes as payload writes, and omits the real payload writers (plan `:299–305`,
  `:974–977`, `:1268–1271`; P39 row `:1217`).**
  - **`std:meta.set_value` does not exist.** `isMetaVerb`'s `kVerbs`
    (`decls.cpp:261–309`) contains `set_values` (`:307`) and `set_var` (`:308`) — no
    `set_value`; `metaVerbNameOf` (`:313–323`) funnels only those names, and executor
    dispatch (`executor.cpp:1205–1213`) handles exactly `set_values`/`set_var`. The real
    `set_value` is **`std:zigzag.set_value`** → `#ZZ_SET_VALUE` (`vortex_stdlib.cpp:
    2998–3004`, export `:5979–5989`) → `zzSetValue` → `core_.writeValue(cell, 0,
    nullopt, val)` (`:7243–7248`) — an arbitrary-`CellValue` payload write that squarely
    needs the discipline and is unlisted under its real name.
  - **`std:meta.set_values`/`set_var` are link writes, not payload writes.**
    `MetaRuntime::setValues`/`setVar` unlink+relink a `+d.values` edge to a *cell*
    (`meta.cpp:3028–3044`) — link-encoded, self-promoting, mark-free by the design's own
    rule. Listing them as payload-write paths is a category error (harmless but wrong);
    the cells they link may *contain* marked payloads, but the mark belongs to the
    payload's own write site.
  - **Unlisted payload writers:** `OpcodeKind::FieldSet` (`vortex_vm.cpp:895–925`) —
    owner-field `:=` writes any rendered value, including cell-index payloads, into
    persistent record members; `VortexCore::writeValue`/`insert`/`append`/`splice`/
    `newCell(…, val)` public API (`vortex_core.cpp:200–305`); `pushBack`/`createList`'s
    `valueCell` payload cells (`vortex_stdlib.cpp:3624–3641`, `:3926–3930`); and
    `storeVar`'s `var.slot` `writeValue` (`executor.cpp:625–654`) — which already
    implements the needed discipline *and* its converse: it **unlinks stale marks** when
    a ref slot receives a scalar (`:631–639`, with the corruption rationale spelled out).
    No analogous mark-clearing is specified anywhere for map slots: `mapSet`'s update
    arm reuses `valCell` via `writeValue` (`:3744`), so a marked slot overwritten by
    scalar-channel data (reachable for `Opt<V>` — `none` is the bare-0 scalar store per
    `executor.cpp:663–666`/`:691`) keeps a stale mark that `relocationTarget` will
    decode. P39 says only "re-marking … is a no-op" — it never specifies clearing.
  - Net: "the one real requirement" is enforced at a list that misses the landed
    `std:zigzag.set_value` payload writer and the `FieldSet`/`writeValue`-API surface,
    while claiming a verb that does not exist.

## MINOR

- **m-R9-01 — Line-cite drift.** `compiler.cpp:43–58` should be `:45–57` (`scalarType`;
  `:43` is the `Scalar` enum's `};`, `:58` blank). `vortex_stdlib.cpp:3749–3751` "the
  fresh-link `valueCell` arm" actually sits at `:3745–3748` (the `else` block,
  `valueCell(val)` at `:3747`); `:3749–3751` is `return true;`/the `cmp < 0` branch head.
- **m-R9-02 — "Re-marking … is a no-op" is mechanism-false.** `markCellRelocation`
  unconditionally mints a marker cell and `link()` *displaces* the existing POS occupant
  (`arena_manifold.cpp:1405–1435`), orphaning the prior marker. Outcome-equivalent (the
  slot stays marked; `markedRelocationSlots` still finds it) but each re-mark leaks an
  unreachable marker cell — same point r8 m-R8-02 raised; P39's phrasing papers over it.
  Related: no mark-*clearing* spec on scalar overwrite (see M2).
- **m-R9-03 — P39's file list may be incomplete for its own deliverables.** "Cell-typed
  term/record leaves" in `marshalTermExpr` need either a new `ExprKind` for cell-valued
  leaves (`ast.hpp:38–103` has none; parser/resolve/checker coverage) or a signature/
  resolver extension — `marshalTermExpr` callers are `decls.cpp:367` and
  `compiler.cpp:839`, and `decls.cpp` is not in the P39/P37-adjacent file list for this
  work. Covering `FieldSet` payload writes would additionally touch `vortex_vm.cpp`.
  Neither `ast.hpp`, `parser.cpp`, `decls.cpp`, nor `vortex_vm.cpp` appears in the P39
  row (`:1217`) or companion (`missing-features.md:1012`).
- **m-R9-04 — "(image.stubbed)" misattributes the pending-lowering evidence.**
  `image.stubbed` records stubbed *declarations* and emitter-refused bodies
  (`decls.cpp:179`,`:1452`,`:2226`,`:2285`), not per-construct expression-lowering gaps;
  `List`/`Opt`/`Tuple` lowerings are `preflight` `default:` refusals
  (`compiler.cpp:1250–1252`, emit `:1923–1925`). Approximately right, precisely wrong.
- **m-R9-05 — §8 P39 row says "per the `Scalar` discriminator" (`:1217`).** The `Scalar`
  enum cannot name non-scalar types (`scalarType` → `nullopt`); the actual discriminator
  is the emit channel feeding the `marks` operand. Loose compression of the (correct)
  Track-1C wording — align or drop "`Scalar`".

VERDICT: NOT CONVERGED — the mechanism core verifies exact (7-case `scalarType`,
dimension-agnostic pos+neg promote BFS `arena_manifold.cpp:1844–1866`, role-agnostic
`markedRelocationSlots:89–103`, recursive session-scope chain, bitmask consistency with
r8), but two MAJOR spec-accuracy defects must be fixed first: (M1) the emit-channel
enumeration falsely claims `()`/`Unit` yields a cell index (it yields an empty-string
payload — `compiler.cpp:1653–1654`, `:381–383`, `executor.cpp:706–708`), leaves admitted
scalar-channel `Duration`/`Time` in neither the plain nor deferred partition (a latent
`relocationTarget` misdecode → §9.7-class corruption once lowered), and overclaims "already
true today" for `Map` roots and `Bottom` field results; (M2) the deep-marks write-path
list cites a nonexistent `std:meta.set_value` (real: `std:zigzag.set_value` →
`zzSetValue`/`writeValue`, `vortex_stdlib.cpp:2998–3004`/`:7243–7248`), mislabels
link-writing `set_values`/`set_var` (`meta.cpp:3028–3044`) as payload writes, and omits
`FieldSet` (`vortex_vm.cpp:895–925`), the `writeValue` API, list `valueCell`s, and any
mark-clearing-on-scalar-overwrite rule (`storeVar` precedent `executor.cpp:631–639`).
