#pragma once

#include "common/xanadu/vagent/manifest.hpp"

#include <cstddef>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace xanadu::vagent {

/// One lexed unit of an expression extent — the normalized view the
/// parser climbs over. `kind` is the tok kind (`Identifier`, `Integer`,
/// `Keyword`, `OpenParen`, …) or, for `op` records, the canonical
/// `#NAME` the emitter persisted (`#ADD`, `#NEG`, …); `text` is the
/// surface payload either way.
struct ExprToken {
  std::string_view kind;
  std::string_view text;
};

/// The expression tree the flat extent stream encodes. `op` carries
/// the canonical operator name for Unary/Binary (`#ADD`, `not`, `&`,
/// `to`, …); `text` carries the literal payload or identifier for
/// Literal/Ident/Access, the type name for `Name{…}` Record
/// construction (empty for a bare `{…}`), and the raw tail for Other.
/// Binary args are [left, right] — `to` ranges carry [from, to, step]
/// — Unary [operand], Call [callee, arg…], Index [base, index],
/// Access [base] with the member in `text`, List the elements, Record
/// the `fields` pairs.
enum class ManifestExprKind {
  Literal,
  Ident,
  Unary,
  Binary,
  Access,
  Call,
  Index,
  List,
  /// `(a, b, …)` — the Tuple production; lowers through the same
  /// rank-materialization as List (compiler.cpp's emitSequence arm).
  Tuple,
  /// `if c then a [else b]` — args are [cond, then, else?]; a missing
  /// else lowers as Unit like compiler.cpp's `copy(output, unit)` arm.
  If,
  /// `base?.field` — the staged lexer splits `?.` into Scan+Dot toks;
  /// `text` is the field name, args[0] the base. Lowers through the
  /// #OPT_IS_SOME/#OPT_UNWRAP gate like compiler.cpp's emitOptOp.
  SafeNav,
  /// `expr?` — postfix soft unwrap: some yields the payload, none
  /// emits #Fail and backtracks (compiler.cpp's SoftUnwrap arm).
  SoftUnwrap,
  /// `expr!` — postfix hard unwrap: #OPT_UNWRAP_HARD under an
  /// #OPT_IS_SOME precondition clause (compiler.cpp's HardUnwrap arm).
  HardUnwrap,
  /// `()` — the Unit literal. Its cell is never inspected (the checker
  /// types Unit positions as don't-care), so a fresh unwritten cell
  /// stands in for compiler.cpp's `cells_->unit` temporary.
  Unit,
  Record,
  /// A `cells"…"` literal in operand position — `text` is the raw path
  /// source `parseCellsPath` reads. Kept distinct from Literal: the
  /// path is navigation, not a value.
  CellsPath,
  Other,
};

/// A record literal's `name: expr` pair. `value` indexes into the
/// owning ExprParse's `values` table — indices survive the vector
/// growth that would invalidate pointers mid-parse.
struct ExprField {
  std::string name;
  std::size_t value;
};

struct ManifestExpr {
  ManifestExprKind kind = ManifestExprKind::Other;
  std::string op;
  std::string text;
  /// Call/Index/Access/Binary/Unary operands in evaluation order.
  std::vector<ManifestExpr> args;
  /// Record literal fields — meaningful only inside an ExprParse.
  std::vector<ExprField> fields;
};

/// A parsed expression plus the side-table Record field values index
/// into.
struct ExprParse {
  ManifestExpr root;
  std::vector<ManifestExpr> values;
};

/// Normalize manifest lines [lo, hi) into the token view — `tok`
/// records keep (kind, text), `op` records contribute their canonical
/// `#NAME` as kind. Other record kinds are skipped: an extent contains
/// only toks/ops by construction, and anything else can't be an
/// operand anyway.
[[nodiscard]] std::vector<ExprToken> exprTokens(const StagedManifest &manifest,
                                                std::size_t lo, std::size_t hi);

/// The line range a stmt record's expression extent covers: the
/// tok/op lines after the stmt head up to its terminating `Newline`,
/// a frag-closing `}` at expression-brace depth 0, or any non-tok/op
/// record — the same extent `frag_body` scans for the body text.
/// Requires ManifestStmt::lineIndex; returns an empty range when the
/// stmt has no extent lines.
[[nodiscard]] std::pair<std::size_t, std::size_t>
stmtExtent(const StagedManifest &manifest, const ManifestStmt &stmt);

/// Parse tokens as one expression following the §8.4 precedence
/// grammar: Assign(1,R) → Scan `?`(2) → `|`(3) → `&`(4) → `??`(5) →
/// `or`(6) → `and`(7) → comparisons(8) → `to`/`..`/`by`(9) →
/// additive `#ADD`/`#SUB`(10) → multiplicative(11), with `#NEG`/`!`/
/// `not` prefix and `.`/`()`/`[]`/`{fields}` postfix tighter still.
/// A leading `:=`/`=`/`<-` is consumed as the statement's binding
/// marker, not an operator. Lexer-level collapses the real grammar
/// gets from single tokens are rebuilt here: `??` is two `Scan` toks,
/// `..` two `Dot`s, `&&`/`||` doubled `Ampersand`/`Alternation`.
/// Constructs outside the scalar core (`if`/`match`/`for`/statement
/// keywords in operand position) degrade to ManifestExprKind::Other with the
/// remaining raw text preserved — the parse is total, never fails.
[[nodiscard]] ExprParse parseExpression(std::span<const ExprToken> tokens);

} // namespace xanadu::vagent
