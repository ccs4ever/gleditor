# Round 6 critique: Technical Writer (vortex-module-abi.md)

Paths below are relative to the repo root. Line numbers refer to `design/vortex-module-abi.md`
revision 6 (3,452 lines, working tree). Tally: 0 BLOCKING, 2 MAJOR, 5 MINOR.

This is a focused round, so only BLOCKING and MAJOR findings are reported, plus at most five MINOR
bullets.

Markdown hygiene is clean: `mdformat --wrap 100 --check design/vortex-module-abi.md` and
`mdl -i design/vortex-module-abi.md` both exit 0. A scripted pass over every table finds no row
whose cell count differs from its header, so the round-5 truncation is gone.

The lane items the orchestrator named, checked:

- **No remnants of `W`, the journal, or `releaseResults`.** A search for `\bW\b`, `journal`,
  `releaseResults`, `forgetCallState`, `journalOpen`, `journalNote`, `journalReset`, `dense`,
  `written set`, `empty-after`, and `emptied` finds the old design only where it belongs: §18 item
  43 (rejected alternative, labelled revision 5), the §14 preamble and the PR-20 row (each says the
  journal is deleted), §7.14 line 2084 ("no journal and no hook ... is needed"), and the §20 history
  lines. The `dense` hit at line 146 is §2.3's "dense indices" and is unrelated. The three round-5
  statements that disagreed about whether `W` is empty (§4 item 8, §6.4, §7.14) are gone: §4 item 8
  now says "Published code is never written".
- **New terms agree.** "Shared code" and "image code" are defined once (§6.4 table) and used the
  same way in §1 item 8, §4 item 8, §6.7, §6.9, §7.6, §7.10, §7.14, §11.3, PR-17, OAF-16, §16.1, and
  §16.2. "Instance image" is defined in §6.7 and used in §6.4, §6.9, §7.6, §7.10, §7.14, §11.3,
  PR-7, PR-17, and OAF-11 with one meaning. `RetentionInfo` has one declaration (§7.2, lines
  1001-1005), and its six fields match the prose of §7.14 "Observing it" and the §16.1 Retention
  row. `CollectionDecline` matches `ReclaimRefusal::LinkedFromOlderCell` and `Unmovable` as named in
  §7.14. Residual spelling drift is in MINOR 3.
- **PR-20 row is complete.** All six cells (card, files, why, price, fallback) are full sentences.
  The files cell names the three new operations and `pruneAssemblyState` rewritten over the visitor.
  The price covers all four operations, and the fallback says what the owner gets (no collection, a
  recycled context) and agrees with §7.14. §14.1 and OAF-11 carry PR-20. Every contract that round 5
  found missing (`from`, `dense`, the journal calls) is deleted, not defined.
- **Counts agree.** The 33 `d.module.*` names (24 plus 9), the fourteen settings with five root
  budget keys, the fourteen cell-keyed containers (the resume pair counted once; a `ChoicePoint`
  restores ten of them, which matches the "all but" list in §7.14 and `V/vortex_vm.hpp:455-480`),
  the 19 `faultOf` sites (17 plus two), the six `maxCyclesMessage` stops (a `grep` finds
  `vortex_vm.cpp:1391,5756`, `vortex_apply_lens.cpp:26`, `vortex_apply_shape.cpp:138`,
  `vortex_shape_project.cpp:48`, `vortex_streams.cpp:247`, and the definition at
  `vortex_vm.hpp:53`), and the §14.1 map against the Cards column all hold. The reference to
  "rejected alternative 18" at line 2874 resolves to the right item.

## Status of previous BLOCKING/MAJOR findings

Round 5 had no BLOCKING finding and two MAJOR findings (R5.1, R5.2). The five MINOR findings are
R5.m1 to R5.m5.

- R5.1 (the PR-20 row is truncated: no collection price, no fallback): RESOLVED. The row has six
  complete cells, as listed above, and a table-wide check finds no short row.
- R5.2 (`from` and `dense` are used and never defined; the `journal*` calls have no contract):
  RESOLVED by deletion. The journal, `releaseResults`, `forgetCallState`, and every parameter they
  took no longer occur outside the rejected alternatives and the history (search above). The
  replacement contracts (`forEachCellKeyedTable`, `forgetCells`, `rekeyAfterReclaim`) are stated in
  §7.14 and the PR-20 row, and §7.14 says when each runs.
- R5.m1 (`CallScope` destructor comment, and "close mode" in the `Refused` row): RESOLVED. The
  comment at lines 1011-1012 says the destructor calls `end(Commit)` and `end(Rollback)` when
  `Commit` is refused with `CommitAboveStream`, which matches §7.5 rule 3. The §7.7 `Refused` row
  says "scope-end mode".
- R5.m2 (three statements disagree on whether `W` is always empty): RESOLVED by deletion. §4 item 8,
  §6.4, and §7.14 now say one thing: published code is never written.
- R5.m3 (call-end trigger wording, `Failed` and `Cancelled` placement): RESOLVED. §7.14 "Call ends"
  names the ends by what they keep: `Returned` and `close(Commit)` keep their writes, and
  `Rollback`, `Failed`, `Cancelled`, and `Abandon` truncate.
- R5.m4 (`LinkedFromOlderCell` and `Unmovable` unnamed; a refusal region blocks a later
  replacement): PARTLY. §7.14 "What the code does" names both reasons. The consequence for
  replacement is not stated, and §11.1 and the §16.1 flat test do not carry the condition (MINOR 4).
- R5.m5 (dependent-case list, `VmSetup`, PR-19 count, "independent-exhaustion row"): PARTLY.
  `VmSetup` is declared once in §7.1 and §7.9 and PR-4 use it. The PR-19 fallback now says
  "'Budgets' row". The dependent-case list is one list in §7.14 (including `ModuleHandle`) and §6.7
  and §11.1 point to it, but §16.1 "Lifecycle" still lists three handle kinds (MINOR 4). PR-19's
  "six typed sites" is now stale after the cycle stops grew to six (MINOR 1).

## BLOCKING

None.

## MAJOR

### 1. (§6.4, line 507) Export-time `IdentityMismatch` is claimed, not specified

Full title: §6.4 and §18 item 45 name the export-time recomputation of the `ModuleId` as the only
guard for a write that `verify` cannot prove statically, and no section says where it runs, what it
compares, or what fault it returns. The fault table defines `IdentityMismatch` for a different case.

**Problem:** The revision 6 boundary has two layers. The static `WritesPublishedCode` rule catches a
frame op whose subject is provably not a local. For a local that holds a run-time reference to a
cell of `S`, §6.4 says: "export recomputes the id, so that write fails as `IdentityMismatch` before
it ships". §18 item 45 repeats it ("the static rule and the export-time recomputation already refuse
by name"), and §6.4's last sentence of the paragraph hands the first measurement to OAF-14. That
check is the whole remaining defense for "Published code is never written" (§1 item 8, §4 item 8),
and it is specified nowhere:

- §6.9 (promotion steps) runs the closure walk and says "The walk also yields the `ModuleId`", then
  uses it only to find a duplicate in the destination. It does not compare the recomputed id with
  the module's own `M +d.module.id` row. Nothing says the exporter or `module.bencode` writer does
  that comparison, and §6.8 says the packager derives `module.bencode` from the cells as they are,
  so a mutated `S` would be packaged under its new digest and no step would notice.
- The §7.7 fault table gives `IdentityMismatch` one meaning: "A locator's bytes hash to a different
  `ModuleId`" (and §6.1 line 328 repeats it). An export-time mismatch is not a locator case, so a
  reader of the table cannot tell that the fault is also raised here, nor what `blame` it carries.
- The `Context` surface (§7.2) has no export or package call. The check therefore belongs to the
  converted `exportProgram` and `exportModuleToStore` of OAF-14, whose card text (§15) lists the
  first-step `verify` sweep but not this comparison.
- §16.1 has no test for it. The "Serialization" row tests that image calls leave the id unchanged
  and that the three static `WritesPublishedCode` forms refuse, and it never writes a computed
  subject into `S` and exports.

An implementer following §6.9 builds an exporter that never raises the fault that §6.4 promises, and
the one case the static rule cannot see ships silently under a new id.

**Evidence:** Line 507: "so that write fails as `IdentityMismatch` before it ships". Line 1601: the
`IdentityMismatch` row, "A locator's bytes hash to a different `ModuleId`". Line 328: the same
single meaning. Lines 3137-3150 (OAF-14) and line 3217 (§16.1 "Serialization") do not mention a
recomputed-versus-recorded comparison. A search for `IdentityMismatch` finds only lines 328, 507,
and 1601.

**Fix:** Add one sentence to §6.9 step 2: "The loader compares the id the walk yields with
`M +d.module.id` of the source module before it writes anything; a difference is
`FaultKind::IdentityMismatch` with `blame` naming the module, and nothing is written." Widen the
§7.7 row to "A locator's bytes, or the digest recomputed at export, differ from the recorded
`ModuleId`". Add the comparison to the OAF-14 edge behavior. Add one case to the §16.1
"Serialization" row: "a frame whose local holds a run-time reference to a cell of `S` and writes it
makes the export fail `IdentityMismatch` and write nothing". If the owner wants the guard to protect
the live generation too, §18 item 45 already records that a run-time write guard was refused, so say
in §6.4 that the live arena copy stays corrupt until the export notices.

### 2. (§14.1, line 3017) OAF-11 needs PR-7's promotion bound, which OAF-14 carries

Full title: OAF-11 builds `ModuleBuilder::finish` and the instance image, both of which promote a
bounded `S_copy`, but the bound (`PromotionBudget::followEdge`, the vouch list, the closure-walk
use) is carried by OAF-14, which depends on OAF-11. The card order cannot be followed.

**Problem:** Revision 6 moved the importer half of PR-7 into OAF-11 because "`finish` and the
instance image need" it (§14.1 lines 3017-3019). The same two operations also need the export half.
§6.7 says `instantiate` "promotes the module's `S_copy` into a scratch store and imports it". §7.1
says `finish` "builds the cells in `context`'s own arena by promote into a scratch store and the
importer of §6.9". §6.9 opens with the reason the bound is needed: a module cell hangs on the
`d.stdlib` rank, so an unbounded walk "reaches every other module and `home`, and it either copies
them all or fails with `BudgetExceeded`". A published module's instance image is exactly that case.
Yet §14.1 says "OAF-14 carries the rest of PR-7", the PR-7 row lists both OAF-11 and OAF-14, the
OAF-14 scope lists "declared-root promotion with the closure walk, the vouch list it collects, and
`PromotionBudget::followEdge` (PR-7)", and the OAF-11 scope has none of them. The §15 order has
OAF-11 at position 4 and OAF-14 at position 11, with OAF-14 depending on OAF-11. The consequences:

- An `instantiate` of a module with an image-class export, which OAF-11 implements and tests (§16.1
  "Scopes and streams" `ActivationOpen`, "Retention" image calls), cannot run in OAF-11, because no
  bounded promote exists until OAF-14.
- U-Q17 (closed in revision 6) says "OAF-11's benchmark prices one promote and one import per
  `finish` and per instance image", which presupposes the bounded promote in OAF-11.
- The §15 OAF-11 row lists "the importer half of PR-7", so the owner approving OAF-11 sees only half
  of what it needs.

**Evidence:** Lines 3017-3019 and 3020: "OAF-11 carries ... the importer half of PR-7, which
`finish` and the instance image need ... OAF-14 carries the rest of PR-7". Line 2981 (PR-7 row):
`followEdge` is the first file entry, Cards "OAF-11, OAF-14". Lines 3137-3140 (OAF-14 scope): "the
closure walk, the vouch list it collects, and `PromotionBudget::followEdge`". Lines 3070-3086
(OAF-11 scope): "the bounded closure digest" and "the importer half of PR-7" and no promotion bound.
Lines 3025-3045 (§15): OAF-11 order 4, OAF-14 order 11, "Depends on OAF-11, OAF-6, OAF-8".

**Fix:** Move the promote-side parts of PR-7 that `finish` and the image use into OAF-11: the
`followEdge` predicate and its two call sites, and the vouch list that the closure walk collects.
Leave in OAF-14 what only packaging needs: converting `exportProgram`, `exportModuleToStore`, and
VAgent lineage seeding to the new primitive, the host vouch rule (`V/vortex_host.cpp:698-715`), the
promotion-bound setting replacing the 100000 and 200000 literals, locators, origin, and mesh
admission. Then change, in one pass: the PR-7 Cards cell wording stays "OAF-11, OAF-14" but §14.1
reads "OAF-11 carries the bounded promote and the importer half of PR-7, which `finish` and the
instance image need; OAF-14 carries the conversion of the three roads", the OAF-11 scope names
`followEdge` and the vouch list, and the OAF-14 scope drops them. The alternative, keeping `finish`
and image-class `instantiate` out of OAF-11 and into OAF-14, would move the instance image, the
Retention rows, and U-Q17's benchmark with it, and is the larger edit.

## MINOR

1. (§14 PR-19 line 2993) The Price cell says "six typed sites, and three closure-cap sites". The
   files cell now lists three arena sites, six cycle stops (`:1391,5756` and the four other
   `maxCyclesMessage` files), and the depth stop, which is ten, plus the three closure-cap sites.
   Round 5 wrote "six" when the cycle stops were two; revision 6 raised them to six in §7.7 and the
   files cell but left the price at six. Write "ten typed sites and three closure-cap sites".
1. (§16.1 "Retention" line 3211) The first scenario reads "On a context that has published nothing,
   10,000 `invoke` calls each of an image `WingRoutine` that writes a `Reference` output". An image
   `WingRoutine` exists only in a published module that has been instantiated, and the installer
   modules run in place, so the premise cannot hold. The same row's next case ("the published
   template still recomputes its `ModuleId`") already assumes a publication. Write "On a context
   that has published one module and instantiated it".
1. (§6.4 table lines 490-493, §6.7, §7.10, §16.1) The class table's column is "Symbol kinds" but its
   first cell for shared code is `FrameRoutine`, which is a `CallConvention` (§7.6) and not a
   `SymbolKind` (§6.6). The common VQL export, a `Generator` over `FrameRoutine` (§11.1), and
   `Routine` over `FrameRoutine` are therefore classified only by inference from the sentence above
   the table ("The symbol kind and convention (§9.1) therefore decide"). Rename the column "Symbol
   kinds and conventions" and write "a `Routine` or `Generator` over `FrameRoutine`" and "over
   `WingRoutine`". The document also spells the class three ways ("image code", "image-class export"
   in §6.7 and §7.10, "image entry" in §16.1); use "image code" and "export of image code".
1. (§16.1 "Lifecycle" line 3218, §11.1 line 2521, §7.14) The flat-replacement test lists "no
   instance, symbol, or callable" and omits `ModuleHandle`, which §7.14 names in the dependent-case
   list. Neither §11.1 ("stays flat") nor that test says that after a declined collection without
   PR-21 (a refusal region that is never popped) a later replacement can no longer free its old
   generation, because the old region is no longer the top region. §7.14 "What cannot be collected"
   covers instance state but not this. Add `ModuleHandle` to the test and one clause in §11.1:
   "until a collection declines without PR-21".
1. (§7.14 line 2068, §7.7 line 1597) Two small leftovers. "so no module slot links upward and
   nothing is emptied" refers to the deleted empty-after-call rule and says nothing a new reader can
   use; write "a call writes no cell of the module (§6.4), so there is nothing to empty". The
   `Malformed` row of the §7.7 fault table lists descriptor, ordinal, package, digest, and payload,
   and not the `WritesPublishedCode` case that the shorthand paragraph below it adds; add "a frame
   that writes outside its locals".

VERDICT: NOT CONVERGED
