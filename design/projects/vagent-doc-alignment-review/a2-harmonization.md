# A2 — VAgent Harmonization Docs Alignment Review

**Audited documents:**

- `design/vagent-language-harmonization.md` (~599 lines) — the language spec / design doc.
- `design/vagent-harmonization-and-missing-features-implementation-plan.md` (~2,195 lines) — the
  phased implementation plan with code sketches and landed-status tracking.

**Decision set audited against:** D1 ambient scan-fragment idiom (`def is_x(): Int { any(SET) }`,
call-site `c ? is_x()`, `scan_*`/`in_class`/`scan_class` dropped, `== true` deleted, `?` retained,
`scan … with {}` retained, query ops read-only, `many` fails on empty, bare scan fails closed); D2
binary `?` stays alongside `scan … with {}`, both lower to `Binary "?"`; D3 `match`+`_ =>` for
literal/tag/opcode dispatch, `|`/`Map` only for genuinely mutable tables; D4 `def:Bool` iff a Bool
value is consumed or C++-bool-oracle parity is required, `== false`/`!= true`/`!= false` are goal
traps; D5 `bal`, `tab_end`, `believes`, `findall`, `for believes`, scalar `believes` are
checker-admitted but compiler-refused phantoms, `forget ?var` marshal-refused; D6 `find`/`upto`
first-result-only; D7 `OpcodeKind`=68, `isReservedWord`=69, `goal`/`plan` admitted top-level and as
members (only `Skill`/`Capacity` refuse them), `predicate`/`question`/`event`/`record`
top-level-only, Map API = `get`/`has`/`keys`/`len` (`values()`/`contains()` do not exist), match-arm
separators `;`/newline, `?` precedence level 2.

**Source truth used for verification** (all under `apps/common/xanadu/vagent/` and
`apps/common/xanadu/vortex/`): `checker.cpp`, `compiler.cpp`, `parser.cpp`, `token.cpp`,
`decls.cpp`, `marshal.hpp`, `vortex_vm.cpp/.hpp`, `vortex_stdlib.cpp`.

**Finding tally:** BLOCKING 5 · MAJOR 6 · MINOR 4 · INFO 5

______________________________________________________________________

## BLOCKING

### B1 — `tab_end()` prescribed as a canonical builtin (phantom name)

- **Doc:** `vagent-language-harmonization.md` §2.4 (lines 123–127) and §4.2 Form A (line 283).
- **Stale claim:** "`tab_end()` (or `tab(subject().len() + 1)`) replaces the archaic `tab(0)`" and
  the Form A example body `let payload := tab_end()`.
- **Correct position:** `tab_end` (and `bal`) are **checker-admitted but compiler-refused
  phantoms**. The checker builtin table admits `tab_end`/`bal` under `import std:goal`
  (`checker.cpp:1117`), but `compiler.cpp`'s builtin table (`isBuiltinCall`, `compiler.cpp:307–318`)
  has no `tab_end`/`bal` entry, so the call falls through to `refuse` (`compiler.cpp:1696`); there
  is no `std:goal` export either (`vortex_stdlib.cpp:5633–5687` exports only `scan`, `subject`,
  `pos` plus host routines). Two sub-errors compound it: `subject().len()` is invalid because `Str`
  has no `.len()` method (`.len()` is a Map-only method, `checker.cpp:1592`; the Str length builtin
  is `str_len(s)`), and `tab(0)` is not actually broken — `ScanTab` wraps non-positive targets to
  `len+1` (`vortex_vm.cpp:1292–1293`).
- **Suggested fix:** Remove `tab_end()` from the spec. Show the working idiom (`tab(0)`/`tab(-1)`
  end-position semantics, or `pos()`-relative extraction). If `tab_end` is wanted, file it as a
  compiler emit or remove it from the checker table; do not present it as landed.

### B2 — `believes` presented as working Tier-4 query syntax

- **Doc:** `vagent-language-harmonization.md` §5.2 Tier table (lines 46, 351), §5.3 (lines 357–373),
  §6.2 (line 408).
- **Stale claim:** `believes (...)` is listed as the Tier-4 relational-query operator with working
  examples: `if believes BatteryLevel(?level) & level > 25`,
  `plan … where believes BatteryLevel(?l)`, and
  `if believes At(self, ?x, ?y) then int_to_str(?x) else "unknown"`.
- **Correct position:** `believes`, `findall`, `for believes`, and scalar `believes` are **phantom
  names** — checker-admitted (`checker.cpp:2968–2983`) but compiler-refused (no emit cases;
  `ExprKind::ForBelieves` has an explicit `refuse` at `compiler.cpp:2218–2221`; a
  `plan … where believes …` goal fails `h.lower` in `vagent_executor_test.cpp:2111–2112`). The only
  working form is `holds believes T [from self]` inside a goal's maintain clauses
  (`decls.cpp:1719–1764`), which the doc never shows.
- **Suggested fix:** Annotate Tier 4 as "checker-admitted, compiler-refused (phantom)" except the
  `holds believes … from self` maintain-clause form; mark the §5.3/§6.2 examples aspirational or
  rewrite them around `holds believes`.

### B3 — §7.2 `mind.vagent` "AFTER" example does not compile and omits the fork ruling

- **Doc:** `vagent-language-harmonization.md` §7.2 (lines 498–544).
- **Stale claim:** The case study presents a fully-worked "after" program as the harmonized
  end-state: `on QueryBelief { predicate: ?p, subject: ?s } as q`, `beliefs.len()`,
  `b.predicate == pred and b.subject == subj`, `=> emit BeliefFound(...)`.
- **Correct position:** Four independent compile-breakers plus a missing decision cross-ref:
  1. `on Event { … } as q` is a syntax error — `as` binds only directly after the event name
     (`parser.cpp:603–605`); record destructuring (`parser.cpp:606–632`) cannot carry `as`, so
     `q.id` is unbound.
  1. `beliefs.len()` — `List` has no `.len()` method (Map-only, `checker.cpp:1592`); no list-length
     builtin exists.
  1. `b.predicate == pred and b.subject == subj` — `and` requires `Bool` operands
     (`checker.cpp:2457–2466`); `==` yields the right operand's type (`Str`), not `Bool`
     (`checker.cpp:2439`), so this is a `TypeMismatch`. Goal conjunction `&` is required.
  1. `=> emit …` inside `match` arms — `emit` is a host verb that only lowers as a top-level spine
     statement; there is no `ExprKind::Emit` case in `compiler.cpp`'s `emitValue`, so nested emits
     refuse/stub.
  1. The `[Belief]`+`Opt`+event-reply design is prescribed as *the* end-state without referencing
     the stdlib plan's §6b/§7.2 fork (`vagent-stdlib-refactoring-plan.md:461–466, 566–568`), which
     prefers this shape **only for read-only belief queries** (gated on the member-def host-verb fix
     and Phase 5.2 dispatch) and reserves clause-bank mutation for later work; and without
     referencing implementation-plan §6.3, which says the real belief-storage migration target is
     rank-based `d.*` stores, not `[Belief]` agent vars.
- **Suggested fix:** Rewrite the example to compiling forms (or mark it aspirational with a
  landed-status banner), fix the `as`/`.len()`/`and`/nested-`emit` issues, and add cross-references
  to the stdlib-plan fork ruling and implementation-plan §6.3.

### B4 — `tab_end()` claimed LANDED in the implementation plan

- **Doc:** `vagent-harmonization-and-missing-features-implementation-plan.md` lines 618, 650–652,
  813–814, 1996, 2028.
- **Stale claim:** "`subject()`, `pos()`, and `tab_end()` (replacing legacy `tab(0)`) registered in
  the checker builtin table" is listed under RESIDUAL/LANDED status, and `tab_end()` appears as a
  pass criterion in the test matrix and the P33 register row.
- **Correct position:** Same phantom status as B1 — checker-admitted (`checker.cpp:1117`),
  compiler-refused (absent from `compiler.cpp:307–318` → `refuse` at `:1696`), no `std:goal` export.
  The cited location `checker.cpp:1034` is also stale (the table is now at `:1117`). The "LANDED"
  label and the test-matrix pass criterion are false.
- **Suggested fix:** Reclassify `tab_end()` (and audit `bal`, which the checker also admits) as
  checker-admitted/compiler-refused residuals; either implement the compiler emit or remove them
  from the builtin table and from the pass criteria.

### B5 — Tier-4 `believes` claimed LANDED in the implementation plan

- **Doc:** `vagent-harmonization-and-missing-features-implementation-plan.md` line 626.
- **Stale claim:** "**LANDED**: four-tier evaluation hierarchy (… Tier 4 `believes` over
  `d.clause`)".
- **Correct position:** Only `holds believes T [from self]` inside goal maintain clauses works
  (`decls.cpp:1719–1764`). General `believes`/`findall`/`for believes`/scalar-`believes` expressions
  are phantom — parser and checker admit them (`parser.cpp:1584–1628`, `checker.cpp:2968–2983`) but
  the compiler refuses (`compiler.cpp:2218–2221` for `ForBelieves`; default refuse for
  `Believes`/`FindAll`; `vagent_executor_test.cpp:2111–2112` pins the `where believes` refusal).
  Claiming Tier-4 `believes` "LANDED" states a false fact.
- **Suggested fix:** Scope the LANDED claim to the `holds believes … from self` maintain-clause form
  and mark general belief-query expressions as checker-admitted/compiler-refused, matching D5.

______________________________________________________________________

## MAJOR

### M1 — EBNF admits `,` as a match-arm separator

- **Doc:** `vagent-language-harmonization.md` §6.4, line 427: `MatchArm ("," | "\n")*`.
- **Stale claim:** Comma is a valid match-arm separator.
- **Correct position:** Match-arm separators are `;` or newline only. The parser's `separators()`
  consumes `Newline`/`Semicolon` (`parser.cpp:208–210`, used at `:1503`/`:1520`); a `,` between arms
  is a syntax error. D7 confirms `;`/newline, not comma.
- **Suggested fix:** Change the EBNF to `(";" | "\n")*`.

### M2 — `List.contains()` used in a canonical stdlib example

- **Doc:** `vagent-language-harmonization.md` §3.4, line 238:
  `if not (tried.contains(r.id)) then return none`.
- **Stale claim:** `[Int]` lists support `.contains(...)`.
- **Correct position:** `contains`/`has` are Map-only methods (`checker.cpp:1567–1596`); `List` has
  no `contains`, and no list-membership builtin exists. (Note `map.contains(k)` itself is
  checker-admitted but compiler-refused — see impl-plan M2 — so even the Map spelling is not usable
  today.)
- **Suggested fix:** Rewrite with a `for`/`|` membership loop, or annotate the example as
  aspirational pending a list-membership operation.

### M3 — `emit` used inside a `scan … with {}` block

- **Doc:** `vagent-language-harmonization.md` §4.2 Form A, line 284:
  `emit PacketParsed(tab(match("HEADER:")), payload)`.
- **Stale claim:** `emit` can appear as a statement inside the structured scan block.
- **Correct position:** `scan s with { … }` parses to `Binary "?"` whose right operand is an
  expression `Block`; host verbs only lower as top-level spine statements, and `compiler.cpp` has no
  `ExprKind::Emit` case in `emitValue`, so a nested `emit` refuses. (The example is already broken
  by `tab_end()` per B1; this is a second, independent break.)
- **Suggested fix:** Hoist the `emit` out of the scan block (bind results with `let`, emit after the
  scan expression), or annotate the restriction.

### M4 — Tier-table summary contradicts the plan's own corrections

- **Doc:** `vagent-harmonization-and-missing-features-implementation-plan.md` lines 624–626.
- **Stale claim:** "Tier 2 pure boolean `not`/`and`/`or`; Tier 3 goal-directed `&`/`|`/`!`".
- **Correct position:** The same numbered item's own residuals correct this: `not` is goal-directed
  negation returning `Unit` (Bool negation is the `bool_not` builtin — see lines 639–642 and the
  doc-sync note at 1946–1947), and `!`-cut is descoped with prefix `!` meaning
  generation/hard-unwrap (lines 645–649; harmonization doc agrees). Listing `not` under "pure
  boolean" Tier 2 and `!` under goal-directed Tier 3 without the descope caveat is internally
  inconsistent and mislabels the landed semantics.
- **Suggested fix:** Rewrite the tier summary to match the corrections: Tier 2 = `and`/`or` (+
  `bool_not` builtin); Tier 3 = `&`/`|`/`not`; `!` = generation/hard-unwrap, not cut.

### M5 — `map.contains(k)` presented as a working Bool check

- **Doc:** `vagent-harmonization-and-missing-features-implementation-plan.md` lines 884–887:
  "`map.contains(k)` and `map.has(k)` both check to the same Bool result."
- **Stale claim:** `contains` is a usable Map method.
- **Correct position:** The checker admits `contains` as an alias (`checker.cpp:1577`), but the
  compiler's `mapMethod` table (`compiler.cpp:471–478`) has no `contains` entry, so `m.contains(k)`
  is refused — another checker-admitted/compiler-refused phantom, exactly the D5 class as `tab_end`.
  D7's usable Map API is `get`/`has`/`keys`/`len`.
- **Suggested fix:** Note that `contains` is checker-admitted but compiler-refused; use `has(k)` in
  examples; consider removing `contains` from the checker table or adding the emit.

### M6 — "Explicit `== true`/`== false` is the Bool convention" guidance

- **Doc:** `vagent-harmonization-and-missing-features-implementation-plan.md` lines 1891–1895.
- **Stale claim:** "`and`/`or` are NOT the boolean combinators — `&`/`|` are … Explicit `== true`/
  `== false` is the Bool convention."
- **Correct position:** Two errors: (a) `and`/`or` **are** the Bool→Bool combinators
  (`checker.cpp:2457–2466`, `#BOOL_AND`/`#BOOL_OR` — the plan's own Track 2A item 6 at lines 634–644
  says so); `a == b or c == d` fails because `==` yields the operand's type, not `Bool`, not because
  `or` is wrong. (b) `== false`/`!= true`/`!= false` are **goal traps** per D4 — comparisons yield
  the right operand on success and *fail* on mismatch (`compiler.cpp:3156–3160`), so they cannot be
  used where a `Bool` value is consumed. `== true` is only the goal-position truthiness bridge, now
  largely automated by the Bool-truthiness gate (§10.1, lines 2116+).
- **Suggested fix:** Reword: `and`/`or` are Bool→Bool operators; comparisons are goal tests that
  yield the operand value; Bool values come from `if … then true else false`, `bool_not`, or bare
  Bool gates — never from `== false`-family comparisons in value position.

______________________________________________________________________

## MINOR

### m1 — "generators (`|`, `many`, `upto`)" overstates resumability

- **Doc:** `vagent-language-harmonization.md` §5.4, line 377.
- **Stale claim:** `many`/`upto` are grouped with `|` as "generators".
- **Correct position:** D6: `find`/`upto` (and the scan ops generally) are first-result-only — the
  VM emits a single output then jumps to the fail op; there is no resumption state
  (`vortex_vm.cpp:1435–1555`). The choice points come from `|`/the `?`-scan `Choice` op, not from
  generator semantics.
- **Suggested fix:** Reword to "choice-point-creating forms (`|`, scan `?`)" or note
  first-result-only semantics.

### m2 — `if let Some(?x) := opt` cited as preferred syntax

- **Doc:** `vagent-language-harmonization.md` §9.4, line 598.
- **Stale claim:** `if let` is presented as the Bool-free alternative.
- **Correct position:** `if let` is not a form; `let … else` is statement-level (`parser.cpp:1136`).
  The intent (destructure via `let Some(?x) := opt else { … }`) is fine but the `if let` spelling
  doesn't parse.
- **Suggested fix:** Write the statement form `let Some(?x) := opt else { … }`.

### m3 — `==`/`!=` operand-type claim under-scoped

- **Doc:** `vagent-harmonization-and-missing-features-implementation-plan.md` line 1925: "`==`/`!=`
  return the operand type, not `Bool`".
- **Correct position:** *All* non-MicroVersion comparisons (`<`, `<=`, `>`, `>=`, `==`, `!=`) return
  the right operand's type (`checker.cpp:2439`); only MicroVersion comparisons yield `Bool`
  (`:2425–2427`). The surrounding `if … then true else false` guidance is correct.
- **Suggested fix:** Generalize the sentence to all comparison operators.

### m4 — Stale source cite for the checker builtin table

- **Doc:** `vagent-harmonization-and-missing-features-implementation-plan.md` lines 651, 813:
  "(`checker.cpp:1034`)".
- **Correct position:** The builtin table is now at `checker.cpp:1117` (and the phantom names at
  `:1114–1123`).
- **Suggested fix:** Update the cite (fold into B4's rework).

______________________________________________________________________

## INFO

### i1 — D1 scan-fragment idiom absent from both docs; add pointers

Neither doc shows the converged ambient scan-fragment idiom — `def is_x(): Int { any(SET) }`,
charset `var`s in SCREAMING_CASE, call-site `c ? is_x()`, `scan_*`/`in_class`/`scan_class` removal,
extraction inlined as `src ? (tab(many(SET)) | "")`. The idiom is owned by
`vagent-stdlib-refactoring-plan.md` §3/§9 (P-R register). Neither doc *contradicts* it — they simply
predate it. Suggest a one-line pointer in each doc's scanning section so implementers find the
canonical form.

### i2 — `?` retention is RULED (D2); mark it resolved

Both docs are consistent with D2 — binary `?` and `scan … with {}` both lower to `Binary "?"`
(`compiler.cpp:3025–3053`), and neither proposes removing `?` or restructuring the sigil cluster.
The harmonization doc's P31–P35 register (§8) and the impl plan's P33 row present these as open
proposals; a "RULED: `?` stays" annotation (per `vagent-stdlib-refactoring-plan.md` §9.1) would
prevent re-litigation.

### i3 — D6/D7 verified clean; note the coverage

No `find`/`upto` generator claims, no `values()`/`contains()` Map claims, no wrong opcode
(68)/reserved-word (69)/declaration-placement counts, no `is_x(c)`/`in_class`/`scan_*` helper
prescriptions, no comma-separated match-arm guidance in the impl plan, and `?` precedence level 2 is
correct (`impl-plan:628`). The only D7 violation found is the harmonization doc's EBNF comma (M1)
plus the phantom-name cluster (B1–B5, M5).

### i4 — `for believes` honestly deferred in the impl plan; name the phantom status

`impl-plan:1187` and `:1281–1283` correctly describe `for believes` as substrate-blocked and
"correctly deferred" (explicit `refuse` at `compiler.cpp:2218–2221`). Consider naming it a
checker-admitted/compiler-refused phantom per D5 so it isn't later mistaken for planned work.

### i5 — Legacy `on Event [guard]` bracket syntax still parses

`parser.cpp:644–649` still accepts the legacy bracket guard alongside canonical `where`
(`parser.cpp:842–958` area / handler parsing), and parser tests use it. The harmonization doc
presents `where` as canonical (line 398) without noting the residual bracket path — worth a footnote
so the "deprecated" label isn't read as "removed".

______________________________________________________________________

## Per-document verdicts

- **`design/vagent-language-harmonization.md`: NEEDS-REVISION** — three BLOCKING issues (phantom
  `tab_end()`, phantom `believes` Tier-4, non-compiling §7.2 case study missing the fork cross-ref)
  plus a wrong EBNF separator and smaller example errors.
- **`design/vagent-harmonization-and-missing-features-implementation-plan.md`: NEEDS-REVISION** —
  two BLOCKING false "LANDED" claims (`tab_end()`, Tier-4 `believes`), a self-contradictory tier
  summary, a phantom `map.contains`, and stale Bool-comparison guidance that contradicts D4.
