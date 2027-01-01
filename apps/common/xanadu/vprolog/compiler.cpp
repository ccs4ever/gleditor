/**
 * @file compiler.cpp
 * @brief Translates Prolog AST into Vortex / Vlog hyperstructural entities.
 */
#include "common/xanadu/vprolog/compiler.hpp"

#include <algorithm>
#include <cctype>
#include <format>
#include <functional>
#include <iterator>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "common/xanadu/shape_literal.hpp"
#include "common/xanadu/vortex/logic_compile.hpp"
#include "common/xanadu/vortex/module_builder.hpp"
#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/vortex/signed_call.hpp"
#include "common/xanadu/vortex/string_mark.hpp"
#include "common/xanadu/vprolog/library.hpp"
#include "common/xanadu/vprolog/parser.hpp"
#include "common/xanadu/vprolog/signature_terms.hpp"

namespace xanadu::vprolog {

Compiler::Compiler(zigzag::vortex::VortexCore &core,
                   zigzag::vortex::VortexVM &vm)
    : core_(core), vm_(vm), vlog_(core.vlog()), stdlib_(core, vm_) {
  if (&vm.core() != &core)
    throw std::invalid_argument("vprolog: the compiler's VM runs another core");
}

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
    std::vector<abi::PayloadBlock> payloads;
    if (const auto declared = signatures_.find(predicate.key);
        declared != signatures_.end())
      payloads.push_back(abi::signaturePayload(core_, declared->second));
    if (auto added = made->addExport({.key  = predicate.key,
                                      .kind = abi::SymbolKind::PredicateSet,
                                      .definition = *def,
                                      .logic      = abi::LogicDescriptor{},
                                      .payloads   = std::move(payloads)});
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
  if (usesLibrary_ && !isLibrary_) {
    const auto library = abi::recordedModuleId(core_, *dims, installLibrary());
    if (!library)
      return std::unexpected(
          abi::fault(zigzag::vortex::FaultKind::MissingModule,
                     "the Prolog library this module uses has no recorded id"));
    if (auto added = made->addDependency(*library, {}); !added)
      return std::unexpected(std::move(added.error()));
  }
  // Each imported module once, with a binding per imported name: the query
  // entry resolves these rows as it lowers a goal (OAF-23), so the link is
  // part of the module's identity and obeys revocation.
  std::vector<std::pair<abi::ModuleId, std::vector<abi::ImportBinding>>> deps;
  for (const auto &imported : imports_) {
    auto found = std::ranges::find_if(deps, [&](const auto &entry) {
      return entry.first == imported.target.id;
    });
    if (found == deps.end()) {
      deps.emplace_back(imported.target.id, std::vector<abi::ImportBinding>{});
      found = std::prev(deps.end());
    }
    found->second.push_back(
        {.remote     = imported.target.key,
         .localAlias = imported.written.local == imported.written.name
                           ? std::nullopt
                           : std::optional{imported.written.local},
         .signature  = imported.written.signature.empty()
                           ? std::nullopt
                           : std::optional{imported.written.signature}});
  }
  for (const auto &[module, bindings] : deps)
    if (auto added = made->addDependency(module, bindings); !added)
      return std::unexpected(std::move(added.error()));
  return made;
}

zigzag::CellRef Compiler::installLibrary() {
  namespace abi = zigzag::vortex::abi;
  if (const auto installed = abi::findModuleByPath(core_, kLibraryPath))
    return *installed;
  Compiler library(core_, vm_);
  library.isLibrary_ = true;
  Parser parser(librarySource());
  library.compileProgram(parser.parseProgram());
  const auto done = [](auto result) {
    if (!result)
      throw std::logic_error("installing the Prolog library: " +
                             result.error().message);
    return *std::move(result);
  };
  auto made        = done(library.moduleOf(std::string{kLibraryPath}, "1"));
  const auto built = done(made.build());
  return done(abi::publishModule(core_, built.module));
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
    usesLibrary_ = usesLibrary_ || isLibraryPredicate(atom->name);
    // `[]` is Prolog's empty list. Lower it to Vlog's structural nil so a
    // user string "[]" stays an ordinary atom and every frontend reads the
    // same list terminator.
    if (atom->name == "[]") return vlog_.makeNil();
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
    const auto cell = core_.arena().makeCell(str->value);
    zigzag::vortex::markString(core_, cell);
    return cell;
  }

  if (term.isList()) {
    return lowerTerm(term.canonicalizeList(), varMap);
  }

  if (const auto *comp = term.asCompound()) {
    usesLibrary_ = usesLibrary_ || isLibraryPredicate(comp->functor);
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
      zigzag::vortex::logic::isLibraryGoal(key) ||
      (functor.starts_with('$') && !isLibrary_)) {
    throw zigzag::vortex::logic::LogicRefusal("cannot redefine builtin " +
                                              key.display());
  }

  const auto answering       = answeringFunction(clause);
  const auto [head, body, _] = expanded(answering.head, answering.body);

  zigzag::CellRef predCell = getOrCreatePredicate(functor, arity);

  std::unordered_map<std::string, zigzag::CellRef> varMap;
  zigzag::CellRef headCell = lowerTerm(head, varMap);

  std::vector<zigzag::CellRef> bodyGoals;
  bodyGoals.reserve(body.size());
  for (const auto &b : body) {
    bodyGoals.push_back(lowerTerm(b, varMap));
  }

  zigzag::CellRef clauseCell = core_.arena().makeCell();
  zigzag::expectWritten(
      core_.arena().link(clauseCell, core_.dims().grab, false, headCell));

  std::optional<zigzag::CellRef> prevGoal;
  for (zigzag::CellRef goal : bodyGoals) {
    if (!prevGoal) {
      zigzag::expectWritten(
          core_.arena().link(clauseCell, core_.dims().spin, false, goal));
    } else {
      zigzag::expectWritten(
          core_.arena().link(*prevGoal, core_.dims().spin, false, goal));
    }
    prevGoal = goal;
  }

  zigzag::CellRef end = vlog_.endOfRank(predCell, core_.dims().clause, false);
  zigzag::expectWritten(
      core_.arena().link(end, core_.dims().clause, false, clauseCell));

  return clauseCell;
}

void Compiler::compileProgram(const Program &program) {
  const auto directive = [](const Clause &clause, const std::string_view name) {
    if (!clause.isDirective || clause.body.size() != 1) return false;
    const auto *goal = clause.body.front().asCompound();
    return goal != nullptr && goal->functor == name;
  };
  // They change how the clauses compile, so they come first.
  for (const auto &clause : program.clauses)
    if (directive(clause, "signature")) signatureDirective(clause);
  for (const auto &clause : program.clauses) {
    if (directive(clause, "signature")) continue;
    if (directive(clause, "import")) importDirective(clause);
    // Left out in silence, it would look as if it had run.
    else if (clause.isDirective)
      throw zigzag::vortex::logic::LogicRefusal(std::format(
          "line {}: `{}` is no directive here, and no goal of a file runs; the "
          "directives are `:- import(...).` and `:- signature(...).`",
          clause.loc.line, formatClause(clause)));
    else
      compileClause(clause);
  }
  for (const auto &[key, signature] : signatures_)
    if (!predicateIndex_.contains(key))
      throw zigzag::vortex::logic::LogicRefusal(
          "signature: the program has no clause of " + key.display());
  for (const auto &imported : imports_)
    for (const auto &predicate : predicates_)
      if (predicate.key.name == imported.key.name)
        throw zigzag::vortex::logic::LogicRefusal(
            "import of " + imported.key.name + " from \"" +
            imported.target.path + "\" clashes with the predicate " +
            predicate.key.display());
  if (usesLibrary_ && !isLibrary_) installLibrary();
}

void Compiler::signatureDirective(const Clause &directive) {
  namespace logic   = zigzag::vortex::logic;
  using Kind        = zigzag::vortex::abi::SignatureType::Kind;
  const auto refuse = [](const std::string &why) {
    throw logic::LogicRefusal("signature: " + why);
  };
  const auto &goal = *directive.body.front().asCompound();
  const auto *head =
      goal.args.size() == 1 ? goal.args.front().asCompound() : nullptr;
  if (head == nullptr)
    refuse("write :- signature(name(int, int)), a type for each argument");
  const logic::PredicateKey key{head->functor, head->args.size()};
  if (predicateIndex_.contains(key))
    refuse(key.display() + " has clauses already");
  auto signature = signatureOf(*head);
  // Only the answer itself is made a function, so one inside it would stay
  // the goal it is.
  const auto holdsFunction =
      [](this const auto &self,
         const zigzag::vortex::abi::SignatureType &type) -> bool {
    return type.kind == Kind::Function || std::ranges::any_of(type.parts, self);
  };
  const auto &answer = signature.answer;
  if (answer.kind == Kind::Function ? holdsFunction(answer.parts.back())
                                    : holdsFunction(answer))
    refuse(key.display() + " answers a function inside its answer; declare "
                           "the predicate that answers that one");
  if (!signatures_.emplace(key, std::move(signature)).second)
    refuse("duplicate signature of " + key.display());
}

Clause Compiler::answeringFunction(const Clause &clause) const {
  using Kind       = zigzag::vortex::abi::SignatureType::Kind;
  const auto *head = clause.head.asCompound();
  if (head == nullptr) return clause;
  const auto declared = signatures_.find({head->functor, head->args.size()});
  if (declared == signatures_.end() ||
      declared->second.answer.kind != Kind::Function)
    return clause;
  const auto &parts = declared->second.answer.parts;
  // A name no program can write.
  const Term function{Var{.name = "$Function", .isAnonymous = false}};
  Clause out   = clause;
  auto changed = *head;
  const Term goal{std::exchange(changed.args.back(), function)};
  out.head = Term{std::move(changed)};
  out.body.emplace_back(Compound{
      .functor = std::string{zigzag::vortex::logic::kMakeFunction},
      .args = {goal, Term{Number{static_cast<std::int64_t>(parts.size() - 1)}},
               Term{Number{std::int64_t{parts.back().kind == Kind::Bool}}},
               function}});
  return out;
}

ExpandedClause Compiler::expanded(const Term &head,
                                  const std::vector<Term> &body) {
  auto out = expandLiterals(head, body);
  List names;
  for (const auto &routine : out.routines) {
    const auto local = ShapeRoutines::local(routine);
    if (!std::ranges::contains(imports_, local, [](const Import &imported) {
          return imported.key.name;
        }))
      names.elements.emplace_back(
          Compound{.functor = "as", .args = {Atom{routine}, Atom{local}}});
  }
  if (!names.elements.empty())
    importDirective(
        {.head        = {},
         .body        = {Compound{
                    .functor = "import",
                    .args = {String{std::string{shapeModulePath}}, std::move(names)}}},
         .isDirective = true});
  return out;
}

void Compiler::importDirective(const Clause &directive) {
  namespace abi     = zigzag::vortex::abi;
  namespace logic   = zigzag::vortex::logic;
  const auto &goal  = *directive.body.front().asCompound();
  const auto refuse = [](const std::string &why) {
    throw logic::LogicRefusal("import: " + why);
  };
  if (goal.args.size() != 2)
    refuse("write :- import(\"path\", [name, ...]). or as(name, local, "
           "\"Int -> Int\") for a name");
  std::string path;
  if (const auto *text = goal.args[0].asString())
    path = text->value;
  else if (const auto *atom = goal.args[0].asAtom())
    path = atom->name;
  else
    refuse("the module path is a string or an atom");
  std::vector<abi::ImportedName> names;
  const auto nameOf = [&](const Term &term) {
    if (const auto *atom = term.asAtom()) return abi::ImportedName{atom->name};
    const auto *as = term.asCompound();
    if (as == nullptr || as->functor != "as" || as->args.size() < 2 ||
        as->args.size() > 3)
      refuse("each imported name is an atom, or as(name, local) or "
             "as(name, local, \"Int -> Int\")");
    const auto *exported = as->args[0].asAtom();
    const auto *local    = as->args[1].asAtom();
    if (const auto *typed = as->args[1].asCompound();
        exported != nullptr && typed != nullptr && as->args.size() == 2) {
      abi::ImportedName out{exported->name};
      out.local     = typed->functor;
      out.signature = abi::signatureText(signatureOf(*typed));
      return out;
    }
    const auto *signature =
        as->args.size() == 3 ? as->args[2].asString() : nullptr;
    if (exported == nullptr || local == nullptr ||
        (as->args.size() == 3 && signature == nullptr))
      refuse("as(name, local, \"Int -> Int\") takes two atoms and a string");
    abi::ImportedName out{exported->name};
    out.local = local->name;
    if (signature != nullptr) out.signature = signature->value;
    return out;
  };
  const Term list =
      goal.args[1].isList() ? goal.args[1].canonicalizeList() : goal.args[1];
  if (const auto *one = list.asAtom(); one != nullptr && one->name != "[]")
    names.emplace_back(one->name);
  for (const Term *cell = &list; const auto *pair = cell->asCompound();) {
    if (pair->functor != "." || pair->args.size() != 2) break;
    names.push_back(nameOf(pair->args[0]));
    cell = &pair->args[1];
  }
  if (names.empty()) refuse("name at least one export of \"" + path + "\"");
  for (const auto &written : names) {
    const auto &name = written.local;
    auto target = abi::findImportTarget(vm_, path, abi::ExportKey{written.name},
                                        "this program");
    if (!target)
      refuse(name + " from \"" + path + "\": " + target.error().message);
    if (std::ranges::any_of(imports_, [&](const Import &imported) {
          return imported.key.name == name;
        }))
      refuse("duplicate import of " + name);
    // A predicate's name brings each arity it is exported at.
    std::vector<abi::ImportTarget> targets{*target};
    std::ranges::copy(target->overloads, std::back_inserter(targets));
    if (!written.signature.empty()) {
      const auto signature = abi::parseSignature(written.signature);
      if (!signature) refuse(name + ": " + signature.error());
      auto one = abi::findSignedTarget(vm_, path, written.name, *signature,
                                       "this program");
      if (!one) refuse(name + " from \"" + path + "\": " + one.error().message);
      targets = {*std::move(one)};
    }
    for (auto &each : targets) {
      auto link = each.link;
      if (!written.signature.empty()) {
        // Image code needs a link of the solve's own (logicContext); this
        // frame is made for its shape and its refusals.
        const auto made = abi::signLink(
            core_, vm_,
            {.link   = each.link,
             .holder = each.link.image ? std::optional{core_.arena().makeCell()}
                                       : std::nullopt,
             .exported = each.signature,
             .name     = name + " from \"" + path + "\""},
            written.signature);
        if (!made)
          refuse(name + " from \"" + path + "\": " + made.error().message);
        link = made->link;
      }
      auto predicate = logic::foreignPredicateOf(vm_, link, path + " " + name);
      if (!predicate)
        refuse(name + " from \"" + path +
               "\" takes a varying argument list or answers on more than one "
               "port; an import calls one of a fixed arity");
      predicate->whole = !written.signature.empty();
      auto signature   = each.signature;
      if (auto own = abi::parseSignature(written.signature);
          own && predicate->whole)
        signature = std::move(*own);

      if (signature)
        for (const auto &parameter : signature->parameters)
          predicate->parameters.push_back(parameter.type);
      imports_.push_back({.key       = logic::foreignKey(name, link),
                          .target    = std::move(each),
                          .predicate = std::move(*predicate),
                          .written   = written});
    }
  }
}

zigzag::vortex::logic::CompileContext Compiler::logicContext() {
  const auto custom = customPredicates();
  auto context      = stdlib_.makeLogicContext(custom);
  for (const auto &imported : imports_) {
    // A plain run calls image code through a link site of its own, in a
    // scratch instance made for each solve (a module's goals are linked by
    // the context, through its manifest).
    auto predicate    = imported.predicate;
    const auto refuse = [&](const std::string &why) {
      throw zigzag::vortex::logic::LogicRefusal(
          "import: " + imported.key.name + " from \"" + imported.target.path +
          "\": " + why);
    };
    if (!imported.target.link.image) {
      if (auto ready =
              zigzag::vortex::abi::preparePlainCall(vm_, imported.target);
          !ready)
        refuse(ready.error().message);
    } else if (!predicate.binding) {
      auto site = zigzag::vortex::abi::plainImageLink(vm_, imported.target);
      if (!site) refuse(site.error().message);
      if (predicate.whole) {
        const auto made = zigzag::vortex::abi::signLink(
            core_, vm_,
            {.link     = imported.target.link,
             .holder   = *site,
             .exported = imported.target.signature,
             .name =
                 imported.key.name + " from \"" + imported.target.path + "\""},
            imported.written.signature);
        if (!made) refuse(made.error().message);
        predicate.descriptor = made->link.descriptor;
      } else {
        predicate.binding = vm_.core().referenceTarget(*site);
      }
    }
    context.foreign.insert_or_assign(imported.key, std::move(predicate));
  }
  return context;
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

  for (const auto &term : queryTerms) collectNames(term);
  for (const auto &term : expanded({}, queryTerms).body) {
    zigzag::CellRef goalCell = lowerTerm(term, varMap);
    result.goals.push_back(goalCell);
  }

  if (!result.goals.empty()) {
    result.primaryGoal = result.goals[0];
  }
  if (usesLibrary_) installLibrary();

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
Compiler::solve(const CompiledQuery &query, std::size_t maxSolutions) {
  std::vector<zigzag::vortex::LogicSolution> solutions;
  eachSolution(
      query,
      [&](const zigzag::vortex::LogicSolution &solution) {
        solutions.push_back(solution);
        return true;
      },
      maxSolutions);
  return solutions;
}

void Compiler::eachSolution(
    const CompiledQuery &query,
    const std::function<bool(const zigzag::vortex::LogicSolution &)>
        &onSolution,
    const std::size_t maxSolutions) {
  auto context = logicContext();
  zigzag::vortex::logic::compileAndRunQuery(context, query.goals, onSolution,
                                            maxSolutions);
}

bool Compiler::solveOnce(const CompiledQuery &query) {
  bool found = false;
  eachSolution(
      query,
      [&](const zigzag::vortex::LogicSolution &) {
        found = true;
        return false;
      },
      1);
  return found;
}

} // namespace xanadu::vprolog
