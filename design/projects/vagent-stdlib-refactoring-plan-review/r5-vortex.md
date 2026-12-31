# Round 5 critique: Vortex & Spool-Mesh Expert — owner revision (scan-fragment idiom)

Paths relative to repo root (`.worktrees/metacircular-compiler`). Delta review of commit 03b47a8c's
scan-fragment idiom (§3/§4/§6a/§8-P0/§9/§10). Tally: 1 BLOCKING, 0 MAJOR, 3 MINOR.

Scope: verified every new load-bearing scan-state claim against `vortex_vm.cpp:1227–1614`,
`compiler.cpp:3025–3053,307–318,3430–3500,4010–4286`, `parser.cpp:551–581,1449–1470,1550–1561`,
`checker.cpp:72,198–210,733–774,863–885,1114–1124,2300–2473,2572–2586,2885–2904,3374–3467,3623–3666`,
`cell_views.hpp:253–271`, `vortex_stdlib.cpp:5560–5688,5841–5899`,
`vagent_executor_test.cpp:3366–3415`, and all touched `stdlib/*.vagent`.

## BLOCKING

### 1. `def is_x() { any(SET) }` is checker-refused — omitted `: T` defaults to `()`

The revision's canonical def shape, written four times, fails the plan's own `diagnostics()`-clean
gate. Method result is optional at parse (`parser.cpp:562–565` — only `answer` requires it) but the
checker binds `context.result = decl.result.value_or(unit)` where `unit = named("()")`
(`checker.cpp:72,3627`) and unconditionally `expectType(infer(body), *context.result)`
(`checker.cpp:3664–3665`). A Block yields its last child's type (`checker.cpp:2572–2585`);
`any(SET)` is `Call` → std:goal builtin `{Str}→Int` (`checker.cpp:1118–1120`) → body type `Int`;
`compatible(Int,())`→`subtype`→false (`checker.cpp:733–767`) → `TypeMismatch: expected (), got Int`.
All 100+ stdlib defs annotate `: T`; zero bare `def f() {` exist. r2-goal.md:164–171,188–190 already
recorded this exact constraint and both valid spellings — the owner revision reintroduced the
refused form.

**Fix:** write the idiom as `def is_x(): Int { any(SET) }` (annotated witness — matches §6a:376's
own `def is_digit(c:Str): Int` example) or `def is_x() { any(SET); () }` (`()` = `ExprKind::Unit`,
`parser.cpp:1453`; failure still propagates before `()`, `compiler.cpp:3193–3201`). Update all four
sites.

## Claim verification (all other claims TRUE)

1. **No subject operand; all read ambient `d.scan` — CONFIRMED.** ScanTab:1272–1309,
   ScanMove:1310–1348, ScanMatch:1349–1389, ScanMany:1390–1434, ScanUpto:1435–1475,
   ScanAny:1476–1515, ScanFind:1516–1556, ScanPos:1557–1594, ScanSubject:1595–1614 — each
   `rankTail(arena, core_.home(), dims().scan)` + `grab`-linked subject; inputs are
   charset/needle/pos/delta/failOp only. (ScanPush:1227 takes the subject — it is the binder,
   correctly excluded.)
1. **ScanPush/ScanPop only via `?`/`scan…with` — CONFIRMED.** Sole emission `compiler.cpp:3028–3042`
   (`op=="?"` case 3025–3053); `scan…with` desugars to `Binary "?"` (`parser.cpp:1550–1561`). No
   other emitters.
1. **Fails closed bare — CONFIRMED.** `rankTail` = `lastOf(rank).value_or(start)` → `home` on empty
   rank (`cell_views.hpp:258–262`); `tail != home` guards in all nine cases →
   `setCursorOpcode(failOp)` (e.g. ScanAny 1484–1494, plan's cite exact).
1. **Push-before-RHS + frame survives member call — CONFIRMED.** Order
   `pushOp→readDepth→choice→rightEntry`, subject emitted last into `pushOp`
   (`compiler.cpp:3025–3052`). Rank anchored at `core_.home()` — global. `RunCall` pushes `+d.stack`
   frame + `+d.vars` bindings on the cursor (`vortex_vm.cpp:1119–1163`), never touches `d.scan`;
   callee `any(SET)` reads the caller's tail. Member-call RHS of `?` is checker-legal: `?` rule
   constrains only left→`Str`, returns right's type (`checker.cpp:2441–2444`).
1. **`scan subject with {…}` → `Binary "?"` + Block — CONFIRMED** (`parser.cpp:1557–1560`).
1. **`any(VAR)` plausible — CONFIRMED.** `any`: 1 arg→`Int`; agent `var` = `Field`
   (`parser.cpp:868–871`) in member-def env (`checker.cpp:875–879`); runtime precedent
   `def probe(): Int { speed }` exec-verified (`vagent_executor_test.cpp:3366–3415`).
1. **Compiler side of claim 7 — CONFIRMED.** Block children sequence via continuations; `any` fail →
   `cells_->fail` → `?`'s Choice `popFail` arm → ScanPop+fail — goal failure propagates
   (`compiler.cpp:3193–3201,4230–4286`). Zero-arg member call → `emitMemberCall`/`RunCall` arity-0
   OK (`compiler.cpp:4016–4049`, `vortex_vm.cpp:1086–1108` `$owner`-skip).
1. **No missed builtins; `pos`/`subject` ambient — CONFIRMED.** `kBuiltins` (`compiler.cpp:307–318`)
   = the nine + scalar builtins; `bal`/`tab_end` phantom (checker `1117,1121`, unlowered).
   `pos`/`subject` dual-surface: compiler builtins AND std:goal exports reading same rank
   (`vortex_stdlib.cpp:5638–5687,5876–5899`).

## MINOR

### 1. (§3:167–168) "ScanPush … is the *only* binder" — imprecise

The woven `std:goal` `scan` routine pushes an equivalent frame via `New`/`Link`/`Value`
(`#GOAL_SCAN_PUSH`, `vortex_stdlib.cpp:5592–5613`), not the ScanPush opcode; the
`VortexStdLib::scanPush` C++ helper (5841) has no callers. Only the *opcode* emission claim is
exact. Same ambient contract — arguably strengthens the idiom — but "only binder" should read "only
`ScanPush`/`ScanPop` *opcode* emitter" or note the routine form.

### 2. (§6a:376) Goal-native example retains param'd `is_digit(c:Str)`

Valid VAgent and not a canonical prescription of the dead shape, but sits one bullet above the
no-param ambient ruling for the same def name — align to `def is_x(): Int { any(SET) }` once
BLOCKING-1 is fixed.

### 3. (§2:97–103) `?` operand citation conflates two tables

`checker.cpp:1114–1123` is the std:goal import-gated builtin-signature table, not a restriction on
`?` RHS forms; the actual rule (`checker.cpp:2441–2444`) constrains only the left operand to `Str`.
`c ? is_x()` (member-call RHS) and `c ? {…}` are both legal — worth stating since the whole idiom
leans on it. (Also note: `any`/`many`/ `match`/`upto`/`find` yield position *without* advancing
`&pos` — only `tab`/`move` `writeValue` the cursor — so `is_a() & is_b()` tests one char twice;
correct predicate semantics, worth a clause in Appendix A's `d.scan` contract.)

## Straggler scan

No place prescribes `in_class`/`scan_class`/`is_x(c:Str)` as canonical — all mentions
(plan:177,180,191,376-note,522,544,574) are transition-descriptive or the MINOR-2 example.
