# Round 5 critique: PL Design & Ergonomics Expert (vagent-harmonization plan)

**Repo root**: `/data/git/gleditor-restore/.worktrees/metacircular-compiler` — all paths below are
relative to it.

**Target**: `design/vagent-harmonization-and-missing-features-implementation-plan.md`

**Cross-checked against**: `apps/common/xanadu/vagent/{parser,checker}.cpp`,
`tests/xuzz/vagent_{checker,lineage,executor}_test.cpp`, `design/vagent-agent-language.md` (§9.4,
§10.4–10.5), `design/vagent-metacircular-missing-features.md` (§6.4), and the R4 register
(`r4-ergo.md`, `r4-disposition.md`).

Tally: 0 BLOCKING, 1 MAJOR, 2 MINOR (1 new + 1 downgraded R4-MAJOR residual); 7 carried minors
from R3/R4 remain unresolved (non-blocking, listed in §4).

______________________________________________________________________

## 1. R4 MAJOR Re-Check — absent-parens `GoalPattern`: **RESOLVED**

Track 3D item 3 (plan lines 709–716) now carries the missing clause, and every load-bearing claim
verifies against live code:

- **"bare goal name with no argument list keeps the landed behavior — every goal parameter stays
  visible inside arms under its declared name"** — accurate. `parser.cpp:657–660` sets
  `planBindings` only inside `if (accept(OpenParen))`, so `for G` leaves it absent; the checker
  `else` arm at `checker.cpp:3359–3363` (inside the cited `3345–3363` span) populates `env` with
  every `target->parameters` entry under its declared name. Reading A (status quo) is now explicit.
- **Live sites verified**: `vagent_checker_test.cpp:1800–1807` (`goal Compute(n: Int)` +
  `plan compute for Compute`, `case ?n` arm), `vagent_lineage_test.cpp:652,655` (`goal Keep(v: Int)`
  + `plan p for Keep`), `vagent-agent-language.md:2421` (`plan survey for Survey` — `Survey` is
  2-ary per `:2384`, body reads `target_id`/`location` by name at `:2423–2431`), plus `:2435`
  (`Reach(location: Point)`, uses `location`) and `:2444` (`KeepCharged(floor: Float)`). The
  "dominant header idiom" claim is accurate — bare `for G` is pervasive across the suite.
- **`G()` distinction stated**: "present-but-empty parens bind *no* parameters" — matches landed
  `parser.cpp:658` (empty-but-present vector) → zero params enter `env`. The only live `G()` site,
  `vagent_executor_test.cpp:4312–4313` (`goal Guard()` + `plan cautious for Guard()`), is nullary
  and unaffected either way.
- **Arity rule scoped**: "applies only to the parenthesized form" (line 715–716) — the
  `TypeMismatch` arity diagnostic (lines 719–720) can no longer be read as firing on bare `for G`.
  The three forms (`G`, `G()`, `G(?x, Some(?y), _)`) are now distinguished.

Residual edge → New MINOR 1.

## 2. §8 Row Re-Checks

- **P35 row (line 1071) — accurate.** "`MatchArm` `Block` bodies landed — bare-`Expr` arm bodies
  residual (Track 2C item 3, `parser.cpp:1369`)" verifies: `parser.cpp:1369` is
  `arm->children.push_back(block())` — `block()` only; spec §6.4 EBNF
  (`missing-features.md:455`) allows `"=>" (Expr | Block)`. Track 2C item 3 (lines 497–499) states
  the same residual. Consistent, no overclaim.
- **P33 row (line 1069) — substantially fixed.** Files Touched now includes `checker.cpp` and
  `compiler.cpp`, and the supersession is scoped to *postfix* forms with prefix `!` retaining
  `Unary "!"` + generation typing (`checker.cpp:2197–2208`). Residual: the two executable track
  texts still don't name the consumer work → New MINOR 2 (downgraded from R4 Finding 2).
- **P36/P37/P38 rows** — consistent with their tracks; P37 row mirrors the four-part CellRef spec.

## 3. New Findings

### MAJOR-1 — CellRef producibility bridge unspecified; `spawn image` yields `ActorPid`

Track 1C item 5's first bullet (plan lines 249–257) correctly identifies the type-system gaps
(`validateType` whitelist `checker.cpp:754–757`, `Cell`↔`CellRef` non-unification
`checker.cpp:694–699`) and specifies `CellRef <: Cell` plus "production is the `std:zigzag`
constructor surface (`make_cell`, `resolve_dim`, and `spawn image` results yield `CellRef`-typed
values)". The subtype direction is right (`CellRef <: Cell` lets `Cell`-typed parameters accept
`CellRef` arguments while `Cell` never narrows — `compatible` at `checker.cpp:719–745` confirms
`Cell`→`CellRef` fails via `subtype`). But the *production* half does not survive contact with the
frontend:

- **`std:zigzag` is not importable in vagent.** The checker whitelists exactly `std:agent`,
  `std:goal`, `std:meta` (`checker.cpp:3474–3476`); `import std:zigzag` dies at `:3479` with
  "module loading is not available". There is no `std:zigzag` signature table, no qualified-call
  arm, and no executor dispatch — `checker.cpp` contains zero zigzag references; the meta verbs are
  hard-coded `metaVerb` strings (`executor.cpp:836–1124`). Track 1B's "LANDED" `zz*` primitives
  (`vortex_stdlib.hpp:347–353`) are the C++ `std::optional` API consumed by lowering, not a
  user-callable module. No deliverable in any track adds the import arm, signature table, or
  lowering — yet P37's own test row (line 1036, "`CellRef` keys survive `promote` via `refCell`
  marks") requires producing `CellRef` keys in vagent source.
- **Every reachable producer types `Cell`, which cannot narrow to `CellRef`.** The `std:meta`
  builtins a user can actually call — `make_cell` (`checker.cpp:1137` → `Cell`), `dim_named`,
  `head_of`, `var_of`, `grab_of`, `step_of`, `module_named`, `symbol_named`, `plan_named`,
  `code_named`, `build_fragment`, `agent_cell`, `program`, `clauses_of` (`:1104–1153`) — all
  return `Cell`/`Opt<Cell>`/`List<Cell>`. Under "`Cell` never narrows implicitly", `let k: CellRef
  := make_cell(0)` fails today and keeps failing unless a signature is re-typed; `Map<CellRef,V>`
  would be declarable (post-`validateType` fix) but uninhabitable — the exact "unproducible" failure
  the clause claims to cure. The only `any`-typed escape (`value_of`, `checker.cpp:1123`) launders
  `Cell`→`CellRef` through `compatible`'s `any` arm (`:720–722`) — an undocumented backdoor, not a
  production path. Goal/event params typed `Cell` and `adopt`/`emit` payloads circularly need a
  `CellRef` expression first.
- **`spawn image` does not yield `CellRef`.** The plan's own Track 4D item 1 (line 891) fixes the
  signature `spawn image(root: CellRef | MicroVersion) -> Result<ActorPid, ActorError>` — it
  *consumes* `CellRef` and returns an `ActorPid` (cf. landed `ExprKind::Spawn` → `Agent`,
  `checker.cpp:2828–2833`). Listing it as a `CellRef` producer is factually wrong and, worse,
  `spawn image`'s `CellRef` arm is itself dead without the missing production bridge.
- The coherent design does exist one document over: `vagent-agent-language.md` §10.4 specifies
  `def make_cell(text: Str): CellRef` and `def resolve_dim(name: Str): CellRef` (`:1992–1996`). So
  the *language* story is sound — but this plan, which enumerates every file a feature touches,
  names a surface with no scheduled path into the checked language.

**Fix (one clause in Track 1C item 5, mirrored in the P37 row):** name the bridge. Either (a)
schedule `import std:zigzag` — whitelist arm at `checker.cpp:3474–3476`, the §10.4 signature table,
and qualified-call lowering/dispatch (the `std:hypertime` precedent at `checker.cpp:1042–1082` +
Track 4B lowering is the template) — or (b) re-type the reachable `std:meta` producer signatures
(`make_cell`, `dim_named`, `head_of`, `var_of`, `grab_of`, `step_of`, … at `checker.cpp:1104–1153`)
from `Cell` to `CellRef` (safe under `CellRef <: Cell`) and correct the parenthetical to drop
`spawn image` (or state it as a `CellRef` *consumer*). Until then "the admitted key type is
unproducible" remains true.

### MINOR-1 — `G()` vs the arity rule on N>0 goals: "binds no parameters" is readable two ways

Plan lines 714–716: "distinct from `G()` — present-but-empty parens bind *no* parameters … The
arity rule below applies only to the parenthesized form." `G()` *is* a parenthesized form, so the
strict reading is 0 pattern args vs N params → `TypeMismatch` on N>0 (consistent with the arity
rule); the landed reading is hide-all-params (`checker.cpp:3344–3358` iterates zero names). The
phrasing "bind *no* parameters" echoes the landed behavior and could be implemented either way.
Zero live `G()`-on-N>0 sites (the sole `G()` use, `executor_test.cpp:4313`, is nullary), so risk is
low — one clause ("`G()` is the 0-ary parenthesized pattern; arity-checked like any pattern
list") closes it.

### MINOR-2 — (R4 Finding-2 residual) Track texts still omit the unwrap-kind semantic consumers

P33's register row now schedules `checker.cpp`/`compiler.cpp`, but the executable tracks were not
updated: Track 2B item 5 (lines 467–470) lists only `ast_clone.cpp`/`r1_ast.cpp`/`resolve.cpp`
coverage for `HardUnwrap`/`SoftUnwrap`; Track 4C item 1's pending-case list (lines 864–866) names
`Index`, `Map`, `SafeNav`, `Coalesce`, `Tuple`, `MicroVersionLiteral` "(and `Range`/`While`/`For`/
`ForBelieves` per scope)" — `SoftUnwrap`/`HardUnwrap` absent, so `opt?`/`opt!` would hit the
`default:` refusals (`compiler.cpp:1250–1252, 1923–1925`); Track 3B item 2 (lines 588–590) still
marks unwrap typing "LANDED" citing the `Unary`-spelling sites (`checker.cpp:2359–2398`) without
noting the re-point to the new kinds. The register row carries the files, so this is a
track-level completeness nit, not a scheduling hole — but a track-following implementer can still
miss the arms.

______________________________________________________________________

## 4. Unresolved R4 Items (carried, non-blocking)

- **Wrong landed-behavior citation — STILL PRESENT** (plan line 718): "(same rule as the landed
  `Ident`-list case)". The landed `Ident`-list case is *restrictive* — only listed names enter
  `env` (`checker.cpp:3344–3358`); "unbound params remain visible" matches the *absent*-
  `planBindings` case (`:3359–3363`). Now worse: the `Ident`-list mechanism itself is being
  replaced by positional `TermPattern`s, so the cited analogue is being deleted. Cite the absent
  case.
- **Bool-guard residual half-specified** (lines 689–691): "decide whether to enforce
  `value.name == "Bool"` or document the permissive semantics" still doesn't say what a non-`Bool`
  guard *does* at runtime if documented.
- **`case Pattern` arm-local scoping not restated**: landed `armEnv = copyEnvironment(env, …)`
  per arm (`checker.cpp:3369`) still uncited — a future "fix" could scope-merge header/arm
  bindings.
- **Positional-migration test assertions unspecified**: `Work(p2999…p0)`/`Work(missing)` exercised
  name-keyed lookup + `UnknownName` (`checker_test.cpp:900–914`); under `?v` positional form the
  migrated tests' expected diagnostics (`TypeMismatch`, not `UnknownName`) are unstated.
- **`for (Ident,Ident)` `_`-wildcard + Map-only restriction** (lines 517–519): still generic
  "`coll`"; landed requires `names.size()==2` → Map (`checker.cpp:2739–2756`).
- **`spawn image` `as "worker"` clause** (lines 895–897): doc-sync note covers the grant form only;
  `missing-features.md:403`'s `as "worker"` naming survives or not is unstated.
- **Slice node-vs-type criterion** (lines 521–524): "the checker types `Index` with a `Range`
  index" still doesn't say whether `coll[r]` with `r: Range`-typed variable slices (node-directed
  vs type-directed).

______________________________________________________________________

## 5. Verdict

The R4 MAJOR is genuinely resolved: the absent-parens clause is spec-faithful, correctly cites the
landed `planBindings`-absent path, distinguishes `G`/`G()`/`G(pats…)`, scopes the arity rule, and
all cited live sites verify. The P35 row fix is accurate. One new MAJOR emerged in the other lanes'
new content: the CellRef story specifies validatable types and type-directed lowering but its
production clause names `std:zigzag` — a module the vagent checker rejects at import and for which
no signature table, lowering, or track deliverable exists — while every reachable producer types
`Cell` (non-narrowing) and `spawn image` factually returns `ActorPid`, not `CellRef`. `Map<CellRef,
V>` remains declarable-but-uninhabitable until the bridge is named; P37's CellRef-key tests cannot
be written as specified. Fix is one clause (pick the `import std:zigzag` schedule or the `std:meta`
re-typing, and correct the `spawn image` parenthetical).

VERDICT: REVISE
