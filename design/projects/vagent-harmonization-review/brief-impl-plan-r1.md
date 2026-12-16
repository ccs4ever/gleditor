# Critique brief — vagent-harmonization-and-missing-features-implementation-plan.md

Target document: `design/vagent-harmonization-and-missing-features-implementation-plan.md`
(1665 lines, repo root `/data/git/gleditor-restore/.worktrees/metacircular-compiler`).

This is Round 1 of the vortex-design-critique workflow. The document is an
implementation plan for harmonizing the `vagent` surface language and migrating
the C++ compiler pipeline into `.vagent` stdlib modules (metacircular compiler).
Much of it has already LANDED — your job is to critique the document as a spec:
internal consistency, accuracy of `file:line` citations against the live tree,
residual honesty, and whether remaining work is correctly scoped.

Key recently-landed state to weigh:
- All 13 `apps/common/xanadu/vagent/stdlib/*.vagent` modules are checker-clean
  and R1-parseable (`compiler.vagent` = StagedCompiler orchestrator,
  `coordinator.vagent` = swarm contract).
- `compiler.vagent` smoke-executes (8 StageRequest + CompileCompleted; empty →
  CompileRefused). `coordinator.vagent` cannot lower: `decls.cpp` refuses a
  second Agent decl per program ("M0 lowers one agent decl").
- Documented residuals: host verbs only lower as top-level spine statements;
  member defs unreachable outside agent scope; no cross-module dispatch;
  tell/emit payloads marshal literals only; `parent` types `Opt<Agent>` while
  `tell` demands `Agent`; multi-agent lowering absent.

House rules (AGENTS.md / skill §1): argued-not-asserted with `file:line`
evidence; cells/dimensions over side tables; `std::optional`/`std::expected`
not sentinels; no arbitrary ceilings; Vortex-over-C++ justification; Proposal
Register `P<k>` for any change to existing C++ files.

Output: return your critique AS YOUR FINAL MESSAGE in the exact format of
skill §3 (tally line, BLOCKING/MAJOR/MINOR sections with §X.Y + evidence +
fix, then `VERDICT: CONVERGED | NOT CONVERGED`). Do not edit repository
files. Keep it under ~400 lines.
