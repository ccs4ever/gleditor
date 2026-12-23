# Round 5 critique: VAgent Codebase (vagent-type-system-rationalization.md)

Paths below are relative to the repo root. Tally: 0 BLOCKING, 0 MAJOR, 5 MINOR.

Focused round per `r4-disposition.md` §Round-5 scope: verified the five-site hypertime rewrite and
the none-yield catalog against HEAD `7207824c` by reading every cited site — checker hypertime block
(`checker.cpp:1182-1211`), compiler module-call (`compiler.cpp:373-400`) and `kBare`
(`compiler.cpp:448-468`), materialize `kStdCalls`/`kModuleCalls`
(`materialize.cpp:489-504,548-563`), VM `regN` (`vortex_stdlib.cpp:8473-8488`), all sixteen
`#HYPER_*` dispatch handlers (`vortex_stdlib.cpp:3502-3599`), every `hyper*` impl (`:8269-8442`),
spec §10.6 (`vagent-agent-language.md:2205-2238`), `resolveMvArg`/`tryParseMv` (`:8241-8267`),
`validateType`'s `Result` arm (`checker.cpp:880-885`), `builtin()` (`checker.cpp:1105`), and
`ScalarHarness` (`vagent_compiler_test.cpp:26-62`). Working tree clean; doc is at HEAD.

## Status of previous BLOCKING/MAJOR findings (Rounds 2+ only)

- R4.MAJOR-1 ("spec §10.6 is the oracle" contradiction): **RESOLVED** — §2.4D (doc lines 132-140)
  now records all five declaration sites, spec §10.6's divergent API, the accurate "3 of 5 disputed
  verbs" arity count, "matching no site's semantics" for the listed verbs, and "There is no oracle:
  an owner ruling must pick the intended API"; Phase-1 item 3 (lines 357-359) carries the
  prerequisite honestly — "the consistency test cannot adjudicate semantics." Verified the arity
  math myself: spec agrees with lowering on `path`(2), `head`(1), `repoint_head`(2); sides with
  checker/regN on `latest`(0); is unique on `branch`(1) — exactly 3 of 5. `regN` arities match the
  checker on all 16 verbs (`vortex_stdlib.cpp:8473-8488` vs `checker.cpp:1183-1210`), as claimed.
- R4.MAJOR-2 (uncatalogued none-yield drift): **RESOLVED** — the seven-verb list is exactly right:
  `lca`, `depth`, `children`, `to_str`, `latest`, `head`, `branch` are non-`Opt` in *both* checker
  (`checker.cpp:1183-1208`) and all three lowering tables, and each handler returns `{}`
  (`vortex_stdlib.cpp:3509-3598`). The eleven-handler count checks out (the other five `#HYPER_*`
  ops — `path`, `is_ancestor_of`, `branch_letters`, `heads` — never return `{}`; `repoint_head`
  returns `Bool`; `#HYPER_CMP` is the comparison op, not a module verb). `repoint_head`→`Bool` under
  `()` verified (`:3580-3582` → `hyperRepointHead`→`bool` `:8424-8430`), `heads` `List`-in-code vs
  `Map`-in-spec verified, spec's prose/signature contradiction verified
  (`vagent-agent-language.md:2232-2238` documents none-yield for `lca`/`depth`/`children` while
  signatures type them non-`Opt`). One cite slip and two loose quantifiers — MINORs 1, 4, 5 below;
  substance is correct.

MINOR folds verified: `resolveMvArg` cite (`vortex_stdlib.cpp:8256-8266` — function spans 8255-8267,
HEAD resolution at 8262-8264 needs `boundStore_` only for `@HEAD`/`@head`, matching the doc's
claim), `ScalarHarness` lacks a `#`-op handler (`vagent_compiler_test.cpp:26-57`; `HostHarness` at
63+ carries it), `validateType` keeps admitting `Result` (`checker.cpp:884-885`) with builtins
bypassing via `builtin()` (`:1105`), sentinel mint cite now correctly scopes four sentinels
(`checker.cpp:73-76`), `materialize.cpp` relabeled host-side in the emitter item,
`tryParseMv`→`resolveMvArg` rename is correct (resolveMvArg is the HEAD-aware wrapper over
tryParseMv). One fold introduced an off-by-one — MINOR 2.

## BLOCKING

None.

## MAJOR

None.

## MINOR

1. **`repoint_head` cite points at `#HYPER_PARSE`'s tail** (doc line 147). The bullet cites
   `vortex_stdlib.cpp:3590-3592` for "VM handler returns `Bool` under a declared `()`", but
   `#HYPER_REPOINT_HEAD` is at `vortex_stdlib.cpp:3580-3582`
   (`return {hyperRepointHead(strArg(0))};`); 3590-3592 is `#HYPER_PARSE`'s
   `if (res) return {*res}; return {};`. The claim is true — only the line numbers are wrong
   (propagated from `r4-disposition.md`'s parenthetical). Fix: cite `3580-3582`.
1. **§2.4E's new item numbers are off by one** (doc lines 175-177). "(item 15)" for the three MV
   surface-form families and "(item 16)" for the emitter `Bool` divergence — the rendered Phase-1
   bug list numbers the MV item **14** (`MicroVersion surface-form defects`, line 414) and the
   emitter item **15** (`Emitter Bool divergence`, line 436); `let`-promotion is 16. Both
   cross-references were added by the R4 retitle fold. Fix: "(item 14)" and "(item 15)".
1. **"store-aware vs name-arithmetic" misframes the owner ruling** (doc line 358). The prerequisite
   parenthetical — "spec §10.6's store-aware surface vs the implemented name-arithmetic one" — gets
   the axis wrong: the *implemented* hypertime surface is itself store-aware for the membership
   verbs (`hyperLca`/`hyperDepth`/`hyperJumpAncestor`/`hyperChildren`/`hyperLatest`/`hyperHead` all
   gate on `boundStore_`/`indexOf`,
   `vortex_stdlib.cpp:8293-8296,8331-8333,8347-8349,8378-8380,8404-8409`), agreeing with spec
   §10.6's membership split. The real ruling axis is API *shape*: branch-name parameters
   (`head(branch)`/`repoint_head(branch,target)`/`heads→Map`), `path(from,to)` vs `path(v)`,
   `branch→Str` vs `MV`, and the `Opt`-result disagreements — none of which is store-awareness. The
   operative clause ("owner ruling … consistency test cannot adjudicate") is honest and correct;
   only the gloss could mislead the ruling's framing. §2.4D's matrix right above carries the
   accurate evidence, so this is wording, not direction. Fix: reword to e.g. "spec §10.6's
   branch-name/path-between API vs the implemented single-head surface (§2.4D's five-site matrix)".
1. **Cite ranges clip the hypertime blocks' edges** (doc lines 132-136). `checker.cpp:1186-1210`
   excludes `lca` (1183-1185); `materialize.cpp:490-502,549-561` excludes `lca`/`to_str`/`parse` in
   both tables (the blocks run 489-504 and 548-563); spec cite `2205-2230` excludes the none-yield
   prose at `vagent-agent-language.md:2232-2238` that the same bullet's "spec §10.6's own prose"
   claim relies on. All pre-existing ranges carried through the rewrite; each still lands inside the
   right block so the references resolve, but a "verified against code" inventory should cite whole
   blocks. Fix: `1183-1211`, `489-504,548-563`, `2205-2238`.
1. **Two loose quantifiers in the new hypertime sentences** (doc lines 138, 143). "matching no
   site's semantics" reads as a blanket claim about §10.6, but spec *does* match checker semantics
   on `lca`/`is_ancestor_of`/`depth`/`children`/`latest`/`to_str`/`parse` — scope it to the five
   listed divergent verbs ("matching no site's semantics on those verbs"). And "return
   `{}`→`noneCell` for non-member versions" covers only the membership subset — `latest`/`head`
   yield none with *no bound store* (`:8404-8409`), `to_str`/`branch` on parse/ordinal failure
   (`:3583-3591`, `hyperBranch` ordinal≤0 at `:8394`). Fix: "for absent stores, non-member versions,
   or invalid arguments".

## Round-5 verification notes

- **Owner-ruling prerequisite is honest.** Phase-1 item 3 does not let the panel or the consistency
  test pick the hypertime API: "Prerequisite: an owner ruling on the intended hypertime API … — the
  consistency test cannot adjudicate semantics" (lines 357-359), and the test scope is explicitly
  downstream of the ruling ("diffs **all** the tables — module-call, `kBare`, `mapMethod`,
  materialize mirrors, VM `regN`, and declared-types-vs-none-yield"). This is the correct posture —
  §2.4D now supplies the owner the full five-site-plus-spec matrix to rule against.
- **No new contradictions from the folds.** The rewritten §2.4D hypertime bullet is internally
  consistent with Phase-1 item 3's expanded scope (same five sites, same eleven/seven/Bool-under-()
  counts), the "no oracle" claim is not contradicted anywhere else in the doc (grep: `oracle`,
  `10.6`, `regN`, `noneCell` all cohere), and the Q8 promote ruling is untouched and unaffected —
  hypertime has no §7.4 question, which is exactly why the prerequisite routes to the owner rather
  than the panel.
- **`parse`/`jump_ancestor`/`parent`/`next` correctly excluded from the seven.** They none-yield
  too, but each is already catalogued by the bidirectional `Opt`-drift sentence (compiler+spec say
  `Opt`, checker the outlier for parent/next/jump_ancestor; checker+spec say `Opt`, compiler
  non-`Opt` for parse) — fixing those tables to `Opt` covers their none-yield. The taxonomy
  (Opt-disagreement vs agreed-non-`Opt`-yet-none) is coherent.
- **`heads` List-vs-Map and `repoint_head` Bool-under-`()` are catalogued once, accurately** — no
  double-counting against the arity-disagreement verbs (`heads`/`repoint_head` arity drift is in the
  five-site matrix; the result-type drifts are the third class). No carve-out missed in this family.

VERDICT: CONVERGED
