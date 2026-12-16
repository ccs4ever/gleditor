# Round 3 critique: System Architect (vortex-module-abi.md)

Paths below are relative to the repo root. `doc:N` means `design/vortex-module-abi.md` (revision 3)
line N. `X/` is `apps/common/xanadu/`, `V/` is `X/vortex/`, `Z/` is `X/zigzag/`. Line numbers were
read from the current tree. No build was run. Tally: 0 BLOCKING, 4 MAJOR, 5 MINOR.

Checklist outcome in one line each:

- Layer separation: holds. `module_abi.hpp` includes only `fault_kind.hpp`, `predicate_key.hpp`, and
  the standard library (doc:745-747). `VortexHost` goes to `apps/common/ui/` and the boundary test
  is in OAF-10 (doc:2480).
- Tier split: holds for the module, handle, scope, call, and budget machinery. It does not hold for
  inline templates, which are core machinery whose only consumer fails its gate (MAJOR 4).
- Honest U-Q1 pricing: correct. I recounted the §12.3 listing by path and got 14, 19, and 22 steps
  with the box and 19 for a refused operand. The cell table also adds up: 27 instruction cells, 18
  private slots, 5 constants, 1 result cell, 51 in all, so `floor(512 / 51)` = 10 additions. The
  default outcome (keep opcodes 58 and 65) is stated in §1 item 12, §12, PR-16, and U-Q1 and agrees
  in all four.
- Settings table: 14 rows, and the count matches PR-15. Defaults trace to real precedents
  (`ValueLimits` at `V/mesh_value.hpp:25-29`, `FrameLimits` at `V/vortex_vm.hpp:140-146`,
  `ScopedChoiceLimits` at `V/vortex_vm.hpp:309-312`, `ShapeLimits::reclaimTriggerCells`). The root
  budget rows have no stated semantics (MAJOR 3).
- Retirement and reclaim: retirement is now one plain unlink and `d.module.retired` is gone. The
  collection policy built on it does not work as written (MAJOR 1, MAJOR 2).
- Growth to 3013 lines: most of the growth is priced, cited, and tied to a card. The exception is
  the inline-template tier (MAJOR 4).

## Status of previous BLOCKING/MAJOR findings

- R2.1 (Template legality reads a field that PR-2 deletes): RESOLVED. §9.2 (doc:1851-1882) reads
  only `meshRunnable`, `family`, `stream`, `readsHostState`, `sourceMutatingFrom`, and the control
  target. I checked that the seven `impure` rows
  (`V/opcode_table.hpp:619,633,651,669,684,1309,1501`) each carry `sourceMutatingFrom`
  (`:623,637,654,673,686,1311,1505`), so dropping `impure` loses no exclusion. PR-16 now names the
  predicate and the exclusion list. `IsAbsent` is removed from the template.
- R2.2 (Retired generations stay reachable and are never collected): PARTLY. The retired rank is
  deleted and retire is a plain unlink (doc:565-583), so a retired cell is no longer kept alive by
  `home`. But the collection that is supposed to follow cannot run in the two cases that matter: the
  call path (MAJOR 1) and replacement of a generation (MAJOR 2). U-Q16 records the second as a
  limit, but §11.1 and §16.1 still claim bounded retention.
- R2.3 (Step count undercounts the template, and the gate rejects it): RESOLVED. The listing and
  per-path counts are correct (checked above), the gate is not moved, and §12.6 states that the
  template fails it. The U-Q1 default outcome is explicit.
- R2.4 (Template expansion not priced against the sealed-artifact ceiling): RESOLVED. §12.3 prices
  51 cells and 27 instructions per `+`. `vortex.mesh.max_artifact_nodes` is a settings row
  (doc:1512) and PR-6 splits the cap from the parser bound (doc:2508). The artifact count is a gate
  metric (doc:2379-2381). `V/mesh_evaluator.cpp:151-154,341-343` and `V/mesh_evaluator.hpp:26-30`
  confirm the 512 cap.
- R2.5 (Root budget and initializer bound have no defaults): PARTLY. Four root keys exist with
  defaults taken from precedents, and `InstanceOptions::budget` exists. But the document does not
  say whether a root key bounds one call or the life of the context, and the arena's counters are
  life-of-context counters (MAJOR 3).
- R2.6 (Per-context price states one number and it is too low): RESOLVED. §7.10 gives a formula
  (doc:1607-1621), builds installer definition tables and op enumerations lazily, and the OAF-8 gate
  compares measured growth with the formula. Small residuals are MINOR 8.

## BLOCKING

None.

## MAJOR

### 1. (§7.5, line 1202) The reclaim floor ignores the pooled cursors it creates

Full title: The pinned floor of the collection policy sits below pool cursors that are linked from
`home`, so every collection after the first new depth is declined.

**Problem:** §7.5 defines `pinned` as "one past the highest cell of the newest live published
generation" (doc:1202-1203) and keeps every cursor on a pool, one per LIFO depth, spawned the first
time a depth is reached (doc:1191-1194). A pool cursor spawned after the newest generation was
published has a cell number above `pinned`. `spawnCursor` links that cursor onto the tail of
`home +d.cursors`, and the tail is `home` or an earlier cursor, a cell below the floor. `reclaim`
refuses, changing nothing, when any cell below its floor links into a cell at or above the floor,
whether or not that cell is live. So the sequence "publish a module, invoke it (spawns the depth-0
cursor), invoke it 10,000 more times" declines every collection with `LinkedFromOlderCell`. The
document says "A declined collection is logged and is not an error" (doc:1206), so the context
silently keeps every `Commit`-ended call's cells. The §16.1 "Cost of calls" row (doc:2764) cannot
pass: `cellCount()` grows without bound until the next `publish` raises `pinned` above the cursor.
This is the unbounded retention that R1.4 and R2.2 were raised against, now on the hot path.

The same refusal applies to any other cell a call or an initializer links from a cell below the
floor (instance state an initializer links into a `home` rank, for example). `pinned` is defined by
one cause, the generation rank neighbour, and the arena's rule has more than one.

**Evidence:** doc:1191-1206. `V/vortex_vm.cpp:666-680` (`spawnCursor`: `makeCell`, then
`link(rankTail(home, d.cursors), d.cursors, ..., cursor)`); `Z/cell_views.hpp:258-262` (`rankTail`
is the last cell of the rank). `Z/arena_manifold.cpp:2947-2967` (the loop over every cell below
`floor`; any link whose end is `>= floor && < count` returns `LinkedFromOlderCell`). The VQL caller
handles this refusal by raising its floor: `X/vql/reclaim.cpp:251` (`pinEverything()` on any refusal
that is not `MarksOutstanding`). The document copies the trigger and the call but not that response.

**Fix:** Replace the `pinned` sentence with a rule that covers the arena's real criterion: "`pinned`
is the larger of one past the newest live generation and one past the highest cell that any cell
below it links to. The context tracks the second term: it raises `pinned` past each pool cursor and
its name cell when it spawns one, and on a `LinkedFromOlderCell` refusal that names cell `c` it sets
`pinned = c + 1` and retries, at most once per distinct refused cell, so each refusal permanently
gives up the garbage below `c` and nothing else." State the price (garbage below the newest pool
cursor is not collected, bounded by one call's cells per depth, 128 depths at most). Add to §16.1
"Cost of calls": a context whose first call comes after a `publish` still returns to flat
`cellCount()` after 10,000 calls. The alternative, pre-spawning all `vortex.abi.max_scope_depth`
cursors at context creation before any publish (256 cells at the default), is simpler and also
acceptable; name which one is chosen.

### 2. (§11.1, line 2016) The VQL session retention claim contradicts U-Q16

Full title: A session export publishes the new generation before retiring the old one, so each
retired generation sits below a live one and is never collected, while §11.1 and §16.1 say it is.

**Problem:** §11.1 says a replaced session module is "retired by a plain unlink once no live module
depends on it (§6.7), and collected once nothing pins it", and calls retention "bounded in two
places" (doc:2016-2019). §6.7 and U-Q16 say the opposite for exactly this order: `reclaim` never
moves cells below its floor, the floor must sit above the newest live generation, and "a retired
generation below a live one is collected only after the live one is gone or the context is recycled"
(doc:573-583, doc:2976). Replacement publishes generation N+1 above N (doc:561-564), and N is
retired afterwards, so N is always below a live generation. In an arena, which is the only regime
the session path uses (the store regime is for promoted modules), every export of a session leaves
one complete generation (definition table, op enumeration, payload graphs) uncollectable. The growth
is linear in the number of exports, which is the defect R1.5 reported for the REPL. The §16.1
Lifecycle row hides it: "arena cell count is flat across 1,000 export-and-replace cycles after one
`reclaim` when no live generation sits above the retired one" (doc:2770). A replacement cycle always
has a live generation above the retired one, so the row passes only on a sequence the REPL never
runs. The default in U-Q16 (promote the live generation into the base and recycle the context)
invalidates every handle, instance, and callable in a REPL on each export.

**Evidence:** doc:561-564, 573-583, 2016-2019, 2770, 2976. `Z/arena_manifold.cpp:2947-2967` (the
below-floor refusal). The chain: the older neighbour on the `d.stdlib` rank links to the live
generation, so a retired cell below it can never be above the floor.

**Fix:** Make the cheap case work instead of recording it as a limit. §11.1 says a session module
has no dependency on any earlier export and no dependents, so it can retire its predecessor before
it publishes its successor. Define `PublishOptions::replaceExistingPath` (doc:877, which today has
no stated meaning beyond §6.7) as: build the new generation's cells unreachable; if no live
published module names the old id, retire it, run the §7.5 collection (the built cells are
`ModuleHandle` roots and are renumbered), and only then perform the publishing link. If dependents
exist, the old generation stays live and the call says so in its result. Rewrite the §11.1 retention
sentence to that sequence, restate U-Q16 as the limit for generations that cannot be retired first
(a dependent holds them), and change the §16.1 Lifecycle row to "arena cell count is flat across
1,000 replace cycles of a dependency-free module". Leave "recycle the context" as the answer only
for the dependent case.

### 3. (§7.8, line 1461) Root budgets are lifetime counters priced as per-call ceilings

Full title: The root account is armed once at `createContext`, but fuel, cells, and scratch are
lifetime counters in the arena, while the table prices them as per-call limits.

**Problem:** §7.8 says "The root account takes the settings of the table below, which
`Runtime::createContext` applies to every new context before its first call" (doc:1461-1463), and
the table prices `vortex.call.max_fuel` as "A runaway call spends at most this much arena work",
`max_cells` as "A call may mint at most this many cells above its entry", and `max_scratch_bytes` as
"A call may add at most this much scratch text" (doc:1506-1508). The arena does not work that way.
`workRemaining_` is one decrementing counter that is armed once and spent for good, and the document
itself says "Spent fuel is not refunded" (doc:1466, 2767). The cell ceiling `allocationLimit_` is an
absolute slot count, and `scratchLimit_` is compared with the absolute `scratch_.size()`. Arming the
root once therefore gives the context a life-of-context fuel of 100,000,000 units, an absolute cap
of 1,048,576 cells (module cells, instances, and uncollected garbage all count), and an absolute 64
MiB of scratch. A host that keeps one context for its whole run exhausts fuel after enough calls and
then every call returns `Budget`, with no way to re-arm it. An implementer cannot tell from the text
whether to arm the root once, at each outermost entry, or never. The mesh path already takes the
life-of-actor reading (`maxInstructions` "applied once at spawn", doc:1480-1483), so the two
meanings coexist on the same arena accessors with no rule that says which applies.

**Evidence:** `Z/arena_manifold.hpp:707-713` (`setExecutionLimits` stores absolute cells, a work
remainder, and a scratch limit), `:729-735` (`consumeWork` decrements and throws at zero);
`Z/arena_manifold.cpp:2036-2037` (scratch compared with `scratch_.size()`), `:2052` (cells compared
with `slots_.size()`); `V/mesh_actor.cpp:196-204` (the same setter applied once at spawn as a
lifetime limit); doc:1461-1470, 1504-1511, 2767.

**Fix:** Add one paragraph to §7.8 that fixes the meaning. Recommended: the root account is re-armed
at every outermost entry (`invoke`, `run`, `query`, `pull`, `instantiate` initializers) when the
LIFO stack is empty. At that entry the context saves the arena's prior limits, sets fuel to the
smaller of the request and `vortex.call.max_fuel`, sets the cell ceiling to
`cellCount() + min(...)`, sets the scratch limit to `scratchBytes() + min(...)` (PR-19's reader),
and at exit restores the saved limits, so the root settings are per entry, and a context that is not
inside a call keeps whatever limits its owner gave it (a mesh actor's grant, for instance). Say that
an actor-hosted context runs under the grant's lifetime limits and the root keys apply only to a
context nobody else limited. Reword the "never runs unlimited" sentence (doc:1463) to "never runs a
call unlimited", and add a §16.1 budget case: 1,000 successful calls that each spend 10 percent of
`max_fuel` do not exhaust the context.

### 4. (§9.2, line 1843) Inline-template machinery has no consumer under the default

Full title: The core tier carries a full inline-template mechanism whose only consumer fails its own
gate and defaults to not landing.

**Problem:** The document's decision 11 says the required core tier "is what current frontends need
now", and §17 says an extension "is funded only when a named in-tree consumer exists" (doc:67-70,
2822-2824). Inline templates have one consumer, `std:vql/add` (and conditionally `compare.*`), and
the document states that this consumer "fails the gate as written" and that the default outcome is
to keep opcodes 58 and 65 (doc:72-76, 2386-2395, 2961). OAF-12 then says "the default scope of the
card is everything above except the four rows, the emission switch, and the reservation of ordinal
65: template machinery lands with a test-only template over existing opcodes" (doc:2647-2650). So
the default plan funds, in core:

- `CallConvention::InlineTemplate` and `ParamClass::Slot` (doc:1217, 1743) with their rows in the
  validity table (doc:1811);
- `expandTemplate`, `TemplateActuals`, `TemplateExpansion` in `module_builder.hpp` (doc:802-815);
- the §9.2 legality predicate, the exclusion list, and the `verify` pass over every shipped
  template;
- PR-16's change to `V/opcode_table.hpp` for that predicate (doc:2518), an existing core file; and
- the lazy cell shapes, step price, and sealed-artifact price that go with them.

None of it has a production consumer. This is the speculative extension machinery the brief asks to
exclude, placed in the core tier, with a change to the opcode table that has nothing to guard.

**Evidence:** doc:67-76, 802-815, 1217, 1743, 1811, 1843-1885, 2518, 2641-2650, 2822-2824. The only
other "template" in the tree's design material is VAgent's source-level goal template checking
(`design/vagent-module-checking-plan.md:134-153`), which is checker logic and does not use a runtime
inline-template convention.

**Fix:** Move the inline-template mechanism behind U-Q1, which already decides whether the
extraction proceeds. Concretely: (a) remove `InlineTemplate`, `Slot`, `expandTemplate`,
`TemplateActuals`, `TemplateExpansion`, the §9.2 predicate, and the validity-table row from the
default OAF-11 and OAF-12 scope and from `module_builder.hpp`; (b) add a conditional card (OAF-12b)
that carries them together with the four scalar rows, funded only when the owner accepts a template
design that meets the gate; (c) cut PR-16's `opcode_table.hpp` predicate and exclusion list from the
default entry and list them under the conditional card; (d) declare `InlineTemplate` last in
`CallConvention` so that adding it later follows the append-only ordinal rule of §6.2 without
renumbering. Keep §9.2 and §12 as the design that OAF-12b implements, labelled "reserved until U-Q1
resolves". If the owner wants the machinery kept in the default scope, say which production consumer
needs it and price it.

## MINOR

### 5. (§7.8, line 1510) `vortex.call.max_cycles` undercuts `vortex.logic_max_cycles` for queries

The call default is 100,000 VM steps. Today a Vprolog solve spends up to `vortex.logic_max_cycles`,
default 10,000,000 (`X/system_docs.hpp:281-282`, `V/vortex_host.cpp:103-107`,
`V/logic_solve.cpp:35`). An ABI `query` or `pull` that inherits the root cycle value is limited 100
times lower than the solver the host runs today. The document calls the old `call` cap of 100 "a
quiet ceiling" (doc:1530-1531) and raises it, and then adds a new one for logic. State that `query`
and `pull` inherit `vortex.logic_max_cycles` when the descriptor is a `PredicateSet`, or say why the
lower number is right.

### 6. (§7.8, line 1504) The scope-depth key and the VM's choice limit are one number counted twice

`vortex.abi.max_scope_depth` defaults to 128 and "inherits `ScopedChoiceLimits::maxDepth`". That
limit caps the whole choice stack, including ordinary choice points inside a scope
(`V/vortex_vm.hpp: 309-312`; the check is `choiceStack_.size() >= maxDepth`,
`V/vortex_vm.cpp:2028-2029`). A stream keeps every choice point its call left (doc:1104-1115, rule
2), so a Prolog generator with a few alternatives uses several of the 128 entries before any other
scope opens. Say whether the context calls `setScopedChoiceLimits` with a larger depth, or make the
ABI key a count of entries that the VM limit exceeds by a stated margin.

### 7. (§6.7, line 597) Lazy installer terms and `instantiate` disagree

§6.7 says `instantiate` "resolves the whole definition table into the registry once". §7.10 builds
an installer module's definition table "at the first `exportModuleToStore`, promotion, `verify`, or
digest", which omits `instantiate`. The host calls installer routines
(`V/vortex_host.cpp:158,164, 508-509,622`), and `bind` takes an `InstanceHandle`, so instantiating
an installer module is on the start path. Either add `instantiate` to the lazy trigger list and move
its `n_def` cells into the OAF-8 gate's terms, or say that `instantiate` of an installer module
reads each entry from `S +d.values` and builds no table. Two related corrections to the formula: the
module cell exists today (`getOrCreateModule`, `V/vortex_core.cpp:205-214`), so the new manifest
cells are 5, not 6 per module, and "at least `108 + 120`" overstates the lower bound by 18; and
`GraphEntry` output reference cells (§6.2 `+d.module.output`) are missing from the formula.

### 8. (§6.2 line 344-352, §9.1 line 1797) A dimension is counted that nothing uses

The 34 `d.module.*` names include `mode`, which the §9.1 listing took from the capture record. The
revision deleted capture modes (E24, doc:1760-1762) and the capture record "has text for its name"
only (doc:1797). PR-12 files 34 names. Either drop `mode` and count 33 in §6.2, §7.10, and PR-12, or
say what record uses it.

### 9. (§5, §7) No statement of why the module runtime is C++ and not Vortex

AGENTS.md requires new engine C++ to justify why it is not Vortex. §5 divides core from frontends
but the document never says why the registry, verifier, closure digest, and handle table are C++
(`grep` for such a sentence finds none). The answer is mostly easy (handle tables, SHA-256, and the
LIFO context are drivers and allocators), but the verifier and the closure walk are rank walks over
cells and are the kind of code `std:*` routines express. Add one paragraph to §5 that names which
parts are C++ and why, and says whether a Vortex implementation of the walk is a later option.

VERDICT: NOT CONVERGED
