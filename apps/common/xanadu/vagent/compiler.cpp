#include "common/xanadu/vagent/compiler.hpp"

#include "common/xanadu/vagent/cell_path.hpp"
#include "common/xanadu/vagent/desugar.hpp"
#include "common/xanadu/vagent/foreign_types.hpp"
#include "common/xanadu/vagent/fragment.hpp"
#include "common/xanadu/vagent/kept_values.hpp"
#include "common/xanadu/vagent/marshal.hpp"
#include "common/xanadu/vortex/function_value.hpp"
#include "common/xanadu/vortex/view_cells.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <format>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace xanadu::vagent {
namespace {

using zigzag::CellRef;
using zigzag::vortex::CellValue;
using zigzag::vortex::OpcodeKind;
using zigzag::vortex::VortexCore;
using zigzag::vortex::VortexVM;

enum class Scalar : std::uint8_t {
  Int,
  Float,
  Str,
  Bool,
  Unit,
  Cell,
  CellList,
  /// A list of scalars, written here or given by another module: a reference to
  /// its term, whose parts are evaluated as they are read (ext.lazy). Locals,
  /// parameters and results hold one; nothing stored does.
  List,
  Bottom
};

bool isLazy(const Type &type) {
  return type.name == "Lazy" && type.arguments.size() == 1;
}

/// How a cell holds a value that may be lazy: as its content.
constexpr std::int64_t kHeld =
    zigzag::vortex::lazyHeldOperand | zigzag::vortex::lazyHeldResult;

std::optional<Scalar> scalarType(const Type &type) {
  if (type.name == "List" && type.arguments.size() == 1 &&
      type.arguments.front() == Type{"Cell", {}})
    return Scalar::CellList;
  if (type.name == "List" && type.arguments.size() == 1) {
    if (type.arguments.front() == Type{"<any>", {}}) return Scalar::List;
    const auto element = scalarType(type.arguments.front());
    if (element == Scalar::Int || element == Scalar::Float ||
        element == Scalar::Str || element == Scalar::Bool ||
        element == Scalar::List)
      return Scalar::List;
  }
  // A lazy value is a value of its type to whatever looks at it.
  if (isLazy(type)) return scalarType(type.arguments.front());
  // A function is held as a Cell holds any other language's value.
  if (isFunctionType(type)) return Scalar::Cell;
  if (!type.arguments.empty()) return std::nullopt;
  if (type.name == "Int") return Scalar::Int;
  if (type.name == "Float") return Scalar::Float;
  if (type.name == "Str") return Scalar::Str;
  if (type.name == "Bool") return Scalar::Bool;
  if (type.name == "()") return Scalar::Unit;
  if (type.name == "Cell") return Scalar::Cell;
  return std::nullopt;
}

/// Whether a value of @p type is held as a reference to its cell.
bool heldByReference(const Type &type) {
  const auto scalar = scalarType(type);
  return scalar == Scalar::Cell || scalar == Scalar::List;
}

/// The type of an element nothing says, that of an empty list.
const Type kAnyElement{"<any>", {}};

/// The one type of two lists' elements, or of two lists; none if they differ.
std::optional<Type> commonType(const Type &left, const Type &right) {
  if (left == right || right == kAnyElement) return left;
  if (left == kAnyElement) return right;
  if (left.name != "List" || right.name != "List" ||
      left.arguments.size() != 1 || right.arguments.size() != 1)
    return std::nullopt;
  const auto element =
      commonType(left.arguments.front(), right.arguments.front());
  if (!element) return std::nullopt;
  return Type{"List", {*element}};
}

/// The scalar type of a list's element. A list that is always empty has none,
/// which any use of an element agrees with.
Scalar elementType(const Type &element) {
  return element == kAnyElement ? Scalar::Bottom : scalarType(element).value();
}

/// The scalar type of a place that outlives the call: a field or a binding.
std::optional<Scalar> storedType(const Type &type) {
  const auto scalar = scalarType(type);
  return scalar == Scalar::List || isFunctionType(type) ? std::nullopt : scalar;
}

std::optional<Type> resultType(Scalar type) {
  switch (type) {
  case Scalar::Int:
    return Type{"Int", {}};
  case Scalar::Float:
    return Type{"Float", {}};
  case Scalar::Str:
    return Type{"Str", {}};
  case Scalar::Bool:
    return Type{"Bool", {}};
  case Scalar::Unit:
    return Type{"()", {}};
  case Scalar::Cell:
    return Type{"Cell", {}};
  case Scalar::CellList:
    return Type{"List", {Type{"Cell", {}}}};
  case Scalar::List:
  case Scalar::Bottom:
    return std::nullopt;
  }
  return std::nullopt;
}

bool comparison(std::string_view op) {
  return op == "==" || op == "!=" || op == "<" || op == "<=" || op == ">" ||
         op == ">=";
}

// §5.3's capture-alias namespaces: `cap$N` marks an expand-minted
// identifier rename ('$' never lexes), `cap_N` the cells"…" $-anchor
// spelling (vql's `$var` charset is [alnum_]) — either prefix marks a
// binding-table entry standing for a captured binding's own cell.
bool capName(std::string_view name) {
  return name.size() > 4 &&
         (name.starts_with("cap$") || name.starts_with("cap_"));
}

OpcodeKind operation(std::string_view op) {
  if (op == "+" || op == "++") return OpcodeKind::Add;
  if (op == "-") return OpcodeKind::Sub;
  if (op == "*") return OpcodeKind::Mul;
  if (op == "/") return OpcodeKind::Div;
  if (op == "%") return OpcodeKind::Mod;
  if (op == "==") return OpcodeKind::Eq;
  if (op == "!=") return OpcodeKind::Neq;
  if (op == "<") return OpcodeKind::Lt;
  if (op == "<=") return OpcodeKind::Lte;
  if (op == ">") return OpcodeKind::Gt;
  return OpcodeKind::Gte;
}

class Emitter {
public:
  Emitter(VortexCore &core, VortexVM &vm, const CompilerBindings &bindings,
          ScalarCompilerLimits limits, const FragmentContext *fragments,
          Compiler *compiler, bool recordOps)
      : core_(core), vm_(vm), bindings_(bindings), limits_(limits),
        fragments_(fragments), compiler_(compiler), recordOps_(recordOps) {}

  std::expected<CompiledStatement, Diagnostic> compile(const Expr &expression,
                                                       ResultUse use) {
    try {
      if (&vm_.core() != &core_)
        refuse(expression, DiagnosticCode::InvalidDeclaration,
               "compiler core and VM do not share an arena");
      if (vm_.choiceDepth() != 0 || core_.arena().outstandingMarks() != 0)
        refuse(expression, DiagnosticCode::InvalidPosition,
               "assemble a statement before opening turn marks or choices");
      const auto type = preflight(expression, true, 0, false, false, use);
      auto statement  = emitStatement(expression, type);
      finishOwnDelays();
      return statement;
    } catch (const Diagnostic &diagnostic) {
      return std::unexpected(diagnostic);
    }
  }

  // §6.1's fragment emission seam: the body is preflighted with its
  // declared parameters seeded as frame-bound locals (indices 0..n-1 —
  // the prologue's per-name #RESOLVE ops fill them off the call frame's
  // d.vars/d.values channel), then emitted under the statement wrapper
  // with a #Return tail and the spill/publish records run relies on.
  std::expected<FragmentBody, Diagnostic> compileFragment(
      const Expr &body, const std::vector<Parameter> &parameters, ResultUse use,
      const OwnerFields *ownerFields = nullptr,
      const std::map<std::string, std::string, std::less<>> *capFieldNames =
          nullptr,
      const bool stepwise = false) {
    try {
      if (&vm_.core() != &core_)
        refuse(body, DiagnosticCode::InvalidDeclaration,
               "compiler core and VM do not share an arena");
      if (vm_.choiceDepth() != 0 || core_.arena().outstandingMarks() != 0)
        refuse(body, DiagnosticCode::InvalidPosition,
               "assemble a fragment before opening turn marks or choices");
      scopes_.emplace_back();
      paramNames_.reserve(parameters.size());
      for (const auto &parameter : parameters) {
        const auto scalar = scalarType(parameter.type);
        if (!scalar)
          refuse(body, DiagnosticCode::InvalidDeclaration,
                 "fragment parameter type is outside the scalar lowering "
                 "subset: " +
                     typeName(parameter.type));
        Local local{localCount_, *scalar};
        local.lazy = isLazy(parameter.type);
        const auto &held =
            local.lazy ? parameter.type.arguments.front() : parameter.type;
        if (*scalar == Scalar::List || isFunctionType(held)) local.rich = held;
        scopes_.back().emplace(parameter.name, std::move(local));
        paramNames_.push_back(parameter.name);
        ++localCount_;
      }
      paramCount_    = parameters.size();
      capFieldNames_ = capFieldNames;
      if (ownerFields && !ownerFields->empty()) {
        ownerFields_ = ownerFields;
        // The dispatcher binds the runtime owner ref on the head's
        // trailing `$owner` parameter — the one name callers may not
        // declare themselves (snake_case admits no '$').
        for (std::size_t i = parameters.size(); i-- > 0;)
          if (parameters[i].name == "$owner") {
            ownerIndex_ = i;
            break;
          }
        if (ownerIndex_ == npos)
          refuse(body, DiagnosticCode::InvalidDeclaration,
                 "owner-relative fields require a trailing $owner "
                 "parameter");
      }
      const auto type = preflight(body, true, 0, false, false, use);
      auto fragment   = emitFragmentBody(body, type, stepwise);
      finishOwnDelays();
      return fragment;
    } catch (const Diagnostic &diagnostic) {
      return std::unexpected(diagnostic);
    }
  }

  // §5.5 staged evaluation: lower the operand into its own graph, run
  // it in the compile arena under staticFuel with no mark outstanding,
  // and answer the type-matched result. `bindings` is the caller's
  // table plus the closed-`let` overlay; `methods` the callsite table
  // whose heads the eval's RunCalls bind. The eval residue — dead
  // graph, cursor cell, temporaries — stays in the compile arena,
  // which is discarded; recordOps=false keeps it out of the program
  // image's op sequence. Public for Compiler::drainStatics, which hosts
  // it over records the deferred sink collected.
  // `expected` is the checked scalar — absent, any literal-expressible
  // result is accepted (an unannotated `var`'s seed has no declared
  // type to match).
  std::expected<CellValue, Diagnostic>
  evalStatic(const Expr &expression, std::optional<Scalar> expected,
             const CompilerBindings &bindings,
             const std::map<std::string, MethodTarget, std::less<>> *methods) {
    auto fail = [&](DiagnosticCode code, std::string detail) {
      return std::unexpected(
          Diagnostic{code, std::move(detail), expression.loc});
    };
    FragmentContext evalContext;
    if (fragments_) evalContext = *fragments_;
    evalContext.methods = methods;
    // A `static` inside the operand evaluates eagerly at its own emit —
    // the enclosing run needs the folded cell before it starts.
    evalContext.pendingStatics   = nullptr;
    evalContext.pendingDelays    = nullptr;
    evalContext.pendingFunctions = nullptr;
    evalContext.bindings         = &bindings;
    Emitter eval(core_, vm_, bindings, limits_, &evalContext, compiler_, false);
    auto lowered = eval.compile(*expression.children.front(), ResultUse::Value);
    if (!lowered)
      return fail(lowered.error().code,
                  "'static' operand does not lower: " + lowered.error().detail);
    const auto cursor = vm_.spawnCursor(lowered->entry, "vagent.static");
    vm_.setCursorOpcode(cursor, lowered->entry);
    const auto outcome = vm_.run(cursor, limits_.staticFuel);
    // spawnCursor registered the eval cursor on home's +d.cursors rank;
    // unlink it there so the eval leaves only dead graph behind.
    zigzag::expectWritten(core_.arena().unlink(cursor, core_.dims().cursors,
                                               zigzag::DimVector::NEG));
    zigzag::expectWritten(core_.arena().unlink(cursor, core_.dims().cursors,
                                               zigzag::DimVector::POS));
    if (!outcome.success)
      return fail(DiagnosticCode::InvalidDeclaration,
                  "'static' operand did not evaluate: " + outcome.errorMessage);
    // The compiler.cpp:108-110 invariant holds across eval: a `static`
    // that leaves the VM off its no-choice, no-mark baseline would
    // refuse the next compileStatement anyway — refuse it here.
    if (vm_.choiceDepth() != 0 || core_.arena().outstandingMarks() != 0)
      return fail(DiagnosticCode::InvalidDeclaration,
                  "'static' evaluation left the VM off its no-choice, "
                  "no-mark baseline");
    const auto flag = core_.render(lowered->produced);
    if (!flag || !std::holds_alternative<bool>(*flag) || !std::get<bool>(*flag))
      return fail(DiagnosticCode::InvalidDeclaration,
                  "'static' operand produced no value");
    const auto value = core_.render(lowered->result);
    const bool matches =
        value &&
        (!expected ? (std::holds_alternative<std::int64_t>(*value) ||
                      std::holds_alternative<double>(*value) ||
                      std::holds_alternative<std::string>(*value) ||
                      std::holds_alternative<bool>(*value))
                   : (*expected == Scalar::Int &&
                      std::holds_alternative<std::int64_t>(*value)) ||
                         (*expected == Scalar::Float &&
                          std::holds_alternative<double>(*value)) ||
                         (*expected == Scalar::Str &&
                          std::holds_alternative<std::string>(*value)) ||
                         (*expected == Scalar::Bool &&
                          std::holds_alternative<bool>(*value)) ||
                         (*expected == Scalar::Unit &&
                          std::holds_alternative<std::string>(*value) &&
                          std::get<std::string>(*value).empty()));
    if (!matches)
      return fail(DiagnosticCode::TypeMismatch,
                  "'static' result does not match its checked type");
    return *value;
  }

private:
  [[noreturn]] static void refuse(const Expr &expression, DiagnosticCode code,
                                  std::string detail) {
    throw Diagnostic{code, std::move(detail), expression.loc};
  }

  static std::uint64_t magnitude(const Expr &expression) {
    auto spelling = expression.text;
    std::erase(spelling, '_');
    std::string_view digits = spelling;
    int radix               = 10;
    if (digits.starts_with("0x") || digits.starts_with("0X")) {
      digits.remove_prefix(2);
      radix = 16;
    }
    std::uint64_t value{};
    const auto parsed = std::from_chars(
        digits.data(), digits.data() + digits.size(), value, radix);
    if (parsed.ec != std::errc{} ||
        parsed.ptr != digits.data() + digits.size() || digits.empty())
      refuse(expression, DiagnosticCode::TypeMismatch,
             "invalid Int literal for scalar lowering");
    return value;
  }

  Scalar binding(const Expr &expression) {
    for (auto scope = scopes_.rbegin(); scope != scopes_.rend(); ++scope) {
      const auto local = scope->find(expression.text);
      if (local != scope->end()) {
        localReferences_[&expression] = local->second.index;
        if (local->second.lazy) lazyReads_.insert(&expression);
        if (local->second.init != nullptr &&
            local->second.init->kind == ExprKind::Cells)
          pathLocals_.insert(&expression);
        if (local->second.rich) resultTypes_[&expression] = *local->second.rich;
        return local->second.type;
      }
    }
    // §5.3's owner-field captures: a cap$N whose captured name is an
    // owner field resolves owner-relative — the alias itself is never
    // a field, so the join-supplied map names it.
    if (capFieldNames_ && ownerFields_ && capName(expression.text)) {
      if (const auto field = capFieldNames_->find(expression.text);
          field != capFieldNames_->end()) {
        const auto found = ownerFields_->find(field->second);
        if (found == ownerFields_->end())
          refuse(expression, DiagnosticCode::UnknownName,
                 "owner field '" + field->second + "' captured by " +
                     expression.text + " is not declared");
        const auto type = storedType(found->second);
        if (!type)
          refuse(expression, DiagnosticCode::InvalidDeclaration,
                 "owner field '" + field->second +
                     "' has a type outside the scalar lowering subset: " +
                     typeName(found->second));
        ownerRefs_.insert(&expression);
        capFieldRefs_[&expression] = field->second;
        return *type;
      }
    }
    // §5.8's owner-relative fields: a member body's bare `var` name
    // resolves on the runtime owner (installed frame / mounted
    // instance), not any compile-time cell — recorded per-expression
    // so emit can pick the #FIND/#FIELD_SET hop instead of a slot read.
    // Locals and parameters still shadow the owner's names.
    if (ownerFields_) {
      if (const auto field = ownerFields_->find(expression.text);
          field != ownerFields_->end()) {
        const auto type = storedType(field->second);
        if (!type)
          refuse(expression, DiagnosticCode::InvalidDeclaration,
                 "owner field '" + expression.text +
                     "' has a type outside the scalar lowering subset: " +
                     typeName(field->second));
        ownerRefs_.insert(&expression);
        return *type;
      }
    }
    const auto found = bindings_.find(expression.text);
    if (found == bindings_.end()) {
      // The name of a def or of an import is that function.
      if (auto function = namedFunction(expression.text)) {
        resultTypes_[&expression] = *function;
        functions_.insert_or_assign(&expression, *std::move(function));
        return Scalar::Cell;
      }
      refuse(expression, DiagnosticCode::UnknownName,
             "unbound scalar name '" + expression.text + "'");
    }
    const auto type = storedType(found->second.type);
    if (!type)
      refuse(expression, DiagnosticCode::InvalidDeclaration,
             "scalar lowering does not yet support binding type " +
                 typeName(found->second.type));
    if (!core_.arena().contains(found->second.cell))
      refuse(expression, DiagnosticCode::UnknownName,
             "binding cell is not present in this arena");
    // §5.3: a cap$N capture alias names the captured binding's own cell.
    // Capture cells are compile-time-unvalued — frame cells fill per
    // activation — and the checker already proved the type, so the
    // unvalued render check is skipped; the alias resolves straight into
    // externalReferences_ (cell identity, never a value snapshot).
    // State-side slots are compile-time-unvalued like captures — a
    // `var`'s record exists before any body writes it, so the render
    // check's value contract would refuse legitimate write-before-
    // read state. The fragment reads/writes the record's +d.values at
    // run time; the checker already proved the declared type.
    if (!capName(expression.text) && !found->second.stateSide) {
      const auto rendered = core_.render(found->second.cell);
      const auto value    = rendered.value_or(CellValue{});
      const bool matches =
          (*type == Scalar::Int &&
           std::holds_alternative<std::int64_t>(value)) ||
          (*type == Scalar::Float && std::holds_alternative<double>(value)) ||
          (*type == Scalar::Bool && std::holds_alternative<bool>(value)) ||
          (*type == Scalar::Str &&
           std::holds_alternative<std::string>(value)) ||
          (*type == Scalar::Unit &&
           std::holds_alternative<std::string>(value) &&
           std::get<std::string>(value).empty()) ||
          // A list head carries no value contract; the rank under +d.grab
          // is what the type describes.
          *type == Scalar::CellList ||
          // A Cell binding is a ref-box: the int content must name a live
          // cell.
          (*type == Scalar::Cell &&
           std::holds_alternative<std::int64_t>(value) &&
           core_.arena().contains(
               static_cast<CellRef>(std::get<std::int64_t>(value))));
      if (!matches)
        refuse(expression, DiagnosticCode::TypeMismatch,
               "binding value does not have its declared scalar type");
    } else if (capName(expression.text)) {
      // §5.3's capture class: references to a cap$N alias carry the
      // captured binding's own cell — operand wings for it are capture
      // slots (unvalued cells appended to the binding's +d.clone rank
      // tail, decoded via masterOf at run time), never int64 snapshots.
      // The recipe's capture member edges +d.values at the *slot*, not
      // the binding — a state-side holder's -d.values is
      // single-occupancy, and edging it would evict the var record's.
      captureCells_.insert(found->second.cell);
    }
    externalReferences_[&expression] = found->second.cell;
    return *type;
  }

  /// The type of the def or import @p name as a function.
  std::optional<Type> namedFunction(const std::string_view name) const {
    Type out{std::string{kFunctionType}, {}};
    if (fragments_ && fragments_->methods)
      if (const auto method = fragments_->methods->find(name);
          method != fragments_->methods->end()) {
        for (const auto &parameter : method->second.parameters)
          out.arguments.push_back(isLazy(parameter.type)
                                      ? parameter.type.arguments.front()
                                      : parameter.type);
        out.arguments.push_back(method->second.result);
        return out;
      }
    const auto *target = importOf(name);
    if (target == nullptr) return std::nullopt;
    if (target->signature)
      return signatureType(
          zigzag::vortex::abi::functionType(*target->signature));
    auto foreign  = foreignSignature(core_, *target);
    out.arguments = std::move(foreign.parameters);
    out.arguments.push_back(std::move(foreign.result));
    return out;
  }

  /// Gives @p argument, where it is a function's name, the type @p wanted that
  /// the place it goes to has.
  void expectFunction(const Expr &argument, const Type &wanted) {
    if (const auto found = functions_.find(&argument);
        found != functions_.end() && isFunctionType(wanted))
      found->second = wanted;
  }

  /// The type of the function that the local a call of @p expression names
  /// holds, if it holds one.
  std::optional<Type> heldFunction(const Expr &expression) const {
    if (expression.kind != ExprKind::Call || expression.children.empty() ||
        !expression.children.front() ||
        expression.children.front()->kind != ExprKind::Identifier)
      return std::nullopt;
    const auto &name = expression.children.front()->text;
    for (auto scope = scopes_.rbegin(); scope != scopes_.rend(); ++scope)
      if (const auto local = scope->find(name); local != scope->end())
        return local->second.rich && isFunctionType(*local->second.rich)
                   ? local->second.rich
                   : std::nullopt;
    return std::nullopt;
  }

  /// Marks @p expression, which stands where a lazy value may, to be passed
  /// on unevaluated if it is a lazy value; says whether it is one.
  bool passesLazy(const Expr &expression) {
    const bool lazy =
        (expression.kind == ExprKind::Identifier &&
         lazyReads_.contains(&expression)) ||
        (expression.kind == ExprKind::Unary && expression.text == "lazy");
    if (lazy) passed_.insert(&expression);
    return lazy;
  }

  /// Whether the value of @p expression is known to be a record or an event:
  /// the types of the program's own, in capitals and of no parts.
  bool isRecord(const Expr &expression) const {
    const auto found = resultTypes_.find(&expression);
    if (found == resultTypes_.end()) return false;
    const auto &type = found->second;
    static const std::set<std::string_view> kBuiltIn{
        "Int",  "Float", "Str",   "Bool",      "Cell", "Duration",
        "Time", "Agent", "Space", "Intention", "Timer"};
    return type.arguments.empty() && !type.name.empty() &&
           type.name.front() >= 'A' && type.name.front() <= 'Z' &&
           !kBuiltIn.contains(type.name);
  }

  static bool numeric(Scalar type) {
    return type == Scalar::Int || type == Scalar::Float;
  }

  static void requireSame(const Expr &expression, Scalar left, Scalar right) {
    if (left != Scalar::Bottom && right != Scalar::Bottom && left != right)
      refuse(expression, DiagnosticCode::TypeMismatch,
             "scalar operands require the same static type");
  }

  /// The type of an element of @p list, whose scalar type is @p held; none if
  /// it is no list. A [Cell] is a rank under the cell a path wrote it to, which
  /// a copy of that cell's content does not have: only the path, or the name it
  /// is bound to, has the elements.
  std::optional<Type> elementOf(const Expr &list, const Scalar held) const {
    if (held == Scalar::CellList) {
      const bool bound =
          list.kind == ExprKind::Identifier &&
          (externalReferences_.contains(&list) || pathLocals_.contains(&list));
      if (list.kind != ExprKind::Cells && !bound)
        refuse(list, DiagnosticCode::InvalidDeclaration,
               "the elements of a cell list are read from a cells path, or "
               "from the name it is bound to");
      return Type{"Cell", {}};
    }
    const auto rich = resultTypes_.find(&list);
    if (held != Scalar::List || rich == resultTypes_.end()) return std::nullopt;
    return rich->second.arguments.front();
  }

  static void conditionValue(const Expr &expression, Scalar type) {
    if (type == Scalar::Bool &&
        !(expression.kind == ExprKind::Binary && comparison(expression.text)))
      refuse(expression, DiagnosticCode::TypeMismatch,
             "a Bool search operand must be compared explicitly");
  }

  /// The default of `f(x) else y`, which has the type of the call unless the
  /// value of the whole is thrown away.
  void checkRecovery(const Expr &call, const Scalar type,
                     const std::size_t depth, const bool pure,
                     const ResultUse use) {
    if (!call.recovery) return;
    const auto given = preflight(*call.recovery, false, depth + 1, pure);
    if (use != ResultUse::Discard) requireSame(call, type, given);
  }

  Scalar preflight(const Expr &expression, bool bounded, std::size_t depth,
                   bool pure = false, bool declaration = false,
                   ResultUse use = ResultUse::Value) {
    if (depth >= limits_.maxDepth || ++nodeCount_ > limits_.maxNodes)
      refuse(expression, DiagnosticCode::InvalidDeclaration,
             "scalar compiler syntax budget exceeded");
    if (expression.scope || expression.recipients || expression.deadline ||
        expression.guard ||
        (expression.recovery && !isImportedCall(expression) &&
         !heldFunction(expression) && calledMethod(expression) == nullptr) ||
        (expression.binding && expression.kind != ExprKind::For) ||
        (expression.annotation && expression.kind != ExprKind::Let) ||
        (!expression.names.empty() && expression.kind != ExprKind::Record))
      refuse(expression, DiagnosticCode::InvalidDeclaration,
             "scalar lowering does not yet support expression metadata");
    for (const auto &child : expression.children)
      if (!child)
        refuse(expression, DiagnosticCode::InvalidDeclaration,
               "scalar expression contains a missing child");
    const auto arity = [&](std::size_t expected) {
      if (expression.children.size() != expected)
        refuse(expression, DiagnosticCode::InvalidDeclaration,
               "invalid scalar expression arity");
    };
    Scalar type = Scalar::Bottom;
    switch (expression.kind) {
    case ExprKind::Integer: {
      arity(0);
      const auto value = magnitude(expression);
      if (value >
          static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
        refuse(expression, DiagnosticCode::TypeMismatch,
               "integer literal is outside the Int range");
      literals_[&expression] = static_cast<std::int64_t>(value);
      type                   = Scalar::Int;
      break;
    }
    case ExprKind::Float: {
      arity(0);
      auto spelling = expression.text;
      std::erase(spelling, '_');
      double value{};
      const auto parsed = std::from_chars(
          spelling.data(), spelling.data() + spelling.size(), value);
      if (parsed.ec != std::errc{} ||
          parsed.ptr != spelling.data() + spelling.size() ||
          !std::isfinite(value))
        refuse(expression, DiagnosticCode::TypeMismatch,
               "invalid finite Float literal");
      literals_[&expression] = value;
      type                   = Scalar::Float;
      break;
    }
    case ExprKind::String:
      arity(0);
      literals_[&expression] = expression.text;
      type                   = Scalar::Str;
      break;
    case ExprKind::Boolean:
      arity(0);
      if (expression.text != "true" && expression.text != "false")
        refuse(expression, DiagnosticCode::TypeMismatch,
               "invalid Bool literal");
      literals_[&expression] = expression.text == "true";
      type                   = Scalar::Bool;
      break;
    case ExprKind::Unit:
      arity(0);
      type = Scalar::Unit;
      break;
    case ExprKind::Identifier:
      arity(0);
      type = binding(expression);
      break;
    case ExprKind::Fail:
      arity(0);
      break;
    case ExprKind::Unary: {
      arity(1);
      const auto &operand = *expression.children.front();
      if (expression.text == "-" && operand.kind == ExprKind::Integer) {
        // The signed-minimum literal cannot first exist as a positive Int cell.
        const auto value            = magnitude(operand);
        const auto minimumMagnitude = std::uint64_t{1} << 63;
        if (value == minimumMagnitude && operand.children.empty() &&
            !operand.scope && !operand.recipients && !operand.deadline &&
            !operand.guard && !operand.recovery && !operand.binding &&
            !operand.annotation && operand.names.empty()) {
          if (depth + 1 >= limits_.maxDepth || ++nodeCount_ > limits_.maxNodes)
            refuse(operand, DiagnosticCode::InvalidDeclaration,
                   "scalar compiler syntax budget exceeded");
          literals_[&expression] = std::numeric_limits<std::int64_t>::min();
          type                   = Scalar::Int;
          break;
        }
      }
      // The names declared before here are the ones a lazy body captures.
      const bool delays = expression.text == "lazy";
      if (delays) delayFloor_[&expression] = localCount_;
      delayDepth_ += delays ? 1 : 0;
      const auto value = preflight(operand, false, depth + 1, pure);
      delayDepth_ -= delays ? 1 : 0;
      if (expression.text == "-") {
        if (!numeric(value) && value != Scalar::Bottom)
          refuse(expression, DiagnosticCode::TypeMismatch,
                 "unary '-' requires a number");
        type = value;
      } else if (expression.text == "not") {
        conditionValue(operand, value);
        type = Scalar::Unit;
      } else if (expression.text == "lazy" || expression.text == "force") {
        if (const auto rich = resultTypes_.find(&operand);
            rich != resultTypes_.end())
          resultTypes_[&expression] = rich->second;
        type = value;
      } else {
        refuse(expression, DiagnosticCode::InvalidDeclaration,
               "scalar lowering supports only unary '-', 'not', 'lazy' and "
               "'force'");
      }
      break;
    }
    case ExprKind::Binary: {
      arity(2);
      const auto &left      = *expression.children[0];
      const auto &right     = *expression.children[1];
      const auto &op        = expression.text;
      const bool assignment = op == ":=" || op == "<-";
      if (assignment && pure)
        refuse(expression, DiagnosticCode::InvalidPosition,
               "conditions cannot contain assignments");
      if (assignment && left.kind != ExprKind::Identifier)
        refuse(left, DiagnosticCode::InvalidDeclaration,
               "scalar assignment requires an identifier binding");
      if (op == ":=" && !bounded)
        refuse(expression, DiagnosticCode::InvalidPosition,
               "':=' requires a bounded statement position");
      const auto leftType  = preflight(left, false, depth + 1, pure);
      const auto rightType = preflight(right, false, depth + 1, pure);
      if (assignment) {
        requireSame(expression, leftType, rightType);
        // Only a cells literal can write a list head under the binding; a
        // generic CellList value would copy content and drop the rank.
        if (rightType == Scalar::CellList && right.kind != ExprKind::Cells)
          refuse(expression, DiagnosticCode::InvalidDeclaration,
                 "cell lists assign only from a cells path, which writes the "
                 "rank under the binding cell");
        type = rightType == Scalar::Bottom ? Scalar::Bottom : Scalar::Unit;
      } else if (op == "&") {
        conditionValue(left, leftType);
        conditionValue(right, rightType);
        type = leftType == Scalar::Bottom ? Scalar::Bottom : rightType;
      } else if (op == "|") {
        conditionValue(left, leftType);
        conditionValue(right, rightType);
        requireSame(expression, leftType, rightType);
        type = leftType == Scalar::Bottom ? rightType : leftType;
      } else {
        requireSame(expression, leftType, rightType);
        const auto effective =
            leftType == Scalar::Bottom ? rightType : leftType;
        if (comparison(op)) {
          if (effective == Scalar::CellList || effective == Scalar::List)
            refuse(expression, DiagnosticCode::TypeMismatch,
                   "lists do not support comparison; compare elements");
          // Two of the same fields are two cells.
          if (isRecord(left) || isRecord(right))
            refuse(expression, DiagnosticCode::TypeMismatch,
                   "records do not support comparison; compare their fields");
          if (op != "==" && op != "!=" && effective != Scalar::Bottom &&
              effective != Scalar::Int && effective != Scalar::Float &&
              effective != Scalar::Str)
            refuse(expression, DiagnosticCode::TypeMismatch,
                   "ordered comparison requires numbers or strings");
          type = leftType == Scalar::Bottom || rightType == Scalar::Bottom
                     ? Scalar::Bottom
                     : rightType;
        } else if (op == "++") {
          if (effective != Scalar::Str && effective != Scalar::Bottom)
            refuse(expression, DiagnosticCode::TypeMismatch,
                   "scalar '++' requires strings");
          type = leftType == Scalar::Bottom || rightType == Scalar::Bottom
                     ? Scalar::Bottom
                     : Scalar::Str;
        } else if (op == "+" || op == "-" || op == "*" || op == "/" ||
                   op == "%") {
          if ((!numeric(effective) && effective != Scalar::Bottom) ||
              (op == "%" && effective == Scalar::Float))
            refuse(expression, DiagnosticCode::TypeMismatch,
                   "scalar arithmetic requires matching numeric operands");
          type = leftType == Scalar::Bottom || rightType == Scalar::Bottom
                     ? Scalar::Bottom
                     : effective;
        } else {
          refuse(expression, DiagnosticCode::InvalidDeclaration,
                 "scalar lowering does not yet support operator '" + op + "'");
        }
      }
      break;
    }
    case ExprKind::Block: {
      scopes_.emplace_back();
      type        = Scalar::Unit;
      bool failed = false;
      for (const auto &statement : expression.children) {
        const auto childUse =
            statement.get() == expression.children.back().get()
                ? use
                : ResultUse::Discard;
        const auto next =
            preflight(*statement, bounded, depth + 1, pure, true, childUse);
        failed = failed || next == Scalar::Bottom;
        type   = next;
      }
      scopes_.pop_back();
      if (failed) type = Scalar::Bottom;
      // A block's semantic result type is its last statement's — a
      // `run` or code"…" tail carries the richer Type, not the scalar.
      if (!expression.children.empty()) {
        const auto &last = *expression.children.back();
        if (const auto found = resultTypes_.find(&last);
            found != resultTypes_.end())
          resultTypes_[&expression] = found->second;
      }
      break;
    }
    case ExprKind::Let: {
      arity(1);
      if (!declaration || scopes_.empty())
        refuse(expression, DiagnosticCode::InvalidPosition,
               "scalar locals must be direct block statements");
      const bool contract  = expression.text == kContractResult;
      const auto validName = [&](std::string_view name) {
        if (contract) return true;
        return !name.empty() && name != "_" &&
               (name.front() == '_' ||
                (name.front() >= 'a' && name.front() <= 'z')) &&
               std::ranges::all_of(name, [](char c) {
                 return c == '_' || (c >= 'a' && c <= 'z') ||
                        (c >= '0' && c <= '9');
               });
      };
      if (!validName(expression.text))
        refuse(expression, DiagnosticCode::InvalidIdentifier,
               "scalar local names must be snake_case and cannot be '_'");
      // A def's body under its `ensures` stays the body, whose statements are
      // each bounded.
      auto value = preflight(*expression.children.front(), contract && bounded,
                             depth + 1, pure);
      if (expression.annotation) {
        const auto annotated = scalarType(*expression.annotation);
        if (!annotated)
          refuse(expression, DiagnosticCode::InvalidDeclaration,
                 "scalar local annotation is unsupported");
        requireSame(expression, value, *annotated);
        value = *annotated;
        expectFunction(*expression.children.front(), *expression.annotation);
      }
      if (scopes_.back().contains(expression.text))
        refuse(expression, DiagnosticCode::DuplicateName,
               "duplicate local '" + expression.text + "'");
      const auto index = localCount_++;
      {
        Local local{index, value};
        local.init = expression.children.front().get();
        const bool keepsLazy =
            !expression.annotation || isLazy(*expression.annotation);
        // Marked whether or not the annotation says so already: the mark is
        // what leaves the initializer unevaluated here.
        const bool given = keepsLazy && passesLazy(*local.init);
        local.lazy       = given || (expression.annotation && keepsLazy);
        if (const auto rich =
                resultTypes_.find(expression.children.front().get());
            rich != resultTypes_.end())
          local.rich = rich->second;
        if (expression.annotation &&
            (isFunctionType(*expression.annotation) || value == Scalar::List))
          local.rich = isLazy(*expression.annotation)
                           ? expression.annotation->arguments.front()
                           : *expression.annotation;
        scopes_.back().emplace(expression.text, local);
      }
      localReferences_[&expression] = index;
      type = types_.at(expression.children.front().get()) == Scalar::Bottom
                 ? Scalar::Bottom
                 : Scalar::Unit;
      break;
    }
    case ExprKind::If: {
      if (expression.children.size() != 2 && expression.children.size() != 3)
        refuse(expression, DiagnosticCode::InvalidDeclaration,
               "invalid scalar conditional arity");
      const auto test =
          preflight(*expression.children[0], false, depth + 1, true);
      conditionValue(*expression.children[0], test);
      const auto thenType =
          preflight(*expression.children[1], bounded, depth + 1, pure, false,
                    expression.children.size() == 2 ? ResultUse::Value : use);
      const auto elseType = expression.children.size() == 3
                                ? preflight(*expression.children[2], bounded,
                                            depth + 1, pure, false, use)
                                : Scalar::Unit;
      if (expression.children.size() == 2 && thenType != Scalar::Unit &&
          thenType != Scalar::Bottom)
        refuse(expression, DiagnosticCode::TypeMismatch,
               "a conditional without else requires a Unit then arm");
      if (thenType != Scalar::Bottom && elseType != Scalar::Bottom &&
          thenType != elseType)
        refuse(expression, DiagnosticCode::TypeMismatch,
               "value-producing conditional arms require a common type");
      type = thenType == Scalar::Bottom ? elseType : thenType;
      // What the scalar type does not say, such as a list's element, is the
      // conditional's where the arms that give a value agree on it.
      if (expression.children.size() == 3) {
        const auto richOf = [&](const std::size_t arm) {
          const auto found = resultTypes_.find(expression.children[arm].get());
          return found == resultTypes_.end() ? std::nullopt
                                             : std::optional{found->second};
        };
        auto rich = richOf(thenType == Scalar::Bottom ? 2 : 1);
        if (rich && thenType != Scalar::Bottom && elseType != Scalar::Bottom) {
          const auto other = richOf(2);
          rich             = other ? commonType(*rich, *other) : std::nullopt;
        }
        if (rich)
          resultTypes_[&expression] = *rich;
        else if (type == Scalar::List)
          refuse(expression, DiagnosticCode::TypeMismatch,
                 "value-producing conditional arms require a common type");
      }
      break;
    }
    case ExprKind::List: {
      Type element = kAnyElement;
      for (const auto &item : expression.children) {
        const auto held = preflight(*item, false, depth + 1, pure);
        if (held == Scalar::Bottom) continue;
        const auto rich = resultTypes_.find(item.get());
        const auto own  = held == Scalar::List && rich != resultTypes_.end()
                              ? std::optional{rich->second}
                              : resultType(held);
        if (!own || !scalarType(Type{"List", {*own}}) || held == Scalar::Cell)
          refuse(*item, DiagnosticCode::InvalidDeclaration,
                 "a list written here holds numbers, strings, Bools or lists "
                 "of them");
        const auto common = commonType(element, *own);
        if (!common)
          refuse(*item, DiagnosticCode::TypeMismatch,
                 "the elements of a list require a common type");
        element = *common;
      }
      type                      = Scalar::List;
      resultTypes_[&expression] = Type{"List", {element}};
      break;
    }
    case ExprKind::Index: {
      arity(2);
      const auto &list = *expression.children[0];
      const auto held  = preflight(list, false, depth + 1, pure);
      const auto index =
          preflight(*expression.children[1], false, depth + 1, pure);
      const auto element = elementOf(list, held);
      if (!element)
        refuse(expression, DiagnosticCode::InvalidDeclaration,
               "only a list can be indexed here");
      requireSame(*expression.children[1], index, Scalar::Int);
      if (*element != kAnyElement) resultTypes_[&expression] = *element;
      type = elementType(*element);
      break;
    }
    case ExprKind::While: {
      arity(2);
      const auto &test = *expression.children[0];
      conditionValue(test, preflight(test, false, depth + 1, true));
      preflight(*expression.children[1], bounded, depth + 1, pure, false,
                ResultUse::Discard);
      type = Scalar::Unit;
      break;
    }
    case ExprKind::For: {
      arity(2);
      const auto &over = *expression.children[0];
      std::optional<Type> element;
      if (over.kind == ExprKind::Range && over.children.size() == 2) {
        for (const auto &bound : over.children)
          requireSame(*bound, preflight(*bound, false, depth + 2, pure),
                      Scalar::Int);
        element = Type{"Int", {}};
      } else {
        element = elementOf(over, preflight(over, false, depth + 1, pure));
        if (!element)
          refuse(expression, DiagnosticCode::InvalidDeclaration,
                 "'for' loops only over a range or a list here");
      }
      // Every loop has a cell for its element, named or not.
      const auto index = localCount_++;
      Local local{index, elementType(*element)};
      if (local.type == Scalar::List) local.rich = *element;
      localReferences_[&expression] = index;
      scopes_.emplace_back();
      if (expression.binding && *expression.binding != "_")
        scopes_.back().emplace(*expression.binding, std::move(local));
      preflight(*expression.children[1], bounded, depth + 1, pure, false,
                ResultUse::Discard);
      scopes_.pop_back();
      type = Scalar::Unit;
      break;
    }
    case ExprKind::Cells: {
      arity(0);
      auto path = parseCellsPath(expression.text, expression.loc);
      if (!path) {
        const auto diagnostic = path.error();
        refuse(expression, diagnostic.code, diagnostic.detail);
      }
      if (pure && path->mutating)
        refuse(expression, DiagnosticCode::InvalidPosition,
               "cells paths that create are not allowed in conditions");
      if (path->anchor.kind == CellsPath::Anchor::Kind::Variable) {
        const auto found = bindings_.find(path->anchor.variable);
        if (found == bindings_.end())
          refuse(expression, DiagnosticCode::UnknownName,
                 "cells anchor '$" + path->anchor.variable + "' is not bound");
        if (scalarType(found->second.type) != Scalar::Cell)
          refuse(expression, DiagnosticCode::TypeMismatch,
                 "cells anchor '$" + path->anchor.variable +
                     "' must be declared Cell");
        if (path->mutating)
          refuse(expression, DiagnosticCode::InvalidDeclaration,
                 "cells paths anchored on variables cannot create");
        if (!core_.arena().contains(found->second.cell))
          refuse(expression, DiagnosticCode::UnknownName,
                 "binding cell is not present in this arena");
        // §5.3: cap_N anchors resolve only on stable captures — a
        // frame-bound capture has no emission-time cell to name, so the
        // state-side bit is the discriminator.
        if (capName(path->anchor.variable) && !found->second.stateSide)
          refuse(expression, DiagnosticCode::InvalidDeclaration,
                 "cells anchor '$" + path->anchor.variable +
                     "' names a frame-bound capture; anchors resolve on "
                     "stable captures only");
        externalReferences_[&expression] = found->second.cell;
      }
      if (path->anchor.kind == CellsPath::Anchor::Kind::LiteralCell &&
          !core_.arena().contains(CellRef(path->anchor.cellId)))
        refuse(expression, DiagnosticCode::UnknownName,
               "cells anchor cell is not present in this arena");
      paths_[&expression] = std::move(*path);
      type                = Scalar::CellList;
      break;
    }
    case ExprKind::Record: {
      // `S{f: v, …}` — the value is the marshaled term cell's ref: a
      // cell whose +d.step rank carries +d.name-labelled field cells,
      // the shape #FIND reads and belief facts unify against. The
      // marshal is static — literals and nested terms/records only,
      // emit's operand marshal holds the same boundary — so the cell
      // mints here and emit copies its ref out.
      auto marshaled = marshalTermExpr(core_.arena(), core_, expression);
      if (!marshaled)
        refuse(expression, marshaled.error().code, marshaled.error().detail);
      recordCells_[&expression] = *marshaled;
      resultTypes_[&expression] = Type{expression.text, {}};
      type                      = Scalar::Cell;
      break;
    }
    case ExprKind::Field: {
      // `term.field` — the base is a cell ref-box whose +d.step rank the
      // #FIND op walks for the member's +d.name. The emitted value is
      // whatever the member renders, so the static type is Bottom: the
      // checker already proved the field exists on the declared type.
      arity(1);
      const auto &of = *expression.children.front();
      if (of.kind == ExprKind::Identifier && of.text == kEventDetails &&
          expression.text != "source" && expression.text != "ordinal")
        refuse(expression, DiagnosticCode::InvalidDeclaration,
               std::format("the '{}' of an event is not kept yet; its "
                           "'source' and 'ordinal' are",
                           expression.text));
      const auto base = preflight(of, false, depth + 1, pure);
      if (base != Scalar::Cell && base != Scalar::Bottom)
        refuse(expression, DiagnosticCode::TypeMismatch,
               "field access requires a cell-bound base");
      type = Scalar::Bottom;
      break;
    }
    case ExprKind::Static: {
      // §5.5: the operand was checked pure+closed with a
      // literal-expressible scalar type; the kernel re-verifies the type
      // arm and evaluates at emit time.
      arity(1);
      const auto value =
          preflight(*expression.children.front(), false, depth + 1, pure);
      if (value != Scalar::Int && value != Scalar::Float &&
          value != Scalar::Str && value != Scalar::Bool &&
          value != Scalar::Unit)
        refuse(expression, DiagnosticCode::TypeMismatch,
               "'static' operand must have a literal-expressible scalar "
               "type (Int, Float, Str, Bool or ())");
      // §5.5 inside a fragment: a `static` is judged in the context the
      // parameter lands in, and a parameter is unvalued there — the
      // run/graft emission has no activation to evaluate against, so
      // `static(param)` is a named emission refusal.
      if (paramCount_ != 0 && referencesParam(*expression.children.front()))
        refuse(expression, DiagnosticCode::InvalidPosition,
               "'static' operand inside a fragment references a "
               "parameter — parameters are unvalued at the run/graft "
               "emission the operand is judged in");
      // §5.5's closed-name channel: the operand's free names may only
      // be closed `let`s — snapshot the in-scope set so emit's overlay
      // sees them after scopes_ pops (inner scopes shadow outer, the
      // resolver's own order).
      {
        auto &snapshot = staticCaptures_[&expression];
        for (auto scope = scopes_.rbegin(); scope != scopes_.rend(); ++scope)
          for (const auto &[name, local] : *scope)
            snapshot.emplace(name, local);
      }
      type = value;
      break;
    }
    case ExprKind::Code: {
      // §6.1: a surviving code"…" literal lowers to a real fragment
      // object — head + descriptor + body graph — minted by
      // compileFragment at emit time and read as a head-valued ref.
      arity(0);
      if (!fragments_)
        refuse(expression, DiagnosticCode::InvalidDeclaration,
               "a code\"…\" literal reached lowering without the "
               "expansion/check tables — supply the FragmentContext");
      const auto record = fragmentRecord(expression);
      if (!record)
        refuse(expression, DiagnosticCode::InvalidDeclaration,
               "code\"…\" literal has no fragment-table record; the "
               "expand stage must run before compile");
      const auto *meta = fragmentMeta(expression);
      if (meta && meta->spliceOnly)
        refuse(expression, DiagnosticCode::InvalidDeclaration,
               "a splice-only fragment (parameterized by a Code "
               "parameter) emits no head and no descriptor — it may "
               "appear only as a splice or template actual");
      const auto *info = fragmentInfo(expression);
      if (!info)
        refuse(expression, DiagnosticCode::InvalidDeclaration,
               "code\"…\" literal has no checked fragment info; the "
               "check stage must run before compile");
      // §5.3's frame-local channel: the literal's cap$N captures join
      // to this scope's `let`/parameter cells at emit — preflight pops
      // scopes_ before emit runs, so the in-scope set is snapshotted
      // per literal here (inner scopes shadow outer, matching the
      // resolver's own lookup order).
      {
        auto &snapshot = frameCaptures_[&expression];
        for (auto scope = scopes_.rbegin(); scope != scopes_.rend(); ++scope)
          for (const auto &[name, local] : *scope)
            snapshot.emplace(name, local);
      }
      // A Code value is a ref-box: the cell content int64 names the
      // fragment head, so it rides the Cell scalar mechanically while
      // the descriptor carries the real Code<T>.
      resultTypes_[&expression] = Type{"Code", {info->result}};
      type                      = Scalar::Cell;
      break;
    }
    case ExprKind::Call: {
      // §6.2's `run` special form and member `def` calls — the latter
      // resolve through the methods table the member pre-pass minted:
      // the callsite binds the method's pre-minted head, so the emit
      // needs only the declared signature here. Every other callee
      // stays unsupported.
      const auto &callee = *expression.children.front();
      if (const auto held = heldFunction(expression)) {
        // What it changes is not known, so a condition undoes it.
        if (pure) testedCalls_.insert(&expression);
        if (held->arguments.size() != expression.children.size())
          refuse(expression, DiagnosticCode::TypeMismatch,
                 "wrong number of call arguments");
        (void)preflight(callee, false, depth + 1, pure);
        heldCalls_.insert(&expression);
        if (held->name == kSeveralFunctionType)
          severalCalls_.insert(&expression);
        for (std::size_t i = 1; i < expression.children.size(); ++i) {
          preflight(*expression.children[i], false, depth + 1, pure);
          expectFunction(*expression.children[i], held->arguments[i - 1]);
        }
        const auto &result = held->arguments.back();
        type               = scalarType(result).value_or(Scalar::Cell);
        resultTypes_[&expression] =
            type == Scalar::List || isFunctionType(result) ? result
                                                           : *resultType(type);
        checkRecovery(expression, type, depth, pure, use);
        break;
      }
      if (callee.kind == ExprKind::Identifier && callee.text != "run" &&
          importOf(callee.text)) {
        // A module import's export (OAF-23), called through a LinkedCall and
        // typed by its signature, or by what its module says of it. In a
        // condition the call is undone once it has answered, unless it has no
        // effect.
        const auto &target =
            importOf(callee.text)->forArguments(expression.children.size() - 1);
        const auto foreign = foreignSignature(core_, target);
        if (pure && !foreign.pure) testedCalls_.insert(&expression);
        // Only a predicate leaves an argument open, or has several arities.
        const bool predicate = target.link.predicate();
        std::size_t open     = 0;
        std::vector<Type> given(expression.children.size() - 1);
        for (std::size_t i = 1; i < expression.children.size(); ++i) {
          const auto &argument = *expression.children[i];
          if (predicate && isOpenArgument(argument)) {
            ++open;
            continue;
          }
          if (passesImport(target, i - 1, argument)) {
            passedImports_.insert(&argument);
            continue;
          }
          const auto held = preflight(argument, false, depth + 1, pure);
          const auto rich = resultTypes_.find(&argument);
          given[i - 1]    = held == Scalar::List && rich != resultTypes_.end()
                                ? rich->second
                                : resultType(held).value_or(Type{"Cell", {}});
          // A lazy value goes unevaluated to an export that takes it so.
          if (target.link.takesLazy(i - 1)) (void)passesLazy(argument);
          if (target.signature && i <= target.signature->parameters.size())
            expectFunction(
                argument,
                signatureType(target.signature->parameters[i - 1].type));
        }
        // With no argument left open a predicate answers whether it holds,
        // and with several a tuple of them.
        const auto result = predicate && open == 0 ? Type{"Bool", {}}
                            : target.signature
                                ? signatureType(target.signature->answer)
                            : open > 1       ? Type{"Cell", {}}
                            : foreign.sameAs ? given.at(*foreign.sameAs)
                                             : foreign.result;
        // An agent holds any other value in a Cell and passes it on.
        type = scalarType(result).value_or(Scalar::Cell);
        resultTypes_[&expression] =
            type == Scalar::List || isFunctionType(result) ? result
                                                           : *resultType(type);
        checkRecovery(expression, type, depth, pure, use);
        break;
      }
      const auto name    = calleeName(expression);
      const auto *target = calledMethod(expression);
      if (target != nullptr || (!name.empty() && name != "run")) {
        if (target == nullptr)
          refuse(expression, DiagnosticCode::InvalidDeclaration,
                 std::format("'{}' is no 'def' here, no import and no method "
                             "of a capacity that this 'uses'",
                             name));
        if (!target->effectOf.empty())
          refuse(expression, DiagnosticCode::InvalidPosition,
                 std::format("the effect '{}' is called in a statement of its "
                             "own, in a plan",
                             name));
        if (delayDepth_ != 0 && target->owned)
          refuse(expression, DiagnosticCode::InvalidPosition,
                 std::format("'lazy' cannot call '{}', which belongs to a "
                             "skill or a behavior",
                             name));
        if (pure && target->callsOut) testedCalls_.insert(&expression);
        for (std::size_t i = 1; i < expression.children.size(); ++i) {
          preflight(*expression.children[i], false, depth + 1, pure);
          if (i <= target->parameters.size() &&
              isLazy(target->parameters[i - 1].type))
            (void)passesLazy(*expression.children[i]);
          if (i <= target->parameters.size())
            expectFunction(*expression.children[i],
                           target->parameters[i - 1].type);
        }
        resultTypes_[&expression] = target->result;
        if (const auto scalar = scalarType(target->result)) {
          type = *scalar;
        } else if (target->result.name == "Code" || isRecord(expression)) {
          // The produced value is a ref to the head or to the record's term,
          // carried as a Cell scalar.
          type = Scalar::Cell;
        } else {
          refuse(expression, DiagnosticCode::TypeMismatch,
                 "'" + name +
                     "' result type is outside the scalar lowering "
                     "subset: " +
                     typeName(target->result));
        }
        checkRecovery(expression, type, depth, pure, use);
        break;
      }
      if (callee.kind != ExprKind::Identifier || callee.text != "run")
        refuse(expression, DiagnosticCode::InvalidDeclaration,
               "scalar lowering does not yet support calls — only the "
               "'run' special form");
      if (pure)
        refuse(expression, DiagnosticCode::InvalidPosition,
               "'run' is opaque-impure — it cannot appear in a "
               "condition");
      if (!fragments_)
        refuse(expression, DiagnosticCode::InvalidDeclaration,
               "'run' reached lowering without the expansion/check "
               "tables — supply the FragmentContext");
      if (expression.children.size() < 2 || expression.children.size() > 3)
        refuse(expression, DiagnosticCode::InvalidDeclaration,
               "'run' takes a fragment and an optional argument list");
      const auto &operandExpr = *expression.children[1];
      if (operandExpr.kind != ExprKind::Code) {
        // §6.2's dynamic run — a Code value rather than a literal.
        // The RunCall/RunResume pair carries the call: arity and the
        // produced/result gate read the head's descriptor at run time,
        // so preflight only proves the operand and the arg list are
        // emittable. A statically-known Code<T> operand gives back T —
        // the richer resultTypes_ channel carries it; Bottom is the
        // honest report only when the operand's fragment type is
        // genuinely unknown.
        (void)preflight(operandExpr, false, depth + 1, pure);
        if (expression.children.size() == 3) {
          const auto &argsExpr = *expression.children[2];
          if (argsExpr.kind != ExprKind::List)
            refuse(argsExpr, DiagnosticCode::TypeMismatch,
                   "'run' argument list must be a list literal");
          for (const auto &item : argsExpr.children)
            preflight(*item, false, depth + 1, pure);
        }
        type = Scalar::Bottom;
        if (const auto found = resultTypes_.find(&operandExpr);
            found != resultTypes_.end() && found->second.name == "Code" &&
            found->second.arguments.size() == 1) {
          const auto &result        = found->second.arguments.front();
          resultTypes_[&expression] = result;
          if (const auto scalar = scalarType(result))
            type = *scalar;
          else if (result.name == "Code")
            type = Scalar::Cell;
        }
        break;
      }
      const auto operandType = preflight(operandExpr, false, depth + 1, pure);
      (void)operandType; // the Code arm already checked its record
      const auto *record = fragmentRecord(operandExpr);
      const auto *info   = fragmentInfo(operandExpr);
      const auto *meta   = fragmentMeta(operandExpr);
      if (meta && meta->spliceOnly)
        refuse(expression, DiagnosticCode::InvalidDeclaration,
               "'run' cannot execute a splice-only fragment — it has "
               "no value-level parameter to receive");
      const std::size_t declared = record->body.parameters.size();
      if (expression.children.size() == 3) {
        const auto &argsExpr = *expression.children[2];
        if (argsExpr.kind != ExprKind::List)
          refuse(argsExpr, DiagnosticCode::TypeMismatch,
                 "'run' argument list must be a list literal");
        if (argsExpr.children.size() != declared)
          refuse(expression, DiagnosticCode::TypeMismatch,
                 "'run' argument count differs from the fragment's "
                 "declared arity");
        // §6.2: the argument list is heterogeneous — each element is
        // typed per-element by `any`, so no common-type join applies.
        for (const auto &item : argsExpr.children)
          preflight(*item, false, depth + 1, pure);
      } else if (declared != 0) {
        refuse(expression, DiagnosticCode::TypeMismatch,
               "'run' argument count differs from the fragment's "
               "declared arity");
      }
      const auto resultScalar   = scalarType(info->result);
      resultTypes_[&expression] = info->result;
      if (resultScalar) {
        type = *resultScalar;
      } else if (info->result.name == "Code") {
        // A fragment whose result is itself Code — the produced value
        // is a head-valued ref, carried as a Cell scalar.
        type = Scalar::Cell;
      } else {
        refuse(expression, DiagnosticCode::TypeMismatch,
               "'run' result type is outside the scalar lowering "
               "subset: " +
                   typeName(info->result));
      }
      break;
    }
    case ExprKind::Splice:
      refuse(expression, DiagnosticCode::InvalidDeclaration,
             "a residual splice reached lowering; the expand stage "
             "substitutes every splice before compile");
    default:
      refuse(expression, DiagnosticCode::InvalidDeclaration,
             "this construct has no compiled form");
    }
    if (use == ResultUse::Discard) {
      discarded_.insert(&expression);
      if (type != Scalar::Bottom) type = Scalar::Unit;
    }
    types_[&expression] = type;
    return type;
  }

  // -- Emission bookkeeping (§6.1) ------------------------------------
  // Every cell this Emitter mints lands in own_ so a bound operand's
  // referent class resolves to internal (rebinds through the old→new
  // reify map) versus external/state-side (carried verbatim) — the
  // map-membership discriminator the recipe replays on.
  CellRef own(CellRef cell) {
    own_.insert(cell);
    return cell;
  }
  // The +d.recipe link-tuple source — recorded only while a fragment
  // body is being emitted (body_ is set); a statement image leaves the
  // cells unrecorded, matching the unmarked program refs they are. The
  // `from` endpoint may be an external/state-side cell (a materialized
  // cells-path rank under a binding head) — the tuple still records,
  // with referent classification distinguishing endpoints at replay.
  void recLink(CellRef from, zigzag::DimRef dim, bool neg, CellRef to) {
    if (body_)
      body_->links.push_back(
          {from, dim, neg, to, std::string{linkDimName(dim)}});
  }
  // Recipe link tuples carry the dim's *name* — identity re-resolves
  // by name at genesis. The emission only ever links on core dims and
  // every canonical name is the mintNamedDimension filing verbatim.
  std::string_view linkDimName(zigzag::DimRef dim) const {
    const auto &d = core_.dims();
    if (dim == d.grab) return "d.grab";
    if (dim == d.step) return "d.step";
    if (dim == d.spin) return "d.spin";
    if (dim == d.values) return "d.values";
    if (dim == d.clone) return "d.clone";
    if (dim == d.vars) return "d.vars";
    if (dim == d.name) return "d.name";
    if (dim == d.stack) return "d.stack";
    return {};
  }
  void recLiteral(CellRef cell, const CellValue &value) {
    if (body_) body_->literals.push_back({cell, value});
  }
  void recRef(CellRef cell, EmissionRef::Referent referent, std::int64_t target,
              std::string dimName = {}, bool slot = false) {
    if (body_)
      body_->refs.push_back(
          {cell, std::nullopt, {}, referent, target, std::move(dimName), slot});
  }
  void recRefNamed(CellRef cell, std::string name, std::string role,
                   std::int64_t target) {
    if (!body_) return;
    // A cell that carries the same re-resolvable ref twice does not
    // get two name-records.
    for (const auto &entry : body_->refs)
      if (entry.cell == cell && entry.name && *entry.name == name &&
          entry.role == role)
        return;
    // Name-record referents classify like every other ref: the head a
    // callsite names is external to this body's coverage set (its own
    // fragment object), so the rebind is verbatim and the +d.name label
    // is the genesis re-resolution channel.
    body_->refs.push_back({cell,
                           std::move(name),
                           std::move(role),
                           classify(static_cast<CellRef>(target)),
                           target,
                           {}});
  }

  // VortexCore::bindInput/bindOutput's shapes with the slot + wing links
  // recorded — bindInput mints an int64 slot naming the operand, links
  // it +d.grab-first then +d.step-chained on the wing.
  CellRef bindIn(CellRef op, CellRef operand) {
    const auto slot = own(zigzag::vortex::makeSlot(core_.arena(), operand));
    wing(op, slot, false);
    recRef(slot, classify(operand), static_cast<std::int64_t>(operand),
           dimNameOf(operand), true);
    return slot;
  }
  CellRef bindOut(CellRef op, CellRef operand) {
    const auto slot = own(zigzag::vortex::makeSlot(core_.arena(), operand));
    wing(op, slot, true);
    recRef(slot, classify(operand), static_cast<std::int64_t>(operand), {},
           true);
    return slot;
  }
  // §5.3's capture slot: an int64(binding) slot appended to the
  // binding's own +d.clone rank tail — wingOf decodes the int64 at run
  // time exactly like an ordinary slot, and the clone-rank membership
  // is what reify replays (the ref-capture record's +d.values→binding
  // arm re-appends the slot twin onto the *same* binding — a captured
  // cell is shared, never copied). The clone-rank append itself is
  // bookkeeping, not a recipe link tuple.
  CellRef bindInCapture(CellRef op, CellRef binding) {
    const auto slot = own(zigzag::vortex::makeSlot(core_.arena(), binding));
    const auto tail =
        zigzag::rankTail(core_.arena(), binding, core_.dims().clone);
    zigzag::expectWritten(core_.arena().link(tail, core_.dims().clone,
                                             zigzag::DimVector::POS, slot));
    wing(op, slot, false);
    if (body_) body_->captures.push_back({slot, binding});
    return slot;
  }
  void wing(CellRef op, CellRef slot, bool output) {
    const auto &dims = core_.dims();
    const auto dir   = output ? zigzag::DimVector::NEG : zigzag::DimVector::POS;
    const auto first = core_.arena().linked(op, dims.grab, dir);
    if (!first) {
      recLink(op, dims.grab, output, slot);
      zigzag::expectWritten(core_.arena().link(op, dims.grab, dir, slot));
      return;
    }
    const auto tail = zigzag::rankTail(core_.arena(), *first, dims.step);
    recLink(tail, dims.step, false, slot);
    zigzag::expectWritten(
        core_.arena().link(tail, dims.step, zigzag::DimVector::POS, slot));
  }
  std::string dimNameOf(CellRef operand) const {
    const auto found = dimNames_.find(operand);
    return found != dimNames_.end() ? found->second : std::string{};
  }
  EmissionRef::Referent classify(CellRef operand) const {
    if (const auto dim = dimNames_.find(operand); dim != dimNames_.end())
      return EmissionRef::Referent::Dim;
    if (!own_.contains(operand)) return EmissionRef::Referent::External;
    return EmissionRef::Referent::Internal;
  }

  CellRef mint(OpcodeKind kind) {
    const auto op = own(vm_.mintOpcode(kind, "vagent.scalar"));
    recLiteral(op, static_cast<std::int64_t>(kind));
    if (recordOps_ && compiler_) compiler_->recordProgramOp(op);
    return op;
  }
  CellRef temporary() {
    const auto cell = own(core_.arena().makeCell());
    // An unvalued literal record — every own_-minted cell must reach
    // the recipe or a ref-capture so reify twins it; a slot would
    // otherwise rebind to the *original* temp.
    if (body_) body_->literals.push_back({cell, std::nullopt});
    return cell;
  }
  CellRef scalar(std::int64_t value) {
    const auto cell = own(core_.arena().makeScalarCell(value));
    recLiteral(cell, value);
    return cell;
  }
  CellRef scalar(bool value) {
    const auto cell = own(core_.arena().makeScalarCell(value));
    recLiteral(cell, value);
    return cell;
  }
  CellRef scalar(double value) {
    const auto cell = own(core_.arena().makeScalarCell(value));
    recLiteral(cell, value);
    return cell;
  }
  CellRef textCell(std::string_view text) {
    const auto cell = own(core_.arena().makeCell(text));
    recLiteral(cell, std::string(text));
    return cell;
  }
  CellRef reference(CellRef target) {
    const auto cell = own(zigzag::vortex::makeReferenceCell(
        core_.arena(), zigzag::vortex::CellReference{target}));
    recRef(cell, classify(target), static_cast<std::int64_t>(target), {}, true);
    return cell;
  }
  // A head-valued convention cell — the operand slot that stays
  // int64(head), never the Call operand itself. `role` is the
  // name-record's +d.grab label: "run" (head-valued) or "call"
  // (entryOp-valued writeback).
  CellRef namedRef(CellRef target, std::string name, std::string role) {
    const auto cell = own(zigzag::vortex::makeReferenceCell(
        core_.arena(), zigzag::vortex::CellReference{target}));
    recRefNamed(cell, std::move(name), std::move(role),
                static_cast<std::int64_t>(target));
    return cell;
  }
  // A dimension operand is the dimension cell itself, bound like any other
  // operand; the name registered here rides the slot's ref-capture record so
  // genesis re-resolves the dimension by name.
  CellRef dimOperand(zigzag::DimRef dim, std::string_view name) {
    dimNames_[dim] = std::string(name);
    return dim;
  }
  void spin(CellRef from, CellRef to) {
    recLink(from, core_.dims().spin, false, to);
    zigzag::expectWritten(core_.arena().link(from, core_.dims().spin,
                                             zigzag::DimVector::POS, to));
  }
  void link(CellRef from, zigzag::DimRef dim, bool neg, CellRef to) {
    recLink(from, dim, neg, to);
    zigzag::expectWritten(core_.arena().link(
        from, dim, neg ? zigzag::DimVector::NEG : zigzag::DimVector::POS, to));
  }
  CellRef jump(CellRef target) {
    const auto op = mint(OpcodeKind::Jump);
    bindIn(op, target);
    return op;
  }
  CellRef copy(CellRef target, CellRef source, CellRef continuation) {
    return copyValue(target, source, continuation, false);
  }
  CellRef copyValue(CellRef target, CellRef source, CellRef continuation,
                    bool captureSource) {
    const auto op = mint(OpcodeKind::Value);
    bindIn(op, target);
    bindIn(op, cells_->zero);
    bindIn(op, cells_->minusOne);
    if (captureSource)
      bindInCapture(op, source);
    else
      bindIn(op, source);
    // §7.2's canonical wing table makes Value four-in/one-out; the
    // write result itself is discardable.
    bindOut(op, temporary());
    spin(op, jump(continuation));
    return op;
  }
  CellRef arithmetic(OpcodeKind kind, CellRef left, CellRef right,
                     CellRef output, CellRef continuation) {
    const auto op = mint(kind);
    bindIn(op, left);
    bindIn(op, right);
    bindOut(op, output);
    spin(op, jump(continuation));
    return op;
  }
  CellRef gate(CellRef condition, CellRef onTrue, CellRef onFalse) {
    const auto branch = mint(OpcodeKind::Branch);
    bindIn(branch, condition);
    bindIn(branch, onTrue);
    spin(branch, jump(onFalse));
    return branch;
  }
  CellRef cut(CellRef depth, CellRef continuation) {
    const auto op = mint(OpcodeKind::Cut);
    bindIn(op, depth);
    spin(op, jump(continuation));
    return op;
  }
  // #BIND name value — the d.vars/d.values name-keyed channel the run
  // convention binds arguments through. The canonical wing table makes
  // Bind two-in/one-out; the bound cell itself is discardable.
  CellRef bindOp(std::string_view name, CellRef value, CellRef continuation) {
    const auto op = mint(OpcodeKind::Bind);
    bindIn(op, textCell(name));
    bindIn(op, value);
    bindOut(op, temporary());
    spin(op, jump(continuation));
    return op;
  }
  // #RESOLVE name → bound output — the name-keyed read half.
  CellRef resolveOp(std::string_view name, CellRef output,
                    CellRef continuation) {
    const auto op = mint(OpcodeKind::Resolve);
    bindIn(op, textCell(name));
    bindOut(op, output);
    spin(op, jump(continuation));
    return op;
  }
  // #FIND subject name → member's rendered value — the name-keyed
  // child hop `term.field` lowers to.
  CellRef findOp(CellRef subject, std::string_view field, CellRef output,
                 CellRef continuation) {
    const auto op = mint(OpcodeKind::Find);
    bindIn(op, subject);
    bindIn(op, textCell(field));
    bindOut(op, output);
    spin(op, jump(continuation));
    return op;
  }
  // #LINKED subject dim + follow — the runtime hop that materializes a
  // rank of ref-boxes under `output` through the subject's own link.
  CellRef linkedOp(CellRef subject, zigzag::DimRef dim,
                   std::string_view dimName, CellRef output,
                   CellRef continuation) {
    const auto op = mint(OpcodeKind::Linked);
    bindIn(op, subject);
    bindIn(op, dimOperand(dim, dimName));
    bindIn(op, cells_->zero);
    bindIn(op, scalar(true));
    bindOut(op, output);
    spin(op, jump(continuation));
    return op;
  }
  CellRef literal(const CellValue &value) {
    return own(zigzag::vortex::makeValueCell(core_.arena(), value));
  }
  // `literal` without the recipe literal record — for cells whose
  // content is an int64 reference (slots, ref cells) or recipe-internal
  // data that must not be replayed as a literal value write.
  CellRef literalCell(const CellValue &value) {
    const auto cell = literal(value);
    recLiteral(cell, value);
    return cell;
  }

  CellRef resolved(const Expr &expression) const {
    const auto local = localReferences_.find(&expression);
    return local != localReferences_.end()
               ? localCells_.at(local->second)
               : externalReferences_.at(&expression);
  }

  // A subtree scan for fragment-parameter references — `static`
  // operands inside a parameterized fragment must not read a frame-
  // bound local (indices below paramCount_).
  bool referencesParam(const Expr &expression) const {
    if (expression.kind == ExprKind::Identifier) {
      if (const auto found = localReferences_.find(&expression);
          found != localReferences_.end() && found->second < paramCount_)
        return true;
    }
    for (const auto &child : expression.children)
      if (child && referencesParam(*child)) return true;
    for (const ExprPtr *meta :
         {&expression.scope, &expression.recipients, &expression.deadline,
          &expression.guard, &expression.recovery})
      if (*meta && referencesParam(**meta)) return true;
    return false;
  }

  // The §5.6 table lookups — same loc+ordinal key the checker builds.
  FragmentKey keyOf(const Expr &expression) const {
    return fragmentKeyOf(expression);
  }
  const FragmentRecord *fragmentRecord(const Expr &expression) const {
    if (!fragments_ || !fragments_->fragments) return nullptr;
    const auto found = fragments_->fragments->find(keyOf(expression));
    return found != fragments_->fragments->end() ? &found->second : nullptr;
  }
  const FragmentMeta *fragmentMeta(const Expr &expression) const {
    if (!fragments_ || !fragments_->meta) return nullptr;
    const auto found = fragments_->meta->find(keyOf(expression));
    return found != fragments_->meta->end() ? &found->second : nullptr;
  }
  const FragmentInfo *fragmentInfo(const Expr &expression) const {
    if (!fragments_ || !fragments_->info) return nullptr;
    const auto found = fragments_->info->find(keyOf(expression));
    return found != fragments_->info->end() ? &found->second : nullptr;
  }

  CellRef bounded(const Expr &expression, CellRef output,
                  CellRef continuation) {
    const auto depth  = scalar(std::int64_t{0});
    const auto choice = mint(OpcodeKind::Choice);
    bindIn(choice, cells_->fail);
    spin(choice, emit(expression, output, cut(depth, continuation)));
    const auto readDepth = mint(OpcodeKind::ChoiceDepth);
    bindOut(readDepth, depth);
    spin(readDepth, choice);
    return readDepth;
  }

  CellRef emit(const Expr &expression, CellRef output, CellRef continuation) {
    if (discarded_.contains(&expression))
      return emitValue(expression, temporary(),
                       copy(output, cells_->unit, continuation));
    return emitValue(expression, output, continuation);
  }

  CellRef emitValue(const Expr &expression, CellRef output,
                    CellRef continuation) {
    if (const auto value = literals_.find(&expression);
        value != literals_.end())
      return copy(output, literalCell(value->second), continuation);
    switch (expression.kind) {
    case ExprKind::Unit:
      return copy(output, cells_->unit, continuation);
    case ExprKind::Identifier: {
      if (const auto function = functions_.find(&expression);
          function != functions_.end()) {
        const auto made = temporary();
        return emitFunction(expression, function->second, made,
                            emitReference(made, output, continuation));
      }
      if (delayNames_)
        if (const auto held = delayNames_->find(captureKey(expression));
            held != delayNames_->end()) {
          if (lazyReads_.contains(&expression) &&
              !passed_.contains(&expression))
            return force(held->second, output, kHeld, continuation);
          return copy(output, held->second, continuation);
        }
      // An owner-relative field reads exactly like `term.field`: the
      // $owner local's int names the instance cell whose +d.step rank
      // #FIND walks for the +d.name-matched field holder. A cap$N
      // capture of a field finds it by the field's own name — the
      // alias's text is never the +d.name.
      if (ownerRefs_.contains(&expression)) {
        const auto field = capFieldRefs_.find(&expression);
        const std::string name =
            field != capFieldRefs_.end() ? field->second : expression.text;
        if (types_.at(&expression) != Scalar::Cell)
          return findOp(ownerCell(), name, output, continuation);
        // #FIND answers the cell a Cell names. The reader wants the reference.
        const auto found = temporary();
        return findOp(ownerCell(), name, found,
                      copyValue(output, found, continuation, false));
      }
      const auto source = resolved(expression);
      // A lazy name is evaluated by its first reader, which leaves the value
      // for the next, unless this one only passes it on.
      if (lazyReads_.contains(&expression) && !passed_.contains(&expression))
        return force(source, output, kHeld, continuation);
      // A cap$N operand wraps its binding cell in a capture slot —
      // masterOf(slot) at run time — never an int64 snapshot.
      return copyValue(output, source, continuation,
                       captureCells_.contains(source));
    }
    case ExprKind::Fail:
      return jump(cells_->fail);
    case ExprKind::Unary: {
      if (expression.text == "lazy")
        return passed_.contains(&expression)
                   ? emitDelay(expression, output, continuation)
                   : emit(*expression.children.front(), output, continuation);
      if (expression.text == "force") {
        const auto held = temporary();
        const auto op   = mint(OpcodeKind::ForceDeep);
        bindIn(op, held);
        bindIn(op, scalar(kHeld));
        bindOut(op, output);
        spin(op, jump(continuation));
        return emit(*expression.children.front(), held, op);
      }
      const auto input = temporary();
      if (expression.text == "-") {
        const auto op = mint(OpcodeKind::Neg);
        bindIn(op, input);
        bindOut(op, output);
        spin(op, jump(continuation));
        return emit(*expression.children.front(), input, op);
      }
      const auto depth     = scalar(std::int64_t{0});
      const auto readDepth = mint(OpcodeKind::ChoiceDepth);
      bindOut(readDepth, depth);
      const auto choice  = mint(OpcodeKind::Choice);
      const auto success = copy(output, cells_->unit, continuation);
      bindIn(choice, success);
      spin(readDepth, choice);
      spin(choice,
           emit(*expression.children.front(), input, cut(depth, cells_->fail)));
      return readDepth;
    }
    case ExprKind::Binary: {
      const auto &left  = *expression.children[0];
      const auto &right = *expression.children[1];
      const auto &op    = expression.text;
      if (op == "|") {
        const auto choice = mint(OpcodeKind::Choice);
        bindIn(choice, emit(right, output, continuation));
        spin(choice, emit(left, output, continuation));
        return choice;
      }
      const auto leftValue = temporary();
      if (op == "&")
        return emit(left, leftValue, emit(right, output, continuation));
      const auto rightValue = temporary();
      if (op == ":=" || op == "<-") {
        // An owner-relative field write: #FIELD_SET walks the runtime owner's
        // +d.step rank for the +d.name-matched holder and writes the
        // produced value into it — resolved(left) names no cell here,
        // so this branch must precede every resolved() use below. The
        // op's false yield fails the statement: writing a field the
        // owner does not carry is a real fault, never a silent drop.
        if (left.kind == ExprKind::Identifier && ownerRefs_.contains(&left)) {
          const auto wrote = temporary();
          const auto set   = mint(OpcodeKind::FieldSet);
          bindIn(set, ownerCell());
          bindIn(set, textCell(left.text));
          bindIn(set, rightValue);
          bindOut(set, wrote);
          spin(set, jump(gate(wrote, copy(output, cells_->unit, continuation),
                              cells_->fail)));
          return emit(right, rightValue, set);
        }
        // A cells path materializes its rank under the bound head itself, so
        // assigning one runs it with the binding cell as the head instead of
        // copying a head's content.
        if (types_.at(&right) == Scalar::CellList)
          return emit(right, resolved(left),
                      copy(output, cells_->unit, continuation));
        return emit(right, rightValue,
                    copy(resolved(left), rightValue,
                         copy(output, cells_->unit, continuation)));
      }
      CellRef operationEntry = cells_->fail;
      if (comparison(op)) {
        const auto matches = temporary();
        operationEntry =
            arithmetic(operation(op), leftValue, rightValue, matches,
                       gate(matches, copy(output, rightValue, continuation),
                            cells_->fail));
      } else {
        operationEntry = arithmetic(operation(op), leftValue, rightValue,
                                    output, continuation);
        if (op == "/" || op == "%") {
          const auto isZero    = temporary();
          const auto effective = types_.at(&left) == Scalar::Bottom
                                     ? types_.at(&right)
                                     : types_.at(&left);
          if (effective == Scalar::Int) {
            const auto leftMin          = temporary();
            const auto rightNegativeOne = temporary();
            const auto overflows        = temporary();
            const auto minimum =
                scalar(std::numeric_limits<std::int64_t>::min());
            const auto both = arithmetic(
                OpcodeKind::And, leftMin, rightNegativeOne, overflows,
                gate(overflows, cells_->fail, operationEntry));
            operationEntry = arithmetic(
                OpcodeKind::Eq, leftValue, minimum, leftMin,
                arithmetic(OpcodeKind::Eq, rightValue, cells_->minusOne,
                           rightNegativeOne, both));
          }
          const auto zero =
              effective == Scalar::Float ? scalar(0.0) : cells_->zero;
          operationEntry =
              arithmetic(OpcodeKind::Eq, rightValue, zero, isZero,
                         gate(isZero, cells_->fail, operationEntry));
        }
      }
      return emit(left, leftValue, emit(right, rightValue, operationEntry));
    }
    case ExprKind::Block: {
      if (expression.children.empty())
        return copy(output, cells_->unit, continuation);
      auto next = continuation;
      for (std::size_t i = expression.children.size(); i-- > 0;)
        next = bounded(
            *expression.children[i],
            i + 1 == expression.children.size() ? output : temporary(), next);
      return next;
    }
    case ExprKind::Field: {
      // `term.field`: evaluate the base into a ref-box temp, #FIND its
      // +d.step member by +d.name, and the member's rendered value is
      // the expression's. A field that holds nothing fails, as `none` does.
      const auto subject = temporary();
      const auto member  = temporary();
      const auto missing = temporary();
      const auto test    = mint(OpcodeKind::IsAbsent);
      bindIn(test, member);
      bindOut(test, missing);
      spin(test,
           gate(missing, cells_->fail, copy(output, member, continuation)));
      return emit(*expression.children.front(), subject,
                  findOp(subject, expression.text, member, test));
    }
    case ExprKind::Record:
      // The value is the ref to the term cell preflight marshaled —
      // one image-side cell the whole run shares, like a string
      // literal; writes through it are not a construct yet.
      return copy(output, reference(recordCells_.at(&expression)),
                  continuation);
    case ExprKind::Cells:
      return emitCells(expression, output, continuation);
    case ExprKind::Let: {
      const auto &init = *expression.children.front();
      const auto slot  = resolved(expression);
      const auto tail  = copy(output, cells_->unit, continuation);
      // A `let` over `static` binds the placeholder itself — the drain
      // restates it in place, and the overlay names the init's `Static`
      // node rather than any emitted cell.
      if (init.kind == ExprKind::Static)
        return copy(slot, emitStaticCell(init), tail);
      return emit(init, slot, tail);
    }
    case ExprKind::If: {
      const auto depth     = scalar(std::int64_t{0});
      const auto readDepth = mint(OpcodeKind::ChoiceDepth);
      bindOut(readDepth, depth);
      const auto choice = mint(OpcodeKind::Choice);
      const auto onFalse =
          expression.children.size() == 3
              ? emit(*expression.children[2], output, continuation)
              : copy(output, cells_->unit, continuation);
      bindIn(choice, onFalse);
      const auto onTrue = emit(*expression.children[1], output, continuation);
      spin(choice,
           emit(*expression.children[0], temporary(), cut(depth, onTrue)));
      spin(readDepth, choice);
      return readDepth;
    }
    case ExprKind::List:
      return emitListLiteral(expression, output, continuation);
    case ExprKind::Index:
      return emitIndex(expression, output, continuation);
    case ExprKind::While:
      return emitWhile(expression, output, continuation);
    case ExprKind::For:
      return emitFor(expression, output, continuation);
    case ExprKind::Static:
      return copy(output, emitStaticCell(expression), continuation);
    case ExprKind::Code: {
      // §6.1: mint (or reuse) this literal's fragment object — head +
      // descriptor + body graph — and yield the Code value as a
      // head-valued ref-box. The head ref carries a "run"-role
      // name-record (label → head writeback) — a fragment-owned ref
      // naming a labelled head is name-resolved, not program-side.
      const auto head = emitFragmentObject(expression);
      return copy(output, namedRef(head, fragmentLabel(expression), "run"),
                  continuation);
    }
    case ExprKind::Call: {
      const auto &callee = *expression.children.front();
      const bool held    = heldCalls_.contains(&expression);
      const bool member  = !held && calledMethod(expression) != nullptr;
      if (held || member ||
          (callee.kind == ExprKind::Identifier && callee.text != "run" &&
           importOf(callee.text))) {
        const auto called = [&](const CellRef next) {
          return held      ? emitHeldCall(expression, output, next)
                 : !member ? emitImportedCall(expression, output, next)
                 : testedCalls_.contains(&expression)
                     ? emitTestedMemberCall(expression, output, next)
                     : emitMemberCall(expression, output, next);
        };
        if (!expression.recovery) return called(continuation);
        // `f(x) else y`: a call that fails backtracks to its default.
        const auto depth  = scalar(std::int64_t{0});
        const auto choice = mint(OpcodeKind::Choice);
        bindIn(choice, emit(*expression.recovery, output, continuation));
        spin(choice, called(cut(depth, continuation)));
        const auto readDepth = mint(OpcodeKind::ChoiceDepth);
        bindOut(readDepth, depth);
        spin(readDepth, choice);
        return readDepth;
      }
      return emitRun(expression, output, continuation);
    }
    case ExprKind::Splice:
      refuse(expression, DiagnosticCode::InvalidDeclaration,
             "a residual splice reached lowering; the expand stage "
             "substitutes every splice before compile");
    default:
      // Preflight has already refused every non-scalar constructor.
      return jump(cells_->fail);
    }
  }

  // §5.5's closed-name overlay: the `let`s in scope at a `static`
  // whose initializers are compile-time-manifest — the only free names
  // a pure+closed operand may read. Emission is continuation-ordered,
  // so the manifest can't be an emitted cell: a literal init carries
  // its `literals_` value, a `static` init names its `Static` node for
  // the drain to resolve first, and `let x := y` aliases through the
  // snapshot to whatever `y` initialized with. Every other initializer
  // is a runtime value: the name stays out, and the eval refuses it as
  // unbound — unreachable through the checker, which already judged
  // non-closed names not-closed.
  std::vector<ClosedLocal> closedOverlay(const Expr &staticExpr) const {
    std::vector<ClosedLocal> closed;
    const auto found = staticCaptures_.find(&staticExpr);
    if (found == staticCaptures_.end()) return closed;
    const auto &snapshot = found->second;
    for (const auto &[name, local] : snapshot) {
      const auto type = resultType(local.type);
      if (!type) continue;
      // Alias chains: `let x := y` is closed exactly when `y`'s own
      // initializer is — walk the snapshot until a non-Identifier init.
      const Expr *init = local.init;
      for (std::size_t hops = 0; init && init->kind == ExprKind::Identifier;
           ++hops) {
        if (hops > snapshot.size()) break; // alias cycles can't form
        const auto source = snapshot.find(init->text);
        init = source == snapshot.end() ? nullptr : source->second.init;
      }
      if (!init) continue;
      if (init->kind == ExprKind::Static)
        closed.push_back({name, *type, init});
      else if (const auto lit = literals_.find(init); lit != literals_.end())
        closed.push_back({name, *type, lit->second});
      else if (init->kind == ExprKind::Unit)
        closed.push_back({name, *type, CellValue{std::string{}}});
    }
    return closed;
  }

  // The `static` emit seam: with a deferred-eval sink (the program
  // walker's context) the operand's eval runs after the member walk —
  // every `def` head carries its body by then, so member calls run
  // order-independently — and this emits a placeholder
  // cell the drain restates. Without a sink (statement compiles), the
  // eval is positional: it runs against the compile arena as it stands.
  CellRef emitStaticCell(const Expr &expression) {
    const auto expected = types_.at(expression.children.front().get());
    if (fragments_ && fragments_->pendingStatics) {
      const auto placeholder = own(core_.arena().makeCell());
      const auto checked     = resultType(expected);
      if (!checked)
        refuse(expression, DiagnosticCode::TypeMismatch,
               "'static' result type is not literal-expressible");
      fragments_->pendingStatics->push_back(
          PendingStatic{.expr    = &expression,
                        .target  = placeholder,
                        .type    = *checked,
                        .methods = fragments_->methods,
                        .closed  = closedOverlay(expression)});
      // The placeholder's literal record lands now — the body's
      // refs/literals records are sealed into +d.refs at this body's
      // own emit, long before the drain restates the content. An
      // opaque record is the honest shape: the cell's value is not a
      // fixed literal, and reify twins whatever it holds.
      if (body_) body_->literals.push_back({placeholder, std::nullopt});
      return placeholder;
    }
    auto bindings = bindings_;
    for (const auto &entry : closedOverlay(expression)) {
      const auto *value =
          std::get_if<zigzag::vortex::CellValue>(&entry.manifest);
      CellValue cell;
      if (value) {
        cell = *value;
      } else {
        // A `static` init evaluates inline — the eager path has no
        // pending records to resolve it through.
        auto folded = evalStatic(*std::get<const Expr *>(entry.manifest),
                                 scalarType(entry.type), bindings,
                                 fragments_ ? fragments_->methods : nullptr);
        if (!folded)
          refuse(expression, folded.error().code, folded.error().detail);
        cell = *folded;
      }
      // Eval residue — `literal`, not `literalCell`: the binding cell
      // isn't image content the recipe should replay.
      bindings[entry.name] =
          CompilerBinding{literal(cell), entry.type, /*stateSide=*/false};
    }
    auto value = evalStatic(expression, expected, bindings,
                            fragments_ ? fragments_->methods : nullptr);
    if (!value) refuse(expression, value.error().code, value.error().detail);
    return literalCell(*value);
  }

  // Link boxes under `head` as a +d.grab/+d.step rank at emit time. The
  // head cell is minted by the caller and has no prior rank, so direct
  // links are safe.
  void materialize(CellRef head, const std::vector<CellRef> &elements) {
    CellRef tail = head;
    for (const CellRef element : elements) {
      const auto dim = tail == head ? core_.dims().grab : core_.dims().step;
      recLink(tail, dim, false, element);
      zigzag::expectWritten(
          core_.arena().link(tail, dim, zigzag::DimVector::POS, element));
      tail = element;
    }
  }

  /// Whether a Cell of this agent may be a view of a shape: one was made in
  /// this core, or another module gives or takes cells here.
  [[nodiscard]] bool viewsMayBeMet() const {
    return (fragments_ && fragments_->imports &&
            !fragments_->imports->empty()) ||
           (fragments_ && fragments_->methods &&
            std::ranges::any_of(
                *fragments_->methods,
                [](const auto &method) {
                  return std::ranges::any_of(
                      method.second.parameters, [](const Parameter &parameter) {
                        return scalarType(parameter.type) == Scalar::Cell;
                      });
                })) ||
           zigzag::vortex::findViewDimensions(core_);
  }

  /// The frame that steps from a cell or a view, one for the whole program.
  /// What a `static` operand runs is no part of the program.
  CellRef cellListFrame() {
    const bool ofProgram = recordOps_ && compiler_;
    auto &frames         = ofProgram ? compiler_->shapeFrames() : shapeFrames_;
    if (!frames) frames.emplace(core_, vm_, "vagent");
    const auto known      = frames->instructions().size();
    const auto descriptor = frames->list();
    if (ofProgram)
      for (std::size_t i = known; i < frames->instructions().size(); ++i)
        compiler_->recordProgramOp(frames->instructions()[i]);
    return descriptor;
  }

  CellRef emitCells(const Expr &expression, CellRef output,
                    CellRef continuation) {
    const auto &path = paths_.at(&expression);
    std::optional<CellRef> subject;
    bool follow = false;
    switch (path.anchor.kind) {
    case CellsPath::Anchor::Kind::Home:
      subject = core_.home();
      break;
    case CellsPath::Anchor::Kind::LiteralCell:
      subject = CellRef(path.anchor.cellId);
      break;
    case CellsPath::Anchor::Kind::Variable:
      // The binding is a ref-box; the runtime reads through it.
      subject = externalReferences_.at(&expression);
      follow  = true;
      break;
    }

    // Creation output cells are minted up front so a later step can subject
    // itself to a cell an earlier step only links at run time.
    std::vector<std::vector<CellRef>> created(path.steps.size());
    for (std::size_t i = 0; i < path.steps.size(); ++i)
      for (std::size_t j = 0; j < path.steps[i].literals.size(); ++j)
        created[i].push_back(temporary());

    const auto dimConstant = [this](std::string_view name) -> CellRef {
      const auto dim = core_.findOrMintDimension(name);
      return dimOperand(dim, name);
    };

    // A cells path subject that is a capture binding reads through a
    // capture slot like any other operand.
    const auto subjectSlot = [this, &subject](CellRef op) {
      if (captureCells_.contains(*subject))
        bindInCapture(op, *subject);
      else
        bindIn(op, *subject);
    };

    std::vector<CellRef> ops;
    for (std::size_t i = 0; i < path.steps.size(); ++i) {
      const auto &step = path.steps[i];
      if (!step.create) {
        // Only a binding may name a view: an agent cannot write its cell id.
        if (follow && viewsMayBeMet()) {
          const auto from  = temporary();
          const auto start = mint(OpcodeKind::CellOfReference);
          subjectSlot(start);
          bindOut(start, from);
          ops.push_back(start);
          const auto head = temporary();
          const auto into = mint(OpcodeKind::CellOfReference);
          bindIn(into, reference(output));
          bindOut(into, head);
          ops.push_back(into);
          const auto way = [this](const bool neg) {
            return scalar(std::int64_t{neg ? -1 : 1});
          };
          const auto list = mint(OpcodeKind::InvokeFrame);
          bindIn(list, cellListFrame());
          bindIn(list, from);
          bindIn(list, textCell(step.dim));
          bindIn(list, way(step.neg));
          bindIn(list, textCell(step.filterDim));
          bindIn(list, step.hasFilter ? way(step.filterNeg)
                                      : scalar(std::int64_t{0}));
          bindIn(list, head);
          bindOut(list, output);
          ops.push_back(list);
          continue;
        }
        const auto op = mint(OpcodeKind::Linked);
        subjectSlot(op);
        bindIn(op, dimConstant(step.dim));
        bindIn(op, step.neg ? cells_->minusOne : cells_->zero);
        // The canonical wing table makes Linked exactly four-in: the
        // follow operand is always bound even when false.
        bindIn(op, literalCell(follow));
        if (step.hasFilter) {
          bindIn(op, dimConstant(step.filterDim));
          bindIn(op, step.filterNeg ? cells_->minusOne : cells_->zero);
        }
        bindOut(op, output);
        ops.push_back(op);
        continue;
      }
      for (std::size_t j = 0; j < step.literals.size(); ++j) {
        const CellRef fresh = created[i][j];
        const auto create   = mint(OpcodeKind::New);
        subjectSlot(create);
        bindIn(create, dimConstant(step.dim));
        bindIn(create, step.neg ? cells_->minusOne : cells_->zero);
        bindIn(create, literalCell(true));
        bindOut(create, fresh);
        ops.push_back(create);
        // A bare % mints an unnamed cell; writing "" would leave empty-
        // string content instead of no content.
        if (!step.literals[j].empty()) {
          const auto write = mint(OpcodeKind::Value);
          bindIn(write, fresh);
          bindIn(write, cells_->zero);
          bindIn(write, cells_->minusOne);
          bindIn(write, literalCell(step.literals[j]));
          bindOut(write, temporary());
          ops.push_back(write);
        }
        // Several creations on one step are rank siblings off the subject;
        // a single creation hands itself to the next step as subject.
        if (step.literals.size() == 1) subject = fresh;
      }
    }

    if (path.steps.empty() || path.steps.back().create) {
      // No traversal step: the result is known at emit time, so the boxes
      // are linked under the head statically.
      std::vector<CellRef> elements;
      if (path.steps.empty()) {
        if (follow) {
          // cells"$v": copy the ref out of the binding box at run time.
          const auto box  = temporary();
          const auto read = mint(OpcodeKind::Value);
          bindIn(read, box);
          bindIn(read, cells_->zero);
          bindIn(read, cells_->minusOne);
          if (captureCells_.contains(*subject))
            bindInCapture(read, *subject);
          else
            bindIn(read, *subject);
          bindOut(read, temporary());
          ops.push_back(read);
          elements.push_back(box);
        } else {
          elements.push_back(reference(*subject));
        }
      } else {
        for (const CellRef cell : created.back())
          elements.push_back(reference(cell));
      }
      materialize(output, elements);
    }

    CellRef entry = continuation;
    for (std::size_t i = ops.size(); i-- > 0;) {
      spin(ops[i], jump(entry));
      entry = ops[i];
    }
    return ops.empty() ? jump(entry) : entry;
  }

  // The shared statement/fragment wrapper shape: produced=false entry
  // copy → [prologue] → ChoiceDepth read → Choice(fail-arm) → body →
  // Cut → produced=true → tail. `emitTail` supplies the tail op —
  // Halt for a statement, Return for a fragment body. `prologue` maps
  // the readDepth continuation to any op chain that must run first —
  // the fragment parameter resolves; identity for a statement. A body that
  // goes `stepwise` has the choice of each of its statements instead of one
  // for all, so a failure undoes its own statement alone.
  template <typename MakeTail, typename MakePrologue>
  CellRef emitWrapped(const Expr &expression, CellRef output, CellRef produced,
                      MakeTail &&emitTail, MakePrologue &&prologue,
                      const bool stepwise = false) {
    const auto falseValue = scalar(false);
    const auto trueValue  = scalar(true);
    const auto tail       = emitTail();
    const auto onFailure  = copy(produced, falseValue, tail);
    const auto attempt    = [&](const Expr &part, const CellRef target,
                             const CellRef next) {
      const auto depth  = scalar(std::int64_t{0});
      const auto choice = mint(OpcodeKind::Choice);
      bindIn(choice, onFailure);
      spin(choice, emit(part, target, cut(depth, next)));
      const auto readDepth = mint(OpcodeKind::ChoiceDepth);
      bindOut(readDepth, depth);
      spin(readDepth, choice);
      return readDepth;
    };
    auto body = copy(produced, trueValue, tail);
    if (stepwise && expression.kind == ExprKind::Block &&
        !expression.children.empty()) {
      const auto &parts = expression.children;
      for (std::size_t i = parts.size(); i-- > 0;)
        body = attempt(*parts[i], i + 1 == parts.size() ? output : temporary(),
                       body);
    } else {
      body = attempt(expression, output, body);
    }
    return copy(produced, falseValue, prologue(body));
  }

  CompiledStatement emitStatement(const Expr &expression, Scalar type) {
    cells_ = EmissionCells{scalar(std::int64_t{0}), scalar(std::int64_t{-1}),
                           temporary(), mint(OpcodeKind::Fail)};
    localCells_.reserve(localCount_);
    for (std::size_t i = 0; i < localCount_; ++i)
      localCells_.push_back(temporary());
    const auto output   = temporary();
    const auto produced = scalar(false);
    const auto entry    = emitWrapped(
        expression, output, produced, [&] { return mint(OpcodeKind::Halt); },
        [](CellRef next) { return next; });
    // A `run`/code"…" node's semantic type (Code<T>, the fragment's T)
    // beats the scalar arm's Cell — the callsite and the descriptor
    // report the same Type the checker computed (§5.4/:696's map).
    if (const auto rich = resultTypes_.find(&expression);
        rich != resultTypes_.end())
      return {entry, output, produced, rich->second};
    return {entry, output, produced, resultType(type)};
  }

  // §6.1's body emission: same wrapper as a statement but with a
  // #Return tail and the name-keyed #RESOLVE prologue that fills the
  // declared parameters' locals off the cursor's +d.vars channel (the
  // run callsite's #BIND ops land them there — the VM's one vars
  // channel, since a pushed frame holds only the return op). The
  // body's own output / produced cells double as the
  // descriptor-published result/produced cells — the descriptor's
  // "result"/"produced" fields point at them, so no epilogue copy is
  // needed.
  FragmentBody emitFragmentBody(const Expr &body, Scalar type,
                                const bool stepwise) {
    FragmentBody fragment;
    body_  = &fragment;
    cells_ = EmissionCells{scalar(std::int64_t{0}), scalar(std::int64_t{-1}),
                           temporary(), mint(OpcodeKind::Fail)};
    localCells_.reserve(localCount_);
    for (std::size_t i = 0; i < localCount_; ++i)
      localCells_.push_back(temporary());
    const auto output   = temporary();
    const auto produced = scalar(false);
    const auto entry    = emitWrapped(
        body, output, produced, [&] { return mint(OpcodeKind::Return); },
        [&](CellRef next) {
          // RESOLVE p0 → RESOLVE p1 → … → next, declaration order.
          for (std::size_t i = paramCount_; i-- > 0;)
            next = resolveOp(paramNames_[i], localCells_[i], next);
          return next;
        },
        stepwise);
    fragment.entry      = entry;
    fragment.result     = output;
    fragment.produced   = produced;
    const auto rich     = resultTypes_.find(&body);
    fragment.resultType = type == Scalar::List && rich != resultTypes_.end()
                              ? std::optional{rich->second}
                              : resultType(type);
    fragment.locals     = readAfterCalls(entry, {output, produced});
    body_               = nullptr;
    return fragment;
  }

  /// Whether an op of this kind may run code that is not in the graph it is in.
  static bool runsOtherCode(const OpcodeKind kind) {
    switch (kind) {
    case OpcodeKind::RunCall:
    case OpcodeKind::ApplyClosure:
    case OpcodeKind::LinkedCall:
    case OpcodeKind::LinkedCallEach:
    case OpcodeKind::LinkedValue:
    case OpcodeKind::Collect:
    case OpcodeKind::HostRequest:
    case OpcodeKind::Force:
    case OpcodeKind::ForceDeep:
    case OpcodeKind::UnifyLazy:
      return true;
    default:
      return false;
    }
  }

  /// This body's own cells that the graph from @p entry writes and reads after
  /// an op that may run it again, in the order they are first read, but for
  /// @p published, which the caller reads.
  std::vector<CellRef>
  readAfterCalls(const CellRef entry,
                 const std::set<CellRef> &published) const {
    const auto &arena   = core_.arena();
    const auto &dims    = core_.dims();
    const auto masterOf = [&](const CellRef cell) {
      return arena.cloneMaster(cell, dims.clone).value_or(cell);
    };
    const auto reachable = [&](std::vector<CellRef> pending) {
      std::vector<CellRef> out;
      std::unordered_set<CellRef> seen;
      while (!pending.empty()) {
        const auto op = pending.back();
        pending.pop_back();
        if (!vm_.getOpcodeKind(op) || !seen.insert(op).second) continue;
        out.push_back(op);
        if (const auto next =
                arena.linked(op, dims.spin, zigzag::DimVector::POS))
          pending.push_back(*next);
        std::ranges::copy(core_.inputsOf(op), std::back_inserter(pending));
      }
      return out;
    };
    std::unordered_set<CellRef> written;
    std::vector<CellRef> after;
    for (const auto op : reachable({entry})) {
      const auto kind   = *vm_.getOpcodeKind(op);
      const auto inputs = core_.inputsOf(op);
      std::ranges::for_each(core_.outputsOf(op), [&](const CellRef cell) {
        written.insert(masterOf(cell));
      });
      if (kind == OpcodeKind::Value && inputs.size() >= 4)
        written.insert(masterOf(inputs.front()));
      if (!runsOtherCode(kind)) continue;
      if (const auto next = arena.linked(op, dims.spin, zigzag::DimVector::POS))
        after.push_back(*next);
      std::ranges::copy(inputs, std::back_inserter(after));
    }
    std::vector<CellRef> out;
    std::unordered_set<CellRef> taken;
    const auto take = [&](const CellRef cell) {
      const auto master = masterOf(cell);
      if (written.contains(master) && own_.contains(master) &&
          !published.contains(master) && taken.insert(master).second)
        out.push_back(master);
    };
    for (const auto op : reachable(std::move(after)))
      for (const auto input : core_.inputsOf(op)) {
        take(input);
        // The rank a call reads its arguments from.
        for (auto cell = arena.linked(input, dims.grab, zigzag::DimVector::POS);
             cell;
             cell = arena.linked(*cell, dims.step, zigzag::DimVector::POS))
          take(*cell);
      }
    return out;
  }

  // §5.3's frame-local overlay for a nested code"…" literal — the
  // in-scope `let`/parameter names recorded at preflight (scopes_ is
  // popped before emit), joined to their frame cells. A cap$N capture
  // of a local resolves through it in compileFragment's env join; the
  // emitted capture slot then reads the caller's own slot cell at run
  // time (§5.3's shared-cell semantics — the value the caller wrote,
  // never a snapshot).
  CompilerBindings frameBindings(const Expr &literal) const {
    CompilerBindings frame;
    const auto snapshot = frameCaptures_.find(&literal);
    if (snapshot == frameCaptures_.end()) return frame;
    for (const auto &[name, local] : snapshot->second)
      if (const auto type = resultType(local.type))
        frame.emplace(name, CompilerBinding{localCells_.at(local.index), *type,
                                            /*stateSide=*/false});
    return frame;
  }

  // Mint or reuse the fragment object for a surviving code"…" literal
  // — compileFragment (fragment.cpp) owns the head/descriptor/record
  // emission and the per-literal cache on the context.
  CellRef emitFragmentObject(const Expr &expression) {
    const auto frame = frameBindings(expression);
    auto object      = xanadu::vagent::compileFragment(
        expression, *fragments_, *compiler_, &frame, ownerFields_);
    if (!object) refuse(expression, object.error().code, object.error().detail);
    return object->head;
  }

  // §6.2's `run` callsite on the caller's own cursor: evaluate each
  // argument left-to-right into a temp, #BIND each declared parameter
  // name to its argument value, #CALL the fragment's entry op, and —
  // the VM lands Return on the Call's +d.spin target — gate on the
  // descriptor-published produced flag, then copy the published result
  // out. Convention/name cells pair the callsite into +d.refs: the
  // Call operand slot carries a "call"-role name record whose referent
  // is the entry op; a head-valued convention cell carries the
  // "run"-role record whose referent is the head.
  CellRef emitRun(const Expr &expression, CellRef output,
                  CellRef continuation) {
    const auto &operandExpr = *expression.children[1];
    if (operandExpr.kind != ExprKind::Code)
      return emitRunDynamic(expression, operandExpr, output, continuation);
    const auto *record = fragmentRecord(operandExpr);
    const auto frame   = frameBindings(operandExpr);
    auto object        = xanadu::vagent::compileFragment(
        operandExpr, *fragments_, *compiler_, &frame, ownerFields_);
    if (!object) refuse(expression, object.error().code, object.error().detail);

    // The entry/result/produced cells live in the callee's own graph;
    // from this emission's perspective they are external referents.
    const auto producedCell = object->produced;
    const auto resultCell   = object->result;
    const auto entryOp      = object->entry;
    const auto head         = object->head;

    // Continuation the #CALL's frame lands on (the VM lands Return on
    // the Call's +d.spin target): produced? copy the published result
    // to this expression's output : fail.
    const auto afterCall = gate(
        producedCell, copy(output, resultCell, continuation), cells_->fail);

    const auto callOp = mint(OpcodeKind::Call);
    const auto label  = fragmentLabel(operandExpr);
    // The Call operand is the entry op cell itself, as Jump and Branch
    // targets are: export relocates it with the graph. The slot gets
    // the "call"-role name record; the head-valued
    // convention cell rides the Call op's +d.values edge and gets the
    // "run"-role record. Together they are the §6.2 callsite pair.
    bindInNamed(callOp, entryOp, label, "call", entryOp);
    const auto convention = namedRef(head, label, "run");
    link(callOp, core_.dims().values, false, convention);
    spin(callOp, afterCall);

    // #BIND pname argN in declaration order before the call — the
    // callee's #RESOLVE prologue reads them off the cursor's +d.vars
    // (the VM's one vars channel). Arguments evaluate left-to-right.
    const std::size_t arity = record->body.parameters.size();
    std::vector<CellRef> argTemps(arity);
    for (auto &temp : argTemps) temp = temporary();
    CellRef tail = callOp;
    for (std::size_t i = arity; i-- > 0;)
      tail = bindOp(record->body.parameters[i].name, argTemps[i], tail);
    if (arity != 0) {
      const auto &argsExpr = *expression.children[2];
      for (std::size_t i = arity; i-- > 0;)
        tail = emit(*argsExpr.children[i], argTemps[i], tail);
    }
    return tail;
  }

  // §6.2's dynamic arm — the operand is a Code value, a ref-box whose
  // int64 names a head, not a literal the emitter could pre-resolve.
  // CellOfInt turns that number into a reference to the head, the one
  // place the number is read; RunCall derefs the head's +d.entry at run,
  // descriptor-checks the staged rank's arity, binds each value by the
  // parameter's +d.name label, pushes the frame whose successor is
  // RunResume, and jumps; RunResume is the produced/result gate — §6.2's
  // post-Return half. Fail target and args rank are the cells themselves.
  CellRef emitRunDynamic(const Expr &expression, const Expr &operandExpr,
                         CellRef output, CellRef continuation) {
    const auto box  = temporary();
    const auto head = temporary();

    const auto runResume = mint(OpcodeKind::RunResume);
    bindIn(runResume, head);
    bindIn(runResume, cells_->fail);
    bindOut(runResume, output);
    spin(runResume, jump(continuation));

    const auto runCall = mint(OpcodeKind::RunCall);
    bindIn(runCall, head);
    bindIn(runCall,
           dimOperand(core_.findOrMintDimension("d.entry"), "d.entry"));
    bindIn(runCall, cells_->fail);
    spin(runCall, runResume);

    // Caller-staged arguments: evaluated left-to-right into temps and
    // ranked on +d.grab/+d.step — parameterCells' convention — so the
    // op walks the values beside the descriptor's parameter rank.
    std::vector<CellRef> argTemps;
    if (expression.children.size() == 3)
      for (std::size_t i = 0; i < expression.children[2]->children.size(); ++i)
        argTemps.push_back(temporary());
    const auto argsRank = own(core_.arena().makeCell());
    if (!argTemps.empty()) {
      link(argsRank, core_.dims().grab, false, argTemps.front());
      for (std::size_t i = 1; i < argTemps.size(); ++i)
        link(argTemps[i - 1], core_.dims().step, false, argTemps[i]);
    }
    bindIn(runCall, argsRank);

    CellRef tail = runCall;
    if (expression.children.size() == 3)
      for (std::size_t i = argTemps.size(); i-- > 0;)
        tail = emit(*expression.children[2]->children[i], argTemps[i], tail);
    const auto toHead = mint(OpcodeKind::CellOfInt);
    bindIn(toHead, box);
    bindOut(toHead, head);
    spin(toHead, tail);
    return emit(operandExpr, box, toHead);
  }

  // A member `def` callsite — the emit side of §6.2's RunCall/
  // RunResume machinery with a *compile-time* operand: the method's
  // head, which the member pre-pass minted before any body lowered, so
  // a caller lowered before its callee binds it all the same. RunCall
  // takes the head itself and follows no symbol; positional args stage
  // left-to-right on the same +d.grab/+d.step rank the dynamic arm uses.
  CellRef emitMemberCall(const Expr &expression, CellRef output,
                         CellRef continuation) {
    const auto &target = *calledMethod(expression);
    // A capacity's head is the one its cell refers to when the call runs.
    const bool installed = target.frame != zigzag::noCell;
    const auto head      = installed ? temporary() : target.head;

    const auto runResume = mint(OpcodeKind::RunResume);
    bindIn(runResume, head);
    bindIn(runResume, cells_->fail);
    // RunResume makes its output stand for the cell a Cell names, and a Cell
    // is a reference to one.
    if (types_.at(&expression) == Scalar::Cell) {
      const auto named = temporary();
      bindOut(runResume, named);
      spin(runResume, copy(output, named, continuation));
    } else {
      bindOut(runResume, output);
      spin(runResume, jump(continuation));
    }

    const auto runCall = mint(OpcodeKind::RunCall);
    bindIn(runCall, head);
    bindIn(runCall,
           dimOperand(core_.findOrMintDimension("d.entry"), "d.entry"));
    bindIn(runCall, cells_->fail);
    spin(runCall, runResume);

    std::vector<CellRef> argTemps;
    for (std::size_t i = 1; i < expression.children.size(); ++i)
      argTemps.push_back(temporary());
    const auto argsRank = own(core_.arena().makeCell());
    if (!argTemps.empty()) {
      link(argsRank, core_.dims().grab, false, argTemps.front());
      for (std::size_t i = 1; i < argTemps.size(); ++i)
        link(argTemps[i - 1], core_.dims().step, false, argTemps[i]);
    }
    bindIn(runCall, argsRank);

    // The def of a skill or a behavior takes the one it belongs to by the name
    // its prologue reads, last, so that no argument's call has the name.
    CellRef tail = runCall;
    if (installed) {
      const auto none  = temporary();
      const auto refer = mint(OpcodeKind::CellOfReference);
      bindIn(refer, target.head);
      bindOut(refer, head);
      spin(refer, bindOp("$owner", target.frame, runCall));
      tail = mint(OpcodeKind::IsAbsent);
      bindIn(tail, target.head);
      bindOut(tail, none);
      spin(tail, gate(none, cells_->fail, refer));
    } else if (target.owned)
      tail = bindOp("$owner", ownCell(expression), tail);
    for (std::size_t i = argTemps.size(); i-- > 0;)
      tail = emit(*expression.children[i + 1], argTemps[i], tail);
    return tail;
  }

  /// The cell this body's own `$owner` is in.
  CellRef ownCell(const Expr &expression) const {
    const auto at = std::ranges::find(paramNames_, "$owner");
    if (at == paramNames_.end())
      refuse(expression, DiagnosticCode::InvalidPosition,
             "a def of a skill or a behavior is called from inside it");
    return localCells_.at(static_cast<std::size_t>(at - paramNames_.begin()));
  }

  /// The def or capacity method @p expression calls, if it calls one.
  const MethodTarget *calledMethod(const Expr &expression) const {
    if (expression.kind != ExprKind::Call || !fragments_ ||
        !fragments_->methods)
      return nullptr;
    const auto found = fragments_->methods->find(calleeName(expression));
    return found == fragments_->methods->end() ? nullptr : &found->second;
  }

  // The import a bare callee names, when it is not one of the agent's own
  // `def`s (a member shadows an import, as the checker resolves it).
  const zigzag::vortex::abi::ImportTarget *
  importOf(std::string_view name) const {
    if (!fragments_ || !fragments_->imports) return nullptr;
    if (fragments_->methods && fragments_->methods->contains(name))
      return nullptr;
    const auto found = fragments_->imports->find(name);
    return found != fragments_->imports->end() ? &found->second : nullptr;
  }

  /// Whether argument @p i of a call of @p target, @p argument, is the name of
  /// an import where the target's signature takes a function.
  bool passesImport(const zigzag::vortex::abi::ImportTarget &target,
                    const std::size_t i, const Expr &argument) const {
    if (!target.signature || !takesFunction(*target.signature, i) ||
        argument.kind != ExprKind::Identifier ||
        importOf(argument.text) == nullptr ||
        bindings_.contains(argument.text) ||
        (ownerFields_ != nullptr && ownerFields_->contains(argument.text)))
      return false;
    return std::ranges::none_of(scopes_, [&](const auto &scope) {
      return scope.contains(argument.text);
    });
  }

  /// Puts a reference to the cell @p source names in @p output, as a Cell
  /// holds a value.
  CellRef emitReference(const CellRef source, const CellRef output,
                        const CellRef continuation) {
    const auto reference = temporary();
    const auto refer     = mint(OpcodeKind::MakeReference);
    bindIn(refer, source);
    bindOut(refer, reference);
    spin(refer, copy(output, reference, continuation));
    return refer;
  }

  /// Makes the function @p form, whose code this program now holds.
  CellRef emitClosure(const zigzag::vortex::abi::FunctionForm &form,
                      const CellRef output, const CellRef continuation) {
    if (recordOps_ && compiler_)
      for (const CellRef op : form.instructions) compiler_->recordProgramOp(op);
    if (form.holder)
      fragments_->linkSites->push_back(
          {.holder = *form.holder, .id = form.id, .key = form.key});
    const auto create = mint(OpcodeKind::CreateClosure);
    bindIn(create, form.descriptor);
    bindOut(create, output);
    spin(create, continuation);
    return create;
  }

  /// Puts the def or import @p name names, as a function of type @p type, in
  /// @p output.
  CellRef emitFunction(const Expr &name, const Type &type, const CellRef output,
                       const CellRef continuation) {
    if (importOf(name.text) != nullptr)
      return emitFunctionValue(name, publishedType(type), output, continuation);
    // The function's frame has the cells of every def it reaches, so it is
    // made once they are all emitted.
    const auto &target = fragments_->methods->at(name.text);
    if (target.owned || target.frame != zigzag::noCell ||
        !target.effectOf.empty())
      refuse(name, DiagnosticCode::InvalidPosition,
             std::format("'{}' belongs to a skill or a behavior, and only a "
                         "'def' of the agent can be passed as a function",
                         name.text));
    const auto create = mint(OpcodeKind::CreateClosure);
    bindOut(create, output);
    spin(create, continuation);
    auto &functions = fragments_ && fragments_->pendingFunctions
                          ? *fragments_->pendingFunctions
                          : ownFunctions_;
    // Code in a literal is not read before the calls that would hand over what
    // its functions change.
    if (!std::ranges::all_of(target.changes, [&](const std::string &field) {
          const auto holder = bindings_.find(field);
          return holder == bindings_.end() || !holder->second.stateSide ||
                 std::ranges::contains(fragments_->kept, field,
                                       &KeptField::name);
        }))
      refuse(name, DiagnosticCode::InvalidPosition,
             "'" + std::string(name.text) +
                 "' changes what the agent holds, and code\"…\" cannot pass "
                 "it on");
    functions.push_back({.name       = std::string{name.text},
                         .head       = target.head,
                         .parameters = target.parameters,
                         .result     = target.result,
                         .create     = create,
                         .kept       = fragments_->kept,
                         .loc        = name.loc});
    return create;
  }

  /// Puts the import @p name names, as a function of type @p type another
  /// language can call, in @p output.
  CellRef emitFunctionValue(const Expr &name,
                            const zigzag::vortex::abi::SignatureType &type,
                            const CellRef output, const CellRef continuation) {
    namespace abi      = zigzag::vortex::abi;
    const auto *target = importOf(name.text);
    abi::ImportedName imported{abi::keyName(target->key)};
    imported.local = std::string{name.text};
    auto made      = abi::importedFunction(core_, vm_,
                                           {.path       = target->path,
                                            .imported   = std::move(imported),
                                            .building   = true,
                                            .mode       = abi::AnswerMode::Collect,
                                            .cellForOne = false,
                                            .listForSeveral = false,
                                            .caller         = "this agent"},
                                           &type);
    if (!made) refuse(name, DiagnosticCode::TypeMismatch, made.error().message);
    return emitClosure(*made, output, continuation);
  }

  /// Every value of the stream @p answers as one list, in @p output.
  CellRef emitList(const Expr &call, const CellRef answers,
                   const CellRef output, const CellRef continuation) {
    if (!listFrame_) {
      auto made = zigzag::vortex::abi::listFrame(core_, vm_);
      if (!made)
        refuse(call, DiagnosticCode::InvalidDeclaration, made.error().message);
      if (recordOps_ && compiler_)
        for (const CellRef op : made->instructions)
          compiler_->recordProgramOp(op);
      listFrame_ = made->descriptor;
    }
    const auto gather = mint(OpcodeKind::InvokeFrame);
    bindIn(gather, *listFrame_);
    bindIn(gather, answers);
    bindOut(gather, output);
    spin(gather, continuation);
    return gather;
  }

  // -- What the defs passed as functions change (kept_values.hpp)

  [[nodiscard]] bool keepsFields() const {
    return fragments_ && !fragments_->kept.empty();
  }

  /// Hands the agent's fields over before a call out, then goes on to @p next.
  CellRef handOver(const CellRef next) {
    if (!keepsFields()) return next;
    const auto request = mint(OpcodeKind::HostRequest);
    bindIn(request, textCell(kKeepService));
    for (const auto &field : fragments_->kept) {
      bindIn(request, textCell(field.name));
      bindIn(request, field.cell);
    }
    spin(request, next);
    return request;
  }

  /// Gives the agent's fields the values that the functions a call out ran left
  /// in them, then goes on to @p next.
  CellRef takeBack(CellRef next) {
    if (!keepsFields()) return next;
    for (const auto &field : fragments_->kept) {
      const auto value   = temporary();
      const auto request = mint(OpcodeKind::HostRequest);
      bindIn(request, textCell(kKeptService));
      bindIn(request, textCell(field.name));
      bindOut(request, value);
      spin(request,
           force(value, field.cell, zigzag::vortex::lazyHeldResult, next));
      next = request;
    }
    return next;
  }

  /// Evaluates all of the answer in @p source of a call that may have run such
  /// a function, so that none is left to run after takeBack().
  CellRef forceWhole(const CellRef source, const CellRef target,
                     const std::int64_t mode, const CellRef next) {
    if (!keepsFields()) return force(source, target, mode, next);
    const auto op = mint(OpcodeKind::ForceDeep);
    bindIn(op, source);
    bindIn(op, scalar(mode));
    bindOut(op, target);
    spin(op, jump(next));
    return op;
  }

  /// The Collect of a call whose changes are undone: runs @p body, which ends
  /// in keepAnswer(), and goes on to @p after with the first @p limit answers,
  /// or all of them for 0, in the stream @p kept.
  CellRef collect(const CellRef kept, const std::int64_t limit,
                  const CellRef after, const CellRef body) {
    const auto op = mint(OpcodeKind::Collect);
    bindIn(op, after);
    bindIn(op, scalar(zigzag::vortex::kCollectTerms));
    bindIn(op, scalar(limit));
    bindOut(op, kept);
    spin(op, body);
    return op;
  }

  /// Keeps @p answer for the Collect around it and looks for the next one.
  CellRef keepAnswer(const CellRef answer) {
    const auto keep = mint(OpcodeKind::Keep);
    bindIn(keep, answer);
    spin(keep, jump(cells_->fail));
    return keep;
  }

  /// A condition's call of a `def` that calls out: what the code it calls
  /// changed is undone once it has answered.
  CellRef emitTestedMemberCall(const Expr &expression, const CellRef output,
                               const CellRef continuation) {
    const auto answer   = temporary();
    const auto kept     = temporary();
    const auto iterator = temporary();
    const auto item     = temporary();
    const auto present  = temporary();
    const auto type     = types_.at(&expression);
    const auto next     = mint(OpcodeKind::IteratorNext);
    bindIn(next, iterator);
    bindOut(next, item);
    bindOut(next, present);
    spin(next,
         gate(present,
              type == Scalar::List ? force(item, output, kHeld, continuation)
                                   : copy(output, item, continuation),
              cells_->fail));
    const auto begin = mint(OpcodeKind::StreamBegin);
    bindIn(begin, kept);
    bindOut(begin, iterator);
    spin(begin, next);
    return collect(kept, 1, begin,
                   emitMemberCall(expression, answer, keepAnswer(answer)));
  }

  /// A call of the function a local holds: a stream for each argument, and the
  /// first answer; none fails the body. A function of several answers gives
  /// the list of them.
  CellRef emitHeldCall(const Expr &expression, const CellRef output,
                       const CellRef continuation) {
    const auto &callee  = *expression.children.front();
    const auto argCount = expression.children.size() - 1;
    // Backwards from the continuation, as for an import.
    const auto function = temporary();
    const auto held     = temporary();
    const auto answer   = temporary();
    const auto answers  = temporary();
    const auto iterator = temporary();
    const auto item     = temporary();
    const auto present  = temporary();
    const auto context  = temporary();
    const auto type     = types_.at(&expression);
    // In a condition what the function changed is undone, so its answers are
    // kept out of a Collect.
    const bool tested = testedCalls_.contains(&expression);
    const auto onward = tested ? continuation : takeBack(continuation);
    const auto received =
        type == Scalar::Cell   ? emitReference(item, output, onward)
        : type == Scalar::List ? forceWhole(item, output, kHeld, onward)
                               : copy(output, item, onward);
    const bool several = severalCalls_.contains(&expression);
    const auto given   = tested ? temporary() : answers;
    const auto taken   = [&] {
      if (several) return emitList(expression, given, item, received);
      const auto next = mint(OpcodeKind::IteratorNext);
      bindIn(next, iterator);
      bindOut(next, item);
      bindOut(next, present);
      spin(next, gate(present, received, cells_->fail));
      const auto begin = mint(OpcodeKind::StreamBegin);
      bindIn(begin, given);
      bindOut(begin, iterator);
      spin(begin, next);
      return begin;
    }();
    // One reading of a cell and of a stream.
    const auto gather = mint(OpcodeKind::StreamAppend);
    bindIn(gather, answer);
    bindOut(gather, answers);
    spin(gather, tested ? keepAnswer(answers) : taken);

    std::vector<CellRef> argTemps;
    std::vector<CellRef> actuals;
    for (std::size_t i = 0; i < argCount; ++i) {
      argTemps.push_back(temporary());
      actuals.push_back(temporary());
    }
    const auto call = mint(OpcodeKind::ApplyClosure);
    bindIn(call, function);
    bindIn(call, scalar(static_cast<std::int64_t>(
                     zigzag::vortex::ClosureCallMode::Explicit)));
    bindIn(call, context);
    bindIn(call, scalar(static_cast<std::int64_t>(argCount)));
    for (const auto actual : actuals) {
      bindIn(call, textCell(""));
      bindIn(call, actual);
    }
    bindOut(call, answer);
    spin(call, gather);

    CellRef tail     = call;
    const auto clear = [&](const CellRef stream) {
      const auto op = mint(OpcodeKind::StreamClear);
      bindOut(op, stream);
      spin(op, tail);
      tail = op;
    };
    clear(answers);
    clear(context);
    for (std::size_t i = argCount; i-- > 0;) {
      const auto append = mint(OpcodeKind::StreamAppend);
      bindIn(append, argTemps[i]);
      bindOut(append, actuals[i]);
      spin(append, tail);
      tail = append;
      clear(actuals[i]);
    }
    if (tested) tail = collect(given, several ? 0 : 1, taken, tail);
    tail = handOver(tail);
    for (std::size_t i = argCount; i-- > 0;)
      tail = emitActual(*expression.children[i + 1], argTemps[i], tail);
    const auto named = mint(OpcodeKind::CellOfReference);
    bindIn(named, held);
    bindOut(named, function);
    spin(named, tail);
    return emit(callee, held, named);
  }

  /// Evaluates @p argument to the cell another language reads: the value, the
  /// whole of a list, or what a Cell names.
  CellRef emitActual(const Expr &argument, const CellRef target,
                     const CellRef continuation) {
    const auto type = types_.at(&argument);
    if (type != Scalar::List && type != Scalar::Cell)
      return emit(argument, target, continuation);
    const auto held = temporary();
    const auto op   = mint(type == Scalar::List ? OpcodeKind::ForceDeep
                                                : OpcodeKind::CellOfReference);
    bindIn(op, held);
    if (type == Scalar::List)
      bindIn(op, scalar(zigzag::vortex::lazyHeldOperand));
    bindOut(op, target);
    spin(op, continuation);
    return emit(argument, held, op);
  }

  [[nodiscard]] bool isImportedCall(const Expr &expression) const {
    return expression.kind == ExprKind::Call && !expression.children.empty() &&
           expression.children.front()->kind == ExprKind::Identifier &&
           expression.children.front()->text != "run" &&
           importOf(expression.children.front()->text) != nullptr;
  }

  // -- Lists another module gave (ext.lazy)

  // Evaluates the value in @p source to its outermost layer, on to @p next.
  // @p mode adds how the two cells hold a value (lazy_value.hpp).
  CellRef force(CellRef source, CellRef target, std::int64_t mode,
                CellRef next) {
    const auto op = mint(OpcodeKind::Force);
    bindIn(op, source);
    bindIn(op, scalar(mode));
    bindOut(op, target);
    spin(op, jump(next));
    return op;
  }
  // @p from's neighbor on +@p dim into @p target, then @p onSome, or
  // @p onNone where there is none.
  CellRef follow(CellRef from, zigzag::DimRef dim, std::string_view name,
                 CellRef target, CellRef onSome, CellRef onNone) {
    const auto there = temporary();
    const auto test  = mint(OpcodeKind::SameCell);
    bindIn(test, target);
    bindIn(test, target);
    bindOut(test, there);
    spin(test, gate(there, onSome, onNone));
    const auto op = mint(OpcodeKind::Link);
    bindIn(op, from);
    bindIn(op, dimOperand(dim, name));
    bindIn(op, scalar(std::int64_t{1}));
    bindOut(op, target);
    spin(op, jump(test));
    return op;
  }
  CellRef firstOf(CellRef list, CellRef target, CellRef onSome,
                  CellRef onNone) {
    return follow(list, core_.dims().grab, "d.grab", target, onSome, onNone);
  }

  /// The value @p expression is written as, if it is a literal.
  std::optional<CellValue> literalValue(const Expr &expression) const {
    const auto known = literals_.find(&expression);
    return known != literals_.end() ? std::optional{known->second}
                                    : literalNumber(expression);
  }
  bool allLiterals(const Expr &list) const {
    return std::ranges::all_of(list.children, [&](const auto &item) {
      return item->kind == ExprKind::List ? allLiterals(*item)
                                          : literalValue(*item).has_value();
    });
  }
  /// The term of a list of literals, which every run of the code reads.
  CellRef literalList(const Expr &expression) {
    auto &arena  = core_.arena();
    auto vlog    = core_.vlog();
    CellRef list = arena.makeCell("[]");
    for (const auto &item : std::views::reverse(expression.children)) {
      const auto element =
          item->kind == ExprKind::List
              ? literalList(*item)
              : zigzag::vortex::makeValueCell(arena, *literalValue(*item));
      list = vlog.makeTerm(".", {element, list});
    }
    return list;
  }

  /// `[a, b]`: each element, left to right, into a cell of its own, and one
  /// list of them, which @p output holds as a reference.
  CellRef emitListLiteral(const Expr &expression, const CellRef output,
                          const CellRef continuation) {
    using zigzag::vortex::lazyHeldOperand;
    using zigzag::vortex::lazyKeep;
    if (allLiterals(expression))
      return copy(output, reference(literalList(expression)), continuation);
    const auto elements = temporary();
    const auto list     = temporary();
    CellRef next        = emitList(expression, elements, list,
                                   force(list, output, kHeld, continuation));
    for (std::size_t i = expression.children.size(); i-- > 0;) {
      const auto held   = temporary();
      const auto own    = temporary();
      const auto append = mint(OpcodeKind::StreamAppend);
      bindIn(append, own);
      bindOut(append, elements);
      spin(append, next);
      next = emit(*expression.children[i], held,
                  force(held, own, lazyHeldOperand | lazyKeep, append));
    }
    const auto clear = mint(OpcodeKind::StreamClear);
    bindOut(clear, elements);
    spin(clear, next);
    return clear;
  }

  // The cell the rank of the [Cell] @p list hangs under: the one its name is
  // bound to, or @p held, where emitRank() writes a path's.
  CellRef rankHead(const Expr &list, const CellRef held) const {
    return list.kind == ExprKind::Identifier ? resolved(list) : held;
  }
  CellRef emitRank(const Expr &list, const CellRef held, const CellRef next) {
    return list.kind == ExprKind::Identifier ? jump(next)
                                             : emit(list, held, next);
  }

  // On from one element of a [Cell], in @p item, to the next: they are one rank
  // under the head, where a list of scalars is a term in its rest.
  CellRef nextCell(CellRef item, CellRef onSome, CellRef onNone) {
    return follow(item, core_.dims().step, "d.step", item, onSome, onNone);
  }

  // `xs[i]`, counted from 0: only the list's spine up to the element is
  // evaluated, and then the element. The expression fails past the end.
  /// What an identifier names outside the lazy body it stands in, as the key
  /// of the value captured for it.
  std::string captureKey(const Expr &identifier) const {
    if (ownerRefs_.contains(&identifier)) return "field " + identifier.text;
    if (const auto local = localReferences_.find(&identifier);
        local != localReferences_.end())
      return std::format("local {}", local->second);
    return std::format("cell {}", static_cast<std::int64_t>(
                                      externalReferences_.at(&identifier)));
  }

  /// The identifiers of @p expression that name something made before
  /// @p floor locals were: what a lazy body captures.
  void capturedNames(const Expr &expression, const std::size_t floor,
                     std::map<std::string, const Expr *> &names) const {
    if (expression.kind == ExprKind::Identifier &&
        !literals_.contains(&expression)) {
      const auto local = localReferences_.find(&expression);
      if (local == localReferences_.end()
              ? ownerRefs_.contains(&expression) ||
                    externalReferences_.contains(&expression)
              : local->second < floor)
        names.emplace(captureKey(expression), &expression);
    }
    for (const auto &child : expression.children)
      if (child) capturedNames(*child, floor, names);
  }

  /// `lazy e`: a closure over e and what its names hold now, and a value that
  /// runs it when it is first looked at (ext.lazy). @p output holds it as a
  /// reference.
  CellRef emitDelay(const Expr &expression, CellRef output,
                    CellRef continuation) {
    const auto &body = *expression.children.front();
    const auto frame = vm_.reserveFrameDescriptor();
    if (!frame)
      refuse(expression, DiagnosticCode::InvalidDeclaration,
             "lazy: " + frame.error().message);
    std::map<std::string, const Expr *> names;
    capturedNames(body, delayFloor_.at(&expression), names);

    PendingDelay made{.frame   = *frame,
                      .entry   = {},
                      .out     = temporary(),
                      .create  = mint(OpcodeKind::CreateClosure),
                      .open    = {},
                      .streams = {},
                      .ports   = {},
                      .loc     = expression.loc};

    // The body's value leaves the frame: a list as itself, anything else in a
    // cell of its own, since the frame takes this one back.
    const auto done = mint(OpcodeKind::ReturnFrame);
    core_.bindInput(done, *frame);
    const auto raw    = temporary();
    const auto looked = temporary();
    const auto leave =
        force(raw, looked, zigzag::vortex::lazyHeldOperand,
              force(looked, made.out, zigzag::vortex::lazyKeep, done));
    std::map<std::string, CellRef> held;
    for (const auto &[key, name] : names) held.emplace(key, temporary());
    const auto *const outer = std::exchange(delayNames_, &held);
    CellRef entry           = emit(body, raw, leave);
    delayNames_             = outer;
    for (const auto &[key, cell] : held) {
      made.ports.push_back(temporary());
      entry = force(made.ports.back(), cell,
                    zigzag::vortex::lazyHeldResult | zigzag::vortex::lazyKeep,
                    entry);
    }
    // The body writes the content of its cells, which a frame gives no cell to
    // write until this op has.
    made.open =
        force(cells_->zero, temporary(),
              zigzag::vortex::lazyHeldResult | zigzag::vortex::lazyKeep, entry);
    made.entry = made.open;

    // Here: each captured value into a cell of its own, then the closure and
    // the lazy value over it.
    const auto code = temporary();
    const auto lazy = temporary();
    const auto name = force(
        lazy, output, zigzag::vortex::lazyHeldResult | zigzag::vortex::lazyKeep,
        continuation);
    const auto delay = mint(OpcodeKind::Delay);
    bindIn(delay, code);
    bindOut(delay, lazy);
    spin(delay, name);
    bindOut(made.create, code);
    spin(made.create, delay);
    CellRef start = made.create;
    for (const auto &[key, identifier] : names) {
      const auto now    = temporary();
      const auto own    = temporary();
      const auto stream = temporary();
      made.streams.push_back(stream);
      const auto append = mint(OpcodeKind::StreamAppend);
      bindIn(append, own);
      bindOut(append, stream);
      spin(append, start);
      const auto clear = mint(OpcodeKind::StreamClear);
      bindOut(clear, stream);
      spin(clear, append);
      const auto keep = force(
          now, own, zigzag::vortex::lazyHeldOperand | zigzag::vortex::lazyKeep,
          clear);
      // A lazy name is captured as it is.
      const bool added = passed_.insert(identifier).second;
      start            = emitValue(*identifier, now, keep);
      if (added) passed_.erase(identifier);
    }
    delays().push_back(std::move(made));
    return start;
  }

  std::vector<PendingDelay> &delays() {
    return fragments_ && fragments_->pendingDelays ? *fragments_->pendingDelays
                                                   : ownDelays_;
  }

  /// Finishes the lazy bodies and the functions no program walk will.
  void finishOwnDelays() {
    if (!compiler_) return;
    if (auto made = compiler_->finishFunctions(ownFunctions_); !made)
      throw std::move(made.error());
    if (auto finished = compiler_->finishDelays(ownDelays_); !finished)
      throw std::move(finished.error());
  }

  CellRef emitIndex(const Expr &expression, CellRef output,
                    CellRef continuation) {
    using zigzag::vortex::lazyHeldOperand;
    using zigzag::vortex::lazyHeldResult;
    const auto held  = temporary();
    const auto index = temporary();
    const auto left  = temporary();
    if (types_.at(expression.children[0].get()) == Scalar::CellList) {
      const auto item  = temporary();
      const auto atEnd = temporary();
      const auto below = temporary();
      const auto fewer = temporary();
      const auto head  = mint(OpcodeKind::Nop);
      spin(head,
           arithmetic(
               OpcodeKind::Eq, left, cells_->zero, atEnd,
               gate(atEnd, copy(output, item, continuation),
                    arithmetic(OpcodeKind::Sub, left, scalar(std::int64_t{1}),
                               fewer,
                               copy(left, fewer,
                                    nextCell(item, head, cells_->fail))))));
      const auto &over = *expression.children[0];
      const auto start = arithmetic(
          OpcodeKind::Lt, index, cells_->zero, below,
          gate(below, cells_->fail,
               copy(left, index,
                    firstOf(rankHead(over, held), item, head, cells_->fail))));
      return emitRank(over, held, emit(*expression.children[1], index, start));
    }
    const auto list  = temporary();
    const auto item  = temporary();
    const auto rest  = temporary();
    const auto atEnd = temporary();
    const auto below = temporary();
    const auto fewer = temporary();
    const auto take =
        force(item, output, lazyHeldOperand | lazyHeldResult, continuation);
    const auto head   = mint(OpcodeKind::Nop);
    const auto onward = arithmetic(
        OpcodeKind::Sub, left, scalar(std::int64_t{1}), fewer,
        copy(left, fewer,
             follow(item, core_.dims().step, "d.step", rest,
                    force(rest, list, lazyHeldOperand, head), cells_->fail)));
    spin(head, firstOf(list, item,
                       arithmetic(OpcodeKind::Eq, left, cells_->zero, atEnd,
                                  gate(atEnd, take, onward)),
                       cells_->fail));
    const auto start = arithmetic(
        OpcodeKind::Lt, index, cells_->zero, below,
        gate(below, cells_->fail,
             copy(left, index, force(held, list, lazyHeldOperand, head))));
    return emit(*expression.children[0], held,
                emit(*expression.children[1], index, start));
  }

  // `while c do body`: what the body did in one round stands in the next, and a
  // body that fails fails the loop.
  CellRef emitWhile(const Expr &expression, CellRef output,
                    CellRef continuation) {
    const auto head   = mint(OpcodeKind::Nop);
    const auto depth  = scalar(std::int64_t{0});
    const auto choice = mint(OpcodeKind::Choice);
    bindIn(choice, copy(output, cells_->unit, continuation));
    spin(choice,
         emit(*expression.children[0], temporary(),
              cut(depth, bounded(*expression.children[1], temporary(), head))));
    const auto readDepth = mint(OpcodeKind::ChoiceDepth);
    bindOut(readDepth, depth);
    spin(readDepth, choice);
    spin(head, readDepth);
    return jump(head);
  }

  // `for x in e do body`: the body runs once per element, each time bounded,
  // so nothing backtracks into an earlier turn and what the body did stands.
  // An element, and the spine up to it, is evaluated when its turn comes.
  CellRef emitFor(const Expr &expression, CellRef output,
                  CellRef continuation) {
    using zigzag::vortex::lazyHeldOperand;
    using zigzag::vortex::lazyHeldResult;
    const auto &over   = *expression.children[0];
    const auto element = resolved(expression);
    const auto done    = copy(output, cells_->unit, continuation);
    const auto head    = mint(OpcodeKind::Nop);
    if (over.kind == ExprKind::Range) {
      const auto low  = temporary();
      const auto high = temporary();
      const auto at   = temporary();
      const auto next = temporary();
      const auto past = temporary();
      const auto last = temporary();
      // The step is taken only below the end, so a range up to the largest
      // Int ends.
      const auto onward = arithmetic(
          OpcodeKind::Eq, at, high, last,
          gate(last, done,
               arithmetic(OpcodeKind::Add, at, scalar(std::int64_t{1}), next,
                          copy(at, next, head))));
      spin(head, copy(element, at,
                      bounded(*expression.children[1], temporary(), onward)));
      return emit(*over.children[0], low,
                  emit(*over.children[1], high,
                       arithmetic(OpcodeKind::Lt, high, low, past,
                                  gate(past, done, copy(at, low, head)))));
    }
    const auto held = temporary();
    const auto item = temporary();
    if (types_.at(&over) == Scalar::CellList) {
      spin(head, copy(element, item,
                      bounded(*expression.children[1], temporary(),
                              nextCell(item, head, done))));
      return emitRank(over, held,
                      firstOf(rankHead(over, held), item, head, done));
    }
    const auto list = temporary();
    const auto rest = temporary();
    const auto onward =
        follow(item, core_.dims().step, "d.step", rest,
               force(rest, list, lazyHeldOperand, head), cells_->fail);
    spin(head,
         firstOf(list, item,
                 force(item, element, lazyHeldOperand | lazyHeldResult,
                       bounded(*expression.children[1], temporary(), onward)),
                 done));
    return emit(over, held, force(held, list, lazyHeldOperand, head));
  }

  // A call of a module import's export (OAF-23): a LinkedCall whose holder
  // agentModule links to the binding of the export under the module's
  // dependency, so the call reaches the callee's instance and obeys
  // revocation. Each actual is a cell, or a one-item stream where the port
  // takes a stream; a stream answer gives its first item, and an empty one
  // fails the body. The call is a LinkedCallEach, so a generator runs only
  // as far as its first answer, and the cut after it drops the rest. In a
  // condition that answer is kept out of a Collect limited to one, which
  // undoes whatever the callee changed.
  CellRef emitImportedCall(const Expr &expression, CellRef output,
                           CellRef continuation) {
    namespace abi       = zigzag::vortex::abi;
    const auto &callee  = *expression.children.front();
    const auto argCount = expression.children.size() - 1;
    // Only a predicate has several arities under one name, and a call of one
    // passes every argument, so the call's own count picks it.
    const auto &target = importOf(callee.text)->forArguments(argCount);
    const auto &link   = target.link;
    if (!fragments_->linkSites)
      refuse(expression, DiagnosticCode::InvalidDeclaration,
             "a call of the import '" + std::string(callee.text) +
                 "' needs the module build that links it");
    if (argCount < link.minFormals ||
        (!link.variadic && argCount > link.maxFormals))
      refuse(expression, DiagnosticCode::TypeMismatch,
             std::format("'{}' from '{}' takes {} arguments; the call passes "
                         "{}",
                         callee.text, target.path, link.maxFormals, argCount));
    std::vector<bool> cellPorts(argCount, false);
    bool streamAnswer = true;
    if (link.form == abi::CallForm::Frame) {
      const auto frame = vm_.frameDescriptor(link.descriptor);
      if (!frame)
        refuse(expression, DiagnosticCode::InvalidDeclaration,
               "'" + std::string(callee.text) + "': " + frame.error().message);
      for (std::size_t i = 0; i < argCount && i < frame->argumentPorts.size();
           ++i)
        cellPorts[i] =
            frame->argumentPorts[i].kind == zigzag::vortex::FramePortKind::Cell;
      streamAnswer = frame->resultPorts.empty() ||
                     frame->resultPorts.front().kind ==
                         zigzag::vortex::FramePortKind::Stream;
    }
    // A signed import's callee is a frame of this module, which holds the
    // link itself.
    const auto holder = target.local ? link.descriptor : temporary();
    if (!target.local)
      fragments_->linkSites->push_back(
          {.holder = holder, .id = target.id, .key = target.key});

    // Backwards from the continuation: the cut back to the depth before the
    // call, the answer, the call, the depth, the actuals' streams, then the
    // arguments left to right.
    const bool tested = testedCalls_.contains(&expression);
    const auto depth  = scalar(std::int64_t{0});
    const auto onward =
        tested ? continuation : cut(depth, takeBack(continuation));
    const auto answer = temporary();
    CellRef after{};
    // For a condition, the stream its answer is kept in and what reads it.
    std::optional<std::pair<CellRef, CellRef>> undone;
    // A callee that gives lazy values is asked for its answer as it is; where
    // the answer is a list and the call wants one value, for its elements one
    // at a time, of which the call takes the first.
    const bool lazy          = link.lazyAnswers;
    const bool whole         = types_.at(&expression) == Scalar::List;
    const bool takesFunction = std::ranges::any_of(
        expression.children | std::views::drop(1), [&](const auto &argument) {
          const auto found = resultTypes_.find(argument.get());
          return found != resultTypes_.end() && isFunctionType(found->second);
        });
    const auto received = [&](const CellRef value, const CellRef next) {
      const bool cell = types_.at(&expression) == Scalar::Cell;
      if (whole || (lazy && !cell))
        return takesFunction ? forceWhole(value, output, kHeld, next)
                             : force(value, output, kHeld, next);
      if (!cell) return copy(output, value, next);
      // A Cell holds a reference to the value, whatever it is.
      const auto evaluated = lazy ? temporary() : value;
      const auto reference = temporary();
      const auto refer     = mint(OpcodeKind::MakeReference);
      bindIn(refer, evaluated);
      bindOut(refer, reference);
      spin(refer, copy(output, reference, next));
      if (!lazy) return refer;
      return takesFunction ? forceWhole(value, evaluated,
                                        zigzag::vortex::lazyHeldOperand, refer)
                           : force(value, evaluated,
                                   zigzag::vortex::lazyHeldOperand, refer);
    };
    if (tested) {
      const auto kept     = temporary();
      const auto iterator = temporary();
      const auto item     = temporary();
      const auto present  = temporary();
      const bool holds =
          types_.at(&expression) == Scalar::Bool && link.predicate();
      const auto next = mint(OpcodeKind::IteratorNext);
      bindIn(next, iterator);
      bindOut(next, item);
      bindOut(next, present);
      spin(next, holds ? copy(output, present, onward)
                       : gate(present, received(item, onward), cells_->fail));
      const auto begin = mint(OpcodeKind::StreamBegin);
      bindIn(begin, kept);
      bindOut(begin, iterator);
      spin(begin, next);
      undone = {kept, begin};
      after  = keepAnswer(answer);
    } else if (!streamAnswer) {
      after = received(answer, onward);
    } else {
      const auto iterator = temporary();
      const auto item     = temporary();
      const auto present  = temporary();
      const auto take     = gate(present, received(item, onward), cells_->fail);
      const auto next     = mint(OpcodeKind::IteratorNext);
      bindIn(next, iterator);
      bindOut(next, item);
      bindOut(next, present);
      spin(next, take);
      after = mint(OpcodeKind::StreamBegin);
      bindIn(after, answer);
      bindOut(after, iterator);
      spin(after, next);
    }
    std::vector<CellRef> argTemps;
    std::vector<CellRef> actuals;
    for (std::size_t i = 0; i < argCount; ++i) {
      argTemps.push_back(temporary());
      actuals.push_back(cellPorts[i] ? argTemps.back() : temporary());
    }
    const auto call = mint(target.local ? OpcodeKind::InvokeFrame
                                        : OpcodeKind::LinkedCallEach);
    bindIn(call, holder);
    std::optional<CellRef> context;
    if (link.form == abi::CallForm::Frame) {
      for (const auto actual : actuals) bindIn(call, actual);
    } else {
      context = temporary();
      bindIn(call, scalar(static_cast<std::int64_t>(
                              zigzag::vortex::ClosureCallMode::Explicit) |
                          (!lazy   ? 0
                           : whole ? zigzag::vortex::callAnswerLazy
                                   : zigzag::vortex::callAnswerLazy |
                                         zigzag::vortex::callAnswerEach)));
      bindIn(call, *context);
      bindIn(call, scalar(static_cast<std::int64_t>(argCount)));
      for (const auto actual : actuals) {
        bindIn(call, textCell(""));
        bindIn(call, actual);
      }
    }
    bindOut(call, answer);
    spin(call, after);

    const auto readDepth = mint(OpcodeKind::ChoiceDepth);
    bindOut(readDepth, depth);
    spin(readDepth, call);

    // Each stream operand starts empty, and an actual's holds its value.
    CellRef tail     = readDepth;
    const auto clear = [&](const CellRef stream) {
      const auto op = mint(OpcodeKind::StreamClear);
      bindOut(op, stream);
      spin(op, tail);
      tail = op;
    };
    if (streamAnswer) clear(answer);
    if (context) clear(*context);
    // A lazy answer may keep an argument after the call, when the cell it was
    // evaluated into may hold another. A predicate keeps terms, so only one
    // passed unevaluated needs a cell of its own. A Cell names one already.
    const auto ownsCell = [&](const std::size_t i) {
      const Expr *const argument = expression.children[i + 1].get();
      if (cellPorts[i] || (link.predicate() && isOpenArgument(*argument)) ||
          passedImports_.contains(argument) ||
          types_.at(argument) == Scalar::Cell)
        return false;
      return lazy || (link.takesLazy(i) &&
                      (!link.predicate() || passed_.contains(argument)));
    };
    for (std::size_t i = argCount; i-- > 0;) {
      if (cellPorts[i]) continue;
      const auto kept   = ownsCell(i) ? temporary() : argTemps[i];
      const auto append = mint(OpcodeKind::StreamAppend);
      bindIn(append, kept);
      bindOut(append, actuals[i]);
      spin(append, tail);
      tail = append;
      if (kept != argTemps[i])
        tail = force(argTemps[i], kept,
                     zigzag::vortex::lazyHeldOperand | zigzag::vortex::lazyKeep,
                     tail);
      clear(actuals[i]);
    }
    if (undone) tail = collect(undone->first, 1, undone->second, tail);
    tail = handOver(tail);
    for (std::size_t i = argCount; i-- > 0;) {
      const auto &argument = *expression.children[i + 1];
      if (passedImports_.contains(&argument)) {
        tail = emitFunctionValue(argument, target.signature->parameters[i].type,
                                 argTemps[i], tail);
        continue;
      }
      if (!link.predicate() || !isOpenArgument(argument)) {
        // A list in a cell of its own goes on as it is.
        tail = ownsCell(i) ? emit(argument, argTemps[i], tail)
                           : emitActual(argument, argTemps[i], tail);
        continue;
      }
      const auto open = mint(OpcodeKind::MakeVar);
      bindOut(open, argTemps[i]);
      spin(open, tail);
      tail = open;
    }
    return tail;
  }

  // The callsite label for +d.refs name-records — the fragment's own
  // label (declared #label verbatim, else the deterministic position
  // key) so genesis re-resolves the head by name. Same string
  // fragment.cpp hangs on the head's +d.name.
  std::string fragmentLabel(const Expr &expression) {
    const auto *record = fragmentRecord(expression);
    return fragmentLabelOf(
        keyOf(expression),
        record ? record->body.label : std::optional<std::string>{},
        fragments_ ? fragments_->module : std::optional<std::string>{});
  }

  // bindIn with a name-record on the slot: used for the `run` Call
  // operand so genesis can re-resolve the callsite's entry referent.
  // `operand` is the cell the slot names (the ref-box); `referent` is
  // what the name-record's re-resolution stands for — the callee's
  // entry op.
  CellRef bindInNamed(CellRef op, CellRef operand, std::string name,
                      std::string role, CellRef referent) {
    const auto slot = own(zigzag::vortex::makeSlot(core_.arena(), operand));
    wing(op, slot, false);
    if (body_)
      body_->refs.push_back({slot,
                             std::move(name),
                             std::move(role),
                             classify(referent),
                             static_cast<std::int64_t>(referent),
                             {}});
    return slot;
  }

  VortexCore &core_;
  VortexVM &vm_;
  const CompilerBindings &bindings_;
  ScalarCompilerLimits limits_;
  struct Local {
    std::size_t index;
    Scalar type;
    // The richer checker Type when the initializer carried one —
    // `let c := code"…"` binds Cell here but `Code<T>` on the
    // resultTypes_ channel; `run(c)` reads T back off this slot.
    std::optional<Type> rich{};
    // The local holds a lazy value: a Lazy<T>, evaluated by its first reader.
    bool lazy{false};
    // The let's initializer expression — parameters carry none. The
    // closed-name overlay reads it to tell a manifest value (literal,
    // `static`, closed alias) from a runtime binding.
    const Expr *init{};
  };
  std::vector<std::map<std::string, Local, std::less<>>> scopes_;
  std::size_t localCount_{0};
  // `lazy e`: identifiers that name a lazy local; the expressions passed on
  // unevaluated; the locals declared before each `lazy`; and, while a lazy
  // body is emitted, the cells that hold what it captured.
  std::unordered_set<const Expr *> lazyReads_;
  // The identifiers that name a local bound to a cells path.
  std::unordered_set<const Expr *> pathLocals_;
  // The names of defs and imports that stand for the function, each with the
  // type it is made with; and the calls of a function a local holds.
  std::unordered_map<const Expr *, Type> functions_;
  std::unordered_set<const Expr *> heldCalls_;
  // Those of a function that gives several answers, and the frame that makes
  // a list of them.
  std::unordered_set<const Expr *> severalCalls_;
  std::optional<CellRef> listFrame_;
  std::optional<zigzag::vortex::ShapeFrames> shapeFrames_;
  // The arguments that are an import's name, passed on as the function it is.
  // Preflight says which: a block's locals, which may have the same name, are
  // out of scope when its code is emitted.
  std::unordered_set<const Expr *> passedImports_;
  std::unordered_set<const Expr *> passed_;
  std::unordered_map<const Expr *, std::size_t> delayFloor_;
  const std::map<std::string, CellRef> *delayNames_{nullptr};
  std::vector<PendingDelay> ownDelays_;
  std::vector<PendingFunction> ownFunctions_;
  std::vector<CellRef> localCells_;
  std::unordered_map<const Expr *, std::size_t> localReferences_;
  // §5.3's per-literal in-scope local snapshot — preflight's scopes_
  // is popped by emit, so each code"…" records its visible locals for
  // frameBindings to materialize into the env-join overlay.
  std::unordered_map<const Expr *, std::map<std::string, Local, std::less<>>>
      frameCaptures_;
  // Per-`static` in-scope local snapshot — same walk as frameCaptures_
  // (scopes_ is popped by emit); closedOverlay filters it to the
  // manifest-carrying entries at emit time.
  std::unordered_map<const Expr *, std::map<std::string, Local, std::less<>>>
      staticCaptures_;
  std::unordered_map<const Expr *, CellRef> externalReferences_;
  std::size_t nodeCount_{0};
  std::unordered_set<const Expr *> discarded_;
  std::unordered_map<const Expr *, Scalar> types_;
  // The imported calls that stand in a condition.
  std::unordered_set<const Expr *> testedCalls_;
  std::unordered_map<const Expr *, CellValue> literals_;
  std::unordered_map<const Expr *, CellsPath> paths_;
  std::unordered_map<const Expr *, CellRef> recordCells_;
  struct EmissionCells {
    CellRef zero;
    CellRef minusOne;
    CellRef unit;
    CellRef fail;
  };
  std::optional<EmissionCells> cells_;

  // ---- Fragment-emission state (§6.1) ---------------------------------
  const FragmentContext *fragments_{nullptr};
  Compiler *compiler_{nullptr};
  bool recordOps_{false};
  // Every cell this Emitter minted — the internal/external referent
  // discriminator (map membership) the recipe replay keys on.
  std::unordered_set<CellRef> own_;
  // The live bookkeeping accumulator while a fragment body emits; null
  // on a statement image — statements record no recipe.
  FragmentBody *body_{nullptr};
  // Declared-parameter bookkeeping: parameters are locals 0..n-1,
  // resolved by name in the prologue; `referencesParam` refuses a
  // `static` that reads one.
  std::size_t paramCount_{0};
  std::vector<std::string> paramNames_;
  // §5.8's owner-relative member fields — set on member fragment
  // compiles only. ownerIndex_ is the local slot `$owner` bound into;
  // ownerRefs_ marks the expressions binding() resolved owner-side.
  static constexpr std::size_t npos = std::numeric_limits<std::size_t>::max();
  const OwnerFields *ownerFields_{nullptr};
  std::size_t ownerIndex_{npos};
  // How many `lazy` bodies preflight is inside.
  int delayDepth_{0};
  std::unordered_set<const Expr *> ownerRefs_;
  // §5.3's owner-field captures — compileFragment's env join rewrites
  // a cap$N naming an owner field to the field name here, and the
  // Identifier arm's find hop reads capFieldRefs_ for that name (the
  // alias's own text is never a field).
  const std::map<std::string, std::string, std::less<>> *capFieldNames_{
      nullptr};
  std::unordered_map<const Expr *, std::string> capFieldRefs_;
  CellRef ownerCell() const { return localCells_.at(ownerIndex_); }
  // Binding cells referenced through cap$N aliases — operands on them
  // lower to capture slots (clone-rank members + ref-capture records),
  // never plain ref reads.
  std::unordered_set<CellRef> captureCells_;
  // dimension cells bound by dimOperand — the dim-name channel for the
  // ref-capture record's +d.name edge.
  std::unordered_map<CellRef, std::string> dimNames_;
  // Semantic (rich) result types for `run` and code"…" nodes — the
  // scalar arm keeps Cell while the descriptor and callsite types
  // carry Code<T>/T.
  std::unordered_map<const Expr *, Type> resultTypes_;
};

} // namespace

std::expected<CompiledStatement, Diagnostic>
Compiler::compileStatement(const Expr &statement,
                           const CompilerBindings &bindings, ResultUse use,
                           const FragmentContext *fragments) {
  noteEmissionStart();
  return Emitter(core_, vm_, bindings, limits_, fragments, this,
                 /*recordOps=*/true)
      .compile(statement, use);
}

std::expected<FragmentBody, Diagnostic>
Compiler::compileFragmentBody(const FragmentBodyRequest &request) {
  if (!request.body)
    return std::unexpected(
        Diagnostic{DiagnosticCode::InvalidDeclaration,
                   "compileFragmentBody called without a body",
                   {}});
  noteEmissionStart();
  static const CompilerBindings kEmptyBindings;
  Emitter emitter(core_, vm_,
                  request.bindings ? *request.bindings : kEmptyBindings,
                  limits_, request.fragments, this,
                  /*recordOps=*/true);
  return emitter.compileFragment(*request.body, request.parameters, request.use,
                                 request.ownerFields, request.capFieldNames,
                                 request.stepwise);
}

std::expected<Compiler::ReachedCells, std::string>
Compiler::reachedCells(const CellRef entry) {
  const auto &arena  = core_.arena();
  const auto &dims   = core_.dims();
  const auto entries = core_.findOrMintDimension("d.entry");
  ReachedCells out;
  std::vector<CellRef> pending{entry};
  std::unordered_set<CellRef> reached{entry};
  const auto reach = [&](const std::optional<CellRef> op) {
    if (op && vm_.getOpcodeKind(*op) && reached.insert(*op).second)
      pending.push_back(*op);
  };
  while (!pending.empty()) {
    const CellRef op = pending.back();
    pending.pop_back();
    const auto kind   = vm_.getOpcodeKind(op);
    const auto inputs = core_.inputsOf(op);
    // Inside a frame the VM refuses an op with nothing after it, a Fail and
    // a Return too, so each gets a successor that is never reached.
    if ((kind == OpcodeKind::Fail || kind == OpcodeKind::Return) &&
        !arena.linked(op, dims.spin, zigzag::DimVector::POS)) {
      const CellRef never = vm_.mintOpcode(OpcodeKind::Nop, "vagent.never");
      recordProgramOp(never);
      zigzag::expectWritten(
          core_.arena().link(op, dims.spin, zigzag::DimVector::POS, never));
    }
    std::ranges::copy(core_.outputsOf(op), std::back_inserter(out.written));
    if (kind == OpcodeKind::Value && inputs.size() == 4)
      out.opened.push_back(inputs.front());
    for (const CellRef cell : inputs) reach(cell);
    reach(arena.linked(op, dims.spin, zigzag::DimVector::POS));
    if (kind != OpcodeKind::RunCall || inputs.empty()) continue;
    std::optional<CellRef> at = inputs.front();
    for (int hops = 0; at && !vm_.getOpcodeKind(*at) && hops < 16; ++hops)
      at = arena.linked(*at, entries, zigzag::DimVector::POS);
    if (!at || !vm_.getOpcodeKind(*at))
      return std::unexpected("it runs code that is known only when it runs");
    reach(at);
  }
  std::ranges::sort(out.opened);
  const auto repeated = std::ranges::unique(out.opened);
  out.opened.erase(repeated.begin(), repeated.end());
  return out;
}

std::expected<void, Diagnostic>
Compiler::finishFunctions(std::vector<PendingFunction> &functions) {
  using zigzag::vortex::RoutineAssembler;
  const auto &dims   = core_.dims();
  const auto entries = core_.findOrMintDimension("d.entry");
  for (const auto &each : functions) {
    const auto refuse = [&](const std::string &why) {
      return std::unexpected(
          Diagnostic{DiagnosticCode::InvalidDeclaration,
                     "'" + each.name + "' as a function: " + why, each.loc});
    };
    std::optional<CellRef> entry = each.head;
    for (int hops = 0; entry && !vm_.getOpcodeKind(*entry) && hops < 16; ++hops)
      entry = core_.arena().linked(*entry, entries, zigzag::DimVector::POS);
    if (!entry || !vm_.getOpcodeKind(*entry))
      return refuse("it has no body here");
    const auto reached = reachedCells(*entry);
    if (!reached) return refuse(reached.error());
    const auto body = [&](RoutineAssembler &as, std::span<const CellRef>,
                          const std::span<const CellRef> arguments) {
      // The agent's fields are registers here, which are given their values
      // below: a frame writes no cell outside itself.
      std::unordered_set<CellRef> owned;
      std::vector<CellRef> opened = reached->opened;
      for (const auto &field : each.kept)
        if (!std::ranges::contains(opened, field.cell))
          opened.push_back(field.cell);
      for (const auto &cells : {reached->written, opened})
        for (const CellRef cell : cells)
          if (owned.insert(cell).second) as.own(cell);
      // The def writes the content of its cells, which a frame gives no cell
      // to write until this op has.
      as.op(OpcodeKind::Force,
            std::array{as.zero(), as.constant(zigzag::vortex::lazyHeldResult |
                                              zigzag::vortex::lazyKeep)},
            opened);
      // RunCall reads the arguments off a rank of cells linked before the run,
      // as for a call of the def in the agent.
      const CellRef rank = core_.arena().makeCell();
      CellRef last       = rank;
      for (std::size_t i = 0; i < arguments.size(); ++i) {
        const CellRef cell = as.local();
        zigzag::expectWritten(core_.arena().link(last,
                                                 i == 0 ? dims.grab : dims.step,
                                                 zigzag::DimVector::POS, cell));
        last = cell;
        if (heldByReference(each.parameters.at(i).type))
          as.op(OpcodeKind::MakeReference, {arguments[i]}, {cell});
        else
          as.copyRef(arguments[i], cell);
      }
      const CellRef kept = as.constant(kKeptService);
      std::vector<CellRef> fields{as.constant(kKeepService)};
      for (const auto &field : each.kept) {
        const CellRef name  = as.constant(field.name);
        const CellRef value = as.local();
        as.op(OpcodeKind::HostRequest, {kept, name}, {value});
        as.op(OpcodeKind::Force,
              {value, as.constant(zigzag::vortex::lazyHeldResult)},
              {field.cell});
        fields.push_back(name);
        fields.push_back(field.cell);
      }
      const CellRef result  = as.local();
      const auto unproduced = as.label();
      const auto produced   = as.label();
      as.op(OpcodeKind::RunCall, {each.head, entries, unproduced.op, rank});
      as.op(OpcodeKind::RunResume, {each.head, unproduced.op}, {result});
      as.jump(produced).placeLabel(unproduced);
      as.op(OpcodeKind::Fail, {});
      as.placeLabel(produced);
      if (!each.kept.empty()) as.op(OpcodeKind::HostRequest, fields, {});
      const CellRef answer = as.local();
      // RunResume makes its output stand for the cell a Cell names.
      if (heldByReference(each.result))
        as.copyRef(result, answer);
      else
        as.op(OpcodeKind::BoxScalar, {result}, {answer});
      return answer;
    };
    const auto made = zigzag::vortex::abi::solutionFunction(
        core_, vm_, each.name, 0, each.parameters.size(), body);
    if (!made) return refuse(made.error().message);
    for (const CellRef op : made->instructions) recordProgramOp(op);
    core_.bindInput(each.create, made->descriptor);
  }
  functions.clear();
  return {};
}

std::expected<void, Diagnostic>
Compiler::finishDelays(std::vector<PendingDelay> &delays) {
  using zigzag::vortex::ClosureInputSource;
  using zigzag::vortex::FramePort;
  using zigzag::vortex::FramePortKind;
  for (const auto &delay : delays) {
    const auto refuse = [&](std::string why) {
      return std::unexpected(Diagnostic{DiagnosticCode::InvalidDeclaration,
                                        "lazy: " + std::move(why), delay.loc});
    };
    std::vector<CellRef> locals = delay.ports;
    std::unordered_set<CellRef> known{locals.begin(), locals.end()};
    const auto writes = [&](const CellRef cell) {
      if (known.insert(cell).second) locals.push_back(cell);
    };
    writes(delay.out);
    const auto reached = reachedCells(delay.entry);
    if (!reached) return refuse(reached.error());
    std::ranges::for_each(reached->written, writes);
    for (const CellRef cell : reached->opened) {
      writes(cell);
      core_.bindOutput(delay.open, cell);
    }
    zigzag::vortex::FrameDescriptorSpec frame{
        .entry         = delay.entry,
        .locals        = std::move(locals),
        .argumentPorts = {},
        .resultPorts   = {FramePort{delay.out, FramePortKind::Cell}}};
    zigzag::vortex::ClosureDescriptorSpec code{.frameDescriptor = delay.frame,
                                               .captureStreamCount =
                                                   delay.ports.size(),
                                               .maxFormalCount = 0};
    for (std::size_t index = 0; index < delay.ports.size(); ++index) {
      frame.argumentPorts.emplace_back(delay.ports[index], FramePortKind::Cell);
      code.frameInputs.push_back(
          {.source = ClosureInputSource::Capture, .index = index});
    }
    if (const auto done = vm_.finalizeFrameDescriptor(delay.frame, frame);
        !done)
      return refuse(done.error().message);
    const auto closure = vm_.makeClosureDescriptor(code);
    if (!closure) return refuse(closure.error().message);
    core_.bindInput(delay.create, *closure);
    for (const CellRef stream : delay.streams)
      core_.bindInput(delay.create, stream);
  }
  delays.clear();
  return {};
}

std::expected<void, std::vector<Diagnostic>>
Compiler::drainStatics(FragmentContext &context) {
  if (!context.pendingStatics) return {};
  // The sink detaches before evals run: a `static` inside an operand
  // evaluates eagerly at its own emit — the enclosing run needs the
  // folded cell before it starts — so nothing appends mid-drain.
  auto pending           = std::move(*context.pendingStatics);
  context.pendingStatics = nullptr;
  std::vector<Diagnostic> errors;
  // A `let x := static(…)` chains records: the dependent operand binds
  // `x` through the init's `Static` node, whose own record must fold
  // first. Records are keyed on their expression so resolution orders
  // by dependency, not by the continuation-ordered emission sequence.
  std::unordered_map<const Expr *, std::size_t> indexOf;
  for (std::size_t i = 0; i < pending.size(); ++i)
    indexOf.emplace(pending[i].expr, i);
  std::vector<std::optional<CellValue>> folded(pending.size());
  std::vector<bool> draining(pending.size(), false);
  const auto manifest = [&](const CellValue &value) {
    return zigzag::vortex::makeValueCell(core_.arena(), value);
  };
  const auto drain = [&](this auto &&self, std::size_t i) -> void {
    if (folded[i] || draining[i]) return;
    draining[i]        = true; // before resolving — guards init cycles
    const auto &record = pending[i];
    CompilerBindings bindings =
        context.bindings ? *context.bindings : CompilerBindings{};
    for (const auto &entry : record.closed) {
      std::optional<CellValue> cell;
      if (const auto *value =
              std::get_if<zigzag::vortex::CellValue>(&entry.manifest)) {
        cell = *value;
      } else {
        const auto *init = std::get<const Expr *>(entry.manifest);
        if (const auto dep = indexOf.find(init); dep != indexOf.end()) {
          self(dep->second);
          cell = folded[dep->second];
        }
        // The init has no pending record when its eval refused — the
        // binding then just omits the name and this operand's own
        // failure lands on its entry.name reference.
      }
      if (cell)
        bindings[entry.name] = CompilerBinding{manifest(*cell), entry.type,
                                               /*stateSide=*/false};
    }
    Emitter host(core_, vm_, bindings, limits_, &context, this, false);
    // `type` is the checked literal scalar; a non-scalar (an
    // unannotated `var`'s `<any>` seed) carries no contract, so the
    // eval accepts whichever literal-expressible arm it produces.
    auto value = host.evalStatic(*record.expr, scalarType(record.type),
                                 bindings, record.methods);
    if (!value) {
      errors.push_back(value.error());
      return;
    }
    // The placeholder's content restates in place — the op's operand
    // slot and the var record's +d.values edge already name the cell.
    if (!core_.writeValue(record.target, 0, std::nullopt, *value)) {
      errors.push_back(Diagnostic{DiagnosticCode::InvalidDeclaration,
                                  "'static' placeholder cell could not "
                                  "be written",
                                  record.expr->loc});
      return;
    }
    folded[i] = *value;
  };
  for (std::size_t i = 0; i < pending.size(); ++i) drain(i);
  if (!errors.empty()) return std::unexpected(std::move(errors));
  return {};
}

} // namespace xanadu::vagent
