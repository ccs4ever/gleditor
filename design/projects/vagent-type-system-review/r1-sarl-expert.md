# R1 review — SARL language expert

Lens: SARL's own type-system choices — nominal classes/interfaces, Java generics (invariant at
declaration), `Object` as the de-facto dynamic top type, bare `enum`s (explicitly *not*
object-oriented: "cannot define methods nor attributes", SARL Language Reference §Enumeration),
capacities as interface-like action specifications, annotation/decl-driven metamodel, and a type
surface that is deliberately boring: 8 primitives + object types (class, enum, annotation). Where
VAgent harmonizes with SARL the ledger is `design/vagent-agent-language.md` §8.10 and
`design/vagent-language- harmonization.md` §1; where it diverges, the divergence should be
*recorded*, not accidental. Code citations verified against the worktree; SARL facts cite the
published SARL 0.15 language reference.

## Verdict

Endorse **D2 in full, and D3 scoped to formalization** — reject D4-as-drafted and D5. From SARL's
perspective almost every VAgent divergence is a *justified* one: `Opt<T>` banishes the null/sentinel
discipline Java never fixed, tuples/records are the product types SARL gets from classes, and `Cell`
is the honest version of `Object` — a named, inspectable, opt-in boundary rather than an ambient
magic any. The real harmonization debt is not the divergences but the **accreted implementation
types** (`CellValue`, `ZigzagError`, `Result`, the `Option` alias, the `any`/`<any>` duality) and
the name-keyed `Type` fragility they expose. D4's payload-carrying `enum` is the one proposal that
is genuinely anti-SARL: SARL's own `enum` is a bare closed constant set, and VAgent already owns
both halves of the SARL answer — open nominal sums via `event extends` (the only subtyping,
`checker.cpp:729-734`) and closed sums via `Opt`/`Result`/`CellValue`/`Bool`. If an `enum` decl is
ever added it should be SARL-shaped: constants only.

## Carve-out adjudication

### Bugs (fix regardless of direction)

1. **`Option<T>` alias (A1) — BUG.** `isOptType` accepts `"Option"` (`checker.cpp:26-28`),
   `validateType` gives it arity 1 (`checker.cpp:864`), `compatible()` treats it as `Opt`
   (`checker.cpp:758-762`) — but `scalarType` matches only `"Opt"` (`compiler.cpp:64`) → `nullopt`.
   This is the purest violation of SARL's nominal discipline: *one name per type*. A second spelling
   that survives checking and dies at lowering is exactly the bug class a single-spelling rule
   prevents. Fix: delete the `"Option"` arm (zero users in tree) or normalize in `Parser::type()` so
   no downstream table ever sees the alias.

1. **`any`/`<any>` spelling duality (A2) — BUG.** One internal wildcard, two spellings: checker
   mints `Type{"<any>"}` (`checker.cpp:75`), compiler `resultType` produces `Type{"any"}`
   (`compiler.cpp:99,101,105,111`), and `scalarType` accepts both (`compiler.cpp:78`) — the dual
   acceptance is the tell that the boundary leaks. The concept is right (an unwritable wildcard
   quarantined to `run`'s arg list and `value_of`); the spelling split is not. Fix: `resultType`
   mints `"<any>"`; drop the bare-`any` arm.

1. **`promote` signature mismatch (D9) — BUG.** Checker:
   `(Cell, Opt<Int>) → Result<MicroVersion, ZigzagError>` (`checker.cpp:1245-1248`); compiler:
   `#ZZ_PROMOTE`, arity 1, result `Cell` (`compiler.cpp:359`). Two hand-maintained tables consulted
   at different phases disagree and both compile because the checked⊋lowerable gap lets it through.
   SARL/Java has one signature source (the class file); VAgent needs the checker table to be
   *derived from* or *checked against* the `moduleCall` table, not parallel to it.

1. **`builtinTypes` shadow list (G22) — BUG, and diagnostic of a deeper problem.** Only 15 names
   guarded (`checker.cpp:3793-3796`): `record Cell {…}`, `record Tuple {…}`, `record Result {…}`,
   `record Option {…}`, `record MicroVersion {…}` are all declarable, and each produces a
   `Type{name}` **indistinguishable from the builtin** in every name-keyed table — `compatible()`,
   `scalarType()`, `validateType`'s `user` arm. SARL types have *identity* (the `Class` object), not
   just spellings; VAgent's `Type{name, arguments[]}` (`ast.hpp:16-20`) is a spelling, and this bug
   is the proof. Cheap fix inside D2: extend the shadow list to every builtin spelling. The identity
   fix is D5 territory — don't build it now, but record that name-keyed types are the root fragility
   behind findings A1, A2, D9 and G22 alike.

1. **`checker.vagent` drift (G21/G13) — BUG-in-progress, the deepest debt.** The self-hosted checker
   is structural-only; its `is_subtype` treats `expected=="Cell"` as admit-anything — the *opposite*
   of C++ `expectType` (`checker.cpp:789-795` via `compatible` 754-788). This is the SARL-`Object`
   temptation realized as a bug: the moment a second implementation approximates the type rules,
   "Cell accepts anything" looks like a shortcut. It is not — it is the bug the C++ checker exists
   to prevent. Whatever direction is chosen, the staged checker must never grow an admit-anything
   `Cell` arm.

1. **`spawn`/`adopt` stale comment + `<range>` vestige (D10, C5) — BUG (minor).** `spawn`/`adopt`
   return bare `Agent`/`Intention` (`checker.cpp:3093-3097`); the `deliveryTarget` comment citing
   `Opt<Agent>`/`Opt<Intention>` yields (`checker.cpp:303-307`) is stale — the live driver is
   `parent: Opt<Agent>` (`checker.cpp:913`) and user `Opt`s, not spawn/adopt. `<range>` is dead:
   `Range` infers `List<Int>` (`checker.cpp:2555`) yet `scalarType` still maps it
   (`compiler.cpp:77`). Sweep both.

### Deliberate — documented or spec'd, keep

1. **`Cell` refuses implicit coercion (C8) — DELIBERATE, and the feature.**
   `def f(): Cell { ["a"] }` fails `expected Cell, got [Str]` (`expectType`, `checker.cpp:789-795`).
   SARL/Java's `Object` would accept this silently and pay later in `ClassCastException`; VAgent
   charges at construction. See the Cell/Object analysis below — this strictness is the whole point.

1. **Comparisons/`&`/`|` yield operand types, not `Bool` (E11, E12) — DELIBERATE, spec'd,
   INVARIANT.** The draft's T5 calls this "the goal-directed semantics leaking into the type
   system"; it is not a leak. Spec §8.2 states it outright: "`a < b` produces `b` or fails; `a == b`
   produces `b` or fails" (`vagent-agent-language.md:1332`), and the user guide devotes a section to
   it ("A comparison succeeds with its right operand… it does not convert the expression's value to
   a Boolean", `docs/vagent-user-guide.md:492-499`). `return right` at `checker.cpp:2512` is the
   *honest* typing of VM semantics — the compiler emits the RHS value on success. SARL's `==` is
   Java `boolean`; VAgent's is Icon/Vicon goal truth. Divergence already harmonized in §8.10's
   spirit (V14 row). The only gap is that §8.7's type table doesn't mention operator result types —
   fix is documentation, not semantics. **Do not "rationalize" this to `Bool`; that would break
   goal-directed truth.**

1. **`for` vs `deliveryTarget` Opt-peeling (E14) — DELIBERATE asymmetry, document the rule.** `for`
   requires bare `List`/`Map`/range (`checker.cpp:2986-3027`; spec §8.2:1372 "evaluates `e` … to a
   list, range or map") and refuses `Opt<List<T>>` outright; delivery positions (`emit … for`,
   `tell`, `drop`, `stop`, `ask` peer, `achieve` recipients — `checker.cpp:3065-3179`) peel *all*
   `Opt` layers (`deliveryTarget`, `checker.cpp:796-813`). These are different domains: iteration is
   strict (unwrap explicitly with `opt?` first — the idiomatic path), while delivery admits absent
   handles because `parent: Opt<Agent>` is a first-class binding. Not a bug; D2 should write the
   rule down: "`Opt` is peeled at delivery boundaries, never at iteration."

1. **`m[k]` read `Opt<V>` vs write-place `V` (E15) — DELIBERATE, coherent.** Read can fail (absent
   key) → `Opt<V>` (`checker.cpp:2589-2591`); write supplies the value and cannot fail → place type
   `V` (`checker.cpp:1791-1793`). This is Java's `get`→nullable vs `put`→`V` done *honestly* — the
   read's absence is typed, not nulled. Spec §8.7 already documents `map[key]?`/`!`/`get` (lines
   1618-1620). Document the asymmetry as principled; change nothing.

1. **`run` heterogeneous args + `<any>` quarantine (F16, C8-adjacent) — DELIBERATE, the model
   citizen.** `run`/`reify` are checker special forms (`checker.cpp:1491-1597`); the heterogeneous
   arg list is "legal here and only here" (`metaprogramming.md`); `metaRun` re-checks
   statically-known fragments element-wise (`checker.cpp:1540-1571`) — that *is* the
   `fromDynamic`-checked-escape pattern. `std:meta make_cell(any)→Cell` (`checker.cpp:1306`) is the
   single any→Cell valve, correctly quarantined in the meta module rather than ambient. This is the
   strongest evidence that VAgent already practices the discipline SARL lacks: heterogeneity is
   *paid for with a name*.

1. **Signature invariance vs value covariance — DELIBERATE, SARL-faithful.** `signaturesEquivalent`
   uses `Type::operator==` (`checker.cpp:144-153`) — exactly Java/SARL generic invariance at
   declaration. Value-position covariance via `compatible()`'s argument recursion
   (`checker.cpp:782-787`) is *promotion* (`pure`-lifting), not subtyping — user guide already says
   "Subtype promotion", which is the wrong word; it's `fmap pure`. Keep both rules; fix the word.

1. **`Result<T,E>` return-only (B3), `Code<T>` never lowering (B4),
   `CellValue`/`ZigzagError`/`Duration`/`Agent`/etc. check-but-don't-lower — DELIBERATE gap, wrong
   company.** The checked⊋lowerable split is coherent *as a design*: types describe cell structures;
   `scalarType` (`compiler.cpp:57-80`) is the fragment subset, and Java has the same split
   (everything type-checks; only some lowers efficiently). The sin is not the gap but **who lives in
   it**: `ZigzagError` has zero doc presence yet is user-spellable (`checker.cpp:853-856`);
   `CellValue` is a v4.0 construct absent from the user guide's type table; `Result` is a
   pseudo-type admitted only for signature returns (`checker.cpp:884-885`,
   `deferredMapValueCategory` 834-850). SARL would never expose `java.lang.invoke` internals as
   surface types. Adjudication: the *gap* is deliberate; the * tenants\* are accretion —
   `ZigzagError` should be unspellable until `promote`'s signature is resolved, and `CellValue`
   should either be documented or folded into a real enum story (below).

1. **First-element literal anchoring (T4) — DELIBERATE simplicity, minor debt.**
   `element == any → first element wins` (`checker.cpp:2882-2891`) rejects `[1, optInt]`;
   expected-type propagation exists unevenly (`context.result`). Low priority; D2's "align anchoring
   with expected-type propagation" is fine but not SARL-relevant — Java's `List.of(1, opt)` infers
   `List<Serializable>`- style lubs, which VAgent deliberately refuses in favor of first-element
   determinism. Keep the determinism; extend expected-type propagation where cheap.

1. **`++` on `Str` and `List`, `&`/`|` result typing (E12, E13) — DELIBERATE goal-directed values.**
   Same family as item 8: the checker reports what the VM produces. `|`'s environment merge
   (`checker.cpp:2471-2492`) is Vicon alternation — bindings survive only when both branches agree.
   Document in §8.7; invariant.

1. **`static` literal-scalar gate (F17), `code"…"`/`cells"…"`/`splice` (F18-F19) — DELIBERATE
   metaprogramming surface.** `literalExpressible` (`checker.cpp:109-112`, enforced 3351-3356)
   exists so no arena handle bakes into a sealed artifact — a *checkpoint-discipline* rule, which is
   an invariant (below), not a type quirk. No SARL analog; justified by the self-hosting goal.

## The `Cell` vs SARL `Object` question — argued

SARL's `Object` does three jobs at once: (1) universal supertype — every value boxes to it
implicitly; (2) reflection/ref handle — `instanceof` + cast + `equals`/`hashCode`/`toString` is the
whole inspection protocol; (3) the silent failure mode — heterogeneity is invisible until
`ClassCastException`. VAgent's `Cell` keeps job (2) and *refuses* jobs (1) and the dishonesty of
(3):

- **No implicit coercion** — `["a"]` does not fit `Cell` (`checker.cpp:789-795`); construction is
  opt-in through named smart constructors (`zz.make_cell(Str)→Cell`, `checker.cpp:1229-1230`;
  `cells"…"`→`[Cell]`, §8.7:1639-1659; record/term literals; `std:meta make_cell(any)`,
  `checker.cpp:1306`). Heterogeneity is *greppable*: every `Cell` value traces to a construction
  site.
- **Inspection is enumerated, not magic** — `text_of`, `follow`, `int_of`,
  `grab_of`/`step_of`/`values_of`, `link_of`/`links_of` (`checker.cpp:1231-1334`) name exactly which
  graph dimension is read; `value_of(Cell)→<any>` (`checker.cpp:1292`) is the one unsafe direction
  and its result type is *unwritable* — it cannot silently propagate into typed code, only into
  another `any`-accepting context.
- **Identity semantics match Java's object model** — `==`/`!=` compare identity, ordered comparison
  is a type error, and `Cell` is the ONE value not copied on store (§8.7:1594-1596). That is Java
  reference semantics stated precisely.

So: `Cell` is the SARL-`Object` analog **done honestly** — with two corrections to the analogy
itself. First, `Cell` is not a *type-system* top type (nothing is a `Cell` implicitly; there is no
top type at all — `compatible()` requires name equality absent the enumerated promotions,
`checker.cpp:782`). It is a *value-representation* boundary: the handle through which the untyped
arena graph enters typed code. Second, Java's `Object` covers *values* (boxing); `Cell` covers
*structure* — a heterogeneous list `[1,"a"]` still cannot exist as a value, only as cells. That gap
is real but it is the substrate's truth: VAgent's runtime *is* the cell graph, so the honest
boundary is drawn exactly there. D3 formalizes this; it does not invent it.

The failure mode to guard: `Cell` must never drift toward `Object`'s ambientness — no implicit
coercion ever, `<any>` never spellable, `checker.vagent`'s admit-anything `Cell` arm (item 5) is the
canary.

## Proposal — concrete end-state

**Adopt D2 wholesale.** Every item is a bug fix or a documentation line: `Option` arm
deletion/normalization; `resultType`→`"<any>"`; `promote` signature reconciliation (decide which
side is true — the checker table or the `#ZZ_PROMOTE` ABI — and make the other derive from it);
shadow-list completion; `spawn`/`adopt` comment; `<range>` sweep; the Opt-peeling rule and
operator-result-type table written into §8.7; `checker.vagent` `is_subtype` Cell arm corrected to
match C++.

**Adopt D3 as formalization, not expansion.** Bless the *existing* Cell verb surface (`zz.*` +
`std:meta` reads) as the canonical heterogeneous-structure API; write the R1 cell schema as the
canonical tree encoding; write the conversion discipline as **prohibitions**: (a) no implicit
coercion to `Cell`, ever; (b) `value_of`'s `<any>` stays unwritable; (c) `Cell` handles are
session-local and never cross checkpoint/spool boundaries (already the documented rule — keep it
load-bearing). Do **not** grow a `zz.node`-style construction DSL for its own sake: the exprparse
investigation showed `zz.set_link` grab/step chains suffice (`/tmp/vagent_types_findings.md`,
"Cell-as-Any runtime deep-dive"). If a convenience verb is added it must preserve opt-in
construction.

**Reject D4's payload `enum`; defer even SARL-shaped `enum`.** SARL's own `enum` is explicitly
non-object-oriented — bare constants, no methods, no attributes (SARL Language Reference,
Enumeration). VAgent already has the SARL-consistent answers: open nominal sums = `event extends`
(the only subtyping, matched by `CtorPattern`/`RecordPattern` on decl names,
`checker.cpp:2256-2304`); closed sums = `Opt` (with real exhaustiveness, `checker.cpp:2853-2872`),
`Result`, `CellValue`, `Bool`. A payload-carrying `enum Name { Ctor(T,…) }` is Java-21/sealed-class
thinking — a *new* divergence from SARL, not a harmonization. If closed constant sets are ever
needed (the `CellValue` shape), add SARL-faithful `enum Name { C1, C2 }` — constants only — which is
cheap precisely because it has no payloads, methods, or exhaustiveness-generalization to design.
`type` aliases: reject outright — they recreate the `Option`/`Opt` dual-spelling trap, and the
actual need (T3: the self-hosted compiler naming types as data) is a *representation* problem solved
in `std:meta` with a `Type` record/cell encoding, not surface syntax.

**Ratify the checked⊋lowerable gap as deliberate — and make it queryable.** Types describe;
`scalarType` is the fragment subset. D2 should add either a `lowerable` predicate the checker can
consult or a documented table, so the gap is *known* rather than discovered at `vagent run` (the
`Option` and `promote` bugs are what discovery-by-crash looks like). This is the SARL/Java-faithful
reading: compilation has phases; not every well-typed program lowers through every path.

## Invariants — what must not change

- **No spellable `any`/`Object`/`dynamic`/`union` type.** `<any>` stays unwritable; VQL's
  `T|U`/`Any` (`design/vql-query-language.md`) is a deliberate non-port — the skill notes VAgent
  "deliberately does not" (`SKILL.md:85-90`). A union type *is* a silent top type; adding one
  regresses to SARL's `Object` with better marketing.
- **`Cell` stays opt-in**: no implicit coercion to `Cell` in either direction of `compatible()`;
  `value_of`'s `<any>` stays unwritable; `Cell` identity semantics (`==` by identity, not copied on
  store, session-local, never persisted) are arena truth, not type-system preference.
- **Goal-directed typing honesty**: comparisons/`&`/`|`/`++` yielding operand types, `opt?`→`#Fail`,
  `opt!`→`ContractViolation`, `m[k]`→`Opt<V>` — all spec'd (§8.2, §8.7, user guide "Conditions test
  success"). No direction may reroute unwrap through pattern matching or "correct" operator results
  to `Bool`.
- **Metamodel boundary**: only `record`/`event` decls supply user type names
  (`checker.cpp:857-863`); agent/capacity/skill/behavior/space/ context/holon decls never become
  types; `agent extends` stays unoffered (§8.10). Any future `enum` is a *type* decl, not a
  metamodel decl.
- **`Event` remains the only nominal supertype.** `enum`, if added, is a closed constant type — not
  a subtype participant, not an open sum.
- **Signature invariance** (`signaturesEquivalent`, `checker.cpp:144-153`): no declaration-site
  variance — Java/SARL don't have it either; value-position promotion stays exactly as documented.
- **Harmonization ledger**: every deliberate divergence lives in the §8.10 table or §8.11 with a
  why. The comparison-typing and `Cell`-boundary divergences are currently *implicit* — D2 should
  write them into the ledger explicitly, since "undocumented divergence" is how the next `Option`
  alias happens.
- **Self-hosting mirrorability**: whatever type surface exists must remain mirrorable by
  `stdlib/checker.vagent`. This is the practical argument against D4/D5 *now* — G21 already shows
  24-vs-29 reserved-name drift and a structural-only checker; every new type construct doubles the
  drift surface. D2/D3 keep the surface small enough to mirror.
- **Lexical/delimiter invariants** (P31-P35): 1-based indexing, `?` disambiguation, `;`
  separator-only, `match...with` + CtorPattern grammar. Any `enum`/pattern syntax must fit existing
  `CtorPattern`/`RecordPattern` productions — no new delimiters, no `;` semantics.

## Objections

- **To D4-as-drafted**: payload enums are anti-SARL *and* anti-need. SARL's `enum` is deliberately
  non-OO; VAgent's demonstrated heterogeneity problems (exprparse trees, types-as-data) are
  open-graph problems `Cell` already solves — the investigation's own verdict was "a union/`Any`
  type would be the largest possible change for zero benefit" (`SKILL.md:169-170`). Generalizing
  `match` exhaustiveness beyond Bool/Opt (`checker.cpp:2833-2877`) buys machinery with no consumer.
- **To the "`type` aliases + unions" horn of D4**: aliases recreate the `Option`/`Opt` bug; unions
  require a top type VAgent refuses to have — `A|B` where nothing coerces to either is just `Object`
  wearing a union sign. If the motivation is naming types for the self-hosted checker, solve it as
  data (a `Type` tree encoding in `std:meta`), not syntax.
- **To D3 overreach**: "bless `zz.node`-style verbs" risks growing the meta surface for ergonomics
  the code already provides (`zz.set_link` chains); and "Cell conversion discipline" must be written
  as prohibitions, not permissions — the `checker.vagent` admit-anything bug shows which way the
  pressure runs.
- **To the draft's T5 framing**: comparison-typing is not a "leak to be explained away" — it is
  spec'd goal-directed semantics (§8.2:1332, user guide:492-499) that the checker types *honestly*.
  The fix is a §8.7 documentation line, not a semantics change. Same for `for`/ `deliveryTarget`:
  two different domains (iteration vs delivery), both correct, one unwritten rule between them.
- **To anyone proposing a spellable `Object`/`any`/`dynamic`**: that is the SARL status quo VAgent
  already improved on. The entire `Cell` + unwritable-`<any>` design exists so heterogeneity costs a
  name; every proposal that makes heterogeneity ambient is a regression, however convenient.
