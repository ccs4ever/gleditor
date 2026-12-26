# Round 4 critique: VAgent Codebase (vagent-type-system-rationalization.md)

Paths below are relative to the repo root. Tally: 0 BLOCKING, 2 MAJOR, 5 MINOR.

Focused round per `r3-disposition.md` §Round-4 scope: verified the R3 folds against HEAD `44a49a69`,
spot-checked every new Phase-1 item-15 cite against the code, and diffed `bca1ad4b..44a49a69` to
isolate what the folds changed. All arity tables, VM `regN` registrations, `#HYPER_*` handlers,
pattern-test emit sites, sentinel/make_cell cites, doc cites (`vagent-agent-language.md:3510,3523`,
`docs/vagent-user-guide.md:1884,328-331`), and the `Opt` payload-identity cite were read directly.

## Status of previous BLOCKING/MAJOR findings (Rounds 2+ only)

- R3.MAJOR-1 (`mapMethod` "has only `has`"): **RESOLVED** — §2.4D lines 149–154 now names the five
  entries (`get`/`set`/`has`/`keys`/`len`, `compiler.cpp:481-490` verified) and the real drift
  (`contains`/`unwrap`/SafeNav via the `Field`-callee requirement, `compiler.cpp:1780-1781`
  verified; checker admits at `checker.cpp:1650,1671-1676,1686-1722` verified).
- R3.MAJOR-2 (hypertime arity drift): **PARTLY** — the five-verb arity list and the VM `regN`
  evidence landed and every cite verifies (`checker.cpp:1186-1210`, `compiler.cpp:373-400`,
  `materialize.cpp:490-502,549-561`, `vortex_stdlib.cpp:8474-8486`), but the fold's two new
  sentences mischaracterize a three-way disagreement and the same VM evidence exposes an
  uncatalogued result-semantics drift — see MAJOR 1 and MAJOR 2.

MINOR folds verified: `StagedDriver` gloss (§5, line 281–282), §2.3 routing notes (lines 68–72,
`compiler.cpp:58-60,78` + `ast.hpp:19` verified), `materialize.cpp:621` `"Range"` site (verified in
`mayBeCellRef`), sentinel mints `checker.cpp:73-76`, `zz.make_cell` `checker.cpp:1229-1230`,
`std:meta make_cell` `checker.cpp:1306`, `isStdMetaReservedName` `checker.cpp:158-170` (29 names
counted), `kBare` cite widened to `435-442` (includes `create`), `apps/vagent/main.cpp` prefix,
`marshal.hpp:94-117` Record/Term recursion, `checker.cpp:2893-2910`/`3226-3321` cells/code cites,
`parser.cpp:1070-1071` `none`, `checker.cpp:2241-2280` CtorPattern. The
`materialize.cpp`-under-"in-language emitters" MINOR is only **partly** folded — see MINOR 1.

## BLOCKING

None.

## MAJOR

### 1. "Spec §10.6 is the oracle" contradicts "both lowering tables are wrong"

**Problem:** The fold records the arity drift correctly but then draws a conclusion its own oracle
refutes. The bullet says the VM `regN` counts match the *checker*, "so both lowering tables are
wrong in both directions," and closes with "Spec §10.6 is the oracle for the intended arities."
Checked against spec §10.6 (`vagent-agent-language.md:2211-2226`), the lowering tables are **right
on arity for three of the five verbs** — `path(from,to)`=2, `head(branch:Str)`=1,
`repoint_head(branch:Str,target)`=2 all match compiler/materialize — while the checker *and* VM are
the side that diverges from spec on those three. `latest` (spec/checker/VM 0, lowering 1) leaves
lowering unambiguously wrong, and `branch` is a three-way split on both arity and result (spec
`branch(v): Str` =1 param→Str vs checker/VM 2→MV vs lowering 3→MV). "Both lowering tables are wrong"
is therefore true only relative to checker+VM, not relative to the oracle the next clause invokes.

Worse, §10.6 does not merely disagree on arity — it specifies a **different API** the VM does not
implement: `path(from,to)` is ancestor-path-*between* two versions while `hyperPath(v)` computes the
ancestor path of one (`vortex_stdlib.cpp:8306-8316`, `mv->path()`); `head(branch)` and
`repoint_head(branch,target)` take branch names the VM ops never read
(`hyperHead()`→`primaryCurrentVersion()`, `hyperRepointHead(v)`→`repointCurrentVersion`,
`:8408-8411`, `:8424-8430`); `branch(v)→Str` vs VM `hyperBranch(v,ord)→MV-str` (`:8391-8396`);
`branch_letters(v:MV)` vs checker/VM `(Int)`; `heads()→Map<Str,MV>` vs `[MV]` list with no branch
keys. Resolving "per spec" is therefore VM semantic work (new operands, new computations), not a
table-consistency fix — and no §7.4 question rules which side is intended (contrast Q8, which
explicitly ruled promote and amended spec §10.4 to match). The doc's own methodology — "the
implementation is truth and the divergence is itself a finding" — plus Q8's spec-amendment precedent
both point away from treating §10.6 as oracle without comment. Phase-1 item 3's mandated test diffs
the C++ tables against each other; it cannot adjudicate spec-vs-implementation.

**Evidence:** doc lines 134–139; `vagent-agent-language.md:2211-2226` (spec signatures) vs
`checker.cpp:1186-1210`, `compiler.cpp:373-400` + `kBare` `448-467`,
`materialize.cpp:490-502,549-561`, `vortex_stdlib.cpp:8473-8488` (regN) and
`:3509-3591`/`:8269-8442` (handlers/impls); doc line 9 ("implementation is truth").

**Fix:** Rewrite the bullet as a four-source matrix (spec §10.6 / checker / compiler+kBare /
materialize / VM regN+handler-reads) per verb; state plainly that §10.6 diverges from the
*implemented* API in arity AND semantics (name `path`'s two-arg vs ancestor-path, the branch-name
params on `head`/`repoint_head`, `branch`'s Str result, `heads`' Map); rule which is truth —
implementation-is-truth implies spec §10.6 needs amending like Q8 amended §10.4, or explicitly scope
the VM work — and extend Phase-1 item 3's consistency test to include VM `regN`/handler arg-counts
and a spec-diff column. Cost: several doc lines plus one item-3 clause; refuses leaving "which table
is wrong" ambiguous when the stated oracle sides with the tables the sentence calls wrong.

### 2. Hypertime bullet omits the none-yield drift — seven verbs typed non-`Opt` produce `none`

**Problem:** The bullet catalogs only checker-vs-compiler `Opt` disagreements
(`parent`/`next`/`jump_ancestor`/`parse`). The same VM evidence it now cites shows a second,
uncatalogued class: verbs whose **checker and compiler signatures agree on a non-`Opt` result**
while the VM op yields the canonical `none` cell. `#HYPER_*` handlers return `std::nullopt`/`{}` on
store-membership or parse failure, and the VM converts empty host-op output to `noneCell`
(`vortex_vm.cpp:2283-2288`). Affected: `lca`→`MicroVersion`, `depth`→`Int`,
`children`→`[MicroVersion]`, `to_str`→`Str`, `latest`→`MicroVersion`, `head`→`MicroVersion`,
`branch`→`MicroVersion` — all non-`Opt` in *both* `checker.cpp` and
`compiler.cpp`/`materialize.cpp`, all none-yielding in the VM (`vortex_stdlib.cpp:3509-3591`, impls
`:8283-8411`). Reachable through the fully checked pipeline: `import std:hypertime (depth)` +
`depth(@x)` on a non-member version binds `noneCell` into an `Int` slot — silent wrong-answer,
exactly §2.4D's remit. Spec §10.6's own prose documents the behavior ("a well-formed name the store
does not hold … yields `none`", "`children` returns `none` when no store is bound",
`vagent-agent-language.md:2232-2238`) while its signatures type the same verbs non-`Opt` — a
spec-internal contradiction the catalog should record. Adjacent uncatalogued instances in the same
family: `repoint_head` declared `()`/unit (`checker.cpp:1206-1207`, `compiler.cpp:396-397,465`) but
`#HYPER_REPOINT_HEAD` returns a `Bool` payload (`:3580-3582`, `hyperRepointHead`→`bool`
`:8424-8430`); `heads` declared `[MicroVersion]` everywhere vs spec `Map<Str,MicroVersion>` and a VM
list with no branch keys. Phase-1 item 3's table-consistency test cannot catch any of this — every
C++ table agrees; only the VM disagrees.

**Evidence:** doc lines 131–133 (Opt-drift sentence, no none-yield mention); cites above;
`checker.cpp:1183-1210` vs `compiler.cpp:373-400,448-467` vs `materialize.cpp:489-504,548-563` (all
non-`Opt`) vs `vortex_stdlib.cpp:3509-3591` + `vortex_vm.cpp:2283-2288`.

**Fix:** Extend the hypertime bullet (or add a sibling) with the per-verb declared-type vs VM-yield
table — `lca`/`depth`/`children`/`to_str`/`latest`/`head`/`branch` yield `none` under non-`Opt`
declarations, `repoint_head` yields `Bool` under `()`, `heads` yields a keyless list under
`[MicroVersion]` — and note the spec §10.6 prose/signature contradiction. Extend Phase-1 item 3's
consistency test with a VM result-semantics column (or a per-verb `Opt` audit) since diffing only
the C++ tables misses the whole class. Cost: doc lines plus one test-scope clause; refuses shipping
a "consistency test" that passes while typed slots silently receive `none`.

## MINOR

1. **Phase-1 "Emitter `Bool` divergence" item (lines 416–420) still groups `materialize.cpp` under
   "the in-language emitters."** §2.4E was fixed ("in-language (`inlang_emitter.cpp`,
   `expr_emitter.vagent`) and host-side (`materialize.cpp`)", lines 167–169) but the Phase-1 item
   kept the old phrasing: "the in-language emitters produce `Bool` for comparisons
   (`inlang_emitter.cpp:181-202`, …; `expr_emitter.vagent:245-256`;
   `materialize.cpp:215-220, 288-297`)". `materialize.cpp` is the C++ staged-manifest materializer —
   the cite sits inside the "in-language emitters" claim's evidence list. PARTLY fold of my R3
   MINOR-1; reword to match §2.4E's "the emitters — in-language and host-side".
1. **Item 15's "and even `==` fails across provenance" overstates.** `==` on two
   `Scalar::MicroVersion` operands lowers through `#HYPER_CMP`→`resolveMvArg`
   (`compiler.cpp:3263-3273`; `vortex_stdlib.cpp:8255-8267` strips the `@`), which is
   provenance-tolerant — typed MV `==` does *not* fail across `@…`/bare-`str()`. Only the scalar
   `Eq` paths do: `emitPatternTest` (`compiler.cpp:2881`), match guards (`compiler.cpp:3548`), and
   `==` on non-MV-typed operands. Suggest "the scalar `Eq` that non-MV `==` lowers to fails across
   provenance" so the fix isn't read as "MV `==` is broken".
1. **`literals_` canonicalization doesn't cover `@HEAD`/`@head`.** "Canonicalize `literals_` to bare
   `str()` at mint" (line 412) has no static `MicroversionId::str()` for `@HEAD` — it is
   store-dynamic, resolved by `resolveMvArg` at runtime (`vortex_stdlib.cpp:8260-8264`). A
   `match`/refutable-let/guard on `@HEAD` needs a stated rule (runtime-resolve then compare, or
   refuse `@HEAD` in patterns) or the fix reproduces the same never-match bug for that literal.
1. **Sentinel mint cite `checker.cpp:73-76` (line 49) covers four of five sentinels.** It mints
   `<bottom>`/`<unknown>`/`<any>`/`<none>`; `<range>` is minted by `resultType(Scalar::Range)` at
   `compiler.cpp:108-109`. One-clause cite fix in a "verified against code" section.
1. **§2.4D hypertime bullet cites only `compiler.cpp:373-400` for "the compiler"** but the identical
   arity/result drift is duplicated in `kBare` at `compiler.cpp:448-467` (verified entry-for-entry).
   Phase-1 item 3 does name `kBare` as a diff target, so this is citation-completeness only — but
   the bullet's "vs compiler `compiler.cpp:373-400`" reads as one table where two carry the drift.

## Round-4 verification notes (precision items from r3-disposition)

- **Q3 "zero producers" phrasing:** acceptable as written. `read_file`/`read_stdin` are P26 items
  with no checker/compiler signature today (grep: only spec hits at
  `vagent-agent-language.md:2120-2121`); after Q8's `Opt` promote, `Result` literally has zero
  producers, and Q3's "until P26/P27" already bounds the claim. No "user-reachable" qualifier needed
  while the named producers are unimplemented.
- **Q8 budget marshal:** reflected correctly — Phase-1 item 2 (lines 337–339) and Q8 (lines 573–574)
  both state the `none`→non-positive explicit marshal; `toInt64(args[1]) > 0` verified at
  `vortex_stdlib.cpp:3163`, `{root, maxOps}` binding at `:6727-6738`. The `noneCell` mint-order
  rewording (julia's MINOR) is accurate — `noneCell` is an arena `CellRef` index.
- **Q8 canonical form / item-15 fix consistency:** Q8's "bare `MicroversionId::str()` — the `"@…"`
  sigil is source syntax only" (line 566–567) and item 15's "canonicalize `literals_` to bare
  `str()`" (line 412) are mutually consistent and match the VM reality (all `#HYPER_*` outputs and
  `bridgeStoreVersion`/promote return bare `str()` — `vortex_stdlib.cpp:7797, 8037, 8362` verified;
  `tryParseMv` accepts both forms, `:8241-8251`). The `@HEAD` edge is MINOR 3 above.
- **New Phase-1 item-15 cites all verified:** `emitPatternTest` `MicroVersionLiteral` arm
  scalar-`Eq` (`compiler.cpp:2879-2884`), `@…` mint (`compiler.cpp:2106`), bare-`str()` producers
  (`vortex_stdlib.cpp:7797,8037,8362`), pattern-test call sites (`compiler.cpp:3551,3356`),
  match-guard scalar `Lt` (`compiler.cpp:3541-3550`), `boolGate` (`compiler.cpp:654-658`),
  `#HYPER_CMP` path (`compiler.cpp:3263-3273`). The vagent-expert MAJOR fold landed correctly in
  substance; only the `==` overstatement (MINOR 2) and `@HEAD` gap (MINOR 3) need touching.

VERDICT: NOT CONVERGED
