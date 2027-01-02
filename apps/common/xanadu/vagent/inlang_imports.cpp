#include "common/xanadu/vagent/inlang_imports.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <format>
#include <optional>
#include <ranges>
#include <utility>

#include "common/xanadu/vagent/decls.hpp"
#include "common/xanadu/vagent/foreign_types.hpp"
#include "common/xanadu/vagent/interface.hpp"
#include "common/xanadu/vagent/module.hpp"
#include "common/xanadu/vagent/r1_ast.hpp"
#include "common/xanadu/vagent/records.hpp"
#include "common/xanadu/vortex/function_value.hpp"
#include "common/xanadu/vortex/shape_frames.hpp"
#include "common/xanadu/vortex/signed_call.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/dim_vector.hpp"

namespace xanadu::vagent {

namespace {

namespace abi = zigzag::vortex::abi;
using abi::SignatureType;
using zigzag::CellRef;
using zigzag::Negward;
using zigzag::Posward;

/// Whether @p path is one of the catalogs that every program may import, and no
/// module.
bool isCatalog(const std::string_view path) {
  static constexpr std::array<std::string_view, 6> kCatalogs{
      "std:agent",  "std:goal",      "std:meta",
      "std:zigzag", "std:hypertime", "std:opcode"};
  return std::ranges::contains(kCatalogs, path) ||
         path.starts_with("std:compiler:");
}

/// The text of the record @p key of @p node, if it has one.
std::optional<std::string> recordText(zigzag::vortex::VortexCore &core,
                                      const CellRef node,
                                      const std::string_view key) {
  auto &arena       = core.arena();
  const auto record = varsRecord(arena, core, node, key, false);
  const auto held = record ? arena.linked(*record, core.dims().values, Posward)
                           : std::optional<CellRef>{};
  return held ? std::optional{std::string{arena.textOf(*held)}} : std::nullopt;
}

void record(zigzag::vortex::VortexCore &core, const CellRef node,
            const std::string_view key, const CellRef value) {
  if (const auto made = varsRecord(core.arena(), core, node, key, true))
    zigzag::expectWritten(
        core.arena().link(*made, core.dims().values, Posward, value));
}

/// The names that @p import lists.
std::vector<abi::ImportedName> namesOf(zigzag::vortex::VortexCore &core,
                                       const CellRef import) {
  std::vector<abi::ImportedName> names;
  while (const auto name =
             recordText(core, import, std::format("name.{}", names.size()))) {
    abi::ImportedName each{*name};
    const auto at = names.size();
    if (auto local = recordText(core, import, std::format("local.{}", at)))
      each.local = *std::move(local);
    if (auto said = recordText(core, import, std::format("signature.{}", at)))
      each.signature = *std::move(said);
    names.push_back(std::move(each));
  }
  return names;
}

/// The type of each argument of a call of @p found, and that of its answer, as
/// the C++ checker has them.
std::pair<std::vector<Type>, Type> typesOf(const ImportedExport &found) {
  if (!found.signature) return {found.parameters, found.result};
  const auto &written = *found.signature;
  std::vector<Type> takes;
  for (const auto &parameter : written.parameters)
    takes.push_back(parameter.several ? Type{"<any>", {}}
                                      : signatureType(parameter.type));
  // Several answers are kept as one list.
  auto gives = written.count == abi::AnswerCount::Any
                   ? SignatureType{.kind  = SignatureType::Kind::List,
                                   .name  = {},
                                   .parts = {written.answer}}
                   : written.answer;
  return {std::move(takes), signatureType(gives)};
}

} // namespace

std::expected<void, std::string>
InlangImports::take(const CellRef program,
                    const ImportResolver *const imports) {
  auto &arena       = core_.arena();
  const auto &dims  = core_.dims();
  const auto named  = arena.linked(program, dims.name, Posward);
  const auto caller = named ? std::string{arena.textOf(*named)}
                            : std::string{kUnnamedModulePath};
  const auto first  = arena.linked(program, dims.grab, Posward);
  if (!first) return {};
  std::vector<CellRef> all;
  for (const auto top : zigzag::rank(arena, *first, dims.step))
    if (arena.textOf(top) == "import") all.push_back(top);
  // What an import brings is declared before the program's own.
  auto last = all.empty() ? program : all.back();
  for (const auto import : all) {
    const auto at   = arena.linked(import, dims.name, Posward);
    const auto path = at ? std::string{arena.textOf(*at)} : std::string{};
    if (isCatalog(path)) continue;
    const auto refuse = [&](const std::string &why) {
      return std::unexpected(
          std::format("{}: {}", placeOf(arena, core_, import), why));
    };
    if (imports == nullptr)
      return refuse(
          std::format("module loading is not available for import '{}'", path));
    const auto names = namesOf(core_, import);
    if (names.empty())
      return refuse(
          std::format("import '{}' must list the names it uses", path));
    if (recordText(core_, import, "alias"))
      return refuse(std::format(
          "import '{}' names its exports bare; it takes no alias", path));
    if (const auto done = takeOne(import, *imports, caller, last); !done)
      return refuse(done.error());
  }
  return {};
}

std::expected<void, std::string>
InlangImports::takeOne(const CellRef import, const ImportResolver &imports,
                       const std::string &caller, CellRef &last) {
  auto &arena      = core_.arena();
  const auto &dims = core_.dims();
  const std::string path{
      arena.textOf(*arena.linked(import, dims.name, Posward))};
  SourceLocation loc;
  readPlace(arena, core_, import, loc);
  const auto declared = [&](const std::string &name) -> std::optional<CellRef> {
    const auto top =
        zigzag::rankEnd(arena, import, dims.step, Negward).value_or(import);
    for (const auto each : zigzag::rank(arena, top, dims.step))
      if (arena.textOf(each).starts_with("decl."))
        if (const auto own = arena.linked(each, dims.name, Posward);
            own && arena.textOf(*own) == name)
          return each;
    return std::nullopt;
  };
  bool calls = false;
  for (const auto &symbol : namesOf(core_, import)) {
    const auto of = [&](const std::string_view why) {
      return std::unexpected(
          std::format("import of '{}' from '{}': {}", symbol.local, path, why));
    };
    auto found = imports(path, symbol);
    if (!found) return of(found.error());
    for (auto &decl : found->declarations) {
      if (const auto other = declared(decl.name)) {
        const auto own = unmarshalR1ToDecl(arena, core_, *other);
        if (!own || !sameDeclaration(*own, decl))
          return std::unexpected(std::format(
              "import of '{}' from '{}' brings its own '{}', and the program "
              "has another one of that name",
              symbol.name, path, decl.name));
        continue;
      }
      placeAt(decl, loc);
      const auto tree = marshalDeclToR1(arena, core_, decl);
      if (!tree) return of(tree.error());
      const auto next = arena.linked(last, dims.step, Posward);
      if (next) zigzag::expectWritten(arena.unlink(last, dims.step, Posward));
      zigzag::expectWritten(arena.link(last, dims.step, Posward, *tree));
      if (next)
        zigzag::expectWritten(arena.link(*tree, dims.step, Posward, *next));
      last = *tree;
    }
    if (!found->declarations.empty()) continue;
    calls = true;
    if (targets_.contains(symbol.local))
      return std::unexpected(
          std::format("'{}' is imported twice", symbol.local));
    if (declared(symbol.local))
      return std::unexpected(std::format(
          "import of '{}' from '{}' clashes with the declaration of that name",
          symbol.local, path));
    auto bound = importTarget(core_, vm_, path, symbol, caller);
    if (!bound) return of(bound.error().message);
    ops.insert(ops.end(), bound->instructions.begin(),
               bound->instructions.end());
    if (bound->holder)
      linkSites.push_back(
          {.holder = *bound->holder, .id = bound->id, .key = bound->key});
    late_ = late_ || bound->target.link.lazyAnswers;
    describe(symbol.local, *found, bound->target);
    targets_.emplace(symbol.local, std::move(bound->target));
  }
  // One of declarations alone asks nothing of its module.
  if (calls) return {};
  const auto before = arena.linked(import, dims.step, Negward);
  const auto next   = arena.linked(import, dims.step, Posward);
  const auto owner  = arena.linked(import, dims.grab, Negward);
  if (next) zigzag::expectWritten(arena.unlink(import, dims.step, Posward));
  if (before) zigzag::expectWritten(arena.unlink(*before, dims.step, Posward));
  if (owner) zigzag::expectWritten(arena.unlink(*owner, dims.grab, Posward));
  if (next && before)
    zigzag::expectWritten(arena.link(*before, dims.step, Posward, *next));
  if (next && owner)
    zigzag::expectWritten(arena.link(*owner, dims.grab, Posward, *next));
  return {};
}

void InlangImports::describe(const std::string &name,
                             const ImportedExport &found,
                             const Target &target) {
  auto &arena      = core_.arena();
  const auto &dims = core_.dims();
  if (entries_.empty()) entries_.push_back(arena.makeCell("imports"));
  const auto entry = arena.makeCell(name);
  zigzag::expectWritten(arena.link(entries_.back(), dims.step, Posward, entry));
  entries_.push_back(entry);
  const auto [takes, gives] = typesOf(found);
  const auto text           = [](const Type &type) {
    // A Cell holds any value that an agent has no type for.
    return type.name == "Any" ? std::string{"<any>"} : typeName(type);
  };
  zigzag::expectWritten(
      arena.link(entry, dims.values, Posward, arena.makeCell(text(gives))));
  auto along = dims.grab;
  auto prev  = entry;
  // An argument of a predicate is any term, unless its signature says more.
  auto most = takes.size();
  for (const auto count : found.otherArities) most = std::max(most, count);
  const bool open = found.predicate && !found.signature;
  for (std::size_t i = 0; i < most; ++i) {
    const auto cell = arena.makeCell(
        open || i >= takes.size() ? std::string{"<any>"} : text(takes[i]));
    zigzag::expectWritten(arena.link(prev, along, Posward, cell));
    prev  = cell;
    along = dims.step;
  }
  const auto flag = [&](const std::string_view key, const bool set) {
    if (set) record(core_, entry, key, arena.makeCell("1"));
  };
  flag("pure", found.pure);
  flag("predicate", found.predicate);
  flag("signed", found.signature.has_value());
  if (found.sameAs)
    record(core_, entry, "same",
           arena.makeScalarCell(static_cast<std::int64_t>(*found.sameAs)));
  const auto call = [&](const std::size_t count) {
    record(core_, entry, std::format("at {}", count),
           describeCall(found, target, count));
  };
  call(takes.size());
  for (const auto count : found.otherArities)
    if (count != takes.size()) call(count);
}

CellRef InlangImports::describeCall(const ImportedExport &found,
                                    const Target &all,
                                    const std::size_t count) {
  auto &arena        = core_.arena();
  const auto &target = all.forArguments(count);
  const auto &link   = target.link;
  const bool frame   = link.form == abi::CallForm::Frame;
  const auto info    = arena.makeCell(frame ? "frame" : "closure");
  const auto foreign = foreignSignature(core_, target);
  const auto isBool  = [](const SignatureType &type) {
    return type.kind == SignatureType::Kind::Bool;
  };
  std::string bools(count, '0');
  std::string cells(count, '0');
  std::string lazies(count, '0');
  std::string takes(count, '0');
  for (std::size_t i = 0; i < count; ++i) {
    const bool direct =
        target.signature && i < target.signature->parameters.size()
            ? isBool(target.signature->parameters[i].type)
            : i < foreign.boolParameters.size() && foreign.boolParameters[i];
    if (direct) bools[i] = '1';
    if (link.takesLazy(i)) lazies[i] = '1';
    if (target.signature && takesFunction(*target.signature, i)) takes[i] = '1';
  }
  bool stream = true;
  if (frame)
    if (const auto made = vm_.frameDescriptor(link.descriptor)) {
      using zigzag::vortex::FramePortKind;
      for (std::size_t i = 0; i < count && i < made->argumentPorts.size(); ++i)
        if (made->argumentPorts[i].kind == FramePortKind::Cell) cells[i] = '1';
      stream = made->resultPorts.empty() ||
               made->resultPorts.front().kind == FramePortKind::Stream;
    }
  record(core_, info, "bools", arena.makeCell(bools));
  record(core_, info, "cells", arena.makeCell(cells));
  record(core_, info, "lazies", arena.makeCell(lazies));
  record(core_, info, "takes", arena.makeCell(takes));
  const auto flag = [&](const std::string_view key, const bool set) {
    if (set) record(core_, info, key, arena.makeCell("1"));
  };
  flag("stream", stream);
  flag("lazy", link.lazyAnswers);
  flag("predicate", found.predicate);
  flag("bool answer", target.signature ? isBool(target.signature->answer)
                                       : foreign.boolResult);
  if (target.local)
    record(core_, info, "local", refCell(arena, core_, link.descriptor));
  return info;
}

void InlangImports::nameIn(const CellRef table, const bool views) {
  auto &arena = core_.arena();
  if (views && !viewFrame_) {
    zigzag::vortex::ShapeFrames frames{core_, vm_, "vagent"};
    viewFrame_ = frames.list();
    std::ranges::copy(frames.instructions(), std::back_inserter(ops));
  }
  if (views) record(core_, table, "views", refCell(arena, core_, *viewFrame_));
  if (!entries_.empty())
    record(core_, table, "imports", refCell(arena, core_, entries_.front()));
  if (late_) record(core_, table, "late lists", arena.makeCell("1"));
}

std::expected<void, std::string> InlangImports::link(const InlangLink &wait) {
  if (wait.kind == "list") {
    if (!listFrame_) {
      const auto made = abi::listFrame(core_, vm_);
      if (!made) return std::unexpected(made.error().message);
      ops.insert(ops.end(), made->instructions.begin(),
                 made->instructions.end());
      listFrame_ = made->descriptor;
    }
    core_.bindInput(wait.cell, *listFrame_);
    core_.bindInput(wait.cell, *wait.with);
    return {};
  }
  const auto found = targets_.find(wait.name);
  if (found == targets_.end())
    return std::unexpected(std::format("'{}' is no import", wait.name));
  if (wait.kind == "link") {
    std::size_t count = 0;
    std::from_chars(wait.type.data(), wait.type.data() + wait.type.size(),
                    count);
    const auto &target = found->second.forArguments(count);
    linkSites.push_back(
        {.holder = wait.cell, .id = target.id, .key = target.key});
    return {};
  }
  // The import as a function that another language can call, of the type that
  // the place it goes to has.
  auto type =
      publishedType(parseTypeString(wait.type).value_or(Type{"Cell", {}}));
  if (!wait.goesTo.empty()) {
    std::size_t index = 0;
    const auto end    = wait.goesTo.data() + wait.goesTo.size();
    const auto read   = std::from_chars(wait.goesTo.data(), end, index);
    const auto callee =
        targets_.find(read.ptr == end ? std::string_view{}
                                      : std::string_view{read.ptr + 1, end});
    if (callee != targets_.end() && callee->second.signature &&
        index < callee->second.signature->parameters.size())
      type = callee->second.signature->parameters[index].type;
  }
  abi::ImportedName imported{abi::keyName(found->second.key)};
  imported.local  = wait.name;
  const auto made = abi::importedFunction(core_, vm_,
                                          {.path     = found->second.path,
                                           .imported = std::move(imported),
                                           .building = true,
                                           .mode     = abi::AnswerMode::Collect,
                                           .cellForOne     = false,
                                           .listForSeveral = false,
                                           .caller         = "this agent"},
                                          &type);
  if (!made) return std::unexpected(made.error().message);
  ops.insert(ops.end(), made->instructions.begin(), made->instructions.end());
  if (made->holder)
    linkSites.push_back(
        {.holder = *made->holder, .id = made->id, .key = made->key});
  core_.bindInput(wait.cell, made->descriptor);
  return {};
}

} // namespace xanadu::vagent
