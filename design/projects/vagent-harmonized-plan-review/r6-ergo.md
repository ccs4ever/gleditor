# Round 6 critique: PL Design & Ergonomics Expert (vagent-harmonization plan)

**Repo root**: `/data/git/gleditor-restore/.worktrees/metacircular-compiler` — all paths below are
relative to it.

**Target**: `design/vagent-harmonization-and-missing-features-implementation-plan.md`

**Cross-checked against**: `apps/common/xanadu/vagent/{checker,parser,decls,compiler,executor}.cpp`,
`apps/common/xanadu/vortex/{vortex_stdlib,vortex_core,vortex_vm}.{cpp,hpp}`,
`apps/common/xanadu/vagent/lineage.cpp`, `design/vagent-agent-language.md` (§10.4, §12.3),
`tests/xuzz/vagent_{checker,lineage}_test.cpp`, and the R5 register (`r5-ergo.md`,
`r5-disposition.md`).

Tally: 0 BLOCKING, 1 MAJOR (R5 MAJOR residual — the bridge's execution half), 4 MINOR (all new or
narrowed); the R5 carried-minor bundle persists unchanged (non-blocking, §4).

______________________________________________________________________

## 1. R5 MAJOR Re-Check — CellRef producibility bridge: **PARTLY RESOLVED**

Track 1C item 5's first bullet (plan lines 249–263) is now a **named mechanism, not a
disjunction** — every load-bearing claim verifies:

- **Allowlist cite exact**: `checker.cpp:3474–3476` is literally the import gate —
  `imported.path == "std:agent" || "std:goal" || "std:meta"`, refusal at `:3479`. The clause's
  "which today admits only `std:agent`/`std:goal`/`std:meta`" is verbatim-accurate.
- **§10.4 cite exact**: `agent-language.md:1992–1996` is the `std:zigzag` signature block —
  `make_cell(text: Str): CellRef` (`:1992`), `resolve_dim(name: Str): CellRef` (`:1996`), plus
  `text_of`/`set_text`/`set_value` (`:1993–1995`) and `promote` (`:1997`). The six names the clause
  registers match the module's exports one-for-one.
- **Gap is real**: `checker.cpp` contains zero `zigzag` references; `Checker::function` (`:898`)
  carries signature blocks only for `std:agent`/`Clock`/`Schedules`/`Logging`/`Accepts`/
  `std:goal`/`std:hypertime`/`std:meta`. Telling detail: the `std:hypertime` block (`:1042–1082`)
  is itself unreachable today — `import std:hypertime` fails the same allowlist, and the
  `*qualifier == "std:hypertime"` escape (`:1053`) can never match since qualifiers are single
  `Identifier` tokens (no `:` in `identifierPart`, `lexer.cpp:22–25`). Confirmed live:
  `VagentCheckerTest.MicroVersionTypeCheckingAndIsolation` fails today with `UnknownName` on
  `parent`/`is_ancestor_of`/`depth` — the hypertime table is dead code pending P38, which is the
  correct template shape (import-scan + name dispatch inside `function()`) but not a working
  precedent.
- **`spawn image` mislabel gone**: plan `:912` reads `spawn image(root: CellRef | MicroVersion) ->
  Result<ActorPid, ActorError>` — `CellRef` is the input, `ActorPid` the result; the parenthetical
  no longer lists it as a producer.
- **`CellRef <: Cell`, no narrowing**: consistent with `subtype` (`:694–699`, name-equality +
  Event inheritance only) and `compatible`'s fall-through (`:739`). `validateType` scalars
  (`:754–757`) indeed lack `"CellRef"`; the `"CellRef"` string at `:2520–2526` is a dead allowlist
  entry — all as the clause states.

**Residual → MAJOR-1 (§3)**: the clause names the *checker* half of the bridge (allowlist arm +
signature rows) and itself concedes "there is no zigzag signature table **or dispatch** in the
vagent frontend today, and **no track schedules one**" — yet schedules only the table. The
lowering/dispatch half of my R5 option (a) is still homeless, and the `make_cell` name collision
with `std:meta`'s landed verb set is unspecified on both sides of the boundary.

## 2. Other R5 Items — Verification

- **V restriction — coherent.** `V ∈ {Str, Int, Float, Bool}` (plan `:281–288`) is exactly the
  scalar variants of `CellValue = variant<string,double,int64_t,bool>` (`vortex_core.hpp:30` —
  verified); `Float` is now admitted (zigzag MINOR-3 resolved). With no cell-typed `V`, K-only
  type-directed `*_ref` dispatch suffices — the `(K,V)` explosion Z5-01 feared is gone.
  `MicroVersion`/`Cell`/`CellRef` values rejected `TypeMismatch`.
- **Track 4C `*_ref` dispatch — coherent surface.** Track 4C item 5 (`:894–896`) mirrors Track 1C
  item 5 bullet 2 (`:267–273`) verbatim in mechanism: same trigger ("when the checker's `K` is
  `CellRef`"), same four ops (`set_ref`/`get_ref`/`has_ref`/`keys_ref`), same "never the generic
  `CellValue` path". P37 row (`:1094`) agrees. The ops are new `buildMapModule` siblings —
  `vortex_stdlib.cpp:7429–7497` is already in Track 1C's Target Files.
- **`planBindings`-absent citation — fixed.** Plan `:736–737` now cites "the same visibility rule
  the `planBindings`-absent case already implements, `checker.cpp:3359–3363`" — verified:
  `:3359–3363` is the `else` arm populating `env` with every `target->parameters` entry under its
  declared name (vs the restrictive `Ident`-list arm at `:3344–3358`). Correct analogue.
- **Unwrap consumer work — substantially fixed.** Track 2B item 5 (`:481–487`) now states the
  landed `Unary`-spelling unwrap typing (`checker.cpp`) and emit cases (`compiler.cpp`) for
  *postfix* forms are retired/migrated, prefix `!` generation typing retained
  (`checker.cpp:2197–2208` — verified: `!` on `Opt` unwraps, on `Str`/`List` generates), and
  "Track 4C item 1 owns the emit-side migration." Residual nit → MINOR-3.
- **New citations spot-verified**: `lineage.cpp:149–152` early-returns `restateRefSlots` before
  the `markedRelocationSlots` sweep at `:186` (accurate); `vortex_stdlib.cpp:7298` repoints
  inside `zzPromote` before any restate could run (accurate); `vagent_checker_test.cpp:1800`
  (`goal Compute(n: Int)` + bare `plan compute for Compute`, `case ?n` arm) and
  `vagent_lineage_test.cpp:652` (`goal Keep(v: Int)` + `plan p for Keep`) live sites confirmed;
  spec cite upgraded to §12.3 (`agent-language.md:2321`, `plan survey for Survey` at `:2421`,
  2-ary `Survey` read by name at `:2423–2431`) — accurate.
- **`parser.cpp:657–660`** — `planBindings` is set only inside `if (accept(OpenParen))`;
  absent-parens leaves it `nullopt`. The `G`/`G()`/`G(?x,…)` trichotomy is faithful to the code.

## 3. New Findings

### MAJOR-1 — (R5 MAJOR residual) The bridge schedules the checker half only; `std:zigzag`
execution dispatch is acknowledged absent yet owned by no track, and `make_cell` collides with
`std:meta`

The clause prescribes "add `std:zigzag` to the checker import allowlist **and** register its
exported signatures … in the checker signature/builtin table." Both halves verify as the right
*checker* mechanism (`Checker::function`'s import-scan + name-dispatch blocks are the template).
But "producible" for P37's test row ("`CellRef` keys survive `promote` via `refCell` marks",
plan `:1057`) means *executable* vagent source, and the execution half is missing everywhere:

- **No dispatch path exists or is scheduled.** `decls.cpp`'s meta-verb machinery is the only
  module-call route in the frontend: `isMetaVerb` (`decls.cpp:260–311`) hard-codes ~50 names and
  `metaVerbNameOf` (`:313–322`) mints `meta:<verb>` host steps that `executor.cpp:835`
  (`verb.starts_with("meta:")`) dispatches through `MetaRuntime`. There is no `zigzag:` prefix,
  no zigzag verb set, and no qualified-call lowering — the scalar `Compiler` refuses non-`run`
  calls outright (`compiler.cpp:1155–1158`) and `Field` callees never reach `emitBuiltinCall`.
  Track 4E item 3 (`:977`) schedules exactly this kind of lowering for hypertime calls; no
  equivalent item exists for zigzag — the asymmetry is the tell.
- **The `#ZZ_*` ops cannot run under the VM anyway.** `buildZigzagModule` mints them as
  `OpcodeKind::Nop` (`vortex_stdlib.cpp:5944–6015`) and `executeOpcodeBody` treats `Nop` as a
  no-op (`vortex_vm.cpp:2139–2141`); they execute only inside `VortexStdLib::call`'s host-side
  `#ZZ_` dispatch (`:2899–3012`), which nothing in the vagent execution path invokes (the module
  is exercised today only via `h.stdlib.call("std:zigzag/make_cell", …)` in
  `vortex_stdlib_test.cpp:1158`). So "lower to the module op" is not a free ride — it needs a
  real dispatch substrate (host-verb routing to `VortexStdLib::call`/`zz*`, or real opcode
  bodies), which no track names.
- **`make_cell` collides with `std:meta` on both sides of the boundary.** Checker side: the
  `metaCallable` block (`checker.cpp:1098–1182`) precedes any appended zigzag block, so under
  `import std:meta` + `import std:zigzag`, unqualified `make_cell(x)` resolves to `Cell` —
  zigzag's `CellRef` signature is reachable only alias-qualified (`import std:zigzag as zz` +
  `zz.make_cell`) or in zigzag-only programs. The shadowing/qualification rule is unstated.
  Runtime side: `make_cell` is already in `isMetaVerb` (`decls.cpp:301`), and `metaVerbNameOf`'s
  `Field` arm (`:319–321`) matches `callee.text` **without checking the qualifier** — a
  `zz.make_cell`/`std:zigzag`-qualified call would mint a `meta:make_cell` host step, silently
  routing the wrong module (accidentally right-shaped for `make_cell` — `executor.cpp:1078–1092`
  mints a fresh cell — but wrong for the contract). `resolve_dim`, `text_of`, `set_text`,
  `set_value`, `promote` are not meta verbs and have *no* route at all: they fall to ordinary
  call handling and die at the scalar compiler's refusal.
- **The register row can't hold the fix.** P37 Files Touched (`:1094`) lists `vortex_core.*`,
  `vortex_stdlib.cpp`, `checker.cpp`, `compiler.cpp`, `lineage.hpp`, `relocation_marks.hpp` —
  no `decls.cpp`, no `executor.cpp`, the two files any verb-style dispatch must touch.

Net: post-clause, `Map<CellRef,V>` is *checkable* but the admitted key type is still not
producible in runnable source for 5 of the 6 named signatures — the exact "declarable-but-
uninhabitable" failure the clause says it cures, one layer down.

**Fix (one clause in Track 1C item 5, mirrored in the P37 row):** name the dispatch half.
E.g., "`std:zigzag:*` calls lower to `zigzag:<name>` host steps minted beside `metaVerbNameOf`
(`decls.cpp`) and dispatched in `executor.cpp` beside the `meta:` arm onto `VortexStdLib::call`/
the `zz*` API — `metaVerbNameOf`'s `Field` arm becomes qualifier-aware so `make_cell` cannot
cross-route; unqualified `make_cell` under both imports resolves to `std:meta` (`Cell`), the
`CellRef` form requires `std:zigzag`-alias qualification" — and add `decls.cpp`/`executor.cpp`
to P37's Files Touched. (The `std:hypertime` precedent is the *checker* template only; its own
lowering is Track 4E item 3 — a zigzag analog belongs in the same slot.)

### MINOR-1 — §10.4 signature types don't fit the checker type vocabulary

`set_value(cell: CellRef, value: CellValue)` names `CellValue` — not a vagent type
(`validateType` scalars `:754–757` lack it); `promote(root, budget): Result<MicroVersion,
ZigzagError>` names `Result`/`ZigzagError`, likewise absent. The checker-side encoding is
derivable (`any` or a scalar union for `value`; `Opt<MicroVersion>` per the `std:hypertime:parse`
precedent at `:1080–1081`) but unstated — one clause pins it.

### MINOR-2 — `V`-restriction enforcement site unnamed

"`CellRef`/compound values rejected with `TypeMismatch`" (plan `:287`) doesn't say where: the
`Map` arm of `validateType`, the `Map`-literal inference beside the `K` allowlist
(`checker.cpp:2520–2527`), or annotation validation. The `K`-narrowing cites `:2520–2526`; `V`
needs its parallel site named (or the rule is ambiguous between literal and annotation paths).

### MINOR-3 — (R5 MINOR-2 residual, narrowed) Track 4C item 1's case list still omits the unwrap
kinds

Track 2B item 5 now retires postfix-unwrap typing/emit and names "Track 4C item 1" as emit
owner — but 4C item 1 (`:883–885`) enumerates only `Index`, `Map`, `SafeNav`, `Coalesce`,
`Tuple`, `MicroVersionLiteral` "(and `Range`/`While`/`For`/`ForBelieves` per scope)".
`HardUnwrap`/`SoftUnwrap` are absent, so `opt?`/`opt!` still land on the `default:` refusals
(`compiler.cpp:1250–1252, 1923–1925`) under a literal track-follow. One word in the 4C list
closes it.

### MINOR-4 — Bridge clause wording

"…so without this clause `Map<CellRef,V>` stays declarable-but-uninhabitable — without this the
admitted key type is unproducible and the whole persistence machinery unreachable" states the
same justification twice in one sentence, and "declarable-but-uninhabitable" is now imprecise
(post-clause the type is checkable; the unreachability moved to dispatch — see MAJOR-1). Cosmetic.

## 4. Unresolved R4/R5 Items (carried, non-blocking)

- **Bool-guard residual** (plan `:706–708`): "decide whether to enforce `value.name == "Bool"` or
  document the permissive semantics" still doesn't say what a non-`Bool` guard *does* at runtime.
- **`case Pattern` arm-local scoping uncited**: `armEnv = copyEnvironment(env, …)` per arm
  (`checker.cpp:3369`) still unreferenced — a future "fix" could scope-merge header/arm bindings.
- **Positional-migration test assertions**: `Work(p2999…p0)`/`Work(missing)` exercised name-keyed
  lookup + `UnknownName` (`checker_test.cpp:900–914`); expected post-migration diagnostics
  (`TypeMismatch`, not `UnknownName`) remain unstated.
- **`for (Ident,Ident)` `_`/Map-only restriction** (`:534–536`): still generic "`coll`"; landed
  requires `names.size()==2` → Map (`checker.cpp:2739–2756`).
- **`spawn image` `as "worker"` clause** (`:916–918`): doc-sync covers the grant form only;
  `missing-features.md:403`'s naming survives or not is unstated.
- **Slice node-vs-type criterion** (`:537–539`): "the checker types `Index` with a `Range` index"
  still doesn't say whether `coll[r]` with `r: Range`-typed variable slices.
- **`G()` vs arity** (R5 MINOR-1): arguably resolved — "the arity rules … apply only to the
  parenthesized form" (`:733–734`) now reads `G()` as the 0-ary parenthesized pattern;
  "bind *no* parameters" phrasing still echoes landed hide-behavior but the arity sentence pins
  the diagnostic. Downgraded to wording residue.

## 5. Verdict

The R6 revision lands every verification target: the bridge is a named mechanism with exact,
verified citations (`checker.cpp:3474–3476`, `agent-language.md:1992–1996`); the `spawn image`
mislabel, the `Cell`/`CellRef` narrowing rule, the `V` scalar restriction, the `*_ref` dispatch
mirror, the `planBindings`-absent citation, and the unwrap consumer-work pointer are all correct
against live code. What remains is the other half of the same bridge my R5 fix option (a)
required: the plan itself concedes "no zigzag signature table **or dispatch** … and no track
schedules one," then schedules only the table — leaving `resolve_dim`/`text_of`/`set_text`/
`set_value`/`promote` with no execution route (the `#ZZ_*` ops are `Nop`-in-VM, host-call only),
`make_cell` cross-routing to `meta:make_cell` through the qualifier-blind `metaVerbNameOf`, an
unstated checker shadowing rule under dual imports, and P37's file list unable to hold the fix.
One clause — name the dispatch path and the `make_cell` collision rule, add `decls.cpp`/
`executor.cpp` to P37 — closes it; the MINORs are precision pins.

VERDICT: REVISE
