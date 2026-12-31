# Round 4 critique: PL Design & Ergonomics Expert (vagent-harmonization plan)

**Repo root**: `/data/git/gleditor-restore/.worktrees/metacircular-compiler` — all paths below are
relative to it.

**Target**: `design/vagent-harmonization-and-missing-features-implementation-plan.md`

**Cross-checked against**: `design/vagent-metacircular-missing-features.md` (§6.1 bare-ident rule,
§7.2 `GoalPattern`/`TermPattern` EBNF, §7.3 scoping), `design/vagent-agent-language.md` (§9.4 bare
`plan … for G` examples, §8.4 precedence), the landed frontend
(`apps/common/xanadu/vagent/{parser,checker,ast}.cpp/.hpp`), and the test suite
(`tests/xuzz/vagent_*_test.cpp`).

Tally: 0 BLOCKING, 1 MAJOR, 5 MINOR.

______________________________________________________________________

## 1. Round 3 Finding Dispositions

### MAJOR-1 — `GoalPattern` bare-`Ident` reinterpretation: **RESOLVED** (residual → New Finding 1)

Verified fixed at Track 3D item 3 (lines 676–693):

- Bare `Ident` TermPattern is now pinned as a **nullary constructor pattern, not a parameter
  name** (lines 682–687), citing spec §6.1 (`missing-features.md:485–487`) — verified the spec text
  says exactly that ("bare identifiers represent nullary tags or constructors", `?var` is the only
  binding form).
- Affected sites are enumerated and the migration recorded: `Work(v)`, reversed-order
  `Work(p2999…p0)` "~8 test sites", `metaprogramming.md:2890,2894` → "updated to `?v`/positional
  form". I re-ran the sweep: the parenthesized bare-ident sites are exactly
  `vagent_parser_test.cpp:142` (`Reach(target)`), `:1079` (`Task(id)`),
  `vagent_decls_test.cpp:93` (`Reach(target)`), `vagent_executor_test.cpp:282` (`Pick(n)`),
  `:2030–2031` (`Work(v)` ×2), `vagent_checker_test.cpp:900–914` (`Work(p2999…p0)` +
  `Work(missing)`), plus the two `Wait(w)` doc sites — the "~8 test sites" claim is accurate, and
  every other spec site already uses `?`-form (`DeliverPackage(?pkg,?dest)`, `Evacuate(?zone)`,
  `Rescue(?target)`, etc.).
- `?v` header bindings now scope to the **whole `PlanBody`** (lines 688–689) — matches spec worked
  example 1 (`missing-features.md:598–608`, `pkg`/`dest` across three arms). The R3 mis-statement
  is corrected.
- Unbound-parameter visibility is stated (lines 690–691): params not bound by any `TermPattern`
  remain name-visible in guards/bodies.
- Arity mismatch now names a diagnostic family: "same `TypeMismatch` family as `MatchArm` arity
  errors" (lines 692–693).
- The misleading example is fixed: `plan P for G(?x, Some(?y), _)` (line 677) — `Some(?y)` now
  binds correctly.
- N=1/N>1 typing rule stated (lines 680–681): single param type directly vs `(T1,…,TN)` tuple —
  matches landed `checker.cpp:3372–3380` exactly. Wildcard `_` and ctor subpatterns appear in the
  example and binding description.

**Residual**: the *absent-parentheses* `GoalPattern` (`plan P for G`, no arg list) and the
explicit-empty `G()` case are still unspecified — see New Finding 1. Also a wrong landed-behavior
citation — see Minor 5.

### MAJOR-2 — postfix `expr!` AST identity: **RESOLVED**

- `ExprKind::HardUnwrap`/`ExprKind::SoftUnwrap` are now named at Track 2B item 5 (lines 447–450),
  Track 2C item 7 (lines 490–496), and the P33 register row (line 1043), each "distinct from prefix
  `ExprKind::Unary "!"` … so `!x` and `x!` cannot collide."
- The prefix-`!` mislabel is corrected in place: "prefix `!` is generation per spec §8.4; `not` is
  boolean-not (this text previously mislabeled prefix `!` as 'boolean-not')" (lines 493–495) —
  consistent with the landed `Unary "!"` generate typing (`checker.cpp:2197–2208`).
- Typing is pinned at Track 3B item 2 (lines 568–570): `opt?`/`map[k]?` → `Opt<T> -> T`, `none` →
  `#Fail`; `opt!`/`map[k]!` → `Opt<T> -> T`, `none` → `ContractViolation`/`KeyNotFound`.
- Consistent with P33 sigil disambiguation: the split mirrors the token-level distinctions already
  landed (`?ident` LogicVariable vs `?`+space Question vs postfix `?` guarded by
  `!startsOperand(peek(1))`, `parser.cpp:1165`); `!` prefix/postfix is a parser-level split in
  `postfix()` exactly like `?`. No conflict.

**Residual**: the kind migration doesn't schedule the semantic consumers (`checker.cpp`/
`compiler.cpp`) — see Minor 2.

### R3 MINORs re-check

- **m-1 `"some"` vs `"Some"` — RESOLVED.** Track 3B item 3 (lines 573–575) now specifies head text
  `"Some"` "(capital-S, matching `vagent-language-harmonization.md:161` and
  `checker.cpp:2025`)".
- **m-2 `spawn image` spec drift — MOSTLY RESOLVED.** Track 4D item 1 (lines 869–871) adds the
  doc-sync note: companion-spec `spawn image(root, grant)`/`with grant` sites "are updated by P29 —
  this plan's signature is canonical." Residual: whether the `as "worker"` naming clause survives
  is still unstated (carried into Minor 5).
- **m-3 slice AST/typing link — PARTIALLY RESOLVED.** Track 2C item 7 (lines 500–504) now pins
  `ExprKind::Index` whose index child is `ExprKind::Range`, checker types `Index`+`Range` on
  `[T]`/`Str` as a slice, no `Slice` node. Residual: node-vs-type criterion for `coll[r]` with a
  `Range`-typed variable still ambiguous (Minor 3).
- **m-4 `map[k]?`/`!` encoding — MOSTLY RESOLVED.** Track 3B item 4 (lines 593–596) pins a
  `soft`/`assertive` flag recorded on the `Index` node by the parser, interpreted for `Map` bases,
  "not an `Unwrap`-of-`Index` special case". Residual: flag semantics on non-`Map` bases and the
  `(map[k])?` paren case unspecified (Minor 4).
- **m-5 open micro-decisions — PARTIALLY RESOLVED.** `map.contains`→`has` is now **pinned**:
  desugars to `std:map:has` at check time, `has` canonical (lines 614–616). Still open:
  `for (Ident,Ident)` `_`-wildcard/Map-only restriction (Track 2C item 7 still says generic
  "`coll`"), the `headerExpression()`/`expression()` rationale, and the `as`-clause question —
  carried into Minor 5.

______________________________________________________________________

## 2. New Findings

### 1. (§4.2 lines 676–693) Absent-parens `GoalPattern` (`plan P for G`) and explicit `G()` are unspecified — the dominant header idiom

**Problem:** The new edge list claims "Edge semantics, **all** specified" but never addresses the
`GoalPattern` with **no parenthesized list** — which is the most common plan header in the
language:

- Live tests rely on bare `for G` on *parameterized* goals with params name-visible:
  `vagent_checker_test.cpp:1800–1807` (`goal Compute(n: Int)` + `plan compute for Compute { case 0
  => …, case ?n where n > 0 => … }`), `vagent_lineage_test.cpp:652–656` (`goal Keep(v: Int)` +
  `plan p for Keep { … }`).
- Spec examples depend on it: `vagent-agent-language.md:2421–2433` (`plan survey for Survey { …
  target_id … location … }` — `Survey` is adopted as `Survey(m.target_id, m.location)`, 2-ary, and
  the body reads the params *by name* with no binding list), `:2435` (`plan travel for Reach where
  …` using `location`), `:1901` (`plan Step for Goal`), `:2444` (`plan recharge for
  KeepCharged`).

Two coherent-but-divergent readings of the plan text:

- **Reading A (preserve status quo):** absent parens = no positional constraint → no arity check,
  all goal params name-visible (today's `planBindings`-absent path, `checker.cpp:3359–3363`).
  Supported by: the EBNF's optional `("(" … ")")?` group, the unbound-visibility bullet ("params not
  bound by any `TermPattern` remain visible" — vacuously true when there are no TermPatterns), and
  Track 2B's "extended, not replaced silently" hint that the `target`-only path persists.
- **Reading B (strict arity):** absent parens = a `GoalPattern` with argument count 0 → "arity
  mismatch between pattern argument count and goal parameter count" (line 692) fires `TypeMismatch`
  on every N>0 goal → `plan compute for Compute`, `plan p for Keep`, `plan survey for Survey`, and
  every bare `plan P for G {}` in the spec suite become compile errors — a breaking change far
  larger than the recorded `G(name…)` migration, unlisted in the site enumeration.

The plan also never distinguishes **`G` from `G()`**: landed semantics already differ —
`for G` leaves `planBindings` absent (all params visible) while `for G()` produces an *empty but
present* `planBindings` vector (`parser.cpp:657–660`), which today hides *all* params
(`checker.cpp:3345–3358` iterates zero names). Under the new grammar `G()` is an explicit 0-ary
pattern (arity error on N>0, presumably intended) while `G` is… unspecified. Three forms
(`G`, `G()`, `G(pats…)`), one specified.

**Fix:** one clause in Track 3D item 3 (and a matching note in Track 2C's `GoalPattern` residual):
state that a `GoalPattern` with no parenthesized list carries no positional constraint — all goal
parameters remain name-visible and no arity check applies (or record the opposite decision and
enumerate the bare-form migration, which would be large). State whether explicit `G()` is an
arity-0 pattern distinct from bare `G`. Until then, "Edge semantics, all specified" overclaims and
two implementers will legitimately diverge on the dominant idiom.

### 2. (§3.2/§8 P33) `SoftUnwrap`/`HardUnwrap` kind migration omits the semantic consumers — `checker.cpp`/`compiler.cpp` go dead

**Problem:** The fix correctly names the new `ExprKind`s, but schedules coverage only for the
pipeline-infrastructure files: Track 2B item 5 lists `ast_clone.cpp`/`r1_ast.cpp`/`resolve.cpp`;
P33's Files Touched (line 1043) lists `token.hpp`, `lexer.cpp`, `parser.cpp`, `ast.hpp`,
`ast_clone.cpp`, `r1_ast.*`, `resolve.cpp` — **no `checker.cpp`, no `compiler.cpp`**. Yet the
landed unwrap semantics are keyed on the node the change replaces:

- Postfix `expr?` today parses to `ExprKind::Unary` text `"?"` (`parser.cpp:1165–1170`); the
  checker's soft/hard unwrap typing lives in `Unary`-text cases (`checker.cpp:2188, 2197, 2297`).
  Once `expr?` reparses as `SoftUnwrap` and `expr!` as `HardUnwrap`, those cases go dead for the
  postfix forms — and `Unary "?"` becomes unreachable (`?ident` lexes `LogicVariable`, infix `?`
  is the scan `Question` token).
- Track 4C item 1's pending-case list (`Index`, `Map`, `SafeNav`, `Coalesce`, `Tuple`,
  `MicroVersionLiteral`, "and `Range`/`While`/`For`/`ForBelieves` per scope") omits
  `SoftUnwrap`/`HardUnwrap` — `emitValue`/`preflight` would hit the `default:` refusals
  (`compiler.cpp:1250–1252, 1923–1925`) on `opt?`/`opt!`, a regression on currently-working
  syntax.
- Track 3B item 2 marks unwrap typing **LANDED** (`checker.cpp:2359–2398`) — landed for the
  `Unary`-text node, not the new kinds; nothing schedules re-pointing it or adding the
  `HardUnwrap` non-`Opt`-operand rejection as a *new-kind* case (distinct from prefix
  `Unary "!"` generation, which must keep `Str`/`List`/`Opt` typing).

The Phase-6 "Opt&lt;T&gt; soft/hard unwraps" test row would catch this, but the plan's own
convention is to enumerate every file a kind touches (it does so for clone/unmarshal/resolve).
**Fix:** add `checker.cpp`/`compiler.cpp` to P33's Files Touched and one clause each in Track 2B
item 5 / Track 4C item 1: re-point the `Unary "?"`/`"!"` checker cases to `SoftUnwrap`/
`HardUnwrap`, add the corresponding `preflight`/`emitValue` arms, and state that prefix
`Unary "!"` keeps its generation typing untouched.

### 3. (carried m-3, lines 500–504) Slice criterion: `ExprKind::Range` node vs `Range` *type* for `coll[r]`

The AST is now pinned (`Index` whose index child is `ExprKind::Range`; no `Slice` node), but "the
checker types `Index` with a `Range` index on `[T]`/`Str` as a *slice*" leaves the discriminant
ambiguous: `coll[a..b]` yields an `ExprKind::Range` *child node*, while `coll[r]` with
`r: Range`-typed variable yields an `Ident`/`Var` child of `Range` *type*. Node-directed checking
rejects `coll[r]`; type-directed checking slices it. One clause ("the checker keys on the index
expression's `Range` *type*" or "…on the `ExprKind::Range` node") closes it — the choice also
decides whether `f()` returning `Range` slices.

### 4. (carried m-4, lines 593–596) Index `?`/`!` flag semantics on non-`Map` bases and `(map[k])?`

The flag encoding is pinned, but the plan scopes it "on a `Map` index" without saying what the
checker does when the flag sits on a non-`Map` `Index`: `list[k]?` (element type `T`, list OOB is
already `#Fail` per spec §8.3 — is the flag a no-op, a type error, or a soft-unwrap of an
`Opt`-typed element?), `str[k]!`, and crucially `(map[k])?` — parens are AST-transparent, so the
`?` attaches as `SoftUnwrap` to an `Index` that already types `V` (not `Opt<V>`) → almost certainly
a type error, i.e. `(map[k])?` ≠ `map[k]?`. The `opt? - 1` scan-trap documentation precedent
(Track 2A item 4) argues for one line on each edge.

### 5. (carried bundle) Small residuals kept open

- **Bool-guard residual is an acceptable flagged decision, but half-specified** (lines 667–671):
  "decide whether to enforce `value.name == "Bool"` or document the permissive semantics" is a
  legitimate plan-level open item — *if* the "document" branch also defines what a non-`Bool`
  guard *does* at runtime (truthiness test? selection behavior? runtime `#Fail`?). As written,
  documenting "permissive" without runtime semantics just relocates the hole. One clause.
- **Wrong landed-behavior citation** (line 691): "(same rule as the landed `Ident`-list case)" —
  the landed list case is *restrictive* (only listed names enter `env`,
  `checker.cpp:3345–3358`); the correct analogue for "unbound params remain visible" is the
  absent-`planBindings` case (`:3359–3363`). As written an implementer pattern-matching to the
  list case would hide unbound params, contradicting the normative sentence. Cite the right case.
- **`case Pattern` arm-local scoping not restated**: landed `armEnv = copyEnvironment(env, …)`
  per arm (`checker.cpp:3369`) already implements spec §7.3 arm-locality — one citation prevents a
  future "fix" that scope-merges header and arm bindings.
- **Reversed-order/name-keyed test coverage has no positional equivalent**: `Work(p2999…p0)`
  exercised name-keyed lookup + `Work(missing)` → `UnknownName` (`checker_test.cpp:900–914`).
  Under positional `?v` form, `Work(missing)` becomes a ctor-pattern *type* error (not
  `UnknownName`), and order-insensitive name lookup disappears entirely — say what the migrated
  tests assert so the coverage isn't silently dropped.
- **Still-open R3 carried items**: `for (Ident,Ident)` `_`-wildcard + Map-only restriction
  (Track 2C item 7 still says generic "`coll`"; landed checker requires `names.size()==2` → Map,
  `checker.cpp:2739–2756`); the `headerExpression()`/`expression()` record-literal rationale;
  `spawn image` `as "worker"` clause survival (Track 4D doc-sync note covers the grant form only).

______________________________________________________________________

## 3. Section-by-Section Audit (Round 4, ergo lens)

- **§1 Invariants — Clean.**
- **§2 Phase 1 — Clean (ergo lens).**
- **§3 Phase 2 — Needs Fix.** All R2/R3 grammar deliverables landed in text; `GoalPattern`
  parenthesized-form semantics now spec-faithful; residual is the absent-parens/`G()` boundary
  (Finding 1) and the unwrap-kind consumer scheduling (Finding 2).
- **§4 Phase 3 — Needs Fix (minor).** Tripartite map rule is now single-sourced and consistent
  across 3B/4C/P32 — the "plan-level decision requiring spec sign-off" framing is **acceptable**:
  the surface semantics are fully pinned in-plan (assertive/soft/`Opt` + `Index` flag + lowering);
  only the bare-`map[k]`-assertive choice awaits spec-text ratification, which is governance, not
  ambiguity. `Opt<T>` `"Some"` casing fixed. GoalPattern residual carries Finding 1 + Minor 5.
- **§5 Phase 4 — Clean (ergo lens).** 4C tripartite lowering mirrors 3B exactly; `GoalPattern`
  reconcile note at Track 4B item 1 (`decls.cpp:1246,1271–1295` rename-by-param-name vs positional
  `?v` bindings) is correctly flagged as residual work.
- **§6–7 — Clean.**
- **§8 Register — Clean except P33** Files Touched omits `checker.cpp`/`compiler.cpp` (Finding 2);
  P36 row consistent with Track 3D.

______________________________________________________________________

## 4. Verdict

Both R3 MAJORs are genuinely resolved in the document text: the parenthesized `GoalPattern`
bare-`Ident` reinterpretation is now spec-faithful with enumerated migration sites, corrected
header-binding scope, stated visibility/arity rules, and the fixed `Some(?y)` example; postfix
`expr!`/`expr?` have distinct `HardUnwrap`/`SoftUnwrap` `ExprKind`s consistent with P33. All five
R3 MINORs are addressed or carry narrow residuals. One new MAJOR remains: the plan asserts "Edge
semantics, all specified" for `GoalPattern` while leaving the absent-parens `plan P for G` form —
the dominant header idiom, live in tests (`Compute`, `Keep`) and spec §9.4 (`Survey`, `Reach`,
`Goal`) — and the explicit `G()` case undetermined, with the arity rule literally readable as
rejecting both on N>0 goals.

VERDICT: REVISE
