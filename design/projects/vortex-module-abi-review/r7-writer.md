# Round 7 critique: Technical Writer (vortex-module-abi.md)

Paths below are relative to the repo root. Line numbers refer to `design/vortex-module-abi.md`
revision 7 (3,659 lines, working tree). Tally: 0 BLOCKING, 2 MAJOR, 5 MINOR.

This is a focused round, so only BLOCKING and MAJOR findings are reported, plus at most five MINOR
bullets.

Markdown hygiene is clean: `mdformat --wrap 100 --check design/vortex-module-abi.md` and
`mdl -i design/vortex-module-abi.md` both exit 0. A scripted pass finds no `§` reference that has no
heading (every `§N` and `§N.M` resolves), and the register, card, and open-question numbers in use
are exactly `PR-1` to `PR-22`, `OAF-1` to `OAF-18` (with `OAF-12b`), and `U-Q1` to `U-Q19`.

What the lane check confirmed after the large revision-7 changes:

- **Counts agree.** The 33 `d.module.*` names (24 in the §6.2 table, nine of §9.1) match PR-12 and
  §7.10. The fourteen settings with five root budget keys match PR-15 and OAF-11. The 19 `faultOf`
  sites (17 plus two), the ten typed sites (three arena, six cycle stops, one depth), and the 596
  failure sites (254 + 166 + 79 + 66 + 27 + 4) add up. The eighteen tables split into nine
  persistent and nine transient, and the fourteen a `ChoicePoint` restores plus the four it does not
  make eighteen (§7.14 and PR-20 agree with `V/vortex_vm.cpp:2162-2180,2262-2282`). The six importer
  callers of PR-7 are `VortexHost::importLibrary` plus the five test call sites, which a `grep` of
  `importModuleFromStore` confirms. The §12.3 step and cell tables recompute (7.5, 10, 11.5 times;
  52 cells; 9 and 18 additions).
- **Cross-references hold.** "Rejected alternative 18" at line 3053 is the "VQL policy under a
  neutral name" item. §7.5 rules 3, 4, and 5 are the rules that §7.7, §7.6, and rule 1 cite. §14.1
  agrees with the Cards column of §14 for every entry except the lineage case in MAJOR 1.
- **Superseded revision-5 and revision-6 text is gone.** `W`, the journal, `releaseResults`,
  `CancelReason`, "never exported", "no VAgent code change", and the `d.cache` claim occur only in
  rejected alternatives, the history, and the PR-20 price ("no journal and no hook").

## Status of previous BLOCKING/MAJOR findings

Round 6 had no BLOCKING finding and two MAJOR findings (R6.1, R6.2). The five MINOR findings are
R6.m1 to R6.m5.

- R6.1 (export-time `IdentityMismatch` is claimed, not specified): RESOLVED. §6.9 step 2 compares
  the walk's id with `M +d.module.id` before any write and names the module. The §7.7 row now reads
  "A locator's bytes, or the cells of a generation at export or `instantiate`, hash to a different
  `ModuleId`". OAF-14 lists the compare in its scope and edge behavior. The §16.1 "Serialization"
  row has the case. The scope of the `instantiate` half is a new problem (MAJOR 2).
- R6.2 (OAF-11 needs PR-7's promotion bound, which OAF-14 carried): RESOLVED. §14.1, the OAF-11 row,
  and the OAF-11 scope now carry `followEdge`, the vouch list, and `importCells`. OAF-14 keeps the
  three conversions, the host vouch rule, and the promotion-bound setting. The PR-7 Cards cell still
  reads "OAF-11, OAF-14", which is now accurate. The lineage conversion that OAF-14 keeps is a new
  problem (MAJOR 1).
- R6.m1 (PR-19 says "six typed sites"): RESOLVED. The price says "ten typed sites (three arena, six
  cycle, one depth), and the two closure-cap stops", which matches the files cell and §7.7.
- R6.m2 (the §16.1 Retention scenario says "published nothing"): RESOLVED. It now reads "On a
  context that has published one module and instantiated it".
- R6.m3 (class table column, and three spellings of the class): PARTLY. The §6.4 table column is
  "Kind or convention" and its rows name `Routine` or `Generator` over `FrameRoutine` and over
  `WingRoutine`. "Image entry" is gone. "Image code" and "image-class export" (and "image-class
  module") are still both in use; see MINOR 2.
- R6.m4 (the flat-replacement test omits `ModuleHandle`): RESOLVED. The §16.1 "Lifecycle" row holds
  "no instance, symbol, callable, or `ModuleHandle`". The declined-region clause is moot because
  PR-21 is required.
- R6.m5 (leftover "nothing is emptied"; `Malformed` row omits the write): RESOLVED. §7.14 "Call
  ends" step 2 says "A call writes no cell of the module (§6.4), so there is nothing to empty", and
  the `Malformed` row ends "or a call wrote published code".

## BLOCKING

None.

## MAJOR

### 1. (§6.9 line 783, §14 PR-7 and PR-17, §15 OAF-14 and OAF-16) Lineage seeding has two owners

Full title: PR-7 converts VAgent lineage seeding onto the closure-walk primitive in OAF-14, PR-17
rewrites the same `lineage.cpp` call in OAF-16, and the primitive refuses a VAgent walk until OAF-16
has run.

**Problem:** Revision 7 states that "`exportProgram`, `exportModuleToStore`, and VAgent lineage
seeding become callers of this one primitive" (line 881; §13.1 line 3073; §6.9 line 783: "All three
move to the list the walk collects (PR-7)"). The map then places that conversion in OAF-14, and
places the change that makes it possible in OAF-16, which depends on OAF-14:

- PR-7 lists `X/vagent/lineage.cpp:123,236` with Cards "OAF-11, OAF-14". §14.1 says "OAF-14 carries
  ... converting `exportProgram`, `exportModuleToStore`, and lineage seeding to that primitive", and
  the OAF-14 scope and edge-behavior paragraph (lines 3327-3328) repeat it.
- PR-17 lists `X/vagent/lineage.cpp:225-250` ("the lineage root is the image's agent") with Cards
  "OAF-16". Line 236 of PR-7 lies inside that range, so one `promote` call is edited by two entries,
  in two cards, in the order that is wrong for the call (the root changes after the vouch list has
  been converted).
- §6.4 (line 470) and §11.3 say that a VAgent module's walk reaches `home` through the directory
  that lowering links, so "its export is `Unresolved`", until OAF-16 "moves the directory out of
  lowering". Until then the converted lineage seeding of OAF-14 meets a primitive that refuses its
  own input, and the VAgent lineage suites that OAF-14 must keep green cannot pass.
- The primitive's walk is defined from a module cell `M` and its export symbols (§6.4 "The walk").
  The two lineage promotes have other roots. `seedProgramImage` promotes `programRoot` with `d.dims`
  as an extra root, and `regenesisCycle` promotes `agentRoot` with `commitShadowed` and a `durable`
  list (`X/vagent/lineage.cpp:98-125,215-240`). Neither root is a module, and no text says what
  walk, vouch list, or `followEdge` predicate applies to either one.

An implementer of OAF-14 cannot do what the card says, and an implementer of OAF-16 edits a call
that OAF-14 has already rewritten under a rule the document never states for a non-module root.

**Evidence:** Lines 783, 881, 3073 (conversion of lineage seeding), 3159 (PR-7 row, files and
Cards), 3169 (PR-17 row), 3196-3200 (§14.1), 3225 (OAF-16 depends on OAF-14), 3327-3328 (OAF-14).
Line 470 and §11.3 (the `home` refusal and its removal in OAF-16). `X/vagent/lineage.cpp:98-125`
(`seedProgramImage`, root `programRoot`) and `:215-240` (`regenesisCycle`, root `agentRoot`).

**Fix:** Move lineage seeding out of OAF-14 and into OAF-16, where PR-17 already changes the same
file and the agent registration. Concretely: (1) in PR-7 keep `lineage.cpp:123,236` in the files
cell but set the Cards cell to "OAF-11, OAF-14, OAF-16" and add the clause "the lineage calls
convert in OAF-16 with PR-17"; (2) in §14.1 and in OAF-14 write "converting `exportProgram` and
`exportModuleToStore`" and drop "lineage seeding"; (3) in OAF-16 add "converts the two lineage
promotes onto the bounded promote; their roots are the program root and the image's agent, and the
vouch list is the walk of §6.4 started from the image's module cell"; (4) in §13.1 and §6.9 say that
the lineage road converts with OAF-16. If the owner wants the conversion in OAF-14, the document
must instead state the walk for a non-module root and how `home` is treated there.

### 2. (§6.1, §6.4, §6.9, §7.10) `instantiate` and the id walk disagree

Full title: What `instantiate` does with the id walk is stated inconsistently. §6.1 and §6.4 say it
recomputes and compares the id, §6.9 says it does so only when it builds an image, and §6.4 also
records the write-scan ranges "at its first `instantiate`", which needs the walk for modules with no
image.

**Problem:** Four statements decide whether `instantiate` runs a closure walk, and they disagree:

- §6.1 (line 328) and §6.4 "A cross-check" (line 553) say `instantiate` recomputes the id and
  compares it before it "builds anything", with no condition. The §7.7 `IdentityMismatch` row says
  the same ("at export or `instantiate`").
- §6.9 (line 864) puts the compare inside "The instance image": "Before it builds, `instantiate`
  runs the full digest walk". The round-6 disposition (ruling M3) says the same, "one full digest
  walk per `instantiate` of an image-class module". So a module with no image code has no walk and
  no compare.
- §6.4 "Enforcement is dynamic" (line 528) says the range of a base-resident generation is "`S_copy`
  as a sorted vector from the closure walk at its first `instantiate`". A base-resident module with
  no image code is exactly a published VQL def export (shared code, §6.4 class table). Under the
  second reading it is never walked, so it never gets a range, and the trail scan cannot see a write
  to it. That is the module class the confinement exists to protect.
- §6.4 (line 501) and §7.10 (line 2058) exempt installer modules and say `instantiate` of one builds
  its registry from the `S +d.values` entries. A context that has run an installer routine refuses
  digest and verification of an installer module as `Unsupported`. Under the first reading,
  `instantiate` of a second installer module (`bind` needs an instance for every `HostRoutine` call)
  would walk the module, and fail after the first installer call. No sentence says which reading
  holds.

The price differs by reading as well: a walk per `instantiate` of every module, against a walk per
image-class `instantiate`. §7.10 prices only the second.

**Evidence:** Lines 328, 501, 528, 553, 864, 2058; the §7.7 `IdentityMismatch` row (line 1715);
`r6-disposition.md` §7 row M3 and §10.2.

**Fix:** State one rule and cite it from the four places. Recommended wording for §6.9, after the
instance-image paragraph: "`instantiate` of a module that is not an installer module runs the full
digest walk once per call. It compares the id with `M +d.module.id` (`IdentityMismatch`, nothing
built), records the generation's range for the write scan if the module is base-resident and has
none yet, and builds the image if the module has image code. `instantiate` of an installer module
runs no walk." Then change §6.1 line 328 and §6.4 line 553 to "`instantiate` of a module that is not
an installer module", add to §7.10 one sentence that the walk is `O(|S_copy|)` per `instantiate` and
the image gate (OAF-11) reports it for a module with no image code, and add one §16.1 "Lifecycle"
case: "`instantiate` of a base-resident VQL export module records its range, and a write through a
`Reference` to one of its cells fails at the `Commit` end". If the owner prefers that a module with
no image code is not walked at `instantiate`, the range must be recorded at publication in that case
(a walk in `publish`), and §6.4 line 528 changes accordingly.

## MINOR

1. (§7.1 line 1031) "No arena-to-arena copy exists (§6.9)" contradicts §6.9 line 858, which now
   calls the instance image "the one arena-to-arena copy in the design". The clause is left from
   revision 6. Delete it and keep the conclusion: OAF-12b's first step imports the template's module
   into the compiler's core through `importCells`.
1. (§6.7, §6.4, §7.10, §16.1, §15 OAF-9 row line 3223) Terms. "Image code" (the class) and
   "image-class export" and "image-class module" name one idea; pick "image code" and "an export of
   image code". "Image" also names VAgent's `d.image-floor` and `d.image-ops` records
   (`V/vortex_core.hpp:212-213`), which the OAF-9 row calls "image registration to VAgent", a phrase
   defined nowhere. Write "the `d.image-*` dimensions to VAgent" there. The scan is called "trail
   scan" in §1, §6.4, §15, and §16.1 and "write scan" in §7.14 and §14; use "trail scan" throughout.
1. (§7.14 lines 2158-2168, §16.1 "Retention" line 3397) The table counts need one more sentence.
   There are 19 members because the resume pair (`resumeTokenIds_`, `resumeValues_`) is two; the
   text counts it once, so "eighteen" is the number of macro rows only if the pair is one row. Say
   which. "The fourteen" names two different sets (the ones a `ChoicePoint` restores and the ones
   `pruneAssemblyState` walks); write "the fourteen it walks". The nine transient tables are never
   listed in one place; list them in §7.14 beside the nine persistent ones. The `retention()` list
   in the §16.1 row omits `trigger`, which `RetentionInfo` and §7.14 "Observing it" include.
1. (§14 PR-7 files cell, §6.9 lines 838-843) The conversion of the `importModuleFromStore` callers
   has no file entry and no card. The files cell lists `V/vortex_stdlib.cpp:3553-3791` but not its
   public declaration (`V/vortex_stdlib.hpp:597-600`), nor `V/vortex_host.cpp:579`
   (`importLibrary`). The text says the importer "is `importCells`" without saying whether
   `importModuleFromStore` is deleted or becomes a wrapper that returns the vector, and the OAF-11
   scope does not list the six callers that "write the links from the returned list". Name the
   declaration and line, and add the six callers to the OAF-11 scope.
1. (§1 item 8, §4 item 8, §14 PR-22 row) "Published code is never written" and "the arena's trail
   proves it" are stated without condition, and PR-22's fallback drops the dynamic check. PR-21 got
   a "required" status and an open question; PR-22 has neither. Add "(with PR-22)" to §1 item 8 and
   §4 item 8, or mark PR-22 required in the §14 header sentence and in U-Q18, so the owner sees that
   the invariant depends on the approval. §2.1 line 106 also repeats "stdlib module" twice ("stdlib
   module stdlib module export and import").

VERDICT: NOT CONVERGED
