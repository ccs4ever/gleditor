# Closure recursion: a closure that applies itself, and what "true closures" then means

Status: research and design only, written 2026-12-16 at the owner's request. Nothing was built and
nothing was run (no build exists in this worktree), so every behavioural claim is **read from the
code, not observed**, and says so where it matters. Branch `closurerec` from
`feature/vql-completion` at `1e224788`. Paths are under `apps/common/xanadu/` unless they say
otherwise; line numbers are at that commit.

**Owner ruling, 2026-12-16 (recorded here).** All stage-4 cards of `vortex-operand-references.md`
(§6.5 items 1 to 4, including N4 / approval A4, closure records as reference cells) and their
related proposals are approved and **land before closure recursion**. This note therefore designs
on the assumption that stage 4 is done: closure, frame and bindings descriptor records are
`OpHandle` reference cells and the integer relocation map is deleted. Two parts of that were
already built when this was written (records as references, card 4h, §21 of that note; the map's
`references` list deleted with it); what remains of stage 4 is taken as done. Where this note says
what recursion would have needed without N4 it says so in one place (section 4.2) and the card
sequence starts after stage 4. One thing the ruling does not settle is whether "N4" includes the
nested note's O4 consequence that the arena moves closures and the held image is deleted
(`arena_copy_out.cpp:74-82` still refuses a runtime object today); the recommendation is built to
hold either way and section 3.6 says what changes if it is included (Q8).

Read with [`vortex-nested-closures.md`](vortex-nested-closures.md) (§6.4 cycles and recursion, §8,
§10 Q5, §14 to §16 as built), [`vortex-operand-references.md`](vortex-operand-references.md) (§4.2,
§6.5, §8 stage 4, §21 card 4h), [`vql-shape-dispatch-design.md`](vql-shape-dispatch-design.md)
§11.12 to §11.14 (V6), [`vm-restoration-coordinator-plan.md`](vm-restoration-coordinator-plan.md)
(the card log near l.1040 to l.1263, including the 2026-12-03 refusal of route (b)),
[`vlace-functional-language.md`](../vlace-functional-language.md) and
[`vicon-goal-directed-language.md`](../vicon-goal-directed-language.md).

## 0. Rulings and the build record (2026-12-16)

The note above was written before anything was built and before the arena moved closures. This
section is the state it is built against; where it disagrees with sections 1 to 7, this section wins
and the older text stays as the record of what was priced.

### 0.1 Owner rulings, 2026-12-16 (recorded here)

- **B2 approved.** A-R1: `ClosureInputSource::Self`, a descriptor role for it (written `input.self`,
  beside the five `input.*` roles it joins), and the apply-time supply of `application.handle`.
  A-R2: the VQL surface and its lowering to a `Self` port. The VQL spelling is **`$self`**: inside a
  lambda body it names the closure being applied (Q2 answered).
- **Mutual recursion is not required now.** REC4 is not built; A-R4a/b/c stay future (Q3 answered).
- **T1 to T13 define "true closures"** (Q6 answered), restated for the arena model in 0.3.
- **A-R3 is not approved.** If REC0 shows `FrameLimits::maxDepth` binds a recursion a user would
  write, the work stops and reports before the limit becomes a setting (Q4 left to that report).
  **Superseded 2026-12-17: A-R3 is approved, and VQL must emit tail calls (section 8).**
- **Stage 4 includes the arena moving closures** (Q8 answered; cards ARENAMOVE and ARENAWITNESS,
  `vortex-arena-moves-closures.md`): `held_closure.*` and the by-value held image are gone; captures
  are shared by reference; `project($f, {*})` copies a closure as a new identity; every closure root
  carries an epoch witness box on `d.vql.epoch` checked by `closureStaleReason`
  (`vortex/closure_witness.cpp`) at apply, tail-apply, `CheckClosureCall`, `ApplyLens`, capture and
  export. Accepted gap, from that note's section 14.2: an integer that held a closure number which was
  released and re-minted by a later `CreateClosure` runs the new closure, because that number is
  then a correctly witnessed fresh root. T8 below is stated around it.
- Sections 3.2, 3.6 and 4 priced B1 and the cyclic family against a held image. With the image
  deleted a cycle is only the arena's reachability problem; B2 is still chosen because it creates
  none, so the choice does not move.

Q1 (B2 is true recursion), Q5 (format) and Q7 (module ABI) are decided by what the build found:

- **Q5, format.** See 0.5: no `Structure` operation changes meaning, so by the rule in AGENTS.md no
  bump is owed for the role alone; the format number is therefore settled when the cards are done and
  reported there.
- **Q7, module ABI.** A `Self` source is a descriptor detail. `module_descriptor.cpp:187-212` derives
  a routine's parameter classes from `Applied` and rest inputs only and ignores `Capture`,
  `Context` and presence, so it ignores `Self` as well; no extension name is added. If a module-ABI
  reader turns out to need one, the work stops there.

### 0.2 What changed under the note, in one table

| the note says                                        | the built state                                                                         |
| ---------------------------------------------------- | --------------------------------------------------------------------------------------- |
| "held image", `held_closure.*`, `heldClosureStaleReason` | deleted; the arena moves a closure; the witness is `closureStaleReason`             |
| captured cells are copied by value when held (route (a)) | captured cells are shared by reference; a later write to one is seen                |
| `nested_closure_test.cpp:255` forged-cycle pin       | gone with the image; a cell cycle is the arena's reachability problem                   |
| `d.vortex.held` box, `d.vortex.uses` pair            | one epoch box on the root, `d.vql.epoch`                                                |
| image node count equal                               | cells minted for the closure equal, and cells retained after a collection equal         |

### 0.3 T1 to T13, restated for the arena model

A closure is "true" when all of T1 to T10, T12 and T13 hold (T11 is conditional on mutual recursion,
which is not required now, and is not built). Wherever a statement was phrased against a held image,
the arena equivalent is stated: the cells the closure mints, the cells a collection retains, and
refusal by the epoch witness.

- **T1, first-class.** A closure is bound, passed, returned, stored in a result or binding and applied
  from any of them. Unchanged.
- **T2, lexical capture.** It sees the variables of its creation scope. Captures are **shared by
  reference**: inside a program, and after settle or reclaim, the closure's capture is the very cell
  (one cell per capture; a program-minted captured cell is carried once). A write to a captured cell
  after the closure exists is seen by the closure. (Replaces "by value when held".)
- **T3, escape.** It outlives its creating frame, its query (settle), a reclaim (collection moves
  it), an export, save and load, applied afterwards with the same result and the same cycle count as
  the live run.
- **T4, direct recursion.** A closure applies itself by a name its own body can write (`$self` in
  VQL); the result equals the same computation through a `def` or through the self-passing fixpoint
  of option C, and the cycle counts are stated, not guessed.
- **T5, recursion through an escape.** A recursive `make($d)` returns a recursive closure; it
  survives settle, reclaim, copy-out, export and promote, and is applied after the program that made it
  is gone.
- **T6, identity.** Inside the body the self cell is `SameCell` as the callee, before and after a
  reclaim move (the root changes number, the equality does not).
- **T7, no cycle, no extra cells.** A `Self` closure mints exactly the cells of the same closure
  without the `Self` port plus the one `input.self` descriptor record; a collection retains the same
  difference and no more; and no cell reachable from the closure root over any dimension or
  reference reaches the root again (no cell cycle through a recursive closure). (Replaces "image node
  count equal" and the forged-cycle pin.)
- **T8, staleness.** A stale recursive closure refuses by name at apply, tail-apply, capture and
  export, with the words `closureStaleReason` uses (a released number is `NoCell`; an arena assigned
  over is `Released`); `Self` never supplies a stale root, because the stale check runs on the very
  handle that becomes `Self`. The one case the witness cannot see (a number released and re-minted by
  a later `CreateClosure`) is the accepted gap above and is pinned as such, not hidden.
- **T9, bounds.** Recursion past the frame depth limit refuses by name as a `Depth` budget stop,
  leaves the arena as it was and uses no host stack (run under a small stack limit). Whether the
  limit binds a recursion a user would write is measured in REC0; no setting is added (A-R3 is not
  approved).
- **T10, collection.** Dropping the last reference to a recursive closure lets a collection return
  its cells: the cell count after equals the count before the closure existed (reachability).
- **T11 (conditional, not built), mutual recursion.** Two roots in one collection, each refused stale
  by name when either is.
- **T12, nothing else moves.** `opcodeCount` is unchanged; the opcode table and vagent arity tests
  pass untouched; no fixture is regenerated.
- **T13, sealing is as before.** Sealing a program that applies a recursive closure refuses by the
  closure rows' text; no new mesh row exists.

### 0.4 T1 to T13 mapped to tests

Filled in as the cards land; every row names a test that exists in the tree. Files:
`tests/xuzz/closure_recursion_baseline_test.cpp` (REC0), `tests/xuzz/closure_self_test.cpp` (REC1 and
REC2, `zigzag::vortex`), `tests/xuzz/vql_closure_self_test.cpp` (REC3).

| T    | test (suite.name)                                                                                                                                                            |
| ---- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| T1   | `VqlClosureSelfTest.ASelfLambdaTakesSeveralFormalsAndIsPassedAndReturned`                                                                                                    |
| T2   | `VqlClosureSelfTest.ASelfLambdaAlsoCapturesWhatItsScopeBinds`                                                                                                                |
| T3   | `ClosureSelfLifecycleTest.ACollectionMovesASelfClosureAndSelfFollows`, `ACopiedOutSelfClosureIsItsOwnSelf`, `VqlClosureSelfTest.ASelfLambdaSurvivesCollectionsWithTheSameCycles` |
| T4   | `ClosureSelfTest.ARecursiveClosureAppliesItselfThroughItsSelfPort`, `ASelfTailCallStaysFlatWhereTheNormalCallStopsAtTheLimit`, `VqlClosureSelfTest.ALambdaAppliesItselfBy$self` |
| T5   | `VqlClosureSelfTest.AMakerReturnsARecursiveClosureThatEscapes`, `ClosureSelfLifecycleTest.APromotedSelfClosureRunsAsTheLiveOneDoes`, `AnExportedSelfClosureRunsAsTheLiveOneDoes` |
| T6   | `ClosureSelfTest.TheSelfPortAndTheCalleeAreTheSameCell`, `VqlClosureSelfTest.SelfIsTheCalleeBeforeAndAfterACollection`, `ClosureSelfLifecycleTest.AProjectedCopyIsItsOwnSelf` |
| T7   | `ClosureSelfLifecycleTest.ASelfClosureMintsOneRecordMoreAndHoldsNoCycle`                                                                                                     |
| T8   | `ClosureSelfLifecycleTest.AStaleSelfClosureRefusesByNameWhereItIsUsed`, `AnArenaAssignedOverRefusesTheSelfClosureItHeld`, `ExportRefusesAStaleSelfClosureByName`             |
| T9   | `ClosureSelfLifecycleTest.PastTheFrameLimitIsADepthStopOnASmallHostStack`                                                                                                    |
| T10  | `ClosureSelfLifecycleTest.ACollectionReturnsEveryCellOfADroppedClosure`, `VqlClosureSelfTest.DroppingTheLastReferenceReturnsTheCells`                                         |
| T11  | not built (mutual recursion not required)                                                                                                                                    |
| T12  | `ClosureSelfLifecycleTest.NoOpcodeWasAddedForSelf`                                                                                                                           |
| T13  | `ClosureSelfLifecycleTest.SealingAProgramThatAppliesASelfClosureRefuses`                                                                                                     |

REC3 surface, in `vql_closure_self_test.cpp`: `$self` outside a lambda refuses by name
(`SelfOutsideALambdaIsRefusedByName`); a formal or `let` named `self` shadows it
(`AFormalOrALetNamedSelfShadowsIt`); in nested lambdas it names the innermost
(`InANestedLambdaSelfNamesTheInnermost`); an outer variable called `self` is not captured
(`AnOuterVariableCalledSelfIsNotCapturedByALambda`); a `def` that makes a lens recurses through its
get closure (`ALensGetMayRecurseThroughSelf`), while a lens bound where it is written is syntax,
not a closure, and refuses `$self` by name (`AStaticLensGetHasNoClosureForSelfToName`). VQL has no
`*`, so sum and Fibonacci stand in for factorial. Measured at n=20: `$self` 1715 cycles, self-passing
1897, Z fixpoint more than twice that.

### 0.5 REC0 results (measured, `closure_recursion_baseline_test.cpp`)

Built and run on `feature/vql-completion` at `46785da9` plus this note; every number below is from
the test's own output, not read from code.

| question                                                          | result                                                                                                                                                                       |
| ----------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| self-passing fixpoint (option C), `sum` as `\($self, $n)`          | runs, is held by settle, survives a reclaim and is applied after the program is gone: 92 cycles per level, 0 closures created per level                                       |
| `let $f := \($n) $f($n)`                                          | parses; `$f` is empty at run time and the apply refuses `CheckClosureCall requires exactly one closure handle`                                                                |
| Z-style fixpoint through a recursive `def`                        | 2 closures and 10 environment cells per level (n=4: 9 closures, 45 cells; n=8: 17, 85) and 213 cycles per level: 2.3 times the cycles of self-passing and growing with depth     |
| depth through `ApplyClosure` (the `FrameLimits::maxDepth` of 128) | `sum(127)` runs and `sum(128)` is refused `activation frame depth limit exceeded` (a `Depth` budget stop): the limit **binds a 128-level recursion**, and VQL emits no tail call |

Two consequences. First, the Z form is the number `$self` is compared with: `$self` creates no
closure per level and should cost about what self-passing costs, without the caller passing the
closure. Second, **the depth limit binds**. A-R3 is not approved, so no setting is made; this is the
report the ruling asks for before one is. VQL has no multiplication in a value expression, so the
tests use the sum 1 + .. + n where the note said factorial, and Fibonacci for the tree shape.

### 0.6 Format (REC1)

**No ops format bump.** `input.self` is a descriptor record role that did not exist, so no stored
closure descriptor can carry it before this card: every file written at format 9 reads exactly as
before, and a reader without the card refuses a `Self` descriptor by name ("closure descriptor
contains an unknown record role"), which is the structural-refusal habit, not a compatibility shim.
AGENTS.md asks for a bump when a `Structure` operation's cells mean something else; none does here.
The sample fixtures hold no closure value (arena-moves note, section 14.1), so none is regenerated
(T12). PATCHHEAD keeps format 10. The role is spelled `input.self`, beside `input.capture` and the
other `input.*` roles it joins, where the ruling wrote `self.input`.

## 1. Answer in brief

- **The owner's ruling.** Recursion is part of "true closures". Nested closures (N1), sharing (N2)
  and references (N3) are built; recursion is the one thing section 6.4 and Q5 of the nested note
  left open, with the sentence "a closure that names itself needs a post-hoc write of the
  reference, which no opcode offers".
- **That sentence is true of one mechanism only.** A closure value is a claimed root plus records,
  and the root is minted *before* its records (`vortex/vortex_closures.cpp:855-865`). So "the
  closure's record names the closure" needs no post-hoc write if the writer is `makeClosureValue`
  itself; and it needs no record at all if the closure's own cell is supplied **when it is applied**,
  because `applyClosureValue` already holds the handle it was called through
  (`vortex_closures.cpp:1488, :1510`). The post-hoc opcode is the most expensive of six ways in; it
  is refused (section 2.1).
- **Does N4 (A4, closure records as reference cells) make a self-reference nearly free? Partly, and
  the dependency is narrower than the nested note supposed. N4 is now approved to land first
  (ruling above), so the sequence below starts after it.** The record half of N4 is already built:
  closure records are `OpHandle` cells since card 4h (`addReferenceRecord`,
  `vortex_closures.cpp:188`; `vortex-operand-references.md` §21.1; ops format 8,
  `segmented_ops_spool.hpp:97`). What is *not* built is the other half of N4, the arena moving
  closures (`arena_copy_out.cpp:74-82`, `arena_topology_copy.cpp:114`, `arena_manifold.cpp:2989`
  still refuse a runtime object). A self-record created by `makeClosureValue` would be free to
  *write* with or without N4 and expensive to *hold* without it (a cycle the held image refuses on
  purpose, `held_closure.cpp:295-345`). N4's remainder would make cycles free; recursion does not
  need N4 if the closure never contains itself (section 3).
- **Recommendation.** Make the closure's own cell a **frame-input source** (`ClosureInputSource::Self`),
  supplied at apply time from the handle. One enum value, one descriptor role, a count and a copy in
  the apply switch. No opcode, no cycle in any cell graph, so settle, reclaim, export, promote, the
  epoch witnesses and the N1 cycle refusal are untouched. It covers direct self-recursion and
  recursion through any closure that escapes. Mutual recursion between closure *values* is the one
  thing it does not give; section 2.5 prices three ways and defers the choice to evidence.
- **vlace needs nothing from this.** It already recurses, through a mutable thunk cell written after
  the closure exists (section 1.3). Its recursion is never held, so it never meets the refusal.

## 2. What recursion must mean

### 2.1 The four things, and the lifecycle they must survive

1. **Direct self-recursion.** A closure's body applies the closure it is the body of. Factorial,
   a tree walk, a loop written as a tail call.
2. **Mutual recursion (a `letrec` group).** `even` applies `odd` applies `even`, as values, each
   closure naming the other.
3. **Recursion through a held closure that escapes.** A `make($depth)` that returns a recursive
   closure, bound in a session, applied by a later query after the program that made it is gone.
   This is the case that exists only because of V6: before it, an escaping closure retained its
   whole program (`vql-shape-dispatch-design.md` §11.12 to §11.13).
4. **The lifecycle of the result.** Whatever a recursive closure is, it must survive the five
   things a closure value is put through:
   - *settle* (capture before the release, assemble after: `vql/execution.cpp:118-152`) and
     *reclaim* (capture, collect, assemble: `vql/reclaim.cpp:178-195`), joint across roots since N2;
   - *copy-out* and *promote*, which today refuse a runtime object that is not older than the floor
     (`zigzag/arena_copy_out.cpp:74-82`);
   - *export*, which relocates by the claim, not by nesting (`vortex/program_export.cpp:187-197`);
   - the *epoch witness*: a held closure's `d.vortex.held` box and a referenced closure's
     `d.vortex.uses` pair refuse a stale number by name (`heldClosureStaleReason`, nested note
     §16.1), so a recursive closure must not make a stale root look fresh;
   - *mesh and sealing*: `ApplyClosure`, `CheckClosureCall` and `ApplyLens` refuse the mesh
     (`opcode_table.hpp:1153`, `kMeshClosures`), so a closure, recursive or not, is not mesh-pure.
     Recursion adds no new refusal and removes none.

Two bounds exist already and recursion reaches both. **Depth:** a non-tail application pushes a
frame, and `FrameLimits::maxDepth` is a naked default of 128 (`vortex/vortex_vm.hpp:144`),
refused as `BudgetDimension::Depth` (`vortex/vortex_frames.cpp:487-489`). **Cycles:** the program's
cycle fuel. The owner's standing rule "no ceilings users work around" (memory
`feedback_no_ceilings.md`; the OSMIC precedent) makes the first a question (section 6, Q4): a
recursion depth a user must route around is a ceiling.

### 2.2 What each front end would spell, and what it does today

- **VQL lambda values** (`\($n) ...`, bound by `let $f := ...`). By reading, a free alias in a lambda
  body is a stream snapshotted at creation (`design/vql-query-language.md:2268-2271`, "Free alias
  streams snapshot membership at creation"), and `$f` is not bound until the lambda exists, so a
  lambda value cannot name itself. **This is the gap.** The recursion VQL has is *by name*: a
  `def` is a reusable native frame that can call itself or a sibling (`vql-query-language.md:2202`,
  `:2255-2260`), and a recursive `def` can return an escaping closure
  (`tests/xuzz/vql_closure_value_frames_test.cpp:171-195`). So recursion exists for named
  definitions and not for the closure value, which is what "true closure" asks for. Self-passing
  (`$f($f, 5)`) works by reading, since a closure is a value that can be an actual
  (`vql-query-language.md:2285-2286`, "recursive forwarding"), and is the baseline of option C.
- **vlace**: section 2.3.
- **vicon**: procedures are `Call` and `Return` frames named at compile time (`vicon/compiler.cpp:175`);
  there is no closure value, and the design states that "recursive procedures ... remain explicit
  limitations" (`vicon-goal-directed-language.md:311-313`). Nothing in this note changes that.
- **vagent**: "a language with no closures" (`docs/vagent-user-guide.md:1490`); higher-order
  structure is a compile-time template. It has no spelling and is not given one. Its checker reads
  arity from the opcode table, so a new opcode would reach it (a cost counted in section 3); a new
  frame-input source does not.
- **VPL and vprolog** hold no closure across a program area (nested note §4); Vlog recursion is the
  logic runtime's own.

### 2.3 What vlace does today, and why it is not the answer to this

vlace has `letrec` and recursion and no closure-recursion feature. Its mechanism, from the code:

- A function is a `CreateClosure` over a frame; a thunk is a fresh **cell** whose `d.thunk` edge
  names the closure to run (`vlace/lower_kernel.cpp:4-17`).
- `letrec` mints every right-hand side's thunk cell *first* and binds the names to them
  (`lower_kernel.cpp:840-852`), then creates each closure and writes it into its cell with an
  ordinary `Link` (`installThunk`, `lower_kernel.cpp:726-733`, `emitLinkWrite` on
  `kernelDims().thunk`). The closure captures the thunk **cell** by cell reference
  (`captureOperand`, `lower_kernel.cpp:1085-1110`), never the closure.
- So the "post-hoc write" the nested note says no opcode offers is, in vlace, a `Link` onto a cell
  that is not the closure. The closure value stays acyclic; the cycle runs through a mutable box.
  A tail-recursive loop uses `TailApplyClosure` (`lower_kernel.cpp:134-155`, `:805-809`, OAF-25),
  which replaces the frame, so a self-call in tail position is constant space.
- vlace is never held: nothing in vlace calls settle or reclaim, and a held capture would refuse
  the thunk cell anyway ("captured cell {} is linked on dimension", `held_closure.cpp:197`).
  Forward references in a recursive group are lazy by construction (a thunk is unforced), which a
  strict function-only mechanism does not replace: `letrec from n = n : from (n + 1)`
  (`vlace-functional-language.md:1130`) needs the thunk.

Consequence: a closure-level recursion feature would let vlace lower a *function* `letrec` without a
force and memo layer, a saving that is real but is a vlace optimisation, not a need. This note does
not ask vlace to move.

## 3. Options, priced

Common ground, so the table below can be short. A closure value is a root with a claim and a chain
of records: its descriptor (`OpHandle`), one `env.stream` record per capture stream, then one
`OpHandle` member per captured cell (`vortex_closures.cpp:855-866`). At apply, the members become
the frame's capture-port cells by reference (`:1617-1620`, `:1705-1708`). Captured cells are shared
inside a program and copied by value when held (route (a), `held_closure.hpp` header). The held
image refuses a captured cell with a link (`held_closure.cpp:197`) and refuses a cycle among closure
nodes by name (`orderNewClosures`, `held_closure.cpp:295-345`; pinned by
`tests/xuzz/nested_closure_test.cpp:255-278`). The arena's own reclaim is reachability with a
visited set (`arena_manifold.cpp:2970-3000`), so a cell cycle is safe for it, **if** `mayMove`
admits the cells, which a runtime object does not (`:2989`).

### 3.1 Option A: a post-hoc reference write (the Q5 opcode), refused

- *Mechanism.* A new opcode (ordinal 113, after `TailApplyClosure` 112, `opcode_table.hpp:1498`)
  that overwrites one environment member record of an existing closure with a reference.
- *N1 rules relaxed.* All of them: a cycle is now an honest value, so the "forged cycle" refusal
  (`orderNewClosures`) can no longer tell a real recursion from a corrupted record. It must become
  a strongly-connected-component pass with a two-phase assembly (mint every root, then write
  records), and `closureOver` (`held_closure.cpp:928`) is rewritten.
- *Value semantics.* A closure value stops being immutable after creation. Every reader of a held
  closure (the witness box, `d.vortex.uses`, export's stale loop) assumed the record list fixed at
  the mint. The opcode would need a rule that refuses a closure that is already held, and the
  rule is a new check in the VM.
- *Reclaim.* Reachability, as above; held images need the SCC pass. *Export.* Records are reference
  cells and relocate by what they name, so it works once the arena side does.
- *Opcode, vagent, mesh.* One table row (the table drives decode, mesh, export, disassembly and
  vagent arity, `vql-shape-dispatch-design.md` §11.11), a mesh refusal row, and an
  `opcode_roundtrip_test` row. Opcode ordinals are append-only, so it is a permanent addition.
- *Cost.* Highest of the options: a new opcode, a mutable closure, the SCC pass, the two-phase
  assembly, a hold-time guard. It also solves mutual recursion, which is why it stays on the list.
- *Verdict.* Refused for now. Section 4 shows the same reach is available more cheaply.

### 3.2 Option B1: the closure names itself at creation (the "self-slot")

- *Mechanism.* The descriptor declares one capture stream as "this closure"; `makeClosureValue`
  writes the root it has just minted into that stream's member record (it already holds the root
  before it writes any record, `:855-865`). `CreateClosure` needs one fewer source operand (a capture
  operand cannot name a cell that does not exist yet, so the arity rule at `:1214-1215` counts
  declared-self streams out).
- *Precision on N4.* Writing the record is free whatever N4's state: records are already `OpHandle`
  cells, so a record naming its own root is an ordinary reference. **Holding** it is the cost: the
  image sees closure N capture closure N and refuses it ("captures itself", `held_closure.cpp:324`).
  The pass must be taught that a declared-self stream is not a graph edge, which is exactly the
  descriptor knowledge B2 uses without the record.
- *With N4 (the arena moving closures)* the held image and its cycle pass disappear and B1's
  lifecycle is free. That is true of every cycle option, and N4's remainder is large (below); it
  does not make B1 cheaper than B2, because B2 creates no cycle for N4 to carry.
- *Cycles in storage.* One: root, record, root. Reclaim by reachability collects it when unreachable;
  a reference counter would not (none exists, so the question is closed, but it rules out ever adding
  one). Export and promote carry it as they carry any `OpHandle` loop; the loop is the delayed
  `SetValue` promote already implements (`vortex-operand-references.md` §4.2, "Persisted cost").
- *Opcode, format.* No opcode; a descriptor role; arity rule at `CreateClosure`.
- *Verdict.* Correct and one card larger than B2, with a cycle in every recursive closure. Not
  chosen; kept as the fallback if the owner requires that a closure's own records name it (Q1).

### 3.3 Option B2: the closure is a frame-input source, supplied at apply (recommended)

- *Mechanism.* Add `ClosureInputSource::Self` (`vortex/vortex_vm.hpp:156`, appended last so
  "Capture and Applied keep their original wire ordinals"). A frame argument port mapped from
  `Self` receives **one cell: the handle the closure was applied through**. The descriptor writes a
  `self.input` record beside the other source records (`vortex_closures.cpp:584-607`), the reader
  parses it (`:730-745`), `validateClosureSpec` requires a `Cell` port and at most one (`:288-325`
  region), and the two apply switches count it as one reference and fill it from
  `application.handle` (`:1617-1620` for the budget count, `:1705-1708` for the arguments).
- *Why it is a closure, not a trick.* The cell supplied is the closure value itself, so `CheckClosureCall`
  on the port reads the same descriptor and the same environment; `SameCell` of the port and the
  callee is true. A closure applied through a copy of its handle (`CopyCellRefs`) supplies the same
  root.
- *N1 refusal rules.* **None relaxed.** No cell, record or node refers to itself; the held image's
  cycle pass and the forged-cycle pin (`nested_closure_test.cpp:255`) stand exactly as they are.
  There is no "recursion edge" to distinguish from a corrupted record.
- *Value capture semantics.* Unchanged. The environment is what the creator captured; `Self` is not
  captured, so by-value copy has nothing extra to copy and a held closure's recursion is the held
  closure's own (the assembled root, whatever number it has this epoch).
- *Reclaim.* Nothing to reclaim: no cycle is ever created. A recursive closure costs exactly what a
  non-recursive closure of the same body costs, and a refcount-versus-reachability question never
  arises.
- *Held, settle, reclaim, N2, N3.* The image copies `frameInputs` as data (`specOf`,
  `held_closure.cpp:911-919`) and the apply path supplies the root, so a moved closure's `Self` is
  its new root with no rewrite. By reading no production code in `held_closure.*` changes; the card
  that proves it is tests only (section 4).
- *Epoch witness.* The stale check runs on the handle before `applyClosureValue`
  (`vortex_closures.cpp:1477`), and `Self` is that same handle, so a stale root is refused before it
  can be supplied. No witness is added, none can be skipped.
- *Export, promote.* A descriptor record with a new role text; promote carries role text since C5
  (`vortex-export-relocation.md` §20) and the record names no cell, so there is nothing to relocate.
  A reader without this card refuses the descriptor by name ("unknown record role"), so nothing
  mis-reads; whether that earns an ops format bump (8 to 9) is the owner's, Q5.
- *Opcode, vagent, mesh.* No opcode, so `opcodeCount`, the table and vagent's arity check do not
  move. Mesh: closures were already refused (`:1153`).
- *Tail calls.* `TailApplyClosure` goes through the same `arguments` (`:1730`), so a tail self-call
  is constant space where the producer emits it. Today only vlace emits it (grep over
  `TailApplyClosure` and `TailInvokeFrame`: `vlace/`, `vortex/` only), so a VQL self-call is a normal
  frame and is bounded by section 2.1's depth.
- *Cost.* One enum value, three small edits in `vortex_closures.cpp`, one in `vortex_vm.hpp`;
  per call, one extra port count and one cell reference, the cost of one more captured cell.
- *Limit.* Covers sections 2.1 items 1 and 3. Item 2 (mutual) is not covered: a closure knows its
  own root, not a sibling's.

### 3.4 Option C: a fixpoint in user code or stdlib, no core change

- *Mechanism.* Self-passing, `\($self, $n) ... $self($self, $n + -1)`, with a wrapper
  `\($n) $fact($fact, $n)`; or a Z-style `def fix($f) := \($x) $f(\($v) fix($f)($v), $x)`, which
  borrows recursion from `def` (`tests/xuzz/vql_closure_value_frames_test.cpp:171-195` shows a
  recursive `def` returning an escaping closure). Both are expressible in VQL by reading; neither
  was run.
- *N1 rules.* None relaxed: the closure is passed as an argument, so no cell refers to itself
  (the nested note's own observation, section 6.4).
- *Cost.* Per recursion step with the Z form, one or two closure creations, each
  `3 + streams + capturedRefs` cells (`vortex_closures.cpp:839-843`) and one tick of
  `closureValuesCreated_` (`:814`), a cap scoped to the program by A5 (nested note §14.6). A wrapper
  per use, and the self-argument in every signature, which a caller can pass wrongly. Depth is still
  section 2.1's.
- *Verdict.* It is the baseline REC0 measures and the stopgap users have today. It is not "true
  closures": the closure does not name itself, the callee's arity differs from the caller's, and
  the cost grows with depth. Kept as the comparison for B2's gain.

### 3.5 Option D: a `letrec` group (mutual recursion between values)

- *D1, a group opcode.* `CreateClosureGroup`: N descriptors in, N closures out, with a new source
  "the j-th root of this group" in each descriptor. The VM mints all N roots, then all records
  (the same ordering argument as B1, in one place). Cycles in storage: N-cycles. Needs the SCC pass
  in the held image. Opcode 113 and a table row. Highest after A.
- *D2, one group closure and thin wrappers, no opcode.* Lower the group to one closure `G` whose
  first formal is a member selector and whose body is a dispatch; `G` calls members through
  `Self` (B2). The user-visible `even` and `odd` are wrappers capturing `G` and a selector, which
  N1 and N3 already hold. Cost: a dispatch and a packed argument stream per call, an extra apply on
  the first call from outside, a front-end lowering that unions the members' captures. No core
  change beyond B2, and no cycle. It is a front-end price paid only by programs that use groups.
- *E, a recursion box with a declared dimension (vlace's own method made holdable).* A box cell is
  captured; `Link box d.vortex.rec closure` is written once after creation. A held capture would
  accept a link on that one dimension and copy the box with its edge. It reuses the in-program
  mechanism exactly, covers mutual recursion with N boxes and needs no opcode and no format change
  (a dimension is named on first use, as `d.vortex.held` is, `held_closure.hpp` header). Costs: the
  image gains cycles (SCC pass, two-phase assembly) just as in A, each recursive call reads a link
  and re-resolves a handle, and a box is a mutable cell any holder of it can re-point (the closure
  value is acyclic but the *meaning* is not immutable). The "cells and dimensions" preference
  (memory `feedback_solve_with_cells_and_dims.md`) favours it over A; the cycle in the image keeps
  it behind B2 and D2.
- *Verdict.* None built now. Mutual recursion between closure *values* has no consumer today
  (named `def`s are already mutually recursive, `vql-query-language.md:2202`; vlace has thunks).
  REC0's measurement and the owner's answer to Q3 choose among D2, E and D1, each as its own
  approval.

### 3.6 N4 as a carrier (not an option on its own)

If the arena moved closures, held images, `captureClosures`/`assembleClosures` and the witness boxes
could be deleted (nested note §5.5), and every cyclic option above would lose its image-side cost.
What that requires, by reading: lift the runtime-object refusals in `arena_copy_out.cpp:74-82` and
`arena_topology_copy.cpp:114`, give `mayMove` an answer for a closure root (`arena_manifold.cpp:2989`),
move settle and reclaim off `captureClosures` (`vql/execution.cpp`, `vql/reclaim.cpp`), and decide
what replaces the by-value rule (route (a), refused to be reopened) and the `d.vortex.held`
witness for a closure that now renumbers. It is an `ArenaManifold` core change plus two drivers plus
the deletion of `held_closure.*` (1,598 lines, `wc -l`). It needs no ops format bump by reading
(records are already references), and it is its own approval A4, as the nested note says.

### 3.7 The options side by side

| option                  | N1 rules relaxed | cycles in cells | held image change     | opcode | format         | covers mutual | cost      |
| ----------------------- | ---------------- | --------------- | --------------------- | ------ | -------------- | ------------- | --------- |
| A post-hoc write        | all (SCC pass)   | any             | two-phase, SCC        | +1     | none           | yes           | highest   |
| B1 self record          | self stream only | one per closure | skip declared-self    | none   | role, maybe +1 | no            | medium    |
| **B2 Self source**      | **none**         | **none**        | **none (tests)**      | none   | role, maybe +1 | no            | **small** |
| C user fixpoint         | none             | none            | none                  | none   | none           | by hand       | per call  |
| D1 group opcode         | SCC pass         | N-cycles        | two-phase, SCC        | +1     | role           | yes           | high      |
| D2 selector group       | none             | none            | none                  | none   | none           | yes (wrapper) | per call  |
| E recursion box         | box edge allowed | via the box     | two-phase, SCC, edge  | none   | none           | yes           | per call  |
| N4 (carrier, approved)  | image deleted    | any             | deleted               | none   | none by reading | with others  | stage 4   |

## 4. Relationship to N4, and sequencing

### 4.0 Sequence: stage 4 first (ruled), then recursion

N4 and the other stage-4 cards land before any card of this note (ruling, status). The question
"should N4 land first" is therefore answered by the owner, and what is left is what recursion is
designed against: **post-stage-4**, closure, frame and bindings records are `OpHandle` cells and no
integer relocation map exists. Consequences for the options:

- **B2 is unchanged and still recommended.** It creates no cycle and stores no cell number, so it
  neither needs nor is disturbed by stage 4; `Self` is resolved from the handle at apply, which any
  renumbering by the arena preserves by construction.
- **B1 and the cyclic family get cheaper, not free.** Records being references means a record naming
  its own root is an ordinary reference that export, promote and reclaim relocate by what it names,
  with no second list to keep in step. If stage 4 also includes the arena moving closures (the
  nested note's O4 consequence, section 3.6; Q8) the held image and its cycle pass are deleted and
  every cycle becomes the arena's reachability problem, which it already solves
  (`arena_manifold.cpp:2970-3000`). Then B1's only extra cost over B2 is the declared-self rule at
  `CreateClosure`, and A, D1 and E lose their image cost. B2 stays ahead because it leaves nothing
  cyclic to export, promote or reload at all.
- **The post-hoc write (A) changes character.** Post-stage-4 it is a write of one `OpHandle`
  record, the same primitive 4h gives every record; it remains a mutable-closure opcode and stays
  refused (section 3.1) unless Q3 wants mutual recursion by value and prefers it to D2.

### 4.2 What recursion would have needed without N4 (short, for the record)

Without stage 4 the closure records were `Int64` cell numbers rewritten by the relocation map on
export, promote and reclaim (`vortex-operand-references.md` §6.5 item 1). B2 needed none of it (no
number is stored), so B2 would have been buildable first. B1, A, D1 and E would each have written a
self-number the map had to rewrite, and the held image would have refused the cycle regardless, so
they would have waited for it. That is the only dependency recursion had on N4.

**What stage 4 costs** is that note's, not this one's: records are done (card 4h, ops format 8);
the arena-side movability of a closure root (`arena_copy_out.cpp:74-82`,
`arena_topology_copy.cpp:114`, `arena_manifold.cpp:2989`) and the deletion of `held_closure.*` with
N2's joint capture and N3's `d.vortex.uses` are the part this note cannot assume (Q8).

### 4.1 Cards and approvals

Each core, VM, opcode, stdlib or format change below is a separately numbered approval. Cards are
named for the branch convention the notes use.

- **REC0, pins and probe (no production code, no approval).** In `tests/xuzz/held_closure_test.cpp`
  and `vql_closure_value_frames_test.cpp`, plus a probe beside `tools/nested-closure-probe.cpp`:
  1. a self-passing recursive closure runs, is held by settle, survives reclaim and is applied
     after the program is gone (the C baseline, by reading it works: nested closures are held);
  2. `let $f := \($n) ... $f($n)` today: pin whatever the refusal or unbound result is, by name;
  3. cells and closure creations per recursion level of the Z form (the number B2 is compared
     with);
  4. recursion depth against `FrameLimits::maxDepth` 128: the depth at which a recursive closure
     refuses `Depth`, through `ApplyClosure`.
- **REC1, the `Self` frame-input source. Approval A-R1.** `vortex/vortex_vm.hpp` (enum value),
  `vortex/vortex_closures.cpp` (descriptor writer and reader, `validateClosureSpec`, the two apply
  switches). Tests: unit (`vortex_closure_test.cpp`: a `Self` port receives the applied handle, a
  second `Self` or a non-`Cell` port is refused by name, `SameCell` of port and callee is true,
  ApplyLens applies a lens whose get uses `Self`), and a descriptor round trip.
- **REC2, lifecycle proof (tests only, no approval; production code only if a test finds a gap).**
  held, settle, reclaim, N2 joint, N3 external reference, export, promote, ops reload, stale
  refusal, sealing refusal, each for a `Self` closure (section 5).
- **REC3, the VQL spelling and lowering. Approval A-R2.** The owner chooses the surface (Q2);
  `vql/closure_lambda_syntax.*` recognises a name the lambda binds for itself, `vql/compile_call.cpp`
  maps it to a `Self` port instead of a captured alias, and `design/vql-query-language.md`
  documents it. No VM change. Also **A-R3** (conditional on REC0's depth finding): make
  `FrameLimits::maxDepth` a `system://settings` row, as `vql.held_closure.max_nodes` is (nested note
  §14.2), so a recursion depth is configuration and not a hidden ceiling.
- **REC4, mutual recursion between values (conditional, not requested now).** D2, E or D1 chosen
  from REC0's numbers and Q3; each is its own approval (A-R4a, A-R4b, A-R4c). D2 needs no core
  change and only A-R2's lowering; E needs a change to `held_closure.cpp` (a core class change as A1
  was); D1 an opcode, a table row, vagent and mesh rows.
- **REC5, vlace (no card).** vlace keeps its thunks (section 2.3). If the owner wants function
  `letrec` lowered to `Self` where the right-hand side is a lambda, that is a vlace card with its own
  approval and a measurement of the force and memo layer it removes; none is requested.
- **Stage 4 (approved 2026-12-16, lands before REC0).** Not a card of this note. REC0 starts
  after it and re-reads sections 3.2 and 3.6 against what actually landed (Q8).

Numbered approvals, in one list:

| id   | what                                                                       | card | note                                |
| ---- | -------------------------------------------------------------------------- | ---- | ----------------------------------- |
| A-R0 | none: pins and a probe                                                     | REC0 | tests and `tools/`                  |
| A-R1 | `ClosureInputSource::Self`, `self.input` descriptor role, apply supply     | REC1 | VM core; no opcode; format Q5       |
| A-R2 | VQL spelling of a self-naming lambda and its lowering to a `Self` port     | REC3 | language surface and doc            |
| A-R3 | `FrameLimits::maxDepth` as a `system://settings` row (conditional on REC0) | REC3 | configuration, not a new ceiling    |
| A-R4 | mutual recursion between values: D2, E or D1, one approval each            | REC4 | not requested; Q3                   |
| A4   | closure records as references, stage 4 (approved 2026-12-16)               | none | lands first; not requested here     |

## 5. Tests and acceptance criteria for "true closures"

These are **inferred** from the owner's ruling and the repository's habits (each held-closure card
pinned its claim by a flipped test: nested note §14.3). The owner is asked to confirm them (Q1, Q6).
A closure is "true" when all of T1 to T10 hold, and T11 when mutual recursion is approved.

- **T1, first-class.** A closure is bound, passed, returned, stored in a result or binding and
  applied from any of them. (Holds today; REC0 pins it.)
- **T2, lexical capture.** It sees the variables of its creation scope with the capture rules in
  force: shared inside a program, by value when held (route (a)).
- **T3, escape.** It outlives its creating frame, its query (settle), a reclaim, and an export,
  save and load, applied afterwards with the same result and the same cycle count as the live run
  (the `CallingItCostsTheCyclesCallingTheSourceDoes` equality, `held_closure_test.cpp:306`).
- **T4, direct recursion.** A closure applies itself by a name its own body can write; the result
  equals the same computation through a `def` (VQL) and the cycle counts are stated, not guessed.
- **T5, recursion through an escape.** A recursive `make($d)` returns a recursive closure; it is held,
  reclaimed, exported and promoted, and applied after the program is gone (REC2's matrix).
- **T6, identity.** Inside the body the self cell is `SameCell` as the callee, before and after a
  reclaim move (the root changes number, the equality does not).
- **T7, no cycle, no extra image.** A `Self` closure's held image has the same node count as the
  equivalent non-recursive closure, and the arena holds no cell cycle among closure roots for it; the
  N1 forged-cycle pin (`nested_closure_test.cpp:255`) still refuses a record rewritten to name its
  own root.
- **T8, staleness.** A stale held recursive closure refuses by name where it is applied, captured
  and exported, with the words `heldClosureStaleReason` already uses; `Self` never supplies a stale
  root.
- **T9, bounds.** Recursion past the depth limit refuses by name as a `Depth` budget stop and leaves
  the arena as it was (no host stack use: run under the 128 KiB stack limit N1's chain test sets); a
  setting changes the limit if A-R3 is approved.
- **T10, collection.** Dropping the last reference to a recursive closure lets reclaim return its
  cells: the cell count after equals the count before the closure existed (reachability, no leak).
- **T11 (conditional), mutual recursion.** `even`/`odd` as values, held and reclaimed together
  (N2's joint capture keeps the pair one image); a pair refused stale by name when either is.
- **T12, nothing else moves.** `opcodeCount` is unchanged for REC1; `opcode_roundtrip_test` and the
  vagent checker's arity tests pass untouched; no fixture is regenerated unless Q5 chooses a bump.
- **T13, sealing is as before.** Sealing a program that applies a recursive closure refuses by the
  closure rows' text; no new mesh row exists.

## 6. Open questions for the owner

1. **Is the closure's own cell supplied at apply (B2) "true recursion", or must the closure value
   contain itself (B1)?** Observable difference: only a tool that reads the records. B2 has no cycle
   to hold, reclaim or export; B1 has one and needs the declared-self rule in the image. T7 assumes
   B2.
2. **The VQL spelling.** `let rec $f := \($n) ... $f($n + -1)`, a named lambda `\f($n) ...`, or a
   reserved `$self`? This note proposes none; A-R2 needs the choice, and it decides whether a
   recursion through an outer alias is an error or a capture.
3. **Mutual recursion between closure values: wanted?** Named `def`s already do it and vlace has
   thunks, so no consumer is known. If wanted: D2 (front end only, a dispatch per call), E (a box on
   a declared dimension, an image change) or D1 (an opcode). T11 and REC4 wait on this.
4. **Depth.** `FrameLimits::maxDepth` is 128 (`vortex_vm.hpp:144`) and VQL emits no tail calls, so a
   VQL recursion beyond 128 non-tail levels refuses. Is that acceptable, should it be a settings row
   (A-R3), should VQL emit `TailApplyClosure` for self-calls in tail position (it needs `ext.tail-call`
   in any module that holds it, `opcode_table.hpp:357`), or both? Under "no ceilings users work
   around" the owner's answer decides whether recursion is merely allowed or useful.
5. **Format.** A new optional descriptor role is read only by new readers and refused by name by old
   ones. By AGENTS.md ("bump when a Structure operation's cells mean something else") that needs no
   bump; the owner may prefer ops 8 to 9 and a regenerated fixture set to keep one version per
   meaning.
6. **Are T1 to T13 the right definition of "true closures"?** In particular T2 keeps the by-value
   hold ruling; T3's equality of cycles is the repository's habit, not a stated requirement.
7. **Module ABI.** `module_sandbox.cpp:85-110` classes the closure opcodes "core", and tail calls
   carry the extension `ext.tail-call`. Does a descriptor with a `Self` source need an extension name
   of its own (`ext.closure-self`), or is it a descriptor detail like any other source?
8. **Does the approved stage 4 include the arena moving closures?** If yes, held images, N2 and N3's
   machinery are deleted and REC2's matrix tests the arena instead (T3, T5, T8, T10 unchanged in
   statement); if no, the held image stays and B2 is built on it as written.

## 7. Refused alternatives, in one place

- **A post-hoc reference write (A).** The most general and the most expensive: a mutable closure,
  every N1 refusal dissolved, two-phase assembly, a permanent opcode. The same reach for the cases
  with consumers is available without it.
- **A self-record in the closure (B1) as the first mechanism.** Correct, but it creates a cycle in
  every recursive closure for no semantic gain over supplying the handle at apply, and it makes the
  held image's refusal depend on a declared-self rule.
- **Making recursion wait on the arena moving closures.** Stage 4 lands first by ruling, but B2
  creates no cycle, so its design does not depend on what part of stage 4 reaches the arena.
- **A refcount or a cycle collector for closures.** Reclaim is reachability
  (`arena_manifold.cpp:2970-3000`); adding counting for one value kind is a second reclamation rule.
  B2 needs none.
- **Making `Self` a capture (a self cell copied into the environment at hold).** That is B1 with the
  cycle moved into the image; it reintroduces exactly what N1 refuses.
- **Moving vlace to closure recursion now.** Its thunk is the laziness mechanism as much as the
  recursion one; a function-only replacement leaves two mechanisms for one construct.
- **Lambda-lifting a recursive closure into a `def`.** It changes arity records and `formalNames`
  and cannot represent a closure chosen at run time (the nested note's O5 reasoning, §5.6).

## 8. Card DEPTHTAIL: the depth limit as a setting, and VQL tail calls (2026-12-17)

### 8.1 Rulings recorded

- **A-R3 approved.** REC0 found the limit binds (section 0.5: `sum(127)` runs, `sum(128)` is refused
  as a `Depth` budget stop). `FrameLimits::maxDepth`, a naked `128` (`vortex/vortex_vm.hpp:144`),
  becomes a `system://settings` row.
- **VQL must emit tail calls.** Open question 4 asked "a setting, tail calls, or both"; the answer
  is both. A setting alone makes recursion configurable, not useful: any depth the owner picks is a
  ceiling a loop written as a self-call will meet. The tail row is what makes a loop a loop
  (section 8 of the ABI note, `vortex-module-abi-extensions.md` section 8).

Neither part needs a core change. The rows `TailInvokeFrame` (111) and `TailApplyClosure` (112)
exist (OAF-25, PR-27), `ext.tail-call` exists, and vlace already lowers to them (OAF-25 step 2,
`vlace/lower_kernel.cpp:134-155`). No opcode, VM semantics, module ABI or ops format changes, so no
format bump is owed. If building either part finds otherwise, the work stops there.

### 8.2 The setting

**Row `vortex.frame.max_depth`**, integer, default 128, unit activation frames, in the `vortex.*`
group beside `vortex.call.max_depth`. Why a new row and not `vortex.call.max_depth`: that row bounds
the frames one *module ABI call* may nest and is clamped into the per-call arming
(`vortex/module_runtime.cpp:761-770`, the smaller of the request, the inherited allowance and the
row); it is never read by a VM that runs a query directly, and the two limits answer different
questions (a call's allowance versus a session VM's ceiling). Reusing it would make the ABI's
sandbox allowance the knob for ordinary queries. Cost of two rows: one more line in the catalogue;
the module call still stops at the smaller of the two, which the row's notes say.

- **Default and the naked literal.** `FrameLimits::maxDepth` is initialised from a named
  `defaultFrameMaxDepth = 128` beside the struct, as `defaultShapeMaxDepth` sits beside
  `ShapeLimits` (`vortex/shape_limits.hpp:22`). The seeded row takes its default from that
  constant, as every neighbouring row does (`system_docs.cpp:900-935`), so the row, the engine and a
  host that reads no store agree, and a test pins it.
- **Validation.** The schema is `integer` with the default; the catalogue's schemas carry types and
  defaults, not ranges. The range is the reader's, as for the other limits: only a **positive**
  integer replaces the default (`ui/vortex_host.cpp:128-139`), because zero would refuse every call
  (`vortex_guard_test.cpp:868` pins a depth-0 refusal) and a negative or non-integer value is not a
  depth. There is no upper bound to pick: a frame is a heap record, not native stack (REC0 saw no
  host stack growth at the stop), so what a high value spends is arena cells, which
  `FrameLimits::maxBackingCells` (1,048,576) and the cycle budget already bound. A user who raises
  the depth to 10,000 is not unsafe; one who raises it to 10^9 meets the cell ceiling first, by name.
- **How the engine receives it.** The VM is device-free and reads no store. It already takes its
  limits by `setFrameLimits` (`vortex/vortex_frames.cpp:201`), the same way the VQL engine takes
  `ShapeLimits`. So the host passes it in, once, as `VortexHostConfig::frameMaxDepth` read in
  `fromStore`, and applies it to the primary VM and to every worker context's VM
  (`ui/vortex_host.cpp:150-160`, `:266-270`, `makeWorkerContext`). Refused alternative: the VM reading
  the setting live on every call. It would put a store lookup in `invokeFramePrepared`, which is hot
  (`vortex/vortex_frames.cpp:487`), and a store dependency in a device-free core.
- **Other hosts.** `vquery`, `vqueryc`, `vpl`, `vplc`, `vprolog` and `vlace` build their VM directly
  and read no `system://settings` (only `VortexHost` does, `ui/vortex_host.cpp`; `xuzz_app.cpp` binds
  it). They keep the compiled default, 128, exactly as they keep the default shape limits. This is
  the existing precedent for every `vql.*` and `vortex.*` row, and adding a settings reader to five
  programs for one number is a separate decision. vlace sets its own 512 for evaluation nesting
  (`vlace/run_vm.cpp:92`, `lower_context.hpp:51`) and a logic solve raises its own
  (`vortex/logic_compile.hpp:98`); both are deliberate overrides and stay.
- **Tests run with defaults.** Every existing test builds a VM or a `VortexHost` with no row, so
  they see 128 as before; the new tests configure a store.
- **Schema and notes.** `system_docs.cpp` gets the seeded `SettingSpec` with `.notes` ("Role: ...
  (unit: frames)"), stating that a module ABI call stops at the smaller of this and
  `vortex.call.max_depth`.

### 8.3 VQL tail calls: what is in tail position

A tail call replaces the active frame (`vortex/vortex_tail_call.cpp:50-103`): it pops the frame on
`ReturnFrame`'s journal and pushes the callee into the popped frame's result slots, so depth stays
constant. Only a **frame body** has a frame to replace: the body of a frame-eligible `def`
(`compileFrameDefinition`, `vql/compile_call.cpp:1573`) and of a lambda value
(`compileClosureLambda`, `:2093`; its body is compiled by the same function). A `def` that is
inlined at its call site has no frame of its own, and the top-level query body runs in the
program's frame, which no caller waits on in a useful sense; neither is touched.

Emitted as a tail call, when the call is the whole value of a path that ends the frame:

1. a value body, `def f($n) := CALL` and `\($n) CALL`;
2. the last statement of a script body, when its action is `return CALL` with that single item (a
   def call may be written bare, `return f(..)`, which the parser reads as a one-step path; it is
   taken as the same call only for a frame-eligible def whose actuals cover its formals, so no
   receiver is read from the context);
3. either arm of an `if ... return ... else return ...` in that last statement, recursively, which
   is how a loop is written (`compile_block.cpp:153`);
4. a block whose bindings are only `let`s (the body of a `let ... in`).

And the call is one of exactly two forms, the ones whose callee frame is known to be VQL's own:

- **`$self(...)`** lowers to `TailApplyClosure` in place of `ApplyClosure`
  (`compile_call.cpp:339`), same inputs, no output; the preceding `CheckClosureCall` stays.
- **A call of a frame-eligible `def`**, itself or another (mutual recursion between defs is what
  `activeCalls_` already supports through frames), lowers to `TailInvokeFrame` in place of
  `InvokeFrame` (`:1517`), same descriptor and actuals, no result output.

**`$f(...)` through any other closure value: refused when DEPTHTAIL landed, a tail call since
TAILGEN-b (section 9.5).** The tail row required the callee's result port kind to equal the
replaced frame's (`vortex_tail_call.cpp`). A VQL frame returns a `Stream`; a vlace closure returns a
`Cell` (`vlace/lower_kernel.cpp:606`), and the plain `ApplyClosure` accepts either, so a tail call
would have turned a working call into a refusal. TAILGEN-b lets a `Cell` callee replace a `Stream`
frame and has `ReturnFrame` write the result as the frame's caller reads it, so any explicit call
of a closure value is lowered as a tail call and the module requires
`ext.tail-call.cell-result`. A continuation-passing loop through a closure argument is flat.

**Not a tail call, ever:** a call that is an operand (`$n + $self(..)`), an argument of another call,
a condition, a `for` or `where` body, a return of more than one item, anything inside an aggregation
or stream operator (the frame is needed to consume the stream), a lens `get` or `put` (compiled
inline at the step, never a frame body), an `effect` clause (it opens a mutation group the tail
refuses to leave, `vortex_tail_call.cpp:30-31`), and any frame with a **typed formal, a destructuring
formal or a return type**. A typed formal pushes a participating guard and a return type is a
postcondition; the VM refuses a tail call that would skip either (`:32-46`), and "a tail call never
skips a frame's postconditions" is the ABI's own rule. Static exclusion keeps that from becoming a
run-time refusal of a program that ran. Typed recursion (`def pure total($n: Int): Int`, as the
existing tests write it) therefore stays non-tail and bounded by the depth setting.

### 8.4 What it costs and what it changes

- **Ops.** A tail call is one op where the call was an `ApplyClosure` or `InvokeFrame` plus its
  result `StreamClear`, and nothing is appended after it on that path. The ops after an ended path
  (the join, the result append, `ReturnFrame`) are still emitted, because another arm may reach
  them; when every arm ends in a tail row they are unreachable and cost one op each in the program,
  never at run time. No existing op-count pin covers a recursive frame in tail position, so none
  changes (the full suites were run to check).
- **Cells.** Depth is constant; backing cells are not: each iteration mints one per local and
  nothing frees one in the call (ABI note section 8.3). A tail loop is bounded by `maxBackingCells`,
  by the call's cell ceiling and by cycles, not by depth. `maxBackingCells` is a lifetime total on a
  bare VM, so a loop of N iterations over L locals stops near 1,048,576 / L; the VM-level test pins
  the shape. This is stated, not fixed: reusing the popped frame's cells is unsound when a closure
  captured them (ABI note section 8.3).
- **Control flow.** A tail row has no `+d.spin` successor, so a path that ends in one cannot be
  followed by the join of an `if`. The lowering ends such a path with a fresh, otherwise
  unreferenced cell as the current tail (`vlace/lower_context.cpp:141`, `abandonTail`), so the next
  label keeps the predecessor `VortexCore::hasPipeline` expects (`vortex/vortex_core.cpp:567`), and
  skips the `#IF_JOIN` jump on that arm.
- **Debugging and trace.** A tail call leaves no frame behind: a failure inside the callee reports
  the callee's frames without the replaced ones, as in any language with proper tail calls. The
  depth stop reports the depth of the stack, which no longer counts a tail loop.
- **Results.** The callee's result stream goes straight to the replaced frame's destination
  instead of being appended into this frame's result and returned. For a frame whose last statement
  is a single `return CALL` the two are the same stream; every path the lowering marks as tail is
  one where nothing else was appended to this frame's result (a tail arm returns one item). The
  conformance suites run unchanged, and the new tests compare a tail and a non-tail lowering of the
  same program.
- **Sealing and the mesh.** A module that holds a tail row declares `ext.tail-call` as required
  (`vlace/lower_modules.cpp:196-201`). VQL's `SessionModuleExporter` builds modules from `def`s; it
  adds the same requirement only when the compile emitted a tail row, so a module without one is
  unchanged in id and cost. Tail rows are not mesh-runnable (frames never are), so a sealed mesh
  artifact refuses them as it refuses `InvokeFrame`. A host that links such a module enables
  `ext.tail-call` on its runtime (`Runtime::enableExtension`); no composition root does by default,
  and none that exports VQL exists in `apps/` today, so only tests turn it on.
- **Format.** Nothing persisted changes meaning. A stored program that holds a tail row is read by
  a build that has the rows (they exist at format 10); no bump.

### 8.5 Refused alternatives

- **Raising the default depth instead of a row.** Moves the ceiling, keeps it hidden.
- **A depth setting without tail calls, or tail calls without the setting.** Each leaves the other
  half of "useful recursion" unsolved (section 8.1).
- **Tail calls for every `$f(...)` with the kind check as it was.** Turns a working cross-language
  application into a refusal (section 8.3); section 9.5 approval 1 is the fix.
- **A dedicated VQL opcode or a VM mode that falls back to a plain call when the result kinds
  differ.** Would need a core change (not approved) to cover a case the compiler can decide itself.
- **Reading the setting inside the VM.** Section 8.2.

### 8.6 Cards

| id        | what                                                                                   | tests                                                                                                |
| --------- | -------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------- |
| DEPTHTAIL-a | `vortex.frame.max_depth`, `VortexHostConfig::frameMaxDepth`, applied to all VMs      | default 128 preserved; a higher and a lower limit take effect; zero and non-integer refused          |
| DEPTHTAIL-b | VQL tail lowering of section 8.3, `ext.tail-call` on exported modules                | `$self` loop at 10 times the limit stays flat; non-tail still stops at the configured depth; def self and mutual tail calls; results equal to the non-tail lowering; op-count pins |

## 9. Card TAILGEN: the two tail-call gaps DEPTHTAIL left (2026-12-17)

Design only; nothing here is built. Every claim cites `path:line` at `feature/vql-completion`
`03b506f8`; no build was run, so every cost is an estimate and says so. DEPTHTAIL (section 8)
excluded two things: (G2) `$f(...)` through a closure value other than `$self`, and (G3) frames with
a typed or destructuring formal or a declared return type, plus `for`/`where` blocks, multi-item
returns and effect clauses. The owner asked for both to be carded.

### 9.1 G2: why `$f(...)` is refused, and a hazard the first note missed

The tail row refuses a callee whose result port kind differs from the replaced frame's
(`vortex/vortex_tail_call.cpp:82-87`). A VQL frame returns a `Stream`; a vlace closure returns a
`Cell` (`vlace/lower_kernel.cpp:606`). The plain `ApplyClosure` accepts either because it checks
only the output count (`vortex/vortex_closures.cpp:1568`). VQL cannot tell at compile time which
kind `$f` holds: the closure is a handle read from a binding, and `CheckClosureCall` is the first
place anyone looks at it (`vql/compile_call.cpp:339-345`).

Section 8.5 refused a "VM mode that falls back to a plain call" and a relaxed rule in a line. The
code says more than that line did, and it changes the pricing of option (a):

- **The kind decides how the result is written, not where.** `ReturnFrame` writes each result by
  the *returning* frame's kind: a `Stream` result replaces the destination's stream, a `Cell`
  result sets a reference (`vortex/vortex_frames.cpp:911-927`). The Cell branch erases no stream
  entry at the destination.
- **A stream entry shadows a reference.** `forEachResultCell` reads `streams_` first
  (`vortex/vortex_streams.cpp:88-92`) and the reference only if there is none (`:96-101`).
- **A tail call's destination is the replaced frame's result slot, which VQL cleared first.** A
  non-tail def call emits `StreamClear` for the result slot before `InvokeFrame`
  (`vql/compile_call.cpp:1577-1579`); a lambda frame does the same (`:2123-2125`, `#FRAME_RESULT_CLEAR`).

So if the kind check were simply deleted, a vlace closure replacing a VQL frame would write a
reference beside a live empty stream, the reader would see the stream, and **the result would be
silently lost** rather than refused. The check is not only conservative; it is the thing preventing
a wrong answer. A relaxation has to make the write follow the *expected* kind, not the producer's.

The reverse (callee `Stream`, replaced frame `Cell`) is a separate hazard: a vlace frame that
tail-applies a VQL closure would write a stream where its caller reads a single reference, and a
`Cell` port must hold at most one cell (`vortex_frames.cpp:896-897`), a bound a Stream producer was
never checked against. vlace emits a tail row for every application in tail position
(`vlace/lower_kernel.cpp:134-155`), so a host that hands a VQL closure to vlace code meets the
refusal today. No `apps/` composition root does that (the vlace prelude and `vlace` itself build
only vlace closures), so it is recorded, not carded (open question 3).

### 9.2 G2 options, priced

All counts are estimates; nothing was measured. "Per call" means per tail-lowered `$f(...)`.

**(a) The tail boundary adapts the kind: callee `Cell` into a replaced `Stream`.**
`tailInvokeFramePrepared` accepts `(callee Cell, replaced Stream)` and records the *expected* kind
on the pushed callee frame; `ReturnFrame` writes each result in the expected kind. The adaptation
is total in this direction (a Cell of zero or one cell is a Stream of zero or one), so it needs no
run-time test of the data.

- *Core change:* yes. Two VM functions (`vortex_tail_call.cpp:77-86`, `vortex_frames.cpp:911-927`)
  and one field on `ActivationFrame` (`expectedKinds`, empty means "the descriptor's own"); a tail
  chain forwards the replaced frame's `expectedKinds` if set, else its `resultPorts` kinds, so a
  chain of tail rows keeps asking for what the original caller reads. `ActivationFrame` is held by
  `shared_ptr<const>` and snapshotted whole by a `ChoicePoint` (ABI note section 8.4), so the field
  needs no new table and no new rollback.
- *Alternative inside (a), refused:* `ReturnFrame` writing a Stream whenever the destination is
  already stream-registered. One hash lookup on the Cell branch, no field, but it guesses the
  expectation from run-time state that a `StreamClear` happens to have left; a destination that was
  never cleared would take the Cell form and a later reader that expects a stream would differ.
  The explicit field costs one empty vector per frame and states the contract.
- *Cost per call:* the same single op as today's `$self` tail row; the kind compare in the tail
  path becomes a two-case test; `ReturnFrame` pays a vector-empty test per result port (estimate
  under 1% of a return, which today also does a set insert and a typed-register erase).
- *Module ABI:* the contract in section 8.2 of the ABI note ("the callee's result ports must match
  ... in kind") is loosened for one pair. Loosening is monotone: no program valid today changes
  meaning. But a module compiled to rely on it and linked on an older runtime would link and then
  refuse at run time, only on the path that applies a Cell closure, and a load-time check is what
  the ABI is for. So it takes **a new required extension id, `ext.tail-call.cell-result`** (the
  style of `ext.capabilities.scope.store`), which `verifyAndLink` refuses by name on a runtime
  without it. VQL requires it only when it emitted a `$f` tail row, so a module with only `$self`
  and def rows is unchanged in id and cost, as section 8.4 did for `ext.tail-call`.
- *Opcode append-only rule:* no row added; ordinals 111 and 112 and their arities keep the
  meaning they have. `tests/xuzz/opcode_tables_agree_test.cpp:340` and the sandbox and template
  golden files (`tests/samples/vortex/sandbox_isolated.txt`, `template_legal.txt`) do not move; the
  sandbox classifies the rows by name, so the new id is a runtime enable and no new decision.
- *vagent arity rows:* none change (no row, no arity).
- *Mesh and sealing:* none; tail rows are not mesh-runnable (`opcode_table.hpp:349-360`,
  `meshRefusal` `kMeshClosures`), so `Sealed` refuses them before kinds matter.
- *vlace and VQL interop:* a VQL loop through `$f` stays flat when `$f` is a vlace closure, and its
  vlace callee runs at constant depth in turn if it tail-applies a vlace closure. vlace-to-vlace
  and VQL-to-VQL are untouched (equal kinds).
- *Refusal text:* for the reverse pair the refusal stays, and is reworded to name the direction.

**(b) A run-time kind test in VQL's lowering, with a plain call when the kinds differ.** The VM
cannot do this itself: a tail row has no output and no successor (`opcode_table.hpp:1492`,
`out = exactly(0)`), so a fall-back "plain call" has nowhere to put its result or to continue
(this is why section 8.5 called it a core change, and it still is one). The compiler can: one new
query row, `ClosureResultKind` (ordinal 113, `Family::Closure`, one input, one output), then a
branch: Stream, `TailApplyClosure`; otherwise `ApplyClosure`, append, and fall into the ordinary
return.

- *Core change:* yes, one appended opcode. It touches the opcode table, the VM dispatch, the
  sandbox and template golden files, the mesh refusal, `program_export.cpp` and `held_closure.cpp`
  (the same checklist section 8.4 of the ABI note records for OAF-25), `opcode_tables_agree_test`
  and the vagent arity table. No VM semantics change and no existing row changes.
- *ABI:* the row belongs to `ext.tail-call` (same id) or to core; either way an older runtime
  refuses the unknown ordinal at `verify`, which is the existing behaviour for an appended row.
- *Cost per call:* the op count of a `$f` tail call goes from one to three or four (`ClosureResultKind`,
  a branch, the tail row, and on the other path an `ApplyClosure` plus append), and program size
  grows by the second path. A vlace callee is still non-tail, so a loop through a vlace closure still
  meets the depth setting; only VQL closures become flat.
- *Interop:* correct for both kinds with no VM semantic change.

**(c) Static knowledge of the callee's result kind from VQL's type info.** VQL has no closure type:
`TypeExpr` has basic, shape and union kinds only, and a `RuntimeClosureInvocation`'s callee is a
`ValueExpr` (`vql/ast.hpp:147-152`). Provenance can be tracked: a name bound by a lambda literal
in the same compile is a VQL frame, so a Stream. But that is the case `$self` and a named def
already cover; the case worth lowering is a continuation passed *in* as a formal (continuation
passing, `$k($v)`), whose kind is unknown by construction. Making it known needs a closure type in
the contract language (`$k: Closure<Stream>`), and a typed formal is a G3 exclusion that section 9.4
only partly lifts. Cost 0 at run time, coverage near 0 of what is wanted. **Refused as the answer;**
the provenance rule is kept as a cheap optimisation inside (b) (no test op when the callee is
provably a VQL lambda).

**(d) Wrap a Cell result as a one-item Stream.** Three places could do it, none sound:
(i) make vlace closures return `Stream`: every vlace consumer reads a Cell, and the design's
single-valued semantics would then be policed by cardinality checks at each read; a rewrite of
`vlace/lower_kernel.cpp` to remove a restriction VQL has. (ii) Wrap a vlace closure in a VQL adapter
lambda when it enters VQL: a closure handle reaches VQL through bindings, stores, arguments and
captures, so there is no single boundary to wrap at, and the adapter costs one extra frame per call
(depth 2 transiently, which is acceptable, but the wrap point does not exist). (iii) Adapt in the
callee: same as (a) with the logic in the wrong frame. **Refused.**

**(e) Leave it.** Cost: a continuation-passing loop through a closure formal grows a frame per call
and stops at `vortex.frame.max_depth`. This is the stated gap of section 8.3; it is real but only
for CPS style, and every `$self` and def loop is already flat. Kept as the fall-back if no approval
below is given.

### 9.3 G2 recommendation

**(a), with the explicit `expectedKinds` field and the new extension id.** Reasons: it is
monotone (no existing program changes), its core surface is two functions plus one field against
(b)'s dozen-file opcode checklist, it makes the *vlace* callee flat as well as the VQL one, and it
costs no op over the `$self` row. (b) is the fallback if the owner will not approve a change to
`ReturnFrame`; it needs no VM semantics but adds an opcode, and its fall-back path leaves a vlace
loop depth-bound. Do not delete the kind check without the expected-kind write: 9.1 shows that fails
silently.

The VQL side is small: in `compileClosureInvocation` extend the `tail` test
(`compile_call.cpp:387-390`) from "callee is the frame's own `$self`" to "any `Explicit` call, whatever
expression names the callee" once approval 1 lands, and add the extension requirement at
`compile_module.cpp:259-265` when such a row was emitted. Owner ruling
2026-12-17 (question 4): named and anonymous callees are covered in one go, so a callee that is not
a name (`($f)(...)`, `$m[0](...)`, a lambda literal applied in place) is lowered the same way: the
lowering needs only the closure handle, whatever expression produced it, and `CheckClosureCall`
still precedes the row.

### 9.4 G3: each excluded form, decided

The VM's own refusals (`vortex_tail_call.cpp:35-54`) are the specification of what a tail call may
not leave behind: an owned mutation group, an owned participating guard, a pending validation, an
owned active guard, an owned guard scope. The question for each form is whether the compiler can
make the frame owe none of them, or whether the obligation is the point of the form.

**Typed or destructuring formal: sound as a tail position when the def's whole graph is read-only;
not otherwise.** A typed formal compiles to a one-time match (a branch to the return op when the
actual does not match, `#FRAME_PARAM_FILTER`, `compile_call.cpp:1850-1858`) followed by
`PushGuard` (`#FRAME_PARAM_GUARD`), which stays on the guard stack for the frame's life
(`vql/compiler.cpp:134`). The match is the contract at entry; the guard is the contract *during the
body*: it checks every guarded write the body or its callees make to the formal's cells, and
validates participants at return (`vortex_frames.cpp:833-858`). A tail callee runs after the frame is
popped, so keeping the guard would be refused (`vortex_tail_call.cpp:43-48`) and dropping it would
silently stop checking the callee's writes: unsound if anything below can write. If nothing below can
(`FrameEligibility::readOnlyDefinitions`, `vql/frame_eligibility.hpp:36-39`, whose closure over callees
is at `frame_eligibility.cpp:1835-1845`), the guard has nothing to check, so:

- *Lowering:* for a def in `readOnlyDefinitions_` (`compiler.hpp:1074`), emit the entry match and the
  bindings as now and **omit the `PushGuard`**; set `frameTailEligible_` from the remaining
  conditions (`compile_call.cpp:1707-1715` loses its two formal tests for that def). The check on the
  *next* iteration's actuals is the callee's own entry match, so "typed formals checked before the
  jump" is exactly the prologue each iteration already runs; nothing is hoisted. A mismatching actual
  yields no result, as a non-tail call of the same def does (the filter branch), not a refusal.
- *Not a shim:* the elision changes no meaning, only drops a stack push that cannot be observed; a
  test pins a typed read-only def's results equal under both lowerings.
- *The mutating typed def stays non-tail*, with the reason in the source comment: the guard's
  coverage of the callee's writes is the feature.

**Declared return type: sound only when the tail callee's own check discharges it; otherwise not.**
`RequireContract` runs on the frame's result slot after the body (`compile_call.cpp:2164-2167`,
`emitRequiredContractMatch`, `vql/compile_contract.cpp:622-640`). A tail call forwards the callee's
result unchecked by this frame. But a result a frame *returns* normally was checked by that frame:
by induction on the tail chain, every value reaching the caller was produced by some frame's normal
return and checked against that frame's own return type. So the replaced frame's obligation is
discharged whenever the callee's declared return type is **structurally identical** to this frame's
(self-recursion, always; mutual recursion between defs that declare the same type; a `$self`
lambda has no return type to discharge).

- *Lowering:* in `compileCall`/`compileFrameDefinition`, compare the two `TypeExpr`s (the existing
  canonical text used for contract descriptors) and set the tail flag only on equality; a callee with
  no return type or a different one stays plain. `frameTailEligible_` becomes a per-call-site test
  rather than a per-frame flag for typed frames.
- *Restriction:* only for a type with no computed default. `emitRequiredContractMatch` passes
  default slots (`:623-630`). This note first assumed a default may be applied to the result, which
  a forward would skip. Open question 2 found that `RequireContract` never writes its subject
  (9.9), so a literal default is no obstacle and equality of types suffices; the compile-time test
  narrows to `!hasComputedDefault(type)`, kept only because the computed-default branch
  (`compile_contract.cpp:631-672`) compiles a graph match whose validator
  (`compileContractValidator`) was not audited for writes.
- *Refused alternative:* a subtype oracle ("callee's type is narrower"). There is none in the
  contract compiler and writing one is a language feature; equality covers the loops that exist.
- *Observable difference, stated:* a failing result is reported under the callee's frame name in
  the `RequireContract` message (`functionName`, `:626`), not the caller's. Same type, same verdict,
  different label; tests assert the verdict.

**`where`: sound; the exclusion was cautious, not necessary.** `where` is a filter before the
action (`compile_block.cpp:289-298`); on a pass the action is the last thing that runs, on a fail
the block ends with no result. That is the shape of an `if` with no `else`, which the lowering
already handles by abandoning the tail on the ended arm and joining the skip label after it
(`:255-262`). Lowering: drop `!block.where` from `tailBlock` (`compile_block.cpp:51-54`); the where
branch already calls `compileAction(..., tailBlock && !inLoop)` and then `appendOpcode(skip)`. The
`where` expression is evaluated before the jump, in this frame.

**`for`: not sound, ever, with this VM.** A `for` runs its action once per binding and appends each
to the frame's one result stream (`compile_block.cpp:298`, `inLoop`). A tail call replaces the frame
on the first iteration and forgets the rest; even for a binding that happens to yield one item the
frame cannot know. A `for` whose action is a call is the nested-loop shape that needs the frame
(the same reason an aggregation does). It stays `!inLoop`.

**Multi-item return: not sound.** `return a, f($n)` appends `a` to the frame's result stream, then
the callee's result; a tail forwards only the callee's result to the *caller's* slot, so `a` is
lost. Supporting it needs a "prefix results" form on the tail row, a core change with no user
asking for it (a continuation-passing loop returns one value). The last-item-only case is the same
shape; it stays plain.

**Effect clause: not a tail position, by construction.** `effect` opens a mutation group around its
paths and the group must commit (and its participating guards validate) *after* the call returns;
a call inside it is the owned-group refusal at `vortex_tail_call.cpp:35-36`, and the lowering
already passes no tail flag into an `EffectClause` (`compile_block.cpp:206-217`). A def with an
earlier effect statement and a later `return CALL` is not affected: the group is closed by then and
the frame owns none, so that return is already eligible. Recorded so nobody tries to "optimise" the
call inside the group.

**Stream-producing blocks and other operands:** unchanged from section 8.3 (aggregation, stream
operators, operand and argument positions): the frame is needed to consume the stream.

Summary:

| form                                      | tail position                  | lowering / reason                                       |
| ----------------------------------------- | ------------------------------ | ------------------------------------------------------- |
| typed/destructuring formal, read-only def | sound                          | entry match kept, `PushGuard` omitted                   |
| typed formal, def that can write          | not sound                      | the guard must cover the callee's writes                |
| return type equal to callee's, no defaults| sound                          | callee's own return check discharges it                 |
| any other return type                     | not sound                      | the forwarded result would go unchecked                 |
| `where` with a single `return CALL`       | sound                          | same as `if` without `else`                             |
| `for`                                     | not sound                      | one frame, many results                                 |
| multi-item return                         | not sound (no prefix row)      | earlier items would be lost                             |
| call inside an `effect` clause            | not sound                      | the group commits after the call                        |
| `$f(...)` through a named closure         | sound after approval 1         | section 9.2(a)                                          |

### 9.5 Recommendation and the numbered approvals

Lower everything in 9.4's "sound" rows now (no core change: it is VQL compiler work only), and take
G2 by option (a).

1. **Tail rows adapt the result kind to the replaced frame's (core, VM). Approved 2026-12-17.** `ActivationFrame` gains
   `expectedKinds`; `tailInvokeFramePrepared` accepts `(callee Cell, replaced Stream)` and sets it,
   forwarding a replaced frame's own `expectedKinds`; `ReturnFrame` writes each result by it
   (`vortex_tail_call.cpp:77-86`, `vortex_frames.cpp:911-927`). *Justification:* 9.1; it is the only
   way a CPS loop through a closure formal is flat, and it removes a refusal without changing any
   program that works. *Reverse pair* stays refused.
2. **A new required module extension `ext.tail-call.cell-result` (module ABI). Approved 2026-12-17.** Registered in the
   extension table beside `ext.tail-call`, enabled by `Runtime::enableExtension`, required by a
   module only when it holds a `$f` tail row. *Justification:* section 9.2(a), the ABI; without it a
   module relying on approval 1 links on an older runtime and fails at run time. No `kAbiVersion`
   bump (section 8.4 did not need one for `ext.tail-call`: no existing module changes id), no opcode,
   no ops-format bump.
3. **VQL emits `TailApplyClosure` for a closure callee, named or anonymous (VQL compiler, after 1
   and 2). Approved 2026-12-17; the owner widened it to anonymous callees the same day.**
   Compile-only; listed so it is approved with its dependency, not slipped in. Not a core change.
4. **Read-only typed defs omit the participating-guard push (VQL compiler). Approved 2026-12-17.** Compile-only, no
   VM change; listed because it drops a guard push and the owner should see that spelled out. The
   claim to be checked before it lands is open question 1.

**Ruling, 2026-12-17: the owner approved approvals 1 to 4 as written.** Approval 1 (the
`expectedKinds` VM core change) and approval 2 (the module ABI extension
`ext.tail-call.cell-result`) are approved as specified, the reverse pair staying refused. Approval 3
(VQL `TailApplyClosure` for a named closure callee) and approval 4 (read-only typed defs omit the
participating-guard push) are approved as specified. The approvals do not settle section 9.9: its
open questions are unanswered and stay open. Approval 4 still owes the check named in open question
1 before the elision lands, and the return-type row of 9.4 still rests on open question 2.

Approvals 1 and 2 are the only core and ABI changes. If 1 or 2 is refused, take (e) (leave the gap)
or (b) as a separate card with its own opcode approval; do not delete the kind check.

**Interplay with the limits note** (`design/projects/limits-as-settings.md`, branch `limits`): the
owner's ruling is that every limit becomes a setting. With these gaps closed, a tail loop is bounded
by no depth setting at all; what ends a divergent one is the cycle budget and, because each
iteration mints a cell per local (ABI note section 8.3), the backing-cell ceiling. Those two rows
become the only governors of divergence for a tail-written loop, so their defaults are what a user
meets first. This note adds no row and no default; it only makes those two the ones that matter.

### 9.6 Tests and acceptance

New cases extend `tests/xuzz/vql_tail_call_test.cpp` (VQL, compile-and-run) and
`tests/xuzz/vortex_tail_call_test.cpp` (VM, hand-built frames), each in the file that already holds
its neighbours.

| id        | test                                                                                                                                  |
| --------- | ------------------------------------------------------------------------------------------------------------------------------------- |
| VM        | a hand-built Stream frame tail-applies a Cell-result closure: the result reaches the caller **as a stream** (the case 9.1 loses), with `maxDepth` 1; the reverse pair is refused naming the direction; a chain of three tail rows (Stream, Cell, Cell) forwards `expectedKinds`; a `ChoicePoint` taken before the tail call restores the frame and its kinds |
| VM        | `ext.tail-call.cell-result` absent: `Unsupported` with `ExtensionDetail` at link for a module with a `$f` tail row; present: it runs; a `$self`-only module's id is unchanged |
| closure loop | `$loop($loop, $n)` through a closure **variable** (a formal, not `$self`) runs 10x `vortex.frame.max_depth` flat; the non-tail form of the same program still stops at the setting |
| mutual    | two lambdas passed to each other (`$even($odd, $n)`, `$odd($even, $n)`) run 100,000 deep flat                                              |
| typed     | `def pure total($n: Int, $a: Int): Int := if $n == 0 return $a else return total($n-1, $a+$n)` runs 10x the limit flat; a mismatching actual yields no result as before; a typed def that writes under a guard stays non-tail and stops at the depth; return types that differ stay plain |
| where     | `... where $n > 0 return f($n-1)` is flat and equals the non-tail result, and `for` with a call in the action is unchanged                  |
| equality  | every program above is compared to its non-tail lowering (as `TheTailAndTheTypedLoweringsAnswerAlike`, `vql_tail_call_test.cpp:144`), and the VQL, vlace and Prolog conformance suites run unchanged |
| interop   | a VQL lambda tail-calling a vlace closure through a bound `$f` gets the vlace value, and a vlace program calling a VQL closure behaves as before (refused in tail position, plain elsewhere) |
| ops       | op-count and `opcode_tables_agree_test` pins unchanged (no row added); sandbox goldens unchanged                                       |

Acceptance: the VM case that fails if the Cell branch does not write a stream passes; every
tail-versus-plain comparison is identical; no existing test changes except the one that pins
section 8.3's refusal (`ACallThroughAnotherClosureValueIsNotATailCall`, `:177`), which becomes the
positive case.

### 9.7 Staging and size

- **TAILGEN-a (no core change; can start now):** `where`, the read-only typed formal, the equal
  return type. About 120 lines of compiler (`compile_block.cpp`, `compile_call.cpp`), 200 of test.
  One day.
- **TAILGEN-b (needs approvals 1 and 2):** the VM change, the extension id, its docs in the ABI
  note and section 8.3 of this file, and the VQL emission for named and anonymous callees. About 100 lines of VM, 40 of runtime
  registration, 60 of compiler, 250 of test, plus the ABI note edit. Two days, and the VM piece
  wants a run of the full tail-call and frame suites (the 1,000,000-iteration test takes about 13
  seconds, ABI note section 8.3).
- **Order:** a before b; a changes only VQL output.
- **TAILGEN-a as built (2026-12-17).** `where` lowers as a tail block; a def in
  `readOnlyDefinitions_` skips `PushGuard` for typed, destructuring and typed-rest formals and its
  last call is a tail call; a frame with a return type is replaced only by a call of a def that
  declares the same `TypeExpr` object, which is self-recursion (`frameReturnType_`), and only when
  the type has no computed default. Deviation from 9.4: the design says "structurally identical"
  types, but the AST has no `TypeExpr` equality or canonical text to compare (`contract_cells`
  mints cells, not text), and writing one is a language feature; identity of the shared type
  object is sound and covers self-recursion, so mutual recursion between defs that spell the same
  type stays plain until an equality exists. Tests: `vql_tail_call_test.cpp`.

- **TAILGEN-b as built (2026-12-17).** Approvals 1 to 3. `ActivationFrame::expectedKinds` and
  `resultKind(index)` (`vortex_vm.hpp`); `invokeFramePrepared` takes the expected kinds as a trailing
  span and stores them; `tailInvokeFramePrepared` accepts `(callee Cell, replaced Stream)`, forwards
  a replaced frame's own kinds, and refuses the reverse pair naming the direction; `ReturnFrame`
  writes each result by `resultKind`. `kTailCallCellResultExtension` (`opcode_table.hpp`) is the new
  required id; the registry, `checkExtensions` and the `Unsupported`/`ExtensionDetail` refusal are
  the existing ones, so no runtime code changed and no `kAbiVersion`, opcode or format number moved.
  VQL (`compileClosureInvocation`) lowers any explicit closure call in tail position of an eligible
  frame without a return type as `TailApplyClosure`, whatever expression names the callee, and sets
  `cellResultTailEmitted_` when the callee is not the frame's own `$self`; `exportModule` then adds
  `ext.tail-call.cell-result` as required, so a `$self`-and-def module keeps its id. Tests:
  `TailCallCellResultTest.*` and `TailCallModuleTest.ARuntimeWithoutCellResultRefusesTheModuleByName`
  (`vortex_tail_call_test.cpp`), `VqlTailCallTest.ALoopThroughAClosureFormalRunsTenTimesTheDepthFlat`,
  `TheSameLoopWithoutTheTailPositionStopsAtTheSetting`, `TwoLambdasPassedToEachOtherRunFlat` (12,000
  deep, not 100,000: a VQL iteration costs about a quarter of a millisecond),
  `ATailApplyAndAPlainApplyAnswerAlike`, `AnAnonymousCalleeIsATailCallToo`,
  `AClosureCallInAFrameWithAReturnTypeStaysPlain` (`vql_tail_call_test.cpp`) and
  `VQLModuleTest.AClosureTailCallRequiresTheCellResultExtension`. The old
  `ACallThroughAnotherClosureValueIsNotATailCall` became the positive cases. VQLCALL extends the
  parser to accept parenthesized expression callees, indexed values, parenthesized path-selected
  callees, parenthesized lambda literals and chained applications, using the existing closure
  application AST and lowering. A postfix `(` after `)`, `]` or `}` starts a call unless followed
  by `/`, preserving macro-group and step-function readings. Parenthesizing a path-selected callee
  distinguishes its call from a step function; rootless-functor first arguments in chained or
  parenthesized calls use doubled parentheses or a `let` binding. The anonymous-callee tail-call
  test uses source syntax. Remaining TAILGEN cards: none. The vlace/VQL interop row of 9.6 is pinned at
  the VM (a hand-built Cell-result closure replacing a Stream frame); no host path hands a vlace
  closure to VQL source yet, so no VQL-source test applies one (open question 3).

### 9.8 Refused alternatives

- **Deleting the result-kind check** (9.1): loses results silently.
- **`ReturnFrame` guessing the kind from a registered stream** (9.2(a)): infers a contract from state.
- **Static closure typing in VQL** (9.2(c)): the case that matters is the unknown one.
- **Wrapping vlace closures as they enter VQL** (9.2(d)): no single boundary exists.
- **A subtype check for return types** (9.4): a language feature for a case equality covers.
- **A prefix-results tail row** (9.4): no user, and a core change.
- **A tail call inside a `for`, an `effect` clause or a mutating typed def** (9.4): the frame
  is owed a later act.

### 9.9 Open questions

1. **Is a guard in a read-only def unobservable?** The argument is that `PushGuard` constrains only
   writes. Verify before approval 4 that nothing else reads the guard stack (diagnostics, the
   `CheckGuards` opcode, `ownedParticipatingGuards` counts) in a frame that owns no mutation group.

   **Ruling, 2026-12-17.** The owner asked to investigate whether dropping the guard is noticeable.
   Finding: it is not noticeable in any result, refusal, effect, ordering or contract outcome, and
   it is noticeable in exactly one way, which is a refusal that goes away.

   - *Readers of the guard stack.* Every reader in `vortex_vm.cpp` is about a write, a finish or a
     frame boundary: guarded source mutation needs a mutation group (`:2283-2290`, `:2387-2395`),
     `PushGuard` counts against the budget (`:2574-2580`), a cursor may not finish or halt with an
     active guard (`:4631-4670`, `:4804-4810`), and `ReturnFrame` validates participants
     (`vortex_frames.cpp:833-858`). A participant is a cell written while the guard was live; a
     read-only def's graph writes none (`frame_eligibility.cpp:1805-1845`: any closure
     invocation, lens, foreign callee, effect clause or functor path clears the candidate). No
     diagnostic or `CheckGuards` reads a guard's presence otherwise.
   - *A real hole found and closed: projections write.* The scanner's read-only flag did not
     clear on a shape projection (`$owner{*, +d.keep: ./d.bad}`, `$t{ *, +d.score: "bad" }`), which
     links its rules' targets into the projected cell. Dropping the guard in such a def turned a
     contract failure (`VQLProjectionFramesTest.TypedStructuralGuardFiltersMismatches...`,
     `VQLTypedVariadicFrameTest.EveryRestGroupKeepsItsMutationGuard...`) into a silent write, so
     the first cut of the elision was observable and wrong. `projectionShape` in
     `frame_eligibility.cpp` now clears the flag; those tests pass unchanged and pin it. The flag's
     other consumer, the computed-target check (`compile_projection.cpp:118`), only gets stricter.
   - *The one observable difference: the guard budget.* Each guard counts against
     `GuardLimits::maxGuards` (128, `vortex_vm.hpp:237`). A typed non-tail recursion deeper than
     128 was refused as "guard count budget limit exceeded" even when the depth setting allowed it;
     a read-only def now pushes none and runs to the depth. That is a removed refusal, a ceiling
     that bought nothing for a def that cannot write, and the same shape the owner ruled against
     before (no ceilings users work around). It is recorded here so nobody finds it by accident.
   - *Cost.* One `PushGuard` per typed formal and its prepared validator cells per call are not
     paid; the entry match stays.
   - *Tests* (`tests/xuzz/vql_tail_call_test.cpp`): `AReadOnlyTypedDefRunsFlatAndPushesNoGuard`
     (no `PushGuard` op, `TailInvokeFrame` present, 500 iterations at depth 16),
     `ATypedAndAnUntypedLoweringAnswerAlike` (results equal),
     `ATypedTailLoopStillRefusesAMismatchingActual` (a mismatch yields no result, tail and plain),
     `ATypedDefThatWritesKeepsItsGuardAndItsPlainCalls` (a writing def keeps its guard and its
     plain calls), and `AReadOnlyTypedDefCostsNoGuardBudget` (the removed refusal, against a def
     that may write and keeps it).

   **Ruling, 2026-12-17 (guard budget).** The owner accepted that a read-only typed def no longer
   counts against the 128-guard budget (`GuardLimits::maxGuards`): frame depth
   (`vortex.frame.max_depth`) is now its only depth bound. TAILGEN-a's report flagged this as a
   removed refusal. Pinned by `AReadOnlyTypedDefCostsNoGuardBudget` (a read-only typed non-tail
   recursion 200 deep runs under a depth of 1000, where its guarded twin is still refused as a guard
   count) and `ATypedDefThatWritesKeepsItsGuardAndItsPlainCalls` (a typed def that writes keeps its
   `PushGuard`, its plain `InvokeFrame` and no tail row, so its guard budget is unchanged).
2. **Does `RequireContract` ever transform its subject?** 9.4 assumes only default-bearing types do.
   If any type's check rewrites the result (normalisation, coercion), equality of types is not
   enough and the return-type row narrows to "a type with no fields to fill".

   **Ruling, 2026-12-17.** The owner was unsure and asked to check. Finding: no, it does not.
   `RequireContract` runs `VqlContractExecutor` in required mode: it matches inside an
   `ArenaSavepoint` and, because `required` is true, rolls it back whether or not the match
   succeeded; it returns an empty result or a `Postcondition` violation and writes no output slot
   (`vql/contract_executor.cpp:98-142`). The matcher itself (`vql/contracts.cpp`) contains no
   `link`, `writeValue`, `makeCell` or `expectWritten`; a default is returned to the caller as a
   cell in the captures, never linked into the subject. So the check is a pure predicate on its
   subject for literal defaults. What this changes in 9.4: the "no defaults" restriction of the
   return-type row was built on a transformation that does not exist; it narrows to "no computed
   default" (see the restriction bullet there), because the computed-default branch compiles a graph
   match (`compile_contract.cpp:631-672`) that this review read but did not audit end to end.
   Nothing else in 9.4 moves. TAILGEN-a builds the return-type row for self-recursion (see the
   built note in 9.7).
3. **The reverse pair.** A vlace frame that tail-applies a VQL closure is refused today, and vlace
   emits the row for every tail application. Is there a host path that hands VQL closures to vlace
   code? If so it is a bug independent of this card, and the fix is a run-time cardinality check
   (at most one cell) at the tail boundary, which would be a third approval.

   **Ruling, 2026-12-17.** There is no cross-language vlace/VQL support yet, so no host path hands a
   VQL closure to vlace code. The reverse pair stays refused, as 9.1 and approval 1 say; no
   cardinality check is added and no third approval is needed. If cross-language support is ever
   built, this question reopens with it.
4. **Named callees only?** 9.3 limits the first cut to a named or bare-variable callee. Should an
   indexed or parenthesised callee follow, or is the loss acceptable?

   **Ruling, 2026-12-17.** Named and anonymous callees are covered in one go; see 9.3 and approval
   3. Nothing is left to follow. The work belongs to the later card that emits `TailApplyClosure`
   (TAILGEN-b), not to TAILGEN-a.
5. **Where does the cell ceiling bite?** A flat CPS loop mints cells per iteration; on a bare VM
   `maxBackingCells` is a lifetime total (ABI note section 8.3), so a loop of N iterations over L
   locals stops near 1,048,576 / L. Should the limits note give a bare VM a per-call ceiling like
   the module runtime's, so a tail loop's bound is a named row rather than a lifetime accident?

   **Ruling, 2026-12-17.** There is no separate limit. A single callee may use the whole existing
   max-backing-cells budget if it wants; the module runtime's per-call ceiling and the bare VM's
   lifetime total stay as they are. The per-call ceiling for a bare VM that this question floated is
   dropped, and the interplay paragraph of 9.5 adds no row and no default, as it already said.
