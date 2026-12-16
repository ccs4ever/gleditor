# Round 1 critique: Programming Language Design & Ergonomics Expert (vortex-module-abi.md)

Paths below are relative to the repo root. Line numbers refer to `design/vortex-module-abi.md`
unless a path is given. Tally: 0 BLOCKING, 9 MAJOR, 8 MINOR.

Scope of the check: the document has almost no surface grammar of its own (each frontend keeps its
grammar, §3.2), so the grammar checklist reduces to the module/symbol display spelling (§6.1, §9.4)
and the worked-example pseudocode (§12). The weight of this review is on the public C++ surface
(§6.2, §7, §9), the per-kind call/return protocol, scope and lifetime rules, error ergonomics, and
the frontend mappings in §11. I executed the §12.2 and §12.3 pseudocode against the document's own
type rules (§9.1, §9.2) and the primitive table (§12.1). Frontend claims were spot-checked against
`apps/common/xanadu/vql/vql_engine.cpp:244-248` and `design/vql-conformance.md`.

## BLOCKING

None.

## MAJOR

### 1. (§7.3, line 712) `CellHandle` is undefined and cannot be obtained or read

**Problem:** `CellHandle` is the only value-carrying handle a frontend routinely needs (`Value`,
`CellReference`, `DefinitionBinding::entry`, `retain`, `release`, `freshness`). It has no
definition, is absent from the handle alias list, and no ABI function produces one or reads one. A
frontend that follows the rule "callers never dereference a handle, a `CellRef`, or a VM pointer"
(decision 5, line 36) has no route to create a result cell, look inside an input cell, or turn the
compiler's own `CellRef` into the `CellHandle` that `ModuleBuilder::bind` demands. The text says a
frontend "may read either through `Context`" (line 738), but `Context` has no read method. Decision
6 and §2.3 (lines 42, 124) promise a `PortableCellRef`/`PortableSpan` "separate variant used only at
IO/mesh boundaries", yet `Value` (lines 712-716) has no such alternative and no API promotes a
`CellHandle` to one. §7.11 (line 1058) says cross-context transfer "uses `copyValue`/promotion", but
`OwnedValue::copyFor` (line 724) is the only mechanism and its behaviour for an arena-local
`CellHandle` into another arena is unspecified (a cell is not copyable by value; its meaning depends
on its dimensions).

**Evidence:** Lines 575-593, 658-678, 712-740. Aliases at lines 583-593 list Module, ModuleSet,
Symbol, Instance, Activation, Callable, Stream, View, Grant, Budget, Trace; no `CellHandle`.
`Context` members at lines 658-678: `beginScope`, `invoke`, `bindCallable`, `pull`, `close`,
`copyValue`, `freshness`, `retain`, `release`, `moduleSet`. Line 557 admits frontends "may still
include internal Vortex headers during migration", but OAF-15 through OAF-17 (lines 2078-2125)
remove no such headers and give no `CellRef`-to-`CellHandle` adoption function, so the boundary is
never closed.

**Fix:** Add to §7.2/§7.3 a defined `CellHandle` alias and these operations on `Context`:
`adopt(CellToken)` (the one conversion from the compiler's internal reference, defined as the sole
place a `CellRef` crosses, private to the `module_abi.cpp` boundary),
`read(CellHandle) -> expected<Value, Fault>`, `makeScalar(Value) -> expected<CellHandle, Fault>`,
and `promote(CellHandle, PromoteOptions) -> expected<PortableValue, Fault>`. Add `PortableValue` as
an explicit alternative in a separate `PortableValue` variant (not in `Value`), and state that
`OwnedValue::copyFor` refuses a `CellHandle` or `CellReference` with `NonPortableValue` unless the
value was first promoted.

### 2. (§6.4, line 421) Four symbol kinds have no ABI operation

**Problem:** The only way to use a symbol is `Context::bindCallable` followed by `invoke`. That
covers `Routine` and `Fragment` at best. `GraphEntry` is "not implicitly callable" (line 424) and
§13.1 makes `GraphEntry` without a routine descriptor refuse, yet the headline executable-query use
case (§11.1 "a `GraphEntry` named `main` for executable use") has no ABI operation to run it. `Data`
and `View` are "Read/export only" (lines 429-430) with no read operation. `PredicateSet` is "Clause
package plus query stream" (line 427) but a goal is not a `CallRequest` positional argument anywhere
in §9.4, so no one can issue a query. `Generator` is invoked, but `Fragment` resume (`RunResume`)
has no ABI expression. Resolution is also incomplete: `Runtime::resolve` takes a `ModuleId` (line
615), while source imports produce `ModulePath` plus a constraint, and the `ModuleLoader` and
`ResolvedImportTable` (line 598, §6.3) have no API. A compiler cannot look up a callee's descriptor
for static arity checking: `ModuleInfo::exports` holds `ExportInfo`, which is undefined, and
`Context` has no `signature(SymbolHandle)`.

**Evidence:** §6.4 table lines 421-432; `Runtime` lines 603-631; `Context` lines 658-678; §13.1
table row `VortexStdLib::call` (line 1924: "`GraphEntry` without a routine descriptor refuses").

**Fix:** Add one row per kind to §6.4 stating its ABI entry point, and add the missing operations:
`Context::run(CallScope&, SymbolHandle, InstanceHandle, RunRequest)` for `GraphEntry`;
`Context::readExport(CallScope&, SymbolHandle, InstanceHandle) -> expected<Value, Fault>` for
`Data`/`View`;
`Context::query(CallScope&, SymbolHandle, InstanceHandle, QueryRequest) -> StreamHandle` for
`PredicateSet` (goal argument as a `Value`);
`Runtime::lookup(ModuleSetHandle, const ModulePath&) -> expected<ModuleId, Fault>` and
`Runtime::describe(ModuleSetHandle, ModuleId, const ExportKey&) -> expected<ExportInfo, Fault>`
where `ExportInfo` contains the full descriptor.

### 3. (§7.10, line 1013) No defined defaults; long mandatory setup path

**Problem:** Calling `std:math/abs` once requires `Runtime::create`, `createContext`, `PackageView`
construction, `verifyAndLink`, `publish`, `resolve`, `instantiate`, `initialize`, `beginScope`,
`bindCallable`, building a `CallRequest`, and `invoke`, each with an options struct whose defaults
are not given. Several zero values are hostile:

- `DeterminismMode`'s first enumerator is `ReplayGrade` (line 1014), so a value-initialized
  `DeterminismContext{}` (line 1032) selects the strictest mode, which line 1039 says "requires an
  explicit trace or a fully specified deterministic input set". A plain call therefore fails unless
  the caller overrides a field it has no reason to know about.
- `BudgetLimit` fields are all `std::optional` with no stated meaning for `nullopt` (lines 976-986):
  unlimited, inherit from parent, or runtime default? §7.9 line 1001 defines the effective limit as
  a minimum over four sources without saying which sources an absent field contributes. The
  top-level call has no parent.
- `GlobalLimits` (lines 794-801) and `RuntimeOptions` (lines 595-603) have no defaults; a
  value-initialized `GlobalLimits` is `maxHandles = 0`. `ModuleLoader *loader` null is unspecified.
- Every `CallRequest` must carry `grants` (line 835) explicitly; there is no instance-level default
  grant set, and no ABI function mints a `GrantHandle` (OAF-13, line 2041, "host-minted").
- `instantiate` takes one `ModuleId` (line 621) and `initialize` requires "all dependencies `Ready`"
  (line 457), but nothing says who instantiates dependencies or in what order; `InstanceOptions` is
  undefined.

**Evidence:** Lines above. Line 818 `CallConvention`, line 831 `CallRequest`, lines 976-986 and
1013-1036.

**Fix:** (a) Reorder `DeterminismMode` so the default is `BestEffort`, or give `DeterminismContext`
an explicit default member initializer `mode{DeterminismMode::BestEffort}`. (b) Define `nullopt` in
`BudgetLimit` as "inherit parent remainder; the root account takes the runtime's `GlobalLimits`" and
give `GlobalLimits` priced defaults as named constants (no arbitrary ceilings, settings exposed per
house rule 4). (c) State that `instantiate` instantiates the dependency closure in topological order
and `initialize` runs initializers in that order, returning the first failure atomically; document
`InstanceOptions`. (d) Add a thin `Session`/`Runtime::call(set, module, symbol, args)` convenience
that composes the steps with defaults, so the common host case is one call.

### 4. (§9.1, line 1270) Three encodings for "more than one result"

**Problem:** A multi-result callee can be expressed as `ResultPort::arity = ZeroOrMore` returning
`Returned{std::vector<OwnedValue>}` (lines 843, 1270), as a `Generator` whose call "returns a
stream/suspension" (line 428) via `Yielded{StreamHandle}` (line 844), or as a `Routine` whose
`ResultPort::produced` mask includes the `Stream` bit (the mask reuses `ValueKind`, which has
`Stream`, lines 700-702). The document never says which a frontend must choose or how the three
relate. This is a real family-consistency hazard: VQL frames have `Cell`/`Stream` result ports (line
94, §2.2), Vicon uses `Generator` (§11.4, line 1643), and eager `ZeroOrMore` over an unbounded VQL
stream would materialize it. The same ambiguity applies to "zero or one": `ZeroOrOne` could return
an empty `values` vector or one `Absent`, but decision 6 says absence is a value distinct from
nothing (lines 38-42).

`PullOptions::maxItems` (line 882) allows more than one item per pull but `StreamOutcome::Item`
(line 885) carries one `OwnedValue`, so a `maxItems > 1` pull has no way to return its items.
`Yielded` is also defined as "suspension, not completion" (line 844) with no statement of what a
caller does next other than `pull`, and `close` with `Commit` on a non-logic stream has no stated
`FaultCode`.

**Evidence:** Lines cited. `Fault` codes (lines 922-941) include no `InvalidCloseMode`; the nearest
is `InvalidState`.

**Fix:** Replace the three encodings with a rule table in §9.1: `ExactlyOne` returns exactly one
value in `Returned`; `ZeroOrOne` returns zero or one value and never `Absent` as "none"; any
unbounded or incremental result is a `Generator` returning `Yielded`; `ZeroOrMore` is legal only for
a finite result set bounded by the descriptor's `resources`. Remove the `Stream` bit from
`ResultPort::produced`. Either delete `maxItems` or make `Item` hold `std::vector<OwnedValue>`. Add
`UnsupportedCloseMode` to `FaultCode`.

### 5. (§9.1, line 1306) `RoutineDescriptor` lacks a named-actual flag; overlaps

**Problem:** (a) §7.6 line 866 says "the runtime does not decide whether a named definition accepts
named actuals; the descriptor does", and §9.1 line 1332 says VQL decides that "a named `def` accepts
positional actuals only and that a closure may accept named actuals". `RoutineDescriptor` has no
field that carries this. `FormalParameter::name` is `optional<string>` (line 1286) and VQL `def`
formals have names (§2.2 "named formals", line 95), so a descriptor with named formals is ambiguous
between "accepts named actuals" and "has names for display". This is exactly the VQL conformance
case (named calls on a `def` must be refused; `design/vql-conformance.md:70`,
`design/vql-query- language.md:2265`).

(b) Four discriminators overlap with no validity matrix: `SymbolKind` (`Routine`, `Fragment`,
`Generator`, `Native`), `CallConvention` (`InlineTemplate`, `FrameRoutine`, `Fragment`,
`NativeRoutine`, `HostCallback`), `RoutineDescriptor::mayYield`/`maySuspend`, and which of
`Export::routine`/`closure`/`logic`/`view` is populated (lines 328-338). It is legal to write
`kind = Generator, convention = FrameRoutine, mayYield = false`.

(c) `minFormalCount`, `maxFormalCount`, `variadicFormalIndex` (lines 1312-1314) can be computed from
`parameters` and `presence`; keeping both permits contradictory descriptors. Line 1550 relies on
`minFormalCount` to "preserve the current closure empty-stream behavior", so the contradiction is
not hypothetical.

(d) `Export::closure` uses `ClosureDescriptor` (line 333) and `Export::view` uses `ViewDescriptor`
(line 335); neither is defined anywhere in the document, though OAF-11 and OAF-12 name them as
deliverables (lines 2003, 2022). §9.3 uses `RoutineDescriptor::captures` for closure templates.

**Evidence:** Lines cited.

**Fix:** (a) Add `NamedActualPolicy namedActuals{Refuse}` with `Refuse`/`Accept` to
`RoutineDescriptor`; ABI refuses a named actual with `SignatureMismatch` when `Refuse`. (b) Add a
§6.4 matrix: for each `SymbolKind`, the allowed `CallConvention` values, the single descriptor
member that must be present, and the required value of `mayYield`; validation rejects other
combinations as `MalformedDescriptor`. (c) Delete the three count fields; derive them in `inspect`.
(d) Define `ClosureDescriptor` as `RoutineDescriptor` plus nothing (then drop it and use `routine`
with kind `ClosureTemplate`), and define `ViewDescriptor` or state that it is the opaque `vpl.view`
extension payload.

### 6. (§7.8, line 950) `Cancelled` drops effect outcome; `Fault` lacks detail

**Problem:** §7.8 line 970-971 says cancellation after an effect is admitted reports `effectOutcome`
of `Committed` or `Unknown`. But a cancelled call returns `Cancelled{CancelReason}` (line 845),
which holds no `Fault` and no `EffectOutcome`, so the unknown-outcome signal that the design calls
out as a core requirement cannot be delivered on the normal cancel path. The same state is reachable
two ways: `Cancelled` outcome and `Failed{Fault{CancelledByCaller}}` (code list, line 931); the
document does not say which is used when. `CancelReason` is undefined.

Line 962 says "`BudgetExhausted` and `ContractViolation` carry a detail record naming the budget
dimension or contract violation kind", but `Fault` (lines 950-958) has no detail member. A caller
that must distinguish work exhaustion from memory exhaustion has only `message`, which the same
struct says is "display only; never classify by this". The sentence at line 963-964 also says
`causedBy` and `failingClause` map into the structure, with no field to hold `failingClause`.

**Evidence:** Lines cited; `Fault` struct fields: `code`, `module`, `symbol`, `source`, `message`,
`cause`, `effectOutcome`, `retryable`.

**Fix:** Delete `Cancelled` from `CallOutcome` and `StreamOutcome`; cancellation is `Failed` with a
`CancelledBy*` code, so `effectOutcome`, `cause`, and `usage` travel with it. Add
`std::variant<std::monostate, BudgetDetail, ContractDetail> detail` to `Fault`, with
`BudgetDetail{BudgetDimension dimension; std::uint64_t limit; std::uint64_t used;}` and
`ContractDetail{ContractViolationKind kind; std::optional<std::string> failingClause;}`. Define
`BudgetDimension` as the nine `BudgetLimit` members.

### 7. (§9.3, line 1359) Closure and scope lifetime rules are incomplete

**Problem:** (a) `createCallable` (line 1359) takes a `SymbolHandle` but no `InstanceHandle`, while
`bindCallable` (line 664) takes both. Decision 8 (line 49) says activations bind immutable
generations, so a closure built from a symbol in a module set with several instances has no defined
generation or state to bind. `createCallable` is also declared with `Context::` outside the
`class Context` listing, so it is not part of the shown public surface.

(b) `CaptureMode::ScopedBorrow` is "legal only for the creating activation" (line 1275), but
`createCallable` returns a `CallableHandle` that "may be returned, stored in a value, or passed to
another module" (line 1364). Nothing says when an escaping borrowing closure is detected (at
creation, return, store, or call) or which `FaultCode` results; the code list has none for a borrow
escape.

(c) `CallScope` pins "a mark/savepoint" (line 760) and is returned as `std::unique_ptr<CallScope>`.
A savepoint stack requires LIFO release, but `unique_ptr` permits destroying scope A before nested
scope B. The release order and the behaviour on a violation are unspecified.

(d) `SnapshotMembersLiveCells` (line 1272) names a VQL behaviour in the generic enum. The mechanism
(snapshot the membership list, keep elements live) is generic, but the name and comment tie the ABI
to one frontend's policy, which principle 2 (line 177) says core does not do.

**Evidence:** Lines cited.

**Fix:** (a) Add `InstanceHandle` to `createCallable`, move the declaration inside `class Context`.
(b) Validate `ScopedBorrow` captures at every escape point listed in (b), return `BorrowEscape` (new
`FaultCode`) with the capture name. (c) State that scopes nest strictly; an out-of-order destructor
releases both and marks the outer scope `InvalidState` for subsequent calls, or make `beginScope`
return a move-only RAII type with a `parent` and refuse non-LIFO use. (d) Rename the mode to
`SnapshotMembership` with the frontend-neutral comment.

### 8. (§11.1, line 1553) VQL session-definition model contradicts itself

**Problem:** §11.1 says `userDefs_` "becomes a per-session, **unpublished** module generation with
an explicit overlay order" and "Redefinition follows the same collision rule as a module rebuild".
§13.2 says "Each successful query **publishes** a new immutable session generation" that "declares
the prior generation as a dependency". These conflict on whether a session generation is published,
and neither explains redefinition. The current behaviour is overwrite
(`apps/common/xanadu/vql/vql_engine.cpp:244-248`: `userDefs_[def.name] = def`), and the common REPL
case is redefining `f`. Under the module rules a new generation that depends on its predecessor
imports `f` and also exports `f`: duplicate keys are refused (§6.3 line 411-415, §8.2 line 1240;
core enforces "each resolved binding has exactly one target"). "Overlay order" is not a core
mechanism and frontends are told precedence is theirs (line 413), so a first redefinition either
fails or requires a core-visible shadowing rule that the document says core does not have. If each
generation depends on the previous one, the dependency chain and the `ModuleId` closure grow by one
module per query, and the old `f` body stays in every later closure and cannot be unloaded.

**Evidence:** Lines cited; `vql_engine.cpp:244-248`. The claim at line 1940 that this "preserves the
useful REPL behavior" is therefore false under the document's own rules.

**Fix:** Specify one model. Recommended: a session generation is a published module containing the
*current* definition set and no dependency on its predecessor; a redefinition produces a fresh
generation whose own export table has the new `f`. Old generation stays alive only through
activations and `CallableHandle` owners, and drain/unload follow §6.5. State that cross-generation
references from an old closure to a replaced `def` call the old body (late binding is a VQL policy
choice that must be recorded as a `vql.session` extension flag). Delete "unpublished" and "overlay
order" from §11.1.

### 9. (§12.2, line 1798) Worked examples not expressible in own descriptor types

**Problem:** I type-checked the §12.2 descriptor against §9.1:

- `lhs: ScalarOperand` (line 1798) is not a `ValueKind` bit, so it cannot appear in
  `FormalParameter::accepted` (line 1287). Line 1326 says `accepted` uses "the one canonical
  `ValueKind` table"; line 1806 says `ScalarOperand` is "not a new source type". It is a new
  parameter class that §9.1 does not have.
- "one raw ScalarValue" result (line 1799) is likewise not a `ResultPort::produced` bit. The compare
  descriptor's "one Bool result" (line 1837) is.
- `InlineTemplate` is listed as a `CallConvention` (line 819) and `Context::invoke` "enters the call
  convention's isolation boundary" (line 860), but §9.2 and §12.5 say an inline template is
  instantiated by the compiler at the call site and has no runtime frame. What `invoke` does with an
  `InlineTemplate` callee, or `bindCallable` on one, is undefined, so the enum member has no runtime
  semantics.
- §12.3 line 1837-1840 needs a *constant template parameter* (`selector`) so six exports share one
  definition table. `RoutineDescriptor` has no compile-time/constant formal. The text calls the
  shared body "internal, non-exported" while the six exports "share its definition table", which is
  not a descriptor feature.
- The §12.2 template's else-branch, `fault "VqlAdd requires strings or numeric scalar values"` (line
  1825), has no corresponding primitive in §12.1 (rows 111-118) and line 1830-1831 says the
  primitives' typed faults replace `Assert` failures. A template legality rule (§9.2 lines
  1341-1346) that forbids control targets outside the template does not say how a fault is raised
  inside one.
- `ScalarRead(lhs, ExactlyOne)` (line 1810) reuses the name `ExactlyOne`, already
  `ResultArity::ExactlyOne` (line 1270); it is policy 0 in the table (line 1773-1776).
  `reverse(...)` (line 1861) is undefined for the `2` (unordered) result.

**Evidence:** Lines cited. `Assert` exists as opcode 30 at
`apps/common/xanadu/vortex/opcode_table.hpp:783`.

**Fix:** Add `ScalarSlot` to the parameter class bits as an explicit `OperandClass` field on
`FormalParameter` (enum `Value`, `ScalarSlot`), and `ScalarSlot` to `ResultPort`; state that
`InlineTemplate` callees are refused by `bindCallable`/`invoke` with `UnsupportedCallMode` and are
reachable only through a compiler-side `instantiate()` entry; add a `constantParams` list to
`InlineTemplate` descriptors or generate the six symbols from six small definitions that call a
shared internal definition; add a `Trap(code)` primitive row to §12.1 (or name the existing opcode
that raises a typed `FaultCode`); rename policy constants to `MissingFault`/`MissingAsAbsent`;
define `reverse(2) = 2`.

## MINOR

### 10. (§7.1, line 562) "Exception-free" types allocate with `std::allocator`

`Fault::message` is a `std::string`, `Returned::values` a `std::vector`, `ModuleManifest` is full of
`std::vector`, yet the functions are `noexcept` and §7.1 promises "Allocation failure becomes
`OutOfMemory`". An allocation failure inside a `noexcept` function that builds a `Fault` calls
`std::terminate`. Line 804 also says all ABI-owned buffers use the runtime `Allocator`. The custom
`Allocator` interface duplicates `std::pmr::memory_resource`. Use `std::pmr` containers and a
`pmr::memory_resource*` in `RuntimeOptions`, or state that only handle/arena allocation maps to
`OutOfMemory` and `std::bad_alloc` in public aggregates is fatal.

### 11. (§6.2, line 305) `ImportBinding::selected`, initializer selection unclear

`ImportBinding::selected` (line 305) has no semantics: does `selected = false` import everything,
nothing, or mark an unused alias? An empty `bindings` vector is likewise unspecified. The
`Dependency::sourceConstraint` is stored in the installed manifest but §6.1 (lines 247-254) does not
say whether it is inside the `ModuleId` commitment. Initializer selection has two mechanisms:
`ModuleManifest::initializer` (line 349) and "selected by VAgent's extension payload" (§6.5, lines
464-465; §11.3, line 1625). State that `initializer` is the only selector and the extension only
supplies its implementation.

### 12. (§12.1, line 1772) Two numbering schemes for scalar kinds

`ScalarKind` returns `Text=0, Int64=1, Double=2, Bool=3, Absent=4, Other=5` (line 1772) while
`ValueKind` is `Absent, Int64, Double, Bool, Text, ...` (lines 700-701). Line 1326 claims one
canonical kind table. Use the `ValueKind` order for the primitive (with `Other` appended), or state
that the primitive's codes are a private compiler/VM contract not shared with the ABI.

### 13. (§6.1, line 242) Display-path grammar unspecified; predicate spelling ambiguous

`ModulePath` uses a "restricted ASCII grammar" that is not given. Display spelling `module/symbol`
uses `/` as separator and `append/2` as predicate spelling (lines 1391-1393), so
`std:logic/append/2` has two readings if `/` is legal in a `ModulePath`. Existing stdlib paths
contain no `/` (`apps/common/xanadu/vortex/vortex_stdlib.cpp:83-102`) but the new grammar need not
preserve that. State the grammar (an EBNF line) and the fault for `resolve(set, module, "append/2")`
(recommended `MissingSymbol` with a hint, since `resolvePredicate` is the runtime route).

### 14. (§7.6, lines 817-824, 870-874) Reserved enumerators with no route or probe

`CallMode::Tail` and "advertises `kTailCall`" (line 870) refer to a constant never defined, and no
`Runtime` query lets a frontend ask whether it is supported; a frontend must call and catch
`UnsupportedCallMode`. `CallConvention::HostCallback` (line 823) is "broker-mediated host service
only" but host services are invoked through `HostService::invoke` (line 1107), not `CallRequest`.
Define `kTailCall` and `Runtime::features()`, or remove the unreachable enumerators until they are
funded (§16 itself says they are reserved).

### 15. (§11.3, line 1603) No export-naming convention for qualified members

`std:vql` exports `compare.eq` (dot), VAgent members and VQL named `def`s are flat `SymbolName`s
with no `/`, and predicates use a structured key. The document never states how a VAgent method
`Orders.add` or a VQL nested helper is spelled, so each frontend will invent a mangling and a host
catalog cannot render them consistently. Add a short normative naming rule (e.g. `Owner.member` with
`.` reserved, `/` and NUL forbidden) in §6.1.

### 16. (§7.2, lines 566-577) `OpaqueHandle` lacks hashing and ordering

Handles are used as map keys in every host (`unordered_map<ModuleHandle, ...>`) but only
`operator==` is defined, and `OpaqueHandle() = delete` plus a private constructor means
`std::variant`/`std::optional` use is fine but containers keyed by handle need `std::hash`
specialisations. Provide `std::hash` and `operator<=>` on `bits_`, with a note that the ordering has
no meaning.

### 17. (§7.3, lines 718-726) `OwnedValue` has no construction or release context

`OwnedValue` has only a move constructor, a destructor, and `copyFor`. There is no way to build one
from a `Value` outside `Context::copyValue`, and its destructor "releases handles exactly once"
(line 748) without receiving a `Context`, though a `Context` is thread-confined (§7.11). State which
thread may destroy an `OwnedValue` holding a cell handle, and what happens to its handles if its
`Context` is already destroyed (recommended: handles are released lazily, and a destroyed context's
handles are a no-op).

VERDICT: NOT CONVERGED
