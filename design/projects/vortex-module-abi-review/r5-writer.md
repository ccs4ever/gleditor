# Round 5 critique: Technical Writer (vortex-module-abi.md)

Paths below are relative to the repo root. Line numbers refer to `design/vortex-module-abi.md`
revision 5 (3,327 lines, working tree). Tally: 0 BLOCKING, 2 MAJOR, 5 MINOR.

Markdown hygiene is clean: `mdformat --wrap 100 --check design/vortex-module-abi.md` and
`mdl -i design/vortex-module-abi.md` both exit 0. A scripted check of every table in the file finds
one row whose cell count differs from its header: the PR-20 row (MAJOR 1). That row passes both
linters, so they cannot catch it.

I checked the lane items the orchestrator named. These held up:

- **References to §7.14.** Every pointer resolves to the new section and says what the section says:
  §1 item 9, §6.4 (the context empties `W`), §6.7 (Replacement, After the unlink), §7.1 and §7.2
  (`ContextBase::setup`, `createContext`, `PublishResult`), §7.4 (Roots), §7.5 (the call-end steps),
  §7.8 (settings table), §7.10 (the pool in the cell formula), §7.12, §8.2 item 5, §11.1, §14
  (PR-11, PR-21), §15 (OAF-11), §16.1 "Retention", §18 items 38 to 42, U-Q16, and §20. The header
  sentence of §7.14 lists §6.7, §7.4, §7.5, §7.8, §11.1, and §16.1, and each of those six does point
  back.
- **Superseded text is gone.** `forgetCellsFrom`, `UnsupportedCloseMode`, `SnapshotMembership`,
  "constant time", "lies below every mark", "scoped `invoke`", "the P15 funnel", and the "retries
  once" claim occur nowhere except inside the rejected alternatives of §18 (items 38 and 39), where
  they are labelled as revision 4 text. The OAF-12 "Format impact" cell reads "None." and the
  OAF-12b row carries the opcode rows.
- **Counts agree.** The 33 `d.module.*` names (24 plus 9) match §6.2, §7.10, and PR-12. The fourteen
  settings, five of them the root budget, match PR-15 and OAF-11. The 17 contract test files (9 plus
  11 minus 3) match §7.9 and PR-4. The 52-cell, 9-addition, and 11.5-step figures match across §1,
  §12.3, §12.6, PR-16, and U-Q1. The §14.1 map matches the Cards column of §14. The dependency order
  of §15 is acyclic.
- **Rule numbers and enum members.** `§7.5 rule 3`, `rule 4`, and `rule 5` point at the right rules.
  Every `Refused{...}` spelled in the text is a member of `RefusalReason` (§7.7).
- **Register.** `PR-1` to `PR-21` are all present, and the bare `P16` and `P15` names are used only
  for the tree's own entries and are glossed.

## Status of previous BLOCKING/MAJOR findings

Round 4 had no BLOCKING finding and one MAJOR finding, R4.1. The four MINOR findings are R4.m1 to
R4.m4.

- R4.1 (replacement cannot collect the old generation): RESOLVED. `publish` with
  `replaceExistingPath` consumes `base` (§6.7 "Replacement", §7.2 comment). §7.14 "Publication,
  replacement, and retire" orders the steps release-first, defines the dependent case, and reports
  the outcome in `PublishResult::oldGenerationCollected`. §11.1 says the session host holds one
  snapshot and passes it each time. The §16.1 "Lifecycle" row states the flat test with its
  conditions (previous snapshot passed as `base`, no instance, symbol, or callable held) and the
  growth case. U-Q16 is rewritten to "freed only from the top region" and cites the arena refusal at
  `Z/arena_manifold.cpp:2947-2967`. The five requested edits are all present. One residue
  (`ModuleHandle` missing from the §6.7 and §11.1 lists) is in MINOR 5.
- R4.m1 (`Routine` row allows a `Stream` result; form D places `yield` in a record): RESOLVED. The
  §9.1 `Routine` row says a `Stream` result port makes it a `Generator`, which `verify` enforces,
  and form D says the `Generator` stores `S +d.module.yield` on its symbol, as §6.2 does.
- R4.m2 (the pool "lies below every mark" before the bootstrap mints the sentinel): RESOLVED. §7.14
  case 1 builds the base region after the `WorkerContext` constructor, `setup`,
  `ensureModuleDimensions`, and the pool, and records the refusal to reorder `WorkerContext` (§18
  item 40, PR-11 row).
- R4.m3 (`NoSolution` wording; `LogicDescriptor` has no cut field): RESOLVED. The fault row reads
  "ended on the call's sentinel", and §7.7, §9.4, §11.5, and §16.1 say `Commit` is legal for every
  stream.
- R4.m4 (OAF-12 format cell, `P` entries in §17, "P15 funnel"): RESOLVED. The cell says "None.", §17
  says `PR` entries, and §16.1 glosses "the tree's P15 write guard, `V/vortex_vm.cpp:271-281`".

## BLOCKING

None.

## MAJOR

### 1. (§14, line 2885) The PR-20 row is truncated: no collection price, no fallback

Full title: The PR-20 row of the Proposal Register ends its Price cell mid-sentence at "plus \`",
and its Fallback cell holds the single word "moved". The entry has no fallback and no collection
price.

**Problem:** A register entry must state the exact files touched, why the change cannot live in the
caller, the cost, and the fallback if the owner declines (house rule 6, §14 preamble). PR-20 is the
entry that §7.14 depends on most (the journal, `releaseResults`, `forgetCallState`,
`rekeyAfterReclaim`), and the owner is asked to approve it. The text between "a collection costs the
three tables plus" and the end of the row was lost at a table pipe, and what is left spills into the
next column. A reader sees a Price cell that stops after a backslash and a backtick, and a Fallback
of "moved". The linters pass because the row still has the header's six cells. `r4-disposition.md`
section 7 records the intended content: "Priced per call and per collection. Fallback: the same
operations by scanning the tables, O(registered ops) per call end." That fallback is nowhere in the
document. A search for "scanning" and "O(registered" finds no match, and no other section states
what happens if PR-20 is declined. Four other places (§7.14 call ends and collection, OAF-11, §14.1)
rely on PR-20 and none supplies the missing cost.

**Evidence:** Line 2885 ends its Price cell with the words "a collection costs the three tables
plus" followed by a backslash and a backtick, and its Fallback cell is the word "moved". Every other
row of the table has a complete Price and Fallback cell. A scripted pass over all tables in the file
finds this as the only row whose cell content is cut off. Lines 1992, 2012, 2033, 2892, 2908, 2971,
and 3272 cite PR-20.

**Fix:** Replace the last two cells of the row with complete text. A suggested wording, to be
checked by the editor against the `rekeyAfterReclaim` design:

- Price: "One branch per insert while the journal is unarmed and one `push_back` while armed. A call
  end costs the entries the call journaled and not the number of registered ops. A collection costs
  the three tables plus one `moved` lookup per key, linear in the registered ops, once per
  collection and never per call."
- Fallback if declined: "The same operations by scanning the tables: `releaseResults` and
  `forgetCallState` scan `opcodeMap_`, `memoizedOps_`, `cursorPC_`, `cellReferences_`, `streams_`,
  and `iterators_`, which costs O(registered ops) per call end, and `rekeyAfterReclaim` is the same
  scan after a collection. The context then needs no journal and no hook at the 20 insert sites. The
  floor, regions, and call-end steps of §7.14 are unchanged." If the owner prefers the pipe
  characters in the table, write the lookup as `moved[key]` with no bar.

### 2. (§7.14 lines 1995 and 2011, §14 PR-20) `from` and `dense` are used and never defined

Full title: `releaseResults(from, dense)` and `forgetCallState(from, dense)` take two parameters
that no section defines, and `journalOpen`, `journalNote`, and `journalReset` have no stated
contract.

**Problem:** The call-end repair is the part of §7.14 that an implementer must get exactly right,
and its two operations are specified only by their names and by "erases each journaled entry whose
key is below `dense`" and "erases the journaled keys at or above `dense`". The words `from` and
`dense` appear only in those two signatures and in the PR-20 row. `dense` is not the "dense index"
of §2.3 (line 143, which is about portability), and `from` is not defined at all. An implementer
cannot tell whether `dense` is the call's first minted cell number, `cellCount()` at entry, or the
`pinned` floor, or whether `from` is a journal position or a cell number. The two readings give
different erase sets: with `dense` as the floor, `releaseResults` would erase module-slot keys but
also every key of a live root below it. `journalOpen`, `journalNote`, and `journalReset` are named
in PR-20 and in the text but their arguments and return values are not given, so even the arming
sequence ("While the context has armed it") has no stated order.

**Evidence:** `grep -n 'dense'` over the document finds lines 143, 1995, 2011, 2012, and 2885, and
only line 143 is not a signature. `from` has no definition in §7.14, §7.5, or §14. The signatures
are the whole interface that PR-20 asks the owner to approve.

**Fix:** Add one paragraph to §7.14 "Call ends", before the numbered list, and copy it into the
PR-20 row's "Existing files touched" cell:

> The VM keeps a journal of table writes. `journalOpen()` returns a position `from` in the journal
> and arms it, and the context calls it at call entry together with recording `dense = cellCount()`,
> the number of the first cell the call can mint. `journalNote(table, key)` is called at each
> insert. `releaseResults(from, dense)` walks the journal from `from` and, for every entry whose key
> is below `dense` (a module slot or older cell, which includes an entry whose value is a cell at or
> above `dense`), erases the entry and writes its cell empty. `forgetCallState(from, dense)` walks
> the same range and erases the entries whose key is at or above `dense`. `journalReset()` clears
> the journal when the LIFO stack empties.

State the same two quantities where §7.14 calls them ("the context records `dense` and `from` at
call entry").

## MINOR

1. (§7.2 lines 970 to 978, §7.7 line 1539) Two statements about `CallScope` disagree. The comment on
   `CallScope` says the destructor "calls end(ScopeEnd::Commit) and logs a failure", while the
   comment on `end` and §7.5 rule 3 say that over an open stream the destructor ends the scope with
   `Rollback`. Write "The destructor calls `end(Commit)`, and `end(Rollback)` when that is refused
   with `CommitAboveStream`". The `Refused` row of the fault table still lists "close mode" among
   the things the ABI refuses. Revision 5 deleted `UnsupportedCloseMode` and no close mode is
   refused, because `close(Commit)` is legal for every stream. The refused mode is the scope-end
   mode, so write "scope-end mode".
1. (§4 item 8 line 217, §6.4 line 493, §7.14 lines 1993 to 1999) Three statements differ on whether
   `W` is always empty. §4 item 8 says the cells of `W` "stay empty between calls", and §6.4 says
   "The context empties the `W` cells a call wrote at its end ... so a module that has run is again
   its published bytes". §7.14 says that a cell written by a mutating op (class 3 of `W`) is not
   journaled, so it is not emptied, and that the module then "fails `verify` at its next export".
   Add "except a class 3 cell, which a call may leave valued and `verify` then refuses (§7.14)" to
   §4 item 8 and the §6.4 sentence.
1. (§7.14 lines 1987 to 1989 and 2009 to 2013) The call-end trigger is stated as "the return of an
   `invoke` that is `Returned` or `Failed`, and for a stream its `close`". A `Failed` call is also
   named a truncating end three lines later, repaired by `backtrack` and `forgetCallState`, and a
   `Cancelled` call is in neither list. The text also says "After a `Commit` end" for what is a call
   return, using the scope-end word. Say "the return of an `invoke` that is `Returned`" for the
   three release steps, "`Failed` or `Cancelled`" for the truncating paragraph, and "a call that
   keeps its writes" in place of "a `Commit` end".
1. (§7.14 and §16.1 line 3097) The Retention row of §16.1 tests collection declines named
   `LinkedFromOlderCell` and `Unmovable`, and §7.14 never names them. They are the reasons of
   `ReclaimRefusal` (`Z/arena_manifold.hpp:458-459`) and `VQLEngine::Reason`
   (`X/vql/vql_engine.hpp:139-140`). Name them once in the "What the code does" bullet on `reclaim`.
   The "What cannot be collected" list also omits one consequence of its own rule: a refusal region
   is never popped, so after one declined collection a later replacement can no longer free its old
   generation (the old region is no longer the top region), and the §11.1 "stays flat" statement and
   the §16.1 flat test hold only until then. Add it as a bullet and a clause in §11.1.
1. (§6.7 line 621, §11.1 line 2426, §7.8 and §14 PR-19) Small term and count mismatches. The
   dependent-case list in §6.7 and §11.1 reads "snapshot, instance, symbol, or callable", and §7.14
   adds `ModuleHandle`; use one list. `ContextBase::setup` is a `std::function<void(VortexVM &)>`
   (§7.1) and §7.9 calls the same type `VmSetup`; declare `using VmSetup` once in §7.1. PR-19 says
   "five typed sites", while §7.7 and the PR-19 files cell name three arena sites, two cycle stops
   (`:1391,5756`), and one depth stop, which is six. The PR-19 fallback says "the independent-
   exhaustion row" of §16.1, which is the "Budgets" row.

VERDICT: NOT CONVERGED
