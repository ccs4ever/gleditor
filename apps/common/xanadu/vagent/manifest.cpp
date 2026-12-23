#include "common/xanadu/vagent/manifest.hpp"

#include <charconv>
#include <system_error>
#include <unordered_map>

namespace xanadu::vagent {

namespace {

/// Offset just past the n-th tab (0 tabs → 0). A line with fewer than
/// n tabs yields line.size(), so `substr` reads the empty rest — the
/// same "absent trailing field" the .vagent `upto` scans produce.
[[nodiscard]] std::size_t pastTabs(std::string_view line,
                                   std::size_t tabs) noexcept {
  std::size_t pos = 0;
  for (std::size_t k = 0; k < tabs; ++k) {
    pos = line.find('\t', pos);
    if (pos == std::string_view::npos) return line.size();
    ++pos;
  }
  return pos;
}

/// Field `index` (0 = record kind) bounded by the next tab; the last
/// field runs to end-of-line. "" when the line ends before it.
[[nodiscard]] std::string_view boundedField(std::string_view line,
                                            std::size_t index) noexcept {
  const auto start = pastTabs(line, index);
  if (start >= line.size()) return {};
  const auto end = line.find('\t', start);
  return line.substr(start, end == std::string_view::npos
                                ? std::string_view::npos
                                : end - start);
}

/// Everything from field `index` to end-of-line — tabs preserved, for
/// the free-text tails (`tok`/`op` payloads, stmt bodies, sig text)
/// that may themselves contain tabs (string literals do).
[[nodiscard]] std::string_view restFrom(std::string_view line,
                                        std::size_t index) noexcept {
  return line.substr(pastTabs(line, index));
}

[[nodiscard]] std::optional<std::uint32_t> toOrdinal(std::string_view text) {
  std::uint32_t value  = 0;
  const auto *first    = text.data();
  const auto *last     = first + text.size();
  const auto [ptr, ec] = std::from_chars(first, last, value);
  if (ec != std::errc{} || ptr != last) return std::nullopt;
  return value;
}

[[nodiscard]] std::optional<int> toDepth(std::string_view text) {
  int value            = 0;
  const auto *first    = text.data();
  const auto *last     = first + text.size();
  const auto [ptr, ec] = std::from_chars(first, last, value);
  if (ec != std::errc{} || ptr != last) return std::nullopt;
  return value;
}

/// `-` is the manifest's top-level/no-pending marker; anything else is
/// an ordinal.
[[nodiscard]] std::optional<std::uint32_t> parseParent(std::string_view text) {
  if (text == "-") return std::nullopt;
  return toOrdinal(text);
}

/// `frag\t<ord>\t<canonical>\t<name>\t<parent>` — every field bounded;
/// parent is the last field so it runs to end-of-line.
[[nodiscard]] std::expected<ManifestFrag, std::string>
parseFrag(std::string_view line) {
  const auto ord = toOrdinal(boundedField(line, 1));
  if (!ord)
    return std::unexpected(std::string{"frag: bad ordinal in "} +
                           std::string{line});
  const auto parent = parseParent(boundedField(line, 4));
  if (boundedField(line, 4) != "-" && !parent)
    return std::unexpected(std::string{"frag: bad parent in "} +
                           std::string{line});
  return ManifestFrag{.ordinal   = *ord,
                      .canonical = std::string{boundedField(line, 2)},
                      .name      = std::string{boundedField(line, 3)},
                      .parent    = parent};
}

/// `sig\t<kw>\t<name>\t<depth>\t<text>\t<owner>` — the signature text
/// may itself contain tabs (a string literal inside it does), so the
/// owner is split off at the LAST tab of the remainder rather than by
/// field index.
[[nodiscard]] std::expected<ManifestSig, std::string>
parseSig(std::string_view line) {
  const auto depth = toDepth(boundedField(line, 3));
  if (!depth)
    return std::unexpected(std::string{"sig: bad depth in "} +
                           std::string{line});
  const auto rest  = restFrom(line, 4);
  const auto split = rest.rfind('\t');
  std::string_view text, ownerText;
  if (split == std::string_view::npos) {
    text = rest;
  } else {
    text      = rest.substr(0, split);
    ownerText = rest.substr(split + 1);
  }
  std::optional<std::uint32_t> owner;
  if (!ownerText.empty()) {
    owner = parseParent(ownerText);
    if (ownerText != "-" && !owner)
      return std::unexpected(std::string{"sig: bad owner in "} +
                             std::string{line});
  }
  return ManifestSig{.keyword = std::string{boundedField(line, 1)},
                     .name    = std::string{boundedField(line, 2)},
                     .depth   = *depth,
                     .text    = std::string{text},
                     .owner   = owner};
}

/// `sym\t<name>\t<kw>\t<depth>` — all four fields bounded; a missing
/// depth refuses like sig/stmt do.
std::expected<ManifestSym, std::string> parseSym(std::string_view line) {
  const auto depth = toDepth(boundedField(line, 3));
  if (!depth)
    return std::unexpected(std::string{"sym: bad depth in "} +
                           std::string{line});
  return ManifestSym{.name    = std::string{boundedField(line, 1)},
                     .keyword = std::string{boundedField(line, 2)},
                     .depth   = *depth};
}

/// `stmt\t<kw>\t<tag>\t<depth>\t<name>\t<parent>[\t<body>]` — name,
/// tag, keyword and depth are bounded fields; the remainder after the
/// name holds `parent` (bounded) plus an optional free-text body.
[[nodiscard]] std::expected<ManifestStmt, std::string>
parseStmt(std::string_view line) {
  const auto depth = toDepth(boundedField(line, 3));
  if (!depth)
    return std::unexpected(std::string{"stmt: bad depth in "} +
                           std::string{line});
  const auto rest = restFrom(line, 5);
  if (rest.empty()) {
    // A pre-assembly five-field stmt — no parent/body tail at all.
    return ManifestStmt{.keyword = std::string{boundedField(line, 1)},
                        .tag     = std::string{boundedField(line, 2)},
                        .name    = std::string{boundedField(line, 4)},
                        .depth   = *depth,
                        .parent  = std::nullopt,
                        .body    = std::nullopt};
  }
  const auto bodySplit = rest.find('\t');
  const auto parentText =
      bodySplit == std::string_view::npos ? rest : rest.substr(0, bodySplit);
  const auto parent = parseParent(parentText);
  if (parentText != "-" && !parent)
    return std::unexpected(std::string{"stmt: bad parent in "} +
                           std::string{line});
  return ManifestStmt{.keyword = std::string{boundedField(line, 1)},
                      .tag     = std::string{boundedField(line, 2)},
                      .name    = std::string{boundedField(line, 4)},
                      .depth   = *depth,
                      .parent  = parent,
                      .body    = bodySplit == std::string_view::npos
                                     ? std::nullopt
                                     : std::optional<std::string>{std::string{
                                        rest.substr(bodySplit + 1)}}};
}

} // namespace

std::expected<StagedManifest, std::string>
parseStagedManifest(std::string_view image) {
  StagedManifest out;
  // Replay frag_stream's parentage state: `pending` is the frag ordinal
  // a decl record leaves awaiting its body brace, `stack` the open
  // decl-body ordinals (back = innermost), `bd`/`bflags` the brace depth
  // and per-brace "was a decl body" flags that keep record literals
  // (`Seen{v:1}`) from corrupting the stack on their `}`.
  std::optional<std::uint32_t> pending;
  std::vector<std::uint32_t> stack;
  std::size_t bd = 0;
  std::string bflags;

  std::size_t pos = 0;
  while (pos < image.size()) {
    const auto nl   = image.find('\n', pos);
    const auto line = nl == std::string_view::npos
                          ? image.substr(pos)
                          : image.substr(pos, nl - pos);
    pos             = nl == std::string_view::npos ? image.size() + 1 : nl + 1;
    if (line.empty()) continue; // blank lines carry no record

    const auto kindText = boundedField(line, 0);
    const auto owner    = stack.empty()
                              ? std::nullopt
                              : std::optional<std::uint32_t>{stack.back()};

    if (kindText == "frag") {
      auto frag = parseFrag(line);
      if (!frag) return std::unexpected(std::move(frag.error()));
      pending         = frag->ordinal;
      frag->lineIndex = out.lines.size();
      out.frags.push_back(std::move(*frag));
      out.lines.push_back(ManifestLine{.kind  = ManifestKind::Frag,
                                       .owner = owner,
                                       .raw   = std::string{line}});
    } else if (kindText == "sig") {
      auto sig = parseSig(line);
      if (!sig) return std::unexpected(std::move(sig.error()));
      // pending is preserved: the signature sits between the decl
      // record and its body brace.
      sig->lineIndex = out.lines.size();
      out.sigs.push_back(std::move(*sig));
      out.lines.push_back(ManifestLine{
          .kind = ManifestKind::Sig, .owner = owner, .raw = std::string{line}});
    } else if (kindText == "sym") {
      auto sym = parseSym(line);
      if (!sym) return std::unexpected(std::move(sym.error()));
      // pending is preserved: like sig, the symbol record sits
      // between the decl record and its body brace.
      sym->owner     = owner;
      sym->lineIndex = out.lines.size();
      out.syms.push_back(std::move(*sym));
      out.lines.push_back(ManifestLine{
          .kind = ManifestKind::Sym, .owner = owner, .raw = std::string{line}});
    } else if (kindText == "stmt") {
      auto stmt = parseStmt(line);
      if (!stmt) return std::unexpected(std::move(stmt.error()));
      pending.reset();
      stmt->lineIndex = out.lines.size();
      out.stmts.push_back(std::move(*stmt));
      out.lines.push_back(ManifestLine{.kind  = ManifestKind::Stmt,
                                       .owner = owner,
                                       .raw   = std::string{line}});
    } else if (kindText == "tok") {
      const auto tokKind = boundedField(line, 1);
      if (tokKind == "OpenBrace") {
        if (pending) {
          stack.push_back(*pending);
          bflags += '1';
        } else {
          bflags += '0';
        }
        ++bd;
        pending.reset();
      } else if (tokKind == "CloseBrace") {
        if (bd > 0) {
          const char flag = bflags.empty() ? '0' : bflags.back();
          bflags.pop_back();
          if (flag == '1' && !stack.empty()) stack.pop_back();
          --bd;
        }
        pending.reset();
      } else if (tokKind != "Newline") {
        // Newline preserves pending — `agent A\n{` still links.
        pending.reset();
      }
      out.lines.push_back(ManifestLine{
          .kind = ManifestKind::Tok, .owner = owner, .raw = std::string{line}});
    } else if (kindText == "op") {
      pending.reset();
      out.lines.push_back(ManifestLine{
          .kind = ManifestKind::Op, .owner = owner, .raw = std::string{line}});
    } else {
      if (kindText == "image") {
        const auto count = toOrdinal(restFrom(line, 1));
        if (!count)
          return std::unexpected(std::string{"image: bad count in "} +
                                 std::string{line});
        out.fragCount       = *count;
        out.hasImageTrailer = true;
      }
      pending.reset();
      out.lines.push_back(ManifestLine{.kind  = ManifestKind::Other,
                                       .owner = owner,
                                       .raw   = std::string{line}});
    }
  }
  return out;
}

std::vector<ManifestField> recordFields(const StagedManifest &manifest) {
  // Only record/event frags hold field declarations; other bodies mix
  // statements and expressions where `name : type` isn't a field.
  std::unordered_map<std::uint32_t, bool> recordFrags;
  for (const auto &frag : manifest.frags)
    if (frag.canonical == "decl.record" || frag.canonical == "decl.event")
      recordFrags.emplace(frag.ordinal, true);
  if (recordFrags.empty()) return {};

  std::vector<ManifestField> out;
  const auto &lines = manifest.lines;
  for (std::size_t i = 0; i < lines.size(); ++i) {
    const auto &line = lines[i];
    if (line.kind != ManifestKind::Tok || !line.owner ||
        !recordFrags.contains(*line.owner))
      continue;
    if (boundedField(line.raw, 1) != "Identifier") continue;
    // The name's `:` may sit after Newline toks — skip them while
    // staying inside the same frag's extent.
    std::size_t j = i + 1;
    while (j < lines.size() && lines[j].owner == line.owner &&
           lines[j].kind == ManifestKind::Tok &&
           boundedField(lines[j].raw, 1) == "Newline")
      ++j;
    if (j >= lines.size() || lines[j].owner != line.owner ||
        lines[j].kind != ManifestKind::Tok ||
        boundedField(lines[j].raw, 1) != "Colon")
      continue;
    // Type extent: tok payload texts until a delimiter tok or the
    // frag boundary — Comma/Newline end a field, OpenBrace/CloseBrace
    // can't appear inside a type but bound the scan defensively.
    std::string type;
    std::size_t k = j + 1;
    for (; k < lines.size() && lines[k].owner == line.owner &&
           lines[k].kind == ManifestKind::Tok;
         ++k) {
      const auto kk = boundedField(lines[k].raw, 1);
      if (kk == "Comma" || kk == "Newline" || kk == "OpenBrace" ||
          kk == "CloseBrace")
        break;
      const auto text = restFrom(lines[k].raw, 2);
      if (!type.empty()) type += ' ';
      type += text;
    }
    out.push_back(ManifestField{.name  = std::string{restFrom(line.raw, 2)},
                                .type  = std::move(type),
                                .owner = *line.owner});
    i = k; // the delimiter at k can't start a field — resume past it
  }
  return out;
}

} // namespace xanadu::vagent
