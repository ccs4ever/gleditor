# Round 2 critique: Technical Writer (vortex-module-abi.md)

Paths below are relative to the repo root. Line numbers refer to `design/vortex-module-abi.md`
revision 2 (2260 lines, working tree). Tally: 0 BLOCKING, 6 MAJOR, 6 MINOR.

Markdown hygiene is clean again: `mdformat --wrap 100 --check design/vortex-module-abi.md` and
`mdl -i design/vortex-module-abi.md` both exit 0; the only lines over 100 columns are table rows and
lines inside code fences. No `.logs` path, absolute path, or bare `#include` remains. The Proposal
Register, type index, open-questions table, version header, and `file:line` citations that round 1
asked for are present. The finding below concerns content, not format.

## Status of previous BLOCKING/MAJOR findings

- R1 B1 (no Proposal Register): RESOLVED. §14 lists P1 to P18 with files, why-not-caller, price, and
  fallback, and §14.1 maps every OAF card. The card column of each P row matches §14.1 (checked row
  by row). Two stale pointers inside the register remain; they are MINOR 1.
- R1 M1 (evidence uncitable, OAF-1..10 undefined): RESOLVED. The header names no absolute path or
  head hash and depends on no untracked file; citations are inline; §15 restates OAF-1 to OAF-10 in
  one line each; §12 uses the current names `VqlString` and `VqlBoxScalar`.
- R1 M2 (about forty undefined types): RESOLVED. §7.13 indexes the remaining types, the option
  structs are declared in §7.2, `ImportBinding` is declared before `ModuleBuilder` uses it, and the
  speculative types (`Visibility`, `ClosureDescriptor`, `GrantRecord`, and others) were removed. One
  duplicate definition remains (MINOR 4).
- R1 M3 ("empty reference" contradiction): RESOLVED in §1 item 6 and §7.3. One stray use of the
  phrase remains in §12.2 (MINOR 2).
- R1 M4 (cancellation, effect outcome, fault detail disagree): PARTLY. `Cancelled` is now the one
  outcome, `CancelledBy*` codes are gone, `Fault` has a typed `detail`, and `effectOutcome` moved to
  `ext.effects`. P13 now adds `FaultKind::Cancelled` for the same event, and several fault names
  used in prose are not in the §7.7 list. See MAJOR 5.
- R1 M5 (symbol and module identity inconsistent): RESOLVED. `SymbolRef { ModuleId; ExportKey }`,
  `PredicateKey`, and the digest's exclusion of path and version are stated in §6.1 and used in
  `Fault::blame`, `resolve`, and §9.4.
- R1 M6 (`maxItems` cannot return more than one item): RESOLVED. `PullOptions::maxItems` and the
  global limit are deleted (grep finds neither); §7.7 says one item per pull.
- R1 M7 (prose assigns decisions to missing fields): RESOLVED. `RoutineDescriptor::namedActuals`
  exists, `CompileTimeEntry` is reserved as `ext.compile-time` (U-Q15, an accepted deferral),
  `HostCallback` and the native slot are gone.
- R1 M8 (grant scope is a string): RESOLVED. `ScopeId` and `GrantRecord` are deleted from the core;
  `ext.capabilities` states scopes are structured records.
- R1 M9 (listings omit operations the prose uses): RESOLVED. `addExport`, `createCallable` inside
  `class Context`, `publish(base, ...)`, `useModuleSet`, and `OwnedValue::copyFor` returning
  `OwnedValue` are all declared; the rest moved to the reserved tier.
- R1 M10 (worked example fails the document's own rules): RESOLVED for type-checking. The `Slot`
  class, policy names, `reverse`, and `fault` problems are gone and §12.3 now states the check.
  Counting the template's steps is a new defect (MAJOR 1).
- R1 M11 (migration rows have no owner; `module.hpp`): PARTLY. OAF-17 now deletes the old API and
  the builder lives in `module_builder.hpp`. The migration of the callers that OAF-17's own
  acceptance test needs has no owning card (MAJOR 6).

## BLOCKING

None.

## MAJOR

### 1. (§12.3 line 1738; §12.6 line 1798; P16; U-Q1) Step count contradicts listing and gate

Full title: The `std:vql/add` step count does not match its own listing, so the recommended gate of
"8 times" is already exceeded by the template as written.

**Problem:** §12.3 says today's `a + b` is two steps and the template is "about twelve", from this
enumeration: "two reads, two absence tests, a join, an assert, two kind reads, a comparison, a
branch, the add, and the box". §12.6 then derives the recommended gate from it ("a multiple of 8
(the template is about 6 times today's two steps)"), and P16 and U-Q1 repeat the 6 and the 8. The
listing at lines 1714 to 1724 needs more steps than the enumeration names. It omits the `Not` in the
assert (line 1717); it omits the `Jump` that skips the else arms; and the
`kl in {Text, Int64, Double}` test is described as "two Eq tests joined by Or", but a three-member
set needs three `Eq` and two `Or` (line 1730). On the common same-kind path (`Int64 + Int64`) the
count is: 2 reads, 2 `IsAbsent`, `Or`, `Not`, `Assert`, 2 `ScalarKind`, `Eq(kl, kr)`, 3 `Eq` plus 2
`Or` for membership, `And`, `Branch`, `ScalarAddChecked`, `Jump`, and `VqlBoxScalar`: 20 steps, or
18 if one accepts the document's own two-test description. The mixed `Int64 + Double` arm adds `Eq`,
`Eq`, `And`, `Branch`, `Int64ToDoubleExact`, and a second `Jump`, about 26. Against two steps today
that is 9 to 13 times, not 6, and the recommended default of 8 would reject the template at the
first measurement. The owner is asked (U-Q1) to approve numbers derived from an understated count.

**Evidence:** Today's sequence is two opcodes: `X/vql/compiler.cpp:1398` (`VqlAdd`) and `:1403`
(`VqlBoxScalar`). The opcodes the listing uses (`Or`, `Not`, `And`, `Eq`, `Jump`, `Branch`,
`Assert`, `IsAbsent`) are real rows (`V/opcode_kind.hpp:29-58,382`), each one VM step. The document
charges "one cycle per step" (line 1740).

**Fix:** Replace the §12.3 "Step price" paragraph with a per-path count: "Text + Text and Int64 +
Int64: 20 steps; mixed Int64 and Double: about 26; today: 2". Then either (a) restate §12.6, P16,
and U-Q1 so the recommended multiple matches the corrected count (for example "a multiple of 10 on
the same-kind path"), or (b) shrink the template and keep 8. For (b), let `ScalarAddChecked` accept
an `Int64`/`Double` pair and do the exact conversion itself, which removes `Int64ToDoubleExact`, the
second and third arms, and both `Jump`s: the template becomes two reads, two absence tests, `Or`,
`Not`, `Assert`, one add, one box, which is 9 steps (4.5 times). Say which choice the document
makes, and correct "two Eq tests" to the true number in either case. Option (b) trades away the
VQL-worded diagnostic for `Bool` and mixed text/number pairs (line 1695 puts it in the template's
`Assert`), so state where that text then comes from.

### 2. (§7.5 lines 883-887; §7.2 line 740; §7.13 line 1215) Who owns a scope after `Yielded`

Full title: `CallScope` has two owners after a call yields: the RAII object and the stream.

**Problem:** §7.5 rule 2 says a call that returns `Yielded` "leaves its scope open, owned by the
stream. The caller holds the scope until the stream is closed. Closing the stream ends the scope."
The type index (line 1215) says `CallScope` is the "Move-only RAII owner of one LIFO scope entry;
destructor ends the scope", and §7.2 passes `CallScope &` into `invoke`, `run`, `readExport`,
`query`, and `createCallable`. Both statements cannot hold. If `close(stream)` ends the scope, the
`CallScope` object still exists and its destructor ends it a second time, and rule 3 makes
destroying a non-innermost scope "a violation that poisons the context". If the `CallScope` object
owns the entry, `close(stream)` cannot end it. The text also never says whether a stream and its
scope are one LIFO entry or two (rule 1 says "the innermost entry"; rule 3 says a scope "holds"
inner streams), what `query` (which returns a `StreamHandle`, not an `Invocation`) does to its
scope, or what the `CallScope` object is after the stream has been closed.

**Evidence:** Lines 740 to 746 (`beginScope` returns `std::unique_ptr<CallScope>`; five operations
take `CallScope &`), 880 to 890, and 1215. Rule 3 at line 887 makes a wrong guess a poisoned
context, so this is not cosmetic.

**Fix:** Replace rule 2 with: "A `CallScope` always owns its LIFO entry. A call that returns
`Yielded` or a `query` that returns a stream pushes the stream as one further entry above the scope;
the stream does not own the scope. `close(stream)` pops the stream entry only. The caller then ends
the scope by destroying the `CallScope` (or `Context::endScope`). `pull` and `close` take the stream
alone and act only if its entry is innermost." Add `Context::endScope(CallScope &) noexcept` to the
§7.2 listing so the explicit end has a name, and correct the sentence at line 887 to match.

### 3. (§9.1 lines 1308-1334) Descriptor-source table contradicts the validity table

Full title: The table that says where each descriptor comes from mixes conventions with symbol
kinds, contradicts the validity table, and never says where the convention is stored.

**Problem:** The first column of the "existing descriptors stay the executable truth" table is
headed "Convention" but its last row lists `InlineTemplate`, `Host`, `Generator`, `Initializer`, and
`PredicateSet`. Only the first two are conventions. `Generator` and `Initializer` are symbol kinds
whose conventions are `FrameRoutine` or `GraphRoutine` (validity table, lines 1327 to 1331), so a
`Generator` over `FrameRoutine` matches two rows with two different sources (the frame cells or a
signature record). `PredicateSet` is listed as getting a signature record with parameter, result,
and capture chains, but the validity table says `PredicateSet` has "none (no routine descriptor)",
and its descriptor is `LogicDescriptor` (§9.4). Separately, the `+d.module.convention` clone view
exists only in the signature record of that last row. For the three derived rows (`FrameRoutine`,
`GraphRoutine`, `Fragment`) the cell projection stores no convention field, and
`Export::routine->convention` is a producer field with no cell. A consumer that calls `describe` on
a `GraphRoutine` symbol therefore has no stated way to learn its convention, and §7.6 `bind` and
`invoke` branch on it.

**Evidence:** Lines 1306 to 1316 (table), 1320 to 1334 (validity table), 1395 to 1410 (§9.4,
`LogicDescriptor`), and §6.2 line 312 (`+d.module.signature` is "a signature record, or a reference
cell naming an existing frame, closure, or fragment descriptor").

**Fix:** Re-key the table by where the descriptor is stored, not by convention or kind: row A,
"signature reference to a frame or closure descriptor (conventions `FrameRoutine`, closure)"; row B,
"entry opcode wings (`GraphRoutine`)"; row C, "fragment fields (`Fragment`)"; row D, "a signature
record (`InlineTemplate`, `Host`)". Remove `Generator`, `Initializer`, and `PredicateSet` from the
last row; state that a `Generator` or `Initializer` uses row A or B by its convention and that
`PredicateSet` has `LogicDescriptor` only. Add one sentence: "The convention is read from the
descriptor's storage form: a reference to a frame or closure descriptor means `FrameRoutine`; wings
mean `GraphRoutine`; fragment fields mean `Fragment`; a signature record carries
`+d.module.convention`. `describe` returns it in `RoutineDescriptor::convention`."

### 4. (§6.7 lines 491-495; §7.2 line 693) `retire` is defined twice and has no stated effect

Full title: "Retire" means two different events, and `Runtime::retire` takes an immutable snapshot.

**Problem:** §6.7 first says "Retire is an op, not a flag": one link removes the module cell from
`d.stdlib` and another appends it to `d.module.retired`. The next sentence says "An artifact is
retired when no `ModuleSetHandle` snapshot, instance, `CallableHandle`, or open scope names it; the
runtime frees its handle slots at the next quiescent point." These are different events with
different triggers (a caller's request versus the last reference going away), and the lifecycle line
(471) has one `Retired` state for both. The ABI signature is
`Result<void> retire(ModuleSetHandle set, const ModuleId &module)`, but §6.7 and §7.2 say a
`ModuleSetHandle` is an "immutable snapshot", so it is unclear what the call mutates, whether it
returns a new set (as `publish` does), whether the module stays resolvable in snapshots taken
earlier, and what `lookup` answers afterwards. Nothing in the document describes this call. §11.1's
"the old generation retires when no ... pins it" uses the second meaning, and the first meaning
(request-driven) has no consumer.

**Evidence:** Lines 471, 491 to 496, 693, 1510, and the definition of `ModuleSetHandle` at line 719.

**Fix:** Split the states: `Retired` (unreachable from `d.stdlib`, request-driven) and `Reclaimed`
(no snapshot, instance, callable, or scope names it, so handle slots are freed). Change the
signature to `Result<ModuleSetHandle> retire(ModuleSetHandle base, const ModuleId &) noexcept`, and
say it returns a new snapshot without the module, performs the two structure operations, and leaves
older snapshots untouched; mirror the wording of `publish`. Rewrite the lifecycle line as
`artifact: Verified → Linked → Published → Retired → Reclaimed`. Update §11.1 to say "reclaimed".

### 5. (§7.7 lines 1002-1007; §6.2 lines 305, 331; §6.4 line 409; §16.3 line 2132) Fault names drift

Full title: Fault names used in prose and tests are not in the normative `FaultKind` list, and
`FaultKind::Cancelled` duplicates the `Cancelled` outcome.

**Problem:** §7.7 lists the module-layer kinds, including `Malformed` and `Unsupported`, and says
"there is one enum". The document then refuses by names that are not in that list:
`UnsupportedExtension` (line 305), `MalformedDescriptor` (line 331), and `MalformedPackage` (lines
409, 461, 529, 534, and the conformance fixture at line 2132). §17 uses `Unsupported`, and §9.1 uses
`Malformed`, so the same refusal has two spellings. The conformance suite asserts on these codes, so
an implementer must guess whether `MalformedPackage` is a kind, a `Malformed` with a `detail`, or a
`RefusalReason`. Separately, P13 adds `FaultKind::Cancelled` "for the stop-token exit", while §7.7's
cancellation paragraph says cancellation "returns `Cancelled`, not a `Failed` carrying a second
cancellation code". The document does not say that `FaultKind::Cancelled` is VM-internal and is
translated into the `Cancelled` outcome, nor how the runtime picks `CancelReason::Caller` or
`Unload` from a bare stop token (§7.6 offers no deadline reason any more).

**Evidence:** Lines 305, 331, 409, 461, 529, 534, 1002 to 1007, 1320, 1414, 2132, 2148, and the
current enum at `V/vortex_core.hpp:260-265` (`Budget`, `Contract` only).

**Fix:** Pick the §7.7 names and use them everywhere: `Unsupported` with an extension id in
`Fault::message` becomes `FaultKind::Unsupported` plus `RefusalReason::UnsupportedExtension`;
`MalformedDescriptor` and `MalformedPackage` become `FaultKind::Malformed` plus
`RefusalReason::MalformedDescriptor` or `MalformedPackage`. Add those three entries to
`RefusalReason` (§7.7) and make `RefusalDetail` legal on `Malformed` and `Unsupported` as well as
`Refused`. Add to the P13 paragraph: "`FaultKind::Cancelled` is internal to the VM. The runtime
translates it to the `Cancelled` outcome, choosing `Unload` when the module's instance is draining
and `Caller` otherwise; it never appears in a returned `Fault`." Change §16.3 fixture 3 to "refused
as `Malformed` with `MalformedPackage`".

### 6. (§13.1; §15 OAF-8, OAF-11, OAF-17) No card migrates the callers that OAF-17 requires gone

Full title: No OAF card owns migrating the stdlib's `exportSymbol` sites, the `resolve`, `call`, and
`has` callers, or the empty-vector `call` callers that OAF-17's acceptance test requires.

**Problem:** OAF-17 "deletes `VortexCore::findModule`, `getOrCreateModule`, the unconditional
`exportSymbol` append, the first-match `VortexStdLib::resolve`, and the empty-vector
`VortexStdLib::call`" and requires "Nothing in the tree calls a deleted function". §13.1 sizes the
work: `exportSymbol` has 120 call sites in `V/vortex_stdlib.cpp` plus the two compilers and one test
file; the joined-string API has "about 149" callers (144 in `tests/`, 5 in `V/vortex_host.cpp`); and
"callers of the empty-vector contract are migrated, not shimmed". No card's scope names this
migration. OAF-8 owns only the installer seam, UI module moves, and idempotent bootstrap; OAF-11
says "Do not modify a frontend" and lists no stdlib or test conversion; OAF-15 and OAF-16 cover the
frontends. OAF-17 is sized L for Vprolog, Vicon, and VLACE alone. The result is the round-1 defect
in a smaller form: a deletion with an owner but ~270 call-site changes without one, so the card
order in §15 can be followed to the end and OAF-17 still cannot pass its own test. The "two-argument
`(module, symbol)` convenience" named in the §13.1 `resolve` row is not declared in §7.2 either.

**Evidence:** Counted in the current tree: `grep -c 'exportSymbol(' V/vortex_stdlib.cpp` is 120; the
test and host callers of `call`, `resolve`, and `has` are 144 (`tests/`) and 5
(`V/vortex_host.cpp:158,164,508-509,622`). §13.1 lines 1814 to 1822, §15 table line 1955 (OAF-17),
and OAF-11 line 1974.

**Fix:** Add to §15: OAF-8 scope "convert the stdlib's 120 `exportSymbol` sites to the installer's
`addExport`"; OAF-11 scope "declare `Runtime::resolve(set, SymbolRef)` and the two-argument
`resolve(set, module, symbol)` convenience on `Context` or a host helper, and convert the 5 host
call sites in `V/vortex_host.cpp` and the 144 test call sites of `call`, `resolve`, and `has`";
OAF-17 acceptance wording "and a `grep` for each deleted function returns no match". Raise the OAF-8
and OAF-11 sizes if the owner disagrees with the current S/M/L/XL labels, and name the convenience
function in §7.2.

## MINOR

### 1. (§11.3 line 1570; P6 line 1890; OAF-16 line 2051) Register cross-references wrong

§11.3 says the VAgent first-match scans are replaced "(P8 lists the files)"; the files are in P17
(P8 is the host and stdlib move). The P6 row says "(the P16 setting coupling)" and OAF-16's test
line names "P16 suites", but register entry P16 is the opcode-row proposal. The tree's `P16` is the
VAgent checkpoint ceremony (`V/mesh_actor.hpp:24-28,260-273`, `X/vagent/p16.hpp`,
`tests/xuzz/vagent_p16_test.cpp`). Fix: "(P17 lists the files)"; write "the VAgent P16-ceremony
coupling (`V/mesh_actor.hpp:260-273`)" and "the VAgent `p16` suites" so a reader does not look up
register entry P16.

### 2. (§12.2 line 1683) `ScalarRead` still publishes "the empty reference"

§7.3 and §1 item 6 removed "empty reference" as a concept ("A `Reference` always has a target"). The
`ScalarRead` row says "Zero results publish the empty reference (`absentAnswer()`)". A reader will
take that as a `Reference` with no target. Fix: "Zero results publish `Absent` (`absentAnswer()`,
`V/vortex_core.hpp:67`)".

### 3. (P12 line 1896; §6.7 line 493) The 31-name count needs a third section

P12 says "31 dimension names filed (listed in §6.2 and §9.1)". Counting `d.module.*` names gives 20
in §6.2, 10 in §9.1, and the 21st §6.2 name `d.module.retired` appears only in §6.7. Without §6.7
the lists give 30. Fix: "(listed in §6.2, §6.7, and §9.1)". Also `+d.module.version` is a text label
on `M` and an Int64 on a payload block (lines 301 and 313); say so or rename the second
`payload-version`.

### 4. (§6.1 lines 243-247; §7.2 lines 731-732; §9.1; §9.4) Types and fields defined twice

`SymbolRef` and `ModuleId` appear in prose at §6.1 and as code at §7.2, with `ModuleId` used by
§7.1's listing before its definition. `Export::definition` and `RoutineDescriptor::entry` are both a
`DefinitionRef`, and `LogicDescriptor::predicate` repeats `Export::key`, so each can contradict the
other. Fix: define `ModuleId` and `SymbolRef` once in §6.1 and cite them in §7.2; say that
`Export::definition` is authoritative and `RoutineDescriptor::entry` is derived from it, and drop
`LogicDescriptor::predicate` (the key already carries it) or add a verify rule that they agree.

### 5. (§7.2 lines 699-715, 740-741) Release and bind wording

"Every handle kind is released by `Runtime::release`" conflicts with §7.10 ("A `Context` is
thread-confined") for `CellHandle`, `StreamHandle`, and `CallableHandle`, whose state lives in the
context's arena, and with `Context::close(StreamHandle)`. The `bind` comment lists "Routine,
HostRoutine, Fragment" but §6.6 routes `Generator` and `ClosureTemplate` calls through a
`CallableHandle` as well. Fix: say context-owned handles are released through `Context::release` (or
`Runtime::release` only when called on the owning context's thread) and that releasing a
`StreamHandle` is `close(Abandon)`; add `Generator` to the `bind` comment.

### 6. (§12.3 line 1712; §9.2; §18 line 2208) "Allowlist" is not a term §9.2 defines

§12.3 says "every opcode is in the §9.2 allowlist", and §18 item 15 says "The allowlist is derived
from the opcode table". §9.2 defines a derived predicate over `OpcodeInfo` and an explicit exclusion
list, and uses neither "allowlist" nor "denylist". Fix: use "the §9.2 legality rule" in both places.
Also the §13.1 `resolve` row says "About 149 call sites" without saying that the count covers
`call`, `resolve`, and `has`; add "of `call`, `resolve`, and `has`".

VERDICT: NOT CONVERGED
