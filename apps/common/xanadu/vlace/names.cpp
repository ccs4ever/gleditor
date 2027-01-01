/**
 * @file names.cpp
 * @brief Free names and dependency order. Every walk here keeps its own stack:
 *        a list literal or a chain of operators nests as deep as it is long.
 */
#include "common/xanadu/vlace/names.hpp"

#include <algorithm>
#include <deque>
#include <optional>
#include <type_traits>
#include <unordered_map>
#include <variant>

namespace xanadu::vlace {

std::vector<std::string_view> boundNames(const PatternNode &pattern) {
  std::vector<std::string_view> out;
  std::vector<const PatternNode *> pending{&pattern};
  while (!pending.empty()) {
    const auto &node = pending.back()->node;
    pending.pop_back();
    if (const auto *name = std::get_if<PVar>(&node)) {
      out.emplace_back(name->name);
    } else if (const auto *term = std::get_if<PConstructor>(&node)) {
      for (const auto &part : term->args) pending.push_back(part.get());
    } else if (const auto *tuple = std::get_if<PTuple>(&node)) {
      for (const auto &part : tuple->elems) pending.push_back(part.get());
    } else if (const auto *record = std::get_if<PRecord>(&node)) {
      for (const auto &field : record->fields)
        pending.push_back(field.second.get());
    }
  }
  return out;
}

namespace {

using Indexes = std::unordered_map<std::string_view, std::size_t>;

/// Finds which of a set of definitions an expression uses.
class Uses {
public:
  explicit Uses(const Indexes &wanted) : wanted_(wanted) {}

  /// In ascending order.
  std::vector<std::size_t> of(const Definition &definition) {
    const Scope *scope = nullptr;
    for (const auto &param : definition.params) scope = with(scope, *param);
    pending_.push_back({definition.body, scope});
    while (!pending_.empty()) {
      const auto [node, within] = pending_.back();
      pending_.pop_back();
      std::visit([&](const auto &e) { visit(e, within); }, node->node);
    }
    std::vector<std::size_t> out(used_.begin(), used_.end());
    std::ranges::sort(out);
    used_.clear();
    scopes_.clear();
    return out;
  }

private:
  struct Scope {
    std::vector<std::string_view> names;
    const Scope *outer{nullptr};
  };
  struct Pending {
    const ExprNode *node;
    const Scope *scope;
  };

  const Scope *with(const Scope *outer, const PatternNode &pattern) {
    return &scopes_.emplace_back(boundNames(pattern), outer);
  }
  void later(const Expr &e, const Scope *scope) {
    pending_.push_back({e.get(), scope});
  }

  void visit(const EVar &e, const Scope *scope) {
    const auto found = wanted_.find(e.name);
    if (found == wanted_.end()) return;
    for (const auto *at = scope; at != nullptr; at = at->outer)
      if (std::ranges::contains(at->names, e.name)) return;
    used_.insert(found->second);
  }
  void visit(const ECtor & /*e*/, const Scope * /*scope*/) {}
  void visit(const ELiteral & /*e*/, const Scope * /*scope*/) {}
  void visit(const ELet &e, const Scope *scope) {
    // A `letrec` sees all its names everywhere, a `let` each one after it.
    if (e.recursive)
      for (const auto &binding : e.bindings)
        scope = with(scope, *binding.pattern);
    for (const auto &binding : e.bindings) {
      later(binding.value, scope);
      if (!e.recursive) scope = with(scope, *binding.pattern);
    }
    later(e.body, scope);
  }
  void visit(const EIf &e, const Scope *scope) {
    later(e.cond, scope);
    later(e.then, scope);
    later(e.elze, scope);
  }
  void visit(const ECase &e, const Scope *scope) {
    later(e.scrutinee, scope);
    for (const auto &alt : e.alts) {
      const auto *inner = with(scope, *alt.pattern);
      if (alt.guard) later(*alt.guard, inner);
      later(alt.body, inner);
    }
  }
  void visit(const ELambda &e, const Scope *scope) {
    for (const auto &param : e.params) scope = with(scope, *param);
    later(e.body, scope);
  }
  void visit(const EApp &e, const Scope *scope) {
    later(e.fn, scope);
    later(e.arg, scope);
  }
  void visit(const EBinOp &e, const Scope *scope) {
    later(e.lhs, scope);
    later(e.rhs, scope);
  }
  void visit(const EList &e, const Scope *scope) {
    for (const auto &element : e.elems) later(element, scope);
  }
  void visit(const ETuple &e, const Scope *scope) {
    for (const auto &element : e.elems) later(element, scope);
  }
  void visit(const ERecordUpdate &e, const Scope *scope) {
    later(e.record, scope);
    for (const auto &field : e.fields) later(field.second, scope);
  }

  const Indexes &wanted_;
  std::vector<Pending> pending_;
  std::deque<Scope> scopes_; ///< a deque, so that a Scope stays where it is
  std::unordered_set<std::size_t> used_;
};

} // namespace

std::vector<std::vector<std::size_t>>
definitionGroups(const std::span<const Definition> definitions) {
  Indexes indexes;
  for (std::size_t i = 0; i < definitions.size(); ++i)
    indexes.insert_or_assign(definitions[i].name, i);
  std::vector<std::vector<std::size_t>> uses;
  uses.reserve(definitions.size());
  Uses finder{indexes};
  for (const auto &definition : definitions)
    uses.push_back(finder.of(definition));

  // Tarjan's strongly connected components, which come out users last.
  struct Visit {
    std::size_t order;
    std::size_t lowest;
    bool open{true};
  };
  struct Step {
    std::size_t at;
    std::size_t next{0};
  };
  std::vector<std::vector<std::size_t>> groups;
  std::vector<std::optional<Visit>> visits(definitions.size());
  std::vector<std::size_t> open;
  std::size_t count = 0;
  for (std::size_t root = 0; root < definitions.size(); ++root) {
    if (visits[root]) continue;
    std::vector<Step> path;
    const auto enter = [&](const std::size_t at) {
      visits[at] = Visit{.order = count, .lowest = count};
      ++count;
      open.push_back(at);
      path.push_back({.at = at});
    };
    enter(root);
    while (!path.empty()) {
      const auto at = path.back().at;
      if (path.back().next < uses[at].size()) {
        const auto used = uses[at][path.back().next++];
        if (!visits[used])
          enter(used);
        else if (visits[used]->open)
          visits[at]->lowest =
              std::min(visits[at]->lowest, visits[used]->order);
        continue;
      }
      path.pop_back();
      if (!path.empty()) {
        auto &user  = *visits[path.back().at];
        user.lowest = std::min(user.lowest, visits[at]->lowest);
      }
      if (visits[at]->lowest != visits[at]->order) continue;
      const auto first = std::ranges::find(open, at);
      auto &group      = groups.emplace_back(first, open.end());
      open.erase(first, open.end());
      for (const auto member : group) visits[member]->open = false;
      std::ranges::sort(group);
    }
  }
  return groups;
}

} // namespace xanadu::vlace
