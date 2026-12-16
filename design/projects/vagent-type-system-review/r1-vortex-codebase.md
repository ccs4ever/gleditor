# R1 review — Vortex/ZigZag substrate perspective

Reviewer lens: `apps/common/xanadu/vortex/` (`vortex_core`, `vortex_vm`, `vortex_stdlib`, opcode
ABI, Choice/Cut/backtracking, `#ZZ_*` host ops) and `apps/common/xanadu/zigzag/` (`ArenaManifold`,
`CellRef`/`DimRef`, ranks, marks, `materialize`/`promote`). Claims are tagged **[impl]** (read in
code, cited), **[spec]** (design docs), or **[inference]** (my reasoning).

## Verdict

Endorse **D2 + D3 as a hybrid**: do the minimal coherence pass *and* formalize `Cell` as the blessed
heterogeneity boundary with a canonical cell schema. The substrate's actual value algebra is already
two-armed — scalar `CellValue` payloads versus int64 ref-boxed cell graphs — and `Cell` is the name
of the ref arm; D3 ratifies what the runtime already is rather than adding a third mechanism.
**Reject D4 and D5 for now**: a user-facing `enum`/union would be a *convention over untyped cells*
(ctor tag + payload rank), which the substrate can express but which buys nothing `Cell` does not
already provide for the workloads that motivated this review (parse trees, ASTs, stage products —
all inherently dynamic). The real gaps are a checker/compiler/impl triple mismatch on `promote`, a
checked-but-not- checkable `zz.*` surface, and undocumented rank conventions — all D2/D3 scope, none
requiring new runtime types.

## Carve-out adjudication

### Bugs (fix in D2)

- **`std:zigzag/promote` is mismatched three ways, not two.** The checker declares
  `(Cell, Opt<Int>) → Result<MicroVersion, ZigzagError>` (`checker.cpp:1245-1248`); the compiler
  table lowers it to `#ZZ_PROMOTE → Cell` at **arity 1** (`compiler.cpp:359`,
  `ModuleCall{label,result,arity}` at `compiler.cpp:335-338`); the implementation takes
  `(root, optional maxOps)` and returns `optional<string>` — a version string or `none`
  (`vortex_stdlib.cpp:3159-3168`, `7991-8038`). So the checker's second parameter is uncompilable
  (arity 1), the declared `Result` type is never produced (impl yields `Str`-or-none via the host-op
  empty→`noneCell` convention, `vortex_vm.cpp:2283-2288`), and `ZigzagError` exists nowhere in the
  impl. **Adjudication: bug.** Recommended coherent signature: `promote(Cell, Opt<Int>) → Opt<Str>`
  in checker and compiler, matching what `zzPromote` actually returns.
- **`Option<T>` alias**: checker accepts and `compatible()` equates it with `Opt<T>`, but
  `scalarType` matches only `"Opt"` → lowering refusal. Latent (unused in tree). **Bug** — either
  add `"Option"` to `scalarType` or drop the alias; keeping both spellings checked-but-not-lowerable
  is exactly the gap D2 exists to close.
- **`any`/`<any>` spelling duality**: checker mints `"<any>"`, compiler `resultType` produces
  `"any"`; `scalarType` accepts both (`compiler.cpp:78`). The wildcard itself is **deliberate and
  load-bearing** — `run`'s heterogeneous arg list is "legal here and only here" \[spec,
  metaprogramming.md\], and the `std:map` lowering table types `get→Opt<any>`, `set→Map<any,any>`
  (`compiler.cpp:344-350`). Only the *spelling* split is a bug.
- **`zz.*` surface asymmetry (new finding)**: the compiler lowers 16 `std:zigzag` verbs
  (`compiler.cpp:354-371`) but the checker declares only 9 (`checker.cpp:1228-1249`). `zz.step`,
  `zz.insert`, `zz.unlink`, `zz.link`, `zz.delete`, `zz.clone_chain`, `zz.duplicate` are **lowerable
  but not checkable** — they fall through to `UnknownName` (`checker.cpp:1373-1376`). This is a
  second, previously uncatalogued instance of the checked⊋lowerable gap. **Bug** (or deliberate dead
  surface — but nothing marks it so).
- **First-element literal anchoring**: `[optInt, 1]` passes, `[1, optInt]` fails although
  `context.result` propagation exists for `return []`/`f([])`. **Bug-ish**: the propagation
  machinery exists; extend it to literal element inference or document the anchor rule.
- **Comparisons yield the right operand's type** (`checker.cpp:2497-2512`) while all six comparison
  ops lower to `Eq/Neq/Lt/Lte/Gt/Gte` and the VM emits `bool` unconditionally
  (`compiler.cpp:138-143`, `vortex_vm.cpp:714-789`). The MicroVersion→`Bool` special case proves the
  Bool answer was known. **Needs a decision**: either comparisons are gate/condition-only by rule
  (then refuse them in value position — the declared type is never validated against the produced
  `CellValue`), or `return right` is a goal-directed leak that should be `Bool`. I lean bug: nothing
  in the VM produces an operand-typed comparison result.

### Deliberate (ratify + document)

- **`Cell` is not implicit `Any` at the checker — correctly so.** At runtime a `Cell` binding is an
  int64 ref-box naming a live arena cell (`staged_driver.cpp:148-152` decodes `resultCell` from the
  int64 when `resultIsRefTyped`, `meta.cpp:2054-2067`). Allowing implicit `T → Cell` coercion would
  force materialization of arbitrary values into cells at every coercion site and would blur the
  scalar/ref boundary the compiler's `scalarType`/emit path relies on (`compiler.cpp:57-80`).
  Explicit constructors (`zz.make_cell`, `cells"…"`, term/record literals,
  `std:meta make_cell(any)`) are the right discipline. `value_of(Cell) → <any>` remains the
  sanctioned internal escape.
- **`Result<T,E>` return-only**: no runtime sum-type opcode exists; `Result` is checker metadata
  over the `Opt`/none conventions. Deliberate until a real consumer needs error-channel typing —
  document as such.
- **`m[k]` read `Opt<V>` / write `V`** (`checker.cpp:2591` vs `1791-1794`): mirrors the runtime —
  `#MAP_GET` yields `Opt`, `#MAP_SET` is total. Asymmetric but principled; document.
- **`for` does not peel `Opt` while `deliveryTarget` peels all layers** (`checker.cpp:2986-3000` vs
  `796-813`): plausibly deliberate (iteration binds elements, delivery unwraps options) but
  currently undocumented — D2 should write the `Opt`-peeling rule down.
- **`CellValue`/`ZigzagError` opaque types**: `CellValue` is the closed scalar variant
  `{string,double,int64,bool}` (`vortex_core.hpp:30`) — a C++ payload type at every opcode/host-op
  boundary, not a user algebra. `ZigzagError` is vestigial once `promote` is fixed. Both check,
  neither lowers — consistent with "types describe; lowering is separate" **if** that gap is
  documented (see Proposal).
- **Sentinels `<bottom>`/`<unknown>`/`<none>`/`<range>`**: internal machinery; `<range>` is
  genuinely vestigial (`Range` infers `List<Int>`, `checker.cpp:2547-2555`) but harmless. Document,
  don't remove.
- **`run`/`reify`/`static`/`code"…"`/`cells"…"` special forms**: each maps to a real substrate
  mechanism (heterogeneous `any` args; compile-arena eval restricted to literal scalars,
  `compiler.cpp:246-310`; `cells"…"` path → `List<Cell>` with impure creation steps). Deliberate.
- **Signature invariance vs value covariance**: `signaturesEquivalent` uses `Type::operator==` while
  `compatible()` recurses — standard declaration-site-vs-use-site split. Deliberate.

## Proposal

**Adopt D2 + D3.** Concretely:

1. **Fix the coherence bugs** (D2 core): `promote` → `Opt<Str>` everywhere; resolve `Option`; unify
   `any`/`<any>` spelling; extend the checker table to cover (or prune) the 7 uncheckable `zz.*`
   verbs; decide the comparison typing; propagate expected types into list literals where cheap.
1. **Document the checked⊋lowerable gap as deliberate** — with a `lowerable` predicate or an
   explicit table so "checks but refuses at fragment lowering" (`compiler.cpp:200-205` siblings) is
   queryable, not folklore. The gap is real substrate truth: types are static descriptions; the
   executable subset is whatever `scalarType` admits.
1. **Formalize `Cell` as the heterogeneity boundary (D3)** — and strengthen the draft's wording from
   "documented conversion discipline" to a *specified schema*, because the substrate will not reject
   a wrong-shaped tree:
   - **Runtime value algebra** \[impl\]: every VAgent value is either a scalar `CellValue` payload
     or an int64 ref-box naming an arena cell. `Cell`, `List`, `Tuple`, `Map`, `Opt<cellish>`, and
     user terms ALL ride as ref-boxes — `emitSequence` lowers `List` and `Tuple` identically
     (`compiler.cpp:4582-4603`), and `resultIsRefTyped` classifies "everything except
     Int/Float/Str/Bool/()/Duration/Time" as ref-typed (`meta.cpp:2054-2067`). The checker's nominal
     types are descriptions over these two arms.
   - **Rank conventions are plural — pick one canon** \[impl\]: the substrate carries at least three
     `grab`/`step` conventions: (a) term args on the functor's `+d.step` rankTail chain
     (`marshal.hpp:93-117`); (b) container/expression trees as head `-grab→` first child, child
     `-step→` next sibling (the `exprCells`/`materialize` shape, `staged_driver.cpp:638-665`); (c)
     stdlib chain lists where the head IS element 0 on `+d.step`. A nested term cannot keep its own
     arg rank under one dimension — `marshalTermExpr` works around this with `+d.marshal` marks
     (`marshal.hpp:54-59`). D3 should canonize (b) for heterogeneous trees: `node -grab→ c1`,
     `c1 -step→ c2`, each `ci -grab→` its own children — it nests cleanly because `grab` and `step`
     are different dims and `link()` evicts single occupants (`arena_manifold.hpp:694`).
   - **Bless the `zz.*` construction surface** for fragment runs:
     `make_cell`/`set_text`/`set_value`/`resolve_dim`/`set_link`/`follow`/ `int_of` suffice for tree
     construction; `step`/`insert`/`unlink`/`link`/ `delete`/`duplicate`/`clone_chain` are bonus
     surface needing checker rows. `set_link` writes a single Posward link and evicts prior
     occupants, so spine building must thread the tail — sufficient, if unergonomic. `append_link`
     exists only at `MetaRuntime` (`meta.cpp:3269`), not in the `#ZZ_` table; adding it is optional
     ergonomics, not a requirement.
   - **Document `Cell` lifetime discipline** (the part users will get wrong): refs are session-local
     `ephemeralBit|dense` ids (`manifold.hpp:154`, `arena_manifold.hpp:549-556`); `release(mark)`
     truncates everything minted after the mark and restores trailed writes
     (`arena_manifold.hpp:166-175`); `invokeScoped` wraps every stage call in mark+release
     (`staged_driver.cpp:156-170`) so **a `Cell` returned from a scoped invoke dangles** —
     `exprCells` uses `invokeScoped` (`staged_driver.cpp:533`) and must switch to `invoke` for the
     `(Int,Cell)` plan; `invoke` preserves allocations but does not roll back temporaries, so looped
     use grows the arena. Persistence happens ONLY via `promote()`, which maps reachable ephemeral
     refs to store refs and is refused by `Store::setLink` if one escapes
     (`arena_manifold.hpp:921-959`); int64 payloads naming cells need relocation marks
     (`relocation_marks.hpp:73-88`, harvested at `vortex_stdlib.cpp:8013-8016` and restated at
     `:8034`) or `ValueKind::OpHandle` (`ops.hpp:159`). Refs never cross Spool-Mesh boundaries —
     arenas are share-nothing, messages content-addressed and immutable, "no remote mutation"
     (`spool_mesh.hpp:1-30`); only proxies/`ForeignRef` name cross-space cells
     (`arena_manifold.hpp:392-418`).
1. **Endorse the `(Int, Cell)` exprparse plan** — it is viable on today's substrate with zero
   language changes: tuple pattern-let destructures `(pos, root)`;
   `zz.make_cell`/`set_link`/`follow`/`text_of`/`set_text`/ `set_value`/`resolve_dim`/`int_of` cover
   construction and traversal; `Cell → Opt<Cell>` coercion is checker-legal for `Opt` tails; error
   nodes ride the tree as `error`-kind cells. The single host change is `invokeScoped → invoke` plus
   unwrapping the already-plumbed `resultCell` channel (`staged_driver.cpp:148-152`). The
   string+host-rebuild path remains the cheapest fallback.
1. **Explicitly do not build**: no `CellRef`/variant arm in `CellValue`; no implicit `T → Cell`
   coercion; no `enum`/`union`/ADT decl kinds; no new opcode for tag tests; no second ref channel
   beside the int64-box + `resultIsRefTyped` convention.

## Invariants

What must not change regardless of direction:

- **`CellValue` stays a closed scalar variant** (`vortex_core.hpp:30`). It is the marshalling type
  at every opcode/host-op boundary; a `CellRef` arm would create two ways to name a cell with no
  ownership story, and persistence already solves refs via relocation marks/`OpHandle`.
- **Refs cross the ABI only as int64** through the established channels (`render`/`resolveCell`,
  `resultIsRefTyped`, `resultCell`). No new untyped channels.
- **Choicepoint semantics**: detached/cursor-less evaluations cut the choice stack back to entry
  depth on every exit — "results are already extracted into `outputs`, so discarding drops retry
  state while keeping its writes" (`vortex_vm.cpp:563-577`); fragment runs cut to the entry barrier
  after extracting outputs (`meta.cpp:996-1007`). Any construction or matching scheme must preserve
  this; cell mutations on failed branches die with the branch's arena mark.
- **Arena invariants**: `release()` truncates minted cells and restores trailed writes
  (`arena_manifold.hpp:166-175`); ephemeralBit refs never persist (`arena_manifold.hpp:921-925`);
  `promote()` is the ONLY ephemeral→persistent road and walks reachability, with `extraRoots`/
  `shadowOrder` for the cases the root walk misses (`arena_manifold.hpp:940-959`); arena
  execution/scratch limits apply even to failed branches (`arena_manifold.hpp:914-917`).
- **Turn boundaries**: meta/executor effects queue and commit at turn boundaries; a `Cell` written
  into agent state during a turn that later fails is rolled back with the turn's mark — construction
  must respect the same trail discipline as every other arena write.
- **Spool-Mesh isolation**: no remote mutation, content-addressed immutable messages only
  (`spool_mesh.hpp:1-30`). A `Cell` value can never be a mesh payload as a raw ref.
- **grab/step rank topology stays type-agnostic**: do not add type tags to links; type identity
  lives in descriptor/name cells (`+d.values` text, `+d.name` labels). New encodings must not
  confuse data ranks with ABI parameter wings (`RunCall` arg ranks share the same dims).
- **`?`/`!` unwrap stays VM semantics** — `opt?` compiles to an `#OPT_IS_SOME` gate whose none arm
  fails the goal; `opt!` is a contract precondition (`compiler.cpp:3083-3111`). A future `match`
  must not reimplement this as ordinary pattern matching.
- **Opcode ABI append-only**: opcode kinds persist inside cells; new kinds append, never renumber.
- **The `StagedDriver` migration seam**: `invoke`/`invokeScoped` contract and the `resultCell`
  decode channel are the boundary the self-hosted compiler is built on — changes there are
  higher-risk than any type-system change.

## Objections

- **To D4/D5**: the substrate cannot distinguish a "real" enum from a hand-built cell graph at
  runtime — both are untyped `DimLink` topology. An `enum` decl would add a *static* fiction (ctor
  arity, exhaustiveness) over a representation `Cell` already has, at the cost of parser/checker/
  compiler/pattern/doc surface — to serve workloads (parse trees, ASTs, stage products) that are
  dynamic by nature. If a future consumer needs static sum types, the graph encoding (ctor-name cell
  \+ payload rank + `+d.name` field labels — the term shape `marshalTermExpr` already emits,
  `marshal.hpp:93-117`) is the representation; no `CellValue` change needed. Defer until a concrete
  consumer exists.
- **To "expand `CellValue` for unions/refs"**: rejected — see Invariants. Two ref channels with no
  ownership semantics is worse than one honest int64-box convention.
- **To "make `Cell` implicit `Any`"**: the checker keeps `Cell` nominal *because* the runtime is
  untyped — implicit coercion would move the materialization burden to every coercion site and
  weaken the scalar/ref boundary `scalarType` enforces. Heterogeneity is the feature; the missing
  piece was never types but the `invokeScoped` lifetime trap and undocumented rank conventions.
- **To the draft's D3 wording**: "documented conversion discipline" is too weak — the substrate
  accepts any well-formed link graph, so documentation alone cannot prevent wrong-shaped trees.
  Specify the canonical schema (which dims mean first-child vs next-sibling vs named field) as a
  *norm* with at least one checker-side or test-side enforcement point.
- **Where the draft understates**: the `promote` mismatch is a three-way impl/checker/compiler
  disagreement (impl returns `Str`-or-none, not `Result` at all), and the 7 uncheckable `zz.*` verbs
  are a second checked⊋lowerable instance — both strengthen the case for D2 being mandatory, not
  optional.
