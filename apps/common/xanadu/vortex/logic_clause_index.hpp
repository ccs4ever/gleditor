/**
 * @file logic_clause_index.hpp
 * @brief First-argument index of a predicate's program clauses.
 *
 * A predicate of many clauses (a fact database) is not compiled clause by
 * clause. Its frame asks one host accessor, a relation provider read through
 * `RelationNext`, for the next clause whose first argument can unify with the
 * goal's. The provider answers from a table built once per module instance:
 *
 *  - a clause that is a ground fact is answered as its head's argument cells,
 *    which the frame unifies with its own arguments. Nothing is compiled for
 *    it, so a fact costs no ops.
 *  - any other clause (a rule, or a fact with a variable) is compiled as it
 *    always was, as one branch of the frame, and the provider names it by its
 *    number among those.
 *
 * Candidates come in clause order. The provider says whether more follow, so
 * the frame pushes its retry `Choice` only then: a first argument that
 * matches one clause leaves no choice point.
 *
 * Keys are 64-bit hashes of an atom or functor with its arity, or of an
 * integer. A hash collision only adds a candidate that fails to unify; a first
 * argument the index cannot classify (a variable, a float, a Boolean, a record
 * with named fields) is a wildcard on either side. So the index never drops a
 * clause that could unify.
 */
#ifndef COMMON_XANADU_VORTEX_LOGIC_CLAUSE_INDEX_HPP
#define COMMON_XANADU_VORTEX_LOGIC_CLAUSE_INDEX_HPP

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "common/xanadu/vortex/logic_compile.hpp"

namespace zigzag::vortex::logic {

/// A predicate with fewer program clauses than this keeps its plain retry
/// chain, where an index costs more than it saves.
inline constexpr std::size_t kMinIndexedClauses = 16;
/// The most clauses of an indexed predicate that are compiled (rules and facts
/// with variables). More than this and the predicate keeps its retry chain.
inline constexpr std::size_t kMaxCompiledClauses = 32;

/// The table of one predicate's clauses by first argument.
class ClauseIndex {
public:
  struct Slot {
    /// The clause cell, and its head.
    CellRef clause{};
    CellRef head{};
    /// -1 for a ground fact the provider answers itself; otherwise the
    /// number of this clause among those the frame compiles.
    std::int32_t rule{-1};
  };

  /// The relation name the frame's `RelationNext` names. Unique to this
  /// predicate's first clause.
  std::string relation;
  std::size_t arity{};
  /// By clause order.
  std::vector<Slot> slots;
  /// (key hash, clause ordinal) of each clause with a classifiable first
  /// argument, sorted: one key's clauses are a run in clause order.
  std::vector<std::pair<std::uint64_t, std::uint32_t>> keyed;
  /// Clauses whose first argument is a wildcard, in clause order.
  std::vector<std::uint32_t> wild;
  /// The clauses the frame compiles, by rule number.
  std::vector<CellRef> rules;
};

/// What a module instance remembers of its predicates between queries: the
/// clauses of each, and their index when it has one. Clause chains are
/// written at install and not changed, so an entry stays right for the
/// lifetime of the context or instance that owns the cache.
class ClauseIndexCache {
public:
  struct Entry {
    std::vector<CellRef> clauses;
    std::shared_ptr<ClauseIndex> index;
    bool judged{false};
  };
  std::unordered_map<PredicateKey, Entry, PredicateKeyHash> entries;
  /// Every index made, for the relation hook to answer for.
  std::vector<std::shared_ptr<ClauseIndex>> indexes;
};

} // namespace zigzag::vortex::logic

#endif // COMMON_XANADU_VORTEX_LOGIC_CLAUSE_INDEX_HPP
