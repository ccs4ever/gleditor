/**
 * @file module_parts.cpp
 * @brief Splitting a VPL file into its exports (module_parts.hpp).
 */
#include "common/xanadu/vpl/module_parts.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <utility>

#include "common/xanadu/vpl/token.hpp"

namespace xanadu::vpl {
namespace {

using Node = std::shared_ptr<AstNode>;

/// The names an expression sets and those it reads before it sets them, left
/// to right as it runs.
class Names final : public AstVisitor {
public:
  Names(const WrittenFunctions &functions, const AstNode &node)
      : functions_(functions) {
    node.accept(*this);
  }

  std::set<std::string> sets;
  std::set<std::string> reads;
  /// What it sets each name to, the last where it sets one twice.
  std::map<std::string, Node> values;

  void visit(const ScalarExpr &) override {}
  void visit(const VectorExpr &node) override {
    for (const auto &element : node.elements()) walk(element);
  }
  void visit(const DimensionExpr &) override {}
  void visit(const IdentifierExpr &node) override {
    if (const auto function = functions_.find(node.name());
        function != functions_.end())
      for (const auto &name : function->second.names) read(name);
    else
      read(node.name());
  }
  void visit(const VerbExpr &) override {}
  void visit(const MonadicExpr &node) override {
    walk(node.customVerb());
    walk(node.right());
  }
  void visit(const DyadicExpr &node) override {
    walk(node.left());
    walk(node.customVerb());
    walk(node.right());
  }
  void visit(const AdverbExpr &node) override { walk(node.operand()); }
  void visit(const ConjunctionExpr &node) override {
    walk(node.left());
    walk(node.right());
  }
  void visit(const AssignExpr &node) override {
    walk(node.value());
    sets.insert(node.target());
    values.insert_or_assign(node.target(), node.value());
  }
  void visit(const IndexingExpr &node) override {
    walk(node.target());
    for (const auto &index : node.indices()) walk(index);
  }
  void visit(const QuadExpr &node) override { walk(node.arg()); }
  void visit(const Program &node) override {
    for (const auto &expression : node.expressions()) walk(expression);
  }

private:
  void read(const std::string &name) {
    if (!sets.contains(name)) reads.insert(name);
  }
  void walk(const Node &node) {
    if (node) node->accept(*this);
  }

  const WrittenFunctions &functions_;
};

bool isArgumentName(const std::string &name) {
  return name == kLeftArgument || name == kRightArgument;
}

class Splitter {
public:
  explicit Splitter(const Program &file) : file_(file) {
    for (const auto &expression : file.expressions())
      statements_.emplace_back(file.functions(), *expression);
  }

  std::vector<ModulePart> split(const std::string &result) const {
    std::vector<ModulePart> out;
    std::set<std::string> known;
    // In the order the file first sets them.
    for (const auto &statement : statements_)
      for (const auto &name : statement.sets) {
        if (isArgumentName(name) || !known.insert(name).second) continue;
        out.push_back({.name = name, .program = valueOf(name)});
      }
    if (!statements_.empty() &&
        !dynamic_cast<const AssignExpr *>(file_.expressions().back().get())) {
      if (known.contains(result))
        throw std::invalid_argument(
            "it sets " + result +
            ", and the value it ends with is exported as " + result +
            " too: give the name another one");
      const auto last   = statements_.size() - 1;
      const auto before = need(statements_[last].reads, last);
      out.push_back({.name    = result,
                     .program = program(before, file_.expressions()[last],
                                        argumentsOf(before.unset))});
    }
    if (out.empty())
      throw std::invalid_argument("it defines nothing to import");
    return out;
  }

private:
  /// The statements something reads, and the names none of them sets first.
  struct Needed {
    std::vector<Node> statements;
    std::set<std::string> sets;
    std::set<std::string> unset;
  };

  /// What gives @p names their values at statement @p end.
  Needed need(std::set<std::string> names, const std::size_t end) const {
    Needed out;
    for (auto at = end; at-- > 0;) {
      const auto &statement = statements_[at];
      if (std::ranges::none_of(statement.sets, [&](const auto &name) {
            return names.contains(name);
          }))
        continue;
      for (const auto &name : statement.sets) names.erase(name);
      names.insert(statement.reads.begin(), statement.reads.end());
      out.sets.insert(statement.sets.begin(), statement.sets.end());
      out.statements.push_back(file_.expressions()[at]);
    }
    std::ranges::reverse(out.statements);
    out.unset = std::move(names);
    return out;
  }

  /// The arguments of the file that are among @p unset.
  std::vector<ProgramArgument>
  argumentsOf(const std::set<std::string> &unset) const {
    std::vector<ProgramArgument> out;
    std::ranges::copy_if(
        file_.arguments(), std::back_inserter(out),
        [&](const auto &argument) { return unset.contains(argument.name); });
    return out;
  }

  Program program(const Needed &before, Node value,
                  std::vector<ProgramArgument> arguments) const {
    auto statements = before.statements;
    statements.push_back(std::move(value));
    return Program(file_.location(), std::move(statements), {},
                   std::move(arguments));
  }

  /// The function in braces @p name holds before statement @p end, and the
  /// statement that wrote it.
  std::optional<std::pair<std::string, std::size_t>>
  functionIn(const std::string &name, const std::size_t end) const {
    for (auto at = end; at-- > 0;) {
      const auto found = statements_[at].values.find(name);
      if (found == statements_[at].values.end()) continue;
      const auto *value = found->second.get();
      while (const auto *assigned = dynamic_cast<const AssignExpr *>(value))
        value = assigned->value().get();
      // Braces that nothing stands beside are written as a call of nothing.
      if (const auto *alone = dynamic_cast<const MonadicExpr *>(value);
          alone != nullptr && !alone->right())
        value = alone->customVerb().get();
      const auto *named = dynamic_cast<const IdentifierExpr *>(value);
      if (named == nullptr) return std::nullopt;
      if (isWrittenFunction(named->name())) return std::pair{named->name(), at};
      return functionIn(named->name(), at);
    }
    return std::nullopt;
  }

  /// @p name as an export.
  Program valueOf(const std::string &name) const {
    if (const auto held = functionIn(name, statements_.size())) {
      const auto &function = file_.functions().find(held->first)->second;
      const auto before    = need(function.names, held->second);
      const bool reads = std::ranges::any_of(before.unset, isArgumentName) ||
                         std::ranges::any_of(before.sets, isArgumentName);
      // One whose names were computed from the arguments of the file stays a
      // value those arguments give: `⍵` is one thing there and another in the
      // braces.
      if (!reads) {
        auto arguments = argumentsOf(before.unset);
        if (function.dyadic)
          arguments.emplace_back(std::string{kLeftArgument}, false,
                                 std::nullopt);
        arguments.emplace_back(std::string{kRightArgument}, false,
                               std::nullopt);
        return program(before, function.body, std::move(arguments));
      }
    }
    const auto before = need({name}, statements_.size());
    return program(before,
                   std::make_shared<IdentifierExpr>(file_.location(), name),
                   argumentsOf(before.unset));
  }

  const Program &file_;
  std::vector<Names> statements_;
};

} // namespace

std::vector<ModulePart> modulePartsOf(const Program &file,
                                      const std::string &result) {
  return Splitter(file).split(result);
}

} // namespace xanadu::vpl
