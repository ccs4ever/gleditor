# Round 1 critique: Vortex & Spool-Mesh Expert (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root. Tally: 1 BLOCKING, 2 MAJOR, 8 MINOR.

Scope note: this review covers the VortexCore/VM/bytecode/trail/backtracking, handle-relocation, and
MeshActorRuntime lanes — i.e. whether the plan's `?`-scan, `byte_at`, `match`, `Map`, and goal-form
claims survive contact with `vortex_vm.cpp`, `vortex_stdlib.cpp`, `compiler.cpp`, `checker.cpp`, and
`mesh_actor.cpp`.

## BLOCKING

### 1. (§4 Track B, lines 176–192; §2 lines 53–54; §8 P1 line 326) `byte_at` unwrap idiom cannot compile — it rests on a documented decision-blocked inconsistency

**Problem:** Track B specifies `let code := byte_at(c, 0)?` + `code == none` + `Int` range compares
as the P1 foundation for "char-class membership moves off `?` entirely." The idiom is refused at
three independent layers, and the underlying `byte_at`/`str_to_int` type contract is already
recorded elsewhere in the repo as *decision-blocked* — the plan neither cites that record nor files
a numbered proposal, and §8 line 334 ("Nothing here changes C++") forecloses fixing it inside this
refactor's scope.

**Evidence:**

- The checker types `byte_at(Str, Int) → Opt<Int>`
  (`apps/common/xanadu/vagent/checker.cpp:1082-1083`) and the language spec documents `Opt<Int>`
  with "`none` out of range" (`design/vagent-agent-language.md:1974`; P12 spec
  `design/vagent-metacircular-compiler-implementation.md:703-710` — "returns `Opt::none` when
  `idx < 0 || idx >= s.size()`, zero sentinels").
- The compiler's preflight instead types it `Scalar::Int` / `Type{"Int"}`
  (`apps/common/xanadu/vagent/compiler.cpp:1490-1498`), and its emit bridges a 0-based source index
  onto the VM's 1-based op with clamp+`Add` (`compiler.cpp:4151-4170`).
- Postfix `?`/`!` unwrap preflight refuses any non-`Opt` operand:
  `value != Scalar::Opt && value != Scalar::Bottom → "unwrap requires an Opt operand"`
  (`compiler.cpp:1010-1020`). Since the compiler sees `Int`, `byte_at(c, 0)?` fails compilation
  outright — exactly the failure the harmonization plan already predicted.
- `code == none` cannot typecheck under *either* typing. Post-unwrap `code` is `Int`; `none` is
  `Opt<any>`; `compatible()`/`subtype()` (`checker.cpp:708-767`, `subtype` at 708-712 knows only
  Event inheritance) refuse `Int`↔`Opt` in both directions — and even `Opt<Int> == Opt<any>` is
  refused (`any` ≠ `Int`). `==` against `none` is not a usable Opt test at all; the surface is `??`,
  postfix `?`, `match … none/Some`, or `#OPT_IS_SOME`.
- The VM's `ByteAt` never produces `none`: out-of-range → `backtrack(cursor)` or `ExecutionResult`
  failure `"ByteAt index out of bounds"` (`apps/common/xanadu/vortex/vortex_vm.cpp:1989-1997`);
  success yields a raw `unsigned char` byte (`vortex_vm.cpp:1999-2000`).
- This three-way split is already documented as "**`byte_at`/`str_to_int` three-way type
  inconsistency** (discovered, decision-blocked)" with two candidate resolutions —
  `design/vagent-harmonization-and-missing-features-implementation-plan.md:1717-1728`. The refactor
  plan does not cite it.

So P1 (line 326, "WS2 Track B foundation") is gated on a P0 probe (line 325) that is *expected to
fail* per the existing record, and the plan supplies no fallback: Track C
(`str_contains`/`char_in_set`) is explicitly "not part of this refactor's committed scope" (lines
194-197).

**Fix:** Pick one and write it into the plan:

(a) **Resolve the contract first.** File a `P<k>` Proposal Register item adopting the harmonization
doc's option (a) — the spec'd intent — i.e. compiler `byte_at`/`str_to_int`
scalar→`Scalar::Opt`/`resultTypes_→Opt<Int>` **and** VM ops emit `noneCell` instead of fail. This is
C++ work, so it must be re-scoped explicitly (the §8 line 334 disclaimer needs amending) or Track B
slips to the same Phase-5 bucket as WS4b. (b) **Rewrite Track B typing-consistently, stdlib-only.**
`str_slice` is `Str` in *both* passes (`checker.cpp:1084-1085`; `compiler.cpp:1500-1509`), so
`match str_slice(c, 0, 1) with { "0" => true, …, _ => false }` or nested Str range compares
(`c1 >= "0"` … `c1 <= "9"`, ordered compares admit `Str`) compile today. Note the propagation
property: `StrSlice` OOB also backtracks/hard-fails (`vortex_vm.cpp:2019-2027`), so `is_digit("")`
fails the goal — *identical* to today's `?`-scan failure channel, unlike the
`if…then true else false` idiom (see MAJOR-1). Whichever semantics are chosen must be stated once,
deliberately. (c) **Descope Track B** to Track A + the WS1 `in_class`/`scan_class` collapse, and
promote Track C into committed scope as the real fix.

In all cases, fix the snippet: replace `code == none` with `??`/postfix `?`/ `match`-on-`none`
testing — `== none` is refused for every `Opt` typing.

## MAJOR

### 1. (§4 Track A, line 173) "Failure still propagates as goal-failure" misstates the `if` lowering

**Problem:** Track A's minimal idiom `if c ? any("0123456789") then true else false` does **not**
propagate goal-failure — the `if` catches it. `if` lowers to `Choice(cond → onTrue | onFalse)`
(`compiler.cpp:3249-3271`): condition failure backtracks into the else arm, so the def *yields Bool
`false`*. The plan's own §6a states this correctly ("the goal-failure *is* the false," lines
273-275), so §4 line 173 contradicts §6a and misstates VM semantics.

**Evidence:** `compiler.cpp:3249-3271` (Choice/else-arm lowering); `compiler.cpp:3025-3053` (`?`
failure path → `ScanPop` → `jump(fail)` → next outer choice, which here is the `if`'s own Choice).
The plan itself documents the *old* behavior accurately at lines 156-159 ("the whole `def` fails
rather than yielding `false`") — so Track A silently changes observable semantics: def-fail →
`false`-return. Callers compensating with `== true` (`lexer.vagent`, cited at plan line 158) still
net out the same (`false == true` fails the `Eq` → goal fails), but `== false`, `!= true`, and bare
`let d := is_x(c)` sites flip meaning and are unaudited. Whether "pure classifier returning false"
or "goal predicate failing" is intended must be decided once — §6a argues the former, §4 line 173
asserts the latter.

**Fix:** Correct line 173 to state the idiom yields `false` (a pure `Bool` classifier — consistent
with WS4a/§6a), and add a call-site audit item for `== true`/`== false`/`let`-bound uses before P3
rollout. If goal-failure semantics are wanted for specific defs, the propagating `Bool` form is
`(c ? any(S)) & true` — **parens required**: spec §8.4 (`s ? e1 & e2` parses as `s ? (e1 & e2)`;
`design/vagent-agent-language.md:1390`) and `parser.cpp:65-80` (`?` precedence 2 vs `&` precedence
4\) put a bare `& true` *inside* the scan's right operand, where `true` is not a scan builtin and the
emit falls through to `jump(cells_->fail)` (`compiler.cpp:4288`).

### 2. (§5 `Map` candidates, lines 233-237; §9.3) Map-table conversion is unpriced and defaults to per-call rebuild

**Problem:** §5 commits "name→value tables to `Map`" and §9.3 leaves match-vs-`Map` as an open
decision, but neither prices the per-call cost nor specifies where the table lives. A `Map` literal
inside a def body emits `#MAP_CREATE` + N×`#MAP_SET` host ops *per invocation*
(`compiler.cpp:4393-4424`): `operator_precedence` (14 entries) → ~15 host calls per lookup vs ~14
cheap `Str` compares today; `opcode_kind`/`opcode_name` (~57-67 entries) → ~58-134 host ops per
call. `match` on the same data is a deterministic `Eq`/`Branch` chain — zero host ops, zero
allocation (`compiler.cpp:1263-1267`). Unless tables are hoisted to agent `var`s (whose `Map`
literal init + aliasing behaviour is itself unproven — it would need a P0 probe), the natural
reading of the plan pessimizes every lookup the moment 5.2 makes these defs live.

**Evidence:** `compiler.cpp:4393-4424` (`emitMapLiteral`: one `#MAP_CREATE` + one `#MAP_SET` per
pair, plus per-child temps); `compiler.cpp:1263-1267` (match = Eq/Branch, "no Choice or Fail is
minted"); plan lines 233-237, 349-350.

**Fix:** Price both forms (host ops / arena cells per call) and state a placement rule, e.g.:
"literal dispatch with a bounded arm count and no mutation → `match`; a table must be an agent `var`
`Map` (built once), never a def-local literal; `Map` is justified only where
`m[k]`/`m[k]:=v`/`for (k,v)`/ mutation is actually used." For `operator_precedence` specifically,
`match` (or the corrected if-chain) beats `Map` on cost — the `?`=8 fix does not require `Map` at
all. Keep `Map` only for the P5 slot tables, which are already deferred (line 330).

## MINOR

### 1. (§3 line 119, §5 line 227, §6 line 296) `is_keyword` has 30 disjuncts, not 25

**Problem:** The plan repeatedly says "25 `|`-disjuncts" / "25-way" / "25 choice points."

**Evidence:** `apps/common/xanadu/vagent/stdlib/lexer.vagent:53-63` contains 30 `w == "…"`
comparisons joined by 29 `|` operators (10+5+5+5+5 across five lines). Each `|` mints one
`OpcodeKind::Choice` + arena mark (`compiler.cpp:2998-3023`; `vortex_vm.cpp:310-340`), so the
transient cost is ~29 choice points, bounded by the `if`'s `cut(depth)` on success and
backtrack-release on failure — the direction (use `match`) is right, the number is wrong.

**Fix:** Say "30 disjuncts / ~29 choice points" (or just "O(n) choice points").

### 2. (§7 line 307) `kR1AstKinds` has 91 tags, not 100; invented-tag list verified

**Problem:** "(100 canonical tags, `r1_ast.hpp:13–115`)" — the array holds 91 entries.

**Evidence:** `awk` count over `kR1AstKinds` in `apps/common/xanadu/vagent/r1_ast.hpp:13-115` → 91.
The stale-vocab claim itself is verified: `ast.vagent` uses `lit.cell`, `lit.record`, `dot`, `scan`,
`decl.method`, `decl.param` (`ast.vagent:4-117` — none are in `kR1AstKinds`), and
`decls.vagent:27,40` uses `decl.method`/`decl.behavior_use` vs the real
`decl.fn`/`decl.behavioruse`.

**Fix:** Correct the count; the fix-list itself stands.

### 3. (§7 line 309) `is_meta_reserved` real set is 52 verbs, not 22

**Problem:** "missing 6 of the 22 real `std:meta` reserved names" — the live reserved set is larger.

**Evidence:** `kVerbs` in `apps/common/xanadu/vagent/decls.cpp:330-382` lists 52 names;
`checker.vagent:19-34` lists 16. (If "22" refers to a different documented subset, cite it; against
`kVerbs` the gap is ~36.)

**Fix:** Restate against `kVerbs` or cite the intended subset.

### 4. (§2 line 64, §7 lines 313-315) `bal`/`tab_end` are checker-declared but unlowerable; parser.vagent hides a 4th `?`-scan

**Problem:** §2 lists `bal tab_end` among the scan builtins, and §7's cargo-cult point covers unused
imports — but `bal`/`tab_end` are worse than unused: they have **no compiler lowering at all**.

**Evidence:** The checker declares them (`checker.cpp:1117,1121`), but `isBuiltinCall` omits them
(`compiler.cpp:307-318`) and `emitBuiltinCall` has no case — a call falls through to
`jump(cells_->fail)` (`compiler.cpp:4288`). Also, `parser.vagent:48` (`skip_whitespace`) inlines
`rest ? (tab(many(…)) | "")` directly rather than calling `scan_whitespace` — a fourth copy of the
scanner shape the §3 duplication table (lines 96-101) missed.

**Fix:** Note `bal`/`tab_end` as "declared, unimplemented" when trimming the `import std:goal`
lists; add the `skip_whitespace` inline scan to the WS1 inventory.

### 5. (§5 lines 218-237) `match` conversions need a mandatory default arm

**Problem:** The plan never mentions that `match` on a `Str`/`Int` scrutinee is refused without an
unguarded wildcard or variable arm.

**Evidence:** `checker.cpp:2800-2803` — "Non-exhaustive match; missing wildcard or variable arm" for
any non-`Opt`/non-`Bool` target type. Every `is_keyword`/`opcode_kind`/`classify_*` conversion
therefore needs `_ => false` / `_ => 0` / `_ => "refuse"`; `opcode_kind`'s current
unknown→`0`=`#ADD` collision (§7 line 316-317) is only fixed if the default arm is chosen
deliberately (`_ => -1` or a refuse, not `0`).

**Fix:** Add "every `match` gets an explicit `_` arm; pick the default value as the bug fix, not
`0`/`"#ADD"`."

### 6. (§5 line 235) `m[op] ?? 0` needs parens discipline under `??` precedence

**Problem:** `??` is level 5 — *looser* than `>`/`<`/`==` at level 8 (`parser.cpp:72-80`; spec
§8.4). Any composition like `m[op] ?? 0 > 0` parses as `m[op] ?? (0 > 0)`.

**Evidence:** `parser.cpp:72-73` (`DoubleQuestion` → `Operator{5}`) vs `parser.cpp:74-80`
(comparisons → `Operator{8}`); `design/vagent-agent-language.md:1390-1403`.

**Fix:** Write `(m[op] ?? 0) > 0`, or keep `??` at expression top level inside the def body as the
plan's snippet does — just don't let it drift into comparisons unparenthesized.

### 7. (§2 line 53, §4 line 177) `byte_at` yields a byte, not a "char code"

**Problem:** Both the spec-table line and Track B call the result a "char code." It is a raw
`unsigned char` byte value (0-255).

**Evidence:** `vortex_vm.cpp:1999-2000` (`static_cast<unsigned char>`); scan `any`/`many` are
likewise byte-wise (`charset.find(subj[…])`, `vortex_vm.cpp:1421,1505`), so ASCII classes agree
under both idioms — but non-ASCII input tests only the first byte in *both* worlds (consistent,
worth one comment so nobody "fixes" it later).

**Fix:** Say "byte value"; add a one-line note that classes are byte-classes, matching the scan
charset semantics.

### 8. (§7 line 316) Live `OpcodeKind` enum has 67 entries, not 68

**Problem:** "57 entries vs the live 68-op enum" — the enum holds 67.

**Evidence:** `apps/common/xanadu/vortex/vortex_vm.hpp:28-143` — 7 arithmetic + 9 relational/logic +
6 structural + 6 control + 3 scope + 12 math/string + 9 vlog +
`Linked`/`Find`/`FieldSet`/`RunCall`/`RunResume` + 11 `Scan*` = 67. (`#OPT_*`/`#MAP_*`/`#FIND`-style
names are `#`-host-op labels, a separate namespace — the emitter's `"#ADD"` table is its own
vocabulary and needs regenerating from whatever canonical source is chosen regardless.)

**Fix:** Correct the count; keep the "regenerate or mark generated" remedy.

## Verified — no defect (for the record)

- **`any(set)`/`many(set)` parameterization preserves semantics.** Both ops read `inputs[0]` as the
  rendered `std::string` charset (`vortex_vm.cpp:1392-1394,1478-1480`) and test
  `charset.find(byte)`; a `Str` literal and a `Str` parameter produce the identical string. Empty
  set → `count==0`/miss → `failOp` → `| ""` arm, unchanged. The checker's `{Str}→Int` gate
  (`checker.cpp:1118-1120`) accepts a `set: Str` parameter.
- **`match` mints no choice points** — Eq/Branch chain only (`compiler.cpp:1263-1267`); guards must
  be explicit comparisons (`compiler.cpp:1294-1297`); arms need a common result type
  (`compiler.cpp:1311-1313`). **`Map` get is typing-consistent**: `m[k]` → `Opt`
  (`compiler.cpp:1930-1958`), `#MAP_GET` miss → `noneCell` payload via the `#OPT_*` identity ops
  (`vortex_stdlib.cpp:3358-3381`; `vortex_core.cpp:363-371`), so `m[k] ?? d` is safe — subject to
  the `Opt<scalar>` relocation caveat already recorded in the harmonization plan (marks cannot heal
  sentinel identity; `noneCell` is per-arena).
- **Scan failure channel is uniform**: `?`-scan, `byte_at`, and `str_slice` OOB all terminate in
  `backtrack`/goal-failure (`vortex_vm.cpp:1989-1997, 2019-2027`; scan ops `setCursorOpcode(failOp)`
  → `ScanPop` → `jump(fail)`, `compiler.cpp:4230-4286`). Choice/cursor cleanup is balanced
  (`ScanPush`/`ChoiceDepth`/`Choice`/`ScanPop`/`#Cut`, `compiler.cpp:3025-3053`) — no leak under
  normal completion.
- **Choice-point growth is bounded, not unbounded**: each `|`/`?`/`if`/`while` mints `Choice`+arena
  mark (`vortex_vm.cpp:310-340`), but `if`/`while` cut to a `ChoiceDepth` barrier each iteration/arm
  (`compiler.cpp:3249-3298`), so `is_keyword`'s ~29 points are transient O(n), released on success
  or consumed one-per-backtrack on failure. `match`/`Map`/range-`if` reduce reliance on this
  machinery — aligned with `MeshActorRuntime::checkpointView`, which requires
  `choiceDepth()==0 && outstandingMarks()==0` (`mesh_actor.cpp:986-990`). Any refactor that leaves
  scan cursors or marks alive across a turn boundary would violate quiescence; none of the proposed
  idioms do so on the success path, but the P0 probes should include a post-definition
  `choiceDepth`/`outstandingMarks` assertion to prove it.
- **Goal decl forms exist but are correctly deferred**: `predicate`/`goal`/
  `plan`/`believe`/`holds believes` have grammar and AST support (`r1_ast.hpp` decl tags;
  `parser.cpp` decl/expression forms); §6b (lines 277-287) honestly defers WS4b to the Phase-5
  rank-based belief substrate and does not claim these execute today. No over-promise found.
- **`?` precedence bug claim verified**: `parser.vagent:105` gives `?`=8 (tightest on its compressed
  scale) vs spec §8.4 level 2, below `|` (`design/vagent-agent-language.md:1390-1403`; real parser
  `parser.cpp:65-67` → `Operator{2}`). The table is also missing `??`/`or`/
  `and`/`..`/`to`/`by`/`++` — a third stale copy, as claimed.

VERDICT: NOT CONVERGED
