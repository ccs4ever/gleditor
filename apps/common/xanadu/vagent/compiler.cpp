#include "common/xanadu/vagent/compiler.hpp"

#include "common/xanadu/foreign_op_handle.hpp"
#include "common/xanadu/microversion.hpp"
#include "common/xanadu/vagent/bootstrap.hpp"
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
  Unit,
  Cell,
  CellList,
  // Track 4C/4E's richer value kinds. They are not arithmetic operands —
  // each maps to a `Type` on the resultTypes_ channel and lowers through
  // the module host-call form or a materialized graph shape, never through
  // the scalar opcode arms.
  // Absent is the `none` literal: only a place that may be empty takes
  // it, and reading that place while it holds it fails.
  Absent,
  Map,
  Tuple,
  List,
  MicroVersion,
  Range,
  Any,
  Bottom
};

bool isLazy(const Type &type) {
  return type.name == "Lazy" && type.arguments.size() == 1;
}

/// How a cell holds a value that may be lazy: as its content.
constexpr std::int64_t kHeld =
    zigzag::vortex::lazyHeldOperand | zigzag::vortex::lazyHeldResult;

std::string canonicalMicroVersion(const std::string &literal) {
  std::string_view bare = literal;
  bare.remove_prefix(1);
  if (bare == "HEAD" || bare == "head") return literal;
  try {
    return MicroversionId::parse(bare).str();
  } catch (...) {
    return literal;
  }
}

// The type of what a place holds: a place that may be empty holds its
// element type, or nothing.
Type placeValue(const Type &type) {
  return isEmptiable(type) ? type.arguments.front() : type;
}

std::optional<Scalar> scalarType(const Type &type) {
  if (type.name == "List" && type.arguments.size() == 1 &&
      type.arguments.front() == Type{"Cell", {}})
    return Scalar::CellList;
  // A lazy value is a value of its type to whatever looks at it.
  if (isLazy(type)) return scalarType(type.arguments.front());
  // A function is held as a Cell holds any other language's value.
  if (isFunctionType(type)) return Scalar::Cell;
  if (!type.arguments.empty()) {
    // Parameterized rich types carry their arguments on resultTypes_;
    // the Scalar arm only needs the constructor to route emission.
    if (type.name == "Map" && type.arguments.size() == 2) return Scalar::Map;
    if (type.name == "Tuple") return Scalar::Tuple;
    if (type.name == "List" && type.arguments.size() == 1) return Scalar::List;
    // A Code<T> value is a head-valued ref-box, so a binding of that type
    // (a spine `let` over register, say) lowers as the Cell it boxes; the
    // T rides resultTypes_ for a `run` of it.
    if (type.name == "Code" && type.arguments.size() == 1) return Scalar::Cell;
    return std::nullopt;
  }
  if (type.name == "Int") return Scalar::Int;
  if (type.name == "Float") return Scalar::Float;
  if (type.name == "Str") return Scalar::Str;
  if (type.name == "()") return Scalar::Unit;
  if (type.name == "Cell") return Scalar::Cell;
  if (type.name == "MicroVersion") return Scalar::MicroVersion;
  if (type.name == "<range>") return Scalar::Range;
  if (type.name == "<any>") return Scalar::Any;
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

/// The scalar type of a list's element. A list that is always empty, or one
/// whose element has no scalar type of its own, holds Any: any use of an
/// element agrees with it.
Scalar elementType(const Type &element) {
  return scalarType(element).value_or(Scalar::Any);
}

/// The scalar type of a place that outlives the call: a field or a binding.
std::optional<Scalar> storedType(const Type &type) {
  return isFunctionType(type) ? std::nullopt : scalarType(type);
}

std::optional<Type> resultType(Scalar type) {
  switch (type) {
  case Scalar::Int:
    return Type{"Int", {}};
  case Scalar::Float:
    return Type{"Float", {}};
  case Scalar::Str:
    return Type{"Str", {}};
  case Scalar::Unit:
    return Type{"()", {}};
  case Scalar::Cell:
    return Type{"Cell", {}};
  case Scalar::CellList:
    return Type{"List", {Type{"Cell", {}}}};
  case Scalar::Absent:
    return Type{"none", {}};
  case Scalar::Map:
    return Type{"Map", {Type{"<any>", {}}, Type{"<any>", {}}}};
  case Scalar::Tuple:
    return Type{"Tuple", {}};
  case Scalar::List:
    return Type{"List", {Type{"<any>", {}}}};
  case Scalar::MicroVersion:
    return Type{"MicroVersion", {}};
  case Scalar::Range:
    return Type{"<range>", {}};
  case Scalar::Any:
    return Type{"<any>", {}};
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
      const bool stepwise = false, const SpineFrame *spine = nullptr) {
    try {
      if (&vm_.core() != &core_)
        refuse(body, DiagnosticCode::InvalidDeclaration,
               "compiler core and VM do not share an arena");
      spine_            = spine;
      spineExportArmed_ = spine && spine->exportLets && spine->bindings &&
                          body.kind == ExprKind::Block;
      // Spine-let cells are foreign to this segment's temporary() stream —
      // register them so spillSet still saves/restores them across RunCall.
      if (spine && spine->bindings)
        for (const auto &[name, binding] : *spine->bindings)
          temps_.push_back(binding.cell);
      scopes_.emplace_back();
      // The body Block pushes exactly one scope over the params scope, so
      // its direct `let` children bind while scopes_.size() is this depth
      // — nested/branch lets sit deeper and stay segment-private.
      spineExportDepth_ = scopes_.size() + 1;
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
        if (!parameter.nameInCode().empty())
          scopes_.back().emplace(parameter.nameInCode(), std::move(local));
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
                      std::holds_alternative<std::string>(*value))
                   : (*expected == Scalar::Int &&
                      std::holds_alternative<std::int64_t>(*value)) ||
                         (*expected == Scalar::Float &&
                          std::holds_alternative<double>(*value)) ||
                         (*expected == Scalar::Str &&
                          std::holds_alternative<std::string>(*value)) ||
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

  static bool isBuiltinCall(std::string_view name) {
    static const std::unordered_set<std::string_view> kBuiltins{
        "str_len",    "byte_at",     "str_slice",   "int_to_str", "str_to_int",
        "abs",        "min",         "max",         "clamp",      "trim",
        "to_lower",   "to_upper",    "head_of",     "make_cell",  "program",
        "agent_cell", "boot_writer", "boot_linker", "tab",        "move",
        "match",      "many",        "upto",        "any",        "find",
        "pos",        "subject",
    };
    return kBuiltins.contains(name);
  }

  // Track 4C/4E's module-call table: a `std:<module>.<export>` callee
  // lowers to the `#`-dispatch Nop VortexStdLib::serviceHostOp services.
  // `label` is the op text; `result` the semantic Type the callsite reports;
  // `arity` the fixed argument count (-1 = variadic, refused for now).
  struct ModuleCall {
    std::string_view label;
    Type result;
    int arity;
  };
  // The host ABI still answers some probes with a truth word (`has`,
  // `is_ancestor_of`, `link`, …) or an empty-or-value term (`get`,
  // `parent`, `follow`, …); the tables below name those answers "Bool"
  // and "Opt<T>". The language has neither: a truth probe succeeds with
  // () or fails, and an empty-or-value probe yields the value or fails.
  enum class HostAnswer { Plain, Truth, Maybe };
  static HostAnswer hostAnswer(const Type &abi) {
    if (abi.name == "Bool" && abi.arguments.empty()) return HostAnswer::Truth;
    if (abi.name == "Opt" && abi.arguments.size() == 1)
      return HostAnswer::Maybe;
    return HostAnswer::Plain;
  }
  static Type surfaceType(const Type &abi) {
    switch (hostAnswer(abi)) {
    case HostAnswer::Truth:
      return Type{"()", {}};
    case HostAnswer::Maybe:
      return abi.arguments.front();
    case HostAnswer::Plain:
      break;
    }
    return abi;
  }
  // The host ops that only read: they may stand in a condition.
  static bool readsOnly(std::string_view label) {
    static const std::unordered_set<std::string_view> kReads{
        "#MAP_GET",
        "#MAP_HAS",
        "#MAP_KEYS",
        "#MAP_LEN",
        "#ZZ_TEXT_OF",
        "#ZZ_FOLLOW",
        "#ZZ_INT_OF",
        "#ZZ_STEP",
        "#HYPER_LCA",
        "#HYPER_PATH",
        "#HYPER_IS_ANCESTOR_OF",
        "#HYPER_DEPTH",
        "#HYPER_JUMP_ANCESTOR",
        "#HYPER_PARENT",
        "#HYPER_NEXT",
        "#HYPER_CHILDREN",
        "#HYPER_TO_STR",
        "#HYPER_BRANCH_LETTERS",
    };
    return kReads.contains(label);
  }
  static const ModuleCall *moduleCall(std::string_view module,
                                      std::string_view symbol) {
    static const std::unordered_map<std::string, ModuleCall> kCalls{
        // std:map — the P37/P39 tree map. get→Opt<V>, set mutates and
        // returns the root, has/keys/len are the read probes.
        {"std:map/create",
         {"#MAP_CREATE", Type{"Map", {Type{"<any>", {}}, Type{"<any>", {}}}},
          0}},
        {"std:map/get", {"#MAP_GET", Type{"Opt", {Type{"<any>", {}}}}, 2}},
        {"std:map/set",
         {"#MAP_SET", Type{"Map", {Type{"<any>", {}}, Type{"<any>", {}}}}, 3}},
        {"std:map/has", {"#MAP_HAS", Type{"Bool", {}}, 2}},
        {"std:map/keys", {"#MAP_KEYS", Type{"List", {Type{"<any>", {}}}}, 1}},
        {"std:map/len", {"#MAP_LEN", Type{"Int", {}}, 1}},
        // std:zigzag — the cell-space primitives.
        {"std:zigzag/make_cell", {"#ZZ_MAKE_CELL", Type{"Cell", {}}, 1}},
        {"std:zigzag/text_of", {"#ZZ_TEXT_OF", Type{"Str", {}}, 1}},
        {"std:zigzag/set_text", {"#ZZ_SET_TEXT", Type{"()", {}}, 2}},
        {"std:zigzag/set_value", {"#ZZ_SET_VALUE", Type{"()", {}}, 2}},
        {"std:zigzag/resolve_dim", {"#ZZ_RESOLVE_DIM", Type{"Cell", {}}, 1}},
        {"std:zigzag/promote",
         {"#ZZ_PROMOTE", Type{"Opt", {Type{"MicroVersion", {}}}}, 2}},
        {"std:zigzag/follow",
         {"#ZZ_FOLLOW", Type{"Opt", {Type{"Cell", {}}}}, 2}},
        {"std:zigzag/set_link", {"#ZZ_SET_LINK", Type{"Bool", {}}, 3}},
        {"std:zigzag/int_of",
         {"#ZZ_INT_OF", Type{"Opt", {Type{"Int", {}}}}, 1}},
        {"std:zigzag/step", {"#ZZ_STEP", Type{"Cell", {}}, 2}},
        {"std:zigzag/insert", {"#ZZ_INSERT", Type{"Cell", {}}, 3}},
        {"std:zigzag/unlink", {"#ZZ_UNLINK", Type{"Bool", {}}, 3}},
        {"std:zigzag/link", {"#ZZ_LINK", Type{"Bool", {}}, 3}},
        {"std:zigzag/delete", {"#ZZ_DELETE", Type{"Bool", {}}, 1}},
        {"std:zigzag/clone_chain", {"#ZZ_CLONE_CHAIN", Type{"Cell", {}}, 1}},
        {"std:zigzag/duplicate", {"#ZZ_DUPLICATE", Type{"Cell", {}}, 1}},
        // std:hypertime — the MicroVersion algebra (Track 4E).
        {"std:hypertime/lca", {"#HYPER_LCA", Type{"MicroVersion", {}}, 2}},
        {"std:hypertime/path",
         {"#HYPER_PATH", Type{"List", {Type{"MicroVersion", {}}}}, 2}},
        {"std:hypertime/is_ancestor_of",
         {"#HYPER_IS_ANCESTOR_OF", Type{"Bool", {}}, 2}},
        {"std:hypertime/depth", {"#HYPER_DEPTH", Type{"Int", {}}, 1}},
        {"std:hypertime/jump_ancestor",
         {"#HYPER_JUMP_ANCESTOR", Type{"Opt", {Type{"MicroVersion", {}}}}, 2}},
        {"std:hypertime/parent",
         {"#HYPER_PARENT", Type{"Opt", {Type{"MicroVersion", {}}}}, 1}},
        {"std:hypertime/next",
         {"#HYPER_NEXT", Type{"Opt", {Type{"MicroVersion", {}}}}, 1}},
        {"std:hypertime/children",
         {"#HYPER_CHILDREN", Type{"List", {Type{"MicroVersion", {}}}}, 1}},
        {"std:hypertime/branch",
         {"#HYPER_BRANCH", Type{"MicroVersion", {}}, 3}},
        {"std:hypertime/branch_letters",
         {"#HYPER_BRANCH_LETTERS", Type{"Str", {}}, 1}},
        {"std:hypertime/latest",
         {"#HYPER_LATEST", Type{"MicroVersion", {}}, 1}},
        {"std:hypertime/head", {"#HYPER_HEAD", Type{"MicroVersion", {}}, 1}},
        {"std:hypertime/heads",
         {"#HYPER_HEADS", Type{"List", {Type{"MicroVersion", {}}}}, 0}},
        {"std:hypertime/repoint_head",
         {"#HYPER_REPOINT_HEAD", Type{"()", {}}, 2}},
        {"std:hypertime/to_str", {"#HYPER_TO_STR", Type{"Str", {}}, 1}},
        {"std:hypertime/parse", {"#HYPER_PARSE", Type{"MicroVersion", {}}, 1}},
    };
    const auto key = std::string(module) + "/" + std::string(symbol);
    const auto it  = kCalls.find(key);
    return it != kCalls.end() ? &it->second : nullptr;
  }
  // A `std:<module>.<export>` callee is a Field whose base is a
  // module-qualified Identifier (text contains ':') — or an import
  // alias the context's moduleAliases map resolves to one (`zz` →
  // `std:zigzag` for `import std:zigzag as zz`). Without the alias arm
  // a qualified call through `as` type-checks but lowers to emitRun,
  // never reaching its `#` host op. Returns the split when the callee
  // has that shape.
  bool moduleCallee(const Expr &callee, std::string &module,
                    std::string &symbol) const {
    if (callee.kind != ExprKind::Field || callee.children.empty()) return false;
    const auto &base = *callee.children.front();
    if (base.kind != ExprKind::Identifier) return false;
    std::string qualifier = base.text;
    if (qualifier.find(':') == std::string::npos) {
      if (!fragments_ || !fragments_->moduleAliases) return false;
      const auto alias = fragments_->moduleAliases->find(qualifier);
      if (alias == fragments_->moduleAliases->end()) return false;
      qualifier = alias->second;
    }
    module = qualifier;
    symbol = callee.text;
    return true;
  }
  // The import form brings exports in unqualified — `import std:map
  // (has, keys)` then `has(m, k)`. A bare Identifier callee naming a
  // stdlib export lowers to the same host-call form, checked only after
  // builtins and member `def`s so a user definition always wins. Names
  // that are already builtins (make_cell, head_of, …) stay builtins.
  static const ModuleCall *bareStdlibCall(std::string_view name) {
    static const std::unordered_map<std::string_view, ModuleCall> kBare{
        {"get", {"#MAP_GET", Type{"Opt", {Type{"<any>", {}}}}, 2}},
        {"set",
         {"#MAP_SET", Type{"Map", {Type{"<any>", {}}, Type{"<any>", {}}}}, 3}},
        {"has", {"#MAP_HAS", Type{"Bool", {}}, 2}},
        {"keys", {"#MAP_KEYS", Type{"List", {Type{"<any>", {}}}}, 1}},
        {"len", {"#MAP_LEN", Type{"Int", {}}, 1}},
        {"create",
         {"#MAP_CREATE", Type{"Map", {Type{"<any>", {}}, Type{"<any>", {}}}},
          0}},
        {"text_of", {"#ZZ_TEXT_OF", Type{"Str", {}}, 1}},
        {"set_text", {"#ZZ_SET_TEXT", Type{"()", {}}, 2}},
        {"set_value", {"#ZZ_SET_VALUE", Type{"()", {}}, 2}},
        {"resolve_dim", {"#ZZ_RESOLVE_DIM", Type{"Cell", {}}, 1}},
        {"promote",
         {"#ZZ_PROMOTE", Type{"Opt", {Type{"MicroVersion", {}}}}, 2}},
        {"lca", {"#HYPER_LCA", Type{"MicroVersion", {}}, 2}},
        {"path", {"#HYPER_PATH", Type{"List", {Type{"MicroVersion", {}}}}, 2}},
        {"is_ancestor_of", {"#HYPER_IS_ANCESTOR_OF", Type{"Bool", {}}, 2}},
        {"depth", {"#HYPER_DEPTH", Type{"Int", {}}, 1}},
        {"jump_ancestor",
         {"#HYPER_JUMP_ANCESTOR", Type{"Opt", {Type{"MicroVersion", {}}}}, 2}},
        {"parent",
         {"#HYPER_PARENT", Type{"Opt", {Type{"MicroVersion", {}}}}, 1}},
        {"next", {"#HYPER_NEXT", Type{"Opt", {Type{"MicroVersion", {}}}}, 1}},
        {"children",
         {"#HYPER_CHILDREN", Type{"List", {Type{"MicroVersion", {}}}}, 1}},
        {"branch", {"#HYPER_BRANCH", Type{"MicroVersion", {}}, 3}},
        {"branch_letters", {"#HYPER_BRANCH_LETTERS", Type{"Str", {}}, 1}},
        {"latest", {"#HYPER_LATEST", Type{"MicroVersion", {}}, 1}},
        {"head", {"#HYPER_HEAD", Type{"MicroVersion", {}}, 1}},
        {"heads",
         {"#HYPER_HEADS", Type{"List", {Type{"MicroVersion", {}}}}, 0}},
        {"repoint_head", {"#HYPER_REPOINT_HEAD", Type{"()", {}}, 2}},
        {"to_str", {"#HYPER_TO_STR", Type{"Str", {}}, 1}},
        {"parse", {"#HYPER_PARSE", Type{"MicroVersion", {}}, 1}},
    };
    const auto it = kBare.find(name);
    return it != kBare.end() ? &it->second : nullptr;
  }
  // `m.get(k)` / `m.set(k,v)` / `m.has(k)` / `m.keys()` / `m.len()` — a
  // Field callee on a *value* (not a module path) naming a map method.
  // `userArity` counts the method's own arguments (the receiver `m` is
  // prepended as the host call's first operand).
  struct MapMethod {
    std::string_view label;
    Type result;
    int userArity;
  };
  static const MapMethod *mapMethod(std::string_view method) {
    static const std::unordered_map<std::string_view, MapMethod> kMethods{
        {"get", {"#MAP_GET", Type{"Opt", {Type{"<any>", {}}}}, 1}},
        {"set",
         {"#MAP_SET", Type{"Map", {Type{"<any>", {}}, Type{"<any>", {}}}}, 2}},
        {"has", {"#MAP_HAS", Type{"Bool", {}}, 1}},
        {"keys", {"#MAP_KEYS", Type{"List", {Type{"<any>", {}}}}, 0}},
        {"len", {"#MAP_LEN", Type{"Int", {}}, 0}},
    };
    const auto it = kMethods.find(method);
    return it != kMethods.end() ? &it->second : nullptr;
  }

  static bool literalZero(const Expr &expression) {
    if (expression.kind == ExprKind::Unary && expression.text == "-" &&
        !expression.children.empty())
      return literalZero(*expression.children.front());
    if (expression.kind != ExprKind::Integer) return false;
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
    return parsed.ec == std::errc{} &&
           parsed.ptr == digits.data() + digits.size() && value == 0;
  }
  static bool negativeIntegerLiteral(const Expr &expression) {
    if (expression.kind != ExprKind::Unary || expression.text != "-" ||
        expression.children.empty())
      return false;
    const auto &operand = *expression.children.front();
    return operand.kind == ExprKind::Integer && !literalZero(operand);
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
        if (local->second.rich) {
          if (isEmptiable(*local->second.rich)) {
            emptiableReads_.insert(&expression);
            resultTypes_[&expression] = local->second.rich->arguments.front();
          } else {
            resultTypes_[&expression] = *local->second.rich;
          }
        }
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
        const auto type = storedType(placeValue(found->second));
        if (!type)
          refuse(expression, DiagnosticCode::InvalidDeclaration,
                 "owner field '" + field->second +
                     "' has a type outside the scalar lowering subset: " +
                     typeName(found->second));
        ownerRefs_.insert(&expression);
        capFieldRefs_[&expression] = field->second;
        if (isEmptiable(found->second)) emptiableReads_.insert(&expression);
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
        const auto type = storedType(placeValue(field->second));
        if (!type)
          refuse(expression, DiagnosticCode::InvalidDeclaration,
                 "owner field '" + expression.text +
                     "' has a type outside the scalar lowering subset: " +
                     typeName(field->second));
        ownerRefs_.insert(&expression);
        if (isEmptiable(field->second)) emptiableReads_.insert(&expression);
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
    const auto type = storedType(placeValue(found->second.type));
    if (!type)
      refuse(expression, DiagnosticCode::InvalidDeclaration,
             "scalar lowering does not yet support binding type " +
                 typeName(found->second.type));
    if (isEmptiable(found->second.type)) emptiableReads_.insert(&expression);
    // External bindings carry their declared Type just like locals —
    // without this an `m: Map<K,V>` identifier loses its arguments and
    // `m[k]` loses its value type (Track 4A's pattern payload types
    // read the same channel).
    resultTypes_[&expression] = placeValue(found->second.type);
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
    // run time; the checker already proved the declared type. A spine-let
    // cell is likewise compile-time-unvalued — its sibling segment writes
    // it at run time — so it skips the same contract.
    if (!capName(expression.text) && !found->second.stateSide &&
        !found->second.spineLocal) {
      const auto rendered = core_.render(found->second.cell);
      const auto value    = rendered.value_or(CellValue{});
      const bool matches =
          (*type == Scalar::Int &&
           std::holds_alternative<std::int64_t>(value)) ||
          (*type == Scalar::Float && std::holds_alternative<double>(value)) ||
          (*type == Scalar::Str &&
           std::holds_alternative<std::string>(value)) ||
          (*type == Scalar::Unit &&
           std::holds_alternative<std::string>(value) &&
           std::get<std::string>(value).empty()) ||
          // A list head carries no value contract; the rank under +d.grab
          // is what the type describes.
          *type == Scalar::CellList ||
          // Track 4C/4E's rich values are graph structures — a map root,
          // a tuple/list rank, a MicroVersion descriptor — not scalar
          // payloads, so they carry no render contract here.
          *type == Scalar::Map || *type == Scalar::Tuple ||
          *type == Scalar::List || *type == Scalar::MicroVersion ||
          *type == Scalar::Range || *type == Scalar::Any ||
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
        "Int",   "Float", "Str",       "Cell",  "Duration",    "Time",
        "Agent", "Space", "Intention", "Timer", "MicroVersion"};
    return type.arguments.empty() && !type.name.empty() &&
           type.name.front() >= 'A' && type.name.front() <= 'Z' &&
           !kBuiltIn.contains(type.name);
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
    if (held != Scalar::List) return std::nullopt;
    const auto rich = resultTypes_.find(&list);
    if (rich == resultTypes_.end() || rich->second.name != "List" ||
        rich->second.arguments.size() != 1)
      return kAnyElement;
    return rich->second.arguments.front();
  }

  static bool numeric(Scalar type) {
    return type == Scalar::Int || type == Scalar::Float;
  }

  static void requireSame(const Expr &expression, Scalar left, Scalar right) {
    if (left != Scalar::Bottom && right != Scalar::Bottom && left != right)
      refuse(expression, DiagnosticCode::TypeMismatch,
             "scalar operands require the same static type");
  }

  // The record/event declaration a positional constructor pattern
  // names — absent for host compiles (no declaration table) and for
  // names that are not record/event constructors.
  const std::vector<Parameter> *ctorParamsFor(const Expr &pattern) const {
    if (!fragments_ || !fragments_->ctorParams) return nullptr;
    const auto &table = *fragments_->ctorParams;
    if (const auto it = table.find(pattern.text); it != table.end())
      return &it->second;
    return nullptr;
  }

  // Whether a record-field sub-pattern stays testable on #FIND's
  // rendered output: scalars and variables are; a nested record is not,
  // because the field member's rendered content is its head-name text,
  // not a cell ref a record pattern could walk. Positional constructors
  // lower through the same #FIND chain, so they are unsafe here too.
  static bool fieldPatternSafe(const Expr &pattern) {
    switch (pattern.kind) {
    case ExprKind::RecordPattern:
    case ExprKind::TuplePattern:
    case ExprKind::ListPattern:
    case ExprKind::CtorPattern:
      return false;
    default:
      return true;
    }
  }

  // Recursive pattern preflight for `match` arms (Track 4A): literals
  // compare against the subject scalar, `?v` binds a local for the arm
  // body, `S{f: p}` and
  // positional `S(p1,…,pn)` destructure record/event fields, and
  // tuple/list patterns read positions through the rank ops. Record-
  // field bindings still type as Any — #FIND yields rendered content,
  // not a typed cell — so downstream scalar checks refuse rather than
  // miscompile.
  void preflightPattern(const Expr &pattern, Scalar subject,
                        const std::optional<Type> &rich, std::size_t depth) {
    if (depth >= limits_.maxDepth)
      refuse(pattern, DiagnosticCode::InvalidDeclaration,
             "match pattern nesting exceeds the syntax budget");
    switch (pattern.kind) {
    case ExprKind::WildcardPattern:
      return;
    case ExprKind::LogicVariable: {
      const auto index = localCount_++;
      // `rich` is the position's checker Type when the caller knows it
      // (List<T> element, the spread tail's List<T>) —
      // recording it lets arm bodies index and re-match the binding.
      scopes_.back().emplace(pattern.text, Local{index, subject, rich});
      localReferences_[&pattern] = index;
      return;
    }
    case ExprKind::Integer:
    case ExprKind::Float:
    case ExprKind::String:
    case ExprKind::MicroVersionLiteral: {
      const auto patternType = preflight(pattern, false, depth + 1, true);
      // Any marks a position whose type the compiler cannot see (a
      // record field) — the literal's check
      // defers to run time rather than refusing statically.
      if (subject != Scalar::Any) requireSame(pattern, subject, patternType);
      return;
    }
    case ExprKind::None:
      refuse(pattern, DiagnosticCode::TypeMismatch,
             "'none' is not a pattern: a value is never empty");
      return;
    case ExprKind::CtorPattern: {
      // Positional `S(p1,…,pn)` — the record/event declaration's
      // parameter list supplies each position's name and type; the
      // checker's arity rule already ran against the same table.
      const auto *params = ctorParamsFor(pattern);
      if (!params) {
        refuse(pattern, DiagnosticCode::InvalidDeclaration,
               "positional constructor pattern names no record or event "
               "declaration");
        return;
      }
      if (subject != Scalar::Cell && subject != Scalar::Any &&
          subject != Scalar::Bottom)
        refuse(pattern, DiagnosticCode::TypeMismatch,
               "constructor pattern requires a record subject");
      if (pattern.children.size() != params->size())
        refuse(pattern, DiagnosticCode::TypeMismatch,
               "constructor pattern arity does not match the "
               "declaration");
      for (std::size_t i = 0; i < pattern.children.size() && i < params->size();
           ++i) {
        const auto &child = pattern.children[i];
        if (!child || child->kind == ExprKind::WildcardPattern) continue;
        const auto &ptype = (*params)[i].type;
        preflightPattern(*child, scalarType(ptype).value_or(Scalar::Any), ptype,
                         depth + 1);
      }
      return;
    }
    case ExprKind::RecordPattern: {
      if (subject != Scalar::Cell && subject != Scalar::Any &&
          subject != Scalar::Bottom)
        refuse(pattern, DiagnosticCode::TypeMismatch,
               "record pattern requires a record subject");
      for (std::size_t i = 0; i < pattern.names.size(); ++i)
        if (i < pattern.children.size() && pattern.children[i] &&
            pattern.children[i]->kind != ExprKind::WildcardPattern) {
          // #FIND yields the member's *rendered* content: a compound
          // field member renders as its head-name text, not a cell ref
          // the nested pattern could walk — the same boundary that
          // keeps `term.inner.field` chains from lowering. Field
          // sub-patterns must therefore stay scalar-testable; a nested
          // record (or Some of one) would silently bind `false`.
          if (!fieldPatternSafe(*pattern.children[i]))
            refuse(*pattern.children[i], DiagnosticCode::InvalidDeclaration,
                   "nested record patterns await cell-ref field "
                   "extraction — #FIND renders member content");
          preflightPattern(*pattern.children[i], Scalar::Any, std::nullopt,
                           depth + 1);
        }
      return;
    }
    case ExprKind::TuplePattern: {
      // `(p0, …, pn)` — exact-arity positional destructuring. The
      // checker's Tuple<T…> arity rule already ran; element types flow
      // from the rich type when present, else Any.
      if (subject != Scalar::Tuple && subject != Scalar::Any &&
          subject != Scalar::Bottom && subject != Scalar::Cell)
        refuse(pattern, DiagnosticCode::TypeMismatch,
               "tuple pattern requires a tuple subject");
      const bool arityOk = !rich || rich->name != "Tuple" ||
                           rich->arguments.size() == pattern.children.size();
      if (!arityOk)
        refuse(pattern, DiagnosticCode::TypeMismatch,
               "tuple pattern arity does not match the subject type");
      for (std::size_t i = 0; i < pattern.children.size(); ++i) {
        if (!pattern.children[i] ||
            pattern.children[i]->kind == ExprKind::WildcardPattern)
          continue;
        Scalar elem = Scalar::Any;
        std::optional<Type> elemRich;
        if (rich && rich->name == "Tuple" && i < rich->arguments.size()) {
          elemRich = rich->arguments[i];
          elem     = scalarType(*elemRich).value_or(Scalar::Any);
        }
        preflightPattern(*pattern.children[i], elem, elemRich, depth + 1);
      }
      return;
    }
    case ExprKind::ListPattern: {
      // `[p0, …, pn]` — positional destructuring, the list analogue of
      // the tuple pattern. A trailing `...rest` binds the remaining
      // tail as a `List<T>` through #RANK_TAIL; without one the length
      // is exact (#RANK_SIZE gates it). Element types flow from List<T>.
      if (subject != Scalar::List && subject != Scalar::Any &&
          subject != Scalar::Bottom && subject != Scalar::Cell)
        refuse(pattern, DiagnosticCode::TypeMismatch,
               "list pattern requires a list subject");
      Scalar elem = Scalar::Any;
      std::optional<Type> elemRich;
      if (rich && rich->name == "List" && rich->arguments.size() == 1) {
        elemRich = rich->arguments.front();
        elem     = scalarType(*elemRich).value_or(Scalar::Any);
      }
      std::size_t spread = pattern.children.size();
      for (std::size_t i = 0; i < pattern.children.size(); ++i) {
        const auto &child = pattern.children[i];
        if (!child || child->kind != ExprKind::Unary || child->text != "...")
          continue;
        if (spread != pattern.children.size())
          refuse(*child, DiagnosticCode::InvalidDeclaration,
                 "a list pattern takes at most one '...' spread");
        if (i + 1 != pattern.children.size())
          refuse(*child, DiagnosticCode::InvalidDeclaration,
                 "the '...' spread must be the last list-pattern element");
        spread = i;
      }
      for (std::size_t i = 0; i < pattern.children.size(); ++i) {
        const auto &child = pattern.children[i];
        if (!child || child->kind == ExprKind::WildcardPattern) continue;
        if (child->kind == ExprKind::Unary && child->text == "...") {
          // The tail is itself a List<T> — the subject's own rich type.
          if (!child->children.empty() && child->children[0])
            preflightPattern(*child->children[0], Scalar::List, rich,
                             depth + 1);
          continue;
        }
        preflightPattern(*child, elem, elemRich, depth + 1);
      }
      return;
    }
    default:
      refuse(pattern, DiagnosticCode::InvalidDeclaration,
             "match lowering supports literal, wildcard, variable, 'none', "
             "'Some(p)', 'S{f: p}', '(p, …)' and '[p, …]' patterns");
    }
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
    // `let Pattern := expr else …` stores its else-block in `recovery`;
    // every other expression metadata form stays refused here.
    const bool patternLet =
        expression.kind == ExprKind::Let && expression.text.empty();
    // `for x in …` / `for (k, v) in …` carry their loop binds in
    // `binding`/`names` — the For arm consumes them, so they are not the
    // refused metadata forms here.
    const bool forLoop = expression.kind == ExprKind::For;
    if (expression.scope || expression.recipients || expression.deadline ||
        expression.guard ||
        (expression.recovery && !patternLet && !isImportedCall(expression) &&
         !heldFunction(expression) && calledMethod(expression) == nullptr) ||
        (expression.binding && !forLoop) ||
        (expression.annotation && expression.kind != ExprKind::Let) ||
        (!expression.names.empty() && expression.kind != ExprKind::Record &&
         !forLoop))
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
      if (assignment && left.kind != ExprKind::Identifier &&
          left.kind != ExprKind::Index)
        refuse(left, DiagnosticCode::InvalidDeclaration,
               "scalar assignment requires an identifier binding or a "
               "map subscript");
      if (op == ":=" && !bounded)
        refuse(expression, DiagnosticCode::InvalidPosition,
               "':=' requires a bounded statement position");
      const auto leftType  = preflight(left, false, depth + 1, pure);
      const auto rightType = preflight(right, false, depth + 1, pure);
      if (assignment) {
        if (left.kind == ExprKind::Index) {
          // `map[k] := v` — the Index's own preflight typed it Opt<V>
          // (a read); the write lowers to #MAP_SET with the marks
          // operand. The base child's Scalar proves it's a map, not a
          // list-of-Opt positional write.
          const auto baseT = left.children.size() >= 1 && left.children[0]
                                 ? types_.at(left.children[0].get())
                                 : Scalar::Bottom;
          const auto baseR = resultTypes_.find(left.children[0].get());
          const bool isMap =
              baseT == Scalar::Map ||
              (baseR != resultTypes_.end() && baseR->second.name == "Map");
          if (!isMap)
            refuse(left, DiagnosticCode::TypeMismatch,
                   "subscript assignment requires a map");
          type = Scalar::Unit;
          break;
        }
        // none only empties a place that may be empty.
        if (rightType == Scalar::Absent) {
          if (!emptiableReads_.contains(&left))
            refuse(expression, DiagnosticCode::TypeMismatch,
                   "none can only be assigned to a var or let initialised "
                   "to none");
        } else {
          requireSame(expression, leftType, rightType);
        }
        // Only a cells literal can write a list head under the binding; a
        // generic CellList value would copy content and drop the rank.
        if (rightType == Scalar::CellList && right.kind != ExprKind::Cells)
          refuse(expression, DiagnosticCode::InvalidDeclaration,
                 "cell lists assign only from a cells path, which writes the "
                 "rank under the binding cell");
        type = rightType == Scalar::Bottom ? Scalar::Bottom : Scalar::Unit;
      } else if (op == "?") {
        if (leftType != Scalar::Bottom && leftType != Scalar::Str)
          refuse(left, DiagnosticCode::TypeMismatch,
                 "'?' requires a string subject on the left");
        type = rightType;
        if (const auto it = resultTypes_.find(&right); it != resultTypes_.end())
          resultTypes_[&expression] = it->second;
      } else if (op == "&") {
        type = leftType == Scalar::Bottom ? Scalar::Bottom : rightType;
      } else if (op == "|") {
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
          if (effective == Scalar::MicroVersion) {
            // Ordering goes through MicroversionId::operator<=> via
            // #HYPER_CMP — the "@…" str() cells are NOT order-preserving —
            // and, like every comparison, it yields its right operand.
            type = Scalar::MicroVersion;
          } else {
            if (op != "==" && op != "!=" && effective != Scalar::Bottom &&
                effective != Scalar::Int && effective != Scalar::Float &&
                effective != Scalar::Str)
              refuse(expression, DiagnosticCode::TypeMismatch,
                     "ordered comparison requires numbers or strings");
            type = leftType == Scalar::Bottom || rightType == Scalar::Bottom
                       ? Scalar::Bottom
                       : rightType;
          }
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
      if (expression.text.empty()) {
        // `let Pattern := expr [else block]`: children are
        // [pattern, initializer]; pattern variables bind into the
        // enclosing block scope exactly like name-let locals.
        arity(2);
        if (!declaration || scopes_.empty())
          refuse(expression, DiagnosticCode::InvalidPosition,
                 "scalar locals must be direct block statements");
        const auto rhs =
            preflight(*expression.children[1], false, depth + 1, pure);
        std::optional<Type> rich;
        if (const auto found = resultTypes_.find(expression.children[1].get());
            found != resultTypes_.end())
          rich = found->second;
        preflightPattern(*expression.children[0], rhs, rich, depth + 1);
        if (expression.recovery)
          preflight(*expression.recovery, bounded, depth + 1, pure, true,
                    ResultUse::Discard);
        type = Scalar::Unit;
        break;
      }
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
      // `let x: T := none` declares a place that may be empty: it holds
      // T values, and reading it while it holds none fails.
      bool emptiablePlace = false;
      if (expression.annotation) {
        const auto annotated = scalarType(*expression.annotation);
        if (!annotated)
          refuse(expression, DiagnosticCode::InvalidDeclaration,
                 "scalar local annotation is unsupported");
        emptiablePlace = value == Scalar::Absent;
        if (!emptiablePlace) requireSame(expression, value, *annotated);
        value = *annotated;
        expectFunction(*expression.children.front(), *expression.annotation);
      } else if (value == Scalar::Absent) {
        refuse(expression, DiagnosticCode::TypeMismatch,
               "a local initialised to none needs a type annotation");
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
        if (emptiablePlace) local.rich = emptiable(*expression.annotation);
        scopes_.back().emplace(expression.text, local);
        // A spine segment's top-level `let` exports name→{cell,type} so
        // later segments resolve it through the accumulated bindings —
        // the cell is this fragment's own localCells_ slot, already a
        // spill-covered temporary(). Nested lets stay segment-private.
        if (spineExportArmed_ && scopes_.size() == spineExportDepth_)
          pendingSpineExports_.emplace(expression.text, local);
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
      // The test's value is never inspected: only its success matters.
      (void)preflight(*expression.children[0], false, depth + 1, true);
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
    case ExprKind::Match: {
      // Scalar `match`: literal, wildcard and `?name` patterns over an
      // Int/Float/Str/Bool scrutinee. Lowered to an Eq/Branch decision
      // chain — no Choice or Fail is minted for pattern tests, so an
      // arm's side effects cannot be undone by a later rollback.
      if (expression.children.size() < 2)
        refuse(expression, DiagnosticCode::InvalidDeclaration,
               "a match needs a scrutinee and at least one arm");
      const auto subject =
          preflight(*expression.children[0], false, depth + 1, pure);
      if (subject == Scalar::Bottom || subject == Scalar::Unit ||
          subject == Scalar::CellList)
        refuse(expression, DiagnosticCode::InvalidDeclaration,
               "match lowering supports Int, Float, Str, Bool, Opt, Cell, "
               "Tuple and Any scrutinees");
      std::optional<Type> scrutRich;
      if (const auto found = resultTypes_.find(expression.children[0].get());
          found != resultTypes_.end())
        scrutRich = found->second;
      Scalar result  = Scalar::Bottom;
      bool sawResult = false;
      for (std::size_t i = 1; i < expression.children.size(); ++i) {
        const auto &arm = *expression.children[i];
        if (arm.kind != ExprKind::MatchArm || arm.children.size() != 2 ||
            !arm.children[0] || !arm.children[1])
          refuse(arm, DiagnosticCode::InvalidDeclaration,
                 "malformed match arm");
        scopes_.emplace_back();
        preflightPattern(*arm.children[0], subject, scrutRich, depth + 1);
        if (arm.guard) {
          const auto &guard = *arm.guard;
          if (guard.kind != ExprKind::Binary || !comparison(guard.text) ||
              guard.children.size() != 2)
            refuse(guard, DiagnosticCode::TypeMismatch,
                   "a match guard must be an explicit comparison");
          // The guard is a pure test: the Binary arm's own preflight would
          // refuse its metadata-free node only through its children, so the
          // operands are checked directly and the node typed as Bool.
          const auto left =
              preflight(*guard.children[0], false, depth + 1, true);
          const auto right =
              preflight(*guard.children[1], false, depth + 1, true);
          requireSame(guard, left, right);
          types_[&guard] = right;
        }
        const auto bodyType =
            preflight(*arm.children[1], bounded, depth + 1, pure, false, use);
        if (bodyType != Scalar::Bottom) {
          if (sawResult && bodyType != result)
            refuse(arm, DiagnosticCode::TypeMismatch,
                   "match arms require a common result type");
          result    = bodyType;
          sawResult = true;
        }
        scopes_.pop_back();
      }
      type = result;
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
          value != Scalar::Str && value != Scalar::Unit)
        refuse(expression, DiagnosticCode::TypeMismatch,
               "'static' operand must have a literal-expressible scalar "
               "type (Int, Float, Str or ())");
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
        // With no argument left open a predicate succeeds when it holds and
        // fails when it does not, and with several open it answers a tuple of
        // them.
        const auto result = predicate && open == 0 ? Type{"()", {}}
                            : target.signature
                                ? signatureType(target.signature->answer)
                            : open > 1       ? Type{"Cell", {}}
                            : foreign.sameAs ? given.at(*foreign.sameAs)
                                             : foreign.result;
        // An agent holds any other value in a Cell and passes it on, one whose
        // type nothing says included.
        type = scalarType(result).value_or(Scalar::Cell);
        if (type == Scalar::Any) type = Scalar::Cell;
        resultTypes_[&expression] =
            type == Scalar::List || isFunctionType(result) ? result
                                                           : *resultType(type);
        checkRecovery(expression, type, depth, pure, use);
        break;
      }
      const auto *target = calledMethod(expression);
      if (!target && callee.kind == ExprKind::Identifier &&
          callee.text != "run") {
        if (isBuiltinCall(callee.text)) {
          const std::size_t arity = expression.children.size() - 1;
          if (callee.text == "str_len") {
            if (arity != 1)
              refuse(expression, DiagnosticCode::TypeMismatch,
                     "'str_len' takes 1 argument");
            preflight(*expression.children[1], false, depth + 1, pure);
            type                      = Scalar::Int;
            resultTypes_[&expression] = Type{"Int"};
            break;
          }
          if (callee.text == "byte_at") {
            if (arity != 2)
              refuse(expression, DiagnosticCode::TypeMismatch,
                     "'byte_at' takes 2 arguments");
            preflight(*expression.children[1], false, depth + 1, pure);
            preflight(*expression.children[2], false, depth + 1, pure);
            type                      = Scalar::Int;
            resultTypes_[&expression] = Type{"Int"};
            break;
          }
          if (callee.text == "str_slice") {
            if (arity != 3)
              refuse(expression, DiagnosticCode::TypeMismatch,
                     "'str_slice' takes 3 arguments");
            preflight(*expression.children[1], false, depth + 1, pure);
            preflight(*expression.children[2], false, depth + 1, pure);
            preflight(*expression.children[3], false, depth + 1, pure);
            type                      = Scalar::Str;
            resultTypes_[&expression] = Type{"Str"};
            break;
          }
          if (callee.text == "int_to_str") {
            if (arity != 1)
              refuse(expression, DiagnosticCode::TypeMismatch,
                     "'int_to_str' takes 1 argument");
            preflight(*expression.children[1], false, depth + 1, pure);
            type                      = Scalar::Str;
            resultTypes_[&expression] = Type{"Str"};
            break;
          }
          if (callee.text == "str_to_int") {
            if (arity != 1)
              refuse(expression, DiagnosticCode::TypeMismatch,
                     "'str_to_int' takes 1 argument");
            preflight(*expression.children[1], false, depth + 1, pure);
            // StrToInt fails on text that is not an integer.
            type                      = Scalar::Int;
            resultTypes_[&expression] = Type{"Int", {}};
            break;
          }
          if (callee.text == "abs") {
            if (arity != 1)
              refuse(expression, DiagnosticCode::TypeMismatch,
                     "'abs' takes 1 argument");
            const auto argType =
                preflight(*expression.children[1], false, depth + 1, pure);
            type = (argType == Scalar::Float ? Scalar::Float : Scalar::Int);
            resultTypes_[&expression] =
                (type == Scalar::Float ? Type{"Float"} : Type{"Int"});
            break;
          }
          if (callee.text == "min" || callee.text == "max") {
            if (arity != 2)
              refuse(expression, DiagnosticCode::TypeMismatch,
                     "'" + std::string(callee.text) + "' takes 2 arguments");
            const auto leftType =
                preflight(*expression.children[1], false, depth + 1, pure);
            const auto rightType =
                preflight(*expression.children[2], false, depth + 1, pure);
            type = (leftType == Scalar::Float || rightType == Scalar::Float
                        ? Scalar::Float
                        : Scalar::Int);
            resultTypes_[&expression] =
                (type == Scalar::Float ? Type{"Float"} : Type{"Int"});
            break;
          }
          if (callee.text == "clamp") {
            if (arity != 3)
              refuse(expression, DiagnosticCode::TypeMismatch,
                     "'clamp' takes 3 arguments");
            const auto valType =
                preflight(*expression.children[1], false, depth + 1, pure);
            (void)preflight(*expression.children[2], false, depth + 1, pure);
            (void)preflight(*expression.children[3], false, depth + 1, pure);
            type = (valType == Scalar::Float ? Scalar::Float : Scalar::Int);
            resultTypes_[&expression] =
                (type == Scalar::Float ? Type{"Float"} : Type{"Int"});
            break;
          }
          if (callee.text == "trim" || callee.text == "to_lower" ||
              callee.text == "to_upper") {
            if (arity != 1)
              refuse(expression, DiagnosticCode::TypeMismatch,
                     "'" + std::string(callee.text) + "' takes 1 argument");
            preflight(*expression.children[1], false, depth + 1, pure);
            type                      = Scalar::Str;
            resultTypes_[&expression] = Type{"Str"};
            break;
          }
          if (callee.text == "head_of") {
            if (arity != 1)
              refuse(expression, DiagnosticCode::TypeMismatch,
                     "'head_of' takes 1 argument");
            preflight(*expression.children[1], false, depth + 1, pure);
            type                      = Scalar::Cell;
            resultTypes_[&expression] = Type{"Cell"};
            break;
          }
          if (callee.text == "make_cell") {
            if (pure)
              refuse(expression, DiagnosticCode::InvalidPosition,
                     "'make_cell()' is opaque-impure — it cannot appear in a "
                     "condition");
            if (arity != 1)
              refuse(expression, DiagnosticCode::TypeMismatch,
                     "'make_cell' takes 1 argument");
            preflight(*expression.children[1], false, depth + 1, pure);
            type                      = Scalar::Cell;
            resultTypes_[&expression] = Type{"Cell"};
            break;
          }
          if (callee.text == "program" || callee.text == "agent_cell") {
            if (arity != 0)
              refuse(expression, DiagnosticCode::TypeMismatch,
                     "'" + std::string(callee.text) + "' takes 0 arguments");
            type                      = Scalar::Cell;
            resultTypes_[&expression] = Type{"Cell"};
            break;
          }
          if (callee.text == "boot_writer" || callee.text == "boot_linker") {
            if (arity != 0)
              refuse(expression, DiagnosticCode::TypeMismatch,
                     "'" + std::string(callee.text) + "' takes 0 arguments");
            type                      = Scalar::Cell;
            resultTypes_[&expression] = Type{"Code", {Type{"Cell"}}};
            break;
          }
          if (callee.text == "tab" || callee.text == "move") {
            if (arity != 1)
              refuse(expression, DiagnosticCode::TypeMismatch,
                     "'" + std::string(callee.text) + "' takes 1 argument");
            preflight(*expression.children[1], false, depth + 1, pure);
            type                      = Scalar::Str;
            resultTypes_[&expression] = Type{"Str"};
            break;
          }
          if (callee.text == "match" || callee.text == "many" ||
              callee.text == "upto" || callee.text == "any" ||
              callee.text == "find") {
            if (arity != 1)
              refuse(expression, DiagnosticCode::TypeMismatch,
                     "'" + std::string(callee.text) + "' takes 1 argument");
            preflight(*expression.children[1], false, depth + 1, pure);
            type                      = Scalar::Int;
            resultTypes_[&expression] = Type{"Int"};
            break;
          }
          if (callee.text == "pos") {
            if (arity > 1)
              refuse(expression, DiagnosticCode::TypeMismatch,
                     "'pos' takes at most 1 argument");
            if (arity == 1)
              preflight(*expression.children[1], false, depth + 1, pure);
            type                      = Scalar::Int;
            resultTypes_[&expression] = Type{"Int"};
            break;
          }
          if (callee.text == "subject") {
            if (arity != 0)
              refuse(expression, DiagnosticCode::TypeMismatch,
                     "'subject' takes 0 arguments");
            type                      = Scalar::Str;
            resultTypes_[&expression] = Type{"Str"};
            break;
          }
        }
        // Not a member `def` — an imported stdlib export called
        // unqualified (`import std:map (has)` then `has(m, k)`). The
        // bare-name table lowers it to the same `#` host-call form;
        // member defs and builtins always win, so a user `def get`
        // shadows the import.
        if (const auto *call = bareStdlibCall(callee.text)) {
          if (pure && !readsOnly(call->label))
            refuse(expression, DiagnosticCode::InvalidPosition,
                   "'" + std::string(callee.text) +
                       "' changes cells — it cannot appear in a "
                       "condition");
          const auto argc = expression.children.size() - 1;
          if (call->arity >= 0 && argc != static_cast<std::size_t>(call->arity))
            refuse(expression, DiagnosticCode::TypeMismatch,
                   "'" + std::string(callee.text) + "' takes " +
                       std::to_string(call->arity) + " argument(s)");
          for (std::size_t i = 1; i < expression.children.size(); ++i)
            preflight(*expression.children[i], false, depth + 1, pure);
          resultTypes_[&expression] = surfaceType(call->result);
          if (const auto scalar = scalarType(surfaceType(call->result)))
            type = *scalar;
          else
            type = Scalar::Any;
          break;
        }
        refuse(expression, DiagnosticCode::InvalidDeclaration,
               std::format("'{}' is no 'def' here, no import and no method "
                           "of a capacity that this 'uses'",
                           callee.text));
      }
      if (target) {
        const auto name = calleeName(expression);
        if (!target->effectOf.empty())
          refuse(expression, DiagnosticCode::InvalidPosition,
                 std::format("the effect '{}' is called in a statement of its "
                             "own, in a plan",
                             name));
        if (target->spine)
          refuse(expression, DiagnosticCode::InvalidPosition,
                 std::format("'{}' has statements that act on the host, so it "
                             "is called in a statement of its own or as the "
                             "whole value of a 'let' or an assignment",
                             name));
        if (delayDepth_ != 0 && target->owned)
          refuse(expression, DiagnosticCode::InvalidPosition,
                 std::format("'lazy' cannot call '{}', which belongs to a "
                             "skill or a behavior",
                             name));
        // Member `def` calls are admitted in condition position: the
        // checker is the semantic purity gate (ImpureCondition refuses
        // an impure callee before lowering ever runs), and RunCall /
        // RunResume compose under If/While's Choice+cut exactly as they
        // do in goal positions. A call that runs code whose changes are not
        // known here is undone once it answers (emitTestedMemberCall). Host
        // ops and `run` stay refused: they are opaque to the arena's
        // choice-point rollback.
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
      // Track 4C/4E's module calls — `std:map.get`, `std:zigzag.*`,
      // `std:hypertime.*`. The callee is a Field on a module-qualified
      // base; the table names the `#`-dispatch label and result Type.
      {
        std::string module, symbol;
        if (moduleCallee(callee, module, symbol)) {
          const auto *call = moduleCall(module, symbol);
          if (!call)
            refuse(expression, DiagnosticCode::InvalidDeclaration,
                   "unknown " + module + " export '" + symbol + "'");
          // A condition is a goal, so a probe that only reads — a link
          // followed, a cell's text, a map lookup — belongs there. Host
          // ops that change cells stay refused: the arena's choice-point
          // rollback cannot undo them.
          if (pure && !readsOnly(call->label))
            refuse(expression, DiagnosticCode::InvalidPosition,
                   module + "." + symbol +
                       "() changes cells — it cannot appear in a "
                       "condition");
          const auto argc = expression.children.size() - 1;
          if (call->arity >= 0 && argc != static_cast<std::size_t>(call->arity))
            refuse(expression, DiagnosticCode::TypeMismatch,
                   module + "." + symbol + " takes " +
                       std::to_string(call->arity) + " argument(s)");
          for (std::size_t i = 1; i < expression.children.size(); ++i)
            preflight(*expression.children[i], false, depth + 1, pure);
          resultTypes_[&expression] = surfaceType(call->result);
          if (const auto scalar = scalarType(surfaceType(call->result)))
            type = *scalar;
          else
            type = Scalar::Any;
          break;
        }
      }
      // `m.get(k)` / `m.set(k,v)` / `m.has(k)` / `m.keys()` / `m.len()` —
      // a Field callee on a map *value* (unlike moduleCallee's `std:*`
      // base). The receiver is the host call's first operand.
      if (callee.kind == ExprKind::Field && !callee.children.empty() &&
          mapMethod(callee.text)) {
        const auto *method      = mapMethod(callee.text);
        const auto &receiver    = *callee.children.front();
        const auto receiverType = preflight(receiver, false, depth + 1, pure);
        const auto receiverRich = resultTypes_.find(&receiver);
        const bool isMap        = receiverType == Scalar::Map ||
                           (receiverRich != resultTypes_.end() &&
                            receiverRich->second.name == "Map");
        if (isMap) {
          if (pure && !readsOnly(method->label))
            refuse(expression, DiagnosticCode::InvalidPosition,
                   "map method '" + std::string(callee.text) +
                       "' changes cells — it cannot appear in a "
                       "condition");
          const auto argc = expression.children.size() - 1;
          if (argc != static_cast<std::size_t>(method->userArity))
            refuse(expression, DiagnosticCode::TypeMismatch,
                   "map." + std::string(callee.text) + " takes " +
                       std::to_string(method->userArity) + " argument(s)");
          for (std::size_t i = 1; i < expression.children.size(); ++i)
            preflight(*expression.children[i], false, depth + 1, pure);
          resultTypes_[&expression] = surfaceType(method->result);
          if (const auto scalar = scalarType(surfaceType(method->result)))
            type = *scalar;
          else
            type = Scalar::Any;
          break;
        }
      }
      if (callee.kind != ExprKind::Identifier || callee.text != "run")
        refuse(expression, DiagnosticCode::InvalidDeclaration,
               "scalar lowering does not yet support calls — only the "
               "'run' special form, std:* module calls and map methods");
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
    case ExprKind::Index: {
      // `base[i]`: every positional collection counts from 1 and fails for a
      // negative index or one past the end; a literal 0 is a static error,
      // never a run-time fault. A Map is read by key, Opt<V> by the checker.
      arity(2);
      const auto &base  = *expression.children[0];
      const auto &index = *expression.children[1];
      // `coll[start..end]` — a two-child Range index is a slice: preflight
      // the bounds as Int and keep the container's type (Str→Str,
      // List<T>→the same List<T>, [Cell]→List<Cell>); the Range node is
      // consumed as bounds, never emitted as a value. emitIndex lowers Str to
      // StrSlice and a list or [Cell] rank to #RANK_SLICE. Both VAgent
      // intervals are 1-based inclusive with from-end wrap, translated to the
      // VM's 0-based operands. Map/tuple slicing still refuse, matching the
      // checker.
      if (index.kind == ExprKind::Range && index.children.size() == 2) {
        const auto baseType = preflight(base, false, depth + 1, pure);
        if (baseType != Scalar::Str && baseType != Scalar::List &&
            baseType != Scalar::CellList)
          refuse(index, DiagnosticCode::TypeMismatch,
                 "range indexing (slicing) supports Str, List and [Cell] "
                 "only");
        for (const auto &bound : index.children) {
          const auto bt = preflight(*bound, false, depth + 1, pure);
          if (bt != Scalar::Int && bt != Scalar::Bottom)
            refuse(*bound, DiagnosticCode::TypeMismatch,
                   "slice bounds must be Int");
        }
        if (baseType == Scalar::Str) {
          resultTypes_[&expression] = Type{"Str", {}};
        } else {
          const auto element = elementOf(base, baseType);
          resultTypes_[&expression] =
              Type{"List", {element.value_or(kAnyElement)}};
        }
        // A slice of a [Cell] rank is a term list of its cell references,
        // not a rank, so it is held as a List.
        type = baseType == Scalar::CellList ? Scalar::List : baseType;
        break;
      }
      const auto baseType  = preflight(base, false, depth + 1, pure);
      const auto indexType = preflight(index, false, depth + 1, pure);
      const auto baseRich  = resultTypes_.find(&base);
      const Type baseTypeName =
          baseRich != resultTypes_.end() ? baseRich->second : Type{};
      if (baseTypeName.name == "Map" && baseTypeName.arguments.size() == 2) {
        if (indexType != Scalar::Bottom &&
            scalarType(baseTypeName.arguments[0]) &&
            scalarType(baseTypeName.arguments[0]) != indexType &&
            scalarType(baseTypeName.arguments[0]) != Scalar::Any)
          refuse(index, DiagnosticCode::TypeMismatch,
                 "map index key type does not match the declared key type");
        // A key with no entry fails the read (emitIndex gates #MAP_GET).
        resultTypes_[&expression] = baseTypeName.arguments[1];
        type = scalarType(baseTypeName.arguments[1]).value_or(Scalar::Any);
      } else if (baseType == Scalar::CellList || baseType == Scalar::List) {
        if (literalZero(index))
          refuse(index, DiagnosticCode::InvalidPosition,
                 "Index 0 is invalid in 1-based indexing; indices start at 1");
        if (negativeIntegerLiteral(index))
          refuse(index, DiagnosticCode::InvalidPosition,
                 "negative list indices do not wrap; indices start at 1");
        if (indexType != Scalar::Int && indexType != Scalar::Bottom)
          refuse(index, DiagnosticCode::TypeMismatch,
                 "list index requires an Int");
        const auto element = elementOf(base, baseType);
        if (!element)
          refuse(expression, DiagnosticCode::InvalidDeclaration,
                 "only a list can be indexed here");
        if (*element != kAnyElement) resultTypes_[&expression] = *element;
        type = elementType(*element);
      } else if (baseType == Scalar::Str) {
        if (literalZero(index))
          refuse(index, DiagnosticCode::InvalidPosition,
                 "Index 0 is invalid in 1-based indexing; indices start at 1");
        if (indexType != Scalar::Int && indexType != Scalar::Bottom)
          refuse(index, DiagnosticCode::TypeMismatch,
                 "string index requires an Int");
        resultTypes_[&expression] = Type{"Str", {}};
        type                      = Scalar::Str;
      } else if (baseType == Scalar::Map) {
        resultTypes_[&expression] = Type{"<any>", {}};
        type                      = Scalar::Any;
      } else {
        refuse(expression, DiagnosticCode::TypeMismatch,
               "indexing requires a list, string or map");
      }
      break;
    }
    case ExprKind::Map: {
      // `Map{k: v, …}` — children alternate key,value. Keys are scalar or
      // Cell; the literal lowers through std:map:set calls at emit.
      if (expression.children.size() % 2 != 0)
        refuse(expression, DiagnosticCode::InvalidDeclaration,
               "map literal entries must be key/value pairs");
      Type keyType{"<any>", {}};
      Type valType{"<any>", {}};
      for (std::size_t i = 0; i + 1 < expression.children.size(); i += 2) {
        const auto k =
            preflight(*expression.children[i], false, depth + 1, pure);
        const auto v =
            preflight(*expression.children[i + 1], false, depth + 1, pure);
        // The first entry types the literal; a scalar entry types it by its
        // scalar type, so `m[k]` on a literal map has the value type.
        if (keyType.name == "<any>") {
          if (const auto kt = resultTypes_.find(expression.children[i].get());
              kt != resultTypes_.end())
            keyType = kt->second;
          else if (const auto rt = resultType(k))
            keyType = *rt;
        }
        if (valType.name == "<any>") {
          if (const auto vt =
                  resultTypes_.find(expression.children[i + 1].get());
              vt != resultTypes_.end())
            valType = vt->second;
          else if (const auto rt = resultType(v))
            valType = *rt;
        }
      }
      resultTypes_[&expression] = Type{"Map", {keyType, valType}};
      type                      = Scalar::Map;
      break;
    }
    case ExprKind::Tuple: {
      std::vector<Type> elements;
      for (const auto &child : expression.children) {
        preflight(*child, false, depth + 1, pure);
        if (const auto found = resultTypes_.find(child.get());
            found != resultTypes_.end())
          elements.push_back(found->second);
        else if (const auto rt = resultType(types_.at(child.get())))
          elements.push_back(*rt);
      }
      resultTypes_[&expression] = Type{"Tuple", std::move(elements)};
      type                      = Scalar::Tuple;
      break;
    }
    case ExprKind::List: {
      // A `[…]` literal. Cells make a [Cell]: a materialized rank of them,
      // which only a cells path or the name it is bound to is read from.
      // Anything else is a list term (a Vlog cons term), whose elements are
      // evaluated where the list is written.
      Type element = kAnyElement;
      bool cells   = false;
      for (const auto &item : expression.children) {
        const auto held = preflight(*item, false, depth + 1, pure);
        if (held == Scalar::Bottom) continue;
        if (held == Scalar::Cell) {
          cells = true;
          continue;
        }
        const auto rich = resultTypes_.find(item.get());
        const auto own  = rich != resultTypes_.end()
                              ? std::optional{rich->second}
                              : resultType(held);
        if (!own || held == Scalar::Absent || held == Scalar::Unit ||
            held == Scalar::CellList || held == Scalar::Range)
          refuse(*item, DiagnosticCode::InvalidDeclaration,
                 "a list written here holds numbers, strings, maps, tuples or "
                 "lists of them");
        auto common = commonType(element, *own);
        // Maps, tuples and lists of one kind but different arguments have the
        // kind's own type in common.
        if (!common && held != Scalar::Int && held != Scalar::Float &&
            held != Scalar::Str && scalarType(element) == held)
          common = resultType(held);
        if (!common)
          refuse(*item, DiagnosticCode::TypeMismatch,
                 "the elements of a list require a common type");
        element = *common;
      }
      if (cells && element != kAnyElement)
        refuse(expression, DiagnosticCode::TypeMismatch,
               "list literal elements require a common type");
      if (cells) {
        type                      = Scalar::CellList;
        resultTypes_[&expression] = Type{"List", {Type{"Cell", {}}}};
      } else {
        type                      = Scalar::List;
        resultTypes_[&expression] = Type{"List", {element}};
      }
      break;
    }
    case ExprKind::None: {
      // Only a place that may be empty takes none; the assignment and
      // let arms check that.
      arity(0);
      resultTypes_[&expression] = Type{"none", {}};
      type                      = Scalar::Absent;
      break;
    }
    case ExprKind::MicroVersionLiteral: {
      arity(0);
      // The canonical "@…" text is the value's surface form; the
      // hypertime module parses/validates it at run time.
      if (!expression.text.starts_with('@'))
        refuse(expression, DiagnosticCode::TypeMismatch,
               "MicroVersion literal must be a canonical '@…' path");
      // Every #HYPER_* op yields the bare MicroversionId::str(), so a
      // static version's cell holds that canonical form — a pattern's
      // scalar Eq then meets what the ops produce. The '@' is source
      // sigil only; @HEAD/@head are dynamic and keep their text for
      // resolveMvArg to resolve at run time.
      literals_[&expression]    = canonicalMicroVersion(expression.text);
      resultTypes_[&expression] = Type{"MicroVersion", {}};
      type                      = Scalar::MicroVersion;
      break;
    }
    case ExprKind::While: {
      // `while cond do body` — a bounded loop yielding Unit. The condition
      // is pure; the body runs in the enclosing bounded/pure context with
      // its value discarded (the loop's result is Unit, written only on
      // exit). For/ForBelieves/Range stay refused below.
      arity(2);
      preflight(*expression.children[0], false, depth + 1, true);
      preflight(*expression.children[1], bounded, depth + 1, pure, false,
                ResultUse::Discard);
      resultTypes_[&expression] = Type{"()", {}};
      type                      = Scalar::Unit;
      break;
    }
    case ExprKind::Range: {
      // `a..b` / `a to b [by c]` as a value — the inclusive Int sequence
      // materialized to List<Int> through #RANGE_LIST (emitValue). The
      // `for`-collection form is intercepted in the For case before this
      // runs, so reaching here means value position; the checker already
      // typed the node List<Int>.
      const auto arity = expression.children.size();
      if (arity != 2 && arity != 3)
        refuse(expression, DiagnosticCode::InvalidDeclaration,
               "range literal is a..b / a to b [by c]");
      for (const auto &bound : expression.children) {
        const auto bt = preflight(*bound, false, depth + 1, pure);
        if (bt != Scalar::Int && bt != Scalar::Bottom)
          refuse(*bound, DiagnosticCode::TypeMismatch,
                 "range bounds and step must be Int");
      }
      resultTypes_[&expression] = Type{"List", {Type{"Int", {}}}};
      type                      = Scalar::List;
      break;
    }
    case ExprKind::For: {
      // `for x in list do body` and `for (k, v) in map do body` —
      // List/CellList single-binding and Map key/value destructuring.
      // The collection evaluates once; a list's term is walked cell by
      // cell and a [Cell]'s rank link by link (emitFor), a Map first
      // makes the list of its keys with #MAP_KEYS and binds values
      // through #MAP_GET. A range is walked arithmetically. ForBelieves
      // stays refused pending its protocol; for yields Unit.
      arity(2);
      const bool destructure = expression.names.size() == 2;
      const bool singleBind  = expression.binding.has_value();
      if (destructure == singleBind || expression.names.size() > 2 ||
          (!destructure && !expression.names.empty()))
        refuse(expression, DiagnosticCode::InvalidDeclaration,
               "for-in binds one name or a (k, v) pair");
      const auto &collection = *expression.children[0];
      const auto &body       = *expression.children[1];
      // `for i in a..b` / `a to b [by c]` — an inclusive Int range iterates
      // arithmetically, never materializing a rank. The continue condition
      // `(hi - cur) * step >= 0 && step != 0` is direction-agnostic, so
      // ascending, descending and `by`-stepped forms share one loop; the
      // collection node itself is consumed here, not emitted.
      if (collection.kind == ExprKind::Range) {
        const auto arity = collection.children.size();
        if (destructure || (arity != 2 && arity != 3) || !expression.binding)
          refuse(collection, DiagnosticCode::TypeMismatch,
                 "for-in range iteration supports a..b / a to b [by c]");
        const auto lo =
            preflight(*collection.children[0], false, depth + 1, pure);
        const auto hi =
            preflight(*collection.children[1], false, depth + 1, pure);
        const auto st = arity == 3 ? preflight(*collection.children[2], false,
                                               depth + 1, pure)
                                   : Scalar::Int;
        if (lo != Scalar::Int || hi != Scalar::Int || st != Scalar::Int)
          refuse(collection, DiagnosticCode::TypeMismatch,
                 "for-in range bounds and step must be Int");
        const auto index = localCount_++;
        scopes_.emplace_back();
        if (*expression.binding != "_")
          scopes_.back().emplace(*expression.binding,
                                 Local{index, Scalar::Int});
        preflight(body, bounded, depth + 1, pure, false, ResultUse::Discard);
        scopes_.pop_back();
        forBindings_[&expression] = {index, index, false, true};
        resultTypes_[&expression] = Type{"()", {}};
        type                      = Scalar::Unit;
        break;
      }
      const auto collScalar = preflight(collection, false, depth + 1, pure);
      const auto rich       = resultTypes_.find(&collection);
      const bool richMap    = rich != resultTypes_.end() &&
                           rich->second.name == "Map" &&
                           rich->second.arguments.size() == 2;
      const bool isMap = collScalar == Scalar::Map || richMap;
      if (destructure && !isMap)
        refuse(collection, DiagnosticCode::TypeMismatch,
               "for (k, v) destructuring requires a map iterable");
      if (!destructure && collScalar != Scalar::List &&
          collScalar != Scalar::CellList && !isMap)
        refuse(collection, DiagnosticCode::TypeMismatch,
               "for-in lowering currently supports list and map iterables");
      // The item a single binding receives: List<T>→T, Map<K,V>→K (the
      // keys). A (k, v) pair binds K into names[0] and V into names[1]. A
      // name holds the richer type of an element that has one, a list's say.
      Scalar item = Scalar::Any, value = Scalar::Any;
      std::optional<Type> itemRich, valueRich;
      if (richMap) {
        const auto &key = rich->second.arguments[0];
        item            = elementType(key);
        value           = elementType(rich->second.arguments[1]);
        if (!key.arguments.empty()) itemRich = key;
        if (!rich->second.arguments[1].arguments.empty())
          valueRich = rich->second.arguments[1];
      } else if (!isMap) {
        const auto element = elementOf(collection, collScalar);
        if (!element)
          refuse(expression, DiagnosticCode::InvalidDeclaration,
                 "'for' loops only over a range or a list here");
        item = elementType(*element);
        if (!element->arguments.empty()) itemRich = *element;
      }
      const auto local = [&](const std::size_t index, const Scalar scalar,
                             const std::optional<Type> &richer) {
        Local made{index, scalar};
        made.rich = richer;
        return made;
      };
      scopes_.emplace_back();
      if (destructure) {
        const auto ki = localCount_++;
        const auto vi = localCount_++;
        if (expression.names[0] != "_")
          scopes_.back().emplace(expression.names[0],
                                 local(ki, item, itemRich));
        if (expression.names[1] != "_")
          scopes_.back().emplace(expression.names[1],
                                 local(vi, value, valueRich));
        preflight(body, bounded, depth + 1, pure, false, ResultUse::Discard);
        scopes_.pop_back();
        forBindings_[&expression] = {ki, vi, isMap};
      } else {
        const auto index = localCount_++;
        if (*expression.binding != "_")
          scopes_.back().emplace(*expression.binding,
                                 local(index, item, itemRich));
        preflight(body, bounded, depth + 1, pure, false, ResultUse::Discard);
        scopes_.pop_back();
        forBindings_[&expression] = {index, index, isMap};
      }
      resultTypes_[&expression] = Type{"()", {}};
      type                      = Scalar::Unit;
      break;
    }
    case ExprKind::ForBelieves:
      refuse(expression, DiagnosticCode::InvalidDeclaration,
             "loop constructs are not supported by the scalar lowering "
             "iteration");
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
    // The slot names its operand directly (a reference cell): an op
    // operand is a control edge, anything else a value read or write.
    if (const auto target = refTargets_.find(operand);
        target != refTargets_.end() && ops_.contains(target->second))
      opEdges_[op].push_back(target->second);
    else if (ops_.contains(operand))
      opEdges_[op].push_back(operand);
    else if (valueOps_.contains(op) && !opWrites_.contains(op))
      opWrites_[op].push_back(operand);
    else
      opReads_[op].push_back(operand);
    return slot;
  }
  CellRef bindOut(CellRef op, CellRef operand) {
    const auto slot = own(zigzag::vortex::makeSlot(core_.arena(), operand));
    opWrites_[op].push_back(operand);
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
    opReads_[op].push_back(binding);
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
    ops_.insert(op);
    if (kind == OpcodeKind::Value) valueOps_.insert(op);
    if (kind == OpcodeKind::Return || kind == OpcodeKind::Halt ||
        kind == OpcodeKind::Fail)
      terminalOps_.insert(op);
    return op;
  }
  // mint() with a caller-chosen content label — the `#`-dispatch name a
  // host-call Nop carries so VortexStdLib::serviceHostOp keys on it.
  CellRef mintNamed(OpcodeKind kind, std::string_view label) {
    const auto op = own(vm_.mintOpcode(kind, label));
    ops_.insert(op);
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
    temps_.push_back(cell);
    return cell;
  }
  // A write-only cell: an op's output nothing reads. Recorded like a
  // temporary so reify twins it, but kept out of temps_ so no caller-save
  // spill carries it. A spill's own #BIND result minted through
  // temporary() joined the live set of every earlier callsite, doubling
  // the spill code per call in a loop body.
  CellRef sink() {
    const auto cell = own(core_.arena().makeCell());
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
    refTargets_[cell] = target;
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
    opSucc_[from] = to;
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
  /// A foreign Bool is an Int here, 1 for true and 0 for false. Add reads a
  /// Bool as its number, so adding integer 0 converts the cell's kind.
  CellRef foreignBoolAsInt(const CellRef value, const CellRef output,
                           const CellRef continuation) {
    return arithmetic(OpcodeKind::Add, value, cells_->zero, output,
                      continuation);
  }
  /// An Int 0/1 an agent passes where the ABI takes a Bool. Neq yields the
  /// Bool scalar the signature check admits.
  CellRef intAsForeignBool(const CellRef value, const CellRef output,
                           const CellRef continuation) {
    return arithmetic(OpcodeKind::Neq, value, cells_->zero, output,
                      continuation);
  }
  CellRef unaryOp(OpcodeKind kind, CellRef input, CellRef output,
                  CellRef continuation) {
    const auto op = mint(kind);
    bindIn(op, input);
    bindOut(op, output);
    spin(op, jump(continuation));
    return op;
  }
  CellRef ternaryOp(OpcodeKind kind, CellRef in0, CellRef in1, CellRef in2,
                    CellRef output, CellRef continuation) {
    const auto op = mint(kind);
    bindIn(op, in0);
    bindIn(op, in1);
    bindIn(op, in2);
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
  // With `whole`, all that the register holds is kept, not its value alone.
  CellRef bindOp(std::string_view name, CellRef value, CellRef continuation,
                 const bool whole = false) {
    const auto op = mint(OpcodeKind::Bind);
    bindIn(op, textCell(name));
    bindIn(op, value);
    if (whole) bindIn(op, scalar(true));
    bindOut(op, sink());
    spin(op, jump(continuation));
    return op;
  }
  // #RESOLVE name → bound output — the name-keyed read half.
  CellRef resolveOp(std::string_view name, CellRef output, CellRef continuation,
                    const bool whole = false) {
    const auto op = mint(OpcodeKind::Resolve);
    bindIn(op, textCell(name));
    if (whole) bindIn(op, scalar(true));
    bindOut(op, output);
    spin(op, jump(continuation));
    return op;
  }
  // §5.2 caller-save spill names — `#f<site>.<index>` carries characters
  // no surface identifier admits, so a spill can never alias a declared
  // local or an earlier callsite's spill on the same vars chain.
  static std::string spillName(std::size_t site, std::size_t index) {
    return "#f" + std::to_string(site) + "." + std::to_string(index);
  }
  // The live working set a RunCall must preserve: every temporary() cell
  // minted so far (locals mint through temporary() too), minus `output`
  // — the cell the call's result lands in, which a restore must not
  // overwrite. Snapshotted at the callsite's entry so the call's own
  // arg/result temps, minted afterward, stay out of the spill.
  //
  // Only cells the code after the call can still read need saving: the
  // continuation chain is already built (emission is continuation-first),
  // so a forward walk over it yields its read set. Pinned cells — locals,
  // spine lets and the fragment result, which callers read from outside
  // the chain — always stay. A chain still holding an unlinked forward
  // edge (a loop head linked after its body) falls back to the full set.
  std::vector<CellRef> spillSet(CellRef output, CellRef continuation) const {
    const auto *reads = liveInto(continuation);
    std::vector<CellRef> live;
    for (const auto cell : temps_)
      if (cell != output &&
          (!reads || pinned_.contains(cell) || reads->contains(cell)))
        live.push_back(cell);
    return live;
  }
  // Backward liveness over the recorded chain: a cell is live into an op
  // if the op reads it, or a successor does and the op does not rewrite it
  // first. Memoised per op — an op's successors never change once linked.
  // Nullopt when the walk meets an op whose successor is not linked yet
  // or a cycle, so the caller falls back to spilling everything.
  const std::unordered_set<CellRef> *liveInto(CellRef op) const {
    if (const auto done = liveInto_.find(op); done != liveInto_.end())
      return &done->second;
    if (!visiting_.insert(op).second) return nullptr;
    std::unordered_set<CellRef> live;
    bool complete    = true;
    const auto merge = [&](CellRef next) {
      if (const auto *in = liveInto(next))
        live.insert(in->begin(), in->end());
      else
        complete = false;
    };
    const auto edges = opEdges_.find(op);
    const auto succ  = opSucc_.find(op);
    if (edges != opEdges_.end())
      for (const auto next : edges->second) merge(next);
    if (succ != opSucc_.end())
      merge(succ->second);
    else if (edges == opEdges_.end() && !terminalOps_.contains(op))
      complete = false;
    visiting_.erase(op);
    if (!complete) return nullptr;
    if (const auto out = opWrites_.find(op); out != opWrites_.end())
      for (const auto cell : out->second) live.erase(cell);
    if (const auto in = opReads_.find(op); in != opReads_.end())
      live.insert(in->second.begin(), in->second.end());
    return &liveInto_.emplace(op, std::move(live)).first->second;
  }
  // #BIND each live cell's current value under its spill name, chained
  // to fall into `tail` (the RunCall). Built in reverse so execution
  // walks the cells in mint order.
  CellRef spillSaves(const std::vector<CellRef> &live, std::size_t site,
                     CellRef tail) {
    for (std::size_t i = live.size(); i-- > 0;)
      tail = bindOp(spillName(site, i), live[i], tail, true);
    return tail;
  }
  // #RESOLVE each spill name back into its cell — RunResume's
  // continuation. Restores the caller's operand/local values the nested
  // invocation overwrote on the shared compile-time cells.
  CellRef spillRestores(const std::vector<CellRef> &live, std::size_t site,
                        CellRef tail) {
    for (std::size_t i = live.size(); i-- > 0;)
      tail = resolveOp(spillName(site, i), live[i], tail, true);
    return tail;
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
  // Track 4C/4E's module host-call form. `std:map`/`std:zigzag`/
  // `std:hypertime` ops are `#`-named Nop cells dispatched host-side by
  // VortexStdLib::serviceHostOp — inert inside vm.run. The lowering emits a
  // per-callsite Nop whose text is the dispatch label, whose +d.grab
  // input wing carries the argument cells in order, whose +d.grab NEG
  // output wing names the result cell, and whose +d.spin continues the
  // statement — the inputsOf/outputsOf convention VortexStdLib::serviceHostOp's
  // binding path already reads. A host driver intercepts the `#` op,
  // renders each input to a CellValue, invokes serviceHostOp(op, args), and
  // writes the result into the bound output cell; until that runtime
  // interception lands the op is a named no-op marker, never a raw
  // opcode the VM would mis-execute.
  CellRef hostCall(std::string_view label, const std::vector<CellRef> &args,
                   CellRef output, CellRef continuation) {
    // The op cell's content is the `#`-dispatch label
    // VortexStdLib::serviceHostOp keys on; its int64 kind slot stays Nop so the
    // VM treats it as a marker until the runtime's host-op interception
    // services it.
    const auto op = mintNamed(OpcodeKind::Nop, label);
    for (const CellRef arg : args) bindIn(op, arg);
    bindOut(op, output);
    spin(op, jump(continuation));
    return op;
  }
  // Whether `expr`'s lowered payload stores a cell index in its int64
  // channel — the #MAP_SET marks bits license relocation marking only
  // for those. Scalar::Cell-only marking under-marked Map/Opt/List/
  // Tuple/CellList/Any payloads, leaving ephemeral refs stale across
  // promote (r2 vortex/codebase). The converse is also unsafe: a marked
  // scalar int64 can alias an ephemeral index, so definite scalars stay
  // unmarked. `any` marks because its payload is unknown — a missed
  // cell ref is certain corruption, a coincidental alias is not.
  bool payloadMayBeCellRef(const Expr *expr) const {
    const auto scalarIt = types_.find(expr);
    const auto scalar =
        scalarIt != types_.end() ? scalarIt->second : Scalar::Any;
    switch (scalar) {
    case Scalar::Cell:
    case Scalar::CellList:
    case Scalar::Map:
    case Scalar::Tuple:
    case Scalar::List:
    case Scalar::Any:
    case Scalar::Bottom:
      return true;
    default:
      return false;
    }
  }
  // Emit a `#`-labelled host call over the operand expressions. Each
  // operand lands in a temporary, evaluated left-to-right, then the
  // Nop host op consumes them on its inputsOf wing. `#MAP_SET` gets the
  // P39 channel bitmask appended automatically — it is compiler state,
  // never a user operand.
  CellRef emitHostCall(std::string_view label,
                       const std::vector<const Expr *> &operands,
                       CellRef output, CellRef continuation,
                       const Type &abi = Type{}) {
    // A truth answer gates to () or fail; an empty-or-value answer gates
    // on #OPT_IS_SOME and yields the payload or fails (see hostAnswer).
    switch (hostAnswer(abi)) {
    case HostAnswer::Truth: {
      const auto answer = temporary();
      continuation =
          gate(answer, copy(output, cells_->unit, continuation), cells_->fail);
      output = answer;
      break;
    }
    case HostAnswer::Maybe: {
      const auto answer = temporary();
      const auto isSome = temporary();
      const auto unwrap =
          hostCall("#OPT_UNWRAP", {answer}, output, continuation);
      continuation = hostCall("#OPT_IS_SOME", {answer}, isSome,
                              gate(isSome, unwrap, cells_->fail));
      output       = answer;
      break;
    }
    case HostAnswer::Plain:
      break;
    }
    std::vector<CellRef> argTemps(operands.size());
    for (auto &t : argTemps) t = temporary();
    std::vector<CellRef> args = argTemps;
    // `#MAP_SET`'s P39 channel bitmask is compiler-computed, never a user
    // operand — bit0 key-payload-may-be-cell, bit1 value ditto, off the
    // {map,key,val} operand order every set form shares.
    if (label == "#MAP_SET" && operands.size() >= 3) {
      args.push_back(scalar(std::int64_t{
          (payloadMayBeCellRef(operands[1]) ? xanadu::mapSetMarkKey : 0) |
          (payloadMayBeCellRef(operands[2]) ? xanadu::mapSetMarkValue : 0)}));
    }
    CellRef entry = hostCall(label, args, output, continuation);
    for (std::size_t i = argTemps.size(); i-- > 0;)
      entry = emit(*operands[i], argTemps[i], entry);
    return entry;
  }
  CellRef literal(const CellValue &value) {
    // No cell is minted to hold absence, so the `none` literal is a plain
    // cell that takes the absence marker.
    if (std::holds_alternative<zigzag::vortex::Absent>(value)) {
      const auto cell = own(core_.arena().makeCell());
      zigzag::expectWritten(core_.arena().setAbsent(cell));
      return cell;
    }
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

  // The named-field test chain `S{f: p}` and positional `S(p1,…,pn)`
  // share: every field #FINDs into a temp ahead of the recursive
  // sub-pattern tests, which chain in reverse so all reads run before
  // the first test gates the arm.
  CellRef emitFieldPatternTests(
      CellRef subject,
      const std::vector<std::pair<std::string_view, const Expr *>> &fields,
      CellRef entry, CellRef next) {
    if (fields.empty()) return entry;
    std::vector<CellRef> temps(fields.size());
    for (auto &t : temps) t = temporary();
    CellRef tests = entry;
    for (std::size_t i = fields.size(); i-- > 0;)
      tests = emitPatternTest(*fields[i].second, temps[i], tests, next);
    CellRef cursor = tests;
    for (std::size_t i = fields.size(); i-- > 0;)
      cursor = findOp(subject, fields[i].first, temps[i], cursor);
    return cursor;
  }

  // Track 4A's recursive pattern emit: builds the test-and-bind chain
  // for one match-arm pattern against the cell `subject` already holds.
  // `entry` runs when the whole pattern matches with its bindings
  // filled; `next` is the fallthrough when it fails — the same contract
  // the scalar arm chain used, so no #Choice is minted for tests.
  CellRef emitPatternTest(const Expr &pattern, CellRef subject, CellRef entry,
                          CellRef next) {
    switch (pattern.kind) {
    case ExprKind::WildcardPattern:
      return entry;
    case ExprKind::LogicVariable:
      return copy(resolved(pattern), subject, entry);
    case ExprKind::Integer:
    case ExprKind::Float:
    case ExprKind::String:
    case ExprKind::MicroVersionLiteral: {
      const auto matches = temporary();
      return arithmetic(OpcodeKind::Eq, subject,
                        literalCell(literals_.at(&pattern)), matches,
                        gate(matches, entry, next));
    }
    case ExprKind::CtorPattern: {
      // Positional `S(p1,…,pn)` resolves each position to its
      // parameter's field name, then emits the named-field chain —
      // identical to what `S{f: p}` produces for the same record.
      const auto *params = ctorParamsFor(pattern);
      if (!params || params->size() != pattern.children.size()) return next;
      std::vector<std::pair<std::string_view, const Expr *>> fields;
      for (std::size_t i = 0; i < params->size(); ++i)
        if (pattern.children[i] &&
            pattern.children[i]->kind != ExprKind::WildcardPattern)
          fields.emplace_back((*params)[i].name, pattern.children[i].get());
      return emitFieldPatternTests(subject, fields, entry, next);
    }
    case ExprKind::RecordPattern: {
      // `S{f: p, …}` destructures by +d.name: each non-wildcard field
      // is #FIND-ed into a temp, then the sub-patterns test in order —
      // all must pass for the arm to match.
      std::vector<std::pair<std::string_view, const Expr *>> fields;
      for (std::size_t i = 0; i < pattern.names.size(); ++i)
        if (i < pattern.children.size() && pattern.children[i] &&
            pattern.children[i]->kind != ExprKind::WildcardPattern)
          fields.emplace_back(pattern.names[i], pattern.children[i].get());
      return emitFieldPatternTests(subject, fields, entry, next);
    }
    case ExprKind::TuplePattern: {
      // `(p0, …, pn)` — surface position i + 1 reads through #RANK_AT's
      // 0-based positional access on the sequence's rank; the reads chain
      // ahead of the test chain exactly like the record fields do.
      const std::size_t n = pattern.children.size();
      if (n == 0) return entry;
      std::vector<CellRef> temps(n);
      for (auto &t : temps) t = temporary();
      CellRef tests = entry;
      for (std::size_t i = n; i-- > 0;)
        if (pattern.children[i] &&
            pattern.children[i]->kind != ExprKind::WildcardPattern)
          tests = emitPatternTest(*pattern.children[i], temps[i], tests, next);
      CellRef cursor = tests;
      for (std::size_t i = n; i-- > 0;)
        cursor = hostCall("#RANK_AT",
                          {subject, scalar(static_cast<std::int64_t>(i))},
                          temps[i], cursor);
      return cursor;
    }
    case ExprKind::ListPattern: {
      // `[p0, …, pn]` needs #RANK_SIZE == n; `[p0, …, pn, ...rest]`
      // relaxes the gate to >= n and binds the tail through #RANK_TAIL
      // as a fresh List<T>. The surface positions are 1-based; #RANK_AT takes
      // the 0-based slot i and #RANK_TAIL drops the 0-based count `fixed`.
      // A short list falls through to `next` without binding partial
      // variables.
      std::size_t fixed       = pattern.children.size();
      bool hasSpread          = false;
      const Expr *spreadInner = nullptr;
      for (std::size_t i = 0; i < pattern.children.size(); ++i) {
        const auto &child = pattern.children[i];
        if (child && child->kind == ExprKind::Unary && child->text == "...") {
          hasSpread = true;
          fixed     = i;
          spreadInner =
              child->children.empty() ? nullptr : child->children[0].get();
          break;
        }
      }
      std::vector<CellRef> temps(fixed);
      for (auto &t : temps) t = temporary();
      // Value-initialized: `if (tailTemp)` below is the spread gate, so
      // an indeterminate CellRef would mint a #RANK_TAIL against a
      // garbage output cell on every non-spread pattern.
      CellRef tailTemp{};
      CellRef tests = entry;
      if (spreadInner && spreadInner->kind != ExprKind::WildcardPattern) {
        tailTemp = temporary();
        tests    = emitPatternTest(*spreadInner, tailTemp, tests, next);
      }
      for (std::size_t i = fixed; i-- > 0;)
        if (pattern.children[i] &&
            pattern.children[i]->kind != ExprKind::WildcardPattern)
          tests = emitPatternTest(*pattern.children[i], temps[i], tests, next);
      CellRef cursor = tests;
      if (tailTemp)
        cursor = hostCall("#RANK_TAIL",
                          {subject, scalar(static_cast<std::int64_t>(fixed))},
                          tailTemp, cursor);
      for (std::size_t i = fixed; i-- > 0;)
        cursor = hostCall("#RANK_AT",
                          {subject, scalar(static_cast<std::int64_t>(i))},
                          temps[i], cursor);
      const auto size   = temporary();
      const auto sizeOk = temporary();
      const auto sizeN  = scalar(static_cast<std::int64_t>(fixed));
      return hostCall("#RANK_SIZE", {subject}, size,
                      arithmetic(hasSpread ? OpcodeKind::Gte : OpcodeKind::Eq,
                                 size, sizeN, sizeOk,
                                 gate(sizeOk, cursor, next)));
    }
    default:
      refuse(pattern, DiagnosticCode::InvalidDeclaration,
             "unsupported match pattern in lowering");
    }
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
      // A place that may be empty reads through presentOrFail, so a read
      // while it holds none fails.
      if (emptiableReads_.contains(&expression)) {
        const auto raw = temporary();
        continuation   = presentOrFail(raw, output, continuation);
        output         = raw;
      }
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
      if (op == "?") {
        const auto subjTemp   = temporary();
        const auto cursorTemp = temporary();
        const auto pushOp     = mint(OpcodeKind::ScanPush);
        bindIn(pushOp, subjTemp);
        bindOut(pushOp, cursorTemp);

        const auto depth     = scalar(std::int64_t{0});
        const auto readDepth = mint(OpcodeKind::ChoiceDepth);
        bindOut(readDepth, depth);

        const auto popSuccess = mint(OpcodeKind::ScanPop);
        bindIn(popSuccess, cursorTemp);
        spin(popSuccess, cut(depth, continuation));

        const auto popFail = mint(OpcodeKind::ScanPop);
        bindIn(popFail, cursorTemp);
        spin(popFail, jump(cells_->fail));

        const auto choice = mint(OpcodeKind::Choice);
        bindIn(choice, popFail);

        const auto rightEntry = emit(right, output, popSuccess);
        spin(choice, rightEntry);
        spin(readDepth, choice);
        spin(pushOp, readDepth);

        return emit(left, subjTemp, pushOp);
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
          // P39: the fourth input is #SET's marks license — bit0 when
          // the written payload may be a cell index, computed from the
          // expression's type exactly like #MAP_SET's value bit. The
          // member's payload slot is runtime-resolved, so the mark
          // must ride the opcode, not a follow-up op.
          bindIn(set, scalar(std::int64_t{payloadMayBeCellRef(&right)
                                              ? xanadu::fieldSetMarkValue
                                              : 0}));
          bindOut(set, wrote);
          spin(set, jump(gate(wrote, copy(output, cells_->unit, continuation),
                              cells_->fail)));
          return emit(right, rightValue, set);
        }
        if (left.kind == ExprKind::Index) {
          // `map[k] := v` — #MAP_SET mutates the tree in place and
          // returns the root; the statement discards it (Unit). The
          // marks operand is the P39 channel bitmask over the emitted
          // operand payloads: bit0 key-may-carry-cell, bit1 value ditto.
          const auto &mapExpr  = *left.children[0];
          const auto &keyExpr  = *left.children[1];
          const auto mapCell   = temporary();
          const auto keyCell   = temporary();
          const auto valCell   = temporary();
          const auto marksCell = scalar(std::int64_t{
              (payloadMayBeCellRef(&keyExpr) ? xanadu::mapSetMarkKey : 0) |
              (payloadMayBeCellRef(&right) ? xanadu::mapSetMarkValue : 0)});
          const auto setResult = temporary();
          const auto setOp =
              hostCall("#MAP_SET", {mapCell, keyCell, valCell, marksCell},
                       setResult, copy(output, cells_->unit, continuation));
          return emit(mapExpr, mapCell,
                      emit(keyExpr, keyCell, emit(right, valCell, setOp)));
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
        const auto cmpEffective = types_.at(&left) == Scalar::Bottom
                                      ? types_.at(&right)
                                      : types_.at(&left);
        if (cmpEffective == Scalar::MicroVersion) {
          // A MicroVersion comparison: #HYPER_CMP yields the
          // MicroversionId::operator<=> sign as an Int, and comparing that
          // sign against 0 with the surface op decides success. The "@…"
          // str() cells are not order-preserving, so the scalar string
          // compare can't be used. Like every comparison it succeeds with
          // its right operand or fails.
          const auto sign    = temporary();
          const auto matches = temporary();
          operationEntry     = hostCall(
              "#HYPER_CMP", {leftValue, rightValue}, sign,
              arithmetic(operation(op), sign, cells_->zero, matches,
                             gate(matches, copy(output, rightValue, continuation),
                                  cells_->fail)));
        } else {
          const auto matches = temporary();
          operationEntry =
              arithmetic(operation(op), leftValue, rightValue, matches,
                         gate(matches, copy(output, rightValue, continuation),
                              cells_->fail));
        }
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
      const auto test =
          holds(member, copy(output, member, continuation), cells_->fail);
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
      if (expression.text.empty()) {
        // On a match the pattern's bindings hold and the let yields
        // Unit; on failure the else-block runs — the checker requires
        // it to diverge for refutable patterns, so `fail` is the safe
        // continuation when no else was written.
        const auto subject = temporary();
        CellRef next       = cells_->fail;
        if (expression.recovery)
          next = emit(*expression.recovery, temporary(), cells_->fail);
        const auto entry = copy(output, cells_->unit, continuation);
        return emitSubject(
            *expression.children[1], subject,
            emitPatternTest(*expression.children[0], subject, entry, next));
      }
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
    case ExprKind::While:
      return emitWhile(expression, output, continuation);
    case ExprKind::For: {
      // `for x in list` / `for (k, v) in map` / `for i in a..b`; see emitFor.
      const auto &collection = *expression.children[0];
      const auto &body       = *expression.children[1];
      const auto slots       = forBindings_.at(&expression);
      if (slots.overRange) {
        // `for i in a..b` / `a to b [by c]` — inclusive Int range, no rank
        // and no `#` host op. lo/hi/step evaluate once; curCell runs the
        // sequence binding x each iteration and advances by stepCell. The
        // continue condition `(hi - cur) * step >= 0 && step != 0` is
        // direction-agnostic — it admits ascending, descending and stepped
        // forms on the one bounded ChoiceDepth-head loop, is inclusive of
        // the endpoint, and yields zero iterations when the step cannot
        // reach hi or is zero. for yields Unit.
        const auto &loExpr   = *collection.children[0];
        const auto &hiExpr   = *collection.children[1];
        const bool hasStep   = collection.children.size() == 3;
        const Expr *stepExpr = hasStep ? collection.children[2].get() : nullptr;
        const auto loCell    = temporary();
        const auto hiCell    = temporary();
        const auto stepCell  = hasStep ? temporary() : scalar(std::int64_t{1});
        const auto curCell   = temporary();
        const auto curNext   = temporary();
        const auto diffCell  = temporary();
        const auto prodCell  = temporary();
        const auto geCell    = temporary();
        const auto neCell    = temporary();
        const auto condVal   = temporary();
        const auto zeroCell  = scalar(std::int64_t{0});
        const auto depth     = scalar(std::int64_t{0});
        const auto readDepth = mint(OpcodeKind::ChoiceDepth);
        const auto choice    = mint(OpcodeKind::Choice);
        const auto onExit    = copy(output, cells_->unit, continuation);
        bindIn(choice, onExit);
        const auto curTail = copy(curCell, curNext, readDepth);
        const auto curInc =
            arithmetic(OpcodeKind::Add, curCell, stepCell, curNext, curTail);
        const auto bodyEntry = bounded(body, temporary(), curInc);
        const auto bindKey =
            copy(localCells_.at(slots.key), curCell, bodyEntry);
        const auto gateOp = gate(condVal, cut(depth, bindKey), cells_->fail);
        const auto andOp =
            arithmetic(OpcodeKind::And, geCell, neCell, condVal, gateOp);
        const auto neOp =
            arithmetic(OpcodeKind::Neq, stepCell, zeroCell, neCell, andOp);
        const auto geOp =
            arithmetic(OpcodeKind::Gte, prodCell, zeroCell, geCell, neOp);
        const auto mulOp =
            arithmetic(OpcodeKind::Mul, diffCell, stepCell, prodCell, geOp);
        const auto subOp =
            arithmetic(OpcodeKind::Sub, hiCell, curCell, diffCell, mulOp);
        spin(readDepth, choice);
        spin(choice, subOp);
        bindOut(readDepth, depth);
        const auto initCur = copy(curCell, loCell, readDepth);
        const auto afterHi =
            hasStep ? emit(*stepExpr, stepCell, initCur) : initCur;
        return emit(loExpr, loCell, emit(hiExpr, hiCell, afterHi));
      }
      return emitFor(expression, slots, output, continuation);
    }
    case ExprKind::Match: {
      const auto subject = temporary();
      // An exhausted chain falls to #Fail: the checker proves exhaustive
      // matches, so this is reached only when every arm's guard refuses.
      auto next = cells_->fail;
      for (std::size_t i = expression.children.size(); i-- > 1;) {
        const auto &arm     = *expression.children[i];
        const auto &pattern = *arm.children[0];
        auto entry          = emit(*arm.children[1], output, continuation);
        if (arm.guard) {
          const auto &guard = *arm.guard;
          const auto left   = temporary();
          const auto right  = temporary();
          const auto holds  = temporary();
          // MicroVersion strings are not order-preserving, so a guard over
          // them compares #HYPER_CMP's sign against 0 like a condition.
          const auto isMv = [&](const Expr &operand) {
            const auto found = types_.find(&operand);
            return found != types_.end() &&
                   found->second == Scalar::MicroVersion;
          };
          if (isMv(*guard.children[0]) || isMv(*guard.children[1])) {
            const auto sign = temporary();
            entry           = emit(*guard.children[0], left,
                                   emit(*guard.children[1], right,
                                        hostCall("#HYPER_CMP", {left, right}, sign,
                                                 arithmetic(operation(guard.text), sign,
                                                            cells_->zero, holds,
                                                            gate(holds, entry, next)))));
          } else {
            entry = emit(*guard.children[0], left,
                         emit(*guard.children[1], right,
                              arithmetic(operation(guard.text), left, right,
                                         holds, gate(holds, entry, next))));
          }
        }
        entry = emitPatternTest(pattern, subject, entry, next);
        next  = entry;
      }
      return emitSubject(*expression.children[0], subject, next);
    }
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
      if (callee.kind == ExprKind::Identifier) {
        if (isBuiltinCall(callee.text))
          return emitBuiltinCall(expression, output, continuation);
        if (callee.text == "run")
          return emitRun(expression, output, continuation);
        if (const auto *call = bareStdlibCall(callee.text)) {
          std::vector<const Expr *> operands;
          for (std::size_t i = 1; i < expression.children.size(); ++i)
            operands.push_back(expression.children[i].get());
          return emitHostCall(call->label, operands, output, continuation,
                              call->result);
        }
        return emitRun(expression, output, continuation);
      }
      // Field callees: `std:<module>.<export>` module calls and
      // `m.<method>` map methods both lower to the host-call form.
      {
        std::string module, symbol;
        if (moduleCallee(callee, module, symbol)) {
          const auto *call = moduleCall(module, symbol);
          if (!call)
            refuse(expression, DiagnosticCode::InvalidDeclaration,
                   "unknown " + module + " export '" + symbol + "'");
          std::vector<const Expr *> operands;
          for (std::size_t i = 1; i < expression.children.size(); ++i)
            operands.push_back(expression.children[i].get());
          return emitHostCall(call->label, operands, output, continuation,
                              call->result);
        }
        if (!callee.children.empty() && mapMethod(callee.text)) {
          const auto *method      = mapMethod(callee.text);
          const auto &receiver    = *callee.children.front();
          const auto receiverType = types_.at(&receiver);
          const auto receiverRich = resultTypes_.find(&receiver);
          const bool isMap        = receiverType == Scalar::Map ||
                             (receiverRich != resultTypes_.end() &&
                              receiverRich->second.name == "Map");
          if (isMap) {
            std::vector<const Expr *> operands{&receiver};
            for (std::size_t i = 1; i < expression.children.size(); ++i)
              operands.push_back(expression.children[i].get());
            return emitHostCall(method->label, operands, output, continuation,
                                method->result);
          }
        }
      }
      return emitRun(expression, output, continuation);
    }
    case ExprKind::MicroVersionLiteral:
      // literals_ already holds the canonical "@…" text — the value's
      // surface form the hypertime module parses at run time.
      return copy(output, literalCell(literals_.at(&expression)), continuation);
    case ExprKind::None:
      // `none` empties the place it is assigned to: the place then holds
      // the absence marker, which a read tells with IsAbsent.
      return copy(output, absentCell(), continuation);
    case ExprKind::Index:
      return emitIndex(expression, output, continuation);
    case ExprKind::Map:
      return emitMapLiteral(expression, output, continuation);
    case ExprKind::Tuple:
      return emitSequence(expression, output, continuation);
    case ExprKind::List:
      // A [Cell] is a rank of the cells; any other list is a term.
      return types_.at(&expression) == Scalar::CellList
                 ? emitSequence(expression, output, continuation)
                 : emitListLiteral(expression, output, continuation);
    case ExprKind::Splice:
      refuse(expression, DiagnosticCode::InvalidDeclaration,
             "a residual splice reached lowering; the expand stage "
             "substitutes every splice before compile");
    case ExprKind::Range: {
      // `a..b` / `a to b [by c]` materialized to List<Int> — #RANGE_LIST
      // walks the same inclusive predicate the for-loop uses, so a range
      // value and `for i in range` agree on the sequence. Bounds evaluate
      // left-to-right; `by c` supplies the step, else a literal 1.
      const auto loCell = temporary();
      const auto hiCell = temporary();
      CellRef stepArg   = scalar(std::int64_t{1});
      if (expression.children.size() == 3) stepArg = temporary();
      const auto op = hostCall("#RANGE_LIST", {loCell, hiCell, stepArg}, output,
                               continuation);
      CellRef tail  = op;
      if (expression.children.size() == 3)
        tail = emit(*expression.children[2], stepArg, op);
      return emit(*expression.children[0], loCell,
                  emit(*expression.children[1], hiCell, tail));
    }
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
    const auto output = temporary();
    pinned_.insert(temps_.begin(), temps_.end());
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
                                const bool stepwise = false) {
    FragmentBody fragment;
    body_  = &fragment;
    cells_ = EmissionCells{scalar(std::int64_t{0}), scalar(std::int64_t{-1}),
                           temporary(), mint(OpcodeKind::Fail)};
    localCells_.reserve(localCount_);
    for (std::size_t i = 0; i < localCount_; ++i)
      localCells_.push_back(temporary());
    const auto output = temporary();
    // Locals are read from outside the chain only when a spine exports
    // them to the next segment; a plain def's are dead once the code
    // after a call stops reading them, which is what makes a tail call
    // spill nothing.
    if (spine_)
      pinned_.insert(temps_.begin(), temps_.end());
    else
      pinned_.insert(output);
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
    // §5.2: publish this segment's top-level `let`s into the spine frame —
    // name → {this fragment's localCells_ slot, declared Type} — so the
    // next segment's bindings table resolves the shared cell. The slot is
    // already a spill-covered temporary(); exportLets already gated the
    // record to unguarded segments only.
    if (spine_ && spine_->exportLets && spine_->bindings)
      for (const auto &[name, local] : pendingSpineExports_) {
        const auto type = local.rich.value_or(
            resultType(local.type).value_or(Type{"<any>", {}}));
        (*spine_->bindings)[name] =
            CompilerBinding{localCells_.at(local.index), type,
                            /*stateSide=*/false, /*spineLocal=*/true};
      }
    return fragment;
  }

  /// Whether an op of this kind may run code that is not in the graph it is in.
  /// RunCall is not one of them: around each the caller's cells are saved
  /// (spillSaves).
  static bool runsOtherCode(const OpcodeKind kind) {
    switch (kind) {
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

  // §6.2's `run` callsite on a statically-known code"…" literal: the
  // head is compile-time, so the box is a head-valued convention cell
  // rather than a runtime-produced Code value. It rides the same
  // RunCall/RunResume pair the dynamic and member arms use — RunCall
  // resolves head → entry, descriptor-checks the staged rank's arity,
  // and binds each argument by the parameter's +d.name label *inside*
  // its activation frame, which is the only point the callee's
  // #RESOLVE prologue can read them: a separate #BIND opcode chain
  // ahead of a plain #CALL would leave the bindings on the caller's
  // vars rank, which #CALL's frame push then severs. RunResume is the
  // produced/result gate — §6.2's post-Return half.
  CellRef emitRun(const Expr &expression, CellRef output,
                  CellRef continuation) {
    const auto &operandExpr = *expression.children[1];
    if (operandExpr.kind != ExprKind::Code)
      return emitRunDynamic(expression, operandExpr, output, continuation);
    const auto frame = frameBindings(operandExpr);
    auto object      = xanadu::vagent::compileFragment(
        operandExpr, *fragments_, *compiler_, &frame, ownerFields_);
    if (!object) refuse(expression, object.error().code, object.error().detail);

    // Same §5.2 caller-save as emitRunDynamic — a `run` fragment can
    // call back into this one, so spill the live working set onto the
    // per-invocation vars chain around RunCall.
    const auto site = saveSite_++;
    const auto live = spillSet(output, continuation);

    // RunCall and RunResume take the head itself, as the member arm does:
    // a reference cell in the slot would name the box, not the head. The
    // RunCall slot carries the "run"-role name record genesis re-resolves.
    const auto head      = object->head;
    const auto label     = fragmentLabel(operandExpr);
    const auto runResume = mint(OpcodeKind::RunResume);
    bindIn(runResume, head);
    bindIn(runResume, cells_->fail);
    bindOut(runResume, output);
    spin(runResume, spillRestores(live, site, jump(continuation)));

    const auto runCall = mint(OpcodeKind::RunCall);
    bindInNamed(runCall, head, label, "run", head);
    bindIn(runCall,
           dimOperand(core_.findOrMintDimension("d.entry"), "d.entry"));
    bindIn(runCall, cells_->fail);
    spin(runCall, runResume);

    // Caller-staged arguments on +d.grab/+d.step — parameterCells'
    // convention — evaluated left-to-right so RunCall walks the values
    // beside the descriptor's parameter rank.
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

    CellRef tail = spillSaves(live, site, runCall);
    if (expression.children.size() == 3)
      for (std::size_t i = argTemps.size(); i-- > 0;)
        tail = emit(*expression.children[2]->children[i], argTemps[i], tail);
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
    // Same §5.2 caller-save as emitMemberCall — a `run` operand can name
    // a fragment that calls back into this one, so the live working set
    // spills onto the per-invocation vars chain around RunCall.
    const auto site = saveSite_++;
    const auto live = spillSet(output, continuation);
    const auto box  = temporary();
    const auto head = temporary();

    const auto runResume = mint(OpcodeKind::RunResume);
    bindIn(runResume, head);
    bindIn(runResume, cells_->fail);
    bindOut(runResume, output);
    spin(runResume, spillRestores(live, site, jump(continuation)));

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

    CellRef tail = spillSaves(live, site, runCall);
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
    const bool installed = target.frame.has_value();
    const auto head      = installed ? temporary() : target.head;

    // §5.2 caller-save: snapshot the live working set before this
    // callsite mints its arg/result temps, then spill it onto the
    // per-invocation vars chain around the RunCall/RunResume pair so a
    // recursive (or mutually recursive) callee can't clobber the
    // caller's operand and local cells.
    const auto site = saveSite_++;
    const auto live = spillSet(output, continuation);

    const auto runResume = mint(OpcodeKind::RunResume);
    bindIn(runResume, head);
    bindIn(runResume, cells_->fail);
    // RunResume makes its output stand for the cell a Cell names, and a Cell
    // is a reference to one.
    if (types_.at(&expression) == Scalar::Cell) {
      const auto named = temporary();
      bindOut(runResume, named);
      spin(runResume,
           spillRestores(live, site, copy(output, named, continuation)));
    } else {
      bindOut(runResume, output);
      spin(runResume, spillRestores(live, site, jump(continuation)));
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
    CellRef tail = spillSaves(live, site, runCall);
    if (installed) {
      const auto refer = mint(OpcodeKind::CellOfReference);
      bindIn(refer, target.head);
      bindOut(refer, head);
      spin(refer, bindOp("$owner", *target.frame, tail));
      tail = holds(target.head, refer, cells_->fail);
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
    if (target.owned || target.frame || !target.effectOf.empty())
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
  /// @p onSome if @p cell holds anything, or @p onNone if it is absent, which
  /// is no cell, its own neither.
  CellRef holds(CellRef cell, CellRef onSome, CellRef onNone) {
    const auto there = temporary();
    const auto test  = mint(OpcodeKind::SameCell);
    bindIn(test, cell);
    bindIn(test, cell);
    bindOut(test, there);
    spin(test, gate(there, onSome, onNone));
    return test;
  }
  // @p from's neighbor on +@p dim into @p target, then @p onSome, or
  // @p onNone where there is none.
  CellRef follow(CellRef from, zigzag::DimRef dim, std::string_view name,
                 CellRef target, CellRef onSome, CellRef onNone) {
    const auto test = holds(target, onSome, onNone);
    const auto op   = mint(OpcodeKind::Link);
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
  /// The term of a list of literals, which every run of the code reads. Its
  /// tail is structural nil, never a bare `[]` string: the list ops tell the
  /// empty list structurally, so a user string "[]" stays an element.
  CellRef literalList(const Expr &expression) {
    auto &arena  = core_.arena();
    auto vlog    = core_.vlog();
    CellRef list = vlog.makeNil();
    for (const auto &item : std::views::reverse(expression.children)) {
      const auto element =
          item->kind == ExprKind::List
              ? literalList(*item)
              : zigzag::vortex::makeValueCell(arena, *literalValue(*item));
      list = vlog.makeTerm(".", {element, list});
    }
    return list;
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

  /// Evaluates every part of the list in @p source, on to @p next.
  CellRef forceDeep(const CellRef source, const CellRef target,
                    const std::int64_t mode, const CellRef next) {
    const auto op = mint(OpcodeKind::ForceDeep);
    bindIn(op, source);
    bindIn(op, scalar(mode));
    bindOut(op, target);
    spin(op, jump(next));
    return op;
  }

  /// The value a pattern is tested against, in @p subject: a list as a whole,
  /// all its parts evaluated, since the list ops the patterns read it with
  /// take values.
  CellRef emitSubject(const Expr &expression, const CellRef subject,
                      const CellRef next) {
    if (types_.at(&expression) != Scalar::List)
      return emit(expression, subject, next);
    const auto held = temporary();
    return emit(expression, held, forceDeep(held, subject, kHeld, next));
  }

  /// `[a, b]`: each element, left to right, into a cell of its own, and one
  /// list of them, which @p output holds as a reference. A list of literals is
  /// one term that every run of the code reads. `[]` is structural nil, which
  /// every list op tells apart from a user string "[]" as it does
  /// core_.emptyListCell(): a sentinel minted under a mark may not outlive it.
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

  /// The value @p answer holds, or failure where it holds the canonical none
  /// cell: how a read of a host answer that may be empty (#MAP_GET, #RANK_AT)
  /// lowers.
  CellRef answerOrFail(CellRef answer, CellRef output, CellRef continuation) {
    const auto isSome = temporary();
    const auto unwrap = hostCall("#OPT_UNWRAP", {answer}, output, continuation);
    return hostCall("#OPT_IS_SOME", {answer}, isSome,
                    gate(isSome, unwrap, cells_->fail));
  }

  // `base[i]`: a Map is read by key through std:map's d.left/d.right descent
  // (#MAP_GET, never #FIND, which is named-member lookup); a Str through
  // StrSlice's closed [k,k] interval; every sequence through #RANK_AT. VAgent
  // counts positions from 1, so a sequence operand is translated to the VM's
  // 0-based position. A sequence index fails for a negative index and past
  // the end.
  CellRef emitIndex(const Expr &expression, CellRef output,
                    CellRef continuation) {
    using zigzag::vortex::lazyHeldOperand;
    using zigzag::vortex::lazyHeldResult;
    const auto &base  = *expression.children[0];
    const auto &index = *expression.children[1];
    const auto baseT  = types_.at(&base);
    const auto baseR  = resultTypes_.find(&base);
    const bool isMap  = baseT == Scalar::Map || (baseR != resultTypes_.end() &&
                                                baseR->second.name == "Map");
    if (isMap) {
      const auto mapCell = temporary();
      const auto keyCell = temporary();
      // A map key is used verbatim. A key with no entry fails the read.
      const auto answer = temporary();
      const auto op     = hostCall("#MAP_GET", {mapCell, keyCell}, answer,
                                   answerOrFail(answer, output, continuation));
      // Evaluate base then index, then the host call.
      return emit(base, mapCell, emit(index, keyCell, op));
    }
    if (baseT == Scalar::Str) {
      const auto strCell = temporary();
      // `str[start..end]` — a two-child Range index is a slice: emit the
      // bounds separately into StrSlice's 1-based inclusive interval
      // rather than collapsing to the single-position [k,k] a scalar
      // index uses. The op's own negative wrap and empty/fail edges
      // cover the whole slice domain.
      if (index.kind == ExprKind::Range && index.children.size() == 2) {
        const auto loCell = temporary();
        const auto hiCell = temporary();
        const auto op = ternaryOp(OpcodeKind::StrSlice, strCell, loCell, hiCell,
                                  output, continuation);
        return emit(base, strCell,
                    emit(*index.children[0], loCell,
                         emit(*index.children[1], hiCell, op)));
      }
      const auto idxCell = temporary();
      // `s[k]` is the spec's 1-based element subscript yielding a
      // character: the closed interval [k,k] through StrSlice produces
      // the single-char Str directly, and the op's own negative
      // from-end wrap (N+1+k) plus bounds failure covers the whole
      // index domain — ByteAt is a byte-valued op, not the character
      // surface, and its 1-based domain must not be shifted again.
      const auto op = ternaryOp(OpcodeKind::StrSlice, strCell, idxCell, idxCell,
                                output, continuation);
      return emit(base, strCell, emit(index, idxCell, op));
    }
    const auto held = temporary();
    // VAgent's surface positions are 1-based; the VM's #RANK_AT/#RANK_SLICE
    // operands are 0-based. `normalizeBound` applies the frontend's from-end
    // wrap first: a negative 1-based bound k names N+1+k, which is N+k as a
    // 0-based slot; a positive bound k names slot k-1. A bound outside the
    // list fails in the host op, and `hi == lo-1` yields the empty list.
    const auto one            = scalar(std::int64_t{1});
    const auto zero           = scalar(std::int64_t{0});
    const auto normalizeBound = [&](const CellRef raw, const CellRef size,
                                    const CellRef out, const CellRef next) {
      const auto negative = temporary();
      const auto normal   = temporary();
      const auto span     = temporary();
      const auto scaled   = temporary();
      CellRef step = arithmetic(OpcodeKind::Add, normal, scaled, out, next);
      step         = arithmetic(OpcodeKind::Mul, negative, span, scaled, step);
      step         = arithmetic(OpcodeKind::Add, size, one, span, step);
      step         = arithmetic(OpcodeKind::Sub, raw, one, normal, step);
      return arithmetic(OpcodeKind::Lt, raw, zero, negative, step);
    };
    // `list[start..end]`: a two-child Range index is a slice. No scalar
    // opcode walks a subrange, so it lowers to the #RANK_SLICE host op with
    // both bounds translated to the VM's 0-based inclusive interval.
    if (index.kind == ExprKind::Range && index.children.size() == 2) {
      const auto listCell = temporary();
      const auto rawLo    = temporary();
      const auto rawHi    = temporary();
      const auto size     = temporary();
      const auto loCell   = temporary();
      const auto hiCell   = temporary();
      const auto answer   = temporary();
      const auto op =
          hostCall("#RANK_SLICE", {listCell, loCell, hiCell}, answer,
                   answerOrFail(answer, output, continuation));
      const auto normalizeHi = normalizeBound(rawHi, size, hiCell, op);
      const auto normalizeLo = normalizeBound(rawLo, size, loCell, normalizeHi);
      const auto measure =
          hostCall("#RANK_SIZE", {listCell}, size, normalizeLo);
      if (baseT == Scalar::CellList) {
        // A [Cell] rank is named by its head cell, which the host ops read
        // through a reference cell, as #RANK_AT does. Its elements are cells,
        // so there is nothing to force.
        const auto bounds = emit(*index.children[0], rawLo,
                                 emit(*index.children[1], rawHi, measure));
        return emitRank(base, held,
                        emitReference(rankHead(base, held), listCell, bounds));
      }
      return emit(base, held,
                  forceDeep(held, listCell, kHeld,
                            emit(*index.children[0], rawLo,
                                 emit(*index.children[1], rawHi, measure))));
    }
    const auto idx       = temporary();
    const auto zeroBased = temporary();
    const auto answer    = temporary();
    // The host op operand is the resolved cell head for a [Cell] rank and the
    // forced list cell for a cons-term list. The former is read without
    // ForceDeep: its elements are cells, not lazy values.
    if (baseT == Scalar::CellList) {
      // A [Cell] rank's head is a cell, not a value held in one. The host op
      // receives rendered operands, so pass it through a reference cell;
      // otherwise its text would arrive and name no cell.
      const auto listRef = temporary();
      const auto at      = hostCall("#RANK_AT", {listRef, zeroBased}, answer,
                                    answerOrFail(answer, output, continuation));
      const auto position =
          arithmetic(OpcodeKind::Sub, idx, one, zeroBased, at);
      return emitRank(base, held,
                      emitReference(rankHead(base, held), listRef,
                                    emit(index, idx, position)));
    }
    // A cons-term list may be lazy and may have no end, so only the spine up
    // to the wanted element is forced, one layer at a time. #RANK_AT would
    // take the whole list first, which an endless one never finishes.
    const auto left  = temporary();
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
        OpcodeKind::Sub, left, one, fewer,
        copy(left, fewer,
             follow(item, core_.dims().step, "d.step", rest,
                    force(rest, list, lazyHeldOperand, head), cells_->fail)));
    spin(head, firstOf(list, item,
                       arithmetic(OpcodeKind::Eq, left, zero, atEnd,
                                  gate(atEnd, take, onward)),
                       cells_->fail));
    const auto start = arithmetic(
        OpcodeKind::Lt, zeroBased, zero, below,
        gate(below, cells_->fail,
             copy(left, zeroBased, force(held, list, lazyHeldOperand, head))));
    const auto position =
        arithmetic(OpcodeKind::Sub, idx, one, zeroBased, start);
    return emit(base, held, emit(index, idx, position));
  }

  // The loop bindings of a `for`: see forBindings_.
  struct ForSlots {
    std::size_t key;
    std::size_t value;
    bool overMap;
    bool overRange;
  };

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

  // `for x in e do body` over a list, the cells of a path or a Map's keys (and
  // `for (k, v) in map`): the body runs once per element, each time bounded, so
  // nothing backtracks into an earlier turn and what the body did stands. An
  // element, and the spine up to it, is evaluated when its turn comes. A map's
  // keys are the list #MAP_KEYS makes of them, and each key's value is read
  // when its turn comes.
  CellRef emitFor(const Expr &expression, const ForSlots &slots, CellRef output,
                  CellRef continuation) {
    using zigzag::vortex::lazyHeldOperand;
    using zigzag::vortex::lazyHeldResult;
    using zigzag::vortex::lazyKeep;
    const auto &over   = *expression.children[0];
    const auto &body   = *expression.children[1];
    const auto element = localCells_.at(slots.key);
    const auto done    = copy(output, cells_->unit, continuation);
    const auto head    = mint(OpcodeKind::Nop);
    const auto held    = temporary();
    const auto item    = temporary();
    if (types_.at(&over) == Scalar::CellList) {
      spin(head, copy(element, item,
                      bounded(body, temporary(), nextCell(item, head, done))));
      return emitRank(over, held,
                      firstOf(rankHead(over, held), item, head, done));
    }
    const auto list = temporary();
    const auto rest = temporary();
    const auto onward =
        follow(item, core_.dims().step, "d.step", rest,
               force(rest, list, lazyHeldOperand, head), cells_->fail);
    const auto turn    = bounded(body, temporary(), onward);
    const auto mapCell = temporary();
    // The value of a (k, v) pair's key, into its own name.
    const auto read = expression.names.size() == 2
                          ? hostCall("#MAP_GET", {mapCell, element},
                                     localCells_.at(slots.value), turn)
                          : turn;
    // An element still to be evaluated answers into the Force's own result,
    // which a frame refuses when it holds an Int (it reads as an opcode): the
    // element's name does from the second turn on. So it is evaluated into a
    // register that holds a reference, and its value goes on to the name.
    const auto value = temporary();
    spin(head, firstOf(list, item,
                       force(item, value, lazyHeldOperand,
                             force(value, element,
                                   lazyHeldOperand | lazyHeldResult | lazyKeep,
                                   read)),
                       done));
    if (slots.overMap)
      return emit(over, mapCell,
                  hostCall("#MAP_KEYS", {mapCell}, held,
                           force(held, list, lazyHeldOperand, head)));
    return emit(over, held, force(held, list, lazyHeldOperand, head));
  }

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
    // The ABI may call a value Bool. VAgent has no Bool: a direct one is an
    // Int 0/1 at this boundary, converted on the way in and on the way out.
    const auto foreign = foreignSignature(core_, target);
    std::vector<bool> boolArgument(argCount, false);
    for (std::size_t i = 0; i < argCount; ++i) {
      if (target.signature && i < target.signature->parameters.size())
        boolArgument[i] = target.signature->parameters[i].type.kind ==
                          abi::SignatureType::Kind::Bool;
      else if (i < foreign.boolParameters.size())
        boolArgument[i] = foreign.boolParameters[i];
    }
    const bool boolAnswer =
        target.signature
            ? target.signature->answer.kind == abi::SignatureType::Kind::Bool
            : foreign.boolResult;
    const bool answerAsInt =
        boolAnswer && types_.at(&expression) == Scalar::Int;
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
      // A direct foreign Bool answer is an Int here. Force a lazy answer
      // first, then convert its truth to 1/0.
      if (answerAsInt) {
        const auto raw       = lazy && !cell ? temporary() : value;
        const auto converted = foreignBoolAsInt(raw, output, next);
        if (raw == value) return converted;
        return takesFunction ? forceWhole(value, raw, kHeld, converted)
                             : force(value, raw, kHeld, converted);
      }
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
      // A predicate with no argument left open answers once if it holds and
      // not at all if it does not, so the call fails then: there is no truth
      // value to hand back (vagent has no Bool).
      const auto next = mint(OpcodeKind::IteratorNext);
      bindIn(next, iterator);
      bindOut(next, item);
      bindOut(next, present);
      spin(next, gate(present, received(item, onward), cells_->fail));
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
    std::vector<CellRef> argTemps;
    // The value actually passed: a Bool argument's converted cell, a lazy
    // argument's owned cell, or the argument's own temporary.
    std::vector<CellRef> given;
    std::vector<CellRef> actuals;
    for (std::size_t i = 0; i < argCount; ++i) {
      argTemps.push_back(temporary());
      const auto raw = argTemps.back();
      const auto value =
          boolArgument[i] || (!cellPorts[i] && ownsCell(i)) ? temporary() : raw;
      given.push_back(value);
      actuals.push_back(cellPorts[i] ? value : temporary());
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
    for (std::size_t i = argCount; i-- > 0;) {
      if (cellPorts[i]) continue;
      const auto append = mint(OpcodeKind::StreamAppend);
      bindIn(append, given[i]);
      bindOut(append, actuals[i]);
      spin(append, tail);
      tail = append;
      if (boolArgument[i]) {
        if (ownsCell(i)) {
          // Evaluate a lazy argument, then convert it before the append.
          const auto raw = temporary();
          tail           = intAsForeignBool(raw, given[i], tail);
          tail           = force(
              argTemps[i], raw,
              zigzag::vortex::lazyHeldOperand | zigzag::vortex::lazyKeep, tail);
        } else {
          tail = intAsForeignBool(argTemps[i], given[i], tail);
        }
      } else if (given[i] != argTemps[i]) {
        tail = force(argTemps[i], given[i],
                     zigzag::vortex::lazyHeldOperand | zigzag::vortex::lazyKeep,
                     tail);
      }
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
        // A list in a cell of its own goes on as it is. A Bool argument goes
        // through its Int-to-Bool conversion before the call.
        CellRef next = tail;
        if (boolArgument[i] && cellPorts[i])
          next = intAsForeignBool(argTemps[i], given[i], next);
        tail = ownsCell(i) ? emit(argument, argTemps[i], next)
                           : emitActual(argument, argTemps[i], next);
        continue;
      }
      const auto open = mint(OpcodeKind::MakeVar);
      bindOut(open, argTemps[i]);
      spin(open, tail);
      tail = open;
    }
    return tail;
  }

  CellRef emitBuiltinCall(const Expr &expression, CellRef output,
                          CellRef continuation) {
    const auto &callee = *expression.children.front();
    const auto name    = callee.text;

    if (name == "head_of") {
      return emit(*expression.children[1], output, continuation);
    }

    if (name == "program") {
      std::optional<CellRef> rootCell;
      if (const auto found = bindings_.find("program");
          found != bindings_.end()) {
        rootCell = zigzag::present(found->second.cell);
      } else if (fragments_ && fragments_->bindings) {
        if (const auto it = fragments_->bindings->find("program");
            it != fragments_->bindings->end()) {
          rootCell = zigzag::present(it->second.cell);
        }
      }
      if (!rootCell) rootCell = reference(core_.home());
      return copy(output, *rootCell, continuation);
    }

    if (name == "agent_cell") {
      std::optional<CellRef> agCell;
      if (const auto found = bindings_.find("agent_cell");
          found != bindings_.end()) {
        agCell = zigzag::present(found->second.cell);
      } else if (const auto found = bindings_.find("$agent");
                 found != bindings_.end()) {
        agCell = zigzag::present(found->second.cell);
      } else if (fragments_ && fragments_->bindings) {
        if (const auto it = fragments_->bindings->find("agent_cell");
            it != fragments_->bindings->end()) {
          agCell = zigzag::present(it->second.cell);
        } else if (const auto it = fragments_->bindings->find("$agent");
                   it != fragments_->bindings->end()) {
          agCell = zigzag::present(it->second.cell);
        }
      }
      if (!agCell) agCell = reference(core_.home());
      return copy(output, *agCell, continuation);
    }

    if (name == "boot_writer" || name == "boot_linker") {
      auto boot = ensureBootstrapPair(core_, vm_, core_.home());
      if (!boot)
        refuse(expression, DiagnosticCode::InvalidDeclaration, boot.error());
      const CellRef head = name == "boot_writer" ? boot->writer : boot->linker;
      return copy(output, reference(head), continuation);
    }

    if (name == "make_cell") {
      const auto valSlot = temporary();
      const auto fresh   = temporary();
      const auto newOp   = mint(OpcodeKind::New);
      bindIn(newOp, core_.home());
      bindIn(newOp, dimOperand(core_.dims().step, "d.step"));
      bindIn(newOp, cells_->zero);
      bindIn(newOp, literalCell(true));
      bindOut(newOp, fresh);

      const auto writeOp = mint(OpcodeKind::Value);
      bindIn(writeOp, fresh);
      bindIn(writeOp, cells_->zero);
      bindIn(writeOp, cells_->minusOne);
      bindIn(writeOp, valSlot);
      bindOut(writeOp, temporary());

      spin(newOp, writeOp);
      spin(writeOp, jump(copy(output, reference(fresh), continuation)));
      return emit(*expression.children[1], valSlot, newOp);
    }

    // 1-in / 1-out builtins
    if (name == "str_len" || name == "int_to_str" || name == "str_to_int" ||
        name == "abs" || name == "trim" || name == "to_lower" ||
        name == "to_upper") {
      OpcodeKind kind = OpcodeKind::StrLen;
      if (name == "str_len")
        kind = OpcodeKind::StrLen;
      else if (name == "int_to_str")
        kind = OpcodeKind::IntToStr;
      else if (name == "str_to_int")
        kind = OpcodeKind::StrToInt;
      else if (name == "abs")
        kind = OpcodeKind::Abs;
      else if (name == "trim")
        kind = OpcodeKind::Trim;
      else if (name == "to_lower")
        kind = OpcodeKind::ToLower;
      else if (name == "to_upper")
        kind = OpcodeKind::ToUpper;

      const auto arg0 = temporary();
      const auto op   = unaryOp(kind, arg0, output, continuation);
      return emit(*expression.children[1], arg0, op);
    }

    // `byte_at(s, i)` is the P12 0-based primitive — `none` outside
    // [0, size) — while the VM's ByteAt op is 1-based and reads negative
    // indices from the end. The lowering bridges: the index is clamped
    // below at -1 so every negative lands on the op's own bounds failure
    // (the scalar subset's `none`), then shifted +1 into the op's
    // 1-based domain.
    if (name == "byte_at") {
      const auto strCell = temporary();
      const auto idxCell = temporary();
      const auto floor   = temporary();
      const auto adjCell = temporary();
      const auto op  = arithmetic(OpcodeKind::ByteAt, strCell, adjCell, output,
                                  continuation);
      const auto inc = arithmetic(OpcodeKind::Add, floor,
                                  scalar(std::int64_t{1}), adjCell, op);
      const auto clamped = arithmetic(OpcodeKind::Max, idxCell,
                                      scalar(std::int64_t{-1}), floor, inc);
      return emit(*expression.children[1], strCell,
                  emit(*expression.children[2], idxCell, clamped));
    }

    // 2-in / 1-out builtins
    if (name == "min" || name == "max") {
      OpcodeKind kind = OpcodeKind::Min;
      if (name == "min")
        kind = OpcodeKind::Min;
      else if (name == "max")
        kind = OpcodeKind::Max;

      const auto arg0 = temporary();
      const auto arg1 = temporary();
      const auto op   = arithmetic(kind, arg0, arg1, output, continuation);
      return emit(*expression.children[1], arg0,
                  emit(*expression.children[2], arg1, op));
    }

    // `str_slice(s, start, end)` is the 0-based end-exclusive slice the
    // stdlib lexer/parser are written against (`str_slice(src, p, len)`
    // is the tail, `str_slice(rest, 0, 1)` the head); the VM's StrSlice
    // is a 1-based closed interval, so `start` shifts +1 while `end`
    // passes through — [s,e) ≡ [s+1,e]. Negative endpoints keep the op's
    // from-end convention; the spec's "clamped" edge behavior is a
    // subset gap.
    if (name == "str_slice") {
      const auto strCell   = temporary();
      const auto startCell = temporary();
      const auto endCell   = temporary();
      const auto adjStart  = temporary();
      const auto op        = ternaryOp(OpcodeKind::StrSlice, strCell, adjStart,
                                       endCell, output, continuation);
      const auto inc       = arithmetic(OpcodeKind::Add, startCell,
                                        scalar(std::int64_t{1}), adjStart, op);
      return emit(*expression.children[1], strCell,
                  emit(*expression.children[2], startCell,
                       emit(*expression.children[3], endCell, inc)));
    }

    // 3-in / 1-out builtins
    if (name == "clamp") {
      const auto arg0 = temporary();
      const auto arg1 = temporary();
      const auto arg2 = temporary();
      const auto op =
          ternaryOp(OpcodeKind::Clamp, arg0, arg1, arg2, output, continuation);
      return emit(*expression.children[1], arg0,
                  emit(*expression.children[2], arg1,
                       emit(*expression.children[3], arg2, op)));
    }

    if (name == "tab" || name == "move") {
      const auto arg0 = temporary();
      const auto op =
          mint(name == "tab" ? OpcodeKind::ScanTab : OpcodeKind::ScanMove);
      bindIn(op, arg0);
      bindIn(op, cells_->fail);
      bindOut(op, output);
      spin(op, jump(continuation));
      return emit(*expression.children[1], arg0, op);
    }

    if (name == "match" || name == "many" || name == "upto" || name == "any" ||
        name == "find") {
      OpcodeKind kind = OpcodeKind::ScanMatch;
      if (name == "match")
        kind = OpcodeKind::ScanMatch;
      else if (name == "many")
        kind = OpcodeKind::ScanMany;
      else if (name == "upto")
        kind = OpcodeKind::ScanUpto;
      else if (name == "any")
        kind = OpcodeKind::ScanAny;
      else if (name == "find")
        kind = OpcodeKind::ScanFind;

      const auto arg0 = temporary();
      const auto op   = mint(kind);
      bindIn(op, arg0);
      bindIn(op, cells_->fail);
      bindOut(op, output);
      spin(op, jump(continuation));
      return emit(*expression.children[1], arg0, op);
    }

    if (name == "pos") {
      const auto op = mint(OpcodeKind::ScanPos);
      if (expression.children.size() > 1) {
        const auto arg0 = temporary();
        bindIn(op, arg0);
        bindIn(op, cells_->fail);
        bindOut(op, output);
        spin(op, jump(continuation));
        return emit(*expression.children[1], arg0, op);
      }
      bindIn(op, cells_->fail);
      bindOut(op, output);
      spin(op, jump(continuation));
      return op;
    }

    if (name == "subject") {
      const auto op = mint(OpcodeKind::ScanSubject);
      bindIn(op, cells_->fail);
      bindOut(op, output);
      spin(op, jump(continuation));
      return op;
    }

    return jump(cells_->fail);
  }

  // The absence marker a `none` assignment stores. Cached per emitter so
  // every `none` literal shares the one cell.
  CellRef absentCell() {
    if (!absent_) absent_ = literalCell(CellValue{zigzag::vortex::Absent{}});
    return *absent_;
  }

  // Copy `value` to `output` and go on, or fail when it holds the absence
  // marker: how a read of a place that may be empty lowers.
  CellRef presentOrFail(CellRef value, CellRef output, CellRef continuation) {
    const auto empty = temporary();
    return unaryOp(
        OpcodeKind::IsAbsent, value, empty,
        gate(empty, cells_->fail, copy(output, value, continuation)));
  }

  // `Map{k: v, …}` — build through std:map:create then one #MAP_SET per
  // pair, threading the root cell. The marks operand (P39) is a bitmask
  // over the *emitted* channel: bit 0 set when the key operand is a Cell
  // ref, bit 1 when the value operand is — computed from each child's
  // Scalar, never the declared source type.
  CellRef emitMapLiteral(const Expr &expression, CellRef output,
                         CellRef continuation) {
    const std::size_t pairs = expression.children.size() / 2;
    // One temp per child, in source order (key0,val0,key1,val1,…); the
    // operand emits fill them left-to-right before the create/set chain.
    std::vector<CellRef> temps(expression.children.size());
    for (auto &t : temps) t = temporary();
    const auto root = temporary();
    // Build the tail first (continuation-passing): copy the root's rendered
    // int64(mapRoot) ref out — `root` is a temp *holding* the ref, so the
    // source is `root` itself, never `reference(root)` (which would point
    // at the temp, not the map). Then the set chain in reverse so set_0
    // is the chain head.
    CellRef tail = copy(output, root, continuation);
    for (std::size_t i = pairs; i-- > 0;) {
      const auto marks = scalar(std::int64_t{
          (payloadMayBeCellRef(expression.children[i * 2].get())
               ? xanadu::mapSetMarkKey
               : 0) |
          (payloadMayBeCellRef(expression.children[i * 2 + 1].get())
               ? xanadu::mapSetMarkValue
               : 0)});
      tail = hostCall("#MAP_SET", {root, temps[i * 2], temps[i * 2 + 1], marks},
                      root, tail);
    }
    // `tail` is now set_0 (the chain head); #MAP_CREATE feeds it.
    const auto create = hostCall("#MAP_CREATE", {}, root, tail);
    // Emit the operands left-to-right into their temps, ending at create.
    CellRef entry = create;
    for (std::size_t i = temps.size(); i-- > 0;)
      entry = emit(*expression.children[i], temps[i], entry);
    return entry;
  }

  // `(a, b, …)` and a `[Cell]` literal: the elements' temps are a
  // +d.grab/+d.step rank under a head cell, and the value is a copy of that
  // rank. The temps are the code's own cells, which it writes again each time
  // it runs; literals are the same each time and need no copy. A list of
  // anything else is a term (emitListLiteral).
  CellRef emitSequence(const Expr &expression, CellRef output,
                       CellRef continuation) {
    const std::size_t n = expression.children.size();
    std::vector<CellRef> temps(n);
    for (auto &t : temps) t = temporary();
    const auto head = own(core_.arena().makeCell());
    // Link head → temp0 (+d.grab) → temp1… (+d.step) statically; the
    // temps are filled by the operand emits before the copy runs.
    std::vector<CellRef> elements(temps.begin(), temps.end());
    materialize(head, elements);
    CellRef entry =
        allLiterals(expression)
            ? copy(output, reference(head), continuation)
            : hostCall("#RANK_COPY", {reference(head)}, output, continuation);
    for (std::size_t i = n; i-- > 0;)
      entry = emit(*expression.children[i], temps[i], entry);
    return entry;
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
  // `for x in list` / `for (k, v) in map` — the For node → its loop
  // bindings' localCells_ indices plus whether the iterable is a Map
  // (keys via #MAP_KEYS, values via #MAP_GET) rather than a bare rank.
  // Recorded in preflight once the element/key/value types are known so
  // emit can write each fetched item into the same slots the body's
  // names resolve to.
  std::unordered_map<const Expr *, ForSlots> forBindings_;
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
  // §5.2's spine-let frame state — set only when this body is one +d.step
  // scalar segment. `spineExportDepth_` is the scopes_.size() a top-level
  // `let` binds at (params scope + body-Block scope); lets recorded in
  // pendingSpineExports_ export name→{cell,type} into spine_->bindings at
  // emitFragmentBody's end so later segments resolve them.
  const SpineFrame *spine_{nullptr};
  bool spineExportArmed_{false};
  std::size_t spineExportDepth_{0};
  std::map<std::string, Local, std::less<>> pendingSpineExports_;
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
  // Every temporary() cell this fragment emission has minted so far, in
  // mint order. localCells_ entries mint through temporary() too, so the
  // vector is the fragment's whole mutable working set — the caller-save
  // set §5.2's RunCall sites spill onto the per-invocation vars chain.
  std::vector<CellRef> temps_;
  // Per-op operand reads and control edges, recorded as the chain is built
  // so spillSet can ask what the code after a call still reads.
  std::unordered_map<CellRef, std::vector<CellRef>> opReads_, opEdges_;
  std::unordered_map<CellRef, CellRef> opSucc_, refTargets_;
  std::unordered_map<CellRef, std::vector<CellRef>> opWrites_;
  std::unordered_set<CellRef> ops_, valueOps_, terminalOps_, pinned_;
  mutable std::unordered_map<CellRef, std::unordered_set<CellRef>> liveInto_;
  mutable std::unordered_set<CellRef> visiting_;
  // Monotonic callsite id for caller-save binding names — keeps sibling
  // and nested calls' spills from aliasing on the vars chain.
  std::size_t saveSite_{0};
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
  // Identifier reads of a place that may be empty (a `var` or `let`
  // initialised to none): emit gates each on IsAbsent.
  std::unordered_set<const Expr *> emptiableReads_;
  // The cached absence marker cell (absentCell).
  std::optional<CellRef> absent_;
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
                                 request.stepwise, request.spine);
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
  // Recursion through a self parameter rather than C++23's `this auto`:
  // GCC 15 rejects `this` inside an explicit-object lambda, and crashes
  // (internal compiler error) when it is routed around that.
  const auto drain = [&](const auto &self, std::size_t i) -> void {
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
          self(self, dep->second);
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
  for (std::size_t i = 0; i < pending.size(); ++i) drain(drain, i);
  if (!errors.empty()) return std::unexpected(std::move(errors));
  return {};
}

} // namespace xanadu::vagent
