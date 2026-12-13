# Round 1 critique: System Architect (vortex-module-abi.md)

Paths below are relative to the repo root. `doc:N` means `design/vortex-module-abi.md` line N.
Tally: 0 BLOCKING, 10 MAJOR, 4 MINOR.

Checklist outcome in one line each:

- Layer separation: the new headers sit in `apps/common/xanadu/vortex/` and name no UI or
  `libgleditor` type. The move of `VortexHost` is under-specified (MAJOR 9).
- VM-vs-frontend line: mostly well drawn (§5). The raw-scalar roster re-homes VQL policy in core
  (MAJOR 6).
- C++ justification: the ABI surface is justified as a "source ABI" (doc:547-566) but each large C++
  component (ledger, grants, sandbox, trace, debug sink, allocator) is not argued against Vortex or
  cells (MAJOR 2, 3).
- DRY: three existing budget/grant/fault models are not reconciled with the new ones (MAJOR 3).
- Lifecycle and reaping: handle release and generation retention are missing (MAJOR 4, 5).
- Hot path: the `+` extraction multiplies VM steps and the cost is not priced (MAJOR 6); per-context
  module materialization is not priced (MAJOR 10).
- Configurability: no limit has a default or a `system://*` home (MAJOR 8).
- Wildcards: the S02/S09/S11/S15/S16 machinery is on the funded critical path (MAJOR 2).

## BLOCKING

None.

## MAJOR

### 1. (§14, lines 1972-2142) No Proposal Register for changes to existing engine code

**Problem:** The document changes many existing engine, core, stdlib, and runtime files, but it has
no numbered Proposal Register. The OAF cards give scope and size but not, per change, why it cannot
live in the caller or compiler, its price, or its fallback. Only OAF-12 and OAF-18 have a fallback
(doc:1909-1912, doc:2273-2278), and that fallback is for 58/65 only.

**Evidence:** `grep -n "Proposal Register\|P[0-9]\b" design/vortex-module-abi.md` finds nothing. The
document modifies, at least: `opcode_table.hpp` (rows 111-118; refusing rows 58 and 65,
doc:1895-1899), `vortex_vm.cpp` (opcode execution, budget ledger, doc:1004), `arena_manifold.hpp`
(arena fuel folded into one ledger, doc:1002-1004; the fuel API is
`setExecutionLimits`/`workRemaining_`, `apps/common/xanadu/zigzag/arena_manifold.hpp:707-726`),
`vortex_core.hpp` (`findModule`, `getOrCreateModule`, `exportSymbol`, lines 598-603; removal at
doc:1922-1927), `vortex_stdlib.cpp` (bootstrap rewritten as module installs, doc:466-468;
`buildUiModule` and siblings moved out, doc:1989), `vortex_host.{hpp,cpp}` (moved, doc:1965),
`vortex_contracts.cpp` (VQL include removal, doc:1944), `mesh_evaluator.hpp` (`Frontend` enum and
source compilers moved, doc:1961-1964), and VAgent/VQL/VPL/ Vicon/Vprolog/VLACE compilers.

**Fix:** Add `## 14.0 Proposal Register`. One row per touched existing file or API: \`P1
opcode_table.hpp

- vortex_vm.cpp: rows 111-118, refusal rows 58/65`; `P2 arena_manifold.hpp: fuel charged through
  BudgetLedger`; `P3 vortex_core.hpp: findModule/getOrCreateModule/exportSymbol replaced by
  ModuleBuilder`; `P4 vortex_stdlib.cpp: bootstrap as module install`; `P5 vortex_host.\*:
  relocation`; `P6 vortex_contracts.cpp`; `P7
  mesh_evaluator.hpp`; and so on. Each row states: files, why a caller or compiler change is insufficient, cost (lines, cycles, fixture regeneration), and the fallback if the owner declines. Reference `P<k>\`
  from the OAF cards.

### 2. (§11.8, §14 OAF-13, lines 1718-1744, 1990-1991, 2039-2056) Wildcard machinery is funded on the critical path

**Problem:** §16 says wildcard scenarios are "reserved, not implemented" (doc:2211-2232). But §11.8
marks grants, effect staging, determinism/trace, sandbox profiles, debug events, quota vectors, and
reentrant callbacks as "now", and OAF-13 funds all of them as an L card that OAF-14 (package
promotion, the card every frontend card needs) depends on. No current frontend or in-tree consumer
requires `SandboxProfile`, `RuntimeFingerprint`, `DebugSink` redaction, effect transactions, or
`invokeIndependent`. The only concrete driver in this document is extraction of
`VqlAdd`/`VqlCompare` (§12) plus module identity and per-def exports (§11.1, §11.2). Everything else
is speculative generalization sized XL+L.

**Evidence:** doc:1991: `OAF-14 | OAF-11, OAF-13 | Owner / XL`. doc:2039-2056 (OAF-13 scope) lists
host-minted grants, structured scopes, effect staging, `SandboxProfile`, per-instance accounts,
`RuntimeFingerprint`, trace records, `DebugSink`, source maps, redaction, and six core services
(`vortex.clock`, `vortex.random`, `vortex.store`, `vortex.trace`, `vortex.log`,
`vortex.effect-handler`, doc:1117-1119). doc:1730-1744 mark S02, S09, S11, S15, S16, S18 as "now".
doc:2189-2209 requires a ten-program anti-overfitting suite that includes a native resource fixture,
a plugin corpus, and a replay trace, none of which any frontend uses. Section 3.1 itself says the
goal is "reserved extension points ... without implementing every extension now" (doc:151-152).

**Fix:** Split ABI 1.0 into a **core tier** and an **extension tier**.

- Core tier (OAF-11, 12, 14, 15-18): `ModuleId`, manifest, resolver, atomic publish, descriptors,
  `Value`/`Fault`, one budget ledger, and the cell projection.
- Extension tier (today OAF-13 and the §10.2/§7.10/§7.14 types): defined as manifest extension ids
  plus a required typed refusal, exactly as §16 already says for the "reserved" rows. Implemented
  only when a named consumer exists.

Concrete edits: change doc:1991 to `OAF-14 | OAF-11`; retitle OAF-13 to "Optional extension tier
(unfunded until a consumer exists)"; delete `SandboxProfile`, `RuntimeFingerprint`, `DebugSink`, and
`invokeIndependent` from OAF-11/13 mandatory scope; change the "now" cells for S09, S11, S15, S18 in
doc:1735-1743 to "reserved". Keep only what has an in-tree driver: typed `Fault`, the budget ledger
(M3), and grants where `ActorGrant` already exists (M3). List the consumer for every retained
mechanism.

### 3. (§7.8-§7.9, §10.1, lines 917-1005, 1412-1447) New budget, grant, and fault models duplicate three existing ones

**Problem:** The proposal adds `BudgetLimit`/`Usage`, `GrantRecord`, `Fault`/`FaultCode` (about 50
codes) and says "frontends do not add a private fuel counter" (doc:1004). It never reconciles these
with the models that already exist: `ActorGrant`, `EvaluationBudget`, arena fuel, VM cycles, and
`FaultKind`. After the change two of each would coexist, with "map into this structure at the
boundary" (doc:963) as the only bridge. This is the duplication DRY forbids.

**Evidence:**

- `ActorGrant` carries `maxInstructions`, `maxCells`, `maxLiveCells`, `maxOutputBytes`,
  `maxSolutions`, `maxMailboxBytes`, `expiresAt`, and `immutable`
  (`apps/common/xanadu/vortex/mesh_actor.hpp:60-74`). The document never mentions it (grep for
  `ActorGrant` in the doc finds nothing). `GrantRecord` (doc:1420-1430) re-invents subject, scope,
  budget, and expiry (`expiresAtEpoch` vs `expiresAt`).
- `EvaluationBudget{maxCycles,maxCells,maxSolutions,maxOutputBytes}`
  (`apps/common/xanadu/vortex/mesh_evaluator.hpp:15-20`) is a third budget shape. `BudgetLimit`
  (doc:976-986) is a fourth.
- `FaultKind{Budget, Contract}` with `ExecutionResult::fault`
  (`apps/common/xanadu/vortex/vortex_core.hpp:260-300`) is explicitly the typed-fault seam.
  `FaultCode` (doc:920-936) is a second enum; doc:962-965 only says the old one "maps into" the new
  one.
- The VM budget is a per-step cycle count: `cycleRoom_ = maxCycles - i - 1`
  (`apps/common/xanadu/vortex/vortex_vm.cpp:5748`), `run(cursor, maxCycles = 100000, ...)`
  (`vortex_vm.hpp:618`). Arena fuel is separate (`arena_manifold.hpp:707-726`). The doc says all
  charge "one `BudgetLedger`" (doc:1002-1004) without saying which of these four counters is
  replaced and which survive as the ledger's backing store.

**Fix:** Add a table to §7.9 titled "Existing budgets and faults this replaces or derives":

| Existing                                | Disposition                                                                                                                                                                                                                                         |
| --------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `ActorGrant` (mesh_actor.hpp:60)        | Becomes a projection of `GrantRecord` + `BudgetLimit`; fields map 1:1 (`maxInstructions`→`work`, `maxCells`→`allocations`, `maxLiveCells`→`liveBytes` or a new `liveCells`, `maxOutputBytes`, `maxSolutions`→`streamItems`); delete after OAF-13/16 |
| `EvaluationBudget`                      | Constructed from a `BudgetLimit`; no independent fields                                                                                                                                                                                             |
| arena `workRemaining_`, VM `cycleRoom_` | Backing counters of `BudgetLedger`; one writer, named                                                                                                                                                                                               |
| `FaultKind`/`ExecutionResult::fault`    | Replaced by `FaultCode`; `ExecutionResult` keeps only the `Fault`; delete `FaultKind` after the last caller moves                                                                                                                                   |

State that the ABI does not add a second enum: either `FaultCode` extends `FaultKind` in place, or
`FaultKind` is deleted in the same card.

### 4. (§7.2, §6.5, lines 566-690, 438-474) Most handle kinds have no release path

**Problem:** The ABI creates ten handle kinds and a reaping rule only for some. `Runtime` and
`Context` have `drain`/`unload` for `InstanceHandle`, `release(CellHandle)`, and
`close(StreamHandle)`. Nothing releases `ModuleHandle`, `ModuleSetHandle`, `SymbolHandle`,
`CallableHandle`, `ViewHandle`, `GrantHandle`, `BudgetHandle`, or `TraceHandle`. `maxHandles`
(doc:797) caps the table but nothing ever frees a slot, so a long-running host exhausts it. The
artifact state `Retired` (doc:443) is named and never defined: no trigger, no owner, no condition
for freeing a published generation.

**Evidence:** `Runtime` methods are `create`, `verifyAndLink`, `publish`, `resolve`,
`resolvePredicate`, `instantiate`, `initialize`, `createContext`, `inspect`, `drain`, `unload`
(doc:604-628). `Context` has `release(CellHandle)` only (doc:676). doc:757-780 and doc:810-812 say
"double release of a resource handle is a typed fault" but name no release call for those kinds.
doc:1194-1197: old generation unloads "only when its activations, streams, subscribers, native
calls, caches, and grants reach zero", which makes `ModuleSetHandle` snapshot lifetime part of that
condition, yet snapshots are only created, never released (doc:688-690).

**Fix:** Add to §7.2: a single
`template <class H> std::expected<void, Fault> Runtime::release(H handle)` that decrements the
runtime-registry reference for any handle kind, with `RuntimeInvalid`/`StaleHandle` on double
release. Define `Retired` in §6.5: *an artifact is Retired when no `ModuleSetHandle` snapshot,
instance, `CallableHandle`, or cache root references it; the runtime frees it at the next quiescent
point and reports `ModuleRetired` to the debug sink.* State the root set for generation reachability
in one list. Add a conformance row to doc:2150-2166: "handle table does not grow across 10 000
publish/instantiate/unload cycles".

### 5. (§13.2, §7.15, lines 1937-1940, 1198-1202) Session generations and caches grow without a retention rule

**Problem:** `VQLEngine::userDefs_` is replaced by "a session module generation. Each successful
query publishes a new immutable session generation; a query that references prior definitions
declares that generation as a dependency". In a REPL this builds an unbounded dependency chain: each
generation depends on its predecessor, so the closure hash and the retained code grow linearly in
the number of queries, and every `ModuleId` is recomputed over the whole closure. Today the table is
`unordered_map<string, DefDeclaration>` overwritten by name
(`apps/common/xanadu/vql/vql_engine.cpp:245-249`; `vql_engine.hpp:416`), so it is bounded by the
number of distinct names. The new form is strictly worse and unpriced. Likewise, "cache entries are
roots" (doc:1198) with no eviction or size bound, and the VLACE thunk cache (doc:1692-1693) is the
same root class.

**Evidence:** doc:1937-1940 (quoted above). doc:1198-1202 (caches). doc:1047 leaves trace retention
to the host with no default. §7.15 describes retaining the old generation until activations,
streams, and caches drain but does not bound how many generations may be retained.

**Fix:** In §13.2 replace per-query generations with a *rolling* session module: one mutable-until-
published overlay generation per session; a redefinition republishes only the changed definitions as
a delta whose `ModuleId` is computed over that delta plus the pinned base id, and superseded
generations are Retired when no live callable or stream pins them. In §7.15 add: a cache is a
reclaimable root with a documented byte/entry bound (a setting, see MAJOR 8), evicted LRU; eviction
is semantically invisible. State the cost: closure hashing is O(closure bytes) per publish, so the
rolling design must hash incrementally (Merkle over definition table), and price it in §12.5's
benchmark.

### 6. (§12.1, lines 1751-1788) Raw-scalar opcodes 111-118 put VQL policy in core and multiply VM steps

**Problem:** The proposal rejects "VQL policy in core under a neutral name" (doc:2262-2266), then
adds eight core opcodes whose contracts are VQL's policy: `ScalarRead` policy 0 "preserving VqlAdd's
empty/multi errors" (doc:1773), `InferScalarText` (VQL's "only a text against a number infers"),
`ScalarCanonicalText` as the mixed-kind fallback, and `ScalarAddChecked` with VQL's accepted-kind
matrix (Text/Text, Int64/Int64, Double/Double; Bool and mixed refused, doc:1779). It also costs
steps: today `+` is `VqlAdd` then `VqlBoxScalar` (two opcodes,
`apps/common/xanadu/vortex/opcode_table.hpp:1116-1135`). The template in §12.2 needs at least six
steps before any branch or comparison opcode (2 `ScalarRead`, 2 `ScalarKind`, 1 add, 1 box). The VM
charges one cycle per step (`vortex_vm.cpp:5748`; `run(..., maxCycles = 100000)`,
`vortex_vm.hpp:618`), so existing programs sized to a cycle budget fail earlier. The doc defers this
to an unquantified "benchmark ... must be explained and approved" (doc:1907-1912). Finally, the 128
in `InferScalarText` (doc:1774) is a literal copy of `maxInferredScalarTextBytes = 128`
(`apps/common/xanadu/scalar.hpp:91`), duplicating a constant instead of citing it.

**Evidence:** doc:1769-1779; doc:1790-1832 (add template); `opcode_table.hpp:1116-1135`;
`vortex_vm.cpp:5748`; `scalar.hpp:91`; `vortex_comparison.hpp:11-13`, where the existing comment
says the equality rules have one definition and callers outside the VM keep no copy.

**Fix:**

1. Add to §12.1 a per-row table with columns: *consumers other than `std:vql`*, *added VM steps on
   the `Int64+Int64` and `Text+Text` fast paths*, *lines of C++*. Compute the cycle-budget delta of
   `a + b` (today 2 steps; template ≥ 6 plus branches).
1. Any row with no non-VQL consumer (112 policy 0, 113, 117) is not a core opcode: express it in the
   `std:vql` template using shared helpers, or fold the VQL error text into the emitter. Keep core
   only the typed-bit mechanisms with a second consumer (114, 115, 116, plus exact add).
1. Replace "128" with "`xanadu::maxInferredScalarTextBytes`" and state it is read from that
   constant, not copied.
1. Make the fallback in §12.5 a numeric gate: the owner sets a maximum accepted step multiple and
   benchmark regression before OAF-12 starts; exceeding either keeps 58/65 as VQL-owned opcodes.

### 7. (§6.2, §9.1, lines 321-327, 371, 1278-1284) Frontend payloads are opaque byte blobs, not cells

**Problem:** The module's store geometry is cells
(`d.module.payload → namespaced frontend payload records`, doc:371-373), but the descriptors that
carry frontend meaning are `std::vector<std::byte>`: `ExtensionBlock::payload` (doc:321-327) and
`ContractRef::payload` (doc:1278-1284). VQL's contract representation today is a cell tree (the doc
says so at doc:1562, "uses the cell-tree contract format"). A byte blob in a cell store is the
"bencode/JSON stuffed into scalar cell text" the house rules forbid, and it forces each frontend to
define a private encoder/decoder and the loader to decode them for relocation (which needs the
reference roles inside the payload, doc:507-509, doc:1397-1401).

**Evidence:** doc:321-327, doc:1278-1284, doc:371-373, doc:1562; doc:507-509 requires promotion to
"walk typed references ... and frontend payload references", which is impossible for an opaque byte
vector.

**Fix:** Define `ExtensionBlock::payload` as a `PayloadRoot` (a module-local `DefinitionRef` to a
cell subtree under `d.module.payload`), not bytes. The canonical bencode package form is generated
from the cell subtree by the one serializer (doc:386-391), and bytes exist only in the package
encoding. Frontends register a typed-reference schema (field-role table, doc:389-391) so promotion
can walk payload cells; absent a schema, an optional block is dropped and a required block refuses.
Apply the same change to `ContractRef` (a cell root, not bytes).

### 8. (§7.5, §10.2, §7.9, lines 794-803, 1453-1465, 976-986) No limit has a default, a unit, or a `system://` home

**Problem:** `GlobalLimits`, `SandboxProfile`, `BudgetLimit`, `PullOptions`, `ActorOptions`-style
replay retention, the cache bound, the native/trace settings, and the manifest "bounded depth"
(doc:1073) are all named without a value, a default, or a place to configure them. The repository
rule is that runtime tunables live in `system://*` stores and have no naked magic numbers
(`AGENTS.md`, "Sovereign keymap, config & Vortex"). Fields such as `maxHandles`,
`maxModuleDescriptors`, `maxOpcodes`, `maxDescriptorRecords`, `maxReferences`, `maxInitializerWork`
(doc:797-798, doc:1456-1459) are exactly the "fixed small caps" the house style prices and exposes.
\`maxStreamItemsPerPull

> \=
> 1`is acceptable as a validity rule, but`PullOptions::maxItems{1}`is a hard-coded default. Existing defaults are real and discoverable:`maxDepth{128}` (`vortex_vm.hpp:141,310`), `maxCycles
> \=
> 100000`, `ActorOptions` defaults (`mesh_actor.hpp:76-85`), `SyntaxLimits` (`mesh_evaluator.hpp:34-38`), `ValueLimits` (`mesh_value.hpp`, `4
> \* 1024 * 1024`, `64 * 1024 * 1024`, `65536`). `grep -n "system://" design/vortex-module-abi.md\`
> returns nothing.

**Evidence:** doc:794-803, 976-986, 1453-1465, 1073, 879-883; existing defaults cited above.

**Fix:** Add a §7.5.1 "Limits and settings" table: one row per limit with *name, unit, default,
upper bound if any, price (what a default of this size costs), settings path, and which existing
default it inherits*. Place them under one `system://vortex/limits` slice (module, stream, budget,
sandbox, trace, cache families). State: no limit has a compiled-in value except as a documented
default of that slice; the runtime reads them at `Runtime::create`; a sandbox profile selects values
from the slice and may only lower them. Reuse the existing defaults above where they apply instead
of inventing new ones.

### 9. (§5, §13.4, OAF-7/OAF-8, lines 225, 1965-1970, 1988-1989) `VortexHost` and UI-module relocation have no legal destination

**Problem:** OAF-7 moves `VortexHost` "to application/UI composition" and OAF-8 moves
"UI/Xuzz/bridge modules out of core stdlib", with no path. The repository layering is strict:
`apps/common/xanadu/` must not include UI or `apps/xuzz/`; UI lives in `apps/common/ui/`; program
wiring in `apps/xuzz/` (`AGENTS.md`, "Core architectural boundaries"). `VortexHost` has a UI
consumer: `apps/common/ui/slice/zigzag_visualizer.hpp:13` includes `vortex_host.hpp` and uses it in
its public API (lines 246-248, 379-385, 770). If `VortexHost` moves to `apps/xuzz/`,
`apps/common/ui/` would include `apps/xuzz/`, which inverts the allowed direction. If it moves to
`apps/common/ui/`, the `xuzz_app.cpp` user is fine but the `tests/xuzz` suites that include it (52
files) need that path. The document does not choose. `buildUiModule`, `buildNavModule`,
`buildBridgeModule`, `buildXuzzModule` (`vortex_stdlib.cpp:116-121`) have no named destination
either.

**Evidence:** `grep -rln vortex_host.hpp apps` lists `apps/xuzz/xuzz_app.cpp`,
`apps/common/ui/slice/zigzag_visualizer.hpp`, and the two `vortex_host.*` files.
`vortex_host.hpp:30-34` includes `vpl/execution.hpp`, `vprolog/compiler.hpp`, `vql/compiler.hpp`,
`vql/vql_engine.hpp`, so it is already a multi-frontend composition root, not a UI class.

**Fix:** State destinations: `VortexHost` → `apps/common/ui/vortex_host/` (UI composition, may
include frontends and the ABI, nothing in `xanadu/` may include it) *or* keep it in
`apps/common/xanadu/` renamed `vortex_session` with the UI-facing pieces split off; pick one and
name the include-direction check. Name where `std:ui`, `std:nav`, `std:bridge`, `std:xuzz`,
`std:xudu` module installers go (`apps/common/ui/vortex_modules/`, installed by `apps/xuzz/` at
startup through the public module installer). Add a boundary test row: `tests/xuzz/` greps that
nothing under `apps/common/xanadu/` includes `apps/common/ui/` or `apps/xuzz/`.

### 10. (§6.2, §7.11, lines 355-361, 1054-1058) Per-context module materialization is not priced

**Problem:** The ABI says "Immutable verified module artifacts may be shared" across contexts
(doc:1057), and a module's code is cells reached through a private `DefinitionRef`→`CellRef` table
(doc:355-361). But executable graphs live in an arena, and `WorkerContext` owns its own
arena/core/VM/stdlib (`apps/common/xanadu/vortex/worker_context.hpp:51-80`). `VortexStdLib`'s
constructor runs `bootstrap()` (`vortex_stdlib.cpp:48`), which builds 18 stdlib modules per context
today. The document does not say whether a published module's code is installed once into the shared
read-only base (`WorkerContext(baseManifold)`) and shadowed per context, or re-materialized in every
worker's arena. It adds `std:scalar` and `std:vql` (and the whole ABI's per-def exports) to a path
that already pays full stdlib construction on every worker, and it does not price the per-context
memory or the startup latency.

**Evidence:** doc:1054-1058, doc:355-361; `worker_context.hpp:51-62`; `vortex_stdlib.cpp:48,82-121`;
`vortex_host.cpp:151-156` (bootstrap per extra context and for the primary).

**Fix:** Add to §7.11: "A published module generation is materialized once into the shared base
manifold when its dependencies are all base-resident; per-context state is a shadow overlay holding
only instance cells. A module that cannot be base-resident (contains mutable instance state) is
materialized per context." Give the per-context cost: bootstrap steps and arena cells for the
current 18 modules plus `std:scalar`/`std:vql`, and require OAF-8 to measure worker-start latency
before and after. Name the `DefinitionRef` table as per-arena data, not a shared artifact field.

## MINOR

### 11. (§7.5, lines 783-812) `Allocator` virtual interface duplicates the arena's allocation path

`Allocator` with virtual `allocate/deallocate` charges "same memory account" as arena cells
(doc:806- 808) while the arena has its own scratch/cell limits
(`setExecutionLimits(cells, work, scratchBytes)`, `arena_manifold.hpp:707-713`). State which
counters the ABI allocator feeds and that it is not a second global allocator hook. Consider
`std::pmr::memory_resource` instead of a bespoke interface.

### 12. (§7.3, lines 695-755) `Value` is a fourth value model

`CellValue` (`vortex_core.hpp:56-57`), the VQL query scalar (`zigzag::QueryScalar`), and the mesh
literal types are already three scalar/value variants. `Value` adds one more. The doc says there is
one conversion boundary (doc:754-757); name that function and list its three round-trip tests, and
say `ValueKind` is generated from the same table as `CellValue`'s alternatives so they cannot drift.

### 13. (§6.2, lines 264-345) `RuntimeFingerprint`, `DeterminismDeclaration`, `ServiceRequirement.required` flags are unconsumed

Types such as `ImportBinding::selected`, `VersionRange::expression`, `CapabilityRequest::rationale`,
and `Export::visibility` have no stated reader. Drop fields with no consumer in the core tier or
mark them extension-tier (ties to MAJOR 2).

### 14. (§12.5, lines 1892-1912) Retirement rows 58/65 stay in the opcode enum

"Reserved rows whose execution is an explicit refusal" keep two dead opcodes in `opcode_table.hpp`
and every table that mirrors it. Say whether `opcode_tables_agree_test.cpp` (doc:2036) enforces the
refusal rows, and say they are deleted at the next ops-format bump (OAF-9) rather than kept forever.

VERDICT: NOT CONVERGED
