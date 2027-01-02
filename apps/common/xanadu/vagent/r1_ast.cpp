#include "common/xanadu/vagent/r1_ast.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "common/xanadu/vagent/meta.hpp"
#include "common/xanadu/vagent/records.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/dim_vector.hpp"

namespace xanadu::vagent {

void setPlace(zigzag::ArenaManifold &arena, zigzag::vortex::VortexCore &core,
              const zigzag::CellRef node, const SourceLocation place) {
  zigzag::expectWritten(arena.link(
      node, core.findOrMintDimension("d.at"), zigzag::Posward,
      arena.makeCell(std::format("{}:{}", place.line, place.column))));
}

bool holdsTree(const std::string_view key) {
  return key == "initializer" || key == "guard" || key == "deadline" ||
         key == "recovery" || key == "scope" || key == "recipients" ||
         key == "trigger" || key == "goalPattern" || key == "pattern";
}

std::string placeOf(const zigzag::ArenaManifold &arena,
                    const zigzag::vortex::VortexCore &core,
                    const zigzag::CellRef node) {
  const auto dim  = core.findDimension("d.at");
  const auto held = dim ? arena.linked(node, *dim, zigzag::Posward)
                        : std::optional<zigzag::CellRef>{};
  return held ? std::string{arena.textOf(*held)} : std::string{};
}

void readPlace(const zigzag::ArenaManifold &arena,
               const zigzag::vortex::VortexCore &core,
               const zigzag::CellRef node, SourceLocation &place) {
  const auto text = placeOf(arena, core, node);
  const auto end  = text.data() + text.size();
  const auto line = std::from_chars(text.data(), end, place.line);
  if (line.ptr != end) std::from_chars(line.ptr + 1, end, place.column);
}

namespace {

using zigzag::CellRef;
using zigzag::Posward;

} // namespace

std::optional<Type> parseTypeString(std::string_view s) {
  while (!s.empty() && s.front() == ' ') s.remove_prefix(1);
  while (!s.empty() && s.back() == ' ') s.remove_suffix(1);
  if (s.empty()) return std::nullopt;
  if (s == "()") return Type{"()", {}};
  if (s.front() == '[' && s.back() == ']') {
    auto inner = parseTypeString(s.substr(1, s.size() - 2));
    if (!inner) return std::nullopt;
    return Type{"List", {std::move(*inner)}};
  }
  // `(A, B) -> C`, and with a `*` after it one of several answers.
  if (s.front() == '(') {
    int depth = 0;
    std::size_t close{0};
    for (; close < s.size(); ++close)
      if (depth += s[close] == '(' ? 1 : s[close] == ')' ? -1 : 0; depth == 0)
        break;
    constexpr std::string_view kArrow{") -> "};
    if (close < s.size() && s.substr(close).starts_with(kArrow)) {
      auto gives         = s.substr(close + kArrow.size());
      const bool several = gives.ends_with('*');
      if (several) gives.remove_suffix(1);
      auto takes        = close == 1 ? std::optional{Type{}}
                                     : parseTypeString(std::format(
                                    "Tuple<{}>", s.substr(1, close - 1)));
      const auto result = parseTypeString(gives);
      if (!takes || !result) return std::nullopt;
      takes->name = several ? kSeveralFunctionType : kFunctionType;
      takes->arguments.push_back(several ? Type{"List", {*result}} : *result);
      return takes;
    }
  }
  const auto less = s.find('<');
  if (less != std::string_view::npos && s.back() == '>') {
    std::string base(s.substr(0, less));
    std::string_view argsStr = s.substr(less + 1, s.size() - less - 2);
    std::vector<Type> args;
    std::size_t start = 0;
    int depth         = 0;
    for (std::size_t i = 0; i <= argsStr.size(); ++i) {
      if (i == argsStr.size() || (argsStr[i] == ',' && depth == 0)) {
        std::string_view arg = argsStr.substr(start, i - start);
        auto parsedArg       = parseTypeString(arg);
        if (!parsedArg) return std::nullopt;
        args.push_back(std::move(*parsedArg));
        start = i + 1;
      } else if (argsStr[i] == '<' || argsStr[i] == '[' || argsStr[i] == '(') {
        depth++;
      } else if (argsStr[i] == ']' || argsStr[i] == ')' ||
                 (argsStr[i] == '>' && argsStr[i - 1] != '-')) {
        depth--;
      }
    }
    return Type{std::move(base), std::move(args)};
  }
  return Type{std::string(s), {}};
}

void ensureR1AstVocabulary(zigzag::ArenaManifold &arena,
                           zigzag::vortex::VortexCore &core,
                           zigzag::CellRef programRoot) {
  if (!arena.contains(programRoot)) return;
  const auto astKindsDim = core.findOrMintDimension("d.ast.kinds");
  if (!zigzag::rankAfter(arena, programRoot, astKindsDim).empty()) {
    return;
  }
  CellRef tail = programRoot;
  for (const auto kindStr : kR1AstKinds) {
    const auto cell = arena.makeCell(kindStr);
    zigzag::expectWritten(arena.link(tail, astKindsDim, Posward, cell));
    tail = cell;
  }
}

std::string_view r1KindTag(const Expr &expr) {
  switch (expr.kind) {
  case ExprKind::Integer:
    return "lit.int";
  case ExprKind::Float:
    return "lit.float";
  case ExprKind::String:
    return "lit.str";
  case ExprKind::Unit:
  case ExprKind::None:
    return "lit.unit";
  case ExprKind::Identifier:
    return "ident";
  case ExprKind::LogicVariable:
    return "variable";
  case ExprKind::Unary:
    return "unary";
  case ExprKind::Binary:
    return (expr.text == ":=") ? "assign" : "binary";
  case ExprKind::Call:
    return "call";
  case ExprKind::Field:
    return "field";
  case ExprKind::Let:
    return "let";
  case ExprKind::If:
    return "if";
  case ExprKind::Block:
    return "block";
  case ExprKind::List:
    return "list";
  case ExprKind::Cells:
    return "cells";
  case ExprKind::Believes:
    return "believes";
  case ExprKind::Code:
    return "code";
  case ExprKind::Record:
    return "record";
  case ExprKind::Term:
    return "term";
  case ExprKind::While:
    return "while";
  case ExprKind::For:
    return "for";
  case ExprKind::Return:
    return "return";
  case ExprKind::Fail:
    return "fail";
  case ExprKind::Yield:
    return "yield";
  case ExprKind::Consume:
    return "consume";
  case ExprKind::Emit:
    return "emit";
  case ExprKind::Tell:
    return "tell";
  case ExprKind::Untell:
    return "untell";
  case ExprKind::Believe:
    return "believe";
  case ExprKind::Forget:
    return "forget";
  case ExprKind::Revise:
    return "revise";
  case ExprKind::Spawn:
    return "spawn";
  case ExprKind::Adopt:
    return "adopt";
  case ExprKind::Achieve:
    return "achieve";
  case ExprKind::Ask:
    return "ask";
  case ExprKind::AwaitTerm:
    return "await.term";
  case ExprKind::AwaitEvent:
    return "await.event";
  case ExprKind::Drop:
    return "drop";
  case ExprKind::Install:
    return "install";
  case ExprKind::Uninstall:
    return "uninstall";
  case ExprKind::Mount:
    return "mount";
  case ExprKind::Unmount:
    return "unmount";
  case ExprKind::Stop:
    return "stop";
  case ExprKind::Terminate:
    return "terminate";
  case ExprKind::Splice:
    return "splice";
  case ExprKind::Static:
    return "static";
  case ExprKind::Match:
    return "match";
  case ExprKind::MatchArm:
    return "match.arm";
  case ExprKind::Map:
    return "map";
  case ExprKind::Tuple:
    return "tuple";
  case ExprKind::TuplePattern:
    return "pattern.tuple";
  case ExprKind::ListPattern:
    return "pattern.list";
  case ExprKind::RecordPattern:
    return "pattern.record";
  case ExprKind::WildcardPattern:
    return "pattern.wildcard";
  case ExprKind::CtorPattern:
    return "pattern.ctor";
  case ExprKind::MicroVersionLiteral:
    return "lit.microversion";
  case ExprKind::Duration:
    return "lit.duration";
  case ExprKind::Range:
    return "range";
  case ExprKind::Index:
    return "index";
  case ExprKind::ForBelieves:
    return "for.believes";
  case ExprKind::FindAll:
    return "findall";
  }
  return {};
}

std::string_view r1KindTag(const DeclKind kind) {
  switch (kind) {
  case DeclKind::Agent:
    return "decl.agent";
  case DeclKind::Event:
    return "decl.event";
  case DeclKind::Record:
    return "decl.record";
  case DeclKind::Predicate:
    return "decl.predicate";
  case DeclKind::Question:
    return "decl.question";
  case DeclKind::Capacity:
    return "decl.capacity";
  case DeclKind::Skill:
    return "decl.skill";
  case DeclKind::Behavior:
    return "decl.behavior";
  case DeclKind::Goal:
    return "decl.goal";
  case DeclKind::Plan:
    return "decl.plan";
  case DeclKind::Method:
    return "decl.fn";
  case DeclKind::Answer:
    return "decl.answer";
  case DeclKind::Handler:
    return "decl.handler";
  case DeclKind::Field:
    return "decl.field";
  case DeclKind::Uses:
    return "decl.uses";
  case DeclKind::Install:
    return "decl.install";
  case DeclKind::BehaviorUse:
    return "decl.behavioruse";
  case DeclKind::Belief:
    return "decl.belief";
  case DeclKind::Lifecycle:
    return "decl.lifecycle";
  }
  return {};
}

namespace {

bool isPattern(const ExprKind kind) {
  return kind == ExprKind::TuplePattern || kind == ExprKind::ListPattern ||
         kind == ExprKind::RecordPattern || kind == ExprKind::CtorPattern;
}

/// A name that a pattern binds is an "ident" there, as the name's uses are. A
/// variable of a term or a query is a "variable": a name in its place would be
/// a value.
std::expected<zigzag::CellRef, std::string>
marshalExpr(zigzag::ArenaManifold &arena, zigzag::vortex::VortexCore &core,
            const Expr &expr, const bool inPattern) {
  const auto kindTag = inPattern && expr.kind == ExprKind::LogicVariable
                           ? std::string_view{"ident"}
                           : r1KindTag(expr);
  if (kindTag.empty())
    return std::unexpected(
        std::format("marshalAstToR1: unsupported ExprKind {}",
                    static_cast<int>(expr.kind)));

  const auto node = arena.makeCell(kindTag);
  zigzag::expectWritten(
      arena.link(node, core.dims().name, Posward, arena.makeCell(expr.text)));

  if (expr.annotation) {
    zigzag::expectWritten(
        arena.link(node, core.dims().values, Posward,
                   arena.makeCell(typeName(*expr.annotation))));
  }

  setPlace(arena, core, node, expr.loc);

  // ExprPtr-valued optional fields ride vars records — guard/recovery plus
  // scope (believes-from), recipients and deadline (action forms) — so the
  // round-trip stays field-faithful rather than kind-only.
  const std::pair<std::string_view, const ExprPtr *> exprFields[] = {
      {"guard", &expr.guard},       {"recovery", &expr.recovery},
      {"scope", &expr.scope},       {"recipients", &expr.recipients},
      {"deadline", &expr.deadline},
  };
  for (const auto &[key, field] : exprFields) {
    if (!*field) continue;
    if (const auto r = varsRecord(arena, core, node, key, true)) {
      if (auto sub = marshalAstToR1(arena, core, **field)) {
        zigzag::expectWritten(
            arena.link(*r, core.dims().values, Posward, *sub));
      }
    }
  }

  if (expr.binding) {
    if (const auto r = varsRecord(arena, core, node, "binding", true)) {
      zigzag::expectWritten(arena.link(*r, core.dims().values, Posward,
                                       arena.makeCell(*expr.binding)));
    }
  }

  // Expr::names carries record/record-pattern field names and the
  // destructuring `for (k, v)` loop variables — parallel to no child, so
  // each name rides its own indexed vars record ("name.0", "name.1", …);
  // varsRecord keys are unique per owner, hence the index suffix.
  for (std::size_t i = 0; i < expr.names.size(); ++i) {
    if (const auto r =
            varsRecord(arena, core, node, "name." + std::to_string(i), true)) {
      zigzag::expectWritten(arena.link(*r, core.dims().values, Posward,
                                       arena.makeCell(expr.names[i])));
    }
  }

  std::optional<CellRef> prevChild;
  for (std::size_t i = 0; i < expr.children.size(); ++i) {
    if (!expr.children[i]) continue;
    // The first child of an arm, and of a `let` that takes a value apart.
    const bool first = i == 0 && (expr.kind == ExprKind::MatchArm ||
                                  (expr.kind == ExprKind::Let &&
                                   expr.children.size() == 2));
    const bool rest = inPattern && expr.kind == ExprKind::Unary; // `...x`
    auto childRes   = marshalExpr(arena, core, *expr.children[i],
                                  first || rest || isPattern(expr.kind));
    if (!childRes) return std::unexpected(childRes.error());
    const CellRef child = *childRes;
    if (i == 0) {
      zigzag::expectWritten(arena.link(node, core.dims().grab, Posward, child));
    } else {
      zigzag::expectWritten(arena.link(zigzag::toWire(prevChild),
                                       core.dims().step, Posward, child));
    }
    prevChild = child;
  }

  return node;
}

} // namespace

std::expected<zigzag::CellRef, std::string>
marshalAstToR1(zigzag::ArenaManifold &arena, zigzag::vortex::VortexCore &core,
               const Expr &expr) {
  return marshalExpr(arena, core, expr, false);
}

std::expected<ExprPtr, std::string>
unmarshalR1ToAst(const zigzag::ArenaManifold &arena,
                 const zigzag::vortex::VortexCore &core, zigzag::CellRef root) {
  if (!arena.contains(root)) {
    return std::unexpected("unmarshalR1ToAst: root is not a valid arena cell");
  }

  const auto kindTag = arena.textOf(root);
  ExprKind kind      = ExprKind::Unit;
  if (kindTag == "lit.int") {
    kind = ExprKind::Integer;
  } else if (kindTag == "lit.float") {
    kind = ExprKind::Float;
  } else if (kindTag == "lit.str") {
    kind = ExprKind::String;
  } else if (kindTag == "lit.unit") {
    kind = ExprKind::Unit;
  } else if (kindTag == "ident") {
    kind = ExprKind::Identifier;
  } else if (kindTag == "variable") {
    kind = ExprKind::LogicVariable;
  } else if (kindTag == "unary") {
    kind = ExprKind::Unary;
  } else if (kindTag == "binary") {
    kind = ExprKind::Binary;
  } else if (kindTag == "call") {
    kind = ExprKind::Call;
  } else if (kindTag == "field") {
    kind = ExprKind::Field;
  } else if (kindTag == "let") {
    kind = ExprKind::Let;
  } else if (kindTag == "assign") {
    kind = ExprKind::Binary;
  } else if (kindTag == "if") {
    kind = ExprKind::If;
  } else if (kindTag == "block") {
    kind = ExprKind::Block;
  } else if (kindTag == "list") {
    kind = ExprKind::List;
  } else if (kindTag == "cells") {
    kind = ExprKind::Cells;
  } else if (kindTag == "believes") {
    kind = ExprKind::Believes;
  } else if (kindTag == "code") {
    kind = ExprKind::Code;
  } else if (kindTag == "record") {
    kind = ExprKind::Record;
  } else if (kindTag == "term") {
    kind = ExprKind::Term;
  } else if (kindTag == "while") {
    kind = ExprKind::While;
  } else if (kindTag == "for") {
    kind = ExprKind::For;
  } else if (kindTag == "return") {
    kind = ExprKind::Return;
  } else if (kindTag == "fail") {
    kind = ExprKind::Fail;
  } else if (kindTag == "yield") {
    kind = ExprKind::Yield;
  } else if (kindTag == "consume") {
    kind = ExprKind::Consume;
  } else if (kindTag == "emit") {
    kind = ExprKind::Emit;
  } else if (kindTag == "tell") {
    kind = ExprKind::Tell;
  } else if (kindTag == "untell") {
    kind = ExprKind::Untell;
  } else if (kindTag == "believe") {
    kind = ExprKind::Believe;
  } else if (kindTag == "forget") {
    kind = ExprKind::Forget;
  } else if (kindTag == "revise") {
    kind = ExprKind::Revise;
  } else if (kindTag == "spawn") {
    kind = ExprKind::Spawn;
  } else if (kindTag == "adopt") {
    kind = ExprKind::Adopt;
  } else if (kindTag == "achieve") {
    kind = ExprKind::Achieve;
  } else if (kindTag == "ask") {
    kind = ExprKind::Ask;
  } else if (kindTag == "await.term") {
    kind = ExprKind::AwaitTerm;
  } else if (kindTag == "await.event") {
    kind = ExprKind::AwaitEvent;
  } else if (kindTag == "drop") {
    kind = ExprKind::Drop;
  } else if (kindTag == "install") {
    kind = ExprKind::Install;
  } else if (kindTag == "uninstall") {
    kind = ExprKind::Uninstall;
  } else if (kindTag == "mount") {
    kind = ExprKind::Mount;
  } else if (kindTag == "unmount") {
    kind = ExprKind::Unmount;
  } else if (kindTag == "stop") {
    kind = ExprKind::Stop;
  } else if (kindTag == "terminate") {
    kind = ExprKind::Terminate;
  } else if (kindTag == "splice") {
    kind = ExprKind::Splice;
  } else if (kindTag == "static") {
    kind = ExprKind::Static;
  } else if (kindTag == "match") {
    kind = ExprKind::Match;
  } else if (kindTag == "match.arm") {
    kind = ExprKind::MatchArm;
  } else if (kindTag == "map") {
    kind = ExprKind::Map;
  } else if (kindTag == "tuple") {
    kind = ExprKind::Tuple;
  } else if (kindTag == "pattern.tuple") {
    kind = ExprKind::TuplePattern;
  } else if (kindTag == "pattern.list") {
    kind = ExprKind::ListPattern;
  } else if (kindTag == "pattern.record") {
    kind = ExprKind::RecordPattern;
  } else if (kindTag == "pattern.wildcard") {
    kind = ExprKind::WildcardPattern;
  } else if (kindTag == "pattern.ctor") {
    kind = ExprKind::CtorPattern;
  } else if (kindTag == "lit.microversion") {
    kind = ExprKind::MicroVersionLiteral;
  } else if (kindTag == "lit.duration") {
    kind = ExprKind::Duration;
  } else if (kindTag == "range") {
    kind = ExprKind::Range;
  } else if (kindTag == "index") {
    kind = ExprKind::Index;
  } else if (kindTag == "for.believes") {
    kind = ExprKind::ForBelieves;
  } else if (kindTag == "findall") {
    kind = ExprKind::FindAll;
  } else {
    return std::unexpected(std::format(
        "unmarshalR1ToAst: unrecognized R1 AST kind tag '{}'", kindTag));
  }

  auto expr  = std::make_unique<Expr>();
  expr->kind = kind;
  if (kindTag == "assign") {
    expr->text = ":=";
  }
  if (const auto nCell = arena.linked(root, core.dims().name, Posward)) {
    const auto t = arena.textOf(*nCell);
    if (!t.empty() || kindTag != "assign") {
      expr->text = t;
    }
  }

  if (const auto vCell = arena.linked(root, core.dims().values, Posward)) {
    const auto tStr = arena.textOf(*vCell);
    if (!tStr.empty()) {
      expr->annotation = parseTypeString(tStr);
    }
  }

  readPlace(arena, core, root, expr->loc);

  // The records ride vagent's record-key rank (varsRecord), not d.vars.
  const auto recordDim = core.findDimension(kRecordKeyDimName);
  if (recordDim)
    for (const auto rec : zigzag::rankAfter(arena, root, *recordDim)) {
      const auto k = arena.textOf(rec);
      if (k == "guard" || k == "recovery" || k == "scope" ||
          k == "recipients" || k == "deadline") {
        // The ExprPtr-valued optional fields marshalAstToR1 writes as vars
        // records — restore whichever slot the key names.
        ExprPtr *slot = k == "guard"        ? &expr->guard
                        : k == "recovery"   ? &expr->recovery
                        : k == "scope"      ? &expr->scope
                        : k == "recipients" ? &expr->recipients
                                            : &expr->deadline;
        if (const auto v = arena.linked(rec, core.dims().values, Posward)) {
          if (auto sub = unmarshalR1ToAst(arena, core, *v)) {
            *slot = std::move(*sub);
          }
        }
      } else if (k == "binding") {
        if (const auto v = arena.linked(rec, core.dims().values, Posward)) {
          expr->binding = arena.textOf(*v);
        }
      } else if (k.starts_with("name.")) {
        // Indexed "name.N" records marshal Expr::names in rank order —
        // record fields and `for (k, v)` destructuring variables.
        if (const auto v = arena.linked(rec, core.dims().values, Posward)) {
          expr->names.push_back(arena.textOf(*v));
        }
      }
    }

  if (const auto firstChild = arena.linked(root, core.dims().grab, Posward)) {
    for (const auto childCell :
         zigzag::rank(arena, *firstChild, core.dims().step)) {
      auto childRes = unmarshalR1ToAst(arena, core, childCell);
      if (!childRes) return std::unexpected(childRes.error());
      expr->children.push_back(std::move(*childRes));
    }
  }

  return expr;
}

std::expected<zigzag::CellRef, std::string>
marshalDeclToR1(zigzag::ArenaManifold &arena, zigzag::vortex::VortexCore &core,
                const Decl &decl) {
  const auto kindTag = r1KindTag(decl.kind);
  if (kindTag.empty())
    return std::unexpected(
        std::format("marshalDeclToR1: unsupported DeclKind {}",
                    static_cast<int>(decl.kind)));

  const auto node = arena.makeCell(kindTag);
  zigzag::expectWritten(
      arena.link(node, core.dims().name, Posward, arena.makeCell(decl.name)));

  if (decl.result) {
    zigzag::expectWritten(arena.link(node, core.dims().values, Posward,
                                     arena.makeCell(typeName(*decl.result))));
  }

  setPlace(arena, core, node, decl.loc);

  // The plan's structural GoalPattern rides a vars record like an
  // expression's guard/recovery — it is a CtorPattern AST cell, not a
  // decl child, so the grab/step chain stays params→members→arms→body.
  if (decl.goalPattern) {
    if (const auto r = varsRecord(arena, core, node, "goalPattern", true)) {
      if (auto gRes = marshalAstToR1(arena, core, *decl.goalPattern)) {
        zigzag::expectWritten(
            arena.link(*r, core.dims().values, Posward, *gRes));
      }
    }
  }

  // Remaining scalar/string/ExprPtr fields ride vars records so declaration
  // round-trip is field-faithful, not kind-only.
  const auto putText = [&](std::string_view key, std::string_view text) {
    if (const auto r = varsRecord(arena, core, node, key, true)) {
      zigzag::expectWritten(
          arena.link(*r, core.dims().values, Posward, arena.makeCell(text)));
    }
  };
  const auto putInt = [&](std::string_view key, std::int64_t v) {
    if (const auto r = varsRecord(arena, core, node, key, true)) {
      zigzag::expectWritten(
          arena.link(*r, core.dims().values, Posward, arena.makeScalarCell(v)));
    }
  };
  const auto putExpr = [&](std::string_view key, const ExprPtr &e) {
    if (!e) return;
    if (const auto r = varsRecord(arena, core, node, key, true)) {
      if (auto sub = marshalAstToR1(arena, core, *e)) {
        zigzag::expectWritten(
            arena.link(*r, core.dims().values, Posward, *sub));
      }
    }
  };

  for (std::size_t i = 0; i < decl.names.size(); ++i)
    putText("name." + std::to_string(i), decl.names[i]);
  if (decl.target) putText("target", *decl.target);
  if (decl.goalKind)
    putText("goalKind", decl.goalKind == GoalKind::Achieve   ? "achieve"
                        : decl.goalKind == GoalKind::Perform ? "perform"
                                                             : "maintain");
  if (decl.planBindings) {
    // The marker record preserves engaged-vs-absent — `plan G()` binds
    // nothing yet still counts as a present (empty) binding list.
    putInt("planBindings",
           static_cast<std::int64_t>(decl.planBindings->size()));
    for (std::size_t i = 0; i < decl.planBindings->size(); ++i)
      putText("planBinding." + std::to_string(i), (*decl.planBindings)[i]);
  }
  if (decl.binding) putText("binding", *decl.binding);
  if (decl.priority) putInt("priority", *decl.priority);
  if (decl.native) putInt("native", 1);
  if (decl.effect) putInt("effect", 1);
  if (decl.preempts) putInt("preempts", 1);
  putExpr("guard", decl.guard);
  putExpr("initializer", decl.initializer);
  putExpr("trigger", decl.trigger);
  putExpr("deadline", decl.deadline);

  std::optional<CellRef> prevChild;
  const auto attachChild = [&](CellRef child) {
    if (!prevChild) {
      zigzag::expectWritten(arena.link(node, core.dims().grab, Posward, child));
    } else {
      zigzag::expectWritten(
          arena.link(*prevChild, core.dims().step, Posward, child));
    }
    prevChild = child;
  };

  for (const auto &param : decl.parameters) {
    const auto pCell = arena.makeCell("param");
    zigzag::expectWritten(arena.link(pCell, core.dims().name, Posward,
                                     arena.makeCell(param.name)));
    zigzag::expectWritten(arena.link(pCell, core.dims().values, Posward,
                                     arena.makeCell(typeName(param.type))));
    if (param.key)
      if (const auto r = varsRecord(arena, core, pCell, "key", true))
        zigzag::expectWritten(
            arena.link(*r, core.dims().values, Posward, arena.makeCell("1")));
    setPlace(arena, core, pCell, param.loc);
    attachChild(pCell);
  }

  for (const auto &member : decl.members) {
    auto mRes = marshalDeclToR1(arena, core, member);
    if (!mRes) return mRes;
    attachChild(*mRes);
  }

  for (const auto &arm : decl.planArms) {
    const auto armCell = arena.makeCell("plan.arm");
    setPlace(arena, core, armCell, arm.loc);
    const auto put = [&](const std::string_view key, const ExprPtr &held,
                         const bool inPattern) {
      if (!held) return;
      if (const auto r = varsRecord(arena, core, armCell, key, true))
        if (const auto tree = marshalExpr(arena, core, *held, inPattern))
          zigzag::expectWritten(
              arena.link(*r, core.dims().values, Posward, *tree));
    };
    put("pattern", arm.pattern, true);
    put("guard", arm.guard, false);
    if (arm.body) {
      auto bRes = marshalAstToR1(arena, core, *arm.body);
      if (bRes) {
        zigzag::expectWritten(
            arena.link(armCell, core.dims().grab, Posward, *bRes));
      }
    }
    attachChild(armCell);
  }

  // Contracts and goal clauses carry a kind token plus a condition
  // expression — the same name/values/grab triple plan.arm uses, tagged
  // "contract"/"goalclause" so unmarshal routes them out of the body slot.
  for (const auto &contract : decl.contracts) {
    const auto cCell = arena.makeCell("contract");
    zigzag::expectWritten(arena.link(
        cCell, core.dims().values, Posward,
        arena.makeCell(contract.postcondition ? "ensures" : "requires")));
    setPlace(arena, core, cCell, contract.loc);
    if (contract.condition) {
      auto cRes = marshalAstToR1(arena, core, *contract.condition);
      if (!cRes) return cRes;
      zigzag::expectWritten(
          arena.link(cCell, core.dims().grab, Posward, *cRes));
    }
    attachChild(cCell);
  }

  for (const auto &clause : decl.goalClauses) {
    const auto gCell = arena.makeCell("goalclause");
    zigzag::expectWritten(arena.link(
        gCell, core.dims().values, Posward,
        arena.makeCell(clause.kind == GoalClause::Kind::Succeed ? "succeed"
                       : clause.kind == GoalClause::Kind::Drop  ? "drop"
                                                                : "holds")));
    setPlace(arena, core, gCell, clause.loc);
    if (clause.condition) {
      auto gRes = marshalAstToR1(arena, core, *clause.condition);
      if (!gRes) return gRes;
      zigzag::expectWritten(
          arena.link(gCell, core.dims().grab, Posward, *gRes));
    }
    attachChild(gCell);
  }

  if (decl.body) {
    auto bRes = marshalAstToR1(arena, core, *decl.body);
    if (!bRes) return bRes;
    attachChild(*bRes);
  }

  return node;
}

std::expected<zigzag::CellRef, std::string>
marshalProgramToR1(zigzag::ArenaManifold &arena,
                   zigzag::vortex::VortexCore &core, const Program &program) {
  const auto root = arena.makeCell("program");
  if (program.module) {
    zigzag::expectWritten(arena.link(root, core.dims().name, Posward,
                                     arena.makeCell(*program.module)));
  }

  std::optional<CellRef> prevChild;
  const auto attachChild = [&](CellRef child) {
    if (!prevChild) {
      zigzag::expectWritten(arena.link(root, core.dims().grab, Posward, child));
    } else {
      zigzag::expectWritten(
          arena.link(*prevChild, core.dims().step, Posward, child));
    }
    prevChild = child;
  };

  for (const auto &imp : program.imports) {
    const auto impCell = arena.makeCell("import");
    zigzag::expectWritten(arena.link(impCell, core.dims().name, Posward,
                                     arena.makeCell(imp.path)));
    setPlace(arena, core, impCell, imp.loc);
    const auto put = [&](const std::string &key, const std::string_view text) {
      if (const auto r = varsRecord(arena, core, impCell, key, true))
        zigzag::expectWritten(
            arena.link(*r, core.dims().values, Posward, arena.makeCell(text)));
    };
    if (imp.alias) put("alias", *imp.alias);
    for (std::size_t i = 0; i < imp.symbols.size(); ++i) {
      const auto &symbol = imp.symbols[i];
      put(std::format("name.{}", i), symbol.name);
      if (symbol.local != symbol.name)
        put(std::format("local.{}", i), symbol.local);
      if (!symbol.signature.empty())
        put(std::format("signature.{}", i), symbol.signature);
    }
    attachChild(impCell);
  }

  for (const auto &decl : program.declarations) {
    auto dRes = marshalDeclToR1(arena, core, decl);
    if (!dRes) return dRes;
    attachChild(*dRes);
  }

  return root;
}

std::expected<Decl, std::string>
unmarshalR1ToDecl(const zigzag::ArenaManifold &arena,
                  const zigzag::vortex::VortexCore &core,
                  zigzag::CellRef root) {
  if (!arena.contains(root)) {
    return std::unexpected("unmarshalR1ToDecl: invalid cell");
  }
  const auto kindTag = arena.textOf(root);
  Decl decl;
  if (kindTag == "decl.agent") {
    decl.kind = DeclKind::Agent;
  } else if (kindTag == "decl.event") {
    decl.kind = DeclKind::Event;
  } else if (kindTag == "decl.record") {
    decl.kind = DeclKind::Record;
  } else if (kindTag == "decl.predicate") {
    decl.kind = DeclKind::Predicate;
  } else if (kindTag == "decl.question") {
    decl.kind = DeclKind::Question;
  } else if (kindTag == "decl.capacity") {
    decl.kind = DeclKind::Capacity;
  } else if (kindTag == "decl.skill") {
    decl.kind = DeclKind::Skill;
  } else if (kindTag == "decl.behavior") {
    decl.kind = DeclKind::Behavior;
  } else if (kindTag == "decl.goal") {
    decl.kind = DeclKind::Goal;
  } else if (kindTag == "decl.plan") {
    decl.kind = DeclKind::Plan;
  } else if (kindTag == "decl.fn") {
    decl.kind = DeclKind::Method;
  } else if (kindTag == "decl.answer") {
    decl.kind = DeclKind::Answer;
  } else if (kindTag == "decl.handler") {
    decl.kind = DeclKind::Handler;
  } else if (kindTag == "decl.field") {
    decl.kind = DeclKind::Field;
  } else if (kindTag == "decl.uses") {
    decl.kind = DeclKind::Uses;
  } else if (kindTag == "decl.install") {
    decl.kind = DeclKind::Install;
  } else if (kindTag == "decl.behavioruse") {
    decl.kind = DeclKind::BehaviorUse;
  } else if (kindTag == "decl.belief") {
    decl.kind = DeclKind::Belief;
  } else if (kindTag == "decl.lifecycle") {
    decl.kind = DeclKind::Lifecycle;
  }

  if (const auto n = arena.linked(root, core.dims().name, Posward)) {
    decl.name = arena.textOf(*n);
  }
  if (const auto v = arena.linked(root, core.dims().values, Posward)) {
    decl.result = parseTypeString(arena.textOf(*v));
  }

  // Scalar/string/ExprPtr fields ride vars records — the same slots
  // marshalDeclToR1 writes. "name.N"/"planBinding.N" restore in rank order.
  std::vector<std::string> planBindings;
  bool planBindingsSeen = false;
  // The records ride vagent's record-key rank (varsRecord), not d.vars.
  readPlace(arena, core, root, decl.loc);
  const auto recordDim = core.findDimension(kRecordKeyDimName);
  if (recordDim)
    for (const auto rec : zigzag::rankAfter(arena, root, *recordDim)) {
      const auto k = arena.textOf(rec);
      const auto v = arena.linked(rec, core.dims().values, Posward);
      if (k == "goalPattern") {
        if (v) {
          if (auto g = unmarshalR1ToAst(arena, core, *v)) {
            decl.goalPattern = std::move(*g);
          }
        }
      } else if (k.starts_with("name.")) {
        if (v) decl.names.push_back(arena.textOf(*v));
      } else if (k.starts_with("planBinding.")) {
        planBindingsSeen = true;
        if (v) planBindings.push_back(arena.textOf(*v));
      } else if (k == "planBindings") {
        planBindingsSeen = true;
      } else if (k == "target") {
        if (v) decl.target = arena.textOf(*v);
      } else if (k == "goalKind") {
        if (v) {
          const auto t  = arena.textOf(*v);
          decl.goalKind = t == "perform"    ? GoalKind::Perform
                          : t == "maintain" ? GoalKind::Maintain
                                            : GoalKind::Achieve;
        }
      } else if (k == "binding") {
        if (v) decl.binding = arena.textOf(*v);
      } else if (k == "priority") {
        if (v) {
          if (const auto p = arena.asInt64(*v)) decl.priority = *p;
        }
      } else if (k == "native") {
        decl.native = true;
      } else if (k == "effect") {
        decl.effect = true;
      } else if (k == "preempts") {
        decl.preempts = true;
      } else if (k == "guard" || k == "initializer" || k == "trigger" ||
                 k == "deadline") {
        ExprPtr *slot = k == "guard"         ? &decl.guard
                        : k == "initializer" ? &decl.initializer
                        : k == "trigger"     ? &decl.trigger
                                             : &decl.deadline;
        if (v) {
          if (auto sub = unmarshalR1ToAst(arena, core, *v)) {
            *slot = std::move(*sub);
          }
        }
      }
    }
  if (planBindingsSeen) decl.planBindings = std::move(planBindings);

  if (const auto firstChild = arena.linked(root, core.dims().grab, Posward)) {
    for (const auto childCell :
         zigzag::rank(arena, *firstChild, core.dims().step)) {
      const auto tag = arena.textOf(childCell);
      if (tag == "param") {
        Parameter param;
        readPlace(arena, core, childCell, param.loc);
        if (const auto pn =
                arena.linked(childCell, core.dims().name, Posward)) {
          param.name = arena.textOf(*pn);
        }
        if (const auto pv =
                arena.linked(childCell, core.dims().values, Posward)) {
          param.type =
              parseTypeString(arena.textOf(*pv)).value_or(Type{"()", {}});
        }
        param.key = recordDim && std::ranges::any_of(
                                     zigzag::rankAfter(arena, childCell,
                                                       *recordDim),
                                     [&](const CellRef record) {
                                       return arena.textOf(record) == "key";
                                     });
        decl.parameters.push_back(std::move(param));
      } else if (tag == "plan.arm") {
        PlanArm arm;
        readPlace(arena, core, childCell, arm.loc);
        if (recordDim)
          for (const auto record :
               zigzag::rankAfter(arena, childCell, *recordDim)) {
            const auto held = arena.linked(record, core.dims().values, Posward);
            auto tree       = held ? unmarshalR1ToAst(arena, core, *held)
                                   : std::unexpected(std::string{});
            if (!tree) continue;
            (arena.textOf(record) == "pattern" ? arm.pattern : arm.guard) =
                std::move(*tree);
          }
        if (const auto bg =
                arena.linked(childCell, core.dims().grab, Posward)) {
          if (auto b = unmarshalR1ToAst(arena, core, *bg)) {
            arm.body = std::move(*b);
          }
        }
        decl.planArms.push_back(std::move(arm));
      } else if (tag == "contract") {
        Contract contract;
        readPlace(arena, core, childCell, contract.loc);
        if (const auto gv =
                arena.linked(childCell, core.dims().values, Posward)) {
          contract.postcondition = arena.textOf(*gv) == "ensures";
        }
        if (const auto bg =
                arena.linked(childCell, core.dims().grab, Posward)) {
          if (auto c = unmarshalR1ToAst(arena, core, *bg)) {
            contract.condition = std::move(*c);
          }
        }
        decl.contracts.push_back(std::move(contract));
      } else if (tag == "goalclause") {
        GoalClause clause;
        readPlace(arena, core, childCell, clause.loc);
        if (const auto gv =
                arena.linked(childCell, core.dims().values, Posward)) {
          const auto t = arena.textOf(*gv);
          clause.kind  = t == "drop"    ? GoalClause::Kind::Drop
                         : t == "holds" ? GoalClause::Kind::Holds
                                        : GoalClause::Kind::Succeed;
        }
        if (const auto bg =
                arena.linked(childCell, core.dims().grab, Posward)) {
          if (auto c = unmarshalR1ToAst(arena, core, *bg)) {
            clause.condition = std::move(*c);
          }
        }
        decl.goalClauses.push_back(std::move(clause));
      } else if (tag.starts_with("decl.")) {
        auto mRes = unmarshalR1ToDecl(arena, core, childCell);
        if (!mRes) return mRes;
        decl.members.push_back(std::move(*mRes));
      } else {
        auto eRes = unmarshalR1ToAst(arena, core, childCell);
        if (eRes) {
          decl.body = std::move(*eRes);
        }
      }
    }
  }

  return decl;
}

std::expected<Program, std::string>
unmarshalR1ToProgram(const zigzag::ArenaManifold &arena,
                     const zigzag::vortex::VortexCore &core,
                     zigzag::CellRef root) {
  if (!arena.contains(root)) {
    return std::unexpected("unmarshalR1ToProgram: invalid cell");
  }
  Program program;
  if (const auto n = arena.linked(root, core.dims().name, Posward)) {
    program.module = arena.textOf(*n);
  }

  if (const auto firstChild = arena.linked(root, core.dims().grab, Posward)) {
    for (const auto childCell :
         zigzag::rank(arena, *firstChild, core.dims().step)) {
      const auto tag = arena.textOf(childCell);
      if (tag == "import") {
        Import imp;
        readPlace(arena, core, childCell, imp.loc);
        if (const auto in =
                arena.linked(childCell, core.dims().name, Posward)) {
          imp.path = arena.textOf(*in);
        }
        if (const auto recordDim = core.findDimension(kRecordKeyDimName))
          for (const auto rec :
               zigzag::rankAfter(arena, childCell, *recordDim)) {
            const auto key  = arena.textOf(rec);
            const auto held = arena.linked(rec, core.dims().values, Posward);
            const std::string text{held ? arena.textOf(*held)
                                        : std::string_view{}};
            // A name's own records come after it.
            if (key == "alias")
              imp.alias = text;
            else if (key.starts_with("name."))
              imp.symbols.emplace_back(text);
            else if (imp.symbols.empty())
              continue;
            else if (key.starts_with("local."))
              imp.symbols.back().local = text;
            else if (key.starts_with("signature."))
              imp.symbols.back().signature = text;
          }
        program.imports.push_back(std::move(imp));
      } else if (tag.starts_with("decl.")) {
        auto dRes = unmarshalR1ToDecl(arena, core, childCell);
        if (!dRes) return std::unexpected(dRes.error());
        program.declarations.push_back(std::move(*dRes));
      }
    }
  }

  return program;
}

} // namespace xanadu::vagent
