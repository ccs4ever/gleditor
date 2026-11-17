# Round 1 Disposition — `design/vagent-type-system-rationalization.md`

**Target document:** `design/vagent-type-system-rationalization.md`\
**Review directory:** `design/projects/vagent-type-system-review/`\
**Round:** 1 (free-form expert reviews; findings consolidated into doc §7)

______________________________________________________________________

## 1. Round 1 Verdict Summary

Round 1 ran as eight free-form expert investigations (not the severity format); their direction
verdicts and recommendations were synthesized into doc §7. This disposition records the ruling on
each substantive recommendation.

| Reviewer           | Report                   | Direction verdict                                           |
| ------------------ | ------------------------ | ----------------------------------------------------------- |
| `vagent-codebase`  | `r1-vagent-codebase.md`  | D2+D3 hybrid; defer D4; reject D5                           |
| `vortex-codebase`  | `r1-vortex-codebase.md`  | D2+D3 hybrid; reject D4/D5                                  |
| `vagent-expert`    | `r1-vagent-expert.md`    | D2 + D3 documentation half; reject D4/D5                    |
| `technical-writer` | `r1-technical-writer.md` | publishable as draft after fixes                            |
| `julia-expert`     | `r1-julia-expert.md`     | D2 + union/`Any` half of D4 ("D2.5"); reject enum decl-kind |
| `haskell-expert`   | `r1-haskell-expert.md`   | D2 now + D3 end-state + scoped-D4 later; reject D5          |
| `rust-expert`      | `r1-rust-expert.md`      | D2+D3 now, D4-lite scoped; reject D1/D5                     |
| `sarl-expert`      | `r1-sarl-expert.md`      | D2 fully + D3 scoped to formalization; reject D4-as-drafted |

**Unanimous:** D5 (full parametric ADTs) rejected. **Near-unanimous:** D3 (Cell-formalized) endorsed
by all eight in some scope. **Contested:** D4 — resolved as "D4-lite only if earned" (Phase 3 gate),
with the union/`Any` half deferred to open question §7.4-Q1.

______________________________________________________________________

## 2. Disposition of Recommendations

### 2.1 Direction rulings (doc §7.1–§7.2)

- **Adopt D2 → D3 → D4-lite-if-earned; reject D5.** **Accepted.** Written into §7.2 as the adopted
  direction with three phases. D5's rejection is unanimous; D4-lite is gated on a real consumer
  emerging (rust/haskell scoped version), not scheduled.
- **D3 scope.** **Accepted with scoping.** SARL/vagent-expert/vortex wanted formalization-only;
  haskell/rust wanted it now. Resolution: D3 is the *end-state* direction (Phase 2), not a Phase-1
  deliverable; its concrete artifacts (cell schema, lifetime rules, `cast_cell<T>` evaluation) are
  listed as Phase-2 design tasks.
- **Julia's "D2.5" (spellable `Any` + `T|U` unions).** **Deferred** to §7.4 open questions
  (spellable-`Any` question). Rationale: VQL already has `T|U` type expressions, so the *syntax*
  precedent exists, but VAgent deliberately quarantines heterogeneity to `Cell` + `run` args;
  accreting unions without a consumer repeats the `Result` mistake. Round 2 rules on it.

### 2.2 Phase-1 bug list (doc §7.2) — all Accepted

Every item traces to a verified reviewer finding; none disputed:

| #   | Item                                                                                  | Raised by                                                             |
| --- | ------------------------------------------------------------------------------------- | --------------------------------------------------------------------- |
| 1   | Silent stubbing of unlowerable defs                                                   | vagent-codebase ("most serious"), confirmed vagent-expert             |
| 2   | `promote` three-way mismatch                                                          | all codebase reviewers + rust/sarl                                    |
| 3   | Builtin signature drift (≥5 hand-duplicated sites)                                    | vagent-codebase                                                       |
| 4   | `Option` alias trap                                                                   | vagent-codebase; reproduced live by rust-expert                       |
| 5   | `any`/`<any>` duality (`Type::operator==` is name equality)                           | vagent-codebase, haskell, sarl                                        |
| 6   | `builtinTypes` shadow hole (15-name guard)                                            | vagent-codebase                                                       |
| 7   | `checker.vagent` drift (24 vs 29 reserved names; inverted `Cell` arm; dead `infer_*`) | vagent-codebase, vagent-expert                                        |
| 8   | `<range>` vestige                                                                     | vagent-codebase, vagent-expert, sarl                                  |
| 9   | `spawn`/`adopt` stale comment                                                         | vagent-codebase                                                       |
| 10  | `Result` has no consumption syntax                                                    | vagent-expert ("sharpest finding"), julia, rust, sarl                 |
| 11  | Constructor expressions missing (`Some(3)`, `Pt(1,2)` → `UnknownName`)                | rust, haskell (construct/destructure asymmetry)                       |
| 12  | `lowerable()` predicate                                                               | vagent-codebase refinement (two-part gap: deliberate boundary + debt) |
| 13  | Expected-type propagation / pairwise join                                             | julia, rust (independently proposed)                                  |
| 14  | `CellList` special case documentation                                                 | vagent-codebase                                                       |
| 15  | `Code<T>` invariance stale comment                                                    | vagent-codebase                                                       |

**Post-review additions to the doc (findings that landed after §7 was drafted):**

- **`std:zigzag` coverage asymmetry** (vortex-codebase): 16 lowerable vs 9 checkable verbs — folded
  into §2.4D and Phase-1 item 3. **Accepted.**
- **Opaque-type tenants** (sarl-expert): `ZigzagError`/`CellValue`/`Result` accretion inside the
  deliberate gap — added as Phase-1 item. **Accepted.**
- **`promote` triple spelling** (`std:zigzag:promote` / `std:zigzag/promote` / `std:zigzag promote`)
  — noted in §2.4D. **Accepted** (doc/spec hygiene).
- **Wording fixes** (technical-writer): glossed `context.result`, `ground-terms`, `zz.` prefix.
  **Accepted.**

### 2.3 Deliberate items — document, don't change (doc §7.2 tail)

- Comparisons yield right-operand type; `&`→right, `|`→left-anchored, `++` Str+List — **partially
  contested**: vortex-codebase argues the comparison typing is a *bug* (VM emits `Bool`
  unconditionally, declared type never validated). Moved to §7.4 open questions for Round-2 ruling
  rather than silently kept as deliberate.
- `for` vs `deliveryTarget` `Opt`-peeling — **Accepted** as deliberate domain difference;
  documentation rule deferred to §7.4.
- `m[k]` read `Opt<V>` / write `V` — **Accepted** (exactly `Map.lookup`/`insert`).
- Signature invariance + value covariance — **Accepted** (nominal-faithful; julia's
  `Vector`-invariance/`Tuple`-covariance analogy supports it since `List` is copied-on-store).
- First-element anchoring — **Accepted** as not-a-bug per se; improvement via expected-type
  propagation already in Phase 1.

### 2.4 Deferred to open questions (doc §7.4)

Eight questions carried into Round 2: spellable `Any`; `cast_cell<T>`; `Result` promotion vs
host-only restriction; `lowerable()` placement; type-as-data encoding; `Opt`-peeling rule;
comparison operand typing (newly contested); `promote` coherent signature (newly contested — three
candidates on the table).

### 2.5 Refused / not adopted

- **Julia's enum decl-kind and full `T|U` unions in VAgent** — refused for now: no consumer; `Cell`
  is the sanctioned heterogeneity boundary. Revisit only via §7.4 rulings with evidence.
- **Haskell's `cast_cell<T>` as Phase-1 work** — deferred to Phase-2 design evaluation (it's a new
  surface feature; needs the D3 schema first).
- **vortex-codebase's suggestion to refuse comparisons in value position** — not adopted
  unilaterally; contested item sent to Round 2 (changing it would alter goal-directed semantics, an
  §7.3 invariant).

______________________________________________________________________

## 3. Amendments Made to the Document After Round 1

1. §2.4D: added `std:zigzag` coverage asymmetry + `promote` triple-spelling note.
1. §7.2 Phase 1: extended builtin-drift item; added opaque-type-tenants item.
1. §2.4E + §7.4: comparison-typing marked contested with the VM-`Bool` evidence.
1. §7.4: added comparison-typing and `promote`-signature open questions (now 8 total).
1. Wording: glossed `context.result`, `ground-terms`, `zz.`/`std:zigzag` prefix.

______________________________________________________________________

## 4. Round 2 Instructions

All eight critics re-review the amended document in the severity format (`brief-common.md`): verify
§7 dispositions landed, rule on the eight §7.4 open questions from their domain, report only
BLOCKING/MAJOR plus ≤5 MINOR. `VERDICT: CONVERGED` requires 0 BLOCKING + 0 MAJOR.
