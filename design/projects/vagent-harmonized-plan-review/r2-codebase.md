# Round 2 critique: Codebase Expert (`r2-codebase.md`)

**Review Target**: `design/vagent-harmonization-and-missing-features-implementation-plan.md`\
**Repo root**: all paths below are relative to the worktree root
(`/data/git/gleditor-restore/.worktrees/metacircular-compiler`).\
**Basis**: live tree at HEAD `0a9369ff` ("vagent: WIP metacircular compiler, inlang frontend, own
stdlib"), which has already landed most of what this plan specifies.

`Tally: 1 BLOCKING, 3 MAJOR, 4 MINOR.`

______________________________________________________________________

## 1. Round 1 Finding Disposition

- **`MAJOR-CODE-01` (MAJOR) — PARTLY.** The doc was re-anchored per R1
  (`vortex_stdlib.hpp:420–445,510`, `vortex_stdlib.cpp:4760–4850`), but commit `0a9369ff` has since
  implemented `std:env`, `std:io`, `std:map`, `std:hypertime` outright, so the corrected anchors are
  stale again. Actual decls: `vortex_stdlib.hpp:355–419` (env/io/map/ hypertime sections),
  `cliArgs_` at `:646`, `setArgs` at `:356`, and the four builders are the last entries of
  `moduleBuilders_` (`:605–627`). Impls: `vortex_stdlib.cpp:7303–7426` (env/io), `7499–7727`
  (hypertime), `3677–3841` plus `buildMapModule` at `7429` (map).
- **`MAJOR-CODE-02` (MAJOR) — RESOLVED.** The doc now names `SystemDimensions`, `initGenesis()`, and
  `kGenesisDimensionNames`. Moreover `d.left`/`d.right` already exist: `vortex_core.hpp:58–59`,
  minted at `vortex_core.cpp:73–74`, registered in `lineage.hpp:51–52`.
- **`MAJOR-CODE-03` (MAJOR) — RESOLVED.** §6.1 lists the 9 compiler-pass files and §6.3 lists `mind`
  \+ `arbitration`; the disk holds exactly those 11 `.vagent` files under
  `apps/common/xanadu/vagent/stdlib/` (verified by `ls`).
- **`MAJOR-CODE-04` (MAJOR) — PARTLY.** The doc cites `decls.cpp:1984` and `resolve.cpp:391–682`.
  Reality: the proposed guard `if (!decl.body && decl.planArms.empty())` is already live at
  `decls.cpp:2067`, and the multi-arm lowering loop is at `decls.cpp:2085–2104` (`buildPlanArm` at
  `1223–1297`). `Resolver::walk` handles every new `ExprKind` (`resolve.cpp:413` onward); the
  `DeclKind::Plan` arm walk is at `resolve.cpp:850–858`, not `763–785`.
- **`MINOR-CODE-01` (MINOR) — PARTLY.** The doc cites `lexer.cpp:267–339`; `Lexer::punctuation()`
  now spans `lexer.cpp:281` onward (microversion scan at `377–392`).
- **`MINOR-CODE-02` (MINOR) — PARTLY.** The doc cites
  `r1_ast.cpp:78–270, 272–425, 480–505, 543–565`; actual: `marshalAstToR1` `78` onward,
  `unmarshalR1ToAst` `325` onward, `marshalDeclToR1` `517` onward, `unmarshalR1ToDecl` `659` onward
  (planArms marshal at `587–610`, unmarshal at `705–724`).
- **`MINOR-CODE-03` (MINOR) — RESOLVED.** The doc no longer mis-cites `vortex_vm.hpp` for `Find`;
  Track 3A cites `vortex_vm.cpp:1898–1937`, which covers the `ByteAt` (`1888–1918`) and `StrSlice`
  (`1919–1948`) bodies — both already 1-based.
- **`MINOR-CODE-04` (MINOR) — PARTLY.** Track 3C now cites `checker.cpp:2050–2120`; the actual
  `ExprKind::Match` infer plus exhaustiveness check is `checker.cpp:2531–2618`. Still wrong,
  differently.
- **`MINOR-CODE-05` (MINOR) — RESOLVED.** Track 4D cites `executor.cpp:1433–1477, 3423–3440`; the
  actual spawn verb is `executor.cpp:1435–1485` and the outbox dispatch is `3426–3440`. Accurate.

______________________________________________________________________

## 2. Findings

### 1. (§3.2, lines 344, 358) `ast.cpp` / `exprKindName()` are hallucinated

**Problem:** Track 2B lists `apps/common/xanadu/vagent/ast.cpp:40–120` as a target file and
deliverable 4 says "In `ast.cpp`, add string mappings for all new `ExprKind` variants in
`exprKindName()`." Neither exists: `ast.cpp` has never existed in this repository's history
(`git log --all -- apps/common/xanadu/vagent/ast.cpp` is empty; the vagent directory contains only
`ast.hpp` plus `ast_clone.cpp/.hpp`), and `exprKindName` appears nowhere in the tree. The kind-tag
mapping the deliverable wants already lives in `r1_ast.cpp` (the `kindTag` strings around
`r1_ast.cpp:80–260`) and the kind vocabulary array in `r1_ast.hpp:20–55`; both already contain
`"match"`, `"match.arm"`, `"safenav"`, `"coalesce"`, `"map"`, `"tuple"`, `"pattern.*"`,
`"lit.microversion"`, `"plan.arm"`.

**Evidence:** `ls apps/common/xanadu/vagent/` shows no `ast.cpp`; `grep -rn exprKindName apps/`
returns zero hits; `r1_ast.cpp` maps `ExprKind::Match` to `"match"`, `SafeNav` to `"safenav"`,
`Coalesce` to `"coalesce"`, `Map` to `"map"`, `Tuple` to `"tuple"`, `MicroVersionLiteral` to
`"lit.microversion"` (marshal side), and the unmarshal side round-trips them.

**Fix:** Delete the `ast.cpp` target-file entry and deliverable 4, or retarget them at
`r1_ast.cpp`/`r1_ast.hpp`, which are already updated — mark that work done.

### 2. (§2.1–2.4, lines 126–281) Phase 1 substrate already implemented; stale anchors

**Problem:** Every Track 1 deliverable describes work commit `0a9369ff` has already landed, with
pre-WIP line anchors and signatures that diverge from what shipped.

**Evidence:**

- `std:env` exists: `setArgs`/`args()`/`envArgs()`/`envGetVar()` declared at
  `vortex_stdlib.hpp:355–361`, `buildEnvModule` at `vortex_stdlib.cpp:7324`, registered in
  `moduleBuilders_` (`hpp:605–627`). The plan cites `hpp:420–445` (now `std:gc`/`std:ui`/
  `std:nav`/`std:bridge` decls) and `cpp:4760–4850` (actual env/io impls `7303–7426`).
- `std:io` exists with exactly the planned exports `read_file`, `read_stdin`, `print`, `eprint`, the
  64 MiB cap, and `consumeWork` fuel (`vortex_stdlib.cpp:7345–7426`, `hpp:363–367`, builder `7391`).
  The plan's `Result<Str, IoError>` return type does not exist — the shipped API is
  `std::optional<std::string>`.
- `cliArgs_` exists at `vortex_stdlib.hpp:646` (plan: "add at :510"); `setArgs` is already wired in
  `apps/vagent/main.cpp`.
- `boundStore_` is already a mutable `xanadu::Store *` (`vortex_stdlib.hpp:645`) with
  `setBoundStore`/`boundStore()` accessors (`:254–257`) — Track 1B deliverable 1 is done.
- `zzMakeCell`/`zzTextOf`/`zzSetText`/`zzSetValue`/`zzResolveDim`/`zzPromote` exist at
  `vortex_stdlib.hpp:347–353` with `std::optional` returns — the plan's
  `Result<CellRef, ZigzagError>` signatures (mandated by the R1 m-01 disposition) are not what
  shipped (see Finding 5).
- `zzCloneToChain` already appends via the rank tail on both `d.clone` and `d.spin`
  (`vortex_stdlib.cpp:6366–6382`) — the 2-degree fix is done (plan cites `5087–5099`).
- `zzPromote` already passes `extraRoots` (the `d.dims` head, the `mesh.relocation` target, and
  `shadowOrder()`) and calls `boundStore_->repointCurrentVersion(promoted->version)`
  (`vortex_stdlib.cpp:7268–7300`).
- `std:map` BST is implemented: `createMap` mints `"map"` (`vortex_stdlib.cpp:3677`), `mapKeyCell`
  descends `d.left`/`d.right` with `compareCellValues` type-aware ordering (`3679–3705`), `mapSet`
  performs the same descent with `+d.step` splicing (`3707–3815`), `mapGet`/`mapHas` reuse
  `mapKeyCell` (`3822–3841`), and `buildMapModule` exports `create/set/get/has/keys/len`
  (`7429–7497`). The plan cites `2650–2695`/`2785–2791`.
- `std:hypertime` exports `lca`, `path`, `is_ancestor_of`, `depth`, `jump_ancestor`, `parent`,
  `next`, `children`, `branch`, `branch_letters`, `latest`, `head`, `heads`, `repoint_head`,
  `to_str`, `parse` (`vortex_stdlib.cpp:7511–7725`, builder `7680`).
- `d.left`/`d.right` exist in `SystemDimensions` (`vortex_core.hpp:58–59`) and are minted in
  `initGenesis` (`vortex_core.cpp:73–74`) — Tracks 1C/1D substrate is done.

**Fix:** Re-baseline §2 as verify/already-landed or strike the completed deliverables; re-anchor any
residual work (e.g., map-key deletion, `write_file` absence audit) to current line numbers;
reconcile the `Result<>` versus `std::optional` signature divergence explicitly — the shipped API is
the de facto contract (Finding 5).

### 3. (§3.1–3.3, §4.1–4.2) Frontend, AST and semantic work already landed

**Problem:** Tracks 2A–2C and the semantic sub-phases 3.1–3.2 describe adding tokens, `ExprKind`s,
`PlanArm`, `planArms`, parser productions, checker cases, and resolver coverage that commit
`0a9369ff` already contains. Every cited anchor is pre-WIP.

**Evidence:**

- `token.hpp:50–64` already has `KwMap`, `KwMatch`, `KwWith`, `KwDefault`, `KwCase`, `Ellipsis`,
  `FatArrow`, `QuestionDot`, `DoubleQuestion`, `At`, `MicroVersionLiteral`, `LogicVariable`,
  `Question` (plan cites `token.hpp:15–55`). `token.cpp` was rewritten: `isKeyword` is gone,
  `isReservedWord` at `token.cpp:8–77` already lists `map`, `match`, `with`, `case`, `default` (plan
  cites `token.cpp:20–95`).
- `lexer.cpp:281` onward `punctuation()` already emits `Ellipsis`, `DoubleQuestion`, `QuestionDot`,
  `FatArrow`, `MicroVersionLiteral` (`377–392`), and `At`; `allowScan_` no longer exists anywhere in
  `parser.cpp`.
- `ast.hpp`: `ExprKind` already contains all 12 proposed variants (`:92–103`), `struct PlanArm`
  exists at `:196–201`, and `Decl::planArms` is at `:239`. The plan cites `ast.hpp:38–95` (actual
  `38–104`), `:177–185` for `PlanArm` (actual `196–201`; `:183` is `struct Contract`), and
  `:208–245` for `Decl` (actual `227–251`).
- `parser.cpp` already implements: multi-arm plans with terminal-`default` enforcement
  (`Parser::plan` `650–728`, arms at `687–714`), `pattern()` (`882`), match/match-arm (`1330–1374`),
  `Map {}` literals (`1375–1400`), `scan subject with { }` (`1401–1413`), postfix `?.`/`?`
  (`1159–1170`), `??` (`1093`), and `@` literals (`907`, `1295–1297`).
- `checker.cpp` already implements: literal-0 rejection via `DiagnosticCode::InvalidPosition` plus
  "Index 0 is invalid in 1-based indexing" (`1571`, `2330`), `Index` place/infer (`1568`, `2326`),
  `SafeNav` to `Opt<U>` (`2359–2375`), `Coalesce` (`2376–2398`), `Map` synthesis including
  bidirectional `Map {}` (`2496–2530`), `Match` plus exhaustiveness (`2531–2618`),
  `MicroVersionLiteral` to `MicroVersion` (`3098`), unary `?`/`!` unwraps, `MicroVersion` ordered
  comparisons, plan-arm checking including the nullary-goal diagnostic (`3368–3393`), and the
  `tab_end` builtin (`1034`).
- `resolve.cpp` `walk` covers all new kinds (`413` onward) and `DeclKind::Plan` walks `planArms`
  (`850–858`).
- `ast_clone.cpp:59–66` deep-clones `planArms`.
- `r1_ast.cpp` marshals/unmarshals `planArms` and every new `ExprKind`; `r1_ast.hpp` registers the
  kind tags.
- `decls.cpp` lowers multi-arm plans to `Name`/`Name$k` clauses on `+d.clause` (`2062–2106`) via
  `buildPlanArm` (`1223–1297`) — Track 5.2 deliverable 1's lowering half is done.
- `vortex_vm.cpp` `ByteAt`/`StrSlice` are 1-based closed-interval with negative indexing
  (`1888–1948`), including the `end == start - 1` empty-slice edge.

**Fix:** Mark Tracks 2A–2C and the landed portions of §4 as done; re-scope remaining work to what is
genuinely unimplemented — see Finding 4.

### 4. (§5.1–5.5) Pending lowering anchors stale; Track 4B describes finished work

**Problem:** The genuinely pending Phase-4 items — executor arm deliberation, lowering of
`ExprKind::Index`/`Map`/`SafeNav`/`Coalesce`/`Tuple`/`MicroVersionLiteral`, the `spawn image`
`MicroVersion` overload, and hypertime call lowering — carry pre-WIP line numbers, and Track 4B
deliverable 1 asks for a `decls.cpp` change that already exists.

**Evidence:**

- `decls.cpp:2067` already contains the exact proposed guard
  `if (!decl.body && decl.planArms.empty())`; the `DeclKind::Plan` case with the `Name$k` arm loop
  is `2062–2106` (plan cites `1979–2000`). `buildPlanArm` is at `1223–1297`, not `1268–1301`.
- The executor intention loop runs `3208–3347`; the `!ok` failure site is `3272–3274`
  (`faultIntention(intention, "body")` at `3273`). Arm deliberation is genuinely NOT implemented:
  the intention `tried` field is minted empty (`meta.cpp:1446`) but nothing in `executor.cpp` ever
  writes it; `MetaRuntime::selectClause` has exactly one call site, `adoptGoal` at `meta.cpp:1395`,
  always with an empty tried-set `{}`; no `m_arm`/ `cp_arm`/`vm.cut(cp)` speculation exists anywhere
  in `apps/`. The mechanism is still needed — but the deliverable should note the tried-set is
  currently write-only-never.
- `MetaRuntime::selectClause` is `meta.cpp:1273–1348` (`tried.contains(clause)` at `1330`);
  `MetaRuntime::validate` cited as `490–623` actually spans `506–712`.
- `compiler.cpp` is the scalar-subset `Compiler`. `preflight` (`427–1260`) default-refuses at
  `1250–1252`; `emitValue` (`1647–1927`) has cases only for `Identifier`, `Fail`, `Unary`, `Binary`,
  `Block`, `Field`, `Record`, `Cells`, `Let`, `If`, `Match` (`1863–1896`, already implemented),
  `Static`, `Code`, `Call`, `Splice` — `Index`, `Map`, `SafeNav`, `Coalesce`, `Tuple`, and
  `MicroVersionLiteral` all fall to `default:` at `1923–1925`. Track 4C's "add
  `case ExprKind::Index:` to `preflight()` (around line 770) and `emitValue()` (around line 1739)"
  cites lines that now sit inside the `Match` preflight arm and the `Binary` arm; the real insertion
  points are the `default:` arms at `1250` and `1923`. Track 4A's `1540–1640, 1850–1920` and Track
  4E's `1650–1700` are likewise stale.
- `vortex_stdlib.cpp:4850–4960` (Tracks 1D/4E hypertime) — actual hypertime section is `7499–7727`.
- `arena_manifold.cpp:2097–2100` (extraRoots link-dropping site) — the discovery walk is
  `arena_manifold.cpp:1815–1826`; `:2097–2100` is now inside cell minting.
- `spawn image(CellRef | MicroVersion)` is correctly pending — zero `Microversion`/ `MicroVersion`
  references in `adapter.hpp/.cpp` or `executor.cpp`; the `spawn` verb (`executor.cpp:1435–1485`)
  binds only member cells.

**Fix:** Re-anchor all Phase-4/5 targets to current lines; split Track 4B deliverable 1 into
"already landed (`decls.cpp:2062–2106`)" versus "pending (executor tried-set deliberation, `m_arm` +
`vm.cut(cp_arm)` at `executor.cpp:3272–3274`)"; state explicitly that the scalar `Compiler` refuses
the new constructors at `compiler.cpp:1250–1252` and `1923–1925`, so Tracks 4C/4E must add real
cases at those `default:` arms (or in the successor emitter), not patch the cited lines.

### 5. (§2.2, lines 169–176) Shipped primitive signatures diverge from the `Result<>` spec

**Problem:** Track 1B deliverable 1 specifies `make_cell(text: Str) : Result<CellRef, ZigzagError>`,
`text_of(cell) : Result<Str, ZigzagError>`, and
`promote(root, budget: Opt<Int>) : Result<Str, ZigzagError>` (the R1 m-01 disposition). The shipped
API uses `std::optional` throughout: `zzMakeCell(std::string_view) -> std::optional<CellRef>`,
`zzTextOf(CellRef) -> std::optional<std::string>`,
`zzPromote(CellRef, std::optional<std::size_t>) -> std::optional<std::string>`
(`vortex_stdlib.hpp:347–353`, impls `vortex_stdlib.cpp:7225`, `7229`, `7268`). No `ZigzagError` type
is involved. An implementer following the plan literally would mint a second, conflicting API.

**Evidence:** `vortex_stdlib.hpp:347–353` quoted above; `grep -rn "ZigzagError" apps/` finds no such
type in the zigzag/vagent headers the plan targets.

**Fix:** Either amend the plan to record `std::optional` as the landed contract, or file the
`Result<>` migration as explicit residual work — do not leave both specifications live.

### 6. (§4.1 lines 514–516, §4.2 line 531, §7.1) E-code diagnostics do not exist

**Problem:** Deliverables prescribe emitting diagnostics `E101`, `E105`, `E310`, `E313`, `E315`
(also at §1.1 line 114, §3.1 line 316, and the §8 register). The codebase's diagnostic taxonomy is
the `DiagnosticCode` enum (`Lexical`, `Syntax`, `InvalidIdentifier`, `DuplicateName`, `UnknownName`,
`TypeMismatch`, `InvalidPosition`, `ImpureCondition`, `MissingDeadline`, `InvalidDeclaration`,
`Unsupported`) plus free-text detail — there is no E-code scheme anywhere in `apps/`; the strings
appear only in design docs. The equivalent checks already ship under different codes: literal-0 →
`InvalidPosition` (`checker.cpp:1571`, `2330`), exhaustiveness → `TypeMismatch` with "Non-exhaustive
match; missing variants:" (`2588`, `2608`, `2613`), nullary-goal → `InvalidPosition` with "Cannot
match pattern on nullary goal; use where or default" (`3373`).

**Fix:** Either specify the mapping (E-code → `DiagnosticCode` + message) or drop the E-code labels
in favor of the existing enum; the §7.1 test matrix should name `DiagnosticCode` values, not
E-codes.

### 7. (§2.3, lines 225–229) `mapKeyCell` fuel deliverable is moot

**Problem:** Deliverable 8 says to "centralize cycle fuel deduction (`consumeWork()`) strictly
inside `mapKeyCell` to eliminate duplicate fuel accounting in `mapGet` and `mapSet`." The shipped
`mapSet` (`vortex_stdlib.cpp:3707–3815`) performs its own `d.left`/`d.right` descent and never calls
`mapKeyCell`; `mapGet`/`mapHas` do call it (`3822–3841`). `consumeWork` already sits inside both
descent loops — there is no double counting to eliminate because `mapSet` was not built on
`mapKeyCell`.

**Fix:** Reword to "fuel is deducted per descent step inside `mapKeyCell` and `mapSet`", or drop the
deliverable; if unification is desired, make `mapSet` reuse `mapKeyCell` and say so explicitly.

### 8. (scattered anchors) Residual line drift on already-landed items

**Problem:** Several corrected R1 anchors are themselves stale post-`0a9369ff`:

- `vortex_core.hpp:34–57` for `SystemDimensions` — actual `:35–60`; `left`/`right` sit at `:58–59`,
  outside the cited range.
- `vortex_core.cpp:31–72` for `initGenesis` — actual `:32–75`; the `d.left`/`d.right` mints are at
  `:73–74`, outside the cited range — the plan's own target lines are excluded.
- `lineage.hpp:46–52` for `kGenesisDimensionNames` — actual `:46–53`, and `"d.left"`/ `"d.right"`
  are already present at `:51–52`.
- `token.cpp:20–95` — the file is ~120 lines and the keyword table is `isReservedWord` at `:8–77`.
- `lexer.cpp:267–339` — `punctuation()` runs `281` onward.
- `ast.hpp` sub-anchors — `PlanArm` "at `:183`" is actually `:196–201` (`:183` is
  `struct Contract`); `Decl` `:208–231`/`:208–245` is actually `:227–251`; `ExprKind` `:38–95` is
  actually `:38–104`.
- `vortex_stdlib.hpp` sub-anchors — Module 10 `std:zigzag` decls `:317–330` are actually `:345–353`;
  map decls `:170–190` are actually `:369–398`; `boundStore_` `:505` is `:645`; `cliArgs_` `:510` is
  `:646`.

**Fix:** Sweep every `file:line` anchor in §2–§5 against the `0a9369ff` tree; where the cited work
is done, mark it done rather than re-anchoring a phantom task.

______________________________________________________________________

## 3. Verdict

`VERDICT: REVISE`

Round 1's four MAJORs were correctly remediated *in the document*, but the WIP commit `0a9369ff` has
since landed most of the planned C++/frontend/semantic work, leaving the plan describing completed
deliverables as pending — with systematically stale anchors, two signature divergences
(`std::optional` versus `Result<>`), one hallucinated file/function (`ast.cpp`/`exprKindName()`),
and a diagnostic-code taxonomy (`E1xx`/`E3xx`) the `DiagnosticCode` enum does not have. The
genuinely pending work — executor tried-set arm deliberation with `m_arm` + `vm.cut(cp_arm)`,
scalar-`Compiler` lowering for `Index`/`Map`/`SafeNav`/`Coalesce`/`Tuple`/`MicroVersionLiteral`, the
`spawn image` `MicroVersion` overload, and the Phase-5 `.vagent` migration — is real, but its
anchors must be re-based and the register should record what `0a9369ff` already shipped.
