# vagent doc-alignment review — auditor A5 (migration / missing-features / module-checking lane)

**Scope:** `design/vagent-metacircular-missing-features.md`,
`design/vagent-self-hosting-migration.md`, `design/vagent-module-checking-plan.md`.

**Method:** read all three docs in full; checked every decision-set item (D1–D7) against the current
tree (`apps/common/xanadu/vagent/{parser,checker,compiler,decls,executor,adapter,token}.cpp`,
`apps/common/xanadu/vagent/stdlib/*.vagent`,
`apps/common/xanadu/vortex/{vortex_vm.hpp,vortex_stdlib.cpp}`, `tests/xuzz/vagent_*`), the converged
plan `design/vagent-stdlib-refactoring-plan.md` (status CONVERGED), the landing tracker
`design/vagent-harmonization-and-missing-features-implementation-plan.md`, and recent commits
(`1ddc3a37` ResolveIdentsPass, `94578b8e` DeclCatalogPass, `096a1a63` first real `.vagent` pass,
`aa927e9c`/`03b47a8c`/`68a0a1ef` stdlib-plan convergence). Docs were not edited.

**Worktree state note:** the tree is far ahead of all three docs. `ResolveIdentsPass` landed
(`1ddc3a37`), the stdlib refactoring plan converged with the owner-ruled scan-fragment idiom
(`03b47a8c`), `compiler.vagent` (`behavior StagedCompiler`) and `coordinator.vagent`
(`agent CompilerCoordinator`) now exist as the only live/tested stdlib units, P26–P39 are
partially-to-fully landed per the implementation plan's register, and `OpcodeKind` grew to 68
(`vortex_vm.hpp:28-146`) while `emitter.vagent` still maps only kinds 0–56.

## Per-doc tally

| Document                                | BLOCKING | MAJOR | MINOR | INFO | Verdict        |
| --------------------------------------- | -------- | ----- | ----- | ---- | -------------- |
| vagent-metacircular-missing-features.md | 0        | 7     | 8     | 2    | NEEDS-REVISION |
| vagent-self-hosting-migration.md        | 0        | 4     | 3     | 2    | NEEDS-REVISION |
| vagent-module-checking-plan.md          | 1        | 1     | 3     | 1    | NEEDS-REVISION |

## Verified-aligned checks (no findings)

Confirmed against source so the negative space is on record:

- **D1/D2 scan idiom:** none of the three docs shows subject-taking scan builtins,
  `in_class`/`scan_class`/`scan_*` helpers, `let res := …` Bool wrappers, `== true` on scans, or
  bare scan goals in value position. The module-checking doc's one scan example
  (`p.value ? (scan.tab(scan.match("ID:")) & scan.tab(scan.upto(";")))`, :123) uses the correct
  Form-B attachment shape. `?` precedence is 2, non-associative (`parser.cpp:65-67`);
  `scan s with {…}` desugars to `s ? body` (`parser.cpp:1550-1561`); the nine lowered builtins are
  exactly `tab move match many upto any find pos subject` (`compiler.cpp:307-318` `kBuiltins`;
  `compiler.cpp:4230-4288` ambient `Scan*` emission); `bal`/`tab_end` are checker-admitted
  (`checker.cpp:1117,1121`) but compiler-refused — phantom per D5, and correctly absent from every
  doc's "available" lists.
- **D3:** no `|`-for-dispatch anywhere; `|` appears only as goal alternation in prose/grammar.
- **D4:** no `== false`, `!= true`, `!= false`, or `== true` goal-traps in any doc.
- **D5:** `believes`/`findall`/`for believes`/scalar `believes` and `forget ?var` are never
  presented as available; no doc claims host verbs work outside clause bodies.
- **D6:** `find`/`upto` are never described as generators or resumable in any doc.
- **D7 counts:** no doc states a wrong `OpcodeKind`/`isReservedWord`/`DeclKind` count *except* the
  flagged "57 opcodes"/"20-kind" items below; `goal`/`plan` placement claims are absent rather than
  wrong.
- **Map API:** the missing-features doc uses only `Map{…}` literals, `Map<K,V>` types,
  `map[key]`/`map[key]?`/`map[key]!` subscripts, `map.get(key)`, and `for (k,v) in map` — all landed
  (`compiler.cpp:4311-4386`, `checker.cpp:1567-1597,2917`). No `.values()`/`.contains()`/
  bare-function misuse.
- **Module/import representation:** no doc claims `DeclKind::Module`/`DeclKind::Import` exists; the
  module-checking doc correctly describes `Program::imports` as program-level metadata.
- **Match lowering:** the missing-features doc's "deterministic decision trees, no
  `#Choice`/`#Fail`" claim matches the landed lowering (`compiler.cpp:3413-3435` Eq/Branch chain).

## Findings

### BLOCKING

**B1 — `vagent-module-checking-plan.md` "Evidence from the current frontend" (:14-18): the import
gate and callee-resolution model are described as two-path/two-branch — the checker now has five
import families with three different binding semantics.**

Stale claim: "`Checker::run` recognizes only the two paths `std:agent` and `std:goal`. It does not
validate selected exports or alias collisions. `Checker::function` has independent hardcoded
resolution branches: `std:agent` aliases are ignored, while `std:goal` aliases also expose selected
names unqualified."

Correct position: `Checker::run` admits `std:agent`, `std:goal`, `std:meta`, `std:zigzag`,
`std:hypertime`, and the `std:compiler:*` prefix, refusing everything else
(`checker.cpp:3686-3696`). `Checker::function` now has five qualifier-keyed branches with different
alias contracts: `std:agent` resolves only the literal qualifier `"std:agent"` — aliases still
ignored (`checker.cpp:1064`); `std:goal` honors alias-qualified calls *and* exposes selected names
unqualified (`checker.cpp:1103-1124`); `std:hypertime` likewise (`:1125-1165`); `std:meta` likewise
(`:1204-1239`); and `std:zigzag` is deliberately **qualifier-only** —
`qualified = qualifier && *qualifier == alias` (`:1171-1203`), so an unqualified `make_cell(…)`
never resolves even when imported and selected. The doc's proposed uniform binding rule "an import
without `as` exposes its selected source exports unqualified" (:72-75) would *change* zigzag's
landed qualifier-only surface — a policy conflict the plan does not flag.

Why BLOCKING: this is the doc's stated evidentiary foundation ("The check-only frontend and its
current tests are the baseline", :3-4) and it is now false; the export catalog and `ImportScope`
design built on it would mis-scope every module family added since. Suggested fix: rewrite the
evidence section against `checker.cpp:3680-3697` and `:1064-1288`; record per-module binding
semantics (literal-path / alias+unqualified / qualifier-only) before the "Binding decisions"
section; re-run the :24-32 repro table — the std:agent/std:goal rows still hold (those branches are
unchanged) but the table no longer covers the surface.

### MAJOR

**M1 — `vagent-metacircular-missing-features.md` §4.1 (:304-339), §4.2 (:341-388), P28 (:1011):
`behavior StagedCompiler` and `agent CompilerCoordinator` are presented as unimplemented proposals —
both now exist as the only live/tested stdlib units, with documented residuals.**

Stale claim: §4 specifies the two coordination patterns as the architecture to build ("Unifying the
eleven isolated stdlib components through both an in-turn synchronous pass pipeline … and a
distributed multi-agent BDI swarm", :36-40); P28 says "Implement `behavior StagedCompiler` … and
`agent CompilerCoordinator`" (:1011).

Correct position: `apps/common/xanadu/vagent/stdlib/compiler.vagent` implements
`behavior StagedCompiler` as a `StageRequest{stage,module,agent}` dispatch contract (8 named pass
agents), and `stdlib/coordinator.vagent` implements `agent CompilerCoordinator` +
`agent CompileWorker(path:Str)` with events `CompileAll`/`CompileUnit`/`UnitCompiled`/
`CompilationComplete`/`CompileFailed`. The converged plan records that only these two units are
live/tested and that cross-module member-def dispatch remains the metacircular plan's §5.2 residual
(`vagent-stdlib-refactoring-plan.md:23,38`). coordinator.vagent itself documents the residuals the
doc's §4.2 example glosses over: the worker→coordinator report channel is inexpressible today
(`tell` demands an `Agent` target while `parent` is `Opt<Agent>`; emit payloads marshal literals
only), so `UnitCompiled`/`CompilationComplete` are declared contracts not yet delivered. The doc's
§4.2 example also diverges from the landed contract (`CompileRequest{path}` /
`CoordinateCompilationPlan` vs the landed `CompileAll{units}` tally-clause design).

Suggested fix: mark §4/P28 "scaffold landed — see stdlib/compiler.vagent, coordinator.vagent";
reconcile the §4.2 example's event/plan names with the landed contract or annotate it as the
original sketch superseded by coordinator.vagent; point at the §5.2 residual for the cross-module
dispatch the swarm example assumes.

**M2 — `vagent-metacircular-missing-features.md` §2.2 (:132-177), §4.2 (:355-388): `std:io`/
`std:env` are specified and used as source-callable — the runtime substrate landed but no
source-callable surface exists, so the examples cannot compile.**

Stale claim: §2.2 specifies `module std:io`/`module std:env` def surfaces; §4.2's coordinator
example calls `std:io:read_file(path)`, `std:io:eprint`, `std:io:print` (:356, :375-376, :384) as
ordinary VAgent code.

Correct position: the runtime modules landed — `buildIoModule`/`buildEnvModule` export
`read_file`/`read_stdin`/`print`/`eprint`/`args`/`get_var` host ops (`vortex_stdlib.cpp:8040-8159`,
impl-plan P26 "LANDED") — but the VAgent source surface did not: `import std:io`/`std:env` is
refused by the checker allowlist (`checker.cpp:3686-3696` — only
`std:agent`/`std:goal`/`std:meta`/`std:zigzag`/`std:hypertime`/`std:compiler:*` pass), there are no
`std:io`/`std:env` signature rows in `Checker::function`, and no `std:io`/`std:env` rows in the
compiler's `moduleCall` table (`compiler.cpp:329-394`). The spec's `Result<Str, IoError>` return
also names `IoError`, which is not an admitted type (`checker.cpp:807-810` scalar set; only
`ZigzagError`/`CellValue`/`MicroVersion` of the error-ish names are scalars, and `Result` is
return-type-only per `:799,817-820`).

Suggested fix: split §2.2 into "runtime substrate (landed)" vs "source-callable surface (residual:
import-gate entry + checker signatures + compiler moduleCall rows)"; annotate the §4.2 example as
dependent on that residual or route the calls through a declared local `def` wrapper; decide the
`IoError` spelling (admit it or reuse `ZigzagError`-style scalar).

**M3 — `vagent-metacircular-missing-features.md` §6.1 (:454, :488): `match` arm separators are given
as comma-or-newline — the landed grammar accepts semicolon-or-newline only.**

Stale claim: `MatchExpr ::= "match" Expr "with" "{" (MatchArm ("," | "\n")*)* "}"` and "Arms are
separated by commas `,` or newlines."

Correct position: match arms are separated by `separators()` = `Newline | Semicolon` only
(`parser.cpp:208-210`, arm loop `:1502-1521`); a literal `,` between arms is a parse error. This
matches D7 ("match arms are separated by semicolon/newline") and deliberately differs from multi-arm
*plans*, which do take comma/newline and reject `;` (`parser.cpp:783-828` — the parser comment even
cites this doc's EBNF for the plan form). The doc's own §7.2 plan grammar
(`PlanArmList ::= (PlanArm ("," | "\n")*)+`, :585) is correct — the two constructs were conflated.

Suggested fix: change the match grammar to `(";" | "\n")` separators (or "newline or semicolon"),
and add a one-line contrast noting plan arms keep comma/newline.

**M4 — `vagent-metacircular-missing-features.md` §8.4 (:789): `MapEntryList` allows newline as an
entry separator — the landed `Map {…}` literal requires commas.**

Stale claim: `MapEntryList ::= (MapEntry ("," | "\n")*)+`.

Correct position: inside `Map {…}` the parser requires `,` between entries (`parser.cpp:1532-1544`:
`if (!accept(TokenKind::Comma)) break;` then `expect '}'`); newlines and semicolons are only
ignorable separators around the commas (`separators()` at :1533,1541). A newline-separated entry
list fails to parse. (Trailing comma before `}` is accepted, :1540-1542.)

Suggested fix: `MapEntryList ::= MapEntry ("," MapEntry)* [","]` with a note that layout
newlines/semicolons may surround commas.

**M5 — `vagent-metacircular-missing-features.md` §3.2 (:213-261) and §3.1 (:185-197): the six
"missing" `std:zigzag` primitives are specified with `Result<…>` signatures that diverge from the
landed API — and the primitives themselves have since landed.**

Stale claim: `make_cell/text_of/set_text/set_value/resolve_dim/promote` return typed
`Result<Cell|Str|DimRef, ZigzagError>` (:227-232, :236-261); `resolve_dim` returns
`Result<DimRef,…>` (:250-252); `promote` returns `Result<Str,…>` (:253-261).

Correct position: all six landed (plus `follow`/`set_link`/`int_of`, which the doc does not mention)
— `zzMakeCell`/`zzTextOf`/`zzSetText`/`zzSetValue`/`zzResolveDim`/`zzPromote` at
`vortex_stdlib.cpp:7039-8038` and moduleCall rows `compiler.cpp:343-361`. But the checker-visible
signatures are not the spec's: `make_cell {Str}→Cell` (bare, not `Result`), `text_of {Cell}→Str`
(bare), `set_text`/`set_value {…,…}→()` , `resolve_dim {Str}→Cell` (a `Cell`, not `DimRef`),
`promote {Cell, Opt<Int>}→Result<MicroVersion, ZigzagError>` (a `MicroVersion`, not `Str`)
(`checker.cpp:1182-1203`). The §3.1 audit table's line anchors are also stale (`buildZigzagModule`
is now ~`:6564`, impl refs `L5036-L5103` drifted).

Suggested fix: annotate §3.2 as "landed with API deltas" and tabulate spec-vs-landed signatures; or
update the signatures to the landed contract. Refresh the §3.1 anchors.

**M6 — `vagent-metacircular-missing-features.md` §9.5 worked example (:964-997): the example is not
parseable VAgent — `use` is not the import keyword, the handler uses type annotations where patterns
are required, and `do` is not handler syntax.**

Stale claim: `use std:io { print, eprint }` /
`use std:hypertime { lca, path, depth, is_ancestor_of }` (:966-967);
`on ReconcileUnits { base: MicroVersion, feature: MicroVersion } do { … }` (:970);
`spawn image(f, defaultGrant())!` (:989).

Correct position: program imports are `import <path> [as <alias>] [(sym,…)]` (`parser.cpp:330-346`)
— there is no `use` form (and `std:io` is refused anyway, see M2). Handler destructuring takes
*patterns*, not type annotations — `{ base: MicroVersion }` parses `MicroVersion` as a nullary
constructor pattern and binds nothing; bindings need `?var` (`parser.cpp:600-628`); the body is a
bare `block()` with no `do` keyword (`parser.cpp:669`). `spawn image(…)` has no frontend wiring at
all — only the `ImageSpawner` substrate (`image_spawn.cpp`) and the adapter `"image"` outbox arm
(`adapter.cpp:813-837`, `mayPromote` gated) exist.

Suggested fix: rewrite the example with `import std:hypertime (lca, path, depth, is_ancestor_of)`
and `on ReconcileUnits as r { … r.base … }`-style binding (or `{ base: ?b, feature: ?f }` patterns),
drop `do`, and either mark `spawn image` as the unwired residual or use the §5.1 spelling
consistently (see m4).

**M7 — `vagent-metacircular-missing-features.md` §4 pipeline table (:297): "emitter.vagent --> 57
Vortex opcodes" — `OpcodeKind` has 68, and the missing-features catalog does not flag that
`emitter.vagent` cannot emit the 11 `Scan*` opcodes (kinds 57-67) its own lexer/parser need.**

Stale claim: the stdlib inventory credits emitter.vagent with "57 Vortex opcodes, slot allocation,
Cut insertion" (:297); the P30 row likewise scopes emitter work without noting the opcode gap
(:1013).

Correct position: `OpcodeKind` runs 0-67 = 68 enumerators (`vortex_vm.hpp:28-146`,
`kLastOpcodeKind = ScanSubject`). `stdlib/emitter.vagent:14-76` still says "Opcode Taxonomy (57
Vortex Opcodes)", maps only kinds 0-56, and ends `else 0` — silently mapping any unmapped name
(including all `ScanPush`…`ScanSubject`) to `#ADD`. Since `lexer.vagent` is a VIcon scanner built on
`?`-scan expressions, the self-hosted emitter currently cannot compile scan-containing sources — a
gap this document exists to catalog.

Suggested fix: update the count to 68 and add an explicit residual: emitter.vagent's
`opcode_kind`/`opcode_name` tables need kinds 57-67 plus a refuse-on-unknown arm instead of
`else 0`.

**M8 — `vagent-self-hosting-migration.md` §3 target tree (:119-136) and §2 destination column
(:92-93): the target stdlib layout names two files that do not exist and omits the two that do.**

Stale claim: the tree lists `stdlib/plasticity.vagent` (:135) and the §2 table targets
`stdlib/intentions.vagent` (:93) and `stdlib/plasticity.vagent` (:92).

Correct position: `apps/common/xanadu/vagent/stdlib/` contains 13 `.vagent` files — arbitration,
ast, checker, compiler, coordinator, decls, emitter, expand, fragment, lexer, mind, parser, resolve
— plus `prelude/meta.vagent`. `plasticity.vagent` and `intentions.vagent` do not exist;
`compiler.vagent` and `coordinator.vagent` exist but appear nowhere in the plan.

Suggested fix: sync the §3 tree and §2 destination column with the actual 13-file layout; retarget
the metaprogramming/arbitration rows (mind.vagent/arbitration.vagent already exist as scaffolds —
see the converged plan's scaffold inventory).

**M9 — `vagent-self-hosting-migration.md` Phase 1 Track 1.2 (:191): the top-level item list is wrong
— `var`/`def`/`on` are member-only, and most real top-level forms are missing.**

Stale claim: "Top-level items: `import`, `event`, `agent`, `var`, `def`, `plan`, `on`."

Correct position: per `parser.cpp` `declaration()`/`parseProgram()`, top-level forms are `module`
(header), `import`, `event`, `record`, `predicate`, `question`, `capacity`, `native`
`skill`/`behavior`/`agent`, `goal`, `plan` (:325-347, :836-959). `var` fails at top level ("fields
must belong to an agent, behavior or skill", :868-870), `def`/`effect` likewise (:842-844), and `on`
is member-only (:839). This contradicts the D7 placement matrix directly and would mislead the
parser.vagent port.

Suggested fix: replace the list with the actual top-level/member split (top: module/import/event/
record/predicate/question/capacity/skill/behavior/agent/goal/plan; members: uses/var/install/
behavior-use/believe/on/def/effect/answer).

**M10 — `vagent-self-hosting-migration.md` Phase 2 Track 2.2 (:207-214): the checker port's type
inventory omits `Map<K,V>` and `MicroVersion` (both landed) and most of the scalar set.**

Stale claim: "Primitive types: `Int`, `Float`, `Str`, `Bool`, `Cell`, `Unit`, `Bottom`. Compound
types: `List<T>`, `Opt<T>`, `Record<...>`, `Code<T>`."

Correct position: `validateType` admits 16 scalars — `Int`, `Float`, `Str`, `Bool`, `()`,
`Duration`, `Time`, `Agent`, `Space`, `Intention`, `Timer`, `Event`, `Cell`, `Code`, `MicroVersion`,
`CellValue`, `ZigzagError` (`checker.cpp:807-810`) — plus generics `List<T>`, `Opt<T>`, `Map<K,V>`
(arity-2, `:818-820`), `Result<T,E>` (return-type-only, `:799,817`), `Code` (0-or-1 arity,
`:822-823`), `Tuple`, and user `Record`/`Event` decls — with `mapKeyType` key restriction and
deferred Map-value categories (`:740-803,107`). `Map` landed via P37, `MicroVersion`/`std:hypertime`
via P38.

Suggested fix: port `checker.cpp`'s `validateType`/`compatible`/`mapKeyType` surface verbatim rather
than the abbreviated list; note `()→Unit`/`Bottom` naming vs the checker's actual spellings.

**M11 — `vagent-self-hosting-migration.md` Phase 1 (:175-190): the grammar inventory lists control
structures and keywords that do not exist.**

Stale claim: "Control structures: `if/then/else`, `while`, `until`, `every`, alternation `|`,
sequence `&`" (:187); keyword list includes `to`, `by`, `cells`, `code`, `static` (:175-176).

Correct position: `until` and `every` are not VAgent grammar — the language spec states explicitly
"vagent has no `every`" (`vagent-agent-language.md:224`); neither word is reserved
(`token.cpp:9-77`) nor parsed (`parser.cpp`). `cells`/`code` are string-literal *prefixes*
(`parser.cpp:1422-1434`, `lexer.cpp:449`), and `static`/`splice` are contextual operand forms, not
reserved keywords; `to`/`by` are reserved and parsed as range operators (`parser.cpp:98`).

Suggested fix: drop `until`/`every`; relabel `cells`/`code`/`static`/`splice` as contextual forms;
keep `|`/`&` (real goal composition, precedence 3/4 per `parser.cpp:68-71`).

**M12 — `vagent-module-checking-plan.md` positive example (:118-126): the `scan` alias cannot be
spelled — `scan` is an unconditional operand-position keyword — and qualified `std:goal` calls have
no lowering path anyway.**

Stale claim: "Positive, after the binding policy above is adopted:
`import std:goal as scan (tab, match, upto)` … `scan.tab(scan.match("ID:"))`" (:119-124).

Correct position: `scan` reaches `Parser::primary()`'s unconditional `word("scan")` branch
(`parser.cpp:1550-1561`), which parses `scan <expr> with <body>` — there is no `match(`-style
lookahead escape (contrast `match` at `parser.cpp:1474-1491`), so `scan.tab(…)` fails to parse in
operand/callee position. Even with a non-keyword alias (e.g. `sg.tab(…)`), a qualified `std:goal`
call has no compiler lowering: `moduleCall` has no `std:goal` rows (`compiler.cpp:329-394`) and only
*bare* `tab/move/match/many/upto/any/find/pos/subject` lower via `kBuiltins`/`isBuiltinCall`
(`compiler.cpp:307-318`). The doc's own scope disclaimer ("does not … assert that checked source can
execute", :4-5) covers executability, but the example also fails at parse under any spelling that
uses `scan` as the alias.

Suggested fix: rename the alias to a non-keyword (`sg`, `goal`) in the example, and record in the
catalog's "implementation status" column that qualified `std:goal` calls are checker-resolvable
today but compiler-unlowered (bare names only) — or specify that `std:goal` imports bind unqualified
per the landed `kBuiltins` surface.

### MINOR

**m1 — `vagent-metacircular-missing-features.md` :299: "20-kind declaration matrix" — `DeclKind` has
19 enumerators, and the `decl.*` string tags are non-canonical R1 tags.**

`ast.hpp:210-230` lists 19 `DeclKind` values (Event…Lifecycle); `stdlib/decls.vagent:18`'s own
comment says "All 20 VAgent Declaration Forms" while its matrix rows enumerate 19. The converged
plan's appendix notes the `decl.*`/`stmt.*`/`lit.*` tags used in stdlib sources are not the 91
canonical R1 AST tags. Suggested fix: "19-kind" plus a canonical-tag residual note.

**m2 — `vagent-metacircular-missing-features.md` §9.5 (:959):
`parse(s) -> Result<MicroVersion, HypertimeError>` diverges from the landed `Opt<MicroVersion>`;
`HypertimeError` is not an admitted type.** Checker row: `parse {Str}→Opt<MicroVersion>`
(`checker.cpp:1163-1164`); the scalars set has no `HypertimeError` (`:807-810`). Suggested fix:
align the row to `Opt<MicroVersion>` or record the error-type decision.

**m3 — `vagent-metacircular-missing-features.md` :541-542: duplicated sentence.** "This guarantees
zero choice points leak onto `choiceStack_` across returns and prevents any trail rollback
destruction of arm side effects." appears twice verbatim. Delete one.

**m4 — `vagent-metacircular-missing-features.md` §5.1 (:403) vs §9.4 (:928-932): two inconsistent
`spawn image` spellings, and neither is wired.** §5.1 writes
`spawn image(image_root) as "worker" with grant`; §9.4 writes `spawn image(root, grant)!` /
`spawn image(@2a4, grant)!`. The landed substrate is `ImageSpawner::spawnCell/spawnVersion`
(`image_spawn.cpp:103,191`) plus the adapter `"image"` outbox arm (`adapter.cpp:813-837`, gated on
`parentGrant->mayPromote`); no parser/ checker/compiler path produces an image spawn today.
Suggested fix: pick one surface spelling (the `(root, grant)!` form matches the substrate arity
better), mark the surface residual explicitly, and drop or reconcile the `as "worker" with grant`
suffix.

**m5 — `vagent-metacircular-missing-features.md`: stale line anchors.** §3.1 `buildZigzagModule`
"lines 4634–4760" (now ~6564) and impl refs `L5036-L5103`; §5.2 `meta.cpp:506–712` (validate is at
`:510`); §7.3 `meta.cpp:1270–1360` (selectClause at `:1283`); `executor.cpp:3030–3090` tried-rank
refs (now ~`:3344-3355`); §7.4 `decls.cpp:1268–1301,1979–2000` (multi-arm lowering now
~`:1180-1382`). Suggested fix: refresh anchors or convert to symbol names.

**m6 — `vagent-metacircular-missing-features.md` :9, :16-20, :287: "eleven stdlib modules" / "2,016
lines" inventory is stale — there are now 13 `.vagent` files** (adds `compiler.vagent`,
`coordinator.vagent`; `mind.vagent`, `arbitration.vagent` exist as scaffolds). Suggested fix: update
the inventory or date-stamp the baseline claim.

**m7 — `vagent-metacircular-missing-features.md` :47, :538-539, :1013, :1047: `#ExtractField` is not
an opcode; `#Equal` is doc-convention for `Eq`.** `OpcodeKind` has `Eq` (7), `Branch` (23), `Find`
(53), `FieldSet` (54) — no `Equal`, no `ExtractField`. Record-pattern field projection lowers via
`#FIND`/rank walks (`compiler.cpp:774-796`), and nested record patterns are a documented residual
("await cell-ref field extraction", `:788-791`). Suggested fix: name the real opcodes or describe
mechanisms; keep `#Equal`→`Eq` consistent with sibling docs or normalize.

**m8 — `vagent-self-hosting-migration.md` :36-37, :44, :81: C++ baseline counts are stale.** "29,070
lines … across 54 files (25 `.cpp` … 29 `.hpp`)" — current `apps/common/xanadu/vagent/` is 26 `.cpp`
\+ 30 `.hpp` = 56 files, ~34,560 lines. Suggested fix: refresh or mark as baseline-dated.

**m9 — `vagent-self-hosting-migration.md` Phase 3 (:223-241): the emitter description does not
record that `emitter.vagent`'s opcode table covers only kinds 0-56** — the `Scan*` opcodes (57-67)
it lists emitting (:227) are unmapped today, with `else 0` silently misclassifying unknown names
(`stdlib/emitter.vagent:14-76`). Suggested fix: add the opcode-table gap to Phase 3's scope.

**m10 — `vagent-module-checking-plan.md` :52-58: the scan-signature survey is now fully verifiable
and omits `tab_end`.** `checker.cpp:1114-1123` admits 11 names; the doc enumerates 10
(`tab move match find many upto any bal subject pos`) and omits `tab_end`. The "verify separately"
hedge is resolved: `tab_end {}→Str`, `bal {}→Int`, `subject {}→Str`, `pos {}→Int`, `any {Str}→Int` —
and `bal`/`tab_end` are the checker-admitted/compiler-refused phantoms the converged plan's appendix
flags. Suggested fix: update the table with verified signatures and phantom status.

**m11 — `vagent-module-checking-plan.md`: no pointer to
`design/vagent-stdlib-refactoring-plan.md`.** Its appendix independently verified the same std:goal
admitted-vs-lowered split and the scan-fragment idiom contract the catalog will document. Suggested
fix: cite it alongside the vicon §6 reference at :56.

**m12 — `vagent-module-checking-plan.md`: checker/compiler admission asymmetries the catalog must
record are unmentioned.** `import std:map` is refused (not in the `checker.cpp:3686-3690` allowlist)
yet the compiler's `bareStdlibCall` admits bare `get/set/has/keys/len/create`
(`compiler.cpp:423-460`) which the checker cannot resolve (map access is `m.get`-method-only,
`checker.cpp:1567-1597`); bare zigzag names compile via `bareStdlibCall` (`:433+`) but the checker
requires qualifier form; `m.contains` is checker-admitted but unlowered (phantom sibling of `has`),
while `m.set` is compiler-admitted but checker-invisible. Suggested fix: the catalog's
"implementation status" field should distinguish checker-admitted / compiler-lowered /
bare-vs-qualified per export — the doc's own mechanism already anticipates this (:43-45).

### INFO

**i1 — `vagent-metacircular-missing-features.md` §9.5 (:942-959): the hypertime table otherwise
matches the checker rows** (`checker.cpp:1126-1164`), but note the compiler's `moduleCall` arities
are systematically +1 vs the checker signatures (e.g. `std:hypertime/path` arity 2 vs the checker's
1-parameter row; `branch` 3 vs 2; `latest`/`head` 1 vs 0 — `compiler.cpp:363-389`).
Implementation-side discrepancy for the landing tracker, not a doc error — worth a footnote so the
doc's API table isn't read as compile-verified.

**i2 — `vagent-metacircular-missing-features.md` §4 (:285-388): `ResolveIdentsPass` (`1ddc3a37`) and
`DeclCatalogPass` (`94578b8e`) have since landed as real `.vagent` compiler passes; the §4 pipeline
description predates them.** No action required for a spec doc, but a status pointer to
`vagent-harmonization-and-missing-features-implementation-plan.md` would keep the pass inventory
honest.

**i3 — `vagent-self-hosting-migration.md` :25-27: the VIcon scan builtin list is accurate** —
`s ? e`, `tab`, `move`, `match`, `many`, `any`, `upto`, `find`, `pos`, `subject` is exactly the nine
lowered names; `bal`/`tab_end` are correctly absent (phantom). Recorded so the negative space is on
file.

**i4 — `vagent-self-hosting-migration.md` P18-P25 register (:354-450): no landed-status markers.**
The register is the plan-of-record; before Phase 6 execution, reconcile each P-item against the
implementation tracker (`vagent-harmonization-and-missing-features-implementation-plan.md` and git
history) — e.g. P20's R1 declaration tags and P25's `noCell` sweep have partial landed coverage.

**i5 — `vagent-module-checking-plan.md` evidence table (:24-32): the repro rows concern
`std:agent`/`std:goal` alias handling and template contexts — branches unchanged since the doc was
written, so the rows likely still reproduce.** Re-run `build/vagent check` against the current
binary before implementing; the two new findings are the stale import-gate claim (B1) and the
unparseable `scan` alias example (M12), not the table itself.

## Per-document verdicts

- **`design/vagent-metacircular-missing-features.md` — NEEDS-REVISION.** No ruled-against idioms,
  phantoms, or D-set violations, but seven MAJOR staleness items: §4's pipeline/swarm patterns are
  scaffold-landed (`compiler.vagent`/`coordinator.vagent`) yet presented as unimplemented; the
  std:io source surface and the §9.5 worked example cannot compile as written; the match-arm and
  Map-literal separator grammars contradict the landed parser; the zigzag signatures diverged from
  the landed API; and the "57 opcodes" inventory misses the Scan\* gap in `emitter.vagent`.
- **`design/vagent-self-hosting-migration.md` — NEEDS-REVISION.** The phase structure is sound but
  its inventories are pre-convergence: the target tree names nonexistent `plasticity.vagent`/
  `intentions.vagent` and omits `compiler.vagent`/`coordinator.vagent`; the parser port spec lists
  member-only forms as top-level and phantom `until`/`every` control structures; the checker port
  omits `Map`/`MicroVersion` and most scalars; no pointer to the converged stdlib plan whose
  P0→P4/WS4b sequencing now governs the same stdlib files.
- **`design/vagent-module-checking-plan.md` — NEEDS-REVISION.** One BLOCKING stale-fact: the "two
  import paths / two resolution branches" evidence is now five families with three binding semantics
  (including zigzag's qualifier-only surface that contradicts the proposed uniform unqualified
  binding). One MAJOR: the `scan`-alias positive example is unparseable and its qualified-call
  spelling is unlowable. Otherwise clean on D1-D7 — correct program-level import model, correct
  scan-idiom shape, no phantom/`DeclKind` errors.
