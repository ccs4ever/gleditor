# Round 7 critique: PL Design & Ergonomics Expert (vagent-harmonization plan) — FINAL

**Repo root**: `/data/git/gleditor-restore/.worktrees/metacircular-compiler` — all paths below are
relative to it.

**Target**: `design/vagent-harmonization-and-missing-features-implementation-plan.md`

**Cross-checked against**: `apps/common/xanadu/vagent/{checker,parser,decls,compiler,executor}.cpp`,
`apps/common/xanadu/vortex/{vortex_stdlib,vortex_core,vortex_vm,worker_context}.{cpp,hpp}`,
`apps/common/xanadu/zigzag/arena_manifold.cpp`, `design/vagent-agent-language.md` (§10.4, §12.3),
and the R6 register (`r6-ergo.md`, `r6-zigzag.md`, `r6-disposition.md`).

Tally: 0 BLOCKING, 0 MAJOR, 5 MINOR (all new, all precision pins — §4). The R6 MAJOR is resolved;
the surface-coherence questions all answer clean (§3).

______________________________________________________________________

## 1. R6 MAJOR Re-Check — bridge execution half: **RESOLVED**

Track 4C item 6 (plan `:913–929`) now names the dispatch half end-to-end; every load-bearing
claim verifies against live code:

- **Module path real**: `buildZigzagModule` at `vortex_stdlib.cpp:5840` exports all six §10.4
  names — `make_cell`/`text_of`/`set_text`/`set_value`/`resolve_dim`/`promote` at `:5944–6015` —
  each a `vm_.mintOpcode(OpcodeKind::Nop, "#ZZ_*")` + `bindInput`/`bindOutput` +
  `routineBindings_` + `exportSymbol`; `moduleBuilders_` registers `"std:zigzag"` at
  `vortex_stdlib.hpp:616`. Impls `zzMakeCell`…`zzPromote` sit at `:7225–7300` as cited.
- **Host-call-only claim exact**: `#ZZ_*` arms run inside `VortexStdLib::call`'s
  `opName.starts_with("#ZZ_")` block (`:2899–3023`; the plan's `:2899–3012` clips PROMOTE's arm
  at `:3012–3022` — cosmetic, MINOR-4), and `executeOpcodeBody` treats `Nop` as `default: break`
  (`vortex_vm.cpp:2138–2141`) — inert in-VM, so "lowering emits the host-call form, never raw
  opcodes" is the *only* correct instruction. The substrate exists where needed:
  `VagentExecutor::operator()` already receives `WorkerContext &ctx` (`executor.hpp:121–122`)
  and `WorkerContext::stdlib` is a `VortexStdLib` (`worker_context.hpp:75`) with
  `call(path, args)` resolving `"std:zigzag/<op>"` → op cell → `#ZZ_*` dispatch.
- **Classification-order claim exact**: `metaVerbNameOf`'s `Field` arm
  (`decls.cpp:319–321`) returns `callee.text` — the bare field name — with no qualifier
  inspection, so `zz.make_cell` *would* mint `meta:make_cell` (`decls.cpp:496–500`) and execute
  the meta arm (`executor.cpp:1078–1092`: scalar→`makeScalarCell`/`makeCell`→int64 index —
  correctly noted as *different* from §10.4's `Str → CellRef`). "Zigzag dispatch precedes
  `isMetaCall`" is the right rule and is now stated.
- **`make_cell` dual-import outcome coherent**: checker-side, appending the zigzag signature
  block after the `metaCallable` block (`checker.cpp:1098–1182`, function tail `:1183–1186`)
  makes unqualified `make_cell` resolve `Cell` under dual imports while `zz.make_cell`
  (qualifier ≠ meta alias, `checker.cpp:1094–1096`) falls through to the zigzag table — matching
  the stated "unqualified keeps `std:meta`" rule on both sides of the boundary.
- **`resolve_dim`/`dim_named` coexistence verified**: `dim_named` is a landed `std:meta`
  signature `Str → Opt<Cell>` (`checker.cpp:1131–1132`); `resolve_dim` is a new name — no
  nominal collision, and the qualified/unqualified split keeps `CellRef`-typed `resolve_dim`
  distinct from meta's `Cell`-typed `dim_named`.
- **P37 row can hold the fix**: register row (`:1127`) now lists `decls.cpp`/`executor.cpp`
  plus the dispatch/precedence/session-scope summary; Track 1C item 5's bridge clause
  (`:262–265`) names `CellValue`/`ZigzagError` scalars-whitelist admission and
  `Result<T,E>` generic-constructor admission and points at item 6. R6 MINOR-1 resolved.
- **Sibling fixes verified**: `HardUnwrap`/`SoftUnwrap` added to Track 4C item 1 (`:898`);
  V-restriction site named (`:290`, residual in MINOR-2); duplicated bridge justification
  removed (`:249–265` reads single-claim).

Net: the admitted `CellRef` key type is now producible *and* executable — the R6 failure class
("declarable-but-uninhabitable, one layer down") is closed.

## 2. Other R6 Items — Verification

- **Session-scope contract** (zigzag Z6-01 disposition, plan `:297–306`): the four-part
  persistence analysis is accurate — `compareCellValues` numeric int64 compare
  (`vortex_stdlib.cpp:105–110` region), BFS mint order (`arena_manifold.cpp:1808+`),
  `extraRoots` slot-scan order (`relocation_marks.hpp:95`), `restateRefSlots` vagent-local
  early-return (`lineage.cpp:149–152`, restated `:186`). The Phase-1 contract — session-scoped
  `Map<CellRef,V>`, rebuild via fresh root + `keys_ref`/`setRef` reinsert after any
  `promote`/image boundary, surrogate deferred — is stated in the clause *and* the P37 row.
- **`valueCell` unmarked-write cite exact** (`vortex_stdlib.cpp:3926–3930`); "`link` displaces"
  cite exact (`arena_manifold.cpp:1405–1435` — `displacedUs`/`displacedIt` clearing at
  `:1422–1431`). The V-restriction rationale is sound: `CellRef` values would need value-side
  mark minting plus unspecified `*_vref` ops.
- **`#ENV_ARGS` shape cite** — see MINOR-4(a): the binding at `:7325–7328` is `buildEnvModule`'s,
  not `zzPromote`'s (which is a plain method, `:7267–7300`, no opcode binding).
- **Track 4E item 3 cross-reference fair**: `std:hypertime` uses the identical pattern —
  `#HYPER_*` Nop exports (`buildHypertimeModule` `:7680–7724`) dispatched host-side in `call`
  (`:3112–3197+`) — so "one mechanism, two modules" is literally true; item 6 effectively
  specifies the vehicle 4E item 3 (`:1010–1011`) only names.

## 3. Surface-Coherence Re-Check (assigned questions)

**Q1 — qualifier-keyed signature table + dispatch-precedes-meta-verb: COHERENT.** The two-sided
rule is symmetric and each half is pinned to a verified mechanism: checker-side, block order
(meta before zigzag) plus the `qualified = !qualifier || *qualifier == alias` predicate
(`checker.cpp:1049–1050` shape) yields "unqualified `make_cell` → `std:meta`, alias-qualified →
`std:zigzag`"; exec-side, zigzag-first classification prevents the qualifier-blind
`metaVerbNameOf` Field arm from cross-routing `zz.make_cell` into `meta:make_cell`. The residual
ambiguity — which decls.cpp predicates the zigzag arm extends and whether unqualified
non-colliding names route — is a precision pin, not a design hole (MINOR-1): "lower `std:zigzag`
calls" denotes calls the checker resolved to the module, and the spec's own idiom
(`import std:zigzag (promote)`, `agent-language.md:3229`) makes unqualified the primary style the
checker table's `!qualifier` disjunct already admits.

**Q2 — session-scoped `Map<CellRef,V>`: ACCEPTABLE Phase-1 contract.** The alternative
(promotion-stable sort surrogate) is genuinely deferred with its mechanism named, and the
limitation is *honest*: stated as contract in clause and register, with a deterministic rebuild
protocol (`keys_ref` + `set_ref` under new payloads) rather than silent corruption. The failure
mode it prevents (post-reload BST-shape/key-payload inversion → deterministic lookup miss masked
by rank-walk iteration) is real and correctly analyzed. For Phase 1 this is the right trade —
the surface says what it does.

**Q3 — deferred `CellRef` values + deferred surrogate: HONEST.** `V ∈ {Str, Int, Float, Bool}`
exactly matches `CellValue`'s scalar variants (`vortex_core.hpp:30`); the rejection rule, its
enforcement site, the rationale (unmarked `valueCell` writes, unspecified `*_vref` ops,
link-displaces), and the revisit trigger are all stated. Nothing in the surface pretends
`Map<Str, CellRef>` or post-promotion key stability works. The two deferrals are named, scoped,
and non-overlapping.

## 4. New Findings — MINOR only

### MINOR-1 — Exec-side matcher scope and sibling predicates unnamed; unqualified-call rule implicit

Item 6 pins order vs `isMetaCall`/`metaVerbNameOf` but the actual mint/gate sites are its
siblings: `hostVerbOf` (`decls.cpp:333–339`), `bodyHasHostVerb` (`:353–359`), and
`mintHostStep`'s `metaVerbNameOf` branch (`:496–500`). Without zigzag arms there, a statement or
`let` binding whose RHS is a zigzag call is not recognized as a host verb at all — it falls to
ordinary scalar lowering and dies at the non-`run` refusal (`compiler.cpp:1155–1158`). Related:
the plan never says whether the exec matcher is import/alias-aware for *unqualified* callees.
The checker table (mirroring hypertime's `!qualifier ||` disjunct) admits unqualified
`promote`/`text_of`/`set_text`/`set_value`/`resolve_dim` under `import std:zigzag`, and
`import std:zigzag (promote)` + bare `promote(x)` is the spec's own call idiom — a Field-only
exec matcher would leave 5 of 6 names checkable-but-unexecutable, the exact failure class item 6
exists to fix. One clause naming the predicate sites and the unqualified rule (zigzag check
mirrors `Checker::function`'s import/qualifier resolution; unqualified `make_cell` is the sole
carve-out to `std:meta`) closes it. Not MAJOR: "lower `std:zigzag` calls" already denotes
checker-resolved calls, and the meta-verb mirror mechanically extends every predicate.

### MINOR-2 — K/V restriction covers the literal path only; `validateType` annotations unrestricted

"`CellRef`/compound values rejected with `TypeMismatch` at the `Map<K,V>` type-formation check
beside the key whitelist (`checker.cpp:2520–2526`)" names the `ExprKind::Map` *literal*
inference site — which checks `keyType` (`:2519–2528`) and never `valType`. `validateType`
(`:753–773`) is the annotation gate for `Map<K,V>` parameter/result/field types and restricts
neither argument: `Map<Str, CellRef>` and `Map<Cell, V>` remain declarable-but-uninhabitable —
the same pattern the clause cures for literals. The hole applies to the K-narrowing too
(`MicroVersion`/`Cell` stay in the `:754–757` scalars list). One clause — "or `validateType`
gains the same K/V arm for `Map`" — closes it; non-blocking since no value of those types can be
constructed either way.

### MINOR-3 — §10.4-signature ↔ `#ZZ_*`-return adaptation unspecified

The checker registers §10.4 signatures but the host ops return different shapes:
`set_text`/`set_value` are `()` in §10.4 (`agent-language.md:1994–1995`) yet `#ZZ_SET_TEXT`/
`#ZZ_SET_VALUE` return `Bool` (`:2996`, `:3003`); `text_of: Str` vs `#ZZ_TEXT_OF`'s `{}` on
invalid cell (`:2982–2988`); `promote: Result<MicroVersion, ZigzagError>` vs `#ZZ_PROMOTE`'s
`{version-string}`/`{}` (`:3012–3022`) requiring the Str→`std:hypertime:parse`→`MicroVersion`
wrap Track 4D item 2 documents (`:957`); and `budget: Opt<Int>` must adapt to the int64
`maxOps` (`:3016`). "Lowering emits the host-call form" does not say how arguments/results are
adapted — one clause (adapt-at-lower, or align signatures to impl) pins it.

### MINOR-4 — Citation slips in item 6

(a) "`zzPromote`'s `#ENV_ARGS` binding at `:7325–7328`" — that binding is `buildEnvModule`'s
(`:7324–7332`); `zzPromote` (`:7267–7300`) is a plain method with no opcode binding. The intended
referent is presumably the `mintOpcode(Nop,…)`+`bind`+`routineBindings_`+`exportSymbol` shape —
`buildZigzagModule` itself or `#ENV_ARGS`'s binding, not "zzPromote's". (b) "#ZZ_* ops …
(`vortex_stdlib.cpp:2899–3012`)" — the `#ZZ_` dispatch block runs `:2899–3023`; PROMOTE's arm is
`:3012–3022`. Cosmetic, but this plan's standard is exact cites.

### MINOR-5 — Track bookkeeping: Target Files omission + test-row wording vs session contract

(a) Track 4C's Target Files (`:889–893`) lists only `compiler.cpp`, but item 6 modifies
`decls.cpp` (verb minting) and `executor.cpp` (verb dispatch at `:835` chain) — the P37 register
row has both (`:1127`); mirror them into the track header. (b) The P37 test criterion "`CellRef`
keys survive `promote` via `refCell` marks" (`:1090`) reads as post-promote lookup correctness,
which the session-scoped contract explicitly disclaims; pin it to mark-restatement (keys remain
valid refs) plus the rebuild protocol, or a literal test-reading asserts the forbidden guarantee.

## 5. Verdict

Every R6 finding is resolved or narrowed to a precision pin: the bridge now schedules its
execution half with verified mechanism and citations; the qualifier-keyed table +
dispatch-precedence rule is a coherent two-sided contract; the session-scoped map and the
`V`/surrogate deferrals are honest, named, and non-overlapping. The five MINORs are wording and
predicate-site pins an implementer resolves mechanically — none leaves a load-bearing hole, an
unspecified mechanism, or a dishonest surface.

VERDICT: CONVERGED
