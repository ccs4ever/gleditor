# Round 4 critique: System Architect (vortex-module-abi.md)

Paths below are relative to the repo root. `doc:N` means `design/vortex-module-abi.md` (revision 4)
line N. `X/` is `apps/common/xanadu/`, `V/` is `X/vortex/`, `Z/` is `X/zigzag/`. Line numbers were
read from the current tree. No build was run. Focused round: BLOCKING and MAJOR findings, then at
most five MINOR bullets.

Tally: 0 BLOCKING, 3 MAJOR, 5 MINOR.

Areas covered, one line each:

- Reclaim and retention: the pool, floor, and table scrub are still wrong in three ways (MAJOR 1,
  MAJOR 2). The pool-floor retry is MINOR 1.
- Session retire-before-publish: the order is right in principle and is defeated by the roots the
  document itself defines (MAJOR 3).
- Per-call budgets: sound. I checked the arming against `Z/arena_manifold.hpp:707-742`,
  `Z/arena_manifold.cpp:2036-2056`, and `V/mesh_actor.cpp:196-204`. `restoreWorkRemaining` is a
  usable fuel setter, the cell ceiling is the absolute `cellCount() + n` the arena compares, the
  scratch limit is compared with `scratch_.size()`, and "owner's remainder" covers an actor grant.
  `Usage` is sampled before the unwind. The §16.1 Budgets row tests the lifetime-counter case. No
  finding.
- OAF-12b and the funding rule: the machinery is cleanly separated. One register and funding
  inconsistency remains (MINOR 2).
- PR-4 dependency direction: correct in the end state. Two transitional and one unjustified edge are
  MINOR 3.
- Growth: justified, with one caution (MINOR 5).

## Status of previous BLOCKING/MAJOR findings

- R3.1 (The reclaim floor ignores the pooled cursors it creates): PARTLY. The pool now exists at
  `createContext` and the doc adds a refusal retry (doc:1268-1287). But the pool cannot be below the
  installer generations as the doc says, because `WorkerContext` constructs the stdlib, and so runs
  `bootstrap()`, before any pool exists. So the pool is above `pinned` and the original refusal
  stands (MAJOR 1).
- R3.2 (The VQL session retention claim contradicts U-Q16): PARTLY. `replaceExistingPath` retires
  the old generation before linking the new one (doc:598-606, 2224-2231), and U-Q16 is narrowed. The
  collection that follows cannot free the old generation while a snapshot names it, which is the
  caller's own `base` handle in the natural call pattern (MAJOR 3).
- R3.3 (Root budgets are lifetime counters priced as per-call ceilings): RESOLVED. §7.8
  (doc:1607-1630) arms fuel, cells (`cellCount() + n`), and scratch per top-level call, restores the
  owner's limits at exit, and the table and §16.1 agree. PR-19 now covers the `BudgetExhausted`
  throw at `Z/arena_manifold.cpp:2052`.
- R3.4 (Inline-template machinery has no consumer under the default): RESOLVED. `InlineTemplate`,
  `Slot`, `expandTemplate`, the §9.2 predicate, and PR-16's opcode-table change are the conditional
  card OAF-12b (doc:2884-2906). OAF-12 states "It carries no template machinery" (doc:2871). Both
  enumerators are last in their enums (doc:1318, 1937). MINOR 2 lists the residue.

## BLOCKING

None.

## MAJOR

### 1. (§7.5, line 1268) The cursor pool sits above the installer generations and the floor

Full title: The cursor pool is said to lie below every generation, but `WorkerContext` bootstraps
the standard library in its constructor, so the pool is spawned above the installer generations and
above `pinned`, and `reclaim` refuses on `home` linking up into it.

**Problem:** §7.5 says `Runtime::createContext` "spawns one cursor per LIFO depth ... before any
mark, generation, or module import" and that "the pool lies below every mark and every generation"
(doc:1268-1273). The document also says the installer modules are ordinary generations on the
`d.stdlib` rank (doc:650-651), and that "the constructor is the one installer" (doc:2632, PR-11,
OAF-8's "idempotent bootstrap"). `WorkerContext` builds its members in the order arena, core, vm,
stdlib, and the `VortexStdLib` constructor calls `bootstrap()` at once. So by the time
`createContext` has a context to spawn into, the 18 installer modules already exist, and the pool
cursors are numbered above them. Nothing in the document changes that order. PR-11 lists
`V/worker_context.hpp` but only for the duplicate check. OAF-11 (order 4) lands the pool before
OAF-8 (order 10), so the installer order is the current one for the whole of OAF-11.

`pinned` is "one past the highest cell of the newest live published generation" (doc:1292-1293).
That is the last installer module, below the pool. `spawnCursor` links the first pool cursor from
`rankTail(home, d.cursors)`, which is `home`, a cell far below the floor. The arena refuses a
collection when any cell below its floor links into a cell at or above it. So `home` linking into
pool cursor 1 declines every collection with `LinkedFromOlderCell`. The doc's recovery
(doc:1284-1286) raises `pinned` past one named cell and retries once. With 128 chained pool cursors
that gives up one cursor per collection, and one collection runs per 16,384 new cells. The §16.1
"Cost of calls" row, "`reclaim` succeeds at least once" after 10,000 calls (doc:3011), then does not
hold. This is the unbounded retention R3.1 was raised against, still on the hot path.

**Evidence:** doc:650-651, 1268-1275, 1279-1287, 1292-1296, 2632, 2790-2798, 3011.
`V/worker_context.hpp:59-62` (`arena(baseManifold), core(...), vm(core), stdlib(core, vm)`, so the
stdlib constructor runs inside the member-initializer list). `V/vortex_stdlib.cpp:46-50` (the
constructor calls `bootstrap()`). `V/vortex_vm.cpp:666-680` (`spawnCursor` links onto
`rankTail(home, d.cursors)`). `Z/arena_manifold.cpp:2947-2967` (every cell below `floor` is checked,
and any link end in `[floor, count)` refuses).

**Fix:** Define the floor so it holds whatever order the pool is built in. Replace the `pinned`
sentence (doc:1292-1293) with: "`pinned` is the larger of one past the highest cell of the newest
live published generation and one past the highest pool cursor. The context records the pool's end
when it spawns the pool." That one rule costs no change to `WorkerContext`, and it also makes the
sentence "the pool lies below every generation" (doc:1272) unnecessary, so strike it. If the owner
prefers the pool first, say that PR-11 reorders `WorkerContext` so a hook runs between `vm` and
`stdlib`, and add that file's change to PR-11's description. Either way add the test to §16.1: a
context built through `WorkerContext`, publishing once and then making 10,000 calls, still shows a
successful `reclaim` and a flat `cellCount()`.

### 2. (§7.4 line 1137, §7.5 line 1298) Live roots above the floor break collection and scrub

Full title: Live roots above the floor are specified for neither closures nor the VM tables.
Callable roots are claimed runtime objects that `reclaim` refuses to move, and PR-20 erases VM table
entries for live roots before a collection that may then decline.

**Problem:** There are two defects in one protocol, both about live cells above the floor.

(a) §7.4 says every registry-held cell, including those of a `CallableHandle` ("a closure value root
or held-closure root", doc:1114), is "passed to `reclaim` as roots", and that a cell with a
runtime-object claim makes the collection "decline by name" (doc:1137-1142). A closure root is
exactly such a cell: `makeClaimedRoot` writes the claim dimension on it
(`V/vortex_closures.cpp:154-170`, used at `:849`), and the arena's `mayMove` callback refuses to
move a claimed cell. So while one `CallableHandle` sits above `pinned`, every collection declines.
The document's "never an error to the caller" is true and hides the cost: a host that holds a bound
callable and makes 10,000 calls never reclaims. `VQLEngine::reclaim` does not pass held closures as
plain roots. It reads each into a by-value image, removes it from the roots so its old cells are
garbage, collects, and assembles the closure again (`X/vql/reclaim.cpp:161-198, 262-268`). The
document says the context behaves "as `VQLEngine::reclaim` does" (doc:1140) and does not specify
that step. The same gap holds for a closure created by `createCallable` (doc:2090-2094).

(b) PR-20 says the context calls `forgetCellsFrom(floor)` "before each `reclaim`" and erases every
entry keyed at or above the floor, on the argument that "an entry above the floor belongs to a dead
call" (doc:1306-1308). That holds for the activation-keyed tables (`cellReferences_`, `streams_`,
`iterators_`, the group and slot sets, `activationFrames_`). It does not hold for `opcodeMap_` and
`memoizedOps_`. `opcodeMap_` records every loaded program op and is filled by `registerProgramOps`
(`V/vortex_vm.cpp:285-309`), which exists because small-int data cells are otherwise
indistinguishable from ops. The built-but-unpublished generation of §6.7's replace sequence
(doc:598-606) is a live root above the floor and has all of those entries. Scrubbing them and then
renumbering the cells leaves the moved ops unregistered. And because "a declined collection is
logged and is not an error" (doc:1295-1296), a collection that declines after the scrub (case (a),
or the `LinkedFromOlderCell` of MAJOR 1) leaves the live cells above the floor erased and not moved.
I could not verify from the code which later reads break first, so I classify by the stated
invariant: the document claims no live entry sits above the floor, and the replace sequence and
`CallableHandle` both contradict it.

**Evidence:** doc:1114, 1137-1142, 1295-1308, 2741 (PR-20 row, "`opcodeMap_` holds one entry per
loaded program op"). `V/vortex_closures.cpp:154-170, 849-850`. `X/vql/reclaim.cpp:161-198`
(held-closure capture, root removal, collection), `:240-243` (`mayMove`), `:262-268`
(`pruneAssemblyState` then `assembleClosures`). `V/vortex_vm.cpp:285-309, 531-556`.
`Z/arena_manifold.hpp:482-488` (`Reclaimed::moved`).

**Fix:** (a) Add one bullet to §7.5 that names the closure protocol: the context reads every
`CallableHandle` root whose closure sits above the floor with `captureClosures`, removes it from the
roots, runs the collection, and assembles it again with `assembleClosures`, then rewrites the handle
from the new cell. Say that assembly needs no outstanding mark (the stack is empty, so it is met).
State the fallback if the owner will not carry that code: a context with a live `CallableHandle`
above the floor does not collect, and the §16.1 "Cost of calls" row says so. (b) Split PR-20 into
two operations. `forgetCallStateFrom(dense)` erases the activation-keyed tables and runs at a
truncating end. After a successful `reclaim`, `remapCells(moved)` rewrites the keys of `opcodeMap_`
and `memoizedOps_` through `Reclaimed::moved` and drops the keys of cells that did not survive.
Nothing is erased before the collection, so a decline changes nothing, which is what §7.5 already
promises. Update PR-20's price line (a pass per collection, not per truncating end) and fallback.

### 3. (§6.7 line 598, §11.1 line 2224) Retire-first collection cannot free the old generation

Full title: The retire-before-publish collection cannot free the old generation. A replaced session
generation is still a root of the caller's snapshot, instance, and bound set when the collection
runs, and it is below any generation published after it, so the "flat across 1,000 replace cycles"
row passes only when the host first releases every handle that names it.

**Problem:** The revision's order is correct: build the new cells unreachable, unlink the old
generation, collect, and only then link the new one (doc:598-606). The collection step is defeated
by the roots the same document defines. §6.7 says the retired cell is collected "once no snapshot,
instance, `CallableHandle`, or open scope names it, because those registry entries are the roots the
context passes to `reclaim`" (doc:617-619). `publish` takes `std::optional<ModuleSetHandle> base`
(doc:959), and `ModuleSetHandle` is a copyable ticket with an explicit release (doc:894-901,
1023-1024). A REPL that resolves its entry symbols and calls `bind` or `instantiate` holds the
previous set `S1` and often an instance of the old generation. Both name the old generation when
`publish(S1, {A2}, {.replaceExistingPath = true})` runs, so the old generation is a root, is not
garbage, and survives the collection. After the call the host releases `S1`, and the old generation
is now garbage below `A2`, which is live. `pinned` sits above `A2`, so it is never collected (U-Q16,
doc:3242). Nothing in §6.7, §11.1, or the §16.1 Lifecycle row (doc:3017) states this precondition,
and §11.1 says without conditions that "the old generation therefore never sits below a live one and
is collected, so an arena that exports and replaces 1,000 times stays flat" (doc:2224-2231).

The claim has a second precondition that is also unstated: the old generation must be the newest
live one on the rank. If any other module was published after it (a library import between two
exports), the unlink leaves it below that module, and it is not collected. That loses one generation
per intervening publish, not one per export, so it is bounded, but §11.1 and §6.7 say "never".

**Evidence:** doc:598-606, 617-625, 894-901, 959, 1023-1024, 1137-1143, 2224-2231, 3017, 3242.
`Z/arena_manifold.cpp:2947-2967` (below-floor refusal). The roots rule is the document's own, so no
external contradiction is needed.

**Fix:** State the sequence and its preconditions in §6.7 and copy it to §11.1. (1) The caller
releases every handle that names the old generation (previous `ModuleSetHandle`, `InstanceHandle`
after `unload`, `CallableHandle`) before `publish`, and passes `std::nullopt` as `base`, which means
the current rank. (2) `publish` with `replaceExistingPath` returns, beside the new set, a flag
`oldGenerationCollected` (or a `Fault`-free `PublishResult` field) that is false when a root or a
newer generation kept it, so a host that expected flat memory sees why. (3) Qualify "never sits
below a live one" with "when the old generation is the newest on the rank". Change the §16.1
Lifecycle row to exercise the real pattern: `publish(S1, ...)` with `S1` held leaves the old
generation live and reports `oldGenerationCollected == false`; after the host releases `S1` and
republishes, 1,000 cycles stay flat. Specify the equal-id case in the same paragraph (MINOR 4).

## MINOR

1. **(§7.5, line 1284) The pool retry does not converge for named cursors.** The retry raises
   `pinned` to one past the cell the refusal names and retries once. The refusal names the target
   (the foreign cursor), but `spawnCursor` links the cursor to a following name cell
   (`V/vortex_vm.cpp:669-672`), and every foreign spawn in the tree is named (`:828,846,2463`,
   `V/vortex_host.cpp:159,317,513,643`). After the first raise the cursor links up into its name
   cell, which is again at or above the floor, so the second attempt refuses too. Say "repeat until
   no refusal or `pinned == cellCount()`", or follow `VQLEngine::reclaim` and set `pinned` to the
   current cell count at once (`X/vql/reclaim.cpp:251`).
1. **(§14 PR-16, §15 OAF-18 and OAF-12) The funding rule has two loose ends.** OAF-18's default
   scope is "only the `TargetValueEquals` rename" (doc:2986-2987), which edits
   `V/vortex_comparison.{hpp,cpp}`, and PR-16 lists those files and says it is "Not funded under the
   default outcome" (doc:2737). Under the default, 58 stays and nothing needs the rename, so drop it
   from the default scope or give it its own small register entry. Also, the OAF-12 row of the card
   table still says "Append-only opcode rows only if the gate passes" (doc:2794), though the rows
   are OAF-12b's; change it to "None".
1. **(§7.9, line 1713; PR-4) Dependency direction holds in the end state, with three loose edges.**
   (a) `V/vortex_host.hpp:32-34` and `V/mesh_evaluator.cpp:26-27` already include `vql/` and keep
   doing so until OAF-7 and OAF-6 (orders 9 and 8), after OAF-4 (order 5). The sentence "never from
   a `V/` runtime file" (doc:1709-1710) describes the end state; say so, and have OAF-10's include
   check run after those two cards. (b) `X/vagent/lineage.cpp:257` is listed as an install site, but
   `MatchContract` and `RequireContract` are emitted only by `X/vql/compile_contract.cpp`, and the
   only VQL header VAgent includes is the parser (`X/vagent/cell_path.cpp:6-7`). Either show that an
   agent lineage VM runs VQL contract opcodes or drop the site, because it adds a VAgent-to-VQL
   execution include. (c) PR-4's file list names `V/mesh_actor.cpp:190,323`; the second call site is
   the resume path, so the card should test a resumed actor.
1. **(§6.7, line 598) The equal-id case of `replaceExistingPath` is unspecified.** An unchanged
   session export computes the same `ModuleId`, so `finish` returns the existing handle
   (doc:592-593). Then "retire the old one, collect, link the new one" retires and relinks the same
   cell. Say that an equal id is a no-op that returns the current set.
1. **(whole document) Growth is justified, with one caution.** The document is 3,279 lines against
   3,013 in revision 3, up 266 lines (8.8 percent), for 21 accepted MAJOR items. Most of the growth
   is in §7.5 to §7.8 and the conformance rows, each tied to a card and a citation. The caution is
   the conditional card. Its design (§9.2, §12, the `expandTemplate` listing, PR-16, the OAF-12b
   card, a §16.1 row) is about 330 lines for a card that does not land under the default, and the
   7.5, 10.0, and 11.5 multiples appear in five places (§12, §12.6, PR-16, U-Q1, and the step counts
   in §1). Keep one copy, in §12.6, and let the others point to it, so a recount cannot leave them
   inconsistent. The retention subsystem (pool, floor, retry, scrub, replace order) is now the most
   intricate part of the design and carries all three MAJOR findings; if the owner wants a smaller
   surface, U-Q16's "promote and recycle" is the simpler default for the REPL until the retention
   rules above are tested.

VERDICT: NOT CONVERGED
