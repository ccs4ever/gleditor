# Round 5 critique: Codebase Expert (vortex-module-abi.md)

Paths below are relative to the repo root. Source paths under `apps/common/xanadu/` are abbreviated
`X/` (so `X/vortex/vortex_vm.cpp` is `apps/common/xanadu/vortex/vortex_vm.cpp`), `V/` is
`X/vortex/`, and `Z/` is `X/zigzag/`. Document line numbers refer to revision 5 of
`design/vortex-module-abi.md` as it stands in the working tree. `HEAD` is `18b601d9`, and
`git status` shows only the design document and the review directory, so the round-4 `file:line`
citations still hold. Nothing was built or run. Where I say "counted", I ran `grep` on the current
tree.

Tally: 0 BLOCKING, 2 MAJOR, 5 MINOR.

## Status of previous BLOCKING/MAJOR findings

- R4.M1 (a call's results outlive the PR-20 scrub): RESOLVED. §7.14 "Call ends" and PR-20 now
  journal each key the call writes and erase every journaled entry keyed below `dense`, which
  catches a value above it, then write that key's cell empty. The write funnel the journal needs
  exists: `writeCellReferences` stores the target as an `OpHandle` value on the slot
  (`V/vortex_vm.cpp:721-800`), and `reclaim` refuses on exactly that value
  (`Z/arena_manifold.cpp:2947-2956`). Three smaller defects in the mechanism are MINOR 1 and MINOR
  2\.
- R4.M2 (no seam reaches a context's VM or arena): PARTLY. The service half is RESOLVED.
  `ContextBase::setup` and `services` give `createContext` a hook before the pool, and
  `MissingService` is decided from `services` (verified below). The compiler-cell half is not: the
  scratch-store route names an importer that publishes the module, forks every dimension, and drops
  the module cell from an unseeded store. See MAJOR 1.
- Round-4 MINOR 1 (`followEdge` type): RESOLVED. §6.9 and PR-7 give the borrowed `function_ref` over
  `(from, optional dimension, direction, to)` and say "relocated handle", as `commitShadowed` does
  (`Z/arena_manifold.hpp:394-396`; relocation lambda `Z/arena_manifold.cpp:3150-3151`).
- Round-4 MINOR 2 (pool above the installers): RESOLVED. The base region closes after the
  constructor, `setup`, `ensureModuleDimensions`, and the pool, so `pinned` is above all of them
  (§7.14; `V/worker_context.hpp:59-62`, `V/vortex_stdlib.cpp:46-50`).
- Round-4 MINOR 3 (negative `Usage` for a `pull`): RESOLVED in §7.8 ("entry values are taken after
  the resume's `backtrack`").
- Round-4 MINOR 4 (PR-19 text and dimension): RESOLVED in principle. The `"cannot allocate beyond"`
  text is kept (`Z/arena_manifold.cpp:2052-2055`; `tests/xuzz/arena_federation_test.cpp:1266`), and
  `BudgetExhausted` gains a dimension. The site count is off; see MINOR 3.
- Round-4 MINOR 5 (`V/` "never" includes `vql/`): RESOLVED. §7.9 says "no new `vql/` include in a
  `V/` file", and `V/vortex_host.cpp` and `V/mesh_evaluator.cpp` leave under OAF-7 and OAF-6.
- Rounds 1 to 3: no regression. The §6.4 anchor, the reclaim floor, `Usage` sampling, and the
  install helper layering all still read as cited.

## Claims checked against the tree

| Claim in revision 5                                                      | Result                                                                                                                                                                                                                                                                                                                                       |
| ------------------------------------------------------------------------ | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| PR-7 `followEdge` guard and the `:3243-3246` refusal                     | Holds. `:3180-3187` adds a relocated handle's target unchecked, and `:3244-3246` refuses a target outside `seen`. The predicate sits where §6.9 says. The file range `V/vortex_stdlib.cpp:3553-3690` stops before the importer's mint, link, and publish half (MAJOR 1).                                                                     |
| PR-11 leaves `WorkerContext` alone                                       | Holds. `V/worker_context.hpp:59-62` builds arena, core, VM, stdlib in that order. `bootstrap()` runs in the stdlib constructor (`V/vortex_stdlib.cpp:46-49`), and `V/vortex_host.cpp:151,156` call it again.                                                                                                                                 |
| PR-18 move (`PredicateKey`, `FrameLimitScope`, `isCyclic`)               | Lines hold (`V/logic_compile.hpp:65-76`; `V/logic_compile_core.cpp:230-251,277-308`). The move is larger than "five declarations" (MINOR 5).                                                                                                                                                                                                 |
| PR-19 sites                                                              | Test uses hold: 14 in five files. `:1391,5756` and `V/vortex_frames.cpp:474-475` hold. The `faultOf(error)` count does not (MINOR 3).                                                                                                                                                                                                        |
| PR-20 tables, `ChoicePoint` coverage, `pruneAssemblyState`               | Holds (`V/vortex_vm.hpp:455-480,1015-1034`; `V/vortex_vm.cpp:531-556`). The journal-site count and file list do not (MINOR 1).                                                                                                                                                                                                               |
| PR-21 and "freed only from the top"                                      | Holds. `reclaim` refuses a below-floor `OpHandle` value or link end (`pos`, `neg`, or `dim`) into the moving range (`Z/arena_manifold.cpp:2947-2967`), and a generation is linked from its older rank neighbour.                                                                                                                             |
| Shared `V/reclaim_roots` taken from `VQLEngine::reclaim`                 | Sequence matches `X/vql/reclaim.cpp:139-341`: capture from `max(floor, identityFloor())`, collect, `pruneAssemblyState`, assemble, rewrite roots from `moved`. `vm_` is `nullptr` by default (`X/vql/vql_engine.hpp:354`) and the engine builds a throwaway VM then (`reclaim.cpp:164-168`), which the shared function must allow (MINOR 4). |
| `rekeyAfterReclaim` rule                                                 | Sound. `Reclaimed::moved` holds only survivors whose number changed (`Z/arena_manifold.hpp:486-487`), so "neither a key nor a value of `moved`" is the unmoved survivor, and a dead key is erased.                                                                                                                                           |
| `ContextBase` fields and `setup` timing                                  | Match `WorkerContext(const Manifold *, const SpanReader *)` (`V/worker_context.hpp:54-56`). Nothing in `bootstrap()` needs a service. `services` as `ProvidedService{service, version}` matches the `{"vql.contract-executor", 1}` example.                                                                                                  |
| Pool cursors and idle (`:4292-4316`, `:658-664`, `:666-680`, `:687-700`) | Hold. `setCursorOpcode(c, nullopt)` clears the cursor's `OpHandle` value, guards, and frame backing, and `Call` leaves a `+d.stack` link from the cursor, so unlinking non-`d.cursors` links is needed.                                                                                                                                      |
| Goal drivers leave named cursors                                         | Holds (`V/vortex_stdlib.cpp:2514,2541`): `goalBoundedFirst` and `goalResults` spawn a cursor, idle it, and never unlink it.                                                                                                                                                                                                                  |
| Frame backing keys vanish at return                                      | Holds. `ReturnFrame` erases each backing key from the three `ChoicePoint` tables (`V/vortex_frames.cpp:941-950`), so a normal frame return leaves no backing key.                                                                                                                                                                            |

## BLOCKING

None.

## MAJOR

### 1. (§6.9, §7.1, PR-7, U-Q17) The one importer publishes, forks dimensions, drops the module

Full title: `ModuleBuilder::finish` and `verifyAndLink` both go through `importModuleFromStore`,
which links the module onto `d.stdlib` at import, imports every dimension as a fresh cell instead of
re-finding it by name, and drops the module cell when the scratch store has no genesis. PR-7 names a
file range that stops before the part that does this, and no register entry changes it.

**Problem:** §6.9 says `finish` promotes into a scratch `xanadu::Store` and imports the result with
`VortexStdLib::importModuleFromStore`, "the only store-to-arena importer in the tree", which PR-7
"migrates". The importer was written for library files and the document does not say what that
migration changes. Read as it stands, it breaks the ABI in three ways.

First, it publishes. After it mints the cells, it finds each module cell and appends it to the tail
of the context's `d.stdlib` rank (`V/vortex_stdlib.cpp:3767-3790`, the
`link(tail, dims().stdlib, POS, dstRef)` at `:3785`). §6.7 requires the opposite: `verifyAndLink`
and `finish` yield a `Linked`, unpublished module with "no symbol visible", and the one `d.stdlib`
link "is the publication and the last write". With the importer's link in place the module is
reachable before `publish` runs, and §7.14's order breaks: `publish` "collects first", and that
collection now finds an older cell (the previous `d.stdlib` tail) linking into the cells above
`pinned`, so it refuses with `LinkedFromOlderCell` (`Z/arena_manifold.cpp:2956-2967`), pins
everything, and pushes a region over garbage. Every `finish` followed by `publish` would take that
path.

Second, it forks every dimension. The importer mints each store cell with
`core_.arena().makeCell(text)` (`:3694`), and a dimension is just a cell, so the carried
`d.symbols`, `d.values`, `d.step`, `d.grab`, and `d.module.*` cells arrive as new cells with the
right text and a new number. Links are then written on those copies (`:3716-3739`,
`mapped(link.dim)`). `makeCell` registers nothing (`Z/arena_manifold.cpp:2124-2130`), and
`ArenaManifold::dimensionNamed` and `VortexCore::dims()` still answer with the context's own
dimension cells. So the imported module hangs its symbols, definition table, op enumeration, and
`d.module.id` on dimensions that no by-name lookup finds. `symbolsInModule` reads
`core_.dims().symbols` (`V/vortex_stdlib.cpp:596`) and would see an empty rank. The importer's tests
never look: `ALibraryModuleIsRecognised...` checks `modules()` only
(`tests/xuzz/cell_text_h5_test.cpp:164-166`), the round trip checks `has_value()`
(`tests/xuzz/vortex_stdlib_test.cpp:728`), and the host test checks reference numbers
(`tests/xuzz/vortex_host_test.cpp:469-475`). The store side already solved this for promotion:
`promote` re-finds a carried dimension by name on the destination's `d.dims` rank "instead of
minting a second one that a by-name lookup could not tell from the first"
(`Z/arena_manifold.cpp:3344-3380`). Each import would also add about 30 dimension cells that §7.10's
per-context cost formula does not count.

Third, the scratch store must be seeded. A `Store` with no slice birth files its first minted cell
as `home` and its second as `d.dims` (`X/store.cpp:299-305`). `promote` into an empty store mints
the module cell `M` first, so `M` becomes the store's home, and the importer skips home
(`V/vortex_stdlib.cpp:3618-3621,3668`). The module is not imported. The tree already knows this: "a
store with none would file the first promoted cell as its home"
(`tests/xuzz/cell_text_h5_test.cpp:152-153`), and the other importer tests call `sliceGenesis` or
mint a home before they promote. `exportModuleToStore` into a bare `Store`
(`tests/xuzz/vortex_stdlib_test.cpp:720-728`) has the same defect, hidden because the test checks
`has_value()` alone.

**U-Q17, answered.** A scratch store needs no `UserPermascroll` from the caller and no path.
`Store()` makes its own (`X/store.cpp:143-145`), and a `UserPermascroll` with an empty `storageDir`
is memory only: it opens no segment and writes no file (`X/user_permascroll.cpp:342-347`; the file
work is guarded by `!storageDir.empty()` at `:369,401`). `promote` appends interned scratch text to
that scroll (`Z/arena_manifold.cpp:3519,3540,3559`), and the importer reads it back with
`srcManifold.textOf(srcRef, srcStore)`. The document's evidence is the wrong test:
`tests/xuzz/vortex_closure_export_test.cpp:162` writes to a store built over a disk-backed scroll
(`:72-73`, `:160`). Cite `tests/xuzz/vortex_stdlib_test.cpp:720-728,755` instead. One limit: a cell
whose content is a span of a foreign scroll (a cell minted from document text, not interned) keeps
that span in the scratch store (`Z/arena_manifold.cpp:3561`), and the scratch scroll cannot read it.
The compilers surveyed in §6.4 intern, so this bites only a builder that hands `finish` a cell over
a base span; §6.9 should refuse it by name.

**Evidence:** `V/vortex_stdlib.cpp:3601-3791` (importer; mint loop `:3690-3705`, link writes
`:3716-3739`, module link `:3767-3790`); `Z/arena_manifold.cpp:2124-2130,3344-3380`;
`X/store.cpp:143-145,299-305`; `X/user_permascroll.cpp:342-347,369,401`;
`tests/xuzz/cell_text_h5_test.cpp:152-166`; `design/vortex-module-abi.md:688-745` (§6.9), `:578-595`
(§6.7), `:2872` (PR-7 row).

**Fix:** Say what the importer becomes, and put it in PR-7's file list with the right range
(`V/vortex_stdlib.cpp:3553-3791`). Replacement wording for the end of §6.9 "The import half":

> The importer is changed in PR-7 in three ways. It re-finds every carried dimension by text through
> `VortexCore::mintDimension` (`V/vortex_core.cpp:131-143`, which returns the existing cell) and
> maps the store's dimension cell to that cell, so an imported module's links lie on the context's
> own dimensions and no dimension is minted twice. It does not link the module onto `d.stdlib`; it
> returns the module cell, and `publish` writes the one publishing link (§6.7).
> `VortexHost::importLibrary` (`V/vortex_host.cpp:579`) and the four test callers write that link
> themselves. `ModuleBuilder::finish` seeds its scratch store with `sliceGenesis({})` before the
> promote, so the module cell is not the store's home. Neither store nor scroll needs a path.

Add one §16.1 "Serialization" case: build a module, `finish`, then check that `resolve` finds its
symbols by path, that `dimensionNamed("d.symbols")` is the cell the module's symbol rank uses, that
`d.stdlib` is unchanged until `publish`, and that the first `publish` after `finish` does not
decline. Change U-Q17's default text to say the scratch store is in memory and seeded.

### 2. (§6.4 `W`, §7.14, §11.3, OAF-16) VAgent writes state into cells the walk reaches

Full title: VAgent keeps variable state in `var.slot` holder cells that carry compile-time initial
values, that the executor rewrites outside any ABI call, and that the module closure reaches through
operand slots, so neither the digest rule for `W` nor the per-call emptying covers them.

**Problem:** §6.4 builds `W` from what the VM writes and says the roughly 260 `emitOutput` sites
"were not individually read". I read the VAgent emitter and executor, and they put state in the
closure. A declared `var x := 5` mints a record and a holder cell hung off the agent cell, and
writes the initializer into the holder at compile time (`X/vagent/decls.cpp:1925-1957`:
`core.writeValue(holder, 0, std::nullopt, CellValue{...})`). The holder is marked `d.var-slot`
(`:1940`), and the comment at `X/vagent/executor.cpp:588-593` explains why: the operand slot and the
fragment bindings already name that cell, so later `x := verb` stores must "write through it" and
not repoint the record. The executor then does exactly that on every step
(`executor.cpp:596-600,621-625`: `core.writeValue(*holder, ...)`), and `static` initializers restate
the placeholder in place (`X/vagent/compiler.cpp:2264`). Operand slots reach the holder by `ref`, so
it is in `S`.

Three consequences follow from rules the document already states.

- A holder that is not an op's output target is hashed with its value. The executor rewrites that
  value outside any ABI call, so the `ModuleId` of a running agent's module changes with its state.
  §7.14 says only "a program that mutates its own module's cell fails `verify` at its next export".
  For VAgent that is every agent with a `var`.
- A holder that is an op's output target is in `W`, and `verify` refuses it at publication because
  it holds the initializer (`Malformed`). §6.4 offers "a frontend that needs a seed emits a `Const`
  instruction" and does not say that VAgent is such a frontend.
- If the same holder is both, the context's emptying at call end (§7.14 item 1) blanks the agent's
  variable between calls. State that must survive a call cannot live in a cell that the ABI empties.

This is the case P4 (the unread emitters) predicted, and §11.3 and OAF-16 do not mention it. They
say initialization is "the initializer's ordinary graph" and that instance state is "arena regime
only" (§6.7), but VAgent's variable state is today in image cells, not instance cells.

**Evidence:** `X/vagent/decls.cpp:1925-1957`; `X/vagent/executor.cpp:588-625`;
`X/vagent/compiler.cpp:2264`; `design/vortex-module-abi.md:478-497` (§6.4 `W`), `:1988-2000`
(§7.14), `:2464-2495` (§11.3), `:3052-3059` (OAF-16).

**Fix:** State the rule in §11.3 and OAF-16, and test it. Replacement wording for §11.3
"Initialization and authority":

> A declared `var` is state of an instance and not a cell of the module. The module holds the slot
> as an empty cell, and the initializer's graph (`genesis` or `$create`) writes the initial value
> into the instance's own holder, as a `Const` and a copy into a cell the instance minted. The
> executor's `storeVar` and `storeVarRef` write only instance cells. A `var.slot` holder that holds
> a value at publication is refused by §6.4's `verify` rule, which is how a lowering that still
> seeds one is found.

Add to OAF-16's list: move the `decls.cpp:1925-1957` seeding and the `compiler.cpp:2264` restatement
into the initializer. Add a §16.1 "Serialization" case: an agent module with `var n := 1` exports,
runs three steps that change `n`, and re-exports to the same `ModuleId`; `verify` over the existing
VAgent export suites lists every other seeded holder. If the owner prefers VAgent keep state in its
image, then §6.4 must define `ModuleId` over a VAgent image as excluding `d.var-slot` holders, and
that is a new register entry (the walk would need a predicate for marked cells).

## MINOR

1. **The journal has about 28 write sites in six files, and the blanking rule is too broad (PR-20,
   §7.14 "Call ends" item 1).** Counting element writes (`[]=`, `emplace`, `insert_or_assign`,
   `.at()=`, `found->second =`) into the six tables gives: `opcodeMap_` 2
   (`V/vortex_vm.cpp:508,561`), `memoizedOps_` 1 (`:717`), `cursorPC_` 5 (`vortex_vm.cpp:624,627`,
   `vortex_frames.cpp:955`, `vortex_bindings.cpp:272,288`), `cellReferences_` 8
   (`vortex_vm.cpp:743,760,782,1532,1972,5454,5613`, `vortex_resume.cpp:99`), `streams_` 8
   (`vortex_streams.cpp:160,175,255,284,355,773,877`, `vortex_apply_shape.cpp:255`), and
   `iterators_` 4 (`vortex_streams.cpp:195,390,425,442`). That is six files, and PR-20 lists five:
   `V/vortex_bindings.cpp` is missing. Whole-map replacements by `swap` and move
   (`vortex_bindings.cpp:246-288,760-762`, `vortex_closures.cpp:1270,1397`,
   `vortex_frames.cpp:582-583`, `vortex_streams.cpp:638-639`, `vortex_vm.cpp:480-482,2166-2168`) put
   back earlier content and need no note, but the entry should say so. Separately, "erases each
   journaled entry whose key is below `dense` ... and writes that key's cell empty" read literally
   blanks the pool cursor cell (its `cursorPC_` key is journaled at every call entry) and any
   below-`dense` `opcodeMap_` key a call registered. Say the emptying applies to keys of
   `cellReferences_`, `streams_`, and `iterators_` only, and that the other three tables are handled
   by `forgetCallState` and `rekeyAfterReclaim`.
1. **The "above `dense`" keys of the three `ChoicePoint` tables are not mentioned after a `Commit`
   end (§7.14).** `releaseResults` erases keys below `dense`, and `rekeyAfterReclaim` renames three
   tables. A `Commit` end leaves keys at or above `dense` in `cellReferences_`, `streams_`, and
   `iterators_` that nothing repairs. A normal frame return erases its backing keys
   (`V/vortex_frames.cpp:941-950`), so the set is probably empty, but `pruneAssemblyState` walks 12
   cell-keyed tables (`V/vortex_vm.cpp:531-556`, adding `groupIterators_`, `groupOwners_`,
   `streamSlots_`, `iteratorSlots_`, `groupIteratorSlots_`, `activationFrames_`). Add a §16.1
   assertion that after a `Commit` end no key of any cell-keyed table lies at or above `dense`
   except the three named, and name the three tables' keys that the pool idle already erases.
1. **PR-19's site count is 17, and two more files read `faultOf` (PR-19, §7.7).**
   `grep -n 'faultOf(error)' V/vortex_vm.cpp` gives 17 lines: 14 in `.fault =` initializers (`:4633`
   to `:5637`) and three in `Refusal{...}` returns (`:1622,1739,1829`). `V/vortex_contracts.cpp:191`
   and `V/vortex_resume.cpp:104` (through `resumeFailure`) build a fault the same way and are not in
   PR-19. `ExecutionResult::causedBy` (`V/vortex_core.hpp:333-336`) is the one central copy point,
   so the simplest edit replaces each `.fault = faultOf(error)` with `.causedBy(error)` and lets
   `causedBy` copy the dimension. Say so, and correct "16" and the file list.
1. **The shared `V/reclaim_roots` needs a nullable VM, and VQL gains a behavior (§7.14
   "Collection").** `VQLEngine::vm_` is null unless `attachVm` is called
   (`X/vql/vql_engine.hpp:230,354`), and `reclaim` then uses a temporary VM for capture
   (`X/vql/reclaim.cpp:164-168`). A temporary VM has no tables to rekey. Declare the shared function
   with `VortexVM &capture` and an optional `VortexVM *tables`, and list `X/vql/reclaim.cpp` as a
   changed file with one VQL test that a collection after a held-closure assembly leaves the
   engine's VM tables keyed to live cells, since VQL starts running `rekeyAfterReclaim` when it
   calls the shared function.
1. **PR-18 moves more than five declarations.** `FrameLimitScope` reads three file-local constants
   (`kLogicMaxFrameDepth`, `kLogicMaxLocalsPerFrame`, `kLogicMaxDescriptorRecords`,
   `V/logic_compile_core.cpp:44-56`), and `isCyclic` is paired with `kCyclicText` (`:310`). Count
   them in the entry and say where the constants live. The constants are the "three values" §7.8
   says Vprolog and the ABI must share, so they should move with the class.

VERDICT: NOT CONVERGED
