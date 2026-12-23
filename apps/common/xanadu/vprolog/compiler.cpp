/**
 * @file compiler.cpp
 * @brief Translates Prolog AST into Vortex / Vlog hyperstructural entities.
 */
#include "common/xanadu/vprolog/compiler.hpp"

#include <algorithm>
#include <cctype>
#include <functional>
#include <stdexcept>

#include "common/xanadu/vortex/logic_compile.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vprolog/parser.hpp"

namespace xanadu::vprolog {

Compiler::Compiler(zigzag::vortex::VortexCore &core)
    : core_(core), vm_(core), vlog_(core.vlog()), stdlib_(core, vm_) {}

zigzag::CellRef Compiler::getOrCreatePredicate(std::string_view functor,
                                               std::size_t arity) {
  zigzag::vortex::logic::PredicateKey key{std::string{functor}, arity};
  if (const auto found = predicateIndex_.find(key);
      found != predicateIndex_.end())
    return predicates_[found->second].cell;
  const zigzag::CellRef cell = core_.arena().makeCell(functor);
  predicateIndex_.emplace(key, predicates_.size());
  predicates_.push_back({.key = std::move(key), .cell = cell});
  return cell;
}

std::vector<zigzag::CellRef> Compiler::customPredicates() const {
  std::vector<zigzag::CellRef> cells;
  cells.reserve(predicates_.size());
  for (const auto &predicate : predicates_) cells.push_back(predicate.cell);
  return cells;
}

zigzag::vortex::abi::Result<zigzag::vortex::abi::ModuleBuilder>
Compiler::moduleOf(std::string path, std::string versionLabel) {
  namespace abi = zigzag::vortex::abi;
  auto made     = abi::ModuleBuilder::create(core_, std::move(path),
                                             std::move(versionLabel));
  if (!made) return std::unexpected(std::move(made.error()));
  for (const auto &predicate : predicates_) {
    auto def = made->addDefinition(predicate.cell);
    if (!def) return std::unexpected(std::move(def.error()));
    if (auto added = made->addExport({.key  = predicate.key,
                                      .kind = abi::SymbolKind::PredicateSet,
                                      .definition = *def,
                                      .logic      = abi::LogicDescriptor{}});
        !added)
      return std::unexpected(std::move(added.error()));
  }
  // std:logic is an ordinary dependency (§11.5): the generation this
  // compiler's stdlib installed, by its exact id.
  const auto dims = abi::findModuleDimensions(core_);
  const auto logic =
      dims ? abi::findModuleByPath(core_, "std:logic") : std::nullopt;
  const auto id =
      logic ? abi::recordedModuleId(core_, *dims, *logic) : std::nullopt;
  if (!id)
    return std::unexpected(abi::fault(
        zigzag::vortex::FaultKind::MissingModule,
        "a Vprolog module depends on std:logic, which this core lacks"));
  if (auto added = made->addDependency(*id, {}); !added)
    return std::unexpected(std::move(added.error()));
  return made;
}

zigzag::CellRef
Compiler::lowerTerm(const Term &term,
                    std::unordered_map<std::string, zigzag::CellRef> &varMap) {
  if (const auto *var = term.asVar()) {
    if (var->isAnonymous) {
      return vlog_.makeVar();
    }
    auto it = varMap.find(var->name);
    if (it != varMap.end()) {
      return it->second;
    }
    zigzag::CellRef freshVar = vlog_.makeVar();
    vlog_.nameVar(freshVar, var->name);
    varMap[var->name] = freshVar;
    return freshVar;
  }

  if (const auto *atom = term.asAtom()) {
    return core_.arena().makeCell(atom->name);
  }

  if (const auto *num = term.asNumber()) {
    if (num->isFloat()) {
      return core_.arena().makeScalarCell(num->asFloat());
    }
    return core_.arena().makeScalarCell(num->asInt());
  }

  if (const auto *ref = term.asReference()) {
    // A typed number is only a request: it becomes a reference when the arena
    // holds that cell, and is refused by name otherwise, never stored as an
    // integer that merely looks like a cell.
    if (const auto made = core_.arena().makeReference(ref->cell)) return *made;
    throw zigzag::vortex::logic::LogicRefusal(
        "reference #" + std::to_string(ref->cell) +
        " names a cell the arena does not hold");
  }

  if (const auto *str = term.asString()) {
    return core_.arena().makeCell(str->value);
  }

  if (term.isList()) {
    return lowerTerm(term.canonicalizeList(), varMap);
  }

  if (const auto *comp = term.asCompound()) {
    std::vector<zigzag::CellRef> loweredArgs;
    loweredArgs.reserve(comp->args.size());
    for (const auto &arg : comp->args) {
      loweredArgs.push_back(lowerTerm(arg, varMap));
    }
    return vlog_.makeTerm(comp->functor, loweredArgs);
  }

  throw std::invalid_argument("unsupported Prolog term");
}

std::optional<zigzag::CellRef> Compiler::compileClause(const Clause &clause) {
  if (clause.isDirective || clause.isQuery) {
    return std::nullopt;
  }

  std::string functor;
  std::size_t arity = 0;

  if (const auto *comp = clause.head.asCompound()) {
    functor = comp->functor;
    arity   = comp->args.size();
  } else if (const auto *atom = clause.head.asAtom()) {
    functor = atom->name;
    arity   = 0;
  } else {
    return std::nullopt;
  }

  // A clause for a lowered builtin would never be consulted (the builtin is
  // emitted first), so accepting it silently is a lie; '$'-prefixed names are
  // the compiler's own internal predicates.
  const zigzag::vortex::logic::PredicateKey key{functor, arity};
  if (zigzag::vortex::logic::isControlBuiltin(key) ||
      functor.starts_with('$')) {
    throw zigzag::vortex::logic::LogicRefusal("cannot redefine builtin " +
                                              key.display());
  }

  zigzag::CellRef predCell = getOrCreatePredicate(functor, arity);

  std::unordered_map<std::string, zigzag::CellRef> varMap;
  zigzag::CellRef headCell = lowerTerm(clause.head, varMap);

  std::vector<zigzag::CellRef> bodyGoals;
  bodyGoals.reserve(clause.body.size());
  for (const auto &b : clause.body) {
    bodyGoals.push_back(lowerTerm(b, varMap));
  }

  zigzag::CellRef clauseCell = core_.arena().makeCell();
  zigzag::expectWritten(
      core_.arena().link(clauseCell, core_.dims().grab, false, headCell));

  zigzag::CellRef prevGoal = zigzag::noCell;
  for (zigzag::CellRef goal : bodyGoals) {
    if (prevGoal == zigzag::noCell) {
      zigzag::expectWritten(
          core_.arena().link(clauseCell, core_.dims().spin, false, goal));
    } else {
      zigzag::expectWritten(
          core_.arena().link(prevGoal, core_.dims().spin, false, goal));
    }
    prevGoal = goal;
  }

  zigzag::CellRef end = vlog_.endOfRank(predCell, core_.dims().clause, false);
  zigzag::expectWritten(
      core_.arena().link(end, core_.dims().clause, false, clauseCell));

  return clauseCell;
}

void Compiler::compileProgram(const Program &program) {
  for (const auto &clause : program.clauses) {
    compileClause(clause);
  }
}

CompiledQuery Compiler::compileQuery(const Clause &queryClause) {
  CompiledQuery result;
  std::unordered_map<std::string, zigzag::CellRef> varMap;
  std::vector<std::string> varNames;

  std::vector<Term> queryTerms;
  if (queryClause.isQuery) {
    queryTerms = queryClause.body;
  } else {
    if (!queryClause.head.isAtom() || queryClause.head.asAtom()->name != "[]") {
      queryTerms.push_back(queryClause.head);
    }
    for (const auto &g : queryClause.body) {
      queryTerms.push_back(g);
    }
  }

  std::function<void(const Term &)> collectNames = [&](const Term &t) {
    if (const auto *v = t.asVar()) {
      if (!v->isAnonymous &&
          std::ranges::find(varNames, v->name) == varNames.end()) {
        varNames.push_back(v->name);
      }
    } else if (const auto *c = t.asCompound()) {
      for (const auto &arg : c->args) {
        collectNames(arg);
      }
    } else if (const auto *l = t.asList()) {
      for (const auto &elem : l->elements) {
        collectNames(elem);
      }
      if (l->tail) {
        collectNames(*l->tail);
      }
    }
  };

  for (const auto &term : queryTerms) {
    collectNames(term);
    zigzag::CellRef goalCell = lowerTerm(term, varMap);
    result.goals.push_back(goalCell);
  }

  if (!result.goals.empty()) {
    result.primaryGoal = result.goals[0];
  }

  for (const auto &name : varNames) {
    auto it = varMap.find(name);
    if (it != varMap.end()) {
      result.variables.emplace_back(name, it->second);
    }
  }

  return result;
}

CompiledQuery Compiler::compileQuery(std::string_view queryString) {
  std::string s(queryString);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' ||
                        s.back() == '\r' || s.back() == '\n')) {
    s.pop_back();
  }
  if (!s.empty() && s.back() != '.') {
    s.push_back('.');
  }
  std::size_t start = 0;
  while (start < s.size() && (s[start] == ' ' || s[start] == '\t' ||
                              s[start] == '\r' || s[start] == '\n')) {
    start++;
  }
  if (start < s.size() &&
      (s.compare(start, 2, "?-") != 0 && s.compare(start, 2, ":-") != 0)) {
    s = "?- " + s.substr(start);
  } else if (start > 0) {
    s = s.substr(start);
  }

  Parser parser(s);
  Clause cl = parser.parseClause();
  return compileQuery(cl);
}

std::vector<zigzag::vortex::LogicSolution>
Compiler::solve(const CompiledQuery &query,
                 const std::optional<std::size_t> maxSolutions) {
  return stdlib_.solveQuery(query.goals, customPredicates(), maxSolutions);
}

bool Compiler::solveOnce(const CompiledQuery &query) {
  return stdlib_.solveOnce(query.goals, customPredicates());
}

} // namespace xanadu::vprolog
