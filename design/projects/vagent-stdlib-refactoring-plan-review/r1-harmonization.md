# Round 1 critique: VAgent Harmonization Expert (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root. Tally: 0 BLOCKING, 1 MAJOR, 12 MINOR.

## Current-spec facts extracted (the harmonized baseline this plan must target)

Everything below was verified against the landed parser/checker/compiler, the runtime stdlib, and
the harmonization docs — not assumed. Line cites are to the files named.

### Scan operator `?` and its two forms

- The binary infix `subject ? scan_expr` is retained (P33 Form B,
  `design/vagent-language-harmonization.md:293-299`). The only `scan` keyword form is
  `scan subject with { ... }` (Form A); the parser requires `with` and lowers *both* forms to the
  same `Binary "?"` AST node (`apps/common/xanadu/vagent/parser.cpp:1550-1561`). A non-block
  expression body after `with` is also accepted.
- `?` is **precedence level 2, non-associative** — above assignment (`:=`, `<-`, level 1,
  right-assoc) and below every other binary operator: `|` 3, `&` 4, `??` 5, `or` 6, `and` 7,
  comparisons 8 (non-assoc), `..`/`to`…`by` 9 (non-assoc), `+`/`-`/`++` 10, `*`/`/`/`%` 11,
  unary/postfix 12, primary 13 (`design/vagent-agent-language.md:1387-1401`; implementation in
  `parser.cpp` `binaryOperator()` precedence climbing). Consequence: `s ? tab(a) & tab(b)` parses as
  `s ? (tab(a) & tab(b))`, so the parentheses in `src ? (tab(many(SET)) | "")` are redundant but
  harmless.
- The checker admits `tab`, `move`, `tab_end`, `find`, `match`, `upto`, `many`, `any`, `bal`,
  `subject`, `pos` as `std:goal`-gated builtins (`checker.cpp:1114-1123`; `pos` is 0-arity there).
  The compiler lowers only `tab move match many upto any find pos subject` to `Scan*` opcodes
  (`compiler.cpp:313-315`, `:4230-4285`) — **`bal` and `tab_end` have no lowering at all** and
  cannot compile. Of the admitted names, `subject`, `pos`, and `scan` are *also* real `std:goal`
  module exports (`vortex_stdlib.cpp:5633,5660,5687`);
  `tab`/`move`/`match`/`many`/`upto`/`any`/`find` are compiler builtins only, not module symbols.
- **Postfix-`?` disambiguation (landed, easy to trip):** a postfix `?` is soft unwrap only when the
  next token cannot start an operand; otherwise it is the level-2 infix scan. `opt? - 1`,
  `opt? * 2`, `opt? (e)`, `opt? !e`, `a?[1]` all parse as *scans*; `opt? + 1` parses as `(opt?) + 1`
  only because `+` cannot start an operand. Unwrap-then-index requires `(opt?)[1]`
  (`design/vagent-agent-language.md:1752-1757`; `parser.cpp` postfix loop ~1302-1314).

### Options, sigils, Boolean/goal operators

- `Opt<T>` is nominal: `Some(v)` / `none`; `opt?` soft-unwraps (`#Fail` on `none`), `opt!` /
  `opt.unwrap()` hard-unwraps (`ContractViolation`), `?.` safe-navigates, `??` null-coalesces
  without backtracking (`design/vagent-agent-language.md:1293-1298,1400,1507,1873`;
  `checker.cpp:2353-2370` unwrap cases, `:2532-2560` safe-nav/coalesce). `?ident` is a logic
  variable; prefix `!e` is generation/force-unwrap (`Opt`→payload, `List`→elements, `Str`→`Str`);
  `*e` is length.
- `and`/`or` are eager pure `Bool → Bool` (`#BOOL_AND`/`#BOOL_OR`, `checker.cpp:2457+`). `not` is
  goal-directed negation yielding `Unit`; `bool_not(b)` is the `Bool → Bool` builtin
  (`agent-language.md:1400,1974`). `&`/`|` are goal choice-point conjunction/alternation. `;` and
  newline are procedural separators only — never disjunction.
- Comparisons `== != < <= > >=` return the **operand type**, not `Bool` (`checker.cpp:2424-2439`;
  `MicroVersion` comparisons are the `Bool` exception). `if`/`while`/`for`/`where`/`not`/`&`/`|`
  positions apply a truthiness gate to any produced value (`boolGate`, `compiler.cpp:635-645`), so
  `if x == y then …` is legal — and `if cond then true else false` is the *only* way a classifier
  `def` yields `Bool`. The legacy spelling `Option<T>` still unifies with `Opt<T>`
  (`tests/xuzz/vagent_checker_test.cpp:1630-1639`).

### Indexing and the two deliberate 0-based exceptions

- Universal **1-based** indexing `[1, N]` for strings, lists, tuples; literal `0` subscript is fatal
  `E101`; negative indices count from the tail; `..` is a closed inclusive interval
  (`agent-language.md:111,303-308,1316-1350,1747-1748`).
- **Exception:** the *builtin functions* `byte_at(s, i): Opt<Int>` and `str_slice(s, from, to): Str`
  keep their 0-based contracts — `byte_at` domain `[0, size)`, `str_slice` 0-based end-exclusive —
  bridged in lowering to the 1-based VM ops (`compiler.cpp:4151-4156` and `:4188-4194`, whose
  comments explicitly say "the stdlib lexer/parser are written against" these forms).
  `byte_at(c, 0)` is therefore the first character today; it is not an `E101` violation because
  `E101` applies to `[]` subscripts, not call arguments.
- `Map<K,V>` lookup `m[k]` currently types `Opt<V>` (`checker.cpp:2343-2345`). A **tripartite lookup
  rule is a pending spec-sign-off residual**: bare `m[k]`/`m[k]!` would become assertive `V`,
  `m[k]?` soft `V`, and only `map.get(k)` would stay `Opt<V>`
  (`vagent-harmonization-and-missing-features-implementation-plan.md:858-868,1294-1296`).

### `match`, `Map`, `List`

- `match expr with { pat [where guard] => (Expr | Block), … }` is deterministic — no choice points —
  and **exhaustiveness is enforced** (non-exhaustive → `TypeMismatch`; spec §9.3,
  `agent-language.md:1902-1918`). Landed patterns include literals (`none`, `Bool`, `Str`, `Int`,
  `MicroVersion @<id>`), `_`, `?var`, constructor `S(...)`/`S{...}`, tuples `(...)`, lists `[...]`
  with `...` spread, and records (`tests/xuzz/vagent_checker_test.cpp:1400-1702,2162-2210`;
  `compiler.cpp:2744-2799`). `let Pat := e else { … }` requires a diverging `else` for refutable
  patterns (`E313`, `checker_test.cpp:2213-2245`).
- `Map<K,V>` is a tree-backed BST map: `Map { k: v }` literals (colon, not `=>`), `m[k]:=v`
  mutation, `m.get/has/keys/len/values`, `for (k, v) in m`; `List<T>` is read-only — `xs[k]:=v` is
  refused (`compiler.cpp:1052-1066`); `++` concatenates `Str`/`List` (`checker.cpp:2445-2450`).

### Goal/agent declarations and handlers

- `predicate name(args)` is a top-level fact with no body; `question` likewise;
  `goal … achieve|perform|maintain { succeed when | drop when | holds }` is a top-level BDI
  objective; `plan … for Goal` with `case pat [where g] =>` / `where g =>` / `default =>` arms is an
  agent/behavior *member* (`parser.cpp:757-839`). `believe`/`revise`/`forget`/`tell`/`untell` are
  actions; `believes`/`findall` are expression forms; `await`/`ask`/`achieve`/`adopt`/`yield` are
  suspension positions.
- `on Event` handlers accept **both** `where guard` (canonical) and the deprecated `[guard]` bracket
  form (`parser.cpp:637-649`), plus `on +fact`/`on -fact` belief handlers and `as`/record
  destructuring bindings (`parser.cpp:583-669`). The two *live* stdlib files still use bracket
  guards: `compiler.vagent:62,77`, `coordinator.vagent:56,63,72,78`.

### Comments and other landed trivia

- VAgent comments are `//` line and `/* */` block only (`lexer.cpp:420-445`) — there is no `#`
  comment form. `for x in xs` admits lists, maps (with `(k,v)` destructuring), and inclusive ranges
  — **not** strings (`checker.cpp:2914-2926`). `cells"…"` is one token with no intervening
  space/comment (`agent-language.md:1776`). Naming: PascalCase types/events/goals/agents, snake_case
  predicates/fields/locals/methods.

## BLOCKING

None.

## MAJOR

### 1. (§4 Track B, lines 180-188) The `is_digit` rewrite sketch is ill-typed and reintroduces the defect WS2 removes

**Problem:** The committed P1 sketch unwraps with `?` and then tests the result against `none`:

```vagent
let code := byte_at(c, 0)?        // soft-unwrap; none on empty → else arm
if code == none then false
else if code >= 48 then if code <= 57 then true else false
else false
```

Two independent defects:

1. After `expr?` soft-unwrap, `code` is `Int`, never `none` — `code == none` compares `Int` with the
   `none` literal and cannot typecheck (`expectType(right, left)` in the comparison path,
   `checker.cpp:2424-2439`), and the arm is dead even if it did. The comment "none on empty → else
   arm" misdescribes soft-unwrap: `opt?` on `none` emits `#Fail` (`agent-language.md:1293-1295`), so
   on `byte_at(c, 0) == none` (empty string) the `let` fails and the whole `def` fails — there is no
   "else arm" reached. That is precisely defect #2 the plan itself diagnoses at lines 156-159
   ("Failure propagates, it doesn't return `false`").
1. As written the def can never return `false` for the empty input; it returns goal-failure — the
   same "correct only by accident via `== true` callers" semantics WS2 exists to eliminate.

**Evidence:** Plan lines 180-188 (sketch) vs. plan lines 152-161 (the three defects);
`checker.cpp:2353-2370` (`SoftUnwrap` requires `Opt`, yields payload type; `none`→`#Fail` at run
time per `agent-language.md:1293-1295`). Live in-stdlib precedent for the correct shape already
exists: `fragment.vagent:64-80` keeps the `Opt<Cell>` un-unwrapped, tests `head != none`, then
hard-unwraps with `head!` inside the branch.

**Fix:** Keep the `Opt<Int>` and mirror the `fragment.vagent` idiom (or use `match`, which is
exhaustive-checked):

```vagent
def is_digit(c: Str): Bool {
  let code := byte_at(c, 0)          // Opt<Int>; none on empty
  if code != none then {
    let n := code!                    // hard unwrap — safe, != none proved it
    if n >= 48 then if n <= 57 then true else false else false
  } else false
}
```

or

```vagent
match byte_at(c, 0) with {
  Some(?n) => { if n >= 48 then if n <= 57 then true else false else false }
  none     => false
}
```

(`Some(?n)` + `none` is exhaustive for `Opt<Int>`, per `checker_test.cpp:2162-2172`.) State
explicitly that `?`-unwrap is *wrong* here because its failure channel cannot express "return false"
— that is the whole point of Track B. Also note `byte_at`'s index is deliberately 0-based (see
MINOR-6), so `byte_at(c, 0)` stays.

## MINOR

### 1. (§2, line 64) Scan-builtin list contains two names that cannot compile, and mislabels the export surface

**Problem:** "Its operands are the scan builtins
`tab move match many upto any find pos subject bal tab_end` — *compiler builtins*, not real
`std:goal` exports." `bal` and `tab_end` are admitted by the checker (`checker.cpp:1121,1117`) but
have **no compiler lowering** — they are absent from `kBuiltins` (`compiler.cpp:313-315`) and
`emitValue`, so any call fails compilation. Conversely `pos`, `subject`, and `scan` *are* real
`std:goal` module exports (`vortex_stdlib.cpp:5633,5660,5687`), so "not real `std:goal` exports" is
only true of the `tab/move/match/many/upto/any/find` subset. `pos` is also 0-arity in the checker
(`checker.cpp:1123`).

**Evidence:** `checker.cpp:1114-1123` vs. `compiler.cpp:313-315` and `vortex_stdlib.cpp:5633-5687`.

**Fix:** Split the bullet: "checker-admitted scan names:
`tab move tab_end find match upto many any bal subject pos`; compiler-lowered:
`tab move match many upto any find pos subject` (`bal`/`tab_end` are checker-only — do not use);
`subject`/`pos`/`scan` are additionally real `std:goal` exports."

### 2. (§2, lines 55-58 and §5) `match` bullet omits landed pattern forms and the exhaustiveness requirement

**Problem:** The facts list `StrLit`/`IntLit`/`BoolLit`/`none`/`?var`/`_`/ctor patterns only. Landed
also includes tuple, list (with `...` spread), record, and `MicroVersion` patterns
(`compiler.cpp:2744-2799`; `checker_test.cpp:1494-1702`). More importantly the bullet omits that
**non-exhaustive matches are rejected** (`agent-language.md:1914-1915`;
`checker_test.cpp:2174-2185`), so every §5 if-chain→`match` conversion must add a `_ =>` arm or a
complete literal/constructor cover — `opcode_kind`'s "unknown→`0`" behavior becomes an explicit
`_ =>` arm, not an omission.

**Fix:** Extend the bullet with the full pattern grammar and "exhaustiveness is enforced;
conversions need a catch-all arm."

### 3. (§4 lines 199-203, §5 line 235, §7 lines 311-312) `operator_precedence` fix lacks the canonical table and a future-proof lookup spelling

**Problem:** The plan correctly flags `?`=8 and the missing operators but never states the correct
table, inviting a fourth stale copy. The canonical 13 levels are `:=`/`<-` 1 (right-assoc), `?` 2
(non-assoc), `|` 3, `&` 4, `??` 5, `or` 6, `and` 7, comparisons 8 (non-assoc), `..`/`to`…`by` 9
(non-assoc), `+`/`-`/`++` 10, `*`/`/`/`%` 11, unary/postfix 12, primary 13
(`agent-language.md:1387-1401`). Two follow-ons: (a) `m[op] ?? 0` works today because bare `m[k]`
types `Opt<V>` (`checker.cpp:2343-2345`) but **breaks** if the pending tripartite map-lookup rule
lands (bare `map[k]`→assertive `V`, impl plan `:858-868`) — `m.get(op) ?? 0` is correct under both
regimes; (b) `is_unary_operator` (`parser.vagent:113-118`) is also stale — it omits `*` (prefix
length, spec level 12) and lists `!` without distinguishing prefix generation from postfix hard
unwrap.

**Fix:** Inline the 13-level table in the plan (or the §3.4 canonical-vocabulary appendix) and
specify `Map<Str,Int>` + `m.get(op) ?? 0`; extend the stale-vocab sweep to `is_unary_operator`.

### 4. (§6, line 297) `or` cannot replace `is_keyword`'s `|` chain — operands are `Str`, not `Bool`

**Problem:** "a `match`/`or`/set form is the Tier-2-clean version." `or` requires `Bool` operands
(`checker.cpp:2457+`), but `w == "static"` returns the `Str` operand type (`checker.cpp:2439`), so
an `or` chain is a `TypeMismatch`. Only `match` works — and it is strictly better than either:
`match w with { "agent" => true, …, _ => false }` returns a real `Bool` and fails never, eliminating
the goal-failure-as-false semantics the plan elsewhere tolerates.

**Fix:** Drop `or` from the suggestion (or note it needs `== true`-wrapped comparisons, which is
worse); recommend `match` with StrLit arms.

### 5. (§4 Track B, §8 P1) The landed postfix-`?`/scan disambiguation trap is undocumented where it matters most

**Problem:** P1 adds many `expr?` soft-unwrap sites. The landed rule (`agent-language.md:1752-1757`)
makes `f()? - 1`, `xs?[i]`, `opt? (e)`, `opt? !e` parse as *scans* — a `Str`-subject requirement
then fails confusingly on `Opt`/`Int` subjects. The plan's own sketch is safe (`?` before newline),
but nothing warns implementers.

**Fix:** Add one line to §2 or the P0 probe list: "postfix `?` unwrap must not be immediately
followed by an operand-starting token (`- * ( ! [`); parenthesize `(opt?)[i]` / `(opt?) - 1` when
needed."

### 6. (§4 Track B) `byte_at`/`str_slice` are deliberate 0-based exceptions to P31 — say so

**Problem:** `byte_at(c, 0)` is correct *today* only because these two builtins keep 0-based
contracts bridged to the 1-based VM ops (`compiler.cpp:4151-4156`, `:4188-4194` — the comments say
the stdlib lexer/parser are written against them). The plan never notes the exception, so a
harmonization-minded implementer could "fix" the index to 1 (off-by-one everywhere) or fear an
`E101` that does not apply to call arguments.

**Fix:** One sentence in §2: "`byte_at`/`str_slice` are the sanctioned 0-based builtins; `s[i]`
subscripts are 1-based with `E101` on literal 0."

### 7. (§5, lines 252-255) Verification caveat overstates what is unexercised, and P0 probes need firing agents

**Problem:** "`match`/`Map` inside member `def`s … is unexercised in `.vagent` form — all match/Map
tests drive expressions/statements via `Parser().parseExpression()`." The *checker* path is
exercised: `VagentCheckerTest` parses whole programs with `agent A { def f … match/Map/unwrap … }`
(`checker_test.cpp:1594-1640,2162-2245`). What is genuinely unexercised is the compile/executor path
for member-def bodies — and per §1 the refactor's gate is checker-clean + R1-parse anyway, so the
executable P0 probes must fire member defs through `on` clauses (bare member defs cannot run —
`MemberDefCallRefusesOutsideAgentScope`), which the plan does not state.

**Fix:** Correct the caveat ("checker-clean is proven for member-def `match`/`Map`; only
emit/executor lowering is unexercised") and note P0 probes need an `agent { on Ev { … } }` shape.

### 8. (§7) Omits the deprecated `on Event [guard]` bracket syntax still used by the two live files

**Problem:** `on CompileRequested as a [a.text == ""]` etc. appear in `compiler.vagent:62,77` and
`coordinator.vagent:56,63,72,78`. Both `[guard]` and `where guard` parse (`parser.cpp:637-649`);
`where` is canonical per the harmonization docs. The plan's cross-cutting list misses this entirely.

**Fix:** Add a §7 bullet: migrate live-file `[guard]` → `where guard` (trivial, but re-verify the
two live/tested agents), or record it as deliberately deferred with the reason.

### 9. (§3 line 100, §5) `#` is not a VAgent comment — the canonical vocabulary must record `//`/`/* */`

**Problem:** `lexer.vagent:176-194` skips `#` line comments in the *target* language it lexes, but
VAgent comments are `//` and `/* */` only (`lexer.cpp:420-445`). The plan notes the divergence as a
fact but, since `skip_whitespace_and_comments` is slated for deletion (§3 item 3), the correct
comment forms would be lost rather than recorded.

**Fix:** In the §3.4/§9.5 canonical-vocabulary appendix, record comment syntax (`//`, `/* */`),
`cells"…"` adjacency, `@<id>` MicroVersion literals, and the escape set — not just char classes and
keywords.

### 10. (§2) "Verified language facts" omits the `not` / `bool_not` / `!` / `?` sigil cluster

**Problem:** §2 covers `?` scan but never states that `not` is goal-negation → `Unit` (not `Bool`
negation), `bool_not` is the `Bool → Bool` builtin, prefix `!` is generation, postfix `!` is hard
unwrap, and postfix `?` is soft unwrap (`agent-language.md:1400,1873`; `checker.cpp:2353-2370`). An
implementer reaching for `not is_digit(c)` gets `Unit`, and `!`/`?` confusion is exactly the
sigil-overload hazard §9.1 defers.

**Fix:** Add a bullet to §2 and to the canonical vocabulary.

### 11. (§3 table line 119, §5 line 227) `is_keyword` has 30 disjuncts, not 25

**Problem:** Evidence says "25 `|`-disjuncts"/"25-way". `lexer.vagent:53-63` contains 30 `w == "…"`
terms
(`agent on plan var let def if then else while import return fail code cells static splice true false none not match believes event record where to by yield consume`).

**Fix:** Correct the count (or say "~30").

### 12. (§6b, lines 279-287) Goal-form description is loose about which forms are actions vs. clauses vs. handlers

**Problem:** "`predicate` facts + `believe` + `holds believes`/`revise`/`forget` over `d.clause`
ranks" mixes layers: `believe`/`revise`/`forget` are *actions* (statements), `holds` is a goal
*clause* (`goal … maintain { holds Expr }`), and the landed idiom for reacting to belief events is
`on +fact(?x)`/`on -fact` handlers (`parser.cpp:597-599`). Since this is the deferred Phase-5
done-condition, precision now prevents a wrong target later.

**Fix:** Reword as "`predicate` decls + `believe`/`revise`/`forget` actions + `on ±fact` handlers

- `holds believes` goal clauses over `d.clause` ranks."

VERDICT: NOT CONVERGED
