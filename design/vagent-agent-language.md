# vagent: An Agent-Oriented Language over Vortex and the Spool-Mesh

| field         | value                                                                                                                                                                                                                                                                                                                                                                     |
| ------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| version       | 4.1 (Conditions without Booleans; see [Appendix](#appendix-versioning-and-change-history))                                                                                                                                                                                                                                                                                |
| status        | Implementation in progress: the source frontend and scalar/fragment lowering (`compiler.cpp`, `decls.cpp`) are built and tested; the actor executor and adapter integration remain unbuilt, as do the phantom and deferred surfaces catalogued in §10. See [progress](vagent-implementation.md).                                                                          |
| compiles to   | Vortex opcode streams over an `ArenaManifold`, run one turn at a time by a Spool-Mesh actor executor                                                                                                                                                                                                                                                                      |
| rests on      | Vortex ([runtime](vortex-hyperstructural-runtime.md)), Vlog ([logic](vlog-logic-extension.md)), vicon ([goals](vicon-goal-directed-language.md)), the Spool-Mesh actor runtime (`apps/common/xanadu/vortex/mesh_actor.hpp`)                                                                                                                                               |
| prerequisites | Vlog §6 clause database (specified, unbuilt). Scanning: the nine builtins `tab`, `move`, `find`, `many`, `upto`, `match`, `any`, `pos`, `subject` are compiler-lowered to `Scan*` opcodes today (§8.9); `tab_end` and `bal` are checker-admitted but compiler-refused (phantom). The runtime `std:goal` module exports only the `scan`, `subject` and `pos` host routines |
| changes       | new code (front end, loader, adapter) and twenty-seven approved changes to existing code: P1–P14 (core VM/actor runtime), P26–P30 & P36–P38 (metacircular extensions), and P31–P35 (language harmonization), all approved ([§11](#11-what-the-c-core-has-to-gain))                                                                                                        |

`vagent` is a front end for agent-oriented programs. It takes SARL's metamodel (agents, events,
capacities, skills, behaviors, spaces, contexts, holons) and adds the parts of the BDI model SARL
leaves to libraries (beliefs, declarative goals, a plan library, intentions). An agent is one actor
of `MeshActorRuntime` with a private `ArenaManifold`. It runs one turn at a time, and evaluates with
vicon's goal-directed `#Choice`/`#Fail`/`#Cut` regime inside a turn. Everything an agent does
outside its own arena (messages, spawns, device actions) is staged during the turn and performed
after it.

The siblings are [Vortex](vortex-hyperstructural-runtime.md) (the runtime),
[VQL](vql-query-language.md), [VPL](vpl-array-language.md), [Vlog](vlog-logic-extension.md),
[vlace](vlace-functional-language.md) and [vicon](vicon-goal-directed-language.md).
[`vql-agent-experiment.md`](vql-agent-experiment.md) tried the same metamodel as a VQL extension;
[§13](#13-refused-alternatives) records why this document does not take that route.

The document separates what is built, what is a prerequisite specified elsewhere, and what this
document owes. Version 4.1 incorporates goal-directed conditions and empty places: there is no
surface `Bool` or `Opt<T>` type, and failed lookups or conversions fail as goals. It retains the
approved language harmonization (Proposals P31–P35) and metacircular extensions (Proposals P26–P30,
P36–P38), including uniform 1-based VAgent indexing over 0-based VM positional operations, delimiter
orthogonality, epistemic ingestion, first-class ZigZag primitives, algebraic pattern matching,
multi-arm plan guards, tree-backed maps, dynamic image spawning, and `MicroVersion` literals with
hypertime substrate methods. All twenty-seven core and language proposals (P1–P14, P26–P38) are
approved.

______________________________________________________________________

## Contents

- [1. Status of each mechanism](#1-status-of-each-mechanism)
- [2. Glossary](#2-glossary)
- [3. Rulings](#3-rulings)
- [4. The agent as one actor](#4-the-agent-as-one-actor)
- [5. Structure in the arena](#5-structure-in-the-arena)
- [6. Deliberation](#6-deliberation)
- [7. Communication and perception](#7-communication-and-perception)
- [8. The surface language](#8-the-surface-language)
- [9. Lowering](#9-lowering)
- [10. The `std:agent` package and standard library](#10-the-stdagent-package-and-standard-library)
- [11. What the C++ core has to gain](#11-what-the-c-core-has-to-gain)
- [12. Worked examples](#12-worked-examples)
- [13. Refused alternatives](#13-refused-alternatives)
- [14. Properties, with their conditions](#14-properties-with-their-conditions)
- [15. Breakages and costs](#15-breakages-and-costs)
- [16. Reconciliation with the convergence](#16-reconciliation-with-the-convergence)
- [17. Comparison](#17-comparison)
- [18. Release decisions and deferred work](#18-release-decisions-and-deferred-work)
- [Appendix: Versioning and Change History](#appendix-versioning-and-change-history)

______________________________________________________________________

## 1. Status of each mechanism

The runtime from `46402f26` is integrated under `apps/common/xanadu/vagent/runtime/`, namespace
`xanadu::vagent::runtime`, alongside the existing bounded frontend and scalar compiler.
`vagent check` retains the existing frontend; `vagent check-runtime` checks the imported compiler's
dialect and `vagent run` executes it. Shared-program bases, live upgrade, activation frames, actor
turns, beliefs, effects and checkpoint/resume have dedicated runtime tests. The two ASTs remain
separate; accepting a source unit with `check` does not guarantee that `run` accepts it. P18 and P19
are not implemented by this integration. The table below records the original implementation
baseline; use [implementation progress](vagent-implementation.md) for the integration boundary.

"Built" means present in the tree at the cited place. "Prerequisite" means specified by a sibling
document and not yet built. "Owed" means this document asks for it and
[§11](#11-what-the-c-core-has-to-gain) prices it; an owed change to existing code is an approved
proposal (P1–P14, P26–P38), all approved by the project owner. vicon's lexer, parser, compiler and
driver exist under `apps/common/xanadu/vicon/`; vagent reuses vicon's design, not its compiler,
because that compiler records what it cannot yet do (`vicon/compiler.cpp:12-22`). Code paths below
are under `apps/common/xanadu/` unless stated. "Deferred" means outside the initial implementation;
§18 gives the design direction and acceptance conditions, without claiming its implementation or
approving an unsanctioned core change.

The source frontend (`vagent/lexer`, `parser`, `checker`) and `apps/vagent` checking command are
implemented and tested as an iteration; module loading and remaining static-checking gaps are
tracked in [the progress record](vagent-implementation.md). `compiler.cpp` and `decls.cpp` lower
checked declarations into `OpcodeKind` programs — scalar expressions, fragments, host-step spines
and the `Scan*`/`#MAP_*`/`#HYPER_*`/`#ZZ_*`/`#BOOL_*`/`#OPT_*` host ops — so the Vortex lowering
half of the pipeline exists in-tree. The metacircular compiler pipeline's StagedCompiler and
CompilerCoordinator stages are implemented in sovereign `.vagent`
(`apps/common/xanadu/vagent/stdlib/*.vagent`); only `compiler` and `coordinator` carry live `on`
handlers today — the other eleven modules are scaffold. What remains unbuilt is the actor executor
and adapter that would run the lowered programs, plus the checker-admitted but compiler-refused
surfaces this document marks "phantom" and the deferred §10 modules. P1's opcode and P12/P13's core
behaviors have focused runtime tests. "Built" in the table refers to the named mechanism in the
tree. The epistemic-arbitration compiler remains a separate AST/runtime under `vagent/runtime/`, but
its `check-runtime` and `run --engine=runtime` commands share the unified `vagent` executable with
the lineage runner.

| Concept                      | Mechanism                                                                                                                                        | State                                                                |
| ---------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------ | -------------------------------------------------------------------- |
| Agent identity               | A stable agent name; `ActorPid` (`identity/identity_layout.hpp:304`) is only its current address                                                 | name owed (V16); pid built                                           |
| Agent state                  | Cells under one agent cell in the actor's `ArenaManifold` (`MeshActorRuntime::spawn`)                                                            | built (arena); layout owed by the compiler                           |
| A turn per message           | `MeshActorRuntime::pumpOne` runs the executor on one mailbox message                                                                             | built                                                                |
| A turn with no message       | A local wake that runs the executor without a mailbox entry                                                                                      | **approved**, P4                                                     |
| Turn executor                | A `MeshActorRuntime::Executor` that decodes, dispatches, drains the outbox                                                                       | **owed** (adapter, §11.1)                                            |
| Speculation in a turn        | `#Choice`/`#Fail`/`#Cut` over `mark`/`release`/`discard` (`VortexVM::step`)                                                                      | built                                                                |
| Calls                        | `#Call`/`#Return` on the cursor's `+d.stack` (`VortexVM::step`)                                                                                  | built                                                                |
| Bounded statements           | A choice point per statement, cut to the depth recorded at its start                                                                             | P1 opcode built; vagent lowering owed                                |
| Reversible assignment `<-`   | A `Value` write the arena trails under the live mark (`ArenaManifold::release`)                                                                  | built in the arena; vagent's lowering owed                           |
| Beliefs                      | Clauses on `d.clause` off predicate cells (Vlog §6.1); unification by `#Unify`                                                                   | `#Unify` built; clause database a prerequisite; routines owed        |
| Goals, plans, intentions     | Intention cells holding goal, plan name, step path, waits and frame                                                                              | owed in Vortex (`std:agent`)                                         |
| Capacity dispatch            | A walk of the agent's `d.skill` rank comparing capacity names                                                                                    | owed in Vortex                                                       |
| Messages                     | Outbox entries; the adapter calls `MeshActorRuntime::send` after the turn                                                                        | **owed** (adapter)                                                   |
| Effects (device actions)     | Outbox entries; the adapter runs host bindings and reports completion as a host delivery                                                         | **owed** (adapter)                                                   |
| Perception                   | Host drivers post percept events as host deliveries                                                                                              | **owed** (adapter)                                                   |
| Spaces                       | A host agent holds a member rank and relays emissions                                                                                            | owed in Vortex; single-owner only (U-A2)                             |
| Spawning a child             | `MeshActorRuntime::spawn` under a capability the adapter issues, carrying the agent's parameters                                                 | runtime built; issuer and bridge **owed**                            |
| Stopping an agent            | Mark stopped, notify monitors, free the actor's slots                                                                                            | **approved**, P7                                                     |
| Child loss                   | `monitor` and `ActorDown` after suspicion, lease expiry and discovery evidence (`MeshActorRuntime::tick`)                                        | built; remote children only, minutes of latency (§5.4)               |
| Timers and deadlines         | Deadlines stored in cells; the adapter derives its timer heap from them                                                                          | **owed** (adapter)                                                   |
| Lease renewal                | Replace a live actor's grant in place                                                                                                            | **approved**, P6                                                     |
| Checkpoint and migration     | `checkpointView`, `publishValue`, `resume` (`vortex/mesh_value.hpp`)                                                                             | built; migration changes the pid (§4.5)                              |
| Long-lived agents            | Reaping deliveries and slots, sender floors, configurable value limits, fair pumping                                                             | **approved**, P2, P3, P5, P7, P8                                     |
| Epistemic Ingestion          | `read_file`, `read_stdin`, `print`, `eprint` in `std:io`; `args`, `get_var` in `std:env`; no `write_file`                                        | **approved**, P26                                                    |
| First-Class ZigZag           | `make_cell`, `text_of`, `set_text`, `set_value`, `resolve_dim`, `promote` in `std:zigzag`                                                        | **approved**, P27                                                    |
| Metacircular Pipeline        | `behavior StagedCompiler` (synchronous) & `agent CompilerCoordinator` (Spool-Mesh swarm)                                                         | **approved**, P28; built in `.vagent`                                |
| Dynamic Image Spawning       | `spawn image(root: Cell \| MicroVersion, grant)` via `MeshActorRuntime::spawn`                                                                   | **approved**, P29, P38                                               |
| Algebraic Pattern Matching   | `match ... with`, `let Pattern := Expr else Block`, lowered to deterministic `#Equal`/`#Branch` trees                                            | **approved**, P30                                                    |
| Indexing                     | VAgent positions 1-based $[1, N]$ for strings, lists and tuples, with negative slice wrap and `E101` on literal 0; VM positional ops are 0-based | **approved**, P31                                                    |
| Places that may be empty     | `var x: T := none`; reading an empty place fails; `\|` supplies the fallback                                                                     | **4.1**, supersedes P32                                              |
| Lexical Disambiguation       | `TokenKind::LogicVariable`, `Ellipsis`; no `?.`/`??` tokens; structured `scan with` & inline `?`                                                 | **approved**, P33                                                    |
| Operator Hierarchy           | Banish `;` as disjunction; 3-tier evaluation (Sequencing, Goal-directed, Relational Horn queries)                                                | **approved**, P34                                                    |
| Delimiter Orthogonality      | `(...)` tuples, `[...]` lists (spread `...`), `{...}` records/payloads/maps; `where` declaration guards                                          | **approved**, P35                                                    |
| Multi-Arm Plan Guards        | `where =>`, `case =>`, `default =>` arms; intra-turn `m_arm`/`cp_arm` rollback; untried-arm scheduler loop                                       | **approved**, P36                                                    |
| First-Class Tree-Backed Map  | 2-degree BST over orthogonal dimensions `d.left` & `d.right`; rotation-invariant `+d.step`; `Map<K, V>`                                          | **approved**, P37                                                    |
| First-Class Hypertime        | `MicroVersion` literals `@<id>` (`@0`, `@HEAD`); `<=>` ordering; `std:hypertime` ($O(\log N)$ `lca`)                                             | **approved**, P38                                                    |
| Swarm-wide spaces            | Hostless topic dissemination distinct from hosted relay                                                                                          | deferred, U-A4                                                       |
| Busy-agent arena reclamation | Same-pid context replacement, distinct from checkpoint/migration                                                                                 | deferred, U-A1; new runtime proposal needed                          |
| Large event values           | Immutable content handle and bounded asynchronous resolver                                                                                       | deferred, U-A3; inline limits remain                                 |
| StoreWriter                  | Scoped result publication to a user store                                                                                                        | unavailable initially; contract and R8 interpretation deferred, U-A9 |
| Test harness                 | Scripted one-turn driver, manual clock and mock native effects (§11.3)                                                                           | specified; implementation owed                                       |
| Captured replay              | Complete per-agent turn trace, distinct from crash recovery                                                                                      | deferred, U-A8                                                       |
| Shared program               | Immutable base with private execution state                                                                                                      | deferred, U-A14; private program remains baseline                    |

In the VM vagent adds **one opcode** (P1) and changes two internal behaviours: P12 (the Dewey path
is kept only when used) and P13 (clearing the trail on discarding the base mark); in the arena it
allocates two orthogonal dimensions `d.left` and `d.right` for tree-backed maps (P37) and adds no
method to `CompactOpNode`. The other approved changes are in the mesh runtime (P2–P8), settings
(P9), logging (P10), build rules (P11), stdlib host primitives (P26, P27, P37, P38), dynamic image
spawning (P29), and language harmonization / frontend extensions (P30–P36, P38). Most of what vagent
owes at runtime is at the boundary between the VM and the mesh runtime, which Vortex code cannot
cross: `OpcodeKind` has no send, spawn or host-call opcode (`vortex/vortex_vm.hpp`), and the
`WorkerContext` an executor receives has no handle to the runtime (`MeshActorRuntime::Executor`).
AGENTS.md admits C++ for driver and OS-event interfacing, which is what that boundary is.

______________________________________________________________________

## 2. Glossary

| Term                   | Meaning                                                                                                                               |
| ---------------------- | ------------------------------------------------------------------------------------------------------------------------------------- |
| agent                  | One actor of `MeshActorRuntime` running one compiled `agent` declaration                                                              |
| agent name             | A stable identity: the parent's name, `/`, and the parent's spawn ordinal. It survives migration; a pid does not (V16)                |
| agent cell             | The cell that heads every rank of agent state; the actor's `stateRoot`                                                                |
| peer cell              | A cell whose content is an agent name. Peer cells are values: two naming one agent are two cells                                      |
| turn                   | One run of the executor: a message turn for one mailbox message, or a wake turn for local work                                        |
| host delivery          | An effect result or a percept that the adapter hands to an agent in a wake turn; not a mailbox message                                |
| event                  | A typed record: delivered in an `ActorSend`, posted as a host delivery, or raised internally; decoded into an event cell for the turn |
| performative           | A message kind with fixed receiver semantics: `tell`, `untell`, `achieve`, `cancel`, `stop`, `refuse`, `outcome`, `ask`               |
| outbox entry           | A cell on `d.outbox` describing a message, spawn or effect the adapter performs after the turn                                        |
| envelope               | The `ActorMessage` the adapter builds from an outbox entry; never visible to vagent code                                              |
| space                  | A named set of member peer cells held by one host agent, which relays every emission into it                                          |
| context                | SARL's grouping of spaces. Each agent can name two: `inner` (the space it hosts) and `outer` (the space it was spawned into)          |
| holon                  | An agent with children; its children are the members of its `inner` space                                                             |
| launcher               | The agent `vagent run` starts first; it hosts the node's default space                                                                |
| capacity               | A named set of method signatures                                                                                                      |
| question               | A named, typed query an agent may be asked; `answer` declarations implement it                                                        |
| skill                  | An implementation of one or more capacities: written in vagent, or native (bound by the adapter to host code)                         |
| behavior               | A reusable bundle of handlers, fields, goals and plans mounted on an agent                                                            |
| belief                 | A ground fact of a declared predicate, with the set of sources that assert it                                                         |
| goal                   | A declared desire with a success test (achieve), a holding condition (maintain) or neither (perform)                                  |
| plan                   | A named procedure declared `for` a goal, with an applicability condition                                                              |
| intention              | A goal instance being pursued, stored as cells: id, kind, goal, plan, step path, waits, readiness and frame                           |
| goal intention         | The permanent intention a maintain goal creates when adopted; it runs no plan itself                                                  |
| restorer               | The `achieve`-like subgoal a goal intention adopts when its `holds` fails; it succeeds when `holds` holds again                       |
| activation frame       | The cell `#Call` pushes on the cursor's `+d.stack` for one call, holding its locals and spilled temporaries                           |
| suspension point       | A statement at which an intention ends its turn and waits                                                                             |
| clone view             | A cell on another cell's `d.clone` rank that reads its master's content (Vortex §5.2)                                                 |
| mark, release, discard | `mark` records the arena's extent; `release` undoes every write since it; `discard` forgets it and keeps the writes (`ArenaManifold`) |

Every structure below is an open **rank** with a head, as `store-slice-convergence.md` and the
Vortex document use the word. The mailbox is the runtime's C++ deque, not a structure in the arena.

______________________________________________________________________

## 3. Rulings

Each ruling states what it decides, why, and what it costs. Alternatives are in
[§13](#13-refused-alternatives).

**V1. An agent is one actor; there are no links between arenas.** `MeshActorRuntime::spawn` gives
each actor its own `WorkerContext`. An agent names another only through a peer cell and affects
another only by message. *Price:* a holon cannot read its children's state, and every holon
interaction is a message. The runtime's `ActorOptions` bound a node; they are constructor options
the launcher reads from `system://settings`.

**V2. Speculation is bounded by the turn.** Every choice point and mark opened in a turn is gone
before the turn ends. `checkpointView` refuses a non-zero `choiceDepth()` or `outstandingMarks()`,
so this is the only regime under which an agent can be checkpointed. *Price:* a reversible
assignment is reversible only within its statement. Alternatives that remain when a turn ends are
re-derived, not resumed.

**V3. One cursor per agent.** `VortexVM::backtrack` pops choice points belonging to other cursors
without releasing them, so two interleaved speculative cursors in one VM would corrupt each other.
*Price:* intentions take turns (§6.5); parallelism is between agents.

**V4. Intentions persist as data, never as VM state.** An intention is a set of cells: a numeric id,
its kind, its goal, the name of its plan, the names already tried, its step path, what it waits for
(with a deadline and, once matched, the matched payload), its readiness, its delegator if any, and a
frame of plan-local variables. On resume the executor re-enters the plan at the step path. This
matches `ActorContinuation`'s comment that VM program counters stay local and application state
lives in the published root. *Price:* suspension points are allowed only where a step path and a
frame describe the whole state (§6.6).

**V5. Everything outside the arena is staged.** Messages, spawns and effects are outbox entries on
`d.outbox`. They are minted under whatever mark is live, so a backtrack removes them for free. The
adapter performs what remains after a successful turn. A turn that fails hard performs nothing.
*Price:* nothing leaves mid-turn; a plan that needs an answer or a device result suspends (§6.6).

**V6. Effects are asynchronous and suspend.** A capacity method declared `effect` is implemented
only by a native skill, which the adapter binds to host code. Calling one in a plan writes an outbox
entry and suspends the intention; the host runs the action after the turn and reports its result or
failure as a host delivery that resumes the intention. Calling one in a handler stages it without
waiting; its failure is raised as an `EffectFailed` event. *Price:* an effect can never be one arm
of a search, and a plan pays a turn per effect. In exchange, no device call runs inside a turn, so a
failed turn never leaves the world changed and the arena rolled back, and an agent never blocks on a
device.

**V7. Iteration that acts is deterministic.** The arena trails every write to a cell older than the
live mark. Icon's `every e1 do e2` drives `e1` by failing back into it, so every write `e2` makes is
undone at the next resumption; vicon's compiler records the same for its loop flags
(`vicon/compiler.cpp:12-22`). vagent has no `every`. It iterates with `for x in e do body` over a
list, a range, a map or — as designed — a belief query (the `for believes`/`findall` forms are
checker-admitted but have no scalar lowering today; see §6.1), and with `while`, each iteration
under its own choice point that is cut when the iteration succeeds (§9.1). *Price:* a generator
cannot drive a loop that acts.

**V8. Beliefs are a set of typed facts with provenance.** Every predicate is declared with typed
arguments, optionally with key arguments. The belief base is a rank of predicate cells on
`d.belief`, each heading its clauses on `d.clause` as Vlog §6.1 lays them out. Believing a fact
already present adds a source and raises no event; a fact is removed when its last source withdraws.
*Price:* lookup is a linear clause walk until convergence U1 lands (Vlog §6.3). The database itself
is a prerequisite.

**V9. Agent working state is arena state; Nelsonian persistence via promote (P26).** R8 says an
arena mints no operations. VAgent never permits arbitrary file modification: **zero host filesystem
write primitives (`no write_file`) exist**. Programs ingest external source text exclusively through
ephemeral read-only streams (`std:io:read_file`, `std:io:read_stdin`). The single and exclusive path
to permanent persistence is Arena Promotion (`std:zigzag:promote`), which commits reachable
in-manifold cell subgraphs into an OSMIC store microversion. A checkpoint is `publishValue`, which
promotes reachable state into the published value's own transient `Store` (`vortex/mesh_value.hpp`).
User-store writes through an unverified disk interface are strictly prohibited; scoped persistence
is governed by `std:zigzag:promote` with `extraRoots` and `MicroVersion` seals. *Price:* all
persistence requires structured ZigZag manifolds; arbitrary disk serialization is refused.

**V10. Fifteen dimensions, minted as data (P37).** In addition to the thirteen agent and system
dimensions (`d.behavior`, `d.skill`, `d.capacity`, `d.space`, `d.member`, `d.holon`, `d.intention`,
`d.subgoal`, `d.outbox`, `d.belief`, `d.pending`, `d.source`, `d.extends`), `std:agent` and the
runtime allocate two orthogonal branching dimensions **`d.left`** and **`d.right`** (P37) to
represent balanced 2-degree binary search tree maps (`Map<K, V>`). These are registered via
`ArenaManifold::ensureDimension` and included in standard dimensions. The adapter does the minting,
not Vortex code: before a turn first runs in an arena (after spawn and after `resume`), it calls
`ArenaManifold::ensureDimension` for each name and binds the resulting `DimRef`s as constants.
*Price:* fifteen cells per arena and lookups per dimension.

**V11. Values are copied; identities are names.** A link is reciprocal, so a cell has one negward
neighbour per dimension. Storing a value copies its cells (§5.9). The types that denote something
living elsewhere are names, not cells: an `Agent` is an agent name, an `Intention` and a `Timer` are
scalar ids, a `Space` is a host name and a space name. Copying a name copies the reference, so
nothing needs to be pointed at twice. The one deliberately shared structure is a skill's field frame
(§5.3). *Price:* O(size) per stored list or map; a name lookup per use of an intention or timer.

**V12. No state cell links into the program.** A checkpoint promotes everything reachable from the
agent cell along any dimension (the comment above `zigzag::promote`), so a link from state into a
program cell would drag the compiled program and `home` into every checkpoint. Capacities, plans,
skills and behaviors are therefore referred to by qualified name. The program's own output cells are
written at run time as scratch, which is how every Vortex opcode works (`VortexVM::step`); their
values never outlive a statement unless spilled to an activation frame (§5.8). *Price:* a name
comparison per dispatch and per plan lookup.

**V13. Each statement is a choice point cut to a recorded depth.** A statement takes its first
result and drops its choice points (vicon §4.4), and a statement that fails undoes only its own
writes. vagent records the choice depth when a statement starts, pushes the statement's own choice
point, and executes `#Cut` to the recorded depth when it produces. Reading the depth needs one
opcode (P1), on which the whole statement model depends. *Price:* one opcode, one choice point and
one mark per statement.

**V14. The Three-Tier Evaluation Hierarchy (P34).** Expressions do not conflate procedural
execution, backtracking search, and relational queries. Evaluation is partitioned into three
orthogonal tiers: Tier 1 (Procedural sequencing via `;` and `\n` with `#CutChoiceDepth`), Tier 2
(Goal-directed execution via `&` conjunction, `|` alternation, and `not` negation→`Unit`; `!`-cut is
descoped — prefix `!` is generation), and Tier 3 (Relational belief queries via `believes (...)`
over Horn clauses on `d.clause` — checker-admitted but compiler-refused today except the
`holds believes … from self` maintain-goal form, §6.1). There is no Boolean tier: `Bool`, `true`,
`false`, `and` and `or` do not exist (4.1). *Price:* Prolog's overload of semicolon for disjunction
is banished.

**V15. Delimiter orthogonality and unified declaration guards (P35).** Delimiters are partitioned
strictly by grammatical and semantic role: `(...)` for heterogeneous fixed-arity tuples (e.g.
`(Int, Str)` and `(?x, ?y)`), `[...]` for homogeneous dynamic lists (with `...` spread), and `{...}`
for records, event payloads, and map literals. SARL's legacy bracketed guard syntax
`on Event [guard]` is banished; declaration guards use `where`, unifying reactive event handlers
(`on Event where guard`), plan preconditions (`plan for Goal where guard`), and multi-arm cases.
*Price:* square brackets are forbidden in declaration headers.

**V16. Agents are named; pids are addresses.** `resume` mints a new `ActorPid`, and a pid cannot be
known before a spawn completes. So vagent identifies an agent by its **name**: the parent's name,
`/`, and the parent's spawn counter, which the parent knows the moment it stages the spawn. Peer
cells hold names. Each agent keeps a `$peers` table from name to current pid, filled when a spawn
completes and updated from the sender name and pid that every envelope carries. *Price:* a table
lookup per send, and after a migration, messages to the old pid fail until the sender learns the new
one (§4.5).

**V17. Indexing (P31).** VAgent positions are uniformly 1-based for strings, lists and tuples.
Strings use symmetrical negative indexing ($-1 \equiv N, -N \equiv 1$); a literal `0` subscript is
the compile-time diagnostic `E101`. Lists are Vlog cons terms; scalar list indexing has no negative
wrap, while list slices use inclusive 1-based intervals with from-end wrap. An index outside the
collection fails goal-directed evaluation (`#Fail`). The VM's `#RANK_AT`/`#RANK_SLICE` are 0-based
and carry no from-end policy; VAgent translates its surface positions at lowering, and each other
frontend owns its own base. `for i in a..b` is inclusive. *Price:* one index conversion at each
frontend boundary.

**V18. Banishment of `;` as disjunction (P34).** The semicolon `;` is strictly and exclusively an
optional procedural statement terminator or separator, completely interchangeable with newline `\n`.
It NEVER denotes logical disjunction. Alternation in goal-directed search is `|` (Tier 2), and there
is no Boolean `or`. Choice points are automatically cut at statement boundaries (`#CutChoiceDepth`).
*Price:* Prolog semicolon syntax is banished from plans and guards.

**V19. Places that may be empty, not an optional type (4.1, supersedes P32).** A value is never
empty. A `var` or an annotated plan `let` initialised to `none` is a place that may be empty;
reading it while empty fails, so `place | fallback` supplies a default and `if place then …` tests
it. A `def` with no answer fails instead of returning a sentinel (`""`, `-1`), and a map read that
misses fails. There is no `Opt<T>`, `Some(v)`, postfix `?` or `!`, `?.` or `??`. *Price:* every
absence is a failure, so a caller that wants a default must say which.

**V20. Multi-arm plan guards with intra-turn speculation isolation (P36).** Plans may bundle
multiple guarded arms under one declaration header: `where Expr => Block`,
`case Pattern [where Expr] => Block`, and `default => Block`. Arms compile to sequential clause
cells along the goal's `+d.clause` rank (`PlanName`, `PlanName$2`, ..., `PlanName$M`). Intra-turn
arm execution isolates speculation by capturing an arm mark `m_arm = arena.mark()` and choice depth
`cp_arm = vm.choiceStack().size()`. If an arm body fails before an external commit, the executor
executes `vm.cut(cp_arm)` before calling `arena.release(m_arm)`, rolling back speculative cells and
un-staging `+d.outbox` entries before trying the next untried arm. *Price:* external actions staged
before arm failure are cancelled; committed side effects cannot be rolled back.

**V21. First-class hypertime literals and Spool-Mesh actor isolation (P38).** Nelsonian
microversions are first-class `MicroVersion` literals (`@<id>`, `@0`, `@HEAD`, `@2a4`).
Microversions are unforgeable primitive types, ordered by historical replay relation (`<=>`).
Dynamic image spawning `spawn image(root, grant)` accepts both in-arena `Cell` and sealed store
`MicroVersion`. Swarm workers exchange `MicroVersion` identities, strictly preserving Spool-Mesh
actor memory isolation and preventing cross-arena `Cell` leaks. `std:hypertime` provides $O(\log N)$
lowest common ancestor (`lca`) calculation via `Chronofilade`. *Price:* raw version strings cannot
be passed without explicit `parse`. cells hold names. Each agent keeps a `$peers` table from name to
current pid, filled when a spawn completes and updated from the sender name and pid that every
envelope carries. *Price:* a table lookup per send, and after a migration, messages to the old pid
fail until the sender learns the new one (§4.5).

______________________________________________________________________

## 4. The agent as one actor

### 4.1 One agent, one actor, one arena

Spawning an agent spawns one actor under a grant. The runtime's `Authorizer` turns a signed
capability into an `ActorGrant`, checks its `programRef` against the request, and caps
`maxOutputBytes` at 32 KiB (`MeshActorRuntime::spawn`). A running agent cannot sign anything, so the
adapter holds a **capability issuer** supplied by the host (the owner's delegated device key). The
issuer keeps a budget per agent, debited by every child it grants, so a holon cannot multiply its
own grant across many children.

**Parameters ride in the capability.** `ActorSpawn` must carry an empty `value`
(`identity/actor_wire.cpp`, `ActorMessage::isValid`), but its `capability` may hold 16 KiB. The
issuer signs the child's name and parameter values into the capability. The child's adapter reads
them from the spawn request, which `ActorContinuation` keeps, so they survive `resume`, The
executor's first turn of any kind, a message turn included, runs genesis and `Initialize` before it
dispatches anything, then sets the reserved field `$initialized`; a turn on an agent with
`$initialized` set never runs them again. `resume` restores the field with the rest of the state, so
a migrated or restored agent does not run `Initialize` twice and does not spawn its children again.
A capability is at most 16 KiB, shared with the signature and the name; a child whose parameters do
not fit takes the rest from its parent by `tell` or `ask` after it starts.

Facts about the runtime that shape what follows:

- **Only the actor's owner may send to it.** `receive` refuses an `ActorSend` from any identity but
  the owner. vagent specifies single-owner societies.
- **A failed executor stops the actor.** `pumpOne` sets `stopped` when the executor returns an
  error. The adapter reports success for every language-level outcome and returns an error only for
  its own faults.
- **A grant expires.** At `expiresAt`, `receive` refuses and `pumpOne` stops the actor with no
  notice to anyone. §4.5 gives the renewal path.
- **Slots are never freed.** `actors_`, `spawns_` and `monitors_` have no `erase` in
  `mesh_actor.cpp`, and nothing but an executor error or lease expiry stops an actor. `maxActors`
  and `maxMonitors` are therefore lifetime counts today; P7 makes them population bounds.
- **`pumpOne` is not fair.** It serves the first non-empty actor in `std::map` key order. P8 makes
  it round-robin.
- **Transport is pluggable.** `send` reaches a peer through the `Sender` the host installs; a
  same-node peer needs a loopback `Sender` that calls `receive` with the owner's identity, after
  `trustNode` for the local node (§11.1).

### 4.2 The turn

A **message turn** handles one mailbox message. A **wake turn** handles local work: a ready
intention, a due timer, `Initialize`, or a host delivery. The adapter asks for wake turns through
the local wake of P4. Both kinds run the same steps:

1. **Mark.** Take `m0 = arena.mark()`. `Mark` records the arena's cell count and scratch size.
1. **Fuel.** Re-arm
   `setExecutionLimits(m0.cellCount + maxCells, maxInstructions, m0.scratchSize + maxOutputBytes)`,
   so each turn gets the grant's budget of cells, work and string bytes relative to where the turn
   starts. The scratch limit is absolute in the arena, so it must be offset by `m0.scratchSize`, or
   an agent would stop for good after 32 KiB of accumulated strings. The work counter is the arena's
   allocation work, drawn by `consumeWork`; the VM's steps do not draw on it, so the adapter also
   passes `maxInstructions` as `run`'s `maxCycles`.
1. **Turn cell.** Write the reserved field `$turn`: the turn time, read once, and for a message turn
   or host delivery the decoded event cell. `Clock.now()` reads it.
1. **Base.** Reset the VM's Dewey path (`VortexVM::setCurrentDeweyPath({})`), which
   `pushChoicePoint` extends on every choice point and `cut` never shortens, then push a base choice
   point whose alternative is `std:agent`'s step-failure routine.
1. **Dispatch.** Run the dispatcher (§6.5) for an event, or continue the ready intention.
1. **Settle.** Repeat until nothing changes, at most `vagent.belief_event_depth` rounds in total:
   drain `d.pending`, then reconsider live intentions and maintain goals (§6.4). Each condition runs
   isolated, so none can fail the turn.
1. **Commit or undo.** On success: `clearChoicePoints()`, then `discard(m0)`; the writes stand. On a
   hard failure: `clearChoicePoints()`, `release(m0)`, reset the cursor's opcode, and run the
   recovery below.
1. **Scope.** Unlink the cursor's `+d.vars` and `+d.stack` ranks. They hold only this turn's
   activation frames (§5.8); without this the cursor's scope would grow for the agent's life. Every
   `vagent.compact_every` turns, with no mark outstanding, call `ArenaManifold::compact()` to drop
   dead link runs.
1. **Drain** `d.outbox` in this order: local spawns through `spawn()`; messages (remote spawns
   travel as messages); effect cancels; effects declared `preempts`; other effects; timer changes.
   Unlink `$turn`'s event cell and each entry.
1. **Derive** the adapter's ready list and timer heap from cells only (§5.6).

**Hard failures and how the adapter tells them apart.** `run` reports, and does not backtrack, three
kinds of trouble. An exception from the arena's limits (cells, work, scratch bytes) is caught. A
result with `contractViolation` set is a contract violation: the adapter calls
`VortexVM::backtrack(cursor)`, which lands in the statement's failure path, and runs on, so the
violation becomes an ordinary plan or handler failure with cause `contract`. A result whose cursor
has not reached its halt opcode after `maxCycles` steps is cycle exhaustion. `run` also reports
`Assertion failed` and `no remaining choice points` with no contract violation set; the first is a
statement failure, and the base choice point makes the second unreachable. The first and last, and
exceeding `vagent.belief_event_depth`, are hard failures.

**Recovery after a hard failure.** The arena is back where it was, but the message or wake that
caused the turn is consumed. If the turn was running an intention, the adapter runs a short turn of
`std:agent`'s `fail_step(id, cause)`, which records a plan failure with cause `fuel`, `cycles` or
`depth`; no user code runs in it. If the turn was handling an `ask` or a delegated `achieve`, the
turn result is a typed fault, so the sender's statement fails at once with cause `remote_fault`. Any
other event is dropped and counted in `$stats`, written by the adapter after the undo so the count
survives it. A hard failure in a turn that runs genesis or `Initialize` cannot be recovered that
way: `$initialized` is still unset, so every later turn would run the failing initialisation again.
It is fatal instead. The adapter stages `ChildStopping{cause: "init"}` to the parent and returns an
error from the executor, which stops the actor (`pumpOne` sets `stopped`); it does not retry.

Step 9 runs inside the executor, so its `send`, `spawn`, `monitor` and `stop` calls re-enter the
runtime from within `pumpOne`; P2, P3 and P7 therefore defer every erasure that touches the running
actor until `pumpOne` returns. The adapter also resets the cursor's opcode after a hard failure;
vagent never sets an oracle path, so the VM's Dewey path matters only for its cost (step 4, P12).

The adapter checkpoints between `pumpOne` calls, never inside the executor, because `checkpointView`
refuses a running actor. At the end of step 10 no mark or choice point is live. The agent is
quiescent, and `checkpointView` accepts it, when in addition it is not stopped, its mailbox is
empty, no message it sent is incomplete, the adapter holds no undelivered host delivery for it, and
no effect it started is still running. Ready intentions and pending timers do not prevent a
checkpoint: they are cells and travel with it.

### 4.3 What persists

| Structure                          | Where                                              | Survives the turn | In the checkpoint root |
| ---------------------------------- | -------------------------------------------------- | ----------------- | ---------------------- |
| Fields (`var`)                     | `d.vars`/`d.values` off the agent cell             | yes               | yes                    |
| Reserved fields (`$...`)           | the same rank, names users cannot write            | yes               | yes                    |
| Beliefs and their sources          | `d.belief`, `d.clause`, `d.grab`, `d.source`       | yes               | yes                    |
| Installed skills and their fields  | `d.skill`; skill frames through `d.clone`          | yes               | yes                    |
| Mounted behaviors and their fields | `d.behavior`                                       | yes               | yes                    |
| Intentions, frames, waits          | `d.intention`, `d.subgoal`                         | yes               | yes                    |
| Hosted spaces and members          | `d.space`, `d.member`                              | yes               | yes                    |
| Children                           | `d.holon`                                          | yes               | yes                    |
| The turn's event cell              | `$turn`, unlinked in step 9                        | no                | no                     |
| Internal events, outbox entries    | `d.pending`, `d.outbox`, emptied each turn         | no                | no (always empty)      |
| Activation frames                  | cursor's `+d.stack` and `+d.vars`, unlinked step 8 | no                | no                     |
| Choice points, marks               | VM and arena                                       | no                | no (V2)                |
| Compiled program                   | loaded from `programRef`; never linked from state  | n/a               | no                     |

### 4.4 Cells, checkpoints and their costs

An arena frees cells and scratch bytes only by `release` truncation. `compact()` drops dead link
entries and frees no cell, and no reachability sweep is built. A long-lived agent therefore
accumulates unreachable cells and strings: consumed event cells, activation frames, finished
intentions, retracted clauses, uninstalled skills, and the bytes of every string they held.

vagent reclaims them by **checkpoint and resume**. `checkpointView` hands the arena and root to
`publishValue`, which promotes what is reachable into a transient store, seals and signs it, and
`resume` rebuilds an arena from that history, with only reachable cells. The costs per checkpoint:

- **Operations.** Promotion mints about one operation per live cell plus one per link. It is bounded
  by `PromotionBudget::maxOps` (65,536) and by `ValueLimits::operations` (65,536), which `resume`
  clamps to the grant's `maxCells` with a locally built `ValueLimits`. Until P5, an agent whose live
  state needs more than 65,536 operations cannot be checkpointed, moved or reclaimed. A belief costs
  its term's cells, its clause cell and one cell per source. An intention at rest costs about thirty
  cells (ten attribute pairs, its frame, its `tried` and `step` lists), so a thousand live
  intentions is roughly a third of the bound.
- **Permascroll growth.** Promotion spools constructed bytes (strings) into the author's append-only
  permascroll (the comment above `zigzag::promote`), so every checkpoint re-appends the live
  strings.
- **Program and library per agent.** Each agent's arena loads its own copy of the compiled program,
  because opcodes write their output cells (V12), and `VortexStdLib::bootstrap` builds every
  standard module in it, after spawn and again after every `resume`; neither cost is measured yet. A
  shared base `Manifold` with copy-on-write shadowing would avoid both; it is U-A14.
- **The trail** is cleared when the turn's last mark is discarded (P13). Before P13, `discard` kept
  entries no choice point could replay, and the trail grew with every committed turn.
- **Dewey paths** are no longer maintained when no oracle path or cut callback is set (P12). Before
  P12, a turn with k choice points copied O(k²) small integers; the reset in step 4 stays as a
  guard.
- **Quiescence.** A continuously busy agent may never reach the conditions of §4.2. The initial
  implementation has no cell/scratch reclamation path for that case. Same-pid context replacement is
  deferred U-A1; `compact()` and the approved P13 trail fix do not solve it.

### 4.5 Leases, renewal and migration

`resume` cannot renew a lease in place: it refuses a checkpoint whose pid has the same node and an
epoch not older than the runtime's (`WrongEpoch` in `MeshActorRuntime::resume`), and it mints a new
pid while the old actor keeps its slot. Renewal is therefore P6: `renew` replaces a live actor's
grant with one the `Authorizer` issues for the same `programRef`, keeping the pid, arena and
mailbox. The adapter calls it when `vagent.renew_fraction` of the lease has elapsed. If the lease
ends first, the agent stops.

**Migration** to another node is checkpoint, publish and `resume` there, and it changes the pid.
Because peers hold names (V16), the migrated agent sends `Moved{name}` to its parent, its children
and the hosts of spaces it belongs to; every later envelope carries the new pid, and receivers
update `$peers`. The name alone proves nothing, so the notice also carries the link's continuity
secret: the parent mints one per child at spawn, both ends keep it outside the arena, and a
checkpoint carries it to the next incarnation. A receiver refuses and drops a `Moved` without the
secret it holds for that peer (`moved_refused`), leaving `$peers` and its parent as they were. A
message sent to the old pid in between fails delivery and is resent after the update. Intentions
waiting on an effect cannot follow the device: `resume` fails them with cause `migrated`.

An orderly stop (`stop`, `terminate`, or lease end without renewal) runs `on Destroy`, stages
`ChildStopping{child, cause}` to the parent, with `cause` one of `"stop"`, `"terminate"`, `"lease"`
or `"init"` (§4.2), and asks the runtime to stop and reap the actor (P7). The parent reports one
`ChildStopping` even when the runtime's `ActorDown` follows it.

**Children of a stopping agent.** Whether a holon's children outlive it is the programmer's choice,
made at each stop, because both are useful: a coordinator's workers are pointless without it, while
a supervisor that hands off long-running services must not take them down. `stop a` and `terminate`
**reap** by default: after `on Destroy`, the stopping agent stages `stop` to every child on
`d.holon`, so the stop cascades down the tree, each child running its own `on Destroy` and choosing
for its own children in turn. `stop a keeping children` and `terminate keeping children` **keep**
them: the stopping agent stages `Orphaned{former_parent}` to each child instead, and a child that
receives it re-parents itself to the launcher, setting `$parent` to the launcher's pid and `$outer`
to the launcher's space, so `emit` to `outer` and `ChildStopping` still reach a live host. A kept
child keeps its own lease and is renewed through the launcher's issuer budget from then on. Lease
end and a fatal initialisation failure have no statement to carry the choice, so they reap. The
choice applies to children only; members of a hosted space that are not children are never stopped,
and the space ends with its host.

______________________________________________________________________

## 5. Structure in the arena

### 5.1 Dimensions

Registered by the adapter and handed to `std:agent` (V10):

| Dimension     | From → to                                         | Shape | Why not an existing dimension                                                                       |
| ------------- | ------------------------------------------------- | ----- | --------------------------------------------------------------------------------------------------- |
| `d.behavior`  | agent cell → behavior instances                   | rank  | `d.vars` is the name-keyed field table; behaviors are not named fields                              |
| `d.skill`     | agent cell → skill instances                      | rank  | as above; dispatch walks this rank and nothing else                                                 |
| `d.capacity`  | skill instance → its own capacity-name cell       | link  | a reference by name to something outside the arena (V12)                                            |
| `d.space`     | agent cell → spaces it hosts                      | rank  | no existing rank lists hosted spaces                                                                |
| `d.member`    | space cell → member peer cells                    | rank  | `d.holon` is children only; a space can hold non-children                                           |
| `d.holon`     | agent cell → peer cells of its children           | rank  | kept apart from `d.member` so monitoring and delegation never scan a space                          |
| `d.intention` | agent cell → top-level intention cells            | rank  | `d.cursors` holds VM processes with program counters; an intention has none (V4)                    |
| `d.subgoal`   | intention → its subgoal → that one's subgoal …    | chain | each intention awaits at most one subgoal, so the whole descent is one rank                         |
| `d.outbox`    | agent cell → outbox entries                       | rank  | must be distinct so the drain touches nothing else                                                  |
| `d.belief`    | agent cell → predicate cells                      | rank  | Vlog has `d.clause` for clauses but no directory of an agent's predicates                           |
| `d.pending`   | agent cell → internal events raised this turn     | rank  | the dispatcher needs a queue it can walk in Vortex; emptied before the turn ends                    |
| `d.source`    | clause → the peer cells that assert it            | rank  | the provenance meaning `result_slice.cpp:34` gives it; not minted by `initGenesis`                  |
| `d.extends`   | type name cell → copies of every supertype's name | rank  | program side; flattened by the compiler, so many subtypes and several supertypes never share a cell |
| `d.left`      | BST node cell → left child ($< \text{key}$)       | tree  | 2-degree BST branch; orthogonal to `d.right` to preserve reciprocal links (P37)                     |
| `d.right`     | BST node cell → right child ($> \text{key}$)      | tree  | 2-degree BST branch; orthogonal to `d.left` to preserve reciprocal links (P37)                      |

Reused from `VortexCore::initGenesis` with their existing meanings: `d.vars`/`d.values` (fields,
frames, event fields, as `VortexCore::exportSymbol` uses them); `d.clause` (clauses, and on the
program side the alternatives of a goal or an event type, §5.7); `d.grab` and `d.step` (a term's
arguments as Vlog lays them out, and so lists, §5.9); `d.spin` (opcode streams); `d.clone` (skill
frames); `d.stack` (activation frames); `d.scan` (vicon's scanning cursor).
`ArenaManifold::projectProvenance` also mints `d.source`; agent arenas never project provenance, so
the two uses cannot meet.

`std:agent` attaches in Vortex by walking to a rank's tail and linking there, the equivalent of
`zigzag::rankTail` followed by `link` in C++; never by a bare `link` at the head, which evicts
whatever either end held. Removal links a cell's predecessor to its successor. A rank keeps no tail
pointer, so appending walks it: O(length) per `adopt`, outbox entry or pending event.

### 5.2 The agent cell

In the diagram, `(+d.x)` is the posward neighbour along `d.x` and `…` elides the rest of a rank.

```text
[agent cell "PatrolDrone"]
  ├─(+d.vars)──► [targets_seen] ─(+d.values)─► [3]
  │                └─(+d.vars)─► [$peers] ─(+d.vars)─► [$timers] ─(+d.vars)─► [$turn] …
  ├─(+d.skill)─► [instance "Navigation"] ─(+d.skill)─► [instance …]
  │                ├─(+d.capacity)─► ["mars:Navigation"]
  │                └─ on the d.clone rank headed by (rank head = master) [skill frame ThrusterNav]
  ├─(+d.behavior)─► [ObstacleAvoidance] ─(+d.vars)─► fields
  ├─(+d.belief)─► [pred at/3] ─(+d.clause)─► [clause] ─(+d.grab)─► [term at(…)]
  │                                              └─(+d.source)─► [peer] ─(+d.source)─► [peer]
  ├─(+d.intention)─► [intention 7: Survey] ─(+d.intention)─► [intention 9: KeepCharged]
  │                      └─(+d.subgoal)─► [intention 8: Reach]
  ├─(+d.space)─► [space inner] ─(+d.member)─► [peer] ─(+d.member)─► [peer]
  ├─(+d.holon)─► [peer child1] ─(+d.holon)─► [peer child2]
  ├─(+d.pending)─► (empty between turns)
  └─(+d.outbox)─► (empty between turns)
```

Each arrow is the only link its source has in that direction on that dimension. No arrow leaves the
agent's state for the program or `home` (V12). A child appears twice, as two peer cells: once on
`d.holon` and once on its space's `d.member`, so leaving the space does not disturb the holon.

### 5.3 Capacities and skills

Installing a skill mints one **skill frame** cell, whose content is the skill's qualified name and
which holds the skill's fields on `d.vars`, and one **instance** cell per capacity the skill
implements, including capacities those extend. Each instance is appended to the agent's `d.skill`
rank, appended posward to the frame's `d.clone` rank, and linked along `+d.capacity` to its own cell
holding the capacity's qualified name. The frame is the clone master (`ArenaManifold::cloneMaster`
returns the rank's negward end) and is never removed while an instance exists. A behavior instance's
content is likewise the behavior's qualified name.

A capacity call walks `d.skill`, takes the first instance whose capacity name matches, reads the
skill's name from its frame, and looks up `skill.method` in the program's symbol table (§5.7).
`install S` first uninstalls every installed skill that shares any capacity with `S`, whole, then
installs `S`, so a skill is never split across capacities. `uninstall` runs the skill's
`on uninstall` block, removes its instances, then its frame.

A **native skill** has no body. The adapter binds it by qualified name to host code registered at
start-up. Its methods are effects (V6), and it is the only kind of skill that may implement an
`effect` method. The host contract: starting an effect returns at once (the runtime is single
threaded per node, so a binding that blocks stalls every agent on the node); a binding may offer
`cancel`, which is best effort and idempotent; and a device shared by several intentions is
serialised or refused (`EffectFailed{cause: "busy"}`) by its binding, except for a method declared
`effect preempts`. A preempting effect is started at once even when another effect of the same
capacity is in flight; the binding ends the one in flight, which reports
`EffectFailed{cause: "preempted"}`. The modifier is on the capacity's method, so a native skill,
which has no body, needs no declaration of its own.

### 5.4 Spaces, contexts and holons

A space is a cell on its host's `d.space` rank, with members as peer cells on `d.member`. Every
agent hosts its `inner` space from creation; children join it when spawned. `outer` is the parent's
`inner`, kept in `$outer` as the parent's name and the space name. A top-level agent's `outer` is
the launcher's space.

An emission into a space the agent does not host is one `ActorSend` to the host with a relay marker;
the host's `std:agent` relay handler sends one `ActorSend` per member, excluding the emitter. An
emission into a hosted space fans out directly. The host counts as a member for delivery: it
receives every emission into the spaces it hosts.

A holon's children are separate actors, named by peer cells on `d.holon`. A child knows its parent
as `parent`, kept in `$parent`. An orderly stop of a child is announced at once by `ChildStopping`
(§4.5). A crash of a **remote** child is reported by `ActorDown` to the holon, which monitors it,
but only after phi-accrual suspicion, the lease (60 s by default) and discovery evidence supplied
through `observe()` (`MeshActorRuntime::tick`); that is minutes. A crash of a **local** child
produces no evidence the runtime accepts ("missing evidence is never interpreted as absence",
`ActorDiscoveryEvidence`), so for local children only `ChildStopping` is reported.

### 5.5 Events and request ids

An event cell's content is the event type's name. Its fields hang on `d.vars`/`d.values` (§5.9).
Four implicit fields may not be declared: `source: Agent` (the emitter's name; empty for a host
delivery, so reading it fails), `space: Space` (the space it arrived through; empty when there is
none), `time: Time` (the turn time) and `ordinal: Int` (the emitter's emission counter).

On the wire the event is the `value` of an `ActorSend`: a bencoded dictionary of kind, type name,
the sender's name, ordinal, the sender's **floor** (§7.3), fields and correlation id. `value` is
limited to 32 KiB, and `sequence` must be zero for `ActorSend` (`ActorMessage::isValid`). The
initial language keeps that inline limit. The typed immutable handle/resolver of U-A3 is deferred;
receiving `ActorDeliverWriteSet` is a correlated reply to an outstanding delivery, not unsolicited
large-event ingress or authority to apply foreign operations.

The runtime keys `deliveries_` and every actor's `remembered` by `requestId` alone, so an id must be
unique across senders. vagent's id is three fixed-width hex fields: 16 digits of a hash of the
sender's name, 16 of its turn counter, and 4 of the message's position among the turn's sends, 36
characters in all, within the 128 the wire allows. A hash, not the name, because names grow by one
component per level of a holon tree. A re-drained turn produces the same ids, so the runtime's
de-duplication treats a resend as a resend. On `resume`, `$turn_count` is raised to at least the
turn time in milliseconds, so an agent restored from an older checkpoint does not reuse an id with
different content, and ids from one sender increase, which §7.3 and P3 use. Spawn requests use the
same scheme.

An event type that `extends` another matches handlers for both. The wire carries only the type name;
the receiver reads the flattened supertype names on the type's `d.extends` rank in its own program.

### 5.6 Intentions and reserved fields

An intention cell's `d.vars` holds system attributes only: `id` (from `$next_id`), `kind`
(`achieve`, `perform` or `maintain`), `goal` (name and copied arguments), `plan` (the chosen plan's
qualified name, or absent), `tried` (names), `step` (the step path), `waiting` (kind, key, deadline,
and once matched the matched event or bindings), `ready` (absent when not ready, else the value of
`$turn_count` when it became ready), `delegator` (a peer cell and correlation id), `blocked_until`
(maintain back-off), `faulted` (conditions whose last evaluation faulted) and `frame`. Plan-local
variables hang on the `frame` value's own `d.vars`, so a plan variable named `step` cannot collide
with the system's.

Top-level intentions are on `d.intention`. A subgoal intention is reached only along the `d.subgoal`
chain from its top-level ancestor, so every walk of all intentions (reconsideration, readiness)
follows each chain. An `Intention` value is the scalar id; messages and timers name an intention by
it, because refs change when `resume` rebuilds the arena. Every deadline is an absolute time in a
scalar cell.

The adapter's ready list is the intentions with `ready`, ordered by it, ties by walk order; its
timer heap is the deadlines in `waiting` and `$timers`. Both are functions of cells only, rebuilt
after every turn and after `resume`, so restoration preserves ready ordering and deadline contents.
Complete cross-source execution order also depends on the versioned P4 policy and ingress/runtime
work selection (§11.1); restoration alone does not reproduce an external delivery schedule.

Reserved agent fields begin with `$`, which user identifiers cannot: `$name`, `$parent`, `$outer`,
`$initialized`, `$peers` (name to pid), `$next_id`, `$spawn_count`, `$turn_count`, `$timers`,
`$turn`, `$terminating`, `$cancelled` (correlation ids cancelled before their `achieve` arrived,
with an expiry), and `$stats` (counts per event type of dropped, unhandled and late deliveries, and
of condition faults).

### 5.7 Program-side structure

The program is loaded from `programRef`. Its module symbol table (`d.vars` off the module cell, as
`exportSymbol` builds it) holds one name cell per goal, event type, question, and per method, answer
and `def` (as `skill.method`, `Agent.def`). Each goal and event-type cell heads a rank on `d.clause`
of its alternatives in declaration order: the plans for a goal, and the handlers for an event type.
A goal is a predicate whose clauses are plans, Vlog's shape reused. A handler or plan cell carries
its test on `+d.grab` (a handler's guard, a plan's `where`), as Vlog puts a clause's head, and its
body on `+d.spin`, as Vlog puts a clause's body; a handler's priority is a scalar on its `d.vars`.
Supertypes are reached along `d.extends`.

A behavior's program contributes its own ranks. To dispatch an event the dispatcher merges, by
descending priority then source order (agent, then behaviors in mount order) then position, the
ranks for the event's type and each supertype in every source. The cost is O(k) per step for k
ranks. The plan list of a goal is the agent's plans, then each mounted behavior's, then imported
modules', and an intention records plans by qualified name (`module:Agent.travel`), so mounting or
unmounting a behavior never changes what `plan` and `tried` mean.

### 5.8 Activations, locals and fields

Every method, handler, answer and condition call is a `#Call`, which pushes a frame cell on the
cursor's `+d.stack` holding the return opcode, and returns with `#Return`, which pops it. The call's
arguments and locals hang on that frame cell's `d.vars`/`d.values`. The compiler always follows a
`#Call` with an opcode, because `#Call` pushes no frame when its successor is empty and the next
`#Return` would then pop the caller's. `pushChoicePoint` records the stack top and `backtrack`
relinks it, so a failed call unwinds its frames with no extra code. Opcode output cells are static
per opcode, so a temporary that must live across a call, including a statement's recorded depth, is
spilled to the frame before the call and reloaded after it. That makes recursion safe. vicon's
`Bind`, which prepends to the cursor's scope and is never unbound, is not used.

A field read walks the owner's `d.vars` (the agent cell, a skill frame through `cloneMaster`, or a
behavior instance) and reads the value cell. A field write is a `Value` write on that cell, which
the arena trails when the cell is older than the live mark: that is what makes `<-` reversible, and
the position rules of §8.3 are what make `:=` stand.

### 5.9 Values

| Type                       | Cells                                                                                                                                                                                                                     | Cost                             |
| -------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | -------------------------------- |
| scalar (`Int`, `Float`, …) | one R6 scalar cell                                                                                                                                                                                                        | O(1)                             |
| `Str`                      | one cell whose content is the text, interned in the arena's scratch                                                                                                                                                       | O(length) bytes                  |
| record, event fields       | a value cell with a `d.vars` rank of name cells, each with its value on `+d.values` (`{ field: val }`)                                                                                                                    | O(fields)                        |
| tuple `(T1, T2, …)`        | a value cell with elements chained sequentially along `+d.step` (fixed-arity heterogeneous tuple, P35)                                                                                                                    | O(arity)                         |
| list `[T]`                 | a value cell with its first element on `+d.grab` and the rest chained on `+d.step` (1-based index $[1, N]$, spread `...`, P31/P35)                                                                                        | index and size O(n); `++` copies |
| `Map<K, V>`                | 2-degree BST over orthogonal dimensions `d.left` and `d.right` (P37), anchored by `mapRoot` container cell; key cells link `+d.values` to value cells; symmetric in-order traversal along `+d.step` is rotation-invariant | lookup $O(\log N)$, iter $O(N)$  |
| place that may be empty    | the place's own value cell, holding no value while empty                                                                                                                                                                  | as its type                      |
| `MicroVersion`             | one unforgeable hypertime cell encoding canonical OSMIC microversion identity (`@<id>`, `@0`, `@HEAD`, P38)                                                                                                               | O(1)                             |
| `Cell`                     | a ref-box: a scalar cell whose `Int` content names a live arena cell                                                                                                                                                      | O(1)                             |
| names and ids              | one scalar or text cell (V11)                                                                                                                                                                                             | O(1)                             |

Because a list value is laid out as a term, `#Unify` works on list-valued belief arguments, element
by element and only for lists of equal length (using `...` list spread patterns `[?h, ...?t]`), and
`std:collections` functions apply from its first element. List and string indexing are discrete and
1-based $[1, N]$ (P31). The VM's positional operations are 0-based; VAgent lowers its 1-based
surface to them. A `for x in xs` over a list keeps the list and the walk position as an index in the
frame, and resumes by walking to it. `for (k, v) in map` iterates the symmetric in-order rank along
`+d.step`.

______________________________________________________________________

## 6. Deliberation

### 6.1 Beliefs

Every predicate is declared, with its key arguments first and marked `key` when it has any:
`predicate at(key who: Agent, x: Float, y: Float)`. The checker types every `believe`, `forget`,
`revise`, `believes`, `tell`, `findall`, `await` and trigger against the declaration, and a `?v`
takes the type of its argument position. Strings serve as atoms.

Two reality checks apply to everything below (the marshal discipline of §8.6): the fact terms of
`believe`/`forget`/`revise`/`tell`/`untell` marshal only **fully ground** terms — literals and
nested ground `Term`/`Record` trees. `self`, logic variables, identifiers, fields and calls do not
marshal, and a statement whose operands fail to marshal degrades to a silent stub segment that
compiles but does nothing. So `believe at(self, 3.0, 4.0)` is the specified form; today only
source-less or all-literal facts such as `believe ready()` or `tell supervisor available("bolt")`
(peer a plain agent name, payload a ground term) lower. The query forms `believes`, `for believes`
and `findall` are **checker-admitted but compiler-refused — phantom**: the parser and checker accept
them, but the scalar lowering has no path for them. The one working belief-query form today is
`holds believes p(…) [from self]` on a goal `maintain` clause's `holds` (§6.2), where `?var`
arguments become unification wildcards.

- `believe at(self, 3.0, 4.0)` adds the fact with source `self`. If new, it raises `+at`; if
  present, it only adds the source. For a keyed predicate, a source holds at most one fact per key:
  a later `believe` or `tell` from the same source with the same key replaces that source's earlier
  fact.
- `forget at(self, ?x, ?y)` removes source `self` from every matching fact; a fact with no source
  left is retracted and raises `-at`. **Marshal-refused today:** `forget` takes only ground terms —
  the `?x`/`?y` pattern variables and the `self` source do not marshal (a different limit than the
  `believes` phantom: this is the host-step term marshal, not missing query lowering). A ground
  `forget available("bolt")` removes that fact's `self` source.
- `revise at(w, 5.0, 6.0)` removes source `self` from every fact with key `w` (for an unkeyed
  predicate, from every fact of the predicate) and believes the new fact. Events are raised only if
  the set of facts changed. It is what a percept handler wants.
- `believes at(who, ?x, ?y)` produces once per matching fact, in clause order, binding `x` and `y`.
  When sources disagree, every value is a fact and `believes` yields each; `believes t from self`
  restricts to the agent's own. *(checker-admitted, compiler-refused — phantom; in condition
  positions it refuses outright, and the scalar lowering has no `Believes`/`FindAll` path.)*
- `for believes at(who, ?x, ?y) do body` runs `body` once per matching fact. *(checker-admitted,
  compiler-refused — phantom.)*
- `findall(?x, at(who, ?x, _))` is the list of bindings. *(checker-admitted, compiler-refused —
  phantom.)*

`findall` and `for believes` do not visit clauses by backtracking, because a result gathered inside
a branch is truncated when the branch resumes (V7). They copy the predicate's clause list first,
which gives Vlog's logical update view (Vlog §6.2). For each clause they copy the query term with
fresh variables, take a choice point and unify; on failure the mark is released, on success it is
cut, keeping that copy's bindings. **This clause-walk lowering is specified but not landed** — the
`#Unify`/`#Choice`-per-clause walk described here has no implementation path yet; §9.1's rows for
these constructs record the same gap.

A fact is a clause cell with its head term on `+d.grab`, no body, and sources as a rank on
`+d.source`, each its own peer cell. `tell` adds the sender as a source; `untell` removes it. The
base is closed-world. A retracted clause is unlinked and dead until reclamation (§4.4).

Internal events are cells on `d.pending`, handled in raise order during step 6 of §4.2.

### 6.2 Goals and plans

An excerpt of §12.3's declarations:

```vagent
goal Reach(location: Point) achieve {
  // `succeed when believes …` is checker-admitted, compiler-refused — phantom
  // (§6.1); the working belief-test form is `holds believes … from self`
  // on a maintain goal's `holds`, shown on KeepCharged below.
  succeed when believes position(location)
}
goal KeepCharged(floor: Float) maintain {
  holds believes battery(?level) from self & level > floor
}
goal Survey(target_id: Str, location: Point) perform
```

| Kind       | Succeeds when                                       | Fails when                             | Re-adopted                                                                |
| ---------- | --------------------------------------------------- | -------------------------------------- | ------------------------------------------------------------------------- |
| `achieve`  | `succeed when` holds at a step boundary or turn end | no applicable untried plan remains     | no                                                                        |
| `perform`  | a plan body completes                               | no applicable untried plan remains     | no                                                                        |
| `maintain` | never ends unless dropped                           | a restorer fails (reported, not fatal) | a restorer is adopted when `holds` fails at turn end, subject to back-off |

`drop when` applies to every kind; when it holds, the intention ends as dropped and `GoalDropped` is
raised. A plan for an `achieve` goal whose body completes while `succeed when` does not hold counts
as a failed plan, as in Jadex and GOAL. Goal clauses are resolved in the adopting agent's scope, so
they may read its fields, parameters and beliefs.

A plan is named and bound to a goal. It may be declared with a single body or as a **multi-arm
plan** (P36) bundling multiple guarded alternatives under a single plan header:

```vagent
// Single-arm plan — the `where believes …` guard is checker-admitted,
// compiler-refused — phantom (§6.1); scalar guards over believed facts
// have no lowering outside `holds believes … from self` on `maintain`.
plan direct for Reach where believes battery(?level) & level > reserve_floor {
  follow([location])
}

// Multi-arm plan with where, case and default arms (P36)
plan RouteCargo for DeliverPackage(?pkg, ?dest) {
  // `<=` succeeds with its right operand or fails; `&` conjoins the goals. `emit …(args)` with a Call operand
  // is refused outright, and `emit E{f: v}` field values must be literals or
  // ground terms (§8.6 marshal discipline) — `pkg.id` does not marshal.
  where pkg.weight <= 5 & drone_available() => {
    achieve FlyTo(dest)
  },
  where pkg.weight > 5 & truck_available() => {
    achieve DriveTo(dest)
  },
  default => {
    emit DeliveryDelayed(pkg.id)
  }
}
```

Multi-arm plan declarations eliminate boilerplate goal signature duplication across strategies. Arms
are evaluated in declaration order. For an $N$-ary goal ($N \ge 1$), `case Pattern` matches against
the goal's argument payload (or tuple if $N > 1$), with bound pattern variables scoped strictly to
that arm's guard and body:

```vagent
plan ProcessTokenPlan for ProcessToken(?tok) {
  // `emit Name(arg)` with arguments is refused outright, and `emit E{…}`
  // record values must be literals or ground terms — `t` does not marshal
  // (§8.6 marshal discipline); `is_keyword(t)` is also an unqualified call
  // the scalar lowering cannot resolve (§8.5).
  case Token { kind: Ident, text: ?t } where is_keyword(t) => {
    emit KeywordFound(t)
  },
  case Token { kind: Ident, text: ?t } => {
    emit IdentifierFound(t)
  },
  default => {
    emit UnknownToken(tok)
  }
}
```

A multi-arm plan with $M$ arms compiles into $M$ sequential clause cells along the goal host's
`+d.clause` rank (`PlanName`, `PlanName$2`, ..., `PlanName$M`), ensuring `MetaRuntime::planNamed`
resolves the entry clause verbatim while permitting the intention scheduler to traverse all arms.

### 6.3 Adoption, selection and maintain goals

`adopt G(args)` creates an intention, appends it to `d.intention`, marks it ready, and returns its
id. Inside a plan, `achieve G(args)` creates a subgoal intention on the `d.subgoal` chain and
suspends the caller until the subgoal ends.

Plan selection takes the first plan in the plan list whose name is not in `tried` and whose guard
succeeds, evaluated bounded and isolated as a condition (§6.4). It runs when the intention is first
continued and after each plan failure, always in a later wake turn than the failure, so a goal
cannot spend one turn's fuel cycling through its plans. A goal with no applicable plan fails at
once: waiting for applicability is written with `await` inside a plan, with a maintain goal, or by
re-adopting from a `GoalFailed` handler.

**Intra-Turn Speculation Isolation & Arm Rollback (P36):** When executing an arm body within a turn,
the executor captures an arm-scoped arena mark and choice depth:

$$
m_{\text{arm}} = \text{arena.mark()}, \quad cp_{\text{arm}} = \text{vm.choiceStack().size()}
$$

If an arm body fails prior to irrevocable external commit (e.g. subgoal failure, expired deadline,
or explicit `#Fail`), the executor executes `vm.cut(cp_{\text{arm}})` before calling
`arena.release(m_{\text{arm}})`. This rolls back speculative arena cells and un-stages any pending
`+d.outbox` entries before advancing to the next untried arm, preventing phantom message
transmission across branches or choice stack / trail desynchronization.

**Untried Arm Reconsideration in Intention Scheduler:** When an arm body fails during execution, the
failure does not fault the actor. The executor appends the failed clause cell to the intention's
`tried` rank along `+d.step`. The scheduler calls `MetaRuntime::selectClause` passing the updated
`tried` set. If an untried arm matches along `+d.clause`, the intention's `plan` field is updated,
`step` is reset to 0, `faulted` is cleared, and `ready` is set to 1, maintaining `bodyName`
consistency. If no untried arms remain, execution escalates to the standard goal failure ladder
(`GoalFailed`).

Adopting a maintain goal creates a **goal intention** of kind `maintain` that stays on `d.intention`
until dropped and never runs a plan itself. Its **restorer** is its subgoal, drawing on the same
plans; a restorer succeeds when the goal's `holds` holds again (tested like `succeed when`, §6.4)
and fails when its plans run out or a plan completes with `holds` still failing. At the end of every
turn, each maintain intention whose `holds` fails, that has no restorer and no `blocked_until` in
the future, gets one. A restorer that fails or is dropped sets `blocked_until` to now plus
`vagent.maintain_backoff`, and only time clears it: belief events on `holds` predicates would clear
it at the rate of the percepts that raise them. When a restorer ends, its goal intention records the
outcome and sets the back-off on failure; it never resumes a plan of its own. Because the base is
closed-world, `holds` fails before the beliefs it reads exist, so a program adopts a maintain goal
once the beliefs it watches are present (§12.3).

### 6.4 Commitment and reconsideration

vagent implements **single-minded commitment**. An intention keeps its goal until the goal succeeds,
its `drop when` holds, or no applicable plan remains. These conditions are checked when the
intention resumes and in the settle loop of every turn (§4.2 step 6) for every live intention,
including those waiting on a subgoal, a message or an `await`. At a reconsideration boundary,
`drop when` is checked before `succeed when`, as `continue(i)` below shows: dropping wins when both
hold. Blind and open-minded modifiers are deferred (U-A5).

Three rules keep reconsideration safe:

- **Isolation.** Each condition (and each `where`, and each await guard) runs under its own choice
  point with a fuel slice (`vagent.condition_fuel`). A condition that fails is "does not hold". One
  that runs out of fuel or violates a contract is "unchanged" (no drop, no success, no restorer) and
  raises `ConditionFault{intention, cause}` once, recording the condition in `faulted` until it next
  evaluates cleanly. So one faulty condition cannot fail the turn, and does not raise an event every
  turn.
- **Effects in flight.** `succeed when` is not tested while the intention waits on an effect,
  because the plan owns the action; it is tested when the effect ends.
- **Drop takes effect at a boundary.** A plan that drops itself or an ancestor finishes its current
  statement; the intention then ends as dropped in the settle loop, and the statement's staged
  entries stand, as at any statement boundary.

Dropping an intention drops its subgoals, sends `cancel` for a delegated goal, and stages the host
binding's `cancel` for an effect in flight. Dropping only a subgoal makes its parent's `achieve`
fail with cause `dropped`, so the parent's `else` runs. Blind and open-minded commitment are not
offered (U-A5).

### 6.5 The deliberation cycle

The language-level selection rules are fixed within each source. The owed P4 adapter policy
arbitrates between mailbox work and local host/timer/ready work (§11.1); this section does not
assert a completed cross-source scheduling algorithm.

- **Event order within a source** is FIFO mailbox order, and arrival order for host deliveries.
  There is no priority mailbox (§13).
- **Option selection** is §6.3.
- **Intention selection** is ready order (§5.6): oldest ready first, one per wake turn.

```text
turn:
  match source:
    Event(e) | Performative(e) | Percept(e):
      for each intention whose await matches e (guard isolated, with the intention's frame):
        copy e or the bindings into its waiting; mark it ready
      for handler in merged handlers(e) (§5.7):
        under the handler's own choice point:
          if guard succeeds and body succeeds: cut, keeping writes
          else: release, undoing writes and staged entries
        if e was consumed: break
    Initialize | Ready(i) | Reply(i, v) | EffectDone(i, r) | EffectFailed(i, c) | Timer(i):
      run Initialize's handlers, or continue(i)
    Down(child):
      raise ChildDown(child); fail intentions waiting on child
  settle: repeat until nothing changes, within belief_event_depth rounds
    dispatch every event on d.pending as above
    reconsider every live intention; check maintain goals     -- §6.4, isolated

continue(i):
  if drop-when holds: end i as dropped
  if i is achieve, not waiting on an effect, and succeed-when holds: end i as achieved
  if i has no plan: select one (§6.3); mark i ready; return
  run i's plan from i.step to the next suspension point or the end of the body
    suspension point: record step, frame, waiting; clear ready; return
    end of body:      achieve re-tests succeed-when; perform succeeds
    failure:          add the plan to tried; clear plan; raise PlanFailed; mark i ready
  ending i: unlink it; if it has a parent intention, mark the parent ready with SubgoalEnded;
            if it has a delegator, stage outcome; raise GoalAchieved, GoalFailed or GoalDropped
```

Awaits are matched before handlers, so `consume` does not hide an event from an await. Between
suspension points a plan segment runs alone, so beliefs and fields cannot change under it.

`priority` orders handlers within a turn. A handler cannot interrupt an intention, because they run
in different turns; it can **drop** one. Worst-case reaction latency is therefore the queue length
times the turn time; no fast lane is provided. U-A11 records the deferred urgency design and
corrects the assumption that the adapter can reorder queued wire events. `pumpOne` selects the
private FIFO head before the executor sees it. Host/ready/timer arbitration under P4 is required
baseline adapter design (§11.1), not an urgency feature.

`consume` stops lower handlers seeing the event, as Jason's one plan per event does; without it, all
matching handlers run, as in SARL. An event no handler and no await matches is counted in `$stats`.

### 6.6 Suspension points

| Statement                                                    | Waits for                              | Resumed by                                    |
| ------------------------------------------------------------ | -------------------------------------- | --------------------------------------------- |
| `achieve G(args)`                                            | the subgoal intention to end           | `SubgoalEnded`                                |
| `achieve G(args) by a within d`                              | the delegate's outcome or refusal      | `outcome`, `refuse`, or the deadline          |
| `x := ask a.q(args) within d`, `let x := ask …`              | the answer                             | the reply, or the deadline                    |
| `await t [g] within d`                                       | a fact matching term `t` and guard `g` | a belief event, or the deadline               |
| `await E as e [g] within d`                                  | an event of type `E` passing `g`       | the dispatcher, or the deadline               |
| `m(args)`, `x := m(args)`, `let x := m(args)`, `m` an effect | the host's result                      | `EffectDone`, `EffectFailed`, or the deadline |
| `yield`                                                      | nothing; lets other work run           | its own ready mark                            |

A deadline is required on every wait for something outside the agent; for an effect it is declared
on the capacity method, and the checker rejects an `effect` method without `within`. An elapsed
deadline fails the statement; `else e` supplies a value or recovery, with `cause` bound. When a
delegated `achieve` or an effect times out, `cancel` is staged to the delegate or the host binding.
A reply, completion or event that arrives for an intention that has ended is dropped and counted in
`$stats`.

An effect call's recovery is allowed on a complete plan-block statement: `read() else recover()`,
`value := read() else 0`, or `let value := read() else 0`, when `read` resolves to an effect.
Recovery runs for the host-reported failure or elapsed deadline, with `cause: Str` in scope. A
needed result requires the recovery value to have the effect's result type; a bare statement
discards both results. Recovery handles the failed wait, not a physical action already performed. It
does not make cancellation stronger than best effort. Handlers stage effects without waiting and
receive `EffectFailed`; they cannot use this recovery form. Ordinary non-effect calls cannot use it
either.

This statement-level form does not consume an enclosing `if`'s `else`:
`if c then value := read() else value := 0` retains its conditional meaning. To recover the effect
inside that branch, write `if c then { value := read() else 0 } else { value := 0 }`. The same
explicit block is required inside a `while` or `for` expression body. Recovery on `achieve`, `ask`
and `await` retains the nearest-unmatched-`else` rule of §8.9. Suspension through `<-`, through an
initializer containing an `if`/block, or inside an operand remains refused; extract the wait into
its own permitted statement.

`await t [g]` tests the belief base first and succeeds at once if a fact matches `t` and passes `g`;
otherwise it waits for a belief event that does. `await E as e [g]` sees only events that arrive
after the suspension. In both cases the matched event or bindings are copied into the intention's
`waiting` at match time, so the resumed statement reads that copy, not the event cell that the
matching turn unlinked or a fact retracted since.

The compiler accepts a suspension point only where V4 can describe the whole state: a statement of a
plan body, or a statement in the `then`, `else` or `do` body of an `if`, `while` or `for` that is
itself at such a place. The step path is the list of statement ordinals down to it. A `while`
resumes by re-testing its condition from frame variables; a `for` over a list or range keeps the
list and index in the frame. A `for believes` loop may not contain a suspension point. A suspension
point inside an expression (an operand of `&`, `|`, a comparison or a call, such as `f(spectra(t))`)
is a compile-time error, because choice points do not survive a turn (V2). The diagnostic should
show how to extract the wait into its own plan statement and use its resulting local afterward. A
belief loop that must wait can snapshot matching values into a list and iterate the list, or adopt
one goal per item. (The `for believes`/`findall` forms themselves are checker-admitted but
compiler-refused — phantom, §6.1 — so this rewrite is doubly deferred until the query lowering
lands.) These rewrites retain bounded statements; arbitrary suspension would need the separate
continuation/undo design of U-A7.

### 6.7 Failure

| Outcome            | Cause                                                              | Handled by                                                                           |
| ------------------ | ------------------------------------------------------------------ | ------------------------------------------------------------------------------------ |
| expression failure | a generator ran dry                                                | the enclosing `&`, `\|` or `if`; at statement level, the statement fails             |
| statement failure  | a failed bounded expression, `fail`, an elapsed deadline           | the statement's own writes and staged entries are undone; its block fails            |
| handler failure    | its block failed                                                   | the handler's choice point is released: all its writes and staged entries are undone |
| plan failure       | the body failed, or it ended with `succeed when` unmet             | `PlanFailed` raised; another plan is selected in a later turn                        |
| goal failure       | no applicable untried plan remains                                 | `GoalFailed` raised; a parent's `achieve` fails; a delegator is told                 |
| effect failure     | the host reports failure, or the deadline elapses                  | in a plan, the suspended statement fails; from a handler, `EffectFailed` is raised   |
| delivery failure   | a message stays incomplete past its horizon (§7.3)                 | `DeliveryFailed` raised; an `ask` or delegated `achieve` fails                       |
| refusal            | the receiver's `accepts` refused a delegated goal                  | the delegating `achieve` fails at once with cause `refused`                          |
| remote fault       | the receiver of an `ask` or delegation failed hard                 | the waiting statement fails at once with cause `remote_fault`                        |
| contract violation | `requires`/`ensures` on a method                                   | as statement failure, with cause `contract`; never stops the agent                   |
| condition fault    | a condition ran out of fuel or broke a contract                    | `ConditionFault` raised once; the intention's state is unchanged (§6.4)              |
| hard failure       | fuel, cycles, scratch bytes or settle rounds exhausted in the turn | the turn is undone; recovery (§4.2)                                                  |
| child loss         | `ActorDown` for a monitored remote child, or `ChildStopping`       | `ChildDown` or `ChildStopping` raised; intentions waiting on that child fail         |

Handlers and plans fail differently. A handler runs under one choice point, so a failed handler
leaves no trace. In a plan each statement has its own choice point (V13): when a statement fails,
only its own writes and staged entries are undone (everything since its choice point, including
nested blocks and calls), and the failure leaves the plan body for the plan-failure path without
touching earlier statements, in this turn or earlier ones. That is what makes
`emit SurveyFailed{...}` followed by `fail` work in §12.3, and it is why a plan that fails after an
effect starts the next plan from the world and the beliefs as they now are. In a handler or method
body, a failing statement's alternative is `#Fail`, so the failure propagates to the handler's or
the caller's choice point.

______________________________________________________________________

## 7. Communication and perception

### 7.1 Performatives and questions

| vagent form                               | Kind      | Receiver's default handling (`std:agent`)                                                                                                                          | Reply awaited         |
| ----------------------------------------- | --------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------ | --------------------- |
| `emit E{...} [in s] [for r]`              | `event`   | user handlers and awaits for `E`                                                                                                                                   | no                    |
| `tell a fact`                             | `tell`    | add the sender as a source of `fact`; `+` handlers if new                                                                                                          | no                    |
| `untell a fact`                           | `untell`  | remove the sender as a source of `fact`                                                                                                                            | no                    |
| `achieve G(args) by a within d`           | `achieve` | if `accepts(sender, goal_name)` succeeds, adopt `G` with the sender as delegator; else stage `refuse`; ignored if `$cancelled` holds its id                        | `outcome` or `refuse` |
| (staged when a delegated wait ends early) | `cancel`  | drop the intention adopted for that correlation id; if none yet, remember the id in `$cancelled` for `send_retries × send_retry_interval`                          | no                    |
| (staged when a delegated intention ends)  | `outcome` | `{correlation, status, cause}`; resumes the delegating `achieve`; dropped if cancelled                                                                             | no                    |
| (staged by `accepts` failing)             | `refuse`  | `{correlation}`; fails the delegating `achieve` with cause `refused`                                                                                               | no                    |
| `stop a [keeping children]`               | `stop`    | accepted from the parent only: run `on Destroy`, reap or keep children, then stop (§4.5)                                                                           | no                    |
| `x := ask a.q(args) within d`             | `ask`     | run the receiver's `answer q`, read-only; its value is the turn result                                                                                             | the answer            |
| `spawn A(args) [in s]`                    | `spawn`   | local or remote actor spawn under delegated capability (P2); **today the call arguments are silently dropped** — only the agent name and `in` scope marshal (§8.6) | no                    |
| `spawn image(root, grant)`                | `spawn`   | dynamic image spawn from in-arena `Cell` or store `MicroVersion` (P29, P38); **specified but unlowered** — see below                                               | no                    |

Every `ActorSend` is answered by the runtime with an `ActorDeliverValue` carrying the receiver's
turn result. For `ask` that result is the answer, or a typed fault. For other kinds the sender's
adapter completes the reply without running user code; it still costs one short message turn (§15).

#### Dynamic Image Spawning (`spawn image`, P29/P38)

> **Specified but unlowered.** The pipeline below is design intent (P29/P38): the current lowering
> reads only the callee identifier `"image"` and the `in` scope, records `name = "image"`, drops
> `root`/`grant` and never maps the `as`/`with` clauses — there is no image-spawn path in
> `decls.cpp`/`compiler.cpp` today. The examples are also expression-position uses
> (`let pid := …!`), which the scalar preflight refuses; `spawn` lowers only as a hoisted statement
> or `:=`/`let` RHS.

In addition to static agent declarations, VAgent supports dynamic actor instantiation from an
emitted code manifold:

```vagent
// Spawning from an active in-arena graph (promotes and anchors):
let pid1 := spawn image(graphRoot, grant)!

// Spawning from an immutable store microversion across Spool-Mesh boundaries:
let pid2 := spawn image(@2a4, grant)!
```

Dynamic image spawning accepts either an in-arena `Cell` root or an immutable `MicroVersion`
literal. When given an in-arena `Cell`:

1. `MetaRuntime::validate` audits the opcode graph, ensuring band validity, slot arities, and jump
   bounds.
1. Intra-image targets are marked with `+d.mesh.relocation -> "cell"`, and `extraRoots` is harvested
   containing `d.dims` and relocation targets.
1. `std:zigzag:promote` commits the image into an immutable store microversion.
1. P16 slot restatement rewrites opcode target handles.
1. `Store::rebuildManifold(version)` constructs a `Manifold` anchored in the runtime `ImageCache`.
1. `MeshActorRuntime::spawn` instantiates the actor under the provided `ActorGrant`.
1. A cooperative P4 wake (`runtime.wake(childPid)`) is queued, returning
   `Result<ActorPid, ActorError>`.

When given a `MicroVersion` (e.g. `@2a4`), steps 1–4 are bypassed as the program is already sealed;
the runtime anchors the rebuilt manifold directly from the store. This preserves strict Spool-Mesh
actor isolation: distributed compiler swarms exchange unforgeable `MicroVersion` identities, never
leaking ephemeral in-arena `Cell` pointers across actors.

A **question** is declared once, top-level, like a predicate: `question stock(item: Str): Int`. An
`answer` in an agent or behavior implements a declared question with the same signature, and
`ask a.stock(item)` is checked against the declaration, so argument and result types are static
though an `Agent` value carries no interface. An agent with no `answer` for an asked question
replies with the fault `unanswered`.

`answer` bodies are read-only, transitively through every method they call: no field write, no
belief change, no message, spawn, adoption, installation or effect. The answer must fit 32 KiB.

`accepts(sender: Agent, goal_name: Str)` is a capacity every agent has (`std:agent`'s `Accepts`).
Its default skill accepts delegation from the parent and from children, and refuses everything else.
It sees the goal's name only; a delegate that must refuse on arguments does so by failing its plans,
which reports `outcome` with status `failed`.

### 7.2 Scopes

`emit E{...}` goes to `outer`. `in s` names a space: `inner`, `outer`, or a space value from
`std:agent`. `for r` restricts delivery to one name or a list of names, which must be members or the
host of that space (`outer` when `in` is absent). The emitter does not receive its own emission.

### 7.3 Delivery

A sent message is complete when its reply, a write-set delivery or an `ActorDown` for it arrives.
Until then it blocks the sender's checkpoint. A message can stay incomplete for ever: refused with
`MailboxFull`, sent to an unknown or expired receiver, accepted by a receiver whose lease then
ended, or overtaken by an `ask` deadline. Neither `send` nor `retry` can resend an acknowledged
delivery (both return early once `acknowledged` is set), so P2 adds `redeliver(requestId)`. The
adapter:

- redelivers a message whose reply has not arrived every `vagent.send_retry_interval`, whether or
  not it was acknowledged; a receiver that already handled it re-emits its stored reply;
- after `vagent.send_retries` redeliveries, or when the waiting statement's deadline elapses,
  abandons the delivery through P2 and raises `DeliveryFailed`.

**Floors.** Every envelope carries the sender's floor: the smallest id it is still redelivering, so
every id of that sender below the floor is complete or abandoned. A receiver forgets remembered ids
from that sender below the floor (P3), and drops an id below the floor as a stale duplicate. An id
above the floor is never windowed out, however late it arrives, so the lack of ordering loses
nothing.

A local spawn uses `spawn()`, which creates no delivery. A remote spawn is an `ActorSpawn` sent
through `send`; P2 makes its `ActorSpawnAck` complete it, which the runtime does not do today.

There is no ordering guarantee: the runtime does not number messages. Each event carries its
emitter's ordinal, so a receiver can detect gaps; the adapter does not reorder.

### 7.4 Liveness

No vagent construct waits inside a turn, and every wait on something outside the agent has a
deadline (§6.6), so a cycle of agents waiting on each other ends when the first deadline elapses.

### 7.5 Perception

Percepts come from native skills. A host driver posts an event of a declared type for its agent
through the adapter, which queues it as a host delivery and asks for a wake turn. Handlers turn
percepts into beliefs:

```vagent
// `b.level` is a field read — it does not marshal, so this statement degrades to a
// silent stub today (§8.6 marshal discipline); the ground-term form is
// `revise battery(7)`.
on Battery as b { revise battery(b.level) }
```

Host deliveries take no mailbox slot and need no reply. They are not in the checkpoint, so the
adapter hands them all to the agent before it checkpoints, and a crash loses undelivered ones; a
driver re-reports its state periodically for that reason.

______________________________________________________________________

## 8. The surface language

### 8.1 Lexical structure

- Comments: `//` to end of line, and `/* ... */`, not nesting.

- Identifiers: `[A-Za-z_][A-Za-z0-9_]*`. Types, events, goals, agents, behaviors, skills and
  capacities are `PascalCase`; predicates, questions, fields, locals and methods are `snake_case`.
  The checker rejects a `PascalCase` name that is not a type and a `snake_case` name that is one, so
  `Name {` is always a record literal and `name {` never is. `_` alone binds nothing. `$` begins
  reserved field names, which user code cannot declare or assign.

- Literals: integers (`42`, `1_000`, `0x2A`), floats (`3.5`, `1e-3`), strings (`"..."` with `\n`,
  `\t`, `\"`, `\\`, `\u{...}`), `()`, `none`, durations (`250ms`, `2s`, `5min`), the `cells"..."`
  prefixed string of §8.7, and **`MicroVersion` literals** (P38). The prefix is part of one token:
  `cells "##"` is an identifier followed by a string, and any other prefix on a string literal is a
  syntax error.

- **MicroVersion Literals (`@<id>`, P38)**: `TokenKind::At` (`@`) followed by an alphanumeric
  identifier. Validated against Nelsonian OSMIC rules via `MicroversionId::parse`. Valid literals
  include `@0` (genesis), `@1`, `@2` (trunk states), `@2a4` (branch states), `@2a4b1` (sub-branch
  states), and `@HEAD` / `@head` (working head). Invalid microversion syntax emits compile-time
  fatal diagnostic `E105: Invalid MicroVersion literal syntax: '@<text>'`.

- **Punctuation and Sigils (P33, P35)**:

  - `?ident`: `TokenKind::LogicVariable` for logic/unification variables in belief patterns and
    pattern match bindings.
  - Standalone infix `?`: `TokenKind::Scan` for inline string scanning (`subject ? scan_expr`).
  - `...`: `TokenKind::Ellipsis` for list spread patterns (`[?head, ...?tail]`) and range
    extensions.

- `<-` is one token, so `a<-1` is an assignment; the checker warns when `<-` has no space before it.

- Statement termination: a newline ends a statement when the last token can end one (an identifier,
  a literal, `)`, `]`, `}`, or a keyword such as `yield`). A line that begins with `&`, `|`, `++`,
  `+`, `/`, `%`, a comparison, `.`, `?`, `to`, `by`, `then`, `else` or `do` continues the previous
  statement. A line that begins with `-`, `*`, `!`, `(`, `[` or `{` begins a new one, because those
  can start an expression. Newlines inside `( )`, `[ ]`, a record literal's `{ }` or a block are
  whitespace. `;` separates or terminates statements identically to newline `\n`. **The semicolon
  NEVER denotes disjunction (P34)**. Outside blocks, newlines are whitespace: declaration headers
  may span lines, and top-level and member declarations need no separator.

- Keywords. Reserved everywhere:

  ```text
  achieve adopt agent and answer ask await behavior believe believes by capacity case consume def
  default do drop effect else emit event extends fail findall for forget goal if implements import
  in install key let Map match mount native none not on plan predicate question record return
  revise self skill spawn stop tell terminate then to uninstall unmount untell uses var where while
  with within yield
  ```

  Contextual, reserved only in the position that uses them: `as`, `children`, `ensures`, `from`,
  `holds`, `inner`, `keeping`, `maintain`, `module`, `occurrence`, `outer`, `parent`, `perform`,
  `preempts`, `priority`, `requires`, `succeed`, `when`, plus the prefix forms `splice`, `static`
  and the `scan … with` opener (§8.9). After `.`, in a field declaration and as a record-literal
  key, any word is accepted, so `f.goal` and an event field named `to` work, and `import std:agent`
  parses. Parameters and locals must be identifiers, because a parameter named with a keyword could
  never be read.

- `d` is reserved for dimensions: `d.step` is the dimension of that name, `-d.step` and `~d.step`
  the dimension with a way along it, and no declaration or binding may be called `d`. After `.` it
  is a field like any other word, so a record may have a field `d` and `x.d.y` reads one.

- Braces that stand for an operand are a shape literal, `{ +d.step: 2, !d.tag }`, when they open
  with a dimension, `!` and a dimension, or a lone `*` or `!*`, or when a comma follows their first
  expression; otherwise they are a block. The braces of a body are always a block, so a method that
  answers a shape has two pairs: `def due(): Cell { { +d.due } }`. A field may start with one,
  `var due: Cell := { +d.due }`, though it calls another module: the first turn makes it, before any
  member form runs (§8.3). `view(c, { d.x <=> d.y, +d.n := size })` sees a cell through a shape,
  where `:=` names a def or an import that takes the cell, or gives a literal value, and
  `cells"$v/+d.x"` steps through it. The rules are in `vortex-hyperstructural-runtime.md` §7.2
  (`std:shape`).

### 8.2 Truth, failure and the Three-Tier Evaluation Hierarchy

Evaluation in VAgent is governed by the **Three-Tier Evaluation Hierarchy** (P34), separating
procedural control flow, goal-directed search, and relational Horn queries:

| Tier       | Category                      | Operators        | Semantics & VM Lowering                                                                                                                                                                                                 |
| :--------- | :---------------------------- | :--------------- | :---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| **Tier 1** | **Procedural Sequencing**     | `\n`, `;`        | Executes sequentially along `+d.spin`. Bounded by `#CutChoiceDepth`. Failure halts plan/handler.                                                                                                                        |
| **Tier 2** | **Goal-Directed Execution**   | `&`, `\|`, `not` | `&` chains successes; `\|` introduces backtracking choice points (`#Choice`); `not` is goal-directed negation yielding `Unit` (`#Fail`-driven). `!`-cut is descoped — prefix `!` is generation, not a choice-point cut. |
| **Tier 3** | **Relational Belief Queries** | `believes (...)` | Unification queries over `d.clause` ranks. Multi-predicate queries compose via Tier 2 `&` and `\|`. **Checker-admitted, compiler-refused — phantom** except `holds believes … from self` on `maintain` goals (§6.1).    |

#### Tier semantics

- `a < b` produces `b` or fails; `a == b` produces `b` or fails. Comparison does not chain: write
  `a < b & b < c`. `==` compares values of one static type; `1 == 1.0` is a type error.
- There is no `Bool`, `true`, `false`, `and` or `or` (4.1). A condition tests only whether an
  expression succeeds, never the value it produces. A yes-or-no fact is a nullary predicate, and a
  `def` used as a test succeeds or fails. `not e` succeeds with `()` when `e` fails.
- `&` is goal conjunction: `e1 & e2` evaluates `e2` for each result of `e1` until `e2` succeeds. `|`
  is alternation (`#Choice`).
- Reading a place that may be empty (a `var` or annotated plan `let` initialised to `none`, or the
  implicit `source`, `space` and `parent`) fails while it is empty, so `if courier then …` tests it
  and `courier | fallback` reads it with a default. Assigning `none` empties it again (§8.7).
- Prefix `!e` is **generation**, distinct from the descoped `!`-cut. **Checker-admitted,
  compiler-refused — phantom:** the `List<T>`/`Str` arms (type `T`/`Str`) have no scalar-lowering
  path; the prefix `*` size operator is likewise checker-admitted but compiler-refused (§8.4).
- There is no postfix `?` or `!`, `?.`, `??` or `Some` pattern (4.1).
- A statement is bounded: its first result is taken and its choice points are cut (V13,
  `#CutChoiceDepth`). A failing statement fails its block. A block's value is its last statement's
  value, or `()`.
- `if c then e` without `else` is total: when `c` fails, the `if` succeeds with `()`, and `e` must
  have type `()`. The failing form is `if c then e else fail`.
- Conditions are pure. A guard, `where`, goal clause, contract, and the condition of an `if` or
  `while` may not contain an action of §8.6, an assignment or an effect call, and may call only
  `def`s the checker has found pure (no action, assignment or effect in them or anything they call).
  So mistyping `believe` for `believes` in a condition is a compile-time error.
- `a to b` includes `b`. `for x in e do body` evaluates `e` once, bounded, to a list, range or map,
  and runs `body` for each element with no choice point between iterations. `body` is bounded each
  time. The loop fails if `body` fails. There is no `break`; an early exit is a `while`.
- A place that may be empty (§8.3) read in an expression succeeds with its value or fails when it is
  empty. So `if timer then …` tests whether it holds a value and `not charging` succeeds when it is
  empty. Assigning a `T` stores the value, and assigning `none` empties it. There is no optional
  type: a value is never empty, only a place.
- `fail` and `return` have no value; they may stand wherever any type is expected.
- `x := e` and `x <- e` succeed with `()`, so chained assignment is a type error. `for` and `while`
  succeed with `()`. The arms of `if c then a else b` have a common type, with `fail` and `return`
  matching any; an `if` in statement position may have arms of any type, whose values are discarded.
  So `if not charging then charging := adopt …` is well typed.

### 8.3 Indexing, positions and assignment

#### Indexing (P31, amended)

VAgent counts positions from 1 for strings, lists and tuples. Lists are Vlog cons terms (`.`(head,
tail), ending in structural nil). The VM's positional ops count from 0, and VAgent translates its
1-based operands when it lowers; the base is the frontend's choice, not the VM's. Tuple elements
keep the materialized rank and are read by position from 1.

```text
List of length N:    xs[1] ... xs[N]
String of length N:  s[1] ... s[N]      (s[-N] ... s[-1] from the tail)
```

1. **Lists**: valid indices are $\{1, \dots, N\}$. A negative index or one at or past the end fails
   goal-directed evaluation (`#Fail`), participating in backtracking or recovering via `else`:

   ```vagent
   let first := arr[1] else fail
   ```

   Scalar list indexing has no negative wrap and no append position. A literal 0 list subscript is
   `E101`, like a string's.

1. **List slices**: `xs[a..b]` is 1-based and inclusive, like `for i in a..b`. Its length is
   $b - a + 1$; $b = a - 1$ gives the empty list; a bound outside $1..N$ fails. Negative bounds
   count from the end: `xs[-2..-1]` is the last two elements. The lowering translates the bounds to
   the VM's 0-based `#RANK_SLICE`; the VM itself has no from-end policy.

1. **Strings**: valid indices are $\{1, \dots, N\}$ and negative indices count from the tail:

   ```math
   \text{effective}(k) = \begin{cases} k & \text{if } k > 0 \\ N + 1 + k & \text{if } k < 0 \end{cases}
   ```

   `s[-1]` is the last character. A literal `s[0]` is the compile-time fatal diagnostic
   `error[E101]: 1-based indexing violation: index 0 is invalid in 1-based indexing`; a dynamic 0
   emits VM `#Fail`. String slices are inclusive: `text[1..3]` yields characters 1, 2 and 3 and
   `text[2..-1]` yields from character 2 to the end.

   The runner dialect (`vagent check-runtime`, `run --engine=runtime`) counts the same way. Its
   `s[i]`, `xs[i]` and `xs[i] := v` are 1-based, `s[i]` and a string slice `s[lo to hi]` (inclusive)
   wrap negative positions from the tail, a list position does not wrap, and a position outside the
   collection fails the handler. A literal 0 subscript or slice bound is the checker error
   `InvalidPosition`. The dialect slices strings only.

1. **Scanning Position vs Subscript**: Inter-character scanning positions in string scanning span
   $[1, N+1]$. `tab(0)` (or any non-positive target) wraps to the end position — the legacy Icon
   `tab(0)` idiom — and `tab(str_len(subject()) + 1)` reaches it explicitly. `tab_end` is
   checker-admitted but compiler-refused (phantom, §8.9); `subject().len()` is not a method — use
   the `str_len` builtin. `byte_at(s, i)` is a deliberate 0-based exception to 1-based string
   indexing: it reads byte `i` in $[0, size)$ and yields `none` outside (§10.1).

#### Positions and Assignment

`x := e` assigns irreversibly. `x <- e` assigns reversibly: if control backtracks past it within the
statement, the old value returns. Here "irreversibly" is scoped to the bounded statement's search:
its first result is retained and its alternatives are cut. It does not bypass an enclosing undo
boundary. A failed enclosing statement, handler or turn still restores a `:=` write (§§4.2, 6.7);
both assignment forms use the trailed field write of §5.8. `let x := e` declares a local.
`let Pattern := Expr else Block` destructures patterns (P30). `var x: T := e` declares a field and
requires an initial value, evaluated pure after the agent's parameters are set and before member
forms run. A field initialised to `none`, as in `var courier: Agent := none`, is a place that may be
empty, and so is a plan's `let` annotated with a type and initialised to `none`. No other place may
be empty: record and event fields are always present, a `def` cannot produce `none`, and an
unannotated `let x := none` is rejected. Targets are places: a local, a field, or a field or index
of one.

A position is **bounded** if it is a statement, or the `then`, `else` or `do` body of an `if`,
`while` or `for`, or the recovery `else` of an `achieve`, `ask`, `await` or permitted effect
statement (§6.6), whose own position is bounded. Every other position is **speculative**: an operand
of `&`, `|`, `to`, a comparison or a call, or anything inside one. A write or staged action in a
speculative position is undone if control backtracks over it.

| Construct                                                                                                                                   | Allowed in                                                                                                                |
| ------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------- |
| `<-`, `emit`, `tell`, `untell`, `believe`, `forget`, `revise`, `spawn`, `adopt`, `install`, `uninstall`, `mount`, `unmount`, `drop`, `stop` | any position in handler, plan and method bodies, except conditions (§8.2); undone with a backtracked branch               |
| `:=`, `consume`, `terminate`, `return`                                                                                                      | bounded positions only                                                                                                    |
| effect call                                                                                                                                 | plans: suspension positions; handlers: bounded positions, staged without waiting; never in methods, conditions or answers |
| `achieve`, `ask`, `await`, `yield`                                                                                                          | plans, suspension positions only (§6.6)                                                                                   |

### 8.4 Precedence

Operator precedence is strictly ordered across 10 non-overlapping levels (P33, P34). Binary
operators associate left unless marked.

| Level | Category                 | Operators                        | Notes                                                                                                                                                          |
| ----- | ------------------------ | -------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 1     | Assignment (Lowest)      | `:=`, `<-`                       | right-associative                                                                                                                                              |
| 2     | Infix String Scanning    | `?`                              | above assignment, below choice; `s ? e1 & e2` parses as `s ? (e1 & e2)`                                                                                        |
| 3     | Alternation / Choice     | `\|`                             | introduces choice points (`#Choice`)                                                                                                                           |
| 4     | Goal Conjunction         | `&`                              | chains goal-directed successes                                                                                                                                 |
| 5     | Equality & Comparison    | `==`, `!=`, `<`, `<=`, `>`, `>=` | non-associative; compares static types                                                                                                                         |
| 6     | Range Construction       | `..`, `to` … `by`                | inclusive interval / loop range                                                                                                                                |
| 7     | Additive & Concatenation | `+`, `-`, `++`                   | `++` concatenates strings and lists                                                                                                                            |
| 8     | Multiplicative           | `*`, `/`, `%`                    | arithmetic                                                                                                                                                     |
| 9     | Unary                    | `-`, `!`, `*`                    | prefix `-e` negation; prefix `!e` generation (phantom today); prefix `*` size (phantom). `not` is **not** here — it binds at the comparison level (note below) |
| 10    | Primary (Highest)        | call `()`, `[]`, `.`             | lists, strings and tuples subscript from 1                                                                                                                     |

`not` binds its operand at the **comparison level** (level 5), not at unary level: `not x == 2 | 3`
parses as `(not (x == 2)) | 3`. The prefix `*` "size" operator is checker-admitted but
compiler-refused (phantom); use `str_len`/`len`-style builtins or the map `len` method instead.

Under this hierarchy, `s ? tab(a) & tab(b)` parses naturally as `s ? (tab(a) & tab(b))` without
requiring manual parentheses. Choice points from generators are cut at statement boundaries
(`#CutChoiceDepth`).

### 8.5 Declarations

A fragment; the events it uses are declared elsewhere, and the literals stand for values a real
program takes from parameters or settings.

```vagent
predicate at(key who: Agent, x: Float, y: Float)
question heading(): Float

event TargetDetected { target_id: Str, distance: Float }
event Alarm extends TargetDetected { level: Int }

capacity Navigation {
  effect def move(speed: Float, heading: Float) within 30s requires speed >= 0.0
  effect def stop_engines() within 2s
}

native skill ThrusterNav(max_speed: Float) implements Navigation

behavior ObstacleAvoidance(threshold: Int) {
  uses Navigation
  on CollisionWarning as w where w.threat > threshold priority 1 {
    // `stop_engines()` is an unqualified capacity-method call — the checker
    // resolves it through `uses`, but scalar lowering refuses it (§8.5);
    // `Navigation.stop_engines()` is the lowered form, and its args must be
    // literals or named calls. `w.obstacle_id` is a field value that does
    // not marshal — `emit` record fields take literals or ground terms only.
    stop_engines()
    emit ObstacleEvaded{obstacle: w.obstacle_id}
  }
}

agent PatrolDrone(threshold: Int, max_speed: Float) {
  uses Navigation
  // `install ThrusterNav(max_speed)` marshals args like a call — `max_speed`
  // is a variable and does not marshal (§8.6); literal args lower.
  install ThrusterNav(max_speed)
  behavior ObstacleAvoidance(threshold)
  var targets_seen: Int := 0
  var bearing: Float := 0.0

  answer heading(): Float { bearing }

  on TargetDetected where occurrence.distance < 50.0 {
    targets_seen := targets_seen + 1
    // `occurrence.target_id` is a field value — does not marshal; the emit
    // degrades to a silent stub (§8.6).
    emit TargetLogged{target: occurrence.target_id}
  }
  on +at(?who, ?x, ?y) where who == self {
    // `x`/`y` are pattern-bound variables — do not marshal; silent stub.
    emit Relocated{x: x, y: y}
  }
}
```

A handler binds the event as `occurrence`, or as the name after `as`, and reads fields by name.
Declaration guards use `where` (P35). A belief handler's trigger is a term whose `?` variables bind
the fact's arguments; it takes no `as`. The checker's name resolution for a bare call: the agent's
or behavior's own `def`s, then methods of used capacities (qualified as `Navigation.move(...)` when
two define the name), then `std:agent` functions and capacities, which every agent uses without
declaring them. **The scalar lowering implements only the first and last steps** — it resolves calls
against member `def`s and stdlib imports, so an unqualified capacity/effect/skill-method call
type-checks but refuses at lowering (checker-admitted, compiler-refused — phantom). Capacity calls
lower only in the qualified `Cap.m(...)` form, and only as a statement or `:=`/`let` RHS, with
literal or named-call arguments (§8.6 marshal discipline).

A `def` in an agent or behavior may leave out `: Type`. Its result type is then the type of the
value its block produces, its last expression, together with the value of every `return`; these must
agree, and a block that ends in a statement such as an assignment gives `()`. A caller sees the
inferred type exactly as if it were written. A recursive `def` must declare its result type, because
the type it would infer depends on itself. A capacity signature, a skill's implementation of one, a
native method and an `effect` method mean what they declare, `()` when `: Type` is omitted.

Creation order: parameters from the capability, then `var` initialisers, then `believe`, `install`
and `behavior` members in declaration order, then `on Initialize`. The same words used as actions
run when reached.

### 8.6 Actions

**Marshal discipline (current lowering).** Host-verb operands are marshaled into arena cells at
compile time, and the marshalers accept only **literals, fully ground `Term`/`Record` trees, and
named calls** — never variables, `self`, field reads, indexes, or computed expressions. Concretely:
`emit E{…}` takes an event name, a record literal, or a **nullary** call; its `in`/`for` targets and
record field values must be names or ground terms; `tell`/`untell`/`believe`/`forget`/`revise`/
`await`-term operands are ground terms only; `adopt`/`achieve`/`install`/`mount` and qualified
`Cap.m(...)` arguments are literals or named calls; every `within` deadline must be a `Duration`
literal. `spawn` marshals only the agent name and `in` scope — **call arguments are silently
dropped**. A statement whose operands fail to marshal degrades to a **silent stub segment**: the
named head lands, the graph is empty, and no diagnostic is emitted. Unqualified
capacity/effect/skill-method calls refuse at scalar lowering (§8.5), and `spawn`/verbs nested inside
an expression are refused by preflight. Member `def`/`answer` bodies have no host-verb spine: verbs
inside them emit unrecorded stubs. Where an example below uses a non-marshalable operand it is
annotated; treat unannotated variable-bearing verb operands as stubbed.

| Form                                         | Value       | Notes                                                                                                                                |
| -------------------------------------------- | ----------- | ------------------------------------------------------------------------------------------------------------------------------------ |
| `emit e [in s] [for r]`                      | `()`        | staged (V5); an event with no fields is written `Tick{}`; `r` is a name or a list; operands marshal per the note above               |
| `tell a fact`, `untell a fact`               | `()`        | staged; fact must be a ground term                                                                                                   |
| `believe fact`, `forget fact`, `revise fact` | `()`        | immediate in the arena; raise belief events (§6.1); fact must be a ground term — `?var` is marshal-refused                           |
| `spawn A(args) [in s]`                       | `Agent`     | staged; the name is known at once, the pid when the adapter spawns; **args are dropped today**                                       |
| `spawn image(root, grant)`                   | `Agent`     | dynamic image spawn from in-arena `Cell` or store `MicroVersion` (P29, P38); **specified but unlowered** (§7.1)                      |
| `adopt G(args)`                              | `Intention` | does not wait; args marshal as literals or named calls only                                                                          |
| `achieve G(args) [by a within d] [else e]`   | `()`        | suspension point; args marshal as literals or named calls; `within` must be a duration literal                                       |
| `x := ask a.q(args) within d [else e]`       | the answer  | suspension point; `q` is a declared question; args are ground terms, `within` a duration literal                                     |
| `await t [g] within d [else e]`              | `()`        | suspension point; binds `t`'s variables (P35); `t` is a ground term, `g` a `[…]`-bracketed pure guard, `within` a duration literal   |
| `await E as e [g] within d [else e2]`        | `E`         | suspension point (P35)                                                                                                               |
| `drop i`                                     | `()`        | ends an intention as dropped (§6.4); on an id that is not live, does nothing and succeeds; operand must be an `Intention`-typed name |
| `install S(args)`, `uninstall S`             | `()`        | §5.3; args marshal as literals or named calls                                                                                        |
| `mount B(args)`, `unmount B`                 | `()`        | adds or removes a behavior instance; args marshal as literals or named calls                                                         |
| `stop a [keeping children]`                  | `()`        | staged `stop` to a child; its children are reaped unless kept (§4.5)                                                                 |
| `terminate [keeping children]`               | `()`        | after this turn, run `on Destroy`, reap or keep the children, and stop (§4.5)                                                        |
| `return [e]`                                 | none        | leaves the method, answer or `def`                                                                                                   |
| `yield`, `consume`, `fail`                   |             | as §8.3                                                                                                                              |

If a spawn is refused, the adapter raises `SpawnFailed{child}` in a wake turn and fails deliveries
staged to that name.

### 8.7 Types

`Int`, `Float`, `Str`, `()`, `Duration`, `Time`, `Agent` (an agent name), `Space` (a host name and a
space name), `Intention` and `Timer` (scalar ids), `Cell` (a cell reference, §5.9), `Event` (the
supertype of all events), `[T]` (a dynamic list), `(T1, T2, …)` (fixed-arity tuples), `Map<K, V>`
(tree-backed BST map, §5.9, P37), `MicroVersion` (Nelsonian hypertime version literal, P38), and
declared events and records. `record Name { fields }` declares a record with no wire kind; geometry
such as a `Point` is a record the program declares. `predicate p(args)` declares a belief predicate
and `question q(args): T` an askable query. Values are copied when stored (V11) — except `Cell`,
which is the one identity that is not copied: a `Cell` value refers to an existing arena cell rather
than naming a new one. `==` and `!=` compare `Cell` operands by identity; ordered comparison is a
type error. Types are checked statically, including belief terms against their predicates; locals
are inferred. `Time` is milliseconds since the Unix epoch and `Duration` a number of milliseconds,
both `Int`-sized scalars, so `Clock.now() + 5s` needs no conversion and the turn time of §4.2 is a
`Time` as read; durations finer than a millisecond are not expressible.

#### Places that may be empty (4.1, supersedes P32)

There is no optional type. A `var` or an annotated plan `let` initialised to `none` is a place that
may be empty; reading it while empty fails, so `place | fallback` reads it with a default and
`if place then …` tests it. Assigning `none` empties it again. Record and event fields are always
present. A builtin or `def` with no answer fails rather than returning a sentinel (`""`, `-1`), and
a map read that misses fails.

#### First-Class Tree-Backed `Map<K, V>` (P37)

Maps are balanced binary search trees over orthogonal dimensions `d.left` and `d.right` anchored by
a persistent `mapRoot` container cell. Links `+d.values` connect key cells to value cells.
Traversing keys in in-order along `+d.step` is rotation-invariant ($O(N)$).

- **Literals**: `Map { "k1": v1, "k2": v2 }` or empty `Map {}`.
- **Lookups**: `map[key]` yields the key's value, or fails when the map has no such key.
- **Mutation**: `map[key] := value` ($O(\log N)$ descent, updates `+d.values`, splices `+d.step`).

#### First-Class `MicroVersion` Literals (P38)

OSMIC microversions are unforgeable first-class types: `@0`, `@1`, `@2a4`, `@HEAD`. Comparing
microversions (`@v1 < @v2`, `@v1 == @v2`) evaluates historical replay order (`<=>`). `MicroVersion`
literals seamlessly integrate with `spawn image(@v, grant)` and the `std:hypertime` module.

#### Delimiter Orthogonality (P35)

Delimiters are partitioned strictly:

- `(...)`: Heterogeneous fixed-arity Tuples: `(?x, ?y)`, `(Int, Str)`. Single-element tuple is
  `(x,)`.
- `[...]`: Homogeneous dynamic Lists: `[?head, ...?tail]`, `[Int]`, `arr[1]`. Lists, strings and
  tuples index from 1 ($[1, N]$).
- `{...}`: Structured Records, Event Payloads, and Map Literals.
- `where`: Declaration guards, replacing legacy `[guard]` brackets.

A `cells"path"` expression navigates the arena and yields `[Cell]`. The string body is VQL path
source, embedded behind the `cells` prefix because VQL's `#`, `/`, `%`, `?` and braces collide with
vagent's own operators. Inside it, the supported subset is one anchor followed by signed dimension
steps:

- anchors: `##` (the arena home cell), a bare decimal cell id, or `$name` naming a `Cell`-typed
  binding whose ref-box is followed at run time;
- steps: `+d.name` or `-d.name` traversals, and `%` creations (`%"literal"` or a bare `%` mint);
- one link-presence shape filter per traversal step: `d.items[{+d.flag}]` keeps only members with
  their own `+d.flag` link.

At most one traversal step is allowed and it must be the last step — `cells"##/d.items"` reads
home's `d.items` rank, `cells"##/+d.items%"x"` appends a cell to it, and
`cells"##/+d.a%"x"/+d.b%"y"` chains creation. A step after a multi-creation step is refused (several
subjects cannot fan out). Every other VQL form — predicates, projections, clone tails,
store/generator/version anchors, computed creation values, yield modes, negated or bidirectional
filters — is rejected at check or compile time with a diagnostic, never silently narrowed. A path
with `%` is an arena write: it is rejected wherever actions are (conditions, read-only answers, pure
initializers). A traversal on an empty rank yields `[]`, never fails. The result `[Cell]` is a list
head whose `+d.grab`/`+d.step` rank holds one ref-box per member, so the identity cells stay
arena-owned and the result is rebuilt on re-execution.

### 8.8 Names in scope

| Name         | Type           | Meaning                                                                      |
| ------------ | -------------- | ---------------------------------------------------------------------------- |
| `self`       | `Agent`        | this agent's name (`$name`)                                                  |
| `parent`     | `Agent`        | the name of the agent that spawned this one; empty for a top-level agent     |
| `inner`      | `Space`        | the space this agent hosts                                                   |
| `outer`      | `Space`        | the space this agent was spawned into; for a top-level agent, the launcher's |
| `occurrence` | the event type | in a handler, the event being handled                                        |
| `cause`      | `Str`          | in an `else` after `achieve`, `ask`, `await` or an effect, the failure cause |

A program starts with `vagent run module/Agent(args)`, which starts the launcher and then the named
agent in the launcher's space. The `/` separates the module path from the agent's name, and the
arguments are literals and durations only. Agent names cannot be typed, because they are minted at
spawn, so an agent that needs a peer spawns it in its own `on Initialize` (§12.4).

### 8.9 Grammar

`Ident`, `Word` (an identifier or any keyword), `IntLit`, `Duration`, `Literal`, `CellsLit` and
`NEWLINE` are the lexical forms of §8.1.

```ebnf
Unit          ::= [ ModuleDecl ] { ImportDecl } { TopDecl } ;
ModuleDecl    ::= 'module' ModulePath ;
ImportDecl    ::= 'import' ModulePath [ 'as' Ident ] [ '(' IdentList ')' ] ;
ModulePath    ::= Word { ':' Word } ;

TopDecl       ::= EventDecl | RecordDecl | PredicateDecl | QuestionDecl | CapacityDecl
                | SkillDecl | BehaviorDecl | AgentDecl | GoalDecl | PlanDecl ;

EventDecl     ::= 'event' Ident [ 'extends' Ident ] [ '{' [ FieldList ] '}' ] ;
RecordDecl    ::= 'record' Ident '{' [ FieldList ] '}' ;
PredicateDecl ::= 'predicate' Ident '(' [ PredParam { ',' PredParam } ] ')' ;
PredParam     ::= [ 'key' ] Ident ':' Type ;
QuestionDecl  ::= 'question' Ident '(' [ ParamList ] ')' ':' Type ;
FieldList     ::= Field { ',' Field } [ ',' ] ;
Field         ::= Word ':' Type ;

CapacityDecl  ::= 'capacity' Ident [ 'extends' IdentList ] '{' { MethodSig } '}' ;
MethodSig     ::= [ 'effect' [ 'preempts' ] ] 'def' Ident '(' [ ParamList ] ')' [ ':' Type ]
                  [ 'within' Duration ] { Contract } ;
Contract      ::= ( 'requires' | 'ensures' ) Expr ;
MethodDef     ::= MethodSig Block ;
AnswerDef     ::= 'answer' Ident '(' [ ParamList ] ')' ':' Type Block ;

SkillDecl     ::= 'native' 'skill' Ident [ '(' ParamList ')' ] 'implements' IdentList
                | 'skill' Ident [ '(' ParamList ')' ] 'implements' IdentList
                  '{' { UsesDecl | VarDecl | MethodDef | LifecycleDef } '}' ;
LifecycleDef  ::= 'on' ( 'install' | 'uninstall' ) Block ;

BehaviorDecl  ::= 'behavior' Ident [ '(' ParamList ')' ] '{' { Member } '}' ;
AgentDecl     ::= 'agent' Ident [ '(' ParamList ')' ] '{' { Member | AgentOnly } '}' ;
Member        ::= UsesDecl | VarDecl | HandlerDef | MethodDef | AnswerDef | GoalDecl | PlanDecl ;
AgentOnly     ::= InstallDecl | BehaviorUse | BeliefDecl ;
UsesDecl      ::= 'uses' IdentList ;
InstallDecl   ::= 'install' Ident [ '(' [ ArgList ] ')' ] ;
BehaviorUse   ::= 'behavior' Ident [ '(' [ ArgList ] ')' ] ;
BeliefDecl    ::= 'believe' Term ;
VarDecl       ::= 'var' Ident ':' Type ':=' Expr ;

HandlerDef    ::= 'on' ( Ident [ 'as' Ident ] | ( '+' | '-' ) Term | RecordPattern )
                  [ 'where' Expr ] [ 'priority' IntLit ] Block ;

GoalDecl      ::= 'goal' Ident '(' [ ParamList ] ')' GoalKind [ '{' { GoalClause } '}' ] ;
GoalKind      ::= 'achieve' | 'perform' | 'maintain' ;
GoalClause    ::= 'succeed' 'when' Expr | 'drop' 'when' Expr | 'holds' Expr ;

PlanDecl      ::= 'plan' Ident 'for' GoalPattern PlanBody ;
PlanBody      ::= SinglePlanBody | MultiArmPlanBody ;
SinglePlanBody ::= [ 'where' Expr ] Block ;
MultiArmPlanBody ::= '{' PlanArmList '}' ;
PlanArmList   ::= PlanArm { ( ',' | NEWLINE ) PlanArm } [ ',' ] ;
                  -- arms separate on commas and newlines only; a ';' is not
                  -- grammar here. 'default' must be the terminal arm.
PlanArm       ::= GuardedArm | CaseArm | DefaultArm ;
GuardedArm    ::= 'where' Expr '=>' ( Expr | Block ) ;
CaseArm       ::= 'case' Pattern [ 'where' Expr ] '=>' ( Expr | Block ) ;
DefaultArm    ::= 'default' '=>' ( Expr | Block ) ;
GoalPattern   ::= Ident [ '(' [ TermPattern { ',' TermPattern } ] ')' ] ;
TermPattern   ::= '?' Ident | Pattern ;

Block         ::= '{' [ Stmt { Sep Stmt } ] [ Sep ] '}' ;
Sep           ::= ';' | NEWLINE ;
Stmt          ::= 'let' Pattern ':=' Expr [ 'else' Block ]
                | 'let' Ident [ ':' Type ] ':=' Expr
                | SubscriptAssignStmt
                | Expr
                | EffectRecovery ;
SubscriptAssignStmt ::= Postfix '[' Expr ']' ':=' Expr ;
EffectRecovery ::= CallExpr 'else' Expr
                 | Postfix ':=' CallExpr 'else' Expr
                 | 'let' Ident [ ':' Type ] ':=' CallExpr 'else' Expr ;
CallExpr      ::= Postfix '(' [ ArgList ] ')' ;

Expr          ::= Assign ;                                   -- loosest binding first
Assign        ::= Scan [ ( ':=' | '<-' ) Assign ] ;          -- level 1, right-associative
Scan          ::= Choice [ '?' Choice ] ;                   -- level 2, non-associative
Choice        ::= Conj { '|' Conj } ;                        -- level 3, alternation
Conj          ::= NotExpr { '&' NotExpr } ;                  -- level 4, goal conjunction
NotExpr       ::= 'not' Cmp | Cmp ;                          -- operand binds at level 5
Cmp           ::= Range [ CmpOp Range ] ;                   -- level 5, non-associative
CmpOp         ::= '<' | '<=' | '>' | '>=' | '==' | '!=' ;
Range         ::= Add [ ( 'to' Add [ 'by' Add ] | '..' Add ) ] ; -- level 6, non-associative
Add           ::= Mul { ( '+' | '-' | '++' ) Mul } ;         -- level 7
Mul           ::= Unary { ( '*' | '/' | '%' ) Unary } ;      -- level 8
Unary         ::= ( '-' | '!' | '*' ) Unary | Postfix ;      -- operand minimum 10
Postfix       ::= Primary { '(' [ ArgList ] ')' | '[' Expr ']' | '.' Word } ;
Primary       ::= Ident | Literal | CellsLit | MicroVersionLiteral
                | 'self' | 'parent' | 'inner' | 'outer' | 'occurrence'
                | '(' [ ExprList ] ')' | Block | ListLit | RecordLit | MapLiteral
                | MatchExpr
                | 'scan' Expr 'with' Block
                | 'splice' Postfix | 'static' Unary
                | 'if' Expr 'then' Expr [ 'else' Expr ]
                | 'while' Expr 'do' Expr
                | 'for' ( Ident 'in' Expr | '(' Ident ',' Ident ')' 'in' Expr
                        | 'believes' Term ) 'do' Expr
                | 'believes' Term [ 'from' Postfix ]
                | 'findall' '(' TermArg ',' Term ')'
                | Action ;

-- `for` binds exactly one name or the two-name destructuring `(k, v)`;
-- `for believes` is checker-admitted but compiler-refused — phantom (§6.1).
-- `believes`, `findall` and scalar belief queries in condition positions
-- are likewise phantom; the only lowered query form is
-- `holds believes … from self` on a `maintain` goal clause.

MatchExpr     ::= 'match' Expr 'with' '{' Sep* ( MatchArm Sep* )+ '}' ;
                  -- arms separate on ';' and NEWLINE only, never ','
MatchArm      ::= Pattern [ 'where' Expr ] '=>' ( Expr | Block ) ;

Pattern       ::= LiteralPattern
                | WildcardPattern
                | VariablePattern
                | CtorPattern
                | TuplePattern
                | ListPattern
                | RecordPattern ;

LiteralPattern ::= IntLit | FloatLit | StrLit | MicroVersionLiteral ;
WildcardPattern ::= '_' ;
VariablePattern ::= '?' Ident ;
CtorPattern   ::= Ident [ '(' [ Pattern { ',' Pattern } ] ')' ] ;
TuplePattern  ::= '(' [ Pattern { ',' Pattern } ] ')' ;
ListPattern   ::= '[' [ Pattern { ',' Pattern } ] [ ',' ] [ '...' Pattern ] ']' ;
                  -- the '...' spread element is unique and must be final;
                  -- misuse is a Syntax diagnostic at parse time
RecordPattern ::= Ident '{' [ FieldPattern { ',' FieldPattern } [ ',' ] ] '}' ;
FieldPattern  ::= Ident ':' Pattern | VariablePattern ;

Action        ::= 'emit' Postfix [ 'in' Postfix ] [ 'for' Postfix ]
                | ( 'tell' | 'untell' ) Postfix Term
                | ( 'believe' | 'forget' | 'revise' ) Term
                | 'spawn' Ident [ '(' [ ArgList ] ')' ] [ 'in' Postfix ]
                  -- `spawn image(root, grant) [as s] [with g]` is specified
                  -- but NOT parsed: the parser reads only a named call plus
                  -- optional 'in'; the as/with clauses and image semantics
                  -- are aspirational (§7.1)
                | 'adopt' GoalCall
                | 'achieve' GoalCall [ 'by' Postfix 'within' Postfix ] [ 'else' Expr ]
                | 'ask' Postfix 'within' Postfix [ 'else' Expr ]
                | 'await' ( Term | Ident 'as' Ident ) [ '[' Expr ']' ] 'within' Postfix
                  [ 'else' Expr ]
                  -- the guard is a '[' … ']' bracketed expression, not 'where'
                | 'drop' Postfix | 'stop' Postfix [ 'keeping' 'children' ]
                | 'terminate' [ 'keeping' 'children' ]
                | 'install' Ident [ '(' [ ArgList ] ')' ] | 'uninstall' Ident
                | 'mount' Ident [ '(' [ ArgList ] ')' ] | 'unmount' Ident
                | 'return' [ Expr ] | 'yield' | 'consume' | 'fail' ;

GoalCall      ::= Ident '(' [ ArgList ] ')' ;
RecordLit     ::= Ident '{' [ Word ':' Expr { ',' Word ':' Expr } [ ',' ] ] '}' ;
MapLiteral    ::= 'Map' '{' [ MapEntry { ',' MapEntry } [ ',' ] ] '}' ;
MapEntry      ::= Expr ':' Expr ;
ListLit       ::= '[' [ ArgList ] ']' ;
CellsLit      ::= 'cells' StrLit ;
MicroVersionLiteral ::= '@' ( [0-9]+ [a-z0-9]* | 'HEAD' | 'head' ) ;
Term          ::= Ident '(' [ TermArg { ',' TermArg } ] ')' ;
TermArg       ::= '?' Ident | Expr ;

ParamList     ::= Ident ':' Type { ',' Ident ':' Type } [ ',' ] ;
ArgList       ::= Expr { ',' Expr } [ ',' ] ;
ExprList      ::= Expr { ',' Expr } [ ',' ] ;
IdentList     ::= Ident { ',' Ident } ;
Type          ::= Ident [ '<' Type { ',' Type } '>' ] | '[' Type ']' | '(' [ Type { ',' Type } ] ')' | 'MicroVersion' ;
```

Notes the grammar cannot carry:

- **Record literals and blocks.** `Ident '{'` in an expression is a record literal only when the
  identifier is `PascalCase` (§8.1); a `snake_case` identifier followed by `{` is never one.
  `Map '{'` is reserved specifically for map literals (P37). In a `where`, a contract or a goal
  clause a record literal must also be parenthesised, as Rust does in `if` headers.
- **`match ... with` syntax (P30).** The mandatory `with` keyword distinguishes `match Expr with {`
  from record literals. Match arms compile to deterministic decision trees without backtracking
  choice points. Refutable let bindings require an explicit `else` block
  (`let Pattern := Expr else Block`), checked statically by `E313`.
- **String scanning (P33).** VAgent supports structured `scan subject with { ... }` block form and
  inline `subject ? expr`. The scanning position and subject are queried via built-in `pos()` and
  `subject()`. Archaic Icon `&pos` and `&subject` are banished.
- **Indexing (P31, amended).** List subscripting `arr[i]` expects $1 \le i \le N$ and fails
  otherwise. String subscripting expects $1 \le |i| \le N$; a literal `0` subscript of a list or
  string is statically rejected via `E101`, and negative string indexing computes $N + 1 + k$.
- **No option operators (4.1).** There is no postfix `?` or `!`, `?.`, `??` or `Some` pattern; the
  parser reports each as gone. A `?` is always the level-2 infix scan `s ? e`, so `a? - 1` scans `a`
  for `-1`.
- **Action operands are postfix expressions**, so `emit E{...} & next()` is
  `(emit E{...}) & next()`, and an `in`, `for`, `by`, `within`, `from` or `else` after an action
  belongs to it.
- **`else` binds to the nearest unmatched `if`, `achieve`, `ask` or `await`,** as in C. A `then`
  body that contains an `achieve`, `ask` or `await` without its own `else` must be braced when the
  `if` has an `else`; the checker reports the ambiguity otherwise.
- **Effect recovery is statement-level.** `EffectRecovery` is parsed only at the root of a statement
  in a block; its call must later resolve to an effect at a plan suspension position. Its assignment
  target must be a place. It is not a general `Postfix [else Expr]` rule: calls nested in an `if`,
  `while`, `for`, initializer expression or operand do not claim an enclosing `else`. Use a braced
  branch for effect recovery there (§6.6). The `achieve`/`ask`/`await` rule above is unchanged.
- **Terms.** A term argument that begins with `?` is a logic variable; a scan inside a term needs
  parentheses. After `believe`, `forget`, `revise`, `believes`, `findall`, `tell`, `untell` and
  `await`, and in a trigger, `name(args)` is a term. Variables bound in an `if` condition, a
  `where`, a guard, an `await`, a `case` arm or a `for believes` are visible in the corresponding
  body.
- **`CellsLit` is one token.** The `cells` prefix must be adjacent to the quote; a space, a comment
  or a keyword in that position does not form a `CellsLit`. Its string body is VQL source and keeps
  the usual escapes, so a quoted creation writes `cells"##/+d.x%\"y\""`.
- **Skills.** A vagent skill may `uses` other capacities. A `MethodDef` marked `effect` is rejected:
  only native skills implement effects.
- **`return`** is accepted in methods, answers and `def`s; a handler or plan ends at the end of its
  block or by `fail`.
- **Static restrictions**: positions and pure conditions (§8.2, §8.3), suspension points (§6.6),
  read-only answers (§7.1), places as assignment targets, reserved implicit event fields (§5.5) and
  `$` names, plan parameters named as the goal's, terms typed by their predicates, `ask` typed by
  its question, `within` on every effect method, case convention.

### 8.10 Differences from SARL

| SARL                                         | vagent                                                      | Why                                                                                              |
| -------------------------------------------- | ----------------------------------------------------------- | ------------------------------------------------------------------------------------------------ |
| `on E [guard] { }`, `occurrence`             | `on E where guard { }`, plus `as name`                      | harmonized: `where` unifies handler guards with plan preconditions; brackets reserved for lists  |
| `uses Cap` imports capacity functions        | same                                                        | kept                                                                                             |
| `setSkill(new Impl)`                         | `install Impl(args)`                                        | a keyword form like every other agent action                                                     |
| `requires Cap` in a skill                    | not offered; `requires` is a method precondition            | a skill's needed capacities are found by `uses` in its methods                                   |
| `emit(e)` with a `[scope]` lambda            | `emit e in s for r`                                         | a list of names is checkable; a scope lambda would run once per member in the emitter's turn     |
| `emit` also delivers to the emitter          | the emitter does not receive its own emission               | an agent's own reactions come from internal events; self-delivery would cost a turn per emission |
| `in(delay) [ ... ]`, `every(period) [ ... ]` | `Schedules.after`, `Schedules.periodic`, `Schedules.cancel` | vagent has no closures; a timer delivers an event instead                                        |
| `wake(e)`                                    | not offered                                                 | vagent's internal events are belief, goal and plan events, and a timer or `yield` defers         |
| `killMe`                                     | `terminate`                                                 | a keyword like the other lifecycle actions                                                       |
| event fields `var x : T`                     | `event E { x: T }`                                          | one field syntax for events and records                                                          |
| `Initialize.parameters`                      | typed agent parameters carried in the capability            | checkable at the spawn site; no race with other messages                                         |
| agent `extends`                              | not offered; behaviors compose                              | inheritance of handlers and plans would interact with plan lists                                 |
| no priority                                  | `priority n`, within a turn only                            | deterministic order of matching handlers                                                         |
| no BDI                                       | predicates, questions, beliefs, goals, plans, intentions    | the point of the language                                                                        |
| Janus thread pool, shared JVM heap           | one actor and one arena per agent                           | V1                                                                                               |

### 8.11 Relationship to the siblings

Vagent retains colon-separated logical module names (`std:agent`, `mars:exploration`) and the CLI's
`/Agent` declaration separator. The target family convention is a canonical logical module id;
frontend spellings can normalize to it after a separate parser/export/artifact inventory. This
changes neither existing VQL `::` syntax nor sibling string imports. Logical names do not replace
content identities or store URIs, and loader filesystem paths remain distinct (U-A6).

| Concern              | vicon                                     | vagent                                      | Divergence and reason                                                                              |
| -------------------- | ----------------------------------------- | ------------------------------------------- | -------------------------------------------------------------------------------------------------- |
| indexing             | 1-based $[1, N]$                          | 1-based $[1, N]$ for strings, lists, tuples | VAgent owns a uniform 1-based surface; the VM's positional ops are 0-based (P31)                   |
| assignment           | `:=`, `<-` (both by `Bind`)               | `:=`, `<-` (by `Value` on a place)          | `:=` restricted to bounded positions (§8.3); places, not cursor-scope bindings (§5.8)              |
| comparison           | `=`, `~=` numeric; `==`, `~==` lexical    | `==`, `!=`, typed                           | vagent is statically typed, so one `==` serves (V14)                                               |
| concatenation        | `\|\|`                                    | `++`                                        | `\|\|` would read as boolean or to programmers from typed languages                                |
| conditional          | `if then else`; fails without `else`      | total without `else`                        | a failing `if` would undo the writes before it in a handler (§8.2)                                 |
| loops                | `while do` (one choice point), `every do` | `while do` (one per iteration), `for in do` | a single loop choice point releases every iteration's writes at exit; `every` undoes its body (V7) |
| limitation           | `e \ n`                                   | not offered                                 | the counter would be restored by the trail on each resumption (§13)                                |
| generator procedures | `suspend` in procedures                   | none; `def` returns once                    | methods are called from handlers, where a live generator could not survive the turn                |
| string scanning      | `s ? e`, `tab`, `move`                    | block `scan with` and inline `s ? e`        | `?` binds tighter than assignment and looser than `&` (P33); `pos()` and `subject()` built-in      |
| module paths         | `std:goal`                                | `std:agent`, `mars:exploration`             | none; vlace's `"std:xanadu"` and VQL's `std::` should converge (U-A6)                              |
| locals               | assignment to a fresh name                | `let x := e`, `let Pat := e else { }`       | plan frames must be known statically (§5.6); algebraic pattern destructuring (P30)                 |
| logic variables      | Vlog terms                                | `?x` logic/unification variable             | `?ident` reserved for pattern/term variables (P33)                                                 |

______________________________________________________________________

## 9. Lowering

### 9.1 Cross-walk

The last column names what each construct needs beyond `link`, `value` and the existing opcodes.

| Construct                               | Lowering                                                                                                                                                                                                           | Beyond link/value                   |
| --------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ | ----------------------------------- |
| a statement                             | `d := #ChoiceDepth`; `#Choice alt=SFAIL`; the expression; `#Cut d` on its first result. SFAIL: in a plan, `#Jump` to the plan-failure path; elsewhere `#Fail`                                                      | `#ChoiceDepth` (P1)                 |
| `e1 & e2`, `e1 \| e2`, `to`             | vicon's lowering (vicon §4–§5)                                                                                                                                                                                     | none                                |
| `if c then a [else b]`                  | fresh `d := #ChoiceDepth`; `#Choice alt=ELSE`; `c`; `#Cut d`; `a`; `#Jump END`; ELSE: `b`, or `()`                                                                                                                 | `#ChoiceDepth`                      |
| `while c do b`                          | LOOP: fresh `d`; `#Choice alt=DONE`; `c`; `#Cut d`; `b` as a statement; `#Jump LOOP`; DONE: `()`                                                                                                                   | `#ChoiceDepth`                      |
| `for x in e do b`                       | bounded `e`; a counter or a walk along `+d.grab`/`+d.step` (§5.9); `b` as a statement per element                                                                                                                  | none                                |
| `for believes t do b`, `findall`        | **phantom** — checker-admitted, no lowering path (§6.1); the clause-walk below is the specified design                                                                                                             | none                                |
| local read, `let x := e`                | the activation frame's (or intention frame's) `d.vars` entry                                                                                                                                                       | none                                |
| `let Pat := e else { b }`               | deterministic decision tree over `e`; binds pattern variables; on mismatch `#Jump` to `b` (P30)                                                                                                                    | none                                |
| `match e with { p => b, ... }`          | deterministic decision tree (`#Equal`, `#Branch`); zero `#Choice`/`#Fail` opcodes; no trail destruction (P30)                                                                                                      | none                                |
| field read; `:=`, `<-` on a field       | walk the owner's `d.vars`; `#Value` on the value cell (trailed when older than the mark)                                                                                                                           | none                                |
| method, handler, answer, condition call | `#Call` (pushes the frame), arguments on the frame's `d.vars`, spill live temporaries, `#Nop` after; `#Return` pops; reload                                                                                        | none                                |
| capacity call                           | dispatch walk (§5.3), then a method call                                                                                                                                                                           | none                                |
| effect call                             | outbox entry (capacity, method, copied arguments, deadline); `waiting` set; the step returns                                                                                                                       | adapter: host binding               |
| agent creation                          | `makeCell(type name)`; `setStateRoot`; reserved fields; parameters from the capability                                                                                                                             | `setStateRoot` (built)              |
| `install S(args)`                       | skill frame; one instance per capacity on `d.skill` and on the frame's `d.clone` rank; capacity-name cell on `+d.capacity`                                                                                         | none                                |
| `on E where g priority p { b }`         | handler cell on the event type's `d.clause` rank: `g` on `+d.grab`, `b` on `+d.spin`, priority on `d.vars` (§5.7, P35)                                                                                             | none                                |
| `plan P for G { where g => b, ... }`    | contiguous `+d.clause` cells (`P`, `P$2`..`P$M`); intra-turn rollback with `m_arm`/`cp_arm`; on failure `vm.cut` before `arena.release` (P36)                                                                      | none                                |
| `believe`, `forget`, `revise`           | clause or source add; key replacement; source removal and retraction with rank repair; belief event on `d.pending`. Operands marshal ground terms only — `?var`/`self`/fields/vars degrade to a silent stub (§8.6) | none                                |
| `believes t`                            | **phantom** except `holds believes … from self` on `maintain` `holds` clauses (pattern-marshal + `holdsTest` head, `decls.cpp`); the general clause walk with `#Unify`, one `#Choice` per clause is unlowered      | none                                |
| `emit`, `tell`, `untell`, `stop`        | outbox entry with copied fields; operands marshal per §8.6 (event name/record/nullary call; ground terms; plain-name peers/targets) — failures degrade to silent stubs                                             | adapter: `send`                     |
| `spawn A(args)`                         | **today**: name cell + optional `in` scope only — call arguments are silently dropped (§8.6); specified: name from `$spawn_count`; outbox entry with parameters                                                    | adapter: issuer, `spawn`, `monitor` |
| `spawn image(root, grant)`              | **specified but unlowered** (P29, P38): validate `root` via `MetaRuntime::validate`; `std:zigzag:promote` (for `Cell`); anchor in runtime `ImageCache`; `MeshActorRuntime::spawn` with cooperative P4 wake         | adapter: image spawning             |
| `adopt G(args)`                         | intention on `d.intention`, `ready` stamped                                                                                                                                                                        | adapter: wake                       |
| `achieve G(args)` in a plan             | subgoal intention on the `d.subgoal` chain; `waiting` set; the step returns                                                                                                                                        | none                                |
| `achieve … by a within d`, `ask`        | outbox entry; `waiting` set with deadline; the step returns                                                                                                                                                        | adapter: `send`, timers             |
| `await`                                 | test the base (for a term); else `waiting` set with the pattern and deadline; the step returns                                                                                                                     | adapter: timers                     |
| `drop i`                                | look `i` up; if live: unlink, drop subgoals, outbox `cancel` entries for delegations and effects                                                                                                                   | adapter: host `cancel`              |
| `yield`                                 | `ready` stamped; the step returns                                                                                                                                                                                  | adapter: wake                       |
| `terminate`                             | `$terminating` set; the adapter runs `on Destroy` in a wake turn, then stops                                                                                                                                       | runtime: P7                         |
| `requires`, `ensures`                   | the call site's `-d.contract`/`+d.contract` chains (Vortex §3)                                                                                                                                                     | none                                |
| `e[i]` (1-based)                        | test $1 \le i \le N$; string negative computes $N + 1 + k$; list slices wrap from the end; literal 0 rejected via `E101`; out-of-bounds emits `#Fail` (P31)                                                        | none                                |
| `e[i] := v`                             | 1-based list update (P31); for `Map<K, V>`, key insertion/update along `d.left`/`d.right` (P37)                                                                                                                    | none                                |
| `scan s with { ... }`, `s ? e`          | sets scanner state (`subject()`, `pos() = 1`); evaluates scanner expressions; restores previous subject/pos (P33)                                                                                                  | none                                |
| `Map<K, V>` lookup / map literal        | 2-degree BST traversal along `d.left`/`d.right`; rotation-invariant in-order on `+d.step`; calls `consumeWork()` per step ($O(\log N)$) (P37)                                                                      | none                                |
| `MicroVersion` literal `@<id>`          | validated hexadecimal microversion cell; $O(\log N)$ LCA, depth, jump via `Chronofilade` (P38)                                                                                                                     | none                                |
| turn end                                | `clearChoicePoints()`; `discard(m0)`; unlink the cursor's scope; drain; derive                                                                                                                                     | adapter                             |

### 9.2 A handler, lowered

`on TargetDetected where occurrence.distance < 50.0 { targets_seen := targets_seen + 1 }`:

```text
program: name cell "TargetDetected" ─(+d.clause)─► handler cell (d.vars: priority 0)
  guard (+d.grab): read occurrence.distance → Lt 50.0 → produce or Fail
  body  (+d.spin): ChoiceDepth → spill d0; Choice alt=SFAIL
                   walk agent d.vars to "targets_seen" → Add 1 → Value on its value cell
                   reload d0 → Cut d0 → Return
                   SFAIL: Fail

dispatcher (std:agent, Vortex), per handler in merged order:
  ChoiceDepth → h; Choice alt=NEXT  -- the handler's own choice point and mark
  Call guard; Nop; Call body; Nop
  Cut h                            -- success: drop the choice point, keep the writes
  Jump AFTER
NEXT: (reached by Fail)            -- failure: the mark was released, writes undone,
                                   -- and the frames unwound with the stack top
```

### 9.3 Pattern matching, lowered (P30)

`match expr with { pat1 => b1; pat2 => b2; _ => b_def }` (arms separate on `;` or newlines, never
commas — §8.9):

Unlike relational unification (`believes`) or goal-directed alternation (`|`), pattern matching in
VAgent is **strictly deterministic**:

1. The subject expression is evaluated once and stored in an activation frame temporary cell.
1. The compiler lowers the match matrix into a deterministic decision tree using `#Equal`,
   `#Branch`, and structural field projections.
1. No `#Choice` or `#Fail` opcodes are emitted. Pattern mismatch in an arm jumps directly to the
   next candidate arm's test label.
1. Exhaustiveness is verified statically by `checker.cpp`. A non-exhaustive match is rejected at
   compile time (`E312`).
1. A refutable `let Pattern := Expr else Block` evaluates `Expr`; if the decision tree fails to
   match, it branches to `Block`, whose exit must diverge (`fail`, `return`, `terminate`) or
   evaluate to the enclosing block's type (`E313`).

### 9.4 Multi-arm plans, lowered (P36)

A multi-arm plan declaration:

```vagent
plan Step for Goal {
  where guard1 => body1
  where guard2 => body2
  default => body_def
}
```

lowers to $M$ contiguous plan clause cells linked along the goal's `d.clause` rank:

1. The primary plan cell carries the symbol `Step`, the second `Step$2`, through `Step$M`.

1. Each arm's precondition guard sits on `+d.grab`, and its body sits on `+d.spin`.

1. In the intention scheduler, each arm execution is isolated by capturing an arena mark `m_arm` and
   VM choice depth `cp_arm`.

1. If an arm's body or guard fails with `#Fail`:

   ```cpp
   vm.cut(cp_arm);          // 1. unwind VM choice stack and backtrack trail entries
   arena.release(m_arm);    // 2. truncate arena allocations and discard pending outbox entries
   ```

1. The scheduler then immediately selects the next untried arm of the same plan, preserving the
   original `bodyName` in the intention frame to ensure diagnostics and introspection remain
   consistent.

______________________________________________________________________

## 10. Standard Library Modules

VAgent provides standard modules for agent execution, host environment ingestion, cell manifold
construction, tree-backed collections, and hypertime exploration. Unlike C++-registered Vortex
modules, `std:agent` is a prelude written in VAgent and Vortex source linked into every program
artifact (§11.1), costing one copy per artifact and agent arena (§4.4). `std:agent` is imported
implicitly; other modules (`std:io`, `std:env`, `std:zigzag`, `std:map`, `std:hypertime`) are
imported explicitly.

> **Availability.** Signatures below are the checker-registered contract, not a lowering claim. The
> scalar lowering resolves calls against member `def`s and stdlib imports; pseudo-capacities
> (`Schedules`, `Clock`, `Accepts`, `Logging`) and several `std:agent` helpers are checker-admitted
> but have no complete lowering path — treat them as deferred until §18's deferred-work list says
> otherwise. `std:io` and `std:env` are likewise specified surfaces with no landed host bindings.
> The compiler-lowered builtins today are the scan nine (§8.9), the
> `#MAP_*`/`#HYPER_*`/`#ZZ_*`/`#BOOL_*`/`#OPT_*` host ops, and the scalar/string functions the
> scalar emitter actually reaches — a `def` row existing in the checker is not evidence a call
> lowers (§8.5). For the canonical stdlib vocabulary these signatures draw on — which names are
> load-bearing, which are scaffold, and the review dispositions behind them — see
> [vagent-stdlib-refactoring-plan.md](vagent-stdlib-refactoring-plan.md), especially its Appendix A,
> and the review directory `design/projects/vagent-doc-alignment-review/`.

### 10.1 The `std:agent` package

| Part         | Contents                                                                                                                                                                                                                                                                                                                                                                                                                                                    |
| ------------ | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| genesis      | receives the fifteen dimensions of §5.1 from the adapter (V10); creates the reserved fields                                                                                                                                                                                                                                                                                                                                                                 |
| dispatcher   | handler merge (§5.7), the settle loop, `consume`, await matching and capture                                                                                                                                                                                                                                                                                                                                                                                |
| deliberation | `adopt`, selection, `continue`, isolated reconsideration, multi-arm plan execution with `m_arm`/`cp_arm` rollback (P36), maintain intentions, restorers and back-off, `fail_step`                                                                                                                                                                                                                                                                           |
| beliefs      | set-with-sources assert, retract and keyed revise; clause walk; `findall`                                                                                                                                                                                                                                                                                                                                                                                   |
| relay        | the host's fan-out into hosted spaces                                                                                                                                                                                                                                                                                                                                                                                                                       |
| capacities   | `Schedules` (`after(d: Duration, e: Event): Timer`, `periodic(d: Duration, e: Event): Timer`, `cancel(t: Timer)`); `Clock` (`now(): Time`); `Accepts` (`accepts(sender: Agent, goal_name: Str)`); `Logging` (`info(m: Str)`, `debug(m: Str)`) — **pseudo-capacities: checker-registered, lowering deferred** (§10 note)                                                                                                                                     |
| functions    | `intentions(): [Intention]` (top-level only; a drop covers their subgoals), `is_maintain(i: Intention)` (succeeds or fails), `restorers(i: Intention): [Intention]`, `members(s: Space): [Agent]`, `children(): [Agent]`, `text(x): Str` (built into the checker for every type) — **helper functions: checker-registered, several lack lowering** (§10 note)                                                                                               |
| scalar funcs | `abs(i: Int): Int`, `min(a: Int, b: Int): Int`, `max(a: Int, b: Int): Int`, `clamp(v: Int, lo: Int, hi: Int): Int`, `trim(s: Str): Str`, `to_lower(s: Str): Str`, `to_upper(s: Str): Str`, `str_len(s: Str): Int`, `byte_at(s: Str, i: Int): Int` (fails out of range; the deliberate 0-based exception, §8.3), `str_slice(s: Str, from: Int, to: Int): Str`, `int_to_str(i: Int): Str`, `str_to_int(s: Str): Int` (fails when the input is not an integer) |
| events       | `Initialize`, `Destroy`, `GoalAchieved{intention, goal}`, `GoalFailed{intention, goal, cause}`, `GoalDropped{intention, goal}`, `PlanFailed{intention, plan, cause}`, `EffectFailed{capacity, method, cause}`, `ConditionFault{intention, cause}`, `ChildDown{child}`, `ChildStopping{child, cause}`, `SpawnFailed{child}`, `DeliveryFailed{to, kind, cause}`, `Moved{name}`                                                                                |

A timer is an entry in `$timers`: id, due time, period, and a copied event. When it falls due, the
adapter asks for a wake turn and the event is dispatched to the agent itself. `Logging` writes
through the `vortex.agent` category, which P10 registers; it never logs event payloads.

### 10.2 The `std:io` module (P26)

> **Deferred.** Checker-registered signatures below; no host bindings or lowering have landed —
> calls refuse at scalar lowering today (§10 note).

`std:io` provides read-only epistemic ingestion from the host environment and diagnostic printing:

```vagent
def read_file(path: Str): Result<Str, IoError>
def read_stdin(): Result<Str, IoError>
def print(text: Str): ()
def eprint(text: Str): ()
```

- **Nelsonian Invariant (V9):** There is **no arbitrary file write primitive** (`no write_file`).
  VAgent strictly forbids arbitrary writes to the host filesystem. The exclusive mechanism for
  permanent persistence is promoting cell manifolds into an immutable store microversion via
  `std:zigzag:promote` (P27).
- **Buffer & Fuel Bounds:** Ingesting external text is capped at 64 MiB (`maxInputBytes`). Read
  cycles consume fuel via `arena().consumeWork()`. Oversized files return `IoError::ResourceLimit`.

### 10.3 The `std:env` module (P26)

> **Deferred.** Same status as `std:io` — signatures registered, no lowering.

`std:env` inspects invocation parameters and host environment variables:

```vagent
def args(): [Str]
def get_var(key: Str): Str
```

- `args()` returns the command-line argument list passed after `--` in `vagent run`.
- `get_var(key)` retrieves an environment variable, and fails when it is unset.

### 10.4 The `std:zigzag` module (P27)

`std:zigzag` exposes sovereign hyperstructural primitives for manipulating unattached cell manifolds
without C++ sentinels:

```vagent
def make_cell(text: Str): Cell
def text_of(cell: Cell): Str
def set_text(cell: Cell, text: Str): ()
def set_value(cell: Cell, value: CellValue): ()
def resolve_dim(name: Str): Cell
def promote(root: Cell, budget: Int): MicroVersion
```

- `make_cell` allocates an isolated cell in the agent's arena.
- `text_of` reads cell text directly without sentinel comparisons.
- `set_text` and `set_value` update cell contents, automatically trailed within the active turn.
- `resolve_dim` resolves a dimension name along `d.dims`, minting it if absent.
- `promote` commits the manifold rooted at `root` into an immutable OSMIC store microversion, and
  fails when the promote fails (no error value exists to carry); a `none` budget is unbounded. The
  checker-registered signature is the two-argument form above; the `extraRoots` and
  `repointCurrentVersion` options described here are aspirational extensions, not parameters the
  signature admits today.

### 10.5 The `std:map` module (P37)

`std:map` provides operations over balanced 2-degree binary search trees embedded in the arena
across orthogonal dimensions `d.left` and `d.right`, with invariant in-order rank on `+d.step`:

```vagent
def get(map: Map<K, V>, key: K): V
def set(map: Map<K, V>, key: K, val: V, marks: Int): Map<K, V>
def has(map: Map<K, V>, key: K): ()
def keys(map: Map<K, V>): [K]
def len(map: Map<K, V>): Int
```

- `get` descends `d.left` and `d.right` in $O(\log N)$ time, calling `arena().consumeWork()` per
  step, and fails on an absent key; `has` succeeds or fails.
- `set` inserts or updates an entry while preserving 2-regularity
  ($pos(A, d) = B \iff neg(B, d) = A$) and in-order rank on `+d.step`.
- **`marks` is a lowering-computed bitmask, not a user argument** — `m[k] := v` and `Map{…}`
  literals lower to `std:map:set` with `marks` set per store: bit 0 (`mapSetMarkKey`) licenses the
  key slot as a cell index, bit 1 (`mapSetMarkValue`) licenses the value slot. A bit is set iff that
  operand's lowering yields a cell reference (a `Cell`-typed payload, `CellList`, `Record`,
  `code"…"` fragment, or a cell-bearing `List`/`Opt`/`Tuple`/`Map`/ `Any`/`Bottom` channel);
  definite scalars emit `marks = 0`. A licensed slot whose decoded payload is an *ephemeral* cell
  index is stamped with a `d.mesh.relocation → "cell"` marker so a later `promote` harvests the
  referent and `restate` rewrites the copied index to its persistent twin; overwriting the slot with
  a scalar or non-relocatable payload clears a stale mark. The operation is idempotent — it never
  mints a duplicate marker.
- **Store/read contract**: a cell-backed `V` is stored **by root index** — the slot holds the
  value's structure root, giving reference semantics (two handles to the same stored structure
  alias). Scalar `K`/`V` take the generic `CellValue` path unchanged. `Map<K, V>` *type-checks* for
  every `V` `validateType` admits, but a value whose lowering has not landed yet (the pending
  `List`/`Opt`/`Tuple` constructions) refuses at store time — admission is not immediate
  storability.
- Subscript syntax `m[k]` and `m[k] := v` lowers directly to `std:map:get` and `std:map:set`.

### 10.6 The `std:hypertime` module (P38)

`std:hypertime` provides sovereign hypertime queries and navigation over the store's version DAG,
directly hooking into the $O(\log N)$ `Chronofilade`:

```vagent
def lca(a: MicroVersion, b: MicroVersion): MicroVersion
def path(from: MicroVersion, to: MicroVersion): [MicroVersion]
def is_ancestor_of(anc: MicroVersion, desc: MicroVersion): ()
def depth(v: MicroVersion): Int
def jump_ancestor(v: MicroVersion, distance: Int): MicroVersion
def parent(v: MicroVersion): MicroVersion
def next(v: MicroVersion): MicroVersion
def children(v: MicroVersion): [MicroVersion]
def branch(v: MicroVersion): Str
def branch_letters(v: MicroVersion): Str
def latest(): MicroVersion
def head(branch: Str): MicroVersion
def heads(): Map<Str, MicroVersion>
def repoint_head(branch: Str, target: MicroVersion): ()
def to_str(v: MicroVersion): Str
def parse(s: Str): MicroVersion
```

- `lca` computes the Lowest Common Ancestor between two microversions in $O(\log N)$ time using
  `Chronofilade` skip-links.
- `is_ancestor_of` succeeds or fails; `jump_ancestor`, `parent`, `next` and `parse` fail when there
  is no such version.
- `MicroVersion` literals `@<id>` are statically validated and unforgeable.
- **Store membership.** `lca`, `depth`, `jump_ancestor`, and `children` answer only for versions the
  bound store actually contains (`segmentedOps().indexOf`/`contains`); a well-formed name the store
  does not hold — including a foreign store's version exchanged over the swarm — yields `none`,
  never a name-prefix approximation that would fabricate ancestry. `children` returns `none` when no
  store is bound or the version is not a member, and the empty list for a membered leaf. `parent`,
  `next`, `branch`, `branch_letters`, `path`, `is_ancestor_of`, `to_str`, and `parse` remain pure
  name arithmetic over `MicroversionId` — they say nothing about any particular store's topology.

### 10.7 Runtime settings

Settings, read from `system://settings` by the launcher and the adapter once P9 adds them:

| Setting                      | Default                | Bounds what                                    |
| ---------------------------- | ---------------------- | ---------------------------------------------- |
| `vagent.max_actors`          | 128 (`ActorOptions`)   | agents per runtime, once P7 reaps              |
| `vagent.max_mailbox`         | 128 (`ActorOptions`)   | queued messages per agent                      |
| `vagent.max_deliveries`      | 4096 (`ActorOptions`)  | outstanding sends per runtime                  |
| `vagent.value_operations`    | 65,536 (`ValueLimits`) | checkpoint size, once P5 lands                 |
| `vagent.belief_event_depth`  | 16                     | settle rounds per turn                         |
| `vagent.condition_fuel`      | 1,000 steps            | each condition, `where` and await guard        |
| `vagent.maintain_backoff`    | 30s                    | re-adoption after a failed or dropped restorer |
| `vagent.send_retries`        | 5                      | redeliveries before a delivery is abandoned    |
| `vagent.send_retry_interval` | 1s                     | spacing of redeliveries                        |
| `vagent.renew_fraction`      | 0.8                    | when lease renewal starts                      |
| `vagent.ready_per_message`   | 4                      | wake turns run between two message turns       |
| `vagent.compact_every`       | 64                     | turns between `compact()` calls                |

______________________________________________________________________

## 11. What the C++ core has to gain

Nothing is in production, so changes to the Vortex core, the Vortex standard library and the mesh
runtime are allowed where vagent strictly needs them. Each is a **proposal**: it is listed in §11.2
with the reason it cannot be done in vagent's own code, what vagent would carry without it, and a
status. Each proposal was approved individually before the design came to depend on it, and every
section that relies on one cites its number. All of P1–P16 are approved. New files under
`apps/common/xanadu/vagent/` and `apps/vagent/` (§11.1) change no existing code and are not
proposals.

The test for "strictly needed" is the same for every row: the capability must be impossible, or
possible only by a workaround that breaks a property of §14, from three places in order of
preference. First Vortex code in `std:agent`. Then the adapter, which is C++ but new and vagent's
own. Only then existing code.

### 11.1 New code: a front end, a loader and a mesh executor adapter

```text
apps/common/xanadu/vagent/
  token.hpp, lexer.{hpp,cpp}      // §8.1
  ast.hpp, parser.{hpp,cpp}       // §8.9; precedence climbing over §8.4
  checker.{hpp,cpp}               // types, predicates, questions, purity, the restrictions of §8.9
  compiler.{hpp,cpp}              // §9: opcode graphs, activation frames, spills
  program.{hpp,cpp}               // the sealed program artifact: what programRef names
  agent_executor.{hpp,cpp}        // the MeshActorRuntime::Executor
  host_bindings.{hpp,cpp}         // native skills and percept drivers registered by name
apps/vagent/main.cpp              // `vagent run`, `vagent check`, a REPL driving one agent
```

`programRef` names a sealed artifact: the compiled opcode graph of the program's modules and the
`std:agent` prelude, hashed, with an opcode allowlist (every opcode the compiler emits,
`#ChoiceDepth` included; there is no host-reaching opcode to exclude). References to the C++-built
standard packages (`std:logic`, `std:goal`, `std:collections`, `std:string`) are by qualified symbol
name, resolved at load against the agent arena's `VortexStdLib`. `program.cpp` verifies the artifact
before a spawn or resume, on every node that hosts an agent. Resolution alone is not a callable ABI:
VM `#Call` neither invokes `VortexStdLib::call` nor transfers arguments into its C++ binding
metadata. Some exported entries are host-dispatched Nops, and even graph-backed routines need
explicit argument/result binding and `#Return`. The compiler/prelude must supply executable graph
wrappers with the vagent frame/spill convention on the same cursor, or refuse unsupported imports;
it cannot silently call a Nop or use the generic stdlib C++ API's second cursor under a live turn.
[Runtime grounding](vagent-runtime-grounding.md) records the existing APIs and the required tests.
In a single-owner society the code comes from the owner, so verification protects against
corruption, not against a hostile author.

This is a second artifact format beside the mesh's `sealVortexProgram`
(`vortex/mesh_evaluator.hpp`), and that is a cost. The existing format is for pure jobs: its
validator admits only pure opcodes and artifact-local references, and its default `SyntaxLimits`
allow 512 tokens, far below a program with its prelude. Extending it would change what existing pure
jobs accept, which would be a proposal of its own; a separate format in new code changes nothing
that exists.

The compiler returns `std::expected` with a named error, as `vprolog::Compiler` and vicon §8.2 do.
For scale: `apps/common/xanadu/vprolog/` is 1,632 lines and `apps/common/xanadu/vicon/` 3,176; the
front end should be nearer vicon's, and the adapter has no measured comparison.

The adapter holds a `MeshActorRuntime&`, the capability issuer and the host bindings, which Vortex
code cannot reach (§1). Its duties: the steps of §4.2, hard-failure classification and recovery; the
drain; delivery upkeep and floors (§7.3); host deliveries; the derived ready list and timer heap;
renewal and stopping (§4.5); and scheduling at most `vagent.ready_per_message` wake turns between
two message turns. It also installs the transport: a loopback `Sender` for same-node peers that
calls `receive` with the owner's identity, `trustNode` for the local node, and a fixed
`hashcashStamp` on spawns (the validator requires one and the runtime does not check it). The host
spawns the launcher with a source pid it mints for itself.

Before the adapter/P4 design is considered complete, it must specify how mailbox work and local
wakes share a pump, including ordinary host-delivery versus ready-intention order and due-deadline
service. All host, timer and ready wake turns count against `vagent.ready_per_message` when messages
are pending; an empty mailbox must not prevent due local work from running. The existing FIFO event
and oldest-ready policies stay in force. Test arbitration with all four work sources pending; this
is required baseline work under P4, not a promise that the current mailbox-only `pumpOne` already
supplies it. The owed policy must be deterministic and versioned with the runtime. In addition to
the wake ceiling, it must give already-admitted host work, ready intentions and due deadlines
starvation-free service under continuously nonempty mailboxes. Specify a positive finite service
bound in actor-service turns using the supported queue/population bounds; running zero wakes forever
does not satisfy this contract. An upper quota alone proves no progress. The required bound concerns
scheduling opportunities, not a hard real-time device or wall-clock deadline. Record/reproduce
selected work and relevant policy decisions for replay (§18.8). U-A11 defers any urgency modifier or
changed priority policy.

### 11.2 Proposed changes to existing code

P1–P11 were **approved** by the owner on 2026-10-22, individually, after this register was written;
P12–P14 were added afterwards and **approved** the same day; P15 (2026-10-23) and P16 (2026-10-24)
were found while building the adapter and the compiler and **approved** then. Proposals P26–P30 and
P36–P38 were approved in the Metacircular Extensions specification, and P31–P35 were approved in the
Language Harmonization specification. The design depends on all twenty-nine proposals. For every
row, the "Without it" column records what the change buys.

*Numbering note:* [design/vagent-metaprogramming.md](vagent-metaprogramming.md) defines separate
metaprogramming proposals numbered **P15** (runtime opcode-kind immutability) and **P16**
(adapter-side fragment reference relocation across checkpoint/resume); those are distinct from this
document's language **P15** (`ActorExecution::spawnRequest`) and **P16** (`#Point` handle operands).

| No. | Change                                                                                                                                                                                                                                                                                                                                                                                                                                                                           | Where                                                                                                                                                                                                                                                 | Why it cannot live in `std:agent` or the adapter                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  | Without it                                                                                                                                                                                                                                                                                                | Used by                              |
| --- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------ |
| P1  | `#ChoiceDepth`: write `choiceStack_.size()` into the output cell, appended after `Cut` in `OpcodeKind`                                                                                                                                                                                                                                                                                                                                                                           | `vortex_vm.{hpp,cpp}` (about ten lines), the opcode name tables in `vql/compiler.cpp` and `vpl/compiler.cpp`, a test. `mesh_evaluator.cpp` explicitly refuses the new enum case; its pure-job admission policy and `Cut` range ceiling stay unchanged | A statement must cut to the depth at its own start (V13). `#Cut` takes an absolute barrier and `#Choice` outputs only `true`, so the depth must be read at run time: a method's entry depth differs per call chain, so it is static for no method called from two sites or recursively. Vortex code reads no VM state but cells, and the adapter runs between turns, not statements. `std:goal`'s `if` and `while` bound evaluation with a second cursor and a host-side `cut()`, but they are host routines dispatched by `VortexStdLib::call` between runs, not callable from a running cursor, and a second cursor breaks V3. vicon's compiler names the same fix (`vicon/compiler.cpp:12-22`) | **Load-bearing.** Without it V13 cannot be implemented for methods at all, nor the dispatcher of §9.2. The only alternative is to inline every method at every call site, which forbids recursion and multiplies program size; vagent is not specified for that                                           | V13, §6.7, §9.1, §9.2, every example |
| P2  | Reap completed deliveries; `abandon(requestId)`; `redeliver(requestId)`; an `ActorSpawnAck` completes its spawn; erasure that touches the running actor is deferred until `pumpOne` returns                                                                                                                                                                                                                                                                                      | `mesh_actor.cpp`                                                                                                                                                                                                                                      | `deliveries_` is private with no `erase`, so a runtime can send 4096 messages in its lifetime; `send` and `retry` return early once a delivery is acknowledged; a spawn ack only sets `acknowledged`. The adapter sees none of these tables                                                                                                                                                                                                                                                                                                                                                                                                                                                       | Each node can send 4096 messages in total, and an incomplete delivery blocks its sender's checkpoint for ever                                                                                                                                                                                             | §7.3                                 |
| P3  | `ActorOptions::floorOf`, `std::function<std::optional<FloorMark>(const ActorMessage &)>` with `FloorMark{std::string prefix; std::string floorId;}`. The runtime erases the ordered range `[prefix, floorId)` of `remembered` and refuses a fresh id in it as stale; erasure deferred as in P2                                                                                                                                                                                   | `mesh_actor.{hpp,cpp}`                                                                                                                                                                                                                                | `remembered` is private with no `erase`, and `enqueue` refuses at `maxRememberedMessages`. The floor travels in the opaque `value`, and `ActorSend` has no spare field (`sequence` must be zero), so the runtime cannot read it without parsing vagent's encoding or changing the wire. The hook returns a prefix and a bound, so the runtime needs only the ordering of fixed-width ids, not their layout                                                                                                                                                                                                                                                                                        | Each agent can receive 4096 messages in its lifetime                                                                                                                                                                                                                                                      | §5.5, §7.3                           |
| P4  | Local wake: `wake(pid)` runs the executor with `ActorExecution::message` absent (it becomes `std::optional`, touching the existing mesh executor and its tests), applies the lease check, sends no reply                                                                                                                                                                                                                                                                         | `mesh_actor.{hpp,cpp}`                                                                                                                                                                                                                                | The executor runs only inside `pumpOne` for a mailbox message. A self-sent wake collides with the actor's own `remembered` entry and is refused as `DuplicateMismatch`. A wake sent from the adapter's host pid works with no change, but each costs a mailbox slot and a remembered entry, and under load a percept or effect result can be refused `MailboxFull`                                                                                                                                                                                                                                                                                                                                | Wakes travel as `ActorSend`s from the host pid: a mailbox slot and a remembered entry per wake, and host deliveries can be lost under load, contrary to §7.5                                                                                                                                              | §4.2, V6, §6.6, §7.5                 |
| P5  | `ValueLimits` in `ActorOptions`                                                                                                                                                                                                                                                                                                                                                                                                                                                  | `mesh_actor.cpp`, `vortex/mesh_value.hpp`                                                                                                                                                                                                             | `resume` builds `ValueLimits` locally; nothing outside can set it                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                 | Live agent state is capped at 65,536 promotion operations for checkpoint, migration and reclamation                                                                                                                                                                                                       | §4.4                                 |
| P6  | `renew(pid, capability)`: replace a live actor's grant in place                                                                                                                                                                                                                                                                                                                                                                                                                  | `mesh_actor.cpp`                                                                                                                                                                                                                                      | `resume` refuses the same node and epoch and mints a new pid; the grant is private                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                | Agents end at lease expiry; the issuer must grant very long leases                                                                                                                                                                                                                                        | §4.5                                 |
| P7  | `stop(pid)`: mark stopped, notify monitors, and once deliveries drain erase the actor, its `spawns_` and `monitors_` entries and watcher-list memberships; erasure of a running actor deferred until `pumpOne` returns                                                                                                                                                                                                                                                           | `mesh_actor.cpp`                                                                                                                                                                                                                                      | The three tables are private with no `erase`, and the only ways to stop an actor are an executor error or lease expiry                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                            | `maxActors` and `maxMonitors` are lifetime counts: a node can ever spawn 128 agents                                                                                                                                                                                                                       | §4.5, §5.4                           |
| P8  | Fair pumping: resume `pumpOne`'s scan after the last actor served                                                                                                                                                                                                                                                                                                                                                                                                                | `mesh_actor.cpp`                                                                                                                                                                                                                                      | The scan order is inside `pumpOne`                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                | Agents with low keys can starve the rest                                                                                                                                                                                                                                                                  | §14                                  |
| P9  | `defaultSettingSpecs()` entries for the `vagent.*` settings of §10, with their schema-page and notes-page entries                                                                                                                                                                                                                                                                                                                                                                | `system_docs.cpp`                                                                                                                                                                                                                                     | AGENTS.md: configuration lives in system xanadocs, adding a setting means a `defaultSettingSpecs()` entry, and every system xanadoc carries a schema page and a notes page; new code cannot add them                                                                                                                                                                                                                                                                                                                                                                                                                                                                                              | The launcher has nothing to read, and the defaults would be constants in the adapter, which the governance rules forbid; effectively required                                                                                                                                                             | §10                                  |
| P10 | Record the `vortex.agent` logging category                                                                                                                                                                                                                                                                                                                                                                                                                                       | `design/logging-migration.md`                                                                                                                                                                                                                         | Categories are free strings passed to `gleditor::logging::category`, so no code changes; the migration plan is where categories are named                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                         | `Logging` writes under an unrecorded category                                                                                                                                                                                                                                                             | §10                                  |
| P11 | Build rules for `apps/vagent`, its tests and its fuzz targets                                                                                                                                                                                                                                                                                                                                                                                                                    | `Makefile`                                                                                                                                                                                                                                            | Program targets need explicit rules; `apps/common/xanadu/` is globbed, apps are not                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                               | The library code builds, but there is no `vagent` binary and no tests run                                                                                                                                                                                                                                 | §11.1, §15                           |
| P12 | Maintain the VM's Dewey path only when an oracle path or a cut callback is set                                                                                                                                                                                                                                                                                                                                                                                                   | `vortex_vm.cpp` (`pushChoicePoint`, `backtrack`)                                                                                                                                                                                                      | The path serves the oracle and cut-callback machinery, which vagent never sets; it is private VM state, and `setCurrentDeweyPath` can only reset it between turns, not between statements                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                         | Each turn would copy O(k²) small integers for k choice points, bounded only by fuel                                                                                                                                                                                                                       | §4.2, §4.4                           |
| P13 | When `discard` releases the last outstanding mark, clear the trail                                                                                                                                                                                                                                                                                                                                                                                                               | `zigzag/arena_manifold.cpp` (`ArenaManifold::discard`)                                                                                                                                                                                                | With no mark outstanding no choice point can replay the trail, but the trail is private and no public call clears it                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                              | The trail would grow with every committed turn until checkpoint and resume reclaimed it                                                                                                                                                                                                                   | §4.2, §4.4                           |
| P14 | `forgetSender(prefix)`: erase every remembered id of one sender, called by the adapter on `ChildStopping`, `ChildDown` or removal from `$peers`; an amendment to P3                                                                                                                                                                                                                                                                                                              | `mesh_actor.{hpp,cpp}`                                                                                                                                                                                                                                | A floor arrives only on a later envelope from the same sender, so a sender that stops sending leaves its last few ids remembered for ever; only the runtime can erase them                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        | Each stopped sender would leave a handful of remembered ids for ever, so a receiver could outlive only about a thousand stopped senders                                                                                                                                                                   | §7.3, §15                            |
| P15 | `ActorExecution` carries the actor's spawn request (`spawnRequest`, the `ActorSpawn` the actor was created or resumed from)                                                                                                                                                                                                                                                                                                                                                      | `mesh_actor.{hpp,cpp}`                                                                                                                                                                                                                                | §4.1 has the child read its name and parameters from the spawn capability, which `ActorContinuation` keeps, but the executor is handed only the pid, grant, message and cursor; the request lives in the runtime's private actor record. The adapter could keep its own table filled when it calls `spawn`, but that table is empty for a child spawned by a remote parent through `receive` and for an agent rebuilt by `resume` on another node, which are exactly the cases where parameters must survive                                                                                                                                                                                      | Parameters reach only children spawned on the same node in the same process; migration and remote spawns lose them                                                                                                                                                                                        | §4.1, §4.5                           |
| P16 | Handle operands. (a) `#Point out, ref`, appended after `ChoiceDepth`: make the output cell an `OpHandle` whose target is the cell the input's value names. (b) On the **input** wing only, an operand slot that is an `OpHandle` resolves to its target; the output wing never follows, so a handle can be rebound by `#Point`                                                                                                                                                   | `vortex_vm.{hpp,cpp}` (one `case`, about 12 lines), `vortex_core.cpp` `wingOf` (about 6 lines), the opcode name tables in `vql/compiler.cpp` and `vpl/compiler.cpp`, tests                                                                            | Operand resolution is inside `wingOf` and `step`. Building iteration 2 showed that no opcode follows a ref held in a value, so running code can reach a cell minted at run time (an activation frame, an intention frame, a list element) only by writing the ref into the consuming opcode's operand slot first, which edits the program graph and costs a cycle per operand. Refs held as Int64 values are not remapped by checkpoint, but `OpHandle` cells are, so locals in such cells survive `resume` (`design/projects/vagent-review/impl-frames-analysis.md`)                                                                                                                             | Locals live in static registers shared by every activation, so a plan cannot suspend mid-body without copying each live local into its intention frame and back (about 120 cycles per wait), or every local access pokes the program graph (3 to 5 cycles each). Either way §5.8 holds only by workaround | §5.6, §5.8, §5.9, §6.6               |
| P26 | Epistemic Ingestion & Host Substrate: `std:io:read_file`, `std:io:read_stdin`, `std:env:args`, `std:io:print`, `std:io:eprint`. Add `setArgs` to `VortexStdLib`. Enforce 64 MiB scratch cap and `ActorError::ResourceLimit`. Prohibit disk writes.                                                                                                                                                                                                                               | `apps/common/xanadu/vortex/vortex_stdlib.{hpp,cpp}`, `apps/vagent/main.cpp`                                                                                                                                                                           | External host filesystem and CLI arguments cannot be reached from sandbox. Ingestion must enforce fuel via `consumeWork`.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                         | Host CLI must pass all source files through `--send` percept strings. CLI cannot pass arguments. Violates Nelsonian persistence invariant (V9).                                                                                                                                                           | §10.2, §10.3, V9                     |
| P27 | First-Class ZigZag Primitives: `make_cell`, `text_of`, `set_text`, `set_value`, `resolve_dim`, and `promote` in `std:zigzag` returning typed `Result`. Make `boundStore_` mutable `Store*`. Fix `zzCloneToChain` 2-degree rank end append. Include `d.dims`.                                                                                                                                                                                                                     | `apps/common/xanadu/vortex/vortex_stdlib.{hpp,cpp}`, `zigzag::promote`                                                                                                                                                                                | VAgent programs cannot build or seal cell manifolds natively without sentinels. Missing primitives in `VortexStdLib`.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                             | Manifold manipulation remains locked in C++ `lowerProgram`. Standalone self-hosted compiler cannot build AST or seal bytecode.                                                                                                                                                                            | §10.4, V9, V10                       |
| P28 | Metacircular Pipeline & Swarm Coordination: `behavior StagedCompiler` for single-turn intra-file compilation; `agent CompilerCoordinator` for distributed mesh compilation exchanging immutable `MicroVersion` literals `@<id>`.                                                                                                                                                                                                                                                 | `apps/common/xanadu/vagent/stdlib/compiler.vagent`, `apps/common/xanadu/vagent/stdlib/*.vagent`                                                                                                                                                       | Orchestrating 11 stdlib compiler passes across actors requires shared coordination pattern preserving Spool-Mesh memory isolation.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                | Compiler passes remain fragmented modules without an orchestrator; cannot compile multi-module projects.                                                                                                                                                                                                  | §10, §12.7                           |
| P29 | Dynamic Image Spawning: Expose `spawn image(root, grant)` performative in `VagentAdapter` dispatching through `MeshActorRuntime::spawn` with cached `ActorLineage{fold, store}` and cooperative P4 wake.                                                                                                                                                                                                                                                                         | `apps/vagent/main.cpp`, `apps/common/xanadu/vagent/adapter.{hpp,cpp}`, `executor.cpp`                                                                                                                                                                 | Live actors on the mesh can only be launched via C++ `MeshActorRuntime::spawn`. The adapter must validate manifold images and anchor rebuilt manifolds in runtime cache.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                          | Standalone execution must exit to host C++ `main.cpp` runner to spawn actors.                                                                                                                                                                                                                             | §7.1, §9.1                           |
| P30 | Algebraic Pattern Matching: `match ... with` and `let Pat := e else { b }` compiling to deterministic decision trees (`#Equal`, `#Branch`); zero `#Choice`/`#Fail` opcodes.                                                                                                                                                                                                                                                                                                      | `apps/common/xanadu/vagent/token.hpp`, `lexer.cpp`, `parser.cpp`, `checker.cpp`, `compiler.cpp`                                                                                                                                                       | Pattern matching cannot use backtracking choice points without corrupting the VM choice stack and destroying the arena trail. Must be deterministic decision tree.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                | Prolix 50-line nested `if/else if` cascades with manual field projections. Fragile AST traversals.                                                                                                                                                                                                        | §8.8, §8.9, §9.1, §9.3               |
| P31 | Strict 1-Based VAgent Indexing over a 0-based VM: Unify VAgent's surface indexing for strings, lists and tuples to 1-based ($[1, N]$). Negative indexing $N + 1 + k$ for strings and slice bounds. Out-of-bounds yields `#Fail`. Static check `E101` rejects literal 0 positions. The VM's `#RANK_AT`/`#RANK_SLICE` are 0-based and frontend-neutral; VAgent translates its 1-based operands at lowering. `ByteAt` and `str_slice` remain deliberate 0-based builtin exceptions. | `apps/common/xanadu/vagent/checker.cpp`, `compiler.cpp`, `materialize.cpp`, `stdlib/*.vagent`, `apps/common/xanadu/vortex/host_ops.cpp`, `vortex_stdlib_routines.cpp`                                                                                 | The VM must not encode a frontend's index base. Each frontend owns its surface base and translates at its boundary. Indexing 0 in VAgent must be rejected statically.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                             | A frontend-specific base inside the VM forces every other frontend to inherit it. VAgent stays uniformly 1-based while siblings keep their own conventions.                                                                                                                                               | §8.3, §9.1, V17                      |
| P32 | Canonical `Opt<T>` and Goal-Directed Failure: superseded by 4.1. There is no `Opt<T>`; a place initialised to `none` may be empty and fails when read empty; `?.`, `??`, `opt?` and `opt!` are gone.                                                                                                                                                                                                                                                                             | `apps/common/xanadu/vagent/token.hpp`, `parser.cpp`, `checker.cpp`, `compiler.cpp`                                                                                                                                                                    | Superseded: reading an empty place emits `#Fail`, and `\|` supplies a fallback. Sentinels stay forbidden.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                         | Fragile sentinel values and string leaks; inconsistent `is_some` checks across stdlib.                                                                                                                                                                                                                    | §8.7, §9.1, V19                      |
| P33 | Lexical Disambiguation of `?` & Dual-Form Scanning: Lexer emits `TokenKind::LogicVariable` for `?ident`. (4.1 drops the `?.` and `??` tokens.) Delete `allowScan_` parser modal state. Fix `?` precedence below `&`. Implement `scan subject with { ... }`.                                                                                                                                                                                                                      | `apps/common/xanadu/vagent/token.hpp`, `lexer.cpp`, `parser.cpp`                                                                                                                                                                                      | Modal parser state is fragile and context-dependent. The lexical scanner must distinguish `?ident`, `?.`, `??`, `?`, and `opt?` cleanly.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                          | Fragile modal parser state hacks and inverted scanning operator precedence.                                                                                                                                                                                                                               | §8.1, §8.4, §8.9                     |
| P34 | Banishment of Semicolon as Disjunction: Enforce 4-tier operator hierarchy. Ban `;` as disjunction. Restrict `;` and `\n` to statement sequencing. Conjunction is `&`, alternation is `\|`. Automatically cut choice points at statement boundaries (`#CutChoiceDepth`).                                                                                                                                                                                                          | `apps/common/xanadu/vagent/parser.cpp`, `compiler.cpp`                                                                                                                                                                                                | Semicolons must not leak choice points across procedural plan steps. Disjunction in procedural blocks creates catastrophic ambiguity.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                             | Choice point leaks across plan steps; syntactic ambiguity between plan steps and Prolog disjunctions.                                                                                                                                                                                                     | §8.2, §8.4, V18                      |
| P35 | Orthogonal Delimiter Partitioning: Free `[...]` from declaration headers: replace `on Event [guard]` with `on Event where guard`. Partition `(...)` tuples, `[...]` lists (with `...` spread), `{...}` records/maps.                                                                                                                                                                                                                                                             | `apps/common/xanadu/vagent/parser.cpp`, `ast.hpp`, `stdlib/*.vagent`                                                                                                                                                                                  | Overloaded brackets create syntactic ambiguity between guards, list literals, and subscriptions. Standardizing `where` unifies handler and plan guards.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                           | Retain overloaded brackets in event handlers, plan headers, and pattern destructuring.                                                                                                                                                                                                                    | §8.1, §8.5, §8.9                     |
| P36 | Multi-Arm Plan Guards & Speculation Isolation: Multi-arm plans (`where =>`, `case =>`, `default =>`). Lower to contiguous `+d.clause` cells (`PlanName$k`). Speculation isolation via `m_arm = arena.mark()` and `cp_arm = vm.choiceStack().size()`, executing `vm.cut(cp_arm)` before `arena.release(m_arm)`.                                                                                                                                                                   | `apps/common/xanadu/vagent/ast.hpp`, `parser.cpp`, `checker.cpp`, `compiler.cpp`, `agent_executor.cpp`                                                                                                                                                | Intra-turn rollback on arm failure requires coordinating VM choice stack unwinding and arena trail release to prevent choice stack desynchronization.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                             | Verbose goal signature duplication; lack of untried-arm reconsideration at execution failure site.                                                                                                                                                                                                        | §6.2, §6.3, §9.1, §9.4, V20          |
| P37 | Tree-Backed `Map<K, V>` on `d.left` & `d.right`: 2-degree binary search tree manifold over orthogonal dimensions `d.left` and `d.right` with invariant in-order rank on `+d.step`, fuel tracking (`consumeWork()`), reserved keyword `Map`, and subscripting.                                                                                                                                                                                                                    | `apps/common/xanadu/vagent/ast.hpp`, `parser.cpp`, `checker.cpp`, `compiler.cpp`, `apps/common/xanadu/vortex/vortex_stdlib.cpp`                                                                                                                       | Embedding binary search trees in ZigZag requires two orthogonal branching dimensions. Traversals must consume fuel proportional to depth.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                         | Compiler symbol tables and environments forced to use $O(N)$ linear scans over association lists.                                                                                                                                                                                                         | §5.1, §5.9, §10.5, P37               |
| P38 | First-Class MicroVersion Literals & Hypertime Substrate: Add `TokenKind::At`, `TokenKind::MicroVersionLiteral` (`@<id>`), primitive type `MicroVersion`, `spawn image` overloading, and `std:hypertime` module hooking into `Chronofilade` ($O(\log N)$ LCA, depth, jump).                                                                                                                                                                                                       | `apps/common/xanadu/vagent/token.hpp`, `lexer.cpp`, `ast.hpp`, `checker.cpp`, `vortex_stdlib.{hpp,cpp}`, `enfilade/chronofilade.hpp`                                                                                                                  | Unforgeable hypertime versioning and $O(\log N)$ Lowest Common Ancestor calculation require direct integration with the `Store`'s `Chronofilade`.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                 | Versions remain stringly-typed unvalidated strings `Str`, leading to invalid versions and $O(N)$ ancestry scans.                                                                                                                                                                                          | §8.1, §8.7, §10.6, V21               |
| —   | Capability-bearing senders (`receive` admits `ActorSend` only from the owner)                                                                                                                                                                                                                                                                                                                                                                                                    | `mesh_actor.cpp`                                                                                                                                                                                                                                      | not proposed                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                      | single-owner societies (U-A2)                                                                                                                                                                                                                                                                             | —                                    |

P2, P3, P5, P7 and P8 remove ceilings and unfairness that would affect any long-lived actor, not
only vagent's; the mesh was built for bounded jobs. The prerequisites in the header are changes
their own documents propose and are approved there. Without Vlog §6's clause database, beliefs
cannot be built, so it is load-bearing for §6. Without vicon §6's scanning functions, the `?`
scanning in §12.3 is unavailable and a program parses with `std:string` functions instead.

### 11.3 Deterministic turn harness (U-A10)

**Test declarations are host-side initially.** Use a manual clock, in-memory transport,
deterministic capability issuer and mock native bindings. A test can initialize an agent, deliver
one input, execute exactly one turn, inspect state and staged output, and complete an effect later.
Assert state by stable names and structural values, not allocation-dependent Cells. Expose the
staged outbox at the commit/drain boundary, preserving its exact order. Add a separate
run-until-idle operation with a strict turn limit. Script all turn sources, times and mock outcomes
for deterministic paired-run tests; do not require durable recording for them.

Cover rollback, hard-failure recovery, initialize-once, await capture, duplicate/reordered delivery,
condition faults, timer reconstruction, cancellation and late results. Runtime integration tests
must also exercise queues, retries and lease behavior: one-arena tests cannot establish those.

Place the tests under `tests/xuzz/`, beside the existing mesh/runtime tests. A future `test` syntax
can lower to this driver; the compiler does not depend on a second parser. **Gate:** failure
injection proves failed turns drain no staged actions, and earlier committed plan statements survive
an ordinary later statement failure as §6.7 specifies.

______________________________________________________________________

## 12. Worked examples

### 12.1 Scatter and gather in a holon

> **Implementation status.** Nearly every action in this listing is specified but not lowered:
> `believes`/`findall`/`*e` are checker-admitted phantoms (§6.1, §8.4); `spawn` nested inside the
> `for`/`++` expression is refused by preflight; every `emit`/`believe`/`forget` operand carrying
> `t.query_id`, `q.query_id`, `r.hits`, `workers[i]` or `t.source` fails the §8.6 marshal and
> degrades to a silent stub; `emit … for <expr>` accepts only a plain name. The declarations,
> handlers' scalar guards and the `for i in 1 to partitions` skeleton do parse and check. Read it as
> the target fan-out semantics.

```vagent
module demo:search
import std:agent

predicate pending(query_id: Str)
predicate reported(query_id: Str, partition: Int)
predicate hit(query_id: Str, text: Str)

event SearchQuery { query_id: Str, pattern: Str }
event SubTask { query_id: Str, partition: Int, pattern: Str }
event PartitionResult { query_id: Str, partition: Int, hits: [Str] }
event SearchCompleted { query_id: Str, hits: [Str] }

agent Worker {
  on SubTask as t {
    emit PartitionResult{query_id: t.query_id, partition: t.partition,
                         hits: scan_partition(t.partition, t.pattern)} for t.source
  }
  def scan_partition(index: Int, pattern: Str): [Str] {
    ["alpha-" ++ text(index), "beta-" ++ text(index)]
  }
}

agent SearchCoordinator(partitions: Int) {
  var workers: [Agent] := []

  on Initialize {
    for _ in 1 to partitions do workers := workers ++ [spawn Worker() in inner]
  }

  on SearchQuery as q where q.space == outer {
    believe pending(q.query_id)
    for i in 1 to partitions do
      emit SubTask{query_id: q.query_id, partition: i, pattern: q.pattern} in inner for workers[i]
  }

  // A duplicate delivery of one partition fails the guard and changes nothing.
  on PartitionResult as r where r.space == inner & not believes reported(r.query_id, r.partition) {
    believe reported(r.query_id, r.partition)
    for h in r.hits do believe hit(r.query_id, h)
    if *findall(?p, reported(r.query_id, ?p)) == partitions then {
      emit SearchCompleted{query_id: r.query_id, hits: findall(?h, hit(r.query_id, ?h))} in outer
      forget pending(r.query_id)
    }
  }
}
```

Each sub-task goes to one worker, and each worker answers only the coordinator, so a query costs
`partitions` messages each way. The coordinator also receives one reply turn per `SubTask` it sends,
so its mailbox must hold `2 × partitions` (default 128, so up to 64 partitions), or the fan-out must
be windowed. The `if` has no `else`: until every partition has reported, its condition fails, the
`if` succeeds with `()`, and the beliefs written before it stand (§8.2).

### 12.2 Swapping a skill at run time

> **Implementation status.** `send_payload` is an unqualified capacity-method call — the checker
> resolves it through `uses Transport` but scalar lowering refuses it (§8.5); the `emit`s inside the
> skill `def` bodies are member-`def` positions with no host-verb spine and their field operands
> (`data`, `key_id`, `dest`) do not marshal anyway (§8.6); `install Sealed(key_id)` carries a
> variable argument → stub. The declarations and the `not believes sealed()` guard check.

```vagent
event Payload { data: Str }
event SealedPayload { key_id: Str, data: Str }
event SecurityAlert { level: Int }
event OutgoingReport { recipient: Agent, content: Str }
predicate sealed()

capacity Transport {
  def send_payload(dest: Agent, data: Str)
}
skill Loopback implements Transport {
  def send_payload(dest: Agent, data: Str) { emit Payload{data: data} for dest }
}
skill Sealed(key_id: Str) implements Transport {
  def send_payload(dest: Agent, data: Str) {
    emit SealedPayload{key_id: key_id, data: data} for dest
  }
}

behavior Reporter {
  uses Transport
  on OutgoingReport as o { send_payload(o.recipient, o.content) }
}

agent Adaptive(alert_level: Int, key_id: Str) {
  install Loopback()
  behavior Reporter
  on SecurityAlert as a where a.level > alert_level & not believes sealed() {
    install Sealed(key_id)
    believe sealed()
  }
}
```

An `OutgoingReport` before the alert dispatches `send_payload` to `Loopback`. The alert's turn
uninstalls `Loopback` and installs `Sealed`, whose instance carries the capacity name `Transport`.
The next report reaches `Sealed`; `Reporter` is unchanged. `sealed()` is a nullary predicate the
agent believes once sealed, so a second alert's guard fails. `send_payload` is not an `effect`:
emitting is staged messaging, not a device action.

### 12.3 A rover with goals, plans, effects and a reversible choice

`mars:hardware` declares the geometry, the percepts, the capacities and their skills; the mission
module only uses them. `tab`, `match` and `upto` are among the nine compiler-lowered scan builtins
(§8.9) — `import std:goal (tab, match, upto)` names the checker-visible spellings.

> **Implementation status.** This example exercises several surfaces that are specified but not
> lowered today: the `where believes … from self` plan guard and `succeed when believes …` are
> checker-admitted/compiler-refused phantoms (§6.1); unqualified capacity calls (`follow`, `halt`,
> `dock`, `spectra`, `drill_core`, `cost`, `direct`, `ridge`) type-check through `uses` but refuse
> at scalar lowering — only qualified `Cap.m(…)` in statement/RHS position lowers, and only with
> marshalable arguments; every `emit`/`revise`/`adopt`/`achieve` operand carrying a variable or
> field read (`samples`, `m.target_id`, `location`, `reserve_floor`, `settle`, `b.level`, …)
> degrades to a silent stub segment (§8.6); and `within` deadlines must be `Duration` literals, so
> `within settle` does not marshal. Read the listings as the target semantics; the notes mark where
> today's lowering diverges.

```vagent
module mars:hardware

record Point { x: Float, y: Float }

event Position { at: Point }
event Battery { level: Float }

capacity Mobility {
  effect def follow(route: [Point]) within 10min   // fails if a leg loses traction
  effect preempts def halt() within 5s
  effect def dock() within 30min
}
capacity Science {
  effect def spectra(target_id: Str): Str within 1min
  effect def drill_core(target_id: Str) within 15min
}
capacity Routes {
  def direct(from_point: Point, to_point: Point): [Point]
  def ridge(from_point: Point, to_point: Point): [Point]
  def cost(route: [Point]): Float
}

// Its driver posts Position and Battery.
native skill Chassis implements Mobility
native skill Spectrometer implements Science
skill TerrainPlanner(leg_cost: Float) implements Routes {
  def direct(from_point: Point, to_point: Point): [Point] { [to_point] }
  def ridge(from_point: Point, to_point: Point): [Point] {
    [Point{x: from_point.x, y: to_point.y}, to_point]
  }
  def cost(route: [Point]): Float {
    let total := 0.0
    for _ in route do total := total + leg_cost
    total
  }
}
```

```vagent
module mars:exploration
import std:agent
import std:goal (tab, match, upto)
import mars:hardware (Point, Position, Battery, Mobility, Science, Routes, Chassis, Spectrometer,
                      TerrainPlanner)

predicate position(at: Point)
predicate battery(level: Float)

event HazardDetected { kind: Str, severity: Int }
event MissionCommand { target_id: Str, location: Point }
event EmergencyHalted { kind: Str }
event ScienceLog { target_id: Str, mineral: Str }
event SampleSecured { target_id: Str, total: Int }
event SurveyFailed { target_id: Str, cause: Str }
event Heartbeat
event Alive { samples: Int }

goal Survey(target_id: Str, location: Point) perform
goal Reach(location: Point) achieve {
  // phantom: `succeed when believes …` is checker-admitted, compiler-refused (§6.1)
  succeed when believes position(location)
}
goal KeepCharged(floor: Float) maintain {
  // the one lowered belief-query form: `holds believes … from self` (§6.2)
  holds believes battery(?level) from self & level > floor
}

agent MarsSurveyor(hazard_limit: Int, reserve_floor: Float, leg_cost: Float, settle: Duration,
                   heartbeat: Duration) {
  uses Mobility, Science, Routes
  install Chassis()
  install Spectrometer()
  install TerrainPlanner(leg_cost)   // variable arg — marshalArg refuses; stub (§8.6)
  var budget: Float := 0.0
  var samples: Int := 0
  var charging: Intention := none
  var beat: Timer := none

  on Initialize { beat := Schedules.periodic(heartbeat, Heartbeat{}) }
  // Schedules.* is checker-registered but has no lowering yet (§10.4) — stub.
  on Heartbeat { emit Alive{samples: samples} }
  // `samples` is a variable — emit record fields marshal literals/ground
  // terms only, so this degrades to a silent stub (§8.6).

  on Position as p { revise position(p.at) }
  // `p.at` is a field read — does not marshal; silent stub (§8.6).
  on Battery as b {
    revise battery(b.level)   // field read — silent stub (§8.6)
    // `charging` may be empty: reading it fails while empty, so
    // `not charging` tests that no intention is saved (§8.2).
    // `adopt KeepCharged(reserve_floor)` carries a variable arg — marshalArg
    // refuses identifiers, so this degrades to a silent stub (§8.6).
    if not charging then charging := adopt KeepCharged(reserve_floor)
  }

  on HazardDetected as h where h.severity > hazard_limit {
    halt()   // unqualified effect call — checker-admitted, compiler-refused (§8.5)
    for i in intentions() do
      if is_maintain(i) then { for r in restorers(i) do drop r } else drop i
    // intentions()/is_maintain/restorers are std:agent helpers — deferred (§10.1)
    emit EmergencyHalted{kind: h.kind}   // field read — silent stub (§8.6)
  }

  on MissionCommand as m { adopt Survey(m.target_id, m.location) }
  // field-read args — marshalArg refuses; silent stub (§8.6)

  plan survey for Survey {
    // `location`/`target_id` are variables — marshalArg refuses; silent stub.
    achieve Reach(location) else {
      emit SurveyFailed{target_id: target_id, cause: cause}  // vars — silent stub
      fail
    }
    // spectra/drill_core are unqualified effect calls — phantom (§8.5);
    // their args are variables too.
    let reading := spectra(target_id)
    let mineral := reading ? (tab(match("SPEC:")) & tab(upto(";")))
    // the scan builtins tab/match/upto ARE compiler-lowered (§8.9)
    emit ScienceLog{target_id: target_id, mineral: mineral}  // vars — silent stub
    drill_core(target_id)
    samples := samples + 1
    emit SampleSecured{target_id: target_id, total: samples}  // vars — silent stub
  }

  // Choose a route inside one statement: a failed arm restores budget.
  // phantom: the `where believes … from self` plan guard has no lowering
  // (§6.1); cost/direct/ridge are unqualified skill-capacity calls and
  // `install TerrainPlanner(leg_cost)` above carries a variable arg — all
  // stub or refuse (§8.5/§8.6).
  plan travel for Reach where believes position(?here) from self & believes battery(?level) from self {
    let route := (budget <- level - cost(direct(here, location))
                  & budget > reserve_floor & direct(here, location))
               | (budget <- level - cost(ridge(here, location))
                  & budget > reserve_floor & ridge(here, location))
    follow(route)   // unqualified effect call + variable arg — phantom/stub (§8.5/§8.6)
    // `location` is a variable and `settle` a non-literal Duration — the
    // await term and `within` do not marshal; silent stub (§8.6).
    await position(location) within settle
  }

  plan recharge for KeepCharged {
    dock()   // unqualified effect call — phantom (§8.5)
    // await-term operands marshal ground terms only — `?level` refuses;
    // the guard is a '[' … ']' bracket, and `within` needs a literal.
    await battery(?level) [level > floor] within 30s
  }
}
```

What happens:

1. `Initialize` starts a periodic timer. Every `heartbeat` the adapter asks for a wake turn and
   delivers `Heartbeat{}` to the rover itself, which reports its sample count; the timer is an entry
   in `$timers`, so it survives checkpoint and resume, and `Schedules.cancel(beat)` would stop it.
1. The first `Battery` percept believes the level and adopts `KeepCharged`, a goal intention that
   watches `battery`. Adopting it only once a level is believed keeps the closed-world base from
   sending the rover to dock at start-up (§6.3).
1. `MissionCommand` adopts `Survey`; its first wake turn selects `survey`, whose
   `achieve Reach(location)` creates a subgoal and suspends `Survey`.
1. `Reach`'s wake turn selects `travel`, whose `where` binds `here` and `level`. The route statement
   tries the direct arm; if `budget > reserve_floor` fails, the trail restores `budget` and the
   ridge arm runs. The statement's cut keeps the chosen arm's `budget`.
1. `follow(route)` stages the effect and suspends `Reach`. While the chassis drives, the agent
   handles percepts and other messages in their own turns. `succeed when` is not tested meanwhile.
1. When the drive ends, `travel` awaits the final `Position` percept, which may arrive before or
   after `EffectDone`; `await` tests the base first, so either order works. `Reach` succeeds and
   `Survey` resumes, then runs `spectra` and `drill_core`, each a suspension.
1. If a leg loses traction, `follow` fails, hence `travel`; `Reach` has no other plan and fails;
   `Survey`'s `else` emits `SurveyFailed`, which stands, and fails `survey`. The rover is wherever
   it stopped and `budget` keeps the value written in the earlier turn.
1. If the battery falls below `reserve_floor`, `KeepCharged`'s `holds` fails at a turn end and a
   restorer runs `recharge`, which docks and then waits for a level above the floor, so a late
   percept does not count against it. If docking fails, re-adoption waits for
   `vagent.maintain_backoff`.
1. A `HazardDetected` is handled in its own turn, including during a drive. Every top-level
   intention but the maintain goal is dropped, and a docking restorer with them, which also sets
   `KeepCharged`'s back-off so the rover does not start docking again at once. Dropping `Survey`
   drops `Reach` with it and stages the chassis's `cancel` for `follow`; `Survey`'s `else` does not
   run, because `Survey` itself ended. The drain sends that cancel before new effects, and `halt` is
   declared `effect preempts` on `Mobility`, so the chassis starts it at once and ends the drive
   whatever the cancel achieves. A restorer the settle loop might adopt in the same turn runs no
   plan until a later wake turn, and the back-off set by dropping the docking restorer stops one
   being adopted at all. The drive's later result is counted as late.
1. The method calls in `travel` (`cost(direct(…))` inside `&` and `|`) are calls from speculative
   positions, which only P1 makes possible.

### 12.4 Delegation, questions and waiting for a told fact

> **Implementation status.** As in §12.3, this listing is the target semantics. Every verb operand
> below that names a variable or reads a field — `delivered(order_id)`, `spawn Warehouse(units)`,
> `ask warehouse.stock(item)`, `achieve Fetch(…) by courier`, `await delivered(order_id)`, the
> `emit Shortage{…}` fields, `adopt Handle(o.order_id, …)` — fails the §8.6 marshal or the
> `Duration`-literal `within` rule and degrades to a silent stub (or, for `spawn`, silently drops
> the arguments and spawns the agent without them). `tell`'s peer must be a plain agent name —
> `parent` is a keyword binding, not an `Identifier` operand. Only the declarations, `answer`,
> scalar `var`/comparison logic and the nullary `spawn Courier()` shape lower today.

```vagent
module demo:depot
import std:agent

predicate delivered(order_id: Str)
question stock(item: Str): Int

event Order { order_id: Str, item: Str, count: Int }
event Shortage { item: Str, cause: Str }

goal Handle(order_id: Str, item: Str, count: Int) perform
goal Fetch(order_id: Str, item: Str, count: Int) perform

agent Warehouse(units: Int) {
  answer stock(item: Str): Int { units }
}

agent Courier {
  plan fetch for Fetch {
    // A real courier would act here; it tells its delegator what it carried.
    tell parent delivered(order_id)
  }
}

agent Dispatcher(units: Int, deadline: Duration) {
  var warehouse: Agent := none
  var courier: Agent := none

  on Initialize {
    warehouse := spawn Warehouse(units) in inner
    courier := spawn Courier() in inner
  }
  on Order as o { adopt Handle(o.order_id, o.item, o.count) }

  plan handle for Handle {
    let available := ask warehouse.stock(item) within deadline else 0
    if available < count then {
      emit Shortage{item: item, cause: "stock"}
      fail
    }
    achieve Fetch(order_id, item, count) by courier within deadline else {
      emit Shortage{item: item, cause: cause}
      fail
    }
    await delivered(order_id) within deadline
  }
}
```

`vagent run demo:depot/Dispatcher(40, 5s)` starts the dispatcher, which spawns its warehouse and
courier (§8.8). `ask` suspends `handle` until the warehouse's turn returns its answer, checked
against `question stock`, or substitutes `0` at the deadline. The comparison `available < count`
fails when stock suffices, so the total `if` does nothing. `achieve … by courier` sends the
`achieve` performative; the courier's default `accepts` takes delegation from its parent and adopts
`Fetch` with the dispatcher as delegator. When `fetch` ends, the courier stages the `tell` and then
the `outcome`. Delivery is unordered, so the dispatcher may learn of the outcome before the fact:
the final `await` finds the fact already believed, or waits for it. The fact names the order, so a
delivery for an earlier order cannot satisfy a later one. The courier's name is known as soon as the
spawn is staged, so `courier` holds it from `Initialize` on; if the spawn is refused, `SpawnFailed`
is raised and every delivery to that name fails, so the `achieve` fails with that cause. `warehouse`
and `courier` start as `none` because a field needs an initial value and no name exists before
`Initialize` runs, which is always before the first `Order` is dispatched (§4.1).

### 12.5 Bounded Contract-Net library conversation (U-A13)

This is a library-level transition contract illustrating the deferred U-A13 library direction, not
new grammar, complete source, or a claim that the library is built. This worked example is confined
to one node and one owner, with one shared, nondecreasing injected clock for all turn times; no
migration is allowed during a conversation. A multi-node or migrating variant must separately
specify clock domains, skew and expiry semantics before reusing these comparisons. Messages use
declared typed events, existing `emit`, handlers, goals, fields, deadlines and cancellations. A
reply is authorized by its conversation role and expected sender, not merely its event type.

A coordinator obtains a conversation id from a program-declared native `Correlation` capacity, whose
effect returns a host-issued unique opaque string under a deadline. Its host binding must not
reissue an id after restart/restore; its concrete issuance mechanism is a library prerequisite.
Obtain the id once, persist it in conversation state, and never replace it on resuming that
conversation. Do not use a restorable local counter alone. A test binding supplies deterministic
fresh ids. The coordinator snapshots `members(inner)` into a participant list and excludes self.
Each event carries `conversation: Str`; participant-specific events additionally carry the expected
participant `Agent`. Store a per-conversation record with phase, deadline, participant statuses,
proposals, selected participant and final result; use copied values or declared keyed predicates.
Participant state is keyed by `(coordinator name, conversation id)`.

Every protocol event carries `expires_at: Time`, the conversation's fixed maximum validity time.
`CallForProposal` also carries `collect_until: Time` and `offer_until: Time`; require
`now < collect_until <= offer_until <= expires_at`, all within configured conversation limits.
`Proposal` echoes the offer deadline. `Accept` carries `result_until: Time`; require
`now < result_until <= expires_at` both when creating it and when the participant accepts work. An
invalid or elapsed result deadline closes/refuses the offer without adopting a work goal. These are
explicit fields, not the implicit event `time`; compare them against the receiver's `Clock.now()`
under this example's shared-clock assumption. Reject any event at or after `expires_at`, before
creating state. An offer can be accepted only before `offer_until`, and a result only before
`result_until`. State retains the original deadlines; subsequent messages may not extend them. Every
state-creating control event is validated for expected coordinator/role, participant identity,
bounds and expiry before allocating records.

| Phase/input                                              | Checks and state transition                                                                                                                                                                                                                                 | Staged action                                                                                                                                     |
| -------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------- |
| Start                                                    | Allocate id; snapshot members; set collecting deadline and pending status per participant.                                                                                                                                                                  | Emit `CallForProposal` to that list; schedule a deadline event.                                                                                   |
| Participant receives `CallForProposal`                   | Require expected coordinator, addressed participant, valid deadlines and fresh/open id; record the offer once. Unknown expired or closed ids do not reopen.                                                                                                 | Emit `Proposal` with cost or `Refusal`; a duplicate request reuses its recorded response without starting work.                                   |
| `Proposal` or `Refusal`                                  | Require collecting phase, matching id, `source` equal to a snapshotted participant, and its status still pending; record one terminal response for that participant.                                                                                        | None until all respond or the deadline is processed.                                                                                              |
| Collection closes                                        | Choose the cheapest valid proposal; break ties by participant name; mark that participant selected and all others rejected. Empty proposals mean failed conversation.                                                                                       | Send `Accept` to selected participant and `Reject` to others; establish result deadline, or emit terminal failure.                                |
| Participant receives `Accept`                            | Require matching coordinator/id, proposed state and unexpired offer; change once to executing and adopt a work goal. Duplicate accepts never adopt twice.                                                                                                   | Work goal later emits `Result` or `Failure` for the same id and participant.                                                                      |
| Participant receives `Reject`                            | Require expected coordinator/id and valid original expiry. Close a proposed offer, or record a closed tombstone if its request has not arrived. Ignore in executing or terminal state; rejection cannot cancel accepted work.                               | No work goal is adopted.                                                                                                                          |
| Participant receives `Cancel`                            | Require expected coordinator/id and valid original expiry. In proposed or executing state, record terminal cancelled state and detach the matching work intention id in this turn; an unknown id creates a closed tombstone. Terminal state stays terminal. | Drop that work intention and its subgoals, staging best-effort effect cancellation under §6.4. No later local completion sends a protocol result. |
| `Result` or `Failure`                                    | Require waiting-result phase, matching id and source equal to the selected participant; capture first terminal outcome.                                                                                                                                     | End conversation and notify its caller.                                                                                                           |
| Deadline, caller cancellation, or known participant loss | Collection closes with proposals already received; a selected-participant failure while waiting ends the conversation once. Cancellation closes immediately.                                                                                                | Reject outstanding offers or send `Cancel` to selected participant as applicable.                                                                 |
| Late, duplicate or wrong-participant event               | Reject without changing live conversation state or starting work.                                                                                                                                                                                           | Count or report according to a bounded diagnostics policy.                                                                                        |

Handlers validate `occurrence.source` presence and compare its agent name before reading a result as
a participant response. They record matched payloads in conversation state, so later waits do not
retain unlinked event cells. A collection deadline uses turn-time comparisons: a response processed
at or after the deadline is late even if the timer notification is delayed. Result and offer
deadlines use the same rule. Cancellation/result races follow actual processed turn order; the first
valid terminal transition wins, and subsequent transitions cannot reopen the conversation.
Reject/cancel may precede a delayed call-for-proposal or acceptance. Retain a closed tombstone until
both the original `expires_at` and the retry horizon after closing have passed; all later messages
are independently rejected by expiry. The participant closes its record and drops its matching work
goal atomically in its successful cancellation turn; duplicate cancels are no-ops. A work-goal
completion handler checks that the record is still executing before emitting `Result`/`Failure`. A
completion after cancellation cannot restart work or send a fresh result; an already emitted result
may still arrive and is ignored by a coordinator that has closed. If the participant already
committed a terminal result before processing cancel, that terminal state wins and cannot be undone.
No cancellation retracts physical effects already performed; §6.4 cancellation stays best effort.
Late accepts require an open proposed record and are ignored after closure or expiry.

Participant offer expiry closes an unaccepted proposal; execution deadline drops its work goal and
closes the record under the same rules as cancellation. Bound concurrent conversations, pending
requests, closed records and payload bytes, rejecting excess new requests without evicting a live
cancellation tombstone. Known loss in this same-node example means an orderly child-stop signal
available to its monitor/parent. The baseline cannot detect an unreported local crash; deadlines
cover that silence. A later distributed variant can additionally consume monitored remote
`ActorDown` under §5.4, without assuming prompt or universal loss detection.

Example trace for §11.3: coordinator C starts id q with participants P and Q; Q's proposal arrives
first, P's twice; only the first P proposal changes its status. The collection closes and selects P
by price, Q gets rejected. A result from Q cannot satisfy P's wait. P's first valid result ends q; a
duplicate is ignored. In a second run, cancellation arrives before P's delayed acceptance: P's
tombstone prevents starting work. In a third run, cancel arrives after P starts a work goal with an
active effect: P closes the record, drops that intention and stages its effect cancel; duplicated
cancel, delayed accept and late effect completion cannot reopen it or emit a fresh result. Test
result-before-cancel as the opposite terminal order, refusal, all deadlines, an acceptance whose
execution deadline has already elapsed (no work is adopted), orderly loss and restoration under the
same node/clock constraint. An unreported local crash resolves only by deadline; remote loss
requires the later distributed variant. Use identical scripted clocks and ids. A full source example
and the Correlation binding contract remain prerequisites to adopting the library; no dedicated
`protocol` syntax is required for this model.

### 12.6 Small examples: one concept, then one interaction

Each fenced unit below is a separate example with its own declarations; do not concatenate them. The
harness of §11.3 delivers the named events and supplies native bindings where stated. Agent names
are minted by the launcher/spawn machinery, not typed as literals. An `emit` is observed in the
staged outbox; it does not print, and its receivers still need their own turns. These are
specification examples, not programs verified by a built vagent compiler (§1).

#### Fields, locals and assignment: `var`, `let`, `:=`

```vagent
event Add { amount: Int }

agent Sum {
  var total: Int := 0
  on Add as a {
    let next := total + a.amount
    total := next
  }
}
```

Deliver `Add{amount: 3}`, then `Add{amount: 2}` in separate turns: `total` becomes 3, then 5. `var`
creates persistent agent state, while `let` creates a local for that handler activation. `as a`
names this event; without it, the handler reads `occurrence.amount`. The parameter name `amount` is
a field of the event, not an automatically imported local. `:=` is permitted here because each
assignment is a bounded statement (§8.3). The local disappears after the turn; `total` survives it.

#### Conditions test success: `if`, guards, total `if`

```vagent
event Enable
event Work
predicate enabled()

agent Switch {
  var count: Int := 0
  on Enable { believe enabled() }
  on Work {
    if believes enabled() then count := count + 1
  }
}
```

A `Work{}` before `Enable{}` leaves `count` at 0 and the handler succeeds. After enabling, it
increments. `if` without `else` succeeds with `()` when its condition fails; it does not fail the
handler. The condition is the query itself, not a flag: there is no `Bool` value to compare with
`true`, and the same rule covers `not`, `&` and `|` operands and declaration-level conditions
(`where`, handler guards, `await` guards, goal conditions). Conditions and guards are pure;
assignments belong in the body (§8.2).

#### First result versus search: `|`, comparisons and parentheses

```vagent
event Check

agent Match(value: Int) {
  var first: Int := 0
  var matched: Int := 0
  on Check {
    let n := (1 | 2)
    first := n
    matched := value == (1 | 2)
  }
}
```

For `Match(2)`, `first` becomes 1 while `matched` becomes 2. A bounded `let` takes the first result
and cuts its remaining alternatives. The comparison can instead search its right operand: 1 does not
match 2, so it tries 2 and succeeds with it. For `Match(3)` the comparison fails, so the handler
fails and its write to `first` is undone. The parentheses matter: `value == 1 | 2` means
`(value == 1) | 2`, whose right arm always succeeds. `|` is alternation, not boolean-or (§8.4).

#### Reversible choice inside one statement: `<-`, `&`, `|`

```vagent
event Choose

agent Route {
  var budget: Int := 5
  var route: Str := ""
  on Choose {
    let chosen := (budget <- 1 & budget > 2 & "first")
                | (budget <- 3 & "second")
    route := chosen
  }
}
```

The first arm changes `budget` to 1, then its comparison fails. Backtracking restores 5 before the
second arm runs. That arm sets 3 and produces `"second"`; the bounded statement keeps its first
successful result, so `route` becomes `"second"` and `budget` remains 3. `<-` produces `()`, and `&`
continues to the next expression; the string at the end supplies the value assigned to `chosen`.
`budget := 1` in an alternation arm would be rejected because `:=` is restricted to bounded
positions. The reversibility shown here ends with this statement, not a later turn.

#### Iterate over known values or a condition: `for`, `in`, `while`, `do`

```vagent
event Run
agent Loops {
  var total: Int := 0
  on Run {
    for n in [1, 2, 3] do total := total + n
    while total < 8 do total := total + 1
  }
}
```

For one Run, the list loop adds three values, leaving `total` at 6. The `while` then adds one until
its pure condition fails at 8; the loop finishes successfully. `for` evaluates its list or range
once, then runs a bounded body for each element. Its body writes are retained, rather than undone to
obtain the next element. `for n in 1 to 3 do ...` would visit the same integers, including both
ends. `!xs` instead generates individual values in an expression: a bounded `let x := !xs` takes
just the first one. Passing that scalar to `for ... in` is not a list traversal. A failure in a loop
body fails the enclosing loop statement; this handler then rolls back as in the earlier handler
example. Suspending in a list/range loop is permitted only at §6.6's statement positions; a
`for believes` query loop cannot suspend.

#### Ordinary calls and contracts: `def`, `return`, `requires`, `ensures`

```vagent
event Set { value: Int }
agent Limits {
  var stored: Int := 0
  def capped(value: Int) { value > 5 | value }
  def store(value: Int) requires value >= 0 ensures stored >= 0 {
    stored := value
  }
  on Set as s { store(capped(s.value)) }
}
```

For `Set{value: 9}`, `value > 5` succeeds with its right operand, 5, which is `capped`'s value;
otherwise the comparison fails and `|` tries `value`. A method's last expression supplies its
result, so the goal-directed form needs no `if` or early `return`, and that value also gives
`capped` its result type, `Int` (§8.5). An ordinary call returns inside the same turn: it does not
create an intention or suspend. The method's precondition checks the argument before its body; the
postcondition checks the field when the method completes. Both are pure conditions. Here a
nonnegative input satisfies both and leaves a nonnegative `stored`. For `Set{value: -2}`, the helper
returns -2, `requires` fails, and the call fails with cause `contract`; the handler leaves its
previous field value unchanged. `return` exits only its method and is accepted in a bounded
position. It does not fail that method, finish an agent, or replace `yield`. The `store` method
writes a field and therefore cannot be called from a guard, goal condition or read-only `answer`,
even though `capped` is pure.

#### String scanning versus query bindings: the two uses of `?`

```vagent
import std:goal (tab, match, upto)
event Parse { text: Str }
agent Tags {
  var tag: Str := ""
  on Parse as p {
    let value := p.text ? (tab(match("ID:")) & tab(upto(";")))
    tag := value
  }
}
```

For `Parse{text: "ID:bolt;"}`, the scan matches the prefix, advances past it, then returns the
characters up to the semicolon; `tag` becomes `"bolt"`. `text ? expression` establishes a scanning
subject and position for that expression. `&` continues the scan after the prefix succeeds; it is
not string concatenation. A missing prefix or semicolon fails the expression and this handler,
leaving the previous tag unchanged. This binary `?` differs from the `?value` binding in a belief
term, which names a logic variable. Scanning inside a term argument needs parentheses (§8.9). The
imported scanning functions `tab`, `match` and `upto` are compiler-lowered to `Scan*` opcodes today
(§8.9); the runtime `std:goal` host module still exports only `scan`, `subject` and `pos`, so
host-side scan support beyond those three is deferred (§10.1).

#### A failing handler leaves nothing: `emit`, `fail`

```vagent
event Attempt
event Notice

agent HandlerFailure {
  var count: Int := 0
  on Attempt {
    count := count + 1
    emit Notice{}
    fail
  }
}
```

Delivering `Attempt{}` leaves `count` at 0 and no `Notice` in the committed outbox. The handler's
own choice point encloses all three statements. Its failure undoes its field write and its staged
emission, even though `:=` did not offer an alternative within its individual statement. This is
handler rollback, not a message sent and then recalled (§6.7).

#### Plan failure preserves earlier statements: `perform`, `plan`, `fail`

```vagent
event Start
event Notice
goal Attempt() perform

agent PlanFailure {
  var count: Int := 0
  on Start { adopt Attempt() }
  plan first for Attempt {
    count := count + 1
    emit Notice{}
    fail
  }
  plan fallback for Attempt { count := count + 10 }
}
```

`adopt` returns an intention id immediately; it does not run the plan inside the `Start` handler. On
later wakes the goal selects `first`, whose ordinary failing statement preserves its earlier count
write and staged `Notice`. That plan fails; `fallback` is selected in a later turn and finishes the
`perform` goal, leaving `count` at 11 if nothing else intervenes. Only one `Notice` is staged. A
hard failure of the entire turn, such as fuel exhaustion, would instead undo all that turn's writes
and outbox (§4.2); it is distinct from this ordinary plan failure.

#### Typed beliefs and keys: `predicate`, `revise`, `believes`, `forget`

```vagent
predicate reading(key sensor: Str, value: Int)
event Sample { sensor: Str, value: Int }
event Clear { sensor: Str }

agent Readings {
  var latest: Int := 0
  on Sample as s { revise reading(s.sensor, s.value) }
  // field reads do not marshal — silent stub (§8.6); `on +reading(?…)`
  // belief triggers marshal through the pattern path.
  on +reading(?sensor, ?value) { latest := value }
  // `c.sensor` is a field read AND `?old` a logic variable — forget takes
  // ground terms only, so this is marshal-refused → silent stub (§6.1, B2).
  on Clear as c { forget reading(c.sensor, ?old) }
}
```

Deliver two samples for `"left"` with values 4, then 7: the agent's own fact for that key becomes
`reading("left", 7)`, and `latest` becomes 7 through the belief event processed during settling.
`?value` is a typed query binding; it is not a declaration of a new predicate. A pure query such as
`believes reading("left", ?v)` is checker-admitted but compiler-refused — phantom (§6.1); `believe`
and `revise` are actions and cannot replace `believes` in a condition. `forget` removes only this
agent's source from matching facts, and only for ground terms — the `?old` pattern form above is the
specified semantics, not a lowered one. `latest` is a field, so forgetting a fact does not reset it.
Other senders' assertions require separate source handling (§6.1).

#### Adoption is not subgoal waiting: `adopt`, `achieve`, `perform`

```vagent
event Start
event Phase { number: Int }
goal Outer() perform
goal Inner() perform

agent Sequence {
  on Start { adopt Outer() }
  plan outer for Outer {
    emit Phase{number: 1}
    achieve Inner()
    emit Phase{number: 3}
  }
  plan inner for Inner { emit Phase{number: 2} }
}
```

`adopt Outer()` creates a top-level intention and returns; `achieve Inner()` inside its plan creates
a subgoal and suspends that plan. The parent emits phase 3 only after the child ends successfully.
Thus the staged phases follow 1, 2, 3 across turns, while wire delivery itself remains unordered.
`perform` means success on completing a plan body. The keyword `achieve` at the call site means wait
for a goal; it can wait for this `perform` goal as well as an `achieve` goal. A failed subgoal makes
that statement fail unless its `else` handles the failure (§6.6).

#### An achievement goal tests the world: `achieve`, `succeed when`

```vagent
predicate ready()
event Start
goal BecomeReady() achieve {
  // phantom: `succeed when believes …` is checker-admitted, compiler-refused (§6.1);
  // `believe ready()` in the plan below is a ground term and does lower.
  succeed when believes ready()
}

agent Prepare {
  on Start { adopt BecomeReady() }
  plan prepare for BecomeReady { believe ready() }
}
```

Here `achieve` in the declaration is a goal kind, unlike the waiting call in the previous example.
The plan believes `ready()`, making the declared success condition hold. Merely reaching the end of
an empty plan would not succeed while `ready()` is absent: that would be a failed plan, followed by
reselection or goal failure. If the fact is already present when the intention is considered, the
achievement goal can finish without executing a plan. `succeed when` is pure (§6.2).

#### A maintained condition creates restorers: `maintain`, `holds`, an empty place

```vagent
predicate level(value: Int)
event Level { value: Int }
goal Enough(minimum: Int) maintain {
  holds believes level(?value) from self & value >= minimum
}

agent Maintain {
  var watch: Intention := none
  on Level as l {
    revise level(l.value)   // field read — silent stub (§8.6)
    // `watch` may be empty: `not watch` tests that no intention is saved
    // (§8.2). `minimum` is a variable — the revise operand does not
    // marshal → silent stub.
    if not watch then watch := adopt Enough(3)
  }
  plan restore for Enough { revise level(minimum) }   // var operand — stub (§8.6)
}
```

This is a belief-only simulation, not a device controller. The first sample installs one maintain
intention after a level exists; later samples update its belief without repeatedly adopting it.
`none` is absence; an `Opt` read is total, so absence is tested by `watch == none` (or `!= none` for
presence), never by `not watch`. The `holds believes level(?value) from self` condition is the one
belief-query form that lowers today (§6.2). If the self-sourced level falls below 3, settling adopts
a restorer; its plan revises the level to 3. That satisfies the restorer, while the maintain
intention stays alive to watch again. A failed or dropped restorer sets the maintain back-off rather
than deleting the watcher (§6.3).

#### A belief can already hold; an event must arrive later: `await`, `as`, `within`

```vagent
predicate ready(job_id: Str)
event Ready { job_id: Str }
event Start { job_id: Str }
goal WaitForFact(job_id: Str) perform
goal WaitForEvent(job_id: Str) perform

agent Waits {
  // `r.job_id` is a field read — `believe` takes ground terms only → stub (§8.6)
  on Ready as r { believe ready(r.job_id) }
  on Start as s {
    adopt WaitForFact(s.job_id)   // var args — marshalArg refuses → stub (§8.6)
    adopt WaitForEvent(s.job_id)
  }
  // `job_id` is a variable — the await term marshals ground terms only → stub
  plan fact for WaitForFact { await ready(job_id) within 2s }
  plan wait_event for WaitForEvent {
    // event-await carries no term to marshal; the bracket guard is a
    // scalar comparison (field/var reads are fine there) and `2s` is a
    // literal — this form lowers.
    await Ready as r [r.job_id == job_id] within 2s
  }
}
```

Deliver `Ready{job_id: "a"}` before `Start{job_id: "a"}`. Once the fact plan reaches its wait, it
succeeds from the belief already present. The event plan requires a new matching `Ready` after it
suspends; the earlier event does not satisfy it. The `as r` binding belongs to the awaited event;
its `[…]` guard also checks the intended job. A timeout fails that wait statement. A matching
event/binding is copied into waiting state, so resumption does not depend on the original event cell
still being linked. No ordering between the two intentions is assumed beyond the language's
ready-order and P4 service rules (§6.6).

#### Typed questions and fallback: `question`, `answer`, `ask`, `else`

```vagent
question stock(): Int
event Inspect
goal InspectStock() perform

agent Seller(units: Int) {
  answer stock(): Int { units }
}
agent Buyer {
  var seller: Agent := none
  var available: Int := -1
  // `spawn Seller(7)` drops the argument silently (§8.6) — Seller is
  // spawned with no `units` binding; `in inner` names the space.
  on Initialize { seller := spawn Seller(7) in inner }
  on Inspect { adopt InspectStock() }
  plan inspect for InspectStock {
    // `seller` is an Agent place that may be empty — `seller.stock` is a field
    // callee, not the Identifier `ask` requires → refuses/stub (§8.6).
    available := ask seller.stock() within 1s else 0
  }
}
```

Initialization supplies the peer name before `Inspect` is dispatched. Assuming the spawn and query
succeed, `available` becomes 7. `ask` suspends the plan; `answer` reads state and replies without
changing it. Its return type is checked against `question stock(): Int`. Timeout or another handled
ask failure selects the integer fallback 0; that fallback is a policy choice and is not evidence
that the seller actually has zero stock. `cause` is available inside a more detailed `else`. Answers
and their callees must be read-only. Ordinary `def` calls do not send questions.

#### Names, spaces and addressed emission: `spawn`, `in`, `for`, `parent`

```vagent
event Ping
event Pong

agent Child {
  on Ping { emit Pong{} in outer for parent }
}
agent Parent {
  var child: Agent := none
  var replies: Int := 0
  on Initialize {
    child := spawn Child() in inner
    emit Ping{} in inner for child
  }
  on Pong { replies := replies + 1 }
}
```

The parent knows the child's stable name as soon as the spawn is staged. The local drain creates the
child before sending its staged Ping. The parent's `inner` space is the child's `outer`, so the
reply addresses that space's host through `for parent`. `in` chooses a space; `for` restricts its
recipients to named members or the host. Omitting `for` fans out to the eligible members; omitting
`in` selects `outer`. The emitter does not receive its own emission. Assume the local spawn succeeds
for this trace; refusal raises `SpawnFailed` and fails delivery to the staged name.

#### Belief messages carry sources: `tell`, `untell`, `forget`

```vagent
predicate available(item: Str)
event Report
event Withdraw
event RemoveOwn

agent Reporter {
  on Report { tell parent available("bolt") }
  on Withdraw { untell parent available("bolt") }
}
agent Receiver {
  var reporter: Agent := none
  on Initialize { reporter := spawn Reporter() in inner }
  on RemoveOwn { forget available("bolt") }
}
```

In the harness, deliver `Report{}` to the spawned reporter, then let its `tell` reach the receiver.
The receiver believes the fact with the reporter as its source. Delivering `RemoveOwn{}` to the
receiver does not remove that source: `forget` withdraws only `self`. `Withdraw{}` at the reporter
stages an `untell` that removes the reporter's assertion; the fact disappears if it has no other
sources. A `tell` adds a source and is staged messaging, whereas local `believe` edits the arena
immediately inside the current turn. Neither receipt of a fact nor its source grants write access to
a user's store.

#### Native effects suspend a plan: `capacity`, `effect`, `uses`, `within`

```vagent
event Start
capacity Lamp {
  effect def set_level(value: Int) within 1s
}
native skill HostLamp implements Lamp
goal Light() perform
predicate finished()

agent Lighting {
  uses Lamp
  install HostLamp()
  on Start { adopt Light() }
  plan light for Light {
    set_level(3)
    believe finished()
  }
}
```

The harness must provide the `HostLamp` native binding. The effect call stages work and suspends
`Light`; `finished()` is believed only after the host reports success. On failure or timeout that
statement fails and the following assignment is not reached; timeout stages best-effort cancel.
`uses Lamp` makes its method available for resolution, while `install HostLamp()` supplies the
implementation. The deadline belongs to the capacity method. A method declared without `effect` is
an ordinary call; a native effect is not synchronous even when its host finishes quickly. Putting
`set_level` in a handler stages it without waiting; handlers cannot obtain its eventual result as a
local expression (§5.3, §6.6).

#### Swap an implementation without changing its caller: `skill`, `implements`, `install`

```vagent
event Compare
capacity Scale { def adjust(value: Int): Int }
skill Double implements Scale {
  def adjust(value: Int): Int { value * 2 }
}
skill Triple implements Scale {
  def adjust(value: Int): Int { value * 3 }
}
agent Scaling {
  uses Scale
  install Double()
  var first: Int := 0
  var second: Int := 0
  on Compare {
    first := adjust(2)
    install Triple()
    second := adjust(2)
  }
}
```

After `Compare{}`, the fields are 4 and 6. The capacity is a signature, a skill is its
implementation, and `uses` does not itself install one. Installing `Triple` uninstalls the
conflicting `Double` skill before the second call; this replacement is arena work under the
handler's rollback, not a device effect. Skills may share one field frame across their capacities,
so installation removes a conflicting skill whole (§5.3). `uninstall Triple` would remove the
implementation; it would not provide an automatic fallback to `Double`.

#### Compose handlers without inheritance: `behavior`, `mount`, `unmount`

```vagent
event Tick
event Remove
behavior Counter {
  var ticks: Int := 0
  on Tick { ticks := ticks + 1 }
}
agent Host {
  behavior Counter
  on Remove { unmount Counter }
}
```

The member form `behavior Counter` mounts an instance during creation. Two Tick turns increment that
instance's field to 2; removing it means later ticks no longer run its handler. The field belongs to
the behavior instance, not to an identically named field on its host. `mount Counter` is the action
form for adding the behavior later. The snippet has only one instance, so it needs no rule for
choosing among duplicate mounts. Behaviors contribute handler/plan ranks; they do not create child
actors or a second scheduler (§5.7).

#### Priority orders handlers of one event: guards, `priority`, `consume`

```vagent
event Alarm { severity: Int }
agent Alarms {
  var high: Int := 0
  var low: Int := 0
  on Alarm as a where a.severity > 5 priority 2 {
    high := high + 1
    consume
  }
  on Alarm { low := low + 1 }
}
```

Deliver severity 8: the high-priority handler runs and `consume` suppresses the later handler,
leaving `(high, low)` at `(1, 0)`. With severity 2 the guard fails and the lower handler runs.
Without `consume`, both matching handlers run. This priority does not move an Alarm ahead of queued
messages, interrupt a plan segment, or hide the event from already-matching awaits; await matching
happens before handlers (§6.5).

#### Cooperating versus cancelling: `yield`, `drop`, intention ids

```vagent
event Start
event Cancel
goal Count() perform
agent Pauses {
  var job: Intention := none
  var progress: Int := 0
  on Start { job := adopt Count() }
  on Cancel {
    if job then {
      drop job
      job := none
    }
  }
  plan count for Count {
    progress := 1
    yield
    progress := 2
  }
}
```

For a single Start, the first plan segment writes 1 and yields. `yield` makes the intention ready
for another turn; it does not promise a particular external message will run first. If the harness
delivers Cancel at that suspension before the intention resumes, `drop` ends it and progress stays
at `1`. Without cancellation it eventually resumes and writes 2 under the required service contract.
The `if job` tests whether the place holds a value: the read succeeds with an intention id, or fails
when it is empty. Dropping an already-ended id is a no-op, but leaving an old id in a field does not
make that intention live. Dropping a parent intention also drops its subgoals and stages
cancellation of delegated/in-flight work (§6.4).

#### Stop a child versus terminate self: `stop`, `terminate`, `Destroy`

```vagent
event Shutdown
event Finish
agent Child {
  on Finish { terminate }
  on Destroy { Logging.info("child stopping") }
}
agent Parent {
  var child: Agent := none
  on Initialize { child := spawn Child() in inner }
  on Shutdown { if child then stop child }
}
```

`Shutdown{}` at the parent stages a stop request to its child. The child accepts stop only from its
parent; the request does not synchronously run its cleanup inside the parent's handler.
Alternatively, `Finish{}` at the child requests its own orderly termination after that turn. Both
paths run `on Destroy` and use P7's stop/reaping path. `drop` would end an intention inside an
agent; it does not stop the actor. Host crashes and lease loss are not interchangeable with a
language-level cleanup guarantee (§4.5).

#### Metacircular compiler swarm pipeline (P28, P38)

```vagent
module demo:compiler
import std:agent
import std:io (read_file, print, eprint)
import std:zigzag (promote)
import std:hypertime (lca, latest)

event CompileJob { source_path: Str }
event JobDone { source_path: Str, version: MicroVersion }
goal CompileUnit(source: Str, path: Str) perform

agent Worker {
  plan compile for CompileUnit {
    // Ingestion and AST lowered into arena manifold; image promoted to store
    let image_root := parse_and_emit(source)
    let ver := promote(image_root, none) else {
      eprint("Promotion failed for " ++ path)
      fail
    }
    tell parent JobDone{source_path: path, version: ver}
  }
}

agent CompilerCoordinator {
  var worker: Agent := none
  on Initialize { worker := spawn Worker() in inner }

  on CompileJob as j {
    let Ok(?src) := read_file(j.source_path) else {
      eprint("Failed to read " ++ j.source_path)
      return
    }
    achieve CompileUnit(src, j.source_path) by worker within 30s
  }

  on JobDone as d {
    print("Compiled " ++ d.source_path ++ " to microversion " ++ text(d.version))
  }
}
```

Compilation occurs within isolated actor arenas. The worker compiles the ingested source string into
an AST cell manifold, seals it into an immutable microversion via `promote`, and transmits the
unforgeable `MicroVersion` literal `@<id>` back across the mesh. Zero raw `Cell` pointers cross
actor boundaries, preserving Spool-Mesh share-nothing actor isolation.

#### Multi-arm plan guards and pattern specialization (P36, P30)

```vagent
module demo:evaluator
import std:agent

record Const { val: Int }
record Add { left: Expr, right: Expr }
type Expr := Const | Add

goal Evaluate(e: Expr) perform

agent Evaluator {
  var result: Int := 0

  plan eval for Evaluate {
    where e is Const => {
      let Const{val: ?v} := e
      result := v
    }
    where e is Add => {
      match e with {
        Add{left: ?l, right: ?r} => {
          achieve Evaluate(l)
          let l_res := result
          achieve Evaluate(r)
          result := l_res + result
        }
        _ => fail
      }
    }
    default => {
      fail
    }
  }
}
```

Multi-arm plan declarations eliminate goal signature duplication by consolidating alternative
guarded arms under a single `plan` header. Each arm is isolated during execution by capturing
`m_arm = arena.mark()` and `cp_arm = vm.choiceStack().size()`. If an arm fails, `vm.cut(cp_arm)` and
`arena.release(m_arm)` roll back its uncommitted speculation before trying the next untried arm.

#### First-class tree-backed `Map<K, V>` and symbol table (P37)

```vagent
module demo:symtab
import std:agent
import std:map (has, keys, len)

event Lookup { name: Str }
event Bind { name: Str, val: Int }

agent SymbolTable {
  var table: Map<Str, Int> := Map { "x": 10, "y": 20 }

  on Bind as b {
    table[b.name] := b.val
  }

  on Lookup as l {
    if has(table, l.name) then {
      let val := table[l.name]?
      Logging.info("Found " ++ l.name ++ " = " ++ text(val))
    } else {
      Logging.info("Symbol " ++ l.name ++ " undefined")
    }
  }
}
```

The `Map<K, V>` manifold is organized as a 2-degree binary search tree along orthogonal dimensions
`d.left` and `d.right`, with in-order rank on `+d.step`. Key lookup and mutation operate in
$O(\log N)$ time, deducting cycles via `arena().consumeWork()` per traversal step.

#### Hypertime Lowest Common Ancestor (`lca`) branch reconciliation (P38)

```vagent
module demo:hypertime
import std:agent
import std:hypertime (lca, is_ancestor_of, depth)

event CompareBranches { a: MicroVersion, b: MicroVersion }

agent HistoryAuditor {
  on CompareBranches as c {
    let common := lca(c.a, c.b)
    let da := depth(c.a) - depth(common)
    let db := depth(c.b) - depth(common)
    Logging.info("LCA is @" ++ text(common) ++ "; divergence A=" ++ text(da) ++ " B=" ++ text(db))
  }
}
```

`MicroVersion` literals `@<id>` are first-class, unforgeable types. `lca` hooks directly into the
$O(\log N)$ skip-links of the `Chronofilade`, enabling instant branch divergence analysis without
linear scans over history.

______________________________________________________________________

## 13. Refused alternatives

| Alternative                                                   | Refused because                                                                                                                                                                         |
| ------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Agents as cells in one shared arena                           | breaks share-nothing and the per-actor grant; one agent's fuel exhaustion would undo another's turn                                                                                     |
| Holon children inside the parent's arena                      | children would share the parent's failure domain and fuel, and a holon could not be distributed                                                                                         |
| Speculation across turns (shadow cells, per-intention arenas) | needs a mark live across turns, which `checkpointView` refuses; marks are LIFO truncation                                                                                               |
| Persisting a generator's choice point at a suspension point   | a choice point is a C++ frame and an arena mark; neither is portable                                                                                                                    |
| Continuation-passing so suspension can sit anywhere           | the compiler would reify generator state as cells; possible later (U-A7), not needed by the examples                                                                                    |
| Synchronous effects inside a turn                             | a long device action would block every other message, and a turn that failed after it would roll back the arena while the world kept the change                                         |
| Free-standing `commit` (Prolog cut over side effects)         | it protects nothing when written before the fallible call, which is the order programmers write; staged effects and bounded statements leave only safe orders                           |
| Self-sent messages for wake-ups                               | a self-send's reply collides with the actor's own `remembered` entry and never completes                                                                                                |
| The pid as an agent's identity                                | a pid is unknown until a spawn completes and changes on `resume`; names are known at once and survive migration (V16)                                                                   |
| Request ids unique only per sender                            | the runtime keys deliveries and remembered ids by the id alone, so two agents' ids would collide (§5.5)                                                                                 |
| A per-sender high-water mark for remembered ids               | delivery is unordered, so a late id below the mark would be dropped as a duplicate; a sender-declared floor loses nothing (§7.3)                                                        |
| `Initialize` as a first message, with gating                  | a held `ask` cannot be answered later and held messages are outside the checkpoint; parameters in the capability have no race                                                           |
| Renewal by checkpoint and `resume` on the same node           | refused as `WrongEpoch`; in-place renewal is P6                                                                                                                                         |
| A priority mailbox                                            | needs a change to `enqueue` for an ordering handlers already have within a turn; reaction latency is U-A11                                                                              |
| Capacity or plan identity by `Cell` or ordinal                | refs into the program drag it into checkpoints (V12) and change on `resume`; ordinals shift when behaviors are mounted                                                                  |
| Sharing values by reference                                   | a second binding of a cell evicts the first; identities are names, values are copied (V11)                                                                                              |
| Arbitrary host filesystem writes (`no write_file`) (P26)      | violates Nelsonian persistence invariant (V9); primedia lives on permascroll, structure in Merkle spools, persistence exclusively via `std:zigzag:promote`                              |
| 0-based indexing for VAgent collections (P31)                 | rejected for the surface. VAgent stays uniformly 1-based; the VM's positional ops are 0-based but are not a language surface, and each frontend translates its own base at the boundary |
| Semicolon `;` as logical disjunction (P34)                    | causes catastrophic ambiguity with procedural plan statement termination; `;` is strictly an optional statement separator identical to newline                                          |
| Overloaded square brackets `on Event [guard]` (P35)           | creates syntactic ambiguity with list literals and subscriptions; delimiter orthogonality reserves `[...]` for lists and `where` for declaration guards                                 |
| Stringly-typed microversions (P38)                            | allows unvalidated arbitrary strings to masquerade as version identifiers; first-class `MicroVersion` literals (`@<id>`) provide static validation and typing                           |
| Backtracking `#Choice`/`#Fail` for pattern matching (P30)     | pattern match failure must not corrupt the VM choice stack or undo preceding deterministic computations; lowered to deterministic decision trees                                        |
| Cross-statement backtracking of side effects in plans (P36)   | commits at statement boundaries are final; intra-turn rollback is strictly isolated to the failing arm using `m_arm` and `cp_arm`                                                       |
| Flat C++ `std::unordered_map` side tables for maps (P37)      | violates Nelsonian spatial transparency; maps must be represented as quotable ZigZag cell topologies over orthogonal dimensions `(d.left, d.right)`                                     |
| Cross-arena ephemeral `Cell` transmission (P28)               | breaks Spool-Mesh share-nothing actor isolation; actors exchange sealed `MicroVersion` literals, never raw vector pointers                                                              |
| Sentinel integer or string values in surface APIs (P27, P32)  | sentinels leak invalid data across boundaries; an API with no answer fails, and typed `Result<T, E>` carries errors                                                                     |
| vicon's `Bind` for assignment and calls                       | it prepends to the cursor's scope and is never unbound, so scope grows for the agent's life and nested calls see the wrong continuation                                                 |
| A call convention of `#Jump` beside `#Call`                   | two stack protocols on `+d.stack` would corrupt each other; `#Call`/`#Return` already push and pop frames and unwind on backtrack                                                       |
| Forbidding recursion                                          | spilling live temporaries to activation frames makes recursion safe at the cost of a copy per call                                                                                      |
| Statements without their own choice point                     | a failing statement would backtrack to the turn's base choice point and undo everything since the turn began                                                                            |
| Icon's limitation `e \ n`                                     | its counter must survive backtracking into `e`, which the trail undoes; vicon records the same defect (`vicon/compiler.cpp:12-22`)                                                      |
| One choice point for a whole `while`                          | its release at loop exit would undo every iteration's writes (vicon's `emitWhile`)                                                                                                      |
| Per-event `promote` to a user's store                         | R8: agent working state is not hypertime                                                                                                                                                |
| vagent as a VQL extension (`vql-agent-experiment.md`)         | VQL's deferred evaluation has no intention that outlives a query; agent turns would need a second runtime under the query engine                                                        |
| `every e1 do e2` for loops that act                           | the arena trail undoes the body's writes on every resumption (V7)                                                                                                                       |
| A failing `if` without `else`                                 | in a handler it undoes every write before it, silently                                                                                                                                  |
| Untyped belief terms and untyped `ask`                        | a statically typed language would lose its checks at the most-used data structure and at every question                                                                                 |
| `revise` by predicate only                                    | it would erase every self-sourced fact of a many-valued predicate; keys say which facts a new value replaces                                                                            |
| Actions in conditions                                         | a mistyped `believe` for `believes` would assert a fact and succeed                                                                                                                     |
| Icon's `=`/`==` and `\|\|` spellings                          | vagent is statically typed, so one typed `==` serves; `\|\|` reads as boolean or                                                                                                        |
| `&&` and `\|\|` beside `&` and `\|`                           | two spellings of conjunction that differ in backtracking would be a trap                                                                                                                |
| Positional event patterns                                     | they silently rebind when an event's fields are reordered                                                                                                                               |
| Renaming `in`, `for` and `by` per construct                   | the grammar is unambiguous with them, and each reads as English where it appears; the cost is a dense line such as `for p in ps do emit E{} in s for p`                                 |

______________________________________________________________________

## 14. Properties, with their conditions

- **No data race between agents.** Each agent's arena is touched only by its own turns on the
  runtime's owner thread. Within an agent, turns are sequential.
- **No interleaving inside a plan segment.** Intentions interleave only at suspension points, so
  between two of them a plan sees beliefs and fields change only by its own hand.
- **An agent never blocks,** given host bindings that return at once (§5.3). No construct waits
  inside a turn; effects run outside turns (V6).
- **Every wait on something outside the agent is bounded** by a deadline (§6.6), given the timers of
  §11.1 and their reconstruction from cells after `resume`.
- **A turn is atomic.** Its arena writes stand together or are undone together, and its messages,
  spawns and effects happen only if it succeeds (V5).
- **No condition fault can fail a turn** (§6.4).
- **Single-turn determinism is conditional on the full selected input and fixed semantics.** The
  input identifies the selected message, host delivery/percept/effect result, timer, ready
  intention, initialization or lifecycle/recovery item, and its turn time in `$turn`. Program,
  runtime/scheduler policy, execution grant/limits and settings are fixed. Nothing in the turn
  independently reads a clock or randomness. Ready order and deadlines are cells (§5.6); P4's
  selection among work sources is part of the pinned policy/input contract (§11.1). A message or
  timestamp alone does not identify every wake turn, and this claim is not lifetime replay.
- **Cursor scope is bounded by one turn's activations,** and each turn's string budget is relative
  to where it starts (§4.2).
- **Agents do not leak slots, and the runtime serves agents fairly,** given P7 and P8.
- **Reaction latency is not bounded by the language.** A handler runs when its message reaches the
  head of the mailbox, behind queued messages and up to `vagent.ready_per_message` wake turns
  between each.
- **Not claimed: lifetime replay.** The mesh logs neither inbound messages nor host deliveries, and
  agent state is not in a user's spool (V9). U-A8's optional debug extension needs a complete
  per-agent input/decision trace, pinned semantics and suppressed replay effects. Inbound messages
  alone do not establish lifetime replay, whole-node equivalence or crash-safe device effects.

______________________________________________________________________

## 15. Breakages and costs

- **Two turns per message sent.** Every `ActorSend` produces a reply turn for the sender.
- **Mailbox bound.** 128 messages per agent by default; fan-out must stay below half of it or be
  windowed (§12.1). `MailboxFull` is handled by redelivery (§7.3).
- **Relay doubles hops,** and a space's host is its bottleneck and single point of failure.
- **A choice point and a mark per statement** (V13).
- **Per-turn deliberation.** The settle loop re-tests every live intention's conditions and every
  maintain goal's `holds` each round, and, per event, every waiting `await`, each within its fuel
  slice. The cost is linear in live intentions and their conditions, times the rounds, and walks
  follow subgoal chains.
- **Appends walk ranks.** No rank keeps a tail pointer, so adopting, staging and raising cost
  O(length) each; list indexing is O(n) (§5.9).
- **A turn per effect and per suspension.** A plan of n effects takes at least n + 1 turns.
- **Calls cost a frame** and a spill of live temporaries.
- **Dispatch merges ranks:** O(k) per step for k sources and supertypes.
- **Checkpoint costs** (§4.4): an operation per live cell and link, the 65,536-operation bound until
  P5, and permascroll growth by the live strings at every checkpoint.
- **Garbage between checkpoints:** cells and scratch bytes are reclaimed only by checkpoint and
  resume (§4.4), which needs quiescence. Sustained busy-agent memory remains unresolved in the
  initial implementation; U-A1's same-pid context replacement is a deferred extension.
- **A program copy per agent** (§4.4), until U-A14.
- **Copy on store** (V11): O(size) per stored list or map.
- **Belief queries are linear** until convergence U1. vagent is a fourth consumer of U1, after VPL,
  Vlog and vicon.
- **Restricted suspension** (§6.6): a plan that must wait inside a belief loop splits the work into
  a goal per element.
- **Child loss is slow and remote-only** (§5.4); local children are known only through orderly
  stops.
- **Migration** makes messages to the old pid fail until senders learn the new one (§4.5).
- **A maintain goal retries for ever.** The back-off is a constant, so a restorer that can never
  succeed (a broken dock) runs every `vagent.maintain_backoff`; a program bounds it with `drop when`
  on the goal.
- **Stopped senders** are forgotten by `forgetSender` when the adapter learns of the stop (P14); a
  late duplicate from one is then processed once more.
- **32 KiB of strings per turn.** The scratch budget per turn is the grant's `maxOutputBytes`, at
  most 32 KiB; a turn that builds more is a hard failure with cause `fuel`. The text of the code of
  the modules it imports does not count (`ArenaManifold::exemptScratch`; amended 2026-12-25).
- **Single-owner societies** until U-A2.
- **Fuzzing.** The parser, the program loader, the event decoder, the outbox drain and host
  deliveries are new input surfaces and get `tests/fuzz/` targets.

______________________________________________________________________

## 16. Reconciliation with the convergence

- **R5 (`noCell == 0`).** The C++ adapter and compiler use `std::optional<CellRef>`, as
  `ArenaManifold::link` returns. A vagent failure is the absence of a result, and an empty place is
  one with no value, not a reserved value.
- **R6 (scalars).** Fields, event fields, priorities, ids, readiness stamps and deadlines are scalar
  cells.
- **R7 (a `SetLink`'s subject is its chain).** vagent writes no Structure operations into a user's
  store. A checkpoint writes them into the published value's own transient store, through `promote`,
  which follows R7.
- **R8 (two regimes).** Agent state is arena state (V9). The checkpoint promotion targets a value's
  own store, which no user visits, so R8's "a visited store is not mutated" holds. User-store writes
  are unavailable initially. A future `StoreWriter` needs an explicit authority and commit/retry
  contract, plus a separate decision on whether scoped delegated authorship counts as user-generated
  work under R8 (U-A9). This document does not amend convergence R8.
- **R12 (a dimension is a cell).** The thirteen dimensions are found or minted as data (V10).
- **U1 (rank indexing).** A consumer, not a resolver (§15).

______________________________________________________________________

## 17. Comparison

| Property         | SARL / Janus                | Jason (AgentSpeak)            | GOAL                         | vagent                                                                                             |
| ---------------- | --------------------------- | ----------------------------- | ---------------------------- | -------------------------------------------------------------------------------------------------- |
| beliefs          | none built in               | Prolog-like belief base       | Prolog knowledge and beliefs | typed, optionally keyed predicates; a fact set with sources                                        |
| goals            | none built in               | achievement and test goals    | declarative achieve goals    | achieve, perform, maintain                                                                         |
| plan selection   | n/a                         | first applicable, overridable | rule order                   | first applicable untried; not overridable (U-A12)                                                  |
| commitment       | n/a                         | single-minded                 | blind until achieved         | single-minded, reconsidered every turn within the costs of §15                                     |
| actions          | synchronous method calls    | synchronous, with suspension  | synchronous                  | asynchronous effects that suspend the plan                                                         |
| failure handling | exceptions                  | `-!g` failure plans           | goal remains                 | no failure plans: a `PlanFailed` handler, then reselection in a later turn, and `else` at the call |
| in-plan search   | none                        | none                          | none                         | goal-directed generators, reversible assignment                                                    |
| organisation     | contexts, spaces, holons    | via JaCaMo                    | none                         | contexts, spaces, holons (single owner)                                                            |
| protocols        | by hand                     | by hand                       | by hand                      | by hand, with typed questions; a `protocol` declaration is U-A13                                   |
| distribution     | Janus network               | via JADE or JaCaMo            | none                         | Spool-Mesh actors                                                                                  |
| maturity         | production compiler and IDE | mature interpreter            | mature interpreter           | source frontend and separate actor runtime built; full conformance remains open                    |

Where vagent is weaker: no executable agent runtime yet, two messages per send, single-owner spaces,
a turn per effect, slow and remote-only child-loss detection, checkpoint bounds, a program copy per
agent, and reclamation that depends on quiescence. Where it differs: in-plan search with automatic
undo of reversible writes, turns that happen entirely or not at all, typed beliefs and questions,
and agent state held as quotable cells.

______________________________________________________________________

## 18. Release decisions and deferred work

U-A1–U-A14 retain their identifiers for traceability. The initial boundaries below were incorporated
in v3.8 and remain in force. A deferred direction records constraints for later design; it is
neither implemented nor an additional approved change to the core. Changes to existing code need
separately priced proposals under §11 before the initial implementation depends on them. The
[resolution review](projects/vagent-open-questions-review/README.md) records their convergence;
[incorporation reviews](projects/vagent-incorporation-review/README.md) gate their integration. This
section is authoritative for the current specification; the
[companion recommendation note](vagent-open-question-resolutions.md) is the historical input.

### 18.1. Reclaiming a busy agent's arena (U-A1)

**Deferred direction: same-pid execution-context replacement between turns.** Copy the reachable
state into a fresh context, rebuild its program and derived indexes, then install the replacement
only after validation succeeds. Keep the actor's pid, grant, mailbox, remembered replies,
outstanding deliveries, and adapter ingress queues. A nonempty mailbox must not prevent this
maintenance step. Do not reclaim by checkpoint and `resume`: that requires quiescence and changes
the pid.

This needs a new core proposal. `WorkerContext` owns mutually referencing, nonmovable arena, core,
VM and library members; `MeshActorRuntime` owns the context privately. The adapter cannot simply
assign a new arena. The copy needs a complete ref map, dimension-name registration, clone topology,
scalar bits, content spans and owned scratch strings. Native bindings retain logical agent,
intention and effect ids, never raw arena refs. Completed effects arriving during replacement stay
queued by id. Replacement requires zero outstanding marks/choice points and no running executor. A
written root and dependency inventory is a prerequisite to the new API, covering:

- the actor's separately stored `cursor` and `stateRoot`;
- VM cursors, opcode/return references, core symbol/dimension registries, stdlib host registrations,
  and any program output shadows still needed between turns;
- arena base/attached-space metadata, span readers, stores and source leases;
- adapter caches, continuation data, pending host completions and callback tokens.

Rebuild execution machinery from the exact program and ABI; copy semantic state with a ref map,
remap retained roots, and reconstruct derived indexes. Do not copy stale VM cursor maps or assume
all dependencies are reachable from `stateRoot`. Preserve shared-base identity where applicable. Pin
every borrowed source while either context needs it. Keep monitors and transport accounting outside
the replaced context unchanged. Reject replacement before installation if any dependency cannot be
reconstructed; do not free the old context or publish its replacement prematurely.

Initial boundary: checkpoint/resume remains the available design path; sustained busy-agent memory
is not bounded until this extension exists. Reclamation is distinct from portable checkpointing and
affects §§1, 4.2, 4.4, 11 and 15 if adopted. Price peak old-plus-new memory and the O(live cells +
links + bytes) copy. Bound live state and maintenance work through settings and grants; a single
synchronous copy must not be described as a bounded-latency solution. A staged copy requires keeping
that agent paused while other actors run, plus an explicit source-lifetime contract.

**Gate:** drive two runs with identical scripted turn inputs, manual-clock values and mock effect
results using U-A10's harness, reclaiming only one. Compare semantic state and staged output after
every turn, including pending asks, timers and effects; do not compare allocation-dependent refs.
Separately flood runtime ingress during maintenance and test queue/accounting preservation. Inject
failure after copying each root/dependency class: the old context and queues remain usable. Measure
pause time and memory before choosing triggers or claiming any latency bound.

### 18.2. Cross-owner spaces (U-A2)

**Initial boundary: single-owner admission. Cross-owner authority is deferred.** A future capability
should bind issuer, authenticated sender identity, recipient or space, permitted operations and
event schemas, expiry, resource limits, and delegation limits. The receiving owner (or an explicitly
delegated authority) issues admission. A relay preserves the original sender's identity and
evidence; membership alone grants no spawning or StoreWriter authority.

§4.1 and §11 already explain that `receive` admits sends only from the owner. An adapter filter
cannot relax this runtime check. Add a separately priced authorization proposal before changing that
rule, and define revocation/expiry behavior for queued messages and delegated goals.

**Gate:** wrong-owner, forged-sender, expired, replayed and over-budget admissions are refused; a
valid member cannot impersonate the host or acquire unrelated rights.

### 18.3. Large payloads (U-A3)

**Deferred direction: a typed immutable value handle in the ordinary small envelope.** Include a
sealed content reference, schema/version, declared size, and provenance or authorization evidence
appropriate to the value. Resolving it is an asynchronous native effect with a deadline,
cancellation and byte, operation and memory budgets. Receipt of a handle does not mean its content
is available. Initial boundary: existing inline size limits remain; the handle type and resolver are
an extension. Its encoding, verification rules and lifecycle below must be specified before it is
adopted.

The durable value is the verified content reference and schema, never a reader pointer or arena ref.
Keep that reference in agent state whenever fetched content remains needed. A successful fetch
acquires readers/source leases before exposing a view; the adapter pins them while any live view
uses their spans. A failed/cancelled fetch exposes no partial view and releases its temporary pins.
Checkpoint metadata must retain enough stable publication/source identity to reacquire readers;
process-local lease tokens are not serialized. Resume resolves and validates dependencies
asynchronously before a dependent view becomes usable, within a deadline and budget. An unavailable
source produces an explicit unavailable result, never an empty payload. Existing wait deadlines
continue to apply; dependency acquisition does not suspend the node.

For local context replacement, acquire/retain replacement pins before the atomic swap and release
old pins only when old users are gone. Trace shared ownership so dropping one view does not unpin
another. Drop the final pin only after no view, old context, checkpoint construction or asynchronous
consumer uses it. A restored handle may remain unresolved; it is not a successfully restored
readable view until validation and pinning complete. Detailed adapter ownership and checkpoint
encoding remain extension prerequisites. Preserve primedia source identities, not ephemeral refs.

The existing `ActorDeliverWriteSet` receive path is a reply to a tracked delivery, not unsolicited
bulk-event ingress. Keep that path correlated and validated. Fetching a graph must not silently
apply its operations to the receiver's working state or a user's store. Reuse existing published
value validation where its contract fits; describe any new handle encoding and resolver explicitly.

The future type/failure and checkpoint encoding affect §§4.3–4.4, 5.5, 5.9, 7, 8.7 and 11.1.
Preserve original source spans when accessible; equal decoded text is not shared content identity.

**Gate:** missing seeders, corrupt content, schema mismatch, oversized values and cancellation
produce bounded failures without blocking a turn or writing a visited store. Checkpoint/resume with
sources available and absent, reclaim with active views, and drop overlapping views in different
orders; no live span loses its source and no dead view keeps a lease indefinitely.

### 18.4. Hostless swarm spaces (U-A4)

**Retain the host relay for the first implementation.** BEP 46 topic discovery does not by itself
define membership, authenticated emission, fan-out, replay protection or delivery completion. A
hostless space needs a separate transport and membership design, preferably after U-A2 establishes
cross-owner authority. Do not treat discovery as permission or consensus.

The relay bottleneck and host failure remain costs (§§5.4, 15). A later proposal must define what
happens under partitions, concurrent membership changes and rejoining, including whether membership
is authoritative or eventually convergent and what an emitter's completion means.

**Gate:** partition/rejoin and duplicate dissemination tests preserve declared sender identity,
bound retries and memory, and never claim exactly-once broadcast.

### 18.5. Commitment strategies (U-A5)

**Keep single-minded commitment as the language default and first implementation.** It already has
explicit success, drop, plan-exhaustion and maintain-backoff rules. Document blind and open-minded
commitment as deferred extensions, rather than leaving their absence ambiguous.

Before adding modifiers, define which reconsideration tests each changes. Blind commitment must
still permit explicit cancellation, deadlines, actor termination and effect failure. Open-minded
commitment needs a declared pure desire-retention condition, evaluated under §6.4 isolation, with an
explicit outcome when it stops holding. Existing `continue(i)` checks `drop when` before
`succeed when`: dropping wins at that boundary, and tests must preserve that order. A future
modifier must state its interaction with this precedence and maintain restorers. Do not infer a loss
of desire from plan failure.

The initial §6.4/§17 behavior stays fixed. **Gate for any new modifier:** table-driven cases for
success, drop, cancellation, condition faults and restorer back-off before any new modifier ships.

### 18.6. Module paths across the language family (U-A6)

**Use colon-separated logical names as the target convention**, for example `std:agent` and
`mars:exploration`, retaining `/Agent` as the vagent CLI's declaration separator. vagent already
specifies this grammar. Do not extend this decision to persistent store identities or content URIs.

Treat family-wide syntax convergence as a separate migration: inventory the parsers, standard
library exports, artifact symbol names and docs first. Define a canonical internal module id and
convert frontend spelling at that boundary. Do not silently reinterpret existing VQL `::` syntax or
string imports in other languages. Loader paths must remain distinct from logical module names.

The target is scoped by §8.11. **Gate for family migration:** a shared module resolves to the same
canonical identity through each supported frontend; ambiguous or duplicate imports fail explicitly.

### 18.7. Suspension anywhere (U-A7)

**Initial boundary: §6.6's restricted suspension positions.** The permitted diagnostic rewrite is:
extract an effect or ask into its own plan statement, then use the resulting local. For
`for believes`, collect a snapshot into a list or adopt one goal per item before waiting.

A later extension should reify explicit continuation data, not persist VM choice points or marks. It
must define saved generator alternatives, bindings, logical-update snapshots, cancellation and
re-entry effects. Splitting a statement across turns changes its undo semantics: the extension must
state what commits before suspension rather than imply speculative writes remain reversible across
turns. That is a language change to V2/V4/V13, not just compiler convenience.

**Gate:** the initial checker rejects nested suspension with a useful rewrite. A future prototype
must survive checkpoint/reclamation at every suspension without repeating an external action.

### 18.8. Recorded inbound streams (U-A8)

**Propose optional per-agent deterministic recording as a test/debug extension.** The initial
implementation promises single-turn determinism only, not captured lifetime replay. Record all
selected turn inputs, not just messages: host results and percepts, timer/wake selection, turn time,
initialization parameters, and external lifecycle decisions. Pin the initial state, program
artifact, runtime/library semantics and relevant settings. Record resulting state/output digests so
replay can detect divergence. The replay unit is one agent's actual ordered turn stream, including
recovery turns and adapter decisions that affect it. Compare semantic state and staged outputs using
stable names/content references and deterministic graph traversal, excluding allocation refs, reader
pointers, and resource-cache representation; the canonical encoding is a harness prerequisite.

Per-agent replay treats peer behavior as recorded input; it does not reproduce whole-node timing. A
later whole-node mode must record/reproduce global actor execution order and relevant host and
transport decisions, including decisions between turns. Neither mode follows from inbound messages
alone. Initial debug mode requires a complete captured trace and refuses gaps or incompatible
artifacts; durable partial traces and recovery remain separate work.

Replay supplies the recorded inputs and suppresses real sends, spawns and native effects, comparing
staged outputs instead. It is deterministic replay of captured execution, not an explanation of
unobserved device behavior. Persisting a durable trace belongs to a separate explicitly requested
artifact, never implicitly to a visited document's hypertime (U-A9).

§14 claims single-turn determinism, distinct from captured replay and crash recovery. A durable mode
needs a defined append/commit order around the arena commit and outbox drain, retention and
missing-record behavior. Logging alone cannot make a device action exactly once after a crash.

**Gate:** replay a run containing deadlines, failures, effects and reclamation with all external
bindings disabled; outputs and state digests agree at every turn.

### 18.9. Agents and R8 (U-A9)

**Keep persistent user-store writes out of the first implementation until StoreWriter is
specified.** V9 and §16 name this capacity but define neither its API nor a complete authority
contract. They are references to an unimplemented extension. The deferred direction is selected
result publication under explicit scoped owner delegation, not automatic promotion of working state.
Recognizing that delegation as user-generated work under R8 remains a proposed interpretation. This
keeps convergence R8 unchanged; the existing P1–P14 approvals do not approve that interpretation or
a StoreWriter implementation.

A standalone StoreWriter contract is a prerequisite, covering:

- the capacity method signatures and results; stable target identity and exact permitted operation
  classes; byte/operation budgets and grant lifetime;
- the owner-authorized issuer/signing identity and how the host verifies scope, provenance and
  target version before committing, including who may revoke the grant;
- the atomic commit boundary, conflict/refusal outcomes and behavior of already-staged/in-flight
  operations on expiry or revocation;
- a stable operation id scoped to the delegation and request, with retry/recovery reconciliation. If
  claiming duplicate prevention across crashes, deduplication and the write must commit atomically
  or use an equivalent recoverable protocol. Specify the real guarantee otherwise.

Message deduplication does not establish crash-safe StoreWriter effects. A lost effect completion
must not cause an unqualified retry that silently appends a second result. The contract must say how
the agent learns whether the first attempt committed and how that answer survives restoration. A
target-version precondition alone is not a substitute for identifying an earlier committed write.

If adopted later, persist selected results/evidence, preserving source spans by transclusion and
recording agent name, exact program reference, delegation and inputs as result provenance. Reading,
perceiving, reconsidering and navigating alone grant no write authority. Standing delegation can
authorize repeated writes; per-turn prompting is not a language requirement. Checkpoint stores,
traces, reader activity and result documents retain separate purposes.

**Gate:** initially, no StoreWriter operation is available and visited stores stay unchanged by
working-state updates. Before the extension ships, use concrete target identities, operation classes
and version preconditions to test authorized success, stale versions, out-of-scope access,
revocation before/after the commit boundary, lost completion, crash/retry and recovery from an older
checkpoint. Verify no partial edits or duplicate committed result under the declared guarantee.

### 18.10. Tests (U-A10)

**Initial contract: the host-side deterministic harness of §11.3.** Its implementation is owed, not
built. Unit tests inspect one committed turn and staged outbox; integration tests cover mesh queues,
retries, leases and scheduling. A separate test syntax is deferred and must lower to the same driver
if introduced. Canonical semantic assertions and scripted input traces are required; durable replay
is not a prerequisite for this harness.

### 18.11. A fast lane (U-A11)

**Correct the adapter-only premise; keep FIFO wire delivery for the first implementation.**
`MeshActorRuntime::pumpOne` removes `mailbox.front()` before invoking the executor. The adapter
cannot move a queued urgent wire event ahead of that entry. Handler priority orders handlers of an
already selected event; it does not shorten its wait in the mailbox.

Initial boundary: introduce no fast-lane modifier or changed host-delivery priority. Preserve §6.5's
ordering and §11.1's bounded wake budget (`ready_per_message`); no new priority rule is added. P4
still needs a complete contract for how message work and local wakes share a pump. The initial
adapter must document host-delivery versus ready-intention order, count all such turns against the
wake budget, and serve due deadlines under that policy. The deterministic/versioned policy must
specify the finite service guarantee of §11.1 even under sustained mailbox load; a maximum wake
quota by itself is not a progress guarantee. This is required scheduler detail under the already
proposed adapter/P4 work, not an optional urgency feature that can be postponed without defining
ordinary progress.

Before a fast lane is adopted, specify host ingress capacity and overload behavior, class order,
FIFO within classes, bounded urgent bursts and ordinary-service fairness. Any priority for queued
wire events needs a separately priced runtime proposal. Neither handler priority nor host priority
interrupts a running turn or establishes a hard real-time bound.

FIFO in §6.5 and the priority-mailbox refusal in §13 remain. **Gate:** test the baseline arbitration
and wake quota with message, host, ready and timer work simultaneously pending. A future urgency
extension must demonstrate exactly what overtakes what and prove ordinary inputs and deadlines still
progress under continuous urgent ingress.

### 18.12. Overridable selection functions (U-A12)

**Keep all three fixed selection policies initially; consider plan ordering as a later extension.**
A future pure, fuel-bounded selector can rank applicable untried plan names. Evaluate applicability
normally and retain its captured bindings; accept only a permutation of that eligible set. The
selector cannot make a tried or inapplicable plan eligible, modify state, or start effects.

On fault or invalid output, use declaration order and report a bounded condition fault. Stable names
and deterministic tie handling preserve checkpoint behavior. Event or intention scheduling hooks
would additionally have to prove fairness; defer them.

Adopting this extension would change §§6.3, 6.5 and 17. **Gate:** faulty or adversarial selectors
fall back deterministically, cannot repeat tried plans, and preserve §6.4 isolation.

### 18.13. Protocol declarations (U-A13)

**Start with typed library protocols, then add syntax only for demonstrated repetition.** Express
Contract-Net with declared request/proposal/accept/reject/result events, conversation ids,
participant roles, deadlines, and explicit cancellation and late-message rules. Use existing
intentions, goals and handlers to store protocol state as cells.

A future `protocol` declaration should desugar to those same mechanisms, adding static checks for
roles and message types. It must not add a second scheduler or silently strengthen unordered
transport into ordered or exactly-once delivery. Same-owner conversations work within the existing
society; cross-owner conversations depend on U-A2. Protocol roles do not grant new authority.

**Gate:** demonstrate successful, refused, timed-out, duplicated, reordered and participant-lost
conversations in §11.3's harness before choosing new grammar. The bounded transition example in
§12.5 does not supply complete source or the Correlation binding. Its clock/no-migration scope and
observable-loss limits apply; unreported local crashes resolve by deadline. §17 retains its
specification-only maturity claim.

### 18.14. A shared program (U-A14)

**Treat an immutable shared program base as a measured optimization after the private baseline.**
`ArenaManifold` and `WorkerContext` already support an immutable base manifold and private shadows,
but the actor runtime must gain a separately proposed way to install and retain that shared base. Do
not claim this eliminates all bootstrap cost: standard-library registration and C++ indexes need
inspection and reconstruction even if their graph cells can be shared.

Cache by exact program reference and a runtime/stdlib ABI manifest. Pin the base and its content
readers for every dependent actor. Keep mutable opcode outputs, cursor state, frames, skill fields
and host bindings private; two agents sharing a base never share a writable output cell. V12's ban
on state-to-program links remains. Checkpoints still contain state only and reload the pinned
program on resume. A new immutable base costs no agent-state operations; no new on-disk node layout
is required by this recommendation.

A later spike must price any changes to §§4.4, 11 and 15. **Gate:** compare many-agent memory and
load time, verify base immutability under interleaved turns/backtracking, reclaim one actor while
others continue, and checkpoint/resume across cache eviction without changing program identity.

______________________________________________________________________

## Appendix: Versioning and Change History

**4.1 — Conditions without Booleans; places that may be empty, not an optional type.** `Bool`,
`true` and `false` are gone, and with them the syntactic `Bool` rule: a condition tests only whether
an expression succeeds. A yes-or-no fact is a nullary predicate, and a `def` used as a test succeeds
or fails. A `def` in an agent or behavior may leave out its result type and take it from its body
(§8.5). `Opt<T>`, `Some(v)`, `opt?`, `opt!`, `?.` and `??` are gone too: a `var` or an annotated
plan `let` initialised to `none` is a place that may be empty, and reading it fails while it is
empty, so `|` supplies a fallback. Record and event fields are always present. The `std:meta`
lookups fail when there is no answer, and the implicit `source`, `space` and `parent` are places
that may be empty (§§5.5, 8.2, 8.3). See
[the goal-directed truth plan](vagent-goal-directed-truth.md).

**4.0 — Harmonized and metacircular.** Fully integrated approved proposals P26–P38. Harmonized
1-based VAgent indexing for strings, lists and tuples ($[1, N]$, $N + 1 + k$ negative indexing,
static `E101` on 0, P31), lowered to the VM's 0-based positional ops; each frontend owns its own
surface base. Banished Prolog `;` as disjunction; `;` is strictly an optional statement separator
identical to newline, cutting statement choice points at boundaries (P34). Established delimiter
orthogonality: `(...)` tuples, `[...]` lists with `...` spread, `{...}` records and maps, and
`where` declaration guards replacing legacy `[guard]` (P35). Enforced Nelsonian persistence
invariant: zero arbitrary host filesystem write primitives (`no write_file`), with permanent
persistence achieved exclusively via arena promotion `std:zigzag:promote` (P26). Added epistemic
ingestion and environment modules `std:io` (64 MiB cap, `consumeWork()` fuel) and `std:env` (P26).
Exposed sovereign ZigZag and manifold primitives in `std:zigzag` (`make_cell`, `text_of`,
`set_text`, `set_value`, `resolve_dim`, `promote`) without sentinels (P27). Established self-hosted
metacircular compiler pipeline (`behavior StagedCompiler` and `agent CompilerCoordinator`) over
`MeshActorRuntime` exchanging immutable microversions (P28). Added dynamic image spawning
`spawn image` with runtime `ImageCache` anchor and cooperative P4 wake (P29). Introduced algebraic
pattern matching `match ... with` and refutable `let ... else` compiling to deterministic decision
trees (`#Equal`, `#Branch`) without choice stack or trail destruction (P30). Standardized canonical
nominal `Opt<T>` (`Some(v)`, `none`), goal-directed unwrap `opt?` emitting `#Fail`, hard unwrap
`opt!`, safe navigation `?.`, and null coalescing `??` (P32). Lexically disambiguated `?` into
`TokenKind::LogicVariable` (`?ident`), `QuestionDot`, `DoubleQuestion`, scanner `?`, and
`scan subject with { ... }` dual-form scanning without parser modal state (P33). Added multi-arm
plan declarations (`where =>`, `case =>`, `default =>`) with intra-turn speculation isolation
(`m_arm`, `cp_arm`, `vm.cut` before `arena.release`) and BDI untried-arm reconsideration (P36).
Introduced first-class tree-backed `Map<K, V>` on orthogonal dimensions `d.left` and `d.right` with
rotation-invariant in-order traversal along `+d.step`, $O(\log N)$ operations, and fuel accounting
(P37). Added first-class `MicroVersion` literals (`@<id>`) and sovereign `std:hypertime` module
hooking into `Chronofilade` for $O(\log N)$ Lowest Common Ancestor, depth, and jump queries (P38).

**3.9 — Effect recovery grammar clarified during implementation.** The wait contract's effect
failure/deadline recovery now has an explicit statement-level grammar. Bare calls and direct
`:=`/`let` wrappers may recover only a plan effect; an unbraced conditional retains its own `else`.
Braced branches make effect recovery explicit. Reversible wrappers and nested expression waits
remain refused. Result typing, `cause`, and the limits of external-effect rollback are stated.

**3.12 — P16 approved.** The owner approved handle operands.

**3.11 — Time units.** `Time` and `Duration` are both milliseconds (§8.7); the implementation had
literals in nanoseconds and times in milliseconds.

**3.10 — P16 proposed.** Building the compiler showed that running code cannot use a ref to a cell
minted at run time without editing the program graph; P16 (handle operands) is proposed, pending
approval, with the analysis in `design/projects/vagent-review/impl-frames-analysis.md`.

**3.9 — Children of a stopping agent.** The owner ruled that whether children outlive their parent
is chosen case by case: `stop a` and `terminate` reap by default, and `keeping children` re-parents
the children to the launcher through a new `Orphaned` event; lease end and fatal initialisation
reap.

**3.8 — Implementation findings.** P15 (the executor sees the spawn request) is added and approved;
a request id is 36 characters, its last field counting the turn's sends rather than outbox entries,
because one emission into a space fans out to several messages.

**Parallel frontend 3.9 — Effect recovery grammar clarified during implementation.** The wait
contract's effect failure/deadline recovery now has an explicit statement-level grammar. Bare calls
and direct `:=`/`let` wrappers may recover only a plan effect; an unbraced conditional retains its
own `else`. Braced branches make effect recovery explicit. Reversible wrappers and nested expression
waits remain refused. Result typing, `cause`, and the limits of external-effect rollback are stated.

**Parallel frontend 3.8 — Incorporated open-question resolutions.** U-A1–U-A14 now have explicit
initial boundaries and deferred design prerequisites. StoreWriter is unavailable initially;
delegated authorship under R8 remains a separate decision. Added deterministic host-side
test-harness requirements, a bounded same-node Contract-Net library contract, reclamation
root/lifetime and content-lease requirements, per-agent replay scope, and the correction that an
adapter cannot prioritize queued wire messages. Preserved drop-first commitment, inline limits,
fixed selection, restricted suspension, hosted single-owner spaces and private programs. Ordinary P4
arbitration remains required baseline design work. Added isolated keyword examples (§12.6),
progressing to their interactions and failure/turn boundaries. No deferred core proposal inherits
P1–P14 approval; none is claimed built.

**3.7 — Round-9 minors.** Change-history pointers to the 3.6 approval; the P12–P14 "Without it"
cells say what each change buys; `ChildStopping` causes form a closed set; newlines outside blocks
are stated; the rover gains a periodic timer.

**3.6 — P12–P14 approved.** The owner approved the three proposals added in round 6; the register,
the header and §1 now record all fourteen changes as approved.

**3.5 — Focused round 7.** A hard failure during initialisation is fatal, so an agent cannot retry a
failing `Initialize` for ever; the register says plainly that the design depends on P1–P11 and not
on P12–P14, then pending (approved in 3.6); `else` and `for` binding are stated.

**3.4 — Focused round 6.** After the owner approved P1–P11: dimensions are registered through
`ensureDimension`; effects may be declared `preempts`, and the drain sends cancels and preempting
effects first; `Initialize` runs before the first dispatch of any kind and never again after
`resume`; the turn resets the Dewey path and compacts periodically; the costs of the trail, the
Dewey path, the per-arena library and stopped senders are stated, with P12–P14 proposed to remove
them (approved in 3.6); P3's hook has a signature; assignments and loops have type `()`;
`vagent run` separates module and agent with `/`, and §12.4's dispatcher spawns its warehouse.

**3.3 — Final review round; the proposal register made honest.** This revision addresses every
blocking and major finding of the fifth and last review round, and most minor ones; it was not
itself re-reviewed. The register (§11.2) now marks P1 as load-bearing, gives P4 its real fallback
(wakes as host-pid messages), replaces the old registration proposal with a `std:agent` prelude
linked into each artifact, adds settings, logging and build entries (P9–P11), and turns P3 into a
floor hook so the wire is unchanged. A second artifact format is justified against
`sealVortexProgram`. `d.extends` became a flattened rank; lists and maps adopt `std:collections`'
layouts; skills may `uses`; implicit event fields are typed; maintain back-off is cleared only by
time; the rover's emergency stop preempts the drive and drops a docking restorer; §12.4 keys
deliveries by order.

**3.2 — Correct ids, statement choice points, captured awaits.** Request ids gained a sender hash,
because the runtime keys deliveries by id alone; remembered ids are forgotten below a floor the
sender declares, not a high-water mark, so unordered delivery loses nothing; acknowledged messages
are redelivered by a new `redeliver`. Each statement got its own choice point (V13), so a failing
statement undoes only itself. Parameters moved into the capability, removing `Initialize` gating.
Per-turn string budgets are relative to the turn's mark. Calls use `#Call`/`#Return`. The end of a
turn became a settle loop of pending events and reconsideration; awaits capture what they matched,
with isolated guards; `drop` of a dead id is a no-op and `intentions()` is top-level only;
`ConditionFault` is raised once. Added: keyed predicates and keyed `revise`, typed `question`s,
`await` guards on terms, a values layout (§5.9), the `ready` stamp, `d.source` and `d.extends` as
minted dimensions (thirteen), restorer success and back-off rules, transitive purity, `return` and
`fail` as expressions, case convention, reaping of `spawns_` and `monitors_`, and a `Point` record
in place of a nonexistent `std:math` type. vicon §6's scanning functions are listed as a
prerequisite.

**3.1 — Names, activations and isolated reconsideration.** Agents identified by stable names, with
pids as addresses. Renewal, stopping and fair pumping added to the owed runtime changes. Locals and
calls moved to activation frames with spilled temporaries; `while` given a choice point per
iteration; Icon's `\` dropped; plans recorded by name; handlers merged by priority. Reconsideration
isolated; effects in flight cancelled on drop; maintain goals given goal intentions. Added typed
predicates, `revise`, `Opt<T>`, pure conditions, a syntactic `Bool` rule, `await … as`,
`stop`/`terminate`, a program artifact, and a delegation example.

**3.0 — Staged effects, local wakes, data-only identity.** Effects became asynchronous suspension
points run by native skills outside the turn. Wake-ups moved from self-sent messages to a local
wake. Bounded statements cut to a depth read by one owed opcode. Capacities matched by name; values
copied; skills given frames; the checkpoint admitted to be a promotion with stated bounds. Beliefs
became a set with sources.

**2.0 — Turn-bounded speculation, one actor per agent, BDI made explicit.** Rewritten after a review
from five perspectives. Withdrew `ArenaSlice`, the `#Abort` and `#Trap` opcodes, the Ingestion Gate
and Grant Renewal protocols, shadow cells and their dimensions, topological GC, per-event `promote`,
lifetime replay, and free-standing `commit`.

**1.0 — The SARL metamodel on Vortex.** Initial draft.
