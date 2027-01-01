# Vortex Hyperstructural Runtime & zzstructure System Specification

**Document Version:** 13.0 — `std:xanadu` Standard Library Module **Target Environment:**
Zero-Allocation Multidimensional Graph Manifolds & Logic Engine

Vortex is a speculative language and runtime design: a programming model whose entire addressable
state is a Zigzag `zzstructure` manifold (the same `d.1`/`d.2`/`d.clone`-style cell-and-dimension
model documented in
[zigzag-multidimensional-space-and-projection.md](zigzag-multidimensional-space-and-projection.md)
and implemented by `apps/zigzag`'s `Cell`), rather than heaps, stack frames, and registers. Nothing
in this document is wired into the gleditor build; it specifies the language and reference engine
that a future `apps/vortex` (or an embedding inside `apps/zigzag`) would implement. Two front ends
onto it are specified: [VQL](vql-query-language.md), an XQuery-shaped query language, and
[VPL](vpl-array-language.md), an APL whose axes are dimensions. It is recorded here because it is a
design consumer of the same manifold invariants `apps/zigzag` and `apps/xudu` already enforce, and
any future implementation should stay consistent with them.

[**Vlog**](vlog-logic-extension.md), the Vortex Logic Extension, is not a third front end. It is the
elaboration of *this* document's own deferred idea — the words "Logic Engine" in the
`Target Environment:` line above are its fossil — and it makes resolution a program over `link` and
`value`, where a variable binding is a `d.clone` link and a choice point is a microversion. It is an
extension rather than a language because it contributes a mechanism and no notation of its own: it
is written in VQL's paths, VPL's glyphs, or against the primitives directly. It is kept in a
separate document because it asks the C++ core for something (§8 there), which neither front end
does.

This revision renames the payload accessors `get_cell_value`/`set_cell_value` to `get`/`set` — VQL
(the companion query language, see [vql-query-language.md](vql-query-language.md)) spells them that
way at every call site, and there is no reason for the two documents to disagree about the name of a
primitive they share. It also replaces every ASCII-art diagram with Mermaid, matching the rest of
`design/`.

> **§2's reference implementation has been brought onto the built architecture.** It was written
> against `apps/zigzag`'s `Cell` as it stood when this document was drafted;
> [`store-slice-convergence.md`](store-slice-convergence.md) has since replaced that cell's id type,
> its link storage and its payload, and **deleted its entanglement mechanism outright**. §5 records
> what changed and what survived.
>
> **Identity sharing is not a payload mechanism any more.** Entanglement gave several cells one
> `std::shared_ptr<CellValue>`, so writing through any of them mutated a pool the others read. That
> model is gone and is not coming back: it has no name in hypertime, nothing to publish, no way to
> scrub to the state before a write, and aliasing that no version of the manifold could express.
> What replaces it is **`d.clone` rank traversal** — sharing by *structure* rather than by memory —
> which is described where the entanglement primitive used to be.

______________________________________________________________________

## Contents

- [1. Architectural Foundation & Design Invariants](#1-architectural-foundation--design-invariants)
  - [The Single-Primitive Invariant](#the-single-primitive-invariant)
  - [Topological Garbage Collection](#topological-garbage-collection)
- [2. Core C++ Runtime Engine Reference Implementation][toc-01]
- [3. The Dual-Wing Calling Convention & Spatial Parameter Binding][toc-02]
  - [3.1 Dual-Wing Parameter Topology](#31-dual-wing-parameter-topology)
  - [3.2 Parameter Preprocessing & Postprocessing Pipelines along `d.spin`][toc-03]
  - [3.3 Design by Contract along `d.contract`](#33-design-by-contract-along-dcontract)
- [4. Cursor Associative Scopes: `d.vars` and `d.values`][toc-04]
- [5. Reconciliation with the Unified Store/Slice](#5-reconciliation-with-the-unified-storeslice)
  - [5.1 There is no Cell 0: zero is absence, and the origin is minted][toc-05]
  - [5.2 Entanglement is deleted. Identity sharing is a `d.clone` rank][toc-06]
  - [5.3 `value()`'s write branch is one operation on a persistent cell][toc-07]
  - [5.4 The links map becomes a compacting CSR run](#54-the-links-map-becomes-a-compacting-csr-run)
  - [5.5 What this buys the runtime, unasked](#55-what-this-buys-the-runtime-unasked)
  - [5.6 Pinning: a cursor is how a subgraph outlives the query that built it][toc-08]
- [6. Vortex-Native Memoization Library: Pinned Islands along `d.cache`][toc-09]
- [7. Vortex Standard Library Architecture (Written in Vortex)][toc-10]
  - [7.1 Spatial Module Topology: `d.stdlib` and Symbol Resolution][toc-11]
  - [7.2 Standard Library Modules](#72-standard-library-modules)
  - [7.3 Metacircular Execution & Compilation into the Manifold][toc-12]
- [8. Vlog Vortex Extension & `std:logic` Module](#8-vlog-vortex-extension--stdlogic-module)
  - [8.1 System Dimension: `d.clause`](#81-system-dimension-dclause)
  - [8.2 Logic VM Opcodes](#82-logic-vm-opcodes)
  - [8.3 `std:logic` Standard Library Module](#83-stdlogic-standard-library-module)
- [9. `std:xanadu` Standard Library Module](#9-stdxanadu-standard-library-module)
  - [9.1 The shared Xanadu vocabulary and types](#91-the-shared-xanadu-vocabulary-and-types)
  - [9.2 The module: addressing, authoring, and content resolution][toc-13]
  - [9.3 Layering: which layer owns which verb](#93-layering-which-layer-owns-which-verb)
- [Appendix: Versioning and Change History](#appendix-versioning-and-change-history)

## 1. Architectural Foundation & Design Invariants

The Vortex architecture eliminates traditional runtime constructs — linear memory heaps,
hardware-bound register sets, stack frames, and isolated variable lookup tables — in favor of a
unified spatial manifold based on **zzstructures**. Every entity, execution thread, variable
binding, lexical scope, instruction stream, and data structure exists as an interconnected node
within a single multidimensional coordinate matrix.

### The Single-Primitive Invariant

The entire engine core is strictly constrained to one structural primitive and two scalar payload
accessors. `get_link`/`set_link` are not two primitives that happen to share an argument list —
every combination of their arguments already had a compatible, unambiguous return shape, so they're
one overloaded primitive, `link`, distinguished by whether a `target` was passed at all:

1. **`link(cell, dim, direction, [target]) -> std::optional<cell_id>`**: Inspects, establishes,
   mutates, or breaks a dimensional connection, depending on `target`:

   - **Read (`target` omitted)**: Returns the cell currently linked in that direction, or
     `std::nullopt` if there isn't one. (Formerly `get_link`.)
   - **Allocation (`target == -1`)**: Instantiates a fresh cell, wires it directly to the source
     node along the given dimension and direction, and returns its id.
   - **Isolation (`target == 0`)**: Clears the designated directional pointer and returns the cell
     that had been linked there, or `std::nullopt` if there was nothing to clear. When all
     dimensional links of a cell are cleared, the cell is geometrically isolated. **`0` is not a
     sentinel here; it is the absence of a cell.** Convergence R5 makes `noCell == 0` because
     operation index 0 is state zero, the null document, and there is no operation there to be a
     cell — so "link this at nothing" and "link this at cell zero" are the same instruction, and
     spelling it `0` says what it means. This is what the built `Store::setLink(..., noCell)`
     already does.
   - **Literal target (any other `cell_id`)**: Links directly to that cell and returns it.
   - **Clone ranks (`dim == d_clone`)**: no special case whatsoever. Joining a clone rank is linking
     and leaving one is unlinking, following exactly the same read/allocate/isolate/literal-target
     branching as every other dimension. Identity sharing is the *traversal*, not something `link`
     does on the side — see `get` below.

1. **`value(cell, [offset], [length], [replacement])`**: the content primitive, and — like `link` —
   **one primitive with a branch on what it was asked to do, every branch answering in the same
   currency: a `cell_id`.**

   - **Read the whole content (`value(cell)`)**: returns `cell` itself. The cell *is* its content's
     address; there is nothing to dereference at the manifold level.
   - **Read a slice (`value(cell, offset, length)`)**: returns an **ephemeral cell** whose content
     is that range of `cell`'s spans. A slice of a cell's content is a virtual copy of a range of
     addresses, which is precisely what a transclusion is — so reading part of a cell yields a cell
     that quotes it, rather than a string that has escaped the manifold.
   - **Write (`value(cell, offset, length, replacement)`)**: splices `replacement` over
     `[offset, offset + length)` of the clone rank's master and returns **`cell`**, so a path can
     carry on through a write — `$path/value("foo")/d.bar%`. A write lands on the **clone rank's
     master**, which is what every cell on that rank reads, so one write is instantly visible from
     all of them with nothing copied and nothing aliased. A write of the whole content may take one
     operand more, which has the cell name the one the content was copied from (`origin.hpp`, §7.2
     `std:shape`); any other write lets go of it.

   **Why one primitive rather than `get` and `set`.** `link` earns its single-primitive status
   because read, allocate, break and literal-target all answer one question — *which cell is on the
   other end?* — so all four return a `cell_id`. `get` and `set` looked like they could not be
   joined, because one returned content and the other returned nothing. Making the read answer with
   a *cell* dissolves that: both branches now answer *which cell holds the content you asked about*,
   and both compose in a path. Turning a cell into characters is `render` below, which is a
   projection into the host language rather than an operation on the manifold — the same boundary
   `materialize()` draws for a `Version`.

   **The ephemeral read has R8's boundary for free.** A slice cell carries `ephemeralBit`, and
   `Manifold::applyStructure()` refuses a link whose target is ephemeral — so a slice can be read
   and traversed from, but cannot be woven into persistent structure without being promoted. That is
   exactly the rule R8 wants, arriving without a special case.

```mermaid
graph TD
    Past["-d.spin: Past"] <--> Cell["Cell Node"]
    Cell <--> Future["+d.spin: Future"]
    Output["-d.grab: Output Wing"] --- Cell
    Cell --- Input["+d.grab: Input Wing"]
```

### Topological Garbage Collection

Manual memory deallocation primitives (e.g., `free_cell`) are forbidden. Memory reclamation is
purely reachability-based:

- **Root Set**: Origin Cell (0), the active cursor scheduler rank (`d.cursors`), and global system
  dimension anchors. §5.5 and §5.6 give the last of these a concrete shape and add a fourth rank,
  `d.pinning-cursors`, for subgraphs deliberately held up rather than reached.

- **Trace Cycle**: A mark-and-sweep or reference manifold crawl marks all cells reachable across any
  link.

- **Eager Eviction**: When `link` reduces a cell's total live connections across all axes to zero:

  ```math
  \sum_{\text{dim}} \left( [\text{links}[\text{dim}].\text{pos} \ne \text{nolink}] + [\text{links}[\text{dim}].\text{neg} \ne \text{nolink}] \right) = 0
  ```

  the runtime immediately reclaims the cell without waiting for a full sweep cycle. `nolink` **is**
  `0`: no cell is ever allocated there, so absence needs no marker of its own.

______________________________________________________________________

## 2. Core C++ Runtime Engine Reference Implementation

```cpp
#include <iostream>
#include <string>
#include <unordered_map>
#include <memory>
#include <functional>
#include <optional>
#include <variant>
#include <vector>
#include <algorithm>
#include <cstdint>
#include <cctype>

using cell_id = int64_t;

// Standard System Dimension Coordinates
constexpr cell_id d_grab            = 1;    // Parameter wings (-d.grab = outputs, +d.grab = inputs)
constexpr cell_id d_step            = 2;    // Parameter chaining / sequential rank stepping
constexpr cell_id d_spin            = 3;    // Process instruction stream
constexpr cell_id d_stack           = 4;    // Call frame stack
constexpr cell_id d_contract        = 5;    // Design by Contract (-d.contract = require, +d.contract = ensure)
constexpr cell_id d_clone           = 999;  // Clone rank: shared identity by structure
constexpr cell_id d_cursors         = 1001; // Process scheduler manifold
constexpr cell_id d_cache           = 1002; // Memoization cache rank on pinned islands
constexpr cell_id d_vars            = 1003; // Scope variable names
constexpr cell_id d_values          = 1004; // Variable values / ground terms
constexpr cell_id d_pinning_cursors = 1005; // Pinned subgraph root set rank
constexpr cell_id d_name            = 1006; // Thread and pin naming rank
constexpr cell_id d_stdlib          = 1007; // Standard library module directory rank off home

// Absence is zero. No cell is allocated at 0 -- real cells start at 1, and the
// origin is a minted cell like any other (§5.1) -- so "nothing is linked here"
// needs no out-of-band marker at all. This is convergence R5's noCell.
constexpr cell_id kNoLink = 0;

struct LinkSlot {
    cell_id first  = kNoLink;
    cell_id second = kNoLink;
};

using CellValue = std::variant<std::string, double, bool>;

struct Cell {
    cell_id id;
    // Only the master of a d.clone rank carries content. A clone reads
    // through find_clone_master(), so there is no second copy to keep in
    // step and no shared pointer to alias.
    CellValue primitive_value = "";
    std::unordered_map<cell_id, LinkSlot> links; // [dim] -> {pos, neg}
};

// Global Matrix Storage
static std::unordered_map<cell_id, std::unique_ptr<Cell>> matrix;
static cell_id next_cell_id = 1;

// Internal Allocation Primitive
static cell_id internal_alloc_cell() {
    cell_id id = next_cell_id++;
    auto c = std::make_unique<Cell>();
    c->id = id;
    matrix[id] = std::move(c);
    return id;
}

// The head of a clone rank: walk negward on d.clone until nothing precedes.
//
// This is the whole of identity sharing. Every cell on the rank resolves to
// the same head, so the head's content *is* their content -- and linking a
// new cell negward of the head makes it the head, which changes what every
// cell on the rank reads in one operation, without touching any of them.
static cell_id find_clone_master(cell_id id) {
    std::unordered_set<cell_id> seen;           // a looped rank must terminate
    cell_id cursor = id;
    while (cursor != kNoLink && seen.insert(cursor).second) {
        auto& c = matrix[cursor];
        if (!c) break;
        const cell_id prev = c->links[d_clone].second;   // negward
        if (prev == kNoLink || !matrix.count(prev)) return cursor;
        cursor = prev;
    }
    return cursor == kNoLink ? id : cursor;
}

// The Structural Primitive: link
// target omitted        -> read:      the linked cell, or nullopt if unlinked.
// target == -1           -> allocate:  the newly created cell.
// target == 0            -> isolate:   the cell that was linked there, or
//                                       nullopt if there was nothing to break.
//                                       Zero is the absence of a cell (R5), not
//                                       a sentinel standing in for one.
// target == any other id -> literal:   that same target.
std::optional<cell_id> link(cell_id cell, cell_id dim, int direction,
                             std::optional<cell_id> target = std::nullopt) {
    auto it = matrix.find(cell);
    if (it == matrix.end() || !it->second) return std::nullopt;
    auto& c = it->second;

    // Read form (formerly get_link)
    if (!target.has_value()) {
        auto link_it = c->links.find(dim);
        if (link_it == c->links.end()) return std::nullopt;
        cell_id existing = (direction > 0) ? link_it->second.first :
link_it->second.second;
        return existing == kNoLink ? std::nullopt :
std::optional<cell_id>(existing);
    }

    const cell_id raw_target = *target;
    const cell_id actual_target = (raw_target == -1) ?
internal_alloc_cell() : raw_target;

    // d.clone is an ordinary rank. It gets no special case here at all, and
    // that is the point: identity sharing is the *traversal*, not a side
    // effect of linking. Joining a clone rank is linking; leaving one is
    // unlinking; and neither copies a payload, because a clone never had one
    // to copy -- get() resolves through find_clone_master() below.
    //
    // What stood here was Quantum Identity Synchronization: establishing a
    // link fused two std::shared_ptr<CellValue> pools so that a write through
    // any member mutated what every other member read, and breaking one had to
    // recover a private copy for each side. All of it is deleted. It could not
    // be versioned, published, or scrubbed to a point before a write, and two
    // cells sharing a pointer is not something a manifold folded from
    // operations can express.

    // Standard Dimensional Topologies
    if (raw_target == 0) {   // 0 is the absence of a cell, so this unlinks
        cell_id old_target = (direction > 0) ? c->links[dim].first :
c->links[dim].second;
        if (old_target == kNoLink) return std::nullopt;
        if (direction > 0) c->links[dim].first = kNoLink;
        else c->links[dim].second = kNoLink;
        return old_target;
    }

    auto& t = matrix[actual_target];
    if (direction > 0) {
        c->links[dim].first = actual_target;
        if (t) t->links[dim].second = cell;
    } else {
        c->links[dim].second = actual_target;
        if (t) t->links[dim].first = cell;
    }
    return actual_target;
}

// Extended Truthiness Evaluation
bool evaluate_truthiness(const CellValue& val) {
    if (std::holds_alternative<bool>(val)) return std::get<bool>(val);
    if (std::holds_alternative<double>(val)) return
std::get<double>(val) != 0.0;

    std::string s = std::get<std::string>(val);
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char ch)
{ return std::tolower(ch); });
    if (s == "1" || s == "true" || s == "yes" || s == "on") return
true;
    if (s.empty() || s == "0" || s == "false" || s == "no" || s ==
"off") return false;
    return true;
}

// Negative indices count from the end, which is the same reading VQL's index
// windows already use -- $path[1, -2] is every cell but the last. -1 is the
// last element, -2 the one before it, and the range is inclusive of the element
// a negative length names.
//
// This is a *coordinate*, not a sentinel, and the distinction is the one §5.1
// is making when it deletes link's remaining -1. That is an arbitrary
// out-of-band marker: -1 does not mean "allocate" under any reading, it is
// simply a number nobody else is using. -1 meaning "the last one" is
// systematic, composes with every other index, and is what a reader already
// expects here.
//
// Note that length == -1 comes out as "to the end" without being special-cased:
// stopping at the element one from the end, inclusive, *is* stopping at the end.
static std::pair<size_t, size_t> resolve_range(size_t size, int64_t offset,
                                               int64_t length) {
    const int64_t signed_size = static_cast<int64_t>(size);
    int64_t from = (offset < 0) ? signed_size + offset : offset;
    from = std::clamp<int64_t>(from, 0, signed_size);

    // A negative length names the last element included, so the exclusive end
    // is one past it.
    int64_t to = (length < 0) ? signed_size + length + 1 : from + length;
    to = std::clamp<int64_t>(to, from, signed_size);

    return {static_cast<size_t>(from), static_cast<size_t>(to - from)};
}

// The Content Primitive: value
//
// One primitive branching on what it was asked to do, and -- like link --
// every branch answering in the same currency, a cell_id. That is what lets a
// write sit in the middle of a path: $path/value("foo")/d.bar%.
//
//   value(c)                 -> c          the whole content; a cell is its address
//   value(c, off, len)       -> ephemeral  a slice, as a cell quoting that range
//   value(c, off, len, repl) -> c          splice repl over the range
std::optional<cell_id> value(cell_id c_id, int64_t offset = 0,
                             int64_t length = -1,
                             std::optional<CellValue> replacement =
                                 std::nullopt) {
    auto it = matrix.find(c_id);
    if (it == matrix.end() || !it->second) return std::nullopt;

    // Content lives on the clone rank's head and every member reads through
    // it, so a write through any member is what all of them then show.
    const cell_id master = find_clone_master(c_id);

    if (replacement) {
        CellValue& target = matrix[master]->primitive_value;
        if (!std::holds_alternative<std::string>(*replacement) ||
            !std::holds_alternative<std::string>(target)) {
            target = *replacement;              // scalars replace wholesale
        } else {
            // A splice. The text outside [offset, offset+length) keeps the
            // addresses it had, which is U3's whole argument; here that is a
            // substring patch, and on a persistent cell it is one Splice
            // operation -- see §5.3.
            std::string& dst = std::get<std::string>(target);
            const auto [at, n] = resolve_range(dst.size(), offset, length);
            dst.replace(at, n, std::get<std::string>(*replacement));
        }
        return c_id;   // the cell, so a path carries on through the write
    }

    if (offset == 0 && length < 0) return c_id;  // the whole content is the cell

    // A slice is a virtual copy of a range of the head's content, which is
    // what a transclusion is -- so it answers with a cell quoting that range
    // rather than with characters that have escaped the manifold. The cell is
    // ephemeral: no operation backs it, and Manifold::applyStructure() refuses
    // to link anything to it, so R8's boundary arrives with no special case.
    const CellValue& src = matrix[master]->primitive_value;
    if (!std::holds_alternative<std::string>(src)) return c_id;
    const std::string& text = std::get<std::string>(src);
    const auto [at, n] = resolve_range(text.size(), offset, length);

    const cell_id slice = internal_alloc_cell();   // ephemeral in a real arena
    matrix[slice]->primitive_value = text.substr(at, n);
    return slice;
}

// Projection, not a primitive. Turning a cell into characters the host
// language can hold is a boundary crossing -- the same one
// Version::materialize() makes for a document -- and nothing inside the
// manifold needs it. This is what `get` was, minus the pretence of being
// fundamental.
CellValue render(cell_id c_id) {
    auto it = matrix.find(c_id);
    if (it == matrix.end() || !it->second) return false;
    return matrix[find_clone_master(c_id)]->primitive_value;
}

// There is still no spelling for "append" in value() itself, and the reason is
// not squeamishness about negative numbers: negative indices name *elements*
// counting from the end, and appending names the gap *past* the last element,
// which is not an element. value(c, -1, 0, v) inserts before the last
// character, which is a real and different thing to want. append() below
// computes the offset instead.

// Convenience Wrappers (named entry points onto link/value, not new primitives)
std::optional<cell_id> new_cell(cell_id cell, cell_id dim, int direction) {
    return link(cell, dim, direction, -1);
}
std::optional<cell_id> new_cell(cell_id cell, cell_id dim, int direction,
                                 const CellValue& value) {
    std::optional<cell_id> created = link(cell, dim, direction, -1);
    if (created) set(*created, value);
    return created;
}
std::optional<cell_id> break_link(cell_id cell, cell_id dim, int direction) {
    return link(cell, dim, direction, 0);   // link it at nothing
}

// Content wrappers. Each is one call onto value(), named for what it does, and
// each returns the cell so a path carries on through it. Vortex has two
// primitives; these are vocabulary.
std::optional<cell_id> splice(cell_id cell, int64_t offset, int64_t length,
                              const CellValue& v) {
    return value(cell, offset, length, v);
}

std::optional<cell_id> insert(cell_id cell, int64_t offset,
                              const CellValue& v) {
    return value(cell, offset, 0, v);          // replace nothing, add v
}

std::optional<cell_id> append(cell_id cell, const CellValue& v) {
    // The offset is computed rather than signalled. This is the wrapper that
    // exists so value() needs no "past the end" sentinel.
    const CellValue current = render(cell);
    const int64_t end = std::holds_alternative<std::string>(current)
                            ? static_cast<int64_t>(
                                  std::get<std::string>(current).size())
                            : 0;
    return value(cell, end, 0, v);
}

std::optional<cell_id> erase(cell_id cell, int64_t offset, int64_t length) {
    return value(cell, offset, length, CellValue(std::string("")));
}

// get() is not value() under another name: value(cell) is the identity, since
// the whole content of a cell *is* the cell. get() is the projection -- it
// leaves the manifold and hands the host language characters.
CellValue get(cell_id cell, int64_t offset = 0, int64_t length = -1) {
    if (offset == 0 && length < 0) return render(cell);
    const auto slice = value(cell, offset, length);
    return slice ? render(*slice) : CellValue(false);
}

// A dim/dir slot holds exactly one partner (§1), so passing one existing
// cell as `target` to more than one `link` call silently overwrites its
// back-link each time. clone_generator(source) sidesteps that: every pull
// allocates a fresh cell *posward* of source on d.clone, so source remains
// the rank's head and stays authoritative (§4.6 of vql-query-language.md),
// and the fresh cell is returned as the structural partner.
//
// Every pull, including the first. An earlier version returned `source`
// itself the first time, so a single caller behaved exactly as if it had
// used source directly -- which was free while entanglement made all members
// interchangeable, and is not free now that a rank has a master. A link
// consumes a slot at both ends, so handing out the master makes the first
// caller consume the master's own dim/dir slot and displace whatever it held.
// The master is where content resolves through; it should not also be drafted
// as somebody else's link partner because it happened to be asked for first.
// See VQL §4.7, which records the alternative and why it is not taken.
std::function<cell_id()> clone_generator(cell_id source) {
    return [source]() {
        cell_id fresh = internal_alloc_cell();
        link(source, d_clone, +1, fresh);
        return fresh;
    };
}
```

`new_cell` and `break_link` are spelled that way — not `new`/`break` — because both are reserved
words in C++; VQL's own surface syntax (§4.5/§4.6 of [vql-query-language.md](vql-query-language.md))
is unconstrained by that and can spell the equivalent sugar `new(...)`/`break(...)` directly, and
both compile straight to a fixed-`target` call on `link` rather than to a separate primitive.

______________________________________________________________________

## 3. The Dual-Wing Calling Convention & Spatial Parameter Binding

To eliminate hidden operand accumulators and register pollution, Vortex mandates a **Dual-Wing
Spatial Calling Topology**. In this architecture, an opcode does not execute against an abstract
stack or register bank; its operands and destinations exist as structural nodes in the zzstructure
manifold.

### 3.1 Dual-Wing Parameter Topology

```mermaid
graph TD
    Opcode["Opcode Node"]

    Opcode -->|"-d.grab"| OutPrimary["Primary Out Target"]
    OutPrimary -->|"+d.step"| OutSecondary["Secondary Out Target"]

    Opcode -->|"+d.grab"| InPrimary["Primary In Operand"]
    InPrimary -->|"+d.step"| InSecondary["Secondary In Operand"]
```

- **Outputs Wing (`-d.grab`)**: Output destination cells extend negward along `-d.grab`. If an
  operation yields multiple results (e.g., `#DIVMOD`), destinations chain posward along `+d.step`
  from the primary output cell.
- **Inputs Wing (`+d.grab`)**: Positional parameters extend posward along `+d.grab` and chain
  sequentially posward along `+d.step`.
- **Snapshot-Before-Write Invariant**: The runtime snapshots all input payloads prior to writing to
  output cells, ensuring in-place operations (`#ADD out out out`) execute deterministically without
  memory aliasing corruption.

### 3.2 Parameter Preprocessing & Postprocessing Pipelines along `d.spin`

Traditional register or stack machines require callers or callees to generate ad-hoc
prologue/epilogue code or allocate temporary locations to transform function arguments and return
values. In Vortex, every parameter cell is an addressable node within the spatial manifold, and
`d.spin` is the native instruction stream dimension. Consequently, **parameter cells can themselves
head execution pipelines posward along `+d.spin`**.

```mermaid
graph TD
    Opcode["Opcode Node"]

    %% Inputs Wing
    Opcode -->|"+d.grab"| In1["In Param 1"]
    In1 -->|"+d.step"| In2["In Param 2"]
    In1 -.->|"+d.spin (preprocess)"| Pre1["#TRIM"]
    Pre1 -.->|"+d.spin"| Pre2["#PARSE_FLOAT"]

    %% Outputs Wing
    Opcode -->|"-d.grab"| Out1["Out Target 1"]
    Out1 -->|"+d.step"| Out2["Out Target 2"]
    Out1 -.->|"+d.spin (postprocess)"| Post1["#ROUND"]
    Post1 -.->|"+d.spin"| Post2["#FORMAT_CURRENCY"]
```

- **Input Preprocessing (`+d.grab` $\to$ `+d.spin`)**: When an opcode resolves its input operands
  along `+d.grab` and `+d.step`, the runtime checks each parameter cell $P$ for an attached
  instruction pipeline posward along `d.spin`:

  ```text
  link(P, d.spin, +1) != noCell
  ```

  If a posward link exists, the parameter cell acts as the entry point of a preprocessing
  subroutine. The VM executes the instructions along `+d.spin` originating at that cell. The
  pipeline transforms, normalizes, or validates the parameter in-place. Once the preprocessing
  pipeline halts, the final evaluated payload of $P$ is snapshotted as the input operand for the
  primary opcode.

- **Output Postprocessing (`-d.grab` $\to$ `+d.spin`)**: Analogously, each destination cell $O$
  along `-d.grab` and `+d.step` may head an output postprocessing pipeline posward along `d.spin`.
  After the main opcode executes and writes its raw result into $O$, the runtime checks:

  ```text
  link(O, d.spin, +1) != noCell
  ```

  If present, the postprocessing instruction stream along `+d.spin` is executed immediately on $O$.
  This provides native formatting, clamping, range checking, or structural fan-out without polluting
  the opcode's core arithmetic or relational logic.

- **Topological Symmetry**: Parameter preprocessing and postprocessing require no special ad-hoc
  bytecode modifiers or temporary frames; they reuse the universal `+d.spin` process dimension
  directly on the parameter nodes.

- **Whole numbers refuse or wrap around**: `Add`, `Sub`, `Mul`, `Div` and `Mod` refuse a result that
  is too large for 64 bits. A third parameter that is `true` has them wrap around instead, which is
  what VLACE asks for; dividing by zero is refused either way.

### 3.3 Design by Contract along `d.contract`

To enforce robust invariants and support contract-based design (as pioneered by Eiffel and Ada),
Vortex reserves the system dimension **`d.contract`** for formal preconditions and postconditions.
Contracts are first-class structural constraints attached directly to the opcode node.

```mermaid
graph TD
    Opcode["Opcode Node"]
    Pre1["Precondition: '#GT in 0' (Require)"]
    Pre2["Precondition: '#LTE in 1000'"]
    Post1["Postcondition: '#GTE out in' (Ensure)"]

    Opcode -->|"-d.contract"| Pre1
    Pre1 -->|"+d.step"| Pre2

    Opcode -->|"+d.contract"| Post1

    Opcode -->|"+d.grab"| In["Input Wing"]
    Opcode -->|"-d.grab"| Out["Output Wing"]
```

- **Preconditions (`-d.contract`, Negward / "Require")**:

  - Preconditions are anchored negward along `-d.contract` from the opcode node.

  - Multiple precondition assertions chain posward along `+d.step`.

  - The runtime evaluates all precondition assertions **prior** to input snapshotting and opcode
    execution.

  - Each precondition clause is executed as a predicate expression. If any clause evaluates to
    non-truthy (`!evaluate_truthiness(val)`), execution immediately aborts with a contract
    violation:

    ```text
    ContractViolation::Precondition
    ```

  - When a precondition fails, opcode execution is bypassed, and output destination cells remain
    completely untouched, ensuring strict fault containment.

- **Postconditions (`+d.contract`, Posward / "Ensure")**:

  - Postconditions are anchored posward along `+d.contract` from the opcode node.

  - Multiple postcondition assertions chain posward along `+d.step`.

  - Evaluated **after** opcode body execution and output postprocessing pipelines have completed.

  - Postconditions have simultaneous spatial access to both the newly produced output values on
    `-d.grab` and the pre-execution input snapshots (`old` values, equivalent to Eiffel's `old` or
    Ada's `'Old`).

  - If any postcondition evaluates to non-truthy, execution halts with:

    ```text
    ContractViolation::Postcondition
    ```

- **Zero Overhead on Uncontracted Ops**: If an opcode node has no links on `d.contract`
  (`link(op, d.contract, dir) == noCell`), the contract verification step is an immediate $O(1)$
  pointer check that costs virtually nothing.

______________________________________________________________________

### 3.4 Asking the Host: `HostRequest`

A program asks the program that runs it for something (to print a line, to read one) with one
opcode, `HostRequest`. Its first operand is the service's name, a text of the program itself and
never a computed one, so what a module can ask for is known before it runs. The operands after it
are the cells it passes, and its one output, if bound, is the cell the host answers with, or an
absent value.

| Service       | What it is passed                                         | What it answers                           |
| ------------- | --------------------------------------------------------- | ----------------------------------------- |
| `output`      | the texts and values to print, in order; nothing is added | nothing                                   |
| `input`       | nothing                                                   | the next line without its end, or nothing |
| `input-ended` | nothing                                                   | whether no more input is left             |

The host offers a service by its name (`VortexVM::setHostService`) and may offer any others it
likes. An agent's turn offers two of its own, `agent-keep` and `agent-kept`, for the fields that a
`def` called back by another language changes (`vortex-module-abi-extensions.md` §9.3). No frontend
has a switch in the VM: Vicon's `write`, Vprolog's `writeln/1` and VLACE's performed `IO` actions
are the same request, and a new language or a new host needs no new opcode. The rules are:

- **It reaches the same host from any depth.** A call into another module runs on the calling
  cursor, so a request made by a Vicon procedure that a VQL function calls from a VPL program goes
  where the VPL program's own would.
- **A service no host offers stops the run by name** (`FaultKind::MissingService`), and so does a
  service that fails, with its own words. Nothing the program wrote is dropped silently.
- **The host may answer later.** A service that answers `AnswerLater` stops the run at the request
  (`ExecutionResult::waiting`). `pendingRequest(cursor)` says what is asked,
  `answerRequest(cursor, cell)` gives the answer, and the next `run` goes on after it. Running
  without answering asks again.
- **A service does not run the VM** that asks it, and mints cells only for its answer.
- **Backtracking does not take a request back.** The text is out, as with any program that prints. A
  host that can discard a run's effects holds them: an agent's turn hands over what its modules
  wrote once the turn has finished, and a turn that fails has written nothing.

A sandbox lists a service as `host.<name>` (module ABI extensions §4.3), and a sealed mesh program
has no host to ask, so the row cannot be sealed. `offerConsole`
(`apps/common/xanadu/module_host.hpp`) offers the three services over a pair of streams, which is
all `vquery`, `vpl`, `vlace`, `vicon` and `vprolog` need; an agent's turn has no input to read.

## 4. Cursor Associative Scopes: `d.vars` and `d.values`

Process cursors (Spin-Heads) maintain their own variable lookup environments directly on the spatial
matrix:

```mermaid
graph TD
    Cursor["Spin-Head Cursor"]
    Lineage["Var Identifier: 'lineage'"]
    Counter["Var Identifier: 'counter'"]
    Root["Root Manifold Node"]
    Isaac["Person: 'Isaac'"]
    Value42["42.0"]

    Cursor -->|"+d.vars"| Lineage
    Lineage -->|"+d.vars"| Counter
    Lineage -->|"+d.values"| Root
    Root -->|"+d.child"| Isaac
    Counter -->|"+d.values"| Value42
```

- **Identifier Axis (`d.vars`)**: A linear rank of cells posward from the cursor holding variable
  name strings.
- **Storage Axis (`d.values`)**: Orthogonal links from each name cell pointing to its actual bound
  value.
- **Complex Data Containment**: The cell anchored along `+d.values` is not restricted to scalars; it
  may be the entry root of an arbitrarily deep multidimensional zzstructure (such as a tree, cyclic
  graph, or compiler AST).

______________________________________________________________________

## 5. Reconciliation with the Unified Store/Slice

§2's `Cell` was written against `apps/zigzag`'s `Cell` as it stood: an `int64_t` id, a
`std::unordered_map` of links, a `std::variant` payload and a `std::shared_ptr` for entanglement.
[`store-slice-convergence.md`](store-slice-convergence.md) replaces all four. That note's §13 works
through what survives; this section records the outcome for whoever implements Vortex, because the
reference engine above is now describing a cell that will not exist.

**The model survives; the encoding of it does not.** Four changes are load-bearing.

### 5.1 There is no Cell 0: zero is absence, and the origin is minted

`noCell == 0` (convergence R5). A `CellRef` **is** an index into the ops spool, and index 0 is the
state-zero slot — there is no operation there to be a cell, so zero cannot name one. The origin is a
genesis cell called `home`, at a real address; VQL's `##` resolves to it. **§2 has been corrected
throughout: there is no Cell 0, nothing is pre-seeded at zero, and no dimension can link at it.**

`kNoLink` goes with that, and not by being renamed. Absence *is* `0`, so the marker has nothing to
mark — `constexpr cell_id kNoLink = 0` is kept only as a name for the reader, and a link comparison
against it is a comparison against zero.

**`target == -2` goes the same way and becomes `0`.** Isolation used to need a sentinel precisely
because zero was an addressable cell; now that it is the absence of one, "link this at nothing" and
"link this at cell zero" are the same instruction and `link(cell, dim, dir, 0)` says so. That is
exactly what the built `Store::setLink(..., noCell)` does, so the reference implementation and the
implementation agree rather than being two spellings of one idea.

`target == -1` is the one sentinel left, and it is still on the way out for the reason the ops
encoding already found from the other direction: `StructureVerb` distinguishes `MakeCell` from
`SetLink` in a flags byte rather than by a magic value in the target field. `link` stays one
primitive with a branch on what it was asked to do; the branch wants to be a verb rather than an
integer. The single-primitive invariant is about there being one primitive, not about how its
argument is spelled.

### 5.2 Entanglement is deleted. Identity sharing is a `d.clone` rank

A `std::shared_ptr<CellValue>` shared between cells is a fact about one process's heap. It has no
name in hypertime, nothing to publish, and no state to scrub back to — and two cells holding one
pointer is not something a manifold folded from operations can express at all. Two cells showing the
same content should do so because they **address the same span**, a claim anyone holding the address
can check.

Zigzag already had the mechanism: **a clone holds no content of its own and reads its master's.**
`Manifold::cloneMaster()` walks `d.clone` *negward* until nothing precedes, and that cell — the
head, the master — is where content lives. Every other cell on the rank is a view of it.

**The head's primacy is the whole design, and it is what makes one operation change many cells.**
Because every member resolves *through* the head rather than holding a copy:

- A `set()` on any member is one operation recorded against the head. The group has one history
  instead of N, and every prior value stays addressable — which a shared payload destroys by
  construction, since overwriting a pointee leaves nothing to scrub back to.
- **Linking a new cell negward of the current head makes it the new head, and every cell on the rank
  instantly reads the new content.** One link operation, no copying, no traversal of the members, no
  notification: the members were never holding the old value, they were resolving to whoever was
  negward-most. Entanglement needed a pointer pool and a fusion rule to approximate this; a rank
  gets it from the direction of a walk.
- Because that link is an ordinary `SetLink`, it is a point in hypertime like any other edit. Scrub
  behind it and the old head is the head again — so "what did this group say last Tuesday" is a
  question with an answer.

`handle_unentangle_cleanup`'s copy-back-and-maybe-reshare goes with the pointer, and so does the
fusion logic that had to decide which of two pools won. Leaving a rank is unlinking; the cell keeps
whatever content it has of its own, which for a clone is none.

The cost is that identity sharing stops being symmetric, and should: taking the head out of a group
is not the same operation as taking a member out, because the head is not a peer. VQL §4.6's
"payload authority follows argument order" is what names the head — the leftmost operand.

### 5.3 `value()`'s write branch is one operation on a persistent cell

§2's write patches a `std::string` in place. A persistent cell's content is a run of `PrimediaSpan`s
into an append-only permascroll; there is nothing to patch. `value(cell, 0, -1, v)` appends `v` and
records an operation naming the new span, so the old value stays addressable.

The offset/length form is **one** operation, not the two an earlier draft of this section predicted:
`StructureVerb::Splice` replaces a range of a cell's own content, keeping the addresses of the text
either side of the edit — which is what U3 in the convergence note is about, and what makes an edit
an edit rather than a replacement. An `ArenaManifold` cell (convergence R8) owns its bytes and keeps
the literal in-place behaviour §2 describes; a persistent cell records a splice and gets the same
result.

**And the read branch is where a persistent cell does better than §2's sketch.** A slice does not
have to copy characters into an ephemeral cell at all: a cell's content is already a run of spans,
so a slice is a *sub-run* of those same addresses. The ephemeral cell holds no bytes, only the spans
— which is why reading part of a cell is a transclusion rather than a copy, and why two readers of
the same slice hold the same addresses rather than two equal strings.

### 5.4 The links map becomes a compacting CSR run

`std::unordered_map<cell_id, LinkSlot>` per cell was measured at 467 bytes per cell against 108 for
a compressed-sparse-row run of `{dim, pos, neg}` triples, and it cannot answer "which dimensions
does this cell link on" at all without a second index — where the run answers it by being read
sideways.

CSR supports arbitrary link mutation, not merely appends: a run is rewritten in place while it has
spare capacity and relocated to the end of the arena when it outgrows one. What it does not support
unaided is a process that never ends. A replay has a bounded number of link edits; a Vortex program
has none, so a loop that relinks one cell a million times leaves a million dead entries behind.

**The compaction pass is already specified — it is the GC.** VQL §5's reachability sweep walks every
live cell; rebuilding the arena tight from the surviving runs in that same traversal costs nothing
extra, because the marking is the walk. This also gives `promote()` (convergence R8) its definition:
promoting an `ArenaManifold` into a `Manifold` is that same compaction, writing operations as it
goes.

### 5.5 What this buys the runtime, unasked

Two of §1's own requirements stop needing their own machinery:

- **Eager eviction** asks for $\sum_{\text{dim}}$ over a cell's link slots. A CSR cell carries
  `linkCount`, which *is* that sum, maintained. The predicate is a field read.
- **The Root Set** — "Origin Cell (0), the active cursor scheduler rank, and global system dimension
  anchors" — is `home`, the `d.cursors` rank, and the `d.dims` rank hanging off `home`. The third
  part had no representation before; convergence R12 gives it one, because a dimension is a cell and
  the dimensions are a rank like any other. §5.6 adds a fourth, `d.pinning-cursors`.

### 5.6 Pinning: a cursor is how a subgraph outlives the query that built it

Reachability collection gives a cell exactly two lifetimes — as long as the query holding it, or
forever if the origin holds it. Neither suits a memoisation table, which wants to outlive a query
and die with the process.

The Root Set supplies the third. A subgraph that nothing links to the origin, held up by **a cursor
of its own attached to its head cell**, lives as long as that cursor and no longer.

That cursor sits on **`d.pinning-cursors`**, a fourth Root Set rank off `home`, and deliberately not
on `d.cursors`. The two ranks say different things about the same kind of cell: `d.cursors` is what
the scheduler runs, `d.pinning-cursors` is what holds memory up. Keeping them apart is what stops a
pinned cache from appearing in VQL's `^` as an idle thread, and it costs one more entry on `d.dims`
— a rank being a rank, under convergence R12.

A pin is named exactly as a scheduler cursor is: by a cell on its own `d.name` rank rather than by
its payload. A pinned structure is therefore found and dropped by name rather than by search, using
the same predicate that finds a named thread, and the pin's own content stays free for whatever it
wants to say about itself.

Three properties fall out, and they are why this is worth naming:

- **Release is atomic.** The pin being the only inbound path means severing it makes the entire
  island unreachable in one `link(..., 0)`. Eager eviction then does the rest — no traversal, no
  per-cell bookkeeping, and no partial survival.
- **Non-persistence is enforced, not promised.** The island's cells are ephemeral (convergence R8),
  and the fold refuses a link whose target is ephemeral, so a pinned island cannot be written into
  an operations spool even by a caller trying to.
- **Two lifetimes for one mechanism.** Breaking the pin's link to its head drops the island and
  keeps the pin, which is a flush. Breaking the pin off `d.pinning-cursors` makes the pin
  unreachable as well and takes the island with it, which is a retirement. Neither needs machinery
  the other does not already have.

The cursor shape is not ceremonial: a cursor carries `d.name` for identity and `d.vars`/`d.values`
for scope (§4), and the scope is exactly where a pinned structure's own configuration belongs — a
cache's capacity, eviction policy and counters, reachable off the pin once its name has found it. A
pin that later wanted to do work in the background is already the right kind of cell, and would only
need linking onto `d.cursors` as well.

VQL §7.5 applies this to `d.cache`, which is the case that motivated it. The mechanism is general:
any scratch structure wanting session lifetime gets a pin, and dropping it is one break.

And one thing gets harder: `constexpr cell_id d_grab = 1` and its neighbours cannot survive, because
a dimension is a minted cell rather than a chosen number. The genesis sequence mints the system
dimensions off `home` in a fixed order, so their addresses are deterministic without being magic
constants, and code reaches them through named accessors.

______________________________________________________________________

## 6. Vortex-Native Memoization Library: Pinned Islands along `d.cache`

Memoization in Vortex is neither an ad-hoc C++ hash map nor a hardcoded compiler optimization.
Consistent with the hyperstructural runtime model, **memoization is implemented as a Vortex library
written in Vortex**, composed entirely from the fundamental zzstructure primitives: `link`, `value`,
the `d.pinning-cursors` root rank, and the cache dimension `d.cache`.

### 6.1 Pinned Island Topology

A memoized operation maintains its state on an **ephemeral island** detached from the primary
document tree and anchored to the Root Set solely via a dedicated cursor:

```mermaid
graph TD
    Home["home (Origin)"]
    Home -->|"+d.pinning-cursors"| PinCursor["Pin Cursor: 'memoize:fib'"]
    PinCursor -->|"+d.name"| NameCell["'memoize:fib'"]

    PinCursor -->|"+d.cache"| Entry1["Cache Entry 1"]
    Entry1 -->|"+d.cache"| Entry2["Cache Entry 2"]

    Entry1 -->|"+d.grab"| InArg1["In Arg: 10"]
    Entry1 -->|"-d.grab"| OutRes1["Out Result: 55"]

    Entry2 -->|"+d.grab"| InArg2["In Arg: 9"]
    Entry2 -->|"-d.grab"| OutRes2["Out Result: 34"]
```

- **Root Set Anchoring (`d.pinning-cursors`)**: The cache island's root is a pinning cursor linked
  to `home` along `+d.pinning-cursors`. It is named along `+d.name` (e.g. `"memoize:<op_name>"`).
  Because it sits on `d.pinning-cursors` rather than `d.cursors`, the process scheduler never
  schedules it as an execution thread, yet the reachability GC preserves the island.
- **Cache Ranks (`d.cache`)**: Cache entries form a sequential rank extending posward along
  `+d.cache` from the pinning cursor.
- **Dual-Wing Entry Keys & Values**: Each entry node mirrors the dual-wing calling convention:
  - Posward along `+d.grab`: points to the input argument tuple (chained on `+d.step`).
  - Negward along `-d.grab`: points to the memoized output result(s) (chained on `+d.step`).

### 6.2 Opt-In Memoization Protocol

Memoization is opt-in twice over: a caller must ask for it, and the opcode's row in
`vortex/opcode_table.hpp` must allow it. `OpcodeInfo::memoizable` is **false by default**. A row
opts in only when its result and every effect are a function of the recorded input values: the pure
arithmetic, comparison, boolean, scalar/string and numeric-kind rows. Control transfer, structural
mutation, cell identity, host state, streams, cursors, choices, frames, guards and VQL scalar leaves
stay false. There is no second eligibility predicate in the VM; the row is the whole rule, and
`opcode_tables_agree_test.cpp` checks every row against the reviewed allowlist.

`VortexVM::enableMemoization` returns `std::expected<VortexVM *, std::string>` and refuses an
unknown opcode cell or an ineligible row by name, without changing VM state and before creating the
cache pin. This closes the old permissive default, under which a memo hit could skip a `Jump`, an
output-less `New`, a `Linked`, a `Unify` or a `FieldSet` and lose the control, state or identity
effect.

A function opts in through `std:memoize` (§7.2), whose table has the shape of §6.1 with its entries
on the table's cell, so the memory goes when the function does. An operation opts in through a
standardized wrapper:

1. **Cache Lookup**: When the operation is invoked with input operands $I_1, I_2, \dots$:
   - The wrapper resolves the pin cursor via its name on `d.pinning-cursors`.
   - It iterates posward along `+d.cache` from the pin cursor.
   - For each entry, it compares the incoming inputs against the entry's `+d.grab` operands.
1. **Cache Hit**:
   - If an entry matches, its memoized outputs on `-d.grab` are linked directly to the caller's
     destination targets.
   - If LRU ordering is active, the matched entry is spliced to the head of `+d.cache` directly
     adjacent to the pin cursor.
   - Opcode execution, parameter preprocessing, and postprocessing are completely bypassed.
1. **Cache Miss**:
   - If no entry matches, the operation executes normally (preconditions $\to$ preprocessing $\to$
     opcode $\to$ postprocessing $\to$ postconditions).
   - A fresh ephemeral cell is minted as the new cache entry.
   - The input arguments are linked along `+d.grab` and the resulting outputs along `-d.grab`.
   - The entry is linked posward of the pin cursor on `+d.cache` (`link(pin, d.cache, +1, entry)`).

### 6.3 Lifecycle: Eviction, Atomic Flush, and Retirement

Because the entire memoization island is governed by the single-primitive invariant, cache lifecycle
operations are remarkably compact:

- **Atomic Flush**: Breaking the link between the pin cursor and the cache head:

  ```text
  link(pin_cursor, d.cache, +1, 0)
  ```

  severs the only path connecting the cache entries to the Root Set. The entire entry rank becomes
  immediately unreachable and is reclaimed by topological GC in a single sweep. The pin cursor
  itself remains alive on `d.pinning-cursors`, ready to accept new entries.

- **Retirement**: To destroy the cache and its cursor permanently:

  ```text
  link(home, d.pinning-cursors, +1, 0)  // or isolating the specific pin
  ```

  reclaims both the cursor and the island.

- **Bounded Capacity (LRU Trimming)**: When the rank length on `+d.cache` exceeds the configured
  capacity, the tail entry is unlinked:

  ```text
  link(tail_prev, d.cache, +1, 0)
  ```

  The unlinked tail and all cells anchored solely to it are reclaimed automatically.

______________________________________________________________________

## 7. Vortex Standard Library Architecture (Written in Vortex)

Vortex does not treat the standard library as an external binary blob or runtime foreign-function
interface (FFI). True to Ted Nelson's vision of universal spatial representation, **the Vortex
Standard Library is written entirely in Vortex and exists as living zzstructures within the
manifold**. Standard functions, combinators, and modules are ordinary cells linked along system
dimensions.

### 7.1 Spatial Module Topology: `d.stdlib` and Symbol Resolution

At manifold bootstrap (system genesis), the runtime mints a system dimension **`d.stdlib`** anchored
to `home`. The standard library lives as a rank of module cells branching posward along `+d.stdlib`:

```mermaid
graph TD
    Home["home (Origin)"]
    Home -->|"+d.stdlib"| ModContract["Module: 'std:contract'"]
    ModContract -->|"+d.stdlib"| ModPipeline["Module: 'std:pipeline'"]
    ModPipeline -->|"+d.stdlib"| ModFunctional["Module: 'std:functional'"]
    ModFunctional -->|"+d.stdlib"| ModMath["Module: 'std:math'"]
    ModMath -->|"+d.stdlib"| ModString["Module: 'std:string'"]

    ModMath -->|"+d.vars"| FnAbs["Symbol: 'abs'"]
    FnAbs -->|"+d.vars"| FnMax["Symbol: 'max'"]
    FnAbs -->|"+d.values"| OpAbs["Opcode Stream: #ABS"]
```

- **Module Anchoring**: Each module is a cell along the `d.stdlib` rank identified by its module
  path string (`"std:contract"`, `"std:math"`).
- **Symbol Export**: Within a module, exported symbols extend posward along `+d.vars`, with their
  entry opcodes or function pipelines anchored along `+d.values` (conforming to §4's associative
  scope topology).
- **Spatial Resolution (`import`)**: Resolving an imported symbol (`import("std:math/abs")`) walks
  `home/d.stdlib[./d.name = "std:math"]/d.vars[./d.name = "abs"]/d.values`. The returned cell is the
  entry opcode of that routine, ready to be linked into any caller's instruction rank (`+d.spin`) or
  call target.

### 7.2 Standard Library Modules

The core modules are the rows of `kInstallerModules` (`vortex_stdlib.cpp`). Their routines are
Vortex code, written with `RoutineAssembler`: an entry is a frame, or a closure descriptor when an
argument may be left out, so any language calls one as it calls its own procedure and a routine may
call itself. `std:collections` was removed: its exports ran and never answered. The modules this
section specifies:

1. **`std:contract`**: Supplies reusable assertion and invariant templates for `-d.contract`
   (preconditions) and `+d.contract` (postconditions). Exports `require_positive`,
   `require_non_negative`, and `require_non_empty`.

   A program puts the same conditions on a function of its own with `requires(rule, message, fn)`,
   `ensures(rule, message, fn)` and `ensures_of(rule, message, fn)`. Each answers a function called
   as `fn` is. `requires` asks `rule` of the arguments before the call, `ensures` asks it of the
   answer, and `ensures_of` of the answer followed by the arguments; the run stops with `message`
   when it answers false. `check(rule, message, value)` answers `value` when the rule holds of it.

1. **`std:pipeline`**: Standard parameter preprocessors and postprocessors for `+d.spin` pipelines.
   Exports `trim`, `to_lower`, and `to_upper`.

   For a function: `before(position, stage, fn)` passes the argument at `position` (from 1) through
   the function `stage` first, `after(stage, fn)` passes the answer through it, and
   `through(stages, value)` passes one value through a list of functions.

1. **`std:memoize`**: §6 for a function. `memoize(fn)` answers a function that keeps the answers of
   its last 100 calls. `table(most)` makes a table of another size, `memoize_in(table, fn)` uses it,
   `size(table)` counts its answers and `forget(table)` drops them. The arguments of two calls are
   the same when Prolog's standard order calls them equal, so `1`, `1.0` and `"1"` differ;
   `memoize_by(rule, table, fn)` takes any compare rule instead. A key is content and never which
   cell holds it, so memoize only a function whose answer depends on the values it is given. The
   table is searched from the answer used last, about 20 instructions for each entry passed, so it
   pays for a function that does a good deal more than that.

   A wrapped function takes up to eight arguments, each one value, and answers one value; the run
   stops with a message where the function answers a list. Wrappers nest, since each answers a
   function. They work wherever a language can pass a function of its own: VQL and VLACE today.

1. **`std:functional`**: Higher-order combinators over ranks. A rank is named by its first cell, and
   an empty rank by no cell. A function argument is a closure or a descriptor:

   - `map(rank, dim, resultDim, fn)`, `filter(rank, dim, resultDim, pred)`: a new rank along
     `resultDim`, of `fn`'s answers or of the values `pred` keeps.
   - `fold(rank, dim, initial, fn)`: reduces the rank to one value.
   - `zip(rankA, rankB, dimA, dimB, resultDim)`: walks two ranks together, a pair per step.

1. **`std:list`**: The same work over a list as the languages pass one, a stream of values: `range`,
   `length`, `reverse`, `take`, `drop`, `nth`, `map`, `filter` and `fold`. Each takes a fixed number
   of arguments, so every language can import it.

   `sort(rule, list)`, `unique(rule, list)`, `max(rule, list)` and `min(rule, list)` put values in
   the order of a **compare rule**: a function of two values that answers a number below zero, zero
   or above zero. A language with an order of its own supplies it as such a function
   (`std:logic/compare` for Prolog, `std:vql/compare` for VQL), and a program may pass its own; the
   VM and the sort know none of them. `sort` keeps values the rule calls equal in the order they
   came.

1. **`std:vql`**: `compare`, VQL's compare rule.

1. **`std:shape`**: Shapes and paths. A shape says which links a cell has and what they lead to; it
   is a value, a cell whose rules are cells on `d.vortex.*` dimensions (`shape_cells.hpp`). VQL
   writes `{ +d.tag: "red" }` and another language calls `has_value("d.tag", "red")`: the cells are
   the same, so each uses a shape the other made. A dimension is written as VQL writes it, its name
   with `+` (which may be left out), `-` or `~` before it, or is the dimension's own cell, or a path
   of one step along it, which says the way too. Every routine takes a fixed number of arguments.

   | Routine                                                 | What it answers                                                       | In VQL                    |
   | ------------------------------------------------------- | --------------------------------------------------------------------- | ------------------------- |
   | `has(dim)`                                              | the shape of a cell with that link                                    | `{ +d.x }`                |
   | `has_value(dim, value)`                                 | ... that leads to this value, to a cell of this shape or by this path | `{ +d.x: v }`             |
   | `lacks(dim)`                                            | the shape of a cell with no such link either way                      | `{ !d.x }`                |
   | `fallback(dim, value)`                                  | a link that `apply` makes only where there is none                    | `{ +d.x ?: v }`           |
   | `pivot(dim, dim)`                                       | in a view, the first dimension goes along the second                  | `{ d.x <=> d.y }`         |
   | `computed(dim, function)`                               | in a view, a step there answers the function of the cell              | `{ +d.x := f }`           |
   | `constant(dim, value)`                                  | ... or this value                                                     | `{ +d.x := 3 }`           |
   | `combine(shape, shape)`                                 | the shape with the rules of both, in order                            | `{ $a, $b }`              |
   | `wildcard("*")`, `wildcard("!*")`                       | the shape that keeps any link, or that allows none                    | `{ * }`, `{ !* }`         |
   | `open(shape)`, `exact(shape)`                           | the shape with any other link kept, or with none allowed              | `{ *, $s }`, `{ !*, $s }` |
   | `dimension(dim)`                                        | the dimension's own cell                                              |                           |
   | `step(dim)`                                             | a path of one step                                                    | `/+d.x`                   |
   | `step_at(dim, place)`, `step_between(dim, first, last)` | ... cut down to one or some of its cells, from 0 (VQL writes from 1)  | `/+d.x[2]`, `/+d.x[2, 3]` |
   | `join(path, path)`                                      | the path of the steps of both; a dimension is one step                | `/+d.x/+d.y`              |
   | `holds(cell, shape)`                                    | whether the cell has the shape                                        | `[$s]`                    |
   | `select(cells, shape)`                                  | those of the cells that have it                                       | `$cells[$s]`              |
   | `first(cell, shape, dim)`                               | the first cell after it along `dim` that has it                       |                           |
   | `apply(cells, shape)`                                   | the cells, given the links the shape names                            | `apply_shape`             |
   | `project(cells, shape)`                                 | copies of the cells with the links the shape keeps                    | `project`                 |
   | `reach(cells, path)`                                    | the cells the path, or one step of a dimension, leads to from them    | `$cells/$p`               |
   | `view(cell, shape)`                                     | the cell seen through the shape                                       | `$c{ ... }`               |
   | `source(cell)`                                          | the cell a view is over, through any others; another cell is itself   |                           |

   A shape or path never changes once made: `combine` and `join` copy what they are given. What a
   shape says of a cell is decided by the opcodes `ShapeHolds`, `ApplyShape`, `ShapeProject` and
   `ApplyPath`, which the library calls and does not repeat. An opcode that names no ceilings of its
   own is held to the VM's (`VortexVM::setShapeLimits`, from the settings `vortex.shape.max_rules`,
   `vortex.shape.max_depth` and `vortex.path.max_steps`).

   A shape and a path are passed on whole by every language, and so is a cell with its links. Vicon,
   VLACE and VPL keep a value in a cell of their own; one that is a copy of what a call answered
   names that cell on `+d.vortex.origin`, by a reference (`origin.hpp`), and a call gets the cell
   named and not the copy. So `d := apply(c, s)` followed by `reach(d, p)` finds what `s` added, in
   a variable, a parameter, an element of an array or a list alike. A name that is given another
   value, or a value computed from it (`d + 0`), stands for no cell but its own; so does a copy
   whose original has been given another value since. In VLACE, import `apply` with the signature
   `"_ _ -> _"`, which answers the cell and not a list. A call of a Vicon or Vprolog routine that
   collects every answer undoes what the routine did, and makes the cells it answers again with
   their links; what it changed about a cell that was there before, such as `apply(c, s)` of its
   parameter `c`, stays undone.

   **Views.** `view(c, s)` answers a cell of its own that holds the value of `c`, and names `c` and
   `s` on `+d.vortex.view` and `+d.vortex.of` (`view_cells.hpp`). It gives `c` no link and copies
   none, so a later change of `c` shows in it. A step from a view asks its shape first:

   - A pivot, `d.x <=> d.y`, goes along `d.y` when asked for `d.x`, the way it was asked. It is one
     way: `d.y` itself is seen only when a rule shows it.
   - A computed rule, `+d.x := f`, calls `f` with the cell the view is over at each step, and
     nothing is kept. An `f` that answers nothing gives no cell, and one that answers twice is
     refused. `f` may be a function of any language.
   - `+d.x ?: v` shows the link of the cell, or a fresh copy of `v` where it has none.
   - `+d.x` shows a link and `!d.x` hides one, either way. The last rule about a dimension decides,
     so `+d.x` after a pivot or a function of `d.x` shows the cell's own link again. A shape with
     either of the two, or with a default, hides every dimension it does not name, unless `*` keeps
     them. `+d.x: v` is refused, as a view writes nothing.

   The cells a step reaches are seen through the same shape, but for a computed value and a default,
   which are no part of what the view is over. A view over a view asks both. `reach`, `first`,
   `select`, `holds` and `along`, VQL's paths, VLACE's `linked` and VAgent's `cells"..."` all step
   so; VPL's own axis verbs do not, so VPL uses `reach`. `holds` and `select` cannot say of a view
   what `*`, `!*` or the empty shape ask, which other links it has, and refuse them by name. VQL's
   writes and VLACE's `setLink` go to the cell below, along the dimension a pivot leads to, and
   `setLink` links to the cell below one that was reached; a write to a computed or a hidden
   dimension is refused. `apply` and `project` work on a cell's own links, of which a view has none,
   so they refuse one by name: they are given `source(v)`. The edits of `std:zigzag` act on the cell
   they are given, whichever it is. A view that a call answers may outlive what the call made: it
   takes the cell it is over with it, links and all. These steps are frames (`shape_frames.hpp`)
   that the library installs and that a compiler puts into its own program, so there is one text of
   them.

   A mask does not count what a cell carries for others' sake: the link of a logic variable bound to
   it, and a copy's to its original. So `{!*}` is true of a cell only a Vprolog variable names, and
   a closed `apply` leaves the variable bound.

   **Literals.** The other five languages write a shape in braces and a dimension by its name, as
   VQL does. A literal is calls of this library, which the parser puts there, so it needs no import
   and makes the cells VQL makes:

   | Language | A shape                               | What stands between rules |
   | -------- | ------------------------------------- | ------------------------- |
   | Vicon    | `holds(c, { +d.step: 2, !d.tag })`    | `,`                       |
   | Vprolog  | `holds(C, { +d.step: 2, !d.tag }, Y)` | `,`                       |
   | VLACE    | `holds c { +d.step: 2, !d.tag }`      | `,`                       |
   | VPL      | `holds[c; { +d.step: 2; !d.tag }]`    | `;`, as `,` is catenate   |
   | VAgent   | `holds(c, { +d.step: 2, !d.tag })`    | `,`                       |

   The rules are `+d.x`, `-d.x` and `~d.x` (a link that way, or either way), `!d.x` (no link), `*`
   and `!*`, `+d.x: v` (a link to a value, a shape or a path's end) and `+d.x ?: v` (what `apply`
   links where there is nothing). An expression that is no rule is a shape whose rules are added, so
   `{ s, !d.tag }` extends `s`. `{!*}` is the empty shape. `d.x <=> d.y` is a pivot and `+d.x := f`
   a computed dimension. They are for a view: elsewhere a pivot is refused, and a computed rule
   stands for `+d.x: v` with what `f` answers of the cell, so `holds` compares it and `apply` links
   it. In the shape of a neighbour, `f` is asked of the neighbour. What follows `:=` is a function
   of the cell, or a literal value:

   | Language | A view, with `total` a function of the program                   |
   | -------- | ---------------------------------------------------------------- |
   | VQL      | `$t{ d.1 <=> d.priority, +d.total := ./+d.spent/value() + 1 }`   |
   | Vicon    | `view(t, { d.1 <=> d.priority, +d.total := total })`             |
   | Vprolog  | `view(T, { d.1 <=> d.priority, +d.total := total }, V)`          |
   | VLACE    | `view t { d.1 <=> d.priority, +d.total := fn c => total c + 1 }` |
   | VPL      | `view[t; { d.1 <=> d.priority; +d.total := {1 + total ⍵} }]`     |
   | VAgent   | `view(t, { d.1 <=> d.priority, +d.total := total })`             |

   Outside braces `d.x`, and `+d.x`, is the dimension's own cell. `-d.x` and `~d.x` are a path of
   one step, which holds that cell and the way along it, so `reach(c, -d.x)` and `join` take them as
   they are and each routine above takes them as a dimension. The other way round, `reach` and
   `join` take a dimension for the path of one step along it: `reach(c, d.x)`. The name follows `d.`
   directly, and a sign the `d`. Only in VAgent is `d` itself reserved; elsewhere a variable may
   still be called that. `shape_literal.hpp` reads the rules for all five, and each language's own
   document says where its grammar meets them.

   VQL writes out the rules of a shape it saw being made. Any other, such as one the library or
   another language made, is tested by its cells when the query runs: `[$s]`, `[f(x)]` and the
   predicate of `any`, `all` and `none` take either. `{ $a, $b }` needs shapes VQL saw made, and a
   function that a VQL module exports cannot write `{ ... }` in its body; `combine` and `has_value`
   serve there.

   A shape, path or view stored under the older `d.vql.*` names is not read: a shape or a path is
   refused by name where it is used, and has to be made again.

1. **`std:zigzag`**: Edits of the cells themselves: `step`, `insert`, `unlink`, `link`, `delete`,
   `clone_to_chain` and `duplicate`.

1. **`std:math`**: Pure mathematical functions: `abs`, `min`, `max`, `clamp`, `add`, `sub`, `mul`,
   `div`, `mod`, and `neg`.

1. **`std:string`**: Text processing over `value()` splices: `to_upper`, `to_lower`, `trim`, and
   `clean`.

### 7.3 Metacircular Execution & Compilation into the Manifold

Because all Vortex instructions, call wings, contracts, and parameter pipelines are ordinary cells,
the standard library requires no separate bytecode interpreter or binary loader. A standard library
module is constructed directly via the single-primitive invariant (`link` and `value`) inside an
`ArenaManifold`. Once assembled, it can be executed immediately by the Spin-Head VM, transcluded
into user programs, or persisted to an operations spool via `promote()`.

______________________________________________________________________

## 8. Vlog Vortex Extension & `std:logic` Module

Vlog (§1, [vlog-logic-extension.md](vlog-logic-extension.md)) provides full first-order logic
programming — unification, rational trees, choice points, backtracking, cut, and SLD resolution — as
a pure program over Vortex's single-primitive invariant (`link` and `value`). It introduces zero new
heaps, trails, or binding environments: variable bindings are `d.clone` rank splices, choice points
are `ArenaManifold::Mark` high-water marks, and backtracking is an $O(1)$ `arena.release(mark)`
truncation and trail replay.

### 8.1 System Dimension: `d.clause`

During system genesis (`VortexCore::initGenesis()`), the runtime mints **`d.clause`** on the
`d.dims` rank. Predicates are cells along a module or workspace rank; each predicate's clauses
extend posward along `+d.clause`:

```mermaid
graph TD
    Pred["Predicate: 'append/3'"]
    C1["Clause 1: append([], L, L)"]
    C2["Clause 2: append([H|T], L, [H|R]) :- append(T, L, R)"]
    Pred -->|"+d.clause"| C1
    C1 -->|"+d.clause"| C2
    C1 -->|"+d.grab"| H1["Head: append([], L, L)"]
    C2 -->|"+d.grab"| H2["Head: append([H|T], L, [H|R])"]
    C2 -->|"+d.spin"| B2["Body: append(T, L, R)"]
```

- **Head**: The clause head hangs posward on `+d.grab` from the clause cell.
- **Body**: Body goals form an instruction stream posward along `+d.spin` (Vortex's standard process
  axis).
- **Logical Update View**: Clause traversal walks `+d.clause`. Since operations are append-only,
  asserting or retracting clauses leaves prior microversions undisturbed.

### 8.2 Logic VM Opcodes

VortexVM incorporates eight dedicated logic opcodes implementing the Vlog instruction set:

1. **`#UNIFY` (`OpcodeKind::Unify`)**: Unifies two cells or terms bound to its input wing. Numbers
   compare by canonical 64-bit bits (R6); atoms compare by content; unbound variables bind via one
   `d.clone` link (`splice`); compound terms unify recursively over `+d.grab` and `+d.step`. Writes
   a boolean (`true`/`false`) to its output wing.
1. **`#MAKE_VAR` (`OpcodeKind::MakeVar`)**: Mints a fresh unbound variable cell onto the `d.vars`
   rank.
1. **`#IS_VAR` (`OpcodeKind::IsVar`)**: Answers whether the input cell is an unbound variable
   (membership on `d.vars` and empty content/value).
1. **`#MAKE_TERM` (`OpcodeKind::MakeTerm`)**: Constructs a compound term cell with functor and
   arguments chained along `+d.grab` and `+d.step`. Clones repeated or pre-linked variables along
   `d.clone` to prevent spatial link collisions.
1. **`#DEREF` (`OpcodeKind::Deref`)**: Answers what the input cell stands for: the clone master
   along `-d.clone`, or the cell that one was copied from (`origin.hpp`, `std:shape` in §7.2).
1. **`#CHOICE` (`OpcodeKind::Choice`)**: Takes an arena snapshot (`mark()`) and pushes a choice
   point frame recording the alternative target opcode.
1. **`#FAIL` (`OpcodeKind::Fail`)**: Triggers immediate backtracking to the most recent choice
   point, restoring the arena via `release(mark)`.
1. **`#CUT` (`OpcodeKind::Cut`)**: Prunes choice points down to the recorded barrier depth without
   undoing bindings made under them.

Beside the eight logic opcodes, `#SAMECELL` (`OpcodeKind::SameCell`, appended after `Pow`) answers
cell identity, which `#UNIFY` cannot: it takes exactly two cell inputs and one output, and writes
`true` only when both resolve (through the VM's cell references, as `#UNIFY` does) to the same cell.
It never compares content, so two cells holding equal values are different. An input that holds no
cell makes the answer `false`, two absent inputs included; a wrong input count or a missing output
fails the step by name. Identity is the cell's source: a federation proxy, its source cell and the
proxies of that source in any other attached space (a pinned historical fold, say) are one cell,
resolved through `ArenaManifold::resolveSourceCell`, while a cell of another store with the same
index, or an ephemeral cell, is not. It is pure and reads no host state, so it may sit in a
parameter pipeline, but it is never memoised: a memo key is content, and identity is not.

### 8.3 `std:logic` Standard Library Module

The standard library exports the `std:logic` module off `d.stdlib`:

- **Primitives**: `std:logic/unify`, `std:logic/var`, `std:logic/is_var`, `std:logic/term`,
  `std:logic/deref`, `std:logic/choice`, `std:logic/fail`, `std:logic/cut`.
- **Built-in Predicates**:
  - `std:logic/equal`: `equal(X, X)`.
  - `std:logic/member`: `member(X, [X | _])`, `member(X, [_ | T]) :- member(X, T)`.
  - `std:logic/append`: `append([], L, L)`, `append([H|T], L, [H|R]) :- append(T, L, R)`. Fully
    reversible (concatenation and splitting).
  - `std:logic/length`: Computes and verifies list lengths.
- **Functions any language calls**:
  - `std:logic/compare`: Prolog's compare rule, the standard order of terms, answered as a number
    below zero, zero or above zero.
  - `std:logic/compare_keys` and `std:logic/compare_keys_down`: the same rule on the keys of two
    `Key-Value` pairs, and its reverse.
  - `std:term` holds what any language needs to make a term and take one apart, a constructor, a
    tuple and a list of another language included: `make(name, values)`, `name(term)`,
    `arity(term)`, `arg(n, term)` counted from 1, `args(term)`, `list(values)` and `items(list)`.
    Values and arguments cross as a stream, so each is the argument of any `std:list` routine.

The rest of Prolog's library is the module `std:prolog`: Prolog clauses
(`apps/common/xanadu/vprolog/library.cpp`) the Vprolog compiler publishes on a core the first time a
program names one of them, and a Vprolog module that uses them depends on it by its exact id. A
program's own predicate of a library name and arity answers the program's goals, and the library's
keeps answering the library's. What no clause can say is a goal the logic compiler emits
(`logic_compile_library.cpp`): `;`, `->`, `call/N`, `once/1`, `ignore/1`, `forall/2`, `findall/3`,
the type tests and the standard order. `write/1`, `print/1`, `writeln/1` and `nl/0` ask the host to
print (§3.4). `catch/3`, `throw/1`, `*->`, `halt`, reading, quoted and formatted printing, the
clause database, text and global variables are still refused by name.

- **SLD Resolution Engine**: `solveQuery` and `solveOnce` execute recursive depth-first search with
  chronological backtracking, rational tree support ($X = f(X)$), and variable freshening via
  `d.clone` ranks.

______________________________________________________________________

## 9. `std:xanadu` Standard Library Module

`std:xanadu` is the standard-library module for **direct xanadoc and slice manipulation** — creating
cells, linking along named dimensions, transcluding spans, following links bidirectionally, walking
ranks, and querying provenance. Like `std:logic` (§8.3), it is defined here, in the Vortex document,
because it is a **shared** Vortex package resolved off `d.stdlib` and callable from **every** front
end — [VQL](vql-query-language.md), [VPL](vpl-array-language.md),
[vicon](vicon-goal-directed-language.md), [vprolog](vlog-logic-extension.md), and
[vlace](vlace-functional-language.md) alike. It is not the property of any one language; a front end
imports it exactly as it imports `std:math` or `std:logic`. (vlace's note documents how *its* purity
discipline lowers onto this module — authoring in the arena, promotion as the one effect — but the
module itself is language-neutral.)

The module honours the single-primitive invariant (§1): every verb lowers to `link`/`value` over an
`ArenaManifold`, plus the one authoring effect `promote`. It introduces no new opcode and no new
system dimension; it composes the ones the manifold already has (`d.doc`, `d.version`, `d.clone`,
`d.link`, `d.dims`, and user-named dimensions via `ensureDimension`).

### 9.1 The shared Xanadu vocabulary and types

The data-model vocabulary is defined once (the convergence owns `VSpan`/`CellRef`/`Dir` semantics,
R5–R8/R12); this module names the **verb** vocabulary over it. A front end brings these types into
scope with its own `import "std:xanadu"` and maps them to its own type system:

- `CellRef` — a cell's identity (an ops-spool index, or an arena dense id carrying `ephemeralBit`).
- `DimRef` — a dimension, itself a cell on `d.dims` (R12).
- `VSpan` — a permascroll span: a **name** for permanent content, never bytes.
- `Link` — a Xanadu link with its two endsets.
- `Manifold` — a frozen replay product (read-only).
- `Arena` — a copy-on-write `ArenaManifold` view, where authoring happens.
- `Mark` — an arena high-water mark (a choice point / undo token).
- `GlobalSpan` — a published, globally addressable span.
- `Dir = Pos | Neg` — a dimensional direction.
- `DiffKind = Universal | Shared | Unique | Deleted` — Identity-Gold provenance classification.
- `Resolved a = Pending | Local a | Remote Handle` — the staging type for content whose bytes may
  live on the swarm (§9.2); addressing is pure, materializing bytes is an effect.

### 9.2 The module: addressing, authoring, and content resolution

Each verb cites the C++ symbol it lowers to. The effect column is stated language-neutrally —
**read-only** (reads a frozen `Manifold`), **arena** (builds in a CoW `Arena`, mints no persistent
op), or **effect** (promotes, or resolves content asynchronously) — and each front end maps it to
its own effect vocabulary (vlace's `IO`, VQL's non-transparency note, vicon's edge).

| name               | signature                                                             | effect                   | lowers to                                       |
| ------------------ | --------------------------------------------------------------------- | ------------------------ | ----------------------------------------------- |
| `rebuild_manifold` | `MicroversionId -> Manifold`                                          | read-only                | `Store::rebuildManifold` (frozen by value)      |
| `arena`            | `Manifold -> Arena`                                                   | read-only                | `ArenaManifold(const Manifold*)` CoW view       |
| `base`             | `Arena -> Manifold`                                                   | read-only                | the arena's base manifold                       |
| `home`             | `Manifold -> CellRef`                                                 | read-only                | `Manifold::home` (`d.doc`)                      |
| `cells`            | `Manifold -> List CellRef`                                            | read-only                | `Manifold::cells`                               |
| `dimensions`       | `Manifold -> List DimRef`                                             | read-only                | `Manifold::dimensions` (`d.dims`)               |
| `dimension_named`  | `String -> Manifold -> Option DimRef`                                 | read-only                | `Manifold::dimensionNamed`                      |
| `linked`           | `CellRef -> DimRef -> Dir -> Manifold -> Option CellRef`              | read-only, O(1)          | `Manifold::linked`                              |
| `clone_master`     | `CellRef -> DimRef -> Manifold -> Option CellRef`                     | read-only                | `Manifold::cloneMaster` (cycle-guarded)         |
| `content_of`       | `CellRef -> Manifold -> List VSpan`                                   | read-only                | `Manifold::contentOf` (addresses only)          |
| `history_of`       | `CellRef -> Manifold -> List OpIndex`                                 | read-only                | `Manifold::historyOf` (R7 chain)                |
| `cells_within`     | `CellRef -> Int -> Manifold -> List CellRef`                          | read-only                | `Manifold::cellsWithinRadius` (BFS, bounded)    |
| `occurrences`      | `VSpan -> Manifold -> Stream Extent`                                  | read-only, O(log N + K)  | `Spanfilade::occurrencesOf`                     |
| `follow`           | `VSpan -> Manifold -> Stream (Link, Endset)`                          | read-only                | `Spanfilade::occurrencesOf` + `Manifold::links` |
| `diff_versions`    | `List MicroversionId -> Stream (VSpan, DiffKind, Int)`                | read-only, paged         | `Store::diffVersions`                           |
| `globalise`        | `VSpan -> Manifold -> GlobalSpan`                                     | read-only                | `publication::globalise`                        |
| `make_text`        | `String -> Arena -> (CellRef, Arena)`                                 | arena                    | `ArenaManifold::makeCell(string_view)`          |
| `make_scalar`      | `Scalar -> Arena -> (CellRef, Arena)`                                 | arena                    | `ArenaManifold::makeScalarCell` (R6 bits)       |
| `make_dim`         | `String -> Arena -> (DimRef, Arena)`                                  | arena                    | `ArenaManifold::ensureDimension` (`d.dims`)     |
| `set_link`         | `CellRef -> DimRef -> Dir -> CellRef -> Arena -> Result Arena`        | arena                    | `ArenaManifold::link` (writes both ends)        |
| `splice_span`      | `CellRef -> List VSpan -> Arena -> Result Arena`                      | arena                    | `ArenaManifold::setContent` (transclude)        |
| `insert_in_rank`   | `CellRef -> CellRef -> DimRef -> Dir -> Arena -> Arena`               | arena                    | `ArenaManifold::insertIntoRank`                 |
| `build_list`       | `List CellRef -> DimRef -> Arena -> Arena`                            | arena                    | `VortexStdLib::createList`                      |
| `build_grid`       | `Int -> Int -> DimRef -> DimRef -> Arena -> (Grid, Arena)`            | arena                    | `VortexStdLib::createGrid`                      |
| `clone_to_chain`   | `CellRef -> CellRef -> Arena -> Arena`                                | arena                    | `VortexStdLib::zzCloneToChain`                  |
| `mark`             | `Arena -> (Mark, Arena)`                                              | arena                    | `ArenaManifold::mark`                           |
| `release`          | `Mark -> Arena -> Arena`                                              | arena                    | `ArenaManifold::release`                        |
| `walk`             | `CellRef -> DimRef -> Dir -> Int -> Manifold -> Stream CellRef`       | read-only, step-budgeted | `cell_views::RankView`                          |
| `resolve`          | `VSpan -> IO (Resolved Bytes)`                                        | effect                   | async `SpanReader` over `managed_torrent`       |
| `text_of`          | `CellRef -> Manifold -> Resolved String`                              | staged                   | `Manifold::textOf` behind `Resolved`            |
| `localise`         | `GlobalSpan -> IO (Option VSpan)`                                     | effect                   | `publication::localise`                         |
| `promote`          | `MicroversionId -> CellRef -> Arena -> IO (Result Overflow Promoted)` | effect                   | `promote(Store&, parent, arena, root, …)`       |
| `project_xanadoc`  | `MicroversionId -> Manifold`                                          | read-only                | `projectXanaduToZigzag(…, &provenance)`         |
| `store_to_slice`   | `Manifold -> Slice`                                                   | read-only                | `storeToSlice`                                  |

Three shapes the engine forces, each a correction a naive binding would get wrong:

- **`follow` does not lower to `Store::linksTouching`** — that is a linear `views::filter` over
  every link, $O(n)$. Bidirectional link following lowers to the Spanfilade's $O(\log N + K)$
  interval stabbing (`Spanfilade::occurrencesOf`), yielding a $K$-bounded stream.
- **`promote` returns `Result Overflow Promoted`, never a bare value** — the C++ returns `nullopt`
  on a `PromotionBudget` overflow or a bad root; the module surfaces that as a typed `Err`.
- **`promote` preserves `d.clone` sharing** — a promoted subgraph that transcludes shared spans
  emits them once and links both roots, so a transclusion stays $O(1)$ in new ops rather than
  copying the quoted content: absolute-transclusion-no-duplication restated as a promotion
  requirement.

**Content resolution is staged.** A `VSpan` is a permanent address; its bytes may live in another
store or on the swarm. A front end freely builds, passes, transcludes, and addresses `VSpan`s with
no effect — only `resolve`/`text_of` cross into bytes, and they return a `Resolved` so a missing
seeder is a `Pending` the UI can show as "fetching…", never a blocked thread. `SpanReader` runs off
the evaluation thread.

### 9.3 Layering: which layer owns which verb

The module is organised in three layers so a front end reuses rather than re-implements. This is the
reuse boundary the standard library exists to enforce:

- **C++ engine (reuse).** `zigzag::RankView` (`cell_views.hpp`, lazy and allocation-free over both
  `Manifold` and `ArenaManifold`); `ArenaManifold::link` (writes **both** reciprocal edges, as
  `applyStructure`'s `SetLink` does, so bidirectionality is an invariant not a convention);
  `insertIntoRank`, `cloneMaster`, `cellsWithinRadius`, `dimensions`; `promote`, `mark`, `release`.
- **Shared Vortex stdlib (this module, written in Vortex).** The authoring and query verbs above,
  and the batch constructors `build_list`/`build_grid`/`clone_to_chain` over
  `VortexStdLib::createList`/`createGrid`/`zzCloneToChain` — a true-orthogonal grid is
  `build_grid rows cols dRow dCol`, which asserts the N·M·2 reciprocal-link postcondition once,
  rather than a hand-rolled 1-D chain. A `Cursor` record (`{pos, across, down}` of two directed
  dimensions, with `move`/`rotate`/`reverse` as pure `step`s over `RankView`) is derived here, as
  are clone-member and within-radius queries.
- **Per-language surface.** Only notation sugar is a front end's own: vlace's `Arena` do-notation
  and lenses, VQL's path operators, VPL's glyphs. These *lower to* this module's verbs; they do not
  re-implement them. A per-element `link` loop in a front end is a layering violation to promote
  into `build_list`/`build_grid`.

The rule: **faithfulness is the cheapest derived code.** A cursor is Nelson's I-beam; a batch link
must still write both ends and carry provenance; and because the engine already enforces those, the
ergonomic layer is pure Vortex over primitives that exist.

______________________________________________________________________

## Appendix: Versioning and Change History

**The version means something from here on.** It had not: both this document and its companion sat
at "5.0.0 — Xanalogical Revision" through a dozen changes that moved primitives and retired
operators, because nobody was bumping it. The history below is reconstituted from the commits that
actually changed this file, so the numbering is a record rather than a decoration.

The rule, two components:

- **Major** — a change a conforming implementation could not ignore: a primitive gains, loses or
  changes meaning; an operator is retired; a default changes what an existing program does.
- **Minor** — everything else that is still a change to the specification: an addition that breaks
  nothing, a refinement, a clarification, a correction to prose in a normative section, punctuation.

Editorial changes that alter no normative text do not bump either component; they are not in the
table.

| version | commit    | date       | change                                                                                                                                                                                                                                                                                                                                                        |
| ------- | --------- | ---------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 1.0     | `846c0ed` | 2026-09-09 | Initial specification: the manifold-as-state model, the reference engine, and the dimension set.                                                                                                                                                                                                                                                              |
| 2.0     | `bd9b58b` | 2026-09-09 | Reworked around a real zzstructure `Cell`; `%` and `weave` become the creation vocabulary.                                                                                                                                                                                                                                                                    |
| 3.0     | `a7d36d8` | 2026-09-09 | `\\` traversal replaced; `%` batches; `fuse` renamed `entangle`.                                                                                                                                                                                                                                                                                              |
| 4.0     | `bca523d` | 2026-09-09 | `get_link`/`set_link` consolidated into the single `link` primitive branching on its target.                                                                                                                                                                                                                                                                  |
| 4.1     | `a6fffe4` | 2026-09-09 | `entangle_generator` added, for fanning one existing target out over a multi-cell context.                                                                                                                                                                                                                                                                    |
| 4.2     | `22b4aec` | 2026-09-09 | The generator's first pull returns the source itself, so a one-cell context needs no special case.                                                                                                                                                                                                                                                            |
| 4.3     | `c8864ee` | 2026-09-10 | §2's cell layout checked against the convergence's measured one; reconciliation material added.                                                                                                                                                                                                                                                               |
| 5.0     | `88524a9` | 2026-09-10 | V1–V4 accepted: `noCell == 0`, the CSR arena, `set`'s persistence; `d.cache` pinned to a cursor.                                                                                                                                                                                                                                                              |
| 5.1     | `3d1cb53` | 2026-09-10 | Pins get their own Root Set rank, `d.pinning-cursors`.                                                                                                                                                                                                                                                                                                        |
| 5.2     | `05c79d9` | 2026-09-10 | A pin is named on `d.name`, like every other cursor.                                                                                                                                                                                                                                                                                                          |
| 6.0     | `563c93a` | 2026-09-11 | **Entanglement deleted.** `entangled_payload` and the shared-pointer model go; identity sharing is `d.clone` rank traversal through a master.                                                                                                                                                                                                                 |
| 7.0     | `4720419` | 2026-09-11 | **`get`/`set` become one `value()` primitive**, cell-in and cell-out, so a write composes in a path; `render()` is the projection.                                                                                                                                                                                                                            |
| 7.1     | `8f7d4bd` | 2026-09-11 | Content wrappers over `value()`: `splice`, `insert`, `append`, `erase`, `get`.                                                                                                                                                                                                                                                                                |
| 8.0     | `ae4e800` | 2026-09-11 | **Negative offsets count from the end** rather than clamping to zero; `resolve_range` derives both ends.                                                                                                                                                                                                                                                      |
| 9.0     | `69ad10d` | 2026-09-11 | **There is no Cell 0.** Zero is the absence of a cell, so `kNoLink` has nothing to mark and the break sentinel `-2` becomes `0`.                                                                                                                                                                                                                              |
| 10.0    | `a03ddcc` | 2026-09-11 | **`clone_generator` never hands out the master**; every pull is a fresh clone.                                                                                                                                                                                                                                                                                |
| 10.1    | `734513a` | 2026-09-11 | Unification and backtracking split into their own note; the deferred idea elaborated, asking the core for two methods.                                                                                                                                                                                                                                        |
| 11.0    | `db39d1a` | 2026-09-12 | Parameter pre/postprocessing along `d.spin`, Design by Contract (`d.contract`), and Vortex-native memoization library (`d.cache`).                                                                                                                                                                                                                            |
| 11.1    | `19c985a` | 2026-09-12 | Vortex Standard Library architecture (written in Vortex): `d.stdlib` module rank, spatial symbol resolution, and core standard modules.                                                                                                                                                                                                                       |
| 12.0    | `1271d20` | 2026-09-12 | **Vlog Vortex Extension & `std:logic` Module**: `d.clause` dimension, logic opcodes, and SLD resolution over `ArenaManifold`.                                                                                                                                                                                                                                 |
| 13.0    | *this*    | 2026-10-15 | **`std:xanadu` Standard Library Module** (§9): the shared, language-neutral package for direct xanadoc/slice manipulation — addressing, arena authoring, batch constructors, bidirectional link following, rank walking, staged content resolution, and provenance — relocated here from the vlace note so VQL/VPL/vicon/vprolog/vlace all import one module. |

[toc-01]: #2-core-c-runtime-engine-reference-implementation
[toc-02]: #3-the-dual-wing-calling-convention--spatial-parameter-binding
[toc-03]: #32-parameter-preprocessing--postprocessing-pipelines-along-dspin
[toc-04]: #4-cursor-associative-scopes-dvars-and-dvalues
[toc-05]: #51-there-is-no-cell-0-zero-is-absence-and-the-origin-is-minted
[toc-06]: #52-entanglement-is-deleted-identity-sharing-is-a-dclone-rank
[toc-07]: #53-values-write-branch-is-one-operation-on-a-persistent-cell
[toc-08]: #56-pinning-a-cursor-is-how-a-subgraph-outlives-the-query-that-built-it
[toc-09]: #6-vortex-native-memoization-library-pinned-islands-along-dcache
[toc-10]: #7-vortex-standard-library-architecture-written-in-vortex
[toc-11]: #71-spatial-module-topology-dstdlib-and-symbol-resolution
[toc-12]: #73-metacircular-execution--compilation-into-the-manifold
[toc-13]: #92-the-module-addressing-authoring-and-content-resolution
