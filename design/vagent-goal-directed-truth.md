# vagent without Bool and Opt: success and failure as the only truth

Status: proposal and work plan for the long-running branch `vagent/goal-directed-truth`, started
2026-12-15 from main `d34301d`. The C++ compiler and checker come first; the self-hosted vagent
compiler on `metacircular_compiler_implementation_plan` follows once the C++ side settles.

The language owner answered §5's questions on 2026-12-15: take every recommendation, and remove
`Bool`, `true`, `false` and `Opt` outright. Nothing has reached production, so there is no
compatibility window, no reserved words kept for old spellings and no migration diagnostics. Record
and event fields stay always present (Q3).

Progress: phases 0 to 4 are done in the front end, so `Bool`, `true`, `false` and `Opt` are gone
from the C++ checker, lowering, docs and tests. One phase 4 item is left: lowering a place that may
be empty, so that reading it while empty fails at run time (§6, phase 4 step 4). The owner chose to
leave that for later and move on to the self-hosted compiler, which is done on the branch
`vagent/goal-directed-truth-selfhost` (§9). A second pass on that branch, after merging `feature/vql-completion`
and the epistemic arbitration work, removed them again together with the option operators and
lowered the empty place (§9.1).

## Contents

- [1. Why](#1-why)
- [2. What already works without Bool](#2-what-already-works-without-bool)
- [3. Where Bool and Opt live today](#3-where-bool-and-opt-live-today)
- [4. The goal-directed replacements](#4-the-goal-directed-replacements)
- [5. Decisions](#5-decisions)
- [6. Phases for the C++ compiler](#6-phases-for-the-c-compiler)
- [7. Migration of existing code and tests](#7-migration-of-existing-code-and-tests)
- [8. Testing](#8-testing)
- [9. The self-hosted compiler](#9-the-self-hosted-compiler)

## 1. Why

`Bool` and `Opt<T>` entered vagent when it was a SARL-like actor language. Since then it has taken
on Icon-style goal-directed evaluation (§8.2 of [the language design](vagent-agent-language.md),
after [vicon](vicon-goal-directed-language.md) §4.1) and Prolog-style beliefs, with a light syntax
shared between them. In that model an expression succeeds with a value or fails, and every control
construct is driven by success and failure.

`Bool` does not fit. A `false` value is a success, so the checker carries five rules whose only job
is to stop a `Bool` being used as a truth value (an `if`/`while`/guard condition, `not`, and the
operands of `&` and `|`, plus the scalar compiler's own copy), and the user guide teaches
`enabled == true`. Agents writing vagent still reach for an imperative style: flags, `== true`,
`if … then true else false`, early `return`. The self-hosted compiler's stdlib, written almost
entirely by agents, has about 395 lines that mention `Bool`, `true` or `false` across 35 files, for
example `def is_literal(kind: Str): Bool { if kind == "lit.int" then true else if … }`.

The idiomatic form is shorter and is what the evaluator already does underneath. From the guide:

```text
def capped(value: Int): Int {            def capped(value: Int) { value > 5 | value }
  if value > 5 then return 5
  value
}
```

`value > 5` succeeds with its right operand, 5, when it holds; otherwise `|` tries `value`.

## 2. What already works without Bool

The runtime never uses `Bool` for control, so removing it is a front-end and library change, not a
new evaluation model:

- `if c then a else b` lowers to `#ChoiceDepth`, `#Choice`, the condition, and a cut into the `then`
  arm (`compiler.cpp`, the `ExprKind::If` emit case). The condition's value is written to a
  temporary and never inspected.
- Plan selection runs each clause's `where` head and takes the first that produces a value: "success
  is production" (`meta.cpp`, clause selection). The produced value is never inspected either.
- A read of an `Opt<T>` place that holds `none` fails (§8.2; `checker.cpp` `read()` types the read
  as `T`). So `Opt<T>` is, in practice, "a place that may be empty", which is Icon's `&null` without
  a separate null test.

These spellings check with today's front end and need no language change: `where fail` and
`drop when ()` in place of `where true == false` and `drop when true == true`; a nullary predicate
(`predicate enabled()`, `believe enabled()`, `if believes enabled() then …`) in place of a `Bool`
field; `available >= count` as a plan statement in place of `if available < count then fail`.

## 3. Where Bool and Opt live today

| Area                          | Bool                                                                                                         | Opt                                                                                                                                         |
| ----------------------------- | ------------------------------------------------------------------------------------------------------------ | ------------------------------------------------------------------------------------------------------------------------------------------- |
| Lexer and parser              | keywords `true`, `false`; `ExprKind::Boolean`                                                                | keyword `none`; `ExprKind::None`; `Opt<T>` type syntax                                                                                      |
| Checker (`checker.cpp`)       | scalar type; five "compare explicitly" rules; `literalExpressible` for `static`                              | `read()` unwraps on read; `compatible()` admits `T` and `none` into `Opt<T>`; `let x := none` needs an annotation; arity in `validateType`  |
| Built-ins                     | `std:meta` `validate(): Bool`                                                                                | `module_named`, `symbol_named`, `plan_named`, `code_named`, `test_of`, `body_of`, `label_of`, `weight_of`; event `source`/`space`; `parent` |
| Scalar compiler               | `Scalar::Bool`, Boolean literals, `conditionValue`, `static` result check                                    | none: Opt values are refused by the scalar kernel                                                                                           |
| Declaration lowering          | a clause with no `where` lowers `where true`; guard, holds, drop and succeed heads typed `Bool`; stub bodies | `var x: Opt<T> := none` leaves the value holder empty                                                                                       |
| Executor and marshaling       | thunk type classification lists `Bool`; `marshal.hpp` Boolean literals                                       | thunk classification strips `Opt<…>`                                                                                                        |
| User guide (33 examples)      | 5 examples, the "Conditions test success" chapter, one diagnostics row                                       | 6 examples, the `std:meta` table and its "presence guard" note                                                                              |
| Language design (32 examples) | §8.2's `Bool` rule, §12.6's `==`/guards section, 12 examples use Bool or Opt                                 | §8.2, §8.3 ("a field that may be empty is `Opt<T>`"), §16 R5                                                                                |
| Tests and samples             | `mini_02`, `mini_03`, `mini_18`; checker, compiler, parser and code-path tests; runtime tests' always/never  | adapter, executor, decls, lexer, parser and p16 tests                                                                                       |

## 4. The goal-directed replacements

| Imperative habit                                      | Goal-directed form                                                                  | Today            |
| ----------------------------------------------------- | ----------------------------------------------------------------------------------- | ---------------- |
| `if value > 5 then return 5` then `value`             | `value > 5 \| value`                                                                | checks           |
| `if available < count then fail`                      | `available >= count` as a statement                                                 | checks           |
| `where true == false`, `drop when true == true`       | `where fail`, `drop when ()`                                                        | checks           |
| `var enabled: Bool`, `if enabled == true then …`      | `predicate enabled()`, `believe`/`forget enabled()`, `if believes enabled() then …` | checks           |
| `if value == (1 \| 2) then accepted := true`          | `matched := value == (1 \| 2)`: keep the value that matched                         | checks (phase 3) |
| `finished := true` as a plan's last statement         | nothing: the plan's success is the goal's outcome (`GoalAchieved`)                  | checks           |
| `def big(x: Int): Bool { if x > 5 then true else … }` | `def big(x: Int) { x > 5 }`, called as a condition                                  | checks (phase 2) |
| `if validate(c) == true then …`                       | `if validate(c) then …`, with `validate` succeeding with `()` or failing            | checks (phase 3) |
| `var task: Opt<Intention> := none`                    | `var task: Intention := none`; reading it still tests whether it holds a value      | checks (phase 4) |
| `module_named(name)` returning `Opt<Cell>`            | `module_named(name)` returning `Cell` or failing                                    | checks (phase 4) |

## 5. Decisions

Each question below had a recommendation, and each recommendation was accepted. The text keeps the
alternatives that were weighed.

**Q1. Remove Bool, or keep it as a data-only type?** Decided: remove `Bool`, `true` and `false` from
source, with no words kept reserved; `true` is then an ordinary unknown name. Host payloads that
carry booleans (native skills, event fields) marshal as presence (a field that is present or empty)
or as two event types. The alternative keeps `Bool` for event and record fields only and bans it in
fields, locals, conditions and results; it is less work but leaves the habit available.

**Q2. What replaces a stored flag?** Decided: a nullary predicate when other parts of the agent
react to the fact (it raises `+enabled`/`-enabled` events and works with `await`), and a field that
may be empty (Q3) for private bookkeeping. Counters stay `Int`.

**Q3. Remove the Opt type, or narrow it?** Decided: remove `Opt<T>` as a value type and make "may be
empty" a property of a place. A field or plan local declared `var task: Intention := none` may be
empty; reading it when empty fails; `task := none` empties it. Values never carry emptiness:
parameters, results, list elements, map values, record and event fields are always present, and a
function that has no answer fails (`module_named` fails instead of returning `none`). The implicit
event fields `source` and `space`, and `parent`, become may-be-empty places whose reads fail when
absent. Record and event fields are always present: a sender with nothing to say uses a different
event type (decided 2026-12-15). The narrower alternative keeps `Opt<T>` but only for field and
plan-local types.

**Q4. A `def` with no result type.** It used to mean a `()` result, so
`def capped(value: Int) { value > 5 | value }` was rejected ("expected (), got Int"). Decided: infer
the result type from the body when `: T` is left off; recursive defs, capacity signatures, answers
and native methods still declare it. The alternative treats a no-result `def` as a test whose value
is discarded, which covers `def big(x: Int) { x > 5 }` but not `capped`.

**Q5. Questions that answered a Bool.** Decided: an answer that fails reaches the asker as a failed
`ask` with cause `failed`, distinct from `unanswered` and the deadline, and `ask … else` recovers
from all three as it does today.

## 6. Phases for the C++ compiler

**Phase 0, done.** This document, and the `capped` and workshop examples in the goal-directed form.

**Phase 1, done (finished inside phase 3).**

1. A clause with no `where` lowers as `where ()`, and guard, holds, drop and succeed heads are typed
   `()` instead of `Bool` (`decls.cpp`); the stub body for a refused head is `()`.
1. The runtime tests' always/never tests use `where fail` and `drop when ()`, and the fragment heads
   the mutation and plasticity tests mint carry a `()` result.
1. `capped` (guide, design §12.6, `mini_06`) and the guide's workshop (`available >= count`) use the
   goal-directed form. The flag examples (`complete`, `finished`, `accepted`, `enabled`, `sealed`)
   use nullary predicates or keep the matched value.

**Phase 2, done.** The checker infers a `def`'s result type when `: T` is left off. A method is
checked on demand when a caller reaches it first, a recursive call is refused with a request to
declare the type, and `check()` writes each inferred type back onto its declaration, so lowering
sees it exactly as if it had been written. `capped` in the guide, design §12.6 and `mini_06` lost
its `: Int`.

**Phase 3, done: remove Bool.**

1. Lexer and parser: `true` and `false` are ordinary names, and `ExprKind::Boolean` is gone.
1. Checker: `Bool` is out of the scalar set and `literalExpressible`, and the five "compare
   explicitly" rules are deleted. `Bool`, `true` and `false` are unknown names.
1. Scalar compiler: `Scalar::Bool`, `conditionValue` and the Boolean `static` result path are gone;
   an `if` test's value is never inspected.
1. `std:meta`: `validate(cell)` is declared with a `()` result in `prelude/meta.vagent` and the
   checker, so it succeeds or fails. No runtime binding calls it from vagent yet, so `meta.cpp` is
   unchanged.
1. `marshal.hpp`, executor thunk classification and `decls.cpp` var-holder seeding lost their
   Boolean cases. The Vortex `CellValue` still has a `bool` alternative, shared with other
   languages; vagent no longer produces it.
1. Every in-tree source is migrated (§7). The guide's "Conditions test success" chapter is rewritten
   around success tests and predicates, and so are §8.1, §8.2, §8.7, §12 and the change history of
   the design and the `Bool` mentions in the metaprogramming design.

**Phase 4, after Q3: Opt becomes place emptiness.** Done in the front end: the checker wraps a place
initialised to `none` in an internal marker type that no source spelling names, and reads unwrap it.
Step 4 is still open.

1. Parser: `var x: T := none` and plan `let x: T := none`; `Opt` is no longer a type name.
1. Checker: a place records "may be empty" instead of an `Opt` type; `read()` and the `Opt` rules in
   `compatible()` go; assigning `none` is allowed only to a may-be-empty place.
1. Built-ins: the `std:meta` reflect functions fail instead of returning `none`; implicit `source`,
   `space` and `parent` become may-be-empty places.
1. Lowering and executor: make sure an empty value holder reads as an ordinary failure, not a fault
   (`decls.cpp` currently leaves a non-literal initializer's holder empty and calls its read a
   fault); drop the `Opt<` stripping. The stripping is gone. The scalar kernel still has no case for
   `none`, so a body that assigns or reads an empty place is refused and stubbed, as it was with
   `Opt`. Two things stand in the way. An empty holder renders as `""`, so a `Str` place holding
   `""` and an empty one look the same; telling them apart needs a VM-level marker or opcode. And
   most places that may be empty hold `Agent`, `Intention` or `Timer`, which the scalar kernel does
   not lower yet, so their bodies are stubbed whether or not the place is empty. The marker already
   exists on `feature/vql-completion`: absence is a `CellValue` (`Absent`), persisted as a valueless
   cell with a `d.absent` self-link, and `IsAbsent` tells absence from `false` (cards G7 to G9).
   This step builds on that once it reaches main, together with lowering `Agent`, `Intention` and
   `Timer`.
1. Docs: §8.3, the guide's values table and `std:meta` table, the keyword table, §16 R5.

## 7. Migration of existing code and tests

AGENTS.md rules out compatibility shims, so each phase migrates every in-tree source in the same
commit series rather than accepting both spellings:

- `apps/common/xanadu/vagent/prelude/meta.vagent` and the 24 `.vagent` files in the tree.
- vagent sources embedded in `tests/xuzz/vagent_*_test.cpp` (checker, compiler, parser, code-path,
  executor, adapter, decls, meta, mutation, plasticity, lineage).
- Every complete example in `docs/vagent-user-guide.md`, which `vagent_guide_test` checks, and the
  examples in `design/vagent-agent-language.md`.

Most rewrites are mechanical (the table in §4). Tests that assert a `Bool` diagnostic are deleted
along with the rule they test.

## 8. Testing

- Front end (parse, resolve, expand, check): `vagent_frontend_test`, including `vagent_guide_test`.
  The front-end sources also compile on their own (GCC 13 was enough), which is how this branch
  checks guide examples in a workspace without the full dependency set.
- Lowering and runtime: `vagent_compiler_test`, `vagent_fragment_test`, `vagent_runtime_test`, meta,
  mutation and plasticity tests. These link the Xanadu core and need the full dependency set, so
  they run in CI on a pull request or on a machine with the build dependencies installed. At
  `c374002` the compiler, fragment and meta, mutation and P15, lineage, genesis, executor, adapter,
  decls, plasticity and P16 suites all pass, built in a Nix shell from `packaging/nix/gleditor.nix`.

## 9. The self-hosted compiler

`vagent/goal-directed-truth-selfhost` starts from `metacircular_compiler_implementation_plan` at
`8624e82` and merges this branch into it, so the self-hosted compiler and its C++ support carry the
same language.

What changed there:

The merge resolved the C++ front end, the `std:meta` prelude and the tests in favour of this branch.
The `std:meta` verbs that answered with `Opt` (`register`, `register_all`, `dim_named`, `as_body`,
`var_of`, `build_fragment`, `compile_fragment`) and the scalar builtins `byte_at` and `str_to_int`
now return the value or fail, and `join_batch` succeeds or fails. The R1 AST drops the `lit.bool`
kind, so it has 17 kinds.

The eleven stdlib files (`ast`, `lexer`, `parser`, `resolve`, `expand`, `checker`, `decls`,
`emitter`, `fragment`, `arbitration`, `mind`) are rewritten in the goal-directed style. A classifier
is an alternation of literals (`kind == ("call" | "paren")`, `c ? any("0123456789")`), a lookup ends
`else fail` instead of returning a sentinel, a yes-or-no state is a place declared `var x: () :=
none`, set with `x := ()` and tested with `if x`, and a procedure that used to return `true` or
`false` succeeds or fails. Each file checks with the C++ checker.

The in-language emitter (`inlang_emitter.cpp`) lowers a comparison the goal-directed way: when it
holds, it yields its right operand; when it does not, a `Not` and a `Branch` jump to the fragment's
`Return` with nothing produced, so the fragment fails. `&` yields its right operand. It does not
lower `|` or `not` yet and says so in its error. The emitter, code generation and quine tests run
fragments both ways.

The design document, the user guide and the metacircular design documents follow: the precedence
table loses `??`, `or`, `and`, the unwraps and `?.`, the evaluation hierarchy has three tiers, the
`std:env`, `std:map` and `std:hypertime` signatures fail instead of returning `Opt` or `Bool`, and
the harmonization proposals carry a note that 4.1 supersedes their Option and Boolean material.

What is left, and what the branch found:

- The self-hosted compiler's in-language emitter still needs `|` (a `Choice` over the two operands)
  and `not`.
- Every vagent suite was run on this branch and on the unchanged base at `8624e82`, built the same
  way. The base has 47 failing tests; this branch has 45, the same ones, less two that tested `Opt`
  and were removed. They come from the base branch (a stale stdlib image, multi-arm plan names,
  tuple types that do not parse, hypertime builtins needing an import) and are not part of this
  work.
- `apps/common/xanadu/vortex/program_export.cpp` does not compile on the base branch (`append`
  returns a `SpoolResult` that six calls ignore). The tests here were built with those calls wrapped
  in `requireSpoolWrite`; the fix is not committed, because it belongs to the base branch.
- The precedence tables in the design document and the guide put `&` above `|` and `?` below `&`,
  but the parser binds `&` loosest (`&` 1, `:=` 2, `?` 3, `to` 4, `|` 5, comparisons 7). That
  mismatch predates this work; the tables were only trimmed, not reordered.

### 9.1 Second pass, after the merges

`vagent/goal-directed-truth-selfhost` then merged `feature/vql-completion`, the epistemic
arbitration branch and the owner's pushed metacircular changes, and removed `Bool` and `Opt` once,
after the merges, rather than in each one. That pass:

- removes `Bool`, `true`, `false`, `and`, `or` and `Opt` again wherever the merges brought them
  back, in the C++ front end, the self-hosted modules, the tests and these documents;
- removes the option operators from both parsers: `??`, postfix `?`, postfix `!`, `?.` and the
  `Some` pattern are refused with a message that names the operator as gone, and `x ?? d` becomes
  `x | d`. Prefix `!` stays as generation, and `a? - 1` is the scan `a ? (-1)`;
- lowers a place that may be empty on `feature/vql-completion`'s absence marker, so reading it
  while empty fails in the C++ lowering, and a map read that misses fails with the map's value type;
- rewrites the self-hosted modules in the same pass, including the in-language emitter's `|`.

Gaps found along the way:

- The self-hosted emitter does not yet fail on reading an empty place.
- The eager emitter's bare top-level comparison yields the VM's boolean, not the right operand.
- In spine-bodied self-hosted code a meta verb under `|` or `not` inside a `let` or guard is refused
  by lowering and the segment is stubbed without an error; `var` initialisers that are not literals
  are stubbed the same way. Both should become errors.
