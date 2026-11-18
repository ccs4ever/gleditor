# Round 4 critique: VAgent Expert (vagent-type-system-rationalization.md)

Paths below are relative to the repo root. Tally: 0 BLOCKING, 0 MAJOR, 3 MINOR.

Focused re-verification at HEAD `44a49a69` against `git diff fe443fef..HEAD` of the target doc.
Every R3 fold was checked against code; every new/changed citation in §2.4C/D/G, Phase-1 items
2/3/10/15, and §7.4-Q3/Q8 was re-verified.

## Status of previous BLOCKING/MAJOR findings (Rounds 2+ only)

- R3.MAJOR-1 (MV pattern tests — third wrong-answer site): **RESOLVED** — Phase-1 item 15 (doc lines
  401–415) now names all three sites with verified cites: ungated condition comparisons (`boolGate`
  `compiler.cpp:654-658`, `#HYPER_CMP` path `3263-3273`), match guards using scalar `Lt` on `"@…"`
  strings (`compiler.cpp:3541-3550`), and `emitPatternTest`'s `MicroVersionLiteral` arm
  (`compiler.cpp:2879-2884`) emitting scalar `Eq` against the `"@…"`-sigil cell minted at
  `compiler.cpp:2106` while `#HYPER_*` ops produce bare `MicroversionId::str()`
  (`vortex_stdlib.cpp:7797` `bridgeStoreVersion`, `:8037` promote return, `:8362` `hyperParent` —
  all confirmed `.str()`-bare). The fix landed as proposed: canonicalize `literals_` to bare `str()`
  at mint, `@` source-only, pinned in Q8 (lines 566–567: "bare `MicroversionId::str()` — the `"@…"`
  sigil is source syntax only"), `boolGate` extended for condition positions only with Q7's
  value-position `Bool` preserved, and match guards + pattern tests routed to the
  `#HYPER_CMP`/canonical-form path. Call sites `compiler.cpp:3551` (Match) and `:3356` (refutable
  Let) verified.

All five R3 MINORs folded and verified: ground-terms gloss now records `marshalTermExpr`'s
Record/Term recursion (`marshal.hpp:94-117` confirmed recursive); the `Ok(?ver)` amend correctly
scoped to `vagent-agent-language.md:3510` only with `:3523`'s `read_file` `Ok(?src)` staying
`Result` (spec lines confirmed — `:3510` is `promote`, `:3523` is `read_file`);
`apps/vagent/main.cpp` prefix restored; Phase-1 item 3 now says "bidirectional hypertime drift
(`Opt` results and arity)"; Q8 pins the canonical form. Other critics' folds touching my domain
verified: Q3's single ruling (`Result`/`ZigzagError` spellable per spec §10.4, no
constructors/patterns/new signature uses until P26/P27 — consistent across item 5, item 12, and Q3),
the hypertime VM-evidence (`regN` counts at `vortex_stdlib.cpp:8474-8491` do match the checker
arities — `path`1/`branch`2/`latest`/`head`/`heads`0/ `repoint_head`1 — so both lowering tables
drift in both directions, as §2.4D now states), and the
`zz.make_cell`/`std:meta make_cell`/`isStdMetaReservedName` cite corrections
(`checker.cpp:1229-1230`, `:1306`, `:158-170` — 29 names counted).

## BLOCKING

None.

## MAJOR

None.

Second-order check on the canonical-form fix (all clear): every runtime consumer of an MV cell is
provenance-agnostic — `strArg` feeds `resolveMvArg`/`tryParseMv` (`vortex_stdlib.cpp:3503-3506`,
`8241-8267`), which strip an optional leading `@` and resolve `HEAD`/`head` dynamically, and
`hyperCmp` orders via `MicroversionId::operator<=>` (`:8271-8278`), so bare `str()` literals, `"@…"`
literals, and op outputs are interchangeable at every `#HYPER_*` boundary. `hyperToStr`/
`hyperParse` already return bare `str()` (`:8432-8445`), so canonicalization *aligns* literal cells
with the `to_str` round-trip rather than diverging. The checker's literal typing is cell-content-
independent (`checker.cpp:2195-2197`, `:3359`). `materialize.cpp:325-327` refuses MV literals in
manifests, so no parallel mint site diverges; `expr_emitter.vagent` does not cover MV literals yet,
so the self-host path has nothing to diverge *from*; MV is rejected as a map key
(`vagent_checker_test.cpp:1834` rejects `Map { @HEAD: 1 }`), excluded from `static`'s
literal-expressible scalars, and refused by `marshalTermExpr`'s kind whitelist — no other consumer
expects the sigil.

## MINOR

1. **§7.2 item 15 / §7.4-Q8 — bare-`str()` canonical form is undefined for `@HEAD`/`@head`, the one MV literal
   with no static `str()`.** The lexer special-cases them (`lexer.cpp:383-386`: `tok.text` keeps the
   source slice `"@HEAD"`, `stringValue="HEAD"`), `MicroversionId::parse("HEAD")` throws
   (`microversion.cpp:143-167` — letters then no digits), and they are spec'd first-class literals
   (`vagent-agent-language.md:125,347,755`) pinned by `vagent_parser_test.cpp:1458-1464`,
   `vagent_checker_test.cpp:2085`, and `vagent_compiler_test.cpp:1450`
   (`match @HEAD with @HEAD → 1`). "Canonicalize `literals_` to bare `str()`" cannot produce a
   `str()` for them; the doc does not say what the cell holds. Every runtime path still works under
   the obvious readings — storing the sigil-stripped `"HEAD"`/`"head"` resolves dynamically through
   `resolveMvArg` (`vortex_stdlib.cpp:8256-8266`), and keeping `"@…"` verbatim works too — but a
   compile-time parse+`str()` implementation (the lexer's own pattern at `lexer.cpp:387-390`) would
   reject checked-legal `@HEAD` outright. Related ambiguity in the same sentence: "the
   `#HYPER_CMP`/canonical-form path" does not say which pattern tests take which — canonical-form
   scalar `Eq` keeps the pinned literal-vs-literal test green on the store-less `ScalarHarness`
   (bare `VortexVM`, `#`-ops inert, `vagent_compiler_test.cpp:26-56`), while `#HYPER_CMP` needs the
   host-op handler plus a bound store for `HEAD` resolution and would return `none`→fallthrough
   without one. Under canonical-`Eq`, `@HEAD` patterns still never match dynamic scrutinees — status
   quo, and dynamic-HEAD matching is already open owner decision U-MV
   (`design/projects/vagent-harmonization-review/r2-disposition.md:158`). One clause resolves all of
   it: "`@HEAD`/`@head` are dynamic sentinels with no static `str()` — store the sigil-stripped
   sentinel text (or keep `"@…"`); `resolveMvArg` resolves them against the bound store; MV pattern
   tests keep scalar `Eq` on canonicalized literals (equality needs provenance-consistency only —
   `str()` is injective), guards take `#HYPER_CMP`." Cost: one sentence; refuses leaving the only
   literal form the pinned canonical type cannot name.

1. **Item 15, line ~411 — "even `==` fails across provenance" overstates.** The `==` *operator* on
   MicroVersion operands routes through `#HYPER_CMP`→`resolveMvArg` (`compiler.cpp:3258-3273`) and
   is provenance-agnostic today and after the fix; what fails is the scalar `Eq` *inside*
   `emitPatternTest` (and literal-vs-op cell equality generally). As written a reader can conclude
   `v1 == v2` on MVs is broken, which is false. Reword to "even equality patterns fail across
   provenance" or "the pattern-test `Eq` fails even where `==` semantics hold".

1. **§2.4B, lines 93–94 — "`read_file`/`read_stdin` are designed `Result` consumers" mislabels the
   producers.** Spec `:2120-2121` declares `def read_file(path: Str): Result<Str, IoError>` — they
   *return* `Result`; the consumption side is the caller's `Ok(?src)` pattern at `:3523`, which item
   2 correctly leaves alone. Q3 and item 12 call the P26/P27 payload "real `Result` producers" —
   same referents, opposite labels. One-word fix ("producers", or "designed `Result`-typed
   signatures").

VERDICT: CONVERGED
