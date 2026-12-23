# Round 2 critique: PL Design & Ergonomics Expert (vagent-harmonization plan)

**Repo root**: `/data/git/gleditor-restore/.worktrees/metacircular-compiler` — all paths below are
relative to it.

**Target**: `design/vagent-harmonization-and-missing-features-implementation-plan.md`

**Cross-checked against**:

- `design/vagent-language-harmonization.md` (P31–P35; §4.3 precedence, §6 EBNF, §8 spec mirror)
- `design/vagent-metacircular-missing-features.md` (P26–P30, P36–P38; §7.2 plan EBNF, §8.4 map EBNF)
- `design/vagent-agent-language.md` (§8.1–8.4 surface contract, §8.9 precedence note)
- Implemented surface: `apps/common/xanadu/vagent/` (`token`, `lexer`, `parser`, `ast`, `checker`,
  `compiler`, `decls`, `resolve`, `expand` — `.hpp`/`.cpp`, WIP commit `0a9369ff`)

Tally: 0 BLOCKING, 4 MAJOR, 5 MINOR.

______________________________________________________________________

## 1. Round 1 Finding Dispositions

- **§2.1 Garbled four-tier hierarchy (P34) — RESOLVED.** Track 2A item 5 (lines 325–337) and
  Register P34 (line 773) now state the true Tier 1–4 execution regimes; Track 4B item 5 (lines
  605–607) ties `#CutChoiceDepth` to Tier 1 procedural sequencing.
- **§2.2 `?.` / `??` omitted (P33) — RESOLVED.** `TokenKind::QuestionDot`/`DoubleQuestion` (Track 2A
  item 2, lines 303–306), `ExprKind::SafeNav`/`Coalesce` (Track 2B item 3, line 356), parser rules
  (Track 2C item 6, lines 402–404), typing (Track 3B items 4–5, lines 455–458), lowering (Track 4A
  item 5, lines 560–561). All landed in code (`lexer.cpp:327–335`, `parser.cpp:1159–1164`,
  `checker.cpp:2359–2398`).
- **§2.3 Map ergonomics: `Map {}` inference, methods, `for (k,v)` — RESOLVED.** Track 3E items 1–5
  (lines 468–480) add bidirectional empty-map inference, `get`/`contains`/`keys`/`len` typing,
  `place` validation, and 2-tuple loop inference — all present in
  `checker.cpp:1431–1459, 2496–2530, 1568–1584, 2724–2766`. Residual: the no-context `Map {}`
  fallback is unspecified (code returns `Map<any,any>`, `checker.cpp:2502`); see minor m-5.
- **§2.4 `E101` conflated with general OOB (P31) — PARTLY.** Invariant 4 (line 114) and Track 3A
  item 2 (lines 427–429) are corrected, but Register P31 (line 770) still reads "`E101`
  out-of-bounds check across strings, lists, arrays, maps". See Finding 6.
- **§2.5 Slice edge cases + `tab_end()` (P31, P33) — PARTLY.** `tab_end()` added (Track 3A item 6,
  line 434; `checker.cpp:1034`) and `end = start - 1` → empty slice added (line 432), but
  `end < start - 1` → `#Fail` and negative slice-bound resolution remain unspecified. See Finding 7.
- **§2.6 Terminal `default` + goal-param scope (P36) — RESOLVED.** Track 2C item 2 (line 388)
  mandates syntactic terminality; implemented at `parser.cpp:693–699`. Goal parameters populate the
  parent env before arm checking (`checker.cpp:3342–3363` → `3368–3393`); Track 3D's arity rule
  presumes it. (GoalPattern itself is Finding 1.)
- **§2.7 Event payload destructuring (P35) — RESOLVED.** Track 2C item 1 (lines 379–380) specifies
  `on Event { field: Pat, ... } where Guard Block`; implemented at `parser.cpp:548–577`.

All three R1 MAJORs are genuinely fixed in the plan text, and four of six minors fully landed. The
PARTLY items are register/slice-spec residue, not regressions.

______________________________________________________________________

## 2. New Findings

### 1. (§3.3 line 382) `GoalPattern` has no grammar/AST deliverable — spec `?v` headers unparseable

**Problem:** Track 2C writes `PlanDecl ::= "plan" Ident "for" GoalPattern PlanBody` and Track 3D
checks "`GoalPattern` arity N", yet no deliverable anywhere defines `GoalPattern`'s syntax, AST
shape, or binding rule. The accepted spec (`vagent-metacircular-missing-features.md` §7.2) defines
`GoalPattern ::= Ident ("(" (TermPattern ("," TermPattern)*)? ")")?` with
`TermPattern ::= VariablePattern | Pattern` and `VariablePattern ::= "?" Ident` — i.e. the canonical
form is `plan RouteCargo for DeliverPackage(?pkg, ?dest)` and headers may carry full
constructor/record/tuple patterns, not just names.

**Evidence:** The WIP parser accepts only `identifier()` for the target and `identifierList()` for
bindings (`parser.cpp:656–660`); `?pkg` lexes as `TokenKind::LogicVariable`, which `identifier()`
rejects — every spec §7.2 example fails to parse today. The AST stores `target: optional<string>`
and `planBindings: optional<vector<string>>` (`ast.hpp:234–236`), and the checker binds them *by
parameter name* (`parameters.find(name)`, `checker.cpp:3349–3357`), not positionally as patterns. So
`plan P for G(x)` against `goal G(foo)` reports "unknown goal parameter 'x'" — name-keyed, not the
spec's positional `TermPattern` matching. Track 3D's "match against single parameter type for N=1,
or tuple type `(T1,...,TN)` for N>1" describes semantics for a `GoalPattern` the frontend cannot
produce.

**Fix:** Add explicit deliverables: (a) Track 2B — an AST representation for the goal header pattern
(e.g. `ExprPtr goalPattern` reusing the §6 `pattern()` productions, or a structured binding list
recording `?v` vs literal vs ctor forms); (b) Track 2C — parse
`GoalPattern ::= Ident ("(" (TermPattern ("," TermPattern)*)? ")")?` via `pattern()`; (c) Track 3D —
state whether `planBindings` remains name-keyed sugar or is replaced by positional pattern binding,
and how `?v`/wildcard/ctor bindings scope across all arms. Until then P36's own worked examples are
unparseable and its scoping story is ambiguous.

### 2. (§3.3 lines 389–405) No Phase-2 grammar for `expr!`, `for(k,v)`, `coll[..]` slices

**Problem:** Three surface forms that Tracks 3A/3B/3E/4C depend on have no lexer/parser deliverable
in Phase 2:

1. **Postfix `!` hard unwrap** (`opt!`, `map[k]!`): Track 3B item 3 (line 452) and Track 4C item 3
   (line 622) require it, but `TokenKind::Bang` is prefix-only — `postfix()` handles `(`, `[`, `.`,
   `?.`, `?` and nothing else (`parser.cpp:1130–1176`), so `opt!` is a syntax error today and no
   track adds the production.
1. **Destructuring `for` target** (`for (k, v) in map do`): Track 3E item 5 (line 480) specifies
   2-tuple inference, spec §8.4 mandates the syntax, and the checker already contains unreachable
   `expression.names.size() == 2` destructuring code (`checker.cpp:2739–2756`) — but `for` parses
   only `identifier()` (`parser.cpp:1445`), `Expr::names` is never populated for `For`, and
   `Resolver::walk` mints only `binding` (`resolve.cpp:605–614`). `for (k, v) in m` fails at the `(`
   today.
1. **Slice `..` token** (`coll[start..end]`): Track 3A item 4 (line 431) defines closed-interval
   slice semantics and item 7 retargets `StrSlice`, but the lexer emits only `...` (`Ellipsis`) —
   `text[1..3]` lexes as `Dot Dot` and cannot parse; Track 2A's punctuation list (lines 302–308)
   omits `..`/`DotDot` entirely.

**Evidence:** `lexer.cpp:308–314` (`'.'` → `Ellipsis` or `Dot` only); `parser.cpp:1444–1451`;
`parser.cpp:1130–1176`; `checker.cpp:2739–2756` (dead code awaiting a parser that does not exist).

**Fix:** Extend Track 2A/2C: add `TokenKind::DotDot` (`..`) with slice parsing inside `Index`; add
postfix `!` producing a hard-unwrap node (or specify `opt.unwrap()`/`map[k].unwrap()` as the only
hard form and strike `!` from Tracks 3B/4C); add `for (Ident, Ident) in` (or a `TuplePattern`
target) to the `for` production and populate `Expr::names`/resolver bindings accordingly.

### 3. (§5.3 lines 620–623) `map[k]` typing contradicts: `Opt<V>` in 3B, assertive in 4C/spec

**Problem:** Track 3B frames `map[k]?` and `map[k]!` as `Opt<T> -> T` unwraps, implying bare
`map[k]` yields `Opt<V>` — which is exactly what the checker implements (`checker.cpp:2343–2345`
returns `optional(V)`). Track 4C item 3 then says "Assertive subscript access `map[key]` **and**
`map[key]!` lowers to `mapGet`, checking for `none` and raising `ActorError::ContractViolation`" —
i.e. bare `map[key]` faults on absence and yields `V`, contradicting the `Opt<V>` type. The spec
(§8.4) sides with 4C: `map[key]`/`map[key]!` are "Assertive Subscript" (value or fault), `map[key]?`
is goal-directed `#Fail`, and only `map.get(key)` returns `Opt<V>`.

**Evidence:** Plan lines 449–454 (`map[k]?`/`opt!`/`map[k]!` as `Opt<T> -> T`) vs lines 622–623
("assertive `map[key]` and `map[key]!`"); `checker.cpp:2343–2345` (`Index` on `Map` → `Opt<V>`);
spec `vagent-metacircular-missing-features.md:797–803`. Under the 3B/checker reading, `map[k]` can
never be "assertive"; under the 4C/spec reading, `map[k]?` cannot be a postfix unwrap of `Opt<V>` —
it must be a subscript-mode flag with different failure semantics than `opt?` on a general `Opt`.
The plan never reconciles the two.

**Fix:** State one rule in Track 3B and mirror it in 4C. Recommended: bare `map[k]` : `V` assertive
(fault on missing), `map[k]?` : `V` soft (`#Fail`), `map.get(k)` : `Opt<V>` — matching spec §8.4 —
and specify that `?`/`!` immediately after `]` on a `Map` index are subscript failure modes, not
general `Opt` unwraps; then change `checker.cpp`'s `Index`-on-`Map` return type accordingly. Also
specify the no-context `Map {}` fallback (code currently invents `Map<any,any>`, `checker.cpp:2502`
— silent `any` propagation into `map[k]` lookups is a surprising default; see m-5).

### 4. (§3.1 lines 325–337) P34 operator inventory & 13-level precedence table unowned; WIP diverges

**Problem:** Track 2A item 5 correctly describes the four *execution tiers*, but no track schedules
the *surface operators* those tiers name. Spec §8.4 (`vagent-agent-language.md:1373–1387`) fixes a
13-level table: `?` scan at level 2 (below `|`=3, `&`=4, `??`=5, `or`=6, `and`=7), `..`/`to…by` at
level 9, and Tier-2 `and`/`or` plus Tier-3 `!` cut as distinct tokens. None of `and`, `or`, `!`-cut,
or `..` appears in any Track 2 deliverable; `and`/`or` are not even reserved words
(`token.cpp:8–77`), so today they are ordinary identifiers.

**Evidence:** `binaryOperator` (`parser.cpp:43–78`) assigns `&` precedence **1** (loosest binary),
`|` and `??` both **5**, `?` scan **3**, `to` **4** — versus spec levels `&`=4, `|`=3, `??`=5,
`?`=2, `to`=9. Consequences the plan cannot catch because it pins no table: `a & b | c` parses
`a & (b | c)` where spec wants `(a & b) | c`; `a | b & c` parses `(a | b) & c` where spec wants
`a | (b & c)`; `s ? e1 & e2` parses `(s ? e1) & e2` where spec §8.4's motivating example wants
`s ? (e1 & e2)` — the exact `?`-vs-`&` inversion P33 was chartered to fix
(`vagent-language-harmonization.md:555`) is still live in the WIP parser; and `a | b ?? c` groups
`(a | b) ?? c` where spec's levels give `a | (b ?? c)`. There are also no `and`/`or` productions at
all (grep over `parser.cpp`/`checker.cpp`/`compiler.cpp` finds none), and `!` exists only as
prefix-not.

**Fix:** Add a Track 2A/2C deliverable that (a) enumerates the operator tokens — `and`, `or`
(reserved-word promotion required), `!` cut form, `..` — and (b) pins the §8.4 13-level precedence
table verbatim (or an explicit, justified deviation list) so `?` sits below `&`, `??` between `&`
and `or`, and `|`/`??` do not share a level. Without it, "P34 complete" can be declared with the
spec's precedence contract unmet.

### 5. (§3.3 lines 386–394) Guard/arm expression contexts inconsistent across `where` declarations

**Problem:** Three declaration-head expression contexts now coexist with different literal rules.
Single-arm `plan P for G where Guard` and `on Event where Guard` parse the guard via
`headerExpression()` (`parser.cpp:488–491, 579–586, 662–664`), which disables record literals —
`plan p for G where Point{x: 1} == t { }` is a parse error while the parenthesized form works
(`vagent_parser_test.cpp:482–484`). Multi-arm `where`/`case` guards and `match` arm guards parse via
raw `expression()` (`parser.cpp:704–713, 1364–1365`), where `Point{x: 1}` is legal. So the same
`where` keyword admits record literals in multi-arm plans but not single-arm plans or handlers.
Similarly, spec §6.4 allows `MatchArm ::= Pattern ("where" Expr)? "=>" (Expr | Block)` — bare
expression bodies — but the parser requires `block()` (`parser.cpp:1369`), rejecting `1 => "one"`;
the plan's Track 2C is silent on arm-body form for both `match` and plan arms (plan arms do allow
bare expressions, `parser.cpp:691, 708, 713`).

**Evidence:** `parser.cpp:488–491` (`headerExpression` sets `allowRecord_=false`);
`parser.cpp:662–664` vs `704–713`; `parser.cpp:1369` (`block()` unconditional); spec
`vagent-metacircular-missing-features.md:455` (`(Expr | Block)`).

**Fix:** Track 2C should state the guard-expression production per declaration kind (recommend
`headerExpression()` everywhere for header guards, with record *patterns* — not literals — still
available via `case`/destructuring heads) and the arm-body form per arm kind (recommend matching the
spec: `Expr | Block` for `match` arms; keep plan arms as-is). One sentence each removes a class of
"works here, fails there" surprises.

### 6. (§8 line 770) Register P31 still conflates `E101` with general out-of-bounds

**Problem:** Invariant 4 (line 114) and Track 3A item 2 (lines 427–429) now correctly scope `E101`
to literal index `0` and route dynamic OOB to `#Fail`/`ContractViolation`, but the Proposal Register
— the summary engineers actually quote — still says "`E101` out-of-bounds check across strings,
lists, arrays, maps, and VM opcodes". A reader of §8 alone gets the old, wrong rule.

**Evidence:** Plan line 770 vs lines 112–116 and 427–429; implemented diagnostic is
`DiagnosticCode::InvalidPosition` "Index 0 is invalid in 1-based indexing"
(`checker.cpp:2326–2332, 1568–1573`), confirming `E101` is the literal-0 check only.

**Fix:** Amend P31's mechanism cell to "`E101` literal-index-0 rejection; dynamic OOB emits
`#Fail`/`IndexOutOfBounds`". One-line edit.

### 7. (§4.1 lines 431–437) Slice `end < start - 1` → `#Fail` edge and negative bounds unspecified

**Problem:** Track 3A item 4 added `end = start - 1` → empty slice (resolving half of R1 §2.5), but
the complementary edge `end < start - 1` → `#Fail` and the negative-bound rule for slices (`-k`
resolves via `N + 1 + k`, per spec §8.3 line 1342's `text[2..-1]`) are still absent. Item 7's
"symmetric negative indexing" is written for `ByteAt`/`StrSlice` opcodes generically and never
states slice-bound resolution, so an implementer can land `StrSlice` with element indexing and no
slice rule.

**Evidence:** Plan lines 431–437; spec `vagent-agent-language.md:1341–1343` (`text[2..-1]` yields
"from character 2 to the end"; `L = end - start + 1`).

**Fix:** Extend item 4: "`end < start - 1` fails goal-directed evaluation (`#Fail`); negative slice
bounds resolve via `N + 1 + k` before the closed-interval check." Also note `..` needs the token
from Finding 2 before any of this is reachable.

______________________________________________________________________

## 3. Section-by-Section Audit (Round 2)

- **§1.1 Invariants — Clean.** Invariant 4 corrected; arm rollback `vm.cut(cp_arm)` before
  `arena.release(m_arm)` is precise.
- **§2. Phase 1 (substrate) — Clean.** `tab_end()` present; type-aware `CellValue` keys and
  `extraRoots`/`repointCurrentVersion` fixed.
- **§3.1 Track 2A (lexer) — Major Gaps.** `?.`/`??`/`@`/`...`/`=>` delivered; `..`, `and`/`or`,
  `!`-cut, postfix `!`, precedence table missing (Findings 2, 4). `?`-disambiguation text mismatches
  implementation — see minor m-2.
- **§3.2 Track 2B (AST) — Needs Fix.** New `ExprKind`s and `PlanArm` present; no `GoalPattern` AST
  (Finding 1).
- **§3.3 Track 2C (parser) — Major Gaps.** `match`, multi-arm plans, `Map {}`, `?.`/`??`,
  `scan…with`, event destructuring, `default` terminality all specified and largely landed;
  `GoalPattern`, `expr!`, `for (k,v)`, `..`, match-arm `Expr` bodies, guard-context rule
  missing/inconsistent (Findings 1, 2, 5).
- **§4.1 Track 3A/3B/3E/3F — Needs Fix.** `E101` scoping right; slice edges incomplete (Finding 7);
  `map[k]` typing contradicts 4C (Finding 3).
- **§4.2 Track 3C/3D — Needs Fix.** Exhaustiveness/refutable-let landed as named diagnostics;
  `GoalPattern` arity semantics presuppose missing syntax (Finding 1).
- **§5. Phase 4 (lowering) — Needs Fix.** Deterministic `Eq`/`Find`/`Linked`/`Branch` lowering
  sound; `?.`/`??`/scan lowering listed; `map[key]` assertive claim conflicts with 3B (Finding 3).
- **§6–7. Phases 5–6 — Clean.** Migration order and quine criterion sound; test matrix cites
  `E101`/`E310`/`E313`/`E315` codes that have no `DiagnosticCode` enumerators — see m-1.
- **§8 Register — Needs Text Fix.** P31 `E101` conflation residual (Finding 6); P34 summary now
  accurate on tiers but silent on operator inventory/precedence (Finding 4).

______________________________________________________________________

## 4. Minor Findings (carried + new; capped at 5)

### m-1. `E<nnn>` diagnostic codes have no `DiagnosticCode` mapping

Plan cites `E101`, `E105`, `E310`, `E313`, `E315` (lines 316, 428, 514, 516, 531) and the test
matrix repeats them (lines 740, 742, 744), but `token.hpp:77–91` defines a closed enum of eleven
named codes (`Lexical`…`Unsupported`) — no `E`-numbered taxonomy exists or is scheduled. The WIP
checker already reports the *messages* under named codes (`InvalidPosition` for index-0,
`TypeMismatch` for non-exhaustive match and refutable-let, `InvalidPosition` for nullary-goal
pattern). **Fix:** state whether `E<nnn>` becomes new `DiagnosticCode` enumerators, stable aliases,
or doc-only labels mapped onto named codes — otherwise "`E101` on literal 0" is an untestable pass
criterion.

### m-2. `?` disambiguation text mismatches impl; `expr? <op>` trap undocumented

Plan (lines 317–324) says infix `subject ? expr` "emits `TokenKind::Scan` via predictive lookahead
in `Lexer::punctuation()`". The lexer never emits `Scan` — `TokenKind::Scan` is produced nowhere
(`lexer.cpp:281–400`); instead `?` + space yields `Question`, which `binaryOperator` treats as the
scan operator at precedence 3 (`parser.cpp:50–52, 1097–1099`), and `expr?` postfix is guarded by
`!startsOperand(peek(1))` (`parser.cpp:1165`). Consequence: `opt? - 1`, `opt? * 2`, `opt? (e)`,
`opt? !e` all parse as *scans* (`opt ? (-1)` etc.), not unwrap-then-operate — a user writing
`(opt?) - 1` without parens gets a `TypeMismatch` ("requires Str") far from the cause. **Fix:**
describe the actual rule (postfix `?` iff the next token cannot start an operand; otherwise infix
scan `?`) and either document the trap or tighten the guard (e.g. require scan `?` to be followed by
`scan`/`tab(`/pattern-ish tokens).

### m-3. `tab_end()` sequencing and scanning-builtin list inconsistent

Track 2A item 4 (line 322) lists `subject()` and `pos()` as the scanning builtins; `tab_end()`
appears only in Track 3A item 6 (line 434) — a Phase-3 deliverable for a Phase-2 lexer/parser
concern, and Track 3A's own target files (`checker.cpp`, `vortex_vm.cpp`) don't include wherever
`tab_end` is registered (`checker.cpp:1034` stdlib-builtin table). **Fix:** move `tab_end()` into
Track 2A's builtin list and name its registration site.

### m-4. Multi-arm arm separators accept `;` while `;` is being banished as an operator

`PlanArmList` separators in the parser skip `Newline`, `Comma` **and `Semicolon`**
(`parser.cpp:693–695, 718–720`). Harmless today (`;` is never an operator) but it keeps `;` alive as
a *structural* separator inside the very construct P34 is cleansing, and the plan never says whether
`;` is a legal arm delimiter. **Fix:** specify arm separators as `,`/`\n` only (matching spec §7.2
`PlanArmList ::= (PlanArm ("," | "\n")*)+`) and drop `Semicolon` from the skip sets.

### m-5. `Map {}` with no contextual type silently becomes `Map<any, any>`

Track 3E item 2 covers inference "from expected context type" but never states the failure mode when
there is none; the checker returns `Type{"Map", {any, any}}` (`checker.cpp:2502`), so
`let m := Map {}` yields a map whose key/value types are `any` — `m[k]` then returns `Opt<any>` and
defeats the `K ∈ {Str, Int, CellRef}` key validation that non-empty literals get. This is the same
class of silent-default surprise as `none`/`[]` (which *do* demand annotations,
`checker.cpp:2449–2454`). **Fix:** either require an annotation/expected type for empty literals (a
diagnostic in the `E3xx` family) or state explicitly that `Map<any,any>` is intended and propagates
`any` soundly.

______________________________________________________________________

## 5. Verdict

Round 1's three MAJORs are genuinely resolved in the plan text, and the implemented frontend already
reflects most of the landed half (tokens, `?.`/`??`, `match`, multi-arm plans with terminal
`default`, event destructuring, `MicroVersion` literals, map/match/plan-arm checking). However, the
fresh audit against the accepted specs surfaces four new MAJORs: `GoalPattern` is referenced by
Track 3D but has no grammar/AST/binding deliverable and the spec's `?v` headers cannot parse; three
surface forms (`expr!`, `for (k,v)`, `coll[a..b]`) are consumed by later tracks with no Phase-2
production; bare `map[key]` is typed `Opt<V>` in 3B but assertive in 4C/spec; and P34's operator
inventory plus the 13-level precedence table — including the `?`-below-`&` ordering the WIP parser
still violates — have no owning deliverable. Five minors cover diagnostic-code mapping, the `?`
lookahead mismatch and its undocumented trap, `tab_end()` sequencing, `;` arm separators, and the
`Map {}` `any` fallback.

```text
Findings Summary:
- BLOCKING: 0
- MAJOR:    4 (GoalPattern, missing Phase-2 productions, map[k] typing conflict,
             P34 operator/precedence inventory)
- MINOR:    5 (E-code mapping, ? disambiguation mismatch + trap, tab_end sequencing,
             ';' arm separators, Map{} any fallback)

VERDICT: REVISE
```
