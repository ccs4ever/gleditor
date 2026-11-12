# Round-2 disposition — vagent-harmonization implementation plan

Six focused critics (BLOCKING/MAJOR only + ≤5 MINOR each) reviewed the plan at
`a083a3fd`–`925c59c3`. Result: **0 BLOCKING, 12 MAJOR** (two pairs independently
converged), ~30 MINOR. All six verdicts NOT CONVERGED — expected: the majors are
real defects the re-baseline pass had not reached. Reports: `r2-{writer,vortex,
codebase,architect,ergo,zigzag}.md`; brief: `brief-r2.md`.

Every MAJOR below was verified against the live tree by the orchestrator before
ruling (spot-checks noted). Fixes landed in `925c59c3` + the follow-up commit
carrying this file.

## MAJOR rulings

### A1. `isCapacityCall` misclassifies spine-position calls → unresolvable `capcall`
(vortex M1; verified `decls.cpp:268–274`, `:358–374`, `:625–666`,
`executor.cpp:1866–1910`)

**ACCEPTED — FIXED.** Real position-dependent mislower: `let c := std:zigzag.make_cell(…)`
inside a clause/lifecycle body containing a host verb mints a `capcall` that can
never resolve. The r1 prescription guarded the wrong predicate — `metaVerbNameOf`
already rejects `:`-qualified bases (`decls.cpp:342–345`). Plan Track 4C item 6
rewritten to name `isCapacityCall`/`hostVerbOf`'s `hoisted` predicate as the guard
site. **Code fix landed same-session**: `isCapacityCall`/`hostVerbOf`/
`bodyHasHostVerb` are now `Lowerer` members; `isCapacityCall` requires the
receiver ∈ `capacityNames_` (ctor-populated from `DeclKind::Capacity` names +
`extends` bases + `Skill` `implements` + `Uses` imports — exactly what a
`+d.capacity` rank can hold) and rejects `:`-qualified bases; non-capacity
`Ident.name()` calls fall into the scalar `run` segment → `emitDeclHead`→
`compiler.cpp` `moduleCallee`/`mapMethod`. Pinned by
`VagentExecutorTest.MapMethodCallInSpineBodyIsNotACapabilityCall`; all existing
capcall/install/effect tests still pass; Vagent surface at the 34-failure
pre-existing baseline.

### A2. `#MAP_SET` marks operand under-marks cell-index payloads → silent stale
refs across `promote` (vortex M2 + codebase M3-part; independent convergence;
verified `compiler.cpp:2368–2372`/`:2801–2805`/`:3889–3893`)

**ACCEPTED — PARTIALLY FIXED same-session.** The bitmask set bits only for
`Scalar::Cell`, but `Scalar::Map` is always a runtime cell index, `Scalar::Opt`
is value-dependent, and `List`/`Tuple`/`CellList`/`Any` need the producer's
channel — checker-admitted `outer["k"] := inner` stored an unmarked ephemeral
int64 that went stale across `promote`. **Landed**: `payloadMayBeCellRef`
(`compiler.cpp`) computes the bitmask per payload kind at all three `#MAP_SET`
sites — `Cell`/`CellList`/`Map`/`Tuple`/`List`/`Any` always mark; `Opt<V>` marks
iff `V` can carry a cell index (nested `Opt` always — its none arm is the
ephemeral `noneCell`); definite scalars stay unmarked because `syncMark` decodes
the bits as a `CellRef` and a marked scalar int64 could alias an ephemeral index.
Pinned by `VAgentCompilerTest.MapSetMarksReflectPayloadCellChannels`
(List/Map → 2, `Opt<Cell>` → 2, `Opt<Int>`/Int → 0). **Residual queued**: the
non-map write paths (`writeValue`/`FieldSet`/list-`valueCell`), nested-content
restatement depth, and the P16 manifest inventory — §6.5 ledger entry updated.

### A3. Phase-5.1 parity oracle not viable: no `.vagent` R1-AST cell I/O +
lossy C++ marshal (architect M1; verified `r1_ast.cpp:548–570`, `meta.cpp:3019–3050`)

**ACCEPTED.** Two verified defects: (a) `marshalDeclToR1` collapses 13 of 19
`DeclKind`s into `"decl.event"` and `kR1AstKinds` omits ~29 emitted tags;
(b) no `.vagent` verb can author/read the schema (`+d.name`/`+d.grab`/`+d.step`
links unreachable; `cells"…"` literals are literal-only). §6.5 prerequisite entry
added: complete `kR1AstKinds` + real `DeclKind` tags (or scope the corpus) AND
name the cell-structure I/O surface (new `std:meta`/`std:zigzag` verbs or an
explicit record/term-encoding exchange decision) before the harness can be the
acceptance oracle.

### A4. `@…` MicroVersion literal cannot round-trip through `std:hypertime`
(zigzag M1; verified `microversion.cpp:110–175`)

**ACCEPTED.** `MicroversionId::parse` rejects the `@` sigil and has no `HEAD`
concept — `parent(@2a4)`/`to_str(@HEAD)` return `none` today; Track 4E's
"parsed via `MicroversionId::parse`" prescribes an impossible parse. §6.5
decision-needed entry added with both options (lower to bare `MicroversionId::str()`
+ `@HEAD`→`head()` call/freeze rule, vs teach `parse` the sigil + HEAD semantics).
**Decision deferred to owner** — recorded, not silently picked. Track 4E item 1
text amendment queued with the decision.

### A5. Prefix-`!` generation has no lowering owner (ergo M1; verified
`compiler.cpp:963–971` vs `checker.cpp:2326–2328`)

**ACCEPTED.** Checker types `!s:Str→Str`/`!xs:List<T>→T`/`!opt→T`; compiler's
`Unary "!"` arm requires `Scalar::Opt` — checker-clean programs cannot compile,
silently. §6.5 residual added with both options (own it via the vicon
`std:goal/bang` model in a Track-4C item, or descope + narrow the checker).
**Owner decision deferred** — the two options have different language semantics;
recorded for the next planning pass rather than picked unilaterally.

### A6. Spec/guide doc-sync for the decided operator surface (ergo M2;
verified `agent-language.md` Tier tables + `vagent-user-guide.md` BTG sections)

**ACCEPTED.** `agent-language.md` still lists `not` as pure-Boolean, `!` as
Tier-3 cut, `and`/`or` as working; the guide still teaches bare-Bool rejection
though BTG landed; `bool_not` absent everywhere. §6.5 deliverable entry added.
**Queued as the next bounded doc task** — amendments to `agent-language.md`
(Tier-2/3 rows, §8.4 note) + `vagent-user-guide.md` (condition sections,
builtin tables) + `vagent-metacircular-missing-features.md` if affected.

### A7. Track 1D hypertime residual self-contradicts its r1 correction
(codebase M1 + writer M1 — independent convergence; verified
`vortex_stdlib.cpp:8097–8210`)

**ACCEPTED — FIXED.** Item body rewritten: store-validation LANDED
(`segmentedOps().indexOf`/`.contains`, fail-closed), residual narrowed to
documenting the five name-arithmetic ops + bound-store-gated naming primitives.

### A8. Track 1C item 5 + Track 4C item 6 residuals assert landed work as
pending with false current-state facts (codebase M3; verified `checker.cpp:107–109`,
`:841–843`, `:2670–2673`, `vortex_stdlib.cpp:7854–7882`, `mesh_value.cpp:177–183`,
`lineage.cpp:458–473`)

**ACCEPTED — PARTIALLY FIXED.** The named false claims (mapKeyType domain,
allowlist contents, `marks` operand, restatement sites, regenesis sweep,
checker-side zigzag/Result/CellValue work) are recorded in r2-codebase.md MAJOR-3
with exact landed cites; the item-5 body rewrite is folded into the continuing
systemic re-baseline (U-RB1 below) rather than patched piecemeal — the section is
~250 lines of interleaved landed/residual text needing a full pass, and the true
residual (marks channel coverage = A2, `writeValue` mint-site audit, P16
inventory, `Map<Cell,V>` scope) is now named in §6.5.

### A9. Track 1C item 6 "RESIDUAL — AVL" describes landed, tested work
(codebase M2; verified `vortex_core.cpp:75`, `vortex_stdlib.cpp:3992–4373`,
`vagent_map_test.cpp:120/:220–244`)

**ACCEPTED — FIXED.** Item marked LANDED with `d.height`/rotation/test cites;
pre-implementation spec retained as superseded note.

### A10. Proposal Register "Files Touched" systematically omit C++ files
(codebase M4; verified against the landed commits)

**ACCEPTED — DEFERRED to the register audit pass (U-RB2).** P30/P31/P34/P36/
P26/P27/P38 rows omit files the landed mechanisms required (`vortex_stdlib.cpp`,
`vortex_core.*`, `checker.cpp`, `vortex_vm.cpp`, `vortex_stdlib.hpp`,
`image_spawn.cpp`, `parser.cpp`+AST plumbing for P38). Fix = diff each row's file
list against `git log` for the landing commits — mechanical but wide; scheduled
with the systemic re-baseline rather than per-row patching.

### A11. Track 4C item 2 prescribes "0-based i−1" lowering contradicting landed
1-based identity lowering (writer M2; verified `compiler.cpp:3829–3867`,
`vagent_harmonization_test.cpp:55`)

**ACCEPTED — FIXED.** Item rewritten as LANDED documentation: surface index is
1-based end-to-end, lowering is identity, literal 0 → `InvalidPosition`.

### A12. Track 4C item 6 "no qualifier check" premise stale (vortex R1.B2
carried + writer note; `decls.cpp:342–345` guard landed)

**ACCEPTED — FIXED** as part of A1's rewrite (the paragraph now states the guard
exists and names the real funnel).

## Deferred / recorded-not-fixed

- **U-RB1 — Systemic re-baseline** (carried from r1, confirmed worse by
  codebase/writer/vortex): Track 1C item 5 body, Track 4C stale "pending"
  vocabulary (`:442–444`, `:1224–1225` region), ~500-line citation drift on hot
  files (`vortex_stdlib.cpp` anchors off by 500–800), Track 4D PENDING header
  over ~80%-landed work, `scalarType` "seven cases" count, bare `§N` refs,
  test-matrix file names/status column. This is the top queued work item.
- **U-RB2 — Proposal Register file-list audit** (A10 above).
- **U-MV — `@HEAD`/`@…` canonical spelling decision** (A4): owner decision
  required; options recorded in §6.5.
- **U-GEN — Prefix-`!` generation owner** (A5): owner decision required;
  options recorded in §6.5.
- **U-DOCSYNC — Spec/guide operator-surface sync** (A6): queued next bounded
  doc task.
- **MINORs recorded, not individually fixed** (~30 across six reports):
  `ListPattern` three-way grammar drift + `[...?t]` `#RANK_TAIL` skip=0 subject
  aliasing; `bindVal` shape-sniff vs `refTypedResult` channel; `marshalPatternExpr`
  missing `+d.marshal` marks; `bareStdlibCall` dead `std:zigzag`/`std:map` rows;
  import-alias checker-admitted-but-unlowerable; stale `checker.cpp:1810–1811`
  comment; `CompileCompleted` placeholder product; `CompileAll{units:Int}`
  count-not-paths; `boundStore_` threading scope shared by Track 4C item 6 +
  5.4; `#RANK_TAIL` alias guarantee narrowing; track-header vocabulary;
  `struct PlanArm`/`planArms` anchor drift; "all 12 ExprKind variants" count.
  All are doc-hygiene or latent-edge items folded into U-RB1/U-RB2 or the
  residual queue — none BLOCKING/MAJOR.

## Convergence assessment

Round 2 found **no BLOCKING** defects — every r1 BLOCKING resolved or
accurately recorded as residual. The 12 MAJORs cluster into three themes:
(1) **stale-status debt** the re-baseline hadn't reached (A7/A8/A9/A11 +
writer/codebase minors) — being burned down now; (2) **two live engine defects**
(A1 mislower, A2 silent promote corruption) — verified, queued as code work;
(3) **unowned design surfaces** (A3 cell-I/O, A4 `@`-spelling, A5 `!`-generation,
A6 doc-sync) — recorded with options for owner decision.

Per the workflow, a round 3 is warranted once the queued code residuals
(`isCapacityCall`, marks channel) and the doc-sync deliverable land — the
critics' NOT CONVERGED verdicts hinge on findings now dispositioned, not on
unresolved disputes. Recommendation: proceed with A1+A2 code fixes + U-DOCSYNC,
then run round 3 focused on those domains only.
