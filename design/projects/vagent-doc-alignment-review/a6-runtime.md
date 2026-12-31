# vagent doc-alignment review — auditor A6 (runtime / actor-executor lane)

**Scope:** `design/vagent-actor-executor.md`, `design/vagent-open-question-resolutions.md`,
`design/vagent-implementation.md`, `design/vagent-runtime-grounding.md`.

**Method:** read all four docs in full; checked every decision-set item (D1–D7) against the current
tree (`apps/common/xanadu/vagent/`, `apps/common/xanadu/vortex/`, `apps/common/xanadu/vicon/`,
`tests/xuzz/vagent_*`). Docs were not edited.

**Worktree state note:** the tree is far ahead of three of these docs. `vagent-implementation.md`
was last touched 2026-11-06; 77 commits under `apps/common/xanadu/vagent/` landed since (through
2026-11-12), including the actor-executor M0–M4 milestone work the specs describe as future
(`decls.cpp` 2,549 lines, `compiler.cpp` 4,730, `executor.cpp` 3,936, `adapter.cpp` 1,028,
`expand/resolve/host_compile/image_spawn/fragment.cpp`, ~34 `tests/xuzz/vagent_*_test.cpp` files).

## Per-doc tally

| Document                            | BLOCKING | MAJOR | MINOR | INFO | Verdict        |
| ----------------------------------- | -------- | ----- | ----- | ---- | -------------- |
| vagent-actor-executor.md            | 0        | 1     | 2     | 1    | NEEDS-REVISION |
| vagent-open-question-resolutions.md | 0        | 0     | 2     | 0    | ALIGNED        |
| vagent-implementation.md            | 0        | 1     | 1     | 0    | NEEDS-REVISION |
| vagent-runtime-grounding.md         | 0        | 0     | 1     | 1    | ALIGNED        |

## Verified-aligned checks (no findings)

Confirmed against source so the negative space is on record:

- **D1 scan idiom:** no doc shows `is_x(c:Str)` signatures, `in_class`/`scan_class`/`scan_*`
  helpers, `let res := c ? any(...)` wrappers, `== true` on scans, or subject-taking scan builtins.
  `?` is live: `parser.cpp:65-67` gives `?`/`scan` precedence level 2 non-associative;
  `parser.cpp:1550-1561` desugars `scan s with {…}` to `s ? body` (D2 Form A);
  `compiler.cpp:3025-3053` lowers `?` to `ScanPush`/`ChoiceDepth`/`ScanPop`/`Choice`;
  `compiler.cpp:4230-4286` lowers `tab/move/match/many/upto/any/find/pos/subject` to the `Scan*`
  opcodes; `vortex_vm.cpp:1227-1610` implements them reading the ambient `d.scan` rank and failing
  closed with no subject (`!subjCell → failOp`), `ScanMany` fails on empty (`:1424-1431`), and
  `find`/`upto` emit a single result — first-result-only, not generators (D6).
- **D3/D4:** no `|`-for-dispatch, no `== false`/`!= true`/`!= false` goal-traps, no `m.values()`/
  `m.contains` in any of the four docs. (`runtime-grounding.md:183`'s `success == false` is the C++
  `ExecutionResult` field, unrelated.)
- **D5/D7 spot checks:** `bal`/`tab_end` are checker-admitted (`checker.cpp:1117,1121`) but absent
  from the compiler's `kBuiltins` (`compiler.cpp:308-316`) — phantom as ruled. `for believes` parses
  (`parser.cpp:1585`) and checks (`checker.cpp:2956`) but is compiler-refused
  (`compiler.cpp:2218-2221`). Host verbs `believe/forget/revise/adopt/await/achieve/tell/untell`
  (+emit/ask/drop/spawn/consume/install/mount…) lower only via `emitSpine`/`mintHostStep`
  (`decls.cpp:283-309, 415-441, 1217-1302, 725-785`); `forget ?var` is marshal-refused
  (`decls.cpp:444-447` comment: LogicVariable patterns need unification, not the host step).
  `OpcodeKind` = 68 enumerators (`vortex_vm.hpp:28`); `isReservedWord` = 69 entries
  (`token.cpp:9-77`); `DeclKind` = 19 (`ast.hpp:210`) — matching actor-executor's "19 DeclKinds"
  (:497). `goal`/`plan` appear as agent members in live tests
  (`vagent_plasticity_test.cpp:1264-1267`: `plan … for Forage` inside `agent A`).

## Findings

### BLOCKING

None.

### MAJOR

**M1 — `vagent-actor-executor.md` §3.4 (:233), §3.8 (:304, :336-339), §8-M2 (:518), §10 (:566):
`believes` is classified as a host-routine/C++ verb — it is a phantom name and was never a host
verb.**

Stale claim: "`believes`/`believe`/`forget`/`revise` are host-routine verbs (§3.8), never opcodes"
(:233); "`learn_where`, `believes`, `set_weight`, `clauses_of`… are C++ verbs that Vortex statements
name" (:304); the ANF example "`if believes …` → `let ?b := believes(…)`" (:339); "`believes`/
`believe`/`forget`/`revise` host verbs" (M2, :518).

Correct position (D5 + source + spec §10): `believes` is checker-admitted but compiler-REFUSED — no
`ExprKind::Believes` case exists in `compiler.cpp` (falls to the `default:` refuse at :2222-2224),
it is absent from `isHostVerb`/`mintHostStep`'s verb map (`decls.cpp:283-309`, :725-785 — which
covers `believe`/`forget`/`revise`/`adopt`/`await`/`achieve`/`tell`/`untell`/etc. but never
`believes`), and it is not a meta verb (`isMetaVerb`, `decls.cpp:329-384`). The spec's own lowering
table sends `believes t` to an in-graph clause walk — "clause walk with `#Unify`, one `#Choice` per
clause" (`vagent-agent-language.md:1859`) — which is exactly the fragment-position treatment this
same doc specifies at :308-312 and :341-345. `believes` also "produces once per matching fact,
binding `x` and `y`" (spec :776): a multi-result query, so the `let ?b := believes(…)` single-Bool
binding is semantically wrong even as a proposal. Its live surfaces today are `holds believes`
monitor conditions (`decls.cpp:1702-1750`) and await-on-belief (`vagent_executor_test.cpp:1333`
`BeliefAwaitTestsTheBankAndWakesOnTheFact`).

Why MAJOR not BLOCKING: the doc never claims `believes` works today — §2.2 (:103-105) correctly says
the verbs are "typed by the checker, refused by the scalar lowering, and absent from MetaRuntime".
But §3 is "The converged model": wiring a phantom into the host-step ABI (`+d.verb` spine)
contradicts both the phantom ruling and the clause-walk lowering the doc itself mandates for
fragments. An implementer following §3.8/M2 would build the wrong mechanism. Suggested fix: drop
`believes` from the §3.4/§3.8 verb lists, the M2 verb enumeration and the §10 test line; restate it
as the fragment-position/`holds`-position clause-walk query (pure read, never a host step); replace
the `let ?b := believes(…)` example or annotate it as the refused-today phantom pending the
clause-walk lowering.

**M2 — `vagent-implementation.md` iteration table (:11-21) and "current verification checkpoint"
(:78-101): shipped-and-tested milestones are still marked "Open".**

Stale claims: row 3 "remaining compilation open" (:15); rows 4–7 "Open" (:16-19); "Cross-file module
loading, the graph call ABI and linked prelude, complete lowering, actor turns, BDI, effects,
scheduling, persistence and the REPL remain open" (:115-117); test counts 108/91/39/1,996 (:80-103).

Reality: the actor-executor M0–M4 milestones have landed — declaration lowering (`decls.cpp`), turn
executor (`executor.cpp`: mark/dispatch/settle/intentions/outbox drain), adapter (`adapter.cpp`:
spawn/send/stop/genesis), host-verb spine (`emitSpine`/`mintHostStep`), weight-ordered selection
(`meta.cpp:1279-1330`, "§6.3-amended virtual weight-order"), mesh deficit-counter arbitration + P8
scan rotation (`mesh_actor.cpp:57-58, 665-680`) — and are tested: `vagent_executor_test.cpp` alone
carries 60+ TESTs (turns, wake, dispatch, settle, outbox, `AdoptMintsAnIntentionAndRunsItsSpine`,
`AwaitSuspendsAndTheWakeResumes`, `WeightsOrderSelectionAndTriedSkips`, `EmitMintsAnOutboxRecord`,
maintain/holds monitors, ask/else, spawn/stop/tell), `vagent_adapter_test.cpp` ~30 mesh tests, and
`vagent_plasticity_test.cpp:1250` `ActorExecutorRunsTheWorkedExamples` — the actor-executor
§9.2/§9.3 gate, un-skipped (no `RemainsGated`/`GTEST_SKIP` remains in `tests/xuzz/vagent_*`). The
doc's own rule is "each iteration must update evidence"; "Open" for delivered work is a false fact.
Under-claiming is the safe direction, but it misleads anyone planning against this tracker — MAJOR
(borders BLOCKING under "false fact as truth" if the team weights status claims strictly). Suggested
fix: restate the State column and checkpoint as of a current date, or mark rows "partially landed —
see tests/xuzz/vagent\_{executor,adapter,plasticity,decls,…}\_test.cpp".

### MINOR

**m1 — `vagent-actor-executor.md` §3.8 (:313-316) / §8-M0 (:490): the member-`def` host-verb silent
stub is not remarked.** The doc correctly scopes statement verbs to "a handler or plan body" (clause
bodies), but M0 lowers `def`/`method` too, and a member `def`/`method`/`answer` body containing
`believe(...)` etc. silently stubs today: `lowerClauseBody` wires `emitSpine` at
`decls.cpp:1466-1467` and lifecycle members at `:2056-2057`, but the `Method`/`Answer` case
(`decls.cpp:1869-1904`) calls `emitDeclHead` with no `bodyHasHostVerb → emitSpine` hookup, and
`emitDeclHead` (:243) skips the `image.stubbed` audit exactly when `bodyHasHostVerb` — a silent stub
(D5's latent bug). One sentence in §3.8 or M0 ("host verbs are clause-body/lifecycle-only until the
member-def spine hookup lands") prevents a wrong assumption.

**m2 — `vagent-actor-executor.md` §2.2 (:96-105) "What does not exist" and §8 (:488-528): describes
pre-implementation state.** Declaration lowering, intentions/`d.subgoal`, belief host verbs and turn
scaffolding are all landed (see M2 above; M0 landed in commit `6b535a42`). Header :4 still reads
"ready to implement by milestones". Acceptable for a converged spec, but a status note ("M0–M4
implemented; spec text pending §6.3 amendment per §8 Unbundled paperwork") would keep the doc
honest.

**m3 — `vagent-open-question-resolutions.md` U-A7 (:165): the `for believes` rewrite example cites a
phantom construct.** "For `for believes`, collect a snapshot into a list or adopt one goal per item
before waiting" mirrors spec §6.6 (:1040-1045), but `for believes` is compiler-refused
(`compiler.cpp:2218-2221`; admitted only by parser `parser.cpp:1585` and checker `checker.cpp:2956`
— D5 phantom). The advice is moot for a form that can never compile; the entry's other rewrite
("extract an effect or ask into its own plan statement") covers the live cases (`for`-in/`while`
suspend fine — `compiler.cpp:2121+`, `:2088+`). Suggest swapping the example to a live construct or
annotating the phantom status.

**m4 — `vagent-open-question-resolutions.md` U-A12 (:291-301, :443): fallback and §6.3-amendment
status are stale.** "On fault or invalid output, use declaration order" (:296) and "Update §6.3,
§6.5 and §17 only when this extension is adopted" (:300) predate the owner-ratified virtual
weight-order: selection is now weight-desc/rank-asc (`meta.cpp:1279-1330`), so a declaration-order
fallback would bypass ratified semantics — it should read "the §6.3-amended weight-order,
rank-position tie-break". The recommendation itself (keep fixed selectors, defer overridable ones)
stands; only the fallback wording and the incorporation-map timing note need a touch-up.

**m5 — `vagent-runtime-grounding.md` :99-103, :141-144: the scanning row's "bounded graph semantics
remain work" is stale, and the generator framing needs a D6 guard.** The row lists
`tab/move/find/many/upto/match/any/bal` as unimplemented std:goal prerequisites — but vagent now
lowers eight of those names (plus `pos`/`subject`) directly to `Scan*` opcodes
(`compiler.cpp:4230-4286`; `vortex_vm.cpp:1227-1610`), bypassing `std:goal` entirely; `find`/`upto`/
`match`/`many`/`any` are first-result-only ops (single `outputs.emplace_back`, no generator loop —
D6), not Icon generators. `bal` remains accurately unimplemented (phantom — absent from
`kBuiltins`); `tab_end` is also phantom but unlisted. The row stays factually true about the
`std:goal`/vicon surface it audits (vicon `emitScan` still refuses, `vicon/compiler.cpp:559-561`),
and the doc disclaims itself as a dated audit (:201-202) — but a reader could re-derive generator
semantics for `find`/`upto` from the "generator/continuation protocol" framing at :99/:122. Suggest
a status note plus an explicit first-result-only line.

### INFO

**i1 — `vagent-runtime-grounding.md`:** `tab_end`/`pos`/`subject` are absent from the scanning list
(the last two are implemented; `tab_end` is phantom). Cited line numbers have drifted (e.g. `Call`
now at `vortex_vm.cpp:1757` vs cited :670) — explicitly disclaimed at :201-202, so informational
only.

**i2 — `vagent-actor-executor.md`:** spot-verified still-true: the `+d.verb`/`+d.step` host-step ABI
(:325-331) matches the shipped `emitSpine`/`mintHostStep` shape (`decls.cpp:535-581, 1211-1233`);
`d.verb`/`d.step` are filed dims (`lineage.hpp:47,84`); virtual weight-order is implemented as
specified; deficit-counter arbitration + P8 rotation landed (`mesh_actor.cpp`). The doc's design
choices proved accurate — only the `believes` mechanism assignment (M1) and status freshness (m2)
need work.

## Per-doc verdicts

- **`design/vagent-actor-executor.md` — NEEDS-REVISION.** One MAJOR (`believes` misclassified as a
  host verb across the converged model, contradicting D5's phantom ruling and the spec's own
  clause-walk lowering), plus member-def host-verb gap (m1) and pre-implementation status drift
  (m2).
- **`design/vagent-open-question-resolutions.md` — ALIGNED.** All fourteen recommendations remain
  valid; two MINOR touch-ups (`for believes` phantom example, U-A12 fallback/§6.3 timing).
- **`design/vagent-implementation.md` — NEEDS-REVISION.** Iteration statuses and the verification
  checkpoint are a 2026-11-06 snapshot; M0–M4 actor-executor work and its test battery have since
  landed. No phantom-as-working or wrong-idiom content.
- **`design/vagent-runtime-grounding.md` — ALIGNED.** A self-disclaimed dated code audit whose
  classifications of existing stdlib/VM code remain accurate; one MINOR staleness note on scanning
  (now implemented as `Scan*` opcodes, first-result-only) plus INFO omissions.
