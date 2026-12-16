# Round 2 critique: ZigZag (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root. Tally: 0 BLOCKING, 2 MAJOR, 4 MINOR.

## Status of previous BLOCKING/MAJOR findings (Rounds 2+ only)

- R1.1 (§4 Track B `byte_at(c,0)?` soft-unwrap rebuilds the WS2 defect): **RESOLVED** — Track B is
  removed from committed scope and gated on `U-1` (plan §4, lines 219–226); the broken
  `byte_at(c,0)?` + `code == none` sketch is gone entirely, and the P0 `byte_at` probe is dropped
  (§8, line 376). Char-class membership stays on `in_class`-on-`?` as ruled. *The contingent
  replacement sketch introduced a new defect — see MAJOR-1 below.*
- R1.2 (§5 `Map` candidates are literal→literal dispatch): **RESOLVED** — §5 now states the rule
  correctly ("literal→literal / kind-tag / opcode dispatch → `match` … `Map` only for genuinely
  mutable or name→value tables", lines 246–250); `opcode_kind`/`opcode_name`/`emit_*`/`is_*`/
  `classify_*`/`decl_disposition` are all in the `match` table with mandatory `_ =>`/exhaustiveness
  arms and the `#ADD`-collision → `_ => fail` fix (lines 254–269); the `Map` table is reduced to
  "(none currently)" plus a match-preferred `operator_precedence` (lines 271–276); the per-call
  ~3N-cell + O(N log N)-link rebuild cost is priced (lines 85–87, 246–247). Verified: scalar `match`
  lowers to an Eq/Branch chain minting no `Choice`/`Fail` (`compiler.cpp:1269–1271`), so the
  zero-cell/no-fan-in claim holds; no proposed topology writes a second posward/negward neighbor on
  any `(cell, dim)`.
- R1.3 (§6b "belief substrate does not exist yet" — it exists in `meta.cpp`): **RESOLVED** — §2
  (lines 106–110), §5 slot-table paragraph (lines 278–286), §6b (lines 317–327), the phasing table
  (line 381) and §9.4 (line 404) all now cite the *existing* substrate and justify deferral by 5.2
  dispatch + agent-cell binding. Spot-verified: `beliefBank` mints predicate banks on
  `findOrMintDimension("d.belief")` and rankTail-appends on `+d.clause` (`meta.cpp:967–988`);
  `believe` links `+d.clause`/`+d.grab`/`+d.source`/`+d.evidence` (`meta.cpp:1074–1117`);
  intentions ride `varsRecord` `d.vars`→`d.values` (`meta.cpp:1364–1419`); `believes`/`believe`/
  `forget`/`revise` are live forms (`executor.cpp:1615,1735–1753`). All plan citations accurate.

## BLOCKING

None. Committed scope is `.vagent`-source-only: `match` allocates no durable structure, the only
surviving `Map` mention is hypothetical ("(none currently)"), the deferred belief/intention targets
are *existing* `d.*` ranks (rank membership, not fan-in), `parse_path_head` moves to the filed
dimension vocabulary, and no foreign serialization (JSON/blob/side-table) is introduced anywhere in
the plan.

## MAJOR

### 1. (§4 Track B contingent form, lines 222–226) `?code` binds `Opt<Int>`, not the `Int` payload — and both alternatives presume U-1 resolution (a)

**Problem:** The contingent revival sketch offers `match byte_at(c,0) with { none => false, ?code => … }`
as the `match` alternative. But `?code` is a *logic variable* pattern, not an Opt-payload pattern:
the parser strips the `?` sigil into `ExprKind::LogicVariable` (`parser.cpp:996–1001`), the checker
binds it to the **whole scrutinee type** — `armEnv["code"] = {targetType}` where `targetType` is
`Opt<Int>` (`checker.cpp:2095–2100`) — and it counts as an unguarded wildcard (`hasWildcard = true`).
The arm body `code >= 48` then compares `Opt<Int>` to `Int`, which `expectType` refuses
(`checker.cpp:2424–2439`) — the sketch cannot checker-pass under the Opt-preserving U-1 resolution.
The canonical, tested Opt-payload pattern is `Some(?code)` (or `Some(code)`): the `Some` ctor arm
re-checks its child against the Opt's argument type (`checker.cpp:2169–2179`) and `emitPatternTest`
gates on `#OPT_IS_SOME` then binds the payload cell (`compiler.cpp:2771–2787`); the checked-in
battery uses exactly `match o with { Some(?x) => { x } ; none => { 0 } }`
(`vagent_checker_test.cpp:2163–2173`, `vagent_compiler_test.cpp:1747`). Compounding it: **both**
contingent alternatives silently presume U-1 resolves toward Opt-preserving semantics (resolution
(a) in `…implementation-plan.md:1717–1728`). Under resolution (b) — ops fail-on-bad-input, checker
`Int` — `none` is not a legal pattern (`checker.cpp:2113–2120` expects `absent` vs an `Opt` target;
`compiler.cpp:720–724` refuses "'none' pattern requires an Opt subject"), `!= none` is ill-typed,
and `!` requires an `Opt` operand — neither sketch survives. The plan does not say the revival form
differs per resolution.

**Evidence:** Plan lines 222–226 ("or `match byte_at(c,0) with { none => false, ?code => … }`");
`parser.cpp:996–1001`; `checker.cpp:2095–2100,2169–2179,2424–2439`; `compiler.cpp:2771–2787`;
`vagent_checker_test.cpp:2163–2173`; `…implementation-plan.md:1717–1728` (U-1's two resolutions).

**Fix:** Replace the match alternative with `match byte_at(c,0) with { none => false, Some(?code) => if code >= 48 … }`
— `Some(?code)` binds `code: Int` and satisfies the Some+none exhaustiveness pair
(`checker.cpp:2780–2800`). Add one sentence noting the contingent form presumes U-1 resolution
(a); under (b) the honest revival is `if`-wrapped comparisons letting the `if`→`Choice` else-arm
absorb the goal failure (no `let`-bound `byte_at`, per the WS2 rule the plan itself states at
lines 197–202). (Disclosure: the `?code` sketch originated as my R1 suggested fix — the `?var`
pattern binds the whole scrutinee, not an Opt payload; `Some(?var)` is the payload form.)

### 2. (§5 `classify_*` row, line 263) "add real `decl.module`/`decl.import`" — neither tag exists; they are R1-flagged *invented* tags

**Problem:** The wildcard-semantics cell instructs: "fix `"decl.method"`→`decl.fn`, **add real
`decl.module`/`decl.import`**". `decl.module` and `decl.import` are not real tags: `kR1AstKinds`
(`r1_ast.hpp:13–115`) carries exactly the 19 `DeclKind` spellings (`decl.agent`…`decl.lifecycle`,
`ast.hpp:210–230`) — there is no `DeclKind::Module`/`Import` — and the structural tags are bare
`"program"`/`"import"`/`"param"`/`"plan.arm"`/`"contract"`/`"goalclause"` (`r1_ast.hpp:108–114`).
`module`/`import` are program-level syntax, not declarations: `program.module` is a string field
(`parser.cpp:330`) and imports marshal to bare `"import"` cells (`r1_ast.cpp:851,1085`). Round-1
critics already ruled these invented: r1-ergo (`r1-ergo.md:162–164`: "neither exists in
`kR1AstKinds`; the real structural tags are `"program"`/`"import"`") and r1-codebase
(`r1-codebase.md:269`: "`decl.module`/`decl.import`/`decl.unknown` … non-R1"); the disposition
accepted them as stale-vocab fixes (`r1-disposition.md:104,208`). The revision regresses: §7
(line 347–348) still correctly lists `decl.module`/`decl.import` among the *wrong* tags, so §5 now
contradicts §7 and would direct an implementer to emit two non-canonical tags — the exact defect
class WS3 exists to remove. `decl.unknown` (the classifier's else-arm, `parser.vagent:150`) and the
`stmt.*` taxonomy are likewise non-R1 and unaddressed by the row's fix text.

**Evidence:** Plan line 263 vs lines 347–348; `r1_ast.hpp:89–114`; `ast.hpp:210–230`;
`parser.cpp:330`; `r1_ast.cpp:851`; `parser.vagent:144–151`; `r1-ergo.md:162–164`;
`r1-codebase.md:269`; `r1-disposition.md:104,208`.

**Fix:** Reword to: "…fix `"decl.method"`→`decl.fn`, `"decl.behavior_use"`→`decl.behavioruse`,
and **remove** `decl.module`/`decl.import`/`decl.unknown` — `module`/`import` are program-level
syntax (`program.module`, structural `"import"` nodes), not `DeclKind`s; classify them outside the
`decl.*` space or map `import`→`"import"`." Apply the same invented-tag sweep to the `stmt.*`
fallbacks (`stmt.expr`/`stmt.fail` etc.) or record them as the module's internal taxonomy
deliberately distinct from `kR1AstKinds`.

## MINOR

### 1. (§4 lines 236–237, §5 line 275) `operator_precedence` keeps a `Map<Str,Int>` alternative for literal→literal dispatch

**Problem:** §4 offers "`match` … **or** `Map<Str,Int>` + `m.get(op) ?? 0` if a name→value table is
preferred", and §5's Map row repeats "`Map<Str,Int>`+`m.get(op) ?? 0` acceptable if hoisted to agent
`var`". `operator_precedence` is op-string→Int — squarely literal→literal — so per the plan's own
rule and the R1 M-B ruling it is `match`-only; "acceptable if hoisted" keeps a priced-but-unjustified
`Map` path alive for a constant table (and a per-instance `var` map is the wrong shape for a pure
function, as R1.2 noted). `m.get(op) ?? 0` is at least the future-proof spelling — good.

**Fix:** Make `match` the sole recommendation ("`Map` only if a *mutable* name→value store ever
materialises — none does"); if the `Map` escape hatch is kept, state the hoisting target
(agent `var`, per-call rebuild avoided) and the pricing explicitly.

### 2. (§5 line 269) `fragment` row is a stub — "match per site" names no functions

**Problem:** The `expand` row names its fixes (`"paren"` tag, `SystemDimensions` re-encode); the
`fragment` row says only "spec → cell/op | `match` per site". R1-zigzag MINOR-1 asked for
expand/fragment coverage; expand got specifics, fragment didn't — `is_pure_descriptor`/
`is_closed_descriptor` (`fragment.vagent:21–27`), `validate_descriptor_invariants` (`:51–62`) and
the `Opt` flow in `build_and_register` (`:64–81`, the `!= none`/`!` idiom Track B now cites) are
the actual dispatch sites an implementer must find unaided.

**Fix:** Name the fragment defs and their wildcard semantics like the other rows (or fold them into
the P-R6 description with line refs).

### 3. (§3.4 lines 173–174, §9.5 lines 405–406) `std:chars` "manifold module" still doesn't pin the rank topology

**Problem:** R1 MINOR-3 asked that the future module file canonical char-sets/keywords as
vocabulary cells on a `d.*` rank (the `d.ast.kinds`/`mintOpcode` precedent —
`r1_ast.cpp` `ensureR1AstVocabulary`, `vortex_vm.cpp:148–157`) resolved by rank walk, not as
`Str`-literal `Map`/`match` tables that would drift a fifth time. The revision says only "a
`std:chars`/`std:scan` **manifold** module once 5.2 lands" — the right direction but not the
contract: "manifold module" could still be implemented as literal tables inside `.vagent` source.
Char-class *sets* may stay `Str` content; the *keyword* vocabulary and name→kind classification
should resolve against filed ranks.

**Fix:** One sentence: "When `std:chars` lands, file the canonical keyword/char-class vocabulary as
cells on a `d.*` rank resolved by rank walk (the `d.ast.kinds` precedent); `Str`-literal
`match`/`Map` tables are interim only, anchored by the §3.4 oracle-generated appendix."

### 4. (§5 table, lines 258 and 264) Two malformed GFM rows — truncated cell and unescaped `|` splitting cells

**Problem:** Line 258 (`emit_binary_opcode`): the wildcard cell is truncated mid-escape —
`` `_ => fail`; remove dead `"&&"`/\`" `` — the `"||"` arms note and closing are cut off. Line 264
(`is_keyword`): `` **30** `|`-disjuncts `` contains an **unescaped pipe inside a code span**; GFM
splits table cells on `|` even inside backticks, so the row renders an extra column (`**30** \`` /
`` `-disjuncts `` / `word → Bool` shifted right). Same defect class as the R1 "malformed GFM table
cell" that was fixed once already.

**Fix:** Line 258: restore `` remove dead `"&&"`/`"||"` arms `` (or whatever the intended note was).
Line 264: escape the pipe — `` **30** `\|`-disjuncts ``.

VERDICT: NOT CONVERGED
