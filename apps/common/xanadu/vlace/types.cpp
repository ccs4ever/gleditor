/**
 * @file types.cpp
 * @brief Hindley-Milner inference for vlace (§5.5).
 */
#include "common/xanadu/vlace/types.hpp"
#include "common/xanadu/vlace/exhaustive.hpp"

#include <algorithm>
#include <cctype>
#include <format>
#include <functional>
#include <initializer_list>
#include <ranges>
#include <set>
#include <string_view>
#include <utility>

namespace xanadu::vlace {

namespace {
std::unexpected<TypeError> terr(CompileError code, std::string detail,
                                SourceLocation loc) {
  return std::unexpected(
      TypeError{.code = code, .detail = std::move(detail), .loc = loc});
}
} // namespace

TypeChecker::TypeChecker() {
  // Built-in list + bool constructors so Nil/Cons/True/False type-check even
  // without an explicit `data` decl (they are the prelude ADTs, §4.6/§7.4).
  // List a = Nil | Cons a (List a)
  const int a        = nextVar_++;
  auto av            = std::make_shared<Ty>();
  av->kind           = Ty::Kind::Var;
  av->varId          = a;
  dataCtors_["List"] = {"Nil", "Cons"};
  ctorData_["Nil"]   = "List";
  ctorData_["Cons"]  = "List";
  // Nil : forall a. List a
  {
    Scheme s;
    s.vars        = {a};
    s.body        = tyList(av);
    ctors_["Nil"] = s;
  }
  // Cons : forall a. a -> List a -> List a
  {
    Scheme s;
    s.vars         = {a};
    s.body         = tyFun(av, tyFun(tyList(av), tyList(av)));
    ctors_["Cons"] = s;
  }
  dataCtors_["Bool"] = {"False", "True"};
  ctorData_["False"] = "Bool";
  ctorData_["True"]  = "Bool";
  ctors_["False"]    = Scheme{.vars = {}, .body = tyBool()};
  ctors_["True"]     = Scheme{.vars = {}, .body = tyBool()};

  // Option a = None | Some a   (§6.6 recoverable absence)
  {
    const int o          = nextVar_++;
    auto ov              = std::make_shared<Ty>();
    ov->kind             = Ty::Kind::Var;
    ov->varId            = o;
    dataCtors_["Option"] = {"None", "Some"};
    ctorData_["None"]    = "Option";
    ctorData_["Some"]    = "Option";
    ctors_["None"]       = Scheme{.vars = {o}, .body = tyOption(ov)};
    ctors_["Some"]       = Scheme{.vars = {o}, .body = tyFun(ov, tyOption(ov))};
  }
  // Result e a = Err e | Ok a   (§6.6 recoverable failure)
  {
    const int ev         = nextVar_++;
    const int av         = nextVar_++;
    auto evt             = std::make_shared<Ty>();
    evt->kind            = Ty::Kind::Var;
    evt->varId           = ev;
    auto avt             = std::make_shared<Ty>();
    avt->kind            = Ty::Kind::Var;
    avt->varId           = av;
    dataCtors_["Result"] = {"Err", "Ok"};
    ctorData_["Err"]     = "Result";
    ctorData_["Ok"]      = "Result";
    ctors_["Err"] =
        Scheme{.vars = {ev, av}, .body = tyFun(evt, tyResult(evt, avt))};
    ctors_["Ok"] =
        Scheme{.vars = {ev, av}, .body = tyFun(avt, tyResult(evt, avt))};
  }

  // Unit -- an arity-0 ctor the runtime alone constructs (ECtor refuses
  // it, P1), registered so `Ok Unit` typechecks and `Unit =>` patterns
  // match a runtime-minted value.
  dataCtors_["Unit"] = {"Unit"};
  ctorData_["Unit"]  = "Unit";
  ctors_["Unit"]     = Scheme{.vars = {}, .body = tyUnit()};
  // Scalar = SInt Int | SFloat Float | SBool Bool -- the scalar payload a
  // projected cell can carry (Int64/Double/Bool kinds), surfaced by
  // cellScalar (vlace-lens-bridge §4). The evaluator owns the ctor tags
  // (P1 reserves them); registering the type + ctor schemes here lets
  // `case s of SInt i => ...` typecheck.
  {
    dataCtors_["Scalar"] = {"SInt", "SFloat", "SBool"};
    ctorData_["SInt"]    = "Scalar";
    ctorData_["SFloat"]  = "Scalar";
    ctorData_["SBool"]   = "Scalar";
    ctors_["SInt"] =
        Scheme{.vars = {}, .body = tyFun(tyInt(), tycon("Scalar"))};
    ctors_["SFloat"] =
        Scheme{.vars = {}, .body = tyFun(tyFloat(), tycon("Scalar"))};
    ctors_["SBool"] =
        Scheme{.vars = {}, .body = tyFun(tyBool(), tycon("Scalar"))};
  }

  // Typed IO primitives (§6.5), as value-level builtins:
  //   pure     :: a -> IO a
  //   bind     :: IO a -> (a -> IO b) -> IO b
  //   then     :: IO a -> IO b -> IO b
  //   putStr   :: String -> IO Unit
  //   putStrLn :: String -> IO Unit
  //   getLine  :: IO String
  //   isEOF    :: IO Bool
  {
    const int a       = nextVar_++;
    auto av           = std::make_shared<Ty>();
    av->kind          = Ty::Kind::Var;
    av->varId         = a;
    builtins_["pure"] = Scheme{.vars = {a}, .body = tyFun(av, tyIO(av))};
  }
  {
    const int a = nextVar_++;
    const int b = nextVar_++;
    auto av     = std::make_shared<Ty>();
    av->kind    = Ty::Kind::Var;
    av->varId   = a;
    auto bv     = std::make_shared<Ty>();
    bv->kind    = Ty::Kind::Var;
    bv->varId   = b;
    // IO a -> (a -> IO b) -> IO b
    builtins_["bind"] =
        Scheme{.vars = {a, b},
               .body = tyFun(tyIO(av), tyFun(tyFun(av, tyIO(bv)), tyIO(bv)))};
    // IO a -> IO b -> IO b
    builtins_["then"] = Scheme{
        .vars = {a, b}, .body = tyFun(tyIO(av), tyFun(tyIO(bv), tyIO(bv)))};
  }
  builtins_["putStr"] =
      Scheme{.vars = {}, .body = tyFun(tyStr(), tyIO(tyUnit()))};
  builtins_["putStrLn"] =
      Scheme{.vars = {}, .body = tyFun(tyStr(), tyIO(tyUnit()))};
  builtins_["getLine"] = Scheme{.vars = {}, .body = tyIO(tyStr())};
  builtins_["isEOF"]   = Scheme{.vars = {}, .body = tyIO(tyBool())};

  // std:xanadu authoring verbs (§13). Cell and Dim are opaque reference types;
  // Unit is the result of a side-effecting-looking arena write (still pure --
  // it builds in the arena, mints no op). promote is the one effect: IO Int.
  //   makeText       :: String -> Cell
  //   makeDim        :: String -> Dim
  //   dimensionNamed :: String -> Option Dim
  //   setLink        :: Cell -> Dim -> Cell -> Unit
  //   cellText       :: Cell -> String
  //   linked         :: Cell -> Dim -> Option Cell
  //   promote        :: Cell -> IO Int
  const auto tyCell     = tycon("Cell");
  const auto tyDim      = tycon("Dim");
  builtins_["makeText"] = Scheme{.vars = {}, .body = tyFun(tyStr(), tyCell)};
  builtins_["makeDim"]  = Scheme{.vars = {}, .body = tyFun(tyStr(), tyDim)};
  builtins_[std::string{dimensionBuiltin}] = builtins_["makeDim"];
  builtins_["dimensionNamed"] =
      Scheme{.vars = {}, .body = tyFun(tyStr(), tyOption(tyDim))};
  builtins_["setLink"] = Scheme{
      .vars = {}, .body = tyFun(tyCell, tyFun(tyDim, tyFun(tyCell, tyUnit())))};
  builtins_["cellText"] = Scheme{.vars = {}, .body = tyFun(tyCell, tyStr())};
  builtins_["linked"] =
      Scheme{.vars = {}, .body = tyFun(tyCell, tyFun(tyDim, tyOption(tyCell)))};
  builtins_["promote"] =
      Scheme{.vars = {}, .body = tyFun(tyCell, tyIO(tyInt()))};
  // openLens :: String -> IO (Result String (List Cell))  -- project a
  // source through openLensUri, all URI schemes (vlace-lens-bridge §4).
  // Err carries the refusal, Ok the session's projected roots -- a List
  // because union:/forest sources emit several, not one root.
  builtins_["openLens"] =
      Scheme{.vars = {},
             .body = tyFun(tyStr(), tyIO(tyResult(tyStr(), tyList(tyCell))))};
  // childrenAll :: Cell -> List Cell  -- a cell's contained children (§7.4).
  builtins_["childrenAll"] =
      Scheme{.vars = {}, .body = tyFun(tyCell, tyList(tyCell))};
  // words :: String -> List String  -- whitespace tokenization (§7.4).
  builtins_["words"] =
      Scheme{.vars = {}, .body = tyFun(tyStr(), tyList(tyStr()))};

  // The functions that read a foreign generator's answers as they come
  // (lower_modules.cpp, lowerBoundedForm). A program's own function of the
  // name, or the prelude's, comes before these.
  {
    const auto variable = [this] {
      auto type   = std::make_shared<Ty>();
      type->kind  = Ty::Kind::Var;
      type->varId = nextVar_++;
      return type;
    };
    const auto a  = variable();
    const auto b  = variable();
    const auto of = [this](const TyPtr &type) { return tyList(type); };
    builtins_["take"] =
        Scheme{.vars = {a->varId}, .body = tyFun(tyInt(), tyFun(of(a), of(a)))};
    builtins_["head"] = Scheme{.vars = {a->varId}, .body = tyFun(of(a), a)};
    builtins_["any"] =
        Scheme{.vars = {a->varId},
               .body = tyFun(tyFun(a, tyBool()), tyFun(of(a), tyBool()))};
    builtins_["fold"] =
        Scheme{.vars = {a->varId, b->varId},
               .body = tyFun(tyFun(b, tyFun(a, b)), tyFun(b, tyFun(of(a), b)))};
    builtins_["foldl"] = builtins_["fold"];
    builtins_["length"] =
        Scheme{.vars = {a->varId}, .body = tyFun(of(a), tyInt())};
  }

  // Lens session gestures (vlace-lens-bridge §4). Each takes a
  // session-member cell and reports refusal as Err String inside the IO;
  // runIO's IO.Lens* handlers perform them (P1).
  const auto ioResult = [&](TyPtr ok) {
    return tyIO(tyResult(tyStr(), std::move(ok)));
  };
  // lensMount :: Cell -> IO (Result String Cell)
  builtins_["lensMount"] =
      Scheme{.vars = {}, .body = tyFun(tyCell, ioResult(tyCell))};
  // lensUnmount :: Cell -> IO (Result String Unit)
  builtins_["lensUnmount"] =
      Scheme{.vars = {}, .body = tyFun(tyCell, ioResult(tyUnit()))};
  // lensNext / lensStub :: Cell -> IO (Result String (Option Cell))
  builtins_["lensNext"] =
      Scheme{.vars = {}, .body = tyFun(tyCell, ioResult(tyOption(tyCell)))};
  builtins_["lensStub"] =
      Scheme{.vars = {}, .body = tyFun(tyCell, ioResult(tyOption(tyCell)))};
  // lensBrowse / lensEdit :: Cell -> String -> IO (Result String Unit)
  builtins_["lensBrowse"] = Scheme{
      .vars = {}, .body = tyFun(tyCell, tyFun(tyStr(), ioResult(tyUnit())))};
  builtins_["lensEdit"] = Scheme{
      .vars = {}, .body = tyFun(tyCell, tyFun(tyStr(), ioResult(tyUnit())))};
  // lensCommit / lensDirty :: Cell -> IO (Result String Int)
  builtins_["lensCommit"] =
      Scheme{.vars = {}, .body = tyFun(tyCell, ioResult(tyInt()))};
  builtins_["lensDirty"] =
      Scheme{.vars = {}, .body = tyFun(tyCell, ioResult(tyInt()))};
  // lensRevert :: Cell -> IO (Result String Unit)
  builtins_["lensRevert"] =
      Scheme{.vars = {}, .body = tyFun(tyCell, ioResult(tyUnit()))};

  // Pure cell readers (§4): force-time observations of the arena (D3), so
  // they install as natives, not IO effects.
  builtins_["cellKey"] =
      Scheme{.vars = {}, .body = tyFun(tyCell, tyOption(tyStr()))};
  builtins_["cellEq"] =
      Scheme{.vars = {}, .body = tyFun(tyCell, tyFun(tyCell, tyBool()))};
  builtins_["cellScalar"] =
      Scheme{.vars = {}, .body = tyFun(tyCell, tyOption(tycon("Scalar")))};

  // find :: (a -> Bool) -> List a -> Option a  -- the prelude defines it in
  // vlace (prelude.hpp), but the prelude itself is checked with type-checking
  // off; the normative env needs the scheme so a user program calling `find`
  // resolves it.
  {
    const int fa      = nextVar_++;
    auto fav          = std::make_shared<Ty>();
    fav->kind         = Ty::Kind::Var;
    fav->varId        = fa;
    builtins_["find"] = Scheme{
        .vars = {fa},
        .body = tyFun(tyFun(fav, tyBool()), tyFun(tyList(fav), tyOption(fav)))};
  }
}

TyPtr TypeChecker::tycon(std::string name, std::vector<TyPtr> args) {
  auto t  = std::make_shared<Ty>();
  t->kind = Ty::Kind::Con;
  t->con  = std::move(name);
  t->args = std::move(args);
  return t;
}
TyPtr TypeChecker::tyInt() { return tycon("Int"); }
TyPtr TypeChecker::tyFloat() { return tycon("Float"); }
TyPtr TypeChecker::tyBool() { return tycon("Bool"); }
TyPtr TypeChecker::tyStr() { return tycon("String"); }
TyPtr TypeChecker::tyChar() { return tycon("Char"); }
TyPtr TypeChecker::tyFun(TyPtr from, TyPtr to) {
  return tycon("->", {std::move(from), std::move(to)});
}
TyPtr TypeChecker::tyList(TyPtr elem) {
  return tycon("List", {std::move(elem)});
}
TyPtr TypeChecker::tyIO(TyPtr inner) { return tycon("IO", {std::move(inner)}); }
TyPtr TypeChecker::tyOption(TyPtr inner) {
  return tycon("Option", {std::move(inner)});
}
TyPtr TypeChecker::tyResult(TyPtr err, TyPtr ok) {
  return tycon("Result", {std::move(err), std::move(ok)});
}
TyPtr TypeChecker::tyUnit() { return tycon("Unit"); }

TyPtr TypeChecker::freshVar() {
  auto t   = std::make_shared<Ty>();
  t->kind  = Ty::Kind::Var;
  t->varId = nextVar_++;
  return t;
}

TyPtr TypeChecker::prune(TyPtr t) {
  // Follow a variable's instance chain, path-compressing as we go.
  while (t && t->kind == Ty::Kind::Var && t->instance) {
    t->instance = prune(t->instance);
    t           = t->instance;
  }
  return t;
}

bool TypeChecker::occurs(int varId, const TyPtr &tIn) {
  TyPtr t = prune(const_cast<TypeChecker *>(this)->prune(tIn));
  if (t->kind == Ty::Kind::Var) {
    return t->varId == varId;
  }
  for (const auto &a : t->args) {
    if (occurs(varId, a)) return true;
  }
  return false;
}

std::expected<void, TypeError> TypeChecker::unify(TyPtr aIn, TyPtr bIn,
                                                  SourceLocation loc) {
  TyPtr a = prune(aIn);
  TyPtr b = prune(bIn);
  if (a->kind == Ty::Kind::Var) {
    if (a->varId != (b->kind == Ty::Kind::Var ? b->varId : -1)) {
      if (occurs(a->varId, b)) {
        return terr(CompileError::OccursCheckFailed,
                    "cannot construct the infinite type " + renderType(a) +
                        " ~ " + renderType(b),
                    loc);
      }
      a->instance = b;
    }
    return {};
  }
  if (b->kind == Ty::Kind::Var) {
    return unify(b, a, loc);
  }
  // Both constructors: names and arities must match, then unify args.
  if (a->con != b->con || a->args.size() != b->args.size()) {
    return terr(CompileError::TypeMismatch,
                "cannot unify " + renderType(a) + " with " + renderType(b),
                loc);
  }
  for (std::size_t i = 0; i < a->args.size(); ++i) {
    auto r = unify(a->args[i], b->args[i], loc);
    if (!r) return r;
  }
  return {};
}

void TypeChecker::freeVars(const TyPtr &tIn, std::vector<int> &out) {
  TyPtr t = prune(tIn);
  if (t->kind == Ty::Kind::Var) {
    if (std::ranges::find(out, t->varId) == out.end()) {
      out.push_back(t->varId);
    }
    return;
  }
  for (const auto &a : t->args) {
    freeVars(a, out);
  }
}

void TypeChecker::freeVarsOfEnv(const EnvPtr &env, std::vector<int> &out) {
  for (const TypeEnv *e = env.get(); e != nullptr; e = e->parent.get()) {
    for (const auto &[name, scheme] : e->vars) {
      std::vector<int> fv;
      freeVars(scheme.body, fv);
      // A variable quantified by the scheme is not free in the environment.
      for (int v : fv) {
        if (std::ranges::find(scheme.vars, v) == scheme.vars.end() &&
            std::ranges::find(out, v) == out.end()) {
          out.push_back(v);
        }
      }
    }
  }
}

TyPtr TypeChecker::instantiate(const Scheme &s) {
  // Replace each quantified variable with a fresh one.
  std::unordered_map<int, TyPtr> subst;
  for (int v : s.vars) {
    subst[v] = freshVar();
  }
  // Recursively copy the body, swapping quantified vars.
  std::function<TyPtr(const TyPtr &)> copy = [&](const TyPtr &tIn) -> TyPtr {
    TyPtr t = prune(tIn);
    if (t->kind == Ty::Kind::Var) {
      const auto it = subst.find(t->varId);
      return it == subst.end() ? t : it->second;
    }
    std::vector<TyPtr> args;
    args.reserve(t->args.size());
    for (const auto &a : t->args) {
      args.push_back(copy(a));
    }
    return tycon(t->con, std::move(args));
  };
  return copy(s.body);
}

Scheme TypeChecker::generalize(const TyPtr &t, const EnvPtr &env) {
  std::vector<int> envFree;
  freeVarsOfEnv(env, envFree);
  std::vector<int> tFree;
  freeVars(t, tFree);
  Scheme s;
  s.body = prune(t);
  for (int v : tFree) {
    if (std::ranges::find(envFree, v) == envFree.end()) {
      s.vars.push_back(v);
    }
  }
  return s;
}

std::string TypeChecker::renderType(const TyPtr &tIn) {
  // prune() is non-static; replicate the follow here without this.
  TyPtr t = tIn;
  while (t && t->kind == Ty::Kind::Var && t->instance) {
    t = t->instance;
  }
  if (!t) return "?";
  if (t->kind == Ty::Kind::Var) {
    // Render variables as a, b, c, ... by id.
    std::string name;
    int id = t->varId;
    name += static_cast<char>('a' + (id % 26));
    if (id >= 26) name += std::to_string(id / 26);
    return name;
  }
  if (t->con == "->" && t->args.size() == 2) {
    const std::string from = renderType(t->args[0]);
    const std::string to   = renderType(t->args[1]);
    // Parenthesize a function on the left of an arrow.
    TyPtr lf = t->args[0];
    while (lf && lf->kind == Ty::Kind::Var && lf->instance) lf = lf->instance;
    const bool lhsFun = lf && lf->kind == Ty::Kind::Con && lf->con == "->";
    return (lhsFun ? "(" + from + ")" : from) + " -> " + to;
  }
  if (t->con == "List" && t->args.size() == 1) {
    return "[" + renderType(t->args[0]) + "]";
  }
  if (t->args.empty()) {
    return t->con;
  }
  std::string out = t->con;
  for (const auto &a : t->args) {
    out += " " + renderType(a);
  }
  return out;
}

std::expected<TyPtr, TypeError> TypeChecker::typeWritten(
    const TypeNode &written,
    const std::unordered_map<std::string, TyPtr> &variables) {
  if (const auto *variable = std::get_if<TVar>(&written.node)) {
    const auto found = variables.find(variable->name);
    return found == variables.end() ? freshVar() : found->second;
  }
  if (const auto *function = std::get_if<TFun>(&written.node)) {
    auto from = typeWritten(*function->from, variables);
    if (!from) return from;
    auto to = typeWritten(*function->to, variables);
    if (!to) return to;
    return tyFun(*std::move(from), *std::move(to));
  }
  const auto &applied = std::get<TCon>(written.node);
  std::vector<TyPtr> args;
  for (const auto &part : applied.args) {
    auto type = typeWritten(*part, variables);
    if (!type) return type;
    args.push_back(*std::move(type));
  }
  const auto named = typeNames_.find(applied.name);
  if (named == typeNames_.end()) return tycon(applied.name, std::move(args));
  const auto &meaning = *named->second;
  if (args.size() != meaning.params.size())
    return terr(CompileError::TypeMismatch,
                std::format("the type '{}' takes {} types, not {}",
                            applied.name, meaning.params.size(), args.size()),
                written.loc);
  if (std::ranges::contains(namesOpen_, applied.name))
    return terr(CompileError::OccursCheckFailed,
                "the type '" + applied.name + "' is made of itself",
                written.loc);
  std::unordered_map<std::string, TyPtr> given;
  for (std::size_t i = 0; i < args.size(); ++i)
    given.insert_or_assign(meaning.params[i], args[i]);
  namesOpen_.push_back(applied.name);
  auto type = typeWritten(*meaning.aliased, given);
  namesOpen_.pop_back();
  return type;
}

std::expected<void, TypeError> TypeChecker::registerData(const DataDecl &dd) {
  for (const auto &c : dd.ctors) {
    // Two fields of one name make `r.v` and a record pattern ambiguous.
    for (std::size_t i = 0; i < c.fields.size(); ++i) {
      for (std::size_t j = i + 1; j < c.fields.size(); ++j) {
        if (c.fields[i].first == c.fields[j].first) {
          return terr(CompileError::TypeMismatch,
                      "record constructor '" + c.name + "' declares field '" +
                          c.fields[i].first + "' twice",
                      {});
        }
      }
    }
    // A ctor name the runtime itself interprets may not be redeclared
    // (§7 P1): `data W = Some` would overwrite the prelude scheme a
    // program already typechecks against.
    if (isReservedCtorTag(c.name)) {
      return terr(
          CompileError::TypeMismatch,
          "data constructor '" + c.name + "' is reserved by the runtime", {});
    }
  }
  // Build the result type Tname a b ... with fresh vars for the params.
  std::unordered_map<std::string, TyPtr> paramVars;
  std::vector<int> schemeVars;
  std::vector<TyPtr> resultArgs;
  for (const auto &p : dd.params) {
    auto v       = freshVar();
    paramVars[p] = v;
    schemeVars.push_back(v->varId);
    resultArgs.push_back(v);
  }
  const TyPtr resultTy = tycon(dd.name, resultArgs);

  std::vector<std::string> names;
  for (const auto &c : dd.ctors) {
    names.push_back(c.name);
    ctorData_[c.name] = dd.name;
    // Build the constructor's function type: arg1 -> arg2 -> ... -> result.
    std::vector<TyPtr> argTys;
    const auto take =
        [&](const Type &written) -> std::expected<void, TypeError> {
      auto type = typeWritten(*written, paramVars);
      if (!type) return std::unexpected(type.error());
      argTys.push_back(*std::move(type));
      return {};
    };
    for (const auto &field : c.fields)
      if (auto taken = take(field.second); !taken) return taken;
    for (const auto &argument : c.argTypes)
      if (auto taken = take(argument); !taken) return taken;
    TyPtr ty = resultTy;
    for (auto it = argTys.rbegin(); it != argTys.rend(); ++it) {
      ty = tyFun(*it, ty);
    }
    ctors_[c.name] = Scheme{.vars = schemeVars, .body = ty};
    if (c.isRecord) {
      // Each field name is a top-level accessor function C -> fieldType, and
      // the ctor's field names/types drive ERecordUpdate checking (§5.7). The
      // accessor shares the data type's quantified params so it is polymorphic
      // where the data type is.
      std::vector<std::string> fieldNames;
      fieldNames.reserve(c.fields.size());
      for (std::size_t k = 0; k < c.fields.size(); ++k) {
        fieldNames.push_back(c.fields[k].first);
        fieldAccessors_[c.fields[k].first] =
            Scheme{.vars = schemeVars, .body = tyFun(resultTy, argTys[k])};
      }
      recordFields_[c.name] = std::move(fieldNames);
    }
  }
  dataCtors_[dd.name] = names;
  return {};
}

std::expected<TyPtr, TypeError>
TypeChecker::inferPattern(const PatternNode &p, const EnvPtr &env,
                          TyPtr expected,
                          std::unordered_map<std::string, Scheme> &binds) {
  return std::visit(
      [&](const auto &pat) -> std::expected<TyPtr, TypeError> {
        using T = std::remove_cvref_t<decltype(pat)>;
        if constexpr (std::is_same_v<T, PWildcard>) {
          return expected;
        } else if constexpr (std::is_same_v<T, PVar>) {
          binds[pat.name] = Scheme{.vars = {}, .body = expected};
          return expected;
        } else if constexpr (std::is_same_v<T, PLiteral>) {
          TyPtr lt = pat.lit.kind == LiteralKind::Int      ? tyInt()
                     : pat.lit.kind == LiteralKind::Float  ? tyFloat()
                     : pat.lit.kind == LiteralKind::String ? tyStr()
                                                           : tyChar();
          auto u   = unify(expected, lt, p.loc);
          if (!u) return std::unexpected(u.error());
          return expected;
        } else if constexpr (std::is_same_v<T, PConstructor>) {
          const auto it = ctors_.find(pat.ctor);
          if (it == ctors_.end()) {
            return terr(CompileError::UnboundIdentifier,
                        "unknown constructor '" + pat.ctor + "' in pattern",
                        p.loc);
          }
          TyPtr ct = instantiate(it->second);
          // Peel one function arrow per sub-pattern; the tail is the result.
          for (const auto &sub : pat.args) {
            TyPtr pruned = prune(ct);
            if (pruned->kind != Ty::Kind::Con || pruned->con != "->") {
              return terr(CompileError::TypeMismatch,
                          "constructor '" + pat.ctor +
                              "' applied to too many patterns",
                          p.loc);
            }
            auto sm = inferPattern(*sub, env, pruned->args[0], binds);
            if (!sm) return sm;
            ct = pruned->args[1];
          }
          auto u = unify(expected, ct, p.loc);
          if (!u) return std::unexpected(u.error());
          return expected;
        } else if constexpr (std::is_same_v<T, PTuple>) {
          std::vector<TyPtr> elemTys;
          for (const auto &sub : pat.elems) {
            TyPtr ev = freshVar();
            auto sm  = inferPattern(*sub, env, ev, binds);
            if (!sm) return sm;
            elemTys.push_back(ev);
          }
          auto u = unify(expected, tycon("Tuple", elemTys), p.loc);
          if (!u) return std::unexpected(u.error());
          return expected;
        } else { // PRecord: fields are matched by name, in declaration order
          const auto it = ctors_.find(pat.ctor);
          if (it == ctors_.end()) {
            return terr(CompileError::UnboundIdentifier,
                        "unknown record constructor '" + pat.ctor + "'", p.loc);
          }
          const auto namesIt = recordFields_.find(pat.ctor);
          if (namesIt == recordFields_.end()) {
            return terr(CompileError::TypeMismatch,
                        "'" + pat.ctor + "' is not a record constructor",
                        p.loc);
          }
          const std::vector<std::string> &fieldNames = namesIt->second;
          // Peel the constructor's arrows to learn every field's type; the
          // pattern may list any subset, in any order.
          TyPtr ct = instantiate(it->second);
          std::vector<TyPtr> fieldTys;
          fieldTys.reserve(fieldNames.size());
          for (std::size_t k = 0; k < fieldNames.size(); ++k) {
            TyPtr pruned = prune(ct);
            if (pruned->kind != Ty::Kind::Con || pruned->con != "->") {
              return terr(CompileError::TypeMismatch,
                          "record constructor '" + pat.ctor +
                              "' has fewer fields",
                          p.loc);
            }
            fieldTys.push_back(pruned->args[0]);
            ct = pruned->args[1];
          }
          std::vector<bool> seen(fieldNames.size(), false);
          for (const auto &[name, sub] : pat.fields) {
            const auto idxIt = std::ranges::find(fieldNames, name);
            if (idxIt == fieldNames.end()) {
              return terr(CompileError::UnboundIdentifier,
                          "record '" + pat.ctor + "' has no field '" + name +
                              "'",
                          p.loc);
            }
            const auto idx =
                static_cast<std::size_t>(idxIt - fieldNames.begin());
            if (seen[idx]) {
              return terr(CompileError::TypeMismatch,
                          "record pattern '" + pat.ctor + "' repeats field '" +
                              name + "'",
                          p.loc);
            }
            seen[idx] = true;
            auto sm   = inferPattern(*sub, env, fieldTys[idx], binds);
            if (!sm) return sm;
          }
          auto u = unify(expected, ct, p.loc);
          if (!u) return std::unexpected(u.error());
          return expected;
        }
      },
      p.node);
}

std::expected<TyPtr, TypeError>
TypeChecker::inferRecordUpdate(const ERecordUpdate &ru, const EnvPtr &env,
                               SourceLocation loc) {
  // Determine the record constructor: a bare constructor subexpr is record
  // construction `C { ... }`; otherwise it is a functional update over an
  // existing record value, whose constructor is read from its data type.
  std::string ctorName;
  const bool bareCtor = std::holds_alternative<ECtor>(ru.record->node);
  TyPtr recordTy;
  if (bareCtor) {
    ctorName = std::get<ECtor>(ru.record->node).name;
  } else {
    auto rTy = infer(*ru.record, env);
    if (!rTy) return rTy;
    recordTy = prune(*rTy);
    // The record's data type names its (single) record constructor.
    if (recordTy->kind != Ty::Kind::Con) {
      return terr(CompileError::TypeMismatch,
                  "record update applied to a non-record value", loc);
    }
    const auto dcIt = dataCtors_.find(recordTy->con);
    if (dcIt == dataCtors_.end() || dcIt->second.empty()) {
      return terr(CompileError::TypeMismatch,
                  "'" + recordTy->con + "' is not a record type", loc);
    }
    ctorName = dcIt->second.front();
  }

  const auto fieldsIt = recordFields_.find(ctorName);
  if (fieldsIt == recordFields_.end()) {
    return terr(CompileError::TypeMismatch,
                "'" + ctorName + "' is not a record constructor", loc);
  }
  const std::vector<std::string> &fieldNames = fieldsIt->second;

  // Instantiate the ctor scheme fresh: fieldTy1 -> ... -> fieldTyN -> result.
  const auto ctIt = ctors_.find(ctorName);
  if (ctIt == ctors_.end()) {
    return terr(CompileError::UnboundIdentifier,
                "unknown record constructor '" + ctorName + "'", loc);
  }
  TyPtr walk = instantiate(ctIt->second);
  std::vector<TyPtr> fieldTys;
  fieldTys.reserve(fieldNames.size());
  for (std::size_t k = 0; k < fieldNames.size(); ++k) {
    TyPtr pruned = prune(walk);
    if (pruned->kind != Ty::Kind::Con || pruned->con != "->") {
      return terr(CompileError::TypeMismatch,
                  "record constructor '" + ctorName + "' has fewer fields",
                  loc);
    }
    fieldTys.push_back(pruned->args[0]);
    walk = pruned->args[1];
  }
  const TyPtr resultTy = prune(walk); // the data type, after peeling fields

  if (!bareCtor) {
    auto u = unify(recordTy, resultTy, loc);
    if (!u) return std::unexpected(u.error());
  }

  // Each named field's expression must have that field's type.
  for (const auto &[name, expr] : ru.fields) {
    std::size_t idx = fieldNames.size();
    for (std::size_t k = 0; k < fieldNames.size(); ++k) {
      if (fieldNames[k] == name) {
        idx = k;
        break;
      }
    }
    if (idx == fieldNames.size()) {
      return terr(CompileError::UnboundIdentifier,
                  "record '" + ctorName + "' has no field '" + name + "'", loc);
    }
    auto fTy = infer(*expr, env);
    if (!fTy) return fTy;
    auto u = unify(*fTy, fieldTys[idx], expr->loc);
    if (!u) return std::unexpected(u.error());
  }

  return resultTy;
}

std::optional<std::expected<TyPtr, TypeError>>
TypeChecker::inferPredicate(const EApp &call, const EnvPtr &env) {
  if (predicates_.empty()) return std::nullopt;
  std::vector<const ExprNode *> args{call.arg.get()};
  const ExprNode *head = call.fn.get();
  while (const auto *inner = std::get_if<EApp>(&head->node)) {
    args.push_back(inner->arg.get());
    head = inner->fn.get();
  }
  const auto *var = std::get_if<EVar>(&head->node);
  if (var == nullptr) return std::nullopt;
  const auto found = predicates_.find(var->name);
  if (found == predicates_.end() ||
      std::ranges::find(found->second, args.size()) == found->second.end())
    return std::nullopt;
  // A name bound closer than the import is not the predicate.
  for (const TypeEnv *x = env.get(); x != nullptr; x = x->parent.get())
    if (x != globals_.get() && x->vars.contains(var->name)) return std::nullopt;
  // Its import's signature types the call, where one was written; otherwise
  // every argument and answer is of any type.
  const auto scheme = globals_->vars.find(var->name);
  TyPtr type        = scheme == globals_->vars.end() || found->second.size() > 1
                          ? nullptr
                          : prune(instantiate(scheme->second));
  for (const auto *arg : args | std::views::reverse) {
    const bool typed = type && type->con == "->" && type->args.size() == 2;
    const auto *open = std::get_if<EVar>(&arg->node);
    if (open == nullptr || open->name != openArgumentName) {
      auto actual = infer(*arg, env);
      if (!actual) return actual;
      if (typed)
        if (auto same = unify(type->args.front(), *actual, arg->loc); !same)
          return std::unexpected(same.error());
    }
    if (typed) type = prune(type->args.back());
  }
  return type ? type : tyList(freshVar());
}

std::expected<TyPtr, TypeError>
TypeChecker::inferFunction(const std::span<const Pattern> params,
                           const ExprNode &body, const EnvPtr &env) {
  if (params.empty()) return infer(body, env);
  EnvPtr frame  = std::make_shared<TypeEnv>();
  frame->parent = env;
  std::vector<TyPtr> paramTys;
  for (const auto &p : params) {
    TyPtr pv = freshVar();
    std::unordered_map<std::string, Scheme> binds;
    auto pm = inferPattern(*p, frame, pv, binds);
    if (!pm) return std::unexpected(pm.error());
    if (auto covered = checkCovered(*p, pv); !covered)
      return std::unexpected(covered.error());
    for (auto &[n, sc] : binds) frame->vars[n] = sc;
    paramTys.push_back(pv);
  }
  auto bodyTy = infer(body, frame);
  if (!bodyTy) return bodyTy;
  TyPtr ty = *bodyTy;
  for (auto it = paramTys.rbegin(); it != paramTys.rend(); ++it) {
    ty = tyFun(*it, ty);
  }
  return ty;
}

std::expected<void, TypeError>
TypeChecker::inferDefinitions(const std::span<const Definition> definitions,
                              const EnvPtr &scope, const EnvPtr &outer) {
  for (const auto &group : definitionGroups(definitions)) {
    // Within its group a name has one type; after it, every instance of it.
    std::vector<TyPtr> placeholders;
    placeholders.reserve(group.size());
    for (const auto i : group) {
      placeholders.push_back(freshVar());
      scope->vars[std::string{definitions[i].name}] =
          Scheme{.vars = {}, .body = placeholders.back()};
    }
    for (std::size_t k = 0; k < group.size(); ++k) {
      const auto &definition = definitions[group[k]];
      auto type = inferFunction(definition.params, *definition.body, scope);
      if (!type) return std::unexpected(type.error());
      if (auto same = unify(placeholders[k], *type, definition.loc); !same)
        return same;
    }
    for (std::size_t k = 0; k < group.size(); ++k)
      scope->vars[std::string{definitions[group[k]].name}] =
          generalize(placeholders[k], outer);
  }
  return {};
}

std::expected<TyPtr, TypeError> TypeChecker::infer(const ExprNode &e,
                                                   const EnvPtr &env) {
  // The parser bounds nesting, but a checker can be handed a tree directly.
  const InferDepth depth(inferDepth_);
  if (depth.exceeded()) {
    return terr(CompileError::BudgetExhausted,
                "expression nesting exceeds " + std::to_string(maxExprNesting) +
                    " levels",
                e.loc);
  }
  auto lookup = [&](const std::string &name) -> const Scheme * {
    for (const TypeEnv *x = env.get(); x != nullptr; x = x->parent.get()) {
      const auto it = x->vars.find(name);
      if (it != x->vars.end()) return &it->second;
    }
    return nullptr;
  };

  return std::visit(
      [&](const auto &node) -> std::expected<TyPtr, TypeError> {
        using T = std::remove_cvref_t<decltype(node)>;
        if constexpr (std::is_same_v<T, ELiteral>) {
          switch (node.lit.kind) {
          case LiteralKind::Int:
            return tyInt();
          case LiteralKind::Float:
            return tyFloat();
          case LiteralKind::String:
            return tyStr();
          case LiteralKind::Char:
            return tyChar();
          }
          return tyInt();
        } else if constexpr (std::is_same_v<T, EVar>) {
          if (node.name == openArgumentName)
            return terr(CompileError::UnexpectedToken,
                        std::string{openArgumentRefusal}, e.loc);
          if (const Scheme *s = lookup(node.name)) {
            return instantiate(*s);
          }
          if (const auto it = ctors_.find(node.name); it != ctors_.end()) {
            return instantiate(it->second);
          }
          if (const auto it = fieldAccessors_.find(node.name);
              it != fieldAccessors_.end()) {
            return instantiate(it->second);
          }
          if (const auto it = builtins_.find(node.name);
              it != builtins_.end()) {
            return instantiate(it->second);
          }
          return terr(CompileError::UnboundIdentifier,
                      "unbound identifier '" + node.name + "'", e.loc);
        } else if constexpr (std::is_same_v<T, ECtor>) {
          const auto it = ctors_.find(node.name);
          if (it == ctors_.end()) {
            return terr(CompileError::UnboundIdentifier,
                        "unknown constructor '" + node.name + "'", e.loc);
          }
          return instantiate(it->second);
        } else if constexpr (std::is_same_v<T, ELambda>) {
          return inferFunction(node.params, *node.body, env);
        } else if constexpr (std::is_same_v<T, EApp>) {
          if (auto answers = inferPredicate(node, env)) return *answers;
          auto fnTy = infer(*node.fn, env);
          if (!fnTy) return fnTy;
          auto argTy = infer(*node.arg, env);
          if (!argTy) return argTy;
          TyPtr resultTy = freshVar();
          auto u         = unify(*fnTy, tyFun(*argTy, resultTy), e.loc);
          if (!u) return std::unexpected(u.error());
          return resultTy;
        } else if constexpr (std::is_same_v<T, EIf>) {
          auto c = infer(*node.cond, env);
          if (!c) return c;
          auto u1 = unify(*c, tyBool(), e.loc);
          if (!u1) {
            // An IO action used where its result is wanted (`if isEOF then`)
            // is the one mistake the unifier's "IO Bool with Bool" does not
            // locate, so name the variable and the way to get at the value.
            const auto *var = std::get_if<EVar>(&node.cond->node);
            const auto cond = prune(*c);
            if (var != nullptr && cond->kind == Ty::Kind::Con &&
                cond->con == "IO") {
              return terr(
                  CompileError::TypeMismatch,
                  "'" + var->name + "' is an IO action (" + renderType(cond) +
                      "), not its result: the condition of `if` "
                      "needs a Bool, so bind it first with >>= and test "
                      "the result",
                  node.cond->loc);
            }
            return std::unexpected(u1.error());
          }
          auto th = infer(*node.then, env);
          if (!th) return th;
          auto el = infer(*node.elze, env);
          if (!el) return el;
          auto u2 = unify(*th, *el, e.loc);
          if (!u2) return std::unexpected(u2.error());
          return *th;
        } else if constexpr (std::is_same_v<T, ELet>) {
          for (const auto &b : node.bindings) {
            if (!std::holds_alternative<PVar>(b.pattern->node)) {
              return terr(CompileError::TypeMismatch,
                          "let binds a simple variable", b.pattern->loc);
            }
          }
          const auto within = [](const EnvPtr &outer) {
            auto scope    = std::make_shared<TypeEnv>();
            scope->parent = outer;
            return scope;
          };
          const auto nameOf = [](const Binding &b) -> const std::string & {
            return std::get<PVar>(b.pattern->node).name;
          };
          if (node.recursive) {
            std::vector<Definition> definitions;
            definitions.reserve(node.bindings.size());
            for (const auto &b : node.bindings)
              definitions.push_back({.name   = nameOf(b),
                                     .params = {},
                                     .body   = b.value.get(),
                                     .loc    = b.value->loc});
            const auto scope = within(env);
            if (auto bound = inferDefinitions(definitions, scope, env); !bound)
              return std::unexpected(bound.error());
            return infer(*node.body, scope);
          }
          // Each name of a `let` is there for what comes after it (§5.2).
          EnvPtr scope = env;
          for (const auto &b : node.bindings) {
            auto type = infer(*b.value, scope);
            if (!type) return type;
            const auto inner       = within(scope);
            inner->vars[nameOf(b)] = generalize(*type, scope);
            scope                  = inner;
          }
          return infer(*node.body, scope);
        } else if constexpr (std::is_same_v<T, EBinOp>) {
          const std::string &op = node.op;
          if (op == "$") {
            auto fnTy = infer(*node.lhs, env);
            if (!fnTy) return fnTy;
            auto argTy = infer(*node.rhs, env);
            if (!argTy) return argTy;
            TyPtr r = freshVar();
            auto u  = unify(*fnTy, tyFun(*argTy, r), e.loc);
            if (!u) return std::unexpected(u.error());
            return r;
          }
          if (op == ":") {
            // A list literal is a right spine as long as the list, so the
            // spine is walked here and only each head recurses. The tails'
            // types are built from the end, where [] gives the element type.
            std::vector<const EBinOp *> spine;
            const ExprNode *tail = &e;
            while (const auto *link = std::get_if<EBinOp>(&tail->node)) {
              if (link->op != ":") break;
              spine.push_back(link);
              tail = link->rhs.get();
            }
            auto tailTy = infer(*tail, env);
            if (!tailTy) return tailTy;
            TyPtr acc = *tailTy;
            for (auto link = spine.rbegin(); link != spine.rend(); ++link) {
              auto h = infer(*(*link)->lhs, env);
              if (!h) return h;
              auto u = unify(acc, tyList(*h), e.loc);
              if (!u) return std::unexpected(u.error());
              acc = tyList(*h);
            }
            return acc;
          }
          auto l = infer(*node.lhs, env);
          if (!l) return l;
          auto r = infer(*node.rhs, env);
          if (!r) return r;
          if (op == ">>=") {
            // IO a >>= (a -> IO b) : IO b
            TyPtr a = freshVar();
            TyPtr b = freshVar();
            auto ul = unify(*l, tyIO(a), e.loc);
            if (!ul) return std::unexpected(ul.error());
            auto ur = unify(*r, tyFun(a, tyIO(b)), e.loc);
            if (!ur) return std::unexpected(ur.error());
            return tyIO(b);
          }
          if (op == ">>") {
            // IO a >> IO b : IO b
            TyPtr a = freshVar();
            TyPtr b = freshVar();
            auto ul = unify(*l, tyIO(a), e.loc);
            if (!ul) return std::unexpected(ul.error());
            auto ur = unify(*r, tyIO(b), e.loc);
            if (!ur) return std::unexpected(ur.error());
            return tyIO(b);
          }
          if (op == "&&" || op == "||") {
            auto u1 = unify(*l, tyBool(), e.loc);
            if (!u1) return std::unexpected(u1.error());
            auto u2 = unify(*r, tyBool(), e.loc);
            if (!u2) return std::unexpected(u2.error());
            return tyBool();
          }
          // The pin (vlace-lens-bridge P2): each operator below accepts only
          // the ground operand types its eval path handles (numericOp in
          // compiler.cpp). The two operands unify, then a resolved Con
          // outside the op's set is a TypeMismatch; an unresolved Var passes
          // so polymorphic helpers (`eq x y = x == y`) still generalize --
          // a helper later instantiated at e.g. Cell escapes the pin, the
          // residual hole the design documents.
          auto pinGround = [&](std::initializer_list<std::string_view> ground)
              -> std::expected<void, TypeError> {
            auto u = unify(*l, *r, e.loc);
            if (!u) return std::unexpected(u.error());
            TyPtr p = prune(*l);
            if (p->kind == Ty::Kind::Con &&
                std::ranges::find(ground, p->con) == ground.end()) {
              std::string want;
              for (const std::string_view g : ground) {
                if (!want.empty()) want += ", ";
                want += g;
              }
              return terr(CompileError::TypeMismatch,
                          "operator '" + op + "' accepts {" + want +
                              "} operands, not " + renderType(p),
                          e.loc);
            }
            return {};
          };
          if (op == "++") {
            // String -> String -> String: eval performs Str concatenation
            // only, a flagged deviation from spec §5.1/§7.4 where ++ is
            // `std:fun/append` over List.
            auto u1 = unify(*l, tyStr(), e.loc);
            if (!u1) return std::unexpected(u1.error());
            auto u2 = unify(*r, tyStr(), e.loc);
            if (!u2) return std::unexpected(u2.error());
            return tyStr();
          }
          if (op == "==" || op == "/=") {
            // Char evals as Int (compiler.cpp LiteralKind::Char); Bool ==
            // fails at eval, so Bool stays outside the set.
            if (auto pin = pinGround({"Int", "Float", "String", "Char"});
                !pin) {
              return std::unexpected(pin.error());
            }
            return tyBool();
          }
          if (op == "<" || op == "<=" || op == ">" || op == ">=") {
            if (auto pin = pinGround({"Int", "Float"}); !pin) {
              return std::unexpected(pin.error());
            }
            return tyBool();
          }
          if (op == "%") {
            // Int only: the VM's Mod opcode silently truncates Float -> Int
            // (vortex_vm.cpp), so typing % over Float would bless a lie.
            if (auto pin = pinGround({"Int"}); !pin) {
              return std::unexpected(pin.error());
            }
            return *l;
          }
          // Arithmetic + - * / : operands and result share one numeric type.
          // Int and Float are distinct and do not unify, so 1 + 2.0 fails
          // (§4.6).
          if (op == "+" || op == "-" || op == "*" || op == "/") {
            if (auto pin = pinGround({"Int", "Float"}); !pin) {
              return std::unexpected(pin.error());
            }
            return *l;
          }
          // Any other declared-fixity operator (`.`, a program's own infix):
          // operands share one type, as before the pin.
          auto u = unify(*l, *r, e.loc);
          if (!u) return std::unexpected(u.error());
          return *l;
        } else if constexpr (std::is_same_v<T, ECase>) {
          auto scrut = infer(*node.scrutinee, env);
          if (!scrut) return scrut;
          TyPtr resultTy = freshVar();
          for (const auto &alt : node.alts) {
            EnvPtr frame  = std::make_shared<TypeEnv>();
            frame->parent = env;
            std::unordered_map<std::string, Scheme> binds;
            auto pm = inferPattern(*alt.pattern, frame, *scrut, binds);
            if (!pm) return std::unexpected(pm.error());
            for (auto &[n, sc] : binds) frame->vars[n] = sc;
            if (alt.guard.has_value()) {
              auto g = infer(*alt.guard.value(), frame);
              if (!g) return g;
              auto ug = unify(*g, tyBool(), e.loc);
              if (!ug) return std::unexpected(ug.error());
            }
            auto bt = infer(*alt.body, frame);
            if (!bt) return bt;
            auto u = unify(resultTy, *bt, e.loc);
            if (!u) return std::unexpected(u.error());
          }
          if (auto covered = checkCovered(node, *scrut, e.loc); !covered)
            return std::unexpected(covered.error());
          return resultTy;
        } else if constexpr (std::is_same_v<T, ETuple>) {
          std::vector<TyPtr> elements;
          elements.reserve(node.elems.size());
          for (const auto &element : node.elems) {
            auto type = infer(*element, env);
            if (!type) return type;
            elements.push_back(*type);
          }
          return tycon("Tuple", std::move(elements));
        } else if constexpr (std::is_same_v<T, ERecordUpdate>) {
          return inferRecordUpdate(node, env, e.loc);
        } else {
          return terr(CompileError::TypeMismatch,
                      "this expression form is not yet typed", e.loc);
        }
      },
      e.node);
}

namespace {
// Render a type with its free variables renamed to a, b, c, ... in order of
// first appearance, so inferred polymorphic types read canonically regardless
// of the internal fresh-variable ids.
std::string renderCanonical(const TyPtr &root) {
  std::unordered_map<int, std::string> names;
  int next                                  = 0;
  std::function<TyPtr(const TyPtr &)> prune = [&](const TyPtr &tIn) -> TyPtr {
    TyPtr t = tIn;
    while (t && t->kind == Ty::Kind::Var && t->instance) t = t->instance;
    return t;
  };
  std::function<std::string(const TyPtr &)> go =
      [&](const TyPtr &tIn) -> std::string {
    TyPtr t = prune(tIn);
    if (!t) return "?";
    if (t->kind == Ty::Kind::Var) {
      auto it = names.find(t->varId);
      if (it == names.end()) {
        std::string nm;
        nm += static_cast<char>('a' + (next % 26));
        if (next >= 26) nm += std::to_string(next / 26);
        names[t->varId] = nm;
        ++next;
        return nm;
      }
      return it->second;
    }
    if (t->con == "->" && t->args.size() == 2) {
      TyPtr lf          = prune(t->args[0]);
      const bool lhsFun = lf && lf->kind == Ty::Kind::Con && lf->con == "->";
      const std::string from = go(t->args[0]);
      return (lhsFun ? "(" + from + ")" : from) + " -> " + go(t->args[1]);
    }
    if (t->con == "List" && t->args.size() == 1) {
      return "[" + go(t->args[0]) + "]";
    }
    if (t->args.empty()) return t->con;
    std::string out = t->con;
    for (const auto &a : t->args) out += " " + go(a);
    return out;
  };
  return go(root);
}
} // namespace

class TypeChecker::KnownData final : public DataTypes {
public:
  explicit KnownData(const TypeChecker &checker) : checker_(checker) {}
  [[nodiscard]] std::vector<std::string>
  siblings(const std::string &constructor) const override {
    const auto type = checker_.ctorData_.find(constructor);
    if (type == checker_.ctorData_.end()) return {};
    const auto all = checker_.dataCtors_.find(type->second);
    return all == checker_.dataCtors_.end() ? std::vector<std::string>{}
                                            : all->second;
  }
  [[nodiscard]] std::size_t
  arity(const std::string &constructor) const override {
    const auto scheme = checker_.ctors_.find(constructor);
    if (scheme == checker_.ctors_.end()) return 0;
    std::size_t count = 0;
    // A constructor's scheme has its arrows in plain sight: no variable
    // stands for one.
    for (const Ty *at = scheme->second.body.get();
         at->kind == Ty::Kind::Con && at->con == "->";
         at = at->args.back().get())
      ++count;
    return count;
  }
  [[nodiscard]] std::optional<std::size_t>
  fieldPlace(const std::string &constructor,
             const std::string_view field) const override {
    const auto fields = checker_.recordFields_.find(constructor);
    if (fields == checker_.recordFields_.end()) return std::nullopt;
    const auto at = std::ranges::find(fields->second, field);
    if (at == fields->second.end()) return std::nullopt;
    return static_cast<std::size_t>(at - fields->second.begin());
  }

private:
  const TypeChecker &checker_;
};

std::expected<void, TypeError>
TypeChecker::checkCovered(const ECase &e, const TyPtr &scrutinee,
                          const SourceLocation loc) {
  if (partialCases_) return {};
  // A guard may be false, so what is behind one covers nothing.
  std::vector<const PatternNode *> patterns;
  for (const auto &alt : e.alts)
    if (!alt.guard) patterns.push_back(alt.pattern.get());
  const auto missed = uncoveredValue(patterns, KnownData{*this});
  if (!missed) return {};
  return terr(CompileError::NonExhaustiveMatch,
              "case on " + renderCanonical(scrutinee) + " misses " + *missed,
              loc);
}

std::expected<void, TypeError>
TypeChecker::checkCovered(const PatternNode &parameter, const TyPtr &type) {
  if (partialCases_) return {};
  const auto missed = uncoveredValue({&parameter}, KnownData{*this});
  if (!missed) return {};
  return terr(CompileError::NonExhaustiveMatch,
              "a parameter of type " + renderCanonical(type) + " misses " +
                  *missed + "; take it apart with a case",
              parameter.loc);
}

std::expected<std::string, TypeError>
TypeChecker::checkExpression(const Expr &expr) {
  auto t = infer(*expr, globals_);
  if (!t) return std::unexpected(t.error());
  return renderCanonical(*t);
}

std::expected<std::string, TypeError>
TypeChecker::checkProgram(const Program &prog) {
  typeNames_.clear();
  for (const auto &d : prog.decls)
    if (const auto *named = std::get_if<TypeDecl>(&d))
      typeNames_.insert_or_assign(named->name, named);
  // One that no data type uses is to mean something, too.
  for (const auto &d : prog.decls) {
    const auto *named = std::get_if<TypeDecl>(&d);
    if (named == nullptr) continue;
    const std::unordered_map<std::string, TyPtr> variables;
    namesOpen_.assign({named->name});
    auto meaning = typeWritten(*named->aliased, variables);
    namesOpen_.clear();
    if (!meaning) return std::unexpected(meaning.error());
  }
  for (const auto &d : prog.decls) {
    if (std::holds_alternative<DataDecl>(d)) {
      auto r = registerData(std::get<DataDecl>(d));
      if (!r) return std::unexpected(r.error());
    }
  }
  std::vector<Definition> definitions;
  for (const auto &d : prog.decls)
    if (const auto *value = std::get_if<ValueDecl>(&d))
      definitions.push_back({.name   = value->name,
                             .params = value->params,
                             .body   = value->body.get(),
                             .loc    = value->body->loc});
  if (auto bound =
          inferDefinitions(definitions, globals_, std::make_shared<TypeEnv>());
      !bound)
    return std::unexpected(bound.error());
  if (prog.result.has_value()) {
    auto t = infer(*prog.result.value(), globals_);
    if (!t) return std::unexpected(t.error());
    return renderCanonical(*t);
  }
  return std::string("()");
}

// -- Imports (OAF-23 step 3)
// ---------------------------------------------------

std::optional<zigzag::vortex::abi::Signature>
TypeChecker::signatureOf(const std::string &name, const std::size_t arity) {
  using zigzag::vortex::abi::SignatureType;
  using Kind       = SignatureType::Kind;
  const auto found = globals_->vars.find(name);
  if (found == globals_->vars.end()) return std::nullopt;
  std::function<SignatureType(const TyPtr &)> typeOf =
      [&](const TyPtr &in) -> SignatureType {
    const TyPtr type = prune(in);
    // A type with no value of its own in another language is any value.
    static const std::set<std::string, std::less<>> kUnnamed{
        "Cell", "Char", "Dim", "IO", "Scalar", "Unit"};
    if (type->kind == Ty::Kind::Var || kUnnamed.contains(type->con)) return {};
    SignatureType out;
    if (type->con == "Int")
      out.kind = Kind::Int;
    else if (type->con == "Float")
      out.kind = Kind::Float;
    else if (type->con == "Bool")
      out.kind = Kind::Bool;
    else if (type->con == "String")
      out.kind = Kind::Str;
    else if (type->con == "->") {
      // Curried here, called with every argument at once by another language.
      out.kind   = Kind::Function;
      TyPtr rest = type;
      for (; rest->con == "->"; rest = prune(rest->args.back()))
        out.parts.push_back(typeOf(rest->args.front()));
      out.parts.push_back(typeOf(rest));
    } else if (type->con == "List" || type->con == "Tuple") {
      out.kind = type->con == "List" ? Kind::List : Kind::Tuple;
      for (const auto &part : type->args) out.parts.push_back(typeOf(part));
    } else {
      out.kind = Kind::Named;
      out.name = type->con;
    }
    return out;
  };
  zigzag::vortex::abi::Signature out;
  TyPtr type = prune(found->second.body);
  for (std::size_t i = 0; i < arity; ++i) {
    if (type->con != "->" || type->args.size() != 2) return std::nullopt;
    out.parameters.push_back(
        {.type = typeOf(type->args.front()), .several = false});
    type = prune(type->args.back());
  }
  // The call performs an action and answers what it answers.
  if (type->con == "IO" && type->args.size() == 1) type = type->args.front();
  out.answer = typeOf(type);
  return out;
}

bool TypeChecker::answersAction(const std::string &name) {
  const auto found = globals_->vars.find(name);
  if (found == globals_->vars.end()) return false;
  TyPtr type = prune(found->second.body);
  while (type->con == "->" && type->args.size() == 2)
    type = prune(type->args.back());
  return type->con == "IO";
}

std::optional<std::string> TypeChecker::schemeText(const std::string &name) {
  const Scheme *scheme = nullptr;
  if (const auto it = globals_->vars.find(name); it != globals_->vars.end())
    scheme = &it->second;
  else if (const auto ctor = ctors_.find(name); ctor != ctors_.end())
    scheme = &ctor->second;
  if (scheme == nullptr) return std::nullopt;
  // Every variable is written by a name of its own; the reader quantifies
  // them all, which is what a generalized top-level scheme says.
  std::unordered_map<int, std::string> names;
  std::function<std::string(const TyPtr &)> go =
      [&](const TyPtr &in) -> std::string {
    const TyPtr t = prune(in);
    if (t->kind == Ty::Kind::Var) {
      const auto [it, fresh] = names.try_emplace(t->varId);
      if (fresh) it->second = "t" + std::to_string(names.size() - 1);
      return it->second;
    }
    if (t->args.empty()) return t->con;
    std::string out = "(" + t->con;
    for (const auto &a : t->args) out += " " + go(a);
    return out + ")";
  };
  return go(scheme->body);
}

std::expected<Scheme, TypeError>
TypeChecker::parseScheme(const std::string_view text,
                         const SourceLocation loc) {
  std::vector<std::string_view> tokens;
  for (std::size_t i = 0; i < text.size();) {
    const char c = text[i];
    if (c == ' ' || c == '\t' || c == '\n') {
      ++i;
    } else if (c == '(' || c == ')') {
      tokens.push_back(text.substr(i, 1));
      ++i;
    } else {
      const auto end = text.find_first_of(" \t\n()", i);
      const auto n = end == std::string_view::npos ? text.size() - i : end - i;
      tokens.push_back(text.substr(i, n));
      i += n;
    }
  }
  const auto bad = [&](const std::string &why) {
    return terr(CompileError::TypeMismatch,
                "imported type '" + std::string(text) + "' " + why, loc);
  };
  Scheme scheme;
  std::unordered_map<std::string, TyPtr> vars;
  std::size_t at = 0;
  std::function<std::expected<TyPtr, TypeError>()> one =
      [&]() -> std::expected<TyPtr, TypeError> {
    if (at >= tokens.size()) return bad("ends early");
    const auto token = tokens[at++];
    if (token == ")") return bad("has an unmatched ')'");
    if (token != "(") {
      if (std::islower(static_cast<unsigned char>(token.front())) != 0) {
        const auto [it, fresh] = vars.try_emplace(std::string(token));
        if (fresh) {
          it->second = freshVar();
          scheme.vars.push_back(it->second->varId);
        }
        return it->second;
      }
      return tycon(std::string(token));
    }
    if (at >= tokens.size() || tokens[at] == "(" || tokens[at] == ")")
      return bad("applies no constructor");
    std::string con(tokens[at++]);
    std::vector<TyPtr> args;
    while (at < tokens.size() && tokens[at] != ")") {
      auto arg = one();
      if (!arg) return arg;
      args.push_back(std::move(*arg));
    }
    if (at >= tokens.size()) return bad("has an unclosed '('");
    ++at;
    if (con == "->" && args.size() != 2)
      return bad("applies -> to " + std::to_string(args.size()) +
                 " types, not 2");
    return tycon(std::move(con), std::move(args));
  };
  auto body = one();
  if (!body) return std::unexpected(body.error());
  if (at != tokens.size()) return bad("has text after its type");
  scheme.body = std::move(*body);
  return scheme;
}

std::expected<void, TypeError>
TypeChecker::declareImport(const std::string &name, const std::string_view text,
                           const SourceLocation loc) {
  auto scheme = parseScheme(text, loc);
  if (!scheme) return std::unexpected(scheme.error());
  globals_->vars[name] = std::move(*scheme);
  return {};
}

std::expected<void, TypeError> TypeChecker::declareImportedConstructor(
    const std::string &name, const std::string_view text,
    const std::vector<std::string> &fields, const SourceLocation loc) {
  auto scheme = parseScheme(text, loc);
  if (!scheme) return std::unexpected(scheme.error());
  std::vector<TyPtr> argTys;
  TyPtr result = scheme->body;
  while (result->kind == Ty::Kind::Con && result->con == "->") {
    argTys.push_back(result->args[0]);
    result = result->args[1];
  }
  if (result->kind != Ty::Kind::Con)
    return terr(CompileError::TypeMismatch,
                "imported constructor '" + name + "' builds no data type", loc);
  const std::string &data = result->con;
  ctorData_[name]         = data;
  auto &siblings          = dataCtors_[data];
  if (std::ranges::find(siblings, name) == siblings.end())
    siblings.push_back(name);
  if (!fields.empty() && fields.size() == argTys.size()) {
    recordFields_[name] = fields;
    for (std::size_t i = 0; i < fields.size(); ++i)
      fieldAccessors_[fields[i]] =
          Scheme{.vars = scheme->vars, .body = tyFun(result, argTys[i])};
  }
  ctors_[name] = std::move(*scheme);
  return {};
}

std::expected<void, TypeError>
TypeChecker::declareUnseenConstructor(const std::string &name,
                                      const std::string_view text,
                                      const SourceLocation loc) {
  const auto scheme = parseScheme(text, loc);
  if (!scheme) return std::unexpected(scheme.error());
  TyPtr result = scheme->body;
  while (result->kind == Ty::Kind::Con && result->con == "->")
    result = result->args.back();
  if (result->kind != Ty::Kind::Con) return {};
  auto &siblings = dataCtors_[result->con];
  if (!std::ranges::contains(siblings, name)) siblings.push_back(name);
  return {};
}

void TypeChecker::declareForeign(const std::string &name,
                                 const std::size_t arity,
                                 const bool listResult) {
  Scheme scheme;
  const auto var = [&] {
    auto v = freshVar();
    scheme.vars.push_back(v->varId);
    return v;
  };
  TyPtr body = listResult ? tyList(var()) : var();
  for (std::size_t i = 0; i < arity; ++i) body = tyFun(var(), body);
  scheme.body          = std::move(body);
  globals_->vars[name] = std::move(scheme);
}

void TypeChecker::declarePredicate(const std::string &name,
                                   const std::size_t arity) {
  auto &arities = predicates_[name];
  if (arities.empty()) declareForeign(name, arity, true);
  arities.push_back(arity);
}

std::expected<void, TypeError>
TypeChecker::declareSignedPredicate(const std::string &name,
                                    const std::size_t arity,
                                    const std::string_view text) {
  predicates_[name] = {arity};
  return declareImport(name, text);
}

} // namespace xanadu::vlace
