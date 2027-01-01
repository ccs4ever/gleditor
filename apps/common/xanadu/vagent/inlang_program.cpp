#include "common/xanadu/vagent/inlang_program.hpp"

#include <algorithm>
#include <cctype>
#include <format>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <utility>

#include "common/xanadu/vagent/body_graph.hpp"
#include "common/xanadu/vagent/inlang_checker.hpp"
#include "common/xanadu/vagent/inlang_imports.hpp"
#include "common/xanadu/vagent/inlang_stage.hpp"
#include "common/xanadu/vagent/interface.hpp"
#include "common/xanadu/vagent/late_code.hpp"
#include "common/xanadu/vagent/r1_ast.hpp"
#include "common/xanadu/vagent/records.hpp"
#include "common/xanadu/vagent/step_marks.hpp"
#include "common/xanadu/vortex/view_cells.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/dim_vector.hpp"

namespace xanadu::vagent {

namespace {

using zigzag::ArenaManifold;
using zigzag::CellRef;
using zigzag::DimRef;
using zigzag::Posward;
using zigzag::vortex::CellReference;
using zigzag::vortex::VortexCore;

constexpr InlangStage kDeclare{.module    = "std:compiler:program",
                               .file      = "program",
                               .entry     = "declare_program",
                               .kept      = {},
                               .maxCycles = 200'000'000};
constexpr InlangStage kProgram{.module    = "std:compiler:program",
                               .file      = "program",
                               .entry     = "lower_program",
                               .kept      = {},
                               .maxCycles = 200'000'000};

constexpr InlangStage kActing{.module    = "std:compiler:steps",
                              .file      = "steps",
                              .entry     = "find_acting",
                              .kept      = {},
                              .maxCycles = 200'000'000};
constexpr InlangStage kSteps{.module    = "std:compiler:steps",
                             .file      = "steps",
                             .entry     = "split_body",
                             .kept      = {},
                             .maxCycles = 200'000'000};
constexpr InlangStage kTerm{.module    = "std:compiler:steps",
                            .file      = "steps",
                            .entry     = "make_term",
                            .kept      = {},
                            .maxCycles = 1'000'000};

constexpr InlangStage kExpander{.module    = "std:compiler:expand",
                                .file      = "expand",
                                .entry     = "expand_program",
                                .kept      = {},
                                .maxCycles = 200'000'000};

/// The statements that are steps of a body (stdlib/steps.vagent), and what may
/// hold one of them.
constexpr std::initializer_list<std::string_view> kActions{
    "emit",   "spawn",   "stop",   "consume", "adopt",
    "drop",   "achieve", "ask",    "tell",    "untell",
    "forget", "believe", "revise", "await.event", "await.term"};

/// What only stdlib/program.vagent makes cells of.
constexpr std::initializer_list<std::string_view> kDeclared{
    "decl.event", "decl.field",     "decl.handler",  "decl.goal",  "decl.plan",
    "decl.belief", "decl.predicate", "decl.question", "decl.answer"};

/// The declarations outside an agent that other programs may import.
constexpr std::initializer_list<std::string_view> kSharedDeclarations{
    "decl.record", "decl.event", "decl.goal", "decl.predicate",
    "decl.question"};

/// A body to compile: a def's, or one of those stdlib/program.vagent lists.
struct Body {
  std::string kind{"def"}; ///< or what the list calls its "place"
  std::string name;        ///< the def's, or the other declaration's
  std::string label;       ///< of its head, after the module's
  std::string place;       ///< where the declaration is
  std::optional<CellRef> tree;
  std::optional<CellRef> params; ///< the parameter rank the stages read
  std::string gives;             ///< what an answer's must give
  CellRef head{};
  std::optional<CellRef> root{}; ///< of its steps, if it acts
  std::size_t def{0};            ///< which of the defs
  std::size_t agent{0};          ///< whose it is
  bool declared{true};           ///< the def names its result type
  bool apart{false};             ///< it is outside of any agent
  bool outside{false};           ///< it is a def outside of any agent
  bool refused{false};

  [[nodiscard]] bool isDef() const { return kind == "def"; }
  /// A belief that is written out, and becomes a term and not code.
  [[nodiscard]] bool isTerm() const {
    return kind == "fact" || kind == "pattern";
  }
  /// Whether its statements may be steps.
  [[nodiscard]] bool mayAct() const {
    return isDef() || kind == "handler" || kind == "plan";
  }
};

/// The type that @p text names, a Cell where that is none.
Type typeOf(const std::string_view text) {
  return parseTypeString(text).value_or(Type{"Cell", {}});
}

std::string textAlong(const ArenaManifold &arena, const CellRef cell,
                      const DimRef dim) {
  const auto held = arena.linked(cell, dim, Posward);
  return held ? std::string{arena.textOf(*held)} : std::string{};
}

std::vector<CellRef> childrenOf(const ArenaManifold &arena,
                                const VortexCore &core, const CellRef node) {
  const auto &dims = core.dims();
  std::vector<CellRef> cells;
  if (const auto first = arena.linked(node, dims.grab, Posward))
    for (const auto cell : zigzag::rank(arena, *first, dims.step))
      cells.push_back(cell);
  return cells;
}

/// The first name under @p node that the checker marked as taken from outside.
std::optional<CellRef> outsideName(ArenaManifold &arena, VortexCore &core,
                                   const CellRef node) {
  if (varsRecord(arena, core, node, "capture", false)) return node;
  for (const auto child : childrenOf(arena, core, node))
    if (const auto name = outsideName(arena, core, child)) return name;
  return std::nullopt;
}

/// Whether a node under @p root is of one of @p kinds.
bool holdsAny(ArenaManifold &arena, VortexCore &core, const CellRef root,
              const std::initializer_list<std::string_view> &kinds) {
  const auto keys = recordKeyDim(core);
  std::vector<CellRef> pending{root};
  while (!pending.empty()) {
    const auto node = pending.back();
    pending.pop_back();
    if (std::ranges::contains(kinds, arena.textOf(node))) return true;
    for (const auto record : zigzag::rankAfter(arena, node, keys))
      if (holdsTree(arena.textOf(record)))
        if (const auto sub =
                arena.linked(record, core.dims().values, Posward))
          pending.push_back(*sub);
    std::ranges::copy(childrenOf(arena, core, node),
                      std::back_inserter(pending));
  }
  return false;
}

/// Expands the code literals, splices and templates of @p program, once. An
/// error is why it was refused.
std::expected<void, std::string>
expandProgram(ArenaManifold &arena, VortexCore &core,
              zigzag::vortex::VortexVM &vm, MetaRuntime &meta,
              const CellRef program) {
  if (varsRecord(arena, core, program, "expanded", false) ||
      !holdsAny(arena, core, program, {"code", "splice"}))
    return {};
  const auto said = runInlangStage(arena, core, vm, meta, kExpander,
                                   {CellReference{program}});
  if (!said) return std::unexpected(said.error());
  if (const auto why = arena.textOf(*said); !why.empty())
    return std::unexpected(
        std::format("{}: {}", placeOf(arena, core, *said), why));
  std::ignore = varsRecord(arena, core, program, "expanded", true);
  return {};
}

/// @p text with each name that the expansion made as the program has it: a `$`
/// and a number after a name are the expansion's.
std::string asWritten(const std::string_view text) {
  const auto isDigit = [](const char c) { return c >= '0' && c <= '9'; };
  std::string out;
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '$' && i > 0 && i + 1 < text.size() &&
        isDigit(text[i + 1]) &&
        (std::isalnum(static_cast<unsigned char>(text[i - 1])) != 0 ||
         text[i - 1] == '_')) {
      while (i + 1 < text.size() && isDigit(text[i + 1])) ++i;
      continue;
    }
    out += text[i];
  }
  return out;
}

/// The value of the record @p key of @p node.
std::optional<CellRef> recordValue(ArenaManifold &arena, VortexCore &core,
                                   const CellRef node,
                                   const std::string_view key) {
  const auto record = varsRecord(arena, core, node, key, false);
  return record ? arena.linked(*record, core.dims().values, Posward)
                : std::nullopt;
}

void setRecord(ArenaManifold &arena, VortexCore &core, const CellRef node,
               const std::string_view key, const CellRef value) {
  if (const auto record = varsRecord(arena, core, node, key, true))
    zigzag::expectWritten(
        arena.link(*record, core.dims().values, Posward, value));
}

/// What the record @p key of @p node refers to.
std::optional<CellRef> recordTarget(ArenaManifold &arena, VortexCore &core,
                                    const CellRef node,
                                    const std::string_view key) {
  const auto value = recordValue(arena, core, node, key);
  return value ? arena.handleTarget(*value) : std::nullopt;
}

/// What stdlib/program.vagent makes of a program before its code.
struct Declared {
  CellRef table{};           ///< the declaration table
  std::vector<CellRef> code; ///< the bodies of what is no def
};

std::expected<Declared, std::string>
declareProgram(ArenaManifold &arena, VortexCore &core,
               zigzag::vortex::VortexVM &vm, MetaRuntime &meta,
               const CellRef program) {
  // What the stage links along must be there before it runs: it finds a
  // dimension by name and makes none.
  std::ignore = declarationDim(core);
  std::ignore = recordKeyDim(core);
  std::ignore = StepMarks::resolve(core);
  std::ignore = core.vlog();
  for (const auto *const name :
       {"d.holder", "d.owner", "d.clause", "d.extends", "d.agents", "d.dirs",
        "d.predicate-symbol"})
    std::ignore = core.findOrMintDimension(name);
  const auto said = runInlangStage(arena, core, vm, meta, kDeclare,
                                   {CellReference{program}});
  if (!said) return std::unexpected(said.error());
  if (const auto why = arena.textOf(*said); !why.empty())
    return std::unexpected(
        std::format("{}: {}", placeOf(arena, core, *said), why));
  const auto named = arena.linked(*said, core.dims().grab, Posward);
  const auto table = named ? arena.handleTarget(*named) : std::nullopt;
  if (!table) return std::unexpected("program.vagent made no table");
  Declared out{.table = *table, .code = {}};
  for (const auto cell : zigzag::rankAfter(arena, *said, core.dims().step))
    out.code.push_back(cell);
  return out;
}

/// The tree of `()`.
CellRef unitTree(ArenaManifold &arena, const VortexCore &core) {
  const auto unit = arena.makeCell("lit.unit");
  zigzag::expectWritten(
      arena.link(unit, core.dims().values, Posward, arena.makeCell("()")));
  zigzag::expectWritten(
      arena.link(unit, core.dims().name, Posward, arena.makeCell()));
  return unit;
}

/// The bodies to compile.
struct Gathered {
  std::vector<CellRef> agents; ///< what declares each
  std::vector<std::size_t> agentOf; ///< for each def
  std::vector<Body> bodies;
  bool importsMeta{false};
};

/// Takes the declarations of @p program apart into its bodies: those of its
/// defs, and those that @p code lists.
Gathered gatherBodies(ArenaManifold &arena, VortexCore &core,
                      const CellRef program, const std::vector<CellRef> &code,
                      InlangProgram &made) {
  const auto &dims = core.dims();
  Gathered out;
  const auto addDef = [&](const CellRef member) {
    Body body{.name   = textAlong(arena, member, dims.name),
              .label  = textAlong(arena, member, dims.name),
              .place  = placeOf(arena, core, member),
              .tree   = std::nullopt,
              .params = std::nullopt,
              .head   = arena.makeCell(),
              .def    = made.defs.size(),
              .agent  = out.agents.size() - 1,
              .outside =
                  recordValue(arena, core, member, "outside").has_value()};
    InlangDef def{.name       = body.name,
                  .parameters = {},
                  .result     = textAlong(arena, member, dims.values),
                  .head       = body.head};
    body.declared = !def.result.empty();
    // What an undeclared result is comes from its body, later.
    if (!body.declared) def.result = "Cell";
    std::optional<CellRef> last;
    for (const auto child : childrenOf(arena, core, member)) {
      const auto childKind = arena.textOf(child);
      if (childKind == "contract") continue;
      if (childKind != "param") {
        body.tree = child;
        continue;
      }
      const auto type = textAlong(arena, child, dims.values);
      const auto cell = arena.makeCell(textAlong(arena, child, dims.name));
      zigzag::expectWritten(
          arena.link(cell, dims.values, Posward, arena.makeCell(type)));
      if (last)
        zigzag::expectWritten(arena.link(*last, dims.step, Posward, cell));
      else
        body.params = cell;
      last = cell;
      def.parameters.push_back(type);
    }
    if (!body.tree) return; // a native signature
    if (std::ranges::contains(made.defs, def.name, &InlangDef::name)) {
      made.errors.push_back(
          std::format("{}: {}: defined twice", body.place, def.name));
      return;
    }
    made.defs.push_back(std::move(def));
    out.agentOf.push_back(body.agent);
    out.bodies.push_back(std::move(body));
  };
  for (const auto top : childrenOf(arena, core, program)) {
    const auto kind = arena.textOf(top);
    if (kind == "import")
      out.importsMeta |= textAlong(arena, top, dims.name) == "std:meta";
    if (kind != "decl.agent") continue;
    out.agents.push_back(top);
    for (const auto member : childrenOf(arena, core, top))
      if (arena.textOf(member) == "decl.fn") addDef(member);
  }
  for (const auto cell : code) {
    const auto text = [&](const std::string_view key) {
      const auto value = recordValue(arena, core, cell, key);
      return value ? std::string{arena.textOf(*value)} : std::string{};
    };
    const auto head  = recordTarget(arena, core, cell, "head");
    const auto owner = recordTarget(arena, core, cell, "agent");
    const auto at    = std::ranges::find(out.agents, owner.value_or(program));
    if (!head || at == out.agents.end()) continue;
    Body body{.kind  = text("place"),
              .name  = std::string{arena.textOf(cell)},
              .label = textAlong(arena, cell, dims.name),
              .place = placeOf(arena, core, cell),
              .tree  = recordTarget(arena, core, cell, "tree"),
              .params = recordTarget(arena, core, cell, "params"),
              .gives  = text("gives"),
              .head   = *head,
              .root   = recordTarget(arena, core, cell, "root"),
              .agent  = static_cast<std::size_t>(at - out.agents.begin()),
              .apart  = !text("apart").empty()};
    if (body.root) made.clauses.push_back(*body.root);
    if (body.tree) out.bodies.push_back(std::move(body));
  }
  return out;
}

/// The code between two actions of a body, which the emitter has yet to make a
/// head of.
struct Piece {
  std::string name;
  CellRef tree;
  CellRef head;
  std::optional<CellRef> params; ///< its own, where not the body's
};

/// Takes @p body, which acts, apart with stdlib/steps.vagent. An error is why
/// it was refused.
std::expected<std::vector<Piece>, std::pair<std::string, std::string>>
splitBody(ArenaManifold &arena, VortexCore &core, zigzag::vortex::VortexVM &vm,
          MetaRuntime &meta, const Body &body, const CellRef table,
          const std::string_view gives) {
  std::vector<CellValue> args;
  args.reserve(6);
  args.emplace_back(CellReference{*body.tree});
  args.emplace_back(CellReference{body.root.value_or(body.head)});
  args.emplace_back(CellReference{table});
  args.emplace_back(CellReference{body.params.value_or(*body.tree)});
  args.emplace_back(std::int64_t{body.params ? 1 : 0});
  args.emplace_back(std::string{gives});
  const auto said = runInlangStage(arena, core, vm, meta, kSteps, args);
  if (!said) return std::unexpected(std::pair{std::string{}, said.error()});
  if (const auto why = arena.textOf(*said); !why.empty())
    return std::unexpected(
        std::pair{placeOf(arena, core, *said), std::string{why}});
  const auto &dims = core.dims();
  std::vector<Piece> pieces;
  for (const auto cell : zigzag::rankAfter(arena, *said, dims.step)) {
    const auto tree = arena.linked(cell, dims.grab, Posward);
    const auto head = arena.linked(cell, dims.values, Posward);
    const auto root = tree ? arena.handleTarget(*tree) : std::nullopt;
    const auto made = head ? arena.handleTarget(*head) : std::nullopt;
    const auto own  = arena.linked(cell, dims.name, Posward);
    const auto params = own ? arena.handleTarget(*own) : std::nullopt;
    if (!root || !made)
      return std::unexpected(
          std::pair{std::string{}, std::string{"steps.vagent made no piece"}});
    pieces.push_back({.name = std::format("{}{}", arena.textOf(cell),
                                          pieces.size()),
                      .tree   = *root,
                      .head   = *made,
                      .params = params});
  }
  return pieces;
}

/// Has stdlib/steps.vagent make the cells of the belief that is the tree of
/// @p body. An error is why it was refused.
std::expected<void, std::pair<std::string, std::string>>
makeTerm(ArenaManifold &arena, VortexCore &core, zigzag::vortex::VortexVM &vm,
         MetaRuntime &meta, const Body &body) {
  const auto said = runInlangStage(
      arena, core, vm, meta, kTerm,
      {CellReference{*body.tree}, CellReference{body.head},
       std::int64_t{body.kind == "pattern" ? 1 : 0}});
  if (!said) return std::unexpected(std::pair{std::string{}, said.error()});
  if (const auto why = arena.textOf(*said); !why.empty())
    return std::unexpected(
        std::pair{placeOf(arena, core, *said), std::string{why}});
  return {};
}

/// Has @p agent believe what its declaration @p top says from the start. Such a
/// belief is news to the handlers written before it, and to no others, so each
/// clause goes back on its rank when the walk over the members comes to it.
std::expected<void, std::string>
assertFacts(ArenaManifold &arena, VortexCore &core,
            zigzag::vortex::VortexVM &vm, const CellRef top,
            const CellRef agent) {
  const auto &dims   = core.dims();
  const auto members = childrenOf(arena, core, top);
  if (!std::ranges::contains(members, "decl.belief", [&](const CellRef cell) {
        return arena.textOf(cell);
      }))
    return {};
  std::vector<std::pair<CellRef, CellRef>> waiting; ///< clause, its host
  if (const auto table = recordValue(arena, core, agent, "beliefHandlers"))
    for (const auto host : zigzag::rankAfter(arena, *table, dims.step)) {
      CellRef before = host;
      for (const auto clause : std::ranges::to<std::vector>(
               zigzag::rankAfter(arena, host, dims.clause))) {
        zigzag::expectWritten(arena.unlink(before, dims.clause, Posward));
        waiting.emplace_back(clause, host);
        before = clause;
      }
    }
  MetaRuntime meta(core, vm, MetaBindSet{.agentCell = agent});
  for (const auto member : members) {
    if (const auto clause = recordTarget(arena, core, member, "clause"))
      for (const auto &[waits, host] : waiting)
        if (waits == *clause)
          zigzag::expectWritten(
              arena.link(zigzag::rankTail(arena, host, dims.clause),
                         dims.clause, Posward, waits));
    const auto fact = recordTarget(arena, core, member, "fact");
    const auto term =
        fact ? arena.linked(*fact, dims.values, Posward) : std::nullopt;
    if (!term) continue;
    const auto keys = recordValue(arena, core, member, "keys");
    if (const auto held = meta.assertFact(
            textAlong(arena, member, dims.name), *term, agent, 0,
            static_cast<std::size_t>(
                keys ? arena.asInt64(*keys).value_or(0) : 0),
            false);
        !held)
      return std::unexpected(held.error());
  }
  return {};
}

} // namespace

InlangProgram compileInlangProgram(ArenaManifold &arena, VortexCore &core,
                                   zigzag::vortex::VortexVM &vm,
                                   MetaRuntime &meta,
                                   const std::string_view label,
                                   const CellRef program,
                                   const ImportResolver *const imports) {
  const auto &dims = core.dims();
  InlangProgram made;
  const auto stop = [&](const std::string &why) {
    made.errors.push_back(asWritten(why));
    return made;
  };
  InlangImports modules{core, vm};
  if (const auto taken = modules.take(program, imports); !taken)
    return stop(taken.error());
  if (const auto expanded = expandProgram(arena, core, vm, meta, program);
      !expanded)
    return stop(expanded.error());
  // Code may name the agent's variables and the events it hears, and act.
  const bool anyActs = holdsAny(arena, core, program, kActions);
  std::vector<CellRef> code;
  const bool outside = std::ranges::contains(
      childrenOf(arena, core, program), "decl.fn",
      [&](const CellRef top) { return arena.textOf(top); });
  if (anyActs || outside || holdsAny(arena, core, program, kDeclared)) {
    auto declared = declareProgram(arena, core, vm, meta, program);
    if (!declared) return stop(declared.error());
    made.declarations = declared->table;
    code              = std::move(declared->code);
  }
  auto [agents, agentOf, bodies, importsMeta] =
      gatherBodies(arena, core, program, code, made);

  // Each agent's bodies see its own defs and variables. The bodies are checked
  // against the records and imports around them too.
  std::vector<CellRef> entries;
  // Whether a path may start at a view of a shape: one was made in this core,
  // or other code gives or takes cells here.
  const bool views =
      holdsAny(arena, core, program, {"cells"}) &&
      (modules.any() || zigzag::vortex::findViewDimensions(core) ||
       std::ranges::any_of(made.defs, [](const InlangDef &def) {
         return std::ranges::contains(def.parameters, "Cell");
       }));
  for (std::size_t i = 0; i < agents.size(); ++i) {
    std::vector<InlangDef> own;
    for (std::size_t d = 0; d < made.defs.size(); ++d)
      if (agentOf[d] == i) own.push_back(made.defs[d]);
    const auto table = inlangDefTable(arena, core, own);
    made.tables.push_back(table);
    modules.nameIn(table, views);
    zigzag::expectWritten(arena.link(table, dims.grab, Posward,
                                     refCell(arena, core, program)));
    if (const auto around = recordValue(arena, core, agents[i], "around"))
      zigzag::expectWritten(arena.link(table, dims.spin, Posward, *around));
    setRecord(arena, core, agents[i], "defs", refCell(arena, core, table));
    setRecord(arena, core, table, "agent", refCell(arena, core, agents[i]));
    for (const auto entry : zigzag::rankAfter(arena, table, dims.step))
      entries.push_back(entry);
  }
  // The defs outside of any agent see only each other, and come last.
  for (const auto &body : bodies)
    if (body.outside &&
        !recordValue(arena, core, made.tables[body.agent], "outside"))
      setRecord(arena, core, made.tables[body.agent], "outside",
                refCell(arena, core, entries[body.def]));
  // What a def may change is found in its body, and in those it calls.
  for (const auto &body : bodies)
    if (body.isDef())
      setRecord(arena, core, entries[body.def], "body",
                refCell(arena, core, *body.tree));
  const auto refuse = [&](Body &body, const std::string &place,
                          const std::string &why) {
    body.refused = true;
    made.errors.push_back(std::format("{}: {}: {}",
                                      place.empty() ? body.place : place,
                                      body.name, asWritten(why)));
  };
  const auto check = [&](Body &body) {
    const auto tree = *body.tree;
    const bool def  = body.isDef();
    // The checker writes what it finds on the tree, so a tree it has been
    // through needs it no more.
    if (!varsRecord(arena, core, tree, "result_type", false)) {
      nameInlangDefs(arena, core, tree, made.tables[body.agent]);
      if (!def)
        setRecord(arena, core, tree, "place", arena.makeCell(body.kind));
      if (body.apart)
        setRecord(arena, core, tree, "apart", arena.makeCell("1"));
      if (body.outside)
        setRecord(arena, core, tree, "outside", arena.makeCell("1"));
      if (!body.gives.empty())
        setRecord(arena, core, tree, "declared", arena.makeCell(body.gives));
      else if (def && body.declared)
        setRecord(arena, core, tree, "declared",
                  arena.makeCell(made.defs[body.def].result));
      const auto checked = runInlangChecker(arena, core, vm, meta, tree,
                                            body.params, importsMeta);
      if (!checked.ok) return refuse(body, checked.place, checked.error);
    }
    if (const auto name = outsideName(arena, core, tree))
      return refuse(body, placeOf(arena, core, *name),
                    std::format("'{}' is neither its own nor a def",
                                textAlong(arena, *name, dims.name)));
    if (!def || body.declared) return;
    const auto found = varsRecord(arena, core, tree, "result_type", false);
    const auto gives = found ? textAlong(arena, *found, dims.values) : "";
    // A body that never gives a value keeps the type any place accepts.
    if (gives.empty() || gives == "<bottom>") return;
    made.defs[body.def].result = gives;
    if (const auto type =
            arena.linked(entries[body.def], dims.values, Posward))
      zigzag::expectWritten(arena.setText(*type, gives));
  };
  // A call needs its callee's result type, so bodies that must be read for one
  // come first.
  for (auto &body : bodies)
    if (!body.declared) check(body);
  for (auto &body : bodies)
    if (body.declared) check(body);

  // Which defs act, and so which bodies are taken apart.
  if (anyActs) {
    for (const auto table : made.tables)
      if (const auto marked = runInlangStage(arena, core, vm, meta, kActing,
                                             {CellReference{table}});
          !marked)
        return stop(marked.error());
    for (std::size_t i = 0; i < entries.size(); ++i)
      if (varsRecord(arena, core, entries[i], "steps", false))
        made.acting.push_back(made.defs[i].name);
  }
  // The frames of lazy values and of functions have the cells of every def they
  // call, so these wait until all have their code.
  struct Waiting {
    Body *body;
    std::vector<PendingDelay> delays{};
    std::vector<PendingFunction> functions{};
  };
  std::vector<Waiting> waiting;
  const auto asPending = [&](const InlangDef &def, const InlangFunction &named,
                             const std::size_t agent) {
    PendingFunction function{.name       = def.name,
                             .head       = def.head,
                             .parameters = {},
                             .result     = typeOf(def.result),
                             .create     = named.create,
                             .kept       = {},
                             .loc        = named.loc};
    for (const auto &type : def.parameters)
      function.parameters.push_back({.name = {}, .type = typeOf(type)});
    if (const auto kept = recordValue(arena, core, made.tables[agent], "kept"))
      for (const auto field : zigzag::rankAfter(arena, *kept, dims.step))
        if (const auto ref = arena.linked(field, dims.grab, Posward))
          if (const auto cell = arena.handleTarget(*ref))
            function.kept.push_back({std::string{arena.textOf(field)}, *cell});
    return function;
  };
  const auto emit = [&](Body &body, const std::string_view part,
                        const CellRef tree, const CellRef head,
                        const std::optional<CellRef> params) {
    nameInlangDefs(arena, core, tree, made.tables[body.agent]);
    const auto emitted =
        runInlangEmitter(arena, core, vm, meta,
                         std::format("{}:{}", label, part), tree, params,
                         head);
    if (!emitted.ok) refuse(body, emitted.place, emitted.error);
    std::ranges::copy(emitted.nested, std::back_inserter(made.nested));
    for (const auto &delay : emitted.delays) made.late.push_back(delay.entry);
    for (const auto &link : emitted.links)
      if (const auto done = modules.link(link); !done)
        refuse(body, std::format("{}:{}", link.loc.line, link.loc.column),
               done.error());
    if (emitted.delays.empty() && emitted.functions.empty()) return;
    auto &waits  = waiting.emplace_back(&body);
    waits.delays = emitted.delays;
    for (const auto &each : emitted.functions)
      for (std::size_t d = 0; d < made.defs.size(); ++d)
        if (agentOf[d] == body.agent && made.defs[d].name == each.name)
          waits.functions.push_back(asPending(made.defs[d], each, body.agent));
  };
  for (auto &body : bodies) {
    if (body.refused) continue;
    const bool def = body.isDef();
    if (body.isTerm()) {
      if (const auto term = makeTerm(arena, core, vm, meta, body); !term)
        refuse(body, term.error().first, term.error().second);
      continue;
    }
    if (!def) made.nested.push_back(body.head);
    if (anyActs && body.mayAct() &&
        (!def || std::ranges::contains(made.acting, body.name))) {
      const auto pieces =
          splitBody(arena, core, vm, meta, body, made.tables[body.agent],
                    def ? std::string_view{made.defs[body.def].result} : "()");
      if (!pieces) {
        refuse(body, pieces.error().first,
               std::format("steps.vagent has no steps for {}",
                           pieces.error().second));
        continue;
      }
      for (const auto &piece : *pieces) {
        made.nested.push_back(piece.head);
        emit(body, std::format("{}:{}", body.name, piece.name), piece.tree,
             piece.head, piece.params ? piece.params : body.params);
      }
      // What a def that acts has is steps, and a handler's own head does
      // nothing beside them.
      if (arena.linked(body.root.value_or(body.head), dims.step, Posward)) {
        if (def) continue;
        body.tree = unitTree(arena, core);
      }
    }
    emit(body, body.label, *body.tree, body.head, body.params);
  }
  if (made.errors.empty())
    for (auto &[body, delays, functions] : waiting) {
      auto done = finishFunctions(core, vm, functions, made.late);
      if (done) done = finishDelays(core, vm, delays, made.late);
      if (done) continue;
      const auto &loc = done.error().loc;
      refuse(*body, std::format("{}:{}", loc.line, loc.column),
             done.error().detail);
    }
  std::ranges::copy(modules.ops, std::back_inserter(made.late));
  made.linkSites = std::move(modules.linkSites);
  return made;
}

std::expected<LoweredImage, std::vector<std::string>>
compileInlangModule(ArenaManifold &arena, VortexCore &core,
                    zigzag::vortex::VortexVM &vm, MetaRuntime &meta,
                    const CellRef program,
                    const ImportResolver *const imports) {
  const auto &dims = core.dims();
  LoweredImage image;
  image.programRoot = core.home();
  image.path        = textAlong(arena, program, dims.name);
  auto compiled     = compileInlangProgram(arena, core, vm, meta,
                                           std::format("decl:{}", image.path),
                                           program, imports);
  if (image.path.empty()) image.path = kUnnamedModulePath;
  if (!compiled.errors.empty())
    return std::unexpected(std::move(compiled.errors));

  if (!compiled.declarations) {
    const auto declared = declareProgram(arena, core, vm, meta, program);
    if (!declared) return std::unexpected(std::vector{declared.error()});
    compiled.declarations = declared->table;
  }
  const auto table = *compiled.declarations;
  const auto said =
      runInlangStage(arena, core, vm, meta, kProgram,
                     {CellReference{program}, CellReference{table}});
  if (!said) return std::unexpected(std::vector{said.error()});
  for (const auto top : childrenOf(arena, core, program))
    if (arena.textOf(top) == "decl.agent")
      if (const auto agent = recordTarget(arena, core, top, "cell"))
        image.agents.push_back(*agent);
  if (image.agents.empty())
    return std::unexpected(
        std::vector<std::string>{"program.vagent made no agent"});
  for (const auto top : childrenOf(arena, core, program))
    if (arena.textOf(top) == "decl.agent")
      if (const auto agent = recordTarget(arena, core, top, "cell"))
        if (const auto held = assertFacts(arena, core, vm, top, *agent); !held)
          return std::unexpected(std::vector{held.error()});
  // The heads belong to the module now, not to the tables they were compiled
  // with or to the agent that compiled them.
  for (const auto defs : compiled.tables)
    for (const auto entry : zigzag::rankAfter(arena, defs, dims.step))
      if (arena.linked(entry, dims.vars, Posward))
        zigzag::expectWritten(arena.unlink(entry, dims.vars, Posward));
  const auto isActing = [&](const InlangDef &def) {
    return std::ranges::contains(compiled.acting, def.name);
  };
  for (const auto &def : compiled.defs)
    if (!isActing(def)) meta.giveToModule(def.head);
  for (const auto head : compiled.nested) meta.giveToModule(head);

  image.declarations = image.ownModule = table;
  image.agentCell                      = image.agents.front();
  for (const auto top : childrenOf(arena, core, program))
    if (arena.textOf(top) == "import") {
      image.imports.push_back(textAlong(arena, top, dims.name));
    } else if (std::ranges::contains(kSharedDeclarations, arena.textOf(top))) {
      // What a program that imports one declares it by.
      const auto record = unmarshalR1ToDecl(arena, core, top);
      if (!record) return std::unexpected(std::vector{record.error()});
      if (const auto shared = declarationCells(core, *record))
        image.shared.emplace(record->name, *shared);
    }
  for (const auto symbol :
       zigzag::rankAfter(arena, table, declarationDim(core)))
    image.symbols.push_back(symbol);
  std::vector<CellRef> entries;
  const auto entryDim = core.findOrMintDimension("d.entry");
  for (const auto &def : compiled.defs) {
    // A body that is a rank of steps has no head to call.
    if (!isActing(def)) {
      if (!def.name.starts_with('$'))
        image.methods.emplace_back(def.name, def.head);
      if (const auto entry = arena.linked(def.head, entryDim, Posward))
        entries.push_back(*entry);
    } else if (!def.name.starts_with('$')) {
      image.needAgent.push_back(
          {.name = def.name,
           .why  = "it takes steps that only a turn of its agent can take"});
    }
    std::vector<Type> parameters;
    for (const auto &type : def.parameters) parameters.push_back(typeOf(type));
    image.signatures.emplace(
        def.name, publishedSignature(parameters, parseTypeString(def.result)));
  }
  image.linkSites = std::move(compiled.linkSites);
  image.clauses   = compiled.clauses;
  for (const auto head : compiled.nested)
    if (const auto entry = arena.linked(head, entryDim, Posward))
      entries.push_back(*entry);
  std::ranges::copy(compiled.late, std::back_inserter(entries));
  image.ops = reachableOps(core, vm, entries);
  finishImage(core, vm, image);
  return image;
}

} // namespace xanadu::vagent
