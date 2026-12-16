# VM restoration: coordinator plan for the remaining work

For a coordinator agent driving low-cost implementation and review subagents. Every claim here was
checked against branch `feature/vql-completion` at `8b2d1ee4` on 2026-11-11 unless marked
**unverified**. The per-test baseline is in
[`vm-restoration-baseline.tsv`](vm-restoration-baseline.tsv) (card, test, observed message).

Policy, fixed by `e9090999`: every frontend compiles to a Vortex graph and runs on the VM. There is
no direct interpreter, and an unlowered form must refuse with an explicit error.

## Status: W0–W4 and `vql-integrated` reconciliation are complete (2026-11-15)

- **All VM restoration cards (W1–W4)** and **`feature/vql-completion` reconciliation** are complete
  on branch `vql-integrated`:
  - `xuzz_test`: 4380/4380 passed (28 environment-gated skips, 0 failures), including 880/880
    `*VQL*` and 319/319 VPL/VProlog/VLace/R-OBS tests.
  - `gleditor_test`: 842/842 passed (0 failures).
  - `zigzag_test`: 268/268 passed (0 failures).
- **Pre-existing `MAIN` failures resolved**: all 13 `MAIN` baseline test failures (1 in
  `gleditor_test`, 1 in `zigzag_test`, 11 in `xuzz_test`) and both `check-ui-text-policy.py` lint
  failures (`acme_presenter.hpp`, `slice_view_presenter.hpp`) are fixed; `make format-check` exits
  0\.

## Status: W0 is done (2026-11-11)

Sections 0 and 1 describe the tree before W0 and are kept as the record. What is true now:

- **W0.1** landed on `main` as `5239d848`. The port covers five files, not three: two IRC evidence
  tests had the same break. A mid-tier security review passed it.

- **W0.2** merged `main` into this branch as `8462ef31` plus fix commit `d1a10256`. Opcodes: this
  branch keeps 47–80; `main`'s `Linked`, `Find`, `FieldSet`, `RunCall` and `RunResume` are 81–85. No
  stored artifact held opcode numbers. A mechanical check confirms that no test name from either
  parent was lost.

- **W0.3** re-measured the baseline at `d1a10256`; see the TSV, which now has a binary column:

  | Binary          | Ran  | Failed | Of which already failing on `main` |
  | --------------- | ---- | ------ | ---------------------------------- |
  | `xuzz_test`     | 3787 | 237    | 11                                 |
  | `gleditor_test` | 842  | 1      | 1                                  |
  | `zigzag_test`   | 268  | 2      | 1                                  |

  The 237 are 182 of the old baseline, 11 of `main`'s, and 44 of `main`'s VQL tests that meet the
  VM-only policy for the first time. The W1 card table below is corrected for them.

- **`main` is not green on its own** at `5239d848`: 15 `xuzz_test` failures (evidence, subscription,
  VPL compiler, one benchmark), one `gleditor_test`, one `zigzag_test`; `make format-check` fails on
  42 files and `make lint` on 2, all byte-identical to `main`. These carry the card `MAIN` in the
  TSV and are outside this plan. Until the owner rules otherwise, the wave gate for format and lint
  is "no new violation relative to `main`", and the final gate is "no failure outside `MAIN`".

- Evidence for all of the above is under `/data/git/gleditor-restore/.logs/w0/`:
  `classification.tsv` and `classification-notes.md` (the 45 new failures),
  `d3-expected-feasibility.md`, `out-of-plan-findings.md`, and the `main-*` and `merged-*` logs.

## 0. Blockers: nothing below can start until W0 is done

1. **The tree does not compile.** OpenSSL 4.1.0 was installed on this machine at 10:17 on
   2026-11-11. That changed the pkg-config flags, so `.buildflags` now forces a full rebuild, and
   the rebuild fails. `apps/common/xanadu/identity/standard_crypto_engine.cpp` has 9 errors:
   `X509_get_subject_name`, `X509_get_issuer_name` and `X509_REQ_get_subject_name` now return
   `const X509_NAME *` at lines 599, 700, 716, 861 and 1043, and `ASN1_BIT_STRING` is opaque at
   845–846 and 1012–1013. `tests/xuzz/standard_crypto_engine_test.cpp:334` has one more error.
   `main` has identical code and is equally broken.
1. **The branch is 155 commits behind `main`.** The merge base is `f0c55b9e`, and this branch has 62
   commits of its own. A trial `git merge main` gives 15 conflicted files and 61 hunks. The largest
   are `vql/vql_engine.cpp` (23), `vortex/vortex_vm.cpp` (13) and `design/vql-query-language.md`
   (6). The others are `Makefile`, `vortex_vm.hpp`, `mesh_evaluator.cpp`, `vpl/compiler.cpp`,
   `vql/compiler.cpp`, `vql/parser.cpp`, `zigzag/arena_manifold.cpp` and five test files.
1. **The opcode enum collides.** Both sides appended after `ChoiceDepth`, which is index 46.
   - `main` added `Linked`, `Find`, `FieldSet`, `RunCall` and `RunResume`, at 47–51. vagent's
     `compiler.cpp` and `meta.cpp` use them.
   - This branch added 34 opcodes, `MatchContract` through `CurrentTimestamp`, at 47–80.
   - Opcode integers are stored in exported programs and mesh artifacts, so this needs an owner
     decision (D1).
1. **`main` extended the direct evaluator that this branch removed.** Commit `afc99f6d` added
   `apply_shape`, `relations` (`vql/relations.cpp`) and `windows` (`vql/windows.cpp`) to the direct
   engine. It also changed the intended semantics of watch, since and delta, and added
   `vql_relations_test`, `vql_windows_test`, `vql_semantics_repair_test` (659 lines) and
   `vql_conformance_test`. After the merge, those features have to be either lowered or refused
   (D2), and Q1 and Q4 below must be re-scoped against `main`'s tests.

## 1. Measured baseline (before W0)

Measured at `8b2d1ee4` with the binary built before the OpenSSL change:

| Binary          | Tests | Passed | Failed | Notes                                                                      |
| --------------- | ----- | ------ | ------ | -------------------------------------------------------------------------- |
| `zigzag_test`   | 256   | 256    | 0      |                                                                            |
| `gleditor_test` | 830   | 830    | 0      | 37 s                                                                       |
| `xuzz_test`     | 3141  | 2930   | 183    | 276 s; 28 skipped (environment-gated `GTEST_SKIP`); 27 disabled, see below |

Of the 27 disabled tests, 13 are profilers. The other 14 are **`VPLEngineTest.DISABLED_*`**, and
they are VPL debt. "Zero failures" does not see them, so card V must re-enable them.

The 183 failures, by card. Mesh tests are split by the frontend they exercise:

| Card  | Tests | Cause                                                                                                                                          |
| ----- | ----- | ---------------------------------------------------------------------------------------------------------------------------------------------- |
| L     | 99    | `VM lowering is not implemented for VLace …`, from `vlace/driver.cpp:50,85` and `vlace/compiler.cpp:764,771,1252`                              |
| P     | 35    | `… VM resolution lowering is not implemented`, from `vortex/vortex_stdlib.cpp:2992` (`VortexStdLib::solve`) and `vprolog/compiler.cpp:237,244` |
| Q1–Q7 | 42    | VQL forms with no lowering, plus 4 real bugs; see Wave 1                                                                                       |
| D3    | 1     | Exception-type contract (owner decision)                                                                                                       |
| V     | 2     | `unsupported VPL monadic/dyadic verb in VM compiler`, from `vpl/compiler.cpp:865,916,925,1004`                                                 |
| M     | 4     | Multi-frontend mesh tests; clear only when L, P and V all land                                                                                 |

These currently **pass** but deliberately assert the refusals, so they must be flipped on purpose:
`LanguageExecutionCutoffTest.*` in `tests/xuzz/language_vm_cutoff_test.cpp` (L and P), and the
`typed-handle VM lowering` assertion at `tests/xuzz/vpl_compiler_test.cpp:251` (V).

## 2. Standing rules for every subagent prompt

Paste this section into every worker and reviewer prompt verbatim; it is the whole context they need
besides their card.

**Setup.** Run these in the worker's worktree. `.claude/worktrees` is on `/data`; `/tmp` is a 16 GB
tmpfs and cannot hold a build.

```sh
git submodule update --init --recursive        # verified: about 12 s in a fresh worktree
export CCACHE_DIR=/data/git/gleditor-restore/.ccache CCACHE_NOHASHDIR=1 \
       CCACHE_BASEDIR=/data/git/gleditor-restore CCACHE_MAXSIZE=20G
make -j$JOBS xuzz_test                         # JOBS is set by the coordinator, see §3
export SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy LIBGL_ALWAYS_SOFTWARE=1 \
       XDG_DATA_HOME=$PWD/build/xdg/data XDG_CONFIG_HOME=$PWD/build/xdg/config \
       XDG_CACHE_HOME=$PWD/build/xdg/cache
./build/xuzz_test --gtest_brief=1 --gtest_filter='<card filter>'
```

The `CCACHE_*` variables are required. The Makefile exports `XDG_CACHE_HOME=build/xdg/cache`, and
ccache follows it, so without them every worktree gets a private cache.

- **Time.** A private cache starts empty: a cold `xuzz_test` build costs about 6 minutes of wall
  time and about 9,300 CPU-seconds on 32 cores (observed). With the shared cache, a second worktree
  got a direct hit for an object the first one compiled (verified on one object).
- **Disk.** A private cache grows to its 5 GiB default limit. In `vql-completion`, 5.1 GB of the 7.2
  GB `build/` directory was `build/xdg/cache/ccache`.
- **Size of the shared cache.** One full build fills 5 GiB, so `CCACHE_MAXSIZE=20G` holds both sides
  of a merge plus a wave of edits without evicting.

**Hard rules.**

- The residual host interpreter (`executeBlock`, `executeScriptBody`, `evaluatePredicate`,
  `evaluateShapePredicate`, `sortInto`, `traverseView`, `projectDynamic`, `versionValue` and the
  rest of that chain) was deleted by the RESIDUAL card; `vql/sort.cpp`, `vql/dynamic_view.cpp`,
  `vql/version_value.cpp` and `vql/shape_eval.cpp` no longer exist. Read the behaviour it had with
  `git show 4bbaa050:<path>`; there is nothing left to call. The same holds for pre-cutoff code read
  with `git show e9090999^:<path>`.
- Lowering emits ordinary Vortex graph operations through the existing compiler helpers (`emitOp`,
  `emitOutput`, streams, frames, mutation groups). It never stores an AST or a callback for the VM.
- The `OpcodeKind` enum is append-only. A new opcode, or a new C++ standard-library function, needs
  coordinator approval before any code is written.
- Do not weaken, delete or disable a test. Change an expectation only where your card says so, and
  say so in your report.
- Diagnostics use `GLEDITOR_LOG_*`, not `std::cout` or `std::cerr`. Use `std::optional` or
  `std::expected`, never sentinel values outside the wire and disk formats. No naked magic numbers.
  Comments explain why, not what.
- Format the files you touch with clang-format 19:
  `uv venv /tmp/cf19 && uv pip install --python /tmp/cf19/bin/python 'clang-format==19.*'`, then
  `/tmp/cf19/bin/clang-format -i --style=file <files>`.
- Commit on your own worktree branch. Never push and never touch the shared branch. Before you
  report, run `rm -rf build` to free disk.

**Report** (under 40 lines): branch and commit; files changed; tests turned green; tests still red,
each with its message; expectations you changed and why; anything you refused or deferred and why.

**Reviewer** (separate agent; it gets this section, the card and `git diff <base>..<branch>`): it
checks the hard rules, that every listed test is green, that no unrelated test changed, and that
each refusal names what is unsupported. It replies `PASS`, or with numbered defects citing
`file:line`. Allow one fix round; after a second failure, the coordinator decides.

## 3. Coordinator rules

1. Do not read source. Read this plan, the TSV, worker reports, reviewer verdicts and gate logs.
   Keep logs on disk under `/data/git/gleditor-restore/.logs/<wave>/`.

1. Within a wave, cards own disjoint files. Shared dispatch points are pre-stubbed by an integrator
   card (W1.0) so that workers only add new files.

1. **Wave gate.** Merge the reviewed branches into the shared branch in card order, then run
   `make -j$(nproc)`, then the full `xuzz_test` once (276 s), `gleditor_test` and `zigzag_test`. The
   failing set must be a strict subset of the previous wave's: compare names against the TSV, not
   counts. Then run `make format-check` (prefix `PATH=/tmp/cf19/bin:$PATH`), `make lint`, and push.

1. **Capacity is computed at the start of each wave, not fixed.** Fan out every card whose
   dependencies are met, up to the number of workers the machine can hold now:

   ```sh
   FREE_GB=$(df --output=avail -BG /data | tail -1 | tr -dc 0-9)
   DISK_SLOTS=$(( (FREE_GB - 25) / 2 ))   # 25 GB: shared cache (20G) plus the gate build
   CPU_SLOTS=$(( $(nproc) / 4 ))          # keep at least 4 compile jobs per building worker
   BUILDERS=$(( DISK_SLOTS < CPU_SLOTS ? DISK_SLOTS : CPU_SLOTS ))
   JOBS=$(( $(nproc) / (BUILDERS < READY ? BUILDERS : READY) ))   # READY = cards ready to run
   ```

   - **Per-worker disk** with the shared cache is about 1.1 GB, measured from the existing tree:
     xanadu and test objects 0.57 GB plus the 0.48 GB `xuzz_test` binary, both as stored on lz4 ZFS.
     The plan budgets 2 GB to allow for growth. Without the shared cache it is about 6 GB, which is
     why the cache matters more than any cap.
   - **Current values (2026-11-11, after `make clean` in every idle worktree):** 112 GB free and 32
     cores give 43 disk slots and 8 CPU slots. So CPU binds at 8 concurrent builders with `-j4`
     each.
   - Spikes and reviewers do not build and are not counted. Recompute before every wave, and after
     any change to free disk.
   - Every worktree except `.worktrees/metacircular-compiler`, which is under active development,
     was cleaned. So the first W0 build in `vql-completion` is cold and fills the shared cache. It
     is cold regardless, because the OpenSSL change forces a full rebuild.

1. **Escalate to the owner** for: anything in section 5; any change to `CompactOpNode`, to on-disk
   or wire formats, or to `system://` documents; a worker that proposes to reintroduce direct
   execution.

## 4. Waves

### W0: make the tree buildable and current (coordinator plus one mid-tier worker; serial)

- **W0.1 OpenSSL 4 port, on `main`.** Fix all 10 errors listed in §0.1.
  - Build each name with `X509_NAME_new` and `X509_NAME_add_entry_by_txt`, then install it with
    `X509_set_subject_name`, `X509_set_issuer_name` or `X509_REQ_set_subject_name`. Do not cast away
    `const`.
  - Read the signature bytes with `ASN1_STRING_length` and `ASN1_STRING_get0_data`.
  - Keep the canonical-scalar check at 845 and 1012 byte-for-byte equivalent.
  - Done when `StandardCrypto*` and the identity tests pass on a clean build. This is security code:
    use a mid-tier reviewer.
- **W0.2 Merge `main` into the branch.** Mid tier or the coordinator; not parallelisable. Resolve
  per D1 and D2.
  - **Unverified:** whether vicon, which holds a `VortexStdLib` (`vicon/compiler.hpp:160`), calls
    any removed solver; the merged build will show it.
  - Done when `make -j$(nproc)` passes and the full suite is run.
- **W0.3 Re-baseline.** Regenerate `vm-restoration-baseline.tsv` from the merged tree. Add `main`'s
  new VQL tests to Q cards or to the D2 card, and re-scope Q1 (`delta`) and Q4 (watch and since)
  against `main`'s versions of `vql_multi_store_test` and `vql_watch_test`. The card table in W1 is
  pre-merge and must be corrected here.

### W1: VQL (seven cards, fanned out per the §3 capacity rule)

**W1.0 integrator** (low tier, about 30 minutes, runs first). It adds dispatch stubs that keep
throwing today's messages, plus the declarations in `vql/compiler.hpp`, so that each card below only
fills in a function in its own new file:

- `vql/compile_selector.cpp:245` for named path functions (Q1).
- `vql/compile_selector.cpp:251` for selectors (Q2).
- `vql/compile_steps.cpp:39` and `vql/compiler.cpp:548,747` for history (Q3).
- `vql/compiler.cpp:514,529` and `vql/vql_engine.cpp:584,742,748` for watch and mount (Q4).
- `vql/compile_projection.cpp:50` and `vql/compiler.cpp:970` for shapes (Q5).
- `vql/compile_call.cpp:223` and `vql/compiler.cpp:931` for `delta`, `lens` and other unknown
  functions (Q1 and Q5).

New `.cpp` files are picked up automatically: the Makefile uses
`find apps/common/xanadu -name '*.cpp'`.

**Corrections from W0.3** (they override the table below where they differ; counts are tests in the
TSV that list the card, and a test may list several):

- **D3 card (mid, runs with W1.0, before every other card; 22 tests).** Boundary conversion to
  `std::expected`, per the owner's ruling and `d3-expected-feasibility.md`:
  - Add a typed category to `CompilationResult` and to the executor's error (`Malformed`,
    `Unsupported`, `Unknown`, `TypeContract`, `Runtime`, `Budget`).
  - Add `VQLEngine::tryExecute`, returning `std::expected<std::vector<CellRef>, QueryError>`, as the
    primary API.
  - Keep `execute` as a thin throwing wrapper: `QueryRefusal` (derived from `std::runtime_error`)
    for unsupported, unknown, runtime and budget failures; `std::invalid_argument` only for
    malformed source; `TypeContractError` unchanged.
  - Replace both mappings at `vql/vql_engine.cpp:174` and `:1032`.
  - Owns `vql/execution.hpp/.cpp`, `vql/vql_engine.hpp/.cpp`, one new header, and the catch in
    `vql/compiler.cpp`.
- **Q1 (17).** `delta` is not a lowering: `main` requires it to refuse, and the D3 card satisfies
  that. `count` and `contains` gain tests from `vql_semantics_repair_test`.
- **Q2 (5).** Also owns the macro-group selector `( )?*+`.
- **Q3 (10).** `current()` only among the generators; the rest wait on R-GEN.
- **Q4 (14).** Blocked on R-WATCH: the two parents' watch tests contradict each other.
- **Q6 (16 tests, 7 defects; mid; runs last in W1, as sole owner of the shared files).**
  - Compiled `%` append does not refuse cycles (`compile_selector.cpp:82-90`).
  - `compile(".")` and `compileVQL("/d.1/d.2")` succeed with no bound context
    (`compiler.cpp:572-581`; needs R-CTX).
  - Clone chains fan out from the master instead of chaining (`compiler.cpp:658`).
  - Stream comparisons use each operand's first cell only (`compiler.cpp:934,942,960`).
  - Excess positional arguments are accepted (`compile_call.cpp:235`, `compile_selector.cpp:126`).
  - `link(+d.edge, 0)` is accepted and mutates (`compile_selector.cpp:177-226`).
  - The `#EMPTY_CALL` fallback runs a function after a genuinely empty walk
    (`compile_steps.cpp:104-124`).
  - Plus the three defects listed under the table.
- **New Q8 (mid; 6).** Session-persistent `def`: `userDefs_` is never written, so a definition does
  not survive to the next `execute`. Owns `vql/execution.cpp` after the D3 card lands.
- **New Q9 (mid; 1).** Field weaving (`compile_block.cpp:115`).
- **New S1 (mid; 8).** Semantic builtins `project` and `apply_shape` (D2).
- **New S2 (mid; 7).** Semantic builtins `any`, `all`, `none`, `one`, `optional_one`, `first` and
  `same_cell` (D2).
- **R-OBS (7 tests).** Seven of `main`'s tests assert a refusal, or a compiler contract, that this
  branch deliberately replaced. No lowering can turn them green; they wait on the owner (section 5).

The cards below are fixed by this table; the test names are in the TSV under each card label.

| Card | Tier | Tests | Feature                                                                                                                                   | Spec                              | Oracle                              | Owns                                                |
| ---- | ---- | ----- | ----------------------------------------------------------------------------------------------------------------------------------------- | --------------------------------- | ----------------------------------- | --------------------------------------------------- |
| Q1   | low  | 10    | Path functions `sort_into` (5), `find` (2), `contains` (1), `delta` (1), `count` (1)                                                      | §4.8.7; grep §4 for the rest      | `sort.cpp`, `findInDocuments`       | new `vql/compile_path_functions.cpp`                |
| Q2   | mid  | 3     | Root selectors `/$slice/##`, `/$slice/^`, `/$slice/^name`; perspective read `$p/@alice:+d.x` with fallback                                | §4.11.2 "Root Operators…", §4.9.4 | `evaluatePerspectiveStep`           | new `vql/compile_root_selectors.cpp`                |
| Q3   | mid  | 7     | Version pins and arithmetic (5), `@a < @b` ordering (1), `current()` / `local()` / `slices()` generators (1)                              | §4.11.1, §4.11.2, §4.11.4–4.11.6  | `versionValue`, `version_value.cpp` | new `vql/compile_history.cpp`                       |
| Q4   | mid  | 11    | `watch … since … until`, poll, cancel and callbacks (8 incl. 3 mount), watch-since (2), scoped `perspective` block (1)                    | §4.9.2, §4.9.4, §4.9.6            | `vql_engine.cpp:581–750`            | new `vql/compile_watch.cpp`                         |
| Q5   | mid  | 7     | Pivots and computed dimensions (3), put/get `lens` (2), shape returned by a function (1), unbound `$shape` raises `TypeContractError` (1) | §4.8.3, §4.8.8, §4.10.1–4.10.3    | `dynamic_view.cpp`                  | new `vql/compile_dynamic_view.cpp`                  |
| Q6   | mid  | 3     | **Real bugs, not lowering**; see below                                                                                                    | §4.8.5, §4.8.8                    |                                     | `vql/frame_eligibility.cpp`, `vql/compile_call.cpp` |
| Q7   | mid  | 1     | `##{ !*, +d.history-test }` on a store proxy: `VqlMaskLinks cannot remove an internal store-ref index link` at `vortex/vortex_vm.cpp:821` | §4.8.3                            |                                     | `vortex/vortex_vm.cpp` (sole owner in W1)           |

The three Q6 bugs:

- `VQLValueTest.InvalidOffsetsRefuseBeforeMutation`: `$item/value("bad", "offset")` returns
  silently. It must raise `std::runtime_error` before any mutation.
- `VQLEngineTest.SproutMorphism`: `$r/=> [ "Alpha", "Beta" ]` throws
  `frame eligibility found a null AST node` at `frame_eligibility.cpp:411`.
- `VQLLambdaStepTest.UserDefinedFunctionBlockBodyAndWeave`: a `def weave` with a block body returns
  an empty result instead of the cell.

Tier choice: low tier only where a direct oracle exists and the change is a single new function
(Q1). Everything that touches history, streams or the VM is mid tier. A failed low-tier round costs
more coordinator time than the price difference saves.

### W2 and W3: VLace (L) and logic (P), each spike-first; V can run alongside

Each track starts with a **spike**: mid tier, read-only, no build. It returns a table of each
construct (or predicate), the existing opcodes and helpers that lower it, any "needs new opcode or
stdlib" item with justification, and the TSV tests it unblocks. The coordinator sends the "needs"
rows to the owner (D4) and only then fans out.

- **L** (99 tests).
  - Spec: `design/vlace-functional-language.md` §4–§7 and §13 (`std:xanadu`), plus
    `vlace-lens-bridge.md`.
  - Oracle: `git show e9090999^:apps/common/xanadu/vlace/compiler.cpp`.
  - Reuse: the closure machinery (`CreateClosure`, `ApplyClosure`, `RestoreBindings`, iterations
    50–55).
  - Cards, in order: (1) literals, arithmetic, comparison and `if` (VlaceCompiler); (2) `let`,
    lambda, application and letrec (VlaceCompiler, VlaceDriver); (3) lists, ADTs and `case`,
    including `NonExhaustiveMatch` and `NonLinearPattern` (VlaceE2E); (4) records (VlaceRecords);
    (5) prelude (VlacePrelude); (6) IO (VlaceIO, LensVlaceGate); (7) `std:xanadu` (VlaceXanadu).
  - Each card owns separate new files under `vlace/`. `vlace/compiler.cpp` dispatch is pre-stubbed
    as in W1.0. Card (1) also flips `LanguageExecutionCutoffTest.VlaceCompilerRefusesAstExecution`
    and `…VlaceDriversReportCompileRefusalWithoutEffects` to assert success through the VM.
- **P** (35 tests).
  - Spec: `design/vlog-logic-extension.md` §3–§6 and `vprolog-lens-bridge.md`.
  - The VM already has `Unify`, `IsVar`, `MakeVar`, `MakeTerm`, `Deref`, `Choice`, `Fail`, `Cut`,
    `ChoiceDepth` and `ScopedChoice`. There is no `ChoicePoint` opcode, although AGENTS.md says
    otherwise.
  - Oracle: `git show e9090999^:apps/common/xanadu/vortex/vortex_stdlib.cpp`; the solver was about
    1,400 lines.
  - Cards, in order:
    - P1: `VortexStdLib::solve` lowers to a graph. This turns VortexLogic (9) and VortexHost (2)
      green, including the deterministic order of `OrParallelLogicSearchIsDeterministic`.
    - P2: `vprolog::Compiler::solve` and `solveOnce` (VPrologCompiler 7), then the `build/vprolog`
      CLI (VPrologE2E 9). `QueryFailureExitsFalse` expects `false.`.
    - P3: LensVprologGate (5) and SqlLens (1).
    - P1 flips `LanguageExecutionCutoffTest.PrologCompilerRefusesHostResolution`.
  - The spike must say whether §6 clause selection fits the existing opcodes or needs U1; U1 is an
    owner decision.
- **V** (2 mesh tests, 14 disabled tests).
  - Missing lowerings: the `each` adverb, custom verbs, monadic `⍳ , ⊂ ⊃ ⍴ ⍉ ⊖ ⌽ * × ⌊ ⌈`, dyadic
    `⍳ , ⍴ ↑ ↓` and power, and rank arithmetic (`vpl/compiler.cpp:840–1010`).
  - Spec: `design/vpl-array-language.md` §2–§4.
  - Candidate reuse: the `sys:array` stdlib, e.g. `VortexStdLib::arrayIota`. Whether it is callable
    from a graph is **unverified**; the spike answers it.
  - Done when both mesh VPL tests pass, the 14 `DISABLED_` tests are re-enabled and pass, and
    `vpl_compiler_test.cpp:251` is flipped.

### W4: mesh, routes and the §4.12 gates (coordinator-led)

- **M**: the 4 multi-frontend tests (`AllFrontendsUsePrivateOwnedContexts`,
  `ParsingIsBoundedBeforeRecursiveLanguageConsumers`, `MeshJobs…EveryFrontend…` and
  `MeshHost…TwoOwners…`) must pass once L, P and V land. Anything still red is a mesh bug and gets
  its own card.
- **§4.12** (`vql-412-completion-gates.md`): the remaining parts of C2 and C4, then C6 stream
  lifecycle and parallel/mesh. C7's four §4.12.2 examples already have tests in
  `vql_computed_targets_clock_test.cpp`; confirm they still pass after the merge. C8 (route matrix)
  and C9 (measurement and lowering decision) are run by the coordinator, not fanned out.
- **Final gate:** `xuzz_test` with 0 failures and 0 non-profiler `DISABLED_` tests; `gleditor_test`
  830/830 and `zigzag_test` 256/256, or higher after the merge; `make format-check` and `make lint`
  clean. `make test` swarm tests are run by the owner (they need `veth`).

### ProgramArea dimensions

`ProgramArea` (`vql/execution.cpp`) marks the arena before a compile and releases it after the run,
unless something published names the program's cells. A dimension the run named is one such thing:
shape rules and path steps hold a dimension's number on their `d.vql.dim` edge, and release would
take the cell that number names.

The first guard counted `ArenaManifold::dimensions()`, which is the arena's own `ensureDimension`
table. The core files its dimensions as cells on the `d.dims` rank (`VortexCore::mintDimension`,
`findOrMintDimension`), so any dimension minted that way was invisible to it: a plain read such as
`##/+d.novel/value()` lost `d.novel` when its program was released. A narrow flag,
`CompilationResult::mintedDimension`, covered only the two compiler sites that write a `d.vql.dim`
edge.

The general mechanism is that `ProgramArea` also counts the `d.dims` rank at construction and asks
`mintedDimensions()` again after the run, so a mint by the compiler, by a run-time `DimByName` or by
anything else on the core keeps the program, with the reason "the run named a dimension the session
keeps". The flag and `dimensionForEdge` are gone. No `VortexCore`, `ArenaManifold` or reclaim
semantics changed, and no opcode was added.

Mint paths audited under `apps/common/xanadu/`:

- VQL: `VQLCompiler::resolveDimension` (`vql/compiler.cpp`) is a delegating wrapper over
  `VortexCore::resolveDimension`; the shape and path cells
  (`view_cells.cpp`, `shape_cells.cpp`, `path_cells.cpp`) and the run-time `#VIEW_PIVOT_DIM`
  `DimByName` (`compile_view_steps.cpp`) resolve through that same core function. All are inside
  `ProgramArea`'s window and now covered.
- VPL: `VPLCompiler::resolveDimension` delegates to the core too, and the VPL executor no longer
  constructs a compiler just to resolve a name; its lowerings mint on the core, but the VPL
  executor never marks or releases the arena, so nothing is dropped.
- VLace: `makeDim` lowers to `DimByName` with the mint flag (`vlace/lower_xanadu.cpp`); it runs
  under the caller's executor, so it is covered when that is VQL and unaffected otherwise.
- VAgent: the turn's `release(m0)` (`vagent/executor.cpp`) can roll back a core mint, which is why
  its dimensions are filed at genesis and `resolveDimension` refuses an unfiled name under a live
  mark (`vagent/meta.cpp`, `vagent/genesis.cpp`). Not changed.
- `VortexHost::resolveDimRef` and `MultiStoreCoordinator::resolveDimension` mint outside any
  program mark. The latter delegates to `VortexCore::resolveDimension`, the one canonical
  system-coordinate table plus mint-on-demand fallback.

Card CTLTARGETS built (2026-12-03, `design/projects/vortex-export-relocation.md` option B, branch
`ctltargets`): Jump, Branch, Call and Choice name their target as the opcode cell itself, as
BranchFalseCell and ScopedChoice already did, so export relocates it through the existing operand
wing with no special case and the four rows lost their `exportRefusal`. One table field,
`controlTarget` (§11.11), replaced the hand-written lists. `opsSegmentFormatVersion` is 3 and every
fixture was regenerated. Export now refuses by name a computed control target, a live return frame
and a live choice point. No opcode, no `ArenaManifold` change, and the A-class handle refusals
(ApplyPath, ShapeHolds, ShapeProject, ApplyShape) are untouched and await the owner's review after
V6.

## 5. Owner decisions

Decided on 2026-11-11:

- **D5:** the OpenSSL port landed on `main` first.
- **D1:** this branch keeps opcodes 47–80.
- **D2:** `main`'s direct-evaluator features are kept, refused, and given lowering cards (S1, S2).
- **D3:** `std::expected` where feasible, otherwise `QueryRefusal`. The spike found full conversion
  costly (259 throw sites, an estimated 2,000–3,500 lines) and boundary conversion cheap, so the D3
  card in W1 does the boundary conversion.

Ruled by the owner on 2026-11-11, after W0.3 (each ruling binds the cards that list it in the TSV):

- **R-WATCH:** a `watch` statement runs only with a `since` baseline backed by store history;
  otherwise it refuses. The poll API stays. `StreamingAndDeltaMetadata` and
  `MultiStatementScriptWithForAndWatch` are rewritten to expect the refusal, and the duplicate
  `RefusesSimulatedDeltaMetadata` (a merge artifact with the branch's body) is reconciled with them.
  Card Q4.
- **R-OBS:** rewrite the seven obsolete `main` tests as proposed per test in
  `.logs/w0/classification.tsv`: keep a refusal assertion only for forms that are still refused,
  with a message that names the feature, and assert success where the branch compiles the form. New
  card T1 (low tier, test files only, runs after the D3 card).
- **R-GEN:** tentatively, `local`, `topic`, `btpk`, `system` and `slices` refuse for a missing
  store, and `current()` is lowered. Card Q3. The owner also wants a way to select store
  alternatives, so that `local(x)` can fall back to or combine with `local(y)`. That is a language
  design item needing its own proposal and approval; nothing in this plan builds it, and the refusal
  must not foreclose it.
- **R-CTX:** compiling a context-relative path with no bound context is refused, except inside
  functor definitions. Card Q6.
- **R-NUM:** numeric comparison is exact. `ScalarComparisonCoercionBoundariesRemainStable` is
  rewritten to the exact rule. Card T1.
- **R-BARE:** bare `$s{...}` stays an in-place mask. `main`'s spec lines and the one assertion in
  `vql_semantics_repair_test` are corrected; `project` and `apply_shape` are still added. Card S1.
- **R-RERUN:** a compiled creation may run again and appends again; the "already used" assertion is
  dropped. Card T1.
- **MAIN:** `main`'s 13 failing tests and its format and lint debt stay out of scope. The gates are
  "no failure outside `MAIN`" and "no new format or lint violation relative to `main`".

Ruled by the owner on 2026-11-11, after the three spikes (D4). The spike reports, with the card
splits and the card-to-test mappings, are in `/data/git/gleditor-restore/.logs/w2/`
(`L0-vlace-spike.md`, `P0-logic-spike.md`, `V0-vpl-spike.md` and the three `*-cards.tsv`); they
replace the card lists under "W2 and W3" above.

- **Logic opcodes:** approved after a probe. A probe test first shows that `MakeVar`, `MakeTerm` and
  `Deref` outputs cannot be chained by a graph; if it fails as predicted, those three publish their
  outputs as cell references and `MakeTerm` builds through `Vlog::makeTerm`. If the probe passes,
  nothing changes.
- **`RelationNext`:** approved. A read-only accessor opcode plus a `setRelationProvider` hook.
- **`DimByName`:** approved. `DimByName(name, mintFlag)` for VLace `std:xanadu`.
- **`Hypertime`:** approved. No inputs, one Int64 output: the arena's operation high-water mark.
- **`Pow`:** approved now, with its own tests, although no existing test needs it.
- **VLace IO:** a host trampoline satisfies the policy. IO actions evaluate on the VM to pure
  description values; `runIO` performs the leaf effects and calls the VM for every force and
  application. No effect opcode.
- **`VPLEngine`:** becomes a thin facade over the VM executor; the dead interpreter is deleted; the
  three refusal tests are rewritten to prove that no AST is executed directly.
- **Untested VPL semantics** (key, empty reduce, copies of quoted cells): follow
  `design/vpl-array-language.md` where it speaks; otherwise refuse with a named message. Each card
  tests what it implements.

All four opcodes are appended by one serial card, O1, which owns `vortex/vortex_vm.hpp/.cpp` until
it lands, so that no two cards append to the enum. The workers' common instructions are in
`/data/git/gleditor-restore/.logs/card-brief.md`.

Ruled by the owner on 2026-11-11, after the first W1 batch. The full list of what that batch found,
including the shared-file hooks for a second integrator card, is in
`/data/git/gleditor-restore/.logs/w1/pending-owner-and-hooks.md`.

- **Cell-identity comparison:** approved. One read-only, pure opcode: two cell inputs, one Bool
  output. Needed by multi-subject `apply_shape`, `same_cell` and watch-since.
- **Detached topology copy for `project`:** approved after a read-only spike specifies it and
  confirms that nothing existing does it.
- **`PinHistorical`:** approved. A cell stream and a constant naming the (store, version) fold in;
  the matching historical proxies out; a cell absent from the fold yields nothing.
- **`ArenaManifold` undo of a space attach:** approved. `Mark` records the space count and
  `release()` truncates back to it, so a failed compile leaves no pinned history behind.
- **`find`:** no new opcode. It is lowered with `RelationNext` and a host-registered prose-hits
  provider (reviewer's verdict, adopted).

These go through a second serial opcode card, O2, after O1 lands.

Gate A (2026-11-11, shared branch at `98ecab03`, cards P0, V1.0, L0, Q1, Q3, Q4 and S1 merged):
`xuzz_test` 206 failures of 3892, nothing newly failing against the 225 baseline, 19 turned green;
`gleditor_test` and `zigzag_test` unchanged. The current failing list is
`/data/git/gleditor-restore/.logs/w1/gate-a-xuzz-failed.txt`.

Gate C (2026-11-12, shared branch at `895e2204`, adding O1, V2, W1.1, V3 and L1): `xuzz_test` 192
failures of 4058, 17 more turned green; `gleditor_test` and `zigzag_test` unchanged. Three names
outside the baseline failed under load from two concurrent worker builds
(`ArrayfiladeBenchmarkTest.Subscripting10000Cells`,
`VortexBenchmarkTest.MemoizedVsUnmemoizedExecution`,
`E2EBinaryOrchestrationTest.ForeignRunDragCreatesAReaderOwnedStore`); the two benchmarks pass alone
and the drag test passed three of four runs alone, so they are timing-sensitive and not regressions.
L-PARSE (`893eec8d`) was merged after the gate, on its own VLace run.

Gate D (2026-11-12, shared branch at `687bacf7`, adding L-PARSE and P1): `xuzz_test` 176 failures of
4081, nothing newly failing, 30 turned green against the baseline; `gleditor_test` and `zigzag_test`
unchanged. The current failing list is `/data/git/gleditor-restore/.logs/w1/gate-d-xuzz-failed.txt`.

Gate E (2026-11-12, shared branch at `0152df7f`, adding P2): `xuzz_test` 171 failures of 4107,
nothing newly failing, 35 turned green against the baseline; `gleditor_test` and `zigzag_test`
unchanged. The current failing list is `/data/git/gleditor-restore/.logs/w1/gate-e-xuzz-failed.txt`.

Gate F (2026-11-13, shared branch at `ab6993dd`, adding L2 and O2a): `xuzz_test` 154 failures of
4177, 53 turned green against the baseline (18 since gate E: the VLace kernel and the mesh tests
that run every frontend); `gleditor_test` and `zigzag_test` unchanged. The one name outside the
baseline is `ArrayfiladeBenchmarkTest.Subscripting10000Cells`, the timing-sensitive benchmark of
gate C. The current failing list is `/data/git/gleditor-restore/.logs/w1/gate-f-xuzz-failed.txt`.

Gate G (2026-11-13, shared branch at `e65ca318`, adding L3): `xuzz_test` 121 failures of 4239,
nothing newly failing, 85 turned green against the baseline (33 since gate F, all but two of them
VLace end-to-end, prelude and IO tests); `gleditor_test` and `zigzag_test` unchanged. The current
failing list is `/data/git/gleditor-restore/.logs/w1/gate-g-xuzz-failed.txt`.

Gates H to K (2026-11-18, after fifty-two commits of VQL, Prolog, VLace and VPL cards that landed
while the coordinator was away, then reviewed by range and repaired): H at `207917d3` had
`xuzz_test` 33 failures of 4468 (one real: the stale VLace phase test), I at the VQL and O2c repairs
22 of 4584, J with the VLace and Prolog repairs 22 of 4616, K at `280dc9d5` with the VPL and core
repairs 22 of 4648 (plus the timing-sensitive `ForeignRunDragCreatesAReaderOwnedStore`, which passes
three of three alone). Nothing newly failing at any step; `gleditor_test` and `zigzag_test` show
only their baseline failures. The 22 that remain are 11 Evidence and Subscription baseline failures
and 11 VQL tests for unlowered forms that refuse by name (`find`, dynamic views, pivots, lens
callbacks, shape assignments, user-defined function blocks). The current failing list is
`/data/git/gleditor-restore/.logs/w1/gate-k-xuzz-failed.txt`.

Gate L (2026-11-19, shared branch at `860cef27`, adding Q-FIND, Q-APPLYSHAPE-MULTI, VM-FRAME and
Q-CORPUS): `xuzz_test` 18 failures of 4732, six fewer than gate K and nothing newly failing
(`ChronofiladeBenchmarkTest.ScalabilityAndSpeedup` is timing and passes three of three alone). Seven
VQL tests remain for unlowered forms (dynamic views, pivots, computed dimensions, lens callbacks,
shape-valued functions); the rest are Evidence and Subscription baseline failures.

Ruled by the owner on 2026-11-18 and 2026-11-19, after gate K:

- **`find` as an anchor** lowers with `RelationNext` over a registered prose-hits provider
  (manifold-cell text first, then document lines, per store); `find` as a path step stays refused.
- **`VqlMaskProbe`** (appended after `ProjectTopology`): a read-only Bool opcode sharing
  `VqlMaskLinks`'s planner; it skips the store-ref index link on a foreign owner unconditionally.
  `{}` and `{*}` follow spec §4.8.1, not the pre-cutoff interpreter.
- **VM-FRAME:** the frame opcodes journal per key instead of copying eleven tables; VLace's
  `RunLimits` raises `maxBackingCells` to a large finite ceiling per run; the remaining whole-table
  copies (`GroupBegin`, `GroupNext`, `RestoreBindings`) are counted and open.
- **Core changes accepted without further review:** `promote` files minted dimensions on `d.dims`
  and maps the store's own proxy home cell; `BoundDimensionMember` has `solitary` and
  `boundAfterMark`.
- **Shape values** live in a compile-time table keyed by handle cell, persisted by the session: a
  deliberate exception to the cells-and-dimensions preference, to be moved to cells later.
- **Approved next:** a read-only VM accessor for closure values (so closure-creating programs
  release exactly) and, as its own pass, vagent arity-table entries for `ProjectTopology` and
  `VqlMaskProbe`.

Gate M (2026-11-19, shared branch at `6cec00bc`, adding Q-SHAPEVAR, O2d and Q-LENS): `xuzz_test` 14
failures of 4790, nothing newly failing, 192 turned green against the baseline list. Three VQL tests
remain (two pivot, one computed dimension); the rest are Evidence and Subscription baseline
failures. Rulings with these cards:

- **O2d:** `VortexVM::closureReferences` is a read-only, work-free accessor; a program that only
  creates closures is released, and one whose result or session binding holds a closure it minted is
  kept with a reason naming the holder. A session-level `let` closure stays in the arena (re-minting
  its descriptor would be a core change, not taken). Open: the accessor is called once per result
  cell naming an older closure, uncharged (memoise per object in `settle`).
- **Q-LENS:** lenses live in the compile-time handle table beside shapes. A lens callback may not
  capture variables (refused at bind by name), a lens may not be created inside a function body or
  escape through a closure or a def result, a lens step takes no yield mode, a bare `%` put carries
  no replacement and refuses, and a put with several replacements answers the source once per
  replacement.

Gate N (2026-11-19, shared branch at the Q-VIEW-B merge, adding VAGENT-ARITY, Q-VIEW-A and
Q-VIEW-B): `xuzz_test` 11 failures of 4836, nothing newly failing; every remaining failure is an
Evidence or Subscription baseline test, and no VQL test is red. Rulings with these cards:

- **VAGENT-ARITY:** `ProjectTopology` and `VqlMaskProbe` are variadic (fixed head plus (dimension,
  value) pairs, stride 2) and pure; arity refusals name the ordinal; 43 opcodes remain deliberately
  absent from the table behind a named allow-list a new opcode must join.
- **Q-VIEW-A:** pivot views lower through a `ViewHandle` entry in the compile-time table. The owner
  ruled that an entry lives as long as its handle cell exists, until D4(b) replaces the table.
  Handles carry a marker link on `d.vql.view`, so a handle from another engine or held after
  `clearVariables()` refuses by name. A cell created through a view refuses any later step.
- **Q-VIEW-B:** computed dimensions lower for a literal or a `./` path with plain dimension steps
  and optional `value()` or `count()`; a path answering more than one cell fails at run time by
  name.
- **D4(b):** run-time views need handles as arena cells with run-time dispatch (approved). V0 showed
  the rule fold works over existing opcodes but no opcode turns an Int64 into a cell reference; the
  owner approved two pure opcodes, `CellOfInt` and `IntOfCell`, over host providers. A release epoch
  on `ArenaManifold` (core) is approved to follow, to close the stale-source hole. Shapes and lenses
  stay on the table; each move needs its own approval.

Gate O (2026-11-19, shared branch after the V12 merge, adding CELLINT, EPOCH and V12): `xuzz_test`
11 failures of 4917, nothing newly failing, no VQL test red; all 11 are the Evidence and
Subscription baseline. Rulings with these cards:

- **CELLINT:** `CellOfInt` and `IntOfCell` (appended after `VqlMaskProbe`) bridge Int64 ref-boxes
  and cells. `CellOfInt` answers only a cell's birth number; any other number names no cell. Both
  are mesh-impure (a cell number depends on the evaluating arena's snapshot), refused at seal and at
  export for a constant operand, and refused by vagent by ordinal (no arity rows; owner approval for
  vagent arity covered only `ProjectTopology` and `VqlMaskProbe`).
- **EPOCH:** `ArenaManifold::releaseEpoch()` and `epochOfCell()`; an epoch is bumped by a truncating
  release, `hydratePrefix` and arena assignment (strictly monotone). `discard()` truncates no cells
  and does not bump. The VQL handle table drops an entry whose recorded epoch no longer matches.
- **V12 (views as cells):** a view cell holds its rules on `d.vql.rule`; a handle carries source and
  view Int64 boxes (`d.vql.view`, `d.vql.of`) and a witness rank `d.vql.epoch`. Steps on streams
  that may hold handles run a two-branch guard over shared fold, wrap and resolve subroutines built
  once per program (about 57 ops per step site, pinned at 60). Views over run-time sources work; the
  view entries are gone from the compile-time table except `ComputedViewRules`, keyed by the view
  cell. A stale or foreign handle refuses by name when a step on a constant handle is compiled,
  including by literal id. Pivot and mask handles from another engine or after `clearVariables()`
  step, since the handle carries its view and source. Open: no in-graph epoch read (the reviewer
  argues no reachable program needs one); a handle copied by value without its witnesses is
  unchecked; shapes and lenses remain on the table, each move needing its own approval.

Gate P (2026-11-19, shared branch after the EPOCHREAD merge, adding VLACE-ISEOF and EPOCHREAD):
`xuzz_test` 11 failures of 4963, nothing newly failing; all 11 are the Evidence and Subscription
baseline. Rulings with these cards:

- **VLACE-ISEOF:** `isEOF : IO Bool` is a host-stream peek in the IO trampoline (the VM has no
  handle on the stream); it blocks like `getLine` on an interactive stream and leaves `getLine`'s
  named end-of-input error intact. Naming the variable in type errors for `if not isEOF` and for an
  IO variable passed where a Bool is expected was not done.
- **EPOCHREAD:** `EpochOfCell` (appended after `IntOfCell`) reads the epoch of a cell; an absent
  operand refuses by name. It is mesh-impure and vagent-refused by ordinal like the other two cell
  number opcodes. The wrap step writes each handle's witness cells in the graph (source epoch, then
  view epoch, on `d.vql.epoch`; new cells only), and the shared resolve routine refuses by name a
  handle whose witness is missing, not an Int64, or no longer matches. The witness exemption for
  handles minted by the running program is gone. Open: after an arena assignment every witnessed
  handle refuses as reused (host and graph agree); copies made other than by `settle()` are
  untested.

Gate Q (2026-11-19, shared branch after the FRAME2 merge, adding SMALL1, RESIDUAL and FRAME2):
`xuzz_test` 11 failures of 4976, nothing newly failing; all 11 are the Evidence and Subscription
baseline. `gleditor_test` and `zigzag_test` show one failure each, as in every gate since K. Rulings
with these cards:

- **FRAME2:** `GroupBegin` and `GroupNext` journal per key (worst case 7 and 13 records);
  `RestoreBindings` moves the old tables aside and swaps them back on failure. Behaviour is
  identical on every success path and every failure before the first change; after a failure
  injected after a change, hash iteration order may differ (documented in `table_undo.hpp`), and
  `rollback()` is `noexcept` but allocates. The golden transcript
  `tests/samples/vortex/group_opcode_transcript.txt` was captured from the unchanged code.
- **RESIDUAL:** the pre-cutoff host interpreter in `vql/` is deleted (about 2,350 lines); it held a
  known divergence from §4.8.1. Anything that cited it as an oracle reads
  `git show 4bbaa050:<path>`.
- **SMALL1:** `mesh::evaluate` of VQL source runs `project` in the evaluator's own arena; a sealed
  artifact naming `ProjectTopology`, `CellOfInt`, `IntOfCell` or `EpochOfCell` is refused by name.

SHAPECELLS (2026-11-20, branch `shapecells`, from `df0967b6`): the data half of V5, D1 to D5 of
`vql-shape-dispatch-design.md`, plus P3. A shape value is now a handle that heads its rules as cells
(`vql/shape_cells.hpp`, `compile_shape_cells.cpp`): the `d.vql.rule` rank a view uses, with kind,
negation, direction and bidirectionality cells per rule and one of four target forms (a scalar on
`d.vql.target`, a `d.vql.void` self-edge, a `d.vql.nested` shape cell, or a `$name` binder on
`d.vql.to`). No flag says test or assignment, since the consumer chooses the reading (§8.7). A
computed target is graph code emitted where the shape is made (`emitShapeTargetCapture`): one
`IteratorNext` pair asserts exactly one value, a `VqlBoxScalar` copy is linked on, and an empty
stream takes the void branch; this is why the copy is fresh and why a later rebinding cannot move
it. Handle and nested shape cells carry an epoch witness (`staleShapeReason`, refreshed after
`settle()` re-mints, as for views), and `shapeOfHandle` refuses a stale one by name. The ceilings
4096 and 128 are `vql.shape.max_rules` and `vql.shape.max_depth` in `system://settings`; the
engine's `ShapeLimits` default to `shape_limits.hpp` and `VortexHostConfig::fromStore` hands the
stored values to its engine. `vquery`, the mesh evaluator and a bare `VQLEngine` have no settings
store and keep the defaults, as the other VQL limits (`CompilationOptions::Limits`) always did.

What stayed on the table, and why. The `Shape` alternative stays in `CompiledHandleTable`: the
variant is shared with `LensPair` and `ComputedViewRules` (`ast.hpp:579`), the static lowerings take
a `ShapeLiteral`, and a captured target exists only when the program runs, so a compile-time
consumer cannot read it back. The visible cost is that `apply_shape` of a held shape with a computed
target still evaluates the expression at the consumer (as before) while the cells hold the captured
value; closing that is the consumer cards' (P1, P2 and the `apply_shape` reader). Static programs
are pinned by an operand-shape hash of their disassembly in `vql_shape_cells_test.cpp`. W2 keeps its
remainder: a handle with no witness is not refused here, only one whose witness is wrong. Q8 refuses
at parse, not at mint, because the grammar had no node for a default in a shape and a node added
only to be refused is dead weight. A computed target made where the one handle cell serves many
turns or calls (a function body, an iterator or quantifier body, a rest group, an element-wise
contract) is not captured: the rule carries a `d.vql.late` self-edge and no target, and this query's
consumers (`apply_shape`, a predicate, `project`, a returned handle) read the expression where they
stand, as they did before shapes were cells, so every form that compiled at `df0967b6` still does.
The one remaining refusal is a later query naming such a handle, whose free names have no scope to
be read in; and a target relative to the subject stays refused (Q9). A cell reader must refuse a
late rule by name, not take it for presence-only. Reading a rank or a nested edge of cells it did
not write uses `zigzag::rank` (ends at a dead end, a self-link, a ring closing on its start, or the
traversal bound) and a seen-set across nested edges, so a hand-built cyclic shape is walked once
(superseded by SHAPEWALK below: the nested edge is bounded by the depth ceiling instead). Path,
functor and closure targets (`d.vql.via`, RP1) refuse by name. The price is cells: a one-rule shape
is seven (handle, witness, five for the rule), and a rebound variable leaves them behind as it
always left its cell, so three growth tests now bound that by the shape's own footprint, not by one
scalar. The shape dimensions are named when the engine is made, as the marker was, so the first
shape of a session keeps no program.

Gate R (2026-11-20, shared branch at `7717d58e`, adding SHAPEPRED, SHAPECELLS and SHAPEDISPATCH):
`xuzz_test` 11 failures of 5049, 73 more tests than gate Q and nothing newly failing; all 11 are the
Evidence and Subscription baseline (EvidenceIrcController 1, EvidenceIrcTransport 2,
EvidenceWorkflow 5, Subscription 3). `gleditor_test` and `zigzag_test` show one failure each
(`UiWidgetTest`, `EvidencePanelTest`), as in every gate since K. The per-card counts were not
recorded at their merges; the figures here are the gate's, and
`ArrayfiladeBenchmarkTest. VQLPredicatePushdownPruning` is load-flaky and passes alone. Rulings with
these cards:

- **SHAPEPRED** (merge `df0967b6`): a shape handle is marked (a one-cell closed rank on
  `d.vql.shape`), so a handle the table has no record of refuses by name in a bare or braced
  predicate instead of reading as a value, and a shape used as a value (an operand, a builtin
  argument, an anchor, a step, an `if` condition) refuses with "a shape value cannot be used as". A
  shape named by a variable or returned by a definition lowers like the literal. The frame
  eligibility widening on bare variables was removed.
- **SHAPECELLS** (merge `eb529878`): the paragraph above. Rulings: Q5 capture by value at mint with
  four conditions; Q8 refuses a `:=` default at parse; Q9 refuses a subject-relative target at mint;
  the ceilings 4096 and 128 are settings; the compile-time table keeps its `Shape` alternative.
- **SHAPEDISPATCH** (design merge `7717d58e`): no code. Fifth-round rulings: RP2 (the first-class
  path handle) approved on all seven items and scheduled now; the computed guard loosened so
  `def g($x) := {*, +d.tag: $x}; g(##)` works (built in `9d813896`); `walkShapes` takes standard
  rank cycle protection; card RECLAIM defined (§7.4 of `vql-shape-dispatch-design.md`) because a
  one-rule shape leaves seven cells per query that nothing reclaims.

Measured on `shapewalk` merged with RP-PATH (`3ff3b5e1`): `xuzz_test` 5084 tests, 11 baseline
failures plus load-flaky timing benchmarks that pass alone (Vortex `MemoizedVsUnmemoized...` fails
about one run in three under load); `zigzag_test` 268 with 1 failure, `gleditor_test` 842 with 1.

SHAPEWALK and RECLAIM stages R0 and R-E (2026-11-20, branch `shapewalk`, from `7717d58e`): the sixth
and seventh rounds (§6.1.3 of the design), no core change. `walkShapes` drops its seen-set: a rule
rank ends under `zigzag::rank`, and the nested edge is bounded by `vql.shape.max_depth` and refuses
by name past it, so `staleShapeReason`, `hasLateRule` and `refreshShapeWitnesses` take the ceiling
and report the refusal in their result. `registerShape` interns: a shape whose cells follow from its
text alone (wildcard, pivot and dimension rules with no target, a literal target, or a nested shape
that is itself so) answers the equal handle the session already holds, looked up in the handle table
that exists rather than in a second index, when that handle's witness is present and still the
cell's own epoch. A computed or late target, a name, a computed rule, a Binding mint and a view are
not interned. The three growth tests are now footprint tests (a repeated query adds nothing to the
cost of rebinding a scalar), and one honest rate test stays, named as awaiting R-C, for a stream of
distinct shapes. R-C (a reachability copy from the session roots and an arena swap) is a later card,
after P1b's walker and before RP2 reaches a user. Built since: see RECLAIM R-C below.

Open after gate K: the VM frame opcodes copy their tables on every call and return, so rendering a
lazy VLace list and long IO loops cost time quadratic in their length (needs a core change, awaiting
approval); `mesh::evaluate` of VQL source runs `project` by the owner's ruling, and a sealed
portable artifact refuses `ProjectTopology` by name at seal and at decode (pinned by
`ProjectTopologyOpcodeTest.MeshEvaluateOfVqlSourceRunsProject` and
`...ADecodedArtifactNamingItIsRefusedByName`). The two differ because VQL source is evaluated in the
evaluator's own private arena, where the detached copies `copyTopology` mints are unobservable
outside the run, while an artifact is bytes that must answer alike in any arena and memoise by
content, which fresh cells on every run defeat. `CellOfInt`, `IntOfCell` and `EpochOfCell` are
refused the same way, for the same portability reason. The residual shape interpreter
(`vql/shape_eval.cpp`, since deleted) by code reading counted the store-ref index link on a
foreign-owner proxy (`{}` is false, `{*}` is true through `dimensionsOf`), unlike the VM's
`VqlMaskProbe`, but it is dead: `evaluateShapePredicate` is private, reached only from
`evaluateFactor`, `evaluateTerm` and `evaluatePredicate`, whose roots (`executeBlock`,
`executeScriptBody`, `evaluateBindings`) have no caller in `apps/`, `tests/` or `tools/`, and every
public entry (`execute`, `tryExecute`, `evaluatePath`, `pollWatch`) compiles and runs on the VM. No
query, host-API call or test reaches it, so the quirk is confirmed but moot; the residual
interpreter was deleted as a whole (RESIDUAL card), not fixed in this file; closure-creating VQL
queries keep their program; VLace has no `isEOF` form; nested enclose and an outer product with an
empty operand refuse by name in VPL.

**Model usage is a capacity limit too.** Eight mid-tier workers at once exhausted the five-hour
usage limit twice, and four exhausted it again. By the owner's instruction (2026-11-12), run at most
two agents at a time, workers and reviewers counted together.

Ruled by the owner on 2026-11-12, after the second batch (W1.1, V3, L1 and P1 reviews):

- **`<=` and `>=` on versions:** ancestor-or-equal, so `@a <= @a` is true; unrelated branches are
  false for all four ordering operators. The spec's hypertime operator table gains the two rows.

- **Program cells after a VQL run:** fix in O2 with the approved arena undo. Mark before compile,
  release after the run, and copy out result cells the program itself minted before the release. The
  same mechanism is Q3's failed-compile cleanup.

- **`Mount` and `SessionMount`:** unify; the engine's type becomes an alias of the compiler's. Rides
  on Q2.

- **VLace reference copies (L1 D2):** no new opcode. `emitCopy` stays a value copy; L2 adds
  `emitCopyReference` over `CopyCellRefs` for operands the lowering knows are references. A
  value-preserving copy opcode is reconsidered only if L2 meets an operand whose kind is unknown
  while lowering.

- **`CompileError::ArithFault`:** approved and added (division by zero). No type-test opcode for
  `++`/`+`: the type checker owns it, and lowering refuses untyped input by name.

- **`FrameScope` in the frozen `logic_compile.hpp`:** one amendment approved, two fields
  (`scratchOk`, `freeTemps`), so `variableSlots` holds no sentinel keys. It lands with P1, before P2
  and P3 start.

- **`⍴ ⊂ …`:** the `kRhoEnclosed` guard stays; V10 makes it reachable and adds the source-level
  test.

- **VLace parser defect** (`1 > 2 || 3 < 4` drops the tail, `parser.cpp:624-627`): fix in this work,
  as its own small card (L-PARSE) ahead of L2.

- **Prolog cycle budget:** the default is read from `system://settings`, with a 10,000,000 fallback
  in place of 100,000. Rides on P2.

- **Reversed views are bounded (V4, ruled 2026-11-12).** A view had no extent, so `⌽A` of `5⍳d.1`
  walked on past A's head into the home cell and `⍴⌽A` was 6 where the spec says 5. A reversed axis
  now carries a bound and every walker ends there; views stay free of copies. The bound is a stop
  cell (the operand's old origin), which needs O2's cell-identity opcode, so card V4b waits for O2.
  It amends the frozen `graph_emit.hpp` and the executor's view type once. V4 stays unmerged and
  V5–V13 stay parked until V4b lands, since they share the walkers.

- **Prolog arithmetic follows ISO (P2, ruled 2026-11-12).** Division by zero and an unbound or
  non-numeric operand abort the query with a named error, as integer overflow already does; they do
  not fail quietly. `mod` takes the divisor's sign and `rem` is added for the truncating remainder.
  A quoted atom such as `'5'` is not a number, statically or at run time.

Ruled by the owner on 2026-11-13:

- **VLace spec §8.1:** `d.thunk` stays, as an arena-only dimension; the unused `d.memo` and
  `d.blackhole` are removed; §8.1 now says "no persistent dimension". The code removal rides on L3's
  fix round.
- **Reversed views stay live (V4b, replaces the stop-cell form of 2026-11-12).** The first V4b made
  `⌽A` a snapshot: its far end was found when the reverse ran, so it did not grow with `A`. The
  owner refused that. A view now keeps the operand's origin and each axis carries a reversed flag; a
  reversed axis is read from the rank's far end back to the origin, which is its own stop cell
  (`SameCell`). `⌽⌽A` is `A`, the first row of a matrix does not change under reverse, and the
  "already reversed along another axis" refusal goes away. A reversed read walks the rank twice.
- **Out-of-order mark release:** refused by name. Releasing a mark while a later mark is still
  outstanding regrows cells in `ArenaManifold` today; `release()` returns a typed refusal that names
  both marks instead. Rides on O2b.

O2 was split: O2a (cell-identity compare `SameCell`, arena space undo) is merged; O2b carries
`PinHistorical`, program-cell release with copy-out, the `project` spike and the out-of-order
release refusal.

Ruled by the owner on 2026-11-18, after the work that landed while the coordinator was away
(fifty-two commits, reviewed afterwards by range):

- **Empty reduce (VPL):** `+/⍬` is 0 and `×/⍬` is 1; `⌈/` and `⌊/` of an empty rank refuse by name.
- **Take is a view with a far-end bound:** `n ↑ A`, a negative drop and a take or drop of a reversed
  rank are live views over A's cells with an optional per-axis bound (a stop cell); `graph_emit.hpp`
  needed no change, `VplView` gained bounds. A bound is a fixed cell, so these fix their far end
  when evaluated, while a positive `n ↓ A` on an unreversed rank grows with A. `n ↑ A` beyond the
  length and a negative take refuse by name (no fill cells: a view mints nothing).
- **VPL numeric repairs, in the lowering and not the VM:** `=`, `≠` and the grade tie-break compare
  numbers by value (`2.0 = 2` is true) with a numeric guard so text does not coerce to 0; `÷` is
  division on doubles and a zero divisor is a named failure; arithmetic on a text literal refuses at
  compile time and on a non-numeric cell at run time. The VM's `Eq` is unchanged.
- **Closure opcodes approved after the fact:** `CheckClosureCall`, `GroupBegin` and `GroupNext`, the
  group frame ports, closure call modes, retained-group accounting and closure descriptor tag `/3`,
  all from the closure-signature commits (named, variadic and lazy-default arguments).
- **`Value` and `Splice`** refuse non-Int64 offsets and lengths by name instead of coercing.
- **`wroteOlderCellSince` takes an optional second mark** (the program's own attach writes happen
  after the first mark). Programs that compile a closure keep themselves (a named, documented limit
  of about 142 cells per run) until a read-only VM accessor for closure values is approved.
- **Versions that do not exist:** a pin at one yields nothing; `watch … since` refuses by name. A
  path-step pin answers "reachable at that version" by walking the pinned fold.
- **Arena mark order:** the approval of refusing out-of-order release by name covers `Mark::serial`
  and the typed `MarkResult`.

New cards from these rulings:

| Card     | What                                                                                                                                                                                             | After |
| :------- | :----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | :---- |
| L-PARSE  | Fix the VLace comparison-chain parse defect, with tests                                                                                                                                          | L1    |
| L-RENDER | Rendering a long VLace list: one VM run per element, and the runs' backing cells accumulate until the frame limit refuses (found in L3's fix round; 100,000 elements fail cleanly after minutes) | L3    |
| V4b      | Bounded views: a stop cell on reversed axes, honoured by every walker and by read-back                                                                                                           | O2    |
| O2       | Cell-identity compare, `PinHistorical`, arena space undo, program-cell release, project                                                                                                          | O1    |

RP-PATH (2026-11-20, branch `rppath`, from `7717d58e`): steps 1 to 3 of the shortest order to RP2
(`vql-shape-dispatch-design.md` §4.3), data half and standalone walker only.
`vql/path_cells.{hpp,cpp}` add the `d.vql.path` and `d.vql.step` and `d.vql.clamp` constants
(direction, bidirectionality and the witness reuse the shape rule's dimensions; a step has no
negation and its text is its dimension), `mintPath` (refuses a `$name`, anything beyond signed steps
and literal clamps, and more steps than `vql.path.max_steps`, before minting a cell), `readPath`
with rank cycle protection and a stale-witness refusal, `walkPath` (a bounded C++ walker over the
same linked reads as `RankBegin`, charged to the arena's work budget, returning every cell reached)
and `pathTargetMatches` (Q10: several refuse by name; Q11: by value). The ceiling is
`ShapeLimits::maxPathSteps`, plumbed from `VortexHostConfig::fromStore`. No opcode, no VM change,
and neither `compile_functor.cpp` refusal is lifted. Next RP2 card: the `ApplyPath` opcode over
`walkPath`, the path handle kind, lifting the two refusals for the closed subset, and sharing by box
and recorded epoch.

RP2 (2026-12-01, branch `rp2`, from `588b4014`): the first-class path handle, items 1 to 7 of
`vql-shape-dispatch-design.md` §8.10. A path value is the path cell itself (marker, epoch witness
and step rank from RP-PATH); `HandleKind::PathHandle` joins `handleKindOf`, and a bare variable
holding one is applied with `ApplyPath`, **opcode 100** (appended after `EpochOfCell`, 99; every
earlier number is unchanged, and the decode ceilings of the VM, the mesh and vagent moved to it).
`ApplyPath` is a stream opcode over `walkPath` (inputs: subject stream, handle number, the compiled
step ceiling; output: the reached cells), charged to the arena's work budget per link read, and it
refuses by name a number that names no live path, a missing or stale witness, and a path over the
ceiling. It is classified **not mesh-pure** and **not exportable**: the handle is a cell number of
the evaluating session's arena, so the same bytes would name another cell elsewhere, and a run-time
handle has no sealed form before V6; both refuse by name. Vagent has no arity row (refused by
ordinal, as `CellOfInt` is) because it neither mints nor applies a handle. A closed functor is
returned with `return $p` (minted under the ceiling; a free variable refuses by name), is held in a
session variable, and is passed to a def by expanding its steps (the copy case, so no handle number
is baked into a frame). `settle()` carries a returned path out of the released program and
`refreshPathWitnesses` rewrites its epoch scalar, as for shapes; a handle the session already holds
is shared as is. Wiring a path as a shape target (`d.vql.via`) was not built here; P1 below did it.
The two `compile_functor.cpp` refusals gate version-pinned and master-dereferenced functor anchors,
which have no meaning for a path, so they stay, reworded; the run-time cases §8.10 describes were
the refusals at `return $functor` and at applying a bound variable, which are lifted. `equalByValue`
is now one exported function (`vortex_comparison.hpp`). Path handles grew the arena by a fixed
number of cells each until RECLAIM R-C (below); the rate test now names the trigger it holds below,
and a footprint test holds the bound above it.

RECLAIM R-C (2026-12-02, branch `reclaim`, from `0a414d11`): the arena of a VQL session is collected
from its roots at a query boundary, as `vql-shape-dispatch-design.md` §7.4 specifies (status
paragraph of 2026-12-02 there: roots, the floor, refusals, epochs, trigger, measurements and the
open questions). `ArenaManifold::reclaim` copies what the roots reach into fresh storage and swaps
it in, refused while a mark is outstanding; `VQLEngine::reclaim` re-keys the handle table,
variables, mounts and witnesses and rewrites a view handle's boxes; the trigger is the setting
`vql.reclaim.trigger_cells`. No opcode, dimension, `CompactOpNode` or VM change was made. The arena
footprint of a session is now a function of its live set (new tests `arena_reclaim_test.cpp`,
`vql_reclaim_test.cpp`, and the shape and path footprint tests).

RECLAIM R-C rulings (2026-12-02, branch `reclaim`, merged with `shapeholds`): collection stays on by
default with the trigger 16384, and hosts must bind, pass as context, register or raise (rule in
§7.4 and on `VQLEngine::beginQuery`); context cells of a query are pinned, not rooted; the exception
after the swap is accepted as is; new card, host root registration (`VQLEngine::registerRoot`,
`unregisterRoot`, `rootCell`; renumbered and read back through the id, `Died` by name); and the
settle check compares size and release epoch, option (c), approved. Details, tests and counts in
§7.4. The incremental collector and write barrier remain a later card only if measurements call for
it.

P1 ShapeHolds (2026-12-02, branch `shapeholds`, from `0a414d11`): the opcode and the `d.vql.via`
wiring, §9 of `vql-shape-dispatch-design.md`. **Opcode 101**, appended after `ApplyPath` (100); the
decode ceilings of the VM, the mesh and vagent moved to it.
`ShapeHolds(candidate, handle, max_rules, max_depth, max_path_steps) -> Bool` folds a shape handle's
rule rank as the compiled predicate does (`vql/shape_holds.cpp`): scalar targets by value,
`d.vql.void` never matching, a binder a presence test, nested shapes recursively, wildcard and exact
forms through the mask planner `VqlMaskProbe` shares (`planMaskRemovalsFor`, split out of
`planMaskRemovals`), and a `d.vql.via` target by `walkPath` from the candidate, one cell reached
compared by value. Epoch witnesses are checked at specialise time, at run time (shape, nested shapes
and path targets) and refreshed at settle copy-out. Classified not mesh-pure and not exportable,
both refusing by name; no vagent arity row. Path targets (inline functor, `let`-bound functor, held
path value) now mint instead of refusing; a free variable and a closure stay refused. A held shape
with a path target is tested by a bare `[$s]` predicate and refused by name by every static
consumer. The rule owns a copy of the path rather than sharing it by a box (a deviation from §8.10's
"share where possible"; owner question recorded in §9). Tests:
`tests/xuzz/vql_shape_holds_test.cpp`.

S1 spike for shape dispatch (2026-12-02, §7.5 of `vql-shape-dispatch-design.md`, branch `spike-s1`):
a Vortex interpreter for the shape predicate agrees with `ShapeHolds` where it answers, serves none
of what `ShapeHolds` refuses, and costs about 30x per rule, 71 cells and 1.9k fuel per call. Owner
rulings: `ShapeHolds` is the only run-time shape predicate and `std:shape` (P5) holds thin wrappers
that call it, never re-implementing the fold; pivot, computed and late rules stay refused as
predicates (computed waits for V6 lens closures); a `d.vql.dim` rule-to-dimension edge is approved
as its own later card; the prototype is dropped, not kept as an oracle.

`d.vql.dim` edge (2026-12-02, branch `vqldim`, from `af153085`, §7.5.9 of
`vql-shape-dispatch-design.md`): each dimension or nested shape rule and each path step now names
its dimension cell on `d.vql.dim`, so `ShapeHolds` and `walkPath` follow one link instead of
searching the `d.dims` rank by text. The edge is an Int64 box per rule, not a link to the dimension,
because a link evicts and a dimension has one neighbour a side. A missing or wrong edge refuses by
name (W2's ruling), never a search; reclamation reaches and rewrites the boxes; a dimension minted
by a compile keeps its program (`CompilationResult::mintedDimension`). 4096 rules over 4096
dimensions fell from 536 ms to 4.3 ms, a 64-rule shape beside 4096 unrelated dimensions from 13.5 ms
to 52 µs; fuel is unchanged. No opcode, VM or `CompactOpNode` change. Tests:
`tests/xuzz/vql_dim_edge_test.cpp`.

Handle refusal (2026-12-02, branch `handlerefuse`, from `f7cc4d60`), owner-approved: wherever a
shape or path handle is expected, an operand that is not a marked handle of that kind is refused by
name and never read as a plain value (`ShapeHolds`, `ApplyPath`, and the compile-time consumers).
The bare `[$s]` predicate is ambiguous by grammar and unchanged; see §10 of the design.

Owner rulings after the probe and S1 (2026-12-02, §11 of `vql-shape-dispatch-design.md`): S2 cost
ratio fixed before it runs, median overhead at most 0.25 and worst case at most 1.0, excluding rule
counts over 10x the subject's cells, fuel primary with a wall-time check, same bounds for
`apply_shape` (§11.1). Bare `[$s]` stale number accepted as a host-rule breach, undetected;
epoch-qualified handles recorded as a possible later core card, not approved (§11.2). Probe issue H:
`ShapeHolds` will charge one VM cycle per rule read, core change approved, card not started; an
arena work limit refused (§11.3). Cards approved, not started: `ProgramArea::mintedDimensions`
ignoring core dimensions in general (confirm, fix); suspected quadratic arena growth with deep
composed nests (diagnose, a diagnosis is running) (§11.4).

Card P4 built (2026-12-03, §11.7 of `vql-shape-dispatch-design.md`, branch `p4arity`): vagent arity
rows for `ApplyPath` (3 inputs, 1 output) and `ShapeHolds` (5 inputs, 1 output), both fixed. No
opcode, VM or behaviour change; the earlier "vagent has no arity row" statements above are
superseded. `ShapeProject` (P2) is unbuilt and owes its row. A new test,
`tests/xuzz/opcode_tables_agree_test.cpp`, checks every opcode name table against the top ordinal.

Card APPLYOP built (2026-12-03, §11.8 of `vql-shape-dispatch-design.md`, branch `applyop`): opcode
102 `ApplyShape` applies a held shape handle at run time (mask folded from the rule rank, scalar
targets boxed per subject, path targets exactly one cell, reciprocal check, one savepoint, one cycle
per rule read). `apply_shape` lowers to it where the static lowering cannot read the handle. S2
against the real opcode: cycles median 0.053, worst 0.378, inside the owner's bound. P2 is next.

Card P2 built (2026-12-03, §11.9 of `vql-shape-dispatch-design.md`, branch `p2project`, commit
`bb7dfc35`): opcode 103 `ShapeProject` projects a held shape handle at run time (rule rank folded to
the `EdgeSelection` `compileProject` folds, the unchanged `copyTopology`; masks only, targets
refused by name by both paths). On the owner's condition, `ProjectTopology` and `ShapeProject` now
charge one cycle per cell copied (`copyTopology`'s charge callback, asked before anything is
minted), so existing `project` cycle counts rise by the copy size and no test or limit changed.
vagent: arity row 5 in, 1 out, not impure (as `ProjectTopology`); the ceiling is 103. S2 against the
real opcode: cycles median 0.019, worst 3.04 (4096 rules over 1,041 cells, down from 13.3 and
accepted by the owner on this charge), next worst 0.765; fuel worst 0.130; wall worst 0.30.
`project` with a target filter is not built (P2's design does not cover it).

Card COMPUTEDVAL built (2026-12-03, §11.10 of `vql-shape-dispatch-design.md`, branch `computedval`):
the owner-approved route (a) of §8. A computed shape rule `+d.x := expr` that reads no candidate is
evaluated once where the shape is minted and stored as an ordinary `d.vql.target` scalar, so
`ShapeHolds`, `ApplyShape` and `ShapeProject` read it as a literal's (the last refuses it as any
target). Zero or several values, a non-scalar, a handle, a shape or closure value and an unbound
name refuse by name; a rule that reads the candidate, or is made in a loop or function body, stays a
dynamic-view rule and every shape reader refuses it with "per-candidate computed rules need route
(b)". Route (b), closure re-entry, is not approved and not built. No opcode, VM, `ArenaManifold` or
opcode-table change. Tests: `tests/xuzz/vql_computed_shape_test.cpp`.

## 5a. Original decision table (before W0)

| Id  | Before | Decision                                                                                                                   | Recommendation                                                                                                                                                          |
| --- | ------ | -------------------------------------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| D1  | W0.2   | Which side keeps opcodes 47–51                                                                                             | Keep this branch's 47–80, renumber `main`'s five to 81–85, and regenerate any artifact that stores opcodes. That moves 5 names instead of 34.                           |
| D2  | W0.2   | `main`'s direct-evaluator additions (`apply_shape`, relations, windows, watch/since/delta changes)                         | Keep the parsing and data structures, refuse execution until lowered, and add a W1 card per feature.                                                                    |
| D3  | W1     | Compile-time refusals reach callers as `std::invalid_argument` (`vql_engine.cpp:174`); 3 tests expect `std::runtime_error` | Throw a `QueryRefusal` that derives from `std::runtime_error` for "unsupported or unknown" (runtime-shaped) refusals, and keep `invalid_argument` for malformed source. |
| D4  | W2/W3  | New opcodes or stdlib found by the spikes                                                                                  | Approve each separately, as per standing practice.                                                                                                                      |
| D5  | W0.1   | Land the OpenSSL port on `main` first and merge it in, or on this branch                                                   | `main` first, since `main` is equally broken.                                                                                                                           |

`std:shape` (P5) built (2026-12-02, §11.5 of `vql-shape-dispatch-design.md`, branch `stdshape`,
commit `c9f6ceb9`): two Vortex wrappers over `ShapeHolds`, `std:shape/holds` (candidate number,
handle, three ceilings, answers Bool) and `std:shape/first` (anchor number, dimension, direction,
handle, three ceilings, answers `found` and a cell number). No opcode, VM or host change; the handle
and ceilings pass straight into the opcode, so the witness checks, the unmarked-number refusal and
the per-rule cycle charge apply unchanged. Tests: `tests/xuzz/vql_std_shape_test.cpp`.

Card APPLYSHAPE built (2026-12-02, §11.6 of `vql-shape-dispatch-design.md`, branch `applyshape`):
`apply_shape` assigns a held handle's path targets by `ApplyPath` per subject (exactly one cell),
and a handle with a path target or a `d.vql.nested` box is tested by `ShapeHolds` as a predicate or
a braced rule's target, which lifts the deep-composed-nest refusal. `project` of a target stays
refused by name. No opcode, VM or core change. Waiting on the opcode decision: run-time
`apply_shape` mutation (§11.6 lists what it must cover) and P2.

Card OPDESC built (2026-12-03, §11.11 of `vql-shape-dispatch-design.md`, branch `opdesc`): one
descriptor table in `vortex/opcode_table.hpp` (a `-Wswitch`-checked switch, one row per opcode) now
holds name, operand counts, purity, mesh and export status, stream flag and the refusal texts. The
VM decode and operand checks, mesh, export, stdlib raw calls and vagent derive from it, VQL and VPL
print its one UPPER_SNAKE mnemonic, and the "fill the mnemonic gaps" card is absorbed. User-visible
text changes are the disassembly mnemonics. Runs before V6 item 3: ApplyLens is a row plus its VM
body.

Route (b) refused (2026-12-03, owner ruling, §8.3.1 of `vql-shape-dispatch-design.md`, branch
`routeb`): the use-case spike found no compelling case, so closure re-entry per candidate is not
built and the refusal wording stays. Revisit only for a concrete workflow that the cheaper
alternatives do not serve; each of them (repeated-binder equality in `ShapeHolds`, targets in
`project`, a documented two-step query) needs its own approval.

Card V6-1 built (2026-12-03, §11.12 of `vql-shape-dispatch-design.md`, branch `v6desc`): a closure
can be assembled as session-owned cells outside the program area (`vortex/held_closure.{hpp,cpp}`,
capture then assemble, by value, one `d.vortex.held` epoch box on the root), survives its program's
release and is called by the unchanged `ApplyClosure`. Export refuses a session that holds one;
`ApplyClosure` and `CheckClosureCall` already refuse the mesh. Settle shares it by number, reclaim
declines by name while a root reaches it. No opcode, no `ArenaManifold` link-semantics change, no
lens refusal lifted. Waiting on item 2 (copy-out, settle and reclaim carry a held closure, with a
witness each) and then item 3 (`ApplyLens`, opcode 104).

Card V6-2 built (2026-12-03, §11.13 of `vql-shape-dispatch-design.md`, branch `v6settle`): settle
captures a closure result or binding before the release and assembles it after, so a closure no
longer retains its program (148 cells to 112 on the measured query); reclaim moves a held closure by
capture, collection and assembly, with the witness rebuilt; a stale held closure refuses by name on
`ApplyClosure`, `CheckClosureCall` and capture. Nested closures stay refused by name. No opcode, no
link-semantics change, route (b) and export relocation untouched. Waiting on item 3 (`ApplyLens`,
opcode 104).

Card V6-3 built (2026-12-03, §11.14 of `vql-shape-dispatch-design.md`, branch `applylens`): opcode
104 `APPLY_LENS` applies a held lens at run time; a lens is a held get closure plus a lens record
that reaches the put closure, carried by the unchanged settle and reclaim through the held-closure
image. A lens with captured variables, or made in a def or closure body, is now a run-time value;
lenses the static path handled stay static. V6 (lens closures) is complete. Not built, not approved:
route (b), export of shape or path handles, nested closures.

Card JUMPIND built (2026-12-03, section 12 of `vortex-export-relocation.md`, branch `jumpind`): one
new opcode, `JumpIndirect` (105), jumps to the instruction a reference cell names, so `std:goal`
continuations are references and the VM's Int64 control-target reader is deleted; Call's return
frame is a reference too. vicon entry and return use `Call` and `Return`. Export and held-closure
capture relocate the references. VAgent's `RunCall` and `RunResume` fail targets still read Int64
and wait for the owner. No format change, no link-semantics change, the A-class refusals and route
(b) untouched.

Card C0 built (2026-12-03, section 13.11 of `vortex-export-relocation.md`, branch `c0boxes`):
`exportProgram` now relocates the `d.vql.dim` and `d.vql.nested` Int64 boxes by declaration (one
table in `program_export.cpp` that card C6 deletes) and refuses a stale or late shape and a stale
path anywhere in the arena, by name. A new test showed the gap first: the unfixed export wrote boxes
naming the wrong cells. No opcode, format or link-semantics change; C1, C2, C3 and C5 untouched.
Dynamic view handles' own source and view boxes are not relocated yet and are not in the card.

Card PROMOTEFIX built (2026-12-03, section 14 of `vortex-export-relocation.md`, branch
`promotefix`): `promoteAndAttachToStore`, which the zigzag palette calls, persisted programs whose
operand slots held raw arena numbers and whose operand cells were never minted, so a reloaded
program failed to run. It now shares `exportProgram`'s relocation walk
(`collectProgramRelocations`), so there is one relocation map for both roads; the `JumpIndirect`
refusal is lifted. No opcode, no format change, no link-semantics change, the A-class refusals
untouched. The Int64 wing slots stay for cards C1 and C6.

Card RUNCALLREF built (2026-12-03, section 15 of `vortex-export-relocation.md`, branch
`runcallref`): `RunCall` and `RunResume` take their head, fail target and args rank as cells; a head
chosen at run time is a reference from the existing `CellOfInt`. The opcode table describes them
(`controlTarget` for the fail targets, new `headOperand` and `dimensionOperand`), and export moved
its dimension-operand list into the table and follows a run into its callee. Dynamic-head export is
refused by name; the entry dimension and the Code value stay numbers. No new opcode, no format or
link-semantics change, promote, the A-class refusals and route (b) untouched.

Cards C1 and C6 built (2026-12-03, section 16 of `vortex-export-relocation.md`, branch
`handlerefs`): the four handle opcodes take the handle cell itself through a table field
(`handleOperand`), and the shape, path and nested boxes are `OpHandle` reference cells that reclaim,
copy-out, export and promote carry through the one relocation map; C0's box declaration and
reclaim's hand-written box rewriting are deleted. Format version 4. Not built: the dynamic view
handles' own boxes, which need a run-time reference-minting opcode (a new opcode, awaiting
approval). C2, C3 and C5 untouched.

Card C2 built (2026-12-03, section 17 of `vortex-export-relocation.md`, branch `c2lift`): the four
handle rows (`ApplyPath`, `ShapeHolds`, `ApplyShape`, `ShapeProject`) lose their `exportRefusal`,
and capture of them in a held closure keeps refusing through a new `captureRefusal` table field, so
C5's ground stays refused by name. A computed handle stays refused by name. Tests export and promote
each opcode over a plain, a nested and a path-step shape, reload and run. They found two gaps, both
pinned as refusals by name and not built: an exported shape's epoch witness is stale in a reloaded
arena (C3), and a promoted program's `d.vql.*` dimensions are not on the reloaded core's rank. C3
and C5 untouched.

Card C3 built (2026-12-03, section 18 of `vortex-export-relocation.md`, branch `c2lift`): options 0
and 1 of the owner's ruling. A base cell is fresh by definition and the witness is one arena
facility (`mintWitness`, `refreshWitness`, `witnessHolds`, `freshness`) read by shapes, paths,
dynamic view handles, held closures and the VQL session tables; the per-site epoch comparisons are
deleted, and `epochOfCell` now answers 0 for a base cell as its header said. The four C2 shape and
path round trips are equalities, and a stale handle still refuses by name. Not built: the in-graph
dynamic-view comparison (needs an opcode) and C2's promote gap. No format change. C4 and C5
untouched.

Card C4 built (2026-12-04, section 19 of `vortex-export-relocation.md`, branch `c4roundtrip`): one
table-driven test, `opcode_roundtrip_test.cpp`, gives every one of the 108 rows a minimal program
and runs it live, exported and promoted (each saved, reloaded, run and compared), and refuses
`ApplyLens` by its row's text. It found, and pins by name without fixing: `CellOfInt` and
`EpochOfCell` refuse at export though their rows say exportable; `Find`, `FieldSet`, `Linked` and
`ProjectTopology` read a number (a term's cell, a dimension) that export leaves unrelocated and
answer differently after a reload; and promote refuses the closure trio after a reload ("unknown
record role"), besides the four handle opcodes of section 17. Seven rows are covered only as a
refusal for want of a program. No production code changed. C5 untouched.

Card C5 built (2026-12-04, section 20 of `vortex-export-relocation.md`, branch `c5held`): a held
closure exports. The arena-wide refusal is replaced by a stale-witness refusal (a loaded arena's
cells are base cells and fresh by definition, so nothing is re-minted), and `ApplyLens` loses its
`exportRefusal`, so no row refuses export. The closure trio's promote failure ("unknown record
role") was `ArenaManifold::promote` respooling a typed scalar's text and dropping the record's role;
a labelled scalar now keeps its text and gets its value in a second pass. Capture of the four handle
opcodes stays refused by name (a closure image has no shape image). No format change.

Card "promote dimensions" built (2026-12-04, section 21 of `vortex-export-relocation.md`, branch
`promotedims`): `ArenaManifold::promote` already filed each dimension a written link runs along onto
the destination's `d.dims` rank, and now re-finds one that is already on the rank by name instead of
minting a second cell for it. The four shape and path opcodes and `ApplyLens` run after a promoted
reload as they ran where they were built; their pins in `opcode_roundtrip_test.cpp` and
`handle_export_run_test.cpp` are equalities. No format change.

Card tablefix built (2026-12-04, section 22 of `vortex-export-relocation.md`, branch `tablefix`):
`Linked`'s two dimension operands relocate (the table's `dimensionOperand` became a bounded list),
so its two round-trip pins are equalities. `CellOfInt` and `EpochOfCell` carry their real refusal in
the table (`exportRefusal` plus `computedOperand`: refused for a constant operand only, a computed
one exports), and the hand-written text is gone. vagent `validate` accepts `CellOfInt` over a
computed operand, so a dynamic `run` body validates; a constant stays refused. No format change.

Card slotaccess built (2026-12-04, section 11 of `vortex-operand-references.md`, branch
`slotaccess`; stages 0 and 1 of that plan, approved by the owner the same day). Stage 0 added
`VortexBenchmarkTest.OperandFetchThroughput` and recorded `tools/vql-rank-benchmark`. Stage 1 added
one slot accessor pair (`slotTarget`, `makeSlot`) and `VortexCore::wingSlots`, and routed `wingOf`,
the export wing loop, VAgent's slot readers and writers and five test lines through them; wingOf's
"the slot is itself the operand" guess is now one named function, `slotIsOperand`. Evidence for the
guess: across `xuzz_test`, `zigzag_test` and `gleditor_test` only two hand-wired tests in
`transport_and_or_parallel_test.cpp` reach it, none through a compiler or builder, and the guess is
pinned by a test. The fallback is not dropped (a separate approval). Stage 1 is faster, not neutral:
the old `.value_or(masterOf(slot))` walked the clone rank for every slot (operand fetch 28 to 39 %
quicker, rank benchmark 7 to 8 %, interleaved A/B under load). `Linked`'s row said `exactly(4)`
while a filtered step carries six; it is now `pairsAfter(4)` and vagent `validate` accepts the
filtered form. No format change, no stage 2 work.

On the "28 unaccounted tests" of the last gate (5446 passed of 5485 with 11 failed): they are 28
`GTEST_SKIP`s, not disabled tests (those are 13 more, `DISABLED_*` profile tests, which gtest does
not count as run). All 28 skip for the environment: 12 swarm and mutable-name tests ("no peer to
talk to; run tools/swarm-netns-test.sh"), 9 `PgBackendTest` (`GLEDITOR_PG_TEST_CONNINFO` unset), 4
`PublicationOutboxNetworkTest` and 1 `MeshCheckpointNetworkTest` ("run make test/swarm" or
"test/publication-swarm"), 1 `SqliteBackendTest.ColumnProvenanceWhenAvailable` (sqlite built without
column metadata) and 1 `VortexClosureProfileTest` (set `GLEDITOR_CLOSURE_PROFILE=1`). A tree where
`xudu-dump` is not built skips 10 more `XuduDumpTest`s; the gate had it built.

Card view-handle built (2026-12-04, section 23 of `vortex-export-relocation.md`, branch `viewrefs`):
dynamic view handles' source and view boxes are `OpHandle` reference cells made by the new
`MakeReference` and read by `CellOfReference`, and the view's in-graph freshness check is the arena
rule through `FreshnessOfCell`. `handleParts`, `staleHandleReason`, the Int64 view boxes and the
hand-written view-box rewrites in `reclaim.cpp` and `execution.cpp` are deleted. Ordinals 106 to 108
are appended, so no format change.

Card shape capture built (2026-12-04, section 24 of `vortex-export-relocation.md`, branch
`shapecapture`): a held closure's body may apply `ApplyPath`, `ShapeHolds`, `ApplyShape` and
`ShapeProject`. The image copies the shape or path with the rules, boxes, nested shapes and path
steps it owns, by value (the route (a) ruling), and gives the copy a witness of its own; capture
refuses a stale source by the arena's `freshness()`. The four `captureRefusal` rows are lifted and
no row sets the field now. Nested closures stay refused. No format change.

Card viewdims built (2026-12-08, section 25 of `vortex-export-relocation.md`, branch `viewdims`): a
dimension operand computed by an instruction of the same program is accepted by the shared
relocation map (a constant is still relocated by name), so a dimension step through a dynamic view
exports and promotes; `emitViewStep` compares a computed rule's view by `SameCell` against a
reference to the program's own view cell instead of a constant cell number. No format change.

Card N1 built (2026-12-08, `vortex-nested-closures.md` section 14, branch `n1nested`): a held
closure may hold closures. `HeldClosureNode` is the sixth `HeldNode` alternative, memoised by source
cell with the other kinds, assembled inner first with a witness box of its own; the lens put is a
node of the same image, so the node limit is one total; a cycle is refused by name at capture by an
iterative three-colour pass; capture, assembly and destruction are iterative and a chain of 1,000
nested closures runs on a 128 KiB stack. The limit is the new setting `vql.held_closure.max_nodes`
(`ShapeLimits::heldClosureNodes`). A5 (owner, 2026-12-08, option 3 of section 13.7) scopes the
closure-creation cap to the program: `QueryExecutor::execute` begins a program, and settle and
reclaim assemblies spend nothing. N0's pins on reading B and on the reclaim decline are flipped; the
currying pin is kept. No opcode, dimension or format change, no fixture regenerated. N2 and N3 stay
separate, unapproved cards.

Card vqlcapture built (2026-12-08, section 26 of `vortex-export-relocation.md`, branch
`vqlcapture`): a VQL lambda that names a shape, a path value or a static lens variable binds it in
the body as the handle's own cell instead of capturing it as a stream, so `ApplyPath`, `ShapeHolds`,
`ApplyShape` and `ShapeProject` are emitted in the lambda body with the handle as the operand cell,
and settle, export and promote carry it. A shape literal in the body stays a static expansion. No
core change and no format change.

Card N2 built (2026-12-08, `vortex-nested-closures.md` section 15, branch `n2joint`, owner approval
A2): settle and reclaim capture all their roots into one image through the one memo
(`captureClosures`, `assembleClosures`), so a bound `$f` and the `$g` that captured it stay one
closure across a hold and across reclaim, and the left fold with every intermediate bound is linear
(170 cells per step; 2.2 million cells at 160 steps became 27,284). A root is a node of the image;
each root is refused or held on its own; the node limit is per root, counting only the nodes it
adds. No opcode, dimension or format change, no fixture regenerated. N3 stays a separate card.

Card slotrefs built (2026-12-09, section 12 of `vortex-operand-references.md` and section 28 of
`vortex-export-relocation.md`, branch `slotrefs`; stage 2, approved 2026-12-08): operand slots are
`OpHandle` reference cells, the `slotIsOperand` fallback is deleted, promote callers vouch
`referenceHandles(arena)`, export writes two operations per slot, `Find`, `FieldSet` and
`ProjectTopology` relocate through the table and their C4 pins are equalities. Ops format 5, fixtures
regenerated, operand fetch about 13 % faster. Stage 3 (P16 and `restateRefSlots` for slots) and stage
4 (other integer references) remain.


Card N3 built (2026-12-09, `vortex-nested-closures.md` section 16, branch `n3uses`, owner approval
A3): a closure captured from one an earlier query already held, below the program's mark (settle) or
the reclaim floor, is named in the image (`HeldExternalClosure`) instead of copied, so it stays the
same closure across queries and across reclaim. The new dimension `d.vortex.uses` files, from the
holder's root, a reference cell naming the held closure and a box with the epoch it was taken in;
`heldClosureStaleReason` checks the rank where the holder is applied, exported or captured, and
refuses a released reference by name. A step-by-step fold leaves 172 cells per step, where it left
1,783 at 10 steps and 13,683 at 80. Export and promote needed no change; the dimension is named with
`d.vortex.held`; no opcode or format change, no fixture regenerated.

Card lambdaweave built (2026-12-09, section 27 of `vortex-export-relocation.md`, branch
`lambdaweave`, owner ruling of the same day): a lens write may stand in a VQL lambda body, as a
`{ weave $x/$l%$v }` block or the bare path `$x/$l%$v`. The only change is in the closure syntax
scan, which no longer refuses an effect clause or a creation in a value lambda (a `def` frame still
does). The write goes to the applier's arena and mints no operation; held, exported and promoted
closures carry it, and a shared captured lens stays one closure. No VM, arena, opcode or format
change, no fixture regenerated.
