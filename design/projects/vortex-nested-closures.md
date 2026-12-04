# Nested closures: a held closure that holds another closure

Status: research and design only, written 2026-12-04 at the owner's request. Nothing was built and
nothing was run: the only build in the checkouts is from 2026-11-20, so every behavioural claim
below is **read from the code, not observed**, and says so where it matters. Branch `nestedclosures`
from `feature/vql-completion` at `b10b3954`. Paths are under `apps/common/xanadu/` unless they say
otherwise; line numbers are at that commit. Where a claim rests on the concurrent `shapecapture`
branch (tip `60d73f56`, local only when this was written) it says so.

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
  name (`Unmovable`, `vql/reclaim.cpp:233-250`) and pins everything. The refusal is a leak plus a
  stop on collection, not only a missing feature.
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
  cumulative ceiling a session meets; **not verified** (section 10, Q4). Nested assembly multiplies
  the spend by the number of inner closures.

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
  **unmeasured**), and `n` references by reference. With the node limit at 65,536 and, for example,
  `c = 40`, a chain deeper than about 1,600 is refused in O2, and 1,600 compositions is where a user
  who folds a list of functions finds the limit.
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
- **Priced, not measured:** O2's amplification. One cheap `CreateClosure` over an inner closure
  makes a later hold cost O(inner image). Left folds are quadratic (section 5.4). N0 measures cells
  per closure and the time of a depth sweep, with the probe discipline of governance rule 3
  (`tools/`, not hand timing).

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
