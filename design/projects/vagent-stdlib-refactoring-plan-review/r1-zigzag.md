# Round 1 critique: ZigZag (design/vagent-stdlib-refactoring-plan.md)

Paths below are relative to the repo root. Tally: 0 BLOCKING, 3 MAJOR, 5 MINOR.

## BLOCKING

None. The committed scope — `.vagent`-source-only dedup/idiom cleanup verified by checker-clean +
R1-parse — does not violate the strict two-degree rank invariant, and the plan's hardest topology
decision (deferring the `b*`/`i*`/`s*` slot tables to real stores) is the correct one.

Verified against the invariant `A.pos(d)=B ⇔ B.neg(d)=A`:

- **`match` conversions allocate nothing and write no links.** The plan states `match` "lowers
  deterministically (no choice points)" (plan §2, line 58) over `StrLit`/`IntLit`/
  `BoolLit`/`none`/`?var`/`_`/ctor patterns (line 57). Pure dispatch, no manifold footprint.
- **`Map{…}` literals are cell graphs, not foreign serialization, and cannot fan in.** A literal
  lowers to `#MAP_CREATE` + N×`#MAP_SET` (`compiler.cpp:4393-4425`); `mapSet` writes every edge
  through `ArenaManifold::link`, which "writes both reciprocal ends (RL1)"
  (`arena_manifold.hpp:728-741`). Key cells carry the `Str`/scalar as `PrimediaSpan` content, value
  cells are minted fresh per entry (`vortex_stdlib.cpp:4621-4625`, `valueCell`), and the AVL shape
  rides orthogonal dims `d.grab`/`d.step`/`d.left`/`d.right`/`d.height` with `d.values` key→value
  edges (`vortex_stdlib.cpp:4356-4470`). Because every key and value is a freshly minted cell, no
  cell is ever the posward neighbor of two parents on any dim — the 2-degree bound holds by
  construction. The Str char-class/keyword literals are legitimate scalar content (the same text the
  lexer produces), not structure smuggled into a blob.
- **Many-to-one does not arise in the proposed tables, and the correct primitives exist for when it
  does.** Beliefs are many-clauses-under-one-predicate-bank — a `+d.clause` *rank*
  (`meta.cpp:1086-1088` rankTail-appends clause cells), which is exactly rank membership, not
  fan-in. Shared *identity* (one cell referenced from many places) is `d.clone` view cells —
  entanglement/shared-pointer identity was deleted for this reason
  (`vortex-hyperstructural-runtime.md:740+`, §5.2). Neither is needed by `Map` literals.
- **The slot-table deferral preserves the belief/intention substrate on `d.clause`.** The
  `b*`/`i*`/`s*` vars are unrolled scalar fields with no dims, ranks, or hypertime identity
  (`mind.vagent:11-66`, `arbitration.vagent:15-62`, `resolve.vagent:12-43`). The plan correctly
  refuses to "half-convert these to `Map` and call it goal-based" (plan line 248) and names the
  right targets — `predicate`/`believe`/`holds believes` over `d.clause` ranks, engine records for
  intentions/scopes. See MAJOR-3 for the one correction needed.

## MAJOR

### 1. (§4 Track B, lines 180-188) `byte_at(c,0)?` soft-unwrap fails the goal on `none` — rebuilds the WS2 defect

**Problem:** The Track B exemplar unwraps `byte_at`'s `Opt<Int>` with postfix `?`, then tests
`code == none`. But `opt?` is *goal-directed soft unwrap*: "Some yields the payload, none fails the
goal" (`compiler.cpp:2964-2968` — `#OPT_IS_SOME` gates the unwrap arm "against the shared fail
continuation … failure IS the none semantics here"). On an empty string `byte_at` returns `none`, so
`byte_at(c,0)?` **fails the goal**; the `let code := …` initializer fails and `is_digit("")`
propagates failure to the nearest enclosing choice point instead of returning `false` — the exact
"Failure propagates, it doesn't return `false`" defect the plan diagnoses at lines 156-159. The
`if code == none` arm is unreachable dead code, and since `code` is the unwrapped `Int` payload the
comparison is at best ill-typed. Stripped of the unwrap, `code: Opt<Int>` makes `code >= 48`
ill-typed instead — the example cannot checker-pass as written either way. This is the same class of
bug as the `let res := c ? any(SET)` idiom WS2 exists to remove, reintroduced through the `?`-unwrap
door.

**Evidence:** Plan lines 181-187:

```vagent
def is_digit(c: Str): Bool {
  let code := byte_at(c, 0)?        // soft-unwrap; none on empty → else arm
  if code == none then false
  else if code >= 48 then if code <= 57 then true else false
  else false
}
```

The comment "none on empty → else arm" misdescribes soft-unwrap: none produces goal failure, not a
value the `if` can test. `compiler.cpp:2964-2977` (`SoftUnwrap` lowers to an `#OPT_IS_SOME` gate
branching to `cells_->fail`). Plan line 206 half-anticipates this — "`Opt<Int>` unwrap in member-def
position is unproven" — but the P0 probe checks that the def *compiles/runs*, not that the none-path
returns `false`; the semantic defect survives a passing probe.

**Fix:** Keep the `byte_at` range-test idea; replace the unwrap with `match`, which the plan itself
establishes as deterministic and choice-point-free (plan §2, line 58) and which supports
`none`/`?var` patterns (line 57):

```vagent
def is_digit(c: Str): Bool {
  match byte_at(c, 0) with {
    none => false,
    ?code => if code >= 48 then if code <= 57 then true else false else false
  }
}
```

`none` is a real pattern arm (no goal failure), `?code` binds the `Int` payload, and the range test
stays a pure `Int` comparison — no scan machine, no choice point, and `false` is actually returned.
Refused alternative: `let code := byte_at(c,0)` then a `code == none` guard with `code?` unwrap in
the else branch — it works but re-unwraps and is more verbose; `match` is the idiomatic form WS3
already prefers. Update the Track B template and the §4 "Verification" note so the probe asserts
`is_digit("")` returns `false` (a value), not merely that the def runs.

### 2. (§5 "Map candidates", lines 233-237) Every listed `Map` candidate is literal→literal dispatch — `match`, not `Map`

**Problem:** The plan's own rule is "Convert literal→literal dispatch to `match`; name→value tables
to `Map`" (lines 213-214). All four `Map` candidates violate it: `operator_precedence`
(op-string→Int), `opcode_kind`/`opcode_name` (Str↔Int), and `decl_disposition`
(`"decl.*"`→`"lower"/"stub"/"refuse"`) are fixed finite domains of *literal* keys mapping to
*literal* values — exactly `match`'s `StrLit`/`IntLit`/`_` pattern grammar. A `Map{…}` literal is
not a cheap table: `emitMapLiteral` lowers it to `#MAP_CREATE` + N×`#MAP_SET`
(`compiler.cpp:4388-4425`), and each `mapSet` mints fresh key/value/height cells and performs O(log
N) reciprocal link writes plus AVL rotations (`vortex_stdlib.cpp:4320-4470`). For `opcode_kind`'s
~68 entries that is ≈200 cells and several hundred link writes **rebuilt on every call** — versus
`match`, which allocates nothing and lowers deterministically (plan line 58). There is no
amortization: the literal is reconstructed per invocation, so `Map` pays full construction cost
*and* still does a lookup. The only topology that would justify `Map` — a table built once and
shared — is unavailable here: member `def`s rebuild per call, and a mutable `var` map would be
per-instance state for an immutable lookup, the wrong shape for a pure function. Pricing per the
standing rule: `match` ≈ N comparisons / 0 cells; `Map<Str,Int>` literal ≈ 3N cells + O(N log N)
link ops per call.

**Evidence:** Plan lines 233-237 (the `Map` table) vs lines 213-214 (the rule it breaks);
`compiler.cpp:4393-4425` (`emitMapLiteral`); `vortex_stdlib.cpp:4320-4470` (`mapSet` AVL);
`vortex_stdlib.cpp:4621-4625` (`valueCell` mints a fresh cell per value — per-entry cost, no
sharing). Secondary, and worse for opcodes specifically: the opcode vocabulary *already lives as
manifold cells* — `mintOpcode` stores `int64(OpcodeKind)` scalar bits plus an optional `"#NAME"`
content label (`vortex_vm.cpp:148-157`), and `getOpcodeKind` reads them back
(`vortex_vm.cpp:177-187`). The runtime even keeps a C++ `opcodeMap_` side table
(`vortex_vm.hpp:324`, consulted first at `vortex_vm.cpp:178-181`) — the very pattern the standing
rule warns against, in existing code this plan can't touch. A `Map<Str,Int>` literal would be a
*fourth* hand-maintained copy (after the `OpcodeKind` enum, the minted cells, and `opcodeMap_`) and
inherits exactly the staleness the plan flags at lines 316-317 ("57 entries vs the live 68-op
enum").

**Fix:** Reclassify all four as `match` candidates and delete the `Map` table (keep `Map` only for a
genuinely runtime-keyed, build-once table — none exists in WS3). Emit e.g.
`match name with { "#ADD" => 0, … , _ => <honest refusal> }`. Two cautions carry over:
`opcode_kind`'s unknown→`0`=`#ADD` collision (emitter.vagent:76) must become an honest
refusal/`none`, not a `match` arm returning 0; and the arm list must be regenerated from the live
`OpcodeKind` enum (`vortex_vm.hpp`) or marked generated — a `match` table is still a hand copy and
drifts identically (plan §7, lines 316-317). Refused alternative: two `Map`s or Map+inverse-walk for
the bidirectional opcode pair — two per-call AVL rebuilds where two `match`es cost zero cells. If a
future need for a *shared* lookup table arises, its honest home is a `d.*` vocabulary rank (see
MINOR-3), not a per-call literal.

### 3. (§6b, lines 283-285) "the rank-based belief substrate that does not exist yet" — it exists in `meta.cpp`

**Problem:** The deferral decision is correct, but its stated justification is factually wrong and
could mislead Phase-5 into rebuilding working substrate. The rank-based belief/intention/scope
substrate the plan names as the target **already exists and is exercised**:
`MetaRuntime::believe`/`believes`/`forget`/`revise` implement exactly the `+d.belief` bank →
`+d.clause` rank → `+d.grab` term-head topology with `+d.source`/`+d.evidence` provenance
(`meta.cpp:967-1149`); intention records ride `d.vars`/`d.values` fields on intention cells reached
via `+d.intention`/`+d.subgoal` (`meta.cpp:1364-1419`, `adoptGoal`); and the language forms are
wired — `believe`/`forget`/`revise` verbs (`executor.cpp:1735-1753`), `holds believes`/`believes`
conjuncts (`executor.cpp:1615`, `:3176-3184`; `kR1AstKinds` `"believes"`/`"for.believes"`,
`r1_ast.hpp:48,76`). What does *not* exist is the reachability the plan elsewhere names correctly:
member-`def`/cross-module dispatch (the §5.2 residual, plan lines 19-22) and an agent-cell binding
for the stdlib `agent` decls so `binds_.agentCell` (`meta.cpp:969`) resolves. "Substrate does not
exist" conflates the two and hides that the ZigZag topology is already built — a Phase-5 implementer
reading this could conclude they must construct belief banks from scratch rather than migrate `b*`
slot accesses onto `believe`/`holds believes`.

**Evidence:** Plan lines 283-285: "…over `d.clause` ranks — **but that requires the rank-based
belief substrate that does not exist yet**". Contrast `meta.cpp:967-988` (`beliefBank` mints
predicate banks on `findOrMintDimension("d.belief")`; `believes` walks `rankAfter(…, d.clause)`),
`meta.cpp:1074-1117` (`believe` rankTail-appends clause cells on `+d.clause`, links `+d.grab` term,
`+d.source {peer,turn}`, `+d.evidence`), `meta.cpp:1364-1384` (`intentionField`/`setIntentionField`
over `varsRecord` `d.vars`→`d.values`), `meta.cpp:1397+` (`adoptGoal`). Design docs agree the
substrate is specified: `vortex-hyperstructural-runtime.md:1064-1085` (`d.clause` predicate-clause
rank), `:973-1000` (`d.stdlib` module rank, `d.vars`/`d.values` symbol resolution).

**Fix:** Reword §6b to: "…the rank-based substrate exists — `MetaRuntime` already files beliefs on
`+d.belief`/`+d.clause` and intentions on `d.vars` records (`meta.cpp:967-1419`), and
`believe`/`holds believes` are live language forms (`executor.cpp:1615,1735-1753`). What is missing
is member-`def` dispatch (5.2) and an agent-cell binding for the stdlib `agent` decls, so the
slot→rank *migration* — not the substrate — is the Phase-5 item." This also sharpens WS4b's
done-condition: the work is rewriting `b*`/`i*`/`s*` slot accesses onto
`believe`/`holds believes`/intention-record equivalents once defs can reach them — a migration onto
existing ranks, not a build.

## MINOR

### 1. (§5 WS3 tables, lines 218-237) `expand.vagent`/`fragment.vagent` absent from conversion scope; `expand` uses an invented `"paren"` tag

**Problem:** The WS3 `match`/`Map` tables enumerate emitter/ast/checker/parser/lexer/decls but omit
`expand.vagent` and `fragment.vagent`, which contain the same dispatch shapes: `expand.vagent:12-25`
(`is_static_node`/`is_splice_node`/`is_cells_node` kind-string classifiers), `:31-39`
(`parse_path_head` — a `d.*` dimension-name table:
`"d.values"`/`"d.step"`/`"d.grab"`/`"d.vars"`/`"d.spin"`), `:52-56` (`can_peel_splice` checking
`"call"`/`"paren"`), and `fragment.vagent:51-62` (`validate_descriptor_invariants` if-chain).
`expand`'s `"paren"` is not a canonical R1 kind — `kR1AstKinds` (`r1_ast.hpp:13-115`) contains no
`"paren"` — the same invented-tag class §7 flags for `ast.vagent`. Leaving them unconverted
preserves the divergent-vocabulary problem WS1 exists to remove, and `parse_path_head` is precisely
a dimension-name table that should be checked against the minted `d.*` vocabulary
(`vortex_core.cpp:52-75`) rather than a parallel string list.

**Evidence:** Plan §5 tables lines 218-237 (no expand/fragment rows); `expand.vagent:52-56`;
`r1_ast.hpp:13-115` (no `"paren"`); `vortex_core.cpp:52-75` (canonical `d.*` mint list).

**Fix:** Add expand/fragment rows to the WS3 tables (`is_*_node`/`can_peel_splice` → `match`;
`parse_path_head` → validate against the `d.dims` rank or mark canonical) or state explicitly why
they're excluded. Correct `"paren"` → the real kind, or drop the arm if no AST node carries it
(parenthesized exprs typically produce no node).

### 2. (§5 `Map` candidates / §9.3) `Map` persistence & provenance semantics unspecified

**Problem:** The plan never states whether a `Map{…}` built inside a member `def` is ephemeral
per-call working state or promotable durable structure. It matters for ZigZag: the map's cells *do*
fold cleanly — every key/value/tree link is an `ArenaManifold::link` reciprocal write
(`vortex_stdlib.cpp:4356-4432`), i.e., `OpKind::Structure` ops that `Manifold::applyStructure`
replays (`manifold.hpp:11-13`; dimensions are cells on `d.dims`, `store-slice-convergence.md` R12
lines 502-534) — so a promoted map is legitimate manifold data. But if persisted it acquires
hypertime identity and needs provenance (which module/version minted it) and a `d.*` rank home; if
ephemeral it should be documented as ArenaManifold churn never promoted. The P39 relocation marks
(`vortex_stdlib.cpp:4326-4355`) already handle ephemeral Cell-valued payloads, so the machinery
exists — the plan just doesn't say which side of the ephemeral/persistent boundary these tables live
on.

**Evidence:** Plan §5 `Map` table lines 233-237 and §9.3 lines 349-350 — no lifetime/persistence
statement; `arena_manifold.hpp:24-28` (ephemeralBit; "promote() is the only way" across);
`manifold.hpp:11-13` (a cell is an operation; positions are Structure ops).

**Fix:** Add one sentence to §5/§9.3: "Lookup tables built inside member `def`s are ephemeral
ArenaManifold working state — never promoted; they carry no provenance because they are rebuilt per
call. If a table is ever hoisted to durable state it must be filed on a `d.*` rank with provenance,
at which point the vocabulary-rank form (MINOR-3) supersedes `Map`." (Moot if MAJOR-2 moves all
candidates to `match` — then state that `match` tables allocate nothing and have no persistence
question.)

### 3. (§9.5 / WS1.4, lines 129-131, 354-355) `std:chars` vocabulary should target manifold ranks, not a fifth literal table

**Problem:** The plan correctly sequences "a documented appendix now, a `std:chars` module once 5.2
lands" (§9.5). But it doesn't say what *form* the module's tables take. The honest ZigZag target is
vocabulary-as-cells on ranks, not literal `Map`/`match` tables re-encoded in `.vagent` source —
there is direct precedent: `ensureR1AstVocabulary` files the 100 canonical `kR1AstKinds` on
`programRoot +d.ast.kinds` (`r1_ast.hpp:117-120`), and `mintOpcode` files opcode kind+name on cells
(`vortex_vm.cpp:148-157`). If `std:chars` lands as another hand-maintained literal table it becomes
the fifth divergent copy of the same vocabulary (after lexer/parser/ast/checker). Char-class *sets*
may stay `Str` content (they are scalar data, legitimately cell content), but the *keyword*
vocabulary and any name→kind classification should resolve against filed dimension/vocabulary ranks.

**Evidence:** Plan lines 129-131 ("Record the canonical vocabulary as the contract a future
`std:scan`/`std:chars` module will own") and 354-355; `r1_ast.hpp:117-120`; `vortex_vm.cpp:148-157`;
`vortex-hyperstructural-runtime.md:973-1000` (`d.stdlib` module rank, `d.vars`/`d.values` symbol
resolution).

**Fix:** Extend §9.5/WS1.4: "When `std:chars` lands, file the canonical char-sets and keyword list
as vocabulary cells on a `d.*` rank (the `d.ast.kinds`/`mintOpcode` precedent), resolved by rank
walk — not as `Str`-literal `Map`/`match` tables that would drift a fifth time. Char-class
membership sets may remain `Str` content consumed by `byte_at`/`in_class`."

### 4. (§5 slot tables, lines 244-248; §8 P5 line 330) `Map<Int,…>` cannot express the slot records — deferral is necessary, not optional

**Problem:** §5 calls `Map<Int,Bool>`/`Map<Int,…>` "the mechanical near-term fix" for the
`i*`/`b*`/`s*` slots, and P5 leaves it "optional/deferred … only if P0 proves `Map` mutation in
member defs." But the slots aren't scalars: each `b*` slot is a six-field record
(`b1_active`/`_pred`/`_subj`/`_obj`/`_weight`/`_source`, `mind.vagent:12-17`), each `i*` a ten-field
record (`arbitration.vagent:16-26`), each `s*` a three-field record (`resolve.vagent:13-15`).
`Map<K,V>` values are scalar/cell payloads (`valueCell`, `vortex_stdlib.cpp:4621-4625`), not
field-records — a `Map<Int,…>` would have to map slot-id → some cell encoding the record anyway,
i.e., hand-roll the `d.vars`/`d.values` record shape `varsRecord` already provides
(`meta.cpp:727,1366`). So `Map<Int,…>` isn't merely semantically wrong (a fixed-domain table, plan
lines 243-244) — it's *inexpressible* for `b*`/`i*` without re-inventing records inside cells, which
is the layer-hazard the plan itself flags. Only `s*` (name/kind/depth) could conceivably flatten,
and even that loses the innermost→outermost rank discipline `lookup_kind` implements
(`resolve.vagent:119-130`).

**Evidence:** Plan lines 244-248, 330; `mind.vagent:12-66`; `arbitration.vagent:16-62`;
`resolve.vagent:13-43`; `vortex_stdlib.cpp:4621-4625`; `meta.cpp:1364-1384` (`varsRecord` field
access).

**Fix:** State plainly that `Map<Int,…>` is *inexpressible* for the multi-field slot records and
remove it as an option — P5 becomes "defer to Phase-5 substrate" unconditionally, with the target
topology named: beliefs → `believe`/`holds believes` over `+d.belief`/`+d.clause` (already in
`meta.cpp`), intentions → intention cells on `+d.intention`/`+d.subgoal` with `d.vars` records,
scopes → nested `d.vars`/`d.values` records or rank chains matching engine cursor scopes. This
converts an "optional" probe-gated item into the only honest path and frees a P0 probe slot.

### 5. (§4 Track A, lines 173-174) "Failure still propagates as goal-failure" misstates the `if`→`Choice` lowering

**Problem:** Track A's minimal idiom `if c ? any(SET) then true else false` is correct, but the
stated mechanism is imprecise. The `?`-scan's failure does not "propagate" past the `if` — the `if`
lowering pushes a `Choice` whose alternative is the else arm *before* emitting the condition
(`compiler.cpp:3249-3271`), so a failing scan backtracks into that `Choice` and yields `false` as a
real `Bool`. The doc's phrasing ("Failure still propagates as goal-failure, which is the *intended*
semantics — document that these defs are goal predicates, not pure functions") reads as if failure
escapes the def; it doesn't — the `if`'s own choice point converts it. This distinction is
load-bearing: it is exactly what makes Track A (`if` catches failure → `false`) safe while the WS2
`let`-init idiom (no enclosing `Choice`, failure escapes the def) and Track B's `?`-unwrap (MAJOR-1)
are broken. Getting the mechanism right is what tells an implementer *why*
`if <scan> then true else false` works but `let r := <scan>; if r…` does not.

**Evidence:** Plan lines 173-174; `compiler.cpp:3249-3271` (`if` → `ChoiceDepth`/`Choice`, else-arm
bound via `bindIn`, condition emitted under `cut(depth, onTrue)`); contrast `compiler.cpp:2964-2977`
(`?`-unwrap's none fails to `cells_->fail` with no local catcher).

**Fix:** Reword to: "Inside `if … then true else false` the `?`-scan's failure backtracks into the
`if`'s own `Choice` and produces `false` — the idiom returns a real `Bool`. Keep it only where the
whole body is that wrapper; a `let`-bound scan result still propagates failure past the def (the WS2
defect), so never bind a `?`-scan or `?`-unwrap to a name before testing it."

VERDICT: NOT CONVERGED
