#include "common/xanadu/vagent/subset.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <map>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "common/xanadu/vagent/r1_ast.hpp"

namespace xanadu::vagent {

namespace {

/// What can be called without an import.
constexpr std::array<std::string_view, 5> kBuiltins{
    "str_len", "str_slice", "int_to_str", "str_to_int", "str_to_double"};

/// What can be used of each module that can be imported. std:goal's are called
/// by their names, the others' after the module's.
constexpr std::array<std::string_view, 5> kGoal{"tab", "upto", "many", "any",
                                                "find"};
constexpr std::array<std::string_view, 9> kZigzag{
    "text_of",  "follow",    "find",   "make_cell",  "set_link",
    "set_text", "set_value", "int_of", "resolve_dim"};
constexpr std::array<std::string_view, 9> kOpcode{
    "mint",  "input", "output", "next",    "cell",
    "empty", "held",  "dim",    "float_of"};

constexpr std::array<std::string_view, 12> kBinary{
    "+", "-", "==", "!=", "<", "<=", ">", ">=", "++", "|", "&", "?"};
constexpr std::array<std::string_view, 2> kUnary{"-", "not"};
constexpr std::array<std::string_view, 5> kTypes{"Int", "Float", "Str", "Cell",
                                                 "()"};

class Walk {
public:
  explicit Walk(const Program &program) : program_(program) {}

  std::vector<Diagnostic> run() {
    for (const auto &imported : program_.imports) import(imported);
    std::size_t agents = 0;
    for (const auto &decl : program_.declarations) {
      if (decl.kind != DeclKind::Agent) {
        declaration(decl);
        continue;
      }
      if (agents++ > 0)
        refuse(decl.loc, std::format("a second agent, '{}'", decl.name));
      agent(decl);
    }
    return std::move(found_);
  }

private:
  void refuse(const SourceLocation loc, const std::string_view what) {
    found_.push_back({DiagnosticCode::Unsupported,
                      std::format("outside the bootstrap subset: {}", what),
                      loc});
  }

  void declaration(const Decl &decl) {
    refuse(decl.loc, std::format("'{}' declaration", kindOf(decl)));
  }
  static std::string kindOf(const Decl &decl) {
    std::string tag{r1KindTag(decl.kind)};
    return tag.starts_with("decl.") ? tag.substr(5) : tag;
  }

  void import(const Import &imported) {
    std::span<const std::string_view> names;
    if (imported.path == "std:zigzag")
      names = kZigzag;
    else if (imported.path == "std:opcode")
      names = kOpcode;
    else if (imported.path != "std:goal")
      return refuse(imported.loc, std::format("import of '{}'", imported.path));
    // std:goal's names are called as they are, so an import by its own name or
    // by another gives the bodies nothing.
    if (names.empty()) {
      if (imported.alias)
        refuse(imported.loc, "import of 'std:goal' under a name");
      for (const auto &symbol : imported.symbols) {
        if (!std::ranges::contains(kGoal, symbol.name) ||
            symbol.local != symbol.name || !symbol.signature.empty())
          refuse(imported.loc,
                 std::format("import of '{}' from 'std:goal'", symbol.name));
        else
          goals_.insert(symbol.name);
      }
      return;
    }
    if (!imported.symbols.empty())
      return refuse(imported.loc,
                    std::format("import of names from '{}'", imported.path));
    modules_.emplace(imported.alias.value_or(imported.path), names);
  }

  void type(const Type &given, const SourceLocation loc) {
    if (given.name == "Tuple" && !given.arguments.empty()) {
      for (const auto &part : given.arguments) type(part, loc);
      return;
    }
    if (!std::ranges::contains(kTypes, given.name) || !given.arguments.empty())
      refuse(loc, std::format("the type {}", typeName(given)));
  }

  void agent(const Decl &decl) {
    defs_.clear();
    for (const auto &member : decl.members)
      if (member.kind == DeclKind::Method) defs_.insert(member.name);
    if (!decl.parameters.empty() || !decl.names.empty() || decl.initializer)
      refuse(decl.loc, std::format("more than defs in agent '{}'", decl.name));
    for (const auto &member : decl.members) {
      if (member.kind != DeclKind::Method) {
        declaration(member);
        continue;
      }
      if (member.effect || member.preempts || member.native)
        refuse(member.loc, std::format("the modifier of '{}'", member.name));
      if (!member.contracts.empty())
        refuse(member.loc, std::format("the contract of '{}'", member.name));
      for (const auto &parameter : member.parameters)
        type(parameter.type, member.loc);
      if (member.result) type(*member.result, member.loc);
      if (member.body)
        expression(*member.body);
      else
        refuse(member.loc, std::format("'{}' without a body", member.name));
    }
  }

  void children(const Expr &expr) {
    for (const auto &child : expr.children)
      if (child) expression(*child);
  }

  void expression(const Expr &expr) {
    // Whatever hangs on a node beside its operands belongs to a construct the
    // subset does not have.
    if (expr.scope || expr.recipients || expr.deadline || expr.guard ||
        expr.recovery || expr.binding || !expr.names.empty())
      refuse(expr.loc, std::format("a clause of '{}'", r1KindTag(expr)));
    switch (expr.kind) {
    case ExprKind::Integer:
      // str_to_int, which reads them, knows plain decimal digits.
      if (!std::ranges::all_of(
              expr.text, [](const char c) { return c >= '0' && c <= '9'; }))
        refuse(expr.loc, std::format("the Int literal {}", expr.text));
      return;
    case ExprKind::String:
    case ExprKind::Unit:
    case ExprKind::Identifier:
    case ExprKind::Fail:
      return children(expr);
    case ExprKind::Tuple:
    case ExprKind::Block:
    case ExprKind::If:
      return children(expr);
    case ExprKind::Unary:
      if (!std::ranges::contains(kUnary, expr.text))
        refuse(expr.loc, std::format("the prefix operator '{}'", expr.text));
      return children(expr);
    case ExprKind::Binary:
      if (!std::ranges::contains(kBinary, expr.text))
        refuse(expr.loc, std::format("the operator '{}'", expr.text));
      return children(expr);
    case ExprKind::Call:
      return call(expr);
    case ExprKind::Let:
      return let(expr);
    case ExprKind::Match:
      return match(expr);
    default:
      refuse(expr.loc, r1KindTag(expr).empty()
                           ? std::string{"an expression of an unknown kind"}
                           : std::format("'{}' expression", r1KindTag(expr)));
    }
  }

  void call(const Expr &expr) {
    if (expr.children.empty() || !expr.children.front())
      return refuse(expr.loc, "a call of nothing");
    for (const auto &argument : expr.children | std::views::drop(1))
      if (argument) expression(*argument);
    const auto &callee = *expr.children.front();
    if (callee.kind == ExprKind::Identifier) {
      if (!defs_.contains(callee.text) && !goals_.contains(callee.text) &&
          !std::ranges::contains(kBuiltins, callee.text))
        refuse(callee.loc, std::format("a call of '{}'", callee.text));
      return;
    }
    if (callee.kind == ExprKind::Field && callee.children.size() == 1 &&
        callee.children.front()->kind == ExprKind::Identifier) {
      const auto &of    = callee.children.front()->text;
      const auto module = modules_.find(of);
      if (module == modules_.end() ||
          !std::ranges::contains(module->second, callee.text))
        refuse(callee.loc, std::format("a call of '{}.{}'", of, callee.text));
      return;
    }
    refuse(callee.loc, "a call of what is no name");
  }

  void let(const Expr &expr) {
    if (expr.annotation) type(*expr.annotation, expr.loc);
    if (!expr.text.empty()) return children(expr);
    // A pattern and then the value.
    if (expr.children.size() != 2 || !expr.children[0] || !expr.children[1])
      return refuse(expr.loc, "a 'let' of no known form");
    const auto &pattern = *expr.children[0];
    if (pattern.kind != ExprKind::TuplePattern ||
        !std::ranges::all_of(pattern.children, [](const ExprPtr &part) {
          return part && (part->kind == ExprKind::LogicVariable ||
                          part->kind == ExprKind::WildcardPattern);
        }))
      refuse(pattern.loc,
             std::format("the pattern of a 'let', '{}'", r1KindTag(pattern)));
    expression(*expr.children[1]);
  }

  void match(const Expr &expr) {
    for (const auto &child : expr.children) {
      if (!child) continue;
      if (child->kind != ExprKind::MatchArm) {
        expression(*child);
        continue;
      }
      if (child->guard) refuse(child->loc, "the guard of a 'match' arm");
      if (child->children.size() != 2 || !child->children[0] ||
          !child->children[1]) {
        refuse(child->loc, "a 'match' arm of no known form");
        continue;
      }
      const auto &pattern = *child->children[0];
      if (pattern.kind != ExprKind::WildcardPattern &&
          pattern.kind != ExprKind::Integer && pattern.kind != ExprKind::String)
        refuse(pattern.loc, std::format("the pattern of a 'match' arm, '{}'",
                                        r1KindTag(pattern)));
      expression(*child->children[1]);
    }
  }

  const Program &program_;
  std::vector<Diagnostic> found_;
  std::set<std::string, std::less<>> defs_;
  std::set<std::string, std::less<>> goals_;
  std::map<std::string, std::span<const std::string_view>, std::less<>>
      modules_;
};

} // namespace

std::vector<Diagnostic> outsideSubset(const Program &program) {
  return Walk{program}.run();
}

} // namespace xanadu::vagent
