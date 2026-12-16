# Round 4 critique: Programming Language Design & Ergonomics Expert (vortex-module-abi.md)

Paths below are relative to the repo root. Line numbers refer to `design/vortex-module-abi.md`
(revision 4) unless a path is given. Tally: 0 BLOCKING, 5 MAJOR, 5 MINOR.

Method: focused round. I read revision 4 against my r3 findings and `r3-disposition.md` (F08 to F13
are mine) and re-raised nothing refused. I then re-tested the seven areas named for this round
against the document's own rules: scope end and unwind (§7.5 rules 1 to 3), stream terminal states
(rule 4), `Item` lifetimes (§7.3, §7.4, §7.7), the `Generator` and `GraphEntry` result kinds (§7.6,
§9.1, §11.1), `Stream`-port actuals (§7.6), the template's `Nop` join and `expandTemplate` (§7.1,
§9.2, §12.3), and the `PredicateSet` query entry (§7.6, §7.7, §11.5). I checked the template against
the opcode table and the VM: `Nop`, `Jump`, `Branch`, `Assert`, `Eq`, `And`, and `Or` are all
`meshRunnable` with no `stream`, `readsHostState`, or `sourceMutatingFrom` flag, and `Nop` has no
operands (`apps/common/xanadu/vortex/opcode_table.hpp:516-530,576-596,698-720,750-761,783-791`).
`Jump` and `Branch` take their target through an operand cell (`opcode_table.hpp:705-720`;
`vortex_vm.cpp:4262-4285`), so the trailing `Nop` is the correct join. I recounted the listing: 27
instructions plus the emitter's box is 28, and the paths cost 15, 20, 23, and 19 steps (refused).
The private slots are 4 + 7 + 4 + 3 = 18, the constants are 5, so the cells are 28 + 18 + 5 + 1 =
52, `floor(512 / 52)` = 9, and `floor(512 / 28)` = 18. The shared-constant figure of 47 cells and 10
additions also holds. Every number in §1, §12, §16.1, and U-Q1 agrees with the listing. I also
compared the template with `executeVqlAdd` (`apps/common/xanadu/vortex/vortex_string.cpp:136-200`):
text with text concatenates, Int64 and Double promote only when exact, and every other pair fails
with the same message. The template matches it on every path.

Revision 4 fixed all six round-3 MAJOR findings in substance. The new MAJOR findings are gaps that
the new text exposes: the semantics of `Commit` when a stream is open, the list of operations bound
to the innermost entry, a leftover clause in the pc classification, and the results of a logic
query.

## Status of previous BLOCKING/MAJOR findings

- R3.1 (scope with an open stream closes and poisons): RESOLVED. §7.5 rule 3 unwinds every entry
  above a scope, innermost first. `end()` and the destructor are idempotent, and only a failed
  unwind step poisons. §1 item 9, §8.1 item 7, and the §16.1 rows (early return, forward-order
  destruction, `end()` twice) agree with it. The residual defects in this area are new findings 1
  and 2 below, not a return of the poison contradiction.
- R3.2 (stream state machine): RESOLVED. Rule 4 gives the states in prose: the entry stays after
  `End`, `Failed`, or `Cancelled`, a further `pull` repeats the outcome, `close` is required once,
  `beginScope` is legal above a stream, and a stream `Reference` lives until the next `pull` or
  `close` (§7.3, §7.4). A table would be easier to scan, but the content is complete.
- R3.3 (pc classification contradicts result kinds): PARTLY. `GraphEntry` is `Yielded`, a callee
  with a `Stream` result port is `Yielded`, §9.1's validity table and §11.1 export VQL defs as
  `Generator`, and §16.1 matches. The classification bullet (line 1435) still returns `Returned` for
  a `Generator` over a `WingRoutine` and for a query (finding 3).
- R3.4 (`Stream`-port actuals): RESOLVED. §7.6 "Ports" now states that a presence flag is not a
  formal and is set when an actual was supplied, that `Absent` for an `Optional` formal is no actual
  and for a `Required` one is `PresenceMismatch`, that a `StreamHandle` actual is
  `Refused{WrongValueClass}`, and that the context port is an empty stream. All three of my cases
  and the context-port question are closed. Row A of §9.1 now excludes presence flags.
- R3.5 (`Jump(END)` has no target): RESOLVED. §12.3 ends with `Nop` as the join, and §9.2 states the
  rule. All counts moved together (15, 20, 23; 28 instructions; 52 cells; 9 additions). §9.2's
  "exactly once" wording replaces the "single publication point" (my r3 minor 11).
- R3.6 (`expandTemplate` missing from the `OpenScope` list): RESOLVED. The `InstanceHandle`
  parameter is gone, and rule 5 and OAF-12b list `expandTemplate`. A remaining question about
  whether the same-arena branch can be reached is in MINOR 6.

The five round-3 MINOR findings are also closed: the capture-mode dimension is gone (33 names,
`SnapshotMembership` removed, line 1952 and 2091); `read`'s `Reference` lives as long as its
`CellHandle` (line 1082); `[[nodiscard]]` is on `beginScope`, `invoke`, `run`, `query`, and `pull`
(lines 979-996); a stream-valued output slot is flattened, which matches the engine's own
`cells.insert` over `resultSlots` (`apps/common/xanadu/vql/execution.cpp:518-521`); and §9.2 says
"exactly once".

## BLOCKING

None.

## MAJOR

### 1. (§7.5 rules 2 to 4, line 1181-1203) `Commit` above an open stream is undone by `pull`

Full title: A nested scope that commits above an open stream loses its writes at the next `pull`,
though rule 3 says "writes stand"

**Problem:** Rule 4 makes "for each answer, call a routine" the supported pattern: pull,
`beginScope`, call, end the nested scope, pull. The destructor, and the default argument of `end()`,
is `Commit`. Rule 3 says `Commit` `cut`s to the scope's base, and that "writes stand, the mark is
discarded". But the nested scope's choice point and mark sit above the stream's choice points (rule
2: a yield transfers "every choice point the call left above its base" to the stream, and a
`beginScope` pushes above them). A discarded inner mark leaves its trail entries under the stream's
mark. The next `pull` runs `backtrack(cursor)` into the generator's last choice point, which the
document already says "truncates the cells minted since" (§7.3, line 1082). That truncation covers
every cell the nested call minted and every trailed write it made, committed or not. The same
happens at `close(Abandon)`, which "backtracks to the call's base".

So a nested `Commit` is provisional: it holds until the stream next pulls or closes with `Abandon`.
Nothing says so. A host that runs a routine with a store-visible effect per answer, which is the
reason to call a routine per answer, loses the effect on the next `pull` with no fault. The only
`Commit` that makes the nested writes durable is the stream's own `close(Commit)`, and that is legal
only for some streams (finding 5).

**Evidence:** Lines 1166-1181 (rule 2), 1182-1194 (rule 3: "`Commit` `cut`s ... writes stand"),
1195-1203 (rule 4: nested scope above a stream), 1082 (`pull` "truncates the cells minted since"),
1133 (`pull` drops the previous `Item`'s handles), and the §16.1 "Scopes and streams" row, whose
interleaving case (pull, nested scope, call, end it, pull) never checks that a committed write
survives the second `pull`.

**Fix:** Add one sentence to rule 3 and one to rule 4, and a conformance case:

- Rule 3: "A `Commit` of a scope that sits above an open stream is provisional. Its writes and cells
  stand only until the stream's next `pull` or its `close(Abandon)`, because they are under the
  stream's choice points; they become durable only when the stream is closed with `Commit` and every
  scope below it commits."
- Rule 4, after the loop description: "A routine called per answer therefore cannot leave a result
  for the host to find after the next `pull`. A host that needs the result reads it into an
  `OwnedValue` before the next `pull`."
- §16.1: "a nested scope commits a write above an open stream; the write is gone after the next
  `pull` and after `close(Abandon)`, and stands after `close(Commit)`."

If the owner prefers to refuse the surprise instead, say that a scope above an open stream may only
end with `Rollback` and make `end(Commit)` return `Refused{UnsupportedCloseMode}` there; the
destructor then rolls back. The document must pick one.

### 2. (§7.5 rule 1, line 1164; §7.2 lines 987-1001) Scope-taking operations and `release` are outside the innermost rule

Full title: Rule 1 lists five innermost-only operations, but `makeScalar(CallScope &)`,
`createCallable`, `readExport`, and `release(StreamHandle)` also act on the stack and are unlisted

**Problem:** Rule 1 says `pull`, `close`, `invoke`, `run`, and `query` act only on the innermost
entry, and any other target returns `NotInnermost`. Four other entry points take a `CallScope` or a
stream and are not in the list.

- `makeScalar(CallScope &, ...)`, `createCallable(CallScope &, ...)`, and
  `readExport(CallScope &, ...)` mint cells "for a scope" (rule 5, line 1207). With a stream open
  above that scope, the cells land above the stream's choice points, so the next `pull` truncates
  them. §7.4 says a `createCallable` handle lives "to the end of its scope", and a
  `makeScalar(CallScope &)` handle "until scope end". Both statements are false in this case. The
  epoch witness would make the handle `Stale`, but a `CallableHandle` is a registry entry whose
  validity the table ties to the scope, so an implementer cannot tell whether to refuse the call or
  hand out a handle that dies at the next `pull`.
- `release(StreamHandle)` "closes with `Abandon`" (line 1000), which is `close`, and `close` is
  innermost-only. Rule 5 (line 1210) also says `release` "mints no cell and [is] legal at any time".
  A `release` of a stream with a nested scope above it is therefore both forbidden and allowed. If
  it runs, it pops a middle entry, which the arena refuses ("refused unless the mark is the
  innermost outstanding one", line 1150), and the only recovery the document gives is a poisoned
  context.

**Evidence:** Lines 987-1001 (the signatures and the `release` comment), 1164, 1204-1212, and the
§16.1 "Minting under open" row, which tests `release` as legal "while a scope or stream is open"
without naming a stream target.

**Fix:** Replace rule 1's list with: "`pull`, `close`, `invoke`, `run`, `query`,
`makeScalar(CallScope &, ...)`, `createCallable`, `readExport`, and `release` of a `StreamHandle`
act only on the innermost entry. A scope-taking operation on a scope with an entry above it, and a
`release` of a stream with an entry above it, returns `FaultKind::NotInnermost` before the VM is
touched." Rule 5 then says that `release` of a non-stream handle is legal at any time and `release`
of a stream follows rule

1. Add the four cases to the §16.1 "Scopes and streams" row.

### 3. (§7.6, lines 1435-1442; §9.1 validity table) The pc classification still returns `Returned` for generators and queries

Full title: A `Generator` over a `WingRoutine`, and a query, are classified `Returned` when their
run finishes, but neither kind has a `Returned` outcome

**Problem:** The classification bullet starts: "For a `Generator` over a `WingRoutine`, a query, or
a `Returned` kind: `success` with the pc on the trampoline's own `Halt`, on any other `Halt` a wing
routine ends on, or `nullopt` for a graph that finishes, is `Returned`". Three rules written
elsewhere contradict it.

- §9.1's validity table gives `Generator` the result `Yielded` and no `Returned`. A `Generator` over
  a `WingRoutine` that runs to a non-yield `Halt` is therefore either `Yielded` (a stream that ends
  at its first `pull`) or a descriptor violation, and the bullet says `Returned`.
- A query returns `Result<StreamHandle>` (§7.2), and its stream is read by `pull`, whose
  `StreamOutcome` has `Item`, `End`, `Cancelled`, and `Failed` and no `Returned` (§7.7). A query has
  no "trampoline's own `Halt`": its yield `Halt` is `haltOp`, and its end is the call's sentinel
  (line 1424-1425).
- The same bullet says the pc decides the sentinel case for `pull` as `End`. For the other non-yield
  `Halt` of a generator the bullet gives no `pull` outcome at all.

So this is the unfinished half of R3.3. An implementer who follows the bullet returns `Returned`
from `invoke` on a generator that finishes without yielding, which the symbol-kind table forbids,
and has no defined outcome for a generator's `pull` that stops on a non-yield `Halt`.

**Evidence:** Lines 1301-1310 (`Yielded` for a `Stream` result), 1435-1442, 1815-1817 (validity
table), `V/vortex_vm.cpp:5718-5745` (`run` stops on a `Halt`). `StreamOutcome` is at line 1454.

**Fix:** Split the bullet by kind and let the descriptor choose the outcome type:

> **Classification.** The descriptor chooses the outcome type; the pc only separates cases within
> it. For `Routine`, `HostRoutine`, `Fragment`, and a `ClosureTemplate` with no `Stream` result:
> `success` with the pc on the trampoline's own `Halt`, or `nullopt` for a graph that finishes, is
> `Returned`, and the pc on the call's sentinel is `Failed{NoSolution}`. For a `GraphEntry` and a
> callee with a `Stream` result port: `Yielded` when the run finishes at its own `Halt`. For a
> `Generator` over a `WingRoutine` and for a query, `invoke` and `query` open the stream without
> running, and each `pull` classifies: the pc on the yield `Halt` is `Item`; the pc on the sentinel,
> or on any other `Halt`, is `End`.

Also state in §9.1 that a `Generator` over a `WingRoutine` may declare only one yield `Halt` (it
does: `YieldPoint::haltOp` is one `DefinitionRef`), so a second `Halt` is the end.

### 4. (§7.6 line 1427-1431; §7.3 line 1080-1086) A query's answers cannot carry a compound term

Full title: `Item` values for a logic query are `Reference`s to term cells, and the ABI gives a host
no way to read a term's structure

**Problem:** A logic `Item` is "one value per `Unbound` argument ... each a `Reference` to the
dereferenced term cell". §7.3 then tells the host how to keep a value past the next `pull`: "read it
into an `OwnedValue` scalar or text first". For a ground atom or number that works. For a compound
term it does not. A term root is a cell whose own value is the functor text, with the arguments
chained off it on `d.grab` and `d.step` (`Vlog::makeTerm` mints `m.makeCell(functor)` and chains the
arguments, `apps/common/xanadu/zigzag/vlog.cpp:70-75`; `Vlog::argumentsOf`, `vlog.cpp:171-185`). So
`read(CellHandle)` of `foo(1, 2)` and of the atom `foo` can only return the same text `foo`, and a
list `[1,2,3]` reads as its functor. The ABI has no operation that reads arguments or renders a
term. The in-tree consumer, Vprolog's `solve`, returns `LogicSolution::formatted` strings built with
`VortexStdLib::renderTerm` (`apps/common/xanadu/vortex/logic_compile_core.cpp:952-975`;
`apps/common/xanadu/vortex/vortex_stdlib.hpp:328`), and the `vprolog` REPL prints exactly that.

§11.5 makes the mapping normative ("Queries return a logic stream") and OAF-17 migrates Vprolog to
it, but a Vprolog host that gets `X = [1,2,3]` as an `Item` can neither print it nor compare it.
`module_abi.hpp` forbids a `CellRef` and the registry has no handle-to-cell accessor, so a frontend
cannot fall back to its own arena walk. `Stale` after the next `pull` makes it worse: the host must
render before pulling again, with a tool the ABI does not have.

**Evidence:** Lines 1427-1431, 1080-1086, 1457-1458 (the `Item` comment), 2315-2323 (§11.5); the
repository lines above. §16.1's "Calls" row tests `query` with `Unbound` arguments for "one `Item`
per solution" but never reads a compound answer.

**Fix:** Add one registry-only reader on `Context`, and say what `read` does on a term root:

```cpp
// Registry-only: mints no cell. Renders a term cell as Vortex/Prolog text, as
// VortexStdLib::renderTerm does (V/vortex_stdlib.hpp:328). The handle must name a cell of this
// context; a cycle renders as the stdlib's cyclic marker.
Result<std::string> renderTerm(CellHandle) const noexcept;
```

State in §7.3 that `read` of a cell that has arguments (a compound term root) is
`Refused{WrongValueClass}`, never its functor text, and that a logic `Item` value is the scalar
itself for a ground atom or number and a `Reference` otherwise. §7.3's "read it into an `OwnedValue`
first" then gets the term form: "`renderTerm` first". If the owner wants structured access instead
of text, `argumentsOf` and `functorOf` (`vortex_stdlib.hpp:325-327`) are the other two wrappers;
text alone is enough for the REPL and for `solve`'s `formatted`. Add a §16.1 case:
`append(X, Y, [1,2])` answers render as `[]`/`[1,2]` and so on, one per `pull`.

### 5. (§7.7 line 1463-1466; §11.5 line 2320-2321; §9.4) `Commit` is legal for a logic stream "whose descriptor exposes cut", which nothing defines

Full title: The close-mode rule depends on a property no descriptor has, so a Vprolog cut has no
legal spelling

**Problem:** §7.7 says `Commit` "is legal for a materialized stream (§7.6) and for a logic stream
whose descriptor exposes cut; any other combination is `Refused{UnsupportedCloseMode}`". The only
logic descriptor is `LogicDescriptor { UpdateView updateView; }` (§9.4), which has no cut field, and
no other section says what "exposes cut" means. §11.5 then says normatively "cut is
`CloseMode::Commit`". Read literally, no logic stream exposes cut, so `close(Commit)` of a query is
always `Refused{UnsupportedCloseMode}`, and Vprolog's `solveOnce`, which keeps the first answer and
drops the alternatives (`apps/common/xanadu/vprolog/compiler.cpp:251-253`, `Compiler::solveOnce`),
has no spelling. A `Generator` over a `WingRoutine` (Vicon) falls under "any other combination" and
always refuses `Commit`, which also means a nested scope above a Vicon stream can never make its
writes durable (finding 1).

**Evidence:** §7.7 line 1463-1466, §9.4 (the `LogicDescriptor` struct), §11.5 line 2320-2321. There
is no §16.1 case for `close(Commit)` of a query.

**Fix:** Make the rule independent of a descriptor property. Replace the sentence with: "`Commit`
cuts to the call's base: it keeps the writes and the bindings of the current solution and drops the
remaining alternatives. It is legal for a materialized stream and for a logic stream. For a
`Generator` over a `WingRoutine` it is `Refused{UnsupportedCloseMode}`, because the generator's
alternatives were not designed to be cut." Add the §16.1 case "`close(Commit)` of a query after one
`Item`: the first solution's bindings stand, the stream is closed, and no further solution is
produced." State, next to the `Item` comment, that the `Reference` handles of the last `Item` are
dropped by `close` even when it commits, so a host reads before it closes.

## MINOR

- **m6.** (§7.1, line 873-878; §7.5 rule 5) The `OpenScope` case for `expandTemplate` into the
  owner's arena cannot be reached through the public surface. `module_abi.hpp` names no
  `ArenaManifold` and exposes no `VortexCore`, and `ModuleBuilder::finish` builds in the context's
  own arena from a compiler's separate in-process core (§7.1). A caller therefore cannot pass the
  owner's arena as `into`. Say that `into` is always the compiler's own core and delete the
  same-arena branch, or say how a compiler obtains the context's core. Until then rule 5 and OAF-12b
  list a case no test can produce.
- **m7.** (§7.6 Logic entry) `QueryRequest::arguments.size()` against the predicate's arity has no
  refusal. `makeTerm(functor, args)` then builds a term for a different `(functor, arity)`, and
  `lowerQuery` finds no clause for it, which `pull` would report as a silent `End`. That contradicts
  §9.4's "a missing predicate is `MissingSymbol`, distinct from the `End`". Add
  `Refused{ArityMismatch}` for a count that differs from the symbol's arity.
- **m8.** (§7.4 line 1131-1134; §7.3 line 1080-1086) The "valid until the next `pull`" rule for
  stream `Item` references is stated for backtracking generators, but it is applied to materialized
  streams too, and every VQL def is one (§7.6). A materialized stream's cells are not truncated by a
  `pull`; they live until the stream's `close`. The conservative rule is safe but forces a host that
  lists VQL answers to read each one eagerly. Allow a `Reference` from a `FrameRoutine` or
  `GraphEntry` stream to live until `close`, and keep the next-`pull` rule for backtracking streams.
- **m9.** (§7.2, line 943-945) The `CallScope` destructor commits. On an exception or an early
  return the scope's partial writes are kept, which is the opposite of the usual RAII transaction
  default. The round-2 ruling (E08) chose `end(Commit)` for the destructor, and I do not re-raise it
  as a defect, but §8.1 item 7 should say that code which must not keep partial writes ends with
  `end(ScopeEnd::Rollback)` explicitly on its error path.
- **m10.** (§7.7 line 1575; §7.6 "Ports") Two small gaps. A stream "is not cancelled until its next
  `pull` or `close`", but `close` takes no token (§7.2), so only `pull` can deliver one. Also, a
  `Variadic` formal given an `Absent` actual has no rule: it is either skipped, as for `Optional`,
  or an `Absent` item. Variadic formals exist only in form D descriptors, so the case is rare.

VERDICT: NOT CONVERGED
