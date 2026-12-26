#pragma once

// Shared Expr→cell marshal for the term-cell vocabulary every surface
// reads: belief banks, emit payloads, host-step terms and [Cell]-valued
// record literals. `decls.cpp` (host steps, holds patterns) and
// `compiler.cpp` (expression emit) marshal through the same functions so
// the term shape stays one: Vlog's (term_args.hpp) — functor on the cell,
// first argument on +d.grab, the rest on +d.step, a record's fields labelled
// on +d.name. A nested term keeps its own argument chain, so nesting needs no
// side marker.

#include <bit>
#include <charconv>
#include <cstdint>
#include <expected>
#include <format>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <variant>
#include <vector>

#include "common/xanadu/scalar.hpp"
#include "common/xanadu/vagent/ast.hpp"
#include "common/xanadu/vagent/pattern_vars.hpp"
#include "common/xanadu/vagent/term_args.hpp"
#include "common/xanadu/vagent/token.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/zigzag/arena_manifold.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/dim_vector.hpp"

namespace xanadu::vagent {

// The unqualified spellings records.hpp and the sibling vagent headers
// share — declared here so this header does not rely on include order.
using zigzag::CellRef;
using zigzag::DimVector;
using zigzag::Posward;
using zigzag::vortex::VortexCore;

/// The number an Integer or Float literal spells, as in `1_000`, `0x10` or
/// `2.5`, or its negative; none if it spells none in range.
[[nodiscard]] inline std::optional<zigzag::vortex::CellValue>
literalNumber(const Expr &expr) {
  const bool negative = expr.kind == ExprKind::Unary && expr.text == "-" &&
                        expr.children.size() == 1;
  const auto &number = negative ? *expr.children.front() : expr;
  auto digits        = number.text;
  std::erase(digits, '_');
  const auto read = [&](auto &value, const auto format) {
    const auto end  = digits.data() + digits.size();
    const auto done = std::from_chars(digits.data(), end, value, format);
    return done.ec == std::errc{} && done.ptr == end;
  };
  if (number.kind == ExprKind::Float) {
    double value{};
    if (!read(value, std::chars_format::general)) return std::nullopt;
    return zigzag::vortex::CellValue{negative ? -value : value};
  }
  if (number.kind != ExprKind::Integer) return std::nullopt;
  const bool hex = digits.starts_with("0x") || digits.starts_with("0X");
  digits.replace(0, hex ? 2 : 0, negative ? "-" : "");
  std::int64_t value{};
  if (!read(value, hex ? 16 : 10)) return std::nullopt;
  return zigzag::vortex::CellValue{value};
}

/// Why @p expr cannot be an argument that is made before the program runs.
[[nodiscard]] inline Diagnostic notLiteral(const Expr &expr) {
  return {DiagnosticCode::InvalidPosition,
          "an argument here must be a literal, not a computed value", expr.loc};
}

/// Resolves a bare identifier in term position to the arena cell holding
/// its runtime value — the spine frame's shared-cell channel (§5.2). A
/// `let` in an earlier +d.step segment exports name → that cell, so a
/// host-step arg like `emit Seen{v: x}` marshals `x` as the cell itself
/// and factValue/evalMetaArg read the value the declaring segment wrote.
/// Returning noCell leaves the name unresolved and the identifier keeps
/// the literal-term refusal every non-frame name gets.
using TermIdentResolver = std::function<CellRef(std::string_view)>;

/// The term cell for @p expr over already-marshalled @p values. Records label
/// each argument with its field; a record that names a field twice has no
/// meaning to match and is refused with the source location.
[[nodiscard]] inline std::expected<CellRef, Diagnostic>
termOf(VortexCore &core, const Expr &expr, std::span<const CellRef> values) {
  std::vector<zigzag::Argument> args;
  args.reserve(values.size());
  for (std::size_t i = 0; i < values.size(); ++i) {
    const bool labelled =
        expr.kind == ExprKind::Record && i < expr.names.size();
    args.push_back(zigzag::Argument{
        values[i], labelled ? std::optional<std::string_view>{expr.names[i]}
                            : std::nullopt});
  }
  auto vlog = core.vlog();
  if (auto term = vlog.makeRecord(expr.text, args)) return *term;
  return std::unexpected(Diagnostic{
      DiagnosticCode::InvalidPosition,
      std::format("record '{}' names a field twice", expr.text), expr.loc});
}

/// A Vlog term cell: functor name as content, arguments on +d.grab/+d.step.
/// V1 marshals ground terms only — LogicVariable patterns (forget's `?x`) go
/// through marshalPatternExpr instead. A Record literal `S{f: v, …}` is the
/// same term with each argument labelled by its field on +d.name — the shape
/// Find (`term.field`) and event-payload fields read. Literal children carry
/// dual channels: text for textOf plus the typed bits the bound-value readers
/// take.
[[nodiscard]] inline std::expected<CellRef, Diagnostic>
marshalTermExpr(zigzag::ArenaManifold &arena, VortexCore &core,
                const Expr &expr, const TermIdentResolver &resolveIdent = {}) {
  // A bare identifier naming a spine-frame local marshals as the shared
  // cell holding its value — the same slot later scalar segments read.
  // Unresolved names fall through to the literal-term refusal below.
  if (expr.kind == ExprKind::Identifier && resolveIdent)
    if (const auto cell = resolveIdent(expr.text); cell != zigzag::noCell)
      return cell;
  const auto namedLiteral =
      [&](const Expr &literal) -> std::expected<CellRef, Diagnostic> {
    const auto number = literalNumber(literal);
    if (!number &&
        (literal.kind == ExprKind::Integer || literal.kind == ExprKind::Float))
      return std::unexpected(notLiteral(literal));
    const auto cell = arena.makeCell(literal.text);
    if (number && literal.kind == ExprKind::Integer)
      zigzag::expectWritten(arena.setValueBits(
          cell, xanadu::ValueKind::Int64,
          std::bit_cast<std::uint64_t>(std::get<std::int64_t>(*number))));
    else if (number)
      zigzag::expectWritten(arena.setValueBits(
          cell, xanadu::ValueKind::Double,
          xanadu::canonicalDoubleBits(std::get<double>(*number))));
    return cell;
  };
  switch (expr.kind) {
  case ExprKind::Record:
  case ExprKind::Term: {
    std::vector<CellRef> values;
    for (const auto &child : expr.children) {
      auto arg = marshalTermExpr(arena, core, *child, resolveIdent);
      if (!arg) return arg;
      values.push_back(*arg);
    }
    return termOf(core, expr, values);
  }
  case ExprKind::String:
  case ExprKind::Integer:
  case ExprKind::Float:
    return namedLiteral(expr);
  default:
    return std::unexpected(notLiteral(expr));
  }
}

/// marshalTermExpr's pattern form: a LogicVariable marshals as a Vlog
/// variable cell (pattern_vars.hpp), its name on d.var-name, `_` as an
/// unnamed one. A name seen twice in one pattern is one variable: the later
/// cell is unified with the first at marshal time so both share a clone rank
/// (a cell has one inbound step edge, so the same cell cannot sit in two
/// argument slots). Records carry field names the same way so a pattern
/// spelling a record's shape unifies positionally with a marshaled record
/// fact.
[[nodiscard]] inline std::expected<CellRef, Diagnostic>
marshalPatternExpr(zigzag::ArenaManifold &arena, VortexCore &core,
                   const Expr &expr, PatternVars &vars, PatternScope &scope,
                   const TermIdentResolver &resolveIdent = {}) {
  if (expr.kind == ExprKind::LogicVariable) {
    const bool wildcard = expr.text == "_";
    const auto cell     = vars.make(wildcard ? std::string_view{} : expr.text);
    if (wildcard) return cell;
    const auto first = scope.find(expr.text);
    if (first == scope.end()) {
      scope.emplace(expr.text, cell);
    } else {
      // Fresh variables, so this cannot fail; the shared rank is the point.
      (void)vars.vlog.unify(first->second, cell);
    }
    return cell;
  }
  // marshalTermExpr recurses on itself, so a Term or Record carrying a
  // variable anywhere below the root would still refuse — the pattern
  // walk re-does the compound cases with itself as the child step.
  if (expr.kind == ExprKind::Term || expr.kind == ExprKind::Record) {
    std::vector<CellRef> values;
    for (const auto &child : expr.children) {
      auto arg =
          marshalPatternExpr(arena, core, *child, vars, scope, resolveIdent);
      if (!arg) return arg;
      values.push_back(*arg);
    }
    auto term = termOf(core, expr, values);
    // A record pattern names the fields it cares about and matches any fact
    // that has them: open, so extra fields are not a mismatch. Positional
    // terms keep their exact arity.
    if (term && expr.kind == ExprKind::Record) core.vlog().markOpen(*term);
    return term;
  }
  return marshalTermExpr(arena, core, expr, resolveIdent);
}

/// One pattern, one variable scope.
[[nodiscard]] inline std::expected<CellRef, Diagnostic>
marshalPatternExpr(zigzag::ArenaManifold &arena, VortexCore &core,
                   const Expr &expr,
                   const TermIdentResolver &resolveIdent = {}) {
  auto vars = PatternVars::over(core);
  PatternScope scope;
  return marshalPatternExpr(arena, core, expr, vars, scope, resolveIdent);
}

} // namespace xanadu::vagent
