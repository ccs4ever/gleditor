# A4 — VAgent Metacircular / Metaprogramming-Impl Doc Alignment Review

**Audited documents:**

- `design/vagent-metaprogramming-implementation.md` (626 lines) — phased plan (v5) for the
  `code"…"`/`Code<T>`/`splice`/`static` frontend and the `std:meta` reflection/mutation surface
  (Phases 0–6).
- `design/vagent-metacircular-compiler.md` (714 lines) — the U-M1 metacircular-compiler
  architecture/design doc (D1–D7 decisions, P1–P8 proposal register, staged path to self-hosting).
- `design/vagent-metacircular-compiler-implementation.md` (882 lines) — the staged, parallelizable
  implementation plan (baseline `9d91bfdc`, Stages 0–7, Tracks A–F/A2/B, proposal register P1–P14).

**Decision set audited against:** D1 ambient scan-fragment idiom (`def is_x(): Int { any(SET) }`,
call-site `c ? is_x()`, `in_class`/`scan_class`/`scan_*` dropped, charsets as agent `var`s, `scan_*`
inlined as `src ? (tab(many(SET)) | "")`, `?` in goal position, no `== true`, parenthesized
`(c ? is_x()) & y`, `not (c ? is_x())`, `if c ? is_x() then true else false` only when a Bool value
is required, query ops read-only, `many` fails on empty, bare scan fails closed); D2 `?` retained
(P33 Form B) alongside `scan … with {}` (Form A); D3 `match` over `|`/Map for literal dispatch; D4
Bool-vs-goal boundary — `== false`, `!= true`, `!= false` are goal traps because comparisons yield
operand values; D5 phantom names — `bal`/`tab_end` checker-admitted but compiler-refused,
`believes`/`findall`/`for believes`/ scalar `believes` refused, `forget ?var` marshal-refused, host
verbs work only on clause bodies via `emitSpine` (member `def`s get no spine → silent `()`/`true`
stubs, suppressed by `image.stubbed`); D6 `find`/`upto` first-result-only; D7 `OpcodeKind`=68,
`isReservedWord`=69, `goal`/`plan` legal top-level and member, `predicate`/`question`/`event`/
`record` top-level-only, Map exposes only `get`/`has`/`keys`/`len`, `match` separators `;`/newline,
`?` precedence 2, one-argument `pos` lowering dead code.

**Method:** read all three docs in full; checked every code sketch, staged step, work item, and
status/progress claim against the current tree. Docs were not edited.

**Worktree state note:** the impl doc's baseline is `9d91bfdc`; **140 commits** landed under
`apps/common/xanadu/vagent/` since (through `68a0a1ef`, 2026-11-12), including the scan-opcode enum
extension, the `stdlib/*.vagent` scaffold, the adapter/executor TUs, `wake(pid)`, the 91-tag
`kR1AstKinds`, `bootstrap.cpp`, `r1_ast.cpp`, `host_compile.cpp`, and most of the P1–P14 machinery
the plan prescribes. Staleness below is measured against that tree.

## Per-doc tally

| Document                                         | BLOCKING | MAJOR | MINOR | INFO | Verdict        |
| ------------------------------------------------ | -------- | ----- | ----- | ---- | -------------- |
| `vagent-metaprogramming-implementation.md`       | 0        | 2     | 1     | 1    | NEEDS-REVISION |
| `vagent-metacircular-compiler.md`                | 1        | 2     | 1     | 1    | NEEDS-REVISION |
| `vagent-metacircular-compiler-implementation.md` | 2        | 3     | 2     | 1    | NEEDS-REVISION |

## Verified-aligned checks (no findings)

Confirmed against source so the negative space is on record:

- **D1/D2 scan surface:** none of the three docs prescribes removing `?`, nor any
  `in_class`/`scan_class`/`scan_*` helper, `is_x(c:Str)` signature, `let res := c ? any(…)` wrapper,
  `== true` on scans, or subject-taking scan builtins. `parser.cpp` keeps binary `?` at precedence 2
  non-associative (`parser.cpp:65-67`, comment `:46`) and desugars `scan s with {…}` to `s ? body`
  (Form A alongside Form B — D2). `compiler.cpp:3028-3040` lowers `?` to `ScanPush`/`ScanPop`;
  `:4230-4286` lowers `tab/move/match/many/upto/any/find/ pos/subject` to the `Scan*` opcodes. The
  impl doc's Stage-7 "character-classification helpers (`is_space`, `is_digit`, `is_alpha`) over
  `byte_at(s, idx)`" describes byte classifiers — the shipped stdlib's actual shape
  (`stdlib/lexer.vagent` `is_ident_start`/ `is_keyword`/`is_whitespace` defs) — not the D1
  ambient-goal char predicates; no conflict.
- **D3/D4:** no `|`-for-literal-dispatch, no `== false`/`!= true`/`!= false` goal traps, no
  `m.values()`/`m.contains` anywhere in the three docs. (stdlib `checker.vagent:113`'s
  `left == right | left == "Cell"` is shipped code, not doc text.)
- **D5 phantom names:** `believes`/`findall` appear only where correct — the metaprogramming impl
  doc lists them inside the checker's `static`/`code"…"` *refusal* set
  (`vagent-metaprogramming-implementation.md:184`), and the impl doc lists `"believes"` as an R1
  kind tag (checker parity — see B3 for the rest of that list's problems). No doc claims `bal`,
  `tab_end`, `believes`, `findall`, `for believes`, or scalar `believes` work; none claims
  `forget ?var` marshals.
- **D6:** no `find`/`upto` generator claims; `find`/`upto` appear only in C++ cite contexts.
- **Counts:** no doc cites a wrong `OpcodeKind`/`isReservedWord` *count* as a bare number — the
  count errors are structural (see B1/B2/M6 below). `isReservedWord` currently has 69 entries
  (`token.cpp:8`), `kLastOpcodeKind = OpcodeKind::ScanSubject` (`vortex_vm.hpp:146`).
- **Map API / decl placement:** no doc prescribes `values()`/`contains`, and none claims
  `predicate`/`question`/`event`/`record` work as members or `goal`/`plan` are refused.
- **`learnGate` "never `validate`" claim still true:** `metacircular-compiler.md`'s D4/P8 rationale
  verified — `meta.cpp:1998-2011` `learnGate` runs `headShape`+`learnable` with an explicit "No
  validate arm" comment (P8 genuinely pending). `graftable` does run `validate(runReachable)`
  (`meta.cpp:1989-1993`) as the doc says.
- **Quine oracle consistent:** impl doc Stage 7's "graph-isomorphic modulo serial-keyed labels …
  `registration(h) == "committed"`" matches `metacircular-compiler.md:515-518` and the landed
  `registration`/`registerCode` machinery (`meta.cpp:2972-2982, 3224+`).
- **`CompactOpNode` 64-byte claim verified:** `compact_op.hpp:191`
  `static_assert(sizeof == kCacheLineBytes)`; the impl doc's merge Step-M4 claim "None of P1–P14
  alter `sizeof(CompactOpNode)`" is accurate.

## Findings

### BLOCKING

#### B1 — "`RunResume` — the enum's last ordinal" is false; `isOpCell` ceiling excludes scan ops

- **Doc:** `design/vagent-metacircular-compiler.md` — "The registration asymmetry" section (lines
  ~180-200; titled "the load-bearing constraint" in the source): "`MetaRuntime::isOpCell` is
  content-based against `linkedCeiling`, minted as `OpcodeKind::RunResume` — **the enum's last
  ordinal** (`meta.cpp:93-94,313-321`). So `runFragment` *recognizes* a runtime-minted graph across
  the whole enum…"; echoed at line ~186 ("`RunCall`/`RunResume` (the newest ordinals)") and line
  ~218 ("the `MetaRuntime` walk (ceiling `RunResume`)").
- **Stale claim:** `RunResume` is not the last ordinal. The scan extension appended ScanPush,
  ScanPop, ScanTab, ScanMove, ScanMatch, ScanMany, ScanUpto, ScanAny, ScanFind, ScanPos, ScanSubject
  *after* `RunResume` (`vortex_vm.hpp:129-142`); `kLastOpcodeKind = OpcodeKind::ScanSubject`
  (`:146`). `isOpCell`'s ceiling is still minted as `OpcodeKind::RunResume` (`meta.cpp:98-99`;
  `isOpCell` at `meta.cpp:333-341`), so every scan-op cell fails the `0 <= ordinal <= ceiling` test.
- **Correct position:** the false fact conceals a real registration/validation gap, not a cosmetic
  one. `validate` requires the graph root to satisfy `isOpCell` (`meta.cpp:533-535`);
  `collectCoveredOps`/`registerCode` only enqueue cells where `isOpCell(cell)` holds
  (`meta.cpp:3112-3138`). Scan-op cells are therefore invisible to both: any fragment containing D1
  scan fragments — `src ? (tab(many(SET)) | "")` lowers to `ScanPush`/`ScanTab`/`ScanPop` cells
  (`compiler.cpp:3028-3040`, shipped at `stdlib/lexer.vagent:42,46,50`,
  `stdlib/parser.vagent:34,38,42,48`) — cannot be `validate`d or `register`ed through `std:meta`,
  and its opcodes never reach `opcodeMap_`, so `VortexVM::step` faults on them. The doc's own D3/E1
  registration design ("`register` must be the only post-genesis map-writing surface", §4) cannot
  carry the scan ops the metacircular frontend must emit unless the ceiling, the `kArity`/`kImpure`
  tables (`meta.cpp:108-171` — no scan rows), and the `validate` switch gain scan-kind coverage.
  Cites are stale too: `meta.cpp:93-94,313-321` → actual `:98-99,333-341`; `getOpcodeKind` is
  `vortex_vm.cpp:177-187`, not `:190-202`.
- **Suggested fix:** correct "the enum's last ordinal" → "`ScanSubject` is the last ordinal;
  `linkedCeiling` (`meta.cpp:98-99`) still mints `RunResume` and must be raised to `kLastOpcodeKind`
  with arity/impure/validate rows for the `Scan*` kinds before any scan-bearing fragment can
  register"; refresh the `meta.cpp`/`vortex_vm.cpp` cites; and add the ceiling gap to the P-register
  as an explicit work item (it is the same gap the impl doc's B2/P9 rewrite must cover — keep the
  two docs consistent).

#### B2 — P9 `kLastOpcodeKind = RunResume` literal would regress the bound below the Scan\* kinds

- **Doc:** `design/vagent-metacircular-compiler-implementation.md` — Stage 0 §1.1 (lines ~96-113)
  and §3 Stage 0 item 1 (lines ~250-256): "Introduce Band A (`StrLen`, `ByteAt`, `StrSlice`,
  `IntToStr`, `StrToInt` placed before `kLastContentDecodableOpcode = OpcodeKind::FieldSet`) and
  Band B (`RunCall`, `RunResume`, bounded by `kLastOpcodeKind = OpcodeKind::RunResume`)"; Proposal
  Register **P9** (line ~877); merge step M2 (lines ~838-840) assumes `vortex_vm.cpp`/`meta.cpp`
  "use the band predicates instead of hardcoded `OpcodeKind::FieldSet` / `OpcodeKind::RunResume`".
- **Stale claim:** `kLastOpcodeKind = OpcodeKind::RunResume` — true at baseline `9d91bfdc`, false
  now. The scan extension appended ScanPush, ScanPop, ScanTab, ScanMove, ScanMatch, ScanMany,
  ScanUpto, ScanAny, ScanFind, ScanPos, ScanSubject *after* `RunResume` (`vortex_vm.hpp:129-142`),
  and `kLastOpcodeKind = OpcodeKind::ScanSubject` (`:146`). `isRegistrableOpcode` already spans the
  full enum through `ScanSubject` (`vortex_vm.hpp:155-159`); `isContentDecodableOpcode` bounds at
  `FieldSet` (`:149-153`). The five string ops P12 "adds" already exist inside the enum ahead of
  `FieldSet` (`vortex_vm.hpp:70-82` region) — Band A's described move is already landed.
- **Correct position:** Implementing the P9 text verbatim writes
  `kLastOpcodeKind = OpcodeKind::RunResume`, which makes `isRegistrableOpcode` return false for
  every scan opcode. The metacircular frontend *must* emit scan ops — the D1 idiom
  `src ? (tab(many(SET)) | "")` lowers to `ScanPush`/`ScanTab`/`ScanPop` cells
  (`compiler.cpp:3028-3040`, shipped in `stdlib/lexer.vagent:42,46,50`,
  `stdlib/parser.vagent:34,38,42,48`) — so Stage 5–7 fragments would be unregistrable and fault at
  `VortexVM::step`. The same staleness lives one level down: `MetaRuntime`'s `linkedCeiling` is
  still minted as `OpcodeKind::RunResume` (`meta.cpp:98-99`), so `isOpCell` (`meta.cpp:333-341`) is
  false for scan-op cells — `validate` refuses graphs rooted at them (`meta.cpp:533-535`), and
  `collectCoveredOps`/`registerCode` never enqueues them (`meta.cpp:3112-3138`).
  Registration/validation of any scan-bearing fragment is impossible until the ceiling, the
  `kArity`/`kImpure` tables (`meta.cpp:108-171` — no scan rows), and the `validate` switch gain
  scan-kind coverage. M2's claim that `meta.cpp:94` "uses the band predicates" is also wrong — it
  uses the `RunResume` literal.
- **Suggested fix:** Rewrite P9/Stage-0 as "bands and predicates already landed; keep
  `kLastOpcodeKind = ScanSubject`; expose `VortexVM::scopedDepth()`" and add an explicit work item:
  raise `binds.validate.linkedCeiling` to `kLastOpcodeKind` (or `ScanSubject`), add
  arity/impure-kind rows and `validate` arms for the `Scan*` kinds, and re-run the
  `register`/`validate` gates on a scan-bearing fixture before Stage 5. Correct M2's `meta.cpp` cite
  and predicate claim.

#### B3 — "Canonical" R1 kind vocabulary is an 18-tag subset of the landed 91-tag `kR1AstKinds`

- **Doc:** Stage 4 §1 item 2 (lines ~660-664): "The canonical kind vocabulary is filed as data on
  `programRoot +d.ast.kinds` …: `"lit.int"`, `"lit.float"`, `"lit.bool"`, `"lit.str"`, `"lit.unit"`,
  `"ident"`, `"unary"`, `"binary"`, `"call"`, `"field"`, `"let"`, `"assign"`, `"if"`, `"block"`,
  `"list"`, `"cells"`, `"believes"`, `"code"`. (Note: `while` and `clause_count` are omitted per
  `VORTEX-5` as neither exists in VAgent's AST)."
- **Stale claim:** two errors. (a) The parenthetical is false — `while` is a real AST node:
  `parser.cpp:1576-1577` parses `while` → `ExprKind::While`, `checker.cpp:2039/2906` type-checks it,
  and `r1_ast.cpp:142,414` already marshals a `"while"` kind tag. `clause_count` is not an AST kind
  at all (only a `std::map` local in `decls.cpp:108`). (b) The 18-tag list is presented as *the*
  canonical vocabulary yet omits 73 of the 91 tags in the landed `kR1AstKinds`
  (`r1_ast.hpp:13-114`): `for`, `for.believes`, `findall`, `match`, `match.arm`, `term`, `record`,
  `map`, `tuple`, `range`, `index`, `safenav`, `coalesce`, `lit.microversion`, `lit.duration`, all
  eighteen `decl.*` tags, five `pattern.*` tags, two `unwrap.*` tags, ~25 statement/verb tags
  (`return`, `fail`, `yield`, `consume`, `emit`, `tell`, `untell`, `believe`, `forget`, `revise`,
  `spawn`, `adopt`, `achieve`, `ask`, `await.term`, `await.event`, `drop`, `install`, `uninstall`,
  `mount`, `unmount`, `stop`, `terminate`, `splice`, `static`), and the structural nodes (`program`,
  `import`, `param`, `plan.arm`, `contract`, `goalclause`). `marshalAstToR1` already implements the
  full 91-tag vocabulary (`r1_ast.cpp`) — the doc's spec contradicts landed code it cites as its own
  deliverable ("Provide `marshalAstToR1` … so Stage 5 and Stage 6 can be tested", line ~679).
- **Correct position:** the filed vocabulary must be the complete `kR1AstKinds` set (91 tags) — the
  in-language lexer/parser/checker/emitter cannot round-trip `while`, `match`, `for.believes`,
  `findall`, declarations, patterns, or postfix unwraps otherwise, and `checker.vagent`'s per-kind
  dispatch (Stage 6) would meet unrepresentable nodes. The sibling stdlib refactoring plan already
  flags the same inventory (`P-R3`: "fix invented tags → `kR1AstKinds` (91)").
- **Suggested fix:** replace the 18-item enumeration with "file the full `kR1AstKinds` vocabulary
  (91 tags, `r1_ast.hpp:13-114`) as data on `programRoot +d.ast.kinds`"; delete the
  `while`/`clause_count` parenthetical or correct it (`while` exists; `clause_count` was never an
  AST kind — the real decl tags are `decl.*`).

### MAJOR

#### M1 — "Owed substrate" preconditions, phase-6 gating, and `wake(pid)` item all stale

- **Doc:** "Preconditions — owed substrate this plan does not build" (lines 28-52): "no `Executor`
  callback inside `pumpOne`, no adapter TU, no bound agent cell or `d.clause` ranks exist" (lines
  36-37); "P4's approved `wake(pid)` … unimplemented — `mesh_actor` has `pending(pid)`
  (`mesh_actor.cpp:659`) but no `wake`, and `ActorExecution::message` is a non-optional
  `ActorMessage` (`mesh_actor.hpp:81`)" (lines 47-49); phase 6 items "(iv) P4's approved wake
  implemented" (lines 544-545) and "**Requires:** the actor executor + adapter `Executor` callback —
  adapter-gated, except (iv)'s `wake`/ `std::optional` mesh change, which is implemented and
  mesh-testable here" (lines 571-573).
- **Stale claim:** all four substrate pieces now exist. `adapter.cpp`/`adapter.hpp` and
  `executor.cpp`/`executor.hpp` are real TUs; `VagentExecutor` carries the full callback surface
  (`adapter.cpp:136-137,289-840`) and is invoked per turn (`adapter.cpp:427`); `runGenesis` is wired
  on the receive path (`adapter.cpp:506`); the executor runs inside `pumpOne` (`mesh_actor.cpp:697`
  `executor_(ActorExecution{…})`); `MeshActorRuntime::wake` is implemented (`mesh_actor.cpp:934`,
  declared `mesh_actor.hpp:285`) with `ActorExecution::message` now `std::optional<ActorMessage>`
  (`mesh_actor.hpp:109`); `d.clause` is a genesis-minted dim (`vortex_core.cpp:64`) and
  `binds_.agentCell` is bound (`meta.cpp` bind set). "Iterations 3–9 open" per
  `vagent-implementation.md` is also dated.
- **Correct position:** phases 5–6's "adapter-gated" markers and phase-6 item (iv) describe work
  that already shipped; the remaining owed pieces are the *consumers* (genesis-hook wiring on
  spawn/resume, the P16 flag windows, the checkpoint ceremony), not the substrate.
- **Suggested fix:** rewrite the preconditions block to "substrate landed through `68a0a1ef`;
  remaining gates are X, Y, Z"; mark phase-6 (iv) done and re-scope the phase-6 exit to the ceremony
  wiring that is actually outstanding; re-derive each phase's Requires line against the current
  tree.

#### M2 — Dimension enumerations stale: 12→17 apparatus dims, 19→22 cells, 13→23 agent dims

- **Doc:** lines 282-287 ("the twelve data-minted apparatus dims … the phase's tests supply them;
  phase 5's filing owns their persistent form — the twelve apparatus [dims]") and lines 398-403
  ("the twelve apparatus dims — file here … **system dims** `initGenesis` mints (`d.grab`…`d.role`,
  `vortex_core.cpp:50-69`) plus the `home`/`d.dims` genesis pair … — nineteen cells, eighteen filed
  names (`home` is a plain genesis cell, not a dimension); the thirteen V10 `std:agent` dims the
  adapter `ensureDimension`-mints").
- **Stale claim:** `kMetaDimensionNames` now has **17** entries — the 12 originals plus `d.lineage`,
  `d.kind-registered`, `d.pending-reg`, `d.ast.kinds`, and `d.marshal` (`lineage.hpp:62-68`;
  `d.marshal` is filed because `marshalTermExpr` mints it lazily and an unfiled name forks the fold
  — `lineage.hpp:58-61`). `initGenesis` mints **20** system dims (`vortex_core.cpp:51-76`: the doc's
  `d.grab`…`d.role` range now also includes `d.scan`, `d.stores`, `d.left`, `d.right`, `d.height`),
  giving **22 cells / 21 filed names** plus `attach()`'s `d.store-refs` (`kGenesisDimensionNames`,
  `lineage.hpp:43-55` — its own comment says "Twenty-two cells, twenty-one filed names, plus the one
  attach() adds"). `kAgentDimensionNames` is **23**, not thirteen (`lineage.hpp` ~:72+, comment "The
  twenty-three `std:agent` dims").
- **Correct position:** phase 5's filing spec enumerates a fixed name set; filing only the doc's
  list orphans the newer dims into promoted twins — precisely the failure mode the code comments
  warn about.
- **Suggested fix:** update all three enumerations to the landed arrays (cite
  `kMetaDimensionNames`/`kGenesisDimensionNames`/`kAgentDimensionNames` rather than hand-counts) and
  fix the `vortex_core.cpp` line range (`:50-69` → `:51-76`).

#### M3 — "Today" surface claims stale: the emit-arm/`runHostStep` gap shipped

- **Doc:** §2 table + prose (lines 47-59, 87-89): "no emit arm and no `runHostStep` dispatch reaches
  any of them — the `Meta` capacity has no installed provider, so all are engine-only today. That
  emit-arm gap is the smallest shippable increment and everything later depends on it."; §3.2 (lines
  254-258): "output today has nowhere to go … `reify`/`graft_*`/`learn_*`/`validate` are
  checker-accepted but have no emit arm — no in-language way to install a head into an agent, a
  clause onto a spine, a patch into the durable EDL, or to *verify* output from the language."; §7
  (lines 710-711): "machinery already implemented engine-side and accepted by the checker but
  unreachable from the language."
- **Stale claim:** the emit-arm gap is closed for clause bodies. `Lowerer::isHostVerb`/
  `hostVerbOf`/`isMetaCall` recognize host and `meta:*` verbs (`decls.cpp:283-441`); `emitSpine`
  mints the segment spine for clause bodies (`decls.cpp:1217-1290`, invoked from `lowerClauseBody`
  at `:1467` for `on`-handlers and `:2057` for lifecycle members); `VagentExecutor::executeTurn`'s
  `runHostStep` lambda dispatches `"meta:*"` verbs (`executor.cpp:803-841+`);
  `drainPendingRegisters()` runs post-commit gated on `outstandingMarks()==0`
  (`executor.cpp:3479-3482`). The same landed machinery also means the doc's §2 "runtime-reachable?"
  column and blocker-3.2 framing overstate what remains — see M4 for the scope limit the doc misses
  entirely.
- **Correct position:** §2's table, §3.2's blocker list, and §7's relationship note should read
  "reachable in-language **in clause bodies**; member `def`s get no spine (M4)". "Engine-only"
  remains accurate only for genuinely engine-side surfaces (`runFragment`'s C++ API, genesis
  passes).
- **Suggested fix:** restate the surface claims with the clause-body scope and current line cites;
  keep "engine-only" only where it is still true.

#### M4 — Member-`def` host-verb silent-stub constraint (D5) absent from §3.2/D3/Q3

- **Doc:** §3.2 (lines ~252-270) prescribes the `register`/install surface; §4 D3 (lines ~575-590)
  the durable carrier; Q3 (lines ~669-674) the `graft_*`-first install order with
  "`let b := as_body(h)` precedes `graft_body(c, b)`".
- **Stale claim:** omission — the doc never states that `emitSpine` runs **only** on clause-shaped
  bodies. Member `def`s/`answer`s (`DeclKind::Method`/`Answer`, `parser.cpp:553-554` →
  `decls.cpp:1869-1904`) lower through `emitDeclHead` alone, so host verbs inside member defs hit
  the scalar emitter, are refused, and silently become `()`/`true` stub heads (`image.stubbed`). The
  shipped scaffold already exhibits this: `stdlib/fragment.vagent:64-80` `build_and_register` calls
  `build_fragment`/`validate`/ `register` inside a member `def` — a silent stub today. Q3's
  `graft_body`-first guidance and D3's "`register` precedes any in-language invocation" need the
  same caveat wherever the invoking code is `def`-shaped — which is the natural shape for the
  in-language compiler stages D1 sequences.
- **Correct position:** §3.2/D3/Q3 should carry the D5 constraint verbatim: host verbs work only in
  clause bodies (`on`-handlers, lifecycle members); member `def`s silently stub — either fix
  member-def spines first, prescribe clause-body call sites, or gate on the 5.2 dispatch residual.
- **Suggested fix:** add the constraint to §3.2's surface list and to Q3's resolution;
  cross-reference the impl doc's Stage-1 work item (M5 below) so both docs name the same
  prerequisite.

#### M5 — Clause-body-only host-verb scope (`emitSpine`) never stated for Stage 1/5–7

- **Doc:** Stage 1 §2 "Spine Host-Step Lowering & Dispatch" (lines ~326-346): extends
  `Lowerer::isHostVerb`/`hostVerbOf`/`mintHostStep` (`decls.cpp:218-276`, `:422-905`) to recognize
  `std:meta` verbs "in statement or hoisted (`let x := <verb>(...)` / `x := <verb>(...)`) position",
  with exit gate "compiles `.vagent` source programs that invoke every `std:meta` verb through
  `compileProgram` + `lowerDeclarations` + `VagentExecutor::executeTurn`". Stages 5–7 then build
  `emitter.vagent`/`checker.vagent`/ `parser.vagent` pipelines that must call
  `build_fragment`/`join_batch`/`register`/ `register_all`/`compile_fragment` — all host-step
  (spine-only) verbs.
- **Stale claim:** omission, not false assertion — but load-bearing. `emitSpine` runs **only** on
  clause-shaped bodies: `on`-handlers via `lowerClauseBody` (`decls.cpp:1467`) and lifecycle members
  (`decls.cpp:2057`). Member `def`s/`answer`s (`DeclKind::Method`/`Answer` — every `def` inside
  `agent`/`skill`/`behavior`, `parser.cpp:553-554`) lower through `emitDeclHead` alone
  (`decls.cpp:1869-1904`) with no spine call; host verbs there hit the scalar emitter, are refused,
  and silently become `()`/`true` stub heads (`image.stubbed`). The shipped scaffold already
  exhibits the bug: `stdlib/fragment.vagent:64-80` `build_and_register` calls
  `build_fragment`/`validate`/ `register` inside a member `def` — a silent stub today. The sibling
  stdlib refactoring plan gates its belief-store workstream on this same "member-def host-verb fix"
  (`vagent-stdlib-refactoring-plan.md` WS4b row).
- **Correct position:** the plan must state the constraint explicitly — spine-only verbs
  (`tell`/`untell`/`believe`/`revise`/`forget`/`adopt`/`await`/`achieve` and the host-step
  `std:meta` verbs) work only in clause bodies — and either (a) add a prerequisite work item fixing
  member-def spines, (b) prescribe `on`-handler call sites for the pipeline drivers, or (c) sequence
  Stages 5–7 after the 5.2 dispatch residual. Exit gates should exercise both clause-body and
  member-def placement so a silent stub cannot pass.
- **Suggested fix:** add a "Host-verb scope" paragraph to Stage 1 naming `emitSpine`'s
  clause-body-only coverage and the `emitDeclHead` stub fallback; extend the Stage-1 exit gate with
  a member-def negative test (verb in `def` → named refusal or tracked stub, not silent `()`); note
  the dependency on/relationship to the stdlib refactoring plan's member-def host-verb fix.

#### M6 — `kMetaDimensionNames` literal omits `d.marshal`; most of P1–P14 already landed

- **Doc:** Stage 0 `lineage.hpp` item (lines ~268-275) prescribes a 16-entry `kMetaDimensionNames`
  literal ending at `"d.ast.kinds"`; Proposal Register **P5** (line ~873): "Extend 12-entry
  `kMetaDimensionNames` to 16 entries".
- **Stale claim:** the live array has **17** entries — the 12 originals plus `d.lineage`,
  `d.kind-registered`, `d.pending-reg`, `d.ast.kinds`, **and `d.marshal`** (`lineage.hpp:62-68`).
  `d.marshal` is filed because `marshalTermExpr` mints it lazily at runtime; without filing, a fresh
  context mints a twin the fold cannot resolve (`lineage.hpp:58-61`). Writing the doc's 16-entry
  array verbatim drops `d.marshal` and reintroduces the orphan-twin fork.
- **Correct position:** P5's intent (file the four new names) landed plus one more; the spec'd
  literal is one entry short of truth.
- **Suggested fix:** update the literal to the live 17-entry array (or cite `lineage.hpp:62-68`);
  note `d.marshal`'s lazy-mint rationale so a future editor doesn't "clean up" the extra entry.

#### M7 — Stage-3 `.vagent` narrowing sketch cannot compile; mis-models `Opt` failure

- **Doc:** Stage 3, "Using `compile_fragment` with `learn_body` / `graft_body`" (lines ~593-601):

  ```vagent
  let raw := compile_fragment("custom:plan1", params_cell, "()", src_cell)
  if raw? {
    let body := as_body(raw)
    if body? {
      learn_body(clause_cell, body)
    }
  }
  ```

- **Stale claim:** presented as the canonical narrowing idiom for the stage's exit-gate scenario.
  Four defects: (a) `as_body(raw)` — `raw : Opt<Code<Cell>>` but `as_body(c: Code)`
  (`prelude/meta.vagent:106`) — `compatible()` has no `Opt`-actual → non-`Opt`-expected arm
  (`checker.cpp:737-756`), and identifier reads return the stored type verbatim
  (`checker.cpp:2283-2290`), so this type-refuses; it needs an unwrapped `Code` (`raw!`,
  `raw?`-bound, or `match`). (b) `learn_body(clause_cell, body)` — `body` is still `Opt<Code<()>>`
  (`as_body`'s return; `body?` is an expression, it does not rebind `body`) where
  `learn_body(clause: Cell, body: Code<()>)` (`prelude/meta.vagent:87`) is required — second type
  refusal. (c) `if raw?` / `if body?` — postfix `?` yields `Code<Cell>` / `Code<()>`, not `Bool`;
  `condition()` doesn't require `Bool` (`checker.cpp:1815-1832`), so it type-checks, but on `none`
  the `?` emits `#Fail` and the whole `if` — and with no `else` the enclosing clause — *fails*
  rather than skipping; the some-case then relies on `evaluateTruthiness` of a head cell — exactly
  the goal/value-boundary sloppiness D4 warns against. (d) The sibling design doc itself documents
  the constraint two sections earlier in spirit (`metacircular-compiler.md:321`:
  "`graft_body(c, as_body(h))` type-refuses on the `Opt` operand; bind first") — and even that
  note's fix is imprecise (see m2 below).

- **Correct position:** the working idiom is the one the shipped scaffold uses —
  `stdlib/fragment.vagent:66-77`: `if head != none then { let h := head!; … }` — or `match`
  narrowing; `as_body`'s `Opt` must be unwrapped before `learn_body`/`graft_body`.

- **Suggested fix:** rewrite the sketch as e.g.
  `let raw := compile_fragment(…); if raw != none then { let h := raw!; … }` with
  `body := as_body(h)` followed by `learn_body(clause_cell, body!)` inside a nested
  `if body != none` (or a `match` form), and add a one-line note that `?`-unwraps inside `if` tests
  fail the clause on `none`, they do not branch.

### MINOR

#### m1 — Pervasive line-cite drift and a dated cross-doc status quote

- **Doc:** throughout — e.g. `vortex_core.cpp:50-69` for `initGenesis` dims (now `:51-76`),
  `mesh_actor.cpp:659` for `pending(pid)` (decl now `mesh_actor.hpp:326`), the
  `compiler.cpp:853-855` `localCells_` cite, and line ~31's "`vagent-implementation.md`'s table
  shows iterations 3–9 open".
- **Stale claim:** none semantic — the cites and the quoted iteration table predate ~140 commits of
  vagent work (adapter/executor/mesh/genesis landing moved nearly every cited line). The "iterations
  3–9 open" framing in particular no longer describes the sibling doc's table.
- **Suggested fix:** sweep cites against the current tree in the same revision as M1/M2; where a
  cite points at another design doc's status table, re-verify that table before quoting it.

#### m2 — Q3's `as_body` fix still binds an `Opt`; `consumeWork`/drift-note items stale

- **Doc:** Q3 resolution (lines ~672-673): "`graft_body` takes `Code<()>`, so `let b := as_body(h)`
  precedes `graft_body(c, b)`"; §3.2-era note (line ~455): "today `meta.cpp` has *zero*
  `consumeWork` calls"; "Doc/code drift to correct" (lines ~215-225).
- **Stale claim:** (a) `let b := as_body(h)` binds `b : Opt<Code<()>>` — `as_body` returns
  `Opt<Code<()>>` (`prelude/meta.vagent:106`), and `let` binds nominally with no implicit unwrap —
  so `graft_body(c, b)` still passes `Opt` where `Code<()>` is required and type-refuses per
  `compatible()` (`checker.cpp:737-756`). The doc's own §3.2 note (:321) says the inline form
  "type-refuses on the `Opt` operand; bind first" — but the written Q3 resolution binds without
  unwrapping (`b!`, `b?`-bound-read, or `match` is what's needed). (b) `meta.cpp` now has six
  `consumeWork()` call sites (`:587,1545,1710,2859,2908,3561`) — P3 landed. (c) The drift list
  itself is drifted: `meta.cpp`'s refusal text no longer reads `"op int64 outside [0, Linked]"` — it
  is `"validate: op int64 outside [0, {}]"` parameterized by ceiling (`meta.cpp:595`);
  `getOpcodeKind` is at `vortex_vm.cpp:177-187`, not `:190-202`; the `RunCall`/`RunResume` binding
  cites (`:947-1152`) and `meta.cpp` ceiling cites (`:93-94,313-321` → actual `:98-99,333-341`) have
  all moved.
- **Suggested fix:** Q3 → "`let b := as_body(h)!` (or `match`) precedes `graft_body(c, b)`"; refresh
  the `consumeWork` and drift-note items against current line numbers; fold the ordinal corrections
  into B1's fix so the two docs agree.

#### m3 — No cross-reference to the sibling stdlib refactoring plan owning the same files

- **Doc:** Stages 5–7 (lines ~723-830) extend `stdlib/emitter.vagent`, `stdlib/checker.vagent`,
  `stdlib/parser.vagent` (and the plan's Track-C/F file lists touch `lexer.vagent`, `ast.vagent`,
  `decls.vagent`, `fragment.vagent`, `resolve.vagent`, `expand.vagent`, `mind.vagent`,
  `arbitration.vagent` indirectly).
- **Stale claim:** none asserted — an omission. `design/vagent-stdlib-refactoring-plan.md`
  (CONVERGED, HEAD `68a0a1ef`) is actively reworking *the same files* under P0 probes → P1–P4
  workstreams: it mandates the scan-fragment idiom + charset `var`s (P-R1/P-R2), `match`+`_ =>`
  literal dispatch (P2/P-R2..P-R6), the `?`-precedence fix (`parser.vagent` `operator_precedence`
  `?`=8 → corrected), `== false` producer/consumer repairs (P-R6), and the 57→68 opcode-table fix in
  `emitter.vagent` (P-R5). The impl doc's Stage 5–7 specs are capability work on the same surfaces
  with no pointer to that plan — two workstreams can prescribe conflicting idioms/file states (e.g.,
  Stage 5's emitter spec vs P-R5's opcode table rewrite; Stage 7's parser spec vs P-R2's
  `match`-based `operator_precedence`).
- **Suggested fix:** add a cross-reference in the impl doc header/Stage 5 noting the sibling plan's
  P0→P4 ordering and that idiom-level changes to `stdlib/*.vagent` belong to it; sequence Stage 5–7
  file edits after (or jointly with) P-R1..P-R6.

#### m4 — Pervasive line-cite drift against the moved sources

- **Doc:** throughout — e.g. P13's `executor.cpp:808-1642, 3029` (`drainPendingRegisters` actually
  at `executor.cpp:3482`), `decls.cpp:218-276, 422-905` (actual `isHostVerb:283`, `hostVerbOf:415`,
  `mintHostStep:575`, `emitSpine:1217`), `meta.cpp:94` (ceiling at `:98-99`), `checker.cpp:966-1025`
  region cites, `vortex_vm.hpp:22-72` (enum now `:28-143`), `vortex_vm.cpp:109-118, 190-202`
  (`getOpcodeKind` at `:177-187`), and the design-doc cites it repeats (`meta.cpp:93-94,313-321`,
  `vortex_vm.cpp:947-1152`).
- **Stale claim:** none semantic — every cited line moved during the 140-commit drift; the plan was
  written against `9d91bfdc`.
- **Suggested fix:** sweep cites in the same revision as the B1/B2/M5–M7 corrections; prefer symbol
  names over line numbers in the proposal register where the code is still moving.

### INFO

#### i1 — `believes`/`findall` usage correct; linked-prelude gap still real

- Line 184 lists `believes`/`findall` inside the checker's `static`/`code"…"` *refusal* set —
  consistent with D5 (checker-admitted, compiler-refused). No `?`-removal, scan-helper, `== false`,
  Map-API, or count prescriptions anywhere in the doc. The "no linkable `std:agent` prelude source
  exists yet" claim (lines 42-44) remains true — `prelude/` contains only `meta.vagent`. Driving
  phases 3–4 engine-level remains a reasonable consequence. No action beyond M1/M2.

#### i2 — Stage ordering and decision register consistent with impl doc and landed machinery

- §4 D1's stages 1–7 (emit arms → `register` → host-service compile → bootstrap/builder → emitter →
  checker → parser) map cleanly onto impl-doc Stages 0–7; P1–P8 match impl P1–P8 with P9–P14 as the
  convergence/track additions. `run`/`value_of` special forms, `reify`, `validate`,
  `graft_*`/`learn_*`, `registration`, `dim_named`, `as_body`, `head_of`, `var_of`, `make_cell` all
  exist engine-side (`meta.cpp`) and lower/dispatch for clause bodies — the doc's *design* content
  is sound; the defects are the stale "today" claims (M3) and the false ordinal fact (B1); the
  Q3/`consumeWork`/cite items are m2.

#### i3 — Plan-vs-landed drift pervasive but under-claims (safe direction)

- Most prescribed machinery has landed since baseline `9d91bfdc`: `isHostVerb`/`emitSpine`/ `meta:*`
  dispatch/`drainPendingRegisters` (P13/Stage 1), `registerCode`/`registerAll`/
  `d.kind-registered`/`d.pending-reg`/`fault:<label>` tombstones (P4/Stage 2 Track B), `consumeWork`
  billing (P3), `+d.lineage` in `reify` (P5), genesis carrier replay (P6 — `adapter.cpp:506` calls
  `runGenesis`), `bootstrap.cpp`/`r1_ast.cpp`/`host_compile.cpp` (P7/P14 files exist), the five
  string opcodes (P12), band predicates (P9's helpers). Genuinely pending per source: `learnGate`'s
  `validate` arm (P8 — `meta.cpp:1998-2011` explicitly has none), the `linkedCeiling`/scan-kind
  coverage (impl-doc B2), member-def spines (M5), and Stages 5–7 themselves. Under-claiming landed
  work is the safe direction for a plan, but exit gates should be re-baselined so "green" means
  "green on the current tree" (cite-level drift is m4).

## Per-doc verdicts

- **`design/vagent-metaprogramming-implementation.md` — NEEDS-REVISION.** Two MAJORs: the entire
  "owed substrate" precondition block, phase-6 adapter-gating, and the `wake(pid)` work item
  describe substrate that has landed (adapter/executor TUs, `pumpOne` executor callback, `wake`,
  `std::optional<ActorExecution::message>`, `d.clause`, bound agent cell); and the phase-5 dimension
  enumerations are stale (12→17 apparatus dims, 19→22 genesis cells/21 filed names, 13→23 agent
  dims) in a spec whose whole job is correct dim filing. No BLOCKINGs — nothing prescribes a
  ruled-against idiom; `believes`/`findall` appear only in a refusal list.

- **`design/vagent-metacircular-compiler.md` — NEEDS-REVISION.** One BLOCKING: §2's
  registration-asymmetry analysis asserts `OpcodeKind::RunResume` "is the enum's last ordinal"
  (`:191-193`, echoed `:186`, `:218`) — false since the scan extension
  (`kLastOpcodeKind = ScanSubject`, `vortex_vm.hpp:146`), and the error is load-bearing:
  `isOpCell`'s `linkedCeiling` (`meta.cpp:98-99`) excludes all 11 `Scan*` kinds, so
  `validate`/`register`/`runFragment` cannot see the scan-op cells the D1-mandated frontend must
  emit — the doc's own D3 registration design cannot carry them as written. Two MAJORs: the "no emit
  arm / engine-only / unreachable from the language" surface claims (`:87-89`, `:254-258`,
  `:710-711`) are stale — `emitSpine`+`meta:*` dispatch+ `drainPendingRegisters` landed; and the
  member-`def` host-verb silent-stub constraint (D5) is absent from §3.2/D3/Q3 even though the doc's
  own install-path guidance depends on `def`-shaped call sites. MINOR: Q3's `as_body` idiom binds
  the `Opt` without unwrapping, `consumeWork`/drift-note items are stale, and cites have moved.
  Verified clean on D1–D4/D6 idioms and on the still-true `learnGate`-never-`validate` claim.

- **`design/vagent-metacircular-compiler-implementation.md` — NEEDS-REVISION.** Two BLOCKINGs: (B2)
  the P9/Stage-0 `kLastOpcodeKind = OpcodeKind::RunResume` literal would regress the enum bound
  below the 11 scan kinds, making D1 scan fragments unregistrable — compounded by
  `linkedCeiling`/`kArity`/`validate` having no scan coverage; (B3) the "canonical" 18-tag R1
  vocabulary omits 73 of the landed 91 `kR1AstKinds` tags and justifies it with the false claim that
  `while` does not exist in VAgent's AST. Three MAJORs: the member-def host-verb/spine constraint is
  never stated while Stage 1's exit gate and Stages 5–7 prescribe
  `register`/`build_fragment`/`join_batch`/`compile_fragment` calls from `def`-shaped `.vagent` code
  (the shipped `fragment.vagent:64-80` already exhibits the silent stub); the `kMetaDimensionNames`
  literal drops `d.marshal`; and the Stage-3 `.vagent` sketch has two `Opt` type-refusals plus an
  `if x?`-on-`none` fail-the-clause semantic bug. MINORs: no cross-reference to the sibling stdlib
  refactoring plan owning the same files; pervasive baseline-relative cite/status drift (mostly
  under-claiming, but gates need re-baselining). Verified clean on all prohibited surface idioms —
  no `?`-removal, scan helpers, `== false` traps, `|` dispatch, phantom-feature deliverables, or
  wrong counts beyond the items above.
