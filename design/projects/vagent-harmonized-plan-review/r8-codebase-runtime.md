# Round 8 critique: Codebase Expert — HARMONIZATION DELTA (CellRef→Cell surface rename)

**Reviewer**: Codebase Expert shard critic, Round 8
**Target Document**: `design/vagent-harmonization-and-missing-features-implementation-plan.md`
(1199 lines) + companion spec diffs `design/vagent-agent-language.md`,
`design/vagent-metacircular-missing-features.md`
**Repo root**: `/data/git/gleditor-restore/.worktrees/metacircular-compiler` — paths below are
relative to that root; HEAD = `0a9369ff931a` (all three docs carry uncommitted harmonization
edits on top).

**Scope**: verification of every NEW/changed claim since the R6 CONVERGED read — the rewritten
Track 1C item 5 `Cell`-payload/marks residual (`:243–313`), Track 4C items 3/5/6 (`:915–955`),
Track 4D signature (`:971–977`), §7.1 P37 test row (`:1116`), §8 P37 register row (`:1153`), and
the spec-doc surface renames. Prior: `r6-codebase-runtime.md`.

Tally: 0 BLOCKING, 0 MAJOR, 5 MINOR.

______________________________________________________________________

## Brief-item verification (all anchors exact or claim-true)

- **`std:map:set` `marks: Int` 4th operand is feasible and convention-consistent.**
  `buildMapModule`'s `set` binding is `inputParams = {root, key, val}`
  (`vortex_stdlib.cpp:7440–7451`, module `:7429–7497` exact); `#MAP_SET` reads
  `args[0..2]` under `args.size() > N` guards (`:3074–3082`). Every `#OP_` handler takes a
  runtime `std::vector<CellValue>` with per-index defaults — optional trailing args are the
  established pattern (`#ZZ_INSERT` text `:2924–2927`, `#ZZ_LINK` dir `:2951`, `#ARRAY_*`
  dims). A 4th `marks` arg slots in identically. See m-R8-05 for the arity-wording caveat.
- **Key AND value slot cells can both carry `+d.mesh.relocation` marks.** `mapSet`
  (`:3707–3815`) allocates the key cell via `makeCell`/`makeScalarCell` at three sites
  (`:3716–3725`, `:3756–3765`, `:3787–3796`) and the value cell via `valueCell(val)`
  (`:3926–3930`, four call sites `:3727/:3747/:3767/:3798`). `markCellRelocation`/
  `refCell` (`relocation_marks.hpp:68–86`) are free functions taking `(arena, core, cell)` —
  callable from `mapSet` which holds `core_`; the mark is one extra POS link under
  `d.mesh.relocation`, orthogonal to the slot's role links (`d.values`/`d.left`/`d.right`/
  `d.step`/`d.grab`), and each slot cell gets its own fresh marker cell — no two-degree
  conflict. `markedRelocationSlots` (`:89–103`) scans `arena.cells()` for the mark
  regardless of the slot's map role — dimension-agnostic as claimed.
- **`Cell` keys already admitted — exact.** `checker.cpp:2520–2526` whitelist is
  `{Str, Int, Cell, CellRef, MicroVersion, Bool}` (`"Cell"`/`"CellRef"` at `:2522`) — set
  matches the doc verbatim; canonical narrowing to `{Str,Int,Bool,Cell}` drops exactly
  `CellRef`+`MicroVersion`. `validateType` scalars `:754–757` contains `"Cell"` (`:757`)
  and — notably — does **not** contain `CellRef`, so the allowlist's `"CellRef"` string is
  indeed dead (a `Map<CellRef,_>` annotation dies earlier as UnknownName). Function range
  `:753–773` exact. `Float` is absent from both landed and canonical K sets — consistent.
- **Session-scope asymmetry (keys rebuild / values self-heal) is mechanism-sound.** Key
  payloads ARE the BST sort key (`compareCellValues` int64-int64 numeric at
  `vortex_stdlib.cpp:105–110`; function `:99–139` exact) encoded by the persisted
  `d.left`/`d.right`/`d.step` topology; value payloads hang off `d.values` and take no part
  in ordering. Restatement (`restateRefSlots` marked-slot tail `lineage.cpp:184–186`;
  `exportImageToStore` restate `:6846–6857`) rewrites every marked slot's Int64 payload to
  the twin position — corrupting for keys (order inverts vs topology → lookups miss while
  `+d.step` rank-walk survives, exactly as doc `:303–305` says), harmless for values.
  `restateRefSlots` is vagent-local (`lineage.cpp:129–188`, anonymous namespace) and
  early-returns without vagent dims (`:149–152`) — the doc's dims-agnostic-entry-point
  requirement is correctly identified. `zzPromote` (`:7267–7300`) contains no restatement
  and repoints at `:7298` before any — ordering hazard claim exact.
- **Promote-path completeness claims exact.** `zigzag::promote`'s BFS follows relocation
  handles only via `isCellRelocationHandle` (`arena_manifold.cpp:1838–1843`, predicate
  `foreign_op_handle.cpp:109–117` requires `ValueKind::OpHandle` at `:111`) — Int64-marked
  slot payloads are values, not edges, so referents named only by payloads need
  `extraRoots` seeding (`:1819–1826`); `harvestRelocationTargets`
  (`relocation_marks.hpp:106–114`) filters `isEphemeral` (`:111`) in
  `markedRelocationSlots`/`arena.cells()` scan order (`:95`). Mint order = BFS discovery
  (`arena_manifold.cpp:1808–1916`). `exportImageToStore` refuses non-ephemeral/proxy marked
  targets at `vortex_stdlib.cpp:6696–6700` — "marks minted only for `isEphemeral`" exact.
  `ephemeralBit` `manifold.hpp:154`; `link` displaces `arena_manifold.cpp:1405–1435`;
  `relocation_marks.hpp:43–44` "Integer shape alone does not declare a reference" — all
  exact. Includes present: `lineage.cpp:16`, `vortex_stdlib.cpp:24`.
- **Track 4C item 6 cites all exact.** `metaVerbNameOf` `decls.cpp:313` is the single
  funnel — `isMetaCall` `:325`, `hostVerbOf` `:333`, `bodyHasHostVerb` `:353`,
  `mintHostStep` `:493` (calls it `:496`); Field callees match on bare `callee.text` with
  no qualifier check (`:319–321`; `ExprKind::Field` carries field name in `text`, base in
  `children[0]` — `parser.cpp:1153–1157`), so `zz.make_cell` would mint `meta:make_cell`
  (`:500`) absent the precede-guard — claim true. `"make_cell"` is in `kVerbs`
  (`decls.cpp:301`); meta `make_cell` exec `executor.cpp:1078–1092` returns the cell as
  int64 index — "scalar-value → int64-index semantics" accurate. `#ZZ_*` dispatch inside
  `VortexStdLib::call` `vortex_stdlib.cpp:2899–3023` exact; `OpcodeKind::Nop` inert
  `vortex_vm.cpp:2139–2141` exact; `buildZigzagModule` `:5840` + `moduleBuilders_`
  `vortex_stdlib.hpp:616` exact (module already exports all six §10.4 symbols);
  impls `:7225–7300` exact (`zzResolveDim` `:7250–7265` searches only — "no minting"
  accurate vs spec's "minting it if absent" intent); `dim_named`
  `checker.cpp:1131–1132` `Str → Opt<Cell>` and `make_cell` `:1137` `{any} → Cell` exact,
  both inside `metaCallable` (`:1098`); import allowlist `:3474–3476` exact (std:zigzag
  genuinely absent); hypertime qualifier logic `:1050` (`!qualifier ||`) + gate `:1053`,
  signature rows `:1054–1081` — cite `:1050–1081` covers both. `compiler.cpp:1250–1252` /
  `:1923–1925` are the `default:` refusal arms — exact.
- **`agent-language.md` §10.4 now `Cell`-typed — exact.** Signatures at `:1992–1997`:
  `make_cell(text: Str): Cell`, `text_of(cell: Cell): Str`, `set_text(cell: Cell, text:
  Str): ()`, `set_value(cell: Cell, value: CellValue): ()`, `resolve_dim(name: Str): Cell`,
  `promote(root: Cell, budget: Opt<Int>): Result<MicroVersion, ZigzagError>` — matches the
  doc's "§10.4 types" and Track 4C item 6's `Result<MicroVersion, ZigzagError>` wrap.
- **Track 4D `spawn image(root: Cell | MicroVersion)` (`:971`)** — `|` is spec-doc
  either-type notation (same form as `agent-language.md:109`), not surface grammar
  (`Parser::type()` `parser.cpp:437–461` has no union) — consistent usage. `lineage.cpp:
  85–188` covers `restateScopeArms` (`:85`) + `restateRefSlots` (`:129–188`);
  `markedRelocationSlots` defined `relocation_marks.hpp:89–90`, used `lineage.cpp:186`;
  `seedProgramImage` `:240–357` (ends `:355–356`) calls both restates `:293/:295`;
  `MetaRuntime::validate` `meta.cpp:506–711` — all exact.
- **§7.1 `:1116` and §8 P37 `:1153` wording consistent** with Track 1C item 5 (`K ∈
  {Str,Int,Bool,Cell}`, `V ∈ {Str,Int,Float,Bool,Cell}`, marks bitmask, keys
  session-scoped / values self-heal, `MicroVersion` rejected) and Track 4C item 5
  (type-directed bits, `marks = 0` scalar path) — verbatim-consistent compression.
- **Spec-doc consistency verified by diff.** `agent-language.md`: sole remaining
  `CellRef` is `:3499` `std::optional<CellRef>` (C++ mention, correctly preserved); all
  other hits renamed to `Cell` (`:109`, `:338–339`, `:1093`, `:1112–1115`, `:1129`,
  `:1457`, `:1838`, `:1992–1997`, `:2204`, `:3268`, `:3390`, `:3399`).
  `missing-features.md`: `CellRef` survives ONLY in the impl-table C++ signatures
  `:191–197` (`zz* -> Opt<CellRef>`, correctly preserved); all surface sigs now `Cell`
  (`:219–232`, `:236–253`, `:320`, `:496`, `:918`, `:1087`).

## MINOR

- **m-R8-01 — C++-name leak persists adjacent to the harmonization boundary.**
  `agent-language.md:1995` and `missing-features.md:245` keep `value: CellValue` in surface
  signatures — `CellValue` is the C++ `zigzag::vortex::CellValue` variant
  (`vortex_core.hpp:30`), the same leak class the harmonization removed for `CellRef`.
  `missing-features.md:250–253` also keeps `resolve_dim → Result<DimRef,…>` and
  `promote → Result<Str,…>` while `agent-language.md:1996–1997` says `Cell` /
  `Result<MicroVersion,…>` — the two spec docs' zigzag signatures still diverge on return
  types (pre-existing; the diff renamed only the cell type). FIX: either bless
  `CellValue`/`DimRef` as surface type names in §5 or align both docs' §10.4-equivalent
  signatures.
- **m-R8-02 — `marks` bit1 vs the `cmp==0` update path unspecified.** `mapSet`'s
  existing-key branch (`vortex_stdlib.cpp:3742–3748`) reuses the stored `valCell` via
  `core_.writeValue` in place — no new slot cell is minted, so "minting `refCell()` marks
  on the stored slot cells" does not literally cover updates: an unmarked `valCell`
  updated under `marks&2` stays unmarked, and re-marking an already-marked cell displaces
  its first marker (link two-degree, `arena_manifold.cpp:1405–1435`). Unreachable for
  well-typed `Map<K,Cell>` (every set emits bit1), but the spec should state
  ensure-mark-vs-skip on the update path.
- **m-R8-03 — `std:map` still outside the checker import allowlist.** Track 4C item 6 /
  P37 add only `std:zigzag` (`checker.cpp:3474–3476`); `agent-language.md:3319` shows
  `import std:map (has, keys, len)` — function-style `std:map` imports remain rejected
  unless a later track adds the path (member-call lowering may not need it).
- **m-R8-04 — Zigzag qualifier-only admission scope ambiguous for sibling rows.** "The
  zigzag signature rows admit `make_cell` **only** under the module qualifier — no
  hypertime-style `!qualifier ||` unqualified admission" reads make_cell-specific, but a
  literal reading bars unqualified `promote`/`resolve_dim`/etc., contradicting the spec's
  own `import std:zigzag (promote)` symbol-import example (`agent-language.md:3229`).
  Verified `make_cell` is the SOLE `kVerbs` collision (`decls.cpp:261–309` — no
  `promote`/`resolve_dim`/`text_of`/`set_text`/`set_value`), so siblings presumably keep
  `!qualifier ||` admission — say so explicitly.
- **m-R8-05 — "existing arity is preserved" holds at dispatch, not at the module
  signature.** `#MAP_SET`'s `args.size()` guards make a trailing `marks` default to 0 for
  raw `call()`/host callers (`vortex_stdlib.cpp:3074–3082`), but `buildMapModule`'s
  `inputParams` is fixed-arity — `set` becomes a 4-param export (`:7449–7450`) and
  `persistRoutineBinding` writes that signature into images. Pre-change persisted images
  keep 3-param signatures (harmless — marks defaults 0), and no source-level `std:map`
  import exists yet, so impact is nil today; the wording could mislead about which arity
  is preserved.

VERDICT: CONVERGED — every new/changed anchor in the harmonization delta verifies exact or
claim-true: the `marks: Int` 4th operand fits `#MAP_SET`'s guarded-args convention and both
key and value slot cells can carry `+d.mesh.relocation` marks (role-agnostic
`markedRelocationSlots` sweep covers either); `Cell` keys are genuinely already admitted
(`checker.cpp:2520–2526`, `:754–757`) with `CellRef` confirmed dead; the keys-session-scoped
/ values-self-heal asymmetry follows correctly from payload-is-sort-key vs
payload-off-`d.values`; all Track 4C item 6 cites (`decls.cpp:313/325/333/353/493/301`,
`executor.cpp:1078–1092`, `vortex_stdlib.cpp:2899–3023`/`:5840`/`:7225–7300`,
`vortex_vm.cpp:2139–2141`, `checker.cpp:1131–1132`/`:1137`/`:3474–3476`/`:1050–1081`) are
exact; §10.4 is `Cell`-typed; spec docs have no orphaned surface `CellRef` (only the two
sanctioned C++ mentions). Five minor wording/spec-precision nits remain (C++-name leaks
`CellValue`/`DimRef` + divergent zigzag return types across the two spec docs; unspecified
ensure-mark semantics on `mapSet`'s update path; `std:map` absent from the import
allowlist; ambiguous qualifier-only scope for non-colliding zigzag rows; "existing arity
preserved" true at dispatch but not at the module signature). No blocking or major issues.
