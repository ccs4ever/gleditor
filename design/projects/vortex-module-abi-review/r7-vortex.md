# Round 7 critique: Vortex & Spool-Mesh Expert (vortex-module-abi.md)

Paths below are relative to the repo root.

Tally: 0 BLOCKING, 2 MAJOR, 5 MINOR.

Abbreviations: `X/` is `apps/common/xanadu/`, `V/` is `X/vortex/`, and `Z/` is `X/zigzag/`.
Design-document line numbers refer to revision 7 of `design/vortex-module-abi.md` (3,659 lines) in
the current tree. No build or test was run. Every claim below was read from source.

Focused round (brief-common.md): only BLOCKING and MAJOR findings, plus at most five MINOR bullets.
I do not re-raise a refused item. Finding 1 and finding 2 do not revive R1 to R7 of
`r6-disposition.md` §7. R7 (no rewrite of published ranges from `moved`) stands, and I rely on it
below.

Areas reviewed: the trail and shadow-list scan of `WritesPublishedCode` (§6.4 lines 509-531, PR-22),
its arming under ABI marks, its interaction with `discard` and `cut`, base-cell shadows and the
published ranges; the rollback of a hit at a `Commit` end (§7.5, §7.14 "Call ends"); the 18-table
`VORTEX_VM_CELL_TABLES` (PR-20) and `rekeyAfterReclaim`; closure-cap typing (PR-19); the Vicon
`YieldPoint` stubs (§11.4, §9.1); and `ActivationOpen` keyed to the image (§6.7).

## Status of previous BLOCKING/MAJOR findings

- R6.1 (write confinement holds for visible subjects only): PARTLY. Revision 7 takes my fix, and the
  mechanism is sound for an arena-built module. I re-derived it from `Z/arena_manifold.cpp`:
  `setOneSide` (`:1541-1545`), `setContent` (`:2194`), and `setValueBits` (`:2215`) are the only
  three writers of a slot, and each calls `trail` first. `trail` returns only when no mark is
  outstanding or the cell is at or above the innermost mark's floor (`:2473-2483`), and a published
  cell lies below every call's floor (publication is refused under an open scope, §7.5 rule 5). The
  two early returns inside `trail` (`:2486-2492`) skip a cell only when its runs already sit above
  the floor, which means an entry for it already exists since that mark. `discard` keeps the trail
  until the last mark leaves (`:2662-2676`), and every call and scope holds a mark
  (`V/vortex_vm.cpp:2124-2130`), so the scan is armed. Two specification defects remain, for a
  base-resident module and for the keyspace of the visited entries: finding 1.
- R6.2 (no image path for a base-resident module): RESOLVED. I accept the refusal of my fix (R1 of
  the disposition, P3). `importCells` as a template over `Manifold` or `ArenaManifold` needs `slot`,
  `dimensionsOf`, `handleTarget`, and `textOf`, and both classes have them
  (`Z/manifold.hpp:446,491,508,537`; `Z/arena_manifold.hpp:811,862,885,896`). The importer already
  mints every cell in one loop with no interleaved shadow (`V/vortex_stdlib.cpp:3693-3705`), so an
  arena-built module is one contiguous run.
- R6.3 (PR-19 cannot type the closure-cap stops): RESOLVED. The fix is implementable as worded.
  `ClosureDescriptorError` is `struct { std::string message; }` (`V/vortex_vm.hpp:179-181`), and
  `faultOf` already returns `std::optional<FaultKind>` (`V/vortex_core.hpp:277-282`). The function
  catch at `V/vortex_closures.cpp:868-870` is the one place that drops a rethrown fault (`:866`),
  and a fuel stop thrown from `consumeWork` at `:817` or `:846` reaches it. The caller at `:1261`
  reads `value.error().message` and can read a fault instead. The other consumer is
  `V/held_closure.cpp:949-951` (and `:865,905,921`), which keeps reading the message. Only the two
  lifetime caps (`:807-808` and `:837-840`) are typed, and the per-call caps stay untyped, as §7.8
  says (line 1825).
- R6 MINOR 4 (`createCallable` arms the counters): RESOLVED (line 1808). MINOR 5 (shared payload in
  the rekey): PARTLY. The rule is written (line 2268), and MINOR 5 below names a case it does not
  cover. MINOR 6 (only a `CellReference` is a root): RESOLVED (lines 2152-2158). MINOR 7 (a
  parameter pipeline is refused statically): RESOLVED (line 537). MINOR 8 (the trigger uses
  `identityFloor()`): RESOLVED (line 2232).

## Verified, no finding

These are the points of the brief where I checked the document against the code and found it sound.

- **Armed under ABI marks.** A call's sentinel and a scope's choice point each take
  `core_.arena().mark()` (`V/vortex_vm.cpp:2124-2130`), so `outstandingMarks_` is non-zero for the
  whole of any call and `trail` never returns on its first test.
- **`discard` and `cut`.** `Cut` and `discard` pop floors and keep every entry
  (`Z/arena_manifold.cpp:2662-2676`). Entries written under an inner choice mark that a program
  `Cut` discarded are still in `trail_` after the cut, and `Mark::trailSize` of the call's own mark
  is below them, so "entries since the call's mark" includes them. A `backtrack` truncates the trail
  and drops the shadows taken under the released mark (`Z/arena_manifold.hpp:218-221`), so a write
  undone by the program itself is correctly invisible to the scan. The scan runs before the cut and
  the last `discard` clears the trail, so no entry is lost between them.
- **Writers.** `shadow` is called from exactly three places: `applyLinkWrites`
  (`Z/arena_manifold.cpp:1646`), `setContent` (`:2190`), and `setValueBits` (`:2211`). A shadow is
  therefore a write, and "a base cell is shadowed above the mark, where `trail` records nothing"
  (`:2473-2483`) is accurate.
- **Rollback of a `Returned` end.** The loop `while (choiceDepth() > base && backtrack(cursor))`
  restores the arena and the 14 `ChoicePoint` tables (`V/vortex_vm.cpp:2137-2200`), and
  `pruneAssemblyState` then removes the keys of cells above the mark. That is the existing failure
  path, so a `Returned` call that is turned into a rollback needs no new VM code. The pool cursor
  idles through `setCursorOpcode(cursor, nullopt)`, which also clears resume state, guards, and
  frames for it (`V/vortex_vm.cpp:619-660`), so no resume token survives into a quiescence test.
- **Quiescent rekey and `weak_ptr`.** `snapshotBindings` refuses a live choice point, frame, guard,
  pending guard check, resume state, cursor, guard scope, mutation group, or stream cursor
  (`V/vortex_bindings.cpp:298-330`), which an empty stack with idle pool cursors satisfies. The two
  `weak_ptr` holders, `GroupOwnerMap` and `GroupIteratorState::owner/payload`
  (`V/vortex_vm.hpp:382-405`), are among the nine transient tables and are cleared, never copied. A
  cleared `groupIterators_` with a retained `groupIteratorSlots_` reads the same as today: with no
  active frame the owner's `weak_ptr` has expired, and the reader already refuses a missing or empty
  entry (`V/vortex_streams.cpp:575-576`). The count is right: 14 restored, plus `opcodeMap_`,
  `memoizedOps_`, `cursorPC_`, and the resume pair counted once, makes 18, split nine and nine.
- **Vicon stubs.** The `write` tee jumps to `plumbing().haltOp` (`X/vicon/compiler.cpp:800-823`),
  one `VICON_HALT` and one `resultCell` exist per program (`:889-902`), and a call's produce
  continuation lands on `produceCont`, which is `haltOp` at top level (`:828-870`). `Call` pushes
  its spin successor (`V/vortex_vm.cpp:4280-4325`), so the §9.1 walk that follows a `Call` to its
  continuation reaches `VICON_HALT` and no `Return` for a stub, and fails for a body entered
  directly. A `Nop` accepts any wings (`V/opcode_table.hpp:750-761`). The doc says the stub calls
  `procEntries_[name]`; the compiler's call sites use the `procTargets_` indirection Nop, which is
  spun to the same body (`X/vicon/compiler.cpp:936-937`), so either lands on the body (MINOR 5
  below).
- **`ActivationOpen`.** Keyed to the instance record, which holds one image, so two closure members
  with images have two keys. The interval, its end at `close`, and the `unload` condition agree
  across §6.7 (lines 707-712, 729-731), §7.6, and §16.1.

## BLOCKING

None.

## MAJOR

### 1. (§6.4 lines 520-530, PR-22, §7.10 line 2066) Ranges of a base-resident module

Full title: The scan tests entries in two keyspaces against ranges that, for a base-resident module,
exist only after a first `instantiate`, per context, and unpriced. A write to a base module cell
that was shadowed before the call is missed.

**Problem:** There are three defects in one mechanism, and each has a concrete trigger in ordinary
use.

1. **The visited names are not one keyspace.** PR-22 "visits the dense index of each trail entry
   since `Mark::trailSize` and the base ref of each shadow since `Mark::shadowCount`". A dense index
   is an arena slot number. A base ref is a base `CellRef`. Both are small integers, so the same
   number can mean a shadow slot in one list and a published base cell in the other. The document
   does not say which keyspace the ranges are in, and a shadow slot reaches the scan only as a dense
   index. This happens whenever the shadow was minted before the call's mark, because `trail` then
   records the write under the slot and `Mark::shadowCount` excludes the shadow. Publication does
   exactly that. `getOrCreateModule` links the new module cell onto the tail of `home +d.stdlib`
   (`V/vortex_core.cpp:205-214`), `applyLinkWrites` shadows each side of the link
   (`Z/arena_manifold.cpp:1646`), and when the base already holds modules the tail is a base module
   cell. So after the first `publish` over a base, the last base module's cell has a shadow slot
   below every later call's floor. A later call that writes that cell leaves one trail entry whose
   `dense` is the shadow slot. It is not in the shadows since the mark, and a test of the dense
   index against a base-ref range finds nothing. The write is missed. The reverse choice (testing
   dense numbers against base-ref ranges) gives false hits on unrelated cells. The arena already
   knows that a trail entry can name a shadow slot: `wroteOlderCellSince` tests for it
   (`Z/arena_manifold.cpp:2543-2556`, "A shadow slot sits above every mark taken before it, but it
   stands for a base cell that predates them all").
1. **A base-resident range exists only after the module's first `instantiate`** (lines 526-528, "a
   sorted vector from the closure walk at its first `instantiate`"). The invariant of §6.4 is that
   execution never writes a cell of `S`, and the document's own reason for a dynamic check is that a
   program reaches a cell through a computed reference. The `d.stdlib` rank hangs every module cell
   off `home` (`V/vortex_core.cpp:196-214`), so a `Link` read from one module's cell yields its
   neighbour's number (`V/vortex_vm.cpp:3716,3735,4172`). A module that the context never
   instantiated, and a dependency that holds only a "registry-only instance record" (line 717), has
   no range. A call that writes such a module's cell commits, and the document then relies on the id
   compare at export or `instantiate`, which the next `instantiate` of an image-class module alone
   runs (§6.9, M3 of r6-disposition). A shared-code module compares nothing.
1. **The cost contradicts §7.10 and is not priced.** Line 2066 says a published base-resident module
   "costs a context nothing but `registerProgramOps` over its op enumeration". The range is a full
   closure walk plus 4 bytes a cell, held per context (lines 526-528: "the context records"). The
   base is immutable and shared by every context of a `Runtime` (§7.10 first bullets), so a
   200,000-cell module costs each of N worker contexts a walk and 800 KB. The image gate (§7.10) and
   U-Q19 measure neither.

**Evidence:** `Z/arena_manifold.hpp:188-197` (`TrailEntry` is `{dense, saved}`, and `saved` is the
whole `CellSlot`); `Z/arena_manifold.cpp:2062-2065` (a minted cell's `birthOp` is `refOf(dense)`),
`:2432-2471` and `:2456` (a shadow keeps the base cell's `birthOp`, "the shadow's name is the base
cell's ref"), `:2473-2483` (`trail` records an entry only for a slot below the floor), `:1646`
(`applyLinkWrites` shadows every side of a link), `:2543-2556` (the existing shadow-slot test);
`V/vortex_core.cpp:196-214` (the `d.stdlib` rank and the publishing link on the tail);
`V/vortex_vm.cpp:3716,3735,4172` (`Link`, `Linked`, and `Find` return a neighbour's number);
document lines 520-530, 713-720, 2066, and PR-22 at line 3174.

**Fix:**

- Make PR-22's accessor yield a cell's name, not a slot number. For a trail entry that is
  `TrailEntry::saved.birthOp`, which is `refOf(dense)` for a cell the arena minted and the base ref
  for a shadow. For a shadow since the mark it is the base ref it already yields. Both lists then
  name cells in one keyspace, and a generation's range is `[lo, hi)` of `CellRef` values (an
  arena-built run is `[refOf(lo), refOf(hi))`). One sorted vector of runs serves arena-built and
  base-resident generations. Reword PR-22's row and §6.4 to say so.
- Build the base-resident ranges once per `Runtime` and share them (`shared_ptr<const>`), over every
  module on the base's `d.stdlib` rank, at the first scan that names a non-ephemeral cell. A context
  that writes no base cell never pays. They cannot go stale, because the base is read-only. A module
  the context never instantiated and a dependency record are then covered. Reword lines 526-528 and
  §7.10 line 2066 to name this walk, its 4 bytes a cell once per `Runtime`, and add it to the image
  gate.
- Add §16.1 rows: a context publishes a module over a base that holds modules, and a call then
  writes the base's tail module cell (the one `publish` shadowed): `Failed{WritesPublishedCode}`,
  rolled back; a call of module A writes a cell of a base module B that no context ever
  instantiated: the same; two contexts over one base build the ranges once.

### 2. (§6.4 line 520, §7.14 lines 2205-2209, §7.7) A hit at `close(Commit)` has no result channel

Full title: The scan runs at `close(Commit)`, but a hit "ends the call as
`Failed{Malformed, WritesPublishedCode}`", and `close` returns `Result<void>`. `Failed` is a `pull`
outcome. The document does not say what `close` returns, whether the entry is popped, or whether the
handle is spent.

**Problem:** A `Returned` end of `invoke`, `run`, or `query` has a `Failed` variant to carry the
fault. A `close(Commit)` does not. `close(StreamHandle, CloseMode)` returns `Result<void>` (line
1163), `StreamOutcome` is `variant<Item, End, Cancelled, Failed>` (line 1632), and only a `pull`
produces one. §7.5 rule 4 says `close` "pops the entry, and succeeds once; a second `close` is
`InvalidHandle`". It is also the commit path of the two most common stream uses the document names:
Vprolog's `solveOnce` is `query`, one `pull`, `close(Commit)` (line 1644), and a Vicon generator's
first `write` is kept by `close(Commit)` (§16.1). Three outcomes are possible for a hit and the text
picks none: the entry stays on the stack (a retry loops, and the scope cannot take a call until a
second `close`), the entry is popped and `close` returns the fault, or it is popped and `close`
succeeds with the write silently rolled back. An implementer must choose, and the choices differ in
whether a context is poisoned (§7.5 rule 3 poisons only when an unwinding step itself fails). The
unwinding is not a failure of that kind: it is the loop `backtrack` already runs for
`close(Abandon)`.

**Evidence:** Document lines 519-523, 1163, 1632, 1644, 2205-2209 ("a hit turns the end into a
rollback and the steps below do not run"), and the §16.1 "Scopes and streams" row (line 3394:
"`close` succeeds once and is `InvalidHandle` the second time"). The rollback itself is the existing
failure path: `V/vortex_vm.cpp:2137-2200` (`backtrack`) and `V/vortex_stdlib.cpp:2474`
(`while (vm_.choiceDepth() > base && vm_.backtrack(cursor))`).

**Fix:** In §7.7, after the `Commit` paragraph, add: "A `close(Commit)` that the write scan refuses
rolls the call back through the same `backtrack` as `close(Abandon)`, pops the entry, spends the
handle (a second `close` is `InvalidHandle`), leaves the context usable, and returns
`std::unexpected(Fault{Malformed, WritesPublishedCode})` with the op ordinal in `message`. The
scope's own `end` never scans, because it closes a stream with `Abandon`." Make §6.4 lines 519-523
say "`Returned` of `invoke`, `run`, or `query` ends as `Failed`; `close(Commit)` returns the fault".
Add a §16.1 row: a Vicon generator that writes a constant of its own module, then `close(Commit)`,
returns the fault, pops the entry, and the next call at the same depth reads the original code.

## MINOR

- **3. (§7.14 lines 2159-2165, PR-20 line 3172) The X-macro list misses sites.** PR-20 prices "four
  hand-kept lists" and names "both restore blocks (`V/vortex_vm.cpp:480-493,2262-2282`)". There is a
  third restore, in `backtrack` (`:2137-2200`, which §7.5 cites at `:2162-2180` and which is the
  rollback path used by every failed call), and the 14 tables are also listed by hand in
  `ChoiceSnapshotView` (`:52-70`) and its initializer in `enforceScopedChoiceBudget` (`:2031-2036`,
  positional, with three same-typed `unordered_set<CellRef>` members that a reordering would swap
  silently). List all of them in PR-20 or the macro will leave the hottest restore hand-written.
- **4. (§7.14 line 2268, PR-20) The shared-payload rule needs a pass-wide memo.** `StreamBegin`
  pushes the `shared_ptr` held in `streams_` into `SequenceIteratorState::chunks`, a
  `shared_ptr<const vector<CellRef>>` (`V/vortex_streams.cpp:373`; `streams_` shares at `:175`), and
  `CopyCellRefs` shares one `shared_ptr<IteratorState>` between two `iterators_` entries (`:195`).
  So one vector can be named by `streams_` and by an iterator, and a `const` payload cannot be
  rewritten in place. Say the memo from old pointer to new pointer spans all nine tables and
  preserves sharing, so `moved` is applied once to a payload and two iterator registers still share
  one position.
- **5. (§11.4 line 2783) The stub's callee.** The document says the stub `Call`s
  `procEntries_[name]`, the body. `emitCall` calls `procTargets_[name]`, the `VICON_PROC_ENTRY` Nop
  that is spun to the body (`X/vicon/compiler.cpp:936-937`). Either is correct; name the one the
  stub emitter uses so the digest, which hashes both cells, is stable.
- **6. (§6.7 line 713, §7.14 lines 2205-2209) Initializers are not named as a `Commit` end.** An
  `Initializer` is image code run by `instantiate`, and the image maps the source `home` to the
  context's `home`, from which `d.stdlib` leads to every published module. §7.14 lists only the
  return of an `invoke` and `close(Commit)` as scan points. State that each initializer runs as a
  call under §7.5 (a sentinel and its own mark) and that its `Returned` end is scanned, with a hit
  failing `instantiate` with `InitializationFailed` and the instance set unchanged.
- **7. (§7.6 lines 1566-1568) The `ActivationOpen` check names only `WingRoutine`.** §6.7 refuses
  `invoke` and `run` of any image-class export while an activation is open, and image code includes
  `GraphEntry`, `Initializer`, and `Fragment` (§6.4 table). Make the entry paragraph say "any
  image-class entry", so a `run` of a `GraphEntry` is checked before it runs.

VERDICT: NOT CONVERGED
