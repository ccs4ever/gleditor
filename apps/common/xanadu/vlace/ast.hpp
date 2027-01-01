/**
 * @file ast.hpp
 * @brief Abstract syntax tree for vlace (design/vlace-functional-language.md
 *        §5.1). Expression, declaration, and pattern nodes.
 *
 * The tree is owning and immutable-by-convention: expressions and patterns are
 * held by std::unique_ptr through the Expr/Pattern wrappers so the recursive
 * variants can refer to themselves. Every node carries a SourceLocation so the
 * type checker and compiler can render "vlace: file:line:col: Code: detail"
 * diagnostics (§8.3).
 */
#ifndef COMMON_XANADU_VLACE_AST_HPP
#define COMMON_XANADU_VLACE_AST_HPP

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "common/xanadu/vlace/token.hpp"
#include "common/xanadu/vortex/module_signature.hpp"

namespace xanadu::vlace {

// -- Literals ----------------------------------------------------------------

enum class LiteralKind : std::uint8_t { Int, Float, String, Char };

struct Literal {
  LiteralKind kind{LiteralKind::Int};
  std::int64_t intValue{0};
  double floatValue{0.0};
  std::string textValue; ///< string / char payload
};

// -- Forward declarations for the recursive tree -----------------------------

struct ExprNode;
struct PatternNode;
using Expr    = std::unique_ptr<ExprNode>;
using Pattern = std::unique_ptr<PatternNode>;

// -- Patterns (§5.1) ---------------------------------------------------------

struct PWildcard {}; ///< _
struct PVar {
  std::string name;
};
struct PLiteral {
  Literal lit;
};
struct PConstructor { ///< C p1 p2 ...  (also cons p:q and list [a,b])
  std::string ctor;
  std::vector<Pattern> args;
};
struct PTuple {
  std::vector<Pattern> elems;
};
struct PRecord { ///< C { f = p, ... }
  std::string ctor;
  std::vector<std::pair<std::string, Pattern>> fields;
};

struct PatternNode {
  std::variant<PWildcard, PVar, PLiteral, PConstructor, PTuple, PRecord> node;
  SourceLocation loc{};
};

// -- Case alternatives (§5.4) ------------------------------------------------

struct Alt {
  Pattern pattern;
  std::optional<Expr> guard; ///< optional `if g`
  Expr body;
};

// -- let / letrec bindings ---------------------------------------------------

struct Binding {
  Pattern pattern; ///< usually a PVar, but any pattern (destructuring let)
  Expr value;
};

// -- Expressions (§5.1) ------------------------------------------------------

struct EVar {
  std::string name; ///< may be qualified "Module.name"
};

/// `_` as an expression: the argument a call of an imported predicate leaves
/// open. It parses as a variable of this name, which nothing can bind.
inline constexpr std::string_view openArgumentName{"_"};
inline constexpr std::string_view openArgumentRefusal{
    "'_' leaves an argument of an imported predicate open; it is no value "
    "anywhere else"};
struct ECtor {
  std::string name;
};
struct ELiteral {
  Literal lit;
};
struct ELet {
  bool recursive{false}; ///< let vs letrec
  std::vector<Binding> bindings;
  Expr body;
};
struct EIf {
  Expr cond;
  Expr then;
  Expr elze;
};
struct ECase {
  Expr scrutinee;
  std::vector<Alt> alts;
};
struct ELambda {
  std::vector<Pattern> params; ///< fn p1 p2 ... => body
  Expr body;
};
struct EApp { ///< function application f a (left-assoc, built by the parser)
  Expr fn;
  Expr arg;
};
struct EBinOp { ///< a `op` b, resolved by the fixity table (§5.1)
  std::string op;
  Expr lhs;
  Expr rhs;
};
struct EList { ///< [a, b, c]  (sugar for a : b : c : [])
  std::vector<Expr> elems;
};
struct ETuple { ///< (a, b, ...) -- always >= 2 elements
  std::vector<Expr> elems;
};
struct ERecordUpdate { ///< r { f = e, ... }
  Expr record;
  std::vector<std::pair<std::string, Expr>> fields;
};

/// How deeply one expression may nest before the type checker (and lowering,
/// which keeps its own guard of the same size) refuses it as BudgetExhausted:
/// both recurse on the host stack, one frame set per level. A long flat list
/// literal is not limited by it; it is a ':' spine walked iteratively.
inline constexpr std::size_t maxExprNesting = 1000;

/// The parser's own bound, larger because a parse level costs far less stack
/// than a lowering level, and large enough that lowering's guard stays the one
/// a deeply nested but parseable program meets.
inline constexpr std::size_t maxParseNesting = 2 * maxExprNesting;

struct ExprNode {
  std::variant<EVar, ECtor, ELiteral, ELet, EIf, ECase, ELambda, EApp, EBinOp,
               EList, ETuple, ERecordUpdate>
      node;
  SourceLocation loc{};
  /// Set on an argument that the function called is sure to read: it is worked
  /// out before the call (strictness.hpp).
  bool needed{false};

  ExprNode()                                = default;
  ExprNode(ExprNode &&) noexcept            = default;
  ExprNode &operator=(ExprNode &&) noexcept = default;
  ExprNode(const ExprNode &)                = delete;
  ExprNode &operator=(const ExprNode &)     = delete;
  /// Takes a long operator or application chain apart with a work list. A
  /// literal [1, ..., n] is an n-deep right spine and `1 + ... + 1` an n-deep
  /// left one, and the implicit destructor would recurse once per link.
  ~ExprNode() {
    std::vector<Expr> pending;
    const auto detach = [&pending](ExprNode &n) {
      if (auto *bin = std::get_if<EBinOp>(&n.node)) {
        pending.push_back(std::move(bin->lhs));
        pending.push_back(std::move(bin->rhs));
      } else if (auto *app = std::get_if<EApp>(&n.node)) {
        pending.push_back(std::move(app->fn));
        pending.push_back(std::move(app->arg));
      }
    };
    detach(*this);
    while (!pending.empty()) {
      const Expr next = std::move(pending.back());
      pending.pop_back();
      if (next) detach(*next);
    }
  }
};

// -- Type expressions (§5.1) -------------------------------------------------

struct TypeNode;
using Type = std::unique_ptr<TypeNode>;

struct TVar {
  std::string name;
}; ///< lowercase a
struct TCon { ///< Int, List a (constructor applied to args)
  std::string name;
  std::vector<Type> args;
};
struct TFun {
  Type from;
  Type to;
};

struct TypeNode {
  std::variant<TVar, TCon, TFun> node;
  SourceLocation loc{};
};

// -- Declarations (§5.1) -----------------------------------------------------

struct CtorDef {
  std::string name;
  std::vector<Type> argTypes;                       ///< positional
  std::vector<std::pair<std::string, Type>> fields; ///< record form
  bool isRecord{false};
};

struct DataDecl {
  std::string name;                ///< type constructor, e.g. Tree
  std::vector<std::string> params; ///< type variables
  std::vector<CtorDef> ctors;
};

struct TypeDecl { ///< type alias
  std::string name;
  std::vector<std::string> params;
  Type aliased;
};

struct ValueDecl { ///< f p... = e  (desugars to f = fn p... => e)
  std::string name;
  std::vector<Pattern> params;
  Expr body;
};

/// What `d.x` is called with, a builtin no program can name:
/// makeDim for a dimension literal (shape_literal.hpp).
inline constexpr std::string_view dimensionBuiltin = "{dimension}";

struct ImportDecl {
  std::string modulePath;           ///< "std:fun"
  std::optional<std::string> alias; ///< as C
  /// Selective; empty = all. A name may be written
  /// `add as plus "Int Int -> Int"` (vortex/module_signature.hpp).
  std::vector<zigzag::vortex::abi::ImportedName> names;
};

enum class Fixity : std::uint8_t { Left, Right, None };
struct FixityDecl {
  Fixity fixity{Fixity::Left};
  int level{9};
  std::string op;
};

using Decl =
    std::variant<ValueDecl, DataDecl, TypeDecl, ImportDecl, FixityDecl>;

// -- Program -----------------------------------------------------------------

struct Program {
  std::vector<Decl> decls;
  std::optional<Expr> result; ///< the trailing expression, if any
};

// -- Compile errors (§8.2) ---------------------------------------------------

enum class CompileError : std::uint8_t {
  LexicalError,
  UnexpectedToken,
  UnboundIdentifier,
  TypeMismatch,
  OccursCheckFailed,
  NonLinearPattern,
  NonExhaustiveMatch,
  UnknownModule,
  /// Appended: evaluation ran out of frame depth, cycles or arena work.
  BudgetExhausted,
  /// Appended: a run-time arithmetic fault (spec §6.6), division by zero.
  ArithFault,
  /// Appended: a run-time argument the operation refuses (an empty name).
  InvalidArgument,
  /// Appended: a declaration a module cannot export (a lazy value).
  NotExportable,
  /// Appended: a name that one program defines twice.
  DuplicateDefinition,
};

[[nodiscard]] std::string_view compileErrorName(CompileError err) noexcept;

/// Ctor tags the runtime itself interprets -- a `data` decl may not
/// redeclare any of them (design/vlace-lens-bridge.md §7 P1): Cell/Dim
/// wrap live arena refs, IO.* describes effects runIO performs, and the
/// rest are the prelude ADT tags whose redeclaration would collide with
/// values the runtime mints.
[[nodiscard]] inline bool isReservedCtorTag(std::string_view tag) noexcept {
  if (tag.starts_with("IO.")) return true;
  for (const std::string_view t :
       {"Cell", "Dim", "Nil", "Cons", "Unit", "Tuple", "Ok", "Err", "Some",
        "None", "True", "False", "SInt", "SFloat", "SBool"}) {
    if (tag == t) return true;
  }
  return false;
}

/// The opaque subset of the reserved tags: values a program may match
/// on but never construct, since only the runtime mints them (a forged
/// `Cell n` would alias a real arena cell; a forged `IO.*` node would
/// smuggle an effect into runIO). Some/Ok/Nil/Cons/True/False/Tuple
/// stay constructible -- they are ordinary ADT tags.
[[nodiscard]] inline bool isOpaqueCtorTag(std::string_view tag) noexcept {
  return tag.starts_with("IO.") || tag == "Cell" || tag == "Dim" ||
         tag == "Unit";
}

} // namespace xanadu::vlace

#endif // COMMON_XANADU_VLACE_AST_HPP
