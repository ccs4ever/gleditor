# Round 1 critique: PL Design & Ergonomics Expert

Tally: 3 BLOCKING, 5 MAJOR, 4 MINOR. Verdict: NOT CONVERGED.
(Report delivered via completion notification after the other five; archived verbatim
in summary form — full text in session history.)

## BLOCKING

1. **Precedence residual misstates landed state + pins divergent spec table** (§3.1
   Track 2A items 5–7, §8 P34): `and`/`or` ARE reserved (`token.cpp:12,51`) but have no
   Bool typing — `checker.cpp:2405–2446` falls through to numeric, so `1 and 2` types as
   Int arithmetic and `compiler.cpp:1078–1081` refuses lowering; `not` types `Unit` not
   `Bool`; `..` HAS `TokenKind::DotDot` → `ExprKind::Range`. Spec §8.4 vs landed
   `binaryOperator` diverges in ≥4 places: `&` loosest vs level 4 (the `a := b & c`
   inversion), `not` at comparison level not unary 12, non-assoc set `{?, .., to, cmp}`
   vs spec's cmp-only, `++` split vs merged. `Coalesce`/`Range` are node kinds the spec
   table can't represent. Fix: precise landed-status table + explicit adopt-spec vs
   amend-spec decision; residualize `and`/`or` Bool typing+lowering, range semantics
   (typed `<range>` but lowering-refused `compiler.cpp:1988–1993`), `..`-in-`Index`
   slicing (`checker.cpp:2463–2473` requires Int index → `l[1..3]` TypeMismatch).
2. **`!` has three meanings, no disambiguation** (Track 2A item 7 vs Track 2C item 7 vs
   spec §8.2/§8.4): prefix `!` = Tier-3 *generation* on Str/List (`checker.cpp:2321–2331`),
   postfix `x!` = HardUnwrap, plan text also says "`!` cut". `#CutChoiceDepth` already
   auto-cuts at statement boundaries. No doc defines cut semantics or the
   `!opt` disambiguation. Fix: pick one meaning per position — descope cut (automatic
   cutting suffices) or define it precisely.
3. **Two incompatible `Opt<T>` encodings specified canonical** (Track 3B item 3 vs Track
   4A item 4): functor-term spec vs landed erased payload-or-`noneCell`. CONFIRMS the
   r1 disposition fix already applied (Track 3B marked SUPERSEDED, P32 row rewritten to
   erased encoding).

## MAJOR

4. **Unwrap marked LANDED but cannot lower**: `SoftUnwrap`/`HardUnwrap` have no
   preflight/emitValue cases — hit `default:` refusal `compiler.cpp:2000–2002`;
   `#OPT_UNWRAP_SOFT`/`_HARD` degrade to none payload (no trap channel,
   `vortex_stdlib.cpp:3275–3281`). Track 4C's pending-case list is mostly stale — only
   `HardUnwrap`/`SoftUnwrap`/`Range`/`While`/`For`/`ForBelieves` genuinely hit default.
   Also: `map[k]?`/`map[k]!` spec'd as flag-on-`Index` but parser wraps Index in
   Unwrap nodes — flag change unlisted.
5. **Complex plan patterns checker-accepted, lowerer-refused, no owner**: `decls.cpp`
   lowers only LogicVariable/Wildcard/literal in goalPattern args (`:2149–2158`) and arm
   cases (`:1290–1293`); CtorPattern/RecordPattern/nested/Tuple/List/`...` all refuse.
   Track 4A's `emitPatternTest` is the fragment-Compiler pipeline, not decls.cpp's
   clause synthesis. Needs an owner item: mechanism = same test-chain conjoined under
   `&` in the guard fragment; nested `?v` binding rule unspecified.
6. **`...` spread legality only at lowering**: parser accepts `...pat` anywhere/multiple
   (`parser.cpp:1043–1047`), `checkPattern` types each against whole `List<T>` —
   `[...?a, ?x, ...?b]` type-checks, fails only at emit. Pin grammar tail-only/at-most-
   one in spec + enforce in pattern()/checkPattern.
7. **§10.1 truthiness matrix incomplete + self-contradictory**: line 1624 says "contract
   conditions likewise" gated but audit + spec + `checker.cpp:3617` keep contracts
   strict; spec §8.2 omits plan/arm guards from gated list while code gates them
   (`checker.cpp:3528,3553,3575`); `checker.cpp:1805–1810` comment stale; match-arm
   guards strict *because* emit assumes `left OP right` shape — coupling unstated.
8. **More stale "today" claims**: `for (k,v)` destructuring LANDED (`parser.cpp:1585–1594`,
   `checker.cpp:2884–2890`); GoalPattern AST + `?v` grammar landed; P33 cite
   `checker.cpp:2197–2208` wrong (actual `:2321–2331`). Re-audit all LANDED/RESIDUAL
   labels before round 2.

## MINOR

9. `tell parent` dead end: `parent: Opt<Agent>` vs tell's `Agent` — spec note needed
   (accept Opt skip-on-none or document unwrap). `in` (Space scope) vs `from` (Agent
   scope) keyword inconsistency worth one spec sentence.
10. `?`-trap doc incomplete: `opt? + 1` unwraps (`+` never starts operand) while
    `opt? - 1` scans; `a?[1]` = scan with list-literal RHS not index-of-unwrapped;
    `??`/`?.` maximal-munched before `?`.
11. Pattern gaps: no negative literal patterns (`pattern()` has no Minus arm);
    `()` → `ExprKind::Unit` neither binds nor sets hasWildcard (exhaustiveness edge);
    `S{?x}` field-pun undocumented; Tuple/List vs TuplePattern/ListPattern dual kinds
    permissiveness unpinned.
12. `;` banishment over-broad: spec restricts `;`/`\n` to sequencing — `;` stays legal
    statement separator; only disjunction/arm-separator roles banished. Citation drift
    across doc (examples: binaryOperator actually `parser.cpp:59–99` not `:43–78`;
    Track 4C defaults actually `compiler.cpp:2000–2002`/`:3045–3047`).
