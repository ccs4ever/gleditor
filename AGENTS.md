# gleditor

A GPU-rendered text editor library (`libgleditor`) and programs built on it. C++23, GNU Make +
pkg-config (**no CMake**); OpenGL, OpenGL ES, and Vulkan from one pipeline. See
[README.md](README.md), [docs/rendering.md](docs/rendering.md), [docs/xanadu.md](docs/xanadu.md),
and [docs/testing.md](docs/testing.md).

| program                   | what it is                                                                                       |
| ------------------------- | ------------------------------------------------------------------------------------------------ |
| `apps/gleditor`           | plain text editor; shares no Xanadu/ZigZag/Xuzz code and keeps its own TSV config                |
| `apps/xuzz`               | sovereign unified Xanadu + ZigZag app (`build/xudu`, `build/zigzag` symlinks)                    |
| `apps/vortex` / `vortexc` | runner of a script of any Vortex language, and compiler of modules of any of them                |
| `apps/vquery` / `vqueryc` | VQL query REPL/runner over stores, and standalone VQL-to-Vortex compiler                         |
| `apps/vpl` / `vplc`       | VPL array-language REPL/runner (APL/J syntax, lattice grids), and compiler                       |
| `apps/vprolog`            | Prolog REPL over the Vortex/Vlog logic runtime                                                   |
| `apps/vlace` / `vlacec`   | purely functional ML/Haskell-shaped language over Vortex (`ArenaManifold`) and compiler          |
| `apps/vicon` / `viconc`   | Icon-shaped goal-directed language over Vlog choice points and compiler                          |
| `build/vagent`            | vagent typed agent-language checker and single-node runner ([guide](docs/vagent-user-guide.md))  |
| `build/store-dump`        | (`build/xudu-dump` symlink) reads a store or `ops.nodes` without the loader; format diffing tool |
| `build/xudu-swarm-peer`   | peer driven by the network-namespace swarm tests                                                 |

## Core architectural boundaries

- **`src/`, `include/gleditor/`, `apps/gleditor`:** `libgleditor` is generic only (zero
  Xanadu/ZigZag references; never include `apps/`). `apps/gleditor` uses `libgleditor` only.
- **Where xanalogical code goes:** `apps/common/xanadu/` is device-free and must never include
  `apps/xuzz/`, `apps/common/ui/`, or device-requiring `<gleditor/*>` headers (device-free headers
  like `<gleditor/cpp26*.hpp>`, `<gleditor/spatial.hpp>`, `<gleditor/draw_budget.hpp>` allowed). UI
  lives in `apps/common/ui/` (`xanadoc/`, `slice/`); program wiring in `apps/xuzz/`. Never create
  `apps/xudu/` or `apps/zigzag/`.
- **Promotion & tests:** move reusable code down to `apps/common/xanadu/` or `libgleditor`. Tests
  sit with their code once (`tests/lib/`, `tests/xuzz/`, `tests/zigzag/`, `tests/fuzz/`).

## Universal invariants

- **Headless execution:** never open a window or touch a display/GPU/audio device unless visual
  confirmation is explicitly requested. `make` exports `SDL_VIDEODRIVER=offscreen`,
  `SDL_AUDIODRIVER=dummy`, `LIBGL_ALWAYS_SOFTWARE=1`, and `XDG_*` under `build/xdg/`; set those (or
  `xvfb-run` / `--headless`) when invoking binaries directly.
- **Test environment guards:** `gleditor_test`, `xuzz_test` and `zigzag_test` refuse to start unless
  `XDG_DATA_HOME`, `XDG_CONFIG_HOME` and `XDG_CACHE_HOME` are all set outside the real home; tests
  take scratch paths from `tests/support/scratch_dir.hpp`, never `/tmp`. The
  [`build-and-test`](.claude/skills/build-and-test/SKILL.md) skill has the details.
- **Submodules:** run `git submodule update --init --recursive` in fresh clones/worktrees or before
  debugging missing `thirdparty/` headers; never hand-edit under `thirdparty/`.
- **Sovereign keymap, config & Vortex:** all `xuzz` (`xudu`/`zigzag`) key bindings live in
  `system://keymap` using Vortex actions (`apps/gleditor` exempt); runtime tunables belong in
  `system://*` stores/slices (no naked magic numbers). In `xuzz` and the engine, new C++ must
  justify why it isn't Vortex (drivers, rendering, allocators, raw OS events), and new Vortex stdlib
  code must reuse existing stdlib functions.
- **No backwards-compatibility shims:** not in production — bump on-disk versions and delete old
  readers while keeping structural invariants (64B `CompactOpNode`, 64 KiB Merkle pieces,
  append-only permascroll).
- **License:** GPL-3.0 (`LICENSE`). `-only` vs `-or-later` is unconfirmed; do not resolve in headers
  or packaging metadata.

## When to load which skill

| Task area                                                                                         | Skill                                                                    |
| ------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------ |
| Submodules, Makefile targets/flags, headless tests, fixtures                                      | [`build-and-test`](.claude/skills/build-and-test/SKILL.md)               |
| C++23/26, GLSL, Markdown/YAML/Shell/Nix style, logging, formatters, linters, CI gates             | [`code-style-and-lint`](.claude/skills/code-style-and-lint/SKILL.md)     |
| Engine types, `Store`/`Manifold`, language runtimes, `system://*`, on-disk formats, `design/` map | [`xanadu-engine`](.claude/skills/xanadu-engine/SKILL.md)                 |
| `libgleditor` text shaping, glyph atlas, GL/GLES/Vulkan, AccessKit a11y, Layoutfilade, hot loops  | [`rendering-and-text`](.claude/skills/rendering-and-text/SKILL.md)       |
| Xuzz pages, slice views, links/navigation, visual UX & a11y                                       | [`xuzz-ui-design`](.claude/skills/xuzz-ui-design/SKILL.md)               |
| End-to-end UX journey audits (`xuzz`, `vquery`, `vpl`, `vprolog`)                                 | [`ux-validation`](.claude/skills/ux-validation/SKILL.md)                 |
| libtorrent, BEP 10/46, Merkle identity ledger, transcopyright                                     | [`bittorrent-expert`](.claude/skills/bittorrent-expert/SKILL.md)         |
| Layer promotion, config audits, perf profiling, magic numbers                                     | [`system-architect`](.claude/skills/system-architect/SKILL.md)           |
| Nelsonian ideals vs. systems realism dialectic on new designs                                     | [`xanadu-deep-reasoning`](.claude/skills/xanadu-deep-reasoning/SKILL.md) |

## Writing `.vagent` stdlib modules

- `.vagent` is goal-directed and has no `Bool`, `true`, `false`, `and`, `or` or `Opt`. An expression
  succeeds with a value or fails; a comparison succeeds with its right operand. Write tests as
  goals: `value > 5 | value`, not `if value > 5 then return 5`; `x == ("a" | "b")` for membership;
  `not e` for negation; `str_to_int(s) | 0` for a default. A def that answers a question succeeds or
  fails instead of returning a flag or a sentinel such as `-1` or `""`.
- A place that may be empty is declared `var x: T := none`; reading it while empty fails, so
  `x | fallback` reads it with a default. A map read that misses fails. There is no `??`, postfix
  `?` or `!`, `?.` or `Some` pattern.
- A meta verb with no answer fails its step; write meta verbs as plain statements, not under `|` or
  `not` in a `let` or guard, where lowering refuses them. An argument that reads an empty place fails
  its step too: pass `none` where nothing is meant.
- `VAgentInlangParityTest.*` runs the same sources through the C++ compiler and through
  `stdlib/checker.vagent` and `stdlib/expr_emitter.vagent`. The stages are built into the programs
  (`tools/vagent-stages.sh`, `stageSource`), so an edit to one rebuilds `inlang_stage.o`, and
  `SelfCompiler` is how a program compiles with them. They are defs that take and return values, and
  they compile themselves: `VAgentInlangProgramTest.TheEmitterItCompiledCompilesItToTheSameCode` fails
  when an edit uses something they cannot compile.
- `stdlib/program.vagent` makes a module's declarations as `lowerProgram` does, variables, handlers,
  goals, plans and answers among them; the `VagentDeclsBothCompilersTest` cases compare the two.
  `declare_program` also lists every body of code that is no def, each with a `place` that says what
  it is, and `compileInlangProgram` runs the other stages over that list. `compileInlangModule` runs
  all the stages and gives the same `LoweredImage`.
- `stdlib/expand.vagent` puts spliced code, statically known `run`s and templates in place before the
  checker sees the program, and only runs for a program with a code literal or a splice. It copies
  trees and never changes one that it copies from. `VAgentInlangCodeTest` holds it to C++, but where
  C++ lets spliced code see a name of the place it lands in.
- `stdlib/steps.vagent` cuts a body that acts (emits, spawns, adopts, believes, asks, awaits, …) into
  the steps that the executor takes, and makes the terms of beliefs; it only runs for a program with
  one of those. `VagentAgentsBothCompilersTest` runs the turns of an agent from each compiler and
  compares what it keeps, believes and sends.
- The emitter leaves what only the host can finish as notes on the rank of its context: the frames
  of lazy values and functions (`late_code.cpp`, for both compilers) and the calls of other modules
  (`inlang_imports.cpp`). `VagentImportTest` and `VagentImportSamplesTest` hold those calls to C++,
  and `PolyglotAgentTest` runs every agent of its modules through each compiler.
- `x != ("a" | "b")` is always true, since either side may hold: write `not x == ("a" | "b")`. The
  argument `a | b` of a call that fails is tried again with `b`: give it a name first.
- An alternative that fails takes back what it wrote: in a stage, end a def that writes along a chain
  with `if sib(n) then …`, never with a call that fails at the end and `| ()` around it.
- `lexer`, `exprparse`, `expand`, `checker`, `expr_emitter`, `program` and `steps` are written in the
  bootstrap subset (`subset.hpp`), so that a small C++ compiler can build them.
  `vagent check --subset FILE` and `VagentSubsetSourceTest` refuse anything else in them.
- A def call is about 20 VM steps, and `lexer`, `exprparse` and `checker` run for every token or
  node. Say short things in place there, and search a chain of cells with `zz.find`, not with a def
  that calls itself.
- `VAgentSelfCompileTest` (minutes long) has those seven compile themselves twice over and compares
  the module ids. After an edit to one of them, run it last.
- A def runs inside one fragment with a 100,000-cycle budget, and recursion costs cycles per call
  site. A stage over a whole module therefore runs through a `StagedDriver` host loop: `lexAll` calls
  the lexer token by token, and `programCells` calls `parse_piece` of `exprparse` for one declaration
  after another. The loops invoke inside an arena mark, so their defs must be pure (no agent `var`
  writes).
- `ProgramCellsReadsEveryKindOfDeclaration` and `StagedDriverProgramCellsMatchesCppAcrossCompilerModules`
  hold `parse_piece` to `parseProgramToR1`, and `LexerReadsWhatTheCppLexerReads` holds the lexer to
  `lexer.cpp`: the same trees and tokens, places and messages. Extend them when a stage diverges
  rather than special-casing the `.vagent`.
- A tree node's place is the text `line:column` along `+d.at` (`setPlace` and `placeOf` in
  `r1_ast.hpp`). `exprparse.vagent` writes the number of a token there, which the host turns into the
  place. It reads the tokens as cells along `+d.step`: the kind, the text along `+d.name`, the number
  along `+d.at`. A stage that refuses something gives the node's place with the reason.
- `StagedDriver::addModule` refuses a module with a def that has no lowering. Such a def used to
  answer nothing, without an error.
- A stage whose product is a cell tree (`exprparse.vagent`) returns `(Int, Cell)` from scalar defs
  and the host reads it before it releases the arena mark. A def with a top-level `let x :=
  zz.*(...)` is spine-bodied and `invoke` refuses it: put cell writes in a helper behind an `if`.
  Read cell text through a helper def and a `let`, not inline in a condition.
