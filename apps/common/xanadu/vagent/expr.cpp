#include "common/xanadu/vagent/expr.hpp"

#include <optional>
#include <string>
#include <system_error>

namespace xanadu::vagent {

namespace {

// Field slicing duplicated from manifest.cpp's helpers — this module
// stays self-contained like the other manifest readers.
std::string_view boundedField(std::string_view line, std::size_t index) {
  std::size_t start = 0;
  for (std::size_t i = 0; i < index; ++i) {
    const auto tab = line.find('\t', start);
    if (tab == std::string_view::npos) return {};
    start = tab + 1;
  }
  const auto tab = line.find('\t', start);
  return line.substr(start, tab == std::string_view::npos
                                ? std::string_view::npos
                                : tab - start);
}

std::string_view restFrom(std::string_view line, std::size_t index) {
  std::size_t start = 0;
  for (std::size_t i = 0; i < index; ++i) {
    const auto tab = line.find('\t', start);
    if (tab == std::string_view::npos) return {};
    start = tab + 1;
  }
  return line.substr(start);
}

// The §8.4 precedence table, adapted to the extent vocabulary: op
// records arrive as their canonical #NAME, word operators as Keyword
// toks, and the doubled-char operators the real lexer produces as
// token kinds are rebuilt as pairs (??, .., &&, ||).
struct BinOp {
  int prec;
  bool rightAssoc;
  bool nonAssoc;
  std::size_t width; // tokens consumed (2 for the rebuilt pairs)
  std::string_view name;
};

bool isCmpOp(std::string_view kind) {
  return kind == "#EQ" || kind == "#NEQ" || kind == "#LT" || kind == "#LTE" ||
         kind == "#GT" || kind == "#GTE";
}

// Binary operator at the cursor, or nullopt. Pairs are checked before
// their single-char halves so `??`/`..`/`&&`/`||` win over `?`/`.`/`&`/`|`.
std::optional<BinOp> binOpAt(std::span<const ExprToken> t, std::size_t pos) {
  if (pos >= t.size()) return std::nullopt;
  const auto &tok = t[pos];
  const auto k    = tok.kind;
  const auto txt  = tok.text;

  if (pos + 1 < t.size()) {
    const auto &n = t[pos + 1];
    if (k == "Scan" && n.kind == "Scan") return BinOp{5, false, true, 2, "??"};
    if (k == "Dot" && n.kind == "Dot") return BinOp{9, false, true, 2, ".."};
    // `&&`/`||` are not operators in the reference grammar — the lexer
    // has no combined kinds and `&`/`|` can't start an operand, so the
    // pairs surface as a parse failure rather than a rebuild.
  }

  if (!k.empty() && k[0] == '#') {
    if (isCmpOp(k)) return BinOp{8, false, true, 1, k};
    if (k == "#ADD" || k == "#SUB") return BinOp{10, false, false, 1, k};
    if (k == "#MUL" || k == "#DIV" || k == "#MOD" || k == "#DIVMOD")
      return BinOp{11, false, false, 1, k};
    return std::nullopt; // #NEG is prefix-only; unknown # ops stop the climb
  }

  if (k == "Assign" || k == "RevAssign") return BinOp{1, true, false, 1, txt};
  if (k == "Scan") return BinOp{2, false, true, 1, "?"};
  if (k == "Alternation") return BinOp{3, false, false, 1, "|"};
  if (k == "Ampersand") return BinOp{4, false, false, 1, "&"};
  if (k == "Keyword") {
    if (txt == "or") return BinOp{6, false, false, 1, "or"};
    if (txt == "and") return BinOp{7, false, false, 1, "and"};
    if (txt == "to" || txt == "by") return BinOp{9, false, true, 1, txt};
  }
  return std::nullopt;
}

struct Parser {
  std::span<const ExprToken> t;
  std::size_t pos = 0;
  std::vector<ManifestExpr> values;
  bool failed = false; // nonassoc violation or unclosed delimiter

  const ExprToken *peek(std::size_t off = 0) const {
    return pos + off < t.size() ? &t[pos + off] : nullptr;
  }
  bool atEnd() const { return pos >= t.size(); }

  ManifestExpr other() {
    ManifestExpr e;
    e.kind = ManifestExprKind::Other;
    std::string raw;
    for (const auto &tok : t) {
      if (!raw.empty()) raw += ' ';
      raw += tok.text;
    }
    e.text = std::move(raw);
    pos    = t.size();
    return e;
  }

  // ---- postfix ------------------------------------------------------------

  // `.name` member access — `..` is the range operator, handled by the
  // binary loop, so a Dot followed by anything but a name ends postfix.
  bool atAccess() const {
    const auto *d = peek();
    if (!d || d->kind != "Dot") return false;
    const auto *m = peek(1);
    return m && (m->kind == "Identifier" || m->kind == "Keyword");
  }

  ManifestExpr parseRecordLit() {
    // At `{`: named `key: expr` fields to `}`, comma-separated.
    ++pos; // consume {
    ManifestExpr e;
    e.kind = ManifestExprKind::Record;
    while (!atEnd()) {
      const auto *k = peek();
      if (k->kind == "CloseBrace") {
        ++pos;
        return e;
      }
      if (k->kind != "Identifier" && k->kind != "Keyword" &&
          k->kind != "String" && k->kind != "Integer")
        return other();
      const std::string name{k->text};
      ++pos;
      const auto *colon = peek();
      if (!colon || colon->kind != "Colon") return other();
      ++pos;
      auto val = parseExpr(1);
      if (failed) return other();
      const auto idx = values.size();
      values.push_back(std::move(val));
      e.fields.push_back(ExprField{.name = std::move(name), .value = idx});
      const auto *sep = peek();
      if (sep && sep->kind == "Comma") {
        ++pos;
        continue;
      }
      if (sep && sep->kind == "CloseBrace") {
        ++pos;
        return e;
      }
      return other();
    }
    failed = true;
    return other();
  }

  ManifestExpr parseBracketLit() {
    // At `[`: comma-separated elements to `]`.
    ++pos; // consume [
    ManifestExpr e;
    e.kind = ManifestExprKind::List;
    if (const auto *c = peek(); c && c->kind == "CloseBracket") {
      ++pos;
      return e;
    }
    while (!atEnd()) {
      auto el = parseExpr(1);
      if (failed) return other();
      e.args.push_back(std::move(el));
      const auto *sep = peek();
      if (sep && sep->kind == "Comma") {
        ++pos;
        continue;
      }
      if (sep && sep->kind == "CloseBracket") {
        ++pos;
        return e;
      }
      return other();
    }
    failed = true;
    return other();
  }

  ManifestExpr parseCallArgs(ManifestExpr callee) {
    // At `(`: comma-separated args to `)`.
    ++pos; // consume (
    ManifestExpr e;
    e.kind = ManifestExprKind::Call;
    e.args.push_back(std::move(callee));
    if (const auto *c = peek(); c && c->kind == "CloseParen") {
      ++pos;
      return e;
    }
    while (!atEnd()) {
      auto a = parseExpr(1);
      if (failed) return other();
      e.args.push_back(std::move(a));
      const auto *sep = peek();
      if (sep && sep->kind == "Comma") {
        ++pos;
        continue;
      }
      if (sep && sep->kind == "CloseParen") {
        ++pos;
        return e;
      }
      return other();
    }
    failed = true;
    return other();
  }

  ManifestExpr parseIndex(ManifestExpr base) {
    // At `[`: one index expression to `]`.
    ++pos;
    auto idx = parseExpr(1);
    if (failed) return other();
    ManifestExpr e;
    e.kind = ManifestExprKind::Index;
    e.args.push_back(std::move(base));
    e.args.push_back(std::move(idx));
    const auto *c = peek();
    if (c && c->kind == "CloseBracket") {
      ++pos;
      return e;
    }
    failed = true;
    return other();
  }

  // `?.name` safe navigation — the staged lexer has no QuestionDot
  // kind, so `?.` arrives as Scan+Dot; `.name` can't start an operand,
  // so the triple is unambiguous against the `?` scan/unwrap operators.
  bool atSafeNav() const {
    const auto *q = peek();
    if (!q || q->kind != "Scan") return false;
    const auto *d = peek(1);
    if (!d || d->kind != "Dot") return false;
    const auto *m = peek(2);
    return m && (m->kind == "Identifier" || m->kind == "Keyword");
  }

  // parser.cpp's startsOperand over the extent vocabulary — decides
  // whether a postfix `?` is the soft unwrap or the infix scan op.
  bool startsOperandTok(const ExprToken &tok) const {
    const auto &k = tok.kind;
    if (k == "Identifier" || k == "CellsPath" || k == "OpenParen" ||
        k == "OpenBracket" || k == "OpenBrace" || k == "#NEG" || k == "Bang" ||
        k == "Star" || k == "Minus")
      return true;
    if (k == "Integer" || k == "Float" || k == "String" || k == "Duration" ||
        k == "MicroVersion")
      return true;
    if (k == "Keyword") {
      const auto &x = tok.text;
      return x == "true" || x == "false" || x == "none" || x == "if" ||
             x == "while" || x == "for" || x == "not" || x == "scan" ||
             x == "match" || x == "map" || x == "static" || x == "splice" ||
             x == "findall" || x == "believes" || x == "self";
    }
    return false;
  }

  void postfix(ManifestExpr &e) {
    for (;;) {
      const auto *tok = peek();
      if (!tok) return;
      if (atSafeNav()) {
        pos += 3; // Scan + Dot + name
        ManifestExpr a;
        a.kind = ManifestExprKind::SafeNav;
        a.text = std::string{t[pos - 1].text};
        a.args.push_back(std::move(e));
        e = std::move(a);
        continue;
      }
      if (tok->kind == "Scan") {
        // `expr?` soft unwrap — a following operand-start means the
        // infix `?` scan op instead (and `??` is the coalesce pair);
        // SafeNav's Scan+Dot was consumed above. End-of-extent counts
        // as a separator: `let y := x?` has nothing after the `?`.
        const auto *n = peek(1);
        const bool dotName =
            n && n->kind == "Dot" && peek(2) &&
            (peek(2)->kind == "Identifier" || peek(2)->kind == "Keyword");
        if ((!n || (n->kind != "Scan" && !dotName && !startsOperandTok(*n)))) {
          ++pos;
          ManifestExpr a;
          a.kind = ManifestExprKind::SoftUnwrap;
          a.args.push_back(std::move(e));
          e = std::move(a);
          continue;
        }
        return;
      }
      if (tok->kind == "Bang") {
        // Postfix hard unwrap `expr!` — prefix `!` is parsePrefix's.
        ++pos;
        ManifestExpr a;
        a.kind = ManifestExprKind::HardUnwrap;
        a.args.push_back(std::move(e));
        e = std::move(a);
        continue;
      }
      if (atAccess()) {
        pos += 2; // Dot + name
        ManifestExpr a;
        a.kind = ManifestExprKind::Access;
        a.text = std::string{t[pos - 1].text};
        a.args.push_back(std::move(e));
        e = std::move(a);
        continue;
      }
      if (tok->kind == "CellsPath") {
        // `expr cells"path"` — dimension-path navigation binds as
        // postfix like member access; the desugared path is the member.
        ManifestExpr a;
        a.kind = ManifestExprKind::Access;
        a.text = std::string{tok->text};
        a.args.push_back(std::move(e));
        e = std::move(a);
        ++pos;
        continue;
      }
      if (tok->kind == "OpenParen") {
        e = parseCallArgs(std::move(e));
        if (failed) return;
        continue;
      }
      if (tok->kind == "OpenBracket") {
        e = parseIndex(std::move(e));
        if (failed) return;
        continue;
      }
      if (tok->kind == "OpenBrace" && e.kind == ManifestExprKind::Ident) {
        // `Name{fields}` — record construction on an identifier; the
        // type name moves into text, fields carry the pairs.
        ManifestExpr rec = parseRecordLit();
        if (failed) {
          e = std::move(rec);
          return;
        }
        rec.text = e.text;
        e        = std::move(rec);
        continue;
      }
      return;
    }
  }

  // ---- prefix / primary ---------------------------------------------------

  bool atLiteralKind(std::string_view k) const {
    return k == "Integer" || k == "Float" || k == "String" || k == "Duration" ||
           k == "MicroVersion";
  }

  ManifestExpr parsePrimary() {
    const auto *tok = peek();
    if (!tok) {
      failed = true;
      return other();
    }
    const auto k = tok->kind;
    const auto x = tok->text;

    if (k == "CellsPath") {
      // Prefix `cells"…"` — a path literal, not a scalar value; its
      // anchor names the traversal subject.
      ++pos;
      ManifestExpr e;
      e.kind = ManifestExprKind::CellsPath;
      e.text = std::string{x};
      return e;
    }
    if (atLiteralKind(k)) {
      ++pos;
      ManifestExpr e;
      e.kind = ManifestExprKind::Literal;
      e.text = std::string{x};
      return e;
    }
    if (k == "Identifier") {
      ++pos;
      ManifestExpr e;
      e.kind = ManifestExprKind::Ident;
      e.text = std::string{x};
      return e;
    }
    if (k == "Keyword" && (x == "true" || x == "false" || x == "none")) {
      ++pos;
      ManifestExpr e;
      e.kind = ManifestExprKind::Literal;
      e.text = std::string{x};
      return e;
    }
    if (k == "Keyword" && x == "if") {
      // `if c then a [else b]` — arms are full expressions; `then`/`else`
      // Keywords can't appear inside them, so parseExpr(1) stops cleanly.
      ++pos;
      auto cond = parseExpr(1);
      if (failed) return other();
      const auto *thenKw = peek();
      if (!thenKw || thenKw->kind != "Keyword" || thenKw->text != "then") {
        failed = true;
        return other();
      }
      ++pos;
      auto thenE = parseExpr(1);
      if (failed) return other();
      ManifestExpr e;
      e.kind = ManifestExprKind::If;
      e.args.push_back(std::move(cond));
      e.args.push_back(std::move(thenE));
      const auto *elseKw = peek();
      if (elseKw && elseKw->kind == "Keyword" && elseKw->text == "else") {
        ++pos;
        auto elseE = parseExpr(1);
        if (failed) return other();
        e.args.push_back(std::move(elseE));
      }
      return e;
    }
    if (k == "OpenParen") {
      ++pos;
      // `()` — the Unit literal; checked before the operand parse
      // since `)` can't open an expression.
      if (const auto *u = peek(); u && u->kind == "CloseParen") {
        ++pos;
        ManifestExpr e;
        e.kind = ManifestExprKind::Unit;
        return e;
      }
      auto inner = parseExpr(1);
      if (failed) return other();
      // `(a, b, …)` / `(a,)` — the Tuple production. A lone `)` after
      // the first element stays the grouping form; `()` has no
      // operand and fails like any empty primary.
      if (const auto *c = peek(); c && c->kind == "Comma") {
        ManifestExpr e;
        e.kind = ManifestExprKind::Tuple;
        e.args.push_back(std::move(inner));
        while (!atEnd()) {
          const auto *sep = peek();
          if (sep && sep->kind == "Comma") {
            ++pos;
            if (const auto *tail = peek(); tail && tail->kind == "CloseParen") {
              ++pos;
              return e;
            }
            auto el = parseExpr(1);
            if (failed) return other();
            e.args.push_back(std::move(el));
            continue;
          }
          if (sep && sep->kind == "CloseParen") {
            ++pos;
            return e;
          }
          failed = true;
          return other();
        }
        failed = true;
        return other();
      }
      const auto *c = peek();
      if (c && c->kind == "CloseParen") {
        ++pos;
        return inner;
      }
      failed = true;
      return other();
    }
    if (k == "OpenBracket") return parseBracketLit();
    if (k == "OpenBrace") return parseRecordLit();
    // Statement/expression keywords and anything else can't open an
    // operand here — degrade the whole extent to Other.
    failed = true;
    return other();
  }

  // Prefix operators: #NEG (the emitter's disambiguated minus), `!`,
  // and `not` — whose operand minimum is 8 per the grammar's pinned
  // deviation (`not x == 2` parses `not (x == 2)`).
  ManifestExpr parsePrefix() {
    const auto *tok = peek();
    if (!tok) {
      failed = true;
      return other();
    }
    if (tok->kind == "#NEG" || tok->kind == "Bang") {
      const std::string opname{std::string{tok->kind == "#NEG" ? "#NEG" : "!"}};
      ++pos;
      auto operand = parseExpr(12); // tighter than every binary level
      if (failed) return other();
      ManifestExpr e;
      e.kind = ManifestExprKind::Unary;
      e.op   = std::move(opname);
      e.args.push_back(std::move(operand));
      postfix(e);
      return e;
    }
    if (tok->kind == "Keyword" && tok->text == "not") {
      ++pos;
      auto operand = parseExpr(8);
      if (failed) return other();
      ManifestExpr e;
      e.kind = ManifestExprKind::Unary;
      e.op   = "not";
      e.args.push_back(std::move(operand));
      postfix(e);
      return e;
    }
    auto e = parsePrimary();
    if (!failed) postfix(e);
    return e;
  }

  // ---- the climb ----------------------------------------------------------

  ManifestExpr parseExpr(int minPrec) {
    auto left = parsePrefix();
    if (failed) return left;
    for (;;) {
      const auto op = binOpAt(t, pos);
      if (!op || op->prec < minPrec) break;
      pos += op->width;
      // Left-assoc and nonassoc both climb at prec+1; only right-assoc
      // (Assign) re-enters at its own level.
      auto right = parseExpr(op->rightAssoc ? op->prec : op->prec + 1);
      if (failed) return left;
      if (op->nonAssoc) {
        // `to X by Y` is the one legal nonassoc chain — the range
        // production's optional step. Everything else at the same
        // level is a grammar refusal.
        const auto *by = peek();
        if (op->name == "to" && by && by->kind == "Keyword" &&
            by->text == "by") {
          ++pos;
          auto step = parseExpr(op->prec + 1);
          if (failed) return left;
          ManifestExpr e;
          e.kind = ManifestExprKind::Binary;
          e.op   = "to";
          e.args.push_back(std::move(left));
          e.args.push_back(std::move(right));
          e.args.push_back(std::move(step));
          left = std::move(e);
          continue;
        }
        const auto nxt = binOpAt(t, pos);
        if (nxt && nxt->prec == op->prec) {
          failed = true; // `a == b == c` — the grammar refuses this
          return other();
        }
      }
      ManifestExpr e;
      e.kind = ManifestExprKind::Binary;
      e.op   = std::string{op->name};
      e.args.push_back(std::move(left));
      e.args.push_back(std::move(right));
      left = std::move(e);
    }
    return left;
  }
};

} // namespace

std::vector<ExprToken> exprTokens(const StagedManifest &manifest,
                                  std::size_t lo, std::size_t hi) {
  std::vector<ExprToken> out;
  if (hi > manifest.lines.size()) hi = manifest.lines.size();
  for (std::size_t i = lo; i < hi; ++i) {
    const auto &line = manifest.lines[i];
    if (line.kind == ManifestKind::Tok) {
      out.push_back(ExprToken{.kind = boundedField(line.raw, 1),
                              .text = restFrom(line.raw, 2)});
    } else if (line.kind == ManifestKind::Op) {
      // op\t<ord>\t<#NAME>\t<surface> — the canonical name is field 2.
      out.push_back(ExprToken{.kind = boundedField(line.raw, 2),
                              .text = restFrom(line.raw, 3)});
    }
    // frag/sig/stmt/other records inside an extent can't be operands.
  }
  return out;
}

std::pair<std::size_t, std::size_t> stmtExtent(const StagedManifest &manifest,
                                               const ManifestStmt &stmt) {
  const auto begin = stmt.lineIndex + 1;
  int ebd          = 0; // expression-brace depth — record literals don't end it
  std::size_t end  = begin;
  while (end < manifest.lines.size()) {
    const auto &line = manifest.lines[end];
    if (line.owner != stmt.parent) break;
    if (line.kind != ManifestKind::Tok && line.kind != ManifestKind::Op) break;
    if (line.kind == ManifestKind::Tok) {
      const auto k = boundedField(line.raw, 1);
      if (k == "Newline") break;
      if (k == "OpenBrace") ++ebd;
      if (k == "CloseBrace") {
        if (ebd == 0) break; // the frag body's own close
        --ebd;
      }
    }
    ++end;
  }
  return {begin, end};
}

ExprParse parseExpression(std::span<const ExprToken> tokens) {
  // Statement syntax at the edges isn't expression material: a leading
  // `:=`/`=`/`<-` is the binding marker and a trailing `;` terminates
  // the statement — both sit outside the climbed region.
  std::size_t lo = 0, hi = tokens.size();
  if (lo < hi &&
      (tokens[lo].kind == "Assign" || tokens[lo].kind == "RevAssign"))
    ++lo;
  while (hi > lo && tokens[hi - 1].kind == "Semicolon") --hi;
  Parser p{.t = tokens.subspan(lo, hi - lo)};
  auto root = p.parseExpr(1);
  ExprParse out;
  if (p.failed || p.pos < p.t.size()) {
    // Trailing tokens or a structural failure — the extent doesn't
    // parse as one expression; preserve the region's raw text.
    out.root = p.other();
    return out;
  }
  out.root   = std::move(root);
  out.values = std::move(p.values);
  return out;
}

} // namespace xanadu::vagent
