# Round 3 verification: Goal-Directed Programming Language Expert (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root (`.worktrees/metacircular-compiler`).
Tally: **0 BLOCKING, 0 MAJOR open (4/4 resolved), 3 MINOR resolved, 3 MINOR partial.**

Scope: re-verified my Round-2 findings (`r2-goal.md`: 4 MAJOR, 6 MINOR) against the revised
`design/vagent-stdlib-refactoring-plan.md` (commit `d6e07f9f`), per `r2-disposition.md` M-E/M-F/M-G/
M-H/M-I. Spot-checked new cites against source: `decls.cpp:243` (`!bodyHasHostVerb(body)` guard
skips `image.stubbed` — confirmed verbatim), `decls.cpp:1869` (`case DeclKind::Method:` — no
`emitSpine`), `compiler.cpp:2218–2221` (`ForBelieves` refused, "loop constructs are not supported
by the scalar lowering iteration"), `meta.cpp:1078–1081` (`MetaRuntime::believe` fails "no agent
cell bound" without `binds_.agentCell` — confirmed).

## Status of Round-2 MAJOR findings

### MAJOR-1 (§6b belief-layer conflation; omitted mutation/query defs, unstated lowering positions) — RESOLVED

§6b is rewritten as the honest Phase-5 spec the disposition's M-E fix required. All six prescribed
elements are present:

- **Per-def fate table** (plan lines 361–368): `can_trigger_plan`→`match`/inline (not belief-layer);
  `match_belief`/`match_pattern_triple`→*deleted* by `?var`/`_` patterns; `evaluate_maintain_condition`/
  `should_trigger_restoration`→repair/delete (the maintain-`holds` machinery,
  `executor.cpp:3141–3249`); `holds_fact`/`query_pattern`/`query_belief_object`→need a query lowering
  that doesn't exist.
- **Landed vs phantom lists** (lines 372–379): `predicate` facts, `believe`/`revise`/`forget`/`tell`/
  `untell` actions (spine bodies only), `on ±fact(?x)`/`holds believes p(?x)`, `await <predicate>`,
  `key` params landed; `believes`/`findall`/`for believes`/scalar `believes`/`forget ?var` phantom
  (checker-admitted, compiler-refused); `holds believes` existential/`from self`-only/no-readback.
- **Placement matrix** cross-referenced to the rewritten §2 block (lines 102–121).
- **Doc-vs-landed divergences** (lines 383–387): three `revise` semantics, `untell`=exact-term
  `forget`, one `{peer,turn}` `d.source`, `believe` never dedups, `?var` scalar-leaf captures,
  intentions in `d.vars`.
- **Residual stated explicitly** (lines 397–404): gap is 5.2 dispatch + agent-cell binding, not
  substrate; query lowering is compiler work beyond it.

My three concrete gaps: (2) query expressions now named (landed `await`/phantom `believes`/
`findall`/`for believes`) — fixed; (3) lowering-position constraints now stated (spine-only actions,
member-def scalar fragments, phantom list) — fixed. Gap (1), the mutation defs
(`assert_fact`/`retract_fact`/`stage_percept`/`clear_percept`), is **still not named in the fate
table** — but their fate is now derivable: §6b's §7.2 decision rule assigns "write/mutate
(`believe`/`revise`/`forget`)" to the clause bank gated on 5.2 + agent-cell binding, and the
member-def host-verb residual (MAJOR-2) blocks in-def actions regardless. For a spec explicitly
framed as "the done-condition, not a commitment to a single target," this is a MINOR-level
completeness residual, not a MAJOR. **Resolved.**

### MAJOR-2 (`believe`/`revise`/`forget` can't live in member `def`s; silent-stub audit suppression) — RESOLVED

The position constraint is now stated in three places: §2 matrix (lines 113–117 — host verbs lower
only via `emitSpine` on clause bodies, never in `DeclKind::Method`; the `()`/`true` stub *and* the
`image.stubbed` suppression named with `decls.cpp:1869–1904,243` cites); §6b residual (lines
397–401 — adds the agent-cell-binding detail, `meta.cpp:1078–1081`, verified above); §9 open
decision 7 (lines 493–497 — filed for its own `P<k>` proposal in the metacircular plan, explicitly
out of `.vagent` scope). WS4b is gated on it: "Any WS4b work must first fix or route around this"
(line 401) and the deferred-phase gate reads "blocked on 5.2 dispatch + agent-cell binding +
member-def host-verb fix" (line 465). My fix's option (a) — name the residual and file it — is
delivered. The suggested P0 pinning probe for the silent path was not added to the P0 list (which
covers `match`/`Map`/helper-call only), but the bug is C++-side and routed to its own proposal,
where the pinning test belongs. **Resolved.**

### MAJOR-3 (§7.2 fork unexamined) — RESOLVED

§6b now cites `vagent-language-harmonization.md` §7.2 explicitly (lines 389–395): the cheaper
`[Belief]` list + `Opt`-returning defs + `on QueryBelief` event-reply target (features that lower
*today* — `for`/`match`/`Opt`/`++`/`return`) vs the clause bank gated on 5.2 + unbuilt query
lowering. A decision rule is stated — "prefer §7.2's list+`Opt`+event-reply for read-only belief
queries; reserve the clause bank for write/mutate (`believe`/`revise`/`forget`) once 5.2 dispatch +
agent-cell binding land" — and §9 item 6 (lines 490–492) records it as an open decision to confirm
before any WS4b work. Phase-5 no longer inherits an unexamined choice. Residual nuance (MINOR):
the plan's rule is read-vs-write; my suggested feature-based rule (clause bank when provenance/
`d.source`/`tell`/`untell`/`±fact` triggers are needed — the asymmetry I flagged) is not spelled
out, though `on ±fact` triggers and `from self` scoping are listed among the landed forms. The
fork is examined and gated either way. **Resolved.**

### MAJOR-4 (`def:Bool` vs goal-native `def` boundary never drawn) — RESOLVED

§6a (lines 324–354) now opens with "Two distinct 'goal' targets exist and must not be conflated"
and states the criterion explicitly:

- `def … : Bool` where a *Bool value* is consumed ("returned, stored, passed, compared") or
  C++-`bool`-oracle parity is the contract; the `if cond then true else false` wrapper named "the
  only *total* Bool materialization for scan-derived conditions," with the overstatement corrected
  (`and`/`or`/`bool_not`/`match` also yield `Bool` but need Bool operands/a scrutinee first —
  disposition's mechanical fix is in).
- Goal-native `def` ("body *is* the goal expression," `compiler.cpp:3193–3201` cited, "block
  failure propagates as goal failure") "where only *success/failure* is consumed —
  `if`/`while`/`&`/`|`/`not`/guard positions — and the `Bool` was a materialization artifact,"
  with the closing line "This is the real move from Boolean logic to goal logic."

The enumerated goal positions implicitly exclude the value positions (`let`/arg/`return`/`==`-test/
`and`/`or`/`bool_not`), so the "fails rather than returns `false`" constraint is conveyed by the
criterion itself. My suggested `in_class: Bool` vs `in_class: Int` worked example is not spelled
out, but the criterion resolves it without one: `in_class`'s `Bool` is value-consumed across the
`is_*` wrappers' `Bool` signatures → stays `Bool` (the compatible contract). The decision rule —
the deliverable my finding said was missing — is present. **Resolved.**

## Status of Round-2 MINOR findings

### MINOR-1 (§2 "Goal decls" placement/lowering errors) — RESOLVED (small residuals)

Disposition M-F's fix — "rewrite the bullet as a placement/lowering matrix" — is delivered at
§2 lines 102–121: `predicate`/`question`/`event`/`record` top-level-only; `goal …
achieve|perform|maintain { succeed when|drop when|holds }` admitted **both** top-level and as
agent/behavior member; `succeed when`/`drop when` cannot carry `believes`, only `holds` gets the
belief peel (so the doc's `succeed when believes …` example does not lower — matches
`decls.cpp:1700–1770` vs `1851–1864`); `plan … for Goal` member; `on ±fact`/`on Event`
member-only with `where guard` canonical vs deprecated `[guard]`; host verbs spine-only;
phantom-name list; substrate-exists bullet. `holds` is marked maintain-clause-only (§2 line 120,
§6b line 377). `await <predicate>`, `adopt`/`achieve`/`tell`/`untell` are named (lines 113, 373).
Residuals not spelled out: the `succeed when`⇔achieve / `drop when`⇔any clause-kind restrictions
(`checker.cpp:3509–3527`), and the `believe Term` *member decl* (creation belief) vs `believe`
*action* distinction. Both MINOR-level.

### MINOR-2 ("failed-goal-as-false" conflation) — RESOLVED

The offending phrasing is gone. §4 Track A (lines 226–230) now says "the `if`→`Choice` else-arm
returns `false` correctly"; §3's canonical sketch comments "if→Choice yields false on scan-fail";
§6a frames the relationship correctly — the `if`-wrapper is a *Bool materialization* of scan
failure, while goal-native defs propagate *goal failure* itself ("block failure propagates as goal
failure"). The Boolean/goal boundary WS4 polices is no longer blurred. Resolved.

### MINOR-3 (`should_trigger_restoration` `== false` → `not`/`bool_not` choice) — RESOLVED (folded)

Per disposition, folded into M-H. The repair is scoped: fate table "repair/delete, not conversion;
fix the `== false` bug" (§6b line 367), P-R6 "repair `== false` bugs (`should_trigger_restoration`,
`arbitrate_scored_candidate`)" (line 513), P3 gate "caller + producer `== false`/`!= true` audit"
(line 463). The specific `not` vs `bool_not` spelling isn't named, but "repair/delete, not
conversion" makes it moot until the restructure lands — an implementation detail, not a spec gap.
Resolved.

### MINOR-4 (`query_belief_object` `""`-return sentinel unannotated) — PARTIAL

The plan never names the `""` absence-sentinel (`mind.vagent:248`) as sentinel-violating evidence.
The substance is covered implicitly: the fate table routes `query_belief_object` to "need a *query*
lowering that doesn't exist," and the §7.2 fork's preferred `Opt`-returning-defs target for
read-only queries is exactly the no-sentinel contract — `""` cannot survive an `Opt`/`believes`-bound
target. The explicit citation my fix requested is absent; MINOR-level.

### MINOR-5 (slot-*search* defs not named as goal-conversion candidates) — PARTIAL

The named search defs — `resolve.lookup_kind`/`is_local_variable`/`is_agent_field`,
`arbitration.wake_on_percept`/`check_deadlines`/`select_highest_priority_ready` — appear nowhere in
the plan. What is covered: the slot *stores* (`arbitration i1_*–i4_*`, `mind b1_*–b8_*`,
`resolve s1_*–s8_*`) are correctly scoped as "unrolled finite domains" → belief/intention substrate
via 5.2, Phase-5 (§5 lines 296–304), and P-R6 puts `resolve`/`mind`/`arbitration` classifiers under
`match`. The goal-native "find-binding-or-fail" framing for the search defs themselves is absent.
MINOR-level — they are in P-R6's mechanical scope regardless.

### MINOR-6 (parser/lexer scanning defs as future generators unrecorded) — PARTIAL

No line in §6b/§9 records the post-5.2 direction (lexer/parser scanning defs as `many`/`upto`/`find`/
`tab`/`move` generator compositions yielding tokens/AST). What *is* recorded — and arguably the more
honest half — is Appendix A's scan-semantics caveat (line 536): "`find`/`upto` are first-result-
only, NOT Icon's resumable generators — single result, no re-choice opcode (vs `std:goal/to`'s
`#GOAL_TO_RECHOICE`)," flagged for any future `std:chars`/`std:scan` design. The disposition lists
this as "noted"; the *direction* itself is not stated, only its current blocker. MINOR-level — my
own fix asked for "flagged, not committed," and the caveat partially does that work.

## Disposition-accuracy note (not one of my findings)

`r2-disposition.md` lists several semantic caveats as "recorded in Appendix A (ACCEPTED)" that are
**absent from Appendix A**: the `in_class` pure-goal `c ? any(set) & true | false` alternative, the
`&pos`=1 precondition, the linear `Str`-charset cost, and the `scan_class` `| ""` total-vs-failing
variant (other critics' MINORs). Appendix A's "char classes" row (line 538) covers only the
`is_whitespace`/`is_space` divergence and the `#`-comment note. Worth a follow-up pass so the
vocabulary contract doesn't silently drop accepted caveats.

## Verdict

All four Round-2 MAJORs are resolved against the revised plan — the §6b spec is now honest and
per-def, the member-def host-verb latent bug is named/residual/filed, the §7.2 fork has a decision
rule and an open-decision gate, and the Bool-vs-goal-native boundary criterion exists with the
`== false` trap and producer-side audit folded into P-R6/P3. The three partial MINORs (`""`-sentinel
annotation, search-def naming, generator-direction line) are completeness gaps in already-deferred
Phase-5/future work — none rises to MAJOR and none blocks convergence per the standing rule that
MINORs do not independently block.

VERDICT: CONVERGED
