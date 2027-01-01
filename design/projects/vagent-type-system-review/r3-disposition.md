# Round 3 disposition — vagent type-system rationalization

Target: `design/vagent-type-system-rationalization.md` at HEAD `fe443fef`+ (post-R3 folds). Panel:
eight critics per `brief-common.md`. Reports: `r3-<role>.md`.

## Verdicts

| critic           | verdict       | B   | M   | m   |
| ---------------- | ------------- | --- | --- | --- |
| sarl-expert      | CONVERGED     | 0   | 0   | 5   |
| haskell-expert   | CONVERGED     | 0   | 0   | 5   |
| vortex-codebase  | CONVERGED     | 0   | 0   | 5   |
| rust-expert      | CONVERGED     | 0   | 0   | 5   |
| technical-writer | CONVERGED     | 0   | 0   | 3   |
| julia-expert     | NOT CONVERGED | 0   | 1   | 3   |
| vagent-codebase  | NOT CONVERGED | 0   | 2   | 5   |
| vagent-expert    | NOT CONVERGED | 0   | 1   | 5   |

Five of eight converged. All three non-converged critics' MAJORs were doc-text or catalog defects —
no design rulings reversed. Every finding is dispositioned below; all are folded into the target
doc.

## Accepted and folded

### vagent-expert MAJOR-1 — MV pattern tests, third wrong-answer site (NEW finding)

`emitPatternTest`'s `MicroVersionLiteral` arm (`compiler.cpp:2879-2884`) emits scalar `Eq` against
the `"@…"`-sigil literal cell minted at `compiler.cpp:2106`, while `#HYPER_*` ops produce bare
`MicroversionId::str()` (`vortex_stdlib.cpp:7797,8037,8362`). Checked-legal `match` and
refutable-let patterns (`compiler.cpp:3551,3356`) silently never match; `==` fails across
provenance. **Folded**: Phase-1 item 15 now names all three sites (ungated condition comparisons,
match guards, pattern tests) with the canonical-form fix — `literals_` stores bare `str()`, `@`
stays source-only — and Q8 pins the canonical form.

### julia-expert MAJOR-1 — `Result` spellability self-contradiction

Item 5 said "stay spellable per spec" while Q3 said "unspellable until P26/P27" — opposite actions
under the doc's own vocabulary, inherited verbatim from `r2-disposition.md`. **Folded**: all three
sites (§7.2 item 5, §7.2 item ~12, §7.4-Q3) now state one ruling — `Result`/`ZigzagError` stay
spellable as type names per spec §10.4 (unspellable would diverge from spec) but admit no
constructors, patterns, or new user signature uses until P26/P27 land real producers.
`ZigzagError`'s status is explicit: its only signature reference, `promote`, moves to
`Opt<MicroVersion>`.

### vagent-codebase MAJOR-1/2 — doc-text fixes

- `mapMethod` "has only `has`" → corrected to five entries (`get/set/has/keys/len`,
  `compiler.cpp:481-490`); real drift is `contains`/`unwrap`/SafeNav only. (Also flagged by
  sarl/haskell/rust/vortex R3 MINORs — one fix covered all.)
- Hypertime arity drift now records the decisive evidence: VM `regN` counts match the *checker*
  (`vortex_stdlib.cpp:8474-8486`), so both lowering tables are wrong in both directions — `path(mv)`
  check-passes/compile-refuses while `path(mv,x)` check-refuses/lowers. Spec §10.6 named as the
  arity oracle.

### MINORs folded (all critics)

- `noneCell` marshal hazard reworded — lazily-minted arena slot index, mint-order-dependent, not a
  fixed `maxOps ≈ 2.1e9` (julia).
- Pairwise-join literal inference: no-common-supertype elements join to `<any>`, matching the
  empty-list fallback (julia).
- `cast_cell` codomain: four `CellValue` scalars + `Cell` passthrough, not "five-name union"
  (julia/haskell/rust).
- `mapMethod` five entries; `cells"…"` yields `List<Cell>` not `Cell`; bare `Code` never lowers
  (haskell/sarl).
- Phase-1 item 15 fix wording: extend `boolGate` for condition positions only — MV value-position
  `Bool` preserved per Q7 (vortex).
- `materialize.cpp` no longer grouped under "in-language emitters"; `StagedDriver` glossed at §5;
  §2.3 gains `<any>`-spelling and `CellList` routing notes; sentinel mints `checker.cpp:73-76`,
  `zz.make_cell` `:1229-1230`, `std:meta make_cell` `:1306`, `isStdMetaReservedName` `:158-170`
  cites added; `materialize.cpp:621` `"Range"` site added to the `<range>` item; `kBare` cite
  widened to `435-442`; `apps/vagent/main.cpp` prefix fixed (vagent-codebase/vortex/tech-writer).
- `checker.vagent`/`code"…"`/`cells"…"`/phantom-surface cites added; `marshalTermExpr` Record/Term
  recursion noted in the ground-terms gloss (tech-writer/vagent-expert).
- `(T1,T2)` tuple-syntax claim corrected: `typeName()` renders `Tuple<…>` so tuples round-trip; the
  gap is raw source spellings only (tech-writer).
- `make_cell` cite moved to the correct list item; `:3523`'s `read_file` `Ok(?src)` stays `Result`
  (only `:3510` promote amends) (tech-writer/vagent-expert).
- Q9 let-promotion: `Opt` payload-identity evidence (`vortex_stdlib.cpp:3361-3381`) recorded with
  the `noneCell`-collision caveat (rust).

## Concessions recorded

- sarl-expert conceded both reversed R2 positions: Q8 `Opt<MicroVersion>` (its `return {}` =
  goal-fail premise was wrong — `vortex_vm.cpp:2284-2289` converts empty host-op outputs to
  `noneCell`) and Q5 cell-schema (its "strings first" was under-scoped — inference mints
  `<unknown>`/`<bottom>` pervasively).
- julia-expert conceded Q8 `Opt<MicroVersion>` over its R2 `Opt<Str>` after verifying
  payload-exactness end-to-end.
- vagent-expert confirmed all Q1–Q9 rulings with precision notes on Q3 ("zero producers" → zero
  *user-reachable* producers; `read_file`/`read_stdin` already yield `Result` at the host boundary)
  and Q8 (budget `none`→non-positive marshal per `toInt64(args[1])>0`).

## Round 4 scope

Re-review by the three non-converged critics only (julia-expert, vagent-codebase, vagent-expert),
focused on: (a) the MAJOR folds above landed correctly, (b) no new contradictions, (c) the two
precision notes (Q3 user-reachable-producers phrasing, Q8 budget marshal) are reflected. The five
CONVERGED critics' domains were touched only by MINOR wording fixes; per the skill's focused-round
rule they are not re-invoked unless a MAJOR lands.
