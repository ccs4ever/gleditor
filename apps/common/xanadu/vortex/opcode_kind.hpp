/**
 * @file opcode_kind.hpp
 * @brief The Vortex opcode ordinals.
 *
 * Opcode numbers are serialized (they are cell content, mesh artifact bytes
 * and export bytes), so the enum is append-only and no ordinal ever changes.
 * Everything else the system knows about an opcode lives in one row of
 * opcode_table.hpp; appending an enumerator here without a row there does not
 * compile.
 */
#ifndef COMMON_XANADU_VORTEX_OPCODE_KIND_HPP
#define COMMON_XANADU_VORTEX_OPCODE_KIND_HPP

#include <cstdint>

namespace zigzag::vortex {

enum class OpcodeKind : std::uint8_t {
  // Arithmetic
  Add,
  Sub,
  Mul,
  Div,
  DivMod,
  Mod,
  Neg,

  // Relational & Logic
  Eq,
  Neq,
  Lt,
  Lte,
  Gt,
  Gte,
  And,
  Or,
  Not,

  // Manifold Structural Primitives
  Link,
  Break,
  New,
  Value,
  Splice,
  Clone,

  // Control Flow
  Jump,
  Branch,
  Call,
  Return,
  Halt,
  Nop,

  // Scopes & Assertions
  Bind,
  Resolve,
  Assert,

  // Math & String Extensions
  Abs,
  Min,
  Max,
  Clamp,
  Trim,
  ToLower,
  ToUpper,

  // Vlog Logic Programming Extensions
  Unify,
  IsVar,
  MakeVar,
  MakeTerm,
  Deref,
  Choice,
  Fail,
  Cut,
  ChoiceDepth,

  MatchContract,
  RequireContract,
  CopyCellRefs,
  ClearCellRefs,
  BranchFalseCell,
  StreamClear,
  StreamAppend,
  StreamBegin,
  RankBegin,
  IteratorNext,
  StreamReverseBegin,
  // VQL-owned: VQL's inferred plain-text/numeric six-way comparison, which
  // the generic comparisons do not implement. Moving it out needs a VQL
  // runtime extension, not a rename (design/vortex-module-abi.md section 12).
  VqlCompare,
  ResumeInit,
  ResumeSet,
  ProbeLink,
  InvokeFrame,
  ReturnFrame,
  ScalarToText,
  // VQL-owned for the same reason as VqlCompare: VQL's scalar addition
  // policy, which Add does not share.
  VqlAdd,
  BoxScalar,
  ScopedChoice,
  ProbeNamedLink,
  PushGuard,
  PopGuard,
  CheckGuards,
  OpenGuardScope,
  CloseGuardScope,
  BeginMutationGroup,
  EndMutationGroup,
  MaskLinks,
  CreateClosure,
  ApplyClosure,
  RestoreBindings,
  CurrentTimestamp,

  // Rank traversal: reads every cell linked from the subject on one
  // dimension and materializes them as a ref-box rank under the bound
  // output head. Appended last: opcode kind ints are cell content.
  Linked,

  // Named-member lookup: the subject reference names a Vlog term cell;
  // Vlog's fieldOf resolves the field by name and the op yields that
  // member's rendered value — `term.field` in one hop, where Linked would
  // need a materialize-then-scan loop the scalar emitter has no loop for.
  // A missing member answers absent. Appended last for the persisted-kind
  // reason.
  Find,

  // Named-member write: Find's twin — the subject reference names a Vlog
  // term cell; Vlog resolves the named field and the op replaces that
  // member's content. Owner-relative field writes (`ticks := v` inside a
  // skill/behavior member) need it: the Value op's subject is an operand
  // *cell*, never a value-carried ref, so a holder discovered at run time
  // cannot be a Value target. Appended last for the persisted-kind reason.
  FieldSet,

  // Dynamic-fragment call: the head operand is a fragment head; the op
  // follows its +d.entry chain to the entry op, checks the args rank against
  // the descriptor's caller-bindable parameter chain, binds each value by
  // parameter name on the cursor's +d.vars, pushes the frame, and jumps. A
  // non-head operand, a missing descriptor, or an arity mismatch lands on the
  // bound failure target, not a halt. Appended to preserve persisted opcode
  // ordinals.
  RunCall,

  // RunCall's frame successor, the dynamic-fragment result gate: reads the
  // head's descriptor d.fragment-produced / d.fragment-result records;
  // produced writes the result into the bound output and spins on, unproduced
  // lands on the failure target. Appended to preserve persisted opcode
  // ordinals.
  RunResume,

  // Read-only accessor over a registered relation provider: given a relation
  // key, a position, a scan bound and the goal's argument cells, returns the
  // first matching tuple at or after the position. Appended to preserve
  // persisted opcode ordinals; it holds no resolution logic.
  RelationNext,

  // (name, mintFlag) -> the dimension as a published cell reference, or
  // absentAnswer() when the name is unknown and the flag says do not mint.
  // The slot's transport still carries DimRef, but consumers read reference
  // identity through the VM's publication channel.
  DimByName,

  // No inputs; one Int64 output, the arena's operation high-water mark.
  Hypertime,

  // Numeric power for any exponent. Its ordinal is part of the serialized
  // opcode vocabulary and remains covered by the decode bounds.
  Pow,

  // Cell identity: two cell inputs, one Bool output, true iff both resolve to
  // the same cell. Appended to preserve persisted opcode ordinals.
  SameCell,

  // Map run-time cell to its historical counterpart in an attached historical
  // space fold.
  PinHistorical,

  // Validate a dynamic closure and its arity before argument graphs run.
  // Appended to preserve persisted opcode-kind integers.
  CheckClosureCall,

  // Begin iteration over the ordered member groups of a private variadic
  // frame port. Appended to preserve persisted opcode-kind integers.
  GroupBegin,

  // Read one member group from a GroupBegin iterator. Appended to preserve
  // persisted opcode-kind integers.
  GroupNext,

  // Copy the sub-graph reachable from a cell stream along selected edges into
  // fresh ephemeral cells that share the source's content spans and quote
  // bindings and link only to each other (VQL `project`). Appended to
  // preserve persisted opcode-kind integers.
  ProjectTopology,

  // Read-only twin of MaskLinks: answers whether that mask would remove at
  // least one link of the owner, without removing it. VQL shape predicates
  // `{}`, `{*}` and `{!*, ...}` need "every link the cell has", which no
  // fixed-dimension probe can enumerate. Appended to preserve persisted
  // opcode-kind integers.
  MaskProbe,

  // Int64 -> cell: one scalar operand holding an Int64; the result slot is a
  // cell reference when that cell exists in the arena and the VM's absent
  // reference (noCell) otherwise. A pure read of the arena, one unit of work.
  //
  // Only a cell's birth operation names it: a number that is an operation
  // index inside a cell's history (a SetLink on it) yields the absent
  // reference, so one cell never has two numbers.
  //
  // HAZARD, stated plainly: a cell number held as an Int64 is not protected
  // against reuse. A number kept across a release() or discard() can later
  // name a different cell minted into the same slot, and this opcode will hand
  // that cell back without complaint. This opcode does not consult the
  // release epoch itself. A holder closes the gap by recording EpochOfCell of
  // the cell (ArenaManifold::epochOfCell) beside the number and comparing it
  // again, in the graph, before trusting the number: dynamic view handles do
  // exactly that when they are resolved. A program must not keep such a number
  // past the lifetime of the cell it names without that witness. A runtime
  // object (a closure value, a closure descriptor, a bindings descriptor:
  // zigzag::isRuntimeObject) has no witness that helps, because a number is
  // the one holder nothing re-points; so a number that names one is refused by
  // name, and the object is held by reference (REUSEWITNESS, arena-moves
  // section 15). A reference operand is the identity and is not refused. Not
  // mesh-pure: the number depends on the evaluating arena's snapshot. Appended
  // to preserve persisted
  // opcode-kind integers.
  CellOfInt,

  // Cell -> Int64: the inverse of CellOfInt. One cell or reference slot in;
  // one raw Int64 out, equal to that cell's number (never itself published as
  // a reference). It refuses an absent or non-cell operand by name. It carries
  // the same unprotected-number hazard as CellOfInt (record EpochOfCell, the
  // in-graph read of ArenaManifold::epochOfCell, beside a number you keep and
  // compare it before trusting the number), and one more: an
  // ephemeral cell's number has the ephemeral bit set, and promote() retargets
  // ephemeral references but not a bare Int64, so a number held across
  // promote() is stale (and can be persisted as data with that bit in it).
  // Appended to preserve persisted opcode-kind integers.
  //
  // A runtime object (see CellOfInt) is refused by name: it has no number, so
  // there is none to keep, and none that a later mint can reuse.
  IntOfCell,

  // Cell or Int64 -> Int64: the release epoch the named cell was minted in,
  // ArenaManifold::epochOfCell as a graph operation. One operand, either a
  // reference slot (the cell it names) or an Int64 (a cell number, read as
  // CellOfInt reads it, only the birth operation naming a cell); one raw Int64
  // out, never published as a reference. An operand that names no cell is
  // refused by name rather than answered, so no value of the result means
  // "absent". It is the witness the unprotected-number hazard of CellOfInt and
  // IntOfCell asks for: a program that keeps a number records this beside it
  // and compares it again before trusting the number. Pure read, one unit of
  // work. Not mesh-pure: epochs depend on how the evaluating arena was built
  // and released. Appended to preserve persisted opcode-kind integers.
  EpochOfCell,

  // Stream x cell [x Int64] -> stream: applies a rootless path value to every
  // cell of the first input, which may be one cell or a stream. Inputs: the
  // subjects, the path handle (the path's own cell) and the step ceiling (an
  // Int64, the vortex.path.max_steps setting a compiler read; left out, the
  // VM's own shapeLimits() holds); one stream output, the cells every subject
  // reached, in
  // walk order with duplicates kept. The walk is the one the shape test uses
  // (path_cells.hpp walkPath), charged to the arena's work budget one unit
  // per link read. A handle that is not a live path cell of this arena, or
  // whose epoch witness is missing or names another epoch, is refused by name
  // and so is a path longer than the ceiling. A pure read: it mints and writes
  // nothing. Not mesh-pure and not exportable: the handle is a cell number of
  // the evaluating session's arena, so the same bytes would name another cell
  // elsewhere, and a run-time handle has no home in a sealed artifact until
  // lenses (V6) give descriptors one. Appended to preserve persisted
  // opcode-kind integers.
  ApplyPath,
  // Cell x Cell [x Int64 x Int64 x Int64] -> Bool: whether the cell holds a
  // shape handle's rules (design/projects/vql-shape-dispatch-design.md §3.2).
  // Inputs: the candidate (a cell reference), the shape handle (the shape's
  // own cell) and, unless the VM's own shapeLimits() are to hold, the three
  // ceilings a compiler read from the settings (vortex.shape.max_rules,
  // vortex.shape.max_depth,
  // vortex.path.max_steps). One Bool output. It folds the handle's rule rank
  // left
  // to right as the compiled predicate does, so the two cannot disagree: a
  // rule is a presence test, or a match of the neighbour along its dimension
  // and direction against a captured scalar (compared by value), against a
  // nested shape, or against the one cell a path target (d.vortex.via) reaches
  // from the candidate (path_cells.hpp walkPath); d.vortex.void never matches,
  // an unbound `$name` is a binder and so only a presence test, and the
  // wildcard and exact forms are answered by the mask planner MaskProbe
  // shares. Charged to the arena's work budget one unit per rule and per link
  // read. A handle that is not a shape, whose epoch witness (or a nested
  // shape's, or a path target's) is missing or names another epoch, a rule
  // marked d.vortex.late, a pivot or computed rule, and a shape over a ceiling
  // are refused by name. A pure read. Not mesh-pure and not exportable: the
  // handle is a cell number of the evaluating session's arena. Appended to
  // preserve persisted opcode-kind integers.
  ShapeHolds,
  // (102) apply_shape of a shape handle read at run time. Inputs: the subject
  // stream, the handle's cell and, as for ShapeHolds, the three ceilings read
  // from the settings (vortex.shape.max_rules, vortex.shape.max_depth,
  // vortex.path.max_steps), all Int64; one stream output, the subjects, masked
  // and assigned. It reads the handle's rule rank as ShapeHolds does and does
  // what compileSemanticShapeCall's static lowering does: the mask is folded
  // from the rules with their targets stripped and applied by the same planner
  // MaskLinks uses; each signed, non-negated, single-direction dimension
  // rule with a scalar target links a scalar boxed fresh for each subject, and
  // one with a path target (d.vortex.via) links the one cell the path reaches
  // from that subject ("reaches no cell" and "reaches several cells" refuse by
  // name). Void and binder rules assign nothing. A nested, pivot, computed or
  // late rule, an assignment to d.clone, a handle or a nested shape or a path
  // whose witness is missing or stale, and two reciprocal claims that name one
  // slot with different partners are refused by name, and the whole step is
  // one savepoint, so a refusal leaves every subject untouched. Charged one
  // cycle per rule read plus the path walker's. A mutation, not mesh-pure and
  // not exportable: the handle is a cell number of the evaluating session's
  // arena. Appended to preserve persisted opcode-kind integers.
  ApplyShape,
  // (103) project of a shape handle read at run time. Inputs: the subject
  // stream, the handle's cell and, as for ShapeHolds, the three ceilings read
  // from the settings (vortex.shape.max_rules, vortex.shape.max_depth,
  // vortex.path.max_steps), all Int64; one stream output, a detached copy of
  // each
  // subject. It reads the handle's rule rank as ShapeHolds does and folds it to
  // the edge selection compileProject folds syntax to, then makes the copy
  // ProjectTopology makes. project takes a mask only, so a rule that carries
  // any target (a scalar, a path, a void, a binder or a nested shape) is
  // refused by name, as are a pivot, computed or late rule and a handle or a
  // nested shape whose witness is missing or stale; a refusal leaves no cell
  // behind. Charged one cycle per rule read and, as ProjectTopology now is, one
  // per cell copied, so the cycle count reflects the work of the copy. Mints
  // cells on every run, as ProjectTopology does: not mesh-pure and not
  // exportable, the handle being a cell number of the evaluating session's
  // arena. Appended to preserve persisted opcode-kind integers.
  ShapeProject,
  // (104) Apply a held lens at run time. Inputs: the lens (a held closure's
  // root, the get: callback, carrying the lens record on d.vortex.lens), the
  // subject, and for a write the replacement; one output, what the callback
  // answers. Two inputs read through get; three write through put (a lens with
  // no put refuses by name). The callback is a closure, run as
  // ApplyClosure runs one: the subject is its context for get and, with the
  // replacement, its two actuals for put, and the callback's own cycles are the
  // caller's. A lens that is not a lens, or has no put, is refused by name with
  // nothing minted. ApplyLens
  // itself charges one cycle for the dispatch and one per link read it makes
  // to find the callback. Not mesh-pure: the lens is a cell number of the
  // evaluating session's arena. Exportable: the lens is a closure, cells
  // of the arena, and export writes it with the program.
  // Appended to preserve persisted opcode-kind integers.
  ApplyLens,
  // (105) jump to the opcode cell a reference cell names, read at run time.
  // One input: the holder, a cell whose value is a reference (an OpHandle)
  // to an instruction. Where Jump's operand is the instruction itself, this
  // one's is a cell a program may overwrite, so a generator's continuation or
  // any computed target is a reference rather than an integer. A holder that
  // names no instruction fails the step by name. Not mesh-pure (a reference
  // cell is a cell of the evaluating arena); exportable, because export
  // relocates a reference that names an instruction of the program.
  // Appended to preserve persisted opcode-kind integers.
  JumpIndirect,

  // Cell -> reference cell: one cell (or a reference slot, read through to the
  // cell it names) in; a new reference cell (an OpHandle,
  // ArenaManifold::makeReference) out, published as a reference slot. It never
  // reads a number: the operand is a cell, so a program cannot name a cell it
  // was not handed, whatever constant it carries. An absent operand is refused
  // by name. Appended to preserve persisted opcode-kind integers.
  MakeReference,

  // Reference cell -> cell: the inverse of MakeReference. One cell naming a
  // reference cell (the box a Link read answers) in; the cell it names out,
  // published as a reference slot, or the VM's absent reference when that cell
  // was released (an answer, as CellOfInt's absent number is). An operand that
  // is not a reference cell is refused by name. Appended to preserve persisted
  // opcode-kind integers.
  CellOfReference,

  // Cell x optional witness box -> text: ArenaManifold::freshness as a graph
  // operation, so a routine can refuse by name what the arena's one rule
  // found. Input 0 is the cell a holder's reference names (absent answers
  // "NoCell"), input 1 the scalar box recorded beside it (absent answers
  // "Unrecorded" for an arena cell). One text out: the enumerator's name
  // (Fresh, NoCell, Unrecorded, NotANumber, Released). Pure read of host state;
  // not mesh-pure. Appended to preserve persisted opcode-kind integers.
  FreshnessOfCell,

  // Slot -> Bool: true iff the operand is the empty reference, the answer
  // absentAnswer() publishes (a Link, Value or Find that found nothing, a
  // reference to a released cell). The truth test cannot say this: a present
  // cell holding false, 0 or empty text reads false too, and so does absence.
  // This reads the slot's kind and never its content, so a Bool slot that
  // holds false is present. Appended to preserve persisted opcode-kind
  // integers.
  IsAbsent,

  // Slot -> Bool: true iff the operand's value is an Int64 or a Double. The
  // typed test arithmetic used to be asked by trial (`x + 0` equals `x` only
  // for a number) when the VM read text as a number; the VM now refuses text,
  // so a front end that must tell text from a number asks this instead of
  // faulting. A Bool is not a number here, as in Prolog. Appended to preserve
  // persisted opcode-kind integers.
  IsNumber,

  // ext.tail-call (OAF-25): InvokeFrame that replaces the active frame. In:
  // the callee's frame descriptor, then the actuals. Out: none, because the
  // callee's results go to the slots the replaced frame was to fill. The
  // callee's result ports must match the active frame's in count and kind.
  // It has no +d.spin successor: it ends its frame as ReturnFrame does. A
  // module holding it requires ext.tail-call. Appended to preserve persisted
  // opcode-kind integers.
  TailInvokeFrame,

  // ext.tail-call (OAF-25): ApplyClosure that replaces the active frame.
  // Operands as ApplyClosure's, no outputs, no successor; see TailInvokeFrame.
  TailApplyClosure,

  // String primitives for the self-hosted compiler: length, the byte at a
  // 1-based index, a slice, and the Int/Str conversions. All pure. Appended to
  // preserve persisted opcode-kind integers.
  StrLen,
  ByteAt,
  StrSlice,
  IntToStr,
  StrToInt,

  // Goal-directed string scanning (§6.1 / §6.2). ScanPush opens a scan on its
  // subject and publishes the scan cursor; ScanPop closes it. The rest read
  // the innermost open scan and, where they can fail, take the instruction a
  // failure goes to as their last operand. Appended to preserve persisted
  // opcode-kind integers.
  ScanPush,
  ScanPop,
  ScanTab,
  ScanMove,
  ScanMatch,
  ScanMany,
  ScanUpto,
  ScanAny,
  ScanFind,
  ScanPos,
  ScanSubject,

  // P19 (epistemic arbitration). `#Point out, ref`: out becomes a handle to
  // the cell `ref` names. Exp, Ln and Sqrt are the Float math the epistemic
  // policy needs. ScopedEvaluate runs a bounded, cursor-owned sub-evaluation
  // (vortex_scoped_evaluation.cpp). Appended to preserve persisted
  // opcode-kind integers.
  Point,
  Exp,
  Ln,
  Sqrt,
  ScopedEvaluate,

  // ext.linked-calls (OAF-23): a call of a dependency's export from a
  // module's own code. In: a reference cell to the dependency's binding
  // record (the dependency record's `+d.module.binding` row, whose text is the
  // remote export name), then the operands of the callee's own kind: the
  // actuals as InvokeFrame's for a frame descriptor, or ApplyClosure's after
  // its handle (mode, context stream, count, name and value pairs) for a
  // closure descriptor. Out: the callee's result slots. The VM asks the
  // context's link resolver for the descriptor, which answers only for the
  // generation current at the dependency's path and not revoked. A module
  // holding it requires ext.linked-calls. Appended to preserve persisted
  // opcode-kind integers.
  LinkedCall,
  // ext.linked-calls, the hand-back form (135): LinkedCall's operands and
  // result slot, but the call succeeds once per answer. A generator in an
  // instance's image runs on the calling cursor, and each value it yields
  // reaches the caller as a one-item stream while the generator's choice
  // points stay; the caller's backtracking resumes it for the next answer,
  // and its exhaustion fails the call. Its writes stand until the caller
  // backtracks past the call. Any other callee answers once, as LinkedCall
  // does. Appended to preserve persisted opcode-kind integers.
  LinkedCallEach,
  // ext.linked-calls, the caller's side of the hand-back (136): opens a
  // collection that outlives backtracking. In: the alternative op (the
  // collection's end, as Choice's), the mode (0: the kept cells as a stream,
  // 1: how many were kept, 2: each kept cell copied as the term it was then,
  // its unbound variables fresh) and a limit (0: none). Out: the result. It
  // pushes
  // a sentinel choice point whose alternative is the end; Keep adds to the
  // collection, and when backtracking reaches the sentinel (every answer
  // read, or the limit met) the result is written and the run goes on at the
  // end. Appended to preserve persisted opcode-kind integers.
  Collect,
  // ext.linked-calls (137): adds the cells its inputs name (as StreamAppend
  // reads them) to the cursor's innermost open collection, which keeps them
  // through backtracking, and goes on. When the collection's limit is met it
  // backtracks to the collection's sentinel instead. Appended to preserve
  // persisted opcode-kind integers.
  Keep,
  // ext.linked-calls (138): a value of another module, or a module's own
  // value with state, by link instead of by cell, so code never holds a
  // dependency's cell (core §6.5) and never writes its own module's. In: the
  // flags (linkedValueLinked: operand 1 is a reference to a binding row;
  // otherwise to a cell of the running module. linkedValueInstance: the
  // answer is the running instance's own copy of that cell, made when the
  // instance was), the reference, and the payload namespace whose root is a
  // linked export's value (empty: its definition). Out: a reference to the
  // value. The VM asks the context's value linker, which answers as the link
  // resolver does for LinkedCall. Appended to preserve persisted opcode-kind
  // integers.
  LinkedValue,

  // What a program asks its host to do: print a text, read a line, or
  // anything else the host offers by name. In: the service's name, a constant
  // text of the program, so what a module may ask is known before it runs;
  // then the cells the request passes. Out: a reference to the host's answer,
  // absent when it gives none, or nothing. A host that must answer later stops
  // the run here (ExecutionResult::waiting) and continues it with
  // VortexVM::answerRequest. Backtracking takes back the answer, never what
  // the host did. Appended to preserve persisted opcode-kind integers.
  HostRequest,
  // ext.lazy: a fresh suspended lazy value. In: one closure handle that takes
  // no argument. Out: a reference to a new cell whose scalar is the state
  // (lazy_value.hpp) and whose +d.thunk names the closure. Appended to
  // preserve persisted opcode-kind integers.
  Delay,
  // ext.lazy: the value of each cell operand 0 names, evaluated as far as its
  // outermost layer. In: the value (a cell or a stream), then the mode, which
  // says what a failure inside a lazy body means (LazyMode: Propagate fails
  // the forcing expression, Trap is a LazyFailed fault). A cell that is not
  // lazy is its own value. A lazy one runs its closure to the first answer,
  // commits to it, and remembers it. Appended to preserve persisted
  // opcode-kind integers.
  Force,
  // ext.lazy: Force, and then every part of the value, through the argument
  // ranks of its terms, up to vortex.lazy.max_deep_nodes parts. A part whose
  // value is a scalar becomes that scalar in place. Closures are left alone.
  // Operands as Force's. Appended to preserve persisted opcode-kind integers.
  ForceDeep,
  // ext.lazy: Unify over terms whose parts may be lazy. In: the two terms.
  // Out: whether they unify. A lazy part is forced only when it meets
  // something that is not an unbound variable, one layer at a time; a failure
  // inside a lazy body fails the goal. Appended to preserve persisted
  // opcode-kind integers.
  UnifyLazy,
};

} // namespace zigzag::vortex

#endif // COMMON_XANADU_VORTEX_OPCODE_KIND_HPP
