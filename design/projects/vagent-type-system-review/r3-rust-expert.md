# Round 3 critique: Rust Expert (vagent-type-system-rationalization.md)

Paths below are relative to the repo root. Tally: 0 BLOCKING, 0 MAJOR, 5 MINOR.

## Status of previous BLOCKING/MAJOR findings

- R2.1 (comparison carve-out misdiagnosis + verified-live MV bugs): **RESOLVED** — §2.4E rewritten
  with corrected evidence (`compiler.cpp:3274-3279` scalar gate shape, `3263-3273`
  `#HYPER_CMP`→Bool, `checker.cpp:2497-2512` `return right`/`named("Bool")`), spec cites verified
  (`docs/vagent-user-guide.md:492-499`, `vagent-agent-language.md:865`), the stale "VM emits `Bool`
  unconditionally" claim is gone everywhere, and both live bugs landed as Phase-1 items 14–15 with
  the exact cites I supplied (`boolGate` `compiler.cpp:654-658`, match-guard scalar `Lt`
  `compiler.cpp:3541-3550`, emitter sites `inlang_emitter.cpp:181-202`,
  `expr_emitter.vagent:245-256`, `materialize.cpp:215-220, 288-297`, pin
  `vagent_emitter_test.cpp:100-105` — all re-verified this round).

## BLOCKING

None.

## MAJOR

None.

## MINOR

1. **§2.4D method-surface drift — "`mapMethod` table has only `has`" is imprecise
   (`compiler.cpp:481-490`).** The table holds five entries — `get`, `set`, `has`, `keys`, `len`
   (`compiler.cpp:482-489`), mirrored by `materialize.cpp:455-459` (`kMapMethods`). The drift
   conclusion is fully verified — `contains`/`unwrap` appear in no lowering table, the call arm
   requires `callee.kind == ExprKind::Field` (`compiler.cpp:1780-1781`) so SafeNav forms can't reach
   it, and `isBuiltinCall` (`compiler.cpp:319-329`) doesn't cover them — so `m.contains`,
   `opt.unwrap()`, `m?.get`, `opt?.unwrap` do pass check (`checker.cpp:1650, 1671-1676, 1686-1720`)
   and refuse at lowering. But as written the sentence asserts a table-contents fact that is false;
   a reader opening the cited lines finds five methods. Charitable reading ("of the `contains`/`has`
   admits, the compiler knows only `has`") is recoverable and true, which is why this is MINOR not
   MAJOR — the mandated Phase-1 item-3 consistency test diffs the real tables regardless. Suggested
   rewrite: "…but the compiler's `mapMethod` table knows `get`/`set`/`has`/`keys`/`len` — not
   `contains`, not `unwrap` — and its call arm requires a `Field` callee (`compiler.cpp:1780-1781`),
   so …".

1. **§2.4C "stay spellable per spec" vs §7.4-Q3/Phase-1-item-12 "unspellable until P26/P27" —
   reconcile the two `Result` statements.** Item 5 says "`ZigzagError`/`Result` stay spellable per
   spec — their coherence arrives via the `promote` resolution (Q8) and the P26/P27 `Result`
   consumers"; Q3 rules "restrict to host-internal signatures … it becomes unspellable until P26/P27
   land real `Result` consumers" and Phase-1 item 12 repeats the restriction. Read together they are
   consistent only if "spellable" in item 5 means *spelled in the spec/design record* (§10.4
   `vagent-agent-language.md:2158`, P27 `vagent-metacircular-missing-features.md:239-284`) while
   *admission in user source* restricts to host-internal signatures — but "stay spellable" most
   naturally reads as "users may still write `Result<…>`", which Q3 now forbids. One clause fixes
   it: "stay spelled in spec §10.4 and the P27 design record; checker admission is
   host-internal-only per §7.4-Q3 until P26/P27 consumers land".

1. **Phase-3 D4a and Phase-1 item 14 still illustrate/require syntax that already exists.** Fielded
   record literals `Point{x:1,y:2}` parse as `ExprKind::Record` in expression position
   (`parser.cpp:1350-1354`; checker arm `checker.cpp:2912+`; lowering `compiler.cpp:3333-3340`), and
   the `none` literal already parses (`parser.cpp:1570`, `ExprKind::None` → `optNoneCell()`
   `compiler.cpp:3624-3627`). The genuine gap is *positional* ctor-call syntax `Pt(1,2)`/`Some(v)`,
   which parses as `Call` → `UnknownName` — exactly what item 14's problem statement says. But item
   14's "Minimum fix: `Some(v)` and `none` expressions" lists `none` as missing work, and D4a's
   example "record/event ctor expressions `Point{x:1,y:2}`" shows the already-working fielded form.
   This is the residual of my R2 MINOR-2: reword to "`Some(v)` ctor-call (`none` already parses);
   positional record/event ctor-calls `Point(1,2)` are D4a".

1. **§7.4-Q2 "five-name union" vs §2.4C's four-member `CellValue`.** §2.4C correctly says
   `CellValue` is the closed variant `{Str,Int,Float,Bool}` (`vortex_core.hpp:30` —
   `std::variant<std::string,double,std::int64_t,bool>`); Q2 calls the codomain "a five-name union".
   Phase-2's bullet clarifies the intended set is "the closed `CellValue` member set plus `Cell`
   refs" — i.e. five *including* `Cell`, not five `CellValue` members. Align Q2's parenthetical
   ("four `CellValue` members plus `Cell` refs") so the count doesn't read as a fifth variant
   alternative that doesn't exist.

1. **Phase-1 item 16 (Q9) can start from evidence, not a blank check.** The `Opt<T>` runtime
   representation is payload-identity: `none` is literally the `int64(noneCell())` ref
   (`compiler.cpp:4443-4451`) and `#OPT_IS_SOME`/`#OPT_UNWRAP`/`#OPT_COALESCE` discriminate purely
   on `payload == noneCell-ref`, returning `args[0]` as-is otherwise
   (`vortex_stdlib.cpp:3361-3381`). A bare `T` payload therefore already *is* a valid `Opt<T>`
   (some) — which points the verification toward "relax `requireSame`" (`compiler.cpp:1226-1231`)
   rather than "remove the `compatible()` lift" (`checker.cpp:758-762`; guide claim
   `docs/vagent-user-guide.md:328-331`). The caveat the item should record: any payload equal to the
   noneCell ref collapses to `none`, so `Opt<Opt<T>>` and an `Opt<Cell>` holding the none cell are
   ambiguous under this rep — worth a spec note whichever way item 16 lands.

## Open-question rulings

All nine §7.4 questions are already ruled (r2-disposition §4); from the Rust lane I confirm the
landed rulings and flag only where my domain adds information:

1. **Spellable `Any`** — agree: keep `<any>` internal/unspellable. Rust's `Any` is spellable but
   reached only through `Box<dyn Any>` + explicit `downcast`, never an implicit-coercion target;
   VAgent's bidirectional `<any>` wildcard is a different, weaker thing, and spelling it would
   recreate the sentinels-banished discipline as an escape hatch. No consumer exists.
1. **`cast_cell<T>`** — agree with defer-to-Phase-2 and the `Opt<T>`/never-`#Fail`/closed- codomain
   shape: it is exactly `Any::downcast`'s fallible-explicit discipline. Phase-2 should also state
   the noneCell-collision boundary (MINOR-5) since `Cell` payloads can carry the none ref.
1. **`Result`** — agree: host-internal only until P26/P27 producers exist; `Ok`/`Err` patterns only
   then. Rust's lesson is that `Result` earns its keep through `?`/`match`/ `unwrap` — a `Result`
   you cannot inspect is worse than `Opt` because it advertises error information it cannot produce
   (`zzPromote` discards the promote error, `vortex_stdlib.cpp:3166-3168`).
1. **`lowerable()`** — agree: checker-side predicate single-sourced *with* `scalarType`, mark/warn
   not refuse; the head-only caveat is correctly recorded.
1. **Type-as-data** — agree: canonical cell schema. Rust's `ty::Ty` is a structured IR every query
   shares; `typeName()`/`parseTypeString` strings (`r1_ast.cpp:24-57`) provably lose `<…>` sentinels
   (`"<any>"` → `Type{"",{any}}`) and can't parse `(T1,T2)` — verified this round.
1. **`Opt`-peeling** — agree: two documented rules. `for`'s strictness matches Rust's refusal of
   implicit unwrap; the explicit `?`/`??` escapes already exist.
1. **Comparison typing** — agree: keep-and-document with corrected evidence; the MV-gating and
   emitter-Bool defects are compiler bugs (Phase-1 items 14–15), not typing questions.
1. **`promote` signature** — agree: `(Cell, Opt<Int>) → Opt<MicroVersion>` is payload-exact (host
   returns the version string the MV rep already is, `vortex_stdlib.cpp:3159-3168`, bound
   `{root, maxOps}` `:6727-6738`) and gives both failure disciplines via `?`/`??` — the `Option`
   discipline done right. All spec/guide/example amendments are correctly enumerated in Phase-1 item
   2\.
1. **`let`-promotion** — agree with verify-first; MINOR-5 supplies the likely answer and its edge
   case.

VERDICT: CONVERGED
