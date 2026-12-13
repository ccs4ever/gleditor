# Round 3 critique: Technical Writer (vortex-module-abi.md)

Paths below are relative to the repo root. Line numbers refer to `design/vortex-module-abi.md`
revision 3 (3013 lines, working tree). Tally: 0 BLOCKING, 2 MAJOR, 5 MINOR.

Markdown hygiene is clean: `mdformat --wrap 100 --check design/vortex-module-abi.md` and
`mdl -i design/vortex-module-abi.md` both exit 0. The only lines over 100 columns are table rows and
lines inside code fences. No absolute path, `.logs` path, or bare `#include` line remains.

I checked internal consistency after the `P`-to-`PR` rename and the growth to about 3000 lines.
These held up:

- Register: `PR-1` to `PR-19` are all present. The card column of every register row matches §14.1.
  The cards of §14.1 match the "Depends on" order of §15. The fourteen settings keys in §7.8 match
  "fourteen" in PR-15 and OAF-11, and "five of them the root budget" matches the table.
- Cross-references: every `§X.Y` target exists and covers the named topic, except the three noted in
  MINOR 3. Every `OAF-`, `PR-`, and `U-Q` identifier that is used is defined. §18 "rejected
  alternative 18" (§12.6) is the right item.
- Worked example: I recounted §12.3 line by line. The paths cost 14, 19, and 22 steps with the box
  and 19 for a refused operand (7.0, 9.5, and 11 times today's 2). The template has 26 listed
  instructions plus the box (27), 18 private slots, 5 constants, and 51 cells against 4.
  `floor(512 / 51)` is 10 and `floor(512 / 27)` is 18. §1 item 12, §12 intro, §12.6, PR-16, and U-Q1
  state the same numbers. Every opcode in the listing passes the §9.2 predicate as stated.
- No stale names: `GraphRoutine`, `d.module.retired` (outside §18), a bare `P<k>`, "allowlist" as a
  term for §9.2, and "empty reference" no longer occur.

## Status of previous BLOCKING/MAJOR findings

Round-2 writer findings had no BLOCKING. The six MAJOR findings are R2.1 to R2.6 in the order of
`r2-writer.md`; the six MINOR findings are R2.m1 to R2.m6.

- R2.1 (step count contradicts listing and gate): RESOLVED. The recount in §12.3 is correct (see
  above), the gate is not moved, and the document says the template fails it (§12.6 "Result as
  designed", PR-16, U-Q1). The two-Eq-tests error is gone: §12.3 says three `Eq` and two `Or`.
- R2.2 (`CallScope` has two owners after `Yielded`): PARTLY. One owner per stack entry and the
  transfer to the stream on yield are specified (§7.5 rule 2), and the loop open, drain, close,
  reuse is legal. The rules for ending a scope still contradict each other; see MAJOR 1.
- R2.3 (descriptor-source table contradicts validity table): RESOLVED. §9.1 keys the table by
  storage form (A to D), `Generator`, `Initializer`, and `PredicateSet` are out of the last row, and
  the convention is stated to be read from the storage form. One residue about where `yield` is
  stored is MINOR 2.
- R2.4 (`retire` defined twice): RESOLVED. Retirement has one meaning in §1 item 8, §6.7, §7.2,
  §7.4, and §18, and `Context::retire` returns a new snapshot. The `Retired`/`Reclaimed` split I
  asked for was refused by ruling 3 of `r2-disposition.md` with a stated reason (collection is a
  property of `reclaim`, not a state); I do not re-raise it.
- R2.5 (fault names drift): RESOLVED. §7.7 has one list of kinds. `MalformedDescriptor`,
  `MalformedPackage`, and `UnsupportedExtension` are `RefusalReason` or `ExtensionDetail` values on
  `Malformed` and `Unsupported`, and every use in §6, §9, §16.3 and §17 follows.
  `FaultKind::Cancelled` is gone and `ExecutionResult::stopped` replaces it. The one residue is the
  undefined shorthand in MINOR 3.
- R2.6 (no card migrates the callers OAF-17 deletes): RESOLVED. The caller-migration card in §13.1
  gives each group an owner, OAF-8 is sized XL, OAF-11 owns the 147 test lines and the replacement
  `resolve`, `resolve(set, path, key)` is declared in §7.2, and OAF-17 requires a `grep` of each
  deleted name. Two wording slips remain in MINOR 3.
- R2.m1 (register cross-references): PARTLY. "P8 lists the files" is now "PR-17" and the OAF-16 test
  names the `p16` suites. The rename then wrote the tree's `P16` as `PR-16` in three places; see
  MINOR 1.
- R2.m2 (`ScalarRead` "empty reference"): RESOLVED. §12.2 says `Absent`.
- R2.m3 (31-name count): PARTLY. The count is now 34 and `+d.module.version` is only the label on
  `M`, but one counted name does not exist; see MINOR 2.
- R2.m4 (types defined twice): RESOLVED. `ModuleId`, `SymbolRef`, and `ExportKey` are defined once
  in §6.1, `RoutineDescriptor::entry` and `LogicDescriptor::predicate` are deleted, and
  `Export::definition` is authoritative.
- R2.m5 (release and `bind` wording): RESOLVED. §7.2 releases through `Context::release` on the
  context's thread, a stream is closed with `Abandon`, and the `bind` comment lists `Generator`.
- R2.m6 ("allowlist" term): RESOLVED. §12.3 and §18 use "legality rule"; the one remaining
  "allowlists" is the future `ext.sandbox` row.

## BLOCKING

None.

## MAJOR

### 1. (§7.5, lines 1102, 1115-1124) Ending and destroying a scope contradict

Full title: Rule 1 says ending a scope needs the innermost entry, rule 3 ends a scope that has
streams above it, and the destructor rule poisons the context in that same case.

**Problem:** Three statements about one situation cannot all hold. The situation is a `CallScope`
that has an open stream above it, which §7.5 rule 2 says is normal after a call yields.

- Rule 1: "`pull`, `close`, `invoke`, `run`, `query`, and ending a scope act only on the innermost
  entry. Any other target returns `FaultKind::NotInnermost`." Rule 2 says the scope "is not
  innermost until the stream is closed". So `end()` on that scope returns `NotInnermost`.
- Rule 3: `CallScope::end()` "first closes any stream entries above the scope, in reverse order" and
  then ends the scope. So `end()` succeeds.
- Rule 3 last sentences: "A `CallScope` that is destroyed while it is not innermost is the same
  violation and poisons the context." The destructor calls `end(Commit)` (§7.2). A `CallScope`
  destroyed with its stream still open is "not innermost" by rule 2, so the destructor poisons the
  context, and by rule 3's own first sentence it should have closed the stream and succeeded.

The destructor case is the usual error path: an early return or an exception unwinds a block that
holds a scope and a stream. A reader cannot tell whether that unwind is clean or poisons every later
call with `InvalidState`. §16.1 sides with rule 3 ("`end()` with open inner streams closes them in
reverse") and adds `invoke` on a scope with an open stream returns `NotInnermost`, but no
conformance row covers destruction, and the text never says what `end()` does when another
`CallScope` (not a stream) sits above.

**Evidence:** Lines 1102 (rule 1), 1104-1114 (rule 2, "it is not innermost until the stream is
closed"), 1115-1124 (rule 3), §7.2 listing ("The destructor calls `end(ScopeEnd::Commit)`"), and the
§16.1 "Scopes and streams" row.

**Fix:** Replace the first sentence of rule 1 with: "`pull`, `close`, `invoke`, `run`, and `query`
act only on the innermost entry; any other target returns `FaultKind::NotInnermost` before the VM is
touched. `CallScope::end()` is the one exception: it acts when only stream entries sit above its
scope." In rule 3, say what `end()` does for the other case: "If another `CallScope` sits above, or
a stream above it belongs to a nested scope, `end()` returns `NotInnermost` and changes nothing."
Then replace the destructor sentences with: "A `CallScope` destroyed while its own streams are open
closes them with `Abandon` (the same as `end(Commit)`). A `CallScope` destroyed while another
`CallScope` sits above it returns `NotInnermost` from its internal `end()`, which poisons the
context, so a container of scopes must destroy them in reverse order." Add two §16.1 cases:
"destroying a scope with an open stream above it succeeds and closes the stream" and "destroying an
outer scope while a nested scope is live poisons the context".

### 2. (§11.1, line 1981) VQL def kind `Routine` contradicts its `Stream` result

Full title: §11.1 exports each VQL def as a `Routine` symbol over `FrameRoutine`, while §7.6 and
§9.1 say a descriptor with a `Stream` result port is a `Generator` and returns `Yielded`.

**Problem:** The mapping for the main frontend contradicts the callable rules it depends on.

- §11.1: "Library mode exports selected named `def`s as `Routine` symbols with the `FrameRoutine`
  convention". Lambdas are `ClosureTemplate`.
- §9.1 validity table: `Routine` over `FrameRoutine` has result `Returned`; `ClosureTemplate` has
  `Returned`; `Generator` over `FrameRoutine` is allowed "(a `Stream` result)" and has `Yielded`.
  The comment at line 1756 says "A `Stream` result port is one stream and must be `ExactlyOne`; it
  makes the symbol a `Generator`". Anything outside the table is `Malformed`.
- §7.6 result rules: "A descriptor whose result port is `Stream` ... is a `Generator` and returns
  `Yielded`", and the document cites that VQL gives every def a `Stream` result port
  (`X/vql/compile_call.cpp:1657-1701`; I read lines 1650-1662, where
  `spec.resultPorts.emplace_back(resultSlot, FramePortKind::Stream)` is the VQL frame's result
  port).

So a VQL def as §11.1 writes it is either `Malformed` at `verify` (a `Routine` with a `Stream`
result) or reaches the host as `Yielded` when the symbol kind promises `Returned`. The same applies
to a VQL lambda declared `ClosureTemplate`. The next three places then follow the inconsistent kind:
OAF-15 ("exports each frame-eligible closed def with its actual signature"), §16.2 ("an exported def
called through the ABI with `Stream` actuals"), and the §16.1 Calls row, which says an exported VQL
def "returns one item through `invoke`" in one clause and that a `Stream` result "is `Yielded`" in
the next. An implementer of OAF-15 must guess which kind the exporter writes and what the host sees.

**Evidence:** §11.1 lines 1980-1982; §9.1 line 1756 and the validity table lines 1811-1813; §7.6
line 1270 and its Ports bullet; §6.6 table (`Routine`: "Parameterized callable"; `Generator`:
"Resumable routine"); OAF-15 and the §16.1 Calls row.

**Fix:** Choose one rule and state it in every place. Smallest change: the kind follows the result
port. In §11.1 write "Library mode exports selected named `def`s as `Generator` symbols with the
`FrameRoutine` convention (every VQL frame has a `Stream` result port, §7.6)". Change the
`ClosureTemplate` row of the §9.1 validity table to "`Returned`, or `Yielded` when the closure
descriptor's result port is `Stream`; callable after `createCallable`". Reword the §16.1 Calls case
to "an exported VQL def is a `Generator`; `invoke` returns `Yielded` and `pull` returns its items in
order and then `End`", and make OAF-15 and §16.2 say the same. If the owner prefers that VQL defs
stay `Routine`, the alternative is to delete the "makes the symbol a `Generator`" sentence and let a
`FrameRoutine` `Routine` with a `Stream` result return `Yielded`; then §6.6, §7.6, and the validity
table must say "`Returned` or `Yielded` by the result port". Either way, say in §6.6 which kind a
VQL def has.

## MINOR

### 1. (header line 10; line 2508; line 2993) Tree's `P16` is written `PR-16`

The header says "The tree already uses `PR-16` for VAgent's end-of-turn checkpoint ceremony", the
PR-6 row says "the VAgent PR-16-ceremony coupling", and §20 says the rename "no longer collides with
VAgent's `PR-16`". The tree names it `P16`: `class P16Ceremony`, `P16Flag`, and `p16.hpp`
(`V/mesh_actor.hpp:24-28,260-273`; `X/vagent/p16.hpp`). Nothing in the tree is called `PR-16`. The
register's own `PR-16` is the opcode proposal, so the rename recreated the ambiguity it was made to
remove, at number 16. Fix: write "VAgent's `P16` ceremony" in the three places, and in the header
"The tree already uses `P16`, so this register is `PR-n`".

### 2. (§6.2, lines 319, 344-349; §9.1, line 1797) Stale `mode`; `yield` has no row

§6.2 says thirty-four names and §7.10 and PR-12 repeat 34. The list names `mode` among the ten
dimensions of §9.1, but no record uses `+d.module.mode`: capture modes were reduced to one and
`CaptureSlot` has only a name (§9.1 line 1758). §6.2 line 319 also still lists "capture mode" as a
closed enumeration field. Counting the names that appear in a record gives 33, so PR-12 would file a
dimension nothing reads. Separately, `yield` is counted among the 24 "in the table and the signature
record", but §6.2 has no row for it, and §9.1 describes it only inside storage form D (a signature
record) while saying a `Generator` over a wing-bound graph uses form B, which has no signature. Its
`outCell` is typed `DefinitionRef` although it names a data cell, not a definition. Fix: delete
`mode` and "capture mode", say 33 in §6.2, §7.10, and PR-12, add a §6.2 row "yield:
`S +d.module.yield`, two reference cells (the `Halt`, and optionally the out cell)" for a wing-bound
`Generator`, and type `outCell` as a plain reference.

### 3. (§7.7, §13.1, §11.1) Undefined shorthand and slipped pointers

Lines: §7.7 1411-1416 and 1424-1426; §13.1 2429; §11.1 2003; 74 and 1524.

(a) `Refused{ArityMismatch}` and `Failed{NoSolution}` are used twelve times as shorthand for a
`FaultKind` plus a `RefusalDetail`, but §7.7, which promises that refusals "are spelled once", never
defines the shorthand and then spells others as "`FaultKind::Malformed` with
`RefusalReason::MalformedPackage`". Add one sentence defining `Refused{R}` as `FaultKind::Refused`
with `RefusalDetail{R}` and `Failed{K}` as the `Failed` outcome carrying `FaultKind` `K`. (b) §7.7
says the rows that weaken include "the cancellation rows of §7.7", but §7.7 has no rows; name the
"Outcomes" and "Budgets" rows of §16.1 or the Cancellation paragraph. (c) §13.1 says the caller
table's empty-vector callers are "counted within the 152 above"; the number 152 is never written
(147 plus 5 appears as "About 150"), and the host call sites are assigned to "OAF-8 (the host move)"
while the host move is OAF-7 (§15). (d) §11.1 says a VQL lambda uses `createCallable` "with
`SnapshotMembership`", a name that §9.1 and §9.3 no longer define (the core has one capture mode and
no argument for it). (e) Line 74 and line 1524 cite §12.6 for the 10-additions price and the cap
pricing, which §12.3 computes; §12.6 only lists it as a gate metric.

### 4. (§7.3, §7.13) ABI redeclares `Absent`; the index cites the core one

§7.3 declares `struct Absent {}` and `struct Reference { CellHandle target; }` in
`zigzag::vortex::abi`, and §7.1 forbids `module_abi.hpp` from including `vortex_core.hpp`. The §7.13
index row "`CellValue`, `CellReference`, `Absent`" gives their source as `V/vortex_core.hpp:41-56`,
where `Absent` is the core's own struct (`V/vortex_core.hpp:52`). A reader cannot tell whether
`Value`'s first alternative is the core type or a new one. Fix: in §7.13 say that the ABI declares
its own `Absent` and `Reference`, and that `toCellValue` and `fromCellValue` (§7.3) convert between
them and the core's `Absent` and `CellReference`.

### 5. (§16.1, §7.10) Two figures stated more exactly than the text supports

The §16.1 row says "a mesh-eligible VQL query with 10 additions seals and one with 11 fails". 10 and
128 are upper bounds from `floor(512 / 51)` and `floor(512 / 4)`; a query also has operand,
constant, and entry cells, so a query with exactly 10 additions has more than 512 cells. Write the
row as a check on the primitive count: "ten expanded `+` templates fit; eleven exceed the cap", or
build the test from a program of additions over one shared operand and compute the expected maximum.
The §7.10 formula for `cells(M)` has no term for `+d.module.output` cells (one per output slot of a
`GraphEntry`); add "`+ n_out`" so OAF-8's gate, which compares measured growth with the formula,
cannot fail on a module the formula does not describe.

VERDICT: NOT CONVERGED
