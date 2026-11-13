# A3 — VAgent Metaprogramming Doc Alignment Review

**Audited document:**

- `design/vagent-metaprogramming.md` (v1.19, ~4,124 lines) — the metaprogramming / BDI / plasticity
  design draft covering `code"…"`/`Code<T>`/`splice`/`static`, the proposed `std:meta`
  reflection-and-mutation surface, runtime clause/weight/synapse plasticity, and five worked
  examples in §9.

**Decision set audited against:** D1 ambient scan-fragment idiom (`def is_x(): Int { any(SET) }`,
call-site `c ? is_x()`, `scan_*`/`in_class`/`scan_class` dropped, `== true` deleted, `?` retained,
`scan … with {}` retained, query ops read-only, `many` fails on empty, bare scan fails closed); D2
binary `?` stays alongside `scan … with {}`, both lower to `Binary "?"`; D3 `match`+`_ =>` for
literal/tag/opcode dispatch, `|`/`Map` only for genuinely mutable tables; D4 `def:Bool` iff a Bool
value is consumed or C++-bool-oracle parity is required, `== false`/`!= true`/`!= false` are goal
traps; D5 `bal`, `tab_end`, `believes`, `findall`, `for believes`, scalar `believes` are
checker-admitted but compiler-refused phantoms, `forget ?var` marshal-refused, host verbs lower in
clause bodies but emit silent stubs inside member definitions; D6 `find`/`upto` first-result-only;
D7 `OpcodeKind`=68, `isReservedWord`=69, `goal`/`plan` admitted top-level and as members (only
`Skill`/`Capacity` refuse them), `predicate`/`question`/`event`/`record` top-level-only, Map API =
`get`/`has`/`keys`/`len` (`values()`/`contains()` do not exist), match-arm separators `;`/newline,
`?` precedence level 2.

**Source truth used for verification** (all under `apps/common/xanadu/vagent/`): `checker.cpp`,
`compiler.cpp`, `parser.cpp`, `decls.cpp`, `prelude/meta.vagent`, plus
`design/vagent-agent-language.md` for the converged Opt/`?`/BDI surface.

**Finding tally:** BLOCKING 1 · MAJOR 0 · MINOR 3 · INFO 2

______________________________________________________________________

## BLOCKING

### B1 — `if [w]` is not an `Opt` presence test; `w + <float>` on `Opt<Float>` does not compile

- **Doc:** `design/vagent-metaprogramming.md` §8.3 (line 2718) and §9.3 (line 2868); the idiom is
  re-invoked in the §13 change-history entry at line 3869 ("the `if [w] … else` arm covering the
  disengaged read").
- **Stale claim:** §8.3 line 2718 — `if [w] then set_weight(s, w + lr)` with the inline comment
  *"`[w]` is the Opt presence test"*; §9.3 line 2868 —
  `if [w] then set_weight(c, w + 0.1) else set_weight(c, 0.1)` ("else seeds the first record"). Both
  treat `[w]` as the canonical way to test whether an `Opt` read disengaged, and both then do float
  arithmetic on `w`.
- **Correct position:** Three independent facts make the idiom wrong.
  1. `[w]` parses as a **list literal** (`ExprKind::List` / `ListLit`), not an `Opt` test. It emits
     through `emitSequence` (`compiler.cpp:4430–4451`), which materializes a one-element list and
     always succeeds — the guard is unconditionally true, so §9.3's `else` arm is dead code. There
     is no `[opt]` presence-test spelling anywhere in the converged surface; `Opt` presence is
     tested by `opt?`/`opt!` unwraps, `opt != none`, `??` coalescing, or `match`
     (`design/vagent-agent-language.md` P32 forms; the spec's own presence-test example is bare
     `if job`, not `[job]` — `vagent-agent-language.md:3245`).
  1. `let w := weight_of(s)` binds `w: Opt<Float>` — `weight_of(cell: Cell): Opt<Float>`
     (`prelude/meta.vagent:60`) and `let` binds the declared return type nominally with no implicit
     unwrap (P32 made unwrap explicit). So `w` is `Opt<Float>`, not `Float`.
  1. `w + lr` / `w + 0.1` is therefore `Opt<Float> + Float`, which fails the arithmetic gate —
     `require(numeric(left) || left.name == "Duration" || left == unknown, …)`
     (`checker.cpp:2467–2469`; `numeric()` rejects `Opt`). **The examples do not compile.**
- **Suggested fix:** Replace the `[w]` guard with a real `Opt` test and unwrap before arithmetic.
  §8.3 (no else arm — reinforce only when a record exists):
  `if w != none then set_weight(s, w! + lr)` (`!= none` is the established idiom —
  `stdlib/fragment.vagent:66` `head != none`; `!` is the P32 hard unwrap). §9.3 (increment-or-seed):
  `let w := weight_of(c)` then `set_weight(c, (w ?? 0.0) + 0.1)` — `??` coalesces `Opt<Float>` to
  `Float`, giving `0.1` on `none` and `w + 0.1` on `Some`, matching the stated intent in one
  expression. Update the §13 history note at :3869 to match. This is the doc's flagship plasticity
  example; it currently teaches a phantom idiom plus non-compiling arithmetic.

______________________________________________________________________

## MINOR

### m1 — `believes`/`findall`/`for believes` used without naming their phantom status

- **Doc:** §9.2 (lines 2819, 2825), §9.3 (lines 2857, 2859), §6 closed-fragment contract (lines
  1975–1976); also referenced descriptively at :1146, and in the `static`/arena-refusal lists at
  :244 and :947 (those two are correct uses — they name the forms as *refused*).
- **Stale claim:** The §9.2/§9.3 examples use `believes` as the canonical BDI-query syntax —
  `plan cautious for Patrol where believes threat(?t) & t > 0.7` (:2819),
  `learn_where(…, code"believes threat(?t) & t > 0.9")` (:2825), and
  `if believes sees("food","water") & not believes learned_rule("food_water") then` (:2857) plus a
  `code"believes sees(…)"` test fragment (:2859). §6 (:1975–1976) lists `believes`/`findall` reads
  as legal closed-fragment content.
- **Correct position:** `believes`, `findall`, `for believes`, and scalar `believes` are **phantom
  names** — parsed (`parser.cpp:1584–1627`), checker-admitted and typed (`checker.cpp:2960–2983`,
  `Believes`→`unit`, `FindAll`→`list`), but **compiler-refused**: the scalar emitter has no cases
  for them and `ExprKind::ForBelieves` carries an explicit `refuse` (`compiler.cpp:2218–2221`;
  preflight note `:2127`, `:3309`). The doc is *mostly* honest here — §1 states nothing is
  implemented, §4.1's scope note (:525–531) confines the scalar kernel to the scalar subset, and the
  §9 caption (:2906–2908) says §9.2–§9.4 "assume the executor lowering for belief/action bodies —
  §4.1's scope note." What it never says is that these specific names are *deliberately refused
  today* (phantom), a status distinct from merely-unimplemented lowering. `believe` (the host verb)
  at :2861 is legitimate — it is a clause-body verb lowered via `emitSpine` (`decls.cpp:1466`,
  `:2056`), unlike its query sibling `believes`.
- **Suggested fix:** In the §9 caption or §4.1 scope note, name `believes`/`findall`/`for believes`
  explicitly as checker-admitted/compiler-refused phantoms pending the vagent §11.1 executor
  lowering, so a reader implementing incrementally knows these need their `refuse` lifted — not just
  lowering added. Mirrors the a2 i4 recommendation for the sibling docs.

### m2 — §8.3 `on PerceptPair` is a bare top-level handler; `on` is member-only

- **Doc:** §8.3 (line 2712) — `on PerceptPair as p { … }` appears at top level with no enclosing
  `agent`/`behavior`/`skill`.
- **Stale claim:** The example presents a complete handler as if it can stand alone.
- **Correct position:** `on` handlers are **member declarations** — the parser only accepts `on`
  when the declaration context is not `Top` and not `Capacity` (`parser.cpp:839`:
  `if (word("on") && context != Context::Top && context != Context::Capacity)`). A bare top-level
  `on` does not parse as a handler. The body also calls `agent_cell()` and walks
  `cells"$a/+d.synapse"`, both of which presuppose an agent context.
- **Suggested fix:** Wrap the example in `agent <Name> { on PerceptPair as p { … } }` (matching the
  §9.x examples' structure) or add a one-line note that the block is a member body elided for
  brevity.

### m3 — Host-verb-in-member-definition silent-stub constraint is never stated

- **Doc:** §5 (the `code"…"`/`Code` fragment rules, host-verb allow/deny lists around :244,
  :271–273, :528–530) and the `graft_method`/`learn_method` rows of the proposed `std:meta` surface.
- **Stale claim:** By omission — the doc never states that host verbs are **clause-body-only**
  today. M6 (:272–273) correctly allows `believe`/`adopt`/`emit` etc. inside `code"…"` fragments and
  `graft_method`/`learn_method` can install such fragments as methods, implying parity with declared
  `def`s.
- **Correct position:** Host verbs lower through `emitSpine`, which is invoked only on the
  **clause-body** paths — handler/goal clauses (`decls.cpp:1466–1467`) and plan/answer member bodies
  inside a declaration (`decls.cpp:2056–2057`). The `DeclKind::Method`/`DeclKind::Answer` path
  (`decls.cpp:1869–1904`) calls `emitDeclHead` with **no** `emitSpine` and **no** `bodyHasHostVerb`
  guard, so a `def`/`method`/`answer` whose body contains `believe`, `revise`, `forget`, `tell`,
  `await`, `achieve`, `adopt`, or `untell` falls back to a stub head that is not even recorded in
  `image.stubbed` (`decls.cpp:243` only records when `!bodyHasHostVerb`) — a **silent** stub. So
  today a declared member `def` cannot carry a host-verb body, while a `graft_method`-installed
  fragment nominally can — an asymmetry the doc's parity framing glosses over.
- **Suggested fix:** Add one line near the `graft_method` row / M6 noting that declared member
  definitions (`def`/`method`/`answer`) cannot yet express host-verb bodies — they emit silent stub
  heads (`decls.cpp:1869–1904`, no `emitSpine`) — so `graft_method` is currently the only route to a
  host-verb-carrying method, and declared-`def` parity is owed with the same executor lowering.

______________________________________________________________________

## INFO

### i1 — D1/D2/D3/D6/D7 verified clean; no findings

Swept the full document for each decision-set item and found **no violations**:

- **D1/D2 (scan/`?`):** no `is_x`, `in_class`, `scan_class`, `scan_*`, `let res := ?`, `== true`, or
  `!= true`/`!= false` occurrences. The doc contains no scan-fragment content at all, so the
  ambient-scan and Bool-trap rulings are simply not exercised here.
- **D3 (literal dispatch):** no `match`/`|`/Map dispatch prescriptions to check.
- **D4 (`== false`/`!= true`/`!= false` goal traps):** none present; the doc's `where`/`guard`
  conditions are either non-`Bool` (`believes … & …` yields `Unit`, since `Believes`→`unit` at
  `checker.cpp:2974`) or explicit comparisons (`w < static (…)`), consistent with the current
  decl-condition gate (`checker.cpp:1827–1831`).
- **D5 residue:** `bal`, `tab_end`, scalar `believes`, `forget ?var`, and `for believes` do not
  appear in any worked/callable position (only `believes`/`findall`/`for believes` in refusal lists
  and forward-design reads — see m1).
- **D6 (`find`/`upto` generators):** no `find(`/`upto(`/"generator"/"resumable" claims; the many
  `resume` hits are checkpoint/resume, unrelated.
- **D7 (counts/API/placement):** no `OpcodeKind`=68 / `isReservedWord`=69 count claims, no Map
  `.values()`/`.contains()` misuse (the `Map`/`opcodeMap_`/`memoizedOps_` hits are C++ internals,
  not vagent Map calls), no match-arm-separator or `?`-precedence claims. Declaration placement is
  consistent — §9 uses top-level `goal`/`event`/`predicate` and member `plan`/`def`/`var`/`on`
  exactly as D7 allows (`goal`/`plan` top-level *and* member; `predicate`/`event` top-level-only).

### i2 — Clause-rank / belief-store framing is descriptive, not a fate-table contradiction

§8.2's "a goal's `d.clause` rank is a bank of candidate rules" (:2694) describes the **existing**
vagent clause-rank structure that `learn_plan`/`graft_plan` already extend — it is not a proposal
for a unified clause bank or belief store, and the doc makes no Phase-5 / 5.2-dispatch fate-table
claims. `learn_*` is correctly framed as the durable twin of `graft_*` (each graft + its learn
variant), and `clauses_of`/`plan_named`/`symbol_named` usage in §9.3 matches their `std:meta`
signatures (`prelude/meta.vagent:48–52, 83–88`). No action needed; noted so the §6b fate-table check
is on record as performed.

______________________________________________________________________

## Per-document verdict

- **`design/vagent-metaprogramming.md`: NEEDS-REVISION** — one BLOCKING finding: the flagship
  §8.3/§9.3 plasticity examples teach `if [w]` as an `Opt` presence test (it is a list literal —
  always true) and do `Opt<Float> + Float` arithmetic that fails the checker's numeric gate, so the
  code cannot compile. Three MINOR items: phantom `believes`/`findall` names used in worked examples
  without naming their compiler-refused status; a bare top-level `on` handler (§8.3); and the
  unstated member-definition host-verb silent-stub constraint. All other decision-set areas
  (scan/`?`, Bool traps, `find`/`upto`, counts, Map API, declaration placement, clause-bank framing)
  verified clean.
