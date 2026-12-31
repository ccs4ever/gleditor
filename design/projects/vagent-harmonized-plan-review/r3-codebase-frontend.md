# Round 3 Critique: Codebase Expert — VAGENT FRONTEND shard

**Target**: `design/vagent-harmonization-and-missing-features-implementation-plan.md` (Phase 2
Tracks 2A–2C, Phase 3 type-checking anchors, frontend pipeline anchors)

**Repo root**: `/data/git/gleditor-restore/.worktrees/metacircular-compiler` — all paths below are
relative to that root; code verified at commit `0a9369ff`.

**Shard**: `token.{hpp,cpp}`, `lexer.cpp`, `parser.cpp`, `ast.hpp`, `ast_clone.cpp`,
`checker.cpp` (type-checking anchors only), `resolve.cpp`, `r1_ast.{hpp,cpp}`.
`expand.cpp`/`frontend.*` carry no `file:line` anchors in the doc — nothing to verify there.

Tally: 0 BLOCKING, 2 MAJOR, 12 MINOR.

______________________________________________________________________

## BLOCKING

None. Every cited file, symbol and `ExprKind`/`TokenKind`/`DiagnosticCode` name exists; no
hallucinated methods or signatures found. The Track 2B r2-correction (`ast.cpp`/`exprKindName()`
nonexistent) is accurate — kind tags live in `r1_ast.cpp` and the vocabulary in `r1_ast.hpp`.

## MAJOR

- **M-01 — `checker.cpp:2290–2293` does not show MicroVersion→`Bool`.** Track 3F item 2 (doc line
  618) claims "relational comparisons between `MicroVersion` operands yield `Bool`
  (`checker.cpp:2290–2293`)". The cited lines are the tail of the ordered-comparison operand-kind
  `require` (`TypeMismatch`, "ordered comparisons require numeric, Str, Time, Duration or
  MicroVersion operands"). The actual yield is `checker.cpp:2281–2284`
  (`if (left.name == "MicroVersion" || right.name == "MicroVersion") { expectType(...);
  return named("Bool"); }`), and the "strict type isolation" `expectType` calls are `:2282`/`:2285`
  — all outside the cited range. FIX: cite `checker.cpp:2280–2294` (whole `comparison()` arm) or
  `:2281–2284` for the `Bool` yield.

- **M-02 — "`where Expr` guards typed `Bool`" overstates landed checking.** Track 3D item 1 (doc
  line 652) lists "`where Expr` guards typed `Bool`" as LANDED. Guards route through
  `Checker::condition` (`checker.cpp:1677–1689`, invoked for plan/arm guards at `:3366`/`:3391`),
  which sets a pure context and rejects *bare* `Bool` values that are not explicit comparisons —
  but it never requires `Bool`: the inferred type is returned and discarded by every caller, so a
  non-`Bool` guard (e.g. `where 42`) type-checks silently. FIX: either specify `expectType(value,
  named("Bool"))` inside `condition()` as residual work, or reword to "guards condition-checked
  (pure; `Bool` must be an explicit comparison)".

## MINOR

- **m-01 — `token.hpp:50–64` clips `Question`.** Doc line 361–363 lists 13 tokens ending in
  `Question`; `Question` is `token.hpp:65`, one line past the cited range (`KwMap`…`LogicVariable`
  occupy `:53–64`). All named kinds exist; `DotDot`, a cut token and `and`/`or` kinds are correctly
  absent. FIX: cite `token.hpp:50–65`.

- **m-02 — `lexer.cpp:308–392` is a loose span for `MicroVersionLiteral`.** The `@`-literal
  production (scan `[0-9a-zA-Z_]+`, `HEAD`/`head` shortcut, `MicroversionId::parse`
  canonicalization, lexical diagnostic on malformed input) is `lexer.cpp:371–393`; `:308–392`
  runs from `case '.'` through `case '@'`. Claims themselves verified (`?`+ident→`LogicVariable`
  `:336–341`, `?`+other→`Question` `:342`, `..`→`Dot Dot` `:308–314`). FIX: cite `lexer.cpp:371–393`
  for the literal, keep `:281–400` for `punctuation()`.

- **m-03 — `r1_ast.hpp:20–55` mis-ranges the kind vocabulary.** `kR1AstKinds` spans `:13–54`
  (`"lit.int"`…`"plan.arm"`); the cited range starts mid-array at `"unary"` (`:20`) and ends one
  line past `};`. All new-node tags (`match`, `match.arm`, `safenav`, `coalesce`, `map`, `tuple`,
  `pattern.*`, `lit.microversion`, `plan.arm`) are present. FIX: cite `r1_ast.hpp:13–54`.

- **m-04 — `r1_ast.cpp:223–255` "`kindTag`" is imprecise.** `kindTag` is a local `string_view`
  inside `marshalAstToR1` (declared `:80`), not a function; the new-kind tag assignments run
  `:223–256` (`lit.microversion` at `:256`), and the unmarshal-side tag→`ExprKind` map (`:427–453`)
  is uncited. FIX: cite "`marshalAstToR1` kindTag switch `:222–257`, `unmarshalR1ToAst` `:427–453`".

- **m-05 — `r1_ast.cpp` marshal ranges drift ±1 line each.** Cited `78–320, 325–515, 517–620,
  659+`; actual bounds: `marshalAstToR1` `:77–322`, `unmarshalR1ToAst` `:324–514`,
  `marshalDeclToR1` `:516–620`, `marshalProgramToR1` `:622–656` (falls in the uncited gap),
  `unmarshalR1ToDecl` `:658–739`, `unmarshalR1ToProgram` `:741–773`. `plan.arm` marshal `:587–611`
  and unmarshal `:704–724` verified. FIX: cite `r1_ast.cpp:77–773` or per-function bounds.

- **m-06 — `resolve.cpp:413–700` undershoots `Resolver::walk`.** The function spans `:413–764`;
  every new-`ExprKind` case is inside the cited range (`MicroVersionLiteral`/`WildcardPattern`
  `:434–435`; `Map`/`SafeNav`/`Coalesce`/patterns `:498–511`; `Match` `:512`; `MatchArm`
  `:516–527`), so the "walk covers all new kinds" claim holds — the range just stops mid-switch.
  `DeclKind::Plan`→`planArms` at `:850–858` is exact. FIX: cite `resolve.cpp:413–764`.

- **m-07 — `checker.cpp:2522–2524` clips two key-type disjuncts.** The allowed set
  `{Str, Int, Cell, CellRef, MicroVersion, Bool}` spans `:2520–2523`; the cited range shows
  `Cell`/`CellRef`/`MicroVersion`/`Bool` + the `require` but misses `"Str"`/`"Int"` at `:2521`.
  The "wider than spec" claim is verified. FIX: cite `checker.cpp:2519–2528`.

- **m-08 — `checker.cpp:2587, 2607, 2612` — third site emits a different message.** Doc line 636
  quotes `TypeMismatch` "Non-exhaustive match; missing variants:" for all three. `:2587–2589`
  (Bool) and `:2607–2609` (Opt) emit that prefix; `:2612–2613` emits "Non-exhaustive match;
  missing wildcard or variable arm". FIX: cite `:2587, 2607` for the quoted text and note `:2612`
  separately, or quote both diagnostics.

- **m-09 — `parser.cpp:1440–1451` clips the `for` head.** The production opens at `:1435`
  (`acceptWord("for")`), `for believes` runs `:1436–1443`; the cited range covers only the tail.
  The deliverable's own anchor `parser.cpp:1445` (`result->binding = identifier().text`) is exact,
  as is `checker.cpp:2739–2756` for the dead `names.size()==2` branch (parser never populates
  `Expr::names` on `For` — verified: only `Record`/`RecordPattern` write `names`). FIX: cite
  `parser.cpp:1435–1451`.

- **m-10 — "`SubscriptAssignStmt`" has no dedicated parser production.** Track 2C item 4 (doc
  line 473) lists it under `parser.cpp:1375–1400`, which contains only the `Map { k: v }` literal
  (`:1377–1398` → `ExprKind::Map` with alternating key/value children). `map[k] := v` parses as a
  generic `Binary ":="` (`Assign`/`RevAssign` precedence-2, `parser.cpp:47–49`, emit `:1097–1098`)
  and is validated by `place()` Index→`Map` (`checker.cpp:1581–1584`) + the `Binary ":="` arm
  (`:2221–2233`) — the capability is landed, the named production is not. FIX: drop the EBNF name
  or cite the `:=`/`place` path.

- **m-11 — guard-context claim omits the `on Event where` site.** Doc lines 496–500 say
  `headerExpression()` (record literals disabled, def `parser.cpp:488–491`) guards "single-arm
  `plan… where` and `on Event where`" citing `:488–491, 662–664`. The plan site `:662–664` is
  exact; the handler site is `parser.cpp:579–580` (`result.guard = headerExpression()`), uncited.
  Multi-arm `expression()` guards `:704–713` and match-arm `:1364–1365` verified. FIX: add
  `parser.cpp:579–580` to the citation.

- **m-12 — assorted one-line drifts.** (a) `checker.cpp:1034` cited for `subject()`/`pos()`/
  `tab_end()` — `tab_end` is exact at `:1034`; `subject()`/`pos()` sit at `:1039–1040` in the same
  builtin lambda. (b) The quoted diagnostic "Index 0 is invalid in 1-based indexing" is a prefix
  of the actual detail "…; indices start at 1" (`checker.cpp:1571`, `:2330`). (c) Doc line 380
  says "`?` followed by space → `TokenKind::Question`" — actually *any* `?` not followed by `?`,
  `.`, or an identifier-start yields `Question` (`lexer.cpp:342`); the space case is one instance.
  (d) `parser.cpp:693–695, 718–720` Semicolon separators verified (`Newline`/`Comma`/`Semicolon`
  skip loops at `:693–696`, `:718–721`; terminal-`default` `fail` at `:698`). FIX: adjust anchors
  or accept as trivial.

## Verified-clean highlights (no action)

- `ast.hpp:92–103` = exactly the 12 claimed `ExprKind` variants; `PlanArm` `:196–201`;
  `planArms` `:239`; `target`/`planBindings` `:234–236`; no `HardUnwrap`/`SoftUnwrap`/`Slice`/
  `GoalPattern` kinds exist — consistent with all four being spec residuals.
- `ast_clone.cpp:59–66` deep-clones `planArms`; `cloneExpr` is kind-agnostic (covers new kinds).
- `parser.cpp`: `binaryOperator` `:43–78` with the claimed divergences (`&`=1, `?`/`Scan`=3
  non-assoc, `to`=4, `|`/`??`=5); `s ? e1 & e2`→`(s ? e1) & e2` confirmed by precedence climb;
  `postfix()` `:1130–1176` handles only `(`,`[`,`.`,`?.`,`?` — `opt!` is a syntax error; `?`-trap
  mechanism `!startsOperand(peek(1))` at `:1165` verified for all four cited shapes; `plan()`
  `:650–728`, `pattern()` `:882–1004`, `match` `:1330–1374` (arm body requires `block()` `:1369`),
  `Map {}` `:1375–1400`, `@`-literal `:907`/`:1295–1297`, `scan…with` `:1401–1413` all exact.
- `checker.cpp`: literal-0 `InvalidPosition` at `:1569–1573`/`:2327–2332`; `?`/`!` unwraps
  `:2188–2208` (note: `!` also unwraps `Opt<T>`→`T` at `:2198–2200` — strengthens, not
  contradicts, the distinct-`HardUnwrap` argument); bare `map[k]`→`Opt<V>` `:2343–2345`;
  `Map{}`→`Map<any,any>` `:2502` with bidirectional expected-type path `:2497–2501`; `Map` infer
  `:2496–2530`; method typing `:1431–1459` (`get`→`Opt<V>`, `contains`|`has`→`Bool`, `keys`,
  `len`); `Match` infer+exhaustiveness `:2531–2618`; `let`-pattern refutable/`else`-diverge
  `:2414–2434`; `For` 2-tuple dead branch `:2739–2756`; `MicroVersionLiteral`→`MicroVersion`
  `:3098`; `"Some"` capital-S `:2025`; hypertime signatures `:1055–1081`; plan-arm scope
  `:3342–3363`, name-keyed `parameters.find(name)` `:3349–3357`, nullary-goal
  `InvalidPosition` "Cannot match pattern on nullary goal; use where or default" `:3371–3374`.
- `DiagnosticCode` enum `token.hpp:77–91` contains every code the E-alias note maps
  (`InvalidPosition`, `Lexical`, `Syntax`, `TypeMismatch`); `and`/`or` confirmed absent from
  `isReservedWord` (`token.cpp:8–77`) and from `TokenKind`.
- `resolve.cpp:850–858` `DeclKind::Plan` arm walk exact; `bindPattern` covers pattern kinds.
