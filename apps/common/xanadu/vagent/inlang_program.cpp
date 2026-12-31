#include "common/xanadu/vagent/inlang_program.hpp"

#include <algorithm>
#include <cctype>
#include <format>
#include <iterator>
#include <optional>

#include "common/xanadu/vagent/body_graph.hpp"
#include "common/xanadu/vagent/inlang_checker.hpp"
#include "common/xanadu/vagent/inlang_stage.hpp"
#include "common/xanadu/vagent/interface.hpp"
#include "common/xanadu/vagent/r1_ast.hpp"
#include "common/xanadu/vagent/records.hpp"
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

constexpr InlangStage kProgram{.module    = "std:compiler:program",
                               .file      = "program",
                               .entry     = "lower_program",
                               .kept      = {},
                               .maxCycles = 10'000'000};

constexpr InlangStage kExpander{.module    = "std:compiler:expand",
                                .file      = "expand",
                                .entry     = "expand_program",
                                .kept      = {},
                                .maxCycles = 100'000'000};

struct DefTree {
  std::string place; ///< where the def is
  std::optional<CellRef> body;
  std::optional<CellRef> params; ///< the parameter rank the stages read
  bool declared{false};          ///< the def names its result type
  bool refused{false};
};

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

/// Whether there is a code literal or a splice under @p root.
bool hasCode(ArenaManifold &arena, VortexCore &core, const CellRef root) {
  const auto keys = recordKeyDim(core);
  std::vector<CellRef> pending{root};
  while (!pending.empty()) {
    const auto node = pending.back();
    pending.pop_back();
    if (const auto kind = arena.textOf(node); kind == "code" || kind == "splice")
      return true;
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
      !hasCode(arena, core, program))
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

} // namespace

InlangProgram compileInlangProgram(ArenaManifold &arena, VortexCore &core,
                                   zigzag::vortex::VortexVM &vm,
                                   MetaRuntime &meta,
                                   const std::string_view label,
                                   const CellRef program) {
  const auto &dims = core.dims();
  InlangProgram made;
  if (const auto expanded = expandProgram(arena, core, vm, meta, program);
      !expanded) {
    made.errors.push_back(asWritten(expanded.error()));
    made.table = arena.makeCell();
    return made;
  }
  std::vector<DefTree> trees;
  bool importsMeta = false;
  for (const auto top : childrenOf(arena, core, program)) {
    const auto kind = arena.textOf(top);
    if (kind == "import")
      importsMeta |= textAlong(arena, top, dims.name) == "std:meta";
    if (kind != "decl.agent") continue;
    for (const auto member : childrenOf(arena, core, top)) {
      if (arena.textOf(member) != "decl.fn") continue;
      DefTree tree{.place  = placeOf(arena, core, member),
                   .body   = std::nullopt,
                   .params = std::nullopt};
      InlangDef def{.name       = textAlong(arena, member, dims.name),
                    .parameters = {},
                    .result     = textAlong(arena, member, dims.values),
                    .head       = arena.makeCell()};
      tree.declared = !def.result.empty();
      // What an undeclared result is comes from its body, below.
      if (!tree.declared) def.result = "Cell";
      std::optional<CellRef> last;
      for (const auto child : childrenOf(arena, core, member)) {
        const auto childKind = arena.textOf(child);
        if (childKind == "contract") continue;
        if (childKind != "param") {
          tree.body = child;
          continue;
        }
        const auto type = textAlong(arena, child, dims.values);
        const auto cell = arena.makeCell(textAlong(arena, child, dims.name));
        zigzag::expectWritten(
            arena.link(cell, dims.values, Posward, arena.makeCell(type)));
        if (last)
          zigzag::expectWritten(arena.link(*last, dims.step, Posward, cell));
        else
          tree.params = cell;
        last = cell;
        def.parameters.push_back(type);
      }
      if (!tree.body) continue; // a native signature
      if (std::ranges::contains(made.defs, def.name, &InlangDef::name)) {
        made.errors.push_back(
            std::format("{}: {}: defined twice", tree.place, def.name));
        continue;
      }
      made.defs.push_back(std::move(def));
      trees.push_back(tree);
    }
  }

  const auto table = inlangDefTable(arena, core, made.defs);
  made.table       = table;
  // The bodies are checked against the records and imports around them.
  zigzag::expectWritten(arena.link(table, dims.grab, Posward, program));
  std::vector<CellRef> entries;
  for (const auto entry : zigzag::rankAfter(arena, table, dims.step))
    entries.push_back(entry);
  const auto refuse = [&](const std::size_t i, const std::string &place,
                          const std::string &why) {
    trees[i].refused = true;
    made.errors.push_back(std::format("{}: {}: {}",
                                      place.empty() ? trees[i].place : place,
                                      made.defs[i].name, asWritten(why)));
  };
  const auto check = [&](const std::size_t i) {
    auto &def       = made.defs[i];
    const auto body = *trees[i].body;
    // The checker writes what it finds on the tree, so a tree it has been
    // through needs it no more.
    if (!varsRecord(arena, core, body, "result_type", false)) {
      nameInlangDefs(arena, core, body, table);
      if (trees[i].declared)
        if (const auto record = varsRecord(arena, core, body, "declared", true))
          zigzag::expectWritten(arena.link(*record, dims.values, Posward,
                                           arena.makeCell(def.result)));
      const auto checked = runInlangChecker(arena, core, vm, meta, body,
                                            trees[i].params, importsMeta);
      if (!checked.ok) return refuse(i, checked.place, checked.error);
    }
    if (const auto name = outsideName(arena, core, body))
      return refuse(i, placeOf(arena, core, *name),
                    std::format("'{}' is neither its own nor a def",
                                textAlong(arena, *name, dims.name)));
    if (trees[i].declared) return;
    const auto found = varsRecord(arena, core, body, "result_type", false);
    const auto gives = found ? textAlong(arena, *found, dims.values) : "";
    // A body that never gives a value keeps the type any place accepts.
    if (gives.empty() || gives == "<bottom>") return;
    def.result = gives;
    if (const auto type = arena.linked(entries[i], dims.values, Posward))
      zigzag::expectWritten(arena.setText(*type, def.result));
  };
  // A call needs its callee's result type, so bodies that must be read for one
  // come first.
  for (std::size_t i = 0; i < trees.size(); ++i)
    if (!trees[i].declared) check(i);
  for (std::size_t i = 0; i < trees.size(); ++i)
    if (trees[i].declared) check(i);

  for (std::size_t i = 0; i < trees.size(); ++i) {
    if (trees[i].refused) continue;
    const auto &def = made.defs[i];
    nameInlangDefs(arena, core, *trees[i].body, table);
    const auto emitted = runInlangEmitter(
        arena, core, vm, meta, std::format("{}:{}", label, def.name),
        *trees[i].body, trees[i].params, def.head);
    if (!emitted.ok) refuse(i, emitted.place, emitted.error);
    std::ranges::copy(emitted.nested, std::back_inserter(made.nested));
  }
  return made;
}

std::expected<LoweredImage, std::vector<std::string>>
compileInlangModule(ArenaManifold &arena, VortexCore &core,
                    zigzag::vortex::VortexVM &vm, MetaRuntime &meta,
                    const CellRef program) {
  const auto &dims = core.dims();
  LoweredImage image;
  image.programRoot = core.home();
  image.path        = textAlong(arena, program, dims.name);
  auto compiled     = compileInlangProgram(
      arena, core, vm, meta, std::format("decl:{}", image.path), program);
  if (image.path.empty()) image.path = kUnnamedModulePath;
  if (!compiled.errors.empty())
    return std::unexpected(std::move(compiled.errors));

  // What the stage links along must be there before it runs: it finds a
  // dimension by name and makes none.
  const auto decl   = declarationDim(core);
  const auto holder = core.findOrMintDimension("d.holder");
  std::ignore       = recordKeyDim(core);
  const auto table =
      runInlangStage(arena, core, vm, meta, kProgram,
                     {CellReference{program}, CellReference{compiled.table}});
  if (!table) return std::unexpected(std::vector{table.error()});
  if (const auto why = arena.textOf(*table); !why.empty())
    return std::unexpected(
        std::vector{std::format("{}: {}", placeOf(arena, core, *table), why)});
  const auto named = arena.linked(*table, dims.grab, Posward);
  const auto made  = named ? arena.handleTarget(*named) : std::nullopt;
  const auto owner = made ? arena.linked(*made, holder, Posward) : std::nullopt;
  const auto agent = owner ? arena.handleTarget(*owner) : std::nullopt;
  if (!agent)
    return std::unexpected(
        std::vector<std::string>{"program.vagent made no table"});
  // The heads belong to the module now, not to the table they were compiled
  // with or to the agent that compiled them.
  for (const auto entry : zigzag::rankAfter(arena, compiled.table, dims.step))
    if (arena.linked(entry, dims.vars, Posward))
      zigzag::expectWritten(arena.unlink(entry, dims.vars, Posward));
  for (const auto &def : compiled.defs) meta.giveToModule(def.head);
  for (const auto head : compiled.nested) meta.giveToModule(head);

  image.declarations = image.ownModule = *made;
  image.agentCell                      = *agent;
  image.agents                         = {*agent};
  for (const auto top : childrenOf(arena, core, program))
    if (arena.textOf(top) == "import") {
      image.imports.push_back(textAlong(arena, top, dims.name));
    } else if (arena.textOf(top) == "decl.record") {
      // What a program that imports the record declares it by.
      const auto record = unmarshalR1ToDecl(arena, core, top);
      if (!record) return std::unexpected(std::vector{record.error()});
      if (const auto shared = declarationCells(core, *record))
        image.shared.emplace(record->name, *shared);
    }
  for (const auto symbol : zigzag::rankAfter(arena, *made, decl))
    image.symbols.push_back(symbol);
  std::vector<CellRef> entries;
  const auto entryDim = core.findOrMintDimension("d.entry");
  for (const auto &def : compiled.defs) {
    image.methods.emplace_back(def.name, def.head);
    if (const auto entry = arena.linked(def.head, entryDim, Posward))
      entries.push_back(*entry);
    std::vector<Type> parameters;
    for (const auto &type : def.parameters)
      parameters.push_back(parseTypeString(type).value_or(Type{"Cell", {}}));
    image.signatures.emplace(
        def.name, publishedSignature(parameters, parseTypeString(def.result)));
  }
  for (const auto head : compiled.nested)
    if (const auto entry = arena.linked(head, entryDim, Posward))
      entries.push_back(*entry);
  image.ops = reachableOps(core, vm, entries);
  finishImage(core, vm, image);
  return image;
}

} // namespace xanadu::vagent
