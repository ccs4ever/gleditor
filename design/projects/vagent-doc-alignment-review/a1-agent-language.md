# A1 — `vagent-agent-language.md` Documentation-Alignment Audit

**Audited document:** `design/vagent-agent-language.md` (~4,028 lines) — the VAgent agent-language
specification (lexical structure, four-tier evaluation, declarations, actions, types, grammar,
lowering, standard modules, worked examples, refused alternatives, release decisions, version
history).

**Decision set audited against:** D1 ambient scan-fragment model (scan builtins `any`, `match`,
`many`, `upto`, `find`, `tab`, `move`, `pos`, `subject` never take a subject argument; frames pushed
only by `s ? expr` / `scan s with {}`; char-class predicates are ambient no-arg goals; `in_class` /
`scan_class` / `scan_*` dropped; `== true` deleted; `?` right operand greedy; query ops read-only;
`many` fails on empty; bare scan fails closed); D2 binary `?` retained alongside `scan … with {}`,
both lower to `Binary "?"`; D3 `match`+`_ =>` for literal/tag/opcode dispatch, `|`/`Map` only for
mutable tables; D4 `def:Bool` iff a Bool value is consumed or C++-bool-oracle parity required;
`== false` / `!= true` / `!= false` are goal traps; D5 `bal`, `tab_end`, `believes`, `findall`,
`for believes`, scalar `believes` are checker-admitted but compiler-refused phantoms, `forget ?var`
marshal-refused; D6 `find`/`upto` first-result-only, no re-choice opcode; D7 `OpcodeKind`=68 (57
non-scan + 11 `Scan*`), `isReservedWord`=69, `goal`/`plan` admitted top-level and as members (only
`Skill`/`Capacity` refuse), predicate/question/event/record top-level-only, Map API =
`get`/`set`/`has`/`keys`/`len` (`values()`/`contains()` absent), match-arm separators `;`/newline,
plan-arm separators `,`/newline, `?` precedence level 2.

**Verification sources** (all under `apps/common/xanadu/vagent/` unless noted): `parser.cpp`,
`checker.cpp`, `compiler.cpp`, `decls.cpp`, `marshal.hpp`, `token.cpp`. Sibling audit
`a2-harmonization.md` was used where it independently verified shared facts (e.g. `std:goal` runtime
exports, `tab_end`/`bal` phantom status, match-arm separators).

**Finding tally:** BLOCKING 8 · MAJOR 7 · MINOR 8 · INFO 12

______________________________________________________________________

## BLOCKING

### B1 — `believes`/`for believes`/`findall` presented as working — phantom per D5

- **Doc:** §3/V7 ruling (line 225, "a list, a range **or a belief query**"); §3 rulings text (line
  284, "belief queries via `believes (...)` over Horn clauses"); §6.1 (lines 764–786 — full
  semantics for `believes`, `for believes`, `findall`, including the clause-copy/choice-point
  lowering description at 782–786); §6.2 (line 800 `succeed when believes position(location)`, line
  824 `plan … where believes battery(?level) & level > reserve_floor`); §8.2 Tier-4 (line 1272);
  §8.9 grammar + notes (lines 1675–1677, 1772–1774); §9.1 cross-walk (lines 1846, 1859 —
  `for believes`/`findall`/`believes` lowering rows describing `#Unify`/`#Choice` walks); §9.3 (line
  1906 "relational unification (`believes`)"); §10.1 beliefs row (line 1970 lists `findall`); §6.6
  (lines 1040–1045 — `for believes` suspension rule and the `findall` snapshot workaround); §12.1
  (lines 2309 `not believes reported(…)`, 2312–2313 two `findall` uses); §12.3 (line 2434
  `succeed when believes`, line 2483 `where believes position(?here) … & believes battery(?level)`);
  §12.6 (line 2805 `for believes` cannot suspend, lines 2904–2925 prose at 2922
  "`believes reading("left", ?v)` succeeds with each matching fact and binds `v`", line 2959
  `succeed when believes ready()`); §13 rationale (line 3463); §18.7 (line 3750 prescribes the
  `for believes` snapshot rewrite).
- **Stale claim:** the relational belief-query family is specified, typed, lowered and exercised as
  working language.
- **Correct position (D5 + source):** the parser and checker admit the syntax
  (`parser.cpp:1584–1591` `for believes`, `1614–1618` `believes … [from …]`, `1620–1628` `findall`;
  `checker.cpp:1962–1964`, `2956–2983`), but the scalar lowering has **no path**:
  `ExprKind::ForBelieves` has an explicit `refuse` and `Believes`/`FindAll` fall into the `default:`
  refuse — "construct is not supported by the scalar lowering iteration" (`compiler.cpp:2218–2224`).
  In condition positions (`where`, `succeed when`, `drop when`, `await`/handler guards) the head
  goes through `emitHead` directly and refuses (`decls.cpp:1851–1860`). The **only** working form is
  `holds believes p(…) [from self]` on goal declarations: `decls.cpp:1702–1849` peels top-level `&`
  conjuncts, marshals each `believes` term via `marshalPatternExpr` (logic variables become
  `?`-wildcards), and lowers scalar remainders as `holdsTest` with captured names as extra params; a
  non-`self` `from` scope is refused (`decls.cpp:1740–1746`). The
  `holds believes … from self & <scalar>` examples at lines 803, 2437 and 2980 are therefore
  **correct and working** — they are the anchor the rest of the document should point to. The
  claimed `#Unify`/`#Choice`-per-clause lowering (lines 782–786, 1846, 1859) does not exist.
- **Suggested fix:** annotate every non-`holds` use as checker-admitted/compiler-refused per D5.
  Rewrite §6.1 to document only `believe`/`forget`/`revise`/`tell`/`untell`/`await`-term/`+event`
  triggers plus `holds believes … [from self]`; delete or mark the `believes`/`for believes`/
  `findall` bullets and the clause-walk lowering paragraph. Mark the §8.9 productions (1675–1677)
  and notes (1772–1774) as parsed-but-unlowered. Correct the §9.1 rows (1846, 1859) to "no lowering
  — refused". Fix the §10.1 beliefs row (1970), the §6.6 suspension/workaround text (1040–1045), the
  §18.7 rewrite advice (3750), the §13 rationale (3463), the V7 invariant (225) and the §2 overview
  (284). Rewrite or annotate every §12 example that uses them (2309, 2312–2313, 2434, 2483, 2922,
  2959).

### B2 — `forget ?var` presented as working — marshal-refused per D5

- **Doc:** §6.1 (line 771 `forget at(self, ?x, ?y)` "removes source `self` from every matching
  fact"); §12.6 (line 2915 `forget reading(c.sensor, ?old)`); §8.9 `TermArg` (line 1725 admits
  `'?' Ident` inside forget's term).
- **Stale claim:** `forget` accepts logic-variable patterns and removes matching facts.
- **Correct position (D5 + source):** `forget`'s operand marshals through `marshalTerm` →
  `marshalTermExpr` (`decls.cpp:1146`; `marshal.hpp:49–113`), which accepts only literals and ground
  `Term`/`Record` trees — `LogicVariable`, `Identifier`, `Field`, `Call` and every other kind
  returns `std::unexpected` ("host-step term argument does not lower"). The failure then degrades to
  a **silent stub segment** — the statement compiles and does nothing (`decls.cpp:1281–1296`). Only
  fully-ground terms work (`forget available("bolt")` at line 3100 is fine). `marshalPatternExpr`
  exists (`marshal.hpp:120–148`) but is used only for `holds believes` conditions and `+event`
  triggers — not for `forget`.
- **Suggested fix:** restrict `forget` examples to ground terms; state explicitly that `?var` forget
  is marshal-refused (a different layer than the `believes` phantom, per D5); consider annotating
  `TermArg`'s `'?' Ident` arm as pattern-only contexts.

### B3 — `tab_end()` phantom scan builtin; `bal` listed without qualification

- **Doc:** §8.3 (line 1360 "`tab_end()` or `tab(subject().len() + 1)` replaces legacy Icon
  `tab(0)`"); §1 prerequisites (line 9 lists vicon §6 scanning functions including `bal`); §12.3
  preamble (line 2371 "`tab`, `match` and `upto` are vicon §6's scanning functions, a
  prerequisite"); §12.6 (lines 2854–2855 "still the specified, unbuilt vicon prerequisite").
- **Stale claim:** `tab_end()` is a working builtin; `bal` is part of the scanning vocabulary;
  scanning is an unbuilt vicon prerequisite.
- **Correct position (D5 + D7 + source):** the checker admits `tab_end`/`bal` under
  `import std:goal` (`checker.cpp:1117`, `1121`) but the compiler's `isBuiltinCall` table
  (`compiler.cpp:307–318`) contains only `tab`, `move`, `match`, `many`, `upto`, `any`, `find`,
  `pos`, `subject` — `tab_end`/`bal` fall through to `refuse` (`compiler.cpp:1696`). The nine real
  builtins lower to `ScanTab`/`ScanMove`/`ScanMatch`/`ScanMany`/`ScanUpto`/`ScanAny`/
  `ScanFind`/`ScanPos`/`ScanSubject` (`compiler.cpp:4230+`), i.e. **vagent scanning is built into
  the vagent compiler**, not an unbuilt vicon prerequisite — the runtime `std:goal` module exports
  only `scan`/`subject`/`pos` host routines (per sibling audit a2), which is presumably what line
  9's "registers only … today" refers to, but that phrasing is easily misread as "scanning is
  unimplemented". (`tab(0)` end-position semantics also work: non-positive targets wrap, per a2's
  `vortex_vm.cpp` note.)
- **Suggested fix:** remove `tab_end()` as a working form (keep `tab(subject().len() + 1)` or
  document `tab(0)` wrap semantics); annotate `bal` as vicon-side/not-registered in vagent; update
  the §1/§12.3/§12.6 status claims to reflect that the nine scan builtins are implemented in the
  vagent compiler while `tab_end`/`bal` remain checker-admitted phantoms.

### B4 — §8.9 expression grammar contradicts §8.4/parser — `?` greediness wrong (D1)

- **Doc:** §8.9 EBNF (lines 1655–1667): `Expr ::= Assign { '&' Assign }`;
  `Assign ::= Scan [ ( ':=' | '<-' ) Assign ]`; `Scan ::= ToExpr [ '?' ToExpr ]`;
  `ToExpr ::= Alt [ 'to' Alt [ 'by' Alt ] ]`; `Alt ::= NotExpr { '|' NotExpr }`;
  `Concat ::= Add { '++' Add }`.
- **Stale claim:** this is presented as *the* grammar.
- **Correct position (D1 + D7 + source):** the parser's precedence table (`parser.cpp:43–75`,
  "pinned to spec §8.4") is Assign(1, right-assoc) > `?`(2, non-assoc) > `|`(3) > `&`(4) > `??`(5)
  > `or`(6) > `and`(7) > comparisons(8) > `to`/`..`(9) > `+ - ++`(10) > `* / %`(11) > unary/postfix.
  > Four concrete divergences: (a) `Expr ::= Assign {'&' Assign}` puts `&` **looser** than
  > `:=`/`<-`, inverting §8.4's level-1-loosest assignment and the parser — `a := b & c` parses as
  > `a := (b & c)`, not `(a := b) & c`; (b) `Scan ::= ToExpr ['?' ToExpr]` gives `?`'s right operand
  > a `ToExpr` that excludes `&`, so `s ? e1 & e2` would parse `(s ? e1) & e2` — **non-greedy**,
  > contradicting §8.4 row 2 (line 1390), §8.4's closing note (line ~1403 `s ? tab(a) & tab(b)` =
  > `s ? (tab(a) & tab(b))`), the §8.11 comparison-table row (line 1826) **and D1's explicit greedy
  > ruling**; the real parser parses the right operand at `Choice` level, which includes `|` and `&`
  > (`parser.cpp:46–48`, `Scan ::= Choice [ '?' Choice ]`); (c) `ToExpr`/`Alt` placement misorders
  > `to`/`by` relative to `|` — real `to`/`..` sit at level 9 inside the comparison operand, so
  > `a | b to c` is `a | (b to c)`, while the EBNF yields `(a | b) to c`; (d) `Concat`/`Add` split
  > makes `++` bind tighter than `+`/`-`, but the parser puts `++` at the same level 10 left-assoc —
  > `a ++ b + c` groups `((a ++ b) + c)`, not `a ++ (b + c)`. The EBNF also **omits** `??`, `or`,
  > `and`, `..`, prefix `not` (present only as `NotExpr` at a different level), the `...` spread
  > unary, `splice`, and `static`.
- **Suggested fix:** rewrite the `Expr`/`Assign`/`Scan`/`ToExpr`/`Alt`/`NotExpr`/`Cmp`/`Concat`/
  `Add` productions to mirror the parser's twelve levels (or replace the EBNF with a
  precedence-climbing description keyed to §8.4); state explicitly that `?`'s right operand is a
  choice-level expression — greedy — so `s ? e1 & e2` = `s ? (e1 & e2)` and that `(c ? is_x()) & y`
  parentheses are required to keep `y` outside the scan frame (D1); add the missing operators and
  contextual forms.

### B5 — Match-arm and plan-arm separators wrong in grammar and examples

- **Doc:** §8.9 (line 1634 `PlanArmList ::= ( PlanArm ( ',' | Sep )* )+`; line 1680
  `MatchExpr ::= 'match' Expr 'with' '{' ( MatchArm ( ',' | Sep )* )* '}'`); examples §9.1 line 1849
  `match e with { p => b, ... }` and §9.3 line 1904
  `match expr with { pat1 => b1, pat2 => b2, _ => b_def }`.
- **Stale claim:** match arms may be comma-separated; plan arms may be `;`-separated.
- **Correct position (D7 + source):** `separators()` accepts only `Newline`/`Semicolon`
  (`parser.cpp:208–210`); match arms separate on `;`/newline **only** — a comma is a syntax error
  (`parser.cpp:1495–1522`). Plan arms separate on `,`/newline **only** — "a ';' between arms is not
  grammar and is not skipped here" (`parser.cpp:783–786`, `825–827`). Additionally, `default` must
  be the terminal arm (`parser.cpp:802–804`), a constraint the doc never states.
- **Suggested fix:** grammar — match arms `{ Sep MatchArm }`-style with `Sep` = `;`|NEWLINE (no
  comma); plan arms `,`|NEWLINE (no `;`); fix the two comma-using match illustrations (1849, 1904)
  to newline/`;` form; document the default-terminal rule.

### B6 — `Opt<T>`-presence idiom stated as working — false semantics; dependent examples broken

- **Doc:** §12.6 line 2995 "`none` is absence, and reading `watch` succeeds only when an id is
  present, so `not watch` tests absence"; line 3245 "The `if job` tests presence: the optional read
  succeeds with an intention id, or fails when absent; it is not a bare Bool condition"; uses at
  line 2457 (`if not charging then charging := adopt KeepCharged(reserve_floor)`), line 2987
  (`if not watch then watch := adopt Enough(3)` — the maintain intention is therefore **never
  adopted**), line 3228 (`if job then { drop job; job := none }`), line 3262
  (`if child then stop child`).
- **Stale claim:** reading an `Opt<T>` variable fails on `none`, so `if`/`not` on it tests presence.
- **Correct position (source):** an `Identifier` read always succeeds — it produces the `Opt` value,
  `none` included (`compiler.cpp:2903–2921` copyValue path; `SoftUnwrap` is the only `none`→`#Fail`
  form, `compiler.cpp:2964–2977`). `not`/`if` gate only `Bool` operands (`compiler.cpp:2953–2961`
  boolGate). So `if not watch` **always fails** (the `adopt` never runs), and `if job`/`if child`
  **always take the then-arm**. The correct presence tests are `x != none` (comparison
  production-test), `x?` goal-unwrap, or `match`. A second latent bug rides the same idiom:
  `drop job` at line 3229 passes `job: Opt<Intention>` where `drop` expects `Intention`
  (`checker.cpp:3107`) — a type error even before the presence logic is fixed; the working shape
  needs an unwrap (`job!`, `job?`, or `match`) before `drop`.
- **Suggested fix:** replace every `if not opt` / `if opt` presence test with a real one
  (`watch != none`, `watch?`, or `match`); delete or correct the false explanatory claims at 2995
  and 3245; note in §8.2/§8.7 that `Opt<T>` reads are total and presence must be tested explicitly.

### B7 — Marshal-restricted verb operands: pervasive stubbed/refused examples (D5-class)

This is the largest single cluster: a whole class of **checker-admitted but compiler-refused or
silently-stubbed** constructs presented as working, the same phantom pattern as D5 but covering the
host-step marshal layer.

- **Mechanism (source):** host verbs lower through `mintHostStep` (`decls.cpp:575–1151`). Its
  operand marshalers accept only literals, ground `Term`/`Record` trees, and named calls:
  `marshalTermExpr` (`marshal.hpp:49–113`) refuses `Identifier`, `LogicVariable`, `Field`, `Call`,
  `Index` and every computed kind; `marshalArg` (`decls.cpp:466–502`) accepts only
  `Integer`/`Float`/`Boolean`/`String`/`Term`/named-`Call`; `marshalGoalCall` (`decls.cpp:509–533`)
  uses `marshalArg` per goal argument. `within` deadlines must be `Duration` **literals**
  (`decls.cpp:838–841`, `967–970`, `1031–1034`). `emit`'s operand must be a bare `Identifier`, a
  `Record` literal, or a **nullary** `Call` — `emit Name(args)` with arguments is refused outright
  (`decls.cpp:1103–1119`), record fields marshal via `marshalTerm` so any variable/field/computed
  value refuses (1124–1128), and `in`/`for` targets must be `Identifier` names — `for workers[i]`
  (Index) or `for t.source` (Field) refuse (1095–1102; comment 1088–1089 "compound/computed target
  expressions still refuse"). `tell`/ `untell` facts marshal via `marshalTerm` (818); `ask` args via
  `marshalTerm` (851); `await`-term via `marshalTerm` (1047); `believe`/`forget`/`revise` via
  `marshalTerm` (1146); `adopt`/`achieve`/`install`/`mount`/`capcall` args via
  `marshalGoalCall`/`marshalCallPayload` → `marshalArg`. **On marshal failure the statement degrades
  to a silent `Unit` stub segment** — the spine and named head land, only the graph is empty; no
  diagnostic (`decls.cpp:1281–1296`, comment: "degrades to a stub segment — M0's refused-body
  semantics"). Separately, **unqualified capacity/effect/skill-method calls are refused** by scalar
  call resolution — "scalar lowering resolves calls only against member `def`s and stdlib imports"
  (`compiler.cpp:1664–1699`) — even though the checker resolves them through `uses`
  (`checker.cpp:1017–1033`). The `methods` callsite table holds only the **agent's own** member
  `def`s (`decls.cpp:1597–1602`), and it is explicitly nulled inside `skill`/`behavior` member walks
  — "Skill members dispatch through `S.m` capcall — the flat-name `methods` table is the agent's own
  and must not resolve here" (`decls.cpp:2016–2019`; same for `Behavior`, `decls.cpp:2104–2107`).
  Only the qualified `Cap.m` Field-callee form reaches `isCapacityCall` (`decls.cpp:319–327`, base
  must be a declared/imported capacity) and then only as a hoisted verb statement/`:=`/`let` RHS
  (`decls.cpp:415–430`, `682–722`) — never nested in an expression, and its arguments still go
  through `marshalArg` (literals/named calls only). `spawn` marshals **only** the agent name and
  `in`-scope — call arguments are never marshaled and are silently dropped (`decls.cpp:898–919`; the
  callee `Identifier` alone is read at 905–906 and `field("name", …)`/`field("scope", …)` at
  917–919). `spawn` nested inside an expression (e.g. a list literal) is refused by preflight
  (`compiler.cpp:2222–2224`). Finally, whole library surfaces have **no compiler lowering at all**:
  `std:agent` builtins `text`, `intentions`, `is_maintain`, `restorers`, `members`, `children`
  (§10.1 line 1973); pseudo-capacities `Schedules`, `Clock`, `Accepts`, `Logging`
  (checker-registered at `checker.cpp:1090–1102`, absent from every compiler table); `std:io`
  (`read_file`, `read_stdin`, `print`, `eprint`) and `std:env` (`args`, `get_var`) (§10.2–10.3);
  `spawn image(root, grant)` (see B8).
- **Doc occurrences (all verified against the marshal rules above):**
  - §6.2 (lines 837, 850, 853, 856): `emit DeliveryDelayed(pkg.id)`, `emit KeywordFound(t)`,
    `emit IdentifierFound(t)`, `emit UnknownToken(tok)` — Call-form emit with arguments → refused.
  - §8.5 (lines 1445–1448): `emit TargetLogged{target: occurrence.target_id}`,
    `emit Relocated{x: x, y: y}` — variable/field record values → stub. (Same idiom at line 1190:
    `on Battery as b { revise battery(b.level) }` — `Field` argument → stub.)
  - §7.1 (line 1134): `ask a.stock(item)` — variable argument → stub.
  - §12.1 (lines 2287–2314): `emit PartitionResult{…: t.query_id, …: scan_partition(…)}`
    `for t.source` (2287–2289 — `Field` record values, a `Call` value, and a non-Identifier
    for-target in one statement); `text(index)` inside `scan_partition` (2291, absent builtin);
    `believe pending(q.query_id)` (2303), `believe reported(r.query_id, r.partition)` (2310),
    `believe hit(r.query_id, h)` (2311), `forget pending(r.query_id)` (2314),
    `emit SearchCompleted{…findall…}` (2313) — `Field`/`Identifier`/phantom-call operands → stub or
    refuse; `for workers[i]` (2305) non-Identifier emit target; `*findall` (2312, see M3/B1);
    `spawn Worker()` nested in a list literal inside `:=` (2299, expression-position spawn →
    refused).
  - §12.2 (lines 2326–2357 — the dynamic-skill-swap showcase): `emit Payload{data: data}` /
    `emit SealedPayload{key_id: key_id, data: data}` inside `skill Loopback`/`skill Sealed`
    `send_payload` defs (2338, 2342 — `Identifier` field values → stub); the dispatch call
    `send_payload(o.recipient, o.content)` inside `behavior Reporter`'s handler (2348) is
    **unqualified** — `send_payload` is a *skill member* def, not an agent member def, so it is
    absent from the `methods` table (which holds only the agent's own defs, `decls.cpp:1597–1602`,
    and is nulled inside behavior/skill walks anyway, `decls.cpp:2018`/`2107`) and from
    `bareStdlibCall` → scalar refuse; even the qualified `Transport.send_payload(…)` spelling would
    reach `isCapacityCall` only at statement position, and its `o.recipient`/`o.content` `Field`
    arguments fail `marshalArg` → stub; `install Sealed(key_id)` (2357) variable argument → stub.
  - §12.3 (lines 2374–2496): `Schedules.periodic(heartbeat, Heartbeat{})` (pseudo-capacity + record
    arg); every `emit …{…: var}` (2452, 2464, 2476, 2479); `revise position(p.at)` /
    `revise battery(b.level)` field args (2454, 2456); `adopt KeepCharged(reserve_floor)` /
    `adopt Survey(m.target_id, m.location)` variable/field args (2457, 2467);
    `achieve Reach(location)` parameter argument (2470); unqualified `halt()`, `spectra(target_id)`,
    `drill_core(target_id)`, `follow(route)`, `dock()`, `direct`/`ridge`/`cost` calls — the latter
    also nested inside `&`/`|` expressions where even `Cap.m` could not reach (2461–2493);
    `await position(location) within settle` and `await battery(?level) … within settle` —
    variable/logic-variable terms **and** non-literal deadlines (2489, 2494);
    `install TerrainPlanner(leg_cost)` (2445); `intentions()`, `is_maintain(i)`, `restorers(i)`
    (2462–2463).
  - §12.4 (lines 2558–2582): `tell parent delivered(order_id)` variable term;
    `adopt Handle(o.order_id, o.item, o.count)` field args;
    `ask warehouse.stock(item) within deadline` and `achieve Fetch(…) by courier within deadline`
    and `await delivered(order_id) within deadline` — variable args **and** non-literal `within`
    (see also B8 for `spawn Warehouse(units)`).
  - §12.5 (lines 2616, 2628): `members(inner)`, `Clock.now()` — absent surfaces.
  - §12.6 (disclaimer at 2693 mitigates but does not fix): 2801 `!xs` generation (see M3); 2913
    `revise reading(s.sensor, s.value)`, 2915 `forget reading(c.sensor, ?old)`; 3010
    `believe ready(r.job_id)`, 3012–3013
    `adopt WaitForFact(s.job_id)`/`adopt WaitForEvent(s.job_id)`; 3015
    `await ready(job_id) within 2s`; 3043 `spawn Seller(7)` (see B8); 3128 unqualified
    `set_level(3)` effect call; 3257 `Logging.info`; 3278–3311 `import std:io`,
    `read_file`/`print`/`eprint`, `text(d.version)`, `promote(image_root, none)` (arity — see M6);
    3338–3350 `let Const{val: ?v}`/`achieve Evaluate(l)` (see M5); 3375–3390 `text(val)`,
    `Logging.info` (see M4/M6).
  - §10.1 (lines 1970, 1972–1973): `findall`, `Schedules`, `Clock`, `Accepts`, `Logging`,
    `intentions`, `is_maintain`, `restorers`, `members`, `children`, `text` rows presented as
    available; §10.2–10.3 present `std:io`/`std:env` signatures as available.
- **Correct position:** per the marshal rules and module tables above, every listed use either (a)
  fails scalar lowering with a diagnostic (unqualified calls, expression-position spawn,
  `emit Name(args)`), (b) degrades to a silent stub segment that compiles but does nothing
  (variable-bearing verb operands, non-literal `within`, field/computed emit values, `Cap.m` calls
  with non-literal args), or (c) names a function with no lowering at all (`text`, `intentions`,
  `is_maintain`, `restorers`, `members`, `children`, `Schedules.*`, `Clock.*`, `Accepts.*`,
  `Logging.*`, `std:io`, `std:env`). The §12.6 disclaimer ("specification examples, not programs
  verified by a built vagent compiler", line 2693) covers only §12.6; §12.1–§12.5 carry no such
  hedge and are presented as the language's semantics.
- **Suggested fix:** (1) add an explicit "marshal discipline" note wherever verbs are introduced:
  verb operands must be literals, ground terms, or named calls; `within` deadlines must be duration
  literals; capacity/effect calls require `Cap.m` qualification with literal args;
  `emit`/`tell`/`await`/`adopt`/`achieve`/`install`/`mount` cannot carry variable or computed
  arguments in the current lowering; (2) annotate every affected example and §10 row as
  checker-admitted-but-unlowered, or rewrite to literal/ground forms where the semantics allow (e.g.
  `emit E{n: 1}` works; `emit E{n: samples}` does not); (3) either implement the missing surfaces or
  mark them deferred in §10; (4) strongly consider making the stub degradation a loud diagnostic —
  silent no-ops are the most misleading possible failure mode for a spec audience.

### B8 — `spawn A(args)` drops arguments; `spawn image` unimplemented

- **Doc:** §8.6 (lines 1470–1471 `spawn A(args) [in s]` → `Agent`, `spawn image(root, grant)`); §7.1
  (line 1094 actions-table row; lines 1100–1110 `### Dynamic Image Spawning` with
  `let pid1 := spawn image(graphRoot, grant)!` at 1107 — spawn inside a `let` RHS **and**
  `!`-unwrapped, i.e. expression position); §9.1 lowering row (line 1861 — "`spawn A(args)` … outbox
  entry **with parameters**", contradicted by the implementation); §12.1 (line 2299
  `[spawn Worker() in inner]` inside a list literal); §12.4 (line 2567 `spawn Warehouse(units)`);
  §12.6 (line 3043 `spawn Seller(7)`, lines 3261/3300 `spawn Child()`/`spawn Worker()`).
- **Stale claim:** `spawn` passes declared parameters to the child; `spawn image` instantiates from
  an in-arena `Cell` or `MicroVersion`.
- **Correct position (source):** the `Spawn` host-step marshals only `name` and `scope`
  (`decls.cpp:898–919`) — the `ArgList` children are **never marshaled**, so
  `spawn Warehouse(units)` and `spawn Seller(7)` spawn the agent **without its parameters,
  silently** (no diagnostic; `answer stock` then reads an unbound `units`). For
  `spawn image(root, grant)`, the first child is the `Identifier` `"image"`, so the lowering records
  `name = "image"`, drops `root`/`grant`, and never maps the `as`/`with` clauses — the detailed
  §7.1/§5.x `spawn image` pipeline (validate → promote → ImageCache → cooperative wake) has no
  lowering path at all. `spawn` nested inside an expression is refused by preflight
  (`compiler.cpp:2222–2224`), so the §12.1 list-append idiom fails to compile.
- **Suggested fix:** state plainly that spawn arguments are not yet marshaled (children get
  parameters only via the launcher's capability path, §8.8/`vagent run`), rewrite examples to
  nullary spawns or mark parameter passing deferred; mark `spawn image` as specified-but- unlowered
  (its §7.1/§5.x description is design intent, not landed behavior); fix or annotate the §12.1
  in-expression spawn.

______________________________________________________________________

## MAJOR

### M1 — `and`/`or` applied to comparisons — type error per the document's own Tier rules

- **Doc:** §6.2 multi-arm plan example (lines 830, 833):
  `where pkg.weight <= 5 and drone_available() =>`, `where pkg.weight > 5 and truck_available() =>`.
- **Stale claim:** `and` composes a comparison with a call in a plan-arm guard.
- **Correct position (§8.2/§8.4 + source):** `<=` "produces `b` or fails" (line 1276) — i.e. it
  yields the right operand's value (`5`, an `Int`), not a `Bool`; Tier-2 `and`/`or` operate on
  `Bool` values eagerly (`#BOOL_AND`/`#BOOL_OR`, lines 1270, 2457–2459 checker).
  `pkg.weight <= 5 and drone_available()` is therefore an `Int and Bool` type error;
  `drone_available()` / `truck_available()` are also undeclared. The goal-directed spelling is `&`.
- **Suggested fix:** rewrite the arms as `where pkg.weight <= 5 & drone_available() =>` (or
  introduce the predicates and use `&`).

### M2 — `<-` reversible-assignment example misparses under §8.4 precedence

- **Doc:** §12.6 (lines 2770–2771):
  `let chosen := (budget <- 1 & budget > 2 & "first") | (budget <- 3 & "second")` with narrative
  "The first arm changes `budget` to 1, then its comparison fails. Backtracking restores 5 before
  the second arm runs."
- **Stale claim:** each `<-` binds just its immediate right operand, so the `&` chains sequence per
  arm.
- **Correct position (§8.4 + parser):** `:=`/`<-` are level 1 — the **loosest** operators,
  right-associative (`parser.cpp:61–63`; §8.4 line 1389 "Assignment (Lowest)").
  `budget <- 1 & budget > 2 & "first"` parses as `budget <- (1 & budget > 2 & "first")` — the `<-`
  right operand is the whole `&` chain, which yields `"first"`, so `budget: Int` is assigned a `Str`
  → type error; the described per-arm sequencing never occurs. (The document's own §8.9 EBNF would
  parse it as intended — see B4 — but §8.4 and the parser agree on the real grouping.)
- **Suggested fix:** parenthesize each assignment:
  `((budget <- 1) & (budget > 2) & "first") | ((budget <- 3) & "second")`.

### M3 — `*e` "length" operator and `!e` List/Str generation — checker-admitted, compiler-refused

- **Doc:** §8.4 level 12 (line 1400 "`*e` length"); §8.2 (lines 1298–1302 prefix `!e` "generation /
  force-unwrap" on `Opt`/`List`/`Str`, example `let x := !xs`); §12.5-area (line 2801 "`!xs` instead
  generates individual values"); §12.1 (line 2312 `*findall(?p, …)`).
- **Stale claim:** `*e` computes length/size; `!e` generates elements.
- **Correct position (source):** the checker types `*` as size over `List`/`Map`/`Str`
  (`checker.cpp:2321–2327`) and `!` generation over `Opt`/`Str`/`List` (`checker.cpp:2337–2348`),
  but the compiler's scalar preflight supports **only** unary `-`, `not`, `?`, `!` — and for `?`/`!`
  requires an `Opt` operand (`compiler.cpp:977–1006`, specifically 984–992 "unwrap '?'/ '!' requires
  an Opt operand"). So `*e`, `!list`, `!str` all refuse → phantom per the D5-class rule; `*findall`
  is doubly dead (phantom operator + phantom `findall`, B1).
- **Suggested fix:** remove `*e` and the List/Str arms of `!e` generation, or mark them
  checker-admitted/compiler-refused; fix the §12.1 `*findall` count idiom (needs both a working
  `findall` and a working cardinality operator — neither exists).

### M4 — `Map { "x" => 10 }` uses the match-arm arrow, not the map-entry colon

- **Doc:** §12.6 P37 example (line 3375):
  `var table: Map<Str, Int> := Map { "x" => 10, "y" => 20 }`.
- **Stale claim:** `=>` separates map entries.
- **Correct position (source + doc's own grammar):** map literals require `Map { key: val, … }` with
  `:` entries (`parser.cpp:1524–1545` `expect(TokenKind::Colon, "':' after map key")`; the doc's own
  §8.7 line 1519 and §8.9 `MapEntry ::= Expr ':' Expr` line 1720 agree). `=>` is the match/plan-arm
  arrow — the example is a syntax error as written.
- **Suggested fix:** `Map { "x": 10, "y": 20 }`.

### M5 — P36 example uses unsupported `type`/`is`/else-less `let`

- **Doc:** §12.6 (lines 3323–3356): `type Expr := Const | Add` (3329); `where e is Const =>` /
  `where e is Add =>` (3337, 3341); `let Const{val: ?v} := e` with no `else` (3338).
- **Stale claim:** union `type` declarations, an `is` type-test operator, and `else`-less refutable
  `let` are language features.
- **Correct position (source + doc's own rules):** there is no `type` production — `TopDecl` (doc
  lines 1590–1591) enumerates only event/record/predicate/question/capacity/skill/behavior/
  agent/goal/plan declarations with no type-declaration arm, `type` is not a reserved or contextual
  keyword, and `is` is not an operator — all three are parse errors. The doc's own §8.9 note (lines
  1742–1743) requires `else` on refutable lets, checked by `E313`; `Const{val: ?v}` is refutable.
  (`match e with { Add{left: ?l, right: ?r} => … }` at 3343–3348 is at least syntactically
  plausible, and `achieve Evaluate(l)`/`(r)` would additionally stub per B7.)
- **Suggested fix:** rewrite the example with supported constructs — e.g. `record`/`enum`-free
  dispatch via `match` on record fields or `case` plan arms over goal parameters — or mark the
  snippet illustrative-only pending `type`/`is` support.

### M6 — §10.4/§10.5/§10.6 standard-module signatures diverge from the registered module table

- **Doc:** §10.4 (lines 2016–2023)
  `promote(root: Cell, budget: Opt<Int>): Result<MicroVersion, ZigzagError>`; §10.5 (lines
  2038–2042) `set(map, key, val, marks)` four-arg signature and no `create`; §10.6 (lines 2073–2088)
  `branch(v): Str`, `heads(): Map<Str, MicroVersion>`, `latest(): MicroVersion`,
  `parse(s): Opt<MicroVersion>`, `head(branch: Str)`.
- **Stale claim:** these are the module signatures.
- **Correct position (source, `compiler.cpp:329–460` moduleCall/bareStdlibCall tables):**
  `std:zigzag/promote` is **arity 1 → `Cell`** (doc: 2 args → `Result`) — the §12.6 use
  `promote(image_root, none)` (line 3290) and the `let Ok(?ver) :=` pattern (3290–3293) fail on both
  arity and result type; `std:map/set` is **arity 3** (doc's own note at 2049–2051 correctly says
  `marks` is lowering-computed, but the signature line still shows it as a user parameter);
  `std:map/create` exists (arity 0) but is undocumented; `std:hypertime/branch` is **arity 3 →
  `MicroVersion`** (doc: 1 arg → `Str` — arity *and* type differ); `heads()` returns
  **`List<MicroVersion>`** (doc: `Map<Str, MicroVersion>`); `latest` is **arity 1** (doc: 0 args);
  `parse` returns **`MicroVersion`**, not `Opt<MicroVersion>`; `head` arity 1 matches but the `Str`
  parameter type is unverifiable from the table; zigzag exports `follow`, `set_link`, `int_of`,
  `step`, `insert`, `unlink`, `link`, `delete`, `clone_chain`, `duplicate` are implemented but
  undocumented.
- **Suggested fix:** regenerate the §10.4–10.6 signature blocks from the module table; keep the
  `marks` explanation but drop it from the user-facing signature; add `create` and the missing
  zigzag exports (or mark them deferred); correct `branch`/`heads`/`latest`/`parse` signatures.

### M7 — Unqualified capacity/effect/skill-method calls refused at lowering

- **Doc:** §8.5 name-resolution rule (lines 1455–1457: "Name resolution for a bare call: the agent's
  or behavior's own `def`s, then methods of used capacities (qualified as `Navigation.move(...)`
  when two define the name), then `std:agent` functions and capacities, which every agent uses
  without declaring them"); uses at §12.2 line 2348 `send_payload(o.recipient, o.content)`; §12.3
  lines 2461 `halt()`, 2474 `spectra(target_id)`, 2477 `drill_core(target_id)`, 2484–2488
  `direct`/`ridge`/`cost`/`follow(route)`, 2493 `dock()`; §12.6 lines 3112–3138 (`uses Lamp` +
  unqualified `set_level(3)` inside `plan light`, 3128).
- **Stale claim:** bare capacity-method calls resolve through `uses` and work unqualified — §12.2's
  whole dynamic-skill-swap mechanism and §12.6's native-effect example depend on it.
- **Correct position (source):** the checker does resolve unqualified calls through `uses`
  (`checker.cpp:1017–1033`, reporting ambiguity → qualify), so these calls **type-check**; but
  scalar call resolution accepts only member `def`s and stdlib imports (`compiler.cpp:1664–1699`),
  and the `methods` table holds only the **agent's own** member defs (`decls.cpp:1597–1602`) —
  nulled outright inside `skill`/`behavior` member walks (`decls.cpp:2016–2019`, `2104–2107`, "Skill
  members dispatch through `S.m` capcall"). So `send_payload` — a `skill Loopback`/`skill Sealed`
  member — can never resolve from `behavior Reporter`'s handler, and
  `set_level`/`halt`/`spectra`/`dock`/`direct`/`ridge`/`cost`/ `follow` — capacity/effect methods —
  cannot resolve unqualified anywhere: a checker-admitted/compiler-refused phantom of exactly the D5
  class. `isCapacityCall` requires the qualified `Cap.m` Field-callee form (`decls.cpp:319–327`)
  **and** only fires at statement/`:=`/`let`-RHS position (`decls.cpp:415–430`, `682–722`) — `Cap.m`
  nested inside `&`/ `|`/call arguments (the §12.3 route expression) has no lowering path either,
  and its arguments must still be literals/named calls (`marshalArg`, `decls.cpp:466–502`). The
  intended dispatch machinery (`+d.capacity`/`+d.uses` ranks → `capcall`/`effectcall`,
  `decls.cpp:129–154`, `682–722`, `1875–1934`, `2016`) exists but is reachable only through the
  narrow qualified verb-statement path.
- **Suggested fix:** qualify every capacity/effect call in the examples (`Lamp.set_level(3)`,
  `Mobility.halt()`, `Science.spectra(target_id)`, `Transport.send_payload(…)`) **and** restrict
  arguments to literals or named calls, or mark the unqualified form as refused pending
  call-resolution work; reconcile §8.5's name-resolution rule with what the lowering actually
  accepts — as written it promises a resolution order the compiler does not implement.

______________________________________________________________________

## MINOR

### m1 — Scan "unbuilt vicon prerequisite" status claims are stale

- **Doc:** §1 (line 9 "`std:goal` registers only `scan`, `subject` and `pos` today"), §12.3 preamble
  (~line 2371), §12.6 (lines 2854–2855).
- **Stale claim:** scanning functions are an unbuilt prerequisite.
- **Correct position:** nine scan builtins are implemented in the vagent compiler
  (`compiler.cpp:307–318`, `4230+`; `OpcodeKind::Scan*` per D7); only `tab_end`/`bal` are phantoms
  (B3). The runtime `std:goal` module exports only `scan`/`subject`/`pos` host routines (per a2), so
  line 9's phrasing is defensible about *runtime exports* but misleading about *language support*.
- **Suggested fix:** distinguish "checker-admitted names" vs "compiler-lowered builtins" vs "runtime
  `std:goal` exports"; state that the nine scan builtins lower to `Scan*` opcodes today.

### m2 — `not` precedence: §8.4 level-12 placement vs comparison-level binding

- **Doc:** §8.4 table (line 1400 lists `not` among level-12 unary operators).
- **Stale claim:** `not` binds at unary level.
- **Correct position:** the parser binds `not`'s operand at comparison level — operand minimum
  precedence 8 (`parser.cpp:1244–1252`, comment at 1248–1251), so `not x == 2 | 3` is
  `(not (x == 2)) | 3`; §8.9's `NotExpr ::= 'not' NotExpr | Cmp` (line 1660) agrees, and §8.2's own
  example (line 1283 `not flag` = `not (flag == true)`) assumes the comparison-grabbing reading.
  Only the §8.4 table row is wrong.
- **Suggested fix:** move `not` out of the level-12 row into a note ("binds at the comparison
  level") or give it its own level between `and`(7) and comparisons(8).

### m3 — `byte_at` is a deliberate 0-based exception to universal 1-based indexing — undocumented

- **Doc:** §8.3 "Universal 1-Based Indexing" (lines 1318–1360) and §10.1
  `byte_at(s: Str, i: Int): Opt<Int>` (line 1974) never mention the exception.
- **Correct position (source):** `byte_at(s, i)` is explicitly "the P12 0-based primitive — `none`
  outside \[0, size)", bridged to the VM's 1-based `ByteAt` by clamping and shifting
  (`compiler.cpp:4151–4156`). Every other collection/string index is 1-based (P31).
- **Suggested fix:** footnote `byte_at`'s 0-based domain in §8.3 or §10.1 so the "universal" claim
  isn't read as covering it.

### m4 — `for` grammar: `Pattern 'in'` over-admitted; `(k,v)` form undocumented

- **Doc:** §8.9 (line 1675
  `'for' ( Ident 'in' Expr | Pattern 'in' Expr | 'believes' Term ) 'do' Expr`).
- **Correct position (source):** the parser accepts `for Ident in`, `for (name, name) in`
  destructuring (exactly two names — `parser.cpp:1594–1603`, with `Expr::names` driving key/value or
  element binding at `compiler.cpp:2196–2212`), and `for believes` — **not** a general
  `Pattern 'in'`. The doc's `Pattern 'in'` arm over-admits (e.g. `for [a,b] in`, `for ?x in` do not
  parse), and the implemented `(k, v)` form is undocumented.
- **Suggested fix:** grammar →
  `'for' ( Ident 'in' Expr | '(' Ident ',' Ident ')' 'in' Expr | 'believes' Term ) 'do' Expr`;
  document the two-name destructuring (and that `for believes` is parser-admitted but unlowered —
  B1).

### m5 — `default` plan arm must be terminal — undocumented constraint

- **Doc:** §8.9 `DefaultArm`/`PlanArmList` (lines 1634–1638) and §9.4 example (1924–1929) place
  `default` last but never state the requirement.
- **Correct position (source):** after a `default` arm the parser requires `}` — "'default' arm must
  be the terminal arm in a multi-arm plan" (`parser.cpp:802–804`).
- **Suggested fix:** note the constraint in §8.9/§9.4.

### m6 — Contextual keywords `splice`, `static`, `scan` undocumented

- **Doc:** §8.1 keyword lists (lines 1245–1258) and §8.9 grammar omit them.
- **Correct position (source):** `splice` and `static` are contextual prefix forms the parser
  recognizes by word (`parser.cpp:1630–1663`, producing `ExprKind::Splice`/`Static` — used by the
  metacircular stdlib sources); `scan … with` is a `Primary` form in the grammar (doc line 1672) and
  a parser `word("scan")` check, but `scan` is absent from the contextual reserved-word list.
  (`image` in `spawn image` and the `code"…"`/`cells"…"` string prefixes are name/prefix
  conventions, not parser keywords — `image` parses as an ordinary `Identifier` callee that the
  lowering special-cases, and `cells"…"` is documented at line 1541 — so they need no keyword
  entry.)
- **Suggested fix:** add `splice`, `static`, `scan` to the contextual reserved-word list with their
  positions.

### m7 — `opt.unwrap()` method-call spelling has no lowering

- **Doc:** §8.7 (line 1509 "`opt!` / `opt.unwrap()`").
- **Correct position:** the parser produces `HardUnwrap` only for postfix `!`; `.unwrap()` is an
  ordinary method call that resolves against member `def`s/stdlib — there is no `unwrap` export — so
  `opt.unwrap()` refuses. Only `opt!` works.
- **Suggested fix:** drop `.unwrap()` or mark it unimplemented.

### m8 — Maturity/status claims are stale relative to the in-tree compiler

- **Doc:** §17 comparison (line 3581 "source frontend built; Vortex compiler and actor executor
  remain unbuilt"; line 3583 "no executable agent runtime yet"); §1 status row (line 6 "Stages 0–7
  of the metacircular compiler pipeline … in progress") and lines 73–77 ("The source frontend … are
  implemented and tested as an iteration … Stages 0–7 of the metacircular compiler pipeline and
  eleven foundational stdlib modules are implemented in sovereign `.vagent`").
- **Stale claim:** the compiler is unbuilt — contradicted both by the in-tree `compiler.cpp`/
  `decls.cpp` lowering and by the document's own §1 status text.
- **Correct position:** `compiler.cpp` (4,730 lines) and `decls.cpp` (2,549 lines) implement
  parsing→checking→lowering to `OpcodeKind` programs today, including fragments, host steps, spine
  emission and the `Scan*`/`#MAP_*`/`#HYPER_*`/`#ZZ_*`/`#BOOL_*`/`#OPT_*` host ops; what remains
  unbuilt is the *executor/adapter* runtime and several surfaces catalogued in B7/M6. (Per audit
  guidance, "unbuilt" claims aren't automatically discrepancies — but this one contradicts landed
  code.)
- **Suggested fix:** restate maturity precisely: "surface frontend + scalar/fragment lowering built;
  actor executor, adapter, and the phantom surfaces of §10 remain unbuilt."

______________________________________________________________________

## INFO

### i1 — Reserved-word list matches `isReservedWord` exactly (69 words)

Doc §8.1 (lines 1248–1252) lists the same 69 words as `token.cpp:9–77` (verified count). The 16-word
contextual list (1255–1257) is consistent with the parser's contextual keywords — see m6 for the
four omissions.

### i2 — No opcode/reserved-word count claims to contradict D7

The document never states `OpcodeKind`=68 or `isReservedWord`=69 counts; nothing contradicts D7.
(`P1`'s `#ChoiceDepth` is described as "appended after `Cut`", consistent with the landed enum.)

### i3 — `goal`/`plan` declaration placement is aligned with D7

Doc grammar `Member ::= … | GoalDecl | PlanDecl` (line 1615) and `TopDecl` including both (1591)
match the parser (`parser.cpp:853–856` — refused only inside `Skill`/`Capacity`) and the lowering
(`decls.cpp:2113–2127` behavior-member goals, `2138+` plans). No finding.

### i4 — Binary `?` and `scan … with {}` both retained — D2 aligned

`scan subject with { … }` parses to `Binary "?"` (`parser.cpp:1553–1562`), matching the doc's §8.9
`Primary` arm (line 1672) and the §8.9/§8.11/§9.1 notes; no proposal to remove `?` appears. The
grammar's *precedence* for `?` is wrong (B4) but the operator's existence/dual form is correct.

### i5 — `?` greediness correct in prose and precedence table; wrong only in §8.9 EBNF

§8.4 row 2 (line 1390), §8.4's closing note (line ~1403) and the §8.11 comparison-table row (line
1826\) all state the greedy reading `s ? e1 & e2` = `s ? (e1 & e2)` — consistent with D1 and the
parser's `Choice`-level right operand. Only the EBNF (B4) contradicts them.

### i6 — Scan examples use the ambient-frame model correctly (D1)

The only scan uses — `reading ? (tab(match("SPEC:")) & tab(upto(";")))` (line 2475) and
`p.text ? (tab(match("ID:")) & tab(upto(";")))` (line 2842) — pass pattern/position arguments only,
no subject argument, matching D1's "never take a subject argument" and the checker's signatures
(`tab`/`move` `{Int}→Str`; `match`/`many`/`upto`/`any`/`find` `{Str}→Int`; `subject`/`pos` `{}→…`,
`checker.cpp:1115–1123`). `pos()`/`subject()` appear only as no-arg queries (1745–1746, 1826, 1876).
No `in_class`/`scan_class`/`scan_*` helper forms or charset-predicate idioms are taught anywhere —
nothing stale to remove on that front.

### i7 — `pos()`/`subject()` ambient-query claims consistent with D1

§9.1 cross-walk row (line 1876) describes `scan … with`/`s ? e` as setting scanner state
(`subject()`, `pos() = 1`), evaluating, and restoring — the ambient-frame model; `pos` starts at 1,
consistent with 1-based indexing. (Compiler keeps a dead 1-arg `pos` preflight path,
`compiler.cpp:1645–1662`, unreachable because the checker types `pos` as `{}`→`Int` — the doc is
correctly silent.)

### i8 — No goal-context `== true`/`!= false` traps taught; gate text accurate

The only comparison-literal uses are *descriptions* of the truthiness gate (lines 1281–1290,
2733–2738 — "`if flag` behaves as `if flag == true`"), which accurately state that the gate applies
only when the outermost operator is not a comparison, and the safe guard-position use
`sealed == false` (lines 2356, 2365–2366), which the doc correctly explains ("accepted by the `Bool`
rule because its outermost operator is a comparison"). Per D4 the trap is consuming the comparison's
*produced value* (`false`) as a `Bool` — in `where`/`if` condition position only success/failure
matters, so this usage is sound. No `c ? is_x() == true`-style traps appear.

### i9 — `find`/`upto`/`many` generator semantics: no stale resumability claims (D6)

The document never claims `find`/`upto` resume or re-choose; the only generator language (§17 line
3577 "goal-directed generators", §8.2 `|`/scan semantics) concerns within-statement choice points,
which V13 correctly bounds. Coverage gap rather than error: the doc is silent on first-result-only
semantics, `many`'s empty-run failure, and bare-scan-fails-closed (D1/D6) — worth adding, not
correcting.

### i10 — Map API claims consistent; no `values()`/`contains()` anywhere

§10.5's prose uses `get`/`set`/`has`/`keys`/`len`/subscript forms matching the module table
(`values()`/`contains()` are never claimed — D7 aligned). The signature-level divergences are
tracked in M6, not here.

### i11 — `holds believes … from self` examples are the working anchor

Lines 803, 2437, 2980 all use `holds believes p(…) from self [& scalar]` — exactly the form
`decls.cpp:1702–1849` lowers (peel + `marshalPatternExpr` + captured-param `holdsTest`;
`from self`/`from 0` allowed, remote `from` refused). These are correct as written and should be the
template for fixing B1.

### i12 — `+event` triggers, `await … where` guards, var-arg stdlib calls work

`on +reading(?sensor, ?value)` (line 2914), `on +at(?who, ?x, ?y) where who == self` (1447),
`await Ready as r where r.job_id == job_id within 2s` (line 3017), and stdlib/module calls like
`has(table, l.name)`, `lca(c.a, c.b)`, `depth(c.a)` evaluate arguments as ordinary scalars — unlike
verb operands they are **not** marshal-restricted, so these uses are consistent with the
implementation. (The SymbolTable/HistoryAuditor examples break only on `text()`/`Logging.info` — B7
— and the `Map { => }` literal — M4.)

______________________________________________________________________

## Per-section summary

| Section                              | Status                                                                                                                    |
| ------------------------------------ | ------------------------------------------------------------------------------------------------------------------------- |
| §1–§3 (status, glossary, rulings)    | B1 (belief-query claims at 225, 284), B3 (line 9), m8                                                                     |
| §4–§5 (actor model, arena structure) | no language-surface discrepancies found                                                                                   |
| §6 Deliberation                      | B1 (764–786, 800, 824), B2 (771), B7-context (837–856), m1-adjacent                                                       |
| §7 Communication                     | B7 (1134), B8 (1094, 1100–1110 spawn image), i12                                                                          |
| §8 Surface language                  | B3 (1360), B4 (1655–1667, 1826), B5 (1634, 1680), B6-related gate text OK, m2, m4, m5, m6, m7, i1, i4, i5, i6, i7, i8     |
| §9 Lowering                          | B1 (1846, 1859, 1906), B5 (1849, 1904), B8 (1861), i11                                                                    |
| §10 Standard modules                 | B1 (1970), B7 (1972–1973, §10.2–10.3), M6 (§10.4–10.6), m3                                                                |
| §11 C++ core                         | no language-surface discrepancies found                                                                                   |
| §12 Worked examples                  | B1, B2, B6, B7, B8, M1–M7 — the flagship §12.1–§12.5 examples are predominantly non-functional under the current lowering |
| §13 Refused alternatives             | consistent; the `believe`/`believes` confusion rationale (3463) still stands                                              |
| §14–§16                              | no discrepancies found                                                                                                    |
| §17 Comparison                       | m8 (maturity), i9                                                                                                         |
| §18 Release decisions                | B1 (3750), otherwise consistent                                                                                           |
| Appendix version history             | historical record; no corrections required                                                                                |

______________________________________________________________________

## VERDICT: NEEDS-REVISION
