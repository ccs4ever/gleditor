# Round 2 disposition — stdlib refactoring plan

Twelve critics reported: the seven standard personas plus a five-agent goal-directed-programming
team (`r2-goal.md` single expert + `r2-goal-icon` / `-unification` / `-boundary` / `-runtime`
specialists). **vortex: CONVERGED.** All others: NOT CONVERGED. Aggregate **0 BLOCKING, ~17 MAJOR,
~50 MINOR** — heavily convergent; essentially nine MAJOR themes plus mechanical MINORs.

Every BLOCKING/MAJOR below was verified against `file:line` before ruling. MINORs are dispositioned
in groups; none independently blocks convergence.

## MAJOR findings — all ACCEPTED

### M-A. Invented `decl.module`/`decl.import`/`stmt.*`/`decl.unknown` tags (§5)

Reported by harmonization, architect, zigzag, ergo, writer, codebase (×6). **Verified:** neither
`decl.module` nor `decl.import` is in `kR1AstKinds` (91 tags, `r1_ast.hpp:13–115`); `DeclKind` has
no Module/Import — module/import are program-level constructs marshalled as bare `"import"` cells
(`parser.cpp:330–333`). There is no `stmt.*` or `decl.unknown` vocabulary either. **Fix:** rewrite
the `classify_statement_kind`/`classify_decl_kind` row — these classifiers emit an *invented*
`stmt.*`/`decl.*` vocabulary and must be redesigned against the real `kR1AstKinds` structural tags
(or retired to `// reserved`), not "completed." `_ => "…unknown"` wildcards are removed.

### M-B. `OpcodeKind` is 68, not 67 (§7, P-R5)

Reported by codebase, ergo. **Verified:** `vortex_vm.hpp:28–143` has 68 enumerators — 57 non-scan
(ordinals 0–56) + 11 `Scan*` (57–67); `kLastOpcodeKind=ScanSubject`=67 is the last *ordinal*, not
the count. The R1 disposition's "67 not 68" ruling was itself the error. **Fix:** 68 everywhere.

### M-C. Contingent Track-B sketch binds whole `Opt`, not payload (§4)

Reported by zigzag (+ harmonization lineage). **Verified:**
`match byte_at(c,0) with { none => false, ?code => … }` binds the whole `Opt<Int>` to `?code`; the
payload pattern is `Some(?code)`. Still contingent on `U-1`. **Fix:** correct sketch + restate the
`U-1` gate.

### M-D. Phantom `§3.4` — referenced 5×, never created

Reported by writer (+ others). **Verified:** "§3.4" appears at lines 39, 161, 170, 380, 405 but §3
has no `3.4` heading (its "Plan" items are a flat 1–4 list). **Fix:** create a real
`## Appendix A — Canonical vocabulary contract` section (the generated-from-oracles deliverable) and
repoint all `§3.4` references to it. This also gives the goal team's semantic caveats a home.

### M-E. §6b belief-layer spec under-specified (goal team, ×4 reports)

Reported by unification (3 MAJOR), goal (part of 4), runtime (part of 2), boundary. **Verified
against `meta.cpp`/`executor.cpp`/`decls.cpp`/`checker.cpp`:**

- The 8-name candidate list conflates fates. `can_trigger_plan` is pure `==`
  (`mind.vagent:273–276`), not belief-layer; `match_belief`/`match_pattern_triple` are hand-rolled
  unification *deleted* by `?var`/`_` patterns;
  `evaluate_maintain_condition`/`should_trigger_restoration` *are* the maintain-`holds` machinery
  (`executor.cpp:3141–3249`) — deletions, not conversions. → **per-def fate table required.**
- `holds` is a maintain-goal clause only (`checker.cpp:3513–3527`); `succeed when`/`drop when`
  cannot carry `believes`; `on ±fact` reacts to changes, doesn't answer queries; `holds believes` is
  existential with no readback and `from self`-only. `believes`/`findall`/`for believes`/scalar
  `believes` are **phantom names** — checker-admitted, compiler-refused (`compiler.cpp:2218–2224`),
  same class as `bal`/`tab_end`.
- `believe`/`revise`/`forget`/`adopt`/`await`/`achieve`/`tell`/`untell` are host verbs lowered only
  via `emitSpine` on *clause* bodies (`decls.cpp:1466–1467,2056–2057`); `DeclKind::Method` member
  defs never get a spine (`decls.cpp:1869–1904`), so a `believe` inside a member `def` emits a
  `()`/`true` stub **and suppresses `image.stubbed`** via `bodyHasHostVerb` (`decls.cpp:243`) — a
  silent no-op. **Latent compiler bug** → recorded as a residual + flagged for its own fix.
- "Substrate already exists" overclaims: six doc-vs-landed divergences (`revise` has three
  semantics; `untell`=exact-term `forget` not source-removal; `d.source` is one `{peer,turn}`
  record; `believe` never dedups; `forget ?var` marshal-refused; `?var` captures scalar-leaf only).
- `predicate`/`question`/`event`/`record` are **top-level-only** (`parser.cpp:896`) — a mind.vagent
  conversion must relocate predicates out of the agent (unstated). `goal`/`plan` are admitted both
  top-level AND as agent/behavior members (`parser.cpp:853–856`). `on` handlers are member-only.
- **Unexamined cheaper fork:** harmonization §7.2's `mind.vagent` case study prescribes `[Belief]`
  list + `Opt`-defs + `on QueryBelief` event-reply — features that lower *today* — vs §6b's
  clause-bank gated on 5.2 + unbuilt query lowering. §6b must cite it and state a decision rule.
- Omitted forms: `tell`/`untell`, `await <predicate>` (executor-tested, `executor.cpp:1603–1632`),
  `key` params, `?var` captures (`on +fact(?x)`/`holds believes p(?x)` are the landed idioms;
  `findall`/`for believes`/`forget ?var` are blocked).

**Fix:** rewrite §6b as an honest Phase-5 spec — per-def fate table, phantom-name list, placement
matrix, doc-vs-landed divergence list, the §7.2 fork decision rule, and the member-def host-verb
residual.

### M-F. §2 "Goal decls" placement/lowering facts wrong (runtime MAJOR-1)

**Verified** (see M-E placement cites). **Fix:** rewrite the bullet as a placement/lowering matrix —
`goal`/`plan` top-level+member; `predicate`/ `question`/`event`/`record` top-level-only; `on`
member-only; `succeed when`/`drop when` cannot carry `believes`; `for believes`/`findall`/ scalar
`believes` phantom.

### M-G. Bool-vs-goal-native boundary undrawn (§6a, goal MAJOR-4)

**Verified:** a goal-native `def` (body = the goal expr, succeeding/failing) compiles today
(`compiler.cpp:3193–3201`); `predicate` is bodiless/top-level. **Fix:** state the criterion —
`def:Bool` iff a Bool *value* is consumed or C++-`bool`-oracle parity is required; goal-native `def`
iff only success/failure is consumed. Keep value-consumed classifiers `def:Bool`; convert
condition-only ones where the Bool is a materialization artifact.

### M-H. `== false` is a goal-trap; two live broken defs (boundary MAJOR-1)

**Verified:** comparisons yield the right operand's value on success, fail on mismatch
(`compiler.cpp:3156–3160`); `X == false` can never produce `true`. `should_trigger_restoration`
(`mind.vagent:286–288`) is doubly inverted; `arbitrate_scored_candidate` (`arbitration.vagent:122`)
has a dead then-block (`is_plan_tried(…) == false` poisons `&`→`false`, outer `== true` always fails
→ def unconditionally returns `false`). Both are in P-R6 scope, checker-clean, so gates won't catch
them. **Fix:** add explicit `== false`/`!= true` repair to P-R6 + extend the audit to producer-side
(see M-I).

### M-I. P3 audit covers callers only; "total Bool" contract unwritten (boundary MAJOR-2)

**Verified:** the fail→`false` delta is identical only in *goal positions*
(`if`/`while`/`&`/`|`/`not`/guards) and flips in *value positions*
(`let`/arg/`return`/match-scrutinee/`emit`/`and`/`or`/contracts); producer-side `== false`/`!= true`
inside def bodies is missed. **Fix:** extend the audit to both caller and producer positions and
write the post-conversion "total Bool" contract.

## MINOR findings — dispositioned in groups

- **Mechanical/formatting (ACCEPTED, fixed):** malformed GFM cells (line 258 truncated `"&&"`, line
  264 `is_keyword` `|` split); Proposal Register header `P-R1…P-R7`→`P-R1…P-R8` + scope note;
  `is_meta_reserved` 15-of-24→13-of-24+2; "seven copies"→6 named + 1 inline (`parser.vagent:48`);
  `pos` is a real `std:goal` export; §6a Bool-producer list overstatement (add `and`/`or`/
  `bool_not`/`match`); `decls` range misses `:60–96`; `match` arm separators are `;`/newline not
  `,`; §8 closing broken sentence; `evaluate_precondition` "call directly" despite zero callers; §3
  caller-column slips; `P-R<k>` vs `P<k>` convention.
- **Factual corrections (ACCEPTED, fixed):** `OpcodeKind`=68 (M-B); `is_binary_operator` is derived
  not literal-dispatch; `operator_precedence` `0`-sentinel could be `Opt<Int>` under P32; `pos`
  1-arg lowering is checker-unreachable dead code.
- **Semantic caveats recorded in Appendix A (ACCEPTED):** `find`/`upto` are first-result-only,
  **not** Icon's resumable generators (`ScanFind`/`ScanUpto` emit a single result, no re-choice
  opcode vs `std:goal/to`'s `#GOAL_TO_RECHOICE`); `is_keyword` arms must come from the **69-word
  `isReservedWord` oracle** (`token.cpp:9–79`), not the stale 30; `in_class` pure-goal
  `c ? any(set) & true | false` alternative + `&pos`=1 precondition + linear `Str`-charset cost;
  `scan_class` `| ""` total-vs-failing variant.
- **Deferred with reason (not blocking):** `std:chars`/`std:scan` module design (needs 5.2 +
  Appendix A first); Map agent-variable hoisting probe (P0 extension); `should_trigger_restoration`
  `== false`→`not`/`bool_not` choice (folded into M-H repair); parser/lexer scanning defs as future
  generators (post-5.2 end-state, noted).

## What did NOT change

The Round-1 architecture stands and was affirmed by every critic: `match` over `Map` for literal
dispatch; `in_class`-on-`?` as the char-class mechanism (`?` stays per owner ruling);
Track-B/`byte_at` removed pending `U-1`; belief substrate exists (`meta.cpp`) with the gap being 5.2
dispatch not substrate; dead scaffold defs are `// reserved` spec not deletion; pure classifiers
stay `def:Bool`. The goal team sharpened *how far* goal-conversion goes (M-G) and *what* §6b must
honestly specify (M-E) — it did not overturn the phasing.

**Next:** plan revised; Round 3 (focused convergence check) follows.
