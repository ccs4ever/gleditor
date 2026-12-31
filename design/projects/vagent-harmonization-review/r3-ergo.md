# r3 — PL Design & Ergonomics Expert

**VERDICT: CONVERGED — 0 BLOCKING, 0 MAJOR, 5 MINOR.**

## Verified coherent (no findings)

- `not` = prefix goal-negation → `Unit`: `checker.cpp:2293–2298`, `compiler.cpp:961–962`,
  emit `compiler.cpp:2729–2745` (Choice + `cut(depth, fail)`; BTG operand gate `:2739`).
- `bool_not(b)` = Bool→Bool builtin → `#BOOL_NOT`: `checker.cpp:1077`, `compiler.cpp:1507–1514`,
  `:3774–3781`; `std:logic/bool_not` export + image-regen recorded (`plan:1545–1549`).
- `and`/`or` = reserved keywords (`token.cpp:12,51`), precedence 6/7 (`parser.cpp:91–93`),
  typed Bool→Bool (`checker.cpp:2442–2451`); lowering now emits `#BOOL_AND`/`#BOOL_OR`
  (`53aadc62`, post-dates this report's "lowering refuses" note at `compiler.cpp:1079–1081`).
- prefix `!` = `Unary "!"`, operand level 13; checker Opt→T/Str→Str/List→T
  (`checker.cpp:2322–2333`); compiler Opt-only → `#OPT_UNWRAP_HARD`.
- postfix `!`/`?` = `HardUnwrap`/`SoftUnwrap` kinds (`parser.cpp:1293–1314`,
  `ast.hpp:107–108`); checker types (`checker.cpp:2338–2360`); no emit cases — Track 4C
  item 1 owns.
- BTG landed: gated sites `checker.cpp:2854,2874,3066,3278,3539,3564,3586`; strict
  `:2709,:3628`; emit `boolGate` `compiler.cpp:625–630` + sites.

## Spec/guide drift — all confirmed, captured in §6.5

Tier-2 row `agent-language.md:1269`, §8.4 `:1393`, Tier-3 `:1270`, V14 `:281–282`,
V18 `:311`, §8.2 bullet `:1277–1278` (still claims `not`/`and`/`or` mint no choice
points — landed `not`→`Unit` *does* mint a `Choice`), keyword list `:1247–1251`;
guide `:496–498/:510` bare-Bool teaching, `:545–555` broken exercise, `:675–676/:702/
:707–708` tables, `:2460` keyword ref; `bool_not`/`bool_and`/`bool_or` absent everywhere.
Spec §12 example (`agent-language.md:2703`) teaches `if enabled` while the guide teaches
its rejection — direct contradiction the queued sync must resolve.

## MINOR

1. **Stale/misleading compiler comment on the `Unary "!"`/`"?"` arm** —
   `compiler.cpp:964–968` claims "the parser reaches here only for the postfix forms"
   and "'!' as a prefix is goal-directed negation handled elsewhere." Both wrong
   post-P32-split: postfix forms are `SoftUnwrap`/`HardUnwrap` kinds hitting default
   refusals; prefix `!` is the *only* `Unary "!"` source and is generation/unwrap
   (goal-negation is `not`). Same-class stale BTG comment at `compiler.cpp:623–624`.
2. **§6.5 doc-sync deliverable enumeration narrower than actual drift** — omits spec
   §8.1 reserved-word list, V14/V18, §8.2 bullet, guide precedence/keyword/semicolon/
   search sections, and the broken worked examples (`agent-language.md:829,:832`,
   `vagent-user-guide.md:1173,:1176,:1189,:1192` write `where pkg.weight <= 5 and
   drone_available()` — comparison yields the right operand, `and` needs Bool left;
   `vagent-language-harmonization.md:531` same; `:237` `if not (…)` uses `not` as
   Bool-negation — under goal-negation a total Bool call always succeeds so `not`
   always fails).
3. **Prefix-`!` ledger entry omits user guide + Opt-arm semantic question** —
   `vagent-user-guide.md:665,:819` teach generation too; unflagged: landed Opt arm
   emits `#OPT_UNWRAP_HARD` (hard-fault on none) while `std:goal/bang` model yields
   per-element via `#Choice`; owner decision should revisit whether `!opt` stays
   hard-unwrap or becomes generating-soft.
4. **"add bool_not to builtin tables" scoped to one name** — spec §10.1 functions row
   already omits ~14 other landed builtins (`abs`/`min`/`max`/`clamp`/`trim`/…);
   widen the deliverable or record the wider builtin-doc gap.
5. **Guide `if task`/`not task` on `Opt<Intention>` semantically wrong** —
   `vagent-user-guide.md:1095–1098,:1104–1105` claim bare-`Opt` conditions test
   presence/absence, but erased-Opt makes `none` a canonical successful value and
   `If` emit only gates `Bool` (`compiler.cpp:2991–2998`) → `if task` always
   succeeds, `not task` always fails; guide's own `:2155–2157` teaches `if [x] then`
   as *the* presence test. Latent behind pending `HardUnwrap` emit; needs runtime
   confirmation.

## Notes for parent

All §6.5 ledger entries in ergo's area accurate as recorded deferrals. The two r3
code fixes (`isCapacityCall`, `#MAP_SET` marks) do not touch the operator surface.
`docs/` is gitignored except authored files — glob tools miss it; read directly.
