# R9 — System Architect critique (P39 "Full-Range Map Values" delta)

Scope: the Round-9 P39 delta only — Track 1C item 5's full-range/deep-marks/deferred bullets
(`vagent-harmonization-and-missing-features-implementation-plan.md:280–366`), Track 4C item 5
(`:992–1006`), the §7.1 map row (`:1188`), the P37/P39 register rows (`:1242`, `:1244`), §9's two new
refusals (`:1290–1299`, `:1306–1310`), and the companion `vagent-metacircular-missing-features.md:1012`
P39 row. Verified against the live tree (`checker.cpp`, `compiler.cpp`, `marshal.hpp`,
`vortex_stdlib.cpp`, `relocation_marks.hpp`, `lineage.cpp`, `executor.cpp`, `meta.cpp`, `p16.cpp`,
`fragment.cpp`, `mesh_value.cpp`, `arena_manifold.cpp`, `foreign_op_handle.cpp`, `publication.cpp`).

Note on timing: the plan was revised *during* this review (the `writeValue`-family correction, the
`set_values`/`set_var` link-encoded exemption, the mark non-idempotence correction, the mark-clearing
transition rule, and the `valueCell` cite fix all landed mid-pass). Findings below are against the
current text.

## Verdicts on the delta's own claims

The revised text gets the hard mechanics right, and I verified each load-bearing citation:

- **Marks stay inside existing ops.** The `marks` operand is one `Int` arg on the existing
  `#MAP_SET` binding (`buildMapModule` `set`, `vortex_stdlib.cpp:7438–7452`, `inputParams`
  `{root,key,val}` at `:7449–7450` — the 4th `bindInput` claim is accurate); minting reuses
  `refCell`/`markCellRelocation` (`relocation_marks.hpp:68–86`); restatement reuses
  `markedRelocationSlots`/`relocationTarget`/`harvestRelocationTargets` (`:45–114`) and the P16
  twin-map + `setValue` pattern (`exportImageToStore` `:6846–6857`, `restateRefSlots`
  `lineage.cpp:184–186`). No new opcode, op family, or VM surface — the C++/Vortex division is
  correct: mechanism in the engine, policy (the bit computation) in the lowering.
- **The emit-channel discriminator is the right call.** Keying marks on "the channel the lowering
  actually emits" rather than the type name correctly handles `()`/`Unit` (emits the
  `cells_->unit` cell index → marked despite `scalarType` calling it `Scalar::Unit`,
  `compiler.cpp:45–57`) and future-proofs scalar-channel types (`:291–293`). `scalarType`'s
  `nullopt`-for-the-rest behavior is accurately described.
- **`markCellRelocation` is correctly documented as non-idempotent** (`:313–316`): each call mints
  a fresh `"cell"` marker (`relocation_marks.hpp:72`) and `link` displacement orphans the old one
  (`arena_manifold.cpp:1405–1435` verified). The prescribed `linked()` guard
  (`executor.cpp:678–680`) and the clear-on-scalar-transition idiom (`executor.cpp:635–639`) are
  real, correctly cited, and correctly scoped ("map `V` is type-fixed per instance so the
  transition can't arise on P39's own paths").
- **`std:meta.set_values`/`set_var` exemption is now correct** (`:306–308`, `:1004`): both are pure
  `+d.values` link writes (`meta.cpp:3028–3044` verified) — link-encoded, BFS-covered, no marks.
  The `writeValue`-family enumeration (`std:zigzag:set_value` → `zzSetValue` → `writeValue`,
  `:2998–3004`/`:7243–7248`) names the real payload setters.
- **Deferred boundary is clean.** `Agent`/`Space`/`Intention`/`Timer`/`Event` are `validateType`
  scalars (`checker.cpp:754–757`) deferred *only* as map `V` — a domain restriction, not a
  two-tier type system; they remain first-class elsewhere. `Result` isn't yet admitted at all
  (Track 4C item 6 pending), so "return-type-only" deferral is consistent.
- **Citation spot-checks all pass**: `validateType` `:754–757`, import allowlist `:3474–3476`,
  promote BFS `dimensionsOf` pos+neg `arena_manifold.cpp:1844–1866`, OpHandle-only relocation
  chase `foreign_op_handle.cpp:109–117`, `ephemeralBit` `manifold.hpp:154`,
  `exportImageToStore` non-ephemeral refusal `:6696–6700`, `zzPromote` relocation chase +
  premature `repointCurrentVersion` `:7276–7298`, `restateRefSlots` early-return `:149–152` and
  marked-slot tail `:184–186`, `markedRelocationSlots` slot-scan `:95`, `compareCellValues`
  numeric `:105–110`, `link` displaces `:1405–1435`, `make_cell` meta verb
  `executor.cpp:1078–1092`, `dim_named` `checker.cpp:1131–1132`, `metaVerbNameOf` bare-name match
  `decls.cpp:313–323`, subscript `default:` refusals `compiler.cpp:1250–1252`/`:1923–1925`,
  `#ZZ_*` host dispatch `:2899–3023` + VM-inert `vortex_vm.cpp:2139–2141`, `buildZigzagModule`
  `:5840`/`moduleBuilders_` `vortex_stdlib.hpp:605–626`, `persistRoutineBinding` `d.params`
  `:1700`, `rebindInstance` `:2127`, `zzCloneToChain` `:6366–6382`, `selectClause` fresh-cursor
  precedent `meta.cpp:1341`, `d.left`/`d.right` `vortex_core.hpp:58–59`/`vortex_core.cpp:73–74`,
  genesis names `lineage.hpp:51–52`, hypertime table `checker.cpp:1050–1081`,
  `parameters.find` `:3349–3357`, `identifierList` `parser.cpp:656–660`, bare-`Expr` arm bodies
  `parser.cpp:1369`, `target`/`goalKind`/`planBindings` `ast.hpp:234–236`, reserved-word table
  `token.cpp:8–77`.

## New findings (P39 delta only)

### 1. MAJOR — the deep-marks invariant names its producers exhaustively but only two of its consumers: the actor checkpoint publish path is unaccounted for

**Problem.** P39's correctness claim is that *any* payload slot holding a cell index carries the
mark so `markedRelocationSlots` finds it and the referent promotes + restates. The plan specifies
consumption for exactly two promote callers:

- `zzPromote` (`vortex_stdlib.cpp:7267–7300`) — harvest `markedRelocationSlots` → `extraRoots`,
  twin-map + `setValue` restate, `repointCurrentVersion` reordered last (Track 1C item 5,
  `:332–343`, `:360–366`);
- the spawn-image lifecycle (Track 4D item 2, `:1048–1060` — native `zigzag::promote` +
  "P16 slot restatement via the dims-agnostic marked-slot sweep").

A third consumer exists and is unnamed: **the actor checkpoint publish**. `publishValueImpl`
(`mesh_value.cpp:169–170`) calls `promote(store, parent, arena, root, {limits.operations})` —
`extraRoots` defaults to empty (`arena_manifold.hpp:956–958`) and no restatement follows before
`sealLocalSpool` seals the ops (`publication.cpp:586`, `:689`). The P16 ceremony that fronts this
publish (`p16.cpp`, installed via `MeshActorRuntime::setP16Ceremony`, `mesh_actor.cpp:637–648`)
enumerates marked cells by walking **`+d.refs` chains of `+d.code`-registered heads + installed
copies only** (`EngineP16Ceremony::markedCells`, `p16.cpp:156–196`) — its own comment calls this
inventory "the enumeration the ceremony walks because a lone marker is undiscoverable"
(`:41–43`).

P39's generalized marks live exactly where that inventory cannot see: a `Map<K,V>` value slot is a
`valueCell` hanging off a key cell's `+d.values` edge (`vortex_stdlib.cpp:3727`, `:3747`, `:3767`,
`:3798`); a `Record` leaf payload and a pending `List`/`Opt`/`Tuple` element are likewise outside
`+d.refs`. Concretely, on a checkpoint of an arena holding `m[k] := <cell-backed V>`:

1. the marked `valueCell` promotes (it is link-reachable) but its `Int64` payload — the referent's
   ephemeral position — is written **verbatim** (promote translates links, not payload ints);
2. the referent cell itself is reachable only *through* that payload — no link names it — so it is
   never promoted (`isCellRelocationHandle` is `OpHandle`-kind-gated,
   `foreign_op_handle.cpp:111`; Int64 marks are invisible to the BFS chase at
   `arena_manifold.cpp:1838–1843`);
3. nothing harvests `markedRelocationSlots` into `extraRoots` and nothing restates the payload —
   the resumed manifold reads a dangling position. That is precisely the §9:1290–1294 refused mode
   ("invisible to `markedRelocationSlots` … never promoted … stale ephemeral index … silent
   corruption"), except here the slot *is* marked and the consumer simply never looks.

The plan's own test row promises cell-backed values "stored as marked cell indices that
self-heal via restatement" (`:1188`) without naming which promote the tests exercise; if they
drive only `std:zigzag:promote`, the checkpoint path ships the corruption silently. This is not a
request for new mechanism — the dims-agnostic sweep the plan already homes in
`relocation_marks.hpp` is exactly the consumer-agnostic piece — it is a request that the plan
**enumerate the consumer set completely**: state that every promote/publish of a marked arena
(`zzPromote`, spawn-image, *and* the actor checkpoint publish) routes through harvest +
dims-agnostic restate — or equivalently that the P16 ceremony's re-kind inventory widens from
`+d.refs` chains to `markedRelocationSlots` — and add the consumer file(s) (`mesh_value.cpp` and/or
`p16.cpp`, wherever the checkpoint promote lands) to the register, or explicitly defer checkpoint
coverage to the P16/P29 proposal that owns it. Today P39's file list
(`checker.cpp`, `compiler.cpp`, `marshal.hpp`, `vortex_stdlib.cpp`, `relocation_marks.hpp`,
`:1244`) cannot deliver the invariant it asserts.

### 2. MINOR — `marshalTermExpr` "Cell-typed leaves" has no specified trigger

`marshalTermExpr(arena, core, expr)` (`marshal.hpp:49–113`) carries no type channel: it accepts only
literal kinds plus `Record`/`Term` and refuses everything else (`:106–111`), record literals are
ground-only by design (`compiler.cpp:836–838` — "the marshal is static — literals and nested
terms/records only"), and nested `Record`/`Term` children are *link*-encoded via `+d.step`
(`marshal.hpp:95–97`), which the plan itself exempts. So no currently-marshalable leaf can hold a
cell-index payload, and nothing says which `ExprKind`/typing makes a leaf "Cell-typed" — a
`Cell`-valued `Identifier`/`Call`/`Field` child is not a compile-time constant the static marshal
can fold. Does the signature gain a predicate/type-map parameter (rippling to `decls.cpp:367`
`marshalTerm`, `marshalPatternExpr`, and the `compiler.cpp:839` call site), or does "Cell leaf"
name a yet-unspecified literal form? One sentence naming the trigger and the signature delta
closes it; as written an implementer must invent the channel.

### 3. MINOR — "not rejected at formation" contradicts the deferred-category rejection

`:320` — "Compound and capability-adjacent types are *not* rejected at formation — deferred
categories are listed below" — reads as though agent handles pass `Map<K,V>` formation, which the
next bullet (`:323–327`), §9 (`:1306–1310`), and the P39 register row all deny ("checker admits
them only after a residency review"). Presumably it means *the marks/storage mechanism* does not
reject compounds — only the deferred list does — but as written it is self-contradictory in the
normative risk section's immediate neighborhood. Rephrase to "compound types are admitted at
formation; only the deferred categories below are rejected."

### 4. MINOR — §9's mitigation still enumerates the exempt `std:meta.set_*` writes

`:1295–1299` lists "`std:meta.set_*` writes" among the mark-carrying paths — the pre-revision
wording. Track 1C (`:306–308`) and Track 4C (`:1004`) now correctly exempt `set_values`/`set_var`
as link-encoded and name the `writeValue`-family setters instead. §9 is the normative risk
section; an implementer reading only it would try to mark link writes. Sync it to
"`writeValue`-family setters (`std:zigzag:set_value`/`set_text`)".

### 5. MINOR — the `V`-domain check has two enforcement sites and the plan names neither

Literal formation checks only `K` today — `checker.cpp:2519–2528` admits
`{Str,Int,Cell,CellRef,MicroVersion,Bool}` keys and applies **no** `valType` domain check at all —
while `validateType`'s `Map` arm (`:761–772`) validates that both arguments are known types but
likewise imposes no `K`/`V` domain. The deferred-category exclusion (`Agent`/`Space`/`Intention`/
`Timer`/`Event`/`Result`) must land in *both* places — literal inference and `validateType` — or a
`Map<Int, Agent>` annotation bypasses the refusal §9 promises. The rule is stated; the sites are
not. (Relatedly, `CellRef` survives in the `K` allow-list at `:2522` — a surface-name leak the
harmonization elsewhere bans; pre-existing, but P39 is editing this exact check.)

### 6. MINOR — register file list omits `decls.cpp`/`lineage.cpp` (and the finding-1 consumers)

P39's row (`:1244`) lists five files. `marshalTermExpr` is shared: `decls.cpp:367` (`marshalTerm`)
and `marshalPatternExpr` are callers — any signature or leaf-kind change for finding 2 ripples
there. `lineage.cpp:184–186`'s marked-slot tail is the existing consumer the new dims-agnostic
entry point should let delegate (or explicitly coexist with — restating twice is idempotent but
worth one clause). And per finding 1, the checkpoint consumer files belong in the list or in an
explicit deferral. `ast.hpp`/`executor.cpp` omissions are correct — no new AST kinds, and the
executor's mark idioms are cited, not modified.

## Structural notes (no finding)

- **DRY on the spec side is good**: the discipline is stated once (Track 1C item 5) and
  cross-referenced, not restated, from Track 4C item 5, §9, and both register rows.
- **DRY on the code side has pre-existing debt the delta doesn't worsen but also doesn't fix**:
  the mark-mint shape is already hand-rolled in three places — `markCellRelocation`
  (`relocation_marks.hpp:68–77`), `storeVarRef` (`executor.cpp:677–680`), and the emission-ref
  record (`fragment.cpp:98–99`) — and P39 adds more mint sites. Worth one consolidation clause
  ("all minting routes through `markCellRelocation`/`refCell` with the `linked()` guard") since the
  plan now documents the non-idempotence that makes unguarded call sites buggy.
- **Resource lifecycle is adequately bounded**: each mark costs one marker cell + one dim edge,
  linear in cell-index-holding slots (the P39 cost row's "per-slot bits on existing payload cells"
  is loose — it is per-slot *marker cells*, and they promote as ops against `maxOps`
  (`arena_manifold.hpp:285`, default 65536) — deep compounds consume budget but fail cleanly via
  `nullopt`, never corrupt). Marks minted inside cut choice points ride the same arena trail as the
  payload write they accompany, so arm rollback stays atomic. Mark *growth* is proportional to data,
  not unbounded.
- **Bit positions** (0=key, 1=value) are cross-TU protocol constants shared by `compiler.cpp`'s
  lowering and `vortex_stdlib.cpp`'s `mapSet`; a named `constexpr` in `relocation_marks.hpp` or
  `foreign_op_handle.hpp` (beside `cellRelocationDimension`, `foreign_op_handle.hpp:24–25`) would
  be the config-hygiene home — noted, not filed.
- **`Map<Cell,V>` session-scope** remains honestly scoped: key payloads are the BST sort key
  (`compareCellValues` numeric, `:105–110`), restatement rewrites them, BFS/`extraRoots` order can
  invert the persisted shape — the rebuild contract (`keys` + `get`/`set`) is recursive per map
  instance and correctly exempts `V` values *provided the discipline holds* — which is exactly why
  finding 1 matters.

## Verdict

The delta is mechanically sound and unusually well-cited — the emit-channel rule, the
non-idempotent-mark correction, the clear-on-transition idiom, and the link-encoded exemptions are
all verified against live code. One major remains: the deep-marks invariant's consumer set is
incomplete — the actor checkpoint publish path (`publishValueImpl` → `zigzag::promote` with no
`extraRoots`/restatement; P16 inventory `+d.refs`-scoped) would promote generalized marks verbatim
and drop their referents, the precise corruption §9 refuses. Name the consumer or defer it
explicitly, and sync the five minors.

VERDICT: NOT CONVERGED — 0 blocking, 1 major, 5 minors
