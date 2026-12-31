# Round 10 critique: Xanadu / ZigZag Purist (P39 "Full-Range Map Values" re-verification)

**Target**: `design/vagent-harmonization-and-missing-features-implementation-plan.md` — P39 delta:
Track 1C item 5, Track 4C item 5, §7.1 test row, §8 register rows P37/P39, §9 additions.
Cross-checked against companion docs and live source.

*Condensed from the agent's full report (Explore mode, no write access; full output preserved in the
session transcript). Every load-bearing claim independently re-verified.*

**Tally**: r9 findings — 5 MINOR, all FIXED. Disposition follow-on fixes — all verified. New this
round: 0 BLOCKING, 0 MAJOR, 3 MINOR (all trivial spec-precision).

## 1. R9 re-verification — per-finding status — all FIXED

- **MINOR-1 (re-marking is replacement, not idempotent)** — FIXED. `linked()` guard idiom pinned
  (`executor.cpp:678–680`); `markCellRelocation` non-idempotent mechanism correct
  (`relocation_marks.hpp:69–77` fresh marker; `link` displacement `arena_manifold.cpp:1405–1435`).
- **MINOR-2 (fresh-link `valueCell` cite)** — FIXED (`:3745–3748` exact).
- **MINOR-3 (write-path enumeration named nonexistent/link verbs)** — FIXED; real sites enumerated
  with correct cites; `set_values`/`set_var` correctly exempt as link-encoded
  (`meta.cpp:3028–3044`).
- **MINOR-4 (clear-on-scalar-overwrite missing)** — FIXED and now *required* (`:337–341`).
- **MINOR-5 ("Scalar discriminator"/type-name glosses)** — FIXED; "emit channel" is now the uniform
  phrasing; grep confirms no stale gloss survives in plan or companion.

## 2. Disposition follow-on fixes — all verified against live source

- **`regenesisCycle` unified harvest** — gap verified real (`lineage.cpp:457` skip;
  `commitStateSide` Clears-not-Values; recipe exclusion `:454–462` load-bearing per `:447–453`
  comment); specified composition "target-keyed, slot-ephemerality-agnostic, recipe-filtered" is
  exactly right (`harvestRelocationTargets` `relocation_marks.hpp:106–114` is target-keyed, no
  recipe filter). `restateRefSlots` tail `:184–186` has no slot-ephemerality check — covers
  persistent slots once twins exist.
- **`isEphemeral` mint-gate locus** — verified: bit = static emit channel, mark = bit ∧ ephemeral
  referent; `exportImageToStore` refusal `vortex_stdlib.cpp:6696–6700` makes unconditional marking
  an export break. Read-side safety: unmarked persistent-referent payloads escaping into untyped
  channels re-mark via `storeVarRef` — same tolerated state var.slots carry today.
- **`mapSet` insert arms** — all payload sites verified (`keyCell` payload cells adjacent in each
  arm `:3716–3725`/`:3756–3765`/`:3787–3796`).
- **Store/read contract + V11 amendment** — coherent; closes r10-ergo MINOR-1 (enumeration now
  complete incl. §13 `agent-language.md:3390` and §15 `:3476`).
- **Event/Result deferred boundary + `CellRef` leak** — verified (`checker.cpp:2519–2528` K
  allow-list carries `CellRef` `:2522`, `MicroVersion` `:2523`; no `valType` domain check).

## 3. The superseded `()`/Unit claim — independently resolved

R9-zigzag's `()`/Unit cell-index classification was **wrong**; the codebase lane's three-cite
evidence is correct: `compiler.cpp:1653–1654` emits `copy(output, cells_->unit)` (payload copy of
empty-string value bits), `compiler.cpp:381–383` requires empty-string payload for Unit,
`executor.cpp:706–708` excludes `"()"` from ref-typed results. The plan's corrected scalar-channel
classification is accurate — emit channel is payload-kind, not whether the compiler internally
borrows a cell to hold the scalar.

## 4. Mechanism re-verification (passed checks, condensed)

- **Emit-channel partition** — complete and correct; no type falls through unclassified; pending
  lowerings gate storability not admission.
- **2-degree/topology/payload purity** — marks ride only `+d.mesh.relocation` POS → fresh `"cell"`
  marker; cell indices are `Int64` payload bits inside `valueCell`/`keyCell` — not links — so R8's
  ephemeral-link refusal is untouched; structural edges stay link-encoded and promote wholesale.
- **Deep-marks write paths** — every listed site writes payloads, not links; `VortexCore`
  channel-blind so marks apply at writing call site; `linked()` guard + mark-clearing both
  specified.
- **Consumer coverage** — publish/promote/restate chain verified; `regenesisCycle` unified harvest
  verified; `Cell`-key session scope verified (key payloads are the BST sort key; restatement order
  can invert ephemeral-index sort order → per-instance recursive session-scope is correct and only
  needed constraint).

## 5. New findings — 3 MINORs (all trivial spec-precision)

- **MINOR-1 (`:323–325`)** — the `storeVar` precedent sentence misattributes the marking half to the
  scalar-only cite range: `storeVar` (`:625–654`) implements only the *clear* half; the *mark* half
  lives in sibling `storeVarRef` (`:662–686`, `:675–680`). The pair is named correctly at `:299`.
  Fix: cite the pair `executor.cpp:625–686`.
- **MINOR-2 (`:347–349`)** — hand-rolled mint census names 2 of **8** `makeCell("cell")` sites: also
  `executor.cpp:1949–1953` (agent-field init, `refTypedResult`-gated),
  `meta.cpp:1729–1730`/`:1737–1738`/`:1790–1791`/`:3771–3772` (reify/ref-record),
  `bootstrap.cpp:176–177` (module graft `addRefRecord`). "Don't add a fourth" miscounts.
- **MINOR-3 (`:321–322`)** — `createList` defined at `vortex_stdlib.cpp:3606–3613`, outside cited
  `:3624–3641` (which covers `pushBack`/`pushFront`); `valueCell` `:3926–3930` cite exact.

## 6. Observations (non-findings)

`:1062–1063` "every non-scalar lowering already yields one" elides `Opt`-`none`'s scalar-0 arm
(defensible under per-store rule); `:351–352` communicated rule elides `isEphemeral` gate (fully
stated `:443–448`); `:428` "post-promote (in-session)" mildly overstates in-session case; `:373–374`
`sealLocalSpool` cites identify callee + different caller (actual call `mesh_value.cpp:230`);
`:283–284` `Bottom` inference sites (`:2948`,`:2964`) not cited; `storeVarRef` marks unconditionally
vs P39 map slots gating — asymmetric but consistent (re-mark tolerance); `agent-language.md`
"twenty-seven proposals" → twenty-eight with P39 implied; `executor.cpp:1949–1953` agent-field mark
site is `refTypedResult`-gated, predates P39's gate, not a map-slot path.

## 7. Verdict

The P39 delta survives re-verification: emit-channel partition correct including
`()`/`Unit`/`Duration`/`Time` scalar cases; deep-marks discipline enumerates every real
payload-write site with `linked()` guard and clear-on-scalar-overwrite; store/read contract coherent
reference semantics with V11 amendment fully scheduled; consumer set covered by unified
target-keyed/slot-agnostic/recipe-filtered harvest; `isEphemeral` gate correctly at mint sites;
deferred boundary has dual formation-site enforcement; no `CellRef`-as-surface or stale
scalar-whitelist wording survives. All three new MINORs are citation/enumeration precision pins —
none touches a mechanism.

VERDICT: **CONVERGED** — 0 BLOCKING, 0 MAJOR, 3 MINOR
