# Round 4 Disposition — vagent-harmonization-and-missing-features-implementation-plan.md

Round 4 verified the post-R3 revision. Codebase lane ran as three shards
(`r4-codebase-{frontend,backend,runtime}.md`). Note: the writer ran `mdformat` in-place
mid-review — the file is now the canonical mdformat rendering (~1118 lines, prose/table
reflow only, zero content loss; `format-check` passes). All line cites post-date that render.

## Lane verdicts

| Critic | Verdict | B / M / m |
| :----- | :------ | :-------- |
| writer | REVISE | 0 / 1 / 5 |
| vortex | **CONVERGED** | 0 / 0 / 2 |
| codebase-frontend | **CONVERGED** | 0 / 0 / 7 |
| codebase-backend | **CONVERGED** | 0 / 0 / 3 |
| codebase-runtime | REVISE | 0 / 1 / 2 |
| architect | **CONVERGED** | 0 / 0 / 5 |
| ergo | REVISE | 0 / 1 / 5 |
| zigzag | REVISE | 0 / 1 / 5 |

## Dispositions (all ACCEPTED, fixed in plan)

- **writer M-01** — P33 row overclaimed: "retires landed `Unary "?"`/`"!"` typing" contradicted
  Track 2C item 7's retained prefix-`!` generation node. Fixed: scoped to *postfix* forms;
  prefix `!` keeps `Unary "!"` + `checker.cpp:2197–2208` generation typing.
- **codebase-runtime M** — P35 row claimed `MatchArm` `Expr | Block` bodies landed; only
  `Block` parses (`parser.cpp:1369`). Fixed: `Block` bodies landed, bare-`Expr` residual.
  Minors fixed: P36 row gained `ast_clone.cpp`/`r1_ast.{hpp,cpp}`; P38 range `:7511–7625`.
- **ergo M** — absent-parens `plan P for G` undetermined though it's the dominant idiom
  (live sites `checker_test.cpp:1800`, `lineage_test.cpp:652`, spec §9.4). Fixed: Track 3D
  item 3 clause — bare `G` binds parameters by name (`planBindings`-absent case), distinct
  from `G()` and positional `TermPattern`s; arity rule scoped to parenthesized form.
- **zigzag Z4-01** — `CellRef` unproducible/unvalidatable (`validateType` whitelist
  `checker.cpp:754–757` lacks it; `Cell`↔`CellRef` don't unify `:694–699`); boundary
  discrimination unnamed; cell-valued `V` unmarked. Fixed: Track 1C item 5 now four-part —
  `CellRef` real type (`validateType` + `CellRef <: Cell` + `std:zigzag` production),
  type-directed `std:map:*_ref` ops (relocation mark link as discriminator; `CellValue`
  variant rejected), P16 restatement sweep home `relocation_marks.hpp`, `V` restricted to
  scalars+`CellRef` Phase 1. P37 row + test-matrix row updated.

## Carried minors (non-blocking)

Codebase-runtime/backend/frontend residual ±1–2-line citation drift; writer's `/ ` spacing
and double-parenthetical nits (unlocated post-mdformat); architect's AVL/`none`-mint/
graft-cost wording notes; ergo's Bool-guard runtime-semantics and slice-node criteria notes;
zigzag's read-side split note (accepted: `relocation_marks.hpp` home already satisfies it).

## Round 5 scope

Re-verify the four REVISE lanes (writer, ergo, zigzag, codebase-runtime) against the
post-fix text. Converged lanes (vortex, architect, codebase-frontend/backend) stand — the
new spec content is confined to Track 1C residual + Track 3D clause + §8 rows they already
reviewed at mechanism level.
