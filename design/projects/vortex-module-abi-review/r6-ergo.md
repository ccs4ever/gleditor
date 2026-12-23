# Round 6 critique: Programming Language Design & Ergonomics Expert (vortex-module-abi.md)

Paths below are relative to the repo root. Line numbers refer to `design/vortex-module-abi.md`
(revision 6) unless a path is given. `X/` is `apps/common/xanadu/`, `V/` is `X/vortex/`, and `Z/` is
`X/zigzag/`. Tally: 0 BLOCKING, 3 MAJOR, 5 MINOR.

Method: focused round 6. I read revision 6 against `r5-ergo.md`, `r5-disposition.md`, and the
earlier dispositions, and I re-raise no refused item. S5 (r4: `End` for a generator whose pc is on
an unexpected `Halt` or null) and the §18 refusal of a run-time write guard both stand, and no
finding below asks to change either. I re-tested the five areas named for this round against the
document's own rules and against the tree. I did not run a build.

## Status of previous BLOCKING/MAJOR findings

- R5.1 (a Vicon procedure has no yield point and entered directly ends as `End`): PARTLY. §11.4
  (lines 2594-2615) now says what each export is: `main` has `YieldPoint{VICON_HALT, resultCell}`, a
  callable procedure goes through a compiler-emitted stub, and §9.1 (lines 2288-2292) and §7.6 (line
  1464\) make `verify` require that the yield `Halt` is reachable from the entry. That closes the
  case I described: a procedure body entered directly is now `Malformed`. The stub gives the
  procedure a `Halt` of its own, and the compiler does not send a procedure's `write` to that
  `Halt`. A `write` inside a procedure body suspends at the program's `VICON_HALT`, which is not the
  stub's yield point, so under the §7.6 classification the generator ends as `End` at its first
  `write`. That is MAJOR 1.
- R5.2 (`read` of an unbound variable answers empty text): RESOLVED. §7.3 (lines 1161-1171) makes an
  unbound variable `Refused{UnboundVariable}`, and `RefusalReason` carries it (line 1613). The test
  it names is the right one. `VortexStdLib::isVar` (`V/vortex_stdlib.cpp:2767`) calls
  `Vlog::isUnbound` (`Z/vlog.cpp:197-203`), which dereferences first and then requires membership of
  the `d.vars` rank and empty content. A bound variable therefore reads as its bound term, the atom
  `''` is not on the rank and reads as empty text, and the two checks (has arguments, is unbound)
  cannot both hold, so their order does not matter. §7.6 (line 1490) tells a host to fall back to
  `renderTerm` on either refusal, and §16.1 "Calls" tests all three answers.

My r5 MINOR findings are closed too: m3 (the `CommitAboveStream` check runs before any entry is
touched, and the destructor rule is stated once, lines 1286-1290 and 1006-1019), m4 (rule 5 lists
`read`, `copyValue`, `moduleSet`, `retention`, `drain`, and `renderTerm` as legal at any time, and
`unload` as `OpenScope`, lines 1305-1310), m5 (the sentinel is `Failed{NoSolution}` for an `invoke`
or `run`, line 1496 and the fault table at line 1600), m6 (`renderTerm` is iterative under PR-18,
its output is bounded by the scratch budget, and `#<n>` is display text, lines 1168-1171), and m7
(§8.1 item 7 says to close each stream with the mode you mean before ending its scope).

## What the five areas look like after the re-test

- **Vicon export, yield point, result cell.** `main` is right: `entry`, `haltOp`, and `resultCell`
  are exactly what `Driver::resume` runs (`X/vicon/driver.cpp:40-60`). The stub's shape (a `Nop`
  shell, the `Bind` chain, a `Call`, the call's produce continuation, a `Halt`) matches the existing
  call lowering (`X/vicon/compiler.cpp:828-870`), so a stub reaches its `Halt` without a `Return`.
  The yield point and result cell are wrong for any procedure that writes (MAJOR 1).
- **`UnboundVariable`.** Sound, as above.
- **`ActivationOpen` and `WritesPublishedCode`.** `WritesPublishedCode` is a build-time refusal with
  a static, `OpcodeInfo`-derived test, which is the right kind of rule for a frontend author. Its
  diagnostic is thin (MINOR 4). `ActivationOpen` is raised at call entry before any effect, which is
  right, but the term it keys on is never defined and its unit does not match its stated reason
  (MAJOR 3).
- **Shared and image conventions.** The split is correct per kind: a frame's writes are redirected
  to backing cells by `VortexVM::inputsOf`/`outputsOf` (`V/vortex_frames.cpp:430-453`) and a
  wing-bound entry has no such redirection, so wing-bound code needs a private copy. The table that
  says so mixes two axes (MINOR 3).
- **Instance image lifecycle.** The one-instance case reads well: `instantiate` is atomic, `unload`
  is the end, and the price is stated. The dependency closure is not specified from the caller's
  side (MAJOR 2).

## BLOCKING

None.

## MAJOR

### 1. (§11.4, lines 2594-2615; §9.1, line 2288; §7.6, lines 1464-1475, 1503-1508) A procedure's `write` leaves the stub at the wrong `Halt` and the generator ends as `End`

Full title: §11.4 gives each exported Vicon procedure a `Halt` of its own, but the procedure body's
`write` suspends at the program's `VICON_HALT`, so a procedure that writes reads as an empty stream

**Problem:** Vicon's `write` is not a produce into the enclosing continuation. In any position where
the continuation is not already the program's halt, it compiles to a `Choice` whose first branch
copies the written value into the program's `resultCell` and jumps to the program's `haltOp`
(`X/vicon/compiler.cpp:800-823`; the test at `:807` compares `produceCont` to `haltOp`, and a
procedure body is emitted with `produceCont` set to `retResolve`, `:927-931`). So inside a procedure
body, every `write` suspends the cursor at `VICON_HALT` (`:895`) with its value in `resultCell`,
whatever frame the body was entered from. `compiler.hpp:49` names it "the shared suspension point".
The tests use `write` as Vicon's output mechanism (`tests/xuzz/vicon_driver_test.cpp:77,112,120`).

§11.4 gives a stub its own `Halt` and makes that `Halt` the export's `YieldPoint::haltOp`, with the
stub's own result cell as the item. The body's `write` therefore stops the cursor on `VICON_HALT`,
which is neither the stub's yield `Halt` nor the call's sentinel. §7.6 (line 1506) classifies "the
pc on any other `Halt`" as `End` for a generator, as `goalResults` does
(`V/vortex_stdlib.cpp:2548-2551`: `*pc != haltOp` breaks out as "finished without producing"). The
host reads an empty stream, or a stream cut short at the first `write`, from a procedure that has
output. No fault is raised. This is the silent end that R5.1 asked the document to remove, reached
by a different route, and the S5 rule is not at fault: a stop on a `Halt` that the document's own
stub design created is not "a body that finishes without producing".

The `verify` guard does not cover it. It requires the yield `Halt` to be reachable from the entry
(§9.1, line 2288). The stub's own `Halt` is reachable from the stub, so the stub passes, and the
guard says nothing about `VICON_HALT`, which the body reaches through the `write` branch's `Jump`.
If the fix is to make `VICON_HALT` the yield point, as below, the reachability guard then passes a
body entered directly whenever the body contains a `write` (the tee's `Jump` reaches the halt
without a `Return`), so the guard stops distinguishing a stub from a body.

**Evidence:** Lines 2594-2615, 2288-2292, 1464-1475, 1503-1508, and the §16.2 Vicon bullet (line
3235), whose "a procedure that produces three values" case never writes. In the tree:
`X/vicon/compiler.cpp:800-823` (the `write` tee), `:828-870` (call lowering, the `retCont` produce),
`:889-902` (one `resultCell` and one `VICON_HALT` per program), `:927-931` (bodies emitted into
`retResolve`); `X/vicon/compiler.hpp:49`; `V/vortex_stdlib.cpp:2548-2551`.

**Fix:** Give every Vicon export the program's yield point, so a procedure export is the same thing
as the call written as a top-level expression. Replace the second through fifth sentences of §11.4
with:

> Every Vicon export, `main` and each procedure stub alike, has
> `YieldPoint{haltOp: VICON_HALT, outCell: resultCell}` and resumes at `goalFailOp()`. A stub is the
> top-level expression `p(a1, ..., an)` compiled with the program's own plumbing: a `Nop` shell
> whose input wings are the argument cells (a `Nop` accepts any wings,
> `V/opcode_table.hpp:750-761`), the `Bind` chain, a `Call` of `procEntries_[name]`, and the call's
> produce continuation, which copies the result into `resultCell` and jumps to `VICON_HALT`
> (`X/vicon/compiler.cpp:828-870`). The items of a stub export are what the program would print for
> that call, its produces and its `write`s in order, because `write` suspends at the same `Halt`
> (`:800-823`). A procedure body is not an entry: its `Return` pops a reference that only a `Call`
> pushes.

Replace the reachability sentence in §9.1 (line 2288) and §7.6 (line 1472) with a test that names
the actual error. Keep "the yield `Halt` is reachable from the entry", and add: "no `Return` is
reachable from the entry along spin and control-target edges, because a wing-bound entry runs on a
cursor with no caller frame and a `Return` there pops nothing (`V/vortex_vm.cpp:4305-4322`); the
walk does not enter a `Call`'s callee." A stub has no `Return` on its own spin path (its `Call`
continues at the produce continuation), and a body entered directly reaches `VICON_RET` at once, so
the check separates them whether or not the body writes. OAF-14's first step already runs `verify`
over every module the existing suites produce, so it lists any installer wing routine that this
refuses.

Add to the §16.2 Vicon bullet: "a procedure whose body writes, called through its export, yields its
written values and its produced values in program order and then `End`; a body named as an export
entry is `Malformed`, with and without a `write` in it." If the owner prefers that a procedure's
`write`s not reach the host, the alternative is to refuse the export of a procedure that contains a
`write`, by name, as VQL refuses a non-frame-eligible def (§11.1, line 2490). Silent loss is the one
outcome to rule out.

### 2. (§6.7, line 662; §7.2, lines 1096-1098; §7.10, line 1944) `instantiate` builds images for the dependency closure that the caller cannot name, share, or price

Full title: The instance image lifecycle says what a caller gets for the root module only; the
images of the dependency closure have no owner, no handle, and no price

**Problem:** `instantiate` "instantiates the dependency closure in topological order and runs each
`Initializer` export once" (line 662, repeated at line 1097). The document does not say what that
produces for a dependency that has an image-class export, and four things a caller needs follow:

1. **Which images exist.** One per module of the closure that has an image-class export is the only
   reading that lets the initializers run on their own private state, but nothing says it. The only
   price stated is "one promote and one import of `|S_copy|` cells per instance" (line 658), and
   line 1944 says "each instance of a module with an image-class export adds an instance image". A
   caller who instantiates a module with three dependencies pays for up to four images, and no
   sentence says so.
1. **Who owns them and when they go.** `instantiate` returns one `InstanceHandle` (line 1045).
   `unload` "leaves the instance image as garbage" (line 674) and says nothing of the dependency
   images, so a caller cannot tell whether they stay rooted (§7.14) after the root is unloaded.
1. **Whether a second `instantiate` shares them.** Two agents that use one VAgent capacity module
   (§11.3, image code with declared `var` state) either share the capacity's state or do not. The
   document says instances are private images, which points to "do not", but "runs each
   `Initializer` export once" and the §16.1 lifecycle row "once-only" read as once per context.
1. **How a caller reaches a dependency's export.** `bind` returns `InvalidHandle` if the instance
   was not instantiated from the symbol's module (§7.2, line 1050). A caller therefore cannot bind a
   dependency's export through the root's instance. It must call `instantiate` on the dependency,
   which builds a second image and runs the dependency's initializer a second time, so "once" is
   false for exactly the caller who uses a dependency. Compiled cross-module calls are reserved
   (§6.5, §17), so this host route is the only way any dependency code runs under the core tier.

These are the lifecycle questions a frontend author asks first. The conformance row names "init
order and once-only" and cannot be written without answers.

**Evidence:** Lines 654-663, 673-674, 1045, 1050, 1096-1098, 1944-1945, 3218. §6.5 line 554 and §17:
"a direct compiled call across modules is reserved".

**Fix:** Decide ownership and add one accessor. Replace the **Initialize** bullet's first sentence
(line 662) with:

> `instantiate` makes the root instance and, for each module of its dependency closure that has an
> image-class export, one image owned by the root instance, in topological order, and runs each
> `Initializer` once per root instance. No other instance shares a dependency image: two roots that
> use one module have two images of it, so declared state is per root. `unload` releases the images
> in reverse order, and the price of `instantiate` is the sum of `|S_copy|` over the modules that
> have an image export. `Context::dependencyInstance(InstanceHandle root, const ModuleId &)` returns
> a non-owning `InstanceHandle` for a closure member, registry-only (§7.5 rule 5), valid until
> `unload` of the root; it is the only way to `bind` a dependency's export.

Add `dependencyInstance` to the §7.2 listing and a §16.1 Lifecycle case: "two instances of one root
have two images of a stateful dependency; `unload` of the root makes `dependencyInstance` return
`Stale`; the dependency's initializer ran once per root instance." If the owner prefers a
per-context image shared across roots, say that instead, and state that a capacity's `var` state is
then shared between agents; I prefer per-root because §6.7 already calls an image private.

### 3. (§6.7, lines 660 and 673; §7.6, line 1458; §7.7, line 1581; §16.1, line 3218) "Activation" has no definition, and `ActivationOpen`, `unload`, and `Cancelled{Unload}` use it three different ways

Full title: `ActivationOpen` is keyed to an undefined term and to the entry, though its stated
reason is that registers are shared by the image, and two other rules use the same word for
something else

**Problem:** The word "activation" decides three things and is defined nowhere:

- `Refused{ActivationOpen}` (lines 660, 1458): "an entry that already has an open activation in that
  instance". The only reason given is "two would share their registers". The text does not say
  whether an activation opens at `invoke` or at the first `pull` of a generator, whether an unclosed
  stream of a `GraphEntry` (which has already run to its `Halt`, §7.6) still counts, or whether a
  `Returned` call ever counts. The test list (line 3208) has one case and does not settle these.
- `unload` "is legal only at zero activations, open scopes, and streams" (line 673), and §7.5 says
  it returns `OpenScope` while any entry is open (line 1309). A context is thread-confined (§7.10)
  and a call either returns or becomes a stream entry, so no activation exists between ABI calls
  that is not an open stream or scope. "Zero activations" adds nothing, and a reader looks for a
  third thing that does not exist.
- `CancelReason::Unload` is reported "when the instance's source fired" (line 1581). The only thing
  that can fire an instance's source is `unload`, which is refused while any entry is open, and no
  call runs between ABI calls on that thread. So no running call can be cancelled by an unload, and
  the §16.1 case "reason `Unload` when the instance's source fired" (line 3214) cannot be written.
  Likewise "publish while an old activation runs" (line 3218) cannot be written, because `publish`
  needs an empty LIFO stack (§6.7, line 613).

The unit of `ActivationOpen` also does not match its reason. The registers that two activations
share belong to the image, not to the entry. A Vicon program's exports are `main` and one stub per
procedure, and they share `resultCell`, `VICON_HALT`, `failOp`, each procedure's result cell
(`procResultCells_`), and the bodies themselves (`X/vicon/compiler.cpp:889-902`, `:916`). A stream
open over stub `f` and a call of stub `g` in a nested scope pass the per-entry test and share every
one of those cells. The nested scope can only roll back (§7.5 rule 3), which may make the overlap
harmless, but then the same argument applies to a second call of the same entry, and the refusal
protects nothing. The document must pick: either sharing is the hazard and the unit is the image, or
rollback makes it safe and the refusal is not needed. As written it argues neither.

**Evidence:** Lines 660-661, 673-674, 1309, 1458-1459, 1581-1583, 3208, 3214, 3218;
`X/vicon/compiler.cpp:889-902,916`.

**Fix:** Define the term once, in §6.7, and key the rule to the image. Add after the **Instance**
bullet:

> An instance has an **open activation** from the `invoke`, `run`, or `query` that returns `Yielded`
> until the `close` of that stream. A call that returns `Returned` or `Failed` leaves none. While an
> instance has an open activation over any of its image-class exports, `invoke` and `run` of any
> image-class export of that instance are `Refused{ActivationOpen}`, because the exports of one
> image share its registers and result cells. A host that needs two walks of one image at once
> instantiates twice, which is priced above. `drain` is legal at any time. `unload` returns
> `OpenScope` while an entry is open, and that is its whole condition.

Then delete `CancelReason::Unload` (line 1386: `Cancelled` has no reason, or `Caller` alone if a
second reason is expected), reduce the instance-source sentence at line 1581 to the caller's token,
change the §16.1 "Outcomes" case to "cancellation is `Cancelled` and rolls back", and change
"publish while an old activation runs" to "publish while a callable bound to the old generation is
held". If the owner keeps `Unload`, name the path that fires it: a cross-thread `Runtime` request is
the only one that is consistent with §7.10, and it needs a line in that section.

## MINOR

- **m1.** (§11.4, lines 2606-2608) "A `Generator` ... when the procedure produces or suspends and a
  `Routine` over it otherwise" gives the compiler no test: every Vicon expression may produce zero
  or more results (`design/vicon-goal-directed-language.md:14`), and the compiler has no static
  notion of a procedure that never produces. An implementer will export every procedure as a
  `Generator`. Say so, and drop the `Routine` arm unless Vicon gains a bounded procedure form.
- **m2.** (§7.2, line 1066) The `read` comment says "a compound term refuses". It should say "a
  compound term or an unbound variable refuses", so the listing agrees with §7.3.
- **m3.** (§6.4, lines 487-493) The column "Symbol kinds" mixes axes: row one lists a call
  convention (`FrameRoutine`) beside symbol kinds, and row two says "wing-bound `Routine` and
  `Generator`". The class is a function of the convention for routine kinds and of the kind for
  `GraphEntry`, `Initializer`, `Fragment`, `PredicateSet`, `Data`, and `View`. Retitle the column
  "Kind or convention" and add that a `Generator` or `Routine` is shared exactly when its convention
  is `FrameRoutine` or `Host`.
- **m4.** (§6.4, lines 497-507; §7.7, lines 1601, 1639) A frontend author who meets
  `Malformed{WritesPublishedCode}` gets `blame` naming the export and no op, though §6.2 already
  numbers every instruction in the op enumeration. Carry the op's enumeration ordinal and which of
  the four tests fired (output wing, bound `New`/`Clone` output, mutating first input, `Linked`) in
  the fault's `message` or a field of `RefusalDetail`. The run-time twin (a local that holds a
  reference to a cell of `S`) is reported as `IdentityMismatch`, whose table row says "a locator's
  bytes hash to a different `ModuleId`" (line 1601). Add "or an export recomputed the id of a
  published module and it differs" to that row, so the author is not sent to look at a package.
- **m5.** (§7.2, line 1056; §9.5, line 2424) `readExport` of a `Data` export returns a `Reference`
  to a cell of the published module, and §6.4 says a write through such a reference is caught only
  at export. The refusal of a run-time write guard stands, and I do not re-raise it. Say in §9.5
  that a `Data` reference is read-only by convention, and that a host passes it to a callee that
  mutates its parameter at its own risk, so the sentence in §6.4 is the only warning a caller has.

VERDICT: NOT CONVERGED
