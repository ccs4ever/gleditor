# Round 8 Disposition — Cell/CellValue Harmonization Re-Verification

Round 8 re-verified the surface harmonization applied after Round 7 certification: collapse of
`CellRef` into the single `Cell` surface type, the `std:map:set` `marks: Int` bitmask replacing
the `*_ref` op family, `V ∈ {Str,Int,Float,Bool,Cell}` replacing the scalar-only restriction,
qualifier-only `std:zigzag` rows, and `spawn image(root: Cell | MicroVersion)`.

## Lane verdicts

| Lane                  | Report                    | Verdict    | B | M | m |
| --------------------- | ------------------------- | ---------- | - | - | - |
| writer                | `r8-writer.md`            | CONVERGED  | 0 | 0 | 4 |
| codebase-runtime      | `r8-codebase-runtime.md`  | CONVERGED  | 0 | 0 | 5 |
| zigzag                | `r8-zigzag.md`            | CONVERGED  | 0 | 0 | 5 |
| ergo                  | `r8-ergo.md`              | CONVERGED  | 0 | 0 | 5 |

Lanes not re-run (vortex, architect, codebase-frontend, codebase-backend) converged at r4/r5/r6
and the harmonization touched none of their domains: no VM opcode, cursor, arena, image-cache,
parser-token, or emitter-mechanism changes — only type-surface naming, a map-op operand, and
checker signature-table content.

## Findings and resolutions

All findings were MINOR; none required a design change. Resolutions applied to the plan:

1. **Marks provenance is lowering-only** (runtime, zigzag, ergo — convergent). `import std:map`
   is rejected by the allowlist (`checker.cpp:3474–3476` admits only `std:agent`/`std:goal`/
   `std:meta`), so no user-facing `std:map.set` signature exists. Track 1C item 5 and Track 4C
   item 5 now state this explicitly; the earlier "defaults to 0 for direct callers" clause was
   replaced by the `buildMapModule` `set` binding gaining a 4th `bindInput`
   (`vortex_stdlib.cpp:7438–7452`, `inputParams` at `:7449–7450`).
1. **Marks are a property of the storing slot** (ergo). `Cell` handles copied out (`map.get`,
   `keys`, `make_cell`, `tell`) are plain int64 indices; only stored slot cells carry marks, and
   re-storing re-mints. Stated in Track 1C item 5.
1. **Update-path mark semantics** (runtime). `mapSet`'s `writeValue` update arm
   (`vortex_stdlib.cpp:3742–3748`) and fresh-link `valueCell` arm (`:3749–3751`) both take the
   marks operand; `markCellRelocation`/`refCell` idempotence noted.
1. **`V` domain enforced at type formation** (zigzag). Compound/`MicroVersion` values are
   rejected at the same `Map<K,V>` formation/`validateType` check as `K`, not merely stored
   unmarked.
1. **All six `std:zigzag` rows qualifier-keyed** (runtime). No unqualified admission for any
   row — `import std:zigzag` required for every call; `make_cell` keeps `std:meta` precedence.
   `CellValue` defined as the `{Str,Int,Float,Bool}` scalar-union surface type (§10.4
   `set_value` is its defining use).
1. **Track 4D names the dims-agnostic sweep entry** (zigzag). `restateRefSlots`/
   `restateScopeArms` (`lineage.cpp:85–188`) are the vagent-dims-gated consumer
   (early-return `:149–152`); the spawn-image lifecycle now names the `relocation_marks.hpp`
   marked-slot sweep as the entry point.
1. **Session-scope wording precision** (ergo). Rebuild protocol now specifies in-session
   post-`promote` breakage (not just post-reload), `keys` + per-key `get`/`set` reinsertion, and
   that restatement heals slots before rebuild so only the BST *shape* is stale.
1. **Doc-sync notes** (writer, runtime, zigzag, ergo — convergent). Track 4D's note now names
   `vagent-agent-language.md` (~10 `spawn image(root, grant)` sites incl. its P29 register row)
   alongside `missing-features.md`; Track 4C item 5 adds a §10.5 `std:map` doc-sync note
   (`marks` operand, `K`/`V` domain, session-scope); Track 4C item 6 adds a
   `missing-features.md` §3.2 doc-sync note (`Result<DimRef,…>`/`Result<Str,…>`/`Result<Cell,…>`
   → §10.4 canonical); the P34 register row cites `vagent-agent-language.md` §8.4.
1. **Checker-side deliverables anchored** (writer). Track 4C's Target Files gained
   `checker.cpp:3474–3476` (import allowlist), `:754–757`/`:753–773` (`CellValue`/`ZigzagError`/
   `Result` admission), and item 6 enumerates all three checker deliverables.

## Verification

- `mdl` clean on the plan; `mdformat --check` clean; no non-table lines exceed 100 columns.
- All new citations verified against live source by the reporting critics (`mapSet` update arms,
  `buildMapModule` binding, import allowlist, `restateRefSlots` early-return, `inputParams`).

## Certification status

**CONVERGED.** All lanes that reviewed the harmonized plan report 0 BLOCKING / 0 MAJOR.
Cumulative state: writer r5+, vortex r4+, architect r4+, codebase r4–r6+ (3-shard team +
independent critic), ergo r7–r8, zigzag r7–r8, runtime r6–r8 — every round's findings
resolved in place and re-verified.

This certifies the *plan*, not the implementation: Tracks 1C/4C/4D/4E and the P16 restatement
sweep remain PENDING as marked. The harmonized surface contract is:

- `Cell` is the sole VAgent surface type for cell references (`zigzag::CellRef`/`DimRef` are
  C++-internal names only).
- `std:meta` and `std:zigzag` share `Cell`; zigzag rows are qualifier-keyed, `make_cell`
  unqualified stays `std:meta`.
- `Map<K,V>`: `K ∈ {Str,Int,Bool,Cell}`, `V ∈ {Str,Int,Float,Bool,Cell}`; `Cell` payloads store
  marked via the `std:map:set` `marks` bitmask; `Map<Cell,V>` is session-scoped across `promote`.
- `spawn image(root: Cell | MicroVersion)` — no caller grant; native `zigzag::promote` +
  dims-agnostic P16 restatement for `Cell` roots.
