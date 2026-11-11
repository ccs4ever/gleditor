# Round 1 disposition — vagent-harmonization-and-missing-features-implementation-plan.md

Six critics launched; five reported (writer, vortex, codebase, architect, zigzag — all
NOT CONVERGED; ergo pending). Orchestrator verified headline claims against the tree
before ruling. Tally across reporters: ~12 BLOCKING, ~16 MAJOR, ~30 MINOR (dedup below).

## Accepted & fixed this round

- **Stage order (architect M3 / writer-verified):** `compiler.vagent` ordered expand before
  resolve; real pipeline resolves first (`frontend.cpp:15–27` — resolve mints the seeds
  expand consumes). FIXED: stage table, stage defs, emission order, and plan §6.2 text
  now read Lexer→Parser→Resolver→Macro Expander→Checker→Emitter→Lowerer→Assembler.
  `VagentExecutorTest.StagedCompiler*` + checker gate re-verified green.
- **P35 MatchArm cite (writer B2 / codebase M5 / zigzag):** register row still said
  "bare-Expr residual, parser.cpp:1369". FIXED to LANDED :1504–1509.
- **Quoted diagnostic (vortex M1 / writer M15):** "M0 lowers one agent decl" never existed;
  actual string is "a program lowers at most one agent declaration" (decls.cpp:1498).
  FIXED in §6.4 residual text.
- **Module ordinals (writer M11):** "12th"/"13th" inconsistent with enumeration. FIXED —
  ordinals dropped, modules named instead.

## Accepted — recorded as plan residuals/known-issues (not fixed this round)

- **Opt<T> dual encoding (writer B3, codebase M2, zigzag B1, architect M8 — four-way
  convergence):** Track 3B's functor-term spec is SUPERSEDED by the landed erased
  payload-or-noneCell encoding (#OPT_* ops, noneCell()). Plan updated: Track 3B item 3
  marked superseded; #MAP_GET-miss and #OPT_UNWRAP_HARD-no-fault recorded as residuals.
- **marshalTermExpr non-injective flat +d.step (zigzag M3):** compound args splice into
  parent rank; +d.marshal carries no arity; nested terms collide
  (g(f(a),b) ≡ g(f,a,b)); beliefTermEquals/termUnifies/#FIND never consult marks.
  ACCEPTED as engine known-issue → recorded in plan §9-class residual; needs arity-faithful
  encoding design before term-identity-dependent features (P39 map-V, wire codec).
- **Canonical-cell int64 payloads unmarked (zigzag M4):** none/[] literals emit
  int64(cell) through the scalar channel without relocation marks → stale across promote.
  ACCEPTED → recorded; needs marked-ref channel or persistent canonical cells + a
  promote-boundary test.
- **d.marshal unfiled (zigzag M5):** lazily minted dim absent from lineage vocabularies →
  seal/regenesis fork hazard. ACCEPTED → recorded; file in agent/meta vocabulary.
- **Pass modules are scaffolds, not migrations (architect B1):** §6.1/§6.3 now carry an
  explicit status block — classifier stubs sharing pass names, no on-clauses, agents can't
  mount; done-condition = R1-AST parity harness per pass, scheduled before orchestrator
  claims. ~15k LoC C++ pass logic remains to be written in .vagent.
- **No C++ retirement path (architect B2):** plan now states the C++ frontend is the
  permanent stage-0 bootstrap for this iteration; shim-then-delete (companion P23/P24)
  deferred to the quine-verification phase with named prerequisites.
- **Residual dependency tags (architect M3):** residuals now tagged by milestone —
  quine path needs: qualified-def dispatch + nested-verb lowering + pass reshape;
  swarm path additionally needs: multi-agent lowering, dynamic marshal, tell-Opt target.
- **Spawn-grant gap (architect M5):** ordinary spawn path lacks parent-budget attenuation
  (only spawnImage has it, mesh_actor.cpp:150-155 parentBudget=nullptr); units>2 ceiling
  replaced by budget-derived bound note; recorded as residual.
- **DRY/vocabulary divergence (architect M4):** pass modules' stringly tables
  (kind tags, opcode table, keywords, precedence, meta-verbs) must source from canonical
  cell-resident vocabularies (d.ast.kinds, stdlibImageAbiText, spec tables) — recorded as
  migration requirement, not silently accepted.
- **Hypertime residual inverted (codebase M1):** hyperLca/hyperDepth/hyperJumpAncestor
  already store-validated fail-closed; residual re-scoped to the five name-arithmetic ops.
- **emitSpine non-recursive (architect m12):** nested-verb fix needs recursive segment
  splitting — recorded precisely.
- **Single-occupancy clause edges + varsRecord divergence + #RANK_* shape sniff +
  MicroVersion stringly/@HEAD semantics (zigzag m6-9):** recorded as known-issues.

## Accepted — deferred work items (too large for this round)

- **Systemic status-marker re-baseline + file:line citation pass (ALL critics):** the
  ledger falsifies landed state in ~15 tracks and citations drifted hundreds of lines.
  This is now the TOP queued work item — a dedicated re-baseline pass over §2–§5 + §8
  before any further implementation scheduling. Not attempted inline (1665-line doc).
- **Opt functor-term migration sequencing (codebase M2):** if functor terms are ever
  revived, enumerate replaced ops/literals/tests — currently superseded.
- **Phase-6 matrix corrections (writer M8, codebase M10):** nonexistent test filenames,
  missing vagent_marks_test.cpp row, no Phase-5 row, no status column.
- **§N reference convention (writer M12):** bare §N mixes this doc's and companion docs'
  sections — adopt file-prefixed convention.
- **runArm cursor spec text (vortex B1):** §1.3/Track-4B normative text still prescribes
  nullopt cursor; landed code spawns+disposes explicitly — amend spec text.
- **metaVerbNameOf premise (vortex B2):** Track-4C item-6 "must precede" prescription is
  moot — qualifier guard already landed at decls.cpp:342-345.
- **P39 pipeline "missing" claims (vortex B3):** harvest→promote→restate landed at
  zzPromote/publishValueImpl/importValue/mergeValues/p16/lineage — re-baseline rows.
- **Track-4D partial-landed scoping (vortex M2):** runtime half of spawn-image exists;
  residual = surface syntax + executor staging + setImageSender wiring.
- **Precedence table (writer M10 / ergo pending):** divergence VERIFIED REAL by writer +
  orchestrator (/tmp analysis: & vs :=, ../to level, ++ vs +- splits). Queued as next
  bounded language item — renumber + parse-tree tests.
- **stage_* dead defs (architect m6):** wire walk through defs or delete.
- **Lexer O(n²) slicing (architect m10):** lexer.vagent per-char recursion + re-slicing.

## Refused

- None — every BLOCKING/MAJOR was verified or plausible; no critic premise was rejected.
  (ergo role pending; its findings join round 2 if any.)

## Round-2 plan

Re-run writer+vortex+codebase+architect+zigzag (ergo joins late) as FOCUSED critics:
BLOCKING/MAJOR only, after the re-baseline pass lands. Convergence gate: 0 BLOCKING,
0 MAJOR across all six.
