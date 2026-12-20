# I4 validation

Slices land in the order of [i4-d2-design.md](i4-d2-design.md) section 9.5. Each slice records what
changed, the C++ vs. Vortex justification, file-growth audit, measurements, tests, deviations and
suite results.

## I4-1a: `vagent-policy-3`, domain policy record, and I4 settings

Source baseline: `48cdd7b0` on `design/vagent-epistemic-arbitration`. Authority: `I4-D2` revision 2
([i4-d2-design.md](i4-d2-design.md)) sections 2.1 to 2.3, 3.1, 9.3, and 9.5 (`I4-1a` row). Paths are
relative to `apps/common/xanadu/` unless they start with `tests/`, `tools/`, or `design/`.

### What changed

- **Encoding tag and canonical policy (`vagent/runtime/epistemic_policy.{hpp,cpp}`).**
  - `kPolicyEncoding` bumped from `"vagent-policy-2"` to `"vagent-policy-3"`; `canonicalPolicy()`
    prefixes `"vagent-policy-3\0"` and encodes every resolved field in fixed order using exact
    double bit patterns.
  - Closed 35-key table (`kKeys` in `epistemic_policy.cpp`) covering every P19 §§3.1–3.4 and 6.3
    key:
    - `score_tolerance` (default `1e-9`, A14 log-odds `s`-space, finite `>= 0`); `decay` absent
      (`std::nullopt`, $\lambda = 0$); `alignment` (default `0ms`, `[0, 1e12]` ms);
    - `risk` (`"mean"` default or `"lcb"`; `"lcb"` paired with `"online_sgd"` refused); `c` (`1.0`
      default when `"lcb"`, `[0, 1e6]` per A16, statically refused when `risk == "mean"`);
    - `epsilon_w` (default `1e-6`, `[1e-300, 0.5)` per A16), `epsilon_floor` (default `1e-3`,
      `(0, 1]`), `feedback_horizon` (default `max_age`, `(0, 1e12]` ms), `alternative_set` (default
      `"open"`, or `"functional_exhaustive"`);
    - `frame`, `units`, and `features` elements validated as non-empty ASCII identifiers
      (`0x21..0x7E`);
    - all nine `SgdOnly` keys (`eta0`, `lambda_reg` in `(0, 1e6]` with cross-field stability
      `eta0 * lambda_reg <= 1.0`, `weight_clip` in `(0, 1e3]`, `feature_clip` in `(0, 1e3]` default
      `10.0`, `warmup_labels`, `abstain_min_labels`, `abstain_margin`, `features` `TextList` of 0–16
      distinct identifiers, `feature_floor`) statically refused under `beta_reputation`, and
      `model: "online_sgd"` statically refused until `I5-4` while still executing `validateSgd()`
      for static checks.
- **List literal parsing for `features: [...]` (`vagent/runtime/ast.hpp`, `parser.cpp`).**
  - `PolicyArg` gains `isList` and `listValues` so `parsePredicate` parses `[...]` string lists in
    `arbitrated by` clauses (refusing negated lists at parse time and non-string elements in
    `epistemic_policy.cpp`).
- **Extended domain policy master and translation (`vagent/runtime/epistemic_abi_policy.hpp`,
  `compiler.cpp`, `epistemic_translate.cpp`, `epistemic_translate_registry.cpp`,
  `tools/check-translator-coverage.py`).**
  - New `epistemic_abi_policy.hpp` defines `kEpistemicPolicyRecordName` (`"EpistemicPolicy"`) and
    `kPolicy*` field constants shared across the compiler, translator, and registry.
  - `Gen::mintPolicyMaster` retains `"encoding"` (`"vagent-policy-3"`), `"signature"`, `"hash"`, and
    all typed `decodePolicy` fields, and adds `"domain"` (predicate name), `"group_epoch"` (`0`),
    and `"groups"` (`[]`) with distinct value cells (spec 2.1-12, 2.1-13).
  - `decodePolicy` decodes all new fields and validates `c` presence against `risk`;
    `checkPredicateKeys` refuses `"vagent-policy-2"` (and any non-`"vagent-policy-3"` tag) via
    `TransferCode::PolicyEncodingChanged` across both resume pre-flight and upgrade, and refuses
    missing/empty `domain`, negative/missing `group_epoch`, or non-list `groups` via
    `TransferCode::StateInconsistent`.
  - `epistemic_translate_registry.cpp` replaces `predicate.policy_master` with
    `domain_policy_record` (`Derived`/`Derived`, `since = 2`), `dependence_group_epoch`
    (`Carried`/`Carried`, `since = 2`), and `dependence_groups` (`Carried`/`Carried`, `since = 2`).
  - `tools/check-translator-coverage.py` adds `"kPolicy"` to `FIELD_PREFIXES`.
- **Fourteen I4 gate, ledger, and token settings (`vagent/runtime/epistemic_limits.hpp`,
  `system_docs.{hpp,cpp}`, `agent_executor.cpp`).**
  - Added `gate_half_life`, `gate_suspect_fraction`, `gate_suspect_min_events`,
    `gate_fault_fraction`, `gate_fault_min_events`, `gate_slow_half_life`, `gate_slow_fraction`,
    `gate_slow_min_events`, `ledger_cap`, `ledger_global_cap`, `token_cap`, `token_retention_turns`,
    `verify_pending_life_turns`, and `verify_retransmit_bound_turns` to `defaultSettingSpecs()`,
    `EpistemicLimits`, `AgentSettings::fromModel`, and `EpistemicLimits::validate()` (including
    `token_retention_turns >= verify_pending_life_turns + verify_retransmit_bound_turns`).
- **Tests and fuzzer.**
  - Added exhaustive tests in `tests/xuzz/vagent_epistemic_policy_test.cpp`,
    `tests/xuzz/vagent_epistemic_shape_test.cpp`, `tests/xuzz/vagent_epistemic_translate_test.cpp`,
    `tests/xuzz/vagent_epistemic_abi_test.cpp`, and `tests/xuzz/system_docs_test.cpp`.
  - Updated `tests/fuzz/fuzz_vagent_runtime_policy.cpp` (`checkDomains`) for `alignment`,
    `epsilon_w`, `epsilon_floor`, `feedback_horizon`, and `risk`/`c`.

### C++ justification and file-growth audit

- **Why C++ rather than Vortex:** Policy parsing (`parser.cpp`), static type/domain validation
  (`epistemic_policy.cpp`), compile-time `EpistemicPolicy` record emission (`compiler.cpp`),
  resume/upgrade pre-flight checks (`epistemic_translate.cpp`), and host setting validation
  (`epistemic_limits.hpp`, `agent_executor.cpp`, `system_docs.*`) all execute in the compiler or
  host pre-flight before/around actor turns; no dynamic Vortex turn logic is added.
- **File growth (source files):**
  - `vagent/runtime/compiler.cpp`: `+38 / -6` (**+32 net**, within the `<= 100`-line ceiling).
  - `vagent/runtime/agent_executor.cpp`: `+27 / -0` (**+27 net**, within the `<= 400`-line ceiling).
  - Total across `apps/` and `tools/`: `+783 / -73` (`+710` net) plus `25` lines in
    `vagent/runtime/epistemic_abi_policy.hpp` (**+735 net lines**).

### Measurements

- **Launch arena slots (`VagentEpistemicHealth`):** **40,931** slots at launch (vs. `I3-3d`'s
  `40,712`, `+219` slots for the extended `EpistemicPolicy` master fields on
  `predicate + d.epistemic`).
- **Upgrade scratch & full-budget checkpoint (`Translate`):**
  - `AnUpgradeWithinTheScratchBudgetCarriesAndIsMeasured`: `cells=1,163`, `charges=17,149`
    (`14.75/cell`), within the 32 KiB upgrade scratch cap.
  - `AFullBudgetResumesWithinThePeakAndNotInPlace`: `cells=22,033`, `resume_charges=327,105`
    (`14.85/cell`).

### Tests and suite results

All suites ran headless (`SDL_VIDEODRIVER=offscreen`, `SDL_AUDIODRIVER=dummy`,
`LIBGL_ALWAYS_SOFTWARE=1`, XDG under `build/xdg`) after `make -j$(nproc)` exited 0 with zero
warnings; all 18 modified/added C++ files pass `clang-format-19 --style=file --dry-run --Werror`.

| Suite / Check                                                         | Result                                                                     |
| --------------------------------------------------------------------- | -------------------------------------------------------------------------- |
| `make -j$(nproc) test/vagent-actor`                                   | **1,667 passed** (135 test suites, 0 failed)                               |
| `./build/xuzz_test` (`*Epistemic*:*Policy*:*Translate*:*SystemDocs*`) | **500 passed** (47 test suites, 0 failed)                                  |
| `build/fuzz_vagent_runtime_policy` (seed 1, 200 runs, tmp corpus dir) | **200 runs**, 0 crashes (`cov: 3219 ft: 7145`, `alloc_dealloc_mismatch=0`) |
| `make test/translator-coverage`                                       | exit 0                                                                     |
| `python3 tools/check-counted-sites.py`                                | exit 0                                                                     |
| `clang-format-19 --style=file --dry-run --Werror`                     | exit 0 across all 18 modified/added C++ files                              |
