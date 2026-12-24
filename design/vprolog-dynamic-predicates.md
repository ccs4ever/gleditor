# Vprolog dynamic predicates: `assertz`, `retract`, and the logical update view (OAF-40)

Version: **revision 1**, 2026-12-14. This document designs the consumer card for `ext.logic-update`:
the Vprolog source forms `dynamic`, `assert`, `asserta`, `assertz`, `retract`, and `retractall`, the
clause store behind them, and the way the card splits from OAF-39.

Status: design only. This round changes no source, format, fixture, build, or test, and no claim in
it was executed (the round had no build slot). A claim about the code was checked by reading it,
with the file and line given. A claim about behavior that only a run can settle is marked "argued,
not run" and has a test in §10. The two register entries (`PR-31`, `PR-32`) are **pending owner
approval**; the author cannot approve them. The owner's ruling that this card exists is in
`.logs/w1/owner-rulings.md` (2026-12-14, E-Q7: "`assertz` (and `retract`) IS needed: a Vprolog
consumer card is added, and OAF-39 is unparked and runs after it").

Paths are abbreviated as in the core document: `X/` for `apps/common/xanadu/`, `V/` for `X/vortex/`,
`Z/` for `X/zigzag/`, `U/` for `apps/common/ui/`. A section of the core document
([`vortex-module-abi.md`](vortex-module-abi.md), revision 10) is written `core §n`, and of the
extensions document ([`vortex-module-abi-extensions.md`](vortex-module-abi-extensions.md)) `ext §n`.
Line numbers drift; the card that implements a part re-checks them. The evidence tree is
`origin/feature/vql-completion` at `517ee24b`. OAF-34 landed while this card was being written, so
the line numbers of `V/module_runtime.cpp` and `V/module_descriptor.cpp` were re-checked at
`bf245a45`, which includes it.

## 1. Decisions in one page

1. **A dynamic predicate's clauses live in a C++ clause database owned by the instance, not in arena
   cells.** The arena undoes every write made under a live choice point (`Mark`,
   `Z/arena_manifold.hpp:210-240`; `release`, `:1082`), and Prolog's `assertz` must survive
   backtracking. A published module's cells are immutable (core §6.4), so the published clauses of a
   dynamic predicate are only its **seed**. The database is private to one root instance and ends
   with it (core §6.7: "declared state is per root"). Nothing in it is persisted (§8).
1. **The logical update view is a generation counter and per-clause birth and death stamps**, read
   through the one seam the logic lowering already has for state that is not in the arena:
   `RelationNext`. Its position and limit slots are a per-call cursor and a per-call snapshot
   (`V/logic_compile.hpp:139-142`, `V/logic_relations.cpp:1061-1086`). The limit carries the call's
   generation. The lowering, the VM, and the arena are not edited.
1. **A call to a dynamic predicate is a nondeterministic `RelationNext` loop; `retract` is that loop
   followed by an erase of the one clause that unified.** The solver's own unifier does the
   matching, so there is no second unifier (owner ruling V1, 2026-12-10, "`Vlog::unify` the only
   unifier").
1. **Order: OAF-40 first, OAF-39 second** (§6). OAF-40 is complete without OAF-39: it writes through
   two interim relations. OAF-39 replaces them with the `StageClause` and `StageRetract` rows and a
   sink, and the whole OAF-40 test suite is its oracle. OAF-39 also changes: it applies updates at
   once (the view Prolog needs) and not at the outermost commit, `StageRetract` names a clause and
   not a head pattern, and `Transactional` is dropped for want of a consumer (`PR-32`).
1. **OAF-40 edits no existing logic-lowering, VM, arena, stdlib, store, or mesh file.** Its edits
   are new files, Vprolog's compiler and parser, three callers, and hooks in the module layer (new
   code, core §14). The one existing file it needs is the settings table (`X/system_docs.*`) for the
   database's byte cap (`PR-31`).
1. **Facts only in v1.** `assertz((H :- B))` with a body other than `true` is refused by name.
   Running an asserted body needs `call/N`, which the logic lowering does not have
   (`V/logic_compile_core.cpp:73-76` lists it as an owned goal that is "not lowered").
1. **A predicate must be declared `:- dynamic` before it is asserted.** ISO creates one on the first
   `assertz`; this design refuses, because a call compiled before the assert would be a compiled
   failure (§3.1, deviation D1).
1. **`abolish/1` is not justified and stays refused** (§3.5). `clause/2` is out of scope.

## 2. What the code does today

Each finding is a fact the design depends on.

| #   | Finding                                                                                                                                                                                                                                                                                                                                                                                                                                                       | Evidence                                                                                                                                                                  |
| --- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| F1  | Vprolog has no `assert`, `retract`, or `dynamic`. A directive is parsed and then dropped by the compiler. `dynamic foo/1.` does not parse, because `dynamic` is an atom with no prefix-operator entry, though `dynamic(foo/1)` does.                                                                                                                                                                                                                          | `X/vprolog/compiler.cpp:131-134`; `X/vprolog/parser.cpp:102-115` (prefix operators are token kinds only), `:266-284`                                                      |
| F2  | The REPL fakes `assert(` as a command line: it parses the clause, compiles it into the arena between queries, and appends it to a source list. It cannot run inside a query.                                                                                                                                                                                                                                                                                  | `apps/vprolog/main.cpp:360-374`, help text `:46`                                                                                                                          |
| F3  | A query reads a predicate's `d.clause` rank once, when it lowers. The running code never re-reads a rank, so a lowered call is a snapshot.                                                                                                                                                                                                                                                                                                                    | `V/logic_compile_core.cpp:270-292` (`clausesOf`), `:732` (its only caller)                                                                                                |
| F4  | `assert`, `asserta`, `assertz`, `retract`, `retractall`, and `abolish` are in the table of standard goals that the lowering refuses by name (`P1 ... is not lowered to the VM`). A goal that no table owns fails quietly: the recorded ruling is that an unknown predicate is a quiet failure.                                                                                                                                                                | `V/logic_compile_core.cpp:62-110` (rows at `:84-86`), `:611-628`                                                                                                          |
| F5  | The goal dispatch tries user clauses, then control builtins, then `ctx.relations`, then the refusal. `RelationRegistry::add` and `CompileContext::relations` are public.                                                                                                                                                                                                                                                                                      | `V/logic_dispatch.cpp:40-58`; `V/logic_compile.hpp:168-208`                                                                                                               |
| F6  | `RelationNext` is the VM's seam to state outside the arena. A relation answers one tuple at or after a position under a limit fixed by the first call. The emitted loop is `RelationNext; fail unless found; update position and limit; Choice retry; unify each argument with its answer`. The VM function for a relation name is set with the public `VortexVM::setRelationProvider`, and the registry's own installer knows only a fixed list of 16 names. | `V/logic_relations.cpp:1014-1086` (emitter), `:39-56` (name list), `:1093-1131` (`installRelationProvider`); `V/vortex_vm.hpp:811`; `V/vortex_vm.cpp:1318-1326,1328-1470` |
| F7  | A provider is documented as a read-only accessor that may mint arena cells "only for its answers" and must not re-enter the VM. The documented contract does not forbid a host-side effect; it does not promise one is undone if the step then fails.                                                                                                                                                                                                         | `V/logic_compile.hpp:154-156`; `V/vortex_vm.hpp:90-96`; `V/opcode_kind.hpp:157-160`                                                                                       |
| F8  | The arena undoes every write made after a choice point when the search backtracks: cells minted above the mark are truncated, and every link and value write is trailed. A clause linked onto a predicate's rank under a mark is therefore gone after `release`.                                                                                                                                                                                              | `Z/arena_manifold.hpp:1074-1087`; `V/vortex_vm.cpp:1980-2046` (`pushChoicePointImpl`, `backtrack`); core §9.4                                                             |
| F9  | A published module is never written. A module query runs under a write scan, and a write to a published cell is `PublishedWrite`. A Vprolog module's predicate ranks are published cells, so an `assertz` that linked onto one would be refused even without backtracking.                                                                                                                                                                                    | `V/module_runtime.cpp:1160-1220` (`scanWrites`); core §6.4                                                                                                                |
| F10 | A module instance collects its `PredicateSet` cells once, at `instantiate`, and a query passes that list as the lowering's candidate predicates. A predicate not in the list has no static clauses to the lowering.                                                                                                                                                                                                                                           | `V/module_runtime.cpp:2943-2947`, `:3449-3452`, `:3484-3493`                                                                                                              |
| F11 | A stream's resume reinstalls the relation providers of its own compile context when another stream's were installed last, so per-stream provider state is already an interleaving-safe pattern.                                                                                                                                                                                                                                                               | `V/module_runtime.cpp:1930-1932`                                                                                                                                          |
| F12 | A module with state per root instance already exists: the instance image, which a root owns and `unload` drops. `UpdateView` has one value, and the descriptor reader gives every predicate the default.                                                                                                                                                                                                                                                      | `V/module_runtime.cpp:2975-3049`; `V/module_abi.hpp:202,251`; `V/module_descriptor.cpp:596`                                                                               |
| F13 | `*->`, `catch/3` and `throw/1` are not lowered. `call/1..8`, `->`, `;`, `findall/3` and `forall/2` are (`V/logic_compile_library.cpp`). Run-time errors in lowered code abort the query with a named error; there are no error terms.                                                                                                                                                                                                                                                               | `V/logic_compile_core.cpp:73-79`; `V/logic_compile_builtins.cpp:84` (`emitRaise`); `design/projects/vm-restoration-coordinator-plan.md:818`                               |
| F14 | Three callers run a Vprolog program outside `Compiler::solve`: the batch-parallel host path builds a fresh `Compiler` per worker and compiles only a goal; the host's single-query path builds a fresh `Compiler` per call; the mesh source route compiles a whole program and then calls `stdlib().solve` directly.                                                                                                                                          | `U/vortex_host.cpp:1254-1261`, `:1306-1313`; `X/frontend_runner.cpp:247-275`                                                                                              |

## 3. Design

### 3.1 Source forms and what each means

**Declaration.** `:- dynamic foo/1, bar/2.`, `:- dynamic([foo/1, bar/2]).`, and `:- dynamic(foo/1).`
all declare. The parser gains `dynamic` as a prefix operator (`fx 1150`, as in ISO), by atom text,
since its operator table is keyed by token kind (F1). `compileClause` routes a directive to a small
handler. `dynamic/1` is the only directive handled. Every other directive stays ignored, exactly as
today (F1), because refusing them would break sources that carry `:- use_module` or
`:- initialization`. `dynamic/1` as a goal in a clause body or a query is refused at compile time
with `dynamic/1 is a directive: write :- dynamic ...`, because an unknown goal would fail quietly
(F4). The REPL sends a line that starts with `:-` to the directive handler and does not run it as a
query (today it runs the goal, and `dynamic(foo/1)` would answer `false`).

A declaration is refused by name when the key is a control builtin (`isControlBuiltin`,
`V/logic_compile_builtins.cpp:370`), shares its name with a relation of the context at any arity
(`setting`, `cell_value`, ...: the VM keys a relation function by name only, so a dynamic
`setting/3` would replace the function of `setting/2`), starts with `$`, or already has static
clauses in this program. A declaration after clauses is refused and not converted, so the program
says which it means.

**The goals.** The compiler rewrites an update goal in a clause body or a query, at the AST level,
before it lowers a term. The rewrite is recursive through `,` and `\+`, the only constructs the
lowering nests (F13).

| Source goal         | Lowered as                                                             |
| ------------------- | ---------------------------------------------------------------------- |
| `assertz(T)`        | `\+ \+ '$assertz'(T)`                                                  |
| `assert(T)`         | the same (an alias, as the REPL's `assert(` command already treats it) |
| `asserta(T)`        | `\+ \+ '$asserta'(T)`                                                  |
| `retract(T)`        | `'$retract'(T, Id), \+ \+ '$erase'(Id)`, with `Id` a fresh variable    |
| `retractall(Head)`  | `\+ ('$retract'(Head, Id), '$erase'(Id), fail)`                        |
| `foo(...)` declared | an ordinary goal; the context resolves it as a relation (§3.4)         |

The double negation is the interim determinism device. A write relation leaves a retry choice point
like every relation (`V/logic_relations.cpp:1080-1081`), and `\+ \+ G` runs `G` once, drops its
choice points, and succeeds if `G` did, with no bindings and with the effect kept, because the
effect is in C++ and not in the arena. A loop of n asserts therefore does not leave n marks. OAF-39
removes the wrapper (§6).

`retractall` ends with `fail` inside the negation, so the inner conjunction scans, erases each
clause, and fails; the negation then succeeds. This matches ISO's `retractall/1`: it succeeds
whether or not a clause matched, erases the matching clauses, and leaves the variables of `Head`
unbound.

**The clause argument.** `assertz(T)` reads `T` at run time. `T` may be `Head`, `(Head :- true)`, or
a variable bound to either. A body other than `true`, or a head that is a variable or a number, is
refused with the message forms of §4. `retract(T)` accepts the same shapes; for `(Head :- Body)` the
provider answers with `(Head :- true)`, so the graph's unification binds a variable `Body` to `true`
and fails for any other body. Facts only means a body other than `true` matches nothing.

**Undeclared predicates.** The table gives every case. "Static" means source clauses and no
declaration; "undefined" means neither.

| Goal           | Declared dynamic | Static                                 | Undefined and undeclared                | Control builtin or relation |
| -------------- | ---------------- | -------------------------------------- | --------------------------------------- | --------------------------- |
| a call         | store            | compiled clauses                       | fails quietly (recorded ruling, F4)     | the builtin                 |
| `assertz` etc. | adds             | `permission error: modify static` (D3) | refused: `not declared dynamic` (D1)    | `permission error`          |
| `retract`      | erases           | `permission error: modify static` (D3) | fails (no clause, as ISO)               | `permission error`          |
| `retractall`   | erases           | `permission error: modify static` (D3) | succeeds, creates nothing (ISO creates) | `permission error`          |

D1 is checked by the provider at run time, not by the compiler, so a declaration may follow the
first use of its predicate in the file (the lowering happens at query time, after the whole program
is read). A declaration must still come before the predicate's own clauses. The reason for D1
(assert needs a declaration) is F3: a call to `memo/2` compiled while `memo/2` was undefined is a
compiled failure. ISO has the assert create the predicate, and a later call would see it. Here the
call was lowered already and would keep failing, which is a silent wrong answer. A declaration lets
the lowering route the call to the store before any assert. Refusing the assert is the safe
alternative to creating a predicate that earlier compiled code cannot see.

### 3.2 Where the clauses live

```cpp
// V/logic_dynamic.{hpp,cpp}: new code, language-neutral, no Vprolog include.
namespace zigzag::vortex::logic {
using ClauseId   = std::uint64_t;   // never reused, Int64-safe
using Generation = std::uint64_t;   // starts at 1

struct DynamicLimits { std::size_t maxBytes; };  // no default: PR-31, E-Q15

class DynamicDatabase {
public:
  DynamicDatabase(VortexCore &, VortexStdLib &, DynamicLimits);

  Result<void> declare(const PredicateKey &);   // refusals of §3.1
  void noteStatic(const PredicateKey &);        // so a write to it is a permission error
  [[nodiscard]] bool declares(const PredicateKey &) const;

  // Seed: appended at program load or at instantiate; the published rank is the seed.
  Result<void> seedFromRank(const PredicateKey &, CellRef predicateCell);
  Result<void> appendClause(const PredicateKey &, CellRef clauseCell);   // Compiler, source order

  // Per context: the relations a lowering needs and the VM functions behind them.
  Result<void> registerInto(CompileContext &);  // ctx.relations.add per declared key, plus $ names
  void install(VortexVM &);                     // vm.setRelationProvider per name, bound to *this

  // A run is open while a query is: it is what a compaction waits for.
  class Run;  [[nodiscard]] Run beginRun();

  void forEachLiveClause(const PredicateKey &, const std::function<void(const StoredClause &)> &) const;
  [[nodiscard]] Generation generation() const noexcept;
  [[nodiscard]] std::size_t bytes() const noexcept;
};
}
```

**A clause is serialized, not held as cells.** `StoredClause` is a flat node vector: a variable (by
its number in the clause), an Int64, a double, a text (an atom and a string are both a text cell,
`X/vprolog/compiler.cpp:90-113`), or a compound (functor and child range). A cell number is never
stored, because a number does not name a cell for long: a truncating `release` reuses it
(`Z/arena_manifold.hpp:1089-1096`), and a collection moves cells (`V/module_runtime.cpp:987-989`).
The serializer is iterative (a 100,000-element list must not overflow the C++ stack, as `isCyclic`
already guarantees, `V/logic_compile_core.cpp:301`) and refuses by name a cyclic term (it reuses
`isCyclic`, `V/logic_compile.hpp:125`), a cell whose value is a reference (the `#N` literal,
`X/vprolog/ast.hpp:63-69`), an absent value, and a term with named fields or an open record (the
Vlog record terms Vprolog does not produce, `Z/vlog.hpp:96-108`). Variables in an asserted term are
renumbered; two occurrences of one variable stay one variable.

**Per clause:** `ClauseId`, an order key, `born`, an optional `died`, and the serialized term. **Per
predicate:** the clauses in an ordered map keyed by order key. `assertz` takes the next key above
the largest, `asserta` the next below the smallest, both starting from a fixed origin well above
zero, so position 0 (the emitted loop's start, `V/logic_relations.cpp:1034-1050`) sorts before every
clause. Clause order is therefore the order key order, and it is stable under compaction.

**Static targets and reserved names.** `instantiate` calls `noteStatic` for each `Snapshot`
`PredicateSet` export, and a `Compiler` for each predicate it holds static clauses for, so an update
of one is a permission error and not a quiet failure. `registerInto` also copies the keys of the
context's relations into the database, and a control builtin is recognized by `isControlBuiltin`, so
an update of a builtin is a permission error too.

**Seed and state.** For a module, the predicate cell's published `d.clause` rank holds the clauses
of the source file. They are the seed: `instantiate` calls `seedFromRank` for each dynamic
predicate, once per root, which appends them in rank order at generation 1. The published rank is
never read again, and `instantiate` does **not** put a dynamic predicate's cell in
`InstanceBody::predicates` (`V/module_runtime.cpp:2943-2947`), so the lowering finds no static
clauses for it (F3, F10) and the dispatch reaches the relation. For a `Compiler` session,
`compileClause` of a clause for a declared predicate links the clause on the predicate's rank as
today (so `moduleOf` can publish the seed) and also calls `appendClause`; the session's candidate
list leaves the predicate out.

**Why this is not the instance image.** ext §10.3 made a predicate with a non-`Snapshot` view
image-class: its clause cells imported into the image. That cannot hold the updates, since the image
is arena cells, and an arena cell written under a mark is undone (F8). The seed is the only part
that is cells, and it stays in the published module. `imageClass` (`V/module_runtime.cpp:2811`) does
not change, `InstanceBody::imageCells` does not grow, and a collection has nothing to retain for the
database (§7).

**Descriptor.** `UpdateView` becomes `{Snapshot, LogicalUpdate}` (`V/module_abi.hpp:202`). A
`PredicateSet` whose view is `LogicalUpdate` stores its ordinal in one dimension,
`d.module.update-view`, written by the builder and read by `readModuleInfo` (today it writes nothing
and the reader defaults every predicate, `V/module_descriptor.cpp:596`). The dimension is minted
only when used, so a module with no dynamic predicate keeps its `ModuleId` (core §6.4, the closure
digest). A module that uses the view requires the extension `ext.logic-update` through
`ModuleBuilder::addExtension` (`V/module_builder.hpp:130`), which OAF-34 (landed) refuses by name on
a runtime that has not enabled it (ext §3.2). OAF-40 enables the id; OAF-39 revises it (§6).

A Vprolog module also requires the extension when its source holds an update goal, declared
predicate or not: `assertz(T)` with a variable `T` compiles to `'$assertz'`, which a lowering with
no database would turn into a quiet failure (an unknown goal fails quietly, F4). So `instantiate`
gives **every module that requires `ext.logic-update` a database**, and the provider then refuses an
undeclared target by name (D1). A runtime without the extension refuses the module by name. The
composition root enables the id (ext §3.5): a Vprolog helper beside `Compiler::moduleOf` does it for
a `Runtime`, as VPL's `registerPayloadSchemas` does for its payloads
(`X/vpl/compile_module.cpp:43`).

### 3.3 The logical update view

ISO/IEC 13211-1 §7.5.4 says the clauses a call can see are fixed when the call starts, whatever
`assert` and `retract` do while it runs. The design realizes it with the database's one counter.

- `assertz`, `asserta`, and an erase each add 1 to the generation and stamp the new clause's `born`
  or the erased clause's `died` with the new value.
- A call's **snapshot** is the generation at its first `RelationNext` (`request.limit` absent). The
  provider returns it as the answer's `limit`; the emitted loop copies it into the call's limit
  slot, and every retry passes it back (`V/logic_relations.cpp:1073-1078`). Slots are arena cells
  whose writes are trailed, so a backtrack restores them exactly.
- A clause is **visible** to a call with snapshot `G` when `born <= G` and it has no `died` or
  `died > G`.
- A call's **position** is the order key of the clause it last answered. The next answer is the
  first visible clause with a greater key. A clause erased after `G` is still visible to the call. A
  clause added after `G` is not.

Consequences, each a test in §10:

1. `p(X), assertz(p(9))` never answers `X = 9`: `9`'s `born` is above the snapshot.
1. A clause retracted while an older call is still iterating is still answered by that call. The
   older call's later answers are unchanged.
1. `assertz(p(1)), p(X)` answers `X = 1`: the call starts after the assert, so its snapshot is at
   least the new `born`. This immediate visibility is what Prolog programs rely on, and what ext
   §10.3's `Transactional` (updates applied only at the outermost commit) could not give.
1. `retract(p(X))` is a call, so it has its own snapshot. The erase that follows each answer
   **fails** when the clause is already dead, so a clause erased by someone else since the snapshot
   is skipped and the retract moves on. A clause is therefore erased at most once, by the retract
   that saw it alive (the usual behavior of a system with a logical update view; ISO's text does not
   describe this race).

**`retract` erases only a clause that unified.** The provider answers with the renamed head and the
clause id, and the graph unifies the head with the goal's argument. Only when the unification
succeeds does `'$erase'(Id)` run. The provider's own pre-filter (below) is only an optimization, so
a clause the pre-filter passed and the unifier rejected stays. A test that makes the pre-filter pass
everything (a shared variable the filter cannot see) pins this (§10).

**The pre-filter.** Before it mints answer cells, the provider compares each bound goal argument
with the stored head argument: an atomic value must equal an atomic one, a compound must have the
same functor and arity, and a variable on either side passes. This skips clauses without allocating,
and it is sound (it never rejects a unifiable clause). It is a scan of the whole visible chain,
`O(n)` per call in the number of clauses; first-argument hashing is deferred (§11, E-Q16).

### 3.4 The read and write paths on the VM

**Read.** `registerInto(ctx)` adds one `RelationProvider` per declared key, named after the
predicate and with the predicate's arity, and `install(vm)` sets the VM function for each name. The
existing dispatch reaches it with no edit: a dynamic predicate has no static clauses, so
`hasUserClauses` is false, it is not a control builtin, and `ctx.relations.find` answers (F5).
`emitRelationGoal` emits the loop of F6 for it. The VM function is keyed by name only
(`relationProviders_` is a map from name), so it dispatches on `arguments.size()`; a clash with one
of the registry's own relation names (`setting/2`) is a declaration refusal.

**Write.** The same two calls register the four `$` relations: `'$assertz'/1`, `'$asserta'/1`,
`'$retract'/2`, and `'$erase'/1`. Their providers answer with the argument cells themselves (for the
two asserts and the erase), so the graph's unification is trivial, and with the renamed head and an
Int64 id cell (for `'$retract'`). The effect happens inside the provider, the first time it is
called for a position (a retry arrives at a later position and answers nothing).

This is a use of a read seam to write, and F7 says why that needs a statement: the documented
contract is "read-only accessor", and the VM does not undo a host effect if the step fails after the
provider returned. The statement for this card is:

- **D4 (interim).** A write provider is a documented exception to the read-only contract, confined
  to the four `$` names, and OAF-39 deletes it.
- **Effect before failure.** If `executeRelationNext` fails after the provider returned (an answer
  cell the arena does not hold, a write to a registered opcode cell refused,
  `V/vortex_vm.cpp:1417-1471`), the effect stays. The run is already failing and the query aborts
  with a named error, so no later goal observes the half state; the database simply holds the
  update. OAF-39's sink returns its result before the step publishes, which closes the window.

**Per-stream install.** `install(vm)` binds the VM functions to one database. A module context may
hold streams over two instances, and a stream resume reinstalls its own compile context's providers
(F11). OAF-40 adds `install` to that one site and to the query's first install, in
`V/module_runtime.cpp` (new-layer code). A `Compiler` session installs once per `solve`. The VM
functions capture a weak reference to the database, so a call that reaches a database `unload` has
freed (a stale function left on a long-lived VM) fails by name and does not touch freed memory.

### 3.5 Backtracking, cut, failure, and the trail

- **Backtracking never undoes the database.** The database is C++ memory, so a backtrack restores
  the arena (the call's position and limit slots, the answer cells) and nothing else. As in every
  Prolog, the effects of `assert` and `retract` survive the failure of later goals.
- **Cut** removes the retract's retry choice point and the call's remaining iteration, as for any
  relation. The wrapper `\+ \+` removes the write relations' retry points.
- **A failed query, `close(Abandon)`, and `Rollback` leave the updates.** There is no transaction.
  The extensions document's `Transactional` view would have rolled them back, and nothing needs it
  (§6, `PR-32`). A host that wants an all-or-nothing call instantiates anew.
- **The write scan** (F9) watches arena writes to published cells. The database is not an arena
  write, so a run that asserts does not trip it. The seed cells are only read, at `instantiate`.
- **`abolish/1` is not implemented.** ISO's `abolish` removes the clauses and the predicate. In this
  system an unknown predicate fails quietly (F4), so an empty dynamic predicate and an abolished one
  answer every call alike, and `retractall(p(_, ...))` does the removal. There is no
  `current_predicate/1` to tell them apart. The row stays in the refused table with its message. No
  consumer needs it, and a rarely used goal with an observable difference of zero is not justified.
- **`clause/2`** is the same scan without the erase, and it is out of scope: no one asked, and a
  `$clause` relation costs one line when someone does.

### 3.6 Generations, retirement, collection, and promotion

- **Module generations.** A new generation at a path is a new `ModuleId` with its own seed. An
  existing instance keeps the generation it was made from and its own database. A new instance
  starts from the new seed. State does not migrate between generations; that is hot upgrade, which
  the owner scheduled as its own plan (OAF-20, U-Q6).
- **Retirement.** `Context::retire` unlinks a published cell and says nothing about instances, which
  already hold their generation (core §6.7). The database belongs to the instance, so it outlives
  retirement and ends with `unload`, which returns `OpenScope` while a stream is open and otherwise
  drops the root's bodies and with them their databases.
- **Collection.** The database holds no cell, so `forEachRegistryCell` (`V/module_runtime.cpp:988`)
  has nothing new to visit and a compaction cannot dangle it. A collection that runs between two
  queries leaves the database intact (a test in §10).
- **Promotion and packaging.** The database is not exported. `exportModule` and `.xuzzpkg` carry the
  published seed and the descriptor only.
- **Dependencies.** Each module of a root's closure may have a database (`InstanceBody` is one per
  member). A Vprolog module depends only on `std:logic`, which declares none, so v1 has exactly one
  scope. A dependency's dynamic predicate is not reachable as dynamic from a dependent; that is
  undesigned and a query naming one is `Unsupported` (E-Q19).

### 3.7 Reclamation

Dead clauses cannot go while a call that could see them is alive. The database learns that from the
VM and not from the program. When a call starts, the provider records `(choice depth, snapshot)`
where the depth is `vm.choiceDepth()` (`V/vortex_vm.hpp:747`). The loop's retry `Choice` will be at
that index, so the call is alive exactly while the VM's depth is above it. A record whose depth is
at or below the current depth is dead (cut or exhausted), and a record with a depth above it is
conservative and kept. The **floor** is the least snapshot of the live records and of the call now
executing. A dead clause with `died <= floor` can be dropped. A new call that starts at the same
depth as an old record replaces it, because the old call's choice point must be gone for the depth
to be reused.

Safety comes from the floor alone, and it holds across streams: a stream that is open but between
pulls still has its choice points on the VM's stack, so its records stay live while another stream
compacts. With no stream open the stack is empty, every record is dead, and the floor is unbounded.
Compaction runs from the write providers when dead clauses outnumber live ones (a structural rule of
the amortization, not a tunable), and when the last open run ends (`Run`, a count of open query
runs, is only the trigger that frees memory held while the instance is idle). Positions are order
keys and ids are never reused, so dropping a dead clause cannot disturb a live call.

One case the rule does not cover, and does not meet: under an OR-parallel replay path, `Choice` may
not push a choice point (`V/vortex_vm.cpp:4464-4470`), so the depth would not rise above a call's
recorded depth. Replay runs on worker contexts that have no database (§3.9), so no call that holds a
snapshot is ever in one. A test pins that a context without a database refuses an update goal.

The consequence for the classic counter is exact: with `retract(counter(N)), !` the cut removes the
retract's choice point, the record goes dead, and the erased clause is reclaimed at the next
compaction. Without the cut the retract's call stays alive (it could still backtrack into the next
clause) and its snapshot pins the clause, so a loop of 100,000 bumps without cuts holds 100,000 dead
clauses until the query ends. That is the cost of the semantics and is bounded by the byte cap.

### 3.8 Limits and settings

The database counts its bytes (the serialized clauses, the record overhead, the text, live and dead)
and refuses an assert past `DynamicLimits::maxBytes` with `resource error: dynamic database full`.
The cap is a tunable, so it belongs in `system://settings` (AGENTS.md), as
`vortex.logic.dynamic_max_bytes` (`PR-31`). The design invents no default. The recommendation is 64
MiB, which is about 600,000 four-argument facts at an estimated 100 bytes each (argued, not
measured; the card measures the accounting). The logic cycle budget (10,000,000,
`V/vortex_stdlib.hpp:58`) bounds the work a run does but not the memory a cheap assert loop holds,
so it cannot stand in for the cap. `DynamicLimits` has no default constructor, and no cap is
invented. A `Compiler` has none until its host calls `setDynamicLimits` (from the setting), and a
`:- dynamic` directive before that is refused with `no dynamic database cap is configured`. A module
runtime reads an optional `RuntimeLimits::dynamicMaxBytes` (module layer, new code): when it is
empty, `instantiate` of a module that requires `ext.logic-update` is `Refused` with the same
message.

### 3.9 Determinism

The database's evolution is a pure function of its seed and the sequence of goals run against it.
Order keys, generations, and ids are counters. Iteration is over ordered maps. The one hash map (id
to clause) is only looked up. No clock, no random value, no address, and no thread appears. The
database is owned by one context, and a context is thread-confined (core §7.10). The paths of F14,
and replay, are handled as follows:

- **The host's batch-parallel path** builds one `Compiler` per worker and compiles only a goal, so
  each worker would have its own empty database, with no cap set and no declaration possible. An
  update goal there is refused (no cap, and D1), so no effect can leave a worker. Nothing to change.
- **The host's single-query path** compiles only a goal as well. Same.
- **The mesh source route** compiles a program and then calls `stdlib().solve` directly. A program
  with a dynamic predicate would lose its candidate (§3.2) and answer from nothing, a silent wrong
  answer. The route must refuse: after `compileProgram` it throws if `compiler.hasDynamic()` or
  `compiler.hasUpdateGoals()` (the compiler records that its rewrite emitted a `$` goal, which this
  route would lower as an unknown goal and fail quietly), with the message
  `dynamic predicates are not available to remote programs`. This is a caller edit and not a
  register entry. A remote program is untrusted and its determinism is the mesh's, so v1 does not
  give it a database.
- **A replay** of a module needs the seed's `ModuleId` and the sequence of calls. It needs nothing
  else (`ext.trace` is unfunded and adds no requirement here).

### 3.10 The callers

- **`Compiler`** owns a `DynamicDatabase`, creates it with the limits its constructor is given, and
  gains `declareDynamic`, `hasDynamic`, and `dynamicDatabase`. `customPredicates()` returns the
  static predicates only. `solve` and `solveOnce` build their context from
  `stdlib_.makeLogicContext` (public, `V/vortex_stdlib.hpp:502`), call `registerInto` and `install`,
  hold a `Run`, and call `logic::compileAndRunQuery` (public). Neither `VortexStdLib` nor the logic
  lowering changes. `moduleOf` gives a declared predicate
  `LogicDescriptor{.updateView = LogicalUpdate}` and adds the extension when the compiler has a
  declared predicate or has rewritten an update goal. It records the second in `hasUpdateGoals()`.
- **`apps/vprolog/main.cpp`**. The `assert(` command line is deleted (F2): an assert is now a goal
  and runs through the query path. `listing` and `:save` read the database for a declared predicate
  (`:- dynamic p/n.` and its live clauses, through an AST conversion so `formatClause` is reused)
  and the source list for the rest. `:save` is the explicit way to keep state (§8). The help text is
  updated.
- **`U/vortex_host.cpp`** and **`X/frontend_runner.cpp`**: see §3.9.

## 4. ISO conformance

What Vprolog already targets, from the code: ISO arithmetic with named errors and no error terms
(F13), ISO-shaped cut, `\+`, no occurs check (`design/vlog-logic-extension.md:309`), and a quiet
failure for an unknown predicate where ISO raises `existence_error`. The new goals follow ISO
13211-1 §7.5.4 (the logical update view) and §8.9 (`asserta/1`, `assertz/1`, `retract/1`,
`abolish/1`; `retractall/1` is from Cor. 2) with these deviations, each stated once.

| ID  | Deviation                                                                                    | Reason                                                                                                                                                             |
| --- | -------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| D1  | An assert on an undeclared, undefined predicate is refused. ISO creates a dynamic predicate. | A call lowered earlier would stay a compiled failure (§3.1, F3).                                                                                                   |
| D2  | A clause with a body other than `true` is refused. ISO accepts any callable body.            | Running a body needs `call/N`, not lowered (F13). A follow-up card, not in the dependency of this one (E-Q17).                                                     |
| D3  | Errors are named aborts of the query, not catchable error terms.                             | `catch/3` and `throw/1` are not lowered (F13). The messages carry ISO's error class names (`permission error`, ...).                                               |
| D4  | Interim only: writes go through relations (§3.4).                                            | Deleted by OAF-39.                                                                                                                                                 |
| D5  | `abolish/1`, `clause/2`, and `dynamic/1` as a run-time goal are absent.                      | §3.5. `abolish/1` stays refused by name. `clause/2` stays an unknown goal, a quiet failure as today (F4). `dynamic/1` as a goal is refused at compile time (§3.1). |

What conforms, each pinned by a test: the logical update view for calls and for `retract`; `assertz`
at the end and `asserta` at the front; `retract` nondeterministic on backtracking, and erasing a
clause even if a later goal fails; `retractall` that always succeeds and binds nothing; an asserted
fact that shares a variable between arguments keeping the sharing; a non-ground asserted fact
renamed apart on each call; a call to a declared predicate with no clauses failing; a permission
error for a static or builtin target.

**Error messages** (the convention of F13, `emitRaise`): `instantiation error: assertz/1`,
`type error: callable expected in assertz/1`, `permission error: modify static procedure foo/1`,
`representation error: a cell reference cannot be asserted`,
`representation error: a cyclic term cannot be asserted`,
`domain error: assertz/1 holds facts only (body is not true)`,
`resource error: dynamic database full`, and `existence error: foo/1 is not declared dynamic`.

## 5. Cards

### 5.1 OAF-40 — Vprolog dynamic predicates (L)

Depends on OAF-34 (landed: the extension gate, for the id and the early refusal), OAF-11, and OAF-17
(landed). Needs `PR-31` approved before its settings key lands; the rest has no register entry
(§9.1). Size L. The author's estimate, not a measurement: about 900 lines of new engine code, 400 of
Vprolog, 200 of module hooks, and 1,200 of tests.

Files, all new unless marked:

- `V/logic_dynamic.{hpp,cpp}` (new): the database, the serializer, the providers, the reclamation.
- `V/module_abi.hpp`, `V/module_descriptor.{hpp,cpp}`, `V/module_builder.hpp`: `LogicalUpdate`,
  `RuntimeLimits::dynamicMaxBytes` (optional), the dimension, `d.module.update-view` in
  `kModuleDimensionNames` (new-code files; the name list is the one place, ext §3.3).
- `V/module_runtime.cpp`: `InstanceBody::dynamic`; seed and exclusion at `instantiate`
  (`:2943-2947`); `registerInto` and `install` in `query` (`:3484-3493`) and at the stream resume
  (`:1930`); the `Run` around a query stream; enabling the id. Each is a call into the new file.
- `X/vprolog/parser.cpp`, `compiler.{hpp,cpp}`: the prefix operator, the directive, the rewrite, the
  database, `solve`, `moduleOf`.
- `apps/vprolog/main.cpp`, `X/frontend_runner.cpp`: §3.10 and §3.9.
- `X/system_docs.{hpp,cpp}`: the cap (`PR-31`, existing file).
- Tests (§10): `tests/xuzz/logic_dynamic_test.cpp`, `vprolog_dynamic_test.cpp`,
  `vprolog_dynamic_module_test.cpp`, and cases in `vprolog_parser_test.cpp` and
  `vprolog_e2e_test.cpp`.

Format and version impact: one new dimension name (a `ModuleId` changes only for a module that has a
dynamic predicate), one enumerator (`LogicalUpdate`, ordinal 1), one extension id
(`ext.logic-update`). No manifest, ops, or lineage change. `kAbiVersion` stays (ext §3.3).

### 5.2 OAF-39 — `ext.logic-update` seam (M, revised)

Previously L, with a staged list and a commit protocol (ext §10.3). Now **M**. Depends on OAF-40
(the consumer and the oracle), OAF-34, and OAF-35 (the service gate). It adds `StageClause` and
`StageRetract` (`PR-29`, as amended by `PR-32`) and `VortexVM::setUpdateSink`, switches the Vprolog
rewrite to emit them, deletes the four write relations and the double-negation wrapper, and moves
the extension id to `ext.logic-update.2`. §6 gives the split.

## 6. The split with OAF-39 and E-Q13

**Order: OAF-40 first.** The owner's landing order puts the consumer card before OAF-39 (rulings,
2026-12-14). The design reasons agree:

1. **The consumer found a defect in the seam as designed.** ext §10.3 staged updates and applied
   them when the outermost scope committed, so a goal after an `assertz` in the same query could not
   see it. Prolog needs the opposite. A seam built before its consumer would have been the wrong
   seam.
1. **OAF-40 needs no VM change.** Reads already use `RelationNext`, and the write path can use the
   same seam for an interim (F5, F6). So OAF-40 is complete and testable alone, with every semantic
   case of §10 passing.
1. **OAF-39 then has an oracle.** Its change is "emit rows instead of relations", and the test that
   decides it is OAF-40's suite, unchanged. The seam's own tests (the extension document's
   hand-built graphs and a recording sink) stay as they were.

**What OAF-40 leaves to OAF-39**, with each reason it is not just an optimization:

| OAF-40 interim                                     | OAF-39 replaces it with                                                                                      |
| -------------------------------------------------- | ------------------------------------------------------------------------------------------------------------ |
| Four `$` relations in the provider seam            | Two opcode rows and the sink; the rows carry `requiresService = "logic.update"`                              |
| `\+ \+` around each write to drop its choice point | A row that leaves no choice point                                                                            |
| Errors as strings out of a relation                | The row's own failure result, a typed fault                                                                  |
| No way to deny writes and still allow reads        | The sandbox golden file (OAF-35) lists `StageClause` apart from `RelationNext`, which every logic query uses |
| Bytes counted against the database's own cap       | The sink returns a refusal before the step publishes, and the instance quota (OAF-35) sees the bytes         |

The first is the strong one. OAF-35's profiles check the ops a module enumerates, and a logic
query's lowered code is minted by trusted C++, so a query is not denied under `Isolated` (it needs
`RelationNext`, which the profile never sees); a host cannot grant reads and refuse writes with
OAF-40 alone. OAF-39 is what lets it, and it must gate the staging rows where they are lowered or in
the sink, because the profile will not see them either (extensions §10.4). Without a host that needs
that, OAF-39 is a cleanup, and the owner may defer it again at no loss of function (E-Q18).

**How the rows differ from the approved text** (this is `PR-32`; the files and the count of rows are
`PR-29`'s):

1. **`StageRetract` takes a clause identity, not a head pattern.** Matching is the solver's job. A
   row that matched a head pattern would need a second unifier (V1). The row's operand is the id the
   read returned, and its result is a Bool: true if the clause was alive and is now erased.
1. **The sink applies at once.** It appends to, or erases from, the live database and returns. There
   is no staged list and no commit protocol. The sink's contract: synchronous, same thread, no
   re-entry into the VM, the result known before the step publishes.
1. **`Transactional` is dropped**, together with ext §10.3's staging, commit, and rollback rows of
   §10.7. No consumer exists, and a Prolog program cannot use it (§3.3). `UpdateView` is
   `{Snapshot, LogicalUpdate}`. If a consumer appears it appends ordinal 2 under its own extension
   id.
1. **The id moves to `ext.logic-update.2`** (ext §3.3: an incompatible revision is a new id). A
   module built under OAF-40 contains `$assertz` goal terms; a runtime with only OAF-39 would
   otherwise lower them as unknown goals and fail quietly. Requiring the old id refuses by name
   instead, and the module is rebuilt. OAF-39 also keeps the four `$` names in the refused-goal
   table for the same reason.

**The update sink and E-Q13.** E-Q13 asks whether `ext.host-services` should be designed before
OAF-39 so the contract executor, the link resolver, and the update sink share one seam. The recorded
default said yes if OAF-39 is unparked, and it is. **This design recommends no**, and asks the owner
(the ruling of 2026-12-14 did not answer E-Q13):

- The three seams are one function the VM calls synchronously. What `ext.host-services` reserves is
  different (`invokeIndependent` and posted turns, a thread and re-entrancy model, core §17) and has
  no consumer here. A table of named function slots would be built for three entries that share only
  the word "setter".
- A seam already exists for named, synchronous, non-re-entrant host functions:
  `setRelationProvider`, a map from name to function. If a generic table is wanted, it generalizes
  that, and the sink would be one more entry. That is a mechanical move of three setters, which ext
  §12.3 already says costs an edit and no redesign.
- OAF-40 does not depend on the answer, and OAF-39's contract stays small and testable alone.

The decision is deferred to the owner with this recommendation (E-Q13, §11).

## 7. Interactions

| With                                    | Effect                                                                                                                                                                                                                                                                           |
| --------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| The write scan (core §6.4)              | None: the database is not an arena write. A seed read is a read.                                                                                                                                                                                                                 |
| Collection (`reclaim`, `compact`)       | None: no cell is held. The database is C++ memory and is outside the arena's `maxCells` and the call's scratch budget, which is why the cap exists (§3.8).                                                                                                                       |
| Streams and LIFO (core §7.5)            | A snapshot lives in a stream's frame slots, so a stream opened, partly pulled, and resumed after another stream updated the database still sees its snapshot. A compaction drops only what no live call can see (§3.7), so another stream's update cannot take a clause from it. |
| OR-parallel (`kVortexOrParallelSearch`) | The batch path isolates by construction (§3.9). The setting is read at `U/vortex_host.cpp:111` and gates only a fan-out of independent queries.                                                                                                                                  |
| Sandbox (OAF-35)                        | A logic query runs under any profile: its lowered code is minted, not enumerated. OAF-39 adds the write gate.                                                                                                                                                                    |
| `ext.trace`, `ext.migration`            | Unfunded; §3.6 and §3.9 say what they would need.                                                                                                                                                                                                                                |

## 8. Persistence

**An asserted fact does not survive.** It lives until its root instance is unloaded, or, for a
`Compiler`, until the session ends. A published module holds only its seed. There is no export of
the database, and `exportModule` and `.xuzzpkg` never see it. Two ways to keep state exist and are
the user's act: the REPL's `:save`, which writes the live clauses as Prolog source (§3.10), and a
host that runs `forEachLiveClause` and writes a source. A durable, replayable database is a separate
design (`ext §15` item 7, "a generation per commit"): it makes each commit a module with a new
`ModuleId`, needs `publish` with an empty stack, and suits a rarely updated knowledge base. It is
not default and not in this card.

## 9. Register entries

Core §14: a change that can live in a caller or compiler is not an entry, and the new `module_*`
files are new code. OAF-40's edits are all of those kinds except the settings table.

### 9.1 Edits that need no entry, with the reason each is not an existing core file

| Edit                                                                                                                    | Why it is not a register entry                                                                                                                   |
| ----------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------ |
| `V/logic_dynamic.{hpp,cpp}`                                                                                             | New code. It uses only public interfaces: `RelationRegistry::add`, `VortexVM::setRelationProvider`, `VortexVM::choiceDepth`, `Vlog`, `isCyclic`. |
| `V/module_*` hooks                                                                                                      | Module layer, new code of OAF-11 (core §14; ext §13 treats these files the same way)                                                             |
| `X/vprolog/*`, `apps/vprolog/main.cpp`, `X/frontend_runner.cpp`                                                         | Callers and the compiler (core §14, "Frontend files changed")                                                                                    |
| No edit to `V/logic_compile*`, `V/logic_dispatch.cpp`, `V/logic_relations.cpp`, `V/vortex_vm.*`, or `V/vortex_stdlib.*` | The dispatch already reaches a registered relation (F5), and the context and the solve entries are public.                                       |

### 9.2 `PR-31` (pending owner approval): the database's byte cap as a setting

| Field                 | Entry                                                                                                                                                                                                        |
| --------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| Card                  | OAF-40                                                                                                                                                                                                       |
| Existing files        | `X/system_docs.{hpp,cpp}`: one key, `vortex.logic.dynamic_max_bytes`                                                                                                                                         |
| Why not in the caller | The settings table is the registry for tunables (AGENTS.md; ext §13, PR-28's note), and a host reads it through `getSetting`. A constant in the card would be a naked magic number the owner has not chosen. |
| Price                 | One documented setting. No default is shipped until the owner chooses (E-Q15); the recommendation is 64 MiB. Not a hot path.                                                                                 |
| Fallback              | `DynamicLimits` is built by the host from a constant of its own. The key is then absent, and each host fixes its own cap.                                                                                    |

### 9.3 `PR-32` (pending owner approval): OAF-39's rows as revised by this design

| Field                 | Entry                                                                                                                                                                                                                                                                                     |
| --------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Card                  | OAF-39                                                                                                                                                                                                                                                                                    |
| Existing files        | Those of `PR-29`: `V/opcode_kind.hpp`, `V/opcode_table.hpp` (two rows), `V/vortex_vm.{hpp,cpp}` (`setUpdateSink`, two executors); and added by this entry, `V/logic_compile_core.cpp` (four rows in the refused-goal table for the `$` names, §6)                                         |
| What changes          | `PR-29`'s text (ext §13) says `StageRetract` takes "a head pattern" and ext §10.3 gives the sink a deferred commit. This entry makes `StageRetract` take a clause identity, makes the sink apply at once, and drops `Transactional` (§6). The rows' extension id is `ext.logic-update.2`. |
| Why not in the caller | As `PR-29`: the rows need VM dispatch, and a caller can neither add a row nor hold the sink. The operand change is forced by V1 (one unifier).                                                                                                                                            |
| Price                 | As `PR-29`: two rows, one function-pointer member. A smaller card than approved.                                                                                                                                                                                                          |
| Fallback              | `PR-29` stands as approved, and the card builds a deferred commit and a head-pattern match. That design cannot serve Prolog (§3.3, §6), so the interim relations of OAF-40 would stay permanently. They are correct, only slower and not gateable.                                        |

`PR-29` itself is approved (2026-12-14). `PR-32` asks the owner to accept the revision of what it
covers, and OAF-39 does not start before the owner decides it.

## 10. Tests

All run headless under the test environment of `docs/testing.md`. "Argued, not run" cases carry the
expected outcome.

### 10.1 The classic programs

Each has an exact expected answer (computed by hand from §3.3).

| Case                            | Program and query                                                                                                                                                                                                | Expected                                                                                                                                                 |
| ------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Counter                         | `:- dynamic counter/1.` `counter(0).` `bump :- retract(counter(N)), !, N1 is N + 1, assertz(counter(N1)).` Query `bump, bump, bump, counter(X).`                                                                 | `X = 3`, one solution. A second query `counter(X)` in the same session also gives `X = 3`.                                                               |
| Counter, long                   | The same, `bump` run 1,000 times by a recursive driver `loop(0). loop(N) :- N > 0, bump, M is N - 1, loop(M).` (1,000 and not more: the solver's cost grows with recursion depth, OAF-31)                        | `counter(X)` gives `X = 1000`. The database holds one live clause after the run, and its bytes stay below a fixed bound (§3.7). Argued, not run.         |
| Memoization                     | `:- dynamic memo/2.` `memo(0, 0).` `memo(1, 1).` `fibm(N, F) :- memo(N, F), !.` `fibm(N, F) :- N > 1, A is N - 1, B is N - 2, fibm(A, FA), fibm(B, FB), F is FA + FB, assertz(memo(N, F)).` Query `fibm(20, F).` | `F = 6765`. Then `memo(N, F)` has 21 solutions in order `N = 0 .. 20`, since each `assertz` runs as the recursion unwinds.                               |
| Assert not seen by its own call | `:- dynamic q/1.` `q(1).` `q(2).` `grow :- assertz(q(9)).` Query `q(X), grow.`                                                                                                                                   | `X = 1`, then `X = 2`, and no `X = 9`. A later `q(X)` has four solutions: `1, 2, 9, 9`.                                                                  |
| Retract during iteration        | `:- dynamic item/1.` `item(1).` `item(2).` `item(3).` `touch :- retract(item(3)).` `touch.` Query `item(X), touch.`                                                                                              | `X = 1, 1, 2, 3` (four solutions). The call to `item/1` still sees `item(3)` after the first `touch` erased it. A non-logical view would give `1, 1, 2`. |
| Backtracking over `assertz`     | `:- dynamic seen/1.` Query `member(X, [a, b, c]), assertz(seen(X)), fail.` then `seen(Y).`                                                                                                                       | The first query is `false`. The second gives `Y = a`, `b`, `c` in order.                                                                                 |
| Retract is nondeterministic     | `:- dynamic r/1.` `r(1).` `r(2).` `r(3).` Query `retract(r(X)), X >= 2.`                                                                                                                                         | `X = 2`, then `X = 3`. `r(1)` is gone though the goal after it failed. Afterwards `r(Y)` is `false`.                                                     |
| `asserta` order                 | `:- dynamic z/1.` Query `asserta(z(1)), asserta(z(2)), assertz(z(3)), z(X).`                                                                                                                                     | `X = 2, 1, 3`.                                                                                                                                           |
| `retractall`                    | The program of the retract row, with `r(1)`, `r(2)`, and `r(3)` present again. Query `retractall(r(2)), r(X).` then `retractall(r(_)), r(X).`                                                                    | `X = 1, 3`, then `false`. Each `retractall` succeeds.                                                                                                    |

### 10.2 Store and provider cases (`logic_dynamic_test.cpp`)

| Area           | Required case                                                                                                                                                                                                                       |
| -------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Visibility     | `born` and `died` against a snapshot, for a clause born before, at, and after it, and died before, at, and after it. `asserta` sorts before every existing clause and after none born later.                                        |
| Erase is exact | `retract(q(Y, Y))` over `q(1, 2), q(3, 3)` erases only `q(3, 3)`, with the pre-filter disabled so it is the unifier that rejects `q(1, 2)`.                                                                                         |
| Erase once     | `'$erase'` of a dead or unknown id fails. Two retracts of one clause erase it once.                                                                                                                                                 |
| Serialization  | A ground term, a shared variable, a nested list, and a 100,000-element list round-trip through the store and back, with variables renamed apart per call. Each refusal of §3.2 (cyclic, reference, absent, named field) is by name. |
| Rules          | `assertz((p(X) :- q(X)))` is `domain error`. `assertz((p(1) :- true))` is a fact.                                                                                                                                                   |
| Reclamation    | A dead clause behind a live call is kept. After a cut removes the call's choice point, the next compaction frees it. `Run` count at zero compacts. A position and an id held by a live call survive a compaction.                   |
| Cap            | An assert past `maxBytes` is `resource error`, and the database is unchanged by the refused assert.                                                                                                                                 |
| Determinism    | The counter program, run twice in two fresh sessions, gives equal ids, generations, and clause order at each step.                                                                                                                  |
| Declaration    | A control builtin, a relation name (`setting/2`), a `$` name, and a predicate with static clauses are each refused.                                                                                                                 |
| Arity zero     | `:- dynamic done/0.` with `done` asserted, called, and retracted (a flag): a call, `assertz(done)`, and `retract(done)` work with no arguments, and a retry after the answer fails.                                                 |

### 10.3 Vprolog and module cases

| Area               | Required case                                                                                                                                                                                                                                                                                                                           |
| ------------------ | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Parser             | `:- dynamic foo/1.`, `:- dynamic foo/1, bar/2.`, `:- dynamic([foo/1, bar/2]).`, and `:- dynamic(foo/1).` all parse and declare. Another directive is still ignored. `dynamic/1` as a goal in a body or a query is refused at compile time.                                                                                              |
| Errors             | Each message of §4 for its case. `assertz` of an undeclared predicate (D1), of a static one (permission), and of a number (type). `retract` of an undefined one fails.                                                                                                                                                                  |
| Fail-safe          | A program run through a direct `stdlib().solve`, as the mesh route does, is refused by that route's guard when it declares a dynamic predicate or has an update goal; it does not fail quietly.                                                                                                                                         |
| No quiet failure   | A module with `assertz(T)` (variable `T`) and no declaration instantiates with a database, and the goal is refused by name (`not declared dynamic`); it is not a quiet failure. A mesh-route program with an update goal and no declaration is refused (§3.9). `Compiler::hasUpdateGoals()` is true after the rewrite emits a `$` goal. |
| Module seed        | A module with `:- dynamic counter/1. counter(0).` instantiates with one clause. Two instances of one module have independent state. A third instance of a new generation starts from its seed.                                                                                                                                          |
| Module persistence | `bump` then `counter(X)` as two `Context::query` calls on one instance gives `X = 1`. After `unload` and a new `instantiate`, `X = 0`. A `reclaim` between the two calls changes nothing.                                                                                                                                               |
| Streams            | Open a query over `item/1`, pull one answer, open a second stream that retracts and asserts, close it, and pull the first again: it still gives its snapshot. A compaction with the first open drops nothing it needs.                                                                                                                  |
| Refusal by name    | A module with a `LogicalUpdate` predicate on a runtime without `ext.logic-update` is `Unsupported` with the extension's name, not `Malformed` (OAF-34's early read).                                                                                                                                                                    |
| Identity           | A module with no dynamic predicate has the same `ModuleId` before and after the card. A published module's cells are unchanged by any run (the write scan stays clean).                                                                                                                                                                 |
| REPL (end to end)  | `assertz(foo(1)).` at the prompt after `:- dynamic foo/1.`, then `foo(X).`; `listing(foo).` shows the live clause; `:save` writes it. The `assert(` command line no longer exists.                                                                                                                                                      |
| Interleaving       | Two instances, each with a stream, pulled alternately: each stream's relations resolve to its own database (F11).                                                                                                                                                                                                                       |

### 10.4 Measurements the card records

The cost of a call over 1,000 and 10,000 clauses with a bound first argument (linear, §3.3) and of
10,000 asserts (the wrapper's cost), so E-Q16 is decided on numbers. The owner sets any accepted
regression.

## 11. Open questions for the owner

Each has a recommended default so work can proceed on it.

| ID    | Question                                                                                                          | Recommended default                                                                                                                         | Blocks                |
| ----- | ----------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------- | --------------------- |
| E-Q13 | `ext.host-services` before OAF-39? (The recorded default was yes if unparked.)                                    | No (§6). Keep `setUpdateSink` as its own setter; generalize `setRelationProvider` if a table is ever wanted.                                | OAF-39                |
| E-Q15 | The default of `vortex.logic.dynamic_max_bytes`, and whether `PR-31` is wanted.                                   | 64 MiB, with `PR-31` approved. The card measures the per-clause accounting first.                                                           | OAF-40 (setting only) |
| E-Q16 | A first-argument hash index, if the measured call cost over 10,000 clauses is not acceptable?                     | Not in this card. A later card adds it behind the same provider; `design/vlog-logic-extension.md` §6.3 describes the rank-indexing problem. | none                  |
| E-Q17 | Dynamic rules (asserted bodies) need `call/N`. A card for `call/N`, then for dynamic rules?                       | Yes as OAF-41, after OAF-40. `call/N` is also what `findall/3`, `forall/2`, and `->` need, so it serves more than this.                     | none                  |
| E-Q18 | After OAF-40, is OAF-39 still wanted if no host needs to gate writes apart from reads?                            | Yes, as scheduled: it is the typed, gateable, cheaper path, and the owner unparked it. The owner may defer it with no loss of function.     | OAF-39                |
| E-Q19 | A dependent module reaching a dependency's dynamic predicate.                                                     | Unsupported in v1; each root scope has its own database. Revisit when a second Vprolog module depends on another.                           | none                  |
| E-Q20 | The mesh source route: refuse a program with dynamic predicates (this design), or give each job its own database? | Refuse. A remote job's determinism is the mesh's, and nothing needs it.                                                                     | none                  |
| E-Q21 | OAF-39's id: `ext.logic-update.2` (refuse stale modules by name), or keep one id and rebuild?                     | `.2`. The pre-production ruling allows either, and the refusal by name is cheap and safe.                                                   | OAF-39                |

## 12. Rejected alternatives

1. **Asserted clauses as arena cells linked onto the predicate's rank.** F8 undoes them on
   backtracking, F9 refuses them on a published predicate, and F3 means the running query would not
   see them. This is the "a clause written under a live choice point" case of core §9.4.
1. **A transient overlay of arena cells above all marks.** The arena is a stack; a cell above a mark
   is truncated by the mark's `release`, and no cell can be minted "below" an existing mark.
1. **A second arena for the database.** The VM reads one arena, so each answer is a copy anyway; the
   copy is the materialization of a serialized clause, with a second manifold's cost and no gain.
1. **Re-lowering the query after each update** (ext §15 item 5). The frames, choice points, and
   bindings are compiled code and arena cells; there is no map from old state to new.
1. **Staging updates until the outermost commit** (ext §10.3, `Transactional`). It does not give the
   immediate visibility Prolog relies on (§3.3), and nothing else asks for it.
1. **A dispatch hook for goal emitters** (a core edit to `V/logic_dispatch.cpp`) so OAF-40 could
   emit deterministic writes with no wrapper. It would duplicate the rows OAF-39 is approved to add.
1. **Treating `retract` as a head-pattern match inside the sink.** It needs a second unifier,
   against V1, and it erases a clause that the goal's own unification might still reject.
1. **Creating a predicate on the first assert (ISO)**, with a rewrite of earlier compiled calls. The
   calls are already lowered (F3), and the alternative is a re-lowering (item 4).
1. **Pinning snapshots by a counter of open calls.** A cut or a backtrack ends a call without
   telling the database, so the count would leak and nothing would ever be reclaimed. The VM's
   choice depth is the one signal that does not.

## 13. The critique pass

One pass, made by the author after the draft was complete, and not by an independent critic. The
method was a cold re-read of this document and the edits to the two others against the code, with
each `file:line` citation looked up again, and a hand trace of five of the programs of §10.1
(counter, memoization, assert during iteration, retract during iteration, and the nondeterministic
retract) through the generation rules of §3.3. The counter, memoization, and
retract-during-iteration answers come out as the table says.

**Defects found and fixed.**

1. **A rewrite that could fail quietly.** The first draft rewrote `assertz(T)` to a `$assertz` goal
   and had no guard for a lowering with no database, which treats an unknown goal as a quiet
   failure. The mesh route (which calls `stdlib().solve` directly) and a module with no declared
   predicate both reached it. Fixed: every module that requires `ext.logic-update` gets a database,
   an update goal makes the module require it, the compiler records `hasUpdateGoals()`, and the mesh
   route refuses (§3.2, §3.9).
1. **D1 was compile-time and so order-dependent.** A declaration after the first use would have been
   refused. Now the provider checks at run time (§3.1).
1. **A dynamic name could replace a stdlib relation's VM function.** The VM keys relation functions
   by name only, so a dynamic `setting/3` would have replaced `setting/2`. The declaration refusal
   now covers a shared name at any arity (§3.1).
1. **Reclamation safety was stated in terms of a run count.** A count of open runs is weaker than
   the choice-depth floor and double-counted it. The floor is now the safety argument and the count
   only the idle trigger, and the one case the floor does not cover (the oracle replay of
   `V/vortex_vm.cpp:4464-4470`) is stated (§3.7).
1. **"No default constructor for the cap" would break every `Compiler(core)`.** Replaced by
   `Compiler::setDynamicLimits` and an optional `RuntimeLimits::dynamicMaxBytes`, which refuse
   instead of defaulting (§3.8).
1. **`dynamic(foo/1)` typed as a goal answered `false`.** It is now refused at compile time, and the
   REPL sends a `:-` line to the directive handler (§3.1).
1. **`clause/2` was called "refused by name" and is not.** It is not in the refused-goal table, so
   it fails quietly as today. D5 says so (§4).
1. **`PR-32` omitted a file.** Keeping the four `$` names refused after OAF-39 needs four rows in
   `V/logic_compile_core.cpp`, an existing core file; both copies of the entry now list it.
1. **A test would hit OAF-31.** The long counter ran 10,000 deep, where the solver's cost grows with
   the square of the depth; it runs 1,000. Two table rows referred to the wrong previous row or the
   wrong message form, and three cross-references pointed at the wrong section.
1. **An unverified claim and a quotation.** The text said SWI-Prolog skips an erased clause on
   backtracking into `retract`, and quoted ISO for `retractall`. Neither was checked, so the first
   became "the usual behavior" with a note that ISO is silent, and the second a paraphrase. The
   section numbers cited for ISO are §7.5.4 (confirmed by a search) and §8.9 (not confirmed to the
   sub-clause; none is cited).
1. **A stale function on the VM could touch a freed database.** The VM function now holds a weak
   reference and fails by name (§3.4).
1. **The arity-zero predicate and the permission-error path had no case.** Added to §10.2 and §3.2.

**Defects found and not fixed, with the reason.**

1. **Nothing was run.** Every behavior claim is argued from the code. The ones most likely to need a
   correction on a build: that `RelationNext` publishes an answer slot that is the argument cell
   itself (a cell unified with itself), that a zero-argument `RelationNext` is accepted (the
   executor requires `slots.size() == fixedOutputs + arity`, which holds for zero), and that the
   `\+ \+` wrapper leaves no choice point. Each has a test in §10.
1. **A call costs `O(n)` in the clause count**, and a loop of cut-less retracts holds its dead
   clauses until it ends (§3.3, §3.7). Both are stated costs, measured by the card (§10.4), and the
   index is E-Q16.
1. **The interim write path has an effect-before-failure window** (§3.4). It closes only at OAF-39.
1. **The size of OAF-40 and the 64 MiB figure are the author's estimates.**
1. **This is one reader's pass.** No critic reviewed it, and neither did the owner. The two register
   entries and the answers to E-Q13 and E-Q15 to E-Q21 are the author's recommendations.
