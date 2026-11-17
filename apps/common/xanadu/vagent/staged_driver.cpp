#include "common/xanadu/vagent/staged_driver.hpp"

#include <charconv>
#include <format>

#include "common/xanadu/zigzag/dim_vector.hpp"

namespace xanadu::vagent {

using zigzag::CellRef;
using zigzag::DimVector;
using zigzag::noCell;
using zigzag::vortex::CellValue;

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
  const CellRef agent =
      modules_.empty() || modules_.front().image.agentCell == noCell
          ? ctx_->core.home()
          : modules_.front().image.agentCell;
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
      image.agentCell != noCell ? image.agentCell : ctx_->core.home();
  binds.ownModule = image.ownModule;
  slot.emplace(ctx_->core, ctx_->vm, std::move(binds));
  return slot;
}

StageInvoke StagedDriver::invoke(std::string_view module, std::string_view def,
                                 std::vector<CellValue> args) {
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
  if (mdims.entry == noCell ||
      !arena.linked(*head, mdims.entry, DimVector::POS).has_value())
    return StageInvoke{.refusal = StageInvoke::Refusal::SpineBody,
                       .detail =
                           std::format("{}:{} is spine-bodied", module, def)};

  const auto outcome = meta.runFragment(*head, args);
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
  // arena cells; a bare position-0 `none` stays noCell while an `Opt`
  // `none` surfaces its noneCell sentinel, matching what the fragment
  // actually produced.
  if (outcome.result) {
    if (const auto *i = std::get_if<std::int64_t>(&*outcome.result);
        i && *i != 0 && meta.resultIsRefTyped(*head))
      out.resultCell = static_cast<zigzag::CellRef>(*i);
  }
  return out;
}

StageInvoke StagedDriver::invokeScoped(std::string_view module,
                                       std::string_view def,
                                       std::vector<CellValue> args) {
  // The bind set refuses to mint under outstanding marks, so make sure the
  // module's runtime exists before the scope opens.
  if (const auto index = moduleIndex(module); index != modules_.size())
    (void)metaFor(index);
  // A host loop drives thousands of pure scalar defs and keeps only the
  // rendered result; rolling the arena back per call returns the args,
  // frame and temporaries instead of growing toward the cell limit.
  const auto scope = ctx_->arena.mark();
  auto result      = invoke(module, def, std::move(args));
  ctx_->arena.release(scope);
  return result;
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
  const std::string src{source};
  const std::int64_t len = static_cast<std::int64_t>(src.size());
  std::vector<LexToken> tokens;
  std::int64_t pos = 0;
  // One token per input byte is already absurd; the cap only guards
  // against a helper that ever returns a non-advancing token.
  const std::size_t maxSteps = static_cast<std::size_t>(len) * 4 + 16;
  for (std::size_t step = 0; step < maxSteps; ++step) {
    auto skip = invokeScoped(kModule, "skip_whitespace_and_comments",
                             {CellValue{src}, CellValue{pos}, CellValue{len}});
    if (skip.refusal != StageInvoke::Refusal::None)
      return std::unexpected(std::move(skip));
    const auto p = skip.result ? asInt64(*skip.result) : std::nullopt;
    if (!p)
      return std::unexpected(StageInvoke{
          .refusal = StageInvoke::Refusal::SoftFail,
          .detail  = "skip_whitespace_and_comments: non-int result"});
    if (*p >= len) break;

    auto kind = invokeScoped(kModule, "next_token_kind",
                             {CellValue{src}, CellValue{*p}, CellValue{len}});
    if (kind.refusal != StageInvoke::Refusal::None)
      return std::unexpected(std::move(kind));
    const auto kindText = kind.result ? asString(*kind.result) : std::nullopt;
    if (!kindText)
      return std::unexpected(
          StageInvoke{.refusal = StageInvoke::Refusal::SoftFail,
                      .detail  = "next_token_kind: non-str result"});

    auto text = invokeScoped(kModule, "next_token_text",
                             {CellValue{src}, CellValue{*p}, CellValue{len}});
    if (text.refusal != StageInvoke::Refusal::None)
      return std::unexpected(std::move(text));
    const auto tokenText = text.result ? asString(*text.result) : std::nullopt;
    if (!tokenText)
      return std::unexpected(
          StageInvoke{.refusal = StageInvoke::Refusal::SoftFail,
                      .detail  = "next_token_text: non-str result"});
    if (tokenText->empty())
      return std::unexpected(
          StageInvoke{.refusal = StageInvoke::Refusal::SoftFail,
                      .detail = "next_token_text: empty token cannot advance"});

    tokens.push_back(LexToken{.kind = *kindText, .text = *tokenText});
    pos = *p + static_cast<std::int64_t>(tokenText->size());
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
    auto run        = invokeScoped("std:compiler:checker", "check_stream",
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
    CellRef lastChild;
  };
  std::vector<Open> stack;
  CellRef rootLast  = zigzag::noCell;
  const auto attach = [&](CellRef parent, CellRef &last, CellRef child) {
    zigzag::expectWritten(
        last == zigzag::noCell
            ? arena.link(parent, dims.grab, zigzag::DimVector::POS, child)
            : arena.link(last, dims.step, zigzag::DimVector::POS, child));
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
    const auto tag =
        keyword == "import" ? std::string_view{"import"} : declKindTag(keyword);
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
    stack.push_back({depth, node, zigzag::noCell});
  }
  return root;
}

std::expected<CellRef, std::string>
StagedDriver::exprCells(std::span<const LexToken> tokens) {
  auto &arena      = ctx_->arena;
  const auto &dims = ctx_->core.dims();

  // Every token serializes, Newline included: the stage's nl flag needs
  // the records to mirror Parser::significantNewlines_, and blocks make
  // newlines significant. Newline lines carry an empty text field — the
  // same "Newline\t\n" convention parseAll and the lexer's own lex_from
  // use (the LexToken's "\n" text would double the record's terminator).
  std::string stream;
  for (const auto &token : tokens) {
    const bool newline = token.kind == "Newline";
    stream += token.kind + "\t" + (newline ? std::string{} : token.text) + "\n";
  }

  // invokeScoped's arena mark releases on return; the result is a
  // rendered string, so it survives the scope the way lexAll's token
  // text does.
  auto run = invokeScoped("std:compiler:exprparse", "parse_stage",
                          {CellValue{stream}});
  if (run.refusal != StageInvoke::Refusal::None)
    return std::unexpected(
        std::format("exprCells: parse_stage refused ({}): {}",
                    static_cast<int>(run.refusal), run.detail));
  const auto rendered = run.result ? asString(*run.result) : std::nullopt;
  if (!rendered)
    return std::unexpected("exprCells: parse_stage: non-str result");

  const auto sep = rendered->find('\x01');
  if (sep == std::string::npos)
    return std::unexpected("exprCells: parse_stage result has no \\u{1}");
  const std::string_view posText{rendered->data(), sep};
  std::string_view tree{rendered->data() + sep + 1, rendered->size() - sep - 1};
  std::int64_t pos = 0;
  const auto [posEnd, posEc] =
      std::from_chars(posText.data(), posText.data() + posText.size(), pos);
  if (posEc != std::errc{} || posEnd != posText.data() + posText.size())
    return std::unexpected("exprCells: parse_stage result has bad position");
  if (pos != static_cast<std::int64_t>(stream.size()))
    return std::unexpected(
        std::format("exprCells: parse_stage stopped at {} of {} stream bytes",
                    pos, stream.size()));

  struct Record {
    std::string_view kind;
    std::string_view text;
    std::int64_t nkids;
  };
  std::vector<Record> records;
  for (std::string_view rest = tree; !rest.empty();) {
    const auto newline = rest.find('\n');
    const auto line    = rest.substr(0, newline);
    rest               = newline == std::string_view::npos ? std::string_view{}
                                                           : rest.substr(newline + 1);
    if (line.empty()) continue;
    // kind is the first field, nkids the last; the text field may itself
    // carry tabs (a string literal's interior), so it is bounded by the
    // LAST tab rather than split on every one.
    const auto firstTab = line.find('\t');
    const auto lastTab  = line.rfind('\t');
    if (firstTab == std::string_view::npos || lastTab == firstTab)
      return std::unexpected("exprCells: malformed tree record");
    const auto kind = line.substr(0, firstTab);
    if (kind == "error")
      return std::unexpected(std::format(
          "exprCells: {}", line.substr(firstTab + 1, lastTab - firstTab - 1)));
    const auto countText           = line.substr(lastTab + 1);
    std::int64_t nkids             = 0;
    const auto [countEnd, countEc] = std::from_chars(
        countText.data(), countText.data() + countText.size(), nkids);
    if (countEc != std::errc{} ||
        countEnd != countText.data() + countText.size() || nkids < 0)
      return std::unexpected("exprCells: bad tree record child count");
    records.push_back(
        Record{.kind  = kind,
               .text  = line.substr(firstTab + 1, lastTab - firstTab - 1),
               .nkids = nkids});
  }

  // Preorder records rebuild the tree iteratively: each frame counts the
  // children its node still expects; a node's first child hangs on
  // +d.grab and later siblings chain off the previous child's +d.step —
  // the layout marshalAstToR1 writes for expr.children.
  struct Frame {
    CellRef node;
    CellRef lastChild;
    std::int64_t remaining;
  };
  std::vector<Frame> stack;
  CellRef root = zigzag::noCell;
  for (const auto &record : records) {
    while (!stack.empty() && stack.back().remaining == 0) stack.pop_back();
    const auto node = arena.makeCell(record.kind);
    zigzag::expectWritten(arena.link(node, dims.name, zigzag::DimVector::POS,
                                     arena.makeCell(record.text)));
    if (stack.empty()) {
      if (root != zigzag::noCell)
        return std::unexpected(
            "exprCells: record stream has more than one root");
      root = node;
    } else {
      auto &top = stack.back();
      zigzag::expectWritten(
          top.lastChild == zigzag::noCell
              ? arena.link(top.node, dims.grab, zigzag::DimVector::POS, node)
              : arena.link(top.lastChild, dims.step, zigzag::DimVector::POS,
                           node));
      top.lastChild = node;
      --top.remaining;
    }
    if (record.nkids > 0)
      stack.push_back(Frame{.node      = node,
                            .lastChild = zigzag::noCell,
                            .remaining = record.nkids});
  }
  while (!stack.empty() && stack.back().remaining == 0) stack.pop_back();
  if (!stack.empty())
    return std::unexpected("exprCells: tree record claims missing children");
  if (root == zigzag::noCell)
    return std::unexpected("exprCells: empty tree record stream");
  return root;
}

std::vector<CellRef> StagedDriver::sequenceElements(CellRef head) const {
  std::vector<CellRef> elements;
  if (head == zigzag::noCell || !ctx_->arena.contains(head)) return elements;
  auto &arena = ctx_->arena;
  auto &dims  = ctx_->core.dims();
  // The same two rank shapes VortexStdLib::rankElements normalizes:
  //   * materialize() sequence literals hang a container head off the
  //     first element — head -grab→ e0 then e0 -step→ e1… — so the head
  //     itself is not an element.
  //   * stdlib chain lists (createList/#RANGE_LIST/#MAP_KEYS/pushBack)
  //     head the chain themselves — head IS e0 -step→ e1… — with no
  //     container and no grab.
  // Elements come back as cells so a nested collection keeps its head
  // identity; the canonical empty list carries neither shape.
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

std::vector<MapEntry> StagedDriver::mapEntries(CellRef mapRoot) const {
  std::vector<MapEntry> entries;
  if (mapRoot == zigzag::noCell || !ctx_->arena.contains(mapRoot))
    return entries;
  auto &arena = ctx_->arena;
  auto &dims  = ctx_->core.dims();
  // std:map's AVL keeps every key node on mapRoot's +d.step rank in
  // sorted order — the walk mapKeys/mapLen already take — with +d.grab
  // naming only the tree root and rotations never touching the chain.
  // Each node renders as its key; its value hangs off +d.values.
  for (const CellRef node : zigzag::rankAfter(arena, mapRoot, dims.step)) {
    const auto value = arena.linked(node, dims.values, DimVector::POS);
    entries.push_back(MapEntry{.key = node, .value = value.value_or(noCell)});
  }
  return entries;
}

} // namespace xanadu::vagent
