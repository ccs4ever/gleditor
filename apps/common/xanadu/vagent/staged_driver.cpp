#include "common/xanadu/vagent/staged_driver.hpp"

#include <algorithm>
#include <charconv>
#include <format>
#include <functional>
#include <limits>
#include <unordered_set>

#include "common/xanadu/store.hpp"
#include "common/xanadu/vagent/genesis.hpp"
#include "common/xanadu/vagent/inlang_program.hpp"
#include "common/xanadu/vagent/module.hpp"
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
StagedDriver::compileModule(const std::string_view source) {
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
  return compileInlangModule(ctx_->arena, ctx_->core, ctx_->vm, *compiler_,
                             *tree);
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

StageInvoke StagedDriver::invokeScoped(std::string_view module,
                                       std::string_view def,
                                       std::vector<CellValue> args,
                                       std::uint64_t maxCycles) {
  // The bind set refuses to mint under outstanding marks, so make sure the
  // module's runtime exists before the scope opens.
  if (const auto index = moduleIndex(module); index != modules_.size())
    (void)metaFor(index);
  // A host loop drives thousands of pure scalar defs and keeps only the
  // rendered result; rolling the arena back per call returns the args,
  // frame and temporaries instead of growing toward the cell limit.
  const zigzag::ArenaSavepoint scope{ctx_->arena};
  return invoke(module, def, std::move(args), maxCycles);
}

namespace {

std::optional<std::int64_t> asInt64(const CellValue &value) {
  if (const auto *i = std::get_if<std::int64_t>(&value)) return *i;
  if (const auto *d = std::get_if<double>(&value))
    return static_cast<std::int64_t>(*d);
  return std::nullopt;
}

std::optional<std::string> asString(const CellValue &value) {
  if (const auto *s = std::get_if<std::string>(&value)) return *s;
  return std::nullopt;
}

} // namespace

std::expected<std::vector<LexToken>, StageInvoke>
StagedDriver::lexAll(std::string_view source) {
  constexpr std::string_view kModule = "std:compiler:lexer";
  // The defs take the text by value and slice what is left of it, so each
  // call gets a window at the cursor instead of the whole source. Handing
  // over the source made lexing quadratic in its length.
  constexpr std::size_t kWindow = 256;
  // The furthest a def looks past what it returns (`...`, `1.5e+3`).
  constexpr std::size_t kLookahead = 8;
  // Runs @p def on the text at @p at, with a larger window until its answer,
  // which ends @p end bytes in, no longer depends on where the window stops.
  const auto windowed = [&](std::string_view def, std::size_t at, auto end) {
    for (std::size_t size = kWindow;; size *= 4) {
      const auto text = source.substr(at, size);
      auto out        = invokeScoped(
          kModule, def,
          {CellValue{std::string{text}}, CellValue{std::int64_t{0}},
                  CellValue{static_cast<std::int64_t>(text.size())}});
      const bool whole = at + text.size() == source.size();
      if (whole || (out.refusal == StageInvoke::Refusal::None &&
                    end(out) + kLookahead <= text.size()))
        return out;
      // A def may fail for want of the text past the window, but not for want
      // of more than the budget reaches.
      if (out.refusal == StageInvoke::Refusal::VmFault) return out;
    }
  };
  const auto textEnd = [](const StageInvoke &out) {
    const auto text = out.result ? asString(*out.result) : std::nullopt;
    return text ? text->size() : std::size_t{0};
  };
  const auto refused = [](std::string detail) {
    return std::unexpected(
        StageInvoke{.refusal = StageInvoke::Refusal::SoftFail,
                    .detail  = std::move(detail)});
  };
  std::vector<LexToken> tokens;
  std::size_t pos = 0;
  while (pos < source.size()) {
    auto skip = windowed(
        "skip_whitespace_and_comments", pos, [](const StageInvoke &out) {
          const auto at = out.result ? asInt64(*out.result) : std::nullopt;
          return static_cast<std::size_t>(at.value_or(0));
        });
    if (skip.refusal != StageInvoke::Refusal::None)
      return std::unexpected(std::move(skip));
    const auto skipped = skip.result ? asInt64(*skip.result) : std::nullopt;
    if (!skipped || *skipped < 0)
      return refused("skip_whitespace_and_comments: non-int result");
    pos += static_cast<std::size_t>(*skipped);
    if (pos >= source.size()) break;

    auto text = windowed("next_token_text", pos, textEnd);
    if (text.refusal != StageInvoke::Refusal::None)
      return std::unexpected(std::move(text));
    const auto tokenText = text.result ? asString(*text.result) : std::nullopt;
    if (!tokenText) return refused("next_token_text: non-str result");
    if (tokenText->empty())
      return refused("next_token_text: empty token cannot advance");

    // The kind reads no further than the text did.
    const auto length = tokenText->size();
    auto kind         = windowed("next_token_kind", pos,
                                 [&](const StageInvoke &) { return length; });
    if (kind.refusal != StageInvoke::Refusal::None)
      return std::unexpected(std::move(kind));
    const auto kindText = kind.result ? asString(*kind.result) : std::nullopt;
    if (!kindText) return refused("next_token_kind: non-str result");

    tokens.push_back(LexToken{.kind = *kindText, .text = *tokenText});
    pos += length;
  }
  return tokens;
}

std::expected<std::string, StageInvoke>
StagedDriver::parseAll(std::span<const LexToken> tokens,
                       std::size_t chunkLines) {
  std::string product;
  std::int64_t depth = 0;
  std::size_t start  = 0;
  std::size_t limit  = std::max<std::size_t>(chunkLines, 1);
  while (start < tokens.size()) {
    // Cut at the first Newline record once `limit` records are in, or at
    // the end of input.
    std::size_t end         = start;
    std::int64_t chunkDepth = depth;
    std::string chunk;
    for (std::size_t lines = 0; end < tokens.size();) {
      const auto &token  = tokens[end++];
      const bool newline = token.kind == "Newline";
      chunk +=
          token.kind + "\t" + (newline ? std::string{} : token.text) + "\n";
      ++lines;
      if (token.kind == "OpenBrace") ++chunkDepth;
      if (token.kind == "CloseBrace" && chunkDepth > 0) --chunkDepth;
      if (newline && lines >= limit) break;
    }
    auto parsed =
        invokeScoped("std:compiler:parser", "parse_stream",
                     {CellValue{chunk}, CellValue{std::int64_t{0}},
                      CellValue{static_cast<std::int64_t>(chunk.size())},
                      CellValue{std::string{}}, CellValue{depth}});
    if (parsed.refusal == StageInvoke::Refusal::VmFault && limit > 1) {
      // The chunk outran one fragment's cycle budget: retry it smaller.
      limit = std::max<std::size_t>(limit / 2, 1);
      continue;
    }
    if (parsed.refusal != StageInvoke::Refusal::None)
      return std::unexpected(std::move(parsed));
    const auto text = parsed.result ? asString(*parsed.result) : std::nullopt;
    if (!text)
      return std::unexpected(
          StageInvoke{.refusal = StageInvoke::Refusal::SoftFail,
                      .detail  = "parse_stream: non-str result"});
    product += *text;
    depth = chunkDepth;
    start = end;
  }
  return product;
}

std::expected<std::string, StageInvoke>
StagedDriver::runLineStage(std::string_view module, std::string_view def,
                           std::string_view product, std::size_t chunkLines) {
  std::string out;
  std::size_t start = 0;
  while (start < product.size()) {
    std::size_t end = start;
    for (std::size_t lines = 0; lines < chunkLines && end < product.size();
         ++lines) {
      const auto newline = product.find('\n', end);
      end = newline == std::string_view::npos ? product.size() : newline + 1;
    }
    const std::string chunk{product.substr(start, end - start)};
    auto run = invokeScoped(module, def,
                            {CellValue{chunk}, CellValue{std::int64_t{0}},
                             CellValue{static_cast<std::int64_t>(chunk.size())},
                             CellValue{std::string{}}});
    if (run.refusal != StageInvoke::Refusal::None)
      return std::unexpected(std::move(run));
    const auto text = run.result ? asString(*run.result) : std::nullopt;
    if (!text)
      return std::unexpected(
          StageInvoke{.refusal = StageInvoke::Refusal::SoftFail,
                      .detail  = std::string{def} + ": non-str result"});
    out += *text;
    start = end;
  }
  return out;
}

std::expected<std::string, StageInvoke>
StagedDriver::expandAll(std::string_view product, std::size_t chunkLines) {
  return runLineStage("std:compiler:expand", "expand_stream", product,
                      chunkLines);
}

std::expected<std::string, StageInvoke>
StagedDriver::resolveAll(std::string_view product, std::size_t chunkLines) {
  return runLineStage("std:compiler:resolve", "resolve_stream", product,
                      chunkLines);
}

namespace {

/// checker.vagent's packed-depth radix for a bracket token kind, with the
/// open/close sign; zero for every other kind.
std::int64_t bracketSlot(std::string_view kind) {
  if (kind == "OpenBrace") return 1;
  if (kind == "OpenParen") return 2;
  if (kind == "OpenBracket") return 3;
  if (kind == "CloseBrace") return -1;
  if (kind == "CloseParen") return -2;
  if (kind == "CloseBracket") return -3;
  return 0;
}

std::int64_t bracketRadix(std::int64_t slot) {
  switch (slot < 0 ? -slot : slot) {
  case 1:
    return 100000000;
  case 2:
    return 10000;
  default:
    return 1;
  }
}

} // namespace

std::expected<std::string, StageInvoke>
StagedDriver::checkAll(std::string_view product, std::size_t chunkLines) {
  constexpr std::string_view kResidue = "err\tunbalanced_depth\t";
  std::string out;
  std::int64_t depth = 0;
  std::size_t start  = 0;
  while (start < product.size()) {
    std::size_t end = start;
    for (std::size_t lines = 0; lines < chunkLines && end < product.size();
         ++lines) {
      const auto newline = product.find('\n', end);
      end = newline == std::string_view::npos ? product.size() : newline + 1;
    }
    const std::string chunk{product.substr(start, end - start)};
    const bool last = end >= product.size();
    auto run = invokeScoped("std:compiler:stream_checker", "check_stream",
                            {CellValue{chunk}, CellValue{std::int64_t{0}},
                             CellValue{static_cast<std::int64_t>(chunk.size())},
                             CellValue{std::string{}}, CellValue{depth}});
    if (run.refusal != StageInvoke::Refusal::None)
      return std::unexpected(std::move(run));
    auto text = run.result ? asString(*run.result) : std::nullopt;
    if (!text)
      return std::unexpected(
          StageInvoke{.refusal = StageInvoke::Refusal::SoftFail,
                      .detail  = "check_stream: non-str result"});
    if (!last) {
      const auto residue = text->rfind(kResidue);
      if (residue != std::string::npos &&
          (residue == 0 || (*text)[residue - 1] == '\n'))
        text->erase(residue);
      std::string_view rest{chunk};
      while (!rest.empty()) {
        const auto newline = rest.find('\n');
        const auto line    = rest.substr(0, newline);
        rest = newline == std::string_view::npos ? std::string_view{}
                                                 : rest.substr(newline + 1);
        if (!line.starts_with("tok\t")) continue;
        const auto body = line.substr(4);
        const auto slot = bracketSlot(body.substr(0, body.find('\t')));
        if (slot == 0) continue;
        const auto radix = bracketRadix(slot);
        if (slot > 0)
          depth += radix;
        else if ((depth / radix) % 10000 != 0)
          depth -= radix;
      }
    }
    out += *text;
    start = end;
  }
  return out;
}

namespace {

/// parser.vagent's classify_decl_kind, as the host-side mirror the cell
/// product needs; empty for keywords that are not decl.* nodes.
std::string_view declKindTag(std::string_view keyword) {
  static constexpr std::pair<std::string_view, std::string_view> kTags[] = {
      {"agent", "decl.agent"},
      {"event", "decl.event"},
      {"record", "decl.record"},
      {"goal", "decl.goal"},
      {"plan", "decl.plan"},
      {"believe", "decl.belief"},
      {"def", "decl.fn"},
      {"effect", "decl.fn"},
      {"answer", "decl.answer"},
      {"on", "decl.handler"},
      {"uses", "decl.uses"},
      {"install", "decl.install"},
      {"behavior", "decl.behavior"},
      {"skill", "decl.skill"},
      {"capacity", "decl.capacity"},
      {"predicate", "decl.predicate"},
      {"question", "decl.question"},
      {"var", "decl.field"},
  };
  for (const auto &[word, tag] : kTags)
    if (word == keyword) return tag;
  return {};
}

} // namespace

std::expected<CellRef, std::string>
StagedDriver::astProduct(std::string_view product) {
  auto &arena      = ctx_->arena;
  const auto &dims = ctx_->core.dims();
  const auto root  = arena.makeCell("program");

  struct Open {
    std::int64_t depth;
    CellRef node;
    std::optional<CellRef> lastChild;
  };
  std::vector<Open> stack;
  std::optional<CellRef> rootLast;
  const auto attach = [&](CellRef parent, std::optional<CellRef> &last,
                          CellRef child) {
    zigzag::expectWritten(
        !last ? arena.link(parent, dims.grab, zigzag::DimVector::POS, child)
              : arena.link(*last, dims.step, zigzag::DimVector::POS, child));
    last = child;
  };

  while (!product.empty()) {
    const auto newline = product.find('\n');
    const auto line    = product.substr(0, newline);
    product            = newline == std::string_view::npos ? std::string_view{}
                                                           : product.substr(newline + 1);
    if (!line.starts_with("decl\t")) continue;
    std::vector<std::string_view> fields;
    for (auto rest = line;;) {
      const auto tab = rest.find('\t');
      fields.push_back(rest.substr(0, tab));
      if (tab == std::string_view::npos) break;
      rest = rest.substr(tab + 1);
    }
    if (fields.size() < 4)
      return std::unexpected("astProduct: malformed decl record");
    const auto keyword   = fields[1];
    const auto name      = fields[2];
    std::int64_t depth   = 0;
    const auto [end, ec] = std::from_chars(
        fields[3].data(), fields[3].data() + fields[3].size(), depth);
    if (ec != std::errc{}) return std::unexpected("astProduct: bad depth");

    if (keyword == "module") {
      zigzag::expectWritten(arena.link(root, dims.name, zigzag::DimVector::POS,
                                       arena.makeCell(name)));
      continue;
    }
    const auto tag = keyword == "import" ? std::string_view{"import"}
                     : (keyword == "behavior" && depth > 0)
                         ? std::string_view{"decl.behavioruse"}
                         : declKindTag(keyword);
    if (tag.empty()) continue;
    // The parse product keeps an import's token boundaries ("std : zigzag
    // as zz", "std : goal ( tab , upto )"); the R1 import node carries
    // just the module path, so cut at the alias/selection and close up.
    std::string path{name};
    if (keyword == "import") {
      path = path.substr(0, std::min(path.find(" as "), path.find(" (")));
      std::erase(path, ' ');
    }
    const auto node = arena.makeCell(tag);
    zigzag::expectWritten(arena.link(node, dims.name, zigzag::DimVector::POS,
                                     arena.makeCell(path)));
    while (!stack.empty() && stack.back().depth >= depth) stack.pop_back();
    if (stack.empty())
      attach(root, rootLast, node);
    else
      attach(stack.back().node, stack.back().lastChild, node);
    stack.push_back({depth, node, std::nullopt});
  }
  return root;
}

namespace {

std::string serializeTokens(std::span<const LexToken> tokens) {
  std::string stream;
  for (const auto &token : tokens) {
    const bool newline = token.kind == "Newline";
    stream += token.kind + "\t" + (newline ? std::string{} : token.text) + "\n";
  }
  return stream;
}

std::size_t tokensForBytes(std::span<const LexToken> tokens,
                           std::int64_t bytes) {
  std::int64_t acc = 0;
  std::size_t idx  = 0;
  while (idx < tokens.size() && acc < bytes) {
    const auto &tok    = tokens[idx++];
    const bool newline = tok.kind == "Newline";
    acc += static_cast<std::int64_t>(tok.kind.size() + 1 +
                                     (newline ? 0 : tok.text.size()) + 1);
  }
  return idx;
}

void skipLayout(std::span<const LexToken> tokens, std::size_t &i) {
  while (i < tokens.size() &&
         (tokens[i].kind == "Newline" || tokens[i].kind == "Semicolon"))
    ++i;
}

void skipBalanced(std::span<const LexToken> tokens, std::size_t &i,
                  std::string_view openKind, std::string_view closeKind) {
  std::size_t depth = 0;
  while (i < tokens.size()) {
    if (tokens[i].kind == openKind) {
      ++depth;
      ++i;
    } else if (tokens[i].kind == closeKind) {
      if (depth > 0) --depth;
      ++i;
      if (depth == 0) break;
    } else {
      ++i;
    }
  }
}

void skipToLineEnd(std::span<const LexToken> tokens, std::size_t &i) {
  int paren   = 0;
  int bracket = 0;
  int brace   = 0;
  while (i < tokens.size()) {
    const auto &k = tokens[i].kind;
    if (paren == 0 && bracket == 0 && brace == 0 &&
        (k == "Newline" || k == "Semicolon" || k == "CloseBrace"))
      break;
    if (k == "OpenParen")
      ++paren;
    else if (k == "CloseParen" && paren > 0)
      --paren;
    else if (k == "OpenBracket")
      ++bracket;
    else if (k == "CloseBracket" && bracket > 0)
      --bracket;
    else if (k == "OpenBrace")
      ++brace;
    else if (k == "CloseBrace" && brace > 0)
      --brace;
    ++i;
  }
}

bool isMemberDeclHead(std::string_view kw) {
  return kw == "var" || kw == "def" || kw == "effect" || kw == "answer" ||
         kw == "on" || kw == "uses" || kw == "install" || kw == "behavior" ||
         kw == "believe" || kw == "goal" || kw == "plan";
}

bool isAstVarsSlot(std::string_view key) {
  return key == "initializer" || key == "guard" || key == "deadline" ||
         key == "recovery" || key == "scope" || key == "recipients" ||
         key == "trigger" || key == "goalPattern";
}

struct R1NodeSnapshot {
  std::string text;
  std::optional<std::string> name;
  std::optional<std::string> values;
  struct VarEntry {
    std::string key;
    std::optional<std::string> scalarText;
    std::unique_ptr<R1NodeSnapshot> subtree;
  };
  std::vector<VarEntry> vars;
  std::vector<R1NodeSnapshot> children;
};

R1NodeSnapshot snapshotR1(const zigzag::ArenaManifold &arena,
                          const zigzag::vortex::VortexCore &core,
                          CellRef root) {
  const auto &dims = core.dims();
  R1NodeSnapshot out;
  out.text = arena.textOf(root);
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
      if (isAstVarsSlot(entry.key))
        entry.subtree =
            std::make_unique<R1NodeSnapshot>(snapshotR1(arena, core, *rv));
      else
        entry.scalarText = arena.textOf(*rv);
    }
    out.vars.push_back(std::move(entry));
  }
  for (auto kid = arena.linked(root, dims.grab, DimVector::POS); kid;
       kid      = arena.linked(*kid, dims.step, DimVector::POS))
    out.children.push_back(snapshotR1(arena, core, *kid));
  return out;
}

CellRef materializeR1(zigzag::ArenaManifold &arena,
                      const zigzag::vortex::VortexCore &core,
                      const R1NodeSnapshot &snap) {
  const auto &dims   = core.dims();
  const CellRef node = arena.makeCell(snap.text);
  if (snap.name)
    zigzag::expectWritten(arena.link(node, dims.name, DimVector::POS,
                                     arena.makeCell(*snap.name)));
  if (snap.values)
    zigzag::expectWritten(arena.link(node, dims.values, DimVector::POS,
                                     arena.makeCell(*snap.values)));
  CellRef varTail = node;
  for (const auto &entry : snap.vars) {
    const CellRef rec = arena.makeCell(entry.key);
    zigzag::expectWritten(arena.link(
        varTail, *core.findDimension(kRecordKeyDimName), DimVector::POS, rec));
    if (entry.subtree) {
      const CellRef sub = materializeR1(arena, core, *entry.subtree);
      zigzag::expectWritten(arena.link(rec, dims.values, DimVector::POS, sub));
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

std::expected<std::pair<std::int64_t, CellRef>, std::string>
StagedDriver::runExprParseStage(std::string_view def,
                                std::span<const LexToken> tokens,
                                std::uint64_t maxCycles,
                                bool requireFullConsume,
                                std::string_view contextLabel) {
  auto &arena      = ctx_->arena;
  const auto &dims = ctx_->core.dims();

  // Ensure exprparse's MetaRuntime is minted before opening an arena mark.
  if (const auto index = moduleIndex("std:compiler:exprparse");
      index != modules_.size())
    (void)metaFor(index);

  // Every token serializes, Newline included: the stage's nl flag needs
  // the records to mirror Parser::significantNewlines_, and blocks make
  // newlines significant. Newline lines carry an empty text field — the
  // same "Newline\t\n" convention parseAll and the lexer's own lex_from
  // use (the LexToken's "\n" text would double the record's terminator).
  const std::string stream = serializeTokens(tokens);

  // Run exprparse inside an arena mark, snapshot the compact R1 tree out,
  // release the mark to reclaim the parser's thousands of string/frame
  // temporaries, and re-materialize just the live R1 cells.
  zigzag::ArenaSavepoint scope{arena};

  const auto run =
      invoke("std:compiler:exprparse", def, {CellValue{stream}}, maxCycles);
  if (run.refusal != StageInvoke::Refusal::None)
    return std::unexpected(std::format("{}: {} refused ({}): {}", contextLabel,
                                       def, static_cast<int>(run.refusal),
                                       run.detail));
  if (!run.resultCell)
    return std::unexpected(
        std::format("{}: {}: no result cell", contextLabel, def));

  // (next position, subtree root): a Tuple's elements hold the position
  // as an int64 and the root as a cell reference.
  const auto elements = sequenceElements(run.resultCell);
  if (elements.size() != 2)
    return std::unexpected(
        std::format("{}: {} result is not a pair", contextLabel, def));
  const auto pos = arena.asInt64(elements[0]);
  // The root is a typed reference to the subtree; a position int64 is the
  // older encoding.
  std::optional<std::int64_t> root;
  if (const auto ref = arena.handleTarget(elements[1]))
    root = static_cast<std::int64_t>(*ref);
  else
    root = arena.asInt64(elements[1]);
  if (!pos || !root || *root == 0)
    return std::unexpected(
        std::format("{}: {} pair is malformed", contextLabel, def));
  if (requireFullConsume && *pos != static_cast<std::int64_t>(stream.size()))
    return std::unexpected(
        std::format("{}: {} stopped at {} of {} stream bytes", contextLabel,
                    def, *pos, stream.size()));
  const auto rootCell = static_cast<CellRef>(*root);
  if (!arena.contains(rootCell))
    return std::unexpected(
        std::format("{}: {} root is not a cell", contextLabel, def));

  // The stage reports a malformed construct as an "error" node instead of
  // backtracking; surface the first one in preorder (including AST subtrees
  // hanging off +d.vars records such as field initializers and match guards).
  std::vector<CellRef> pending{rootCell};
  while (!pending.empty()) {
    const auto node = pending.back();
    pending.pop_back();
    if (arena.textOf(node) == "error") {
      const auto what = arena.linked(node, dims.name, zigzag::DimVector::POS);
      const auto msg  = what ? arena.textOf(*what) : std::string{};
      return std::unexpected(std::format("{}: {}", contextLabel, msg));
    }
    const auto recordDim = ctx_->core.findDimension(kRecordKeyDimName);
    for (auto rec = recordDim
                        ? arena.linked(node, *recordDim, zigzag::DimVector::POS)
                        : std::nullopt;
         rec; rec = arena.linked(*rec, *recordDim, zigzag::DimVector::POS)) {
      if (!isAstVarsSlot(arena.textOf(*rec))) continue;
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

  const auto consumed = *pos;
  auto snapshot       = snapshotR1(arena, ctx_->core, rootCell);
  scope.rollback();
  const CellRef liveRoot = materializeR1(arena, ctx_->core, snapshot);
  return std::pair<std::int64_t, CellRef>{consumed, liveRoot};
}

std::expected<CellRef, std::string>
StagedDriver::exprCells(std::span<const LexToken> tokens,
                        std::uint64_t maxCycles) {
  auto res =
      runExprParseStage("parse_stage", tokens, maxCycles, true, "exprCells");
  if (!res) return std::unexpected(std::move(res.error()));
  return res->second;
}

std::expected<CellRef, std::string>
StagedDriver::programCells(std::string_view source,
                           std::uint64_t exprMaxCycles) {
  auto tokensRes = lexAll(source);
  if (!tokensRes)
    return std::unexpected(std::format(
        "programCells: lexAll failed ({}): {}",
        static_cast<int>(tokensRes.error().refusal), tokensRes.error().detail));
  const std::span<const LexToken> toks{*tokensRes};

  auto parsedRes = parseAll(toks);
  if (!parsedRes)
    return std::unexpected(std::format(
        "programCells: parseAll failed ({}): {}",
        static_cast<int>(parsedRes.error().refusal), parsedRes.error().detail));

  auto rootRes = astProduct(*parsedRes);
  if (!rootRes) return std::unexpected("programCells: " + rootRes.error());

  auto &arena        = ctx_->arena;
  const auto &dims   = ctx_->core.dims();
  const CellRef root = *rootRes;

  const auto transferPayload = [&](CellRef dstNode, CellRef srcNode) {
    const auto moveEdge = [&](zigzag::DimRef dim) {
      if (const auto target = arena.linked(srcNode, dim, DimVector::POS)) {
        zigzag::expectWritten(arena.unlink(srcNode, dim, DimVector::POS));
        if (arena.linked(dstNode, dim, DimVector::POS))
          zigzag::expectWritten(arena.unlink(dstNode, dim, DimVector::POS));
        zigzag::expectWritten(
            arena.link(dstNode, dim, DimVector::POS, *target));
      }
    };
    moveEdge(dims.values);
    moveEdge(recordKeyDim(ctx_->core));
    moveEdge(dims.grab);
  };

  const auto verifyParsedName =
      [&](CellRef parsedNode, std::string_view kind,
          std::string_view expectedName) -> std::expected<void, std::string> {
    const auto pName = arena.linked(parsedNode, dims.name, DimVector::POS);
    if (!pName || arena.textOf(*pName) != expectedName)
      return std::unexpected(std::format(
          "programCells: {} name mismatch: skeleton '{}' vs parsed '{}'", kind,
          expectedName, pName ? arena.textOf(*pName) : std::string{}));
    return {};
  };

  std::size_t tokIdx = 0;
  skipLayout(toks, tokIdx);
  if (arena.linked(root, dims.name, DimVector::POS) && tokIdx < toks.size() &&
      toks[tokIdx].text == "module") {
    skipToLineEnd(toks, tokIdx);
  }

  const std::function<std::expected<void, std::string>(CellRef)> populate =
      [&](CellRef node) -> std::expected<void, std::string> {
    const auto kind            = arena.textOf(node);
    const auto nameCell        = arena.linked(node, dims.name, DimVector::POS);
    const std::string declName = nameCell ? arena.textOf(*nameCell) : "";

    if (kind == "import") {
      skipLayout(toks, tokIdx);
      skipToLineEnd(toks, tokIdx);
      return {};
    }

    if (kind == "decl.event" || kind == "decl.record") {
      skipLayout(toks, tokIdx);
      const std::size_t start = tokIdx;
      std::size_t j           = start;
      // Advance past keyword + name, optional `extends Base`, and optional
      // `{...}`.
      if (j < toks.size()) ++j;
      skipLayout(toks, j);
      if (j < toks.size()) ++j;
      std::size_t end = j;
      skipLayout(toks, j);
      if (j < toks.size() && toks[j].text == "extends") {
        ++j;
        skipLayout(toks, j);
        if (j < toks.size()) ++j;
        end = j;
        skipLayout(toks, j);
      }
      if (j < toks.size() && toks[j].kind == "OpenBrace") {
        skipBalanced(toks, j, "OpenBrace", "CloseBrace");
        end = j;
      }
      auto parsed = runExprParseStage(
          "parse_fields_decl_stage", toks.subspan(start, end - start),
          exprMaxCycles, true,
          std::format("programCells({}:{})", kind, declName));
      if (!parsed) return std::unexpected(std::move(parsed.error()));
      if (auto ok = verifyParsedName(parsed->second, kind, declName); !ok)
        return std::unexpected(std::move(ok.error()));
      transferPayload(node, parsed->second);
      tokIdx = end;
      return {};
    }

    if (kind == "decl.agent" || kind == "decl.behavior" ||
        kind == "decl.skill" || kind == "decl.capacity") {
      skipLayout(toks, tokIdx);
      const bool isNative =
          tokIdx < toks.size() && toks[tokIdx].text == "native";
      int paren = 0;
      while (tokIdx < toks.size()) {
        const auto &k = toks[tokIdx].kind;
        if (paren == 0 && k == "OpenBrace") break;
        if (paren == 0 && isNative && k == "Newline") break;
        if (k == "OpenParen")
          ++paren;
        else if (k == "CloseParen" && paren > 0)
          --paren;
        ++tokIdx;
      }
      if (tokIdx < toks.size() && toks[tokIdx].kind == "OpenBrace") {
        ++tokIdx;
        std::vector<CellRef> members;
        for (auto child = arena.linked(node, dims.grab, DimVector::POS); child;
             child      = arena.linked(*child, dims.step, DimVector::POS))
          members.push_back(*child);
        for (const CellRef member : members) {
          if (auto res = populate(member); !res) return res;
        }
        skipLayout(toks, tokIdx);
        if (tokIdx < toks.size() && toks[tokIdx].kind == "CloseBrace") ++tokIdx;
      }
      return {};
    }

    if (kind == "decl.fn" || kind == "decl.answer") {
      skipLayout(toks, tokIdx);
      const std::size_t start = tokIdx;
      std::size_t j           = start;
      // Advance past optional `effect` / `preempts`, `def`/`answer`, name,
      // and balanced `(...)` parameter list, then capture through the body's
      // matching `}` (or stop at the end of a bodyless capacity signature).
      if (j < toks.size() && toks[j].text == "effect") {
        ++j;
        skipLayout(toks, j);
        if (j < toks.size() && toks[j].text == "preempts") {
          ++j;
          skipLayout(toks, j);
        }
      }
      if (j < toks.size()) ++j; // def / answer
      skipLayout(toks, j);
      if (j < toks.size()) ++j; // name
      skipLayout(toks, j);
      if (j < toks.size() && toks[j].kind == "OpenParen")
        skipBalanced(toks, j, "OpenParen", "CloseParen");

      int paren       = 0;
      int bracket     = 0;
      bool sawNewline = false;
      std::size_t end = j;
      while (j < toks.size()) {
        const auto &k = toks[j].kind;
        if (paren == 0 && bracket == 0) {
          if (k == "OpenBrace") {
            skipBalanced(toks, j, "OpenBrace", "CloseBrace");
            end = j;
            break;
          }
          if (k == "CloseBrace") {
            end = j;
            break;
          }
          if (k == "Newline") {
            sawNewline = true;
            ++j;
            continue;
          }
          if (sawNewline && k == "Keyword" && isMemberDeclHead(toks[j].text)) {
            end = j;
            break;
          }
        }
        if (k == "OpenParen")
          ++paren;
        else if (k == "CloseParen" && paren > 0)
          --paren;
        else if (k == "OpenBracket")
          ++bracket;
        else if (k == "CloseBracket" && bracket > 0)
          --bracket;
        ++j;
        end = j;
      }
      while (end > start && toks[end - 1].kind == "Newline") --end;

      auto parsed = runExprParseStage(
          "parse_def_stage", toks.subspan(start, end - start), exprMaxCycles,
          true, std::format("programCells({}:{})", kind, declName));
      if (!parsed) return std::unexpected(std::move(parsed.error()));
      if (auto ok = verifyParsedName(parsed->second, kind, declName); !ok)
        return std::unexpected(std::move(ok.error()));
      transferPayload(node, parsed->second);
      tokIdx = end;
      return {};
    }

    if (kind == "decl.field") {
      skipLayout(toks, tokIdx);
      const std::size_t start = tokIdx;
      if (start >= toks.size())
        return std::unexpected(
            "programCells: unexpected end of tokens in decl.field");
      std::size_t j  = start + 1;
      int paren      = 0;
      int bracket    = 0;
      int brace      = 0;
      bool sawAssign = false;
      while (j < toks.size()) {
        const auto &k = toks[j].kind;
        if (paren == 0 && bracket == 0 && brace == 0) {
          if (k == "CloseBrace") break;
          if (k == "Assign") sawAssign = true;
          if (sawAssign && k == "Keyword" && isMemberDeclHead(toks[j].text) &&
              toks[j - 1].kind != "Dot" &&
              (j + 1 >= toks.size() || toks[j + 1].kind != "Colon"))
            break;
        }
        if (k == "OpenParen")
          ++paren;
        else if (k == "CloseParen" && paren > 0)
          --paren;
        else if (k == "OpenBracket")
          ++bracket;
        else if (k == "CloseBracket" && bracket > 0)
          --bracket;
        else if (k == "OpenBrace")
          ++brace;
        else if (k == "CloseBrace" && brace > 0)
          --brace;
        ++j;
      }
      const auto slice = toks.subspan(start, j - start);
      auto parsed      = runExprParseStage(
          "parse_var_stage", slice, exprMaxCycles, false,
          std::format("programCells(decl.field:{})", declName));
      if (!parsed) return std::unexpected(std::move(parsed.error()));
      if (auto ok = verifyParsedName(parsed->second, kind, declName); !ok)
        return std::unexpected(std::move(ok.error()));
      transferPayload(node, parsed->second);
      tokIdx = start + tokensForBytes(slice, parsed->first);
      return {};
    }

    // Remaining declaration kinds keep their astProduct skeleton while
    // advancing the token cursor cleanly past their source span.
    skipLayout(toks, tokIdx);
    if (kind == "decl.handler" || kind == "decl.lifecycle" ||
        kind == "decl.plan") {
      int paren   = 0;
      int bracket = 0;
      while (tokIdx < toks.size()) {
        const auto &k = toks[tokIdx].kind;
        if (paren == 0 && bracket == 0 && k == "OpenBrace") {
          skipBalanced(toks, tokIdx, "OpenBrace", "CloseBrace");
          // Event record-pattern destructuring (`on Ev{x: ?v} [where ...] { ...
          // }`) has a braced pattern before the body block.
          if (kind == "decl.handler") {
            std::size_t peek = tokIdx;
            skipLayout(toks, peek);
            if (peek < toks.size() &&
                (toks[peek].kind == "OpenBrace" ||
                 toks[peek].kind == "OpenBracket" ||
                 toks[peek].text == "where" || toks[peek].text == "priority")) {
              tokIdx = peek;
              continue;
            }
          }
          break;
        }
        if (k == "OpenParen")
          ++paren;
        else if (k == "CloseParen" && paren > 0)
          --paren;
        else if (k == "OpenBracket")
          ++bracket;
        else if (k == "CloseBracket" && bracket > 0)
          --bracket;
        ++tokIdx;
      }
      return {};
    }
    if (kind == "decl.goal") {
      if (tokIdx < toks.size()) ++tokIdx; // goal
      skipLayout(toks, tokIdx);
      if (tokIdx < toks.size()) ++tokIdx; // name
      skipLayout(toks, tokIdx);
      if (tokIdx < toks.size() && toks[tokIdx].kind == "OpenParen")
        skipBalanced(toks, tokIdx, "OpenParen", "CloseParen");
      skipLayout(toks, tokIdx);
      if (tokIdx < toks.size()) ++tokIdx; // achieve/perform/maintain
      std::size_t peek = tokIdx;
      skipLayout(toks, peek);
      if (peek < toks.size() && toks[peek].kind == "OpenBrace") {
        tokIdx = peek;
        skipBalanced(toks, tokIdx, "OpenBrace", "CloseBrace");
      }
      return {};
    }
    skipToLineEnd(toks, tokIdx);
    return {};
  };

  std::vector<CellRef> topChildren;
  for (auto child = arena.linked(root, dims.grab, DimVector::POS); child;
       child      = arena.linked(*child, dims.step, DimVector::POS))
    topChildren.push_back(*child);
  for (const CellRef child : topChildren) {
    if (auto res = populate(child); !res)
      return std::unexpected(std::move(res.error()));
  }
  return root;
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
