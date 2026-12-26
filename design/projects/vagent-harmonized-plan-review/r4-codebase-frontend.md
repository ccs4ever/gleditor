# Round 4 Critique: Codebase Expert — VAGENT FRONTEND shard

**Target**: `design/vagent-harmonization-and-missing-features-implementation-plan.md` (Phase 2
Tracks 2A–2C, Phase 3 type-checking anchors, §8 P33/P36 register rows)

**Repo root**: `/data/git/gleditor-restore/.worktrees/metacircular-compiler` — all paths below are
relative to that root; code verified at commit `0a9369ff`. Doc is a dirty working-tree file
(`git status`: ` M`); it was observed mid-edit during this review (`lexer.cpp:308–392` →
`lexer.cpp:371–393` at doc line 383 changed between reads) — all citations below re-verified
against the final observed state.

**Shard**: `token.{hpp,cpp}`, `lexer.cpp`, `parser.cpp`, `ast.hpp`, `ast_clone.cpp`,
`checker.cpp` (type-checking anchors only), `resolve.cpp`, `r1_ast.{hpp,cpp}`.

Tally: 0 BLOCKING, 0 MAJOR — 5 unresolved R3 MINOR + 2 new MINOR (all citation drift, non-blocking).

______________________________________________________________________

## R3 MAJOR fixes — verified landed and correct

- **FE-M01 RESOLVED** — Track 3F item 2 (doc line 631) now cites `checker.cpp:2280–2284` for the
  `MicroVersion`→`Bool` yield. Verified: `if (comparison(expression.text))` opens `:2280`, the
  `MicroVersion` arm `:2281–2284` contains `expectType(right, left, …)` `:2282` and
  `return named("Bool")` `:2283`; the ordered-comparison operand `require` diagnostic is
  `:2286–2293` (message `:2291–2292`), so the doc's clarification ":2290–2293 is the
  ordered-comparison operand diagnostic" identifies the right statement tail. Track 3F target
  files still cite `checker.cpp:…2281–2293…` (line 625), which spans the whole comparison arm —
  consistent.
- **FE-M02 RESOLVED** — Track 3D item 2 (doc line 667) relabeled **LANDED (partial)** and now
  states the residual gap explicitly. Verified: `Checker::condition` `checker.cpp:1677–1689`
  sets `context.pure = true`, infers, and rejects only *bare* `Bool` non-comparisons
  (`"a Bool condition must compare with '==' or '== false'"` `:1685–1687`); the inferred `Type`
  is returned and discarded, so non-`Bool` guards pass. Call sites confirmed: single-arm plan
  guard `condition(*decl.guard, …)` `checker.cpp:3366`, arm guard `condition(*arm.guard, …)`
  `:3391`.

## R3 MINOR fixes — verified landed

- **m-01 FIXED** — `token.hpp:50–65`: all 13 listed kinds present (`KwMap` `:53` … `Question`
  `:65`); `Question` is exactly `:65`.
- **m-02 FIXED** — `lexer.cpp:371–393` now cited for `MicroVersionLiteral`; the `case '@'`
  production is exactly `:371–393` (`[0-9a-zA-Z_]+` scan `:372–375`, `HEAD`/`head` `:376–380`,
  `MicroversionId::parse` + canonicalization `:381–386`, lexical diagnostic `:387–390`,
  bare `At` `:392`).
- **m-03 FIXED** — `r1_ast.hpp:13–54` is exactly `kR1AstKinds`; all new tags present (`match`
  `:41`, `match.arm` `:42`, `safenav`/`coalesce`/`map`/`tuple` `:43–46`, `pattern.*` `:47–51`,
  `lit.microversion` `:52`, `plan.arm` `:53`).
- **m-06 FIXED** — `resolve.cpp:413–764` is exactly `Resolver::walk` (`}` `:764`); new-kind
  cases inside (`MicroVersionLiteral`/`WildcardPattern` `:434–435`; `Map`/`SafeNav`/`Coalesce`/
  patterns `:498–511`; `Match` `:512`; `MatchArm` `:516–527`). `DeclKind::Plan`→`planArms`
  `:850–858` exact.
- **m-07 FIXED** — `checker.cpp:2520–2526` covers `const bool allowed` `:2520` and all six
  disjuncts `Str`/`Int`/`Cell`/`CellRef`/`MicroVersion`/`Bool` `:2521–2523` (require tail
  `:2527` outside, claim fully supported).
- **m-08 FIXED** — exhaustiveness split now cites `checker.cpp:2587, 2607` for
  "Non-exhaustive match; missing variants:" (Bool `:2587–2589`, Opt `:2607–2609`) and `:2612`
  for "…missing wildcard or variable arm" (`:2612–2614`). Exact.
- **m-10 FIXED** — doc line 481–483 now states `m[k] := v` parses as generic `Binary ":="` and
  that no `SubscriptAssignStmt` production exists. Verified: `parser.cpp:1375–1400` contains
  only the `Map {}` literal (`:1377–1398` → `ExprKind::Map` alternating key/value children
  `:1386–1390`) plus an `Identifier` fallback `:1399`; `:=`/`<-` are precedence-2
  right-associative operators (`parser.cpp:47–49`) emitted as `ExprKind::Binary` `:1097–1098`.

## Unresolved R3 items (all MINOR, non-blocking citation drift)

- **m-04 — `kindTag` range still clips `lit.microversion`.** Doc line 428 cites
  `r1_ast.cpp` `kindTag` `:223–255`; new-kind tag assignments actually run `:223–256` —
  `kindTag = "lit.microversion"` is `r1_ast.cpp:256`, one line outside the cited range, and the
  unmarshal-side tag→`ExprKind` map (`:427–450`, error `:451–454`) remains uncited. FIX: cite
  `:223–256` and add `unmarshalR1ToAst :427–454`.
- **m-05 — `r1_ast.cpp` marshal ranges still drift.** Doc line 421 still cites
  `r1_ast.cpp:78–320, 325–515, 517–620, 659+`; actual bounds `marshalAstToR1 :77–322`,
  `unmarshalR1ToAst :324–514`, `marshalDeclToR1 :516–620`, `marshalProgramToR1 :622–656`
  (uncited gap), `unmarshalR1ToDecl :658–739`, `unmarshalR1ToProgram :741–773`. Every cited span
  still covers its function body and `plan.arm` marshal/unmarshal (`:587–611`, `:704–724`) sit
  inside cited ranges, so the "marshal/unmarshal every new node" claim holds — imprecision only.
  FIX: cite `r1_ast.cpp:77–773` or per-function bounds.
- **m-09 — `for` head still clipped.** Doc line 457 target files still cite
  `parser.cpp:1440–1451`; the production opens `parser.cpp:1435` (`acceptWord("for")`),
  `for believes` runs `:1436–1443`, plain `for` `:1444–1451`. The deliverable's own anchor
  `parser.cpp:1445` (`result->binding = identifier().text`) is exact. FIX: cite `:1435–1451`.
- **m-11 — `on Event where` guard site still uncited.** Doc lines 505–509 cite
  `parser.cpp:488–491, 662–664` for `headerExpression()` guards of "single-arm `plan… where`
  and `on Event where`"; the handler site `result.guard = headerExpression()` is
  `parser.cpp:579–580` (the `[guard]` bracket alternative `:581–586` uses `expression()` with
  records allowed — an extra nuance worth one clause). FIX: add `parser.cpp:579–580`.
- **m-12 — trivial one-line drifts, unchanged.** (a) `checker.cpp:1034` cited for
  `subject()`/`pos()`/`tab_end()` (doc lines 411, 555): `tab_end` is exact `:1034`, but
  `subject()`/`pos()` are `:1039–1040` in the same `goalImported` builtin block `:1031–1041`.
  (b) Doc line 547 quotes "Index 0 is invalid in 1-based indexing" — a prefix of the actual
  detail "…; indices start at 1" (`checker.cpp:1571`, `:2330`). (c) Doc line 388 says "`?`
  followed by space → `TokenKind::Question`" — actually any `?` not followed by `?`, `.`, or an
  identifier-start yields `Question` (`lexer.cpp:327–342`). (d) `parser.cpp:693–695, 718–720`
  separator citations (doc line 471): skip loops actually span `:693–696` and `:718–721`.

## New MINOR (introduced by other lanes' R3 fixes)

- **n-01 — P36 register row: "`goalPattern` AST field (`ast.hpp:234–236`)" reads as if the field
  exists there.** Doc line 1046. `ast.hpp:234–236` is `target`/`goalKind`/`planBindings` — the
  `Decl` fields to be *extended* (Track 2B item 4, doc line 445, uses the same cite correctly).
  `goalPattern` does not exist yet (`Decl` `ast.hpp:227–251` has no such member). FIX: reword to
  "extend `target`/`planBindings` (`ast.hpp:234–236`) with `goalPattern`".
- **n-02 — Track 2C target files cite `parser.cpp:882–925` for `pattern()`, which actually spans
  `:882–1004`.** Doc line 456. The cited range covers wildcard/`?var`/literals/`MicroVersionLiteral`
  (`:907`)/`TuplePattern` but stops before `ListPattern`/`RecordPattern`/`CtorPattern`
  (`:928–1002`); the deliverable's claim that `pattern()` covers all of them is true — only the
  target-files span is partial. FIX: cite `parser.cpp:882–1004`.

## New-citation spot checks (P33/P36 register rows) — verified

- **P33 row (doc line 1043)**: file list `token.hpp`, `lexer.cpp`, `parser.cpp`, `ast.hpp`,
  `ast_clone.cpp`, `r1_ast.hpp`, `r1_ast.cpp`, `resolve.cpp` — all exist; `HardUnwrap`/
  `SoftUnwrap` are correctly framed as additions needing clone/unmarshal/resolve coverage.
  `ast_clone.cpp` `cloneExpr` is kind-agnostic (verified `:59–66` `planArms` deep-clone;
  `cloneDecl` copies `target`/`goalKind`/`planBindings` `:40–42`).
- **P36 row (doc line 1046)**: `parser.cpp:656–660` — `result.target = identifier().text` `:656`,
  `planBindings = identifierList()` `:659`; `identifierList()` `:430–435` calls `identifier()`
  which `expect`s `TokenKind::Identifier` only (`:215–218`), so `?v` (`LogicVariable`) is rejected
  today — claim exact. `checker.cpp:3349–3357` — `parameters.find(name)` `:3350` with the
  `env[name]` insert `:3354–3357` — exact.

## Re-verified anchors (whole-doc frontend sweep, no action)

- `token.cpp:8–77` `isReservedWord`: `Map`/`match`/`case`/`default`/`with` present; `and`/`or`
  absent (doc lines 372, 399, 1044 claims hold). `TokenKind::DotDot` absent from `token.hpp`.
- `lexer.cpp:281–400` `punctuation()` exact; `?`-disambiguation `?ident`→`LogicVariable` `:336–341`,
  `?`+other→`Question` `:342`, `..`→`Dot Dot` `:308–314` (doc's "`..` lexes as `Dot Dot`" claim —
  `Ellipsis` is `...`, two dots are `Dot` `Dot` — verified).
- `parser.cpp:43–78` `binaryOperator` exact; divergences confirmed (`&`=1 `:45–46`, `:=`/`<-`=2
  right-assoc `:47–49`, `?`/`Scan`=3 non-assoc `:50–52`, `to`=4 `:76`, `|`/`??`=5 `:53–56`,
  comparisons=7 `:57–63`). `?`-trap shapes verified via `startsOperand` including
  `Minus`/`Bang`/`Star`/`OpenParen` (`:92–95`) against the `!startsOperand(peek(1))` guard `:1165`.
- `parser.cpp`: `headerExpression` `:488–491` (records disabled); `on Event` destructuring
  `:548–577`; single-arm plan `where`→`headerExpression()` `:662–664`; `Parser::plan` `:650–728`;
  arm separators `Newline`/`Comma`/`Semicolon` `:693–695`/`:718–720`; terminal-`default` `fail`
  `:697–699`; multi-arm `expression()` guards `:704–713`; `pattern()` `:882`; `??`→`Coalesce`
  `:1093–1094`; `?.`→`SafeNav` `:1159–1164`; `postfix()` `:1130–1176` (only `(`,`[`,`.`,`?.`,`?`
  — `opt!` is a syntax error, verified); `match` `:1330–1374` with `where`→`expression()` guard
  `:1364–1365` and mandatory `block()` body `:1369`; `Map {}` `:1375–1400`; `scan…with` `:1401–1413`
  (emits `Binary "?"`); `@` literal `:1295–1297`; `for`→`identifier()` `:1445`; `let Pattern := …
  else` landed (`:1017–1030` pattern-let, `:1045–1062` `recovery`).
- `ast.hpp`: 12 new `ExprKind`s `:92–103` exact; `PlanArm` `:196–201`; `planArms` `:239`;
  `target`/`planBindings` `:234`/`:236`; `Decl` `:227–251`; no `goalPattern`/`HardUnwrap`/
  `SoftUnwrap`/`Slice`/`GoalPattern` kinds exist — consistent with all being spec residuals.
- `checker.cpp`: literal-0 `InvalidPosition` `:1569–1573` (place) / `:2327–2332` (infer);
  `place()` Index→`Map`→`V` `:1581–1584`; `?`/`!` unwraps `:2188–2208` (`!` also unwraps
  `Opt<T>`→`T` `:2198–2200`, Str/List generation `:2201–2203`); `Binary ":="` arm `:2221–2233`;
  `Map` infer `:2496–2530` with `Map<any,any>` `:2502` and bidirectional expected-type `:2497–2501`;
  method typing `get`→`Opt<V>`/`contains`|`has`→`Bool`/`keys`/`len` `:1431–1459`; bare `map[k]`→
  `Opt<V>` `:2343–2345`; `SafeNav`/`Coalesce` `:2359–2398`; `For` case `:2724–2766` with dead
  `names.size()==2` branch `:2739–2756` (parser never populates `Expr::names` on `For` —
  `names` written only at `parser.cpp:759,796,820,842,1213`); `Match` infer+exhaustiveness
  `:2531–2618`; `MicroVersionLiteral`→`MicroVersion` `:3098` and pattern-side `:1978`; `"Some"`
  capital-S `:2025`; hypertime signatures `:1054–1081`; plan checking `:3342–3393` — goal-param
  scope `:3342–3363`, `parameters.find(name)` `:3349–3357`, nullary-goal `InvalidPosition`
  `:3371–3374`.
- `DiagnosticCode` enum `token.hpp:77–91` contains every code the E-alias note maps.
- `allowScan_` absent from `parser.cpp`/`parser.hpp` — "deleted" claim holds.

______________________________________________________________________

VERDICT: CONVERGED — both R3 MAJORs and 8 of 12 R3 MINORs landed correctly with verified-accurate
anchors; the 5 unresolved items and 2 new items are non-blocking ±1–2-line citation drift and one
register-row phrasing nit. No BLOCKING or MAJOR findings.
