# Round 5 critique: Programming Language Design & Ergonomics Expert (vortex-module-abi.md)

Paths below are relative to the repo root. Line numbers refer to `design/vortex-module-abi.md`
(revision 5) unless a path is given. `X/` is `apps/common/xanadu/`, `V/` is `X/vortex/`, and `Z/` is
`X/zigzag/`. Tally: 0 BLOCKING, 2 MAJOR, 5 MINOR.

Method: focused round. I read revision 5 against `r4-ergo.md` and `r4-disposition.md`, including its
section 6 refusals (S4 the named refusal for a nested `Commit`, S5 the split between `End` and
`Failed{Internal}`, S6 `Commit` for every stream, S7 an `Item` that is always a `Reference`). I
re-raise none of them as a preference. I re-tested the five areas named for this round against the
document's own rules, and where a refused sub-ask comes up I give new evidence from the tree or
leave it alone. I did not run a build.

## Status of previous BLOCKING/MAJOR findings

- R4.1 (`Commit` above an open stream is undone by `pull`): RESOLVED. The owner picked the named
  refusal (S4). §7.5 rule 3 says a scope above an open stream ends only with `Rollback`, and
  `end(Commit)` there is `Refused{CommitAboveStream}` and leaves the scope open (lines 1235-1241).
  `RefusalReason` carries the name (line 1556), and §1 item 9, §7.2 (line 977), rule 4's per-answer
  loop, and the §16.1 "Scopes and streams" row agree. I tried to find a path that gets the same
  provisional commit without the refusal and found none. A `close(Commit)` of a stream `T2` that
  sits above a stream `T1` is always inside a scope `S2` above `T1`, because `invoke` needs a scope
  and `T1` is innermost. `S2` can only roll back, so `T2`'s writes are bounded by a scope that
  cannot commit and nothing vanishes silently. Residual wording issues are m3 and m7.
- R4.2 (innermost-only list incomplete): RESOLVED. Rule 1 (lines 1195-1200) now lists `pull`,
  `close`, `invoke`, `run`, `query`, `makeScalar(CallScope &, ...)`, `createCallable`, `readExport`,
  and `release` of a `StreamHandle`. `release` of a non-stream handle is legal at any time (rule 5),
  and the §7.2 `release` comment and the §16.1 row follow. Checked against the `Context` declaration
  (lines 981-1036), every operation that takes a scope or mints for one is in the list. Four
  operations that mint nothing are not named in rule 5, which is m4.
- R4.3 (pc classification returns `Returned` for generators and queries): RESOLVED. §7.6 lines
  1440-1458 split the classification by kind. A `Generator` over a `WingRoutine` and a query never
  return `Returned`, `invoke` and `query` run nothing for them, and each `pull` classifies. The
  `End` for a generator and `Failed{Internal}` for a query match the two in-tree drivers
  (`V/vortex_stdlib.cpp:2549`, `V/logic_compile_core.cpp:949`), and §9.1's validity table and §16.1
  "Outcomes" agree. One case is still unnamed (m5). A new defect sits one level below the
  classification and is MAJOR 1: the one in-tree producer of a `Generator` over a `WingRoutine`
  cannot be entered as §11.4 describes, and the `End` rule hides that.
- R4.4 (a query answer cannot carry a compound term): PARTLY. `renderTerm` exists and is
  registry-only (lines 1028-1030), `read` of a cell with arguments is `Refused{WrongValueClass}`
  (lines 1123-1127), a cyclic term is `Refused{CyclicTerm}`, PR-18 exposes `isCyclic`, and §16.1
  tests `append(X, Y, [1,2])`. The refusal is keyed on "has arguments", and an unbound variable has
  none, so `read` answers it with empty text. That is MAJOR 2.
- R4.5 (`Commit` depends on a `LogicDescriptor` cut field that does not exist): RESOLVED.
  `LogicDescriptor` keeps only `updateView`, §9.4 says "The descriptor has no cut field", §7.7 makes
  `close(Commit)` legal for every stream, and `UnsupportedCloseMode` is gone from `RefusalReason`
  (grep finds no use). Vprolog's `solveOnce` is `query`, one `pull`, `close(Commit)`. I checked the
  in-tree behavior it stands for: `compileAndRunQuery` calls `driver.stop()`, which is
  `vm.cut(baseDepth)` (`V/logic_compile_core.cpp:977-981`), and `goalBoundedFirst` does the same for
  a generator (`V/vortex_stdlib.cpp:2522`). Both cut to the depth below the sentinel, which is the
  call's base in rule 2, so the sentinel goes with the alternatives. The `Item` comment says `close`
  drops the last `Item`'s references even when it commits (line 1463), which closes the
  read-before-close question.

My r4 MINOR findings (m6 to m10) are also closed: `expandTemplate` takes the compiler's own core
(§7.1), `ArityMismatch` is refused for a `query` (line 1425), a materialized stream's `Reference`
lives until `close` (line 1118), §8.1 item 7 names the destructor's commit, and `close` takes no
token with an `Absent` actual to a `Variadic` formal no actual (§7.6, §7.7).

## BLOCKING

None.

## MAJOR

### 1. (§11.4, line 2497-2506; §7.6, line 1413-1420; §9.1 `YieldPoint`) A Vicon procedure has no yield point, and entered directly it ends as `End`

Full title: §11.4 exports each Vicon procedure as a `Generator` over a `WingRoutine` without giving
it an entry, a yield `Halt`, or a result cell, and the procedure body cannot reach any yield `Halt`

**Problem:** §11.4 says `CompiledProgram::procedures` "becomes an export table: a `Generator` when a
procedure produces or suspends". §9.1 requires a `Generator` over a `WingRoutine` to carry a
`YieldPoint` (a `haltOp` and optionally an `outCell`), and §7.6 says the entry is the entry opcode.
`CompiledProgram::procedures` is a list of `(name, procEntries_[name])`, the body's first op
(`X/vicon/compiler.cpp:945-947`). That body does not end on a `Halt`. The compiler emits it with
`emitInto(*decl.body, *procRes_, plumbing().retResolve)` (`:927-931`), so its produce is a `Jump` to
`retResolve`, which is one `Return` op (`:898-900`, `emitProduce` at `:182-195`). A `Return` pops
the reference that a caller's `Call` pushed. With no frame it does nothing and falls through
(`V/vortex_vm.cpp:4305-4322`: the `if (frame)` branch is the only one that jumps), and `retResolve`
has no `spin` successor, so the cursor finishes with a null pc.

So a procedure entered the way §7.6 says (write the actuals into the input wings, point the cursor
at the entry opcode) produces its first value into its result cell, jumps to a `Return` with nothing
to pop, finishes, and never reaches the program's `VICON_HALT`. Under the classification bullet a
null pc is `End` for a generator (line 1451). The host sees an empty stream for a procedure that has
answers, and no fault is raised anywhere. The only in-tree consumer of this mechanism, `Driver`,
never enters a procedure directly. It runs `program_.entry` with `program_.haltOp` and
`program_.resultCell` (`X/vicon/driver.cpp:40-60`), where the top-level produce continuation is
`VICON_HALT` (`:902`). A procedure is reachable only through a `Call` in some program text, so a
host-callable procedure needs a one-op-deep entry that does the call and then halts. §11.4 does not
say this, and the YieldPoint of such a procedure has no value to take.

This is not a re-raise of S5. The `End` rule for a null pc is right for Icon's "fail off the end"
and I do not ask to change it. The new evidence is that the rule turns a wiring omission into a
silent empty answer.

**Evidence:** Lines 2497-2506 (§11.4), 1413-1420 (yield point), 2152-2157 (`YieldPoint`), 1451
(`End` on a null pc), 2161-2188 (validity: a `WingRoutine` generator "must carry a `yield`"). In the
tree: `X/vicon/compiler.cpp:182-195,898-900,927-931,945-947`; `V/vortex_vm.cpp:4305-4322`;
`X/vicon/driver.cpp:40-60`. §16.1's "Calls" row tests "a `WingRoutine` generator yields at its yield
point" but names no Vicon procedure, and §16.2 lists "zero, many, exhausted, failed, cancelled" for
Vicon without saying where the procedure is entered.

**Fix:** Say in §11.4 what each Vicon export is. Replace its first sentence with:

> A Vicon program has one `Generator` export, `main`, over a `WingRoutine`: its entry is
> `CompiledProgram::entry`, its `YieldPoint` is `{haltOp: VICON_HALT, outCell: resultCell}`, and the
> resume op is the context's `goalFailOp()`, as `Driver::resume` runs it. A procedure that a host
> may call is exported as a `Generator` over a `WingRoutine` whose entry is a stub the compiler
> emits per exported procedure: it binds the actuals, `Call`s `procEntries_[name]`, and continues
> into a `Halt` that is the `YieldPoint::haltOp`, with the procedure's result cell as `outCell`. A
> procedure's own body entry is never an export entry, because its `Return` has no caller. A
> procedure that never produces is a `Routine`, with the same stub.

Add a §16.2 Vicon case: "a procedure that produces three values, called through its export, yields
three `Item`s and then `End`; the same procedure entered at its body entry is a verify-time
`Malformed{MalformedDescriptor}`, not an empty stream." The second half needs one `verify` check,
that the export's entry reaches its `YieldPoint::haltOp` by a path that does not pass a `Return`,
which is within `verify`'s existing walk of the entry's graph (§6.4). If the owner declines the
check, state that the `End` rule is by design the only guard and that `vicon_module_test.cpp`
carries the three-value case.

### 2. (§7.3 "Terms", line 1123-1127; §7.6 `query`, line 1427-1438) `read` of an unbound variable answers empty text

Full title: A logic `Item` can be an unbound variable, `read` answers it with `""`, and the rule
that tells a host when to use `renderTerm` has no case for it

**Problem:** A logic `Item` value is "a `Reference` to the dereferenced term cell" (line 1431), and
§7.3 gives the host two readers: `read` for "an atom or number" and `renderTerm` for a term. The
rule that makes `read` safe is that "a cell that has arguments" is `Refused{WrongValueClass}`. A
variable has no arguments, and a query answer can be a variable: `SolutionDriver::solution()` adds
every query variable whose `deref` is a cell, and `deref` of an unbound variable is the variable
itself (`V/logic_compile_core.cpp:952-975`; `V/vortex_stdlib.cpp:2772-2778`). Prolog answers like
`length(L, 2)` or `member(X, L)` over a partial list leave variables as answers or inside them. A
variable cell is minted by `Vlog::makeVar` as a bare `makeCell()` on the `d.vars` rank
(`Z/vlog.cpp:27-35`), so it has no value and no `d.absent` marker. `VortexCore::render` falls to
`arena_.textOf(master)` for such a cell (`V/vortex_core.cpp:427-451`), which is `""`, and not to
`Absent` (`Z/arena_manifold.cpp:2226-2243`: absence needs the marker link). The ABI's `read`
therefore returns a `Text` of length zero, which is exactly an answer that the atom `''` would
produce. A host that follows the document ("read an atom or number with `read`") prints `X = ` for
an unbound `X`, where `renderTerm` prints `_G123` (`V/vortex_stdlib.cpp:2796-2810`). The two readers
also overlap with no way to ask which applies, so the host's only choice is to call `read` and treat
the refusal as the signal, or to call `renderTerm` for everything and lose the typed scalar.

The discriminator also needs a definition. "Has arguments" is a `+d.grab` link (`Vlog::argumentsOf`,
`Z/vlog.cpp:171-185`), and `d.grab` is also the input wing of every opcode cell
(`V/vortex_core.cpp:568`), so a `Reference` to an op cell reads as `WrongValueClass` too. That is
probably right but it is unwritten.

**Evidence:** Lines 1123-1127, 1431-1438, 1028-1030, and §16.1 "Calls" (line 3098), which tests that
"`read` of a compound answer is `Refused{WrongValueClass}`" and has no case for a free variable.
Repository lines as cited above.

**Fix:** State what `read` answers for a cell that is not a scalar leaf, by a test the VM already
has. Replace the "Terms" bullet's last sentence with:

> `read` answers a leaf only: a text, number, boolean, or reference cell. A cell that is a term root
> (it has a `+d.grab` argument chain) or an unbound variable (`VortexStdLib::isVar`) is
> `Refused{WrongValueClass}`, never its functor text and never `""`. `renderTerm` renders any of
> them, and an unbound variable renders as its name or `_G<n>`, as Vprolog prints it.

Then change §7.6's closing sentence from "a host reads an atom or number with `read` and a term with
`renderTerm`" to "a host reads with `read`, and on `WrongValueClass` renders with `renderTerm`; a
frontend that only prints calls `renderTerm` for every answer". Add a §16.1 case: `member(X, [Y|T])`
answers a variable `X` first, `read` of it is `WrongValueClass`, and `renderTerm` of it is the name
Vlog gives. No register entry is needed: `isVar` is public (`V/vortex_stdlib.hpp`), and the test is
one call in code the context already runs for `renderTerm`.

## MINOR

- **m3.** (§7.5 rule 3, line 1226-1241; §7.2 line 970; §8.1 item 7) The refusal point and the
  destructor are under-specified. Rule 3 says `end()` "ends every entry above it first", then says
  `end(Commit)` above a stream is refused and "leaves the scope open". If the refusal comes after
  the unwind, a refused call has already rolled back the nested scopes and closed the streams above
  it. Say that the `CommitAboveStream` check runs first, before any entry is touched, so a refusal
  has no effect. The destructor is described three ways: "calls `end(Commit)` and logs a failure"
  (line 970, 1231), "ends it with `Rollback`" (line 1240), and "commits" (§8.1 item 7). Write one
  sentence: the destructor tries `end(Commit)` and, on `CommitAboveStream`, ends with `Rollback`, so
  the same scope text commits at the top of a context and rolls back inside a stream loop, and code
  that must not depend on that calls `end` itself.
- **m4.** (§7.5 rule 5, line 1257-1261; §6.7 line 659; §7.2) Rule 5 names the operations that are
  legal with entries open and the ones that return `OpenScope`. It does not name `unload`, `drain`,
  `read`, `copyValue`, `moduleSet`, or `OwnedValue::copyFor`. `read` and `copyValue` mint nothing
  and `drain` and `moduleSet` are registry-only, so each is legal at any time, which one clause can
  say. `unload` mints nothing either, but §6.7 makes it "legal only at zero activations, open
  scopes, and streams", and no section says which fault an `unload` with an open scope returns. Add
  `unload` to the `OpenScope` sentence, or name `InvalidState`.
- **m5.** (§7.6 line 1446-1448; §7.7 fault table) The second classification bullet says a
  `GraphEntry` or a callee with a `Stream` result port is `Yielded` at its own `Halt` and "the pc
  decides only the failure cases". It names none. A run that stops on the call's sentinel (an
  unscoped `Fail` in a frame body) has no stated outcome, and the `NoSolution` row is defined only
  for "an `invoke` of a returning callee". Name it: the sentinel is `Failed{NoSolution}` for an
  `invoke` of a `Stream`-result callee and for `run`, and widen the row to "an `invoke` or `run`".
- **m6.** (§7.3 line 1028-1030; §7.8) `renderTerm` has three unwritten limits. It is `noexcept` and
  its in-tree body recurses on every argument (`V/vortex_stdlib.cpp:2796-2889`), and `isCyclic` is
  iterative only because a 100,000-deep acyclic term overflows a recursive walk
  (`V/logic_compile_core.cpp:274-277`), so a deep acyclic term is a stack overflow, not a `Fault`.
  Its output has no size bound, and `maxOutputBytes` caps actor results at 32768 (line 1696, 2347).
  And it prints a cell-valued term as `#<n>`, the arena's raw cell number
  (`V/vortex_stdlib.cpp:2810-2812`; `V/result_text.cpp:10-12`), against §8.2 item 3. Say that the
  number is display text only, not stable across a collection or a context, and that PR-18 makes the
  render iterative or bounds it by the call allowance.
- **m7.** (§7.5 rules 3 and 4; §8.1 item 7) A scope that ends while a stream above it is still open
  closes the stream with `Abandon`, which undoes the call's writes, even when the end is
  `end(Commit)`. Every VQL def call returns `Yielded` (§7.6), so `invoke` then `end()` without a
  `close` discards the def's writes while the page says "`Commit` ... writes stand". That is
  documented, but it is the one place where the default argument does not do what its name says. Add
  one sentence to §8.1: close each stream with the mode you mean before ending its scope. Also state
  the per-answer limit directly in rule 4: because a scope above a stream can only roll back, a
  routine called per answer can run for its result and not for its effect, and an effect per answer
  needs the answers read as `OwnedValue`s first, then `close(Commit)`, then the calls.

VERDICT: NOT CONVERGED
