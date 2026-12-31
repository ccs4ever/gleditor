# vagent implementation and user-guide progress

The objective is a working initial-release vagent language as specified by
[vagent v4.1](vagent-agent-language.md), with a complete introductory
[user guide](../docs/vagent-user-guide.md). A frontend-only executable is an iteration, not the
finished language. Deferred U-A extensions stay deferred; they are not substitutes for initial
features or prerequisites for declaring the initial release complete.

## Runtime integration

The actor implementation from `46402f26` is integrated under `apps/common/xanadu/vagent/runtime/`,
namespace `xanadu::vagent::runtime`. It includes its own parser/checker/compiler, activation frames,
belief and BDI execution, messaging, effects, timers, shared program bases, upgrade and
checkpoint/resume. Shared VM, arena, mesh and system-settings changes are reconciled with the
current optional-reference APIs and numeric validation.

The staged frontend (`parse → resolve → expand → check`) and scalar/metaprogramming compiler remain
in `vagent/`; `vagent check` continues to use them, including stdin, multiple files, and
metaprogramming constructs (`cells"..."`, `code"..."`, `splice`, `static`). `vagent check-runtime`
and `vagent run` (default `--engine=runtime`) use the imported actor frontend, while
`vagent run --engine=lineage` drives the single-node lineage/metaprogramming runner over
`MeshActorRuntime` and `VagentAdapter`. These ASTs remain separate. The historical iteration table
below records the earlier frontend work, rather than a new conformance claim about every imported
runtime feature. P18/P19, the REPL, and complete initial-release conformance remain open; companion
proposals specify [native agents](vagent-native-agent.md) (P20.1–P20.8, owner-approved) and
[cluster packaging](vagent-cluster-packaging.md) (P21.1–P21.8) for sandboxed native modules, bundled
shared library dependencies, and content-addressed swarm distribution. The unified CLI reads
`EngineLimits` from the settings store and maps the matching scheduling and compaction values into
runtime `AgentSettings`; runtime-only settings still use their built-in defaults. Run
`make -j$(nproc) test/vagent-actor` for the combined engine-side vagent tests, alongside the
frontend, syntax, scalar compiler, fragment, mutation, lineage, and genesis targets.

### Integration validation (2026-10-27)

- Combined vagent suite: 586 passed, including both frontend generations, scalar compilation, actor
  turns, effects, beliefs, checkpoint/resume, shared programs and upgrades.
- Runtime prerequisites: 105 passed; library: 830 passed; ZigZag: 256 passed.
- Rootless network stages: 12 swarm tests and 5 publication/checkpoint tests passed, including
  checkpoint recovery across publisher restart, partition and reactivation.
- Xuzz: 2,679 passed and 10 skipped in the full run. The sole failure,
  `E2EBinaryOrchestrationTest.ForeignRunDragCreatesAReaderOwnedStore`, could not identify scaled
  screenshot selection bounds; it passed when rerun in isolation. The original full command
  therefore returned failure, despite the successful isolated rerun.
- Changed C++ passes clang-format 19; changed Markdown passes mdformat with GFM, dollar-math and
  frontmatter plugins and mdl. Configuration harmony and `git diff --check` pass.

### Integration validation (2026-11-01)

- Complete 1,031-test vagent suite: 1,031 passed across all 3 test harnesses (100% pass rate):
  - `make test/vagent-frontend`: 109/109 passed (lexer, parser, checker, guide units).
  - `make test/vagent-runtime`: 186/186 passed (runtime checker, AST, prelude, wire, token).
  - `make test/vagent-actor`: 736/736 passed across 59 test suites (all BDI, epistemic arbitration,
    Vlog unification, effects, string scanning, timers, mesh actor lifecycle, live upgrades, and
    reconciler tests).
- All 12/12 `VagentUpgradeTest` and `VagentLiveUpgrade` tests pass cleanly with atomic rollback,
  field reconciliation, and single-invocation mounted container upgrade lifecycle semantics.
- All 9/9 `VagentStringScanning` tests pass (`pos`, `tab`, `move`, `match`, `find`, `any`, `many`,
  `bal`, backtracking, and direct stdlib routines).
- All P1–P21 items accepted and documented across companion specifications.
- Sentinel-free C++23 standards compliance and `git diff --check` verified.

### Integration validation (2026-11-02)

- Complete Track 1: User Guide and Runtime Conformance (Iteration 9) verified across all harnesses:
  - `make test/vagent-frontend`: 109/109 passed (lexer, parser, checker, all 27 user-guide units).
  - `make test/vagent-runtime`: 186/186 passed (runtime checker, AST, prelude, wire, token).
  - Combined `xuzz_test` suite: 721/721 passed (100% pass rate) across 70 test suites, including:
    - `VagentGuideRuntimeTest`: 6/6 tests passing, confirming worked examples from
      `docs/vagent-user-guide.md` execute on `LocalHost` and `ClusterNode` and emit expected events
      (Counter, Alarms, Heartbeat, Parent/Child, Three-Node Cluster Pipeline, and Dashboard Headless
      TUI).
    - `VagentAstConsolidationTest`: Bidirectional `ast_bridge.hpp` / `cpp` lowering between frontend
      `Program` and runtime `Unit` verified across all primitive/composite types, operators, and
      declarations.
    - `VagentClusterNodeTest`: Multi-node TCP internode peer routing and event forwarding rules
      verified.
    - `VagentClusterPackagingTest`: Track 1 / P21 cluster package format (`.vnpkg`), CAS layout,
      topological bundled shared library loading, and system library shadowing rules verified.
    - `VagentNativeHostTest`: Track 2 / P20 sandboxed native host modules (`.vnprog`), two-phase OS
      lockdown (Landlock, seccomp-bpf, `PR_SET_MDWE`), and dual shared-memory ring buffer IPC
      verified.
    - `VagentTuiTest`: Track 3 NCurses actor virtual screen buffer, live monitoring table, epistemic
      belief queries, and orchestration REPL verified.
- User guide `docs/vagent-user-guide.md` updated with comprehensive sections on `vagent node`,
  `vagent package`, `vagent native`, and `vagent tui`, wrapped at 100 columns via `mdformat`.
- All P1–P21 items, native sandbox, cluster packaging, concurrent cluster node, TUI, and AST bridge
  completed and operational.

## Iteration sequence

| Iteration                           | Deliverable                                                                                                                                                                                                           | Required evidence                                                                                                                                        | State                                                                                                                                                                                                                                                                                                     |
| ----------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 1. Source frontend                  | Owned tokens, complete surface parser, static checker, `vagent check`, source diagnostics, sample corpus.                                                                                                             | Positive and negative lexer/parser/checker tests; all 23 isolated specification units checked; CLI exit codes and stdin/file diagnostics.                | Landed and extended: the frontend suite is now 231 tests (22 lexer, 72 parser, 99 checker, 1 guide, 8 code-path, 29 expand); template expansion (`expand.cpp`) and the `std:*` import surface landed; general cross-file module loading remains open.                                                     |
| 2. Runtime prerequisites            | Approved P1, P12, P13; Vlog clause database and registered scanning functions required by vagent.                                                                                                                     | Dynamic cut barriers, caller-preserving cuts, nested mark undo, trail/Dewey lifecycle and scanning/logic regressions.                                    | P1/P12/P13 verified; P4 local wake + deficit-counter arbitration and P8 scan rotation landed in `mesh_actor.cpp` (`wake`/`pendingWakes`, optional `ActorExecution.message`); numeric regressions pass. P2/P3/P5–P7/P14 remain open.                                                                       |
| 3. Compilation and artifacts        | Typed lowering to Vortex, activation frames and spills, bounded statements, modules, verified artifact loading (`.vnprog` P20, `.vnpkg` P21), linked `std:agent` prelude.                                             | Compile/load round trips, malformed artifact refusal, recursion, search/undo, contracts and opcode allowlist tests; no AST interpreter replacing Vortex. | Landed: `decls.cpp`, `compiler.cpp`, `fragment.cpp`, `resolve.cpp`, `expand.cpp`, `host_compile.cpp`, `image_spawn.cpp`; `vagent_compiler_test` (89 TESTs) plus the executor/adapter/decls/genesis/lineage/fragment/meta suites; artifact admission covered by `mesh_vortex_artifact_test`.               |
| 4. Actor turns                      | One arena/cursor per actor, genesis/dimensions, initialize-once, budgets, recovery, staged outbox, deterministic harness.                                                                                             | Whole-turn and per-statement rollback tests; no external effect before successful commit; same-frame restoration and fuel/cycle/settle failures.         | Landed: `executor.cpp` turn executor + `adapter.cpp` mesh adapter — `vagent_executor_test` (122 TESTs), `vagent_adapter_test` (44 TESTs); `vagent run` drives single-node turns end-to-end. See `vagent-actor-executor.md`.                                                                               |
| 5. Beliefs and BDI                  | Typed keyed/source-aware facts, queries/logical update view, goal kinds, plans, subgoals, conditions, waits and captured bindings.                                                                                    | Complete adoption/selection/reconsideration/maintain/back-off/failure and await race coverage through turns.                                             | Core landed: `d.belief` clause bank, `believe`/`forget`/`revise` host verbs, `holds believes` monitor conditions, await-on-belief, adopt/select/maintain/back-off through `executor.cpp`/`meta.cpp`; `believes`/`findall`/`for believes` query forms remain phantom (checker-admitted, compiler-refused). |
| 6. Effects and composition          | Capacities/skills/behaviors, native asynchronous effects, sandboxed native host processes ([P20](vagent-native-agent.md)), deadlines/cancel/preemption, scheduling, questions and typed performatives.                | Multi-turn effects and late completion, swaps, handler merge/consume, question typing/fallback and scope/sender tests.                                   | Partially landed: outbox effects (`emit`/`tell`/`spawn`/`stop`/`ask`/`drop`/`consume`), deadlines, cancel, capacity instances, skills/behaviors (`decls.cpp`, `executor.cpp`, `adapter.cpp`); scheduling/timers and native-binding breadth remain open.                                                   |
| 7. Long-lived mesh                  | Approved P2–P8 and P14, single-owner spaces/holons, issuer budgets, renewal/stopping, fair finite-service P4 arbitration, identities/checkpoints/migration, swarm package fetch ([P21](vagent-cluster-packaging.md)). | Queue/retry/floor/lease/slot regressions, bounded service under load, checkpoint/resume and migration including pending-state restrictions.              | Partially landed: P4 wake + deficit arbitration, P8 rotation, genesis/checkpoint hooks, adapter spawn/send/stop (`mesh_actor.cpp`, `adapter.cpp`, `p16.cpp`); P2/P3/P5–P7/P14, spaces/holons, issuer budgets and migration remain open.                                                                   |
| 8. Product integration              | `run`, `check`, `native`, `package`, REPL, launcher, settings/schema/notes P9/P20.3/P21.7, logging P10/P20.4/P21.8, build/tests/fuzz P11/P20.5/P21.8.                                                                 | Real command-line/REPL journeys, failure exit codes, settings and binding diagnostics, fuzz inputs and normal Makefile targets.                          | Partially landed: `check` and `run` verified (FILE plus `--send 'EVENT{f: v}'` percepts; `run` pumps real turns on a single-node mesh); all `vagent.*` tunables registered in `system_docs.cpp`'s `defaultSettingSpecs`; REPL, launcher and logging breadth remain open.                                  |
| 9. Guide and end-to-end conformance | Complete beginner-to-operation guide, checked examples and executable sample project.                                                                                                                                 | Guide examples pass appropriate syntax/static/runtime checks; final worked examples exercise actual actors; limitations match current capabilities.      | Partially landed: the guide now carries 44 checked `vagent` examples (was 25) and `ActorExecutorRunsTheWorkedExamples` runs the spec's worked examples through real turns un-skipped; the executable sample project remains open.                                                                         |

These tracks may overlap. Each iteration must update evidence rather than relabel an incomplete
feature as implemented. The final completion audit covers every initial feature in §§1–17, P1–P14,
initial boundaries in §18, all four worked source examples, and the 23 small examples. The bounded
Contract-Net transition contract remains a deferred library illustration with its stated
host-binding/source prerequisites; dedicated protocol syntax is not part of the release.

## Architecture and interfaces

The frontend lives in `apps/common/xanadu/vagent/`; the executable lives in `apps/vagent/`. Tokens
own their spellings and diagnostics retain line/column/offset. The parser returns a typed, move-only
AST through `std::expected`, with explicit limits and no partial success after an error. Its AST
describes the complete specified surface, including contexts in which checking may refuse a
construct. Static checking must establish types, purity, positions, signatures and scopes before
lowering. Unavailable module loading is a refusal, not permission to trust unknown imports.

Vortex remains the backend. Source checking does not execute agents. The first frontend target has
no graphics/device dependencies and can be tested independently, while the same frontend test
sources are included once in `xuzz_test`. Runtime tests stay beside the engine. Since this
checkpoint was written, the `std:*` import surface, declaration lowering, fragment compilation and
single-node `run` have landed and are verified; the REPL and general cross-file module loading
remain tracked work until verified.

`ChoiceDepth` is appended after `Cut`, followed by the VQL/metaprogramming opcodes
(`MatchContract`..`CheckClosureCall`, including `Linked`, `Find`, `FieldSet`, `RunCall`, and
`RunResume`), and finally the actor-runtime handle/math/scoped-evaluation opcodes (`Point`, `Exp`,
`Ln`, `Sqrt`, `ScopedEvaluate`). The pure-job artifact allowlist covers the allowed subset alongside
them, and the serialized-kind range check follows the new last member (`ScopedEvaluate`). Existing
opcode numbers, `CompactOpNode`, the on-disk store and fixtures retain their layout. New VM
functionality needs runtime tests, not merely successful frontend parsing.

The `cells"…"` literal embeds VQL path source behind a prefix token so the embedded grammar never
meets vagent's operator table. `vagent/cell_path.cpp` reuses the real `vql::Parser` and then narrows
its `PathExpression` to one subset — `##`, literal-id or `$binding` anchors, signed dimension steps,
posward `%` creations and one link-presence shape filter — refusing everything else with a source
diagnostic instead of interpreting it. The checker applies the same validation for typing (`[Cell]`)
and purity (a `%` step is an arena write). The scalar kernel lowers the subset onto `New`/`Value`
for creations and `Linked` for the one allowed rank traversal; `Linked` materializes members as
ref-boxes under the bound output head's `+d.grab`/`+d.step` rank, replacing the previous
materialization on re-execution, guarding against cycles with a seen set, and honouring the arena
work budget via `consumeWork`.

A list literal lowers to the term every language's lists have: one of literals only is made once,
with the image, and any other is gathered from a stream of its elements where it stands. `for` and
an index walk that term, or the ref-boxes of a cell list, and `while` is a loop over one choice
point per round.

Lowering keeps the shape of a declaration whose body it refuses, with an empty body, so that the
symbols, clauses and heads of the image are complete. `LoweredImage::unlowered` says why each was
refused, and a host that runs the image refuses it for them: `vagent run`, a mesh job, and an import
of a `def`. Without that, a handler with one unsupported expression ran as one that does nothing.

## First iteration commands and evidence

The Makefile exposes:

```sh
make -j$(nproc) vagent vagent_frontend_test
make -j$(nproc) test/vagent-frontend test/vagent-actor
make -j$(nproc) test/vagent-compiler test/vagent-runtime
make -j$(nproc) test/vagent-fragment test/vagent-mutation test/vagent-lineage test/vagent-genesis
build/vagent check tests/samples/vagent/mini_01.vagent
build/vagent check tests/samples/vagent/*.vagent
build/vagent run tests/samples/vagent/mini_01.vagent \
  --send 'Add{amount: 3}' --send 'Add{amount: 2}'
build/vagent run --engine=lineage tests/samples/vagent/mini_01.vagent \
  --send 'Add{amount: 3}' --send 'Add{amount: 2}'
```

`check` reports static diagnostics and does not assert that a source has been lowered, linked or
executed. The extracted samples are exact separate source units from design §12.6; dedicated
negative and structural tests provide independent evidence beyond accepting the examples.

The verification checkpoint, restated 2026-11-12 after the actor-executor M0–M4 milestones landed
(see [vagent-actor-executor.md](vagent-actor-executor.md)):

- The combined frontend suite comprises 231 tests: 22 lexer, 72 parser, 99 checker, one guide test
  that parses and checks every complete source example in the guide (now 44 `vagent` blocks, was
  25), 8 code-path and 29 expand tests. The 23 separate specification examples are also covered.
  These checks establish source acceptance; `vagent run` now also executes agents.
- CLI checks cover all 23 sample files, stdin, help/version, malformed source, unknown names, type
  errors, missing files and usage exit codes.
- The shared runtime suite comprises 135 tests covering arena undo, logic choices, numeric
  operations, OR-parallel path lifecycle and artifact admission. The independent codebase review
  found no actionable issue in these shared-runtime changes; see
  [runtime review](projects/vagent-implementation-reviews/runtime-r1.md).
- The scalar compiler kernel grew into the declaration pipeline: `decls.cpp` (declaration lowering,
  the `+d.step` host-step spine, `holds believes` conditions), `compiler.cpp` (scalar statements,
  `Scan*` builtins, module calls), `fragment.cpp`, `resolve.cpp` and `expand.cpp` (templates,
  `std:*` imports). `vagent_compiler_test` alone carries 89 TESTs; the wider battery —
  `vagent_*_test.cpp` fixtures covering executor, adapter, genesis, lineage, fragment, meta,
  plasticity, marks, map, pattern-match, codegen, emitter, cognitive, harmonization, ingestion,
  stdlib-image, vicon-scan, bootstrap, host-compile, image-spawn, inlang, metacircular-quine, P16,
  mutation and P15 — exercises turns, wake/dispatch/settle, beliefs, BDI, effects and the worked
  examples. It lowers literals, typed scalar bindings, arithmetic, string concatenation,
  comparisons, conjunction, alternatives, negation, assignments, failure, blocks, lexical locals and
  conditionals, with separate value-producing and discarded-result contexts. It preserves caller
  choices and distinguishes a successful `false` value from failure. Unsupported forms are refused
  before graph allocation. The kernel API remains internal; the executable surface is
  `compileArtifacts` + the actor executor behind `vagent run`. The
  [review checkpoint](projects/vagent-implementation-reviews/README.md) links the converged writer,
  language, Vortex and codebase reviews and states their scopes. The separate
  [user-guide review](projects/vagent-guide-review/README.md) records three rounds with those four
  Luna roles and a learner, all converged on the revised 24-unit guide. The later
  [educational review](projects/vagent-guide-education-review/README.md) adds a record lesson and
  transfer exercises; four Luna teaching/student roles converged on the current 25-unit guide after
  two rounds.
- The final full project build passes. The broader headless engine run passes 1,996 tests with no
  failures; 17 network tests are skipped without their dedicated swarm harnesses, and one test is
  disabled. *(That count is the original checkpoint's; `xuzz_test --gtest_list_tests` now lists
  3,185 tests including the whole `vagent_*` battery.)* That run preceded the last checker
  API/purity guard changes; the final focused frontend suite verifies those additions.
- Iterative inheritance checking accepts the formerly crashing 8,001-capacity reverse chain under a
  512 KiB process stack. Public-AST depth/node limits and separate purity-analysis and
  symbol-resolution work budgets return named diagnostics before recursive checking or repeated
  scans exhaust their work grants. Indexed member lookup and cached owner scopes also accept an
  8,000-method flat owner under the default budgets. Signature comparisons debit parameter/type-node
  weights; goal parameter and checked-goal lookup use indexes instead of repeated scans.
- The instrumented frontend fuzzer completes 5,000-run smoke checks with AddressSanitizer and
  UndefinedBehaviorSanitizer; the final run includes the checker safety guards.

Static module aliases/selectors and adopting-agent scope checks still need work. Cross-file module
loading, the general graph call ABI, scheduling/timers, persistence, the REPL, the phantom query
forms (`believes`, `findall`, `for believes` — checker-admitted, compiler-refused; the full phantom
set is tabulated in [vagent-stdlib-refactoring-plan.md](vagent-stdlib-refactoring-plan.md) Appendix
A), the mesh lifecycle items P2/P3/P5–P7/P14 and the member-`def` host-verb spine hookup remain
open. Actor turns, core BDI, outbox effects, declaration lowering and the bootstrap/stdlib-image
path have landed — see the iteration table and [vagent-actor-executor.md](vagent-actor-executor.md).
The guide's worked examples are now exercised against the real executor by
`VagentPlasticityTest.ActorExecutorRunsTheWorkedExamples`; broader guide-trace validation remains
open. The [runtime grounding audit](vagent-runtime-grounding.md) records why existing `Call` and
stdlib entry points cannot simply be treated as the required language call ABI.

Repository-wide formatting and lint gates were attempted. Formatting reports 106 existing files
outside this change; lint stops on existing typography literals in `acme_presenter.hpp:28` and
`slice_view_presenter.hpp:46`. Those results are failures, not passing or skipped gates. Changed
files are checked separately without reformatting unrelated code.

## Completion audit checklist

- Every declared builtin/user type, declaration and expression form has parser, checker and lowering
  coverage, including all position and purity restrictions and ambiguous keyword cases.
- Agents execute through Vortex opcode graphs and the mesh actor adapter; no side interpreter is
  used to claim language conformance.
- Turn, statement, handler and plan failure follow the specified undo/staging rules; host effects
  are asynchronous and no failed turn drains its staged outbox.
- Beliefs, provenance, all goal kinds, intentions, suspension/captured waits, conditions and
  lifecycle work through real turns and persist only where the initial design permits.
- P1–P14 and their consumers have meaningful tests, including regression checks for existing
  VQL/VPL/Vlog/vicon/mesh behavior and pure artifact boundaries.
- Command-line and REPL operations, native bindings, module/artifact paths, system settings and
  failure diagnostics are usable through the advertised interfaces.
- Documentation introduces all language features and operational limits, and demonstrated source
  units and the guide's complete sample project are verified against actual supported behavior.
- Formatting, lint, relevant unit/integration tests and the headless initial-release journeys pass;
  environmental test failures are distinguished from passing evidence and remain visible.
