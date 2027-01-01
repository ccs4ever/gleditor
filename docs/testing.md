# Tests and diagnostics

[Project overview](../README.md) · [Build setup](../README.md#quick-start) ·
[Contributor runbook](../AGENTS.md)

Commands and source paths below are relative to the repository or worktree root.

## Headless execution

`make` exports offscreen SDL video, dummy audio, software GL, and XDG data/config/cache directories
under `build/xdg/`. This keeps tests headless and keeps their primedia, system xanadocs, and cache
out of your personal directories. For a binary run outside Make, set these explicitly:

```sh
SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy LIBGL_ALWAYS_SOFTWARE=1 \
  XDG_DATA_HOME="$PWD/build/xdg/data" XDG_CONFIG_HOME="$PWD/build/xdg/config" \
  XDG_CACHE_HOME="$PWD/build/xdg/cache" ./build/xuzz_test
```

## Test commands

```sh
make -j$(nproc) test                 # three gtest binaries, then rootless swarm tests
make test TEST_FILTER='MediaTest.*'  # focused gtest filter
make test/e2e-orchestration          # whole-program xuzz orchestration
make -j$(nproc) test/publication-local # three local UI publications with disposable signing keys
make -j$(nproc) test/publication-swarm # outbox acknowledgement/restart on separate network stacks
make -j$(nproc) format-check lint    # formatting and text lint gates
make -j$(nproc) shaders              # shader validation
make profile                         # library test coverage
```

`gleditor_test` links the real shared library; `xuzz_test` exercises the engine without a graphics
device; `zigzag_test` covers the slice model and transclusion engine. The swarm step uses rootless
network namespaces and needs the `veth` kernel module. If it ends with
`Error: Unknown device type.`, inspect the three gtest summaries before diagnosing the failure. Run
`xvfb-run -s "-screen 0 1024x768x24" ./tools/compare-backends.sh` for the backend image and picking
comparison.

## The VAgent fuzzer

`vagent-fuzz` looks for VAgent programs that do something other than the design says without saying
so, such as code that the compiler leaves out:

```sh
make -j$(nproc) vagent-fuzz
./build/vagent-fuzz --seconds 300 --jobs $(nproc)  # new programs, each run and checked
./build/vagent-fuzz --seed 5000 --count 2000       # the programs of 2000 seeds
./build/vagent-fuzz --show 87                      # one seed's program, and what comes of it
./build/vagent-fuzz agent.vagent                   # words of a file that make no difference
```

Each seed is one valid program that uses a few of the language's features. The fuzzer runs it as
`vagent run` does and compares the agent's fields and events with a model of
[the design](../design/vagent-agent-language.md) that shares no code with the compiler. A program
that the compiler refuses with a reason is not a fault. It makes the first program of each kind of
fault as small as it can and prints it. Given a file, it compiles the file again with one word
changed at a time, and lists the words for which the module stays the same: nothing after the
checker reads them. A type that only the checker needs is listed too, and is no fault.

`xuzz_test` runs 16 of its programs and `tests/fuzz/vagent_language_found.cpp`, which has the
smallest program for each fault found so far (`VagentLanguage*`). Add one there with the change that
mends a fault. A new construct needs a case in the generator, the writer and the model.

## The language fuzzers

`language-fuzz` looks for programs in VQL, Vicon, Vprolog, VLACE and VPL that do something other
than the language's design says:

```sh
make -j$(nproc) language-fuzz
./build/language-fuzz vql --seconds 300 --jobs $(nproc)        # new programs, each run and checked
./build/language-fuzz vlace --route mesh --count 2000          # the same as jobs of the mesh
./build/language-fuzz vicon --past-known --seconds 300         # past the faults that are known
./build/language-fuzz vpl --spoil --seconds 60                 # broken sources, against the parser
./build/language-fuzz vprolog --show 87                        # one seed's program, and what it does
./build/language-fuzz vicon --found                            # each known fault, and what is missing
```

Each seed is one valid program that uses a few of the language's features. The fuzzer runs it the
way the command line does, or with `--route mesh` as a mesh job, and compares the answer with a
model of the design that shares no code with the compiler. A program that the compiler refuses with
a reason is counted and is not a fault. Of each kind of fault it makes the first program as small as
it can and prints it. A program that crashes or never ends takes only its own process with it.

`tests/fuzz/languages/found.cpp` has the smallest program for each fault found so far, and one for
each thing that a design describes and its language lacks. `xuzz_test` runs the faults and 12
programs of each language (`LanguageFoundFault`, `LanguageProgram`). An open fault is held to being
wrong: the change that mends it sets `open` to false there, and takes the fault off the language's
`copied` or `aside` list. A new construct needs a case in the language's generator, writer and
model.

## Binary fixtures

Binary sample stores live under `tests/samples/xudu/` and `tests/samples/xuzz/`. When an operation
layout or format changes, regenerate them in the same commit:

```sh
make -j$(nproc) xuzz
./tools/create-sample-xanadocs.sh
./tools/create-floating-image-sample.sh
```

The second script restores the floating-image sample deleted by the first. Its permascroll is part
of the fixture. `./build/store-dump --section=ops STORE` is the semantic diff to use across format
changes; `--section=header` shows the format version.

## Quality gates and logging

`make format-check`, `make lint`, `make analyze`, and `make check` are the broader quality gates. If
a lint tool is missing, install it locally when possible and rerun the gate; a skipped tool is not a
pass. [AGENTS.md](../AGENTS.md) has formatter and linter setup details. Logging uses named spdlog
categories; `SPDLOG_LEVEL='warn,text.layout=debug,xuzz.links=trace'` enables selected diagnostics on
stderr.

## API documentation generation

Install Doxygen and Python 3, then build the reference from the repository root:

```sh
make -j$(nproc) doc
```

For a local Doxygen executable, pass `DOXYGEN=/path/to/doxygen` to that same Make command. The
configuration was validated with Doxygen 1.18.0. Documentation-only targets need no native project
development packages or compiled application. Graphviz `dot` adds diagrams when present; Make
explicitly disables those optional diagrams when it is absent, without reducing symbol extraction.

Output includes `docs/html/index.html`, `docs/xml/index.xml`, `docs/gleditor.tag`, and
`docs/doxygen-warnings.log`. LaTeX sources and man output are also generated; this target does not
compile a PDF. Complete LaTeX image output can additionally require TeX utilities such as
`epstopdf`; inspect the warning log before using that output. Generated output remains ignored by
Git alongside the authored Markdown files.

The target fails if Doxygen is missing or generation fails. It then runs
`tools/check-doxygen-coverage.py`, which compares XML against authored C/C++ headers and sources,
Python, the configuration-header template and GLSL under `include/`, `src/`, `apps/`, `tools/`,
`tests/` and `assets/shaders/`. Representative public, private, anonymous-namespace, header-only,
macro and shader symbols are checked too. The machine-readable result is `docs/coverage.json`;
`make -j$(nproc) doc-check` is an alias for the same rebuild-and-check gate.

The default reference includes undocumented, private, static and anonymous-namespace symbols. This
maximizes browsing coverage; `EXTRACT_ALL` disables undocumented-member warnings, so it is not a
prose-quality measurement. Other parser/documentation warnings remain in the warning log. Optional
rendering and codec features are enabled for documentation extraction independently of installed
native packages. SDL3 is the selected interface; mutually exclusive SDL2/platform and
native/fallback variants still require separate configurations. GLSL uses a C++ parser
approximation. The [live coverage audit](../design/projects/doxygen-coverage-audit.md) records the
measured results, negative checks and remaining limits; file coverage does not prove an exhaustive
compiler AST.

## Profile guided release pipeline

The default build remains the ordinary `-O3 -g` control. Use these serial Make stages to produce a
profile guided release; each stage may build in parallel internally, but the pipeline holds one lock
for a single shared `build/` tree:

```sh
make -j$(nproc) perf-pgo-generate
make -j$(nproc) perf-pgo-train
make -j$(nproc) perf-pgo-merge
make -j$(nproc) perf-release
```

The default Clang path probes ThinLTO with LLD and LLVM instrumentation profiling before building.
Training runs the `train` split from `tests/performance/workloads.json` headlessly and retains raw
profiles under `build/performance/raw/`. Merge writes a profile and provenance manifest atomically;
release refuses a missing, modified, stale-source, stale-compiler, or changed-feature profile
instead of falling back to an ordinary build. Stage state and final binary digests are under
`build/performance/`. A stale lock or an interrupted stage must be inspected before removing its
lock file and restarting. GCC uses its own full LTO and GCC PGO profile directory as a portability
alternative; it is not ThinLTO. The existing `make profile` coverage workflow remains separate and
continues to use coverage mapping.

The PGO pipeline merges raw LLVM profiles without `-sparse`. LLVM documents that `-sparse` removes
function records with zero execution count and may inhibit PGO optimization; keeping those records
lets the compiler distinguish cold functions from missing profile data. See the
[LLVM merge documentation](https://llvm.org/docs/CommandGuide/llvm-profdata.html).

The training split runs every executable entry point in the release target set (`all`, the shader
assembler, the swarm peer used by `make test`, and the performance probes) at least once. App help
and headless-startup records are labeled entrypoint coverage only; they are not representative
workload evidence. This keeps same-named `main` functions from different executables available by
their respective CFG hashes in the merged profile. Profile-use builds keep
`-Wprofile-instr-out-of-date` fatal. Clang's `-Wprofile-instr-unprofiled` remains visible as a
warning for wholly cold translation units. The profile-use build log and release artifact report
list those translation units; a warning does not count as workload coverage.

For isolated flag inspection, `PERF_MODE=control`, `thinlto`, `pgo-generate`,
`thinlto-pgo-generate`, `pgo-use`, and `thinlto-pgo-use` select the build modes. Profile-use modes
require `PERF_PROFILE`. These share `build/` and update its normal `.buildflags` identity, so build
variants must not be built concurrently. `make perf-release` is the supported profile-use entry
point because it verifies provenance before invoking Make.

To run the test suite against the already-built profile-use release, pass the matching mode and
merged profile to Make explicitly; a bare `make test` selects the ordinary control mode and would
rebuild the shared outputs:

```sh
make -j$(nproc) test PERF_MODE=thinlto-pgo-use \
  PERF_PROFILE=build/performance/release.profdata
```

The provenance and refusal checks can be run without building the project:

```sh
python3 -m unittest tests/performance/test_release_profile.py
```
