# Round 2 critique: Prolog/Unification & Clause-DB (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root. Tally: 0 BLOCKING, 3 MAJOR, 4 MINOR.

## Status of previous BLOCKING/MAJOR findings (Rounds 2+ only)

No `r1-unification.md` exists — this lane is new in Round 2. I verified the two Round-1
disposition items that touch this lane instead:

- R1.M-L (§6b "belief substrate does not exist" — it exists in `meta.cpp`): **RESOLVED for the
  rank machinery, PARTLY for the semantics** — §2 lines 106–110, §5 lines 278–286, §6b lines
  317–327, §8 line 381 and §9.4 line 404 now cite the *existing* substrate and justify deferral
  by 5.2 dispatch + agent-cell binding (also confirmed by r2-zigzag R1.3). Spot-verified:
  `beliefBank` mints per-predicate banks on `findOrMintDimension("d.belief")` and rankTail-appends
  on `+d.clause` (`meta.cpp:967–988`); `believe` links `+d.clause`/`+d.grab`/`+d.source`/`+d.evidence`
  (`meta.cpp:1074–1117`); `on ±fact` triggers unify via `unifyCollect` (`meta.cpp:1246`);
  `holds believes` lowers to `holdsBelief` patterns + `holdsTest` (`decls.cpp:1715–1848`) and is
  exercised end-to-end (`executor.cpp:3176–3225`; `vagent_executor_test.cpp:1423–1658,1922–1942,
  2105`); `await <predicate>` belief-form works (`executor.cpp:1603–1632`;
  `vagent_executor_test.cpp:1333–1421`). **But** the landed semantics diverge from
  `agent-language.md` §6.1 in ways §6b's "substrate already exists" does not record — see MAJOR-2.
- R1.M-B (`match` vs `Map` for dispatch): **RESOLVED** — and relevant here only for the
  `?var`-pattern distinction in MINOR-2; the `?code`-binds-whole-`Opt` defect was already filed
  by r2-zigzag MAJOR-1 / r2-harmonization MINOR-1 and is not re-litigated.

## BLOCKING

None. §6b/WS4b is explicitly deferred (plan §8 line 381: "blocked on 5.2 dispatch + agent-cell
binding (not substrate)") and gates nothing in P0–P4; the imprecisions below corrupt only the
*recorded done-condition* for Phase-5, which is what this lane exists to police.

## MAJOR

### 1. (§6b, lines 319–327) The "idiomatic target" omits the query forms the conversion actually needs — and doesn't record which belief forms are landed vs compile-refused

**Problem:** §6b names four target forms — `predicate` decls, `believe`/`revise`/`forget`
actions, `on ±fact` handlers, `holds believes` goal clauses — and calls that "the idiomatic
target". Two omissions make the done-condition wrong as written:

- **The query *expressions* are absent.** `believes Term [from scope]` (a `Primary` expression),
  `findall(TermArg, Term)` and `for believes Term do body` are the forms that return bindings or
  enumerate facts — exactly what `mind.vagent`'s `query_pattern`/`query_belief_object`
  (`mind.vagent:227–249`) need. All three are **checker-accepted but compiler-refused today**:
  `ExprKind::ForBelieves` is refused outright (`compiler.cpp:2218–2221`), and `Believes`,
  `FindAll` and `Term` have no `preflight` case, so they fall into the `default:` refusal
  (`compiler.cpp:2222–2224`); the checker types them (`checker.cpp:2956–2983`). The companion plan
  already scoped the missing piece: "Lowering `for believes T do B` needs a new
  expression-context query driver … i.e. the belief/term substrate itself — Phase-5-scale"
  (`…implementation-plan.md:1276–1286`). §6b never cites this, so "the idiomatic target" reads as
  if belief querying were fully landed when only one position works.
- **`holds believes` is narrower than the name suggests.** The `holds` clause kind is restricted
  to `maintain` goals (`checker.cpp:3513–3516`; achieve requires `succeed when`,
  `checker.cpp:3520–3523`; maintain requires `holds`, `:3524–3527`), the `Believes` peel exists
  only on that clause kind (`decls.cpp:1715`), and the query is *existential* — `solve()` returns
  on the first satisfying env (`executor.cpp:3208–3223`) with no enumeration or result readback
  outside the clause. The language doc's own §6.2 example `succeed when believes position(location)`
  (`agent-language.md:799–801`) **cannot compile today** — `Believes` in a `succeed when`
  condition reaches `emitHead`→`compileFragment`→the same `default:` refusal. Plan `where`
  guards, handler `where` guards and `if` conditions are equally refused. `holds believes` is
  also `from self`-only: a non-self scope is refused at lowering (`decls.cpp:1735–1747`), and a
  compound `believes (A & B)` inside one `holds` term is not peeled — only top-level `&`
  conjuncts split (`decls.cpp:1718–1729`).

Also unmentioned landed-or-specced surface the done-condition should enumerate: `tell`/`untell`
(Actions, `agent-language.md:1703` grammar / `:1085–1086` semantics — the *only* verbs that
accumulate `d.source` provenance, i.e. the direct analog of `mind.vagent`'s `b*_source` column,
`mind.vagent:17–66`); `await <predicate>(args)` (landed belief-form: tests the bank, wakes on
the fact — `executor.cpp:1603–1632`, tested `vagent_executor_test.cpp:1333–1421`); `believe Term`
as an agent *creation member* (`BeliefDecl`, `agent-language.md:1616,1620` — initial-belief
seeding, distinct from the statement-position Action); `key` predicate parameters
(`agent-language.md:1596`; parsed `parser.cpp:529`, checked `checker.cpp:905–908`); and
`holds believes … from self` scoping itself.

**Evidence:** Plan lines 319–327; `compiler.cpp:2218–2224`; `checker.cpp:2956–2983,3513–3527`;
`decls.cpp:1715–1747`; `executor.cpp:1603–1632,3208–3223`; `agent-language.md:760–792,799–801,
1082–1095,1616–1620,1703–1704,1724–1725,1771–1775`; `…implementation-plan.md:1276–1286`;
`mind.vagent:227–249`; `vagent_executor_test.cpp:1333–1421,1423–1658`.

**Fix:** Rewrite §6b's target paragraph to enumerate the full belief surface with a
landed/blocked status per form: *landed* — `predicate` decls (top-level only,
`agent-language.md:1595`), `believe`/`revise`/`forget`/`tell`/`untell` actions + `believe`
creation members, `on ±fact` handlers, `holds believes` in `maintain`-`holds` position,
`await <predicate>`; *checker-accepted, compiler-refused (Phase-5 dependencies)* —
`believes`/`findall`/`for believes` expressions in `if`/`where`/`succeed when`/`drop when`
position, `forget`/`revise`/`tell`/`untell` with `?var` fact patterns (see MAJOR-2). State
explicitly that `query_pattern`/`query_belief_object` cannot be expressed by `holds believes`
alone (existential, maintain-only, no readback) and therefore *depend on* the
expression-context query driver the companion plan already deferred — that dependency, not just
"5.2 dispatch", is part of the done-condition.

### 2. (§6b, lines 322–324) "The substrate already exists" overclaims — the landed semantics diverge from `agent-language.md` §6.1 in at least six ways the done-condition must record

**Problem:** The rank machinery exists and is tested, but an implementer converting
`mind.vagent`/`arbitration.vagent` against the *documented* §6.1 semantics (`agent-language.md:
760–792`) will hit divergences the plan never lists:

- **`revise` has three divergent semantics.** Doc: keyed/source-scoped replacement — "removes
  source `self` from every fact with key `w` … and believes the new fact"
  (`agent-language.md:773–775`). `MetaRuntime::revise`: two-term `forget(oldTerm)` +
  `believe(newTerm)` over exact-equality matching (`meta.cpp:1143–1149`). Executor `revise`
  verb: **wipe the entire predicate bank, then believe** (`executor.cpp:1749–1753`, comment:
  "the predicate's bank becomes exactly that fact — clear then assert"). Which one the
  `.vagent` `revise fact` action means is undecided; the executor's is the strongest.
- **`untell` is not source-removal.** Doc: "`untell` removes it [the sender as a source]"
  (`agent-language.md:786,789`). Landed: delivery of `untell` calls `meta.forget(pred, term)` —
  exact-term retraction of *all* matching clauses regardless of who sourced them
  (`executor.cpp:2634–2636`). And `d.source` holds **one** `{peer, turn}` record per clause
  (`meta.cpp:1096–1106`), not the doc's "sources as a rank … each its own peer cell"
  (`agent-language.md:788–789`) — there is no multi-source membership or "retract when the last
  source leaves" logic.
- **`believe` never dedups.** It unconditionally rankTail-appends a clause
  (`meta.cpp:1083–1088`) — no "if present, only adds the source", no keyed-source replacement,
  despite `key` parameters being parsed and checked (`parser.cpp:529`,
  `checker.cpp:905–908`). `mind.vagent`'s `assert_fact` slot-occupation semantics (return slot
  index or `0` when full, `mind.vagent:80–154`) have no counterpart; repeated `believe p(1)`
  yields duplicate facts (`findall` would enumerate them).
- **`forget`/`revise`/`tell`/`untell` terms are ground-only at lowering.** The checker
  deliberately allows `?var`/`_` in `forget` (`bind=true`, `checker.cpp:3009–3016`; the
  asserted-fact ground rules at `:1747–1773` apply to `believe`/`tell`/`untell`/`revise` with
  `bind=false`), but the host-verb path marshals through `marshalTerm`→`marshalTermExpr`,
  which refuses `LogicVariable` (`decls.cpp:1146`, `marshal.hpp:35–36,106–112`). Only
  `marshalPatternExpr` callers — `holds believes` patterns and `on ±fact` triggers — accept
  `?var` (`marshal.hpp:120–148`). So `forget p(?x, _)` is checker-clean and lowering-refused —
  the doc's own `forget at(self, ?x, ?y)` example (`agent-language.md:771–772`) cannot compile.
- **`?var` captures are scalar-leaf `CellValue`s only.** `unifyCollect` binds `?name` to
  `factValue(fact)` (`meta.cpp:1046–1072`), which reads `asInt64`/`asDouble`/`asBool` then
  text-parses to int/double/bool/string (`meta.cpp:1023–1044`). A `?x` at an argument position
  holding a *compound* term captures the functor-name string — structure is lost; the code
  comment concedes "a whole-term capture is the unification caller's business"
  (`meta.cpp:1028–1032`). Flat-triple beliefs (mind.vagent's shape) are unaffected; nested-fact
  capture is not.
- **Repeated-`?var` = constraint, `?_`/`_` = wildcard — worth stating since it *is* landed.**
  A bound `?name` must equal the fact's value, not rebind (`meta.cpp:1059–1061`); `?_` matches
  without binding (`meta.cpp:1053`). Tested: `on +eq(?x, ?x)` fires on `eq(9,9)` but not
  `eq(1,2)` (`vagent_executor_test.cpp:4119,4136–4137`); `holds believes pair(?v, ?v)` likewise
  (`:1616`). This is real unification-adjacent semantics already working — the plan should name
  it as the contract `.vagent` idioms rely on, alongside the gaps above.

**Evidence:** Plan lines 322–324; `agent-language.md:760–792`; `meta.cpp:1023–1072,1074–1149`;
`executor.cpp:1749–1753,2634–2636,3176–3225`; `decls.cpp:1146,1715–1747`; `marshal.hpp:35–36,
106–112,120–148`; `checker.cpp:1747–1773,3002–3016`; `parser.cpp:529`; `compiler.cpp:2218–2224`;
`vagent_executor_test.cpp:4105–4141,1616`.

**Fix:** Add a "landed vs documented" annex to §6b (or a `U-5` open decision) listing the six
divergences above with `file:line`, and rewrite the done-condition as: *predicate banks +
clause ranks + `unifyCollect` patterns + `on ±fact` + maintain-`holds` are landed; keyed
source-replacement, multi-source `d.source` ranks, `revise` unification, ground-only→pattern
marshaling for the assert family, term-valued `?var` captures, non-self `from`, and
expression-position `believes`/`findall`/`for believes` are the Phase-5 gaps.* Without this, the
Phase-5 implementer writes the `.vagent` against §6.1 prose and hits refusals/divergences the
plan claimed were already handled.

### 3. (§6b, lines 319–321) The eight-name "goal-based candidates" list conflates three different fates — two entries are not belief-layer at all

**Problem:** §6b lists `holds_fact`, `query_pattern`, `query_belief_object`, `match_belief`,
`match_pattern_triple`, `can_trigger_plan`, `evaluate_maintain_condition`,
`should_trigger_restoration` as "the genuine goal-based candidates … the belief layer". Checked
against the defs, they have three distinct fates, none of which is "wrap in a goal decl":

- **`can_trigger_plan` is not belief-layer** — it is `event_tag == plan_event`, pure string
  equality (`mind.vagent:273–276`). It is a §6a classifier (or an inline); listing it among
  belief/query candidates is a misclassification.
- **`match_belief`/`match_pattern_triple` are hand-rolled unification** — the `"*"`-wildcard
  string matcher (`mind.vagent:213–225`) that real `?var`/`_` term patterns *delete outright*.
  They are evidence for the conversion, not conversion targets; no goal form replaces them.
- **`evaluate_maintain_condition`/`should_trigger_restoration` are the maintain-goal `holds`
  clause plus runtime machinery** — "condition holds → monitor stays dormant; condition fails →
  adopt a restorer" is exactly what `goal G() maintain { holds … }` + the settle's monitor rung
  already implement (`executor.cpp:3141–3249`, incl. `blocked_until` back-off). In the target
  these defs *cease to exist* — you write the `holds` clause and the runtime fires restorers.
  They are deletions, not conversions.
- Only `holds_fact`/`query_pattern`/`query_belief_object` are genuine belief *queries* — and
  per MAJOR-1 two of the three need the unlowered enumeration/readback forms.

An implementer reading §6b as a conversion spec would likely wrap all eight in `goal`/`plan`
decls or keep `match_*` as defs — building the wrong thing. The done-condition needs a
per-def fate table: *delete (subsumed by `?var` unification or runtime machinery)* /
*becomes `holds believes`/`findall` query* / *stays `def`* / *blocked on Phase-5 form*.

**Evidence:** Plan lines 319–321; `mind.vagent:201–288` (defs verified line-by-line);
`executor.cpp:3141–3249`; `agent-language.md:794–863,899–909`; `checker.cpp:3513–3527`.

**Fix:** Replace the flat candidate list with a fate table, e.g.:

| def | fate |
| --- | --- |
| `holds_fact` | → `holds believes <pred>(…)` / `believes` query (landed in maintain-`holds`; expression form blocked) |
| `query_pattern`, `query_belief_object` | → `findall`/`for believes` enumeration — **blocked** on expression-context query driver |
| `match_belief`, `match_pattern_triple` | **delete** — `?var`/`_` patterns subsume `"*"` wildcards |
| `can_trigger_plan` | stays `def`/inline — pure equality, not belief-layer |
| `evaluate_maintain_condition`, `should_trigger_restoration` | **delete** — they *are* the `maintain` goal's `holds` clause + restorer machinery |

## MINOR

### 1. (§6b) `await <predicate>` — a landed belief query/suspension form the target list omits

`await price("oil", 4)` on a `predicate` tests the bank immediately and, failing that, parks the
intention until a matching fact asserts (`executor.cpp:1603–1632` — `symKind=="predicate"`
discriminator + `meta.believes` existence check + `awaitForm="belief"` park). Tested end-to-end
(`vagent_executor_test.cpp:1333–1421`). It is the "wait until believed" query form — relevant to
any mind.vagent percept-wait rewrite — and belongs in the §6b surface enumeration beside
`holds believes`.

### 2. (§6b, plan-wide) Term-`?var` ≠ match-`?var` — the unification sigil's dual semantics are never named

§6b never mentions `?var` at all, yet it is the conversion's core mechanism. Two different
bindings share the sigil and an implementer must not conflate them: a `?var` **in a belief term**
(`holds believes`, `on ±fact` triggers, `findall` args — `TermArg ::= '?' Ident`,
`agent-language.md:1724–1725`) unifies against fact cells via `unifyCollect` and captures a
scalar `CellValue` (MAJOR-2); a `?var` **in a `match` arm or `let` pattern** binds the *whole
subject cell* (`compiler.cpp:2754–2755` `copy(resolved(pattern), subject, entry)`; checker binds
it to the scrutinee type). Also: `?var`/`_` inside *asserted* facts is refused — "asserted facts
must be ground" (`checker.cpp:1747–1773`; `tell`/`believe`/`revise` marshal with `bind=false`,
`:3002–3016`). One sentence in §6b naming the term-form `?var` contract (capture/wildcard/
constraint, scalar-only, ground-assert rule) prevents the Track-B-class mistake of assuming the
match-pattern semantics transfer.

### 3. (§5 lines 278–286, §6b) The deferred store design should name the clause-rank dimensions it will reuse

The plan points at "the already-existing belief/intention substrate" but names no dimensions.
For the Phase-5 done-condition to be checkable it should cite the actual topology: beliefs →
agent cell `+d.belief` → per-predicate **bank** cell → `+d.clause` → fact clause → `+d.grab`
head term + `+d.source` `{peer,turn}` + `+d.evidence`, triggers staged on `+d.pending`
(`meta.cpp:967–1117,1151–1276`); `d.clause` is the *shared* clause rank — the same dim carries
executable plan/handler clauses (Vlog §6.1, `vlog-logic-extension.md:548–558`), so facts and
code coexist by rank, not by new dims. Intentions (arbitration's `i*` slots) → `+d.intention`/
`+d.subgoal` ranks + per-intention `d.vars` field records (`step`,`ready`,`waiting`,
`delegated`,`blocked_until`,`awaitDeadline`,`awaitEvent`,`awaitTerm`,`tried`,… —
`meta.cpp:1364–1395`, `executor.cpp:3141–3394`) + failed-plan cells on the intention's
`+d.step` `tried` rank (`executor.cpp:3350–3367`) + clause `priority`/`d.weight` ordering
(`meta.cpp:1225–1230,1295–1336`). Note `d.vars` is dual-use — record fields *and* fragment
argument binding (`meta.cpp:870–890`) — and `b*_weight` maps to clause weight/priority, not a
belief field. Without the dimension list, "rank-based belief/intention stores on `d.*` dims"
(the companion plan's own done-condition, `…implementation-plan.md:1568–1580`) is unverifiable.

### 4. (§6b / WS1 evidence) `query_belief_object`'s `""` sentinel is slot-model evidence worth citing

`query_belief_object` returns `""` on no-match (`mind.vagent:248`) — a sentinel return the
no-sentinels rule bans (`AGENTS.md`; harmonization §3.4). The `Opt<Str>`/`findall` target is
what eliminates it; citing it alongside the `b*` slot table strengthens §6b's justification that
the slot model forces sentinel/API shapes the clause store does not. (Similarly `i*_state`
string tags `"idle"/"ready"/"waiting"/"failed"`, `arbitration.vagent:19–62`, map to the
intention record's `ready`/`waiting`/`faulted`/`blocked_until` fields, not a `Str` enum.)

VERDICT: NOT CONVERGED
