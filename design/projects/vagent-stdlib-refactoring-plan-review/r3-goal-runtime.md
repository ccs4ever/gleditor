# Round 3 verification: Vortex `std:goal` runtime & goal/backtracking lowering (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root (`metacircular-compiler` worktree).
Tally: 0 BLOCKING, 0 MAJOR (2 resolved, each with MINOR residuals), 5 MINOR
(3 resolved, 1 partial, 1 unresolved-carryover) + 3 new MINOR nits.

Lane scope: re-verify my Round-2 MAJOR-1 (§2 goal/BDI placement & lowering
matrix) and MAJOR-2 (§6b WS4b done-condition) plus my five MINORs against the
revised plan; every load-bearing `file:line` cite re-checked against source.

## Status of Round-2 findings

### MAJOR-1 — §2 "Goal decls" placement/lowering matrix + phantom forms: **RESOLVED** (MINOR residual)

The old single bullet is replaced by a "Goal/BDI decls — placement & lowering
matrix" (`vagent-stdlib-refactoring-plan.md:102–121`). Verified against source:

- `predicate`/`question`/`event`/`record` top-level-only — correct
  (`parser.cpp:896` fires `unexpected member declaration` before the
  event/record `897` and predicate/question `910` branches).
- `goal … achieve|perform|maintain` admitted **both** top-level and as an
  agent/behavior member — correct (`parser.cpp:853–856` rejects only
  `Context::Skill`/`Context::Capacity`).
- `succeed when`/`drop when` cannot carry `believes`; only `holds` clauses get
  the belief peel, so the doc's `succeed when believes …` example does not
  lower — correct (`decls.cpp:1699–1730` marshals `Believes` conjuncts only
  under `GoalClause::Kind::Holds`; drop/succeed go straight to `emitHead` at
  `1851–1864` where `ExprKind::Believes` hits the default refuse).
- `on +fact`/`on -fact`/`on Event` member-only — correct (`parser.cpp:839`);
  `where guard` canonical vs deprecated `[guard]` confirmed
  (`parser.cpp:637–649`; live files do use brackets —
  `compiler.vagent:62,77`, `coordinator.vagent:56,63,72,78`).
- Phantom belief names `believes`/`findall`/`for believes`/scalar `believes`
  checker-admitted, compiler-refused — correct (`checker.cpp:2956–2984` admits;
  `compiler.cpp:2218–2224` refuses `ForBelieves` outright and `FindAll`/
  `Believes` via the default). `holds believes` existential, `from self`-only,
  maintain-clause-only, no readback — correct (`decls.cpp:1735–1747` refuses
  non-self scope; `executor.cpp:3208–3223` is a bool monitor solve).
- Bonus now recorded: host verbs lower only via `emitSpine` on clause/lifecycle
  bodies, never `DeclKind::Method` (`decls.cpp:1869–1904` routes straight to
  `emitDeclHead`), and the member-def `()`/`true` stub suppresses
  `image.stubbed` via `bodyHasHostVerb` (`decls.cpp:243`) — verified.
- `pos` arity asymmetry moved to Appendix A (`:544–545`: checker 0-arity
  `checker.cpp:1123` vs compiler 0-or-1 `compiler.cpp:4264–4277`) — recorded.

**Residual (MINOR):** `plan … for Goal` is still described only as "an
agent/behavior member" (`:109`) — its *top-level* admission
(`parser.cpp:853–856` treats `goal`/`plan` identically) and the skill/capacity
carve-out remain unstated. Incomplete rather than false (member placement is
legal and is what §6b needs), and immaterial in scope — no stdlib `.vagent`
file declares `goal`/`plan`/`skill`/`capacity` today (verified: zero matches
across `stdlib/*.vagent`). The exhaustive non-BDI decl matrix I originally
sketched (capacity/agent/behavior/skill top-level; `def`/`answer`/`believe`/
`uses`/`install`/`var` member-only — `parser.cpp:839–895`) is absent, but the
disposition (M-F) narrowed the required fix to goal/BDI facts, which are now
present and correct.

### MAJOR-2 — §6b WS4b done-condition: **RESOLVED** (MINOR residuals)

§6b (`:356–404`) is now an honest Phase-5 spec, and the §8 deferred row
(`:465`) and §9 items 6–7 (`:490–497`) were updated to match. Verified:

- **Per-def fate table** (`:363–368`) — `can_trigger_plan` correctly classed
  non-belief-layer (pure `==`, `mind.vagent:273–276`);
  `match_belief`/`match_pattern_triple` correctly classed for deletion by
  `?var`/`_` patterns, not conversion; `evaluate_maintain_condition`/
  `should_trigger_restoration` correctly classed as the maintain-`holds`
  machinery (`executor.cpp:3141–3249`) → repair/delete + the `== false` fix;
  `holds_fact`/`query_pattern`/`query_belief_object` correctly classed as
  needing a query lowering that doesn't exist.
- **Landed vs phantom lists** (`:372–379`) — `await <predicate>` belief form
  verified (`executor.cpp:1603–1632`); phantom list now includes `forget ?var`;
  `holds` maintain-clause-only / `on ±fact` reacts-not-queries /
  `holds believes` existential+`from self`+no-readback all stated.
- **Placement requirement** — "`predicate`/`question`/`event`/`record` are
  top-level-only — conversion must relocate them out of the agent" (`:380–381`).
- **Doc-vs-landed divergences** (`:383–387`) — all six recorded (`revise` three
  semantics; `untell`=exact-term `forget`; `d.source` one `{peer,turn}` record;
  `believe` never dedups; `?var` scalar-leaf-only captures; intentions ride
  `d.vars`).
- **§7.2 fork + decision rule** (`:389–395`) — cheaper `[Belief]` list +
  `Opt`-defs + `on QueryBelief` event-reply vs clause bank; rule prefers the
  former for read-only queries, reserves the latter for write/mutate once 5.2 +
  agent-cell binding land.
- **Member-def host-verb residual** (`:397–401`) — silent `()`/`true` stub +
  suppressed `image.stubbed` + missing agent-cell binding
  (`meta.cpp:1078–1081` "believe: no agent cell bound" verified); §9 item 7
  correctly routes it to its own `P<k>` in the metacircular plan, not this
  register.
- **Phase-5 gating** — "after 5.2 dispatch + agent-cell binding — the gap is
  integration, not substrate" (`:403–404`); §8 row blocks on "5.2 dispatch +
  agent-cell binding + member-def host-verb fix (not substrate)" (`:465`).

**Residuals (MINOR):**

- `assert_fact`/`retract_fact` (`mind.vagent:80,156` — the two *write* defs over
  the hand-rolled `b1_active`…`b8_source` slots, verified) are absent from the
  fate table — the two candidates needing the most restructuring (their verbs
  cannot live in member `def`s at all) are the ones not tabulated. Their fate
  is only implicit via the decision rule's "clause bank for write/mutate".
- Markdown break at `:393–395`: the decision rule's tail reads "once 5.2", then
  a blank line, then a bogus bullet "- agent-cell binding land." — the sentence
  "once 5.2 + agent-cell binding land" is split. Cosmetic but real; fix the
  wrap.

### MINOR-1 — converse of the `std:goal` capability gate: **NOT RESOLVED** (carry-over, low materiality)

§2 (`:97–99`) and §7 (`:438–441`) still state only that `subject`/`pos`/`scan`
are real `std:goal` exports and the scan operands are compiler builtins — the
converse is still missing: `buildGoalModule` exports ~30 routines
(`to`/`from`/`seq`/`repeat`/`write`/`writeSeq`/`limit*`/`cmp`/`alt`/`halt`/
`fail`/`sentinel`/`succeed`/`every`/`bang`/`if`/`while`/`until`,
`vortex_stdlib.cpp:5008–5725`) of which only `subject`/`pos`/`scan` are
callable from `.vagent`; the rest have no `.vagent` spelling (checker goal gate
admits only the 11 scan names, `checker.cpp:1114–1124`; `moduleCall` covers only
`std:map`/`std:zigzag`/`std:hypertime`, `compiler.cpp:331–388`). No plan text
cites any of them as idioms — Appendix A's `std:goal/to` mention (`:536`) is an
accurate Vortex-side contrast — so the hazard is latent, not active. Still, the
"verified facts" bullet remains incomplete on exactly the point raised.

### MINOR-2 — `pos`/`subject` scan-frame builtins; `pos` arity asymmetry: **RESOLVED**

Arity asymmetry now in Appendix A semantic caveats (`:544–545`, cites
`checker.cpp:1123` vs `compiler.cpp:4264–4277` — verified the compiler accepts
0-or-1). Scan-frame status is implied by the operand listing (`:94–99`);
acceptable.

### MINOR-3 — §2 Bool-producer list: **RESOLVED** (nit)

`:51–54` no longer claims `predicate` decls or goal succeed/drop-when clauses
produce `Bool` values; the list now reads `if … then true else false`,
`def … : Bool` return, `match` arm body, Tier-2 `and`/`or`/`bool_not`, or goal
succeed/fail materialized through `if` — all accurate, and the `and`/`or`/
`bool_not`/`match` additions I asked for are present. Residual nit: `== true`
compositions and host `#`-op `Bool` results (e.g. `is_ancestor_of`-style) are
still unlisted; the list reads exhaustive but omits them.

### MINOR-4 — host-verb nesting limitation: **PARTIAL**

"spine bodies only" (`:372`) plus the member-def trap (`:113–117`, `:397–401`)
are recorded, but the *within-a-spine* restriction is not: `hostVerbOf`
(`decls.cpp:415–433`, verified) recognizes verbs only as top-level clause-body
statements or `x := <verb>`/`let x := <verb>` hoists — a `believe` nested in
`if`/`while`/a block is not a host verb → scalar segment → `compileFragment`
refuse → *audited* stub (`image.stubbed` **is** recorded here since
`bodyHasHostVerb` is false, `decls.cpp:243`). A WS4b implementer writing
`if c then believe p(x)` inside a plan arm hits this unwarned.

### MINOR-5 — §7 import-trim precision: **RESOLVED**

The garbled parenthetical is gone; `pos` is now correctly described as a real
`std:goal` export (`:97`, `:439`, Appendix A `:535` — verified
`vortex_stdlib.cpp:5633–5687`); `move`/`match`/`any`/`many`/`tab`/`upto`/`find`
correctly classed as compiler-lowered scan builtins; and "the audit needs
exact per-file used-name sets" (`:437–438`) states the requirement with the
sets deferred to the P2 audit — consistent with the generated-not-hand-counted
philosophy. (For the record, my r2 sets still hold: lexer calls
`tab`/`many`/`upto`/`any`; parser calls `tab`/`many`/`any` —
`lexer.vagent`/`parser.vagent` import lists confirmed at their line 4.)

## New findings this round (all MINOR-tier)

- **N1 (formatting):** §6b `:393–395` markdown break — "once 5.2" dangles and
  "- agent-cell binding land." renders as a bogus bullet. Fix the wrap.
- **N2 (completeness):** `assert_fact`/`retract_fact` missing from the §6b
  fate table (folded into MAJOR-2 residual above).
- **N3 (precision):** `plan` top-level admission + skill/capacity carve-out
  unstated (folded into MAJOR-1 residual above).

## Verified — no defect (for the record)

- Appendix A exists as a real section (`:524–546`) and is generated-from-oracles
  scoped; the belief-names oracle row (`:537`) correctly pairs
  `checker.cpp:2956–2984` vs `compiler.cpp:2218–2224`. No dangling `§3.4`
  references remain — all point to Appendix A.
- §2 `?`-bullet operand facts re-verified: admitted set
  (`checker.cpp:1114–1123`) vs lowered set (`compiler.cpp:313–315,4230–4285`)
  with `bal`/`tab_end` phantom — correct.
- `OpcodeKind` 68-count, `kR1AstKinds` 91-tag, `isReservedWord` 69-word oracles
  in Appendix A (`:533–534`) consistent with the disposition's corrections.
- `compiler.cpp:3193–3201` goal-native `def` compilation claim (§6a `:336`)
  unchanged and still accurate per r2 verification.

VERDICT: CONVERGED
