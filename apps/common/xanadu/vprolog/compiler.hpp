/**
 * @file compiler.hpp
 * @brief Translates Prolog AST into Vortex / Vlog hyperstructural entities.
 */
#ifndef COMMON_XANADU_VPROLOG_COMPILER_HPP
#define COMMON_XANADU_VPROLOG_COMPILER_HPP

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "common/xanadu/vortex/logic_compile.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_link.hpp"
#include "common/xanadu/vortex/module_signature.hpp"
#include "common/xanadu/vortex/predicate_key.hpp"
#include "common/xanadu/vortex/vortex_core.hpp"
#include "common/xanadu/vortex/vortex_stdlib.hpp"
#include "common/xanadu/vortex/vortex_vm.hpp"
#include "common/xanadu/vprolog/ast.hpp"
#include "common/xanadu/vprolog/shape_literals.hpp"
#include "common/xanadu/zigzag/vlog.hpp"

namespace xanadu::vprolog {

struct CompiledQuery {
  std::vector<zigzag::CellRef> goals;
  std::vector<std::pair<std::string, zigzag::CellRef>> variables;
  std::optional<zigzag::CellRef> primaryGoal;
};

class Compiler {
public:
  /// Compiles and solves on @p vm, the caller's VM over @p core. A module
  /// context may run it, so a plain program's call into image code gets a
  /// scratch instance there.
  Compiler(zigzag::vortex::VortexCore &core, zigzag::vortex::VortexVM &vm);

  /// Compiles all clauses in a Prolog program into the Vortex logic database.
  /// A directive `:- import("path", [name, ...]).` makes each name, a
  /// Routine or Generator export of the module at path taking n arguments,
  /// the predicate name/(n+1), whose last argument is each item of its
  /// answer (OAF-23). `as(name, local)` in the list renames it, and
  /// `as(name, local, "Int -> Int")` gives its signature. An unknown module or
  /// name, a varying arity or a clash with a predicate of this program refuses
  /// with LogicRefusal. The local name may carry the types itself, as terms:
  /// `as(name, local(int, int))`.
  /// A directive `:- signature(adder(int, (int -> int))).` declares a
  /// predicate's types (signature_terms.hpp), which its module publishes. An
  /// answer it says is a function is one: each clause makes a function of the
  /// goal it ends with there.
  /// Any other directive refuses with LogicRefusal: no goal of a file runs.
  void compileProgram(const Program &program);

  /// Compiles a single fact or rule clause and adds it to the predicate
  /// database.
  std::optional<zigzag::CellRef> compileClause(const Clause &clause);

  /// Compiles a query clause and returns goal cells and variable bindings.
  CompiledQuery compileQuery(const Clause &queryClause);

  /// Compiles a query string (e.g. "?- append(X, Y, [a, b])." or "append(X, Y,
  /// [a, b]).").
  CompiledQuery compileQuery(std::string_view queryString);

  /// Lowers an AST Term into a Vortex cell, mapping variables within varMap.
  zigzag::CellRef
  lowerTerm(const Term &term,
            std::unordered_map<std::string, zigzag::CellRef> &varMap);

  /// The predicate cell of @p functor at @p arity, minted on first use.
  /// append/2 and append/3 are two predicates, each with its own clauses.
  zigzag::CellRef getOrCreatePredicate(std::string_view functor,
                                       std::size_t arity);

  /// Every predicate cell of this session, in the order of its first clause.
  [[nodiscard]] std::vector<zigzag::CellRef> customPredicates() const;

  /// The session's predicates as a logic-package module (module ABI §11.5):
  /// one PredicateSet export per (functor, arity) over its predicate cell,
  /// whose clauses stay in source order on d.clause, and std:logic as a
  /// dependency. Unbuilt: the caller finishes it into a Context.
  [[nodiscard]] zigzag::vortex::abi::Result<zigzag::vortex::abi::ModuleBuilder>
  moduleOf(std::string path, std::string versionLabel);

  /// The library module std:prolog, compiled and published on this core the
  /// first time a program names one of its predicates. A core that loads a
  /// module which depends on it installs it first; every core's has one id.
  zigzag::CellRef installLibrary();

  /// Runs @p query on the VM; every solution, up to @p maxSolutions.
  std::vector<zigzag::vortex::LogicSolution>
  solve(const CompiledQuery &query, std::size_t maxSolutions = 100);

  /// Hands every solution of @p query to @p onSolution, which answers whether
  /// to go on, up to @p maxSolutions. Refuses as solve() does.
  void
  eachSolution(const CompiledQuery &query,
               const std::function<bool(const zigzag::vortex::LogicSolution &)>
                   &onSolution,
               std::size_t maxSolutions);

  /// True when @p query has a solution.
  bool solveOnce(const CompiledQuery &query);

  [[nodiscard]] zigzag::vortex::VortexCore &core() noexcept { return core_; }
  [[nodiscard]] zigzag::Vlog &vlog() noexcept { return vlog_; }
  [[nodiscard]] zigzag::vortex::VortexStdLib &stdlib() noexcept {
    return stdlib_;
  }
  [[nodiscard]] zigzag::vortex::VortexVM &vm() noexcept { return vm_; }

private:
  void importDirective(const Clause &directive);
  void signatureDirective(const Clause &directive);
  /// @p clause with a function in place of the goal in its last argument, when
  /// its predicate declares that it answers one.
  [[nodiscard]] Clause answeringFunction(const Clause &clause) const;
  /// The goals of @p head and @p body with their literals', whose routines
  /// this imports from std:shape on first use.
  ExpandedClause expanded(const Term &head, const std::vector<Term> &body);
  [[nodiscard]] zigzag::vortex::logic::CompileContext logicContext();
  zigzag::vortex::VortexCore &core_;
  zigzag::vortex::VortexVM &vm_;
  zigzag::Vlog vlog_;
  zigzag::vortex::VortexStdLib stdlib_;
  struct Predicate {
    zigzag::vortex::logic::PredicateKey key;
    zigzag::CellRef cell;
  };
  /// Source order, which a module's exports and a solve's candidates follow.
  std::vector<Predicate> predicates_;
  std::unordered_map<zigzag::vortex::logic::PredicateKey, std::size_t,
                     zigzag::vortex::logic::PredicateKeyHash>
      predicateIndex_;
  /// One imported name: the export it calls and the predicate it answers as.
  struct Import {
    zigzag::vortex::logic::PredicateKey key;
    zigzag::vortex::abi::ImportTarget target;
    zigzag::vortex::logic::ForeignPredicate predicate;
    /// The name as the directive wrote it, with any signature.
    zigzag::vortex::abi::ImportedName written;
  };
  std::vector<Import> imports_;
  /// What the program declares of its predicates.
  std::unordered_map<zigzag::vortex::logic::PredicateKey,
                     zigzag::vortex::abi::Signature,
                     zigzag::vortex::logic::PredicateKeyHash>
      signatures_;
  /// A clause or query of this program has a name the library defines.
  bool usesLibrary_{false};
  /// This compiler is building the library itself.
  bool isLibrary_{false};
};

} // namespace xanadu::vprolog

#endif // COMMON_XANADU_VPROLOG_COMPILER_HPP
