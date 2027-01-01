# Round 3 critique: Goal-Directed PL Expert — Icon/Vicon (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root (`.worktrees/metacircular-compiler`). Plan line numbers
cite `design/vagent-stdlib-refactoring-plan.md` (546 lines, revised).
Tally: 0 BLOCKING, 0 MAJOR, 3 MINOR (2 carried open from R2, 1 new).

Re-verified this round: the R2 MAJOR is resolved in Appendix A (the §3.4 deliverable, now a real
`## Appendix A — Canonical vocabulary contract` section at plan:524); all R2 MINORs re-checked
against the revision; other lanes' MAJORs touching goal semantics (§6a/§6b rewrite, `== false`
trap, Track-B `Some(?code)` sketch, phantom-`§3.4`→Appendix-A repoint, invented-tag rows)
spot-verified as correctly carried — details under "carry-over status" below.

## Status of previous BLOCKING/MAJOR findings (Rounds 2+ only)

- R2.1 (`find`/`upto` result cardinality unrecorded — first-result-only, not Icon generators):
  **RESOLVED.** Appendix A "scan semantics" row (plan:536) now reads "**`find`/`upto` are
  first-result-only, NOT Icon's resumable generators** — single result, no re-choice opcode (vs
  `std:goal/to`'s `#GOAL_TO_RECHOICE`); `upto` used once bounded (`lexer.vagent:185`), `find`
  nowhere", oracle'd to `vortex_vm.cpp:1435–1555` + `vortex_stdlib.cpp:5064–5067` — cites
  re-verified (`ScanUpto` at `vortex_vm.cpp:1435`, `ScanFind` at `:1516`; `lexer.vagent:185` is
  the bounded `rest ? (tab(upto("\n")) | "")`). The "Semantic caveats" paragraph (plan:543–544)
  repeats "`find`/`upto` non-generator semantics" as input to any future `std:chars`/`std:scan`
  design — the "known-divergence, deferred" posture the fix allowed (no `U-<k>` filed; the
  deferred-generators note lives in `r2-disposition.md:134`). The divergence is now in the
  canonical record before it can be inherited wrongly. One nit, not a finding: the §2 `?` bullet
  (plan:90–101) lists `find`/`upto` among operands without repeating the cardinality caveat —
  acceptable since Appendix A is the designated single home; `vagent-language-harmonization.md:377`'s
  loose "generators … create backtracking choice points" claim is likewise unannotated (my fix
  made annotation optional; the canonical record now states the truth).

## MINOR carry-over status (R2 MINORs re-checked against the revision)

- R2.M1 (`in_class` pure-goal spelling + `&pos=1` precondition + linear-`Str`-charset cost):
  **OPEN** — see MINOR-1 below. The `r2-disposition.md:128–130` group claims these were "recorded
  in Appendix A"; they are not present in the document.
- R2.M2 (`scan_class` `| ""` total-vs-failing variant): **OPEN** — see MINOR-2 below. Same
  disposition claim; absent.
- R2.M3 (`is_keyword` `|`→`match` rationale + 69-word oracle): **RESOLVED** — §5 row (plan:282)
  marks it stale against `token.cpp:9–79` (Appendix A); §6 (plan:412–414) states the real reason
  ("30-way goal-alternation spins ~30 choice points; `match` StrLit arms is the Tier-2-clean,
  zero-cell, real-`Bool` version") and mandates arm reconciliation against the 69-word
  `isReservedWord` oracle; Appendix A keywords row (plan:534) names the oracle. Oracle re-verified:
  `token.cpp:9–79` contains exactly 69 word literals. The explicit "`|`'s choice points are cut at
  the `if` boundary anyway" equivalence isn't spelled out, but the substance (choice-point cost →
  zero-cell `match`) is present — sufficient for MINOR.
- R2.M4 (`== false`/`bool_not`/value-position audit): **RESOLVED** — §6a (plan:342–349) now
  states the `== false` trap, requires the audit to cover **producer-side** `== false`/`!= true`
  *and* caller positions, and enumerates the goal-vs-value flip list (`let`/arg/`return`/
  match-scrutinee/`emit`/`and`/`or`/contracts); P3 gate (plan:463) carries "caller + producer
  `== false`/`!= true` audit; post-conversion 'total Bool' contract written". The two live broken
  defs re-verified in place: `should_trigger_restoration` (`mind.vagent:286–288`,
  `evaluate_maintain_condition(...) == false`) and `arbitrate_scored_candidate`
  (`arbitration.vagent:122`, `is_plan_tried(tried_mask, plan_id) == false` inside the `&` chain
  feeding `== true`). `bool_not`/`not` aren't literally enumerated in the audit clause but are
  covered by the position lists — acceptable.
- R2.M5 (`pos` arity / dead 1-arg lowering): **RESOLVED** — Appendix A caveats (plan:544–545)
  record "`pos` 1-arg lowering is checker-unreachable dead code (`checker.cpp:1123` 0-arity vs
  `compiler.cpp:4264–4277`)"; the scan-builtins row (plan:535) keeps `subject`/`pos`/`scan` as the
  real `std:goal` exports.
- R2.M6 (`operator_precedence` `0`-sentinel → `Opt<Int>`): **RESOLVED** — Appendix A caveats
  (plan:545–546): "`operator_precedence` `0`-sentinel could be `Opt<Int>` under P32".

## BLOCKING

None.

## MAJOR

None.

## MINOR

### 1. (§3 item 1 plan:161–171 / Appendix A plan:538) `in_class` caveats still absent — `&pos=1` precondition, linear-`Str` charset, goal-algebra alternative (carried from R2.M1)

**Problem:** Unchanged from R2: the canonical `in_class(c: Str, set: Str): Bool` is now fixed
(plan:167–169, correct `if c ? any(set) then true else false` shape), but Appendix A — the
designated canonical contract — still records none of the three caveats: (a) `in_class` tests only
`&pos = 1` (`ScanAny` reads `subj[curPos-1]`, `vortex_vm.cpp:1495–1506`), so a multi-char `c`
silently tests position 1 — the single-char precondition belongs in the vocabulary; (b) `set: Str`
is a *linearly searched* charset (`charset.find(ch)` per test, `vortex_vm.cpp:1505`), not an Icon
`cset` — for the 63-char ident sets that's ≤63 comparisons per character lexed, and it is the
motivation for U-2's `char_in_set` taking a real set-typed argument rather than another `Str`
(§4 Track C, plan:246–249, still specs `Str,Str→Bool` with no cost note); (c) the pure-goal
spelling `c ? any(set) & true | false` (groups as `c ? ((any(set) & true) | false)` since `?` is
level 2, looser than `|`/`&` — `parser.cpp:60–71`) was to be footnoted as considered-not-required.

**Evidence:** Appendix A "char classes" row (plan:538) covers only the
`is_whitespace`/`is_space` divergence and the `#`-comment fact; the semantic-caveats paragraph
(plan:543–546) omits `in_class` entirely; `r2-disposition.md:128–130` lists these as
"recorded in Appendix A (ACCEPTED)" — they are not in the document.

**Fix:** One line in the Appendix A char-classes row or caveats paragraph when P4 generates it:
"`in_class`/`scan_class` assume `c` is the single char to test (`any` reads `&pos`=1 only) and
`set` is a `Str` scanned linearly — `char_in_set` (U-2) is the cset-typed end-state; the
`c ? any(set) & true | false` spelling is the goal-algebra alternative to the `if` form."

### 2. (§3 item 1 plan:162 / Appendix A) `scan_class`'s `| ""` total-vs-failing variant still unrecorded (carried from R2.M2)

**Problem:** `scan_class(src, set)` is introduced as the collapse target (plan:162) but its body is
never shown and its failure semantics are unspecified. The shape being collapsed is
`src ? (tab(many(set)) | "")` — *total*: `ScanMany` fails on an empty run (`count == 0` → `failOp`,
`vortex_vm.cpp:1424–1431`), the `|` alternation then produces `""`, and every current caller
distinguishes "no match" via `str_len(result) > 0` afterward (live example: `lexer.vagent:185–186`,
`rest ? (tab(upto("\n")) | "")` then `str_len(line_rest) > 0`). The goal-pure failing variant
`src ? tab(many(set))` is legitimate for callers that want failure-as-control — Appendix A should
record which is canonical and why, since it converts goal-failure into a value (the
"Boolean-test-in-disguise" smell this workstream exists to remove).

**Evidence:** No occurrence of the total/failing distinction anywhere in the plan (grep: only
"total Bool" at plan:330/463, unrelated); Appendix A has no `scan_*` semantics row; six
`scan_*` copies + one inline `?`-scan enumerated at plan:150–153 all use the `| ""` form.
`r2-disposition.md:128–130` claims the variant was "recorded in Appendix A" — absent.

**Fix:** Appendix A gains a scan-semantics line: "canonical scanner = `src ? (tab(many(set)) |
"")` (total, `""` on empty run — matches all current callers); `src ? tab(many(set))` is the
failing variant for callers that want failure-as-control. No `.vagent` change required."

### 3. (§Appendix A, plan:539) `precedence` row is a truncated/malformed GFM cell — new this revision

**Problem:** The newly created Appendix A's `precedence` row ends mid-sentence:
`13 levels; `?` scan at level 2 (below \`` — unclosed parenthesis, dangling escaped backtick, cell
content cut off (presumably intended "(below `|`)" — `?` at level 2 is the loosest binary level,
below `|`(3)/`&`(4), per `agent-language.md:1387–1401` and §2 plan:92–93). In-lane because the
`?`-vs-`|` ordering is exactly what makes `c ? any(set) & true | false` group as
`c ? ((any(set) & true) | false)` — the pure-goal Bool spelling from R2.M1.

**Evidence:** `awk 'NR==539'` shows the cell literally terminates `below \`` + padding + `|`;
compare every other Appendix A row, which completes its note.

**Fix:** Complete the cell, e.g. "13 levels; `?` scan at level 2 — loosest binary op, below
`|`(3)/`&`(4) (`agent-language.md:1387–1401`)."

## Verdict rationale

The R2 MAJOR — the only finding that could propagate wrong semantics into a future `std:scan` — is
resolved in the right place: Appendix A's "scan semantics" row plus the semantic-caveats paragraph
record `find`/`upto` as first-result-only, non-generator, oracle-cited, before the vocabulary
becomes canonical. Four of six R2 MINORs verified resolved with re-checked cites (69-word oracle
counted, both `== false` defs confirmed live, `pos` arity and `Opt<Int>` sentinel recorded). The
two still-open MINORs are one-line Appendix-A completeness notes — and Appendix A is explicitly a
P4 deliverable ("generated from C++ oracles," plan:524–528, 464) whose final form is not yet due;
they are non-blocking clarifications by the brief's severity definitions, but the disposition's
claim that they were already recorded is inaccurate and P4 must actually absorb them. The new
truncated-cell MINOR is formatting polish. Nothing in the revision weakens the goal-semantics core:
§6a's `def:Bool`-vs-goal-native criterion, §6b's honest Phase-5 fate table/§7.2 fork, and the
producer+caller `== false` audit all sharpen rather than undermine it. Per the convergence
criterion (0 BLOCKING, 0 MAJOR), this lane converges; the three MINORs are recorded for the P4
Appendix-A generation pass.

VERDICT: CONVERGED
