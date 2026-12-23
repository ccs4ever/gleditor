# Round 5 disposition — post-convergence owner revision (scan-fragment idiom)

Delta review of commit `03b47a8c` (owner ruling: `is_*` → ambient no-arg scan-fragment defs,
`in_class`/`scan_class`/`scan_*` helpers dropped, charsets dedup as agent `var`s). Two focused
critics: **vortex** (`r5-vortex.md`) and **goal-icon** (`r5-goal-icon.md`).

| critic    | verdict               | BLOCKING | MAJOR | MINOR |
| --------- | --------------------- | -------- | ----- | ----- |
| vortex    | NOT CONVERGED → fixed | 1        | 0     | 3     |
| goal-icon | CONVERGED             | 0        | 0     | 9     |

## BLOCKING

- **vortex-1 — `def is_x() { any(SET) }` is checker-refused.** Verified: unannotated `def` defaults
  result to `()` (`checker.cpp:72,3627`); `any` yields `Int`; `compatible(Int,())` fails
  (`checker.cpp:3664–3665,733–767`). **FIXED** — canonical form is now
  `def is_digit(): Int { any(DIGITS) }` at all sites (§3.1, §4 Track A, §6a), with the
  `checker.cpp:3627,3664–3665` rationale recorded inline. (`def is_x() { any(SET); () }` is the
  alternative spelling; `: Int` chosen — matches §6a's witness style and every stdlib def's
  annotated convention.)

## MAJOR

None.

## MINOR — all fixed

- **vortex-1** — "ScanPush is the only binder" imprecise: woven `std:goal` `scan` routine pushes an
  equivalent frame via `New`/`Link`/`Value` (`vortex_stdlib.cpp:5592–5613`). §3 now says "only
  *opcode* frame binder" and cites the routine form.
- **vortex-2 / goal-icon-4** — §6a goal-native example still showed the killed param'd shape.
  Replaced with `def has_prefix(s: Str): Int { s ? match("pre") }` (explicit-subject form,
  non-char-class) — the ambient bullet below it now carries `is_digit(): Int`.
- **vortex-3a** — §2 conflated the builtin-signature table with a `?`-RHS restriction. Now states
  the actual rule: `?` constrains only the left operand to `Str`, returns the right's type
  (`checker.cpp:2441–2444`) — which is what makes `s ? is_x()` legal.
- **vortex-3b / goal-icon-Q3** — query ops are read-only: `any`/`many`/`match`/`upto`/`find`/
  `pos`/`subject` yield positions without advancing the cursor; only `tab`/`move` `writeValue` it
  (`vortex_vm.cpp:1301,1340`). Recorded in Appendix A's scan-state row + caveats — `is_a() & is_b()`
  tests one char twice.
- **goal-icon-1** — `?`'s greedy right operand: `c ? g1 & g2` runs `g2` inside the frame;
  `(c ? is_x()) & y` and `not (c ? is_x())` for outside-frame siblings; never append `== true`
  (`Int == Bool` TypeMismatch). Added to §3.4's rewrite rule + §4 Track A.
- **goal-icon-2** — uncalled `scan_*` fate ambiguous: called defs inline+removed; uncalled follow
  §3.6 dead-code rule (duplicates removed, unique `// reserved`). Added to §3.2.
- **goal-icon-3** — "nine one-line defs" stale: §3.6 removes two verbatim cross-file duplicates; now
  "surviving `is_*` copies".
- **goal-icon-5** — `subject ? goal` metavariable collided with the real `subject` builtin: renamed
  to `s ?`/`scan s with` throughout (§2, §3, §4, §8, §9, Appendix A); builtin-name uses kept.
- **goal-icon-6** — "guards" ambiguous (match-arm `where` is comparison-only): qualified to
  "decl-level guards" at all goal-position lists.
- **goal-icon-7** — char-class oracle was circular (the defs being rewritten): now names the C++
  scanner (`lexer.cpp`/`token.cpp`) as oracle + `is_*` defs as surface vocabulary; `many` fail-on-
  empty added to scan-semantics row and caveats; SCREAMING_CASE charset-var convention noted.
- **goal-icon-8** — `c ? any(set) & true | false` was semantically inert (`| false` fails via the
  Bool gate): caveat rewritten — `c ? any(set)` is the complete condition-only form.
- **goal-icon-9** — "where the old `def:Bool` returned `false`" was counterfactual (old defs could
  never return `false`): §4 rewritten — goal positions are behaviour-identical; deltas live in value
  positions (`Int` position-or-fail, never `Bool`) and the `== false` producer bugs.

## Verdict

vortex's BLOCKING is fixed and verified against `checker.cpp`; goal-icon converged with wording-
level MINORs, all applied. The scan-fragment idiom is confirmed mechanically sound and *more*
Icon-faithful than the helper-param shape it replaced — `any`/`many`/`tab`/`move` over an implicit
scan state is exactly Icon's model, and `RunCall` preserves the ambient `d.scan` frame (dynamic
scope confirmed at the VM level, `backtrack` restores `d.stack` on failure).

**Plan status: CONVERGED** — cleared for P0 probes (incl. probe (d): `s ? is_x()` ambient
composition through the member-call boundary) → P1–P4.
