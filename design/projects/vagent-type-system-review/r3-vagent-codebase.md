# Round 3 critique: VAgent Codebase (vagent-type-system-rationalization.md)

Paths below are relative to the repo root. Tally: 0 BLOCKING, 2 MAJOR, 5 MINOR.

Verification was against commit `bca1ad4b` (the R2-revision commit). Every new Phase-1 citation was
checked against the code; the R2-disposition folds were checked against the doc text.

## Status of previous BLOCKING/MAJOR findings (Rounds 2+ only)

- R2.MAJOR-1 (coverage asymmetry misses `std:map` and method-surface drift): **PARTLY** — the
  `std:map` half landed correctly and completely (§2.4D lines 128–136, Phase-1 item 4, all cites
  verified: `compiler.cpp:343-352`, `435-441`, `materialize.cpp:524-529`, whitelist
  `checker.cpp:3764-3768`, `frontend.cpp:41`, `staged_driver.cpp:21-38`,
  `vagent_executor_test.cpp:14943-14996`). The method-surface half was catalogued but with a false
  table-content claim — see MAJOR 1 — and the hypertime extension added in the same revision still
  misses an arity-mismatch cluster — see MAJOR 2.
- R2.MINOR-1 (`ZigzagError` "zero doc presence"): RESOLVED — §2.4C now reads "absent from the user
  guide but spelled in spec §10.4 … designed-deferred"; spec cite `vagent-agent-language.md:2158`
  and P27 `vagent-metacircular-missing-features.md:239-284` both verified.
- R2.MINOR-2 (`deferredMapValueCategory` uncatalogued): RESOLVED — §2.4C lines 102–105 with
  `checker.cpp:835-849`/`887-897` verified, plus the Phase-2 `Cell`-map note.
- R2.MINOR-3 (`<range>` undercounted): RESOLVED — Phase-1 item 10 now names `compiler.cpp:77`,
  `108-109`, `613`, `2719`, `checker.cpp:~2991`; all verified (a marginal `materialize.cpp:621`
  `"Range"` string site is noted as new MINOR 4).
- R2.MINOR-4 (event-name guard sibling hole): RESOLVED — Phase-1 item 8 covers it with verified
  cites (`checker.cpp:720-723` 15-name list incl. `EffectDone`; declaration guard `~3803-3811` omits
  it — confirmed `EffectDone` absent from the require chain at 3804–3810).
- R2.MINOR-5 (`let`-promotion had no ruling slot): RESOLVED — Phase-1 item 15 + §7.4-Q9;
  `compatible()` `T→Opt<T>` lift (`checker.cpp:758-762`), guide claim
  (`docs/vagent-user-guide.md:328-331`), and `Let` `requireSame` (`compiler.cpp:1225-1231`) all
  verified.

All other R2 dispositions verified as landed: Theme A rewrite (§2.4E, deliberate list, Q7), Theme B
reclassification (§2.4C, opaque-tenants item), Theme D carve-outs (Phase-1 item 8: `record Result`
shadow `checker.cpp:860-863` + `vagent_checker_test.cpp:1964-1972` verified; `Option`/`Tuple`
decisions explicit), and the MINOR folds (citations `1245-1248`/`2471-2493`/`2497-2512`, `<range>`
sites, `parseTypeString` defects, D4a-ungated, D4b payloads clause, all glosses except
`StagedDriver` — MINOR 2).

## BLOCKING

None.

## MAJOR

### 1. (§2.4D, line ~139) "mapMethod table has only `has`" is false — it has five entries

**Problem:** The method-surface drift bullet asserts "the compiler's `mapMethod` table has only
`has` (`compiler.cpp:481-490`)". The table at those lines contains **five** entries — `get`, `set`,
`has`, `keys`, `len` — mirrored by `materialize.cpp:455-459` `kMapMethods` (same five). The claim
originated in my own R2 report and was repeated verbatim by the r2-disposition into the revised doc;
it is verifiably false at the cited lines (and was false at R2 time — the table has had five entries
since `04b60819`).

The real drift is narrower than stated: the checker admits `get`/`set`/`contains`/`has`/
`keys`/`len` for maps (`checker.cpp:1630-1668`) plus `opt.unwrap` (`1671-1676`) and the SafeNav
forms (`1686-1720`); the compiler covers all of those **except** `contains` (`mapMethod` lacks it),
`unwrap` (no Opt-method arm exists anywhere in `compiler.cpp` — `unwrap` appears only as the `?`/`!`
postfix operators at `compiler.cpp:999-1032`), and every SafeNav form (the call arm requires
`callee.kind == ExprKind::Field`, `compiler.cpp:1780-1781`, so `m?.get`/`opt?.unwrap` can never
reach `mapMethod`). As written, the sentence also implies `get`/`set`/`keys`/`len` drift — they
lower correctly.

**Evidence:** doc line ~139; `compiler.cpp:482-489` (five `kMethods` entries);
`materialize.cpp:455-459`; `checker.cpp:1630-1668`, `1671-1676`, `1686-1720`;
`compiler.cpp:1780-1781`, `1810-1813` (fall-through refuse → `emitDeclHead` stub,
`decls.cpp:250-265`).

**Fix:** Reword to state the actual asymmetry, e.g.: "the compiler's `mapMethod` table covers
`get`/`set`/`has`/`keys`/`len` but not `contains` (`compiler.cpp:481-490`), has no `Opt.unwrap` arm,
and its call arm requires a `Field` callee (`compiler.cpp:1780-1790`), so `contains`, `unwrap`, and
every SafeNav method call pass check, refuse at lowering, and land in `emitDeclHead`'s stub." Cost:
one clause; refuses leaving a false table claim in a section headed "verified against code." The
Phase-1 fix (items 1 and 3's all-tables consistency test) is unaffected.

### 2. (§2.4D, lines ~125-127) Hypertime drift misses a five-verb arity-mismatch cluster

**Problem:** The revision added the hypertime *result-type* drift (`parent`/`next`/ `jump_ancestor`
non-`Opt` vs `Opt`; `parse` `Opt` vs non-`Opt` — verified accurate: `checker.cpp:1192-1210` vs
`compiler.cpp:379-399`) but the same table family contains a second, uncatalogued drift class:
**arity mismatches on five verbs**, in both lowering tables at once.
`ModuleCall::arity`/`ModuleCallSpec::arity` is compared directly against user argument count
(`compiler.cpp:1762-1766`, `1702-1707`; `emitHostCall` binds only user operands,
`compiler.cpp:2747-2764`), and the checker enforces exact arity (`checker.cpp:1479-1482`). Comparing
the three sources:

| verb           | checker params                      | compiler/materialize arity                                | VM `regN` inputs                    |
| -------------- | ----------------------------------- | --------------------------------------------------------- | ----------------------------------- |
| `path`         | 1 (`{MV}`, `checker.cpp:1186-1187`) | **2** (`compiler.cpp:374-375`; `materialize.cpp:490,549`) | reg1 = 1 (`vortex_stdlib.cpp:8474`) |
| `branch`       | 2 (`{MV,Int}`, `1199-1201`)         | **3** (`compiler.cpp:387-388`; `materialize.cpp:497,556`) | reg2 = 2 (`:8481`)                  |
| `latest`       | 0 (`1203-1204`)                     | **1** (`compiler.cpp:391-392`; `materialize.cpp:499,558`) | reg0 = 0 (`:8483`)                  |
| `head`         | 0 (`1203-1204`)                     | **1** (`compiler.cpp:393-394`; `materialize.cpp:500,559`) | reg0 = 0 (`:8484`)                  |
| `repoint_head` | 1 (`{MV}`, `1206-1207`)             | **2** (`compiler.cpp:396-397`; `materialize.cpp:502,561`) | reg1 = 1 (`:8486`)                  |

The VM operand counts match the **checker**, so the lowering tables are the wrong side. Every one of
these verbs is uncallable through the checked pipeline in *both* directions — worse than the
catalogued one-directional drifts: `path(mv)` check-passes then compile-refuses
(`"takes 2 argument(s)"`), while `path(mv, x)` check-refuses (`"wrong number of call arguments"`)
though it would lower. This is the `promote`-class mismatch, previously uncatalogued, in the same
"table family" the revision claimed to extend. The verbs are never exercised — the only hypertime
uses in tests are `depth` (`vagent_executor_test.cpp:14946`) and a checker-only
`parent`/`is_ancestor_of`/`depth` test (`vagent_checker_test.cpp:2095-2099`) — consistent with
phantom surface.

**Evidence:** cites above; `compiler.cpp:1762-1766` arity check; `checker.cpp:1479-1482` exact-count
check; `vortex_stdlib.cpp:8444-8488` regN registrations vs `3509-3591` op handlers (`#HYPER_PATH`
reads only `strArg(0)`, `#HYPER_LATEST`/`#HYPER_HEAD` read no args, `#HYPER_REPOINT_HEAD` reads
`strArg(0)`).

**Fix:** Extend the §2.4D hypertime bullet (and Phase-1 item 3's instance list) with the five arity
mismatches — "`path`/`branch`/`latest`/`head`/`repoint_head` declare lowering arity one greater than
both the checker signature and the VM operand count, making them uncallable in either direction."
Phase-1 item 3's mandated all-tables consistency test already covers the fix; the catalog just needs
to record the evidence. Cost: doc lines; refuses repeating the R2 completeness gap in the very table
family R2 added.

## MINOR

1. **§7.2 Phase-1 item 14 (line ~383)** groups `materialize.cpp:215-220, 288-297` under "the
   in-language emitters." `materialize.cpp` is the C++ staged-manifest materializer, not an
   in-language emitter; the divergence claim itself is verified (it binds the comparison opcode's
   `Bool` output directly, `materialize.cpp:283-297`, with no operand-yield gate). Reword to "the
   other emitters" or name the three paths.
1. **`StagedDriver` gloss did not land.** r2-disposition Theme E lists it among the undefined-term
   glosses, but §5 line ~268 still says "the `StagedDriver` migration seam" with no explanation
   anywhere in the doc (grep: single occurrence).
1. **§2.3 bare-scalar enumeration (line ~63)** lists `<any>` but not the compiler's second spelling
   `any` — `scalarType` accepts both (`compiler.cpp:78`), a duality §2.4A documents two paragraphs
   later. Also `List<Cell>`→`Scalar::CellList` routing (`compiler.cpp:58-60`) precedes the
   parameterized-head rule; §2.4G covers it, but §2.3's "admits only … parameterized heads plus bare
   scalars" reads as exhaustive.
1. **Phase-1 item 10's "every dead arm"** misses `materialize.cpp:621` (`t != "Range"` in
   `mayBeCellRef`) — a `<range>`-adjacent dead site; likely unreachable since `resultType` mints
   `"<range>"` (`compiler.cpp:109`), but the enumeration claims completeness. (The
   `checker.cpp:2553` hit is comment-only — correctly excluded.)
1. **Disposition-requested citations still absent:** sentinel mints (`checker.cpp:73-76`),
   `std:meta make_cell` (`checker.cpp:1306` — claim verified: `{any} → Cell`), and
   `isStdMetaReservedName` (`checker.cpp:158-170` — 29 names counted, matching findings.md) remain
   uncited in §2.2/§2.4C/§2.4G/Phase-1 item 9. Claims are accurate; cites are not.

## Open-question rulings

**Q8 (`promote`) — concur with the consensus `(Cell, Opt<Int>) → Opt<MicroVersion>`**, with one
implementation note the doc already half-records: the host boundary reads `toInt64(args[1]) > 0` for
the budget (`vortex_stdlib.cpp:3161-3164`), so the `Opt<Int>` marshal must encode `none` as a
non-positive value explicitly — a raw `noneCell` ref reads as a huge positive `maxOps`. Phase-1 item
2's warning covers this; Q9's runtime-representation verification should confirm `Some(Int)`
marshals as the bare int before the signature work assumes it. My R1 `(Cell,Int)`+`#Fail`
alternative is correctly recorded as refused (routine absence is not a contract violation).

**Q9 (`let`-promotion) — the verify-first ruling is correct.** `compatible()` admits `T→Opt<T>`
(`checker.cpp:758-762`) and the `Let` arm `requireSame`s scalar heads (`compiler.cpp:1225-1231`), so
`let x: Opt<Int> = 1` is check-pass/compile-refuse today. Whether `Opt<Int>`'s runtime rep admits
bare-`T` is genuinely unverified — `Some`/`none` constructor expressions don't even exist yet
(Phase-1 item 12), so there is no in-language way to produce the `Some` side to test against.
Sequence: item 12 lands `Some(v)`/`none`, then Q9's verification, then relax-or-remove. The doc's
ordering already implies this; making it explicit would help.

VERDICT: NOT CONVERGED
