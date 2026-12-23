# Round 3 Disposition — vagent-harmonization-and-missing-features-implementation-plan.md

Round 3 verified the post-Round-2 revision. Codebase lane ran as a three-shard team
(`r3-codebase-{frontend,backend,runtime}.md`, merged at `r3-codebase.md`).

## Lane verdicts

| Critic | Verdict | B / M / m |
| :----- | :------ | :-------- |
| writer | NOT CONVERGED | 1 / 0 / 5 |
| vortex | **CONVERGED** | 0 / 0 / 5 |
| codebase (3 shards) | REVISE | 0 / 7 / 34 |
| architect | REVISE | 0 / 2 / 4 |
| ergo | REVISE | 0 / 2 / 5 |
| zigzag | REVISE | 0 / 2 / 5 |

## Dispositions

### writer — 1 BLOCKING (GFM table corruption)

**ACCEPTED — repaired.** Plain `mdformat` (missing the repo's `gfm` extension) mangled the §7.1
test matrix and §8 proposal register into pipe fragments. Both tables were restored manually
from canonical content: 9 test-matrix rows (incl. the `Stdlib Image Parity` row), 13 register
rows P26–P38. Verified by pipe-count check; `mdl` clean. Process note: never run unqualified
`mdformat` on this repo — the Makefile warns it corrupts GFM tables/math/front matter.

### vortex — CONVERGED (0 BLOCKING, 0 MAJOR, 5 MINOR)

All three R2 findings verified RESOLVED: cursor-isolation rollback protocol, `Opt<T>`/`none`
encoding (discriminator + snapshot + fan-in precondition), `spawn image` authorizer-issued
grant model. No action.

### codebase — 7 MAJOR (all ACCEPTED, fixed in plan)

- **FE-M01** `checker.cpp:2290–2293` mis-cited for MicroVersion `Bool` — actual
  `named("Bool")` at `:2280–2284`. Fixed (Track 3F item 2).
- **FE-M02** "`where` guards typed `Bool`" overstated — `Checker::condition`
  (`checker.cpp:1677–1689`) enforces purity + explicit-comparison discipline but never requires
  `Bool`. Relabeled LANDED (partial) + recorded as residual gap (Track 3D item 2).
- **BE-M01** scalar `match` lowering claim corrected — `compiler.cpp:1863–1896` mints
  `Eq`+`gate()`→`Branch`+shared `cells_->fail`; `Find`/`Linked` are member-access ops
  (`:1540–1562`). "Zero `#Choice`/`#Fail`" → "zero `#Choice`" with fail-fallthrough noted
  (Track 4A item 1, P30 row).
- **BE-M02** deliberation `host` corrected — must be the intention's `goal` field cell
  (`meta.cpp:1444`), not `plan` (clause cell `:1445`); resolve via `goalOf`
  (`executor.cpp:2597–2602`) (Track 4B item 3).
- **RT-M01** `hyperChildren` fails closed via `Store::children`/`opsSpool.contains`
  (`vortex_stdlib.cpp:7614–7625`), no `path()` fallback — removed from fallback list; residual
  reworded so `children` needs a bound-store distinction, not de-approximation (Track 1D).
- **RT-M02** tripartite map rule mis-cited "per spec §8.4" — corrected to
  `vagent-agent-language.md:1506–1507`/§10.5; bare `map[k]` assertive typing marked a
  plan-level decision requiring spec sign-off (Track 3B item 4).
- **RT-M03** §8 register "Files Touched" omissions — all rows extended (P27→`mesh_actor.hpp`
  note; P29→`mesh_actor.{hpp,cpp}`/`worker_context.hpp`/`vortex_host.cpp`; P32→`vortex_stdlib.cpp`;
  P33→AST/clone/r1/resolve files; P34→`token.{hpp,cpp}`; P36→parser/ast/checker/resolve;
  P37→`vortex_core.cpp`/`compiler.cpp`/`lineage.hpp`/`relocation_marks.hpp`; P38→`vortex_stdlib.cpp`/`compiler.cpp`);
  Track 1E ownership note added after the table.

34 MINORs: citation-drift corrections applied where mechanical (`compareCellValues :99–139`,
`vortex_stdlib.hpp:400–419`, `#HYPER_* :3112–3202`, `zzPromote :7267–7300` ×4,
`graftDimension :1811–1853`, hypertime exports `:7709–7724`, `seedProgramImage :240–357`,
`relocationTarget :45–64`, `rebindInstance :2127–2352`, `graftImage :1856–2125`,
`token.hpp:50–65`, `r1_ast.hpp:13–54`, `resolve.cpp:413–764`, `checker.cpp:2520–2526`,
exhaustiveness message split, `ArenaManifold::release :1674–1766`, `markedRelocationSlots`
home, `intentionArgs` use-list, `pruneCursors`, `SubscriptAssignStmt` nonexistence,
`consumeWork` loop sites, `mapKeys` rank-only walk, Cpp→`bootstrap()` note,
`CellRef`-rides-`int64` wording). Remaining minors are wording nuances, non-blocking.

### architect — 2 MAJOR (both ACCEPTED, fixed in plan)

- **F1 image-cache ownership**: non-owning `ActorLineage.base` chain vs bounded image cache —
  plan now specifies `shared_ptr<const Manifold>` ownership + `ActorLineage` shared ownership
  (P29 row, Track 4D).
- **F2 deliberation vs `faultIntention` ordering**: plan now orders deliberation *before* any
  fault recording; re-arm replaces `faultIntention` entirely on match; `faultIntention` runs
  only when `selectClause` finds no untried arm, then the faults-cap ladder escalates (Track 4B).

### ergo — 2 MAJOR (both ACCEPTED, fixed in plan)

- **GoalPattern bare-`Ident` reinterpretation**: silent breaking change to the dominant
  plan-header idiom — plan now records the migration explicitly (`Work(v)`/reversed-order sites
  → `?v`/positional, `metaprogramming.md:2890,2894`) with scope rules (Track 3D item 3).
- **postfix `expr!` AST identity**: distinct `ExprKind::HardUnwrap` node specified, mirroring
  `SoftUnwrap` (Track 2C item, P33 row).

### zigzag — 2 MAJOR (both ACCEPTED, fixed in plan)

- **Z3-01 `CellRef` key persistence**: three sub-gaps now specified — (a) encoding channel:
  `CellRef` keys ride the `int64(cellRef)` slot channel with `refCell` marks (Track 1C item 5);
  (b) P16 twin-restatement sweep added to the promote path with home named
  (`relocation_marks.hpp` or zigzag helper, P37 row); (c) cell-typed values share the hole —
  same sweep covers them.
- **Z3-02 `Opt` encoding aliasing/precondition**: snapshot semantics (fresh `"Some"` term cell
  per materialization vs `writeValue` in-place mutation) + `ArenaManifold::link` displaces
  fan-in precondition specified (Track 3B item 3).

## Round 4 scope

All six lanes re-verify: writer (table repair), codebase (7 MAJOR fixes), architect, ergo,
zigzag (their findings' fixes); vortex re-checks for regressions introduced by this revision.
Codebase lane runs sharded again per user direction.
