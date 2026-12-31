# Round 3 critique: Codebase Expert (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root (`.worktrees/metacircular-compiler`). Tally: 0 BLOCKING, 1
MAJOR, 8 MINOR.

## Status of previous BLOCKING/MAJOR findings

- R2.MAJOR-1 (`OpcodeKind` "67" → 68): **RESOLVED.** §7 (line 442–444), P-R5 (line 512) and Appendix
  A (line 533) all say **68** with the correct composition — 57 non-scan ops (ordinals 0–56) + 11
  `Scan*` ops (57–67), `kLastOpcodeKind`=67 the last *ordinal*. Re-verified: `vortex_vm.hpp:28–143`
  enumerates exactly 68 names (counted: 7 arith + 9 rel/logic + 6 manifold + 6 control + 3 scopes +
  12 math/str + 9 vlog + Linked/Find/FieldSet/RunCall/RunResume = 57 non-scan at ordinals 0–56, then
  ScanPush…ScanSubject = 57–67); `kLastContentDecodableOpcode = FieldSet` (ordinal 54) and
  `kLastOpcodeKind = ScanSubject` (67) at `vortex_vm.hpp:145–146`. `emitter.vagent:15` comment "(57
  Vortex Opcodes)" and its 57-branch tables at `:18–77`/`:79–138` covering ordinals 0–56 only —
  confirmed; `opcode_kind`'s `else 0` (line 76) is the silent `#ADD` collision, `opcode_name`'s
  `else "#ADD"` (line 137) likewise; `emit_binary_opcode` `:140–157` has exactly 15 arms incl. dead
  `"&&"`/`"||"` at `:154–155`.
- R2.MAJOR-2 (invented `decl.module`/`decl.import`/`stmt.*`/`decl.unknown`): **RESOLVED.** §5 row
  (line 281) now reads "**redesign, don't convert** — these tags don't exist in `kR1AstKinds`;
  re-derive against the real structural tags or mark `// reserved` (module/import are program-level,
  marshalled as bare `"import"` cells, `parser.cpp:330–333`)"; §7 (lines 425–428) names the invented
  tags explicitly. Re-verified: `kR1AstKinds` = **91** tags (`r1_ast.hpp:13–115`, counted
  programmatically — 8 lit/atom + 7 op/ref + 13 compound + 3 loop + 25 stmt/verb + 3 belief/code + 5
  pattern + 2 unwrap + 19 `decl.*` + 6 structural); there is **no `stmt.*` namespace at all**
  (statements are bare tags), no `decl.module`/`decl.import`/`decl.method`/
  `decl.param`/`decl.unknown`; `DeclKind` (`ast.hpp:210–230`) has 19 enumerators, no Module/Import;
  `parser.cpp:330–333` fills `program.module`/`program.imports`, not `Decl` nodes; bare `"import"`
  is a structural tag (`r1_ast.hpp:110`). `classify_statement_kind`/`classify_decl_kind` arms
  re-counted: 10 + 11 (`parser.vagent:124–151`) emitting the invented vocabulary as described.
  `DeclKind::Method`→`"decl.fn"` and `BehaviorUse`→`"decl.behavioruse"` marshal mappings confirmed
  (`r1_ast.cpp:618–619,636–637`).

### R2 MINORs — disposition check

- M1 (malformed GFM cell + broken §8 sentence): **PARTIAL.** The §8 closing is rejoined correctly
  (lines 469–472), but the `emit_binary_opcode` cell at **line 276 still ends mangled** —
  `` `_ => fail`; drop arms for non-existent `"&&"`/\`" `` (stray `\` before the closing quote where
  `"||"` was meant; verified raw bytes). Carried as MINOR-2 below.
- M2 (caller-column slips): **RESOLVED.** §3 table now reads `is_whitespace`→
  `skip_whitespace_and_comments` (its only caller, `lexer.vagent:182`, itself a dead root — the
  dead-root status is implicit, acceptable), `is_ident_start`/`is_digit`→`next_token_*`
  (`lexer.vagent:73,76,145,147` verified), and "six named copies … plus one inline use" names the
  `parser.vagent:48` site. `is_newline`/`is_ident_part`/`is_hex_digit`/`is_space`/`is_alpha` all
  confirmed caller-less by grep.
- M3 (`decls:21–51` range + `lit.record`): **RESOLVED.** §5 row now cites `decls:21–96` —
  `decl_disposition`/`should_*` at `decls.vagent:21–54`, the five `is_*_decl` classifiers at
  `:60–96` exactly; `lit.record` (`ast.vagent:10`) now named in the row. Note `lit.record` is itself
  absent from `kR1AstKinds` (bare `"record"`/`"pattern.record"` exist) — correctly covered by the
  "fix stale tags" directive.
- M4 (`is_meta_reserved`/`is_unary_operator` wording): **PARTIAL.** §7 now says "13 of 24 real names
  (+2 extras `reify`/`validate`)" — verified exact against `checker.cpp:147–157` (24-name
  `isStdMetaReservedName`) and `checker.vagent:21–38` (15 names = 13 of the 24 + `reify`/`validate`,
  both real `kVerbs` members at `decls.cpp:331–332`; missing exactly the 11 claimed). But
  `is_unary_operator` still reads "(omits `*`, `!` prefix-vs-postfix)" (line 284) — `!` **is**
  present (`parser.vagent:115`); only `*` is omitted, and postfix `?` is also absent. Ambiguous
  phrasing persists (MINOR-8 nit).
- M5 (`§3.4` phantom + `P-R` namespace): **PARTIAL.**
  `## Appendix A — Canonical vocabulary contract` now exists (line 524); zero `§3.4` references
  remain (grep clean); all cites repointed to "Appendix A". **But** the requested "`P-R<k>`
  continues after P39" clause is still absent — §10 line 503 says only "tracked here (`P-R<k>`), per
  the standing rule" (MINOR-3 below).

## BLOCKING

None.

## MAJOR

### 1. (§2 line 109) `plan` placement wrong — top-level **and** member, same as `goal`

**Problem:** The goal/BDI placement matrix states `goal` is "admitted **both** top-level and as an
agent/behavior member" but `plan` "is an agent/behavior member." The parser admits **both
identically**: `parser.cpp:853–856` is a single `if (word("goal") || word("plan"))` branch that
fails only for `Context::Skill`/`Context::Capacity` — `Context` is
`{Top, Agent, Behavior, Skill, Capacity}` (`parser.hpp:44`), so `plan` parses at `Top`, `Agent` and
`Behavior`, returning at line 856 before the top-level-only gate at `parser.cpp:896` is ever
reached. The checker then resolves a top-level plan's target through `global(name)`:
`Checker::goal(owner,…)` (`checker.cpp:679–695`) falls through `member(owner,…)` (null-safe, `:670`)
to `global(name)`, and top-level decls are checked with `owner = nullptr` (`checker.cpp:3740`). So a
top-level `plan P for G` targeting a top-level `goal G` is fully admitted and checked. This directly
contradicts the R2 disposition's M-F fix, which ruled "`goal`/`plan` top-level+member," and
misstates a "verified language fact" the §6b conversion planning relies on (the same matrix drives
"conversion must relocate predicates out of the agent").

**Evidence:** Plan line 109 vs `parser.cpp:836–857` (`declaration()` — the `on` member-only gate at
`:839`, the combined `goal`/`plan` branch at `:853–856`, the `context != Top` member-decl gate at
`:896`), `parser.hpp:44`, `checker.cpp:3531–3539` (`DeclKind::Plan` case,
`goal(owner, *decl.target)`), `checker.cpp:679–695` + `:3740`. The
`predicate`/`question`/`event`/`record` top-level-only claim in the same bullet **is** correct (all
sit after the `:896` gate: `parser.cpp:897–921`).

**Fix:** Change the plan bullet to mirror goal's: "`plan … for Goal { case…=> }` is admitted
**both** top-level and as an agent/behavior member (same `parser.cpp:853–856` branch; only
Skill/Capacity refuse)."

## MINOR

### 1. (§2 Map bullet, line 82) `m.values()` does not exist

**Problem:** "`m.get/has/keys/len/values`" lists five Map methods; the landed set is four-plus-one:
`get` (→`Opt<V>`), `contains`/`has` (→`Bool`), `keys` (→`List<K>`), `len` (→`Int`) —
`checker.cpp:1567–1595`, backed by ops `#MAP_GET`/`#MAP_HAS`/`#MAP_KEYS`/`#MAP_LEN` only
(`vortex_stdlib.cpp:3294–3316`; no `#MAP_VALUES`). An implementer writing `m.values()` gets
`UnknownName`.

**Fix:** Drop `values` (or write `get`/`has`/`keys`/`len`).

### 2. (§5 line 276) `emit_binary_opcode` GFM cell still mangled — R2 MINOR-1a not actually fixed

**Problem:** Last cell reads `` `_ => fail`; drop arms for non-existent `"&&"`/\`" `` — a stray
backslash-escape before the closing quote where `"||"` was meant (raw bytes verified). Renders as
`…"&&"`/`"` with a dangling backtick; the intended text is presumably `` `"&&"`/`"||"` ``.

**Fix:** `` `_ => fail`; drop arms for non-existent `"&&"`/`"||"` ``.

### 3. (§10 line 503) `P-R<k>` namespace-after-P39 clause still missing

**Problem:** R2 MINOR-5's second half asked for one clause noting `P-R<k>` is this plan's register
namespace continuing after the companion plans' P26–P39. §10 still says only "tracked here
(`P-R<k>`), per the standing rule." The `P-R` prefix is self-documenting but the collision rationale
is still unstated.

**Fix:** Add "(`P-R` continues the register after P39)" or equivalent.

### 4. (Appendix A belief-names row, line 537) `forget ?var` cited to the wrong refusal stage

**Problem:** The row groups "`believes`/`findall`/`for believes`/scalar `believes`/`forget ?var`" as
"checker-admitted, compiler-refused" citing `checker.cpp:2956–2984` vs `compiler.cpp:2218–2224`. The
first four are exactly that (`ForBelieves` explicit refuse at `compiler.cpp:2218–2221`,
`Believes`/`FindAll` via `default` at `:2222–2224`; checker admits all three at
`checker.cpp:2956–2984`). But `forget ?var` is refused at the **decls lowering** stage: checker
admits it (`checker.cpp:3010–3015`, `term(…, bind=true)` allows `?name`), then `mintHostStep`'s
fallthrough calls `marshalTerm` (`decls.cpp:1146`) → `marshalTermExpr` refuses `LogicVariable`
(`marshal.hpp:106–111`), degrading to a stub segment **plus** an error (`decls.cpp:1281–1296`) — not
a `compiler.cpp:2218–2224` refusal.

**Fix:** Split the row or footnote: "`forget ?var` is checker-admitted but marshal-refused in
`decls.cpp:1146`/`marshal.hpp:106–111`."

### 5. (Appendix A scan-builtins row, line 535) "compiler-lowered" list omits `pos`/`subject`

**Problem:** The row's lowered enumeration is "`move`/`match`/`any`/`many`/`tab`/`upto`/`find`" (7
names) but the compiler lowers **9**: `tab move match many upto any find pos subject`
(`compiler.cpp:4230–4285` — `pos`→`ScanPos` at `:4264–4277`, `subject`→`ScanSubject` at
`:4280–4285`), exactly as §2 line 96 states. `pos`/`subject` are dual export+builtin; the row's
split listing could be read as export-only. Relatedly verified: `subject`/`pos`/`scan` are real
`std:goal` exports (`vortex_stdlib.cpp:5633–5687` — `exportSymbol(mod,"scan"/"subject"/"pos")`),
`bal`/`tab_end` are admitted (`checker.cpp:1117,1121`) with no lowering (emit falls through to
`jump(cells_->fail)`, `compiler.cpp:4288`) — phantom claim holds; `upto` used once bounded
(`lexer.vagent:185`), `find` nowhere in stdlib (only `emit_member_find`, a def name).

**Fix:** Write the lowered set as the full 9 (or "the scan builtins incl. `pos`/`subject`").

### 6. (§8 deferred row, line 466) `str_slice` has no type split — doesn't belong in the U-1 blocker

**Problem:** "blocked on `byte_at`/`str_to_int`/`str_slice` type unification." The U-1
decision-blocked inconsistency
(`vagent-harmonization-and-missing-features-implementation-plan.md:1718–1728`, cited `1717–1728` —
accurate) covers `byte_at`/`str_to_int` only: checker `Opt<Int>` (`checker.cpp:1082–1083,1087–1088`)
vs emitter `Scalar::Int`/`Type{"Int"}` (`compiler.cpp:1490–1498,1520–1527`), VM backtrack-not-`none`
(`vortex_vm.cpp:1989–1997`). `str_slice` agrees on both sides — `Str` (`checker.cpp:1085` vs
`compiler.cpp:1507–1508`); only its 0-based end-exclusive *indexing* is shared with `byte_at`, not a
type split.

**Fix:** "`byte_at`/`str_to_int` type unification (U-1); `str_slice` shares only the 0-based
indexing convention."

### 7. (§5 checker row, line 280) `checker:12–101` excludes the `infer_*` defs its fix cell names

**Problem:** The row's wildcard cell says "fix … `infer_*` semantic divergence," but
`infer_binary_type`/`infer_unary_type` live at `checker.vagent:103–131`, outside the cited
`checker:12–101` (which ends at `is_subtype`, `:96–101`). The divergences themselves verified:
comparisons→`"Bool"` (`:113`) vs operand-type (`checker.cpp:2424–2439`); `not`→`"Bool"` (`:127–129`)
vs goal-negation `Unit` (`checker.cpp:2308–2313`); `&`/`|` typed as bitwise Int (`:115–119`) vs
Tier-3 goal ops; `is_bitwise_op` lists nonexistent `^`/`<<`/`>>` (`:68–70`); `is_impure_call` (10
names, `:74–86`) misses the 14-name graft/learn/prune/unlearn/set_weight/sprout_synapse set
(`checker.cpp:1290–1309`). P-R4 covers them regardless — range nit only.

**Fix:** Cite `checker:12–131`.

### 8. Nits (verified, no action needed beyond wording)

- §6b fate table "pure `==` over slots" for `can_trigger_plan` (`mind.vagent:273–276`) — it compares
  two *parameters* (`event_tag == plan_event`), not slots; the "not belief-layer / `match`/inline"
  fate is right.
- §2/§6b/§9.7 "`()`/`true` stub" for member-def host verbs — `emitDeclHead` is invoked with
  `stubIsBoolean=false` at every call site (`decls.cpp:1244,1289,1455,1493,1894,2042`), so the
  member-def stub is always `()` (Unit); the `true` variant doesn't occur on this path. The
  substantive claim holds: `DeclKind::Method`/`Answer` (`decls.cpp:1869–1904`) never calls
  `emitSpine` (spine only at `:1466–1467` clause bodies and `:2056–2057` handler members),
  `bodyHasHostVerb` (`:435`, covering Believe/Forget/Revise/Adopt/Install/Uninstall/Mount/Unmount/
  Emit/Await\*/Achieve/Tell/Untell/Stop/Ask/Drop/Spawn/Consume at `:283–309`) suppresses
  `image.stubbed` (`:243`), and `$owner` is appended only inside skill/behavior member walks
  (`:205–213`) while `MetaRuntime::believe` fails without `binds_.agentCell` (`meta.cpp:1078–1081`).
  Latent-bug residual correctly recorded.
- §2 "`?` … below every other binary op" — strictly level-2 `?` sits *above* `:=`/`<-` (level 1);
  the spec itself says "above assignment, below choice" (`agent-language.md:1387–1401` — 13-level
  table verified, `?` at level 2, `|` level 3). Loose but essentially right.
- §7 "`decls.vagent`/`classify_decl_kind` use `decl.method`/`decl.behavior_use`" —
  `decl.behavior_use` (invented; real `decl.behavioruse`) appears only in `decls.vagent:40,87`;
  `classify_decl_kind` emits `decl.method` (`parser.vagent:144`) but `decl.behavior`, not
  `decl.behavior_use`. Union-true, per-file loose.
- §2 sigil/unwrap claims, `agent-language.md:1752–1757` disambiguation examples (`opt? - 1`,
  `opt? (e)`, `opt? !e`, `a?[1]` parse as scans; `(opt?)[1]` required) — all verified verbatim.

## Verified-clean spot list (new claims re-checked this round)

`is_keyword` = exactly 30 `|`-disjuncts (`lexer.vagent:53–63`), omitting `goal`/`predicate`/
`believe`/`for`/`in`/`with` etc. that the 69-word `isReservedWord` oracle has (`token.cpp:9–79`,
counted 69) — and *adding* 4 non-reserved words (`code`/`cells`/`static`/`splice`, which are
`kR1AstKinds` tags but not reserved words); `isReservedWord` cite `token.cpp:9–79` accurate (array
`:9–77`, fn `:8–79`). `is_decl_keyword` (11)/`is_stmt_keyword` (10) overlap-but-not-disjoint with
`is_keyword` confirmed. `match`/`?`/Map/`byte_at`/goal-matrix cites all re-verified:
`parser.cpp:1474–1513` (match arms, `where` guard `:1508–1510`), `parser.cpp:1550–1561` (`scan`→
`Binary "?"`), `compiler.cpp:1263–1267,2744–2799` (Eq/Branch chain, no Choice minted),
`checker.cpp:2720,2777–2802` (exhaustiveness→`TypeMismatch`), `checker.cpp:2590–2600` (`let…else`
E313 diverging-else), `compiler.cpp:641–646` (`boolGate` Bool-only, non-comparison),
`compiler.cpp:1292–1307` (match-arm guard = single `l cmp r`), `compiler.cpp:3258–3266` (`if`
condition under Choice+`gate(…,fail)`), `compiler.cpp:3156–3160` (`==`/`!=` yield right operand's
value on success, fail on mismatch — the `== false` trap mechanism), `compiler.cpp:3193–3201`
(goal-native block emission), `checker.cpp:2424–2439` (operand-type comparisons, MicroVersion→
Bool), `checker.cpp:2457–2466` (`and`/`or` Bool→Bool), `checker.cpp:2308–2313` (`not`→Unit),
`compiler.cpp:1041–1045` (assign LHS Identifier/Index only), `compiler.cpp:1052–1066` (map-only
subscript assign), `compiler.cpp:2485–2522`+`checker.cpp:2485–2523` (`m[k]`→`Opt<V>`, E101 index-0),
`compiler.cpp:4393–4425`→`vortex_stdlib.cpp:4320–4470` (per-call `#MAP_CREATE`+N× `#MAP_SET`+AVL
churn), `checker.cpp:1114–1123` vs `compiler.cpp:313–315,4230–4285` (admitted vs lowered scan sets;
`pos` 1-arg dead code `checker.cpp:1123` 0-arity vs `compiler.cpp:4264–4277`),
`vortex_vm.cpp:1435–1555` (`ScanUpto`/`ScanAny`/`ScanFind` single `outputs.emplace_back`, no
re-choice) vs `vortex_stdlib.cpp:5064–5067` (`#GOAL_TO_RECHOICE`) — first-result-only claim holds.
`meta.cpp:967–1149` (beliefBank/`believes`/`believe`/`forget`/`revise` over `d.belief`/`d.clause`/
`d.grab`/`d.source`; `believe` never dedups `:1083–1089`; `d.source`={peer,turn} `:1096–1106`),
`meta.cpp:1364–1419` (intentions via `varsRecord`), `executor.cpp:1603–1632`+`:1615`
(`await <predicate>` belief form, `meta.believes`), `executor.cpp:1735–1753` (believe/forget/revise
verb dispatch; executor `revise` = clear-bank+believe — the three-semantics divergence is real),
`executor.cpp:3141–3249`+`:3208–3223` (maintain monitor, existential `solve` over own bank only —
`holds believes` existential/from-self/no-readback holds), `decls.cpp:1700–1770` vs `:1851–1864`
(belief peel is `Holds`-only; succeed/drop go straight to `emitHead`), `decls.cpp:1735–1747`
(`from self`/`0` only, remote refused), `checker.cpp:3513–3527` (`holds`⇔Maintain only),
`parser.cpp:839` (`on` member-only), `parser.cpp:896`+`:897–921` (top-level-only decls),
`parser.cpp:637–649` (`where` canonical vs `[guard]` deprecated), live-file brackets
`compiler.vagent:62,77` + `coordinator.vagent:56,63,72,78` all confirmed, `key` params
(`parser.cpp:521–529`), `cells"…"` adjacency (`lexer.cpp:449`, `parser.cpp:1426`), `#` not a VAgent
comment (`lexer.cpp:411–441` — `//`+`/* */` only, `#`→"unexpected character"), slot domains
(`mind.vagent` b1–b8 ×6 vars `:12–66`; `arbitration.vagent` i1–i4 ×11 vars `:16–62` + exactly 9 slot
defs, `reset` touches no i-slots; `resolve.vagent` s1–s8 ×3 vars `:13–43`), `evaluate_precondition`
identity with zero callers (`arbitration.vagent:81–83`, grep clean), `== false` broken defs
(`mind.vagent:286–288` doubly-inverted via `evaluate_maintain_condition`→`holds_fact` `:282–284`;
`arbitration.vagent:122` dead then-block — `is_plan_tried(…) == false` yields rightValue `false`
into `&`, outer `== true` always fails → unconditional `false`), sibling-call edges
(`ast.vagent:15`, `decls.vagent:45,51`, `mind.vagent:220–222,283,287`, `fragment.vagent:35–36`),
test cites (`vagent_executor_test.cpp:5166/5277` ResolveIdentsPass executes `isd := is_decl(kind)`,
`vagent_lineage_test.cpp:1379`, `vagent_checker_test.cpp:132`+`:2121`), harmonization §7.2 fork
(`[Belief]` list + `Opt<Belief>` def + `on QueryBelief` reply,
`vagent-language-harmonization.md:459–545` — features that do lower today),
`…implementation-plan.md:1717–1728` U-1 bullet, `agent-language.md:1387–1401`+`:1752–1757`,
`expand.vagent:54` `"paren"`, `SystemDimensions` names in `parse_path_head` are the real minted dim
names (`vortex_core.cpp:53–66`), `operator_precedence` `?`=8 + missing
`<-`/`??`/`or`/`and`/`..`/`to`/`by`/`++` (`parser.vagent:90–107`), `is_binary_operator` derived
(`:109–111`), `next_token_*` 26+10 arms, `classify_*` 10+11 arms, `kind_tag_id` 27 branches
(`ast.vagent:89–118`), `is_decl` zero callers, `#NAME`s invented (real labels are
`#MAP_*`/`#ZZ_*`/`#GOAL_*`/`#HYPER_*` free-form via `mintOpcode(op,label)`, `vortex_vm.cpp:148–157`)
and `emit_*` hardcoded ints = third mapping (`emitter.vagent:226,232,237–238,243,247,252,257` =
ordinals 29/50/19/25/23/22/53/54 — correct but hand-copied).

VERDICT: NOT CONVERGED
