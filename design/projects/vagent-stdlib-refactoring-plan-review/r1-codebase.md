# Round 1 critique: Codebase Expert (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root. Tally: 1 BLOCKING, 6 MAJOR, 11 MINOR.

## BLOCKING

### 1. (§8, lines 333–334; whole-plan scope) No Proposal Register entries for edits to 11 existing `.vagent` files

**Problem:** The plan's committed scope rewrites `lexer.vagent`, `parser.vagent`, `ast.vagent`,
`emitter.vagent`, `checker.vagent`, `decls.vagent`, `arbitration.vagent`, `mind.vagent`,
`resolve.vagent`, `expand.vagent`, and `fragment.vagent` — all existing files — yet the document
contains no Proposal Register section and no `P<k>` entries anywhere. The standing rule is
unqualified: "Every change to existing code must be tracked in the numbered Proposal Register
(`P<k>`)." Companion plans in this same effort allocate register numbers for `.vagent` stdlib work
(e.g. P28 covered `compiler.vagent`/`coordinator.vagent` in
`design/vagent-harmonization-and-missing-features-implementation-plan.md`). A plan that schedules
edits to eleven existing files with zero register entries leaves the register unable to account for
them — exactly the "changes to existing code without a numbered proposal" case.

**Evidence:** Plan §8: "Every phase is independently committable … Nothing here changes C++ — it is
`.vagent`-source-only until the modules become dispatchable (5.2)." — i.e. the entire committed diff
is `.vagent` source edits, none registered. P2 alone (plan line 327) converts `operator_precedence`,
`classify_*`, `opcode_*`, `is_keyword`, and the ast classifiers in five different existing files; P4
(line 329) deletes defs across all of them. No `P` number appears in the document (verified by
inspection — the only `P` references are citations to *other* plans' proposals: P28, P30, P33).

**Fix:** Add a Proposal Register section allocating new `P<k>` numbers (continuing the sequence
after P39) — one entry per file or per workstream — describing each existing-file edit, or state
explicitly that each phase will carry its own register entries at implementation time and name the
allocations now so reviewers can check them.

## MAJOR

### 1. (§1, line 33) Fabricated call-site evidence: `is_decl(kind)` is never called from an `on` clause — or anywhere

**Problem:** The plan's load-bearing constraint — "the only proven sharing is *sibling* member-def
calls inside one agent" — is supported by a citation that does not exist: "(`is_decl(kind)` from an
`on` clause; `is_expr`→`is_literal` inside `ast.vagent`)". `is_decl` has zero callers in the entire
stdlib; it is itself a WS3 conversion candidate. More fundamentally, **no agent that has `on`
clauses contains member `def`s at all** — the only two live modules are `on`-clause-only. An
implementer verifying the citation finds nothing, which undermines the "verified, don't assume"
standard the plan sets for itself in §2.

**Evidence:**

- `is_decl` is defined at `apps/common/xanadu/vagent/stdlib/ast.vagent:47` and appears nowhere else
  — `grep -rn 'is_decl(' apps/common/xanadu/vagent/stdlib/*.vagent` returns only the `def` site.
- `compiler.vagent` is `behavior StagedCompiler` (`compiler.vagent:40`) with `on CompileRequested`
  clauses at lines 62 and 77 and **no `def` declarations**; `coordinator.vagent` likewise has only
  `var`s and `on` clauses (`coordinator.vagent:37–90`). No `on` clause anywhere calls a member def.
- The real sibling-call edges the plan should have cited: `is_expr`→`is_literal` (`ast.vagent:15`);
  `should_lower`/`should_stub`→`decl_disposition` (`decls.vagent:45,51`);
  `match_pattern_triple`→`match_belief` (`mind.vagent:220–222`); `evaluate_maintain_condition`→
  `holds_fact` (`mind.vagent:283`); `should_trigger_restoration`→`evaluate_maintain_condition`
  (`mind.vagent:287`); `configure_descriptor`→`is_pure_descriptor`/`is_closed_descriptor`
  (`fragment.vagent:35–36`); plus the internal dispatch chains in `arbitration.vagent`,
  `resolve.vagent`, and `emitter.vagent`.

**Fix:** Replace the parenthetical with the actual call graph, e.g. "(`is_expr`→`is_literal` in
`ast.vagent:15`; `should_*`→`decl_disposition` in `decls.vagent:45,51`; `match_pattern_triple`→
`match_belief` in `mind.vagent:220–222`). Sibling member-def calls are the proven sharing mechanism
— but note they are *checker-accepted code*, not executed paths, since no `on` clause reaches them
either."

### 2. (§2, lines 50–52) "Any produced value drives truthiness" misstates the mechanism — and `where` guards are strict, not lenient

**Problem:** The plan asserts: "Conditions (`if`/`while`/`where`) are lenient — any produced value
drives truthiness (`boolGate`, `compiler.cpp:641`) — so `if x == y then …` is legal even though
`x == y` is `Str`-typed." Two errors: (a) `boolGate` applies **only** when the condition's type is
`Scalar::Bool`; for every other type the `if`/`while` lowering is plain goal success/failure and the
produced value is discarded — `if ""` (a `Str` literal) always takes the `then` branch because the
literal always *succeeds*, regardless of the string's truthiness (`evaluateStringTruthiness` in
`vortex_core` is never consulted by `if`). The leniency is "non-Bool conditions are goal
predicates", not "values drive truthiness". (b) `where` match-arm guards are **not** lenient: they
are checked via `condition()` with `allowBareBool=false`, which *rejects* a bare `Bool` ("a Bool
condition must compare with '== true' or '== false'"). The plan's own §6a rewrite
(`if c ? any(SET) then true else false`) relies on the non-Bool leniency — that part works — but the
stated rule would lead an implementer to write `where some_bool` in a `match` arm and get a checker
error.

**Evidence:**

- `compiler.cpp:641–646` — `boolGate` wraps the condition only
  `if (types_[condition] == Scalar::Bool)`; `compiler.cpp:3262–3269` (`if`) and `3287–3298`
  (`while`) emit the raw condition otherwise — success selects `onTrue`, failure selects `onFalse`,
  value discarded.
- `checker.cpp:1815–1832` — `condition()` takes `allowBareBool`; the bare-`Bool` refusal is at
  `1827–1831`. `if`/`while`/decl-guards pass `true` (`checker.cpp:3312,3573,3598,3620`); match-arm
  `where` passes the default `false` (`checker.cpp:2742–2743`).
- `tests/xuzz/vagent_checker_test.cpp:132` —
  `VagentCheckerTest.RejectsBareBoolMatchGuardsAndContracts` rejects `?n where enabled => …` inside
  a member `def`.

**Fix:** Restate precisely: "`if`/`while` conditions may be any type; a `Bool` is gated through
`boolGate` (value truthiness), anything else is a goal predicate whose *success* selects the branch
and whose value is discarded — so `if \"\"` always succeeds. Match-arm `where` guards are strict: a
`Bool` there must be written `== true`/`== false`."

### 3. (§4, lines 181–188) Track B `byte_at` example cannot pass the plan's own gates — and hides a checker/emitter type split

**Problem:** The proposed `is_digit` rewrite is broken three ways, and the plan never discloses the
underlying cause:

1. `let code := byte_at(c, 0)?` — `byte_at` never produces `none`. Out-of-range input makes the VM
   `ByteAt` operation *fail the goal* (`vortex_vm.cpp`, `ByteAt` case ~1989–1997), and `?`
   (SoftUnwrap) propagates that failure rather than yielding `none` (`checker.cpp:2353–2356`,
   `compiler.cpp:2964–2977`). The `if code == none then false` arm is unreachable — and on empty
   input the whole `def` fails (≈ `false` by goal semantics, which is fine, but not via the written
   path).
1. Even ignoring (1), `code == none` is a **checker TypeMismatch**: after `?`, `code` is `Int`, and
   `none` has type `<none>`; `compatible(<none>, Int)` is false — `<none>` only unifies with `Opt`
   types (`checker.cpp:2279–2280` `expectType`, `733–767` `compatible`). The example fails the
   plan's P1 gate ("`diagnostics()` clean") as written.
1. Undisclosed layer split: the **Checker** types `byte_at` → `Opt<Int>` (`checker.cpp:1082–1083`)
   but the **Emitter** preflight types it → `Int` scalar (`compiler.cpp:1496–1497`). So
   `byte_at(c,0)?`, `?? fallback`, and `match byte_at(…)` with `none`/`Some` arms are all
   *checker-clean yet emitter-refused* ("unwrap requires an Opt operand" `compiler.cpp:1018–1020`;
   coalesce requires `Scalar::Opt` `2064–2066`; `none` pattern requires Opt subject `720–741`). The
   plan's verification section (line 205–206) waves at "`Opt<Int>` unwrap in member-def position is
   unproven" but does not state that the two front ends disagree on the type — an implementer cannot
   predict which Track-B forms survive without reading both.

**Evidence:** Plan lines 181–188 quote the broken example verbatim. Repo citations above; the
`byte_at` bridge itself (`compiler.cpp:4151–4171`) confirms the 0-based VAgent API over a 1-based VM
op that fails on out-of-range.

**Fix:** Rewrite the example to the emitter-safe shape — `let code := byte_at(c, 0)` then nested
range `if`s (empty input goal-fails ≈ `false`), or keep the `Opt<Int>` form and fix the
checker/emitter disagreement first (a C++ change needing its own `P<k>`). Add the checker-vs-emitter
`byte_at` type split to §7 cross-cutting corrections and to the P0 probe list.

### 4. (§3, lines 124–127) Dead-code accounting is inconsistent: "used" survivors become dead, and "every def in parser.vagent" is wrong and self-contradictory

**Problem:** Two defects in WS1.3:

1. The defs the table marks "used" have **only dead callers**. `is_whitespace` is called solely from
   `skip_whitespace_and_comments` (`lexer.vagent:182`), itself dead-listed; `is_ident_start`,
   `is_digit`, `is_keyword`, `scan_ident`, `scan_digits` are called solely from
   `next_token_kind`/`next_token_text` (`lexer.vagent:73–148`), also dead-listed. After WS1.3
   deletes those callers, six retained defs have zero callers — the exact "uncalled parallel copies"
   drift the plan warns about. The plan must either delete the transitively-dead set or mark the
   retained vocabulary `// reserved` deliberately (its own rule, line 127).
1. "*every* def in parser.vagent have no callers" is factually wrong — `operator_precedence` is
   called by `is_binary_operator` (`parser.vagent:110`) — and deleting every parser def contradicts
   WS3, which *converts* `operator_precedence`, `classify_statement_kind`, `classify_decl_kind`, and
   the `is_*_keyword`/`is_*_operator` classifiers in that same file (plan lines 226, 229, 235). P2
   converts them, P4 deletes them — the ordering and the surviving-call-graph are unspecified.

**Evidence:** Plan lines 124–127; `lexer.vagent` call sites above; `parser.vagent:90–118`.

**Fix:** Publish the actual caller graph (leaf vs internal defs) per file; sequence deletion after
WS3 conversion; state explicitly which defs survive as the "canonical vocabulary" and mark them
`// reserved` if they remain uncalled.

### 5. (§5, lines 252–255) Verification caveat misstates the test evidence: member-def `match` *is* checker-tested

**Problem:** "all match/Map tests drive expressions/statements via `Parser().parseExpression()`, not
agent member defs" is wrong at the checker level.
`VagentCheckerTest.PatternMatchingAndExhaustiveness` runs `diagnostics()` on full programs with
`match` **inside `def f` inside `agent A`** — positive cases for `Bool`/`Opt`/`MicroVersion`/ tuple
patterns, wildcard exhaustiveness, and `let Some(?x) := o else …` refutable lets — plus
`RejectsBareBoolMatchGuardsAndContracts` at line 132 exercising `match` in member-def position. What
is genuinely unproven is narrower: **fragment-compile + VM execution** of `match`/`Map` inside
member defs — `vagent_pattern_match_test.cpp` and `vagent_compiler_test.cpp:1400+` compile `match …`
via `Parser(source).parseExpression()` + `compileStatement`, never through an agent decl. The
caveat's conclusion (probe before rollout) survives, but "unproven on this exact surface" overstates
the gap and could mis-scope the probe.

**Evidence:** `tests/xuzz/vagent_checker_test.cpp:132,2121–2230` (member-def `match` via
`diagnostics()`); `tests/xuzz/vagent_pattern_match_test.cpp:31–34` (`parseExpression` +
`compileStatement` harness); `tests/xuzz/vagent_compiler_test.cpp:1400–1496` (expression-level
`match`/`Map` compile-run cases).

**Fix:** Narrow the claim: "checker-level `match`/`Map` inside member defs is exercised by
`VagentCheckerTest`; the unproven surface is fragment lowering + execution — gate the first broad
rollout on one exec probe of `match`/`Map` inside a member `def`."

### 6. (§7, lines 305–310) `is_meta_reserved` survey numbers wrong in both directions; misses `infer_binary_type` contradicting §2

**Problem:** The plan says "`is_meta_reserved` is missing 6 of the 22 real `std:meta` reserved
names." Actual: C++ `isStdMetaReservedName` lists **24** names (`checker.cpp:147–157`);
`checker.vagent`'s `is_meta_reserved` (`checker.vagent:20–38`) has **15**, missing **11** (`run`,
`value_of`, `grab_of`, `step_of`, `values_of`, `set_values`, `set_var`, `link_of`, `links_of`,
`set_link`, `append_link`) and carrying **2 extras** (`reify`, `validate` — real meta surface names
but *not* in the C++ reserved list, so the `.vagent` model diverges in both directions: it would
flag a legal `def validate()` that C++ accepts). Even under the most generous reading of "22" (24
minus the `run`/`value_of` special forms), the missing count is 9, not 6. The same bullet misses two
larger staleness defects in the same file: `is_impure_call` (`checker.vagent:73–86`) lists 10 names
while the checker treats ~24 meta calls as impure (`graft_*`/`learn_*` pairs, `prune`, `unlearn`,
`set_weight`, `sprout_synapse` all absent), and `infer_binary_type` (`checker.vagent:103–119`)
returns `"Bool"` for comparisons — directly contradicting the plan's own §2 verified fact that
comparisons yield the operand type. An implementer "fixing" the count to 22 would still ship a wrong
list.

**Evidence:** `checker.cpp:147–157` (24-name reserved list); `checker.vagent:20–38` (15 names +
extras); `checker.cpp` builtin/meta sections marking `graft_*`/`learn_*`/`prune`/`unlearn`/
`set_weight`/`sprout_synapse` impure; `checker.vagent:103–119` vs plan §2 lines 45–46.

**Fix:** Recount against `checker.cpp:147–157` explicitly (state which canonical list), remove or
justify the `reify`/`validate` extras, extend the sweep to `is_impure_call` and
`infer_binary_type`/`infer_unary_type` — the latter must return the operand type for comparisons or
be deleted as wrong-by-construction.

## MINOR

### 1. (§2, line 46; §7, line 307) `kR1AstKinds` is 91 tags, not "100 canonical tags"

**Problem:** "`kR1AstKinds` (100 canonical tags, `r1_ast.hpp:13–115`)" — the enum block contains 91
tags (counted). `DeclKind` has 19 values; serialized tags are `decl.fn`/`decl.behavioruse` (the plan
gets those right).

**Evidence:** `apps/common/xanadu/vagent/r1_ast.hpp:13–115`; `apps/common/xanadu/vagent/ast.hpp`
`DeclKind` enum (19 entries incl. `Method`, `BehaviorUse`).

**Fix:** "91 canonical tags".

### 2. (§3, line 119; §5, line 227; §6, line 296) `is_keyword` has 30 `|`-disjuncts, not 25

**Problem:** Three places say "25"; the disjunction `w == "…" | w == "…" | …` has 30 terms
(`lexer.vagent:54–59`), i.e. ~29 choice points, not 25.

**Fix:** "30-way `|`-disjunct" / "~29 choice points".

### 3. (§2, line 61) Map key domain omits `Cell`

**Problem:** "Key domain is canonical scalars (`Str`/`Int`/`Bool`)" — `mapKeyType` also accepts
`Cell` (`checker.cpp:107–109`).

**Fix:** "`Str`/`Int`/`Bool`/`Cell`".

### 4. (§2, lines 45–46) Comparisons "return the operand type" misses the `MicroVersion` exception

**Problem:** `==`/`!=`/`<`/`<=`/`>`/`>=` return the operand type **except** when either side is
`MicroVersion`, which returns `Bool` (`checker.cpp:2425–2428` before the `return right` at 2439).
Load-bearing here because `coordinator.vagent:28–29` declares `MicroVersion` fields.

**Fix:** Add the exception clause.

### 5. (§2, lines 63–67) Scan-builtin list includes two phantom names and mislabels two real exports

**Problem:** The operand list `tab move match many upto any find pos subject bal tab_end` mixes
three statuses: `bal`/`tab_end` are checker-admitted under the `std:goal` gate
(`checker.cpp:1115–1123`) but have **no compiler lowering** (the builtin table at
`compiler.cpp:4230–4281` covers only 9 of the 11 gated names) and **no `std:goal` export** — calls
to them cannot compile. Conversely `pos`/`subject` **are** real `std:goal` exports
(`vortex_stdlib.cpp:5660,5687`) *and* compiler builtins — "compiler builtins, not real `std:goal`
exports" is inaccurate for those two.

**Fix:** Split the list: 9 compiler-lowered builtins
(`tab move match many upto any find pos subject`), 2 checker-phantoms (`bal tab_end` — flag for
removal or implementation), and note `pos`/`subject` dual status.

### 6. (§5, lines 241–242) Fixed-slot def counts undercounted

**Problem:** "`arbitration.vagent` … 7 defs × 4 copy-pasted blocks" — 18 defs exist
(`arbitration.vagent:68–357`) and at least 8–10 iterate all four `i*` slots (`enroll_intention`,
`get_intention_state`, `get_intention_step`, `advance_step`, `park_on_event`, `wake_on_percept`,
`check_deadlines`, `complete_intention`, `select_highest_priority_ready`, `reset`). "`mind.vagent` …
4 defs × 8-slot scans" — 5 defs scan all eight `b*` slots: `assert_fact` (80), `retract_fact` (156),
`holds_fact` (201), `query_pattern` (227), `query_belief_object` (239).

**Fix:** Recount or say "~10 defs"/"5 defs".

### 7. (§3, line 125; §5, lines 226–229) parser.vagent caller claim wrong; classifier counts and invented-tag lists incomplete

**Problem:** (a) `operator_precedence` *does* have a caller (`is_binary_operator`,
`parser.vagent:110`) — see MAJOR 4. (b) `classify_decl_kind` has **11** branches, not "10+10"
(`parser.vagent:124–151`; `decls`-side too). (c) The invented-tag list is incomplete:
`parser.vagent` also emits `decl.module`/`decl.import`/`decl.unknown` and every `stmt.*` tag is
non-R1; `ast.vagent` also invents `lit.record` (`ast.vagent:10,93`); `expand.vagent` invents
`"static"`/`"splice"`/`"cells"`/`"call"`/`"paren"` kind strings (`expand.vagent:12–56`) and hosts
unlisted `is_*`/`parse_path_head`/`desugar_cells_path` dispatch chains the WS3 survey missed
entirely. (d) `decl.behavior_use` lives in `decls.vagent`, not `ast.vagent` as §7 groups it.

**Fix:** Correct counts; extend the stale-vocab sweep to `expand.vagent` and the `stmt.*`/
`decl.module|import|unknown`/`lit.record` tags; fix attribution.

### 8. (§7, lines 311–315) `operator_precedence` missing-ops list omits `<-`; cargo-cult scope understated

**Problem:** The missing-operators list (`??`, `or`, `and`, `..`, `to`/`by`, `++`) omits `<-`
(`RevAssign`, spec level 1) — and `!`/`not` are unary, not binary. The cargo-cult bullet names only
`std:goal`, but `import std:meta` is equally unused in `lexer.vagent`/`parser.vagent`/
`checker.vagent`/`decls.vagent` (no meta calls in those files — only `emitter.vagent:261`
`build_spec`→`build_fragment` and `fragment.vagent:65–84` use meta names), and every
`import std:compiler:*` is a universal no-op capability gate since no cross-module dispatch exists
(`checker.cpp:3681–3695`).

**Fix:** Add `<-`; widen the import audit to `std:meta` and `std:compiler:*`.

### 9. (§7, lines 316–317) "Regenerate from the enum" is infeasible literally; `emit_binary_opcode` has additional mislabels

**Problem:** `OpcodeKind` has no string names — the `#NAME` spellings are `.vagent`-invented;
ordinals 0–56 do match enum order and the real gap is the `Scan*` opcodes 57–67. "Mark the table
generated" is the viable option. Also `emit_binary_opcode` (`emitter.vagent:140–157`) maps
`&`/`|`→`#AND`/`#OR` — but `&`/`|` are Tier-3 goal combinators, while Tier-2 `and`/`or` lower to
`#BOOL_AND`/`#BOOL_OR` (`compiler.cpp:2998–3070`, `3131–3139`) — and lists `&&`/`||`, which are not
VAgent operators at all.

**Fix:** "Mint `#KIND`-spelled names or mark generated"; note the `&`/`|` mislabel and drop
`&&`/`||`.

### 10. (§8, line 325) P0 probes require C++ test additions — tension with "Nothing here changes C++"

**Problem:** "each probe passes `exec` in `VagentExecutorTest` style" means adding `TEST()`s to
existing C++ test files — new code in existing C++ files, contradicting line 334's blanket "Nothing
here changes C++". Trivial in practice (probes are verification, and test additions typically ride
with the change they verify) but the plan should say so, and the additions arguably need register
coverage under the same rule as B1.

**Fix:** One sentence: "P0 adds `TEST()`s to `tests/xuzz/vagent_*_test.cpp`; counted as
verification, registered under the phase's `P<k>`."

### 11. (§6, lines 291–297) `is_plan_tried` is not a "thin wrapper"; "seven copies" enumerates six

**Problem:** `is_plan_tried` (`arbitration.vagent:85–95`) is an 8-branch bitmask dispatch over `p*`
slots, not an `if x then true else false` wrapper — only `int_to_bool` and `is_binary_operator` fit
that description. And §3's "seven copies of the scanner shape" names six defs; the seventh site is
the inline `rest ? (tab(…) | "")` inside the whitespace-skip bodies — say so.

**Fix:** Reword both.

VERDICT: NOT CONVERGED
