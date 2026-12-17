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
