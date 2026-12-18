# R1 review — Julia language expert

Reviewer lens: Julia's type system is the closest living relative to what VAgent could become —
gradual typing with an honest `Any`, first-class `Union{A,B}` type objects, parametric types,
multiple dispatch, singleton types (`Nothing`/`Missing`), `Type{T}`, and untyped-but-checked
boundaries. Julia shows how a dynamic-feeling language keeps type honesty without nominal rigidity.
Sources read: the draft (`design/vagent-type-system-rationalization.md`), the verified findings
(`/tmp/vagent_types_findings.md`), the spec (`design/vagent-agent-language.md` §1, §5.9, §8.2, §8.7,
§8.9, §10.4, §12 worked examples), `design/vagent-metaprogramming.md` (M6/M7),
`design/vql-query-language.md` (§4.12 type grammar), the vagent-expert skill, and spot-verified
citations in `apps/common/xanadu/vagent/{checker,compiler,parser}.cpp`.

## Verdict

**Endorse D2 plus the union/`Any` half of D4 — a hybrid best called "D2.5" — with D3's documentation
discipline folded in.** Julia's evidence is unusually on-point here: VAgent already contains three
hand-rolled unions (`Opt<T>`, `Result<T,E>`, `CellValue`) that Julia would recognize as `Union{…}`
types wearing nominal costumes, a spec that already writes `Cell | MicroVersion` as doc shorthand
(`vagent-agent-language.md:116`), a sibling language (VQL) that already has
`UnionType ::= PrimaryType ("|" PrimaryType)*` and `Any` (`vql-query-language.md:266-271,1960`), and
a runtime that is already fully dynamic (every value is an untyped cell graph, §5.9) — which is
exactly Julia's situation, where `Any` is honest and every well-typed program runs. The
rationalization VAgent needs is not ADTs (D5, correctly rejected) and not bare status quo (D1 leaves
live bugs and a dishonest boundary); it is: fix every carve-out bug, make `Any` a real spellable top
type, add union type expressions `T | U`, keep `Opt`/`Result` as the blessed constructor-sums, and
make the checked-vs-lowerable gap *explicit* (the spec's existing "phantom" category) while emitter
coverage catches up. Reject D4's `enum` decl-kind half for now — Julia itself has no ADT decl kind;
unions + nominal structs cover its needs, and VAgent's `Opt`/`Result` machinery is strictly richer
than a bare union.

## Julia ↔ VAgent correspondence map

This is the core of the review — what each VAgent construct *is* in Julia terms, and where the
analogy breaks.

| VAgent                                                                                                                              | Julia analog                                                                                   | Where the analogy holds / breaks                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                           |
| ----------------------------------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `Cell` — ref-box naming a live arena cell; the one non-copied value (V11, §5.9)                                                     | `Ref{Any}` (a mutable box of unknown-typed content); the arena graph itself ≈ `Any`-typed heap | **Holds strongly.** Julia's `Ref(3)` requires explicit construction and never coerces `3` to `Ref{Any}` implicitly — exactly VAgent's refusal to coerce `[Str]` to `Cell` (`expected Cell, got [Str]`, `checker.cpp` `expectType`:789-794). `==`/`!=` by identity ≈ `===` on `Ref`. The break: Julia's `Ref{Any}` contents are reachable as typed-or-`Any` values via `r[]`; VAgent's `Cell` contents are reachable only through `value_of → <any>` or structural verbs — the *payload* typing is the missing piece, not the box.                                                                                                                                                          |
| `<any>` / `any` internal wildcard                                                                                                   | `Any` — but behaving as a *gradual* `?`/dynamic, not a proper top type                         | `compatible()` admits `<any>` **both directions** (`checker.cpp:756-758`: `actual == any \|\| expected == any → true`). Julia's `Any` is a proper top type (`Int <: Any`, `Any </: Int`); VAgent's is bidirectional abstention — closer to Scala's `?` or a unification hole. That is defensible for a no-runtime-`typeof` language (see below) but it must be *spellable and documented* — Julia never hides `Any`.                                                                                                                                                                                                                                                                       |
| `Opt<T>` = `Some(v)`/`none`, `?`/`!`/`?.`/`??`, `match` exhaustiveness                                                              | `Union{T, Nothing}` plus `something(x, d)` / `x === nothing` / `ismissing`                     | **Partial.** Julia's optional is a tagless union with a singleton absence type; VAgent's is a true ctor-sum with dedicated unwrap *operators* whose failure is `#Fail` backtracking, not an exception. VAgent's is richer — keep it. Note `compatible()`'s Opt-lifting (`checker.cpp:760-764`: bare `T` fits `Opt<T>`) is exactly Julia's `Int <: Union{Int,Nothing}` member→union promotion.                                                                                                                                                                                                                                                                                              |
| `Result<T,E>` — return-only today; spec examples already use `Ok(?v)`/`Err` ctor patterns (`vagent-agent-language.md:3510,3523`)    | No Base analog; nearest is `Union{T,E}` + exceptions, or `ResultTypes.jl`                      | **The big finding.** The spec's own worked examples treat `Result` as a *value type with constructors* — `let Ok(?ver) := promote(image_root, none) else {…}` — but `validateType` admits `Result` only in signature-result position (`checker.cpp:884-885`, "admitted only as a signature result type") and no `Ok`/`Err` pattern code exists anywhere in checker/compiler/parser (verified by grep — only `Some`/`none` are handled, `checker.cpp:2190-2244,2858-2868`). Result is in three-way limbo: spec uses it as an enum, checker restricts it to returns, compiler never lowers it. In Julia terms VAgent is groping toward an ADT and `Result` *is* the enum: `Ok(T) \| Err(E)`. |
| `CellValue` = closed `{Str,Int,Float,Bool}`                                                                                         | `Union{Str,Int,Float,Bool}` — literally                                                        | `compatible()` implements union semantics by hand (`checker.cpp:768-775`: "a member type fits the union slot, the union itself never fits a member slot"). That is *exactly* Julia's `Union` subtyping (`Int <: Union{Int,String}`, `Union{Int,String} </: Int`). `CellValue` is the in-tree proof that VAgent needs union type expressions — it is a union that was too lazy to say so.                                                                                                                                                                                                                                                                                                   |
| `(T1, T2, …)` Tuple                                                                                                                 | `Tuple{T1,T2}`                                                                                 | Exact analog — parametric, fixed-arity, covariant. Both are immutable-value tuples; VAgent's shares the grab/step rank representation with `List` at runtime (findings §C).                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                |
| `[T]` List                                                                                                                          | `Vector{T}`/`Array{T}` — but covariant                                                         | Julia's `Vector` is **invariant** (`Vector{Int} </: Vector{Any}`) because it is mutable; `Tuple` is covariant because immutable. VAgent's `List` is a copied-on-store value (V11, `++` copies) — closer to Julia's `Tuple`/`StaticArrays` than `Vector`. Value-position covariance through `compatible()` (`checker.cpp:783-786`) is therefore *defensible* — flag it as deliberate, since it is load-bearing for `List<Int>` fitting `List<Opt<Int>>`.                                                                                                                                                                                                                                    |
| `Map<K,V>`                                                                                                                          | `Dict{K,V}`                                                                                    | Closed key domain `Str\|Int\|Bool\|Cell` (`checker.cpp:886-890`) is a deliberate restriction Julia doesn't have — fine, it's a typed dict.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                 |
| `Code<T>` / bare `Code`                                                                                                             | `Expr`/`quoted` + `eval` (`run`) / `CodeInfo`                                                  | Julia's metaprogramming works because ASTs are first-class *data*. VAgent's `code"…"`/`run`/`reify` is the same idea; the missing half is T3 — types and ASTs as *inspectable data in-language* (today: flat strings in Cells; `parseTypeString`/`typeName` round-trip exists only host-side, `r1_ast.cpp:24-57`). Julia's answer: you need `Type`/`Expr` as values — for VAgent that means a cell-encoded type/AST schema (D3 territory), not a `Type{T}` type.                                                                                                                                                                                                                           |
| `<bottom>`, `<unknown>`, `<none>`, `<range>`                                                                                        | `Union{}` (bottom), `Nothing`, `Missing`                                                       | Julia keeps `Union{}`/`Nothing`/`Missing` as real-but-rarely-spelled types. VAgent's are unspellable internals — acceptable *if* documented as such; `<range>` is vestigial and should die (`compiler.cpp:77` still maps it).                                                                                                                                                                                                                                                                                                                                                                                                                                                              |
| `run`'s heterogeneous arg list (`any` per element, "legal here and only here", `vagent-metaprogramming.md:250,894,1343`)            | `eval`/`invoke` over `Any`-typed arguments                                                     | This is VAgent's one sanctioned `Any` use — Julia would generalize it: the honest fix is a spellable `Any` type usable in signatures and literals, not a special form that mints a private wildcard.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                       |
| `List<Cell>` / `cells"…"` result                                                                                                    | `Vector{Any}` / `Vector{Ref{Any}}`                                                             | **Already exists.** `scalarType` special-cases `List<Cell>` → `Scalar::CellList` (`compiler.cpp:59-61`). VAgent's heterogeneous-container story is already Julia-shaped; it just lacks the `Any` name that makes it honest.                                                                                                                                                                                                                                                                                                                                                                                                                                                                |
| comparisons yield the **right operand's type** (`checker.cpp:2496,2512` `return right`)                                             | honest return typing — a function's type is what it produces                                   | Julia would endorse: the type system must describe what the expression *produces*. `a < b` produces `b` or fails (§8.2) — typing it `typeof(b)` is truthful. Keep; document. The `MicroVersion → Bool` exception (`checker.cpp:2498-2502`) is the inconsistent arm — either MicroVersion comparisons are pure predicates (then `Bool` is right and the doc should say ordered comparisons on MicroVersion are Tier-2, not goal-directed) or it's a bug.                                                                                                                                                                                                                                    |
| `for` does not peel `Opt`; `deliveryTarget` peels all `Opt` layers (`checker.cpp:796-813` vs `2986-3000`)                           | `iterate` on a non-iterable fails; `Union{T,Nothing}` is not iterable either                   | Julia sides with `for`: `Opt<List<T>>` is not a list; unwrap explicitly (`xs?`, `match`, `??`). `deliveryTarget`'s peeling is a *named consumption boundary* — the coherent rule is "`Opt` peels exactly at boundaries that are defined to peel (delivery targets, `?.`/`??` chains, `opt?`), never implicitly in `for`". Document, don't unify the mechanics.                                                                                                                                                                                                                                                                                                                             |
| `m[k]` read → `Opt<V>`, `m[k] := v` place → `V` (`checker.cpp:2591` vs `1791-1794`)                                                 | `get(d,k)` vs `d[k]=v`                                                                         | Coherent: a read may miss (→ `Opt`), a write supplies the value (expects `V`). Julia's `Dict` throws on missing read instead — VAgent's total-read is the goal-directed analog. Document the asymmetry as intentional.                                                                                                                                                                                                                                                                                                                                                                                                                                                                     |
| checked-set ⊋ lowerable-set (`scalarType`, `compiler.cpp:57-80`)                                                                    | **No analog — Julia never refuses a well-typed program**                                       | See §below. This is the deepest divergence.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                |
| no overloading; "verb signatures resolve name-keyed with no overloading and no union types" (`vagent-metacircular-compiler.md:320`) | multiple dispatch                                                                              | See "do not borrow" below.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                 |
| `record`/`event` nominal, non-parametric                                                                                            | `struct` — but Julia's are parametric (`struct Box{T}`)                                        | **A real gap Julia exposes**: VAgent has builtin parametrics (`List<T>`, `Opt<T>`, `Map<K,V>`, `Code<T>`, `Tuple`) but `record Box{T}` is impossible — fields must be monomorphic. Not urgent (trees ride `Cell`/`List<Cell>`), but the self-hosting compiler will eventually want `Node{Kind}`-ish parametric records. Note as future work, not this rationalization.                                                                                                                                                                                                                                                                                                                     |

## Carve-out adjudication (bugs vs deliberate)

Adjudicating §2.4's catalog through the Julia lens — "would Julia consider this a bug, a deliberate
design, or missing honesty?"

### Bugs (fix under any direction)

1. **`Option<T>` alias trap** (catalog A1) — **bug.** `isOptType` accepts it (`checker.cpp:26-28`),
   `compatible()` treats it equal, `scalarType` matches only `"Opt"` (`compiler.cpp:64`) →
   validates, type-checks, refuses at lowering. Julia's rule: an alias must be transparent
   *everywhere* or not exist. Either implement `Option` in `scalarType` (one-line) or delete the
   alias. Given `Opt` is the spec'd name (P32), delete `Option`.
1. **`any`/`<any>` spelling duality** (A2) — **bug.** Two spellings of one wildcard
   (`checker.cpp:75` mints `"<any>"`; `compiler.cpp:78` accepts both `"any"` and `"<any>"`). Julia
   has exactly one `Any`. Unify on spellable **`Any`** (see Proposal) — `<any>` becomes its internal
   rendering.
1. **`promote` checker/compiler mismatch** (D9) — **bug, spec-side too.** The spec *declares* the
   two-arg signature `promote(root: Cell, budget: Opt<Int>): Result<MicroVersion, ZigzagError>`
   (`vagent-agent-language.md:2158`) and even shows `let Ok(?ver) := promote(image_root, none)`
   consuming it (:3510). The compiler lowers `#ZZ_PROMOTE` arity 1 → `Cell`
   (`compiler.cpp:359,447`). Three parties disagree: checker signature, spec examples, compiler
   lowering. From Julia's view a signature that doesn't match the callable is a plain bug — but
   which side is wrong needs the P27 record: either the checker signature is aspirational (then mark
   it phantom like other deferred surfaces) or the compiler lowering is stale (then `#ZZ_PROMOTE`
   needs the `Opt<Int>` budget arg and a real `Result` channel). Cannot be resolved from the
   type-system doc alone — flag for the disposition section.
1. **`spawn`/`adopt` stale `Opt` comment** (D10) — **doc bug.** Bare `Agent`/`Intention` returns are
   fine (spawn can't fail synchronously in the current design); fix the comment at
   `checker.cpp:303-307`.
1. **`builtinTypes` shadow list incomplete** (G22) — **bug.** Only 15 names guarded
   (`checker.cpp:3793-3799`); `record Cell {…}`/`record Tuple {…}` are declarable and collide with
   scalar type names. Julia: you cannot redefine `Int`. Reserve every builtin type name + every
   sentinel spelling.
1. **`checker.vagent` divergence** (G21) — **bug-in-waiting.** The self-hosted structural checker
   mirrors 24 reserved names vs C++'s 29 and its `is_subtype` treats `expected=="Cell"` as
   admit-anything — the *opposite* of C++ (`checker.cpp:789-794` rejects literal→Cell). A mirror
   that accepts what the canonical checker rejects is unsound scaffolding. Acceptable while it's
   explicitly structural-only, but the reserved-name list and the `Cell` rule must be regenerated
   from one source of truth, and the file must keep saying "not a type checker" until it is one.
1. **`marshalTermExpr` whitelist vs expression-position record literals** (G23) — **inconsistency,
   likely bug.** Two record-literal paths with different powers (`marshal.hpp:60-130` whitelists
   child kinds; expression position passes no resolver, `compiler.cpp:1390`). Julia wouldn't have
   two front doors — pick one semantics and document the other as restricted, or unify.
1. **`Result` shadowable + return-only + spec examples using it as a value type** (B3 + §12
   examples) — **the deepest bug-shaped finding.** See Verdict/Proposal: `Result` needs an honest
   status — either promoted to a real value-level sum (the `Ok`/`Err` the spec already writes) or
   confined to signatures with the spec examples marked aspirational.

### Deliberate (keep; document harder)

1. **`Cell` refuses literal coercion** (C8) — **deliberate and Julia-correct.** Julia's `Ref{Any}`
   doesn't coerce `3` either; `make_cell`/`cells"…"`/ record literals are the explicit constructors,
   exactly like `Ref(x)`. What is *not* deliberate is that `Cell` is typed as a leaf scalar with no
   honest `Any` beside it — fix by adding `Any`/unions, never by coercing literals into `Cell`.
1. **`<any>` sanctioned only in `run` args** (F16, metaprogramming.md:250) — **deliberate boundary,
   wrong spelling.** "Legal here and only here" is a good rule; the implementation (private
   unspellable wildcard) is the dishonest part. Keep the boundary, spell it `Any`.
1. **Internal sentinels `<bottom>`/`<unknown>`/`<none>`** (C5) — **deliberate implementation
   detail.** Julia keeps `Union{}`/`Nothing`/`Missing` semi-internal too. Keep unspellable, document
   as internal; delete `<range>` (vestigial since `Range` infers `List<Int>`).
1. **Comparisons yield right operand's type; `&`→right, `|`→left-anchored; `++` on Str and List**
   (E11–E13) — **deliberate honest typing of goal-directed semantics.** The type reports what the VM
   produces (§8.2: `a < b` produces `b` or fails). Julia would insist the type tell the truth about
   the result — it does. Document the rule ("binary ops yield the operand that survives") and
   investigate only the MicroVersion→`Bool` exception.
1. **`for` not peeling `Opt`; `deliveryTarget` peeling all layers** (E14) — **deliberate, needs one
   documented rule.** See correspondence map: `Opt` peels only at defined consumption boundaries.
   Julia agrees `for` should not auto-unwrap.
1. **`m[k]` read `Opt<V>` / write place `V`** (E15) — **deliberate.** Total read vs supplying write;
   document.
1. **First-element literal anchoring** (E/T4) — **half-bug.** `[optInt, 1]` passing and
   `[1, optInt]` failing is an artifact of anchor-then-check, not a semantic requirement. Julia
   computes the *join* of element types (`[1, nothing]` → `Vector{Union{Int,Nothing}}`; `[1, "a"]` →
   `Vector{Any}`) — order-insensitive. VAgent should do join-based inference: collect element types,
   fold through `compatible()` both directions (`Int`+`Opt<Int>` → `Opt<Int>`), and on non-joinable
   elements either error with a clear message or — the Julia-honest option once `Any` exists — infer
   `List<Any>`. This also gives `[]`/`none` literals an honest default (`List<Any>`, matching
   Julia's `[]` → `Vector{Any}`) instead of requiring annotation everywhere.
1. **`none`/`[]` requiring annotation but `return []`/`f([])` passing via `context.result`** (E14
   tail) — **inconsistency, subsumed by #15.** Expected-type propagation should be uniform;
   join-inference + `Any` fallback resolves most of it.
1. **`run`/`reify`/`static`/`code"…"`/`cells"…"` special forms** (F16–F19) — **deliberate
   metaprogramming surface.** Julia's `eval`/`@eval`/quoted `Expr` are the same category. The
   purity/position gates are correct; keep.
1. **Tuple pattern-let irrefutable; refutable patterns need diverging `else`** (F20) —
   **deliberate** (P30). Julia destructuring `a,b = t` throws on mismatch rather than failing —
   VAgent's `else`-required rule is the goal-directed analog. Keep.
1. **Value-position covariance; signature invariance** (§2.2) — **mostly deliberate.** Covariance is
   Julia-`Tuple`-like (immutable values); the invariance of `signaturesEquivalent`
   (`Type::operator==`) is VAgent's substitute for override-checking — Julia has no analog because
   it has no overriding, only multiple dispatch. Keep, but note `Code<T>`'s comment claiming
   invariance (`checker.cpp:776-780`) is *wrong* — `compatible()` recurses covariantly on arguments
   (`checker.cpp:783-786`), matching findings item 6. Fix the comment.
1. **`Cell`/`List<Cell>` already express and lower heterogeneous trees** — **deliberate and
   sufficient.** The exprparse investigation's verdict stands; no type-system change is needed for
   the immediate problem.

## The checked-vs-lowerable gap — Julia's answer

Julia has no such gap, and the reason is structural: **Julia's runtime is fully dynamic.** Type
annotations guide specialization; `Any`-typed or uninferred code still runs via dynamic dispatch.
There is no program that "type-checks but cannot compile" — worst case Julia emits generic code.

VAgent's situation is closer than it looks: the arena runtime is *already* fully dynamic — §5.9
shows every checked type (`Int`, `Str`, tuples, lists, maps, `Opt`, records, `Cell`) is a cell
structure, and `resultTypes_` already carries the rich type through emission while `scalarType`
collapses to a head `Scalar` for routing (`compiler.cpp:57-80`, findings: "richness rides
resultTypes\_, runtime representation is untyped"). So the gap is not semantic — it is **emission
coverage**: `scalarType` returning `nullopt` for `Code<T>`, `Result`, `CellValue`, `Duration`,
`Time`, `Agent`, `Space`, `Intention`, `Timer`, `Event`, and user record/event names is a frontend
whitelist gap, not a "this type cannot exist at runtime" fact. Every one of those has a §5.9 cell
representation.

Julia's prescription, translated:

- **Short term (D2): make the boundary explicit and honest.** The spec already has the category —
  "checker-admitted but compiler-refused — phantom" (§1 status table, §8.2, findings G24). Extend
  it: a `lowerable(Type)` predicate (the draft's suggestion) that the *checker* queries, so
  `vagent check` reports "type `Foo` is checkable but not yet compilable (phantom)" at the
  annotation site instead of the compiler throwing "outside the scalar lowering subset"
  (`compiler.cpp:200-205`) downstream. A type system that says "well-typed" about a program that
  cannot run is lying; marking the phantom positions restores honesty.
- **Medium term: close the gap by erasure, not by new types.** Julia erases parametric arguments at
  runtime — `Vector{Int}` and `Vector{Any}` share a representation. VAgent should do the same:
  `Code<T>` should lower exactly like bare `Code` (the `T` is phantom at runtime, like Julia's
  reified type args); `CellValue`/`ZigzagError`/`Duration`/`Time`/`Agent`/`Space`/
  `Intention`/`Timer`/`Event`/records each need one `Scalar` arm + emission path, which §5.9 says is
  "one cell" or a small rank structure. `Result` is the exception that proves the rule: it is
  signature-only *by design* (the error channel is a host/runtime concern, not a VAgent value) — so
  the honest fix is keeping it out of value positions entirely (already enforced) and either
  implementing the `Ok`/`Err` value-level sum the spec examples use, or marking those examples
  aspirational.
- **What Julia would NOT accept as steady state:** "checks but refuses" with no marker. That is the
  current worst-of-both — it lets users write programs that pass `vagent check` and die at build.

## D4 argued with Julia's evidence

The task asks specifically: Julia's `Union` types are real and cheap — argue for or against D4.

**For the union-expression half — strongly.** Julia's `Union{A,B}` is a first-class type object: no
runtime tag, no new declaration kind, usable in signatures, `isa`, dispatch, nesting. VAgent has the
demand already proven three ways over: `Opt`/`Result` are hand-rolled sums, `CellValue` *is* a union
implemented via bespoke `compatible()` rules (`checker.cpp:768-775`), and the spec writes
`Cell | MicroVersion` as either-type shorthand (`vagent-agent-language.md:116,165`) while VQL ships
`T | U` + `Any` in its grammar (`vql-query-language.md:266-271`). Adding `T | U` to the `Type`
grammar (`parser.cpp:461-519` has no `|` arm today) plus an `Any` spelling is the smallest change
that makes three existing hacks honest at once: `CellValue` → `Str | Int | Float | Bool` (or a
`type` alias for it), `spawn image(root: Cell | MicroVersion)` → real syntax, `value_of → Any` →
honest return type. Julia's subtyping rules map directly: members promote into the union, the union
never fits a member — which is *already* what `compatible()` does for `CellValue` and `Opt`-lifting.

**Against the `enum` decl-kind half — for now.** Julia has no ADT/enum decl kind in Base (`@enum` is
just int constants); Julia's data types are nominal `struct`s, and heterogeneity lives in `Union` +
`Tuple` + `Any`. VAgent's `Opt`/`Result` ctor-sums are strictly richer than bare unions — they carry
constructors (`Some(v)`), goal-directed unwrap (`?` → `#Fail`), and `match` exhaustiveness
(`checker.cpp:2160-2316,2833-2877`). Replacing them with `Union{T,None}` would *lose* features. A
general `enum Name { Ctor(T,…) }` decl kind is a parser+checker+compiler+pattern change across every
stage — and its only concrete consumer is `Result`'s `Ok`/`Err`, which a *targeted* fix (promote
`Result` to a real value-level sum like `Opt`, or keep it signature-only) addresses without a
general mechanism. Julia's evidence says: unions yes, enums no — YAGNI until the self-hosting
compiler shows a typed-AST consumer (and even then, `Cell`-encoded trees may suffice).

**Net D4 position:** adopt `T | U` union type expressions + spellable `Any` (the cheap half); keep
`Opt`/`Result`/`CellValue` as the sanctioned sums, with `CellValue` re-expressed as a union alias;
defer `enum` decls until a named consumer exists. This is "D4-lite", and it is the direction Julia's
type system would push VAgent.

## Proposal — recommended end-state

A concrete, staged rationalization (call it D2.5):

1. **Bug-fix pass (D2 core).** Remove or implement `Option` (recommend remove); unify `any`/`<any>`
   → spellable `Any`; fix `promote` (resolve which signature is true — see Objections); fix the
   `spawn`/`adopt` comment; complete the `builtinTypes` reservation list; regenerate
   `checker.vagent`'s reserved list from the C++ source of truth; decide `marshalTermExpr` vs
   expression-position record literals (one semantics); fix the `Code<T>` invariance comment at
   `checker.cpp:776-780`.
1. **Honest `Any`.** Add `Any` to the type grammar and scalar table as the top type. Semantics:
   `expected == Any` accepts everything (top-type direction); `actual == Any` keeps today's
   abstain-both-ways behavior initially (documented as "the checker abstains — operations on `Any`
   values are unchecked"), because VAgent has no runtime `typeof` to narrow with.
   `value_of(Cell) → Any`, `run` args typed `Any` per element, `List<<any>>` → `List<Any>`,
   `scalarType` already accepts `any` (`compiler.cpp:78`) so `Any` lowers today. This is Julia's
   `Any` minus dynamic dispatch — the honest version for a statically-described,
   dynamically-represented runtime.
1. **Union type expressions `T | U`.** Grammar arm in `Type`; `compatible()` gains union rules
   (member→union promotion; union→member rejection; union⊑union iff every member fits); `typeName`
   renders `A | B`; `scalarType` maps a union of lowerable members to `Scalar::Any` (or the join's
   scalar — decide per case; `Cell | MicroVersion` for `spawn image` is the motivating instance).
   Re-express `CellValue` as `Str | Int | Float | Bool` behind a `type` alias or documented
   equivalence — keep the name for the `std:zigzag set_value` signature readability.
1. **`Opt` stays; `Result` gets an honest status.** Keep `Opt<T>` as the blessed ctor-sum (P32
   machinery is strictly better than `Union{T,Nothing}`). For `Result`: either (a) promote it to a
   value-level sum with `Ok`/`Err` ctors + `match` exhaustiveness — the spec's own examples
   (`vagent-agent-language.md:3510,3523`) already assume this — which is the *targeted* version of
   D4; or (b) keep it signature-only and mark the §12 examples aspiritional. Recommend (a) if
   `std:io`/`promote` are to be real; it is one more sanctioned sum, not a general `enum`.
1. **Join-based literal inference.** Replace first-element anchoring with a fold over element types
   via `compatible()` both directions; non-joinable elements → `List<Any>` (Julia's
   `[1,"a"] → Vector{Any}`) or a clear "annotate the element type" diagnostic — pick one and
   document. Gives `[]`/`none` an honest `List<Any>`/`Opt<Any>`... careful: `none` stays `<none>`
   needing `Opt<T>` context; only `[]` gets the `Any` default.
1. **Phantom-mark the lowerable gap.** `lowerable(Type)` predicate shared by checker and compiler;
   non-lowerable type positions get a checker diagnostic naming the phantom status (matching
   §1/§8.2's existing convention). Then grow `scalarType`/emission toward full coverage — erasing
   type args like Julia (`Code<T>` lowers as `Code`), adding the missing `Scalar` arms §5.9 already
   justifies.
1. **`Cell` formalization (D3's good half).** Document `Cell` as the `Ref{Any}`-style explicit
   heterogeneity boundary: constructed only via `make_cell`/`cells"…"`/record
   terms/`std:meta make_cell`, identity `==`/`!=`, session-local, ordered comparison a type error.
   Specify the R1 cell schema as the canonical tree encoding (already the de-facto standard per
   findings) and the checkpoint/migration discipline for cell-bearing values. **Do not** make `Cell`
   coerce literals or behave as `Any` — the honest `Any` from step 2 is the answer to "how do I say
   heterogeneous".
1. **Type reification for self-hosting (the real T3 fix).** The self-hosted checker needs types as
   data. Julia's `Type{T}`/`Expr` precedent says: make type trees first-class *values* — concretely,
   a cell-encoded `Type{name, args[]}` schema (the `parseTypeString`/`typeName` round-trip already
   exists host-side at `r1_ast.cpp:24-57`), exposed through `std:meta` verbs so `checker.vagent` can
   implement real `compatible()` over cell types instead of reimplementing it over strings. This is
   D3's "R1 cell schema" extended to type expressions — cells, not a new `Type{}` type.

## Invariants — what must not change

- **Goal-directed truth.** Comparisons/`&`/`|`/`++` keep yielding the operand/type the VM actually
  produces; `opt?` stays `#Fail`-driven; `if`-without-`else` stays total. Types describe produced
  values, never aspirational ones.
- **`Cell` semantics.** Identity `==`/`!=`, ordered comparison a type error, the one non-copied
  value (V11), session-local handle, arena topology untouched. No literal→`Cell` coercion, ever.
- **Sentinel banishment.** No `-1`/`""`/`0` for absence — `Opt<T>` only (P32).
- **`Opt`/`match` machinery.** Ctor syntax, `?`/`!`/`?.`/`??`, exhaustiveness checking,
  refutable-let `else` rules — all approved (P30/P32), all richer than bare unions.
- **Turn boundaries, choice/cut semantics, purity and position rules** for
  `run`/`reify`/`static`/`cells"%"` — the Four-Tier hierarchy (P34) is orthogonal to types and
  stays.
- **Spool-Mesh isolation, checkpoint/migration discipline, the `StagedDriver` migration seam** — the
  type rationalization must not touch the runtime boundary.
- **Universal 1-based indexing, delimiter orthogonality** (P31/P35).
- **No implicit conversions.** `1 == 1.0` stays a type error; Julia's silent `promote` in arithmetic
  is exactly what goal-directed guards cannot afford (a comparison that silently widens is a
  comparison that silently changes truth). Explicit `promote` verb stays explicit.
- **Honesty direction.** Whatever ships, `vagent check` must never certify a program the pipeline
  cannot run without an explicit phantom marker.

## Objections

- **To D1 (status quo):** documentation cannot fix `Option`, `promote`, the `any` duality, or the
  shadow list — those are live bugs, and D1's "Cell as blessed boundary" leaves the type system
  unable to say "heterogeneous" honestly. Julia's `Any` exists precisely so languages don't have to
  pretend their escape hatch is a scalar.
- **To D4-full (`enum` decl kind):** no consumer today; Julia doesn't have ADTs; the cost spans
  parser/checker/compiler/patterns/self-hosted stages. The spec's `Ok(?v)` examples are served by
  promoting `Result` alone. Revisit `enum` only when a typed-AST or user-sum consumer is named —
  likely never, since `Cell` graphs already are the heterogeneous tree type.
- **To D5:** agree with the draft — and add Julia's evidence: Julia itself, the most dynamic-feeling
  *statically typed* language in production, manages with nominal parametric structs + unions +
  `Any` and no ADT decl kind. If Julia doesn't need Haskell-style ADTs, VAgent doesn't either.
- **To "make `Cell` coerce literals" (a position other reviewers may take):** wrong tool. Julia's
  `Ref{Any}` requires explicit construction for the same reason — a `Cell` is an *identity-bearing
  reference*, and implicit coercion would make every literal ambiguous about whether it names a cell
  or a value. The honest fix is `Any` + unions, not a fatter `Cell`.
- **To "unions need runtime representation":** Julia disproves it — `Union{A,B}` erases to the
  member's runtime type; a union of lowerable VAgent types lowers to the same cell shapes members
  already have. Cost is checker/compiler bookkeeping only.
- **To borrowing multiple dispatch:** impossible without runtime type tags — VAgent values are
  untyped cells; `typeof` doesn't exist. Julia's dispatch works *because* every value carries its
  type. VAgent's `match` on ctor/record patterns is the right-sized narrowing mechanism; MD would be
  a runtime redesign for zero demonstrated need (no overloading exists to disambiguate).
- **To borrowing `Type{T}`/`UnionAll` wholesale:** Julia's type-as-value system is deep (`DataType`,
  `UnionAll`, `TypeofBottom`, `Core.Typeof`). VAgent needs only *type reification for the compiler
  pipeline* — a cell-encoded type tree via the existing `parseTypeString` round-trip — not a
  `Type{}` type in signatures. Borrow the *idea* (types as data), not the machinery.
- **To borrowing implicit `Missing` propagation:** actively harmful here — Julia's silent `missing`
  propagation through arithmetic is a notorious footgun, and in a backtracking language an implicit
  "absent" value inside a `&` chain would be ambiguous between "propagate absence" and "fail".
  VAgent's explicit `?`/`!`/`?.`/`??` is the correct design; keep it.
- **To the draft's framing of T1 ("is `Cell` the blessed heterogeneity boundary or a leak?")**:
  Julia's answer is "both, at different layers." `Cell` *is* the blessed boundary for **references
  to dynamic structure** (the `Ref{Any}` role) — bless it. But heterogeneity in **signatures and
  values** needs `Any`/`Union`, which `Cell` cannot honestly provide (a `Cell`-typed return says "a
  cell ref", not "anything"). The dichotomy in T1 is false: Julia keeps `Ref{Any}` and `Any` as
  separate, honest types side by side.

## What VAgent is actually missing (Julia's diagnosis)

1. **An honest `Any`.** The language has `Any` *semantics* — `<any>` wildcard, `value_of`, `run`'s
   heterogeneous args, `Cell` as universal container — but no honest *spelling*. Julia's `Any` is in
   every signature, every `Vector{Any}`, every `isa`. VAgent should spell it `Any`.
1. **Union type expressions.** `Union{A,B}` as a type you can write, check, and lower — Julia proves
   it's nearly free, and VQL already ships it.
1. **Join-based literal inference** (Julia's `[1, nothing]` → `Vector{Union{Int,Nothing}}`), which
   also gives `[]` an honest default.
1. **A check/lower agreement.** Julia never certifies what it can't run; VAgent must either close
   the emitter gap or phantom-mark it.
1. **Type reification for self-hosting** — types as cell-encoded data, the `Expr`-as-data lesson,
   scoped to what the staged compiler needs.

What it does *not* need: multiple dispatch, `Type{T}`, `UnionAll`/`where`, implicit conversions,
`Missing` propagation, ADT decl kinds, parametric records (yet — note the gap for the record).

______________________________________________________________________

*Review written against worktree `/data/git/gleditor-restore/.worktrees/metacircular-compiler`; code
citations verified against `apps/common/xanadu/vagent/{checker,compiler,parser}.cpp` in that tree.*
