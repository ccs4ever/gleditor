# Nested closures: a held closure that holds another closure

Status: research and design only, written 2026-12-04 at the owner's request. Nothing was built and
nothing was run: the only build in the checkouts is from 2026-11-20, so every behavioural claim
below is **read from the code, not observed**, and says so where it matters. Branch `nestedclosures`
from `feature/vql-completion` at `b10b3954`. Paths are under `apps/common/xanadu/` unless they say
otherwise; line numbers are at that commit. Where a claim rests on the concurrent `shapecapture`
branch (tip `60d73f56`, local only when this was written) it says so.

**Update, card N0 (2026-12-04).** N0 ran: the pins are in `tests/xuzz/held_closure_test.cpp`
(`HeldClosureVqlTest.Pin*`), the probe is `tools/nested-closure-probe.cpp`
(`make nested-closure-probe`), and section 13 holds the measured numbers on `feature/vql-completion`
at `6f5049f4` (shapecapture merged). Where section 13 contradicts a "by reading" claim above,
section 13 governs.

**Update, card N1 (2026-12-08).** N1 is built (option O2) together with the owner's A5 ruling on the
closure-creation cap. Section 14 holds the design as built, the setting, the flipped pins, the tests
and the before and after numbers; section 13.7 records A5. Where sections 5.3 and 8 describe N1 as a
plan, section 14 governs.

**Update, card N2 (2026-12-08).** N2 is built on the owner's approval A2: settle and reclaim capture
all their roots into one image through one memo. Section 15 holds the design as built, the node
limit's decision, the tests and the numbers. Where sections 5.3, 6.2 and 8 describe N2 as a plan,
section 15 governs.

**Update, card N3 (2026-12-09).** N3 is built on the owner's approval A3: a closure captured from
one an earlier query already held is referenced, not copied, so it stays the same closure across
queries, and a fold kept step by step is linear. Section 16 holds the design as built, the points
this note left open and how each was decided, the tests and the numbers. Where sections 5.4 and 8
describe N3 as a plan, section 16 governs.

Read with [`vql-shape-dispatch-design.md`](vql-shape-dispatch-design.md) §11.12 to §11.14 (the held
closure, its settle and reclaim, `ApplyLens`),
[`vortex-export-relocation.md`](vortex-export-relocation.md) §13, §16, §18, §20 and §23 (handles,
freshness, held closures that export, view handles) and
[`vortex-operand-references.md`](vortex-operand-references.md) §6.5 (which integer references are
left).

## 1. Answer in brief

- **Why it is refused.** A held closure is an image **by value**: it owns copies of cells and no
  cell number of any arena (`vortex/held_closure.hpp`, the comment above `HeldClosureImage`). A
  closure value is a record list of `Int64` cell numbers (`vortex/vortex_closures.cpp:761-835`,
  `:838-940`), so a closure captured *as a value* is a number that names the source program's cells.
  `captureClosure` refuses it at `vortex/held_closure.cpp:110-116` (a captured cell) and `:220-226`
  and `:282-290` (an operand). V6 priced the work as "a second kind of node and a cycle policy" and
  deferred it "until a card needs them" (`vql-shape-dispatch-design.md` §11.13). The refusal is not
  a bug in freshness, export or the arena; each of those already copes with a closure whose captures
  are closures (section 3).
- **What it costs today.** A result or binding that holds a nested closure keeps the **whole
  program** (`vql/execution.cpp:136-143`), and while it lives `reclaim` declines the whole arena by
  name (section 13: the build answers `LinkedFromOlderCell`, not `Unmovable`, for a kept program;
  `vql/reclaim.cpp:233-250`) and pins everything. The refusal is a leak plus a stop on collection,
  not only a missing feature.
- **What consumers need.** Only VQL needs it, and only the two readings of section 4 that are not
  already supported: **a lambda that applies another closure it names** (`\($y) $f($y)`) and
  **composition** (a closure over two closures). A body that creates a closure (currying) is
  accepted by capture today by reading (`vortex/held_closure.cpp:283-289`), but unpinned by any
  test. vlace, vicon, VAgent, VPL and vprolog do not hold a closure across a program area (section
  4).
- **Recommendation.** One image, a flat graph: add a **closure node** to `HeldNode`, by value,
  memoised by source cell, assembled inner-first, cycles refused by name, each assembled closure
  carrying its own witness (section 7). No new opcode, no new dimension, no format change, and
  export and promote need no change at all. Prove the cost first (N0, a probe and pins, no
  production code). Two later cards are conditional on what N0 measures (sharing across roots; a
  reference to an already-held inner closure) and a third, the representation change that would make
  held images unnecessary, belongs to `vortex-operand-references.md` stage 4.
- **Compose with `shapecapture`.** That branch chose by value for shapes and paths and made the
  image a graph of nodes addressed by index (`HeldGraphNode`, the sixth alternative of `HeldNode`
  would be this card's). A closure node is addressed the same way, so the two merge as two more
  alternatives of one variant; and if `shapecapture` had chosen by reference this card would be
  unchanged, because a closure minted in the program must be copied for the same reason (section
  5.2).

## 2. Why nested closures are refused, site by site

### 2.1 The refusal sites

| site                                                           | what it refuses                                                                            | what the refusal prevents                                          |
| -------------------------------------------------------------- | ------------------------------------------------------------------------------------------ | ------------------------------------------------------------------ |
| `vortex/held_closure.cpp:110-116`, `capture()`                 | a captured cell that is a runtime object (a closure or bindings root)                      | an image holding a number of the source program                    |
| `vortex/held_closure.cpp:220-226`, `fillData()`                | an operand cell that is a runtime object                                                   | the same, through an instruction's constant operand                |
| `vortex/held_closure.cpp:282-290`, `operandRole()`             | an operand that is a closure value or bindings record (a descriptor is exempt, `:283-289`) | the same                                                           |
| `vql/execution.cpp:136-143`, `ProgramArea::settle`             | turns a failed capture into "keep the whole program"                                       | losing the result: the program is retained, the closure still runs |
| `vql/execution.cpp:186-193`, copy-out refusal                  | a runtime object copy-out cannot carry                                                     | `CopyOut` re-minting a closure whose integers it cannot rewrite    |
| `vql/reclaim.cpp:187-193` and `:233-250`                       | a held root whose capture fails stays a root; `mayMove` is false for it                    | moving a cell whose number a record holds                          |
| `tests/xuzz/held_closure_test.cpp:188-189`, `:558-571`, `:606` | pins: "is a runtime object", "nested closure", decline by name                             |                                                                    |

Nothing in the opcode table refuses it. The closure family rows (`vortex/opcode_table.hpp:937-963`,
`:1066-1074`, `:1198-1210`) carry only a mesh refusal (`kMeshClosures`) and a raw-call refusal; none
sets `captureRefusal` or `exportRefusal`. Nothing in export refuses it either
(`vortex/program_export.cpp:186-197` refuses only a *stale* held closure).

### 2.2 The reason behind each, one by one

1. **Image by value.** The image's invariant is "no cell number of any arena", so it survives
   whatever happens to the source (`held_closure.hpp`, the class comment). A closure value is the
   one object that holds numbers by construction: every captured cell and the descriptor are `Int64`
   records (`vortex_closures.cpp:810-818`, read back at `:896-934`). Copying the root cell as a
   plain cell would copy a record list whose numbers name the source.
1. **Freshness.** A held closure is applied through `heldClosureStaleReason`, which reads its one
   box (`vortex/held_closure.cpp:582-599`; the callers are `vortex_closures.cpp:1294` and `:1408`,
   `vortex_apply_lens.cpp:50` and `:69`). A closure captured by a held closure is a **second holder
   of a number**. The arena's rule is "a base cell is fresh by definition; an arena cell is fresh
   while its epoch is the recorded one; one with no witness is refused"
   (`zigzag/arena_manifold.cpp :2515-2525`, `vortex-export-relocation.md` §18). So a nested closure
   needs a witness for the number its holder keeps. The refusal avoided inventing where that witness
   lives.
1. **Settle, reclaim, copy-out.** Settle captures before the release and assembles after
   (`vql/execution.cpp:118-152, :199-210`); reclaim captures each held root above the floor, lets
   the arena collect, then assembles again (`vql/reclaim.cpp:163-195, :253-266`). Both move a
   closure as a **whole root**. A closure that names another by number breaks that: the inner must
   move first and the outer's record be rewritten, or the inner be copied into the outer's image. V6
   refused "an in-place move that rewrites each integer reference: a second enumeration of
   number-bearing cells that must match capture's" (`vql-shape-dispatch-design.md` §11.13, refused
   alternatives).
1. **Export relocation.** Not a reason any more. `collectProgramRelocations` visits every cell that
   carries the runtime-object claim and relocates its records through the one map
   (`vortex/program_export.cpp:186-197`, `collectClosureReferences` `:75-130`), so an environment
   record that names an inner closure root is already a `(record, target)` pair. C5 built exactly
   this for held closures (`vortex-export-relocation.md` §20). The original reason in §11.13's era
   (export refused any held closure) is gone.
1. **Cycles.** V6 named "a closure that captures itself through a variable" as the reason a policy
   was needed. By reading, an honest closure value cannot do that: `makeClosureValue` requires every
   captured cell to exist (`vortex_closures.cpp:784-791`) and mints the root afterwards, so records
   point at older cells and the closure graph is a DAG ordered by creation. A cycle needs a record
   rewritten after the fact (a forged or corrupted value) or a *link* (a thunk edge), which capture
   already refuses (`held_closure.cpp:117-123`). So the cycle policy is a guard, not a feature
   (section 6.4).

### 2.3 Two more facts the refusal sits on

- **Lens put runs its own `Capturer`.** `HeldClosureImage::lens->put` is a `shared_ptr` to a second
  image captured by a fresh `Capturer` (`held_closure.cpp:96-101`), so the node limit is per
  callback, not per image, and the destructor of a deep chain of such images would recurse. A lens
  is one level deep today, so nobody has paid for this; nesting would.
- **`closureValuesCreated_` is a VM-lifetime counter.** `makeClosureValue` refuses at
  `maxValuesCreated` (65,536, `vortex_vm.hpp:212`, check at `vortex_closures.cpp:773`, increment at
  `:827`) and the only decrement is the rollback of a failed `CreateClosure` (`:1229`); a search for
  an assignment finds none. Every `assembleClosure` calls `makeClosureValue`, so settle and reclaim
  spend from it. Whether the engine's VM is long lived or built per run decides if this is a
  cumulative ceiling a session meets; **settled in section 13**: per VM, never reached by the
  engine's own paths. Nested assembly multiplies the spend by the number of inner closures.

## 3. What "nested" means here

| reading                                   | example                                                                             | held today, by reading                                                                                                                                          |
| ----------------------------------------- | ----------------------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| **A. a body creates a closure**           | `\($a) \($b) $a + $b` (staged currying)                                             | yes: the inner `CreateClosure`'s descriptor operand is `Role::Descriptor` (`held_closure.cpp:283-289`) and its capture sources are frame locals, copied as data |
| **B. a closure captures a closure**       | `let $g := \($y) $f($y)`                                                            | **refused** (`held_closure.cpp:110-116`, pinned by `held_closure_test.cpp:558-571`)                                                                             |
| **C. a closure holds a closure constant** | an instruction whose operand is a closure value                                     | **refused** (`held_closure.cpp:220-226`, `:282-290`)                                                                                                            |
| **D. a lens over a closure**              | a lens whose get or put captures a lens or closure; or a lens captured by a closure | **refused** as B (`vql-shape-dispatch-design.md` §11.14 "refusals kept")                                                                                        |
| **E. recursion and self-reference**       | a closure that names itself                                                         | not expressible as a capture (section 6.4)                                                                                                                      |

Reading A deserves a note. The result of *applying* the outer closure is a run-time closure whose
descriptor is static and whose captures are values, so settle holds it as any closure result. The
spec says "block bodies can create nested closures, including staged currying"
(`vql-query-language.md`, the closure paragraph near `:2250`), which is this. No held-closure test
exercises it (a search for a nested lambda in `tests/xuzz` finds none), so **N0 pins it** before
anything is built on it.

Reading D has two shapes. A closure *capturing* a lens root is B plus the lens record
(`d.vortex.lens`, `held_closure.hpp` `heldLensDimensionName`), which the inner copy must carry. A
lens *whose callback captures* a closure is B in the callback. A lens put is already "a closure of
its own" (`held_closure.cpp:96-101`), so lens composition is B twice.

## 4. Who needs which

| consumer | holds closures across a program area? | needs B, C, D? | evidence                                                                                                                                                                                                                                                          |
| -------- | ------------------------------------- | -------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| **VQL**  | yes: a query result or `let` binding  | **B, D**       | lambdas are values (`vql-query-language.md` §4.8.8); settle is the only user of `captureClosure` besides reclaim (`vql/execution.cpp:118`, `vql/reclaim.cpp:187`); the pin test is a VQL lambda over a lambda                                                     |
| vlace    | no                                    | no, today      | evaluates inside one run's arena and holds no mark: no `settle`, `captureClosure` or `holdClosure` call in `vlace/` (searched); `letrec` is a thunk cell with a `d.thunk` *link* (`vlace/lower_kernel.cpp:8-15`), which capture refuses on any cell it would copy |
| vicon    | no                                    | no             | the spec has no closure value; "closure" there is a cursor release (`vicon-goal-directed-language.md:311`)                                                                                                                                                        |
| VAgent   | no                                    | no             | "vagent has no closures" (`vagent-agent-language.md:1443`); no `Closure` in `vagent/*.cpp`                                                                                                                                                                        |
| VPL      | no                                    | no             | no closure value in the VPL headers                                                                                                                                                                                                                               |
| vprolog  | no                                    | no             | runs on the Vlog opcodes                                                                                                                                                                                                                                          |

Concrete VQL cases that fail today and should not:

```vql
let $inc := \($x) $x + 1;
let $twice := \($y) $inc($inc($y));      // B: captures $inc
return $twice;                            // today: program retained, reclaim pinned
```

```vql
let $compose := \($f, $g) \($x) $f($g($x));   // A inside A, the inner captures both formals
return $compose($inc, $inc);                  // result captures two closures: B
```

vlace is the likely **future** consumer. Its curried functions and thunks are closures over closures
(`lower_kernel.cpp:600-625`), and a vlace value that must outlive a run will meet B immediately.
That is a reason to make the node general, not a reason to build it for vlace now.

## 5. The options

Eight dimensions, as the owner asked for each: representation, freshness, settle/reclaim/copy-out,
export and promote, cycles, depth, hot-path cost, format. "By reading" throughout.

### 5.1 O0: keep the refusal

- *Cost.* Section 1: the program is retained and reclaim declines the arena. A session that binds
  one `$twice` can never collect. Zero code.
- *Verdict.* Not recommended as the end state; it is the baseline every other option is priced
  against.

### 5.2 O1: by value, a tree of images (the lens-put pattern)

- *Representation.* A capture slot may hold `shared_ptr<const HeldClosureImage>`, captured by a
  fresh `Capturer` per inner closure, assembled by a recursive `assembleOne`, as `lens->put` is
  (`held_closure.cpp:96-101`, `:520-531`).
- *Freshness.* Each inner root gets a box in `assembleOne` (`held_closure.cpp:487-495`).
- *Settle, reclaim.* Unchanged: still whole-root capture and assembly.
- *Export, promote.* No change (section 6.3).
- *Cycles.* A tree cannot hold one, so a cycle becomes unbounded host recursion unless a visited set
  is threaded through every nested `Capturer`, which defeats the point of independent images.
- *Depth.* Host recursion in `run()`, in `assembleOne`, **and in the destructor of the `shared_ptr`
  chain**. Depth is bounded only by what the program built (up to `maxValuesCreated`, 65,536
  closures). A ceiling would be a number invented to protect the stack, which the owner rejects.
- *Cost.* Duplicates a shared inner once per path (a diamond doubles it). The node limit is per
  image, so it applies per level.
- *Format.* None.
- *Verdict.* Refused: it is the smallest diff and the only option with three unbounded recursions.

### 5.3 O2: by value, one flat graph (recommended for N1)

- *Representation.* `HeldNode` gains a closure alternative:
  `HeldClosureNode { descriptor, captures, lens, witnessed }`, addressed by index like every other
  node (`held_closure.hpp` `HeldNode`; the `HeldFrameNode` precedent: frames are reserved before
  wiring so a body can name its frame back, `held_closure.cpp:411-417`). A capture slot that is a
  closure root becomes `discover(cell, Role::Closure)`, memoised by source cell like every node
  (`held_closure.cpp:140-150`). `HeldLensPart::put` becomes `optional<size_t>`, a closure node. The
  image's own root is the node `image.descriptor` already names plus its captures; nothing about the
  existing fields moves.
- *Freshness.* Every assembled closure root gets a box through the one writer of boxes,
  `assembleOne` (`:487-495`), and every copied inner is checked at capture with
  `heldClosureStaleReason` (as `run()` checks the root, `:79-81`). So the one witness reader
  (`arena.freshness`, `zigzag/arena_manifold.cpp:2515`) is used for every closure in the graph and
  no second rule exists. **The inner box is not redundant**: ApplyClosure checks only the handle it
  applies (`vortex_closures.cpp:1408`), so an inner applied from a body is checked by its own box,
  and a lens put by its own (`vortex_apply_lens.cpp:69`). Cost: one cell and one link per inner.
- *Settle, reclaim, copy-out.* Unchanged in structure: capture before release, assemble after
  (`execution.cpp`), whole-root move (`reclaim.cpp`). Settle's `live` set stays roots; inner
  closures reached only through an outer are not roots, so the old cells are garbage exactly as the
  rest of the outer's cells are. **Identity is not preserved across roots**: if `$f` and `$g` both
  bind and `$g` captures `$f`, `$g` holds a copy of `$f`. That is the existing held-closure ruling
  ("two captures of one source are two cells", `held_closure.cpp:107-109`;
  `vql-shape-dispatch-design.md` §11.12) applied one level up, and it is observable only through a
  captured cell the body writes.
- *Export, promote.* No change. Section 6.3.
- *Cycles.* The node graph is addressed by index, so a cycle in the *source* is representable and
  must be refused rather than walked: an iterative three-colour pass over closure nodes at capture
  time, refusing "closure N captures itself through M" and keeping the program (section 6.4).
- *Depth.* No host recursion: `drain()` is already an index loop over `pending_`
  (`held_closure.cpp:163-188`) "because filling a node discovers more", and assembly is loops over
  the node vector. Assembly order is a topological order computed iteratively. **No depth ceiling is
  needed or added.** The existing total, `defaultHeldClosureNodeLimit` (`held_closure.hpp:77`), now
  also bounds the lens put (one image, one limit) and is the one number a user can meet, see 6.5.
- *Hot path.* `ApplyClosure` and `CheckClosureCall` are untouched. A body that applies a captured
  inner closure pays the stale check it already pays on every apply (`vortex_closures.cpp:1294`,
  `:1408`). All new cost is in capture and assembly: O(nodes), charged one work unit per node when
  charged (`held_closure.cpp:140-150`, `:407`) and suspended when settle and reclaim call it
  (`WorkCharge::Uncharged`).
- *Format.* None. The assembled form is the closure value the VM already reads, plus the box the
  held closure already has.
- *Price.* About 150 lines in `held_closure.{hpp,cpp}`, no other file in production. Not measured.

### 5.4 O3: by reference to an already-held inner closure

- *Representation.* When the inner closure is a **held, fresh root below the mark** (the `$f` of
  `let $g := \($y) $f($y)` when `$f` came from an earlier query), the image holds an
  `HeldExternalClosure{ root, epoch }` and assembly writes the record with that number, no copy.
  Needs the image to hold a cell number for the first time (valid only while the epoch holds,
  checked by `ArenaManifold::witnessHolds`, `zigzag/arena_manifold.cpp:2503`), and a per-capture
  witness somewhere in the cells: the outer's single `d.vortex.held` box cannot carry it, so a rank
  of `(OpHandle reference, epoch box)` pairs on a new dimension (for example `d.vortex.uses`) beside
  the outer root. The reference cell is the xanadulogical form (a cell, not an integer); the arena
  already renumbers and relocates it (`vortex-export-relocation.md` §16 and §22).
- *Why it is attractive.* It is the only option whose cost does not grow with chain length: a left
  fold of `n` compositions copies `c * n * (n + 1) / 2` nodes by value (`c` cells per closure,
  measured in section 13: 17 to 59 nodes, 57 to 173 cells), and `n` references by reference. With
  the node limit at 65,536 and, for example, `c = 40` nodes (section 13 measures 17 to 59), a chain
  deeper than about 1,600 is refused in O2, and 1,600 compositions is where a user who folds a list
  of functions finds the limit.
- *Why it is not first.* (a) It needs a new dimension and so approval. (b) Reclaim moves a held root
  by image; an outer that names an inner by number is stale the moment the inner moves, so reclaim
  must capture the **set** of roots jointly with sharing, or the reference is rewritten after the
  move: that is the "second enumeration" V6 refused. (c) The first reclaim flattens the chain back
  to copies unless (b) is done. So O3 is only sound with the joint capture of N2.
- *Freshness, export, cycles.* Fresh by the recorded epoch; export relocates the reference cell and
  the record as any pair; a cycle is impossible (an external root is older than its holder).
- *Format.* None (a dimension is named on first use, like `d.vortex.held`,
  `held_closure.cpp: 509-513`).
- *Verdict.* Conditional card N3, gated on N0 showing the quadratic is reached.

### 5.5 O4: closure records become reference cells; the arena moves closures

- *Representation.* Each closure value's environment member and descriptor record is an `OpHandle`
  reference cell instead of an `Int64` (`vortex-operand-references.md` §6.5, stage 4 card 1). The
  arena's own reclaim, copy-out and promote already follow and renumber `OpHandle`s
  (`vortex-export-relocation.md` §16), so a closure becomes movable like any cell. `captureClosure`
  and `assembleClosure` exist *because* it is not.
- *Effect.* Nesting stops being a special case: a closure that names a closure names it by a
  reference the arena maintains, freshness for the reference needs no witness (the arena renumbers
  it), and the held image, the `d.vortex.held` box and the settle and reclaim wrappers are
  deletable. This is the "xanadulogical way" in the owner's terms and the destination.
- *Price.* An ops format bump (as stage 2 of `vortex-operand-references.md` was), every reader of
  the records (`vortex_closures.cpp:118, :624, :857, :991` per that note), and the deletion of
  `collectClosureReferences`' record loop. Large, and it belongs to that note's stage 4.
- *Verdict.* Right destination, wrong first step. O2 is representation-agnostic: it asks the VM to
  write the records through `makeClosureValue` and read them through `closureValue`, so a later O4
  changes those two functions and leaves the node graph alone.

### 5.6 O5: flatten the inner closure into the outer (refused)

- *Representation.* Lambda-lift: copy the inner closure's captures into the outer's environment and
  re-create the inner closure by a `CreateClosure` in the outer's body.
- *Why refused.* It rewrites the outer's descriptor and frame (a different closure, with different
  arity records and `formalNames`), cannot represent an inner closure the program *chose at run
  time* (reading B with a formal), and changes which cell a captured `$f` is. It trades a node kind
  for a descriptor compiler.

### 5.7 The options side by side

| option                          | represent.                     | freshness           | settle / reclaim               | export, promote | cycles              | depth             | hot path                                              | format           |
| ------------------------------- | ------------------------------ | ------------------- | ------------------------------ | --------------- | ------------------- | ----------------- | ----------------------------------------------------- | ---------------- |
| O0 keep refusal                 | none                           | n/a                 | program retained, arena pinned | n/a             | n/a                 | n/a               | none                                                  | none             |
| O1 tree of images               | `shared_ptr` image             | own box per level   | whole-root, recursive          | none            | unbounded recursion | host recursion x3 | none                                                  | none             |
| **O2 flat graph (recommended)** | closure node, by index         | own box per closure | whole-root, unchanged          | none            | refused by name     | none (iterative)  | none                                                  | none             |
| O3 by reference to held inner   | external node, `d.vortex.uses` | per-capture box     | needs joint capture            | one more pair   | impossible          | none              | one rank walk per apply of the outer if checked there | none             |
| O4 reference-cell records       | `OpHandle` records             | arena renumbers     | arena-native, images deleted   | map shrinks     | arena's             | none              | none                                                  | ops version bump |
| O5 flatten                      | descriptor rewrite             | n/a                 | n/a                            | n/a             | n/a                 | n/a               | none                                                  | none             |

## 6. The cross-cutting questions

### 6.1 Freshness of inner closures under the arena witness

A base cell is fresh by definition and an arena cell is fresh while its epoch is the recorded one
(`zigzag/arena_manifold.cpp:2515-2525`; §18). Applied to a nested graph:

- Inner and outer assembled in **one** `assembleClosure` call are minted under no mark and in one
  epoch run, so they are fresh together; a reclaim that moves one moves both (the whole root).
- A **foreign** reclaim (the stale test, `held_closure_test.cpp:640`) re-epochs cells without
  rebuilding the image. The outer's box detects it when the outer is applied; the inner's box
  detects it when the inner is applied from a body or a lens. Both are needed, because the apply
  check reads only the handle (`vortex_closures.cpp:1294, :1408`).
- A **loaded** arena (export, then load) makes every cell a base cell, so every inner is fresh
  whatever its box says (`vortex-export-relocation.md` §18, §20). No re-mint, as C5 found.
- `captureClosure` must refuse a stale inner by the same words, using `heldClosureStaleReason`, for
  the reason `run()` does (`held_closure.cpp:78-81`): a stale number's records may read as another
  closure's.

### 6.2 Settle, reclaim and copy-out

No change to the three drivers in N1. The settle loop already iterates `live` for roots and calls
`captureClosure` once per root (`vql/execution.cpp:118-152`); reclaim does the same per held root
(`vql/reclaim.cpp:178-195`). `CopyOut` is not asked to carry any closure (the captured roots leave
`live`, `:152-155`).

Two refinements, not required for correctness:

- **Joint capture (N2).** Capturing all of a settle's or reclaim's roots in one memo makes `$f` and
  the `$g` that captured it share a node, so an unrelated reclaim does not turn a shared inner into
  copies. It changes the signature of `captureClosure` (a set of roots to one image with several
  entry points) and so needs approval.
- **Below the floor.** Reclaim already skips roots below `identityFloor` ("a copy of it would only
  be a second closure", `reclaim.cpp:178-186`). A nested root whose inner is below the floor is
  copied anyway under O2; sharing it is O3.

### 6.3 Export and promote relocation through the one map

`collectProgramRelocations` already does the right thing for a graph of closures, because it is
keyed on the claim, not on nesting:

- The arena-wide loop runs `collectClosureReferences` for every cell that carries the runtime-object
  claim (`vortex/program_export.cpp:191-197`). An inner closure root is such a cell, and its own
  records, descriptor and frame are collected like the outer's.
- The outer's environment record that names the inner root is a `(record, target)` pair from
  `closureValue()`'s `referenceCells` (`vortex_closures.cpp:913-934`), emitted into
  `referenceOperands` (`program_export.cpp:97-100`) and rewritten with the rest.
- The stale check in the same loop (`:187-190`) applies to every held root, inner ones included,
  because each carries its own box.
- Promote carries record cells with their role text since C5 (`vortex-export-relocation.md` §20), so
  the inner records survive a promoted reload.

So N1 writes no relocation code. N1's tests include the export and promote round trips because the
claim "no change needed" is by reading, and a round trip is how this repository pins such a claim
(`opcode_roundtrip_test.cpp`, C4).

### 6.4 Cycles and recursion

- **Honest values are a DAG** (section 2.2, item 5). A cycle in the source graph means a record was
  rewritten after creation or a link is involved.
- **Policy.** Capture colours closure nodes iteratively (white, grey, black) over `captures` and
  `lens`, and refuses the first back edge by name: "closure {a} captures itself through closure
  {b}". It runs in capture, not assembly, so the program is kept (the existing settle behaviour) and
  not lost after the release. Bounded by the node limit; no host recursion.
- **Recursion through a name does not need a cycle.** The three ways a consumer recurses today are
  none of them a closure capturing itself: a VQL `def` is a named frame (`vql-query-language.md`
  "native recursion of an enclosing eligible function"); vlace `letrec` is a thunk cell reached by a
  `d.thunk` link, which capture refuses on any cell (`held_closure.cpp:117-123`); and a fixed point
  by self-application (`$fix($f) := $f($fix($f))`) passes the closure as an **argument**, so nothing
  captures anything cyclically. A closure that names itself by a captured reference cell would need
  a post-hoc write of the reference, which no opcode offers (`MakeReference` makes a new reference,
  `vortex-export-relocation.md` §23). So self-reference is refused by name and not designed for
  until a consumer has it.

### 6.5 Depth bounds

- **No depth ceiling is added.** Capture and assembly are iterative (O2), so depth is not a host
  stack question, and the closure graph has no other reason to bound it.
- **The one existing number applies, once.** `defaultHeldClosureNodeLimit` (65,536,
  `held_closure.hpp:77`) already bounds one image, described there as "a ceiling on one closure, not
  on how many a session holds". Nesting makes that ceiling reachable by composition. It is a fact of
  memory and of the unmetered walk (the comment says so), not a depth, and the refusal names the
  cell where it was hit. It is also a naked default in a header; `AGENTS.md` wants such numbers in
  the settings xanadoc, so the recommendation is to make it a `system://settings` entry in N1 (a
  `defaultSettingSpecs()` row), which is configuration and not a new ceiling. Q2 asks the owner.
- **The cumulative counter is the one to verify** (section 2.3, Q4): if `closureValuesCreated_`
  outlives a session's reclaims, assembling `k` closures per move spends `k` from a 65,536 budget
  that no user can reset. That is a ceiling users cannot work around and N0 measures it.

### 6.6 Hot-path cost

- Applying a held closure, nested or not: unchanged. Cycles are the source closure's
  (`held_closure_test.cpp:306`, "CallingItCostsTheCyclesCallingTheSourceDoes", to be extended to the
  nested case).
- Capture and assembly: O(nodes), no allocation beyond the image (governance rule 3 concerns render
  loops; this is bookkeeping after a run and the existing code allocates the same way).
- **Priced, then measured in section 13:** O2's amplification. One cheap `CreateClosure` over an
  inner closure makes a later hold cost O(inner image). Left folds are quadratic (section 5.4). N0
  measures cells per closure and the time of a depth sweep, with the probe discipline of governance
  rule 3 (`tools/`, not hand timing).

### 6.7 The owner's S2 ruling, applied

`ShapeProject`'s ruling (`vql-shape-dispatch-design.md` §11.9): the owner accepted a cost bound that
failed on cycles at one scored case "on the condition that P2 charge one cycle per cell it copies,
as card H charges `ShapeHolds` one per rule read, so cycles reflect the copy work", built for both
paths so they stay comparable. The principle is that data-dependent copy work must be visible in the
run's cycles.

Nested capture is the analogous question with the opposite built answer: `captureClosure` and
`assembleClosure` are called `Uncharged` by settle and reclaim on purpose, because fuel they spent
would be taken from whatever reads the run's results (`held_closure.hpp`, the `WorkCharge` comment).
That is a ruling about *bookkeeping after a run*, and ShapeProject's was about *an opcode*. Nested
closures add no opcode, so the S2 condition does not bind. What changes is the amplification: a
query can now make one cheap closure whose hold is O(65,536) uncharged nodes. Options: leave it
(bounded by the node limit, which is what exists), or report the copied-node count with the settle
result so the cost is visible, or charge it to the query's cycle total after the release. **Not
decided here; Q3.** The recommendation is to leave it uncharged and have N0 publish the number,
since charging after the release would revive the "exhausted budget after the release would lose a
closure already read" problem the comment describes.

### 6.8 Format impact

None for N1 and N2. No `CompactOpNode` layout change, no `ops.nodes` or `store.tables` version
change, no fixture regeneration, no new dimension in `SystemDimensions` (a named dimension is minted
on first use as `d.vortex.held` is, `held_closure.cpp:509-513`). N3 adds a dimension by name. Only
O4 changes a format.

## 7. Owner preferences, checked against the recommendation

| preference                                   | how O2 stands                                                                                                                                                                                                                                                                                                           |
| -------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| references are cells and links, not integers | O2 does not add an integer reference: the image uses node indices (host data), and the assembled records are written by the existing `makeClosureValue`. The integer records themselves are `vortex-operand-references.md` stage 4, and O2 is indifferent to them. O3 adds a reference *cell* by design.                |
| single source                                | one capture walk (the existing `Capturer`), one assembler, one witness reader (`heldClosureStaleReason` over `arena.freshness`), one relocation map. The lens put stops being a second `Capturer` and becomes a node. No parallel table of "closures to move".                                                          |
| no sentinels outside IO                      | indices and edges are `std::optional<std::size_t>`, as the image already does (`held_closure.hpp` `HeldDataNode::pipeline`). *Found, not on this card:* `ApplyLens` fills its unused third actual with the cell number `0` when reading (`vortex_apply_lens.cpp:76-77`); harmless, but a number standing for "no cell". |
| solve with cells and dimensions, not packing | no bit is packed. The inner's witness is a box cell on the existing `d.vortex.held`; the per-capture witness of O3 is a rank of cells on a named dimension.                                                                                                                                                             |
| no ceilings users work around                | no depth ceiling; recursion avoided by construction, not bounded. The one existing node limit is made a setting (Q2). The per-VM closure counter is a finding to verify, not to accept (Q4).                                                                                                                            |
| core changes need separate approval          | section 9 lists each.                                                                                                                                                                                                                                                                                                   |

## 8. Recommendation, with cards

### N0. Pins, probe, no production code

- *Tests (new, `tests/xuzz/held_closure_test.cpp`).*
  1. Reading A is held: `\($a) \($b) $a + $b` returns a closure result that settles without
     retaining, and `$f(1)(2)` still answers 3 after the program is gone. (Pins the claim of section
     3 by running it.)
  1. Reading B is refused today with the existing message, and `reclaim` declines `Unmovable` while
     it is bound (pins section 1's cost, so N1 turns both into equalities).
  1. `closureValuesCreated_` after `n` reclaims of `k` held closures: whether the counter
     accumulates (Q4).
- *Probe (`tools/`, beside `layout-latency-probe.cpp`).* Cells per held closure (the `c` of 5.4);
  `captureClosure` and `assembleClosure` time against inner depth for a chain and a diamond; settle
  time for a left fold of `n` compositions.
- *Approvals.* None: tests and a tool.
- *Gate.* The numbers decide whether N2 and N3 are ever written.

### N1. The closure node (O2)

- *Change.* `held_closure.{hpp,cpp}` only: `Role::Closure`, `HeldClosureNode`, `capture()` and
  `fillData()` and `operandRole()` accept a closure value (a bindings record stays refused by name),
  `HeldLensPart::put` as a node index, the iterative cycle check, topological assembly with one box
  per closure, the node limit in one place.
- *Composes with `shapecapture`.* Add after `HeldGraphNode`; keep `roleOf`'s `static_assert` in step
  (`held_closure.cpp:27-34`). A shape used by outer and inner is one `HeldGraphNode` by the shared
  memo. The two branches both edit `HeldNode`, `Capturer::fill*` and `assembleOne`; merge
  `shapecapture` first.
- *Approval.* A1: a change to the held-closure image (the V6 core change class).
- *Tests.*
  1. `\($y) $f($y)` is held, retains nothing, and returns the same value and the same cycle count as
     the source closure (extends `held_closure_test.cpp:558`, which becomes an equality).
  1. Compose: `$compose($inc, $inc)` held, called after the program is gone.
  1. Diamond: a closure capturing two closures that capture one: the shared inner is one node (cell
     count), not two.
  1. A chain of 1,000 closures captures and assembles without host recursion (run under a stack
     limit the test sets, so recursion would fail the test).
  1. A forged cycle (a record rewritten to name its own root) is refused by name at capture and
     keeps the program.
  1. A stale inner (foreign reclaim, then mint over its number) refuses by name when applied from
     the outer's body and when captured; the outer's own box is still fresh in the first case.
  1. Lens: a lens whose get captures a closure; a closure capturing a lens, applied with `ApplyLens`
     after the program is gone (extends `vql_apply_lens_test.cpp`).
  1. Reclaim: a bound nested closure survives a collection renumbered, same result, same cycles
     (extends `held_closure_test.cpp:573`).
  1. Export and promote: a nested held closure exported, saved, loaded and run equals the live run;
     promoted, saved, loaded and run equals it (the C5 pattern, `opcode_roundtrip_test.cpp`).
  1. Operand closure constant (reading C) is held; a bindings-record operand is still refused by
     name.
  1. The node limit refuses at one image total including a lens put (today per callback).

### N2. Joint capture for sharing across roots (conditional on N0)

- *Change.* `captureClosure` takes a set of roots to one image with entry points; settle and reclaim
  build one image per pass.
- *Approval.* A2: `ProgramArea::settle` and `VQLEngine::reclaim` change.
- *Tests.* `$f` and the `$g` that captures it, both bound, share a node after a reclaim (cell count
  equal to the sum minus one inner); a chain of 200 left-folded compositions is linear in cells
  after two reclaims.
- *Only if* N0 shows duplication across roots that a user reaches.

### N3. Reference to an already-held inner (conditional on N0 and N2)

- *Change.* `HeldExternalClosure` node and the `d.vortex.uses` rank (reference cell and epoch box
  per shared inner), checked where the outer is applied.
- *Approval.* A3: a new dimension and an apply-time read in `ApplyClosure`.
- *Tests.* A 2,000-stage left fold succeeds where N1 refuses at the node limit; an external inner
  gone stale refuses by name; export and promote of a rank of references.
- *Only if* N0's fold probe shows the node limit is reachable by an ordinary composition.

### N4. Reference-cell closure records (O4)

Not a card of this note. It is `vortex-operand-references.md` §6.5 item 1 and §8 stage 4. This
note's dependency on it is one sentence: after it, `held_closure.cpp`'s `assembleOne` and `makeCopy`
write the records through the VM unchanged and N1's graph needs no edit. Approval A4 is that note's.

## 9. Approvals, in one list

| id  | what                                                                    | needed for | note                                                        |
| --- | ----------------------------------------------------------------------- | ---------- | ----------------------------------------------------------- |
| A0  | none: pins and a probe                                                  | N0         | tests and `tools/`                                          |
| A1  | the closure node in `HeldNode`, lens put as a node, the cycle check     | N1         | `held_closure.{hpp,cpp}` only; no opcode, no format         |
| A1b | the node limit as a `system://settings` entry                           | N1 (Q2)    | a `defaultSettingSpecs()` row; owner may prefer to leave it |
| A2  | joint capture in settle and reclaim                                     | N2         | changes the `captureClosure` signature and two drivers      |
| A3  | `d.vortex.uses` and an apply-time check                                 | N3         | a new dimension by name                                     |
| A4  | closure records as reference cells                                      | N4         | `vortex-operand-references.md`'s own approval; ops version  |
| A5  | resetting or scoping `closureValuesCreated_` if N0 shows it accumulates | Q4         | a change to `makeClosureValue`'s accounting                 |

## 10. Open questions for the owner

1. **Identity.** Is a held closure that captures another allowed to hold a *copy* (O2), losing
   identity with a separately bound original? It matches the existing "two captures of one source
   are two cells" ruling, and is observable only through a captured cell the body writes. If not, N2
   is mandatory, not conditional.
1. **The node limit.** Make `defaultHeldClosureNodeLimit` a settings entry (A1b), or leave the
   header constant? Either way, is "refuse at the limit, naming the cell" acceptable for a
   composition that reaches it, given N3 is the only cure?
1. **Charging.** Section 6.7: leave settle's copy uncharged, report the copied-node count, or charge
   it to the query's cycles after the release?
1. **The VM-lifetime counter.** Is `closureValuesCreated_` meant to be per VM lifetime? If the
   engine keeps one VM, reclaim spends from a 65,536 budget forever (section 2.3). N0 measures it;
   A5 if so.
1. **Recursion.** Is a closure that names itself by a captured reference wanted by any planned
   consumer (vlace `letrec` across a run)? If so it needs a post-hoc "write this reference" opcode,
   which is a core change this note does not propose.

## 11. Refused alternatives, in one place

- **Keep refusing and document it** (O0): leaves the program retained and reclaim pinned for any
  session that binds a composed lambda; the cost is a leak and a stop, not a message.
- **A tree of images** (O1): three unbounded host recursions and a depth ceiling invented to guard
  them.
- **Capturing a closure by number below the mark without a witness**: a number that is reused after
  a reclaim names another held closure whose own box is current and the outer runs it silently. This
  is the whole case for a per-capture witness in O3 and the reason each closure keeps its own box in
  O2.
- **A depth limit on nesting**: not needed under O2, and the owner rejects ceilings users work
  around.
- **A second move path in reclaim** that rewrites the outer's records after the inner moves (V6's
  refused alternative, `vql-shape-dispatch-design.md` §11.13): a second enumeration that must match
  capture's. Joint capture (N2) reuses the one walk instead.
- **Serialising the image into one cell**: V6's refused blob (§11.12); a body no cell-reading tool
  can see.
- **Flattening by lambda lifting** (O5), section 5.6.
- **Making `shapecapture`'s representation decide this one**: the two choices are independent. A
  closure minted in the program dies at the release, so it must be copied; a shape is copied for the
  same reason (`shapecapture`'s "by value" ruling). Where the inner is already held and below the
  mark, either could be shared (O3), and for shapes that is `shapecapture`'s to rule on.

## 12. Findings by reading, to be confirmed

1. Reading A (a body that creates a closure) is accepted by capture and untested.
1. Today a nested closure result leaves `reclaim` declining the arena (`Unmovable`, then
   `pinEverything`, `vql/reclaim.cpp:238-250`) for as long as it is bound.
1. `closureValuesCreated_` is assigned only on rollback (`vortex_closures.cpp:1229`).
1. The lens put is captured by a second `Capturer`, so the node limit is per callback
   (`held_closure.cpp:96-101`).
1. `collectProgramRelocations` already handles a graph of closures (section 6.3); the old "export
   refuses held closures" reason in `vql-shape-dispatch-design.md` §11.12 no longer applies.

## 13. N0 results: pins, the closure-value cap, and the measured numbers

Measured 2026-12-04 on `feature/vql-completion` at `6f5049f4` (shapecapture merged) with
`nested-closure-probe`, clang++ `-O3`, 31 timed repeats per figure and the median reported (the fold
rows use five), three full runs, the three agreeing within about 10 percent. Machine load at the
start of the runs: one-minute average 1.3 to 1.8 (the five- and fifteen-minute averages were still
decaying from about 13 to 21 after earlier builds). Capture and assembly each ran over a fresh VM,
outside any program area. The raw output is not committed; rerun the tool.

### 13.1 The pins

All in `HeldClosureVqlTest`, each asserting today's behaviour so a later card flips it on purpose:

- `PinCurryingABodyThatCreatesAClosureIsHeld`: reading A is held. `\($a) \($b) $a + $b` settles held
  with nothing retained, `let $h := $f(1); return $h(2)` answers 3 after the program is gone, and
  the partial application `$f(10)` is itself settled held and finishes with 5 to 15.
- `PinCapturingAClosureThatHoldsAClosureIsRefusedByName`: reading B keeps the program and the
  retained reason and `captureClosure` both say "nested closure".
- `PinANestedResultMakesReclaimDeclineAndPinsEverything`: **correction to sections 1 and 12.** The
  collection declines straight after the query and moves the floor to the top (everything below is
  pinned), but the reason is `LinkedFromOlderCell`, not `Unmovable`: the program is kept, so older
  session cells link into its cells. `Unmovable` is the answer for a held closure whose image cannot
  be read (`ReclaimDeclinesByNameWhenAHeldClosureCannotBeRead`), which is a different cause. The
  cost the note priced (a leak plus a stop on collection) is real and pinned; only the name moves.
- `PinTheClosureValueCapIsPerVmNotPerQueryOrProgram`: see 13.2.

### 13.2 Open question 4: `closureValuesCreated_`

It is a counter of the **VM**, not of the query, the program or the session. Nothing resets it but a
failed `CreateClosure`'s rollback. Every caller in the tree builds a VM per query (`QueryExecutor`
over `VortexVM vm(...)` in `vquery`, `VQLEngine::tryExecute`, `evaluatePath`), and
`VQLEngine::reclaim` borrows the running query's VM or makes a short-lived one of its own. So the
engine's own paths never accumulate: a hundred queries each on a fresh VM never meet the cap
(pinned, with the cap lowered to 64 for speed). A host that keeps one VM across queries spends two
per closure result (the `CreateClosure` and the settle's `assembleClosure`) and is refused with
"closure value creation limit exceeded" at **query 32,713** at the default 65,536 (6.2 s for the
loop); a new VM over the same arena starts again. Reclaim of `k` held closures spends `k` from the
VM it uses, which is the query's or its own, so it too is per VM. **Conclusion: not a session
ceiling today, so A5 is not needed**; it becomes one only if a long-lived shared VM is introduced,
and nested assembly (one value per inner closure) would halve the headroom per nesting level there.
The loop at the default cap stopped 56 queries short of 32,768; the unit pin at cap 64 is exact, so
a few values are spent elsewhere in a long session, which was not chased.

### 13.3 Cells per held closure (the `c` of section 5.4)

"nodes" is `HeldClosureImage::nodes` (copied cells that are not captures); "cells added" is what
`assembleClosure` adds to the arena (nodes, their links' endpoints, the descriptor, the root, the
witness box).

| closure                             | nodes | graph nodes | captures | cells added | capture (us) | assemble (us) |
| ----------------------------------- | ----: | ----------: | -------: | ----------: | -----------: | ------------: |
| `\($x) $x`                          |    17 |           0 |        0 |          57 |           42 |            22 |
| `\($x) $x + 1`                      |    28 |           0 |        0 |          83 |           44 |            25 |
| `\($x) $x + $k`                     |    38 |           0 |        1 |         110 |           52 |            32 |
| `\($a, $b) $a + $b`                 |    37 |           0 |        0 |         108 |           52 |            32 |
| `\($x) $x + 1 + 2`                  |    39 |           0 |        0 |         109 |           50 |            32 |
| `\($a) \($b) $a + $b` (currying)    |    59 |           0 |        0 |         173 |           71 |            45 |
| body applies a shape                |    23 |          14 |        0 |          50 |           38 |            50 |
| lens get + put (put image 28 nodes) |    17 |           0 |        0 |         141 |           82 |            44 |

So `c` is **17 to 59 nodes and 57 to 173 cells, 28 nodes and 83 cells for the plainest useful
closure**, not the 40 the note guessed in the middle of that range. About 3 cells per node, and
about 1.0 us to capture and 0.7 us to assemble per node, so about 1.7 us per node held.

**Effect of the landed `HeldGraphNode`.** The graph node serves shapes and paths only; no closure
here carries one except the shape row, where 14 of 23 nodes are graph nodes (the shape's cells
copied by value with their links) and the closure is the cheapest in cells (50) because the shape is
a compact record. It does not change `c` for an ordinary closure: those rows have 0 graph nodes and
equal the pre-merge numbers. It does change what a closure node must be: a nested inner closure that
itself applies a shape is a closure node whose own nodes include a graph subtree, so `c` for a
nested inner is `c_closure + 14` to `c_closure + the shape's size` per shape, and the memo in
section 7 must key on the source cell across both alternatives. The variant's fifth alternative is
the graph node; the closure node is the sixth, as the note's section 1 expected.

### 13.4 Capture and assembly against nesting depth

Today's legal nesting is a currying chain `\($v1) ... \($vd) $v1` (a body that creates a closure,
reading A):

| depth | nodes | cells added | capture (us) | assemble (us) |
| ----: | ----: | ----------: | -----------: | ------------: |
|     1 |    17 |          57 |           37 |            18 |
|     2 |    40 |         127 |           59 |            33 |
|     4 |    86 |         267 |          105 |            66 |
|     8 |   178 |         547 |          191 |           128 |
|    16 |   362 |       1,107 |          369 |           255 |
|    32 |   730 |       2,227 |          735 |           528 |

Linear: **23 nodes and 70 cells per level**, both times proportional to nodes. The lens put is the
other legal two-image shape and is one level deep by construction. **The compiler refuses a chain
deeper than 62** (`frame eligibility AST depth budget exhausted`), so syntax cannot reach the node
limit: 62 levels is about 1,450 nodes, 2 percent of 65,536. The node limit is reached only by
run-time composition (a fold), which does not exist yet; at 23 nodes per level a single image
reaches it at about 2,850 levels and at 28 nodes per composition at about 2,340 compositions.

### 13.5 The left fold

Without the nested change a fold cannot be written, so the probe simulates its copy: for `i = 1..n`
it holds the closure that nests `i` levels, as settle would if each composition were a query. Nodes
copied match the predicted `b*n + c*n(n-1)/2` exactly (b = 17, c = 23):

| n (compositions) | nodes copied | capture + assemble (ms) |
| ---------------: | -----------: | ----------------------: |
|               10 |        1,205 |                     2.3 |
|               20 |        4,710 |                     8.3 |
|               40 |       18,620 |                      32 |
|               60 |       41,730 |                      72 |

The quadratic is confirmed in nodes and in time (1.7 us per node, 1.7 ms per composition at n = 60).
Extrapolated with the plain closure's c = 28 nodes: a fold of 100 held step by step copies about
141,000 nodes (about 0.24 s), 1,000 about 14 million (about 24 s), and one hold at depth 1,000 is
28,000 nodes (about 48 ms). The ceiling for one image is about 2,340 compositions.

### 13.6 Which of N2 and N3 the numbers justify

The owner's rulings after N0 was written: a captured inner closure stays the same closure unless the
numbers show N2 is blocked, and the lifetime of `closureValuesCreated_` is the owner's to decide
from section 13.2. Read against the numbers:

- **Nothing blocks N2.** Joint capture of a set of roots is one walk of the union of their images:
  linear in nodes, about 1.7 us per node, the same walk settle and reclaim do now, with the
  node-limit refusal unchanged. The measured sizes (a held closure is 17 to 59 nodes; a fold of 100
  is about 2,800 nodes in one image, 4 percent of the limit) leave plenty of room. So identity
  preservation is **required, not conditional**: N2 is the card that keeps a bound `$f` and the
  inner of `$g` one closure across a reclaim, and the numbers do not argue for copying instead.
- **N3 is what keeps identity at the first capture.** O2 copies an inner that was held by an earlier
  query, which is two closures from that moment; only a reference to the held root (N3, with N2's
  joint capture so reclaim moves both together) keeps one. The numbers do not decide N3 on cost,
  because the copy is cheap and the node limit is far; they decide it on the owner's identity ruling
  alone. Its only cost argument is that it avoids the quadratic re-hold of a fold kept step by step
  (about 0.24 s for a fold of 100, 24 s for 1,000, 1.7 us per node), which an ordinary composition
  does not reach.
- **Without the identity ruling** the numbers would justify neither: the node limit needs about
  2,340 compositions in one closure, and the quadratic cost is paid only by a user who keeps every
  intermediate of a long fold bound. That is the case this section was asked to settle: N2 and N3
  are not justified by cost, and are justified by identity.
- **N1 stands**, with the node-limit refusal naming the cell. For Q3 (charging) the number is 1.7 us
  per node held, about 48 ms for a 1,000-deep nest, uncharged today and bounded by the 65,536-node
  limit at about 110 ms.

### 13.7 For the owner's decision on the counter

**Decided and built (2026-12-08, A5, option 3):** the counter and its cap are the program's, not the
VM's. See section 14.6. The paragraph below is the question as it stood.

What the numbers establish about `closureValuesCreated_` (13.2), without choosing: it is a field of
`VortexVM`; every shipped caller makes a VM per query and `reclaim` makes or borrows one, so it is
effectively per query today and no session meets it; a host that keeps one VM meets it at 32,713
closure results; the only reset is a failed `CreateClosure`'s rollback. Choices the numbers leave
open: keep it per VM and document it; reset it where a program area is released; or scope it to a
program (the cap's own purpose, bounding one program's closure creation). Nested assembly spends one
value per inner closure, so under a shared VM it would cut the 32,713 by the nesting depth.

## 14. N1 built: the closure node, with A5

Built 2026-12-08 on branch `n1nested` from `feature/vql-completion` at `30e2cd78`, on the owner's
approvals A1, A1b and A5 (option 3 of 13.7), with the rulings that a captured closure keeps its
identity within one image, that cycles are refused by name, that settle's capture and assembly are
not charged to the query, and that no depth ceiling exists. No opcode, dimension or format changed:
`CompactOpNode`, `ops.nodes` and `store.tables` are as they were, so no fixture was regenerated.

### 14.1 The design as built

`vortex/held_closure.{hpp,cpp}`, as section 5.3 specified, with these particulars.

- **`HeldClosureNode`** is the sixth alternative of `HeldNode`, after `HeldGraphNode` (`roleOf`'s
  `static_assert` is in step). It holds `descriptor`, `captures` (node indices per stream) and an
  optional `lens`. The plan's `witnessed` flag was dropped: every closure node is assembled with a
  box, so a flag would only ever be true.
- **One memo, both kinds.** `discover(cell, Role::Closure)` keys the one `memo_` by source cell, so
  a cell used as a closure and as anything else is refused by the existing role check, and a closure
  captured twice, or by two others, is one node. `capture()` and `operandRole()` route a closure
  value to `closureNode()`; a bindings record is still refused by name ("is a bindings record or
  another runtime object").
- **One reader of a closure's records.** `readClosure()` serves the image's root and every nested
  node: the stale check (`heldClosureStaleReason`, so an inner stale number refuses by the same
  words), the descriptor, each captured stream and the lens put. The root stays the image's own
  fields (`descriptor`, `captures`, `lens`) and is not a node.
- **The lens put is a node.** `HeldLensPart::put` is `std::optional<std::size_t>`, a closure node of
  the same image. The `shared_ptr` image, the second `Capturer` and the per-callback limit are gone;
  the node limit is one total.
- **Cycles.** After the walk, `orderClosures()` runs an iterative white, grey, black pass over the
  closure nodes (captured closures and the lens put are the edges), starting from the root's
  children and then every closure node by index, so a closure only an instruction's operand names is
  covered. A grey node met again is refused: "closure N captures itself through closure M". It runs
  only when the image has a closure node, so the common image pays nothing, and it runs at capture,
  so settle keeps its program. A forged cycle through the image's own root shows as a cycle among
  nodes (the root is copied once as a node and met again).
- **Inner first.** The pass's post-order is `HeldClosureImage::closureOrder`. `assembleOne` makes
  data, graph, instruction and frame cells, then descriptors, then each closure node in that order
  through `closureOver()` (the one writer of a closure value, its witness box and a lens record),
  then the instruction wiring that may name a closure operand, then the root through the same
  `closureOver()`. Assembly refuses a malformed order by name.
- **Stack safety.** There is no recursion anywhere: `drain()` is an index loop, `orderClosures()`
  keeps its own stack in a vector, assembly is loops over the node vector, and the image holds
  vectors only, so its destructor is flat. No depth ceiling was added.
- **Cost on the non-nested path.** None added to `ApplyClosure` or `CheckClosureCall`. Capture of a
  closure with no nested closure adds one empty-map test.

### 14.2 The setting (A1b)

`vql.held_closure.max_nodes`, integer, unit cells, default 65,536 (`defaultHeldClosureNodeLimit`,
now in `vortex/held_closure_limits.hpp` so settings and VQL limits name the one constant). It is a
`defaultSettingSpecs()` row in `system_docs.cpp` whose notes give role, unit, default and the
refusal, and a name in `settings::kVqlHeldClosureMaxNodes`. `VortexHostConfig::fromStore` reads it
live into `ShapeLimits::heldClosureNodes`, like `vql.reclaim.trigger_cells` (a value of zero or less
is ignored); `ProgramArea::settle` takes it from the query's limits and `VQLEngine::reclaim` from
the session's, so the header constant survives only as the fallback. A store written before the row
existed has no such setting and reads the default; `systemStoreIndex` needed no change because no
format changed.

### 14.3 The pins flipped, deliberately

- `PinCapturingAClosureThatHoldsAClosureIsRefusedByName` became
  `CapturingAClosureThatHoldsAClosureIsHeldAndEqual`: reading B settles held with nothing retained,
  returns the value the live program returns, and a second call costs the same cycles as the first.
- `PinANestedResultMakesReclaimDeclineAndPinsEverything` became
  `ANestedResultNoLongerPinsTheCollection`: the collection succeeds straight after the query and the
  floor does not jump to the top.
- `ANestedClosureIsRefusedByNameAndTheProgramIsKept` became `ANestedClosureIsHeldAndTheProgram`
  `IsReleased`; the lens test that expected "nested closure" now holds the lens and applies it; the
  "is a runtime object" refusal in `EachRefusedCaptureRefusesByName` now holds a captured closure
  and refuses a bindings record by name.
- `PinCurryingABodyThatCreatesAClosureIsHeld` is kept as it was.
- `PinTheClosureValueCapIsPerVmNotPerQueryOrProgram` became `TheClosureValueCapIsPerProgramNotPerVm`
  (14.6).

### 14.4 The tests

In `tests/xuzz/nested_closure_test.cpp` (VM level, so chains can pass the compiler's currying budget
of 62) and `held_closure_test.cpp` and `vql_apply_lens_test.cpp` (VQL):

- held and equal in value and cycles; compose (`$compose($inc, $inc)`) called after the program;
- a shared inner is one node (a diamond has three closure nodes, not four, and both copies of the
  sides name one copy of the inner);
- a chain of 1,000 nested closures captured, assembled and destroyed on a thread with a 128 KiB
  stack, every level with its own witness, the result applying equal to the source;
- a forged cycle (an environment record rewritten to name its own root, directly and through another
  closure) is refused by name and leaves the arena untouched;
- a stale inner (its box made to record another epoch, standing for a foreign reclaim) refuses by
  name when applied from the outer's body, while the outer's own box is fresh, and when captured;
- lens: a lens whose get captures a closure is held and applied after its program; a captured lens
  keeps its record and put, each with a witness; the lens put counts toward one node limit;
- reclaim: a bound nested closure survives two collections renumbered with the same result and the
  same cycles;
- export, save, load and run, and promote, save, load and run, of a program applying a nested held
  closure, both equal to the live run;
- a closure constant as an instruction operand is held; a bindings record operand is refused;
- the node limit as one total, and the setting seeded, read live from a store, honoured by settle
  (retained by name at a limit of 40) and ignored at zero.

### 14.5 Numbers, before and after

Before is section 13 (N0, `6f5049f4`, load one-minute 1.3 to 1.8). After is
`nested-closure-probe --repeats 31` on this branch, clang++ `-O3`, medians of 31, one-minute load
5.3 falling to 4.5 while it ran (other builds were in progress, so absolute times carry that noise,
about 10 percent run to run). Rows that do not nest are unchanged in nodes and cells and equal in
time within the noise:

| row                                        | nodes before | nodes after | capture us before | capture us after | assemble us before | assemble us after |
| ------------------------------------------ | -----------: | ----------: | ----------------: | ---------------: | -----------------: | ----------------: |
| `\($x) $x`                                 |           17 |          17 |                42 |               41 |                 22 |                23 |
| `\($x) $x + 1`                             |           28 |          28 |                44 |               48 |                 25 |                28 |
| currying depth 32                          |          730 |         730 |               735 |              730 |                528 |               511 |
| lens get plus put (put was a second image) |        17+28 |          46 |                82 |               66 |                 44 |                42 |

What N1 adds, with no before because it was refused:

| case                           | nodes | cells added | capture | assemble |
| ------------------------------ | ----: | ----------: | ------: | -------: |
| real nested chain, depth 1     |    92 |         253 |  102 us |    70 us |
| depth 8                        |   540 |       1,443 |  497 us |   345 us |
| depth 32                       | 2,076 |       5,523 | 1.86 ms |  1.42 ms |
| depth 128                      | 8,220 |      21,843 | 8.00 ms |  5.94 ms |
| 1,000 nested (VM-level, tests) |     - |           - |       - |        - |

A real nest is 64 nodes and 170 cells per level (the closure applying the previous one, with its
descriptor, frame and body), linear in depth, at the same 1.7 to 1.9 us per node; one image reaches
the 65,536-node limit at about 1,020 such levels. The real left fold (each step a query whose result
captures the previous held result, compile and settle included) copies the whole chain at every
step: 10 steps 3,800 nodes, 20 steps 14,000, 40 steps 53,600, 80 steps 209,600 nodes in 0.97 s. The
quadratic of section 13.5 is therefore real for the composition users can now write; it is N2's and
N3's case, and the owner's identity ruling is what justifies them, as 13.6 said.

### 14.6 A5: the closure-creation cap is a program's

Owner ruling 2026-12-08, option 3 of 13.7. `VortexVM::ClosureSpend` (values and environment cells),
`closureSpend()`, `restoreClosureSpend()` and `beginProgram()` (both chain).
`QueryExecutor::execute` begins a program, so a host that keeps one VM across queries never
accumulates: the probe ran 40,000 queries on one VM, never refused (before: refused at query
32,713). `assembleClosure` with `WorkCharge::Uncharged`, which is what settle and reclaim ask for,
puts the count aside and restores it, so engine bookkeeping, nested assembly included, spends no
program's budget and is not refused by a program that spent its whole cap. A direct, charged
assembly spends as a caller's own work. One program creating more than the cap is still refused by
name ("closure value creation limit exceeded"). Tests: `TheClosureValueCapIsPerProgramNotPerVm` (a
VM across 256 programs, each spending exactly one),
`OneProgramIsRefusedByNameAtTheCapAndANewOneIsNot`, `SettleAndReclaimAssembliesSpendNothing` and
`AReclaimOnTheRunningVmSpendsNothing`. Other hosts that run several programs on one VM (vpl,
vprolog) may call `beginProgram()` at their own boundary; none was changed.

### 14.7 Not done here

N2 (joint capture across roots) was built the same day (section 15). N3 (a reference to an
already-held inner closure) is a separate card needing its own approval: until then a closure held
by an earlier query and captured by a later one is copied. Section 10's questions 1, 2, 3, 4 and 5
are answered by the rulings above: copy within one image with N2 and N3 to follow, the limit a
setting, settle uncharged, the counter a program's, and self-reference refused by name.

## 15. N2 built: joint capture across roots

Built 2026-12-08 on branch `n2joint` from `feature/vql-completion` at `93b4a209`, on the owner's
approval A2. The ruling it implements: a captured inner closure stays the same closure. No opcode,
dimension or format changed (no fixture regenerated).

### 15.1 The design as built

- **One capture, many roots.** `captureClosures(vm, roots, nodeLimit, charge)` walks every root
  through the one `memo_` of N1, so a closure two roots share, or one root captures from another, is
  one node, and `assembleClosures(vm, image)` gives every root the same cell for it. The single root
  functions `captureClosure` and `assembleClosure` are thin callers of these (a one-root image), so
  there is one capture path and one reader (`readClosure`).
- **A root is a node.** `HeldClosureImage` lost its `descriptor`, `captures` and `lens` fields; it
  is `nodes`, `roots` (the closure node of each accepted root) and `closureOrder`. This is what lets
  the `$g` that captured `$f` find `$f`'s node when `$f` is itself a root, and it makes the forged
  self-capture through a root an ordinary cycle among nodes. The price is one node per root in the
  count (`\($x) $x` is 18 nodes where it was 17); the root was always assembled, the image just did
  not count it.
- **Roots refuse one by one.** `captureClosures` returns the image plus, per root, its position in
  `image.roots` or the refusal (`JointCapture::perRoot`, `std::expected`). A refused root is rolled
  back alone: the nodes it was first to discover, their memo entries, colours and place in the order
  leave with it, so the others stay held. Reclaim needs this (a root that cannot be read stays a
  root and the collection declines on it by name, as before); settle keeps its rule that any refusal
  retains the program, now by reading `perRoot`.
- **The cycle pass is incremental.** `orderNewClosures` extends the inner-first order after each
  root's walk, over the new closure nodes only: nodes of earlier roots are already black and cannot
  name a later node. Still iterative, still refusing "closure N captures itself through closure M".
- **Callers.** `ProgramArea::settle` collects every live closure root and captures them once;
  `VQLEngine::reclaim` offers every held root once and drops from the roots those that were
  captured. Both assemble once with `WorkCharge::Uncharged` and map each root to its cell by its
  position (the `replacements` and `heldMoved` maps are unchanged). Settle and reclaim still spend
  nothing of the program's closure cap and no query fuel.
- **Below the floor.** Unchanged and not N2's: a root below the identity floor is not offered, so a
  movable root that captures it still copies it. That is N3's case (a reference to a closure that is
  not in this image); the memo is the hook, since a node could later be "the held cell at this
  number" instead of a copy.

### 15.2 The node limit

`vql.held_closure.max_nodes` applies **to each root, counting the nodes that root adds beyond what
earlier roots of the same capture already hold**, not to the whole joint image. Reasons:

- The limit exists to bound one closure's walk and one atomic assembly (section 6.5). A closure that
  N1 held alone is never refused by being captured beside others, because a root's added nodes are
  at most its own image: joint capture refuses nothing N1 accepted. A per-capture total would turn a
  query that binds many modest closures into one retained program once their sum passed 65,536 nodes
  (about 2,300 plain closures), a regression with no change to any closure.
- A root that does exceed it is refused by name ("closure image exceeds its limit of N cells") and
  rolled back; the other roots are held.
- Memory is bounded by roots times the limit, the same bound the per-root N1 images had in total;
  sharing only lowers it.
- The setting is still read live into `ShapeLimits::heldClosureNodes` by settle and reclaim; no new
  setting. Test: `JointCaptureTest.TheNodeLimitIsEachRootsOwnAndCountsOnlyWhatItAdds`.

### 15.3 The tests

Failing before the change (run on the N1 tree, recorded in the progress log): the VQL cases below,
each of which showed `$g`'s inner closure was a different cell from `$f`.

- `HeldClosureVqlTest.JointSettleKeepsABoundClosureAndItsCapturerOneClosure`: `$f` and a `$g`
  capturing `$f`, both bound and held in one settle. `$g`'s captured closure is `$f`'s own cell, and
  a write through the cell `$f` captured is read through `$g`. Before: `$g`'s inner is another cell
  (and the write is not seen).
- `JointReclaimKeepsThemOneClosureTwice`: the same after two reclaims (the closures moved, and still
  apply to the same answer). Before: not one closure after either.
- `ABoundLeftFoldIsHeldInLinearCells`: the real left fold with every intermediate bound leaves 4
  times the cells for 4 times the steps, not 14 times (10,264 cells at 10 steps and 142,804 at 40
  before).
- VM level (`JointCaptureTest` in `nested_closure_test.cpp`): a root and its capturer are one
  closure; a diamond across two roots is one held inner and smaller than the sum of the two alone;
  every link of a 40-chain as a root costs the longest image, not the sum; a refused root leaves the
  others held; the node limit is each root's; a cycle through a root is refused by name for that
  root alone.
- Kept and passing: export and promote round trips, the 1,000-chain on a 128 KiB stack, the lens,
  reclaim and settle cases of N1, the A5 spend cases.

### 15.4 Numbers

`nested-closure-probe --repeats 31` (new section "bound left fold": one query binding every
intermediate, `return $cn`, compile, run and settle included). Before is the N1 tree, run at
one-minute load 37; after is this tree at load about 10 (the machine was never idle, so times carry
that noise, cells do not):

| n (intermediates bound) | cells left before | cells left after | seconds before | seconds after |
| ----------------------: | ----------------: | ---------------: | -------------: | ------------: |
|                      10 |            10,264 |            1,784 |          0.019 |         0.003 |
|                      20 |            37,444 |            3,484 |          0.104 |         0.006 |
|                      40 |           142,804 |            6,884 |          0.430 |         0.013 |
|                      80 |           557,524 |           13,684 |          1.961 |         0.030 |
|                     160 |         2,202,964 |           27,284 |          8.731 |         0.080 |

After is exactly 170 cells per step (linear); before is quadratic. The rows that do not nest keep
their cells; their node counts rose by one for the root (identity 17 to 18, increment 28 to 29). The
step-by-step fold of 13.5 (each step its own query capturing the previous query's held result) is
unchanged by N2, since that closure was held by an earlier query: it is N3's case.

### 15.5 Not done here

N3 and the `d.vortex.uses` dimension: built, section 16.

## 16. N3 built: a reference to an already-held inner closure

Built 2026-12-09 on branch `n3uses` from `feature/vql-completion` at `a90fddb3`, on the owner's
approval A3. The ruling it implements: a captured inner closure stays the same closure, across
queries as well as within a settle or a reclaim. No opcode and no `CompactOpNode` or store format
changed; the new dimension is named by text, as `d.vortex.held` is (section 16.7).

### 16.1 The design as built

- **A node that names, not copies.** `HeldExternalClosure { cell, epoch }` is the seventh
  alternative of `HeldNode`. It is the one node that holds a cell number, which section 5.4 priced
  as the cost of O3, and it holds the epoch that number was taken in beside it
  (`ArenaManifold::epochOfCell`). It is memoised by source cell with the others (`Role::External`),
  is a leaf of the closure graph (`closureChildren` lists closure nodes only, so no walk, colouring
  or ordering goes through it) and needs no fill.
- **When a captured closure is referenced.** `Capturer::referenceTo`, called from `closureNode()`
  (so only a captured closure, the one path that already refused a bindings record) answers a
  reference when all of these hold, and a copy otherwise:
  1. the capture was given `referableBelow`, the dense cell count under which the arena keeps a cell
     in place: settle passes its mark's count (`mark_.cellCount`, what its own `olderThanProgram`
     tests) and reclaim passes `movableFrom`, the floor `arena().reclaim` does not move cells below.
     The default (nullopt) is N1's and N2's behaviour, so every earlier caller and test is
     unchanged;
  1. the cell is below it, or is a cell of the base (`denseOf` is nullopt: it never moves);
  1. it is not one of this capture's roots (a root is copied, and a closure that is also a root is
     the one node both name, as in N2);
  1. it is a held closure whose witness holds, or a base cell
     (`ArenaManifold::freshness(cell, box) == Fresh`, the one reader). A held closure whose witness
     does not hold is refused by name, with the words `heldClosureStaleReason` already uses. An
     arena cell with no witness (a closure a retained program made) is **copied as before**: nothing
     can tell it from a reused number, which is exactly what section 11 refused.
- **Assembly.** An external node's cell is its source cell; assembly first checks
  `witnessHolds(cell, epoch)` and refuses by name ("was held when this image was read, and the arena
  now reports another epoch") before any cell is made, so an image can never be built over a number
  that moved between capture and assembly. `closureOver()`, the one writer of a closure value,
  writes the record naming the held closure through `makeClosureValue` as for any capture (the
  record is the number itself, which is what makes it the same closure), then files the reference.
- **The `d.vortex.uses` rank.** From the closure's root, a rank of alternating cells: a reference
  cell (`OpHandle`, `VortexCore::setReference`) naming the held closure, then the scalar box holding
  that closure's epoch (`mintWitness`), then the next reference cell. The reference cell is the cell
  form of the number the record holds, which is what export and promote already relocate (16.4); the
  box is its witness for this holder, because the holder's own `d.vortex.held` box witnesses the
  holder's number, not the one it captured. Two alternate cells on one rank were chosen over a box
  on `d.vortex.held` from the reference cell because export's stale loop reads that dimension on
  every cell and would take a reference cell for a held root.
- **The apply-time check.** `heldClosureStaleReason`, which `ApplyClosure`, `CheckClosureCall` and
  `ApplyLens` already call, walks the rank after its own box checks out and refuses the first
  reference whose number no longer names the cell it was taken for. The walk is uncharged (it is a
  read, as the box read is), and bounded by the arena's cell count so a ring forged into the rank
  ends in a refusal, not a hang. A plain closure, or a held one without references, pays one
  `findDimension` and no link read (the dimension exists in every arena that ever held a closure, so
  it is a lookup and a missing link). Because each closure checks only the references it names, a
  chain of held closures is checked one level per apply, as each is applied from a body by its own
  handle, never recursively.

### 16.2 What keeps a referenced closure alive, and what happens when it is released

- **Settle.** The release truncates the arena above the program's mark only. A referenced closure is
  below the mark by the rule above, so nothing the release does can reach it, and the epoch the
  image recorded is the one it has afterwards.
- **Reclaim.** `arena().reclaim` keeps every cell below `max(pinned, identityFloor)` in place with
  its epoch, and a reference is only made to a cell below `movableFrom` (the same value), so it
  survives and keeps its number. A held closure at or above it moves: it is captured, in the same
  image, as a node beside its capturers (joint capture, N2), so the references to it become one
  copied node and the identity within the image is N2's. Nothing below the floor can name a cell
  above it: a closure is assembled after every closure it captures, so a holder's number is always
  higher than a referenced closure's. Reclaim therefore needs no change beyond passing the floor,
  and it never rewrites a record after a move, which is the second enumeration V6 refused.
- **Released.** A closure is released only by something that collects under the floor, a collection
  not made through `VQLEngine::reclaim` (the arena's own `reclaim` called directly, or any other
  truncation). Its number is then either gone (`NoCell`) or reused with a later epoch (`Released`).
  Either way the holder's check names it: "held closure N is stale: the closure it captured at cell
  M is Released". It is refused where it is applied, where it is exported (the stale loop of
  `collectProgramRelocations` calls the same function for every held root) and where it is captured
  again (`captureClosure` of the holder, through `readClosure`). The refusal is by name and never a
  wrong answer; the holder is not repaired, since its record names a number that may belong to
  another closure now.

### 16.3 The node limit

An external node is one node. A closure captured by reference adds one to its holder's count, not
its own nodes: the inner's cells are not copied, so the limit, which exists to bound a walk and an
atomic assembly, has nothing to count. A fold of any length therefore never reaches
`vql.held_closure.max_nodes` by composition through queries (a step's image is a handful of nodes),
which is the cure for the refusal section 5.4 priced at about 1,600 compositions. The limit is
unchanged for a closure copied.

### 16.4 Export and promote through the one relocation map

No change to `collectProgramRelocations`, and none to promote:

- the holder's record names the held closure's cell as an `Int64` record, a `(record, target)` pair
  from `closureValue()`'s `referenceCells`, exactly as when the capture was a plain cell, and the
  held closure's own cells are in the arena and are exported with it (an export writes the whole
  arena, held closures included);
- the rank's reference cell is an arena-wide `OpHandle` cell, relocated by what it names with the
  shape and path boxes (`referenceHolders`), which promote also maps;
- the box is an `Int64` epoch, an integer export leaves alone, as it does the `d.vortex.held` box: a
  loaded arena's cells are base cells, fresh by definition, so the reference stays fresh through a
  reload with no re-mint, as C5 found for a held closure's own box.

The round trips are tests (16.6): a program applying the second query's closure is exported, saved,
loaded and run, and promoted, saved, loaded and run, and each equals the live run.

### 16.5 Cycles across queries

An honest cycle is impossible: a reference is only made to a cell below the holder (16.2), and a
closure is assembled after what it names. A forged one is handled where it can occur:

- **Capture.** An external node is a leaf: nothing is walked through it, so a ring among held
  closures below the floor is not followed and needs no colouring. The cycle pass of N1 still covers
  every closure copied, and refuses a copied closure that captures itself by name. A closure that
  captures itself while above the floor is copied and so is caught as before, not referenced.
- **Run time.** Two held closures forged to name each other are a program that recurses; it is
  bounded by the fuel and the call depth like any recursion, not a host-stack question.
- **The rank.** A ring forged into a closure's `d.vortex.uses` rank is refused by name when the
  closure is checked.

### 16.6 The tests

Failing before the change, on the N2 tree (progress log):
`AcrossQueriesACapturedHeldClosureIsTheSameClosure` ($g's inner is another cell than $f, and a write
through the captured cell is not seen), `ReclaimTwiceKeepsAcrossQueryIdentity` (not one closure
after the first reclaim, nor the second) and `AStepByStepFoldIsHeldInLinearCells` (a step left 253
cells, step 40 left 6,883).

- `HeldClosureVqlTest`: identity across two queries and after two reclaims (a write through `$f`'s
  captured cell is read through `$g`); a step-by-step fold of 40 queries leaves the same cells per
  step and still answers.
- `HeldReferenceTest` (VM level, in `nested_closure_test.cpp`): a captured held closure is
  referenced (the holder's capture is the held cell, the image has one external node and is smaller
  than the copy, a write through the captured cell is seen through both, the call equals the
  source's); a closure at or above the floor and one with no witness are copied; a reference whose
  epoch no longer holds refuses by name when applied, when captured and (the same function) when
  exported; an image whose reference changed epoch between capture and assembly is refused by name;
  a chain of 300 held steps has an image of the same size at every step.
- `NestedClosureCrossQueryTest`: export, save, load, run and promote, save, load, run of a program
  applying the closure of a second query that captured the first's held result, each equal to the
  live run.
- Kept and passing: the N0 pins, the N1 and N2 tests, the 1,000-chain on a 128 KiB stack, the lens
  cases, reclaim and settle cases and the A5 spend cases. One count moved by design:
  `AQueryResultThatIsAClosureIsHeldNotRetained` expects two dimensions named once, since
  `d.vortex.uses` is named with `d.vortex.held` (16.7).

### 16.7 Format, and a dimension named once

No `CompactOpNode` layout, `ops.nodes` or `store.tables` change, no version bump and no fixture
regeneration: the dimension is a name written as a cell on `d.dims` on first use, as `d.vortex.held`
is, and no committed fixture holds a held closure. (`slotrefs` bumps `opsSegmentFormatVersion`
independently; this card takes no number.) `d.vortex.uses` is named in `assembleClosures` together
with `d.vortex.held` and not on the first reference, because naming writes the `d.dims` tail, an
older cell: the first collection after a naming declines once and pins what is below, and naming on
a later query's first reference would cost a session a second such pin in the middle of its cells
(found when the first version of the reclaim test declined with `LinkedFromOlderCell` on the new
dimension's cell). The price is one `d.dims` cell per arena that holds any closure.

### 16.8 Numbers

`nested-closure-probe --repeats 31`, clang++ `-O3`. The real left fold section (each step its own
query whose result captures the previous held result) now also prints the cells each step leaves.
Before is the N2 tree at one-minute load 27 to 23; after is this tree at load 7 (the machine was
never idle, so times carry that noise and the cells do not):

| n (steps) | last step cells before | last step cells after | seconds before | seconds after |
| --------: | ---------------------: | --------------------: | -------------: | ------------: |
|        10 |                  1,783 |                   172 |          0.014 |         0.008 |
|        20 |                  3,483 |                   172 |          0.049 |         0.022 |
|        40 |                  6,883 |                   172 |          0.199 |         0.069 |
|        80 |                 13,683 |                   172 |          0.904 |         0.237 |

Before, a step copied the whole chain, so what one step left grew by 170 cells per link and a fold
was quadratic (209,680 nodes copied at 80 steps); after, every step leaves 172 cells (one closure
and its reference), the whole fold is 172 cells per step, and the time is linear. The bound fold of
section 15.4 is unchanged (27,285 cells at 160). The `nodes_copied` and `final_image_nodes` columns
of that probe section are the copy simulation of section 13.5, taken without a floor, and are
unchanged by design; `cells_added` and `last_step_cells` are the measure of the built behaviour.

### 16.9 Not done here

- An **operand** that is a closure constant (reading C) is still copied: its owner would have to be
  worked out from the frame and descriptor a body belongs to, and no consumer holds one across
  queries. A capture, which is what a VQL lambda makes, is referenced.
- A **lens put** is a node of its get's image and is copied (a put named by a held lens record keeps
  its own witness); a lens captured by a closure is a closure and is referenced like any.
- A held closure that is **not below the floor** is copied, so a reference never has to be rewritten
  by a move. Raising a reference across a move would be the second enumeration V6 refused.
