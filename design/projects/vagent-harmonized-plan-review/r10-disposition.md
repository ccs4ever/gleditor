# Round 10 disposition — P39 "Full-Range Map Values" re-verification

Six lanes re-verified the post-r9 plan. Reports: `r10-writer.md`, `r10-vortex.md`,
`r10-codebase.md`, `r10-architect.md`, `r10-ergo.md`, `r10-zigzag.md` (writer/vortex/
codebase/architect/zigzag condensed from agent output — full text in session transcript;
explore-mode agents could not write files).

## Verdicts

| Lane      | Verdict               | Findings                     |
| --------- | --------------------- | ---------------------------- |
| writer    | NOT CONVERGED → fixed | 1 MAJOR + 8 MINOR            |
| vortex    | NOT CONVERGED → fixed | 1 MAJOR + 3 MINOR            |
| codebase  | CONVERGED             | 0 MAJOR + 7 MINOR            |
| architect | CONVERGED             | 0 MAJOR + 2 MINOR (advisory) |
| ergo      | CONVERGED             | 0 MAJOR + 2 MINOR            |
| zigzag    | CONVERGED             | 0 MAJOR + 3 MINOR            |

All r9 findings verified FIXED by every lane. Two new MAJORs found and fixed:

## MAJOR fixes applied

1. **writer-M1 — `vortex_stdlib.hpp` missing from register rows.** `mapSet`'s declarations
   (`vortex_stdlib.hpp:371–374`) must change for the marks path; added to P39 rows (plan +
   companion) and P37's row.
1. **vortex-M1 — `importValue`/`mergeValues` receive-side consumer gap.** Verified against source
   (`mesh_value.cpp:389–548`): BFS discovers referents only via OpHandle handles + edges; Int64-kind
   marked referents are payload-only, never discovered; payloads copy `valueBits` verbatim (`:493`)
   naming source-arena positions meaningless in the destination; only OpHandle marks re-construct
   (`:497–505`). Consumer-coverage bullet now names the receive side and specifies the fix:
   `Manifold`-level marked-slot discovery (helper is `ArenaManifold`-only `relocation_marks.hpp:90`)
   \+ Int64 payload translation through `local` mirroring the OpHandle arm; OpHandle-kind publish
   alternative noted.

## MINOR fixes applied (all lanes)

- **Opt channel contradiction** (vortex-m1, zigzag obs): `Opt<V>` *map values* are uniformly
  cell-index under Track-3B's functor-term encoding — non-transitioning; the var-slot
  `none`→scalar-0 convention governs fragment *results*, not map values. Re-grounded the
  value-dependent example on `Bottom`-typed results / payload-kind-varying encodings; the per-store
  marks computation + clear-on-scalar remain required (channel-blind API).
- **Blanket mark wording** (vortex-m2): "any payload slot holding a cell index" → "*an ephemeral*
  cell index" in the discipline bullet and §9 mitigation.
- **Mint census** (architect-N1, codebase-m05, zigzag-m2, writer-m8): enumerated all **8**
  hand-rolled `makeCell("cell")` mint sites (`executor.cpp:677–680`/`:1949–1953`,
  `fragment.cpp:98–99`, `meta.cpp:1729–1730`/`:1737–1738`/`:1790–1791`/`:3771–3772`,
  `bootstrap.cpp:176–177`); clause now reads "all *new* minting routes through the helpers; existing
  sites may consolidate (registered)"; register rows list the four files conditionally.
- **`factValue`→`bindingCell` latent path** (architect-N2): audit clause added — when cell-valued
  leaves land, sweep `meta.cpp:1013–1034`/`:1178–1194` position payloads.
- **Cite corrections**: `Bottom` inference → `checker.cpp:2948`/`:2964` + `<bottom>` at `:73` (was
  `:3383`, a Tuple site); `agent-language.md:1477`→`:1478`; `createList`
  `vortex_stdlib.cpp:3606–3641`; `commitStateSide` `arena_manifold.hpp:278–282`; `sealLocalSpool`
  call site `mesh_value.cpp:230` added; `storeVarRef`/`storeVar` pair attribution
  `executor.cpp:662–686`/`:625–654` (was `storeVar`-only for both halves).
- **"type-directed" glosses** (writer-m1): heading → "channel-directed at lowering, not runtime";
  Track 4C "type-directed"→"channel-directed" (3 sites); "computed from the checker's `K`/`V`" →
  per-store payload kind (`K` static, bit 1 per-store for value-dependent encodings); "(every
  non-scalar lowering already yields one)" → landed-today list (codebase-m07, writer-m2).
- **Channel delivery per site** (writer-m5): added clause — `std:map:set` explicit operand;
  `FieldSet`/list constructors read field/element type statically; channel-blind `writeValue`-family
  setters take a marks operand or post-mark at the stdlib boundary.
- **"and/or" underdetermination** (writer-m6): resolved to "and" — publishValueImpl harvest+restate
  covers Int64-kind marks; P16 inventory widening covers the re-kind path; each consumer needs its
  own fix.
- **Track 3B carve-out** (codebase-m04): doc-sync gains — Opt-materialization re-`refCell` rule gets
  a cell-backed-`V` carve-out (map reads yield structure root, not ref-box).
- **§11 register sync** (codebase-m06): doc-sync gains agent-language.md §11 register table P39 row
  \+ "all twenty-seven proposals" count bump.
- **Register parity** (writer-m7): companion P39 row gains conditional `ast.hpp` clause +
  session-scope note + importValue/mergeValues + consolidation files — now mirrors plan.
- **Ergo minors** (applied pre-notification): doc-sync V11 enumeration extended to §13
  `agent-language.md:3390` + §15 `:3476`; §7.1 map row gained contract-behavior criteria (alias
  mutation visibility, root-index `==`, promote-staleness); Track 4C item 6 `Result` value-position
  clause.

## Verification

`mdformat --check`-equivalent canonical pass applied; `mdl` clean on plan + companion; no >100-col
non-table/non-mermaid lines.

## Round 11 scope

writer + vortex re-verify their MAJOR fixes and the minor batch (the two NOT CONVERGED lanes).
Converged lanes stand unless the new importValue/consumer text touches their domain — zigzag's
topology claims unchanged; codebase's cite corrections were its own findings; architect/ergo domains
unaffected by register/doc-sync edits.
