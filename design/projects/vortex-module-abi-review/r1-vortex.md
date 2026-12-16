# Round 1 critique: Vortex & Spool-Mesh Expert (vortex-module-abi.md)

Paths below are relative to the repo root.

Tally: 1 BLOCKING, 12 MAJOR, 5 MINOR.

Abbreviations: `X/` is `apps/common/xanadu/`, `V/` is `apps/common/xanadu/vortex/`, and `Z/` is
`apps/common/xanadu/zigzag/`. Design-document line numbers refer to `design/vortex-module-abi.md` in
the current tree.

Scope note. The design contains no numbered Proposal Register. The OAF cards in §14 play that role,
and none of OAF-11 through OAF-14 lists a change to `VortexVM`, `ArenaManifold`, `ExecutionResult`,
`promote()`, `MeshActorRuntime`, or the stdlib goal drivers. Several fixes below need exactly those
changes, so each such fix names the files and must be recorded as a numbered proposal (touches, why
it cannot live in the caller, cost, fallback).

## BLOCKING

### 1. (§7.7, line 876) Streams and scopes assume independent lifetimes

Full title: Streams and call scopes assume independent lifetimes, but the VM has one LIFO mark
stack, one shared choice stack, and single-owner stream state.

**Problem:** `Context` lets a caller hold several `StreamHandle`s and call
`close(scope, stream, mode)` or `pull(scope, stream, ...)` on any of them in any order. Each
`CallScope` "pins ... a mark/savepoint", and `close(Abandon)` "releases choice/mark/trail state".
The runtime beneath this cannot honor those promises when lifetimes are not nested:

1. Arena marks are strictly LIFO. `release()` and `discard()` are refused unless the mark is the
   innermost outstanding one. A refused release leaves the mark outstanding, and an outstanding mark
   forbids `compact()` and `reclaim()` for the rest of the context's life.
1. The VM keeps one `choiceStack_` for all cursors. `backtrack(cursor)` stops (returns `false`) at
   the first choice point owned by a different cursor. Pulling stream A after stream B has pushed
   its own choice points therefore reports A as exhausted. That is a false `End`, which is the
   exhaustion/failure conflation §7.7 says must not happen.
1. `stepImpl` refuses to run a second cursor while another stream cursor is active or while another
   cursor holds guards. An active `Yielded` stream plus a second `invoke` in the same context can
   hit these refusals.

The design states "exactly one consumer" per stream but never says how many live streams or scopes a
`Context` may hold, or that they must close in reverse order. §15.3 fixtures 6 and 7 (generator
abandoned after two items; generator kept alive across a publish) and the Vicon conformance text
("consuming two results ... close releases it") exercise precisely this.

**Evidence:**

- `Z/arena_manifold.hpp:1037-1040` (release "Refused unless @p m is the innermost outstanding
  mark"); `Z/arena_manifold.hpp:1156-1165` (`compact()` "Refused while a mark is outstanding");
  `Z/arena_manifold.hpp:1187-1190` (`reclaim()` same); `Z/arena_manifold.hpp:314-317` (refused
  release is only logged by `expectMarkOrder`).
- `V/vortex_vm.cpp:2153-2161` (`backtrack` returns false at a choice point owned by another cursor,
  "the caller's own points sit below it"); `V/vortex_vm.cpp:2162-2180` (restore of the VM tables
  from that choice point).
- `V/vortex_vm.cpp:4715` ("supports one active guarded cursor at a time") and `V/vortex_vm.cpp:4806`
  ("supports one active stream cursor at a time").
- The existing drivers already encode the nesting rule: `V/vortex_stdlib.cpp:2476-2503`
  (`goalProduce` and `goalResume` unwind "while choiceDepth() > base") and
  `V/logic_compile.hpp:343-346` (`SolutionDriver` "releases the outer arena mark").

**Fix:** Add a normative paragraph to §7.7 (and a matching sentence in §7.4):

> A `Context` holds its live `CallScope`s and `StreamHandle`s as one LIFO stack. `pull` and `close`
> on any stream other than the innermost live one return `FaultCode::InvalidState` (detail
> `NotInnermost`) before touching the VM. Ending a scope with a live inner stream closes the inner
> streams first, in reverse order, with `Abandon`; if any close is refused the scope end fails and
> the context becomes `Failed` for further calls. At most one stream cursor is running (not
> suspended at its halt barrier) per context.

Price the alternative for callers that need independently interleaved streams: one `Context` per
stream (a `WorkerContext` constructs an arena, core, VM and a full stdlib bootstrap; see
`V/worker_context.hpp:51-62` and `V/vortex_stdlib.cpp:46-50`). Offer the "per-cursor mark and choice
stacks" alternative only as a core proposal, with its cost (it rewrites `ChoicePoint`, `Mark`
ordering and `compact()` refusal). Add to §15.1 Streams: interleaved pulls from two streams in one
context, out-of-order close, and `compact()` after each close.

## MAJOR

### 2. (§7.4, §7.6, lines 759-767, 857-862) Scope "mark/savepoint" restores the arena only

**Problem:** The design makes `invoke` atomic by pinning "a mark/savepoint" and releasing it on
failure. `ArenaSavepoint`/`mark()` undoes arena cells and trailed writes only. The VM's own tables
(`cellReferences_`, `streams_`, `iterators_`, `activationFrames_`, `guardStacks_`, `cursorPC_`,
`opcodeMap_`, resume values) are not arena state. A failed step does not roll anything back by
itself. After a rollback, cell numbers are reused, so a stale VM entry aliases a later cell.

**Evidence:**

- `Z/arena_savepoint.hpp:11-33` (`ArenaSavepoint` wraps `arena.mark()`/`release`/`discard` only).
- `V/vortex_vm.cpp:4692` (`step()` on failure only calls `abortOwnedMutationGroups`).
- `V/vortex_vm.cpp:2162-2180` (the VM saves and restores those tables inside `ChoicePoint` because
  the arena mark does not cover them).
- `V/vortex_vm.cpp:538-556` (`pruneAssemblyState` erases an entry only when its *key* cell is gone;
  `cellReferences_` entries whose slot survives but whose *target* was released are left dangling);
  its comment at `:538-541` names the aliasing hazard.
- `V/vortex_stdlib.cpp:828-829` (a host call also mints a cursor cell with `spawnCursor`, which
  links onto `home +d.cursors`; `V/vortex_vm.hpp:563-568`).

**Fix:** State in §7.4 that a `CallScope` savepoint is `ArenaSavepoint` plus a VM table snapshot
(the same set `ChoicePoint` already captures), and that success `discard`s while failure,
cancellation and budget exhaustion `release` and then restore the tables. List the new
`VortexVM::savepoint()/rollback()` entry points as a numbered proposal (touches `vortex_vm.hpp`,
`vortex_vm.cpp`; cannot live in the caller because the tables are private; cost O(live table
entries) per scope; fallback: run every `invoke` under `pushChoicePoint` + `cut`, which already
snapshots them, at the price of a choice-stack slot). Add a conformance case: a failing call that
had written a `cellReferences_` entry for a surviving slot, followed by a successful call that
reuses the released cell numbers.

### 3. (§7.7, §7.8, lines 903-906, 960-972) Typed faults cannot be derived from `ExecutionResult`

**Problem:** §7.8 says existing `ExecutionResult::fault`, `ContractViolationKind`, `causedBy`, and
`failingClause` "map into this structure at the boundary" and that no consumer classifies by
message. The VM carries only two fault kinds. Everything else is message text. In particular the
three outcomes §7.7 requires to be distinct are not distinct in the VM:

- *No solution:* `Fail` with an empty choice stack is an untyped `success=false` with the text
  "Logic failure: no remaining choice points".
- *Cancellation:* `run()` on `stop_requested` returns an untyped failure "Cancelled by cut".
- *Exhaustion vs failure in the goal drivers:* `goalProduce`/`goalResume` treat any non-success or
  any PC other than the halt barrier as exhaustion, so a budget fault or malformed-op fault in a
  resumed generator becomes `End`.

Codes such as `WrongValueKind`, `ArityMismatch`, `PresenceMismatch` have no VM source.

**Evidence:** `V/vortex_core.hpp:260-265` (`FaultKind` has only `Budget` and `Contract`);
`V/vortex_core.hpp:283-291` (`fault` is optional; failure text is "for display only");
`V/vortex_vm.cpp:4605-4615` (`Fail`); `V/vortex_vm.cpp:5677-5683` (cancel);
`V/vortex_stdlib.cpp:2476-2503` (collapse to `nullopt`); `V/logic_compile.hpp:333-340` (the one
driver that does separate `BudgetSpent` from `Exhausted`, noting "the old drivers read both as 'no
more solutions' (spike R10)").

**Fix:** Replace the §7.8 sentence with a mapping table and a proposal. The proposal adds
`FaultKind::NoSolution`, `FaultKind::Cancelled`, and `FaultKind::Refused` (operand/shape refusal) to
`ExecutionResult`, sets them at the `Fail`, `run` stop-token, and operand-check sites, and makes
`goalResume`/`goalProduce` return a typed outcome (`Solution`/`Exhausted`/`Faulted`) like
`SolutionDriver::DriveOutcome`. Rule: a VM failure with `fault == nullopt` maps to
`FaultCode::InternalFault` with the text in `Fault::message` only, never to a more specific code.
Files touched: `vortex_core.hpp`, `vortex_vm.cpp`, `vortex_stdlib.cpp`; cost small and local;
fallback: the ABI reports `InternalFault` for every untyped VM failure and the stream `End` vs
`Failed` distinction is unavailable for Vicon generators.

### 4. (§7.9, line 1002) One `work` unit does not match the VM's two counters

Full title: One `work` counter and one `BudgetLedger` do not match the VM's two counters (also
OAF-11, lines 2005-2007).

**Problem:** The design says arena fuel, VM cycles and descriptor walking "all charge the same
account through one `BudgetLedger`", and defines a single `work` scalar. The runtime has two
independent counters with different lifetimes and units:

- the arena's `workRemaining_`, set once by `setExecutionLimits` and decremented by `consumeWork()`
  (throwing `BudgetExhausted`); it is never reset per run and failed work is not refunded; and
- `run(cursor, maxCycles)`, a per-call VM step count that nested runs meter separately
  (`cycleRoom_`/`cycleSurcharge_`).

One VM cycle can spend many fuel units, so `Usage::work` and `BudgetLimit::work` are ambiguous.
Existing callers also bypass any ledger with hard-coded caps: host calls run at `run(cursor, 100)`
and the goal drivers at the default 100000. Mesh sets fuel from `maxInstructions` but leaves VM
cycles to the adapter. No OAF card lists a change to arena or VM budgeting.

**Evidence:** `Z/arena_manifold.hpp:707-735` ("Limits remain active across choice-point rollback:
failed work costs fuel", `consumeWork`); `V/vortex_vm.hpp:618` and `V/vortex_vm.cpp:5658-5754`
(`run`, `cycleRoom_`, surcharge); `V/vortex_stdlib.cpp:829,847` (`run(cursor, 100)`);
`V/vortex_stdlib.cpp:2468,2489` (default cycles); `V/mesh_actor.cpp:200-204,330-334`
(`maxInstructions` becomes arena fuel for the actor's whole life); `V/mesh_actor.hpp:245-247`
("Limits on VM instructions/solutions must be applied by the configured program adapter");
`V/mesh_evaluator.cpp:888-889` (`maxCycles` feeds both fuel and VM cycles).

**Fix:** In §7.9 split the unit: `BudgetLimit::fuel` (arena work, the unit `consumeWork` counts) and
`BudgetLimit::cycles` (VM steps), both reported in `Usage`, or define `work` as fuel and derive
`run`'s `maxCycles` from it with a stated ratio. State that spent fuel is not refunded by rollback
(already true) and that a child budget is a *sub-ceiling over the same arena counter*, so
`BudgetHandle` must save and restore `workRemaining_` around each child call (as `held_closure` does
with `WorkCharge::Uncharged`, `V/held_closure.cpp:82-87`). Replace the hard-coded `100` and `100000`
call sites with ledger-derived values in the migration plan. Record the proposal (touches
`arena_manifold.hpp`, `vortex_vm.hpp/.cpp`, `vortex_stdlib.cpp`, `mesh_actor.cpp`; cost: one
sub-ceiling stack in the arena; fallback: keep two native counters and expose both in `Usage`).

### 5. (§7.13, §8.2 item 9, lines 1123-1132, 1924) `ReentrancyDenied` is not enforced by the VM

**Problem:** The design promises that re-entering the currently executing context returns
`ReentrancyDenied`, "including ... a contract executor calling `VortexStdLib::call`", and that "no
service can re-enter the active context". Today the VM refuses re-entry only while a *relation
provider* runs. `VortexStdLib::call` refuses only while runtime guards or activation frames are
active, and `run()` is deliberately written to support nested runs. A VQL contract executor called
from a plain step with no guard or frame active can call `stdlib.call`, which spawns a cursor and
runs a nested `vm_.run` inside the executing step. The `Context` wrapper cannot prevent that,
because the service holds the stdlib, not the `Context`.

**Evidence:** `V/vortex_vm.hpp:1044` (`relationProviderActive_`, the only flag);
`V/vortex_vm.cpp:4661-4666` (`step` refuses only for that flag); `V/vortex_vm.cpp:1496`
(`ProviderScope`); `V/vortex_stdlib.cpp:613-618` (`call` refuses only guards/frames);
`V/vortex_vm.cpp:5666-5667` (nested `run` "meters its own steps").

**Fix:** Add an `executing_` depth flag to `VortexVM`, set by an RAII scope in `step` and `run`
(model it on `ProviderScope` and `ActiveCursorScope`, `V/vortex_vm.cpp:1496,4792`). `step`, `run`,
`VortexStdLib::call`, and every service entry refuse with a typed `FaultKind::Reentrancy` that the
ABI maps to `ReentrancyDenied`. Audit and list which existing nested `run` callers remain legal
(none should: `V/vortex_stdlib.cpp:829,847,2468-2544` are host entry points). Record as a proposal
(touches `vortex_vm.hpp/.cpp`, `vortex_stdlib.cpp`; cost one branch per step; fallback: document
that services must receive only `HostCallContext` and never a `VortexStdLib&`, enforced by review).

### 6. (§9.2, line 1343) Inline-template opcode ban is an incomplete denylist

**Problem:** An inline template is cloned into the caller's instruction chain, so it shares the
caller's cursor, `d.stack` return chain and choice stack. The ban list names `InvokeFrame`,
`ReturnFrame`, `Call`, closures, `RunCall`/`RunResume`, guards, mutation groups, "choice/resume/
suspend", and host-service opcodes. It omits `Return`, `Halt`, `Fail`, `Cut`, `ChoiceDepth`, and
`JumpIndirect`. An implementer following the list would accept a template that:

- `Return`s, popping the caller's `Call` frame and jumping to the wrong place;
- `Halt`s, terminating the caller's cursor;
- `Fail`s, backtracking into the caller's choice points; or
- `Cut`s, which with its default barrier 0 discards every choice point on the VM stack.

"static, bounded control flow with every target inside the template" does not catch these because
none of them carries a control-target operand (`Return`, `Halt`, `Fail`) or because `Cut`'s operand
is a barrier depth, not a target.

**Evidence:** `V/vortex_vm.cpp:4305-4320` (`Return` pops `cursor +d.stack`);
`V/vortex_vm.cpp:4752-4776` (`Halt`); `V/vortex_vm.cpp:4605-4615` (`Fail` backtracks);
`V/vortex_vm.cpp:4637-4647` and `:2197-2240` (`Cut` pops and `discard`s down to the barrier);
`V/opcode_table.hpp:937-948` (`Cut` accepts zero inputs); `V/opcode_table.hpp:1535-1545`
(`JumpIndirect` is `viaReference`).

**Fix:** Replace the denylist in §9.2 with a table-derived allowlist: an opcode is inline-safe iff
its `OpcodeInfo` has `family == Plain`, `!stream`, `!readsHostState`, no `sourceMutatingFrom`, and
either no `controlTarget` or a `Jump`/`Branch` whose target resolves inside the template, with an
explicit exclusion list
`{Call, Return, Halt, Fail, Cut, Choice, ScopedChoice, ChoiceDepth, JumpIndirect}` kept next to the
table so a new row must opt in. Say that a template ends by falling through to the next instruction
and has no terminator. Add the four cases above to the OAF-12 validation tests.

### 7. (§6.2, line 359) Module has no op enumeration or per-context registration

Full title: Module code has no op enumeration; per-context op registration is unspecified (also §7.2
lines 640-656, §7.11 line 1056).

**Problem:** `DefinitionRef` maps entries to cells, but the module record has no list of which cells
are instructions. The VM tracks instruction kind per context in `opcodeMap_`, which a fresh context
over a shared base does not have. The P15 write guard tests `opcodeMap_` membership, and
`getOpcodeKind` falls back to decoding any Int64 cell in the opcode range as an opcode, so a data
constant can be misread as an instruction unless the op list is registered. The existing mechanism
is the image record's `d.image-ops` rank plus `registerProgramImage`/`registerProgramOps`, called
from the worker bind hook at spawn and resume. The design mentions none of this. §7.11 also says
verified artifacts are shared across contexts, while `ModuleBuilder::finish(Runtime&, Context&)`
binds cells of one context's arena.

**Evidence:** `V/vortex_vm.hpp:523-529` (membership test), `:540-560` (registration passes and "a
scan of the band would claim dimConstant operand cells"); `V/vortex_vm.cpp:290-343`
(`registerProgramOps`/`registerProgramImage`); `V/vortex_vm.cpp:564-575` (`getOpcodeKind` fallback);
`V/mesh_actor.cpp:190-191,323-324` (fresh `WorkerContext` per actor).

**Fix:** Add a `d.module.ops` rank (reference cells, as `d.image-ops`) to the §6.2 projection and to
`ModuleId`'s code-closure digest. `Verify` checks that every enumerated cell decodes to a table row
and that no non-enumerated cell is reachable as a control target. `Instantiate` in a context calls
`registerProgramOps` over that rank; price it as O(ops) per context. State that module cells live in
a store/base reachable from every context (so `ModuleBuilder::finish` promotes into the runtime's
base, which makes OAF-14's promotion a prerequisite of multi-context sharing; until then a `Runtime`
is single-context). Add to OAF-11's required edge behavior: an unenumerated control target and an
in-range data constant are both refused.

### 8. (§6.7, line 497) "One relocation primitive" hides three reference conventions

Full title: "One relocation primitive" hides three incompatible reference conventions (also §8.2
item 10, lines 1252-1253).

**Problem:** The design routes `exportProgram`, `exportModuleToStore`, lineage seeding and mesh
loading through "one relocation/package primitive" and says "no private reference rewrite". It never
says how operand-slot reference cells (`OpHandle`) are identified as relocatable. Today three
channels disagree:

- `promote()` refuses an `OpHandle` that targets an ephemeral cell unless the caller vouches for it
  in `relocatedHandles` or it carries the `d.mesh.relocation` marker. Stdlib export vouches every
  arena handle (`referenceHandles(arena)`), the host vouches `collectProgramRelocations`, and
  lineage has its own list.
- The mesh value receiver treats an `OpHandle` *without* the marker as an operation reference into a
  published history and rebuilds it as `ForeignOpHandle`. A program's operand slots promoted through
  `publishValue` therefore arrive as foreign operation handles, not cell references.
- Mesh instruction artifacts use artifact-local ordinals (`VortexReference{cell}`), not `OpHandle`
  at all. `importModuleFromStore` has its own rewrite pass.

**Evidence:** `Z/arena_manifold.hpp:397-402` (`relocatedHandles`: "A reference cell made by a layer
that writes no marker (Vortex's makeReference) is otherwise refused");
`Z/arena_manifold.cpp:3178-3182, 3240-3247` (`relocates`, `UnvouchedReference`);
`V/vortex_stdlib.cpp:3565-3566,3587-3588`, `V/vortex_host.cpp:698-715`,
`X/vagent/lineage.cpp:123,236` (three vouching rules); `V/mesh_value.cpp:236-260` (publish vouches
all), `:515-536,559` (unmarked `OpHandle` becomes `ForeignOpHandle`); `V/mesh_evaluator.hpp:34-40`
(ordinal references); `V/vortex_stdlib.cpp:3600-3690` (`importModuleFromStore`);
`X/foreign_op_handle.hpp:24-30`.

**Fix:** Add a §6.7 paragraph that fixes one rule: the vouch list is derived from the module's
`DefinitionRef` table and `d.module.ops` rank (every reference cell whose target is in the module's
cell set), never from `referenceHandles(whole arena)`. State per channel which encoding applies:
store package = `promote` with that derived vouch list; mesh instruction artifact = ordinal
references (§6.8, see item 9); mesh published value = marker form only for result data, and a module
closure is never carried as a published value. Register the callers to convert (`vortex_stdlib.cpp`
export/import, `vortex_host.cpp` promote, `vagent/lineage.cpp`, `mesh_value.cpp`) as one proposal
with the fallback that each keeps its current rule and §8.2 item 10 is weakened to "one *typed*
vouch interface, three callers".

### 9. (§6.8, line 521) "Exact module closure" contradicts mesh artifact v1

Full title: "A mesh artifact carries the exact module closure" contradicts mesh artifact v1 (also
§13.4 lines 1961-1969, OAF-14 lines 2058-2072).

**Problem:** §6.8 requires the receiver to verify closure hashes, ABI, target, extensions and
service versions, install dependencies in topological order, bind granted services and run
initializers. §13.4 and OAF-14 also say mesh artifact `version:1` is unchanged unless "a separate
wire change is approved". Artifact v1 is a flat sealed graph: cells, instructions, entry, outputs,
wrapped as `{format, version:1, body, sha256}`. It has no manifest, dependency, service, capability,
or extension field, and it refuses frame and closure opcodes. A receiver cannot perform steps 1, 2,
4, 5 or 6 from v1 bytes.

**Evidence:** `V/mesh_evaluator.hpp:34-60` (`VortexProgram`); `V/mesh_evaluator.cpp:860-863`
(`version:1` envelope); `V/opcode_table.hpp:362-365` (`kMeshFrames`, `kMeshClosures`);
`V/mesh_evaluator.cpp:145-147,182-183` (only `meshRunnable` rows are admitted);
`X/identity/actor_wire.cpp:78` (`programRef` is an opaque string capped at 4096 bytes).

**Fix:** Choose one and say so in §6.8. Recommended for ABI 1.0: v1 stays a flat sealed graph;
inline templates and dependencies are flattened before sealing, the module-level checks (identity,
ABI, services) run on the sender and again at source-mesh/actor-lineage admission, and the root
`ModuleId` travels in `programRef` or job metadata. Steps 1-6 then apply only to the source-mesh and
actor-lineage paths. If instead a closure format is wanted, define a new artifact
(`xanadu-vortex-module-closure`, own version, size bounds, ABI/services fields), list it in OAF-14
as an approved wire change with its own proposal, and keep v1 decoders for the flat form.

### 10. (§10.1, line 1420) `GrantRecord` has no mapping to `ActorGrant`

Full title: Actor grants: a second grant model with no mapping to `ActorGrant` (also line 1428,
§6.8, §7.9).

**Problem:** `MeshActorRuntime` already admits an actor only against an `ActorGrant` returned by an
`Authorizer`: `programRef`, `baseRef`, `maxInstructions`, `maxCells`, `maxOutputBytes`,
`maxSolutions`, `maxMailboxBytes`, wall-clock `expiresAt`. §10.1 defines a different `GrantRecord`
(`subject ModuleId`, capability, scope, `BudgetLimit`, `expiresAtEpoch`) and never relates the two.
Unresolved points an implementer would have to guess:

- what `programRef` and `baseRef` become for a module-backed actor (Item 11 gives the recommended
  answer);
- `maxInstructions` is applied once at spawn as the actor's *lifetime* arena fuel and is never
  refilled per turn, while §7.9 budgets are per call; `maxLiveCells` is declared but no code reads
  it;
- `expiresAtEpoch` has three possible meanings: the mesh restart epoch (`epoch_`/`ActorPid.epoch`),
  the arena release epoch, or the wall-clock `expiresAt` the runtime really enforces at each pump;
- a failed turn stops the actor and the remote caller gets only the text "execution failed", so the
  design's `Fault`, `EffectOutcome` and "unknown outcome" cannot cross the wire;
- `maxOutputBytes` is capped at 32768 in both admission paths, so `Returned` values larger than that
  cannot ride `ActorDeliverValue`.

**Evidence:** `V/mesh_actor.hpp:60-74` (`ActorGrant`; `maxLiveCells` comment "Zero means
unbounded"); `V/mesh_actor.cpp:163-168,265-270` (admission checks, `maxOutputBytes > 32768`);
`V/mesh_actor.cpp:200-204,330-334` (limits applied once at spawn/resume); `V/mesh_actor.cpp:526,571`
(wall-clock `expiresAt`); `V/mesh_actor.cpp:622-624,664-685` (oversize result becomes
`ResourceLimit`; failure sets `actor->stopped`; reply text "execution failed"); `rg maxLiveCells`
finds only the declaration at `V/mesh_actor.hpp:68`.

**Fix:** Add a §10.1 subsection "Actor admission". State that `ActorGrant` stays the mesh-layer
admission record and that `GrantRecord`s are the *inner* module-level grants issued by the
authorizer, with `ActorGrant.programRef` carrying the root `ModuleId` hex and `ActorGrant`'s budget
fields mapped to `BudgetLimit` as: `maxInstructions` -> actor-lifetime `fuel`, per-turn ceiling set
by the executor adapter, `maxCells` -> cell allowance. Rename `expiresAtEpoch` to a typed
`std::optional<std::chrono::system_clock::time_point> expiresAt` to match the runtime, or define it
as an actor-incarnation epoch and say so. Add a typed failure field to `ActorDown`/`ActorDeliver*`
(wire change with its own version and proposal) or state that remote callers see only
`Failed`/unknown outcome in ABI 1.0 and that `EffectOutcome` is local-only. Say that results above
`maxOutputBytes` use `ActorDeliverWriteSet` with a published value, not `ActorDeliverValue`.

### 11. (§7.15, line 1180) Checkpoint/resume does not pin generation or state

Full title: Actor checkpoint/resume does not pin the module generation or instance state (also §6.5
lines 438-474, §11.3 lines 1616-1630).

**Problem:** §7.15 says old "actors ... keep their old generation" and §6.5 says an instance
allocates "private module cells and resource roots". The only portable actor state is the
message-boundary continuation: `programRef`, `baseRef`, the spawn request, and completed-request
records, plus the arena subgraph under one `stateRoot`. Resume re-admits under a fresh capability,
builds a *new* `WorkerContext` over the rebuilt manifold, and requires
`grant->programRef == continuation->programRef`. Nothing records which module generation or
dependency closure the actor ran. A resumed actor is a "new activation", which under §7.15 binds the
*newest* published generation, so the old-generation promise cannot hold across resume.
Instance-private module cells not reachable from `stateRoot` are silently lost.

**Evidence:** `V/mesh_actor.hpp:144-152` (`ActorContinuation` fields);
`V/mesh_actor.cpp:249,265-266,323-324` (resume checks and fresh context); `V/mesh_actor.cpp:898-922`
(`checkpointView` refuses non-quiescent actors, outstanding marks, and returns only arena and
`stateRoot`); design lines 1192 and 446-449.

**Fix:** In §6.5 and §7.15 state: (1) for a module-backed actor `programRef` is the hex root
`ModuleId`; since `ModuleId` commits to exact dependency `ModuleId`s (§6.1 item 2), this pins the
closure with no wire change; (2) resume looks the `ModuleId` up in the receiving runtime's published
set and returns `MissingModule` if absent, never "latest"; (3) instance state that must survive is
reachable from `stateRoot` or declared non-persistent, and only non-persistent parts re-run the
initializer; (4) `checkpointView` additionally requires the instance `Ready` with zero live
scopes/streams (marks are already required zero); (5) actor hot upgrade is restart under a new
`programRef` plus a state copy through a published value, consistent with §18 item 11, so remove
actors from the "Migration entry" sentence of §7.15. Add resume-after-publish and missing-module
cases to OAF-14 tests.

### 12. (§7.3, line 724) `copyFor` of cell values is unspecified across contexts

Full title: Cross-context `copyFor` of cell values is unspecified and unsafe for shadowed base cells
(also §7.11 lines 1058-1060).

**Problem:** `Value` includes `CellHandle`, `CellReference`, `StreamHandle`, `CallableHandle` and
`ViewHandle`, and `OwnedValue::copyFor(Context&)` is the only cross-context path ("handles do not
cross contexts"). The design never says what copying a `Cell` or `CellReference` means. Contexts
over one base share base `CellRef`s. A base cell that one context has *shadowed* keeps the base's
`CellRef` but has different content there. Copying that reference into another context yields the
unshadowed base cell, silently changing meaning. Ephemeral refs have no counterpart at all. Cross
store the base itself differs.

**Evidence:** `Z/arena_manifold.hpp:36-45` ("A shadow's identity is the base cell's ref");
`Z/manifold.hpp:201` (`isEphemeral`); `Z/arena_manifold.hpp:761` (`holdsOwn`, "what promote()
uses"); `V/worker_context.hpp:27-33,57-62` (several contexts over one read-only base);
`V/mesh_value.cpp:137-150` (existing refusal "cannot preserve persistent base-cell identity" across
stores).

**Fix:** Add a per-kind table to §7.3: scalar, text, bytes copy by value; `Cell` copies the scalar
value only (no links); `CellReference` to a cell for which `holdsOwn` is true or whose ref is
ephemeral returns `NonPortableValue`; a reference to an unshadowed base cell is allowed only when
both contexts report the same base identity (record it in the `Runtime`) and is otherwise refused as
at `mesh_value.cpp:137-150`; `StreamHandle`/`CallableHandle` return `WrongContext`; `ViewHandle`
copies only through its descriptor's portable dependency list. Add a conformance row: shadow a base
cell in context A, copy a reference to it into context B, expect refusal.

### 13. (§7.7, line 913) Side effects under backtracking are not addressed

Full title: Side effects under backtracking: assert/retract and effect transactions (also §9.4 lines
1375-1395, §10.1 lines 1444-1446, §11.5 lines 1665-1672).

**Problem:** Vlog's undo is the arena mark/release; `backtrack` releases the choice point's mark,
which un-does every trailed write made since, including clause-database writes. Prolog's
`assert`/`retract` must survive backtracking. §11.5 and §9.4 offer `LogicalUpdate`/`Transactional`
update views and `mutableDatabase` behind `store.write`, with no mechanism that survives the trail.
§10.1's "effect transaction owned by the activation" is not part of `ChoicePoint`, so backtracking
past a staged effect leaves the transaction state and the arena inconsistent. §7.7 only forbids
re-consuming a native *resource*; it says nothing about writes and effects.

**Evidence:** `Z/vlog.hpp:15-17` ("the arena's mark/release is the undo"); `V/vortex_vm.cpp:2165`
(`release(cp.mark)` on backtrack); `Z/arena_manifold.cpp:2215` (`setValueBits` calls `trail`);
`Z/arena_manifold.hpp:1033-1040` (`release` undoes writes); `V/vortex_vm.cpp:2162-2180` (the saved
set has no effect-transaction state). Vprolog has no assert/retract implementation to rely on
(`rg -i assert X/vprolog` is empty).

**Fix:** Add to §7.7: no effect admission and no clause-database mutation may occur while an
activation holds an uncommitted choice point *below* the write, unless the write is staged and
published only by `close(Commit)` or turn end. `Fail` past a staged request cancels it with
`EffectOutcome::StagedRolledBack`. In §9.4 and §11.5, mark `UpdateView::LogicalUpdate`,
`Transactional` and `mutableDatabase = true` as reserved: refused with `UnsupportedExtension` in ABI
1.0, with `Snapshot` the only supported view, until a non-trailed write channel (a store publication
outside the mark) is designed and costed. Add a conformance case: an effect staged, then `Fail` into
an earlier choice, expecting `StagedRolledBack` and no external call.

## MINOR

### 14. (§7.4, line 771) Epoch claims do not match `ArenaManifold`

"The epoch advances on arena compaction that can move storage" is wrong: `compact()` "moves runs,
never cells, so it changes no answer", and only truncating `release()`, `hydratePrefix()` and arena
assignment advance `releaseEpoch()`. `reclaim()` renumbers cells and gives each moved cell a later
per-cell epoch. Say that the handle registry records `epochOfCell` per handle and validates with
`witnessHolds`, and that the registry is a `namedBy` participant in `reclaim` or pins its cells (a
runtime object that names cells by integer makes `mayMove` refuse). Evidence:
`Z/arena_manifold.hpp:1047-1056,1073-1077,1124-1127,1180-1190`.

### 15. (§6.4, line 434) `GraphEntry` "for compatibility during migration" contradicts §2.4

§2.4 says no compatibility aliases or shims. Reword: `GraphEntry` is for executable programs and is
not a function; delete "for compatibility during migration".

### 16. (§6.7, §7.2) Unpriced promotion and value ceilings

`PromotionBudget::maxOps` defaults to 65536 ("reachable-cell bound") and `ValueLimits::operations`
to 65536; stdlib export hard-codes 100000/200000. A module closure larger than the default is
refused with no user-visible setting. Expose the bound as a `GlobalLimits`/`PublishOptions` field
and price it. Evidence: `Z/arena_manifold.hpp:386-387`; `V/mesh_value.hpp:25-28`;
`V/vortex_stdlib.cpp:3566,3588`.

### 17. (§13.1, line 1924) `VortexStdLib::call` returns `{}` on any failure

The existing host call returns an empty vector for an unresolved path, a spent budget and a failed
run alike (`V/vortex_stdlib.cpp:606-608,830-833`). The §13.1 row should say the replacement returns
`std::expected` and that callers of the old empty-vector contract are migrated, not shimmed.

### 18. (§12.1, ordinals 111-118) State the register representation of `Absent`

`ScalarKind` returns `Absent=4` from "a raw scalar register". The VM's absent answer is the empty
reference (`absentAnswer()`, a reference-kind slot), distinguishable from `Bool(false)` only by slot
kind (`IsAbsent`, `V/opcode_kind.hpp:375-382`). Say that `ScalarRead` with `MissingAsAbsent`
publishes an empty reference and that `ScalarKind` reads slot kind first, so a `false` Bool is never
`Absent`.

VERDICT: NOT CONVERGED
