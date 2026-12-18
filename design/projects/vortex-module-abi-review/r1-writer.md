# Round 1 critique: Technical Writer (vortex-module-abi.md)

Paths below are relative to the repo root. Line numbers refer to `design/vortex-module-abi.md` at
`18b601d9` (2318 lines) unless a file is named. Tally: 1 BLOCKING, 11 MAJOR, 8 MINOR.

Markdown hygiene is clean: `mdformat --wrap 100 --check design/vortex-module-abi.md` and
`mdl -i design/vortex-module-abi.md` both exit 0, there are no bare `#include` lines, and the 121
lines over 100 columns are all table rows. No hygiene finding is raised against the target.

## BLOCKING

### 1. (§14, line 1972) No Proposal Register; no pricing or fallback

Full title: No Proposal Register, and no per-change pricing or fallback, for edits to existing code.

**Problem:** House rule 6 requires every change to existing engine, core, stdlib, or runtime code to
sit in a numbered Proposal Register (`P1`, `P2`, ...) naming the exact files touched, why the change
cannot live in the caller or compiler, its cost, and the fallback if not approved. The document
changes existing code in at least a dozen files (below) and has no register. The OAF table is tagged
"Owner" (line 1974) but states no file list for OAF-1 to OAF-10, no cost for any card, and a
fallback only for VqlAdd/VqlCompare (§12.5, Q1). The document's one use of `P<digit>` is "P16", an
unrelated VAgent setting (lines 1626, 2110, 2177). Nothing is priced: ModuleId hashing per publish,
handle-table slot and generation cost per call, descriptor validation per `invoke`, inline-template
code growth per call site, extra bytes per symbol cell for `d.module.*`.

**Evidence:** `grep -n -i 'proposal register' design/vortex-module-abi.md` returns nothing. Existing
files the text changes, all present in the current tree:
`apps/common/xanadu/vortex/opcode_kind.hpp`, `opcode_table.hpp` (rename 64/66, append 111–118,
retire 58/65, move `vagentValidates`), `vortex_vm.hpp`, `vortex_string.cpp`, `vortex_core.hpp`
(`exportSymbol`, `findModule`, `getOrCreateModule` at lines 596–602), `vortex_stdlib.{hpp,cpp}`
(`resolve`, `call`, `routineBindings_`, `exportModuleToStore`), `vortex_host.{hpp,cpp}` (moved,
§13.4), `vortex_contracts.cpp` (§13.3), `mesh_evaluator.cpp` (§13.4), `program_export.cpp`,
`vagent/lineage.cpp`, `vagent/records.hpp:150` (`kLineageShapeVersion = 4`),
`segmented_ops_spool.hpp:97` (`opsSegmentFormatVersion = 8`, possible 8→9 in OAF-9),
`vql/compiler.hpp:156`, `vpl/compiler.hpp:32` (`targetLibrary`), `vql/vql_engine.hpp` (`userDefs_`),
`vprolog/compiler.cpp` (`predicates_`), `vicon/compiler.cpp` (`procParams_`).

**Fix:** Insert a `### 14.0 Proposal Register` before the OAF table with the columns shown below
(P#, OAF card, exact existing files touched, why it cannot live in the caller or compiler, cost, and
the fallback if not approved), and replace the "Owner" tag in the table with the `P#` list. Seed
rows:

| P#  | Cards          | Files touched                                                                                  | Why not in the caller                                         | Cost to state                                                       | Fallback                                                   |
| --- | -------------- | ---------------------------------------------------------------------------------------------- | ------------------------------------------------------------- | ------------------------------------------------------------------- | ---------------------------------------------------------- |
| P1  | OAF-1, 2, 3    | `opcode_kind.hpp`, `opcode_table.hpp`, `vortex_vm.hpp`, `vortex_string.cpp`, `vagent/meta.cpp` | Opcode identity is the core fact table                        | Zero ordinal change; labels in `group_opcode_transcript.txt` change | Keep `Vql*` names; export them from `std:scalar` unchanged |
| P2  | OAF-12, 18     | same opcode files plus `vortex_comparison.{hpp,cpp}`                                           | 111–118 need VM acceptance, emitters, mesh metadata           | Benchmark delta from §12.5                                          | Keep 58/65 as VQL-owned extension opcodes (Q1)             |
| P3  | OAF-11, 14, 15 | `vortex_core.{hpp,cpp}`, `vortex_stdlib.{hpp,cpp}`, `program_export.cpp`, `vagent/lineage.cpp` | One resolver and one promotion path must live below frontends | Hash per publish; per-symbol record bytes                           | Leave first-match resolution (violates decision 3)         |
| P4  | OAF-4, 6, 7, 8 | `vortex_contracts.cpp`, `mesh_evaluator.cpp`, `vortex_host.{hpp,cpp}`                          | Layer inversion (core includes VQL headers)                   | Code move; byte-compare test on artifacts (§13.4)                   | Keep as is; record as known layering debt                  |
| P5  | OAF-9          | `segmented_ops_spool.hpp`, `zigzag/zzstructure.hpp`, fixtures                                  | On-disk dimension set                                         | Ops 8→9; all binary fixtures regenerated                            | Leave frontend dims in core                                |
| P6  | OAF-5, 16      | `vagent/records.hpp`, `vagent/lineage.cpp`, VM `RunCall`/`RunResume`                           | `$owner` skip is inside the VM                                | Lineage shape 4→5                                                   | Keep VM `$owner` special case                              |

Add a "Cost" sentence for the per-call and per-publish overheads listed under **Problem** to §7 or
§12.5.

## MAJOR

### 1. (header, §14 line 1974) Evidence uncitable: no file:line, OAF-1..10 undefined

Full title: Evidence is uncitable: no file:line, untracked inputs, and OAF-1 to OAF-10 undefined
(header lines 3 and 7; §14 line 1974; §12.1 line 1756).

**Problem:** House rule 1 requires exact `file:line` citations. The document contains none
(`grep -n -E '\.(cpp|hpp|md):[0-9]+'` returns nothing). Its evidence trail is five reports in
`.logs/w1/` (line 7), which are not in the repository: `ls .logs/w1` in the worktree fails,
`git ls-files .logs` is empty, and the files exist only in the main checkout at
`/data/git/gleditor-restore/.logs/w1/`. The header also pins an absolute local path and head
`0233172f`, which is not the document's parent; 70 files changed between `0233172f` and the document
commit (20 under `apps/`). Line 1974 says "OAF-1 through OAF-10 retain their audited meaning", and
those cards are defined only in the untracked `opcode-frontend-audit.md` (rows at its lines
321–330). A reader of this document alone cannot tell what OAF-1 to OAF-10 do, yet §6.8, §7.1,
§11.3, §12.1, and §14 depend on them. One consequence is a term that does not exist in the tree:
line 1756 and line 1829 name opcode 64 `ScalarToText` and 66 `BoxScalar`; the current names are
`VqlString` and `VqlBoxScalar` (`opcode_table.hpp:1107,1125`), renamed only by OAF-1.

**Evidence:** I spot-checked the numeric claims against the current tree and they hold:
`opsSegmentFormatVersion = 8` (`segmented_ops_spool.hpp:97`), `kLineageShapeVersion = 4`
(`vagent/records.hpp:150`), mesh `version` 1 (`mesh_evaluator.cpp:330,861`), last ordinal 110
`IsNumber` (`opcode_table.hpp:1595`), `d.stdlib`/`d.symbols`/`d.values` (`vortex_core.hpp:140-154`).
The defect is that the document does not say so.

**Fix:** (a) Copy the five inputs and `owner-rulings.md` into
`design/projects/vortex-module-abi-review/inputs/` and cite them by that path, or delete the
sentence that makes them the inputs. (b) Replace the header's absolute path with "evidence verified
at `<parent of document commit>`". (c) Add a one-line-per-card summary of OAF-1 to OAF-10 to §14
(for example "OAF-1: rename opcodes 64/66/68/76/96 to neutral names; keeps ordinals"). (d) At line
1756 write "`ScalarToText` (64, today `VqlString`) and `BoxScalar` (66, today `VqlBoxScalar`;
renamed by OAF-1)". (e) Add `file:line` citations to the §2.1 claims (`findModule`,
`getOrCreateModule`, `exportSymbol`, `VortexStdLib::resolve`, `VortexStdLib::call`).

### 2. (§6.2, line 266) Normative listings use about forty undefined types

Full title: Normative C++ listings in §6.2, §7.2, §7.6, §9.1, and §10.1 use about forty types the
document never defines.

**Problem:** Line 266 says the listing's "field names are normative". The listings do not compile or
specify a type: `Dependency` (line 295) uses `ImportBinding` before its declaration (line 302), and
the following types are used but defined nowhere in the document: `ModulePath`, `SymbolKind`,
`Visibility`, `DefinitionRef`, `TargetRequirements`, `ClosureDescriptor`, `ViewDescriptor`,
`ScopeTemplate`, `CellHandle`, `CallScope`, `ScopeOptions`, `PackageView`, `LinkOptions`,
`PublishOptions`, `InstanceOptions`, `InitializeOptions`, `ContextOptions`, `HostServiceRegistry`,
`ModuleLoader`, `DeterminismPolicy`, `Deadline`, `CancelReason`, `EffectRequirements`,
`ResourceRequirements`, `ClauseOrder`, `UpdateView`, `EffectKind`, `ServiceDescriptor`,
`ServiceResult`, `TurnCallback`, `DependencyInfo`, `ExportInfo`, `ActivationState`,
`NativeDescriptor`, `SubscriptionHandle`. `ServiceId` and `CapabilityId` are defined at lines 1089
and 1417, after their first use at lines 309 and 315. `ClosureDescriptor` and `ViewDescriptor` are
central (every `ClosureTemplate`/`View` export carries one) and have no field list anywhere; §9.3
says only "a cyclic closure descriptor is refused".

**Evidence:** `grep -n -E '(struct|class|enum class|enum|using) +<Name>\b'` for each name returns no
match (run for all names above). `SymbolKind` and `ModulePath` appear only as table rows (lines
232–238, 419–436).

**Fix:** Add §6.2.1 "Type index": one table row per named type with its section and a one-line
definition, and move `ImportBinding` before `Dependency`. Minimum concrete definitions: the
following, then a `ViewDescriptor` listing the VPL payload fields named at line 1399 (origin, axes,
reversed, bounds, enclosure, dependencies):

```cpp
using ModulePath = std::string;
enum class SymbolKind : std::uint8_t { // the ten rows of §6.4
  GraphEntry, Routine, ClosureTemplate, Fragment, PredicateSet,
  Generator, View, Data, Initializer, Native
};
enum class Visibility : std::uint8_t { Public, Internal };
using CellHandle = OpaqueHandle<struct CellTag>; // with the epoch rule of §7.4
struct ClosureDescriptor {
  std::vector<CaptureSlot> captures;
  RoutineDescriptor body;
};
```

Declare the remaining option structs as "empty in ABI 1.0 except as stated" or list their fields.

### 3. (§1 line 41; §7.3 line 734) "Empty reference" rule contradicts itself

Full title: The rule for an "empty reference" contradicts itself and the current tree.

**Problem:** Decision 6 (line 41) says "`Absent`, `false`, an empty stream, and an empty reference
are different." §7.3 says "`false`, zero, empty text, an empty stream, and a reference with no
target are not `Absent`" and, in the next sentence of the same bullet, "`CellReference` with no
target is represented by `Absent`". The two sentences cannot both hold. The test row at line 2155
("Absent vs false vs zero vs empty text vs empty stream") omits the reference case, so the suite
would not catch either reading.

**Evidence:** In the current tree the empty reference is the absent value: `opcode_kind.hpp:376`
("true iff the operand is the empty reference, the answer absentAnswer() publishes"), and
`vortex_core.hpp:52-67` define `CellValue` with a distinct `Absent` alternative and `absentAnswer()`
returning `Absent{}`. A reference to a released cell also reads as the empty reference
(`opcode_kind.hpp:376-377`).

**Fix:** Delete "an empty reference" from line 41 and "a reference with no target" from line 734.
Replace the bullet with: "`Absent` means no value. `false`, zero, empty text, and an empty stream
are not `Absent`. A `CellReference` always has a target; a read that finds nothing, including a
reference to a released cell, yields `Absent`, never a null `CellHandle`."

### 4. (§7.6 line 845; §7.8 line 962) Cancellation, effect outcome, fault detail disagree

Full title: Cancellation, effect outcome, and fault detail are specified in two places that
disagree.

**Problem:** (a) §7.8 says that after an admitted external effect "`effectOutcome` is `Committed` or
`Unknown`", but `effectOutcome` exists only on `Fault`. A cancelled call returns
`Cancelled { CancelReason reason; }` (line 845), which has no `effectOutcome`, and `CancelReason` is
undefined. (b) The same event has two representations: `CallOutcome::Cancelled` and the fault codes
`CancelledByCaller`, `CancelledByDeadline`, `CancelledByUnload`. The text never says which the
runtime returns. (c) Line 962 says `BudgetExhausted` and `ContractViolation` "carry a detail record
naming the budget dimension or contract violation kind", but `struct Fault` has no detail field. (d)
The unknown-outcome state has three spellings: `EffectOutcome::Unknown`,
`FaultCode::EffectOutcomeUnknown`, `DebugEventKind::EffectUnknown`; `StagedRolledBack` has no event.

**Evidence:** Lines 845–848, 920–937 (`FaultCode`), 939–943 (`EffectOutcome`), 950–958
(`struct Fault`), 962, 971, and `DebugEventKind` at 1162–1167. The same payload gap appears at
§7.7's `StreamOutcome`.

**Fix:** Make `Cancelled` the only cancellation representation and delete the three `CancelledBy*`
fault codes:
`struct Cancelled { CancelReason reason; EffectOutcome effectOutcome{EffectOutcome::NotStarted}; };`
with `enum class CancelReason : std::uint8_t { Caller, Deadline, Unload };`. Add
`std::variant<std::monostate, BudgetDetail, ContractDetail> detail;` to `Fault`
(`BudgetDetail { BudgetDimension dimension; }`, `ContractDetail { ContractViolationKind kind; }`).
Drop `FaultCode::EffectOutcomeUnknown` (the field carries it) and add
`DebugEventKind::EffectRolledBack` so every `EffectOutcome` has an event.

### 5. (§6.1 line 241; §6.2) Symbol and module identity defined inconsistently

Full title: Symbol identity (§2.3, §6.1, §6.2, §7.2) and the `ModuleId` commitment are defined
inconsistently.

**Problem:** Line 241: "A symbol is identified by `(ModuleId, SymbolName)`", and line 126 defines
`SymbolRef` as "a `ModuleId` plus an export name". §6.2 introduces
`ExportKey = std::variant<SymbolName, PredicateKey>` and §9.4 says a predicate is identified by
`(functor, arity)`, so a predicate export is not a `SymbolName` and `SymbolRef` cannot name it.
`Runtime::resolve` takes `std::string_view symbol` and `Fault::symbol` is `optional<string>`, so
neither can carry a `PredicateKey` either; the cell projection (line 378) says the symbol cell's
content is `SymbolName` and has no place for an arity. Separately, the `ModuleId` commitment list
(lines 246–256) neither includes nor excludes `ModulePath` and `version`, yet `ModuleManifest`
carries both, `std:vql/add` is resolved by path, §6.5 refuses a duplicate `(path, symbol)`, and §8.2
promises "Equal canonical bytes produce equal ids". Whether two modules that differ only in path
share an id is therefore unspecified.

**Evidence:** Lines 126, 241, 328–338 (`Export`), 378 (symbol cell content), the
`resolve`/`resolvePredicate` pair at 614–619 and 1392, the commitment list at 246–256.

**Fix:** Define `struct SymbolRef { ModuleId module; ExportKey key; };` and use it at lines 126, 241
and 541; give `Fault` an `std::optional<ExportKey> symbol`; state that the symbol cell's content is
the canonical `ExportKey` text (`name` or `functor/arity`) and that the arity stays in
`LogicPackageDescriptor::predicate`. In §6.1 add either "The commitment includes `ModulePath` and
`version`" or "The commitment excludes `ModulePath` and `version`; path is a catalog label bound at
publish time", and update §6.5's duplicate-path rule to match.

### 6. (§7.7 line 882) `maxItems` cannot return more than one item

Full title: `PullOptions::maxItems` has no way to return more than one item.

**Problem:** `PullOptions` carries `maxItems{1}` ("bounded; 0 is invalid"), and `GlobalLimits`
carries `maxStreamItemsPerPull` ("must be >= 1"), but the result type is
`std::variant<Item, End, Pending, Cancelled, Failed>` with `Item { OwnedValue value; }` and line 899
says `pull` "returns one item, end, pending, cancellation, or failure". Two record fields bound a
quantity the result type cannot express. A conformance test cannot be written for "bounded pull".

**Evidence:** Lines 878–884, 886–893, 899; `GlobalLimits` at lines 794–801.

**Fix:** Remove `PullOptions::maxItems` and `GlobalLimits::maxStreamItemsPerPull` (one item per pull
is already bounded, and `BudgetLimit::streamItems` bounds the total), and change the sentence at
line 899 and the "Streams" test row (line 2158, "bounded pull") accordingly. If batching is wanted,
replace `Item` with `Items { std::vector<OwnedValue> values; }` where `1 <= size <= maxItems`, and
say End can follow only in a later pull.

### 7. (§6.4; §7.6 line 866; §9.5) Prose assigns decisions to missing fields

Full title: Prose assigns decisions to descriptors that have no field for them (§1 line 55; §6.4;
§7.6 line 866; §9.5 line 1404; §6.2 lines 328–338).

**Problem:** Three normative statements have no field to carry them. (a) Line 866: "The runtime does
not decide whether a named definition accepts named actuals; the descriptor does".
`RoutineDescriptor` has only an optional `FormalParameter::name`; nothing says whether named actuals
are accepted, yet §11.1 depends on it ("named `def` accepts positional actuals only; a closure may
accept named actuals"). (b) Decision 9 (line 55) says "compile-time entries ... have distinct symbol
kinds", but §6.4 has no such kind and §9.5 (line 1404) makes a compile-time export "a `Routine` with
`usage = CompileTime` in its frontend payload". Core cannot enforce "cannot be invoked as a runtime
symbol" by reading a frontend-owned payload it treats as opaque, which also conflicts with decision
2\. (c) `SymbolKind::Native` (§6.4) and `NativeRoutine` (§7.6) require a `NativeDescriptor` (§10.4),
but `struct Export` has `routine`, `closure`, `logic`, `view`, and `extensions` and no native slot.
`CallConvention::HostCallback` appears in no `SymbolKind` row.

**Evidence:** Lines 328–338, 417–436, 817–824, 866–869, 1404–1407, 1487–1496.

**Fix:** Add `bool acceptsNamedActuals{false};` to `RoutineDescriptor`. Add `CompileTimeEntry` to
`SymbolKind` (and to the §6.4 table with "never invocable at run time: `invoke` returns
`InvalidState`") and reword line 1404 to "a `CompileTimeEntry` export"; its frontend payload then
carries only the staging detail. Add `std::optional<NativeDescriptor> native;` to `Export`. Delete
`HostCallback` from `CallConvention` or add the §6.4 row that uses it, and say whether `Native`
(kind) and `Routine` + `NativeRoutine` (convention) are one mechanism or two.

### 8. (§10.1 line 1418) Grant scope is a string, not a structured record

Full title: Grant scope is a plain string while the text says scopes are structured records.

**Problem:** Line 1418 declares `using ScopeId = std::string;` and `GrantRecord::scope` has that
type, but line 1435 says "Scopes are structured records (store/publication/span, endpoint,
service/operation, target), not substring prefixes", and the security test row (line 2165) lists a
"path-prefix scope attack". With a string scope an implementer will compare prefixes. This also
breaks house rule 2 (structured data parsed back out of a string). `ScopeTemplate`, the request
side, is undefined. `expiresAtEpoch` does not say which epoch: §7.4 defines epochs per context
arena, while a grant is minted by the host across contexts.

**Evidence:** Lines 1418, 1426–1434, 1435–1436, and §7.4 (lines 757–781).

**Fix:** Replace `ScopeId` with the variant below (each alternative a struct of typed fields),
define `ScopeTemplate` as the same variant with an `Any` wildcard per field, change
`GrantRecord::scope` to `Scope`, and rename `expiresAtEpoch` to `expiresAtGrantEpoch` defined as "a
counter advanced by `Runtime` on revocation sweep, independent of arena epochs".

```cpp
using Scope = std::variant<StoreScope, PublicationScope, SpanScope,
                           EndpointScope, ServiceScope, TargetScope>;
```

### 9. (§7.2; §13.1 line 1921) Listings omit operations the prose relies on

Full title: The class listings omit operations the normative prose relies on (§7.2 lines 566–692;
§13.1 line 1921; §7.15; §9.3).

**Problem:** Operations used in prose do not exist in the listings, or have different names:
`ModuleBuilder::exportSymbol(exportDescriptor)` (line 1921) is not in `ModuleBuilder`, which has
only `create`, `bind`, and `finish`; `Context::createCallable` (§9.3, line 1359) is declared outside
`class Context`, while `Context::bindCallable` (line 664) is never described; `Runtime::publish`
takes only `std::span<const ModuleHandle>` and returns a new set, so the "generation replacement"
that §6.5 (line 454) permits and §7.15 step 4 ("atomically switch the `ModuleSetHandle` used by new
activations") has no call, and no `Context` method accepts a `ModuleSetHandle` (`moduleSet()` is
read-only); §6.5 requires dependency instances to be `Ready` first, but `instantiate` takes one
`ModuleId` and nothing instantiates dependencies; the frontend `Migration` entry (§7.15),
`DebugSink` registration (§7.14), grant minting (`GrantHandle`, `BudgetHandle`, `TraceHandle`,
`ActivationHandle` are created by no listed function), and the `kTailCall` advertisement (lines 817,
870\) have no declaration. Line 724 `OwnedValue::copyFor` returns a non-owning `Value`, while
`Context::copyValue` returns `OwnedValue`; the storage of the `copyFor` result is unspecified.

**Evidence:** Lines 566–692, 724, 1359–1363, 1921, 454, 1180–1200.

**Fix:** Add to the listings: `ModuleBuilder::addExport(Export)` (and use that name at lines 1921
and in §13.3), `Context::createCallable` inside `class Context` (delete `bindCallable` or add a
sentence defining it), `Runtime::publish(std::optional<ModuleSetHandle> base, ...)` so replacement
is `publish(base, {newModule}, {.replace = true})`, `Context::useModuleSet(ModuleSetHandle)` for the
§7.15 switch, `Runtime::instantiateClosure(set, module, options)` returning instances in dependency
order, `Runtime::setDebugSink`, `Runtime::issueGrant(GrantRecord)`, and a
`struct RuntimeFeatures { bool tailCall; }` field in `RuntimeOptions` (or `Runtime::features()`).
Make `OwnedValue::copyFor` return `OwnedValue`.

### 10. (§12.1–§12.3) Worked example fails the document's own rules

Full title: The worked example does not type-check under the document's own descriptor and fault
rules (lines 1751–1873).

**Problem:** (a) The `add` descriptor (lines 1796–1808) gives parameters of type `ScalarOperand` and
result `ScalarValue`. `FormalParameter::accepted` and `ResultPort::produced` are `ValueClassMask`
bits over `ValueKind` (line 1267), which has no such kinds; §12.2 itself says `ScalarOperand` is
"the raw operand-slot convention", which `FormalParameter` has no field for (§9.2 mentions "formal
slot bindings" without a type). (b) Row 112 (line 1773) names the policy by number (0, 1); the
examples call `ScalarRead(lhs, ExactlyOne)` (lines 1810–1811) and `ScalarRead(lhs, MissingAsAbsent)`
(lines 1845–1846). `ExactlyOne` also names `ResultArity::ExactlyOne` (line 1270), a different
concept. (c) `reverse(...)` (line 1861) and `fault "..."` (line 1825) are not defined operations;
the primitive table has no reverse and no fault opcode. (d) Line 1832 says overflow and inexact
conversion "are typed faults", but `FaultCode` has no overflow, inexact, or arithmetic code, and the
rows for 111–118 say only "typed refusal" or "typed fault" without a code. (e) `ScalarKind` returns
`Text=0, Int64=1, Double=2, Bool=3, Absent=4, Other=5` (line 1772) while the ABI `ValueKind` is
`Absent, Int64, Double, Bool, Text, ...` (line 700): two canonical kind numberings in one proposal
whose §9.1 says there is "one canonical `ValueKind` table".

**Evidence:** Lines 700, 1267–1270, 1772–1773, 1796–1808, 1810–1811, 1825, 1832, 1845–1846, 1861,
920–937.

**Fix:** Add to §9.1 `enum class SlotBinding : std::uint8_t { Value, RawOperandSlot };` and a
`SlotBinding binding` field on `FormalParameter`/`ResultPort`; write the example as
`lhs: accepted = {Text, Int64, Double, Bool, Absent}, binding = RawOperandSlot`. Name the two
policies `ReadPolicy::RequireOne` and `ReadPolicy::MissingAsAbsent` in the row 112 text and use them
in both examples. Define `reverse` in the text ("negates -1/1, keeps 0 and 2") or compute it with a
second `CompareInt64Double` call; replace `fault "..."` with `raise WrongValueKind`. Add
`FaultCode::ArithmeticOverflow` and `FaultCode::InexactConversion` and cite them in rows 116 and
118\. Rename `ScalarKind`'s result type `ScalarClass` and say it is an opcode-local encoding, or
reuse `ValueKind` numbering.

### 11. (§13.1; §13.2 line 1932) Migration rows have no owner; no `module.hpp`

Full title: Migration rows have no owning card, and `module.hpp` does not exist (§13.1 lines
1916–1927; §13.2 line 1932; §14).

**Problem:** §13.1 lists removals and replacements (`findModule`/`getOrCreateModule` first-match,
the `exportSymbol` overload, `resolve` first symbol, `VortexStdLib::call` fallback to
compiler-internal operand slots, `routineBindings_`) and says to "delete the old overload after all
callers move". No OAF card deletes them: OAF-11 says "Do not ... remove `exportSymbol` yet" (line
2007), and OAF-15/OAF-16 migrate callers without a deletion step. The first-match resolver therefore
survives past the last card, which contradicts decision 3 (line 29) and the owner ruling (§2.4).
Line 1932 says "`module.hpp` owns the builder", but §7.1 and OAF-11 name the files `module_abi.hpp`,
`module_descriptor`, `module_identity`, `module_loader`, `module_runtime`. No `module.hpp` exists
(`find apps -name 'module*'` finds nothing).

**Evidence:** Lines 1916–1927, 1932, 2007, 2078–2095; `vortex_core.hpp:596-602`; `vortex_stdlib.hpp`
(`routineBindings_`).

**Fix:** Add to OAF-15 and OAF-16 a final deletion step: "delete `VortexCore::findModule`,
`getOrCreateModule`, the unconditional `exportSymbol` append, and the first-match
`VortexStdLib::resolve`; `VortexStdLib::call` refuses a `GraphEntry` without a routine descriptor".
Assign `routineBindings_` to OAF-12. Change line 1932 to "`module_loader.hpp` owns the builder" (or
whichever header §7.1 intends) and use one name in §7.2, §13.1, §13.3, and OAF-11.

## MINOR

### 1. (lines 1983/2015 vs 1991/2072) Manifest format 1 is "introduced" and later "finalized"

OAF-11 introduces "module manifest format 1" (line 2015) and OAF-14 "finalizes" it (line 2072).
Under §7.12 ("a new format gets a new version and the old reader is deleted") any change between the
two cards needs a new number. Fix: state that format 1 is not persisted to a store or package until
OAF-14, or rename the OAF-11 format `0` and bump to 1 at OAF-14.

### 2. (lines 1985 vs 2034) OAF-12 table and body disagree

The table row says "stdlib transcript/fixtures rechecked"; the body says "regenerate
`tests/samples/vortex/group_opcode_transcript.txt`" (the file exists). Fix: use "regenerated and
rechecked" in the table.

### 3. Term and field drift across prose, tables, and listings

- Depth is `maxCallDepth` (`GlobalLimits`), `activationDepth` (`BudgetLimit`), `maxActivationDepth`
  (`Usage`), and `DepthLimit` (fault). Pick `activationDepth` and `maxActivationDepth` (line 993).
- `maxAbiMajor` (line 345) is commented "runtime's ABI major must equal this", and §7.12 compares
  majors for equality. Rename it `abiMajor`.
- `RoutineDescriptor::variadicFormalIndex` duplicates `FormalParameter::presence == Variadic`; drop
  the index. `Export::definition` and `RoutineDescriptor::entry` are both a `DefinitionRef`; say
  which wins.
- §6.1 names four terms `ModuleVersion` and `ModuleLocator`; the code uses `std::string version` and
  §6.7 uses `StoreModuleLocator`. Use one spelling.
- §2.3 (line 124) says `PortableCellRef`/`PortableSpan`; §6.8 (line 541) says
  `GlobalSpan`/`PrimediaSpan` (the latter exist in `spool.hpp` and `publication.hpp`). Name the ABI
  type and the engine type it maps to. Decision 6 (line 41) refers to "a separate variant" that
  §7.3's `Value` does not contain.
- Capability ids used in prose are absent from the core list at line 1432: "graft/learn" (§10.5),
  "the declared update-view capability" (§11.5). Add them or say they are frontend-defined.
- `vql.contract-executor@1` (line 1561) uses an `@version` notation defined nowhere;
  `ServiceRequirement` has `minVersion`. Write `{service, minVersion: 1}`.

### 4. (§6.5 lines 438–474; §7.14) Lifecycle diagram, prose, and event names do not match

The diagram shows artifact states `Discovered` and `Retired` and instance states `Allocated` and
`Failed`; the bullets define no `Discovered` or `Retired` transition, and `DebugEventKind` has no
`ModuleLinked`, `InstanceReady`, `InstanceFailed`, or `ModuleRetired`. Fix: delete the two undefined
states or add the bullets, and align event names to the states (`InstanceInitialized` to
`InstanceReady`).

### 5. (§18 lines 2273–2314; header) Open questions have no IDs; undefined references

The open questions are a numbered list, not the table with default and owner columns that the review
protocol's `U-X<k>` deferrals refer to. Q10 (line 2306) cites "the existing G9 owner query" without
a definition (the source is `.logs/cardG9-progress.md`, untracked). There is no version header to
bump (line 2316 has a dated history only). Fix: convert §18 to a table with ID, question,
recommended default, and blocking card; define G9 in one sentence; add `Version: 1` under `Status`.

### 6. (line 11; lines 1720–1722) S13–S18 are marked once, not per row

Line 11 says the last six scenarios are marked "explicitly"; §11.8 gives one note above the table
(line 1722) and the rows are unmarked. Fix: append "(map-only)" to the S13 to S18 row labels.

### 7. (§1 line 36; §10.4) Native "deferred" vs required descriptor

Full title: Decision 5 calls native ABIs deferred while §10.4 and §16 require a trusted-native
descriptor.

Decision 5 says native and untrusted-process ABIs are "separate, deferred boundaries", while §10.4
says trusted native modules exist in ABI 1.0 (disabled by default) and §16 lists the "trusted-native
descriptor" as required. OAF-13 keeps native disabled. Fix: reword decision 5 to "untrusted native
and process-boundary ABIs are deferred; a trusted-native descriptor is specified but disabled by
default".

### 8. (§12.1 lines 1762–1771; §14 table) Very wide table cells hurt review

The §12.1 `Contract` column and the §14 "Deliverable" column run to 300–420 columns per row after
`mdformat` padding, which makes diffs and terminal review hard. Fix: move each primitive's contract
into a numbered list under the table and keep only ordinal, name, and form in the table.

VERDICT: NOT CONVERGED
