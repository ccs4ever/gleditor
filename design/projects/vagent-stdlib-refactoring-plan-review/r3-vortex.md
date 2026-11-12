# Round 3 critique: Vortex & Spool-Mesh Expert (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root (`.worktrees/metacircular-compiler`).
Tally: 0 BLOCKING, 0 MAJOR, 4 MINOR (1 carried from R2, 3 new).

Scope note: re-verified the Round-2 revision against `parser.cpp`, `checker.cpp`,
`compiler.cpp`, `decls.cpp`, `executor.cpp`, `meta.cpp`, `marshal.hpp`, `records.hpp`,
`r1_ast.hpp/.cpp`, `token.cpp`, `vortex_vm.hpp/.cpp`, `vortex_stdlib.cpp`, every touched
`stdlib/*.vagent`, and the cited tests. Focus: my five R2 MINORs stay resolved, and the new
§2 placement/lowering matrix, §6b fate table, and Appendix A claims are runtime-accurate.

## Status of Round-2 findings

- R2.M1 (malformed `match`-conversion table cells): **PARTIALLY RESOLVED** — the
  `is_keyword` row is now clean (`30 | word → Bool`, plan line 282), but the
  `emit_binary_opcode` row's tail is still the mangled `` `"&&"`/\`" `` at plan line 276 —
  the intended `"&&"`/`"||"` dead arms (`emitter.vagent:154–155`, verified real and dead:
  `next_token_kind` emits only single `&`/`|` tokens, `lexer.vagent:125–128`) still render
  broken. Carried MINOR-1 below.
- R2.M2 (contingent Track-B `?code` binds `Opt<Int>`): **RESOLVED** — plan lines 242–243
  now sketch `Some(?code)` and explicitly warn that bare `?code` binds the whole `Opt`,
  gated on the `U-1` resolution direction (decision block verified at
  `vagent-harmonization-and-missing-features-implementation-plan.md:1717–1728`).
- R2.M3 (`move`/`match`/`pos` "used-but-not-exports"): **RESOLVED** — §7 (lines 437–441)
  and Appendix A (line 535) now state it correctly: `subject`/`pos`/`scan` are real
  `std:goal` exports (`vortex_stdlib.cpp:5633,5660,5687` — verified), `move`/`match`/`any`/
  `many`/`tab`/`upto`/`find` are compiler-lowered builtins (`compiler.cpp:307–318,4230–4286`
  — verified), `bal`/`tab_end` phantom (checker-admitted `checker.cpp:1117,1121`, absent
  from `kBuiltins` and the `?`-lowering).
- R2.M4 ("seven copies" under-enumerated): **RESOLVED** — §3 now tables all nine `is_*`
  predicate-shape defs (verified: lexer.vagent:11–39 six, parser.vagent:18–31 three) and
  names the seventh scanner-shape site explicitly: "six named copies … plus one inline
  use … `parser.vagent:48`" (verified: `let sp := rest ? (tab(many(" \t\n\u{0d}")) | "")`
  inside `skip_whitespace`).
- R2.M5 (§6a Bool-producer overstatement; unprobed `Map`-in-`var` hoist): **RESOLVED** —
  §6a (lines 324–340) now scopes the claim to "scan-derived conditions" and lists
  `and`/`or`/`bool_not`/`match` as other Bool producers; the `Map` hoist is explicitly
  secondary ("`match` preferred … acceptable if hoisted", line 293). Residual note: P0
  (line 460) still has no `Map`-literal-in-agent-`var`-init probe, so the hoist path
  remains unverified — acceptable since `match` is the stated preference.

## BLOCKING

None.

## MAJOR

None.

## MINOR

### 1. (carried, plan line 276) `emit_binary_opcode` row still has the mangled `"&&"`/`"||"` cell

Same defect as R2.M1's second half: the wildcard-semantics cell reads `` `_ => fail`;
drop arms for non-existent `"&&"`/\`" `` — the `\`"` should be `"||"`. One-character-class
fix; the dead arms it refers to are real (`emitter.vagent:154–155`).

### 2. (§2 lines 109–110) `plan` placement bullet drops the top-level admission

The matrix says "`plan … for Goal { case…=> }` is an agent/behavior member" while the
sibling `goal` bullet correctly says "admitted **both** top-level and as an
agent/behavior member". Verified against the runtime: `parser.cpp:853–856` admits
`goal`/`plan` identically — only `Context::Skill`/`Capacity` fail; `Context::Top` passes.
`checker.cpp:3531` (`case DeclKind::Plan`) and `decls.cpp:2138` impose no owner
restriction (top-level plans skip `mintHolder` via the `insideAgent` guard at
`decls.cpp:2155–2156`, they still lower). The R2 disposition (M-F) required the matrix to
state "`goal`/`plan` top-level+member"; the revision kept it for `goal` only. Impact is
nil for committed scope (P-R1…P-R8 never place a `plan`; §6b is deferred Phase-5), but
the "verified language facts" section should not carry an incomplete placement claim.
**Fix:** "`plan … for Goal { case…=> }` is admitted both top-level and as an
agent/behavior member (same rule as `goal`)."

### 3. (§5 line 280, §7 line 428) `is_meta_reserved` "13 of 24 real names (+2 extras)" is unverifiable and likely wrong

The claimed oracle doesn't exist as stated. The real meta-verb vocabulary is `kVerbs`
(`decls.cpp:330–382`) — **51 names**, mirrored by the executor dispatch
(`executor.cpp` `metaVerb ==` ladder, also 51). All 15 names in `checker.vagent`'s
`is_meta_reserved` (lines 21–38) are members of `kVerbs`, and `reify`/`validate` — called
"+2 extras" — are `kVerbs` members too (`decls.cpp:331–332`), so they are not extras
relative to the only landed oracle. "24" matches no count I can derive (51 total; 41
excluding the graft/learn families; no doc specifies a 24-name reserved-param subset).
The *direction* is right — the table is stale and must be reconciled — but the specific
numbers are a hand-count, the exact thing Appendix A exists to prevent. **Fix:** cite
`kVerbs` (`decls.cpp:330–382`) as the oracle and restate as "15 of 51 landed names" (or
whatever the Appendix-A generation actually produces).

### 4. (Appendix A line 537) `forget ?var` is not refused at `compiler.cpp:2218–2224`

The phantom-names row lumps `forget ?var` under "checker-admitted, compiler-refused"
citing `compiler.cpp:2218–2224`. Verified: `forget item(?_)` is checker-clean
(`vagent_checker_test.cpp:629–633` expects `errors.empty()`), but the refusal happens at
`marshalTermExpr`'s `default:` arm (`marshal.hpp:106–111`, "host-step term argument does
not lower") via the `decls.cpp` host-step path — `ExprKind::LogicVariable` never reaches
the scalar compiler's preflight. `believes`/`findall`/`for believes`/scalar `believes`
*are* correctly covered by `compiler.cpp:2218–2224` + `default:` (checker admits at
`checker.cpp:2956–2983`). Substance right, cite imprecise — worth one clause so the
Appendix-A oracle column stays honest.

## New-claim verification log (all other spot-checks PASSED)

- **Placement matrix**: `predicate`/`question`/`event`/`record` top-level-only
  (`parser.cpp:896` `context != Top → fail`, bodies at 897–921 are field blocks, no body);
  `on` member-only (`parser.cpp:839`, Skill gets lifecycle-only via `handler()` 587–594);
  `on Event` `where` vs deprecated `[guard]` (`parser.cpp:637–649` — `where`→
  `headerExpression`, `[…]`→`expression`; live files confirmed on brackets:
  `compiler.vagent:62,77`, `coordinator.vagent:56,63,72,78`); `succeed when`/`drop when`
  cannot carry `believes` — the peel is `Holds`-only (`decls.cpp:1715`) and succeed/drop
  go straight to `emitHead` which refuses unlowerable conditions (`decls.cpp:1851–1853`);
  `holds believes` existential/`from self`-only/no-readback (`decls.cpp:1735–1747` refuses
  non-self scopes; `executor.cpp:3208–3223` `solve()` returns bool over
  `meta.beliefsOf`+`unifyCollect`).
- **Phantom names**: `believes`/`findall`/`for believes` checker-admitted
  (`checker.cpp:2956–2983`), compiler-refused (`compiler.cpp:2218–2224` + `default:`).
- **`find`/`upto` non-generator**: `ScanUpto`/`ScanFind` emit one first-match output or
  jump to failOp (`vortex_vm.cpp:1435–1475,1516–1556` — `find_first_of`/`find`, no Choice,
  no re-choice) vs `std:goal/to`'s resumable `#GOAL_TO_RECHOICE` (`vortex_stdlib.cpp:5065`).
  `upto` used once at `lexer.vagent:185`, `find` nowhere in stdlib — both confirmed.
- **Member-def host-verb stub**: `DeclKind::Method`/`Answer` lowering
  (`decls.cpp:1869–1904`) calls `emitDeclHead` directly — no `bodyHasHostVerb` gate, no
  `emitSpine` (spine only on clause bodies `decls.cpp:1466–1467` and lifecycle members
  `2056–2057`). `emitDeclHead` suppresses `image.stubbed` for host-verb bodies
  (`decls.cpp:243`) → silent `()` stub. Checker does *not* block it (`actionAllowed`
  only refuses pure/readonly, `checker.cpp:1409–1414`), and `MetaRuntime::believe` fails
  without `binds_.agentCell` (`meta.cpp:969,1078–1081`). Latent-bug claim fully verified.
- **`== false` semantics**: comparisons yield the right operand's value on success, fail
  on mismatch (`compiler.cpp:3156–3160`; spec §8.2 agrees: "`a == b` produces `b` or
  fails"). `boolGate` explicitly excludes comparisons (`compiler.cpp:641–646`), which is
  why `== true` works as a caller guard while `== false` poisons value/`&` positions.
  `should_trigger_restoration` (`mind.vagent:286–288`) and `arbitrate_scored_candidate`
  (`arbitration.vagent:122` — `is_plan_tried(…) == false` makes `&` yield `false`, outer
  `== true` always fails → unconditional `false`) both verified broken as described.
- **Counts/oracles**: `OpcodeKind` = 68 (`vortex_vm.hpp:28–143`; 57 non-scan 0–56 + 11
  `Scan*` 57–67, `kLastOpcodeKind`=67 last ordinal); `kR1AstKinds` = 91
  (`r1_ast.hpp:13–115`); `isReservedWord` = 69 words (`token.cpp:8–77`); invented tags
  confirmed absent (`decl.module`/`decl.import`/`decl.unknown`/`stmt.*`/`decl.method`/
  `decl.behavior_use`/`decl.param`/`lit.cell`/`lit.record`/`dot`/`scan`/`paren`; real:
  `decl.fn`/`decl.behavioruse`); module/import are program-level bare `"import"` cells
  (`parser.cpp:330–333`, `r1_ast.cpp:850–855`).
- **§6b substrate/divergences**: `MetaRuntime::believe`/`believes`/`forget`/`revise`
  implement `+d.belief`/`+d.clause`/`+d.grab`/`+d.source` (`meta.cpp:967–1149`);
  `d.source` is one `{peer,turn}` record (`meta.cpp:1096–1106`); `believe` never dedups
  (`meta.cpp:1083–1089` unconditional mint+append); `untell` = exact-term `forget`
  (`executor.cpp:2634–2636` → `meta.forget`'s `beliefTermEquals` match, `meta.cpp:1119–1141`);
  `revise` has distinct meta (`oldTerm`→`newTerm`, `meta.cpp:1144–1148`) vs executor
  (clear-bank-then-believe, `executor.cpp:1749–1753`) semantics; `?var` captures scalar-leaf
  `CellValue`s only (`meta.cpp:1023–1072` `factValue`, compound args degrade to functor-name
  text); intentions ride `d.vars` records (`records.hpp:80–102`, `meta.cpp:1364–1419`);
  `await <predicate>` belief form landed (`executor.cpp:1603–1632`); `key` params landed
  (`parser.cpp:529`); `on ±fact(?x)`/`holds believes p(?x)` executor-tested
  (`vagent_executor_test.cpp:1429+,4065+`); `evaluate_precondition` identity + zero callers
  (`arbitration.vagent:81–83`, grep-clean); maintain machinery
  (`executor.cpp:3141–3249`); slot tables confirmed (`arbitration` 9 slot defs over
  `i1_*`–`i4_*`, `mind` `b1_*`–`b8_*`, `resolve` `s1_*`–`s8_*`); `#` not a VAgent comment
  (`lexer.cpp:420–445` — `//` and `/* */` only); `cells"…"` adjacency
  (`lexer.cpp:448–461`); `?`=8 precedence inversion + missing ops + `0`-sentinel
  (`parser.vagent:90–107` vs `agent-language.md:1387–1401` 13-level table, `?` at level 2);
  `is_binary_operator` derived (`parser.vagent:109–111`); match-arm `where` single-comparison
  strictness (`compiler.cpp:1292–1307`); `emitMapLiteral` per-call `#MAP_CREATE`+N×`#MAP_SET`
  (`compiler.cpp:4393–4425`); `and`/`or`/`bool_not` Tier-2 Bool ops (`checker.cpp:2457–2466`,
  `not`→`unit` at `checker.cpp:2308–2313`); `byte_at` `Opt<Int>`-vs-`Int` split
  (`checker.cpp:1082–1083` vs `compiler.cpp:1490–1498`), unwrap refused
  (`compiler.cpp:1018–1020`), OOB backtracks (`vortex_vm.cpp:1989–1997`); `pos` 0-arity
  checker vs 1-arg dead lowering (`checker.cpp:1123` vs `compiler.cpp:4264–4278`).

VERDICT: CONVERGED
