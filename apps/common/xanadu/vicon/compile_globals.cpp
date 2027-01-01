/**
 * @file compile_globals.cpp
 * @brief Vicon's `global` declarations, and what a file must keep to be a
 *        module of definitions.
 *
 * An import runs none of a module's statements, so a variable that only they
 * set has no value there. A `global name := e` has one wherever its file is
 * used: each global has a procedure of its own, which every read calls first
 * and which evaluates e unless the global was given a value already.
 *
 * Any other variable is a binding of the call that sets it, and goes when the
 * call returns. A global is a cell of the module, which every procedure reads
 * and writes. Backtracking leaves what `:=` gave it, and its first value, and
 * takes back a `<-`.
 */
#include "common/xanadu/vicon/compiler.hpp"

#include <algorithm>
#include <unordered_set>

#include "common/xanadu/vicon/ast_walk.hpp"

namespace xanadu::vicon {

using zigzag::CellRef;
using zigzag::vortex::OpcodeKind;

namespace {

std::unexpected<CompileFailure> refuse(std::string why,
                                       const SourceLocation loc) {
  return std::unexpected(
      CompileFailure{.code   = CompileError::UnsupportedConstruct,
                     .detail = std::move(why),
                     .loc    = loc});
}

/// @p name with the module it belongs to in front. No name holds a space.
std::string scoped(const std::string &scope, const std::string &name) {
  return scope.empty() ? name : scope + " " + name;
}

} // namespace

bool Compiler::isGlobal(const std::string &name) const {
  return globals_.contains(name) && !isParameter(name);
}

bool Compiler::isParameter(const std::string &name) const {
  return parametersOf_ &&
         std::ranges::contains(procParams_.at(*parametersOf_), name);
}

std::string Compiler::parameterName(const std::string &procedure,
                                    const std::string &name) const {
  return scoped(scope_, procedure + " " + name);
}

std::string Compiler::variableName(const std::string &name) const {
  if (isParameter(name)) return parameterName(*parametersOf_, name);
  return scoped(scope_, name);
}

std::optional<CellRef> Compiler::heldName(const std::string &name) const {
  if (const auto held = delayedName(name)) return held;
  if (isGlobal(name)) return globalCells_.at(name).value;
  return std::nullopt;
}

CellRef Compiler::emitHeldSet(const CellRef held, const CellRef value,
                              const CellRef next, const bool stays) {
  const CellRef set = mintOp(OpcodeKind::Value, "VICON_HELD_SET");
  core_.bindInput(set, held);
  core_.bindInput(set, plumbing().zero);
  core_.bindInput(set, plumbing().negOne);
  core_.bindInput(set, value);
  if (stays) core_.bindInput(set, mintScalar(zigzag::vortex::copyStands));
  spin(set, next);
  return set;
}

bool Compiler::startsLater(const std::string &name) const {
  // What a delayed expression read when it was made has its value.
  return isGlobal(name) && globals_.at(name)->initial && !delayedName(name);
}

std::optional<CellRef> Compiler::ensuringCall(const std::string &name) {
  if (!startsLater(name)) return std::nullopt;
  const auto reader = globalReader(name);
  if (delay_ != nullptr)
    delay_->calls.push_back(reader);
  else if (emitting_)
    procCalls_[*emitting_].push_back(reader);
  const CellRef call = mintOp(OpcodeKind::Call, "VICON_GLOBAL_READY");
  core_.bindInput(call, procTargets_.at(reader));
  return call;
}

CellRef Compiler::emitEnsured(const std::string &name, const CellRef next) {
  const auto call = ensuringCall(name);
  if (!call) return next;
  spin(*call, next);
  return *call;
}

CellRef Compiler::emitSettled(const std::string &name, const CellRef next,
                              const bool stays) {
  if (!startsLater(name)) return next;
  return emitHeldSet(globalCells_.at(name).given, plumbing().one, next, stays);
}

std::expected<void, CompileFailure>
Compiler::emitGlobal(const GlobalDecl &decl) {
  auto &arena             = core_.arena();
  const auto reader       = globalReader(decl.name);
  const std::size_t first = minted_.size();
  emitting_               = reader;
  procRes_                = procResultCells_.at(reader);

  // What it holds, handed back as a procedure's result is.
  const auto &cells      = globalCells_.at(decl.name);
  const CellRef read     = mintOp(OpcodeKind::Nop, "VICON_GLOBAL_READ");
  const Plumbing outer   = plumbing();
  plumbing().produceOut  = *procRes_;
  plumbing().produceCont = plumbing().retResolve;
  spin(read, emitDeliver(cells.value));
  plumbing_ = outer;

  CellRef entry = read;
  if (decl.initial) {
    const CellRef value = arena.makeCell();
    const CellRef depth = arena.makeCell();
    const CellRef skip  = mintOp(OpcodeKind::Branch, "VICON_GLOBAL_SKIP");
    const CellRef start = mintOp(OpcodeKind::ChoiceDepth, "VICON_GLOBAL_DEPTH");
    // Its first result alone: nothing resumes the rest.
    const CellRef cut  = mintOp(OpcodeKind::Cut, "VICON_GLOBAL_CUT");
    const CellRef done = mintOp(OpcodeKind::Jump, "VICON_GLOBAL_DONE");
    core_.bindInput(skip, cells.given);
    core_.bindInput(skip, opref(read));
    core_.bindOutput(start, depth);
    core_.bindInput(cut, depth);
    core_.bindInput(done, opref(read));
    const auto initial = emitScoped({decl.initial.get()}, [&] {
      return emitBounded(*decl.initial, value, cut);
    });
    if (!initial) return std::unexpected(initial.error());
    spin(skip, start);
    spin(start, *initial);
    spin(cut, emitHeldSet(cells.value, value, emitSettled(decl.name, done)));
    entry = skip;
  }
  procRes_.reset();
  emitting_.reset();
  procOps_[reader] = {first, minted_.size()};
  spin(procTargets_.at(reader), entry);
  return {};
}

std::expected<void, CompileFailure>
Compiler::checkGlobals(const Program &program) const {
  std::unordered_set<std::string> known;
  for (const auto &decl : program.globals) {
    if (!known.insert(decl.name).second)
      return refuse("global " + decl.name + " is declared twice", decl.loc);
    if (decl.name == "write" ||
        std::ranges::contains(program.procedures, decl.name, &ProcDecl::name))
      return refuse("global " + decl.name +
                        " clashes with the procedure of that name",
                    decl.loc);
  }
  return {};
}

std::expected<void, CompileFailure>
Compiler::checkStandsAlone(const Program &program) const {
  std::unordered_set<std::string> stated;
  for (const auto &statement : program.statements)
    if (statement)
      eachExpression(*statement, [&](const Expr &expr) {
        const auto *set = nameAssignment(expr);
        if (set == nullptr) return;
        const auto &name = std::get<EIdent>(set->left->node).name;
        if (!globals_.contains(name)) stated.insert(name);
      });
  if (stated.empty()) return {};
  std::optional<CompileFailure> found;
  const auto check = [&](const std::string &who, const Expr &expr,
                         std::unordered_set<std::string> &assigned) {
    eachUnsetRead(
        expr, assigned, [&](const std::string &name, const SourceLocation loc) {
          if (found || !stated.contains(name)) return;
          found = CompileFailure{
              .code = CompileError::UnsupportedConstruct,
              .detail =
                  who + " reads " + name +
                  ", which only a statement at the top of the file sets, and "
                  "an import runs none of those; declare it `global " +
                  name + " := ...`",
              .loc = loc};
        });
  };
  for (const auto &decl : program.procedures) {
    const auto who = "procedure " + decl.name;
    std::unordered_set<std::string> assigned{decl.params.begin(),
                                             decl.params.end()};
    for (const auto &standard : decl.defaults)
      if (standard) check(who, *standard, assigned);
    if (decl.body) check(who, *decl.body, assigned);
  }
  for (const auto &decl : program.globals)
    if (decl.initial) {
      std::unordered_set<std::string> assigned;
      check("global " + decl.name, *decl.initial, assigned);
    }
  if (found) return std::unexpected(*std::move(found));
  return {};
}

std::expected<void, CompileFailure>
Compiler::checkNames(const Program &program) const {
  using Names         = std::unordered_set<std::string>;
  const auto noteSets = [](const Expr &expr, Names &names) {
    eachExpression(expr, [&](const Expr &inner) {
      if (const auto *set = nameAssignment(inner))
        names.insert(std::get<EIdent>(set->left->node).name);
    });
  };
  // What every part of the file sees.
  // `_` is no variable: a call passes it where the callee is to answer.
  Names seen{"_"};
  for (const auto &decl : program.globals) seen.insert(decl.name);
  for (const auto &decl : program.procedures) seen.insert(decl.name);
  for (const auto &entry : imports_) seen.insert(entry.first);
  for (const auto &statement : program.statements)
    if (statement) noteSets(*statement, seen);

  std::optional<CompileFailure> found;
  const auto check = [&](const Expr &expr, const Names &own) {
    eachExpression(expr, [&](const Expr &inner) {
      const auto *read = std::get_if<EIdent>(&inner.node);
      if (found || read == nullptr || seen.contains(read->name) ||
          own.contains(read->name))
        return;
      found = CompileFailure{.code   = CompileError::UnboundIdentifier,
                             .detail = "nothing sets " + read->name +
                                       ", which is read here",
                             .loc = inner.loc};
    });
  };
  for (const auto &statement : program.statements)
    if (statement) check(*statement, {});
  for (const auto &decl : program.procedures) {
    Names own{decl.params.begin(), decl.params.end()};
    if (decl.body) noteSets(*decl.body, own);
    for (const auto &standard : decl.defaults)
      if (standard) noteSets(*standard, own);
    for (const auto &standard : decl.defaults)
      if (standard) check(*standard, own);
    if (decl.body) check(*decl.body, own);
  }
  for (const auto &decl : program.globals)
    if (decl.initial) {
      Names own;
      noteSets(*decl.initial, own);
      check(*decl.initial, own);
    }
  if (found) return std::unexpected(*std::move(found));
  return {};
}

} // namespace xanadu::vicon
