# Round 2 critique: Programming Language Design & Ergonomics Expert (vortex-module-abi.md)

Paths below are relative to the repo root. Line numbers refer to `design/vortex-module-abi.md`
(revision 2) unless a path is given. Tally: 0 BLOCKING, 8 MAJOR, 5 MINOR.

Method: I read revision 2 against my r1 findings and `r1-disposition.md`, then re-executed the §12.2
and §12.3 worked example against the document's own rules (§9.1 types, §9.2 legality, §12.2 rows)
and against `apps/common/xanadu/vortex/opcode_table.hpp`. I also tested the call protocol (§7.2,
§7.5, §7.6) against the VQL frame emitter (`apps/common/xanadu/vql/compile_call.cpp`). I did not
re-raise `ergo-m15` (refused: names are opaque, and `apps/common/xanadu/vortex/logic_relations.cpp`
and its test require it); I have no new evidence against that ruling. Revision 2 fixed most r1
problems. The new MAJOR findings are mostly defects the rewrite exposed: the worked example breaks
the legality rule that revision 2 added, and the call protocol cannot reach VQL's own frames.

## Status of previous BLOCKING/MAJOR findings

- ergo-M1 (`CellHandle` undefined, no read/create path): RESOLVED. `CellHandle` is in the alias list
  (line 676); `adopt` (§7.1), `makeScalar`, and `read` exist (lines 750-751). The `Context::promote`
  and `PortableValue` ask was refused with a stated reason (disposition §6.2; `copyFor` table at
  §7.3). New lifetime gaps in the same area are finding 7.
- ergo-M2 (four symbol kinds had no ABI operation): RESOLVED. §6.6 names one entry point per kind;
  `run`, `readExport`, `query`, `lookup`, and `describe` exist (lines 734-760). The result of `run`
  is still undefined, which is finding 5.
- ergo-M3 (no defaults, hostile zero values): RESOLVED. `Determinism*` left the core, `nullopt` in
  `BudgetLimit` is defined (line 1072), `RuntimeLimits` has priced defaults (§7.8), and
  `instantiate` covers the dependency closure atomically (§6.7). The one-call helper is deferred to
  U-Q14 with a default; I accept that. Two wording gaps remain (finding 12).
- ergo-M4 (three encodings for multiple results): RESOLVED. §7.6 has one rule per arity,
  `ZeroOrMore`, `Pending`, `maxItems`, and the `Stream` result bit are gone, and
  `UnsupportedCloseMode` exists.
- ergo-M5 (`RoutineDescriptor` overlaps, no named-actual flag): RESOLVED. `NamedActuals`, the
  validity matrix, derived counts, and the dropped `ClosureDescriptor` are all present (§9.1). The
  derivation table still mixes symbol kinds with conventions (finding 10).
- ergo-M6 (`Cancelled` drops effect outcome, `Fault` lacks detail): RESOLVED. The owner ruling keeps
  `Cancelled` as the single outcome and reserves effects (§7.7, line 1046); `Fault` now carries a
  typed `FaultDetail`. The two spellings of "not found" faults are finding 9.
- ergo-M7 (closure and scope lifetime rules): PARTLY. `createCallable` takes `InstanceHandle` and is
  inside `class Context`; scopes are strictly LIFO (§7.5); the VQL-named capture mode was renamed.
  The borrow-escape rule is unimplementable as written and the mode has no consumer (finding 8), and
  the scope and stream ownership text contradicts itself (finding 6).
- ergo-M8 (VQL session-definition model contradicted itself): RESOLVED. §11.1 and §13.2 now agree:
  the overwrite map stays, interactive use publishes nothing, session export has no dependency on an
  earlier export, and old closures keep their body.
- ergo-M9 (worked examples not expressible in own descriptor types): PARTLY. `Slot` exists, one
  module `std:vql` holds all exports, `ScalarKind` uses `ValueClass` ordinals, and `reverse` is
  gone. Retesting the template shows it violates the new §9.2 rule (finding 1), its step price is
  wrong (finding 2), and the compiler-side instantiation entry it depends on has no definition
  (finding 4).

## BLOCKING

None.

## MAJOR

### 1. (§12.3, line 1717) The `add` template uses `IsAbsent`, which §9.2 forbids

**Problem:** §9.2 (lines 1363-1380) admits an opcode into an inline template only if its
`OpcodeInfo` has `meshRunnable`, `family == Plain`, and none of `stream`, `readsHostState`,
`impure`, or `sourceMutatingFrom`. §12.3 line 1734 then states "Every opcode in the template is
`meshRunnable`, `Plain`, and not `stream`, `readsHostState`, or `impure`". The template at line 1717
calls `IsAbsent` twice. `IsAbsent` sets `readsHostState` and is not `meshRunnable`. Verify under
§6.7 would therefore reject the document's own flagship template, and §12.6 (line 1999, "Mesh
sealing sees only primitive opcodes") would be false for every VQL program containing `+`, because
mesh refuses `IsAbsent` by name.

The same section does not say which `Family` the four new rows (`ScalarKind`, `ScalarRead`,
`Int64ToDoubleExact`, `ScalarAddChecked`) belong to. The three existing scalar-leaf rows the doc
builds on (`VqlString`, `VqlAdd`, `VqlBoxScalar`) are `Family::VqlScalar`, not `Plain`
(`apps/common/xanadu/vortex/opcode_table.hpp:1107-1131`). Any new row placed beside them would also
fail the `Plain` rule.

**Evidence:** `apps/common/xanadu/vortex/opcode_table.hpp:1583-1593`: the `IsAbsent` row has
`.readsHostState = true` and `.meshRefusal = kMeshCellReference` and no `.meshRunnable`, with the
comment "Reads the VM's reference table, which no sealed form has". `Eq`, `And`, `Or`, `Not`,
`Branch`, `Jump`, and `Assert` are `meshRunnable` and not `readsHostState`
(`opcode_table.hpp:516-525,576-605,698-720,783-793`), so only `IsAbsent` fails.

**Fix:** Delete both `IsAbsent` calls. `ScalarKind` already returns `Absent` (ordinal 0) for an
empty reference, so the guard becomes
`Assert(And(Neq(kl, 0), Neq(kr, 0)), "VqlAdd requires strings or numeric scalar values")` after the
two `ScalarKind` reads (reorder the template so the kind reads come first). State in §12.2 that the
four new rows are `Plain`, `meshRunnable`, not `readsHostState`, and add a test in OAF-12 that runs
the §9.2 legality check over every template the card ships.

### 2. (§12.3, lines 1739, 1798) Step price understated; the template exceeds its own gate

**Problem:** The text says the template is "about twelve" steps, "about 6 times" today's two steps,
and recommends a gate of 8 times. Counting the pseudocode on the shortest path (Int64 plus Int64)
gives 20 steps: two `ScalarRead`, two `IsAbsent`, `Or`, `Not`, `Assert`, two `ScalarKind`,
`Eq(kl, kr)`, the three-way membership test (three `Eq`, two `Or`), `And`, `Branch`,
`ScalarAddChecked`, `Jump` to the join, and `VqlBoxScalar`. The text's own parenthetical omits
`Not`, the membership test (line 1727 says it is "two `Eq` tests joined by `Or`", but it has three
alternatives), `And`, and `Jump`. That is 10 times today's two steps, so the example fails the owner
gate that §12.6 recommends (multiple 8) before any benchmark runs. The mixed Int64 and Double path
adds an `Eq` chain and a second conversion step. The disposition (§9) named this estimate as
unmeasured; it is not just unmeasured, it is wrong in the direction that flatters the design.

**Evidence:** Lines 1717-1731 and 1739-1742; gate at lines 1796-1800. Each opcode in the template is
one VM step under the cost rule the section itself quotes (one cycle per step).

**Fix:** Restate the count from the final template (after finding 1's fix; the `IsAbsent` removal
saves two steps). Then either (a) shrink the template so the common path fits the gate, for example
one new row `ScalarKindPair(l, r)` returning a single small ordinal (0 text-text, 1 int-int, 2
double-double, 3 int-double, 4 double-int, 5 refuse) and one `Branch` ladder on it, about 10 steps
total, or (b) keep the template and set the recommended gate default above the real multiple. State
the count as a range (common path and worst path) so U-Q1's numbers rest on the artifact.

### 3. (§7.6 line 957, §11.1) `invoke` refuses every VQL frame, so no VQL export is host-callable

**Problem:** §7.6 line 957 says `Context::invoke` "accepts `Cell`-class ports only" and refuses a
descriptor with `Stream` or `Groups` ports with `Refused{UnsupportedPort}` "until a host consumer
exists" (U-Q5). The VQL native frame emitter gives every frame a `Stream` context port as its first
argument, `Stream` capture ports, `Stream` parameter ports, a `Stream` result port, and a `Groups`
port for a runtime rest parameter. Only the optional-presence flag is a `Cell` port. So no VQL `def`
or closure descriptor ever passes the check, and the document's §11.1 claim that library `def`s
export as `Routine` symbols callable through `Context::invoke` (§6.6 table, line 441) cannot hold
for the primary frontend. The "no host consumer" premise of U-Q5 is also false: `vquery` is the host
that would call an exported def. Two related gaps follow. `FormalParameter` has no way to mark the
ambient context port and the capture ports as non-formal, so the derived `parameters` vector for a
VQL def would contain hidden ports that a caller must supply. And `ResultArity` (`ExactlyOne`,
`ZeroOrOne`) cannot express a `Stream` result, while §7.6 says anything multi-valued is a
`Generator`, but §11.1 exports defs as `Routine`.

**Evidence:** `apps/common/xanadu/vql/compile_call.cpp:1657-1701` (argument ports: context `Stream`,
captures `Stream`, parameters `Stream`, rest `Groups`, presence `Cell`; result port `Stream`);
`apps/common/xanadu/vortex/vortex_vm.hpp:197-203` (`PreparedFrameArgument::cells` "carries Cell or
Stream values", so a one-item stream is an existing argument form). VLACE frames use the same
`Stream` argument ports (`apps/common/xanadu/vlace/lower_kernel.cpp:381,552`).

**Fix:** Pick one rule and write it into §7.6, §9.1, and §11.1.

1. Recommended: an ABI actual for a `Stream` port is one `Value`, and the ABI prepares it as a
   one-item stream (a `PreparedFrameArgument` with one cell). The ambient context port is bound to
   the empty context and the capture ports come from the callable; both are omitted from the derived
   `parameters` (the capture ports appear only in `captures`). A `Stream` result port makes the
   symbol a `Generator` over `FrameRoutine` (already legal in the §9.1 matrix) and `invoke` returns
   `Yielded`. `Groups` stays refused (U-Q5 narrows to `Groups`). §11.1 then exports a def with a
   `Stream` result as a `Generator`, and one with a `Cell` result as a `Routine`.
1. Alternative: state that VQL frames are callable only from compiled code through `InvokeFrame`,
   delete the host-callable claim from §6.6 and §11.1, and rewrite U-Q5 to say the VQL REPL is not a
   consumer.

Add a conformance row (§16.2) that calls an exported VQL def through the ABI and checks one result.

### 4. (§7.6 line 963, §9.2) The compiler-side template instantiation entry has no definition

**Problem:** §7.6 says `bind` on an inline template "refuses with `Unsupported`; the compiler
reaches it through `instantiate()` (§9.2)". §9.2 never defines `instantiate()`. The producer header
(§7.1) lists `ModuleBuilder` and `adopt` only, and `Context::instantiate` (line 733) is the module
instance operation, so the bare name already means something else. The headline worked example
(§12.1, "the compiler resolves `std:vql/add` directly") needs exactly this entry: it must take a
published template (cells owned by the module), clone it into the compiler's own graph, remap
control targets, and bind actual slots. Which header, what arguments, which arena owns the template
cells (§7.10 says a runtime has "one context that owns module cells" until OAF-14), and which fault
returns on a legality failure are all unspecified. OAF-12's scope (line 1992) says "inline-template
validation and instantiation" with no API. The implementer has nothing to build against for the one
mechanism the VQL extraction depends on.

**Evidence:** Lines 733-760 (`Context` members), 580-600 (producer surface), 963-964, 1363-1380.

**Fix:** Add to the producer header (§7.1), where `CellRef` is allowed, a named operation:

```cpp
struct TemplateActuals { std::span<const zigzag::CellRef> operands;   // one per Slot parameter
                         std::span<const zigzag::CellRef> results; }; // one per Slot result
struct TemplateExpansion { zigzag::CellRef first; zigzag::CellRef last; };
// Clones the template's cells into the compiler's own arena `into`, remaps control targets,
// binds the slots, and returns the first and last instruction cell for the compiler to splice.
Result<TemplateExpansion> expandTemplate(Context &c, SymbolHandle tmpl, InstanceHandle,
                                         zigzag::VortexCore &into,
                                         const TemplateActuals &) noexcept;
```

Name it `expandTemplate` (not `instantiate`), say the template's cells are read from the context
that owns them and copied, never linked into the compiler's graph, and list the fault codes it can
return (`WrongValueClass` for a non-`Slot` formal, `ArityMismatch`, and the §9.2 legality failure).
Update lines 963-964 and 1992 to use the name.

### 5. (§6.6, line 439; §7.2 line 743) The result of `Context::run` for a `GraphEntry` is undefined

**Problem:** `GraphEntry` is the headline use case: §11.1 gives every compiled query a `GraphEntry`
named `main`. §9.1's validity matrix says a `GraphEntry` has no routine descriptor, and §7.6 says
`Returned` carries "exactly the declared result arity". With no descriptor, nothing declares a
result arity or class, and `run` returns the same `Invocation` as `invoke`. A caller cannot know
whether `run` of a VQL `main` returns `Returned` with N values, `Yielded` with a stream of answers,
or nothing at all. VQL queries produce multi-valued streams, so by §7.6's result rules they are
`Yielded`, but nothing says so, and Vicon scripts or a VPL program (a `View`, not a `GraphEntry`)
differ. Two implementers will build different `run` results.

**Evidence:** Lines 439, 743, 1331 (matrix row "none (no routine descriptor)"), 1475 (§11.1).

**Fix:** Add one sentence to §6.6 and one to §7.6: "`run` of a `GraphEntry` always returns
`Yielded{StreamHandle}`; the stream's items are the entry's outputs, in program order, and an empty
program is `End` at the first pull." If a single-value form is wanted, add `ResultArity` to the
`GraphEntry` export record instead of a descriptor. Add the case to the §16.1 Calls row (run a
`GraphEntry`, pull to `End`).

### 6. (§7.5 rule 2 vs §7.2 line 761) Scope and stream ownership contradict each other

**Problem:** §7.5 rule 2 says "A call that returns `Yielded` leaves its scope open, owned by the
stream. The caller holds the scope until the stream is closed. Closing the stream ends the scope."
Rule 3 says "Ending a scope that still holds open inner streams closes them first", which makes the
stream inner to the scope. §7.2 (line 761) says `pull` and `close` take the stream alone "because a
stream is its own LIFO entry". There are three incompatible models: the scope is owned by the
stream; the stream is owned by the scope; the stream is a sibling entry. Concrete failures:

- The caller holds a `std::unique_ptr<CallScope>` (line 740). If closing the stream "ends the
  scope", that object is now dead, and `invoke(scope, ...)` after `close(stream)` has no defined
  result. The ordinary loop (open a query, drain it, close it, open another in the same scope) is
  either legal or not, and the text does not say.
- `query` takes a `CallScope &` and returns a bare `StreamHandle`, so it must create the stream
  entry inside the scope. `invoke` returning `Yielded` supposedly keeps the scope open for the
  stream. The two producers of a stream behave differently under the text.
- `CallScope` is destroyed by RAII with no result channel, and rule 3 says an out-of-order
  destructor poisons the context. A container of scopes (`std::vector<std::unique_ptr<CallScope>>`)
  destroys in forward order and poisons every time. No explicit `end()` is defined, so the caller
  cannot see whether a close was refused.

**Evidence:** Lines 740, 746-760, 761-763, 880-890; type index line 1215 ("destructor ends the
scope").

**Fix:** Adopt the model rule 3 already assumes: a stream is an entry above the scope it opened
under; the scope stays valid and may be used again once every inner stream is closed. Rewrite rule 2
as "A call that returns `Yielded`, and `query`, push a stream entry above the scope. The scope is
not innermost until the stream is closed." Delete "owned by the stream" and "Closing the stream ends
the scope". Add `Result<void> CallScope::end() noexcept` (fallible, idempotent; the destructor calls
it and logs on failure), and state that `NotInnermost` from `invoke(scope)` is the result while a
stream is open above it. Add a conformance row for the open, drain, close, reuse loop.

### 7. (§7.3, §7.4 lines 751, 858) Result and `read` lifetimes versus scope end are undefined

**Problem:** (a) A scope end releases its arena mark, which truncates every cell minted under it
(§6.2: "`release()` truncates cells minted under a mark"). A `Returned` value of class `Reference`
is an `OwnedValue` holding a `CellHandle` to a cell minted in the callee, inside the scope. After
the scope ends, the handle's epoch witness fails and any use is `Stale`. The name `OwnedValue` and
the `Returned` contract suggest the opposite, and nothing says that a reference result cannot
outlive its scope. (b) Line 858 says "Values retained past a scope must be `OwnedValue`s or
`retain`ed roots". `retain` appears nowhere else; revision 2 deleted `Context::retain`. A reader
looks for an operation that does not exist, and the sentence suggests an `OwnedValue` pins its cell,
which (a) shows it cannot. (c) `Context::read(CellHandle)` returns `Value`, whose text alternative
is `TextRef`, a non-owning `string_view` (line 783, "outlives the call it is passed to"). That
lifetime rule is written for inputs. For a returned `TextRef` it says nothing: the view may point
into arena text that a later call, a `compact()`, or the scope end invalidates.

**Evidence:** Lines 751, 783, 858-860; §6.2 text on `release()` at the module-dimension paragraph;
`Z/arena_manifold.hpp:1033-1040` (cited by the document).

**Fix:** (a) State in §7.3: "A `Reference` obtained from a call or `read` is valid only while the
scope it was produced in is open; after the scope ends every handle into it is `Stale`. To keep a
value, read it into an `OwnedValue` scalar or text before ending the scope." (b) Delete the
`retain`ed sentence at line 858, or define `retain` and its `Stale`-proof storage. (c) Change `read`
to `Result<OwnedValue>` (text is copied out), or state that a `TextRef` returned by `read` is valid
until the next ABI call on the same context. Add the three cases to the §16.1 Values row.

### 8. (§9.1 line 1276, §9.3 line 1388) Three of four `CaptureMode`s have no consumer

**Problem:** §7 and §17 say the core tier holds only what current frontends need, and the brief asks
that extension points not become unjustified speculative machinery. `CaptureMode` has four values in
the core tier. §11.1 uses `SnapshotMembership` for VQL lambdas (line 1495). No frontend mapping in
§11.2 to §11.6 names `DeepSnapshot`, `Move`, or `ScopedBorrow`. The existing closure mechanism the
ABI wraps stores only a capture count and an input-source list
(`ClosureDescriptorSpec::captureStreamCount`, `ClosureInputSource::Capture`,
`apps/common/xanadu/vortex/vortex_vm.hpp:153-190`), so there is no VM path that implements ownership
transfer, deep copy, or borrow. `ScopedBorrow` then needs an escape check "at every escape point"
(line 1388) including "stored in a value", which the ABI cannot observe when bytecode stores a
callable into a cell. The check also reports `Refused{WrongValueClass}`, which names a different
defect. An implementer must invent runtime behavior for three modes with no driver.

**Evidence:** Lines 1276-1281, 1383-1395, 1495; `apps/common/xanadu/vortex/vortex_vm.hpp:153-190`.

**Fix:** Reduce the core `CaptureMode` to `SnapshotMembership` (a one-value enum may be omitted:
`CaptureSlot` is then just a name). Move `DeepSnapshot`, `Move`, and `ScopedBorrow` to a reserved
row in §17 (`ext.migration` for the first, `ext.resources` for the second, a new `ext.borrow` or the
same row for the third) with a named refusal, and delete the escape-point rule and its refusal code
from §9.3. Reintroduce a mode with the first frontend that needs it and a VM path that implements
it.

## MINOR

### 9. (§7.7 line 1005-1008) Fault names in the text do not match the `FaultKind` list

P13's list ends at `Malformed`, `Unsupported`, `Unresolved`, and `Refused{...}`. The text uses
`MalformedDescriptor` (line 331), `MalformedPackage` (lines 409, 461, 529, 534, 2132),
`UnsupportedExtension` (line 305), and `Unsupported` "naming the extension id" (line 2148). `Fault`
has no field for an extension id, so the only carrier is `message`, which the struct says never to
classify by. A borrow escape and a non-`Slot` template formal borrow `Refused{WrongValueClass}`.
Give one table: each condition, its `FaultKind`, and its detail. Map `MalformedDescriptor` and
`MalformedPackage` to `Malformed` plus a `MalformedDetail{what}` or use two kinds, and add an
`UnsupportedDetail{std::string extension}` or an `ExtensionId` field.

### 10. (§9.1 lines 1307-1331) Redundant descriptor fields and a mixed derivation table

`Export` carries `definition` while `RoutineDescriptor` carries `entry` (both `DefinitionRef`), and
`Export::key` holds a `PredicateKey` while `LogicDescriptor` holds the same one again; nothing says
which wins or that they must agree, and nothing requires a `PredicateSet` export to use the
`PredicateKey` alternative. The derivation table (line 1309) puts `Generator`, `Initializer`, and
`PredicateSet` in a row with conventions, and gives `PredicateSet` a signature record while the
validity matrix says it has no routine descriptor (line 1331). `GraphEntry` (a kind) and
`GraphRoutine` (a convention) differ in meaning but not in name. State one source for each field,
reject a key form that does not match the kind at verify, rename `GraphRoutine` to `WingRoutine` (it
is "wing-bound", line 919), and split the table into one row per convention.

### 11. (§7.2 lines 722-725, 735) `Runtime::release` for context-bound handles and `bind` mismatch

Every handle kind is released by `Runtime::release`, but `CellHandle`, `StreamHandle`,
`CallableHandle`, and `ViewHandle` name per-context state and a `Context` is thread-confined.
`release` on the `Runtime` from another thread would race the context's registry. State that
context-bound handles must be released on their context's thread (matching the `OwnedValue` rule at
line 1149) or move their release to `Context::release`. `bind(SymbolHandle, InstanceHandle)` also
does not say what faults when the instance was not instantiated from the symbol's module; add
`InvalidHandle` with a test row.

### 12. (§7.8 line 1072; `ScopeOptions`) Root budget defaults; scope versus call budget

"The root account takes the runtime's defaults" is ambiguous: the §7.8 table has defaults only for
host call cycles. Fuel, cells, and scratch are "kept" through `setExecutionLimits`, so the root
default is whatever the arena already holds. Say so. `ScopeOptions::budget` and
`CallRequest::budget` both exist, and the text does not say whether a scope's budget is a
sub-ceiling for the calls it holds or a separate account. State: a scope budget is a `BudgetScope`
ceiling (§7.8 child-budget paragraph) and each call inside takes the smaller of its own limit and
the scope's remainder.

### 13. (§9.1, §11.1 line 1500) VQL's "missing argument is empty stream" has no descriptor spelling

The existing closure descriptor lets VQL set `minFormalCount` to zero while its formals keep names
and positions (`vortex_vm.hpp:172`). The new descriptor derives minimum counts from `presence`, and
§11.1 says only that "a closure's presence rule keeps the current empty-stream behavior". Say in
§9.1: a derived descriptor whose `minFormalCount` is zero maps every formal to `Presence::Optional`
with no `defaultEntry`, and an `Optional` formal without a default binds an empty stream (VQL) or
`Absent` (cell ports). Add the mapping to the §16.2 VQL row.

VERDICT: NOT CONVERGED
