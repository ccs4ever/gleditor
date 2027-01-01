# Round 2 critique: Technical Writer (vagent-harmonization-and-missing-features-implementation-plan.md)
Paths below are relative to the repo root (`.worktrees/metacircular-compiler`).
Tally: 0 BLOCKING, 2 MAJOR, 5 MINOR.

Note on scope: `r1-writer.md` was filed condensed ("MAJOR (selected)"), so previous-finding status is keyed by title/disposition attribution (`writer M8/M10/M11/M12`) rather than an exhaustive M1–M11 enumeration.

## Status of previous BLOCKING/MAJOR findings

- R1.B1 (status markers systematically falsify landed state): **PARTLY** — honesty blocks now landed and accurate: §6.1/§6.2 scaffold status, §6.5 ledger (`:1496–1549`), Track 3B item 3 SUPERSEDED, Track 2A item 6 precedence LANDED (`:632–647`), Track 4C landed-case enumeration (`:1187–1190`), `bool_not` LANDED entry (`:1526–1539`). The same defect class persists in Track 1C items 5–6 (`:242–508`), Track 1D item 3 (`:532–545` — now self-contradictory, see MAJOR-1), Track 4C items 1–6 (`:1204–1284`), Track 2B item 5 (`:690–695`). This remainder is the disposition's explicitly deferred "systemic re-baseline" work item — not re-reported as new.
- R1.B2 (P35 MatchArm bare-Expr contradiction): **RESOLVED** — Track 2C item 3 (`:721–724`) and §8 P35 row say LANDED; `parser.cpp:1513–1519` accepts `=> (Expr | Block)`; `MatchArm` cite `parser.cpp:1504–1509` is accurate.
- R1.B3 (two incompatible `Opt<T>` encodings): **RESOLVED** — Track 3B functor-term spec marked SUPERSEDED; erased payload-or-`noneCell` is canonical (`compiler.cpp:3805–3820`, `vortex_stdlib.cpp:3278–3301`); `#MAP_GET`-miss and `#OPT_UNWRAP_HARD`-no-fault correctly recorded as residuals and verified in code (`vortex_stdlib.cpp:3233–3241`, `:3292–3298`).
- R1.B4 (residual-vs-LANDED self-contradictions: GoalPattern, unwraps, `for` destructuring): **PARTLY** — GoalPattern LANDED(r1 correction) (`:684–689`, verified `ast.hpp:244–251`, `decls.cpp:2149–2158` residual correctly scoped), `for(k,v)` LANDED (`:739–741`, verified `parser.cpp:1594–1603`, `checker.cpp` names.size()==2), unwrap nodes LANDED (`:735–738`) — but Track 2B item 5 (`:690–695`) still carries a `RESIDUAL` header over landed content with a duplicated node name (MINOR-3).
- R1-M1 (file:line citations drifted): **PARTLY** — two re-baseline slices landed; drift remains doc-wide (`vortex_stdlib.cpp` anchors ~500–800 lines stale, e.g. `:515`,`:534`,`:449`,`:505`,`:1227`,`:1250`,`:1253`; `parser.cpp` ~100–150 lines; `checker.cpp` ~100–150; `decls.cpp`/`meta.cpp`/`executor.cpp` smaller). Deferred systemic pass still queued; new drift introduced by AVL/marks/`bool_not` landings. Not re-reported per deferred-item rule.
- R1-M2 (`#MAP_GET` miss contract + `#OPT_UNWRAP_HARD` semantics misstated): **RESOLVED** — both now recorded as residuals with correct semantics (Track 3B item 2 region, P32 §8 row `:1596`).
- R1-M3 (Track 4C item 2 "0-based i-1" contradicts landed lowering): **OPEN** — still present at `:1207`; re-filed as MAJOR-2.
- R1-M8 (test matrix names nonexistent files / omissions / no status column): **OPEN (deferred)** — `tests/xuzz/vagent_multi_arm_plan_test.cpp` and `vagent_hypertime_test.cpp` still absent; `vagent_marks_test.cpp` still omitted; matrix unchanged (`:1560+`). Accepted deferred item.
- R1-M10 (Track 2A items 6–8 stale; precedence divergence real): **RESOLVED** — precedence verbatim at `parser.cpp:60–99` (verified); `and`/`or` Bool→Bool landed (`AndOrArePureBoolOperators`, `vagent_checker_test.cpp:209`); residuals honestly recorded (`:640–647`). New stale annotation at `:606–607` filed as MINOR-2.
- R1-M11 (module ordinals inconsistent): **RESOLVED** — ordinals dropped per disposition.
- R1-M12 (bare `§N` refs ambiguous): **OPEN (deferred)** — bare `§N` refs persist throughout (`§10.4`, `§8.7`, `§5.9`, `§10.5`, `§13`, `§15`, `§6.1`, `§9`, `§12`). Accepted deferred item.
- Deferred items verified still-open and correctly scoped (not re-reported): metaVerbNameOf premise (`:1265–1270` still asserts "no qualifier check" though `decls.cpp:342–345` guard landed — disposition recorded as moot); Track-4D partial-landed scoping (`image_spawn.{hpp,cpp}` + `mayPromote` gates exist, `adapter.cpp:816–825`; header still `PENDING` `:1286`); `stage_*` dead defs (`compiler.vagent:57` def vs literal emits `:124–166`); runArm cursor spec; P39 pipeline claims; `§6.5` ledger itself verified internally consistent (`marshal.hpp:43–97`/`89`, `lineage.hpp:46–82` `d.marshal` absence, `mesh_actor.cpp:150–155`/`:183–249`, `executor.cpp:625–715`, `decls.cpp:1157–1242` all accurate).

## BLOCKING

None.

## MAJOR

### 1. (§2.4 Track 1D item 3, lines 532–545) Hypertime residual self-contradicts its own r1 correction — the prescribed work is landed

**Problem:** The item was "corrected" by prepending a parenthetical declaring the premise inverted, but the body and Specify were never updated — the item now asserts both that the ops are fail-closed and that they fall back to name-prefix approximations, and prescribes store-validation that already exists.

**Evidence:** Parenthetical (`:532–535`): "`hyperLca`/`hyperDepth`/`hyperJumpAncestor`/`hyperChildren` are already store-validated fail-closed at `vortex_stdlib.cpp:8074–8166`; only `hyperIsAncestorOf`/`hyperPath`/`hyperParent`/`hyperNext`/`hyperBranch` remain name-arithmetic." Body (`:535–539`) still claims "the landed `hyperLca`/`hyperDepth`/`hyperJumpAncestor` fall back to `path()`/name-prefix approximations when store resolution fails (`:7530–7543`, `:7576`, `:7595–7599`)" and that `children` "must surface 'no bound store' distinctly." Code shows the opposite: `hyperLca` store-validates via `segmentedOps().indexOf` and returns `nullopt` on non-members with **no fallback** (`vortex_stdlib.cpp:8103–8117`); `hyperDepth`/`hyperJumpAncestor` identical (`:8143–8171`); `hyperChildren` already returns `nullopt` for "no bound store / non-member" distinct from empty children (`:8188–8194` — the exact behavior the Specify demands). The five remaining ops are indeed name-arithmetic (`hyperIsAncestorOf` `:8132–8137`, `hyperPath` `:8120–8130`, `hyperParent` `:8173–8177`, `hyperNext` `:8179–8183`, `hyperBranch` `:8205–8209`), matching the disposition's re-scoping — but the plan's Specify (`:540–545`) still names `lca`/`depth`/`jump_ancestor` as needing the fix. Cites `:7530–7543`/`:7576`/`:7595–7599`/`:7614–7625` are also stale (impls live at `:8097–8210`).

**Fix:** Rewrite item 3 to the disposition's scope: residual = the five name-arithmetic ops documented as such; delete the stale fallback claim, the `lca`/`depth`/`jump_ancestor` Specify clauses, and refresh cites to `vortex_stdlib.cpp:8097–8210`. Track 1D header (`:510`, "— LANDED") is then accurate.

### 2. (§5.3 Track 4C item 2, line 1207) "Translate 1-based index i to 0-based memory offset i−1" still contradicts landed lowering — never dispositioned

**Problem:** R1-M3 remains verbatim. The landed lowering and host ops are 1-based end-to-end; implementing this item literally would subtract 1 and break indexing.

**Evidence:** Plan `:1207`: "Translate 1-based index $i$ to 0-based memory offset $i - 1$ for lists, strings, and arrays." Landed `emitIndex` passes the index verbatim into `#MAP_GET`/`#STR_AT`/`#RANK_AT`-family host calls (`compiler.cpp:3829–3867`); `StringIndexingIsOneBasedWithNegativeWrap` (`tests/xuzz/vagent_harmonization_test.cpp:55`) pins 1-based surface semantics. No disposition entry addresses this item.

**Fix:** Delete item 2 or rewrite it as documentation that the surface index is already 1-based and lowering is identity — there is no 0-based memory offset in the contract.

## MINOR

1. **§6.5 `bool_not` entry (`:1536–1537`)**: "must be regenerated via `make stdlib-image`" — `Makefile:966–969` defaults `VORTEX_STDLIB_OUT` to `$(OBJDIR)/vortex-stdlib-image` (build/), not the checked-in `assets/vortex-stdlib`; the literal command leaves the shipped asset stale. Needs `VORTEX_STDLIB_OUT=assets/vortex-stdlib` (corroborates r2-architect m1).
2. **Track 2A target-files (`:606–607`)**: "binaryOperator precedence table — divergent, see item 6" contradicts item 6's "LANDED (r1) … divergences are corrected" (`:632–636`); slice `cf44ea8f` updated the deliverable but not this annotation.
3. **Track 2B item 5 (`:690–691`)**: spec text lists "`ExprKind::HardUnwrap` … and `ExprKind::SoftUnwrap` … and `ExprKind::HardUnwrap`" — `HardUnwrap` duplicated; `RESIDUAL` header sits over "both landed" content.
4. **Track 2B anchors (`:661–662`, `:676–680`)**: "all 12 `ExprKind` variants" omits `SoftUnwrap`/`HardUnwrap`; `struct PlanArm` cited `ast.hpp:196–201` (actual `:203–208`), `planArms` cited `:239` (actual `:254`).
5. **Track headers**: Track 1D (`:510`) and Track 2B (`:657`) say "— LANDED" while containing RESIDUAL deliverables (`:532`, `:684–695`); header vocabulary remains inconsistent (r1 MINOR still open).

VERDICT: NOT CONVERGED
