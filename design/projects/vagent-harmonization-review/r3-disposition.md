# Round-3 Disposition — convergence check

All six critics reported against the tree through `53aadc62`+working edits.
**Tally: 0 BLOCKING, 4 MAJOR** (zigzag 2, writer 1, codebase 1).
Verdicts: ergo/vortex/architect **CONVERGED**; zigzag/writer/codebase NOT CONVERGED —
all majors since fixed or dispositioned.

## MAJOR dispositions

| # | Finding | Ruling |
|---|---------|--------|
| zigzag M1 | `Opt<scalar>` none arm stores ephemeral `int64(noneCell())` unmarked | **ACCEPTED-DEFERRED** — real hole, but marking cannot heal it (see M2); deliberate unmark documented at `compiler.cpp:2372–2377` + §6.5 |
| zigzag M2 | Sentinels restate to per-promote twins ≠ per-arena mints; `[]` twin fabricates `["[]"]` | **ACCEPTED-DEFERRED, elevated** — marks provably cannot heal sentinel identity; only persistent canonical cells or scalar sentinel (`storeVarRef int64{0}` precedent) closes it. Recorded §6.5 `:1576–1589` as the named-only remedy + promote-boundary test requirement |
| writer M1 | §10.1 `:1808` still claimed `or` unimplemented | **FIXED** — records landed eager `#BOOL_OR` + the real residual (spec says short-circuit; eager-vs-short-circuit diverges for failable Bool operands — semantic/doc decision owed) |
| codebase M1 | `Scalar::Bottom` under-marks (`term.field`/unknown-`run` yield cell indices) | **FIXED** — `Bottom`→mark in both `payloadMayBeCellRef` switches (`compiler.cpp:2400–2405`,`:2415`), matching `Any`'s uncertainty posture |

## MINOR dispositions (applied)

- codebase MINOR-1 / writer MINOR-3 / vortex MINOR-1 (convergent): dead `DeclKind::Uses`
  arm in `capacityNames_` — removed + comment corrected (`decls.cpp:118–132`).
- codebase MINOR-2: marks bitmask raw `1`/`2` literals → `xanadu::mapSetMarkKey/Value`
  constants at all three sites + `foreign_op_handle.hpp` include.
- zigzag MINOR-1: `types_.at`→`find`-or-`Scalar::Any` fallback (conservative mark).
- writer MINOR-1/codebase MINOR-5: Track 4C/1D stale cites re-anchored (default arms
  `:2019–2021`/`:3124`, `#STR_AT`→`StrSlice`/`emitIndex :3890–3928`, decls/checker
  cites throughout item 6).
- ergo MINOR-1: stale `Unary "?"`/`"!"` comments corrected (postfix forms are
  SoftUnwrap/HardUnwrap kinds; prefix `!` is generation/unwrap).

## MINOR dispositions (recorded, not applied)

- `Opt<any>` vs `Opt<V>` marks differ by producer spelling (`m.get(k)` vs `m[k]`) —
  over-marking is safe; `receiverRich` refinement unused (codebase MINOR-3, vortex MINOR-3).
- `Opt<()>` marks while `Opt<Int>` doesn't — exotic edge, inconsistent but harmless
  direction (vortex MINOR-4).
- `effectSigs_` populated during ordered decl walk, not upfront — pre-existing
  asymmetry (vortex MINOR-5). **LANDED**: the `Lowerer` ctor pre-pass now calls
  `noteEffectSigs` per capacity decl alongside `capacityNames_`, so an effect
  call lowered before its capacity decl still mints `effectcall` (deadline +
  preempts intact). Pinned by
  `VagentAdapterTest.EffectSignatureResolvesAcrossDeclOrder`.
- Pseudo-capacity builtins (`Clock`/`Schedules`/`Logging`/`Accepts`) now
  compile-refuse where they runtime-refused — fail-fast, arguably better, unrecorded
  behavior change (vortex MINOR-2).
- Doc-sync enumeration widened (ergo MINOR-2/4): reserved-word list, V14/V18, §8.2
  bullet, guide precedence/keyword/search sections, broken worked examples
  (`agent-language.md:829,:832`, guide `:1173,:1176,:1189,:1192`,
  `vagent-language-harmonization.md:531,:237`), ~14 missing builtin-table entries,
  prefix-`!` guide coverage + Opt-arm semantic question (`!opt` hard-unwrap vs
  generating-soft — owner decision).
- Guide `if opt`/`not opt` on bare `Opt` semantically wrong — latent behind unwrap
  emit, now reachable; needs `if [x]` spelling guidance (ergo MINOR-5).
- Promote-boundary test for the map channel — ledger-required, queued with sentinel work.
  **LANDED**: `VagentMarksTest.MapSetMarkedPayloadPromotesAndRestates` drives the
  real `stdlib.mapSet` → harvest → `promote` → `restate` → twin check.
- `syncMark` clear-path dim lookup per overwrite — perf-only, cacheable (zigzag MINOR-4).
- Proposal Register file-list audit — U-RB2 still pending (codebase MINOR-4, vortex confirms).
- Track 1C `:490`/1D `:534`/`:537` cite drift — U-RB1 class (architect MINORs).

## Landed in the r3 window (code)

- `SoftUnwrap`/`HardUnwrap` preflight + emitValue cases: `opt?`→`#OPT_IS_SOME` gate →
  `#OPT_UNWRAP` vs `cells_->fail`; `opt!`→`#OPT_UNWRAP_HARD` + `#OPT_IS_SOME`
  `-d.contract` precondition → `ContractViolationKind::Precondition` on none.
  Test: `VAgentCompilerTest.PostfixUnwrapSoftFailsHardViolates`.
- `Scalar::Bottom` marks; `types_.find` fallback; `mapSetMarkKey/Value` constants;
  dead `Uses` arm removed. Vagent surface: 34-failure pre-existing baseline held.
