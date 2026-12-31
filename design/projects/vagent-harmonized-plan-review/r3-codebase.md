# Round 3 — Codebase Expert (merged shard report)

The single-pass codebase critic was superseded mid-round by a three-shard team (user
direction: parallelize anchor verification). Shard reports:

- `r3-codebase-frontend.md` — vagent frontend anchors (token/lexer/parser/ast/checker/
  resolve/expand/r1_ast): **0 BLOCKING / 2 MAJOR / 12 MINOR**
- `r3-codebase-backend.md` — vagent backend anchors (compiler/decls/executor/meta/lineage):
  **0 BLOCKING / 2 MAJOR / 8 MINOR**
- `r3-codebase-runtime.md` — vortex/zigzag runtime, stdlib image, proposal-register audit:
  **0 BLOCKING / 3 MAJOR / 14 MINOR**

**Lane tally: 0 BLOCKING / 7 MAJOR / 34 MINOR.**

Every cited file, function, field, and line range was verified to exist at `0a9369ff`; no
fabricated APIs. All five new-design-claim scrutinies (fresh-cursor `runFragment(nullopt)`,
`shared_ptr<const Manifold>` cache ownership, `zzPromote` twin-map discard, `CellRef` map keys,
`graftDimension` name-safe order, host-only `boundStore_`) were confirmed as real hazards the
plan correctly diagnoses.

MAJOR findings (all dispositioned in `r3-disposition.md` and fixed in the plan):

- **FE-M01**: `checker.cpp:2290–2293` → `named("Bool")` actually at `:2280–2284`.
- **FE-M02**: "`where` guards typed `Bool`" overstated — `Checker::condition`
  (`checker.cpp:1677–1689`) never requires `Bool`; marked LANDED (partial) + residual gap.
- **BE-M01**: scalar `match` lowering uses `Eq`+`gate()`→`Branch`+`cells_->fail`, not
  `Find`/`Linked` (`compiler.cpp:1863–1896` vs `findOp`/`linkedOp` `:1540–1562`); "zero `#Fail`"
  corrected to "zero `#Choice`".
- **BE-M02**: deliberation `host` must be the intention's `goal` field (`meta.cpp:1444`), not
  `plan` (clause cell, `:1445`); resolve via `goalOf` (`executor.cpp:2597–2602`).
- **RT-M01**: `hyperChildren` fails closed (`vortex_stdlib.cpp:7614–7625`), does not
  `path()`-fallback — removed from fallback list; residual reworded.
- **RT-M02**: tripartite map-lookup rule mis-cited "per spec §8.4" — corrected to
  `vagent-agent-language.md:1506–1507`/§10.5 and marked a plan-level decision needing spec
  sign-off for bare `map[k]`.
- **RT-M03**: §8 register "Files Touched" omitted required C++ files — all rows extended;
  Track 1E ownership note added.

______________________________________________________________________

## Independent re-verification (post-disposition plan, 1094 lines)

A subsequent single-pass audit re-checked the *dispositioned* plan against live `0a9369ff`
after the shard findings were applied. Result: **0 BLOCKING / 0 MAJOR remaining** — every
shard MAJOR fix verified landed with correct new citations, and ~85 further anchors
spot-checked across Tracks 1A–1E, 2A–2C, 3A–3F, 4A–4E, and §8 all resolve to real symbols.

Verified fix landings (new citations confirmed against code):

- FE-M01 `named("Bool")` return `checker.cpp:2280–2284`; FE-M02 `Checker::condition`
  `checker.cpp:1677–1689` purity-without-`Bool` + residual gap; both exact.
- BE-M01 `Eq`+`gate()`→`Branch`+`cells_->fail` lowering `compiler.cpp:1863–1896`,
  `findOp`/`linkedOp` `compiler.cpp:1540–1562`; BE-M02 `host`=`goal` field
  `meta.cpp:1444` (not `plan` `:1445`), `goalOf` `executor.cpp:2597–2602`; both exact.
- RT-M01 fallback cites now precise: `hyperLca` `:7530–7543`, `hyperDepth` `:7576`,
  `hyperJumpAncestor` `:7595–7599`; `hyperChildren` correctly described as fail-closed via
  `Store::children`/`opsSpool.contains` (`vortex_stdlib.cpp:7614–7625`,
  `store.cpp:2066–2084`). RT-M02 now cites `vagent-agent-language.md:1506–1507` and
  honestly marks bare `map[k]` assertive typing a plan-level decision needing spec
  sign-off. RT-M03 register rows extended (`P29` gains `mesh_actor.*`/`worker_context.hpp`/
  `vortex_host.cpp`; `P32`/`P33`/`P34`/`P36`/`P37`/`P38` file lists completed) plus the
  explicit Track 1E cross-cutting note.
- Runtime MINORs absorbed: `compareCellValues` `:99–139`, hypertime decls
  `vortex_stdlib.hpp:400–419`, `zzPromote`/`seedProgramImage` `:7267–7300`/`lineage.cpp:240–357`,
  `graftDimension` `:1811–1853`, `markedRelocationSlots` correctly homed at
  `relocation_marks.hpp:90`, `pruneCursors` `vortex_vm.cpp:241–260` cited, `Cpp`→`bootstrap()`
  path noted, `intentionArgs` call-site list completed (`:848/:3257/:3267` added).

Independent spot-checks beyond the shard lists (all verified): `buildPlanArm`
`decls.cpp:1223–1297` rename-binding + `Plan` loop `:2085–2104`; `selectClause`
`meta.cpp:1273–1348` with `runFragment(..., std::nullopt, ...)` precedent `:1341`;
`faultIntention` `executor.cpp:766–781`, `"body_replaced"` `:3236`, `"body"` `:3272–3274`,
base-CP-before-`m0` `:262`, `outstandingMarks` assert `:3354`; `vortex_vm.cpp:330` cursor
check + `:340` `setCursorOpcode` redirect; nullopt `executeOpcodeBody` sites `:442`/`:512`;
`MeshActorRuntime::spawn` authorizer/`programRef` `mesh_actor.cpp:145–193` (`:164`),
`redispatch` immutable `:837–840`; sole `setBoundStore` call `vortex_host.cpp:162`;
`Promoted{version,cells,arena}` `arena_manifold.hpp:306–311`; `CellValue` no-`CellRef`
`vortex_core.hpp:30`; `ephemeralBit` `manifold.hpp:154`; `exportImageToStore` twin-map
restate `vortex_stdlib.cpp:6846–6857`; `restateRefSlots` marked-slot sweep
`lineage.cpp:184–186`; `graftDimension` name-safe order `vortex_stdlib.cpp:1811–1853`;
`d.left`/`d.right` only — **no `d.height` exists** (`vortex_core.hpp:58–59`,
`vortex_core.cpp:73–74`, `lineage.hpp:51–52`), correctly framed as P37 residual work, not
landed code; `SystemDimensions`/`Chronofilade`/`MicroversionId`/`StdlibMode` signatures
all as cited; `parser.cpp` semicolon separators `:693–695/:718–720`, `block()`-only match
arms `:1369`, `identifierList()` plan params `:656–660` — all correctly flagged residual,
none claimed landed; checker key set `{Str,Int,Cell,CellRef,MicroVersion,Bool}`
`checker.cpp:2520–2526` matches the documented reconciliation residual; `E<nnn>` aliases
correctly mapped onto `DiagnosticCode` (`token.hpp:77–91`), no phantom enumerators.

Residual MINORs still open (pure line-precision, immaterial to correctness):

- `lexer.cpp:308–392` is a loose span for the `@`-literal production (actual `:371–393`).
- `r1_ast.cpp` marshal ranges `78–320/325–515/517–620/659+` drift ±1–85 lines vs actual
  per-function bounds `:77–773`; `kindTag` switch is `:222–257` and the unmarshal tag map
  `:427–453` is uncited.
- `parser.cpp:1440–1451` clips the `for` head (production opens `:1435`); the `on Event
  where` guard site `parser.cpp:579–580` remains uncited in the guard-context residual.
- `checker.cpp:1034` cited for `subject()`/`pos()`/`tab_end()` — `tab_end` exact, the other
  two sit at `:1039–1040`; the "Index 0" quote is a prefix of the full diagnostic.
- Slice design pins `Index`+`Range` children with present-tense "the checker types … as a
  slice" phrasing inside a residual bullet — reads as spec-for-pending-work but could be
  misread as landed behavior (checker `Index` currently `expectType(index, Int)`).

VERDICT: the codebase lane is CONVERGED at the anchor level — the dispositioned plan's
file paths, symbols, signatures, and line ranges are accurate at `0a9369ff`; all residual
work is honestly marked pending rather than claimed landed.
