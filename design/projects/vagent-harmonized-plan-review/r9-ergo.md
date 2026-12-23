# Round 9 critique: PL Design & Ergonomics Expert — P39 Full-Range `Map<K,V>` Values

**Repo root**: `/data/git/gleditor-restore/.worktrees/metacircular-compiler` — all paths below are
relative to it.

**Target**: `design/vagent-harmonization-and-missing-features-implementation-plan.md` — the P39
"Full-Range Map Values" delta: Track 1C item 5 (`:256–356`), Track 4C item 5 (`:965–979`), the
§7.1 test row (`:1178`), the §8 register rows P37/P39 (`:1215`, `:1217`), and §9 refused
alternatives (`:1263–1283`).

**Cross-checked against**: `design/vagent-agent-language.md` (V11 `:256–261`, §5.9 `:733–753`,
§8.7 `:1474–1486`, §10.5 `:2007–2024`, cost note `:3476`),
`design/vagent-metacircular-missing-features.md` (§8 `:705–834`, §10 P39 row `:1012`, §11.2
`:1027–1034`, §12 row 4 `:1088`), `design/vagent-language-harmonization.md`, and live source:
`apps/common/xanadu/vagent/{checker,compiler,decls}.cpp`, `marshal.hpp`,
`apps/common/xanadu/vortex/{vortex_stdlib,vortex_core}.hpp/.cpp`,
`apps/common/xanadu/zigzag/arena_manifold.cpp`. Baseline: `r8-ergo.md`, `r8-disposition.md`.

Tally: 0 BLOCKING, 1 MAJOR, 5 MINOR.

______________________________________________________________________

## 1. What checks out (key questions answered)

- **"V = everything" is communicable, and the deferred boundary is principled.** "Every
  `validateType` type minus agent-handle/`Result` categories" (:280–281) maps to a clean mental
  line — *data vs live handles* — consistent with V12 ("no state cell links into the program",
  `agent-language.md:263–269`) and the §11.2 refusal of cross-arena handle transmission
  (`missing-features.md:1027–1034`). Agent/Space/Intention/Timer/Event are scalar *names/ids*
  (`agent-language.md:1476–1477`), not data; deferring them pending a residency review is the
  right call and is honestly disclosed in §9 (:1279–1283). The admit-then-fail pattern for
  compound V (`List`/`Opt`/`Tuple` admitted checker-side, storage gated on pending lowerings,
  :318–321) fails at *compile* time through the existing `default:` refusals
  (`compiler.cpp:1250–1252`, `:1923–1925`) — disclosed, not silent.
- **The emit channel does not leak into user-visible semantics.** The communicated rule —
  "scalar payloads store plain; cell-index payloads store marked" (:312) — stays at the
  behavioral altitude of r8's Cell-only version: it describes what `promote` does to your data,
  not an obligation. `marks` remains lowering-only and invisible (`std:map` is not importable,
  :275–277, :971–973); `markCellRelocation`/`refCell` idempotence is correctly noted
  (:309–310); there is no user-facing `marks = 0` edge because no user-facing `std:map.set`
  signature exists.
- **Mechanism verifies where cited.** `scalarType` covers only the seven mapped cases and returns
  `nullopt` for the rest (`compiler.cpp:34–57`); the promote BFS iterates `dimensionsOf` pos+neg
  across *all* dims (`arena_manifold.cpp:1844–1866`, discover calls `:1862–1864`), so
  link-encoded interiors (`+d.step` ranks, `+d.name` fields, inner-map `d.left`/`d.right`/
  `d.values`) do promote wholesale with edges remapped — "recursion is automatic" (:293–298)
  holds for the *storage* side. `cells_->unit` exists (`compiler.cpp:1643` et al.).
- **K/V asymmetry is justified and mostly communicated.** BST keys need a total order
  (`compareCellValues`, `vortex_stdlib.cpp:105–110` per plan :335); values need none. The plan
  states the asymmetry explicitly — keys session-scoped (:341–344), values self-heal
  (:346–349) — with the ordering-inversion mechanism explained (:334–340). Composite keys stay
  deferred per `missing-features.md:1088`.
- **Family consistency favors full-range V.** VLace's `Map k v` is fully polymorphic
  (`vlace-functional-language.md:888–890`); VQL sprout values are unrestricted
  (`vql-query-language.md:984–986`). Restricting V would make VAgent the *least* general map in
  the family. `Opt<Opt<V>>` from `map.get` on `Opt`-valued maps is standard nesting (VLace's
  `lookup : k -> Map k v -> Option v` has the same shape).

## 2. Findings

### MAJOR-1 — Compound-V contract unspecified: copy-vs-reference, read-path shape, V11 clash

P39 specifies the *encoding* (scalar `CellValue` vs marked cell index) but never the *contract* —
what a stored or fetched compound value *is* to the user. Three gaps, one finding:

- **Store side — reference semantics by construction, against V11.** "Cell-backed `V` emits the
  value's cell index as the payload" (:970–971) and "the value slot stores the value's canonical
  payload … a **cell index**" (:282–285) store the value's *own* root index; `mapSet` writes that
  `CellValue` payload in place (`writeValue` update arm and fresh-link `valueCell` arm,
  `vortex_stdlib.cpp:3742–3751`; `#MAP_SET` takes `(root,key,val)` CellValues, `:3074–3082`).
  No copy step exists or is specified anywhere — and the P39 cost column claims only "0 extra
  dims" (:1217), silent on the O(size) a copy would cost. But V11 rules "**Values are copied;
  identities are names.** … Storing a value copies its cells" (`agent-language.md:256–261`),
  §8.7 repeats "Values are copied when stored (V11) — except `Cell`" (`:1483–1484`), and the
  cost note prices "Copy on store (V11): O(size) per stored list or map" (`:3476`). P39
  silently creates a *second* not-copied class — every cell-backed V in a map slot — without
  amending V11, §8.7, §5.9, or recording the accepted alternative in §9 (which documents the
  `==` half of the contract at :1273–1278 but not the mutation half). Observable: `let v :=
  [1,2]; m["k"] := v; v[1] := 9` makes `m["k"][1]` read 9 under reference vs 1 under V11 copy —
  and because the structure is shared, the "stored" value is mutable through *any* alias,
  including ones held across `promote` (the graph promotes once, sharing preserved).
- **Read side — `map[k]` and `map.get(k)` may yield differently-shaped handles.** Assertive
  `map[k]` yields the payload index = the structure root (correct shape, aliases the stored
  structure). `map.get(k)` materializes `Opt<V>` under the Track-3B rule (:683–689) — "copies
  scalar values and re-``refCell``s cell values" — written for scalar/`Cell` V. Applied
  uniformly to `List`/`Record`/`Map`/`Tuple` V it mints a *ref-box-shaped* Some child (a scalar
  cell holding the index), not the structure root; whether unwrap then dereferences the payload
  or the two read paths hand the user different handle shapes is unspecified. `for (k,v) in
  map` (:721–722, `missing-features.md:807–808`) has the same open question.
- **Why MAJOR, not MINOR:** both readings are implementable from the text today, they produce
  observably different mutation semantics, and the reference reading collides with a
  foundational documented ruling (V11) that the plan never acknowledges. This is exactly the
  "either is defensible; unspecified is not" class — except here one reading also requires a
  spec amendment the plan doesn't schedule.

  **Fix:** one clause each. (a) Store contract — recommend reference (it matches "emits the
  value's cell index", the marks design, and the 0-extra-dims cost): state that map slots of
  cell-backed type store by root index, that fetched handles alias the stored structure until
  the slot is overwritten (`m[k] :=` detaches prior aliases for that slot only), and amend
  V11/§8.7/§5.9's exception list plus a §9 accepted-alternative entry. (b) Materialized handle
  shape for cell-backed V on `map.get`/iteration — name what the `Some` child and `v` in
  `for (k,v)` actually are (structure root vs ref-box payload) so `map[k]` and `map.get(k)?`
  cannot diverge silently.

### MINOR-1 — The marks-bit parenthetical asserts a type-name universal the plan itself falsifies

Track 4C item 5 (:967–969): "bit set iff the lowering yields a cell index (**every admitted type
outside `Int`/`Float`/`Str`/`Bool`**, per P39's channel rule)". The parenthetical passes off a
type-name enumeration as equivalent to the channel rule, but the plan's own clauses break the
equivalence:

- `MicroVersion` "fits either encoding — … scalar-channel encodings store plain" (:316–317) —
  the plan leaves its channel open while the parenthetical closes it at bit-set.
- `Duration`/`Time` are `validateType`-admitted (`checker.cpp:756`) with `scalarType` →
  `nullopt` (`compiler.cpp:45–56`) and *no* emit cases (no `ExprKind::Duration`/`Time` handling
  in `compiler.cpp` at all) — their channel is genuinely undetermined, and their established
  marshaling is magnitude-scalar (`decls.cpp:944` "Duration marshals as its magnitude"), i.e. a
  plausible future *scalar* channel the enumeration would mis-mark.
- :292–293 itself anticipates "a future scalar-channel type stores plain by the same rule" —
  which the parenthetical's "every admitted type outside …" cannot accommodate.

The P39 register row compounds it: "stores scalar `CellValue` or marked cell index **per the
`Scalar` discriminator**" (:1217). `Scalar::Unit`/`Cell`/`CellList` (`compiler.cpp:34–43`) are
scalar-subset members that emit *cell indices*, and non-`Scalar` types emit cell indices too —
`Scalar` membership is not the discriminator; the emit channel is. On the operand whose errors
§9 itself classifies as "silent corruption" (:1263–1267), the gloss should not assert a false
universal in two places plus the register.

**Fix:** keep only the channel rule — "bit set iff the value expression's lowering yields a cell
index" — and enumerate the *determined* cases (`Int`/`Float`/`Str`/`Bool` → plain `CellValue`;
`Cell`/`CellList`/`()`/`Unit`/`Record`/`List`/`Opt`/`Map`/`Tuple`/`Code` → cell index), marking
`Duration`/`Time`/`MicroVersion` channels as determined-by-lowering (Tracks 4C/4E). Same edit in
the P39 register row.

### MINOR-2 — "Not rejected at formation" contradicts the deferred-category contract

:311–312 says "Compound and capability-adjacent types are *not* rejected at formation — deferred
categories are listed below." Read against :280–281 ("`V` admits every type `validateType`
accepts …, **minus deferred categories**") and §9 (:1282, "checker admits them only after a
residency review"), agent handles *are* outside the admitted V domain — they are rejected at
`Map<K,V>` formation/annotation. The sentence is only true if "formation" means the
marks-bitmask step, which is vacuous (the marks rule rejects nothing). **Fix:** "the deep-marks
rule rejects nothing by itself; admission is governed by the deferred list below."

The boundary itself is sound and explainable (data vs live handles — see §1), but two precision
pins: (a) the plan never names the rejection diagnostic for `Map<Str, Agent>`-style annotations;
(b) `Event` needs disambiguation — the deferred `Event` is the builtin supertype
(`agent-language.md:1477`), while user-declared event *types* are admitted (:281 "user
`Record`/`Event` decls") — same surface word, two categories; and `Result`'s "where it is
return-type-only" (:315–316) needs the checker rule that keeps `Result` out of value position
once Track 4C item 6 admits the type name (plan :989–990).

### MINOR-3 — Compound-V identity semantics unscheduled; `==` is promote-unstable for handles

§9 (:1273–1278) refuses structural equality for compound V and mitigates with "**Documented**
identity semantics" — but the Track-4C §10.5 doc-sync list (:977–979) schedules only the `marks`
operand, the `K` domain, the full-range `V` rule, and the session-scope note. Identity semantics
is absent from every deliverable. Add it to the §10.5 sync: `==`/`!=` on cell-backed V is
root-index identity — the `Cell` contract (`agent-language.md:1483–1485`) — *and* the promote
interaction the `Cell` contract already implies but P39 multiplies: a handle copied out before
`promote` (`let v := m[k]`, `keys()`, `for`-iteration bindings) is a plain int64 index
(:272–274) that goes stale while the stored slot restates, so `v == m[k]` can flip false across
a promote boundary for the same logical value — scalar V has no such instability, and users
will hit it precisely because compound V invites `let v := m[k]` caching. Worth half a sentence
alongside: `map.get(k)` on `Map<_, Opt<T>>` yields `Opt<Opt<T>>` — standard nesting, but stacked
on the tripartite lookup it doubles unwrap ceremony.

### MINOR-4 — "Every `validateType` type" misses the inferred-only types the plan admits

`Tuple` is not `validateType`-admissible: `checker.cpp:753–773` admits the scalar names, the
`List`/`Opt`/`Map` arity chain, user `Record`/`Event` decls, and `Code` — `Type{"Tuple"}` arises
only by *inference* (`checker.cpp:2494`, `:3383`), so `Map<Str, Tuple>` can never be written as
an annotation, only inferred via `Map {"a": (1,2)}`. `Bottom` is the same class (:320 "Bottom-
typed field results"). The domain sentence should read "every `validateType` type **plus
inferred-only `Tuple`/`Bottom`**, minus deferred categories" — otherwise a literal reading
rejects the very types :284 and :320 claim admitted. Related: `Duration`, `Time`, `Code`,
`MicroVersion`, `()`/`Unit` are admitted but absent from the cell-backed example list
(:289–290) — covered by "every other admitted type", yet they are exactly the types whose
channel is undetermined (MINOR-1); naming them at the domain sentence keeps the channel question
visible where the domain is defined.

### MINOR-5 — The doc-sync deliverables under-specify the user-facing contract

Three small gaps in what §10.5/companion syncs will carry:

- **Session-scope recursion** (:345–346): "per-map-instance and recursive" describes the
  contract's *scope*, not an automatic recursive rebuild — for nested `Map<Cell,V2>` values the
  user rebuilds each instance manually (fresh root per instance). Worth one clause that a
  rebuild yields a *new* map value: aliases of the stale-shaped map keep the stale shape.
- **`missing-features.md` staleness**: §12 open-question row 4 (:1088) still says keys support
  "`Str`, `Int`, and `Cell`" — predates `Bool` in the canonical `K ∈ {Str,Int,Bool,Cell}`
  (plan :249) and the `CellRef`/`MicroVersion` rejections; §8.4 (:784–808) states no `K`/`V`
  domain at all. No doc-sync deliverable covers either (Track 4C names only agent-language
  §10.5 and missing-features §3.2, :977–979, :1012–1015).
- **§10.5 should state storability = lowering coverage**: `Map<Str, List<Int>>` type-checks at
  formation but `m[k] := [1,2]` refuses until the pending `List` lowering lands (:320–321) —
  the doc should say admission ≠ immediate storability so the phased rollout doesn't read as
  admit-then-fail to a §10.5 reader.

## 3. Verdict

The P39 design is fundamentally sound: the emit-channel discriminator is the right abstraction,
the deferred-category boundary is principled and consistent with the handle-isolation rulings,
deep-marks generalizes the r8-verified mechanism correctly, and full-range V aligns with the
sibling languages' collection types. The MAJOR is a contract gap, not a mechanism gap — the plan
must say whether compound V stores by reference or copy (with the V11 amendment that reference
requires) and what handle shape read paths yield; the five MINORs are precision pins on the
marks gloss, the deferred-boundary wording, identity-semantics scheduling, the domain sentence,
and doc-sync completeness. One MAJOR blocks certification.

VERDICT: NOT CONVERGED
