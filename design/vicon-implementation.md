# vicon implementation contract

Working contract for the staged implementation of
[`vicon-goal-directed-language.md`](vicon-goal-directed-language.md). It pins the emission idioms,
file layout, and public interfaces so the pieces can be built in parallel without design drift.
Where this file and the spec disagree, the spec wins on semantics and this file wins on concrete
mechanism — it exists because the spec names constructs but not opcode graphs.

## File layout (§8.2 of the spec)

```
apps/common/xanadu/vicon/
  token.hpp          lexer.{hpp,cpp}
  ast.hpp            parser.{hpp,cpp}
  compiler.{hpp,cpp} driver.{hpp,cpp}
apps/vicon/main.cpp      // REPL + batch runner, mirrors apps/vprolog/main.cpp
apps/viconc/main.cpp     // standalone compiler, mirrors apps/vlacec
tests/xudu/vicon_{lexer,parser,compiler,driver,e2e}_test.cpp
```

`apps/common/xanadu` and `tests/xudu` are glob-picked by the Makefile; only the two new app targets
need explicit rules.

## Runtime model

A compiled program is a graph of opcode cells chained on `+d.spin`, executed by one cursor
(`VortexVM::spawnCursor`). Every expression is a generator:

- **Producing** = writing the result into a designated result cell and jumping to a shared `Halt`
  opcode (`haltOp`). `VortexVM::run` stops when the cursor PC reaches a `Halt` without executing it
  — that *is* Icon's suspension.
- **Resuming** = `vm.backtrack(cursor)`: pops the top `ChoicePoint`, `release()`s its `Mark`, and
  lands the PC on `altOp`. The generator's `altOp` produces the next result and reaches `haltOp`
  again.
- **Failing** = `backtrack` finds no choice point and the VM's `#Fail` returns `!success`; the
  driver reports `std::nullopt`.

The driver boundary is the only place results leave the machine; inside a run, backtracking consumes
nested generators inline. `Driver::resume()` is therefore roughly
`vm.setCursorOpcode(cursor, failOp); vm.run(cursor)` and read the result cell on `"Halted"`.

### Resume control state

`ResumeInit(initial) -> slot` creates an opaque activation token with an Int64 or Bool control
value. `ResumeSet(slot, value)` changes that VM-owned value. The slot's token reference participates
in choice-point snapshots, while the token's control value survives arena rollback. Re-entering a
limit or condition creates a new token; backtracking can restore a previous activation's reference.

These opcodes run on the Vortex VM and contain no AST evaluator. They refuse parameter pipelines,
contracts, memoization and cross-cursor token use. Cursor closure releases its values; a yield Halt
keeps them. Restarting the VIcon driver closes its previous cursor before assembling another graph.
Mutable resume state cannot yet be transferred through mesh artifacts or OR-parallel sparks, which
refuse it explicitly. Recursive procedure calls also refuse until genuine call frames exist.

`e \ n` keeps how many results are left in such a register, since an ordinary scalar write goes back
with its arena mark. Counts at or below zero yield nothing.

### Assignment: a write that stands

`x := e` stays when control backtracks past it, and `x <- e` does not. Both are one `#Value` that
writes the variable's cell through a reference to it; the fifth operand of `:=` adds `copyStands`
(`vortex/origin.hpp`), which has the VM note the write on the cursor. When `backtrack()` releases to
a choice point, it makes the standing writes noted since then again, in order, on the restored
arena. `Cut` hands them to the choice point that is left. A caller that backtracks past a whole call
of another language's function, or past a delayed expression, still undoes what was written inside
it.

A name a program or a procedure assigns is bound once, on entry, to what it is outside: the caller's
argument, or the program's variable. Assigning never binds, so a loop's body writes the same cell on
each turn.

### The retry idiom — one `altOp` reused per generator

Each generator emits `#Choice` once at entry and re-pushes the *same* `altOp` on each production, so
a resume consumes the frame and immediately replaces it:

```
entry:   Choice  NEXT            // CP{altOp = NEXT, mark}
BODY:    produce -> out          // first result
         Jump    CONT
NEXT:    <step>                  // e.g. cur += k
         <test>                  // e.g. Lte cur, hi
         Branch  test -> AGAIN   // falls through to Fail when exhausted
         Fail
AGAIN:   Choice  NEXT            // re-push identical frame
         produce -> out
         Jump    CONT
```

Exhaustion falls to `#Fail`, which pops the next outer choice point — the protocol every consumer
relies on.

### `e1 | e2` alternation

```
entry:   Choice  ALT
         [e1 code]               // e1's CPs sit above ALT's
         Jump    CONT
ALT:     [e2 code]
CONT:
```

e1's inner `#Fail` pops ALT only when e1 is fully exhausted; a later outer resume pops e2's CPs the
same way. Ordering is the choice stack's LIFO order, which is Icon's resumption order for free.

### Bounded evaluation — `ChoiceDepth` and `Cut` (§4.4)

A bounded expression takes its first result and commits. The depth of the choice stack is read
before the expression begins, and `Cut` back to that depth drops every choice made since, those of a
procedure or an import it called too. `Cut` releases nothing, so what the expression did stays.

```
entry:   ChoiceDepth -> depth
         Choice  FAILED          // only where a failure is met and not passed on
         Jump    E_ENTRY
HELD:    Cut     depth           // e gave a result: FAILED goes too
         Jump    THEN
```

- **`if e1 then e2 else e3`**: `THEN` is `e2` and `FAILED` is `e3`. Without an `else` there is no
  `Choice`, and the failure of `e1` is that of the `if`.
- **A statement** that is not the last of its block has the next statement for both `THEN` and
  `FAILED`. A block, an `if` or a loop is bounded part by part, so that a failing part takes back
  nothing that the parts before it did.
- **`while e1 do e2`**: `THEN` is `e2`, as a statement, and then `entry` again; `FAILED` is what
  follows the loop. **`until`** has the two the other way round.
- **`every e1 do e2`**: `Choice DONE`, then `e1` unbounded, then `e2`, then `Fail`. The alternatives
  of `e2` drain into the resumption of `e1`, last in and first out, which is Icon's nested order.
- **`return e`** and **`fail`** cut to the depth read where the procedure's body begins, `return`
  once before `e` and once after it. Nothing of the call is left but its one result, or its failure.
- **`break`** and **`next`** are refused for now. They are the same cut, to the depth read where the
  loop or its turn began.

### `e \ n` limitation

```
entry:   n's own code
         ChoiceDepth -> depth
         ResumeInit  n -> left
         Gt  n, 0;  Branch -> E_ENTRY;  Fail
GATE:    left := left - 1        // ResumeSet
         if left <= 0:  Cut depth
         out := e's result;  Jump CONT
```

The last result is given with every choice of `e` dropped, so `\` on a generator without end ends.

### Comparison is a generator of its right operand

`i < j` emits `Lt i j -> t`; `Branch t -> produce j`; `Fail`. It produces `j` or nothing — no
boolean type exists.

### String scanning (iteration 3)

`s ? e` mints a cursor cell on `d.scan` (content = `&pos` scalar; `+d.grab` = subject cell;
posward-most cursor on `d.scan` is current). Cursor writes are trailed writes under the enclosing
mark, so `release` on backtrack restores `&pos` for free (spec §6.2).
`tab/move/find/many/upto/match/any/bal` are generators emitted with the same retry idiom.

## `std:goal` package

`buildGoalModule(CellRef mod)` in `vortex_stdlib.cpp`, called from `bootstrap()` after
`buildLogicModule`. `d.scan` is minted in `VortexCore::initGenesis()` beside `d.clause` (a
`SystemDimensions::scan` slot — data, not a learned name; `mintDimension` is the mechanism).

Exports (entry opcodes, dual-wing operand cells, `routineBindings_` registered):

| symbol                                                                       | contract                                             |
| ---------------------------------------------------------------------------- | ---------------------------------------------------- |
| `to`                                                                         | in: lo,hi,step,out,cont — retry-idiom generator      |
| `bang`                                                                       | in: rank-head,out,cont — one `#Choice` per axis step |
| `alt`                                                                        | in: e1Entry,e2Entry — two-arm choice                 |
| `limit`                                                                      | in: eEntry,n,out,cont — counts, then cuts            |
| `cmp`                                                                        | in: op,left,right,out,cont — produce right or fail   |
| `fail`                                                                       | `#Fail` alone; `succeed` produces `&null` once       |
| `if`                                                                         | in: condition,then,[else], functions of no arguments |
| `while`/`until`                                                              | in: condition,body functions — how often body ran    |
| `every`                                                                      | in: a function — a list of all its answers           |
| `case`                                                                       | sugar over `alt`+`cmp`                               |
| `repeat`/`seq`                                                               | unbounded produce / unbounded integer sequence       |
| `scan`,`subject`,`pos`,`tab`,`move`,`find`,`match`,`many`,`upto`,`any`,`bal` | scanning family (I3)                                 |
| `coexpr`,`activate`                                                          | OPTIONAL — pinned island, last                       |

The compiler emits the *same* opcode graphs inline (it does not `Call` these — the suspension
boundary is the driver, not the routine frame), and the symbols exist for `import()`/reflection and
the andor-parallelism consumers. Tests pin both paths to the same behaviour.

## Coding standards (§8.3)

`std::optional` for failure-as-value, `std::expected` for refusals that name a reason, chainable
mutators, `gleditor::cpp26::*` polyfills (`function_ref` for the result sink, `inplace_vector` for
control-structure arms), named spdlog categories `vicon.compile`/`vicon.resume`, tests in
`tests/xudu/` matching `vprolog_*_test.cpp` style. No `__cpp_lib_*` checks, no sentinels (`noCell`
is absence, never a value).

## Iterations

1. **I1** — this contract, headers, Makefile targets, app skeletons.
1. **I2** — lexer, parser, `std:goal` module, compiler+driver (parallel; file- disjoint).
   Acceptance: `every write(1 to 3)` prints `1 2 3`;
   `line ? write(tab(find("a")) || tab(find("b")))` restores `&pos` on failure.
1. **I3** — string scanning family.
1. **I4** — `break`/`next`/`case`, `repeat`/`seq`, `<-` reversible assignment, `viconc`,
   `tests/fuzz/fuzz_vicon.cpp`, `make format`/`lint`. Co-expressions are spec-optional and land only
   if the earlier iterations do.
