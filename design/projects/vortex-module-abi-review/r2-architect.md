# Round 2 critique: System Architect (vortex-module-abi.md)

Paths below are relative to the repo root. `doc:N` means `design/vortex-module-abi.md` (revision 2)
line N. `X/` is `apps/common/xanadu/`, `V/` is `X/vortex/`, `Z/` is `X/zigzag/`. Line numbers were
read from the current tree. No build was run. Tally: 0 BLOCKING, 6 MAJOR, 6 MINOR.

Checklist outcome in one line each:

- Core/extension split: sound. §7 is the core tier, §17 lists 15 reserved ids, OAF-13 is unfunded
  and is a dependency of no card (doc:1946-1960 table, doc:2144-2170). The remaining core weaknesses
  are pricing errors, not scope (MAJOR 3, 4, 6).
- Reuse of existing mechanisms: `ActorGrant`, arena fuel, VM cycles, `FaultKind`, `CellValue`,
  `ChoicePoint` and `reclaim` are reused and the citations I opened hold. One reuse is wrong:
  template legality reads `OpcodeInfo::impure`, which P2 deletes (MAJOR 1).
- Limits and settings: every limit in the table has a key, unit, default and price. The root
  account's fuel, cell, scratch and depth defaults, and the initializer bound, are not in it (MAJOR
  5).
- `VortexHost`: the destination is legal. The build and test link consequences are not stated (MINOR
  7).
- Materialization pricing: the per-context figure is stated and is too low; the sealed-artifact
  ceiling is not priced at all (MAJOR 4, 6).
- Proposal Register: complete as to files, with sound fallbacks. It misses the template-legality
  change to `opcode_table.hpp` and has two stray citations (MAJOR 1, MINOR 9, 10, 11).

## Status of previous BLOCKING/MAJOR findings

- R1.1 (No Proposal Register): RESOLVED. §14 has P1 to P18 with files, why-not-caller, price and
  fallback, and §14.1 maps every OAF card. Gaps are MAJOR 1 and MINOR 9, 10, 11.
- R1.2 (Wildcard machinery on the critical path): RESOLVED. §7 is titled "required core tier", §17
  holds the extension tier, OAF-13 is "unfunded" and appears in no `Depends on` cell
  (doc:1946-1960), and §11.8 now says "Core constraint" versus "Reserved extension".
- R1.3 (Budget, grant and fault models duplicate three existing ones): RESOLVED. §7.8 maps the ABI
  fields onto `workRemaining_`, `cycleRoom_`, `setExecutionLimits`, `FrameLimits::maxDepth`; §10
  maps `ActorGrant` field by field; §7.7 grows `FaultKind` in place (P13). The claim that
  `maxLiveCells` is read nowhere is correct (`V/mesh_actor.hpp:68`).
- R1.4 (Most handle kinds have no release path): RESOLVED. `Runtime::release` is generic over every
  handle kind (doc:698, doc:714), `Retired` is defined (doc:491-495), and §16.1 has the 10,000-cycle
  flat-table row. The retained cells of a retired generation are a new problem (MAJOR 2).
- R1.5 (Session generations and caches grow without a retention rule): PARTLY. The VQL case is
  fixed: the overwrite map is kept, interactive use publishes nothing, and one session module
  replaces its path (doc:1500-1512). The generic mechanism still retains every retired generation
  (MAJOR 2). Cache bounds are reserved with `ext.budget-extra`, which is acceptable because no cache
  exists in the core tier.
- R1.6 (Raw-scalar opcodes 111-118 put VQL policy in core and multiply VM steps): PARTLY. The roster
  is four rows in OAF-12, the consumer column exists, 128 is cited as `maxInferredScalarTextBytes`,
  and a numeric gate exists (doc:1796-1807). The step count in the gate is wrong by the document's
  own template, and the recommended default rejects that template (MAJOR 3). The sealed-artifact
  cost is not in the gate (MAJOR 4).
- R1.7 (Frontend payloads are opaque byte blobs): RESOLVED. A payload is a cell subtree under
  `+d.module.payload-root` plus an optional scalar-only opaque cell; a reference inside the opaque
  part is `MalformedDescriptor` (doc:326-330).
- R1.8 (No limit has a default, a unit, or a `system://` home): PARTLY. §7.8 has eight keys with
  defaults and inherited values, and the keys follow `X/system_docs.hpp:277-287`. The root account's
  defaults and the initializer bound are still undefined (MAJOR 5).
- R1.9 (`VortexHost` and UI-module relocation have no legal destination): RESOLVED. §13.4 names
  `apps/common/ui/vortex_host.{hpp,cpp}`, `apps/common/ui/vortex_stdlib_ui.*` and `apps/xuzz/`,
  checks the include direction, and adds a boundary test. Build-link and naming points are MINOR 7
  and 8.
- R1.10 (Per-context module materialization is not priced): PARTLY. §7.10 prices the stdlib per
  context by counts and adds an OAF-8 measurement gate. The one figure it states, "about 120 cells
  per context", counts only the kind views (MAJOR 6).

## BLOCKING

None.

## MAJOR

### 1. (§9.2, §12.3, §14 P2, lines 1365, 1735, 1886) Template legality reads a field that P2 deletes

**Problem:** Inline-template legality is "derived from the opcode table": an opcode is legal only if
its `OpcodeInfo` has `meshRunnable`, `family == Plain`, and none of `stream`, `readsHostState`,
`impure`, `sourceMutatingFrom` (doc:1364-1365, restated at doc:1735). OAF-2 (P2) removes `impure`
from `OpcodeInfo` and moves it to VAgent (doc:1886, doc:1942), and OAF-2 lands before OAF-12 in the
card order (doc:1942, doc:1946). The §9.2 rule therefore refers to a field the register deletes. The
field is also not a core fact: its doc comment is "A structural write; vagent's validate refuses it
inside a pure fragment". Using it as the core legality predicate re-homes VAgent policy in core
under the sentence that forbids it ("A core entry point never says ... skip `$owner`", doc:188). The
register also does not list the "explicit exclusion list kept next to the table" (doc:1369-1370) as
a change to `V/opcode_table.hpp`; P16 names that file only for the scalar rows and the retirement of
58 and 65.

**Evidence:** `V/opcode_table.hpp:249-250` (`bool impure{false};` with the VAgent comment) and
`:251-252` (`vagentValidates`). `X/vagent/meta.cpp:154` is the only reader
(`if (row.impure) append(impureTail, ordinal)`), plus `:565-568` and `:636-637`. doc:1886:
"`V/opcode_table.hpp` (remove `vagentValidates`, `impure`, `vagentCanonicalIn/Out`)". The template
needs no write test of this kind: `meshRunnable` already means "its effects stay in the private
arena and it is a function of the artifact alone" (`V/opcode_table.hpp:243-245`), and a template
instantiated into a call site's private slots can write those slots.

**Fix:** In §9.2 delete `impure` from the predicate and say so: "`impure` is VAgent policy and is
removed by P2; template legality uses only core fields". If the owner wants a write exclusion for
templates, name a core field (`mutatesStructure`, set by the structure-writing rows) in OAF-12 and
list it in P16's files and price ("one `bool` per row, read by P2's VAgent table builder"). Add the
exclusion list and the legality predicate to P16's "Existing files touched" and "Price" columns.
Re-run the §12.3 type check against the reduced predicate.

### 2. (§6.7, §11.1, lines 491-496, 1508-1512) Retired generations stay reachable and are never collected

**Problem:** Retirement "appends it to a `d.module.retired` rank off `home`" (doc:493). A module
cell on a rank hanging from `home` is reachable from `home` for as long as the arena lives. The only
thing the runtime frees on retirement is "its handle slots" (doc:495). §11.1 then says "Retention is
bounded in two places ... the old generation retires when no `ModuleSetHandle`, instance, or
callable pins it" (doc:1508-1512), which is true of the handle table and false of cells. A REPL that
exports a session module N times therefore keeps N complete generations (definition table, op
enumeration, payload graphs, signature records) in the arena: linear growth with no bound, which is
the defect R1.5 reported in a different form. The rank is also redundant: the module set at any time
T is already recoverable from the `d.stdlib` rank history (doc:497-501), so a second durable list
adds a second source of truth.

**Evidence:** `Z/arena_manifold.hpp:1165-1176` (`reclaim`: "a cell survives when a root, a cell it
links to or from, or a reference `namedBy` reports ... reaches it"; refused "when a cell below the
floor links into the cells that would move"). `home` is minted at arena genesis, below
`identityFloor()` (`Z/arena_manifold.hpp:1161-1163`), so a retired cell linked from it is never
collectable, and a later publish links a below-floor cell to a new cell above the floor. The VQL
reclaim caller supplies its own roots (`X/vql/reclaim.cpp:150-246`), which is how a session arena is
collected today.

**Fix:** Delete the `d.module.retired` rank. Replace the retire bullet with: "Retire is one op: a
`link(prev, d.stdlib, POS, next)` that removes the cell from the rank. The cell then has no
referrer. In the store regime its history stays in the ops (that is the module set at an earlier
microversion); in the arena regime `reclaim` collects it once no snapshot, instance or callable
roots it." Add to §7.4 "Pinning": retired generations that a `CallableHandle` or open stream still
needs are roots passed to `reclaim`. Add a §16.1 lifecycle row: "arena cell count is flat across
1,000 export-and-replace cycles after one `reclaim`". Say in §6.7 that publishing into an arena
whose `reclaimFloor_` is already set links a below-floor cell into a movable cell, and state the
consequence for `reclaim` (refusal) or the fix (publish only before the floor is set, or mint the
tail link from a cell above it).

### 3. (§12.3, §12.6, lines 1720-1740, 1796-1800) The step count undercounts the template and the recommended gate rejects it

**Problem:** §12.3 says the template is "about twelve" steps, "about 6 times today's two steps", and
§12.6 recommends a gate of 8 times. Counting the template as written, one opcode per step: two
`ScalarRead` (2), two `IsAbsent`, one `Or`, one `Not`, one `Assert` (5), two `ScalarKind` (2), `Eq`
of the kinds (1), the membership test `kl in {Text, Int64, Double}` (three `Eq`, two `Or`, one `And`
to join with `kl == kr`: 6), one `Branch` (1), `ScalarAddChecked` (1), and the closing
`VqlBoxScalar` (1) = 19 steps, plus a `Jump` over the else branches. That is about 9.5 times the two
steps of `VqlAdd` then `VqlBoxScalar`. The document's own parenthetical list (two reads, two absence
tests, a join, an assert, two kind reads, a comparison, a branch, the add, the box = 12) omits the
`Not`, the three-way membership test and its joins. The prose at doc:1730 says the membership test
"is two `Eq` tests joined by `Or`", which cannot cover three kinds. With the recommended default of
8, OAF-12 as specified fails its own gate and the fallback (keep `VqlAdd` as a VQL-owned opcode) is
taken before any benchmark runs. The owner then decides U-Q1 on a number that is about 35 percent
low.

**Evidence:** doc:1714-1725 (the template), doc:1730, doc:1739-1741, doc:1798; one cycle per step
(`V/vortex_vm.cpp:5748`, `V/vortex_vm.hpp:618`). `IsAbsent` is `V/opcode_kind.hpp:383` (a single
Slot-to-Bool opcode).

**Fix:** Recount in §12.3 from the final template and print the count per path (`Int64+Int64`,
`Text+Text`, mixed, refused). Then either (a) set the recommended default from the real number (for
example 10) and say so, or (b) shrink the template so the claim is true: fold the kind dispatch into
`ScalarAddChecked`'s existing contract (it already refuses every pair but the accepted ones,
doc:1679) and keep only `ScalarRead`, `ScalarRead`, the absence assert, the Int64/Double promotion
branch, the add and the box; that is about 9 steps. Correct "two `Eq` tests" to the actual test.
Record the count as a number in the benchmark gate, and keep the sentence "the old opcode count is
not a correctness oracle" (doc:1805).

### 4. (§12.6, §7.8, lines 1787-1789, 1796-1807) Template expansion is not priced against the sealed-artifact ceiling

**Problem:** The gate prices cycles and wall time only. A sealed mesh artifact is capped at 512
cells and 512 instructions by default, and `validateProgram` and the decoder both refuse more
("Vortex artifact cell/instruction budget exhausted"). Inline templates are "instantiated before
sealing, so a sealed artifact holds only runnable primitive opcodes" (doc:1787). Each `+` therefore
grows from two instructions to about nineteen (MAJOR 3) and from a few cells to one result and
several private slots per call site. A VQL program of roughly 25 `+` operations that fits today
exceeds the artifact ceiling after the change, and it does so as a hard refusal, not a slowdown. The
ceiling is `SyntaxLimits::tokens`, a parsing limit reused as the artifact size limit, and it is not
in the §7.8 settings table. The same factor applies to persisted size: a stored program carries one
64-byte `CompactOpNode` per instruction.

**Evidence:** `V/mesh_evaluator.hpp:26-30` (`std::size_t tokens{512};`),
`V/mesh_evaluator.cpp:151-154` (`program.cells.size() > limits.tokens`,
`instructions.size() > limits.tokens`) and `:341-343` (the decoder).
`V/mesh_evaluator.cpp:145-147,182-183` for the `meshRunnable` check the template instance must pass.
doc:1787-1789 and doc:1107-1108 ("mesh sources through `SyntaxLimits`") treat this limit as settable
and sufficient.

**Fix:** Add two gate metrics to §12.6: instruction and cell count of a sealed `a + b`, and the
largest existing mesh-eligible VQL sample before and after (the program count that crosses 512). Add
a row to the §7.8 table: `vortex.mesh.max_artifact_nodes`, unit nodes, default 512 until the owner
changes it, inherits `SyntaxLimits::tokens`, price "decode memory linear in nodes", and list
`V/mesh_evaluator.cpp:151-154,341-343` in P16's files (or P15's) so the ceiling is a setting rather
than a quiet cap that a refactor of `+` moves. If the gate fails on this metric, the fallback of
§12.6 applies unchanged.

### 5. (§7.8, §6.7, lines 504, 1071-1074, 1098-1105) The root budget and the initializer bound have no defaults

**Problem:** `nullopt` in `BudgetLimit` means "inherit the caller's remaining value"; "the root
account takes the runtime's defaults (§7.8 settings below)" (doc:1072-1073). The settings table has
no key for root fuel, cells, scratch bytes or activation depth. The only budget key is
`vortex.call.max_cycles`. In the arena, an engaged fuel limit exists only after `setExecutionLimits`
is called; `workRemaining()` is "nullopt when work is unlimited" (`Z/arena_manifold.hpp:707-722`),
and a new context never calls it. So a `Context::invoke` with a default `BudgetLimit` runs with
unlimited fuel, cells and scratch. §6.7 says initializers are "bounded" (doc:504) and §8.2 promises
"a child call cannot exceed its parent's remaining budget" (doc:1255), but a bound whose root is
unlimited bounds nothing. A package initializer is the one place untrusted code runs without a
caller-supplied request. The same paragraph says kept limits "that are already settable are not
repeated" (doc:1107), which is true of the setter and not of its default.

**Evidence:** `Z/arena_manifold.hpp:707-713` (`setExecutionLimits` takes plain `size_t` values and
always engages them), `:722-724` (`workRemaining()` is `nullopt` when unlimited);
`V/vortex_vm.hpp:141` (`FrameLimits::maxDepth{128}` is the only existing default among the five);
doc:1098-1105 (the table); doc:504.

**Fix:** Add four rows to §7.8: `vortex.call.max_fuel`, `vortex.call.max_cells`,
`vortex.call.max_scratch_bytes` (units: fuel, cells, bytes) and `vortex.call.max_depth` (inherits
128), each with a default and a price, and state "`Runtime::create` calls `setExecutionLimits` with
these before the first call; a context never runs unlimited". Define the initializer bound as
"`instantiate` runs each initializer under the root defaults, further capped by an optional
`InstanceOptions::budget`", and add that field. Add a §16.1 budget row: a default `BudgetLimit`
exhausts at the setting, and an infinite-loop initializer fails `InitializationFailed` with the
instance set unchanged. Use the existing defaults of `ActorGrant` or `ValueLimits` where they apply
instead of new numbers, and say which.

### 6. (§6.2, §7.10, lines 307, 1156-1175) The per-context price states one number and it is too low

**Problem:** §7.10 says each export gains a kind view cell and two links, "about 120 cells per
context" (doc:1167). That counts only the §6.3 kind views. The cell projection adds, for every
module a context installs: one reference cell per instruction cell in the op enumeration (doc:307,
"mirroring `d.image-ops`"), one reference cell per definition, the id text cell, three Int64 cells
and a version text for the manifest fields, dependency, binding and service records, and, for the 21
`HostRoutine` exports, a signature record with clone views per parameter and result (doc:1318).
`VortexStdLib` mints its instructions with 171 `mintOpcode`/`mintOp` sites in `V/vortex_stdlib.cpp`
(static sites; loops raise the dynamic count), so the op enumeration alone adds at least that many
reference cells per worker context, an order more than 120. The document also says the stdlib
installer modules carry installer-constant `ModuleId`s and are never hashed (doc:1163-1166); a
module that is never verified or promoted does not need its op enumeration at all. As written, the
stated price is not the price of the design, and the OAF-8 gate compares against it.

**Evidence:** doc:307, doc:1329, doc:1156-1175; `V/vortex_vm.cpp:312-343` (`registerProgramImage`
reads one reference cell per op: "An op is named by a reference cell"); `V/vortex_stdlib.cpp`
(`grep -c "mintOpcode(\|mintOp("` = 171); `V/vortex_stdlib.hpp:398` (`bootstrapCellCount()`).

**Fix:** Replace "about 120 cells per context" with a formula: per module,
`1 + 4 (manifest scalars and id) + definitions + exports x (1 kind view + signature cells) + instruction cells (op enumeration) + dependency, binding, service records`,
and state which terms apply to installer modules. Decide in §6.7 that an installer-owned module
builds its op enumeration and definition table lazily, at its first `exportModuleToStore`, promotion
or `verify` (the only readers, doc:541), and costs a context only its manifest fields and kind views
until then. Keep the OAF-8 gate but name the three measured quantities against the formula, so a
number above the formula fails the card.

## MINOR

### 7. (§13.4, lines 1853-1865) `VortexHost` move: the headless test link and the stated reason

The destination is legal. Two gaps remain. First, `xuzz_test` links `$(XUDU_CORE_OBJS)` plus a short
explicit list of UI objects, and the comment says it is "deliberately engine-only at link time"
(`Makefile:1055-1057`). 52 files in `tests/xuzz` include `vortex_host.hpp`
(`grep -rl vortex_host.hpp tests` counts 52, none in `tests/zigzag`). After the move the link line
needs `$(OBJDIR)/apps/common/ui/vortex_host.o`; OAF-7 and P8 do not list the Makefile, and
`vortex_host.cpp` must stay renderer-free. Add both to OAF-7. Second, §13.4 argues the host "is a
multi-frontend composition root, not a UI class" and then files it under `apps/common/ui/`. Say the
real reason in one sentence: the host installs `std:ui` and `std:bridge`, which move to
`apps/common/ui/`, and the host registers native routines against those symbols
(`V/vortex_host.cpp:169-176`), so it must sit above them.

### 8. (§13.4, lines 1868-1873) `std:nav` is listed as both leaving and staying

`buildNavModule (UI action lists)` leaves the stdlib (doc:1868), and "Generic `std:nav` and
`std:zigzag` routines ... stay" (doc:1872). `RoutineKind` has `NavHopHead`, `NavHopTail` and
`NavJumpHome` as core native routines (`V/vortex_stdlib.hpp:91-130`). State which `std:nav` symbols
move (the `Acknowledge` action lists) and which stay (the three hop and jump routines).

### 9. (§14 P6, line 1890) P6 cites a P16 that is not its coupling

P6's files include "`V/mesh_actor.*` (the P16 setting coupling)". P16 is the raw-scalar proposal. If
this refers to the mesh-artifact ceiling, name it and tie it to MAJOR 4. If it is stale, delete it.
P6 should state what changes in `mesh_actor.*` or drop the file.

### 10. (§14 P7, line 1891) P7 lists `V/mesh_value.cpp` with no change described

§6.9 says an unmarked `OpHandle` in a published value arrives as a `ForeignOpHandle`
(`V/mesh_value.cpp:515-534`) and "the two rules never meet", so no change is needed there. Remove
the file from P7, or state the change.

### 11. (§14 P13, line 1897) The P13 fallback does not match the guarantees it leaves

The fallback says only "generators cannot tell `End` from `Failed`". Without P13 the ABI also cannot
give `Cancelled` from a VM stop (`V/vortex_vm.cpp:5677-5683`) or `NoSolution` from `Fail`
(`V/vortex_vm.cpp:4605-4615`), yet §8.2 item 6 and §16.1 "Outcomes" promise all four are
distinguishable. List the §8.2 and §16.1 rows that weaken under the fallback, so declining P13 is a
priced choice.

### 12. (§12.2, §19 U-Q1, lines 1678, 1666-1668) Two core rows have no consumer and no owner decision

`Int64ToDoubleExact` and `ScalarAddChecked` list "None in tree today" and the preamble says the
owner decides in U-Q1 (doc:1678). U-Q1 asks about `InferScalarText`, `TargetValueEquals`, the step
multiple and the worker-start bound only. Add the two rows to U-Q1 with the recommended default
(accept as typed-bit mechanisms, or fold into the VQL-owned opcode if the gate fails). Also,
`vortex.module.max_closure_cells` is documented in cells, while the literals it replaces are
`PromotionBudget::maxOps` (`V/vortex_stdlib.cpp:3566,3588`); use "ops" or say the budget counts
both.

VERDICT: NOT CONVERGED
