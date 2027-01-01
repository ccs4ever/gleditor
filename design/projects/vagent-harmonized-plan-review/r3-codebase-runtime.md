# Round 3 critique: Codebase Expert — VORTEX/ZIGZAG RUNTIME + STDLIB IMAGE + PROPOSAL REGISTER

**Reviewer**: Codebase Expert shard critic, Round 3
**Target Document**: `design/vagent-harmonization-and-missing-features-implementation-plan.md`
**Repo root**: `/data/git/gleditor-restore/.worktrees/metacircular-compiler` — all paths below are
relative to that root; code verified at commit `0a9369ff`.

**Shard**: `vortex_stdlib.{cpp,hpp}`, `vortex_core.{hpp,cpp}`, `vortex_vm.{cpp,hpp}` (choice-stack
anchors only), `mesh_actor.{cpp,hpp}`, `stdlib_image.{hpp,cpp}`, `vortex_host.cpp`,
`arena_manifold.{hpp,cpp}`, `manifold.hpp`, `apps/vagent/main.cpp`, plus the §8 Proposal Register
(P26–P38) and the design-doc cross-references those anchors lean on. Frontend files
(`parser/checker/compiler/decls/ast/token/lexer/resolve/r1_ast`) were spot-checked only where a
runtime claim depends on them; the frontend shard owns their line-level audit.

Tally: 0 BLOCKING, 3 MAJOR, 14 MINOR.

______________________________________________________________________

## BLOCKING

None. Every cited symbol exists with the claimed signature and behavior: `ensureStdlib`
(`vortex_stdlib.cpp:1495`), `graftImage` (`:1856`), `rebindInstance` (`:2127`, `findDimension` +
`"missing d.params dimension"` refusal at `:2133–2135`), `graftDimension` (`:1811–1853`),
`persistRoutineBinding`'s lazy `d.params` mint (`:1700`), the `std:map` BST (`:3677–3856`,
`createMap`/`mapSet`/`mapGet`/`mapHas`/`mapKeys`/`mapKeyCell`, `writeValue` `:3744`,
`compareCellValues` `:99–139`), `#MAP_GET`'s `{}`-on-miss (`:3084–3091`), `zz*` impls
(`:7225–7300`), `zzPromote` (`:7267–7300`), `zzCloneToChain` rank-tail appends (`:6366–6382`),
`buildEnvModule`/`buildIoModule` (`:7324–7426`), `buildMapModule` (`:7429–7497`),
`buildHypertimeModule` + `hyper*` impls (`:7499–7725`), `exportImageToStore`'s twin-map +
`setValue` restate (`:6754–6758`, `:6764–6774`, `:6846–6857`), `SystemDimensions::left/right`
(`vortex_core.hpp:58–59`, minted `vortex_core.cpp:73–74`, registered `lineage.hpp:51–52`),
`CellValue` (`vortex_core.hpp:30` — confirmed no `CellRef` alternative), VM `choiceStack()`/`cut`
(`vortex_vm.hpp:249,270–271`; `vortex_vm.cpp:349–367`), `backtrack`'s `:330` cursor check and
`:340` `setCursorOpcode` redirect, nullopt-cursor `executeOpcodeBody` call sites
(`runPipeline` `:441–442`, `evaluateCondition` `:512–513`), `MeshActorRuntime::spawn`'s
authorizer + `programRef` check (`mesh_actor.cpp:145–193`, `:164`), `redispatch` `immutable`
(`:840`), `ActorLineage{base,reader}` non-owning (`mesh_actor.hpp:119–122`),
`WorkerContext(base, reader, bootstrap)` with no store parameter (`worker_context.hpp:59–64`),
`boundStore_` wired only at `vortex_host.cpp:162`, `Space::ownedManifold`
(`arena_manifold.hpp:87`), `base_` lifetime contract (`:324–327`, member `:855`),
`mark`/`release`/`discard`/`outstandingMarks` (`:746–760`), `consumeWork` throw (`:500`),
`link` displacement (`arena_manifold.cpp:1405–1435`), `release` mark rollback (`:1674–1766`),
`ephemeralBit` (`manifold.hpp:154`), `StdlibMode`/`setStdlibSource`
(`stdlib_image.hpp:24–46`), and `spawnSender`/`spawnRequest.programRef` (`main.cpp:272–292`,
`:280–288`). New-claim scrutiny all verified: `zzPromote` really does discard the `Promoted`
twin map (`promoted->arena`/`cells` consumed only by `restateRefSlots`/`restateScopeArms`,
`lineage.cpp:85–188`; `seedProgramImage` calls native `zigzag::promote` at `lineage.cpp:284`);
`ActorLineage.base`→`ArenaManifold::base_` is a genuinely non-owning chain with no shared owner;
`boundStore_` truly reaches only `primary_.stdlib` (the sole `setBoundStore` call in the tree);
`graftDimension`'s name-safe order and its split-registry twin-mint rationale are real
(`vortex_stdlib.cpp:1805–1853`).

## MAJOR

- **M-01 — `hyperChildren` is mischaracterized as a `path()`-prefix fallback.** Track 1D item 3
  (doc lines ~300–303) claims "the landed `hyperLca`/`hyperDepth`/`hyperJumpAncestor`/
  `hyperChildren` fall back to `path()` string-prefix approximations when store resolution fails
  (`vortex_stdlib.cpp:7511–7625`)". `hyperChildren` (`:7614–7625`) has no such fallback: it
  returns `{}` when `boundStore_` is null (`:7615`) and otherwise calls
  `Store::children` (`store.cpp:2066–2084`), which only emits candidate names (`next()`,
  `branch(ordinal)`) that `opsSpool.contains` verifies in *this* store — it fails closed and can
  never fabricate ancestry. Only `hyperLca` (`:7530–7543`), `hyperDepth` (`:7576`), and
  `hyperJumpAncestor` (`:7595–7599`) do name arithmetic. FIX: drop `hyperChildren` from the
  fallback list (note it already fails closed); keep the `indexOf`-or-`none` residual for
  `lca`/`depth`/`jump_ancestor`/`children` but state that `children` additionally needs only a
  bound-store guard, not de-approximation.

- **M-02 — "per spec §8.4" mis-cites the tripartite map-lookup rule, and overclaims spec coverage.**
  Track 3B item 4 (doc lines ~578–584) derives "bare `map[k]` and `map[k]!` are assertive (`V`),
  `map[k]?` is soft, only `map.get(k)` returns `Opt<V>`" from "spec §8.4". `§8.4` is *Precedence*
  (`vagent-agent-language.md:1368–1392`); the lookup rule actually lives at
  `vagent-agent-language.md:1506–1507` (grammar section) and names only `map[key]?`,
  `map[key]!`, `map.get(key)` — bare `map[k]` is unspecified there, and §10.5 (`:2024`) says only
  that `m[k]` lowers to `std:map:get`. The plan is *extending* the spec (bare `map[k]` → assertive
  `V`, narrowing the landed `Opt<V>` typing at `checker.cpp:2343–2345`) while citing it as
  authority. FIX: cite `vagent-agent-language.md:1506–1507`/§10.5 and mark the bare-`map[k]`
  assertive rule as a plan-level decision requiring spec sign-off, not a spec quotation.

- **M-03 — §8 Proposal Register "Files Touched" omits C++ files the plan itself requires.** The
  register rows (doc lines 1004–1016) are materially narrower than the Tracks' target files:
  - **P29** (`adapter.cpp`, `main.cpp`, `executor.cpp`) omits `mesh_actor.{hpp,cpp}` — the
    authorizer-issued attenuated sub-grant is `MeshActorRuntime::spawn`/`ActorGrant`
    (`mesh_actor.cpp:145–193`, `mesh_actor.hpp:60–74`), the `mayPromote` bit's stated home is
    `mesh_actor.hpp`, `ActorLineage` must gain shared ownership for the `shared_ptr<const
    Manifold>` cache (`mesh_actor.hpp:119–122` is raw pointers today), and Track 4D item 7's
    bound-store threading lands in `worker_context.hpp:59–64` + `mesh_actor.cpp:191–193,325–326`
    (the only `setBoundStore` call in the tree is `vortex_host.cpp:162`; no actor path receives
    it). `mesh_actor.*`/`worker_context.hpp`/`vortex_host.cpp` appear in *no* register row.
  - **P32** (`checker.cpp`, `compiler.cpp`) omits `vortex_stdlib.cpp` — the tripartite rule
    requires `#MAP_GET` to return the `none` term cell instead of `{}` (`:3084–3091`) and the
    `Opt` materialization/snapshot semantics interact with `writeValue`'s in-place mutation
    (`:3744`); a stdlib- or core-side helper is unspecified but cannot live in the two listed
    files alone.
  - **P36** (`decls.cpp`, `executor.cpp`, `meta.cpp`) omits `parser.cpp`/`ast.hpp`/
    `checker.cpp`/`resolve.cpp` — `GoalPattern` needs the `?v`-accepting grammar
    (`parser.cpp:656–660` uses `identifierList()` today), the `goalPattern` AST field
    (`ast.hpp:234–236` holds only `target`/`planBindings`), positional `TermPattern` typing
    (reconcile `parameters.find(name)` at `checker.cpp:3349–3357`), and resolver coverage.
  - **P37** (`vortex_core.hpp`, `vortex_stdlib.cpp`, `checker.cpp`) omits `vortex_core.cpp`
    (`d.height` mint beside `:73–74`), `lineage.hpp` (`kGenesisDimensionNames` `:51–52`),
    `compiler.cpp` (subscript lowering insertion points `:1250–1252`/`:1923–1925` per Track 4C),
    and whichever file absorbs the P16 twin-restatement sweep — `restateRefSlots` is
    vagent-local (`lineage.cpp:129–188`) and unreachable from `zigzag::vortex` without a shared
    home (`relocation_marks.hpp` or a zigzag helper); the plan does not name it.
  - **P38** (`token.hpp`, `lexer.cpp`, `chronofilade.hpp`) omits `vortex_stdlib.cpp` (the
    Track 1D store-membership residual rewrites `hyperLca`/`hyperDepth`/`hyperJumpAncestor`
    `:7511–7600`) and `compiler.cpp` (Track 4C/4E `MicroVersionLiteral` + hypertime lowering).
  - **P34** (`lexer.cpp`, `parser.cpp`, `compiler.cpp`) omits `token.hpp` (`TokenKind::DotDot`)
    and `token.cpp` (`and`/`or` reserved-word table `:8–77`; confirmed absent today).
  - **P27** (`vortex_stdlib.cpp`, `vortex_core.hpp`) and **P29** both gesture at the `mayPromote`
    capability bit on `ActorGrant` — assign one owner and list `mesh_actor.hpp`.
  - **Track 1E** (stdlib image parity, Invariant 5) has no owning proposal row at all despite
    spanning `vortex_stdlib.cpp` graft/rebind, vagent arena construction, and the test matrix.
    `ast_clone.cpp`, `r1_ast.{hpp,cpp}`, `resolve.cpp`, and `stdlib_image.cpp` likewise appear in
    no row though residual AST-node work (e.g. `HardUnwrap`) requires their coverage.
  FIX: extend each row's "Files Touched" to match the Tracks' target files (or add a
  cross-cutting infrastructure row covering Track 1E, the `mayPromote` bit, and bound-store
  threading) so a per-proposal file audit cannot miss required C++ edits.

## MINOR

- **m-01 — `compareCellValues` cited `:99–137`; function runs `:99–139`** (`return 0;` `:138`,
  `}` `:139`). FIX: cite `vortex_stdlib.cpp:99–139`.
- **m-02 — `vortex_stdlib.hpp:391–419` "std:hypertime decls" actually starts at `:400`.**
  `:391–398` are `std:map` `mapKeyCell` overloads; the hypertime comment is `:400`, decls
  `:401–419`. FIX: cite `vortex_stdlib.hpp:400–419`.
- **m-03 — "consumeWork(1) inside both descent loops (`:3686, 3715, 3737`)" cites a non-loop
  site.** Two descent loops exist — `mapKeyCell` (`:3685–3698`, fuel `:3686`) and `mapSet`
  (`:3736–3814`, fuel `:3737`); `:3715` sits in the empty-map `!rootNode` fast path, not a descent.
  FIX: cite `:3686` and `:3737` for the loops; mention `:3715` separately if wanted.
- **m-04 — "`mapGet`/`mapHas`/`mapKeys` iterate `d.left`/`d.right` descent and `+d.step`" is
  imprecise.** `mapKeys` (`:3844–3856`) walks only the `+d.step` rank via `rankAfter`; only
  `mapGet`/`mapHas` reach `d.left`/`d.right` descent, indirectly through `mapKeyCell`. FIX:
  reword to "`mapGet`/`mapHas` descend via `mapKeyCell`; `mapKeys` iterates `+d.step`".
- **m-05 — `#HYPER_*` dispatch cited `:3112–3197`; block runs `:3112–3202`** (`#HYPER_PARSE`
  `:3197–3201`, close `:3202`). FIX: cite `vortex_stdlib.cpp:3112–3202`.
- **m-06 — `zzPromote` cited `:7268–7300`; signature begins `:7267`**
  (`std::optional<std::string> VortexStdLib::zzPromote(...)`). FIX: cite `:7267–7300`.
- **m-07 — `graftDimension` cited `:1811–1852`; closing brace is `:1853`.** FIX: cite
  `:1811–1853`.
- **m-08 — hypertime export list cited `:7707–7722`; `reg*` calls run `:7709–7724`.** All sixteen
  symbols verified present. FIX: cite `vortex_stdlib.cpp:7709–7724`.
- **m-09 — `seedProgramImage` cited `lineage.cpp:241–343`; function ends `:357`** (twin map +
  fold walk + `restateScopeArms`/`restateRefSlots` calls `:353–355`, `return` `:356`). FIX: cite
  `lineage.cpp:240–357`.
- **m-10 — `relocationTarget` cited `relocation_marks.hpp:44–63`; function is `:45–64`** (doc
  comment `:43–44`). FIX: cite `:45–64`.
- **m-11 — Target-file ranges undershoot their functions.** `rebindInstance` cited `2127–2200`
  but runs to `:2352`; `graftImage` cited `1856–1900` but runs to ~`:2125` (mark commit +
  `rebindInstance` tail `:2120–2124`). FIX: cite `2127–2352` / `1856–2125` or mark ranges
  indicative.
- **m-12 — "either `graftImage()`s the image or `rebindInstance()`s an existing graft, under
  `StdlibMode::{ImageThenCpp, Image, Cpp}`" omits the `Cpp` path.** Under `StdlibMode::Cpp`,
  `ensureStdlib` calls `bootstrap()` directly (`vortex_stdlib.cpp:1520–1524`) — neither graft nor
  rebind runs. FIX: note `Cpp` → `bootstrap()`; graft/rebind cover the image modes only.
- **m-13 — `arena_manifold.cpp:1674–1765` is `ArenaManifold::release`, not "backtrack".** The
  prose "making `backtrack` release a mark older than `m_arm`" cites the right mechanism — the
  VM's `backtrack` invokes `arena.release(cp.mark)` (`vortex_vm.cpp:335`) and `release` is what
  touches `floors_`/`slots_` — but the named function is imprecise. FIX: say "`backtrack` →
  `ArenaManifold::release` (`arena_manifold.cpp:1674–1766`)".
- **m-14 — "per-chunk `consumeWork` fuel" over-generalizes `read_file`.** `ioReadFile` consumes
  once for the whole payload (`vortex_stdlib.cpp:7356`); only `ioReadStdin` is per-chunk
  (`:7377`). Both caps are 64 MiB (`:7347`, `:7366`). FIX: say "whole-file `consumeWork` for
  `read_file`, per-chunk for `read_stdin`".
- **m-15 — "lexicographical `Str`, numeric `Int64`, index `CellRef`" (doc line ~236) overstates
  the landed key space.** `CellValue` (`vortex_core.hpp:30`) has no `CellRef` alternative, so a
  `CellRef` key can only ride the `int64_t` slot — colliding with genuine `Int` keys (the doc's
  own residual concedes the discrimination hole). FIX: write "`Str`/`Int64`/`double`/`Bool`
  variants; `CellRef` keys ride the `Int64` channel pending the residual encoding".

______________________________________________________________________

## Cross-reference audit (all verified unless noted)

- `missing-features.md:485–487` — bare identifiers = nullary tags/constructors ✓;
  `:361,383–385` — `UnitCompiled`/`CompilationComplete(path, version)` two-field records ✓;
  `:582–592` — `PlanArm`/`GuardedArm`/`CaseArm`/`DefaultArm`/`GoalPattern` EBNF ✓;
  `:789` — `MapEntryList` EBNF ✓; `:1086` — Q3 sub-grant row ✓.
- `vagent-agent-language.md` — `:1341–1343` closed-interval/`text[2..-1]` ✓; `:1373–1387` the
  13-level §8.4 table (all levels match the doc's pinned list) ✓; `§10.5` `std:map`/`has` ✓;
  `§8.4`-for-map-rule ✗ (see M-02); `:1512` still shows `spawn image(@v, grant)` — consistent
  with the plan's own doc-sync note (line ~838).
- `vagent-language-harmonization.md:161` — capital-`S` `"Some"` functor/`+d.step` ✓ (and
  `:155–157` `T?`-rejection verified incidentally).
- `vagent-metaprogramming.md:2890,2894` — the two `plan … for Wait(w)` bare-`w` headers, exact ✓
  (`Work(v)` sites confirmed in `tests/xuzz/vagent_executor_test.cpp:2030–2031`,
  `vagent_checker_test.cpp:900,914`).

## New-claim scrutiny (all confirmed against live code)

- `shared_ptr<const Manifold>` cache: hazard is real — `ActorLineage.base` (`mesh_actor.hpp:120`)
  → `WorkerContext` ctor (`mesh_actor.cpp:191–193`) → `ArenaManifold::base_`
  (`arena_manifold.hpp:855`) is an unbroken non-owning chain; `Space::ownedManifold` (`:87`) is the
  right idiom; `Store::rebuildManifold` returns `Manifold` by value (`store.cpp:537`), so
  `unordered_map` rehash would move it — the doc's prescription is sound and currently
  unimplemented anywhere.
- `zzPromote` twin-map discard: confirmed — it returns only `promoted->version.str()`
  (`:7298–7299`); `Promoted{version,cells,arena}` (`arena_manifold.hpp:306–310`) is destroyed,
  so pairing `std:zigzag:promote` with `restateRefSlots` (`lineage.cpp:129–188`) cannot work as
  written; native `zigzag::promote` (`:284`) is the correct call.
- `CellValue`/`CellRef`: confirmed — `std::variant<std::string,double,std::int64_t,bool>`
  (`vortex_core.hpp:30`); `refCell` (`relocation_marks.hpp:80–86`) + `harvestRelocationTargets`
  (`:106–114`) are the established persistence channel the doc prescribes.
- `graftDimension` name-safe order: confirmed — system-name map `:1812–1834`, then
  `findDimensionByName` `:1848–1851`, then `findOrMintDimension` `:1852`; the twin-mint rationale
  is documented at `:1805–1810`.
- `boundStore_` host-only: confirmed — sole `setBoundStore` call is `vortex_host.cpp:162` on
  `primary_.stdlib`; `WorkerContext` has no store parameter and no `vagent`/`mesh_actor` code
  path calls it.
