# OAF-30 spike: why `ArenaManifold::promote` grows faster than its closure

Status: spike done; the fix landed as OAF-30 (commit `ed2fb508`, see "Result of the fix" at the
end). Date: 2026-12-14. Branch: `cardOAF30spike`; the instrumented build behind the measurements is
commit `2646ed35` on branch `cardOAF30spike-probe` (not merged).

## Finding

The cost is not in `promote`. It is in two walks of the operation chain that the `Store` runs for
every operation it appends, both from the new operation's parent back toward the root. On a chain of
`D` operations each walk costs `O(D)`, so writing a chain of `D` operations costs `O(D²)`.

1. **The context-reachability check in `Store::putOp`** (`apps/common/xanadu/store.cpp:247-258`,
   `for (auto curr = parentIdx; curr != 0 && curr >= contextIdx;)`). It proves that the operation's
   context is an ancestor of its parent by following `parentIndex` one operation at a time.
   `makeCell` takes the slice birth as its context (`store.cpp:776`, `795`, `822`, `871`), which is
   the first operation of the store, so each cell mint walks the whole chain so far. `setLink` takes
   the cell's previous operation as its context (`store.cpp:1057`), which is the cell's birth, so
   each link walks back to wherever the cell was born. This walk is 92% of the time at 40,000 cells
   (6,151 ms unmodified, 520 ms with the walk off).
1. **`Store::activeXanadocOnBranch`** (`store.cpp:610-626`), called by `Chronofilade::recordOp`
   (`enfilade/chronofilade.cpp:145-146`) on every 32nd operation (`CheckpointInterval`,
   `enfilade/chronofilade.hpp:87`). It follows the chain to the root looking for a Xanadoc birth and
   finds none in a promoted module. It is 6% of the time at 40,000 cells (about 380 ms of 6,151),
   and the next wall once the first walk is gone: 1.6 × 10⁹ steps and 8.7 s at 160,000 cells.

Promoting a closure of `N` cells writes `N` mints and `N` links, so a chain of about `2N`
operations. The two walks cost `1.5 N²` and `N²/16` steps. Removing both makes `promote` linear.

## Method

- **Harness.** `tests/xuzz/promote_scaling_benchmark_test.cpp` (committed, `DISABLED_`, not in the
  default gate). `PlainChain` builds a chain of scalar cells along one dimension in an
  `ArenaManifold` and calls `promote` into a fresh store; `ModuleExport` builds the module that
  `module_image_benchmark_test.cpp` builds and calls `exportModule`, which is the path of the two
  blocked benchmarks. Sizes come from `GLEDITOR_PROMOTE_SIZES`.
- **Timer.** Thread CPU time (`CLOCK_THREAD_CPUTIME_ID`). The build arbiter stops test processes;
  one early wall-clock run of the 20,000-cell case read 772 s, so wall time is not used. Other
  agents built on the machine during the runs, so the small sizes vary by up to 25% between runs
  (5,000 cells: 84, 84 and 106 ms in three runs). Single runs per size.
- **Instrumentation (probe commit only).** Per-phase CPU timers inside `promote`, step counters in
  the two walks, and two switches, `GLEDITOR_PROMOTE_SKIP=reach` and `=xanadoc`, that turn each walk
  off for the measurement. A switched-off walk makes the run unsafe to trust for correctness, which
  is why it is not merged. `reach` skips the check in `putOp`, `xanadoc` makes
  `activeXanadocOnBranch` return nothing.
- **Profiler.** `perf record -e cpu-clock -c 1000000` (1 ms samples) at 20,000 cells. Call graphs
  (`-g`, `--call-graph dwarf`) are refused by `perf_event_paranoid=2` on this machine, so the
  profile is flat; the step counters attribute the callers.
- Build: `-O3 -g`, clang++, as the Makefile builds it. Reproduce with:

```sh
GLEDITOR_PROMOTE_SIZES=10000,20000 build/xuzz_test \
  --gtest_also_run_disabled_tests --gtest_filter='PromoteScaling*'
```

## Size against time

`PlainChain`, unmodified code, CPU time. "putOp steps" is the number of `parentIndex` hops counted
in the reachability walk.

| Cells   | CPU time   | Time growth for 2× cells | putOp steps    | ns per step | `activeXanadocOnBranch` steps |
| ------- | ---------- | ------------------------ | -------------- | ----------- | ----------------------------- |
| 5,000   | 106 ms     | -                        | 37,527,507     | 2.8         | 1,562,496                     |
| 10,000  | 393 ms     | 3.70×                    | 150,055,007    | 2.6         | 6,260,000                     |
| 20,000  | 1,436 ms   | 3.66×                    | 600,110,007    | 2.4         | 25,020,000                    |
| 40,000  | 6,151 ms   | 4.28×                    | 2,400,220,007  | 2.6         | 100,040,000                   |
| 50,000  | 8,857 ms   | -                        | 3,750,275,007  | 2.4         | 156,300,000                   |
| 100,000 | 45,949 ms  | 5.19× (from 50,000)      | 15,000,550,007 | 3.1         | 625,100,000                   |
| 200,000 | 358,359 ms | 7.80×                    | 60,001,100,007 | 6.0         | 2,500,200,000                 |

- 10,000 to 200,000 cells (20×) costs 913× the time. The design's 0.33 s at 10,000 cells and about
  six minutes at 199,900 reproduce here as 0.39 s and 358 s.
- The step count is `1.5 N²` to five digits (`N` = 200,000 gives 60,001,100,007, and `1.5 N²` is
  60,000,000,000). The ns per step column is the whole run's CPU time divided by the steps. Time per
  step is flat at 2.4 to 2.8 ns up to 50,000 cells and then rises to 3.1 and 6.0 ns. That rise
  accounts for the growth past 4× per doubling. A step reads one 64-byte `CompactOpNode`; 400,000
  operations are 25.6 MB of nodes against 1.3 MB at 10,000 cells. I attribute the rise to the walk
  leaving the CPU caches. I did not measure cache misses.
- `ModuleExport` (the whole `exportModule` call) tracks the plain chain: 119 ms, 417 ms, 1,481 ms
  and 5,761 ms at 5,000, 10,000, 20,000 and 40,000 cells.

### Where the time goes inside `promote`

Per-phase CPU time, milliseconds, unmodified code:

| Phase (`arena_manifold.cpp`)                     | 20,000 cells | 200,000 cells | Growth for 10× cells |
| ------------------------------------------------ | ------------ | ------------- | -------------------- |
| reachable walk (`:3178-3245`)                    | 3.0          | 30.7          | 10×                  |
| mint-order classification (`:3259-3300`)         | 0.8          | 9.0           | 11×                  |
| checks before writing (`:3306-3333`)             | 0.6          | 7.0           | 12×                  |
| re-file dimensions by name (`:3374-3411`)        | 0.2          | 2.0           | 10×                  |
| **mint loop (`store.makeScalarCell`, `:3560`)**  | **462.1**    | **89,284.6**  | **193×**             |
| link policy and lookups before `setLink`         | 10.8         | 401.6         | 37×                  |
| **`store.setLink` (`:3762`, `:3775`)**           | **936.6**    | **267,767.3** | **286×**             |
| `known.advance` after each link                  | 16.5         | 785.2         | 48×                  |
| `d.dims` filing (`:3790-3828`)                   | 0.2          | 5.3           | 27×                  |
| other (fold rebuild `:3662`, lists, bookkeeping) | 5.2          | 66.0          | 13×                  |
| **Total**                                        | **1,436.0**  | **358,358.7** | **250×**             |

Mint plus `setLink` is 99.6% of the 200,000-cell run. Every phase that is `promote`'s own code grows
linearly or within the cache effect (`known.advance` at 785 ms is 3.9 µs per link). The candidates
in the card, checked:

- A linear search per cell: no. The reachable walk is 30.7 ms for 200,001 cells, and each cell is
  visited once (`order` is 200,001).
- Per-cell rank walk and dimension filing by name: no. The `d.dims` filing is 5.3 ms and the
  re-filing by name 2.0 ms. The tail walk (`:3815-3820`) runs once per carried dimension, and the
  chain has one.
- A vector erase or insert: no. `std::erase_if(deferred, ...)` (`:3287`) runs only over relocation
  handles, and this closure has none.
- A hash that degrades: no. The classification phase, which fills the hash sets, is 9.0 ms.
- The closure walk revisiting cells: no, see the first item.

### Switching the walks off

`PlainChain`, CPU time, ms. "Both off" is `GLEDITOR_PROMOTE_SKIP=reach,xanadoc`.

| Cells   | Unmodified | Reach walk off | Xanadoc walk off | Both off | Both off, µs per cell |
| ------- | ---------- | -------------- | ---------------- | -------- | --------------------- |
| 5,000   | 106        | -              | -                | 20.1     | 4.0                   |
| 10,000  | 393        | -              | -                | 39.2     | 3.9                   |
| 20,000  | 1,436      | -              | -                | 69.3     | 3.5                   |
| 40,000  | 6,151      | 520            | 5,207            | 139.1    | 3.5                   |
| 80,000  | -          | -              | -                | 276.3    | 3.5                   |
| 160,000 | -          | 9,311          | -                | 579.8    | 3.6                   |

- With both walks off, doubling the cells doubles the time (1.95×, 1.77×, 2.0×, 1.99×, 2.1×). That
  is linear. The whole promote of 160,000 cells takes 0.58 s; unmodified, 100,000 cells already take
  45.9 s.
- With only the reach walk off, 40,000 cells take 520 ms and 160,000 take 9,311 ms, with 1.6 × 10⁹
  steps in `activeXanadocOnBranch` (`N²/16`). So the second walk is not removable by accident: after
  the first fix it is the whole quadratic remainder.
- With only the xanadoc walk off, 40,000 cells take 5,207 ms. The unmodified 40,000-cell case took
  6,151, 5,106 (the committed benchmark) and 5,761 ms (`ModuleExport`) in three runs, so this
  difference is within the run-to-run spread; the xanadoc walk is the smaller term.
- The whole `exportModule` of 199,900 cells with both off takes 1,412 ms (`lastOpOnStructure` takes
  199,960 steps in total, about one per call, so it is not a factor in this path).
- The two blocked benchmarks, `DISABLED_BaseResidentTwoHundredThousandCellsOneExport` and
  `...Whole`, run with `--gtest_also_run_disabled_tests` and both walks off in 7.6 s and 8.6 s wall
  time, with every image-gate check passing (check 2 ratios 0.65 and 0.81, check 4 ratios 0.67 and
  0.74). The 397 s of the first case is from the OAF-10 measurement in the design; I did not re-run
  it unmodified. The plain chain at the same size took 358 s CPU time here.

### Profile

At 20,000 cells (`perf`, flat, 1 ms samples): `Store::putOp` 59.3%, `SegmentedOpsSpool::get` 21.7%
(the loop in `putOp` calls it for every hop), `Store::activeXanadocOnBranch` 4.3%,
`Chronofilade::recordOp` 2.5%, `promote` itself 0.55%. The first two are the reachability walk, 81%
in all.

## The cost reaches beyond `promote`

Any append to a long branch of a store pays the same walks. At 200,000 cells the chain has about
400,000 operations and the average operation costs 0.9 ms (358 s over 400,000). A bulk import or a
sync that appends 100,000 or more operations to one branch is quadratic in the same way. `promote`
only makes the effect visible because it writes a whole closure in one call.

## Proposed fix

The fix is in `Store` and `Chronofilade`. `promote` does not change, and the on-disk format does not
change: `Chronofilade`'s depth and lifting tables are in memory and rebuilt from the operations
spool on load (`store.cpp:4599`, `indexSpool`).

### Part 1: an `O(log depth)` ancestor test in `putOp`

Replace the walk at `store.cpp:247-258` with `Chronofilade::isAncestorOrSelf(context, parent)`,
which compares depths and lifts the deeper operation to the shallower one's depth, using the
`depth_` and `up_` tables `recordOp` already fills (`chronofilade.cpp:131-137`).

The existing `Chronofilade::jumpAncestor` cannot be reused as it stands. `MaxLiftingPower` is 18
(`chronofilade.hpp:86`), so a jump of 262,144 hops or more drops its high bits and answers a wrong
operation without failing. Measured on a chain of 300,004 operations (`jumpAncestor(tip, steps)`,
expected tip minus steps):

| Steps   | Expected | Got     |
| ------- | -------- | ------- |
| 1,000   | 299,004  | 299,004 |
| 131,072 | 168,932  | 168,932 |
| 262,143 | 37,861   | 37,861  |
| 262,144 | 37,860   | 300,004 |
| 280,000 | 20,004   | 282,148 |
| 299,000 | 1,004    | 263,148 |

A 199,900-cell module is a chain of about 400,000 operations, so the new test must cover jumps past
this limit. Two ways, in order of preference:

1. Lift in hops of at most `2^17` (a loop over the largest set power until the depth is reached):
   `O(log depth + depth / 2^17)`, no new memory. Also make `jumpAncestor` correct for any `steps`,
   or return `std::nullopt` past its limit, so it no longer answers wrongly.
1. Raise `MaxLiftingPower` to 20 or more. This costs 8 more bytes per operation for each two powers
   (the table is 72 bytes per operation now) and only moves the limit.

When `chronofilade_` is absent, or either index has no recorded depth, keep the existing walk, so
the answer is the same in every case the new code cannot decide.

Rejected: skipping the check when the context came from the parent's own fold (`setLink`,
`setValue`, the slice birth). It would be `O(1)`, but it moves a check that also guards remote and
remote operations (`applyRemoteLiveOp`, `store.cpp:1813`) and operations replayed from a record list
(`store.cpp:4054`) from "always checked" to "checked by convention".

### Part 2: `O(1)` active Xanadoc per operation

Record the active Xanadoc birth next to `editedBirths_` in `putOp` (and in `indexGenesisCells` for a
loaded store): for operation `i`, the Xanadoc birth when `editedBirths_[i]` names one, else the
value of `i`'s parent. `activeXanadocOnBranch(version)` becomes one hash lookup and one array read.
This is exactly what the walk computes (nearest ancestor-or-self whose edited birth is a Xanadoc
`Make`). Cost: one `std::optional<std::uint32_t>` (8 bytes) per operation, the same as
`editedBirths_`.

### Expected cost

With both walks gone the measured floor applies: 3.5 to 4 µs per cell, linear. The new test adds at
most about 20 hops per operation. Expected: promote of 199,900 cells in about 0.7 s (the floor
measured 580 ms at 160,000), `exportModule` of the same module in about 1.5 s (1,412 ms measured),
and the two blocked benchmarks in about 8 s each. Complexity: `O(N log N)` worst case, effectively
`O(N)`; the cache effect that made the walk 6 ns per step at 200,000 cells no longer applies.

## Risks

- The new ancestor test must give the same answer as the loop in every case, including contexts the
  check refuses: a context in the future of the parent, one on a sibling branch, and one on the same
  branch but past a branch point. A wrong "reachable" admits a forged context from a remote
  operation; a wrong "not reachable" makes `putOp` throw on a valid operation.
- The lifting limit above. A fix that reuses `jumpAncestor` as it stands passes every test below
  262,144 hops and fails exactly on the modules this card exists for.
- `putOp` runs before `recordOp` for the same operation, so the parent is recorded but the new
  operation is not; a store loaded from a mapped segment (`store.cpp:4552`) has no recorded depths
  until `indexSpool` runs. Both are covered by the fallback to the walk.
- Part 2 changes which Xanadoc birth a `Chronofilade` checkpoint is keyed by only if the memo
  differs from the walk; the parity test below is the guard. A checkpoint keyed by the wrong birth
  replays the wrong operations into a document.
- `lastOpOnStructure` (`store.cpp:591-608`) walks from the parent to a cell's birth when no cached
  fold is at the parent. In this path the cache hits (199,960 steps for 199,900 links). A caller
  that links without a current fold would still be quadratic; it is not part of this card, and I did
  not measure one.
- It is a core change to `Store`, which every program links. The full gate is needed.

## Tests that must pin it

1. **Ancestry parity (store).** On randomly branched histories, for every pair (context, parent) the
   new test and the old loop agree, including refused cases. Keep the old loop in the test as the
   oracle. Include one chain deeper than `2^18` operations, built cheaply after the fix, with
   contexts at depth 1, at `2^18 - 1`, `2^18` and `2^18 + 1` from the tip.
1. **`Chronofilade::jumpAncestor` and `isAncestorOrSelf`** at the six step counts of the table
   above: each returns tip minus steps.
1. **Refusals at depth.** A context off the path, and a context in the future, still throw
   `std::invalid_argument` with today's messages at 300,000 operations.
1. **Active-Xanadoc parity.** The memo equals the old walk on histories with Xanadocs created at
   several depths and branches, after `putOp`, and after a reload.
1. **Scaling regression (enabled in the default gate).** `promote` of a plain chain at 20,000 and at
   80,000 cells, thread CPU time, asserting the ratio is below 8 (linear gives about 4, the current
   code about 16 or more) and that `promoted->cells.size()` is `cells + 1`. A ratio of CPU times
   avoids an absolute time that load could move. Measured floor ratio per 4× cells: 3.6 to 4.2.
1. **The two blocked image-gate cases**, `BaseResidentTwoHundredThousandCellsOneExport` and
   `...Whole`, lose their `DISABLED_` prefix (and the comment above them) and keep their image-gate
   assertions. They would add about 16 s to `xuzz_test`; if that is too much for the default gate,
   keep one of them. The benchmarks are on the list of tests that are flaky under load.
1. **The existing `PromoteScaling` benchmark** keeps its `DISABLED_` prefix, as the tool for
   re-measuring.
1. Full gate: `xuzz_test`, `zigzag_test`, `gleditor_test`, plus `make format-check lint`.

## Proposed scope of the fix card

OAF-30 stays the id; this spike closes its first half.

- In scope: `Store::putOp` ancestry test; `Chronofilade` `isAncestorOrSelf` and a correct
  `jumpAncestor`; the per-operation Xanadoc memo in `Store`; the tests above; enabling the two
  benchmarks; updating §7.10 and §16.4 of `vortex-module-abi.md` with the new numbers.
- Out of scope: `ArenaManifold::promote` (3.5 µs per cell is acceptable), the on-disk format, and
  OAF-31 (the quadratic `Context::query` recursion). No new proposal-register entry is needed: the
  change is internal to `Store` and `Chronofilade` and alters no ABI.
- Size: small. About 60 lines of code and the tests; one build and gate cycle.
- Decision for the owner: whether both large benchmarks join the default gate (about 16 s) or only
  one does.

## Result of the fix (OAF-30)

Landed as written, with three differences from the proposal:

- `Chronofilade::jumpAncestor` takes the longest table hop (2^17) repeatedly, so it is right for any
  step count and a jump past the root answers State 0; it does not return `nullopt`.
- `Chronofilade::lowestCommonAncestor` had the same loss of high bits, in its lift and in its
  descent (a common ancestor 2^18 or more hops up ended on the wrong operation). It now lifts with
  `jumpAncestor` and repeats the top hop while the two paths still differ. The proposal did not list
  it; the fix is in `Chronofilade`, and a test
  (`DeepChain.LowestCommonAncestorBeyondTheLiftingLimit`) pins it.
- The same reachability loop appeared a second time in `Store::resolveTextContext` (explicit text
  contexts). Both sites now call one `Store::contextOnPath`. That path still walks, once, in
  `lastOpOnStructure`, so a text edit at a deep context is not faster; only the duplicate is gone.

CPU time of `promote` of a plain chain (`PromoteScaling`), before and after:

| Cells   | Before     | After  |
| ------- | ---------- | ------ |
| 10,000  | 393 ms     | 21 ms  |
| 50,000  | 8,857 ms   | 109 ms |
| 199,900 | 358,359 ms | 411 ms |

`exportModule` of the module case: 48 ms, 250 ms and 1,147 ms at 10,000, 50,000 and 199,900 cells.
Four times the cells cost 3.8 to 4.6 times the time (the gate asserts under 8). The two large
base-resident cases run in 7.3 s and 8.0 s, and both are in the default gate. The tests are
`tests/xuzz/store_ancestry_test.cpp` and `PromoteScaling.PlainChainIsLinear`; `DISABLED_PlainChain`
and `DISABLED_ModuleExport` stay as the measuring tool.
