# VAgent doc-alignment — consolidated disposition

Six auditors (`a1`–`a6`) checked all 15 `design/vagent-*.md` docs against the converged decision set
(stdlib plan `…-review/r5-disposition.md`, commits through `68a0a1ef`). **Result: 18 BLOCKING, ~33
MAJOR, ~32 MINOR, ~29 INFO; 13 of 15 docs NEEDS-REVISION.** Only `open-question-resolutions.md` and
`runtime-grounding.md` came back ALIGNED (with MINORs).

## Fix conventions (apply uniformly)

These are **design specs**, not current-state reports — preserve intent; annotate reality gaps. Do
not delete aspirational sections.

1. **Phantom names** — `bal`, `tab_end` (scan builtins); `believes`, `findall`, `for believes`,
   scalar `believes`; `m.contains`, `m.values()`; `subject().len()`. Checker-admitted but
   compiler-refused (or absent). Fix: annotate "(checker-admitted, compiler-refused — phantom)" at
   first use; where a doc claims LANDED/working, correct the status. Working belief forms: only
   `holds believes … from self` on goal maintain clauses (`decls.cpp:1702–1849`) and the clause-body
   host verbs via `emitSpine`.
1. **Compile-breaking examples** — fix to real idioms: `def is_x(): Int { any(SET) }` (the `: Int`
   is required — unannotated defaults to `()`); `if w != none then … w! + lr` / `(w ?? 0.0) + 0.1`
   for Opt arithmetic (NEVER `if [w]` — that's a list literal, always succeeds); match arms separate
   on `;`/newline (`,` is a syntax error); plan arms on `,`/newline; `import` not `use`; no
   top-level `on` (member-only); `spawn` args note.
1. **Superseded proposals** — `?`-removal/sigil simplification: mark SUPERSEDED — owner ruled `?`
   stays (P33 Form B) + `scan with` Form A; pointer to stdlib plan §9.1.
1. **Stale status/counts** — update to verified truth: `OpcodeKind`=68 (57 non-scan + 11 `Scan*`),
   `isReservedWord`=69, `kR1AstKinds`=91, `DeclKind`=19, five import families with distinct binding
   semantics, stdlib scaffold has no `on` clauses (only compiler/coordinator live),
   StagedCompiler/Coordinator landed.
1. **Grammar/type errors** — correct outright (match `;`, plan `,`, real keywords, arity).
1. **Inverted/phantom idioms** — `if [w]`/`if not watch` presence tests, `== false`/`!= true`
   goal-traps, `<-` precedence, `and`/`or` over comparisons.
1. **Silent-stub constraints** — document member-`def` host-verb limitation (`decls.cpp:1869–1904` —
   no `emitSpine`; `believe`/`revise`/`forget`/`tell`/`await`/`achieve`/ `adopt`/`untell` in member
   defs emit unrecorded stubs) wherever host verbs appear in member-def position; also the
   marshal-refused `forget ?var` and literal/ground-term verb-operand limits.
1. **Cross-refs** — pointer to `design/vagent-stdlib-refactoring-plan.md` (canonical vocabulary
   Appendix A) + its `…-review/` where a doc's vocabulary overlaps.
1. **Severity** — BLOCKING+MAJOR must be fixed; MINOR fix where cheap; INFO → pointer/note only.

## Per-doc work orders (details in each a\*.md)

| fix agent | docs                                                                                                                              | audit tally | headline items                                                                                                                                                                                                                                                                              |
| --------- | --------------------------------------------------------------------------------------------------------------------------------- | ----------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| F1        | `vagent-agent-language.md`                                                                                                        | 8B/7M/8m    | phantom `believes`/`findall` ×20 sites; `forget ?var`; `tab_end`/`bal`; §8.9 EBNF vs §8.4; match/plan arm separators; inverted `Opt` idioms; §12 verb-operand marshal limits; `spawn` arg drop                                                                                              |
| F2        | `vagent-language-harmonization.md` + `…-implementation-plan.md`                                                                   | 5B/6M/4m    | `tab_end`/`bal` as LANDED; `believes`/`findall` overstatement; §7.2 mind.vagent AFTER has 4 compile-breakers; match `,` EBNF; `List.contains`/`map.contains`; `emit` in `scan with`; `== true/false` "Bool convention"                                                                      |
| F3        | `vagent-metaprogramming.md`                                                                                                       | 1B/0M/3m    | `[w]` Opt-presence phantom idiom (non-compiling flagship examples); phantom names unlabeled; top-level `on`; member-def host-verb stub unstated                                                                                                                                             |
| F4        | `vagent-metaprogramming-implementation.md` + `vagent-metacircular-compiler.md` + `vagent-metacircular-compiler-implementation.md` | 3B/7M/4m    | `RunResume`-as-last-ordinal false + `linkedCeiling` can't see `Scan*` cells (CODE gap — document accurately); `kLastOpcodeKind=RunResume` prescription would regress; 18-tag vs 91-tag R1 claim; stale substrate/phase gating                                                               |
| F5        | `vagent-metacircular-missing-features.md` + `vagent-self-hosting-migration.md` + `vagent-module-checking-plan.md`                 | 1B/11M/14m  | two-import-paths claim vs five families; StagedCompiler/Coordinator "unimplemented" but landed; unparseable worked example; match `,`/`Map{}` grammar; `std:io`/`std:env` no surface; 57→68 opcodes; nonexistent target-tree files; phantom `until`/`every`; `import … as scan` unparseable |
| F6        | `vagent-actor-executor.md` + `vagent-open-question-resolutions.md` + `vagent-implementation.md` + `vagent-runtime-grounding.md`   | 0B/2M/3m    | `believes`-as-host-verb classification (phantom); implementation.md stale "Open" iteration status (M0–M4 landed); member-def stub unremarked; `for believes` phantom example; weight-order vs declaration-order; stale scanning "remains work" row                                          |

## Known code-level issue surfaced (NOT a doc fix)

A4's opcode-ceiling finding is partly substrate: `MetaRuntime::linkedCeiling` minted at `RunResume`
(`meta.cpp:98–99`) while `Scan*` kinds (57–67) were appended after — `isOpCell`/
`validate`/`register`/`runFragment` can't see scan-op cells the D1 frontend must emit. Track as a
metacircular-plan item, separate from doc edits.
