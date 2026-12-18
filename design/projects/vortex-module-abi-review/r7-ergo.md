# Round 7 critique: Programming Language Design & Ergonomics Expert (vortex-module-abi.md)

Paths below are relative to the repo root. Line numbers refer to `design/vortex-module-abi.md`
(revision 7) unless a path is given. `X/` is `apps/common/xanadu/`, `V/` is `X/vortex/`, and `Z/` is
`X/zigzag/`. Tally: 0 BLOCKING, 1 MAJOR, 5 MINOR.

Method: focused round 7. I read revision 7 against `r6-ergo.md`, `r6-disposition.md`, and the
earlier dispositions, and I re-raise no refused item. S5 (r4: `End` for a generator whose pc is on
an unexpected `Halt` or null) and the §18 refusal of a run-time write guard still stand, and nothing
below asks to change either. I re-tested the six areas named for this round against the document's
own rules and against the tree. I did not run a build.

## Status of previous BLOCKING/MAJOR findings

- R6.1 (a procedure's `write` leaves the stub at the wrong `Halt`, so the generator ends as `End`):
  RESOLVED. §11.4 (lines 2770-2792) gives every Vicon export, `main` and each stub, the program's
  own `YieldPoint{VICON_HALT, resultCell}` and the `goalFailOp()` resume, and defines a stub as the
  top-level call compiled with the program's plumbing. I re-read the tree: `Compiler::emitCall` tees
  a nested `write` to `plumbing().haltOp` with the value in `resultCell`
  (`X/vicon/compiler.cpp:800-823`), the call's produce continuation copies the callee's result cell
  into the sink and jumps outward (`:828-870`), bodies are emitted with `retResolve` as their
  continuation (`:927-931`), and `Driver::resume` yields from `haltOp` with `resultCell`
  (`X/vicon/driver.cpp:40-60`). So a stub's items are its produces and its `write`s in program
  order, all at one `Halt`. The reachability guard (§9.1, line 2442; §7.6, line 1581) walks spin and
  control-target edges, follows a `Call` to its continuation only, and requires `haltOp` reached and
  no `Return`. A stub passes: its `Call` continues at the produce continuation and its `Halt` is
  reached with no `Return` on the path. A body entered directly fails, with or without a `write`,
  because its continuation is `VICON_RET` (`:895`). `Return` with no caller frame leaves the pc on
  its absent spin successor, a null pc (`V/vortex_vm.cpp:4305-4322`), which is what the guard's
  rationale says. The §16.2 Vicon bullet tests both cases. See m5 for two wording points.
- R6.2 (`instantiate` builds dependency images the caller cannot name, share, or price): RESOLVED.
  §6.7 (lines 713-722) states one image per closure member with image code, owned by the root,
  released in reverse order at `unload`, one initializer run per root, and no sharing across roots.
  `dependencyInstance` is declared (line 1147), is registry-only (line 1418), and is the only `bind`
  route. §7.10 prices each dependency image (line 2045). §16.1 "Lifecycle" tests once-per-root, the
  answer, and `Stale` after `unload`. The edge cases of the non-owning handle are m1.
- R6.3 (`ActivationOpen` keyed to an undefined term, and `CancelReason::Unload` with no path):
  RESOLVED. §6.7 (lines 707-712) defines an open activation as the interval from a `Yielded` call to
  the `close` of its stream and keys the refusal to the image. `unload` is `OpenScope` while any
  entry is open, "and that is its whole condition" (line 729). `Cancelled` is `struct Cancelled {}`
  (line 1497), §7.7 (lines 1690-1696) says its only source is the caller's token, and the §16.1
  "Outcomes" row reads "cancellation is `Cancelled` and rolls back". No orphan mention of an unload
  reason remains (I grepped for `Cancel*` and "source fired"). The `ActivationOpen` test is now
  written (line 3394, "Scopes and streams"). Two wording points are in m3.

My round-6 MINOR findings are closed: m1 (every Vicon export is a `Generator`, line 2773), m2 (the
`read` comment says "a compound term or unbound variable refuses", line 1169), m3 (the §6.4 column
is "Kind or convention"), m4 (the static diagnostic carries the op ordinal and test in `message`,
line 533, and `IdentityMismatch` covers "the cells of a generation at export or `instantiate`" in
the §7.7 row), and m5 (moot: `readExport` no longer returns an alias).

## What the six areas look like after the re-test

- **Vicon stubs and the guard.** Sound against the tree (R6.1 above). The guard is a static test
  with a clear diagnostic, and it separates a stub from a body by the `Return` test, so it needs no
  list of frontend names.
- **Dependency instances.** The ownership model reads well and matches the price. The handle is one
  type for two kinds of record (m1).
- **Activation and `ActivationOpen`.** Defined once and keyed to the image. I tested whether the
  refusal protects anything, since a call above an open stream can only run in a nested scope that
  ends with `Rollback`. It does: an `Item` of a materialized stream is "valid until `close`" (§7.3),
  and it names image result cells that a second image-class call would overwrite while the host
  still holds the reference. I withdraw the doubt I raised in r6 MAJOR 3. The rule does make the
  "for each answer, call a routine" idiom of §7.5 rule 4 unavailable for two image-class exports of
  one instance, and neither section says so (m3).
- **`CancelReason::Unload`.** Cleanly gone.
- **`readExport`.** The copy rule is consistent with §6.4 and §7.5. The listing has the wrong return
  type, and the VPL case has no escape from the copy (m2).
- **A dynamic `WritesPublishedCode` failure.** The failure is reported at the wrong place for the
  frontends that matter most, and it carries nothing a frontend author can act on (MAJOR 1).

## BLOCKING

None.

## MAJOR

### 1. (§6.4, lines 520-524; §7.14, lines 2204-2208; §7.3, line 1270) A write to published code is reported only at `close`, after the host has acted, and names no origin

Full title: The trail scan runs "at each `Commit` end", which for every stream is `close(Commit)`,
so a VQL export call, a `GraphEntry`, and a generator report `WritesPublishedCode` after the host
has read and used the items, `Abandon` reports nothing, and the fault does not say what was written

**Problem:** §6.4 runs the scan "at each `Commit` end (`Returned`, `close(Commit)`)" and adds: "An
end that already truncates needs no scan. An `Item` read before the end may come from written code,
and the end then fails; a host that must not act on it closes first." §7.14 repeats it as step 1 of
the call ends. Test this from the frontend author's seat.

1. **Most calls are streams, and a stream's only Commit end is `close`.** Every VQL frame has a
   `Stream` result port, so every exported VQL def returns `Yielded` (§7.6, line 1541; §11.1, line
   2633). `run` of a `GraphEntry` is always `Yielded`. Both are materialized: the whole call, writes
   included, has finished when `invoke` or `run` returns. The host then reads the items, which §7.3
   keeps valid "until `close`". The scan does not run until `close(Commit)`. So for the production
   path of the first frontend, the host has read every item of a run that wrote published code
   before the fault exists. The advice "closes first" cannot be followed: `close` drops the
   `Reference` items of the stream even when it commits (§7.7, the `Item` comment), and for a
   materialized stream there is no later point to act from.
1. **`Abandon` is silent.** It truncates, so "needs no scan". A host that pulls one answer and
   abandons, which is the usual way to take a first result, never learns that the export writes
   published code. The author's emitter bug appears only on a run that happens to `Commit`. `invoke`
   that `Returned` reports it. The same program therefore passes or fails depending on which close
   the host chose.
1. **A backtracking stream acts on tainted items.** A `Generator` over a `WingRoutine` or a `query`
   runs code between pulls. After its first write to a published cell, every later `Item` is
   computed from modified code, and the host sees each of them as ordinary. A host that consumes `N`
   items and then commits gets the verdict after it has used all `N`.
1. **The fault carries nothing to act on.** For the static check the document names the export, the
   op's ordinal, and the test that fired (line 533). For the dynamic one it says only "ends the call
   as `Failed{Malformed, WritesPublishedCode}`" (line 521). `blame` is "where known" and the scan
   sees a cell number, never an op or a pc. The author gets the kind `Malformed`, which reads as
   "this module is bad", although the module's `ModuleId` still recomputes and the next call with
   other actuals may succeed. And the cause may not be the module at all: §7.3 line 1270 lets "a
   `Reference` that a frame returns" be passed back unchecked, so a host that hands a frame an
   earlier result that names a constant of `S` gets `WritesPublishedCode` from a call whose own code
   is clean. §7.3's bullet is titled "No alias into the module" and closes only `readExport`.
1. **`close` can now fail and is the one fallible call that is not `[[nodiscard]]`.** `invoke`,
   `run`, `query`, `pull`, and `beginScope` are (§7.5 rule 4). A host that ignores the
   `Result<void>` of `close(Commit)` also ignores the only report the design gives for a stream.

None of this asks for a write guard (the §18 refusal stands) or for a cheaper check. The trail scan
already visits each trail entry once. It is the point at which the scan's result is delivered that
is wrong.

**Evidence:** Lines 520-524, 1163 (`close` is `Result<void>`, not `[[nodiscard]]`), 1270, 1541,
2204-2208, the §7.7 `Item` comment, and the §16.1 "Serialization" row, whose WritesPublishedCode
cases say "at the call's `Commit` end" and test no stream. In the tree: `ArenaManifold::trail`
records the slot of any cell older than the innermost mark before it is written
(`Z/arena_manifold.cpp:2473-2495`), so the entries since a call's mark exist from the first write.
`wroteOlderCellSince(older, since)` already takes a second mark for exactly this "since the last
look" use (`:2540-2560`), and `trail_` truncates on a backtrack, so the position of the last scan
must be clamped to the trail size after the pull's resume `backtrack`. §7.8 already samples that
point for `Usage` ("the entry values are taken after the resume's `backtrack`").

**Fix:** Run the scan where the outcome is produced, not where the entry ends. Replace the sentences
of §6.4 from "At each `Commit` end" through "closes first" with:

> The scan runs before the host can see the outcome. A call that returns runs it at the return. A
> materialized stream (a `FrameRoutine` result, a `GraphEntry`) has run to completion when `invoke`
> or `run` returns, so it runs the scan there, and a hit makes the outcome `Failed`, never
> `Yielded`. A backtracking stream (a `Generator` over a `WingRoutine`, a `query`) runs it at each
> `pull` that would return an `Item` or `End`, over the entries added since that stream's previous
> scan, starting from the lower of the previous position and the trail size after the pull's resume
> `backtrack`, so each surviving entry is visited once. A hit ends that call or pull as
> `Failed{Malformed, WritesPublishedCode}` through `Rollback`, and the trail restores the slots.
> `close` runs no scan and cannot fail for this reason, so `Abandon` and `Commit` report alike.

Replace step 1 of §7.14 "Call ends" with "**Write scan.** Already done where the outcome was
produced (§6.4)." Change PR-22's accessor to take a position pair, not a `Mark`:
`struct WritePosition { std::uint32_t trailSize, shadowCount; }`,
`WritePosition writePosition() const`, and `forEachWriteSince(WritePosition, fn)`. A context keeps
one `WritePosition` per open stream. The cost is unchanged, one visit per surviving entry.

Give the fault an origin, computed on the failure path only. After a hit, the context runs the
visit-order walk of §6.4 once over the generation that owns the first written cell. It sets `blame`
to the export whose entry closure holds that cell and puts the cell's ordinal and `link` or `value`
in `message`, as the static check does with the op ordinal. If an actual of the call is a
`Reference` into a published range, `message` says which actual, so the author sees that the cause
is a result passed back and not the callee's code. Add to §7.7 one sentence: "This `Malformed` is
per call. It does not mark the module, and the next call reads the original code." Mark `close`
`[[nodiscard]]` anyway, since its failure kinds (`InvalidHandle`, a refused release) are real.

Add to §16.1 "Serialization": "a VQL def export that writes a cell of its module returns `Failed`
from `invoke`, not `Yielded`; a `Generator` over a `WingRoutine` that writes published code on its
second `Item` returns `Item`, then `Failed{WritesPublishedCode}`, and `close` succeeds; the same
program closed with `Abandon` after one `Item` is unaffected; the fault's `blame` names the export
and `message` the ordinal; a frame handed an earlier result that names a constant of its module
fails with `message` naming the actual".

## MINOR

- **m1.** (§6.7, lines 717-720; §7.2, lines 1146-1154; §7.4 table) `dependencyInstance` returns an
  `InstanceHandle`, the same type as the owning handle, and the text does not say what `unload`,
  `drain`, `release`, or `dependencyInstance` do when given the non-owning kind. `unload(dep)` must
  not free an image that the root still owns. Say that `unload` and `drain` of a dependency handle
  are `InvalidState`, that `drain` of the root drains the whole closure, that `release` of a
  dependency handle frees only its slot, that an id outside the closure is `MissingModule`, and that
  `dependencyInstance` of a non-root handle is `InvalidHandle`. The `bind` comment at line 1154
  ("not instantiated from the symbol's module") should read "not the instance of the symbol's
  module, or a dependency instance of it".
- **m2.** (§7.2, line 1158; §7.3, lines 1265-1270; §9.5, line 2577) `readExport` returns
  `Result<Value>`, but §7.3 says nothing the ABI returns is a `TextRef` and results are
  `OwnedValue`s, and `Value` has no owned text. Make it `Result<OwnedValue>`. Say that a `View`
  export returns a `ViewHandle` over the copy, and that the copy is bounded by the scope's budget
  (`readExport` has no `BudgetLimit` of its own), not "the call's cell budget". The §7.3 escape
  "reads it from a `FrameRoutine`" does not exist for VPL, whose only export is a `View` and which
  has "no function export" (§11.2), so a large VPL view costs `O(tree)` cells on every read. Say so
  in §9.5, so the VPL owner prices it.
- **m3.** (§6.7, lines 707-712; §7.6, lines 1567-1569; §7.5 rule 4, line 1406) The refusal text is
  placed only in the `WingRoutine` branch of the **Entry** bullet, so an implementer who follows
  §7.6 does not check it for `run`, a `Fragment`, or an `Initializer`, all image code. Move the
  check to the top of `invoke`/`run` ("an image-class callee while the instance has an open
  activation"). The definition says an activation starts at "an `invoke`, `run`, or `query` that
  returns `Yielded`", but `query` returns `Result<StreamHandle>` and is shared code, so write "over
  an image-class export" into the definition. Add to §7.5 rule 4 that "for each answer, call a
  routine" is unavailable when both are image-class exports of one instance, and why: the open
  `Item` references name image cells that the second call writes.
- **m4.** (§7.5 rule 2, line 1380) "open, drain, close" uses `drain` for pulling a stream to `End`,
  and `drain` is also the lifecycle call of §6.7 and §7.2. Say "pull to `End`".
- **m5.** (§11.4, lines 2775-2784) The stub is described as a `Call` of `procEntries_[name]`. The
  existing call lowering calls `procTargets_[name]`, the `VICON_PROC_ENTRY` `Nop`
  (`X/vicon/compiler.cpp:828-833,914,936`); `procEntries_` is the body head (`:937`). Either works,
  but name the one the stub uses, so that the digest and the reachability walk agree on the cells.
  Also state which procedures get a stub ("each procedure a host may call"): Vicon has no export
  marker today, so say whether it is every procedure or a new declaration.

VERDICT: NOT CONVERGED
