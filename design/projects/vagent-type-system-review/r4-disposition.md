# Round 4 disposition — vagent type-system rationalization

Target: `design/vagent-type-system-rationalization.md` at HEAD `bae2e08a`+ (post-R4 folds). Panel:
the three R3 non-converged critics per `r3-disposition.md` R4 scope. Reports: `r4-<role>.md`.

## Verdicts

| critic          | verdict       | B   | M   | m   |
| --------------- | ------------- | --- | --- | --- |
| vagent-expert   | CONVERGED     | 0   | 0   | 3   |
| julia-expert    | CONVERGED     | 0   | 0   | 5   |
| vagent-codebase | NOT CONVERGED | 0   | 2   | 5   |

Two of three converged. vagent-codebase's two MAJORs are new findings *created by the R3 hypertime
fold itself* — verified against code before disposition; both accepted and folded.

## Accepted and folded

### vagent-codebase MAJOR-1 — "spec §10.6 is the oracle" was wrong; the hypertime disagreement is five-way

Verified: spec §10.6 (`vagent-agent-language.md:2205-2230`) specifies a different API —
`path(from,to)`, `head(branch: Str)`, `repoint_head(branch, target)`, `heads()→Map<Str,MV>`,
`branch(v)→Str` — agreeing with the lowering arities on only 3 of 5 disputed verbs and matching no
site's semantics. There are **five** code declaration sites, not three: checker
(`checker.cpp:1186-1210`), compiler module-call (`compiler.cpp:373-400`), compiler `kBare`
duplicates (`compiler.cpp:448-468` — a sixth signature farm the "≥5 sites" count now covers),
materialize mirrors, and VM `regN` (`vortex_stdlib.cpp:8473-8488`, matching checker arities).
**Folded**: §2.4D rewritten to record the five-site disagreement + divergent spec + "no oracle —
owner ruling required"; Phase-1 item 3 gained the prerequisite (owner ruling on intended hypertime
API) and expanded scope (VM `regN` table + none-yield class).

### vagent-codebase MAJOR-2 — uncatalogued none-yield drift (verified, broader than reported)

Eleven VM handlers return `{}`→`noneCell` (`vortex_stdlib.cpp:3509-3598`). Seven verbs — `lca`,
`depth`, `children`, `to_str`, `latest`, `head`, `branch` — are typed non-`Opt` in *both* checker
and compiler yet yield `none` for non-member versions; spec §10.6's own prose documents the
none-yield while its signatures type non-`Opt` (spec internally inconsistent — no oracle there
either). Additionally verified while folding: `repoint_head`'s handler returns `Bool` under declared
`()` (`vortex_stdlib.cpp:3590-3592`), `parse` yields none correctly under `Opt` in checker+spec but
compiler types it non-`Opt`, and `jump_ancestor`/`parent`/`next` are `Opt` in compiler+spec with
checker the outlier. **Folded**: all recorded in §2.4D and Phase-1 item 3's expanded scope.

### MINORs folded

- `tryParseMv` → `resolveMvArg` for `@HEAD` resolution (`vortex_stdlib.cpp:8256-8266`) — item 15 and
  Q8 (julia).
- ScalarHarness constraint corrected: lacks a `#`-op handler entirely
  (`vagent_compiler_test.cpp:26-62`); `hyperCmp` needs `boundStore_` only for `HEAD` args (julia).
- Q3 clarified: `validateType` keeps admitting `Result` (`checker.cpp:884-885`); builtins bypass it
  via `builtin()` (`checker.cpp:1105`) — "host-internal signature use" means builtin tables only,
  not a de-facto unspellable gate (julia).
- §2.4E defect count retitled: three MV surface-form families + emitter divergence, item numbers
  named (julia).
- `materialize.cpp` relabeled host-side in the Phase-1 emitter item; `<range>` mint-site caveat
  (`checker.cpp:73-76` mints only four sentinels); `kBare` hypertime duplicates cited
  (`compiler.cpp:448-468`) (vagent-codebase).
- `==`-across-provenance overstatement and `@HEAD` canonicalization edge were already folded from
  vagent-expert's R4 minors.

## Concessions recorded

- vagent-expert's R4 second-order check: every MV runtime consumer is provenance-agnostic
  (`strArg`/`resolveMvArg`/`tryParseMv` strip optional `@`; `hyperToStr`/`hyperParse` already emit
  bare `str()`), so literal canonicalization *aligns* with the `to_str` round-trip.
- julia-expert verified the item-15/Q8 text against code including the `44a49a69..HEAD` delta.

## Round 5 scope

vagent-codebase only — verify the five-site hypertime rewrite and none-yield catalog landed
accurately, and that Phase-1 item 3's owner-ruling prerequisite is stated honestly (the panel cannot
pick the API; the owner must). julia-expert and vagent-expert remain CONVERGED; their domains were
touched only by MINOR wording fixes.
