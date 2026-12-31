#pragma once

// Structural read of a `sig` record's text field — the signature
// .vagent's sig_scan joins from surface token texts with single
// spaces. Three shapes occur in practice:
//
//   * `( x : Int , y : Opt < Cell > ) : Bool` — a def/effect/answer
//     parameter list plus optional return type (SigShape::Params);
//   * `: Int` — a var/field type annotation (SigShape::Type);
//   * `implements I , J` / `uses Foo , Bar` — agent/skill member
//     name lists (SigShape::Names).
//
// Everything else — `as a where p` handler tails, mixed
// `implements … uses …` text, empty signatures — parses as
// SigShape::Other with the raw text preserved in `text`.
//
// Type/name payloads keep the assembler's space-joined spelling
// (`Opt < Cell >`), except that ` : ` inside a name group collapses
// back to `:` so qualified paths (`std : meta`) read as `std:meta`.

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace xanadu::vagent {

enum class SigShape : std::uint8_t { Params, Type, Names, Other };

/// One `( name : Type )` pair from a Params signature. `type` is the
/// space-joined surface spelling of the type tokens.
struct ManifestParam {
  std::string name;
  std::string type;
};

struct ParsedSignature {
  SigShape shape{SigShape::Other};
  /// Params shape: the `( … )` contents, in order.
  std::vector<ManifestParam> params;
  /// Params shape: the text after the closing `)`'s `:` — "" when the
  /// signature has no return annotation. Type shape: the annotation
  /// itself. Names shape: unused.
  std::string type;
  /// Names shape: the clause keyword as written (`implements`, `uses`).
  std::string keyword;
  /// Names shape: the comma-separated name groups, ` : ` collapsed to
  /// `:` for qualified paths.
  std::vector<std::string> names;
  /// The signature text verbatim, for Other passthrough and audit.
  std::string text;
};

namespace detail {

/// Space-split the signature text into token views. The assembler
/// joins token texts with single spaces, so every surface token —
/// `(`, `)`, `:`, `,`, `<`, `>`, identifiers, literals — is one element.
[[nodiscard]] inline std::vector<std::string_view>
sigTokens(std::string_view text) {
  std::vector<std::string_view> out;
  std::size_t pos = 0;
  while (pos < text.size()) {
    while (pos < text.size() && text[pos] == ' ') ++pos;
    if (pos >= text.size()) break;
    const auto end = text.find(' ', pos);
    out.push_back(text.substr(pos, end == std::string_view::npos
                                       ? std::string_view::npos
                                       : end - pos));
    pos = end == std::string_view::npos ? text.size() : end + 1;
  }
  return out;
}

/// Rejoin token views with single spaces — the inverse of sigTokens.
[[nodiscard]] inline std::string
joinTokens(const std::vector<std::string_view> &tokens, std::size_t first,
           std::size_t last) {
  std::string out;
  for (std::size_t i = first; i < last && i < tokens.size(); ++i) {
    if (!out.empty()) out += ' ';
    out += tokens[i];
  }
  return out;
}

/// Comma-split a token range at bracket depth zero. `(`, `[`, `<`
/// push; their closers pop — inside a signature `<`/`>` are generic
/// brackets (`Opt < Cell >`), never comparisons. Returns [start,end)
/// index pairs into `tokens`.
[[nodiscard]] inline std::vector<std::pair<std::size_t, std::size_t>>
splitTopLevel(const std::vector<std::string_view> &tokens, std::size_t first,
              std::size_t last) {
  std::vector<std::pair<std::size_t, std::size_t>> groups;
  int depth         = 0;
  std::size_t start = first;
  for (std::size_t i = first; i < last; ++i) {
    const auto t = tokens[i];
    if (t == "(" || t == "[" || t == "<") {
      ++depth;
    } else if (t == ")" || t == "]" || t == ">") {
      if (depth > 0) --depth;
    } else if (t == "," && depth == 0) {
      groups.emplace_back(start, i);
      start = i + 1;
    }
  }
  groups.emplace_back(start, last);
  return groups;
}

/// Collapse ` : ` sequences inside a joined name back to `:` — the
/// space-join turns `std:meta` into `std : meta`, and name lists want
/// the qualified spelling back.
[[nodiscard]] inline std::string collapseColons(std::string text) {
  std::string out;
  out.reserve(text.size());
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (text[i] == ' ' && i + 1 < text.size() && text[i + 1] == ':' &&
        (out.empty() || out.back() != ' ') && i + 2 < text.size() &&
        text[i + 2] == ' ') {
      out += ':';
      i += 2; // skip ": " — the ':' itself is next
      // Actually emit ':' then continue past ' :'  + following space
      // handled below — simpler: replace " : " with ":".
    } else {
      out += text[i];
    }
  }
  return out;
}

} // namespace detail

/// Parse a `sig` record's text field into its structural shape.
[[nodiscard]] inline ParsedSignature parseSignatureText(std::string_view text) {
  ParsedSignature out;
  out.text          = std::string{text};
  const auto tokens = detail::sigTokens(text);
  if (tokens.empty()) return out;

  if (tokens.front() == "(") {
    // Params shape: find the matching close paren — generics inside
    // types use <>, so only () depth matters here.
    int depth         = 0;
    std::size_t close = tokens.size();
    for (std::size_t i = 0; i < tokens.size(); ++i) {
      if (tokens[i] == "(") ++depth;
      if (tokens[i] == ")") {
        --depth;
        if (depth == 0) {
          close = i;
          break;
        }
      }
    }
    if (close == tokens.size()) return out; // unbalanced — Other
    const auto groups = detail::splitTopLevel(tokens, 1, close);
    for (const auto &[first, last] : groups) {
      if (first >= last) continue; // trailing comma tolerance
      if (last - first < 3 || tokens[first + 1] != ":") {
        out.params.clear();
        return out; // malformed param — Other, nothing half-parsed
      }
      out.params.push_back(
          ManifestParam{.name = std::string{tokens[first]},
                        .type = detail::joinTokens(tokens, first + 2, last)});
    }
    out.shape = SigShape::Params;
    // Optional `: ReturnType` after the close paren.
    if (close + 1 < tokens.size()) {
      if (tokens[close + 1] != ":") {
        out.shape = SigShape::Other;
        out.params.clear();
        out.type.clear();
        return out;
      }
      out.type = detail::joinTokens(tokens, close + 2, tokens.size());
    }
    return out;
  }

  if (tokens.front() == ":") {
    out.shape = SigShape::Type;
    out.type  = detail::joinTokens(tokens, 1, tokens.size());
    return out;
  }

  if (tokens.front() == "implements" || tokens.front() == "uses") {
    out.shape         = SigShape::Names;
    out.keyword       = std::string{tokens.front()};
    const auto groups = detail::splitTopLevel(tokens, 1, tokens.size());
    for (const auto &[first, last] : groups) {
      if (first >= last) continue;
      out.names.push_back(
          detail::collapseColons(detail::joinTokens(tokens, first, last)));
    }
    if (out.names.empty()) {
      out.shape = SigShape::Other;
      out.keyword.clear();
    }
    return out;
  }

  return out;
}

} // namespace xanadu::vagent
