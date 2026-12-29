/**
 * @file compiler.hpp
 * @brief vlace evaluator front: the public Compiler API over the Vortex VM.
 *
 * Every vlace expression is lowered to ordinary Vortex graph operations and
 * run on the VM (lower_*.cpp, one file per card); this class holds the
 * persistent state a lowering needs and the host-side `Value` read-back that
 * tests, the mesh evaluator and the REPL consume. A Value is a read-back
 * handle onto an arena cell: it carries the cell it was read from, so forcing
 * it later hits the same memo.
 */
#ifndef COMMON_XANADU_VLACE_COMPILER_HPP
#define COMMON_XANADU_VLACE_COMPILER_HPP

#include <expected>
#include <iosfwd>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "common/xanadu/vlace/ast.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"

namespace zigzag {
class ProjectionSession;
} // namespace zigzag

namespace xanadu::vlace::lower {
class LowerState;
} // namespace xanadu::vlace::lower

namespace xanadu::vlace {
class TypeChecker;

/// A host-side view of a runtime value read back from an arena cell.
struct Value;
using ValuePtr = std::shared_ptr<Value>;

struct Value {
  // Exactly one of these is active, chosen by `kind`.
  enum class Kind : std::uint8_t {
    Int,
    Float,
    Str,
    Bool,
    Closure,   ///< a function; opaque, applied only on the VM
    Ctor,      ///< a constructed ADT value: tag + argument values (§4.2)
    Thunk,     ///< an unforced suspended computation (§6.2)
    Reference, ///< a cell named as a cell, never as its number (`reference`)
  } kind{Kind::Int};
  std::int64_t i{0};
  double f{0.0};
  std::string s;
  bool b{false};
  zigzag::vortex::CellReference reference{}; ///< when kind == Reference
  // Ctor payload.
  std::string tag;            ///< constructor name, e.g. "Cons", "Leaf"
  std::vector<ValuePtr> args; ///< constructor arguments (may be thunks)
  std::size_t ctorArity{0}; ///< total arity; args.size() < ctorArity == partial
  /// The arena cell this value was read from; forcing and applying act on it.
  std::optional<zigzag::CellRef> cell;
};

/// An evaluation failure, named by code (§8.2) with a human detail + location.
struct EvalError {
  CompileError code{CompileError::UnboundIdentifier};
  std::string detail;
  SourceLocation loc{};
};

class Compiler {
public:
  Compiler(zigzag::vortex::VortexCore &core, zigzag::vortex::VortexVM &vm);
  ~Compiler();
  Compiler(const Compiler &)            = delete;
  Compiler &operator=(const Compiler &) = delete;

  /// Lower @p expr to Vortex operations, run them, read the value back.
  [[nodiscard]] std::expected<ValuePtr, EvalError> evaluate(const Expr &expr);

  /// As evaluate, for a whole program (declarations, then the result).
  [[nodiscard]] std::expected<ValuePtr, EvalError>
  evaluateProgram(const Program &prog);

  /// Perform an IO action description at the boundary (§6.5). Building an
  /// action writes nothing; only this performs its leaf effects, and every
  /// force and application it needs runs on the VM.
  std::expected<ValuePtr, EvalError> runIO(const ValuePtr &action,
                                           std::istream &in, std::ostream &out);

  /// Render a value shallowly without forcing a thunk.
  [[nodiscard]] static std::string show(const ValuePtr &v);

  /// Render a value deeply, forcing thunks on the VM. Throws std::logic_error
  /// until rendering is lowered.
  [[nodiscard]] std::string render(const ValuePtr &v, int depthBudget = 10000);

  /// Force a value to weak head normal form on the VM.
  std::expected<ValuePtr, EvalError> forceValue(ValuePtr value);

  // -- Modules (vortex-module-abi.md §11.6)
  // ------------------------------------

  /// @p prog's declarations as a module, lowered afresh over this core and
  /// VM: each top-level function a Data export of its forced global thunk,
  /// each data constructor a Data export carrying a `vlace.constructor`
  /// payload. A lazy value is NotExportable (a live thunk), and so, for now,
  /// is a program that imports a module. Unbuilt.
  [[nodiscard]] std::expected<zigzag::vortex::abi::ModuleBuilder, EvalError>
  moduleOf(const Program &prog, std::string path, std::string versionLabel);
  /// moduleOf, built and published on this core's d.stdlib rank, where an
  /// `import` of its path finds it: the module cell.
  [[nodiscard]] std::expected<zigzag::CellRef, EvalError>
  publishModule(const Program &prog, std::string path,
                std::string versionLabel);
  /// The prelude (prelude.hpp) as the module `std:fun` on this core, built
  /// the first time and found by path after: what `import "std:fun"` names,
  /// in place of a prelude prepended to a program's source.
  [[nodiscard]] std::expected<zigzag::CellRef, EvalError> installPrelude();
  /// Declares in @p checker every name @p prog imports, as its module types
  /// it (OAF-23 step 3): a VLACE value or constructor by the scheme its
  /// `vlace.types` payload carries, another frontend's Routine or Generator
  /// by its arity alone. A module or name that is not there is left for
  /// lowering to refuse. Run before checkProgram.
  ///
  /// An unsigned import of another frontend's export that answers a stream is
  /// a function to the list of its answers. With @p listedAsOne it is typed
  /// as answering one value instead, and its name is added to the vector: a
  /// program that checks only so uses a list of answers as one answer.
  [[nodiscard]] std::expected<void, EvalError>
  declareImportTypes(TypeChecker &checker, const Program &prog,
                     std::vector<std::string> *listedAsOne = nullptr);

  // -- The Vlog bridge (OAF-23 step 5)
  // ----------------------------------------------------

  /// @p value forced deeply on the VM and rebuilt as a fresh Vlog term on
  /// this core, the shape Vprolog, Vicon and VAgent beliefs share: a
  /// constructor its tag as functor and its fields as arguments, with no
  /// arity header and no thunk slots; `Cons`/`Nil` the list `'.'`/`[]`;
  /// `True`/`False` and a Bool the atoms `true`/`false`; an Int, Float or
  /// String a cell holding it. A function, a reference or a partial
  /// constructor has no term and is refused.
  [[nodiscard]] std::expected<zigzag::CellRef, EvalError>
  toVlogTerm(const ValuePtr &value);
  /// The Vlog term @p term (dereferenced through its bindings) rebuilt as a
  /// fresh VLACE term on this core, toVlogTerm's inverse, and read back: a
  /// compound its functor as the tag, the list `'.'`/`[]` as `Cons`/`Nil`,
  /// the atoms `true`/`false` as Bool, any other atom a String. An unbound
  /// variable has no value and is refused.
  [[nodiscard]] std::expected<ValuePtr, EvalError>
  fromVlogTerm(zigzag::CellRef term);

  [[nodiscard]] zigzag::vortex::VortexCore &core() noexcept { return core_; }
  [[nodiscard]] zigzag::vortex::VortexVM &vm() noexcept { return vm_; }

  /// Constructor / record tables and per-card state that outlive one
  /// evaluation; the built-in constructors are installed on first use.
  [[nodiscard]] lower::LowerState &lowerState();

  /// Projection sessions opened by `openLens` (§7.4). Held so the projected
  /// cells (and their arena) outlive the evaluation that reads them.
  [[nodiscard]] std::vector<std::shared_ptr<zigzag::ProjectionSession>> &
  sessions() noexcept {
    return sessions_;
  }

  // The session that projected @p cell, or nullptr when no open session
  // owns it (an authored or foreign cell). Scans sessions_ calling
  // ownsCell -- the single ownership predicate: node cells resolve through
  // the session's key map, attribute cells one negward hop on a managed
  // dim. Shared by every session-resolution op and the cellKey/cellEq/
  // cellScalar leaves so none re-specifies the climb.
  [[nodiscard]] zigzag::ProjectionSession *
  sessionFor(zigzag::CellRef cell) const noexcept;

private:
  [[nodiscard]] std::expected<zigzag::vortex::abi::ModuleBuilder, EvalError>
  lowerModule(const Program &prog, std::string path, std::string versionLabel);

  zigzag::vortex::VortexCore &core_;
  zigzag::vortex::VortexVM &vm_;
  std::unique_ptr<lower::LowerState> state_;
  std::vector<std::shared_ptr<zigzag::ProjectionSession>> sessions_;
};

} // namespace xanadu::vlace

#endif // COMMON_XANADU_VLACE_COMPILER_HPP
