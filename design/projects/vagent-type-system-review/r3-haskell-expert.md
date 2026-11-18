# Round 3 critique: Haskell Expert (vagent-type-system-rationalization.md)

Paths below are relative to the repo root. Tally: 0 BLOCKING, 0 MAJOR, 5 MINOR.

## Status of previous BLOCKING/MAJOR findings (Rounds 2+ only)

- R2.1 (`ZigzagError`/`Result` misclassified as accretion; "zero doc presence" false):
  **RESOLVED** — §2.4B/§2.4C now spell the designed-deferred status with the spec §10.4 and
  P27 citations (`vagent-agent-language.md:2158`,
  `vagent-metacircular-missing-features.md:239-284`, `:2120-2121`); Phase-1 item 5 is retitled
  "designed-deferred, not accretion" and keeps the right action (spellable per spec; coherence
  arrives via Q8 + P26/P27). `deferredMapValueCategory` is catalogued in §2.4C with the Phase-2
  `Cell`-valued-map note. Verified against `checker.cpp:835-849, 884-897`.

## BLOCKING

None.

## MAJOR

None.

## MINOR

1. (§7.4-Q2, lines 499-501) `CellValue` is a **four**-name union, not five — "closed `CellValue`
   codomain (a five-name union, not real parametricity)" contradicts §2.4C of the same document
   ("`{Str,Int,Float,Bool}`", line 97-98) and the checker's own comment "the scalar union
   `{Str, Int, Float, Bool}`" (`checker.cpp:768-774`); the C++ variant has four alternatives
   (`vortex_core.hpp:30`). Possibly confused with the five *actual* names `compatible()` admits
   into a `CellValue` slot (the four members plus `CellValue` itself, `checker.cpp:771-774`) or
   with "member set plus `Cell` refs" from the Phase-2 bullet (line 455-457). Fix: "four-name
   union `{Str,Int,Float,Bool}`". Cost: one word; refuses nothing.
1. (§2.4D, lines 137-141) "the compiler's `mapMethod` table has only `has`" is wrong — the table
   has five entries (`get`/`set`/`has`/`keys`/`len`, `compiler.cpp:481-490`, inside the cited
   range). The real drift is narrower and still real: `contains` is absent from `mapMethod`,
   `unwrap` is not a map method at all, and every SafeNav `?.` form has a different callee kind so
   it can never reach the `Field`-callee arm (`compiler.cpp:1781-1790`). The drift conclusion and
   the Phase-1 fix (diff all tables) are unaffected; only the table-contents claim needs
   correcting — e.g. "`mapMethod` covers `get/set/has/keys/len` but not `contains`, and no
   `Opt`/`SafeNav` method path exists at all".
1. (§7.4-Q3, lines 502-505) "it becomes unspellable until P26/P27 land real `Result` consumers" —
   `Result<T,E>` *is* spellable in signature position today (`signatureResult` admits it,
   `checker.cpp:884-885`); what it lacks is producers and consumption syntax. "Unproducible" or
   "unusable" was meant; "unspellable" is the doc's own term of art for `<…>` sentinels (§2.2,
   line 49) and misapplies it here.
1. (§2.4C, lines 106-108) `cells"…"` is listed as a `Cell` constructor, but that path yields
   `List<Cell>` — §2.4F of the same document says so (line 174). The actual `Cell` producers are
   `make_cell`/`zz.*` verbs, record/term literals, and `std:meta make_cell(any)`
   (`checker.cpp:1306`). Reword to "cell-graph literals (`cells"…"` → `List<Cell>`)" or drop it.
1. (§2.4B, lines 90-91) "`Code<T>` — parameterized form never lowers (`scalarType` → nullopt);
   bare `Code` is the parameter wildcard" leaves bare `Code`'s lowering status ambiguous — bare
   `Code` *also* returns `nullopt` from `scalarType` (`compiler.cpp:57-80`: `"Code"` is in
   neither the parameterized heads nor the bare-scalar names), so it checks but never lowers,
   same as `Code<T>`. The "parameter wildcard" phrase describes checker admission (§5.2/§6.1),
   not lowering; one clarifying clause ("bare `Code` is the checker's parameter wildcard and,
   like `Code<T>`, never lowers") prevents a misreading.

## Open-question rulings

All nine §7.4 questions are decided; I verified each ruling landed verbatim or as consensus and
concur with all of them from the ADT/bottom/option/opaque-reference lane:

- **Q1 (`<any>` unspellable):** correct — `<any>` is a bidirectional gradual wildcard
  (`Type{"<any>"}`, `checker.cpp:75`), not a top type; keeping it internal preserves the
  sentinels ban. The Phase-1 duality fix (`any` vs `<any>` spellings, `compiler.cpp:78` vs
  `checker.cpp:75-76,754-756`) is the right first move.
- **Q2 (`cast_cell<T>` deferred):** correct shape — `fromDynamic :: Dynamic -> Maybe a` is the
  only admissible narrowing (never `#Fail`, matching `int_of`/`follow`→`Opt`,
  `checker.cpp:1243-1244,1238-1240`), and gating it on the Q5 type-as-data encoding is the right
  dependency order. See MINOR-1 for the member-count slip in the codomain parenthetical.
- **Q3 (`Result` host-internal only):** correct — with Q8's `Opt` promote, `Result` has zero
  producers (`checker.cpp:884-885` admits it return-only; nothing mints one), and P26/P27 are the
  named earned consumers. See MINOR-3 for the "unspellable" wording.
- **Q4 (`lowerable()` checker-side, single-sourced with `scalarType`):** correct — lowerability
  is a type-level property (`scalarType`, `compiler.cpp:57-80`), and the head-only caveat
  (`Opt<CellValue>` reports lowerable while args degrade) is accurately recorded.
- **Q5 (type-as-data = cell schema):** correct and now well-evidenced — `parseTypeString`
  (`r1_ast.cpp:24-57`) provably cannot round-trip `<any>` (`Type{"",{any}}`) or `(T1,T2)`, and
  `typeName`'s `[T]`/`Name<args>` rendering (`ast.hpp:22-36`) drops sentinel names entirely.
- **Q6 (two deliberate `Opt`-peeling rules):** correct — verified `for` refuses `Opt`
  (`checker.cpp:2986-3000`, element=unknown→error) while `deliveryTarget` peels all layers and
  accepts `T`/`[T]`/`List<Opt<T>>` (`checker.cpp:796-813`); the `Map.lookup`/`insert` analogy for
  `m[k]` read-`Opt<V>`/write-`V` (`checker.cpp:2591` vs `1791-1794`) is exact.
- **Q7 (comparisons keep-and-document):** correct — the R2 evidence rewrite is accurate:
  `gate(matches, copy(output, rightValue, …), cells_->fail)` (`compiler.cpp:3274-3279`) produces
  the operand-or-`#Fail`; MV comparisons genuinely produce `Bool` via `#HYPER_CMP` with no gate
  (`compiler.cpp:3263-3273`), matching the checker's `named("Bool")` arm (`checker.cpp:2498-2501`)
  vs `return right` (`:2511`). The adjacent defects (MV gating, match-guard `Lt` on `"@…"`
  strings, emitter `Bool` divergence) are correctly Phase-1 items, not type-system changes.
- **Q8 (`promote(Cell, Opt<Int>) → Opt<MicroVersion>`):** correct — payload-exact (host returns
  `std::optional<std::string>`, `vortex_stdlib.cpp:3159-3169`, and MicroVersion's runtime rep IS
  the `"@…"` str cell, `compiler.cpp:3621-3623`), `Opt` preserves both unwrap disciplines, and
  the `none`→unbounded marshal requirement at the `#ZZ_PROMOTE` boundary is real
  (`toInt64(args[1]) > 0`, `vortex_stdlib.cpp:3163`; `none` lowers to `optNoneCell()`,
  `compiler.cpp:3624-3627`). All three refused alternatives are correctly recorded.
- **Q9 (`let`-promotion verify-first):** correct sequencing — `compatible()` does admit
  `T → Opt<T>` (`checker.cpp:759-766`) and the guide documents it
  (`docs/vagent-user-guide.md:328-331`), while the compiler `Let` arm `requireSame`-refuses
  (`compiler.cpp:1226-1231`). Whether `Opt<T>`'s cell representation admits a bare-`T` payload
  must be verified before expected-type propagation assumes the lift — exactly what the item
  says.

## Verification notes (no findings)

Spot-verified beyond the R2 disposition items: `deferredMapValueCategory` refuses
`Result`/`Agent`/`Space`/`Intention`/`Timer`/`Event` (`checker.cpp:835-849`); `record Result`
shadow via `builtinResult && !user` (`:860-863`); event-name guard omits `EffectDone`
(`:720-723` vs `:3803-3811`); `builtinTypes` guards 15 names, omitting `Cell`/`MicroVersion`/
`CellValue`/`ZigzagError`/`Result`/`Option`/`Tuple` (`:3793-3799`); hypertime drift is genuinely
bidirectional (checker `parent`/`next`/`jump_ancestor`→non-`Opt`, `parse`→`Opt` at
`checker.cpp:1182-1213` vs compiler `Opt`/non-`Opt` flipped in `kBare`,
`compiler.cpp:~455-470`); 16 lowerable vs 9 checkable `std:zigzag` verbs confirmed by count;
`mapKeyType` = `Str|Int|Bool|Cell` (`checker.cpp:118-120`); `Range`→`List<Int>`
(`checker.cpp:2547-2556`) with `<range>` vestige sites as catalogued; `invokeScoped` release
dangles `resultCell` (`staged_driver.cpp:156-170` vs `:139-153`); spec/guide cites all land
(`vagent-agent-language.md:865,2158,3510,3523`; `docs/vagent-user-guide.md:328-331,492-499,1884`).

VERDICT: CONVERGED
