# Round 4 critique: Technical Writer (vortex-module-abi.md)

Paths below are relative to the repo root. Line numbers refer to `design/vortex-module-abi.md`
revision 4 (3279 lines, working tree). Tally: 0 BLOCKING, 1 MAJOR, 4 MINOR.

Markdown hygiene is clean: `mdformat --wrap 100 --check design/vortex-module-abi.md` and
`mdl -i design/vortex-module-abi.md` both exit 0.

I rechecked internal consistency after the revision. These held up:

- Register: `PR-1` to `PR-20` are all present, and the card column of every row matches §14.1. The
  OAF-11 row of §14.1 lists exactly PR-10 to PR-15, PR-18, PR-19, and PR-20. The tree's name `P16`
  is used correctly in the header, in PR-6, and in OAF-16.
- Cross-references: every `§X.Y`, `U-Q`, `PR-`, and `OAF-` identifier that is used is defined.
  "Rejected alternative 18" (§12.6) is the right item of §18.
- Dimension count: §6.2 lists 24 names in the table plus 9 of §9.1, which is 33. §6.2, §7.10, and
  PR-12 all say 33. `mode` and `capture mode` no longer occur, and `yield` has a §6.2 row.
- Settings: the fourteen keys of §7.8 match "fourteen" in PR-15 and OAF-11, and "five of them the
  root budget" matches the table.
- Step counts of §12.3, recounted line by line: 15 (lines 1 to 12, 26, 27, box), 20 (1 to 12, 13 to
  15, 20 to 22, 27, box), 23 (1 to 12, 13 to 18, 23 to 25, 27, box), and 19 for the refused path.
  Instruction cells with the box are 28, private slots 18 (4 reads and kinds, 7 tests, 4 branch
  tests, `cd`, `cd2`, `out`), constants 5, result slot 1, so 52 cells. `floor(512 / 52)` is 9,
  `floor(512 / 28)` is 18, and 47 shared-constant cells give 10. §1 item 12, §12 intro, §12.6,
  PR-16, and U-Q1 state the same numbers. Ten additions need at least 520 cells, so the §16.1
  "Sealed artifacts" row is correct as written.
- Counts in §7.9: nine files name a contract opcode, eleven call `setContractCoordinator`, three are
  in both, so 17.

## Status of previous BLOCKING/MAJOR findings

Round-3 writer findings had no BLOCKING. The two MAJOR findings are R3.1 and R3.2 of `r3-writer.md`;
the five MINOR findings are R3.m1 to R3.m5.

- R3.1 (ending and destroying a scope contradict): RESOLVED. §7.5 rule 1 now sends `end` to rule 3,
  and rule 3 says ending a scope unwinds every entry above it (streams `Abandon`, nested scopes
  rolled back). `end()` is idempotent, the destructor calls `end(Commit)`, and only a failed
  unwinding step poisons the context. §1 item 9, §7.2, §8.1 item 7, OAF-11, and the §16.1 "Scopes
  and streams" row (early return with a stream open, forward-order destruction, `end()` twice) all
  state the same behavior. Ruling S1 of `r3-disposition.md` (no poisoning on an ordinary early
  return) is recorded and I do not re-raise the destroyed-outer-scope poisoning I proposed.
- R3.2 (VQL def kind `Routine` contradicts its `Stream` result): RESOLVED. The kind now follows the
  result port. §11.1 exports defs as `Generator` over `FrameRoutine`, §7.6 says a callee with a
  `Stream` result port returns `Yielded` whatever its kind, the §9.1 `ClosureTemplate` row allows
  `Yielded`, and OAF-12 and the §16.1 "Calls" row say the same. One residue is in MINOR 1.
- R3.m1 (`PR-16` written for the tree's `P16`): RESOLVED. The header, the PR-6 row, and OAF-16 name
  `P16`, and the header explains why the register is `PR-n`. A bare `P` survives at line 3070, see
  MINOR 4.
- R3.m2 (stale `mode`; `yield` has no row): RESOLVED. See the dimension count above. The form D row
  of §9.1 still places `+d.module.yield` in a signature record, which MINOR 1 covers.
- R3.m3 (undefined shorthand and slipped pointers): RESOLVED. §7.7 defines `Refused{R}` and
  `Failed{K}`, the cancellation pointer names the "Outcomes" row and the Cancellation paragraph,
  §13.1 says "within the 147 and 5 above" and gives the host move to OAF-8 after OAF-7,
  `SnapshotMembership` is gone, and the cap pricing cites §12.3.
- R3.m4 (ABI redeclares `Absent`): RESOLVED. The §7.13 row says the ABI declares its own `Absent`
  and `Reference` and converts to the core's.
- R3.m5 (figures stated more exactly than the text supports): RESOLVED. The §16.1 "Sealed artifacts"
  row is a program of additions over one shared operand with a computed maximum, and the §7.10
  formula has the `n_out` term.

## BLOCKING

None.

## MAJOR

### 1. (§6.7 line 596, §11.1 line 2225, §16.1) Replacement cannot collect the old generation

Full title: `replaceExistingPath` is argued to collect the replaced generation, but the snapshot
passed as `base` names it, and §7.4 makes every snapshot a root.

**Problem:** The document promises that session export keeps the arena flat and that the old
generation "never sits below a live one and is collected". Its own root and floor rules prevent both
for the one case it is written for.

- `publish(base, modules, {replaceExistingPath: true})` takes the caller's current snapshot as
  `base` (§7.2 line 959). In session export that snapshot names the generation being replaced.
- §6.7 "Replacement" retires the old generation by unlink, then runs the §7.5 collection "before the
  publishing link". §7.4 line 1138 and §6.7 line 618 pass every generation "that a snapshot,
  instance, or callable names" to `reclaim` as a root. The `base` argument is still a live snapshot
  during the call, so the retired generation is a root and `reclaim` keeps it.
- §6.7 "Retire" and §16.1 "Lifecycle" also say that an older snapshot still resolves a retired
  module, so a snapshot cannot be treated as a non-root.
- The next publish does not help. By then the old generation is retired and below the new live one,
  and §6.7 "After the unlink" says such a generation is collected "only after the live one is gone
  or the context is recycled (U-Q16)".

An implementer has no way to make the §16.1 test ("arena cell count is flat across 1,000 replace
cycles of a dependency-free module published with `replaceExistingPath`") pass. U-Q16's default ("A
retired generation with no dependent is collected, because session replacement retires it before the
new one is linked") rests on the same unstated assumption. I checked the premises against the
document only; the code-side floor argument is the Codebase critic's.

**Evidence:** §6.7 line 596 to 604 ("Replacement"), lines 614 to 622 (retire and "After the
unlink"); §7.4 line 1138 (roots); §7.2 line 959 (`publish` takes `base`); §11.1 lines 2225 to 2231
("so an arena that exports and replaces 1,000 times stays flat"); §16.1 "Lifecycle" row (line 3017);
§19 U-Q16 (line 3242); and `r3-disposition.md` section 9, which lists this as unrun.

**Fix:** Say who owns `base`, and make the test follow from it.

1. In §6.7 "Replacement", append: "`publish` with `replaceExistingPath` consumes `base`: the context
   releases the caller's `base` handle before it collects, whether the publish succeeds or is
   refused after that point, and the call returns the only snapshot that names the new generation.
   Any other snapshot, instance, or callable that names the old generation keeps it live, and then
   the dependent case applies: the new generation is published beside it and no collection runs."
1. In §7.2, comment `publish`: "With `replaceExistingPath` the `base` handle is consumed."
1. In §11.1 "Session definitions", say the session host holds one snapshot and passes it to each
   export, and that an instance or callable bound to the old generation turns the export into the
   dependent case (the old body then stays live, which matches "a closure created before a
   redefinition keeps its old body").
1. In §16.1 "Lifecycle", write the flat test as "each cycle passes the previous snapshot to
   `publish`, and holds no instance"; add "a second held snapshot or a live instance keeps the old
   generation resolvable, and the cell count grows by one generation per cycle".
1. In U-Q16, add "(the snapshot passed as `base` is consumed, §6.7)" to the dependency-free case.

## MINOR

1. (§9.1 lines 1949, 1991, 2005) The `Routine` row of the validity table allows a `FrameRoutine`
   with a `Stream` result, but the comment at line 1949 says "A def with one is a Generator". Two
   kinds are then legal for one descriptor, and only §11.1 says which a VQL exporter writes. Delete
   "or `Yielded` for a `Stream` result port" from the `Routine` row, or say the exporter picks
   `Generator` and `Routine` is not used for a `Stream` result. The form D row also says a
   `Generator` over a wing-bound graph "carries `+d.module.yield`" inside a signature record, while
   §6.2 puts it on `S` and the paragraph under the table says such a `Generator` uses form B. Say
   "stored on the symbol, `S +d.module.yield`" in the form D row or move the sentence under the
   table.
1. (§7.5 line 1268 to 1273) The pool "lies below every mark and every generation", and
   `createContext` spawns it "before any ... module import". Each pool cursor is spawned on
   `goalSentinelOp()`, which `buildGoalModule` mints during `bootstrap()`
   (`V/vortex_stdlib.cpp:1739`, called at `:112`), so the 18 installer generations come first and
   the pool is above them. Write "after the stdlib bootstrap, which mints the sentinel op, and
   before any mark, published generation, or import". The floor argument is unchanged, because the
   pool is still below every generation a host publishes.
1. (§7.7 lines 1465, 1514) The `NoSolution` row says "A scoped `invoke` ended on the scope's
   sentinel", but §7.5 and §7.6 now say the call's own sentinel; write "the call's sentinel". Line
   1465 allows `Commit` for "a logic stream whose descriptor exposes cut", and `LogicDescriptor` has
   only `updateView` (§9.4). Say "a logic stream" and name the Vprolog cut case of §11.5, or add the
   field.
1. (§15 line 2794, §17 line 3070, §7.5 line 1304) The OAF-12 "Format impact" cell still reads
   "Append-only opcode rows only if the gate passes", but OAF-12 now carries no rows and the rows
   belong to OAF-12b; write "None". §17 says a funded extension "lists its own P entries"; write
   `PR` entries. §7.5 uses "the P15 funnel" without saying it is the tree's P15 image
   re-registration (`V/vortex_vm.hpp:537-545`); add "(the tree's P15 re-registration)".

VERDICT: NOT CONVERGED
