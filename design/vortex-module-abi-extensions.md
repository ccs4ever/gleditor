# Vortex module ABI: the extension designs

Version: **revision 2**, 2026-12-14 (revision 1 plus the consumer card OAF-40 and a revised §10; see
§17). This is the design round that the owner scheduled on 2026-12-14 for the reserved extensions of
[`vortex-module-abi.md`](vortex-module-abi.md) (the core document, revision 10, §17). Inline
templates are specified in [`vortex-vql-scalar-extraction.md`](vortex-vql-scalar-extraction.md) (the
extraction document) and are summarized here only where this round changes them.

Status: the design round changed no source, format, fixture, build, or test, and no claim in the
design text was executed: the round had no build slot. A claim about the code was checked by reading
it, with the file and line given; a claim about behavior that only a run can settle is marked
"argued, not run" and has a test in the card that settles it. On 2026-12-14 the owner approved every
register entry below (`PR-25` to `PR-30`, PR-30 being the optional wire change) and accepted E-Q1,
the foundation card. **OAF-34, OAF-35, OAF-19, OAF-37, OAF-36, and both steps of OAF-25 have
landed** (§3.7, §4.8, §5.7, §6.7, §8.8, §11), and §3, §4, §5, §6, §8, and §11 now describe the code
and not the design; the other cards stay "designed" until each lands, in the order of §12.1, one
opcode-row card at a time.

Revision 2 (the consumer card OAF-40) adds `PR-31` and `PR-32`, which are pending the owner. OAF-25
step 2 (the VLACE lowering, §8.7's "VLACE (step 2)" row and §8.8) landed after revision 2 was
written; it needed no register entry and no VM change, as the design said, but found and fixed one
gap the design did not foresee, recorded in §8.8.

A section number written `§n` names this document. A section of the core document is written
`core §n`, and of the extraction document `extraction §n`. Register entries (`PR-n`), cards
(`OAF-n`), and open questions (`U-Q<k>`) keep the core document's numbers; this document's own open
questions are `E-Q<k>` (§14). Paths are abbreviated as in the core document: `X/` for
`apps/common/xanadu/`, `V/` for `X/vortex/`, `Z/` for `X/zigzag/`, and `U/` for `apps/common/ui/`.
The evidence tree is `origin/feature/vql-completion` at `b02e807d` (worktree `cardEXTD`). Line
numbers drift; the card that implements an entry re-checks them.

## 1. Summary

Eight extensions and one foundation card. The foundation, OAF-34, is not on the owner's list. It is
here because the extensions share three small needs (a runtime that can accept a required extension,
an opcode row that can say which extension or service it needs, and a producer for a module-level
payload block), and because reading the code for this round found defects in those gates that the
extensions would otherwise hit (§2, E-Q1).

| Extension              | Card   | Size | First consumer                                                                                                 | Register entries        | Depends on             |
| ---------------------- | ------ | ---- | -------------------------------------------------------------------------------------------------------------- | ----------------------- | ---------------------- |
| (foundation)           | OAF-34 | S    | Every card below; its own tests run on the existing module suites                                              | PR-25                   | OAF-11 (landed)        |
| `ext.sandbox`          | OAF-35 | M    | Module-backed actor admission (`apps/vagent/main.cpp:192`); the sealed-artifact allowlist is the reference one | PR-26                   | OAF-34                 |
| `ext.capabilities`     | OAF-36 | M    | The same admission callback, for `Service` scopes only (§5)                                                    | none                    | OAF-34, OAF-35         |
| `ext.targets`          | OAF-37 | S    | `vortex.mesh-sealed`: the sealed mesh artifact, which exists today                                             | none                    | OAF-34, OAF-35         |
| `ext.compile-time`     | OAF-38 | M    | None yet for a module symbol; VAgent's `static` is the parity oracle                                           | none                    | OAF-34, OAF-35         |
| `ext.tail-call`        | OAF-25 | L    | VLACE (`count`-style recursion, refused at 512 frames today)                                                   | PR-27                   | OAF-12, OAF-34         |
| `ext.linked-calls`     | OAF-23 | XL   | VQL library exports called from a module; source-level VQL imports (OAF-23 step 2) do not exist yet            | PR-28; PR-30 optional   | OAF-15, OAF-34, OAF-35 |
| `ext.lazy`             | none   | XL   | VLACE, whose thunks it takes over (§18)                                                                        | none                    | OAF-23, OAF-34         |
| `ext.logic-update`     | OAF-39 | M    | OAF-40 (Vprolog `assertz` and `retract`), which lands first and is the oracle                                  | PR-29 (approved), PR-32 | OAF-34, OAF-35, OAF-40 |
| (consumer)             | OAF-40 | L    | Vprolog: `dynamic`, `assert`, `asserta`, `assertz`, `retract`, `retractall` (§10)                              | PR-31                   | OAF-34                 |
| `ext.inline-templates` | OAF-19 | M    | None yet; OAF-12b (conditional) would be first                                                                 | PR-16 (approved)        | OAF-12, OAF-34         |

Reading the table. "Size" is the card's own scope, not counting a consumer that does not exist yet.
OAF-39's size fell from L to M in revision 2, because the staged commit is withdrawn (§10.3). OAF-23
is XL because the owner's ruling puts source-level imports on it (core §15); its extension step
alone is L (§9.9). "Depends on" lists only the extension cards and the landed cards they need; §12
gives the order in which to land them and the pairs that conflict.

What the round could not do: two of the designs have no consumer in the tree. `ext.compile-time` has
none for the module-symbol form, and `ext.inline-templates` has none outside the conditional
OAF-12b. Each says so under "First consumer" and gives a verification path that does not invent one
(§12.2). `ext.logic-update` had none in revision 1, and that revision recommended holding it. The
owner ruled on 2026-12-14 that `assertz` and `retract` are needed (E-Q7), so revision 2 adds the
consumer card OAF-40 (designed in [`vprolog-dynamic-predicates.md`](vprolog-dynamic-predicates.md))
and makes OAF-39 its seam, landing after it. Designing the consumer showed that `LogicalUpdate`
*can* be built on the current logic lowering, through the relation read, and that revision 1's
staged `Transactional` view cannot serve Prolog (§10).

## 2. Findings

Reading the code for this round turned up the items below. Each is either corrected in the core
document or extraction document by this change, or assigned to a card here, or reported to the owner
because it lies outside the module ABI. None was fixed in source: this round writes documents only.

1. **The ABI range rule of core §7.11 is not enforced.** Core §7.11 says a runtime accepts a module
   when the ABI major is equal and the minor is at least `abi-min`. The descriptor reader decodes
   both rows into `ModuleInfo::abi` (`V/module_descriptor.cpp:305-312`), and nothing compares them:
   the only other reader of that member is a test (`tests/xuzz/module_descriptor_test.cpp:237`). A
   module that writes `abi-major` 9 loads. **Fixed by OAF-34** (§3.7), at `verifyAndLink` and
   `instantiate`; `finish` writes the ABI rows itself from `kAbiVersion`, so it has nothing to
   compare. Because every module writes `abi-min` from the runtime's current minor
   (`V/module_descriptor.cpp:945-948,1152-1155`) and the digest commits to it
   (`V/module_identity.cpp:345-346`), raising `kAbiVersion.minor` (`V/module_abi.hpp:50`) for an
   appended enumerator would change the `ModuleId` of every module built afterwards. §3.3 therefore
   does not raise it: an extension id is the version gate, and no extension in this round appends to
   a core enumerator without one.
1. **"Refused by name" (core §17) does not hold once an extension appends an enumerator.**
   `verifyAndLink` decodes the whole module with `readModuleInfo` (`V/module_runtime.cpp:3939`)
   before it reads the extension list (`:3946-3951`), and the decoder range-checks every enumerator
   (`V/module_descriptor.cpp:424-468`). A module that uses `SymbolKind` 10 and requires its
   extension is `Malformed{MalformedDescriptor}` on a runtime without the extension, not
   `Unsupported` with an `ExtensionDetail`. **Fixed by OAF-34**: `verifyAndLink` and `instantiate`
   read the ABI and extension records (`readModuleGate`) before `readModuleInfo`.
1. **A module-level payload block has no producer.** Core §6.2 and §6.4 describe `+d.module.payload`
   on `M`, and the closure walk takes that chain as a root (`V/module_identity.cpp:420-426`). But
   `ModuleBuilder` offers only `Export::payloads` (`V/module_builder.hpp:88-102`), the writer's
   `payloads()` takes a symbol (`V/module_descriptor.cpp:893-914`), and `readModuleInfo` reads
   payloads only per export (`:539`). Three extensions here (`ext.capabilities`, `ext.targets`, and
   the optional provenance record of `ext.compile-time`) need a module-level block. Assigned to
   OAF-34 (`ModuleBuilder::addPayload`, `ModuleInfo::payloads`); both files are `module_*` new code,
   so no register entry. **Fixed by OAF-34.**
1. **The `ext.*` table of core §17 names the wrong files for four extensions.** It lists
   `V/mesh_actor.*` for `ext.capabilities`, `Z/arena_manifold.*` for `ext.linked-calls`, and
   `Z/arena_manifold.*` and `Z/vlog.*` for `ext.logic-update`, and a `CallMode::Tail` for
   `ext.tail-call`. §5 shows `ext.capabilities` needs no existing file, §9 shows `ext.linked-calls`
   needs the VM and the opcode table and not the arena, §10 puts the logic update channel in the VM
   and the context, and §8 shows tail position is a property of compiled code, so `CallRequest`
   gains no mode. The table is corrected (core §17).
1. **Extraction §3 is stale after OAF-2 and OAF-3.** It cites the `impure` field of `OpcodeInfo`
   (`V/opcode_table.hpp:249-252`) and `X/vagent/meta.cpp:154`; OAF-2 removed the field, and VAgent's
   test is now `vagentImpure` in `X/vagent/opcode_policy.hpp`, read at `X/vagent/meta.cpp:158`. It
   says `Cut` accepts zero inputs (`V/opcode_table.hpp:937-948`); OAF-3 made `Cut` take exactly one
   input (`V/opcode_table.hpp:851-860`). Its line citations for `Return`, `Fail`, `Cut`, `Assert`,
   and `IsAbsent` are about 130 lines out. The exclusion list it gives is still right, and nine rows
   (not seven) carry `sourceMutatingFrom`: `Link`, `Break`, `New`, `Value`, `Splice`, `Clone`,
   `MaskLinks`, `FieldSet`, and `ApplyShape`. Corrected in extraction §3.
1. **The identity layer's revocation handler does not verify its record.** `IdentityPeerPlugin`
   decodes a `DeviceRevocationBroadcast` and calls `handleIncomingDeviceRevocation`
   (`X/identity/identity_network_controller.cpp:575-584`), which quarantines the device key and
   gossips the record to every connected peer (`:1112-1119`) without checking the master signature.
   `StandardCryptoEngine::verifyDeviceRevocation` exists
   (`X/identity/standard_crypto_engine.cpp:414`) and its only caller is a test
   (`tests/xuzz/standard_crypto_engine_test.cpp:154`). This is outside the module ABI and is not
   fixed here; it matters because §9.4 models module revocation on that broadcast and verifies the
   signature before it accepts a record. Reported to the owner (E-Q14).
1. **`PinHistorical` is not marked `readsHostState`.** It maps run-time cells through an attached
   historical space fold the host supplies (`V/vortex_streams.cpp:679-707`), but its row sets only
   `stream` (`V/opcode_table.hpp`, ordinal 91). A profile derived from the `readsHostState` flag
   would admit it. §4.3 therefore makes the sandbox profile an explicit, golden-pinned allowlist
   with default deny for new rows, and uses the flags only as a cross-check.
1. **VLACE's design says proper tail calls are normative; its lowering has none.** The VLACE
   language design (`design/vlace-functional-language.md` §6.7) says a tail application lowers to a
   frame-reusing call. The lowering emits `ApplyClosure` for every application
   (`X/vlace/lower_kernel.cpp:111-124,1044-1052`), has no tail-position analysis, and caps recursion
   at 512 frames (`X/vlace/lower_context.hpp:51`, `X/vlace/run_vm.cpp:92`); the test
   `RecursionDeeperThanTheFrameBudgetIsRefusedCleanly` pins `count 100000` as `BudgetExhausted`
   (`tests/xuzz/vlace_lower_kernel_test.cpp:269-277`). The core document's U-Q11 default ("VLACE
   keeps its recursion strategy") describes the code correctly. The VLACE design text is not edited
   here (E-Q9).
1. **Core §6.7 cites a stale line for the opcode decode.** It places the VM's decode of an in-range
   Int64 as an opcode at `V/vortex_vm.cpp:564-575`; the code is `getOpcodeKind` at
   `V/vortex_vm.cpp:491-500`, and `opcodeKindAt` is at `V/opcode_table.hpp:1550`, not `:1686`. The
   fact is unchanged and §4 depends on it. Corrected in core §6.7.

## 3. The shared foundation: OAF-34

### 3.1 Purpose

Give every extension the same three things, once: a way for a host to say which extensions its
runtime implements; a way for an opcode row to say which extension or service it needs; and the
acceptance rule that core §7.11 already states. Without them each extension card would edit the same
two refusal sites in `V/module_runtime.cpp` and the same table, and would collide.

First consumer: every other card in this document. Its own verification runs on landed suites
(§3.6).

### 3.2 ABI surface

As landed. `ext.*` ids are plain strings; the registry and the checks are in the new files
`V/module_extensions.{hpp,cpp}` (producer-internal, because they name `CellRef`).

```cpp
// module_abi.hpp: the registry of implemented extensions.
class Runtime {
public:
  // Marks @p id as implemented. Like registerPayloadSchema, it is called before any context is
  // created; an extension card's installer calls it, and nothing else does. std::invalid_argument
  // for an empty id, which no module record names.
  Runtime *enableExtension(std::string id);
  [[nodiscard]] bool hasExtension(std::string_view id) const noexcept;
};

// A module-level payload block: producer and consumer halves.
class ModuleBuilder { Result<void> addPayload(const PayloadBlock &); /* ...existing... */ };
struct ModuleInfo { /* ...existing... */ std::vector<PayloadInfo> payloads; };  // appended

// FaultDetail gains one alternative, so an ABI refusal is typed and not text:
struct AbiDetail { AbiVersion required; AbiVersion have; };  // Unsupported: the module's range, ours
```

```cpp
// module_extensions.hpp (new): the registry and the checks, free functions over plain data.
class ExtensionRegistry { void enable(std::string); bool has(std::string_view) const; };  // locked
Fault unsupportedExtension(std::string id, const std::string &message);
std::optional<Fault> checkAbiRange(const AbiVersion &module, const std::string &path,
                                   const AbiVersion &have = kAbiVersion);
std::optional<Fault> checkExtensions(std::span<const ExtensionRequirement>, const std::string &path,
                                     const ExtensionRegistry &);
struct OpRow { CellRef op; std::optional<std::int64_t> ordinal; };
using RowLookup = std::function<const OpcodeInfo *(std::int64_t)>;   // the table, or a test's rows
std::optional<Fault> checkOpcodeRows(std::span<const OpRow>, const std::string &path,
                                     std::span<const ExtensionRequirement>,
                                     std::span<const ServiceRequirement>,
                                     const RowLookup & = tableRow);
// module_descriptor.hpp: the two records a runtime must read first.
struct ModuleGate { AbiVersion abi; std::vector<ExtensionRequirement> extensions; };
Result<ModuleGate> readModuleGate(const VortexVM &, const ModuleDimensions &, CellRef module);
```

The registry is a member of `Runtime::Shared` (`V/module_runtime.cpp`), so every context of a
runtime sees it, including one created before an id was enabled. A later card that needs "is
extension X on" at `instantiate` calls `impl.shared->extensions.has(id)` and refuses with
`unsupportedExtension`; that is the hook OAF-35 uses for `ext.sandbox` (§4.2).

The opcode table (PR-25, `V/opcode_table.hpp`) gains two fields on `OpcodeInfo`, both
`std::string_view` and empty by default, appended after `captureRefusal`:

```cpp
std::string_view extension;       // "ext.tail-call": a module holding this row must require it
std::string_view requiresService; // "vql.contract-executor": a service the row reaches when it runs
```

No row sets either in OAF-34. `kFirstExtensionOrdinal` is 111, the count when OAF-34 landed
(ordinals 0 to 110), and a `static_assert` over `opcodeTable` (the constexpr function
`extensionRowsAreAppended`, which a test also runs over a synthetic table that breaks the rule) says
no row below it names an extension, so an extension row can only be appended. A second
`static_assert` says the table never shrinks below 111. OAF-35 sets `requiresService` on the two
`Family::Contract` rows (`V/opcode_table.hpp:875,885`); the rows of the other cards set `extension`.

Behavior, all in new code:

- **Acceptance of a required extension.** The sites that refused every required extension with "core
  has none" refuse only an extension the runtime has not enabled, by `checkExtensions`: `finish`
  (from the builder's list, before any cell is written), `verifyAndLink`, and `instantiate`. An
  optional extension a runtime lacks stays ignored (core §7.11). The refusal keeps its form:
  `Unsupported` with an `ExtensionDetail`. `instantiate` is a third site that the first design did
  not name: a module in a `ContextBase` (a store mounted as a base) reaches a context with no
  `finish` or `verifyAndLink`, and the service records are already checked there, so an extension
  gate that skipped it would have a bypass.
- **Records first.** `verifyAndLink` and `instantiate` call `readModuleGate` and check it before
  `readModuleInfo` (finding 2), so a module that uses an extension's enumerator is refused by the
  extension's name on a runtime without it. In `verifyAndLink` the package's cells are already
  imported into the arena at that point (the closure and its id are verified there first), as they
  are for every later refusal such as a missing dependency; the refusal publishes nothing.
- **The ABI range.** `verifyAndLink` and `instantiate` compare `abi` with `kAbiVersion` after the
  gate read and before the extension list: a different major, or an `abi-min` above the runtime's
  minor, is `Unsupported` with an `AbiDetail`. A negative or oversized `abi` row is
  `Malformed{MalformedDescriptor}`, not a range. `finish` does not compare: its builder writes the
  ABI rows from `kAbiVersion` itself, so the check would be dead code there (the first design listed
  `finish`).
- **Opcode rows against the module.** Where `finish` and `verifyAndLink` check that each op of the
  enumeration is an opcode of the table, `checkOpcodeRows` also checks each row's `extension` and
  `requiresService`. A row with an `extension` the module does not list as **required** is
  `Malformed{MalformedDescriptor}` naming the op, the row, and the extension; a row with a
  `requiresService` the module does not list as a required service is the same refusal. A module
  that lists an extension or service it holds no row of is fine (an extension may also be a payload
  or an enumerator). `instantiate` does not run this check: a base-resident module's ops are the
  host's own, and OAF-35's profile check covers that site.
- **The module-level payload block.** `addPayload` refuses an empty namespace, a root outside the
  source arena, and a second block of one namespace (`Malformed{MalformedDescriptor}`), and writes
  the blocks in order of namespace, so the id does not depend on the order they were added in. The
  reader and `ModuleInfo::payloads` share one routine with the per-export blocks. A **required**
  module-level block whose namespace has no registered schema, or a lower version, is refused
  `Unsupported` with that namespace at `finish` and at `verifyAndLink`, as the export-level blocks
  are at `finish`.

### 3.3 Format and version impact

None persisted. `kModuleManifestFormat` stays 1 (`V/module_abi.hpp:53`), the ops format stays 8,
`kAbiVersion` stays `{1, 0}`, and no `ModuleId` changes. The rule for the rest of the round:

- **An extension id names one fixed surface, and is its own version.** An incompatible revision is a
  new id (`ext.sandbox.2`), never a bump of the id's meaning. The extension record has no version
  field today and gets none.
- **Appended enumerators and opcode ordinals do not raise the ABI minor.** They are reachable only
  through the extension that introduces them, and §3.2 makes a module that uses one declare it. The
  minor is for an enumerator a module could use without any extension, and none exists in this
  round. If the owner prefers a minor per extension, `abi-min` must first become a derived value
  (the least minor the module's content needs) and not the runtime's current minor, or every
  `ModuleId` changes at the first bump (finding 1, E-Q12).
- **New `d.module.*` dimension names are filed in one place.** `kModuleDimensionNames`
  (`V/module_descriptor.hpp`, 33 names) is read by the minting and by the lineage sweep
  (`X/vagent/lineage.cpp:160`), so appending a name there is a change to new code and needs no
  register entry. The extensions of this round add none beyond the two in §5.2.

### 3.4 Interaction with landed code

`Runtime::Shared` (`V/module_runtime.cpp`) holds the payload schemas under a mutex and the
`ExtensionRegistry`, which has its own lock. `Runtime::registerPayloadSchema` is the pattern for
`enableExtension`. The VAgent table builder iterates the opcode table (`X/vagent/meta.cpp:123-158`);
the two new fields are read by nobody there. `tests/xuzz/opcode_tables_agree_test.cpp` and
`tests/xuzz/vortex_mask_probe_wiring_test.cpp:82` (which uses `opcodeCount`) are the tests a new row
touches; OAF-34 adds no row. `Runtime::Shared::unknownRequiredPayload` is the one routine for the
required-schema check at `finish` and `verifyAndLink`.

**Found while landing, not fixed.** `verifyAndLink` never checked the *export-level* required
payload blocks against the registered schemas (`finish` does, and the comment at the site says it
runs "what finish checks"). A package whose export carries a required block of an unregistered
namespace therefore links. The card's rule is that nothing that loads today stops loading, so OAF-34
left it; it is a one-loop fix over `info->exports` with the existing helper, and it should land with
a card that already changes what a package may carry (OAF-36 reads a module-level block of the same
kind).

### 3.5 Threat model

None beyond the extension cards. The one security-relevant default is stated here so the other cards
can rely on it: **no extension is enabled unless the composition root enables it**, and a module
that requires an extension the root did not enable is refused by name. An extension that restricts
(the sandbox) is therefore never silently absent: a host that asks for a sandbox on a runtime
without it gets `Unsupported`, not an unconfined instance (§4.2).

### 3.6 Tests

`tests/xuzz/module_extension_test.cpp` (new), 36 cases in five suites. The package cases build a
module in an `Engine`, promote it to a store, package it, and call `verifyAndLink` on an
`AbiFixture`.

| Area            | Case (suite `.` name)                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                           |
| --------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Registry        | `ModuleExtensionRegistryTest`: nothing enabled by default and ids are exact (`ext.future.2` is another id); an empty id throws `std::invalid_argument`; the registry is shared by a runtime's contexts, including one created earlier, and not by another runtime.                                                                                                                                                                                                                                                                                              |
| Extension gate  | `ModuleExtensionGateTest`: `finish` and `verifyAndLink` refuse a required unknown extension by name and load after `enableExtension`; an enabled id does not accept another; an unknown optional extension is ignored at both; the first unavailable required id is the one named.                                                                                                                                                                                                                                                                              |
| Refused by name | `AModuleUsingAnAppendedEnumeratorIsRefusedByTheExtensionsName`: a package whose module has a `SymbolKind` of ordinal 10 and requires `ext.future` is `Unsupported` on a runtime without it. With the extension enabled the decode runs and the module is `Malformed`, which proves the order. Without naming it the module is `Malformed`. `readModuleGate` succeeds where `readModuleInfo` cannot.                                                                                                                                                             |
| Instantiate     | `InstantiateRefusesABaseResidentModule...`: a store mounted as a base holds a module that requires `ext.future`; `instantiate` is `Unsupported` until the runtime enables it.                                                                                                                                                                                                                                                                                                                                                                                   |
| ABI range       | `ModuleAbiRangeTest`: the rule over a table of ranges and a `have` of `{1, 3}`; a package with `abi-major` 2, and one with `abi-min` 1 on a `{1, 0}` runtime, are each `Unsupported` with an `AbiDetail`; a negative row is `Malformed`; the range is checked before the extension list; a module of this range loads with its id. The package's ABI rows and id row are rewritten by the test, because the builder writes only `kAbiVersion`.                                                                                                                  |
| Opcode metadata | `ModuleOpcodeRowTest`: a synthetic row table (the function takes the lookup) refuses a row with an unlisted, optional-only, or other extension and a row with an unlisted or optional-only service, naming op, row and id; both fields on one row need both listed; an unused listing is fine; an ordinal the table lacks or a cell with no Int64 is `Malformed`. The real table accepts every row with nothing listed, and `extensionRowsAreAppended` holds for it and fails for a synthetic table that breaks the rule.                                       |
| Payload         | `ModuleModulePayloadTest`: a block round-trips through `addPayload`, `readModuleInfo`, the closure digest (the id changes), `finish` and `inspect`, and a `.xuzzpkg` package keeps it and the id; a module without a block keeps the id it always had; insertion order does not change the id; the builder refuses an empty namespace, a root outside the arena, and a second block of one namespace; a required block with no schema (or an older one) is `Unsupported` with its namespace at `finish` and at `verifyAndLink`, and an optional one is ignored. |
| Identity        | Every existing installer id and module fixture id is unchanged: `ModuleInstallerTest`, `ModuleIdentityTest`, and the package fixtures pass unedited.                                                                                                                                                                                                                                                                                                                                                                                                            |

### 3.7 Card

**OAF-34: extension gate (S). Status: landed fe3ff742.** Depends on OAF-11 (landed). Files:
`V/module_abi.hpp`, `V/module_builder.hpp`, `V/module_descriptor.{hpp,cpp}` (`readModuleGate`, the
module-level payload write and read), `V/module_extensions.{hpp,cpp}` (new), `V/module_runtime.cpp`
(`finish`, `verifyAndLink`, `instantiate`, `Runtime::Shared`, `enableExtension`),
`V/opcode_table.hpp` (PR-25), `tests/xuzz/module_extension_test.cpp` (new). Edge behavior: nothing
that loads today stops loading, and nothing persisted changed: `kModuleManifestFormat` is 1, the ops
format is 8, `kAbiVersion` is `{1, 0}`, no `ModuleId` or fixture moved, and no fixture was
regenerated.

What the next card needs. OAF-35 enables its id with `Runtime::enableExtension("ext.sandbox")` and
refuses a sandbox request without it through `impl.shared->extensions` and `unsupportedExtension`
(§4.2); it sets `requiresService` on the two `Family::Contract` rows, and
`ModuleOpcodeRowTest.TheRealTableAcceptsEveryCoreRowWithNothingListed` skips a row that names one,
so that test needs no edit. A card that appends an opcode row sets `extension` on it (the row
ordinal must be at least `kFirstExtensionOrdinal`, or the build fails) and lists the extension as
required in the modules that hold the row; `finish` and `verifyAndLink` then refuse a module that
holds the row without it.

## 4. `ext.sandbox` (OAF-35)

### 4.1 Purpose and first consumer

Let a host run a module it does not control with three bounds that the core tier lacks: which
opcodes may execute, which services the instance may reach, and how much the instance may spend over
its whole life.

First consumer: module-backed actor admission. The authorizer in `apps/vagent/main.cpp:192-205`
grants every spawn the same numbers (a million instructions and cells, one hour, `immutable`); with
the sandbox the host's callback picks a profile per `ModuleId`. The reference profile already
exists: the sealed mesh artifact admits exactly the rows whose `meshRunnable` flag is set
(`pureOpcode`, `V/mesh_evaluator.cpp:121`; the check, `:151-160`), 64 of the 111 rows. `Sealed`
admits 62 of them, because the two contract rows now name a service (§4.3), and a test pins that
relation (§4.7).

### 4.2 ABI surface

As landed. The enumerators and structs are in `module_abi.hpp`. The profile predicate, the
per-instance state, the checks, and the quota arithmetic are in the new `V/module_sandbox.{hpp,cpp}`
(producer-internal, because it names `CellRef`).

```cpp
// module_abi.hpp. Append-only enumerators, as core §6.2.
enum class OpcodeProfile : std::uint8_t { Sealed, Isolated, Full };

struct SandboxProfile {
  OpcodeProfile opcodes{OpcodeProfile::Isolated};
  std::vector<std::string> services;  // a row that names requiresService runs only if listed
  BudgetLimit lifetime;               // spent across every call of the instance; empty: unbounded
};
struct InstanceOptions { BudgetLimit budget; std::optional<SandboxProfile> sandbox; };  // appended
// RefusalReason gains OpcodeForbidden and ServiceForbidden; OAF-36 adds ScopeNotEnforced and
// NotAttenuated. vortex_core.hpp: ExecutionResult::unregisteredOpcode. vortex_vm.hpp:
// VortexVM::setStrictOpcodes(bool) and strictOpcodes() (PR-26).

// module_sandbox.hpp
inline constexpr std::string_view kSandboxExtension = "ext.sandbox";
IsolatedDecision isolatedDecision(OpcodeKind) noexcept;            // the golden file's rule
std::optional<RowDenial> rowDenial(const OpcodeInfo &, OpcodeProfile,
                                   std::span<const std::string> services,
                                   const ExtensionRegistry &);     // the one opcode-set predicate
Result<std::vector<std::string>>                                   // the services the rows reach
checkOpcodeProfile(std::span<const OpRow>, const std::string &path, const SandboxProfile &,
                   const ExtensionRegistry &, const RowLookup & = tableRow);
struct SandboxState { SandboxProfile profile; std::vector<std::string> used; BudgetLimit remainder; };
std::optional<Fault> checkServices(const SandboxState &);          // ServiceForbidden
std::optional<Fault> spentQuota(const SandboxState &);             // Budget, "instance quota"
// narrower, spendQuota, quotaBound, noteQuota: the arithmetic that arm and restore use.
```

- `ext.sandbox` is a runtime feature. A module does not name it, because a module cannot enforce its
  own confinement. A host enables it with `runtime.enableExtension("ext.sandbox")` and no
  composition root in the tree does yet. A host that sets `InstanceOptions::sandbox` on a runtime
  that has not enabled it gets `Unsupported` with `ExtensionDetail{"ext.sandbox"}` from
  `instantiate`, checked before the module set is read, and never an unconfined instance.
- **At `instantiate`** `Context::Impl::checkSandboxClosure` walks the dependency closure from the
  root before any image import or initializer runs, so a refusal leaves nothing imported. For each
  module it reads the gate and the module info, checks every op of the enumeration with
  `checkOpcodeProfile`, and adds the services the rows reach (`requiresService`) to
  `SandboxState::used`. The first violation is `Refused{OpcodeForbidden}` or
  `Refused{ServiceForbidden}`, and its message names the module, the op's position in its
  enumeration and cell, the row's identifier and ordinal, and the profile. A cell that holds no
  ordinal of the table is `OpcodeForbidden`: a profile cannot admit what it cannot classify. Only
  when every module passes does it register the enumerations with `registerProgramOps`, because
  strict decoding runs only registered ops and a base-resident module's shared code was never
  imported by this context. An installer module is skipped: its ops are the stdlib's, minted and
  registered by trusted code.
- **The state is shared.** One `SandboxState` is attached to every `InstanceBody` of the root's
  closure, and each `CallableRecord` that `bind`, `run`, `query`, and `createCallable` make copies
  the pointer, because the shared code of a frame or closure has no body to find it through.
- **At every call** `sandboxRefusal` runs before `arm` (the service check, then the spent-quota
  check), so a call that cannot start returns `Failed` with nothing run and the context untouched.
  `arm` then takes the smaller of the request, the scope's remainder, the root allowance (core
  §7.8), and the instance's remainder, and turns **strict opcode decoding** on; `restore` puts the
  switch back to what `arm` found and subtracts the call's `Usage` from the remainder. Under strict
  decoding a step whose cursor cell is not a registered opcode fails, `faultOfResult` reports it as
  `Refused{OpcodeForbidden}`, and the call's blame is the callee's. The arming sites are `invoke`
  (wing and host callees, and initializers), `runTrampoline` (frame, closure, fragment, `run`, and
  `createCallable`), `pull` (so every pull re-arms), `query` (the lowering, which mints cells and
  runs no VM code), and `readExport` (the cell copy). A call with no sandbox turns nothing on.
  `instantiate`'s own image imports run before the state exists and are not charged.
- **The quota** is a `BudgetLimit` of the minimum of each dimension. A call that finds a dimension
  at zero is `Failed{Budget}` naming it, and a call stopped by one is attributed to the quota
  (`noteQuota` prefixes "instance quota: ") when the fault names a dimension on which the quota was
  no larger than the allowance the call would otherwise have had. A tie counts as the quota. A
  Budget fault that names no dimension is not attributed. The cells dimension counts cells minted,
  not live, because a scope's cells are truncated at its end. The activation depth in `lifetime` is
  a cap on each call and is not spent. A live-cell and peak quota is `ext.budget-extra`, which stays
  reserved.

### 4.3 The profiles

| Profile    | A row is allowed when                                                                                         | Meant for                                                                                      |
| ---------- | ------------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------- |
| `Sealed`   | `meshRunnable`, and `extension` and `requiresService` are empty                                               | Code that must be sealable: the mesh allowlist less the two contract rows (62 of 64), pinned.  |
| `Isolated` | Listed `allow` in the golden file `tests/samples/vortex/sandbox_isolated.txt`                                 | Code that may call, loop, backtrack, and build its own cells, and reads nothing from the host. |
| `Full`     | Every row whose `requiresService` is empty or listed in `services`; a row with an `extension` only if enabled | A host that wants capability grants (§5) and the quota but no opcode restriction.              |

The `Isolated` list is a file, not a rule, for two reasons found in the code. A rule over the flags
misses `PinHistorical`, which reads a host-supplied space fold and sets only `stream`
(`V/vortex_streams.cpp:679-707`; finding 7). And a rule would admit a newly appended row by default.
The file has one line per row, `<ordinal> <Identifier> allow|deny <reason>`, and the reasons are
`host-state`, `control-target`, `host-space`, and `runtime-head` for a deny, and `core` or `service`
for an allow. As landed it admitted 92 rows and denied 19 (OAF-25 later appended two rows, both
`allow core`, so the file now has 113 lines, 94 allowed and 19 denied): the 15 rows with
`readsHostState` (ordinals 80, 86 to 88, 97 to 103, and 106 to 109), `JumpIndirect` (a control
target read at run time), `PinHistorical`, and `RunCall` and `RunResume` (their head is an operand
that may be chosen at run time, `OpcodeInfo::headOperand`). The two contract rows are
`allow service`: admitted when the profile lists `vql.contract-executor`. `HostRequest` (the runtime
design's §3.4) is denied as `host-state`. Under `Full` it needs the service it names listed as
`host.<name>`, so a host can let a module print (`host.output`) and not read; a request whose
service is not a constant text is refused. The VM holds the same list while the call runs
(`setAllowedHostServices`), since a program could write another name over its own text.

**Two places hold the list.** Production code cannot read a file under `tests/`, so
`isolatedDecision()` in `V/module_sandbox.cpp` is a constexpr table of the same lines (111 when
OAF-35 landed, 113 now), and the file is the reviewed copy with no reader outside the test.
`SandboxGoldenTest` compares the two line by line against the opcode table: a row of the table with
no line, a line that names no row, a different decision or reason, an `allow` row with
`readsHostState`, a `viaReference` control target, or a `headOperand`, and an `isolatedDecision`
that answers `unclassified` for a real row each fail it. Whoever appends an opcode row therefore
edits the file and the table in the same change, and until they do the row is denied. The file's
header says so. The owner reviews the admitted set; the 92 rows are in the file with their reasons.

### 4.4 Interaction with landed code

- **Why the VM must hold a switch (PR-26).** The check at `instantiate` covers the ops a module
  enumerates, and cannot be the guarantee alone, because the VM decodes any Int64 cell in the opcode
  range as an opcode when it is not in `opcodeMap_` (`getOpcodeKind`, `V/vortex_vm.cpp:491-500`). A
  program can write an Int64 into a cell it owns with `Value`, link that cell into its own `+d.spin`
  chain with `Link`, and jump to it. No `verify` sees that. This is the same shape as the write scan
  of core §6.4: a static check is the diagnostic, the dynamic check is the guarantee. Run, not
  argued: `StrictOpcodesTest` has a program that writes 27 (`Nop`) into a cell it owns with an
  `Add`, and one that writes 80 (`CurrentTimestamp`) into a cell whose output wing was bound
  beforehand. Both run with strict decoding off and stop with it on, and
  `SandboxRuntimeTest.AForgedOpRunsWithoutASandbox...` does the same through a module's wing routine
  and an instance. The forged cell is made by an `Add` output writeback, which the write funnel does
  not refuse for an unregistered cell, and is linked into the chain at build time in the VM-level
  tests (the `Link` write itself is not needed to show the decode).
- **What strict decoding relies on.** Every op the trusted C++ makes goes through
  `VortexVM::mintOpcode` (`V/vortex_vm.cpp:459-466`), which registers it: the stdlib
  (`V/vortex_stdlib.cpp:58,282`), the logic lowering (`V/logic_compile_core.cpp:357`), and the call
  trampolines (`V/module_runtime.cpp:1414`). A module's own ops are registered by
  `registerProgramOps` from its enumeration (`V/module_runtime.cpp:3850`, `:3986`, and the image at
  `:2969`), which "reads a recorded enumeration, never a value scan" (`V/vortex_vm.cpp:285-296`). A
  registered op's kind is the map's, not the cell's current value (`V/vortex_vm.cpp:491-500`), and
  the write funnel guards registered cells (`ContractViolationKind::KindImmutability`,
  `V/fault_kind.hpp:28`). So under strict decoding the ops that can run are the enumerated ones and
  the runtime's own, and the enumerated ones were checked at `instantiate`. **What it does not
  cover:** an op that trusted C++ mints at run time on a program's behalf, which VAgent's graft and
  learn do (core §11.3). Those ops are registered and are not in any enumeration, so the profile
  never sees them. A host that sandboxes a VAgent image must disable graft and learn or give
  VAgent's validator the profile. Measured (`SandboxVagentFitTest`): nine of the ten
  `tests/samples/vagent/mini_*.vagent` programs fit `Isolated` and all ten fit `Full`; `mini_06` is
  refused for a `RunResume`. A program that reads a list, as `mini_05` does, needs `ext.lazy`
  enabled under either. The design expected `Isolated` to refuse VAgent because its fragments use
  `RunCall`; the samples show that only a program that calls a logic fragment does. The owner
  accepted on 2026-12-14 that VAgent may run under `Full` (E-Q2).
- **Two edge cases of the decode, both pinned.** A forged `Halt` ends the run in `run()` before any
  step decodes it, and the strict test sits after the `Halt` case in `stepImpl`, so it executes
  nothing and can only stop the program that forged it
  (`StrictOpcodesTest.AForgedHaltEndsTheRunAndExecutesNothing`). A clone of a registered op is
  itself unregistered (`V/vortex_vm.cpp:265-270`), so a program that clones an op cell and runs the
  clone stops under strict decoding.
- **Where it is armed.** `arm` is the one place a call's limits are set and `restore` the one place
  they are put back (§4.2 lists the call sites). The VM side is one flag, tested in `stepImpl` after
  the `Halt` case and before the activation-frame check (`V/vortex_vm.cpp:4662`). The flag is a
  `bool` member, `strictOpcodes_`, outside the cell-keyed tables a choice point copies.
- **Dependencies run under the root's profile.** An instance owns its dependency images (core §6.7),
  so the profile of the root covers the whole closure, and a dependency's code has no authority the
  root lacks. A published dependency's shared code runs from published cells under the same strict
  decoding, because the switch is VM state for the duration of the call.
- **Services.** `ProvidedService` lists what `ContextBase::setup` installed
  (`V/module_runtime.cpp:386`, `:4174`). Today the module's `ServiceRequirement` records are checked
  at load (`:3739-3747`, `:3952-3959`, `:2889-2895`), but a module that omits the record still runs
  `MatchContract` when an executor is installed, because the VM does not read the records. OAF-35
  sets `requiresService = "vql.contract-executor"` on the two `Family::Contract` rows
  (`V/opcode_table.hpp:875,885`), so the executor is reachable only if the profile lists it. Under
  OAF-34's `checkOpcodeRows` a module that holds either row must also list the service as required;
  the VQL exporter already does (`X/vql/compile_module.cpp:259-263`), no other exporter emits the
  rows, and the tree has no stored module fixture, so nothing that loaded stopped loading.

### 4.5 Threat model

Assets: the context's cells, the host services, the wall clock, and the instance's budget. Attacker:
the author of a module, or a peer who names one by `programRef`.

| Threat                                                                        | Today                                                                                                                                                                                                                                                                                                                              | With the sandbox                                                                                                                                      |
| ----------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------- |
| Forge an op the profile forbids at run time                                   | Possible: decode of any in-range Int64 (`V/vortex_vm.cpp:491-500`)                                                                                                                                                                                                                                                                 | Stopped at the step by strict decoding: a cell that is not a registered opcode is not an op (PR-26)                                                   |
| Name any cell by number (`CellOfInt`, `IntOfCell`)                            | Possible: the table refuses a constant only at export (`V/opcode_table.hpp:1316-1327`, `computedOperand`); a computed number is allowed                                                                                                                                                                                            | Denied in `Sealed` and `Isolated`                                                                                                                     |
| Read the clock or the history                                                 | `CurrentTimestamp` reads `system_clock` (`V/vortex_string.cpp:273`); `Hypertime` reads the high-water mark                                                                                                                                                                                                                         | Denied in `Sealed` and `Isolated`                                                                                                                     |
| Reach a service the module did not declare                                    | Reachable if an executor is installed, whatever the records say                                                                                                                                                                                                                                                                    | Reachable only if the profile lists it                                                                                                                |
| Jump into another module's code by a computed target                          | `JumpIndirect` reads its target at run time (`V/opcode_table.hpp:1403-1410`)                                                                                                                                                                                                                                                       | Denied in `Isolated`                                                                                                                                  |
| Spend without end across many calls                                           | Each call is bounded by `arm`; the sum is not                                                                                                                                                                                                                                                                                      | Bounded by the instance quota                                                                                                                         |
| Ops that trusted C++ mints at run time for a program (VAgent graft and learn) | Run: they are registered by `mintOpcode` and are in no enumeration                                                                                                                                                                                                                                                                 | **Not checked.** The profile sees only enumerated ops; a sandboxed VAgent image needs graft and learn off, or the profile given to VAgent's validator |
| Write published code                                                          | Caught by the write scan (core §6.4)                                                                                                                                                                                                                                                                                               | Unchanged                                                                                                                                             |
| Read cells the module was not handed                                          | **Not stopped.** Argued, not run: from an exported symbol cell, `Link` along `d.symbols` reaches `M`; from `M`, `d.stdlib` reaches the rank and `home` (core §6.4). `Link` publishes a reference, not a number (`V/opcode_table.hpp`, ordinal 16: `OutputPublication::Reference`), so each step feeds the next with no `CellOfInt` | **Not stopped.** The walk ran at the VM level with strict decoding on (§4.7). See below.                                                              |

The last row is the limit of the design, and it is stated because the S11 row of core §11.8 invites
the opposite reading. It is confirmed in part.
`StrictOpcodesTest.ALinkWalkNeedsNoOpcodeTheProfile Denies` follows two `Link` reads from a cell the
program holds to a cell it was not handed, with strict decoding on and using only rows that
`Isolated` admits, and reads the value there. The longer chain below (symbol, module cell,
`d.stdlib`, `home`) is argued from the topology and was not run through a module. Code that holds a
`Link` opcode and a dimension constant can walk the cell graph from any cell it holds. A shared-code
export (a frame, a closure, a predicate) runs from the published cells, which link back to the
module cell and so to the `d.stdlib` rank and `home`. Image-class code runs in a private image with
no edge to `home` unless the closure held a reference cell naming it (core §6.4), so with the
number-naming rows denied it is confined to its image and its actuals. So the sandbox gives **no
read confinement for shared code, and the boundary that does is the `ContextBase`**: untrusted code
runs in a context whose base holds nothing the host would not show its author. A real link wall
(refuse a `Link` whose target lies outside the instance's range) costs a range test on every link
read, the hottest read in the VM; it is not proposed (E-Q2, rejected alternative 1 in §15). Side
channels are out of scope: timing, and `Usage`, which reports spent cells and fuel to the caller.

### 4.6 Format and version impact

No persisted format changes. No `ModuleId` changes (a module does not name the extension). The
enumerators `OpcodeProfile`, the two `RefusalReason` values, and the appended `InstanceOptions`
field are in-memory and append-only. The golden file is new, with no reader outside the test.

### 4.7 Tests

As landed: `tests/xuzz/module_sandbox_test.cpp` (new, 39 cases in eleven suites) and one case added
to `module_call_benchmark_test.cpp`. The suites run on `AbiFixture`, on a bare `Engine` for the
VM-level cases, and on a context over a mounted store for the base-resident cases.

| Area              | Case (suite `.` name), and where it differs from the first design                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     |
| ----------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Reference profile | `SandboxProfileTest.SealedIsTheMeshAllowlistLess...`: `Sealed` admits exactly the rows that are `meshRunnable` with no extension and no service, 62 rows, and the two contract rows are the whole difference from the 64 of the mesh allowlist. The mesh evaluator's own agreement with `meshRunnable` is `OpcodeTablesAgreeTest.TheMeshRefusesExactlyWhatARowMarksNotRunnable`, so the pin is two steps and not a call of `pureOpcode`, which is file-local.                                                                                         |
| Golden file       | `SandboxGoldenTest` (four cases): every row has one line and `isolatedDecision` agrees with it, no `allow` row has `readsHostState`, a `viaReference` control target, or a `headOperand`; 92 allowed and 19 denied are pinned; the named rows (`PinHistorical`, `JumpIndirect`, `RunCall`, `RunResume`, the clock and the number-naming rows) are denied; an appended row is denied as `unclassified` and a file that lost a line is reported.                                                                                                        |
| Forged op         | `StrictOpcodesTest` (six cases, VM level) and `SandboxRuntimeTest.AForgedOpRunsWithoutASandboxAndIsRefusedUnderAnyProfile` (a wing routine in an instance). The program forges `Nop` (27, `Add 13 14`) and, at the VM level, the clock (80); with no sandbox it runs, under `Isolated` and under `Full` it fails `Refused{OpcodeForbidden}` with the export as blame, the switch is back off, and the context runs the unsandboxed call afterwards. The forged `CurrentTimestamp` is not run through a module; a forged `Halt` is pinned as harmless. |
| Number naming     | `SandboxRuntimeTest.IsolatedStopsAModuleThatNamesACellByNumber`: with no profile the module reaches the cell by its number, and `Sealed` and `Isolated` refuse it at `instantiate` naming `CellOfInt`; `Full` admits it. The stop is at load, not at the step.                                                                                                                                                                                                                                                                                        |
| Load-time         | `SandboxRuntimeTest.SealedRefusesAModuleHoldingAFrame...`: the frame module's `ReturnFrame` is refused under `Sealed` naming the module, the op position, the row and ordinal 63, and the cell count is unchanged. The test uses `ReturnFrame` and not `InvokeFrame`: the doubler frame the fixtures build holds no `InvokeFrame`.                                                                                                                                                                                                                    |
| Services          | `SandboxServiceTest`: a VQL module with a typed formal (contract rows) is `ServiceForbidden` at `instantiate` under `Full` and `Isolated` without the service, `OpcodeForbidden` under `Sealed`, runs under both with `vql.contract-executor` listed, and instantiates with no profile. `SandboxStateTest` covers the `arm`-time service check, which no host path can reach until OAF-36 narrows the effective list. `SandboxCheckTest.TheModuleGateNowNeeds...` pins OAF-34's gate over the two rows.                                               |
| Quota             | `SandboxQuotaTest`: three calls of a quota of two and a half calls' fuel: the third fails `Budget` naming `Fuel` and "instance quota", the fourth fails before anything runs, and the owner's limits are restored after each. The cells quota counts minted cells across scopes, and a tighter limit of the caller is not called the quota.                                                                                                                                                                                                           |
| Re-arm            | `SandboxQuotaTest.EveryPullOfAStreamSpends...`: a query stream's pulls spend one cycles quota until a pull fails `Budget` naming `Cycles` and the quota, and `close` still succeeds. A pull that reaches a forbidden row is not built: a stream whose generator forges an op needs a wing generator with a yield point, and the pull re-arms through the same `arm` call as `invoke`.                                                                                                                                                                 |
| No extension      | `SandboxRuntimeTest.ASandboxOnARuntimeWithoutTheExtensionIsUnsupported`: `Unsupported` with `ExtensionDetail{"ext.sandbox"}`, no cell minted, no profile still instantiates, and it succeeds once the extension is enabled.                                                                                                                                                                                                                                                                                                                           |
| Read walk         | `StrictOpcodesTest.ALinkWalkNeedsNoOpcodeTheProfileDenies`, VM level: two `Link` reads from a held cell reach a cell that was not handed, under strict decoding, with rows `Isolated` admits. Confirms the limit of §4.5; the module-level chain is still argued.                                                                                                                                                                                                                                                                                     |
| VAgent fit        | `SandboxVagentFitTest`: all ten `mini_*.vagent` samples fit `Full`; nine fit `Isolated`, and `mini_06` is refused for `RunResume`. Differs from the first design, which expected `mini_01` not to fit.                                                                                                                                                                                                                                                                                                                                                |
| Cost              | `ModuleCallBenchmarkTest.PerCallCostWithAndWithoutASandbox` reports a call through an instance with a sandbox against one without (0.99x on the run recorded: no difference beyond noise). The cost of the switch with no sandbox was compared against a binary built before the card (`bare_vm_us` 1.56, 1.73, 1.54 against 1.57, 1.60, 1.58 over three alternating runs, one boolean test per step): not distinguishable from run noise. The owner sets the accepted regression (recommended 2 percent).                                            |
| Registration      | `SandboxBaseTest.SharedCodeInTheBaseRunsBecauseInstantiateRegisteredItsOps`: a frame module that only a mounted store holds runs under `Isolated`, and its enumeration is checked at `instantiate` (`...IsCheckedAtInstantiate`). The negative of the first design (the same call stopping without the registration step) is not a test: the step is not switchable. `StrictOpcodesTest.ACellThatOnlyHolds...` shows what an unregistered cell does.                                                                                                  |
| Trusted code      | `SandboxTrustedCodeTest` (five cases): a host routine, a frame with its trampoline, a `createCallable` closure, a fragment through `RunCall` and `RunResume`, and a query whose lowering uses `RelationNext`, each under `Isolated` and strict decoding. The runtime's trampolines and lowered code use rows `Isolated` denies and run, because trusted C++ registers them and no enumeration lists them.                                                                                                                                             |

### 4.8 Card

**OAF-35 — `ext.sandbox` (M). Status: landed 459f2d19.** Depends on OAF-34. Files: new
`V/module_sandbox.{hpp,cpp}` (the profiles, the service check, the quota), `V/module_abi.hpp`,
`V/module_runtime.cpp` (`arm`, `restore`, `instantiate`, `checkSandboxClosure`, and the callable
records), `V/opcode_table.hpp` (the two `requiresService` values), and the VM change of PR-26
(`V/vortex_vm.{hpp,cpp}`, `V/vortex_core.hpp`); `tests/samples/vortex/sandbox_isolated.txt`;
`tests/xuzz/module_sandbox_test.cpp`; one case in `tests/xuzz/module_call_benchmark_test.cpp`. Edge
behavior: with no sandbox set, nothing changes and the strict decoding is off. Nothing persisted
changed: `kModuleManifestFormat` is 1, the ops format is 8, `kAbiVersion` is `{1, 0}`, no `ModuleId`
or fixture moved, and no fixture was regenerated; `requiresService` on the two contract rows is read
by the module gate, not stored.

For the next card. OAF-37 names a profile and uses `rowDenial` and `checkOpcodeProfile`; it adds no
second predicate. `checkOpcodeProfile` takes `OpRow`s (the same type `checkOpcodeRows` takes), so
`finish` and `verifyAndLink` can run it over the builder's ops and the read enumeration without a
new walk. The verifyAndLink check of export-level required payload blocks (§3.4) was not made here:
the design assigns it to the card that changes what a package may carry (OAF-36).

## 5. `ext.capabilities` (OAF-36)

### 5.1 Purpose and first consumer

Separate what a module asks for, which is part of its identity, from what a host grants, which is
policy; give the admission callback structured data to decide on; and add attenuation, expiry, and
revocation of grants. Core §10 says the core tier "adds no capability model": the manifest requests
nothing and admission is `ActorGrant`.

First consumer: the admission callback (`MeshActorRuntime::Authorizer`, `V/mesh_actor.hpp:175`; the
all-granting example is `apps/vagent/main.cpp:192-205`), for one scope kind. Only `Service` has an
enforcement point today: it compiles to the sandbox's service list (§5.2). No other kind has a
reader: no module-visible service reads a store, a publication, a span, or an endpoint (those are
`ext.host-services` and `ext.effects`, reserved). The design is complete for six kinds and enforced
for one, and §5.2 refuses to grant a kind nothing enforces. The tree has two near neighbours that
this does not replace: `CapabilityGrant`, a signed right to run one job (`V/mesh_jobs.hpp:39-47`),
and `DimCap`, an HMAC macaroon over dimension names (`Z/dim_cap.hpp:38-60`) that no production code
uses (its only callers are `Z/dim_cap.cpp` and `tests/xuzz/dim_cap_test.cpp`). The ABI type here is
`ScopeGrant`, to keep the names apart.

### 5.2 ABI surface

```cpp
// module_abi.hpp. A scope is a structured record; no field is a prefix or a pattern.
enum class ScopeKind : std::uint8_t { Store, Publication, Span, Endpoint, Service, Target };
enum class Access : std::uint8_t { Read, Write };            // Write includes Read
enum class Scheme : std::uint8_t { Https, Tcp, Udp };
struct StoreScope       { std::string store; Access access; };   // the host's name for a store
struct PublicationScope { std::string publisher; std::string salt; Access access; };   // hex key
struct SpanScope        { std::string scroll; std::uint64_t start, length; Access access; };
struct EndpointScope    { Scheme scheme; std::string host; std::uint16_t port; };
struct ServiceScope     { std::string service; };
struct TargetScope      { std::string target; };                 // an OAF-37 target id
using Scope = std::variant<StoreScope, PublicationScope, SpanScope, EndpointScope, ServiceScope,
                           TargetScope>;                         // order = ScopeKind ordinal

struct CapabilityRequest { Scope scope; bool required; };     // read from the module
struct ScopeGrant {                                              // chosen by the host
  std::uint64_t id; Scope scope;
  std::optional<std::uint64_t> parent;                           // the grant it was narrowed from
  std::optional<std::chrono::system_clock::time_point> expiresAt;
};
struct GrantSpec {                                               // what the host asks for
  Scope scope;
  std::optional<std::uint64_t> parent;                           // a live grant of this context
  std::optional<std::chrono::system_clock::time_point> expiresAt;
};
struct ModuleInfo { /* ... */ std::vector<CapabilityRequest> capabilityRequests; };   // appended
struct InstanceOptions { /* ... */ std::vector<GrantSpec> grants; };                   // appended

class Context {                                                  // appended
  Result<void> revokeGrant(std::uint64_t grant);                 // the grant and its descendants
  std::vector<ScopeGrant> grants(InstanceHandle) const;          // the context assigns the ids
};
```

**The request, in cells.** It is a module-level payload block (OAF-34) with namespace
`ext.capabilities`, version 1, `required` false. Its root is a chain, on `+d.step`, of request
records entered by the new dimension `d.module.capability`. A record's text is the kind name
(`store`, `publication`, `span`, `endpoint`, `service`, `target`); `+d.module.required` is its flag
(the dimension exists, core §6.2); and its fields are scalar cells in a chain on the new dimension
`d.module.scope-field`, in this order and type: `store` (text store, Int64 access); `publication`
(text 64-hex publisher, text salt, Int64 access); `span` (text scroll, Int64 start, Int64 length,
Int64 access); `endpoint` (Int64 scheme, text host, Int64 port); `service` (text id); `target` (text
id). A reader range-checks each ordinal (core §6.2) and refuses a `start` or `length` that does not
fit an Int64 as `Malformed{MalformedDescriptor}`. Because a payload block is a root of the closure
walk (`V/module_identity.cpp:420-426`), the request is inside the `ModuleId`: the same module with a
different request has a different id. A module with no request has the same id as before.

**Granting.** `InstanceOptions::grants` is what the host chose, and a request grants nothing by
itself. The context assigns each grant an id and keeps them in one context-wide table. The
enforceable scope kinds are those the runtime has registered (`Runtime::enableScope(ScopeKind)`,
called by whichever service installs enforcement; OAF-36 registers `Service`, and OAF-37 registers
`Target`). A grant of an unregistered kind is `Refused{ScopeNotEnforced}` at `instantiate`. A
**required** request of an unregistered kind makes `instantiate` `Unsupported` with
`ExtensionDetail{"ext.capabilities.scope.store"}` (and so on); an optional one is recorded and never
satisfied. Nothing is granted that nothing enforces.

**Attenuation.** A `GrantSpec` with a `parent` is accepted by `instantiate` only if its scope is
contained in the parent's, kind by kind and field by field, never by string prefix; otherwise it is
`Refused{NotAttenuated}`, and nothing is instantiated. Containment is: a `store` scope needs the
same store and an access no wider; `publication` the same key and salt and an access no wider;
`span` the same scroll, an interval inside the parent's (`GlobalSpan::intersect`,
`X/publication.hpp:78`: `parent.intersect(child) == child`), and an access no wider; `endpoint` and
`service` and `target` equality. The result is a `ScopeGrant` with `parent` set. Delegation is
therefore between instances of one context, through the host: the parent grant belongs to one
instance and the child to another. A module cannot pass authority at run time, because the VM has no
value that carries it; an unforgeable run-time capability value is `ext.resources`, which stays
reserved.

**Revocation.** `revokeGrant` marks the grant and every descendant, in whichever instance. The
effect is at the next entry: `arm` re-reads the instance's grants, so the next `invoke`, `run`, and
`pull` see the change; a call already running is not interrupted, and a host that must stop it fires
the call's stop token. An `expiresAt` in the past is the same refusal, read at the same place, and
uses the wall clock as `ActorGrant::expiresAt` does (`V/mesh_actor.hpp:62-75`).

**Enforcement.** A grant set reduces to a service list. With a sandbox profile the effective list is
the profile's `services` intersected with the granted `ServiceScope`s. With no sandbox profile and a
non-empty `grants`, the instance runs under the `Full` profile with only the granted services.
`instantiate` records which services the instance's rows use (§4.2), and at every entry `arm`
compares that set with the effective list and refuses with `Refused{ServiceForbidden}` before
anything runs if one is missing. A revoked or expired grant therefore takes effect at the next entry
for the price of one set comparison. With neither a profile nor grants, nothing changes.

### 5.3 Interaction with landed code

`ActorGrant` (`V/mesh_actor.hpp:62-75`) gains no field. The authorizer and the executor are closures
that the host builds and that share host state (`apps/vagent/main.cpp:192,205`), so the host can
carry a grant set from one to the other without a new member of a core struct, and checkpoint and
resume re-admit under a fresh capability (core §10), so a stored grant would be stale anyway. The
core §17 row that lists `V/mesh_actor.*` for this extension is corrected. The two new dimension
names are minted at context creation with the other 33 (`V/module_runtime.cpp:4175`); they add two
cells to every context's base region, so any test that pins a context's cell count changes by two,
and the card finds them. If the owner prefers contexts to stay byte-identical, the names can be
minted at the first payload of the namespace, which needs a mark-free moment and is the same rule as
`ensureModuleDimensions`.

### 5.4 Threat model

| Threat                                   | Mitigation                                                                                                                                       |
| ---------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------ |
| A module asks for more than it needs     | A request is advisory; the grant is the host's. The core rule stands: the manifest grants nothing.                                               |
| A request is altered in transit          | The request is inside the `ModuleId`; a changed request is a different id, which fails the pin. Who vouches for an id is U-Q12, unchanged.       |
| A grant is widened by delegation         | `instantiate` checks containment per kind; the test vectors of §5.6 include the boundary cases (an interval one byte over, a write from a read). |
| A dependency uses the root's authority   | By design: the root's grants cover its closure, because instances are per root (core §6.7). A dependency has no authority of its own to confuse. |
| A revoked grant is used                  | Refused at the next entry; the in-flight call completes unless the host cancels it. The window is one call, bounded by its budget.               |
| A grant is granted that nothing enforces | Refused (§5.2).                                                                                                                                  |
| A grant outlives a checkpoint            | Grants are registry state, never serialized; resume re-admits through the authorizer (core §10).                                                 |

Out of scope: cross-peer delegation (it needs a signed token, and whether to build it on `DimCap` is
E-Q4), and unforgeable run-time capability values.

### 5.5 Format and version impact

Payload namespace `ext.capabilities` version 1, and two appended dimension names; no manifest format
change (it stays 1), no ops format change, no `ModuleId` change for a module without a request.
`ScopeKind`, `Access`, and `Scheme` are append-only.

### 5.6 Tests

As landed: `tests/xuzz/module_capability_test.cpp` (new, 12 cases in five suites). The attenuation
vectors are a pure-function test over `isContained` (no runtime); enforcement covers only
`ScopeKind::Service`, the one kind this card registers (§5.2).

| Area          | Required case                                                                                                                                              |
| ------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Round trip    | A module with one request of each kind builds, packages, imports, and `inspect` returns the same six records; its `ModuleId` differs from the one without. |
| Identity      | A module with no request has the id it had before OAF-36 (the installer and fixture ids).                                                                  |
| Service grant | A VQL contract module runs under `Full` with a `ServiceScope{"vql.contract-executor"}` grant, and is `Refused{ServiceForbidden}` without it.               |
| Unenforceable | A required `store` request is `Unsupported` with the scope id; a grant of `store` is refused; an optional `store` request is recorded and not granted.     |
| Attenuation   | Containment vectors per kind: equal, narrower, wider by one byte, a write from a read, a different salt, a different port. Only the first two succeed.     |
| Revocation    | Revoking a parent grant refuses the next call under the child; an expired grant refuses at the next `pull`; an in-flight call completes.                   |
| Admission     | `module_mesh_admission_test.cpp`'s spawn and resume, with an authorizer that grants by request: the same `programRef` gets the grant on resume.            |

### 5.7 Card

**OAF-36 — `ext.capabilities` (M). Status: landed 12444e82.** Depends on OAF-34 and OAF-35. Files,
as landed: new `V/module_capability.{hpp,cpp}`; `V/module_abi.hpp` (`ScopeKind`, `Access`, `Scheme`,
the six `Scope` variants, `CapabilityRequest`, `ScopeGrant`, `GrantSpec`,
`ModuleInfo::capabilityRequests`, `InstanceOptions::grants`, `RefusalReason::ScopeNotEnforced` and
`NotAttenuated`, `Context::revokeGrant` and `grants`, `Runtime::enableScope` and `hasScope`);
`V/module_descriptor.{hpp,cpp}` (the two dimension names, the request records);
`V/module_runtime.cpp` (the scope registry in `Runtime::Shared`, the grant table on `Context::Impl`,
the reduction to a service list and the containment check in `instantiate`, `revokeGrant` and
`grants`); `tests/xuzz/module_capability_test.cpp`. It touches no existing core file, so it has no
register entry. Two existing tests changed for the two new module dimension names
(`module_descriptor_test.cpp`'s vocabulary count, 33 to 35) and for the one bare word this card adds
to `module_abi.hpp` legitimately (`module_abi_surface_test.cpp`'s banned-word list drops `"Store"`:
`ScopeKind::Store` and `StoreScope` are distinct from the engine's `xanadu::Store`, which the header
still never names).

## 6. `ext.targets` (OAF-37)

### 6.1 Purpose and first consumer

Let a module say which execution targets it is written for, and let `verify` check the claim with
the same opcode-set machinery as the sandbox. Core §17 describes it as "heterogeneous targets beyond
the opcode set check"; what exists today is that single check, that each op is an ordinal of the
runtime's table (`V/module_extensions.cpp`, `checkOpcodeRows`).

First consumer: `vortex.mesh-sealed`, which is a real second target already in the tree: a sealed
artifact holds only `meshRunnable` rows and one entry program (`V/mesh_evaluator.cpp:119-160`;
`sealVortexProgram` (`:687-700`) refuses a frame or closure row by its `meshRefusal`, `:154-158`). A
`GraphEntry` module that is meant to travel as a job can now say so and be refused at verify, not at
seal. GPU or native targets would need a lowering function and a runtime that runs its output;
neither exists, and the design only leaves room (below).

### 6.2 ABI surface

As landed. The types are in `module_abi.hpp`; the registry, the declaration's writer and reader, and
the check are in the new `V/module_target.{hpp,cpp}` (producer-internal, because they name
`CellRef`).

```cpp
// module_abi.hpp
struct TargetInfo {                  // what a runtime implements; append-only members
  std::string id;                    // "vortex.vm", "vortex.mesh-sealed"
  OpcodeProfile opcodes{OpcodeProfile::Full};   // the same predicate as the sandbox (§4.3)
  std::vector<SymbolKind> kinds;     // export kinds the target can hold; empty: any
};
class Runtime {                                                  // appended
  Runtime *enableTarget(TargetInfo);        // one target; also turns ext.targets on
  bool hasTarget(std::string_view id) const noexcept;
  // enableExtension("ext.targets") adds the two built-in targets and the payload schema.
};
struct ModuleInfo { /* ... */ std::vector<std::string> targets; };    // appended; read by inspect
struct TargetDetail { std::vector<std::string> declared, available; };  // FaultDetail, appended; sorted

// module_target.hpp
inline constexpr std::string_view kTargetsExtension = "ext.targets";   // id and payload namespace
Result<void> declareTargets(ModuleBuilder &, VortexCore &source, std::span<const std::string> ids);
Result<std::vector<std::string>> readTargetIds(const ArenaManifold &, DimRef step, CellRef root,
                                               std::uint32_t version, bool required,
                                               const std::string &path);   // the one reader
struct TargetSubject { const std::string &path; std::span<const std::string> declared;
                       std::span<const OpRow> ops; std::span<const TargetExport> exports;
                       std::span<const ServiceRequirement> services; };
std::optional<Fault> checkTargets(const TargetRegistry &, const ExtensionRegistry &,
                                  const TargetSubject &, const RowLookup & = tableRow);
```

The declaration is a module-level payload block, namespace `ext.targets`, version 1, `required`
true. The block's root is the first record, and each next record follows on `+d.step`; a record's
text is a target id. `declareTargets` writes the cells and adds the block with `addPayload`. The one
reader refuses, as `Malformed{MalformedDescriptor}`: a block that is not marked required (a runtime
that does not know the namespace would drop it and load the module as if it declared nothing), a
version other than 1, an empty list, an empty id, and an id named twice. A block of a version above
1 is not decoded by `readModuleInfo`; the required-schema check refuses it as `Unsupported` with
`ExtensionDetail{"ext.targets"}`. A module with no declaration is written for `vortex.vm`, as every
module is today, and is not checked against any target.

- **What a runtime implements.** `Runtime::enableExtension("ext.targets")` turns the extension on,
  registers the payload schema, and adds `vortex.vm` (profile `Full`, any kind) and
  `vortex.mesh-sealed` (profile `Sealed`, kinds `{GraphEntry}`), each only if the host has not
  defined that id itself. `enableTarget(info)` adds or replaces one target, turns the extension on
  and registers the schema, but adds no built-in beside it, so a host can implement `vortex.vm`
  alone. A runtime that has not enabled the extension refuses a declaration by name: `Unsupported`
  with `ExtensionDetail{"ext.targets"}`, from the required-payload check, at `finish` and at
  `verifyAndLink`. The extension id is the gate and the ABI minor stays 0.
- **At `finish` and `verifyAndLink`**, after the OAF-34 row check and before anything else of the
  module is built or run, `checkTargets` runs over the same `OpRow` list `checkOpcodeRows` took. For
  each declared target the runtime implements, in the order declared, every export kind must be in
  `kinds`, and every op must pass `checkOpcodeProfile` with the target's profile and the module's
  required services; otherwise `Malformed{MalformedDescriptor}` naming the target, the export or the
  op's position, cell and row, with the sandbox's own refusal kept as the fault's `cause`. A module
  that declares only targets the runtime does not implement is `Unsupported` with a `TargetDetail`
  that lists both sets, sorted. A module that declares several is checked against every target the
  runtime has and must pass all of them: a claim that fails on one is a false claim. A declared
  target the runtime lacks, beside one it has, is not checked. At `finish` the check precedes
  `build()`, so a refused module writes no cell. `instantiate` does not run it: the module was
  verified when it entered, and a base-resident module's ops are the host's own (the sandbox's
  profile check covers that site).
- **The two predicates are one.** `Sealed`, `Isolated`, and `Full` are defined once, in OAF-35's
  `module_sandbox`: `checkTargets` calls `checkOpcodeProfile`, which calls `rowDenial`, and adds no
  predicate of its own. The services of the profile are the module's own required services, so a row
  that reaches a service the module requires is admitted by `Full` and never by `Sealed` (`Sealed`
  also refuses a row that names an extension). That is why `vortex.mesh-sealed` refuses
  `MatchContract` and `RequireContract` while the mesh evaluator would load them: a sealed artifact
  is decoded where no service is installed.

### 6.3 Interaction with landed code

The mesh path keeps its own check (`V/mesh_evaluator.cpp:151-160`), because a sealed artifact is
decoded on a receiver that has no module. `ext.targets` adds an earlier, module-level check and does
not replace it. `sealVortexProgram`'s other limits (512 cells and instructions, core §7.8) are not a
target property and stay at the seal. The `ModuleId` covers the payload, so a module that changes
its target list has a new id.

There is no module to sealed-artifact lowering in the tree: `sealVortexProgram` takes a hand-built
`VortexProgram`, and the VQL mesh route builds its artifact in the frontend runner, not from a
module. The target therefore answers "would the sealer refuse an opcode of this module", and nothing
here seals a module. A VQL query exported as a `GraphEntry` yields through a stream, and
`StreamBegin` is not on the allowlist, so a VQL query module does not verify on
`vortex.mesh-sealed`; the first design's "VQL mesh-eligible samples" had no module to start from.

### 6.4 Threat model

None added. A target declaration is a claim by the module's author that the host verifies, and a
module that lies is refused at load. It is not authority: running on a target is decided by the
runtime, and a module cannot widen what the runtime implements.

### 6.5 Format and version impact

None persisted. Payload namespace `ext.targets` version 1; no manifest, ops, or `ModuleId` change
for a module that does not declare, and `kModuleManifestFormat` (1), the ops format (8),
`kAbiVersion` (`{1, 0}`) and every fixture are unchanged. `TargetInfo` is append-only, and a later
lowering function is an appended member.

### 6.6 Tests

As landed: `tests/xuzz/module_target_test.cpp` (new, 31 cases in six suites).

| Area           | Case (suite `.` name)                                                                                                                                                                                                                                                                                                                                                                                                                                                              |
| -------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Registry       | `ModuleTargetRegistryTest`: nothing is implemented by default; `enableExtension("ext.targets")` adds the two built-ins; `enableTarget` turns the extension on and adds no built-in beside it; an empty id throws; a second target of one id replaces the first, and a host's own definition of a built-in survives the install.                                                                                                                                                    |
| Declaration    | `ModuleTargetDeclarationTest`: the builder refuses an empty list, an empty id and a repeated id and records nothing; a declaration round-trips through `finish` and `inspect` in order, and the id differs from the module without one and from one with another list; a block not marked required, of version 0, with an empty or repeated id is `Malformed` at `finish`; version 2 is `Unsupported` with `ExtensionDetail{"ext.targets"}`.                                       |
| Refusals       | `ModuleTargetCheckTest`: `InvokeFrame` under `vortex.mesh-sealed` is refused at `finish` naming target, module and row, with the cell count unchanged; a reached `CurrentTimestamp` is refused on the sealed target and accepted on `vortex.vm`; a `Routine` export is refused naming the export and kind; a module declaring both targets is refused naming the sealed one; a declared target the runtime lacks beside one it has is not checked.                                 |
| No target      | A runtime with only `vortex.vm` refuses a module declaring only `vortex.mesh-sealed` and an unknown id: `Unsupported` with a `TargetDetail` of both sorted sets, nothing written. A runtime without the extension refuses by name at `finish` and loads once enabled. A module with no declaration loads on a runtime that registered nothing and on one that has targets.                                                                                                         |
| Predicate      | `ModuleTargetPredicateTest`, over rows no fixture reaches: the contract rows are refused by `Sealed` with the service listed or not, and admitted by `Full` only when the module requires the service; a row that names an extension is refused by `Sealed` and by `Full` until the extension is enabled; an op with no ordinal of the table is refused with the sandbox's refusal as its `cause`; nothing declared checks nothing.                                                |
| Package        | `ModuleTargetPackageTest`: a declaration round-trips through a `.xuzzpkg` package, `verifyAndLink` and `inspect` with the same id and list; `verifyAndLink` refuses a frame row, a kind, and a missing target as `finish` does; a runtime without the extension is `Unsupported` by name and links a module that declares nothing; version 2 is `Unsupported`; a block not marked required is `Malformed`; a runtime with only `vortex.vm` links a module naming both targets.     |
| Mesh allowlist | `ModuleTargetMeshTest.TheSealedTargetAdmitsEveryRowTheSealerDoesNotRefuse`: for every row of the table, `vortex.mesh-sealed` admits it exactly when `sealVortexProgram` raises no opcode refusal for a one-instruction artifact of that row and the row names no service or extension (62 rows, the mesh allowlist less the two contract rows). The adder `GraphEntry` verifies and its artifact seals. `TheFullVmTargetAdmitsEveryRowWithNothingListed` does the same for `Full`. |
| VQL            | `AVqlQueryModuleIsRefusedOnTheSealedTargetByItsStream`: a VQL query module is refused on the sealed target naming `StreamBegin`, and verifies on `vortex.vm` (§6.3).                                                                                                                                                                                                                                                                                                               |

The mesh-sealed case is one-directional on purpose: target verification passing means the sealer
raises no opcode refusal for the module, not that the sealer accepts it, because the sealer has size
limits the target does not model.

### 6.7 Card

**OAF-37 — `ext.targets` (S). Status: landed e3cb6f06.** Depends on OAF-34 and OAF-35. Files, as
landed: new `V/module_target.{hpp,cpp}`; `V/module_abi.hpp` (`TargetInfo`, `TargetDetail`,
`ModuleInfo::targets`, `Runtime::enableTarget` and `hasTarget`), `V/module_runtime.cpp` (the
registry in `Runtime::Shared`, one call each in `finish` and `verifyAndLink`, and the two `Runtime`
members), `V/module_descriptor.cpp` (one reader call for `ModuleInfo::targets`);
`tests/xuzz/module_target_test.cpp`. No existing engine, VM, store, or mesh file, no register entry,
and no opcode row, so nothing is added to the sandbox's golden file. Edge behavior: nothing that
loads today stops loading, and nothing persisted changed: `kModuleManifestFormat` is 1, the ops
format is 8, `kAbiVersion` is `{1, 0}`, no `ModuleId` or fixture moved, and no fixture was
regenerated.

## 7. `ext.compile-time` (OAF-38)

### 7.1 Purpose and first consumer

Let a compiler run an exported entry of a library module while it compiles another module, in a
closed, deterministic environment, and bake the scalar result into the module it is compiling as a
literal. Core §17 names the surface as "a `CompileTimeEntry` symbol kind and a closed compiler
environment"; core §11.8 S01 gives the constraint: generated artifacts obey the same identity rules,
and no compile-arena cell leaks.

First consumer: **none yet for a module symbol, and this is stated plainly.** VAgent evaluates
`static e` inline: it lowers the operand, runs it on the compile VM under `staticFuel` with no mark,
and reads a literal-expressible scalar (`X/vagent/compiler.cpp:187-260`, `staticFuel` default
100,000 at `X/vagent/compiler.hpp:46`). It never calls another module, and its checker admits only
three import paths (`std:agent`, `std:goal`, `std:meta`, `X/vagent/checker.cpp:2790-2794`, OAF-27).
So the module-symbol form has no caller until VAgent can import a module, which is OAF-27 or OAF-23.
VAgent's `static` is the parity oracle (§7.6), not a consumer.

### 7.2 ABI surface

```cpp
// module_abi.hpp. SymbolKind gains CompileTimeEntry at ordinal 10; kSymbolKindCount becomes 11.
struct CompileTimeOptions { BudgetLimit budget; };        // defaults to the root allowance, core §7.8
class Context {
  // Runs @p entry of @p module on @p args and returns its one scalar result. Refuses a context that
  // holds anything the caller did not put there (below).
  Result<OwnedValue> evaluateCompileTime(ModuleSetHandle, const SymbolRef &entry,
                                         std::span<const Value> args,
                                         const CompileTimeOptions &) noexcept;
};
```

- **The kind.** A `CompileTimeEntry` export has a routine descriptor in storage form D (core §9.1):
  convention `FrameRoutine` or `WingRoutine`, every parameter and the one result `Cell` class,
  `Required` or `Optional` presence (no `Variadic`, no `Stream`, no `Groups`), no captures, no
  yield, `ExactlyOne` result. `verify` refuses anything else as `Malformed{MalformedDescriptor}`.
  The kind is gated by the extension: a module that exports one requires `ext.compile-time`
  (OAF-34's rule).
- **The closed environment is a context, not a flag.** `evaluateCompileTime` is refused with
  `InvalidState` unless the context was created with no base (`ContextOptions::base == nullptr`,
  `V/module_abi.hpp:557-559`) and holds no module outside the set it is given. It instantiates the
  entry's module itself, under `SandboxProfile{Isolated, no services}` (the caller's options may
  narrow that and cannot widen it), runs the entry in its own scope, and unloads the instance. A
  host creates one such context for compile-time evaluation and imports the library module into it
  from package bytes (`verifyAndLink`), so nothing the compiler built can be named: the compiler's
  cells are in another arena (core §7.2: a handle names one context's registry), and the context's
  own arena holds nothing but the standard library, so even a link walk (§4.5) finds nothing to
  read.
- **Arguments and result are scalars.** The `Value` alternatives allowed are `Int64`, `Double`,
  `Bool`, and `Text` (the literal-expressible set of VAgent's rule, `X/vagent/compiler.cpp:236-258`,
  plus `Double` as `Float`). A `Reference`, `Stream`, `Callable`, `View`, or `Absent` is
  `Refused{WrongValueClass}`, in or out; a result that is not one scalar is the same refusal. This
  is the rule that keeps a compile-arena handle from becoming artifact data.
- **Determinism is the profile's, plus a fixed budget.** `Isolated` denies the clock, the history,
  and number naming (§4.3), so the result is a function of the module's `ModuleId`, the key, and the
  arguments. The budget is the caller's `CompileTimeOptions` (VAgent would pass its `staticFuel`),
  falling back to the existing root allowance. An evaluation that exhausts it is `Failed{Budget}`,
  which a compiler reports as a compile error, as VAgent does for a `static` that runs out
  (`X/vagent/compiler.cpp:224-230`). No new setting is introduced.
- **Provenance is optional and does not bind.** A compiler may record, in an optional payload
  `ext.compile-time` version 1 on the module it builds, the producer's `ModuleId`, the key, and a
  digest of the arguments and result. A runtime that does not know the payload drops it (core §6.2),
  and the built module has no runtime dependency on the producer. Its `ModuleId` commits to the
  literal and to the record, not to a later run of the producer.

### 7.3 Interaction with landed code

`Context::createContext` with no base is the existing base-less arena
(`V/module_runtime.cpp:4162-4194` and the tests that use `AbiFixture`). `invoke` is the call path;
`evaluateCompileTime` is `bind` plus `invoke` plus a class check in one scope, so it adds no VM
path. The profile is OAF-35's. `X/vagent/compiler.cpp:199-260` is the code a later VAgent card would
replace for the cross-module case; the inline `static` stays inline.

### 7.4 Threat model

A compile-time entry runs code from a package at build time, on the machine of whoever compiles.
That is the same trust question as running it: the closed context has no base to read, the
`Isolated` profile has no clock, history, service, or computed jump, and the budget is bounded per
call. It does not defend the compiler against side channels or against a hostile entry that returns
a plausible wrong literal, which is what the `ModuleId` pin is for. Nothing in this extension needs
the sandbox's quota; a caller that wants one passes a sandbox profile at `instantiate`.

### 7.5 Format and version impact

`SymbolKind` gains an ordinal (append-only, core §6.2); the extension id is the gate, so
`kAbiVersion` stays (§3.3). Payload namespace `ext.compile-time` version 1, optional. No manifest,
ops, or existing-`ModuleId` change.

### 7.6 Tests

| Area        | Required case                                                                                                                                                                                                                                                                                    |
| ----------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| Parity      | For the scalar cases of `VAgentCompilerTest.StaticFoldsScalarValuesIntoTheEnclosingGraph` (`tests/xuzz/vagent_compiler_test.cpp:906-960`: `2 * 3`, a string join, a float product, `true`, `()`), a hand-built `CompileTimeEntry` module computing the same expression returns the same literal. |
| Closed      | `evaluateCompileTime` on a context that has a base is `InvalidState`; on the closed context an entry that reads `CellOfInt` is stopped by the profile.                                                                                                                                           |
| Classes     | A `Reference` argument, a `Stream` result, and an `Absent` result are each `Refused{WrongValueClass}`.                                                                                                                                                                                           |
| Determinism | The same `(ModuleId, key, args)` twice, in two fresh contexts, gives equal results; an entry that reads `CurrentTimestamp` is refused by the profile.                                                                                                                                            |
| Budget      | An entry that loops is `Failed{Budget}` within the caller's fuel, and the context is usable afterwards.                                                                                                                                                                                          |
| Gate        | A module exporting `CompileTimeEntry` is `Unsupported` on a runtime without the extension, by name, before the kind ordinal is decoded (OAF-34).                                                                                                                                                 |
| Identity    | A module built with a literal and no provenance record has the same id whichever producer computed it; with a record, its id includes the producer's `ModuleId`.                                                                                                                                 |

### 7.7 Card

**OAF-38 — `ext.compile-time` (M).** Depends on OAF-34 and OAF-35. Files: new
`V/module_compile_time.{hpp,cpp}`; `V/module_abi.hpp` (`SymbolKind`, `kSymbolKindCount`),
`V/module_descriptor.{hpp,cpp}` (kind table, validity row), `V/module_runtime.cpp`;
`tests/xuzz/module_compile_time_test.cpp`. No existing core file, no register entry. Sequencing: do
it after the cards that have consumers (§12.1), and not before OAF-27 or OAF-23 gives VAgent a way
to import a module (E-Q8).

## 8. `ext.tail-call` (OAF-25)

### 8.1 Purpose and first consumer

Let compiled code call in tail position without growing the activation stack. Core §17 reserves
`CallMode::Tail` and a runtime flag; U-Q11 left VLACE on its own recursion strategy.

First consumer: VLACE. Today every application lowers to `ApplyClosure`
(`X/vlace/lower_kernel.cpp:111-124,1044-1052`), there is no tail-position analysis, and a recursion
more than 512 frames deep is refused as `BudgetExhausted` (`evaluationNestingBudget`,
`X/vlace/lower_context.hpp:51`, set at `X/vlace/run_vm.cpp:92`). The existing test pins the refusal:
`count 100000` (a non-tail `1 + count (n - 1)`) fails and `count 100` passes
(`tests/xuzz/vlace_lower_kernel_test.cpp:269-277`). The VLACE language design says proper tail calls
are normative (finding 8); this card is what makes that sentence true, in two steps: the VM
extension (step 1), then the VLACE lowering that emits it (step 2, a frontend change with no
register entry).

### 8.2 ABI surface

No host-side mode. `CallRequest` (`V/module_abi.hpp:611`) gains no field, because a host call is
never a tail call: its trampoline is one `InvokeFrame` followed by the trampoline's own `Halt` (core
§7.6, "Entry"). Tail position is a property of compiled code, so the surface is two appended opcode
rows, both with `extension = "ext.tail-call"`, `meshRunnable` false, and a `meshRefusal` naming
frames:

| Row                | Form                                                            | Meaning                                                                                                                                               |
| ------------------ | --------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------- |
| `TailInvokeFrame`  | In: the callee's frame descriptor, then the actuals. Out: none. | `InvokeFrame` that replaces the active frame. The callee's result ports must match the active frame's result ports in count and kind.                 |
| `TailApplyClosure` | In: as `ApplyClosure`. Out: none.                               | `ApplyClosure` that replaces the active frame, for VLACE's applications (`ApplyClosure` reaches `invokeFramePrepared`, `V/vortex_closures.cpp:1716`). |

A tail row has no `+d.spin` successor. A module that holds one requires `ext.tail-call` (OAF-34's
rule). As landed, `verify` (`V/module_verify.cpp`, `verifyTailCalls`, called from `verifyCode`, so
at `finish` and at `verifyAndLink`) refuses, as `Malformed{MalformedDescriptor}`, a tail row among
the module's enumerated ops that has a successor, and one that no frame body reaches. It asks only
the enumerated ops: a data cell that holds 111 decodes as a tail row, and the enumeration is what
says a cell is code. The static walk of `verifyFrameWrites` does not follow a tail row into the
callee, which is checked as its own definition (core §6.4); `entersCallee` names the two rows beside
`InvokeFrame` and `ApplyClosure`. The two checks share one walk of a frame's body.

As landed the rows are `TailInvokeFrame` (ordinal 111, `Family::Frame`, `frameCondition`, input
count at least 1) and `TailApplyClosure` (ordinal 112, `Family::Closure`, any input count), both
with `out = exactly(0)`; `kTailCallExtension` (`V/opcode_table.hpp`) is the id and `isTailCall` the
test. A tail row's input list is its call's, so a hand-built program that binds an output or a
successor is refused where it runs (below), and `verify` catches the same in a module.

Run-time behavior of a tail row, in the VM (`V/vortex_tail_call.cpp`; the dispatch is the new case
in `executeFrameOpcode`, and `applyClosureValue` with `ClosureApplication::tail`):

1. Refuse a row that has a successor or an output. Then refuse, by name, a replaced frame that still
   owes what `ReturnFrame` would run on the way out: an owned mutation group, an owned participating
   guard (its validation would be skipped), a pending guard validation, an owned active guard, or an
   owned guard scope. The last two are not in the first design: `ReturnFrame` trims a frame's own
   guards and scopes as it pops, a tail call does not, and a guard left on the stack would count in
   the callee's guard baseline. A tail call never skips a frame's postconditions. With no frame
   active it is refused ("requires an active frame").
1. Read the actuals from the active frame's locals, as `InvokeFrame` reads its inputs, all before
   anything is written, and refuse a callee whose argument count differs from the actuals, or whose
   result ports differ from the replaced frame's in count or in kind, except for the one pair
   `ext.tail-call.cell-result` adapts (§8.9). A `Stream` result forwards because the kinds match.
   For a closure the actuals are built by `applyClosureValue`, exactly as for `ApplyClosure`, and
   the closure's own arity checks apply.
1. Pop the active frame on the journal that `ReturnFrame` uses (`VortexVM::FrameJournal`, the new
   `V/vortex_frame_journal.hpp`), then push the callee with the ordinary `invokeFramePrepared`,
   passing the popped frame's `parentResultSlots` as the result destinations and its `returnOpcode`
   as the continuation. There is no tail *mode* of `invokeFramePrepared`: the first design's wording
   was a plan, and a pop followed by an unmodified push is the same step with nothing to switch. The
   depth test then runs against the stack without the popped frame, so depth is constant. If the
   push fails, the journal puts the frame and every table back.
1. The pop erases the popped frame's backing cells from the typed-register tables, as `ReturnFrame`
   does, and the cells themselves stay in the arena. One routine does this for both
   (`FrameJournal::pop`), with the same failpoints, so the rollback sweeps of `ReturnFrame` count
   the same statements as before.

### 8.3 What the extension does and does not bound

This is the point the VLACE design glosses, so it is argued from the code. `invokeFramePrepared`
mints one fresh backing cell per local with `arena.makeCell()` (`V/vortex_frames.cpp:604-609`), and
nothing frees a cell inside a call: the arena truncates only on `release`, and a collection runs
only with an empty stack (core §7.14). So a tail loop of N iterations over a frame with L locals
keeps its **depth** at one and its **cells** at about N times L. The loop is then bounded by the
call's cell ceiling (`vortex.call.max_cells`, 1,048,576) and by its cycles and fuel, not by
`maxDepth`: with three locals a loop can run about 350,000 iterations, against 512 frames today, but
it is not constant space. Reusing the popped frame's backing cells when the descriptors match would
make a self-tail loop constant in cells, and it is unsound in general: a closure created in the
frame captures backing cells by reference, so the next iteration would overwrite what the closure
sees, and VLACE creates closures for thunks all the time (`X/vlace/lower_kernel.cpp:583-600`). A
compiler that proves a frame creates none could use a reuse form later; it is not proposed (E-Q11,
rejected alternative 8 in §15).

As landed, both halves are pinned by tests. A loop of 1,000,000 iterations by `TailInvokeFrame`
completes with `maxDepth` set to 1, and mints at least five cells per iteration for its five locals
(`TailCallVmTest.ADeepSelfTailLoopRunsAtConstantActivationDepth`: 13 seconds and about 330 MiB on
the machine it was measured on, once the call read its descriptor once; it took 22 to 70 seconds
before). Two facts the first design did not have: `maxBackingCells` is a *cumulative* count over the
VM's life and is never decremented, so a bare VM stops a long loop at its default of 1,048,576 cells
in total, and the module runtime sets it to the maximum and leaves the call's cell ceiling as the
cap (`V/module_runtime.cpp`, "a lifetime total the VM never decrements"); and a loop through the
module ABI at the default depth of 128 runs 10,000 iterations and reports at least 50,000 cells in
`Usage`.

### 8.4 Interaction with landed code

- The frame stack is `activationFrames_`, one of the 18 tables of PR-20, and a `ChoicePoint`
  snapshots and restores it whole (`V/vortex_vm.hpp:490-540`, the macro; `activationFrames_` is
  `Transient, Restored` at `:515-516`). Backtracking into a choice point taken before the tail call
  therefore restores the popped frame: the tail call needs no special undo for it.
- `ReturnFrame`'s result forwarding and the tail path share the pop and the typed-register erase in
  one helper, `FrameJournal` (`V/vortex_frame_journal.hpp`), which is also the rollback.
  `invokeFramePrepared` gained an overload over an already parsed `FrameDescriptor`: every call
  reads its descriptor to check its actuals, and the tail path would have read it three times
  (profiled: the read was half of a tail loop's time), so a call now reads it once, and the existing
  `InvokeFrame` path reads it once instead of twice.
- `program_export.cpp` and `held_closure.cpp` each name `TailInvokeFrame` beside `InvokeFrame` as a
  row whose first operand is a frame descriptor, so export relocates it and a held closure's capture
  follows it. Neither is in PR-27's list; both are one added condition, and without them a program
  holding the row would export a descriptor operand as a number.
- The step's "frame body ended without ReturnFrame" check (`V/vortex_vm.cpp`) exempts a tail row,
  which ends its frame as `ReturnFrame` does.
- The sandbox golden file (§4.3) classifies both rows `allow core` (a call is a call), in the file
  and in `isolatedDecision()`; `Isolated` and `Full` admit them only where the runtime has enabled
  `ext.tail-call`, and `Sealed` refuses them as not `meshRunnable`. The template golden file lists
  both as `not-mesh-runnable`.
- The write scan, the budgets, and cancellation are unchanged: a tail loop spends cycles and fuel
  like any loop, and a stop token stops it.

### 8.5 Threat model

None added, with one point stated so nobody reads the extension as a resource exemption. A tail loop
escapes the depth limit (`vortex.call.max_depth`) and nothing else: cycles, fuel, cells, and the
instance quota all still apply. A test pins that an unbounded tail loop ends as `Budget`.

### 8.6 Format and version impact

Two opcode ordinals appended after the last row at landing; the integers are persisted in cells, so
they are append-only and no ops-format bump is needed (the existing precedent is `IsAbsent` and
`IsNumber`, "appended to preserve persisted opcode-kind integers", `V/opcode_kind.hpp:381-396`). The
mesh artifact is unchanged (the rows are refused at seal). The extension id gates the rows (§3.3).
Ordinals are assigned in landing order among the cards that append rows (§12.3). As landed the rows
are 111 and 112, the ops format is still 8, `kModuleManifestFormat` is still 1, `kAbiVersion` is
still `{1, 0}`, and no `ModuleId` or fixture moved (`TailCallRowsTest.NothingPersistedChanged` pins
the three constants).

### 8.7 Tests

As landed: `tests/xuzz/vortex_tail_call_test.cpp` (new, 37 cases in five suites), a recipe for each
row in `opcode_roundtrip_test.cpp` (the row runs live, exported and promoted, and reloaded), and the
pinned counts of `opcode_tables_agree_test.cpp` and `module_sandbox_test.cpp`. The VM suites build
frames by hand; the module suites go through the Context.

| Area           | Case (suite `.` name), and where it differs from the first design                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     |
| -------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Depth          | `TailCallVmTest`: a self tail loop of 1,000,000 iterations with `maxDepth` 1; the stack is sampled at every step of a 50-iteration loop and never exceeds 1; the same recursion by `InvokeFrame` fails "activation frame depth limit exceeded" naming `Depth` while the tail form of 10,000 iterations passes under the default 128. Mutual tail calls (`isEven` and `isOdd`, 100,000 and 100,001) alternate at depth 1.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                              |
| Results        | The result reaches the original caller's slot and its continuation (the next op runs); a `Stream` result forwards through a tail call (`x`, `y` come out in order); a result-port count or kind mismatch is refused naming it.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        |
| Refusals       | `TailCallVmRefusalTest`: no active frame, wrong arity, a result-port count and a kind mismatch, a successor, an output, an owned mutation group, an owned active guard, an owned guard scope, and a `TailApplyClosure` outside a frame or out of the closure's arity. Each refusal names the row; all but the group case leave every table and the arena as they were (a failed step aborts the cursor's open groups, which is the existing unwind). The participating-guard and pending-validation refusals are code (`tailTarget`) with no test of their own: the arrangement needs a mutation under a guard under a group.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                         |
| Backtracking   | `BacktrackingRestoresTheFrameTheTailCallReplaced`: a choice point taken inside F, F tail-calls G, G fails: F's frame is back and its alternative returns to the caller. `TheTailCallRollsBackAtEveryStatement` arms the frame failpoint at every statement of the step (the pop and the push) and requires the tables and the arena to match each time.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                               |
| Cells          | `AnUnboundedTailLoopEndsAtCyclesAndStaysResumable` (`Budget` naming `Cycles`, depth still 1), `TheCellCeilingEndsALoopAndLeavesTheFrameInPlace` (`Budget` naming `Cells`), and the module-level `TheCellsBudgetEndsALoopNamingCellsAndTheScopeRecovers` for both dimensions; the cells minted are checked to be at least the locals per iteration (§8.3).                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                             |
| Closures       | `ATailAppliedClosureSeesItsCapturesAfterThePop` (a local computed in the replaced frame is the capture, and the sum is right after the pop); `ADeepLoopThroughTailApplyClosureRunsAtConstantDepth` (20,000 applications of a closure to itself at `maxDepth` 1).                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                      |
| Stops          | `AStopMidLoopLeavesTheLoopResumableAtConstantDepth` (a cycles budget, then a requested stop, then the loop resumes and finishes); the module-level `AStopTokenCancelsALoopAndLeavesNothingBehind` (a token already requested, and one requested by another thread while the loop runs) restores the tables and the cell count.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        |
| Gate           | `TailCallModuleTest`: a module with a tail row and no `ext.tail-call` listed is `Malformed` naming the id; on a runtime that has not enabled it, `Unsupported` with `ExtensionDetail{"ext.tail-call"}`; a tail row with a successor, and one outside every frame body, are `Malformed` at `finish`; the loop runs through the ABI at the default depth, and under an `Isolated` instance with strict opcode decoding.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                 |
| Sandbox        | `TailCallSandboxTest`: `Sealed` refuses both rows as not `meshRunnable`; `Isolated` and `Full` admit them only with the extension on; the golden file and `isolatedDecision` agree (`SandboxGoldenTest`, 94 allowed and 19 denied); neither row is legal in an inline template. `OpcodeTablesAgreeTest` runs the mesh, the export and the operand-count checks over the two rows with the rest.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                       |
| VLACE (step 2) | **Landed.** `VlaceLowerKernelTest`: a tail-recursive `loop n = if n == 0 then 0 else loop (n - 1)` over 100,000 evaluates (`ATailRecursiveLoopRunsFarBeyondTheFrameBudget`); the tail position of a `case` arm, a `let` body, and a closure's own capture after many tail-replaced iterations are each pinned at a smaller count past the frame-depth budget; an unbounded tail loop still ends at the cycle budget, not a hang (`AnUnboundedTailLoopStillEndsAtTheCycleBudget`); the non-tail `count 100000` is still `BudgetExhausted` (`vlace_lower_kernel_test.cpp`, `RecursionDeeperThanTheFrameBudgetIsRefusedCleanly`), and so is a non-tail divergence reshaped from `loop x = loop x` to `loop x = 1 + loop x` once the first became a tail call itself (`DivergentRecursionIsABudgetErrorNotACrash`, `RunsRestoreTheVmLimitsTheyRaised`; the same reshape in `tests/xuzz/mesh_evaluator_test.cpp` was not needed there, since that test already bounds a self-tail loop by a 50,000-cycle budget, not by depth). `VlaceModuleTest.ThePreludeModuleFinishesIntoAContext` enables `ext.tail-call` on its runtime before `finish`, because the prelude's `foldl`, `drop`, and `find` are tail-recursive once lowered this way. |

### 8.8 Card

**OAF-25 — `ext.tail-call` (L). Status: both steps landed.** Depends on OAF-12 (landed) and OAF-34.
Files of step 1, as landed: `V/opcode_kind.hpp`, `V/opcode_table.hpp`, `V/vortex_frames.cpp`,
`V/vortex_closures.cpp`, `V/vortex_vm.{hpp,cpp}` (PR-27); new `V/vortex_frame_journal.hpp` and
`V/vortex_tail_call.cpp`; `V/module_verify.{hpp,cpp}` and one call in `V/module_runtime.cpp`;
`V/module_sandbox.cpp`; `tests/samples/vortex/sandbox_isolated.txt` and `template_legal.txt`; the
two one-line additions of §8.4 (`V/program_export.cpp`, `V/held_closure.cpp`); and
`tests/xuzz/vortex_tail_call_test.cpp`. Edge behavior: a module that does not use a tail row is
unchanged in id and cost, and nothing persisted changed (§8.6). No composition root enables
`ext.tail-call` by default, as none enables `ext.sandbox`: a host (or a test) that wants it calls
`runtime.enableExtension("ext.tail-call")` before the module that needs it is linked through a
`Context` (`finish` or `verifyAndLink`); VLACE's own direct evaluation (`evaluateExpressionOnVm`,
`evaluateProgramOnVm`) runs the VM straight, with no `Context` in the way, so a tail row there runs
unconditionally, the same as the VM-level `TailCallVmTest` suite's hand-built frames.

Step 2 landed as `X/vlace/tail_position.hpp` (new, the cross-card declarations: `lowerExprTail` and
the per-card `lowerIfTail`, `lowerCaseTail`, `lowerLetTail`, `lowerAppTail`, `lowerDollarTail`, kept
out of `lower_cards.hpp` as that header's own comment asks of a later addition),
`lower_dispatch.cpp` (`lowerExprTail`'s dispatch), `lower_scalars.cpp`
(`lowerIfCore`/`lowerIfTail`), `lower_data.cpp` (`lowerCaseCore`/`lowerCaseTail`),
`lower_kernel.cpp` (`lowerLetCore`/`lowerLetTail`, `applyToTail`, `emitTailApplyClosure`, and
`buildClosure`/`buildThunkClosure`/`buildLambdaClosure` lowering their own tail position through
`lowerExprTail`), `lower_modules.cpp` (`addExtension(kTailCallExtension, true)` when a program's
lowering used a tail row), and `lower_context.{hpp,cpp}` (`LowerContext::abandonTail` and
`LowerState::usesTailCall`). A function body, the arms of a tail `if` and `case`, and the body of a
`let` are each lowered by `lowerExprTail`; an application that is not a saturated constructor is the
tail call itself (`TailApplyClosure`), built exactly as `applyTo`/`emitApplyClosure` build an
ordinary one; every other form falls back to the ordinary `lowerExpr` + `toWhnf`. What step 1 said
step 2 must know held: a tail row ends its frame (so the body function that already emitted
copy-and-`ReturnFrame` unconditionally now skips both when its own tail position reported
std::nullopt, "ended"); a tail position behind a `let` is still a tail call; and VLACE's frames own
no guard, scope, or mutation group, so the design's standing caveat about those never applies.

One gap the design did not foresee (§2 finding 8 predicted the thunk/laziness interaction correctly,
but not this one): ending a control-flow path with a tail row can leave the structural label a
pattern's mismatch branch or an `if`/`case` join still needs with no `+d.spin` predecessor once more
code follows it, which `VortexCore::hasPipeline` (a structural heuristic: no predecessor, a
successor, so this must be a parameter-pipeline head) then misreads, failing `verifyFrameWrites` as
"an operand carries a parameter pipeline" on an ordinary branch -- found by
`VlaceModuleTest.ThePreludeModuleFinishesIntoAContext`, since the landed prelude's `foldl`, `drop`,
and `find` are themselves now tail-recursive. `LowerContext::abandonTail` (lower_context.cpp) closes
it without touching the VM or the verify heuristic: the cell it leaves as the block's `tail` is a
fresh, otherwise unreferenced one that only ever receives a `+d.spin` edge (so the next label placed
has the predecessor `hasPipeline` expects) and is never itself `+d.spin`-reachable from the frame's
entry (nothing points to it), so the write-safety walk never visits it and never asks whether it,
too, looks like a pipeline head.

Tests, all in `tests/xuzz/vlace_lower_kernel_test.cpp` unless named otherwise: a tail-recursive `if`
over 100,000 iterations (`ATailRecursiveLoopRunsFarBeyondTheFrameBudget`); the same shape through a
tail `case` and through a `let` body, and a tail-called closure's capture surviving many iterations
(`ATailRecursiveCaseRunsFarBeyondTheFrameBudget`,
`ATailCallThroughALetBodyRunsFarBeyondTheFrameBudget`,
`ATailCalledClosureSeesItsCaptureAfterManyIterations`, each at 5,000 iterations, an order of
magnitude past the 512 frame-depth budget); an unbounded tail loop still ending at the cycle budget,
not a hang (`AnUnboundedTailLoopStillEndsAtTheCycleBudget`); and the existing non-tail-recursion
pins preserved by reshaping the one case each that would otherwise have become a tail call itself
(`DivergentRecursionIsABudgetErrorNotACrash`, `RunsRestoreTheVmLimitsTheyRaised`): `loop x = loop x`
to `loop x = 1 + loop x`, so the non-tail frame-depth refusal they pin is still what runs.
`RecursionDeeperThanTheFrameBudgetIsRefusedCleanly`'s
`count n = if n == 0 then 0 else 1 + count (n - 1)` was already non-tail (the recursive call is an
operand of `+`) and needed no change. `VlaceModuleTest.ThePreludeModuleFinishesIntoAContext`
(`tests/xuzz/vlace_module_test.cpp`) now enables `ext.tail-call` before `finish`, as a host that
wants it must.

### 8.9 `ext.tail-call.cell-result` (TAILGEN-b, approved 2026-12-17)

A VQL frame returns a `Stream`; a vlace closure returns a `Cell`. The plain `ApplyClosure` accepts
either, and a tail row refused the pair, so a loop through a closure VQL cannot name (continuation
passing, `$k($v)`) stayed one frame deep per call. Deleting the kind check is not the fix:
`ReturnFrame` wrote each result by the *returning* frame's kind, so a Cell result would have been
set as a reference beside the live empty stream VQL cleared at the destination, and the reader,
which reads a stream first, would have lost it silently. The write has to follow what the caller
expects.

- **VM.** `ActivationFrame` gains `expectedKinds` (empty means the descriptor's own) and
  `resultKind(index)`. `tailInvokeFramePrepared` accepts `(callee Cell, replaced Stream)` and pushes
  the callee with the kinds its caller reads; a tail chain forwards the replaced frame's
  `expectedKinds`, so a chain Stream, Cell, Cell keeps asking for a stream. `ReturnFrame` writes
  each result in that kind: a Cell result of zero or one cell is a stream of zero or one, so the
  adaptation is total and needs no run-time test of the data. The cardinality bound of a `Cell` port
  is still checked on the callee's own port. The field rides the `shared_ptr<const ActivationFrame>`
  a `ChoicePoint` snapshots, so backtracking into a choice point taken before the tail call restores
  the frame with its kinds and no new table. The reverse pair (callee `Stream`, replaced frame
  `Cell`) stays refused, and the refusal now names the direction ("returns a stream where the
  replaced frame's caller reads a cell"): a stream may hold more than the one cell a Cell reader
  takes.
- **The extension id.** `ext.tail-call.cell-result` (`kTailCallCellResultExtension`,
  `V/opcode_table.hpp`, beside `kTailCallExtension`). It adds no row, so `OpcodeInfo::extension`
  names nothing and `checkOpcodeRows` has nothing to check; the gate is the module's own list. A
  module that relies on the adaptation lists it with `required = true`, and `checkExtensions`
  (`V/module_extensions.cpp`) refuses it by name, `Unsupported` with `ExtensionDetail`, at `finish`,
  `verifyAndLink` and `instantiate` on a runtime that has not called
  `Runtime::enableExtension("ext.tail-call.cell-result")`. Nothing in the VM reads the registry: a
  bare VM with no runtime in front of it adapts unconditionally, as it runs a tail row
  unconditionally (§8.4). `verify` cannot tell a `$f` tail row from a `$self` one (both are
  `TailApplyClosure`), so the requirement is the producer's declaration; VQL declares it only when
  its compile emitted a tail application of a closure other than the frame's own `$self`, so a
  module with only `$self` and def rows is unchanged in id and cost.
- **Version.** No `kAbiVersion` bump, no opcode, no ops-format bump, no `ModuleId` change for any
  module that existed: the loosening is monotone (no program valid before changes meaning), and the
  extension id, not a number, is what an older runtime refuses by name.
- **Tests.** `TailCallCellResultTest` (`tests/xuzz/vortex_tail_call_test.cpp`): a Cell closure
  replacing a Stream frame at `maxDepth` 1 answers a stream; a callee that answers nothing answers
  an empty stream; a chain Stream, Cell, Cell forwards the kind; a choice point taken before the
  tail call restores the frame; the reverse pair is refused naming the direction.
  `TailCallModuleTest.ARuntimeWithoutCellResultRefusesTheModuleByName` pins the gate, and
  `VQLModuleTest.AClosureTailCallRequiresTheCellResultExtension` the producer's declaration.

## 9. `ext.linked-calls` (OAF-23)

### 9.1 Purpose and first consumer

Let one module's code call an export of a dependency directly, with a call that is part of the
module's own code and its `ModuleId`, instead of through `resolve` and `invoke` (core §6.5). The
core tier forbids it because a module's code holds no cell of another module (core §6.4). The owner
ruled on 2026-12-13 that the extension may not let code name any version in a module's history,
because that would let an attacker target a bug that a later generation patched, and that its design
must say which versions a link may name and how superseded or revoked versions are refused.

First consumer, stated honestly. The compilers that would emit a link do not exist yet: VQL and VPL
have no import syntax (U-Q4, which OAF-23 carries as step 2), and VLACE's import of a module is
refused today because the importer's closure would copy the dependency's code
(`X/vlace/lower_modules.cpp:143-153`, pinned by `VlaceModuleTest.AnImportingModuleIsNotBuiltYet`,
`tests/xuzz/vlace_module_test.cpp:117`). VLACE's exports are `Data` thunks, not frames, so the call
form below does not serve them (E-Q10). The verified path that needs no invented consumer is a
caller module built by hand with `ModuleBuilder`, as `tests/xuzz/module_lifecycle_test.cpp` builds
its fixtures, calling a real VQL library export (the per-def exports of
`X/vql/compile_module.cpp:197`, OAF-15: a `Generator` over `FrameRoutine`, shared code, whose
descriptor is a closure descriptor). Step 2 then makes VQL's own compiler emit the link for an
import.

### 9.2 The version rule

A link may name exactly one version of a dependency: the one that, at the moment of the check, is

1. a module cell on the context's live `d.stdlib` rank, and
1. the last live cell at its `ModulePath` (`findModuleByPath`, `V/module_loader.cpp:283-290`, the
   same definition `publish` uses for `replaceExistingPath`, `V/module_runtime.cpp:3089`), and
1. not in the host's revocation list (§9.4).

It never names an older generation, even one that stays on the rank because a published dependent
pins it (core §6.7), and never a retired one. The manifest rule is unchanged and is part of the
check: a link must name an id that is a dependency record of the same module, so a link is both
exact (one id) and current (that id is the live one at its path). A module built against `D@v1`
links only while `D@v1` is current. When `D@v2` is published at the path, every link to `v1` stops
resolving, and the dependent must be rebuilt against `v2`, which is a new `ModuleId` for it. That is
the price, and it is the owner's rule. Ordinary `resolve` and `invoke` of `v1` keep working, as core
§6.5 says: the rule belongs to the extension and does not change the core.

**Refused by name.** A link that fails is `FaultKind::Unresolved` with a `LinkDetail` that names the
id it was asked for and why: revoked (with the record's reason) or superseded (with the id that is
current). The message reads, for example, `lib:caller links lib:dep 3f9c...: superseded by 81ab...`.

### 9.3 ABI surface

```cpp
// module_abi.hpp
enum class LinkRefusal : std::uint8_t { Revoked, Superseded };
struct LinkDetail {                      // an appended FaultDetail alternative
  ModuleId target;                       // the id the link names
  LinkRefusal why;
  std::optional<ModuleId> current;       // Superseded: the id that is current at the path
  std::optional<ModuleRevocationReason> reason;   // Revoked: the record's reason (§9.4)
};
```

**In a module.** The call site's operand names the dependency by a **reference cell to the
dependency's binding record** (core §6.2: `dependency +d.module.binding`, whose text is the remote
export name and which carries `+d.module.arity` for a predicate). Nothing new is stored in the
manifest: the dependency's exact id and the remote key are already a binding record, and the
reference cell is owned by one call site (core §6.3, form 3), so many calls to one export are many
reference cells and not a fan-in of links. The reference does not name a cell of the dependency, so
core §6.4's rule that code holds no cell of another module is kept. The digest therefore gains the
call sites: the closure walk numbers a binding record that a reference names, reads its dependency
parent through the `d.module.binding` back-edge, and stops at `M` as it does for any anchor edge.
**Argued, not run:** that two modules with equal code and bindings hash equal, and that a module
with no linked call keeps its id. The card's first test settles it; if the walk's handling of a
manifest record fails the identity tests, the fallback is a dedicated link record on one new
dimension, `d.module.link`, kept out of the manifest part.

**The opcode.** `LinkedCall` is one appended row, `extension = "ext.linked-calls"`, `Family::Frame`,
`frameCondition` true, not `meshRunnable`, `meshRefusal` "a linked call needs a module registry".
Input 0 is the reference cell to the binding record; outputs are the result slots. The operands
after input 0 are those of the callee's own kind, which `finish` reads from the dependency's
descriptor when it links the module and refuses if they do not match (`Malformed`): for a frame
descriptor, the actuals as for `InvokeFrame` (`V/vortex_frames.cpp:745-757`); for a closure
descriptor, which is what VQL's per-def exports have, the operands of `ApplyClosure` after its
handle: the call mode, the context stream, the count, and the name and value pairs. The host's own
call of such an export shows the sequence the VM runs: a `CreateClosure` of the descriptor with no
captures, then an `ApplyClosure` in `Explicit` mode (`V/module_runtime.cpp:1569-1620`).

**In the VM.** One seam, in the pattern of `setContractExecutor` (`V/vortex_vm.hpp:913`,
`V/vortex_contracts.cpp:26`):

```cpp
// vortex_vm.hpp (PR-28)
using LinkResolver = std::function<std::optional<CellRef>(CellRef binding)>;   // the callee's frame descriptor
VortexVM *setLinkResolver(const LinkResolver &);
```

`LinkedCall` calls the resolver with the binding cell. On an answer it runs the callee's own path
with that descriptor:
`invokeFramePrepared(descriptor, actuals, results, cursor, continuation, opcode)` for a frame
descriptor, and the create-then-apply sequence above for a closure descriptor. On `nullopt`, or with
no resolver installed, it fails with an untyped failure whose `failingClause` is the opcode cell,
which is what every VM site does; the context then builds the typed `Unresolved` fault from its own
record of why it refused, as it already derives `blame` from the failing clause (core §7.7). The VM
learns no ABI type, so `V/` keeps no include of `module_abi.hpp`.

**In the context.** The context keeps a table from binding cell to its call-site record (the owning
module's id, the dependency id, the remote key), built when a module is published or imported. It is
a context table, not a VM table, so it is not one of PR-20's 18; a collection rekeys it with the
rest of the registry. The resolver answers by the rule of §9.2, caches the answer per binding cell,
and drops the cache when the **link epoch** changes. The epoch is one integer that `publish`,
`retire`, and a change of the revocation snapshot advance; the VM-side cost of a linked call is one
integer compare against the cached epoch.

**Callee kinds.** A `Routine` or a `Generator` over `FrameRoutine` (form A, core §9.1), whose frame
or closure descriptor takes no capture inputs: shared code that runs from the dependency's published
cells with its locals as activation cells, so the write scan covers its range (core §6.4).

**Image callees** (added after v1, OAF-23 follow-up). A `Routine` or `Generator` over `WingRoutine`
(a Vicon procedure) and a `Fragment` (a VAgent `def`) run from a per-root image, so the published
cells never execute. `resolveCallTarget` reports them with `image = true`, form `Closure`, the
export's entry as `descriptor`, and one formal per required parameter; a frontend lowers the call as
it lowers a closure's (explicit actuals, a stream answer). In the VM, a resolved descriptor that is
neither a frame nor a closure descriptor goes to a second seam beside the resolver,
`setImageLinkPlanner`: the context finds the dependency's image in the closure of the instance whose
invoke or pull is running, checks its sandbox, writes the arguments to the export's inputs (a
fragment's go through the host's `RunCall` and `RunResume` trampoline), and answers a plan: the op
to start at, and where the callee's turn ends (a wing generator's yield `Halt`, the trampoline's
`Halt`, or the end of a wing routine with no yield point). The VM runs the callee on the calling
cursor, as a live image call in the cell table `imageCalls_`, which choice points snapshot like the
other restored tables, so backtracking into a callee's choice point makes its call live again. A
callee's cuts stop at its call's base. Calls nest as deep as `vortex.frame.max_depth` allows,
counted together with activation frames; code from an image that is still running is entered again
only by a call that collects its answers (below). An argument may hold several values, or none
(amended 2026-12-23, owner's choice): the callee is called once for each combination of the
arguments' values, the last argument's varying fastest, as goal-directed evaluation resumes its last
generator first. The combinations still to run wait on a choice point whose alternative is the
call's op, which the callee's exhaustion lands on; they are kept by that choice point's identity
outside the snapshots (`imageCallResumes_`). An argument with no value calls nothing: the hand-back
form fails and the collecting form answers an empty stream.

**Two forms** (amended 2026-12-23, owner's choice of the hand-back). `LinkedCallEach` (row 135, the
same operands) succeeds once per answer: each value the callee yields reaches the caller as a
one-item stream while the callee's choice points stay, the caller's backtracking resumes it for the
next, and its exhaustion fails the call. Its writes stand until the caller backtracks past the call.
A routine or fragment answers once and its choice points are committed. Vicon and Vprolog lower a
linked call to it under their existing retry idiom, and VAgent takes the first answer and cuts the
rest, so a generator runs only as far as its answers are read. `LinkedCall` collects: it pushes a
sentinel whose alternative is the goal sentinel, keeps each answer aside (outside the choice
snapshots) and backtracks for the next, and when the callee is exhausted the sentinel has undone the
callee's writes and the answers go to the caller as one stream, with no cap beyond the run's own
budgets. A value naming a cell the callee made is made again when it is a term or has links (see
compound values and linked cells below), and refused otherwise, because that cell is gone with its
writes. VPL and VLACE take a stream as a value, so they use this form, as VQL does wherever it needs
the whole stream.

**Collections that outlive backtracking** (amended 2026-12-23, owner's choice). The caller's side of
the hand-back is two rows under the same extension. `Collect` (row 136; in: the end op as a control
target, a mode, a limit; out: the result) pushes a sentinel whose alternative is the end and opens a
collection on the cursor, kept outside the choice snapshots with the collecting `LinkedCall`'s.
`Keep` (row 137; in: what to keep, read as `StreamAppend` reads its operands) adds to the innermost
open collection and goes on. When backtracking reaches the sentinel, the result is written (mode 0:
the kept cells as a stream; mode 1: how many; mode 2: a copy of each kept term as it was when it was
kept, its unbound variables fresh, which is what `findall/3` needs) and the run goes on at the end;
when the limit is met, `Keep` cuts to the sentinel and backtracks to it at once. A kept cell made
after the sentinel is gone with everything else made there, so `Keep` also records the value it
held, and its links, which are made again; one that held neither is refused. VQL lowers a path step
that calls a linked generator as a stage of its fused nest: a choice point past the stage, a
`LinkedCallEach`, the later stages over its one-item answer, and a `Fail` for the next answer, all
inside a `Collect` whose `Keep` takes what the last stage yields. `count()` after it keeps only the
count, and `first()` of such a path sets a limit of one, so a generator runs only as far as the path
reads.

**Plain runs** (amended 2026-12-23, owner's choice of a scratch instance). A plain run has no
instance whose image an image callee could run in. Its frontend lowers the call as a module build
would, through `abi::plainImageLink`: the binding row hangs from a dependency record of a caller
cell of its own (no manifest), and the VM's `preparePlainImage` asks the context, before the run,
for a scratch instance of the callee's module, unconfined and with no grants, its initializers run.
The planner, finding no running instance, uses the scratch instance whose closure holds the callee,
and when the outermost run that used it ends (`setRunEndHook`) the context drops it, so the next run
gets a fresh one, unless a choice point is left that could resume into it (a Vicon program answers
one result per run, resumed across runs), in which case it waits for a run that leaves none. The
context asks the host about each capability the module requests (`ContextOptions::grantToPlainRun`,
amended 2026-12-24): a granted one confines the scratch instance as a grant at `instantiate` would,
and a required one that is refused refuses the call. A host that answers nothing grants nothing. A
VM no context runs is refused. A frame callee whose own code reaches image code, in a module it
imports or one further on, gets a scratch instance of its module too (`preparePlainCall`), so a
plain run calls through a chain of modules. The Vicon and Vprolog compilers make a VM of their own
unless they are given one; given the context's, their plain programs call image code too.

**Linked values** (amended 2026-12-24, owner's choice of lazy shared values). Code in a module never
holds a dependency's cell (core §6.5), so a module that reads another module's *value*, not only
calls its code, reads it through a third row under the same extension. `LinkedValue` (row 138; in:
flags, a reference, a payload namespace; out: a reference to the value) asks the context's value
linker, which the VM holds as it holds the link resolver. With the `linked` flag (1) the reference
names a binding row, resolved as a linked call's is (the generation current at the dependency's path
and not revoked, §9.2, §9.4), and the answer is the root of the named payload of the export the row
names, or its definition entry when no payload is named. Without it the reference names a cell of
the running module. With the `instance` flag (2) the answer is instead the running instance's own
cell for that value: a value with state, such as a lazy thunk that its first force writes, is then
never written where it is published (core §6.4). The context makes those cells blank when it makes
the root instance, one per value for the whole closure, so a dependency's own code and its importer
share one; a plain run's are its scratch instance's, and a run that reads such a value with no
instance made for it is refused. The frontend fills the blank cell; its writes are trailed like any
other, so backtracking past them leaves it blank again. `publish`, `instantiate` and every read
check the binding as a linked call's is. VLACE is the first consumer: a module build lowers each use
of an imported function as a linked `LinkedValue` of the export's `vlace.value` payload, so the call
stays lazy (core §11.6); a use of a constant adds the `instance` flag, and reads the template
through a second, plain linked `LinkedValue` only when its cell is blank. `ext.lazy`'s rows (§18)
are 140 to 143.

**Predicates** (amended 2026-12-24, owner's choice of open arguments). A `PredicateSet` export is an
image callee of its arity, keyed by name and arity (`+d.module.arity` on the binding row). Its
clauses compile to a frame when an instance is made: every predicate a member of the closure
imports, and in a plain run's scratch instance every predicate the module exports. The planner
enters that frame, so the predicate runs among its own module's predicates and the two modules'
names stay apart. A call passes every argument, and the caller may leave any of them open: `_` in
VQL, VPL, VLACE, Vicon and VAgent lowers to a `MakeVar` whose variable is passed like a value, and a
Vprolog importer passes its own variables, which the predicate binds in place. Each solution is one
answer:

| Open arguments | The answer                                             |
| -------------- | ------------------------------------------------------ |
| none           | `true`                                                 |
| one            | that argument's value                                  |
| several        | the term `Tuple(...)` of them, in order, a VLACE tuple |

A name exported at several arities is one import; the number of arguments a call writes picks the
predicate. VPL can write one or two arguments. An agent leaves at most one open and reads it as an
`Int`, and with none open the call is a `Bool`; a call with no solution fails its body, as any call
with no answer does. Anywhere but in an argument of an imported predicate `_` keeps what it meant,
which in VLACE is a refusal.

An import may write a signature with one argument fewer than the predicate has: its last argument is
then the answer, and no call writes `_` for it. `twice(F, X, Y)` as `"(Int -> Int) Int -> Int"` is
called `twice(f, 5)`. A Vprolog importer still writes the answer as the last argument, and its
signature is how it passes a predicate of its own to another module's: a name alone means the
callee's own predicate.

A predicate takes a lazy value in every position and evaluates it where one of its clauses needs it
(§18.6): a predicate another module calls is always compiled for that, since any language may call
it later. What a solution gave an open argument is evaluated whole before it is answered, unless the
caller asks for a lazy answer, as a Vprolog goal that may meet lazy values does.

**Views** (amended 2026-12-24). A VPL module exports beside its `View` `v` a `Generator` `v.cells`
of no arguments (`abi::viewCellsKey`), whose code runs the program and yields the cells the view
presents, in its order: reversed and bounded axes as the view has them, the last axis varying
fastest. Importing `v` links to it. It is a call of no arguments in Vicon, VQL, VAgent and Vprolog
(`v(X)`), and a value in VLACE (the list, read when it is used) and VPL, where the bare name with
nothing on either side is the noun (`1 + v`, `(v) + 1`). An enclosed result has no `v.cells`, and
its import is refused as a `View`.

**Compound values** (amended 2026-12-24). The value that crosses a call is a scalar or a logic term:
a functor cell with its arguments on `+d.grab`, then `+d.step`, and a list as `.` and `[]`.

- **Vprolog** passes and receives terms as they are. An argument written as arithmetic is evaluated.
- **VLACE** converts at the call, both as caller and as callee: an evaluated constructor value is
  the term of its name and fields, and a term is the constructor of its name and arity (`Cons` and
  `Nil` are `.` and `[]`). A nullary constructor other than `Nil` crosses as its name and comes back
  as a string, since a term of no arguments is an atom. An unbound variable and a closure cross as
  they are.
- **VPL** spreads a list into its rank and holds any other compound answer, and a list inside a
  list, as an enclosed box. An unbound variable stops the run.
- Where the callee takes a lazy value, VLACE converts it a layer at a time, as it is read, and a
  lazy term passed to a VLACE function becomes a lazy value there in the same way (§18.6).
- **VQL and Vicon** have no constructors: an answer is the term's cell, and VQL reads its parts by
  their links.

A compound answer that a collecting call or `Keep` holds is copied out of the arena and made again
after the sentinel undoes the callee, with a variable that occurs twice staying one variable.

**Arguments of several values, for every callee** (amended 2026-12-24). A VLACE function is a frame
callee, so its own code keeps the rule the planner keeps for image callees: it is called once for
each combination of its arguments' values, the last argument's varying fastest, and an argument with
no value calls nothing. A parameter whose type is a list takes its argument whole instead: the
values become one list, and an argument that is one list already is that list.

A routine of the standard library that takes a list, such as `std:list`'s, has a stream port for it.
VQL, VPL, Vicon and VAgent pass their several values there. VLACE and Vprolog build a list out of
cells, so they pass its elements, and any other value as a list of one (added 2026-12-24).

**Booleans** (amended 2026-12-24). Vprolog writes truth as the atoms `true` and `false`; the other
five have a Boolean scalar. A Boolean that reaches a clause is its atom, `true` or `false` passed to
another language's export is a Boolean, and a predicate's one open argument that is bound to either
atom answers a Boolean. A Boolean inside a term is left as it is, and unifies with the atom.

**Text a callee writes** (amended 2026-12-24). A callee that prints or reads asks the host with
`HostRequest` (runtime design §3.4), and a linked call runs on the calling cursor, so what it writes
reaches the host of the program that began the run, whatever languages lie between. It is no result
of the call: a Vicon procedure yields its answers alone, and a VLACE function whose answer is an
`IO` action performs it and answers its value. This took the place of the payload `abi.output`, by
which a link to such an export was refused.

**Where a program's modules come from** (added 2026-12-24, amended 2027-01-01). `ModuleHost`
(`apps/common/xanadu/module_host.hpp`) gives each standalone program (`vortex`, `vquery`, `vpl`,
`vlace`, `vicon`, `vprolog`, `vagent` and the compilers) one runtime with `ext.linked-calls`
enabled, one context whose VM the program runs on, and the sources of its imports.

`ModuleSearch` (`module_search.hpp`) finds them. `lib:a/b` is the file `a/b` with the extension of
one of the six languages (`.vql`, `.vpl`, `.vlace`, `.icn` or `.vicon`, `.pl` or `.vlog`,
`.vagent`), or a folder `a/b` that the module was saved in. The part up to the colon says whose
module it is and is not looked up, and a path never leaves the folder it is looked for in. The
folders are, in order:

1. the folder of the file that imports, or the current one for a program that is not a file;
1. each `--library DIR`, in command-line order;
1. each folder of the environment variable `VORTEX_PATH`, which is written as `PATH` is.

The first folder that has the source wins. Two files of one folder that answer to one path are
refused, naming both, and an import may write the extension to say which it means. A saved module is
taken only where no folder has its source, so an older saved copy never answers for a source that
was edited. Two imports of one path that find two different files, as two importers with a file
beside each may, are refused, naming both: a program has one module at a path. This replaced the
option `--with PATH=FILE`, which named each file by hand.

The search is the compiler's. What it finds is compiled against exact module ids, and nothing is
looked up by path when the program runs (module ABI §6.5).

`vortexc` builds modules of any of the languages and prints the file that each, and each one it
imports, came from. With `-o DIR` it saves `lib:a/b` as the store `DIR/a/b`, so that `--library DIR`
finds it. The store holds the modules it was compiled over too, except the standard library's. A
store's text stays in the permascroll of whoever saved it, like that of every store, and is never
erased, so a module whose id is the one already saved is not saved again. A program that takes a
saved module and also finds one that it was saved over has to find the same version of it; otherwise
the import is refused and says to save the module again. A package (§6.8 of the module ABI) is the
form for handing a module to someone else.

`vortex` runs a script of any of the languages through `runScript` (`script_runner.hpp`), and hands
an agent to `vagent run`. It prints what the language's own program prints, and nothing for a script
of definitions alone. A Prolog script proves `main`, or the goal `--goal` gives. A first line `#!`
is no part of a script or a module in any language.

- `--grant PATH=SERVICE` (repeatable) grants the module at `PATH` a host service it requests; every
  other request is refused.

A VAgent module, and the agent that `vagent run --engine=lineage` or a mesh job runs, is compiled by
the compiler written in VAgent (`SelfCompiler`, `vagent/self_compiler.hpp`). The sources of its
stages are built into the programs, and C++ compiles them in each process that needs them, which
takes about 0.7 s and is not repeated for the next module. `runLocally` makes them for each run. The
stages are interpreted, so they are slower than C++ and the time grows with the source: `vortexc`
takes about 9 s for a module of 50 small `def`s in 100 lines, where C++ took 0.7 s. The compiler has a context of its
own, and what it makes is finished into the importer's like any other module. C++ still checks each
source first, because `checker.vagent` lets some mistakes through that the C++ checker refuses, and
it compiles a source that the stages refuse: one with skills, capacities, behaviors or contracts,
which they do not take yet, or a module of `def`s outside any agent. The two compilers make
different cells, so a module gets a new id when it moves from one to the other, and a module saved
over its old version is refused until it is saved again. A module that `vortexc` saved is not
compiled again, whatever language it is in.

Before a program compiles, the modules it imports are built, each after the modules it imports
itself; a circle is refused with its whole path. A module compiles in a context of its own over
copies of its dependencies and is finished into the program's, so neither shares a compiler's
tables. A VQL file exports every `def` that can be exported, a VPL file every name it sets and the
value it ends with as `main`, and a VAgent file's `module` line has to agree with the path. An
import of a definition that its module had to leave out is refused with the reason
(`VortexVM::whyLeftOut`). `vagent run` gives each actor a module context over its lineage
(`ActorOptions::makeContext`) with the same modules, and makes their scratch instances ready before
each turn. The context never reclaims cells (`ContextOptions::hostUsesArena`), because the compilers
and plain runs that share its arena keep cells that no handle names. A program that imports no
module runs in the same kind of context, so it can still import the `std:` modules, and an import
that is not found says where it was looked for. The desktop app's Vortex host (`VortexHost`) is not
one of these programs yet: it still needs a setting for the folder and a way to ask for a grant.

**Calls from under a guard** (found and lifted 2026-12-24). A VQL `def` with a typed parameter keeps
a runtime guard on it while its body runs, and the VM refuses a write under a guard outside an
atomic mutation group. Code of another language writes its own cells as it works, so an imported
call is one mutation group: the guards are checked when it ends. A call that hands its answers back
one at a time outlives the call, which a group cannot, so it stays outside.

**Signatures** (added 2026-12-24). An export may publish what it takes and answers as one optional
payload, `abi.signature`, and an import may write the same text after a name:

```text
import "lib:geo" (add as plus "Int Int -> Int")
```

A signature is the parameters' types, an arrow and the answer's. A type is `Int`, `Float`, `Bool`,
`Str`, a list `[T]`, a tuple `(T, U)`, a constructor type by its name, a function `(T U -> V)` or
`(-> V)`, or `_` for any value. `T*` as a parameter takes every value of the argument in one call;
any other parameter is one value, and the callee runs once for each. The answer is `T` for exactly
one, `T?` for at most one, and `T*` for all of them. One list passed to a `T*` is its values, unless
it is a `T` itself: `[1, 2]` is one value of `[Int]*`, and `[[1, 2], [3]]` two. An agent, which
takes one answer from a call, has `T*` as a list, with an answer that is a list as one element of
it. An export that publishes one is refused at compile time to an import that contradicts it; what
the import writes is checked in each call, and a value of another type stops the run and names the
argument. The check is a frame of the importing program (`signed_call.hpp`) made of core opcodes, so
it needs no extension. A module that publishes no signature keeps its id. VQL and VLACE publish
theirs from the types the source has.

`as` renames an import in every language, so two modules may export one name. Without a signature
the importer's own habits hold, as the table above has them.

**Compound values** (added 2026-12-24). A list, a tuple and a constructor cross as the term they
are. VPL holds one as an enclosed box, and a matrix as a list of rows. A Vicon variable holds a
reference to it. VAgent holds a list of numbers, texts or such lists as a `List<T>`, which `xs[i]`
and `for` read, and any other in a `Cell`. `std:term` takes a term apart and makes one (`name`,
`arity`, `arg`, `args`, `make`, `list`) for the languages with no syntax for it. An unbound variable
inside a term goes through VLACE as it is; VLACE can pass it on and not look inside.

**What a VPL and a VLACE module export** (amended 2026-12-24 and 2026-12-26). Every name a VPL
program sets is an export, a function in braces as a function of its `⍺` and `⍵`, and a last
statement that sets no name is exported as `main`. What an export reads of `⍺` or `⍵` at the top
level before the program sets them is an argument of it. A view has a second generator beside
`main.cells`, `main.list`, which answers the whole view as one nested list; an import whose
signature answers a list calls it. A VLACE constant is a function of no arguments, read from the
calling instance's own copy.

**Agents** (amended 2026-12-24). A call in an agent's condition is kept out of the run by a
`Collect` limited to one answer, so what the callee changed is undone and the condition stays pure.
`f(x) else v` is `v` when the call answers nothing. Several open arguments of a predicate answer a
tuple.

**Code that is running may be entered again** by a call that collects its answers (amended
2026-12-24; it was refused before). An image keeps its state in its own cells. A collecting call's
sentinel puts back every cell its callee wrote, and the callee's inputs are written after the
sentinel, so the code that waits finds its cells as it left them. A call that hands its answers back
one at a time leaves its writes standing, so it is still refused into a running image. The frame
depth budget bounds how deep the calls nest.

**Functions as values** (added 2026-12-24). A function crosses as a closure of the VM applied under
`ClosureCallMode::Explicit`: a stream of values for each argument in, a stream of every answer out
(`function_value.hpp`). It needs no opcode of its own, since `CreateClosure` and `ApplyClosure` are
what a VQL closure already is.

| Language | Passes                                                                  | Calls one it was given              |
| -------- | ----------------------------------------------------------------------- | ----------------------------------- |
| VQL      | a lambda; the name of a `def` or an import, where a signature takes one | `$f($x)`                            |
| VLACE    | any function                                                            | as any function, curried            |
| Vicon    | the name of a procedure or an import, which a variable may hold         | `f(x)`, with `f` a variable         |
| Vprolog  | a predicate's name, or a goal that lacks its last arguments             | `call(F, X, Y)`, `maplist(F, L, M)` |
| VPL      | braces, `{⍵ + n}`; the name of an import; a verb alone, `fold[+; 0; v]` | `⍺⍺ ⍵`, `⍺ ⍺⍺ ⍵`, `⍺⍺¨ ⍵`, `f[x]`   |
| VAgent   | the name of an import, or of a `def`, which may change plain fields     | `f(x)`, with `f: (Int) -> Int`      |

A signature says which parameter is a function; VLACE publishes it from the type it inferred. A
predicate passed where the function answers a `Bool` may say so by holding or failing. Code that
answers by backtracking is collected inside the call, so a callback may enter the very program that
is waiting for it. A function names cells of the run that made it. It is no value to print, store or
send to another peer, and it goes when the run ends.

**Functions in VPL and VAgent** (added 2026-12-24). `⍺⍺` and `⍵⍵` in a VPL module are functions its
caller passes, as they are the operands of an APL operator, and come before `⍺` and `⍵` in its
parameters: `⍺⍺ ⍺⍺ ⍵` exported as `main` is called `main(f, x)`. They stand wherever an imported
verb may: with one argument or two, in brackets, under `¨`, `/`, `\` and `∘.`, and alone, to pass on
or answer. An answer of several values is a rank, and under an adverb one answer is the element and
several are a list. Such a module publishes a signature, with a function parameter for each, when
every call of one passes as many arguments. Brackets after a single value call the function it
holds, `(adder 2)[5]`, since a single value has nothing to index. A function in braces (added
2026-12-25) is a closure over a frame of its own, which has every cell its code writes and is given
the values of the names it reads, a vector or a matrix as a list; its code is compiled once for each
shape of its arguments, as a module's is (`vpl-array-language.md` §3.1).

An agent writes the type of a function as `(Int, Int) -> Int`. A local holds one, a `def` takes and
answers one, and nothing that outlives the turn stores one. The name of a `def` or an import is that
function wherever a value may stand. A condition calls one as it calls an import, inside a `Collect`
that undoes what it changed (amended 2026-12-25).

**What a `def` called back changes** (amended 2026-12-25, owner's choice; it was refused before). A
function's body runs inside a `Collect`, which undoes what it wrote once it has answered. A field of
the agent that the `def` gives a number, a `Bool` or a string keeps it all the same, as a printed
line stays printed: the turn holds the value outside the arena (`vagent/kept_values.hpp`), behind
the services `agent-keep` and `agent-kept` of `HostRequest`. Before an agent calls out it hands over
the fields that the `def`s it passes on may change, such a `def` takes them when it is called and
hands them back when it answers, and once the call has answered the agent takes them and writes them
itself, so a turn that fails leaves the fields as they were. A call in a condition takes nothing
back. An agent that passes on no such `def` asks for neither service. A `def` that makes cells or
gives a field a list is refused as a value, since the links would be undone, and so is an effect. A
call that is given a function answers in full, so that nothing is left to call the `def` later.

**A function, a shape or a path as an answer** (added 2026-12-24). A collecting call undoes its
callee, and with it the cells of a closure, a shape or a path the callee made. `Keep` and the
collecting `LinkedCall` copy these out as they do a term, a closure with what it captured, and make
them again (`kept_term.hpp`); one that was there before the call stays the cell it is.

**What a Vprolog predicate takes and answers** (added 2026-12-25). A predicate declares its types as
terms, not as text, one for each argument, and the last one is its answer:

```prolog
:- signature(adder(int, (int -> int))).
adder(N, plus(N)).
plus(N, X, Y) :- Y is X + N.
```

The types are `int`, `float`, `bool`, `str`, a variable for any value, `[T]`, `(T, U)`, a
constructor type by its name in quotes, and `(T, U -> V)` or `([] -> V)` for a function. The answer
may be `many(T)` or `maybe(T)`. The module publishes this as the `abi.signature` of the arguments
before the last and an answer, so an importer writes `adder(2)` and no type. Where the answer is
declared a function, each clause ends by making the goal it has there that function, unless another
module already did. Callers inside the program get the function too, and `call/N` takes it. A
function inside an answer, `[(int -> int)]` or a function that answers one, is refused by name, and
so is a declaration that no clause follows. A name exported at several arities is still called by
its arguments alone. An import may be typed the same way, by a text as before or by terms,
`as(map, map((int -> int), [int], [int]))`, whose last is the answer.

**A cell with links as an answer** (added 2026-12-25). `Keep` and the collecting `LinkedCall` copy a
cell the callee linked with every cell its links lead to that the callee made, and link the copies
as those were, on every dimension but the engine's own; so `one(5)/+d.x` finds what `one` linked,
whoever calls it, and so do an argument of a term, an answer of `findall/3` and what a function
captured. Each answer is as it was when it was given. Answers that share cells share the copies, so
the cells of one chain, answered one after another, are one chain still, but a chain that changed
between two answers is copied for each. To tell, the arena journals the cells written while such a
collection is open (`ArenaManifold::watchWrites`), and a chain of which none was written is not
looked at again: answering its `n` cells takes `n` steps and not `n²`. A cell from before the call
is not copied. It is linked to the copies where its own end is free, which is what a link to it made
by the callee needs; the first answer that names it has it when several do. Any other change to it
is undone with the rest of the call.

**Shapes and paths in every language** (added 2026-12-24). A shape or a path is a value a language
passes whole: its handle has a `+d.grab` link to itself, which is how each of them already told a
term or a closure from a number. `std:shape` publishes signatures, so an agent has a `Bool` from
`holds` and a `Cell` from the rest. A routine that follows the links of a cell needs the cell and
not a copy of its value, so what one import answers straight to another, `holds (iota 4) s`, goes as
the cell it is in every language, and so does what a name was bound to in between (runtime design
§7.2, `origin.hpp`).

**Mesh jobs** (added 2026-12-24). A worker runs a source job in a module context over the job's
snapshot, so a program there may import any module the snapshot holds. A module it does not hold, or
one that is revoked, is refused by name; the job's cycle limit counts the callees' steps too. A
compound answer crosses whole in every language, an agent's variable that holds nothing reads apart
from one that holds an empty text, a shape or a path reads as `<shape>` or `<path>`, and a function
is refused as a result. The messages between peers are as they were.

**Texts in a stored module** (fixed 2026-12-24). A store takes a new cell's text for the value it
spells, so a module's text `"42"`, or an export named `yes`, came back from one as a number or a
truth value. A promote of a program (`PromotionBudget::keepsTexts`) states such a text again as
text, and the module keeps its id.

Still refused at link as `Unsupported`, naming the kind: `ClosureTemplate`, `GraphEntry`, `Data`, a
`View` with no cells to call, a routine that takes captures, and an image routine with an optional
formal. A `Groups` port is refused (U-Q5). A linked call is not a tail call; across modules a tail
call would be `TailInvokeFrame` with a resolver, which nothing needs because the dependency graph is
acyclic (core §6.5) and a non-recursive call gains nothing.

### 9.4 Revocation: recorded, distributed, checked

**Recorded.** A revocation names one generation by `ModuleId`, never a path.

```cpp
enum class ModuleRevocationReason : std::uint8_t { Vulnerable, Superseded, Withdrawn, Malicious };
struct ModuleRevocationRecord {
  ModuleId id;
  ModuleRevocationReason reason;
  std::optional<ModuleId> supersededBy;       // the fixed generation, when there is one
  std::uint64_t sequence;                      // per signer, strictly increasing
  std::array<std::uint8_t, 32> signer;         // Ed25519 public key
  std::array<std::uint8_t, 64> signature;
};
```

The signature is over the domain string `xanadu-module-revocation-v1\n` and the canonical bencode of
the first four fields and `sequence`. The domain separation follows the identity layer's
(`kDomainDeviceRevocation = "xanadu-device-revocation-v2\n"`, `X/identity/identity_engine.hpp:26`),
and the signing and verifying use `StandardCryptoEngine::signWithDomain` and `verifyWithDomain`,
which are public (`X/identity/standard_crypto_engine.hpp:129-135`), so no existing file changes. The
set of records is **grow-only**: there is no record that un-revokes, because an id is a content hash
and a corrected module is a new generation with a new id; re-publishing the same bytes gives the
same id, which stays revoked. Merging two lists is a union, so a replayed, reordered, or duplicated
record does nothing, and any transport works without ordering. `sequence` only lets a feed skip
records it has seen.

**Who may revoke.** A record counts only if its signer is in the host's trusted revoker set, the
setting `vortex.revocation.trusted_keys`, an ordered list with one hex key per cell in the shape of
the existing list-valued settings (`d.args`, `X/system_docs.hpp`). It is not tied to authorship: the
module's origin row is an unverified assertion until U-Q12's trust root exists (core §6.1), so "the
author may revoke" cannot be made true here. A host that wants publisher self-revocation lists the
publisher's key. The cost is that a trusted revoker can disable any module on that host, which is
why the set is host policy (E-Q3).

**Held.** In `abi::RevocationList`, an object the host owns and a module cannot reach, so a module
cannot carry its own un-revocation. It is thread-safe: it hands out an immutable snapshot
(`std::shared_ptr<const Snapshot>`) that each context takes at every ABI entry, so the VM never
locks. It is persisted in an append-only store at the path in `vortex.revocation.store`, one cell
per record with the fields as scalar cells on a small vocabulary of its own (`d.revoke.reason`,
`d.revoke.by`, `d.revoke.sequence`, `d.revoke.signature`, `d.revoke.superseded-by`), loaded at
startup. A store is append-only by construction, so the persisted list cannot lose a record, and its
history is the audit trail.

**Distributed.** Three ways, in order of preference.

1. **The feed, with no wire change (the default).** A host-side `RevocationFeed` polls, for each
   trusted key `K`, the BEP 46 name `(K, "xanadu-module-revocations")` with
   `SwarmContentSource::resolveMutable` (`X/swarm.hpp:243-258`), which returns an answer only when
   its signature checks out against `K`. The answer is the info hash of an immutable list of
   records; the feed fetches it through the same content source, verifies every record (signature,
   domain, signer in the trusted set), merges the new ones, and persists them. A trusted publisher
   publishes with `publishMutable` and a larger `sequence` (`X/swarm.hpp:271`), which the DHT
   requires to replace the old pointer, so serving an older list cannot remove an entry. The poll
   interval is `vortex.revocation.poll_seconds`. A peer therefore learns a revocation within one
   interval plus DHT propagation; "freshness comes from asking again" (`X/swarm.hpp:249-252`).
1. **A push, as a wire change (optional, PR-30).** A `ModuleRevocationBroadcast` peer message
   modelled on `DeviceRevocationBroadcast` (`X/identity/identity_layout.hpp:253`, handler
   `X/identity/identity_network_controller.cpp:575-584`, broadcast `:854-865`). The receiver
   **verifies** the signature and signer before it adds the record, which the device handler does
   not (finding 6), and re-sends only a record that was new to its set, so gossip stops. It needs
   the owner's approval as a wire change (U-Q3, OAF-22), so it is not in the default design (E-Q5).
1. **A local entry.** An operator adds a record on one host, signed by a local trusted key or marked
   `local` and never forwarded.

**Checked.** At five places, each against the snapshot the context holds; `retire` is listed because
it is unchanged.

| Where                              | What is checked                                                                                            | Result                                                           |
| ---------------------------------- | ---------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------- |
| `finish` and `verifyAndLink`       | Each link record of the module: the dependency id is revoked, or not the live generation at its path       | `Unresolved` with a `LinkDetail`; nothing is published           |
| `publish`, at the publishing link  | The same, again, with the rank as it is now (a generation may have been published since `finish`)          | `Unresolved`; the link is not written                            |
| `instantiate`                      | The link records of the root and every closure member                                                      | `Unresolved`; no image is imported                               |
| Each linked call                   | The cached resolution against the link epoch; on a mismatch, the rule again                                | `Failed{Unresolved}` at that call                                |
| Admission of a module-backed actor | The root id and every id of its closure against the list, by the host's authorizer, at spawn and at resume | `ActorError::NotAuthorized` (`V/mesh_actor.cpp:153-165,255-270`) |
| `retire`                           | Unchanged: refused while a live dependent names the id (`DependentsLive`)                                  | Unchanged                                                        |

**What a revocation does to a dependent that is already linked.** It fails closed, at its next
linked call: the call returns `Failed{Unresolved}` naming the id, the activation is rolled back as
any failure is, and the instance stays usable for calls that do not reach the link. `instantiate` of
the dependent is refused. The host may drain it. The call is not interrupted mid-flight, because the
VM holds no lock and the snapshot is read at entry; the window is one call, bounded by its budget.
The same holds for supersession by publication: the moment `D@v2` is published at the path, a
dependent linked to `v1` fails at its next linked call. The rebuild cannot close that window: the
dependent's `finish` needs `D@v2` in a published set, so `D@v2` is published first and the dependent
fails until its own rebuild is published. A host that cannot accept the gap drains the dependent
before it publishes `D@v2`.

**How a mesh peer learns it.** By the feed or the push above, into its own list, and its next
admission and its next linked call see it. It cannot learn what it cannot reach: a peer kept away
from every trusted revoker keeps the old list. Supersession by publication is local to the context's
rank, so a peer that has not yet published `v2` still treats `v1` as current; **a publisher who
patches a vulnerability must therefore also revoke the old id, with reason `Vulnerable` and
`supersededBy`**, because that is the only signal that reaches a peer. A remote requester sees only
"failed", because a typed failure over the wire is OAF-22 (core §10). The job path is not covered: a
flattened artifact carries no module identity (core §6.10), and a module with a linked call cannot
be sealed (the row is not `meshRunnable`, and sealing refuses frames).

### 9.5 Interaction with landed code

- `retireModule` and `dependencyIds` (`V/module_loader.cpp:241` and `:380-421`) already refuse a
  retire while a dependency record names the id, and a linked call's target is a dependency record,
  so a linked dependent keeps its dependency alive without new code.
- `publish` (`V/module_runtime.cpp:3060-3131`) gains the check just before `publishModule`
  (`:3110`); `instantiate` (`:2230-2275`) gains the closure check; `finish` and `verifyAndLink` gain
  it beside the `MissingModule` dependency test (`:3783-3788`, `:3971-3976`).
- `verifyFrameWrites` (`V/module_verify.cpp`) stops at `LinkedCall`, whose callee is checked as its
  own definition.
- The composition root reads the settings and builds the runtime (`U/vortex_host.cpp:150-165`, where
  `limit(keys::kVortexCallMaxFuel, ...)` is at `:163`); it creates the list and the feed there. That
  file and `X/system_docs.{hpp,cpp}` (three keys: `vortex.revocation.trusted_keys`,
  `vortex.revocation.store`, `vortex.revocation.poll_seconds`) are in PR-28.
- A VQL import is emitted by `X/vql/compile_module.cpp` in step 2; VQL and VPL change as callers (no
  register entry).

### 9.6 Threat model

| Threat                                                        | Mitigation                                                                                                                                                                                                   |
| ------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| Aim a call at a patched bug in an older generation            | A link names only the live generation at its path (§9.2); the older id fails as `Superseded` locally and as `Revoked` where the publisher's record has arrived.                                              |
| Hijack a link by publishing a new generation at the same path | A link names an exact id. A new generation has another id; the old link stops resolving and is not redirected, because the runtime never chooses "latest" (core §6.1).                                       |
| Make a revoked id live again                                  | It cannot be: the set is grow-only and the id is a content hash, so the same bytes are the same revoked id.                                                                                                  |
| Delete or roll back a record                                  | The persisted store is append-only; the feed merges by union, and a replaced DHT pointer needs a larger sequence, so an older list adds nothing and removes nothing.                                         |
| Forge a revocation to disable a good module                   | The record needs a signature from a trusted key, under the domain string; the check runs before the record is added.                                                                                         |
| Replay or reorder records                                     | Harmless: a union of a set.                                                                                                                                                                                  |
| Bypass the check with a cached resolution                     | The cache is keyed by binding cell and the link epoch; the epoch advances on publish, retire, and a change of snapshot.                                                                                      |
| Race between `finish` and `publish`                           | The check runs again at the publishing link, with the snapshot taken at that call.                                                                                                                           |
| A revoked dependency of a dependency                          | Each closure member's links are checked at `instantiate`, and each linked call at its own call.                                                                                                              |
| Eclipse: keep a peer away from the feed                       | **Residual.** The guarantee is as strong as the peer's reach to a trusted revoker. A host may refuse linked modules when its last good poll is older than a bound; that is an option, off by default (E-Q6). |
| Revocation of a checkpointed actor's root                     | Resume re-admits through the authorizer (core §10) and is refused by the list.                                                                                                                               |

### 9.7 Format and version impact

One opcode ordinal appended at landing (persisted integers, append-only); the extension id gates it.
No manifest change: binding records exist. No `ModuleId` change for a module with no linked call
(argued, not run, §9.3). The host's revocation store is new, with its own five dimension names and
its record version in the domain string (`-v1`); it is not a module store and has no reader outside
the host. Three settings keys. PR-30, if approved, appends a `MessageType` value
(`X/identity/identity_layout.hpp:245-275`), which is a wire change.

### 9.8 Tests

| Area           | Required case                                                                                                                                                                                                     |
| -------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Identity       | A module with no linked call keeps its id; two modules with equal code, equal bindings, and a call each hash equal; a call to another export hashes differently.                                                  |
| Call           | A hand-built caller with a `LinkedCall` to a VQL library `Generator` returns the library's answers through `invoke` and `pull`.                                                                                   |
| Current only   | After `D@v2` is published at the path with `replaceExistingPath`, `finish` of a caller built against `v1` is `Unresolved` with `Superseded` and `current` set to `v2`; `resolve` and `invoke` of `v1` still work. |
| Already linked | A caller instantiated against `v1`: publishing `v2` makes its next linked call `Failed{Unresolved}`, rolls back, and leaves the context usable.                                                                   |
| Revoked        | The same with a revocation record for `v1` and no `v2`: `Revoked` with the record's reason; `publish` refuses the caller; instantiate refuses it.                                                                 |
| Revocation set | A record signed by an untrusted key, with a bad signature, or under another domain adds nothing; a duplicate and a reordered pair leave one entry; there is no way to remove one.                                 |
| Persistence    | A list reloaded from its store has the same set; the store has one cell per record and loses none across a restart.                                                                                               |
| Feed           | With a local DHT pair (the harness the swarm tests use), a published list is picked up within one poll, a lower sequence is ignored, and an untrusted key's list is dropped.                                      |
| Admission      | `module_mesh_admission_test.cpp`'s spawn and resume: a root whose closure holds a revoked id is `NotAuthorized` at spawn and at resume.                                                                           |
| Kinds          | A link to a `ClosureTemplate`, a `GraphEntry`, or a `Data` export is `Unsupported` naming the kind; a Vicon generator and a VAgent def answer through an instance's image, and a plain run refuses them.          |
| Predicates     | Each frontend asks a Vprolog predicate with none, one and several arguments open, at two arities of one name, from a plain run and from a module; Vprolog asks another module's in any direction over terms.      |
| Views          | Each frontend reads a view in the order it presents: reversed, bounded, transposed, empty and scalar.                                                                                                             |
| Compound       | Lists, tuples and nested terms cross to and from VLACE; a VPL rank takes a list and refuses the rest by name.                                                                                                     |
| Mesh           | A module with a linked call is refused by `sealVortexProgram` with the row's `meshRefusal`.                                                                                                                       |
| Push (PR-30)   | If approved: the receiver verifies before it adds, a record with a bad signature is dropped without quarantining anything, and a known record is not re-sent.                                                     |

### 9.9 Card

**OAF-23 — `ext.linked-calls` with source-level imports (XL).** The owner's ruling gives the card
both. Depends on OAF-15 (landed), OAF-34, and OAF-35 (the golden file must classify `LinkedCall`).
Step 1, the extension, is L: PR-28's files (`V/opcode_kind.hpp`, `V/opcode_table.hpp`,
`V/vortex_vm.{hpp,cpp}`, `V/vortex_frames.cpp`, `V/vortex_closures.cpp`, `X/system_docs.{hpp,cpp}`,
`U/vortex_host.{hpp,cpp}`), new `V/module_link.{hpp,cpp}`, `V/module_revocation.{hpp,cpp}`,
`V/module_revocation_feed.{hpp,cpp}`, changes to `V/module_runtime.cpp` and `V/module_verify.cpp`,
and its tests. Step 2, source-level VQL and VPL imports, is L: the import syntax and
`X/vql/compile_module.cpp` emitting the link. PR-30 is a separate approval and a separate commit.
Edge behavior: with the extension not enabled, nothing changes, the resolver is not installed, and
`LinkedCall` is refused by name.

## 10. `ext.logic-update` (OAF-39, OAF-40)

**Revision 2 (2026-12-14).** The owner ruled that `assertz` and `retract` are needed (E-Q7), so this
extension has a consumer. The consumer card, OAF-40, is designed in
[`vprolog-dynamic-predicates.md`](vprolog-dynamic-predicates.md) (the dynamic declaration, the
clause store, the logical update view, the tests). The first revision of this section recommended
that OAF-39 wait for a consumer, and designed `Transactional` updates staged until the outermost
commit. Designing the consumer showed that view cannot serve Prolog, so this section now describes
the seam that OAF-39 adds *after* OAF-40, and withdraws the staging.

### 10.1 Purpose and consumers

Let a logic program change its own clause database in a way the module model can hold. Core §9.4
reserved `LogicalUpdate`, `Transactional`, and a mutable clause database, and said a non-trailed
write channel "would have to be designed and priced first".

- **OAF-40** is the first consumer and ships first. It gives Vprolog `dynamic`, `assert`, `asserta`,
  `assertz`, `retract`, and `retractall`. It stores clauses in a C++ database owned by the root
  instance, serialized and outside the arena. It reads them through `RelationNext`, whose position
  and limit slots carry the per-call snapshot, and it writes through four interim relations
  (`'$assertz'/1`, `'$asserta'/1`, `'$retract'/2`, `'$erase'/1`). It builds `LogicalUpdate` on the
  current lowering, with no edit to the lowering, the VM, or the arena.
- **OAF-39** follows. It replaces the interim write relations with two opcode rows and a sink, which
  lets a host gate writes apart from reads, removes a wrapper, and types the failures
  ([`vprolog-dynamic-predicates.md`](vprolog-dynamic-predicates.md) §6).

The only code that adds a clause outside OAF-40 does it while building a program:
`VortexStdLib::addClause` (`V/vortex_stdlib.cpp:2975-2991`) for the stdlib's own predicates, and
Vprolog's compiler (`X/vprolog/compiler.cpp:186-188`).

### 10.2 What the code allows

- A query reads each predicate's clause rank once, when it lowers: `lowerQuery`
  (`V/module_runtime.cpp:3484-3490`) compiles the reachable predicates, and `clausesOf` walks each
  predicate's `d.clause` rank at that moment (`V/logic_compile_core.cpp:270-292`, called only from
  the predicate lowering at `:732`). A lowered call is a **snapshot**. For a dynamic predicate the
  context does not hand the lowering a rank at all, and the call lowers to a relation loop, which
  reads the database at run time.
- A clause written under a live choice point is undone by backtracking: Vlog's undo is the arena's
  mark and release (`Z/vlog.hpp:10-20`), and every link write is trailed
  (`ArenaManifold::setOneSide`, `Z/arena_manifold.cpp:1541`; `trail`, `:2474-2535`). An `assert`
  that must outlive a failure cannot be an arena write, so the database is C++ memory.
- Published code is never written (core §6.4), so a mutable predicate's published clauses are only
  its seed. The database is private to the root instance, which is the existing rule for declared
  state (core §6.7, "two roots that use one module have two images of it").

| View            | Meaning                                                                                        | Buildable on the current lowering                                                                                                                                                                                             |
| --------------- | ---------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `LogicalUpdate` | Prolog's: a call sees the database as it was at the call; a later goal sees an earlier assert. | **Yes, by OAF-40.** A generation counter and per-clause birth and death stamps, read through `RelationNext`. Revision 1 said no, because it assumed the next goal must be re-lowered; the relation read needs no re-lowering. |
| `Transactional` | Updates made during a call apply together when the outermost scope commits.                    | Buildable, but **withdrawn**: no consumer asks for it, and a Prolog program cannot use it, since a goal after an `assertz` would not see it. It stays reserved and unfunded.                                                  |

### 10.3 ABI surface

```cpp
enum class UpdateView : std::uint8_t { Snapshot, LogicalUpdate };  // OAF-40; appended
// LogicDescriptor::updateView already exists (module_abi.hpp:251).
```

- **Storage (OAF-40).** A `PredicateSet` export whose view is not `Snapshot` stores its ordinal on
  the symbol in one new dimension, `d.module.update-view`. Today the descriptor is not stored: the
  reader gives every predicate the default (`V/module_descriptor.cpp:596`). A module that uses the
  view requires `ext.logic-update` (`ModuleBuilder::addExtension`, `V/module_builder.hpp:130`).
- **Not image-class.** Revision 1 made such a predicate image-class, its clause cells imported into
  the instance image. That cannot hold updates, because the image is arena cells. The published
  clauses are the seed and are read once at `instantiate` into the instance's database, and the
  predicate is left out of `InstanceBody::predicates` so the lowering does not see static clauses
  for it (`V/module_runtime.cpp:2943-2947`). `imageClass` does not change.
- **Staging rows (OAF-39).** Two appended rows, `StageClause` (one input: the clause term; the
  position, end or front, is a second input) and `StageRetract` (one input: a clause identity, the
  one the read returned; one Bool output, true when the clause was alive and is now erased), both
  with `extension = "ext.logic-update.2"` and `requiresService = "logic.update"`. Their bodies call
  a VM seam, `VortexVM::setUpdateSink`, which applies the update **at once** to the instance's
  database and returns its result before the step publishes. There is no staged list and no commit.
  A host-side failure (a full database, a clause that is not a fact) is the step's failure with a
  named message. **`StageRetract` names a clause and not a head pattern** because matching is the
  solver's job: a row that matched a pattern needs a second unifier, against the owner's ruling that
  `Vlog::unify` is the only one (2026-12-10, V1). These differences from `PR-29` as first written
  are `PR-32` (§13).
- **Extension ids.** OAF-40 enables `ext.logic-update` and a module with a `LogicalUpdate` predicate
  requires it. OAF-39 moves to `ext.logic-update.2` (§3.3: an incompatible revision is a new id), so
  a module built under OAF-40, which holds the interim `$` goal terms, is refused by name on a
  runtime with only OAF-39 and is rebuilt, and does not fail quietly. OAF-39 keeps the four `$`
  names in the refused-goal table for the same reason.

### 10.4 Interaction with landed code

The update sink is a third one-off VM setter beside `setContractExecutor` and §9's resolver. E-Q13
asked whether `ext.host-services` (reserved) should be designed first so all three register through
one seam. The recorded default said yes once OAF-39 was unparked. The design for OAF-40 recommends
no (`vprolog-dynamic-predicates.md` §6): the three share only "a function the VM calls", what
`ext.host-services` reserves (independent invocation, posted turns) is a different design with no
consumer here, and `setRelationProvider` is already a name-keyed table of synchronous host functions
that a generic seam would generalize. The decision is the owner's (E-Q13, §14).

The write scan allows nothing new and refuses nothing new: the database is not an arena write (a
test in the OAF-40 card). The staging rows are service-gated, so a sandbox profile that does not
list `logic.update` refuses them, and a capability grant of `ServiceScope{"logic.update"}` enables
them (§5.2). OAF-35's golden file lists `StageClause` and `StageRetract` apart from `RelationNext`,
which every logic query uses; this is the reason the rows exist. **Found by OAF-35, for OAF-39:**
the profile checks the ops a module enumerates, and a logic query's lowered code is minted by
trusted C++ and is in no enumeration, so a query runs under `Isolated` and the profile never sees
`RelationNext` (`SandboxTrustedCodeTest.AQueryRunsUnderIsolated...`). It will not see a staging row
the lowering emits either, and it cannot record `logic.update` as a service the instance reaches.
The gate on the rows needs another seam, such as the lowering consulting the instance's sandbox, or
the sink refusing; OAF-39 must settle it before it relies on the profile. Nothing in PR-20's table
list changes: the database holds no cell.

### 10.5 Threat model

An integrity question and a resource question. Integrity: an update is visible only to later goals
of the same root instance, and another instance of the same module has its own database, so one
tenant cannot change another's (core §6.7: two roots have two images). A published module is not
changed by any run. Resource: the database is memory outside the arena's own limits, so it carries
its own byte cap (`vortex.logic.dynamic_max_bytes`, `PR-31`), and a flood ends as a named resource
error and not as an allocation failure. Under OAF-39 the sink counts the bytes against the instance
quota (OAF-35). Updates are **not** undone by a failed call, `Rollback`, or `Abandon`; there is no
transaction.

### 10.6 Format and version impact

`UpdateView` gains one ordinal (`LogicalUpdate`, in memory and as one stored Int64 ordinal,
append-only); one new dimension name, `d.module.update-view`; the extension ids; and, at OAF-39, two
opcode ordinals. No manifest or ops-format change, and no `ModuleId` change for a module with no
dynamic predicate.

### 10.7 Tests

OAF-40's tests, including the classic programs, are in
[`vprolog-dynamic-predicates.md`](vprolog-dynamic-predicates.md) §10. OAF-39's own:

| Area        | Required case                                                                                                                                                                                                         |
| ----------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Oracle      | The whole OAF-40 suite passes unchanged after the Vprolog rewrite emits the rows instead of the `$` relations.                                                                                                        |
| Rows        | A hand-built graph with a recording sink: `StageClause` reaches the sink with the term and position, `StageRetract` reaches it with the id and its Bool answer; neither leaves a choice point.                        |
| Refused     | A `StageClause` under `Isolated` without the service is `Refused{OpcodeForbidden}`. A runtime with no sink fails the row by name. A module requiring `ext.logic-update` is `Unsupported` on a runtime with only `.2`. |
| Sink result | A full database fails the step before it publishes; the instance quota counts the bytes.                                                                                                                              |
| Typed fault | A refused update is a typed fault and not a message string, where OAF-40 had a string.                                                                                                                                |

### 10.8 Cards

**OAF-40 — Vprolog dynamic predicates (L).** Depends on OAF-34, OAF-11, and OAF-17 (landed). Needs
`PR-31` for its settings key; no other register entry. Designed in
[`vprolog-dynamic-predicates.md`](vprolog-dynamic-predicates.md). Files: new
`V/logic_dynamic.{hpp,cpp}`; the module layer (`V/module_abi.hpp`, `V/module_descriptor.{hpp,cpp}`,
`V/module_builder.hpp`, `V/module_runtime.cpp`); Vprolog's parser and compiler,
`apps/vprolog/main.cpp`, `X/frontend_runner.cpp`; `X/system_docs.{hpp,cpp}` (`PR-31`).

**OAF-39 — `ext.logic-update` seam (M).** Depends on OAF-40 (the consumer and the oracle), OAF-34,
and OAF-35 (the service gate). Files: `V/opcode_kind.hpp`, `V/opcode_table.hpp`,
`V/vortex_vm.{hpp,cpp}` (`PR-29` as revised by `PR-32`); the Vprolog rewrite and the deletion of the
interim relations in `V/logic_dynamic.*`; the golden file of OAF-35;
`tests/xuzz/module_logic_update_test.cpp`. The card runs after OAF-40, as the owner ruled. Nothing
else depends on it.

## 11. `ext.inline-templates` (OAF-19)

The design is the extraction document's (§3, §4, §6.3, §8); this round adds the card definition,
corrects its stale evidence, and fixes its dependencies.

**What changes in the design.** The legality predicate gains two conjuncts that read OAF-34's
fields: `extension` and `requiresService` must be empty. They are redundant with `meshRunnable`
today, because every row that sets either is not `meshRunnable`, but they keep the predicate correct
if a later row sets one and is marked runnable, and they say what the predicate means. The predicate
is also pinned the way §4.3 pins the sandbox: a golden file
`tests/samples/vortex/template_legal.txt` with one line per row, so an appended row cannot become
legal in a template unclassified. The corrections to extraction §3 are listed in finding 5; they are
made in that document by this change.

**ABI surface, as landed.** As the extraction document: `CallConvention::InlineTemplate` at ordinal
4 (`kCallConventionCount` 4 to 5, `V/module_abi.hpp`), `ParamClass::Slot` at ordinal 3
(`kParamClassCount` 3 to 4), `expandTemplate` and its two structs declared in `module_builder.hpp`
and defined in the new `V/module_template.cpp`, and the extension id (`kInlineTemplatesExtension`,
`V/module_template.hpp`). A module requires the extension to hold either enumerator: on a runtime
that has not enabled it, OAF-34's gate refuses the module by name before the decode (finding 2),
which matters here because ordinal 4 was exactly what the old decoder refused as `Malformed`; on a
runtime that has, `verify` refuses a module that names an enumerator without listing the id as
required (`Malformed{MalformedDescriptor}`). `Runtime::enableExtension` is called by whoever
composes a runtime; nothing in the tree does, because nothing uses a template. Where code and design
differed: `expandTemplate` takes `const Context &`, a template's slots are carried by a `Nop` head
(extraction §3, "How the graph is stored"), and the predicate is
`templateRefusal(const OpcodeInfo &)`, which names the first conjunct a row fails.

**First consumer.** None. OAF-12b is conditional and its template fails its gate (extraction §5.6),
so no frontend uses the machinery. The verification path is a hand-built template module: a
two-instruction add template and a caller graph, expanded by `expandTemplate` into a compiler core
and run, and compared with the same graph written out by hand. It is
`ModuleTemplateExpansionTest.AnExpandedAddRunsAsTheSameGraphWrittenByHand`.

**Threat model.** None added: expansion runs no code and instantiates no module (extraction §4).

**Format and version impact.** Two enumerator ordinals appended (append-only), the extension id as
the gate, no manifest, ops, or `ModuleId` change for a module that does not use them. PR-16, the
register entry for the predicate's one edit to `V/opcode_table.hpp`, was approved on 2026-12-13
together with PR-1 to PR-23; the two added conjuncts read PR-25's fields and so ride on PR-25's
approval.

**Tests.** `tests/xuzz/module_template_test.cpp`, 32 cases in five suites. Extraction §8's legality
and descriptor rows (sealed artifacts apply only if OAF-12b lands), plus: the predicate over every
row against the golden file, and over a synthetic row for each conjunct (so the two that read
PR-25's fields are exercised though no row sets them); a template that uses each excluded opcode,
and the first row of each other refusal, is refused by `verify` naming the mnemonic and the reason;
the graph rules of extraction §3, each refused by name; the descriptor round trip through the cells,
a package, `inspect` and `describe`, and the builder's and verify's refusals of a descriptor that
breaks the shape; `bind` of an `InlineTemplate` symbol is `Unsupported`; a module that requires the
extension on a runtime without it is refused by name, at `finish` and at `verifyAndLink`, and one
that names an enumerator without requiring it is `Malformed`; two expansions of one template get
disjoint private slots and constants; a control target outside the template, or before its jump, is
refused; and expansion refuses arity, an actual outside the compiler's core, a released handle, and
an export that is not a template, writing nothing.

**Card: OAF-19 — `ext.inline-templates` (M). Status: landed 430920bb.** Depends on OAF-12 (landed)
and OAF-34. Files, as landed: `V/opcode_table.hpp` (the predicate, PR-16), `V/module_abi.hpp`,
`V/module_descriptor.cpp` (one call and the Routine convention), `V/module_builder.hpp`
(`expandTemplate` and its structs), `V/module_template.{hpp,cpp}` (new: the reader, verify's checks,
the descriptor rules, and `expandTemplate`), `V/module_runtime.{hpp,cpp}` (the `symbolSource`
accessor, one call in `verifyCode`, and the `bind` message); not `V/module_verify.cpp`, whose checks
are about frames and yield points. `tests/samples/vortex/template_legal.txt`;
`tests/xuzz/module_template_test.cpp`. Edge behavior: nothing persisted changed:
`kModuleManifestFormat` is 1, the ops format is 8, `kAbiVersion` is `{1, 0}`, no `ModuleId` or
fixture moved, and no fixture was regenerated. No opcode row was appended, so the card adds nothing
to the sandbox's golden file.

## 12. Order, consumers, and conflicts

### 12.1 Dependency order

```text
OAF-34 ─┬─► OAF-35 ─┬─► OAF-36   capabilities
        │           ├─► OAF-37   targets
        │           ├─► OAF-38   compile-time   (a caller needs OAF-27 or OAF-23 step 2)
        │           ├─► OAF-23   linked calls   (also needs OAF-15, landed)
        │           └─► OAF-39   logic update   (after OAF-40, which needs only OAF-34)
        ├─► OAF-40   Vprolog dynamic predicates (the consumer; before OAF-39)
        ├─► OAF-19   inline templates           (also needs OAF-12, landed)
        └─► OAF-25   tail calls                 (also needs OAF-12, landed)
```

Recommended landing order: **OAF-34, OAF-35, OAF-19, OAF-25, OAF-37, OAF-36, OAF-23, OAF-38, OAF-40,
OAF-39.** The owner's order (2026-12-14) is the same, with the assertz card and then OAF-39 last.
OAF-40 depends only on OAF-34 and could land earlier; it must land before OAF-39. The reasons, in
order:

1. OAF-34 first: every other card enables itself through its registry and reads its fields.
1. OAF-35 second: the profiles and the golden file are the shared predicate that OAF-36, OAF-37, and
   OAF-38 use, and every card that appends an opcode row must classify the row in that file.
1. OAF-19 and OAF-25 next. OAF-19 appends no opcode row. OAF-25 is the smaller of the two cards that
   edit the frame code, and has a consumer with a pinned test.
1. OAF-37 and OAF-36 touch only new files and the shared hook sites; they can land at any point
   after OAF-35.
1. OAF-23 after OAF-25, because both edit `executeFrameOpcode` and `stepImpl`. It is the largest
   card and the only one that needs owner decisions on revocation (E-Q3, E-Q5, E-Q6) before it
   starts.
1. OAF-38, OAF-40, and OAF-39 last. OAF-38 has no caller today (§7.1). OAF-40 is the consumer and
   OAF-39 its seam, in that order (§10.1, `vprolog-dynamic-predicates.md` §6).

Each card is also independent of the ones it is not joined to above: OAF-19, OAF-25, and OAF-23 do
not need each other. Nothing in the core tier or in OAF-1 to OAF-33 depends on any of them.

### 12.2 The minimal verified consumer path

What lets each extension be tested without inventing a consumer, and what stays unverified.

| Card   | Verified by (code that exists today)                                                                                                 | Not verified until a consumer exists                              |
| ------ | ------------------------------------------------------------------------------------------------------------------------------------ | ----------------------------------------------------------------- |
| OAF-34 | The landed module suites: the extension and ABI refusals, installer and fixture ids unchanged                                        | A real opcode row that sets `extension` (the first is OAF-25's)   |
| OAF-35 | `pureOpcode` (`V/mesh_evaluator.cpp:121`) as the reference for `Sealed`; the VQL contract fixtures for services; the attack fixtures | Whether VAgent images fit `Isolated` (measured by the card, E-Q2) |
| OAF-36 | The authorizer pattern of `module_mesh_admission_test.cpp`; the VQL contract service as the one enforceable scope                    | Any scope kind other than `Service` and `Target`                  |
| OAF-37 | `vortex.mesh-sealed` against the existing sealed-artifact path, row by row (`sealVortexProgram`), and the adder `GraphEntry`         | A target other than the two built in                              |
| OAF-38 | Parity with VAgent's `static` over `vagent_compiler_test.cpp:906-960`                                                                | A compiler that imports a module and calls an entry               |
| OAF-25 | The VM tests (hand-built frames); VLACE's `vlace_lower_kernel_test.cpp:269` as the step-2 consumer                                   | Nothing, once step 2 lands                                        |
| OAF-23 | A hand-built caller module and a real VQL library export                                                                             | A compiler that emits the link (step 2); a VLACE import (E-Q10)   |
| OAF-40 | Vprolog programs and modules: the classic cases of its §10 (counter, memoization, retract during iteration, backtracking)            | Nothing; it is the consumer                                       |
| OAF-39 | Hand-built graphs with a recording sink, and the whole OAF-40 suite as the oracle                                                    | A host that gates writes apart from reads (E-Q18)                 |
| OAF-19 | A hand-built template module expanded by `expandTemplate`                                                                            | A frontend that uses a template (OAF-12b, conditional)            |

### 12.3 Conflicts

None of these is a design conflict between two extensions. Each is a place where building the two at
once, or in the wrong order, breaks one of them.

1. **Opcode rows: OAF-25, OAF-23, and OAF-39 (and OAF-12b, if funded) append rows to the same two
   files.** Ordinals are assigned in landing order (extraction §5.2; `V/opcode_table.hpp:1509-1517`
   asserts that a row's ordinal is its position, so a reserved gap cannot exist). Two branches that
   each append "the next ordinal" collide, and one of them must renumber before it merges, which is
   the one thing the append-only rule forbids once an ordinal has been persisted. Land them one at a
   time. Tests that pin `opcodeCount` (`tests/xuzz/vortex_mask_probe_wiring_test.cpp:82`) change
   with each.
1. **The sandbox golden file: OAF-35 against every card that appends a row.** The test denies an
   unclassified row, so a card that lands a row before OAF-35 has no file to put its line in, and
   one that lands after fails CI until it adds the line. The order in §12.1 avoids the first; the
   second is the intended friction. As landed the line goes in two places, the file and
   `isolatedDecision()` in `V/module_sandbox.cpp`, and `SandboxGoldenTest` fails until both agree
   for every row of the table (§4.3).
1. **The opcode-set predicate: OAF-35 and OAF-37.** They define the same thing twice if built apart:
   which rows a profile admits. OAF-37 must name an OAF-35 profile and add none. Built in the given
   order they do not conflict: the one predicate is `rowDenial` in `V/module_sandbox.hpp` (§4.2).
1. **The hook sites in `V/module_runtime.cpp`.** OAF-34, 35, 36, 37, 38, 23, 40, and 39 all add a
   few lines to `finish`, `verifyAndLink`, `instantiate`, `arm`, and `publish`. They are separate
   edits, and a parallel build of two cards will conflict textually in those functions. Each card
   keeps its logic in its own new file and its edit to `module_runtime.cpp` to a call.
1. **Three one-off VM setters.** `setContractExecutor` exists; OAF-23 adds `setLinkResolver` and
   OAF-39 adds `setUpdateSink`. This does not conflict with the reserved `ext.host-services`, but
   building the three first and the generic table second means moving them (E-Q13). OAF-40 adds
   none: it reads and writes through `setRelationProvider`, which already exists.
1. **Two revocation mechanisms.** OAF-36 revokes grants, which are host-local; OAF-23 revokes module
   ids, which are distributed. They share the idea of a signed record and a trusted key and nothing
   else, and no code. If both land, a shared `module_trust` helper for the signature check is a
   refactor, not a prerequisite.
1. **OAF-38 and OAF-27.** Not a conflict: OAF-38 needs a caller, and VAgent's import gate
   (`X/vagent/checker.cpp:2790-2794`) is OAF-27's. Land OAF-38 after one of them or hold it.

No pair is mutually exclusive.

## 13. Proposal Register: PR-25 to PR-30

`PR-25` to `PR-30` were **approved by the owner on 2026-12-14** (PR-30, the optional wire change,
included). `PR-31` and `PR-32` were added by revision 2 and are **pending owner approval**. PR-25
has landed with OAF-34. The format is core §14's. The cards in the Cards column are those whose
approval the entry needs. `PR-16` (approved 2026-12-13) is the entry for OAF-19's predicate. The
cards with no entry are OAF-36, OAF-37, and OAF-38: each lives in new `module_*` files and in the
registry hooks of OAF-34, which are new code, and none touches an existing engine, core, VM, arena,
store, mesh, or runtime file.

**Revision 2.** `PR-31` and `PR-32` were added with the consumer card OAF-40. OAF-40 itself needs no
entry beyond `PR-31`: its edits are new files, the Vprolog compiler and its callers, and hooks in
the module layer ([`vprolog-dynamic-predicates.md`](vprolog-dynamic-predicates.md) §9.1). The
heading keeps its anchor.

| PR (status)                                             | Cards                                                   | Existing files touched                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                            | Why it cannot live in the caller or compiler                                                                                                                                                                                                                                                                                                                                             | Price                                                                                                                                                                                                                                                                                                                                                                                                        | Fallback if declined                                                                                                                                                                                 |
| ------------------------------------------------------- | ------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| PR-25 (approved 2026-12-14; landed with OAF-34)         | OAF-34 (and the rows of OAF-35, OAF-25, OAF-23, OAF-39) | `V/opcode_table.hpp`: `OpcodeInfo::extension` and `OpcodeInfo::requiresService`, both `std::string_view` and empty by default; one `static_assert` that a row with an `extension` has an ordinal at or past the count at landing                                                                                                                                                                                                                                                                                                                                                                                                                                  | The table is where opcode facts live (PR-2's argument: a fact kept beside its row cannot drift from it). The module layer can read the fields but cannot add them to a row                                                                                                                                                                                                               | Two `string_view` fields per row, 32 bytes on a 64-bit target, about 3.5 KB of constant data for 111 rows. No row sets either at landing. No VM change                                                                                                                                                                                                                                                       | A side table in new code, `module_extensions.hpp`, keyed by ordinal, with a test that every row past 110 has an entry. It can drift from the row it describes, and the test is the only guard        |
| PR-26 (approved 2026-12-14; landed with OAF-35)         | OAF-35                                                  | `V/vortex_vm.hpp` (`setStrictOpcodes`), `V/vortex_vm.cpp` (one test in `stepImpl` where the cursor's opcode is decoded, `:4620`: under strict decoding only a registered op runs), `V/vortex_core.hpp` (`ExecutionResult::unregisteredOpcode`, beside PR-13's `stopped` and `steps`); `V/opcode_table.hpp` (`requiresService` on the two `Family::Contract` rows, `:875,885`, under PR-25's field)                                                                                                                                                                                                                                                                | The decode is private to the VM: `getOpcodeKind` falls back to reading any in-range Int64 as an opcode when the cell is not registered (`V/vortex_vm.cpp:491-500`), and only the VM can refuse that. A caller can wrap `run` but cannot see which opcode a step executes, and a program can make such a cell at run time                                                                 | One boolean test per step when strict decoding is off; when on, the map lookup the decode already makes, and nothing more. Measured by OAF-35 on the call benchmark (§4.7): not distinguishable from run noise; the owner sets the accepted regression (recommended 2 percent). `ExecutionResult` gains one optional member. A base-resident module's ops are registered at `instantiate`, once per instance | A load-time check only. It is a diagnostic and not a guarantee: a program that forges an op after load runs it. The sandbox then claims only what `verify` can prove, and says so                    |
| PR-27 (approved 2026-12-14; landed with OAF-25, step 1) | OAF-25                                                  | `V/opcode_kind.hpp` and `V/opcode_table.hpp` (two rows, `TailInvokeFrame` and `TailApplyClosure`), `V/vortex_frames.cpp` (the new case in `executeFrameOpcode`; one pop helper shared with `ReturnFrame`, as landed in the new `V/vortex_frame_journal.hpp`; as landed there is no tail mode of `invokeFramePrepared`: the tail path pops and then calls it, in the new `V/vortex_tail_call.cpp`), `V/vortex_closures.cpp` (the tail path to the same push, in `applyClosureValue`), `V/vortex_vm.{hpp,cpp}` (dispatch and declarations); also, one condition each, `V/program_export.cpp` and `V/held_closure.cpp` (the descriptor operand of `TailInvokeFrame`) | The activation stack and the typed-register tables are VM-private (`activationFrames_`, PR-20). Replacing the top frame needs the pop and the push to be one journalled step with `ReturnFrame`'s rollback; a compiler cannot reuse a frame, because the call opcode owns frame creation                                                                                                 | No cost to an existing opcode. Two rows. Depth is constant, cells are linear in iterations (§8.3), so it is not a space guarantee. Ordinals are assigned in landing order                                                                                                                                                                                                                                    | None needed by anything but VLACE. VLACE keeps its recursion strategy and its 512-frame limit (the U-Q11 default)                                                                                    |
| PR-28 (approved 2026-12-14)                             | OAF-23                                                  | `V/opcode_kind.hpp` and `V/opcode_table.hpp` (one row, `LinkedCall`), `V/vortex_vm.{hpp,cpp}` (`setLinkResolver` and the dispatch), `V/vortex_frames.cpp` (the new case in `executeFrameOpcode`), `V/vortex_closures.cpp` (the closure-descriptor path), `X/system_docs.{hpp,cpp}` (three keys: `vortex.revocation.trusted_keys`, `vortex.revocation.store`, `vortex.revocation.poll_seconds`), `U/vortex_host.{hpp,cpp}` (the composition root creates the list and the feed; settings are read at `U/vortex_host.cpp:150-165`)                                                                                                                                  | A call that names a dependency's frame is a VM operation on VM-private frames, and its resolution must come from the context that holds the rank, which the VM must reach through a seam as it reaches the contract executor. The settings table is the registry for tunables, and the host is the one composition root                                                                  | One row, one function-pointer member, one integer compare per linked call against the cached link epoch. A VM with no resolver refuses the row. Three documented settings. Modules without a linked call are unchanged in id and cost                                                                                                                                                                        | No linked calls: a cross-module call stays `resolve` and `invoke` (core §6.5), and a VQL or VPL import compiles by copying the dependency's code or is refused, as VLACE's importing module is today |
| PR-29 (approved 2026-12-14; revised by PR-32)           | OAF-39                                                  | `V/opcode_kind.hpp` and `V/opcode_table.hpp` (two rows, `StageClause` and `StageRetract`), `V/vortex_vm.{hpp,cpp}` (`setUpdateSink` and the two executors)                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        | The rows need VM dispatch, and the update must reach a list outside the arena, because the arena undoes what a backtracking call wrote. A caller can neither add a row nor hold a list the VM writes to                                                                                                                                                                                  | Two rows and one function-pointer member; no cost to other opcodes. Runs after OAF-40, the consumer (E-Q7, ruled 2026-12-14)                                                                                                                                                                                                                                                                                 | OAF-40's interim write relations stay: correct, but not gateable apart from reads                                                                                                                    |
| PR-30 (approved 2026-12-14; a wire change, optional)    | OAF-23 (separate commit)                                | `X/identity/identity_layout.hpp` (one `MessageType` value), `X/identity/identity_network_controller.{hpp,cpp}` (the handler and the broadcast), `X/identity/identity_serialization.{hpp,cpp}` (the record codec)                                                                                                                                                                                                                                                                                                                                                                                                                                                  | A message type is a value in the wire enum, and a peer plugin receives it                                                                                                                                                                                                                                                                                                                | One new peer message, verified before it is added and re-sent only when new. Needs the approval U-Q3 withholds for wire changes (OAF-22)                                                                                                                                                                                                                                                                     | Poll only: the feed of §9.4, with its latency of one poll interval                                                                                                                                   |
| PR-31 (pending owner approval)                          | OAF-40                                                  | `X/system_docs.{hpp,cpp}`: one settings key, `vortex.logic.dynamic_max_bytes`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     | The settings table is the registry for tunables, and a host reads it through `getSetting`. The dynamic clause database is memory outside the arena's limits and needs a cap, and a constant in the card would be a number the owner has not chosen                                                                                                                                       | One documented setting; no default is shipped until the owner chooses (recommended 64 MiB, argued, not measured). Not a hot path                                                                                                                                                                                                                                                                             | `DynamicLimits` is built by each host from a constant of its own, and the key is absent                                                                                                              |
| PR-32 (pending owner approval)                          | OAF-39                                                  | Those of PR-29 (`V/opcode_kind.hpp`, `V/opcode_table.hpp`, `V/vortex_vm.{hpp,cpp}`), and added by this entry `V/logic_compile_core.cpp`: four rows in the refused-goal table for OAF-40's `$` names, so a stale module is refused by name and not failed quietly                                                                                                                                                                                                                                                                                                                                                                                                  | Revises what PR-29 covers: `StageRetract` takes a clause identity and not a head pattern (a pattern match is a second unifier, against the owner's V1 ruling); the sink applies at once and not at the outermost commit; `Transactional` is dropped; the rows' extension id is `ext.logic-update.2`. The rows still need VM dispatch and a sink the VM calls, which a caller cannot hold | As PR-29: two rows and one function-pointer member. A smaller card than approved                                                                                                                                                                                                                                                                                                                             | PR-29 stands as approved and OAF-39 builds a deferred commit and a head-pattern match, which cannot serve Prolog; OAF-40's interim relations then stay for good                                      |

Notes on the entries.

- PR-25 is shared. OAF-35 is its first user (the `requiresService` values), and each card that
  appends a row sets `extension` on it.
- PR-26 sets `requiresService` on two rows. That edit is listed under PR-26, where the field is
  used, and the field itself is PR-25's.
- PR-27, PR-28, and PR-29 each append rows. They must land one at a time (§12.3).
- PR-31 is the only existing-file edit of OAF-40, and it is a settings key. If the owner declines it
  the card still lands, with the cap supplied by each host (the entry's fallback).
- PR-32 does not add a file or a row to PR-29. It asks the owner to accept a revised meaning for
  what PR-29 covers, and OAF-39 does not start before the owner decides it.
- The settings keys of PR-28 add to the table that core §7.8 started. The design invents no number
  for them: the store path follows the XDG data directory the other stores use, the trusted set is
  empty (no revoker is trusted until the host lists one), and the poll interval is the owner's to
  set, so the card must not ship a default the owner has not chosen. Nothing here is a hot path.

## 14. Open questions for the owner

Each has a recommended default so work can proceed on it. IDs are this document's.

| ID    | Question                                                                                                                                                                                                                         | Recommended default                                                                                                                                                                                                                                                                                                                                       | Blocks                    |
| ----- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------- |
| E-Q1  | Is OAF-34, a foundation card that is not on the owner's list, accepted? It fixes two gate defects (§2 findings 1 and 2) and adds the registry and PR-25.                                                                         | Yes. Its size is S, and without it several cards edit the same two sites and a table. **Accepted 2026-12-14; landed.**                                                                                                                                                                                                                                    | All                       |
| E-Q2  | Does the owner accept that the sandbox gives no read confinement for shared code, and that the base a context is made over is the boundary (§4.5)? And who reviews the `Isolated` list, and what if VAgent images do not fit it? | Accept. The owner reviews the admitted set before the profile is exposed. VAgent is expected not to fit `Isolated` because of `RunCall`; it runs under `Full`, and the list changes only by an explicit line, so the agent is not made to fit silently. **Accepted 2026-12-14; landed.** Measured: nine of ten mini samples fit `Isolated` (§4.4).        | OAF-35                    |
| E-Q3  | Which keys may revoke a module id?                                                                                                                                                                                               | The host's trusted set (`vortex.revocation.trusted_keys`), empty by default, not tied to authorship. Publisher self-revocation by listing the publisher's key.                                                                                                                                                                                            | OAF-23                    |
| E-Q4  | Is cross-peer delegation of capabilities wanted, and if so on what token (`DimCap`, a macaroon, or a signed record like §9.4's)?                                                                                                 | Not in OAF-36. Grants are context-local and host-mediated. Decide when a service needs it.                                                                                                                                                                                                                                                                | none                      |
| E-Q5  | Is PR-30, the push message for revocations, approved as a wire change?                                                                                                                                                           | No. Poll only until OAF-22 decides wire changes together. The design works on the poll.                                                                                                                                                                                                                                                                   | PR-30 only                |
| E-Q6  | Should a host refuse linked modules when it has been unable to reach any trusted revoker for longer than a bound (fail closed when blind)?                                                                                       | Offer it as an option, default off: a bound is a new setting and an availability trade the host should choose.                                                                                                                                                                                                                                            | none                      |
| E-Q7  | Should OAF-39 run before a frontend has `assertz` and `retract`? And is `LogicalUpdate` to stay reserved?                                                                                                                        | **Resolved by the owner, 2026-12-14.** `assertz` and `retract` are needed. A Vprolog consumer card, OAF-40, is added and OAF-39 is unparked, to run after it. `LogicalUpdate` no longer stays reserved: OAF-40 builds it on the current lowering (§10). `Transactional` stays reserved and unfunded.                                                      | Resolved                  |
| E-Q8  | When should OAF-38 run, given it has no caller for the module-symbol form?                                                                                                                                                       | After OAF-27 or OAF-23 step 2, or park it.                                                                                                                                                                                                                                                                                                                | OAF-38                    |
| E-Q9  | The VLACE design (§6.7) calls proper tail calls normative; the lowering has none (finding 8). Edit the design text now?                                                                                                          | No. Leave it until OAF-25 step 2 lands, then it becomes true; the VLACE document is not this workstream's.                                                                                                                                                                                                                                                | none                      |
| E-Q10 | Linked calls in v1 reach `Routine` and `Generator` over `FrameRoutine` only. VLACE's exports are `Data` thunks. Is a `LinkedRead` form (read a dependency's `Data` value into the caller) wanted?                                | No. It needs a value-copy semantics and closure captures that are not designed, and VLACE is the only consumer. VLACE importing modules stay refused.                                                                                                                                                                                                     | none                      |
| E-Q11 | A tail call gives constant stack depth and linear cells (§8.3). Is that enough, or is a mid-call collection of dead frame cells wanted?                                                                                          | Enough. A mid-call collection breaks the empty-stack rule of core §7.14 and is a different design.                                                                                                                                                                                                                                                        | none                      |
| E-Q12 | Should each extension raise the ABI minor?                                                                                                                                                                                       | No. The extension id is the gate and the version; the minor stays 0 (§3.3). A per-extension minor first needs `abi-min` to be derived, or every `ModuleId` changes.                                                                                                                                                                                       | none                      |
| E-Q13 | Design `ext.host-services` before OAF-39, so the contract executor, the link resolver, and the update sink share one seam?                                                                                                       | The ruling of 2026-12-14 did not answer this, and the earlier default (yes if unparked) no longer looks right. Recommendation: **no**. Keep `setUpdateSink` as its own setter, move the three if a generic table is ever built, and generalize `setRelationProvider` if it is (`vprolog-dynamic-predicates.md` §6). OAF-40 does not depend on the answer. | OAF-39                    |
| E-Q14 | The identity layer's device-revocation handler does not verify its record (§2 finding 6). Open a fix card?                                                                                                                       | Yes, as a bug card outside this workstream, not part of any card here.                                                                                                                                                                                                                                                                                    | none                      |
| E-Q15 | The default of `vortex.logic.dynamic_max_bytes`, and is `PR-31` wanted?                                                                                                                                                          | 64 MiB, with `PR-31` approved; the card measures the per-clause accounting first.                                                                                                                                                                                                                                                                         | OAF-40 (the setting only) |
| E-Q16 | A first-argument hash index for dynamic predicates, if the measured call cost over 10,000 clauses is not acceptable?                                                                                                             | Not in OAF-40. A later card adds it behind the same provider.                                                                                                                                                                                                                                                                                             | none                      |
| E-Q17 | Asserted rule bodies need `call/N`, which the logic lowering does not have. A card for `call/N`, then for dynamic rules (OAF-41)?                                                                                                | Yes, after OAF-40. `call/N` also serves `findall/3`, `forall/2`, and `->`.                                                                                                                                                                                                                                                                                | none                      |
| E-Q18 | After OAF-40, is OAF-39 still wanted if no host needs to gate writes apart from reads?                                                                                                                                           | Yes, as the owner scheduled it. It is the typed, gateable, wrapper-free path, and the owner may defer it with no loss of function.                                                                                                                                                                                                                        | OAF-39                    |
| E-Q19 | A dependent module reaching a dependency's dynamic predicate.                                                                                                                                                                    | Unsupported in v1; each root has one database scope.                                                                                                                                                                                                                                                                                                      | none                      |
| E-Q20 | The mesh source route: refuse a program with dynamic predicates, or give each job its own database?                                                                                                                              | Refuse. A remote job's determinism is the mesh's and nothing needs it.                                                                                                                                                                                                                                                                                    | none                      |
| E-Q21 | OAF-39's extension id: `ext.logic-update.2` (refuse stale modules by name) or one id and a rebuild?                                                                                                                              | `.2`.                                                                                                                                                                                                                                                                                                                                                     | OAF-39                    |

## 15. Rejected alternatives

1. **A link wall for read confinement.** Refuse any `Link` whose target lies outside the instance's
   range. It would give the sandbox the read isolation §4.5 says it lacks. A range test on every
   link read is the hottest check in the VM, and the dependency closure, the actuals, and the
   dimension cells all legitimately lie outside the range. The boundary is the context's base.
1. **Capability values inside the VM.** A run-time value that carries authority, passed between
   modules. It needs an unforgeable handle with owner state and idempotent release, which is
   `ext.resources`. Grants are registry state, and delegation goes through the host.
1. **An ABI minor per extension.** It changes every `ModuleId` built afterwards, because `abi-min`
   is stamped from the runtime's minor and is in the digest (finding 1). The extension id is the
   gate.
1. **Reserved opcode ordinals for each extension.** The table asserts a row's ordinal is its
   position (`V/opcode_table.hpp:1509-1517`), so a hole cannot be declared, and a reserved ordinal
   for a card that never lands would be a permanent hole in persisted integers.
1. **`LogicalUpdate` by re-lowering a query mid-flight** (revision 1 concluded that nothing else
   could build it; OAF-40 builds it with the relation read,
   [`vprolog-dynamic-predicates.md`](vprolog-dynamic-predicates.md) §3). The solver's frames, choice
   points, and bindings are compiled code and arena cells; re-lowering would need a mapping from old
   state to new. The relation read needs none: the call stays compiled and reads the database as it
   runs.
1. **Revocation as a flag, a rank, or a cell of the module.** A flag on a published cell is a write
   to published code, which the write scan exists to refuse (core §6.4). A second rank breaks
   retirement's one-plain-unlink rule (core §6.7). And a module that carries its own revocation can
   carry its own un-revocation.
1. **A generation per commit for the logic database.** Each commit becomes a published module with a
   new `ModuleId`, which makes the database durable and replayable. It costs a closure walk and a
   digest per commit, and `publish` needs an empty stack. It suits a rarely-updated knowledge base
   and is a later option, not the default.
1. **Reusing the popped frame's backing cells in a tail call.** It would make a self-tail loop
   constant in cells. It is unsound whenever a closure captured one of the frame's cells (§8.3).
1. **A revocation that expires.** An attacker waits it out. A revoked id stays revoked.
1. **Linking by path, or to "latest".** The runtime never chooses "latest" (core §6.1), and a path
   is a label; a link that follows the path would follow an attacker's new generation.
1. **A sandbox profile derived only from the flags.** `PinHistorical` has no `readsHostState` flag
   (finding 7), and a new row would be admitted by default. The golden file is default-deny.
1. **Capability grants as a field of `ActorGrant`.** Core code would carry a structure the runtime
   does not read, and the host already holds both ends of the callback (§5.3).
1. **A sandbox the module declares.** A module cannot enforce its own confinement; a declaration
   would be advice. The profile is the host's choice and the runtime's check.
1. **A linked call as `ApplyClosure` on a reference to the dependency's descriptor.** `InvokeFrame`
   requires its descriptor to be a direct graph reference and refuses a reference cell
   (`V/vortex_frames.cpp:745-746`), so a reference would need a new opcode anyway, and
   `ApplyClosure` needs a closure value that a frame export does not have.
1. **A general `HostService` table first.** It is the reserved `ext.host-services`. The three
   setters here are small and are moved when it exists (E-Q13).

## 16. The critique pass

One pass, made by the author after the draft was complete, and not by an independent critic: the
round had no read-only critics and no build, and says so. The method was a cold re-read of the whole
document against the tree, plus a script that extracted every `file:line` citation of this document
(193) and printed the cited line, which was then compared with the claim by hand. The core
document's review process (`projects/vortex-module-abi-review/README.md`) used six critics over
seven rounds and did not converge; this pass is far weaker, and the owner should read this document
as a design that has had one reader, not as a reviewed one.

**Defects found and fixed.**

1. **Stale or wrong citations in the draft.** More than a dozen groups, among them the
   manifest-format constant (the draft cited line 44; it is 53), the two op-check loops in `finish`
   and `verifyAndLink`, the dimension minting, `mintOpcode`, the guard handling of `ReturnFrame`,
   the per-local `makeCell`, `GlobalSpan::intersect`, the predicate collection in `instantiate` and
   `query`, the broadcast function, the `resolveMutable` quotations, and the two sealed-artifact
   lines that core §6.4 cites for `sealVortexProgram` (`:145-147,182-183`, which are
   `validateProgram` lines, not the frame refusal; the refusal is by each row's `meshRefusal`,
   `:154-158`). Corrected here. Core §6.4 cited `V/vortex_vm.cpp:5731` twice for the run-end `Halt`
   check; it is `:5618`, and both are corrected.
1. **A sandbox opcode mask in `stepImpl` would have stopped the runtime's own code.** The first
   draft put a per-step mask in the VM. The context's call trampolines use `CellOfReference` (a
   `readsHostState` row), `RunCall`, and `RunResume` (`V/module_runtime.cpp:1569-1620` and the
   fragment trampoline), and a lowered query uses `RelationNext`, all of which `Isolated` denies, so
   the mask would have failed every call. §4 now checks the ops a module enumerates at `instantiate`
   and makes the VM refuse an unregistered opcode cell (strict decoding). PR-26 is rewritten, its
   price falls to one boolean test per step, and the residual (ops that trusted C++ mints for a
   program at run time, as VAgent graft does) is stated in §4.4 and §4.5.
1. **`ReturnFrame` does not refuse guards; it validates them.** The draft said a tail call would be
   refused "with `ReturnFrame`'s message". Only an owned mutation group is refused
   (`V/vortex_frames.cpp:773-774`). §8.2 now says what the tail path must do and why it refuses.
1. **Capability attenuation could not carry its parent.** The draft's `attenuate` returned an id
   that `InstanceOptions::grants` had no way to take. Grants are now `GrantSpec`s with an optional
   parent, checked at `instantiate`, with `Refused{NotAttenuated}`; revocation takes effect through
   a service comparison at `arm`, which the mask no longer provides.
1. **The revocation window cannot be closed by a combined publish.** The draft said a host could
   publish the dependent's rebuild in the same `publish` call. A rebuild's `finish` needs `D@v2` in
   a published set first. §9.4 now says the gap exists and how a host avoids it (drain first).
1. **A VQL export is a closure descriptor, not a frame descriptor.** The host's own call of one
   builds `CreateClosure` and `ApplyClosure` (`V/module_runtime.cpp:1569-1620`). §9.3 now gives
   `LinkedCall` both callee forms, and PR-28 gains `V/vortex_closures.cpp`.
1. **The compile-time context needed to say who sets the profile.** §7.2 now has
   `evaluateCompileTime` instantiate the entry under `SandboxProfile{Isolated}` itself.
1. **Two contradictions between claims and tests.** The compile-time identity test contradicted the
   optional provenance record; a sandbox "re-arm" test assumed an API to narrow a profile that does
   not exist. Both rewritten.
1. **Overclaims about counts and need.** "Six of the eight extensions need the same gates" is now
   "each needs one of three things"; "the sandbox's declaration" was dropped (a module does not name
   the sandbox); the line count of unclassified rows was checked (111 rows, 64 `meshRunnable`, 15
   `readsHostState`, by reading the table) and is stated as read from the table.
1. **`Link` publishes a reference.** The read-confinement argument of §4.5 needed this: the `Link`
   row is `OutputPublication::Reference`, so a chain of links needs no `CellOfInt`.

**Defects found and not fixed, with the reason.**

1. **Six claims are argued from the code and not run**, each with the test that settles it in its
   card: the forged-op fixture (§4.4), the link-walk read (§4.5), the digest of a call site that
   names a binding record (§9.3), whether VAgent fits `Isolated` (it is expected not to, §4.4), the
   cost of the strict-decoding test, and the cell count of a tail loop (§8.3). A documentation round
   cannot run them.
1. **The core document's other citations were not re-checked** beyond the ones this round touches or
   relies on. The script found lines outside the file in sections this round did not edit
   (`V/vortex_stdlib.cpp:3767-3790` in core §6.9 is past the end of a 3,733-line file), as well as
   artifacts of its own parsing. A line-number sweep of the core document is a separate job.
1. **The VLACE design document** says tail calls are normative while the lowering has none (§2
   finding 8). It is another workstream's document and is left for OAF-25 step 2 (E-Q9).
1. **`handleIncomingDeviceRevocation` does not verify** (§2 finding 6). Outside the module ABI;
   reported (E-Q14).
1. **No extension has a critic's verdict.** Each owner decision in §14 and each register entry in
   §13 was the author's recommendation when this pass was made; the owner's rulings of 2026-12-14
   (all of PR-25 to PR-30, and E-Q1) came after it and are recorded where they apply.

## 17. Change history

- 2026-12-14 (revision 1): the design round for the seven extensions the owner scheduled on
  2026-12-14, plus the foundation card OAF-34, the card definitions OAF-34 to OAF-39 and the
  definitions of OAF-19, OAF-23, and OAF-25, register entries PR-25 to PR-30 (pending owner
  approval), the order, consumer paths, and conflicts. The core document's §14, §15, and §17 and the
  extraction document's §3 were corrected and linked to this document in the same change.
- 2026-12-14 (OAF-34): the foundation card landed. The owner approved PR-25 to PR-30 and accepted
  E-Q1 the same day. §3 now describes the code: the registry and checks are in
  `V/module_extensions.*`, `instantiate` is a third gate site (§3.2), `finish` does not compare the
  ABI range, the module-level payload block has a required-schema check, and the test table (§3.6)
  names the real suites. §2 findings 1 to 3 are marked fixed, and the export-level payload gap of
  `verifyAndLink` is recorded in §3.4. PR-25 in §13 is marked landed.
- 2026-12-14 (revision 2): the consumer card OAF-40 (Vprolog `dynamic`, `assert`, `retract`,
  designed in [`vprolog-dynamic-predicates.md`](vprolog-dynamic-predicates.md)) after the owner's
  ruling on E-Q7. §10 is rewritten: `LogicalUpdate` is buildable and is built by OAF-40,
  `Transactional` is withdrawn, OAF-39 shrinks from L to M and lands after OAF-40, its rows apply at
  once and `StageRetract` names a clause (`PR-32`). New entries `PR-31` and `PR-32` (pending), new
  open questions E-Q15 to E-Q21, E-Q7 resolved, and E-Q13 answered with a recommendation. The §12
  order and consumer paths and the §13 register are updated. This revision has had one reader, its
  author.
- 2026-12-14 (OAF-37): `ext.targets` landed, with no register entry. §6 now describes the code: the
  declaration is a required module-level payload whose first record is the root and whose next
  records follow on `+d.step`; `enableExtension("ext.targets")` adds the two built-in targets and
  `enableTarget` one; `checkTargets` runs `checkOpcodeProfile` over the `OpRow` list of
  `checkOpcodeRows`, so the one predicate is OAF-35's, and a refusal is `Malformed` with the
  sandbox's fault as its cause; every declared target the runtime has must pass. Corrections to the
  first design: `vortex.mesh-sealed` also refuses the two contract rows (the sealer's allowlist less
  those rows, 62 of 64); the "VQL mesh-eligible samples" cannot be tested, since no module becomes a
  sealed artifact and a VQL query module yields through `StreamBegin`, which is off the allowlist;
  `Runtime::enableTarget` also turns the extension on. Nothing persisted changed.
- 2026-12-14 (OAF-35): `ext.sandbox` landed with PR-26. §4.2 to §4.4 and §4.7 now describe the code:
  the profile predicate is `rowDenial` in the new `V/module_sandbox.{hpp,cpp}`, the `Isolated` list
  is the golden file and a mirrored constexpr table that a test compares line by line, `instantiate`
  checks the whole closure before any import and registers the enumerations, and the quota and the
  strict switch are set by `arm` and put back by `restore`. Corrections to the first design:
  `Sealed` is the mesh allowlist less the two contract rows (62 of 64), because those rows now name
  a service; the forged-op, read-walk, and VAgent-fit cases were run (VAgent's samples mostly fit
  `Isolated`: only `mini_06` is refused, for a `RunResume`); a forged `Halt` and a clone of a
  registered op are the two edge cases of the decode; the load-time test uses `ReturnFrame`; and a
  stream pull that reaches a forbidden row, and a forged `CurrentTimestamp` through a module, are
  not tests. E-Q2 and PR-26 are marked accepted and landed. The export-level payload check of
  `verifyAndLink` (§3.4) stays with OAF-36.
- 2026-12-14 (OAF-25, step 1): `ext.tail-call` landed with PR-27. §8 now describes the code: the
  rows are 111 and 112; the pop is a shared `FrameJournal` and the tail path pops then calls the
  ordinary `invokeFramePrepared`, so there is no tail mode; `verifyTailCalls` refuses a successor
  and a row outside a frame body; a frame that owns an active guard or a guard scope is refused as
  well as one that owns a group, a participating guard or a pending validation; both rows are
  `allow core` in the Isolated list. Corrections to the first design: the backing-cell count is
  cumulative over the VM's life and the module runtime lifts it; a call now reads its frame
  descriptor once (the read was half of a tail loop's time); `program_export` and `held_closure`
  needed one condition each. The participating-guard and pending-validation refusals have no test of
  their own. Step 2 (the VLACE lowering) is not started. Nothing persisted changed.
- 2026-12-17 (TAILGEN-b): `ext.tail-call.cell-result` landed (owner approval 2 of the TAILGEN card).
  §8.9 describes it: a Cell-result callee may replace a Stream-result frame, `ReturnFrame` writes
  the result in the kind the caller reads (`ActivationFrame::expectedKinds`), and a module that
  relies on it requires the new id. No row, no `kAbiVersion` or format change.
- 2026-12-24: `ext.lazy` (§18): lazy values every front end can hold, pass and force, across a link
  as well as inside one language.

______________________________________________________________________

## 18. `ext.lazy`

The owner accepted the design "Lazy values across the Vortex frontends" on 2026-12-23. This section
describes the code; the design holds the reasons.

### 18.1 The shape of a lazy value

`V/lazy_value.hpp` is the one definition. A lazy value is a cell whose scalar is its state, with a
`+d.thunk` edge. The states are VLACE's: 0 is suspended, 2 is finished, and a running value holds
the epoch of the run that started it, never below 3. The edge names a closure that takes no argument
until the value is finished, and its memo after that. A cell with no `+d.thunk` edge is an ordinary
value.

A memo is a reference cell that names the value, with one more on `+d.step` for each further cell of
a value that is a stream; a value of no cells is an `Absent` cell. It names the value instead of
linking to it, because a link evicts what its far end held and two lazy values may have one value. A
closure with one captured cell is still read as a memo: VLACE makes one for a function it exports.

Every write is an ordinary arena write, so backtracking past a force takes its memo back and the
next force runs the body again. `VortexVM::lazyCounts` counts the bodies that ran, and, when asked
to, how many had run before.

### 18.2 The rows

| Row         | In                       | Out            | What it does                                                                   |
| ----------- | ------------------------ | -------------- | ------------------------------------------------------------------------------ |
| `Delay`     | a closure of no argument | a reference    | makes a suspended value                                                        |
| `Force`     | a cell or stream, a mode | a cell, stream | evaluates each cell to its outermost layer                                     |
| `ForceDeep` | a cell or stream, a mode | a cell, stream | the same, then every part, up to `vortex.lazy.max_deep_nodes`                  |
| `UnifyLazy` | two terms                | a boolean      | unifies, forcing a lazy part only when it meets something but a fresh variable |

A module that holds one of them must require `ext.lazy`, and a host enables it with
`Runtime::enableExtension("ext.lazy")`. Every VLACE module holds one. None is mesh-runnable, and all
four are `allow core` in the Isolated profile.

`Force`, `ForceDeep` and `UnifyLazy` are frame rows (`V/vortex_lazy.cpp`). A body runs in an
ordinary activation frame on the calling cursor and returns to the op that demanded it, which goes
on from a `LazyRun` it left on the cursor. A choice point keeps its hold on that state as it does on
the frames.

1. **First answer.** When a body answers, the choice points it left are cut. A cut inside a body
   does not reach past the force.
1. **Failure.** The mode says what a body that fails means. `Propagate` (0) fails the forcing
   expression, so the caller backtracks. `Trap` (1) is the fault `LazyFailed`, for a language with
   no failure.
1. **Loops.** A value demanded while its own body runs is the fault `Loop`, whatever languages the
   demand went through. The VM has one epoch for each outermost run, and no two VMs share one, so a
   value left running by a run that stopped reads as suspended.
1. **Deep evaluation** keeps a set of the values it has met, so sharing and cycles are finite. It
   leaves closures alone, and a part that comes to a scalar becomes that scalar in place.

VLACE's own force and deep-force frames, its epoch cell and `beginEvaluation` are gone. Its
expressions force in `Trap` mode. `vortex.lazy.max_deep_nodes` is read when `ForceDeep` runs, no
longer when a module is built.

### 18.3 Languages that hold a value as a cell's content

Vicon and VAgent keep a variable's value as the content of its cell, so a term or a lazy value is
there as a reference to it. The mode operand of `Force` and `ForceDeep` takes four more bits:

| Bit | Name              | Meaning                                                                              |
| --- | ----------------- | ------------------------------------------------------------------------------------ |
| 2   | `lazyHeldOperand` | an operand that holds a reference stands for what it names                           |
| 4   | `lazyHeldResult`  | the result is written the same way: a scalar as itself, anything else as a reference |
| 8   | `lazyKeep`        | nothing is evaluated: the value as it is, a scalar in a cell of its own              |
| 16  | `lazyNamesOrigin` | with `lazyHeldResult`: a scalar names the cell it was in, as an answer's copy does   |

With `lazyKeep` one `Force` may have several results, each given the value. That is how the body of
a delayed expression opens the locals its ops write the content of, since a frame's locals start as
registers that name no cell. What a copy names is in `vortex-hyperstructural-runtime.md` §7.2
(`std:shape`).

### 18.4 A lazy value from another module

A lazy value may be forced by a language that did not make it, long after the call it came from
returned. Before a body runs, the VM asks the context about the closure's descriptor
(`VortexVM::setLazyOwnerCheck`), which finds the module the code belongs to and applies the rules a
linked call to that module follows, as they stand now and not when the value was handed over:

- the code of an instance's image, or of a predicate compiled for it, belongs to the instance's
  module, also after the instance is unloaded;
- code of no module, and code of the running instance's own module, always runs;
- a module that was revoked, or has no version that may run, is the fault a call to it would be;
- a sandboxed instance runs a body only of a module in its own closure, under the profile checked
  for that module.

What a look found is kept until the rank changes, the cells move or something is revoked.

### 18.5 Answers

The mode operand of `ApplyClosure`, `LinkedCall` and `LinkedCallEach` may add two bits to its
`ClosureCallMode`. A closure descriptor that has an `AnswerMode` input reads them; every other
callee is entered as before.

- `callAnswerLazy` (2): the caller can hold lazy values, so the answer comes as it is.
- `callAnswerEach` (4), with it: a list's elements are answers of their own, one for each retry.

With neither, the answer is evaluated fully first, so a caller that knows nothing of lazy values
sees none. `ResolvedLink::lazyAnswers` says whether a target has such an input; every VLACE export
does. VLACE hands over the shape the logic languages use, `.` and `[]` and functors, one layer at a
time. Vicon and Vprolog ask for each element; VQL, VPL and VAgent take the list and walk it. Where
an argument brings several values, the elements of one combination's answer are followed by the next
combination's; VPL asks for full answers there, since each call has one of its own.

An image callee has no such input. The planner is told whether the call takes a lazy answer
(`ImageLinkPlanner`), and a predicate's plan evaluates its open arguments fully when it does not.

`Keep` ends laziness: what it holds is evaluated fully, and a term is copied so that it outlives the
backtracking. What a host reads from a call is evaluated fully too.

### 18.6 Arguments

An export says which of its formals it reads lazily in the payload `vortex.lazy-formals`
(`ResolvedLink::takesLazy`). A caller passes an unevaluated argument only there, and only where its
own program asks for it; elsewhere the argument is evaluated before the call. VLACE is the exception
its own rules make: every argument of a VLACE call is unevaluated, so it passes one as it is
wherever the callee reads it lazily. In a frame an argument that is a lazy value arrives as that
value, never as its content. A VLACE function that wants a list and is passed one lazy value asks
whether that is a list only when it reads the parameter.

| Language | A delayed expression | A formal that takes one      |
| -------- | -------------------- | ---------------------------- |
| VLACE    | every argument       | every formal                 |
| Vicon    | `delay e`            | every formal; `p(x, y := e)` |
| Vprolog  | `lazy(X, Goal)`      | every argument               |
| VQL      | `lazy(e)`            | `$x: lazy`, `$x: lazy Type`  |
| VAgent   | `lazy e`             | `x: Lazy<T>`                 |
| VPL      | none                 | none                         |

A delayed expression captures the values its names have where it is written. An effect in one is
refused where the compiler can see it: in the expression, and in Vprolog and VQL in what it calls.

Vprolog's library reads as much as it needs: a type test evaluates the outermost layer, and a
comparison, `sort`, `findall`'s template and printing evaluate all of the term, since the shared
compare rules and the host's output service see values alone.

**Under a signature.** The frame that checks a signature (§9.3) looks at each argument it has a type
for, so an argument stays unevaluated through it only where the signature says `_` and the callee
reads that formal lazily. It asks for its answer in full. VAgent signs a call by the signature an
export publishes, but calls a VLACE export as it is where it has a type for all the signature says,
so an endless list stays readable there.

### 18.7 VLACE's bounded forms over a foreign generator

`take n`, `head`, `any p`, `fold f z` (and `foldl`) and `length`, applied directly to a call of an
imported generator, do not build its list. They lower onto `Collect`, `LinkedCallEach` and `Keep`,
so `take 20 (seqn 100000000)` asks the generator twenty times. `fold` keeps the answers and folds
them afterwards, so it holds all of them while it runs. Where the program defines one of these names
itself, its own is used.
