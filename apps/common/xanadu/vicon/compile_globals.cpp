/**
 * @file compile_globals.cpp
 * @brief Vicon's `global` declarations, and what a file must keep to be a
 *        module of definitions.
 *
 * An import runs none of a module's statements, so a variable that only they
 * set has no value there. A `global name := e` has one wherever its file is
 * used: each global has a procedure of its own, which every read calls first
 * and which evaluates e unless the global was given a value already. A global
 * is a binding like any other, so backtracking takes back what it was given
 * since, its first value too, which the next read then works out again.
 */
#include "common/xanadu/vicon/compiler.hpp"

#include <algorithm>
#include <unordered_set>

#include "common/xanadu/vicon/ast_walk.hpp"

namespace xanadu::vicon {

using zigzag::CellRef;
using zigzag::vortex::OpcodeKind;

namespace {

/// The variable that says the global @p name was given a value.
std::string markOf(const std::string &variable) { return "set " + variable; }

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
  return scoped(scope_, isGlobal(name) ? globalReader(name) : name);
}

std::optional<CellRef> Compiler::ensuringCall(const std::string &name) {
  if (!isGlobal(name) || !globals_.at(name)->initial) return std::nullopt;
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

CellRef Compiler::emitSettled(const std::string &name, const CellRef next) {
  if (!isGlobal(name) || !globals_.at(name)->initial) return next;
  const CellRef mark = mintOp(OpcodeKind::Bind, "VICON_GLOBAL_SET");
  core_.bindInput(mark, core_.arena().makeCell(markOf(variableName(name))));
  core_.bindInput(mark, plumbing().one);
  core_.bindInput(mark, plumbing().one);
  spin(mark, next);
  return mark;
}

std::expected<void, CompileFailure>
Compiler::emitGlobal(const GlobalDecl &decl) {
  auto &arena             = core_.arena();
  const auto reader       = globalReader(decl.name);
  const std::size_t first = minted_.size();
  emitting_               = reader;
  procRes_                = procResultCells_.at(reader);

  // What it holds, handed back as a procedure's result is.
  const CellRef held = arena.makeCell();
  const CellRef read = mintOp(OpcodeKind::Resolve, "VICON_GLOBAL_READ");
  core_.bindInput(read, arena.makeCell(variableName(decl.name)));
  core_.bindOutput(read, held);
  const Plumbing outer   = plumbing();
  plumbing().produceOut  = *procRes_;
  plumbing().produceCont = plumbing().retResolve;
  spin(read, emitDeliver(held));
  plumbing_ = outer;

  CellRef entry = read;
  if (decl.initial) {
    const CellRef known = arena.makeCell();
    const CellRef value = arena.makeCell();
    const CellRef depth = arena.makeCell();
    const CellRef look  = mintOp(OpcodeKind::Resolve, "VICON_GLOBAL_KNOWN");
    const CellRef skip  = mintOp(OpcodeKind::Branch, "VICON_GLOBAL_SKIP");
    const CellRef start = mintOp(OpcodeKind::ChoiceDepth, "VICON_GLOBAL_DEPTH");
    // Its first result alone: nothing resumes the rest.
    const CellRef cut  = mintOp(OpcodeKind::Cut, "VICON_GLOBAL_CUT");
    const CellRef bind = mintOp(OpcodeKind::Bind, "VICON_GLOBAL_INIT");
    const CellRef done = mintOp(OpcodeKind::Jump, "VICON_GLOBAL_DONE");
    core_.bindInput(look, arena.makeCell(markOf(variableName(decl.name))));
    core_.bindOutput(look, known);
    core_.bindInput(skip, known);
    core_.bindInput(skip, opref(read));
    core_.bindOutput(start, depth);
    core_.bindInput(cut, depth);
    core_.bindInput(bind, arena.makeCell(variableName(decl.name)));
    core_.bindInput(bind, value);
    core_.bindInput(bind, plumbing().one);
    core_.bindInput(done, opref(read));
    const auto initial = emitBounded(*decl.initial, value, cut);
    if (!initial) return std::unexpected(initial.error());
    spin(look, skip);
    spin(skip, start);
    spin(start, *initial);
    spin(cut, bind);
    spin(bind, emitSettled(decl.name, done));
    entry = look;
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
        const auto *set = std::get_if<EBinary>(&expr.node);
        if (set == nullptr || (set->op != EBinary::Op::Assign &&
                               set->op != EBinary::Op::RevAssign))
          return;
        if (const auto *name = std::get_if<EIdent>(&set->left->node);
            name != nullptr && !globals_.contains(name->name))
          stated.insert(name->name);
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

} // namespace xanadu::vicon
