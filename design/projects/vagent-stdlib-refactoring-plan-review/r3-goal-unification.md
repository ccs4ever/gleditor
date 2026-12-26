# Round 3 verification: Prolog/Unification & Clause-DB (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root. This lane's Round-2 tally was 0 BLOCKING, 3 MAJOR,
4 MINOR (`r2-goal-unification.md`). All cites re-verified against `file:line` in the worktree.

## Tally

| severity | r2 count | resolved | partial | outstanding |
| -------- | -------- | -------- | ------- | ----------- |
| BLOCKING | 0        | —        | —       | —           |
| MAJOR    | 3        | 3        | 0       | 0           |
| MINOR    | 4        | 1        | 2       | 0           |

Plus **1 new MINOR** introduced by the revision (broken sentence in the §6b §7.2-fork paragraph,
plan lines 393–395). Per the R2 disposition's own rule — "MINORs … none independently blocks
convergence" — all three MAJORs are resolved in substance; the residuals below are MINOR-class
and recorded for the record, not re-opened as MAJORs.

## MAJOR-1 — §6b target enumeration (landed vs refused) — **RESOLVED** (one enumerated item missing)

The rewrite delivers what the fix asked for: §6b (plan lines 356–404) is now an "honest Phase-5
spec" with a per-form landed/phantom split (lines 370–381), the `holds believes` limits
(maintain-clause-only, existential, `from self`-only, no readback — `executor.cpp:3208–3223`,
`decls.cpp:1735–1747`), and the query defs routed to "need a *query* lowering that doesn't exist"
(fate table, lines 363–368). `tell`/`untell`/`await <predicate>` (`executor.cpp:1603–1632`)/`key`
params are all in the landed list; `succeed when`/`drop when` non-`believes` placement is in the
§2 matrix (lines 105–108); the top-level-only relocation note is at lines 380–381.

Residual nits (MINOR-class, for the record):

- **`believe Term` creation members (`DeclKind::Belief`) are still absent from both enumerations.**
  My fix explicitly listed "`believe` creation members" in the landed set. Verified landed:
  parsed agent-member-only (`parser.cpp:889–895`), lowered at image assembly via `meta.believe`
  (`decls.cpp:1642–1661`), tested (`vagent_decls_test.cpp:58`, `vagent_bootstrap_test.cpp:836`).
  §2's placement matrix and §6b's "Landed:" list cover host-verb *actions* (spine bodies) but
  never name the creation-member form — the one belief surface item still unenumerated.
- The companion plan's already-scoped dependency — "a new expression-context query driver"
  (`…implementation-plan.md:1281–1282`) — is not cited by name; §6b says "a *query* lowering that
  doesn't exist", which carries the substance, and §8's WS4b gate (line 465) references §6b's
  fate table, but the §8 blocker shorthand ("5.2 dispatch + agent-cell binding + member-def
  host-verb fix") omits the query-lowering dependency the fate table implies.
- Trivial: the checker-side ground rule for `believe`/`tell`/`untell`/`revise` (asserted facts
  must be ground, `checker.cpp:1747–1773`) and the compound `believes (A & B)` non-peel remain
  unstated (see MINOR-2).

## MAJOR-2 — "substrate already exists" overclaim / doc-vs-landed divergences — **RESOLVED**

§6b's "Doc-vs-landed divergences to honor" paragraph (lines 383–387) now records the landed
reality against the docs: `revise`'s three divergent semantics, `untell` = exact-term `forget`
not source-removal, `d.source` = one `{peer,turn}` record (`meta.cpp:1096–1106`), `believe`
never dedups (`meta.cpp:1083–1088`), `?var` scalar-leaf `CellValue` capture with lossy
compound-arg functor-name strings, and `d.vars` intention records. Spot-verified: all cites
accurate (`meta.cpp:1074–1117`, `executor.cpp:1749–1753,2634–2636`). The `forget ?var`
checker-admitted/lowering-refused asymmetry is captured by the phantom list (line 376, echoed
in Appendix A line 537). The done-condition is reframed: §6b is explicitly "the done-condition,
not a commitment to a single target" and §8 defers WS4b as "blocked on 5.2 dispatch +
agent-cell binding + member-def host-verb fix (not substrate)" (line 465). The specific Phase-5
gap list is distributed across the fate table + divergences + phantom list; "keyed
source-replacement" is implicit in the `revise`/dedup divergences rather than named —
acceptable.

## MAJOR-3 — eight-name candidate list conflates fates — **RESOLVED**

The flat list is replaced by the per-def fate table (lines 363–368), matching the fix:
`can_trigger_plan` → "not belief-layer — `match`/inline per WS3" (verified pure `==`,
`mind.vagent:273–276`); `match_belief`/`match_pattern_triple` → "*deleted* by `?var`/`_`
patterns once available — not converted"; `evaluate_maintain_condition`/`should_trigger_restoration`
→ "repair/delete, not conversion; fix the `== false` bug (§6a)" (`executor.cpp:3141–3249`
cited); `holds_fact`/`query_pattern`/`query_belief_object` → "need a *query* lowering that
doesn't exist". All four fates I proposed are present; the defs verified line-by-line in
`mind.vagent:201–288` are unchanged, so the table remains accurate.

## MINOR-1 — `await <predicate>` omitted — **RESOLVED**

Now in the landed list (line 373–374) with the `executor.cpp:1603–1632` cite.

## MINOR-2 — term-`?var` vs match-`?var` dual semantics — **PARTIALLY RESOLVED**

Covered: scalar-leaf capture divergence (line 385–386), `forget ?var` phantom, `?var`/`_` in
the fate table, `on ±fact(?x)`/`holds believes p(?x)` shown as the landed idioms. Still absent
(asked for "one sentence naming the term-form `?var` contract"):

- The **dual-semantics distinction** — a `?var` in a belief term unifies via `unifyCollect`
  against fact cells and captures a scalar `CellValue`, while a `?var` in a `match` arm/`let`
  pattern binds the *whole subject cell* (`compiler.cpp:2754–2755`). Appendix A's sigil row
  (line 540) says only "`?var` logic var"; §2's `match` bullet (line 76) lists `?var` as a
  pattern with no cross-reference.
- The **constraint/wildcard semantics** — repeated `?name` must equal (constraint), `?_`/`_`
  wildcard (`meta.cpp:1053–1061`; tested `vagent_executor_test.cpp:4119,1616`).
- The **ground-assert rule** — "asserted facts must be ground" (`checker.cpp:1747–1773`);
  the word "ground" appears nowhere in the plan, so an implementer could still write
  `believe p(?x)` expecting the `holds believes` pattern semantics to transfer.

## MINOR-3 — clause-rank dimension topology — **PARTIALLY RESOLVED**

Covered: the core belief topology is now named — `+d.belief` → per-predicate bank →
`+d.clause` → fact clause → `+d.grab` head term + `+d.source` `{peer,turn}`
(`meta.cpp:967–1149`), intentions ride `d.vars` records (`meta.cpp:1364–1419`) — §2 lines
122–126, echoed in §6b divergences. Still absent from the enumeration my fix asked for:
`+d.evidence` provenance edge (`meta.cpp:1107–1111`), `+d.pending` trigger staging
(`meta.cpp:1112–1115`, `executor.cpp:128,3684`), the `+d.intention`/`+d.subgoal` ranks
(`executor.cpp:181,228–229`), the `d.vars` field list (`step`/`ready`/`waiting`/`delegated`/
`blocked_until`/`awaitDeadline`/`awaitEvent`/`awaitTerm`/`tried`), failed-plan cells on the
intention's `+d.step` tried rank, clause `priority`/`d.weight` ordering (`meta.cpp:1225–1230,
1295–1336`), and the "`d.clause` is the *shared* clause rank — facts and code coexist by rank"
point (`meta.hpp:246`, `vlog-logic-extension.md:548–558`). The `meta.cpp` line-range cites let
a Phase-5 implementer recover these, so the done-condition is *checkable* but not yet
*self-contained*.

## New MINOR introduced by the revision

- **Broken sentence in the §7.2-fork decision rule** (plan lines 393–395): the paragraph ends
  "…reserve the clause bank for write/mutate (`believe`/`revise`/`forget`) once 5.2", then a
  blank line and a stray bullet "- agent-cell binding land." The intended text is evidently
  "once 5.2 dispatch + agent-cell binding land" (matching §8's gate wording, line 465). Same
  class as the malformed-GFM-cell MINORs the R2 disposition already fixed; cosmetic but it sits
  in the decision rule this lane flagged as required.

## What did NOT change / spot-checks on the revision

- §2's placement matrix (lines 102–126) verified against `parser.cpp:839,853–856,889–896`:
  `predicate`/`question`/`event`/`record` top-level-only; `goal`/`plan` top-level+agent/
  behavior; `on` member-only; host verbs spine-only, never in member `def`. All accurate.
- The member-def host-verb residual (§6b lines 397–401, §9 item 7, §8 gate) verified:
  `DeclKind::Method`/`Answer` path calls `emitDeclHead` with no `emitSpine`
  (`decls.cpp:1869–1904`); `bodyHasHostVerb` suppresses `image.stubbed` (`decls.cpp:243`);
  `MetaRuntime::believe` fails without `binds_.agentCell` (`meta.cpp:1078–1081`). Correctly
  recorded as a latent C++ bug for its own `P<k>` proposal, not a `.vagent` change.
- The §7.2 fork characterization is accurate against `vagent-language-harmonization.md:498–544`
  (`[Belief]` list + `Opt`-returning defs + `on QueryBelief` event-reply; `for`/`match`/`Opt`/
  `++`/`return` do lower today).
- Fate-table defs re-verified in `mind.vagent:201–288` — unchanged and correctly classified.

VERDICT: CONVERGED — all 3 MAJORs resolved in substance; MINORs: 1 resolved, 2 partial
(`?var` contract sentence, full dimension topology), plus 1 new cosmetic MINOR (broken §7.2-fork
sentence, plan:393–395) and the `DeclKind::Belief` enumeration nit under MAJOR-1. None blocks
convergence; recommend a one-line touch-up pass on §6b (add `believe`-member to the landed list,
name the query-driver cite, repair the broken sentence, add the `?var` contract sentence) at
the implementer's convenience.
