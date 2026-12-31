# Round 2 critique: Technical Writer (`writer`)

**Target**: `design/vagent-harmonization-and-missing-features-implementation-plan.md` (807 lines;
governs proposals P26–P38)

**Paths**: all paths below are repo-root-relative to
`/data/git/gleditor-restore/.worktrees/metacircular-compiler`.

______________________________________________________________________

## Status of previous BLOCKING/MAJOR findings

Round 1 raised 0 BLOCKING, 5 MAJOR, 6 MINOR. Verified against the current text:

- **W-01 [MAJOR] Garbled 4-tier hierarchy — RESOLVED.** §3.1 item 4 (lines 325–337) now defines the
  genuine tiers: "Tier 1 (Procedural Sequencing): `\n`, `;` executing sequentially along `+d.spin`…
  `#CutChoiceDepth`", "Tier 2 (Pure Boolean Logic): `not`, `and`, `or`… zero choice points", "Tier 3
  (Goal-Directed Execution): `&`… `|`… `!`", "Tier 4 (Relational Belief Queries): `believes (...)` …
  over `d.clause` ranks". Register P34 (line 773) matches, and the wording now agrees verbatim with
  `design/vagent-language-harmonization.md:343–350`.
- **W-02 [MAJOR] Hallucinated stdlib files — RESOLVED.** §6.1 lists the nine compiler passes
  including `fragment.vagent` (line 687); §6.3 lists `mind.vagent` and `arbitration.vagent` (lines
  707–709). `token.vagent`/`bdi.vagent` are gone; the inventory matches the eleven files verified in
  `apps/common/xanadu/vagent/stdlib/` plus the two new P28 modules.
- **W-03 [MAJOR] `?.`/`??` omission — RESOLVED.** Tokens `TokenKind::QuestionDot`/`DoubleQuestion`
  (§3.1 lines 305–306), `ExprKind::SafeNav`/`Coalesce` (§3.2 lines 356–357), parser rules (§3.3
  lines 403–404, "Precedence 5" matching `vagent-language-harmonization.md:309`), typing rules (§4.1
  Track 3B lines 455–458), and lowering (§5.1 line 560) are all present.
- **W-04 [MAJOR] `scan with`/`allowScan_` omission — RESOLVED.** §3.1 item 4 (lines 317–324) covers
  infix `TokenKind::Scan` lookahead, `subject()`/`pos()`, and "Delete modal state `allowScan_` from
  `parser.cpp:847`"; §3.3 line 405 parses `scan subject with { ... }`; §5.1 lines 562–563 lowers via
  `OpcodeKind::ScanPush`/`ScanPop` (both real: `vortex_vm.hpp:132–133`).
- **W-05 [MAJOR] `vortex_vm.cpp` 1-based opcodes — RESOLVED.** `vortex_vm.cpp:1898–1937` is now a
  Track 3A target (line 422) with Deliverable 7 (lines 435–437) naming `OpcodeKind::ByteAt` and
  `OpcodeKind::StrSlice`, and Register P31 (line 770) lists `vortex_vm.cpp`.
- **W-06 [MINOR] `Result` return types — RESOLVED.** §2.2 lines 169–174 now specify
  `make_cell(...) : Result<CellRef, ZigzagError>`, `text_of(...) : Result<Str, ZigzagError>`, and
  `promote(root: CellRef, budget: Opt<Int>) : Result<Str, ZigzagError>`.
- **W-07 [MINOR] `std:env:get_var` — RESOLVED.** Line 141 adds
  `std:env:get_var(key: Str) -> Opt<Str>`; Register P26 (line 765) lists `get_var`.
- **W-08 [MINOR] Pattern taxonomy — RESOLVED.** §3.2 lines 355–357 now include `WildcardPattern` and
  `CtorPattern`; `DefaultArm` is correctly absent from `ExprKind` (it is a `PlanArmList` arm form,
  §3.3 line 387).
- **W-09 [MINOR] `SinglePlanBody` — RESOLVED.** §3.3 lines 383–385 spell out
  `PlanBody ::= SinglePlanBody | MultiArmPlanBody`, `SinglePlanBody ::= ("where" Expr)? Block`,
  `MultiArmPlanBody ::= "{" PlanArmList "}"`, matching
  `vagent-metacircular-missing-features.md:582–584`.
- **W-10 [MINOR] `TokenKind::Ellipsis` — RESOLVED.** §3.1 line 303 uses `TokenKind::Ellipsis`
  (`...`).
- **W-11 [MINOR] Test-matrix traceability — RESOLVED.** §7.1 now cites `std:env:args`/CLI forwarding
  (line 738), `?.`/`??`/`scan subject with` (line 740), `E313` (line 741), and `E315` (line 742).

All eleven Round 1 findings are fully resolved; no PARTLY or OPEN items remain.

______________________________________________________________________

Tally: 0 BLOCKING, 1 MAJOR, 5 MINOR.

## Detailed Review Findings

### 1. (§6.4, line 723) `CompilationComplete` event drops the `path` field vs companion spec

**Problem**: Track 5.4 specifies the coordinator's completion event with a single field, while the
authoritative companion specification defines a two-field record. An implementer following the plan
emits an event shape that consumers written to the companion spec cannot destructure.

**Evidence**:

- Plan, §6.4 Deliverable 1 (line 723): "workers send
  `tell UnitCompiled(path: Str, version: MicroVersion)` back to coordinator, coordinator links
  microversions and emits `CompilationComplete(version)`."
- Companion `design/vagent-metacircular-missing-features.md:361` (sequence diagram):
  `Coord->>User: emit CompilationComplete(path: "main.vagent", version: ver)`.
- Companion `design/vagent-metacircular-missing-features.md:383–385` (coordinator source):
  `on UnitCompiled { path: ?p, version: ?v } { … emit CompilationComplete(path: p, version: v) }`.

The companion's `CompilationComplete` carries both `path` and `version`; the plan's
`CompilationComplete(version)` omits `path` entirely. Note the plan gets `UnitCompiled` right
(`path: Str, version: MicroVersion` matches the companion's `{ path: ?p, version: ?v }`
destructure), so this is an isolated field omission, not a systematic divergence.
`vagent-agent-language.md` does not define this event (it specifies only the `CompileUnit` goal at
line 3234), so `vagent-metacircular-missing-features.md` §4.2 is the sole authority and the plan
contradicts it.

**Fix**: Change the deliverable to emit `CompilationComplete(path: Str, version: MicroVersion)`
(per-unit, matching the companion's `on UnitCompiled` handler), or — if a single aggregate
completion event is intended — state that deliberate schema change explicitly and reconcile it with
the companion document.

______________________________________________________________________

## Minor findings

- **`map.contains` vs `has` naming mismatch (§4.1 Track 3E line 475 vs §2.3 line 207).** Track 3E
  type-checks `map.contains(k: K) : Bool`, but Track 1C registers `std:map` exporting `has` — the
  canonical name in `design/vagent-agent-language.md` §10.5
  (`def has(map: Map<K, V>, key: K): Bool`; `import std:map (has, keys, len)` at line 3319) and the
  name already implemented in `vortex_stdlib.cpp` `buildMapModule` (`exportSymbol(mod, "has", op)`).
  No method→function mapping for `contains` is specified. Rename the method to `has`, or specify
  that `map.contains` desugars to `std:map:has`.
- **Stale track labels and non-monotonic lettering (§6.2 lines 692/696, §6.4 lines 713/717; §4.1 vs
  §4.2).** Sub-Phase 5.2's inner headings still read "Target Files (Track 5A)"/"Deliverables (Track
  5A)" and Sub-Phase 5.4's read "(Track 5B)" — leftovers from the pre-sub-phase two-track structure;
  no "Track 5A/5B" is defined anywhere. Similarly, Track 3E and Track 3F (§4.1) appear before Track
  3C and Track 3D (§4.2) in document order. Relabel the Phase-5 subsections (e.g. "Deliverables
  (Sub-Phase 5.2)") and either reorder 3C/3D before 3E/3F or note the lettering is historical.
- **Referenced-but-undefined EBNF nonterminals (§3.3).** The parser track names `MatchArmList` (line
  390\) without defining `MatchArm` — the companion's
  `MatchArm ::= Pattern ("where" Expr)? "=>" (Expr | Block)` with `,`/`\n` separators and arm guards
  (`vagent-metacircular-missing-features.md:454–455, 488`) is never cited; likewise `GoalPattern`/
  `TermPattern` (line 382; companion lines 591–592) and `MapEntryList` (line 397; companion
  `vagent-metacircular-missing-features.md:789`). Inline the productions or add explicit
  `see companion §X.Y` pointers so the parser implementer is not left guessing at arm guards, body
  forms, and separators.
- **Track 4D compresses the companion's seven-step spawn lifecycle (§5.4).**
  `vagent-metacircular-missing-features.md` §5.2 enumerates validate → relocation marking/
  `extraRoots` → promote → **P16 slot restatement** (`restateRefSlots`/`restateScopeArms`/
  `markedRelocationSlots`, `lineage.cpp:85–186`) → `rebuildManifold`+cache →
  `MeshActorRuntime::spawn` → P4 wake. The plan's five deliverables jump from "promote … via
  `std:zigzag:promote`" (line 645) to "anchor the rebuilt `Manifold` in a runtime image cache" (line
  648), never naming the P16 restatement step or the P4 wake. Enumerate the restatement step
  explicitly (the machinery exists and is invoked by `seedProgramImage`) so the implementer does not
  wire a promote→spawn path that skips it.
- **Two small spec-fidelity omissions in Phase 3 (§4.1).** (a) Track 3B standardizes `Opt<T>` but
  omits the companion's rule that "Postfix `T?` is rejected in type declarations to reserve `?` for
  expressions and pattern variables" (`vagent-language-harmonization.md:155–157`), leaving
  `Int?`-style type syntax unspecified. (b) Track 3A slicing covers only `end = start - 1` → empty
  (line 432); the companion's `end < start - 1` → `#Fail` rule and negative slice bounds
  (`text[2..-1]`, `vagent-language-harmonization.md:134,137–138`) are unstated.

______________________________________________________________________

## Cross-document observation (not counted in tally)

`design/vagent-agent-language.md` §10.6 specifies a *different* `std:hypertime` signature set than
both `vagent-metacircular-missing-features.md` §9.5 and this plan (e.g.
`parent(v): Opt<MicroVersion>` vs the plan's `parent(v) -> MicroVersion`; `head(branch: Str)` vs
`head()`; `heads(): Map<Str, MicroVersion>` vs `heads() -> [MicroVersion]`;
`parse(s): Opt<MicroVersion>` vs `Result<MicroVersion, HypertimeError>`). The plan is internally
consistent and faithful to its declared companion — and the shipped `buildHypertimeModule` already
exports the plan's sixteen functions — but the two design documents now disagree on a public API
surface. The orchestrator may want a reconciliation pass on `vagent-agent-language.md` §10.6 outside
this plan's scope.

______________________________________________________________________

## Verdict

```text
VERDICT: NOT CONVERGED
```

All five Round 1 MAJOR findings and all six MINOR findings are verifiably resolved, and the document
is internally consistent, well-cited, and markdown-clean. One residual MAJOR remains: the
`CompilationComplete` event schema in §6.4 contradicts the companion specification's two-field
record. Once that field is restored (a one-line fix), this document converges.
