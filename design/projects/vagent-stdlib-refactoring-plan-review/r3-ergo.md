# Round 3 critique: Programming Language Design & Ergonomics Expert (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root. Tally: 0 BLOCKING, 0 MAJOR, 6 MINOR.

The Round-2 revision lands well. Verified against the implementation: the §5
`classify_*` row no longer prescribes invented tags; §6a now draws a real
`def:Bool`-vs-goal-native boundary with a stated criterion; §6b is an honest
Phase-5 spec (per-def fate table, phantom names, placement matrix, doc-vs-landed
divergences, §7.2 fork decision rule, member-def host-verb residual); the `==
false` goal-trap is documented with both live broken defs confirmed
(`mind.vagent:286–288` never returns `true`; `arbitration.vagent:122` dead
then-block → unconditional `false` — comparison lowering yields the right
operand on success and fails on mismatch, `compiler.cpp:3156–3160`); the three
truthiness tiers are stated correctly (`boolGate` Bool-only,
`compiler.cpp:641–646`; match-arm `where` strictest single `l cmp r`,
`compiler.cpp:1292–1307`; decl-level lenient via `condition(…, true)`,
`checker.cpp:1815–1833,2888`); `Some(?code)` payload pattern is real
(`checker.cpp:2169–2182`); `kR1AstKinds`=91 with `"program"`/`"import"` as the
structural tags (`r1_ast.hpp:13–115`); `OpcodeKind`=68 counted;
`isReservedWord`=69 names counted (`token.cpp:9–79`); phantom `bal`/`tab_end`
confirmed (checker-admitted `checker.cpp:1114–1123`, absent from the lowered
list `compiler.cpp:313–315`); member-def `DeclKind::Method` gets no `emitSpine`
(`decls.cpp:1869–1904`) and `bodyHasHostVerb` suppresses `image.stubbed`
(`decls.cpp:243`); `holds` is maintain-only (`checker.cpp:3513–3527`); placement
matrix verified (`on` member-only `parser.cpp:839`, `goal`/`plan` top+member
`:853–856`, `predicate`/`question`/`event`/`record` top-level-only via
`:896`); `evaluate_precondition` is a zero-caller identity
(`arbitration.vagent:81–83`, no call sites); `parser.vagent:48` inline `?`-scan
and `upto`'s single bounded use (`lexer.vagent:185`) confirmed; Appendix A
exists and all `§3.4` references are gone.

## Status of previous BLOCKING/MAJOR findings (Rounds 2+ only)

- R2.1 (§5 `classify_statement_kind`/`classify_decl_kind` prescribed nonexistent
  `decl.module`/`decl.import`/`stmt.*`/`decl.unknown` tags): **RESOLVED** — the
  row now reads "redesign, don't convert — these tags don't exist in
  `kR1AstKinds`; re-derive against the real structural tags or mark `//
  reserved` (module/import are program-level, marshalled as bare `"import"`
  cells, `parser.cpp:330–333`)" (plan line 281). Verified `parser.cpp:330–333`
  (`acceptWord("module")`/`word("import")` produce `program.module`/`Import`,
  not decls) and `r1_ast.hpp:109–110` (`"program"`/`"import"` structural tags).
  §7 (lines 426–428) and Appendix A (line 532) now consistently name all four
  invented tag families as non-canonical; P-R2 says "redesigned against real
  `kR1AstKinds` (not converted)". The keyword→tag mapping decision is correctly
  left to the oracle-guided re-derivation rather than asserted.
- R1.B1, R1.M1–R1.M5 (verified RESOLVED in R2): remain resolved — Track B still
  correctly gated on `U-1` with the `Some(?code)` payload fix; no `or`-for-`|`
  suggestion; dead-code reframing and transitive classification intact; opcode
  wildcards specified per row; stale-vocabulary survey covers all 13 modules;
  three-tier guard statement present.

## BLOCKING

None.

## MAJOR

None.

## MINOR

### 1. (§5 line 276; Appendix A line 539) Two malformed/truncated table cells remain

- Line 276 (`emit_binary_opcode`): `` `"&&"`/\`" `` — the stray `\`"` persists
  from R2 MINOR-1 and the `"||"` arm reference is still lost (verified
  `emitter.vagent:154–155` has both dead arms). The `is_keyword` half was fixed
  by rewording; this one wasn't.
- Appendix A line 539 (precedence row): the notes cell is truncated mid-cell —
  "13 levels; `?` scan at level 2 (below \`" then padding. The intended
  completion (presumably "below `|`/assignment" per
  `agent-language.md:1387–1401`) is missing; renders a dangling escape.

**Fix:** line 276 → `` drop arms for non-existent `"&&"`/`"||"` `` (or reword
to "the dead `&&`/`||` arms"). Line 539 → complete the parenthetical, e.g. "`?`
scan at level 2, below `|`".

### 2. (§5 line 277) `emit_unary_opcode`/`is_jump`/`is_terminal` still defer wildcard semantics "per site"

R2 MINOR-5 residual: the row still says `` `_ =>` per site `` while the plan's
own §5 verification caveat (lines 311–312) requires each conversion to state its
wildcard semantics. The answers are already determined: `is_jump_opcode`/
`is_terminal_opcode` (`emitter.vagent:164,170`) are `Int`→`Bool` → `_ => false`;
`emit_unary_opcode` (`:159–162`, `else "#NOT"` silent fallback) has the same
collision smell as `opcode_kind` → `_ => fail` for consistency.

**Fix:** replace the cell with "`is_jump`/`is_terminal` → `_ => false`;
`emit_unary_opcode` → `_ => fail` (was silent `"#NOT"` fallback)".

### 3. (§4 line 242) Contingent Track-B `match` sketch uses `,` arm separators — not legal syntax

`match byte_at(c,0) with { none => false, Some(?code) => … }` separates arms
with `,`, but `Parser::separators()` accepts only `Newline`/`Semicolon`
(`parser.cpp:208–210`; the arm loop at `:1503–1520` calls `separators()` then
`pattern()` — a `,` is a parse error). The disposition's "match arm separators
are `;`/newline not `,`" fix didn't reach this sketch. Line 73's
`=> body, …` is prose ellipsis — borderline, but worth a glance since it models
the same form.

**Fix:** write the sketch multi-line or `;`-separated:
`match byte_at(c,0) with { none => false; Some(?code) => … }`, or add "(arms are
newline/`;`-separated)".

### 4. (§2 lines 51–53) `Bool`-producer enumeration still reads exhaustive but omits two producers

R2 MINOR-3 residual: the sentence now adds `and`/`or`/`bool_not`/`match` arm
(disposition fix applied) but still omits `map.has`/`map.contains` — verified
`named("Bool")` (`checker.cpp:1577–1585`) — and `== true`-style comparisons on
`Bool` operands (operand-typed `Bool`). The list is stated as exhaustive ("A
`Bool` value is produced by…") and §6a leans on it for the "only total Bool
materialization" claim.

**Fix:** "A `Bool` value is typically produced by…" or append "`map.has`/
`contains`, and comparisons whose operands are already `Bool`".

### 5. (§6a line 337, with line 349) "guard positions" overbroad; stray space in value-position list

The goal-native use-list says "`if`/`while`/`&`/`|`/`not`/guard positions" — but
match-arm `where` is a guard position where a bare def call is *refused* (the
guard must be a single `l cmp r` comparison, `compiler.cpp:1292–1307`; §2's own
strictest tier). Decl-level/handler/plan/await guards are lenient and do accept
it — qualify the list as "decl-level and handler guards (not match-arm `where`,
which requires a comparison)". Otherwise an implementer converting a
condition-only classifier and dropping it into a match guard hits a refusal the
§6a text implicitly permitted. Line 349 also has a cosmetic "`and`/ `or`" stray
space.

**Fix:** "…`if`/`while`/`&`/`|`/`not` and decl-level/handler guards (match-arm
`where` still requires an explicit comparison)"; fix the spacing.

### 6. (Appendix A lines 538, 543–546) Disposition-accepted `in_class`/`scan_class` semantic caveats absent

The R2 disposition recorded four semantic caveats "in Appendix A"; two landed
(`find`/`upto` non-generator semantics at :536; 69-word `isReservedWord` oracle
at :534/282) but the `in_class`/`scan_class` pair did not: the pure-goal
alternative `c ? any(set) & true | false`, the `&pos`=1 precondition, the linear
`Str`-charset cost, and `scan_class`'s `| ""` total-vs-failing variant appear
nowhere (the char-classes row :538 covers only the set divergence and `#`
comments; the caveats paragraph :543–546 lists four unrelated items). Appendix A
is billed as "the contract a future `std:chars`/`std:scan` module owns" — these
are exactly the cost/precondition facts that contract needs.

**Fix:** add one line to the char-classes row or the caveats paragraph naming
the four items above.

VERDICT: CONVERGED
