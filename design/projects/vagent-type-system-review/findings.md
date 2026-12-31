# VAgent nested/compound/union type system — investigation findings

Worktree: `/data/git/gleditor-restore/.worktrees/metacircular-compiler` Date: investigation for
vagent-expert skill + exprparse nested-return decision. Three read-only subagent reports
consolidated; parent verified key citations.

## Verdict summary

| Question                                                                                       | Answer                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                               |
| ---------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| Nested compound types (`List<List<Int>>`, `[Tuple<…>]`, `Opt<Opt<T>>`, `Map<Str, List<Cell>>`) | **Expressible, checked, AND lowerable today.** `Type` is a recursive tree (`ast.hpp:16-20`); `Parser::type()` (`parser.cpp:461`) parses arbitrary nesting; `validateType` recurses unbounded; `compatible()` recurses pairwise (effectively covariant); `scalarType()` collapses any compound to its head `Scalar` so all compounds lower. List and Tuple share the grab/step rank representation at runtime — nesting is free.                                                                                                                                                                                                                                                      |
| Union / Any type                                                                               | **None user-facing.** No \`A                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                         |
| `Cell` as Any                                                                                  | **At runtime yes, at the checker NO.** No implicit coercion into `Cell`: `def f(): Cell { ["a"] }` → `expected Cell, got [Str]` via `expectType` (`checker.cpp:789`). `Cell` binding = int64 ref-box naming a live arena cell (`compiler.cpp` ~615). `zz.make_cell(Str): Cell` is the explicit constructor. `value_of(Cell) → <any>` is the internal-any escape (unwritable type name; `checker.cpp:29`, compat wildcard at ~655).                                                                                                                                                                                                                                                   |
| Minimal path for exprparse returning a cell tree                                               | **No type-system change needed** IF a host verb can mint nodes cheaply. `Cell`/`List<Cell>` already express heterogeneous trees (cells are untyped; heterogeneity lives in the graph). Blockers are budget/ergonomics, not types: per-node `zz.make_cell`+`set_link`/`append_link` costs ~4-6 impure member calls/node vs the 100k-cycle fragment budget; `StagedDriver::exprCells` currently does `asString(*run.result)` and would need a cell-result decode arm (`resultIsRefTyped`, `meta.cpp:2054-2067`, already classifies Cell/List/tuple as ref-typed). Candidate: one new host verb `zz.node(kind,text,kids): Cell` collapsing per-node cost, or keep flat-string protocol. |

## C++ canonical details (verified)

- `Type{name, arguments[]}` recursive; `typeName()` renders `List<T>` as `[T]`, `()` literally
  (`ast.hpp:16-36`).
- Type grammar `parser.cpp:461-519`: `[T]`→List, `(T1,…,)`→heterogeneous Tuple (P35), `Name<args>`
  recursive, `?` postfix rejected in type position.
- `validateType` (`checker.cpp:851-900`): builtin scalars incl.
  `Cell`,`Code`,`CellValue`,`ZigzagError`,`Event`; arity List/Opt/Option=1, Map/Result=2, Tuple
  variable, Code 0-1; only `record`/`event` decls supply user type names; `<…>` spellings rejected.
- `compatible` (`checker.cpp:754-788`): sentinels wildcard; `Opt<T>` accepts `none`/`T`/`Opt<T>`
  (lifting); `CellValue` accepts Str|Int|Float|Bool members (generics effectively covariant through
  argument recursion); bare `Code` wildcard, `Code<T>` invariant; `Event` subtype = only subtyping.
- Literal inference: tuples element-wise heterogeneous; lists homogeneous (all elements compatible;
  `[]`/`none` need annotation); maps keys restricted Str|Int|Bool|Cell.
- `scalarType()` (`compiler.cpp:57-80`): List→CellList for `List<Cell>`; parameterized compounds →
  head Scalar regardless of args; returns nullopt for `Code<T>`, `CellValue`, `Duration`, `Agent`,
  user record/event names → those check but refuse at fragment lowering ("outside the scalar
  lowering subset"). Executable subset ⊂ checked subset but covers all compounds.
- `emitSequence`: List AND Tuple → head cell + grab/step rank; `[]`→canonical emptyListCell.
  `emitMapLiteral`→std:map AVL host calls. `marshalTermExpr` (`marshal.hpp:45-117`) whitelists child
  kinds — List/Tuple/Map/Cells/Code children refused in record literals (the only gate; runtime
  already holds them as cell refs).
- `std:zigzag` surface (`checker.cpp:1229-1248`): `make_cell`, `text_of`, `set_text`,
  `set_value(Cell,CellValue)`, `resolve_dim`, `follow→Opt<Cell>`, `set_link→Bool`,
  `int_of→Opt<Int>`, `promote→Result<MicroVersion,ZigzagError>`.
- `std:meta` surface: `value_of→<any>`, `register/register_all`, `clauses_of→List<Cell>`,
  `test_of/body_of/code_named→Opt<Code<Cell>>`, `run`/`reify` checker special forms
  (`checker.cpp:1520-1524`, `268-275`).
- `resultIsRefTyped` (`meta.cpp:2054-2067`): strips one outer Opt; primitives scalar; everything
  else (Cell, containers, tuples, user terms) ref-typed.
- `parseTypeString` (`r1_ast.cpp:24-57`) round-trips `()`,`[T]`,`Name<args>`; `+d.values` carries
  type-annotation cell text (`r1_ast.cpp:289-293` etc.).

## Self-hosted (.vagent) details

- `stdlib/checker.vagent` is a STRUCTURAL stream checker (bracket balance + meta-reserved names),
  NOT a type checker. Its `is_subtype`/`infer_*` defs are dead code over bare type-name strings;
  `expected=="Cell"` admits anything — the OPPOSITE of C++. Real type checking is C++ `Checker` at
  `StagedDriver::addModule`/`build/vagent check` time.
- Type expressions in .vagent signatures are plain source text; `parser.vagent sig_scan` joins them
  into `sig` record text — no .vagent stage parses `Opt<Cell>` into structure. Deepest nesting used:
  `Opt<List<Code<Cell>>>` (prelude/meta.vagent:101).
- All stage products are flat `Str` serializations inside Cell wrappers; node "types" are kind-tag
  strings (`ast.vagent` maps all 91 `kR1AstKinds`).
- `<any>` exists internally (`Type{"<any>"}` minted by checker for `value_of`); unwritable in source
  (meta.vagent:13-16 comment).
- `exprparse.vagent` returns `"<pos>\u{1}<preorder kind\ttext\tnkids records>"`; host `exprCells`
  rebuilds cells.
- Design doc confirms: "verb signatures resolve name-keyed with no overloading and no union types"
  (`vagent-metacircular-compiler.md:289`).

## Open items

- Whether `List` covariance through `compatible()` is intended or incidental.
- `marshalTermExpr` whitelist extension if compiled record literals need heterogeneous children.
- A `run_checked`-style Cell→typed narrowing is future work (design D7).
- exprparse coverage gaps independent of return encoding: lists, tuples, records, index, safenav,
  unwraps, ranges, `??`, floats, escapes.

______________________________________________________________________

## Review corrections (vagent-expert + codebase-expert passes, parent-verified)

1. **Narrow the lowering claim**: only `Opt`/`Map`/`Tuple`/`List` parameterized heads + bare scalars
   lower via `scalarType` (`compiler.cpp:57-80`). `Code<T>`, `Result`, `CellValue`, `ZigzagError`,
   `Duration`, `Time`, `Agent`, `Space`, `Intention`, `Timer`, `Event`, user record/event names
   CHECK but refuse at fragment lowering. Nested compounds within the four heads DO lower.
1. **`promote` signature mismatch (real discrepancy)**: checker declares
   `promote(Cell, Opt<Int>) → Result<MicroVersion, ZigzagError>` (`checker.cpp:1243-1246`); compiler
   lowers `std:zigzag/promote` → `#ZZ_PROMOTE → Cell` arity 1 (`compiler.cpp:359`). Unresolved —
   possibly different arity conventions; needs investigation.
1. **`CellValue`/`ZigzagError`/`Result<T,E>` are v4.0 implementation constructs**, not user-guide
   types; `ZigzagError` appears nowhere in docs.
1. **Sentinels**: five internal types — `<bottom>`,`<unknown>`,`<any>`/`any` (spelling duality
   between checker and compiler `resultType`),`<none>`,`<range>`.
1. **`any` answered**: no user-writable Any, but internal wildcard is real and load-bearing —
   sanctioned ONLY in `run`'s heterogeneous arg list ("legal here and only here",
   metaprogramming.md:250/879/1316).
1. **Generics covariant at value positions** (pairwise `compatible()` recursion, incl. `Code<T>`);
   **declaration signatures invariant** (`signaturesEquivalent` uses `Type::operator==`,
   checker.cpp:144-153). List/if/match/map literals anchor inference on first element/arm
   (`[optInt,1]` ok, `[1,optInt]` fails).
1. **`Option<T>` latent trap**: validates + compatible-equal to `Opt<T>` but `scalarType` only
   matches `"Opt"` → refuses at lowering. Unused in tree.
1. **`match` exhaustiveness is real**: Bool→true+false, Opt→Some+none, else unguarded wildcard;
   `Some(_)` doesn't count as catch-all; refutable `let` patterns need diverging `else`.
1. **`none`/`[]` sentinel typing**: `<none>`/`List<<any>>` admit via expected-type flow; bare
   `let x := none`/`[]` refused without annotation; `return []`/`f([])` pass via `context.result`.
1. **`StageInvoke.resultCell` already exists** (`staged_driver.cpp:148-152`, populated when
   `resultIsRefTyped`) — the cell-result decode channel the nested-return design needs is already
   plumbed; `exprCells` just needs an arm.
1. **`std:meta make_cell(any)→Cell`** (`checker.cpp:1306`) accepts ANY value — escape hatch beyond
   `zz.make_cell(Str)`.
1. **`marshalTermExpr` whitelist** (`marshal.hpp:60-130`): Record/Term children recurse; scalars +
   Identifier-resolving-to-cell ok; List/Tuple/Map/Cells/ Code/None/unresolved-Ident →
   `std::unexpected`. Expression-position record literals pass NO resolver (`compiler.cpp:1390`) →
   ground-terms only there.
1. **`checker.vagent` staleness**: `is_meta_reserved` mirrors 24 names vs C++ 29
   (`isStdMetaReservedName`, checker.cpp:158-170) — `mint_op`, `op_bind_in/out`, `none_cell`,
   `str_to_double` unflagged staged-side. Its `is_subtype` treats `expected=="Cell"` as
   admit-anything — opposite of C++.
1. **Operator typing quirks**: comparisons yield the RIGHT operand's type (MicroVersion comparisons
   → Bool); `&`→right, `|`→left-anchored; `++` works on Str AND List; `for` does NOT peel Opt
   (`List<T>`→`T` directly); `m[k]` read → `Opt<V>` but `m[k] := v` place-types `V`.
1. **`builtinTypes` shadow list incomplete** (checker.cpp:3793-3799): only 15 names guarded —
   `record Cell {…}`/`record Tuple {…}` are declarable and collide with scalar type names (likely
   accidental).
1. **`spawn`/`adopt` return bare `Agent`/`Intention`** not Opt — stale comment at
   checker.cpp:303-307.
1. **Event supertype**: `subtype()`→`inherits(…,DeclKind::Event)` — the only nominal subtyping;
   every event inherits `Event`.

## Updated bottom line for exprparse nested return

Unchanged verdict, sharper path: `Cell`/`List<Cell>` return typechecks AND lowers today;
`run_stage(c: Cell): Cell` precedent exists. Two real costs: per-node `zz.*` construction (~4-6
impure calls/node vs fragment budget) and the `asString` decode in `exprCells` (resultCell channel
exists). A single new host verb minting a node+children in one call, or accepting
`List<Str>`-per-node batched construction, are the candidates. Union/Any type: rejected — largest
change, zero benefit, against documented nominal-type discipline.

______________________________________________________________________

## Late addition: Cell-as-Any runtime deep-dive (agent f0b0e4ca, verified)

**Supersedes the "new host verb" recommendation.** The exprparse header comment ("building cells
here would need meta verbs a plain fragment run cannot execute") is **wrong**: scalar `#ZZ_*` host
ops ARE executable in plain fragment runs — `zz.make_cell`/`zz.text_of` already prove this in
lexer/parser/decls `run_stage` defs.

**Concrete viable path (zero checker/language/runtime changes):**

- Every parse def returns `(Int, Cell)` = (nextPos, subtreeRoot) instead of `"<pos>\u{1}<tree>"`;
  tuple pattern-let `let (p, c) := child(…)` destructures (irrefutable, no `else` needed —
  checker.cpp:2660-2680).
- Build nodes with scalar ops: `zz.make_cell(kind)`,
  `zz.set_link(node,"d.name",zz.make_cell(text))`, `zz.set_link(parent,"d.grab",first)`,
  `zz.set_link(prev,"d.step",next)`. `zz.set_link` is single Posward links — sufficient for
  grab/step chains; `append_link` not needed. `zz.follow(cell,"d.X")→Opt<Cell>` for reads.
- Variable-arity (`parse_args`, `parse_block_items`): thread `Opt<Cell>` tail; `Cell`→`Opt<Cell>`
  coercion is checker-legal (checker.cpp:762). `count`/
  arity/`\x01`/`\x02`/`int_to_str`/`str_to_int` all drop out.
- Error = an `error`-kind cell with `+d.name`→message; rides the tree, host rejects on kind
  `"error"`.
- ~19 defs change signature; ~12 pure string helpers untouched. Defs become impure — legal (bodies
  compile `pure=false`).

**Host change (the one real gotcha)**: `exprCells` must switch `invokeScoped`→`invoke` —
`invokeScoped`'s `arena.release` would DANGLE `resultCell` (staged_driver.cpp:156-170 vs 139-153).
Then unwrap: `resultCell` = tuple cell → `sequenceElements` → `[posCell, rootCell]` → validate
`pos==stream.size()`, root kind≠`error` → return root CellRef. The ~80-line record-parse+rebuild
(staged_driver.cpp:543-635) is deleted; exprCells shrinks to ~30 lines. Caveat: `invoke` doesn't
roll back temporaries — arena grows per call if exprCells is looped.

**Dead ends confirmed**: spine rewrite (invoke refuses spine bodies, staged_driver.cpp:111-117);
record/term literals (marshalTermExpr ground-only, wrong shape — d.marshal marks not grab/step);
`List<Cell>` return (materialize() layout, not R1 grab/step); Cell-coercion/Any language change
(wrong tool — dynamic trees, not literals).

**Ranked**: (1) status quo string+host-rebuild [absolute cheapest, works]; (2) scalar #ZZ\_\*
rewrite [recommended for native cell output]; (3) spine rewrite \[only if scalar ops insufficient —
they aren't\]; (4) checker change [rejected]; (5) record literals [dead]; (6) `List<Cell>` \[wrong
layout\]; (7) new #NODE host op [unnecessary — zz.set_link suffices].
