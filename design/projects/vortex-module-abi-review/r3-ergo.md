# Round 3 critique: Programming Language Design & Ergonomics Expert (vortex-module-abi.md)

Paths below are relative to the repo root. Line numbers refer to `design/vortex-module-abi.md`
(revision 3) unless a path is given. Tally: 0 BLOCKING, 6 MAJOR, 5 MINOR.

Method: I read revision 3 against my r2 findings, `r2-disposition.md`, and the standing refusals in
`r1-disposition.md`. I re-raise nothing refused (`ergo-m15` stays refused; the `Groups` refusal is
accepted as `U-Q5`). I then re-ran the new APIs against the document's own rules: `CallScope::end()`
and ownership transfer (§7.2, §7.5), the `OpenScope` refusal list (§7.5 rule 4), the `Stream`-port
host entry (§7.6, §9.1, §11.1), the `GraphEntry` run result (§6.6, §7.6), `expandTemplate` (§7.1,
§9.2, §12.3), and the capture-mode reduction (§9.1, §9.3, §17). I also re-counted the §12.3 template
(14, 19, 22, and 19 steps hold) and re-walked its branch ladder for `Absent`, `Bool`, mixed text and
number, and both mixed numeric orders. All of those paths reach the intended result. Revision 3
fixed most of what round 2 found. The new MAJOR findings are contradictions that the new text
introduced: scope destruction against stream ownership, the pc-based outcome classification against
the declared result kinds, and the template's own `Jump` against the legality rule.

## Status of previous BLOCKING/MAJOR findings

- R2.1 (`IsAbsent` in the `add` template): RESOLVED. The template no longer calls `IsAbsent`. §12.2
  declares the four new rows `Plain`, `meshRunnable`, and not `readsHostState`, with the reason, and
  OAF-12 tests the legality rule. Finding 5 below is a different legality failure in the same
  listing.
- R2.2 (step price understated): RESOLVED. §12.3 prints a 26-instruction listing and the counts 14,
  19, 22 (and 19 refused). I recounted each from the listing and they match. §12.6 states that the
  template fails the gate as written, and U-Q1's default keeps opcodes 58 and 65.
- R2.3 (`invoke` refuses every VQL frame): PARTLY. `Stream` ports are now supported, the context and
  capture ports are hidden, and `Groups` stays refused under U-Q5. Three defects remain: the result
  kind of a VQL def is stated two ways (finding 3), the presence flag ports are counted as formals
  and the `Absent` and `StreamHandle` actuals have no rule (finding 4).
- R2.4 (no definition of the template instantiation entry): PARTLY. `expandTemplate` and its types
  exist (§7.1) and the name no longer collides with `instantiate`. It is missing from the
  `OpenScope` list that its own rule requires, and it takes an `InstanceHandle` with no stated use
  (finding 6).
- R2.5 (`run` of a `GraphEntry` undefined): PARTLY. §6.6 and §7.6 now say `Yielded` over the output
  slots. The outcome classification in §7.6 still says a finished graph is `Returned` (finding 3).
- R2.6 (scope and stream ownership contradict each other): PARTLY. One owner at a time, transfer on
  yield, and a fallible idempotent `end()` are in (§7.5 rules 2 and 3). Rule 1 and the last sentence
  of rule 3 still contradict rules 2 and 3 (finding 1), and the stream's state after a terminal pull
  is not stated (finding 2).
- R2.7 (result and `read` lifetimes): RESOLVED. `TextRef` is input only, `read` and results are
  `OwnedValue`, the `retain` sentence is gone, and a `Reference` is valid only while its scope is
  open (§7.3, §7.4). The rule says nothing about references handed out by a `pull`; that is part of
  finding 2.
- R2.8 (three of four `CaptureMode`s have no consumer): RESOLVED. The core has one capture behavior,
  `CaptureSlot` is a name, and the other three are reserved in §17 (`ext.resources`,
  `ext.migration`). Some stale names remain; they are polish (finding 7).

The five round-2 MINOR findings (fault-name table, descriptor redundancy, `Runtime::release`, root
budget wording, missing-argument mapping) are all RESOLVED: §7.7 has one fault table, `entry` and
`predicate` are deleted, `Context::release` is thread-confined and `bind` returns `InvalidHandle`
for another module's instance (§7.2), §7.8 has a root-default table and says a scope budget is a
sub-ceiling (§7.13), and §9.1 maps `minFormalCount == 0` to `Optional` with an empty stream.

## BLOCKING

None.

## MAJOR

### 1. (§7.5, lines 1102, 1115-1124) A scope with an open stream closes and poisons

Full title: Destroying a scope with an open stream both closes and poisons. `end()` closes streams
above the scope, but rule 1 and the destructor sentence say it must not, and an ordinary early
return poisons the context

**Problem:** Three sentences in §7.5 cannot all hold.

- Rule 1 (line 1102): "`pull`, `close`, `invoke`, `run`, `query`, and ending a scope act only on the
  innermost entry. Any other target returns `FaultKind::NotInnermost`."
- Rule 2 (line 1114): after a call yields, the scope "is not innermost until the stream is closed".
- Rule 3 (lines 1115-1124): `end()` "first closes any stream entries above the scope, in reverse
  order". The destructor calls `end(Commit)`. Then: "A `CallScope` that is destroyed while it is not
  innermost is the same violation and poisons the context".

By rule 2, a scope with an open stream above it is not innermost, so rule 1 refuses its `end()` with
`NotInnermost`, and rule 3's last sentence poisons the context when its destructor runs. By rule 3's
first sentences, the same `end()` succeeds and closes the stream. The conformance row (line 2761)
tests the second reading ("`end()` with open inner streams closes them in reverse").

The consequence is the common error path. A host opens a scope, calls `invoke`, gets `Yielded`, hits
an error and returns early. `StreamHandle` is a plain handle with no destructor, so nothing closes
the stream, and the `CallScope` destructor runs with a stream above it. Under the poison sentence
that leaves the context permanently in `InvalidState`, with no recovery path other than destroying
the context. A `std::vector<CallScope>` destroys its elements in forward order and hits the same
rule (the document tells the caller to avoid that, at line 1124). Poisoning is a reasonable answer
to a protocol violation, but here the violation is a missing `close`, which the runtime can repair
with a rollback.

**Evidence:** Lines 740-760 (`CallScope`, `end`), 1102, 1114, 1115-1124, 2761. `StreamHandle` is an
`OpaqueHandle` (line 835) with no owner type.

**Fix:** Pick one model and state it once.

1. Recommended: ending a scope unwinds everything above it. Replace rule 1's "and ending a scope"
   with "`pull`, `close`, `invoke`, `run`, and `query` act only on the innermost entry", and add:
   "`end()` of a scope ends every entry above it in reverse order: streams are closed with
   `Abandon`, and any inner `CallScope` is ended as with `Rollback`, and its object then reports
   success from a later `end()` and from its destructor. Only a refused close poisons the context."
   Delete the last sentence of rule 3 and the forward-order warning. This removes the poison from
   every path except a failing close.
1. Alternative: keep poisoning for a destroyed non-innermost scope, but say that "innermost" means
   "no `CallScope` above it", so a stream above it does not count, and `end()` and the destructor
   close the streams. Then rule 2's "not innermost" must read "cannot take a call".

Add conformance rows: early return with a stream open leaves the context usable; a vector of nested
scopes destroyed in forward order leaves it usable.

### 2. (§7.5 rule 2, §7.7, line 1114, 1313-1330) Stream state after a terminal `pull` is unstated

Full title: The stream state machine is missing: what stays open after a terminal `pull`, what is
legal above an open stream, and how long an `Item` reference lives

**Problem:** Rule 2 makes the scope unusable until the stream is closed (line 1114). §7.7 lists the
four pull outcomes (line 1317) and says nothing about what the stream is afterwards. An implementer
must decide, and the host code that follows differs by decision:

- After `End`, is the stream entry still on the stack? The conformance row says "open, drain, close"
  (line 2761), which implies `close` is still required, but §7.2 says a double release is
  `InvalidHandle`, and `close` after an auto-closed stream would be that. If the stream closes
  itself at `End`, the row is wrong.
- After a `Failed` or `Cancelled` pull (§7.7 says a cancelled call "rolls back through its entry's
  `backtrack`"), is the stream still pullable, closed in place, or poisoned? A host loop needs to
  know whether to call `close` or whether the scope is already free.
- Is `beginScope` legal while a stream is open? §7.5 lists the operations restricted to the
  innermost entry and omits `beginScope`. The natural host loop, "for each answer of this query,
  call a routine", needs a second scope above the stream, because `invoke` on the first scope
  returns `NotInnermost`. Nothing says this is allowed, and the `OpenScope` list (rule 4) refuses
  the minting operations while any scope or stream is open.
- `pull` backtracks into the generator's last choice point, which truncates every cell minted since
  that point (§7.5, "What a scope is"). An `Item` whose value is a `Reference` to such a cell is
  invalid after the next `pull`. The document says a `Reference` is valid "only while that scope is
  open" (line 1021), which overstates it for stream items, and the registry rule drops handles only
  "at the end of a scope" (§7.4). The epoch witness would make the handle `Stale` rather than
  aliasing, so this is a documentation and API-contract gap, not memory unsafety. VQL answers that
  are cell references are the normal output of a node query, so a host that collects items and reads
  them later will hit it.

**Evidence:** Lines 1021, 1114, 1317-1330, 1070 (§7.4 scope-bound handles), 2761. `StreamOutcome`
has no terminal-state field.

**Fix:** Add a short state table to §7.7 and one sentence to §7.4.

| Stream state | Enter by              | `pull`                    | `close`                   | Scope usable |
| ------------ | --------------------- | ------------------------- | ------------------------- | ------------ |
| Open         | `Yielded`, `query`    | `Item`, `End`, or failure | pops the entry            | no           |
| Done         | `End`                 | `End` again               | pops the entry (required) | no           |
| Broken       | `Failed`, `Cancelled` | the same outcome again    | pops the entry (required) | no           |

State that `close` is required after every outcome and is never a double release for the first call,
that `beginScope` is legal above an open stream (a new scope is a new entry above it), and add to
§7.4: "A `Reference` in an `Item` is valid until the next `pull` or `close` of its stream. A host
that keeps a value reads it into an `OwnedValue` scalar or text first." Add the interleaved case
(pull, nested scope, call, end the nested scope, pull) to §16.1.

### 3. (§7.6, lines 1274, 1305; §11.1, 1980) The pc classification contradicts result kinds

Full title: The outcome classification returns `Returned` for `GraphEntry` and for `Stream`-result
frames, and §11.1 exports VQL defs as `Routine` though §9.1 makes them `Generator`

**Problem:** §7.6 classifies by where the run stopped: "`success` with the pc on the trampoline's
own `Halt`, or `nullopt` for a graph that finishes, is `Returned`" (line 1305). Two rules written in
the same section require `Yielded` for exactly those cases.

- A `GraphEntry`: "`run` of a `GraphEntry` always returns `Yielded`. The entry runs to its `Halt`"
  (line 1274). A finished graph is `Returned` by line 1305 and `Yielded` by line 1274. The
  classification text also covers a `GraphEntry` that has no trampoline.
- A frame with a `Stream` result port: "is a `Generator` and returns `Yielded`" (§7.6) and "has no
  yield point because its results are materialized" (line 1301). Its run ends at the trampoline's
  `Halt`, so line 1305 classifies it `Returned`. No branch of the classification can produce
  `Yielded` for it.

The same defect shows at the export level. VQL's def frame has a `Stream` result port
(`apps/common/xanadu/vql/compile_call.cpp:1660`), so by §9.1 ("A `Stream` result port ... makes the
symbol a `Generator`", line 1756 comment; validity row for `Generator`) every VQL def is a
`Generator`. §11.1 (line 1980) still says library mode exports defs "as `Routine` symbols with the
`FrameRoutine` convention", and the `Routine` row of the validity table says `Returned`. §16.1 (line
2765\) has both "an exported VQL def with `Stream` ports returns one item through `invoke`" and "a
`Stream` result port is `Yielded` and ends in `End`". Round 2 finding 3 asked for the Generator
form, and the disposition accepted it (E12), but §11.1 was not updated. A `ClosureTemplate` row also
says `Returned`; I did not verify the result port kind of VQL's lambda frames, and the text does not
say.

**Evidence:** Lines 1274, 1301-1310, 1756, 1815-1817 (validity table), 1980, 2765;
`apps/common/xanadu/vql/compile_call.cpp:1660`
(`spec.resultPorts.emplace_back(resultSlot, FramePortKind::Stream)`).

**Fix:** State that the symbol kind and descriptor choose the outcome kind, and that the pc only
separates cases inside it. Replace the classification bullet with:

- "The outcome kind comes from the descriptor, not the pc. `Routine`, `HostRoutine`,
  `ClosureTemplate`, `Fragment`: `Returned`. `GraphEntry` and `Generator` over a `FrameRoutine`:
  `Yielded` over the materialized outputs or result register. `Generator` over a `WingRoutine`: the
  pc decides between yield `Halt` (`Yielded`) and the finish (`End` at the next pull). The pc on the
  scope's sentinel is `Failed{NoSolution}` for `invoke`, `End` for `pull`."

Change §11.1 to: "a def whose frame has a `Cell` result port is a `Routine`; one with a `Stream`
result port, which is every VQL def today, is a `Generator` over `FrameRoutine` and `invoke` returns
`Yielded`." Fix the §16.1 row to "returns `Yielded` with one item, then `End`". State the result
kind of VQL lambda frames in the `ClosureTemplate` row. This is the same change the round-2 fix
asked for, applied to the two places it missed.

### 4. (§7.6 lines 1255-1264, §9.1 line 1794) Stream-port actuals leave three cases open

Full title: Stream-port actuals: presence ports count as formals, and `Absent` and `StreamHandle`
actuals have no rule

**Problem:** The host entry for `Stream` ports binds one `Value` to a one-item stream (line 1259).
Three cases are left open, and VQL's frame shape hits all three.

- **Presence flags.** VQL gives each defaulted parameter an extra `Cell` argument port, the presence
  flag, directly after its `Stream` port (`apps/common/xanadu/vql/compile_call.cpp:1693-1699`). Row
  A of §9.1 says "every other port is a formal" (line 1794). Taken literally, a def with one
  defaulted parameter has two formals, the stream port and a `Cell` port named by nothing, and a
  host must pass a Bool for the second. §9.1 line 1782 intends the flag to become `Presence`, but no
  sentence says the derivation consumes the flag port, and no sentence says the ABI sets it from
  whether an actual was supplied.
- **`Absent` as an actual.** For a `Cell` port `Absent` is an explicit "no value". For a `Stream`
  port it could mean an empty stream, a one-item stream holding `Absent`, or a refusal. §7.3 says an
  empty stream is not `Absent`, and §7.6 says only that a missing `Optional` actual is an empty
  stream. A host that passes `Absent` for an optional argument gets one of three behaviors depending
  on the implementer.
- **A `StreamHandle` actual.** `Value` has a `StreamHandle` alternative. For a `Stream` port the ABI
  could pass the stream through (the only way a host could supply several values), or wrap it as one
  item. The text says "one `Value`" and "one-item stream", which implies the wrap, and a wrapped
  stream handle would then be a nested LIFO entry that §7.5 does not allow.

The context port is "bound by the runtime" (line 1262) with no statement of what it is bound to;
VQL's ambient `.` is the context port (`compile_call.cpp:1659,1704`).

**Evidence:** `apps/common/xanadu/vql/compile_call.cpp:1659-1704`; lines 1259-1263, 1782, 1794.

**Fix:** Add to §7.6 "Ports": (a) "A `Cell` port that is a presence flag is not a formal. Derivation
folds it into `Presence::Optional`, and the ABI sets it to `true` exactly when the formal received
an actual." Edit row A to "every other port that is not a presence flag is a formal". (b) "An
`Absent` actual for an `Optional` formal is the same as no actual. For a `Required` formal it is
`Refused{PresenceMismatch}`." (c) "A `StreamHandle` actual is refused with
`Refused{WrongValueClass}`; one `Value` is one item. A host that must pass several values uses a
`Variadic` formal." If the owner wants a pass-through, say so and state the LIFO rule it needs. Bind
the context port to the empty context, as round 2 assumed, in one sentence.

### 5. (§9.2, line 1861; §12.3, lines 2265-2272) `Jump(END)` has no target in the template

Full title: `Jump(END)` in the `add` template targets a position after its last instruction, which
the §9.2 legality rule forbids and `expandTemplate` cannot remap

**Problem:** §9.2 admits a control-target opcode only if it is a `Jump` or `Branch` "whose target
resolves inside the template". §12.3 says "the only control-target opcodes are `Branch` and `Jump`
aimed inside the template; and it ends by falling through". The listing has two `Jump(END)` (lines
22 and 25 of the listing, file lines 2265 and 2269) and a label `END:` after the last instruction
with no instruction on it (file line 2272). `Jump` takes a target operand that is a cell
(`apps/common/xanadu/vortex/opcode_table.hpp:698-707`, `ControlTarget{.operand = 0}`), so `END`
needs a cell to name. The only cell after the last instruction is the compiler's own `VqlBoxScalar`,
which is outside the template. `expandTemplate` returns `first` and `last` and splices after it
(§7.1), so at expansion time the target cell does not exist. The result is a template that fails its
own verify-time predicate, or an expansion that cannot remap its two exits. This is the same class
of defect as round-2 finding 1, in the same listing.

**Evidence:** `design/vortex-module-abi.md:1861,2265,2269,2272,2287`;
`apps/common/xanadu/vortex/opcode_table.hpp:698-720` (`Jump` and `Branch` take a target cell
operand); `Nop` is `meshRunnable` with no operands (`opcode_table.hpp:750-761`).

**Fix:** End the template with an explicit join instruction and aim both `Jump`s at it:

```text
    END:
27  Nop
```

`Nop` already exists, is `meshRunnable`, and takes no operands. State in §9.2 that a template's last
instruction is its join, so every exit target is a cell of the template. The price is one more step
on every path (15, 20, 23 with the box) and one more instruction and cell per `+` (28 and 52), so
update the §12.3 counts, the artifact formula (`floor(512 / 52)` = 9 additions), and U-Q1. If the
owner prefers a template with no `Nop`, drop the `Jump`s by making each non-`SAME` block end the
template, which is longer. Do not leave a label with no cell. Also say which of the three `out =`
lines is "the single publication point" that §9.2 requires (finding 11).

### 6. (§7.1, line 812; §7.5 rule 4) `expandTemplate` is missing from the `OpenScope` list

Full title: `expandTemplate` mints cells but is not on the `OpenScope` list, and its
`InstanceHandle` has no use

**Problem:** §7.5 rule 4 says the ABI "refuses, with `FaultKind::OpenScope`, every operation that
mints cells and is not tied to a scope while the stack is non-empty", and lists six operations. The
doc says `expandTemplate` copies the template's cells into `into`, and "`into` and `owner` may be
one arena or two" (§7.1). When they are one arena, the copied cells lie above any open mark and are
truncated when it is released, which is exactly the defect rule 4 describes. In the VQL engine one
arena holds the compiler's graph and the session, so an open stream from an earlier query and a
compile of the next query is a normal REPL sequence. `expandTemplate` is not in the list, and its
fault list (line 809-811) has no `OpenScope`. The conformance row for minting under open marks (line
2762\) does not include it either.

The signature also takes an `InstanceHandle`. The template has no runtime entry, a `SymbolHandle`
already names a generation (`resolve` takes a `ModuleSetHandle`), and the text says `expandTemplate`
"runs no code" (line 819). The only way to get an `InstanceHandle` is `instantiate`, which runs
initializers, mints cells, and is refused while any scope is open. A compiler therefore has to
instantiate `std:vql` before it can expand a template, for no stated reason.

**Evidence:** Lines 809-812, 819, 1125-1135 (rule 4), 2762.

**Fix:** (a) Add to §7.1: "If `into` is the arena of `owner`, `expandTemplate` returns
`FaultKind::OpenScope` while any scope or stream is open; if it is another arena it has no such
refusal." Add it to rule 4's list and to the §16.1 row. (b) Drop the `InstanceHandle` parameter, or
state what it binds. Recommended: drop it, so that `std:vql` needs no instance and a compile does
not depend on `instantiate`. Update the §12.1 sentence and the type index.

## MINOR

### 7. (§6.2 lines 319 and 349; §9.3; §11.1 line 2003) Stale capture-mode names remain

§6.2 lists "capture mode" among the closed enumeration fields (line 319) and the ten §9.1 dimensions
include `mode` (line 349), but §9.1's capture record has only a name, so `+d.module.mode` is a
registered dimension that nothing writes (PR-12's count of 34 includes it). §11.1 says a lambda uses
"`createCallable` with `SnapshotMembership`" (line 2003), which is no longer an enumerator. §9.3
says "a descriptor that names one is refused as `Unsupported`", but no descriptor field can name a
reserved mode; the only spelling is a required payload or extension record that `verify` already
refuses with `ExtensionDetail`. `createCallable` takes `Value` captures, so the text should also say
that a scalar or text capture is copied into a fresh scope cell and only a `Reference` capture is
shared live. Remove `mode` (33 names), rewrite the §11.1 phrase to "snapshot of membership", and
change §9.3's sentence to "a module that requires `ext.resources` or `ext.migration` for such a mode
is refused as `Unsupported` with an `ExtensionDetail`".

### 8. (§7.2, line 938) `read(CellHandle)` has no scope, so its `Reference` has no lifetime

`read` takes a `CellHandle` and no `CallScope`, but §7.3 says a `Reference` from `read` "is valid
only while that scope is open" (line 1021). Which scope? A cell handle from `adopt` or the
context-level `makeScalar` outlives every scope, and a reference read from it has no stated
lifetime. Say: "A `Reference` returned by `read` is valid for as long as the `CellHandle` it was
read from, and `Stale` once that handle's witness fails."

### 9. (§7.6 line 1237, `Invocation`) A dropped `Yielded` leaks a stream that blocks the scope

`Invocation` is a value with a `StreamHandle` inside and no destructor, so a caller who ignores the
result of `invoke` or `run` leaves the stream open and the scope unusable (`NotInnermost`). Mark
`invoke`, `run`, `beginScope`, and `end` `[[nodiscard]]` (`Result` already should be), and say in
§7.5 that `end()` is the recovery for a leaked stream.

### 10. (§6.6, line 503; §7.6, line 1274) A stream-valued `GraphEntry` output has no rule

"Items are the values of the declared output slots" is clear for scalar slots. `ScalarRead` refuses
"a stream or iterator" (line 2210), so such slots exist in VQL graphs. State whether a stream-valued
output is flattened into the items (recommended, because a nested `StreamHandle` would be a second
LIFO entry) or refused. I could not verify from the tree how VQL's compiled `main` lays out its
outputs, so the statement is a question for OAF-12's `run` test.

### 11. (§9.2, line 1881; §12.3) "Single publication point" versus three writers of `out`

The listing assigns `out` on three paths (listing lines 21, 24, 26). §9.2 requires "a single
publication point". Say that the rule means one declared result slot, which every path writes
exactly once, and add "exactly once on every path" to the legality predicate so a reviewer can check
it, or say that the point is the emitter's `VqlBoxScalar` that follows the join.

VERDICT: NOT CONVERGED
