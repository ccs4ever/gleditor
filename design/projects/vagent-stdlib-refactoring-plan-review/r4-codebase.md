# Round 4 critique: Codebase Expert (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root. Tally: 0 BLOCKING, 0 MAJOR, 1 MINOR.

## Status of previous BLOCKING/MAJOR findings

- R3.MAJOR-1 (`plan` placement): **RESOLVED.** §2 (lines 112–114) now reads
  "`plan … for Goal { case…=> }` is admitted **both** top-level and as an agent/behavior member —
  the same `parser.cpp:853–856` branch as `goal`; only Skill/Capacity refuse
  (`checker.cpp:3531–3539` resolves a top-level plan's target via `global`)." Re-verified
  end-to-end: `parser.cpp:853–856` is the single `if (word("goal") || word("plan"))` branch failing
  only on `Context::Skill`/`Context::Capacity` and returning at `:856`, before the `context != Top`
  gate at `:896`; `Context` is `{Top, Agent, Behavior, Skill, Capacity}` (`parser.hpp:44`); member
  decls check with `owner = &decl` (`checker.cpp:3457`) while top-level decls check with
  `owner = nullptr` (`checker.cpp:3740`); `DeclKind::Plan` resolves its target through
  `goal(owner, …)` (`checker.cpp:3535`, inside the `:3531–3539` case), and `goal()`
  (`checker.cpp:679–695`) falls through null-safe `member()` (`:670`) to `global(name)` gated on
  `DeclKind::Goal` (`:681–682`) — so a top-level `plan P for G` targeting a top-level `goal G` is
  admitted and checked. The cite `checker.cpp:3531–3539` names the Plan case; the `global` hop lives
  one frame down in `goal()` (`:679–695`) — accurate as written.

### R3 MINORs — spot-check results (all fixes verified against source)

- **Bool producers** (§2, lines 51–53): "Map `has`/`contains` tests and `MicroVersion` comparisons
  (both yield `Bool`)" — `has`→`#MAP_HAS`/`Type{"Bool"}` (`compiler.cpp:476`),
  `contains`/`has`→`named("Bool")` checker-side (`checker.cpp:1577–1585`), MicroVersion
  comparisons→`named("Bool")` (`checker.cpp:2425–2427`) vs operand-type `right` for the rest
  (`:2439`). `and`/`or` Bool→Bool at `checker.cpp:2457–2466`. (`contains` carries a phantom caveat —
  MINOR-1 below.)
- **Map API** (§2, lines 82–84): `m.get`/`has`/`keys`/`len` → `#MAP_GET`/`#MAP_HAS`/`#MAP_KEYS`/
  `#MAP_LEN`; **no `#MAP_VALUES` anywhere** (grep clean). Key domain `Str`/`Int`/`Bool`/`Cell`
  confirmed (`checker.cpp:2703–2707`). `contains` caveat → MINOR-1.
- **`?` precedence** (§2 lines 94–96, Appendix A line 567): level 2, non-associative — above
  `:=`/`<-` (level 1), below every other binary op. Verified: `agent-language.md:1387–1401` 13-level
  table (`?` row explicitly "above assignment, below choice"); the real parser agrees —
  `binaryOperator` returns `Operator{2, false, true}` for `TokenKind::Scan`/`Question`
  (`parser.cpp:65–67`), non-associativity enforced at `parser.cpp:1229–1235`.
- **Match-arm separators** (§4 line 249): arms separate on `;`/newline, not `,` — `separators()`
  accepts `Newline`/`Semicolon` (`parser.cpp:208–210`) and is called between arms
  (`parser.cpp:1502–1503,1520`). Sketch now uses `;`.
- **§5 checker row** (line 286): cites `checker:12–131` — covers `is_reserved_param` (`:12`) through
  `infer_unary_type` (`:123–131`); `is_meta_reserved` = **15 arms** (`checker.vagent:21–38`) of
  which exactly **13** are in the 24-name `isStdMetaReservedName` oracle (`checker.cpp:147–157`,
  counted: run, value_of, register, register_all, registration, dim_named, as_body, head_of, var_of,
  make_cell, boot_writer, boot_linker, join_batch, build_fragment, compile_fragment, grab_of,
  step_of, values_of, set_values, set_var, link_of, links_of, set_link, append_link) — missing
  exactly 11; `reify`/`validate` are the 2 extras and are `kVerbs` members (`decls.cpp:331–332`).
  `is_impure_call` misses the 14-name graft/learn/prune/unlearn/ set_weight/sprout_synapse set
  (`checker.cpp:1290–1309`, counted 14). `infer_*` divergences verified: comparisons→`"Bool"`
  (`checker.vagent:113`) vs operand-type, `not`→`"Bool"` (`:127–129`) vs `Unit`
  (`checker.cpp:2308–2313`), `&`/`|` typed bitwise-Int (`:115–119`).
- **§5 decls row** (line 291): cites `decls:21–114` — `decl_disposition`/`should_*` (`:21–54`), five
  `is_*_decl` classifiers (`:60–96`), `record_lowered_decl` (`:102–114`) all inside.
  `decls.vagent`'s only invented tags are `decl.method` (`:27,:62`) and `decl.behavior_use`
  (`:40,:87`); real tags confirmed `decl.fn`/`decl.behavioruse` (`r1_ast.cpp:619,637`; `kR1AstKinds`
  `r1_ast.hpp:89–107`, 19 `decl.*` tags). `classify_decl_kind` (`parser.vagent:138–151`) emits
  `decl.method`/`decl.module`/`decl.import`/`decl.unknown` (invented) plus real
  `decl.behavior`/`decl.skill`/etc.; `classify_statement_kind` (`:124–136`) emits 10 `stmt.*` arms.
  §7's per-file attribution (lines 447–453) matches.
- **§5 fragment row** (line 293): "no convertible dispatch" — `validate_descriptor_invariants`
  (`fragment.vagent:51–62`) is a three-condition guard chain with `error_msg :=` side effects, not a
  literal→literal table. Honest.
- **§6b fate table** (lines 376–382): `can_trigger_plan` = `if event_tag == plan_event` over two
  *parameters* (`mind.vagent:273–276`) ✓; `assert_fact`/`retract_fact` = b1–b8 slot-table
  write/mutate spanning exactly `mind.vagent:80–199` (`assert_fact` `:80–154`, `retract_fact`
  `:156–199`) ✓.
- **§6b landed/phantom/sentinel** (lines 386–410): `believe Term` agent-member declarations →
  `DeclKind::Belief`, agent-only (`parser.cpp:889–895`) ✓; `forget ?var` split is accurate — checker
  admits via `term(…, bind=true)` for `Forget` (`checker.cpp:3009–3015`), then `mintHostStep`'s
  generic path calls `marshalTerm` (`decls.cpp:1146` → wrapper `:448–449`) → `marshalTermExpr`'s
  `default` refuses (`marshal.hpp:106–111`) — marshal-stage, not the `compiler.cpp:2218–2224`
  scalar-lowering refuse that covers `believes`/`findall`/`for believes`. Sentinels:
  `query_belief_object`→`""` (`mind.vagent:248`), `get_intention_state`→`"unknown"`
  (`arbitration.vagent:204`), `get_intention_step`→`-1` (`:212`), `lookup_kind`→`"unresolved"`
  (`resolve.vagent:129`) — all exact.
- **§7** (lines 445–476): `isStdMetaReservedName` oracle cite `checker.cpp:147–157` exact; decl-tag
  per-file attribution verified (above); `is_unary_operator` wording now correct — `!` *is* listed
  (`parser.vagent:115`), only `*` omitted, postfix `?` also absent.
- **§8** (lines 485–497): U-1 blocker now `byte_at`/`str_to_int` only, "`str_slice` shares only the
  0-based indexing convention, no type split" (line 491) — `str_slice` agrees `Str` both sides; P0
  `TEST()`s are "additions to the existing `tests/xuzz/vagent_executor_test.cpp`" (line 496); P3
  audit names `!= false` alongside `== false`/`!= true` (line 488).
- **Appendix A** (lines 560–579): scan-builtins lowered set is exactly 9 —
  `tab move match many upto any find pos subject` (`compiler.cpp:4230–4285`; `kBuiltins`
  `:313–315`); `bal`/`tab_end` phantom → fallthrough `jump(cells_->fail)` at `compiler.cpp:4288`;
  admitted set is 11 names (`checker.cpp:1114–1123`); `subject`/`pos`/`scan` real `std:goal` exports
  (`vortex_stdlib.cpp:5633,5660,5687`); belief-names row splits `forget ?var` to the marshal stage;
  precedence row rewritten correctly; `pos` 1-arg dead-code note (`checker.cpp:1123` 0-arity vs
  `compiler.cpp:4264–4277`) holds. New char-class caveats check out: `ScanAny` tests one char at
  `curPos` and steps `curPos→curPos+1` (`vortex_vm.cpp:1495–1512`), membership is
  `charset.find(...)` = O(len(set)); `c ? any(set) & true | false` parses as
  `c ? ((any(set) & true) | false)` under the verified precedence; `scan_class`'s `| ""` tail is a
  total fallback.
- **Uncommitted table polish** (working tree vs `29ee0672`): `is_jump`/`is_terminal` →
  `is_jump_opcode`/`is_terminal_opcode` — real def names (`emitter.vagent:164,170`) ✓;
  `parser:57–118` → `parser:57–89,109–118` — `is_decl_keyword`/`is_stmt_keyword` (`:57–84`) and
  `is_binary_operator`/`is_unary_operator` (`:109–118`) with `operator_precedence` (`:90–107`)
  correctly excluded (it has its own Map-table row citing `parser:90–107`) ✓; `emit_binary_opcode`
  cell now `` `"&&"`/`"\|\|"` `` — well-formed GFM (`\|` renders as `|` in table cells) ✓.

## BLOCKING

None.

## MAJOR

None.

## MINOR

### 1. (§2 Map bullet) `m.contains` is phantom — checker-admitted, no compiler lowering

**Problem:** The Map API now lists `m.get`/`has`/`contains`/`keys`/`len` — the checker's admitted
method set (`checker.cpp:1567–1596`: `contains`/`has`→`Bool` at `:1577–1585`). But `contains` has
**no lowering anywhere**: `mapMethod` (`compiler.cpp:471–482`) has only `get`/`set`/`has`/`keys`/
`len`; `moduleCall`'s `std:map/*` table (`:334–341`) and `bareStdlibCall`'s `kBare` (`:425–432`)
likewise; `vortex_stdlib.cpp:8191–8235` exports only `set`/`get`/`has`/`keys`/`len`; the literal
`"contains"` appears in the entire `vagent`/`vortex` tree only at `checker.cpp:1577,1622`. So
`m.contains(k)` is checker-clean yet compiler-refused in scalar position (`compiler.cpp:1787–1790`)
and silently mis-lowered to `emitRun`/`emitRunDynamic` in goal position (`:3483–3499` →
`:3912–4008`) — the exact phantom class this plan catalogs for `bal`/`tab_end` and
`believes`/`findall`. The parenthetical "(`#MAP_GET`/`#MAP_HAS`/`#MAP_KEYS`/`#MAP_LEN` only,
`compiler.cpp:425–430`)" cites a table that contains `has`, not `contains` — the cite itself
evidences the gap. Notably the plan's only verification gate for these uncalled scaffold defs is
checker-clean + R1-parse, which would *not* catch a `m.contains` use. (Symmetric curiosity, not a
plan error: `m.set(k,v)` is compiler-lowered via `mapMethod` but falls through the checker's
explicit Map arms to `function()`→`unknown` at `checker.cpp:1651–1655` — silent-unknown, works
either way.)

**Fix:** Drop `contains` from the list (the landed, compilable set is `get`/`has`/`keys`/`len` +
`m[k]:=v` mutation), or annotate it "checker-admitted but unlowered — `has` is the spelling that
compiles," matching how `bal`/`tab_end` are marked phantom.

VERDICT: CONVERGED
