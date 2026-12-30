/**
 * @file interface.cpp
 * @brief The declarations a VAgent module shares, as cells and back.
 */
#include "common/xanadu/vagent/interface.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <set>
#include <utility>

#include "common/xanadu/vortex/module_descriptor.hpp"
#include "common/xanadu/vortex/module_loader.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

namespace xanadu::vagent {

namespace abi = zigzag::vortex::abi;
using zigzag::CellRef;
using zigzag::DimVector;
using zigzag::vortex::VortexCore;

namespace {

/// A declaration, or a part of one, as a text and its parts. A part that a
/// declaration leaves out has no value.
struct Node {
  std::string text;
  std::vector<std::optional<Node>> parts;
  bool operator==(const Node &) const = default;
};

// The names are what a stored module keeps, so they outlive the enumerations.
constexpr std::array kDeclNames{
    std::pair{DeclKind::Event, std::string_view{"event"}},
    std::pair{DeclKind::Record, std::string_view{"record"}},
    std::pair{DeclKind::Predicate, std::string_view{"predicate"}},
    std::pair{DeclKind::Question, std::string_view{"question"}},
    std::pair{DeclKind::Capacity, std::string_view{"capacity"}},
    std::pair{DeclKind::Method, std::string_view{"def"}},
};

// What a method's conditions and its deadline are written with.
constexpr std::array kExprNames{
    std::pair{ExprKind::Integer, std::string_view{"int"}},
    std::pair{ExprKind::Float, std::string_view{"float"}},
    std::pair{ExprKind::String, std::string_view{"str"}},
    std::pair{ExprKind::Duration, std::string_view{"duration"}},
    std::pair{ExprKind::Boolean, std::string_view{"bool"}},
    std::pair{ExprKind::None, std::string_view{"none"}},
    std::pair{ExprKind::Unit, std::string_view{"unit"}},
    std::pair{ExprKind::Identifier, std::string_view{"name"}},
    std::pair{ExprKind::LogicVariable, std::string_view{"variable"}},
    std::pair{ExprKind::Unary, std::string_view{"unary"}},
    std::pair{ExprKind::Binary, std::string_view{"binary"}},
    std::pair{ExprKind::Range, std::string_view{"range"}},
    std::pair{ExprKind::Call, std::string_view{"call"}},
    std::pair{ExprKind::Index, std::string_view{"index"}},
    std::pair{ExprKind::Field, std::string_view{"field"}},
    std::pair{ExprKind::List, std::string_view{"list"}},
    std::pair{ExprKind::Record, std::string_view{"record"}},
    std::pair{ExprKind::If, std::string_view{"if"}},
    std::pair{ExprKind::Term, std::string_view{"term"}},
    std::pair{ExprKind::Believes, std::string_view{"believes"}},
};

template <class Names, class Kind>
std::optional<std::string> nameOf(const Names &names, const Kind kind) {
  const auto found = std::ranges::find(
      names, kind, [](const auto &entry) { return entry.first; });
  if (found == names.end()) return std::nullopt;
  return std::string{found->second};
}

template <class Names>
auto kindOf(const Names &names, const std::string_view name) {
  const auto found = std::ranges::find(
      names, name, [](const auto &entry) { return entry.second; });
  return found == names.end() ? std::nullopt : std::optional{found->first};
}

// -- To nodes

Node typeNode(const Type &type) {
  Node out{.text = type.name, .parts = {}};
  for (const auto &argument : type.arguments)
    out.parts.emplace_back(typeNode(argument));
  return out;
}

Node textsNode(const std::vector<std::string> &texts) {
  Node out;
  for (const auto &text : texts)
    out.parts.emplace_back(Node{.text = text, .parts = {}});
  return out;
}

Node flag(const std::string_view name) {
  return {.text = std::string{name}, .parts = {}};
}

/// @p expr as a node; none if it is written with anything else.
std::optional<Node> exprNode(const Expr &expr) {
  const auto kind = nameOf(kExprNames, expr.kind);
  if (!kind || expr.annotation || expr.recipients || expr.deadline ||
      expr.guard || expr.recovery || expr.binding)
    return std::nullopt;
  Node children;
  for (const auto &child : expr.children) {
    auto made = child ? exprNode(*child) : std::nullopt;
    if (child && !made) return std::nullopt;
    children.parts.push_back(std::move(made));
  }
  auto scope = expr.scope ? exprNode(*expr.scope) : std::nullopt;
  if (expr.scope && !scope) return std::nullopt;
  Node out{.text = expr.text, .parts = {}};
  out.parts.emplace_back(flag(*kind));
  out.parts.emplace_back(std::move(children));
  out.parts.emplace_back(textsNode(expr.names));
  out.parts.push_back(std::move(scope));
  return out;
}

std::optional<Node> declNode(const Decl &decl) {
  const auto kind = nameOf(kDeclNames, decl.kind);
  if (!kind || decl.body) return std::nullopt;
  Node parameters;
  for (const auto &parameter : decl.parameters) {
    Node made{.text = parameter.name, .parts = {}};
    made.parts.emplace_back(typeNode(parameter.type));
    if (parameter.key) made.parts.emplace_back(flag("key"));
    parameters.parts.emplace_back(std::move(made));
  }
  Node members;
  for (const auto &member : decl.members) {
    auto made = declNode(member);
    if (!made) return std::nullopt;
    members.parts.push_back(std::move(made));
  }
  Node contracts;
  for (const auto &contract : decl.contracts) {
    if (!contract.condition) continue;
    auto condition = exprNode(*contract.condition);
    if (!condition) return std::nullopt;
    Node made{.text  = contract.postcondition ? "ensures" : "requires",
              .parts = {}};
    made.parts.push_back(std::move(condition));
    contracts.parts.emplace_back(std::move(made));
  }
  auto deadline = decl.deadline ? exprNode(*decl.deadline) : std::nullopt;
  if (decl.deadline && !deadline) return std::nullopt;
  std::vector<std::string> flags;
  if (decl.effect) flags.emplace_back("effect");
  if (decl.preempts) flags.emplace_back("preempts");
  Node out{.text = decl.name, .parts = {}};
  out.parts.emplace_back(flag(*kind));
  out.parts.emplace_back(std::move(parameters));
  out.parts.push_back(decl.result ? std::optional{typeNode(*decl.result)}
                                  : std::nullopt);
  out.parts.emplace_back(textsNode(decl.names));
  out.parts.emplace_back(std::move(members));
  out.parts.emplace_back(std::move(contracts));
  out.parts.push_back(std::move(deadline));
  out.parts.emplace_back(textsNode(flags));
  return out;
}

// -- From nodes. A malformed one gives none.

const Node *part(const Node &node, const std::size_t index) {
  return index < node.parts.size() && node.parts[index] ? &*node.parts[index]
                                                        : nullptr;
}

std::optional<Type> typeFrom(const Node *node) {
  if (node == nullptr) return std::nullopt;
  Type out{node->text, {}};
  for (const auto &argument : node->parts) {
    auto made = argument ? typeFrom(&*argument) : std::nullopt;
    if (!made) return std::nullopt;
    out.arguments.push_back(std::move(*made));
  }
  return out;
}

std::vector<std::string> textsFrom(const Node *node) {
  std::vector<std::string> out;
  if (node != nullptr)
    for (const auto &text : node->parts)
      if (text) out.push_back(text->text);
  return out;
}

ExprPtr exprFrom(const Node *node) {
  if (node == nullptr) return nullptr;
  const auto *kindText = part(*node, 0);
  const auto kind =
      kindText != nullptr ? kindOf(kExprNames, kindText->text) : std::nullopt;
  if (!kind) return nullptr;
  auto out  = std::make_unique<Expr>();
  out->kind = *kind;
  out->text = node->text;
  if (const auto *children = part(*node, 1))
    for (const auto &child : children->parts)
      out->children.push_back(child ? exprFrom(&*child) : nullptr);
  out->names = textsFrom(part(*node, 2));
  out->scope = exprFrom(part(*node, 3));
  return out;
}

std::optional<Decl> declFrom(const Node &node) {
  const auto *kindText = part(node, 0);
  const auto kind =
      kindText != nullptr ? kindOf(kDeclNames, kindText->text) : std::nullopt;
  if (!kind) return std::nullopt;
  Decl out;
  out.kind = *kind;
  out.name = node.text;
  if (const auto *parameters = part(node, 1))
    for (const auto &parameter : parameters->parts) {
      auto type = parameter ? typeFrom(part(*parameter, 0)) : std::nullopt;
      if (!type) return std::nullopt;
      out.parameters.push_back({.name = parameter->text,
                                .type = std::move(*type),
                                .key  = part(*parameter, 1) != nullptr,
                                .loc  = {}});
    }
  out.result = typeFrom(part(node, 2));
  out.names  = textsFrom(part(node, 3));
  if (const auto *members = part(node, 4))
    for (const auto &member : members->parts) {
      auto made = member ? declFrom(*member) : std::nullopt;
      if (!made) return std::nullopt;
      out.members.push_back(std::move(*made));
    }
  if (const auto *contracts = part(node, 5))
    for (const auto &contract : contracts->parts) {
      auto condition = contract ? exprFrom(part(*contract, 0)) : nullptr;
      if (!condition) return std::nullopt;
      out.contracts.push_back({.postcondition = contract->text == "ensures",
                               .condition     = std::move(condition),
                               .loc           = {}});
    }
  out.deadline     = exprFrom(part(node, 6));
  const auto flags = textsFrom(part(node, 7));
  out.effect       = std::ranges::contains(flags, "effect");
  out.preempts     = std::ranges::contains(flags, "preempts");
  return out;
}

// -- Cells: a node is a cell of its text, and its parts are a +d.step rank of
// entries, each with the part's cell on +d.values, or nothing there.

CellRef cellOf(VortexCore &core, const Node &node) {
  auto &arena      = core.arena();
  const auto &dims = core.dims();
  const auto out   = arena.makeCell(node.text);
  CellRef tail     = out;
  for (const auto &each : node.parts) {
    const auto entry = arena.makeCell();
    zigzag::expectWritten(arena.link(tail, dims.step, DimVector::POS, entry));
    if (each)
      zigzag::expectWritten(
          arena.link(entry, dims.values, DimVector::POS, cellOf(core, *each)));
    tail = entry;
  }
  return out;
}

/// A declaration nests no deeper than its source may.
constexpr std::size_t kMaxDepth = 256;

std::optional<Node> nodeOf(const VortexCore &core, const CellRef cell,
                           const std::size_t depth = 0) {
  if (depth > kMaxDepth) return std::nullopt;
  const auto &arena = core.arena();
  const auto &dims  = core.dims();
  Node out{.text = std::string{arena.textOf(cell)}, .parts = {}};
  for (const CellRef entry : zigzag::rankAfter(arena, cell, dims.step)) {
    const auto value = arena.linked(entry, dims.values, DimVector::POS);
    auto made        = value ? nodeOf(core, *value, depth + 1) : std::nullopt;
    if (value && !made) return std::nullopt;
    out.parts.push_back(std::move(made));
  }
  return out;
}

// -- What a declaration names

void namesIn(const Type &type, std::vector<std::string> &out) {
  out.push_back(type.name);
  for (const auto &argument : type.arguments) namesIn(argument, out);
}

void namesIn(const Expr &expr, std::vector<std::string> &out) {
  out.push_back(expr.text);
  for (const auto &child : expr.children)
    if (child) namesIn(*child, out);
  if (expr.scope) namesIn(*expr.scope, out);
}

void namesIn(const Decl &decl, std::vector<std::string> &out) {
  for (const auto &parameter : decl.parameters) namesIn(parameter.type, out);
  if (decl.result) namesIn(*decl.result, out);
  out.insert(out.end(), decl.names.begin(), decl.names.end());
  for (const auto &contract : decl.contracts)
    if (contract.condition) namesIn(*contract.condition, out);
  for (const auto &member : decl.members) namesIn(member, out);
}

} // namespace

bool isShared(const DeclKind kind) noexcept {
  return kind != DeclKind::Method && nameOf(kDeclNames, kind).has_value();
}

std::optional<CellRef> declarationCells(VortexCore &core, const Decl &decl) {
  const auto node = declNode(decl);
  if (!node) return std::nullopt;
  return cellOf(core, *node);
}

std::expected<std::vector<Decl>, std::string>
sharedDeclarations(const VortexCore &core, const std::string &path,
                   const std::string &name) {
  std::vector<Decl> out;
  const auto dims = abi::findModuleDimensions(core);
  const auto module =
      dims ? abi::findModuleByPath(core, path) : std::optional<CellRef>{};
  if (!module) return out;
  const auto &arena = core.arena();
  const auto found  = [&](const std::string &wanted)
      -> std::expected<std::optional<Decl>, std::string> {
    for (const CellRef symbol :
         zigzag::rankAfter(arena, *module, core.dims().symbols)) {
      if (arena.textOf(symbol) != wanted) continue;
      const auto root =
          abi::payloadRoot(core, *dims, symbol, kDeclarationPayload);
      if (!root) return std::nullopt;
      const auto node = nodeOf(core, *root);
      auto decl       = node ? declFrom(*node) : std::nullopt;
      if (!decl)
        return std::unexpected(std::format(
            "{} holds a declaration of {} that cannot be read", path, wanted));
      return decl;
    }
    return std::nullopt;
  };
  std::vector<std::string> open{name};
  std::set<std::string> done;
  for (std::size_t i = 0; i < open.size(); ++i) {
    if (!done.insert(open[i]).second) continue;
    auto decl = found(open[i]);
    if (!decl) return std::unexpected(decl.error());
    if (!*decl) {
      if (i == 0) return out;
      continue;
    }
    namesIn(**decl, open);
    out.push_back(std::move(**decl));
  }
  return out;
}

void placeAt(Decl &decl, const SourceLocation loc) {
  const auto place = [&](this auto &&place, Expr &expr) -> void {
    expr.loc = loc;
    for (auto &child : expr.children)
      if (child) place(*child);
    if (expr.scope) place(*expr.scope);
  };
  decl.loc = loc;
  for (auto &parameter : decl.parameters) parameter.loc = loc;
  for (auto &contract : decl.contracts) {
    contract.loc = loc;
    if (contract.condition) place(*contract.condition);
  }
  if (decl.deadline) place(*decl.deadline);
  for (auto &member : decl.members) placeAt(member, loc);
}

bool sameDeclaration(const Decl &left, const Decl &right) {
  const auto node = declNode(left);
  return node && node == declNode(right);
}

} // namespace xanadu::vagent
