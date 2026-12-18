# Round 3 critique: PL Design & Ergonomics Expert (vagent-harmonization plan)

**Repo root**: `/data/git/gleditor-restore/.worktrees/metacircular-compiler` — all paths below are
relative to it.

**Target**: `design/vagent-harmonization-and-missing-features-implementation-plan.md`

**Cross-checked against**:

- `design/vagent-metacircular-missing-features.md` (§6.1 pattern EBNF + binding rule, §7.2–7.3 plan
  EBNF/scoping, §8.4 map EBNF/tripartite lookup, §5.1/§9.4 `spawn image` syntax, Q3)
- `design/vagent-agent-language.md` (§8.3 indexing/slicing, §8.4 13-level precedence, §8.6 actions,
  §9.1 `Opt<T>` cell encoding, §10.5 `std:map:has`)
- `design/vagent-language-harmonization.md` (§4.3 precedence, loop ranges `start..end`)
- Implemented surface: `apps/common/xanadu/vagent/` (`token`, `lexer`, `parser`, `ast`, `checker`,
  `resolve`, `compiler` — WIP commit `0a9369ff`)

Tally: 0 BLOCKING, 2 MAJOR, 5 MINOR.

______________________________________________________________________

## 1. Round 2 Finding Dispositions

- **§2.1 `GoalPattern` no grammar/AST/binding deliverable — PARTLY.** Deliverables now exist:
  EBNF inlined at Track 2C item 2(a) (lines 440–441), `ExprPtr goalPattern` AST residual at Track
  2B item 4 (lines 418–423), positional `TermPattern` binding at Track 3D item 3 (lines 621–626).
  The core ask is met, but the binding rule still has material gaps — bare-`Ident` TermPattern
  reinterpretation, header-binding scope phrasing, param visibility, arity diagnostics — see New
  Finding 1.
- **§2.2 No Phase-2 grammar for `expr!`, `for(k,v)`, `coll[..]` — RESOLVED.** `TokenKind::DotDot`
  (line 384), postfix `expr!` (lines 462–464), `for (Ident, Ident)` populating `Expr::names` +
  resolver bindings (lines 465–467), slice via `DotDot` inside `Index` (line 468), `;` dropped from
  `PlanArmList` separators (lines 443–444), per-kind guard productions (lines 469–473), `MatchArm`
  `Expr | Block` bodies (lines 450–452), type-position `?` rejection (lines 474–476). All confirmed
  absent/present as described against `parser.cpp:656–660, 693–720, 882–949, 1090–1176,
  1330–1451`, `lexer.cpp:308–344`, `resolve.cpp:605–613`, `checker.cpp:2739–2756`. Residual: the
  postfix `!` AST identity is unspecified — see New Finding 2.
- **§2.3 `map[k]` typing contradiction — RESOLVED.** One tripartite rule now stated identically in
  Track 3B item 4 (lines 544–549) and Track 4C item 3 (lines 741–744), mirrored in Register P32
  (lines 966–968), and matches spec §8.4 (`missing-features.md:797–803`): bare `map[k]`/`map[k]!`
  assertive `V`, `map[k]?` soft `V`/`#Fail`, `map.get(k)` → `Opt<V>`; checker narrowing to `V`
  (`checker.cpp:2343–2345`) recorded as pending. Residual encoding nits → m-4.
- **§2.4 P34 operator inventory & 13-level precedence unowned — RESOLVED.** Track 2A item 6 (lines
  375–383) pins the spec §8.4 table verbatim — verified level-for-level against
  `vagent-agent-language.md:1373–1387` (including the spec's own duplicated `!` at level 12); item 7
  (lines 384–386) schedules `DotDot`, `and`/`or` reserved-word promotion, prefix-only `!`-cut; the
  landed `binaryOperator` divergence (`parser.cpp:43–78`: `&`=1, `?`=3, `|`/`??`=5, `to`=4) is
  recorded as pending correction with the `s ? e1 & e2` example. Register P34 (lines 972–975)
  updated.
- **§2.5 Guard/arm contexts inconsistent — RESOLVED.** Track 2C item 8 (lines 469–473) now states
  the production per declaration kind — `headerExpression()` for single-arm `plan… where` and `on
  Event where` (verified `parser.cpp:580, 663`), `expression()` for multi-arm `where`/`case` and
  `match` arm guards (`:705, 711, 1365`) — matching the landed code exactly; `MatchArm` `Expr |
  Block` body acceptance scheduled (lines 450–452 vs `parser.cpp:1369`). The divergence is
  principled (`{`-terminated guards cannot admit record literals without `t{...}` ambiguity) though
  the rationale is unstated — see m-5.
- **§2.6 Register P31 `E101` conflation — RESOLVED.** Register P31 (line 963) now reads
  "`InvalidPosition` on literal 0 (E101 alias), dynamic OOB → `#Fail`/`ContractViolation`".
- **§2.7 Slice edges unspecified — RESOLVED.** Track 3A item 4 (lines 515–518) adds
  `end < start - 1` → `#Fail` and negative-bound resolution `N + 1 + k` per spec
  `vagent-agent-language.md:1341–1343`.

### Minor dispositions (all RESOLVED)

- **m-1 `E<nnn>` codes unmapped — RESOLVED.** §4.1 diagnostic note (lines 491–496) declares `E101`/
  `E105`/`E310`/`E313`/`E315` stable doc aliases onto `DiagnosticCode` (`token.hpp:77–91` — all
  target enumerators exist); tests assert named codes. `E315`'s dual `InvalidPosition`/
  `TypeMismatch` mapping is loose but the landed nullary-goal diagnostic already uses
  `InvalidPosition` (`checker.cpp:3372`).
- **m-2 `?` disambiguation/trap — RESOLVED.** Track 2A item 4 (lines 364–371) now describes the
  landed mechanism (`?`+space → `Question` binary op at `parser.cpp:50–52`; postfix guarded by
  `!startsOperand(peek(1))` at `:1165`) and documents the `opt? - 1` scan trap.
- **m-3 `tab_end()` sequencing — RESOLVED.** Moved to Track 2A item 8 (lines 387–389) with the
  `checker.cpp:1034` builtin-table registration named; Track 3A item 5 (lines 519–520) cross-refs.
- **m-4 `;` arm separators — RESOLVED.** Track 2C item 2(b) (lines 443–444) drops `Semicolon` from
  the `PlanArmList` skip sets (`parser.cpp:693–695, 718–720`) to match spec `("," | "\n")*`.
- **m-5 `Map {}` no-context fallback — RESOLVED.** Track 3E item 2 (lines 562–564) makes
  context-free `Map {}` a type error instead of silent `Map<any,any>` (`checker.cpp:2502`).

All four R2 MAJORs and all five R2 MINORs are genuinely addressed in the text; the residuals above
are new edge cases, not regressions.

______________________________________________________________________

## 2. New Findings

### 1. (§4.2 lines 621–626) `GoalPattern` binding under-specified where it breaks existing code

**Problem:** The positional-`TermPattern` rule is now stated, but four edges remain unpinned:

1. **Bare-`Ident` TermPattern reinterpretation is unstated and unmigrated.** Spec §6.1
   (`missing-features.md:485–487`) fixes "bare identifiers represent nullary tags or constructors"
   — `?var` is the only binding form. Under that rule `plan direct for Reach(target)` parses
   `target` as a *nullary constructor pattern*, not a parameter-name binding: it matches only an
   argument equal to ctor `target` and binds nothing. Yet the landed name-keyed path
   (`parameters.find(name)`, `checker.cpp:3349–3357`) treats `Reach(target)` as "bind goal param
   `target`" — and that form is the *dominant existing idiom*: `vagent_parser_test.cpp:142`
   (`Reach(target)`), `:1079` (`Task(id)` used in a `where` guard), `vagent_decls_test.cpp:93`,
   `vagent_executor_test.cpp:282` (`Pick(n)`), `:2030–2031` (`Work(v)` in guards),
   `vagent_checker_test.cpp:900–914` (reversed-order `Work(p2999,…,p0)` exercising name-keyed
   reordering, and `Work(missing)` → `UnknownName`), plus `design/vagent-metaprogramming.md:2890,
   2894` (`Wait(w)`). The plan says positional binding "replaces" name-keyed but never states that
   bare idents become ctor patterns, never schedules the mechanical `G(name…)` → `G(?name…)`
   migration, and never says what `Work(missing)`/reordering diagnostics become. Two implementers
   can legitimately land hybrid semantics (bare ident = param name *and* `?v` = pattern) that
   contradict spec §6.1.
1. **Header-binding scope is mis-stated.** "`?v`/wildcard/ctor bindings scope lexically to *that
   arm's* guard and body" (line 626) — but `GoalPattern` lives in the plan *header*, shared by all
   arms; spec worked example 1 (`missing-features.md:598–608`) uses `pkg.weight`/`pkg.id`/`dest`
   across three arms. Arm-scoped `?v` bindings are the `case Pattern` rule (spec §7.3:644–645), a
   different mechanism the same sentence conflates. As written, an implementer could scope header
   bindings per-arm and fail the canonical example. It should read: `GoalPattern` bindings scope to
   the entire `PlanBody` (every arm's guard and body); `case Pattern` bindings scope to that arm.
1. **Unbound goal-parameter visibility is unspecified.** Today `planBindings` absent → *all* goal
   params populate env by name (`checker.cpp:3359–3363`); present → only listed names. Under
   `GoalPattern`, is `plan P for G(?x)` on `goal G(a: Int, b: Int)` permitted, and is `b` visible
   in guards/bodies? Neither spec nor plan says.
1. **GoalPattern↔goal arity mismatch has no diagnostic.** `G(?x)` on a 2-ary goal, `G(?x,?y,?z)` on
   a 2-ary goal, and bare `G` (nullary ctor) on an N-ary goal are all grammatically legal; the
   ctor-arity-vs-parameter-count rule and its diagnostic are unstated. (The plan's own example
   `plan P for G(?x, Some(y), _)` also misleads: bare `y` binds nothing — it should read
   `Some(?y)` — evidence the bare-ident rule is not yet internalized.)

**Fix:** Extend Track 3D item 3 (and cross-ref Track 2C/2B): state that bare `Ident` TermPatterns
are nullary-ctor patterns per spec §6.1 — *not* parameter names — and enumerate the migration
(`G(name…)` → `G(?name…)`, reversed-order/name-subset lists no longer expressible, `Work(missing)`
now a pattern-type error not `UnknownName`); state header-`GoalPattern` bindings scope to the whole
`PlanBody` while `case Pattern` bindings stay arm-local; state whether unbound goal parameters
remain name-visible; name the arity-mismatch diagnostic; fix the example to `Some(?y)`.

### 2. (§3.3 lines 462–464) Postfix `expr!` AST identity unspecified — collides with prefix `!`

**Problem:** The residual says "postfix hard unwrap `expr!` → the assertive `Opt<T> -> T` node"
but names no node kind, and the natural implementation collides with an existing one. Prefix `!`
already parses to `ExprKind::Unary` text `"!"` (`parser.cpp:1120–1125`), and postfix `?` sets the
precedent of reusing `Unary` with operator text (`parser.cpp:1165–1170`). If postfix `!` likewise
becomes `Unary "!"`, then `!x` and `x!` are *the same AST node* — yet spec §8.4 level 12
(`vagent-agent-language.md:1386`) assigns them different roles ("`!e` generates" vs "`!` hard"), and
the landed checker gives `Unary "!"` generate semantics on `Str`/`List` operands
(`checker.cpp:2197–2208`: `Str`→`Str`, `List`→element, `Opt`→inner — no `Bool` case at all). Under a
shared node, `list!`/`str!` type-check as generation, not as assertive-unwrap errors, and the
postfix/prefix distinction the spec draws is unrepresentable. Track 2B lists no AST residual for a
distinct hard-unwrap node (clone/`r1_ast` marshal/resolve coverage would all be needed), and the
plan's parenthetical "prefix `!` remains Tier-3 cut / boolean-not per context" mislabels the
operator — spec says `not` is the boolean operator and `!e` *generates*.

**Fix:** Name the node: either a dedicated `ExprKind` (e.g. `HardUnwrap`, mirrored by a soft
counterpart if `?` is ever split from `Unary "?"`) or an explicit postfix flag on `Unary`, and state
that the checker rejects non-`Opt` operands for the postfix form while prefix `!` keeps its
`Str`/`List`/`Opt` generate-unwrap typing. Correct "boolean-not" → the spec's generate/cut
semantics. One sentence plus a Track 2B AST line.

______________________________________________________________________

## 3. Section-by-Section Audit (Round 3)

- **§1 Invariants — Clean.** Invariant 5 (stdlib image parity) and the fresh-cursor arm protocol
  are precise.
- **§2 Phase 1 — Clean (ergo lens).** `d.height` AVL dimension, `refCell` key persistence, and
  hypertime membership validation are consistent with the surface contract; `K ∈ {Str, Int, Bool,
  CellRef}` narrowing matches `compareCellValues` ordering.
- **§3 Phase 2 — Needs Fix.** All R2 grammar gaps now have deliverables; residuals are the
  `GoalPattern` edge semantics (Finding 1) and the `expr!` node identity (Finding 2). The pinned
  precedence table is faithful to spec §8.4.
- **§4 Phase 3 — Needs Fix.** Tripartite `map[k]` rule is now single-sourced and consistent across
  checker-facing text and lowering; `Opt<T>` functor-term encoding defined once; `for (k,v)` and
  slice edges scheduled. `GoalPattern` binding residual carries Finding 1.
- **§5 Phase 4 — Clean (ergo lens).** `map[k]`/`map[k]!`/`map[k]?`/`map.get(k)` lowering mirrors
  3B exactly; deterministic pattern lowering invariant intact.
- **§6–7 Phases 5–6 — Clean.** Diagnostic aliases implementable; test matrix cites `E101`/`E310`/
  `E313`/`E315` consistently with the alias note.
- **§8 Register — Clean.** P31 `E101` corrected; P32 tripartite rule present; P34 precedence
  deliverable present; P36 `GoalPattern` positional binding noted (edges per Finding 1); P29
  no-grant signature consistent with Track 4D — but see m-2 for companion-spec drift.

______________________________________________________________________

## 4. Minor Findings (5)

### m-1. `Opt<T>` encoding writes `"some"` where spec/checker use `"Some"`

Track 3B item 3 (line 537–538) specifies the `Some(v)` term cell "bearing text `"some"`" —
lowercase. Spec §9.1 (`vagent-agent-language.md:743`) and the checker
(`checker.cpp:2025, 2596–2606`, `coveredConstructors` = `"Some"`/`"none"`) use capital `"Some"`.
If head text is the pattern-match discriminator, `"some"` cells will not match `case Some(?x)`.
One-character fix to `"Some"`.

### m-2. `spawn image` surface syntax drifts from both companion specs

Track 4D/§8 P29 correctly drops the caller grant (authorizer-issued per `mesh_actor.cpp:145–193`),
but the accepted specs still document the grant form in at least eight places:
`vagent-agent-language.md:109, 338, 1093, 1099–1109, 1457, 1514, 1838, 2181` all show
`spawn image(root, grant)`; `missing-features.md:403` shows `spawn image(image_root) as "worker"
with grant` and `:923–927` shows `spawn image(graphRoot, grant)!`. The plan never notes the spec
amendment (nor the `as "worker"` naming clause, which also disappears). **Fix:** add a deliverable
or register note amending those spec sites to `spawn image(root: CellRef | MicroVersion)` and
stating whether `as`/`with` clauses survive.

### m-3. `..` slice AST/typing link unpinned (range-infix vs slice-delimiter)

Track 2A pins `..`/`to…by` at precedence 9 as *range construction* and Track 2C says "slice
`coll[start..end]` via `TokenKind::DotDot` inside `Index`" without stating the resulting AST. Under
the pinned table, `coll[a..b]`'s index expression parses `a..b` as `ExprKind::Range` (the `to`
precedent, `parser.cpp:1095–1096`) — i.e. `Index{base, Range{a,b}}` — after which "slice" is a
*typing/lowering* fact (Range index on `Str`/`List` → closed-interval slice), not a distinct parse.
Say so explicitly, and state whether `coll[r]` with `r` a `Range`-typed variable also slices
(design-A reading) or is rejected (design-B reading, which would require suppressing `..` infix
inside brackets — extra machinery nobody should infer). Track 2B needs no new node under design A.

### m-4. `map[k]?`/`map[k]!` syntactic encoding unspecified

The tripartite rule is consistent semantically, but the plan never says how `?`/`!` "immediately
after `]`" are represented: as flags/children on `ExprKind::Index`, or as `Unary "?"`/postfix-`!`
wrappers the checker must special-case *before* the `Opt<T>` operand check — now mandatory because
bare `map[k]` types `V`, not `Opt<V>` (`checker.cpp:2343–2345` narrowing pending). Edge cases worth
one line each: `list[k]?` (Index-on-`List` yields `T`; `?` requires `Opt` → type error, though list
OOB is already `#Fail` per spec §8.3), `(map[k])?` (parens are AST-transparent → still subscript
mode), and the documented `map[k]? - 1` scan trap applying equally to subscript `?`. Recommend
pinning "`Index` carries an optional failure-mode suffix (`?` soft / `!` assertive) recorded by the
parser; the checker interprets it only when the base types `Map<K,V>`".

### m-5. Open micro-decisions: `map.contains`→`has`, `for` target wildcard/Map-only

- Track 3E item 3 (lines 565–568) still leaves "`map.contains` either renames to `has` or desugars
  to `std:map:has` — specify which" undecided; pick one now (rename is cleaner; desugar preserves
  source compat at the cost of a second spelling).
- Track 2C's `for (Ident, Ident)` should state `_` is permitted (the landed checker explicitly
  skips `"_"` names, `checker.cpp:2745–2755`) and that destructuring requires a `Map` iterable
  (the `names.size()==2` branch rejects non-Map at `:2740`) — the deliverable's generic "`coll`"
  over-promises relative to spec §8.4's `for (k, v) in map`.
- Track 2C item 8 codifies the `headerExpression()`/`expression()` split without noting *why*:
  `{`-terminated header guards cannot admit record literals because a trailing identifier + `{`
  would misparse as `Ident{...}` record syntax vs the body block. One clause prevents a future
  "fix" that re-breaks `plan p for G where Point{x:1} == t { }`.

______________________________________________________________________

## 5. Verdict

Round 2's four MAJORs are genuinely resolved in the document text — `GoalPattern` now has
grammar/AST/binding deliverables, all three missing productions are scheduled, the `map[k]`
tripartite rule is single-sourced, and the 13-level precedence table is pinned verbatim. Two new
MAJORs remain in the binding/syntax edges: `GoalPattern`'s bare-`Ident` reinterpretation is a
silent breaking change to the dominant existing plan-header idiom with no migration or scope rules,
and postfix `expr!` has no specified AST identity distinct from prefix `!`.

VERDICT: REVISE
