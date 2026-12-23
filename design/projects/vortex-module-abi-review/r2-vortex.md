# Round 2 critique: Vortex & Spool-Mesh Expert (vortex-module-abi.md)

Paths below are relative to the repo root.

Tally: 0 BLOCKING, 5 MAJOR, 5 MINOR.

Abbreviations: `X/` is `apps/common/xanadu/`, `V/` is `apps/common/xanadu/vortex/`, and `Z/` is
`apps/common/xanadu/zigzag/`. Design-document line numbers refer to revision 2 of
`design/vortex-module-abi.md` (2260 lines) in the current tree. No build or test was run; every
claim below was read from source.

Round 1 asked for a mechanism for each runtime rule. Revision 2 supplies most of them, and the
choice-point scope in §7.5 is the right one: it reuses `ChoicePoint`, which already snapshots the VM
tables. The five new MAJOR findings are all places where that scope mechanism meets a runtime fact
the document does not yet state: the cut barrier, cells minted outside a scope, the host entry path,
the arena's absolute ceilings, and per-call garbage. None needs a redesign.

## Status of previous BLOCKING/MAJOR findings

- R1.1 (streams and scopes assume independent lifetimes): RESOLVED. §7.5 states one LIFO stack,
  `NotInnermost` before the VM is touched, the false-`End` hazard, and the one-context-per-stream
  price. The cited facts hold (`Z/arena_manifold.hpp:1033-1046`; `V/vortex_vm.cpp:2153-2161`;
  `:4715`, `:4806`). Two residual interactions with the stack are new findings 1 and 2 below.
- R1.2 (scope restores the arena only): RESOLVED. A scope is a `pushChoicePoint` with a sentinel.
  `backtrack` restores the arena mark and the VM tables together (`V/vortex_vm.cpp:2162-2180`), and
  `pruneResumeState` handles the resume tables that `ChoicePoint` deliberately omits
  (`V/vortex_vm.hpp:949-956`). No VM change is needed, which the document now says.
- R1.3 (typed faults cannot be derived from `ExecutionResult`): PARTLY. P13 types the sites the ABI
  dispatches on and makes the goal drivers return a typed outcome. But the `NoSolution` site it
  names is `Fail` with no choice point, and a scope pushes a sentinel choice point, so that site
  cannot fire for a scoped call. See new finding 3.
- R1.4 (one `work` unit does not match two counters): PARTLY. Fuel and cycles are now separate, the
  child fuel sub-ceiling follows `held_closure`, and `ActorGrant` is mapped field by field (each
  checked at `V/mesh_actor.cpp:200-204`). The cell and scratch ceilings are not covered: the arena
  has no scratch-limit reader and the claim "No arena change is needed" is wrong for them. See new
  finding 4.
- R1.5 (`ReentrancyDenied` not enforced by the VM): RESOLVED. P14 refuses at ABI entries and at
  `VortexStdLib::call`, and leaves the VM's own nested runs alone (`V/vortex_vm.cpp:5666-5667`
  carries the `RoomRestore` that makes them legal). My round-1 sub-ask to ban nested runs outright
  was wrong, and I withdraw it.
- R1.6 (inline-template denylist incomplete): RESOLVED. §9.2 derives legality from `OpcodeInfo`
  (`meshRunnable`, `family`, `stream`, `readsHostState`, `impure`, `sourceMutatingFrom`,
  `controlTarget` all exist, `V/opcode_table.hpp:245-301`) plus the explicit exclusion list. The
  four test cases are in OAF-12.
- R1.7 (no op enumeration or per-context registration): RESOLVED. `d.module.ops` mirrors
  `d.image-ops`, `verify` refuses an unenumerated control target and an in-range data constant, and
  §7.10 prices `registerProgramOps` per context.
- R1.8 (one relocation primitive hides three conventions): RESOLVED. §6.9 derives the vouch list
  from the module's own reference cells, states that a module closure is never a published value,
  and gives P7 its fallback.
- R1.9 (exact closure contradicts mesh artifact v1): RESOLVED. §6.10 keeps v1 flat and moves the
  closure pin into `programRef`; a closure artifact is `U-Q3`.
- R1.10 (`GrantRecord` has no mapping to `ActorGrant`): RESOLVED. §10 reuses `ActorGrant`, gives the
  field mapping, keeps wall-clock `expiresAt`, and says failure crosses the wire as text only.
- R1.11 (checkpoint/resume does not pin generation): RESOLVED. §10 pins by `programRef`,
  `MissingModule` on resume, and quiescence means no open scope or stream
  (`V/mesh_actor.cpp:898-922`).
- R1.12 (`copyFor` unspecified across contexts): RESOLVED. The table uses `holdsOwn` and the
  same-`ContextBase` rule. One ambiguity remains as MINOR 6.
- R1.13 (side effects under backtracking): RESOLVED. `LogicalUpdate`, `Transactional` and effect
  staging are reserved with named refusals (§9.4, §17), and the rationale cites the trail
  (`Z/arena_manifold.cpp:2212-2216`).

Premises I could not support: none of my refused sub-asks are re-raised. The disposition's claim
that `ChoicePoint` already covers the VM tables is correct, and the 31-name `d.module.*` count in
P12 is correct (21 names in §6.2 and §6.7, 10 more in §9.1).

## BLOCKING

None.

## MAJOR

### 1. (§11.4 line 1589, §7.5 line 881) Vicon `until` cuts through ABI scopes

Full title: Vicon `until` emits a barrier-0 `Cut`, which discards the ABI scope's sentinel and every
outer stream's choice points.

**Problem:** §7.5 makes each `CallScope` and `StreamHandle` a choice point on the VM's one choice
stack and records its `choiceDepth()`. §11.4 then says "`until` emits an explicit zero barrier after
OAF-3". A `Cut` with barrier 0 pops every choice point on the stack and discards each one's mark,
whoever owns it. Run under an ABI call, the cut removes the call's own sentinel and the choice
points of every open stream beneath it. The VM does not refuse this. Afterwards the Context's LIFO
records name depths and marks that no longer exist: the scope's failure path has no sentinel to land
on, a later `close(Abandon)` of an outer stream calls `backtrack` against a stack that no longer has
its points, and its truncating release never happens, so the cells it would have undone stay. The
§7.5 invariant "scopes release in reverse order" is therefore not enforced by anything.

Today the same `Cut` is harmless only because the Vicon driver runs at depth 0.

**Evidence:**

- `X/vicon/compiler.cpp:767`: `mintOp(OpcodeKind::Cut, "VICON_UNTIL_CUT")` with no input, and
  `emitUntil` binds none, so the barrier defaults to 0.
- `V/vortex_vm.cpp:4637-4647`: `Cut` uses barrier 0 when `inputs.empty()`, then calls
  `cut(barrier)`.
- `V/vortex_vm.cpp:2197-2240`: `cut` pops `while (choiceStack_.size() > cutBarrier)` and calls
  `arena.discard(cp.mark)`. Its only refusals are an active mutation group and a `scoped` choice
  owned by another cursor. A goal-driver sentinel is neither (`V/vortex_stdlib.cpp:2461-2462`).
- The in-tree callers that are correct pass a relative barrier: `goalBoundedFirst` does
  `vm_.cut(base)` with `base = choiceDepth()` at entry (`V/vortex_stdlib.cpp:2507-2522`), and
  VAgent's `cut(depth, ...)` binds a depth operand (`X/vagent/compiler.cpp:1225-1229`, used at
  `:1338,1398,1533,1809`).
- Document: §9.2 line 1371 already says barrier 0 discards "every choice point on the VM stack";
  §11.4 line 1589 then instructs the opposite for Vicon.

**Fix:** Replace the §11.4 sentence with: "`until` captures `ChoiceDepth` at loop entry and passes
it as the `Cut` operand, as VAgent's `cut(depth, ...)` does." Add the same requirement to OAF-3's
scope: no frontend may emit a `Cut` whose barrier is a literal. Add a VM guard so a bad module
cannot break the stack: a numbered proposal (touches `V/vortex_vm.hpp` and `.cpp`; cannot live in
the caller because the barrier is read inside `step`; cost one `std::size_t` field and a `std::max`
in `cut`) adds a cut floor that the Context sets to the innermost scope's recorded depth, so
`cut(barrier)` clamps to `max(barrier, floor)`. Fallback if the owner declines the guard: `verify`
refuses any module whose `Cut` barrier operand is not the output of a `ChoiceDepth`. Add a
conformance row to §16.1: a Vicon `until` called inside a scope that sits above an open stream
leaves both choice points and both marks intact.

### 2. (§7.2 lines 736-750, §7.5 line 881) Context-level calls mint cells outside the LIFO rule

Full title: `instantiate`, `bind`, `makeScalar` and `createCallable` mint cells that a later stream
`close` truncates, and instance state is held by cell number without a witness.

**Problem:** Rule 1 of §7.5 names `pull`, `close`, `invoke`, `run`, `query` and scope end as the
operations that act on the innermost entry. It does not constrain `instantiate`, `bind`,
`makeScalar` or `adopt`. Each mints arena cells. While a stream is open, its mark is the innermost
outstanding mark, so cells minted by those calls sit above it. `close(Abandon)` calls `backtrack`,
which calls `release(mark)`, and release truncates every cell minted since the mark. Three results
follow, none specified:

1. A `CellHandle` returned by `makeScalar` while a stream was open goes `Stale` when the stream
   closes, although the caller made it independently of the stream.
1. An `InstanceHandle` created while a stream is open owns instance cells in the truncated region.
   §7.4 says module, set, symbol and instance handles are "runtime registry entries; not cells", so
   the registry holds cell numbers with no epoch witness. After the truncation those numbers are
   reissued to unrelated cells, and the instance silently aliases them. This is the aliasing hazard
   that §7.4 solves for `CellHandle` only.
1. An initializer run by `instantiate` inside an inner scope that later fails loses its state, and a
   dependency instantiated under a stream's mark is dropped with the stream.

The document already knows the hazard for publication ("Publication returns `InvalidState` while a
mark is outstanding", line 319, citing `release()` truncation) but applies it to nothing else.

**Evidence:** `Z/arena_manifold.hpp:1033-1040` ("Cells minted under the mark are *gone*, not
garbage"); `Z/arena_manifold.cpp:2802-2822` (`slots_.resize(m.cellCount)`, epoch advance);
`V/vortex_vm.cpp:2162` (`backtrack` calls `release(cp.mark)`); document lines 736 (`instantiate`),
741 (`bind`), 750 (`makeScalar`); line 841 (instances are registry entries, not cells).

**Fix:** Add to §7.5 a rule: `instantiate`, `bind`, `makeScalar`, `adopt` and
`ModuleBuilder::finish` return `InvalidState` unless the context's LIFO stack is empty, the same
condition as `useModuleSet` (§7.12) and as publication. Where a caller needs a scalar while a stream
is open, `makeScalar` takes a `CallScope&` and the handle is valid for that scope, as
`createCallable` already is. State that an instance records `(cell, epochOfCell)` for its root cells
and is `Stale` when `witnessHolds` fails. Add a §16.1 row: `instantiate` while a stream is open
returns `InvalidState`, and a `makeScalar` handle taken inside a scope is `Stale` after the scope
fails.

### 3. (§7.6, §7.7 line 1003) Host entry path and outcome classification unspecified

Full title: `invoke` has no entry mechanism for frame, fragment and generator callees, and a
sentinel scope makes the `NoSolution` site unreachable.

**Problem:** §7.6 says `invoke` "enter[s] the convention's isolation boundary; run[s] to return,
yield, cancellation, or failure". Three pieces are missing, and an implementer must invent them:

1. **Entry.** `FrameRoutine` and closure callees run only through `InvokeFrame`, `ApplyClosure` or
   `RunCall`, which are opcodes with operand cells bound at a call site. The VM has no host entry
   for them: `invokeFramePrepared` is private and takes an opcode and a cursor. §2.1 criticizes
   `VortexStdLib::call` for writing "into compiler-internal operand slots", and that approach is not
   available for frames. The document does not say that `invoke` mints a trampoline op chain
   (`InvokeFrame`, then a halt) per call, who owns those cells, or that they count against the
   budget.
1. **Yield.** A `Generator` has `entry` and `results` in its descriptor and nothing else. The
   in-tree mechanism needs two more facts: the halt op a producing activation parks on and the fail
   op that resumes it. `goalProduce` and `goalResume` take both as arguments, and Vicon produces by
   writing a produce-out cell and landing on `plumbing().haltOp`. The descriptor gives no way to say
   which cell is the item or which op is the yield point.
1. **Classification.** With a sentinel choice point under every call (§7.5), `Fail` never sees an
   empty stack. It backtracks onto the sentinel, which is a `Halt`, and `run` returns success. Item,
   `End`, final return and `NoSolution` are then told apart only by comparing the cursor's pc with
   the yield halt and the sentinel, as `goalProduce` does. P13's `NoSolution` ("`Fail` with no
   choice point") is typed at a site that scoped calls never reach, so a failing routine would
   surface as a success with no results.

**Evidence:** `V/vortex_vm.hpp:758-762` (`invokeFramePrepared` private);
`V/vortex_stdlib.cpp:822-850` (the operand-slot path §2.1 rejects); `V/vortex_stdlib.cpp:2476-2503`
(`goalProduce` and `goalResume` take `haltOp` and `failOp`; success means
`getCursorOpcode(cursor) == haltOp`); `X/vicon/compiler.cpp:180-191` (produce writes `produceOut`,
lands on `haltOp`); `V/vortex_vm.cpp:4605-4615` (`Fail` reports "no remaining choice points" only on
an empty stack); document lines 1003 and 1329.

**Fix:** Add a §7.6 subsection "Entry and classification":

1. State that `invoke` for a frame, closure or fragment callee builds a trampoline (one call op, one
   sentinel `Halt`) in the scope's own cell range, and that its cells are released with the scope.

1. Add a yield record to the `Generator` descriptor (a signature record gains `+d.module.yield`),
   checked by `verify`, and say that the Context's shared sentinel and fail ops are the
   context-level `goalSentinel_` and `goalFail_` (`V/vortex_stdlib.hpp:670-672`):

   ```cpp
   struct YieldPoint {
     DefinitionRef haltOp;
     DefinitionRef resumeOp;
     std::optional<DefinitionRef> outCell;
   };
   ```

1. Replace the P13 `NoSolution` wording with: "a scoped run that ends with the cursor on the scope's
   sentinel maps to `NoSolution` for `invoke` and to `End` for `pull`". The VM site stays only for
   unscoped callers.

### 4. (§7.8 lines 1072-1083) Cell and scratch sub-ceilings need arena accessors that do not exist

Full title: "No arena change is needed" is wrong for cell and scratch ceilings, `Usage` has no
scratch reader, and the root defaults for fuel, cells and scratch are not in the settings table.

**Problem:** §7.8 builds `BudgetLimit::cells` and `scratchBytes` on `setExecutionLimits`, says a
child "cannot exceed its parent", reports `Usage` "by differences of these counters", and concludes
"No arena change is needed". The fuel path holds (`workRemaining()` and `restoreWorkRemaining()`
exist). The other two do not:

- `scratchLimit_` is private with a setter and no reader, so a `BudgetScope` cannot save the
  parent's scratch ceiling to restore it. `setExecutionLimits` sets all three limits at once.
- There is no accessor for scratch bytes used, so `Usage::scratchBytes` cannot be computed.
- `allocationLimit_` is an absolute slot count compared with `slots_.size()`, not a remaining
  amount. "Inherit the caller's remaining cells" must be `allocationLimit() - cellCount()`, and a
  child ceiling must be `cellCount() + request`, as `MeshActorRuntime` does at spawn
  (`V/mesh_actor.cpp:196-204`). The document says neither.
- Root defaults. `nullopt` "inherits", and "the root account takes the runtime's defaults (§7.8
  settings below)". The settings table has no default for fuel, cells or scratch, only for
  `vortex.call.max_cycles` and the goal bound. A root context with nothing set has
  `workRemaining_ == nullopt` (unlimited) and `allocationLimit_ == ephemeralBit`.

**Evidence:** `Z/arena_manifold.hpp:708-735` (setter, `workRemaining()`, `restoreWorkRemaining()`);
`:741` (`allocationLimit()` reader); `:1414-1417` (`allocationLimit_{ephemeralBit}`, no
`scratchLimit()` reader anywhere in the header); `Z/arena_manifold.cpp:2052`
(`slots_.size() >= allocationLimit_`); `Z/arena_manifold.cpp:2036` (the scratch check);
`Z/arena_manifold.hpp:817` (`cellCount()`); `V/mesh_actor.cpp:196-204`.

**Fix:** Replace "No arena change is needed" with a proposal P19: add `scratchLimit()` and
`scratchBytes()` readers to `ArenaManifold` (touches `Z/arena_manifold.hpp`; cannot live in the
caller because the member is private; cost two inline accessors; fallback: the ABI reports
`scratchBytes` as unlimited and not metered, and §16.1's "each budget dimension exhausts
independently" drops that dimension). State the absolute-versus-remaining rule for cells in one
sentence. Add three settings rows with a priced default each: `vortex.abi.root_fuel`,
`vortex.abi.root_cells`, `vortex.abi.root_scratch_bytes` (or state that the root is unlimited and
bounded only by `max_cycles`, and say why that is acceptable for a long-lived host).

### 5. (§7.5 line 905, §7.8 line 1074) Successful calls leave their cursor and cells behind

Full title: Scope success `cut`s and keeps every cell, and nothing reclaims the per-call cursor, so
a long-lived context grows without bound against an absolute cell ceiling.

**Problem:** On success a scope "`cut`s to the scope's base", which discards the mark and keeps all
writes. Each call also needs a cursor, and `spawnCursor` allocates a cursor cell, a name cell and a
link onto `home +d.cursors`. Nothing the document specifies removes any of it. The consequences:

- A host that makes 10,000 successful `invoke` calls adds at least 20,000 cells. The §16.1 row
  "handle table size flat across 10,000 cycles" checks the handle table, not the arena.
- `BudgetLimit::cells` is measured against an absolute slot count (finding 4), so the cell budget of
  every later call shrinks by the garbage of the earlier ones. A ceiling that was fine at call 1
  refuses at call N for a reason the caller cannot see.
- Each spawn walks the whole cursor rank to find its tail (`rankTail` is `lastOf(rank(...))`), so
  spawn cost is linear in calls so far.
- `reclaim()` exists but is never called by the design, and any live `CellHandle` or open scope pins
  it (§7.4).

The mesh already hit the cursor accretion and prunes at spawn and resume; the ABI has no such point.

**Evidence:** `V/vortex_vm.cpp:666-680` (cursor and name cell, `rankTail` append);
`V/vortex_vm.cpp:687-700` (`pruneCursors`); `V/mesh_actor.cpp:211,343` (the only callers);
`Z/cell_views.hpp:258-262` (`rankTail` walks the rank); `Z/arena_manifold.hpp:1033-1046` (`discard`
keeps the writes); document lines 905, 881-884 and the §16.1 Handles row.

**Fix:** Add to §7.5: (a) a Context owns one reusable call cursor and resets its pc per call, so
`spawnCursor` runs once per context; (b) when the LIFO stack is empty and no `CellHandle` pins a
cell, the Context runs `compact()` and, past `vortex.abi.reclaim_cells` new cells since the last
run, `reclaim()` with the registry's `mayMove` participation (§7.4); (c) state that a call whose
descriptor declares no arena writes beyond its results may end its scope with `release` after
`Returned` values are copied out, which reclaims its cells at no cost. Add a §16.1 row: 10,000
successful calls leave `cellCount()` flat within the reclaim setting.

## MINOR

### 6. (§7.3 line 823) `copyFor` rule names one arena

"The arena holds its own copy" does not say which arena. Shadowing in the *target* context also
changes what an unshadowed base reference means there: the reference resolves to the target's
overlay. State that `NonPortable` applies when either the source or the target holds its own copy
(`holdsOwn`, `Z/arena_manifold.hpp:761`), and add the target-shadow case to the conformance row.

### 7. (§14 line 1898, §7.9) P14 cost line contradicts its mechanism

P14 says "One branch per ABI entry; none per step" but also that the depth is "set by an RAII scope
in `step`". A depth counter set and cleared in `step` costs two stores per step. Either state that
price, or set the flag in `run` and the host entries and leave `step` alone, as
`relationProviderActive_` is set by `ProviderScope` only around the provider call
(`V/vortex_vm.cpp:1496`).

### 8. (§7.7 lines 1041-1042) Cancellation "propagates to open streams" has no carrier

The document says cancellation "propagates to child calls and open streams". A stream has no stop
token of its own: tokens are per `pull` (`PullOptions`), and a nested `run` receives the default
token (`V/vortex_vm.cpp:5658-5659`, `stopToken` defaults to an empty token). Say that cancellation
is delivered by the token of the call or pull in progress, and that a stream with no pull running is
not cancelled until its next `pull` or `close`.

### 9. (§6.2 definition table) `DefinitionRef` lookup is a rank walk

`DefinitionRef` is "its zero-based rank position" on `+d.module.definition`. Resolving index N walks
N cells, once per call if resolved per call. Say that `Instantiate` resolves the whole table into
the registry once, so calls index a vector.

### 10. (§12.3 line 1739) The step price is stated, not measured

"About twelve" steps and the factor of 6 are estimates from the opcode listing, and the document
says so (`U-Q1`, §12.6 gate). I only record that my count of the template in §12.3 agrees with
twelve (two reads, two `IsAbsent`, `Or`, `Not`, `Assert`, two `ScalarKind`, a comparison and branch,
the add, the box). No action beyond the existing gate.

VERDICT: NOT CONVERGED
