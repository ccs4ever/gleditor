#include "common/xanadu/vagent/staged_driver.hpp"

#include <algorithm>
#include <charconv>
#include <format>
#include <functional>
#include <iterator>
#include <limits>
#include <ranges>
#include <unordered_set>

#include "common/xanadu/store.hpp"
#include "common/xanadu/vagent/genesis.hpp"
#include "common/xanadu/vagent/inlang_program.hpp"
#include "common/xanadu/vagent/module.hpp"
#include "common/xanadu/vagent/r1_ast.hpp"
#include "common/xanadu/vagent/records.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/module_promotion.hpp"
#include "common/xanadu/zigzag/arena_savepoint.hpp"
#include "common/xanadu/zigzag/dim_vector.hpp"

namespace xanadu::vagent {

using zigzag::CellRef;
using zigzag::DimVector;
using zigzag::vortex::CellValue;
namespace abi = zigzag::vortex::abi;

StagedDriver::StagedDriver()
    : ctx_(std::make_unique<zigzag::vortex::WorkerContext>()) {}

StagedDriver::~StagedDriver() = default;

std::expected<std::string, std::vector<Diagnostic>>
StagedDriver::addModule(std::string_view source) {
  auto artifacts = compileArtifacts(source);
  if (!artifacts) return std::unexpected(std::move(artifacts.error()));
  auto image = lowerProgram(artifacts->program, ctx_->core, ctx_->vm, {},
                            &artifacts->expansion, &artifacts->fragmentInfo);
  if (!image) return std::unexpected(std::move(image.error()));
  // A def whose body has no lowering answers nothing, and nothing would say so.
  if (!image->unlowered.empty())
    return std::unexpected(image->unlowered |
                           std::views::transform(&LoweredImage::Gap::why) |
                           std::ranges::to<std::vector>());
  // The module path is the ownModule cell's content — the same text
  // moduleNamed matches on the home+stdlib rank.
  const auto path = ctx_->arena.textOf(image->ownModule);
  modules_.push_back(StagedModule{.path = path, .image = std::move(*image)});
  metas_.emplace_back();
  return path;
}

std::expected<std::vector<std::string>, std::string>
StagedDriver::addStored(const xanadu::Store &store) {
  auto &arena   = ctx_->arena;
  auto &core    = ctx_->core;
  auto imported = ctx_->stdlib.importModuleFromStore(store);
  if (!imported) return std::unexpected(imported.error().message);
  std::vector<std::string> paths;
  for (const CellRef module : *imported) {
    const auto path  = arena.textOf(module);
    const auto table = declarationTable(arena, core, module);
    const auto agent = table ? tableAgent(arena, core, *table) : std::nullopt;
    const auto record =
        table ? varsRecord(arena, core, *table, "imageRecord", false)
              : std::nullopt;
    const auto ops =
        record ? referenceOf(arena, *record, core.dims().values) : std::nullopt;
    if (!agent || !ops)
      return std::unexpected(
          std::format("'{}' in the store is no VAgent module", path));
    if (const auto known = registerProgramImage(core, ctx_->vm, *ops); !known)
      return std::unexpected(std::format("'{}': {}", path, known.error()));
    if (const auto published = abi::publishModule(core, module); !published)
      return std::unexpected(
          std::format("'{}': {}", path, published.error().message));
    LoweredImage image;
    image.programRoot  = core.home();
    image.path         = path;
    image.declarations = image.ownModule = *table;
    image.agentCell                      = *agent;
    image.agents                         = {*agent};
    image.imageRecord                    = *ops;
    modules_.push_back(StagedModule{.path = path, .image = std::move(image)});
    metas_.emplace_back();
    paths.push_back(path);
  }
  return paths;
}

std::expected<LoweredImage, std::vector<std::string>>
StagedDriver::compileModule(const std::string_view source,
                            const ImportResolver *const imports) {
  if (!compiler_) {
    auto binds = mintMetaBindSet(ctx_->arena, ctx_->core, ctx_->core.home(),
                                 ctx_->arena.makeCell("compiler"));
    if (!binds) return std::unexpected(std::vector{binds.error()});
    // The largest def of the compiler takes some 4,000 instructions.
    binds->limits.maxRegisterOps     = 8192;
    binds->limits.maxRegisteredHeads = 1024;
    compiler_.emplace(ctx_->core, ctx_->vm, *std::move(binds));
  }
  const auto tree = programCells(source);
  if (!tree) return std::unexpected(std::vector{tree.error()});
  if (const auto read = readCode(*tree); !read)
    return std::unexpected(std::vector{read.error()});
  return compileInlangModule(ctx_->arena, ctx_->core, ctx_->vm, *compiler_,
                             *tree, imports);
}

std::expected<abi::ModuleId, std::string>
StagedDriver::storeModule(const LoweredImage &image, xanadu::Store &store) {
  auto builder = agentModule(ctx_->core, image);
  if (!builder) return std::unexpected(builder.error().message);
  const auto built = builder->build();
  if (!built) return std::unexpected(built.error().message);
  const auto exported = abi::exportModule(ctx_->core, built->module, store, {});
  if (!exported) return std::unexpected(exported.error().message);
  return exported->id;
}

std::size_t StagedDriver::moduleIndex(std::string_view path) const {
  for (std::size_t i = 0; i < modules_.size(); ++i)
    if (modules_[i].path == path) return i;
  return modules_.size();
}

const MetaBindSet *StagedDriver::baseBinds() {
  if (baseBinds_ || bindsFailed_) return baseBinds_ ? &*baseBinds_ : nullptr;
  // programRoot is core.home() — shared by every lowerProgram on this
  // context, so one bind set's dims/validate/lineage resolve every
  // loaded module. agentCell/ownModule are per-module and cloned in
  // metaFor; the mint's own agentCell argument only has to be a live
  // cell, so the first module's primary agent (or home when it
  // declares none) stands in.
  const CellRef agent = modules_.empty()
                            ? ctx_->core.home()
                            : zigzag::present(modules_.front().image.agentCell)
                                  .value_or(ctx_->core.home());
  auto binds =
      mintMetaBindSet(ctx_->arena, ctx_->core, ctx_->core.home(), agent);
  if (!binds) {
    bindsFailed_ = true;
    return nullptr;
  }
  baseBinds_.emplace(std::move(*binds));
  return &*baseBinds_;
}

std::optional<MetaRuntime> &StagedDriver::metaFor(std::size_t index) {
  auto &slot = metas_[index];
  if (slot || bindsFailed_) return slot;
  const auto *base = baseBinds();
  if (!base) return slot;
  // Each module's MetaRuntime binds its own primary agent and module
  // cell: `self`/`agent_cell` builtins and name-keyed runtime lookups
  // (clauseHost/agentOwner's bare-name resolution) see the def's own
  // module rather than the first loaded one.
  MetaBindSet binds = *base;
  const auto &image = modules_[index].image;
  binds.agentCell =
      zigzag::present(image.agentCell).value_or(ctx_->core.home());
  binds.ownModule = image.ownModule;
  slot.emplace(ctx_->core, ctx_->vm, std::move(binds));
  return slot;
}

StageInvoke StagedDriver::invoke(std::string_view module, std::string_view def,
                                 std::vector<CellValue> args,
                                 std::uint64_t maxCycles) {
  const auto index = moduleIndex(module);
  if (index == modules_.size())
    return StageInvoke{.refusal = StageInvoke::Refusal::ModuleNotFound,
                       .detail  = std::string{module}};
  auto &m = metaFor(index);
  if (!m) {
    return StageInvoke{.refusal = StageInvoke::Refusal::Unavailable,
                       .detail  = "meta bind set unavailable"};
  }
  auto &meta        = *m;
  auto &arena       = ctx_->arena;
  const auto &mdims = meta.binds().dims;

  if (!meta.moduleNamed(module))
    return StageInvoke{.refusal = StageInvoke::Refusal::ModuleNotFound,
                       .detail  = std::string{module}};
  const auto sym = meta.symbolNamed(module, def);
  if (!sym)
    return StageInvoke{.refusal = StageInvoke::Refusal::SymbolNotFound,
                       .detail  = std::format("{}:{}", module, def)};

  const auto head =
      arena.linked(*sym, ctx_->core.dims().values, DimVector::POS);
  if (!head)
    return StageInvoke{
        .refusal = StageInvoke::Refusal::NoDescriptor,
        .detail  = std::format("{}:{} has no +d.values head", module, def)};

  // Scalar defs carry +d.entry → op; spine-bodied defs are +d.step roots
  // the fragment runner can't execute — report the class, not a VM fault.
  if (!zigzag::present(mdims.entry) ||
      !arena.linked(*head, mdims.entry, DimVector::POS).has_value())
    return StageInvoke{.refusal = StageInvoke::Refusal::SpineBody,
                       .detail =
                           std::format("{}:{} is spine-bodied", module, def)};

  const auto clampedCycles = static_cast<std::size_t>(std::min<std::uint64_t>(
      maxCycles,
      static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())));
  const auto outcome =
      meta.runFragment(*head, args, std::nullopt, clampedCycles);
  switch (outcome.refusal) {
  case MetaRunOutcome::Refusal::None:
    break;
  case MetaRunOutcome::Refusal::NotAHead:
    return StageInvoke{.refusal = StageInvoke::Refusal::NotAHead,
                       .detail  = outcome.detail};
  case MetaRunOutcome::Refusal::NoDescriptor:
    return StageInvoke{.refusal = StageInvoke::Refusal::NoDescriptor,
                       .detail  = outcome.detail};
  case MetaRunOutcome::Refusal::ArityMismatch:
    return StageInvoke{.refusal = StageInvoke::Refusal::ArityMismatch,
                       .detail  = outcome.detail};
  case MetaRunOutcome::Refusal::VmFault:
    return StageInvoke{.refusal = StageInvoke::Refusal::VmFault,
                       .detail  = outcome.detail};
  }
  if (!outcome.produced)
    return StageInvoke{.refusal = StageInvoke::Refusal::SoftFail,
                       .detail  = outcome.detail};
  StageInvoke out{.refusal = StageInvoke::Refusal::None,
                  .result  = outcome.result,
                  .detail  = outcome.detail};
  // A ref-typed result's int64 is the produced cell's position — the
  // same channel member:call's refTypedResult reads. Surface it so
  // structured stage products (lists, cells, maps) are inspectable as
  // arena cells; a bare position-0 `none` stays unset while an `Opt`
  // `none` surfaces its noneCell sentinel, matching what the fragment
  // actually produced.
  if (outcome.result) {
    // A typed reference names its cell directly; an int64 result is the
    // older position channel a host op may still write.
    if (const auto *r =
            std::get_if<zigzag::vortex::CellReference>(&*outcome.result);
        r && meta.resultIsRefTyped(*head))
      out.resultCell = zigzag::present(r->cell);
    else if (const auto *i = std::get_if<std::int64_t>(&*outcome.result);
             i && *i != 0 && meta.resultIsRefTyped(*head))
      out.resultCell = static_cast<zigzag::CellRef>(*i);
  }
  return out;
}

namespace {

/// Moves @p place, which is one in @p source, on to @p offset.
SourceLocation movedTo(SourceLocation place, const std::string_view source,
                       const std::size_t offset) {
  for (; place.offset < offset; ++place.offset) {
    const char c = source[place.offset];
    if (c == '\n' || (c == '\r' && (place.offset + 1 == source.size() ||
                                    source[place.offset + 1] != '\n'))) {
      ++place.line;
      place.column = 1;
    } else {
      ++place.column;
    }
  }
  return place;
}

} // namespace

std::expected<std::vector<LexToken>, Diagnostic>
StagedDriver::lexAll(std::string_view source) {
  constexpr std::string_view kModule = "std:compiler:lexer";
  // The stage slices what is left of the text it is given, so it gets a window
  // at the cursor and not the whole source.
  constexpr std::size_t kWindow = 256;
  // The furthest it looks past what it returns (`...`, `1.5e+3`).
  constexpr std::size_t kLookahead = 8;
  if (const auto index = moduleIndex(kModule); index != modules_.size())
    (void)metaFor(index);

  const auto &arena = ctx_->arena;
  std::vector<LexToken> tokens;
  SourceLocation place;
  const auto placed = [&](const std::size_t offset) {
    return place = movedTo(place, source, offset);
  };
  const auto failed = [&](const std::size_t offset, std::string detail) {
    return std::unexpected(Diagnostic{.code   = DiagnosticCode::Lexical,
                                      .detail = std::move(detail),
                                      .loc    = placed(offset),
                                      .inner  = {}});
  };
  for (std::size_t at = 0, window = kWindow;;) {
    const auto text = source.substr(at, window);
    std::string kind, spelled;
    std::size_t end{};
    {
      // What a call leaves in the arena is not wanted past its answer.
      const zigzag::ArenaSavepoint scope{ctx_->arena};
      const auto run =
          invoke(kModule, "next_token",
                 {CellValue{std::string{text}},
                  CellValue{tokens.empty() ? "" : tokens.back().kind}});
      if (run.refusal != StageInvoke::Refusal::None)
        return failed(at, std::format("next_token: {}", run.detail));
      const auto parts = sequenceElements(run.resultCell);
      const auto stop  = parts.size() == 3 ? arena.asInt64(parts[1])
                                           : std::optional<std::int64_t>{};
      if (!stop || *stop < 0) return failed(at, "next_token: no token");
      kind    = arena.textOf(parts[0]);
      end     = static_cast<std::size_t>(*stop);
      spelled = arena.textOf(parts[2]);
    }
    // An answer that depends on where the window stops is none yet.
    if (at + text.size() < source.size() &&
        (kind == "Error" || end + kLookahead > text.size())) {
      window *= 4;
      continue;
    }
    window = kWindow;
    if (kind == "Error") return failed(at + end, std::move(spelled));
    if (kind == "EOF") return tokens;
    if (end == 0) return failed(at, "next_token: an empty token");
    // A version's text is its name, which may be shorter than what spells it.
    std::size_t start = at + end - std::min(end, spelled.size());
    if (kind == "MicroVersion") start = source.rfind('@', at + end - 1);
    tokens.push_back({.kind = std::move(kind),
                      .text = std::move(spelled),
                      .loc  = placed(start)});
    at += end;
  }
}

namespace {

/// @p tokens as the cells that std:compiler:exprparse reads: a cell that says
/// the kind, the text along +d.name, the number along @p along and the next
/// token along +d.step. Two of the kind "EOF" come last.
CellRef tokenCells(zigzag::ArenaManifold &arena,
                   const zigzag::vortex::VortexCore &core,
                   const zigzag::DimRef along,
                   const std::span<const LexToken> tokens) {
  const auto &dims = core.dims();
  const auto make  = [&](const std::string_view kind,
                        const std::string_view text, const std::size_t number) {
    const CellRef cell = arena.makeCell(kind);
    zigzag::expectWritten(
        arena.link(cell, dims.name, DimVector::POS, arena.makeCell(text)));
    zigzag::expectWritten(arena.link(cell, along, DimVector::POS,
                                      arena.makeCell(std::to_string(number))));
    return cell;
  };
  CellRef next       = make("EOF", "", tokens.size());
  const auto precede = [&](const CellRef cell) {
    zigzag::expectWritten(arena.link(cell, dims.step, DimVector::POS, next));
    next = cell;
  };
  precede(make("EOF", "", tokens.size()));
  for (std::size_t at = tokens.size(); at-- > 0;)
    precede(make(tokens[at].kind,
                 tokens[at].kind == "Newline" ? "" : tokens[at].text, at));
  return next;
}

/// Where the token of the number @p at is, or @p end after the last.
SourceLocation placeAt(const std::span<const LexToken> tokens,
                       const SourceLocation end, const std::size_t at) {
  return at < tokens.size() ? tokens[at].loc : end;
}

/// How many of a program's tokens its next piece is read from. The stage says
/// where a piece ends, and what it is given costs time, so it gets the first of
/// these that is enough: up to the first `{` that opens no group in brackets,
/// up to the `}` for that, and then four times as much, until it is all.
class PieceWindow {
public:
  explicit PieceWindow(const std::span<const LexToken> tokens)
      : tokens_(tokens) {
    reach(1);
  }

  [[nodiscard]] std::size_t size() const { return size_; }

  /// False when the window already is all there is.
  bool widen() {
    if (size_ == tokens_.size()) return false;
    if (std::exchange(headOnly_, false))
      reach(0);
    else
      size_ = std::min(tokens_.size(), size_ * 4);
    return true;
  }

private:
  /// Moves on to the brace that leaves @p depth braces open, and one
  /// token past it, for the stage to see that the piece ends there.
  void reach(const int depth) {
    while (at_ < tokens_.size()) {
      const auto &kind = tokens_[at_++].kind;
      if (kind == "OpenParen" || kind == "OpenBracket") ++groups_;
      if (kind == "CloseParen" || kind == "CloseBracket") --groups_;
      if (groups_ > 0) continue;
      if (kind == "OpenBrace" && ++braces_ == depth) break;
      if (kind == "CloseBrace" && --braces_ <= 0) break;
    }
    size_ = std::min(tokens_.size(), at_ + 1);
  }

  std::span<const LexToken> tokens_;
  std::size_t at_{}, size_{};
  int groups_{}, braces_{};
  bool headOnly_{true};
};

struct R1NodeSnapshot {
  std::string text;
  std::optional<std::string> name;
  std::optional<std::string> values;
  std::optional<SourceLocation> place;
  struct VarEntry {
    std::string key;
    std::optional<std::string> scalarText;
    std::optional<std::int64_t> number;
    std::unique_ptr<R1NodeSnapshot> subtree;
  };
  std::vector<VarEntry> vars;
  std::vector<R1NodeSnapshot> children;
};

/// The number of the token that @p node is, or starts with.
std::optional<std::size_t> tokenNumber(const zigzag::ArenaManifold &arena,
                                       const zigzag::DimRef along,
                                       const CellRef node) {
  const auto held = arena.linked(node, along, DimVector::POS);
  if (!held) return std::nullopt;
  const auto text = arena.textOf(*held);
  std::size_t number{};
  std::from_chars(text.data(), text.data() + text.size(), number);
  return number;
}

R1NodeSnapshot snapshotR1(const zigzag::ArenaManifold &arena,
                          const zigzag::vortex::VortexCore &core,
                          const zigzag::DimRef along,
                          const std::span<const LexToken> tokens,
                          const SourceLocation end, CellRef root) {
  const auto &dims = core.dims();
  R1NodeSnapshot out;
  out.text = arena.textOf(root);
  if (const auto number = tokenNumber(arena, along, root))
    out.place = placeAt(tokens, end, *number);
  if (const auto n = arena.linked(root, dims.name, DimVector::POS))
    out.name = arena.textOf(*n);
  if (const auto v = arena.linked(root, dims.values, DimVector::POS))
    out.values = arena.textOf(*v);
  // AST records ride vagent's record-key rank (varsRecord), not d.vars.
  const auto recordDim = core.findDimension(kRecordKeyDimName);
  for (auto rec = recordDim ? arena.linked(root, *recordDim, DimVector::POS)
                            : std::nullopt;
       rec; rec = arena.linked(*rec, *recordDim, DimVector::POS)) {
    R1NodeSnapshot::VarEntry entry;
    entry.key = arena.textOf(*rec);
    if (const auto rv = arena.linked(*rec, dims.values, DimVector::POS)) {
      if (holdsTree(entry.key))
        entry.subtree = std::make_unique<R1NodeSnapshot>(
            snapshotR1(arena, core, along, tokens, end, *rv));
      else if (const auto number = arena.asInt64(*rv))
        entry.number = number;
      else
        entry.scalarText = arena.textOf(*rv);
    }
    out.vars.push_back(std::move(entry));
  }
  for (auto kid = arena.linked(root, dims.grab, DimVector::POS); kid;
       kid      = arena.linked(*kid, dims.step, DimVector::POS))
    out.children.push_back(snapshotR1(arena, core, along, tokens, end, *kid));
  // `a + b` starts where `a` does.
  if (!out.place && !out.children.empty())
    out.place = out.children.front().place;
  return out;
}

CellRef materializeR1(zigzag::ArenaManifold &arena,
                      zigzag::vortex::VortexCore &core,
                      const R1NodeSnapshot &snap) {
  const auto &dims   = core.dims();
  const CellRef node = arena.makeCell(snap.text);
  if (snap.name)
    zigzag::expectWritten(arena.link(node, dims.name, DimVector::POS,
                                     arena.makeCell(*snap.name)));
  if (snap.values)
    zigzag::expectWritten(arena.link(node, dims.values, DimVector::POS,
                                     arena.makeCell(*snap.values)));
  if (snap.place) setPlace(arena, core, node, *snap.place);
  CellRef varTail = node;
  for (const auto &entry : snap.vars) {
    const CellRef rec = arena.makeCell(entry.key);
    zigzag::expectWritten(arena.link(
        varTail, *core.findDimension(kRecordKeyDimName), DimVector::POS, rec));
    if (entry.subtree) {
      const CellRef sub = materializeR1(arena, core, *entry.subtree);
      zigzag::expectWritten(arena.link(rec, dims.values, DimVector::POS, sub));
    } else if (entry.number) {
      zigzag::expectWritten(arena.link(rec, dims.values, DimVector::POS,
                                       arena.makeScalarCell(*entry.number)));
    } else if (entry.scalarText) {
      zigzag::expectWritten(arena.link(rec, dims.values, DimVector::POS,
                                       arena.makeCell(*entry.scalarText)));
    }
    varTail = rec;
  }
  std::optional<CellRef> prevKid;
  for (const auto &childSnap : snap.children) {
    const CellRef kid = materializeR1(arena, core, childSnap);
    if (!prevKid)
      zigzag::expectWritten(arena.link(node, dims.grab, DimVector::POS, kid));
    else
      zigzag::expectWritten(
          arena.link(*prevKid, dims.step, DimVector::POS, kid));
    prevKid = kid;
  }
  return node;
}

} // namespace

std::expected<std::pair<std::size_t, CellRef>, Diagnostic>
StagedDriver::runExprParseStage(std::string_view def,
                                std::span<const LexToken> tokens,
                                const SourceLocation end,
                                std::uint64_t maxCycles,
                                std::vector<CellValue> more) {
  auto &arena      = ctx_->arena;
  const auto &dims = ctx_->core.dims();
  // The stage finds a dimension by its name and makes none.
  const auto along = ctx_->core.findOrMintDimension("d.at");

  // Ensure exprparse's MetaRuntime is minted before opening an arena mark.
  if (const auto index = moduleIndex("std:compiler:exprparse");
      index != modules_.size())
    (void)metaFor(index);

  // Run exprparse inside an arena mark, snapshot the compact R1 tree out,
  // release the mark to reclaim the parser's thousands of string/frame
  // temporaries, and re-materialize just the live R1 cells.
  zigzag::ArenaSavepoint scope{arena};

  const CellRef first = tokenCells(arena, ctx_->core, along, tokens);
  more.insert(more.begin(), CellValue{zigzag::vortex::CellReference{first}});
  const auto run =
      invoke("std:compiler:exprparse", def, std::move(more), maxCycles);
  const auto failed = [&](const std::size_t number, std::string detail) {
    // The one other code that the stage names.
    const auto named = std::format(
        "{}: ", diagnosticCodeName(DiagnosticCode::InvalidIdentifier));
    const bool other = detail.starts_with(named);
    if (other) detail.erase(0, named.size());
    return std::unexpected(
        Diagnostic{.code   = other ? DiagnosticCode::InvalidIdentifier
                                   : DiagnosticCode::Syntax,
                   .detail = std::move(detail),
                   .loc    = placeAt(tokens, end, number),
                   .inner  = {}});
  };
  if (run.refusal != StageInvoke::Refusal::None)
    return failed(0, std::format("{} refused ({}): {}", def,
                                 static_cast<int>(run.refusal), run.detail));

  // (next token, subtree root)
  const auto elements = sequenceElements(run.resultCell);
  const auto next     = elements.size() == 2 ? arena.handleTarget(elements[0])
                                             : std::optional<CellRef>{};
  const auto root     = elements.size() == 2 ? arena.handleTarget(elements[1])
                                             : std::optional<CellRef>{};
  const auto taken    = next ? tokenNumber(arena, along, *next) : std::nullopt;
  if (!taken || !root || !arena.contains(*root))
    return failed(0, std::format("{} gave no token and tree", def));

  // The stage reports a malformed construct as an "error" node instead of
  // backtracking; surface the first one in preorder (including AST subtrees
  // hanging off +d.vars records such as field initializers and match guards).
  std::vector<CellRef> pending{*root};
  while (!pending.empty()) {
    const auto node = pending.back();
    pending.pop_back();
    if (arena.textOf(node) == "error") {
      const auto what = arena.linked(node, dims.name, zigzag::DimVector::POS);
      const auto msg  = what ? arena.textOf(*what) : std::string{};
      return failed(tokenNumber(arena, along, node).value_or(0), msg);
    }
    const auto recordDim = ctx_->core.findDimension(kRecordKeyDimName);
    for (auto rec = recordDim
                        ? arena.linked(node, *recordDim, zigzag::DimVector::POS)
                        : std::nullopt;
         rec; rec = arena.linked(*rec, *recordDim, zigzag::DimVector::POS)) {
      if (!holdsTree(arena.textOf(*rec))) continue;
      if (const auto sub =
              arena.linked(*rec, dims.values, zigzag::DimVector::POS))
        pending.push_back(*sub);
    }
    // Reverse push order keeps the walk preorder.
    std::vector<CellRef> kids;
    for (auto kid = arena.linked(node, dims.grab, zigzag::DimVector::POS); kid;
         kid      = arena.linked(*kid, dims.step, zigzag::DimVector::POS))
      kids.push_back(*kid);
    pending.insert(pending.end(), kids.rbegin(), kids.rend());
  }

  auto snapshot = snapshotR1(arena, ctx_->core, along, tokens, end, *root);
  scope.rollback();
  const CellRef liveRoot = materializeR1(arena, ctx_->core, snapshot);
  return std::pair<std::size_t, CellRef>{*taken, liveRoot};
}

std::expected<CellRef, std::string>
StagedDriver::exprCells(std::span<const LexToken> tokens,
                        std::uint64_t maxCycles) {
  const auto end = tokens.empty() ? SourceLocation{} : tokens.back().loc;
  const auto res = runExprParseStage("parse_stage", tokens, end, maxCycles);
  if (!res) return std::unexpected(formatDiagnostic(res.error()));
  const auto taken = res->first;
  if (taken < tokens.size())
    return std::unexpected(
        formatDiagnostic({.code   = DiagnosticCode::Syntax,
                          .detail = "unexpected input after an expression",
                          .loc    = tokens[taken].loc,
                          .inner  = {}}));
  return res->second;
}

std::expected<CellRef, std::string>
StagedDriver::programCells(std::string_view source,
                           std::uint64_t exprMaxCycles) {
  const auto lexed = lexAll(source);
  if (!lexed) return std::unexpected(formatDiagnostic(lexed.error()));
  const std::span<const LexToken> tokens{*lexed};
  const auto end = movedTo({}, source, source.size());

  auto &arena      = ctx_->arena;
  const auto &dims = ctx_->core.dims();
  // The program and, inside it, the declarations whose members come next.
  struct Open {
    CellRef node;
    std::optional<CellRef> last; ///< its last child so far
    std::string kind;
  };
  std::vector<Open> open{{arena.makeCell("program"), std::nullopt, ""}};

  for (std::size_t at = 0;;) {
    while (at < tokens.size() && tokens[at].kind == "Newline") ++at;
    if (at == tokens.size()) break;
    const auto rest = tokens.subspan(at);
    auto window     = PieceWindow{rest};
    for (bool done = false; !done;) {
      const auto text = rest.first(window.size());
      const auto next =
          window.size() < rest.size() ? rest[window.size()].loc : end;
      auto piece = runExprParseStage("parse_piece", text, next, exprMaxCycles,
                                     {open.back().kind});
      // A piece that failed, or took all it was given, may go on past that.
      const auto taken = piece ? piece->first : 0;
      if ((!piece || taken == text.size()) && window.widen()) continue;
      if (!piece) return std::unexpected(formatDiagnostic(piece.error()));
      done            = true;
      const auto node = piece->second;
      const auto kind = arena.textOf(node);
      if (kind == "end") {
        open.pop_back();
      } else if (kind == "module") {
        if (std::ranges::any_of(tokens.first(at), [](const auto &t) {
              return t.kind != "Newline";
            }))
          return std::unexpected(formatDiagnostic(
              {.code   = DiagnosticCode::Syntax,
               .detail = "'module' comes before everything else",
               .loc    = tokens[at].loc,
               .inner  = {}}));
        if (const auto name = arena.linked(node, dims.name, DimVector::POS))
          zigzag::expectWritten(
              arena.link(open.back().node, dims.name, DimVector::POS, *name));
      } else {
        auto &parent = open.back();
        zigzag::expectWritten(
            parent.last
                ? arena.link(*parent.last, dims.step, DimVector::POS, node)
                : arena.link(parent.node, dims.grab, DimVector::POS, node));
        parent.last = node;
        if (tokens[at + taken - 1].kind == "OpenBrace") {
          std::optional<CellRef> last;
          if (const auto first = arena.linked(node, dims.grab, DimVector::POS))
            for (const auto child : zigzag::rank(arena, *first, dims.step))
              last = child;
          open.push_back({node, last, std::string{kind}});
        }
      }
      at += taken;
    }
  }
  if (open.size() > 1)
    return std::unexpected(formatDiagnostic(
        {.code   = DiagnosticCode::Syntax,
         .detail = std::format("no '}}' ends {}", open.back().kind),
         .loc    = end,
         .inner  = {}}));
  return open.front().node;
}

/// How deep code literals may stand in each other, and what reading one may
/// take.
constexpr std::size_t kCodeDepth    = 64;
constexpr std::uint64_t kCodeCycles = 2'000'000;

std::expected<std::size_t, std::string>
StagedDriver::readCode(const CellRef root) {
  auto &arena       = ctx_->arena;
  const auto &dims  = ctx_->core.dims();
  const auto keyDim = ctx_->core.findOrMintDimension(kRecordKeyDimName);
  // A literal in the text of another is read after it, from the tree of that.
  std::vector<std::pair<CellRef, std::size_t>> pending{{root, 0}};
  std::size_t read = 0;
  while (!pending.empty()) {
    const auto [node, depth] = pending.back();
    pending.pop_back();
    auto within = depth;
    if (arena.textOf(node) == "code" &&
        !arena.linked(node, dims.grab, DimVector::POS)) {
      const auto place = placeOf(arena, ctx_->core, node);
      if (++within > kCodeDepth)
        return std::unexpected(std::format(
            "{}: InvalidDeclaration: code\"…\" nesting is deeper than {}",
            place, kCodeDepth));
      if (const auto tree = codeCells(node); !tree)
        return std::unexpected(std::format("{}+{}", place, tree.error()));
      ++read;
    }
    for (const auto rec : zigzag::rankAfter(arena, node, keyDim))
      if (holdsTree(arena.textOf(rec)))
        if (const auto sub = arena.linked(rec, dims.values, DimVector::POS))
          pending.emplace_back(*sub, within);
    std::vector<CellRef> kids;
    if (const auto first = arena.linked(node, dims.grab, DimVector::POS))
      for (const auto kid : zigzag::rank(arena, *first, dims.step))
        kids.push_back(kid);
    for (const auto kid : kids | std::views::reverse)
      pending.emplace_back(kid, within);
  }
  return read;
}

std::expected<void, std::string> StagedDriver::codeCells(const CellRef node) {
  auto &arena      = ctx_->arena;
  const auto &dims = ctx_->core.dims();
  const auto held  = arena.linked(node, dims.name, DimVector::POS);
  std::string text = held ? arena.textOf(*held) : std::string{};
  const auto end   = movedTo({}, text, text.size());
  const auto wrong = [](const SourceLocation loc, std::string what) {
    return std::unexpected(formatDiagnostic({.code   = DiagnosticCode::Syntax,
                                             .detail = std::move(what),
                                             .loc    = loc,
                                             .inner  = {}}));
  };
  // `#name` before the expression is its label, which is no token. The places
  // stay those of the text.
  constexpr std::string_view kLetters =
      "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_";
  if (const auto hash = text.find_first_not_of(" \t\n\v\f\r");
      hash != std::string::npos && text[hash] == '#') {
    if (hash + 1 >= text.size() || !kLetters.contains(text[hash + 1]))
      return wrong(movedTo({}, text, hash),
                   "a '#' label in a code literal is '#' followed by an "
                   "identifier");
    const auto past = std::min(
        text.size(),
        text.find_first_not_of(std::string{kLetters} + "0123456789", hash + 1));
    if (const auto label = varsRecord(arena, ctx_->core, node, "label", true))
      zigzag::expectWritten(
          arena.link(*label, dims.values, DimVector::POS,
                     arena.makeCell(text.substr(hash + 1, past - hash - 1))));
    std::fill(text.begin() + static_cast<std::ptrdiff_t>(hash),
              text.begin() + static_cast<std::ptrdiff_t>(past), ' ');
  }
  const auto tokens = lexAll(text);
  if (!tokens) return std::unexpected(formatDiagnostic(tokens.error()));
  const auto tree =
      runExprParseStage("parse_code", *tokens, end, kCodeCycles, {});
  if (!tree) return std::unexpected(formatDiagnostic(tree.error()));
  if (tree->first < tokens->size())
    return wrong((*tokens)[tree->first].loc,
                 "unexpected input after a code body expression");
  // Its places are in the text, and the text is where the literal is.
  const auto outer  = placeOf(arena, ctx_->core, node);
  const auto at     = ctx_->core.findOrMintDimension("d.at");
  const auto keyDim = ctx_->core.findOrMintDimension(kRecordKeyDimName);
  std::vector<CellRef> pending{tree->second};
  while (!pending.empty()) {
    const auto cell = pending.back();
    pending.pop_back();
    // It produces a value where it stands, and `static` is for what the whole
    // program can tell.
    const auto kind = arena.textOf(cell);
    if (kind == "return" || kind == "yield")
      return std::unexpected(std::format(
          "{}: InvalidPosition: '{}' is not allowed inside a code literal",
          placeOf(arena, ctx_->core, cell), kind));
    if (kind == "static")
      return std::unexpected(std::format(
          "{}: Unsupported: 'static' is refused inside a code literal",
          placeOf(arena, ctx_->core, cell)));
    if (const auto place = arena.linked(cell, at, DimVector::POS))
      zigzag::expectWritten(arena.setText(
          *place, std::format("{}+{}", outer, arena.textOf(*place))));
    std::vector<CellRef> under;
    if (const auto first = arena.linked(cell, dims.grab, DimVector::POS))
      for (const auto kid : zigzag::rank(arena, *first, dims.step))
        under.push_back(kid);
    for (const auto rec : zigzag::rankAfter(arena, cell, keyDim))
      if (holdsTree(arena.textOf(rec)))
        if (const auto sub = arena.linked(rec, dims.values, DimVector::POS))
          under.push_back(*sub);
    std::ranges::copy(under | std::views::reverse, std::back_inserter(pending));
  }
  if (const auto first = arena.linked(tree->second, dims.grab, DimVector::POS))
    zigzag::expectWritten(arena.link(node, dims.grab, DimVector::POS, *first));
  return {};
}

std::vector<CellRef>
StagedDriver::sequenceElements(std::optional<CellRef> maybeHead) const {
  std::vector<CellRef> elements;
  if (!maybeHead || !ctx_->arena.contains(*maybeHead)) return elements;
  const CellRef head = *maybeHead;
  auto &arena        = ctx_->arena;
  auto &dims         = ctx_->core.dims();
  // The same two rank shapes VortexStdLib::rankElements normalizes:
  //   * materialize() sequence literals hang a container head off the
  //     first element — head -grab→ e0 then e0 -step→ e1… — so the head
  //     itself is not an element.
  //   * stdlib chain lists (createList/#RANGE_LIST/#MAP_KEYS/pushBack)
  //     head the chain themselves — head IS e0 -step→ e1… — with no
  //     container and no grab.
  //   * a VAgent list is a Vlog cons term, `.`(e0, `.`(e1, … structural
  //     nil)), each element the term's first argument (read through any
  //     clone). Only a proper tail is a list; an open or cyclic tail yields
  //     no elements rather than a closed prefix.
  // Elements come back as cells so a nested collection keeps its head
  // identity; structural nil and the VM's canonical empty list carry none of
  // these shapes.
  {
    auto vlog         = ctx_->core.vlog();
    const auto isCons = [&](const CellRef cell) {
      return arena.textOf(cell) == "." && vlog.argumentsOf(cell).size() == 2;
    };
    CellRef cursor = vlog.deref(head);
    if (isCons(cursor)) {
      std::unordered_set<CellRef> seen;
      while (isCons(cursor)) {
        if (!seen.insert(cursor).second) return {};
        const auto args = vlog.argumentsOf(cursor);
        elements.push_back(vlog.deref(args[0]));
        cursor = vlog.deref(args[1]);
      }
      if (vlog.isNil(cursor) || cursor == ctx_->core.emptyListCell())
        return elements;
      return {};
    }
    if (vlog.isNil(cursor) || cursor == ctx_->core.emptyListCell())
      return elements;
  }
  const auto grabbed = zigzag::rank(arena, head, dims.grab) |
                       std::views::drop(1) | std::ranges::to<std::vector>();
  if (!grabbed.empty()) {
    elements.push_back(grabbed.front());
    for (const CellRef cell :
         zigzag::rankAfter(arena, grabbed.front(), dims.step))
      elements.push_back(cell);
    return elements;
  }
  if (head == ctx_->core.emptyListCell()) return elements;
  for (const CellRef cell : zigzag::rank(arena, head, dims.step))
    elements.push_back(cell);
  return elements;
}

std::vector<MapEntry>
StagedDriver::mapEntries(std::optional<CellRef> maybeRoot) const {
  std::vector<MapEntry> entries;
  if (!maybeRoot || !ctx_->arena.contains(*maybeRoot)) return entries;
  const CellRef mapRoot = *maybeRoot;
  auto &arena           = ctx_->arena;
  auto &dims            = ctx_->core.dims();
  // std:map's AVL keeps every key node on mapRoot's +d.step rank in
  // sorted order — the walk mapKeys/mapLen already take — with +d.grab
  // naming only the tree root and rotations never touching the chain.
  // Each node renders as its key; its value hangs off +d.values.
  for (const CellRef node : zigzag::rankAfter(arena, mapRoot, dims.step)) {
    const auto value = arena.linked(node, dims.values, DimVector::POS);
    entries.push_back(MapEntry{.key = node, .value = value});
  }
  return entries;
}

} // namespace xanadu::vagent
