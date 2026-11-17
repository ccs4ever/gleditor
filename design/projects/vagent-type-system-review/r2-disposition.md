# Round 2 Disposition — `design/vagent-type-system-rationalization.md`

**Target document:** `design/vagent-type-system-rationalization.md`\
**Review directory:** `design/projects/vagent-type-system-review/`\
**Round:** 2 (severity-format critiques of the post-R1 document)

______________________________________________________________________

## 1. Round 2 Verdict Summary

| Critic             | Report                   | BLOCKING | MAJOR | MINOR  | Verdict         |
| ------------------ | ------------------------ | -------- | ----- | ------ | --------------- |
| `vagent-codebase`  | `r2-vagent-codebase.md`  | 0        | 1     | 5      | `NOT CONVERGED` |
| `vortex-codebase`  | `r2-vortex-codebase.md`  | 0        | 1     | 4      | `NOT CONVERGED` |
| `vagent-expert`    | `r2-vagent-expert.md`    | 1        | 1     | 5      | `NOT CONVERGED` |
| `technical-writer` | `r2-technical-writer.md` | 0        | 2     | 5      | `NOT CONVERGED` |
| `julia-expert`     | `r2-julia-expert.md`     | 0        | 1     | 4      | `NOT CONVERGED` |
| `haskell-expert`   | `r2-haskell-expert.md`   | 0        | 1     | 5      | `NOT CONVERGED` |
| `rust-expert`      | `r2-rust-expert.md`      | 0        | 1     | 4      | `NOT CONVERGED` |
| `sarl-expert`      | `r2-sarl-expert.md`      | 0        | 0     | 5      | `CONVERGED`     |
| **Total**          |                          | **1**    | **8** | **37** |                 |

Every MAJOR/BLOCKING clusters into five themes; all are **Accepted** and resolved by the document
revision described in §3.

______________________________________________________________________

## 2. Disposition of Findings

### Theme A — Comparison-typing misdiagnosis (the R2 BLOCKING + four MAJORs)

**Findings:** `vagent-expert` BLOCKING-1; `vortex-codebase` MAJOR-1; `julia-expert` MAJOR-1;
`rust-expert` MAJOR-1; `technical-writer` MAJOR-2 (double-classification); `sarl-expert` MINOR-2.

**Ruling: Accepted — the doc's contested premise was false.** Five critics independently verified
`compiler.cpp:3274-3279`: scalar comparisons lower to
`gate(matches, copy(output, rightValue, continuation), cells_->fail)` — the VM's `Bool` is an
internal gate temp and the produced value IS the right operand, exactly matching the checker's
`return right` (`checker.cpp:2512`) and `compiler.cpp:1123-1125`. The semantics are spec'd
(`docs/vagent-user-guide.md:492-499`, `design/vagent-agent-language.md:865`). MicroVersion
comparisons genuinely produce `Bool` (`compiler.cpp:3263-3273` — `#HYPER_CMP` sign compare, no fail
gate), matching the checker's `named("Bool")` arm.

**Consequences adopted:**

- §2.4E rewritten: comparison typing is **resolved deliberate**, not contested; the "VM emits `Bool`
  unconditionally → declared type never validated" evidence is removed (it confused the opcode temp
  with the produced value).
- §7.4-Q7 ruled **keep-and-document**; both contested alternatives refused — "infer `Bool`" mistypes
  the produced value; "refuse in value position" breaks goal-directed `if`/`while`/`&`/`|` and the
  `condition()` Bool-gate idiom (`checker.cpp:1899-1904` relies on operand-typed `&`-chains).
- **New Phase-1 item (verified-live bugs the misdiagnosis had hidden):**
  - MicroVersion comparisons are ungated in condition positions — `boolGate`
    (`compiler.cpp:654-658`) excludes all comparisons assuming they self-gate, but the
    `#HYPER_CMP`→`Lt`→`output` path has no gate. rust-expert verified live: `if @b1 < @a1` (false)
    took the then-branch; `while @b1 < @a1` spun 5396 iterations.
  - Match guards bypass `Binary` emit and use scalar `Lt` on `"@…"` strings
    (`compiler.cpp:3541-3550`) instead of `#HYPER_CMP` — lexical-vs-ordinal wrong answers.
- **New coherence item (vagent-expert BLOCKING's real finding):** the in-language emitters produce
  `Bool` for comparisons (`inlang_emitter.cpp:181-202`, pinned `vagent_emitter_test.cpp:100-105`;
  `expr_emitter.vagent:245-256`; `materialize.cpp:215-220, 288-297`) — an emitter-fidelity/G21 gap
  to fix in the emitters, not the checker.
- §7.2 deliberate list de-duplicated (technical-writer MAJOR-2).

### Theme B — `ZigzagError`/`Result` misclassified (haskell MAJOR, tech-writer MAJOR-1, MINORs)

**Ruling: Accepted.** "Zero doc presence" is false: `ZigzagError` is spelled in spec §10.4
(`vagent-agent-language.md:2158`) and the whole `std:zigzag` `Result` surface is *designed* in
`vagent-metacircular-missing-features.md:239-284` (P27); `read_file`/`read_stdin` are designed
`Result` consumers (`vagent-agent-language.md:2120-2121`). They are **spec'd-but-unimplemented**
(phantom/deferred discipline), not accretion — which *strengthens* the D4-lite case: P26/P27 will
need `Result` consumption.

**Consequences adopted:** §2.4C `ZigzagError` bullet rewritten ("absent from the user guide; spelled
in spec §10.4 and the missing-features P27 proposal"); §7.2 opaque-tenants item reworded from
"accretion → unspellable" to "designed-deferred → keep spellable per spec; `promote` resolution +
P26/P27 drive the `Result` consumption decision"; `CellValue` keeps its document-or-fold option.

### Theme C — Coverage asymmetry larger than catalogued (vagent-codebase MAJOR)

**Ruling: Accepted.** §2.4D extended:

- **`std:map`**: six compiler module-call entries (`compiler.cpp:343-352`), six `kBare` names
  (`compiler.cpp:435-441`), materialize mirrors — versus **zero** checker signatures and
  `import std:map` refused by the checker whitelist. Reachable only via hand-built staged manifests
  that bypass `check()` (`vagent_executor_test.cpp:14945+` vs `frontend.cpp:41` →
  `staged_driver.cpp:21-38`). Status undecided → Phase-1 item: document as staged-pipeline-internal
  unless a `.vagent` consumer emerges (same standard as the D4-lite gate).
- **Method-surface drift** feeding silent stubs: checker admits `m.contains`/`m.has`
  (`checker.cpp:1650`), `opt.unwrap()` (`checker.cpp:1670-1676`), SafeNav `m?.get`/`opt?.unwrap`
  (`checker.cpp:1686-1720`); compiler `mapMethod` has only `has` (`compiler.cpp:481-490`) and the
  call arm requires a `Field` callee (`compiler.cpp:1781-1790`) → check-pass/lower-refuse →
  `emitDeclHead` stub. Added to Phase-1 items 1 and 3.
- **Hypertime bidirectional drift** (vagent-expert bonus): `parent`/`next`/`jump_ancestor` non-`Opt`
  in checker vs `Opt` in compiler; `parse` `Opt` in checker vs non-`Opt` in compiler — more
  Phase-1-item-3 instances.
- Phase-1 item 3's consistency test must diff **all** builtin tables (module-call, `kBare`,
  `mapMethod`, materialize mirrors), not only the `std:zigzag` verb set.

### Theme D — `builtinTypes` guard carve-outs (vagent-expert MAJOR)

**Ruling: Accepted.** Phase-1 item amended: the guard extension must (a) carve out the deliberate,
tested `record Result` shadow (`checker.cpp:860-863`, pinned `vagent_checker_test.cpp:1964-1972`,
documented §2.4B) — a literal implementation breaks tested behavior; (b) cover the sibling
event-name guard which has the same hole (`event()`'s builtin list carries 15 names including
`EffectDone`, `checker.cpp:720-723`, while the declaration guard omits it ~`3803-3811` →
`event EffectDone` declarable, same collision class); (c) make explicit `Option`/`Tuple` decisions
(interacts with item 4's alias removal).

### Theme E — MINORs folded into the revision

- **Citations:** promote `checker.cpp:1243-1246` → `1245-1248` (§2.4D; §7.2 already correct);
  `|`→left-anchored → `2471-2493`; comparisons → `2497`; uncited §2.2/§2.4 claims cited where
  verified (`compatible()` 754-788, literal inference 2882-2892, sentinel mints ~73-76,
  `signaturesEquivalent` 144-153, `checker.vagent` drift sites, `std:meta make_cell` 1306).
- **`<range>` undercounted** (sarl, vagent-codebase): dead arms also at `checker.cpp:~2991`
  (`for`-in), `compiler.cpp:613, 108-109, 2719` — Phase-1 item names all sites.
- **`deferredMapValueCategory` uncatalogued** (vagent-codebase): `validateType` refuses
  `Agent`/`Space`/`Intention`/`Timer`/`Event`/`Result` map values (`checker.cpp:835-849, 887-897`;
  literal inference `2783-2790`) — deliberate residency restriction; catalogued in §2.4C with a
  Phase-2 note that D3 must extend it explicitly for `Cell`-valued maps.
- **`parseTypeString` defects** (haskell, sarl, vagent-expert, vagent-codebase): cannot round-trip
  `<…>` sentinels (`"<any>"` → `Type{"",{any}}`) and cannot parse `(T1,T2)` tuple syntax — recorded
  as the decisive evidence for the Q5 cell-schema ruling.
- **D4b ambiguity** (sarl): "non-parametric closed enums" now states the payloads-or-constants axis
  explicitly.
- **D4a ungated** (haskell, rust): constructor expressions (`Some(v)`, record/event ctors) don't
  need the consumer gate — they close an existing asymmetry; only D4b stays gated.
- **Undefined terms glossed** (technical-writer, vagent-expert): "Stage 6" → pointer to the
  metacircular-compiler implementation doc; "G21 drift bound" → "the self-host drift gate (every
  type-surface feature must be implementable in-language)"; "SARL" → "the agent-language family
  VAgent descends from (spec §8.10)"; "⊋" spelled out; "§1 status table" → "spec §1 status table";
  `StagedDriver` glossed; "goal-directed" gets its §8.2 pointer at first use.
- **Wording residuals** (technical-writer, vagent-expert): "Parameterics"→"parameterized"; "Unused
  in tree"→"no occurrences found in the tree"; §1 "`Any`"→"an `any` type"; §4-D1 "the bugs"→"items
  adjudicated as bugs (candidates: …)"; "Sentinels (unspellable)"→"unspellable as type names in
  source"; "name-string equality"→deep structural `==` over `{name, arguments[]}`; §1 "no typed
  way"→"no *cheap/ergonomic* typed way"; `ground-terms` gloss corrected (nested terms allowed;
  boundary is no-resolver + kind whitelist).
- **mdformat gate** (technical-writer): §2.1 grammar paragraph fails the Makefile's real
  `MDFORMAT_FLAGS` — fixed by fencing the production.
- **`let x: Opt<Int> = 1` promotion refusal** (vagent-codebase): checker `compatible()` admits
  `T → Opt<T>` and the guide documents it, but the compiler `Let` arm `requireSame`-refuses
  (`compiler.cpp:1226-1231`) — check-pass/compile-refuse in the `byte_at` class. New §7.4-Q9: verify
  `Opt<T>`'s runtime representation admits bare-`T` promotion; relax `requireSame` or remove the
  lift + guide claim.
- **User-guide `promote` arity** (rust): `docs/vagent-user-guide.md:1884` shows a four-arg
  `std:zigzag:promote(store, parent, arena, root)` matching nothing callable — fixed in the same
  doc-sync as Q8.
- **Missing-features `Result<Str,ZigzagError>` variant** (technical-writer): noted as a fourth
  `promote` candidate in Q8's record; ruled out with the others (host returns
  string-or-`MicroVersion`, not `Str`-or-error).

______________________________________________________________________

## 3. Document Revisions Made

1. §1/§2.1/§2.2/§2.4: wording + citation + gloss fixes per Theme E.
1. §2.4C: `ZigzagError`/`Result` reclassified designed-deferred; `deferredMapValueCategory` added.
1. §2.4D: `promote` cite fixed; coverage asymmetry extended (`std:map`, method-surface, hypertime
   bidirectional); triple-spelling note corrected.
1. §2.4E: comparison bullet rewritten — resolved deliberate with corrected evidence.
1. §7.2 Phase 1: items 1, 2, 3, 4, 6, 10 amended; new items for MV-comparison miscompile,
   emitter-Bool divergence, `std:map` status, `let`-promotion verification.
1. §7.2 Phase 3: D4a ungated; D4b payloads clause.
1. §7.2 coherence: type-as-data ruled to cell schema; `lowerable()` head-only caveat added.
1. §7.4: all eight questions resolved (recorded as Round-2 rulings) + new Q9 (`let` promotion).
1. §6: review records updated with r2 files.

______________________________________________________________________

## 4. Open-Question Rulings (consensus)

| Q   | Question            | Ruling                                                                                                                                                                                                                                                                                                                                                                                               |
| --- | ------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 1   | Spellable `Any`     | **Keep `<any>` internal/unspellable** — sentinels-banished discipline; no consumer; SARL harmony (vagent-expert, sarl, vagent-codebase, haskell, rust; julia conceded)                                                                                                                                                                                                                               |
| 2   | `cast_cell<T>`      | **Defer to Phase-2 design**; if adopted: `cast_cell<T>(c): Opt<T>`, Cell→typed direction only, closed `CellValue` codomain, `Opt` never `#Fail`                                                                                                                                                                                                                                                      |
| 3   | `Result`            | **Restrict to host-internal signatures**; with Q8's `Opt` promote it has zero producers → unspellable until P26/P27; `Ok`/`Err` ctor-patterns only if a `Result` producer returns; full sum = D4b gated                                                                                                                                                                                              |
| 4   | `lowerable()`       | **Checker-side predicate single-sourced WITH `scalarType`**; mark/warn not refuse; caveat: head-only fidelity (`Opt<CellValue>` reports lowerable while args degrade)                                                                                                                                                                                                                                |
| 5   | Type-as-data        | **Canonical cell schema** (name atom + ordered arg children, R1 conventions) — `typeName` strings lose `<…>` sentinels and can't parse `(T1,T2)`; strings acceptable only as interim debug encoding                                                                                                                                                                                                  |
| 6   | `Opt`-peeling       | **Two deliberate rules, documented** — `for` refuses `Opt` (no none-semantics for iteration); `deliveryTarget` peels all layers (absent recipient = deliver nowhere)                                                                                                                                                                                                                                 |
| 7   | Comparison typing   | **Keep-and-document** — premise corrected; scalar→right-operand-or-`#Fail`, MV→`Bool`, both spec'd; real bugs moved to Phase 1                                                                                                                                                                                                                                                                       |
| 8   | `promote` signature | **`promote(Cell, Opt<Int>) → Opt<MicroVersion>`** — host returns version-str-or-none and MicroVersion's runtime rep IS that string; `Opt` gives both `?`→`#Fail` and `??`/`!= none`; spec §10.4 + user guide + `Ok(?ver)` examples amended; budget `Opt<Int>` kept per spec with explicit none→unbounded marshal at the `#ZZ_PROMOTE` boundary (vagent-codebase's `(Cell,Int)` alternative recorded) |
| 9   | `let`-promotion     | **New** — verify `Opt<T>` runtime rep admits bare-`T` promotion before expected-type work assumes it                                                                                                                                                                                                                                                                                                 |

______________________________________________________________________

## 5. Round 3 Instructions

Focused round: all eight critics re-review the revised document. Report only BLOCKING/MAJOR plus at
most 5 MINOR. Verify: (a) Theme-A evidence rewrite is accurate and complete; (b) Theme-B/C/D catalog
extensions are correct; (c) Q1–Q9 rulings are reflected in §7.2/§7.4; (d) no new contradictions
introduced. `VERDICT: CONVERGED` requires 0 BLOCKING + 0 MAJOR.
