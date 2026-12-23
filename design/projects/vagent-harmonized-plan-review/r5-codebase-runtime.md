# Round 5 critique: Codebase Expert — VORTEX/ZIGZAG RUNTIME + STDLIB IMAGE + PROPOSAL REGISTER

**Reviewer**: Codebase Expert shard critic, Round 5
**Target Document**: `design/vagent-harmonization-and-missing-features-implementation-plan.md`
(1119 lines, post-mdformat canonical)
**Repo root**: `/data/git/gleditor-restore/.worktrees/metacircular-compiler` — all paths below are
relative to that root.

**Scope**: R4-fix verification (M-R4-01, m-R4-01, m-R4-02), anchor verification of all NEW spec
content added after the R4 read (Track 1C item 5 four-part `CellRef` spec, Track 3D absent-parens
clause, P33/P36/P37/P38/P29 §8 row extensions, Track 2B `goalKind`), and a file-existence/mechanism
re-scan of every §8 register row named in the brief.

Tally: 0 BLOCKING, 0 MAJOR, 2 MINOR.

______________________________________________________________________

## R4-fix verification (all three landed correctly)

- **M-R4-01 (§8 P35 `MatchArm` overclaim)** — RESOLVED. P35 row (`:1071`) now reads "`MatchArm`
  `Block` bodies landed — bare-`Expr` arm bodies residual (Track 2C item 3, `parser.cpp:1369`)".
  Verified: `parser.cpp:1369` is `arm->children.push_back(block())` inside the `match … with`
  arm loop, and `block()` demands `{` (`parser.cpp:1009`,
  `expect(TokenKind::OpenBrace, "'{' before a body")`). Consistent with Track 2C item 3
  (`:497–499`), which still lists bare-`Expr` bodies as residual.
- **m-R4-01 (P38 range)** — RESOLVED. P38 row (`:1074`) now cites
  `vortex_stdlib.cpp:7511–7625`. Verified: `hyperLca` opens at `:7511`, `hyperChildren` runs
  `:7614–7625` — the range now covers all four store-membership impls.
- **m-R4-02 (P36 Files-Touched)** — RESOLVED. P36 row (`:1072`) now lists `ast_clone.cpp`,
  `r1_ast.hpp`, `r1_ast.cpp` alongside `parser.cpp`/`ast.hpp`/`checker.cpp`/`resolve.cpp`; all
  exist under `apps/common/xanadu/vagent/`.

## NEW spec-content anchor verification (Track 1C item 5, four-part `CellRef`)

Every code anchor in doc `:241–278` re-verified against live code:

- `checker.cpp:2520–2526` — map-literal key allowlist admits exactly
  `{Str, Int, Cell, CellRef, MicroVersion, Bool}` (`"CellRef"` at `:2522`). `"CellRef"` occurs
  nowhere else in `checker.cpp`/`compiler.cpp`/`parser.cpp`/`resolve.cpp` — the "dead allowlist
  string" / "no builtin produces it" claim holds.
- `checker.cpp:754–757` — `validateType`'s `scalars` whitelist literal; `"CellRef"` absent, and
  the `require(scalars.contains … || user || arity != 0 || codeArity, UnknownName, "unknown
  type …")` at `:767–768` does reject it as an unknown annotation. Claim accurate.
- `checker.cpp:694–699` — `subtype` is name-equality plus `Event` special cases only;
  `Cell`↔`CellRef` cannot unify through `compatible` (`:739` falls through to `subtype`).
- `std:zigzag` production surface — `make_cell`/`resolve_dim` are real exports
  (`vortex_stdlib.cpp:5952`, `:6000`); `spawn image` is the pending P29/P38 op and the whole
  bullet sits under "Specify:", so the `CellRef`-typed-yield claim is spec direction, not a
  code claim — acceptable.
- `std:map:set_ref`/`get_ref`/`has_ref`/`keys_ref` — confirmed absent from
  `vortex_stdlib.{cpp,hpp}` (zero grep hits); correctly spec-not-code.
- `relocation_marks.hpp:80–86` — `refCell` (scalar-cell mint + `markCellRelocation`, whose
  `arena.link` into `d.mesh.relocation` is at `:74`; `cellRelocationDimension =
  "d.mesh.relocation"` at `foreign_op_handle.hpp:24`). `:43–44` is verbatim "Integer shape
  alone does not declare a reference." Both exact.
- `vortex_stdlib.cpp:3926–3930` — `valueCell` (`}` at `:3930`); writes via `writeValue` with no
  relocation mark — "unmarked" accurate.
- `vortex_stdlib.cpp:3074–3082` — `#MAP_SET` block; `CellValue key`/`CellValue val` args at
  `:3077–3080`. Exact.
- `lineage.cpp:184–186` — inside `restateRefSlots` (`:129–188`, anon namespace): the
  `markedRelocationSlots` restate loop. Exact.
- `vortex_stdlib.cpp:6846–6857` — `exportImageToStore`'s `restateOrder`/`setValue` restate
  loop + physical-head check. Exact.
- `vortex_stdlib.cpp:7267–7300` — `zzPromote` signature `:7267–7268` through `}` `:7300`; ends
  `repointCurrentVersion` + `return promoted->version.str()` (`:7298–7299`) with no
  twin-map/`setValue` restate — the claimed gap is real.
- `manifold.hpp:154` — `inline constexpr CellRef ephemeralBit = 0x8000'0000U;` in
  `apps/common/xanadu/zigzag/manifold.hpp`. Exact.
- `vortex_core.hpp:30` — `CellValue = variant<string,double,int64_t,bool>`; no `CellRef`
  alternative. Exact.
- "already linked by both `lineage.cpp` and `vortex_stdlib.cpp`" — `#include
  "common/xanadu/relocation_marks.hpp"` at `lineage.cpp:16` and `vortex_stdlib.cpp:24`.

## NEW spec-content anchor verification (Track 3D absent-parens, Track 2B, P33)

- `parser.cpp:657–660` — the `if (accept(OpenParen))` plan-parameter block; absent parens
  leaves `planBindings` nullopt. Exact.
- `checker.cpp:3345–3363` — the `if (decl.planBindings)` / `else` block; the else (`:3359–3363`)
  is the absent-parens path binding every goal parameter by declared name. Exact.
- `checker_test.cpp:1800` — `tests/xuzz/vagent_checker_test.cpp:1800` is
  `goal Compute(n: Int) perform`. Exact (doc's `n:Int` elides the space).
- `lineage_test.cpp:652` — `tests/xuzz/vagent_lineage_test.cpp:652` is
  `"goal Keep(v: Int) maintain { holds believes flag() from self }\n"`. Exact.
- `agent-language.md:2421` — `design/vagent-agent-language.md:2421` is `plan survey for Survey
  {` — the line anchor is correct, but see m-R5-01 for the section label.
- `ast.hpp:234–236` — `target` (`:234`), `goalKind` (`:235`, `std::optional<GoalKind>`),
  `planBindings` (`:236`). `goalKind` exists exactly as claimed (Track 2B item 4 + P36 row).
- `checker.cpp:2197–2208` — prefix `!` `Unary` typing block (Opt unwrap / `Str` / `List`
  generation), matching Track 2C item 7's "Tier-3 generation" wording. Exact.
- Track 3D supporting cites re-verified: `resolve.cpp:850–858` (`DeclKind::Plan` walks
  `planArms`), `checker.cpp:1677–1689` (`condition` — reports only non-comparison `Bool`,
  silent on non-`Bool`, matching the "RESIDUAL gap" wording), call sites `:3366`/`:3391`,
  `parameters.find(name)` `:3349–3357`, nullary-goal `InvalidPosition` diagnostic text
  verbatim at `:3372–3374` inside the cited `:3368–3393` arm loop,
  `missing-features.md:485–487` (§6.1 "bare identifiers represent nullary tags or
  constructors"), `missing-features.md` §7.2 EBNF (`GoalPattern`/`TermPattern` at `:591–592`),
  `metaprogramming.md:2890,2894` (both `plan … for Wait(w)` bare-identifier sites).

## §8 register re-scan (extended rows)

Every file named in P29, P33, P36, P37, P38 exists:

- **P29** `:1065`: `adapter.cpp` (`apps/common/xanadu/vagent/adapter.cpp`), `main.cpp`
  (`apps/vagent/main.cpp`), `executor.cpp`, `mesh_actor.hpp`/`mesh_actor.cpp`,
  `worker_context.hpp`, `vortex_host.cpp` — all present; mechanism claims (`MeshActorRuntime::
  spawn` authorizer, `ActorGrant`, `ActorLineage`, bound-store threading, `mayPromote`) match
  R4-verified anchors.
- **P33** `:1069`: `token.hpp`, `lexer.cpp`, `parser.cpp`, `ast.hpp`, `ast_clone.cpp`,
  `r1_ast.hpp`, `r1_ast.cpp`, `resolve.cpp`, `checker.cpp`, `compiler.cpp` — all present (but
  see m-R5-02 on the `:2297` label).
- **P36** `:1072`: `decls.cpp`, `executor.cpp`, `meta.cpp`, `parser.cpp`, `ast.hpp`,
  `ast_clone.cpp`, `r1_ast.hpp`, `r1_ast.cpp`, `checker.cpp`, `resolve.cpp` — all present;
  `parser.cpp:656–660` (`identifierList()` at `:659`), `ast.hpp:234–236`,
  `checker.cpp:3349–3357` re-verified exact.
- **P37** `:1073`: `vortex_core.hpp`/`vortex_core.cpp` (`d.left`/`d.right` mint `:73–74`),
  `vortex_stdlib.cpp`, `checker.cpp`, `compiler.cpp` (`:1250–1252`/`:1923–1925` R4-verified),
  `lineage.hpp` (`kGenesisDimensionNames` `:46–53`, `"d.left"`/`"d.right"` `:51–52`),
  `relocation_marks.hpp` — all present. `restateRefSlots` vagent-local cite
  `lineage.cpp:129–188` exact; omitting `lineage.cpp` from Files-Touched is consistent with
  the stated sweep home (`relocation_marks.hpp`) since `seedProgramImage` already restates via
  `restateRefSlots` (`:295`,`:355`,`:486`) — the gap is `zzPromote` in `vortex_stdlib.cpp`,
  which is listed.
- **P38** `:1074`: `token.hpp`, `lexer.cpp`, `chronofilade.hpp`
  (`apps/common/xanadu/enfilade/chronofilade.hpp`), `vortex_stdlib.cpp`, `compiler.cpp` — all
  present; `:7511–7625` fix confirmed above.

## MINOR

- **m-R5-01 — Track 3D absent-parens clause pairs "spec §9.4" with a §12.3 line.** Doc `:711`
  cites "spec §9.4 `agent-language.md:2421` `plan survey for Survey`". The line anchor is
  correct (`design/vagent-agent-language.md:2421` = `plan survey for Survey {`), but that line
  sits in "## 12. Worked examples / ### 12.3" (`:2220`,`:2321`), not §9.4. §9.4 is "Multi-arm
  plans, lowered (P36)" (`:1896`) and its own absent-parens example is `plan Step for Goal` at
  `:1901`. Section label and line number disagree by ~520 lines; the underlying claim (spec uses
  bare `plan P for G`) is true under either referent. FIX: cite `:1901` for §9.4, or relabel the
  section (§12.3 / "worked examples").
- **m-R5-02 — P33 row mislabels `checker.cpp:2297` as "Unary-spelling unwrap typing".** Doc
  `:1069` groups `checker.cpp:2188,2197,2297` as "the landed `Unary`-spelling unwrap typing …
  for the *postfix* forms". `:2188` is `ExprKind::Unary "?"` (postfix `expr?`,
  `parser.cpp:1167`) and `:2197` is `ExprKind::Unary "!"` — but `:2297` is the
  `ExprKind::Binary "?"` case: the `scan subject with body` / precedence-3 `?` operator
  (`parser.cpp:1409`, `binaryOperator` `:51–52`), which expects a `Str` subject
  (`expectType(left, named("Str"))`) — scan typing, not unwrap typing. The same sentence then
  retains `:2197–2208` for prefix `!`, so `:2197` appears in both the superseded and retained
  lists. The cites are real `?`/`!` typing sites relevant to P33's sigil disambiguation (the
  "`?`-trap" the row itself names), but the "Unary-spelling unwrap typing" descriptor is
  inaccurate for `:2297`. FIX: either drop `:2297` from the unwrap-typing list or reword to
  cover the binary `?`/scan typing site explicitly.

## Cross-checks re-run (spot)

- `condition` non-`Bool` permissiveness confirmed (`checker.cpp:1683–1687` only rejects
  non-comparison `Bool`; no `Bool` requirement) — Track 3D's "RESIDUAL gap" wording accurate.
- `parser.cpp:1369` + `block()` `:1009` re-confirmed for the P35/Track-2C-item-3 consistency.
- `zzPromote` (`:7268–7300`) confirmed to lack any `setValue`/twin-map restate; only call site
  of `harvestRelocationTargets` in-tree is `lineage.cpp:264` (`seedProgramImage`) — consistent
  with the Track-1C residual framing.
- `CellRef` produceability: no `Type{"CellRef"}`/`named("CellRef")` anywhere in the vagent
  frontend; `validateType` rejects the annotation — "unproducible and unreachable" claim holds.

VERDICT: CONVERGED — all three R4 findings landed correctly and every new-spec anchor verifies
exact or within ±1 line; two minor citation-label nits remain (agent-language.md §9.4 vs :2421
section mismatch; P33's "Unary-spelling unwrap typing" label covering the Binary-`?` scan site
at checker.cpp:2297). No blocking or major issues.
