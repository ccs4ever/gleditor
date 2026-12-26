# Round 9 Disposition — P39 "Full-Range Map Values" delta

**Scope**: the P39 amendment only — Track 1C item 5's full-range/deep-marks/store-read-contract/
consumer-coverage/deferred bullets, Track 4C item 5, §7.1, §8 P37/P39 rows, §9 additions, and the
companion `vagent-metacircular-missing-features.md` P39 row. Six lanes ran in parallel against the
plan as it stood mid-amendment; the plan grew 1283→~1390 lines during the round as findings were
applied, so several lanes' "current text" notes overlap. Every BLOCKING/MAJOR claim below was
verified against live source before disposition.

**Lane tally**: zigzag CONVERGED (0B/0M/5m); vortex, codebase-runtime, architect, ergo, writer each
NOT CONVERGED (0B, 1–4 MAJOR, 3–5 MINOR). All findings accepted and applied; no refusals, no
deferrals beyond those the design itself records.

______________________________________________________________________

## zigzag — CONVERGED, 5 MINOR (all applied)

- Re-marking is *replacement*, not idempotent — `markCellRelocation` mints a fresh `"cell"` marker
  and `link` displacement orphans the old one (`relocation_marks.hpp:68–77`,
  `arena_manifold.cpp:1405–1435`); plan now pins the `linked()`-guard idiom
  (`executor.cpp:678–680`).
- Fresh-link `valueCell` cite corrected `:3749–3751` → `:3745–3748`.
- Nonexistent `std:meta.set_value` replaced by the real enumeration: `writeValue`-family setters
  (`std:zigzag:set_value`→`zzSetValue`→`writeValue`, `vortex_stdlib.cpp:2998–3004`/`:7243–7248`),
  `VortexCore` payload API, `FieldSet`, list `valueCell`s; `set_values`/`set_var` correctly exempted
  as link-encoded (`meta.cpp:3028–3044`).
- Clear-on-scalar-overwrite specified (unlink `+d.mesh.relocation` POS, `executor.cpp:635–639`
  idiom; `storeVar` precedent `executor.cpp:625–654`).
- "Scalar discriminator" glosses → emit channel in plan and companion.

## vortex — NOT CONVERGED → fixed (1 MAJOR, 3 MINOR)

- **MAJOR-1 — `regenesisCycle` divergent harvest** (verified `lineage.cpp:441–467`): the existing
  loop skips `!isEphemeral(slot)` marked slots (`:457`), silently disabling durable restate for
  persistent-slot writes — the routine post-promote map/meta payload write under P39 — because
  `commitStateSide` grants `Clears` but never `Values` (`lineage.cpp:473–475`,
  `arena_manifold.hpp:238`). Its `d.ref`/`d.refFor` recipe exclusion (`:454–462`) is load-bearing
  yet absent from `harvestRelocationTargets` (`relocation_marks.hpp:106–114`). **Fix**: consumer-
  coverage bullet now names `regenesisCycle` and specifies the unified harvest — target-keyed,
  slot-ephemerality-agnostic, recipe-filtered; `restateRefSlots`'s tail already covers persistent
  slots once twins exist.
- MINOR-1 (`:267` "iff `K`/`V` is \`Cell\`\`) — already fixed by the writer-lane edit; verified
  current text states the per-slot emit-channel rule.
- MINOR-2 — `isEphemeral` mint-gate locus specified: the `marks` operand licenses marking but cannot
  see ephemerality; each mint site decodes the payload and gates before `markCellRelocation`.
- MINOR-3 — `mapSet`'s three insert arms enumerated (`:3726–3727`, `:3766–3767`, `:3797–3798`)
  alongside the update arms.

## codebase-runtime — NOT CONVERGED → fixed (2 MAJOR, 5 MINOR)

- **MAJOR-1 — emit-channel enumeration false** (verified `compiler.cpp:1653–1654`,`:381–383`,
  `executor.cpp:706–708`,`:663–691`): `()`/`Unit` emits an *empty-string payload* (scalar channel),
  `Duration`/`Time` classify scalar, `Opt`'s channel is *value-dependent* (`none`→scalar-0,
  `Some(ref)`→marked — the `storeVarRef`/`storeVar` precedent implements both halves). "Already true
  today" overclaimed `Map` roots (no lowering — `compiler.cpp:1250–1252`) and unqualified `Bottom`
  field results (`#FIND` yields member render, `vortex_vm.cpp:886`). **Fix**: the partition is
  rewritten around the per-store payload kind, not the static type; determined cases enumerated;
  `Opt` value-dependence and the clear-half made explicit.
- **MAJOR-2 — write-path enumeration** — same correction as zigzag's MINOR-3 plus `FieldSet`
  (`vortex_vm.cpp:895–925`), `VortexCore` API, list `valueCell`s, `storeVar` precedent.
- MINORs: `scalarType` cite `:43–58`→`:45–57`; `()`/`Unit` cell-index claim corrected (this lane's
  evidence superseded zigzag's); `image.stubbed` misattribution → `preflight` `default:` refusals;
  P39 row "`Scalar` discriminator" → emit channel; register file list extended.

## architect — NOT CONVERGED → fixed (1 MAJOR, 5 MINOR)

- **MAJOR-1 — consumer set incomplete** (verified `mesh_value.cpp:169–170`,
  `arena_manifold.hpp:956–958`, `publication.cpp:586`/`:689`, `p16.cpp:156–196`): the actor
  checkpoint publish promotes with default-empty `extraRoots` and no restatement, and the P16
  ceremony's marked-cell inventory walks `+d.refs` chains only — blind to marks on `+d.values`-hung
  `valueCell`s, term leaves, element payloads. **Fix**: new "Consumer coverage (P39)" bullet —
  `publishValueImpl` gains `markedRelocationSlots`→`extraRoots` harvest + twin-map `setValue`
  restate and/or the P16 inventory widens to the dims-agnostic scan; consumer files added to both
  register rows.
- MINOR-2 — `marshalTermExpr` "Cell-typed leaves" trigger specified: gated on a cell-valued leaf
  form (marshal is static, `compiler.cpp:836–838`); signature gains emit-channel or callers
  post-mark; `decls.cpp:367`/`compiler.cpp:839` ripple noted.
- MINOR-3 — "not rejected at formation" contradiction resolved (deep-marks rule rejects nothing;
  admission governed by deferred list).
- MINOR-4 — §9 mitigation re-synced to the corrected write-path enumeration.
- MINOR-5 — `V`-domain enforcement sites named: `validateType` `Map` arm (`checker.cpp:761–772`)
  *and* literal inference (`checker.cpp:2519–2528`, incl. the `CellRef` surface-name leak).
- MINOR-6 — register file list extended (`decls.cpp`, `lineage.cpp`, checkpoint consumers).
- Structural notes folded in: mint-site consolidation clause (`markCellRelocation`/`refCell` +
  `linked()` guard; `storeVarRef`/`fragment.cpp:98–99` precedents), marks-bitmask `constexpr` home
  beside `cellRelocationDimension` (`foreign_op_handle.hpp:24–25`).

## ergo — NOT CONVERGED → fixed (1 MAJOR, 5 MINOR)

- **MAJOR-1 — store/read contract unspecified** (verified `agent-language.md:256–261`,`:1483–1484`,
  `:3476`, `vortex_stdlib.cpp:3742–3751`): storing a cell index is reference semantics — a second
  not-copied class against V11's "values are copied when stored — except `Cell`". **Fix**: new
  "Store/read contract (P39)" bullet — cell-backed `V` stores by root index; fetched handles alias
  the stored structure until slot overwrite; `==` is root-index identity with the promote-staleness
  caveat; `map.get`/`for` yield the structure root (not a ref-box) so read paths cannot diverge;
  V11/§8.7/§5.9 exception-list amendment scheduled in doc-sync; §9 gains "Refused: Copy-on-store"
  with the accepted-alternative rationale (deep manifold clone = new mechanism, O(size)/store).
- MINOR-1 — marks-bit parenthetical/type-name universals removed; determined cases enumerated.
- MINOR-2 — deferred-boundary wording fixed; `Event` disambiguated (builtin supertype deferred, user
  event decls admitted); `Result` value-position rule named.
- MINOR-3 — identity semantics + promote-unstable `==` added to §10.5 doc-sync.
- MINOR-4 — domain sentence gains inferred-only `Tuple`/`Bottom` (`checker.cpp:2494`,`:3383`).
- MINOR-5 — doc-sync extended: session-scope rebuild yields a new map value (aliases keep stale
  shape); storability ≠ admission; `missing-features.md` §12 row 4 stale `K` set fixed in place
  (`Str`/`Int`/`Cell` → `Str`/`Int`/`Bool`/`Cell`).

## writer — NOT CONVERGED → fixed (4 MAJOR, 5 MINOR)

- **M1** — Boundary-discrimination bullet's stale "iff `K`/`V` is `Cell`" replaced by the per-slot
  emit-channel rule (the only true self-contradiction in the delta).
- **M2/M3** — "all thirteen proposals"→"fourteen" (`:1249`); header companion list→"P36–P39".
- **M4** — `foreign_op_handle.hpp` added to both P39 register rows (the `constexpr` home).
- MINORs — "six-part" count dropped; §9 "Refused"→"Deferred (Phase-1)" for agent handles; track
  titles carry P39 (`(P37, P39)`, `(P31, P37, P39)`); `VortexCore` API marked channel-blind (marks
  applied at the writing call site); `agent-language.md`'s six stale proposal enumerations added to
  doc-sync scope.

______________________________________________________________________

## Post-disposition state

The P39 design now specifies: the emit-channel discriminator (per-store payload kind, not type
name); the complete write-path enumeration with mark-clearing; the store/read contract (reference
semantics + V11 amendment); the complete consumer set (`zzPromote`, spawn-image, checkpoint publish,
`regenesisCycle` with the unified target-keyed/slot-agnostic/recipe-filtered harvest); the
deferred-category boundary with dual formation-site enforcement; recursive session-scope; and honest
storability gating. All six lanes' mechanism cores verified against live source; every citation in
the delta was spot-checked exact by at least one lane.

**Next**: Round 10 re-verifies the five revised lanes against this text; zigzag's CONVERGED stands
(its mechanism claims — 2-degree marks dim, dimension-agnostic BFS, session-scope — are untouched by
the corrections, though its `()`/`Unit` classification was superseded by codebase's three-cite
evidence).
