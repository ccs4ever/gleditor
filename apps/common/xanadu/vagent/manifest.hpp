#pragma once

// The assembled-image reader: parses the FragmentAssembler's manifest
// text (`frag`/`sig`/`stmt`/`tok`/`op`/`image` records — the contract
// stdlib/fragment.vagent serializes) into typed records with fragment
// ownership already resolved.
//
// The `.vagent` assembler tracks parentage with a pending-ordinal +
// brace-flag stack threaded through frag_stream/frag_tok; this reader
// replays the same algorithm host-side so a consumer gets each record's
// enclosing fragment without re-deriving it: `frag` lines carry their
// parent, `sig` their declaring frag, `stmt` their enclosing frag, and
// every extent line (`tok`/`op`/pass-through) is tagged with the frag
// ordinal whose body brace encloses it — nullopt at top level.
//
// This is the C++ half of the manifest contract, upstream of
// build_fragment/validate/register materialization: the typed vectors
// index the structural records while `lines` keeps every record in
// stream order — the lossless spine a materializer replays to rebuild
// each fragment's token/op extent.

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace xanadu::vagent {

/// The record kinds the assembled image emits. Anything else — `err`,
/// leftover `decl`, unknown future records — parses as Other and
/// passes through `lines` untouched.
enum class ManifestKind : std::uint8_t { Frag, Sig, Stmt, Sym, Tok, Op, Other };

/// One manifest line in stream order. `owner` is the innermost open
/// decl-body frag ordinal at the line's position — for `frag` lines
/// that is the parent fragment, for extent records the fragment whose
/// braces enclose them.
struct ManifestLine {
  ManifestKind kind{ManifestKind::Other};
  std::optional<std::uint32_t> owner;
  std::string raw;
};

/// A `frag\t<ord>\t<canonical>\t<name>\t<parent>` record — one numbered
/// declaration in the image. `parent` is nullopt for the manifest's `-`
/// top-level marker.
struct ManifestFrag {
  std::uint32_t ordinal;
  std::string canonical;
  std::string name;
  std::optional<std::uint32_t> parent;
  /// Position of this record in `StagedManifest::lines` — extent
  /// lookups (stmt bodies, frag member streams) start here.
  std::size_t lineIndex = 0;
};

/// A `sig\t<kw>\t<name>\t<depth>\t<text>\t<owner>` record — a
/// declaration signature stamped with the frag ordinal of the decl it
/// documents. `owner` is nullopt for the `-` no-pending case.
struct ManifestSig {
  std::string keyword;
  std::string name;
  int depth;
  std::string text;
  std::optional<std::uint32_t> owner;
  std::size_t lineIndex = 0;
};

/// A `stmt\t<kw>\t<tag>\t<depth>\t<name>\t<parent>[\t<body>]` record —
/// a statement head with its enclosing frag and, when the extent was
/// non-empty, the lowered body text.
struct ManifestStmt {
  std::string keyword;
  std::string tag;
  std::string name;
  int depth;
  std::optional<std::uint32_t> parent;
  std::optional<std::string> body;
  std::size_t lineIndex = 0;
};

/// A `sym\t<name>\t<kw>\t<depth>` record — resolve.vagent's symbol
/// entry. `kw` is the surface keyword (`import`, `agent`, `def`, …);
/// for `import` the `name` field carries the space-joined decl text
/// ("std : zigzag as zz") that materializeFragment parses into
/// module aliases.
struct ManifestSym {
  std::string name;
  std::string keyword;
  int depth;
  std::optional<std::uint32_t> owner;
  std::size_t lineIndex = 0;
};

/// A record/event field recovered from a `decl.record`/`decl.event`
/// frag's extent — the `name: Type` pairs the flat tok stream carries
/// implicitly (`Identifier` + `Colon` + type tokens to `Comma`/
/// `Newline`). `type` keeps the space-joined token spelling, matching
/// signature.hpp's convention (`Opt < Cell >`). Derived by
/// recordFields — not a manifest record kind.
struct ManifestField {
  std::string name;
  std::string type;
  /// The record/event frag ordinal whose extent holds the field.
  std::uint32_t owner;
};

/// The parsed assembled image. `lines` is the ordered spine — every
/// record with its enclosing-frag owner — while the typed vectors index
/// the structural records for direct lookup.
struct StagedManifest {
  std::vector<ManifestFrag> frags;
  std::vector<ManifestSig> sigs;
  std::vector<ManifestStmt> stmts;
  std::vector<ManifestSym> syms;
  std::vector<ManifestLine> lines;
  /// The `image\t<count>` trailer's frag count; `hasImageTrailer` is
  /// false when the stream ended without one (truncated product).
  std::uint32_t fragCount{0};
  bool hasImageTrailer{false};
};

/// Parse an assembled manifest. Refuses (`std::unexpected`) only on
/// structurally unreadable required fields — a frag ordinal, a sig/stmt
/// depth, or the image count that fails integer parsing. Brace
/// imbalance and unknown records are tolerated the way frag_stream
/// tolerates them: stray closes clamp at depth 0 and unknown lines pass
/// through as Other.
[[nodiscard]] std::expected<StagedManifest, std::string>
parseStagedManifest(std::string_view image);

/// Recover record/event field declarations from the manifest's flat
/// tok stream — the interpretation half of the contract. For every
/// frag whose canonical kind is `decl.record` or `decl.event`, scans
/// the extent lines it owns for `Identifier` + `Colon` pairs and
/// collects the type tokens up to `Comma`/`Newline`/the frag's own
/// close. Member decls inside the body (frag/sig/stmt records) are not
/// fields and are skipped; a field name must be an `Identifier` tok —
/// keyword-named fields are a documented residual. Order follows
/// stream order.
[[nodiscard]] std::vector<ManifestField>
recordFields(const StagedManifest &manifest);

} // namespace xanadu::vagent
