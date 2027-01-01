# gleditor

A GPU-rendered text editor library, a plain editor, and `xuzz` — one application for Xanadu
documents and ZigZag spaces — with query and language tools over their shared store. The project
uses C++23, GNU Make, and pkg-config; there is no CMake build.

[![C/C++ CI][ci-badge]][ci-workflow] [![Ubuntu][ubuntu-badge]][ubuntu-workflow]

The project is under active development. The [design notes](design/) explain architectural
decisions; [AGENTS.md](AGENTS.md) is the contributor runbook.

## Table of contents

- [Programs](#programs)
- [Quick start](#quick-start)
- [Library and rendering](#library-and-rendering) ([docs/rendering.md](docs/rendering.md))
- [Xanadu store and application](#xanadu-store-and-application) ([docs/xanadu.md](docs/xanadu.md))
- [ZigZag and Xuzz presentation](#zigzag-and-xuzz-presentation)
- [Accessibility and SDL](#accessibility-and-sdl)
- [Tests and diagnostics](#tests-and-diagnostics) ([docs/testing.md](docs/testing.md))
- [Installing and project layout](#installing-and-project-layout)
- [vagent user guide](docs/vagent-user-guide.md)
- [License](#license)

## Programs

| Program                         | Purpose                                                                        |
| ------------------------------- | ------------------------------------------------------------------------------ |
| `build/gleditor`                | Plain file editor built on `libgleditor`; it has no Xanadu dependency.         |
| `build/xuzz`                    | Xanadoc editing (transclusion, links, publishing, hypertime) and ZigZag cells. |
| `build/vortex`                  | Runs a script of any of the six Vortex languages, with the modules it imports. |
| `build/vortexc`                 | Builds and saves modules of any of the six Vortex languages.                   |
| `build/vquery`, `build/vqueryc` | VQL query runner/REPL and standalone compiler.                                 |
| `build/vpl`, `build/vplc`       | VPL array-language runner/REPL and compiler.                                   |
| `build/vprolog`                 | Prolog REPL over the Vortex/Vlog logic runtime.                                |
| `build/vagent`                  | vagent agent-language checker, runner, cluster node, packager, and TUI.        |
| `build/vagent-fuzz`             | Looks for VAgent programs that do something other than the design says.        |
| `build/store-dump`              | Inspect a store or `ops.nodes` directly, including one the loader refuses.     |
| `build/xudu-swarm-peer`         | Peer used by the network-namespace swarm tests.                                |

`xudu` and `zigzag` are retired as separate applications; `xuzz` is the one program for both.
`build/xudu` and `build/zigzag` are compatibility symlinks to it, and the name it is started under
only picks the opening view (`--view xanadoc`, `--view zigzag`; the default is `unified`). The
[unified traversal vision](design/xuzz-unified-link-traversal-vision.md) and
[interaction prototypes](design/ui/prototypes/README.md) describe proposed link selection, exact
endpoint entry, activity walks, and the Flap. Those complete interactions are **not yet
implemented**.

## Quick start

Clone with submodules, then build with the repository's parallel Make invocation:

```sh
git clone --recurse-submodules https://github.com/ccs4ever/gleditor.git
cd gleditor
make -j$(nproc)
```

In an existing checkout or a new worktree, run `git submodule update --init --recursive` before
investigating missing headers under `thirdparty/`. Those directories are git submodules; edit the
pointer rather than their contents.

The build needs a C++23 compiler, Make, pkg-config, FreeType, HarfBuzz, libunibreak, FriBidi,
Fontconfig, GLM, spdlog, SDL2 or SDL3, libtorrent-rasterbar, OpenSSL, LMDB, SQLite, libcurl, and the
OpenGL headers. GoogleTest and GoogleMock are needed for tests. Vulkan and `glslangValidator` are
used when available; AccessKit is optional unless explicitly required. Mail evidence (IMAP capture,
MIME parsing, draft serialization) wants LibEtPan and GMime 3 and probes for them at configure time;
without them those adapters compile refusing stubs and the rest of the tree builds normally.
`GLEDITOR_MAIL=1` makes them required, `GLEDITOR_MAIL=0` skips the probes entirely. `gnupg` is
needed at run time for signed publication. For Ubuntu, the
[CI build job's apt package list](.github/workflows/ubuntu.yml#L110) is a tested Linux dependency
set for 26.04 (24.04 lacks what the Xanadu apps need); other distributions use their equivalent
library and tool packages. Native external-source adapters require libcurl with asynchronous DNS
support; an unsupported resolver is refused explicitly.

```sh
make -j$(nproc) lib       # shared library
make -j$(nproc) gleditor  # plain editor
make -j$(nproc) xuzz      # xanadocs and ZigZag; `xudu` and `zigzag` make its symlinks
make -j$(nproc) vortex vortexc vquery vqueryc vpl vplc vprolog
make -j$(nproc) shaders   # GLSL validation and SPIR-V when Vulkan is enabled
```

The default target also builds the four test binaries and `build/compile_commands.json`. The
Makefile chooses `clang++` by default and probes the supported language-standard flag. Set `CXX=g++`
to use GCC. Useful switches are `GLEDITOR_SDL=2|3`, `GLEDITOR_DISABLE_VULKAN=1`,
`GLEDITOR_ENABLE_A11Y=1|0`, and `DEBUG=1`. Changing backend or debug flags rebuilds affected
objects; `ccache` is used automatically when installed. The Makefile lists all targets and switches.

Open an existing text file with `./build/gleditor file.txt`, or start Xuzz with `./build/xuzz`. With
no store argument, Xuzz opens the default store in the user's data directory (normally
`$XDG_DATA_HOME/xuzz/xanadocs/default`); edits are saved there on normal exit and reopened from that
path. A positional store path can select or create another store. `xuzz --view zigzag` opens on the
cell view and `--view xanadoc` on the pages. `xuzz --xanadoc STORE` projects a xanadoc store into
the cell view. For batch and diagnostic options hidden from everyday help, run
`./build/xuzz --help-all`; `--headless` (also `--batch`) runs batch commands without the GUI.
`--raster` prints text from a slice/store; add `--lens PATH` to print a filesystem projection, for
example `./build/xuzz --lens docs --raster`. The query and language tools also offer `--help` and
headless execution.

`vortex` runs a script of any of the six Vortex languages, told by its extension (`.vql`, `.vpl`,
`.vlace`, `.icn` or `.vicon`, `.pl` or `.vlog`, `.vagent`) or by `--language`, and a script can call
code written in any of them:

```sh
printf 'def pure inc($a: Int): Int := $a + 1;' > geo.vql
printf 'import "lib:geo" (inc)\ninc(41)\n' > ask.icn
./build/vortex ask.icn
```

The module `lib:geo` is the file `geo` with a language's extension. It is looked for in the folder
of the file that imports it, then in each `--library DIR` in order, then in each folder of the
environment variable `VORTEX_PATH`, which is written as `PATH` is. The first folder that has it
wins, and modules are built as they are needed, with the ones they import. Importing a module runs
nothing: it gives the definitions of the file, which are its `def`s, procedures, clauses, functions,
or every name a VPL file sets. `vquery`, `vpl`, `vprolog`, `vlace`, `vicon`, `vagent` and the
compilers find modules in the same way.

`vortexc geo.vql` builds a module and says what is wrong with it and which file each module it
imports came from; `vortexc -o DIR geo.vql` also saves it, and `--library DIR` then finds it where
its source is not at hand. A source file found anywhere on the way is taken before a saved module,
so a saved one is never older than the source in use. Saving a module again when it has not changed
writes nothing. A Prolog script proves `main`, or the goal that `--goal` gives.

An import may rename what it takes and say its types, `import "lib:geo" (inc as next "Int -> Int")`,
and every language can pass a function to one that calls it. The
[module design](design/vortex-module-abi-extensions.md) (§9.3) says what crosses and how.

The [vagent user guide](docs/vagent-user-guide.md) introduces its typed agent language and explains
which commands are implemented. Build, check, and run a program with:

```sh
make -j$(nproc) vagent vagent_frontend_test
make -j$(nproc) test/vagent-frontend
./build/vagent check tests/samples/vagent/mini_01.vagent
./build/vagent check-runtime tests/samples/vagent/mini_01.vagent
./build/vagent run tests/samples/vagent/mini_01.vagent \
  --send 'Add{amount: 3}' --send 'Add{amount: 2}'
./build/vagent run --engine=lineage tests/samples/vagent/mini_01.vagent \
  --send 'Add{amount: 3}' --send 'Add{amount: 2}'
```

`vagent check` runs the staged frontend pipeline (`parse → resolve → expand → check`), including
metaprogramming constructs (`cells"..."`, `code"..."`, `splice`, `static`), while
`vagent check-runtime` validates the runtime compiler dialect (and `--upgrade` schema
compatibility). `vagent run` defaults to `--engine=runtime` — compiling an agent, `.vnprog`, or
`.vnpkg` onto a local actor mesh (`--agent`, `--arg`, `--send`, `--advance`) — and accepts
`--engine=lineage` to seed a fresh local lineage and drive the single-node `MeshActorRuntime` +
`VagentAdapter` metaprogramming runner until quiescence, which is the default for an agent that
imports a module and with `--library` or `--grant`. Additional subcommands cover concurrent cluster
nodes (`vagent node`), multi-target packaging (`vagent package` and `vagent package inspect`),
sandboxed native modules and authority ledgers (`vagent native seal|approve|withdraw`), and the
interactive terminal dashboard (`vagent tui`). Dedicated vagent test targets include
`test/vagent-frontend`, `test/vagent-actor`, `test/vagent-fragment`, `test/vagent-mutation`,
`test/vagent-lineage`, and `test/vagent-genesis`. The runtime runner uses built-in `vagent.*`
settings; the lineage runner also accepts the shared `--settings`, `--no-settings`, and repeatable
`--limit KEY=VALUE` options. See the [implementation progress](design/vagent-implementation.md) for
integration boundaries and open work.

## Library and rendering

`libgleditor` provides text layout, pagination, glyph caching, rendering, input and accessibility.
The plain editor uses it without any Xanadu dependency.

The [rendering reference](docs/rendering.md) covers the shared OpenGL/GLES/Vulkan pipeline, text
fitting, clipping and picking, extension interfaces, C++26 compatibility, and backend verification.
Its [first-file steps](docs/rendering.md#first-saved-file) show how to create, save and reopen a
plain text file.

## Xanadu store and application

Xuzz presents documents and ZigZag cells over the shared engine in `apps/common/xanadu/`. Each
author has one append-only permascroll; a store holds edit decisions and contains no primedia, so a
bare store directory is not portable alone.

The [Xanadu and Xuzz reference](docs/xanadu.md) describes the store formats, hypertime, transclusion
and link identities, publishing and reader layers, system configuration, and language runtimes. See
its [disposable-store and backup steps](docs/xanadu.md#create-and-back-up-a-disposable-store) to
seed, reopen, and back up a scratch store with its permascroll.

VQL compiles supported queries into Vortex graphs and executes them on the VM. Unsupported forms
fail explicitly. The [VM restoration plan](design/projects/vm-restoration-coordinator-plan.md)
tracks the remaining language work; the [VQL conformance matrix](design/vql-conformance.md) links
the executable corpus and historical engine comparisons. The
[VQL performance spike](design/vql-performance-spike.md), built with
`make -j$(nproc) vql-spike vql-spike-abi`, measures real traversal/allocation costs and records ABI
evidence separately from proposed runtime layouts.

The [private evidence case guide](design/vql-evidence-case.md) covers read-only SQLite and REST
capture, retained field and span annotations, offline reopen, refresh comparison and selected local
export. Open the Xuzz panel with Ctrl+Alt+Shift+E or use `:evidence help` in the `vquery` REPL.

## ZigZag and Xuzz presentation

Xuzz combines page and cell presentations, shared-span beams, animated neighborhood views and GPU
picking. The current bridge is a foundation for the proposed unified navigation journey; the
prototype gallery is not a set of running-UI screenshots.

See [ZigZag and Xuzz presentation](docs/xanadu.md#zigzag-and-xuzz-presentation) for view behavior,
projection commands and UI sizing.

## Accessibility and SDL

The library maintains an accessibility tree alongside GPU rendering and uses a shared focus manager
for keyboard navigation, modal input and accessibility actions. SDL2 and SDL3 share one
compatibility layer.

See [accessibility and SDL](docs/rendering.md#accessibility-and-sdl) for platform bindings, input
methods and headless UI automation.

## Tests and diagnostics

```sh
make -j$(nproc) test
make -j$(nproc) format-check lint
```

Make runs tests headlessly with isolated XDG state. The [testing reference](docs/testing.md) covers
that environment for direct binary runs, focused and network tests, fixture regeneration, backend
comparisons, quality gates and logging. [AGENTS.md](AGENTS.md) is the contributor runbook.

## Installing and project layout

`make install DESTDIR=/tmp/stage prefix=/usr` installs the library, headers, `gleditor`, `xuzz`
(with `xudu` and `zigzag` symlinks), assets, desktop integration, and man pages. It installs the
C++26 fallback headers selected by the library build so external users see the same type layout. The
other programs build in-tree; the install target names only `gleditor` and `xuzz`. `make dist`
produces a source tarball with submodules included. Packaging definitions live under `packaging/`
for Arch, Debian, Fedora, macOS, Windows, Nix, Android, and WebAssembly; see each target's own files
for its build scope.

| Path                                                        | Contents                                                                 |
| ----------------------------------------------------------- | ------------------------------------------------------------------------ |
| `src/`, `include/gleditor/`                                 | Public library implementation and headers.                               |
| `apps/common/xanadu/`                                       | Shared Xanadu store, identity, enfilades, ZigZag manifold, and runtimes. |
| `apps/gleditor/`, `apps/xuzz/`                              | The plain editor and the Xanadu/ZigZag application.                      |
| `apps/common/ui/`                                           | Xanadoc and cell presentation components linked into `xuzz`.             |
| `apps/vquery*`, `apps/vpl*`, `apps/vprolog/`                | Language and query front ends.                                           |
| `tests/lib/`, `tests/xuzz/`, `tests/zigzag/`, `tests/fuzz/` | GoogleTest suites and libFuzzer targets.                                 |
| `assets/shaders/`, `tools/`                                 | Shader sources and build, fixture, and diagnostic tools.                 |
| `design/`                                                   | Architecture, decisions, workflows, and interface prototypes.            |
| `thirdparty/`                                               | Git submodules; do not edit their contents in place.                     |

The [store/slice convergence](design/store-slice-convergence.md) is the central model for cell
identity and hypertime. The [bridge design](design/xudu-zigzag-unified-hypermedia-bridge.md) covers
xanadoc/ZigZag composition. The [C++26 compatibility note](design/cpp26-compatibility.md) explains
native-versus-fallback selection. See the
[API documentation reference](docs/testing.md#api-documentation-generation) for the Doxygen build,
generated indexes, enforced source-coverage check and parser limits.

## License

The repository includes the GNU General Public License version 3; see [LICENSE](LICENSE).

[ci-badge]: https://github.com/ccs4ever/gleditor/actions/workflows/c-cpp.yml/badge.svg
[ci-workflow]: https://github.com/ccs4ever/gleditor/actions/workflows/c-cpp.yml
[ubuntu-badge]: https://github.com/ccs4ever/gleditor/actions/workflows/ubuntu.yml/badge.svg
[ubuntu-workflow]: https://github.com/ccs4ever/gleditor/actions/workflows/ubuntu.yml
