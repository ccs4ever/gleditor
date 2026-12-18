# Round 3 disposition — stdlib refactoring plan

Twelve critics re-verified the Round-2 revision: the seven standard personas plus the five-agent
goal-directed-programming team. **11 CONVERGED** (writer, vortex, architect, ergo, zigzag,
harmonization, and all five goal critics). **codebase: NOT CONVERGED** — 0 BLOCKING, 1 MAJOR, 8
MINOR. Aggregate across the round: **0 BLOCKING, 1 MAJOR, ~40 MINOR** (MINORs repeated across
critics; the unique set is smaller).

Every surviving BLOCKING/MAJOR was verified against `file:line` before ruling. MINORs are
dispositioned in groups; none independently blocks convergence.

## MAJOR findings — all ACCEPTED

### M-A. `plan` placement wrong — top-level *and* member, same as `goal` (§2, codebase only)

**Verified:** `parser.cpp:853–856` is a single `if (word("goal") || word("plan"))` branch that fails
only for `Context::Skill`/`Context::Capacity`; `Context` is
`{Top, Agent, Behavior, Skill, Capacity}` (`parser.hpp:44`), and the branch returns at `:856` before
the top-level-only gate at `parser.cpp:896`. The checker resolves a top-level plan's target through
`global(name)` (`checker.cpp:679–695`, `DeclKind::Plan` at `:3531–3539`, top-level decls checked
with `owner = nullptr` at `:3740`). The R2 disposition's own M-F ruling said "`goal`/`plan`
top-level+member" — the plan text had drifted back to "agent/behavior member." **Fix:** §2 now
states `plan` is admitted both top-level and as an agent/behavior member via the same
`parser.cpp:853–856` branch; only Skill/Capacity refuse.

## MINOR findings — dispositioned in groups

- **Markup defects (ACCEPTED, fixed — flagged by 5+ critics):** `emit_binary_opcode` table cell
  ended mangled (`` `"&&"`/`\`" `` — a stray escape where `"||"` was meant; now
  `` `"&&"`/`"\|\|"` `` with escaped pipes); §7.2-fork decision sentence was split by an orphan
  `- agent-cell binding land.` bullet (rejoined: "…once 5.2 dispatch and agent-cell binding land.");
  Appendix A `precedence` row was truncated mid-cell at a bare `|` (rewritten: "`?` scan at level 2
  — above assignment (`:=`/`<-`), below choice (`\|`)").
- **`forget ?var` refusal stage (ACCEPTED, fixed):** it is *marshal*-refused, not compiler-refused —
  checker admits it (`checker.cpp:3010–3015`), then `marshalTermExpr`'s `LogicVariable` default
  refuses (`marshal.hpp:106–111`) via `decls.cpp:1146`. Split out in both §6b's phantom list and
  Appendix A's belief-names row.
- **Scan-lowering enumeration (ACCEPTED, fixed):** the compiler lowers **9** names —
  `tab move match many upto any find pos subject` (`compiler.cpp:4230–4285`); `pos`/`subject` are
  dual `std:goal`-export + compiler-builtin. §2 and Appendix A now say so; `bal`/`tab_end` remain
  the only phantoms.
- **Map API (ACCEPTED, fixed):** `m.values()` does not exist — the landed set is
  `get`/`has`/`contains`/`keys`/`len` (`#MAP_GET`/`#MAP_HAS`/`#MAP_KEYS`/`#MAP_LEN` only,
  `compiler.cpp:425–430`). §2 corrected.
- **`is_meta_reserved` oracle (VERIFIED, wording tightened):** the "13 of 24 + 2 extras" claim is
  **correct** — the oracle is the 24-name `isStdMetaReservedName` (`checker.cpp:147–157`), *not*
  `kVerbs` (51 names, `decls.cpp:330–382`); `reify`/`validate` are extras relative to the 24-name
  oracle though `kVerbs` members (`decls.cpp:331–332`). The vortex critic's 51-name concern is
  resolved by naming the actual oracle; §5/§7 now cite `checker.cpp:147–157` explicitly.
- **Citation ranges (ACCEPTED, fixed):** `checker:12–101`→`checker:12–131` (includes
  `infer_binary_type`/`infer_unary_type`); `decls:21–96`→`decls:21–114` (includes
  `record_lowered_decl` `:102–114`); `is_unary_operator` wording corrected (`!` *is* listed — only
  `*` omitted, postfix `?` also absent).
- **`fragment.vagent` overclaim (ACCEPTED, fixed):** it has **no** literal→literal dispatch table —
  `validate_descriptor_invariants` (`:51–62`) selects error strings via comparison guards +
  `error_msg` writes that `match` can't express. §5 row rewritten honestly.
- **`str_slice` in U-1 blocker (ACCEPTED, fixed):** the type split is `byte_at`/`str_to_int` only;
  `str_slice` agrees `Str` on both sides (`checker.cpp:1085` vs `compiler.cpp:1507–1508`) — it
  shares only the 0-based indexing convention. §8 deferred row corrected.
- **`()`/`true` stub wording (ACCEPTED, fixed ×3):** `emitDeclHead` is always invoked
  `stubIsBoolean=false` on the member-def path (`decls.cpp:1244,1289,1455,1493,1894,2042`), so the
  stub is always `()`/Unit — the `true` variant never occurs here. §2, §6b, §9.7 corrected.
- **`can_trigger_plan` nature (ACCEPTED, fixed):** it compares two *parameters*
  (`event_tag == plan_event`, `mind.vagent:273–276`), not slots — fate-table wording corrected.
- **`!= false` audit gap (ACCEPTED, fixed):** same goal-trap shape as `== false` (zero occurrences
  today); added to the §6a audit list and the P3 gate alongside `== false`/`!= true`.
- **Fate-table completeness (ACCEPTED, fixed):** added `assert_fact`/`retract_fact`
  (`mind.vagent:80–199`) as the write/mutate row — they belong to the clause-bank side of the §7.2
  fork, gated on 5.2 + the member-def host-verb fix; added `believe Term` agent-member
  initial-belief declarations (`parser.cpp:889–895`, `DeclKind::Belief`) to the landed list.
- **Sentinel/`Opt` note (ACCEPTED, added):** `query_belief_object`→`""` (`mind.vagent:248`),
  `get_intention_state`→`"unknown"` (`arbitration.vagent:204`), `get_intention_step`→`-1` (`:212`),
  `lookup_kind`→`"unresolved"` (`resolve.vagent:129`) recorded as Phase-5 `Opt` cleanup candidates
  (house rule: no sentinels in APIs).
- **Appendix A `in_class`/`scan_class` caveats (ACCEPTED, added):** `in_class` assumes the
  `?`-scan's `&pos = 1` single-char step; charset membership is O(len(set)) — the Track-C
  motivation; the pure-goal `c ? any(set) & true | false` alternative; `scan_class`'s `| ""` tail is
  a *total* empty-string fallback vs a failing variant without it.
- **`match` arm separators (ACCEPTED, fixed):** arms separate on `;`/newline, not `,`
  (`parser.cpp:208–210,1502–1503`); the contingent Track-B sketch and a cite now say so.
- **Bool-producer list (ACCEPTED, extended):** added Map `has`/`contains`→`Bool` and `MicroVersion`
  comparisons→`Bool` to §2's producer enumeration.
- **`?` precedence wording (ACCEPTED, fixed ×2):** level-2 `?` sits *above* assignment-level ops
  (`:=`/`<-`), below choice — §2 and Appendix A both corrected.
- **`is_unary_operator`/`decl.*` per-file precision (ACCEPTED, fixed):** `decls.vagent` uses
  `decl.method`/`decl.behavior_use`; `classify_decl_kind` emits `decl.method`/`decl.behavior`/
  `decl.module`/`decl.import`/`decl.unknown` — §7 now attributes each invented tag to its file.
- **P-R register hygiene (ACCEPTED, fixed):** §10 now states the `P-R` namespace continues after the
  companion plans' P26–P39 and numbering may extend past P-R8; the §8 closing correctly says the P0
  `TEST()`s are additions to the *existing* `tests/xuzz/vagent_executor_test.cpp`, not new C++ test
  files.
- **Residual dispatch sites (ACCEPTED, added):** a note after the §5 match table states it is the
  complete surveyed set and gives the rule for anything found during P2 (literal scrutinee→`match`;
  derived dispatch stays a call; guard-chains with side effects stay `if`/`// reserved`).
- **`find`/`upto` future work (ACCEPTED, noted):** Appendix A now records that a resumable-generator
  form is future work, not planned.

## What did NOT change

The Round-2 architecture stands and was affirmed by all twelve critics: `match` over `Map` for
literal dispatch; `in_class`-on-`?` as the char-class mechanism (`?` stays per owner ruling);
Track-B/`byte_at` removed pending `U-1`; the §6a `def:Bool`-vs-goal-native boundary and the §6b
per-def fate table + §7.2-fork decision rule; belief substrate exists (`meta.cpp`) with the gap
being 5.2 dispatch + agent-cell binding + the member-def host-verb fix, not substrate; dead scaffold
defs are `// reserved` spec not deletion. The only surviving MAJOR was a factual placement slip — no
architectural finding survived Round 3.

**Next:** focused Round 4 — codebase re-verifies the `plan` fix (the sole NOT CONVERGED critic);
writer re-checks the repaired table cells. The eleven converged critics' domains received only
MINOR-level wording/citation corrections verified against source.
