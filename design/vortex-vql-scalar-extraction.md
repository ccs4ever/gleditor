# VQL scalar extraction: inline templates for `VqlAdd` and `VqlCompare`

Version: **revision 4**, 2026-12-14. Revision 4 records that OAF-19 landed and corrects §3, §4, and
§8 against the code. Revision 2, 2026-12-13, made inline templates their own card; revision 3
corrected the evidence of §3 and recorded that the owner scheduled the card. Revision 1, 2026-12-12,
was split out of [`vortex-module-abi.md`](vortex-module-abi.md) (the core document) in that
document's revision 8, after round-7 critique. Its history before the split is in the core
document's change history and in
[`projects/vortex-module-abi-review/`](projects/vortex-module-abi-review/).

Status: the inline-template machinery (§3, §4, OAF-19) **has landed** (`430920bb`) and the text of
those two sections describes the code. The `std:vql` extraction (§5, OAF-12b and OAF-18) is a
conditional proposal. It changes no source, format, fixture, build, or test, and everything in it is
unfunded under the default outcome of U-Q1: **as designed, the `std:vql/add` template fails its
gate, so opcodes 58 (`VqlCompare`) and 65 (`VqlAdd`) stay VQL-owned until a cheaper design exists.**
The core ABI does not depend on anything below. Since revision 2 the inline-template machinery is a
card of its own, OAF-19, for niche cases (owner, 2026-12-13); the owner scheduled it with the
extension cards on 2026-12-14, and its card definition is in
[`vortex-module-abi-extensions.md`](vortex-module-abi-extensions.md) §11. The `VqlAdd` extraction,
OAF-12b, would build on it and stays conditional and unfunded.

A section number written `§n` names this document. A section of the core document is written
`core §n`. Register entries (`PR-n`), cards (`OAF-n`), and open questions (`U-Q<k>`) keep the core
document's numbers. Paths are abbreviated as in the core document: `X/` for `apps/common/xanadu/`,
`V/` for `X/vortex/`, and `Z/` for `X/zigzag/`.

## 1. Why this is a separate document

The core document specifies the module system and the VM–frontend ABI that every current frontend
needs. The only consumer of inline templates is the `std:vql/add` extraction, and it fails its own
gate (§5.3, §5.6). Keeping about 300 lines of template legality, row design, and pricing in the core
document made the core harder to review and funded nothing. They live here, so the owner approves
the core without approving them, and a later cheaper design replaces this document and not a core
section.

The measured result is the evidence behind core decision 12 and U-Q1, and the core document repeats
only its headline: on the dearest accepted path `a + b` costs 11.5 times today's steps (7.5 on the
cheapest), one `+` grows from 4 cells to 52, and a sealed mesh artifact holds 9 additions where it
holds 128 today.

## 2. What the core must provide (the required core tier)

The extraction lands on the core tier of the core document and adds nothing to it until the owner
funds OAF-19 or OAF-12b. These are the core facts it relies on, and the only hooks the core reserves
for it:

1. **Append-only ordinals.** `CallConvention` and `ParamClass` ordinals are append-only within an
   ABI major (core §6.2). Before OAF-19, `CallConvention` had four enumerators (`FrameRoutine`,
   `WingRoutine`, `Fragment`, `Host`) and `ParamClass` three (`Cell`, `Stream`, `Groups`). OAF-19
   appended `CallConvention::InlineTemplate` (ordinal 4, `kCallConventionCount` 5) and
   `ParamClass::Slot` (ordinal 3, `kParamClassCount` 4), and no existing ordinal moved. The ABI
   minor stays 0: the extension id is the gate, and a module that names either enumerator lists it
   as required (§3).
1. **One extension id.** `ext.inline-templates` (`kInlineTemplatesExtension`,
   `V/module_template.hpp`). A module that requires it on a runtime that has not enabled it
   (`Runtime::enableExtension`) is `Unsupported` with an `ExtensionDetail`, before any enumerator is
   decoded (extensions §3.2). No composition root enables it today, because nothing in the tree uses
   a template.
1. **The producer header.** `expandTemplate` and its two structs (§4) are in `module_builder.hpp`;
   the definition is in `V/module_template.cpp`. No core card depends on them.
1. **The loader and the importer.** `std:vql` is an ordinary module. It is published through the
   core `ModuleBuilder`, and OAF-12b's first step imports it into the compiler's core with the core
   importer `importCells` (core §6.9).
1. **The register entries it assumes.** PR-1 renames the `Vql*` opcode rows. PR-2 removes the policy
   fields (`impure`, `vagentValidates`, the VAgent canonical forms) from `OpcodeInfo`, so the
   legality predicate of §3 reads only fields that stay. PR-6 splits the sealed-artifact cap from
   the parser token bound, which §5.3 prices against.

## 3. Inline templates

This section is the design that OAF-19 implemented. The only consumer it has been measured against
is the `std:vql/add` template of §5 (OAF-12b), which fails its gate as written, so under the default
outcome of U-Q1 nothing in the core tier needs it. The owner ruled on 2026-12-13 that the machinery
is its own card, for niche cases; the owner scheduled it on 2026-12-14, and it landed with no
consumer in the tree. Nothing in the core depends on it: `InlineTemplate`, `Slot`, `expandTemplate`,
and the predicate below are one unit.

An `InlineTemplate` is a private graph, formal slot bindings, result slot bindings, and
control-target placeholders. The compiler clones it at each call site through `expandTemplate` (§4),
remaps control targets, binds actuals to fresh private slots, and emits it inline. Each call site
has private slots, so inlining is safe without frame isolation, and a sealed mesh artifact contains
the instantiated primitive graph, not a live frame.

**How the graph is stored.** The export's definition is a `Nop` **head** that does nothing and
carries the slots, as a wing-bound routine's entry carries its parameters (core §9.1 form B): its
input wing lists the formal slots in the order of the descriptor's parameters, and its output wing
lists the result slots in the order of the descriptor's results. The head's `+d.spin` chain is the
body, in layout order, and its last instruction is the `Nop` join. The head is never cloned. A
control target is the instruction cell itself, as for any `Jump` or `Branch`, and `readTemplate`
(`V/module_template.cpp`) is the one reader that `verify` and the expander share, so a template that
expands is one that verifies.

**Legality is a predicate over the opcode table, not a denylist.** It reads only fields that stay in
`OpcodeInfo`. PR-2 (OAF-2, landed) removed `impure`, `vagentValidates`, and the VAgent canonical
forms from the row; VAgent's own test is `vagentImpure` in `X/vagent/opcode_policy.hpp`, read at
`X/vagent/meta.cpp:158`. The predicate is: an opcode may appear in a template only if its row has

- `meshRunnable` (its effects stay in the private arena and it is a function of the artifact alone,
  `V/opcode_table.hpp:240-242`),
- `family == Plain`,
- none of `stream`, `readsHostState`, or `sourceMutatingFrom`,
- and, from revision 3, an empty `extension` and an empty `requiresService` (the fields PR-25 adds,
  `vortex-module-abi-extensions.md` §3; today every row that will set one is also not
  `meshRunnable`, so the two conjuncts say what the predicate means and do not yet change a result),

and, if it has a `controlTarget`, it is a `Jump` or `Branch` whose target resolves inside the
template. `sourceMutatingFrom` is the structural-write test. The seven rows that carried `impure`
(`Link`, `Break`, `New`, `Value`, `Splice`, `FieldSet`, `ApplyShape`) each also carry
`sourceMutatingFrom`, as do `Clone` and `MaskLinks`: nine rows in all (ordinals 16 to 21, 76, 83,
and 102), so removing `impure` lost no exclusion. `IsAbsent` fails the predicate on its own flags:
it reads the VM's reference table, sets `readsHostState`, is not `meshRunnable`, and carries
`meshRefusal = kMeshCellReference` (`V/opcode_table.hpp:1448-1457`; `V/vortex_vm.cpp:4375-4383`).
The flag is correct, since a sealed form has no reference table, so no template may use it. PR-16
lists this predicate and the exclusion list as the one change it makes to `V/opcode_table.hpp`
besides the new rows.

**As built.** `templateRefusal(const OpcodeInfo &)` in `V/opcode_table.hpp` answers the first
conjunct a row fails, as a `TemplateRefusal` with a stable name, or nothing for a legal row;
`templateLegal` is its negation, and `kTemplateExcluded` is the list. The order asked is: the list
(`excluded`), `meshRunnable` (`not-mesh-runnable`), `family == Plain` (`not-plain`), `stream`,
`readsHostState` (`reads-host-state`), `sourceMutatingFrom` (`source-mutating`), `extension`,
`requiresService` (`requires-service`), and a control target on a row that is neither `Jump` nor
`Branch` (`control-target`). The golden file `tests/samples/vortex/template_legal.txt` has one line
per row, `<ordinal> <enumerator> legal|<reason>`, and `ModuleTemplatePredicateTest` compares the
whole text, so a row appended without a line fails and its author reads why the predicate answers as
it does. Today 42 rows are legal, 44 are `not-mesh-runnable`, and the rest are refused for the other
reasons. Two of the nine `sourceMutatingFrom` rows (`MaskLinks`, 76; `ApplyShape`, 102) are refused
earlier, as `not-mesh-runnable`, so the golden shows seven `source-mutating` rows. `ScalarToText`,
`VqlAdd`, and `BoxScalar` (64 to 66) are `ScalarLeaf` rows and so `not-plain`, and `VqlCompare` (58)
is legal.

An explicit exclusion list is kept next to the table, so a new row must opt in:
`{Call, Return, Halt, Fail, Cut, Choice, ScopedChoice, ChoiceDepth, JumpIndirect}`. Those opcodes
share the caller's cursor, return chain, and choice stack: `Return` would pop the caller's frame
(`V/vortex_vm.cpp:4178-4193`), `Halt` end its cursor, `Fail` backtrack into its choice points
(`:4477-4490`), and `Cut` discard the choice points above its barrier (`:4509-4513`). Since OAF-3
`Cut` takes exactly one input, the barrier (`V/opcode_table.hpp:851-860`), so a template cannot cut
by accident with a default of 0; it stays excluded because any barrier it could name is the
caller's. `Return`, `Halt`, `Fail`, and `Cut` carry no control-target operand, and `Call` and
`Choice` carry one but are neither `Jump` nor `Branch`, so the target rule alone would not exclude
them.

Additionally the template has no free references other than its parameters, core constants, and
declared dependencies, has bounded static control flow, and declares its result slots, each of which
every non-refusing path writes exactly once. Its last instruction is a `Nop` join, so that every
exit `Jump` names a cell of the template and `expandTemplate` can remap it; a label with no
instruction on it has no cell to name. It raises a refusal only with `Assert` and a text diagnostic
(`V/vortex_vm.cpp:4247-4266`). A template that fails validation is a build failure, and `verify`
runs the predicate over every template a module ships.

**What `verify` checks, as built** (`verifyInlineTemplates`, called once from `verifyCode`, so
`finish` and `verifyAndLink` both run it): the module lists `ext.inline-templates` as **required**
when any export names `InlineTemplate` or `Slot` (`Malformed{MalformedDescriptor}` naming the id; a
runtime without the extension is refused earlier, `Unsupported`, by the same name); the descriptor
has the shape of the next paragraph; the head is a `Nop` whose wings match the descriptor's counts;
every body instruction passes the predicate, has an operand count its row accepts, and carries no
pre- or postcondition and no parameter pipeline; the last is a `Nop`; every control target is a
**later** instruction of the body (forward only, which is what makes the flow static and every path
finite); and every operand is a formal, a slot the body writes, or a constant, never a formal
written, and never a constant where the row names a handle, head, or dimension operand or a computed
operand. A constant is a scalar or non-empty text the body does not write. Result slots are counted
over the forward flow: each is written exactly once on every path that completes, where an `Assert`
of a constant `false` ends its path (it always refuses). A refusal names the template, and for an
illegal instruction its position, mnemonic, and the failing conjunct's name.

**What OAF-19 appended to the core enums.** `CallConvention::InlineTemplate` (ordinal 4: compiled
into the call site by the compiler) and `ParamClass::Slot` (ordinal 3: the compiler's raw operand
slot). A `Routine` may then name `InlineTemplate`; no other kind may. Only a descriptor in storage
form D (core §9.1) can carry it, because forms A to C imply their own convention. The shape, asked
by one function (`templateDescriptorFault`) of the builder's `addExport` and of `verify`: every
parameter is a `Required` `Slot` with no default, every result an `ExactlyOne` `Slot`, no captures,
no yield, named actuals refused; and no routine of another convention names `Slot`. `InlineTemplate`
has no runtime entry: `bind` on one refuses with `Unsupported`, naming the convention, and the
compiler reaches it through `expandTemplate` (§4). A frontend uses it only for descriptors that pass
the predicate above.

## 4. The compiler entry `expandTemplate`

The compiler-side entry for an inline template is in `module_builder.hpp` and defined in
`V/module_template.cpp`. Nothing else in the tree uses it. It was in core §7.1 through revision 7
and is not part of the core surface; no core card depends on it:

```cpp
// module_builder.hpp
struct TemplateActuals {
  std::span<const CellRef> operands; // one per Slot parameter, in order
  std::span<const CellRef> results;  // one per Slot result, in order
};
struct TemplateExpansion { CellRef first; CellRef last; };  // the last is the template's Nop join

// Reads the template from `owner`, checks it as verify does, clones it into the compiler's own core
// `into` (never linking the compiler's graph to the template's cells), remaps control targets, binds
// the actual slots, and returns the first and last instruction cell for the compiler to splice. It
// runs no code and takes no instance: a template has no runtime entry, and a SymbolHandle already
// names one generation. Faults: InvalidHandle or Stale (the handle), Unsupported (not an
// InlineTemplate), Refused{ArityMismatch}, Refused{WrongValueClass} (an actual that is not a cell of
// `into`), Malformed{MalformedDescriptor} (a template that does not verify). Nothing is written to
// `into` on a refusal.
Result<TemplateExpansion> expandTemplate(const Context &owner, SymbolHandle tmpl,
                                         VortexCore &into, const TemplateActuals &) noexcept;
```

The clone mints, in `into`, one cell for each body instruction (labelled as its source, holding the
opcode ordinal as an `Int64`, which the compiler's VM reads without registering it), one fresh empty
cell for each private slot, and one copy of each constant, so two expansions of a template share no
cell. The head is not cloned, the formal and result slots become the actuals, and the clone's spin
chain and control targets are wired to the clones. The owner `Context` is read through `workerOf`
and the one accessor `symbolSource` (`V/module_runtime.hpp`); nothing in it is written.

`into` is always the compiler's own core: a `Context` exposes no core, so there is no same-arena
case. A consumer's first step (OAF-12b's, for `std:vql`) imports the template's module into the
compiler's core once, with the importer `importCells` of core §6.9 (it reads a base or an arena and
writes the compiler's core), and clones from that copy at each call site. It is not
`Context::instantiate`, which creates a module instance and runs initializers.

## 5. Worked example: extracting `VqlAdd` and `VqlCompare`

This is the first concrete use of the template machinery of §3 (OAF-19), and it is conditional: the
four rows and the emission switch are card OAF-12b, which lands only if U-Q1 accepts a template that
meets the gate. It uses the opcode names OAF-1 gave rows 64 and 66, `ScalarToText` and `BoxScalar`
(`V/opcode_table.hpp:1107,1125`). **As designed, the template fails the gate of §5.6**, and the
default outcome of U-Q1 keeps opcodes 58 and 65.

### 5.1 Module boundary

One module, `std:vql`, is VQL-owned and compiler-resolved. It exports `add` and the six comparison
routines (`compare.eq`, `compare.ne`, `compare.lt`, `compare.le`, `compare.gt`, `compare.ge`), has
no dependencies, initializer, or services, and its templates use only core opcodes. The compiler
resolves them through `expandTemplate` (§4); VQL users see no new syntax.

### 5.2 Primitive rows

The existing generic `Add`, `Eq`, and `Lt` do not have `VqlAdd`'s operand, accepted-form,
memoization, or coercion contract, and extracting through newly minted intermediate cells would
change identity and cost. The template therefore needs a few raw-scalar primitives. Ordinals are the
next free values after 110 (`IsNumber`, `V/opcode_kind.hpp:390`) in landing order; none is reserved
here, and no ordinal is renumbered or reused. Every row is `Family::Plain` and `meshRunnable` and
sets no `readsHostState`, so a template that uses them passes the §3 predicate and `+` stays
sealable. `ScalarRead` reads a slot's scalar as `ScalarToText` and `VqlAdd` do (`readSingleScalar`,
`V/vortex_string.cpp:100-125`); `ScalarKind` inspects the alternative of a value it is handed, as
`IsNumber` does (`V/vortex_vm.cpp:4511-4516`), and consults no reference table, which is what makes
`IsAbsent` unsealable. A `Reference` value cannot occur in a sealed program. The column "Consumers
besides `std:vql`" is stated honestly: a row with none is justified, if at all, as a typed-bit
mechanism the generic opcodes lack, and the owner decides in U-Q1.

| Row                   | Form        | Contract                                                                                                                                                                                                                                                                    | Consumers besides `std:vql`                                                                                                   | Lands in            |
| --------------------- | ----------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------- | ------------------- |
| `ScalarKind`          | 1 in, 1 out | Reads the value's kind and returns an Int64 `ValueClass` ordinal (`Absent`=0, `Int64`=1, `Double`=2, `Bool`=3, `Text`=4, `Reference`=5). A `false` Bool is never `Absent`.                                                                                                  | Any frontend that must tell text from a number without faulting; `IsNumber` was added for that (`V/opcode_kind.hpp:384-390`). | OAF-12b             |
| `ScalarRead`          | 1 in, 1 out | Resolves clone, foreign, and typed bits as `readQueryScalar` does and charges the same work. Zero results publish `Absent` (`absentAnswer()`, `V/vortex_core.hpp:67`). More than one result, a stream or iterator, a runtime object, and an unreadable handle are refusals. | `ScalarToText`, `VqlAdd`, and `BoxScalar` all begin with this read (`V/vortex_string.cpp:100-125`).                           | OAF-12b             |
| `Int64ToDoubleExact`  | 1 in, 1 out | Converts only when the integer is exactly representable; otherwise a refusal.                                                                                                                                                                                               | None in tree today.                                                                                                           | OAF-12b             |
| `ScalarAddChecked`    | 2 in, 1 out | Text and Text concatenate; Int64 and Int64 add with overflow checked; Double and Double add with IEEE rules. Any other pair is a refusal.                                                                                                                                   | None in tree today.                                                                                                           | OAF-12b             |
| `ScalarOrder`         | 2 in, 1 out | Same-kind raw values only. Returns -1, 0, 1, or 2 (unordered): exact Int64, IEEE Double, `false < true`, bytewise text.                                                                                                                                                     | `equalByValue` shares the ordering code (`V/vortex_comparison.cpp:190-206`).                                                  | OAF-18              |
| `CompareExactNumbers` | 2 in, 1 out | Int64 and Double in either order, exact including infinities and the 2^63 boundary. Returns -1, 0, 1, or 2 for NaN. Never converts the integer to Double.                                                                                                                   | Same.                                                                                                                         | OAF-18              |
| `InferScalarText`     | 1 in, 1 out | A text up to `maxInferredScalarTextBytes` that is a complete Int64, Double, or Bool literal returns that typed value; other text and all non-text pass through. Charges bounded byte work.                                                                                  | `inferTextValue` has C++ users in the store and VQL contracts; no opcode user.                                                | OAF-18, conditional |

The canonical text of a scalar needs no new row: it is `ScalarToText`
(`V/vortex_string.cpp:100-125`, `canonicalScalarText`). Each row is exact-form,
`rawOperandSnapshot`, and not memoizable. Their acceptance metadata, emitters, and VM checks land in
the same change as the row. They fail as `VqlAdd` fails today (an untyped failure with a message,
`V/vortex_string.cpp:163-197`); typed `Refused{ScalarOverflow}` and `Refused{InexactConversion}`
need typed sites and are not claimed before they land. A row's failure text is VQL's; the template's
own `Assert` carries the VQL diagnostic.

### 5.3 `std:vql/add`

The descriptor, written in the core §9.1 types:

```text
symbol:        add                     kind: Routine       convention: InlineTemplate
parameters:    lhs: {cls: Slot, presence: Required}, rhs: {cls: Slot, presence: Required}
results:       {cls: Slot, arity: ExactlyOne}
captures:      none                    namedActuals: Refuse
services:      none
```

A `Slot` is the compiler's raw operand slot, bound at the call site to a private slot, as `VqlAdd`
reads its operands today. The final template, one opcode per line and in layout order.
`Branch(c, L)` jumps to `L` when `c` is true and falls through when it is false. The three ordinal
constants, the `false` constant, and the diagnostic text are core constants of the template:

```text
 1  l    = ScalarRead(lhs)
 2  r    = ScalarRead(rhs)
 3  kl   = ScalarKind(l)
 4  kr   = ScalarKind(r)
 5  same = Eq(kl, kr)
 6  isT  = Eq(kl, TEXT)
 7  isI  = Eq(kl, INT64)
 8  isD  = Eq(kl, DOUBLE)
 9  tI   = Or(isT, isI)
10  tID  = Or(tI, isD)
11  ok   = And(same, tID)
12  Branch(ok, SAME)
13  rD   = Eq(kr, DOUBLE)
14  iD   = And(isI, rD)
15  Branch(iD, INT_DBL)
16  rI   = Eq(kr, INT64)
17  dI   = And(isD, rI)
18  Branch(dI, DBL_INT)
19  Assert(false, "VqlAdd requires strings or numeric scalar values")
    INT_DBL:
20  cd   = Int64ToDoubleExact(l)
21  out  = ScalarAddChecked(cd, r)
22  Jump(END)
    DBL_INT:
23  cd2  = Int64ToDoubleExact(r)
24  out  = ScalarAddChecked(l, cd2)
25  Jump(END)
    SAME:
26  out  = ScalarAddChecked(l, r)
    END:
27  Nop
```

The `Nop` is the join: the two `Jump`s need a cell to name, and a label after the last instruction
has none (§3). It costs one step on every path that reaches it. `out` is the one declared result
slot, and each non-refusing path writes it exactly once. The emitter follows the instantiation with
one `BoxScalar`, so each evaluation yields a fresh result cell and atomic publication, as today. The
template mints no operand cells. There is no absence test of its own: `ScalarKind` of an `Absent`
value is 0, which is in none of the three accepted kinds, so `Absent`, `Bool`, a reference, and a
mixed text and number all fall to the final `Assert`. The membership test is `kl` against three
kinds, which takes three `Eq` and two `Or` (lines 6 to 10). Integer overflow and an inexact
conversion fail inside the primitives.

**Type check against §9.** The descriptor is a core §9.1 `Routine` over `InlineTemplate`. Every
opcode in the template passes the §3 predicate: `Eq`, `And`, `Or`, `Branch`, `Jump`, `Assert`, and
`Nop` are `meshRunnable` and `Plain` and set none of `stream`, `readsHostState`, or
`sourceMutatingFrom`; the four new rows are declared so in §5.2; none is in the exclusion list; and
the only control-target opcodes are `Branch` and `Jump` aimed at cells of the template. `IsAbsent`
is not used, because it fails the predicate.

**Step price.** One VM cycle per step, plus fuel per op (`run`, `V/vortex_vm.hpp:618`; `cycleRoom_`
at `V/vortex_vm.cpp:5748`). Today `a + b` is `VqlAdd` then `BoxScalar`: two steps. The template plus
the emitter's `BoxScalar` costs, on each path:

| Path                                                    | Instructions run (listing lines)    | Steps with the box | Multiple of 2 |
| ------------------------------------------------------- | ----------------------------------- | -----------------: | ------------: |
| Text+Text, Int64+Int64, Double+Double                   | 1 to 12, 26, 27                     |                 15 |           7.5 |
| Int64+Double                                            | 1 to 12, 13 to 15, 20 to 22, 27     |                 20 |          10.0 |
| Double+Int64                                            | 1 to 12, 13 to 18, 23 to 25, 27     |                 23 |          11.5 |
| Refused (`Absent`, `Bool`, reference, text with number) | 1 to 12, 13 to 18, 19; faults at 19 |     19, no box ran |    not a cost |

**Sealed-artifact price.** A sealed mesh artifact caps `cells` and `instructions` at
`SyntaxLimits::tokens`, 512 each, and refuses a larger one with "Vortex artifact cell/instruction
budget exhausted" (`V/mesh_evaluator.hpp:26-30`; `validateProgram`, `V/mesh_evaluator.cpp:151-154`;
the decoder, `:341-343`). Inline templates are instantiated before sealing (§5.6), and each
instantiation adds its own cells. One `+` costs:

| Quantity                                                                          | Today | Template |
| --------------------------------------------------------------------------------- | ----: | -------: |
| Instruction cells (and instructions), with the box                                |     2 |       28 |
| Private slots (`l`, `r`, `kl`, `kr`, 7 tests, 4 branch tests, `cd`, `cd2`, `out`) |     0 |       18 |
| Constants (three ordinals, `false`, the diagnostic)                               |     0 |        5 |
| Result slots of `VqlAdd` and the box (today), the box's result (template)         |     2 |        1 |
| **Cells**                                                                         | **4** |   **52** |

An artifact therefore holds at most `floor(512 / 52)` = 9 additions where it holds 128 today, and
`floor(512 / 28)` = 18 by the instruction cap against 256. The cell cap binds, so a mesh-eligible
VQL query with ten additions seals today and is refused after the change. With constants shared
across call sites the figure would be 47 cells and 10 additions; the compiler does not share them
today, and the gate measures the real emitter. A stored program also grows by one 64-byte
`CompactOpNode` per instruction.

### 5.4 `std:vql/compare.*` (conditional)

Each of the six exports is its own definition, because a shared definition cell would fan in (core
§6.3): a shared prefix, then its own selector test, built from one C++ generator. The prefix reads
both operands with `ScalarRead`; an `Absent` operand gives `false` (including for `ne`), as
`VqlCompare` does today (`V/vortex_comparison.cpp:208-262`); two texts compare with `ScalarOrder`,
never inferred; otherwise both pass through `InferScalarText`, an Int64 and a Double use
`CompareExactNumbers`, equal kinds use `ScalarOrder`, and any other pair compares the `ScalarToText`
texts. `InferScalarText` carries VQL's policy ("only a text against a number infers") and has no
consumer besides `VqlCompare`, so U-Q1 decides whether that row is acceptable in core; if not, 58
stays. It is longer than `add`, so it is not attempted while `add` fails its gate.

### 5.5 The `equalByValue` gate

`VqlCompare` cannot be retired while shape and path code keeps a copy of its policy: `equalByValue`
calls `compareSameOrTextFallback`, the helper the opcode uses (`V/vortex_comparison.cpp:190-206`;
`V/vortex_comparison.hpp:11-13`). VQL comparison becomes `std:vql/compare.*`, and
`compile_shape_predicate.cpp`'s target equality uses `std:vql/compare.eq` and not opcode 58
(`X/vql/compile_shape_predicate.cpp:440`), while shape and path target equality stays a core concern
renamed `TargetValueEquals`, with today's contract. Tests record where the two agree and differ (at
least `CellReference` identity and `Absent`). If the owner declines, a VQL-installed equality
service costs more machinery and delays `VqlCompare` (U-Q1).

### 5.6 Retirement, mesh, and the numeric gate

- The compiler, descriptors, VM acceptance, and mesh metadata change together, with no legacy alias
  or shim. After the replacement passes, ordinals 65 and then 58 become reserved rows whose
  execution is an explicit refusal naming `std:vql/add` or `std:vql/compare.*`; their ordinals stay,
  old stores are regenerated or recompiled (core §2.4), and the refusal rows are deleted at the next
  ops-format bump (OAF-9). `opcode_tables_agree_test.cpp` checks them meanwhile.
- Inline templates are instantiated before sealing, so a sealed artifact holds only runnable
  primitive opcodes and pays the §5.3 price. The source-mesh path installs `std:vql` and resolves
  the same descriptors.
- Emitters to move: `X/vql/compiler.cpp:1280` (`#VQL_COMPARE_PAIR`) and `:1398`, and
  `X/vql/compile_shape_predicate.cpp:440`. Tests that name the opcodes:
  `opcode_tables_agree_test.cpp:172,586`, `opcode_roundtrip_test.cpp`,
  `vortex_guard_profile_test.cpp`, `vql_comparison_vm_test.cpp`,
  `vql_stream_comparison_vm_test.cpp:149-161`, `vql_additive_vm_test.cpp:83,513,579`, and
  `vql_return_value_frames_test.cpp:285,411`. VAgent's policy tables append the new rows as
  not-validatable.
- **Gate.** Before OAF-12b starts, the owner sets two numbers: the largest accepted `a + b` step
  multiple and the largest accepted wall-time regression on the `+`-heavy VQL microbenchmark. The
  step multiple applies to the dearest accepted path, because the compiler cannot know which kinds
  reach a `+`. The recommended defaults are 8 and 25 percent. Two further metrics are recorded: the
  instruction and cell count of a sealed `a + b`, and the number of additions in the largest
  existing mesh-eligible VQL sample before and after, against the 512 cap. If any number is
  exceeded, keep `VqlAdd` and `VqlCompare` as VQL-owned extension opcodes, which is preferable to a
  lossy `Add` or `Eq` substitution or an unmeasured equivalence claim.
- **Result as designed.** The dearest path costs 11.5 times today's steps against the recommended 8
  (the cheapest, 7.5, passes only if the gate is read as the cheapest path, which it is not), and
  the per-artifact addition limit drops from 128 to 9. The template fails the gate as written, and
  the default outcome in U-Q1 is to keep 58 and 65 and not land OAF-12b. A primitive that took both
  slots and did the whole dispatch would take two steps and be `VqlAdd` under a neutral name (§9);
  reordering `ValueClass` so the addable kinds are contiguous would save four steps and change
  nothing about the 52 cells. Neither is adopted, and the gate measures whichever the owner asks
  for.

## 6. Cards

OAF-12b and OAF-18 are rows 16 and 17 of the core document's card table (core §15), and both are
conditional. Neither lands under the default outcome of U-Q1, and no core card depends on either.
OAF-19 (§6.3) is the inline-template machinery as a card of its own, scheduled on 2026-12-14.

### 6.1 OAF-12b — `VqlAdd` extraction (conditional)

**Scope.** Lands only if the owner accepts a template design that meets the gate (§5.6, U-Q1); under
the default it is not scheduled and nothing depends on it. It needs OAF-19 (§6.3). The `std:vql`
module and the four rows of §5.2 with the switch of `VqlAdd` emission, built first as a measurement.
**Edge behavior.** If the rows land, `Bool`, mixed, overflow, and inexact cases match the old tests,
and mesh sealing sees only primitive opcodes within the §5.3 price. Append-only rows if any; run
`vql_additive_vm_test.cpp`, the arithmetic, export, and mesh tests,
`emitted_shape_conformance_test.cpp`, and `opcode_tables_agree_test.cpp`.

### 6.2 OAF-18 — `VqlCompare` extraction (conditional)

**Scope.** `TargetValueEquals` (or the owner-approved VQL equality service), shape-target equality
through `std:vql/compare.eq`, and, if U-Q1 accepts the policy rows and the gate, the three OAF-18
rows and the six comparison definitions, then 58 reserved. If U-Q1 declines, which is the default,
the card does not land: 58 stays, and the `TargetValueEquals` rename (which edits
`V/vortex_comparison.{hpp,cpp}`, PR-16's files) goes with it. **Edge behavior.** Both operand
orders, text inference, exact mixed numbers, NaN, infinities, signed zero, typed display bits,
missing operands, clone masters, and work budgets match the semantic oracle, and ordinal 58 becomes
a refusal only after hand-built emitters and fixtures move. Tests: `vql_comparison_vm_test.cpp`,
`vql_stream_comparison_vm_test.cpp`, the shape, path, and `equalByValue` suites, the VQL export,
host, and mesh routes, `vagent_arity_test.cpp`, and the comparison benchmark.

### 6.3 OAF-19 — Inline templates (`ext.inline-templates`)

**Why a card of its own.** Until revision 2 the machinery rode with OAF-12b, whose only consumer
fails its gate (§5.6), so the machinery could not land on its own merits. The owner ruled on
2026-12-13 that inline templates are their own card, for niche cases, and scheduled it with the
extension cards on 2026-12-14. A niche consumer can then use the machinery without the `VqlAdd`
extraction, and the extraction can be dropped without losing the design in §3 and §4. No in-tree
consumer is named; OAF-12b would be its first, and the card's verification path is a hand-built
template module (`vortex-module-abi-extensions.md` §11).

**Status: landed `430920bb`.** **Scope.** `CallConvention::InlineTemplate` and `ParamClass::Slot`
(§3, appended, no existing ordinal moves), `expandTemplate` and its two structs (§4), the legality
predicate and exclusion list (§3) with `verify` running it over every template a module ships, and
the extension id `ext.inline-templates`. It depends on OAF-12. **Edge behavior.** Inlining refuses a
template with a free reference, a capture, a suspension, a nested call, a guard, a choice,
`IsAbsent`, or an excluded opcode (`Return`, `Halt`, `Fail`, `Cut`, and `IsAbsent` are tests); each
call site gets private slots; `bind` of an `InlineTemplate` symbol is `Unsupported`. **Existing
files.** The predicate edits `V/opcode_table.hpp`, which is PR-16's file (§7); `module_builder.hpp`
gains the two structs and the declaration; the rest is `V/module_template.{hpp,cpp}` (new), one
accessor and two single-call hooks in `V/module_runtime.{hpp,cpp}`, and one call in
`V/module_descriptor.cpp`. Tests: `tests/xuzz/module_template_test.cpp` (32 cases in five suites)
and the golden file.

## 7. Register entry PR-16

PR-16 is the one register entry this extraction needs. It is conditional and unfunded under the
default outcome.

| Field                  | Content                                                                                                                                                                                                                |
| ---------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Cards                  | OAF-12b and OAF-18, both conditional; OAF-19 for the legality predicate (scheduled 2026-12-14).                                                                                                                        |
| Existing files touched | `V/opcode_kind.hpp`, `V/opcode_table.hpp` (the rows, and the §3 template-legality predicate and exclusion list), `V/vortex_vm.{hpp,cpp}`, `V/vortex_string.cpp`, `V/vortex_comparison.{hpp,cpp}`, `X/vagent/meta.cpp`. |
| Why not in the caller  | The primitives need VM acceptance and mesh metadata, and the retirement of 58 and 65 edits their rows.                                                                                                                 |
| Price                  | Four rows in OAF-12b and three conditional rows in OAF-18. As designed, `a + b` fails the §5.6 gate (§5.3). Fixtures and hand-built emitters move.                                                                     |
| Fallback if declined   | Keep 58 and 65 as VQL-owned extension opcodes and do not land OAF-12b. This is the default outcome (U-Q1).                                                                                                             |

## 8. Conformance rows

The sealed-artifact row applies only if the extraction (OAF-12b) lands. The legality and descriptor
rows are live: `ModuleTemplatePredicateTest`, `ModuleTemplateVerifyTest`,
`ModuleTemplateDescriptorTest`, `ModuleTemplateGateTest`, and `ModuleTemplateExpansionTest` run
them. The core document's conformance matrix (core §16.1) has no row for them.

| Area             | Required case                                                                                                                                                                                                                                                                                                                      |
| ---------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Sealed artifacts | If the `std:vql/add` template is adopted, nine expanded `+` templates fit a 512-cell artifact and ten exceed it with "Vortex artifact cell/instruction budget exhausted"; the test is a program of additions over one shared operand whose expected maximum is computed from the cell count, and the `+` of today seals up to 128. |
| Legality         | The predicate of §3 refuses a template that uses `Return`, `Halt`, `Fail`, `Cut`, `IsAbsent`, a stream opcode, a `readsHostState` opcode, a source-mutating opcode, or a control target outside the template; `verify` runs it over every template a module ships.                                                                 |
| Descriptors      | `bind` of an `InlineTemplate` symbol is `Unsupported`; a core runtime without OAF-19 refuses the convention ordinal and a module that requires `ext.inline-templates`.                                                                                                                                                             |

## 9. Rejected alternatives

These items were in the core document's rejected-alternatives list (core §18) through revision 7.

1. **A denylist for inline-template opcodes.** It missed `Return`, `Halt`, `Fail`, and `Cut`. The
   legality rule is derived from the opcode table and reads only core fields (§3).
1. **Replace `VqlAdd` and `VqlCompare` with generic `Add`, `Eq`, and `Lt`.** Their coercion,
   accepted forms, memoization, and exactness differ. That is a semantic regression.
1. **Keep VQL policy in core under a neutral name.** Renaming `VqlAdd` to an exact-add name, or
   leaving `equalByValue` as an undocumented copy, does not complete the extraction.
1. **`IsAbsent` inside an inline template.** It reads the VM's reference table, is not
   `meshRunnable`, and would make `+` unsealable; `ScalarKind` of an `Absent` value already answers
   0 (§5.3).
1. **Moving the numeric gate to fit the template.** The gate is the owner's; this document states
   that the template fails it (§5.6, U-Q1).
1. **Inline-template machinery in the core tier (revision 3).** Its one consumer fails its gate, so
   it is the card OAF-19 (OAF-12b before revision 2). Revision 8 also removed the `InlineTemplate`
   and `Slot` enumerators from the core enums, so the public header carries no value that only
   refuses (§2).

## 10. Open question U-Q1

The core document keeps the decision record and a shorter statement of this question. The full text
is here.

**Question.** What are the accepted step multiple and benchmark regression for extracting `VqlAdd`;
are the rows with no consumer besides `std:vql` (`Int64ToDoubleExact`, `ScalarAddChecked`)
acceptable in core; is a VQL-policy row (`InferScalarText`) acceptable; is `TargetValueEquals`
accepted; what worker-start regression is accepted? Accepting a template also funds OAF-12b and
needs OAF-19, the inline-template machinery, for which no other consumer is named.

**Recommended default.** Step multiple 8, measured on the dearest accepted path; wall-time
regression 25 percent; no fewer additions per sealed artifact than the largest existing
mesh-eligible sample; `TargetValueEquals` yes; the two no-consumer rows only if the extraction goes
ahead; `InferScalarText` only if the owner accepts a VQL-policy row; worker start within 10 percent.
**The template as designed fails this gate** (§5.3, §5.6). This document does not redesign it or
move the gate. **Default outcome: opcodes 58 and 65 stay VQL-owned until a cheaper design exists**,
`VqlCompare` and OAF-18 are not attempted, OAF-12 lands the callable machinery without the rows or
any template machinery, and OAF-12b does not land. OAF-19 is a separate card, scheduled on its own.
Blocks: OAF-12b, OAF-18, OAF-8.

## 11. Change history

- 2026-12-12 (revision 1): split out of the core document's revision 7 text (core §12, core §9.2,
  the `expandTemplate` block of core §7.1, the OAF-12b and OAF-18 details, PR-16, the
  sealed-artifact row of core §16.1, and six rejected alternatives). Numbering and cross references
  rewritten; the content is otherwise as the critics reviewed it in rounds 1 to 6. The
  `InlineTemplate` and `Slot` enumerators are no longer in the core enums (§2).
- 2026-12-14 (revision 4): OAF-19 landed (`430920bb`). §3 gains the storage of a template (the `Nop`
  head that carries the slots), the predicate as built with its golden file, what `verify` checks
  (forward-only control targets, no conditions or pipelines, the operand classes, results written
  once per completing path), and the descriptor shape rules. §4's signature takes `const Context &`
  and its fault list gains `Malformed`. §2 and §8 are in the past tense. No ops, format, or fixture
  changed; the ABI minor stays 0.
- 2026-12-14 (revision 3): §3 corrected against the tree after OAF-2 and OAF-3: the `impure` field
  and its citations are gone (VAgent's test is `vagentImpure`), nine rows carry `sourceMutatingFrom`
  and not seven, `Cut` takes exactly one input, and the line numbers for `Return`, `Fail`, `Cut`,
  `Assert`, and `IsAbsent` are re-checked. The predicate gains two conjuncts that read PR-25's
  fields. OAF-19 is scheduled and sized (M) in the extensions document.
- 2026-12-13 (revision 2): the inline-template machinery is its own card, OAF-19, for niche cases
  and unfunded as to timing (owner ruling of that date). OAF-12b keeps the `std:vql` module, the
  four rows, and the `VqlAdd` emission switch, and needs OAF-19. Sections 2 to 10 are updated to
  match (new §6.3). The U-Q1 default outcome is unchanged.
