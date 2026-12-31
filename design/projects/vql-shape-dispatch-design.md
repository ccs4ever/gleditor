# VQL shape dispatch: the run-time half of V5 (shapes as cells)

**Names since changed.** Shapes, paths and views belong to the VM and not to VQL, so the dimensions
they share are named `d.vortex.*` now (`d.vql.rule` here is `d.vortex.rule` in the code, and so on
for every one but a type contract's own), their settings are `vortex.shape.max_rules`,
`vortex.shape.max_depth` and `vortex.path.max_steps`, and no message about them opens with "VQL".
`std:shape` is no longer the two wrappers of §11.5: every language makes, combines, tests and
applies shapes with it (`design/vortex-hyperstructural-runtime.md` §7.2). The text below keeps the
names it was written with.

Built since this was written: **P1 `ShapeHolds` (opcode 101) and the `d.vql.via` wiring** (§9). The
rest of the status below is as of the proposal.

Status: proposal, nothing built, no core or stdlib change made; the owner ruled on P1 to P5 on
2026-11-20 (§6), so the opcode, setting, vagent and stdlib items below are approved to build, and
two spikes (S1, S2) and two witness cards (W1, W2) are ordered (§7). Q5 is analysed in §8 and awaits
the owner (Q5 since accepted; Q8 and Q9 ruled in the third round, §6.1, and the owner's rootless
partial path is analysed in §8.9 as card RP1). Branch `shapedispatch`, based on the `q-shapepred`
tip `f713bd50` (marked shape handles, shapes refused as values, shapes followed through
definitions). Author's note on method: every claim about code cites `path:line` at that tip; no
measurement is quoted because none was taken (§2.5 says which to take).

Sources read: `.logs/w1/D4b-spike.md` (the V5 card and the representation it assumes),
`design/projects/vm-restoration-coordinator-plan.md` (D4, gates K to P),
`design/projects/vql-412-completion-gates.md` (C4), `design/vql-implementation-status.md` (§4.8,
§4.12), and the code under `apps/common/xanadu/vql/` and `apps/common/xanadu/vortex/`.

## 0. Where this sits

D4(b) moved views into arena cells with run-time dispatch (gates N to P). The spike's own sentence
for shapes is the starting point: the rules as cells are "cheap", the dispatch is "not"
(`D4b-spike.md` l.~70). Today a shape is syntax: `registerShape` mints a one-cell marked handle and
stores the expanded `ShapeLiteral` in the compile-time table `shapeHandles_`
(`compile_shape_value.cpp:93-105`); the file header says the VM never reads the handle
(`compile_shape_value.cpp:1-8`). Gate K ruled that table "a deliberate exception ... to be moved to
cells later", and gate M and O repeat that each move of shapes or lenses needs its own approval
(`vm-restoration-coordinator-plan.md` l.~510, ~565). This document is that approval request for the
dispatch half only. It does not ask for lenses (V6), which §4 sequences after it.

## 1. What run-time dispatch must enable, and what it lifts

A shape handle that exists only at compile time forces every shape to be reducible to a literal rule
list before the graph is emitted. Three things cannot be, and each has a named refusal today.

| capability                                                                                                                        | refusal it lifts                                                                                                                                                                                                   | cite                                                                                                                                                              |
| --------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ | ----------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| shape source known only at run time (a shape in a `let` of a computed stream, from a host binding, or from another store's cells) | "shape value '$x' is not statically known: it is bound to cells the compiler did not record as shapes" and "... a shape handle the compiler has no record of (the session was cleared, its cell was released ...)" | `compile_shape_value.cpp:146-151`, `:165-169`                                                                                                                     |
| computed shape targets, `{+d.tag: $n + 1}`                                                                                        | "compiled shape predicates support only scalar literal or nested literal targets"; the C4 row lists "computed shape targets" as open                                                                               | `compile_shape_predicate.cpp:80-84`; `vql-412-completion-gates.md` C4 row                                                                                         |
| a shape used as a value: operand, argument, collection member, result element                                                     | "a shape value cannot be used as an operand of '...': it is syntax resolved while the query is compiled, not a value the graph computes with" (the q-shapepred refusal), and the `refuseShapeCells` twin           | `compiler.cpp:1253-1266`, `:1221-1235`; called at `compile_call.cpp:209`, `compile_steps.cpp:175`, `compiler.cpp:795`, `:1535`, `compile_shape_predicate.cpp:135` |
| a shape rule that is a pivot or a virtual dimension inside a predicate                                                            | "compiled shape predicates do not support pivot or virtual rules"                                                                                                                                                  | `compile_shape_predicate.cpp:56-59`                                                                                                                               |
| `project` / `apply_shape` with a shape that is not a literal after expansion                                                      | "project requires a shape literal, a shape variable or a call of a function whose body is a shape literal"                                                                                                         | `compile_semantic_shape.cpp:108-111`                                                                                                                              |
| shape-returning functions whose parameters are typed, defaulted, variadic or whose body is computed                               | "shape function '...' has a typed, defaulted, variadic or destructured parameter ..."                                                                                                                              | `compile_shape_value.cpp:241-249`                                                                                                                                 |

Not all rows are in scope. §3 decides which this design lifts and which stay refused. The first
three are the capability; the last three are listed so a reader does not mistake them for
consequences of dispatch (pivot and virtual rules in `project`/`apply_shape` are the S1 semantic
builtins' own scope, `compile_semantic_shape.cpp:127-131`; the function-parameter refusal is about
checking contracts while resolving, and a run-time shape does not change it).

The static path is not the problem and must not regress: validation bounds (depth 128, expanded size
4096, `compile_shape_predicate.cpp:22-98`), the folded mask (`:343-364`) and `ProjectTopology`'s
folded edge pairs (`compile_semantic_shape.cpp:77-90`) are exact, sealable (except `project`) and
need no run-time reading of rules.

## 2. What the data half must provide, and the options over it

### 2.1 Assumed landed (the contract this design depends on)

D1. **Rules as cells on `d.vql.rule`.** A shape cell heads a rank of rule cells in source order, the
same representation as a view (`view_cells.cpp:12-27`, `viewRuleDimension` at `view_cells.hpp:38`),
with the spike's kinds extended: `dim` (a dimension rule), `wildcard` (everything or nothing),
`nested` (a nested shape: one `d.vql.nested` edge to a shape cell), and `pivot`/`virtual` only if §3
admits them. Dimension name, direction and the `!`/`~` flags are cells or edge presence exactly as
`d.vql.to`, `d.vql.neg`, `d.vql.bidir`, `d.vql.dir` already are for views (`D4b-spike.md` l.40-47).
A dimension rule's value, when it has one, is one scalar cell on `d.vql.target` and nothing says
whether it is a test value or an assignment value: the literal is the same in both uses and the
*consumer* chooses the reading (§8.7). An empty computed target is marked by a `d.vql.void` edge on
the rule cell, distinct from the absence of `d.vql.target` (a presence-only rule). A rule whose
target is a rootless partial path (§8.9, card RP1) carries one `d.vql.via` edge to a path cell
instead of `d.vql.target`; the edge, not the cell's type, tells the reader which of the four it has.
Source order is part of the data: both the mask fold (`compile_shape_predicate.cpp:343-364`) and the
project fold (`compile_semantic_shape.cpp:49-70`) are order-dependent.

D2. **Targets are values, captured by value at mint time (ruled 2026-11-20; §6.1, §8).** A rule's
target is one of: absent, a scalar cell (`d.vql.target`), a `d.vql.void` marker (computed, empty), a
shape cell, or a path cell (`d.vql.via`, §8.9). A computed target (`{+d.tag: $n + 1}`) is *evaluated
where the shape literal is evaluated*, in the scope that has `$n`, copied into a fresh scalar cell,
and that cell is stored. The same cell is read in two ways, by consumer (§8.7): P1 `ShapeHolds`
compares it with `VqlCompare` Equal (`compile_shape_predicate.cpp:407-415`) as a **match target**;
the assignment consumers (`apply_shape`, a mask, and `ShapeProject` where S2 admits it) link a fresh
copy of it per subject as a **mapping assignment** (`compile_semantic_shape.cpp:236-252`, `:261`;
`compile_projection.cpp:334`). A **default** (`:= expr`) is neither: it belongs to the destructure
pattern, is lazy by spec, and is not stored in a shape cell (§8.7, question Q8). A target that
depends on the subject (anchored on `.`, or any implicit-context path) cannot be captured at mint:
ruled 2026-11-20 (Q9, §6.1), it refuses at mint by name when a shape *value* is made, and stays
legal only in a literal written directly where it is consumed (§8.7). The first-class way to get
that effect is a rootless partial path (§8.9). A `:=` default inside a shape literal refuses at mint
by name (Q8, ruled). Capture by value is why the dispatch half needs no closures: the lens problem
(a descriptor that dies with the program, `D4b-spike.md` l.~80-90) does not arise for shapes. The
compiler change is VQL-only and belongs to the data half.

D3. **A shape handle is a shape cell with a marker and an epoch witness**, as a view handle is: the
marker dimension already exists (`shapeMarkerDimension = "d.vql.shape"`, `view_cells.hpp:37`;
`carriesShapeMarker`, `view_cells.cpp:60-69`), and the witness rank `d.vql.epoch`
(`view_cells.cpp:22`; written by the wrap step, gate P). A handle copied by value without its
witness is unchecked today for views (gate O "open"); the shape half must not widen that hole, so
every run-time consumer verifies the witness (§2.3 states how).

D4. **Static lowering unchanged.** `compileShapePredicateImpl`, `compileProject`,
`compileSemanticShapeCall` keep taking a `ShapeLiteral`. The compile-time table survives for what
the compiler *can* resolve statically (a literal, a variable bound to one), so a known shape is
still expanded and lowered with no run-time reading. D1 fills the cells *in addition* when a handle
must outlive the compile (session `let`, result, run-time source), mirroring how `registerShape`
already creates a handle cell for every shape (`compile_shape_value.cpp:93`).

D5. **Rule-count and depth ceilings are data-visible**: the `maxCompiledShapeProjectionRules` (4096,
`compiler.hpp:49`) and nesting depth 128 constants are the compiler's today. A run-time reader needs
them as settings (governance rule 2: no naked magic numbers in algorithms), so D5 asks that they
move to a `system://settings` entry (or the VQL engine's existing limits struct) and are read by the
dispatch half. Without D5 the run-time reader would hard-code a second copy.

If any of D1 to D5 does not land first, §3 does not apply.

### 2.2 What a run-time interpreter must compute

Two consumers, with different needs.

*Predicate* (`candidate ? {rules}`): for each rule in source order, a presence probe or a
target-matching probe in one or both signs, a recursive call for a nested target, and, for the
wildcard-led forms, a *mask probe* ("would this mask remove a link of the candidate?",
`VqlMaskProbe`, `compile_shape_predicate.cpp:368-385`, `:512-524`). The folded mask is a map from
dimension to two bits, rebuilt by a left-to-right walk in which a wildcard clears it (`:343-364`).

*Project* (`project(stream, shape)`): fold the rules to an edge selection (everything flag, added
edges, removed edges) and hand it to `copyTopology` (`vortex_streams.cpp:710-775`).

What the existing opcodes can and cannot take at run time, read from the code:

- `ProbeLink` takes the dimension and the sign as ordinary input cells, so a run-time dimension is
  expressible (`compile_shape_predicate.cpp:372-377` passes them as constant cells, which the VM
  reads like any other operand). It is exported with the dimension operand relocated
  (`program_export.cpp:218`) and is mesh-pure (`mesh_evaluator.cpp:204`).
- `VqlMaskProbe` and `ProjectTopology` read their edge operands from cells too
  (`vortex_streams.cpp:726-740` uses `inputValue`), but **the number of edge pairs is the opcode's
  operand count**, fixed when the instruction is emitted (`pairs = inputs.size() - headerInputs`,
  `:728`). A shape of unknown rule count cannot instantiate them. Padding to a maximum is refused
  below.
- No existing opcode enumerates a cell's links. The compiler says so itself ("which enumerates links
  that a fixed list of ProbeLink dimensions cannot", `compile_shape_predicate.cpp:339-341`). `{}`,
  `{*}` and `{!*, ...}` need exactly that.
- A routine called through `emitCallRoutine` that "never calls another step" can use fixed slots
  (`compile_view_steps.cpp:90-100`); a nested shape *does* call itself, so it needs real frames. The
  frame opcodes are open for whole-table copies (`GroupBegin`, `GroupNext`, `RestoreBindings`,
  `vm-restoration-coordinator-plan.md` l.~503) and long recursion is where that cost is quadratic.

### 2.3 Options

All four are priced on the same axes. "Reuse" is existing stdlib or compiler machinery. "C++" is
what must be written outside Vortex and why. "Opcode" covers append-only ordinals, the ceiling
scalar, export, mesh purity and vagent.

**(a) A `std:shape` Vortex package over existing opcodes only.**

- Shape of it: `VortexStdLib::bootstrap` weaves modules into the manifold along `+d.stdlib`
  (`vortex_stdlib.cpp:100-135`); a module is a set of entry ops built by a C++ `build*Module`
  function that mints the instruction graph (`vortex_stdlib.cpp:495-508`, `buildGoalModule` at
  `:129`). So "a Vortex package" still means C++ that assembles a graph; the only real difference
  from (b) is *where* the graph lives (once per `VortexCore` instead of once per compiled program).
- Reuse: `ProbeLink`, `VqlCompare`, `BranchFalseCell`, `Or`/`Not`, `RankBegin`/iteration over the
  rule rank (the same mechanism view dispatch uses, `D4b-spike.md` l.~100), `InvokeFrame` for
  recursion, `CellOfInt`/`IntOfCell`/`EpochOfCell` for the witness check.
- C++: the graph assembler. Cannot be avoided; there is no Vortex source form for stdlib bodies
  today (the `.vagent` files under `tests/samples/vagent/` are samples, and vagent refuses the
  cell-number opcodes by ordinal, `vagent/meta.cpp:152-157`).
- Capability: predicates over **non-exact** shapes (no wildcard, so `exact` is false and no mask
  probe is needed: `compile_shape_predicate.cpp:343-348`). It cannot do `{}`, `{*}`, `{!*...}` (no
  link enumeration), and it cannot do `project` (fixed pair count; no edge-list opcode). Those would
  refuse by name at run time when a wildcard rule cell is read.
- Opcode: none new. The routine uses `CellOfInt` and `EpochOfCell`, so any program that calls it is
  mesh-impure and refused at seal and export for a constant operand (`program_export.cpp:233-246`,
  `mesh_evaluator.cpp:270-288`), as run-time views already are. vagent refuses the cell-number
  opcodes by ordinal; the module is not vagent-callable (unchanged).
- Performance: view dispatch is the prior art, about 57 ops per step site pinned at 60
  (`vm-restoration-coordinator-plan.md` l.~565). A predicate walks a rank with a probe and a branch
  or two per rule, plus a frame per nested level. No figure is claimed; §5.1 is the spike that
  produces one.
- Sealed artifacts: unaffected. A sealed artifact that contains only static shapes lowers exactly as
  today and keeps refusing `ProjectTopology` by name at seal and at decode
  (`mesh_evaluator.cpp:383-386`; test pinned in gate K text). A program that calls `std:shape` is
  new and is refused for the cell-number opcodes it contains.

**(b) A Vortex graph emitted by the compiler once per program.**

- This is the view precedent: `viewRoutines` emits fold, wrap and resolve once per program as
  subroutines and each step site writes fixed slots and calls them (`compile_view_steps.cpp:90-100`,
  `:380`, `:463`). Reuse is total (`emitOp`, `emitCallRoutine`).
- C++: the emitter lives in the compiler (VQL-only: no core approval, as V1 to V3 were). It is the
  same instruction set as (a), so (a)'s capability limits apply identically: no `{*}`-family
  predicate, no `project`.
- Price against (a): the graph is copied into every program that needs it (program size, compile
  cost), and it is mesh-visible as program instructions rather than a module call. Advantage: it
  needs no stdlib change and the owner has already approved this pattern for views.
- Recursion: fixed slots cannot serve a self-calling routine, so nested targets would go through
  frame ops, with the open copy cost above; or nested depth would be a compile-time fixed unrolling,
  which brings back a depth ceiling that users hit. A ceiling users work around is refused by
  standing preference (`feedback_no_ceilings`).

**(c) New opcodes that read the rule cells.**

- Two opcodes appended after `EpochOfCell` (`vortex_vm.hpp` enum tail; the enum is append-only
  because exported programs and mesh artifacts store opcode integers, `vortex_vm.hpp:~217` comment):
  `ShapeHolds(candidate, shape) -> Bool` and `ShapeProject(stream, shape) -> stream`.
- Why not Vortex: link enumeration for the wildcard family and the detached-copy mint
  (`copyTopology`) are engine primitives already in C++ (`VqlMaskProbe`, `ProjectTopology`); the
  variable rule count defeats the existing fixed-arity forms (§2.2); recursion into nested targets
  is a C++ call, not a frame, which sidesteps the open frame-copy cost. The new code reuses
  `planMaskRemovals` (the planner `VqlMaskLinks` and `VqlMaskProbe` already share,
  `vortex_vm.cpp:1480`) and `copyTopology`, so it adds a *reader of rule cells*, not a new mask
  algorithm.
- Opcode edits, from the precedents: enum + `executeShapeHolds`/`executeShapeProject` dispatch
  (`vortex_vm.cpp:~2912`); the parameter-pipeline and condition refusal lists
  (`vortex_vm.cpp:2018-2032`, `:2180-2190`); `program_export.cpp` handling and `mesh_evaluator.cpp`
  purity (`:255-288`: both read the evaluating arena, so impure, like `VqlMaskProbe`); the vagent
  ceiling scalar, which `meta.cpp:152` ties to "the enum's last ordinal", so it moves; and the
  decision whether to add arity rows, which gate N made a separate approval
  (`vm-restoration-coordinator-plan.md` l.~543, VAGENT-ARITY; the CELLINT precedent left them
  refused by ordinal).
- Mesh: both are mesh-impure, refused at seal and export. `ShapeProject` joins `ProjectTopology` in
  the "fresh cells every run" class (`mesh_evaluator.cpp:259-262`). Both name their shape operand by
  cell, so a constant operand is refused as `CellOfInt` is (a cell number is not relocatable).
- Performance: one dispatch per test or projection; rule walking happens in C++, so the per-rule
  graph cost of (a) and (b) is absent. Cost moved to correctness: the fold now exists twice (the
  compiler's static fold and the VM's reader), so they can drift. Mitigation is a differential test
  (§4), not trust.
- Sealed artifacts: unaffected for static shapes; new programs are refused as above.

**(d) Hybrid: static lowering when the shape is known, dispatch otherwise.**

- Not a fourth mechanism but the *selection rule*: at each consumer site the compiler calls
  `resolveShapeValue` (`compile_shape_value.cpp:300-313`); when it returns a literal, lower as today
  (exact, sealable); when it would refuse "not statically known", emit the run-time form instead.
  Which run-time form is the choice among (a), (b), (c) and (d) is orthogonal to them.
- Price: two code paths per consumer, with the static one as the oracle for the dynamic one. That is
  a feature for testing and a cost for maintenance; views already pay it (the D4b plan kept
  `ComputedViewRules` beside the cell-based path, gate O).
- It preserves the sealed-artifact rule exactly: a program whose shapes are all static is
  byte-identical to today's output, so existing sealed artifacts, memo keys and the
  `ProjectTopology`-by-name refusal are untouched.

### 2.4 Refused alternatives

1. **Pad `VqlMaskProbe` / `ProjectTopology` to a maximum arity** with unused pairs. Needs a "no
   edge" operand value, which is a sentinel outside the wire format (`AGENTS.md` code style;
   `feedback_sentinel_boundary`), and 4096 padded pairs per site. Refused.
1. **Have the compiler re-lower on every run** (recompile the query once the shape's cells are
   known). Closed by the program-release design: the compiled program is released after a run
   (`vm-restoration-coordinator-plan.md` O2) and a second compile defeats memoisation and sealed
   artifacts alike. Refused.
1. **Make `ShapeLiteral` data the VM reads** by serialising the AST into a cell. The spike already
   refuses this for lenses ("syntax, never data the VM reads", `ast.hpp:553-560`) and it hides
   structure in a blob, against the cells-and-dimensions rule. Refused.
1. **Evaluate computed targets lazily at the test site.** Needs the expression's code at run time,
   which is the closure-lifetime problem that sends lenses to V6. D2's capture-by-value avoids it.
   Refused for shapes.
1. **Change `ProjectTopology`'s operand layout** to accept a rank head. Exported programs and
   `AGENTS.md`'s append-only rule make an existing opcode's operand meaning load-bearing
   (`vagent/meta.cpp:175-180` pairs stride). A new opcode costs one ordinal; a changed one breaks
   stored programs. Refused.

### 2.5 Measurements to take before the choice is final

Mirroring V0 (`D4b-spike.md` card V0: report op count and fuel per step), and the M3 lookup
experiments (`ed09f5b7`, `384bc24f`): one probe, run headless under `make`, over a shared shape
corpus (flat presence rules; target rules; nested depth 1, 8, 64; wildcard-led; 4096 rules), for the
same candidates:

- static lowering (baseline);
- the (a)/(b) graph interpreter (only if S1 below builds it);
- the (c) opcode.

Report ops executed and fuel per candidate test, wall time per call, program size in cells, and the
frame-copy count for nested depth (the open counted tables). No number appears in this document
until that probe has run.

### 2.6 The §2.5 probe, run (2026-12-02, branch `probe25`)

The probe of §2.5 ran against the tree as built (`965edea8`, which has P1 `ShapeHolds` and R-C). Its
figures replace "no measurement is quoted" for the rows below; nothing else in this document is
re-argued from them except where this section says so. The tool is `tools/vql-shape-probe.cpp`
(`make vql-shape-probe`, a Release `-O3` build, headless; the target sits beside
`vql-rank-benchmark`), and the corpus and subjects are generated, not fixtures, so no fixture
regeneration is involved.

**What it measured, and what it could not.** Three of the §2.5 candidates exist, and one does not:

- *static lowering* is `##/d.items[{ rules }]`, compiled and run;
- *the (c) opcode* is `ShapeHolds` (opcode 101) driven on its own, one call per candidate, as
  `tests/xuzz/vql_shape_holds_test.cpp` drives it, so the figure has no rank walk in it;
- *the (a)/(b) graph interpreter* was **not measured**: S1 has not built it, and §2.5 said to
  measure it "only if S1 builds it". §2.6.4 prices it by a bound instead of a figure.

For each row: 16 candidates on a rank, 31 timed runs after 5 warm-ups, the median taken. Ops are
`totalCycles` per run; fuel is the smallest arena work budget under which the run still succeeds
(the arena exposes no counter, so it is bisected; `consumeWork` is the unit); program size is the
opcode count of the compiled program and the cells the compile minted; the frame-copy count is the
`InvokeFrame`/`ReturnFrame` opcodes in the compiled program. A `[true]` predicate over the same rank
is the baseline (37 opcodes, 126 cells, 23.7 ops, 6.9 fuel and 29 to 33 µs per candidate) and is
subtracted from the static column; the opcode column has no baseline in it.

**Machine and load, stated because the clock figures depend on them.** 32 logical cores, Linux 7.3,
clang++ `-O3 -g`. Another agent was building in a sibling worktree throughout; the 1-minute load
average read 2.5 at the start of the full run and 13 to 17 by its end. The baseline row, which is
the same program in every case, spread 29.3 to 33.4 µs per candidate (about ±7 percent), which is
the noise floor of every clock figure below. Ops, fuel, opcodes and cells are deterministic and do
not move with load; they carry the argument, and the microseconds only order the rows. Two full runs
agree to that floor, except where a row says otherwise.

#### 2.6.1 The figures

Per candidate. "Static" is net of the baseline. Handle cells are what minting the shape as a held
handle adds to the arena; static lowering mints none that outlive the query.

| shape                                  | static ops | static fuel | static µs | opcode ops | opcode fuel | opcode µs | handle cells |
| -------------------------------------- | ---------: | ----------: | --------: | ---------: | ----------: | --------: | -----------: |
| presence, 1 rule                       |        2.1 |         3.1 |       1.2 |          1 |           2 |      21.7 |            7 |
| presence, 8 rules                      |       30.1 |        24.1 |        55 |          1 |          16 |      46.5 |           42 |
| presence, 64 rules                     |        254 |         192 |       434 |          1 |         128 |       329 |          322 |
| presence, 4096 rules (4096 dims)       |     16,382 |      12,288 |    31,400 |          1 |       8,192 |   588,000 |       20,482 |
| presence, 4096 rules, one dim repeated |     16,382 |      12,288 |  ~30,000† |          1 |       8,192 |    11,600 |       20,482 |
| target, 1 rule                         |        7.3 |         9.1 |        11 |          1 |           8 |      22.6 |            8 |
| target, 8 rules                        |       70.3 |        72.1 |       119 |          1 |          64 |      45.2 |           50 |
| target, 64 rules                       |        574 |         684 |       911 |          1 |         620 |       341 |          386 |
| target, 64 rules, first fails half     |        290 |         346 |       445 |          1 |         345 |       259 |          386 |
| nested literal, depth 1                |       13.3 |         6.1 |        19 |          1 |           4 |      24.8 |           14 |
| nested literal, depth 8                |       90.3 |        27.1 |       123 |          1 |          18 |      47.3 |           63 |
| nested literal, depth 16               |        178 |        51.1 |       266 |          1 |          34 |      67.6 |          119 |
| wildcard-led, 8 rules                  |       32.2 |        43.2 |      56.5 |          1 |          36 |      42.9 |           47 |
| exact `{!*, ...}`, 8 rules             |       45.1 |        61.1 |      78.4 |          1 |          40 |      48.0 |           57 |
| exact `{!*, ...}`, 64 rules            |        269 |         397 |       506 |          1 |         264 |       353 |          337 |
| nested composed, depth 8               |    refused |     refused |   refused |          1 |          18 |      43.0 |          315 |
| nested composed, depth 64              |    refused |     refused |   refused |          1 |         130 |       201 |       15,015 |
| path target `{ +d.q0: /+d.ref[1] }`    |    refused |     refused |   refused |          1 |          10 |      23.7 |           14 |
| computed target `{ +d.q0: $v }`        |    refused |     refused |   refused |          1 |           8 |      24.0 |            8 |

† the two runs disagreed by 2.5 times on this one row under different load; the ops and fuel, which
are exact, are what to read. Agreement of the answer, not just of timing, was checked on every row
where both paths run: the count of passing candidates was identical in all of them (16 of 16, or 8
of 16 for the half-failing row), which is a smoke check and not the §4.1 differential.

Program size. A static predicate compiles to about four opcodes and 21 cells per rule (presence,
4096 rules: 16,420 opcodes and 86,138 cells against 37 and 126 for the baseline; 64 rules: 292 and
1,466), and the program is released with the query. The one compiled `ShapeHolds` consumer measured
(the path-target row, end to end through `[$held]`) is 38 opcodes and 137 cells, 11 cells over the
baseline, whatever the shape's size. The shape's own size moves into the handle: 5 cells per
presence rule, 6 per target rule, 7 per nest level, each plus 2, which is what R-C collects and what
§7.4 keeps alive while the handle is held. Compile time was not timed.

Frame copies. Zero in every compiled program (the `frame ops` column of the tool's output is 0 in
every row). The opcode has none by construction: nesting is a C++ recursion under the depth ceiling
(`shape_holds.cpp`, `Reader::holds`), and a depth-64 composed nest costs the same one opcode. The
"open counted tables" of §2.5 do not arise for (c); they arise only for (a)/(b).

#### 2.6.2 What the figures say

**1. The opcode is one VM op whatever the shape; static lowering is about four ops per presence
rule, nine per target rule and eleven per nest level.** That is the cost the design priced as "the
per-rule graph cost of (a) and (b)", now measured for the static form. Fuel is closer: the opcode
spends 0.65 of static's fuel on presence and nested shapes and 0.9 on target rules, because it still
charges one unit per rule read and per neighbour probe (`shape_holds.cpp:48`, `:170`).

**2. On the clock the opcode has a fixed cost of about 22 µs per call and a per-rule cost of 3.5 to
5 µs; static lowering has no fixed cost and about 7 µs per presence rule, 14 µs per target rule.**
The fixed part is the same in four unrelated rows (21.7, 22.6, 23.7, 24.0 µs, one rule each), so it
is the call and not the shape. It was not profiled; the likely part is `findShapeDimensions` and
`findPathDimensions` (`vortex_vm.cpp:1125-1126`), which resolve their dimensions by name on every
call. Where the lines cross, from the rows measured (1 and 8 rules, depth 1 and 8, so the crossing
is interpolated and is not itself a measurement): presence shapes somewhere below 8 rules (at 8 the
opcode is already 15 percent faster, inside the noise), target shapes between 1 and 8 (twice as slow
at 1, 2.6 times faster at 8, and about 2 to 3 rules by the per-rule slopes), nested literals at
about depth 1 (24.8 against 19 µs, equal within noise). Above that the opcode is 2.6 times faster at
8 target rules, 2.6 times at depth 8 and 3.9 times at depth 16, and 1.3 times at 64 presence rules.
Below it, a one-rule target shape costs twice as much through the opcode (22.6 against 11 µs) and a
one-rule presence shape about an order of magnitude more (21.7 against about 1 µs). Measured through
the compiler, the one real consumer adds 25.5 µs per candidate over the baseline (55.0 against 29.5
µs).

**3. A cost that is not in the opcode's own arithmetic: each rule is resolved to its dimension by
name, by a linear scan of the dimension directory, twice per rule per candidate.** `Reader::holds`
calls `core_.findDimension(rule.dimension)` at `shape_holds.cpp:69` (the mask build) and at `:167`
(the rule's match), and `VortexCore::findDimension` filters the whole directory
(`vortex_core.cpp:91-96`). Static lowering resolves each name once, at compile time. The effect is
large and the probe isolates it three ways: the same 64-rule presence shape goes from 329 µs per
candidate to 28,475 µs when the arena holds 4,096 unrelated dimensions (the static program rose 1.8
times, 434 to 794 µs net, under a heavier machine load in that run; the opcode rose 87 times); a
4,096-rule shape over 4,096 distinct dimensions costs 588,000 µs per candidate, 143 µs per rule,
against 11,600 µs, 2.8 µs per rule, when the same 4,096 rules repeat one dimension; and the time per
rule over the distinct-dimension rows grows with the rule count (3.5, 4.9, then 143 µs) where it
should be flat. The slope is about 54 ns per directory entry scanned. A real arena has tens to
hundreds of dimensions, so the factor is around 1 to 2 there and is not what decides the choice
today, but it is a cost the ceiling of 4096 rules already makes reachable and static lowering does
not have.

**4. The opcode's work is invisible to the cycle budget, and only the arena's fuel limit sees it.**
A static 4096-rule predicate is 16,406 ops per candidate against the default
`QueryExecutionOptions::maxCycles` of 100,000 (`execution.hpp:36`), so it is refused with "Exceeded
max cycles" beyond six candidates; that refusal appeared in the probe (the R-C row at 4096 rules).
The opcode is 1 cycle per candidate, so the same query is never refused for cycles. Its cost is
charged to arena work (`consumeWork`), but the arena's limit is set only by the mesh
(`mesh_evaluator.cpp:1098`, `mesh_actor.cpp:200`, `:330`), not by the VQL engine. In a VQL session
the opcode is therefore bounded by the rule ceiling alone: 0.6 s per candidate at the 4096-dimension
worst case above, with no refusal and no cancellation point shorter than the run. This is what the
cycle budget exists to stop, moved out of its sight.

**5. Today `ShapeHolds` is emitted for one kind of shape only, so the probe's "held" row is static
lowering.** `emitShapeHoldsForPathTargets` returns no opcode unless a rule has a path target
(`compile_shape_cells.cpp:446-452`, called from `compile_shape_predicate.cpp:178`, `:202`). A held
plain shape through `[$held]` expands the compile-time table entry and lowers statically: the probe
shows it as the static program plus six opcodes for the variable (74 against 68, 298 against 292),
with identical fuel. So in §3's terms the (d) selection rule at the consumer is what is missing, and
the opcode is reached only where static lowering cannot go.

**6. What the opcode reaches that static lowering refuses, measured.** A composed nest
(`{ +d.n: $s0 }` built from held handles) is refused by every static consumer ("compiled shape
predicates support only scalar literal or nested literal targets") and works through the opcode to
depth 64 in one op and 130 fuel. A nested *literal* is capped much lower than `vql.shape.max_depth`:
the deepest the probe could write was **49** levels, because the frame-eligibility walk's AST depth
budget of 256 (`frame_eligibility.hpp:24`) is spent at about five AST levels per shape level, so the
128 ceiling of D5 and the depth 64 of §2.5 are reachable only by composition. A computed target
(`{ +d.q0: $v }`) mints a handle (8 cells) and the opcode answers it, but both static lowering and
the compiled `[$held]` consumer refuse it ("only a shape-valued variable is lowered here"), so the
consumer wiring for that row is still to do. The path-target row ran end to end.

**7. Composition is expensive in cells.** A depth-64 composed nest is 65 held shapes of 7 cells each
by the handle arithmetic, 455 cells, and the arena grew by 15,015 across the minting query (about
231 per shape, roughly the 33 average children each intermediate carries). I take this to be each
`let`'s binding being carried out with its nested children at settle, which is quadratic in depth; I
did not confirm the cause. A user who nests beyond 49 by composition pays for it in cells until R-C
collects them.

#### 2.6.3 R-C: renumbering at query boundaries, as it touches the opcode

The probe ran R-C's `reclaim()` with one held shape and some unheld churn, headless, five rounds,
median. Machine and load as above.

| held shape           | churn (queries) | cells before | cells after | reclaim µs |
| -------------------- | --------------: | -----------: | ----------: | ---------: |
| 1 rule               |              50 |          428 |          85 |         32 |
| 64 rules             |              50 |        1,814 |       1,471 |        116 |
| 4096 rules           |              50 |       90,518 |      90,175 |      4,868 |
| 1 rule, much garbage |           2,000 |       14,078 |          85 |        119 |

- **The cost follows the live set, not the garbage.** 13,993 cells of garbage cleared in 119 µs
  against 32 µs for 343 cells, with the held shape the same size; the 4096-rule shape, whose 20,482
  cells are live, is what costs 4.9 ms. That is §7.4 option C's "O(live)" as measured.
- **The answer survives it.** The held shape tested the same 16 of 16 candidates before and after in
  the three rows that run; the 4096-rule row is refused for cycles both times (§2.6.2 item 4), so
  nothing is claimed for it. This is a smoke check over a shape every candidate passes; the check
  that tells the passing from the failing is `tests/xuzz/vql_reclaim_shapeholds_test.cpp`, which
  holds a path-target shape across 300 collections.
- **No compiled `ShapeHolds` straddles a renumbering.** The handle number is a program constant
  (`compile_shape_cells.cpp:489-493`) and reclaim declines while a program, script statement or mark
  is live (`ReclaimDeclined::Reason::MarksOutstanding`, `vql_engine.hpp:122-130`), so a constant is
  re-read from the re-keyed table at every compile. The window that remains is a number held by the
  *host* across a collection, and that is what `registerRoot` is for.
- **A stale number is refused only when the opcode is the reader.** The VM refuses a handle number
  that no longer names its own birth cell ("a shape handle names no cell of this arena",
  `vortex_vm.cpp:1116-1123`) and a recycled-but-marked one by witness, while the *variable* route
  (`[$stale]` over a plain number) reads the reused cell as an ordinary value and passes every
  candidate, which the RECLAIM tests pin as observed behaviour. That is the wiring's concern (W2's
  "a witness must be present"), not the opcode's.

#### 2.6.4 Options, priced on the figures, and the alternatives refused

| option                                                                     | what the figures say                                                                                                                                                                                                                                                                   | price                                                                                                                                                                                                          |
| -------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| **A. Opcode only, for every shape**                                        | Loses to static below some 8 presence rules and 2 to 3 target rules (a fixed 22 µs); wins 1.3 to 3.9 times above. Makes the dimension scan (§2.6.2 item 3) and the missing cycle charge (item 4) the common path.                                                                      | VQL consumer wiring only. Refused: the common shape is a handful of rules, where static is cheaper.                                                                                                            |
| **B. Static where known, opcode where static cannot (the (d) rule of §3)** | Static lowering stays the oracle and the fast path for literal shapes; the opcode serves path targets, composition, computed targets and nests deeper than 49, which are exactly the rows static refuses. No row is slower than today.                                                 | The consumer-site selection already specified (§3.2). No core change. **Recommended.**                                                                                                                         |
| **C. Opcode for every shape above a rule-count threshold**                 | Would pick up the 2.6 to 3.9 times for 8 or more target rules and for deep nests, at the price of two code paths that must agree on shapes both can run. The threshold is a magic number the corpus only brackets (between 1 and 8) and the host's dimension count moves it.           | VQL-only; needs a setting under P3's rule (no naked numbers). Refused for now: the gain is a clock figure within noise of a 22 µs fixed cost, and the oracle already doubles. Revisit if the fixed cost falls. |
| **D. Build the (a)/(b) graph for the cases it can cover**                  | Not measured. Bounded below by static: a graph interpreter does at least the ops static does (about 4 per presence rule) plus a variable rule loop, and for nests a frame per level (the open frame-copy cost). It cannot beat static, and the opcode beats static above some 8 rules. | M (S1). Refused as a candidate for the run-time path on that bound; S1 survives only as the differential oracle of §4.1.                                                                                       |
| **E. Resolve the rule's dimension through a cell, not a name**             | Removes the per-rule directory scan: the rule would carry a link to its dimension cell on a new dimension, read in O(1). Predicts the 4096-dimension rows falling to the repeated-dimension figure (2.8 µs per rule).                                                                  | **A new dimension and a change to the shape-cell layout and its reader: core-adjacent, needs its own approval (§2.6.5).**                                                                                      |
| **F. Cache the name-to-dimension map in the VM or the core**               | Same effect for repeat calls, without a layout change; stale when a dimension is minted or the arena is swapped by R-C (the epoch must key it).                                                                                                                                        | A VM or `VortexCore` change: core, needs its own approval. Refused as the first choice: a cache keyed on epochs is the pattern R-C had to close for handles, and E has no key to get wrong.                    |
| **G. Per-call local map inside `Reader`**                                  | One scan of the directory per call builds name to dimension for all rules: O(D + rules) instead of O(D × rules). Stays in `shape_holds.cpp` (VQL), but pays O(D) per candidate, so at 4096 dimensions it is 4096 steps per candidate rather than 64 × 4096 × 2.                        | VQL-only, no approval needed; a partial fix, worth taking if E is refused.                                                                                                                                     |
| **H. Charge cycles for the opcode in proportion to rules read**            | Would put the opcode back under `maxCycles` (item 4) and make the 4096 row refuse like static does, rather than run for seconds.                                                                                                                                                       | VM change: core, own approval. Alternative with no core change: have the VQL engine set the arena work limit for a run, as the mesh does.                                                                      |

Refused outright, with reasons: *measure (a)/(b) by building it here* (the probe is read and test
only, and S1 owns that build); *raise the frame-eligibility depth budget so literals reach 128* (it
bounds the compiler's own recursion for every query, and composition already reaches the ceiling
through the opcode); *lower `vql.shape.max_depth` to 49 to match* (it would make a ceiling users
work around, against standing preference, where it is today only a ceiling the literal syntax cannot
reach).

#### 2.6.5 Core changes the probe found it would need, none built

Nothing here was built, and the probe made no change under `apps/`. The ones that follow from it
each need the owner's separate approval, in the order they matter:

1. **E, a dimension cell on each rule** (new VQL dimension, e.g. a link from a rule to the cell of
   the dimension it names; changes `compile_shape_cells.cpp`, `shape_holds.cpp` and the handle's
   cell count by one per rule). Justification: §2.6.2 item 3. Without it, G is the fallback.
1. **H, charging cycles for rule reads** (VM). Justification: §2.6.2 item 4. The no-core alternative
   is the engine setting an arena work limit per run.
1. **F**, only if E is refused and G proves not enough.

#### 2.6.6 Recommendation, for the owner to rule on

1. **Keep §3's (d)+(c), and treat this probe as having confirmed the *selection rule* by cost as
   well as by sealing**: static where the shape is known, `ShapeHolds` where it is not. Reason: the
   opcode is slower than static below some 8 presence rules (a fixed 22 µs per call) and faster
   above, and the rows it alone can answer (composition, computed and path targets, nests deeper
   than 49) are exactly the ones static refuses. Rule: do not route a statically known shape through
   it (option B, not A or C).
1. **Rule on E before wiring more consumers**: whether a rule links its dimension as a cell. It is
   one extra cell per rule against a cost of 54 ns per directory entry per rule per candidate, and
   it is the user's standing preference (cells and dimensions over side tables). If refused, take G,
   which is VQL-only.
1. **Rule on the cycle charge (H) or on the engine setting a work limit**: today a VQL session has
   no bound on the opcode but the 4096 rule ceiling, and the probe saw 0.6 s per candidate at the
   worst case. This is a correctness-of-budget question, not a speed one.
1. **Do not build the (a)/(b) graph as a run-time path**; keep S1 only as the oracle for §4.1 (the
   bound in D). That removes the frame-copy question from this design.
1. **Note for S2 and the P-items:** `ShapeProject` (P2) would pay the same fixed cost and the same
   dimension scan; decide E first so P2 is built once.

#### 2.6.7 After card H: the opcode's cycles, re-measured (2026-12-02, branch `shapefuel`)

The same tool, the same rows, 16 candidates. "Cycles" is the tool's `ops_per_cand` for the opcode
run alone, which is the VM's `totalCycles()`. Before, it was the flat 1 of the §2.6.1 table; after,
it is the step's own cycle plus one per rule read and one per step of a path target. The arena fuel
column did not change on any row, and neither did the answers (the passing counts are identical).

| shape                      | cycles before | cycles after |
| -------------------------- | ------------: | -----------: |
| presence, 1 rule           |             1 |            2 |
| presence, 8 rules          |             1 |            9 |
| presence, 64 rules         |             1 |           65 |
| presence, 4096 rules       |             1 |        4,097 |
| target, 64 rules           |             1 |           65 |
| nested literal, depth 1    |             1 |            3 |
| nested literal, depth 8    |             1 |           10 |
| nested literal, depth 16   |             1 |           18 |
| nested composed, depth 64  |             1 |           66 |
| path target `/+d.ref[1]`   |             1 |            3 |
| exact `{!*, ...}`, 8 rules |             1 |           12 |

A 4096-rule shape now costs 4,097 cycles a candidate, so against the default `maxCycles` of 100,000
it is refused beyond 24 candidates, as the static predicate is beyond six (item 4 above): the
opcode's cost is back in sight of the budget it was hidden from. The reclaim sweep's 4096-rule row
was already refused for cycles and is unchanged.

## 3. Recommendation

**Adopt (d) with (c) as the run-time half, and spike (a) first for the cases it can cover.** The
owner has since approved P1 to P5 (§6); the paragraph below is kept as the argument those approvals
rest on, and §4.3 carries the order of work. The reasoning is by exclusion, from §2.2:

- The wildcard family needs link enumeration and `project` needs a variable edge count. Neither is
  expressible over existing opcodes (§2.3 a, b). A recommendation that left them refused would lift
  only the easy half of "run-time-source shapes" and keep the q-shapepred refusal for `project`.
- (c) adds a *reader of rule cells* over machinery that already exists in C++, rather than a new
  algorithm, and answers nested targets without the frame copy cost.
- (d) keeps every statically known shape on today's sealable, exact path, so gates K to P are
  untouched.

The spike (S1, no approval, read/test only) builds the (a) interpreter for non-exact predicates and
measures it, as V0 did. With P1 approved, S1 no longer decides whether the opcode exists; it decides
what `std:shape` (P5) contains besides thin wrappers, and whether the (a) graph is worth keeping as
the oracle the differential test (§4.1) compares P1 against. The smaller fallback, **(d)+(b)** with
a named refusal for the wildcard family, is no longer on the table for predicates: the owner chose
the full feature.

### 3.1 What this lifts and what stays refused

Lifted by (d)+(c): run-time-source shapes (§1 row 1), computed targets (row 2, via D2), shapes as
operands/arguments/collection members where a *handle cell* is what the graph holds (row 3, with the
witness check), `project`/`apply_shape` of a run-time shape (row 5, `project` only; see Q3). Stay
refused: pivot and virtual rules inside predicates (row 4: the static path refuses them and so does
the reader, by name); typed or defaulted shape-function parameters (row 6); a shape used
*arithmetically* ("an operand of `+`") remains a type error even when it is a cell, since a shape
has no value-level operators. The q-shapepred message is therefore narrowed, not deleted: it says "a
shape is a value", but the operator still refuses by name.

### 3.2 Numbered approvals

Each was a separate owner decision. All five were approved on 2026-11-20 (§6); the text below is the
request as it was put, with the approval noted on each item.

**P1. Opcode `ShapeHolds(candidate, shape) -> Bool`, appended after `EpochOfCell`. Core. Approved.**
Justification: the in-graph interpreter cannot enumerate links (§2.2), and the existing
`VqlMaskProbe` has a compile-time pair count. The op reads the rule rank on `d.vql.rule`, folds it
with the same left-to-right rules as `compile_shape_predicate.cpp:343-364`, probes each rule's
signed link, matches scalar targets with the same comparison as `VqlCompare` Equal, recurses for a
nested target with the depth and size ceilings from D5, and answers the exact/`{*}` forms through
`planMaskRemovals`. Pure read; one unit of work per rule is charged (see below). Fails by name on a
cell that carries no shape marker, a handle whose witness is stale, or a depth over the ceiling.
Costs: enum ordinal, dispatch, parameter-pipeline and condition refusal lists, `program_export`
handling (shape operand named by cell, a constant operand refused), `mesh_evaluator` classification
(impure), `vagent` ceiling scalar. Estimate: M. Work accounting: it must charge fuel per rule
walked, or the op is an unmetered loop; the V12 precedent charges per step and CellOfInt "one unit
of work" (`vortex_vm.hpp` CellOfInt comment), so this is the same discipline at a larger unit.

**P2. Opcode `ShapeProject(stream, shape) -> stream`, appended after P1. Core. Approved; whether
anything consumes it is S2's decision (§7.1).** Justification: `project` of a shape with unknown
rule count needs a variable edge selection; `ProjectTopology` cannot take one
(`vortex_streams.cpp:728`) and must not change (§2.4 item 5). The op folds the rules to an
`EdgeSelection` (the fold in `compile_semantic_shape.cpp:49-70`) and calls the same `copyTopology`.
Same family as `ProjectTopology`: impure, mints cells each run, refused at seal by name like it.
Costs as P1 plus the `ProjectTopology`-by-name refusal wording extended to `ShapeProject` at
`mesh_evaluator.cpp:383-386`. Estimate: M. Dropping P2 and keeping `project` of a run-time shape
refused was the alternative (Q3); S2 now measures before that is decided.

**P3. Settings entry for the shape ceilings (D5). Config, VQL/system settings. Approved.** Moves the
4096 and 128 constants to `defaultSettingSpecs()` (`AGENTS.md`: "Adding a setting means adding a
`defaultSettingSpecs()` entry, which is easy to skip") so the compiler and P1/P2 read one value.
Estimate: S. Prerequisite of P1.

**P4. vagent arity rows for P1/P2. Approved (overrides the recommendation below).** Separate pass,
as VAGENT-ARITY was for `ProjectTopology` and `VqlMaskProbe`; without it vagent refuses both by
ordinal, which is the CELLINT precedent and costs nothing. I had recommended no rows now, because
vagent has no shape values to pass; the owner's ruling makes vagent a caller of `std:shape` (P5).
Estimate: S.

**P5. `std:shape` stdlib module. Approved.** I had listed it as not requested; the owner has asked
for it. Its place is after the opcodes (§4.3): it is the Vortex-callable face of P1/P2 plus whatever
S1 proves worth keeping, so it cannot precede the ordinals it wraps. Governance applies: it reuses
existing stdlib routines (the rank iteration view dispatch uses, `D4b-spike.md` l.~100, and the
witness check built from `CellOfInt`/`EpochOfCell`) rather than re-deriving them, and the card lists
which routines it reuses; any routine it adds must say why an existing one does not serve
(`.claude/rules/architectural_governance.md` §4). Built through `VortexStdLib::bootstrap`
(`vortex_stdlib.cpp:100-135`) like the other modules, and callable from vagent once P4's rows exist.

Compiler-side changes (D2's mint-time target evaluation; the run-time branch at each consumer site;
narrowing `refuseShapeCells`) are VQL-only and, by the V1 to V3 precedent, need no core approval.

## 4. Test and acceptance plan, and sequencing

### 4.1 Tests (all headless, `xuzz_test`, per the headless rule)

1. **Differential, the core guard.** For a corpus of shapes S and candidate cells c, the static path
   (`compileShapePredicateImpl` over the literal) and the run-time path (the same shape minted into
   cells, run through P1) must agree on every pair. Same for `project`: static `ProjectTopology`
   against P2, compared by `verifyAgainstFullRebuild`-free structural equality of the detached copy.
   Corpus: flat, `!`, `~`, both signs, target scalar, nested depth 1/8/128, wildcard-led, empty
   `{}`, `{*}`, `{!*, +d.a}`, duplicate rules, rule orders that differ only by a wildcard.
1. **The refusals.** Each remaining refusal in §3.1 pinned by message; a stale witness, a handle
   from another engine, a cell with no marker, a cyclic nested rank, over-ceiling depth and rule
   count all fail by name, not with a wrong answer.
1. **Capability.** Computed target (`$n` captured at mint); shape in a collection then applied;
   shape from a run-time stream; session `let` shape reused in a second query after the first
   program was released (the `programRetained_`-empty check the view tests use); `clearVariables()`
   then reuse.
1. **Sealing.** A static-shape program seals and decodes byte-identically before and after; a
   program containing P1 refuses at seal and at decode naming `ShapeHolds`; `mesh::evaluate` of VQL
   source with a run-time shape runs, as it does for `project` (pinned by
   `ProjectTopologyOpcodeTest.MeshEvaluateOfVqlSourceRunsProject`).
1. **Opcode plumbing.** The three mirrored edits that gate N and O tests already pin for
   `CellOfInt`: ordinal stability (an old stored program still decodes), vagent refusal by ordinal,
   export refusal for a constant operand, the 43-opcode allow-list the vagent table keeps.
1. **UX validation.** Run the `ux-validation` skill's journeys over a shape written in a session,
   saved, resumed and applied; a shape is a first-class value only if the REPL shows it as one.

### 4.2 Acceptance

- Differential corpus agreement: 100 percent, any single disagreement blocks.
- `xuzz_test` shows no newly failing test against the gate baseline (11 Evidence/Subscription
  failures at gate P).
- The S1 and §2.5 probe reports are attached to the PR; no performance claim is made without them
  (governance rule 3).
- `make format-check` and `make lint` pass; `make tidy` is clean on touched lines.

### 4.3 Sequencing, and relative to lenses (V6)

1. Data half (D1 to D5) and P3 (approved; P3 is a prerequisite of P1).
1. In parallel, none needing further approval: **S1** (the (a) interpreter under a test namespace),
   **S2** (§7.1, what run-time `project`/`apply_shape` costs), the §2.5 probe, and **W1** (§7.2,
   views' witness; independent of everything here).
1. **P1**, with **W2** (§7.3) as its own card landing in the same series, then the differential test
   of §4.1 against S1's graph.
1. **P2**, only if S2's decision rule (§7.1) says run-time `project`/`apply_shape` is worth
   supporting. P2 is approved, but building an opcode whose only consumer is undecided would invert
   the order the owner chose; if S2 says no, P2 stays approved-but-unbuilt and `project` of a
   run-time shape refuses by name.
1. **P4** (arity rows for P1, and for P2 if built), then **P5** (`std:shape`). `std:shape` sits
   after the opcodes because it wraps them, and after S1 because S1 decides whether any of the (a)
   graph survives into it; it does not sit before P1, since a module with no ordinal to call would
   be (a) rebuilt, the case S1 exists to price.
1. Lenses (V6) after this. Reason: V6's blocker is lifetime (a closure descriptor dies with the
   program, `D4b-spike.md` l.~90, `arena_copy_out.cpp:74-83`), not dispatch, and it needs its own
   core change (descriptor assembly outside the program area). Shapes need none of that (D2, and §8
   on why it matters). Doing V6 first would not unblock this design; doing this first narrows the
   compile-time table to lenses alone and lets the `handleKindOf` site list
   (`compile_shape_value.cpp:122-141`) shrink to one remaining special case. The ast.hpp exception
   comment (`ast.hpp:563-570`) is narrowed again at that point.

**Revised 2026-11-20, fifth round (§6.1.2): RP2 is scheduled now, as its own card.** What RP2
actually depends on is narrower than "after RP1 and P1". It needs (a) RP1's step rank, the cells and
their constants, minted from a closed functor, which is the part of RP1 that does not involve a
shape rule; (b) P1b's walker, a bounded function over a step rank with a step ceiling and per-cell
fuel, which is the part of P1 that does not involve folding a rule rank; (c) P3's ceilings; and (d)
the D1 constants and marker style (`view_cells.hpp`). It does not need P1's `ShapeHolds` fold, W2,
S1, S2, P2, P4 or P5. The shortest sound order is therefore:

1. **D1 and P3.** The `d.vql.*` constants (SHAPECELLS, landing) and the ceilings as a setting, with
   the path-step ceiling added.
1. **RP1 step mint**, as a free function `mintPath(closed functor) -> path cell`, with the refusals
   of §8.9 (a `$name`, a `.` anchor, a step outside the closed subset). The shape rule's `d.vql.via`
   edge and the mapping reader stay in RP1 proper and need not land first.
1. **P1b's walker**, extracted as a free function over a path cell, a subject and a fuel budget,
   with its own tests, ahead of the rest of P1. This asks to reorder an approved card (P1 split into
   P1-walker and P1-fold); nothing in P1's scope changes. See Q15 in §5.
1. **RP2** items 1 to 5 (§8.10), then item 7 only if vagent is to apply a handle. Item 6 is ruled
   (share where possible, copy where not; §8.10). All seven items are approved.

P1's fold, W2, S1 and S2 run in parallel and are not on RP2's path. **RECLAIM** (§7.4) is not on
RP2's path either, but its footprint test and its interning stage (stage E) land with D1 so that RP2
mints its third handle kind into a design that already bounds the arena, and its collection stage
lands before RP2 reaches a user (§7.4 sequencing). Lenses (V6) still come after.

## 5. Open questions for the owner

Status after the 2026-11-20 rulings (§6): Q1 moot, Q3 ordered to a spike, Q4 answered yes and
carded, Q5 accepted (§6.1), Q8 and Q9 ruled in the third round (§6.1), Q7 settled; Q2 and Q6 remain
open. §8.9 added Q10 to Q13 on the rootless partial path; the fourth round (§6.1.1) ruled Q10 to Q12
and left Q13 to §8.10; the fifth round (§6.1.2) accepted Q13's recommendation (RP2 is a separate
card) and scheduled it now. New in the fifth round: Q14 to Q17 below and card RECLAIM (§7.4). The
sixth and seventh rounds (§6.1.3) answered Q14 to Q17: all four are closed. The original wording
follows where it still carries information.

Q1. **Predicate scope.** *Moot.* P1 is approved, so the wildcard family and run-time shapes in
predicates are in scope together; the question of shipping only the non-exact subset no longer
arises. (The case against the subset stands as the reason: a user who writes `?{*}` cannot tell why
a run-time shape differs from a literal one.)

Q2. **Fuel for P1.** *Open.* A C++ rule walk is one VM step to the scheduler. Should P1 charge per
rule (accurate, but a rule list of 4096 costs 4096 units) or one unit (CellOfInt's discipline, but
then a hostile shape cell is an unmetered loop)? Recommendation: per rule, with the ceiling from P3,
which the owner has approved and which makes the per-rule charge bounded. P3 narrows this question
but does not answer it, since the choice is about unit price, not the bound.

Q3. **`project` and `apply_shape` of a run-time shape.** *Undecided pending cost; spike S2 (§7.1)
ordered.* Detached copies are already mesh-impure and refused at seal. `apply_shape` also needs a
mutation-time reader, which this document has not priced; it is the largest unscoped item, and S2
exists to price it.

Q4. **Witness on shapes.** *Yes; carded as W1 (views) and W2 (shapes), §7.2 and §7.3.* D3 says every
consumer checks the epoch witness. A shape handle copied by value without its witnesses is the same
unchecked hole gate O recorded for views.

Q5. **Computed targets at mint time (D2).** *Accepted 2026-11-20 with four conditions (§6.1); §8.7
separates the readings it applies to and raises Q8 and Q9.*

Q6. **Where a shape cell lives.** *Open.* Session cells survive in the session arena and refer to a
foreign-store shape only by an Int64 box (the view rule, `D4b-spike.md` l.~120). Should a shape be
allowed to span arenas by promotion to a store (`promote`), or stay session-local until a separate
card? Staying local keeps D3's witness sufficient. Q5's recommendation (§8) assumes session-local.

Q8. **Defaults in a shape literal.** *Replaced 2026-12-16 (§11.15).* Ruled 2026-11-20, option (a),
that a shape literal had no "apply only when absent" form. The owner replaced it with `+d.x ?: v`:
a rule that sets only where the subject has no edge on that signed dimension. A `:=` default inside
a shape literal still refuses by name, and defaults stay lazy in contracts (§8.7); the new form is a
captured value, not a lazy one.

Q9. **Subject-relative computed targets.** *Ruled 2026-11-20: forbidden in first-class shape values;
refuse at mint by name.* The inline-at-consumer form stays (§8.7); the rootless partial path (§8.9)
is the first-class way to the same effect.

Q10. **Many results from a path target.** *Ruled 2026-11-20 (fourth round): refuse by name in a
match test. A POTENTIAL EXPANSION POINT (§8.9): several results could become a list value.*

Q11. **Test comparison of a path target.** *Ruled 2026-11-20: by value.*

Q12. **Does RP1 widen P1?** *Ruled 2026-11-20: yes; P1b approved* (a bounded path walker in
`ShapeHolds` for functor-tier path targets).

Q13. **First-class path handle (RP2).** *Ruled 2026-11-20 (fifth round): the recommendation is
ACCEPTED, RP2 is a separate card, and the owner wants it done now (§6.1.2, §8.10).* A path becomes a
value outside shapes: `let $p := /+d.fwd[1]` kept past compile, applied as `/$p` at run time. The
seven approval items of §8.10 are each APPROVED (later in the same round).

Q14. **Does the loop guard keep any refusal?** *Accepted 2026-11-20 (sixth round, §6.1.3); built in
`9d813896`.* The fifth round loosens the SHAPECELLS guard so `def g($x) := {*, +d.tag: $x}; g(##)`
works (§6.1.2). Which refusal remains is for the owner: the recommendation in §8.9 is that a handle
made in a function body or loop of the *same* query is read where it is made, and only a handle
carried to a *later* query (`lateHandles_`, `compile_shape_value.cpp:156-165` on the shapecells
branch) keeps the refusal.

Q15. **Split P1 so the walker lands first?** *Yes (sixth round, §6.1.3): P1b lands first,
standalone.* RP2 depends on P1b's walker and on nothing else in P1 (§4.3). Splitting approved P1
into a walker card and a fold card changes no scope but reorders an approved item; it is asked
rather than assumed.

Q16. **Does "standard rank cycle protection" drop the `seen` set in `walkShapes`?** *Accepted (sixth
round, §6.1.3), with one change to the recommendation: the nested edge is bounded by the P3 ceiling
and refuses by name, as below. Built on `shapewalk`.* The ruling (§6.1.2) is to walk until the end
or until the starting cell is reached, which `zigzag::rank` already does for a rank. The `seen` set
also guards the `d.vql.nested` edge, which is not a rank: a shape nesting itself would recurse until
the depth ceiling (128, P3). Recommendation: keep `rank` for the rule rank, and keep a depth-bounded
recursion on `nested` using P3's ceiling instead of a set, so that the ruling is followed to the
letter and the bound is still a number.

Q17. **RECLAIM stage choice.** *Accepted, the recommended path (seventh round, §6.1.3).* R0 and R-E
are built in the card SHAPEWALK; R-C is built in the card RECLAIM-C, on branch `reclaim` (§7.4,
status of 2026-12-02), ahead of RP2 reaching a user. The trigger setting is
`vql.reclaim.trigger_cells`; the roots protocol is recorded in §7.4.

Q7. **vagent.** *Settled by the approval of P4:* the arity rows are in scope, the CELLINT precedent
(refused by ordinal) is not followed.

## 6. Owner rulings, 2026-11-20

The owner ruled on the design as follows. Each ruling is recorded with what it changes in this
document and what it costs, since a ruling that adds work should say so.

| item | ruling                  | what it changes                                                                                                                 |
| ---- | ----------------------- | ------------------------------------------------------------------------------------------------------------------------------- |
| P1   | approved                | `ShapeHolds` is built; (c) is the run-time predicate half, not a candidate. Q1 falls away.                                      |
| P2   | approved, built (§11.9) | `ShapeProject` is approved as an opcode; whether it has a consumer rode on S2 (§4.3 item 4), and the owner accepted S2 (§11.9). |
| P3   | approved                | The 4096 and 128 ceilings become a `defaultSettingSpecs()` entry; prerequisite of P1.                                           |
| P4   | approved, built (§11.7) | vagent arity rows for P1/P2: reverses my recommendation, adds an S pass and makes vagent a caller of shape ops. Settles Q7.     |
| P5   | approved                | `std:shape` is in scope, after the opcodes (§4.3 item 5), reusing existing stdlib per governance.                               |
| Q1   | moot                    | Follows from P1.                                                                                                                |
| Q3   | undecided pending cost  | Spike S2 (§7.1) ordered. Nothing in P2's implementation starts before its decision rule is applied.                             |
| Q4   | yes                     | Own cards W1 and W2 (§7.2, §7.3), not folded into the shape cards, so each is accepted or rejected on its own evidence.         |
| Q5   | analysis requested      | §8, with a recommendation and no decision.                                                                                      |
| Q2   | open                    | P3 bounds the charge but does not choose the unit price.                                                                        |
| Q6   | open                    | §8 assumes session-local shapes.                                                                                                |
| Q7   | settled by P4           | See above.                                                                                                                      |

Net price of the rulings: five approved items (three core-adjacent, one config, one stdlib), two
spikes, two witness cards. Nothing in them changes the static path (D4): a program whose shapes are
all static stays byte-identical, which is the acceptance gate the later cards inherit.

### 6.1 Second round, 2026-11-20

| item | ruling                               | what it changes                                                                                                                            |
| ---- | ------------------------------------ | ------------------------------------------------------------------------------------------------------------------------------------------ |
| P2   | gated on S2: accepted, built (§11.9) | `ShapeProject` is built only if S2's decision rule (§7.1) is met; D1 and D2 are unaffected either way.                                     |
| Q5   | capture by value at mint: accepted   | D2 as revised. Four conditions: fresh scalar copy, exactly one value, empty never matches, an unbound `$name` stays a binder (§8.6).       |
| Q8   | option (a) accepted (third round); replaced 2026-12-16 | Replaced by `+d.x ?: v` (§11.15). A `:=` default in a shape literal still refuses at mint by name; defaults stay lazy in contracts (§8.7). |
| Q9   | forbid accepted (third round)        | A subject-relative computed target in a first-class shape value refuses at mint by name. The inline-at-consumer form stays (§8.7, §8.9).   |
| RP1  | analysis requested (third round)     | The owner's rootless partial path as a target: analysed and priced in §8.9, with a recommendation and no approval taken.                   |

Cost: nothing in D1 grows beyond one marker edge (`d.vql.void`); the by-value ruling applies to
match and assignment targets and does not touch defaults. Q8 (a) costs nothing: it is a refusal
where no semantics existed. Q9 adds one refusal at mint (a target anchored on `.` or on an implicit
context, in a shape that must be a value) and removes the Q9 row from the open list; what it takes
from the user is the first-class spelling of "relative to the subject", which §8.9 prices as RP1.

### 6.1.1 Fourth round, 2026-11-20

Rulings on the rootless partial path (§8.9) and the SHAPECELLS implementer's questions.

| item                          | ruling                             | what it changes                                                                                                                                                             |
| ----------------------------- | ---------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| P1b                           | approved                           | `ShapeHolds` gains a bounded path walker for functor-tier path targets, with a step ceiling (a P3 addition) and per-cell fuel. A rule with `d.vql.via` no longer refuses.   |
| Q10                           | recommendation approved            | In a match test a path target that yields several cells refuses by name. Marked a POTENTIAL EXPANSION POINT: the owner asks whether a list can be a value (§8.9, answered). |
| Q11                           | by value                           | A path target compares by value with the neighbour, as a scalar target does; same-cell identity is refused.                                                                 |
| Q12                           | yes                                | Settled by P1b.                                                                                                                                                             |
| Q13                           | analysis requested                 | RP2, the first-class path handle: §8.10, with a recommendation and no approval taken.                                                                                       |
| SHAPECELLS: `:=` default      | refuses at parse, not at mint      | ACCEPTED. A `:=` default inside a shape literal is a parse error naming the form. Narrows Q8 (a) from "refuse at mint" to "refuse at parse".                                |
| SHAPECELLS: unbound `$name`   | stored as `$name` text on d.vql.to | CONFIRMED. A POTENTIAL EXPANSION POINT for a more powerful representation (for example a binder cell with its own rank).                                                    |
| SHAPECELLS: computed guard    | extends to all loop forms          | ACCEPTED, frame groups included. The owner notes this may be too restrictive and will revisit once it can be exercised.                                                     |
| SHAPECELLS: no settings store | keeps the default ceilings         | ACCEPTED. An engine with no settings store uses the compiled-in P3 defaults (4096 and 128).                                                                                 |

Cost: P1b is the one item that adds work (a bounded walker, S to M, §8.9); the other rulings remove
or confirm behaviour. Nothing here changes the static path (D4).

### 6.1.2 Fifth round, 2026-11-20

Rulings on RP2 and the SHAPECELLS guard, and one new card.

| item                       | ruling                                    | what it changes                                                                                                                                                                                                                            |
| -------------------------- | ----------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| Q13                        | recommendation ACCEPTED                   | RP2 is a separate card (§8.10), not folded into RP1. Q13 is closed as to structure.                                                                                                                                                        |
| RP2 sharing                | share where possible, copy where not      | A shape rule that names an RP2 path shares the path cell by reference where it can and copies the steps where it cannot (§8.10 sets out both and the witness). Resolves approval item 6 of §8.10.                                          |
| RP2 timing                 | NOW                                       | Scheduled immediately, not waiting for a UX journey. §4.3 states what it depends on: RP1's step rank and P1b's walker, hence P1's walker, and gives the shortest order. The consumer question of §8.10's earlier reason (1) is overridden. |
| RP2 approvals              | all seven items APPROVED, each separately | The owner approved each of the seven items of §8.10 (2026-11-20, after "let's do RP2 now"), recorded one by one there. RP2 is approved and scheduled; build starts at the §4.3 order.                                                      |
| SHAPECELLS: computed guard | loosened                                  | Supersedes the 6.1.1 "extends to all loop forms" row, which was too broad. `def g($x) := {*, +d.tag: $x}; g(##)` must work. Acceptance test and the refusal that remains: §8.9 (Q14).                                                      |
| `walkShapes`               | standard rank cycle protection            | Walk until the end of the rank or until the starting cell is reached, as `zigzag::rank` does. Whether the nested-edge `seen` set goes too is Q16.                                                                                          |
| RECLAIM                    | new card; unchecked arena growth is real  | Defined in §7.4: a one-rule shape leaves 7 cells per query, never reclaimed. Options priced, stages, tests and approvals there; none approved yet.                                                                                         |

Cost: RP2 is M to L (§8.10) and now sits on the critical path, ahead of P1's fold, W2 and S1; the
price of that is that P1 is asked to split (Q15). RECLAIM is S for its first stage and M to L for
its second. Nothing here changes the static path (D4).

### 6.1.3 Sixth and seventh rounds, 2026-11-20

Rulings on Q14 to Q17, the questions the fifth round left. They are built by the card SHAPEWALK plus
RECLAIM stages R0 and R-E, on branch `shapewalk`.

| item | ruling                         | what it changes                                                                                                                                                                                                                                                                                                                                                 |
| ---- | ------------------------------ | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Q14  | accepted                       | After loosening, only a later query naming a handle with a `d.vql.late` rule refuses. Already built in `9d813896`.                                                                                                                                                                                                                                              |
| Q15  | yes                            | P1 is split: the P1b walker lands first, standalone, ahead of the fold, so RP2 waits on nothing else of P1 (§4.3).                                                                                                                                                                                                                                              |
| Q16  | accepted                       | `walkShapes` drops its `seen` set on the nested edge. A rule rank is walked with `zigzag::rank` (to the end, or until the starting cell is reached). Nested-edge recursion is bounded by the P3 ceiling `vql.shape.max_depth` and refuses by name past it. A shape that nests itself therefore refuses at the ceiling rather than being walked once, as it was. |
| Q17  | accepted, the recommended path | R0 (a bounded-footprint test replacing the bounded-rate tests) and R-E (interning, VQL-only, S) are built now, in SHAPEWALK. R-C (a reachability copy from the session roots plus an arena swap) is a later card, after the walker and before RP2 reaches a user. It is not built.                                                                              |

Cost and what the rulings change.

- Q16 trades a set for a number. The old walk allocated a hash set per call and answered a nested
  cycle with "walked once"; the new one allocates nothing and answers it by name after the ceiling
  (128 by default) levels of recursion. A hand-built nested cycle is not something the compiler
  writes, so only a reader of cells it did not write meets the refusal. The three readers
  (`staleShapeReason`, `hasLateRule`, `refreshShapeWitnesses`) take the ceiling and report the
  refusal in their result instead of throwing, so none changes meaning for a well-formed shape.
- Q17 builds the part of RECLAIM that needs no core change. R-E turns a repeated query's seven cells
  into none, but a stream of distinct shapes still grows the arena, which is R-C's. The rate tests
  that asserted a per-query bound are replaced by footprint tests (§7.4); where growth remains that
  only R-C can fix, an honest rate test stays, named as awaiting it.

## 7. Spike and card definitions ordered by the rulings

### 7.1 Spike S2: what run-time `project` and `apply_shape` cost (read and test only)

*Question (Q3).* Is it worth letting a run-time shape feed `project` and `apply_shape`, given that
both are detached or arena-mutating operations today lowered only from a literal? Not "can it be
done": P2's fold plus `copyTopology` plainly can for `project`; the unpriced part is `apply_shape`'s
mutation-time reader, which has no opcode and no cell-reading path.

*What is measured.* Three paths over the same corpus and subjects:

1. **Baseline: static `ProjectTopology`** as `compile_semantic_shape.cpp:77-90` lowers it, edge
   pairs folded at compile time. For `apply_shape`, the existing literal path of the S1 semantic
   builtin (`compile_semantic_shape.cpp:127-131`).
1. **Prototype run-time `project`:** a test-only reader that walks the rule rank on `d.vql.rule`,
   folds to an `EdgeSelection` as `compile_semantic_shape.cpp:49-70` does, and calls `copyTopology`
   (`vortex_streams.cpp:710-775`). It is the body P2 would have, without the opcode, the ordinal or
   the export edits.
1. **Prototype run-time `apply_shape`:** the same fold, applied at the point where `apply_shape`
   validates assignments and then masks (`vql-query-language.md` §4.8.3). The spike must identify
   and name that mutation-time reader in code before measuring it; if no existing reader can take a
   rule cell without a new mutation opcode, that finding is the result for this path and the spike
   stops there rather than prototyping a core change.

*Per path, report:* ops executed and fuel per call (the V0 discipline, `D4b-spike.md` card V0); wall
time per call; cells minted and arena bytes per call for `project` (which mints each run) and links
changed for `apply_shape`; rollback behaviour under `mark()`/`release()` for `apply_shape` (an arena
edit must undo by truncation); the fold's share of the whole call, separated from the copy or
mutation cost the static path pays too. The comparison that matters is the rule-reading overhead
against the cost the operation already pays, not the absolute time.

*Workload.* The shared corpus of §2.5 (flat presence rules, targets, nested depth 1, 8, 64,
wildcard-led, 4096 rules), crossed with subject streams that vary in cardinality and cell valence,
since `copyTopology` cost scales with the reachable topology and the fold cost with the rule count
and these must be told apart. Projection-only masks (`project` accepts masks only, §4.8.3) for the
`project` path; the assignment-bearing subset for `apply_shape`. Headless, under `make`, per the
headless rule.

*Tool.* A probe beside `tools/vql-rank-benchmark.cpp` (or a mode of it) rather than a new harness
style; governance rule 3 requires the data to come from a probe tool, not a hand timing. The corpus
and subjects are generated by the probe, not fixtures, so no fixture regeneration is involved.

*Decision rule, fixed before the run so the result cannot pick its own threshold.*

1. **Correctness gate (not a trade):** each prototype's result must be structurally identical to the
   static path over the whole corpus, by the differential comparison of §4.1. One disagreement ends
   the evaluation for that path.
1. **Cost test:** the owner states, before the probe is read, the acceptable ratio of run-time
   rule-reading overhead to the operation's own cost. This document does not choose it, and no
   figure appears here. If the measured overhead is within it for `project`, the answer to Q3 for
   `project` is yes and P2 proceeds (§4.3 item 4); otherwise `project` of a run-time shape refuses
   by name and P2 stays unbuilt.
1. **`apply_shape` is decided separately,** because its reader may need a new mutation opcode. If a
   reader exists without one, the cost test above applies. If it needs one, that is a new core
   approval request with S2's numbers attached, not something S2 or the P-items authorise.
1. A hot path that allocates where the static path does not (governance rule 3) is a finding the
   owner weighs, not an automatic veto, since `project` mints cells by construction.

#### 7.1.1 Results (2026-12-02, branch `s2spike`, from `5ac2ab1b`)

*What was built, all probe-side, none of it merged.* `tools/vql-shape-probe.cpp` gained `--s2`
(`--s2-filter NAME` runs only the shapes whose name contains NAME). Nothing under `apps/` or `src/`
was edited; the "prototype core edits" of the brief are none.

- **Baseline.** The literal lowered at compile time, `project(##/d.items, { rules })` and
  `apply_shape(##/d.items, { rules })`, compiled and run in the VM. Cycles are the VM's
  `totalCycles()` for the whole query (the subject walk included); fuel is the smallest arena work
  budget under which the run still succeeds (doubling, then bisection), as §2.6 does; wall is the
  median of 11 timed runs after 2 warm-ups, each run made under `mark()` and undone by `release()`
  so every run sees the same arena.
- **Prototype reader.** `foldRules` in the probe reads the rule rank of a held handle on
  `d.vql.rule` (kind, negation, bidirectionality, direction, the `d.vql.dim` edge, the
  `d.vql.target` edge), after the marker and `staleShapeReason` checks `ShapeHolds` makes, and folds
  it as `compileProject` and `compileSemanticShapeCall` fold syntax. It charges one work unit per
  rule read and one more per target read, and counts one cycle per rule read, which is the card H
  rule (§2.6.7, §11.3), so the fold is priced as P2 would be priced. `project`: the fold is an
  `EdgeSelection` handed to the unchanged `copyTopology`. `apply_shape`: see 7.1.1.4.
- **What "overhead" is.** A P2 opcode replaces `ProjectTopology` one for one, so a run-time call
  costs the static program plus the fold. Overhead is the fold alone, and each ratio is fold /
  static program, over the same subjects. The fold's cycles are the rule count (the opcode's own
  cycle is `ProjectTopology`'s). Two stricter denominators are also given for `project`:
  `copyTopology` alone (no VM program around it).

##### 7.1.1.1 Corpus

- **Shapes, `project` (mask only):** presence `+d.p0..` with 1, 8, 64 and 4096 rules; wildcard-led
  negated `{*, !d.p0..}` with 8 and 64; exact `{!*, +d.p0..}` with 8 and 64; bidirectional `~d.p0..`
  with 8 and 64. Nested, target, path and computed rules are not in the `project` corpus because the
  static path refuses them (`project accepts dimension masks`, and pivot, computed and nested rules
  are not lowered); the prototype refuses a target by the same message, which is the refusal half of
  the correctness gate.
- **Shapes, `apply_shape`:** assignments `+d.p0: "w"..` with 1, 8 and 64 rules, in two families:
  wildcard-led `{*, ...}` (keeps every other link) and masking (no wildcard, so every other link is
  removed).
- **Subjects:** the rank `##/d.items` of N members plus its closing cell, each member carrying
  *valence* leaf links on `d.p0..`. N and valence are (1, 2), (1, 16), (16, 2), (16, 16), (16, 64),
  (256, 16) and (256, 64). "Cells" below is the fixture's subject cells, N x (1 + valence) + 1.
  `copyTopology` cost scales with the reachable topology and the fold with the rule count, and the
  grid tells them apart. `apply_shape` is run at N of 1 and 16 only: its static lowering compares
  every pair of subjects, so its cost grows with N squared and N of 256 would not finish.
- **Not run, for time:** the 4096-rule rows over more than 1,100 subject cells (a run of
  `copyTopology` costs one probe per selected edge per cell, about two seconds at 273 cells), and
  `apply_shape` above 64 rules. Both are deterministic in cycles, and the cycle ratio only falls as
  cells grow (static cycles 4,147 at N of 256, so 4096 rules is 0.99 there).
- **Exclusion (§11.1):** a case is excluded when rules exceed 10 x the subject cells. 8 of 68
  `project` cases and 2 of 30 `apply_shape` cases are excluded and are listed in the tables, not
  scored. Cells are the fixture's subject cells and not the cells the mask copies; reading it the
  other way moves no scored case across the line that matters (below).

##### 7.1.1.2 Correctness gate

Passed for all 68 `project` cases and all 30 `apply_shape` cases, over three runs: the structure the
prototype produced is identical to the static path's by a canonical form that numbers cells in
discovery order and compares text and sorted edges, so cell numbers cannot matter. For `project` it
is the copy of every subject; for `apply_shape` it is the whole reachable structure from the rank
after the mutation. (An earlier run disagreed on every wildcard-led `apply_shape` row; the cause was
the probe, which skipped the rank's closing cell, and it is fixed. The figures below are from after
the fix.) Cycles and fuel were identical across the three runs on every case; only wall time moved.

##### 7.1.1.3 `project`: figures

All 68 cases, one row each, in the order run. Ratios are fold / static. Wall is the median of three
full runs; the machine's load average ran from 1.6 to 35 during the series.

| shape                     |   n | valence | rules | cells | cycles static / fold |  ratio | fuel static / fold | ratio | us static / fold | ratio | scored   |
| ------------------------- | --: | ------: | ----: | ----: | -------------------- | -----: | ------------------ | ----: | ---------------- | ----: | -------- |
| presence k=1              |   1 |       2 |     1 |     4 | 67 / 1               |  0.015 | 38 / 1             | 0.026 | 102 / 0.4        | 0.004 | scored   |
| presence k=1              |   1 |      16 |     1 |    18 | 67 / 1               |  0.015 | 38 / 1             | 0.026 | 100 / 0.4        | 0.004 | scored   |
| presence k=1              |  16 |       2 |     1 |    49 | 307 / 1              |  0.003 | 248 / 1            | 0.004 | 419 / 0.3        | 0.001 | scored   |
| presence k=1              |  16 |      16 |     1 |   273 | 307 / 1              |  0.003 | 248 / 1            | 0.004 | 426 / 0.3        | 0.001 | scored   |
| presence k=1              |  16 |      64 |     1 |  1041 | 307 / 1              |  0.003 | 248 / 1            | 0.004 | 439 / 0.4        | 0.001 | scored   |
| presence k=1              | 256 |      16 |     1 |  4353 | 4147 / 1             |  0.000 | 3608 / 1           | 0.000 | 6049 / 0.4       | 0.000 | scored   |
| presence k=1              | 256 |      64 |     1 | 16641 | 4147 / 1             |  0.000 | 3608 / 1           | 0.000 | 6038 / 0.3       | 0.000 | scored   |
| presence k=8              |   1 |       2 |     8 |     4 | 67 / 8               |  0.119 | 69 / 8             | 0.116 | 94 / 1.9         | 0.021 | scored   |
| presence k=8              |   1 |      16 |     8 |    18 | 67 / 8               |  0.119 | 129 / 8            | 0.062 | 109 / 2.0        | 0.018 | scored   |
| presence k=8              |  16 |       2 |     8 |    49 | 307 / 8              |  0.026 | 639 / 8            | 0.013 | 489 / 2.0        | 0.004 | scored   |
| presence k=8              |  16 |      16 |     8 |   273 | 307 / 8              |  0.026 | 1599 / 8           | 0.005 | 538 / 1.8        | 0.003 | scored   |
| presence k=8              |  16 |      64 |     8 |  1041 | 307 / 8              |  0.026 | 1599 / 8           | 0.005 | 513 / 1.8        | 0.003 | scored   |
| presence k=8              | 256 |      16 |     8 |  4353 | 4147 / 8             |  0.002 | 25119 / 8          | 0.000 | 7383 / 1.9       | 0.000 | scored   |
| presence k=8              | 256 |      64 |     8 | 16641 | 4147 / 8             |  0.002 | 25119 / 8          | 0.000 | 7300 / 2.0       | 0.000 | scored   |
| presence k=64             |   1 |       2 |    64 |     4 | 67 / 64              |  0.955 | 293 / 64           | 0.218 | 144 / 14.5       | 0.101 | excluded |
| presence k=64             |   1 |      16 |    64 |    18 | 67 / 64              |  0.955 | 1217 / 64          | 0.053 | 228 / 13.3       | 0.058 | scored   |
| presence k=64             |  16 |       2 |    64 |    49 | 307 / 64             |  0.208 | 3383 / 64          | 0.019 | 666 / 13.4       | 0.020 | scored   |
| presence k=64             |  16 |      16 |    64 |   273 | 307 / 64             |  0.208 | 18167 / 64         | 0.004 | 1863 / 14.5      | 0.008 | scored   |
| presence k=64             |  16 |      64 |    64 |  1041 | 307 / 64             |  0.208 | 68855 / 64         | 0.001 | 5405 / 14.6      | 0.003 | scored   |
| presence k=64             | 256 |      16 |    64 |  4353 | 4147 / 64            |  0.015 | 289367 / 64        | 0.000 | 26580 / 14.5     | 0.001 | scored   |
| presence k=64             | 256 |      64 |    64 | 16641 | 4147 / 64            |  0.015 | 1100375 / 64       | 0.000 | 88866 / 14.6     | 0.000 | scored   |
| presence k=4096           |   1 |       2 |  4096 |     4 | 67 / 4096            | 61.134 | 16421 / 4096       | 0.249 | 31719 / 3619.4   | 0.114 | excluded |
| presence k=4096           |   1 |      16 |  4096 |    18 | 67 / 4096            | 61.134 | 73793 / 4096       | 0.056 | 129829 / 3498.7  | 0.027 | excluded |
| presence k=4096           |  16 |       2 |  4096 |    49 | 307 / 4096           | 13.342 | 200951 / 4096      | 0.020 | 342363 / 3736.6  | 0.011 | excluded |
| presence k=4096           |  16 |      16 |  4096 |   273 | 307 / 4096           | 13.342 | 1118903 / 4096     | 0.004 | 1916210 / 3473.5 | 0.002 | excluded |
| presence k=4096           |  16 |      64 |  4096 |  1041 | 307 / 4096           | 13.342 | 4266167 / 4096     | 0.001 | 8215510 / 3752.4 | 0.000 | scored   |
| wildcard-led negated k=8  |   1 |       2 |     9 |     4 | 67 / 9               |  0.134 | 867 / 9            | 0.010 | 246 / 1.8        | 0.008 | scored   |
| wildcard-led negated k=8  |   1 |      16 |     9 |    18 | 67 / 9               |  0.134 | 949 / 9            | 0.009 | 257 / 1.9        | 0.007 | scored   |
| wildcard-led negated k=8  |  16 |       2 |     9 |    49 | 307 / 9              |  0.029 | 1077 / 9           | 0.008 | 586 / 2.1        | 0.004 | scored   |
| wildcard-led negated k=8  |  16 |      16 |     9 |   273 | 307 / 9              |  0.029 | 1969 / 9           | 0.005 | 649 / 1.9        | 0.003 | scored   |
| wildcard-led negated k=8  |  16 |      64 |     9 |  1041 | 307 / 9              |  0.029 | 6769 / 9           | 0.001 | 1436 / 1.9       | 0.001 | scored   |
| wildcard-led negated k=8  | 256 |      16 |     9 |  4353 | 4147 / 9             |  0.002 | 18289 / 9          | 0.000 | 7796 / 2.1       | 0.000 | scored   |
| wildcard-led negated k=8  | 256 |      64 |     9 | 16641 | 4147 / 9             |  0.002 | 92209 / 9          | 0.000 | 19659 / 2.1      | 0.000 | scored   |
| exact {!\*, +...} k=8     |   1 |       2 |     9 |     4 | 67 / 9               |  0.134 | 69 / 9             | 0.130 | 94 / 1.9         | 0.020 | scored   |
| exact {!\*, +...} k=8     |   1 |      16 |     9 |    18 | 67 / 9               |  0.134 | 129 / 9            | 0.070 | 98 / 1.9         | 0.019 | scored   |
| exact {!\*, +...} k=8     |  16 |       2 |     9 |    49 | 307 / 9              |  0.029 | 639 / 9            | 0.014 | 441 / 1.9        | 0.004 | scored   |
| exact {!\*, +...} k=8     |  16 |      16 |     9 |   273 | 307 / 9              |  0.029 | 1599 / 9           | 0.006 | 506 / 1.9        | 0.004 | scored   |
| exact {!\*, +...} k=8     |  16 |      64 |     9 |  1041 | 307 / 9              |  0.029 | 1599 / 9           | 0.006 | 509 / 1.9        | 0.004 | scored   |
| exact {!\*, +...} k=8     | 256 |      16 |     9 |  4353 | 4147 / 9             |  0.002 | 25119 / 9          | 0.000 | 7477 / 2.1       | 0.000 | scored   |
| exact {!\*, +...} k=8     | 256 |      64 |     9 | 16641 | 4147 / 9             |  0.002 | 25119 / 9          | 0.000 | 7479 / 1.9       | 0.000 | scored   |
| bidirectional k=8         |   1 |       2 |     8 |     4 | 67 / 8               |  0.119 | 101 / 8            | 0.079 | 99 / 1.9         | 0.019 | scored   |
| bidirectional k=8         |   1 |      16 |     8 |    18 | 67 / 8               |  0.119 | 209 / 8            | 0.038 | 106 / 1.9        | 0.018 | scored   |
| bidirectional k=8         |  16 |       2 |     8 |    49 | 307 / 8              |  0.026 | 1031 / 8           | 0.008 | 462 / 2.1        | 0.005 | scored   |
| bidirectional k=8         |  16 |      16 |     8 |   273 | 307 / 8              |  0.026 | 2759 / 8           | 0.003 | 565 / 1.9        | 0.003 | scored   |
| bidirectional k=8         |  16 |      64 |     8 |  1041 | 307 / 8              |  0.026 | 2759 / 8           | 0.003 | 556 / 1.9        | 0.003 | scored   |
| bidirectional k=8         | 256 |      16 |     8 |  4353 | 4147 / 8             |  0.002 | 43559 / 8          | 0.000 | 7941 / 1.9       | 0.000 | scored   |
| bidirectional k=8         | 256 |      64 |     8 | 16641 | 4147 / 8             |  0.002 | 43559 / 8          | 0.000 | 7831 / 1.9       | 0.000 | scored   |
| wildcard-led negated k=64 |   1 |       2 |    65 |     4 | 67 / 65              |  0.970 | 1539 / 65          | 0.042 | 380 / 13.5       | 0.035 | excluded |
| wildcard-led negated k=64 |   1 |      16 |    65 |    18 | 67 / 65              |  0.970 | 1553 / 65          | 0.042 | 380 / 13.9       | 0.037 | scored   |
| wildcard-led negated k=64 |  16 |       2 |    65 |    49 | 307 / 65             |  0.212 | 1749 / 65          | 0.037 | 713 / 13.2       | 0.018 | scored   |
| wildcard-led negated k=64 |  16 |      16 |    65 |   273 | 307 / 65             |  0.212 | 1973 / 65          | 0.033 | 742 / 13.6       | 0.018 | scored   |
| wildcard-led negated k=64 |  16 |      64 |    65 |  1041 | 307 / 65             |  0.212 | 2741 / 65          | 0.024 | 824 / 13.4       | 0.016 | scored   |
| wildcard-led negated k=64 | 256 |      16 |    65 |  4353 | 4147 / 65            |  0.016 | 8693 / 65          | 0.007 | 6452 / 13.6      | 0.002 | scored   |
| wildcard-led negated k=64 | 256 |      64 |    65 | 16641 | 4147 / 65            |  0.016 | 20981 / 65         | 0.003 | 8199 / 14.7      | 0.002 | scored   |
| exact {!\*, +...} k=64    |   1 |       2 |    65 |     4 | 67 / 65              |  0.970 | 293 / 65           | 0.222 | 142 / 13.6       | 0.096 | excluded |
| exact {!\*, +...} k=64    |   1 |      16 |    65 |    18 | 67 / 65              |  0.970 | 1217 / 65          | 0.053 | 206 / 13.5       | 0.066 | scored   |
| exact {!\*, +...} k=64    |  16 |       2 |    65 |    49 | 307 / 65             |  0.212 | 3383 / 65          | 0.019 | 729 / 13.2       | 0.018 | scored   |
| exact {!\*, +...} k=64    |  16 |      16 |    65 |   273 | 307 / 65             |  0.212 | 18167 / 65         | 0.004 | 1794 / 14.1      | 0.008 | scored   |
| exact {!\*, +...} k=64    |  16 |      64 |    65 |  1041 | 307 / 65             |  0.212 | 68855 / 65         | 0.001 | 5624 / 13.3      | 0.002 | scored   |
| exact {!\*, +...} k=64    | 256 |      16 |    65 |  4353 | 4147 / 65            |  0.016 | 289367 / 65        | 0.000 | 26670 / 13.1     | 0.000 | scored   |
| exact {!\*, +...} k=64    | 256 |      64 |    65 | 16641 | 4147 / 65            |  0.016 | 1100375 / 65       | 0.000 | 87896 / 13.5     | 0.000 | scored   |
| bidirectional k=64        |   1 |       2 |    64 |     4 | 67 / 64              |  0.955 | 549 / 64           | 0.117 | 194 / 16.8       | 0.087 | excluded |
| bidirectional k=64        |   1 |      16 |    64 |    18 | 67 / 64              |  0.955 | 2369 / 64          | 0.027 | 333 / 16.6       | 0.050 | scored   |
| bidirectional k=64        |  16 |       2 |    64 |    49 | 307 / 64             |  0.208 | 6519 / 64          | 0.010 | 951 / 18.4       | 0.019 | scored   |
| bidirectional k=64        |  16 |      16 |    64 |   273 | 307 / 64             |  0.208 | 35639 / 64         | 0.002 | 2899 / 16.6      | 0.006 | scored   |
| bidirectional k=64        |  16 |      64 |    64 |  1041 | 307 / 64             |  0.208 | 135479 / 64        | 0.000 | 10366 / 18.4     | 0.002 | scored   |
| bidirectional k=64        | 256 |      16 |    64 |  4353 | 4147 / 64            |  0.015 | 567959 / 64        | 0.000 | 46173 / 16.5     | 0.000 | scored   |
| bidirectional k=64        | 256 |      64 |    64 | 16641 | 4147 / 64            |  0.015 | 2165399 / 64       | 0.000 | 161861 / 18.3    | 0.000 | scored   |

| measure                                 | median |  worst | scored cases |
| --------------------------------------- | -----: | -----: | -----------: |
| cycles, fold / static program (primary) | 0.0293 | 13.342 |           60 |
| arena fuel, fold / static program       | 0.0043 | 0.1304 |           60 |
| wall, fold / static program (check)     | 0.0034 | 0.0655 |           60 |
| arena fuel, fold / `copyTopology` alone | 0.0059 | 0.2250 |           60 |
| wall, fold / `copyTopology` alone       | 0.0145 | 0.8115 |           60 |

Excluded cases (8, not scored): presence 64 rules at 4 cells; presence 4096 rules at 4, 18, 49 and
273 cells; wildcard-led negated, exact and bidirectional 64 rules at 4 cells. Their cycle ratios run
to 61.1 and their fuel ratios to 0.25, which is the case the exclusion exists for.

Reading the worst cases. The scored worst by cycles is **one** case, presence with 4096 rules over
1,041 cells (16 members of valence 64): 4,096 cycles of fold against 307 cycles of static program,
13.3, while the same case is 0.001 by fuel and 0.000 by wall. The next worst by cycles is 0.97 (a
64-rule shape over 18 cells). The reason is in the denominator: `ProjectTopology` is one VM cycle
whatever it copies, so the program's cycles measure the subject walk and not the copy (here, 16
subjects copying 1,041 cells cost 4,266,167 work units and 307 cycles), and card H made the fold
charge a cycle per rule. A fold of R rules is within the bound in cycles when R is no more than the
static program's cycles: about 60 for one subject, about 300 for 16, about 4,100 for 256.

Cells minted per call are the copy's, and the same in both paths (the gate compares them): 33 for 16
subjects with one selected edge, 513 for 256, and so on up to 16,641 for a wildcard-led copy of 256
members of valence 64. The fold itself mints none. Arena bytes were not measured separately: a cell
slot is 32 bytes plus 12 per dimension (AGENTS.md), so bytes follow from the cell count. The fold
allocates, which the static path does not do at run time (it folded at compile time): an
`EdgeSelection` of up to R entries and, for `apply_shape`, a mask table of the same order; this is
the case of §7.1 rule 4 and is not on a render path.

Rollback: `release()` after a static run restored the subjects' structure and the cell count exactly
in every case, for both operations.

##### 7.1.1.4 `apply_shape`: the mutation-time reader, and figures

*The reader, named.* `apply_shape` is lowered by `VQLCompiler::compileSemanticShapeCall`
(`compile_semantic_shape.cpp:103`), which reads the rules from **syntax** (`ShapeLiteral`), folds
the assignments, and emits `VqlMaskLinks` (`executeVqlMaskLinks`, `vortex_vm.cpp:1520`; plan in
`planMaskRemovals` and `planMaskRemovalsFor`, `vortex_vm.cpp:1358` and `1409`) and one `Link` per
assignment. Both opcodes take **fixed-arity operand lists bound when the program is built**: the
mask is `owner, default, (dimension, keep)...`, and the dimension and sign of a `Link` are
constants. `ShapeHolds` reads the rule rank at run time, but it is read-only and its reader is
private to `shape_holds.cpp`. So **no existing reader can take a rule cell for a mutation.** A
run-time `apply_shape` needs a new mutation opcode (a variable-arity mask read from a rank, plus
assignment links), or a Vortex loop that cannot express the mask half, since masks do not compose
rule by rule. Under §7.1 item 3 that is a new core approval request, not something S2 or P2
authorises, and this spike did not build it.

*What was measured anyway.* The reader's cost is the same fold, so it was priced with a probe-side
emulation: after the fold, the probe applies the mask by `unlink` and the assignments by `link` over
the public arena API (not the opcode), boxing each target per subject as `VqlBoxScalar` does. The
static program is the real `apply_shape`. The emulation omits the static path's pairwise collision
check between subjects. That check is quadratic in the subject count and dominates the static
program at N of 16, so the N of 1 rows, where it is small, are the conservative ones (worst 0.016);
a real opcode that did the check in C++ would shrink the denominator at N of 16 and the ratios there
would rise, by an amount this spike did not measure.

| shape                     |   n | valence | rules | cells | cycles static / fold | ratio | fuel static / fold | ratio | us static / fold | ratio | scored   |
| ------------------------- | --: | ------: | ----: | ----: | -------------------- | ----: | ------------------ | ----: | ---------------- | ----: | -------- |
| assign, wildcard-led k=1  |   1 |       2 |     2 |     4 | 188 / 2              | 0.011 | 653 / 3            | 0.005 | 286 / 0.6        | 0.002 | scored   |
| assign, wildcard-led k=1  |   1 |      16 |     2 |    18 | 188 / 2              | 0.011 | 681 / 3            | 0.004 | 273 / 0.5        | 0.002 | scored   |
| assign, wildcard-led k=1  |  16 |       2 |     2 |    49 | 4238 / 2             | 0.000 | 14393 / 3          | 0.000 | 6771 / 0.5       | 0.000 | scored   |
| assign, wildcard-led k=1  |  16 |      16 |     2 |   273 | 4238 / 2             | 0.000 | 14841 / 3          | 0.000 | 6708 / 0.5       | 0.000 | scored   |
| assign, wildcard-led k=1  |  16 |      64 |     2 |  1041 | 4238 / 2             | 0.000 | 16377 / 3          | 0.000 | 7095 / 0.5       | 0.000 | scored   |
| assign, masking k=1       |   1 |       2 |     1 |     4 | 188 / 1              | 0.005 | 652 / 2            | 0.003 | 276 / 0.4        | 0.001 | scored   |
| assign, masking k=1       |   1 |      16 |     1 |    18 | 188 / 1              | 0.005 | 680 / 2            | 0.003 | 273 / 0.4        | 0.001 | scored   |
| assign, masking k=1       |  16 |       2 |     1 |    49 | 4238 / 1             | 0.000 | 14377 / 2          | 0.000 | 6636 / 0.4       | 0.000 | scored   |
| assign, masking k=1       |  16 |      16 |     1 |   273 | 4238 / 1             | 0.000 | 14825 / 2          | 0.000 | 6590 / 0.5       | 0.000 | scored   |
| assign, masking k=1       |  16 |      64 |     1 |  1041 | 4238 / 1             | 0.000 | 16361 / 2          | 0.000 | 7117 / 0.4       | 0.000 | scored   |
| assign, wildcard-led k=8  |   1 |       2 |     9 |     4 | 615 / 9              | 0.015 | 1948 / 17          | 0.009 | 973 / 2.4        | 0.002 | scored   |
| assign, wildcard-led k=8  |   1 |      16 |     9 |    18 | 615 / 9              | 0.015 | 1976 / 17          | 0.009 | 979 / 2.4        | 0.002 | scored   |
| assign, wildcard-led k=8  |  16 |       2 |     9 |    49 | 23565 / 9            | 0.000 | 47398 / 17         | 0.000 | 40080 / 2.4      | 0.000 | scored   |
| assign, wildcard-led k=8  |  16 |      16 |     9 |   273 | 23565 / 9            | 0.000 | 47846 / 17         | 0.000 | 39174 / 2.4      | 0.000 | scored   |
| assign, wildcard-led k=8  |  16 |      64 |     9 |  1041 | 23565 / 9            | 0.000 | 49382 / 17         | 0.000 | 40059 / 2.4      | 0.000 | scored   |
| assign, masking k=8       |   1 |       2 |     8 |     4 | 615 / 8              | 0.013 | 1947 / 16          | 0.008 | 994 / 2.3        | 0.002 | scored   |
| assign, masking k=8       |   1 |      16 |     8 |    18 | 615 / 8              | 0.013 | 1975 / 16          | 0.008 | 995 / 2.5        | 0.002 | scored   |
| assign, masking k=8       |  16 |       2 |     8 |    49 | 23565 / 8            | 0.000 | 47382 / 16         | 0.000 | 40090 / 2.3      | 0.000 | scored   |
| assign, masking k=8       |  16 |      16 |     8 |   273 | 23565 / 8            | 0.000 | 47830 / 16         | 0.000 | 39564 / 2.3      | 0.000 | scored   |
| assign, masking k=8       |  16 |      64 |     8 |  1041 | 23565 / 8            | 0.000 | 49366 / 16         | 0.000 | 40275 / 2.6      | 0.000 | scored   |
| assign, wildcard-led k=64 |   1 |       2 |    65 |     4 | 4031 / 65            | 0.016 | 12308 / 129        | 0.010 | 6768 / 20.7      | 0.003 | excluded |
| assign, wildcard-led k=64 |   1 |      16 |    65 |    18 | 4031 / 65            | 0.016 | 12336 / 129        | 0.010 | 6677 / 21.0      | 0.003 | scored   |
| assign, wildcard-led k=64 |  16 |       2 |    65 |    49 | 178181 / 65          | 0.000 | 311438 / 129       | 0.000 | 291763 / 20.7    | 0.000 | scored   |
| assign, wildcard-led k=64 |  16 |      16 |    65 |   273 | 178181 / 65          | 0.000 | 311886 / 129       | 0.000 | 296345 / 20.9    | 0.000 | scored   |
| assign, wildcard-led k=64 |  16 |      64 |    65 |  1041 | 178181 / 65          | 0.000 | 313422 / 129       | 0.000 | 293208 / 20.9    | 0.000 | scored   |
| assign, masking k=64      |   1 |       2 |    64 |     4 | 4031 / 64            | 0.016 | 12307 / 128        | 0.010 | 6573 / 20.4      | 0.003 | excluded |
| assign, masking k=64      |   1 |      16 |    64 |    18 | 4031 / 64            | 0.016 | 12335 / 128        | 0.010 | 6483 / 19.8      | 0.003 | scored   |
| assign, masking k=64      |  16 |       2 |    64 |    49 | 178181 / 64          | 0.000 | 311422 / 128       | 0.000 | 293872 / 20.6    | 0.000 | scored   |
| assign, masking k=64      |  16 |      16 |    64 |   273 | 178181 / 64          | 0.000 | 311870 / 128       | 0.000 | 290655 / 21.0    | 0.000 | scored   |
| assign, masking k=64      |  16 |      64 |    64 |  1041 | 178181 / 64          | 0.000 | 313406 / 128       | 0.000 | 293466 / 20.7    | 0.000 | scored   |

| measure                                 | median |  worst | scored cases |
| --------------------------------------- | -----: | -----: | -----------: |
| cycles, fold / static program (primary) | 0.0004 | 0.0161 |           28 |
| arena fuel, fold / static program       | 0.0004 | 0.0105 |           28 |
| wall, fold / static program (check)     | 0.0001 | 0.0031 |           28 |

The 2 excluded cases (64 rules over 4 cells) are 0.016, 0.010 and 0.003, the same as the scored
64-rule rows. Links changed per call are N + 1 times the assignment count (every cell of the rank,
the closing cell included); the rollback check passed on every case.

##### 7.1.1.5 Verdict against the rule of §7.1 and the ratio of §11.1

1. **Correctness gate: passed** for both paths on every case.
1. **`project`, cost test.** Median at most 0.25: **passes** on every measure (cycles 0.029, fuel
   0.004, wall 0.003). Worst case at most 1.0: **passes on arena fuel (0.130) and wall (0.066)**,
   and on both stricter denominators (0.225, 0.81), and **fails on VM cycles at one scored case**
   (4096 rules over 1,041 cells, 13.3; every other scored case is 0.97 or less). Read literally,
   with cycles as the primary measure, the worst-case bound is not met and §7.1 says `project` of a
   run-time shape then refuses by name and P2 stays unbuilt. The failure is of the cycle charge and
   not of the work: that case spends 0.1 percent of the operation's fuel on the fold. So S2 supports
   P2 for `project` on cost, and the owner has to choose between three ways to square it with the
   ruling. (a) Read the rule as met, since the cycle model charges `ProjectTopology` one cycle
   whatever it copies. (b) Keep the ruling as written and give P2 a rule-count ceiling, from the
   table: a fold within the bound in cycles needs no more rules than the static program's cycles,
   which is about 60 for one subject. A setting for it would be a new knob. (c) Have P2 charge the
   copy in cycles as it charges the fold, which makes the two comparable; that changes the cost
   model of an existing opcode and is a core change with its own approval. S2 recommends (a) with
   (b) as the fallback. It does not choose.
1. **`apply_shape`.** The cost is not the obstacle: median 0.0004 and worst 0.016 in cycles, 0.0105
   in fuel, 0.003 in wall, all far inside the bounds, though over a corpus of at most 64 rules and
   16 subjects. The obstacle is the one §7.1 anticipated: there is no reader that can take a rule
   cell, so run-time `apply_shape` needs a new mutation opcode. That is a core approval request, and
   this section is the numbers to attach to it. It is not built.
1. **Caveats.** The fold's work charge is the probe's (one unit per rule and per target), the
   `ShapeHolds` precedent and not a measured property of an existing reader; the wall figures are
   measured and are the check on it (0.2 microseconds a rule at 64 rules and 0.9 at 4096, because
   the probe's fold erases from vectors, which is quadratic in distinct dimensions and which a real
   reader would not do). A real P2 reader also pays the handle's marker and witness checks, which
   the probe includes but which charge nothing. Wall figures ran under a load average of 1.6 to 35
   and moved about 10 percent between runs; cycles, fuel, gate and rollback did not move.

The data is in `.logs/w1/s2/` (`run1..3.tsv` for `project`, `apply1..3.tsv` for `apply_shape`);
reproduce with `make vql-shape-probe && build/vql-shape-probe --s2 --repeats 11`.

### 7.2 Card W1: close the copied-by-value witness hole for views

*Problem.* Gate O records it as open: "a handle copied by value without its witnesses is unchecked"
(`vm-restoration-coordinator-plan.md` l.~570); `D4b-spike.md` l.~156-159 gives the mechanism (an
integer naming a cell passes `contains()` after number reuse) and notes the same-arena
different-engine case works only because the marker is found. The gate-O reviewer argued no
reachable program needs an in-graph epoch read; the owner's ruling is that the hole is closed
anyway.

*Scope.* Views only: the consumers `viewOfStream` and `planViewStep` (`compile_view_steps.cpp`)
verify the handle's `d.vql.epoch` witness in-graph (`EpochOfCell`, already in the enum) and refuse
by name when it is absent or stale, so a handle copied without the witness rank refuses instead of
reading whatever sits at that number. VQL-only: no new opcode, no layout change.

*Price.* The view dispatch is pinned at about 57 ops per step site (pin 60,
`vm-restoration-coordinator-plan.md` l.~565); the check adds a read and a branch per site, so the
pin must be re-measured and re-pinned in the same commit, not assumed. Programs that read the
witness use `EpochOfCell`, so they are mesh-impure; views over run-time sources already are, so the
sealed-artifact surface does not change. Estimate: M (compiler emission plus the refusal tests and
the re-pin).

*Acceptance.* A handle minted, then copied by value (integer round-trip through `IntOfCell`/
`CellOfInt`, and a cell copy that omits the rank), refuses by name at the step; a released-and-
reused cell number refuses; a legitimately minted handle runs with no behaviour change; the op-count
pin reports the new figure.

### 7.3 Card W2: the same for shapes

*Scope.* The shape half of D3. The handle wrap step writes `d.vql.epoch` on every shape handle
(`view_cells.cpp:22`, as gate P did for views), and every run-time reader requires the rank:
`ShapeHolds` and `ShapeProject` refuse by name on a handle that lacks it, and a nested target's
shape cell is checked at each level so a witness-less inner shape cannot be smuggled under a valid
outer one.

*Why its own card.* P1's text already says it fails by name on a stale witness, so a reader that
checks one is part of P1. W2 is the part P1 does not cover: that the witness is *required* (absent
means refuse, not treat-as-unwitnessed), that the wrap step writes it for every handle including
those minted by compile-time `registerShape` (`compile_shape_value.cpp:93`), and the negative tests.
Keeping it separate lets W1 land first and lets W2 be accepted on tests that do not depend on P1's
fold being right.

*Price.* Estimate: S to M. Depends on P1's opcode existing for the opcode-side check; the wrap-step
half can land before it. Static shapes are unaffected (D4). Acceptance mirrors W1: copied-by-value
handle, reused number, absent rank and nested witness-less inner shape each refuse by name.

### 7.4 Card RECLAIM: reclaiming the arena cells of dropped shape and view handles

*Problem.* The owner reports that a one-rule shape leaves 7 cells per query, never reclaimed (the
count is the owner's; the footprint test below is what measures it). The session's handle table is
bounded by the handles still named: `publishShapes` keeps only the entries a variable or a result
still names, "bounded by the shapes held rather than by the queries run" (`vql_engine.hpp:117-123`).
The arena is not. A table entry is a number; dropping the entry frees no cell, so the arena grows
linearly in the queries that minted handles. "Unchecked arena growth must be taken seriously"
(owner): the bounded-rate tests of today assert the rate of growth per query, which a long session
still pays without limit. RP2 adds a third handle kind (a path cell with its step rank, marker and
witness) to the same problem, so it is cheaper to fix before RP2 reaches a user than after.

*What exists, read from the code.*

- Every query already runs in a program area. `ProgramArea` takes a mark when the program is
  compiled, releases it afterwards (`release()` truncates every cell minted under the mark), and
  re-mints the cells the result and the session's bindings still name through `CopyOut`
  (`execution.cpp:40-228`, `arena_copy_out.hpp:75-130`). A handle's view is carried with it and its
  box rewritten (`execution.cpp:104-170`). The `replaced` map then re-keys the shape table
  (`execution.cpp:540-552`). So the *nursery* is already collected per query, and a handle that dies
  with its query costs nothing.
- Two things escape it. (1) A handle that survives a query (bound by `let`, or returned) is
  re-minted *above* everything older. When a later query drops the binding, its cells sit mid-arena
  and no mark spans them, so nothing truncates them. (2) `retain()` keeps the whole program
  (`execution.cpp:150-157`, `:203-210`) when the run named a dimension, wrote an older cell, or
  `CopyOut` refused (a runtime object, a proxy, a quote, a handle-valued cell, a view whose source
  the program minted). Every cell of a retained program stays, handles included, with no later
  chance of release.
- Release is a tail operation. `release(mark)` truncates everything above the mark and is refused
  unless the mark is the innermost (`arena_manifold.hpp:868-881`, `MarkRefusal`). A cell below a
  later live cell cannot be freed on its own. `compact()` does not help: it "moves runs, never
  cells" and reclaims dead link runs only (`arena_manifold.hpp:936-941`, and the epoch comment at
  `:908-911`); it is refused while any mark is outstanding (`ArenaRefusal::MarksOutstanding`,
  `arena_manifold.hpp:260`). Cell numbers are dense indices, so a free list would reuse a number
  without advancing the epoch, and the epoch witness (`epochOfCell`, `:913`) would then validate a
  stale handle; that is why reuse is refused below.
- R8 is not in the way: arena cells append no operation, so reclaiming them touches no store, no
  permascroll and no activity walk. A promoted cell (`promote()`) is a copy in the store and is
  untouched.
- A session-long mark is not available as a trick. `discard()` clears the undo trail only when the
  last mark is gone (`arena_manifold.cpp:2541-2555`), so a mark held for the whole session would
  make the trail record every write to an older cell for as long as the session runs: the same
  linear growth, moved from cells to journal entries, and `compact()` refused throughout.

*Options, each priced.*

| option                                              | what it does                                                                                                                                                                                                                 | bounds                                      | price and objection                                                                                                                                                                                                                                           |
| --------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| A. Per-query release or truncation                  | What `ProgramArea` already does.                                                                                                                                                                                             | handles that die with their query           | Nothing to build. Does not touch the two escapes above. Not a fix by itself.                                                                                                                                                                                  |
| B. A mark taken around a query                      | The same mark under another name.                                                                                                                                                                                            | as A                                        | Refused as a duplicate of A. A mark that outlives the query is the session-long mark above.                                                                                                                                                                   |
| C. Reachability collection from the session's roots | At a query boundary (no mark outstanding), take the roots: session variables, the shape and view tables, `d.vql.via` boxes (an RP2 shared path), home. Copy what they reach into a fresh arena, swap, and re-key the tables. | the live set, whatever the history          | The one that bounds the footprint. M to L. Needs `CopyOut` generalised from "above a mark" to "from these roots" and an arena swap; the swap advances the epoch (`replacedBy`), so every old witness fails by name, as designed. Cost O(live) per collection. |
| D. Generational arenas                              | A second arena for handles, so dead ones are whole-arena garbage.                                                                                                                                                            | handle cells only                           | L. A handle spanning two arenas contradicts Q6 (session-local, one arena) and D3's single witness. Refused unless C proves too slow.                                                                                                                          |
| E. Intern the handle (hash-consing)                 | Mint a shape or path once per canonical content: a repeated query finds its handle instead of minting.                                                                                                                       | repeated queries; distinct shapes unbounded | S, VQL-only, no core change. Sound because a shape handle is immutable and by-value (D2, Q5). A path is immutable too. A view is keyed by (source, shape). It bounds the common REPL loop, not a stream of distinct shapes.                                   |
| F. Free-list cell reuse                             | Reuse a dead cell's number.                                                                                                                                                                                                  | nothing safely                              | Refused. Reuse without an epoch bump lets `epochOfCell` validate a stale handle, the hole W1 and W2 close.                                                                                                                                                    |

*Scope.* Every handle kind the session keeps: dynamic views (`view_cells`), first-class shapes
(`shape_cells`, SHAPECELLS), lenses when V6 gives them a home, and RP2 path handles. The collector
treats a handle by its marker and its roots (the box in `d.vql.via`, the view a view handle names),
so a new kind registers its root-following in one place. Compiled-program cells that `retain()`
keeps are in scope too: they are the second escape, and C collects them when nothing the session
holds reaches them.

*Stages.*

1. **R0, the footprint test (S, no approval).** Red first, as the test the other stages must turn
   green; see Tests.
1. **R-E, interning (S, VQL-only, no core approval by the V1 to V3 precedent).** Keyed on canonical
   content; a witness-checked hit; a miss mints as today.
1. **R-C, collection (M to L, core-adjacent).** The roots protocol, `CopyOut` from roots, the swap
   and re-key, and the trigger.

*Tests.* A bounded-footprint test replaces today's bounded-rate tests. Rate tests assert that one
query adds at most k cells; they pass while a session of a million queries grows without limit. The
footprint test runs N queries (N large enough that linear growth is unmistakable, for example the
ceiling in P3 times ten), each minting and then dropping a one-rule shape, a view, a lens-free path
handle (once RP2 lands) and a nested shape, and asserts that `arena.liveCells()` after the last
collection is within a constant of the live set's size, independent of N. Variants: handles kept and
dropped alternately; a retained program (a query that names a dimension); a handle carried across a
collection (its witness fails by name if copied by number, passes if re-keyed); two sessions on one
engine; a collection mid-script. Headless, in `xuzz_test`, per the headless rule. The rate tests
stay as the per-query regression check; they are no longer the bound.

*Approvals, each separate and PENDING.*

1. R-E, interning: VQL-only; asked as an owner decision because it changes what "mint" means for a
   repeated query (one handle, not two).
1. `CopyOut` generalised to a root set with no floor mark (`arena_copy_out.*`, core).
1. An arena swap entry point that advances the epoch and keeps every `CellRef` the caller re-keys
   (`ArenaManifold`, core); the existing assignment already advances it
   (`arena_manifold.hpp:885-890`), so the question is whether the swap is exposed as a named, tested
   operation.
1. The trigger setting (cells before a collection, or a growth factor) as a `defaultSettingSpecs()`
   entry (config; `AGENTS.md` says adding one "is easy to skip").
1. Where a collection may run: only at a query boundary with no mark outstanding; refused inside a
   script mid-statement or a `watch`. A rule, not code, but it limits the feature and is the owner's
   to confirm.

*Status (2026-11-20, sixth and seventh rounds, §6.1.3).* R0 and R-E are built, on branch
`shapewalk`; R-C is not. R-E interns in `VQLCompiler::registerShape`, against the session's own
handle table (no second index): a shape whose cells follow from its text alone (wildcard, pivot and
dimension rules with no target, a literal target, or a nested shape that is itself so) reuses an
equal held handle whose witness still holds. A computed or late target, a name, a computed rule and
a Binding mint are not interned, because the cells or the compile-time table hold something the text
does not. Views are not interned.

*Status (2026-12-02, card RECLAIM-C, branch `reclaim`).* R-C is built. What it does, and where it
differs from the plan above, in order.

- **Where.** `ArenaManifold::reclaim` (`arena_manifold.cpp`) is the swap: it builds fresh cell,
  link, content and scratch storage from what the roots reach and swaps it in, so no `CellRef` below
  a floor changes. `VQLEngine::reclaim` (`vql/reclaim.cpp`) is the session half: it names the roots,
  calls the arena, then re-keys what the session keyed by number. `ProgramArea` and `CopyOut` are
  untouched; `CopyOut` was not generalised, because a collection needs no floor mark and no
  description step (it copies in place into storage it owns), which retires approval 2 of the list
  above as unneeded rather than granting it.
- **Roots, as built.** The results of the query that just ran, every variable's cells, every key of
  the handle table (shapes, lenses, computed-view rules) and the roots of every session mount. A
  shape, a path and a view handle's own cells are reached by their links; the two numbers a view
  handle holds in Int64 boxes (its source and its view) are the one reference the arena cannot see,
  so the engine names them while the arena marks (the single place a new handle kind registers its
  root-following, as §7.4 asked). A `d.vql.via` rule target needs no root: P1 links the rule to a
  path cell it owns, so the walk reaches the path through the link and names it to the callback like
  any other path (the test `ARulesOwnPathCellIsReachedAndItsWitnessRefreshed` holds this). A link's
  own dimension cell is reached and renumbered too, since any cell may be a dimension.
- **The floor, and what never moves.** A cell number is a dense index, and the VM, the arena's own
  tables and the host all hold some. The collector therefore renumbers only the tail above a floor
  that is the larger of two things. (1) `ArenaManifold::identityFloor()`: one past the last cell
  that the arena's own structures name (dimensions, space store cells, proxies, quote occurrences,
  shadows of base cells, provenance, the bound-dimension sets, the stores rank tail). (2) The
  session's pin floor: when a query starts and the arena's size is not the size this session left it
  at, someone else minted cells (a host, another session, a retained program), and everything below
  the new size is pinned for good. A query that keeps its program (a dimension named, an older cell
  written, a `CopyOut` refusal, mount roots) never reaches the collection, so the next query pins
  it. What is collectible is therefore exactly what `settle()` re-minted since the last pin: handles
  and results, which is the leak §7.4 measured.
- **Refusals, each by name and changing nothing.** `MarksOutstanding` (a program, a script or a host
  mark is live; not a pin, the next boundary tries again), `WatchesActive` (a subscription holds
  result cells by number; not a pin), `Unmovable` (a reached cell is a runtime object or names one:
  it holds cell numbers as integers; pins) and `LinkedFromOlderCell` (a cell below the floor links
  into the tail, so its owner may hold the number; pins). Pinning is the conservative answer to a
  refusal that would repeat: the arena stops asking, as the footprint stops being bounded only for
  the cells it could not move.
- **Epochs.** The plan said the swap advances the epoch like the existing assignment, failing every
  old witness. Built narrower and stricter: the cells below the first dead or moved cell are the
  very cells they were and keep their epoch, so a witness a host holds on a pinned handle is still
  true; every cell from there up, and every number a dead cell held, is a later epoch (the same run
  `release()` pushes). A held handle is re-witnessed by the session after the move (shapes by
  `refreshShapeWitnesses`, paths by `refreshPathWitnesses`, view handles by rewriting their boxes
  and `refreshViewWitnesses`, the table's and the variables' recorded epochs by taking the moved
  cell's epoch), but only if its witness held *before* the move, so a handle that was already stale
  stays stale and refuses by name.
- **Trigger.** `vql.reclaim.trigger_cells` (default 16384, `defaultReclaimTriggerCells`, a
  `defaultSettingSpecs()` entry read by `VortexHostConfig::fromStore`; positive only, as the other
  ceilings are): the arena is collected at a query boundary once it has grown by that many cells
  above what the last collection kept. The test of the trigger is two integer compares per query;
  the work is O(cells + links) once per trigger, so about one cell-walk per few thousand queries.
- **Measured** (`CollectionShrinksTheFootprintAgainstNoCollection`, 3000 distinct one-rule shapes
  bound and dropped, Release build, loaded machine): no collection 24044 cells; trigger 64, 51
  cells; the default trigger, 7667 cells (the arena at the end of the stream sits anywhere from the
  live set to the trigger above it). Wall time was within noise across the three (about 0.08 ms per
  query, collections included), so the walk is not visible against a query's own cost at these
  sizes. No claim is made for an arena of millions of live cells.
- **Where a collection may not run, as built.** Only in `QueryExecutor::executeVortex` after the
  program is released and the session's tables are published, never inside a script statement, a
  `watch`, or with any mark outstanding. A cell number a host holds from an earlier query and did
  not bind to a variable is not a root: it keeps naming a cell only until the next collection, and
  then names another or none, so its witness (if it has one) fails by name and a plain cell's number
  is simply not the host's any more. That is the owner's to confirm (open question below).
- **Open for the owner.** (a) The default trigger of 16384 makes the behaviour live for every
  session; a host that keeps raw result cells across queries (rather than binding them) must raise
  it or bind them. (b) The prefix scan makes a collection O(all cells), not O(live); an incremental
  collector would need a write barrier on older cells (a core change not made here). (c) The
  `d.vql.via` root waits for P1. (d) A host that mints its own cells between every pair of queries
  (a lens refresh, say) pins everything below each of them, so a session driven that way is bounded
  only above its host's last cell; letting a host register the cells it holds as roots would lift
  that, and is a small API the owner has not been asked for.

*Owner rulings on R-C (2026-12-02) and what landed.*

1. **Collection is on by default; the trigger stays 16384.** The rule for hosts, also written on
   `VQLEngine::beginQuery` and `VortexHost::executeVQL`: a cell number a host keeps between queries
   is valid only until the next collection unless the host bound it to a variable, passed it as
   context, registered it (item 4), or raised `vql.reclaim.trigger_cells`.
1. **Context cells are protected.** The cells a host passes into a query (`contextCells` of
   `VortexHost::executeVQL`, `evaluatePath`, `evaluateStep`, every route reaches
   `QueryExecutor::executeVortex`) keep their numbers. `beginQuery(contextCells)` raises the pin
   floor past the highest of them. Pinned, not rooted: a root would be renumbered under the host's
   `const&` vector. The price is the garbage below the highest context cell, which stays. Tested
   with a context cell that is the result of an earlier query on the same session, churned through
   600 queries past the trigger (`AContextCellFromAnEarlierQueryKeepsItsNumberUnderChurn`), and its
   control (`WithoutTheContextRouteTheSameCellMoves`).
1. **The exception after the swap is accepted as is.** `VQLEngine::reclaim` throws after the swap if
   a view box write or a witness refresh is refused; `executeVortex` then reports an error with the
   arena swapped and the session's tables partly rekeyed. No case reaches it; the owner accepts it
   unchanged.
1. **Host root registration (approved card).** `VQLEngine::registerRoot(cell)` returns
   `std::expected<HostRootId, HostRootRefused>`; `unregisterRoot(id)` returns
   `std::expected<VQLEngine*, HostRootRefused>` (a setter that can refuse); `rootCell(id)` returns
   `std::expected<CellRef, HostRootRefused>`. Refusals by name: `NotACell`, `Unknown`, `Died`. No
   sentinel. A host reaches it as `host.vqlEngine().registerRoot(...)`.
   - **Renumbered, not pinned.** A registered cell is a root: a collection keeps it and what it
     reaches, renumbers it densely, and `rootCell(id)` reads the number it has now. Pinning would
     keep the number valid without a re-read, but a number cannot be kept without keeping the
     arena's size at it (cells are dense, and reusing a freed number is refused, option F): a host
     that mints a cell per query would raise the floor each time and nothing would ever be
     collected, which is the problem the card exists for. The price is a re-read through the id, one
     map lookup.
   - **Registration declares the host done minting.** It moves the session's settled size to the
     present, so the cells minted since the last query are not the pin `beginQuery` would take; any
     of them that is neither registered nor reachable from a registered cell is garbage. A host that
     released cells since (the epoch moved) is not covered: it stays pinned.
   - **A registered cell that dies.** If its cell is released, or its number is reused (its epoch is
     no longer the one recorded), the registration is dead: it roots nothing, `rootCell` answers
     `Died`, and it stays dead (a later cell at that number is never adopted) until
     `unregisterRoot`. Dead is checked on read and at every collection.
   - **Caveat.** A cell below the floor that links into a registered cell above it refuses the
     collection (`LinkedFromOlderCell`) and pins, as for any cell.
   - **Measured** (`RegisteringTheCellsAHostMintsLetsTheSessionCollect`, 300 rounds of a host
     minting a two-cell lens and then a session query minting a distinct shape, trigger 64): cells
     added to the arena, 3000 without registration (every host mint pins what is below it), 71 with
     it.
1. **Settle check, option (c), approved.** `beginQuery` used to compare the cell count only, so a
   host that released k cells and minted k others between queries went unnoticed and a collection
   renumbered its cells. It now compares the size and the arena's release epoch with what the
   session left. The session's own releases are folded in where they happen: `endQuery` and
   `reclaim` record both; `QueryExecutor::executeVortex` calls `leaveQuery()` on every way out (a
   failure and its rollback, a declaration only, a script statement, which is the same function) and
   adopts the epoch only when the query left the size alone; a query that left cells (a kept
   program, a failure part-way) stays unsettled and pins. A release path missed reads as foreign: it
   pins (a leak), and never renumbers a foreign cell. Tests:
   `AForeignReleaseAndRemintOfTheSameSizeIsPinned`,
   `AFailedQueryOfTheSessionsOwnIsNotAForeignWrite`,
   `AScriptStatementOfTheSessionsOwnIsNotAForeignWrite`. Two sessions on one arena now pin each
   other's releases, which is safe and leaks only what is below.
1. **Not in this card.** An incremental collector with a write barrier: a later card, approved only
   if measurements call for it.

*Recommendation.* Approve R0 and R-E now (both S, no core change); R-E bounds the repeated-query
case the owner observed and R0 proves it. Approve R-C as the real bound and schedule it after P1's
walker and before RP2 reaches a user: RP2's mint then registers one more root kind instead of
inheriting the leak. Do not take D or F. If the owner prefers one stage, take R-C, not R-E: R-E is a
rate reduction, R-C is the bound. Estimates: R0 S, R-E S, R-C M to L. This is Q17.

### 7.5 Spike S1: can the non-exact predicate be an interpreter in Vortex (run 2026-12-02)

*Question (§3, §4.3 item 2).* Build the (a) interpreter, a Vortex graph over opcodes that existed
before P1, for the predicate half; measure it against the C++ `ShapeHolds` fold (§9) on the same
cells; say what it would still need and what it would cost. Read and test only: the prototype
(branch `spike-s1`, a test assembled over `VortexVM::mintOpcode`, `bindInput` and `bindOutput`, the
way `compile_view_steps.cpp:90-340` assembles the view fold) was a throwaway, and the owner ruled it
dropped (7.5.8); this section is its whole record. Two corrections to the question as it was handed
over. First, "non-exact" does not mean "what `ShapeHolds` refuses": wildcard and exact shapes are
*served* by `ShapeHolds` (it calls the same mask planner as `VqlMaskProbe`,
`shape_holds.cpp:76-104`); what it refuses by name is a pivot rule, a computed rule and a late rule
(`shape_holds.cpp:119-160`). Second, the coordinator plan's "S1" is the semantic-builtins card
(`project` and `apply_shape`), already merged; this S1 is §3's.

#### 7.5.1 What was built

One frame, recursive through `InvokeFrame` for a nested target (the pattern of
`vortex_frame_test.cpp` "RecursiveGraphPreservesEveryCallerLocal"), about 110 instructions. Per call
it resets two shared counters; per frame it bumps the depth counter and checks it against the
ceiling, compares the shape's `d.vql.epoch` witness with `EpochOfCell` (four ops), walks the rule
rank with `RankBegin` and `IteratorNext`, and bumps and checks the whole-nest rule counter. Per rule
it reads the kind, refuses anything but `dim` and `nested`, refuses `d.vql.late` by `SameCell`
against the rule itself, resolves the dimension from the rule's text with `DimByName`, reads
negation, bidirection and direction with `Link`, probes both signs with `ProbeLink`, and decides by
the rule's one target form: void never matches, a scalar is compared by `VqlCompare`, a nested shape
is a recursive `InvokeFrame`, otherwise the link is the whole test. Absence ignores the target, as
`shape_holds.cpp:166-170` does.

*Correct where it answers.* Over flat presence, flat target and nested (depth 1 and 8) shapes, each
with a holding and a failing candidate, it answers as `ShapeHolds` does
(`TheInterpreterAgreesWithShapeHoldsOnTheCorpus`). Refusals it makes by name match `ShapeHolds`'s in
kind: late (`WhatEachFoldRefuses`, printed by the `Refusal*` tests).

*Not built:* path targets (`d.vql.via`), by choice, since `ApplyPath` (opcode 100) already walks a
path from a handle box and a ceiling, so the walk exists; only counting "exactly one cell" would be
new graph. Unknown-dimension handling (it refuses; `ShapeHolds` treats it as no link).

#### 7.5.2 Feasibility, by shape class

| class                                | in Vortex over existing opcodes?              | why                                                                                                                                                                        |
| ------------------------------------ | --------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| presence, absence, bidirection       | yes, built                                    | `ProbeLink`, `StreamBegin`/`IteratorNext` as presence, `Or`/`Not`                                                                                                          |
| scalar target, void target, `$name`  | yes, built                                    | `VqlCompare` of the neighbour with the captured cell; void is `SameCell(rule)`                                                                                             |
| nested target                        | yes, built, with a ceiling the C++ path lacks | `InvokeFrame` on the same descriptor; see 7.5.4                                                                                                                            |
| path target (`d.vql.via`)            | yes in principle, not built                   | `ApplyPath` plus a count                                                                                                                                                   |
| wildcard `{*,...}`, `{}`, `{!*,...}` | **no**                                        | needs the mask pair list built from the rule rank; `VqlMaskProbe`'s pair count is its operand count (`vortex_streams.cpp:726-728`) and no opcode enumerates a cell's links |
| pivot rule                           | not a primitive problem                       | `ShapeHolds` and the compiled predicate both define no predicate meaning for it (`shape_holds.cpp:128-136`)                                                                |
| computed rule                        | not a primitive problem                       | the cells hold only the fact that the rule is computed; the expression is syntax (`compile_shape_cells.cpp:285-288`), and §2.4 item 3 refuses serialising it               |
| late rule                            | not a primitive problem                       | the cells hold no value (`shape_cells.hpp`, d.vql.late)                                                                                                                    |

The first finding is therefore that **an interpreter written in Vortex serves none of the cases
`ShapeHolds` refuses today.** Pivot, computed and late are missing *semantics or data*, which no
implementation language supplies; they need an owner ruling on what a pivot or computed rule means
as a test, or lens closures (V6) for the computed one. The cases an interpreter cannot serve and
`ShapeHolds` can (the wildcard family) are the opposite set. Worse, the prototype shows a silent
divergence: for `{}` (no rules) the rule loop never runs and the interpreter answers *true* where
`ShapeHolds` answers false (exact, `RefusalExact`). An interpreter must therefore read "no rule
cell" as a refusal, which costs a presence test of its own.

#### 7.5.3 Measured cost

Release build (the Makefile default, `-O3 -g`, clang++), `xuzz_test` headless, one case per process
so the dimension table does not carry the cost of earlier cases, machine load average 0.8 to 1.3 on
32 cores over the run (one other agent building in a sibling worktree earlier in the session; none
at the time of these runs). Wall time is a mean over 100 runs (5 above 512 rules, 10 for nested) of
spawning a cursor and running the program, on one holding candidate. Ops is the count of `step()`
calls including the final `Halt`; fuel is the least work budget under which the program still
succeeds, by bisection; cells is the arena growth per call. The failing candidate (missing the last
rule) costs the same to within 1% except in nested-1.

| shape                                | ShapeHolds ops / fuel / cells / µs | interpreter ops / fuel / cells / µs                       | wall ratio |
| ------------------------------------ | ---------------------------------- | --------------------------------------------------------- | ---------- |
| 1 presence rule                      | 1 / 3 / 1 / 22                     | 81 / 1889 / 71 / 195                                      | 8.8x       |
| 1 target rule                        | 1 / 7 / 1 / 40                     | 77 / 1893 / 71 / 185                                      | 4.6x       |
| 8 presence rules                     | 1 / 17 / 1 / 50                    | 508 / 2141 / 71 / 918                                     | 18x        |
| 8 target rules                       | 1 / 49 / 1 / 57                    | 476 / 2173 / 71 / 955                                     | 17x        |
| 64 presence rules                    | 1 / 129 / 1 / 405                  | 3924 / 4157 / 71 / 6644                                   | 16x        |
| 64 target rules                      | 1 / 385 / 1 / 418                  | 3668 / 4413 / 71 / 6534                                   | 16x        |
| 512 presence rules, 8 dimensions     | 1 / 1025 / 1 / 1534                | 31252 / 20285 / 71 / 52484                                | 34x        |
| 512 target rules, 8 dimensions       | 1 / 3073 / 1 / 1676                | 29204 / 22333 / 71 / 51314                                | 31x        |
| 512 presence rules, 512 dimensions   | 1 / 1025 / 1 / 13736               | 31252 / 20285 / 71 / 58522                                | 4.3x       |
| 4096 presence rules, 4096 dimensions | 1 / 8193 / 1 / 779502              | 249876 / 149309 / 71 / 810255                             | 1.04x      |
| 4096 target rules, 4096 dimensions   | 1 / 24577 / 1 / 874695             | 233492 / 165693 / 71 / 858791                             | 0.98x      |
| nested depth 1 (2 rules)             | 1 / 5 / 1 / 25                     | 159 / 3783 / 141 / 372                                    | 15x        |
| nested depth 8 (9 rules)             | 1 / 19 / 1 / 48                    | answered in the agreement test; timing run stopped, 7.5.4 | n/a        |

Reading the table, in order of how much it matters:

1. **The rule-reading cost, once it is not hidden, is 30x.** With few dimensions (the realistic
   shape) `ShapeHolds` costs about 3 µs per rule and the interpreter about 100 µs, about 60 ops and
   40 fuel per rule against one op and 2 to 6 fuel for the whole shape. The 4x to 18x at small sizes
   is the same 100 µs per rule plus a fixed entry cost, below.
1. **Both folds are dominated, at many distinct dimensions, by the same thing: finding a dimension
   by its text.** A rule cell holds the dimension as text (`shape_holds.cpp:132`), and
   `VortexCore::findDimension` walks the `d.dims` rank comparing text (`vortex_core.cpp:91-96`), so
   each rule costs O(dimensions in the core). 512 rules over 512 dimensions is 9x slower than over
   8; 4096 over 4096 takes 0.78 s, and the interpreter's `DimByName` pays the same lookup
   (`vortex_vm.cpp:3236-3239`), which is why the large rows converge. This is not an interpreter
   cost and not new, but it is the largest cost either path has and it sits in the data half: a
   `d.vql.dim` edge from the rule to the dimension *cell* (cells and dimensions, as the standing
   preference says, in place of text) would remove it for both. Offered as a finding, not asked for
   here; D1 owns the rule layout.
1. **Fixed entry cost: 1.9k fuel and 71 cells per call.** One `InvokeFrame` mints the frame's locals
   (70 in this prototype, the slots every op writes) and charges fuel per local at entry (the 1884
   to 1893 fuel for one rule is almost all of it; `ShapeHolds` charges 3). A nested level pays it
   again: depth 1 is 141 cells and 3.8k fuel. A query that tests N candidates pays it N times, and
   the cells are not reclaimed until the query's program area is released (`execution.cpp:40-228`).
1. **A frame-backing ceiling bounds calls per VM.** Calling the one-rule interpreter in a loop on
   one VM stops with "activation frame backing-cell limit exceeded" after 14,979 calls and 1,378,090
   cells added (`FrameLimits::maxBackingCells` is 1,048,576, `vortex_vm.hpp:391-397`; about 70
   backing cells per call). The C++ opcode has no such limit and mints no cell. A stream of ten
   thousand candidates is within a factor of two of that ceiling for the *flat* case. Ceilings users
   work around are what the owner rejects (`feedback_no_ceilings`).

#### 7.5.4 Witnesses, ceilings, fuel

*Witnesses.* Expressible, and the same primitives view dispatch uses: `CellOfInt` on the handle box,
`EpochOfCell` against `d.vql.epoch`, `Eq`, `Assert` (the pattern at
`compile_view_steps.cpp:140-200`). The interpreter checks each shape as it is entered, four ops a
frame, so a stale nested shape is refused only if the walk reaches it; `ShapeHolds` walks every
nested shape and every path target before reading any rule (`shape_holds.cpp:241-266`) so an earlier
rule's failure cannot hide a stale one. The two therefore *answer differently*: false against a
refusal. Matching it needs a second pre-walk graph. The same ordering gap applies to the by-name
refusals (a wildcard rule is refused only when reached).

*Ceilings.* Rule and depth ceilings are counters in shared cells (a cell that is not a frame local),
reset by two ops at entry and checked with `Lte` and `Assert`. They work flat and at depth 1 and 8.
At depth 24 the prototype's rule counter tripped the ceiling although the nest has 25 rules against
4096, and at depth 8 the timing loop reached the frame-backing limit within about 35 calls; I did
not diagnose either, so **I do not claim shared counters survive deep frame recursion**. Both are
evidence that the interpreter's ceilings would need a design of their own (frame ports instead of
shared cells), and the C++ fold's `rulesRead_` is one member. Also, the VQL compiler already refuses
a nest of 64 rules deep at source ("frame eligibility AST depth budget exhausted"; 48 mints), so a
depth the interpreter would have to support beyond what a query can write exists only for hand-built
cells.

*Fuel.* The interpreter charges about 36 fuel per rule against 2 to 6, so a work budget sized for
`ShapeHolds` at the 4096-rule ceiling (8,193 to 24,577) is a fifth to a fifteenth of what the
interpreter needs (149,309 to 165,693). Fuel also fails to see the lookup that dominates wall time
in both: 4096 rules over 4096 dimensions is 8,193 fuel for 780 ms, because `findDimension` calls no
`consumeWork`. That is an accounting gap in the C++ path too, and Q2's unit price should be read
with it.

#### 7.5.5 Primitives it would need (each a core change, none built, each needs its own approval)

1. **A link-enumerating or rank-driven mask probe** (`VqlMaskProbe` over a rule rank, or an opcode
   listing a cell's dimensions). Why: the wildcard family, §2.2. Price: it *is* the mask half of
   `ShapeHolds`; with it the interpreter is a Vortex wrapper around C++ for the hard part and Vortex
   for the easy part. M, core.
1. **Frame entry that does not mint a cell per local, or a ceiling that counts live frames and not
   cells ever backed.** Why: 71 cells and 1.9k fuel per call, and the 14,979-call stop (7.5.3).
   Price: touches `vortex_frames.cpp` and the rollback journal; the existing frame tests hold its
   cost to what the frame changes (`frameTableEntriesCopied`). L, core.
1. **Frame ports for a shared counter**, or a reusable `std:shape` convention for threading the rule
   and depth counters through `InvokeFrame` arguments. Why: 7.5.4. Probably no opcode, but an owner
   decision on convention. S.
1. **Nothing for pivot, computed or late.** They need rulings (a predicate meaning for pivot;
   closures from V6 for computed; late cannot be served from cells at all).

#### 7.5.6 RECLAIM R-C

An interpreter in a `std:` package is cells in the core arena below any query mark: its ops, its
constants, its frame descriptor, its two counters. R-C collects from roots and swaps the arena,
advancing the epoch (§7.4 option C), so the interpreter must be *reachable from a root* (the
`+d.stdlib` module rank is the natural one) and everything that names it by number must be re-keyed
or witnessed: the descriptor is a direct graph reference in `InvokeFrame` and `ReturnFrame` inputs
(`vortex_frames.cpp:689-690`), the counters are plain cells, and a retained program that holds the
old descriptor number (`retain()`, §7.4) dangles after a collection unless it calls through the
module name each query. Three rules follow: bind through the module registry once per query and
cache nothing across queries; keep no mutable state in the interpreter's cells between calls (the
counters are reset by the caller, as built); and register the module as a root in R-C's roots
protocol, which is one more kind in the "one place" §7.4 already requires. The per-call frame locals
(7.5.3) are query-lifetime garbage released with the program area and cost R-C nothing, but they are
the reason the *footprint test* of §7.4 must run the interpreter over a long candidate stream.
`ShapeHolds` has none of these obligations: it holds no cell across queries.

#### 7.5.7 Options priced, and what is refused

| option                                                                            | cost                                                                                            | verdict                                                                                                             |
| --------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------- |
| A. Keep `ShapeHolds` as the one run-time predicate; no `std:shape` interpreter    | nothing                                                                                         | **recommended**                                                                                                     |
| B. Ship the interpreter as the predicate half of `std:shape` (P5)                 | 30x rule cost, 71 cells and 1.9k fuel per call, a 15k-call ceiling, a second fold to keep equal | refused: serves nothing `ShapeHolds` refuses, and costs the ceiling users hit                                       |
| C. Keep it as a test oracle only, under `tests/`                                  | the prototype as it stands, about 400 lines                                                     | refused by the owner: dropped, not kept; the two divergences are tested on `ShapeHolds` itself instead              |
| D. Build the 7.5.5 primitives so a Vortex interpreter is viable                   | two core changes, M and L                                                                       | refused for now: the end state is a Vortex wrapper around a C++ mask probe and a C++ frame, so the C++ fold remains |
| E. Pad `VqlMaskProbe` to a maximum arity so the wildcard family can run in Vortex | 4096 pairs per site, a sentinel for "no edge"                                                   | refused, already by §2.4 item 1                                                                                     |

#### 7.5.8 Recommendation, and the owner's rulings

1. **Ruled: `ShapeHolds` is the only run-time shape predicate**, and `std:shape` (P5) holds thin
   wrappers that call it and never re-implement the fold. S1 therefore answers §3's "what
   `std:shape` contains besides thin wrappers" with: nothing.
1. **Ruled: pivot, computed and late rules stay refused as predicates.** The computed rule waits for
   V6 lens closures; no predicate meaning is given to a pivot rule, and a late rule cannot be served
   from cells.
1. **Ruled: a `d.vql.dim` rule-to-dimension edge is approved as its own later card** (7.5.3 item 2).
   It removes the one cost that dominates both folds at scale and is a cells-and-dimensions answer;
   it is a rule-layout change owned by D1, and the card needs its own scope and gate.
1. **Ruled: the prototype is dropped, not kept as an oracle.** It stays on `spike-s1` only as
   history. Its two divergences are worth a test on `ShapeHolds` itself (`{}` is exact, and a stale
   nested shape is refused before an earlier rule's failure).

The prototype's measurements were taken with `xuzz_test` headless, one case per process, over cases
`presence|target,N[,DIMS]` and `nested,M`; they are not reproducible from this tree.

#### 7.5.9 Built: the `d.vql.dim` edge (2026-12-02, branch `vqldim`, from `af153085`)

The approved card (7.5.8 item 3). What landed, where it differs from the one-line proposal, and what
it cost.

**The edge is a box, not a link to the dimension.** `link()` evicts what either end held, and a cell
has one neighbour a side, so a rule linked to its dimension cell on `d.vql.dim` would take that
dimension's single negative neighbour from every earlier rule over it (the same reason §9 gives for
copying a path). Each dimension or nested rule therefore carries one `d.vql.dim` edge to a fresh
Int64 box holding the dimension cell's number, the pattern view handles use (`CellOfInt`). The
eviction never arises and 512 rules over eight dimensions each keep theirs
(`ManyRulesOverOneDimensionEachKeepTheirEdge`). Cost: one cell per rule (six beside the rule's text,
three flags and kind, where there were five). A path step carries the same edge. The helpers are
shared (`writeDimensionEdge`, `readDimensionEdge`, `dimensionEdgeBox`, `rewriteDimensionEdge`,
`view_cells.cpp`); `ShapeDimensions::dim` and `PathDimensions::dim` are one dimension, named with
the others when the engine is made.

**Mint.** `fillShapeCells` writes the edge at every level for a dimension and a nested rule;
`mintPath` writes it on each step and now takes the core, since it names the dimension (minting it
if new). A wildcard has no dimension and no edge; pivot and computed rules are refused as predicates
before any dimension is read and get none. A dimension that does not exist when the shape is made is
minted then, so a link written along it later is seen as the search by text would have seen it
(`ADimensionNamedLaterThanTheShapeIsStillSeen`). That mint is the *program's* until settle, and
`ProgramArea` counts only the arena's own dimensions, not the core's: the first version lost the
cell at release and left a dangling number. The compiler now reports a minted edge dimension
(`CompilationResult::mintedDimension`) and the executor keeps the program for that query, as it does
for a run that names a dimension. Once.

**Readers changed.** `Reader` in `shape_holds.cpp` reads the edge once per rule into `Rule`, and
both former sites of `findDimension` (the mask pass and `ruleHolds`) use it; `walkPath` takes each
step's dimension from `PathStepSpec::cell`, which `readPath` sets from the edge.
`planMaskRemovalsFor` needed no change: it takes dimension numbers from its caller and never read a
name. The static consumers (`viaTargets`, `hasLateRule`, `staleShapeReason`,
`refreshShapeWitnesses`) read no dimension at all, and the compile-time lowerings read the
compiler's own literal table, so none changed.

**A missing or wrong edge refuses by name, never falls back to a search.** The reader reports "a
shape rule 'd.x' is damaged: it has no d.vql.dim edge", or that the box is not a number, names no
cell, or names a cell of another name (a one-compare check that the number still means this rule's
dimension). This follows W2: absent is not "unchecked", and a text search behind it would hide the
malformed shape and keep the cost. Like the late refusal it fires when the rule is read, not in a
pre-walk, so a nested shape whose earlier sibling fails first is refused only if reached. The price
is that a shape made before this card, or by hand, is refused: nothing is persisted, so none exists
outside tests (the one hand-built path test now goes through `mintPath`).

**Copy-out, reclamation, interning.**

- *Settle copy-out:* the box is a plain scalar, copied with the rule. A dimension is older than the
  program or, if the program named it, the program is kept (above), so the copied box needs no
  remap. Tested by every test that reads the edge of a settled handle.
- *R-C:* registered dimensions sit under the identity floor and never move, but a plain cell used as
  a dimension does (34009885). The box is invisible to the arena, so `namedBy` reaches the number
  for every live shape's rules and every live path's steps, and after the swap the boxes of moved
  dimensions are rewritten from `Reclaimed::moved`. `ACellUsedAsADimensionIsReachedByTheEdgeAlone`
  has the edge as the only thing keeping the dimension alive and checks it moved and still reads;
  `TheEdgeFollowsTheMoveAndTheShapeStillHolds` answers before and after.
- *Interning:* unchanged. The edge is a pure function of the rules, so equal shapes still intern to
  one handle (`EqualShapesStillInternToOneHandleAndHoldAsBefore`).

**Fuel.** Nothing new is charged. The rule's one unit already covers its own O(1) reads (kind, three
flags, now the edge); what the lookup used to cost was an O(dimensions) walk that charged nothing,
and that walk is gone, so no uncharged work remains in the rule read. No VM cycle charge was added
(a separate ruling).

**Measured.** Release (`-O3 -g`, clang++), `xuzz_test` headless, one case per process, median of 31
runs after 5 warm-up, `ShapeHolds` called directly on a holding candidate
(`VQLDimEdgeMeasureTest.DISABLED_Measure`, case `kind,rules,dims,unrelated`). Machine load average
13 to 25 before (a sibling build) and 5 to 9 after, 32 cores; ops is 1 and fuel is unchanged in
every row, so only time moved.

| case                                       | fuel | µs before | µs after | ratio |
| ------------------------------------------ | ---- | --------- | -------- | ----- |
| presence, 1 rule, 8 dims                   | 2    | 20.9      | 24.7     | 0.8x  |
| presence, 8 rules, 8 dims                  | 16   | 42.9      | 27.6     | 1.6x  |
| presence, 64 rules, 8 dims                 | 128  | 180       | 87       | 2.1x  |
| presence, 512 rules, 8 dims                | 1024 | 1301      | 228      | 5.7x  |
| presence, 4096 rules, 4096 dims            | 8192 | 535645    | 4331     | 124x  |
| nested depth 1                             | 4    | 25.4      | 22.0     | 1.2x  |
| presence, 64 rules, 8 dims, 4096 unrelated | 128  | 13524     | 51.5     | 262x  |
| presence, 1 rule, 1 dim, 4096 unrelated    | 2    | 217       | 21.7     | 10x   |

The 4096-rule case went from 535 ms (780 ms when S1 measured it) to 4.3 ms, about 1 µs a rule, the
cost of reading six cells. The unrelated-dimensions case is the §2.6 probe's: a 64-rule shape no
longer pays for dimensions it does not name. The one-rule row is within the noise of the load.

**The fixed cost the probe suspected.** Of the roughly 22 µs a call costs at one rule,
`findShapeDimensions` and `findPathDimensions` (twenty `findDimension` scans per call) are not the
cause here: one rule over 4096 unrelated dimensions costs 21.7 µs, the same as over none, because
those dimensions are named when the engine is made and sit at the head of the `d.dims` rank. They
would cost O(dimensions) each in a core where they were named late; that is a separate fix (cache
the two structs per VM) and is not made here. What the 22 µs is made of was not profiled.

## 8. Q5: computed shape targets read as capture-by-value at mint

The owner asked for the implications of reading `{+d.tag: $n + 1}` as capture by value at the moment
the shape is minted, and for the source of that reading. The decision is the owner's; §8.6 gives a
recommendation.

### 8.1 The source, quoted, and what it supports

**The spec is silent on when a computed shape target is evaluated.** The reading is this document's
own assumption (D2, §2.1, written for the design; line 63 of this file), and the earlier wording of
Q5 said the spec "is not settled by it". Every source I was pointed to, quoted exactly:

- `design/vql-query-language.md:387`, the grammar, which admits an expression and says nothing about
  time: `DimensionShapeRule ::= "!"? ( "+" | "-" | "~" )? DimensionIdentifier ( ":" ValueExpr )?`.
- `design/vql-query-language.md:984-985`, §4.8.2, the only prose on a target: "If a value constraint
  or variable binding is specified (`+d.tag: "mp4"` or `+d.tag: $t`), the neighbor cell along that
  dimension matches the value or binds to `$t`." This is a *test* description. It shows `$t` as a
  binder (an output of the match), which is the opposite direction from a computed read, and gives
  no evaluation time for either.
- `design/vql-query-language.md:666`: "a missing shape target does not match." This constrains the
  empty-result case below but not the timing.
- `design/vql-query-language.md:2218` (§4.12 status): "Non-closed formal defaults, computed shape
  targets, ordered projections, historical pins and creation at that recursive boundary remain
  outside this subset". `design/projects/vql-412-completion-gates.md:70` (C4): "non-closed defaults,
  computed shape targets and historical/projection forms remain". Both say *open*, not *how*.
- `design/vql-implementation-status.md` §4.8 (l.~16-18): "arena-local first-class shape handles". It
  does not speak to targets. `design/vql-implementation-status.md` has no §4.12 sentence on computed
  shape targets beyond the C4 repeat.
- `.logs/w1/D4b-spike.md:48`: "Computed rules stay refused (section b, "computed")." That is a
  refusal, written about views' rules, and it too is silent on timing.
- `design/projects/vm-restoration-coordinator-plan.md`: no sentence on computed shape targets. It
  records only that shape values live in a compile-time table "a deliberate exception ... to be
  moved to cells later" (l.~508).

So: **the spec neither supports nor contradicts capture by value; it is silent.** The present
compiler is also silent in code: `compile_shape_predicate.cpp:80-84` refuses everything but a
scalar-literal or nested-literal target, so no run of the system has ever fixed a timing.

The nearest precedents, by analogy and not by text, lean towards by-value for first-class values:
"Decorated functor captures freeze their body across rebinding" (`vql-query-language.md:2286`) and
"Captures freeze ordered membership at creation ... and retain live cell identity"
(`vql-implementation-status.md:937`). Note the second sentence: even there, *membership* freezes
while cell identity stays live. That distinction matters in §8.2.

### 8.2 Implications of capture by value

- **Stale, not live, by construction.** After `let $s := {+d.tag: $n + 1}`, rebinding `$n` or
  editing a cell `$n` was read from leaves `$s` unchanged. That matches how the compiler already
  treats a `let` of a first-class value and the "freeze across rebinding" precedent, and it keeps a
  shape referentially transparent, which is the purity vlace's design leans on
  (`design/vlace-functional-language.md`). The price is that a user who expects `$s` to track `$n`
  is surprised; this should be stated in §4.8, not discovered.
- **Per evaluation of the literal, not per program.** A literal inside a function body or `for`
  re-mints each time it is evaluated, so "frozen" means frozen for that evaluation. A loop of N
  iterations mints N shapes (one scalar target cell per computed rule each, plus the rule cells).
- **The value is copied, not the cell.** D2 says "the resulting cell is stored as the target". If
  `$n` is an existing cell (`$x/value`), storing that cell makes the target a live reference to
  something that can change or be released: capture by identity, which is by reference. The reading
  is only by-value if mint copies the scalar into a fresh cell (`value()` "snapshots its operands",
  `vql-implementation-status.md` §4.2/§7.4, is the precedent). Typed scalars come from canonical
  text by design, so the copy keeps comparing as `VqlCompare` Equal does ("`2.0 = 2` is true").
- **Cardinality and absence.** A computed target is a stream. Capture needs exactly one value.
  Several is a refusal naming `one`, consistent with the scalar-cardinality guidance beside
  `vql-query-language.md:660`. Zero is the case line 666 decides: the rule never matches. D2's
  "absent target" (presence-only rule) must therefore be distinct from "computed, empty, never
  matches": an edge-presence flag (cells and dimensions, not a reserved value), or a rule of a
  distinct kind. Conflating them silently turns "no tag with this value" into "any tag".
- **Binders are not computed targets.** `+d.tag: $t` with `$t` unbound is a binder (spec l.985). A
  binder cannot be evaluated at mint; it needs the match, which is run time per candidate. Capture
  by value is the reading for a *read* of a bound expression only. Which of the two a `$name` is
  must be decided by scope, as today's `{+d.tag: $t}` handling will need to when C4 lifts the
  refusal. This is a separate ruling the owner should expect to make.
- **Hypertime, R8, stores.** The target cell is minted in the session arena, which mints no
  operation (R8: arena cells carry bits only, `store-slice-convergence.md`), so a shape mint mutates
  no visited store. A version-pinned read in the target (`x@(v1)`) is evaluated at the pin and
  frozen. `apply_shape` mutates the arena neighbourhood only; the assignment value is fixed at mint,
  so applying twice assigns the same value (idempotent), where a live target would not.
- **Session persistence and epoch witnesses.** The copied target cell is a child of the shape's rule
  rank, so it shares the handle's lifetime and is covered by the one witness (D3, W2). Capture by
  reference would need a witness *per referenced cell per rule*. `clearVariables()` and arena
  release drop shape and targets together. A shape that crosses arenas by `promote` (Q6) must map
  its target cells too; staying session-local is simpler and is assumed here.
- **Closures and lenses (V6).** By-value avoids the closure-lifetime problem: a closure descriptor
  dies with the program (`D4b-spike.md` l.~90, `arena_copy_out.cpp:74-83`), and a lens callback with
  captures is refused. A by-value shape needs no descriptor, so it does not block on V6 and V6 does
  not block it. This is the main reason the design leans this way.
- **Mesh purity and sealed artifacts.** A literal-target shape lowers as today and seals
  byte-identically (D4). A computed target adds ordinary graph ops that evaluate the expression and
  one mint; that mint makes the program impure like any cell-minting op, but the evaluation itself
  introduces no opcode. The static lowering of a computed target in an immediately used predicate
  (`?{+d.tag: $n + 1}`) can compile as `ProbeLink` plus `VqlCompare` against the computed operand
  with no shape cell, which is sealable. For that static form to agree with the run-time form, a
  shape held in a `let` must evaluate its target at the `let` into a hidden binding and read that
  later, not re-run the expression at each use after `$n` was rebound. The differential test (§4.1)
  must cover this pair.
- **Cost.** One expression evaluation and one scalar-cell mint per computed rule per evaluation of
  the literal; zero extra reads at use, since the target is a plain rule cell `ShapeHolds` already
  compares. No figure is claimed. The §2.5 probe should add a computed-target row so the by-value
  and by-reference costs below are measured, not argued.

### 8.3 The alternative: capture by reference, or re-evaluate at use

Route (b) is **refused** (owner ruling, §8.3.1, 2026-12-03).

Each computed rule would hold an expression, and the target would be evaluated each time the shape
is applied or tested. What it requires:

- **A code value per rule**, a closure with its captured environment. That is precisely V6's blocker
  (descriptor dies with the program; assembly outside the program area is a core change). Shapes
  would then wait on V6, reversing §4.3's order.
- **A way for the reader to run code.** `ShapeHolds` is a C++ opcode; it would need to re-enter the
  VM for each computed rule, or the predicate would move back to the graph interpreter (a)/(b) with
  `ApplyClosure`, giving up the wildcard family (§2.3 a) for any shape with a computed target.
- **Live environment lookups** with witnesses on every captured binding, since a program's registers
  die when the program is released (`programRetained_`, O2).
- **Evaluation count and ordering:** O(candidates x expression cost) unless hoisted, and a result
  that depends on when the test runs, so memoisation keys and sealed artifacts cannot be sound, and
  differential testing against the static path needs the evaluation moment pinned anyway.
- It *would* give the "live" reading some users expect, and make a shape a true thunk. A first-class
  live value is better expressed as an explicit closure the user writes (`$f`) and applies, which
  spec §4.12's closure work already provides, than as hidden laziness inside a shape literal.

#### 8.3.1 Route (b) use-case spike (2026-12-03, branch `routeb`, read-only)

**Owner ruling (2026-12-03): route (b) is REFUSED.** The spike found no compelling case. The refusal
wording stays. Revisit only for a concrete workflow that the cheaper alternatives below do not
serve: repeated-binder equality in `ShapeHolds`, targets in `project`, and a documented two-step
query. Each of those needs its own approval.

*Question.* The owner asked, at §11.10, whether there is a compelling use case for route (b): a
computed rule whose expression reads the candidate (`+d.x := ./...`), or which is minted in a loop
or function body, evaluated per candidate by VM re-entry. *Method.* Sources read: the VQL spec
(§4.8, §4.10.2), this document, the dynamic-view tests, `vql_computed_shape_test.cpp` (the refusals
themselves), `view-system.md`, `ux_workflow_real_work.md`, the system-xanadoc and vlace/vicon/vlog
documents. *No example below was run*: no build was made. An alternative is "tested" only where a
test in the tree already shows the form; the rest is read from the spec and marked.

**What a per-candidate rule would mean.** `ShapeHolds` tests equality only (a neighbour's value
against a target), so a per-candidate predicate rule is "the neighbour along `d.x` equals a function
of the candidate". A per-candidate assignment rule (`apply_shape`) writes a function of each
subject. Reading is already served: a dynamic view evaluates `+d.x := ./...` against each source,
lazily, for path projections (§4.10.2, `vql_dynamic_view_computed_test.cpp`). What is refused is the
rule inside a *shape value* given to `ShapeHolds`, `apply_shape` or `project`.

**The finding that matters most.** Most "per-candidate" wishes are *per-anchor*: the expression
reads the cell the walk started from or a variable, not the candidate. `first` from an anchor with
`{ +d.owner := $anchor/+d.owner }` is route (a) and works. Only an expression that reads `./` is
route (b).

| #   | case, with the VQL wanted                                                         | alternative                                                                                     | how often              | class      |
| --- | --------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------- | ---------------------- | ---------- |
| 1   | self-equality filter: `##/d.items[{ +d.owner := ./+d.assignee }]`                 | comparison predicate `##/d.items[./+d.owner = ./+d.assignee]` (the spec's predicate form)       | common                 | NOT NEEDED |
| 2   | join through a neighbour: `[{ +d.team := ./+d.lead/+d.team }]`                    | the same, as a path comparison in a predicate or `where`                                        | occasional             | NOT NEEDED |
| 3   | adjacent duplicates: `##/d.seq*[{ +d.next := ./value() }]`                        | `[./+d.next/value() = ./value()]`; or a repeated binder, which is unification, not re-entry     | rare                   | NOT NEEDED |
| 4   | anchor-relative first: `first($a, d.tab, +, { +d.owner := $a/+d.owner })`         | built, route (a), by value                                                                      | common                 | NOT NEEDED |
| 5   | materialise a derived dimension: `apply_shape($tasks, { +d.label := ./value() })` | a dynamic view for reads (tested); for a write, `for $t in $tasks` and a per-cell write (unrun) | occasional             | CONVENIENT |
| 6   | `project($t, { *, +d.label := ./value() })`, a detached copy with a derived field | dynamic view `$t{ *, +d.label := ./value() }` (tested); `project` refuses every target (§11.6)  | occasional             | CONVENIENT |
| 7   | reusable per-candidate predicate held in a variable and passed to a function      | a closure `\(.) ./+d.a = ./+d.b` or a `def`; §8.3 already says a live value is a closure        | occasional             | NOT NEEDED |
| 8   | rules minted in a loop: `for $i in $xs let $s := { +d.n := $i/+d.k }`             | by value cannot be captured (one handle cell per loop); build the shape per turn from a `def`   | rare                   | NOT NEEDED |
| 9   | saved filters, smart folders, settings validation in system xanadocs              | store the query text and compile at use; range rules are inequalities, which shapes cannot say  | none found in the docs | NOT NEEDED |
| 10  | xuzz link selection and navigation, view dispatch (`view-system.md`)              | C++ and keymap routines over constant or settings-valued rules (route (a) already)              | none found             | NOT NEEDED |
| 11  | VPL grids and vlace/vicon/vlog per-cell formulas                                  | those languages own per-element computation; none asks VQL shapes for it                        | none found             | NOT NEEDED |

**Verdict: no case is COMPELLING.** The strongest is 5, and its gap is atomicity and the reciprocal
collision check that `apply_shape`'s one mutation group gives and a loop of writes does not. A
two-step query (compute the values in one query into variables, then assign) keeps both. The
second-strongest, 6, is a refusal of `project` itself (it takes no targets), which route (b) would
not fix. Cases 1 to 3 are the commonest wishes and are all non-linear patterns, "two places agree",
which belong to unification: a repeated binder inside one `ShapeHolds` evaluation (spec §4.8.2 shows
`+d.tag: $t`; a shape binder is refused today as "field binding in a shape"). That route needs no
re-entry, no closure and no V6, and it would keep the wildcard family.

**What (b) would cost, for any of them.**

- *Re-entry per candidate per computed rule.* `ShapeHolds` charges one cycle per rule (§2.6.7: 2
  cycles for one rule). A re-entered closure adds its own graph cycles per candidate, so a computed
  rule is priced by its expression, not by the rule count; the §11.1 bound (median 0.25, worst 1.0
  of the operation's cost) would have to be re-ruled for such rules, since the ratio is unbounded.
- *Cycle charging* must be to the caller's budget (a callee that ran free would defeat `maxCycles`),
  and a run stopped inside re-entry leaves a partly evaluated predicate, which must be a refusal and
  not "no match".
- *The wildcard family is lost* for such shapes (§8.3): the static lowering cannot read an
  expression, so `*`, `!*` and exact masks beside a computed rule would route to the slow opcode.
- *Purity.* A predicate must not mint cells or write. The closure body must be refused if it holds
  any such op, and the test needs a purity check VQL does not make today.
- *Lifetime and witnesses.* A closure descriptor dies with its program (V6's blocker), and every
  captured binding needs a witness (§8.3); the by-value copy is what removes both.
- *Sealing.* The result depends on when the test runs, so memoisation and sealed artifacts are not
  sound, as for `ShapeHolds` (already mesh-impure).

**Test-shaped examples.** None, since no case is compelling. For the record, case 5 is the one an
override would be checked against: store with cells `a` (value "x"), `b` (value "y") on `d.items`;
`apply_shape($items, { +d.label := ./value() })` then `$items/+d.label/value()` answers `x y`; with
one subject whose expression yields two values, the whole call is refused and no subject is touched
(the atomicity case 5 stands on).

**Minimum opcode, if the owner overrides.** `ShapeHoldsComputed` is not recommended; if built it
would be `ShapeHolds`'s operands plus a closure cell, with these rules. Operands: candidate, handle
(as `ShapeHolds`), the three ceilings, plus one `maxReentryCycles`. The closure must be a pure,
captureless-or-by-value-captured graph from V6 items 1 to 3, with one cell parameter (the candidate)
and one scalar result. Cycles: the callee's cycles are charged to the caller, capped by
`maxReentryCycles` per candidate, so total cost is bounded by `candidates x rules x cap`; exceeding
the cap refuses by name. Refused: a closure that mints, writes or reads a stream (one value, or
refuse), a nested computed rule, a computed rule beside a pivot or late rule, and any handle without
an epoch witness on the closure. `ShapeHolds` stays the only run-time predicate: the closure
supplies a *target value* for one rule, and the neighbour comparison remains `VqlCompare` Equal
inside the opcode, so there is still one test and no second predicate language.

**Recommendation (adopted as the ruling above).** Do not build route (b). Keep the refusal and its
wording. If a pull appears, fund the cheaper routes first: (i) a repeated-binder equality inside
`ShapeHolds` for cases 1 to 3 (a separate approval, since it changes shape binders), (ii) targets in
`project` (P2 follow-up) for case 6, and (iii) a documented two-step query for case 5. Revisit route
(b) only with a concrete workflow that none of these serves and that someone outside this repository
depends on.

### 8.4 What each choice needs recorded

By value needs a sentence in §4.8.1/§4.8.2 (the timing, the one-value rule, empty never matches,
binders excluded), the fresh-copy rule, and the distinct empty-target representation. By reference
needs V6 first. Neither is in the spec today, so either needs the owner's spec ruling; this document
does not edit the spec.

### 8.5 Open points this analysis does not close

The binder-versus-read rule for `$name` in a target (§8.2), the hidden-binding rule for a `let`-held
static shape, and Q6 (cross-arena shapes). Each is a ruling or a small design, not a measurement.

### 8.6 Recommendation (accepted 2026-11-20)

Adopt capture by value at mint, with four conditions: the target is a fresh scalar copy (never the
source cell), exactly one value (several refuses, naming `one`), an empty result is a distinct
"never matches" rule (spec l.666), and unbound `$name` stays a binder outside this ruling. Write the
timing into spec §4.8.2 so it stops being an assumption of this design. Reasons, in order: the spec
is silent so nothing contradicts it; it keeps shapes off V6's critical path; it keeps one witness
per shape and static-path parity; and the live reading remains available through an explicit
closure. The decision is the owner's.

### 8.7 The readings of a value attached to a dimension

The owner recalled two functions: a MATCH form (`[{ d.1: Int: 1 }]`, a test) and a MAPPING form
(`$path{*, d.1: Int: 1}`, a default used if the relation does not exist). Checked against the spec
and the code: the first is confirmed, the second is **contradicted**, and there are four readings,
not two. The spelling `d.1: Int: 1` is in neither grammar: a shape rule is `Dim ( ":" ValueExpr )?`
(`vql-query-language.md:387`, parsed at `parser.cpp:2038`; the AST holds one `ValueExpr`,
`ast.hpp:154-160`), and a typed field is `+d.fps: $fps: Int := 60` (`ast.hpp:388-396`;
`parser.cpp:1812-1832`).

1. **Match target (test) - confirmed.** `vql-query-language.md:984-985`: "the neighbor cell along
   that dimension matches the value or binds to `$t`"; `:666`: a missing target does not match.
   Code: `compile_shape_predicate.cpp:75-76` accepts a scalar literal, `:314-326` emits the
   constant, `:407-415` compares with Equal. Read-only (`vql-query-language.md:993-994`: predicates
   "remain read-only tests").
1. **Mapping assignment - refined, and not a default.** `$path{...}` is a mask, and a target in it
   is an assignment: `vql-query-language.md:991-992` ("assignments are validated before the mask,
   and reciprocal collisions refuse") and `:953` ("adding or overriding `+d.tag`"). Code:
   `compile_projection.cpp:295-300` evaluates each target eagerly, once per execution, before the
   mask (`first` cell of the stream); `:334` emits an unconditional `Link`.
   `compile_semantic_shape.cpp:236-252` is the same for `apply_shape`; `:261` is the `Link`;
   `:289-290` resolves a target per subject with that subject as context, which the test at
   `tests/xuzz/vql_apply_shape_multi_test.cpp:153` (`./+d.fwd[1]`) relies on. Nothing tests whether
   the relation exists first, so it sets, it does not default. `project` refuses assignments
   (`vql-query-language.md:998`).
1. **Default (`:= expr`) - a third reading, in a different production.** It lives in
   `DestructureField::defaultValue` (`ast.hpp:388-396`), not in a shape rule.
   `vql-query-language.md: 2194-2195`: "A default is used only when the field is absent ... A
   literal field default mints its scalar only when it is used"; `:2232-2236`: "Supported field
   defaults are lazy ... Path/call defaults execute compiled graphs only when absent". The status
   document lists "nonliteral shape-field default thunks" as open
   (`vql-implementation-status.md:159`); C2 keeps "static AST-functor defaults" open and C4 keeps
   "non-closed defaults, computed shape targets" open (`vql-412-completion-gates.md:68,70`;
   `vql-query-language.md:2218`). So the "use if absent" idea exists, is lazy and is per-field, but
   belongs to contracts and destructuring, not to `$path{...}`.
1. **Binder (`+d.tag: $t`) - a fourth.** An output of the match (`:985`); `parser.cpp:1812-1822` for
   the destructure form. Also `!d.x` ignores its target after the absence check
   (`compile_shape_predicate.cpp:80-83`), which is a degenerate fifth case, not a reading.

**What capture by value means for each.**

- *Match target:* applies in full, with the four conditions. P1 `ShapeHolds` compares the stored
  scalar cell; empty is the `d.vql.void` marker and never matches (`:666`).
- *Mapping assignment:* applies, with two additions. The consumer links a **fresh copy of the
  captured scalar per subject and per application**, since a reciprocal link would steal a shared
  cell (`vql_apply_shape_multi_test.cpp:124-131`, `ta != tb`); the capture is the value, never the
  cell. Evaluation count becomes once per mint instead of once per application, an observable change
  for a shape held in a `let` and applied repeatedly (idempotent, as §8.2 says). For an inline
  literal, mint and application coincide, so the static path (D4) is byte-identical. P2/S2 consume
  the same cell. Empty or several values still refuse at the consumer, as
  `emitRequiredContractMatch` does today. **Q9, ruled forbidden in a value:** a target anchored on
  `.` is a function of the subject and has no value at mint; it refuses at mint by name (§8.9 gives
  the first-class route).
- *Default:* does **not** apply. A default is lazy by spec: it runs only when the relation is
  absent, per field and per row, preserves stream order and duplicates, and a supplied empty stream
  suppresses it. Capturing at mint would make it eager: evaluated even when never used, charged fuel
  and any side effect once at mint rather than zero or once per absent row, and its result could not
  see the owning row (`:2236`, "the exact owning nested cell"). It also meets C2/C4 head on: those
  gates keep non-closed and computed shape defaults open precisely because they need the thunk (a
  closure), which is V6's blocker (§8.3). Ruled (Q8, option (a), 2026-11-20): the by-value ruling
  covers match and assignment targets only; defaults stay in contracts, lazy, and a shape literal
  that carries `:=` refuses at mint by name.

**Q8, ruled 2026-11-20: option (a), replaced 2026-12-16.** The owner has since added the form
`+d.x ?: v` (§11.15): a value captured by value where the shape is made and linked only where the
subject has no edge. It is not the lazy default this section prices (it is evaluated once at mint,
not per absent row), and the refusal of a `:=` default in a shape literal stands. The original ruling
read: no shape-literal "apply only when absent" mapping form. The
alternatives (b) an eagerly captured default that loses laziness and per-row context, and (c) a lazy
default that is a code value per rule and waits on V6, are refused (§8.9 records them with the other
refusals).

**Q9, ruled 2026-11-20: forbidden in first-class shape values.** Decision on the inline form, from
the evidence: it **stays allowed as today**, because it never becomes a value. (1) The compile-time
table keeps the expanded literal and the handle cell carries no rules unless D1 must fill it (D4;
`compile_shape_value.cpp:93-105`), so a literal written directly as the argument of `apply_shape`,
`$path{...}` or a predicate is syntax at its consumer, as a dynamic view's computed dimension is
(`compile_dynamic_view.cpp:470-495`, one value per source, a second is a named error). (2)
Forbidding it would break shipped, tested behaviour and the D4 byte-identity gate: four rules in
`tests/xuzz/vql_apply_shape_multi_test.cpp` use `./+d.fwd[1]`-style targets, among them `:153`. (3)
The ruling's reason (a value has no subject to capture) does not apply to syntax that is lowered
once per subject where it is written. So the refusal fires only when a shape *value* is made from
such a literal (a `let`, an argument, a collection member, a result, a D1 fill), naming the rule and
saying "relative to the subject: write it where it is applied, or use a rootless path (§8.9)".

### 8.8 Proposed wording for spec §4.8.2 (a proposal; the spec is not edited here)

> **When a target is evaluated.** A shape's dimension target is evaluated once, at the moment the
> shape is created, in the scope of the shape literal, and its value is copied: later changes to the
> variables or cells it read do not change the shape. The target must yield exactly one value
> (several is an error naming `one`); a target that yields none is a target that no cell matches. A
> `$name` that is not bound where the shape is created is a binder, not a read. A target that
> depends on the cell being tested or edited (one anchored on `.`) is an error in a shape that is
> kept as a value, and is allowed only in a shape written where it is used. A default (`:= expr`) is
> an error in a shape literal.
>
> *As a test* (`[...]`, `?`, `where`) the copied value is compared with the neighbour along that
> dimension; the test reads and changes nothing. *As a mapping* (`apply_shape`, `$path{...}`) a
> fresh copy of the value is linked to each subject, replacing any link already there; applying the
> same shape twice assigns the same value. A mapping does not test whether the relation exists. A
> *default* (`:= expr`) in a shape type is a different thing: it is evaluated lazily, only when the
> field is absent, and is not part of a shape value.

How the consumers read the cells: P1 `ShapeHolds` reads `d.vql.target` as a test value and
`d.vql.void` as never-matches, and ignores everything else. P2 `ShapeProject` and the S2 prototypes
read no target at all (`project` refuses assignments); `apply_shape`'s mutation-time reader, which
S2 must name, links a per-subject copy of `d.vql.target` and refuses `d.vql.void`. No consumer reads
a default, because none is stored.

### 8.9 Card RP1: a rootless path as a shape target, from the features the language already has

The owner's idea is not a new spelling. The grammar already has rootless paths, and they behave like
lambdas. Everything below is based on what exists; no syntax is proposed.

**What exists (grammar and semantics).**

- `design/vql-query-language.md:301-302`:
  `PathExpression ::= ( AnchorNode | PartialPathFunctor ) ...` and
  `PartialPathFunctor ::= "/" StepSelector`. §4.12.3 (`:2082-2096`): "Writing a path step without a
  leading anchor creates an anonymous **Topological Functor** (`PartialPathFunctor`)", with
  `let $to_parent := /+d.parent;` and composition `$to_parent / $to_author`. The sign is optional
  (`:373`), so `/d.fwd[1]` is already a functor; `[1]` is a literal `RangeClamp` (`:398-399`), never
  a variable.
- Parser and AST: `parser.cpp:405-406` ("A leading '/' has no anchor to read from"),
  `ast.hpp:359-363` (`isFunctor`: "Evaluated in place it reads from the context, as it always did;
  bound by `let` or passed as an argument it is kept as steps and applied later").
- The lambda spelling of the same thing: `\(.) ./+d.fwd[1]`. Spec `:1108-1109` ("`by: +d.tag` is
  exact syntax sugar for the path lambda `by: \(.) ./+d.tag`"; lambdas "evaluate lazily over each
  candidate cell"), `:1167-1181` (anonymous path step lambdas), grammar `:423`.
- `/` is not division: a value expression has only `+` (`:410-420`), and `parser.cpp:1745-1759`
  refuses numeric division after a call by name. A leading `/` after `:` in a shape rule reaches
  `parseValueOrComparisonExpr` and is a functor path; there is no collision.

**What is implemented, and what is only specified.**

| piece                                                                      | state                                                                                                                                                                                           |
| -------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| functor `let $f := /+d.step`, composition, application `/$f`               | implemented at compile time: bound steps are an AST in `functorBindings_` (`compiler.hpp:885`), expanded to ordinary traversals (`vql-implementation-status.md:35`), never stored at run time   |
| functor frozen across rebinding                                            | implemented: `vql_shape_predicate_vm_test.cpp:137-138` (`let $frozen := /$selected; let $selected := /d.absent`); `vql_compiler_test.cpp:113,136`; `vql_closed_functor_frames_test.cpp:310-312` |
| functor as a value at run time                                             | refused by name: "qualified functor anchors require runtime functor handles" (`compile_functor.cpp:65`, `:227`)                                                                                 |
| functor in place as a shape target, evaluated with the subject as context  | the `ast.hpp:359-363` contract; same effect as `./+d.fwd[1]` (`compile_semantic_shape.cpp:236-248`); not separately tested here                                                                 |
| lambda value (`CreateClosure`/`ApplyClosure`, captures frozen at creation) | implemented for a bounded set: `vql-implementation-status.md:911-952`; broader forms specified (`vql-query-language.md:2245-2262`) and listed open (`:2341`)                                    |
| closure descriptor outliving its program                                   | not implemented: it dies with the program (§4.3 item 6, `arena_copy_out.cpp:74-83`), which is V6                                                                                                |
| either as a shape target in a value                                        | not implemented; `compile_shape_predicate.cpp:80-84` refuses everything but literals                                                                                                            |

**Answers to the coordinator's questions.**

1. *Can a first-class shape value use an existing rootless path as a target?* Two tiers, and they
   differ. **Functor tier**: a closed functor (signed dimension steps and literal clamps, no
   predicate, no `$name`) is data-shaped: it can be minted as cells and read by a C++ walker with no
   code and no environment. **Lambda tier**: a closure value is code plus a captured environment and
   is applied by `ApplyClosure` through a native frame. It can be a target only by VM re-entry.
1. *Representation.* Functor tier, cells (no side table): a rule with a path target carries one
   `d.vql.via` edge to a path cell, in place of `d.vql.target`; the edge tells the reader which of
   scalar, void, nested, path it has, with no type sniffing. The path cell heads a rank on
   `d.vql.step`, one step cell per step, reusing `d.vql.to`, `d.vql.neg`, `d.vql.dir`, `d.vql.bidir`
   (`view_cells.hpp:38-60`) for the signed dimension, and `d.vql.clamp` to a start cell and an
   optional end cell (an absent end is an absent edge, not a value). Mintability is the existing
   closed-functor classification (`closedFunctorArgumentSteps`, `compile_functor.cpp:57`;
   `ClosedFunctorStepKey`, `compiler.hpp:211-219`) cut down to those two step kinds. A path cell is
   distinct from a scalar target and from `d.vql.void` (an empty *mint-time* result); an empty
   result per subject is a run-time fact, not a marker. Lambda tier: the closure value is already a
   cell with a structural root (`VORTEX_CLOSURE_VALUE/1`, `vortex-closure-runtime-plan.md`); a rule
   would hold it on the same `d.vql.via` edge. No new representation is needed there.
1. *Free variables.* Functor tier: none allowed, so there is nothing to capture and **no V6
   dependency**; a `$name` anywhere in the path refuses at mint naming the variable. (Note `[$n]` is
   a predicate on `$n`'s truthiness, not an index: the clamp grammar takes literals only,
   `:398-399`.) Lambda tier with free variables: the existing closure rule is that "captures freeze
   ordered membership at creation ... and retain live cell identity"
   (`vql-implementation-status.md: 936-937`). That is capture of the source cells, which conflicts
   with the accepted Q5 ruling's first condition (a fresh scalar copy, never the source cell, §8.6),
   so the owner would have to rule which one governs a shape. And the closure must outlive its
   program, which is V6. A lambda with free variables is therefore a V6 dependency, not capture by
   value. Recommended: not in RP1.
1. *Does matching widen P1?* Functor tier: yes, modestly. P1 as approved reads scalar targets and
   recurses into nested shapes. A path walker in the opcode is new traversal: per candidate it walks
   the steps (link follows and a bounded run walk, the same reads `ProbeLink` does,
   `vortex_vm.hpp:121`), needs a step ceiling in P3's settings and a per-cell fuel charge (Q2's unit
   again). No VM re-entry. It is still a pure read, so mesh classification is unchanged. It is a
   capability P1's approval did not name, so it was asked for as **P1b**, approved 2026-11-20
   (§6.1.1). P1 therefore reads a rule carrying `d.vql.via`. Lambda tier: far beyond P1.
   `ApplyClosure` runs native frames with choice points, guards and effects
   (`vortex-closure-runtime-plan.md`), which a pure-read opcode must not do; it would force the
   predicate back to the graph interpreter (a), losing the wildcard family (§8.3). Refuse by name in
   tests.

**Per consumer (functor tier).**

- *`apply_shape`, mapping.* Per subject, walk the path from that subject; require exactly one cell
  (several refuses naming `one`, none refuses naming the subject, as `emitRequiredContractMatch`
  does today, `compile_semantic_shape.cpp:240-248`); link a fresh clone (existing-cell attachments
  use fresh clones, `vql-query-language.md:2307-2308`). All subjects are resolved before the first
  write, so the refusal leaves no partial effect (`:280-292`). The reader that does this for a
  run-time shape is the same unpriced item S2 must name; the walker is shared with P1b.
- *Test, `ShapeHolds` (P1b).* Walk from the candidate. None: the rule fails (`:666`). One: compare
  by value with the neighbour (Q11, ruled: value, because an assignment linked a clone, so identity
  would fail after `apply_shape`). Several: refuse by name (Q10, ruled), consistent with "exactly
  one value"; the existential reading is refused below. This refusal is a potential expansion point,
  set out next.
- *`project`, P2, S2.* No cost: `project` refuses assignments (`:998`), so a path target there is
  refused as every assignment is, and P2 ignores `d.vql.via`.

**Q10 as a potential expansion point: can a list be a value?** The owner asked. The answer, from the
spec, `vql-implementation-status.md` and the code, is: **a collection is a value only as a run-time
stream, not as a stored or first-class list value.**

*Specified.*

- The type grammar has `Stream<T>` (`vql-query-language.md:280`, `:2026` "Collections & Streams:
  `Stream<T>`, `Any`, and union types").
- Variadics "gather all trailing arguments into a stream" (`:1165`), and the example at `:1155-1157`
  collects them with `list($first, $rest)`.
- `"key" => list(...)` is a sprout (`:191-192`, `:367-370`, `:1034`):
  `SproutList ::= "list" "(" ValueExpr ( "," ValueExpr )* ")"` sprouts the values chained along
  `+d.values`. It is a morphism right-hand side, not a `ValueExpr` alternative: the `ValueExpr`
  production (`:405-420`) has no list member, so `let $xs := list(1, 2)` is not in the grammar.
- Comparing a stream to a scalar is existential (`:452-460`, `:640-650`).

*Implemented.*

- Streams: `let $xs := path` binds the path's cells, not a copy (`:2194-2196`). The compiler keeps
  the binding as a vector of cells (`compiler.hpp:795`, `streamBindings_`), and a run-time stream
  accumulates by `emitAppendStream` (`compiler.hpp:329-333`). Typed `Stream<Cell>`, `Stream<Int>`
  and variadic `...$rest: Stream<Int>` ports are exercised in
  `vql_closure_signature_routes_test.cpp:220,235`, `vql_execution_test.cpp:216` and
  `vql_capture_frames_test.cpp:124`. Status file lines 126-128, 158 say general lazy streams and
  mesh stream transport remain incomplete.
- The sprout list is implemented in the bracket spelling: `parser.cpp:949-958` parses `=> [ a, b ]`
  into `PathMorphism::isSproutList` (`ast.hpp:283-284`), `compile_path_morphism.cpp:80-110` links
  each target in turn, and tests are `vql_parser_test.cpp:494-503` and `vql_engine_test.cpp:409-420`
  (two sprouts, read back in order).

*Specified only.* The `list(...)` spelling: `list` is lexed as a keyword (`lexer.cpp:781-782`,
`token.hpp:108`) but no parser path consumes `KwList` (no hit outside the lexer), so the spec's
spelling and the implemented `[ ... ]` spelling differ. Also unimplemented: a list as an independent
value (storable, passable past a call, held on a cell), and its lifetime beyond the program (V6
class, `arena_copy_out.cpp:74-83`).

*What the expansion would look like.* A list value, in this repository's terms, is a rank: ordered
cells on one dimension, which is what the sprout already builds along `+d.values` and what "solve
with cells and dims" asks for. So a multi-result path target would be a rank, not a new type.

- *Representation.* A rule carrying `d.vql.via` and a declared "many" mode (a marker cell, or a
  `d.vql.list` edge in place of the single-result reading; the choice is for the owner) would, at
  application time, produce an ordered run of cells. At mint there is nothing to store (a path
  target is not evaluated at mint, §8.9), so the list lives only in the application result.
- *Match test.* `ShapeHolds` already walks the path per candidate. With the expansion the walk
  returns N cells; the comparison is then either existential (some result equals the neighbour, the
  spec's own stream-to-scalar rule, `:452`, which is why this reading is the natural one for VQL) or
  sequence equality against a neighbour that is itself a rank (the neighbour's
  `d.vql.target`-equivalent rank, compared pairwise in order). The earlier objection to the
  existential reading (a filter's truth then depends on cardinality, refused below) is exactly what
  the owner would be accepting; the ruling to refuse is the conservative reading and costs nothing
  to keep.
- *Mapping assignment.* Link each result as a fresh clone in order along the target dimension, which
  is `"key" => list(...)` exactly (`:192`, `:1034`; existing-cell attachments use fresh clones,
  `:2307-2308`). The all-subjects-resolved-before-first-write rule still holds (`:280-292`); an
  empty result is "link nothing" for a list and would need its own ruling against today's "none
  refuses naming the subject".
- *Cost.* S to M beyond P1b: the walker already returns cells, so the work is the mode marker, the
  second comparison rule, the clone-chain write, tests for empty, one and many, and the differential
  against the graph interpreter. It stays a pure read, mesh class unchanged.
- *Approvals.* (1) The "many" mode itself, since it widens the Q10 ruling and Q5's "exactly one
  value" condition for path targets (mint-time computed targets stay single-valued). (2) Which
  comparison reading governs a test (existential or sequence). (3) Whether an empty list links
  nothing or refuses. (4) If the owner also wants `let $xs := list(...)` as a storable value, that
  is a separate, larger card: it needs the `list(...)` parse path, a value representation and its
  lifetime, and falls under V6 for anything kept past the program. No core opcode is needed for (1)
  to (3).

*Lists and streams, what the code and spec add (fifth round).* Three drifts bear on any "many" mode
and on the Q10 expansion. (1) The morphism compiler accepts only a dimension subject:
`compile_path_morphism.cpp:29-45` takes a string literal as a *dimension name*
(`dimName = *dimension`, `:33`) and refuses a variable or path subject (`:37`, `:44`), so the spec's
`"key" => list(...)` d.vars/d.values sprout and `$cell => list($c1, ...)`
(`vql-query-language.md:1033-1042`) are not built; only `±dim => [ ... ]` is, linking one fresh cell
per target in a chain (`:80-110`). (2) The spec says the context stays on the subject
(`:1026-1028`); the compiler returns the spawned target cells (`:127`), which
`vql_engine_test.cpp:417-420` relies on. (3) Duplicates and order: a `let` of a path binds the cells
themselves in order with duplicates (`streamBindings_`, `compile_block.cpp:78`; run-time
`StreamAppend`, `vortex_streams.cpp:253-290`); a sprout list writes a fresh chain and is positional.
A "many" path target would therefore mean a chain of clones in result order, duplicates kept, which
is the sprout's behaviour, not a `let`'s.

*The loop guard, loosened (fifth round).* The 6.1.1 row extended the computed-target guard to every
loop form; the owner finds it too broad and loosens it. Acceptance:
`def g($x) := {*, +d.tag: $x}; g(##)` compiles and runs, minting a shape whose computed target is
captured by value from the call's actual (D2, Q5). The refusal that remains, recommended and pending
Q14, is the one that protects a *later* query: a handle carrying a computed target as an expression
(`hasLateRule`, `lateHandles_`) read in a scope that has no such name. A handle made and consumed in
the same query, whatever loop or function body made it, is not refused. Tests: the function above; a
loop minting one shape per iteration, each consumed in the iteration; a frame group; a handle
carried to a later query (still refused, naming it).

*`walkShapes`, cycle protection (fifth round).* The walk of the rule rank uses the standard rank
protection and nothing more: it ends at the end of the rank or when the starting cell is reached,
which is what `zigzag::rank` does (`shape_cells.cpp:66-72`, on the shapecells branch). Whether the
`seen` set on the `nested` edge is dropped too is Q16; the recommendation keeps a depth ceiling from
P3 there so that a self-nesting shape ends at a number rather than at a set.

**Fuel, purity, sealing, witnesses, R8.** Fuel is charged per step cell visited and per rule, the
ceiling from P3 plus a step-count ceiling. A literal inline target compiles as today (D4,
byte-identical, sealable). A minted path is session-local cells in the shape's arena: no operation
is appended (R8), the path cells are children of the rule rank, so the shape's one witness covers
them (D3, W2); a path handle by itself (RP2) needs its own marker and witness. The walk reads the
subject's current state at application time, so the *shape* stays referentially transparent (a
description) while the *result* depends on the store, as any assignment does.

**Use outside shapes.** `let $p := /+d.fwd[1]` kept past compile and applied as `/$p` at run time is
exactly the missing "runtime functor handle" (`compile_functor.cpp:65`, `:227`). RP1's step cells
are designed so it can reuse them; it needs a marker, a witness, an application opcode or graph
reader, and V6 only if free variables are admitted. That is a different feature with its own
consumers: **RP2, analysed in §8.10**.

**Card RP1 (priced; P1b approved 2026-11-20).** Mint the functor-tier path as cells (`d.vql.via`,
`d.vql.step`, `d.vql.clamp`); refuse by name at mint any step or `$name` outside the closed subset
and any `.`-anchored target (Q9); `apply_shape` per-subject resolution from cells; `ShapeHolds`
walker (P1b). Estimate: M for the mint and the mapping reader (VQL and data half, no core approval),
plus S to M for P1b's walker. No V6 dependency, no change to the static path.

**Approval items.** P1b (widen P1: a bounded path walker in `ShapeHolds`, with its fuel and ceiling)
is **approved** (§6.1.1); a P3 addition (path-step ceiling) and its `defaultSettingSpecs()` entry;
nothing for P2 or P4 (the `ShapeHolds` arity row is unchanged, since its operand count is). The mint
and the mapping reader need no core approval by the V1 to V3 precedent.

**Recommendation.** Build RP1 after D1 to D5 and P1, as the owner's route to subject-relative
targets, with the inline form retained. P1b is approved and lands with it. Do not take the lambda
tier or free variables until V6.

**Refused alternatives.** A new spelling for "relative to the subject": the grammar has two already.
The path as text or an AST blob in a cell, or in a side table: parsing at use and a grammar lock
(`AGENTS.md`, "ZigZag cell representation"). Capturing the subject at mint: contradicts Q9.
Evaluating the path at mint against some subject: has no subject. VM re-entry from `ShapeHolds` per
candidate: V6-class and not a pure read. Capturing free variables in RP1: conflicts with the closure
capture rule above and needs V6. An existential reading of many results in a test: differs from the
scalar rule, makes a filter's truth depend on cardinality. Same-cell identity as the test: fails
after `apply_shape` links a clone (Q11 ruled by value). A default form: option (b) and (c) of Q8,
refused by the ruling. Forbidding the inline literal outright: breaks tested behaviour, and the
ruling does not require it.

### 8.10 Card RP2: the first-class path handle (Q13)

The owner asked for a fuller account of RP2 as a possible separate card. Everything here was a
proposal over what exists; the fifth round (§6.1.2) accepted it and approved all seven items.

**RP1 versus RP2.** RP1 (§8.9) makes a closed path a *part of a shape rule*: the steps are cells
under the rule, read only by the shape consumers (`ShapeHolds`, `apply_shape`), and the user never
holds the path. RP2 makes the path a *value of its own*: `let $p := /+d.fwd[1]` keeps it past
compile, it can be passed as an argument, stored in a cell, returned, composed, and applied anywhere
a path can be applied (`/$p`, `$cell/$p`, `[$p = "x"]`, `by: $p`). RP1 is "a path inside a shape";
RP2 is "a path as a thing".

**What exists to build on.**

- The language already has the value, at compile time.
  `PathExpression ::= ( AnchorNode | PartialPathFunctor )` and
  `PartialPathFunctor ::= "/" StepSelector` (`vql-query-language.md:301-302`); §4.12.3
  (`:2082-2096`) binds one with `let $to_parent := /+d.parent;` and composes
  `$to_parent / $to_author`. The compiler holds the bound steps as an AST in `functorBindings_`
  (`compiler.hpp:885`) and expands every application to ordinary traversals
  (`vql-implementation-status.md:35`). Frozen-across-rebinding is tested (§8.9 table).
- What is missing is only the run-time case. A functor that must outlive its static expansion (a
  functor argument that is not statically known, one returned from a function, or one read back from
  a cell) refuses by name: "qualified functor anchors require runtime functor handles"
  (`compile_functor.cpp:65`, `:227`).
- Lambdas are the neighbouring feature: `\(.) ./+d.fwd[1]` is the same path as code
  (`vql-query-language.md:1108-1109`, `:1167-1181`), is a real run-time value
  (`CreateClosure`/`ApplyClosure`, `vql-implementation-status.md:911-952`; broader forms specified,
  `vql-query-language.md:2245-2262`), but carries code and an environment and so dies with its
  program (`arena_copy_out.cpp:74-83`), which is V6. A `PartialPathFunctor` is the data-shaped
  subset of the same idea: no code, and with no free variable no environment. RP2 is that subset as
  a value, which is why it can precede V6 where a lambda cannot.

**What it enables that RP1 does not.**

```vql
-- keep a path and use it later, in a different query statement or a function
let $next := /+d.fwd[1];
$doc/$next/$next                      -- two hops, applied from a run-time handle

-- pass one to a function that does not know it statically
def hop($start, $by) := $start/$by;
hop($doc, $next)                      -- today: refuses at compile_functor.cpp:65

-- a path chosen at run time, stored on a cell and read back
$config/+d.nav/. = $next              -- store a handle, compare it, apply it later

-- one shape rule and one query share the same named path
let $subject_to_owner := /+d.meta/+d.owner;
{ +d.owner: $subject_to_owner }       -- RP1 form: path as target, now by name
$cells[$subject_to_owner = "alice"]   -- the same handle as a predicate
```

RP1 gives only the fourth form's first line and only inside a shape; none of the others.

**Representation, as cells.** Reuse RP1's rank exactly, and add the handle on top, as views and
shapes do (`view_cells.hpp:36-62`):

- *Path cell*: heads the `d.vql.step` rank (one step cell per step, `d.vql.to`, `d.vql.neg`,
  `d.vql.dir`, `d.vql.bidir`, `d.vql.clamp` to a start and an optional end), unchanged from RP1.
- *Marker*: the path cell is the target of a `d.vql.path` marker edge (a new constant beside
  `shapeMarkerDimension`, `view_cells.hpp:36`), so a consumer can tell a path handle from a shape or
  view handle by an edge, not by type sniffing. A handle value in the VM is an Int64 box of the path
  cell, as views and shapes are held.
- *Epoch witness*: the `d.vql.epoch` rank (`view_cells.hpp:46`) records the release epoch the path
  was minted in; every consumer checks it, so a copied-by-value box fails by name instead of naming
  a reused cell (D3, W1 and W2 are the same discipline). This is the same hole W1 and W2 close for
  views and shapes, and RP2 adds it to a third handle kind rather than creating it.
- *Composition*: `$a / $b` mints a new path cell whose rank is a fresh copy of both step runs (never
  a shared tail), so the composite stands alone and its witness covers it.
- *RP1 relation*: a shape rule's `d.vql.via` edge may point at an RP2 path cell instead of a
  rule-owned one; the walker reads the same cells either way. **Ruled 2026-11-20 (fifth round):
  share where possible, copy where not**, set out below.

**Sharing and copying a path from a shape rule (ruled).** A reference cannot be a link: a cell has
at most one neighbour per direction on a dimension, so one path cell cannot be linked from two rules
without a clone fan-out. A shared reference is therefore a box cell on the rule holding the path
cell's number as an Int64, with the path's epoch recorded beside it, the way a view handle names its
source and view. Sound only because a path is immutable after mint (nothing writes a step).

- *Share* when the path cell is in the same arena as the shape, the epoch recorded on the box is
  current (`epochOfCell(path) == recorded`), and the shape is not leaving the session.
- *Copy* the step rank into the rule (a rule-owned rank, as RP1) whenever sharing is impossible: (1)
  **a different arena**: a number from another arena names nothing here (Q6, session-local); (2)
  **an epoch or witness mismatch found at mint**: the handle is stale, so there is nothing to copy
  from and the mint refuses by name; a mismatch found *later* means the shape outlived the path's
  cell, and the consumer refuses by name, naming the rule, rather than reading what now sits at that
  number; (3) **promotion**: a shape promoted to a store has no arena numbers, so the steps are
  copied into the promoted rule (or the promotion refuses by name if the path is not copyable); (4)
  **composition**: `$a / $b` always mints a fresh copy of both step runs (never a shared tail); (5)
  **copy-out at `settle()`**: when the program is released and the shape is re-minted, a shared path
  that was minted by the program is carried with it and the box rewritten, as a view handle's box is
  (`execution.cpp:104-170`); one the session already held is shared as is, and one that cannot be
  carried keeps the whole program, as a view does.
- *How the witness covers the shared reference.* The shape's own W2 witness covers the shape's cells
  and says nothing about a cell reached by number. So each shared reference carries its own: the box
  records the path cell's epoch, every consumer (`ShapeHolds`, `apply_shape`'s reader) checks the
  shape witness, then each shared path's recorded epoch against `epochOfCell`, and a mismatch
  refuses by name (the rule, the path cell). A copied rule needs no second witness: its steps are
  children of the rule rank and the shape's witness covers them, as RP1's do. The collector (§7.4)
  follows the box as a root, so a shared path is live while any shape names it.

**Run-time application: which opcode.** Two options.

- (i) *Reuse P1b's walker.* P1b is a bounded C++ walker over a step rank, from a subject, with a
  step ceiling and per-cell fuel (§8.9). RP2 application is the same function with a different
  caller: expose it as one more opcode (name for the owner, for example `ApplyPath`) that takes a
  handle and a context stream and yields a stream. The walker is shared by `ShapeHolds`,
  `apply_shape`'s reader and this opcode, so the cost of RP2's core change is one opcode, not a
  second traversal engine.
- (ii) *Graph lowering with no new opcode.* The compiler emits, for `/$p`, a guarded fold over the
  step cells with the ordinary `Link` opcodes, as `emitViewStep` does for view handles
  (`compiler.hpp:542-546`). It needs no core approval but its length depends on the step count, so
  it needs a loop form or a ceiling at compile time, and every application inlines it.

Recommended: (i), because the walker exists by then and bounded fuel is easier to state in one
place. Option (ii) is the fallback if the owner will not approve a new opcode; it can only be used
for paths whose step count is known at compile time.

**`$var` and V6.** The closed subset has no free variable, so RP2 has no V6 dependency. A `$name`
inside the path (a predicate, `[$n]`, or a captured value) refuses at mint naming the variable, as
RP1 does. Two clarifications: composition with another bound functor (`$a / $b`) is not a free
variable, since both are frozen paths and expand at mint; and a `$var` that is itself a functor
handle is applied, not captured. A path *with* free variables is a closure by another name: it needs
capture, the capture rule conflicts with Q5's by-value ruling for shapes (§8.9), and the descriptor
must outlive its program. That is V6, and RP2 leaves it there. The refusal is the seam V6 later
removes (one more approval then, with its own capture ruling).

**Mesh purity, sealing, R8, cost.**

- *Mesh purity.* A handle is session-local cells and an application is a pure read, so the
  classification matches P1b's. A handle copied out of the arena is refused at seal exactly as a
  detached shape copy is (§2). A program that applies no handle is byte-identical (D4).
- *Sealing.* A statically known handle (`let $p := /+d.fwd[1]; ... /$p`) still compiles by the
  existing expansion and seals as today. Only the run-time case mints cells and so is unsealable
  until V6 gives descriptors a home; the refusal names the handle.
- *R8.* Minting a path cell appends no Structure operation (arena only, as shapes and views are).
  Applying one reads the visited store and mints nothing, so activity-store walks are unaffected.
- *Cost.* Mint: one cell per step plus the path and marker cells, amortised once per `let`.
  Application: O(steps visited) with the fuel charge per cell, the same unit as P1b (Q2). One
  witness check per application, an Int64 compare against the epoch rank.

**Approvals, each separate. All seven APPROVED 2026-11-20 (fifth round).** *The owner said "let's do
RP2 now", which set the schedule (§4.3), and then approved each item below individually. RP2's
status is therefore: approved and scheduled, not started.*

1. **APPROVED.** The `d.vql.path` marker and the rank constants as a compile-time table in
   `view_cells.hpp` (data-half, no core change; the V1 to V3 precedent).
1. **APPROVED.** A handle value kind for the VM: a path handle boxed like a view or shape handle,
   with its witness (W1 and W2 style). Needed only if the handle crosses a call boundary.
1. **APPROVED.** The run-time application: a new opcode (`ApplyPath`, option (i)), or the graph
   lowering (option (ii)). Core-adjacent and its own approval; it takes the P1b walker as given.
1. **APPROVED.** A P3 addition for a handle's step ceiling at mint (it may reuse RP1's) and the
   `defaultSettingSpecs()` entry.
1. **APPROVED.** Lifting the two refusals at `compile_functor.cpp:65` and `:227` for the closed
   subset only.
1. **APPROVED.** Sharing versus copying, **ruled** (share where possible, copy where not, as above),
   with the mechanism: the box cell with a recorded epoch, and its check in each consumer.
1. **APPROVED.** A vagent arity row if vagent is to apply a handle (P4's precedent; may be dropped
   with the opcode if vagent does not call it).

**Size and sequencing.** M for the data half and the compile-time lift (items 1, 2, 4, 5), S for the
opcode (item 3, given P1b's walker), plus W-style witness tests: M to L in all, mostly tests (values
passed, returned, composed, stored, released, copied by value, refused with `$var`, shared and
copied from a shape rule, collected by RECLAIM). **Scheduled now (fifth round).** The earlier text
said "after RP1 and P1"; what RP2 needs is narrower: RP1's step rank (the free `mintPath`), P1b's
walker as a standalone function, and P3's ceilings; it does not need P1's `ShapeHolds` fold, W2, S1
or S2. The order is D1 and P3, then `mintPath`, then the walker, then RP2 items 1 to 5 (§4.3, which
also asks, as Q15, to split P1 so the walker goes first). Not before the walker, since the opcode
would otherwise duplicate it.

**Refused alternatives.** Making RP2 part of RP1: it adds an opcode, a value kind and a lifted
refusal to a card that was priced without them, and so would force a second approval inside an
approved one. Treating a path handle as a lambda (`\(.) ./...`): code and environment, V6, and the
wrong tier for a data-shaped path. Text or an AST in a cell, applied by re-parsing: a grammar lock
and parse at use (`AGENTS.md`, "ZigZag cell representation"). A side table keyed by an Int64: loses
the witness and `d.vql.step` reuse, the "cells and dims" ruling in memory. Capturing free variables
by reference: conflicts with Q5. Keeping the compile-time expansion only: leaves
`compile_functor.cpp:65` as the permanent answer for any functor not statically known.

**Recommendation: a separate card (ACCEPTED 2026-11-20, and scheduled now).** Reasons it stays
separate: (1) it needs a new opcode and a new value kind, which RP1 does not, and a separate card
keeps RP1's price as quoted; (2) it lifts two existing refusals and so touches the functor path,
tested separately from shapes; (3) it reuses RP1's cells and P1b's walker entirely. The earlier
reason that its consumers were not yet demanded by a journey is overridden by the owner's decision
to do it now; the consumer is then the owner's own use, and the card should still name its first
journey (a path passed to a function) so the acceptance tests have a user to be written from. The
seven items above were asked for individually and each is approved.

## 9. Built: card P1, `ShapeHolds` and path targets (2026-12-02, branch `shapeholds`)

What landed, and where it differs from what the sections above proposed.

- **Opcode 101, `ShapeHolds`**, appended after `ApplyPath` (100); no earlier number moved. Operands:
  the candidate, the handle's cell number, and the three ceilings the compiler read from the
  settings (`vql.shape.max_rules`, `vql.shape.max_depth`, `vql.path.max_steps`); one `Bool` output.
  The VM, mesh decode, vagent and stdlib bounds, and the VQL and VPL name tables agree on it. It is
  mesh-impure (refused at seal naming `ShapeHolds`), not exportable (`cannot export ShapeHolds`),
  refused by raw stdlib calls, refused as a condition or parameter-pipeline stage with the other
  host-state readers, and has **no vagent arity row** (refused by ordinal, as `ApplyPath` is; P4 is
  its own approval).
- **The fold** is `vql/shape_holds.{hpp,cpp}`, read from the rule rank in source order with the
  compiled predicate's rules (`compile_shape_predicate.cpp`): a wildcard resets the masks and sets
  `{*}` or exact, `{}` and `{!*}` are exact, a negated rule is absence on both signs and ignores its
  target. A scalar target compares by value (the walker's `pathTargetMatches`, so one comparison
  serves both), `d.vql.void` never matches, a nested target recurses under `vql.shape.max_depth`, a
  `$name` binder needs only the link, and a `d.vql.via` rule walks its path from the candidate with
  `walkPath` under `vql.path.max_steps` and compares the one cell reached with the neighbour (Q10
  refuses several, Q11 compares by value). The wildcard and exact answers come from the **same mask
  planner as `VqlMaskProbe`**: `planMaskRemovals` was split so its second half,
  `planMaskRemovalsFor`, takes an owner and a rule table instead of operand cells, which keeps the
  read pure. No other VM structure changed.
- **Fuel**: one unit per rule read and per neighbour probe, and the walker's own per-link charge;
  the rule count is bounded across the whole nest, not per level.
- **Witnesses**, three places as for `ApplyPath`. *Specialise time:* `emitShapeHoldsForPathTargets`
  refuses a stale shape, a stale or unmarked path target, and a late rule by name where the query is
  compiled. *Run time:* the opcode checks the handle's marker and the witness of the shape and of
  every nested shape (`staleShapeReason`), then each path target's witness, before reading a rule.
  *Settle copy-out:* a rule's path is a child of the shape, so it is carried out with it and
  `refreshPathWitnesses` rewrites its epoch from the `replaced` map, as for a returned path.
- **`d.vql.via` wiring** (`compile_shape_cells.cpp`): an inline closed functor
  (`{+d.tag: /+d.ref}`), a `let`-bound functor and a variable holding a path value are all minted as
  a path cell linked from the rule on `d.vql.via`. A `$name` inside the path stays refused (it is a
  closure, V6); a closure target stays refused; a late rule still refuses only when a later query
  names the handle. The `d.vql.via` dimension is named with the others when the engine is made.
- **Consumers.** The one VQL consumer is the bare predicate (`[$s]`, `where $s`, `?$s`) of a held
  shape with a path target, which lowers to `ShapeHolds`. Every static consumer (`apply_shape`,
  `project`, composition inside a braced shape, a nested target) refuses such a shape by name, since
  the compile-time table holds the path only as a variable's name and would otherwise compare
  against the path cell itself.

**Deviation from the §8.10 ruling "share where possible, copy where not".** The rule *copies* the
path (`mintPath` from the steps, under the ceiling) in every case and never shares by a box. Why: a
box is an Int64 cell number plus a recorded epoch, and a shared path minted by a program has to be
added to `settle()`'s live set and its box rewritten, which touches `ProgramArea`; the copy needs
none of that, because a child of the shape is carried and re-witnessed by the machinery that already
does so. The price is the path's own cells per path rule (its marker, its witness and a few cells
per step) instead of one box and one scalar. It stays within the ruling's own "copy where not", and
sharing is an optimisation to take if the cell count of path-heavy shapes shows up (RECLAIM R-C
measures it). Open question for the owner: keep the copy, or build the box.

**Not built here:** a VQL consumer other than the bare predicate (so `apply_shape` with a path
target, S2's reader, is still to do); the vagent arity row (P4, built, §11.7); `ShapeProject` (P2).
(W2's requirement that a witness be present on a shape handle was the fourth item here; it is built,
§10.)

## 10. Built: cards W1 and W2, the witness holes (2026-12-02, branch `witness`)

**W1 (views) was already built when the card was picked up.** Gate P's EPOCHREAD card is the
in-graph check §7.2 asks for: the shared resolve routine in `compile_view_steps.cpp` reads the
handle's `d.vql.epoch` rank, requires both witnesses to be present Int64s, and compares each with
`EpochOfCell` of the source and view the boxes name, refusing by name (`viewWitnessMissingReason`,
`viewNumberReusedReason`). Every consumer of a handle's cells goes through that routine, so the
"copied by value" case refuses at the step. The coordinator plan's gate O line ("a handle copied by
value without its witnesses is unchecked") was superseded by gate P and is stale. The pin (57 ops
per step site, 183 for a one-step program) already includes the check, so nothing was re-measured or
re-pinned. What was missing was the acceptance test for the integer round trip:
`VqlViewEpochGraphTest.AHandleRebuiltFromItsNumbersRefusesOnEveryBlindRoute` (fresh boxes holding
live numbers, no witness rank, stored in the data, stepped through every blind route).

**W2 (shapes).** `staleShapeReason` no longer treats a missing `d.vql.epoch` as "unchecked": a shape
with no witness, at the handle or at any nested level, is refused by name
(`shapeWitnessMissingReason`: "has no epoch witness"). Every reader goes through it: the
compile-time consumers (`shapeOfHandle`, `emitShapeHoldsForPathTargets`), the `ShapeHolds` opcode
(handle and every nested shape, before any rule is read), the interning lookup (`heldShapeEqualTo`,
which had its own stricter test, now redundant and removed) and the collector's liveness test. The
wrap half was already complete: `registerShape` writes the witness through `fillShapeCells` at every
level, for compile-time and run-time shapes alike, so no minting site changed. Tests:
`vql_shape_holds_test.cpp` (handle, nested and copied-by-value handle at run time),
`vql_shape_cells_test.cpp` (every static consumer, nested, interning).

**The stale-number hole (owner ruling, handle-refuse card).** A stale handle number that now names
an *ordinary* cell carries no shape marker, so no witness is consulted. The owner ruled that
wherever a shape handle or a path handle is *expected*, an operand that is not a marked handle of
that kind is refused by name ("is not a shape handle", "is not a path handle") and never read as a
plain value. Built for the run-time route: `ShapeHolds` (a number past the arena, one naming an
ordinary cell, a path handle where a shape is expected) and `ApplyPath` (the same, and a shape
handle where a path is expected) refuse as above; the compile-time consumers of a handle-expecting
position (`shapeOfHandle`, `shapeOfVariable`, nested targets, `apply_shape`, `project`, composition,
`emitShapeHoldsForPathTargets`) already refused an unmarked operand and now say so by name. Tests:
`vql_shape_holds_test.cpp`, `vql_path_value_test.cpp`. **One position is ambiguous and was not
changed:** a bare `[$s]` predicate. The grammar lets a variable there be a plain value (its
truthiness) as well as a shape, so a variable bound to an ordinary cell is a legal value and the
compiler cannot tell it from a stale handle number;
`AStaleViaShapeNumberAtAReusedNumberIsNotTheShape` still answers `{a,b}` and now says why. Closing
it needs a further ruling (for example a handle table keyed by epoch-qualified references, or a
typed marker on a variable that held a handle).

## 11. Owner rulings, 2026-12-02 (after S1, the `d.vql.dim` edge, the probe and the handle refusal)

### 11.1 S2 cost ratio, set before S2 runs (answers §7.1's cost test)

*Ruling.* The acceptable run-time rule-reading overhead, as a ratio of the operation's own cost, is
a **median of at most 0.25 and a worst case of at most 1.0**, over the §7.1 corpus, **excluding
cases where the rule count is more than 10x the subject's cell count**. The primary measure is VM
fuel (cycles), the V0 discipline, with a wall-time check beside it. The same bounds apply to
`apply_shape`.

*Reason.* Fuel is deterministic and the same on every machine, so a bound on it cannot be met by a
quiet run; wall time is what a user feels, so it stays as a check that can fail the result but not
pass it alone. The exclusion is there because the ratio is meaningless when the rules dwarf the
subject: the fold then dominates by construction, and `copyTopology` has nothing to amortise it
over. Those cases are still reported, only not scored. Fixing the numbers before the probe is read
is what §7.1 asked for, so the result cannot choose its own threshold.

*Refused.* A single bound on the mean (one bad case hides in it), and wall time as the primary
measure (it moves with the load of the machine; the benchmarks in this tree are already load-flaky).

### 11.2 The bare `[$s]` stale number (closes the open point of §10)

*Ruling.* Accepted as it is, and documented as a **host-rule breach**: a host that keeps a raw cell
number across a reclaim has broken the rule of §7.4 (bind, pass as context, register or raise), and
the engine does not detect it. A bare `[$s]` over a number that now names an ordinary cell answers
as a plain value.

*Reason.* The grammar gives a variable in that position two legal readings, so the compiler cannot
tell the stale number from a value, and the only complete closure (below) is a core change for a
case that follows from a host already outside the contract.

*Refused, not approved.* Epoch-qualified handles (option c: a handle table keyed by epoch-qualified
references, so a stale number cannot name a live cell). Recorded as a possible later core card; it
needs its own approval and has none.

### 11.3 Probe issue H: `ShapeHolds` charges one cycle per rule read (built, 11.3.1)

*Ruling.* `ShapeHolds` will charge **one VM cycle per rule read**. This is a core change and it is
approved; a separate card will build it.

*Reason.* The probe saw 0.6 s per candidate at the worst case with nothing to stop it but the 4096
rule ceiling. Charging in the VM puts the work under the one budget every other opcode already
answers to, so fuel, the S2 measure of 11.1, sees it.

*Refused.* The engine setting an arena work limit per run: it is a second budget beside fuel, it
measures a different thing from what the VM reports, and every host would have to set it.

### 11.3.1 Card H, built (2026-12-02, branch `shapefuel`, commit `7122e83c`)

`ShapeHolds` now charges the run's cycle budget: the step's own cycle plus **one cycle per rule
read**, at every nesting depth, and one per step of a `d.vql.via` path it walks. The opcode asks the
VM (`VortexVM::chargeCycle`, `vortex_vm.cpp`), and `run()` folds the surcharge into its count, so
`maxCycles` and `totalCycles()` agree. When the cycles are spent the opcode ends in the same
`Exceeded max cycles` result `run()` ends in, which the query layer already sorts as a budget; no
new refusal and no arena work limit was added. A step called directly, outside `run()`, has no
budget and is counted but not stopped, as before. The figures before and after are in §2.6.7.

### 11.4 Approved follow-up cards (status: H, the nested edge and P5 built, SHAPEDEFAULT built, the rest not started)

1. **`ProgramArea::mintedDimensions` and core dimensions.** It is suspected to ignore core
   dimensions in general, not only the shape dimension: confirm, then fix.

1. **Arena growth with deep composed nests: built (2026-12-02, branch `shapenested`, commit
   `552a824a`).** A rule whose target is a variable holding exactly one witnessed, non-late shape
   handle now carries a `d.vql.nested` edge to an Int64 box naming that handle, instead of a copy of
   its rules (`compile_shape_cells.cpp`, `singleHeldShape`, `shareHeldShape`). A literal nest is
   still the rule's own copy. The ceilings are charged as the copy was (depth and rule count of the
   inner expansion), so what was refused is still refused.

   - *Box, and why.* `link()` evicts a neighbour and a cell has one a side, so a direct link would
     take the handle from every other rule that shares it (the same reason as §7.5.9). A reader
     tells a box from a copy by the Int64 value (`nestedShapeOf`). Cost: one cell a level.
   - *Readers* follow the box and check the inner handle's own witness in the same pre-walk:
     `staleShapeReason`, `hasLateRule`, `viaTargets`, `ShapeHolds`. A missing or stale inner witness
     refuses "a shape nested in a handle has no epoch witness", and a box naming no cell refuses by
     name. `refreshShapeWitnesses` and `ruleDimensionBoxes` do not follow it: a shared handle is
     refreshed and rewritten as a handle in its own right.
   - *Reclaim* reaches each box's handle, so only the outer handle held keeps the whole nest alive,
     and rewrites the box from `Reclaimed::moved` after the swap. Handles are now walked whether or
     not the compiler's table records them (a host-bound handle's boxes were unreached before).
   - *Settle* carries a program-minted shared handle out with the shape that names it, once, and
     points each copied box at the copy (`ProgramArea::settle`); an older handle is left in place.
   - *Cycles:* rules read through the box are charged one each as before; §2.6.7's counts are
     unchanged (a shared nest costs what the copy cost; `ASharedNestsRulesAreChargedAsTheCopysAre`).
   - *Depth beyond 3:* the "compiled shape predicates support only scalar literal or nested literal
     targets" refusal is the static lowering reading the literal table, not the cells. The edge does
     not remove it, but a run-time `ShapeHolds` apply of a deep composed handle is now cheap in
     cells.

   Measured with `vql-shape-probe --growth` (cells added by minting the handle, composed nest):

   | depth | copy by value | `d.vql.nested` |
   | ----: | ------------: | -------------: |
   |     1 |            24 |             17 |
   |     2 |            48 |             26 |
   |     4 |           120 |             44 |
   |     8 |           360 |             80 |
   |    16 |         1,224 |            152 |
   |    32 |         4,488 |            296 |
   |    64 |        17,160 |            584 |

   The copy column includes the §7.5.9 dimension box (15,015 without it). The growth is nine cells a
   level. Held-only reclaim at depth 64 keeps 716 cells (the whole shared nest is alive, as it must
   be), where copying left 652. *Refused alternative:* keep copying by value and ask users to drop
   intermediate variables; it costs $O(n^2)$ cells and a lasting leak until they do.

1. **Card SHAPEDEFAULT (§11.15): rulings final 2026-12-16, building on branch `shapedefault`.** A
   shape-literal "only when absent" rule, `+d.x ?: v`; replaces Q8. Predicate and project refuse by
   name; a default in a view is accepted as V1.

### 11.5 Card P5, `std:shape` built (2026-12-02, branch `stdshape`, commit `c9f6ceb9`)

`std:shape` is two Vortex graphs minted by `VortexStdLib::buildShapeModule` (`vortex_stdlib.cpp`),
registered in `bootstrap` beside the other modules. Nothing new in C++ beyond that registration: no
opcode, no change to `ShapeHolds`, no VM change, no host function. The approved set is `holds` and
`first`; the design named no wrapper list, so this is the proposal that was built.

| wrapper | parameters, in order                                                                | answers                     |
| ------- | ----------------------------------------------------------------------------------- | --------------------------- |
| `holds` | candidate number, handle, `maxRules`, `maxDepth`, `maxPathSteps`                    | Bool                        |
| `first` | anchor number, dimension, direction, handle, `maxRules`, `maxDepth`, `maxPathSteps` | `found` Bool, `cell` number |

- *Why Vortex.* `holds` is `Nop`, `CellOfInt`, `ShapeHolds`. `first` is `Nop`, `CellOfInt`,
  `RankBegin`, then `IteratorNext`, `BranchFalseCell` and `ShapeHolds` in a loop: control flow
  around the one predicate, the rank walk view dispatch uses. The entry is a `Nop` because
  `VortexStdLib::call` refuses a cell-number opcode as an entry (`RawStdlibCallsRefuseIt`); the
  graphs are also callable from a program through `routineInputs`.
- *What it does not do.* The handle and the three ceilings go straight into `ShapeHolds`' operands,
  so the marker, the epoch witnesses (nested boxes included), the unmarked-number refusal and the
  per-rule cycle charge of card H all apply as they do to the bare opcode. The wrappers hold no
  default ceilings: a caller passes the values it read from the settings (P3), so no number is
  written in the stdlib. Only the candidate (`holds`) and the anchor (`first`) are numbers, turned
  into references by `CellOfInt`; `first`'s candidates are the iterator's own references.
- *`first`.* Walks the rank after the anchor along a dimension and direction and stops at the first
  cell `ShapeHolds` accepts. `found` is the iterator's presence flag and `cell` its item slot, so an
  exhausted rank answers `found` false and no stale cell. It is a call-time loop: through
  `VortexStdLib::call` it runs under that call's 100-cycle cap, so a long rank needs a program that
  runs it under its own budget. A run stopped inside the loop leaves its iterator owning the VM's
  one stream cursor until the cursor is retired (existing VM rule).
- *Cost.* `holds` is the opcode's cycles plus two (the entry and the `CellOfInt`).
- *Refused, not built.* A `filter` wrapper: it would mint a stream or a chain of cells, and
  `std:functional/filter` copies values, which loses the cell identity `ShapeHolds` tests.
- Tests: `tests/xuzz/vql_std_shape_test.cpp` (answers equal to the opcode, charges, fuel, unmarked
  numbers, stale and missing witnesses, a composed `d.vql.nested` shape).

### 11.6 Card APPLYSHAPE: static consumers, and the opcode (built 2026-12-02 and 12-03, §11.8)

The card asked two things inside the approval boundary (no opcode, no run-time `apply_shape`
mutation, no P2): path-target shapes in the compiled consumers where the lowering can resolve them,
and deep composed nests through the existing `ShapeHolds` where only a predicate is needed.

**Built** (branch `applyshape`).

- *(a) `apply_shape` assigns a held path target* (`compile_semantic_shape.cpp`,
  `compile_shape_value.cpp`). While `apply_shape` resolves its shape, `shapeOfHandle` no longer
  refuses a handle with `d.vql.via` rules: `recordViaPaths` reads each path cell from the handle's
  cells, checks it is a rootless path with a live epoch witness (refusing by name otherwise) and
  records it against the table rule's target expression, which every flattened copy of the rule
  shares. The lowering then applies the path to each subject with the existing `ApplyPath` opcode
  (`emitApplyPath`, whose run-time witness check and walker charges apply) and requires exactly one
  cell (`emitExactlyOneCell`: "reaches no cell" and "reaches several cells" assertions). The mask,
  the reciprocal-collision check and the mutation group are the existing ones. A handle composed in
  braces (`{ $held, +d.tag }`) works for the same reason. The records are per call and restored on
  exit, so a nested call cannot clear them and no other consumer sees them.
- *(b) a shape that only the reader can test is tested by it* (`compile_shape_cells.cpp`,
  `compile_shape_predicate.cpp`). `runTimeShapeHandle` replaces the path-only test: a single held
  handle with a path target, or one that shares another handle by a `d.vql.nested` box, lowers to
  `ShapeHolds` as a bare predicate (`[$s]`, quantifiers, `?$s`), and as the target of a braced
  predicate rule (`[{ +d.n: $held }]`: the target stays a name and the neighbour is tested with
  `ShapeHolds`, validated as one rule, charged at run time). The cause of the old refusal was that
  the compile-time table keeps a composed target as the *name* of a variable in the scope the handle
  was made in, which a later query does not have; the cells do not need the name. It is now routed
  by what the cells hold, not by a depth, so there is no new depth constant. The static lowering
  stands for every shape with neither a path target nor a box. Refusals by name keep their messages:
  stale, late, unmarked, a stream of several handles one of which has a path target.
- *Cycles.* `ShapeHolds` charges one cycle per rule read through a box as before; a deep composed
  predicate is stopped by the executor's cycle limit, and a path assignment charges the walker's own
  per-link cycles.

**Refused, by name, and why.**

- `project` of any shape with a target, a path target included: `project` takes a mask and refuses
  every target (scalar ones too), so a path target is refused as "path target (d.vql.via)", not
  lowered. A target-filtering `project` is P2, which is not built.
- A path target on a nested rule, in `apply_shape`: nested assignment is unsupported, and the path
  is tested whole by `ShapeHolds`.
- A path target composed into a shape that is then nested or minted under another rule
  (`{ +d.n: $held }`) or composed into a bare predicate beside other rules: refused as before, since
  no handle holds the combination.
- A path that reaches nothing or several cells when assigned: a run-time assertion (the reader
  answers no match for nothing, and refuses several, Q10).

**Waits on the opcode decision.** Run-time `apply_shape` of a handle (a handle not known while the
query is compiled, a handle from another session, a computed or late rule) needs a new mutation
opcode, since `compileSemanticShapeCall` emits `VqlMaskLinks` and `Link` with fixed-arity operands
and no reader takes a rule cell. It would have to cover: the subject stream; the handle number and
the three ceilings, as `ShapeHolds` takes them; the marker and epoch witnesses of the handle, every
nested shape and every path; the mask, folded from the rule rank as `planMaskRemovalsFor` does, over
a stripped copy of the rules; per assignment rule (a signed, non-negated, non-bidirectional
dimension rule) the target read by kind, namely a scalar boxed fresh per subject (`VqlBoxScalar`'s
reading), a path applied to the subject (`ApplyPath`'s walker) with the exactly-one rule, and the
void and binder kinds as no assignment; refusal of nested, pivot, computed and late rules; the
`d.clone` refusal; the reciprocal-collision check across subjects and rules; one mutation group so a
refusal leaves the subject untouched; one cycle per rule read and the walker's own charges;
mesh-impure and not exportable, as `ShapeHolds` is. Run-time `project` (P2) waits on the S2 verdict.

Tests: `tests/xuzz/vql_shape_consumers_test.cpp` (15 tests: held, variable-held and composed path
assignment against the inline literal and `ShapeHolds`, per-subject paths, the refusals above, deep
composed predicates against their literal nests at depths 1 to 12, a handle held across queries, a
braced target, cycle growth and the cycle limit, and a stale shared handle).

### 11.7 Card P4, vagent arity rows built (2026-12-03, branch `p4arity`)

Two rows in the arity table `mintMetaBindSet` mints (`apps/common/xanadu/vagent/meta.cpp`), and
nothing else: no opcode, no VM change, no change to what `ApplyPath` or `ShapeHolds` do.

| opcode (ordinal)   | inputs                                                       | outputs | variadic |
| ------------------ | ------------------------------------------------------------ | ------- | -------- |
| `ApplyPath` (100)  | subjects, path handle number, step ceiling                   | 1       | no       |
| `ShapeHolds` (101) | candidate, handle number, rule, depth and path-step ceilings | 1       | no       |

- *Why these counts.* They are the counts the VM enforces (`executeStreamOpcode`'s `applyInputs` and
  `executeShapeHolds`' `shapeHoldsInputs`), so a graph vagent accepts is one the VM does not refuse
  for arity. Both are fixed, so a missing or extra operand still refuses by "wing arity differs".
- *The forgery worry that kept `CellOfInt`, `IntOfCell` and `EpochOfCell` out.* Those three turn a
  constant number into a reference. These two take a number but only read through it, and refuse at
  run time a number that is not a cell's own birth operation or whose epoch witness is missing or
  stale (`ApplyPath`: "names no cell of this arena"; `ShapeHolds`: the marker and witness checks of
  §10). A forged number therefore reaches a refusal and no foreign cell. Neither is on the impure
  list, as `ProjectTopology` and `VqlMaskProbe` are not: they write no Structure operation.
- *`ShapeProject` (P2)* is not built, so it has no row; the row is owed with the opcode.
- *Unchanged.* Mesh-impure, not exportable and the stdlib refusal of raw calls stand, as does the
  decode ceiling (101) that vagent, the VM and the mesh share.

Tests: `tests/xuzz/vagent_arity_test.cpp` (both kinds leave the deliberately-refused list; operand
and output counts, exact and not variadic; not impure), `tests/xuzz/vql_shape_holds_test.cpp` and
`tests/xuzz/vql_path_value_test.cpp` (a graph holding the opcode validates run-reachable and then
runs to the same answer as a direct step; the wrong operand count refuses), and
`tests/xuzz/opcode_tables_agree_test.cpp`, which walks every ordinal and checks the VM decode, the
mesh decode, the VQL and VPL mnemonics (named once each, none past the top) and vagent's ceiling.

### 11.8 Card APPLYOP, `ApplyShape` built (2026-12-03, branch `applyop`, commit `0be5fdbe`)

The opcode §11.6 listed under "Waits on the opcode decision", built as that list states and nothing
beyond it. **Opcode 102, `ApplyShape`**, appended after `ShapeHolds` (101); no number moved.

- *Operands.* Five inputs: the subject stream, the handle's cell number, and the three ceilings
  (`vql.shape.max_rules`, `vql.shape.max_depth`, `vql.path.max_steps`), the last four Int64; one
  stream output, the subjects, masked and assigned. It is a stream opcode as `ApplyPath` is
  (`vortex_streams.cpp`; the body is `VortexVM::executeApplyShape`, `vortex_apply_shape.cpp`).
- *Reader.* `vql/shape_apply.cpp` reads the rule rank into a plan, with the rule reader and the mask
  fold now shared with `ShapeHolds` (`vql/shape_rules.cpp`), so the two cannot disagree. The mask is
  the fold over the rules with targets stripped, applied by the planner and writer `VqlMaskLinks`
  uses (`removeMaskedLinks`, split out of `executeVqlMaskLinks`). A wildcard drops pending
  assignments and a later rule on the same signed edge replaces an earlier one, as the static fold
  does. A scalar target is boxed fresh for each subject; a path target is walked from the subject
  under `vql.path.max_steps` and must reach exactly one cell ("reaches no cell" and "reaches several
  cells" refuse by name, with the static program's words); void and binder rules assign nothing.
- *Refused by name:* nested, pivot, computed and late rules; a negated or bidirectional rule with a
  target; the `d.clone` dimension; a handle, nested shape or path whose marker or epoch witness is
  missing or stale (checked before the first rule is read); a number that is not a shape handle.
- *Reciprocal check* across subjects and rules (`reciprocalCollision`): the static lowering's
  pairwise asserts, computed with hash maps instead of a quadratic loop, same message ("shape
  assignment collision"). One difference, which refuses less and never more: the static form refuses
  at compile time a single static subject assigned in both directions of one dimension unless both
  targets name one variable; the opcode, which cannot see names, accepts it when the claims do not
  clash.
- *Atomicity.* The step is one `ArenaSavepoint`: boxes, masks and links are undone on any refusal;
  the compiler also brackets it in a mutation group, as every writer is, and the opcode counts as a
  source mutation for guards.
- *Cycles.* One per rule read plus the walker's per-step charge, through `ShapeCycleCharge`, ending
  in the usual `Exceeded max cycles`.
- *Mesh-impure, not exportable, refused by raw stdlib calls*, as `ShapeHolds` is. vagent: a fixed
  arity row (5 in, 1 out) and on the impure list, since it writes links (P4's rule: a `pure`
  fragment may not hold one).
- *Routing* (`runTimeApplyShapeHandle`, `compile_shape_cells.cpp`; `compileSemanticShapeCall`): a
  bare variable holding exactly one shape handle that the compile-time table has no record of, or
  one that shares another handle by a box, lowers to `ApplyShape`. The query is planned once with no
  budget so every refusal above is raised where it is compiled, before anything has changed. Every
  shape the static lowering reads (literals, recorded handles, path targets, compositions) stays
  static.

*Equivalence.* `tests/xuzz/vql_apply_shape_opcode_test.cpp` makes the handle in one engine (which
records it, so the static lowering applies it) and applies it again from a second engine over the
same core (which does not, so the opcode does), over 28 shapes (presence, negated, exact,
bidirectional, scalar of each type, replaced and wildcard-dropped assignments, path targets) on one,
two and four subjects, and compares the links of every subject and what it reaches. Composed shapes
to depth 12 give the same result.

*S2 probe against the real opcode* (`vql-shape-probe --s2 --s2-filter assign --repeats 11`, the
probe now lowering `apply_shape(##/d.items, $held)` through a second engine and running the whole
program, so the denominators are the same two whole programs; data in
`.logs/w1/applyop/apply2.tsv`). Differential: agrees on all 33 cases; rollback ok.

| measure (opcode program / static program) | median |  worst | scored cases |
| ----------------------------------------- | -----: | -----: | -----------: |
| cycles (primary)                          | 0.0532 | 0.3777 |           28 |
| arena fuel                                | 0.0639 | 0.1997 |           28 |
| wall                                      | 0.0525 | 0.4482 |           28 |

Against the owner's bound (median at most 0.25, worst at most 1.0, cases of more than 10 times as
many rules as subject cells excluded) all three pass. The ratios are larger than §7.1.1.4's (0.0004
and 0.016) because that figure priced the fold alone and this the whole program, subject stream
included.

*Not built:* `ShapeProject` (P2), which keeps its refusal.

### 11.9 Card P2, `ShapeProject` built (2026-12-03, branch `p2project`, commit `bb7dfc35`)

*What the design required.* P2 (§3.2) is one opcode: `ShapeProject(stream, shape) -> stream`, the
`project` of a handle read at run time. It folds the rule rank to an `EdgeSelection` (the fold of
`compileProject`) and calls the unchanged `copyTopology`; same family as `ProjectTopology` (mints
cells each run, not mesh-pure, refused at seal by name). `project` takes a mask only, so P2 as
written does not lift the refusal of a rule with a target: it is lifted for the handle's *source* (a
handle the static lowering cannot read), not for targets. A target-filtering `project` would be a
different operation and is not built; both paths refuse it by name. Nothing else was needed: no
change to `ArenaManifold` link semantics, to reclaim, or a second opcode.

*The owner's condition.* S2 (§7.1.1.5) failed the cost bound at one scored case, on cycles alone:
4096 rules over 1,041 cells, ratio 13.3, while fuel and wall were about 0.001. The owner accepted
the bound as met on the condition that P2 charge one cycle per cell it copies, as card H charges
`ShapeHolds` one per rule read (§11.3), so cycles reflect the copy work. That is built for **both**
paths so they stay comparable: `copyTopology` takes an optional charge (`TopologyCharge`), asked
once for each distinct cell the walk finds, which is each cell the copy will mint. It is asked
during the walk, before the first copy is minted, so a run out of cycles ends in the usual
`Exceeded max cycles` with no cell and no trail left behind (`ArenaManifold` is untouched; a new
`TopologyCopyRefusal::OutOfCycles` carries it back). `VortexVM::projectStream` is the one body
`ProjectTopology` and `ShapeProject` share, so what they copy and what it costs cannot differ.

- *Opcode 103, `ShapeProject`,* appended after `ApplyShape` (102); no number moved. Five inputs, the
  subject stream, the handle's cell number and the three ceilings (as `ApplyShape` takes them), one
  stream output of detached copies. `VortexVM::readShapeOperands` now checks those operands for both
  opcodes. Body: `vortex_shape_project.cpp`; the plan: `vql/shape_project.{hpp,cpp}`
  (`planShapeProject`), over `readHandleRules` in `vql/shape_rules.cpp`, the rule reader
  `planShapeApply` now shares (witnesses of the handle, nested shapes and paths before the first
  rule, one cycle per rule, the rule ceiling).
- *Refused by name:* a rule with any target (scalar, path, void, binder, nested: "project accepts
  dimension masks; use apply_shape for target assignments", naming the rule), a pivot, computed or
  late rule, a handle or nested shape or path whose marker or witness is missing or stale, a number
  that is no shape handle, the rule ceiling. A refusal leaves no cell.
- *Routing:* `runTimeApplyShapeHandle(expression, projects)` from `compileSemanticShapeCall`, the
  same predicate `apply_shape` uses: a bare variable holding exactly one handle the compile-time
  table has no record of, or one that shares another by a box. The plan is read once with no budget
  where the query is compiled, so every refusal is raised before anything is minted. Every shape the
  static lowering reads stays static, a path target included (refused as before).
- *Name tables:* VQL `SHAPEPROJECT`, VPL `SHAPE_PROJECT`, the VM and mesh decode ceilings, the
  stdlib raw-call refusal, `exportProgram` ("cannot export ShapeProject"), `mesh_evaluator` impure
  and refused at seal, all by name, and `opcode_tables_agree_test.cpp` passes with no gap added.
- *vagent:* an arity row, 5 in, 1 out, fixed, and the ceiling scalar moves to 103 (P4's "owes a
  row"). **Purity decided as `ProjectTopology` is: not on the impure list.** It mints cells and
  writes no link of any existing cell; `ApplyShape` is impure because it writes links. A forged
  number reaches a refusal, as `ShapeHolds`' does.

*Effect of the per-cell charge on existing tests and limits.* None of the 5,263 `xuzz_test` tests,
267 `zigzag_test` or 841 `gleditor_test` tests that passed before changed result (the same 11, 1 and
1 failures as the baseline); no existing test pinned a `ProjectTopology` cycle count, and no limit
was raised. The default executor budget (`QueryExecutionOptions::maxCycles`, 100,000) now bounds a
`project` at about that many copied cells, where before a copy of any size cost one cycle; that is
the intended effect, and the new tests pin it (a copy of N cells costs `1 + N`, a spent budget mints
nothing). Cycle counts of every `project` program rise by its copy size and by nothing else.

*S2 against the real opcode* (`vql-shape-probe --s2`, one run, data in `.logs/w1/p2/project1.tsv`;
the probe now lowers `project(##/d.items, $held)` through a second engine and runs the whole
program, so overhead is the opcode program less the static program over the same subjects, which is
the rule reading alone; differential: agrees on all 68 `project` cases, rollback ok). Over the 60
scored cases (8 excluded by the 10x rule):

| overhead / static program | median |  worst | bound            |
| ------------------------- | -----: | -----: | ---------------- |
| cycles (primary)          | 0.0191 | 3.0386 | 0.25 median, 1.0 |
| arena fuel                | 0.0044 | 0.1304 | 0.25 median, 1.0 |
| wall                      | 0.0126 | 0.3016 | 0.25 median, 1.0 |

*The 4096-rule, 1,041-cell case.* Static program cycles went from 307 to 1,348 (the old 307 plus
1,041 copied cells), so the ratio fell from 13.3 to **3.04**; fuel is 0.0010 (4,096 of 4,266,167)
and wall is below the noise (the opcode program ran faster than the static one in that row, 7.3 s
against 12.5 s, so the clamped overhead is 0). It is still above the literal 1.0 on cycles, because
4,096 rule reads are 4,096 cycles against a copy of 1,041 cells: the charge brings the ratio near
the rules-to-cells ratio of the case (3.9) and cannot do more, as each is one cycle per unit. The
owner accepted the bound as met on the charge being built (above), so this is a finding for the
record and not a reopened gate. Every other scored case is at most 0.765 on cycles
(`exact {!*, +...}` over 64 rules and 18 cells), and the median over the 59 other scored cases is
0.018. Wall figures are from one run under a load average that moved from 3 to 14 while it ran;
cycles and fuel are deterministic.

Tests: `tests/xuzz/vql_shape_project_opcode_test.cpp` (24 tests: 28 shapes against the static
program over one, two and four subjects, composed handles to depth 12, a handle held across queries,
static handles staying static, targets and shared nests refused by both paths with nothing left
behind, late and pivot rules, stale and missing witnesses of the handle and of a nested shape,
non-handles, the rule ceiling, malformed operands, the `1 + rules + cells` cycle count of
`ShapeProject` and `1 + cells` of `ProjectTopology`, spent cycles in the fold and in the copy, a
cycle-limited query, and every name table), `opcode_tables_agree_test.cpp` and the ceiling constants
of six other tests moved to 103.

### 11.10 Card COMPUTEDVAL, computed rules by value (built 2026-12-03, branch `computedval`)

*Approval.* The owner approved route (a) of §8: a computed rule `+d.x := expr` is evaluated once,
where the shape is minted, and its value is stored in the shape's cells as an ordinary target. §8.2
is the reading; §8.3 (route (b), closure re-entry per candidate) is **not approved and nothing was
built toward it**. No opcode, no VM re-entry, no change to `ArenaManifold` link semantics or reclaim
and no opcode table row was needed. Pivot and late rules keep their refusals.

*What a computed rule is now.* At the mint of a shape (`fillShapeCells`, `capturesByValue` in
`compile_shape_cells.cpp`) a computed rule whose expression reads no candidate and which is made
outside a loop or function body is written exactly as the plain rule `+d.x: expr` is: the rule cell,
its `d.vql.dim` edge, one fresh scalar on `d.vql.target`, kind `dim`. It is the same
`emitShapeTargetCapture` graph code (§8.2's one-value iterator pair and `VqlBoxScalar` copy), with
two differences set by `TargetCapture::Computed`: an empty result refuses instead of becoming the
`d.vql.void` rule, and the messages name the computed rule.

*What the expression may reference at mint.* Anything the query compiler can evaluate where the
shape is made, in the scope there: bound variables (scalars and cells), paths rooted at a variable
or at `##`, functions and arithmetic, version pins (read at the pin and frozen). A cell is read for
its scalar, so a cell-valued result is copied (§8.2, "the value is copied, not the cell").

*What it may not reference, and the refusal.*

| expression                                               | refusal (by name)                                                                                           |
| -------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------- |
| reads the candidate (`./...`, a partial path or functor) | kept as a dynamic-view rule; every shape reader refuses: "per-candidate computed rules need route (b)"      |
| an unbound `$name`                                       | "computed shape rule 'd.x' names $t, which is not bound: a computed rule reads a value and never binds one" |
| a name holding a path, shape or view handle              | "... holds a path, shape or view handle and not a scalar"                                                   |
| a shape literal or a closure                             | "... has a shape or a closure as its value ... Per-candidate computed rules need route (b)"                 |
| made in a loop, function body or frame                   | not captured (one handle cell serves every turn); readers refuse with the route (b) wording                 |
| zero values                                              | run-time assertion "computed shape rule 'd.x' yields no value; ... expected one"                            |
| several values                                           | run-time assertion "one cardinality violation: computed shape rule 'd.x' yields several values"             |
| a handle reached through a path (no scalar content)      | not detected: copied as the empty text it reads as, as a plain `d.x: expr` target is (a known limit)        |

Zero is refused where a plain rule keeps it as `d.vql.void` ("never matches", spec l.666): `:=`
asserts a value, so an empty one is an authoring error and a presence-only or never-matching rule
must not appear from it silently. The mint is one graph run, so every refusal leaves no shape: the
program stops before the rule is linked to a handle that is returned.

*Witnessing a cell-valued result.* The stored target is never the source cell: it is a fresh scalar
child of the rule, so it needs no witness of its own and lives and dies with the handle, whose epoch
witness (W2) is checked by every reader as for a literal shape. Editing or releasing the source cell
cannot change or dangle the shape (`ACellValuedResultIsCopiedAndTheHandleStaysWitnessed`).

*Cost, charged at mint.* The evaluation, the one-value check and the copy are graph ops of the
program that makes the shape, so they are charged against that run's cycle budget and fuel as any
ops are; a mint that runs out of cycles ends in the usual `Exceeded max cycles` with no shape. A
reader pays what it pays for a literal rule: one cycle per rule read (§11.3), no extra read and no
VM re-entry. Measured by `ACostIsChargedAtTheMintAndAReaderPaysALiterals`: the mint costs more than
a literal's, the `[$s]` read of a computed and of a literal shape cost the same cycles.

*How readers see it.* `ShapeHolds` (101) and `ApplyShape` (102) read a `dim` rule with a scalar
target, so a computed rule matches and assigns as `+d.x: value`. `ShapeProject` (103) refuses it as
it refuses every target: "project accepts dimension masks; use apply_shape for target assignments",
naming the rule. The static lowering keeps reading the table, where a computed expression would be
read again at the consumer, so a held shape with a computed rule is routed to the opcodes
(`holdsComputedRule`, in `runTimeShapeHandle` and `runTimeApplyShapeHandle`): the cells hold the
value and the opcode reads it. A dynamic view still reads the table's expression, per source, as
before (§4.10.2): the same `{ +d.x := ... }` literal is a shape value here and a view rule there.

*Composition, and one limit.* A computed shape nested as a target of another (`{ +d.ref: $inner }`)
is shared by a `d.vql.nested` box and read through it, so the value stays the one captured. A shape
composed by spread (`{ $inner, +d.z }`) is a new literal: its computed rule is evaluated again in
the composing scope, as a plain `+d.x: $n` target already is (§11.4, the compile-time table keeps
expressions). The value is then the one of the composition, not of `$inner`; nest it to keep the
captured value.

*Refused alternative.* Route (b): hold the expression in the shape and re-enter the VM for each
candidate. It needs a code value per rule (V6's closure lifetime), a reader that can run code and
witnesses on every captured binding (§8.3). Every per-candidate computed rule is refused with
"per-candidate computed rules need route (b)" until a spike finds use cases and the owner approves
it.

Tests: `tests/xuzz/vql_computed_shape_test.cpp`.

### 11.11 Card OPDESC, one opcode descriptor table (built 2026-12-03, branch `opdesc`)

Before this card each Vortex opcode was described separately in seven places: the VM's operand
checks, the VM and mesh decode ceilings, the export refusals, the stdlib raw-call refusals, vagent's
arity and impure tables, the VQL mnemonic table and the VPL mnemonic table.
`opcode_tables_agree_test.cpp` existed only to catch them drifting, and its allowlist recorded the
drift (VPL named no ordinal in 47-66 or 69-80, VQL none of 80, 93, 94). The owner approved hoisting
all of it into one table; this card does that, and absorbs the "fill the mnemonic gaps" card.

*The table.* `apps/common/xanadu/vortex/opcode_table.hpp` (the enum moved to `opcode_kind.hpp`,
verbatim; ordinals unchanged). `describe(OpcodeKind)` is a `constexpr` switch with one case per
enumerator, no `default`, and `-Wswitch` raised to an error by pragma, so an enumerator without a
row does not compile under clang or gcc, whatever the project's warning flags (checked by appending
an enumerator to a copy). `opcodeTable` is the array of rows indexed by ordinal, and
`static_assert`s check that ordinals are contiguous and that each row's `kind` is its index. An
unknown ordinal looks up as `std::optional` (`opcodeKindAt`, `opcodeInfoAt`); `lastOpcode` and
`opcodeCount` are computed from the table. A row holds: the enumerator's spelling (`identifier`, for
diagnostics), the canonical mnemonic `name`, `in` and `out` as `OperandCount` (fixed, or a head plus
groups of a stride: `atLeast` and `pairsAfter`), a `Family` (frame, closure, guard, scope, VQL
scalar, probe, contract, resume), `meshRunnable`, `impure`, `vagentValidates`, `stream`,
`readsHostState`, `outputPublication` (`Value`, `Reference`, `AtomicReference`, `Executor`,
`Structural`), `publishesReference` (exactly the two reference routes), `preservesTypedRegisters`,
`frameCondition`, `transactionalProbe`, `typedRegisterCarrier`, `rawOperandSnapshot`,
`sourceMutatingFrom`, and three optional refusal texts (`meshRefusal`, `exportRefusal`,
`rawCallRefusal`; `exportable()` is "no export refusal"). OA-P added the publication/policy fields:
the first two distinguish generic reference publication from handlers that publish themselves and
from structural outputs; the rest move the VM's typed-register, raw-snapshot, frame-condition and
atomic-probe policy out of per-opcode VM lists. `publishesReference` is a compile-time-checked
consequence of `outputPublication`, not an independent guess.

*Consumers, copies deleted.* The VM decode (`getOpcodeKind`, `registerProgramOps`) and the mesh
decode use `opcodeKindAt`; the mesh purity allowlist (`pureOpcode`, 63 cases) and the 12-branch
refusal ladder are `meshRunnable` and `meshRefusal`; export's refusal chain is `exportRefusal`; the
stdlib raw-call chain of eight refusal groups is `rawCallRefusal`; vagent's `kArity`, `kVariadic`
and `kImpure` arrays and its ceiling are generated from the rows in `mintMetaBindSet`;
`streamStateOpcode` and the stream case list in `executeOpcodeBody` are the `stream` flag; the VM's
`sourceMutatingPrimitive`, `outputPublication` and `readsHostState` read their fields; the
frame, closure, guard, scope, VQL-scalar and probe lists in the VM's pipeline, condition and
dispatch paths are `family`; and the strict operand-count checks in the VM, the stream, shape,
string, resume, comparison and closure executors call `acceptsOperands` instead of a literal count
(their messages are unchanged). VQL and VPL lost their `opcodeMnemonic` tables; both disassemblers
print `opcodeMnemonic(kind)` from the table.

*Canonical spelling: the enumerator in UPPER_SNAKE_CASE* (`SHAPE_HOLDS`, `APPLY_PATH`, `DIV_MOD`,
`CHOICE_DEPTH`, `FIELD_SET`), with no exception. FieldSet printed as `SET` until 2026-12-03, when
the owner asked for `FIELD_SET` for consistency (branch `fieldset`). The evidence, by what existing
text relies on:

- Disassembly output across the two front ends. Of the 83 multi-word names the two printed, 46 were
  underscored and 37 run together; the 11 ordinals they disagreed on were each underscored by one
  and run together by the other.
- The label printed beside the mnemonic in the same line (`#SHAPE_HOLDS`, `#SHAPE_PROJECT`,
  `#APPLY_PATH`, `#SAME_CELL`): of the quoted `"#NAME"` labels in the apps and tests 1,075 contain
  an underscore and 114 do not, so an underscored mnemonic reads like the label next to it.
- Mentions in apps, tests, tools, docs and skills, outside the two tables: 158 of the underscored
  spellings (`INVOKE_FRAME` alone 45) against 13 of the run-together ones. The run-together mentions
  in the design docs (`#DIVMOD`, `#SAMECELL`, `#RUNCALL`) are prose about VM opcodes, not
  disassembly.
- Nothing parses a mnemonic. `opcodeMnemonic` was called only by the two `disassemble` functions, so
  no front end needs its own spelling and none was found that does.
- The one derivable rule lets a new opcode's name be written by reading its enumerator, and a
  compile-time check in `opcode_tables_agree_test.cpp` enforces it.

Ordinals 47-66, 69-80, 80, 93 and 94 are named by the table, so the gap list is gone, including
`CurrentTimestamp` (80), which neither front end had ever named.

*Refused alternative: a mnemonic list per front end.* Two lists that print the same opcode in two
spellings are the drift the test existed to catch; the only reason they differed was history, and
"different spellings aren't a sufficient reason to duplicate the mnemonic lists" (owner).

*What stays outside the table.* Export's operand relocation (a dimension at input 1, a mask pair, a
control target) is still a branch per kind in `program_export.cpp`. The pipeline
`mutatingPrimitive` preflight in `runPipeline` now reads `sourceMutatingFrom` through
`pipelineSourceMutation`; it deliberately excludes the probe family and stream rows so their own
pipeline refusals keep precedence, matching the old hand-written list's scope while including
FieldSet. The meaningful per-kind branches that remain are execution semantics (guards, scoped
choice, frames, masks), not copies of a policy list. Adding an opcode is its enumerator, one row
and its VM body.

*Addendum, 2026-12-03, branch `ctltargets`: `controlTarget`.* A row now carries
`std::optional<ControlTarget>`: the input operand that is the opcode cell the instruction goes to
(`operand`), and whether it goes there now (`transfers`: Jump, Branch, Call and BranchFalseCell) or
only records an alternative (`transfers = false`: Choice and ScopedChoice). It replaces four
hand-written copies of "which operand is the target": the mesh seal and hydration, the VPL
`unplacedBranchTarget` validator, vagent's `validate`, and held-closure capture's `operandRole`, as
well as export's two special cases (`BranchFalseCell`, `ScopedChoice`), the VM's pipeline skip and
its two lists of control-transferring kinds (`controlTargetOf`, `transferTargetOperand`). The four
`exportRefusal` rows for Jump, Branch, Call and Choice are gone; the A-class rows keep theirs.

*Addendum, 2026-12-03, branch `jumpind`: `viaReference` and `JumpIndirect`.* `ControlTarget` gained
`viaReference`: the operand is a reference cell (an `OpHandle`) naming the instruction, read at run
time, not the instruction itself. One row uses it, `JumpIndirect` (`JUMP_INDIRECT`, 105), so the
VM's Int64 control-target reader is deleted and computed targets (`std:goal` continuations) are
references that export and held-closure capture relocate. The consumers that need an opcode cell
skip a `viaReference` row. See section 12 of `vortex-export-relocation.md`.

### 11.12 Card V6-1, held closures: descriptor assembly outside the program area (built 2026-12-03, branch `v6desc`)

V6 is lens closures; its blocker is lifetime (§4.3 item 6, §8.3). A closure's descriptor, frame,
body and captured environment are arena cells, a program area releases every cell minted after its
mark, and settle answers a closure in a result or binding by retaining the whole program
(`execution.cpp`, `ProgramArea::settle`). The owner approved three core changes in order; this is
the first. Copy-out, settle and reclaim admitting a held closure (item 2) and `ApplyLens`, opcode
104 (item 3), are not built. Route (b), computed shape rules by VM re-entry, stays unapproved and no
refusal for it was touched.

*What was built.* `vortex/held_closure.{hpp,cpp}`, in two steps because the source dies with its
program:

- `captureClosure(vm, closureValue)` reads a closure value into a `HeldClosureImage`: an owned,
  by-value copy that holds no cell number of any arena. It is read-only and legal inside the program
  area, which is where the source usually still is.
- `assembleClosure(vm, image)` mints the image as cells, and refuses while
  `arena.outstandingMarks()` is nonzero, because a cell minted under a mark is that program's.
  `holdClosure` is the two for a source that is still there. The two-step split is the same shape as
  `CopyOut` (capture, release, materialise), so item 2 calls them in that order.

*Cell layout.* Nothing new is packed. A held closure is the closure value the VM already reads, so
`ApplyClosure` and `CheckClosureCall` run it unchanged and their cycle charge is the same (tested
against the source closure). The cells are: the descriptor root and its records (frame reference,
counts, input mapping, formal names; `vortex_closures.cpp`), the frame descriptors it names with
their entry, local and port records (`vortex_frames.cpp`), the body's instruction cells wired with
the same code edges the source had (`+d.spin` next and pipeline heads, input and output wings on
`d.grab`, preconditions and postconditions), each operand, local and captured cell as a fresh cell,
and the closure value root with one record per captured cell. The one addition is a link on
`d.vortex.held` from the root to a box cell holding the release epoch the root was minted in. The
box is a cell of its own, as the `d.vql.dim` and `d.vql.nested` boxes are, so a second link on the
dimension cannot evict a neighbour, and the epoch is the witness item 2 reads
(`heldClosureIsCurrent`) to tell the closure it recorded from a number reused after a release, as
`d.vql.epoch` does for handles. The dimension is named on first use (`findOrMintDimension`), not in
`SystemDimensions`, so no existing arena's cell count moves.

*Capture rules.* By value, and a change to the source after assembly cannot reach the held closure
(tested; the live closure, which captures a cell by identity, does see it). A captured cell becomes
a fresh cell with the same content, kind and bits and no links; two captures of one source are two
cells. Each of these refuses by name, with the cell number:

- a captured or operand cell with any link (a position in a slice is not a value), except a pipeline
  head on an operand;
- a captured cell, or an operand, that is a runtime object: a closure value or bindings record names
  cells by number (a nested closure is item 2's problem, not a silent copy);
- a cell holding a handle kind (`OpHandle`, `ExternRef`, `ForeignOpHandle`), a foreign proxy, a
  quote occurrence, or content quoted from a store by address;
- an instruction whose opcode-table row has an `exportRefusal` (a numeric control target or a
  run-time handle names a cell number that a copy would leave pointing at the source; read from
  `opcode_table.hpp`, no second list), or that is memoized by cell number;
- a cell used as an instruction in one place and as data in another;
- an image over `defaultHeldClosureNodeLimit` (65,536 nodes), a ceiling on one closure and not on
  how many a session holds.

*Seal and export.* `exportProgram` refuses a session that holds a closure, by name, before any store
write. Sealing needs no new row: a held closure is applied by `ApplyClosure` or `CheckClosureCall`,
and their `meshRefusal` rows already refuse the mesh, tested by sealing a program that names either.
No opcode was added or changed.

*Reclaim and settle: pinned, not carried.* The smaller honest step is that nothing new carries a
held closure. Settle shares it by number, because it was minted before every later program's mark
and `mayShareClosure` already shares an older closure whose references are all older (tested: a
result that is a held closure comes back as the same cell and retains nothing). A held closure
cannot be assembled inside a program area, so settle never sees one it would have to copy. Reclaim
declines by name while a root reaches one: `mayMove` is false for a runtime object (`Unmovable`),
and the first hold also names `d.vortex.held`, an older-cell write the arena reports as
`LinkedFromOlderCell` before the walk reaches the root; either leaves every cell where it is, and
the closure stays callable (tested). Neither is a copy; both are the item 2 work.

*Lens refusals lifted: none.* `compile_dynamic_view.cpp`'s refusals (Q-LENS, `registerLens`) are
unchanged, because a lens still lives in the compile-time handle table; this card gives a closure a
home but nothing yet applies one from a lens.

*Refused alternatives.* (1) A blob (the image serialised into one cell): it would hide the body from
every cell-reading tool and defeat "solve with cells and dimensions". (2) Keeping the program area
and pinning it, which is what settle does today and is the leak this removes. (3) A new
`SystemDimensions` slot for `d.vortex.held`: it moves every arena's genesis. (4) Capturing by
reference to a cell that sits below the mark: it would make the closure's meaning depend on a cell
the session may write.

*Owed.* Item 2: copy-out, settle and reclaim admit a held descriptor, one witness per held closure,
and settle should call `captureClosure` before the release and `assembleClosure` after it so a
result or binding that is a closure no longer retains the program; reclaim should move a held
closure's cells and rewrite its integer references. Nested closures captured by a held closure are
the open case there. Item 3: `ApplyLens` as an enumerator, an `opcode_table.hpp` row and its VM
body, with `mesh_lens_channel` unchanged. A held closure created from a lens needs the lens to hold
its closure first.

### 11.13 Card V6-2, settle and reclaim carry a held closure (built 2026-12-03, branch `v6settle`)

The second of the three owner-approved core changes. Settle and reclaim no longer pin the program or
the arena because of a closure; a stale held closure refuses by name where it is applied. No opcode
was added, no `ArenaManifold` link semantics changed, route (b) and export relocation were not
touched. Item 3 (`ApplyLens`, opcode 104) is still owed.

*Settle.* `ProgramArea::settle` (`vql/execution.cpp`) finds each result or binding that is a closure
root the program minted, calls `captureClosure` while its cells exist, removes the root from the set
`CopyOut` re-mints (which refuses a runtime object, `arena_copy_out.cpp`, and is unchanged),
releases the program, and calls `assembleClosure` after the release. The new root joins
`replacements`, so every holder (the results, the session's bindings) is rewritten by the one
`applyCopyOut` the other copies use. A closure shared by a result and a binding, or two closures
sharing a capture, are each captured once and each own their captured cells (a by-value copy per
closure, as §11.12 ruled). Two refusals keep the old behaviour, by name, in
`programRetainedBecause()`: an image that cannot be read (the capture's own message), and an
enclosing program area still outstanding (`assembleClosure` refuses under a mark and refusing after
the release would lose the closure, so it is asked for before). A closure result no longer retains
the program: for `let $k := 10; let $f := \($x) $x + $k; return $f` the arena grew by 148 cells on
the unmodified base (whole program kept) and by 112 now, which is the closure and the dimension its
first hold names; a second identical query adds one cell fewer, and a collection finds nothing else
above the pin (tested). The held closure already older than the program is still shared by number,
as in §11.12.

*Reclaim.* `VQLEngine::reclaim` (`vql/reclaim.cpp`) moves a held closure as a whole instead of
declining. For each root that is a held closure above the arena's floor it reads the image first,
leaves the root out of the roots so its cells are garbage, runs the unchanged
`ArenaManifold::reclaim`, prunes the lent VM's assembly state for the dead cells, and assembles each
image again after the swap. The integer references inside the closure (descriptor, frame, operand
and capture cells) are rewritten because the closure is built again from an image that holds no
number, not because a second walker patches them in place; a second enumerator of every
number-bearing cell would have to stay equal to `captureClosure`'s and the image already is that
enumeration. The new root joins the same old-to-new map the shape boxes use, so `env_`, the results,
the host roots and the mounts are rekeyed through one `to()`. `ReclaimReport::cellsAfter` and the
pin floor now count the assembled cells, which are survivors. A closure whose image cannot be read
(a captured cell that has since gained a link, a stale witness) stays a root and the collection
declines on it as before (`Unmovable`, tested). `VQLEngine::attachVm` lends the running query's VM,
because a second VM over the core would replace the first one's write guard; with none attached
reclaim makes a short-lived one, which is right only when no other VM runs over that core. *Known
cost:* the first hold in a session names `d.vortex.held`, which writes the `d.dims` tail (an older
cell), and the arena reports `LinkedFromOlderCell` for the first collection after it, which pins
what is below the dimension, the first closure included. This is the same pin any first dimension
costs; the closures held after it move freely. A VM other than the lent one that assembled a closure
keeps stale entries for its cells until it prunes; opcode kinds are also read from cell content,
which is why a fresh VM runs a moved closure.

*Work fuel.* Capture and assembly charge one unit per node. Settle and reclaim are the engine's
bookkeeping after a run, and the mesh and host evaluators run settle under execution limits and then
read the answer: fuel spent holding a closure is taken from that read, and an exhausted budget after
the release would lose a closure already read. Both therefore pass `WorkCharge::Uncharged`, which
suspends the fuel for the call and restores it (`ArenaManifold::workRemaining` and
`restoreWorkRemaining`, accessors only; the walk stays bounded by the node limit). A direct caller
of `captureClosure` or `assembleClosure` pays, as before.

*Behaviour change, by design (§11.12 by-value rule).* A closure that captured a plain session cell
(`let $f := \($x) $saved`) used to answer that very cell, because the live closure captures by
identity and settle kept the program. A held closure answers a copy with equal content. A captured
cell that is linked (a position in a store or slice) is refused by capture, so the program is kept
and identity holds there. `vql_session_binding_publication_test` now compares text for that case.

*The witness.* The witness is the box §11.12 added: the release epoch the root was minted in. Moving
builds a new root, so its box records the epoch it was built in, and `heldClosureIsCurrent` is true
after every move. What it catches is a number that moved without the closure being rebuilt, here an
`ArenaManifold::reclaim` the engine did not run: the root slides to a new number and a later epoch
while the box still records the old one. `heldClosureStaleReason` (`held_closure.cpp`) is the one
reading. `ApplyClosure` and `CheckClosureCall` call it before parsing the closure
(`vortex_closures.cpp`) and fail with
`held closure N is stale: it was assembled in release epoch a and the arena now reports b ...`;
`captureClosure` calls it first and refuses the same way, so a stale closure is neither run nor
copied (tested by forcing a foreign reclaim, minting over the old numbers, and applying). An
ordinary closure value has no box and is untouched, so the check costs one dimension lookup per
apply.

*Nested closures: refused by name.* The smaller honest step. Supporting a closure captured by a held
closure means capturing recursively into the image and assembling the inner one first, which needs a
stream-capture slot that names a closure (an integer reference) to be rewritten at assembly: that is
a second kind of node and a cycle policy (a closure that captures itself through a variable),
neither of which a result of this card needs. `captureClosure` refuses a captured cell that is a
runtime object ("a nested closure is refused"), settle then keeps the program for that result
exactly as before and says why, and the closure still runs (tested with `\($y) $f($y)`).

*Tests.* `tests/xuzz/held_closure_test.cpp`: a closure result is held and retains nothing; a
collection after it finds no program cell; two closures sharing a capture; a nested closure keeps
the program by name; a bound closure survives a collection renumbered with the same result and the
same cycle count; a held closure that cannot be read declines by name; a stale held closure refuses
by name on apply and on capture. Three tests of other files asserted retention and were updated to
the held behaviour: `vql_program_release_closure_test` (a closure result, a bound closure),
`vql_program_release_runtime_object_test` (a closure returned by application) and the identity check
in `vql_session_binding_publication_test`. The item-1 test
`ReclaimDeclinesByNameWhileARootReachesAHeldClosure` asserted the old behaviour and is replaced by
the renumbering test and the decline-by-name test; `AVqlLambdaIsHeldAndCalledAfterItsProgramIsGone`
no longer expects a retained program.

*Refused alternatives.* (1) An in-place move that rewrites each integer reference: a second
enumeration of number-bearing cells that must match capture's. (2) Re-keying the witness box on move
instead of rebuilding: it would let a number that moved behind the engine's back read as current.
(3) A VM per collection: it replaces the running VM's write guard.

*Owed to item 3.* `ApplyLens` as an enumerator, its `opcode_table.hpp` row and VM body, with
`mesh_lens_channel` unchanged; a lens that holds its closure calls `holdClosure` (or settle's path)
and may rely on `heldClosureStaleReason`. Nested closures stay refused until a card needs them.

### 11.14 Card V6-3, ApplyLens: lenses as run-time values (built 2026-12-03, branch `applylens`)

The third and last of the three owner-approved core changes; V6 (lens closures) is complete. One
opcode was added, `ApplyLens` (104). No `ArenaManifold` link semantics, settle or reclaim logic
changed, route (b), shape and path export and nested closures were not touched.

*The opcode row.* `opcode_table.hpp`: `APPLY_LENS`, `Family::Closure`, `in = atLeast(2)`,
`out = exactly(1)`, not mesh-runnable (`kMeshApplyLens`), not exportable (`kExportApplyLens`), raw
stdlib calls refused as for the other closure opcodes, no `controlTarget`. Reasons: it applies a
held closure, so it runs where `ApplyClosure` runs and is refused wherever closure opcodes are (a
condition, a parameter pipeline); a lens is a cell number of the session's arena, as a path or shape
handle is, so it has no sealed or exported form (a session holding a closure already refuses
export). `OperandCount` cannot say "two or three", so the body refuses any other count by name. No
other table needed an edit: VQL and VPL print the mnemonic from the row, vagent has no row
(`vagentValidates` false, as `ApplyClosure`), and `opcode_tables_agree_test` passes.

*Representation, in cells.* A lens is its get callback's held closure root plus a record. The root
links on `d.vortex.lens` (named on first use, not in `SystemDimensions`) to a record cell; the
record links on to the put callback's root when there is one. Both roots are ordinary closures with
their own `d.vortex.held` witness. `HeldClosureImage` gained an optional `lens` part holding the put
callback's image, so `captureClosure` and `assembleClosure` carry the pair and settle and reclaim,
which call those two, carry a lens with no change (`held_closure.cpp`). Refused alternative: a lens
handle cell of its own linking both closures; settle finds results and bindings by closure root, so
it would have needed a settle change.

*Operands and semantics* (`vortex_apply_lens.cpp`). `ApplyLens lens subject -> result` reads through
get: the subject is the callback's context and its one actual.
`ApplyLens lens subject replacement -> result` writes through put: source and replacement are its
two actuals, the source also its context, as the static lowering compiles it. The callback runs by
`applyClosureValue`, the tail of `ApplyClosure` moved into one function both call, so arity, capture
and result rules are identical. Order: witness of the lens root before any work, then the lens
record, then for a write the put root and its witness; each refusal is a read made before the
callback runs, so nothing is minted. Refused by name: stale root ("ApplyLens: held closure N is
stale ..."), a cell that is not a lens, a write through a get-only lens, a wrong operand count.

*Cycles.* The dispatch is one cycle as for every closure opcode, the callback's frame runs in the
caller's VM and so is charged to the caller's budget, and each link read to find the callback
(`lensOf`) is one `chargeCycle()`: one for a get, two for a put. Fuel ends the run by the normal
path ("Exceeded max cycles"). Tested: ApplyLens costs the same application by `ApplyClosure` plus
one cycle.

*Compiler routing.* A lens is run-time when a callback uses a variable from outside it or the lens
is made inside a def or closure body (`compileLensCall`, `compileRuntimeLens`): the callbacks are
two `CreateClosure`s, the record is boxed fresh by `VqlBoxScalar` on every run and the links are
`Link` ops. Any other lens stays static (compile-time table, unchanged). Applying: a variable known
to be a run-time lens (made by this compile, or a session cell carrying the record) emits
`ApplyLens` for read and write; a `%` write through any other variable (a def's parameter) also
emits it and the opcode says whether it is a lens; a read through an unknown variable stays
`ApplyClosure`, which is the get callback. Static and opcode paths are tested against each other
over a corpus.

*Refusals lifted.* (1) Callbacks may not capture: lifted by making the lens run-time, captured by
value at settle. (2) A lens returned from a def, or made in a closure body: lifted. (3) A lens held
across queries or by another engine: lifted for run-time lenses, which need no table. (4) A write
through a lens handed to a def as a parameter: lifted.

*Refusals kept, each by name.* A static lens used inside a closure ("lens value $x is not statically
known inside a closure"); a static lens in another engine; a stream of lenses; host lens providers
(`files`, `docs`, `lens("name")`); malformed lenses; a yield mode, direction or bare `%` on a lens
step; a lens that is an operand or shape; a callback outside the closure syntax (a put that creates
cells with `%`), now refused as "cannot be a closure", where the same lens stays available as a
static one; a lens whose callback captures a closure (nested closures stay refused at hold, which
keeps the program, as in §11.13).

*Known cost.* The first run-time lens of a session names `d.vortex.lens` inside its program, which
keeps that program, as the first view does; later lenses are held and released.

*Tests.* `tests/xuzz/vql_apply_lens_test.cpp`: the table row and mesh refusal; cycles; refusals;
held capture and assembly of a lens; static versus opcode corpus; capture; closures; parameters;
reclaim renumbering a held lens; stale lens; kept refusals.

### 11.15 Card SHAPEDEFAULT, an "only when absent" rule in a shape literal (rulings final 2026-12-16, branch `shapedefault`, from `1e224788`)

*Naming.* Cards in this file are an upper-case mnemonic after `Card` (`COMPUTEDVAL` §11.10, `APPLYOP`
§11.8, `OPDESC` §11.11; `P5`, `RP1`, `V6-3` for numbered series). `SHAPEDEFAULT` follows `COMPUTEDVAL`:
what the rule is, not where it lands. Section number 11.15 is the next free one after §11.14.

*Purpose.* Let one shape literal say "link `+d.x` to this value, but only where the subject has no
edge on `+d.x`", so a shape can fill in a missing field without clobbering a present one.
*Owner rulings (final, 2026-12-16).* (1) Spelling **A**, `+d.x ?: v`; B (`?=`) and C (`default`) are
refused alternatives; `+d.x: v` stays SET (overwrite). (2) A default may be **any closed expression**,
captured by value at mint as COMPUTEDVAL captures; subject-relative and closure defaults refuse by
name, as Q9 does. (3) **Collision checks count every default as if it applied**: the check is
data-independent and decided without probing subjects, so a default colliding with a set or another
default refuses whether or not the edge exists. This reverses the first draft's per-subject design,
kept below as a refused alternative. (4) `{!*, +d.x ?: 5}` keeps an existing `+d.x`, as a set does
(test 3b). (5a) A default in a predicate or match (`ShapeHolds`, static `[{...}]`) is **refused by
name**. (5b) A default in a **view** is **accepted as reading V1** (last section); the new `default`
kind text in `vortex/view_cells.hpp` is approved. (6) A later negation on a dimension drops an earlier
default of either sign; an edge to an Absent-holding cell (the `d.absent` self-link) counts as an
edge, so a default does not replace it. No other core, VM or opcode change is approved.


*The ruling (owner, 2026-12-16), which **replaces Q8** (§5 l.748-750; §6.1 l.828; §8.7 "Q8, ruled
2026-11-20: option (a)").* Q8 said a shape literal has no "apply only when absent" form. It now has
one, as a rule of its own beside the set rule, never by overloading it:

- `+d.x: v` keeps its meaning: **set**, overwriting any edge on that signed dimension.
- The **default** rule links only when the subject has no edge on that signed dimension.
- It is not spelled `:=`: `+d.x := expr` is a computed target in a held shape and a virtual dimension
  in a view (spec l.1591), and `:=` after a target stays refused (`refuseShapeDefault`).
- **Closed expressions only (ruling 2)**: any expression that is not relative to the subject (a
  literal, `$name`, arithmetic, a call such as `now()`) is evaluated where the shape is made and its one
  value captured, as COMPUTEDVAL captures (`4f57e83e`). A subject-relative or closure default refuses
  by name, as Q9 does. Nothing waits on V6. For an inline `apply_shape($c, {...})` the value is
  evaluated once per application and a fresh copy is minted for each subject that takes it, as
  `emitExistingTargetClone` does for a set (`compile_projection.cpp:~333`); a set's inline target may
  still be subject-relative, a default's may not.

Q8's refused alternatives are re-read, not reversed. (b) "eager capture loses laziness and per-row
context" is accepted for closed values: a closed value has no per-row context, and it is evaluated
exactly when the plain rule's target would be (a set rule's target is always evaluated before the
mask, `compile_projection.cpp:295-303`), so the only new cost is evaluating a default that goes
unused. (c) "a lazy default is a code value per rule and waits on V6" stays refused: that is the
contract default (`DestructureField::defaultValue`, spec l.2207, 2245-2249), and it keeps its `:=`.

#### The spelling

Surveyed: `token.hpp:20-45`, `lexer.cpp:391-405` (`:`, `::`, `:=`), `:477` (`?`), `parser.cpp:2018-2105`.
`?` is `Question` and is consumed in three places only: a macro group's repetition (`parser.cpp:974`),
a predicate test `? expr` (`:1442`, `:1502`) and an optional type `T?` (`:1869`). None can follow a
dimension identifier in a shape rule, where today `+d.x ?` stops at "Expected '}'". `=>` already
aliases `:` for a set (`:2087`). There is no `?=`, `??`, `?:` or `default` token or keyword. No shared
shape-default vocabulary exists in VPL, vlace or vagent: they do not parse shape literals
(`git grep DimensionShapeRule -- apps` finds only vql/ and `vagent/cell_path.cpp:59`, a read filter);
vicon spells `default` as a bare identifier case arm (`vicon/parser.cpp:805`), a contextual precedent.

| spelling         | reads as                    | token cost                                   | traps                                                                                          |
| ---------------- | --------------------------- | -------------------------------------------- | ---------------------------------------------------------------------------------------------- |
| A. `+d.x ?: v`   | the set `:` made conditional | none: `?` then `:`, adjacency checked in parser | lexes `?:=` as `?` `:=` and `?::` as `?` `::`: refuse both by name. No ternary exists in VQL, so no clash |
| B. `+d.x ?= v`   | Make's `FOO ?= bar` (set only if unset) | none: `?` then `=`; `=` also starts `==` and `=>`, so adjacency needs care | sits beside the comparators and the `:=` family the owner wants kept apart; a set uses `:` not `=`, so the pair `: / ?=` is uneven |
| C. `+d.x default v` | the word                  | none: contextual `Identifier "default"` after the dimension (a dimension is `d.x`, never bare) | longest; the only form with no sigil, so `{ +d.x default v }` scans as a name; reserves nothing |

*Ruled 2026-12-16: A, `?:`.* It is the set rule's own separator with the conditional marker in front,
so the pair is visibly one family (`+d.x: v` set, `+d.x ?: v` set-if-absent), and its prior art (Elvis
"value or else") says the right thing. It needs no lexer token: the parser takes `Question` and
requires the next token to be `Colon` with no gap (`current_.text` and the peeked text adjacent), so
`+d.x ? : v` refuses. `=>` gets no default spelling. Refused: `:-` and `:+` (`+d.x :-1` is a negative literal today) and `??` (a future value-level
coalesce would then make `+d.x: $a ?? 5` and `+d.x ?? 5` mean different things).

*Refused alternatives (recorded, not reversed).* **B, `?=`**: Make's "set if unset" is familiar, but
`=` also starts `==` and `=>`, so the parser would need an adjacency rule that A does not, and it sits
beside the comparators and the `:=` family the owner keeps apart; the pair `:` / `?=` is uneven where
`:` / `?:` is one family. **C, `default`**: no lexer cost (contextual, as `vicon/parser.cpp:805`), but
it is the longest form and the only one with no sigil, so `{ +d.x default v }` scans as three names,
and a future keyword would then be reserved by a shape-literal rule. Both stay refused unless the
owner reopens the spelling.

#### Change list

*Parser and AST* (`apps/common/xanadu/vql/`)

- `ast.hpp:157-182`: new `DimensionDefaultRule { direction, dimName, expr }`, a new `ShapeRule`
  alternative, as `VirtualDimensionDefRule` is. Refused alternative: a `bool onlyIfAbsent` on
  `DimensionShapeRule`: twelve `get_if<DimensionShapeRule>` sites (`compile_projection`,
  `compile_semantic_shape`, `compile_shape_predicate`, `compile_dynamic_view`, `frame_eligibility:813`,
  `compile_shape_cells`) would treat a default as a set without a compile error, the worst failure.
  A new alternative reaches each site's existing "supports only wildcard and dimension rules" refusal.
- `parser.cpp:parseShapeRule` (`:2018`, target branch `:2087-2090`, string-key branch `:2047-2050`):
  `?:` after the dimension builds the new rule; `!`/`~` before it refuse "a default is one signed
  dimension rule" (as `compile_semantic_shape.cpp:232` does for a set). `refuseShapeDefault` (`:2004`)
  still runs after the value and its text stops saying defaults "belong to a contract" only: it names `?:`.
- Audit list (every site of `VirtualDimensionDefRule`, the model): `functor_capture.cpp:45`,
  `frame_eligibility.cpp:1255`, `compile_view_steps.cpp:419-519`, `compile_dynamic_view.cpp:165-539`
  (a default in a view refuses by name: a view writes nothing), `compile_shape_cells.cpp:195`
  (`hasComputedRule`, `ruleCount`, `nestingLevels`, `sameShape`), `projection_syntax.cpp`, `static_functor_program.cpp`.

*Rule cell* (`vortex/shape_cells.hpp:76-78`, `shape_rules.cpp`, `compile_shape_cells.cpp`)

- New kind `shapeKindDefault = "default"` beside `dim`, `wildcard`, `nested`, on the same `d.vql.kind`
  edge (`linkKind`, `compile_shape_cells.cpp:327`). Otherwise a default is exactly a `dim` rule: the
  `d.vql.dim` edge, `d.vql.neg`/`bidir`/`dir`, one scalar on `d.vql.target`. Refused alternative: a
  marker edge on a `dim` rule (the `d.vql.void` pattern): every reader that has not learned it reads a
  default as a set and writes. A new kind makes `readShapeRule` (`shape_rules.cpp:39-41`, "unknown
  kind") refuse in an unmodified reader, so no reader can mistake it. No packed flag, no side table.
- `fillShapeCells` (`:316-327`): a default is minted like a plain rule; `captureShapeTarget` (`:371`)
  takes it with `TargetCapture::Default` (COMPUTEDVAL's `Computed` mode: empty refuses, messages name the rule). Literal: fresh scalar (`:386-399`).
  Any closed expression (ruling 2): `emitShapeTargetCapture`, one value, copied; it is evaluated even
  if no subject takes it (cost, below). Refusals by name, reusing existing
  tests' wording (`relativeToSubject`, `:479-484`; closure, `:406-412`): subject-relative,
  closure, functor/`d.vql.via` path ("a default is a value; a path is read per subject"), nested
  shape or held shape handle, a `$name` holding a path or handle, zero values, several values.
- `readShapeRule` accepts the kind and returns it; `foldShapeMask` (`shape_rules.cpp:128`) folds it as a
  plain rule (it keeps its sign, so `{!*, +d.x ?: 5}` keeps an existing `+d.x`).

*Static consumers* (existing opcodes only)

- `compile_projection.cpp:285-340` (`$path{...}`, one owner, no collision check): for a default,
  `ProbeLink(owner, dim, sign)` (the probe `compile_shape_predicate.cpp:411` emits), `emitCellPresence`
  (`compile_stream.cpp:221`), `BranchFalseCell` to a `Nop` label placed after the `Link` (`:335`); the
  box (`:326`) is emitted inside the branch, so an unused default mints no scalar. The probe follows the
  `MaskLinks` at `:305`; that is sound because **a surviving default's own edge is never removed by the
  mask** (fold invariant, below), so before and after the mask the probe answers alike.
- `compile_semantic_shape.cpp`: fold at `:221-242` (rules below). **Single static subject**
  (`:365-377`): no collision check exists on this path (one subject cannot collide with itself), so a
  default is the same probe, presence test and branch as above, around its box and `Link`.
- **Several or run-time subjects (`:380-510`), ruling 3.** A default is a rule like a set for every
  check: it has a target stream over the whole subject stream (a fresh copy of its captured value per
  subject) and takes part in the shared nested lockstep and the collision loops (`:462-480`) exactly as
  a set does, **as if it applied to every subject**. The check never reads the arena for presence, so
  it is the same whether or not an edge exists. Only the write differs: the write for a default probes
  the subject (`ProbeLink`, the pre-state: the mask never removes a surviving default's own edge, fold
  invariant below), tests presence and branches over the `Link` when the edge exists. A skipped row's
  target scalar is an unlinked cell, which settle and reclaim already collect.
  *Refused alternative (the first draft's per-subject design).* A claimant stream per default, built by
  a filtering `emitMap` over the subjects, a target stream over claimants only, and a per-pair collision
  lockstep over `(claimants_i, targets_i) x (claimants_j, targets_j)`, so that only claims that apply
  are counted. It makes a refusal depend on data (a program that passed yesterday refuses when a subject
  loses its edge), needs about 25 ops of program size per pair, and a second reader in `ShapeApply` with
  `std::optional` target rows. The owner preferred refusals that do not depend on data.
- The program text depends only on the AST.
- `compile_semantic_shape.cpp:60-62`, `compile_projection.cpp` project path: refuse a default as any
  target ("project accepts dimension masks; use apply_shape ..."). `compile_shape_predicate.cpp:61-71`
  (`validateShape`) and the emission at `:78-87`: refuse "a default rule cannot be tested; a predicate
  is read-only (spec 4.8.2)" (ruling 5a, last section).
- *Fold invariant.* In the AST fold (`:221-242`) and in `foldShapeMask`/`planShapeApply`: a later rule
  on the same signed edge replaces an earlier default, a wildcard drops pending defaults as it drops
  assignments, and a **negated rule on a dimension (either sign) drops an earlier default on that
  dimension**, which the sign-keyed `erase_if` (`:233`) would not do today. With that, every surviving
  default's signed edge is kept by the mask (a default is itself a mask-keep rule, `shape_rules.cpp:122-132`),
  so the pre-state probe and the post-mask state agree and "which subjects a default applies to" is
  unambiguous. A default after a negation or a wildcard stands (`{!d.x, +d.x ?: 5}` keeps an existing
  `+d.x`, drops `-d.x`).

*Run-time readers* (`vortex/`)

- `shape_apply.cpp:41-73`: a default pushes a `ShapeAssignment` with `mode = Default` (new enum `Mode
  { Set, Default }`, plan data, not a cell). Fold across rules on one signed edge (`:62-64` today: "a
  later rule replaces an earlier assignment"): set after default replaces it; default after set or
  after a default is dropped (the edge will exist); default after `!d.x` or a wildcard stands; a `!d.x`
  after a default of either sign drops it (fold invariant above). Target `Kind::Path` for a default is
  unreachable (capture refuses it) and refused by name if met.
- `vortex_apply_shape.cpp:164-204` (the resolve loop, before the first write): targets are minted for
  every subject, and the collision check runs over all rows, defaults included, as for a set
  (`reciprocalCollision` is unchanged). For a Default, the resolve loop also reads
  `arena.linkedMinting(subject, dimension, direction)` (as `shape_holds.cpp:101-103` reads the absence
  of `!d.x`) into a per-row "edge exists" flag, still in the pre-state; the write loop (`:242-248`)
  skips flagged rows. **`linkedMinting`, not `linked`**: `arena_manifold.hpp:880-886` says `linked`
  answers nullopt for a store-backed neighbour nobody proxied, so `linked` would report a loaded
  store's cell "absent" and overwrite its real edge. An edge whose target cell holds Absent
  (`holdsAbsent`, `arena_manifold.hpp:1003-1011`, the stored `d.absent` self-link) **is an edge**, as
  `ShapeHolds` already counts it present; the default does not replace it (refused alternative: read
  an Absent-valued neighbour as missing, which would unlink the marker and contradict the predicate
  side's presence test).
- A subject listed twice claims twice with two fresh partners and refuses as a set does, with or
  without an existing edge (the check never reads presence).
- `shape_holds.cpp:112-155`, `shape_project.cpp:37-40`: refuse a `default` kind by name ("a default rule
  cannot be tested by ShapeHolds", "... project"), ahead of the target check. `shape_rules.cpp` takes
  `consumer` for this.
- *Rollback.* The opcode path keeps its `ArenaSavepoint` taken before the resolve loop (`:164`): the
  probe is a read and a collision refusal returns before the mask and the writes. The static path
  keeps its mutation group, and every probe, target and `Assert` precedes the first mask or `Link`, so
  a refusal leaves the same "no partial effect" a set refusal does.

*No VM, opcode, wire or table change.* Probe, presence and branch are existing opcodes (`PROBE_LINK` 61,
`BRANCH_FALSE_CELL`, `NOP`; `opcode_table.hpp:1008`, `:932`); the run-time half is C++ in `vortex/`,
where the other shape readers already live, so the AGENTS "why not Vortex" test is met by neighbour
(`ApplyShape` is C++ by approval §11.8). **The shape-literal half needs no core approval; the view half's one `view_cells.hpp` kind text is approved (ruling 5b).** Appending
no opcode leaves `opcode_tables_agree_test`, mesh purity (`kMeshApplyShape` already refuses), export
(`kExportApplyShape`), the vagent arity rows (§11.7) and the on-disk formats untouched. A shape handle
lives in the session arena, never in a sealed artifact or store, so no format version bumps; an older
engine's reader refuses the unknown kind as "damaged", which is the no-shims rule working.
Settle and reclaim (`ProgramArea::settle`, `reclaim`) copy kind text and the `target` edge generically.


*Fuel and cost.* Static: a probe, a presence test, a branch and an append (about four to five ops, one
cycle each) per default per subject, charged to the program. Collision: the same loops and cost as a set
(`n x n` inner iterations in the lockstep path); no extra program size per pair. Opcode: zero extra
cycles (one per rule read, §11.3); one `consumeWork` per default per subject for the probe, as
`ShapeHolds` charges its absence reads; the collision check stays O(n) hash work. The value of a
default is evaluated once at mint (even when no subject takes it) and copied per subject. A held
default costs what a set rule costs in cells (one rule cell and a kind text, plus one scalar).
Collision refusals stay a function of the program and the subjects' identities, never of their edges.

#### Tests to add (headless, `xuzz_test`; names are `TEST_F` names)

New file `tests/xuzz/vql_shape_default_test.cpp` (fixture as `vql_shape_cells_test.cpp`) unless noted.

1. `AMaskDefaultLinksOnlyWhereNoEdgeExists`: `$owner{*, +d.x ?: 5}` over a subject without and with
   a `d.x` edge; reverse sign `-d.x ?:`; the present edge and its back-link untouched, the absent one linked to a fresh scalar.
1. `ApplyShapeDefaultLinksOnlyWhereNoEdgeExists`: `apply_shape` on one static subject, then on a
   mixed stream of subjects (lockstep path): with edge skipped, without edge linked.
1. (3b) `AnExactMaskDefaultKeepsAnExistingEdge` (ruling 4): `$c{!*, +d.x ?: 5}` and `apply_shape($c,
   {!*, +d.x ?: 5})`, static and opcode, over a subject with `+d.x` and `-d.y`, and over one with only
   `-d.y`: the first keeps `+d.x` untouched (same partner) and loses `-d.y`; the second ends with a fresh
   `+d.x` 5 and no `-d.y`. Beside it `{!d.x, +d.x ?: 5}` (stands, keeps `+d.x`, drops `-d.x`),
   `{+d.x ?: 5, !*}` (dropped by the wildcard) and `{-d.x ?: 5, !d.x}` (dropped by the negation, no refusal).
1. (3c) `ADefaultCollisionIsDataIndependent` (ruling 3): subjects `a`, `b`, with `b` holding
   `d.peer -> a`, rules `{ +d.x ?: 5, -d.x: ./+d.peer }` (the default's partner would differ from `b`'s
   reverse claim on `a`'s `+d.x` slot). The refusal "shape assignment collision: incompatible
   reciprocal targets" is **the same with and without** an existing `+d.x` on `a`, and the arena is as
   before (no scalar linked, no mask applied, no cell left linked; rollback). The stream `[$a, $a]`
   refuses with or without the edge. Each case runs through the static lockstep path and the opcode,
   with the same refusal text (extends `TheOpcodeLeavesTheArenaAsTheStaticProgramDoes` style), plus a
   default/default pair across two subjects (fresh partners, no collision) and a set/default pair on
   one signed edge (default dropped by the fold, so no claim at all).
1. `TheOpcodeDefaultMatchesTheStaticLowering`: add default entries to the corpus of
   `VQLApplyShapeOpcodeTest.TheOpcodeLeavesTheArenaAsTheStaticProgramDoes`
   (`vql_apply_shape_opcode_test.cpp:202`; its `Set` has `d.tag` on all four subjects and `d.ref` on two,
   so `{ +d.tag ?: "x" }` and `{ +d.ref ?: "x" }` are the with/without/mixed cases, and a reverse set
   against a default makes the data-independent collision case), plus the fold cases
   `{ +d.mark: "x", +d.mark ?: "y" }`, `{ +d.mark ?: "y", +d.mark: "x" }`, `{ +d.mark ?: "x", *, ... }`.
1. `ARunTimeDefaultReadsAStoreBackedSubjectsEdge`: the opcode on a subject whose edge is in a loaded
   store; asserts the edge survives (guards `linked` vs `linkedMinting`).
1. `ADefaultIsRefusedInAPredicate` (`vql_shape_holds_test.cpp` beside the other refusals): `ShapeHolds`
   on a handle with a default refuses by name; static `[{ +d.x ?: 1 }]` and `any/all/none` likewise.
1. `ADefaultIsRefusedByProject`: static `project($c, { +d.x ?: 1 })` and `ShapeProject`
   (`vql_shape_project_opcode_test.cpp`) refuse by name, subject untouched.
1. `AColonDefaultAfterADefaultTargetRefuses` (extends `ADefaultInAShapeRefusesByName`,
   `vql_shape_cells_test.cpp:253`): `{ +d.tag ?: 5 := 6 }` refuses "':=' default" naming `d.tag`; also
   `?:=` and `?::` refuse by name. **That test already pins `{ +d.tag: $t := 5 }` in a `let` and in a
   bare `##{...}`**: the "untested" in the owner's note is not true on this tip; what is untested is a
   `:=` after a *default* target.
1. `APlainTargetOverwritesAnExistingEdgeThroughApplyShape`: `apply_shape($c, { +d.tag: "new" })`
   (static) and the opcode on a handle, over a subject that has `d.tag`: old partner unlinked, new
   fresh scalar linked. **Pinned today only on the `$path{...}` route**:
   `vql_projection_targets_test.cpp:332` (`TypedCellGuardRollbackRestoresSourceAndAcceptsTypedCloneReplacement`)
   and `vql_projection_frames_test.cpp:227` (the `replace` case, `:263-271`); neither goes through
   `apply_shape`, and the opcode corpus never starts a subject with a `d.mark`.
1. Refusals at mint (`vql_computed_shape_test.cpp` style, `refusal(...)`): `ASubjectRelativeDefaultRefuses`
   (`./+d.y`, "relative to the subject"), `AClosureDefaultRefuses` (`\(x) x`), `APathDefaultRefuses`
   (`/+d.fwd[1]`), `ANestedShapeDefaultRefuses`, `AnEmptyDefaultRefuses`, `ASeveralValuedDefaultRefuses`,
   `ANegatedOrBidirectionalDefaultRefuses`, `ACloneDimensionDefaultRefuses`. An *expression* default is accepted:
   `ADefaultMayBeAnyClosedExpression` (`$n + 1`, a call, a `$name` holding a scalar), captured once.
1. `ADefaultIsCapturedByValueAtMint`: `let $n := 7; let $s := { +d.x ?: $n + 1 }`, edit `$n`, apply twice:
   the captured 8 both times; reclaim and settle keep the `default` kind (`vql_reclaim_shapeholds_test.cpp`).
1. `ADefaultInAViewReads...` (view V1, `vql_view_default_test.cpp`): absent yields a copy of the
   captured value, present wins, a source edit flips it both ways, a later `!d.x` or `none` hides it,
   `:=` on the same signed dimension refuses, `%` write and bidirectional step through a defaulted
   dimension refuse by name, a handle from another compile resolves, reclaim keeps the kind, the
   source and the view gain no cell on the dimension, an Absent-holding neighbour counts as an edge.
1. Wire-up: `vortex_shape_vocabulary_test.cpp` pins `shapeKindDefault` and the view `default` kind;
   `opcode_tables_agree_test` runs unchanged (no opcode added).

#### Doc edits (this card's build)

- `design/vql-query-language.md` **§4.8.1** (l.916): grammar line `DimensionDefaultRule ::= SignedDimension
  "?:" ValueExpr` beside `DimensionShapeRule` (l.387); one paragraph: the default rule, closed values only,
  evaluated where the shape is made, links only when the signed dimension has no edge, predicate- and
  project-refused, and "never `:=`" (cross-ref l.1591 and contracts l.2207). Add the one-row table
  "`{ +d.tag ?: 'x' }`: predicate refuses; mask: links `d.tag` only if absent".
- **§4.8.3** (l.995): `apply_shape` and `$subject{...}` "apply supported assignments": add that a set
  overwrites and a default does not; `project` refuses both; the existing-edge check reads through
  store-backed neighbours, in the pre-state, before the mask. In the sentence at ~l.991-992 add that
  reciprocal-collision checking counts every default as if it applied, so the check is data-independent.
- `design/projects/vql-shape-dispatch-design.md` **§8.7** (l.2049): the "Default" reading (third) and the
  "Q8, ruled 2026-11-20" paragraph gain "replaced 2026-12-16 by SHAPEDEFAULT": a fifth reading, the
  shape-literal default, closed values only; the contract default is unchanged and still lazy.
  **Q8** (l.748-750): keep the 2026-11-20 text struck as superseded and record the new ruling and
  spelling. **§6.1** (l.828, Q8 row): "option (a) accepted" becomes "superseded by SHAPEDEFAULT
  (2026-12-16)"; "a `:=` default there refuses" narrows to "a `:=` after a target refuses". §8.9's
  refusal list keeps (b) and (c) with a pointer. Add this card as §11.15 and its status row to §11.4.
- The view section of `design/vql-query-language.md` (virtual dimensions, ~l.1591): the default rule as
  a read-time fallback, value captured at mint, `:=` on the same dimension refuses, `%` and
  bidirectional steps refuse.

#### Size, risks

*Size.* About 14 source files, ~420 lines of C++ plus the view (~100), ~700 lines of tests, ~100 of docs.

*Risks.* (1) `linked` vs `linkedMinting` (above); test 4 guards it. (2) An unused default is still
evaluated and charged, and in the several-subject path a scalar is minted for a row that does not link
(a closed value, no side effect beyond fuel and one orphan cell). (3) A default dropped silently after a
set on one edge may surprise; the fold is pinned by tests 3. (4) Disassembly output changes for shapes
with defaults only. (5) The negation-drops-default fold rule is new for defaults only; sets keep the
sign-keyed fold. (6) A view default captures its value at mint while `:=` re-evaluates per step; the
docs say so.

*Open questions, all ruled 2026-12-16.* 1. Spelling A. 2. Any closed expression, by value. 3.
Collision checks as if every default applied (data-independent). 4. `{!*, +d.x ?: 5}` keeps. 5a.
Predicate refuses by name. 5b. View accepts, reading V1. 6. Later negation drops an earlier default of
either sign; an Absent-holding neighbour is an edge.

#### 5a. A default in a predicate (`[{ +d.x ?: v }]`, `ShapeHolds`): refused

A predicate is a read-only test (spec ~l.993-994). The only readings that are read-only and not a second
spelling of another rule (P1, "absent, or equals v") has a truth table the glyph does not suggest, and
`none(...)` over it is a trap; the single-field case is `[all(d.x, . = v)]` today. Refused by name in
`validateShape`, the static emission and `ShapeHolds`: "a default rule cannot be tested; a predicate is
read-only (spec 4.8.2)". Revisit by owner ruling only (P1 would edit `ShapeHolds`' rule arm).

#### 5b. A default in a view: reading V1, accepted

*Facts.* A view is data: rule cells in source order on `d.vql.rule`, kinds `all|none|mask|pivot|computed`
(`view_cells.hpp:5-11`, `:58-65`), a handle naming source and view, and an epoch witness rank (`:46-49`).
Stepping a handle runs the fold routine (`compile_view_steps.cpp:~270-350`), then either the computed
rule's expression or a `RankBegin` walk of the physical rank wrapping each neighbour in a handle. The
virtual dimension is lazy, "nothing is cached and nothing is written" (spec ~l.1591-1596), and a `%`
write to it is refused. R8: arena cells append no operation.

*V1.* Stepping `+d.x` through the view walks the physical rank; if it yields no neighbour, the step
yields a fresh copy of the captured value instead. Nothing is written to the source or the view (R8).
Refused: **V2**, a minted edge (a write on view movement contradicts `view_cells.hpp:7-9`), and **V3**,
a guarded `:=` (the computed rule takes only a literal or an `./` path and has no conditional).

- *Laziness.* The probe runs on every step, so the default appears when the source's edge goes and
  vanishes when it returns; the value is captured at mint (ruling 2), unlike `:=`.
- *Witnesses.* The captured scalar hangs off the rule cell, a child of the view cell, so the handle's
  witness covers it. Each step yields a copy, never the rule's own cell.
- *Rule rank.* One new kind text `default` in `view_cells.hpp`, the same text as the held shape's
  `shapeKindDefault`, with one scalar on the rule's target edge. Unlike `computed`, the value is data,
  so a handle minted by another compile can answer it.
- *Fold.* The default is a non-negated mask hit that records a flag and the target cell, as
  `foldComputed` is recorded. A later `!d.x` or `none` hides it and clears the flag; a `:=` on the
  same signed dimension is refused at compile. Bidirectional steps and `%` writes through a defaulted
  dimension refuse by name.
- *Absent.* A neighbour holding Absent is an edge, so the default does not replace it.

*Core change (approved 2026-12-16):* the `default` kind text in `vortex/view_cells.hpp`; no VM, opcode,
wire or table change. An older reader refuses the unknown kind (the no-shims rule).


#### Built (2026-12-16, branch `shapedefault`)

Built as carded: `?:` parses to `DimensionDefaultRule`; rule kind `default`; mask, `apply_shape` and
the `ApplyShape` opcode skip a default where the subject holds the signed edge (the opcode reads it
with `linkedMinting`, so an unproxied store-backed edge counts); `ShapeHolds`, `ShapeProject` and
`project` refuse by name; the reciprocal check counts every default as a set. Tests:
`tests/xuzz/vql_shape_default_test.cpp`, `tests/xuzz/vql_dynamic_view_default_test.cpp`, and the
corpus and vocabulary additions. Deviations, each narrower than the card:

- *A view default holds a literal.* A view is minted at compile time, where an expression has no
  graph to evaluate it in, so `{ +d.x ?: $n + 1 }` in a view refuses by name. Every other consumer
  takes any closed expression.
- *A shape made and applied in one query takes a literal default only.* An expression default is
  captured when the `let` runs, and `apply_shape($s, ...)` in the same query is specialised before it
  has, as a computed value's target is; the handle made by an earlier query works (tested).
- *A default no later rule takes back is the only one a view mints* (`survivingDefaults`), so the fold
  needs no clearing flag; the shape-cells consumers apply the same fold.
- *The step* clears a per-step flag, sets it for each cell the walk reaches, and yields the boxed copy
  only when the flag is still clear after the walk.
