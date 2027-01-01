/**
 * @file types.hpp
 * @brief Hindley-Milner type inference for vlace (§5.5). Normative: a
 *        conforming vlace rejects an ill-typed program before evaluation.
 *
 * Types are represented with mutable union-find type variables (TyVar), type
 * constructors (TyCon name + args: Int, Bool, List a, a -> b as Fun), and
 * generalized to type schemes (forall vars . type) at let/letrec bindings
 * (§5.5 generalizes freely -- no refs or exceptions to force a value
 * restriction). Int and Float are distinct with no implicit conversion
 * (§4.6), so 1 + 2.0 is a TypeMismatch.
 */
#ifndef COMMON_XANADU_VLACE_TYPES_HPP
#define COMMON_XANADU_VLACE_TYPES_HPP

#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "common/xanadu/vlace/ast.hpp"
#include "common/xanadu/vlace/names.hpp"

namespace xanadu::vlace {

struct Ty;
using TyPtr = std::shared_ptr<Ty>;

/// A type: a variable (possibly bound to another type), or a constructor
/// applied to zero+ argument types. Functions are TyCon "->" {from, to}.
struct Ty {
  enum class Kind : std::uint8_t { Var, Con } kind{Kind::Var};
  // Var:
  int varId{0};
  TyPtr instance; ///< non-null once this variable is unified to a type
  // Con:
  std::string con;         ///< "Int", "Bool", "->", "List", a data type name
  std::vector<TyPtr> args; ///< constructor arguments
};

/// A type scheme: forall quantified-vars . body. Monomorphic when vars empty.
struct Scheme {
  std::vector<int> vars; ///< quantified type-variable ids
  TyPtr body;
};

/// A type error, named by CompileError (§8.2) with a human detail + location.
struct TypeError {
  CompileError code{CompileError::TypeMismatch};
  std::string detail;
  SourceLocation loc{};
};

class TypeChecker {
public:
  TypeChecker();

  /// Infer the type of a whole program (registering data decls and binding
  /// top-level value decls), returning the final expression's type rendered as
  /// a string, or a named TypeError. The checker is a separate pass; it does
  /// not evaluate.
  [[nodiscard]] std::expected<std::string, TypeError>
  checkProgram(const Program &prog);

  /// Infer the type of a single expression (REPL), rendered to a string.
  [[nodiscard]] std::expected<std::string, TypeError>
  checkExpression(const Expr &expr);

  /// Render a type to its textual form, e.g. "Int -> Int", "List a".
  [[nodiscard]] static std::string renderType(const TyPtr &t);

  // -- Imports (OAF-23 step 3)
  // A module carries each export's scheme as text in its `vlace.types`
  // payload; an importer declares the names it binds from that text before
  // checkProgram, so an imported name is typed by its module and not by
  // annotations at the call.

  /// The scheme of a top-level value or a constructor after checkProgram, as
  /// the text declareImport reads: a parenthesized prefix form, `(-> a (List
  /// a))`, where a lower-case name is a quantified variable. Absent for a name
  /// the program does not bind.
  [[nodiscard]] std::optional<std::string> schemeText(const std::string &name);
  /// The signature of the top-level value @p name taking @p arity arguments,
  /// as the module that exports it publishes it, after checkProgram.
  [[nodiscard]] std::optional<zigzag::vortex::abi::Signature>
  signatureOf(const std::string &name, std::size_t arity);
  /// Whether the top-level function @p name answers an IO action, once every
  /// argument is given, after checkProgram.
  [[nodiscard]] bool answersAction(const std::string &name);
  /// Binds @p name, as the importing program spells it, to the scheme @p text.
  std::expected<void, TypeError> declareImport(const std::string &name,
                                               std::string_view text,
                                               SourceLocation loc = {});
  /// Binds the constructor @p name to the scheme @p text, a function into its
  /// data type, and, for a record constructor, an accessor per field in
  /// @p fields, so its patterns, applications and field reads type-check.
  std::expected<void, TypeError>
  declareImportedConstructor(const std::string &name, std::string_view text,
                             const std::vector<std::string> &fields,
                             SourceLocation loc = {});
  /// Tells the check of a `case` that the constructor @p name of the scheme
  /// @p text exists, without making it a name of the program.
  std::expected<void, TypeError>
  declareUnseenConstructor(const std::string &name, std::string_view text,
                           SourceLocation loc = {});
  /// Takes a pattern that leaves values out, which only std:fun may have:
  /// `head` of an empty list has nothing to answer.
  void allowPartialCases() { partialCases_ = true; }
  /// Binds @p name to another frontend's export: @p arity arguments of any
  /// type, returning a value of any type, or a list of them when
  /// @p listResult. Nothing in such a module says more.
  void declareForeign(const std::string &name, std::size_t arity,
                      bool listResult);
  /// Binds @p name to an imported predicate of @p arity: a function to the
  /// list of its answers. Declared once per arity the name has; a call that
  /// writes every argument out picks among them and may leave some open with
  /// `_`.
  void declarePredicate(const std::string &name, std::size_t arity);
  /// declarePredicate() of the one arity the import's signature has, typed by
  /// the scheme @p text of it.
  std::expected<void, TypeError> declareSignedPredicate(const std::string &name,
                                                        std::size_t arity,
                                                        std::string_view text);

private:
  struct TypeEnv {
    std::unordered_map<std::string, Scheme> vars;
    std::shared_ptr<TypeEnv> parent;
  };
  using EnvPtr = std::shared_ptr<TypeEnv>;

  std::expected<Scheme, TypeError> parseScheme(std::string_view text,
                                               SourceLocation loc);
  TyPtr freshVar();
  TyPtr prune(TyPtr t); ///< follow a variable's instance chain
  bool occurs(int varId, const TyPtr &t);
  std::expected<void, TypeError> unify(TyPtr a, TyPtr b, SourceLocation loc);

  TyPtr instantiate(const Scheme &s);
  Scheme generalize(const TyPtr &t, const EnvPtr &env);
  void freeVarsOfEnv(const EnvPtr &env, std::vector<int> &out);
  void freeVars(const TyPtr &t, std::vector<int> &out);

  std::expected<TyPtr, TypeError> infer(const ExprNode &e, const EnvPtr &env);
  /// The type of `fn params... => body`, or of @p body without any.
  std::expected<TyPtr, TypeError> inferFunction(std::span<const Pattern> params,
                                                const ExprNode &body,
                                                const EnvPtr &env);
  /// Binds @p definitions, which may use one another, in @p scope, each as
  /// general as its type allows: those that do not need each other are typed
  /// one after the other (§5.5). @p outer is what the scope is within.
  std::expected<void, TypeError>
  inferDefinitions(std::span<const Definition> definitions, const EnvPtr &scope,
                   const EnvPtr &outer);
  /// The type of a call of an imported predicate with every argument written
  /// out, or nullopt when @p call is not one.
  std::optional<std::expected<TyPtr, TypeError>>
  inferPredicate(const EApp &call, const EnvPtr &env);
  std::expected<TyPtr, TypeError> inferRecordUpdate(const ERecordUpdate &ru,
                                                    const EnvPtr &env,
                                                    SourceLocation loc);
  std::expected<TyPtr, TypeError>
  inferPattern(const PatternNode &p, const EnvPtr &env, TyPtr expected,
               std::unordered_map<std::string, Scheme> &binds);
  // Register a data decl's ctors; refuses a ctor name the runtime
  // reserves (isReservedCtorTag, §7 P1) since redeclaring e.g. `Some`
  // would overwrite the prelude scheme a program already typechecks
  // against.
  std::expected<void, TypeError> registerData(const DataDecl &dd);

  /// The type that @p written stands for, its variables being @p variables and
  /// every `type` of the program what it names (§5.5).
  std::expected<TyPtr, TypeError>
  typeWritten(const TypeNode &written,
              const std::unordered_map<std::string, TyPtr> &variables);

  /// The data types, as the check of a `case` asks for them.
  class KnownData;
  std::expected<void, TypeError>
  checkCovered(const ECase &e, const TyPtr &scrutinee, SourceLocation loc);
  /// The same of a function's parameter, which has one pattern.
  std::expected<void, TypeError> checkCovered(const PatternNode &parameter,
                                              const TyPtr &type);

  // Convenience constructors for ground types.
  TyPtr tycon(std::string name, std::vector<TyPtr> args = {});
  TyPtr tyInt();
  TyPtr tyFloat();
  TyPtr tyBool();
  TyPtr tyStr();
  TyPtr tyChar();
  TyPtr tyFun(TyPtr from, TyPtr to);
  TyPtr tyList(TyPtr elem);
  TyPtr tyIO(TyPtr inner);             ///< IO a
  TyPtr tyOption(TyPtr inner);         ///< Option a
  TyPtr tyResult(TyPtr err, TyPtr ok); ///< Result e a
  TyPtr tyUnit();                      ///< Unit (the () type)

  bool partialCases_{false};
  /// The program's `type` declarations, while it is checked.
  std::unordered_map<std::string, const TypeDecl *> typeNames_;
  /// Those being read, which their own meaning cannot be made of.
  std::vector<std::string> namesOpen_;
  int nextVar_{0};
  EnvPtr globals_{std::make_shared<TypeEnv>()};
  // Imported predicate -> the arities it is exported at.
  std::unordered_map<std::string, std::vector<std::size_t>> predicates_;
  // Constructor name -> its scheme (a function into its data type).
  std::unordered_map<std::string, Scheme> ctors_;
  // Data type name -> its constructor names (for exhaustiveness, §5.5).
  std::unordered_map<std::string, std::vector<std::string>> dataCtors_;
  // Constructor name -> owning data type name.
  std::unordered_map<std::string, std::string> ctorData_;
  // Record field accessor name -> its scheme (forall params. C -> fieldType),
  // so `x p` type-checks as an application of the accessor (§5.7).
  std::unordered_map<std::string, Scheme> fieldAccessors_;
  // Record constructor name -> ordered field names (for ERecordUpdate field
  // name resolution against the ctor's argument types).
  std::unordered_map<std::string, std::vector<std::string>> recordFields_;

  /// Host recursion depth of infer(); see maxExprNesting.
  std::size_t inferDepth_{0};
  class InferDepth {
  public:
    explicit InferDepth(std::size_t &depth) : depth_(depth) { ++depth_; }
    InferDepth(const InferDepth &)            = delete;
    InferDepth &operator=(const InferDepth &) = delete;
    ~InferDepth() { --depth_; }
    [[nodiscard]] bool exceeded() const noexcept {
      return depth_ > maxExprNesting;
    }

  private:
    std::size_t &depth_;
  };
  // Built-in value identifiers (not constructors): the typed IO primitives
  // pure/bind/then/putStr/putStrLn/getLine/isEOF (§6.5). Looked up for an EVar
  // after the lexical env and before failing, so a program references them
  // without import but a user binding of the same name shadows them.
  std::unordered_map<std::string, Scheme> builtins_;
};

} // namespace xanadu::vlace

#endif // COMMON_XANADU_VLACE_TYPES_HPP
