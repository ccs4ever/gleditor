# Round 6 critique: Codebase Expert — VORTEX/ZIGZAG RUNTIME + STDLIB IMAGE + PROPOSAL REGISTER

**Reviewer**: Codebase Expert shard critic, Round 6
**Target Document**: `design/vagent-harmonization-and-missing-features-implementation-plan.md`
(1140 lines, re-baselined at `0a9369ff`)
**Repo root**: `/data/git/gleditor-restore/.worktrees/metacircular-compiler` — paths below are
relative to that root; HEAD = `0a9369ff931a`.

**Scope**: verification of every NEW citation/claim added since the R5 read — the re-baseline
status block (Phase 1 LANDED marks), Track 1E image-parity spec, expanded Track 1C item 5
`CellRef`-key residual, Track 2B item 5 unwrap nodes, Track 3D absent-parens clause, Track 4C
item 5 type-directed `*_ref` dispatch, Track 4B rollback/scheduler cites, and the §8 P33/P37
row rewording.

Tally: 0 BLOCKING, 0 MAJOR, 4 MINOR.

______________________________________________________________________

## Brief-item verification (all anchors exact or claim-true)

- **`checker.cpp:3474–3476` import allowlist** — EXACT. `:3474–3476` is
  `const bool supported = imported.path == "std:agent" || … "std:goal" || … "std:meta";`
  inside `Checker::run()`. `std:zigzag` has **zero** hits in `checker.cpp` and across the whole
  vagent frontend (`checker/compiler/parser/resolve/ast`). The "no zigzag signature table or
  dispatch" claim holds literally — see m-R6-04 for the `make_cell` name-collision caveat.
- **`agent-language.md:1992–1996` §10.4** — EXACT. `### 10.4 The std:zigzag module (P27)` opens
  `:1986`; `:1992` `def make_cell(text: Str): CellRef`, `:1996` `def resolve_dim(name: Str):
  CellRef` — both yield `CellRef` as claimed; the six-signature list (`make_cell`, `text_of`,
  `set_text`, `set_value`, `resolve_dim`, `promote`) matches `:1992–1997` verbatim.
- **`lineage.cpp:149–152` restateRefSlots early-return** — EXACT. `:149–152` is the conjunctive
  `noCell` check over `d.refs`/`d.recipe`/`d.ref`/`d.refFor`/`d.step` → `return version;` —
  "early-returns without vagent dims" accurate (any missing dim short-circuits the sweep).
- **`vortex_stdlib.cpp:7298` repoint ordering** — EXACT. `:7298` is
  `boundStore_->repointCurrentVersion(promoted->version);`, last statement before
  `return promoted->version.str();` (`:7299`) / `}` (`:7300`). `zzPromote` (`:7267–7300`)
  contains **no** restates at all, so "repoints at `:7298` before them" correctly describes the
  ordering hazard for restates yet to be added.
- **`checker.cpp:3359–3363` planBindings-absent env** — EXACT. The `else` at `:3359–3363` runs
  `signatureWork(*target)` then `env[parameter.name] = {parameter.type, true, 1}` for every
  `target->parameters` — all goal params bound by declared name, matching the Track 3D
  absent-parens clause (`:726–734`).
- **Test-file cites** — EXACT. `tests/xuzz/vagent_checker_test.cpp:1800` =
  `goal Compute(n: Int) perform` (absent-parens header `plan compute for Compute {` at `:1802`);
  `tests/xuzz/vagent_lineage_test.cpp:652` = `goal Keep(v: Int) maintain {…}` (header
  `plan p for Keep {` at `:655`). Both files exist; doc's `n:Int`/`v:Int` elide the space —
  same acceptance as R5.
- **`vortex_core.hpp:30` CellValue / Float claim** — EXACT.
  `using CellValue = std::variant<std::string, double, std::int64_t, bool>;` — `double` is the
  `Float` scalar, so `V ∈ {Str, Int, Float, Bool}` = all four scalar variants. Consistent with
  P37 row wording (`:1094`) and Track 1C item 5 (`:286–288`).
- **Track 4C item 5 type-directed `*_ref` (`:894–896`)** — consistent with Track 1C item 5
  (`:267–270`): same trigger ("checker's `K` is `CellRef`"), same four ops
  (`set_ref`/`get_ref`/`has_ref`/`keys_ref`), same "never the generic `CellValue` path". One
  wording gap on the read side — see m-R6-02.
- **Track 2B item 5 unwrap-consumer clause (`:481–487`)** — `checker.cpp:2197–2208` is the
  `ExprKind::Unary "!"` case (Opt hard-unwrap `:2198–2200`, `Str`/`List` generation `:2201–2203`,
  diagnostic `:2204–2207`) — the retained prefix-`!` generation typing, exact. Two wording nits
  — see m-R6-03.
- **P33 row post-fix (`:1090`)** — no `:2297` cite remains (zero `2297` hits in the doc); row
  now reads "supersedes landed `Unary`-spelling unwrap typing for the *postfix* forms — prefix
  `!` retains its `Unary "!"` node and Tier-3 generation typing (`checker.cpp:2197–2208`, Track
  2C item 7)". R5's m-R5-02 resolved.
- **P37 row V-restriction (`:1094`)** — "`V` restricted to `CellValue` scalars
  `{Str,Int,Float,Bool}` Phase 1 (`CellRef` values need value-side marks — deferred)" —
  consistent with Track 1C item 5 and `vortex_core.hpp:30`.
- **`agent-language.md:2421` §12.3 relabel** — R5's m-R5-01 resolved: `:2421` =
  `plan survey for Survey {`, inside `### 12.3` (`:2321`) under `## 12. Worked examples`
  (`:2220`); the doc now correctly says "spec §12.3".

## Re-baseline status-block spot verification (Phase 1 LANDED marks)

Every sampled anchor in `:141–155` and the Track 1E spec (`:349–388`) verifies:

- `vortex_stdlib.cpp:7225–7300` — `zzMakeCell`/`zzTextOf`/`zzSetText`/`zzSetValue`/
  `zzResolveDim`/`zzPromote` impls at `:7225/:7229/:7236/:7243/:7250/:7268–7300`; decls
  `vortex_stdlib.hpp:347–353` exact; `boundStore_`/`cliArgs_` at `hpp:645–646`;
  `setBoundStore`/`boundStore` at `hpp:254–258`.
- `vortex_stdlib.cpp:6366–6382` — `zzCloneToChain` with `rankTail` on `d.clone` (`:6374`) and
  `d.spin` (`:6378`). Exact.
- `std:env`/`std:io` `:7302–7426` — Module-11 comment `:7302`, `buildIoModule` closes `:7426`;
  `ioReadFile` `:7346` with `kMaxInputBytes = 67108864` (`:7347`); moduleBuilders entries
  `hpp:623–624` (doc's `:623` single-line cite for env/io is ±1, immaterial).
- `std:map` `:3677–3856` + module `:7429–7497` — `createMap` `makeCell("map")` `:3677`;
  `mapKeyCell`/`mapSet`/`mapGet`/`mapHas`/`mapKeys` descend `d.left`/`d.right` via
  `compareCellValues` (`:99–139`); `consumeWork(1)` at `:3686` (mapKeyCell) and `:3737`
  (mapSet); `:3715` confirmed the empty-map `!rootNode` fast path, not a descent;
  `mapKeys` iterates `rankAfter(+d.step)` `:3849–3850`; `writeValue` in-place mutation `:3744`.
  `mapLen` (`:3858`) sits just outside the cited range — trivial non-BST tail, immaterial.
- `std:hypertime` `:7499–7727`, exports `:7709–7724` — all sixteen symbols match the doc's list
  verbatim; fallback cites `:7530–7543` (hyperLca path-prefix), `:7576` (hyperDepth path-size),
  `:7595–7599` (hyperJumpAncestor parent-loop), `:7614–7625` (hyperChildren fail-closed `{}`)
  all exact; `Store::children` `store.cpp:2066–2084` verifies via `opsSpool.contains`.
- Track 1E: `ensureStdlib` `:1495`, `StdlibMode::Cpp`→`bootstrap()` `:1520–1524`,
  `persistRoutineBinding` mints `d.params` via `findOrMintDimension` `:1700`, `graftImage`
  `:1856`, `rebindInstance` `:2127` with `findDimension`+`"missing d.params dimension"`
  refusal `:2133–2135`, `graftDimension` name-safe order `:1811–1853` (comment `:1805–1810`
  documents exactly the twin-mint hazard the doc cites), file ranges `:1495–1560`/`:1856–2125`/
  `:2127–2352` endpoints exact, `stdlib_image.hpp:24` (`StdlibMode` enum) / `:46`
  (`setStdlibSource`), `assets/vortex-stdlib` and `tools/vortex_stdlib_gen.cpp` exist.
- `vortex_core.hpp:58–59` `left`/`right` DimRefs; minted `vortex_core.cpp:73–74`
  (`mintNamedDimension("d.left"/"d.right")`); registered `lineage.hpp:51–52` inside
  `kGenesisDimensionNames` `:46–53`.
- Track 4B/rollback cites: `executor.cpp:262` (per-turn base `pushChoicePoint`), `:3354`
  (`outstandingMarks() != 0`), `:599–606` (`intentionArgs`), `:766–781` (`faultIntention`
  faults/faulted/ready/blocked_until writes), `:3038–3095` (faults-cap ladder;
  `vagent.max_intention_faults` read at `:3047`), `:3236–3237` (`"body_replaced"`),
  `:3272–3274` (`faultIntention(intention, "body")` real site), `:2597–2602` (`goalOf`),
  `:1435–1485` (spawn verb), `:2721–2725` (single-pass intention loop), `meta.cpp:1273–1278`
  (`selectClause` `unordered_set<CellRef> tried`), `:1341` (`runFragment(…, std::nullopt, …)`
  guard precedent), `:1395` (`selectClause(goal, {}, whereFuel, args)`), `:1444–1446` (goal/plan/
  tried fields), `:1454` (`field("bodyName", arena.makeCell(bodyName))`), `decls.cpp:1223–1297`
  (`buildPlanArm`), `:1246`+`:1271–1295` (rename-to-param-name), `:2067` (no-body guard),
  `:2085–2104` (Plan arm loop).
- `vortex_vm.cpp:330` (top-cursor check), `:340` (`setCursorOpcode` redirect), `:442`/`:512`
  (`std::nullopt` cursor audit sites), `:241–260` (`pruneCursors`), `compiler.cpp:219–224`
  (finished-cursor unlink), `mesh_actor.cpp:213`/`:345` (pruneCursors call sites), `:837–840`
  (`redispatch` immutable gate), `:145–193`+`:164` (`MeshActorRuntime::spawn` +
  `grant->programRef != request.programRef`), `mesh_actor.hpp:120` (non-owning
  `const Manifold *base`), `arena_manifold.hpp:87` (`Space::ownedManifold`), `:324–327` (base
  overlay ctor), `:500` (`consumeWork` throw), `arena_manifold.cpp:1674–1766` (`release`),
  `:1405–1435` (`link` displaces), `manifold.hpp:154` (`ephemeralBit`), `main.cpp:137`/`:206`
  (`setArgs`), `:280–288` (`spawnRequest.programRef`), `vortex_host.cpp:162` (host-only
  `setBoundStore`), `store.hpp:856/:863/:880/:890` (children/latest/currentVersions/
  repointCurrentVersion), `chronofilade.hpp:80–140`, `microversion.hpp:158–165`
  (`operator==`/`<=>`), `relocation_marks.hpp:43–44` ("Integer shape alone does not declare a
  reference."), `:74` (relocation `arena.link`), `:80–86` (`refCell`), `:90`
  (`markedRelocationSlots`), `lineage.cpp:184–186` (marked-slot restate loop), `:264–265`
  (`harvestRelocationTargets` sweep), `:240–357` (`seedProgramImage`), includes at
  `lineage.cpp:16` + `vortex_stdlib.cpp:24`, `vortex_stdlib.cpp:6846–6857` (exportImageToStore
  restate + head check), `:6754–6757` (`wholeSpace` budget), `:3074–3082` (`#MAP_SET`
  `CellValue` args), `:3084–3091` (`#MAP_GET` `{}` on miss), `:3926–3930` (`valueCell` unmarked).
- Frontend cites in new text: `parser.cpp:656–660` (`identifierList()` at `:659`, absent-parens
  leaves `planBindings` nullopt), `:693–695`/`:718–720` (`Semicolon` in PlanArmList separators —
  confirmed present), `:704–713` vs `:663` (`expression()` vs `headerExpression()` guard split),
  `ast.hpp:234–236` (`target`/`goalKind`/`planBindings`), `resolve.cpp:850–858` (planArms walk),
  `checker.cpp:2520–2526` (key allowlist `{Str,Int,Cell,CellRef,MicroVersion,Bool}` — `"CellRef"`
  occurs nowhere else in the frontend), `:754–757`+`:767–768` (scalars whitelist + UnknownName
  rejection), `:694–699` (name-equality `subtype`), `:3349–3357` (`parameters.find(name)`),
  `:3368–3393` (arm loop + nullary diagnostic `:3372–3374`).

## MINOR

- **m-R6-01 — `tab_end()` cite lands on the wrong builtins.** Doc `:444` (Track 2A item 8) and
  `:592` (Track 3A item 5) cite `checker.cpp:1039–1040` for the `tab_end()` registration.
  `tab_end` is at **`checker.cpp:1034`** (`if (name == "tab_end") return builtin({},
  named("Str"));`); `:1039–1040` are `subject()`/`pos()` inside the same `goalImported` block
  (`:1031–1041`). Claim true, anchor off by ~5 lines. FIX: cite `:1031–1040` or `:1034`.
- **m-R6-02 — Track 4C item 3 read-lowering lacks the type-directed `*_ref` qualifier.** Doc
  `:887–890` lowers `map[k]?`/`map[k]`/`map[k]!`/`map.get(k)` unconditionally to
  `std:map:get`/`mapGet`, while Track 4C item 5 (`:894–896`) and Track 1C item 5 (`:267–270`)
  establish that `K = CellRef` emits `get_ref`/`has_ref`/`keys_ref` "never the generic
  `CellValue` path". The general rule covers reads, but item 3's unconditional `std:map:get`
  wording can be read as contradicting it — and `get_ref`/`has_ref`/`keys_ref` have no explicit
  lowering consumer anywhere (only `set_ref` is reachable via the `:=` clause). A literal
  reading leaves `Map<CellRef,V>` writable-but-unreadable. FIX: add the same "type-directed:
  `*_ref` when `K = CellRef`" qualifier to item 3 (and the `map.keys()`/`map.has` method
  lowering in Track 3E item 3, `:650–653`).
- **m-R6-03 — Track 2B item 5 presupposes emit cases that don't exist + dangling owner.** Doc
  `:485–487`: "emit cases (`compiler.cpp`) for the *postfix* forms are retired/migrated …
  (Track 4C item 1 owns the emit-side migration)". Two issues: (a) no dedicated postfix emit
  cases exist to retire — the scalar `Compiler` preflight refuses `Unary "?"`/`"!"` outright
  (`compiler.cpp:530–531`, "scalar lowering supports only unary '-' and 'not'"), so what exists
  is typing (`checker.cpp:2188–2208`) plus a generic Unary emit path, not postfix emit cases;
  (b) Track 4C item 1 (`:883–885`) lists pending-kind case arms but never names
  `HardUnwrap`/`SoftUnwrap`, so the claimed owner doesn't actually schedule the migration.
  FIX: reword to "the landed `Unary`-spelling typing is retired/migrated" and either name the
  new kinds in Track 4C item 1 or assign ownership explicitly.
- **m-R6-04 — `std:zigzag` signature registration ignores the landed `make_cell` name.** Doc
  `:259–263` says to register `make_cell`, `resolve_dim`, `text_of`, `set_text`, `set_value`,
  `promote` in the checker builtin table — "no zigzag signature table or dispatch … today" is
  literally true, but `make_cell` is already a registered **std:meta-gated** builtin:
  `isStdMetaReservedName` (`checker.cpp:143`) and `builtin({any}, named("Cell"), false)`
  (`checker.cpp:1137`), returning `Cell`, not `CellRef`; `dim_named` (`:1131–1132`,
  `Str → Opt<Cell>`) overlaps `resolve_dim`. Resolution is qualifier-gated per import
  (`:1094–1096`), so `std:zigzag.make_cell` can coexist — but a program importing both `std:meta`
  and `std:zigzag` and calling bare `make_cell`/`resolve_dim`-adjacent names hits an unspecified
  ambiguity the "Specify" clause doesn't address. FIX: note the collision and pin the
  qualification rule (qualified-only, or last-import-wins) in the same clause.

VERDICT: CONVERGED — every new file:line anchor in the re-baselined plan verifies exact or
claim-true (import allowlist `checker.cpp:3474–3476` with `std:zigzag` genuinely absent;
`agent-language.md:1992–1996` §10.4 `CellRef` yields; `lineage.cpp:149–152` early-return;
`vortex_stdlib.cpp:7298` repoint-before-restates; `checker.cpp:3359–3363` name-keyed env;
both test cites; `vortex_core.hpp:30` `double`→`Float`; P33 row `:2297`-free; P37 `V`-set
consistent). Four minor wording/anchor nits remain (tab_end cite off by ~5 lines; read-side
`*_ref` dispatch qualifier; nonexistent postfix emit cases + unowned migration; `make_cell`
name collision with the std:meta builtin). No blocking or major issues.
