# Round 1 critique: System Architect (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root. Tally: 0 BLOCKING, 6 MAJOR, 9 MINOR.

Scope note: this review covers architectural layering, DRY consolidation, the C++-vs-Vortex division
of labor, resource lifecycle/retention, mechanical sympathy of the proposed idioms, and P0→P5
sequencing. Every `.vagent` claim below was verified against the 13 files in
`apps/common/xanadu/vagent/stdlib/`; every C++ claim against
`apps/common/xanadu/vagent/{checker,compiler,parser}.cpp`,
`apps/common/xanadu/vortex/{vortex_vm,vortex_stdlib}.cpp`, and the canonical tables (`token.cpp`,
`r1_ast.hpp`, `vortex_vm.hpp`, `vortex_core.hpp`, `decls.cpp`).

## BLOCKING

None.

## MAJOR

### 1. (§4 Track B, lines 176–192) The `byte_at` example cannot compile — `Opt` is erased to `Int` and every unwrap form is refused

**Problem:** Track B's target shape is wrong on three independent grounds, and the plan's own P0
probe ("`byte_at` `Opt<Int>` unwrap in member-def position") tests a construct the compiler refuses
*everywhere*, not just in member-def position — so the probe cannot pass as specced and P1 stalls
with no documented fallback.

**Evidence:**

- The example (`plan:182–187`) writes `let code := byte_at(c, 0)?` then
  `if code == none then false`. Two defects:
  - `expr?` soft-unwrap requires a `Scalar::Opt` operand (`compiler.cpp:1018–1020`, "unwrap requires
    an Opt operand"), but `byte_at`'s scalar preflight types it `Scalar::Int` / `Type{"Int"}`
    (`compiler.cpp:1490–1498`) — the checker's `Opt<Int>` (`checker.cpp:1082–1083`) is erased one
    layer down. `byte_at(c,0)?` is refused at compile time regardless of where it appears.
  - After unwrap `code` is `Int`; `code == none` compares `Int` to the `none` literal, which the
    checker types `absent`/`<none>` (`checker.cpp:2279–2280`). `absent` is only compatible with
    `Opt<T>` (`checker.cpp:737–738`), so `diagnostics()` — the plan's own P1 gate — reports
    TypeMismatch.
- The comment "none on empty → else arm" misdescribes the mechanics twice over: `opt?` on `none`
  emits `#Fail`/backtracks (`compiler.cpp:2964–2976`, `parser.cpp:1303–1311`), and `byte_at`'s
  out-of-bounds path doesn't produce `none` at all — the `ByteAt` op calls `backtrack(cursor)` on
  invalid index (`vortex_vm.cpp:1989–1998`), i.e. goal failure propagates to the nearest enclosing
  choice point. There is no none-arm in the `byte_at` lowering (`compiler.cpp:4157–4171` emits only
  `Max`/`Add`/`ByteAt`).
- The same erasure refuses every other Opt-elimination spelling:
  `match byte_at(...) with { none => … }` — `none` patterns require an `Opt`/`Any`/`Bottom`/`Cell`
  subject (`compiler.cpp:720–724`), and `byte_at` is `Int`; `byte_at(...) == none` hits
  `requireSame(Int, Opt)` (`compiler.cpp:629–633`, used at `:1091`); `let b: Opt<Int> := byte_at(…)`
  hits `requireSame(Int, Opt)` via the annotation arm (`compiler.cpp:1213–1219`). The one checker
  test that "passes" (`tests/xuzz/vagent_checker_test.cpp:1506`) only runs `diagnostics()` — the
  checker half — and would be refused by the compiler preflight.
- What *does* work `.vagent`-only: `let code := byte_at(c, 0)` with no unwrap. `code` is `Int` at
  run time; at check time `Opt<Int>` comparisons still pass because `compatible()` lets `Int`
  satisfy `Opt<Int>` (`checker.cpp:741`), and `Int >= Int` returns the operand
  (`checker.cpp:2424–2439`). Out-of-bounds then fails the goal via `ByteAt` backtrack — which is
  *exactly* the failure-propagates-as-false semantics the plan already endorses for Track A goal
  predicates (`plan:165–174`). So the correct Track B shape is `let code := byte_at(c, 0)` + range
  `if`s (preferably `&`-conjoined to avoid one `Choice` per `if` — see MINOR-6), with no `?`, no
  `== none`, no match arm.
- The plan asserts "Nothing here changes C++" (`plan:334`). That holds *only* if Track B uses the
  no-unwrap spelling above; if an implementer instead "fixes" the erasure in `compiler.cpp`, that is
  a language/runtime change requiring a numbered P-proposal the plan does not register.

**Fix:** Rewrite the Track B example to the compilable shape (`let code := byte_at(c, 0)` then
nested/`&`-conjoined range tests; empty input fails the goal — document that as intended). Re-spec
P0's fourth probe as "`byte_at` result consumed in numeric comparison position inside a member
`def`" (the risky surface is member-def position, not the unwrap — the unwrap is refused
everywhere). State explicitly that `Opt<Int>`-typed `byte_at` cannot be unwrapped, `none`-matched,
or `== none`-compared anywhere in the current compiler, so Track B must not use those forms; if a
future phase wants them, that is a compiler fix + proposal, out of this refactor's scope.

### 2. (§3 WS1 + §4 WS2 + §9.2, lines 105–135, 176–197, 347–348) Three membership substrates are proposed with no decision rule — and `byte_at` ranges cannot dedup what `in_class` dedups

**Problem:** WS1 collapses all nine `is_*` predicates onto one parameterized `in_class(c, set)`
helper whose body is "the only `?`-scan, once" (`plan:110–113`). WS2 Track B then moves "the classes
that are range-expressible" onto `byte_at` range nests (`plan:176–192`). Every current class *is*
range-expressible (all sets are ASCII), so Track B orphans `in_class` — or, if predicates keep
calling it, Track B never lands. Track C (`char_in_set` builtin, `plan:194–197`) is the only
substrate that both dedups *and* drops `?`, and it is deferred. The plan never says which class uses
which substrate.

**Evidence:**

- `in_class(c, set)` parameterized by an arbitrary `Str` set cannot be re-expressed with `byte_at`
  ranges: `byte_at` yields one char *code* (`vortex_vm.cpp:1999–2000`) and range tests compare
  against hardcoded constants. A parameterized helper needs either the `?`-scan (`any(set)` — the
  charset is a runtime `Str` operand, `compiler.cpp:4241–4262`, `vortex_vm.cpp:1476–1515`), a
  `char_in_set` builtin (Track C), or a hand-rolled per-set enumeration — i.e. the per-class
  divergence WS1 exists to eliminate.
- Hand-rolled `byte_at` ranges per class are *more* verbose and *less* deduplicated than the
  `?`-scan helper they replace: `is_ident_start` (`lexer.vagent:21–24`) becomes three range nests or
  a shared multi-range helper — a second parameterized shape alongside `in_class`. The plan
  half-acknowledges this ("more verbose per-class, which is exactly why WS1's single-helper collapse
  matters", `plan:191–192`) but does not draw the conclusion that Track B *undermines* WS1's
  collapse for multi-range classes.
- A third substrate exists and is unconsidered: `byte_at` + a `for`/`while` loop over `str_len(set)`
  comparing codes — no `?`, no builtin, pure `Int` (though `for i in a..b` materializes a
  `List<Int>` via `#RANGE_LIST`, `compiler.cpp:3527–3543`, and `return`/early-exit inside member
  `def`s is itself unproven — needs a probe if adopted).
- `?`-scan `in_class` is mechanically viable today: `any(set)` accepts a runtime string operand and
  lowers to `ScanAny` (`compiler.cpp:4241–4262`); the `?` left operand only requires `Str`
  (`compiler.cpp:1078–1084`). Keeping `?` (owner-ruled, `plan:340–346`) makes `in_class`-on-`?` the
  lowest-risk canonical membership predicate.

**Fix:** Pick one membership substrate per class and write the decision rule down. Recommended:
`in_class` stays `?`-scan-based as the single canonical membership predicate (it is the only form
that takes an arbitrary set without new C++); Track B's `byte_at` ranges apply *only* where a class
is a single contiguous range used in a genuinely hot path — arguably none today, since nothing
executes — or Track B is descoped to "drop the `res > 0` wrapper" (Track A) until Track C lands. If
Track C (`char_in_set`) is adopted later, `in_class` re-implements on it with zero call-site churn —
say so. Do not ship both `in_class`-on-`?` and per-class `byte_at` nests for the same classes.

### 3. (§5 Map candidates, lines 231–237; §8 P2/P5, lines 327–330) `Map` materialization is unspecified — a per-call literal rebuilds the table with `#MAP_CREATE` + N×`#MAP_SET` and AVL cell churn on every lookup

**Problem:** The plan prescribes `Map<Str,Int>` for `operator_precedence`,
`opcode_kind`/`opcode_name`, `decl_disposition` — all dispatch tables consulted in hot paths (per
token, per emitted op) — but never says where the `Map` lives. A `Map` literal inside the `def` body
is re-evaluated on every call.

**Evidence:**

- `emitMapLiteral` lowers a literal to one `#MAP_CREATE` host call plus one `#MAP_SET` per pair *per
  evaluation* (`compiler.cpp:4393–4425`), and `mapSet` performs an AVL insert with cell links and
  rotations (`vortex_stdlib.cpp:4320+`, "std:map AVL balancing" `:4121`). A 20-entry
  `operator_precedence` table costs ~1 create + 20 sets + 40 operand emits ≈ 60 host ops plus O(n
  log n) arena cell writes **per call** — versus the ~20-comparison if-chain it replaces. For
  `opcode_kind`/`opcode_name` (57–68 entries, called per instruction emitted) the literal form is
  strictly worse than the if-chain on both ops and allocation.
- The correct shapes are (a) an agent `var` table built once (`var prec: Map<Str,Int> := Map{…}` —
  `Map{ k: v, … }` literal syntax, `parser.cpp:1524–1546` — persists for the agent's lifetime,
  bounded, one build), or (b) `match`, which lowers to an `Eq`/`Branch` decision chain minting
  **no** `Choice`/`Fail` for pattern tests (`compiler.cpp:1264–1267`, `:3413–3436`) —
  allocation-free and idiomatic for literal dispatch. The plan's open decision 3 (`plan:349–350`)
  prefers `Map` for name→value tables "without pricing" either materialization; the bidirectional
  `opcode_kind`/`opcode_name` pair also needs a stated answer (two tables = 2× memory; one table +
  `for (k,v) in m` inverse walk = O(n) per call — `for`-over-`Map` exists, `compiler.cpp:3300–3308`,
  `checker.cpp:2913–2944`).
- The `m[op] ?? 0` read path the plan sketches (`plan:235`) exercises `Index`→`Scalar::Opt`
  (`compiler.cpp:1937–1938`) + `??`/`Coalesce` (`compiler.cpp:4459–4465`) — a *different* risky
  surface than bare `Map` mutation, and it is not among the P0 probes (see MAJOR-4).

**Fix:** State the materialization rule: dispatch/read-only tables used in loops become agent `var`s
initialized once (verify `var m: Map<K,V> := {…}` in agent scope — itself a P0 probe), or `match`
where arms are literal dispatch. Add a P0 probe for "`Map` literal in agent `var` initializer" and
"`m[k] ?? default` inside a member `def`". Price both forms (ops + arena cells per call) in §5 so
the `match`-vs-`Map` split in open decision 3 is argued, not asserted.

### 4. (§8 P0, line 325) The probe set is incomplete and one probe is misaimed — and no probe has a stated fallback

**Problem:** P0 gates "the risky idioms before any broad rollout" but (a) tests one construct that
is refused independent of member-def position, (b) tests one construct that is already proven, and
(c) omits the exact idioms WS3/P5 actually roll out. No probe names what happens on failure, so a
failed probe leaves the phase with no documented path forward.

**Evidence:**

- "`byte_at` `Opt<Int>` unwrap in member-def position" cannot pass anywhere: `byte_at` scalar-types
  `Int` (`compiler.cpp:1496`) and unwrap requires `Scalar::Opt` (`compiler.cpp:1018–1020`). The risk
  was misdiagnosed — it is not member-def-specific. Re-spec as "`byte_at` result in numeric
  comparison position" (the form MAJOR-1's fix actually needs).
- "member-def→member-def call" is already proven, not risky: sibling calls are pervasive in the
  existing scaffold — `is_expr`→`is_literal` (`ast.vagent:15`),
  `is_binary_operator`→`operator_precedence` (`parser.vagent:110`),
  `match_belief`/`match_pattern_triple`/ `evaluate_maintain_condition`/`should_trigger_restoration`
  (`mind.vagent:220,283,287`), `emit_binary`→`emit_binary_opcode`→`opcode_kind`
  →`alloc_slot`→`emit_instruction` (`emitter.vagent:208–213`). Keep the probe for completeness but
  do not list it as de-risking.
- Missing probes for idioms the plan itself specifies: `??`/`Coalesce` (`compiler.cpp:2057+`,
  `:4459–4465`), `m[k]` `Opt<V>` read + unwrap (`compiler.cpp:1937–1938`, `:2964–2976`), `Map`
  literal in an agent `var` initializer (MAJOR-3), `for (k,v) in m` iteration
  (`checker.cpp:2928–2944`), and — if P5 survives — record-valued `Map` slots with field writes
  through `Opt` (see MINOR-7).
- "each probe passes `exec` in `VagentExecutorTest` style" (`plan:325`) names the harness but no
  fallback: e.g. "if `match`-in-member-def fails, WS3 conversions for that file revert to corrected
  if-chains" or "if `byte_at` comparison fails, Track B reverts to Track A `?`-scan wrappers".
  Without fallbacks a single failed probe silently blocks P1–P3.

**Fix:** Rewrite the P0 table with the corrected probe list above, mark the member-def-call probe as
regression-only, and add a fallback column per probe naming the revert shape. Note that probes run
in executable (non-member-def) positions where possible — member defs cannot execute until 5.2 — so
each probe should state which surface it actually exercises.

### 5. (§3 WS1.3, lines 124–127; §8 P4, line 329) "Delete dead defs" uses the wrong criterion for a scaffold — and deleting the listed roots cascades to the whole lexer agent

**Problem:** The dead-code rule "have no callers" is wrong-headed here: *no* def in the eleven
pass/cognitive modules has an external caller — there are no `on` clauses and no cross-module
dispatch (verified: only `compiler.vagent`'s `on CompileRequested` clauses and
`coordinator.vagent`'s `on` clauses exist;
`VagentLineageTest.MemberDefCallRefusesOutsideAgentScope`,
`tests/xuzz/vagent_lineage_test.cpp:1379`). Every def is uncalled today; the scaffold's defs *are*
the specification of the future passes. Deleting
`next_token_kind`/`next_token_text`/`skip_whitespace_and_comments` removes the lexer's core spec
(char→token-kind classification, whitespace/comment skipping) — that is not drift, it is the
unimplemented future. And the cascade is unstated: those three defs are the *only* callers of
`is_whitespace`, `is_ident_start`, `is_digit`, `scan_ident`, `scan_digits`, `is_keyword`
(`lexer.vagent:73–76,145–148,182`), so deleting them orphans six more defs and leaves the entire
`Lexer` agent dead.

**Evidence:**

- `parser.vagent` is *entirely* dead — the only intra-agent edge is
  `is_binary_operator`→`operator_precedence` (`parser.vagent:110`), and `is_binary_operator` itself
  has no callers. P2 then "converts" a def nobody can call; fine as spec hygiene, but the plan
  should say the whole agent is spec-only.
- Conversely the genuinely-unused helpers (`is_newline`, `is_ident_part`, `is_hex_digit`,
  `scan_hex_digits`, `lexer.vagent:16–51`) duplicate covered sets — though `scan_hex_digits`
  plausibly spec-covers the C++ lexer's `0x` literals (`lexer.cpp:150–153`), so even "unused" is not
  "drift".
- WS1.3's own table (`plan:86–94`) labels `is_whitespace`/`is_ident_start`/
  `is_digit`/`scan_ident`/`scan_digits`/`is_keyword` "used" — their only callers are the dead roots,
  so the used/dead distinction the plan draws is caller-count, not reachability-from-an-entry-point.

**Fix:** Replace the caller-count criterion with a spec-vs-drift criterion: defs that constitute the
intended pass contract (token classification, whitespace skipping, the precedence table, opcode
tables, classifiers) stay — marked `// canonical` or `// reserved` per the plan's own alternative —
and only true duplicates/vestigial helpers are deleted. State the fixpoint rule explicitly (deleting
roots re-evaluates callers until stable) and record in the appendix which defs are kept-as-spec vs
deleted, so P4's "delete dead defs everywhere; divergence list empty" gate is checkable.

### 6. (§5 WS3, lines 216–256) The dispatch-conversion survey is incomplete — and it misses `expand.vagent`'s re-encoding of the `SystemDimensions` vocabulary, a dimension-registration duplication in this lane

**Problem:** §5 claims "Every dispatch below is currently `if/else if`" and tabulates the
`match`/`Map` candidates, but at least ten dispatch sites are missing — including one that
duplicates canonical dimension names across the C++/Vortex boundary, exactly the class of staleness
WS3 exists to fix.

**Evidence:**

- `expand.vagent:31–39` `parse_path_head` dispatches on `"d.values"`, `"d.step"`, `"d.grab"`,
  `"d.vars"`, `"d.spin"` — five of the 21 canonical `SystemDimensions` (`vortex_core.hpp:35–61`:
  grab, step, spin, stack, contract, clone, cursors, cache, vars, values, pinningCursors, name,
  role, dims, stdlib, clause, scan, stores, left, right, height) hardcoded as `Str` literals with an
  `else path` passthrough. Same staleness class as the opcode table; belongs in the
  canonical-vocabulary appendix *and* the WS3 worklist.
- `decls.vagent:60–96` — five more classifier if-chains (`is_callable_decl`, `is_structural_decl`,
  `is_event_decl`, `is_modular_decl`, `is_state_decl`, ~20 branches total) are not in the `match`
  table; only `decl_disposition` is listed (under `Map`).
- `emitter.vagent:164–174` `is_jump_opcode`/`is_terminal_opcode`; `arbitration.vagent:85–108`
  `is_plan_tried`/`mark_plan_tried` (8-way `plan_id` dispatch with arithmetic — `match` or a
  computed shift once bitwise ops exist); `mind.vagent:213–217,273–276` `match_belief`/
  `can_trigger_plan`; `decls.vagent:105–111` the inner `kind` chains in `record_lowered_decl`;
  `resolve.vagent:132–143` `is_local_variable`/ `is_agent_field` wrappers. Small, but P2's "no
  behaviour change intended" sweep implies completeness.
- Note `is_plan_tried`/`mark_plan_tried` already use a *bitmask* `Int` (`arbitration.vagent:85–108`)
  — more compact than the `Map<Int,Bool>` P5 contemplates; the plan should acknowledge the existing
  encoding before proposing a conversion.

**Fix:** Extend the §5 tables (or add an explicit "remaining dispatch sites" list) to cover the
sites above; add the dimension-path vocabulary to the canonical appendix alongside char
sets/keywords/opcodes/R1 tags; state whether small wrappers (2–3 branches) are in scope for `match`
or deliberately left.

## MINOR

### 1. (§7, lines 305–317) Evidence counts are wrong throughout — the canonical appendix must be generated from C++ oracles, not hand-counted

- "100 canonical tags, `r1_ast.hpp:13–115`" — the array has **91** entries (verified by count;
  `r1_ast.hpp:13–115`).
- "missing 6 of the 22 real `std:meta` reserved names" — `isStdMetaReservedName` has **24** names
  (`checker.cpp:147–157`), and `checker.vagent:21–38`'s 15-name list both misses 11 of them *and*
  includes `reify`/`validate`, which are `kVerbs` (`decls.cpp:330–382`, 51 verbs) but not
  reserved-for-shadowing names.
- "`is_keyword` 25 `|`-disjuncts" — `lexer.vagent:54–59` has **30** disjuncts (~29 `|` ops → ~29
  `Choice` mints, not "25 choice points"), includes `code`/`cells`/`static`/`splice` which are *not*
  reserved words (absent from `isReservedWord`, `token.cpp:8–79`; they lex as identifiers and are
  matched contextually via `acceptWord`, `parser.cpp:219`), and misses ~40 of the 68 canonical
  reserved words plus the five contextual `Kw*` forms (`lexer.cpp:109–118`).
- "7 defs × 4 copy-pasted blocks" (arbitration) — **9** defs touch the `i*` slots
  (`arbitration.vagent:136–355`); "4 defs × 8-slot scans" (mind) — **5** defs scan the `b*` slots
  (`mind.vagent:80–249`).

**Fix:** In P4's appendix deliverable, cite each canonical list by its C++ oracle
(`token.cpp:isReservedWord`, `checker.cpp:isStdMetaReservedName`, `decls.cpp:kVerbs`,
`vortex_vm.hpp:OpcodeKind` (68 ops, `:28–143`), `r1_ast.hpp:kR1AstKinds` (91),
`vortex_core.hpp:SystemDimensions` (21), `parser.cpp:60–99` precedence) and generate the `.vagent`
tables from them — the plan's own hand counts are already off, which is the argument for
generated-oracle canonicalization.

### 2. (§4 Track B, line 178) `byte_at` yields a UTF-8 *byte*, not a "char code"

`ByteAt` returns `static_cast<unsigned char>(s[eff-1])` (`vortex_vm.cpp:1999–2000`) — a byte value
0–255. All current char sets are ASCII so range tests are correct, but the plan's "yields a char
code" phrasing will mislead the first non-ASCII set (e.g. Unicode whitespace → lead bytes
`0xC2`–`0xF4`). Note the byte semantics in the canonical appendix.

### 3. (§5, lines 216–256; §8 P2, line 327) `match` default-arm semantics are unspecified per site, and "no behaviour change intended" contradicts the deliberate bug fixes

Converting `opcode_kind`'s `else 0` (=`#ADD` collision, `emitter.vagent:76`) to `match` *without* a
wildcard arm turns a wrong-answer into goal `#Fail` (`compiler.cpp:3415–3417` — exhausted chain
falls to `cells_->fail`). That is the right fix, but it is a behaviour change, as are the
stale-vocab and `?`=8 fixes P2 bundles under "no behaviour change intended" (`plan:327`). State per
site whether a `_ =>`/default arm preserves the old fallback or the fix intention­ally fails; reword
the P2 gate to "no *accidental* behaviour change; listed bug fixes are deliberate".

### 4. (§7, lines 313–315) Import-hygiene pass is applied inconsistently

The plan trims cargo-culted `import std:goal (…)` in lexer/parser (`lexer.vagent:4`,
`parser.vagent:5` — lexer imports 7 names, uses 4 (`any`/`many`/`tab`/`upto`); parser uses only
`tab`/`many` of 7) but misses the same class elsewhere: `import std:compiler:ast` in
`parser`/`checker`/ `emitter`/`decls`/`fragment`/`expand` and `import std:compiler:emitter` in
`fragment.vagent:5` gate capabilities that *cannot* be exercised until 5.2 (member defs are
unreachable cross-module — `checker.cpp`/`lineage` pinned by the cited test). State the trimming
criterion (used-symbols-only vs module-dependency documentation) and apply it uniformly, or say why
`std:compiler:*` imports are kept deliberately.

### 5. (§8 P5, line 330; §5, lines 239–248) P5 keeps an optional `Map<Int,…>` slot-table conversion that §5's own analysis argues against — and its feasibility is unprobed

§5 concludes the `i*`/`b*`/`s*` slots are "semantically still a fixed-domain table" whose honest
target is rank-based stores (`plan:246–248`, citing
`vagent-harmonization-and-missing-features-implementation-plan.md:1576–1580`) and says "do not
half-convert these to `Map`". P5 then keeps the conversion as an optional phase gated only on "`Map`
mutation in member defs" — a probe that does not test the actual hard part: `i*` slots have 11
fields and `b*` slots 6 (`arbitration.vagent:16–62`, `mind.vagent:12–66`), so `Map<Int,…>` needs
record-valued entries with field writes through `Opt<V>` reads — unprobed and possibly inexpressible
(`m[k]` yields `Opt<V>`, `checker.cpp:2516–2519`; field assignment targets are `Identifier`/`Index`
only, `compiler.cpp:1041–1045` — `m[k].field := v` is not a legal place). Recommend deleting P5 or
narrowing it to genuinely single-field cases, and resolving the §5-vs-P5 tension in the text rather
than in open decision 4.

### 6. (§3–§4) Mechanical-sympathy accounting is asserted, not priced — and `if`/`else` itself mints a `Choice`

The plan's Track B rationale ("spins the full scan machine for a 1-char test", `plan:160–161`) is
asserted without comparing against the replacement's own cost. Every `if`/`else` mints `ChoiceDepth`
\+ `Choice` + `#Cut` (`compiler.cpp:3250–3271`), so the plan's nested-if `is_digit` example costs
*two* choice points plus `byte_at`'s `Max`/`Add`/`ByteAt` (`compiler.cpp:4157–4171`) — plausibly no
cheaper than the `?`-scan's `ScanPush`/`ChoiceDepth`/`Choice`/ `ScanPop`×2/`#Cut`
(`compiler.cpp:3025–3053`) it replaces, though it does avoid the `ScanPush` cursor cell and the
O(set-size) `charset.find` (`vortex_vm.cpp:1505`). `&`-conjoining the range tests before one `if`
restores the win. The plan should include a per-idiom op/choice-point table (it prices nothing
today) and state plainly that perf is unverifiable until 5.2 — which §1 implies but never says
outright.

### 7. (§3 WS1.1, line 110; §4 Track A, lines 165–174) `in_class`/`scan_class` helper signatures are sketched but the `?`-scan argument contract is uncited

`any(set)`/`many(set)` take the charset as a runtime `Str` operand (`compiler.cpp:4241–4262`;
`ScanAny` reads `inputs[0]` as the charset, `vortex_vm.cpp:1478–1480`), so `in_class(c, set)` and
`scan_class(src, set)` parameterized helpers are mechanically sound — worth one citation so the P1
implementer doesn't hand-specialize per class. Also note `scan_class`'s
`src ? (tab(many(SET)) | "")` shape always succeeds (the `| ""` arm), i.e. it is a *total* scanner
returning possibly-empty `Str`, distinct from the failure-propagating `in_class` predicate — the
plan should state that contract difference explicitly since both collapse onto "the only `?`-scan".

### 8. (§3 WS1.2, lines 117–122) The whitespace-skip divergence fix doesn't pick the better algorithm

Two algorithms exist: `parser.skip_whitespace` scans the whole run in one `?`
(`parser.vagent:45–51`) while `lexer.skip_whitespace_and_comments` recurses per character with a
`str_slice` per step (`lexer.vagent:176–195`) — O(n) recursion depth on whitespace/comment runs if
it ever executes, plus `#` comment handling the parser lacks. "Establish one canonical … where a
difference is intentional say so" should name the winner (the single-scan shape, extended with
comment handling) rather than leaving it to the implementer.

### 9. (§5, lines 241–243; cross-cutting §7) Two small source-comment bugs the survey missed

`arbitration.vagent:15` comments "tracked up to 8 concurrent intentions" but only `i1`–`i4` exist
(and `is_plan_tried` masks only plans 1–8, `arbitration.vagent:85–95`); `mind.vagent:11` says "8
structured relational fact slots" and indeed has `b1`–`b8` — consistent, but the arbitration comment
is wrong and belongs in §7's correctness list alongside the stale vocab.

## VERDICT: NOT CONVERGED
