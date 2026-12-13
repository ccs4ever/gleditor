# Vortex module system and public VM–frontend ABI

Status: proposal, 2026-12-12. Evidence tree: `/data/git/gleditor-restore/.worktrees/vql-completion`,
head `0233172f251d79fabdefc3f63791d2ac123bb708`. This is a design document only. It changes no
source, format, fixture, build, or test.

Inputs are the five workstream reports in `.logs/w1/` (`vortex-module-abi-wildcard.md`,
`vql-functions-modules.md`, `frontend-module-systems.md`, `vql-compare-add-routines.md`,
`opcode-frontend-audit.md`) and `owner-rulings.md`. The wildcard report's scenario map names
S01–S18, but its detailed sections stop at S12; this proposal treats all eighteen map rows as
requirements and marks the last six explicitly where they shape the design.

A search of `design/` finds no equivalent module/ABI proposal. The only filename match,
`design/vagent-module-checking-plan.md`, is a plan for VAgent's source-level import catalog and
template checking. It is an input to this design, not a competing VM module ABI.

## 1. Decisions in one page

The proposal makes these decisions:

1. **A module is the unit of code identity, dependency, authority, loading, and lifetime.** A symbol
   is a named export of a module. A query, agent image, array expression, predicate package, or
   procedure is not a different kind of module; it is a frontend payload over one module mechanism.
1. **VM/core owns mechanism; frontends own language policy.** Core owns manifests, identity,
   resolution, lifecycle, handles, values, activation, ownership, budgets, faults, services,
   determinism, relocation, and atomic generation publication. A frontend owns syntax, types,
   purity, import-name precedence, clause order, generator semantics, array view semantics,
   laziness, and state migration.
1. **Keep the spatial projection, add a real descriptor.** `home +d.stdlib`, `module +d.symbols`,
   and `symbol +d.values` remain the store geometry. The first-match/duplicate-append behavior does
   not. One canonical module/symbol descriptor in `vortex/` drives host, store, and mesh loading.
1. **Content identity, not spelling.** A `ModuleId` is a SHA-256 commitment to the canonical
   manifest and code closure. `std:math`, a version string, a filesystem path, and a store edition
   are locators or labels, not identity. Dependencies are resolved to exact `ModuleId`s before
   publication; source version constraints belong to the compiler/lock layer.
1. **The public ABI is a C++23 source ABI with opaque generational handles.** It is not a stable C
   binary ABI and does not make in-process native plugins safe. Frontends compile against
   `vortex/module_abi.hpp`; callers never dereference a handle, a `CellRef`, or a VM pointer. Native
   and untrusted-process ABIs are separate, deferred boundaries.
1. **Absence is a value, references are references, and scalars are exact.** `Absent`, `false`, an
   empty stream, and an empty reference are different. A cell reference never travels as an Int64.
   `CellHandle` is arena-bound; portable references are a separate variant used only at IO/mesh
   boundaries. NaN and text/scalar canonicalization rules are explicit.
1. **Every effect needs an explicit grant and every call has a budget vector.** A manifest requests
   authority; it does not confer it. Purity flags are metadata, not security. Work, memory,
   allocation count, depth, host calls, stream items, and effects have separate counters. Replay
   grade determinism additionally pins scheduler and host inputs.
1. **Activations bind immutable module generations.** Installation is atomic and does not mutate a
   running symbol table. New activations use an explicitly published generation; old activations
   finish on their old generation; draining and unload are observable. State migration is a frontend
   entry point, never an inferred structural patch.
1. **One callable model covers graph routines, VQL frames/closures, VAgent fragments, Vicon
   generators, and logic predicates.** The call convention says which invocation mechanism is used;
   it does not turn every export into a one-entry-op/one-result function. Streams, predicates,
   views, compile-time entries, data constructors, and native entries have distinct symbol kinds.
1. **VqlAdd extracts first; VqlCompare follows after its shared callers have an honest home.** Both
   use compiler-resolved routines in a VQL-owned `std:vql` module. Non-suspending routines may be
   instantiated as call-site graph templates, preserving sealed-mesh execution without pretending
   that `Call` has frame isolation. VqlCompare is not retired while `equalByValue` remains an
   unowned copy of its policy.

## 2. Problem and current state

### 2.1 The common mechanism is too shallow for its clients

`VortexCore::findModule` scans `home +d.stdlib` for text, `getOrCreateModule` appends a path, and
`exportSymbol` appends a symbol with a `+d.values` entry. `VortexStdLib::resolve` takes the first
matching module and symbol. That is enough for `std:math/abs`; it is not enough for reusable
language modules:

- there is no signature, dependency manifest, collision rule, initializer, version, capability
  record, or service requirement on an ordinary export;
- duplicate exports are silently ambiguous and resolution order decides the winner;
- a module path is text, not a versioned or content-verified identity;
- there is no source import resolver, lock record, initialization protocol, or hot-generation
  publication;
- persistence has three roads: VQL/VPL `exportProgram`, stdlib module promotion, and VAgent lineage
  seeding, with overlapping but different relocation rules.

The frontends have therefore grown private mechanisms: VQL session definitions and frame/closure
descriptors, VPL view provenance and `targetLibrary`, VAgent fragments and lineage shapes, Vicon
procedure tables and resume state, Vprolog's functor-only predicate map, and VLACE's parsed-but-
ignored imports. Vlog is a shared logic runtime, not a module language.

`targetLibrary` is the sharpest example. VQL and VPL each export one whole compiled program under
one configured name. That symbol has no parameter names, kinds, presence/default protocol, captures,
result contract, dependencies, or effects. `VortexStdLib::call` then writes host arguments into
compiler-internal graph operand slots. It is a whole-program packaging switch, not a function
library ABI.

### 2.2 The real callable mechanisms are worth preserving

The design does not start from zero. It lifts mechanisms already exercised by tests:

- VQL frame descriptors distinguish `Cell`, `Stream`, and private `Groups` ports, hidden capture
  streams, presence bits, rest parameters, named formals, defaults, result ports, and bounded
  activation depth.
- VQL closure values carry capture streams; VQL and VLACE use `CreateClosure`, `ApplyClosure`,
  `InvokeFrame`, and `ReturnFrame`. Escaping closures keep their creator-frame data alive.
- VAgent fragment descriptors carry entry, ordered parameter metadata, result/produced records,
  purity/closedness, references, and a replay recipe. Its `d.target-module` symbolic rebinding is
  stronger than VQL's name-only library options.
- VPL views carry axes, reversal, bounds, enclosure, and dependency cells. Flattening those into a
  generic vector would change meaning.
- Vicon procedures produce zero or more results and use VM-owned resume tokens. Vprolog predicates
  need `(functor, arity)` identity and clause-order/update-view semantics.
- `InvokeFrame` isolates recursive VM activations. `VortexStdLib::call` does not: it is a host
  spawn-and-run helper that refuses while guards or activation frames are active. Recursion is not
  evidence of safe host reentrancy.
- A `WorkerContext` owns a share-nothing arena/core/VM/stdlib bundle over a shared base. That is the
  threading and isolation unit the ABI must expose rather than hide behind a global VM pointer.

### 2.3 Portability and identity limits are semantic, not incidental

R8 makes ephemeral `CellRef`s, dense indices, scratch addresses, live cursor maps, and live
choice/mark stacks non-portable. Export already refuses base-backed graphs without the required
bindings, unbound foreign proxies, live frames/guards/choices, and live return frames. Sealed mesh
artifacts additionally refuse frame and closure opcodes. A successful ordinary module import must
not launder those refusals into apparent portability.

The public ABI therefore distinguishes:

- an arena-local `CellHandle`, valid only in its runtime/context/epoch;
- a `PortableCellRef` or `PortableSpan`, valid only after explicit promotion/globalization;
- a `ModuleId`, valid across stores and machines when the bytes match;
- a `SymbolRef`, which is a `ModuleId` plus an export name, never a cell number.

### 2.4 The owner's correctness ruling applies

There is no production compatibility obligation to preserve an incorrect form. This design does not
add legacy aliases, accepted-old-shape tables, forwarding headers, translation shims, or a second
resolution path. When a format changes, it gets a new version and the old reader is removed. Old
malformed forms are refused by name. The same rule applies to `targetLibrary`, duplicate symbols,
raw-integer cell references, functor-only predicate identity, and VQL policy hidden in a generic
opcode name.

## 3. Goals and non-goals

### 3.1 Goals

- One module model and one public VM–frontend ABI for VQL, VPL, VAgent, Vicon, Vprolog, VLACE, Vlog
  packages, and host-provided packages.
- Deterministic, reviewable symbol resolution and module identity independent of local cell numbers,
  home/dimension ordinals, filesystem location, and worker count.
- Explicit separation of code identity, data identity, authority, and runtime-service requirements.
- Safe ownership across calls, streams, closures, stores, workers, and mesh artifacts.
- Typed failures, cancellation, and resource accounting that do not require parsing messages.
- A conformance suite that can distinguish correct implementations from VQL-only or VAgent-only
  lookalikes.
- A migration path that preserves correct existing behavior while deleting incorrect forms.
- Reserved extension points for staging, effects, resources, type validators, replay, hot upgrade,
  native modules, and heterogeneous targets, without implementing every extension now.

### 3.2 Non-goals

- A source syntax shared by all frontends. VQL, VPL, VAgent, Vicon, Vprolog, and VLACE keep their
  own grammars and name-binding rules.
- A universal type theory, effect-row language, proof format, purity checker, or state-migration
  algorithm.
- A stable binary ABI for in-process native plugins. Native code is not a safe sandbox.
- Transparent distributed spawn, state migration, exactly-once RPC, portable continuations,
  whole-mesh deterministic replay, or cross-language macros.
- Preserving old incorrect forms for compatibility.
- Moving VQL's `TypeExpr`, VAgent's `$owner`, VPL's view semantics, VLACE's HM schemes, or Vicon's
  resume tokens into the VM as fake generic language features.
- A second opcode table, module registry, value model, budget ledger, or package resolver in a
  frontend.

## 4. Principles and invariants

The following are normative. A later section may refine them but may not weaken them.

1. **One canonical table at the lowest shared layer.** `opcode_table.hpp` remains the sole opcode
   fact table. A new `module_descriptor`/`module_identity` implementation in `vortex/` is the sole
   module fact and serialization table. Frontends supply payloads and policies; they do not copy
   opcode acceptance, module layout, or resolution logic.
1. **Mechanism below, policy above.** A core entry point never says “VQL pure means read-only”,
   “skip `$owner`”, “flatten axes”, or “this Prolog predicate wins”. Those are frontend inputs.
1. **No raw identity at a boundary.** An Int64 is not a cell reference. A `CellRef` is not a
   portable identity. A module path is not a code hash. A pointer is not a capability.
1. **Absence is explicit.** No `noCell`, empty-string, zero, false, or sentinel handle stands for
   “missing”. Public APIs use `std::optional`, `std::expected`, `Absent`, or empty streams as their
   contracts require. Internal wire/disk formats may have their existing explicit encodings.
1. **No ambient authority or ambient VM.** Running code reaches the host only through a bound
   service table and grants in its call context. There is no global “current VM” and no safe
   re-entry into a VM that is already mutating an arena.
1. **Validation precedes visibility.** A module's descriptors, references, control targets,
   dependencies, initializers, and resource demands are validated before any symbol becomes
   resolvable or caller state is mutated.
1. **Atomicity.** Installation, generation publication, and initialization either complete or leave
   the previous state untouched. A failed initializer cannot leave half a module visible.
1. **Generations and epochs.** Code is immutable once published. Arena-local handles carry an epoch
   and become stale on the operation that invalidates them; use-after-epoch is a typed fault, not
   undefined behavior.
1. **Budgets compose.** A child call receives at most the caller's remaining authority and budget.
   Work already spent is not refunded on failure. Cancellation does not forge a successful result.
1. **Determinism is a declared boundary.** Replay-grade execution pins module closure, runtime
   services, scheduler policy, worker count, and injected host inputs. Source text alone is not a
   replay guarantee.
1. **Frontend metadata is namespaced and versioned.** VQL `TypeExpr`, VAgent type/purity records,
   VPL view descriptors, and VLACE HM schemes are extension payloads. Their absence, presence, and
   required validator are distinguishable.
1. **No silent fallback.** A missing service, executor, validator, dependency, capability, or target
   feature refuses by name. It never means “accept”, “empty”, or “run without the check”.
1. **Generated and handwritten artifacts obey the same ABI.** A staged macro's output, a compiler-
   generated routine, and a hand-built module have the same relocation, dependency, identity, and
   validation rules.

## 5. The dividing line

| Concern         | VM/core owns                                                                  | Frontend owns                                                          | Host/application owns                |
| --------------- | ----------------------------------------------------------------------------- | ---------------------------------------------------------------------- | ------------------------------------ |
| Module identity | Canonical manifest, code-closure hash, `ModuleId`, dependency pins            | Source-level name/version and package grouping                         | Trust roots and accepted signers     |
| Import binding  | Exact symbol resolution, alias table representation, collision refusal        | Alias/selective/precedence rules and diagnostics                       | Import search paths and lockfile UX  |
| Symbols         | Kinds, descriptors, entry/signature/capture/result references                 | Which declarations become exports and source signature lowering        | Catalog presentation                 |
| Values          | Handles, scalars, absence, streams, ownership, epochs, relocation             | Type/coercion/view/thunk/generator semantics                           | Marshalling to external protocols    |
| Calls           | Activation, frames, dynamic fragments, presence/arity checks, budgets, faults | Named-argument policy, defaults meaning, purity, recursion eligibility | REPL call policy                     |
| Effects         | Grants, service binding, staging, cancellation, unknown-outcome reporting     | Effect inference/handlers and recovery syntax                          | Which grants to issue                |
| Persistence     | One relocation/package primitive, home mapping, closure validation            | Which roots are exported and payload encoding                          | Store selection and prompts          |
| Mesh            | Artifact validation, exact closure installation, portable values              | Source runner selection and materialization policy                     | Peer policy and transport            |
| Lifecycle       | Validation, init ordering, generation publication, drain/unload               | State schema/migration entry and compatibility                         | Upgrade authorization                |
| Observability   | Stable events, trace boundary, redaction hooks, source-map format             | Semantic state digest and source-level steps                           | Retention, UI, export location       |
| Native code     | Native target requirement and process-boundary contract                       | Marshalling and exposed native types                                   | Library loading, signatures, sandbox |

`VortexHost` is the application composition root. It may install UI modules and issue grants; it
does not define module semantics. Mesh is a transport/execution target, not a second loader.

## 6. Module model

### 6.1 Identity, names, namespaces, and versions

A module has four different names:

| Name            | Meaning                                                       | Used for                                                        |
| --------------- | ------------------------------------------------------------- | --------------------------------------------------------------- |
| `ModuleId`      | 32-byte content digest                                        | Dependency, authority, cache, mesh, replay, generation identity |
| `ModulePath`    | Logical path such as `std:vql` or `vagent:orders`             | Human/catalog organization and source import lookup             |
| `ModuleVersion` | Frontend-chosen semantic version plus optional build metadata | Source constraints and presentation; never identity by itself   |
| `ModuleLocator` | Store/publication/package location plus `ModuleId`            | Fetching bytes; never resolution after verification             |

A symbol is identified by `(ModuleId, SymbolName)`. A `SymbolName` is nonempty UTF-8, contains no
NUL or `/`, and is unique within the module. `ModulePath` uses the existing `prefix:path` spelling
with a restricted ASCII grammar; `/` separates a symbol in a display path but is not part of a
symbol. These are display/namespace rules, not a security boundary.

The `ModuleId` commitment covers, in canonical order:

1. module format, ABI range, target requirements, and required extension ids;
1. exact dependency `ModuleId`s and their symbolic import bindings;
1. export table and symbol descriptors, including entry/definition references;
1. initializer and service/capability requirements;
1. the canonical code-closure digest: opcode ordinals, reference roles, descriptors, constants,
   dimension names, and frontend payloads; and
1. native target descriptors and native library digest for a native module.

It excludes signatures, filesystem paths, timestamps, local `CellRef`s, home ordinals, worker count,
and host grant decisions. Debug source maps may be a separate signed sidecar; a debug build that
includes them in the runtime closure must do so deterministically.

Source manifests may contain version ranges. The compiler resolves them and writes an installed
manifest containing exact `ModuleId`s. A runtime loader does not choose “latest”. A mismatch between
a requested locator and its bytes is `ModuleIdentityMismatch`, even when the path and version match.

### 6.2 Manifest and canonical records

The canonical C++ model is the following shape (field names are normative; representation details
are private to `vortex/module_descriptor.cpp`):

```cpp
namespace zigzag::vortex::abi {

struct AbiVersion {
  std::uint32_t major;
  std::uint32_t minor;
};
inline constexpr AbiVersion kAbiVersion{1, 0};

struct ModuleId {
  std::array<std::byte, 32> sha256;
  friend bool operator==(const ModuleId &, const ModuleId &) = default;
};

struct VersionRange {
  std::string expression; // frontend-owned syntax, checked before install
};

using SymbolName = std::string;

struct PredicateKey {
  std::string functor;
  std::uint32_t arity;
};
using ExportKey = std::variant<SymbolName, PredicateKey>;

struct Dependency {
  ModulePath path;
  VersionRange sourceConstraint;
  ModuleId resolved; // exact in an installed manifest
  std::vector<ImportBinding> bindings;
};

struct ImportBinding {
  ExportKey remote;
  std::optional<SymbolName> localAlias; // frontend may namespace it further
  bool selected;
};

struct ServiceRequirement {
  ServiceId service;
  std::uint32_t minVersion;
  bool required; // false means an explicitly optional feature
};

struct CapabilityRequest {
  CapabilityId capability;
  ScopeTemplate scope;
  bool required;
  std::string rationale;
};

struct ExtensionBlock {
  std::string namespaceId; // e.g. "vql.types", "vagent.lineage"
  std::uint32_t version;
  bool required;
  std::vector<std::byte> payload;
};

struct Export {
  ExportKey key;
  SymbolKind kind;
  DefinitionRef definition; // module-local, never a raw CellRef
  std::optional<RoutineDescriptor> routine;
  std::optional<ClosureDescriptor> closure;
  std::optional<LogicPackageDescriptor> logic;
  std::optional<ViewDescriptor> view;
  std::vector<ExtensionBlock> extensions;
  Visibility visibility; // Public or Internal
};

struct ModuleManifest {
  std::uint32_t manifestFormat; // 1 for this proposal
  ModulePath path;
  std::string version;
  AbiVersion minAbi;
  std::uint32_t maxAbiMajor; // runtime's ABI major must equal this
  TargetRequirements target;
  std::vector<Dependency> dependencies;
  std::vector<Export> exports;
  std::optional<SymbolName> initializer;
  std::vector<ServiceRequirement> services;
  std::vector<CapabilityRequest> capabilities;
  std::vector<ExtensionBlock> extensions;
  DeterminismDeclaration determinism;
};

} // namespace zigzag::vortex::abi
```

`DefinitionRef` is a module-local index into a definition table. The table maps each entry to a
store cell, frame descriptor, fragment head, predicate key, native entry, or data value. It is the
only place a descriptor acquires a `CellRef`, and that mapping is private to the VM. The public ABI
never exposes it.

Cell projection uses the existing dimensions and a module-owned dimension bundle, not a larger
`SystemDimensions`:

```text
home
  +d.stdlib → module cell (content: ModulePath)
module
  +d.module.id          → ModuleId bytes
  +d.module.manifest    → manifest record
  +d.module.dependency  → dependency records, +d.step chained
  +d.module.capability  → capability request records
  +d.module.service     → service requirement records
  +d.module.initializer → initializer symbol
  +d.symbols            → exported/internal symbol cells
symbol (content: SymbolName)
  +d.values             → graph entry, value, fragment head, or native descriptor
  +d.module.kind        → canonical SymbolKind role cell
  +d.module.signature   → Routine/Closure/View/Logic descriptor
  +d.module.payload     → namespaced frontend payload records
```

The `d.module.*` dimensions are resolved/minted by the module subsystem through
`findOrMintDimension`; they are not frontend-only `SystemDimensions` entries. Field identity is a
dimension or canonical role cell, never a text key parsed back from content. One serializer produces
both the cell projection and the package's canonical bencode manifest; there is no second manifest
definition in VAgent, VQL, mesh, or the host. `SymbolKind` role cells are minted from one
`kSymbolKindNames` table in the module subsystem, and record fields use one canonical field-role
table; neither is duplicated in a frontend.

### 6.3 Dependencies and import resolution

An installed dependency graph is acyclic in ABI v1. The restriction is deliberate: it gives one
initialization order, one unambiguous symbol closure, and a finite preflight. A frontend that needs
mutually recursive source units compiles them into one module. Self-import is a cycle and is
refused. This can be revisited only with an explicit recursive-instantiation proposal.

Compilation produces a `ResolvedImportTable` before execution:

1. The frontend parses its own import syntax and computes candidate module paths/constraints.
1. The resolver finds the exact candidate bytes, verifies each `ModuleId`, checks ABI/target/service
   requirements, and applies the lock/pin.
1. It computes a topological order and rejects cycles, missing modules, conflicting exact pins, and
   incompatible versions.
1. For every source binding, it records `(dependency index, remote symbol, local alias)` in the
   manifest. A selector that names a missing export is a compile/link error even when unused.
1. Runtime lookup uses only this table. There is no ambient search path and no first-match fallback.

An alias collision, two imports introducing the same unqualified frontend name, or an alias bound to
two origins is a frontend diagnostic. Core enforces the weaker invariant that each resolved binding
has exactly one target. VAgent's “own methods, then used capacities, then implicit `std:agent`” rule
is one frontend's precedence policy over this table; VQL's lexical shadowing and VLACE's qualified
names are others.

### 6.4 Export and symbol kinds

`SymbolKind` is deliberately small and mechanism-oriented:

| Kind              | Meaning                                   | Invocation/return convention                                            |
| ----------------- | ----------------------------------------- | ----------------------------------------------------------------------- |
| `GraphEntry`      | Whole-program entry                       | Host/cursor entry; not implicitly callable                              |
| `Routine`         | Parameterized callable                    | `InlineTemplate`, `FrameRoutine`, or `NativeRoutine` descriptor         |
| `ClosureTemplate` | Code plus capture layout                  | Instantiated into a `CallableHandle`; not callable until captures exist |
| `Fragment`        | Dynamically invocable head                | Direct-head `RunCall`/`RunResume` protocol                              |
| `PredicateSet`    | One `(functor, arity)` logic export       | Clause package plus query stream; arity is part of identity             |
| `Generator`       | Resumable routine                         | Call returns a stream/suspension, not one value                         |
| `View`            | Array/view value with frontend descriptor | Value semantics; view dependencies relocate or refuse                   |
| `Data`            | Immutable value/constructor/table         | Read/export only; no call                                               |
| `Initializer`     | Module-instance entry                     | Called once by lifecycle with a special signature                       |
| `Native`          | Native implementation                     | Target/ABI/ownership descriptor; not an ordinary graph entry            |

`GraphEntry` exists for compatibility during migration and for executable programs, but it is not a
function. `targetLibrary` must stop using it for a callable. Internal exports may be referenced by
the module's own definitions but are not importable. Public exports are immutable once published.

### 6.5 Lifecycle and initialization

A module artifact and an instance have different states:

```text
artifact: Discovered → Verified → Linked → Published → Retired
instance: Allocated → Initializing → Ready → Draining → Unloaded
                                  └──────→ Failed
```

- **Verify** checks the manifest version, identity, target, opcode/extension support, descriptors,
  references, code closure, and resource bounds. No symbol is visible.
- **Link** resolves exact dependencies and binds module-local `DefinitionRef`s, dimension names, and
  imported symbols. Link does not execute code.
- **Publish** atomically installs an immutable module generation into a `ModuleSet`. Duplicate
  `(path, symbol)` entries, a path already bound to a different generation, and ambiguous aliases
  are refused unless the caller explicitly requested a generation replacement.
- **Instantiate** allocates per-instance state, including private module cells and resource roots.
  Multiple instances of one generation have independent mutable state.
- **Initialize** runs the optional initializer exactly once per instance after all dependencies are
  `Ready`. It is bounded, non-reentrant, and transactional with respect to module visibility. A
  failure moves the instance to `Failed`, releases its state, and leaves no half-visible exports.
- **Drain** rejects new activations, allows existing activations to finish, and closes subscriptions
  and streams under a declared policy. **Unload** is legal only at zero activations, streams,
  grants, pins, and finalizer obligations.

Default initialization is a no-op for VQL/VPL routines and Vprolog clause packages. VAgent's
genesis/`$create` sequence is an initializer implementation selected by VAgent's extension payload,
not a core requirement that every module mint an agent image. Stdlib bootstrap becomes installation
of ordinary module generations with explicit init ordering, not an untracked side effect.

An initializer export has a restricted `RoutineDescriptor`: no source parameters, one status result,
no captures, and `maySuspend = mayYield = false`. The runtime invokes it with an
`InitializationContext` that exposes only the new instance, its bound services, and its grants. It
may not return language values, accept caller arguments, or run before every dependency is `Ready`.
An initializer that needs VAgent's `$create` or stdlib genesis supplies those calls as its ordinary
implementation graph.

### 6.6 Packaging

A module package is a deterministic directory or archive, separate from the store directory's
existing file contract:

```text
module.bencode          canonical manifest and package index
store/                  an ordinary store (ops.nodes, store.tables[, ops.export])
signatures/             optional provenance/signature sidecars
debug/                  optional source maps and redaction policy
```

The store still contains no primedia. The manifest records required permascroll/publication
bindings; a package does not silently embed them. A future explicit content bundle may carry them,
but that is a publication feature, not a module-loader exception. Timestamps, local paths, and
directory order are excluded from the canonical bytes.

`module.bencode` and the in-store cell projection are generated from the same canonical descriptor.
The loader verifies that they agree. A disagreement is `MalformedPackage`, not a choice of whichever
copy is convenient.

### 6.7 Store promotion and cross-store loading

Promotion starts from declared module roots, not “every arena cell”:

1. resolve the module's definition table and export roots;
1. walk typed references, closure captures, frame descriptors, view dependencies, and frontend
   payload references;
1. carry dimension names and remap reference cells;
1. map the source home to the destination home using the existing shared home rule;
1. map explicitly imported symbols to the destination's exact dependency modules; and
1. refuse every other external reference by name before writing the destination.

The destination receives a complete module generation or nothing. Store metadata, editions, and
unrelated home content do not leak through reachability.

Cross-store references use a `StoreModuleLocator` containing store/publication identity and the
exact `ModuleId`. Loading verifies and pins the dependency before symbols are bound. A read-only
mounted module can remain in its verified store; a writable destination receives a promoted copy.
Live values remain arena-local. Only explicitly promoted/globalized/sealed values may cross.

`exportProgram`, `exportModuleToStore`, and VAgent lineage seeding become callers of this one
relocation/package primitive. They may choose roots and frontend payloads; they may not implement
separate reference-rewrite rules.

### 6.8 Mesh loading

A mesh artifact carries the exact module closure, not source text plus a hope that a worker has the
same modules. Before execution the receiver:

1. bounds artifact/descriptor sizes and verifies the closure's hashes;
1. checks ABI, target, opcode-set, required extension, and runtime-service versions;
1. validates opcodes, operand forms, control targets, references, frames/closures, and resource
   declarations; a sealed artifact that contains a live frame, closure state, resume token, or
   choice stack is refused as before;
1. installs dependencies in topological order into a private worker module set;
1. binds only explicitly granted services/capabilities; and
1. initializes instances, then runs at a scheduler/turn boundary.

Source-mesh routes may compile source in the worker, but they use the same module loader and service
installation rules. `Frontend::Vquery` is not permission to skip a VQL contract executor, and
`Frontend::Vpl` is not permission to skip view dependencies. Artifact `version:1` and existing job
wire fields are unchanged by the code move in OAF-6; any actual wire change gets its own version.

Portable values in a mesh message are scalars, explicit byte/text strings,
`GlobalSpan`/`PrimediaSpan` or equivalent published references, `ModuleId`/`SymbolRef`, and
frontend-defined sealed records. Raw `CellRef`s, ephemeral refs, live streams, and local handles are
invalid on the wire.

## 7. Public VM–frontend ABI

### 7.1 Boundary and source compatibility

The public surface is `apps/common/xanadu/vortex/module_abi.hpp`, with implementation in
`module_abi.cpp`, `module_descriptor.cpp`, `module_identity.cpp`, `module_loader.cpp`, and
`module_runtime.cpp`. It uses C++23, `std::expected`, `std::optional`, spans, and `std::stop_token`.
It is a **source ABI**: a frontend and runtime built from the same headers share layout and
behavior; there is no promise that a binary built against one revision loads into another. The ABI
version is for semantic negotiation, not a claim of binary stability.

Headers expose no `ArenaManifold`, `VortexVM`, `VortexCore`, `CellRef`, `DimRef`, `CompactOpNode`,
`Store`, or implementation vtable in a public signature. Frontends may still include internal Vortex
headers during migration; OAF-11 introduces the boundary and OAF-15 makes the frontends use it.
Internal opcode emitters remain an implementation detail of the frontend's compiler, not a license
to bypass module descriptors.

The API is exception-free at the boundary. Allocation failure becomes `OutOfMemory`; a caught C++
exception becomes `InternalFault` or `NativeFault`; no exception, `longjmp`, or signal is allowed to
cross a native boundary untranslated.

### 7.2 Runtime, contexts, and opaque handles

```cpp
namespace zigzag::vortex::abi {

template <class Tag>
class OpaqueHandle {
  std::uint64_t bits_; // runtime slot + generation; never a cell number
  constexpr explicit OpaqueHandle(std::uint64_t bits) noexcept : bits_(bits) {}
  friend class Runtime;
  friend class Context;

public:
  OpaqueHandle() = delete; // absence is std::optional<OpaqueHandle>
  friend bool operator==(const OpaqueHandle &, const OpaqueHandle &) = default;
};

using ModuleHandle     = OpaqueHandle<struct ModuleTag>;
using ModuleSetHandle  = OpaqueHandle<struct ModuleSetTag>;
using SymbolHandle     = OpaqueHandle<struct SymbolTag>;
using InstanceHandle   = OpaqueHandle<struct InstanceTag>;
using ActivationHandle = OpaqueHandle<struct ActivationTag>;
using CallableHandle   = OpaqueHandle<struct CallableTag>;
using StreamHandle     = OpaqueHandle<struct StreamTag>;
using ViewHandle       = OpaqueHandle<struct ViewTag>;
using GrantHandle      = OpaqueHandle<struct GrantTag>;
using BudgetHandle     = OpaqueHandle<struct BudgetTag>;
using TraceHandle      = OpaqueHandle<struct TraceTag>;

struct RuntimeOptions {
  Allocator *allocator; // null selects the runtime's checked system allocator
  const HostServiceRegistry *services;
  const ModuleLoader *loader;
  DeterminismPolicy determinism;
  GlobalLimits limits;
  bool allowNativeModules; // false by default
};

class Runtime {
public:
  static std::expected<std::unique_ptr<Runtime>, Fault>
  create(const RuntimeOptions &options) noexcept;

  std::expected<ModuleHandle, Fault>
  verifyAndLink(const PackageView &package, const LinkOptions &options) noexcept;
  std::expected<ModuleSetHandle, Fault>
  publish(std::span<const ModuleHandle> modules,
          const PublishOptions &options) noexcept; // atomic
  std::expected<SymbolHandle, Fault>
  resolve(ModuleSetHandle set, const ModuleId &module,
          std::string_view symbol) noexcept;
  std::expected<SymbolHandle, Fault>
  resolvePredicate(ModuleSetHandle set, const ModuleId &module,
                   std::string_view functor, std::uint32_t arity) noexcept;
  std::expected<InstanceHandle, Fault>
  instantiate(ModuleSetHandle set, const ModuleId &module,
              const InstanceOptions &options) noexcept;
  std::expected<void, Fault>
  initialize(InstanceHandle instance, const InitializeOptions &options) noexcept;
  std::expected<std::unique_ptr<Context>, Fault>
  createContext(const ContextOptions &options) noexcept;
  std::expected<ModuleInfo, Fault> inspect(ModuleHandle module) const noexcept;
  std::expected<void, Fault> drain(InstanceHandle instance) noexcept;
  std::expected<void, Fault> unload(InstanceHandle instance) noexcept;

  Runtime(const Runtime &) = delete;
  Runtime &operator=(const Runtime &) = delete;
};

struct DefinitionBinding {
  DefinitionRef definition;
  CellHandle entry; // arena-local; never serialized as identity
};

class ModuleBuilder {
public:
  static std::expected<ModuleBuilder, Fault>
  create(const ModuleManifest &manifest) noexcept;
  std::expected<void, Fault> bind(const DefinitionBinding &binding) noexcept;
  std::expected<ModuleHandle, Fault>
  finish(Runtime &runtime, Context &context,
         const LinkOptions &options) noexcept;

  ModuleBuilder(ModuleBuilder &&) noexcept;
  ModuleBuilder &operator=(ModuleBuilder &&) noexcept;
  ModuleBuilder(const ModuleBuilder &) = delete;

private:
  struct Building;
  std::shared_ptr<Building> building_;
};

class Context {
public:
  std::expected<std::unique_ptr<CallScope>, Fault>
  beginScope(const ScopeOptions &options) noexcept;
  Invocation invoke(CallScope &scope, const CallRequest &request) noexcept;
  std::expected<CallableHandle, Fault>
  bindCallable(CallScope &scope, SymbolHandle symbol,
               InstanceHandle instance) noexcept;
  StreamPull pull(CallScope &scope, StreamHandle stream,
                  const PullOptions &options) noexcept;
  std::expected<void, Fault> close(CallScope &scope, StreamHandle stream,
                                   CloseMode mode) noexcept;
  std::expected<OwnedValue, Fault>
  copyValue(const Value &value, const CopyOptions &options) noexcept;
  std::expected<Freshness, Fault>
  freshness(CellHandle cell) const noexcept;
  std::expected<void, Fault>
  retain(CellHandle cell, const RetainOptions &options) noexcept;
  std::expected<void, Fault> release(CellHandle cell) noexcept;
  std::expected<ModuleSetHandle, Fault> moduleSet() const noexcept;

  Context(const Context &) = delete;
  Context &operator=(const Context &) = delete;
};

} // namespace zigzag::vortex::abi
```

A `Runtime` owns handle tables and immutable verified artifacts. A `Context` owns one share-nothing
arena/core/VM/stdlib bundle and is thread-confined by default. Handles name runtime-registry
entries, not addresses; an operation validates the tag, runtime, context where applicable,
generation, and epoch. A handle from another runtime is `WrongRuntime`; a reused slot is
`StaleHandle`; a fabricated value is `InvalidHandle`.

`ModuleSetHandle` is an immutable snapshot. `instantiate` binds an instance to the exact generation
in that snapshot. A later `publish` cannot rewrite it.

### 7.3 Values, references, absence, and scalars

The ABI value variant is intentionally smaller than any frontend type system:

```cpp
enum class ValueKind : std::uint8_t {
  Absent, Int64, Double, Bool, Text, Bytes,
  Cell, CellReference, Stream, Callable, View
};

struct Absent {};

// Non-owning views. Their storage must outlive the call that receives them.
struct TextRef { std::string_view utf8; };
struct BytesRef { std::span<const std::byte> bytes; };

// A direct cell and a reference to a cell are different values.
struct CellReference { CellHandle target; };

using Value = std::variant<Absent, std::int64_t, double, bool, TextRef, BytesRef,
                           CellHandle, CellReference, StreamHandle,
                           CallableHandle, ViewHandle>;

class OwnedValue {
public:
  OwnedValue(OwnedValue &&) noexcept;
  OwnedValue &operator=(OwnedValue &&) noexcept;
  ~OwnedValue();
  const Value &view() const noexcept;
  std::expected<Value, Fault> copyFor(Context &target) const noexcept;

private:
  struct Storage;
  std::unique_ptr<Storage> storage_;
};
```

Rules:

- `Absent` means no value. `false`, zero, empty text, an empty stream, and a reference with no
  target are not `Absent`. `CellReference` with no target is represented by `Absent`, not a null
  handle.
- `CellHandle` names a cell's own value; `CellReference` preserves the reference role that the VM's
  current reference cells and host-facing `CellValue` carry. A frontend may read either through
  `Context`, but it may not turn a number into a `CellHandle`.
- Int64 is exact 64-bit signed data. Double is IEEE-754 binary64. Bool is only `true`/`false`. Text
  is valid UTF-8; arbitrary bytes use `BytesRef`.
- Scalar cells read as their typed scalar kind when they have canonical bits. Typed bits, not
  display text, determine equality. `canonicalText(value)` is an explicit service/primitive, not an
  implicit coercion. Signaling NaN is refused at the ABI; other NaN payloads retain the operation's
  defined IEEE behavior.
- A `StreamHandle`, `CallableHandle`, or `ViewHandle` is a value, not a scalar and not an Int64. It
  may not be serialized as one.
- `OwnedValue` deep-copies text/bytes into allocator-owned storage and owns its handles. Moving it
  transfers ownership. Destroying it releases handles exactly once. A caller that needs persistence
  promotes/copies the value; it does not let a scope-owned view escape.

The conversion to and from the existing internal `CellValue` occurs at one boundary. That boundary
accepts its `Absent` and `CellReference` alternatives, rejects runtime-object markers unless a
frontend service explicitly handles them, and never maps a `CellRef` to Int64. VQL's `Any`, VPL
values, VAgent values, and Vlog terms all lower through this same conversion.

### 7.4 Ownership, arenas, epochs, and freshness

Every `CallScope` pins:

- the context's arena epoch and a mark/savepoint;
- every module generation and instance named by the call;
- the roots needed by arguments, captures, streams, and result values; and
- a budget account and cancellation registration.

The scope releases pins and temporary marks on exit. Values retained beyond the scope must be
`OwnedValue`s or explicit roots created by `retain`/promotion. `retain` returns a typed refusal when
the cell is scratch, foreign without a source binding, or not owned by this context.

A `CellHandle` is valid only while its `(runtime, context, arenaEpoch, cellGeneration)` is valid.
The epoch advances on arena compaction that can move storage, mark rollback that can invalidate
cells, store remount/detach, and any operation that invalidates outstanding references. Module
unload does not alter a cell epoch by itself, but handles into unloaded module state become stale.

Borrowed cells cannot be retained in an exported closure, generator, cache, or host object. A
frontend that needs them must copy/promote them or declare a `CaptureMode` with an explicit owner.
Native borrows use the stricter lease protocol in §10.4; a raw pointer is never a value.

`freshness` is advisory for diagnostics. Every operation still checks freshness and returns
`StaleHandle`/`StaleEpoch` on use. A fresh result is not inferred from a base-cell integer epoch;
the current arena-owned witness rule remains the single implementation.

### 7.5 Allocator

```cpp
class Allocator {
public:
  virtual ~Allocator() = default;
  virtual void *allocate(std::size_t bytes, std::size_t alignment) noexcept = 0;
  virtual void deallocate(void *p, std::size_t bytes,
                          std::size_t alignment) noexcept = 0;
};

struct GlobalLimits {
  std::uint64_t maxRuntimeBytes;
  std::uint64_t maxAllocationBytes;
  std::uint32_t maxHandles;
  std::uint32_t maxModuleDescriptors;
  std::uint32_t maxCallDepth;
  std::uint32_t maxStreamItemsPerPull; // must be >= 1; no unbounded pull
};
```

All ABI-owned buffers, manifest copies, handles, source maps, trace buffers, and `OwnedValue`
storage use the runtime allocator. Arena cells use the arena's own allocation path but charge the
same memory account. A frontend's private compiler AST may use its own allocator, but a value that
enters the ABI is copied/charged before it can outlive the call.

Deallocation is idempotent only for the runtime's own `OwnedValue`/handle owners; an arbitrary
pointer cannot be freed. Double release of a resource handle is a typed fault, not a crash. Memory
charged to a budget remains charged until its owner releases it; peak and live bytes are both
reported.

### 7.6 Calls, returns, and tail calls

```cpp
enum class CallMode : std::uint8_t { Normal, Tail }; // Tail requires kTailCall
enum class CallConvention : std::uint8_t {
  InlineTemplate, // compiler-instantiated; no runtime call frame
  FrameRoutine,   // InvokeFrame/ReturnFrame
  Fragment,       // direct-head RunCall/RunResume
  NativeRoutine,  // separate native service/process boundary
  HostCallback    // broker-mediated host service only
};

struct NamedArg {
  std::string_view formal; // resolved/checked by the runtime descriptor
  Value value;
};

struct CallRequest {
  CallableHandle callee;
  std::span<const Value> positional;
  std::span<const NamedArg> named;
  std::span<const GrantHandle> grants;
  CallMode mode{CallMode::Normal};
  BudgetLimit budget;
  std::stop_token cancellation;
  std::optional<Deadline> deadline; // monotonic, non-replayable unless virtual
  DeterminismContext determinism;
};

struct Returned { std::vector<OwnedValue> values; };
struct Yielded { StreamHandle stream; }; // suspension, not completion
struct Cancelled { CancelReason reason; };
struct Failed { Fault fault; };
using CallOutcome = std::variant<Returned, Yielded, Cancelled, Failed>;

struct Invocation {
  CallOutcome outcome;
  Usage usage;
};
```

`Context::invoke` performs, in order:

1. validate callee, module generation, instance state, epoch, arguments, grants, and budget;
1. resolve positional and named actuals against the descriptor and check presence, arity, variadic
   groups, and result/capture shape;
1. evaluate the callee's declared default only in callee scope, where that policy belongs;
1. enter the call convention's isolation boundary;
1. run until return, yield, cancellation, or typed failure; and
1. publish results atomically into the caller's scope and release temporary callee roots.

Explicit argument evaluation belongs to the caller before `invoke`. Defaults belong to the callee.
The runtime does not decide whether a named definition accepts named actuals; the descriptor does,
and the frontend populates it. VQL's rule that named actuals are checked before body effects is a
conformance requirement for VQL descriptors.

`Tail` is a reserved mode in ABI 1.0. A runtime that does not advertise `kTailCall` refuses it with
`UnsupportedCallMode` before effects. It may not silently run a tail call as an ordinary call while
claiming constant-space semantics. VLACE or another frontend that requires proper tail recursion
must either implement a trampoline in its lowering or wait for the capability. VQL's current
recursion remains depth-budgeted; VQL does not set `Tail`.

### 7.7 Streams, generators, and logic solutions

```cpp
struct PullOptions {
  BudgetLimit budget;
  std::stop_token cancellation;
  std::uint32_t maxItems{1}; // bounded; 0 is invalid
};

struct Item { OwnedValue value; };
struct End {};
struct Pending {}; // only for declared nonblocking streams
using StreamOutcome = std::variant<Item, End, Pending, Cancelled, Failed>;

struct StreamPull {
  StreamOutcome outcome;
  Usage usage;
};

enum class CloseMode : std::uint8_t { Abandon, Commit };
```

A stream is a VM-owned, activation-bound cursor. It has exactly one consumer unless its descriptor
explicitly declares a shareable cursor. `pull` resumes at a safepoint and returns one item, end,
pending, cancellation, or failure. `close(Abandon)` releases choice/mark/trail state; `Commit` is
legal only for logic streams whose descriptor exposes cut/commit and has an active choice owner.

Streams are not lazy lists in disguise:

- ending, exhausting, failing, cancelling, and yielding are distinct;
- no solution is `End` for a logic stream, not an empty successful value;
- an unbounded generator may be pulled lazily, but every pull is budgeted;
- a subscriber or incremental computation is a separate `SubscriptionHandle` extension, not a stream
  that keeps a borrowed arena alive forever; and
- an active stream cannot be exported, serialized, mesh-transferred, or hot-migrated. The exporter
  returns `NonPortableLiveState`.

Backtracking must not resurrect a consumed native resource. A logic stream that owns only arena
state may backtrack under its VM's choice rules; a resource-owning stream needs a frontend/native
protocol that explicitly supports transactional undo.

### 7.8 Typed faults and cancellation

```cpp
enum class FaultCode : std::uint16_t {
  InvalidHandle, WrongRuntime, WrongContext, StaleHandle, StaleEpoch,
  WrongValueKind, ArityMismatch, PresenceMismatch, SignatureMismatch,
  MissingModule, MissingSymbol, DependencyCycle, VersionMismatch,
  ModuleIdentityMismatch, MalformedManifest, MalformedPackage,
  MalformedDescriptor, UnresolvedReference, NonPortableValue,
  NonPortableLiveState, UnsupportedTarget, UnsupportedExtension,
  UnsupportedCallMode, MissingService, ServiceVersionMismatch,
  CapabilityDenied, GrantExpired, GrantScopeExceeded,
  BudgetExhausted, OutOfMemory, AllocationLimit, DepthLimit,
  CancelledByCaller, CancelledByDeadline, CancelledByUnload,
  ContractViolation, ValidationFailed, TypePayloadMismatch,
  MissingValidator, SandboxViolation, ReentrancyDenied,
  InvalidState, InitializationFailed, MigrationFailed,
  MigrationUnsupported, AtomicPublishConflict, NativeFault,
  EffectOutcomeUnknown,
  TraceGap, ReplayDivergence, InternalFault
};

enum class EffectOutcome : std::uint8_t {
  NotStarted, StagedRolledBack, Committed, Unknown
};

struct SourceSpan {
  std::string sourceName;
  std::uint32_t line;
  std::uint32_t column;
  std::uint32_t length;
};

struct Fault {
  FaultCode code;
  std::optional<ModuleId> module;
  std::optional<std::string> symbol;
  std::optional<SourceSpan> source;
  std::string message; // display only; never classify by this
  std::shared_ptr<const Fault> cause;
  EffectOutcome effectOutcome{EffectOutcome::NotStarted};
  bool retryable{false};
};
```

`BudgetExhausted` and `ContractViolation` carry a detail record naming the budget dimension or
contract violation kind. Existing `ExecutionResult::fault`, `ContractViolationKind`, `causedBy`, and
`failingClause` map into this structure at the boundary. Frontends add their own source locations
and diagnostics; they do not sniff `errorMessage`.

Cancellation is cooperative at VM safepoints and host-service checkpoints. It is idempotent and
propagates to child calls and streams. A blocking native service must expose a cancellation hook or
declare itself uncancellable; the runtime reports which happened. Cancellation before effect
admission rolls back staged work. Cancellation after an external effect is admitted does not claim
rollback: `effectOutcome` is `Committed` or `Unknown`. No retry is automatic.

### 7.9 Work, memory, and other budgets

```cpp
struct BudgetLimit {
  std::optional<std::uint64_t> work;
  std::optional<std::uint64_t> liveBytes;
  std::optional<std::uint64_t> peakBytes;
  std::optional<std::uint64_t> allocations;
  std::optional<std::uint32_t> activationDepth;
  std::optional<std::uint32_t> hostCalls;
  std::optional<std::uint64_t> streamItems;
  std::optional<std::uint32_t> effects;
  std::optional<std::chrono::steady_clock::duration> wallTime;
};

struct Usage {
  std::uint64_t work{0};
  std::uint64_t liveBytes{0};
  std::uint64_t peakBytes{0};
  std::uint64_t allocations{0};
  std::uint32_t maxActivationDepth{0};
  std::uint32_t hostCalls{0};
  std::uint64_t streamItems{0};
  std::uint32_t effects{0};
};
```

A `BudgetHandle` names one account shared by a call tree. Child calls receive subaccounts, and the
effective limit is the minimum of the parent remainder, manifest limit, host grant, and caller
request. Work already spent stays spent. Arena `fuel`, VM cycles, descriptor walking, clone/text
reads, closure creation, validation, serialization, and host marshalling all charge the same account
through one `BudgetLedger`; a frontend does not add a private fuel counter.

`wallTime` is forbidden in replay-grade mode unless the service supplies a recorded virtual
deadline. Worker count is not a budget scalar; it is part of the execution policy pinned by
determinism.

### 7.10 Determinism and replay

```cpp
enum class DeterminismMode : std::uint8_t {
  ReplayGrade, BestEffort, Nondeterministic
};

struct DeterminismDeclaration {
  DeterminismMode requested;
  bool needsInjectedTime;
  bool needsInjectedRandom;
  bool schedulerSensitive;
  std::vector<EffectKind> replaySubstitutedEffects;
  std::vector<std::string> semanticDigestServices;
};

struct RuntimeFingerprint {
  std::array<std::byte, 32> value;
  // commits to ABI, module closure, target, service versions, settings,
  // scheduler policy, worker count, and initial-state identity
};

struct DeterminismContext {
  DeterminismMode mode;
  std::optional<RuntimeFingerprint> expected;
  std::optional<TraceHandle> replayTrace;
};
```

Replay-grade execution requires an explicit trace or a fully specified deterministic input set. The
trace boundary includes module closure, initial state, injected time/randomness, scheduler and
worker choices, external requests/results, host deliveries, timer wake choices, failures, and
reclamation events that can affect observation. A trace gap, incompatible fingerprint, or first
semantic divergence is a typed fault. Replay uses fake/disabled effect bindings and never repeats an
external effect.

The frontend supplies the semantic state digest and source-level step boundaries. Core does not
claim that all languages have the same state equality. Trace retention and secret redaction are host
policy; trace data is not written into a visited document's hypertime by default.

### 7.11 Threading and worker contexts

- A `Context` is thread-confined. Its arena, cursor maps, choice/mark stacks, guards, and VM tables
  are not protected by locks.
- A `Runtime` may own many contexts over one shared read-only base, matching `WorkerContext`. A
  context never mutates the base; first write shadows privately.
- Immutable verified module artifacts may be shared. Mutable instances are per-context unless a
  future synchronized-instance extension explicitly says otherwise.
- Handles do not cross contexts. A value crossing uses `copyFor`/promotion and explicit source pins
  until the receiver acquires its own roots. A `CallableHandle` from context A is `WrongRuntime` or
  `WrongContext` in B, never a shared mutable closure.
- Parallel scheduling must derive merge order from stable content/identity keys. Worker count and
  scheduling decisions are included in the replay fingerprint/trace.
- Host callbacks run on the thread that invoked the service or on a host-posted turn. They do not
  enter a VM from an arbitrary thread while that VM is running.
- Moving a context to another thread is a future operation requiring a quiescent context and an
  explicit transfer. There is no implicit “movable VM” claim.

### 7.12 Serialization and compatibility

ABI values are serialized through their canonical form, never by dumping C++ structs:

- module manifests and lock records use canonical bencode with sorted keys, no duplicate keys,
  bounded depth, and explicit versions;
- code and descriptors use the existing store/ops formats and typed reference cells;
- `OpsSegmentHeader` continues to carry `opsSegmentFormatVersion` (8 at this head);
- mesh instruction artifacts keep `version:1` unless their wire shape changes;
- VAgent keeps its own lineage-shape version (4 at this head, 5 in OAF-5);
- module manifest format 1 is independent of all of the above.

A runtime accepts a module when its ABI major matches, its minor is at least the module's minimum,
and every required target feature/extension/service is present. Optional unknown extensions may be
ignored only if the manifest marks them optional; unknown required extensions are
`UnsupportedExtension`. A new format gets a new version and the old reader is deleted. There is no
shim for an incorrect old shape.

### 7.13 Host services and reentrancy

```cpp
using ServiceId = std::string; // namespaced, e.g. "vql.contract-executor"
using OperationId = std::string;

struct HostCallContext {
  Runtime *runtime; // no VM/core/arena pointer
  std::optional<InstanceHandle> caller;
  std::span<const GrantHandle> grants;
  BudgetHandle budget;
  std::stop_token cancellation;
  DeterminismContext determinism;

  // Runs on an independent context owned by the host. Never re-enters the
  // currently executing context.
  std::expected<Invocation, Fault>
  invokeIndependent(const CallRequest &request) noexcept;
  std::expected<void, Fault> postTurn(TurnCallback callback) noexcept;
};

class HostService {
public:
  virtual ~HostService() = default;
  virtual ServiceDescriptor descriptor() const noexcept = 0;
  virtual ServiceResult invoke(HostCallContext &context,
                               std::string_view operation,
                               std::span<const Value> args) noexcept = 0;
};
```

Core service ids in ABI 1.0 are `vortex.clock`, `vortex.random`, `vortex.store`, `vortex.trace`,
`vortex.log`, and `vortex.effect-handler`. `vql.contract-executor` is a frontend service required by
VQL contract modules. A manifest names service id and minimum version; instantiation binds exact
service handles into the instance. An opcode that needs a service reads it from the VM's installed
service table; it does not search a global registry.

Reentrancy rules:

- Recursive VM calls are supported where the descriptor uses frames; they are not host reentrancy.
- A host callback may call an independent module instance/context through `invokeIndependent` at a
  host-safe boundary, with the same or narrower grants and a child budget.
- Re-entering the currently executing context returns `ReentrancyDenied`. This includes a native
  routine calling back into the VM, a contract executor calling `VortexStdLib::call`, and a debugger
  callback trying to evaluate.
- A callback may post work for a later scheduler/turn boundary. A callback never mutates the
  interrupted arena, cursor, guard stack, choice stack, or module registry.

### 7.14 Introspection and debug metadata

The ABI exposes value snapshots, not object layout:

```cpp
struct ModuleInfo {
  ModuleId id;
  ModulePath path;
  std::string version;
  AbiVersion abi;
  TargetRequirements target;
  std::vector<DependencyInfo> dependencies;
  std::vector<ExportInfo> exports;
  std::vector<ServiceRequirement> services;
  std::vector<CapabilityRequest> capabilities;
  DeterminismDeclaration determinism;
};

struct ActivationInfo {
  ActivationHandle activation;
  ModuleId module;
  std::optional<std::string> symbol;
  std::uint32_t depth;
  Usage usage;
  ActivationState state;
  // no CellRef, frame address, cursor pointer, or raw capture data
};

enum class DebugEventKind : std::uint16_t {
  ModuleVerified, ModulePublished, InstanceInitialized,
  CallStarted, CallReturned, CallYielded, CallFailed, CallCancelled,
  EffectRequested, EffectCommitted, EffectUnknown,
  BudgetCharged, StreamOpened, StreamClosed,
  InstanceDraining, InstanceUnloaded, TraceGap
};
```

`DebugSink` receives stable event records and optional source spans. Source maps are versioned
sidecars keyed by `(ModuleId, definition, instruction offset)`. Debugger callbacks are read-only and
cannot invoke or mutate. Instrumentation must not alter program values, scheduling, budgets, or
module identity; the cost of emitting events is charged and visible.

Redaction is structural: a sink chooses which modules/fields it may receive, and the runtime omits
or hashes the rest before calling it. A diagnostic may name a missing module/symbol/reference; it
may not dump unrelated cell text, credentials, or key material.

### 7.15 Hot reload and unload policy

Hot replacement is a generation operation:

1. verify/link/instantiate the new generation fully in the background;
1. optionally invoke a frontend-defined `Migration` entry at a turn boundary with old state values,
   the new generation, explicit grants, and a budget;
1. validate the returned state with a frontend validator;
1. atomically switch the `ModuleSetHandle` used by new activations; and
1. drain the old generation and unload it only when its activations, streams, subscribers, native
   calls, caches, and grants reach zero.

Old closures, streams, actors, and subscriptions keep their old generation. New calls use the new
generation only after the explicit switch. Migration failure leaves the old generation running and
releases any new-instance state. There is no automatic structural state patch, no rewriting of
opcode kinds, and no assumption that closure/generator/proof state is migratable. A frontend that
cannot migrate a form must refuse `MigrationUnsupported` while retaining old activations.

Cache entries are roots with generation-aware keys: module generation, dependency generations,
service versions, and the frontend's semantic key. Code replacement invalidates entries that did not
declare compatibility. Subscriber callbacks observe one completed generation/invalidation boundary,
never a half-applied switch.

## 8. Frontend obligations and VM guarantees

### 8.1 A frontend must

1. Parse its own syntax and resolve its own name-precedence rules to exact `(ModuleId, symbol)`
   bindings before publishing a manifest.
1. Emit canonical reference cells/slots for references, explicit absence values for absence, and
   typed scalars. It must not put cell numbers in Int64 operands.
1. Declare every export's kind, signature, entry, captures, result protocol, service/capability
   needs, and frontend payload version. A frontend must not hide a runtime dependency in source
   text.
1. Use one of the declared call conventions. `InlineTemplate` is only for descriptors that pass the
   non-suspending, capture-free, static-control-flow checks. A frame-using or closure-using routine
   declares `FrameRoutine`; a fragment uses `Fragment`.
1. Install required executors/validators/services on every local, worker, parallel, and mesh context
   before execution. A missing service is a typed refusal.
1. Preserve caller/callee scope, argument presence, default timing, capture timing, and result
   identity according to its own language rules. The ABI supplies mechanisms; it does not infer
   them.
1. Charge frontend work to the shared budget ledger, observe cancellation, and close streams,
   subscriptions, and temporary roots on every exit path.
1. Keep its language-specific type/effect/purity systems in namespaced payloads. A `pure`, `IO`, or
   `closed` flag is advisory until the corresponding runtime grant/check succeeds.
1. Refuse to export a live activation, choice stack, resume token, unclosed stream, borrowed native
   pointer, or local handle. It must use an explicit portable representation or fail.
1. Provide source maps, blame, and semantic state digests where it claims diagnostics/replay. It
   must not classify core faults by message text.
1. Treat validation failures as build failures. A frontend must not publish a descriptor its own
   emitter would not accept.
1. Keep generated and handwritten definitions on the same descriptor/relocation path.

### 8.2 The VM guarantees

1. A published `ModuleId` resolves to one immutable, verified artifact and one deterministic export
   table. Equal canonical bytes produce equal ids; different code/dependency bytes do not alias.
1. Duplicate symbols, ambiguous aliases, missing imports, cycles, version/ABI/target mismatch, and
   unresolved references fail before symbol visibility or caller mutation.
1. Handles are opaque, generation-checked, and context/epoch-bound. No ABI operation exposes a raw
   `CellRef`, VM pointer, arena address, or native pointer.
1. Argument shape, presence, arity, and grant checks happen before callee effects. Defaults and
   bodies run only in their declared scope.
1. Calls, streams, closures, and dynamic fragments have explicit ownership and cleanup. Failure,
   cancellation, and scope exit cannot leak a root or double-release a resource.
1. Activations bind a module generation and retain old code/dependencies until they finish.
1. Every fault has a stable code and blame origin; absence, end, failure, yield, and cancellation
   are distinguishable without parsing text.
1. A child cannot exceed its parent's effective budget or grants. Usage is reported on success and
   failure.
1. Host services are explicitly bound, and no service can re-enter the active context.
1. Serialization preserves reference roles and dimension names, and refuses local/live state.
   Relocation uses one implementation for store, module, lineage, and mesh paths.
1. Introspection is read-only, source-map based, and redaction-aware. Enabling it does not change
   semantic results.
1. Any unsupported or malformed form is refused by name. The VM never guesses a fallback.

## 9. Callable function and closure ABI

### 9.1 Routine descriptors

The callable descriptor is the common lowering target for VQL `def`/lambda, VLACE functions, VAgent
methods/fragments, Vicon procedures, VPL exported routines, and host routines. It records
mechanisms, not a language's type theory.

```cpp
using ValueClassMask = std::uint32_t; // bits from the canonical ValueKind table

enum class Presence : std::uint8_t { Required, Optional, Variadic };
enum class ResultArity : std::uint8_t { ExactlyOne, ZeroOrOne, ZeroOrMore };
enum class CaptureMode : std::uint8_t {
  SnapshotMembersLiveCells, // VQL lambda membership snapshot; cell content stays live
  DeepSnapshot,             // immutable copied value/recipe
  Move,                     // ownership transfers into the closure
  ScopedBorrow              // legal only for the creating activation
};

struct ContractRef {
  std::string namespaceId; // "vql.type-expr", "vagent.type", ...
  std::uint32_t version;
  std::vector<std::byte> payload;
  std::optional<ServiceId> validator;
};

struct FormalParameter {
  std::optional<std::string> name;
  ValueClassMask accepted;
  Presence presence;
  std::optional<DefinitionRef> defaultEntry; // callee-scope default
  std::optional<ContractRef> argumentContract;
  bool groups{false}; // private ordered Groups protocol
};

struct ResultPort {
  ValueClassMask produced;
  ResultArity arity;
  std::optional<ContractRef> resultPromise;
};

struct CaptureSlot {
  std::string name; // frontend binding name, not a runtime global
  ValueClassMask accepted;
  CaptureMode mode;
};

struct RoutineDescriptor {
  CallConvention convention;
  DefinitionRef entry;
  std::vector<FormalParameter> parameters;
  std::vector<ResultPort> results;
  std::vector<CaptureSlot> captures;
  std::optional<std::size_t> minFormalCount; // currying/partial application
  std::optional<std::size_t> maxFormalCount;
  std::optional<std::size_t> variadicFormalIndex;
  bool maySuspend;
  bool mayYield;
  bool mayMutate;
  bool deterministic;
  bool reentrant; // independent-context calls only, not same-context host re-entry
  EffectRequirements effects;
  ResourceRequirements resources;
  std::vector<ExtensionBlock> extensions;
};
```

`accepted` uses the one canonical `ValueKind` table used by `Value`; it is not a second type system.
A contract may narrow it, and a missing contract validator refuses only the forms that require that
validator. Structural checks (arity, presence, reference kind) always run in core.

VQL lowers its parameter/default/presence metadata into `FormalParameter`, its return promise into
`ResultPort::resultPromise`, and its hidden capture streams into `captures`. VQL decides that a
named `def` accepts positional actuals only and that a closure may accept named actuals. VAgent
lowers its full parameter metadata and uses `Fragment` for dynamic `run`; its owner argument stays
in VAgent's callee prologue and is not a VM special case.

### 9.2 Inline templates

An `InlineTemplate` descriptor contains a private graph, formal slot bindings, result slot bindings,
and a list of control-target placeholders. The compiler clones the graph at the call site, remaps
control targets, binds actuals to fresh private slots, and emits the graph inline. It is legal only
when validation proves:

- no `InvokeFrame`, `ReturnFrame`, `Call`, closure creation/application, `RunCall`, `RunResume`,
  guard, mutation group, choice/resume/suspend, or host-service opcode;
- no free references other than the declared parameters, core constants, and declared dependencies;
- static, bounded control flow with every target inside the template;
- declared result slots and a single publication point; and
- no dependence on caller slots that the compiler has not explicitly bound.

Because each call site has private slots, inlining is safe without frame isolation. It can preserve
sealed-mesh execution: the sealed artifact contains the instantiated primitive graph, not a live
frame. It is not a general substitute for a callable runtime routine, and recursive or suspending
routines may not use it.

### 9.3 Closure creation and calls

```cpp
std::expected<CallableHandle, Fault>
Context::createCallable(CallScope &scope, SymbolHandle closureTemplate,
                        std::span<const Value> captures) noexcept;
```

`createCallable` validates capture count/kinds/modes, takes the frontend-declared membership
snapshot or deep copy, and roots the result. A `CallableHandle` may be returned, stored in a value,
or passed to another module. It may not be serialized unless its descriptor explicitly provides a
portable recipe and all captures are portable. VQL's escaping closure keeps its creator activation
state alive through existing frame/capture mechanisms; the ABI does not replace that with a borrowed
stack pointer.

A call through `CallableHandle` uses the same descriptor checks as a direct symbol call. Partial
application/currying is legal only when `minFormalCount`/`maxFormalCount` and the frontend's capture
mapping say so. A cyclic closure descriptor is refused: no feature depends on self-referential
closures, and a raw cycle would make ownership and identity ambiguous.

### 9.4 Logic exports

Logic exports use a structured key rather than overloading a string symbol. `PredicateKey` and
`ExportKey` are defined in §6.2:

```cpp
struct LogicPackageDescriptor {
  PredicateKey predicate;
  ClauseOrder order;       // SourceOrder is required for current Prolog/Vlog
  UpdateView updateView;   // Snapshot, LogicalUpdate, or Transactional
  bool solutionOrderObservable;
  bool mutableDatabase;
  std::optional<ServiceId> solver;
};
```

`append/2` and `append/3` are different exports of one package.
`resolvePredicate(module, functor, arity)` is the runtime entry point; `resolve(module, "append/2")`
is only a display/catalog spelling. Clause order, logical update view, and snapshot semantics are
explicit. A query returns a logic stream with a cut/commit operation where the frontend permits it.
Vprolog's functor-only map is a bug to remove, not an ABI convention.

### 9.5 View and compile-time descriptors

A VPL `View` export's extension payload names origin/axes/reversed/bounds/enclosure/dependencies as
portable references. The ABI does not flatten it to bytes. The caller and callee agree on the
frontend payload version; a runtime without the VPL validator refuses it by name. A returned view
may not reference released scratch or an unpinned imported store.

A compile-time export is a `Routine` with `usage = CompileTime` in its frontend payload, a declared
compile-time entry, and a closed compiler-service/dependency environment. It cannot be invoked as a
runtime symbol. Its generated artifact is verified/linked like any other module, and its captures
never appear as raw compile-arena cells. ABI 1.0 reserves the `usage` distinction but does not
implement cross-language macro execution.

## 10. Capability and security model

### 10.1 Requests, grants, and authority

A manifest declares what it needs; the host decides what it gets:

```cpp
using CapabilityId = std::string; // "store.read", "store.write", ...
using ScopeId = std::string;

struct GrantRecord {
  GrantHandle handle;
  std::string issuer;
  ModuleId subject;                 // exact code identity
  std::optional<InstanceHandle> instance;
  CapabilityId capability;
  ScopeId scope;
  BudgetLimit budget;
  std::optional<std::uint64_t> expiresAtEpoch;
  bool delegable;
};
```

Core capability ids are `store.read`, `store.write`, `primedia.read`, `primedia.write`,
`module.install`, `module.upgrade`, `actor.spawn`, `network.connect`, `network.listen`,
`host.service`, `native.load`, `debug.observe`, and `trace.write`. Scopes are structured records
(store/publication/span, endpoint, service/operation, target), not substring prefixes. The
manifest's `ScopeTemplate` is a request pattern; the issued grant is exact.

Checks happen at install, instantiate, call, and effect admission. A grant for module hash A does
not authorize module hash B. Delegation may only narrow subject, operation, scope, budget, expiry,
and delegability. Revocation takes effect at the next safepoint; already committed effects are not
undone. A frontend's purity/closedness flags can make a request smaller, but cannot bypass a check.

External effects use `vortex.effect-handler` and an effect transaction owned by the activation. The
handler validates the grant, stages the request, and reports `NotStarted`, `StagedRolledBack`,
`Committed`, or `Unknown`. The runtime never converts a lost completion into exactly-once success.

### 10.2 Sandbox profiles

An untrusted Vortex module is admitted only under a `SandboxProfile`:

```cpp
struct SandboxProfile {
  std::string name;
  std::uint32_t maxOpcodes;
  std::uint32_t maxDescriptorRecords;
  std::uint32_t maxReferences;
  std::uint32_t maxInitializerWork;
  bool allowForeignReferences;
  bool allowHostServices;
  bool allowNative;
  std::vector<OpcodeKind> allowedOpcodes; // derived from opcode_table facts
  std::vector<ServiceId> allowedServices;
  GlobalLimits limits;
};
```

`allowedOpcodes` is an allowlist selected from the canonical opcode table, not a copy of operand
acceptance or VM semantics. VAgent's validatable/impure sets remain VAgent policy built over the
same core facts; they do not become the generic sandbox table.

Validation runs before publication and checks every instruction, reference operand, dimension, frame
and closure descriptor, control target, initializer graph, and declared resource bound. A failure
leaves the host registry unchanged. Per-instance quotas cover later execution; exceeding one stops
and reaps that instance without touching another tenant's arena. Diagnostics reveal the rejected
module/reference class, not unrelated host memory or secrets.

### 10.3 Effect and type metadata are not authority

VQL `pure`, VLACE `IO`, VAgent `effect`/purity, and a gradual type contract are frontend payloads.
They may support static rejection and smaller requests. They do not prove that untrusted code is
read-only, grant clock/store/network access, or select a validator. A required validator is a
service. If it is absent, the module refuses `MissingValidator`; if its payload is malformed, it
refuses `TypePayloadMismatch`. If the validator fails a cast/contract, blame identifies the module
and symbol responsible, not an empty stream.

### 10.4 Native extensions and resource ownership

Native modules are trusted-only in ABI 1.0 and disabled by default. `allowNativeModules` is a host
decision, and no manifest can set it. A `NativeDescriptor` must carry:

- target triple, OS/architecture, native ABI version, library digest, and entry signature;
- per-buffer ownership (`Borrowed`, `Transferred`, `Retained`) and exact lengths;
- thread affinity and reentrancy class (`Forbidden`, `IndependentContext`, or `SameThreadBroker`);
- cancellation behavior, resource/finalizer service, and unload policy; and
- required host services and capabilities.

A native call gets a lease that pins source spans and prevents arena compaction/unload until return.
It may not retain a borrowed pointer. Calls, callbacks, and retained resources are counted before
unload. A native crash is `NativeFault`, not an ordinary language failure.

Untrusted native code requires a separate OS/process sandbox with marshalled messages and a distinct
C ABI. That boundary is reserved, not implemented by this proposal. A Vortex-level sandbox is the
only supported untrusted plugin boundary in ABI 1.0.

Linear/affine resources are also a reserved value extension. The current hard rule is that no native
handle, file descriptor, GPU buffer, or key may hide inside an Int64 or ordinary cell payload. When
the `ResourceHandle` extension lands, it will carry owner state, idempotent release, and explicit
move/borrow operations; memoization, backtracking, replay, and duplicate delivery will be forbidden
from duplicating it unless its resource protocol explicitly supports undo.

### 10.5 Security invariants for frontends

- VQL `pure` does not authorize writes, and VQL's contract executor does not get ambient arena
  access.
- VAgent closedness does not authorize actor spawn, network, or graft/learn; those require separate
  grants bound to the lineage/module identity.
- VPL view axes and dependency cells cannot be used as arbitrary arena read pointers.
- Vprolog clause packages cannot mutate another module's predicate database or escape a choice
  barrier without `store.write` and the declared update-view capability.
- VLACE `IO` values are host requests, not permission to run arbitrary effects.
- A debug/source-map sink cannot use introspection to read values it was not granted.

## 11. Exact frontend mappings

This section is normative for the migration. “Current” describes the audited head; “target” is the
required module/ABI mapping. A future feature is named as future, not implied to exist.

### 11.1 VQL

**Module and exports.** One compiled query is a module with a `GraphEntry` named `main` for
executable use. Library mode exports selected named `def`s as `Routine` symbols and may additionally
export the whole query as a `GraphEntry`; it no longer exports one anonymous-whole-query callable. A
lambda is a `ClosureTemplate`. A shape/path/lens value is `Data` or `View` with the existing
shape/path/view cell vocabulary as its payload. `targetLibrary`, `CompilationOptions::moduleName`,
and `symbolName` are removed rather than wrapped.

**Calls and captures.** A frame-eligible named `def` uses `FrameRoutine` and the existing
`InvokeFrame`/`ReturnFrame` descriptor, including hidden capture streams, presence bits, defaults,
variadic groups, and result ports. A non-frame-eligible definition remains inline under the existing
compiler rules. VQL's `pure`/`weave` flags remain frontend traits; `weave` continues to exclude a
definition from reusable-frame eligibility. A VQL lambda uses `createCallable` with
`SnapshotMembersLiveCells`; a named definition's free variables use frame captures.

**Scope and arguments.** `compileCall` resolves definitions and compiler builtins as it does now.
Imported definitions come from the manifest's resolved import table, not an implicit `definitions_`
merge. A named `def` descriptor accepts positional actuals only; a closure descriptor may declare
named actuals. Explicit actuals are evaluated before the callee is entered. Defaults execute in
callee scope and can see earlier parameters. Named-call validation completes before body effects.
`minFormalCount` preserves the current closure empty-stream behavior; VQL does not pretend that a
`def` is first-class unless it explicitly creates a callable value.

**Session and data bindings.** `VQLEngine::userDefs_` becomes a per-session, unpublished module
generation with an explicit overlay order, not an invisible merge. Redefinition follows the same
collision rule as a module rebuild. Session closure bindings retain their `CallableHandle` owner.
`mount`, query anchors, `local(...)`, named stores, and `contextCells` remain query/data bindings;
they appear in a `vql.data-bindings` extension and are checked during export, not confused with code
dependencies.

**Services.** A module containing `MatchContract` or `RequireContract` requires
`vql.contract-executor@1`. `VQLCompiler`/`VQLEngine` installs it on local, mesh, parallel, and
worker contexts. The executor is implemented in `vql/`, uses the cell-tree contract format, and
keeps `TypeExpr`, `ContractMatcher`, defaults, and VQL diagnostics. Core sees only the generic
contract service/opcode seam. VQL's `pure` annotation is not an authority grant.

**Arithmetic.** `VqlAdd` and `VqlCompare` become compiler-resolved `std:vql` routines as specified
in §12. VQL source does not need a general user-facing `import` before this internal module exists.

**Persistence and mesh.** `exportToStore` lowers to module promotion with declared roots. A VQL
source-mesh worker compiles with the same installed services. A sealed artifact remains limited to
its declared runnable opcode subset; frame-using VQL modules are not silently relabeled runnable.
Foreign query streams use `CellReference`/`CellHandle` and explicit source bindings.

**Conformance focus.** Existing def/lambda/recursion/capture/argument-scope/return-frame/export
suites remain the oracle. New tests must prove per-def exports have exact signatures, session
overlays are explicit, named calls cannot cause effects, closure capture membership and live content
match current behavior, and a missing contract executor refuses rather than skipping a contract.

### 11.2 VPL

**Module and exports.** A VPL program exports its result as a `View` symbol (normally `main`) or, if
a later VPL source adds parameterized definitions, as `Routine` symbols. `targetLibrary` is removed.
`CompiledBinding` and `VplView` lower to a `vpl.view` extension payload containing origin, ordered
axes/dimensions, reversed flags, bounds, enclosure, and dependency references. `dimensionValues`
remains compile-time structure and is not represented as fake runtime cells.

**Dependencies.** `initialBindings` are explicit data inputs in the manifest's `vpl.data-bindings`
extension, not code imports. `sys:array` is an ordinary module dependency. The result view's
dependencies must be in the module closure, an explicit data binding, or a portable external
reference; otherwise promotion refuses.

**Calls and state.** VPL has no source closure/function export in the audited head, so the ABI does
not invent one. Array operations may use `InlineTemplate` or core routines when safe. Empty-rank
`Neg`/`Abs`/`Not` lowering becomes `ClearCellRefs`; zero-input scalar forms are refused after OAF-3.
There is no recursion or resume claim. VPL materialization in mesh moves above the generic mesh core
but is declared by the VPL module.

**Conformance focus.** Transposed, reversed, bounded, enclosed, and ragged views must retain their
axes/dependencies across module boundaries. An imported module must not receive a flattened vector
or silently padded rectangle. Empty-rank results retain origin/axes and cleared-register behavior.
Cross-store axis references relocate or refuse by name.

### 11.3 VAgent

**Module and exports.** A source unit's `module` path becomes a `ModulePath` backed by an exact
`ModuleId`. Agent/event/goal/predicate/method declarations become exports of the appropriate core
kind; VAgent declaration kinds and member ownership remain in a `vagent.declarations` payload.
`static`/`Code<T>` fragments get a compile-time usage entry in `vagent.fragment` and cannot be
invoked as runtime symbols.

**Imports.** `std:agent`, `std:goal`, and `std:meta` become ordinary resolved modules. The checker's
source catalog from `design/vagent-module-checking-plan.md` remains the frontend authority for which
exports are source-callable and for their types/categories. The runtime loader does not treat every
low-level `std:goal` entry as a VAgent-callable function. The checker's hard-coded three-path gate
is deleted only after general resolution passes the same source diagnostics.

**Fragments and calls.** The fragment head's `+d.entry`, descriptor, parameter records, references,
and recipe map to a `Fragment` definition plus VAgent payload. `RunCall`/`RunResume` require a
direct head and caller-bindable parameters. VAgent lowering resolves `sym +d.values → head`;
`$owner` is removed from the runtime bind chain and bound in the callee prologue. Full parameter
metadata stays VAgent-owned. Lineage shape version becomes 5 in OAF-5; old lineage shape 4 is
refused with regeneration guidance.

**Initialization and lineage.** `genesis`/`$create` is the initializer selected by the
`vagent.lineage` extension. `seedProgramImage`/lineage seeding lowers to the common promotion path
and records exact module/dependency ids. Actor ready-per-message and P16 settings become frontend
inputs to generic scheduler/checkpoint policies in OAF-6.

**Authority and patching.** `verifyClosed`, purity, actor capabilities, and `graft_*`/`learn_*`
remain VAgent policy. A closed fragment does not bypass a capability grant. `graft`/`learn` is
runtime mutation of agent images, not module hot reload; package upgrade uses generation publication
and a VAgent-specific migration validator. The replay recipe becomes part of the trace boundary, not
a claim that inbound messages alone replay an actor.

**Conformance focus.** Member calls and dynamic `run` must produce current results with direct VM
heads; the VM must no longer follow symbol heads or skip `$owner`. Static captures must contain no
compile-arena reference. Importing `std:goal` through the generic loader must preserve alias and
selector diagnostics. Lineage shape 4 must be refused by number.

### 11.4 Vicon

**Module and exports.** `CompiledProgram::procedures` becomes a module export table. Each procedure
is a `Generator` when it can produce/suspend and a `Routine` otherwise, with `procParams_` lowered
to formal descriptors. The driver's result/suspension plumbing becomes the generator entry/stream
descriptor. There is no private procedure table after export.

**Dependencies and calls.** `std:goal` is an ordinary exact module dependency, preserving the
healthy shared-library relationship. Procedure calls use the declared call convention; resume tokens
remain VM-owned activation state. `until` emits an explicit zero barrier after OAF-3.

**Limits.** Recursive procedures remain refused by Vicon policy. A live resume token cannot be
exported, meshed, or migrated. `Driver::start()` replacing a whole program is restart, not hot
reload. Vicon has no current store package route; module persistence is a later frontend card, not a
claim that it exists now.

**Conformance focus.** `every`-style driving of a generator distinguishes zero results, multiple
results, exhaustion, failure, cancellation, and cut. Consuming two results from an unbounded
procedure leaves bounded state and close releases it. Exporting a suspended procedure refuses.

### 11.5 Vprolog

**Module and exports.** A program is a logic-package module. Each `(functor, arity)` is a
`PredicateSet` export; `append/2` and `append/3` coexist. Clause cells remain on the shared Vlog
`d.clause` representation with source order preserved. The private `predicates_` map is deleted;
`getOrCreatePredicate` must use the arity in its key.

**Queries and updates.** A query returns a `LogicStream` with solution order, no-solution `End`,
hard-fault `Failed`, and cut/commit `CloseMode::Commit` where permitted. ABI 1.0 defaults to a
snapshot update view; mutable assert/retract requires an explicit `store.write` grant and a declared
`LogicalUpdate` or `Transactional` descriptor. Builtin and `$`-prefixed predicate protections stay
frontend policy.

**Dependencies and mesh.** `std:logic` is an ordinary dependency. Source-mesh execution compiles the
logic package with its predicate exports and update view recorded; it does not serialize a private
compiler map. Consult/import syntax is future work, but package identity and arity are fixed now.

**Conformance focus.** Arity-specific predicates retain clause order under import and source mesh. A
query over a finite relation yields the expected ordered solutions, and a missing predicate is
distinct from no solutions. A package cannot retract another module's clauses without the declared
update authority.

### 11.6 VLACE

**Module and exports.** A `Program` becomes a module with value, data-constructor, and optional
result exports. Type declarations and HM schemes are `vlace.types` payloads with a required checker
service/version when validation is needed at runtime. The ABI does not adopt HM as its type system.
Parsed `ImportDecl`s are resolved into the manifest's import table; the current no-op lowering is
removed. The source prelude becomes an explicit prelude module dependency instead of a caller-
prepended string.

**Calls, closures, and laziness.** VLACE lambdas/functions use the shared frame/closure ABI.
`letrec`, recursive top-level definitions, and lazy thunks retain their frontend semantics. A thunk
is a `Callable`/data value with a generation-aware cache root; a cache hit is valid only under the
same module/dependency/service versions and frontend key. Forcing a thunk observes the shared
activation budget and cannot re-enter a borrowed arena.

**Effects and tail calls.** `IO` and `promote` lower to capability/service requests, not ambient
host access. VLACE may not set `CallMode::Tail` until the runtime advertises `kTailCall`; it must
use its existing lowering or a trampoline and declare its recursion limits. `std:fun` is a future
source package over this ABI, not an existing module.

**Conformance focus.** Qualified imports resolve once, aliases/selectors are honored, and an
unavailable validator refuses. Escaping closures preserve captures. Forcing a thunk twice under one
generation performs one declared effect/computation according to VLACE policy; invalidation never
observes half-applied module state.

### 11.7 Vlog and `std:logic`

Vlog is not assigned an artificial frontend module language. Its shared package is `std:logic`, with
`Routine` exports for logic primitives and `PredicateSet` exports where a predicate package is
intended. Terms, variables, unification, clone ranks, `d.clause`, and choice/trail opcodes remain
shared runtime mechanisms. Vprolog, VAgent, and Vicon consume that one package.

Vlog's proposed solver-in-Vortex is a future module written over this ABI. It is not required for
ABI 1.0 and must not be used to justify moving clause-selection policy into C++. A future solver
package declares its own entry, dependencies, services, and deterministic/search budget.

### 11.8 Wildcard scenarios and what they changed

The wildcard report is a set of probes, not a feature checklist. The following table states the
resulting requirement. “Now” means required for ABI 1.0; “reserved” means a named extension and a
required refusal, not an implementation commitment. S13–S18 are map-only in the source report; their
wording here is inferred from the map rows.

| ID                               | Design consequence                                                                                                                                | Status in this proposal                                                                                       |
| -------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------- |
| S01 staging/macros               | Distinct compile-time usage/entry, closed compiler environment, generated artifacts use the same identity/relocation/validation, compile budgets. | Reserved for cross-language execution; identity, reference roles, and no-compile-arena-leak are now required. |
| S02 effects/capabilities         | Manifest request is separate from grant; typed effect outcomes and staged external work.                                                          | Grants, default denial, service binding, and effect outcomes now; shared effect-row language rejected.        |
| S03 linear/affine resources      | No process handle in an ordinary value; ownership state and idempotent release need a separate value extension.                                   | No-raw-handle invariant now; `ResourceHandle` reserved and native resources disabled by default.              |
| S04 dependent/gradual types      | Namespaced type/proof payload, required validator service/version, distinct missing/malformed/failed cases.                                       | Extension/validator mechanism now; universal proofs/gradual protocol reserved.                                |
| S05 logic/generators             | `(functor, arity)` keys, clause order/update view, resumable stream with yield/end/failure/cut/cancel.                                            | Logic export and stream protocol now; portable continuations and distributed OR-search reserved.              |
| S06 arrays/views                 | View descriptors carry axes/dependencies/backing leases; no flat-vector coercion.                                                                 | VPL payload and reference/lifetime checks now; cross-frontend rank optimizer reserved.                        |
| S07 incremental/reactive         | Generation-aware cache roots, dependency/invalidation keys, consistent publication boundary, subscription lifetime.                               | Cache roots and generation invalidation now; subscription API and cross-language scheduler reserved.          |
| S08 actors/mobile code           | Exact module closure, portable refs, signed authority, actor incarnation and idempotent request ids, stable merge order.                          | Closure/identity/portable-value rules now; remote spawn/migration/multi-node scheduling reserved.             |
| S09 replay/time travel           | Runtime fingerprint and trace boundary cover clocks, randomness, scheduler, effects, deliveries, failures, reclamation.                           | Determinism context, service versioning, and trace events now; whole-mesh replay reserved.                    |
| S10 hot upgrade                  | Immutable generations, atomic symbol switch, old activation retention, frontend migration entry, drain.                                           | Generation publication/unload/migration mechanism now; transparent arbitrary state migration reserved.        |
| S11 untrusted plugins            | Preflight before visibility, opcode/service allowlist, per-instance quotas, atomic failed install.                                                | Vortex sandbox profile and isolation now; formally verified/native process sandbox reserved.                  |
| S12 FFI/native                   | Implementation kind, target/native ABI, per-buffer ownership, thread/reentrancy class, unload rules.                                              | Native modules disabled by default with a typed descriptor; stable native C ABI/process boundary reserved.    |
| S13 separate compilation/linking | Compiler-session ambient state becomes manifest dependency/lock data; generated code uses the same linker.                                        | Exact dependency pins and one resolver now; cross-language incremental linker reserved.                       |
| S14 heterogeneous targets        | Target name alone is insufficient; ABI/opcode/extension/service requirements are checked.                                                         | `TargetRequirements` and graph target digest now; additional native/GPU targets reserved.                     |
| S15 debugging/observability      | Stable read-only events/source maps/redaction; instrumentation cannot change the program.                                                         | Event/introspection surface now; full time-travel UI and omniscient debugging reserved.                       |
| S16 quotas/multitenancy          | Work is not the only resource; per-instance budgets and deterministic quota failures.                                                             | Budget vector, allocator accounting, and instance isolation now; elastic multi-tenant scheduling reserved.    |
| S17 streaming/async/cancellation | Suspension, completion, failure, cancellation, and unknown effect outcome are distinct.                                                           | Stream protocol and cooperative cancellation now; general async network runtime reserved.                     |
| S18 reentrant host callbacks     | No ambient VM; independent-context calls or posted turns with attenuated grants.                                                                  | `HostCallContext`, `invokeIndependent`, and `ReentrancyDenied` now; transparent callback migration reserved.  |

## 12. Worked example: extracting VqlAdd and VqlCompare

This is the first concrete use of the ABI. It is deliberately narrower than a user-facing module
language and uses no C++ callback from a running graph.

### 12.1 Module boundary and primitive residuals

Create two core/VQL-owned modules:

- `std:scalar`: core-owned `Routine`/`Data` exports for the raw scalar primitives below plus
  `ScalarToText` (64) and `BoxScalar` (66). It has no dependencies and requests no authority.
- `std:vql`: VQL-owned, compiler-resolved module exporting `add` and the six comparison routines. It
  depends on the exact `std:scalar` `ModuleId`. It has no initializer, capabilities, or host
  services and is replay-grade deterministic.

The compiler resolves `std:vql/add` and `std:vql/compare.*` directly. VQL users do not need new
syntax for this first step. The descriptors are ordinary module descriptors, so a later source
`import` uses the same path rather than a second implementation.

The raw scalar primitives are necessary because the existing generic `Add`/`Eq`/`Lt` do not have the
same operand, accepted-form, memoization, or coercion contract, and because extracting through newly
minted intermediate cells would change identity and cost. Append these ordinals after the current
0–110; never renumber or reuse an ordinal:

| Ordinal | Name                  | Canonical form | Contract                                                                                                                                                                                                                                                                                                                                                                                                        |
| ------: | --------------------- | -------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
|     111 | `ScalarKind`          | 1 in / 1 out   | Reads a raw scalar register and returns `Text=0`, `Int64=1`, `Double=2`, `Bool=3`, `Absent=4`, `Other=5`. No cell traversal.                                                                                                                                                                                                                                                                                    |
|     112 | `ScalarRead`          | 2 in / 1 out   | Input 0 is an operand slot; input 1 is the constant missing-policy. Policy 0 requires exactly one result cell, preserving VqlAdd's empty/multi errors. Policy 1 returns `Absent` for a missing reference while preserving invalid-foreign/handle/unreadable faults. Resolves clone/foreign/typed bits and charges the same work as `readQueryScalar`. Streams/iterators and runtime objects are typed refusals. |
|     113 | `InferScalarText`     | 1 in / 1 out   | If the raw value is text of at most 128 bytes forming a complete Int64/Double/Bool literal, returns that typed value; otherwise returns the original text. Non-text passes through. Charges text work and does not call the contract matcher.                                                                                                                                                                   |
|     114 | `ScalarOrder`         | 2 in / 1 out   | Same-kind raw values only. Returns `-1`, `0`, `1`, or `2` (unordered). Exact Int64, IEEE Double, `false < true`, and bytewise text. Different kinds, Absent, and Other are typed faults.                                                                                                                                                                                                                        |
|     115 | `CompareInt64Double`  | 2 in / 1 out   | Exact Int64/Double order including infinities and the 2^63 boundary; `2` only for NaN unordered. Never converts the integer to Double.                                                                                                                                                                                                                                                                          |
|     116 | `Int64ToDoubleExact`  | 1 in / 1 out   | Converts only when the integer is exactly representable; otherwise a typed refusal.                                                                                                                                                                                                                                                                                                                             |
|     117 | `ScalarCanonicalText` | 1 in / 1 out   | Canonical text of a raw scalar using typed bits for numbers/bools and original text for strings; Absent/Other are typed refusals. No cell mint.                                                                                                                                                                                                                                                                 |
|     118 | `ScalarAddChecked`    | 2 in / 1 out   | Text/Text concatenates; Int64/Int64 checks overflow; Double/Double performs IEEE addition. Bool, Absent, Other, and mixed kinds are typed refusals.                                                                                                                                                                                                                                                             |

All eight rows are exact-form, `rawOperandSnapshot`, non-memoizable, mesh-runnable raw-scalar
operations. VAgent's policy set does not include them in the first extraction. They charge the
shared work/memory ledger; text inference/canonicalization/comparison charges its bounded byte work.
Their acceptance metadata, emitters, and VM checks are added in the same change.

`ScalarRead` resolves the current absence ambiguity deliberately: both an arena-only absent marker
and a persisted structural absent cell read as `Absent`; untyped empty text remains `Text("")`. That
is a correctness decision, not a preservation of the old accidental difference.

### 12.2 `std:vql/add`

Descriptor:

```text
symbol:      add
kind:        Routine
convention:  InlineTemplate
parameters:  lhs: ScalarOperand (required), rhs: ScalarOperand (required)
results:     one raw ScalarValue
captures:    none
services:    none
capabilities:none
traits:      deterministic, non-suspending, non-mutating, reentrant
```

`ScalarOperand` is the raw operand-slot convention used by VQL scalar expressions, not a new source
type. The compiler instantiates the template with call-site-private slots:

```text
l  = ScalarRead(lhs, ExactlyOne)
r  = ScalarRead(rhs, ExactlyOne)
kl = ScalarKind(l)
kr = ScalarKind(r)
if kl == Text and kr == Text:
    out = ScalarAddChecked(l, r)
else if kl == Int64 and kr == Int64:
    out = ScalarAddChecked(l, r)
else if kl == Double and kr == Double:
    out = ScalarAddChecked(l, r)
else if kl == Int64 and kr == Double:
    out = ScalarAddChecked(Int64ToDoubleExact(l), r)
else if kl == Double and kr == Int64:
    out = ScalarAddChecked(l, Int64ToDoubleExact(r))
else:
    fault "VqlAdd requires strings or numeric scalar values"
return out
```

The VQL emitter follows the instantiation with exactly one `BoxScalar`, preserving fresh result
identity per evaluation and atomic publication. The template mints no operand cells. Bool, mixed
text/number, structural handles, and Absent take the same explicit failure path. Integer overflow
and inexact Int64-to-Double conversion are typed faults from the primitives, not Assert failures.

### 12.3 `std:vql/compare.*`

Export `compare.eq`, `compare.ne`, `compare.lt`, `compare.le`, `compare.gt`, and `compare.ge`, each
with two required `ScalarOperand` parameters and one Bool result. An internal, non-exported
`compareWithSelector` template is instantiated with a constant selector; the public six symbols
share its definition table but do not expose a dynamic selector to new source. The selector opcode
58's raw VM form is not preserved as a compatibility interface.

The shared template is:

```text
l  = ScalarRead(lhs, MissingAsAbsent)
r  = ScalarRead(rhs, MissingAsAbsent)
kl = ScalarKind(l)
kr = ScalarKind(r)
if kl == Absent or kr == Absent:
    return false                         # including !=
if kl == Text and kr == Text:
    order = ScalarOrder(l, r)            # no numeric inference
else:
    el = InferScalarText(l)
    er = InferScalarText(r)
    ek = ScalarKind(el)
    rk = ScalarKind(er)
    if ek == Int64 and rk == Double:
        order = CompareInt64Double(el, er)
    else if ek == Double and rk == Int64:
        order = reverse(CompareInt64Double(er, el))
    else if ek == rk:
        order = ScalarOrder(el, er)
    else:
        order = ScalarOrder(ScalarCanonicalText(el),
                            ScalarCanonicalText(er))
return selectorTest(selector, order)     # unordered: only != is true
```

`selectorTest` is compiler-emitted control flow over the constant selector, not a new runtime
selector opcode. Plain text on both sides never infers. Typed bits win over display text. Same-kind
Int64/Double/Bool/text ordering, NaN behavior, canonical-text fallback, and missing-is-false are
conformance-tested against the current opcode.

### 12.4 The `equalByValue` migration gate

VqlCompare cannot be retired while shape/path code retains an undocumented copy of its policy. The
extraction uses two explicitly named homes:

1. **VQL comparison** is `std:vql/compare.*`. `compile_shape_predicate.cpp`'s target equality uses
   `std:vql/compare.eq`, not opcode 58.
1. **Shape/path target equality** remains a core shape concern, renamed `TargetValueEquals` and
   documented as such. `path_cells.cpp` and `shape_holds.cpp` call only that helper. Its contract is
   the current `equalByValue` contract and is not represented as universal VQL comparison.

Conformance tests record where `TargetValueEquals` and `std:vql/compare.eq` agree and where they
differ (at minimum `CellReference` identity and Absent handling). This is an explicit shared-helper
decision, not an accidental survival of VQL policy in core. If the owner does not accept it, the
alternative is a VQL-installed shape/path equality service; opcode 58 remains until that seam
exists.

### 12.5 Retirement, mesh, and performance gates

- The compiler, routine descriptors, VM acceptance, and mesh metadata change together. No accepted
  legacy alias or translation shim is added.
- After the replacement passes, ordinal 65 (`VqlAdd`) and then 58 (`VqlCompare`) become reserved
  rows whose execution is an explicit refusal naming `std:vql/add` or `std:vql/compare.*`. Their
  ordinals and enum positions remain; no renumbering occurs. Old stores must be regenerated or
  recompiled under the pre-production ruling.
- Inline templates are instantiated before sealing, so a sealed mesh artifact still contains only
  runnable primitive graph opcodes and no frame/closure live state. The source-mesh path installs
  `std:scalar` and `std:vql` and resolves the same descriptors.
- Hand-built emitters in `opcode_roundtrip_test.cpp`, `vortex_guard_profile_test.cpp`, and
  `vql_comparison_vm_test.cpp` move to the replacement. VAgent policy tables append 111–118 as
  not-validatable; no `vagentCanonical*` override is introduced.
- Before extraction, record the current semantic suite and a benchmark baseline. Afterward, run the
  full comparison/addition suites, export/host/source-mesh/sealed-mesh routes, budget tests, and the
  same benchmark. Any change in semantic work accounting must be explained and approved; the old
  opcode count is not itself a correctness oracle.
- If the inlined routine is materially slower or changes budget behavior in an unacceptable way, the
  honest fallback is to keep 58/65 as explicitly VQL-owned extension opcodes. That fallback is
  preferable to a lossy `Add`/`Eq` substitution or an unmeasured claim of equivalence.

## 13. Migration from `targetLibrary`, `d.stdlib`, `d.symbols`, and frontend extensions

### 13.1 Common core

| Current mechanism                                                | Target                                                           | Migration rule                                                                                                                                             |
| ---------------------------------------------------------------- | ---------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `findModule` text scan / `getOrCreateModule` first match         | Exact `ModuleId` lookup plus a path index that rejects ambiguity | Remove first-match semantics from the public resolver. A path may name one generation in a `ModuleSet`.                                                    |
| `exportSymbol(module, name, entry)` unconditional append         | `ModuleBuilder::exportSymbol(exportDescriptor)`                  | Reject duplicate export keys and validate the descriptor before linking. Delete the old overload after all callers move.                                   |
| `d.stdlib` / `d.symbols` / `d.values` cells                      | Retained as projection                                           | Same dimensions, richer records. Existing stores are read only through the new versioned manifest; malformed/missing descriptors are refused, not guessed. |
| `routineBindings_` private C++ map                               | `RoutineDescriptor` in the module plus a host binding registry   | Parameter/output cells are derived from the descriptor. The registry is an execution cache, not a second source of signature truth.                        |
| `VortexStdLib::call` host spawn-and-run                          | Host convenience over `Runtime::resolve`/`Context::invoke`       | No fallback to compiler-internal operand slots. `GraphEntry` without a routine descriptor refuses. Still forbidden from a running VM/guard/frame.          |
| `resolve("module/symbol")` first symbol                          | Exact module generation + export key                             | Ambiguous duplicate exports are a load error. Catalog listing shows only public exports of the selected generation.                                        |
| `exportProgram` / `exportModuleToStore` / VAgent lineage seeding | One module promotion/relocation implementation                   | Frontends choose roots and payloads; no private reference rewrite.                                                                                         |
| `VortexCore::exportSymbol` callers in VQL/VPL/VAgent             | `ModuleBuilder`                                                  | Migrate all callers before deleting the old API; no forwarding shim.                                                                                       |

### 13.2 VQL and VPL compiler options

`CompilationOptions::targetLibrary` becomes a `ModuleBuildOptions` containing module path/version,
selected exports, declared data bindings, and the resolved dependency table. `module.hpp` owns the
builder. `VQLCompiler` clears its definition table per compilation as before, but imports are filled
from the manifest rather than session accident. `VPLCompiler` uses the same builder with a `View`
export.

`VQLEngine::userDefs_` is replaced by a session module generation. Each successful query publishes a
new immutable session generation; a query that references prior definitions declares that generation
as a dependency. This preserves the useful REPL behavior while making the dependency visible to
export/replay. A function-local `let` remains unpublished.

### 13.3 Frontend-specific extensions

- **VQL contracts:** `vortex_contracts.cpp` stops including VQL headers. The VQL executor moves to
  `vql/contract_executor.cpp`; `MatchContract`/`RequireContract` and the contract cell tree stay.
- **VAgent policy:** `vagentValidates`, `impure`, and `$owner`/member-symbol handling move to
  VAgent. Fragment descriptors map to the common callable model; lineage shape and graft/learn stay
  VAgent extensions.
- **Vicon:** the private procedure vectors are replaced by exported generator/routine descriptors;
  `d.scan` becomes stdlib-owned; resume state stays VM-owned and non-portable.
- **Vprolog:** the predicate map becomes a `(functor, arity)` module export index. The `arity`
  parameter is no longer ignored.
- **VLACE:** import declarations drive the shared resolver; the prelude becomes a module; HM and
  laziness remain payloads/services. Hard-coded `std:xanadu`/effect builtin tables become declared
  dependencies when the corresponding package is available.
- **VPL:** `sys:array` becomes a dependency; view provenance moves to the VPL payload rather than a
  compiler-private side channel.
- **Vlog:** `std:logic` remains shared and is packaged with `PredicateSet`/routine exports. No
  frontend-specific solver policy is moved into core.

### 13.4 Mesh and host

`mesh_evaluator` keeps artifact validation and generic execution. `Frontend`, source compilers,
VPL/VLACE materializers, and source-budget switches move above it into a frontend-runner layer.
`VortexHost` moves to the application/UI composition layer. It installs UI modules, optional
frontend modules, and host grants; it is not the public module API.

Existing `Frontend` numeric values, mesh job fields, and `xanadu-vortex-instructions` version 1 are
preserved unless a separate wire change is approved. A byte comparison test proves that the code
move did not change artifacts.

## 14. Revised dependency-ordered OAF cards

OAF-1 through OAF-10 retain their audited meaning unless amended here. OAF-11 through OAF-18 are the
module/ABI cards funded by this proposal. Sizes are S/M/L/XL as in the opcode audit. “Owner” marks a
core/format decision requiring owner approval.

| Order | Card   | Depends on            | Class / size          | Deliverable and format impact                                                                                                                                                                     |
| ----: | ------ | --------------------- | --------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
|     1 | OAF-1  | —                     | Owner / M             | Generalize five shared opcode names and `ScalarLeaf`; leave 58/65 unchanged for now. No ops-format bump or fixture regeneration.                                                                  |
|     2 | OAF-2  | OAF-1                 | Owner + VAgent / M    | Move VAgent validatable/impure policy out of `OpcodeInfo`; exact table parity. No format change.                                                                                                  |
|     3 | OAF-3  | OAF-1                 | Owner + frontends / M | Remove zero-input `Neg`/`Abs`/`Not`; make `Cut` strict 1-in/0-out; update VPL/Vicon/stdlib emitters. No format change; malformed forms refuse.                                                    |
|     4 | OAF-11 | OAF-1, OAF-3          | Owner / XL            | Canonical module manifest/descriptor/identity, opaque handles, value/fault/budget core, resolver/lifecycle, module-owned `d.module.*` projection. Module manifest format 1. Ops format unchanged. |
|     5 | OAF-4  | OAF-11                | Owner + VQL / L       | Contract-executor service seam and VQL executor installation on every worker. Contract cell tree and ops format unchanged.                                                                        |
|     6 | OAF-12 | OAF-11                | Owner + VQL / L       | Callable/closure/inline-template ABI; raw scalar primitives 111–118; `std:scalar` and `std:vql`; extract `VqlAdd`. Ops format unchanged; stdlib transcript/fixtures rechecked.                    |
|     7 | OAF-5  | OAF-2, OAF-11         | Owner + VAgent / L    | Direct-head `RunCall`/`RunResume`; `$owner` and member resolution move to VAgent. VAgent lineage shape 4→5; ops format unchanged.                                                                 |
|     8 | OAF-6  | OAF-4, OAF-11         | Owner / L             | Split source frontends out of mesh core; install module/service closure in workers; generic scheduler/checkpoint hooks. Mesh artifact v1 and job wire fields unchanged.                           |
|     9 | OAF-7  | OAF-4                 | Frontend / M          | Move `VortexHost` to application/UI composition. No format change.                                                                                                                                |
|    10 | OAF-8  | OAF-7, OAF-11         | Owner / L             | Public module installer; move UI/Xuzz/bridge modules out of core stdlib. Stdlib genesis changes; regenerate transcript and recheck embedded stdlib fixtures. Ops format unchanged.                |
|    11 | OAF-13 | OAF-11, OAF-6, OAF-8  | Owner / L             | Grants/capability enforcement, sandbox profiles, multi-dimensional budgets, determinism/trace and debug services. No format change by itself.                                                     |
|    12 | OAF-14 | OAF-11, OAF-13        | Owner / XL            | Deterministic module packages, one promotion path, cross-store locators, mesh closure installation and portable values. Module manifest format 1 finalized; no ops bump.                          |
|    13 | OAF-9  | OAF-5, OAF-8, OAF-14  | Owner / XL            | Remove frontend-only core dimensions and move image registration to VAgent. Ops format 8→9 unless a concrete diff proves unchanged; regenerate all binary fixtures.                               |
|    14 | OAF-15 | OAF-4, OAF-12, OAF-14 | Owner + VQL/VPL / L   | Migrate VQL/VPL to module descriptors, per-def/view exports, explicit session/data bindings, and source import resolution. Delete `targetLibrary`. No new format version.                         |
|    15 | OAF-16 | OAF-5, OAF-14         | Owner + VAgent / L    | VAgent module exports/imports/initializer/replay descriptors over the shared loader. No second lineage bump unless its shape changes again.                                                       |
|    16 | OAF-17 | OAF-14, OAF-15        | Owner + frontends / L | Vprolog arity-correct logic packages, Vicon procedure/generator exports, VLACE import/prelude/thunk mapping. No format change.                                                                    |
|    17 | OAF-18 | OAF-12, OAF-15        | Owner + VQL / L       | Extract `VqlCompare`; establish `TargetValueEquals` or the approved shape/path service seam; retire 58 after the gate. No ops-format bump.                                                        |
|    18 | OAF-10 | all above             | Tests/docs / M        | Conformance matrix, boundary checks, docs/status updates, full build/test/format/lint gate. No format change.                                                                                     |

### OAF-11 — Canonical module manifest, handles, and lifecycle

**Scope.** Add `module_abi.hpp`, `module_descriptor.{hpp,cpp}`, `module_identity.{hpp,cpp}`,
`module_loader.{hpp,cpp}`, and `module_runtime.{hpp,cpp}`. Implement `ModuleId`, canonical bencode,
`ExportKey`, `RoutineDescriptor`, `LogicPackageDescriptor`, `ViewDescriptor`, the module-owned
`d.module.*` cell projection, exact dependency/alias resolution, atomic publication, instance
initialization, opaque handles, `Absent`/scalar/reference values, `OwnedValue`, `CallScope`,
`StreamHandle`, `Fault`, and one `BudgetLedger`. Add `ModuleBuilder` and a test-only fixture module
builder. Do not modify a frontend or remove `exportSymbol` yet.

**Required edge behavior.** Duplicate export keys, self-import, dependency cycles, a selector naming
a missing export, ABI major mismatch, unknown required extension, malformed canonical bencode, and
initializer failure all leave the registry unchanged. The initializer of a dependency runs first and
only once. Handles carry generations; scope exit invalidates temporary handles. No public header
mentions `CellRef`, `VortexVM`, or `ArenaManifold`.

**Format/tests.** Module manifest format 1 is introduced. Ops format stays 8. Add
`module_descriptor_test.cpp`, `module_identity_test.cpp`, `module_lifecycle_test.cpp`,
`module_value_test.cpp`, and `module_fault_budget_test.cpp` to `xuzz_test`. Add a source boundary
test that checks the public header surface. No binary fixture regeneration.

### OAF-12 — Callable/closure ABI and VqlAdd extraction

**Scope.** Implement `RoutineDescriptor`, `ClosureDescriptor`, `InlineTemplate` validation and
instantiation, `createCallable`, frame/fragment adapters, and the `std:scalar` module. Add primitive
rows 111–118 with the contracts in §12.1. Build `std:vql` with `add` and internal comparison
templates, switch VQL `+` emission to `std:vql/add` plus one `BoxScalar`, and reserve 65 as a
refusal after the new path passes. Keep 58 unchanged in this card.

**Required edge behavior.** Inlining refuses a template with a free reference, capture, suspension,
nested call, guard/choice/resume, or external control target. Each call site gets private slots.
Bool/mixed/overflow/inexact cases match the old tests. Fresh loop results are distinct cells. Work
charging remains typed. Mesh sealing sees only primitive opcodes.

**Format/tests.** Append-only opcode rows; no `CompactOpNode` or ops-version change. Stdlib genesis
changes, so regenerate `tests/samples/vortex/group_opcode_transcript.txt` and recheck any fixture
embedding stdlib. Run `vql_additive_vm_test.cpp`, arithmetic/export/mesh tests,
`emitted_shape_conformance_test.cpp`, `opcode_tables_agree_test.cpp`, and the new inline-template
validation tests. Record the benchmark baseline from §12.5.

### OAF-13 — Authority, sandbox, budgets, determinism, and observability

**Scope.** Implement host-minted `GrantHandle`s, structured scopes, effect staging/outcomes,
`SandboxProfile` validation/quotas, per-instance memory/work/depth/host/effect accounts,
`RuntimeFingerprint`, trace boundary records, `DebugSink`, source maps, and redaction. Bind
`vortex.clock`, `vortex.random`, `vortex.store`, `vortex.trace`, `vortex.log`, and
`vortex.effect-handler` services. Native modules remain disabled.

**Required edge behavior.** A manifest cannot grant itself authority. A grant for module A does not
authorize B; over-scoped, forged, and expired grants fail before effect. Denying optional `clock`
leaves pure exports usable. A sandbox install failure is atomic. Quota exhaustion reaps only the
offending instance. Replay with a missing trace input returns `TraceGap`; replay never repeats an
effect. Debug callbacks cannot invoke or mutate.

**Format/tests.** No ops-format change. Add `module_capability_test.cpp`, `module_sandbox_test.cpp`,
`module_budget_test.cpp`, `module_determinism_test.cpp`, and `module_debug_test.cpp`; include
hostile descriptors, huge manifests, invalid control targets, reentrant callbacks, and a simulated
crash after effect admission.

### OAF-14 — Packaging, promotion, cross-store, and mesh closure

**Scope.** Implement deterministic packages, manifest/projection agreement, declared-root promotion,
the shared home mapping, imported-symbol remapping, external-reference refusal,
`StoreModuleLocator`, read-only mounted modules, writable promoted copies, and exact mesh closure
installation. Convert `exportProgram`, `exportModuleToStore`, and VAgent lineage seeding to the
common primitive.

**Required edge behavior.** An external reference that is not home/import/declared-data is refused
by name before destination writes. Store metadata and editions do not leak. Two nodes with different
home/dimension ordinals resolve the same `ModuleId`s. A sealed artifact refuses live
frames/closures/resume/choice state, raw refs, unknown versions, and missing services. Duplicate or
reordered actor requests are deduplicated by stable ids.

**Format/tests.** Module manifest format 1 is finalized; ops and mesh versions are unchanged unless
a separate wire change is approved. Add `module_package_test.cpp`, `module_promotion_test.cpp`,
`module_cross_store_test.cpp`, and `module_mesh_closure_test.cpp`; compare promoted meaning with
`store-dump --section=ops`, not bytes alone. Package tests use scratch stores and isolated XDG
state.

### OAF-15 — VQL/VPL source modules

**Scope.** Replace `targetLibrary` with module build options and per-def/view exports. Resolve VQL
imported definitions and VPL data bindings through manifest inputs. Add VQL/VPL source import
front-end syntax only if funded by the owner; the resolver and descriptors are required regardless.
Replace session `userDefs_` with an explicit session generation. Move VQL/VPL persistence to
declared module roots.

**Required edge behavior.** A VQL library exports each selected `def` with its actual signature; a
whole-program entry is not callable by guessing operand slots. VQL named definitions stay
positional; closures keep named actuals/captures. VPL views retain axes/dependencies. Session
redefinition and source import collisions are deterministic. Missing imports/selectors fail at
compile/link time.

**Format/tests.** No new format version. Run the VQL definition/frame/closure/export/session/mesh
suites, VPL export/mesh/view suites, and new `vql_module_test.cpp`/`vpl_module_test.cpp`. Add a
duplicate-export and missing-selector conformance fixture.

### OAF-16 — VAgent module mapping

**Scope.** Map declarations, fragments, static entries, imports, lineage initialization, and replay
recipes to module descriptors. Replace the three-path runtime loading gate with general resolution
while preserving the source catalog's callable/category rules. Remove `$owner` and member-symbol
policy from the VM. Implement VAgent-specific migration validation for hot generation replacement.

**Required edge behavior.** Old lineage shape 4 refuses by number. Static captures contain no
compile-arena cells. `std:goal` low-level entries are not automatically source-callable. Graft/learn
and actor spawn require their own grants. Dynamic `run`, member calls, and actor resume match
current behavior through direct heads.

**Format/tests.** `kLineageShapeVersion` 4→5 from OAF-5 is exercised; no second bump unless the
post-OAF-9 VAgent shape changes. Run VAgent fragment/genesis/lineage/meta/executor/mutation/adapter
and P16 suites plus `vagent_module_test.cpp`.

### OAF-17 — Vprolog, Vicon, and VLACE mapping

**Scope.** Vprolog exports `(functor, arity)` predicate sets and uses the shared Vlog
representation; Vicon exports procedures as routines/generators and imports `std:goal`; VLACE
resolves imports, packages its prelude, and maps closures/thunks/IO to the ABI. Remove the
corresponding private maps/no-op import paths.

**Required edge behavior.** `append/2` and `append/3` coexist with source clause order. Vicon resume
tokens and VLACE live thunks cannot be exported as portable values. VLACE `IO` requires a grant.
Vicon recursion remains refused. VLACE `CallMode::Tail` is refused unless `kTailCall` exists.

**Format/tests.** No format change. Add `vprolog_module_test.cpp`, `vicon_module_test.cpp`, and
`vlace_module_test.cpp`; run existing Vlog/logic, Vicon resume/goal, VLACE
closure/prelude/import/effect suites.

### OAF-18 — VqlCompare extraction

**Scope.** Establish `TargetValueEquals` (or the owner-approved VQL shape/path equality service),
switch shape-target equality to `std:vql/compare.eq`, instantiate the six comparison routines from
the internal selector template, and reserve 58 after the full comparison suite passes. Complete the
`std:vql` dependency/descriptor/export metadata.

**Required edge behavior.** All six operators, both operand orders, text inference, exact mixed
numbers, NaN/infinity/signed zero, typed display bits, missing operands, clone masters, work
budgets, and shape/path target equality match the semantic oracle. Missing/Absent behavior is
explicitly defined, not inherited by accident.

**Format/tests.** No ops-format bump; ordinal 58 becomes an explicit refusal only after old
hand-built emitters and fixtures move. Run `vql_comparison_vm_test.cpp`,
`vql_stream_comparison_vm_test.cpp`, shape/path/`equalByValue` suites, VQL export/host/source-mesh
and sealed-mesh routes, `vagent_arity_test.cpp`, and the comparison benchmark.

## 15. Conformance-test requirements

The conformance suite is part of the ABI, not an optional test layer. It belongs in `xuzz_test`
(engine/headless), with shared fixtures under `tests/samples/vortex/modules/`. No test may open a
window or bypass the XDG guard.

### 15.1 ABI edge-case matrix

| Area                | Required cases                                                                                                                                                                                                                       |
| ------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| Handles             | Wrong runtime, wrong context, fabricated token, reused generation, stale arena epoch, handle after unload, `std::optional` absence rather than sentinel.                                                                             |
| Values              | Absent vs false vs zero vs empty text vs empty stream; direct cell vs `CellReference`; typed Int64/Double/Bool display bits; signaling NaN refusal; invalid UTF-8 routed to bytes; moved `OwnedValue`; cross-context copy.           |
| Ownership           | Scope cleanup on success/failure/cancel; retained root; scratch reference refusal; closure/stream retaining borrowed cell refusal; arena growth while a native-style lease is active.                                                |
| Calls               | Positional and named arity/presence checks before effects; defaults in callee scope; variadic groups; partial application only when declared; result arity; `Tail` refusal without `kTailCall`.                                      |
| Streams             | Empty logic stream is `End`; generator yield vs completion; one-consumer enforcement; bounded pull; abandon vs commit; cancellation releases choice/trail; active stream export refusal.                                             |
| Faults              | Stable code and blame module/symbol/source; no classification by message; `BudgetExhausted` dimension; contract violation kind; effect outcome after cancellation at each admission point.                                           |
| Budgets             | Work, live/peak bytes, allocation count, depth, host calls, stream items, and effects each independently exhaust; child cannot exceed parent; spent work not refunded; usage present on failure.                                     |
| Determinism         | Same pinned inputs produce the same semantic digest; worker count/scheduler recorded; injected clock/random; trace gap, fingerprint mismatch, and first divergence are distinct.                                                     |
| Serialization       | Canonical manifest round trip; equal bytes equal id; dependency/code change changes id; local `CellRef`/home ordinals excluded; unknown required extension refused; old incorrect format refused by version.                         |
| Lifecycle           | Init order/once/failure atomicity; duplicate symbol atomic refusal; publish generation while old activation runs; drain; unload blocked by stream/activation/grant; migration failure leaves old generation.                         |
| Services/reentrancy | Missing service and version mismatch; same-context host callback refusal; independent-context callback succeeds with narrower grants; posted turn executes at boundary; debug callback cannot mutate.                                |
| Security            | Self-granted manifest, forged/expired/over-scoped grant, module-hash substitution, path-prefix scope attack, sandbox descriptor bomb, invalid control target, foreign ref, huge closure, forbidden service, cross-tenant quota kill. |
| Mesh/store          | Exact closure/service install; raw ref rejection; live frame/closure/resume refusal; source route installs contract executor; home mapping; unmapped external ref; store metadata does not leak; duplicate/reordered delivery dedup. |

### 15.2 Frontend conformance

- **VQL:** per-def signature and visibility; positional named definitions; closure named actuals;
  explicit actuals in caller scope; defaults in callee scope; free captures and escaping closures;
  recursive depth; `pure` without authority; `weave` frame ineligibility; session generation
  dependency; contract executor missing refusal; `std:vql` Add/Compare oracle suites.
- **VPL:** non-contiguous/reversed/bounded/enclosed/ragged views; empty-rank clearing; dependency
  relocation; no flattening or padding; `sys:array` exact dependency.
- **VAgent:** direct-head member/dynamic calls; `$owner` callee prologue; lineage 4 refusal; static
  capture closure; source-catalog categories/aliases; graft/learn/spawn grants; P16 generic
  checkpoint seam; replay recipe includes non-message inputs.
- **Vicon:** zero/many/exhausted/failed/cancelled generator outcomes; cut/commit; bounded resume
  state; recursive procedure refusal; live resume export refusal; `until` explicit barrier.
- **Vprolog:** same functor/different arity; clause order; snapshot vs logical-update view;
  no-solution vs missing predicate; cut; unauthorized cross-module retract.
- **VLACE:** qualified/aliased/selective imports; prelude as dependency; missing validator; closure
  captures; thunk generation cache; `IO` denial; tail-mode refusal; no compile-time type-system
  leakage into core.
- **Vlog:** `std:logic` shared predicate keys and unification behavior across Vprolog, VAgent, and
  Vicon; no frontend-private duplicate solver/registry.

### 15.3 Anti-overfitting fixtures

The suite includes at least these cross-module programs:

1. a pure math module and a clock-using module loaded together, with only clock denied;
1. two modules defining different types both spelled `T`, connected by a gradual wrapper with
   correct blame;
1. one resource-like native fixture (trusted test only) moved through two modules, with failure and
   cancellation racing and exactly-once release;
1. a staged/compile-time fixture whose generated module is rebuilt twice from pinned inputs and
   whose artifact contains no compile-arena reference;
1. a VPL ragged/transposed view passed through two separately compiled modules;
1. `append/2` and `append/3` imported together, while a generator is abandoned after two items;
1. a module v1 generator and actor kept alive across publication of v2, with forced migration
   failure;
1. the same module closure executed on two workers with different home/dimension ordinals and
   duplicate/reordered deliveries;
1. a plugin corpus containing malformed references, unknown required extensions, invalid control
   targets, oversized descriptors, cycles, and forbidden services; and
1. a replay trace with deadlines, effect failure/retry, hard-failure recovery, and reclamation,
   replayed with external bindings disabled.

## 16. Required implementation versus reserved extension points

The distinction is intentional: the ABI must not overfit the wildcard scenarios, and it must not
pretend to implement them.

| Area                 | Required for ABI 1.0 / funded migration                                                 | Reserved, not implemented by this proposal                                                  |
| -------------------- | --------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------- |
| Module identity      | Canonical manifest, exact `ModuleId`, exact dependency pins, lock-ready resolver        | Global decentralized name registry and transparent version-range solving at runtime         |
| ABI boundary         | C++23 source ABI, opaque handles, canonical serialization                               | Stable C binary ABI and in-process untrusted native plugins                                 |
| Values               | Scalars, text/bytes, direct cells, `CellReference`, `Absent`, streams, callables, views | `ResourceHandle` with linear ownership, portable continuations, arbitrary external pointers |
| Calls                | Inline templates, frame routines, direct fragments, bounded streams, normal call        | `kTailCall`, portable generators, cross-context shared cursors                              |
| Types/effects        | Namespaced payloads and required validator services; grant/service mechanism            | Universal proof format, effect rows, cross-language handlers, gradual protocol              |
| Determinism          | Fingerprint, injected host boundary, trace events, first-divergence detection           | Whole-mesh deterministic scheduling and omniscient time travel                              |
| Lifecycle            | Verify/link/publish/instantiate/init/drain/unload, generation retention                 | Transparent migration of arbitrary closures/generators/proofs/native state                  |
| Distribution         | Exact mesh closure install, portable values, actor request ids, stable merge keys       | General remote spawn, actor state migration, multi-node transport completion                |
| Security             | Default-deny grants, Vortex sandbox, per-instance quotas, trusted-native descriptor     | OS/process native sandbox, formal verification, cross-tenant transparent sharing            |
| Observability        | Stable read-only events, source maps, redaction, semantic digest service                | A full debugger UI and cross-language omniscient replay                                     |
| Incremental/reactive | Generation-aware roots/cache keys and atomic invalidation                               | `SubscriptionHandle`, cross-language dataflow scheduler, minimality proofs                  |
| Staging/macros       | Compile-time usage distinction and no-arena-leak invariant                              | Cross-language macro execution and arbitrary runtime code generation                        |
| VqlAdd/Compare       | `std:scalar`, `std:vql`, inline extraction with semantic/performance gates              | A general user-extensible optimizer or a universal scalar type theory                       |

Reserved extension ids are strings in the manifest's required/optional extension list. A runtime
that does not implement one refuses a module that requires it. A frontend may not use a reserved bit
or call mode and expect it to work.

## 17. Rejected alternatives

1. **A bigger name-plus-entry table.** It cannot express VQL presence/captures, VAgent fragments,
   VPL views, Vicon generators, or Prolog arity. Keeping it would force every frontend to keep its
   private side channel.
1. **A new universal module language or type system.** VQL's contract types, VAgent's nominal types,
   VLACE's HM schemes, and VPL's arrays have different semantics. Core owns validation hooks, not a
   fake union type theory.
1. **A stable in-process C plugin ABI first.** It would make native crashes, unload races, and
   untrusted code an ABI promise. The source ABI is enough for in-tree frontends; native/process
   isolation can follow with real requirements.
1. **A global VM/current-arena pointer and reentrant `VortexStdLib::call`.** This would make host
   callbacks, contract executors, and native code mutate an active cursor/choice/guard state. An
   explicit broker and independent contexts are required.
1. **Export everything reachable in the arena.** It leaks store metadata, scratch cells, unrelated
   home content, and accidental dependencies. Declared roots plus typed closure are the boundary.
1. **Serialize raw `CellRef`s, frames, or live streams.** They are context/epoch-local and cannot be
   made portable by adding a version field. Promotion and explicit portable values are the only
   route.
1. **One fuel scalar for all resources.** It hides memory, depth, host-call, stream, and effect
   exhaustion and makes multitenancy non-deterministic. The budget vector is required.
1. **Replace VqlAdd/VqlCompare with generic `Add`/`Eq`/`Lt`.** Their coercion, accepted forms,
   memoization, VAgent policy, and exactness differ. This is a semantic regression disguised as
   cleanup.
1. **Keep VQL policy in core under a neutral name.** Renaming `VqlAdd` to `ExactAdd` or leaving
   `equalByValue` as an undocumented VQL clone does not complete the extraction. VQL policy belongs
   in `std:vql`; shared shape/path equality must be named and tested as its own contract.
1. **Preserve every old accepted shape with a shim.** The owner rejected this. New descriptors,
   emitters, and VM acceptance agree; old incorrect forms are refused, not translated.
1. **Implement every wildcard language feature now.** Tail calls, linear resources, distributed
   migration, whole-mesh replay, and cross-language macros have different costs and semantics. The
   ABI reserves the mechanisms and requires typed refusals.
1. **Runtime “latest version” resolution or dependency cycles.** They make initialization and replay
   non-reproducible. A compiler/lock step resolves exact ids and v1 dependencies form a DAG.
1. **Flatten VPL views, logic predicates, or streams into generic vectors/functions.** That loses
   axes, dependencies, arity, clause order, suspension, and cut. Symbol kinds preserve them.

## 18. Open questions for the owner

These are the decisions the proposal does not claim to settle. Each has a recommended default.

1. **Is the raw-scalar primitive roster worth its cost?** The design recommends 111–118 plus inline
   extraction for VqlAdd, with a benchmark gate. If the measured slowdown or work-accounting change
   is unacceptable, the recommended fallback is to keep 58/65 as documented VQL extension opcodes.
1. **When are 58/65 retired?** The design retires each after its replacement passes and old stores
   are regenerated under the pre-production ruling. If the owner wants historical correct programs
   to remain executable longer, keep their existing bodies until a separate retirement card, not as
   accepted aliases of the new routines.
1. **Is `TargetValueEquals` an acceptable shared shape/path contract?** The recommended answer is
   yes, with explicit tests of its differences from VQL comparison. The alternative is a
   VQL-installed shape/path equality service, which costs more machinery and delays VqlCompare.
1. **Are source-level VQL/VPL imports funded in this workstream?** The recommended first delivery is
   compiler-resolved `std:vql` plus per-def/view exports. User-facing import syntax can follow
   without changing the ABI. VAgent and VLACE already have syntax and should be the first source
   resolver clients.
1. **What is the default capability policy for REPLs and headless tools?** The recommended default
   is local store read/write for the current store, no network/native/actor-spawn, and explicit
   flags/settings for each additional grant. `make test` must never need a real home store.
1. **May a module package bundle primedia/permascroll content?** The recommended default is no:
   record publication bindings and refuse missing content. A separate explicit export bundle is a
   publication feature requiring its own integrity/privacy rules.
1. **What namespace governance applies to `std:` and `sys:`?** The recommendation is that core owns
   those prefixes and a frontend cannot self-publish into them without the corresponding installer
   authority. Other prefixes are host/organization policy.
1. **How much replay retention is acceptable?** The recommendation is opt-in traces with explicit
   redaction/retention, never automatic writes into visited documents. Whole-mesh replay remains out
   of scope until actor scheduling and transport are settled.
1. **Does VLACE require proper tail calls for its accepted language contract?** If yes, `kTailCall`
   must be funded before VLACE claims it. Otherwise VLACE keeps its current recursion strategy and
   reports its depth limits. The ABI must not silently pretend ordinary recursion is tail recursion.
1. **How are links involving an Absent cell promoted?** This is the existing G9 owner query and it
   remains a prerequisite for final value-promotion rules. The recommended interim behavior is the
   approved “Absent result promotes to no cell and no link” rule; do not invent a new link encoding.
1. **Which hot-upgrade migrations are allowed by default?** The recommendation is restart-only for
   generators and actors until a frontend supplies a validator; routines with no mutable state may
   switch generation immediately after atomic publication.
1. **Who signs modules, and what is the trust root?** Content ids provide integrity, not trust. The
   recommendation is to reuse existing publication/provenance identities and require host policy for
   third-party modules; a public web-of-trust design is out of scope.

## 19. Change history

- 2026-12-12: initial proposal at `0233172f251d79fabdefc3f63791d2ac123bb708`; documentation only.
