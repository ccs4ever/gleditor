# Round 2 critique: Programming Language Design & Ergonomics Expert (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root. Tally: 0 BLOCKING, 1 MAJOR, 5 MINOR.

Verified correct and worth saying up front: the revision's core idioms check out against the
implementation — `in_class(c, set)` with `if c ? any(set) then true else false` is checker-clean
(`any`/`many`/`tab` take `Str`/`Int` signatures, `checker.cpp:1115–1123`; `?` types as the right
operand, `checker.cpp:2441–2444`; `if` conditions are lenient, `checker.cpp:2888` +
`condition(..., allowBareBool=true)` at `:1815–1833`) and parse-correct (`?` is non-associative
precedence 2, `parser.cpp:66–69`; the postfix-`?`/infix-`?` disambiguation at `parser.cpp:1306–1311`
sends `c ? any(set)` to the scan because `any` starts an operand). `scan_class(src,set)` ≡
`src ? (tab(many(set)) | "")` type-checks (`many`→`Int`, `tab(Int)`→`Str`, `parser.cpp`-level
`Str→Str`). `_ => fail` is a legal match arm for any result type (`ExprKind::Fail`→`bottom`,
`checker.cpp:3153–3154`, unifies at `:2753–2755`; compiles to `jump(cells_->fail)`,
`compiler.cpp:2922–2923`), and an unguarded `_` satisfies exhaustiveness for `Str`/`Int`
scrutinees (`checker.cpp:2742–2803`). `is_keyword`→`match` StrLit arms is correctly specified
(§6, plan line 335) with no `or` anywhere. Track B removal, dead-code reframing, three-tier guard
statement, `byte_at` U-1 gating, Proposal Register coverage of all 13 files, and the
`evaluate_precondition` identity-function call-out (`arbitration.vagent:81–83`) all verify.

## Status of previous BLOCKING/MAJOR findings (Rounds 2+ only)

- R1.B1 (`byte_at(c,0)?` + `== none` cannot compile): **RESOLVED** — Track B removed from committed
  scope (§4, lines 219–226) with the correct checker-`Opt`/emitter-`Int` reasoning; contingent form
  gated on `U-1`; P0 `byte_at` probe dropped (§8, line 376); §2 lines 63–70 records the split.
- R1.M1 (`or` cannot replace `|` in `is_keyword`): **RESOLVED** — §6 line 335–336 specifies `match`
  StrLit arms as "the Tier-2-clean, zero-cell, real-`Bool` version"; no `or`/`Map`-for-keywords
  suggestion remains. (The §5 table row carrying it is malformed — MINOR-1.)
- R1.M2 (dead-code analysis one level deep): **RESOLVED** — §3.1.3 (lines 163–168) reframes to
  transitive classification + `// reserved` marking, bars deleting `next_token_*`/`skip_*` roots,
  and explicitly corrects the false "every def in parser.vagent" claim
  (`is_binary_operator`→`operator_precedence`, `parser.vagent:109–111`).
- R1.M3 (opcode-table wildcard unspecified): **RESOLVED** — `_ => fail` specified for
  `opcode_kind`/`opcode_name`/`emit_binary_opcode` with dead `"&&"`/`"||"` arm removal (verified
  `emitter.vagent:154–155`; no such tokens in `parser.cpp:60–103`); Bool classifiers get `_ => false`.
  Residual: small helpers say "`_ =>` per site" and `classify_*` says `"…unknown"` without naming
  the tags (MINOR-5); the enum count is off by one (MINOR-2).
- R1.M4 (stale-vocabulary survey incomplete): **RESOLVED** — §5/§7 now cover `expand.vagent`
  (`"paren"` at `expand.vagent:54` confirmed absent from `kR1AstKinds`, `r1_ast.hpp:13–115`;
  `parse_path_head`'s five re-encoded `SystemDimensions` names confirmed against
  `vortex_stdlib.cpp:1917–1935`), `fragment.vagent`, the five `is_*_decl` classifiers +
  `decl_disposition` (`decls.vagent:21–96`), `checker.vagent`'s `infer_*` divergence
  (`checker.vagent:103–131` vs `checker.cpp:2424–2465`), `is_meta_reserved` (15 vs 24 real,
  `checker.cpp:147–157` — missing 11 + extras `reify`/`validate` verified), `is_impure_call`,
  `is_bitwise_op` (`^`/`<<`/`>>` at `checker.vagent:65–72`), and emitter's third opcode mapping
  (`emitter.vagent:224–257` hardcodes 29/50/19/25/23/22/53/54). One new defect inside the fix
  spec itself — MAJOR-1.
- R1.M5 (guard leniency misstated): **RESOLVED** — §2 lines 58–62 states the three tiers that
  matter in scope: `boolGate` truthy-gates only `Bool` `if`/`while`/`for` conditions, decl-level
  `where`/`when`/`holds`/`succeed when` guards are lenient, match-arm `where` is strictest
  (single `l cmp r`, `compiler.cpp:1292–1307`). The contract-condition middle tier from R1 is not
  named, but no contract conditions appear in the 13 files — acceptable.

## BLOCKING

None.

## MAJOR

### 1. (§5 table, line 263) `classify_decl_kind` fix prescribes nonexistent `decl.module`/`decl.import` tags

**Problem:** The wildcard-semantics cell for `classify_statement_kind`/`classify_decl_kind` reads:
*fix `"decl.method"`→`decl.fn`, add real `decl.module`/`decl.import`*. Neither `decl.module` nor
`decl.import` exists in `kR1AstKinds` — the canonical structural tags are `"program"` and `"import"`
(`r1_ast.hpp:109–110`), and the decl.* block (`:89–107`) has no module/import entries. The plan's own
§7 (lines 347–348) correctly lists `decl.module`/`decl.import` among the *stale* tags, so the §5
cell contradicts the plan's own correction and the mandated C++ oracle. The same cell's wildcard
`_ => "…unknown"` also preserves two more invented tags — the current else arms emit `"stmt.expr"`
and `"decl.unknown"` (`parser.vagent:135,150`), and `kR1AstKinds` contains no `stmt.*` namespace and
no `decl.unknown`. An implementer following the P2 table literally emits four tags outside the
canonical 91 — and because every scaffold def is dead code, the checker-clean +
`parseProgramToR1` gate cannot catch it: the tags are inert strings until 5.2. The `module`/`import`
keyword→tag mapping is genuinely undecided (does `module` map to `"program"`, or is it refused?),
which is precisely what the oracle-generated §3.4 appendix must resolve — the cell should direct
that, not assert fake tags as "real".

**Evidence:** Plan line 263 cell text; `apps/common/xanadu/vagent/r1_ast.hpp:13–115` (full tag
list — no `decl.module`, `decl.import`, `decl.unknown`, or `stmt.*`);
`apps/common/xanadu/vagent/stdlib/parser.vagent:135,146–147,150` (emits `"stmt.expr"`,
`"decl.module"`, `"decl.import"`, `"decl.unknown"` today); plan §7 lines 344–351 names
`decl.module`/`decl.import` as stale.

**Fix:** Replace the cell's tail with: *fix `"decl.method"`→`"decl.fn"` and
`"decl.behavior_use"`→`"decl.behavioruse"`; map the `module`/`import` keywords to the real
structural tags (`"program"`/`"import"`) per `kR1AstKinds`, and give the wildcard arm a canonical
target or `_ => fail` — `"stmt.expr"`/`"decl.unknown"` are not in the 91. Record the chosen
mappings in §3.4.* Apply the same correction anywhere `decl.module`/`decl.import` appear as
*targets* (the §7 bullet already treats them as stale — keep it, and make §5 agree).

## MINOR

### 1. (§5 table, lines 258 and 264) Two malformed GFM table cells

- Line 258 (`emit_binary_opcode`): the wildcard cell ends `` …remove dead `"&&"`/\`" `` — a stray
  `\`"` (escaped backtick + quote) where the `"||"` arm reference was lost. Renders a literal
  backtick and garbles the dead-arm note.
- Line 264 (`is_keyword`): `` **30** `\` | `\`-disjuncts `` contains an **unescaped `|` inside the
  code span** — GFM table parsing splits on it (pipes inside spans still delimit cells), so the row
  has six cells: `word → Bool` shifts into the wildcard column and the wildcard-semantics cell is
  empty. The intended text was presumably `` **30** `\|`-disjuncts ``.

The Round-1 disposition recorded "Malformed GFM table cell … fixed in revision" — it is not; both
spots need `\|`/`\`` escaping or rewording (e.g. "30 comparisons"). `make lint`/`format-check` are
blocking CI gates, so this should not ship as-is.

### 2. (§7, lines 360–361) Live `OpcodeKind` enum is 68 ops, not 67

Plan says "57 entries vs live **67**-op enum; gap is the `Scan*` range". `vortex_vm.hpp:28–143`
holds **68 enumerators** (ordinals 0–67; `kLastOpcodeKind = ScanSubject` = 67, `:146`), so the count
is 68 and the gap is ordinals 57–67 = the 11 `Scan*` ops — i.e. 57 covered + 11 missing = 68, which
is the plan's own arithmetic. The "67" appears to confuse last-ordinal with count (the disposition
made the same slip). Since §3.4/§7 mandate oracle-generated counts, write "68-op enum (ordinals
0–67)" or drop the number.

### 3. (§2, lines 51–52) `Bool`-production enumeration still incomplete (R1 minor persists)

"A `Bool` value is produced only by `if … then true else false`, a `def … : Bool` return, a
`match` arm, or a `predicate`/`goal` succeed-fail" still omits `and`/`or` (which return
`named("Bool")`, `checker.cpp:2457–2465`), `bool_not`, `map.has`/`contains`, and `== true`-style
comparisons on `Bool` operands. Say "typically produced by" or add the missing producers — this is
the sentence §6a leans on when calling the `if`-wrapper "the only way" to get a `Bool`, so it
should not under-count the alternatives.

### 4. (§3.1 table, lines 124–132; §7, lines 357–358) Caller column and import-gate notes have small factual errors

- `is_ident_start` lists `scan_ident` as a caller — `scan_ident` inlines the charset
  (`lexer.vagent:41–43`) and calls nothing; real callers are `next_token_kind:73` and
  `next_token_text:145` only.
- `is_whitespace` lists `next_token_*` — its sole caller is `skip_whitespace_and_comments:182`.
- §7's "(`move`/`match`/`pos` are used-but-not-exports; several imports unused)" is garbled:
  verified 0 call-sites for `move`/`match`/`pos` in both files (`lexer.vagent:4`,
  `parser.vagent:5`) — they are *imported-but-unused* names on a fabricated gate surface (no
  `std:goal` module exists to export them); `upto` is used in lexer but unused in parser. Reword
  to R1's characterization: "imports unused symbols and gates checker-fabricated builtins; trim to
  the referenced set or document the gate."

### 5. (§5 table, lines 259, 263, 266) Residual per-site deferrals and one misclassified row

R1-M3 required *each* conversion to state its wildcard semantics; two cells still defer:

- `emit_unary_opcode`/`is_jump`/`is_terminal` → "`_ =>` per site". Name them: `is_jump_opcode`/
  `is_terminal_opcode` (`emitter.vagent:164,170`) are `Int`→`Bool` → `_ => false`;
  `emit_unary_opcode` (`:159–162`) has the same silent-collision smell as `opcode_kind` (unknown
  tag → `"#NOT"`) and should get `_ => fail` for consistency, not "per site".
- `classify_*` → `_ => "…unknown"` — the actual wildcards differ per function (`"stmt.expr"` vs
  `"decl.unknown"`, `parser.vagent:135,150`); say which.
- `is_binary_operator` is grouped under `match` conversions but is a *derived* predicate
  (`operator_precedence(op) > 0`, `parser.vagent:109–111`), not literal dispatch — converting it
  to `match` would duplicate the operator key set (the drifting-copy anti-pattern M-B warns
  against). Keep it as `operator_precedence(op) != 0` (or `> 0`) and say so.

VERDICT: NOT CONVERGED
