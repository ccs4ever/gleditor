# Round 10 critique: PL Design & Ergonomics Expert — P39 "Full-Range Map Values" re-verification

**Repo root**: `/data/git/gleditor-restore/.worktrees/metacircular-compiler` — all paths below are
relative to it.

**Target**: `design/vagent-harmonization-and-missing-features-implementation-plan.md` (1397 lines,
uncommitted) — the P39 delta: Track 1C item 5 (`:241–448`), Track 4C item 5 (`:1057–1081`), §7.1
test row (`:1280`), §8 register rows P37/P39 (`:1317`, `:1319`), §9 additions (`:1365–1397`).

**Cross-checked against**: `design/vagent-agent-language.md` (V11 `:256–261`, §5.9 `:733–753`, §8.7
`:1474–1486`, §10.5 `:2007–2024`, §13 `:3371–3420`, §15 `:3454–3496`), and live source:
`apps/common/xanadu/vagent/{checker,compiler,decls,executor,fragment,meta,p16,lineage}.cpp`,
`apps/common/xanadu/vortex/{vortex_stdlib,vortex_core,vortex_vm,mesh_value,publication}.cpp`,
`apps/common/xanadu/{relocation_marks.hpp,foreign_op_handle.hpp}`,
`apps/common/xanadu/zigzag/{arena_manifold.hpp,arena_manifold.cpp,manifold.hpp}`,
`design/vagent-metacircular-missing-features.md` (`:784–808`, `:997–1012`, `:1081–1090`). Baseline:
`r9-ergo.md`, `r9-disposition.md`.

Tally: r9 findings — 1 MAJOR + 5 MINOR, **all FIXED**. New this round: 0 BLOCKING, 0 MAJOR, 2 MINOR.

______________________________________________________________________

## 1. R9 re-verification — per-finding status

### MAJOR-1 (store/read contract) — FIXED

The new "Store/read contract (P39)" bullet (`:353–368`) closes both halves of the r9 gap:

- **(a) `map[k]` vs `map.get(k)?` cannot diverge — now pinned.** The contract names every read path
  in one clause: "fetched handles (`map[k]`, `map.get(k)?`, `for (k,v)` bindings) alias the stored
  structure until the slot is overwritten — a later `m[k] :=` detaches prior aliases for that slot
  only" (`:355–357`), and then pins the handle shape explicitly: "`map.get`'s `Opt<V>`
  materialization yields the *structure root* for cell-backed `V` — the same handle `map[k]` yields
  — not a ref-box payload, so `map[k]` and `map.get(k)?` cannot diverge" (`:366–368`). This is
  exactly the fix r9 asked for — the yielded `V` is named, not left to the Track-3B materialization
  rule (`:775–781`) to guess at. Composition check: Track 3B's snapshot semantics (fresh `Some`
  term, copy/re-`refCell` per the fan-in precondition, `:778–781`) and P39's structure-root yield
  are consistent — `m[k] := v2` rewrites the slot's index payload, never the old structure, so
  `opt?` still reads the old root; snapshot isolation survives the switch to reference semantics.
  `for (k,v)` bindings are named in the same clause, and `keys()`/ `let v := m[k]` appear in the
  promote-staleness caveat (`:363–365`).
- **(b) V11 amendment scheduled — mostly; one enumeration gap → new MINOR-1.** The contract bullet
  cites the full V11 surface ("`agent-language.md:256–261`, `:1483–1484`, cost `:3476`", `:357–358`)
  and the doc-sync deliverable carries "the store/read contract (reference semantics
  - the V11/§8.7/§5.9 exception-list amendment)" (`:1074`). Verified the cited sites: V11 `:256–261`
    ("Storing a value copies its cells"), §8.7 `:1483–1484` ("copied when stored — except `Cell`"),
    §5.9 `:733–753` (values table), §10.5 `:2007–2024` (`std:map`). **However** two other
    V11-attributed sites are not named in the doc-sync list — see §3 MINOR-1.
- **(c) §9 entry honest.** "Refused: Copy-on-store for cell-backed map values" (`:1381–1390`) names
  the V11 collision *and* the observable consequence ("`m[k] := v; v[i] := x` mutates the stored
  value through the alias") in Risk, then records the accepted alternative with its rationale:
  "reference semantics is the `Cell` contract extended to every cell-index-channel type…
  Copy-on-store was rejected: it needs a deep manifold clone (new mechanism, O(size) per store) for
  no gain the marks design doesn't already give — the stored structure promotes once and aliases
  share it" (`:1386–1390`). Honest and complete — this is the accepted-alternative record r9 asked
  for.
- **(d) Communicable.** The two rules now sit at the right altitudes: "scalar payloads store plain;
  cell-index payloads store marked" (`:351–352`) is the *encoding* rule (marks are lowering-only,
  invisible — `import std:map` rejected, `:276–278`); the store/read contract is the *semantic* rule
  users actually experience. The doc-sync carries the contract, not the bitmask, to §10.5
  (`:1071–1077`). A user reading the synced spec gets: compound `V` stores by reference, handles
  alias until slot overwrite, `==` is index identity with a promote caveat. Coherent.

### MINOR-1 (marks-bit parenthetical / type-name universals) — FIXED

The false universal is gone everywhere. Track 4C item 5 now reads "bit set iff the lowering yields a
cell index (per P39's channel rule — **not a type-name test**), clear for scalar-payload types"
(`:1059–1061`). The determined cases are enumerated where the channel is defined (`:292–297`):
`()`/`Unit` empty-string payload (`compiler.cpp:1653–1654`, binding check `:381–383` — verified:
`Scalar::Unit` requires `std::string` empty), `Duration`/`Time` scalar (`executor.cpp:706–708`
`refTypedResult` — verified: both named in the scalar exclusion list), cell-index channel for `Cell`
ref-boxes/`CellList`/`Record`/`code"…"`; `Opt`'s value-dependence spelled out (`:297–301`, matching
`storeVarRef`'s `none`→scalar-0 route at `executor.cpp:667–669`); `MicroVersion` left channel-open
(`:402–403`). Register rows: P37 (`:1317`) and P39 (`:1319`) both say "per the emit channel"; grep
confirms no "Scalar discriminator" or type-name enumeration survives.

### MINOR-2 (deferred boundary) — FIXED

- The contradiction is resolved verbatim as recommended: "The deep-marks rule rejects nothing by
  itself; admission is governed by the deferred list — `Map<Str, Agent>`-style annotations fail at
  `Map<K,V>` formation **with a diagnostic naming the deferred category**, enforced at *both*
  formation sites: `validateType`'s `Map` arm (`checker.cpp:761–772`) and literal inference
  (`checker.cpp:2519–2528`…)" (`:342–347`). Both cites verified: `validateType`'s arity chain +
  argument recursion at `:761–772`; the literal-inference K allow-list at `:2519–2528` still carries
  the `CellRef` (`:2522`) and `MicroVersion` (`:2523`) leaks the plan flags for removal. (Note:
  literal inference currently validates `keyType` only — `valType` flows unchecked into
  `Type{"Map"}` at `:2529` — so the deferred-`V` check there is wholly new code; the plan's "both
  formation sites" phrasing covers it.)
- `Event` disambiguation landed: "The deferred `Event` is the builtin supertype
  (`agent-language.md:1477`) — user-declared event *types* remain admitted data" (`:399–401`).
  Verified `:1477` lists `Event` beside the scalar-id handle types while `:1480`'s "declared events
  and records" are the user kind — same surface word, two categories, now distinguished.
- `Result` value-position rule named: "`Result<T,E>` where it is return-type-only — the checker
  keeps `Result` out of value position once Track 4C item 6 admits the type name" (`:401–402`).
  Verified `Result` has zero presence in `checker.cpp` today — it exists only in stdlib signatures
  (`agent-language.md:1124`,`:1961–1962`,`:1997`), so "return-type-only" is accurate and the
  exclusion is genuinely new work item 6 must carry. The rule is stated; the enforcement site is not
  named — acceptable thinness since the whole admission is item-6 scope, but see observations.

### MINOR-3 (identity semantics scheduling) — FIXED

Doc-sync now schedules "identity semantics (`==` is root-index identity; copied-out handles go stale
across `promote`)" (`:1074–1075`), and the contract bullet itself carries the promote-staleness
mechanism (`:362–365`: a copied-out handle "is a plain int64 index that goes stale while the stored
slot restates: `v == m[k]` can flip false across a promote boundary for the same logical value").
The optional `Opt<Opt<T>>` unwrap-ceremony garnish from r9 was not carried — it was framed as "worth
half a sentence," not required; noted, non-blocking.

### MINOR-4 (domain sentence) — FIXED

"`V` admits every type `validateType` accepts (`checker.cpp:754–757` + `List`/`Opt`/`Map` + user
`Record`/`Event` decls) **plus inferred-only `Tuple`/`Bottom`** (`checker.cpp:2494`,`:3383` —
`Map<Str, Tuple>` is only ever inferred via literals, never annotated), minus deferred categories
below" (`:281–284`). Both cites verified: `:2494` mints `Type{"Tuple"}` from tuple literals; `:3383`
mints it for multi-param goal-pattern targets — `Tuple` is unreachable by annotation since it is
absent from the `validateType` scalars set (`:754–757`). `Bottom` is likewise inference-only. The
channel-undetermined types r9 asked to keep visible are enumerated immediately downstream in the
emit-channel paragraph (`:292–297`, `:402–403`).

### MINOR-5 (doc-sync completeness) — FIXED

- Session-scope rebuild aliasing: doc-sync carries "the `Map<Cell,V>` session-scope note (a rebuild
  yields a *new* map value — aliases of the stale-shaped map keep the stale shape)" (`:1076–1077`);
  Track 1C's body carries the recursive per-instance scope (`:434–435`).
- Storability ≠ admission: "the full-range `V` rule (admission ≠ immediate storability —
  `Map<Str, List<Int>>` type-checks at formation but stores refuse until the pending lowerings
  land)" (`:1072–1073`).
- `missing-features.md:1088` **verified fixed in place**: now reads "Initial release supports `Str`,
  `Int`, `Bool`, and `Cell`; composite key hashing deferred" — the canonical `K` set.
- `missing-features.md` §8.4's missing `K`/`V` domain is scheduled: "§12 row 4's stale `K` set and
  §8.4's missing `K`/`V` domain are synced in the same pass (§12 row 4 fixed in this amendment)"
  (`:1078–1079`) — §8.4 (`:784–808`) confirmed still domain-free, correctly deferred to the doc-sync
  pass.

## 2. New-since-r9 delta — ergo review

- **Consumer-coverage bullet (`:369–396`)** — reads as mechanism, correctly so; the user-visible
  consequence (checkpointed cell-backed `V` would silently drop referents) is stated plainly at
  `:380–381`. Every cite spot-verified: `publishValueImpl`'s `promote` at `mesh_value.cpp:169–170`
  with `extraRoots` defaulting empty (`arena_manifold.hpp:956–958`); `sealLocalSpool` follows at
  `mesh_value.cpp:230` with no restatement; P16's `markedCells` (`p16.cpp:156–196`) walks
  `+d.refs`→`+d.ref` chains only (`:182–191`) — blind to `+d.values`-hung payload marks as claimed;
  `regenesisCycle`'s divergent harvest verified at `lineage.cpp:441–467` — `!isEphemeral(slot)` skip
  at `:457`, `d.ref`/`d.refFor` recipe exclusion at `:454–462`, ephemeral-target gate for `durable`
  at `:466`; `commitStateSide` grants `Clears` never `Values` (`arena_manifold.hpp:278–281`; flag
  defs `:235–239` — plan cites `:238`, the `Values` flag line, mildly indirect but accurate);
  `harvestRelocationTargets` is target-keyed with no recipe filter (`relocation_marks.hpp:106–114`);
  `restateRefSlots`' marked-slot tail (`lineage.cpp:184–186`) has no slot-ephemerality check and
  early-returns without vagent dims (`:149–152`). The unified harvest spec — "target-keyed,
  slot-ephemerality-agnostic, recipe-filtered" (`:392–394`) — drops exactly the `:457` check while
  keeping the recipe exclusion; internally coherent.
- **`isEphemeral` mint-gate locus (`:443–448`)** — verified the load-bearing cite:
  `exportImageToStore` refuses marked slots whose target fails `isEphemeral`/`isProxy`
  (`vortex_stdlib.cpp:6696–6700`), so unconditional marking would break export — the gate is
  necessary, not decorative. "The `marks` operand *licenses* marking but cannot see runtime
  ephemerality… each mint site decodes the payload to a `CellRef` and gates on `isEphemeral`"
  (`:445–448`) is the right split: bit = static emit channel, mark = bit ∧ ephemeral referent.
  User-invisible (persistent referents store "the same int64 payload unmarked" — reads identically).
  The `storeVar`/`storeVarRef` precedent implements both halves (`executor.cpp:625–691`: scalar
  store + stale-mark unlink `:635–639`, `linked()` guard `:677–680`, `none`→scalar route
  `:667–669`).
- **`mapSet` insert arms (`:329–334`)** — all four payload sites verified in `vortex_stdlib.cpp`:
  update path `writeValue` (`:3742–3744`) + fresh-link `valueCell` arm (`:3745–3748`); three insert
  arms root-empty (`:3726–3727`), left-descent (`:3766–3767`), right-descent (`:3797–3798`). The
  `linked()`-guard idiom cite (`executor.cpp:678–680`) and the non-idempotence claim
  (`markCellRelocation` mints a fresh `"cell"` marker per call, `relocation_marks.hpp:66–77`; `link`
  displaces, `arena_manifold.cpp:1405–1435`) verified.
- **Enforcement sites + mint consolidation + `constexpr` (`:342–351`)** — verified: `metaVerbNameOf`
  matches `ExprKind::Field` callees by bare name with no qualifier check (`decls.cpp:313–323`), so
  the zigzag-before-meta ordering claim holds; mint precedents exist at `storeVarRef`
  (`executor.cpp:677–680`) and the emission-ref record (`fragment.cpp:98–99` — hand-rolled
  `makeCell("cell")` link confirmed); `constexpr` home `foreign_op_handle.hpp:24–25` holds
  `cellRelocationDimension`/`cellRelocationMarker`.
- **Write-path channel-blind note (`:318–320`)** — verified: `VortexCore`'s payload API
  (`writeValue`/`newCell`/`splice`/`insert`/`append`, `vortex_core.cpp:200–305`) takes `CellValue`
  with no marks parameter — marks genuinely must be applied at the writing call site. Honest
  scoping.
- **"Deferred (Phase-1)" §9 retitle (`:1391`)** — present and self-labeled; the §9 header remains
  "Refused Alternatives & Risk Mitigations" (`:1329`), so a deferred item sits under a
  refused-alternatives heading. The bold title disambiguates and the Mitigation text is honest
  ("checker admits them only after a residency review"); acceptable — a section retitle would be
  writer-lane polish, not an ergo defect.
- **Track titles** — Track 1C carries `(P37, P39)` (`:214`), Track 4C carries `(P31, P37, P39)`
  (`:1024`). §8 header reads "P26–P39" (`:1300`).

## 3. New findings

### MINOR-1 (new) — Doc-sync enumeration misses two V11-attributed sites: §13's refused row and §15's cost bullet

The contract bullet itself cites the cost note — "(`agent-language.md:256–261`, `:1483–1484`, cost
`:3476`)" (`:357–358`) — but the doc-sync deliverable names only "the V11/§8.7/§5.9 exception-list
amendment" (`:1074`). Two sites that assert the copy/reference-refusal semantics P39 now excepts are
not in the list:

- `agent-language.md:3390` (§13 Refused alternatives): "**Sharing values by reference** | a second
  binding of a cell evicts the first; identities are names, values are copied (V11)" — post-sync
  this row still refuses exactly what `Map<_, cell-backed V>` now does, with no pointer to the §10.5
  exception. §13 is where a reader checks "is X allowed."
- `agent-language.md:3476` (§15 Breakages and costs): "**Copy on store** (V11): O(size) per stored
  list or map" — under the accepted design `m[k] := [big]` stores an index (O(1) + mark), not a
  clone; the bullet overstates the cost for precisely the path P39 creates.

The document's own standard is explicit enumeration — the same doc-sync clause lists six
proposal-enumeration sites by line number (`:1080–1081`). **Fix:** extend the doc-sync clause to
name §13's "Sharing values by reference" row and §15's "Copy on store" bullet (or "all
V11-attributed statements"), each gaining the cell-index-channel map-slot exception note.

### MINOR-2 (new) — §7.1 test row has no criterion for the store/read contract's observable semantics

The P37/P39 row (`:1280`) pins mechanism — AVL descent, `refCell` marks via the bitmask,
session-scoped `Cell` keys, "scalar payloads plain, cell-backed values… stored as marked cell
indices that self-heal via restatement" — but nothing pins the *contract* that was the round's
MAJOR: reference aliasing (`m[k] := v; v[i] := x` ⇒ `m[k][i]` reflects `x`), `==` root-index
identity, or promote-staleness of copied-out handles (`let v := m[k]` across `promote`). A
copy-on-store implementation would pass every listed criterion while violating the accepted
semantics — the exact "either is defensible; unspecified is not" failure mode, moved to the
acceptance layer. **Fix:** add one clause to the row's pass criteria naming the contract behaviors
(alias-mutation visibility, `==` identity, promote-staleness).

## 4. Observations (non-findings)

- Plan `:1319` (P39 register row) is 2085 chars; the read tool truncates lines at 2000, so the final
  ~85 chars (cost-cell completion + last column) could not be inspected. Everything visible
  verifies; the companion doc's mirrored P39 row (`missing-features.md:1012`) is fully legible and
  consistent.
- `publication.cpp:689` is `sealCompound`'s internal `sealLocalSpool` call; `publishValueImpl`'s own
  call site is `mesh_value.cpp:230`. The plan's "(publication.cpp:586,:689)" cites the callee
  definition plus a different caller — substance (promote → seal, no restatement) verified true;
  trivial cite imprecision.
- "detaches prior aliases for that slot only" (`:356`) is understandable but compressed — aliases
  keep the *old* structure, which persists until checkpoint; the promote-staleness caveat
  (`:363–365`) covers the cross-promote case. Reads fine in context.
- `Result`'s value-position exclusion (`:401–402`) names the rule but no enforcement site; Track 4C
  item 6 (`:1091–1092`) admits `Result<T,E>` to `validateType` without restating the exclusion. One
  clause in item 6 ("`Result` admitted for signature returns only; value-position use rejects")
  would close it — optional, since the deferred bullet states the contract.

## 5. Verdict

The r9 MAJOR is genuinely resolved, not papered over: the store/read contract specifies reference
semantics, names every read path's handle shape, schedules the V11/§8.7/§5.9/§10.5 amendment,
records the rejected copy-on-store alternative with its cost rationale in §9, and the communicated
rule pair (encoding vs semantics) reads coherently. All five MINORs are fixed with verified
citations — I spot-checked every load-bearing cite in the delta against live source
(`checker.cpp:754–773`/`:2494`/`:2519–2528`/`:3383`, `vortex_stdlib.cpp:3074–3091`/`:3624–3641`/
`:3696–3809`/`:5840`/`:6696–6713`/`:7243–7248`/`:7267–7300`/`:7438–7449`, `executor.cpp:625–709`,
`compiler.cpp:34–57`/`:375–389`/`:836–843`/`:1250–1252`/`:1653–1654`/`:1923–1925`,
`arena_manifold.{hpp:235–289,956–958,cpp:1844–1866}`, `manifold.hpp:154–158`,
`relocation_marks.hpp:66–114`, `foreign_op_handle.hpp:24–25`, `lineage.cpp:140–194`/`:435–484`,
`mesh_value.cpp:155–247`, `publication.cpp:586–690`, `p16.cpp:150–196`, `meta.cpp:3028–3044`,
`decls.cpp:313–360`, `vortex_vm.cpp:880–927`, `vortex_core.cpp:200–305`,
`missing-features.md:784–808`/`:1012`/`:1088`, `agent-language.md:256–261`/`:733–753`/
`:1474–1486`/`:2007–2024`/`:3371–3420`/`:3454–3496`). The two new MINORs are precision pins — one
doc-sync enumeration clause, one test-matrix clause — neither touches the design. Per the round
convention (zigzag CONVERGED with MINORs outstanding), MINORs do not block.

VERDICT: CONVERGED
