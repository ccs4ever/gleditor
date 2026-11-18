# Round 3 critique: Technical Writer (vagent-type-system-rationalization.md)

Paths below are relative to the repo root
(`/data/git/gleditor-restore/.worktrees/metacircular-compiler`). Reviewed the document at HEAD
`0e81701a` (564 lines; unchanged since `fe443fef`). Tally: 0 BLOCKING, 0 MAJOR, 3 MINOR.

Verification performed: ~60 `file:line` citations re-verified against the worktree, weighted to
new/changed content (Phase-1 items 13–16, the §2.4B/C/D/E rewrites, and every §7.4 ruling cite);
internal cross-reference audit (§2.4 group letters, Phase-1 numbering, Q1–Q9 back-references);
format gates re-run with the real CI flags on the document and every review file.

## Status of previous BLOCKING/MAJOR findings (Rounds 2+ only)

- **R2.1 (`ZigzagError` "zero doc presence" false)**: RESOLVED — §2.4C (lines 104–106) now reads
  "absent from the user guide but spelled in spec §10.4 (`vagent-agent-language.md:2158`) and
  throughout the missing-features P27 `std:zigzag` `Result` proposal — designed-deferred, not
  undocumented"; §2.4B (lines 90–94) carries the same reclassification with the `read_file`/
  `read_stdin` consumers (`vagent-agent-language.md:2120-2121`, verified). §7.2 item 5 (lines
  351–359) and §7.4-Q3 are consistent: "stay spellable as type names per spec §10.4 (unspellable
  would create spec/code divergence)."
- **R2.2 (comparison typing double-classified deliberate + contested)**: RESOLVED — §2.4E (line 160)
  is "resolved in R2, deliberate" with corrected evidence (`compiler.cpp:3274-3279` verified:
  `gate(matches, copy(output, rightValue, continuation), cells_->fail)`); the §7.2 deliberate list
  (lines 421–425) carries the same corrected evidence and no contested status remains anywhere;
  §7.4-Q7 records the keep-and-document ruling.

Round-2 MINORs: MINOR-1 (citation imprecision) RESOLVED — `|`→`checker.cpp:2471-2493`, promote→
`1245-1248`, comparisons→`2497-2512` all verified exact. MINOR-3 (undefined terms) RESOLVED — "Stage
6" glossed with pointer (lines 243, 453–454), "G21" fully replaced by "the self-host drift gate"
(lines 460–461, 511–512), SARL glossed (line 312), `⊋` no longer appears, "spec §1 status table"
(line 513), `StagedDriver` glossed (lines 278–279). MINOR-4 (wording) RESOLVED — "Parameterized"
(line 45), "No occurrences found in the tree" (line 82), "an `any` type" (line 16), "items
adjudicated as bugs (candidates: …)" (lines 249–250), "unspellable as type names in source" (line
49), deep structural `==` (lines 362–364). MINOR-5 (mdformat gate) RESOLVED — §2.1's grammar is
fenced `text` (lines 33–35) and the document passes the real flag set. MINOR-2 (uncited claims)
PARTLY — `compatible()`→`754-788`, literal inference→`2882-2892`, `signaturesEquivalent`→`144-153`,
sentinel mints→`73-76`, `std:meta make_cell`→`1306` all landed; residuals folded into MINOR-2 below.

## BLOCKING

None.

## MAJOR

None.

## MINOR

### 1. (§2.4C line 113) `make_cell` citation sits on the wrong list item

**Problem:** The `Cell` bullet reads "Construction requires `make_cell` (`checker.cpp:1306`),
record/term literals, or `std:meta make_cell(any)`". `checker.cpp:1306` is the **`std:meta`**
block's `make_cell` (`builtin({any}, named("Cell"))`) — i.e., the *third* list item — while the
first `make_cell` most plausibly denotes `zz.make_cell`, which lives at `checker.cpp:1229-1230`
(`builtin({named("Str")}, named("Cell"))` inside the `zigzagCallable` block). As written the cite
attaches to the wrong alternative and leaves `std:meta make_cell(any)` effectively uncited — the
exact placement R2 MINOR-2 asked to fix.

**Evidence:** doc line 113; `checker.cpp:1229-1230`
(`if (name == "make_cell") return builtin({named("Str")}, named("Cell"), false);` under
`std:zigzag`) vs `checker.cpp:1306`
(`if (name == "make_cell") return builtin({any}, named("Cell"), false);` under `std:meta`).

**Fix:** Move `checker.cpp:1306` onto the `std:meta make_cell(any)` item and cite
`checker.cpp:1229-1230` for the first `make_cell` (or write `zz.make_cell` to disambiguate). Cost:
two cite moves; refuses nothing.

### 2. (§2.4F lines 187–188, §2.4G lines 194–196, 203–204) Residual uncited claims

**Problem:** R2 MINOR-2's citation sweep reached §2.2 and part of §2.4 but left these claims bare:
`code"…"` literal → `Code<T>` typing and `cells"…"` → `List<Cell>`/impure-`%` (§2.4F); the
`checker.vagent` 24-vs-29 reserved-name drift and inverted `is_subtype` `Cell` arm (§2.4G); and the
phantom/deferred surfaces list (`tab_end`, `bal`, belief queries, actor-executor integration).
Verified anchors exist for all of them. Adjacent trivial slip: the `kBare` cite
`compiler.cpp:435-441` clips `create`'s closing line — the six map names span 435–442.

**Evidence:** doc lines 187–188, 194–196, 203–204, 141; verified anchors — `cells"…"` → `List<Cell>`
at `checker.cpp:2893-2910` (`return list(named("Cell"))`), `code"…"` → `Code<T>` with diverging-body
`Code<()>` at `checker.cpp:3226-3321` (`info.result = result == bottom ? unit : result`),
`stdlib/checker.vagent` reserved-name/`is_subtype` tables vs `checker.cpp:158-170` (the
`isStdMetaReservedName` 29-name list, now cited in Phase-1 item 8 but not here), `kBare` map literal
at `compiler.cpp:435-442`.

**Fix:** Add the verified `file:line` cites (and widen `435-441`→`435-442`). Cost: a few parenthe-
ticals; refuses nothing.

### 3. (§7.2 lines 457–459) "(T1,T2) tuple syntax unparseable" mis-attributed to the round-trip

**Problem:** The type-as-data bullet claims `typeName()` strings "round-tripped through
`parseTypeString` … lose exactly what an in-language checker needs: `<…>` sentinels misparsing …,
`(T1,T2)` tuple syntax unparseable, `<unknown>`/`<bottom>` unspellable". The middle item does not
survive the stated round-trip: `typeName()` renders `Tuple` through the generic `name<args>` path
(`ast.hpp:21-34` — only `List` gets the `[T]` special case), so a tuple round-trips as
`Tuple<Int, Str>` and parses fine. `(T1,T2)` parens are *source* spelling (§2.1 grammar) that
`parseTypeString` indeed cannot parse — but the current producers never emit them: the R1 channel
writes `typeName()` output (`r1_ast.cpp:292, 657, 752`) and reads it back
(`r1_ast.cpp:526, 919, 1000`). The gap is real only if cell-stored type strings may carry raw source
spellings, which the doc does not claim. The ruling is unaffected — the `<…>`-sentinel corruption
(`"<any>"` → `Type{"",{any}}`, verified in `r1_ast.cpp:24-57`) is independently disqualifying.

**Evidence:** doc lines 457–459; `ast.hpp:21-34` (`typeName` generic rendering); `r1_ast.cpp:24-57`
(`parseTypeString` has no paren production — `"(Int, Str)"` falls through to a bogus atomic
`Type{"(Int, Str)"}`); `r1_ast.cpp:292,657,752` (writers use `typeName`).

**Fix:** Qualify the clause — e.g., "`(T1,T2)` source spelling unparseable (harmless while producers
emit `typeName()`, blocking if raw source text ever rides the channel)" — or drop it and let the
sentinel evidence carry the ruling. Cost: one clause; refuses nothing (Q5 stands either way; sarl's
R3 report already concedes the cell-schema ruling on the sentinel evidence).

## Open-question rulings

*§7.4's questions are now ruled; below is the technical-writer verification that each ruling is
correctly reflected in §7.2/§7.3/Phase text and implementable without further specification.*

**Q1 — Spellable `Any`.** Correctly reflected: §7.4-Q1 rules keep-internal/unspellable; Phase-2's
"Spellable `Any`?" bullet (lines 483–486) repeats the ruling with the same rationale; Phase-1 item 7
(duality) defers to it. An implementer can act: unify the internal spelling first, no surface
addition. The ruling correctly notes both spellings are already unspellable in source — verified:
`"<any>"` fails `validateType`'s scalar/arity checks and bare `any` is not a declared type name.

**Q2 — `cast_cell<T>`.** Correctly scoped: deferred to Phase-2 design; if adopted the ruling fixes
`Opt<T>` return (never `#Fail`), Cell→typed direction only, closed `CellValue`-plus-`Cell` codomain,
signatures through the single-sourced table — matching the Phase-2 bullet (lines 478–482)
word-for-word in substance. Implementable as a deferred decision; the bounding question R2 raised is
answered by the closed codomain.

**Q3 — `Result`.** The reconciliation landed cleanly: "spellable but producerless; host-internal
signature use until P26/P27" is now identical across Q3 (lines 528–533), Phase-1 item 5 (lines
351–359), and item 12 (lines 384–390) — "stay spellable as type names per spec §10.4 … admit no
constructors, patterns, or new user signature uses until then." Verified the spec side spells it
(`vagent-agent-language.md:2158`, `2120-2121`) and the designed consumers exist
(`vagent-metacircular-missing-features.md:239-284`). No residual "unspellable" contradiction inside
the document (the looser wording survives only in `r2-disposition.md`'s summary table, which the doc
supersedes explicitly).

**Q4 — `lowerable()`.** Correctly reflected: checker-side predicate single-sourced *with*
`scalarType`, mark/warn not refuse, and the head-only fidelity caveat is recorded in both the
coherence bullet (lines 436–444) and Q4 (lines 534–536) — including the `Opt<CellValue>` example.
Verified `scalarType` is head-only for parameterized types (`compiler.cpp:57-80` returns on the head
name without inspecting arguments). Implementable; the caveat prevents the predicate from
over-promising.

**Q5 — Type-as-data.** Correctly reflected: canonical cell schema (name atom + ordered argument
children on R1 conventions) ruled in both the coherence bullet (lines 453–461) and Q5 (lines
537–539); strings demoted to interim debug encoding. The evidence is verified — `"<any>"` →
`Type{"",{any}}` and `<unknown>`/`<bottom>` unspellable-while-minted are real (`r1_ast.cpp:24-57`,
`checker.cpp:73-76`); only the `(T1,T2)` clause is mis-attributed (MINOR-3) and does not move the
ruling.

**Q6 — `Opt`-peeling.** Correctly reflected: two deliberate rules documented — `for` refuses `Opt`
iterables vs `deliveryTarget` peeling all layers — cited identically in §2.4E (lines 172–173), the
deliberate list (lines 426–427), and Q6 (lines 540–542). Both code sites verified
(`checker.cpp:2986-3000`, `796-813`). Implementable as pure documentation.

**Q7 — Comparison operand typing.** Correctly reflected and now internally consistent: §2.4E
"resolved in R2, deliberate" (line 160), the deliberate-list entry carries corrected evidence
(`compiler.cpp:3274-3279` verified verbatim), and Q7 (lines 543–548) records keep-and-document with
both refused alternatives costed — "infer `Bool`" mistypes the produced value; "refuse in value
position" breaks the `condition()` Bool-gate idiom (`checker.cpp:1899-1904` verified: the
`!allowBareBool … comparison(...)` exemption). The three real defects are Phase-1 items 14–15, not
type changes. No double-classification remains.

**Q8 — `promote` signature.** Correctly reflected and fully verified:
`(Cell, Opt<Int>) → Opt<MicroVersion>` ruled identically in §2.4D (lines 122–126), Phase-1 item 2
(lines 329–338), and Q8 (lines 549–560). All three mismatch tables confirmed
(`checker.cpp:1245-1248`, `compiler.cpp:359`/`447`, `materialize.cpp:536`, host
`vortex_stdlib.cpp:3159-3169` bound `{root, maxOps}` at `6727-6738`); `zigzag::promote` →
`optional<Promoted>` verified (`arena_manifold.hpp:955-956`); the `toInt64(args[1])>0`
unbounded-marshal detail verified (`vortex_stdlib.cpp:3163-3165`); the noneCell-as-int64-budget
hazard is correctly identified (lazily-minted arena index, mint-order-dependent). Doc-sync scope
(spec §10.4, guide incl. the verified stale four-arg `docs/vagent-user-guide.md:1884`, `Ok(?ver)`
examples `vagent-agent-language.md:3510,3523`) is complete and consistent.

**Q9 — `let`-promotion.** Correctly reflected: verify-before-assuming ruling identical in Phase-1
item 16 (lines 410–417) and Q9 (lines 561–564). Both halves of the evidence verified —
`compatible()`'s `T → Opt<T>` lift and the guide's documented claim
(`docs/vagent-user-guide.md:328-331` verified) vs the `Let` arm's `requireSame`
(`compiler.cpp:1226-1231` verified); the payload-identity pre-answer (`vortex_stdlib.cpp:3361-3381`
`#OPT_*` ops) is cited with the honest `noneCell`-collision caveat. The ruling covers both branches
(relax `requireSame` or remove lift + guide claim) without presuming the representation answer —
implementable as a Phase-1 verification task.

VERDICT: CONVERGED
