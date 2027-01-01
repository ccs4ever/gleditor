# Round 4 critique: Codebase Expert — VORTEX/ZIGZAG RUNTIME + STDLIB IMAGE + PROPOSAL REGISTER

**Reviewer**: Codebase Expert shard critic, Round 4
**Target Document**: `design/vagent-harmonization-and-missing-features-implementation-plan.md`
**Repo root**: `/data/git/gleditor-restore/.worktrees/metacircular-compiler` — all paths below are
relative to that root; code verified at commit `0a9369ff` (unchanged since R3; only the plan doc is
modified in the worktree).

**Shard**: same as R3 — `vortex_stdlib.{cpp,hpp}`, `vortex_core.{hpp,cpp}`,
`vortex_vm.{cpp,hpp}`, `mesh_actor.{cpp,hpp}`, `worker_context.hpp`, `vortex_host.cpp`,
`stdlib_image.{hpp,cpp}`, `arena_manifold.{hpp,cpp}`, `manifold.hpp`, `store.{hpp,cpp}`,
`relocation_marks.hpp`, `lineage.{hpp,cpp}`, `apps/vagent/main.cpp`, plus the §8 Proposal
Register (P26–P38) and every file:line anchor the R3 fixes touched. Frontend files
spot-checked only where a runtime/register claim depends on them.

Tally: 0 BLOCKING, 1 MAJOR, 2 MINOR.

______________________________________________________________________

## R3-fix verification (all landed correctly)

- **RT-M01 (Track 1D residual, doc :304–314)** — RESOLVED. `hyperChildren` is out of the
  `path()`-fallback list; only `hyperLca`/`hyperDepth`/`hyperJumpAncestor` are named, with exact
  anchors: fallback block `vortex_stdlib.cpp:7530–7543` (comment `:7530`, prefix loop `:7531–7541`,
  return `:7542–7543`), `hyperDepth` name-arithmetic return `:7576`
  (`mv->path().size()`), `hyperJumpAncestor` `cur.parent()` loop `:7595–7599`. `hyperChildren`
  (`:7614–7625`) is correctly described as fail-closed: `{}` when `!boundStore_` (`:7615`), else
  `boundStore_->children(*mv)` (`:7618`) → `Store::children` (`store.cpp:2066–2084`) emits only
  `id.next()`/`id.branch(ordinal)` candidates each verified by `opsSpool.contains` (`:2068`,
  `:2076–2081`) — it cannot fabricate ancestry. The required bound-store distinction is specified:
  "must surface 'no bound store' distinctly from 'no children'" (`:312–313`).
- **RT-M02 (Track 3B item 4, doc :587–597)** — RESOLVED. Cites
  `vagent-agent-language.md:1506–1507` (verified: the Lookups bullet names only `map[key]?`,
  `map[key]!`, `map.get(key)` — bare `map[k]` absent) plus "§10.5's `std:map:get` lowering"
  (§10.5 at `:2007`, lowering sentence `:2024`). Bare `map[k]` → assertive `V` is explicitly marked
  "a **plan-level decision requiring spec sign-off**, not a spec quotation" (`:590–591`). §8.4 is
  now cited only for the precedence table (`:399`, `:494`, `:1044`) — correct usage.
- **RT-M03 (§8 register)** — RESOLVED. All eight rows extended and every named file exists:
  `mesh_actor.{hpp,cpp}`, `worker_context.hpp`, `vortex_host.cpp`, `vortex_core.cpp`,
  `lineage.hpp`, `relocation_marks.hpp`, `token.cpp`, `ast_clone.cpp`, `r1_ast.{hpp,cpp}`,
  `compiler.cpp`, `parser.cpp`, `ast.hpp`, `checker.cpp`, `resolve.cpp`, `vortex_stdlib.cpp`.
  Track-1E ownership paragraph present after the table (`:1050–1055`). Every code range newly
  cited inside the rows re-verified against live code: `#MAP_GET` `{}`-on-miss
  `vortex_stdlib.cpp:3084–3091` (`return {};` `:3091`), `writeValue` in-place mutation `:3744`,
  `token.cpp:8–77` `isReservedWord` table (`and`/`or` confirmed absent; `not` present `:48`),
  `parser.cpp:656–660` `identifierList()` plan params (`:659`), `ast.hpp:234–236`
  (`target`/`goalKind`/`planBindings`), `checker.cpp:3349–3357` (`parameters.find(name)` `:3350`),
  `vortex_core.cpp:73–74` (`d.left`/`d.right` mints), `lineage.hpp:51–52` (`"d.left"`/`"d.right"`),
  `compiler.cpp:1250–1252` preflight `default:` `refuse` and `:1923–1925` emitValue `default:`
  `jump(cells_->fail)` (both inside `preflight` `:427+` / `emitValue` `:1647+` respectively),
  `lineage.cpp:129–188` `restateRefSlots` (anon-namespace, genuinely vagent-local).
- **34 MINORs** — spot-verified each corrected anchor: `compareCellValues` `:99–139` (`return 0;`
  `:138`, `}` `:139`), `vortex_stdlib.hpp:400–419` (hypertime comment `:400`, decls `:401–419`),
  `consumeWork` loops `:3686` (`mapKeyCell` `while` `:3685–3698`) and `:3737` (`mapSet`
  `while(true)` `:3736+`) with `:3715` correctly identified as the `!rootNode` fast path
  (`:3714–3733`), `mapGet`/`mapHas` via `mapKeyCell` (`:3822–3842`) + `mapKeys` `rankAfter(+d.step)`
  (`:3844–3856`), `#HYPER_*` block `:3112–3202` (close `:3202`), `zzPromote` `:7267–7300`
  (`return promoted->version.str()` `:7299`, `}` `:7300`), `graftDimension` `:1811–1853`,
  hypertime `reg*` exports `:7709–7724` (all sixteen symbols), `rebindInstance` `:2127–2352`
  (`missing d.params dimension` `:2133–2135`), `graftImage` `:1856–2125` (ends `rebindInstance()`
  tail `:2120–2124`), `Cpp`→`bootstrap()` `:1520–1524` (`resolveStdlibPolicy` `:1520`,
  `StdlibMode::Cpp` check `:1521–1524`), `relocationTarget` `relocation_marks.hpp:45–64`,
  `seedProgramImage` `lineage.cpp:240–357` (native `zigzag::promote` `:284`,
  `harvestRelocationTargets` `:264–265`, restate calls `:353–355`), `ArenaManifold::release`
  `arena_manifold.cpp:1674–1766` (`}` `:1766`), `ioReadFile` whole-file `consumeWork` `:7356` vs
  `ioReadStdin` per-chunk `:7377`, caps `:7347`/`:7366`, `CellValue` =
  `variant<string,double,int64_t,bool>` `vortex_core.hpp:30` (no `CellRef`), `CellRef`-rides-`int64`
  wording (`:237–239`, `:251–252`). No stale pre-fix ranges remain anywhere in the doc.

## MAJOR

- **M-R4-01 — §8 P35 row claims `MatchArm` `Expr | Block` bodies are "landed"; only `Block` bodies
  parse.** Register row P35 (`:1045`) mechanism column: "`(...)` tuples, `[...]` lists with `...`
  spread, `{...}` records, `on Event { pat } where Guard Block`, `MatchArm` `Expr | Block` bodies —
  landed; guard-context rule specified." The match-arm production requires `block()`
  (`parser.cpp:1369`), and `block()` itself demands `{` (`parser.cpp:1009`,
  `expect(TokenKind::OpenBrace, "'{' before a body")`) — a bare `Expr` arm body is a syntax error.
  The plan's own Track 2C item 3 (`:477–479`) correctly lists "accept bare `Expr` bodies per spec"
  as RESIDUAL, so the register contradicts the track it summarizes. FIX: drop `Expr |` from the
  landed list (or mark the bare-`Expr` body form residual), matching Track 2C item 3.

## MINOR

- **m-R4-01 — §8 P38 row range misses `hyperChildren`.** P38 (`:1048`) cites store-membership
  validation on `lca`/`depth`/`jump_ancestor`/`children` at `vortex_stdlib.cpp:7511–7600`, but
  `hyperChildren` lives at `:7614–7625` — 14 lines past the cited end (`:7600` closes
  `hyperJumpAncestor`). FIX: cite `:7511–7625` (or `:7511–7678` for all impls).
- **m-R4-02 — §8 P36 row omits `ast_clone.cpp`/`r1_ast.{hpp,cpp}` for the `goalPattern` field.**
  P36 (`:1046`) lists `parser.cpp`/`ast.hpp`/`checker.cpp`/`resolve.cpp`, but Track 2B item 4's new
  `goalPattern` Decl field needs the same clone/marshal coverage every landed AST addition
  received (`ast_clone.cpp` `planArms` deep-clone `:59–66` precedent; `r1_ast` kind tags +
  marshal/unmarshal). Without them the Phase-5 `.vagent` pipeline cannot round-trip the field.
  FIX: add `ast_clone.cpp`, `r1_ast.hpp`, `r1_ast.cpp` to the P36 Files-Touched.

## Cross-checks re-run (all confirmed)

- `ensureStdlib` `:1495–1555` (present-probe `:1502–1513`, rebind `:1515`, Cpp→`bootstrap()`
  `:1521–1524`, graft `:1537`, retry-rebind `:1543–1547`); `persistRoutineBinding` lazy
  `d.params` mint `findOrMintDimension("d.params")` `:1700`; `exportImageToStore` twin map
  `:6764–6774` + `setValue` restate loop `:6846–6857` + `wholeSpace` budget `:6754–6756`;
  `zzPromote` `:7267–7300` confirmed to lack the twin-map/setValue restate (returns only
  `promoted->version.str()` `:7299`).
- `boundStore_` wiring: sole production `setBoundStore` call is `vortex_host.cpp:162`
  (`primary_.stdlib`); `WorkerContext(base, reader, bootstrap)` has no store parameter
  (`worker_context.hpp:59–64`); actor path `mesh_actor.cpp:191–193` passes only base+reader.
  (Three test-file `setBoundStore` calls exist — `vortex_stdlib_test.cpp:1371`,
  `vortex_logic_test.cpp:645,789` — consistent with the "host path only" production claim.)
- `ActorLineage{base,reader}` non-owning raw pointers `mesh_actor.hpp:119–122`;
  `ActorGrant{programRef,baseRef,maxInstructions,maxCells,...,immutable}` `:60–74`;
  `MeshActorRuntime::spawn` authorizer + `grant->programRef == request.programRef` `:162–170`;
  `redispatch` immutable gate `:840`; `pruneCursors` calls `:213`,`:345` ↔ `vortex_vm.cpp:241–260`.
- VM anchors: `backtrack` `:319–347` (`:330` cursor check, `release(cp.mark)` `:335`,
  `setCursorOpcode` redirect `:340`), `cut` `:349–367`, `choiceStack()` `vortex_vm.hpp:270–271`,
  `cut` decl `:249`, nullopt-cursor `executeOpcodeBody` sites `runPipeline` `:442` /
  `evaluateCondition` `:512–513`, `pushChoicePoint` `:287–317`.
- Executor/meta/decls anchors: base CP `executor.cpp:262`, `intentionArgs` lambda `:599–606` with
  use sites `:848,:2625,:2679,:2831,:3121,:3191,:3257,:3267`, `faultIntention` `:766–781`,
  `!ok` deliberation site `:3272–3274`, `body_replaced` `:3236`, intention loop `:2721–2725`,
  `outstandingMarks` assert `:3353–3355`, `goalOf` `:2597–2602`, `goal`/`plan`/`tried` fields
  `meta.cpp:1444–1446`, `bodyName` text-cell precedent `meta.cpp:1454`, `selectClause`
  `meta.cpp:1273–1276` (`unordered_set<CellRef> tried` param), guard precedent `meta.cpp:1341`
  (`runFragment(..., std::nullopt, ...)`), `whereFuel` caller `meta.cpp:1395`, `validate`
  `meta.cpp:506`, `beliefTermEquals` `+d.step` children `meta.cpp:937`, `buildPlanArm`
  `decls.cpp:1223–1297` (rename `:1246`, `:1271–1295`), plan-body guard `decls.cpp:2067`,
  `Plan` case loop `:2085–2104`.
- Compiler anchors: match preflight `:713–788` (pattern `default:` refuse `:754–757`), match emit
  `:1863–1896` (`Eq` + `gate()`→`Branch` `:1505–1511`, `cells_->fail` fallthrough `:1867`),
  `findOp`/`linkedOp` `:1540–1562`, static-eval cursor unlink `:219–224`, `Compiler` class doc
  `compiler.hpp:158–169`.
- `Chronofilade` `chronofilade.hpp:80–140` (`MaxLiftingPower = 18` `:86`, `lowestCommonAncestor`
  `:108`, `jumpAncestor` `:113`, `depth` `:118`); `Store::children`/`latest`/`currentVersions`/
  `repointCurrentVersion` `store.hpp:856–890`; `Store::rebuildManifold` returns `Manifold` by
  value `store.cpp:537`; `ByteAt`/`StrSlice` `vortex_vm.cpp:1888–1948`; `microversion.hpp:158–165`
  (`operator==`/`operator<=>`); `binaryOperator` landed divergences confirmed
  (`&`=1 `:45–46`, `?`=3 `:50–52`, `|`/`??`=5 `:53–56`, `to`=4 `:76`).
- Spec cross-refs: `vagent-agent-language.md` §8.4 Precedence `:1368–1391` (13-level table
  `:1373–1387` — plan's pinned list at `:401–403` matches verbatim); `missing-features.md` anchors
  unchanged from R3 verification.

VERDICT: REVISE — all R3 fixes landed correctly and every re-checked anchor is exact; one new
register overclaim (P35 `MatchArm` `Expr | Block` bodies marked landed though only `Block` parses,
contradicting Track 2C item 3) plus two minor citation/completeness nits in the §8 rows.
