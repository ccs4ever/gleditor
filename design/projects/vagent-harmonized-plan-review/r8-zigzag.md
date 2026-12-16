# Round 8 critique: Xanadu / ZigZag Purist (surface-harmonization verification)

**Review Target**: `design/vagent-harmonization-and-missing-features-implementation-plan.md`
(Track 1C item 5 `:243–316`, Track 4C items 3/5/6 `:915–955`, Track 4D `:971–988`,
§7.1 `:1116`, §8 P37 `:1153`)\
**Companion specs**: `design/vagent-agent-language.md` (§10.4 `:1988–2005`, spawn-image/prose
sites), `design/vagent-metacircular-missing-features.md` (§3.2 zigzag sig surfaces `:219–253`)\
**Paths**: all paths repo-root-relative; code citations verified against the worktree at
`0a9369ff` (`vortex_stdlib.cpp:99–139, 3060–3111, 3677–3856, 3926–3930, 5840, 6690–6710,
6840–6860, 7225–7300, 7429–7497`; `vortex_stdlib.hpp:345–353, 369–398, 612–627`;
`vortex_core.hpp:30, 193–195, 284`; `vortex_core.cpp:201–240, 322–339`;
`relocation_marks.hpp:43–114`; `lineage.cpp:129–188, 240–357`; `lineage.hpp:46–62`;
`checker.cpp:740–773, 1042–1098, 2496–2530, 3468–3483`; `dim_vector.hpp:21–23`;
`manifold.hpp:154–157`; `arena_manifold.cpp:1400–1435, 1800–1830`;
`foreign_op_handle.cpp:98–117`; `agent-language.md:745, 1477–1484, 1499–1512, 1988–2025`;
`missing-features.md:191–197, 219–253`).\
**Tally**: 0 BLOCKING, 0 MAJOR, 5 MINOR (all new).

______________________________________________________________________

## 1. Mechanism Verification (Passed Checks)

- **(a) Marks-bitmask is mechanically sound — both slot kinds are markable.** `mapSet`
  (`vortex_stdlib.cpp:3707–3815`) creates key cells at three sites (`:3716–3725` empty-map,
  `:3756–3765` left-insert, `:3787–3796` right-insert) via the `std::visit` →
  `makeCell`/`makeScalarCell` fork, and value cells at four `valueCell(val)` sites
  (`:3727, :3747, :3767, :3798`) plus the match-path `writeValue` (`:3744`). The mark is just a
  `+d.mesh.relocation → "cell"` link on the slot (`markCellRelocation`,
  `relocation_marks.hpp:68–77`) — orthogonal to which dim the slot hangs from, so key slots
  (`mapRoot` grab/step/left/right/values) and value slots (`keyCell +d.values`) take identical
  marks. `refCell` (`:80–86`) is already used inside this TU (`:4296, :4307, :4864, :4866`)
  and `relocation_marks.hpp` is already included (`:24`). The match-path `writeValue` keeps the
  existing mark link (links and payloads are independent; `writeValue` touches only
  `setValueBits`/`setContent`, `vortex_core.cpp:201–240`), so re-`set` on a `V=Cell` map stays
  marked. `valueCell`'s other callers (`createList :3610`, `pushBack :3630`,
  `pushFront :3635`, `map`/`filter :3484/:3533`) are untouched if the marks awareness lives in
  `mapSet` or a defaulted parameter — `mapSet`'s decls (`vortex_stdlib.hpp:373–375`) admit a
  defaulted 4th arg without breaking the `string_view`/`char*` overloads.
- **(b) `V=Cell` self-heal claim is exact.** `compareCellValues` runs only on key cells during
  `d.left`/`d.right` descent (`mapKeyCell :3689`, `mapSet :3740`); value cells are reached solely
  via `hop(d.values)` in `mapGet` (`:3825–3828`) and are never ordering inputs. The restatement
  tail — `restateRefSlots`'s `for (const auto slot : markedRelocationSlots(arena)) restate(slot)`
  (`lineage.cpp:186`) — is dimension-agnostic: it decodes `relocationTarget` (`Int64` payload →
  `CellRef`, `relocation_marks.hpp:45–64`), maps through the promote twin table, and rewrites the
  fold slot's payload via `lineage.setValue` (`:153–167`). Value slots marked by bit 1 are swept
  by the identical pass as key slots — no ordering dependency exists to violate. `render`
  (`vortex_core.cpp:322–339`) reads `valueKindOf`/`asInt64` payload only; the mark link is
  invisible to reads, matching "integer shape alone does not declare a reference" (`:43–44`).
- **(c) `std:map:set` 4th-operand threading is trivial.** `#MAP_SET` dispatch
  (`vortex_stdlib.cpp:3074–3082`) reads `args[0..2]`; `args[3]` with an `args.size() > 3`
  default threads `marks: Int` exactly like `key`/`val`. `buildMapModule`'s `set` binding
  (`:7438–7452`) gains a fourth `bindInput`/`inputParams` entry; `mapSet`'s C++ signature gains a
  defaulted parameter. `routineBindings_`-driven host dispatch needs no new opcode — `#MAP_SET`
  is already `OpcodeKind::Nop` dispatched inside `VortexStdLib::call`.
- **(d) No new hazard from `V=Cell` admission.** The scalar-`V` restriction existed only because
  `CellValue` (`vortex_core.hpp:30` — `variant<string,double,int64_t,bool>`, verified) cannot
  carry a `Cell`; the int64-channel + mark solves precisely the staleness it avoided: referents
  are ephemeral-only (`isEphemeral`, `manifold.hpp:154–157`), harvested into `extraRoots`
  (`harvestRelocationTargets :106–114` — covers value slots identically since
  `markedRelocationSlots :89–103` scans all cells for the mark), promoted, and restated in
  place. `keys()` walks `rankAfter(mapRoot, d.step)` (`:3849–3854`) — value slots are never on
  the step rank (they hang off `keyCell +d.values` and the mark dim only), so iteration cannot
  observe them. `map.get(k)` → `Opt<V>` materialization is unaffected (the plan's Track 3B
  fan-in clause already specifies re-`refCell`ing cell values, `:646–649`). `link` displacement
  (`arena_manifold.cpp:1405–1435`) keeps direct-link values rejected as stated. Persistent
  referents skip marking (`isEphemeral` gate, plan `:313–316`), which also keeps
  `exportImageToStore`'s non-ephemeral-target refusal (`:6696–6700`) satisfied; that same
  validator already harvests+restates *all* marked slots for whole-arena export (`:6694–6704`,
  `:6846–6857`), so `V=Cell` marks ride a proven path.
- **(e) Surface harmonization landed as directed.** `agent-language.md` §10.4 now reads
  `make_cell/text_of/set_text/set_value/resolve_dim → Cell`, `promote(root: Cell,
  budget: Opt<Int>) → Result<MicroVersion, ZigzagError>` (`:1992–1998`); `Cell` is already the
  documented ref-box surface type (`:745` "a scalar cell whose `Int` content names a live arena
  cell", `:1483–1484`). All remaining `CellRef` mentions in the vagent docs are C++-internal
  (`std::optional<CellRef>` `agent-language.md:3499`; `Opt<CellRef>` impl-table column
  `missing-features.md:191–197`; `std::vector/set<CellRef>` in implementation docs) — correctly
  preserved. `spawn image(root: Cell | MicroVersion)` is consistent across the summary table
  (`:109`), V21 (`:338`), and the performative tables (`:1093`, `:1457`, `:1838`); the stale
  `grant` parameter is explicitly deferred to P29 by the plan's doc-sync note.
- **Checker cites verify.** Literal formation admits exactly `{Str, Int, Cell, CellRef,
  MicroVersion, Bool}` (`checker.cpp:2520–2526`) — `Cell` keys already admitted, `CellRef` string
  dead (absent from `validateType` scalars `:754–757`), `MicroVersion` order-inversion rationale
  sound. `validateType` (`:753–773`) whitelists `Cell` and gives `Map` arity 2; the plan correctly
  names K/V canonical-set enforcement at both literal formation and annotations. Import allowlist
  admits only `std:agent`/`std:goal`/`std:meta` (`:3474–3476`); hypertime's
  `!qualifier || qualifier == alias` admission (`:1049–1051`) is the shape the zigzag
  qualifier-only rows must *not* copy for `make_cell` — the plan pins this correctly.
- **`zzPromote` residual description is accurate.** `extraRoots` = `d.dims` + root's single
  relocation POS target + `shadowOrder()` (`:7272–7285`), `promoted` twin map discarded,
  `repointCurrentVersion` at `:7298` before any restate — all as the plan states; the
  `harvestRelocationTargets` replacement and dims-agnostic sweep ordering are the right fixes.

______________________________________________________________________

## 2. New Findings

### MINOR-1 — (`missing-features.md:229–231, 242, 245, 250, 253`) §3.2 zigzag signature
surfaces keep three non-`Cell`/non-canonical return types the `CellRef`→`Cell` sweep did not
reconcile

The classDiagram and prose now say `Cell` for parameters, but: `resolve_dim` still returns
`Result~DimRef, ZigzagError~` (`:231`, `:250`) — `DimRef` *is* a cell-reference surface name
(`DimRef = CellRef = uint32_t`, `dim_vector.hpp:21–22`; dims are manifold cells) and §10.4's
canonical signature says `Cell`; `promote` still returns `Result<Str, ZigzagError>` (`:253`)
vs §10.4/plan `Result<MicroVersion, ZigzagError>`; `set_text`/`set_value` return
`Result<Cell, ZigzagError>` (`:229–230`, `:242`, `:245`) vs §10.4's `()`. The return-type
divergences pre-date this change, but they sit inside the very signatures the directive amended,
and `DimRef` is the one surviving cell-ref-flavored surface name — exactly what the harmonization
exists to eliminate (`DimRef` is not even a valid surface type name: absent from the
`validateType` scalars, `checker.cpp:754–757`). **Fix**: amend §3.2's `resolve_dim` →
`Result<Cell,…>`, `promote` → `Result<MicroVersion,…>`, `set_text`/`set_value` → `()` in place,
matching §10.4.

### MINOR-2 — (`agent-language.md:2013–2017`, `:2024`; plan `:269–272`, `:924–928`) §10.5
`std:map` surface spec predates the marks operand and the K/V domain

§10.5 still shows `set(map: Map<K,V>, key: K, val: V): Map<K,V>` — three args, no `marks`
operand, no `K ∈ {Str,Int,Bool,Cell}` / `V ∈ {Str,Int,Float,Bool,Cell}` domain, and no
session-scoped `Map<Cell,V>` caveat. The plan's mechanism makes `marks` a user-visible operand
(direct `std:map.set` callers can pass it) and the session-scope contract a semantic users must
know; §5.9 (`:1499–1512`) and §10.5 are where a reader learns the map contract. **Fix**: one
clause block in §10.5 naming the marks bitmask, the K/V domain, and the `Map<Cell,V>`
session-scope/rebuild rule — or an explicit pointer to the plan as spec of record.

### MINOR-3 — (plan `:924–928`) `marks` provenance for typed `std:map.set` calls is ambiguous

"The operand defaults to `0` for direct `std:map.set` callers so existing arity is preserved"
does not say whether lowering computes `marks` for *every* typed `std:map.set(m,k,v)` call from
the signature's `K`/`V` (safe: Cell payloads always marked) or only for the `map[k]:=v`
desugaring (unsafe: a direct caller storing `Cell` values gets `marks=0` → unmarked int64
payloads → silent staleness after `promote`, the exact hazard the marks exist to fix). Today
moot — `std:map` is not in the import allowlist (`checker.cpp:3474–3476`) so no direct callers
exist — but §10.5 documents `import std:map`, so admission is coming. **Fix**: pin that the
lowering derives `marks` from `K`/`V` on every `std:map.set` call (the explicit operand then
serves only the subscript path / C++ boundary), or document that direct callers must pass the
bitmask.

### MINOR-4 — (plan `:986–987` vs `:294–296`) Track 4D spawn-image restatement names only the
vagent-dims-gated entry points

Track 4D item 2 prescribes "P16 slot restatement (`restateRefSlots`/`restateScopeArms` at
`lineage.cpp:85–188`)" for the spawn path, but `restateRefSlots` early-returns unless
`d.refs`/`d.recipe`/`d.ref`/`d.refFor`/`d.step` all resolve (`lineage.cpp:149–152`) — the exact
gap Track 1C item 5 flags for the promote path and answers with a dims-agnostic entry in
`relocation_marks.hpp`. A spawned image carrying marked `Cell` map slots but lacking the
apparatus dims (hand-built or minimal images — the dims are bootstrap-minted at
`bootstrap.cpp:211–213,333–335`, not genesis) would promote referents yet never restate payloads
→ stale `Cell` keys/values in the child. **Fix**: name the dims-agnostic sweep entry as the
spawn-path restate (or state `restateRefSlots` delegates its `:186` tail to it).

### MINOR-5 — (plan `:278–279`, `:256–258`; `checker.cpp:2504–2517`) `V`-domain enforcement is
specified as a set but not as a check

Literal formation enforces homogeneity on `valType` only (`checker.cpp:2514–2517`) — there is no
value-type whitelist, so `Map<Str, List<Int>>`, `Map<Str, MicroVersion>`, etc. are admissible
today and store unmarked int64/stringly payloads with the same post-`promote` staleness `Cell`
values would have had unmarked. "Compound values (`List`/`Record`/`Tuple`) stay deferred" reads
as descriptive, not enforced; and `MicroVersion` is absent from the stated `V` set while
`std:hypertime:heads` is spec'd `Map<Str, MicroVersion>` (`agent-language.md:2044` — itself
stale vs the landed `list(MicroVersion)` checker sig `checker.cpp:1076` and the list-returning
impl `vortex_stdlib.cpp:3182–3186`). **Fix**: one clause — either the canonical `V` set is
enforced at literal formation + `validateType` alongside `K` (naming the `MicroVersion`/compound
adjudication), or the plan states explicitly that non-canonical `V` remains admissible-and-stale
as a documented Phase-1 limitation.

______________________________________________________________________

## 3. Verdict

The surface harmonization is correctly and minimally specified: `Cell` is confirmed as the
already-existing ref-box surface type, the `CellRef`→`Cell` doc sweep landed with only
C++-internal mentions preserved, and the marks-bitmask design is mechanically sound against the
live code — `mapSet`'s three key-cell and four-plus-one value-cell sites all permit marking,
`markedRelocationSlots`/`harvestRelocationTargets`/`restate` cover value slots identically to
key slots (dimension-agnostic, payload-in-place), value payloads carry no ordering dependency so
self-heal holds, and the `#MAP_SET`/`buildMapModule`/`mapSet` decl chain threads a 4th operand
without new opcodes. The `K`-side session-scope narrowing is the correct and only needed
constraint; `V=Cell` introduces no new hazard beyond the already-documented direct-caller and
compound-value edges. All residuals are spec-precision pins, not wrong mechanisms.

```text
VERDICT: CONVERGED
BLOCKING: 0
MAJOR: 0
MINOR: 5 (MINOR-1 missing-features.md §3.2 zigzag sigs keep DimRef/Str/Result<Cell>
       returns contradicting §10.4 — amend in place. MINOR-2 agent-language.md §10.5
       std:map spec lacks marks operand, K/V domain, session-scope note. MINOR-3 marks
       provenance for typed std:map.set calls ambiguous — pin lowering-derived marks.
       MINOR-4 Track 4D spawn restatement names vagent-dims-gated restateRefSlots —
       name the dims-agnostic relocation_marks.hpp entry. MINOR-5 V-domain stated as
       a set but not a checker enforcement — adjudicate compound/MicroVersion V)
```
